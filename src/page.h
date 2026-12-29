// The Multiplayer page in the options menu of the mods: the server list, the settings of an own server, the lobby.
#pragma once
#include "gtmod.h"
#include <windows.h>

namespace page
{
	const int most_servers = 12, most_players = 8, most_missions = 64;

	struct mission
	{
		char name[33];       // the file without its ending, also the name on the network
		char file[MAX_PATH]; // from the game folder
	};

	struct settings
	{
		const char*    player;   // the name the others see
		const char*    server;   // the name in the list
		const char*    password; // "" for none
		const mission* what;
		int            players;
		bool           versus, cheats, control;
	};

	struct actions
	{
		void ( *refresh )();
		void ( *join )( int server, const char* password );
		void ( *host )( const settings& s );
		void ( *ready )();
		void ( *side )();
		void ( *begin )();
		void ( *leave )();
	};

	void     start( const gtm_api* api, const actions& what );
	settings chosen();

	// The lines of the server list, and what the page says below them.
	void servers( const char ( *lines )[80], int count );
	void status( const char* fmt, ... );
	// Shows the lobby with one line for each player instead of the list. count 0 goes back to the list.
	// For tests: "press LABEL" does what a click on this row does, anything else prints the rows.
	void test( const char* args, char* reply, size_t size );
	void lobby( const char* title, const char ( *lines )[80], int count, bool host, bool versus );
} // namespace page
