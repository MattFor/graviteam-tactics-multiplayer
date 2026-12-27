// Messages as bytes. A reader never reads past the end: it returns zeros and good() turns false.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

class writer
{
	uint8_t bytes[4096];
	int     used = 0;
	bool    fits = true;

public:
	template <class T>
	writer& put( const T& value )
	{
		static_assert( std::is_arithmetic_v<T> && sizeof( T ) <= 4 ); // no size_t: it is shorter in a 32-bit game
		return raw( &value, sizeof value );
	}
	writer& raw( const void* from, size_t size )
	{
		if ( ( fits = fits && size <= sizeof bytes - ( size_t )used ) )
		{
			memcpy( bytes + used, from, size );
			used += ( int )size;
		}
		return *this;
	}
	writer& text( const char* t )
	{
		uint8_t length = ( uint8_t )strnlen( t, 255 );
		return put( length ).raw( t, length );
	}
	const uint8_t* data() const
	{
		return bytes;
	}
	int size() const
	{
		return fits ? used : 0;
	}
	void clear()
	{
		used = 0, fits = true;
	}
};

class reader
{
	const uint8_t* at;
	int            left;
	bool           ok = true;

public:
	reader( const uint8_t* data, int size ) :
		at( data ),
		left( size )
	{
	}
	bool raw( void* to, size_t size )
	{
		if ( !ok || size > ( size_t )left )
		{
			memset( to, 0, size );
			return ok = false;
		}
		memcpy( to, at, size );
		at += size, left -= ( int )size;
		return true;
	}
	template <class T>
	T get()
	{
		static_assert( std::is_arithmetic_v<T> && sizeof( T ) <= 4 );
		T value;
		raw( &value, sizeof value );
		return value;
	}
	// A number that the engine may see: finite and not far outside any map.
	float number()
	{
		float value = get<float>();
		ok          = ok && std::isfinite( value ) && fabsf( value ) < 1e5f;
		return ok ? value : 0;
	}
	// Printable ASCII only; a longer text than the room is an error.
	template <size_t n>
	void text( char ( &out )[n] )
	{
		uint8_t length = get<uint8_t>();
		ok             = ok && length < n;
		if ( !raw( out, ok ? length : 0 ) )
		{
			length = 0;
		}
		out[length] = 0;
		for ( char* c = out; *c; ++c )
		{
			*c = *c < ' ' || *c > '~' ? '?' : *c;
		}
	}
	const uint8_t* rest( int size )
	{
		const uint8_t* here = at;
		ok                  = ok && size >= 0 && size <= left;
		at += ok ? size : 0, left -= ok ? size : 0;
		return ok ? here : nullptr;
	}
	bool good() const
	{
		return ok;
	}
	bool done() const
	{
		return ok && !left;
	}
};
