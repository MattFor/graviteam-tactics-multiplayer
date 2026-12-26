#include "battle.h"
#include "orders.h"
#include "page.h"
#include "units.h"
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace
{
	const gtm_api* gt;
	orders::order  last;
	bool           hold; // test: catch the orders and do not carry them out

	uint32_t held_side = 99;

	bool given( const orders::order& o, uint32_t side )
	{
		last = o;
		if ( side == held_side )
		{
			static int blocked;
			gt->log( "blocked order %u of side %u, number %d", o.type, side, ++blocked );
			return true;
		}
		gt->log( "side %u order %u, %u units, first %u/%08x, to %.1f %.1f %.1f, target %u, extra %d, queued %d%s", side, o.type, o.count, o.units[0].uid, o.units[0].code, ( double )o.place[0], ( double )o.place[1], ( double )o.place[2], o.target.uid, o.has_extra, o.queued, hold ? ", held" : "" );
		return hold;
	}

	void frame( void*, void*, void* )
	{
		static bool ready;
		if ( !ready )
		{
			ready = orders::start( gt, given );
			gt->log( ready ? "the orders are hooked" : "no intereff yet" );
		}
	}

	void command( const char* args, char* reply, size_t size, void* )
	{
		float dx = 0, dz = 0;
		if ( !strncmp( args, "hold", 4 ) )
		{
			hold = strstr( args, "1" ) != nullptr;
			snprintf( reply, size, "ok" );
		}
		else if ( sscanf( args, "block %u", &held_side ) == 1 )
		{
			snprintf( reply, size, "ok" );
		}
		else if ( sscanf( args, "again %f %f", &dx, &dz ) == 2 )
		{
			orders::order o = last;
			o.place[0] += dx, o.place[2] += dz;
			void*       object = gt->find( "i_gamespec", "gamespec" );
			const char* wrong  = object ? orders::fault( o, *( uint32_t* )( ( char* )object + 0x260 ) ) : "no battle";
			snprintf( reply, size, "%s", wrong ? wrong : orders::carry_out( o ) ? "carried out"
			                                                                    : "refused by the engine" );
		}
		else if ( !strcmp( args, "units" ) )
		{
			int      count;
			uint32_t sum = orders::fingerprint( &count );
			snprintf( reply, size, "%d units, %08x", count, sum );
		}
		else if ( !strncmp( args, "start ", 6 ) )
		{
			char name[64], side[8] = "";
			sscanf( args, "start %63s %7s", name, side );
			auto image = battle::load( gt, name );
			bool good  = !image.empty() && ( strcmp( side, "other" ) || battle::other_side( image ) );
			SetEnvironmentVariableA( "GTM_MULTIPLAYER", "test 1 2 3" );
			snprintf( reply, size, "%d bytes, %s", ( int )image.size(), good && battle::begin( gt, image ) ? "started" : "not started" );
		}
		else if ( !strcmp( args, "moved" ) )
		{
			units::moved( reply, size );
		}
		else if ( strchr( args, ' ' ) )
		{
			units::test( args, reply, size );
		}
		else
		{
			snprintf( reply, size, "error: units | hold 0|1 | again DX DZ" );
		}
	}
} // namespace

extern "C" __declspec( dllexport ) int gtm_mod_init( const gtm_api* api )
{
	gt               = api;
	char session[64] = "";
	GetEnvironmentVariableA( "GTM_MULTIPLAYER", session, sizeof session );
	gt->log( "multiplayer: session \"%s\"", session );
	gt->on_message( "i_gamecam", "gamecam", "tick", GTM_AFTER, frame, nullptr );
	units::start( gt );
	page::start( gt, { []() { page::status( "refresh" ); const char l[2][80] = { "Evening battle   trbz02   1/4", "Second one   ls01   2/2   password" }; page::servers( l, 2 ); }, []( int i, const char* p ) { page::status( "join %d with %d letters", i, ( int )strlen( p ) ); }, []( const page::settings& s ) { gt->log( "host %s: %s, %s, %d players, versus %d", s.player, s.server, s.what->file, s.players, s.versus ); const char l[1][80] = { "MattFor   host" }; page::lobby( s.server, l, 1, true ); }, []() { page::status( "ready" ); }, []() { page::status( "start" ); }, []() { page::lobby( "", nullptr, 0, false ); } } );
	gt->add_command( "mp", "hold 0|1 | again DX DZ: tests for the orders", command, nullptr );
	return 0;
}
