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
#include <windows.h>

namespace
{
	const gtm_api* gt;
	bool           is_dec27;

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

void engine_init( void* base_shell )
{
#ifdef _WIN64
	auto base = ( uint8_t* )base_shell;
	auto nt   = base ? ( IMAGE_NT_HEADERS* )( base + ( ( IMAGE_DOS_HEADER* )base )->e_lfanew ) : nullptr;
	is_dec27  = nt && nt->FileHeader.TimeDateStamp == 0x6b3044a6;
#else
	( void )base_shell;
#endif
}

bool engine_dec27()
{
	return is_dec27;
}

extern "C" __declspec( dllexport ) int gtm_mod_init( const gtm_api* api )
{
	if ( api->version < 4 )
	{
		api->log( "multiplayer: this mod needs the modkit 1.3.0 or later" );
		return 1;
	}
	gt = api;
	engine_init( gt->module( "base_shell" ) );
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
