// Graviteam Tactics Multiplayer: the menu process shows the servers, the battle process plays.
#include "battle.h"
#include "engine.h"
#include "lobby.h"
#include "menu-line.h"
#include "orders.h"
#include "page.h"
#include "placement.h"
#include "play.h"
#include "shots.h"
#include "units.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <windows.h>

namespace
{
	const gtm_api* gt;

	// The game draws nothing while another window is in front, but the lobby must go on.
	void CALLBACK background( HWND, UINT, UINT_PTR, DWORD )
	{
		lobby::frame();
	}

	void render( void*, void*, void* )
	{
		lobby::frame();
		menu_line::frame();
	}

	void page_command( const char* args, char* reply, size_t size, void* )
	{
		page::test( args, reply, size );
	}

	void command( const char* args, char* reply, size_t size, void* )
	{
		char     name[64];
		float    x, z;
		unsigned squad;
		if ( sscanf( args, "spot %x %f %f", &squad, &x, &z ) == 3 )
		{
			snprintf( reply, size, "%s", placement::click( squad, x, z ) ? "placed" : "refused" );
		}
		else if ( sscanf( args, "go %63s %f %f", name, &x, &z ) == 3 )
		{
			void* vehicle = gt->find( "i_techn", name );
			snprintf( reply, size, "%s", vehicle ? orders::drive( vehicle, x, z ) : "no such vehicle" );
		}
		else if ( !strcmp( args, "list" ) )
		{
			units::list( "modkit\\units.txt", reply, size );
		}
		else if ( !strcmp( args, "shots" ) )
		{
			shots::test( reply, size );
		}
		else if ( strchr( args, ' ' ) )
		{
			units::test( args, reply, size );
		}
		else
		{
			play::command( args, reply, size );
		}
	}
} // namespace

#ifdef _WIN64
asm( ".section .rdata,\"dr\"\n"
     "	.balign 16\n"
     "engine_map:\n"
     "	.incbin \"" ENGINE_MAP "\"\n"
     "engine_map_end:\n"
     "	.text" );
extern "C" const char engine_map[], engine_map_end[];

bool engine_init( const gtm_api* api )
{
	std::vector<gtm_found> found;
	for ( place* p = place::first; p; p = p->next )
	{
		found.push_back( { p->name, 0 } );
	}
	const int lost = api->engine_find( engine_map, ( size_t )( engine_map_end - engine_map ), found.data(), ( int )found.size() );
	size_t    i    = 0;
	for ( place* p = place::first; p; p = p->next )
	{
		p->value = found[i++].value;
	}
	return !lost;
}

// The modkit refuses a multiplayer.dll without it: versions before 1.6.0 write to wrong places in a new build of the game.
extern "C" __declspec( dllexport ) const int gtm_mod_finds_engine = 1;
#else
bool engine_init( const gtm_api* )
{
	return true;
}
#endif

extern "C" __declspec( dllexport ) int gtm_mod_init( const gtm_api* api )
{
	if ( api->version < 5 )
	{
		api->log( "multiplayer: this mod needs the modkit 1.5.0 or later" );
		return 1;
	}
	gt = api;
	if ( !engine_init( gt ) )
	{
		gt->log( "multiplayer: this build of the game is too different: the mod stays off until it is updated" );
		return 1;
	}
	static session s;
	units::start( gt );
	gt->add_command( "mp", "the state of the multiplayer battle, for tests", command, nullptr );
	if ( session_load( s ) )
	{
		play::start( gt, s );
	}
	else if ( armor ? strstr( GetCommandLineA(), "topgame" ) != nullptr : !strstr( GetCommandLineA(), "tacgame" ) ) // Steel Armor starts its menu as a second process
	{
		gt->add_command( "lobby", "the page in the menu, for tests: lobby | lobby press LABEL", page_command, nullptr );
		lobby::start( gt );
		menu_line::start( gt );
		gt->on_message( "i_cursor", "cursor", "render", GTM_AFTER, render, nullptr );
		SetTimer( nullptr, 0, 100, background );
	}
	return 0;
}
