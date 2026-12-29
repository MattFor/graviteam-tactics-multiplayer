# The hub

The hub is the list of open servers. It also passes the addresses of two players on before they connect. It is one file,
[hub/hub.py](../hub/hub.py), and needs Python 3.11 or later and nothing else. It keeps the list in memory, and it never
sees a battle.

With a folder `site` next to it, the hub also has web pages: one with the open servers and the installation, and one for
each mod. The hub reads this folder at its start. Without the folder there is no page. The pages of
[tactics.mattfor.com](https://tactics.mattfor.com) are in the repository
[tactics.mattfor.com](https://github.com/MattFor/tactics.mattfor.com).

```sh
HUB_PORT=8091 python3 hub/hub.py
```

| Variable    | Meaning                                                                              |
|-------------|--------------------------------------------------------------------------------------|
| `HUB_PORT`  | The port, 0 for a free one                                                           |
| `HUB_HOST`  | The address it listens on, `127.0.0.1` if not set                                    |
| `HUB_PROXY` | The reverse proxy, as addresses or networks with commas. Only it may name a client   |
| `HUB_LAN`   | The hub's own network, if players are in it. The hub sees no public address for them |

The mod speaks HTTPS only, except to `http://localhost:PORT` for a test on one PC. So a web server stands in front. For
Caddy:

```
tactics.example.com {
	reverse_proxy 127.0.0.1:8091 {
		request_buffers 4KB
	}
}
```

- The name must have an A record and no AAAA record: the players connect over IPv4, and the hub compares the address of
  the request with the address in it.
- No content delivery network in front: the hub would see its address for every player.
- `GET /health` answers `ok`.

Players choose the hub with `hub=https://tactics.example.com` in `modkit/mods/multiplayer.ini`.
