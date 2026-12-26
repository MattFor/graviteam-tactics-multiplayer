#include "orders.h"
#include <cmath>
#include <iterator>
#include <windows.h>

// Build of 18 December 2026. The modkit switches itself off on another build, and then no mod runs.
namespace
{
	const size_t intereff_vt_order  = 0xa8; // int ( intereff, order*, list*, extra*, queued, by_cursor )
	const size_t intereff_formation = 0x2f8;
	const size_t formation_vt_order = 0x80; // int ( formation, order*, list*, extra*, queued, -1 )
	const size_t object_uid         = 0x70;
	const size_t object_vt_code     = 0x2a0; // uint32 ( object )
	const size_t unit_side          = 0x820;

	struct engine_order
	{
		float    place[4], direction[4];
		void*    target;
		uint32_t type, pad;
	};

	struct engine_list
	{
		void**   units;
		uint32_t room, count;
	};

	using order_fn = int ( * )( void*, engine_order*, engine_list*, uint32_t*, char, char );

	const gtm_api*   gt;
	orders::given_fn given;
	order_fn         original;

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	orders::unit name_of( void* object )
	{
		return { at<uint32_t>( object, object_uid ), at<uint32_t ( * )( void* )>( at<void*>( object, 0 ), object_vt_code )( object ) };
	}

	// Looks among the men and vehicles only, so a number from another PC never leads to another kind of object.
	void* find( const orders::unit& wanted )
	{
		static void* list[4096];
		for ( const char* kind : { "i_techn", "i_human" } )
		{
			int count = gt->units( kind, list, ( int )std::size( list ) );
			for ( int i = 0; i < count && i < ( int )std::size( list ); ++i )
			{
				if ( at<uint32_t>( list[i], object_uid ) == wanted.uid )
				{
					return name_of( list[i] ).code == wanted.code ? list[i] : nullptr;
				}
			}
		}
		return nullptr;
	}

	int on_order( void* intereff, engine_order* what, engine_list* who, uint32_t* extra, char queued, char by_cursor )
	{
		orders::order o = {};
		if ( who->count && who->count <= orders::max_units )
		{
			o.type = what->type, o.queued = queued != 0, o.by_cursor = by_cursor != 0, o.has_extra = extra != nullptr, o.count = who->count;
			memcpy( o.place, what->place, sizeof o.place );
			memcpy( o.direction, what->direction, sizeof o.direction );
			extra ? ( void )memcpy( o.extra, extra, sizeof o.extra ) : ( void )0;
			o.target = what->target ? name_of( what->target ) : orders::unit{};
			for ( uint32_t i = 0; i < o.count; ++i )
			{
				o.units[i] = name_of( who->units[i] );
			}
			if ( given( o ) )
			{
				return 0;
			}
		}
		return original( intereff, what, who, extra, queued, by_cursor );
	}
} // namespace

bool orders::start( const gtm_api* api, given_fn fn )
{
	gt = api, given = fn;
	void* intereff = gt->find( "i_intereff", "intereff" );
	if ( intereff && !original )
	{
		original = ( order_fn )gt->hook_vtable( at<void*>( intereff, 0 ), intereff_vt_order, ( void* )on_order );
	}
	return original != nullptr;
}

const char* orders::fault( const order& o, uint32_t side )
{
	if ( o.type > 37 || ( o.type > 22 && o.type < 26 ) )
	{
		return "unknown order";
	}
	if ( !o.count || o.count > max_units )
	{
		return "wrong number of units";
	}
	float area[4];
	if ( gt->battle_area( area ) )
	{
		return "no battle";
	}
	for ( int i = 0; i < 4; ++i )
	{
		if ( !std::isfinite( o.place[i] ) || !std::isfinite( o.direction[i] ) || fabsf( o.place[i] ) > 1e5f || fabsf( o.direction[i] ) > 1e5f )
		{
			return "bad number";
		}
	}
	if ( o.target.uid && !find( o.target ) )
	{
		return "unknown target";
	}
	for ( uint32_t i = 0; i < o.count; ++i )
	{
		void* unit = find( o.units[i] );
		if ( !unit )
		{
			return "unknown unit";
		}
		if ( at<uint32_t>( unit, unit_side ) != side )
		{
			return "unit of another side";
		}
	}
	return nullptr;
}

bool orders::carry_out( const order& o )
{
	void* intereff = gt->find( "i_intereff", "intereff" );
	void* units[max_units];
	if ( !intereff || !o.count || o.count > max_units )
	{
		return false;
	}
	for ( uint32_t i = 0; i < o.count; ++i )
	{
		units[i] = find( o.units[i] );
		if ( !units[i] )
		{
			return false;
		}
	}
	alignas( 16 ) engine_order what = {};
	memcpy( what.place, o.place, sizeof o.place );
	memcpy( what.direction, o.direction, sizeof o.direction );
	what.target     = o.target.uid ? find( o.target ) : nullptr;
	what.type       = o.type;
	engine_list who = { units, o.count, o.count };
	uint32_t    extra[5];
	memcpy( extra, o.extra, sizeof extra );
	void* formation = at<void*>( intereff, intereff_formation );
	auto  fn        = at<int ( * )( void*, engine_order*, engine_list*, uint32_t*, char, int )>( at<void*>( formation, 0 ), formation_vt_order );
	return fn( formation, &what, &who, o.has_extra ? extra : nullptr, ( char )o.queued, -1 ) != -1;
}

uint32_t orders::fingerprint( int* count )
{
	static void* list[4096];
	uint32_t     sum = 2166136261u;
	*count           = 0;
	for ( const char* kind : { "i_techn", "i_human" } )
	{
		int found = gt->units( kind, list, ( int )std::size( list ) );
		for ( int i = 0; i < found && i < ( int )std::size( list ); ++i, ++*count )
		{
			unit me = name_of( list[i] );
			for ( uint32_t value : { me.uid, me.code, at<uint32_t>( list[i], unit_side ) } )
			{
				sum = ( sum ^ value ) * 16777619u;
			}
		}
	}
	return sum;
}
