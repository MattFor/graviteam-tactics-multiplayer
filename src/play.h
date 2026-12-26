// The battle: the host decides, the others send orders and get corrections.
#pragma once
#include "gtmod.h"
#include "session.h"

namespace play
{
	void start( const gtm_api* api, const session& s );
	void command( const char* args, char* reply, size_t size );
} // namespace play
