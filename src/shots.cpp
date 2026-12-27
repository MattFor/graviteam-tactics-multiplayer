#include "shots.h"
#include "engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <windows.h>

#ifndef _WIN64
// The two functions take their arguments in registers: these four change between that and C.
extern "C" void hook_vehicle();
extern "C" void hook_soldier();
extern "C" void shots_call_vehicle( void* function, void* vehicle, void* weapon, uint32_t self );
extern "C" void shots_call_soldier( void* function, void* soldier, void* weapon );
asm( R"(
	.text
_hook_vehicle:
	push 4(%esp)
	push %eax
	push %edi
	call _shots_on_vehicle
	add  $12, %esp
	ret  $4
_hook_soldier:
	push 4(%esp)
	push %esi
	call _shots_on_soldier
	add  $8, %esp
	ret  $4
_shots_call_vehicle:
	push %ebp
	mov  %esp, %ebp
	push %ebx
	push %esi
	push %edi
	mov  12(%ebp), %edi
	mov  16(%ebp), %eax
	push 20(%ebp)
	jmp  1f
_shots_call_soldier:
	push %ebp
	mov  %esp, %ebp
	push %ebx
	push %esi
	push %edi
	mov  12(%ebp), %esi
	push 16(%ebp)
1:	call *8(%ebp)
	lea  -12(%ebp), %esp
	pop  %edi
	pop  %esi
	pop  %ebx
	pop  %ebp
	ret
)" );
#endif

namespace
{
	// Builds of 27 and 18 December 2026, and Steel Armor 5.81.
	// void( shellphys, round*, u32 flags, float drawn_from[4] or null, unit* or null, u32 place ); Steel Armor: without the last two
	const size_t   physics_vt_spawn = offset( 0x18, 0x14 );
	const uint32_t spawn_tracer     = armor ? 0 : 4;
	const size_t   round_size       = offset( 0xb0, 0x80 );
	const size_t   round_start = 0, round_direction = 0x10; // float[4]
	const size_t   round_speed   = 0x30;                    // float m/s
	const size_t   round_weapon  = offset( 0x40, 0x38 );    // its description
	const size_t   round_shooter = offset( 0x48, 0x3c );    // unit*
	const size_t   round_target  = offset( 0x50, 0x40 );    // unit*, or null
	const size_t   round_number  = offset( 0x6c, 0x50 );    // u32: how many shots the weapon had fired

	// Each call of the two functions that fire one round.
	const char* calls_in = armor ? "basic_physic" : "adv_physic";
#ifdef _WIN64
	const size_t vehicle_calls[][2] = { { 0x198b51, 0x19c04a }, { 0x186071, 0x18956a } }; // void( techn, weapon*, int, u64 )
	const size_t soldier_calls[][2] = { { 0x8263b, 0x1096b7 }, { 0x81bcb, 0xfed17 } };    // void( human, u32 weapon, int, u32 )
#else
	const size_t vehicle_calls[] = { 0x20056, 0x55bde, 0x5c2af }; // edi techn, eax weapon*, stack u32, which it removes
	const size_t soldier_calls[] = { 0x9747d, 0x97b1a };          // esi human, stack weapon*, which it removes
#endif

	// weapon[] and shell[] of a unit, each with a count
	struct arms
	{
		size_t weapons, size, shells;
	};
	const arms of_vehicle = { offset( 0x1d58, 0x1084 ), offset( 0x1e0, 0x170 ), offset( 0x1d40, 0x1074 ) };
	arms       of_soldier()
	{
		return { offset( 0x4150, 0x4140, 0x1ab0 ), offset( 0x200, 0x180 ), offset( 0x4168, 0x4158, 0x1aa0 ) };
	}
	const size_t array_count         = offset( 0xc, 8 );
	const size_t weapon_description  = offset( 0x58, 0x50 );
	const size_t weapon_loaded       = offset( 0xf8, 0x98 ); // u32 index of the shell
	const size_t weapon_shots        = offset( 0x11c, 0xc0 );
	const size_t weapon_pending      = offset( 0x130, 0xd4 ); // u32 shots still to fire
	const size_t description_calibre = 0x90;                  // float m
	const float  shell_calibre       = 0.02f;                 // from here on a hit is worth a second try of the network

	struct shot
	{
		orders::unit from;
		uint8_t      weapon, shell, tracer;
		float        start[3], direction[3], speed;
		orders::unit target;   // uid 0: none
		float        stood[2]; // the target's x and z on the PC of the host
	};
	const int shot_bytes = 55;

	// A round that a player's own gun has fired on the PC of a guest: it flies when the host says so.
	struct waiting
	{
		char     round[round_size]; // no alignas: a 32-bit heap aligns to 8 bytes only
		float    drawn[4];
		bool     has_drawn;
		void*    self;
		uint32_t place;
		void*    shooter;
		int      weapon;
		unsigned time;
	};

	const gtm_api*      gt;
	void*               physics;
	void *              spawn, *vehicle_fires, *soldier_fires; // the engine's functions
	shots::mode         now;
	SRWLOCK             lock = SRWLOCK_INIT; // soldiers fire on the engine's other threads too
	std::deque<shot>    bullets, shells;
	std::deque<waiting> held;
	int                 count_out, count_in, count_held, count_lost;

	// What this thread fires now.
	thread_local void*       man;
	thread_local uint32_t    mans_weapon;
	thread_local const shot* given;

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	struct locked
	{
		locked()
		{
			AcquireSRWLockExclusive( &lock );
		}
		~locked()
		{
			ReleaseSRWLockExclusive( &lock );
		}
	};

	void* weapon_at( void* unit, const arms& a, uint32_t index )
	{
		return index < at<uint32_t>( unit, a.weapons + array_count ) ? at<char*>( unit, a.weapons ) + index * a.size : nullptr;
	}

	// The weapon of a unit that a round comes from, or -1.
	int weapon_of( void* unit, const arms& a, void* round )
	{
		void* weapon;
		for ( uint32_t i = 0; ( weapon = weapon_at( unit, a, i ) ); ++i )
		{
			if ( at<void*>( weapon, weapon_description ) == at<void*>( round, round_weapon ) && at<uint32_t>( weapon, weapon_shots ) == at<uint32_t>( round, round_number ) )
			{
				return ( int )i;
			}
		}
		return -1;
	}

	bool position( void* unit, float ( &out )[2] )
	{
		gtm_vehicle_state car;
		gtm_soldier_state man_now;
		bool              vehicle = gt->vehicle_kind( unit ) >= 0;
		if ( vehicle ? gt->vehicle_state( unit, &car ) : gt->soldier_state( unit, &man_now ) )
		{
			return false;
		}
		const float* at_now = vehicle ? car.position : man_now.position;
		out[0] = at_now[0], out[1] = at_now[2];
		return true;
	}

	// The engine gave the shot no target: the unit that it hits, or passes closest to. So a near miss is one on each PC.
	void* beside( void* shooter, bool vehicle, const shot& s )
	{
		void* found = nullptr;
		float point[3], here[2], flat = hypotf( s.direction[0], s.direction[2] );
		if ( vehicle )
		{
			gt->shell_hit( shooter, point, &found, nullptr );
		}
		for ( const char* kind : { vehicle ? "i_techn" : "i_human", vehicle ? "i_human" : "i_techn" } )
		{
			void* list[1024];
			float best  = 10;
			int   count = found ? 0 : gt->units( kind, list, 1024 );
			for ( int i = 0; i < count && i < 1024; ++i )
			{
				if ( list[i] == shooter || !position( list[i], here ) )
				{
					continue;
				}
				float x = here[0] - s.start[0], z = here[1] - s.start[2];
				float aside = fabsf( x * s.direction[2] - z * s.direction[0] ) / flat;
				if ( x * s.direction[0] + z * s.direction[2] > 0 && aside < best )
				{
					best = aside, found = list[i];
				}
			}
		}
		return found;
	}

	// The target stands a little elsewhere on this PC: aim at the same spot of it.
	void follow( shot& s )
	{
		void* target = s.target.uid ? orders::find( s.target ) : nullptr;
		float here[2];
		if ( !target || !position( target, here ) )
		{
			return;
		}
		float x = here[0] - s.stood[0], z = here[1] - s.stood[1], distance = hypotf( s.stood[0] - s.start[0], s.stood[1] - s.start[2] );
		if ( distance < 5 || hypotf( x, z ) > 10 )
		{
			return;
		}
		s.direction[0] += x / distance, s.direction[2] += z / distance;
		float length = sqrtf( s.direction[0] * s.direction[0] + s.direction[1] * s.direction[1] + s.direction[2] * s.direction[2] );
		for ( float& f : s.direction )
		{
			f /= length;
		}
	}

	bool own( void* unit )
	{
		return unit && ( gt->vehicle_taken() == unit || gt->soldier_taken() == unit );
	}

	void engine_spawn( void* round, uint32_t flags, float* drawn, void* unit, uint32_t place )
	{
#ifdef _WIN64
		( ( void ( * )( void*, void*, uint32_t, float*, void*, uint32_t ) )spawn )( physics, round, flags, drawn, unit, place );
#else
		( void )unit, ( void )place;
		( ( void( __thiscall* )( void*, void*, uint32_t, float* ) )spawn )( physics, round, flags, drawn );
#endif
	}

	void engine_vehicle( void* vehicle, void* weapon, uint32_t self )
	{
#ifdef _WIN64
		( ( void ( * )( void*, void*, int, uint64_t ) )vehicle_fires )( vehicle, weapon, 0, self );
#else
		shots_call_vehicle( vehicle_fires, vehicle, weapon, self );
#endif
	}

	void engine_soldier( void* soldier, uint32_t index, uint32_t first )
	{
#ifdef _WIN64
		( ( void ( * )( void*, uint32_t, int, uint32_t ) )soldier_fires )( soldier, index, 1, first );
#else
		( void )first;
		shots_call_soldier( soldier_fires, soldier, weapon_at( soldier, of_soldier(), index ) );
#endif
	}

	// A round with the start, direction and speed that the host sent.
	void fly( const shot& s, const void* round, uint32_t flags, float* drawn, void* unit, uint32_t place )
	{
		alignas( 16 ) char copy[round_size];
		memcpy( copy, round, sizeof copy );
		memcpy( copy + round_start, s.start, sizeof s.start );
		memcpy( copy + round_direction, s.direction, sizeof s.direction );
		at<float>( copy, round_speed ) = s.speed;
		++count_in;
		engine_spawn( copy, s.tracer ? flags | spawn_tracer : flags & ~spawn_tracer, drawn, unit, place );
	}

	void on_round( void* round, uint32_t flags, float* drawn, void* unit, uint32_t place )
	{
		if ( const shot* s = given )
		{
			return fly( *s, round, flags, drawn, unit, place );
		}
		void* shooter = now == shots::off ? nullptr : man ? man
		                                                  : at<void*>( round, round_shooter );
		bool  vehicle = shooter && !man && gt->vehicle_kind( shooter ) >= 0;
		int   index   = -1;
		if ( shooter && ( armor || !vehicle || !drawn ) ) // an aircraft's guns pass a point to draw from
		{
			index = man ? ( int )mans_weapon : weapon_of( shooter, vehicle ? of_vehicle : of_soldier(), round );
		}
		void* weapon = index >= 0 ? weapon_at( shooter, vehicle ? of_vehicle : of_soldier(), ( uint32_t )index ) : nullptr;
		if ( weapon && now == shots::host )
		{
			shot s = { orders::name_of( shooter ), ( uint8_t )index, ( uint8_t )at<uint32_t>( weapon, weapon_loaded ), ( flags & spawn_tracer ) != 0, {}, {}, at<float>( round, round_speed ), {}, {} };
			memcpy( s.start, ( char* )round + round_start, sizeof s.start );
			memcpy( s.direction, ( char* )round + round_direction, sizeof s.direction );
			void* target = at<void*>( round, round_target );
			target       = target ? target : beside( shooter, vehicle, s );
			if ( target && position( target, s.stood ) )
			{
				s.target = orders::name_of( target );
			}
			locked guard;
			( at<float>( at<void*>( weapon, weapon_description ), description_calibre ) >= shell_calibre ? shells : bullets ).push_back( s );
		}
		else if ( weapon )
		{
			waiting w = { {}, {}, drawn != nullptr, unit, place, shooter, index, GetTickCount() };
			memcpy( w.round, round, sizeof w.round );
			drawn ? ( void )memcpy( w.drawn, drawn, sizeof w.drawn ) : ( void )0;
			locked guard;
			held.push_back( w );
			return;
		}
		engine_spawn( round, flags, drawn, unit, place );
	}

	// On the PC of a guest only his own unit pulls a trigger: the others fire when the host says so.
	void on_vehicle( void* vehicle, void* weapon, uint32_t self )
	{
		if ( now == shots::guest && !own( vehicle ) )
		{
			at<uint32_t>( weapon, weapon_pending ) = 0;
			return;
		}
		engine_vehicle( vehicle, weapon, self );
	}

	void on_soldier( void* soldier, uint32_t index, uint32_t first )
	{
		void* weapon = weapon_at( soldier, of_soldier(), index );
		if ( weapon && now == shots::guest && !own( soldier ) )
		{
			at<uint32_t>( weapon, weapon_pending ) = 0;
			return;
		}
		man = soldier, mans_weapon = index;
		engine_soldier( soldier, index, first );
		man = nullptr;
	}

#ifdef _WIN64
	void hook_spawn( void*, void* round, uint32_t flags, float* drawn, void* unit, uint32_t place )
	{
		on_round( round, flags, drawn, unit, place );
	}

	void hook_vehicle( void* vehicle, void* weapon, int, uint64_t self )
	{
		on_vehicle( vehicle, weapon, ( uint32_t )self );
	}

	void hook_soldier( void* soldier, uint32_t index, int, uint32_t first )
	{
		on_soldier( soldier, index, first );
	}
#else
	void __thiscall hook_spawn( void*, void* round, uint32_t flags, float* drawn )
	{
		on_round( round, flags, drawn, nullptr, 0 );
	}
#endif

	void fire( const shot& s )
	{
		void*      unit    = orders::find( s.from );
		bool       vehicle = unit && gt->vehicle_kind( unit ) >= 0;
		const arms a       = vehicle ? of_vehicle : of_soldier();
		void*      weapon  = unit ? weapon_at( unit, a, s.weapon ) : nullptr;
		if ( !weapon || s.shell >= at<uint32_t>( unit, a.shells + array_count ) )
		{
			++count_lost;
			return;
		}
		waiting w;
		bool    fired = false;
		{
			locked guard;
			auto   mine = std::find_if( held.begin(), held.end(), [&]( const waiting& h ) { return h.shooter == unit && h.weapon == s.weapon; } );
			if ( ( fired = mine != held.end() ) )
			{
				w = *mine;
				held.erase( mine );
			}
		}
		int before = count_in;
		given      = &s;
		if ( fired )
		{
			alignas( 16 ) float drawn[4];
			memcpy( drawn, w.drawn, sizeof drawn );
			++count_held;
			on_round( w.round, 0, w.has_drawn ? drawn : nullptr, w.self, w.place );
		}
		else
		{
			at<uint32_t>( weapon, weapon_loaded )  = s.shell;
			at<uint32_t>( weapon, weapon_pending ) = 1;
			vehicle ? engine_vehicle( unit, weapon, 0 ) : engine_soldier( unit, s.weapon, 0 );
		}
		given = nullptr;
		count_lost += count_in == before; // the engine did not let him fire
	}
} // namespace

#ifndef _WIN64
extern "C" void shots_on_vehicle( void* vehicle, void* weapon, uint32_t self )
{
	on_vehicle( vehicle, weapon, self );
}

extern "C" void shots_on_soldier( void* soldier, void* weapon )
{
	const arms a = of_soldier();
	on_soldier( soldier, ( uint32_t )( ( size_t )( ( char* )weapon - at<char*>( soldier, a.weapons ) ) / a.size ), 0 );
}
#endif

bool shots::start( const gtm_api* api )
{
	gt      = api;
	physics = gt->find( "i_shellphys", "shellphys" );
	if ( spawn || !physics )
	{
		return spawn;
	}
	char* library = ( char* )gt->module( calls_in );
#ifdef _WIN64
	const int build = engine_dec27() ? 0 : 1;
	for ( size_t site : vehicle_calls[build] )
	{
		vehicle_fires = gt->hook_call( library + site, ( void* )hook_vehicle );
	}
	for ( size_t site : soldier_calls[build] )
	{
		soldier_fires = gt->hook_call( library + site, ( void* )hook_soldier );
	}
#else
	for ( size_t site : vehicle_calls )
	{
		vehicle_fires = gt->hook_call( library + site, ( void* )hook_vehicle );
	}
	for ( size_t site : soldier_calls )
	{
		soldier_fires = gt->hook_call( library + site, ( void* )hook_soldier );
	}
#endif
	spawn = gt->hook_vtable( at<void*>( physics, 0 ), physics_vt_spawn, ( void* )hook_spawn );
	return vehicle_fires && soldier_fires && spawn;
}

void shots::set( mode wanted )
{
	if ( wanted == now )
	{
		return;
	}
	locked guard;
	now = wanted;
	bullets.clear(), shells.clear(), held.clear();
	count_out = count_in = count_held = count_lost = 0;
}

bool shots::put( writer& w, int size, bool with_shells )
{
	locked guard;
	auto&  list = with_shells ? shells : bullets;
	if ( list.empty() )
	{
		return false;
	}
	for ( ; !list.empty() && w.size() + shot_bytes <= size; list.pop_front(), ++count_out )
	{
		const shot& s = list.front();
		w.put( s.from.uid ).put( s.from.code ).put( s.weapon ).put( s.shell ).put( s.tracer );
		w.raw( s.start, sizeof s.start ).raw( s.direction, sizeof s.direction ).put( s.speed );
		w.put( s.target.uid ).put( s.target.code ).put( s.stood[0] ).put( s.stood[1] );
	}
	return true;
}

void shots::take( reader& r )
{
	{
		locked guard;
		while ( !held.empty() && GetTickCount() - held.front().time > 2000 )
		{
			held.pop_front(); // the gun of the host's game was not ready
		}
	}
	while ( r.good() && !r.done() )
	{
		shot s     = {};
		s.from.uid = r.get<uint32_t>(), s.from.code = r.get<uint32_t>();
		s.weapon = r.get<uint8_t>(), s.shell = r.get<uint8_t>(), s.tracer = r.get<uint8_t>() & 1;
		for ( float& f : s.start )
		{
			f = r.number();
		}
		for ( float& f : s.direction )
		{
			f = r.number();
		}
		s.speed      = r.number();
		s.target.uid = r.get<uint32_t>(), s.target.code = r.get<uint32_t>();
		s.stood[0] = r.number(), s.stood[1] = r.number();
		float length = sqrtf( s.direction[0] * s.direction[0] + s.direction[1] * s.direction[1] + s.direction[2] * s.direction[2] );
		if ( r.good() && fabsf( length - 1 ) < 0.01f && s.speed > 0 && s.speed < 3000 )
		{
			follow( s );
			fire( s );
		}
	}
}

void shots::test( char* reply, size_t size )
{
	locked guard;
	snprintf( reply, size, "mode %d sent %d fired %d of them own %d lost %d waiting %d", now, count_out, count_in, count_held, count_lost, ( int )held.size() );
}
