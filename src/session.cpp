#include "session.h"
#include <cstddef>
#include <cstring>
#include <memory>
#include <type_traits>
#include <windows.h>

namespace
{
	const char variable[] = "GRAVITEAM_MULTIPLAYER";
	const char digits[]   = "0123456789abcdef";
	static_assert( std::is_trivially_copyable_v<session> );
	// tests/seats makes it in a 64-bit program, also for a 32-bit game
	static_assert( sizeof( session ) == 572 && offsetof( session, players ) == 124 && sizeof( player ) == 48 && offsetof( session, ends ) == 508 && sizeof( net_address ) == 8 );
} // namespace

// Both processes run the same file of this mod, so the bytes of the struct are the format.
void session_save( const session& s )
{
	auto           text = std::make_unique<char[]>( sizeof s * 2 + 1 );
	const uint8_t* from = ( const uint8_t* )&s;
	for ( size_t i = 0; i < sizeof s; ++i )
	{
		text[i * 2] = digits[from[i] >> 4], text[i * 2 + 1] = digits[from[i] & 15];
	}
	SetEnvironmentVariableA( variable, text.get() );
}

bool session_load( session& s )
{
	auto     text = std::make_unique<char[]>( sizeof s * 2 + 1 );
	uint8_t* to   = ( uint8_t* )&s;
	DWORD    size = GetEnvironmentVariableA( variable, text.get(), sizeof s * 2 + 1 );
	SetEnvironmentVariableA( variable, nullptr );
	if ( size != sizeof s * 2 )
	{
		return false;
	}
	for ( size_t i = 0; i < size; ++i )
	{
		const char* digit = strchr( digits, text[i] );
		if ( !digit )
		{
			return false;
		}
		to[i / 2] = ( uint8_t )( to[i / 2] << 4 | ( digit - digits ) );
	}
	return true;
}
