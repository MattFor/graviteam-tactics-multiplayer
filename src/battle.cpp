#include "battle.h"
#include "engine.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <windows.h>

namespace
{
	const size_t most_bytes    = 16 << 20;
	const char*  start_file    = armor ? "modkit\\multiplayer.mispack" : "data\\common\\shared\\config\\tacgame_image.cfgpack";
	const size_t start_mission = 0x12e90; // Steel Armor: u8( opgame, char* file in the folder missions, u8 only_ask )

	template <class T>
	T& at( void* object, size_t offset )
	{
		return *( T* )( ( char* )object + offset );
	}

	// Where the four letters of a side are: 32 bytes before the name of the field. 0 without it.
	size_t value( const std::vector<uint8_t>& image, std::string_view name )
	{
		size_t found = ( size_t )( std::search( image.begin(), image.end(), name.begin(), name.end() ) - image.begin() );
		return found == image.size() || found < 64 ? 0 : found - 32;
	}

	template <class F>
	F* function( char* base, size_t rva )
	{
		return ( F* )( void* )( base + rva );
	}
} // namespace

std::vector<uint8_t> battle::load( const gtm_api* gt, const char* mission )
{
	if ( armor )
	{
		// the name comes from another PC: it must not lead out of the folder
		char                 path[MAX_PATH];
		bool                 plain = *mission && std::all_of( mission, mission + strlen( mission ), []( char c ) { return isalnum( ( unsigned char )c ) || c == '_' || c == '-'; } );
		FILE*                in    = plain && snprintf( path, sizeof path, "data\\mtc80\\shared\\missions\\%s.mispack", mission ) > 0 ? fopen( path, "rb" ) : nullptr;
		std::vector<uint8_t> file( in ? most_bytes : 0 );
		size_t               got = in ? fread( file.data(), 1, file.size(), in ) : 0;
		in ? ( void )fclose( in ) : ( void )0;
		return { file.begin(), file.begin() + ( ptrdiff_t )got };
	}
	char* menu   = ( char* )gt->module( "adv_opgame" );
	void* opgame = menu ? gt->find( "i_opgame", "opgame" ) : nullptr;
	char* list   = opgame ? at<char*>( opgame, opgame_missions ) : nullptr;
	for ( uint32_t i = 0; list && i < at<uint32_t>( opgame, opgame_missions + 0xc ); ++i, list += mission_size )
	{
		char* pack = at<char*>( list, mission_pack );
		if ( !pack || strcmp( list + mission_name, mission ) )
		{
			continue;
		}
		static char name[] = "tacgame_image", folder[] = "tacimage", language[] = "loc_def"; // what the menu asks for
		uint32_t    place = function<uint32_t( void*, char*, char*, char* )>( menu, find_in_pack )( pack, name, folder, language );
		if ( place == ~0u )
		{
			return {};
		}
		char*  table = at<char*>( pack, pack_table );
		size_t size  = at<size_t>( table, ( at<uint32_t>( table, 8 ) + ( size_t )place * 16 ) * 8 + 0x50 );
		void*  data  = size && size < most_bytes ? function<void*( void*, uint32_t )>( menu, unpack )( pack, place ) : nullptr;
		if ( !data )
		{
			return {};
		}
		std::vector<uint8_t> image( ( uint8_t* )data, ( uint8_t* )data + size );
		function<void( void*, void* )>( menu, unpack_free )( pack, data );
		return image;
	}
	return {};
}

bool battle::sides( const std::vector<uint8_t>& image, char ( &names )[2][5] )
{
	size_t mine = value( image, std::string_view( "user_side", 10 ) ), theirs = value( image, std::string_view( "enemy_side", 11 ) );
	if ( !mine || !theirs )
	{
		return false;
	}
	names[0][4] = names[1][4] = 0;
	memcpy( names[0], &image[mine], 4 );
	memcpy( names[1], &image[theirs], 4 );
	return true;
}

bool battle::other_side( std::vector<uint8_t>& image )
{
	size_t mine = value( image, std::string_view( "user_side", 10 ) ), theirs = value( image, std::string_view( "enemy_side", 11 ) );
	if ( !mine || !theirs )
	{
		return false;
	}
	std::swap_ranges( &image[mine], &image[mine] + 4, &image[theirs] );
	int squads = 0;
	for ( size_t i = 0; i + 4 <= image.size(); i += 4 ) // who commands each squad
	{
		bool own = !memcmp( &image[i], "USER", 4 ) || ( armor && !memcmp( &image[i], "ALIE", 4 ) ); // of the player's side, but the computer's
		if ( own || !memcmp( &image[i], "ENEM", 4 ) )
		{
			memcpy( &image[i], own ? "ENEM" : "USER", 4 );
			++squads;
		}
	}
	return squads > 1;
}

bool battle::begin( const gtm_api* gt, const std::vector<uint8_t>& image )
{
	char* menu   = ( char* )gt->module( "adv_opgame" );
	void* opgame = menu ? gt->find( "i_opgame", "opgame" ) : nullptr;
	FILE* out    = opgame && !image.empty() ? fopen( start_file, "wb" ) : nullptr;
	if ( !out )
	{
		return false;
	}
	bool good = fwrite( image.data(), 1, image.size(), out ) == image.size();
	good      = !fclose( out ) && good;
	if ( good && armor )
	{
		return function<char __stdcall( void*, const char*, char )>( menu, start_mission )( opgame, "..\\..\\..\\..\\modkit\\multiplayer.mispack", 0 );
	}
	if ( good )
	{
		static char all[] = "*:*";
		function<void( void*, char* )>( menu, begin_battle )( opgame, all );
	}
	return good;
}
