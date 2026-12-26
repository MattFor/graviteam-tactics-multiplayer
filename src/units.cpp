#include "units.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace
{
	const size_t unit_vt_place = 0x88; // vehicle: void( unit, float[4], float yaw, u8 use_place, u8 use_yaw, u8 0, u8 on_ground ); man: the first five
	const size_t human_health  = 0x7f8;
	const size_t human_wound   = 0xe5130; // adv_physic: void( human, int kind, float severity, hit*, int )

	const gtm_api* gt;

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}
} // namespace

void units::start( const gtm_api* api )
{
	gt = api;
}

void units::place( void* unit, const float position[3], float yaw )
{
	alignas( 16 ) float point[4] = { position[0], position[1], position[2], 1 };
	auto                fn       = at<void ( * )( void*, float*, float, char, char, char, char )>( at<void*>( unit, 0 ), unit_vt_place );
	fn( unit, point, yaw, 1, 1, 0, 1 );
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
	else if ( man && !strncmp( args, "wound", 5 ) )
	{
		alignas( 16 ) static char hit[0x400];
		( ( void ( * )( void*, int, float, void*, int ) )( ( char* )gt->module( "adv_physic" ) + human_wound ) )( man, ( int )a, b, hit, -1 );
	}
	if ( man )
	{
		gt->soldier_state( man, &s );
		snprintf( reply, size, "pos %.2f %.2f %.2f yaw %.3f health %.3f alive %d on foot %d able %d state %u", ( double )s.position[0], ( double )s.position[1], ( double )s.position[2], ( double )s.yaw, ( double )s.health, s.alive, s.on_foot, s.able, at<uint32_t>( man, 0x740 ) );
		return;
	}
	gt->vehicle_state( car, &v );
	snprintf( reply, size, "pos %.2f %.2f %.2f yaw %.3f speed %.2f alive %d", ( double )v.position[0], ( double )v.position[1], ( double )v.position[2], ( double )atan2f( v.forward[0], v.forward[2] ), ( double )v.speed, v.alive );
}

void units::moved( char* reply, size_t size )
{
	static void* list[4096];
	static float before[4096][3];
	struct
	{
		uint32_t side;
		int      units, alive, moved;
	} sides[4] = {};
	int count  = 0;
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int found = gt->units( kind, list, 4096 );
		for ( int i = 0; i < found && count < 4096; ++i, ++count )
		{
			gtm_soldier_state man;
			gtm_vehicle_state car;
			bool              foot = !gt->soldier_state( list[i], &man );
			if ( !foot && gt->vehicle_state( list[i], &car ) )
			{
				continue;
			}
			const float* now  = foot ? man.position : car.position;
			uint32_t     side = at<uint32_t>( list[i], 0x820 );
			for ( auto& s : sides )
			{
				if ( s.side == side || !s.units )
				{
					s.side = side, ++s.units;
					s.alive += foot ? man.alive : car.alive;
					s.moved += hypotf( now[0] - before[count][0], now[2] - before[count][2] ) > 1;
					break;
				}
			}
			memcpy( before[count], now, sizeof before[count] );
		}
	}
	size_t used = 0;
	for ( auto& s : sides )
	{
		if ( s.units && used < size )
		{
			used += ( size_t )snprintf( reply + used, size - used, "side %.4s: %d units, %d alive, %d moved; ", ( char* )&s.side, s.units, s.alive, s.moved );
		}
	}
}
