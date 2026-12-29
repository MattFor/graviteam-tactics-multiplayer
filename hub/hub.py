#!/usr/bin/env python3
"""The hub: a list of the open servers, and the exchange of addresses before a direct connection.

The rules are in docs/design.md. The list is in memory only, and no address, token or name goes to the log.

HUB_PORT   the port, 0 for a free one
HUB_HOST   the address to listen on, 127.0.0.1 if not set
HUB_PROXY  the reverse proxy: addresses or networks with commas. Only these may name a client in X-Forwarded-For.
HUB_LAN    the hub's own network, if players are in it: the hub sees no public address for them and believes theirs.

The files in site/ next to this file are the web page, from https://github.com/MattFor/tactics.mattfor.com. Without them
the hub is only the list for the game.
"""

import asyncio
import hashlib
import hmac
import html
import http.client
import io
import ipaddress
import json
import logging
import os
import pathlib
import random
import re
import secrets
import time
import urllib.parse
from collections import OrderedDict, deque

MOST_SERVERS = 200
MOST_JOINS = 16  # that wait for one host
MOST_ADDRESSES = 10_000  # in the rate limits
MOST_CONNECTIONS = 128
MOST_FOR_ONE = 16  # connections of one address, but not of the proxy
MOST_BODY = 4096
MOST_LIST = 65_536
REQUEST_SECONDS = 5
SEND_SECONDS = 120  # a film on a slow connection
SILENT_SECONDS = 60

now = time.monotonic  # the test has its own clock


def networks(name):
	return [ipaddress.ip_network(part.strip()) for part in os.environ.get(name, "").split(",") if part.strip()]


PROXY = networks("HUB_PROXY")
LAN = networks("HUB_LAN")
HOME = [ipaddress.ip_network(net) for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")]

KINDS = {
	".html": "text/html",
	".css": "text/css",
	".js": "text/javascript",
	".svg": "image/svg+xml",
	".webp": "image/webp",
	".mp4": "video/mp4",
	".jpg": "image/jpeg",
	".png": "image/png",
	".gif": "image/gif",
	".json": "application/json",
	".ico": "image/x-icon",
	".txt": "text/plain",
	".xml": "application/xml",
}
SITE = {
	"/" + file.name: (f"{KINDS[file.suffix]}; charset=utf-8", file.read_bytes())
	for file in pathlib.Path(__file__).with_name("site").glob("*.*")
	if file.suffix in KINDS
}
# /minimap.html is the page /minimap, but Google asks for its own file by the full name
for path in [path for path in SITE if path.endswith(".html") and not path.startswith("/google")]:
	SITE[path.removesuffix(".html").replace("/index", "/")] = SITE.pop(path)
POLICY = "default-src 'none'; img-src 'self'; media-src 'self'; style-src 'self'; script-src 'self'; connect-src 'self'; base-uri 'none'; "
POLICY += "form-action 'none'; frame-ancestors 'none'"
GAMES = {"tunisia": "Tunisia 1943", "mius": "Mius-Front", "armor": "Steel Armor"}
NOBODY = '<p class="none">No server is open now.</p>'
MODES = {"coop": "together", "versus": "against each other"}

servers = {}
recent = OrderedDict()  # (what, address) to the times of its requests
connections = {}  # and the address of each


class Refused(Exception):
	def __init__(self, status, why):
		super().__init__(why)
		self.status = status


def inside(address, nets):
	return any(address in net for net in nets)


def word(pattern):
	return lambda value: type(value) is str and re.fullmatch(pattern, value, re.ASCII)


def whole(low, high):
	return lambda value: type(value) is int and low <= value <= high  # a bool is an int for isinstance


RULES = {
	"name": lambda value: type(value) is str and 1 <= len(value) <= 40 and value.isprintable() and value.strip(),
	"game": word("|".join(GAMES)),
	"protocol": whole(1, 255),
	"build": word(r"[A-Za-z0-9._-]{1,32}"),
	"mission": word("[a-z0-9_]{1,32}"),
	"mode": word("coop|versus"),
	"players": whole(1, 8),
	"max": whole(2, 8),
	"locked": lambda value: type(value) is bool,
	"key": word("[0-9a-f]{64}"),
	"endpoints": lambda value: type(value) is list and 1 <= len(value) <= 4,
}
SHOWN = ("name", "game", "build", "mission", "mode", "players", "max", "locked", "key")


def check(body, *names):
	if type(body) is not dict or body.keys() != set(names):
		raise Refused(400, "wrong fields")
	for name in names:
		if not RULES[name](body[name]):
			raise Refused(400, f"wrong {name}")


def check_endpoints(texts, address):
	"""Returns the public address that all public endpoints have."""
	hosts = []
	for text in texts:
		match = type(text) is str and re.fullmatch(r"([0-9.]{7,15}):([1-9][0-9]{3,4})", text)
		if not match or not 1024 <= int(match[2]) <= 65535:
			raise Refused(400, "wrong endpoints")
		hosts.append(ipaddress.IPv4Address(match[1]))
	public = [host for host in hosts if not inside(host, HOME)]
	if public and inside(address, LAN):
		address = public[0]
	if not address.is_global or address.is_multicast or not public or any(host != address for host in public):
		raise Refused(400, "wrong endpoints")
	return address


def shared(endpoints, theirs, ours):
	"""The endpoints that a player at another address may see: private ones only behind the same router."""
	return [text for text in endpoints if theirs == ours or not inside(ipaddress.IPv4Address(text.split(":")[0]), HOME)]


def allow(what, address, most, seconds):
	if address.version == 6:  # one customer has at least a /64
		address = ipaddress.ip_network((address, 64), strict=False)
	times = recent.setdefault((what, address), deque())
	recent.move_to_end((what, address))
	if len(recent) > MOST_ADDRESSES:
		recent.popitem(last=False)
	while times and times[0] <= now() - seconds:
		times.popleft()
	if len(times) >= most:
		raise Refused(429, "too many requests")
	times.append(now())


def client(peer, headers):
	address = ipaddress.ip_address(peer)
	if inside(address, PROXY):
		address = ipaddress.ip_address(",".join(headers.get_all("X-Forwarded-For", [])).split(",")[-1].strip())
	return getattr(address, "ipv4_mapped", None) or address


def owned(name, headers):
	server = servers.get(name)
	if not server:
		raise Refused(404, "no such server")
	given = headers.get_all("Authorization", [])
	digest = hashlib.sha256(given[0].encode() if len(given) == 1 else b"").digest()
	if not hmac.compare_digest(digest, server["token"]):
		raise Refused(401, "wrong token")
	return server


def show(query):
	pairs = urllib.parse.parse_qsl(query, keep_blank_values=True, strict_parsing=True, max_num_fields=2)
	asked = dict(pairs)
	if len(pairs) != 2 or asked.keys() != {"game", "protocol"} or not re.fullmatch("[1-9][0-9]{0,2}", asked["protocol"]):
		raise Refused(400, "wrong query")
	asked["protocol"] = int(asked["protocol"])
	check(asked, "game", "protocol")
	size, found = 2, []
	# in a random order: a player sees only the first ones, and nobody can keep these places
	for name, server in random.sample(list(servers.items()), len(servers)):
		fields = server["fields"]
		if fields["game"] == asked["game"] and fields["protocol"] == asked["protocol"]:
			line = {"id": name} | {key: fields[key] for key in SHOWN}
			size += len(encode(line)) + 1
			if size > MOST_LIST:
				break
			found.append(line)
	return found


def page():
	"""The web page with the open servers. The names come from strangers, so html.escape goes over each field."""
	rows = []
	for server in servers.values():
		fields = server["fields"]
		cells = {
			"Game": GAMES[fields["game"]],
			"Battle": fields["mission"],
			"Players fight": MODES[fields["mode"]],
			"Players": f"{fields['players']} of {fields['max']}",
			"Password": "yes" if fields["locked"] else "no",
		}
		line = "".join(f'<td data-name="{name}">{html.escape(text)}</td>' for name, text in cells.items())
		rows.append(f'<tr><th scope="row">{html.escape(fields["name"])}</th>{line}</tr>')
	heads = "".join(f'<th scope="col">{name}</th>' for name in ("Server", "Game", "Battle", "Players fight", "Players", "Password"))
	table = f"<table><thead><tr>{heads}</tr></thead><tbody>{''.join(rows)}</tbody></table>"
	kind, text = SITE["/"]
	return kind, text.replace(b"<!-- servers -->", (table if rows else NOBODY).encode())


def create(body, address):
	check(body, *SHOWN, "protocol", "endpoints")
	if body["players"] > body["max"]:
		raise Refused(400, "wrong players")
	public = check_endpoints(body["endpoints"], address)
	if sum(server["owner"] == address for server in servers.values()) >= 2 or len(servers) >= MOST_SERVERS:
		raise Refused(429, "too many servers")
	name, token = secrets.token_hex(16), secrets.token_hex(32)
	servers[name] = {
		"fields": body,
		"owner": address,
		"public": public,
		"token": hashlib.sha256(f"Bearer {token}".encode()).digest(),
		"alive": now(),
		"joins": [],
	}
	return {"id": name, "token": token}


def update(server, body, address):
	check(body, "players", "endpoints")
	if body["players"] > server["fields"]["max"]:
		raise Refused(400, "wrong players")
	server["public"] = check_endpoints(body["endpoints"], address)
	server["fields"] |= body
	server["alive"] = now()
	joins, server["joins"] = server["joins"], []
	return {"joins": [{"peer": peer, "endpoints": shared(endpoints, public, server["public"])} for peer, endpoints, public in joins]}


def join(name, body, address):
	allow("join", address, 10, 60)
	server = servers.get(name)
	if not server:
		raise Refused(404, "no such server")
	check(body, "endpoints")
	public = check_endpoints(body["endpoints"], address)
	if len(server["joins"]) >= MOST_JOINS:
		raise Refused(429, "too many players")
	peer = secrets.token_hex(8)
	server["joins"].append((peer, body["endpoints"], public))
	return {"peer": peer, "endpoints": shared(server["fields"]["endpoints"], server["public"], public)}


def unique(pairs):
	if len(dict(pairs)) != len(pairs):
		raise ValueError
	return dict(pairs)


async def read_body(reader, headers):
	sizes = headers.get_all("Content-Length", [])
	if headers.get_all("Transfer-Encoding") or len(sizes) != 1 or not re.fullmatch("[0-9]{1,9}", sizes[0]):
		raise Refused(411, "wrong length")
	if int(sizes[0]) > MOST_BODY:
		raise Refused(413, "too large")
	# a web page cannot send this type to another site, so it cannot make its visitors open servers
	if headers.get_all("Content-Type") != ["application/json"]:
		raise Refused(415, "wrong type")
	return json.loads((await reader.readexactly(int(sizes[0]))).decode(), object_pairs_hook=unique)


async def answer(reader, peer):
	line, _, rest = (await reader.readuntil(b"\r\n\r\n")).partition(b"\r\n")
	method, target, version = line.decode("ascii").split(" ")
	if version not in ("HTTP/1.0", "HTTP/1.1"):
		raise Refused(400, "wrong request")
	path, asks, query = target.partition("?")
	if (method, target) == ("GET", "/health"):
		return "ok"
	headers = http.client.parse_headers(io.BytesIO(rest))
	address = client(peer, headers)
	reads = method in ("GET", "HEAD")
	if reads and path in SITE and path != "/":
		allow("file", address, 120, 10)
		return *SITE[path], method, headers.get("Range", "")
	allow("request", address, 30, 10)

	for name in [name for name, server in servers.items() if server["alive"] <= now() - SILENT_SECONDS]:
		del servers[name]
	if reads and path == "/" and path in SITE:
		return *page(), method, ""
	match = re.fullmatch("/v1/servers(?:/([0-9a-f]{32})(/join)?)?", path)
	if not match:
		if reads and "/404" in SITE and not path.startswith("/v1/"):
			return *SITE["/404"], method, "", 404
		raise Refused(404, "no such page")
	name, joins = match.groups()
	if (method, name) == ("GET", None):
		return show(query)
	if asks:
		raise Refused(400, "wrong query")
	if method == "POST" and (joins or not name):
		body = await read_body(reader, headers)
		return join(name, body, address) if joins else create(body, address)
	if method == "PUT" and name and not joins:
		owned(name, headers)
		body = await read_body(reader, headers)
		return update(owned(name, headers), body, address)  # the entry can go while the body comes
	if method == "DELETE" and name and not joins:
		owned(name, headers)
		del servers[name]
		return {}
	raise Refused(405, "wrong method")


def encode(value):
	return json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode()


async def serve(reader, writer):
	address = connections[writer] = writer.get_extra_info("peername")[0]
	try:
		if len(connections) > MOST_CONNECTIONS:
			return
		if not inside(ipaddress.ip_address(address), PROXY) and list(connections.values()).count(address) > MOST_FOR_ONE:
			return
		async with asyncio.timeout(REQUEST_SECONDS):
			status = 200
			try:
				value = await answer(reader, address)
			except Refused as refused:
				status, value = refused.status, {"error": str(refused)}
			except asyncio.LimitOverrunError:
				status, value = 431, {"error": "too large"}
			except (ValueError, RecursionError, http.client.HTTPException):
				status, value = 400, {"error": "wrong request"}
		cache = "no-store"
		method = None
		more = ""
		if type(value) is tuple:
			kind, body, method, part, *other = value
			status = other[0] if other else status
			cache = "no-cache" if kind.startswith("text/html") else "max-age=600"
			more = "Accept-Ranges: bytes\r\n"
			wanted = re.fullmatch("bytes=([0-9]{1,9})-([0-9]{0,9})", part)  # Safari plays no video without it
			first, last = (int(wanted[1]), min(int(wanted[2] or len(body)), len(body) - 1)) if wanted else (1, 0)
			if first <= last:
				status = 206
				more += f"Content-Range: bytes {first}-{last}/{len(body)}\r\n"
				body = body[first : last + 1]
		elif type(value) is str:
			kind, body = "text/plain", value.encode()
		else:
			kind, body = "application/json", encode(value)
		# slow downloads get at most half of the connections, so the server list always answers
		async with asyncio.timeout(SEND_SECONDS if len(connections) <= MOST_CONNECTIONS // 2 else REQUEST_SECONDS):
			writer.write(
				f"HTTP/1.1 {status} {http.client.responses[status]}\r\nContent-Type: {kind}\r\nContent-Length: {len(body)}\r\n"
				f"Cache-Control: {cache}\r\nContent-Security-Policy: {POLICY}\r\nX-Content-Type-Options: nosniff\r\n"
				f"{more}Connection: close\r\n\r\n".encode()
				+ (b"" if method == "HEAD" else body)
			)
			writer.close()
			await writer.wait_closed()
	except (OSError, EOFError, TimeoutError):
		pass  # the client went away or is too slow
	except Exception as error:
		print("error:", type(error).__name__, flush=True)  # the text of an error can hold a name or an address
	finally:
		connections.pop(writer, None)
		writer.transport.abort()


async def main():
	logging.getLogger("asyncio").disabled = True  # it writes addresses
	server = await asyncio.start_server(serve, os.environ.get("HUB_HOST", "127.0.0.1"), int(os.environ["HUB_PORT"]), limit=8192)
	print("the hub listens on port", server.sockets[0].getsockname()[1], flush=True)
	await server.serve_forever()


if __name__ == "__main__":
	asyncio.run(main())
