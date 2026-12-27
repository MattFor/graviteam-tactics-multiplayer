#include "placement.h"
#include "engine.h"
#include "orders.h"
#include <algorithm>
#include <cmath>
#include <vector>

// Builds of 27 and 18 December 2026, adv_game.
namespace
{
	const size_t intereff_deployment = 0x1009; // u8
	const size_t placer_vt_put       = 0x18;   // u8( placer, u32 squad, float[4], float* direction or NULL )
	const size_t divisions_vt_squad  = 0x58;   // squad*( divisions, u32 )
	const size_t divisions_vt_units  = 0xa8;   // struct { void** units; u32 room, count }*( divisions, u32 )
	const size_t divisions_vt_area   = 0xb8;   // float[4]*( divisions, u32 ): least x and z, greatest x and z
	const size_t squad_place         = 0x100;  // float[4]
	const size_t squad_direction     = 0x39c;  // u32
	const size_t squad_cell          = 0x3a0;  // u32 cell, u32 kind
	const size_t unit_vt_seated      = 0x350;  // void( unit, u8 )
	size_t       human_seated()
	{
		return tactics_rva( 0x34af, 0x349f );
	} // u8

	struct squad
	{
		uint32_t code, direction;
		uint64_t cell;
		uint8_t  seated;
	};

	struct unit_list
	{
		void**   units;
		uint32_t room, count;
	};

	const gtm_api*     gt;
	std::vector<squad> squads; // as they were at the last look
	bool ( *may )( uint32_t );
	bool from_net;
	char( ENGINE* engine_put )( void*, uint32_t, float*, float* );

	char ENGINE on_put( void* placer, uint32_t code, float* place, float* direction )
	{
		return !from_net && placement::open() && !may( code ) ? ( char )0 : engine_put( placer, code, place, direction );
	}

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	template <class T>
	T* of_divisions( size_t slot, uint32_t code )
	{
		void* divisions = gt->find( "i_divisions", "divisions" );
		return divisions ? at<T*( ENGINE* )( void*, uint32_t )>( at<void*>( divisions, 0 ), slot )( divisions, code ) : nullptr;
	}

	// Only the codes of squads that are in this battle ever get to the engine.
	squad* known( uint32_t code )
	{
		auto found = std::find_if( squads.begin(), squads.end(), [&]( const squad& s ) { return s.code == code; } );
		return found == squads.end() ? nullptr : &*found;
	}

	uint8_t seated( uint32_t code )
	{
		unit_list* list = of_divisions<unit_list>( divisions_vt_units, code );
		for ( uint32_t i = 0; list && i < list->count; ++i )
		{
			if ( gt->vehicle_kind( list->units[i] ) < 0 )
			{
				return at<uint8_t>( list->units[i], human_seated() ) != 0;
			}
		}
		return 0;
	}

	bool look( uint32_t code, squad& out )
	{
		void* s = of_divisions<void>( divisions_vt_squad, code );
		if ( s )
		{
			out = { code, at<uint32_t>( s, squad_direction ), at<uint64_t>( s, squad_cell ), seated( code ) };
		}
		return s != nullptr;
	}

	bool same( const squad& a, const squad& b )
	{
		return a.direction == b.direction && a.cell == b.cell && a.seated == b.seated;
	}
} // namespace

void placement::start( const gtm_api* api, bool ( *rule )( uint32_t ) )
{
	gt = api, may = rule;
	if ( armor ) // its missions have no deployment
	{
		return;
	}
	if ( void* placer = gt->find( "i_aiplacer", "aiplacer" ) )
	{
		engine_put = ( decltype( engine_put ) )gt->hook_vtable( at<void*>( placer, 0 ), placer_vt_put, ( void* )on_put );
	}
	static void* list[4096];
	squads.clear();
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int count = std::min( gt->units( kind, list, 4096 ), 4096 );
		for ( int i = 0; i < count; ++i )
		{
			squad s;
			if ( !known( orders::name_of( list[i] ).code & ~31u ) && look( orders::name_of( list[i] ).code & ~31u, s ) )
			{
				squads.push_back( s );
			}
		}
	}
}

bool placement::open()
{
	void* intereff = gt->find( "i_intereff", "intereff" );
	return !armor && intereff && at<uint8_t>( intereff, intereff_deployment );
}

bool placement::now( uint32_t code, spot& out )
{
	squad s;
	if ( !known( code ) || !look( code, s ) )
	{
		return false;
	}
	const float* place = &at<float>( of_divisions<void>( divisions_vt_squad, code ), squad_place );
	out                = { code, place[0], place[2], ( uint8_t )( s.direction & 7 ), s.seated };
	return true;
}

bool placement::click( uint32_t code, float x, float z )
{
	void*               placer   = gt->find( "i_aiplacer", "aiplacer" );
	alignas( 16 ) float place[4] = { x, gt->ground_height( x, z ), z, 1 };
	return placer && engine_put && known( code ) && inside( code, x, z ) && on_put( placer, code, place, nullptr );
}

bool placement::nth( int index, spot& out )
{
	return index < ( int )squads.size() && now( squads[( size_t )index].code, out );
}

bool placement::changed( spot& out )
{
	for ( squad& s : squads )
	{
		squad is;
		if ( look( s.code, is ) && !same( s, is ) )
		{
			s = is;
			return now( s.code, out );
		}
	}
	return false;
}

bool placement::inside( uint32_t code, float x, float z )
{
	const float* area = known( code ) ? of_divisions<float>( divisions_vt_area, code ) : nullptr;
	return area && area[0] <= x && x < area[2] && area[1] <= z && z < area[3];
}

bool placement::put( const spot& s )
{
	squad* old    = known( s.squad );
	void*  placer = gt->find( "i_aiplacer", "aiplacer" );
	spot   is;
	if ( !old || !placer || !engine_put || !std::isfinite( s.x ) || !std::isfinite( s.z ) || !inside( s.squad, s.x, s.z ) || !now( s.squad, is ) )
	{
		return false;
	}
	if ( is.x == s.x && is.z == s.z && is.direction == s.direction && is.seated == s.seated )
	{
		return true;
	}
	void*      record = of_divisions<void>( divisions_vt_squad, s.squad );
	unit_list* list   = of_divisions<unit_list>( divisions_vt_units, s.squad );
	for ( uint32_t i = 0; list && s.seated != is.seated && i < list->count; ++i )
	{
		at<void( ENGINE* )( void*, uint8_t )>( at<void*>( list->units[i], 0 ), unit_vt_seated )( list->units[i], s.seated != 0 );
	}
	at<uint32_t>( record, squad_direction ) = s.direction & 7;
	alignas( 16 ) float place[4]            = { s.x, gt->ground_height( s.x, s.z ), s.z, 1 };
	from_net                                = true;
	bool good                               = engine_put( placer, s.squad, place, nullptr ) != 0;
	from_net                                = false;
	look( s.squad, *old );
	return good;
}
