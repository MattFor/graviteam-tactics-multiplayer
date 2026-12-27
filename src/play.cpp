#include "play.h"
#include "engine.h"
#include "orders.h"
#include "placement.h"
#include "shots.h"
#include "units.h"
#include "wire.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <windows.h>

namespace
{
	enum message : uint8_t
	{
		hello = 1, // guest: seat, ticket, fingerprint
		owners,    // host: who has which platoon
		ready,     // guest: he has placed his units
		run,       // host: the battle runs or waits
		give,      // an order: from a guest a wish, from the host a fact
		damage,    // host: the damage of one vehicle
		places,    // host, unreliable: where units are. Guest: the same for his own, in the deployment
		steer,     // everybody, unreliable: what this player steers himself. The host sends it on
		over,      // host: the battle has ended
		spot,      // everybody: where a squad stands in the deployment
		fired      // host: shells, and unreliable: bullets
	};

	const size_t timer_vt_pause   = offset( 0x28, 0x1c ); // void( ctrltimer, u8 )
	const size_t timer_paused     = offset( 0x298, 0x110 );
	const char*  pause_key_in     = armor ? "adv_game" : "adv_interf";
	const size_t pause_key_code[] = { offset( 0x43d70, 0xb0410 ), offset( 0x43fe0, 0xb055a ) }; // what the pause key does
	const size_t do_pause         = 0xb03e0;                                                    // Steel Armor, adv_game: void( intereff, void*, float[3] ), the pause key as long as the last number is below 0
	const size_t gamespec_side    = offset( 0x260, 0x274 );                                     // and the enemy's
	const size_t gamespec_vt_pace = offset( 0xa0, 0x64 );                                       // void( gamespec, int ): 0 is normal speed
	const size_t trigman_end_in   = offset( 0x2a8, 0x2e30 );                                    // float seconds, -1 without an end in sight
	const size_t trigman_over     = offset( 0xf51, 0x2e6c );                                    // u8
	const size_t window_goes_on   = offset( 0x2a9, 0x12b );                                     // u8, the engine's option lost_fwork: work while another window is in front
	const size_t cocpits_tank     = 0x1e0;                                                      // Steel Armor, u32: the player sits in this one of the tanks
	const size_t cocpits_tanks    = 0x208;                                                      // tank[], and the count at + 8
	const size_t tank_size        = 0x7b0;
	const size_t tank_techn       = 0x50;
	const size_t cocpits_vt_sit   = 0x18; // void( cocpits, u32 )
	const int    most_platoons    = 256;

	const gtm_api* gt;
	session        s;
	net*           link;
	bool           on;          // the session lives: false after the host has gone
	bool           set_up;      // the units are known
	bool           running;     // the battle has begun
	bool           deploys;     // the players place their squads
	bool           ended;       // host: told the others. Guest: may end
	bool           allowed;     // the engine may change the pause now
	bool           waiting;     // guest: said that he is ready
	bool           seated;      // Steel Armor: this player is in a tank of his own
	unsigned       waits_since; // host: since he is ready
	uint32_t       sides[2];    // of the engine, in the order of player::side
	unsigned       last_places, last_deploy, last_steer, last_damage, last_seen[session::most], joining /* since when the guest tries */, last_held;
	int            rides, last_trigger;
	uint32_t       steer_number, places_number, steer_seen[session::most], places_seen[session::most];
	int            packets[session::most];        // places from a guest since the last 100 ms
	int            refused[session::most];        // orders of a guest over his limit
	unsigned       expected, came[net_max_peers]; // host: waits for the players; when a peer connected, 0 after he showed his ticket
	float          budget[session::most];         // orders a guest may give now
	char           note_text[120];
	unsigned       note_until;

	struct
	{
		uint32_t platoon;
		uint8_t  owner;
	} platoons[most_platoons];
	int platoon_count;

	void( ENGINE* engine_pause )( void*, char );
	void( ENGINE* engine_pace )( void*, int );

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	__attribute__( ( format( printf, 1, 2 ) ) ) void note( const char* fmt, ... )
	{
		char    text[sizeof note_text];
		va_list args;
		va_start( args, fmt );
		vsnprintf( text, sizeof text, fmt, args );
		va_end( args );
		if ( strcmp( text, note_text ) || ( int )( GetTickCount() - note_until ) > 0 )
		{
			gt->log( "multiplayer: %s", text );
		}
		memcpy( note_text, text, sizeof text );
		note_until = GetTickCount() + 6000;
	}

	// The host waited a minute: he may begin without the players who are not ready.
	bool late()
	{
		return s.players[0].ready && GetTickCount() - waits_since > 60000;
	}

	void send( const writer& w, bool reliable = true, int except = 0 )
	{
		if ( !s.host )
		{
			net_send( link, 0, reliable, w.data(), w.size() );
			return;
		}
		for ( int i = 1; i < session::most; ++i )
		{
			if ( s.players[i].peer >= 0 && i != except )
			{
				net_send( link, s.players[i].peer, reliable, w.data(), w.size() );
			}
		}
	}

	uint8_t owner_of( const orders::unit& u )
	{
		for ( int i = 0; i < platoon_count; ++i )
		{
			if ( platoons[i].platoon == units::platoon( u.code ) )
			{
				return platoons[i].owner;
			}
		}
		return 0;
	}

	uint8_t owner_of( uint32_t code )
	{
		return owner_of( orders::unit{ 0, code } );
	}

	bool owns( int who, const orders::order& o )
	{
		return std::all_of( o.units, o.units + o.count, [&]( const orders::unit& u ) { return owner_of( u ) == who; } );
	}

	void put_order( writer& w, const orders::order& o )
	{
		w.put( ( uint8_t )give ).put( ( uint8_t )o.type ).put( o.queued ).put( o.has_extra );
		for ( int i = 0; i < 4; ++i )
		{
			w.put( o.place[i] ).put( o.direction[i] );
		}
		for ( uint32_t extra : o.extra )
		{
			w.put( extra );
		}
		w.put( o.target.uid ).put( o.target.code ).put( ( uint8_t )o.count );
		for ( uint32_t i = 0; i < o.count; ++i )
		{
			w.put( o.units[i].uid ).put( o.units[i].code );
		}
	}

	bool get_order( reader& r, orders::order& o )
	{
		o           = {};
		o.type      = r.get<uint8_t>();
		o.queued    = r.get<uint8_t>() != 0;
		o.has_extra = r.get<uint8_t>() != 0;
		for ( int i = 0; i < 4; ++i )
		{
			o.place[i] = r.number(), o.direction[i] = r.number();
		}
		for ( uint32_t& extra : o.extra )
		{
			extra = r.get<uint32_t>();
		}
		// what the interface can give: the shape, the density and the rows of a formation, and ten marks
		o.extra[0] = 0, o.extra[1] = std::min( o.extra[1], 2u ), o.extra[2] = std::min( o.extra[2], 2u ), o.extra[3] = std::clamp( o.extra[3], 1u, 3u ), o.extra[4] &= armor ? 0x01010101 : 0x100003ff;
		for ( int i = 5; i < orders::extras; ++i )
		{
			o.extra[i] &= 0x01010101;
		}
		float area[4];
		if ( !gt->battle_area( area ) )
		{
			o.place[0] = std::clamp( o.place[0], area[0] - 2000, area[2] + 2000 );
			o.place[2] = std::clamp( o.place[2], area[1] - 2000, area[3] + 2000 );
		}
		o.target.uid = r.get<uint32_t>(), o.target.code = r.get<uint32_t>();
		o.count = r.get<uint8_t>();
		for ( uint32_t i = 0; i < o.count && i < orders::max_units; ++i )
		{
			o.units[i].uid = r.get<uint32_t>(), o.units[i].code = r.get<uint32_t>();
		}
		return r.done() && o.count && o.count <= orders::max_units;
	}

	bool may_place( uint32_t squad )
	{
		uint8_t who = owner_of( squad );
		if ( !on || !platoon_count || who == s.me || ( s.host && who == 255 ) )
		{
			return true;
		}
		who < session::most ? note( "%s commands this platoon", s.players[who].name ) : ( void )0;
		return false;
	}

	void put_spot( writer& w, const placement::spot& p )
	{
		w.put( ( uint8_t )spot ).put( p.squad ).put( p.x ).put( p.z ).put( p.direction ).put( p.seated );
	}

	bool get_spot( reader& r, placement::spot& p )
	{
		p.squad = r.get<uint32_t>(), p.x = r.number(), p.z = r.number(), p.direction = r.get<uint8_t>() & 7, p.seated = r.get<uint8_t>() & 1;
		return r.done();
	}

	// Each order of the engine comes here first.
	bool given( const orders::order& o, bool by_player )
	{
		if ( !on || !set_up || ( o.type >= 26 && o.type <= 30 ) ) // the deployment has its own messages
		{
			return false;
		}
		if ( by_player && !owns( s.me, o ) )
		{
			int who = owner_of( o.units[0] );
			note( "%s commands this platoon", who < session::most && s.players[who].used ? s.players[who].name : "Another player" );
			return true;
		}
		if ( s.host || by_player )
		{
			writer w;
			put_order( w, o );
			send( w );
		}
		return !s.host; // a guest carries out what the host sends back
	}

	// ---- the start, the pause and the end

	void pause( bool on_now )
	{
		void* timer = gt->find( "i_ctrltimer", "ctrltimer" );
		if ( !timer || !engine_pause )
		{
			return;
		}
		allowed = true;
		if ( armor && set_up && ( at<uint8_t>( timer, timer_paused ) != 0 ) != on_now )
		{
			// more than the timer changes with it: the sound, and at the first time the start of the mission
			float pressed[3] = { 0, 0, -1 };
			( ( void ( * )( void*, void*, float* ) )( ( char* )gt->module( pause_key_in ) + do_pause ) )( gt->find( "i_intereff", "intereff" ), nullptr, pressed );
		}
		else
		{
			engine_pause( timer, on_now );
		}
		allowed = false;
	}

	void tell_run( bool runs )
	{
		writer w;
		w.put( ( uint8_t )run ).put( ( uint8_t )runs );
		send( w );
	}

	void send_owners();

	// Host: a side without people goes back to the computer, else the host takes the platoons.
	void remove( int i )
	{
		bool more         = false;
		s.players[i].used = 0, s.players[i].peer = -1;
		for ( const player& p : s.players )
		{
			more |= p.used && p.side == s.players[i].side;
		}
		uint8_t heir = more ? 0 : 255;
		for ( int k = 1; k < session::most; ++k )
		{
			heir = more && s.players[0].side != s.players[i].side && s.players[k].used && s.players[k].side == s.players[i].side ? ( uint8_t )k : heir;
		}
		for ( int k = 0; k < platoon_count; ++k )
		{
			platoons[k].owner = platoons[k].owner == i ? heir : platoons[k].owner;
		}
		more ? ( void )0 : units::commanded( sides[s.players[i].side], false );
		gt->hand_set( i, nullptr );
		note( "%s left", s.players[i].name );
		send_owners();
	}

	void try_begin()
	{
		if ( running || !s.players[0].ready )
		{
			return;
		}
		for ( const player& p : s.players )
		{
			if ( p.used && !p.ready )
			{
				return note( "Waiting for %s. After a minute, the start key begins without them", p.name );
			}
		}
		running = true;
		tell_run( true );
		pause( false );
		note( "All players are ready" );
	}

	void join( const char* text )
	{
		net_join( link, s.server, s.password, s.host_key, s.ends, 1 );
		note( text, s.players[0].name );
	}

	void say_ready()
	{
		uint8_t is_ready = ready;
		net_send( link, 0, true, &is_ready, 1 );
	}

	// The result is on the screen: from now on each player is alone.
	bool finished()
	{
		void* trigman = gt->find( "i_trigman", "trigman" );
		return trigman && at<uint8_t>( trigman, trigman_over );
	}

	void ENGINE on_pause( void* timer, char wanted )
	{
		// the mission's script starts and stops the time too: only the key of a player says that he is ready
		size_t from   = ( size_t )( ( char* )__builtin_return_address( 0 ) - ( char* )gt->module( pause_key_in ) );
		bool   by_key = from >= pause_key_code[0] && from < pause_key_code[1];
		if ( allowed || !on || !set_up || finished() )
		{
			return engine_pause( timer, wanted );
		}
		bool is = at<uint8_t>( timer, timer_paused ) != 0;
		if ( s.host && running )
		{
			if ( is != ( wanted != 0 ) )
			{
				tell_run( !wanted );
			}
			return engine_pause( timer, wanted );
		}
		if ( s.host )
		{
			if ( !wanted && by_key )
			{
				for ( int i = 1; late() && i < session::most; ++i )
				{
					if ( s.players[i].used && !s.players[i].ready )
					{
						int peer = s.players[i].peer;
						remove( i );
						net_drop( link, peer );
					}
				}
				waits_since        = s.players[0].ready ? waits_since : GetTickCount();
				s.players[0].ready = 1;
				try_begin();
			}
			return;
		}
		if ( running )
		{
			return by_key ? note( "Only the host can stop the battle" ) : ( void )0;
		}
		if ( !wanted && by_key && !waiting )
		{
			waiting = true;
			say_ready();
			note( "Ready. Waiting for the others" );
		}
	}

	void ENGINE on_pace( void* gamespec, int level )
	{
		engine_pace( gamespec, on ? 0 : level );
	}

	void alone( const char* why )
	{
		note( "%s. The battle goes on without the others", why );
		on = false;
		shots::set( shots::off );
		s.host ? ( void )0 : units::back_to_guns();
		gt->session( 0 );
		for ( int i = 1; i < session::most; ++i )
		{
			gt->hand_set( i, nullptr );
		}
		pause( false );
	}

	// ---- the units of each player

	void send_owners()
	{
		writer w;
		w.put( ( uint8_t )owners ).put( ( uint8_t )platoon_count );
		for ( int i = 0; i < platoon_count; ++i )
		{
			w.put( platoons[i].platoon ).put( platoons[i].owner );
		}
		send( w );
	}

	void share_out()
	{
		static void* list[4096];
		platoon_count = 0;
		for ( const char* kind : { "i_techn", "i_human" } )
		{
			int found = std::min( gt->units( kind, list, 4096 ), 4096 );
			for ( int i = 0; i < found; ++i )
			{
				uint32_t name = units::platoon( orders::name_of( list[i] ).code ), side = units::side( list[i] );
				bool     known = std::any_of( platoons, platoons + platoon_count, [&]( auto& p ) { return p.platoon == name; } );
				if ( !known && platoon_count < most_platoons )
				{
					// the owner is the side first
					platoons[platoon_count++] = { name, ( uint8_t )( side == sides[0] ? 0 : side == sides[1] ? 1
					                                                                                         : 2 ) };
				}
			}
		}
		std::sort( platoons, platoons + platoon_count, []( auto& a, auto& b ) { return a.platoon < b.platoon; } );
		for ( uint8_t side = 0; side < 2; ++side )
		{
			uint8_t people[session::most];
			int     count = 0, next = 0;
			for ( int i = 0; i < session::most; ++i )
			{
				if ( s.players[i].used && s.players[i].side == side )
				{
					people[count++] = ( uint8_t )i;
				}
			}
			for ( int i = 0; i < platoon_count; ++i )
			{
				if ( platoons[i].owner == side && !( platoons[i].platoon >> 31 ) )
				{
					platoons[i].owner = count ? people[next++ % count] : 255;
					platoons[i].platoon |= 1u << 31; // done
				}
			}
			if ( count )
			{
				units::commanded( sides[side], true ); // the computer leaves them alone
			}
		}
		for ( int i = 0; i < platoon_count; ++i )
		{
			platoons[i].owner = platoons[i].platoon >> 31 ? platoons[i].owner : 255;
			platoons[i].platoon &= ~( 1u << 31 );
		}
	}

	// Steel Armor puts each player into the same tank of the mission: this one goes on to his own. False: nobody has a tank yet.
	bool own_tank()
	{
		void*    cocpits = gt->find( "i_cocpits", "cocpits" );
		uint32_t count = cocpits ? at<uint32_t>( cocpits, cocpits_tanks + 8 ) : 0, now = cocpits ? at<uint32_t>( cocpits, cocpits_tank ) : 0;
		if ( now >= count )
		{
			return false;
		}
		for ( uint32_t k = 0; k < count; ++k )
		{
			uint32_t i = ( now + k ) % count;
			if ( owner_of( orders::name_of( at<void*>( at<char*>( cocpits, cocpits_tanks ) + i * tank_size, tank_techn ) ) ) == s.me )
			{
				at<void( ENGINE* )( void*, uint32_t )>( at<void*>( cocpits, 0 ), cocpits_vt_sit )( cocpits, i );
				break;
			}
		}
		return true;
	}

	// ---- messages

	// The own player is 0 for the modkit, so the host gets the free number on the PC of a guest.
	int hand_of( int who )
	{
		return who ? who : s.me;
	}

	// Steel Armor: a tank gun loads for many seconds, and here it can be ready a moment later than on the player's PC. So
	// this PC pulls the trigger until the shell leaves the gun, for 2 seconds at most.
	void until_it_fires( int who, gtm_hand& h )
	{
		static struct
		{
			unsigned time; // of the pull, 0 without one
			bool     down;
			int      shots;
		} pulls[session::most];
		auto&             pull = pulls[who];
		gtm_vehicle_state car;
		if ( !h.vehicle || gt->vehicle_state( h.vehicle, &car ) )
		{
			pull = {};
			return;
		}
		if ( h.drive.fire && !pull.down )
		{
			pull.time = GetTickCount() | 1, pull.shots = car.shots;
		}
		pull.down    = h.drive.fire;
		pull.time    = car.shots == pull.shots && GetTickCount() - pull.time < 2000 ? pull.time : 0;
		h.drive.fire = pull.down || pull.time;
	}

	bool steered( int who, reader& r )
	{
		gtm_hand     h      = {};
		uint32_t     number = r.get<uint32_t>();
		orders::unit car, man, rider, ride;
		for ( orders::unit* u : { &car, &man, &rider, &ride } )
		{
			u->uid = r.get<uint32_t>(), u->code = r.get<uint32_t>();
		}
		units::get_hand( r, h );
		if ( !r.done() || ( int32_t )( number - steer_seen[who] ) <= 0 )
		{
			return false;
		}
		steer_seen[who] = number, last_seen[who] = GetTickCount();
		h.vehicle = car.uid && owner_of( car ) == who ? orders::find( car ) : nullptr;
		h.soldier = man.uid && owner_of( man ) == who ? orders::find( man ) : nullptr;
		h.rider   = rider.uid && owner_of( rider ) == who ? orders::find( rider ) : nullptr;
		h.ride    = ride.uid ? orders::find( ride ) : nullptr;
		if ( ride.uid && ( !h.ride || !h.rider || units::side( h.ride ) != sides[s.players[who].side] || !units::close( h.rider, h.ride ) ) )
		{
			h.rider = nullptr;
		}
		if ( armor )
		{
			until_it_fires( who, h );
		}
		gt->hand_set( hand_of( who ), &h );
		return true;
	}

	void from_guest( const net_event& e )
	{
		reader  r( e.data, e.size );
		uint8_t kind = r.get<uint8_t>();
		int     who  = 0;
		for ( int i = 1; i < session::most; ++i )
		{
			who = s.players[i].used && s.players[i].peer == e.peer ? i : who;
		}
		if ( kind == hello && !who )
		{
			uint8_t seat = r.get<uint8_t>(), ticket[16];
			r.raw( ticket, sizeof ticket );
			uint32_t sum = r.get<uint32_t>();
			int      count;
			if ( !r.done() || !seat || seat >= session::most || !s.players[seat].used || s.players[seat].peer >= 0 || memcmp( ticket, s.players[seat].ticket, 16 ) )
			{
				gt->log( "multiplayer: somebody without a ticket for seat %d", seat );
				return net_drop( link, e.peer );
			}
			if ( sum != orders::fingerprint( &count ) )
			{
				note( "%s has other units: not the same game version", s.players[seat].name );
				return net_drop( link, e.peer );
			}
			s.players[seat].peer = e.peer, came[e.peer] = 0;
			note( "%s is here", s.players[seat].name );
			send_owners();
			placement::spot p;
			for ( int i = 0; deploys && placement::nth( i, p ); ++i )
			{
				if ( owner_of( p.squad ) != seat )
				{
					writer w;
					put_spot( w, p );
					net_send( link, e.peer, true, w.data(), w.size() );
				}
			}
			return;
		}
		if ( !who )
		{
			return net_drop( link, e.peer );
		}
		if ( kind == ready && r.done() )
		{
			s.players[who].ready = 1;
			return try_begin();
		}
		if ( kind == steer && !e.reliable )
		{
			r.get<uint8_t>(); // whom he says he is does not matter
			if ( GetTickCount() - last_seen[who] >= 20 && steered( who, r ) )
			{
				writer w;
				w.put( kind ).put( ( uint8_t )who ).raw( e.data + 2, ( size_t )e.size - 2 );
				send( w, false, who );
			}
			return;
		}
		if ( kind == places && !e.reliable )
		{
			uint32_t number = r.get<uint32_t>();
			if ( deploys && ++packets[who] <= 4 && ( int32_t )( number - places_seen[who] ) > 0 )
			{
				places_seen[who] = number;
				units::take_deployment( r, [&]( uint32_t code, float x, float z ) { return owner_of( code ) == who && placement::inside( code & ~31u, x, z ); } );
			}
			return;
		}
		if ( kind == spot )
		{
			placement::spot p;
			if ( !get_spot( r, p ) )
			{
				return net_drop( link, e.peer );
			}
			if ( !deploys || budget[who] < 1 )
			{
				return;
			}
			bool good = owner_of( p.squad ) == who && placement::put( p );
			budget[who] -= 1;
			writer w;
			if ( good )
			{
				put_spot( w, p );
				send( w, true, who );
			}
			else if ( placement::now( p.squad, p ) )
			{
				put_spot( w, p );
				net_send( link, e.peer, true, w.data(), w.size() );
			}
			return;
		}
		orders::order o;
		if ( kind != give || !get_order( r, o ) || refused[who] > 200 )
		{
			return net_drop( link, e.peer );
		}
		if ( budget[who] < 1 )
		{
			++refused[who];
			return;
		}
		budget[who] -= 1; // a wrong order costs the same, for the check is work too
		const char* wrong = owns( who, o ) ? orders::fault( o, sides[s.players[who].side] ) : "not his units";
		if ( wrong )
		{
			return gt->log( "multiplayer: order %u of player %d refused: %s", o.type, who, wrong );
		}
		if ( orders::carry_out( o ) )
		{
			writer w;
			put_order( w, o );
			send( w );
		}
	}

	void from_host( const net_event& e )
	{
		reader  r( e.data, e.size );
		uint8_t kind = r.get<uint8_t>();
		switch ( kind )
		{
			case owners:
			{
				int count = r.get<uint8_t>();
				for ( int i = 0; i < count; ++i )
				{
					platoons[i].platoon = r.get<uint32_t>(), platoons[i].owner = r.get<uint8_t>();
				}
				platoon_count = r.done() ? count : 0;
				seated        = false;
				break;
			}
			case run:
			{
				bool runs = r.get<uint8_t>() != 0;
				if ( r.done() )
				{
					running ? ( void )0 : note( "The battle begins" );
					running = true;
					pause( !runs );
				}
				break;
			}
			case give:
			{
				orders::order o;
				void*         first = get_order( r, o ) ? orders::find( o.units[0] ) : nullptr;
				// the host decides, but this PC still takes no order that the engine cannot
				if ( first && !orders::fault( o, units::side( first ) ) )
				{
					orders::carry_out( o );
				}
				break;
			}
			case damage:
			{
				orders::unit u;
				u.uid = r.get<uint32_t>(), u.code = r.get<uint32_t>();
				int            size  = r.get<uint16_t>();
				const uint8_t* bytes = r.rest( size );
				void*          car   = r.done() ? orders::find( u ) : nullptr;
				if ( car && gt->unit_damage_set( car, bytes, size ) )
				{
					gt->log( "multiplayer: the damage of %s does not fit", gt->unit_name( car ) );
				}
				break;
			}
			case places:
			{
				uint32_t number = r.get<uint32_t>();
				if ( ( int32_t )( number - places_number ) > 0 )
				{
					places_number = number;
					auto others   = []( uint32_t code, float, float ) { return owner_of( code ) != s.me; };
					deploys ? units::take_deployment( r, others ) : units::take_places( r );
				}
				break;
			}
			case spot:
			{
				placement::spot p;
				deploys&& get_spot( r, p ) ? ( void )placement::put( p ) : ( void )0;
				break;
			}
			case steer:
			{
				int who = r.get<uint8_t>();
				who < session::most&& who != s.me ? ( void )steered( who, r ) : ( void )0;
				break;
			}
			case fired:
				shots::take( r );
				break;
			case over:
				ended = true;
				pause( false );
				break;
			default:
				break;
		}
	}

	void events()
	{
		net_poll( link );
		net_event e;
		while ( on && net_next( link, e ) )
		{
			if ( e.kind == net_kind::connected && !s.host )
			{
				int      count;
				uint32_t sum = orders::fingerprint( &count );
				writer   w;
				w.put( ( uint8_t )hello ).put( ( uint8_t )s.me ).raw( s.players[s.me].ticket, 16 ).put( sum );
				net_send( link, 0, true, w.data(), w.size() );
				note( "Connected to %s", s.players[0].name );
				waiting ? say_ready() : ( void )0; // he pressed the key before the connection was there
			}
			else if ( e.kind == net_kind::connected )
			{
				came[e.peer] = GetTickCount() | 1;
			}
			else if ( e.kind == net_kind::message )
			{
				s.host ? from_guest( e ) : from_host( e );
			}
			else if ( e.kind == net_kind::failed && !s.host && GetTickCount() - joining < 90000 )
			{
				join( e.why == net_why::refused ? "%s refuses: wrong password, or no free place" : "No answer from %s yet" ); // his PC may still load
			}
			else if ( ( e.kind == net_kind::lost || e.kind == net_kind::failed ) && !s.host )
			{
				alone( e.kind == net_kind::lost ? "The host is gone" : "The host does not answer" );
			}
			else if ( e.kind == net_kind::lost )
			{
				for ( int i = 1; i < session::most; ++i )
				{
					if ( s.players[i].used && s.players[i].peer == e.peer )
					{
						remove( i );
						try_begin();
					}
				}
			}
		}
	}

	// ---- each frame

	void prepare()
	{
		void* gamespec = gt->find( "i_gamespec", "gamespec" );
		void* timer    = gt->find( "i_ctrltimer", "ctrltimer" );
		if ( !gamespec || !timer || !orders::start( gt, given ) || !shots::start( gt ) )
		{
			return;
		}
		uint32_t mine = at<uint32_t>( gamespec, gamespec_side ), theirs = at<uint32_t>( gamespec, gamespec_side + 4 );
		uint8_t  side = s.players[s.me].side & 1;
		sides[side] = mine, sides[!side] = theirs;
		engine_pause = ( decltype( engine_pause ) )gt->hook_vtable( at<void*>( timer, 0 ), timer_vt_pause, ( void* )on_pause );
		engine_pace  = ( decltype( engine_pace ) )gt->hook_vtable( at<void*>( gamespec, 0 ), gamespec_vt_pace, ( void* )on_pace );
		gt->session( GTM_SESSION | ( s.host ? 0 : GTM_GUEST ) | ( s.cheats ? GTM_CHEATS : 0 ) );
		pause( true );
		for ( player& p : s.players )
		{
			p.peer = -1, p.ready = 0;
		}
		if ( s.host )
		{
			share_out();
			net_host( link, s.server, s.password, session::most - 1 );
			note( armor ? "Waiting for the other players" : "Place the units, then start the battle" );
		}
		else
		{
			joining = GetTickCount();
			join( "Connecting to %s" );
		}
		placement::start( gt, may_place );
		set_up = true;
	}

	bool send_places( const units::filter& which )
	{
		writer w;
		w.put( ( uint8_t )places ).put( ++places_number );
		bool more = units::put_places( w, net_max_datagram, which );
		send( w, false );
		return more;
	}

	void deploy( unsigned time )
	{
		deploys = !running && ( deploys || placement::open() );
		if ( !deploys || time - last_deploy < 100 || ( !s.host && !platoon_count ) )
		{
			return;
		}
		last_deploy = time;
		for ( placement::spot p; placement::changed( p ); )
		{
			writer w; // the host sends back where a squad stands that a guest may not place
			put_spot( w, p );
			send( w );
		}
		auto mine = []( uint32_t code, float, float ) { return owner_of( code ) == s.me; };
		for ( int i = 0; !s.host && i < 4 && send_places( mine ); ++i )
		{
		}
	}

	void host_frame( unsigned time )
	{
		for ( int i = 0; i < net_max_peers; ++i )
		{
			if ( came[i] && ( int )( time - came[i] ) > 5000 )
			{
				came[i] = 0;
				net_drop( link, i );
			}
		}
		for ( int i = 1; !running && time - expected > 3000 && i < session::most; ++i )
		{
			if ( s.players[i].used && s.players[i].peer < 0 && s.ends[i].ip )
			{
				net_expect( link, &s.ends[i], 1 ); // his PC may load longer
			}
		}
		expected = time - expected > 3000 ? time : expected;
		if ( time - last_places >= 100 )
		{
			for ( float& b : budget )
			{
				b = std::min( b + ( float )( time - last_places ) * 0.004f, 40.0f );
			}
			last_places = time;
			std::fill( std::begin( packets ), std::end( packets ), 0 );
			auto all = []( uint32_t, float, float ) { return true; };
			for ( int i = 0; i < 4 && send_places( all ); ++i )
			{
			}
		}
		if ( time - last_damage >= 200 )
		{
			last_damage = time;
			orders::unit u;
			uint8_t      bytes[1024];
			for ( int size, sent = 0; sent < 8 && ( size = units::next_damage( u, bytes, sizeof bytes ) ) > 0; ++sent )
			{
				writer w;
				w.put( ( uint8_t )damage ).put( u.uid ).put( u.code ).put( ( uint16_t )size ).raw( bytes, ( size_t )size );
				send( w );
			}
		}
	}

	void hands( unsigned time )
	{
		for ( int i = 0; i < session::most; ++i )
		{
			if ( last_seen[i] && time - last_seen[i] > 1000 )
			{
				last_seen[i] = 0;
				gt->hand_set( hand_of( i ), nullptr );
			}
		}
		gtm_hand h;
		gt->hand_get( &h );
		if ( h.rides != rides )
		{
			rides = h.rides;
			units::rode( h.rider );
		}
		last_held   = h.vehicle || h.soldier ? time : last_held;
		int trigger = h.drive.fire | h.drive.fire_secondary << 1 | h.walk.fire << 2 | ( h.fires + h.throws ) << 3;
		if ( time - last_held < 1000 && ( time - last_steer >= 50 || trigger != last_trigger ) ) // the others also hear that he let go
		{
			last_steer = time, last_trigger = trigger;
			writer w;
			w.put( ( uint8_t )steer ).put( ( uint8_t )s.me ).put( ++steer_number );
			for ( void* u : { h.vehicle, h.soldier, h.rides ? h.rider : nullptr, h.rides ? h.ride : nullptr } )
			{
				orders::unit name = u ? orders::name_of( u ) : orders::unit{};
				w.put( name.uid ).put( name.code );
			}
			units::put_hand( w, h );
			send( w, false );
		}
	}

	void frame( void*, void*, void* )
	{
		if ( !set_up )
		{
			prepare();
		}
		if ( !on || !set_up )
		{
			return;
		}
		events();
		if ( !on )
		{
			return;
		}
		shots::set( !running || ended ? shots::off : s.host ? shots::host
		                                                    : shots::guest );
		for ( bool shells : { true, false } )
		{
			for ( bool more = s.host; more; )
			{
				writer w;
				w.put( ( uint8_t )fired );
				more = shots::put( w, net_max_datagram, shells );
				more ? send( w, shells ) : ( void )0;
			}
		}
		seated        = seated || !armor || ( platoon_count && own_tank() );
		unsigned time = GetTickCount();
		deploy( time );
		s.host ? host_frame( time ) : running ? units::follow()
		                                      : ( void )0;
		hands( time );
		if ( void* trigman = gt->find( "i_trigman", "trigman" ) )
		{
			if ( s.host && !ended && finished() )
			{
				ended       = true;
				uint8_t end = over;
				writer  w;
				send( w.put( end ) );
			}
			else if ( !s.host && !finished() )
			{
				float& end_in = at<float>( trigman, trigman_end_in );
				end_in        = !ended ? -1 : end_in < 0 ? 0.1f
				                                         : end_in;
			}
		}
	}

	void render( void*, void*, void* )
	{
		if ( !*note_text || ( int )( GetTickCount() - note_until ) > 0 )
		{
			return;
		}
		int width, height;
		gt->draw_size( &width, &height );
		float size = ( float )height / 50, wide = gt->text_width( size, note_text );
		float x = ( ( float )width - wide ) / 2, y = ( float )height * 0.06f;
		gt->draw_rect( x - size / 2, y - size * 0.3f, wide + size, size * 1.6f, 0xb0181a16 );
		gt->draw_string( x, y, size, 0xffe6e6dc, note_text );
	}
} // namespace

// Nobody waits for a player who has another window in front. A timer, because the game draws nothing then.
static void CALLBACK go_on( HWND, UINT, UINT_PTR, DWORD )
{
	if ( void* window = gt->find( "i_window", "window" ) )
	{
		at<uint8_t>( window, window_goes_on ) = on;
	}
}

void play::start( const gtm_api* api, const session& from )
{
	gt = api, s = from;
	link = net_open( s.port, s.secret );
	on   = link != nullptr;
	if ( !on )
	{
		gt->log( "multiplayer: no socket on port %u", s.port );
		return;
	}
	units::start( gt );
	std::fill( std::begin( budget ), std::end( budget ), 40.0f );
	gt->on_message( "i_gamecam", "gamecam", "tick", GTM_AFTER, frame, nullptr );
	gt->on_message( "i_cursor", "cursor", "render", GTM_AFTER, render, nullptr );
	SetTimer( nullptr, 0, 100, go_on );
}

void play::command( const char* args, char* reply, size_t size )
{
	( void )args;
	int      count = 0, mine = 0;
	uint32_t sum = set_up ? orders::fingerprint( &count ) : 0;
	for ( int i = 0; i < platoon_count; ++i )
	{
		mine += platoons[i].owner == s.me;
	}
	snprintf( reply, size, "%s seat %d on %d set up %d running %d ready %d platoons %d of %d units %d %08x note \"%s\"", s.host ? "host" : "guest", s.me, on, set_up, running, s.host ? s.players[0].ready != 0 : waiting, mine, platoon_count, count, sum, note_text );
}
