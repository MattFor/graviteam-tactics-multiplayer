# Graviteam Tactics Multiplayer

[![CI](https://github.com/MattFor/graviteam-tactics-multiplayer/actions/workflows/ci.yml/badge.svg)](https://github.com/MattFor/graviteam-tactics-multiplayer/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/MattFor/graviteam-tactics-multiplayer)](https://github.com/MattFor/graviteam-tactics-multiplayer/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![|](https://img.shields.io/badge/-6e7681?style=flat)
[![Discord](https://img.shields.io/badge/Discord-5865F2?logo=discord&logoColor=white)](https://discord.gg/T2yNra8A9x)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/mattfor)

Mod for Graviteam Tactics and Steel Armor: Blaze of War that lets 2 to 8 players fight a battle over the internet.

![Four views of the mod: the list of servers, the lobby with two players, the deployment, and the views of both players in the same battle](docs/images/showcase.png)

## Features

- Together against the computer, or one side against the other, in the missions that come with the game.
- The list of servers and the lobby are in the main menu. [The same list on the web](https://tactics.mattfor.com).
- All players place their squads at the same time. Each one commands his own platoons.
- Direct Control works: the others see the steered vehicle or soldier.
- The connection goes from player to player and is encrypted. A server can have a password.

## Requirements

- Graviteam Tactics: Tunisia 1943 or Mius-Front, or Steel Armor: Blaze of War, from Steam. All players need the same
  game. The games are tested on Windows 11 and on Linux with Proton, battles in Steel Armor on Linux only.
- [Graviteam Tactics Modkit](https://github.com/MattFor/graviteam-tactics-modkit) 1.5.0 or later, which loads the mod.
  It cannot be installed together with the co-op mod gtmf-coop: both have a file `dinput8.dll`.

Battles are tested with up to three players so far. The mod plays the missions of the game, not its campaigns.

## Install

Run this in the game folder (Steam: Manage, Browse local files). The first zip is the modkit:

```sh
curl -LO https://github.com/MattFor/graviteam-tactics-modkit/releases/latest/download/graviteam-tactics-modkit.zip
curl -LO https://github.com/MattFor/graviteam-tactics-multiplayer/releases/latest/download/graviteam-tactics-multiplayer.zip
unzip graviteam-tactics-modkit.zip
unzip graviteam-tactics-multiplayer.zip
```

Steel Armor needs the two zips with `-steel-armor` in the name.

On Windows, extract both zips into the game folder and start the game as usual.

On Linux, set the Steam launch options to `WINEDLLOVERRIDES="dinput8,dbghelp,x3daudio1_7=n,b" %command%` for the first start.
The modkit saves this setting. Then clear the launch options.

## Usage

1. In the main menu, click `MULTIPLAYER`.
2. Choose a server, or set a battle and press `Open the server`. The others then see it in their list.
3. In the lobby, choose a side and press `Ready`. The host starts the battle.
4. Place the squads, then start the battle with the pause key. It begins when all players have done this.

Only the host can stop the time. If a player leaves, the host or the computer gets his platoons.

Players see each other's IP address, because the connection is direct. Some routers do not let two players connect.
[docs/playing.md](docs/playing.md) has the limits and what to do then, and the differences in Steel Armor.

## Building

It needs CMake and MinGW-w64. `src/gtmod.h` is a copy of the modkit's header. For Steel Armor: preset `mingw32`, folder
`build32`.

```sh
cmake --preset mingw && cmake --build --preset mingw
cmake --install build --prefix "GAME FOLDER"
```

[docs/design.md](docs/design.md) has the protocol and the safety rules, and [docs/hub.md](docs/hub.md) the server list.

## Removal

Delete `multiplayer.dll` and `multiplayer.ini` from `modkit/mods` in the game folder.

## License

MIT, see [LICENSE](LICENSE). By [MattFor](https://github.com/MattFor). The encryption is
[Monocypher](https://monocypher.org) under its [own licence](third_party/monocypher/LICENCE.md).

This project is not affiliated with [Graviteam](https://graviteam.com/). It holds no game files.
