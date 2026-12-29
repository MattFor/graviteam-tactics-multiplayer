# Design

## The battle

Each PC loads the same shipped mission and runs the whole battle. The players send orders, not pictures of the battle.

- **Orders** go to the host. The host checks them, carries them out and sends them to all players, who do the same.
- **The host decides** about hits, damage and deaths. Hits do no damage in the other games (`GTM_GUEST` of the modkit).
  They take the damage of vehicles and the health of soldiers from the host.
- **Shots**: only the host's game decides what a gun or a soldier fires. A shot without a target names the unit that it
  passes closest to, so a near miss is a near miss for everybody. The host sends the unit, the weapon, the start,
  the direction and the speed of each shell and bullet. The guest's game then fires the same weapon on the same way. When
  a guest fires himself, he sees the flash at once, and the shell flies when the host's answer is there. Artillery
  from outside the map is not shared: each game shows its own.
- **Corrections**: the host sends the place, the direction and the state of each unit in turn, up to 10 times in a
  second. The guest works out from two messages how each unit goes on, and in each picture moves it a small step nearer
  to that path (`units::follow`). It writes the place and the axes of the unit, and the physics goes on from there. The
  engine's own function to put a unit somewhere also resets its tilt and its wheels, which shows as a jerk. It is used
  only for a unit that is more than 20 m off, and in the deployment.
- **What a player steers himself** goes to the host about 20 times in a second, and the host sends it to the others. Each
  game then steers the unit with the same input (`hand_set`).
- **The time** runs and stops with the host's game. The host tells the others that the battle is over, and each game
  makes its own table of the result.

Reason: a replay of the engine's own recorder with the same steps and orders is nearly the same, not exactly. After 1250
frames the places of 130 men, added up, differed by less than 1 m. The first difference came by frame 150. Lockstep
alone would drift apart, and corrections alone would need far more data.

## Players and units

- Modes: together against the AI, or one side against the other.
- Each platoon has one owner. A player gives orders to his own platoons only, and the host refuses all others.
- Placement: all players place their squads at the same time. The host checks each place and answers with the right one if
  it refuses. The battle starts when all are ready.
- A player who leaves: his platoons go to a player of the same side, or to the computer.
- A guest who loads longer than the host tries to connect for 90 seconds.

## Safety

- No file goes from one player to another. The engine reads its packs without a check of sizes and offsets, so a bad
  file could run code. The host names a shipped mission and its SHA-256. A PC without the same file cannot join.
- No bytes from the network go to the engine. A message is read into fields, each field is checked against a list or a
  range, and the mod builds the engine's order from them. Phase events of the engine's recorder (kind 2) are never
  accepted, because the engine writes them to a file.
- Allowed orders: types 0 to 22 and 31 to 37, for units that exist, are there once and belong to the sender. The numbers
  of a formation are brought into their range, and a place into the battle area with 2 km around it.
- A soldier gets into a vehicle only from nearby, and only into one of his side.
- All traffic between players is encrypted and signed (below). A packet with a wrong tag is dropped without an answer.
- Limits: 1200 bytes for a packet, 64 units in an order, and a budget of orders for each guest. A refused order costs the
  same. After 200 orders over the budget the guest is dropped.
- A peer who does not say in 5 seconds which player he is loses his connection. When a player is not ready a minute after
  the host, the host can begin without that player.
- Players see each other's IP address, because the connection is direct.

## Other mods

- Direct Control: the host accepts it for the player's own units only. With `Allow Direct Control` off, the modkit of each
  player refuses to give a unit to a mod, and the host drops the messages that steer one.
- Minimap: it shows only what the player's own side sees. Nothing to change.
- Cheat Menu: off in a multiplayer battle, unless the host allows cheats. Then it works in the host's game only, because
  damage and ammunition are decided there.
- Each mod can ask the modkit if a multiplayer battle runs (`session`).

## A new place in the engine

The mod finds its addresses and offsets in each build of the game with `engine_find` of the modkit. They are the `PLACE`
lines of `src/places.h`: a name, the number of the tactics games and the number of Steel Armor. `src/engine.map` holds the
code that tells where they are. For a new place:

1. Add the line to `src/places.h` with its number in the build that the map is made from.
2. When its name starts in a new way, say in `tools/places.py` which object it belongs to.
3. Make the map, with `FOLDER` as `bin/rel/x64` of that build:
   `../graviteam-tactics-modkit/tools/gtmap build FOLDER --header src/places.h --spec tools/places.py --map src/engine.map`

When one place is not found at the start, the whole mod stays off, because a wrong battle is worse than none.

## The line in the main menu

The game reads its menu from `tabs\menu.cfgpack` and has no function that adds a line. The table also holds `first_left`,
a second version of the list that the game does not use. The mod loads it over the list, keeps one of its lines, and
moves the lines of the list closer together (`src/menu-line.cpp`). When the list is not the known one, the menu stays as
it is, and the page opens with `Insert` only.

## Steel Armor

Steel Armor: Blaze of War has the 32-bit engine of 2015. `offset( tactics, steel_armor )` in the sources holds the two
places of one field. The protocol is the same, and the hub keeps the games apart.

- **Units**: a mission can have one platoon only, so each squad has an owner: a tank with its crew.
- **Start**: there is no deployment. The time runs when all players have pressed the pause key.
- **Tank**: the game puts the player into the first tank of the mission. The mod moves each player into one of his own.
- **Other side**: the mission file is not packed. The mod writes a copy with the two sides changed over to
  `modkit\multiplayer.mispack` and starts that one. The copy comes from the game's own file, never from
  the network.
- **Steering**: only Direct Control goes to the other players. What a player does from a seat of the crew stays in his
  own game: the host's places and damage reach the guests, but the corrections pull the tank of a guest back.
- **Shots**: a gun loads for many seconds, and it can be ready later in the host's game. The host holds the trigger for
  up to 2 seconds, until the shell leaves the gun.
- **Menu**: the spare list is the page `first` (`src/menu-line-armor.cpp`).

# Protocol, version 3

## Hub (HTTPS, JSON, at most 4 KB for a body)

The hub keeps a list in memory and passes addresses on. It never sees the traffic of a battle. It writes no address to a
log or a disk.

`GET /` is a web page with the open servers of all games and protocols. The names come from strangers, so every field is
escaped, and the page's Content-Security-Policy allows only the hub's own script. Only the files that the hub found in
`site` at its start can be read.

| Request                             | Body or answer                                                                 |
|-------------------------------------|--------------------------------------------------------------------------------|
| `GET /v1/servers?game=&protocol=`   | `[{id, name, game, build, mission, mode, players, max, locked, key}]`          |
| `POST /v1/servers`                  | The fields above without `id`, `protocol`, `endpoints`. Answer: `{id, token}`  |
| `PUT /v1/servers/ID` with the token | `{players, endpoints}`. Answer: `{joins: [{peer, endpoints}]}`, each join once |
| `DELETE /v1/servers/ID` with token  | Ends the entry                                                                 |
| `POST /v1/servers/ID/join`          | `{endpoints}`. Answer: `{peer, endpoints}`, the endpoints of the host          |

- `token`: 32 random bytes in hex, sent as `Authorization: Bearer`. The hub keeps only its SHA-256.
- An entry without a `PUT` for 60 seconds goes away. The host sends one each 3 seconds in the lobby.
- `endpoints`: 1 to 4 strings `IP:PORT`, IPv4 only. The hub refuses ports under 1024, and loopback, link-local,
  multicast and reserved addresses. It gives a private address only to a player with the same public address.
- One endpoint or more must be public, and all public ones must have the address that the request came from. So nobody
  can point players at a victim. The hub's name has an A record only: a request over IPv6 shows no IPv4 address.
- `id`: 16 random bytes in hex. `peer`: 8. `key`: 32 bytes in hex, small letters.
- `name`: 1 to 40 printable characters. `mission`: `[a-z0-9_]{1,32}`. `build`: `[A-Za-z0-9._-]{1,32}`.
  `game`: `tunisia`, `mius` or `armor` (Steel Armor). `mode`: `coop` or `versus`. `max`: 2 to 8. `players`: 1 to `max`.
- A body has `Content-Type: application/json`, or a web page could open servers in the name of its visitors.
- Limits for each address: 16 open connections, 2 servers, 30 requests in 10 seconds, 10 joins in a minute. At most 200 servers, and 16 joins
  that wait for a host. The list ends before 64 KB.
- An error is a status that is not 200 and `{error}`.
- `GET /health` answers `ok`.

## Connection (UDP)

All numbers are little-endian.

1. Each player asks a public STUN server for his own address and port, from the socket that he plays with. The host asks
   again every 20 seconds, so that his router keeps the port.
2. The hub passes the endpoints on. Both sides send a packet to each endpoint every 200 ms for 10 seconds: the client
   packet 1, the host the byte `0`. The host answers only the addresses that the hub named, and in the battle only the
   addresses of the players of the lobby.
3. Handshake, client C and host H. `K` is the host's X25519 key from the list, new for each server. `|` joins bytes, and
   `H(key, text)` is BLAKE2b with a key:
   - C to H: `1, u8 protocol, Ec` (public key made for this connection)
   - H to C: `2, Eh, tag2` and C to H: `3, Ec, tag3`
   - `agreed = BLAKE2b("gtmp" | u8 protocol | X25519(ec, K) | X25519(ec, Eh) | Ec | Eh | K)`, 64 bytes
   - `tag2 = H(agreed, 2)`, 16 bytes. It does not depend on the password. If it did, a stranger could ask for one tag
     and then try passwords on his own PC.
   - `secret = H(agreed, P)`, 64 bytes. `P` is Argon2id of the password (64 MB, 3 passes) with the server id as salt, or
     32 zero bytes.
   - `tag3 = H(secret, 3)`, 16 bytes. `H(secret, 4)`, 64 bytes: the key from C to H, then the key from H to C.
   - The host makes no state for a client before packet 3 is right, and answers with no more bytes than it got.
     So packet 1 has padding to 200 bytes.
   - Without state, `eh` is H(seed, address and port of C | Ec). The host makes a new random seed after 60 seconds or 8
     connections, and accepts each Ec once. If not, a recorded packet 3 would start the same keys and counters again.
   - The host takes 5 wrong passwords and 20 handshake packets in a second for each join, and 200 packets for all.
   - The host's first data packet tells C that it is accepted. Without one, C sends packet 3 again every 200 ms, and
     starts again after 5. After 3 rounds the host has refused.
4. Data: `4, u64 counter, ciphertext, tag` with XChaCha20-Poly1305. The counter is the nonce, and the first 9 bytes are
   signed too. A window of 1024 packets refuses repeats.
5. Inside: `u32 next, u64 later, u8 kind`. `next` is the first piece of the reliable channel that is missing, and
   `later` has a bit for each piece after it. Then by kind:
   - `0`: nothing. Sent after a second without another packet.
   - `1`: `u32 number, u8 last`, a piece of a message of the reliable, ordered channel (orders, lobby, damage, shells). A
     message has at most 16 KB. All pieces but the last one have the full size, and at most 64 are on their way.
   - `2`: a message of the unreliable channel (corrections, bullets), at most 1162 bytes.
   - `3`: goodbye.
6. A peer that is silent for 10 seconds, or breaks a rule inside a data packet, is gone.

The hub is trusted: it gives out `K`, so a hub in wrong hands could stand between two players. There is no relay: some
routers use another port for each connection, and two players behind such routers cannot connect.
