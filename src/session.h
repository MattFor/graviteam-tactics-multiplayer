// What the players of one server share, and how it goes from the menu to the battle: two processes of the game.
#pragma once
#include "net.h"

struct player
{
	char    name[25];
	uint8_t used, ready, side; // side 0: the one that the mission gives to the player
	uint8_t ticket[16];        // only its owner and the host know it: his seat in the battle
	int     peer;              // of the net, -1 while he is not connected. Host only
};

struct session
{
	static const int most = net_max_peers + 1;

	bool        host;
	uint16_t    port;
	uint8_t     secret[32];   // host: of the key for the battle; the lobby has another one
	uint8_t     server[16];   // the id from the hub
	uint8_t     host_key[32]; // the public half, for the others
	char        password[33];
	bool        versus, cheats, control; // control: the players may steer units themselves
	int         me;                      // the own place in players; the host has 0
	player      players[most];
	net_address ends[most]; // where the others are, as in players. A guest knows only the host
};

// The battle process gets the session as text in its environment, so it is never on the disk.
void session_save( const session& s );
bool session_load( session& s ); // and removes it: a battle that starts later is no multiplayer battle
