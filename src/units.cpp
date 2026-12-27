#include "units.h"
#include "engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <unordered_map>
#include <windows.h>

namespace
{
	// vehicle: void( unit, float[4], float yaw, u8 use_place, u8 use_yaw, u8 0, u8 on_ground ); man: the first five. Steel Armor: both without the last one
	const size_t unit_vt_place = offset( 0x88, 0x48 );
	const size_t human_health  = offset( 0x7f8, 0x538 );
	size_t       human_wound()
	{
		return tactics_rva( 0xeee70, 0xe5130 );
	} // adv_physic: void( human, int kind, float severity, hit*, int )

	const size_t   unit_side          = offset( 0x820, 0x54c );
	const size_t   unit_axes          = offset( 0x100, 0xb0 );    // float[3][4]: right, up, forward. The physics goes on from here
	const size_t   unit_point         = 0x1c0;                    // float[4]
	const size_t   unit_speed         = 0x1e0;                    // float[8]: along the axes of the map, and around those of the unit
	const size_t   techn_roll_speed   = offset( 0x3840, 0x1270 ); // float m/s
	const size_t   divisions_vt_squad = offset( 0x58, 0x30 );     // squad*( divisions, u32 code )
	const size_t   squad_commander    = offset( 0x38c, 0x2a8 );   // four letters
	const uint32_t person = 0x52455355, computer = 0x4d454e45;    // "USER", "ENEM"
	const size_t   techn_places = 0x2050;                         // place[], one for each man of the crew
	const size_t   place_size   = 0x190;
	const size_t   place_point  = 0x90; // float[4]
	const size_t   place_away   = 0xa0; // u8: he goes to the point instead of his place, to fetch shells
	size_t         human_post()
	{
		return tactics_rva( 0x4a7d, 0x49cd );
	} // u8: his gun does not need him, and he waits at a random spot behind it

	const gtm_api* gt;
	int            corrected; // for the test

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	// The place of a man at a gun, or nullptr. He keeps it while he is away from the gun. In Steel Armor he never is.
	void* place_at_gun( void* man )
	{
		void* gun  = gt->vehicle_of( man );
		int   seat = !armor && gun && gt->vehicle_kind( gun ) == GTM_GUN ? gt->vehicle_seat( man ) : -1;
		return seat >= 0 ? at<char*>( gun, techn_places ) + seat * place_size : nullptr;
	}

	bool away( void* man, void* place )
	{
		return place && ( at<uint8_t>( place, place_away ) || at<uint8_t>( man, human_post() ) );
	}

	const float full_turn = 6.2831853f;

	// Guest: where a unit was in the host's last message, and how fast it goes on from there.
	struct path
	{
		uint32_t code;
		double   time;
		float    x, z, yaw, speed_x, speed_z, turn;
	};
	std::unordered_map<uint16_t, path> paths;
	double                             followed;

	double seconds()
	{
		LARGE_INTEGER count, frequency;
		QueryPerformanceCounter( &count );
		QueryPerformanceFrequency( &frequency );
		return ( double )count.QuadPart / ( double )frequency.QuadPart;
	}

	// units::place also resets the tilt and the wheels, which shows as a jerk. A small step does without it.
	void nudge( void* unit, float x, float z, float turn )
	{
		float* point = &at<float>( unit, unit_point );
		float* axes  = &at<float>( unit, unit_axes );
		float  sine = sinf( turn ), cosine = cosf( turn );
		point[0] += x, point[2] += z;
		for ( int i = 0; i < 12; i += 4 )
		{
			float along = axes[i] * cosine + axes[i + 2] * sine;
			axes[i + 2] = axes[i + 2] * cosine - axes[i] * sine;
			axes[i]     = along;
		}
	}

	void saw( void* unit, float x, float z, float yaw )
	{
		orders::unit me   = orders::name_of( unit );
		path&        p    = paths[( uint16_t )me.uid];
		double       time = seconds();
		float        dt   = ( float )( time - p.time );
		if ( p.code != me.code || dt > 1 )
		{
			p = { me.code, time, x, z, yaw, 0, 0, 0 };
			return;
		}
		if ( dt > 0.03f ) // else two messages came at once
		{
			// the physics gets these speeds, and the host is not trusted: no unit is faster than 40 m/s
			p.speed_x += ( std::clamp( ( x - p.x ) / dt, -40.0f, 40.0f ) - p.speed_x ) / 2;
			p.speed_z += ( std::clamp( ( z - p.z ) / dt, -40.0f, 40.0f ) - p.speed_z ) / 2;
			p.turn += ( std::clamp( remainderf( yaw - p.yaw, full_turn ) / dt, -3.0f, 3.0f ) - p.turn ) / 2;
		}
		p.time = time, p.x = x, p.z = z, p.yaw = yaw;
	}
} // namespace

void units::start( const gtm_api* api )
{
	gt = api;
	paths.clear();
}

uint32_t units::platoon( uint32_t code )
{
	return armor ? code >> 5 & 0x3ffffff : code >> 8 & 0xfffff;
}

uint32_t units::side( void* unit )
{
	return at<uint32_t>( unit, unit_side );
}

bool units::close( void* man, void* vehicle )
{
	gtm_soldier_state m;
	gtm_vehicle_state v;
	return !gt->soldier_state( man, &m ) && !gt->vehicle_state( vehicle, &v ) && hypotf( m.position[0] - v.position[0], m.position[2] - v.position[2] ) < 30;
}

void units::commanded( uint32_t wanted, bool by_person )
{
	static void* list[4096];
	void*        divisions = gt->find( "i_divisions", "divisions" );
	int          changed   = 0;
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int found = divisions ? std::min( gt->units( kind, list, 4096 ), 4096 ) : 0;
		for ( int i = 0; i < found; ++i )
		{
			if ( side( list[i] ) != wanted )
			{
				continue;
			}
			uint32_t code  = orders::name_of( list[i] ).code & ~31u;
			void*    squad = at<void*( ENGINE* )( void*, uint32_t )>( at<void*>( divisions, 0 ), divisions_vt_squad )( divisions, code );
			if ( squad && ( at<uint32_t>( squad, squad_commander ) == person || at<uint32_t>( squad, squad_commander ) == computer ) )
			{
				changed += at<uint32_t>( squad, squad_commander ) != ( by_person ? person : computer );
				at<uint32_t>( squad, squad_commander ) = by_person ? person : computer;
			}
		}
	}
	gt->log( "multiplayer: %d squads change their commander", changed );
}

void units::place( void* unit, const float position[3], float yaw )
{
	alignas( 16 ) float point[4] = { position[0], position[1], position[2], 1 };
	float               speed[8], roll = 0;
	bool                car = gt->vehicle_kind( unit ) >= 0;
	memcpy( speed, &at<float>( unit, unit_speed ), sizeof speed );
	roll        = car ? at<float>( unit, techn_roll_speed ) : 0;
	void* place = at<void*>( at<void*>( unit, 0 ), unit_vt_place );
#ifdef _WIN64
	( ( void ( * )( void*, float*, float, char, char, char, char ) )place )( unit, point, yaw, 1, 1, 0, 1 );
#else // these functions remove their own arguments, so the number must fit
	( ( void( ENGINE* )( void*, float*, float, char, char, char ) )place )( unit, point, yaw, 1, 1, 0 );
#endif
	// the engine stops a unit that it puts somewhere: a small correction must not
	memcpy( &at<float>( unit, unit_speed ), speed, sizeof speed );
	if ( car )
	{
		at<float>( unit, techn_roll_speed ) = roll;
	}
	gtm_place seat;
	for ( int i = 0; gt->vehicle_kind( unit ) == GTM_GUN && !gt->vehicle_place( unit, i, &seat ); ++i )
	{
		if ( seat.soldier ) // the engine moves the crew of a vehicle with it, but not that of a gun
		{
			units::place( seat.soldier, position, yaw );
		}
	}
}

// One unit takes 18 bytes: number, half of the code, what it is, x, z, yaw, health, the vehicle he sits in, his place.
bool units::put_places( writer& w, int size, const filter& which )
{
	static void* list[4096];
	static int   next;
	int          cars = std::min( gt->units( "i_techn", list, 4096 ), 4096 );
	int          all  = cars + std::min( gt->units( "i_human", list + cars, 4096 - cars ), 4096 - cars );
	next              = next < all ? next : 0;
	for ( ; next < all && w.size() + 18 <= size; ++next )
	{
		void*             unit = list[next];
		orders::unit      me   = orders::name_of( unit );
		gtm_vehicle_state car;
		gtm_soldier_state man;
		uint8_t           what = 0, health = 0, seat = 0;
		uint16_t          inside = 0;
		float             x, z, yaw;
		if ( next < cars && !gt->vehicle_state( unit, &car ) )
		{
			what = 1 | ( car.alive ? 2 : 0 ) | ( gt->vehicle_kind( unit ) >= GTM_PLANE ? 8 : 0 );
			x = car.position[0], z = car.position[2], yaw = atan2f( car.forward[0], car.forward[2] );
		}
		else if ( next >= cars && !gt->soldier_state( unit, &man ) )
		{
			what = ( man.alive ? 2 : 0 ) | ( man.on_foot ? 4 : 0 );
			x = man.position[0], z = man.position[2], yaw = man.yaw;
			// below 0.5 the engine puts him out of action, so the byte stays on the same side of it
			health        = ( uint8_t )( man.health < 0.5f ? std::clamp( man.health * 255, 0.0f, 127.0f ) : std::clamp( man.health * 255, 128.0f, 255.0f ) );
			void* vehicle = man.on_foot ? nullptr : gt->vehicle_of( unit );
			inside        = vehicle ? ( uint16_t )orders::name_of( vehicle ).uid : ( uint16_t )0;
			seat          = vehicle ? ( uint8_t )gt->vehicle_seat( unit ) : ( uint8_t )0;
			what |= away( unit, place_at_gun( unit ) ) ? 16 : 0;
		}
		else
		{
			continue;
		}
		if ( !which( me.code, x, z ) )
		{
			continue;
		}
		w.put( ( uint16_t )me.uid ).put( ( uint16_t )me.code ).put( what ).put( x ).put( z ).put( ( int16_t )( remainderf( yaw, 6.2831853f ) * 10000 ) );
		w.put( health ).put( inside ).put( seat );
	}
	return next < all;
}

int units::next_damage( orders::unit& u, uint8_t* out, int size )
{
	static void*    list[4096];
	static uint32_t known[65536]; // by the number of the unit
	int             cars = std::min( gt->units( "i_techn", list, 4096 ), 4096 );
	for ( int i = 0; i < cars; ++i )
	{
		int bytes = gt->unit_damage_get( list[i], out, size );
		if ( bytes <= 0 )
		{
			continue;
		}
		uint32_t sum = 2166136261u;
		bool     any = false;
		for ( int k = 0; k < bytes; ++k )
		{
			sum = ( sum ^ out[k] ) * 16777619u;
			any |= out[k] != 0;
		}
		u             = orders::name_of( list[i] );
		uint32_t& old = known[u.uid & 0xffff];
		if ( old != sum && ( any || old ) )
		{
			old = sum;
			return bytes;
		}
	}
	return 0;
}

void units::back_to_guns()
{
	static void* list[4096];
	int          found = std::min( gt->units( "i_human", list, 4096 ), 4096 );
	for ( int i = 0; i < found; ++i )
	{
		if ( void* place = place_at_gun( list[i] ) )
		{
			at<uint8_t>( place, place_away ) = 0;
		}
	}
}

static unsigned again[65536]; // when a man may be sent to his vehicle the next time

void units::rode( void* man )
{
	again[( uint16_t )orders::name_of( man ).uid] = GetTickCount() + 3000;
}

static void take( reader& r, const units::filter* deployment );

// Each picture brings a unit a little nearer to the host's path, so nobody sees it jump.
void units::follow()
{
	static void* list[4096];
	double       time = seconds();
	float        dt   = std::clamp( ( float )( time - followed ), 0.0f, 0.1f );
	followed          = time;
	int cars          = std::min( gt->units( "i_techn", list, 4096 ), 4096 );
	int all           = cars + std::min( gt->units( "i_human", list + cars, 4096 - cars ), 4096 - cars );
	for ( int i = 0; i < all; ++i )
	{
		void*             unit   = list[i];
		orders::unit      me     = orders::name_of( unit );
		auto              p      = paths.find( ( uint16_t )me.uid );
		bool              is_car = i < cars;
		gtm_vehicle_state car;
		gtm_soldier_state man;
		if ( p == paths.end() || p->second.code != me.code || time - p->second.time > 1 || ( is_car ? gt->vehicle_state( unit, &car ) : gt->soldier_state( unit, &man ) || !man.alive || !man.on_foot ) )
		{
			continue;
		}
		const path&  host  = p->second;
		const float* point = &at<float>( unit, unit_point );
		const float* front = &at<float>( unit, unit_axes ) + 8;
		float        ahead = std::min( ( float )( time - host.time ), 0.3f );
		float        x = host.x + host.speed_x * ahead - point[0], z = host.z + host.speed_z * ahead - point[2], off = hypotf( x, z );
		float        now = is_car ? atan2f( front[0], front[2] ) : man.yaw, turn = is_car ? remainderf( host.yaw + host.turn * ahead - now, full_turn ) : 0;
		if ( off > 20 )
		{
			float to[3] = { point[0] + x, point[1], point[2] + z };
			units::place( unit, to, now + turn );
			++corrected;
			continue;
		}
		// what the player steers himself is ahead of the host, and a man takes his own steps
		bool  own   = ( is_car ? gt->vehicle_taken() : gt->soldier_taken() ) == unit;
		float slack = !is_car ? own ? 2 : 0.3f : own ? 0.5f + fabsf( car.speed ) * 0.3f
		                                             : 0;
		float part  = 1 - expf( -dt / ( own ? 1.0f : is_car ? 0.15f
		                                                    : 0.5f ) );
		float step  = off > slack ? part * ( 1 - slack / off ) : 0;
		turn        = own && fabsf( turn ) < 0.1f ? 0 : turn * part;
		nudge( unit, x * step, z * step, turn );
		if ( is_car && !own ) // else its tracks stand still while it goes along
		{
			float* speed = &at<float>( unit, unit_speed );
			speed[0] += ( host.speed_x - speed[0] ) * part, speed[2] += ( host.speed_z - speed[2] ) * part, speed[5] += ( host.turn - speed[5] ) * part;
			float& roll = at<float>( unit, techn_roll_speed );
			roll += ( host.speed_x * front[0] + host.speed_z * front[2] - roll ) * part;
		}
		gtm_place seat;
		for ( int j = 0; is_car && gt->vehicle_kind( unit ) == GTM_GUN && !gt->vehicle_place( unit, j, &seat ); ++j )
		{
			seat.soldier ? nudge( seat.soldier, x * step, z * step, 0 ) : ( void )0; // the engine does not move the crew of a gun with it
		}
	}
}

void units::take_places( reader& r )
{
	take( r, nullptr );
}

void units::take_deployment( reader& r, const filter& which )
{
	take( r, &which );
}

static void take( reader& r, const units::filter* deployment )
{
	static void* list[4096];
	static void* by_number[65536];
	memset( by_number, 0, sizeof by_number );
	unsigned time = GetTickCount();
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int found = std::min( gt->units( kind, list, 4096 ), 4096 );
		for ( int i = 0; i < found; ++i )
		{
			by_number[orders::name_of( list[i] ).uid & 0xffff] = list[i];
		}
	}
	float area[4] = { -1e5f, -1e5f, 1e5f, 1e5f };
	gt->battle_area( area );
	while ( r.good() && !r.done() )
	{
		uint16_t uid = r.get<uint16_t>(), code = r.get<uint16_t>();
		uint8_t  what = r.get<uint8_t>();
		float    x = r.number(), z = r.number(), yaw = ( float )r.get<int16_t>() / 10000;
		uint8_t  health = r.get<uint8_t>();
		uint16_t inside = r.get<uint16_t>();
		uint8_t  seat   = r.get<uint8_t>();
		void*    unit   = by_number[uid];
		if ( !r.good() || !unit || ( uint16_t )orders::name_of( unit ).code != code || x < area[0] - 5000 || x > area[2] + 5000 || z < area[1] - 5000 || z > area[3] + 5000 )
		{
			continue;
		}
		gtm_vehicle_state car;
		gtm_soldier_state man;
		if ( what & 1 )
		{
			if ( what & 8 || gt->vehicle_state( unit, &car ) )
			{
				continue;
			}
			if ( deployment && !( *deployment )( orders::name_of( unit ).code, x, z ) )
			{
				continue;
			}
			float to[3]  = { x, car.position[1], z };
			float off    = hypotf( x - car.position[0], z - car.position[2] );
			float turned = fabsf( remainderf( yaw - atan2f( car.forward[0], car.forward[2] ), full_turn ) );
			if ( !deployment )
			{
				saw( unit, x, z, yaw );
			}
			else if ( off > 0.1f || turned > 0.05f )
			{
				units::place( unit, to, yaw );
				++corrected;
			}
			continue;
		}
		if ( gt->soldier_state( unit, &man ) || !man.alive )
		{
			continue;
		}
		if ( deployment )
		{
			float to[3] = { x, man.position[1], z };
			if ( man.on_foot && what & 4 && ( *deployment )( orders::name_of( unit ).code, x, z ) && ( hypotf( x - man.position[0], z - man.position[2] ) > 0.1f || fabsf( remainderf( yaw - man.yaw, 6.2831853f ) ) > 0.05f ) )
			{
				units::place( unit, to, yaw );
				++corrected;
			}
			continue;
		}
		health = what & 2 ? std::max( health, ( uint8_t )1 ) : ( uint8_t )0;
		gt->unit_damage_set( unit, &health, 1 );
		if ( !health )
		{
			continue;
		}
		if ( void* place = place_at_gun( unit ) )
		{
			float to[4] = { x, man.position[1], z, 1 };
			memcpy( &at<float>( place, place_point ), to, sizeof to );
			at<uint8_t>( place, place_away ) = ( what & 16 ) != 0;
			if ( what & 16 )
			{
				continue; // he walks: the engine would take him back to the gun after units::place
			}
		}
		bool foot = what & 4;
		if ( foot && man.on_foot )
		{
			saw( unit, x, z, yaw );
		}
		else if ( !foot && !man.on_foot && hypotf( x - man.position[0], z - man.position[2] ) > 5 ) // who still climbs in counts as seated: the engine seats him
		{
			float to[3] = { x, man.position[1], z };
			units::place( unit, to, yaw );
			++corrected;
		}
		else if ( foot != ( man.on_foot != 0 ) && ( int )( time - again[uid] ) > 0 )
		{
			again[uid]    = time + 4000;
			void* vehicle = inside ? by_number[inside] : nullptr;
			foot ? ( void )gt->soldier_dismount( unit ) : vehicle && gt->vehicle_kind( vehicle ) >= 0 ? ( void )gt->soldier_mount( unit, vehicle, seat )
			                                                                                          : ( void )0;
		}
	}
}

void units::put_hand( writer& w, const gtm_hand& h )
{
	const gtm_vehicle_input& d = h.drive;
	w.put( d.throttle ).put( d.steer ).put( d.brake ).put( ( uint8_t )d.aim ).put( ( uint8_t )( ( d.fire ? 1 : 0 ) | ( d.fire_secondary ? 2 : 0 ) ) ).put( ( uint8_t )d.shell );
	w.put( ( uint8_t )h.place ).put( ( uint8_t )h.weapon ).put( ( uint8_t )h.fires ).put( ( uint8_t )h.fire_place ).put( ( uint8_t )h.fire_weapon );
	w.put( ( uint8_t )h.walk.run ).put( ( uint8_t )h.walk.prone ).put( ( uint8_t )h.walk.aim ).put( ( uint8_t )h.walk.fire ).put( ( uint8_t )h.throws );
	w.put( ( uint8_t )h.rides ).put( ( uint8_t )h.ride_place );
	for ( int i = 0; i < 3; ++i )
	{
		w.put( d.target[i] ).put( h.walk.move[i] ).put( h.walk.target[i] ).put( h.throw_at[i] );
	}
}

void units::get_hand( reader& r, gtm_hand& h )
{
	auto               part = [&]() { return std::clamp( r.number(), -1.0f, 1.0f ); };
	gtm_vehicle_input& d    = h.drive;
	d.throttle = part(), d.steer = part(), d.brake = part();
	d.aim        = r.get<uint8_t>() & 3;
	uint8_t fire = r.get<uint8_t>();
	d.fire = fire & 1, d.fire_secondary = fire >> 1 & 1, d.shell = r.get<uint8_t>();
	h.place = r.get<uint8_t>(), h.weapon = r.get<uint8_t>(), h.fires = r.get<uint8_t>(), h.fire_place = r.get<uint8_t>(), h.fire_weapon = r.get<uint8_t>();
	h.walk.run = r.get<uint8_t>() & 1, h.walk.prone = r.get<uint8_t>() & 1, h.walk.aim = r.get<uint8_t>() & 1, h.walk.fire = r.get<uint8_t>() & 1, h.throws = r.get<uint8_t>();
	h.rides = r.get<uint8_t>(), h.ride_place = r.get<uint8_t>();
	for ( int i = 0; i < 3; ++i )
	{
		d.target[i] = r.number(), h.walk.move[i] = part(), h.walk.target[i] = r.number(), h.throw_at[i] = r.number();
	}
}

void units::test( const char* args, char* reply, size_t size )
{
	char  name[64];
	float a = 0, b = 0, c = 0;
	int   n    = sscanf( args, "%*s %63s %f %f %f", name, &a, &b, &c );
	void* car  = n > 0 ? gt->find( "i_techn", name ) : nullptr;
	void* man  = n > 0 && !car ? gt->find( "i_human", name ) : nullptr;
	void* unit = car ? car : man;
	if ( !unit )
	{
		snprintf( reply, size, "error: no unit" );
		return;
	}
	gtm_vehicle_state v;
	gtm_soldier_state s;
	float             at_now[3], yaw;
	if ( car && !gt->vehicle_state( car, &v ) )
	{
		memcpy( at_now, v.position, sizeof at_now ), yaw = atan2f( v.forward[0], v.forward[2] );
	}
	else if ( man && !gt->soldier_state( man, &s ) )
	{
		memcpy( at_now, s.position, sizeof at_now ), yaw = s.yaw;
	}
	else
	{
		snprintf( reply, size, "error: no state" );
		return;
	}
	if ( !strncmp( args, "place", 5 ) )
	{
		at_now[0] += a, at_now[2] += b;
		place( unit, at_now, yaw + c );
	}
	else if ( man && !strncmp( args, "health", 6 ) )
	{
		at<float>( man, human_health ) = a;
	}
	else if ( !armor && man && !strncmp( args, "wound", 5 ) )
	{
		alignas( 16 ) static char hit[0x400];
		( ( void ( * )( void*, int, float, void*, int ) )( ( char* )gt->module( "adv_physic" ) + human_wound() ) )( man, ( int )a, b, hit, -1 );
	}
	if ( man )
	{
		gt->soldier_state( man, &s );
		snprintf( reply, size, "pos %.2f %.2f %.2f yaw %.3f health %.3f alive %d on foot %d able %d state %u", ( double )s.position[0], ( double )s.position[1], ( double )s.position[2], ( double )s.yaw, ( double )s.health, s.alive, s.on_foot, s.able, armor ? 0 : at<uint32_t>( man, 0x740 ) );
		return;
	}
	gt->vehicle_state( car, &v );
	snprintf( reply, size, "pos %.2f %.2f %.2f yaw %.3f speed %.2f alive %d", ( double )v.position[0], ( double )v.position[1], ( double )v.position[2], ( double )atan2f( v.forward[0], v.forward[2] ), ( double )v.speed, v.alive );
}

void units::list( const char* file, char* reply, size_t size )
{
	static void* list[4096];
	int          count = 0;
	FILE*        out   = fopen( file, "w" );
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int found = out ? std::min( gt->units( kind, list, 4096 ), 4096 ) : 0;
		for ( int i = 0; i < found; ++i, ++count )
		{
			gtm_soldier_state man;
			gtm_vehicle_state car;
			uint8_t           bytes[1024];
			uint32_t          side_now = side( list[i] ), sum = 0;
			int               used = gt->unit_damage_get( list[i], bytes, sizeof bytes );
			for ( int k = 0; k < used; ++k )
			{
				sum = sum * 31 + bytes[k];
			}
			if ( !gt->soldier_state( list[i], &man ) )
			{
				void* place = place_at_gun( list[i] );
				fprintf( out, "%s %.4s man %.2f %.2f alive %d foot %d health %.2f away %d\n", gt->unit_name( list[i] ), ( char* )&side_now, ( double )man.position[0], ( double )man.position[2], man.alive, man.on_foot, ( double )man.health, place ? away( list[i], place ) : -1 );
			}
			else if ( !gt->vehicle_state( list[i], &car ) )
			{
				fprintf( out, "%s %.4s car %.2f %.2f alive %d bytes %d sum %u shots %d\n", gt->unit_name( list[i] ), ( char* )&side_now, ( double )car.position[0], ( double )car.position[2], car.alive, used, sum, car.shots );
			}
		}
	}
	out ? ( void )fclose( out ) : ( void )0;
	snprintf( reply, size, "%d units, corrected %d", count, corrected );
}
