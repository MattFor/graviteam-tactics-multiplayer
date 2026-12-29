# Playing

## Who decides

The host's game decides about hits, damage and the end of the battle. The other games run the same battle and take the
host's state several times in a second. If the host leaves, each player goes on alone against the computer.

- The battle begins when all players have pressed the start key. After a minute, the host can press it again and begin
  without the players who are missing.
- An order takes the time to the host and back before the units obey.
- All players see the same shells and bullets. A guest's own shell leaves the gun when the host's game has fired it.
- A unit takes orders only from the player who commands it, also in the same side.
- A battle in this mod changes no campaign and no saved progress.
- The battle goes on while another window is in front of the game.
  In the menu the server stays open.

## Steel Armor

- All players need Steel Armor. It does not play together with the tactics games.
- There is no deployment. The time runs when all players have pressed the pause key.
- Each player commands whole tanks with their crews, and starts in one of his own.
- Drive and fire with Direct Control. The seats of the crew work in the player's own game only: a guest who drives from
  the driver's seat is moved back, and his shots from the gunner's seat do not fly.
- The keys of the game, such as `Esc` and `Pause`, work again after Direct Control has released the unit.

## No connection

The mod finds the public address of both players and opens a way through their routers. There is no server in between,
so it fails when both routers give each connection another port. This is common in mobile networks and some companies.

- Let the player with the simpler network open the server.
- Windows can ask if the game may use the network. The mod also works while Windows blocks incoming connections.
- A VPN that puts both PCs in one network, such as Tailscale or ZeroTier, also works.

"Wrong password, or the server is full" is one message, because the host does not say which.

## Safety

- The players send orders and numbers only. No file goes from one PC to another.
- A PC takes no order from a guest for units that are not his.
- Cheats of other mods are off unless the host allows them.
- The host can switch the mod Direct Control off for all players: `Allow Direct Control` under `Own server`. It is on at first.
- The password protects against strangers. A false server with a copied name gets a proof of the typed password,
  and can try passwords against it. Use a password that has no other use.

## Settings

`modkit/mods/multiplayer.ini` in the game folder keeps the page of the menu. The line `hub=https://...` under
`[multiplayer]` chooses another server list.
