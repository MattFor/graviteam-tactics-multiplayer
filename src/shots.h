// Shots: only the host decides what a gun fires. The guests see the same shells and bullets, each on the same way.
#pragma once
#include "gtmod.h"
#include "orders.h"
#include "wire.h"

namespace shots
{
	enum mode
	{
		off, // each gun fires as in a game without other players
		host,
		guest
	};

	bool start( const gtm_api* api );
	void set( mode now );
	// Host: the next shots as a message, at most size bytes. Shells and bullets go apart. False: there are none.
	bool put( writer& w, int size, bool shells );
	// Guest: fires them here.
	void take( reader& r );
	void test( char* reply, size_t size );
} // namespace shots
