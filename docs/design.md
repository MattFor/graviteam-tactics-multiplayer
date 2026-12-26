# Design

## The battle

Each PC loads the same shipped mission and runs the whole battle. The players send orders, not pictures of the battle.

- **Orders** go to the host. The host checks them, gives each one a frame number, and sends it to all players.
- **The host decides**: hits, damage, deaths and the end of the battle come from the host only. The other PCs block all
  damage of their own (`unit_protect`) and apply what the host sends.
- **Corrections**: the host sends the place, the direction and the state of each unit in turn. A small difference is
  eased away, a large one is set at once.

Reason: a replay of the engine's own recorder with the same steps and orders is nearly the same, not exactly. After 1250
frames the places of 130 men, added up, differed by less than 1 m. The first difference came by frame 150. Lockstep
alone would drift apart, and corrections alone would need far more data.

## Players and units

- Modes: together against the AI, or one side against the other.
- Each squad has one owner. A player gives orders to his own squads only, and the host refuses all others.
- Placement: all players place their squads at the same time. The battle starts when all are ready.
- A player who leaves: his squads go to the host.

## Safety

- No file goes from one player to another. The engine reads its packs without a check of sizes and offsets, so a bad
  file could run code. The host names a shipped mission and its SHA-256. A PC without the same file cannot join.
- No bytes from the network go to the engine. A message is read into fields, each field is checked against a list or a
  range, and the mod builds the engine's order from them. Phase events of the engine's recorder (kind 2) are never
  accepted, because the engine writes them to a file.
- Allowed orders: 0 to 22 and 26 to 38 without 23 to 25, for units that exist, are alive and belong to the sender.
- All traffic between players is encrypted and signed (below). A packet with a wrong tag is dropped without an answer.
- Limits: 1200 bytes for a packet, 40 orders in 10 seconds for a player, 64 units in an order.
- Players see each other's IP address, because the connection is direct. The mod says so before the first use.

## Other mods

- Direct Control: the owner of a unit sends its controls. The host checks speed and ownership.
- Minimap: it shows only what the player's own side sees. Nothing to change.
- Cheat Menu: off in a multiplayer battle, unless the host allows cheats for all. The mod list of each player is shown
  in the lobby.
- The modkit has the session functions, so each mod can ask if a multiplayer battle runs.

# Protocol, version 1

## Hub (HTTPS, JSON, at most 4 KB for a body)

The hub keeps a list in memory and passes addresses on. It never sees the traffic of a battle. It writes no address to a
log or a disk.

| Request                             | Body or answer                                                                 |
|-------------------------------------|--------------------------------------------------------------------------------|
| `GET /v1/servers?game=&protocol=`   | `[{id, name, game, build, mission, mode, players, max, locked, key}]`          |
| `POST /v1/servers`                  | The fields above without `id`, and `endpoints`. Answer: `{id, token}`          |
| `PUT /v1/servers/ID` with the token | `{players, endpoints}`. Answer: `{joins: [{peer, endpoints}]}`, each join once |
| `DELETE /v1/servers/ID` with token  | Ends the entry                                                                 |
| `POST /v1/servers/ID/join`          | `{endpoints}`. Answer: `{peer, endpoints}` of the host                         |

- `token`: 32 random bytes in hex, sent as `Authorization: Bearer`. The hub keeps only its SHA-256.
- An entry without a `PUT` for 60 seconds goes away. The host sends one each 3 seconds in the lobby.
- `endpoints`: 1 to 4 strings `IP:PORT`. The hub refuses ports under 1024. It refuses private, loopback, link-local,
  multicast and reserved addresses, except private ones when both players have the same public address.
- One of the endpoints must have the public address that the request came from. So nobody can point players at a victim.
- `name`: 1 to 40 printable characters. `mission`: `[a-z0-9_]{1,32}`. `game`: `tunisia` or `mius`.
- Limits for each address: 2 servers, 30 requests in 10 seconds, 10 joins in a minute. At most 200 servers.
- `GET /health` answers `ok`.

## Connection (UDP)

1. Each player asks a public STUN server for his own address and port, from the socket that he plays with.
2. The hub passes the endpoints on. Both sides send a punch packet to each endpoint every 200 ms for 10 seconds.
3. Handshake, client C and host H. `K` is the host's long-term X25519 key from the list:
   - C to H: `1, protocol, Ec` (public key made for this connection)
   - H to C: `2, Eh, tag` and C to H: `3, tag`
   - `secret = BLAKE2b(X25519(ec, K) | X25519(ec, Eh) | Ec | Eh | K | P)`. `P` is Argon2id of the password with the
     server id as salt, or 32 zero bytes. Two keys come from it, one for each direction.
   - The host makes no state for a client before packet 3 is right, and answers with no more bytes than it got.
     So packet 1 has padding to 200 bytes.
4. Data: `4, u64 counter, ciphertext, tag` with XChaCha20-Poly1305. The counter is the nonce. A window of 1024 packets
   refuses repeats.
5. Inside: a reliable, ordered channel (orders, lobby, damage) and an unreliable one (corrections).
6. A peer that is silent for 10 seconds is gone.
