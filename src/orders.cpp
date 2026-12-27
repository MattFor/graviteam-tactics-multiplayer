#include "orders.h"
#include "engine.h"
#include <cmath>
#include <iterator>
#include <windows.h>

// Build of 18 December 2026, and Steel Armor 5.81. The modkit switches itself off on another build, and then no mod runs.
namespace
{
	const size_t intereff_formation = offset( 0x2f8, 0x24c );
	const size_t formation_vt_order = offset( 0x80, 0x40 ); // int ( formation, order*, list*, extra*, queued, -1 ): the way of all orders. Steel Armor: without the -1
	const size_t object_uid         = offset( 0x70, 0x5c );
	const size_t object_vt_code     = offset( 0x2a0, 0x14c ); // uint32 ( object )
	const size_t unit_side          = offset( 0x820, 0x54c );
	const size_t interface_code[]   = { 0x7ecd0, 0xc5000 }; // Steel Armor, adv_game: the map and the panels

	struct alignas( 16 ) engine_order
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

#ifdef _WIN64
	using order_fn = int( ENGINE* )( void*, engine_order*, engine_list*, uint32_t*, char, int );
	#define LAST , int last
	#define GIVE_LAST( value ) , value
#else
	using order_fn = int( ENGINE* )( void*, engine_order*, engine_list*, uint32_t*, char );
	#define LAST
	#define GIVE_LAST( value )
#endif

	const gtm_api*   gt;
	orders::given_fn given;
	order_fn         original;
	int              depth; // an order can give others: they are part of it

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	bool from_interface( void* code )
	{
		if ( armor )
		{
			size_t from = ( size_t )( ( char* )code - ( char* )gt->module( "adv_game" ) );
			return from >= interface_code[0] && from < interface_code[1];
		}
		HMODULE library = nullptr;
		GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, ( const char* )code, &library );
		return library && library == GetModuleHandleA( "adv_interf.codelib" );
	}

	int ENGINE on_order( void* formation, engine_order* what, engine_list* who, uint32_t* extra, char queued LAST )
	{
		orders::order o = {};
		if ( !depth && who->count && who->count <= orders::max_units )
		{
			o.type = what->type, o.queued = queued != 0, o.has_extra = extra != nullptr, o.count = who->count;
			memcpy( o.place, what->place, sizeof o.place );
			memcpy( o.direction, what->direction, sizeof o.direction );
			extra ? ( void )memcpy( o.extra, extra, sizeof o.extra ) : ( void )0;
			o.target = what->target ? orders::name_of( what->target ) : orders::unit{};
			for ( uint32_t i = 0; i < o.count; ++i )
			{
				o.units[i] = orders::name_of( who->units[i] );
			}
			if ( given( o, from_interface( __builtin_return_address( 0 ) ) ) )
			{
				return -1;
			}
		}
		++depth;
		int result = original( formation, what, who, extra, queued GIVE_LAST( last ) );
		--depth;
		return result;
	}
} // namespace

orders::unit orders::name_of( void* object )
{
	return { at<uint32_t>( object, object_uid ), at<uint32_t( ENGINE* )( void* )>( at<void*>( object, 0 ), object_vt_code )( object ) };
}

// Looks among the men and vehicles only, so a number from another PC never leads to another kind of object.
void* orders::find( const orders::unit& wanted )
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

bool orders::start( const gtm_api* api, given_fn fn )
{
	gt = api, given = fn;
	void* intereff  = gt->find( "i_intereff", "intereff" );
	void* formation = intereff ? at<void*>( intereff, intereff_formation ) : nullptr;
	if ( formation && !original )
	{
		original = ( order_fn )gt->hook_vtable( at<void*>( formation, 0 ), formation_vt_order, ( void* )on_order );
	}
	return original != nullptr;
}

const char* orders::fault( const order& o, uint32_t side )
{
	if ( o.type > 37 || ( o.type > 22 && o.type < 31 ) ) // 26 to 30 belong to the deployment: placement.cpp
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
		for ( uint32_t k = 0; k < i; ++k )
		{
			if ( o.units[k].uid == o.units[i].uid )
			{
				return "a unit twice";
			}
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
	if ( !intereff || !original || !o.count || o.count > max_units )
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
	uint32_t    extra[extras];
	memcpy( extra, o.extra, sizeof extra );
	++depth;
	int result = original( at<void*>( intereff, intereff_formation ), &what, &who, o.has_extra ? extra : nullptr, ( char )o.queued GIVE_LAST( -1 ) );
	--depth;
	return armor || result != -1; // Steel Armor has -1 also for an order that only sets a mark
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

const char* orders::drive( void* vehicle, float x, float z )
{
	if ( !gt )
	{
		return "no multiplayer battle";
	}
	order     o = {};
	gtm_place seat;
	o.count    = 1;
	o.units[0] = name_of( vehicle );
	o.place[0] = x, o.place[2] = z, o.place[3] = 1, o.direction[2] = 1;
	for ( int i = 0; !gt->vehicle_place( vehicle, i, &seat ) && o.count < max_units; ++i )
	{
		if ( seat.soldier )
		{
			o.units[o.count++] = name_of( seat.soldier );
		}
	}
	start( gt, given );
	const char* wrong = fault( o, at<uint32_t>( vehicle, unit_side ) );
	return wrong ? wrong : given && given( o, true ) ? "sent"
	             : carry_out( o )                    ? "carried out"
	                                                 : "refused by the engine";
}
