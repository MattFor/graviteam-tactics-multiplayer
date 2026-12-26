#include "orders.h"
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace
{
	const gtm_api* gt;
	orders::order  last;
	bool           hold; // test: catch the orders and do not carry them out

	bool given( const orders::order& o )
	{
		last = o;
		gt->log( "order %u, %u units, first %u/%08x, to %.1f %.1f %.1f, target %u, extra %d, queued %d%s", o.type, o.count, o.units[0].uid, o.units[0].code, ( double )o.place[0], ( double )o.place[1], ( double )o.place[2], o.target.uid, o.has_extra, o.queued, hold ? ", held" : "" );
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
		else
		{
			snprintf( reply, size, "error: units | hold 0|1 | again DX DZ" );
		}
	}
} // namespace

extern "C" __declspec( dllexport ) int gtm_mod_init( const gtm_api* api )
{
	gt = api;
	gt->on_message( "i_gamecam", "gamecam", "tick", GTM_AFTER, frame, nullptr );
	gt->add_command( "mp", "hold 0|1 | again DX DZ: tests for the orders", command, nullptr );
	return 0;
}
