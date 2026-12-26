// The state of a unit as the host sends it, and how another PC takes it over.
#pragma once
#include "gtmod.h"
#include <cstdint>

namespace units
{
	void start( const gtm_api* api );
	// Puts a unit at a place at once, on the ground, with its crew. yaw: 0 is +z, pi/2 is +x.
	void place( void* unit, const float position[3], float yaw );
	// For each side: units, men alive, and how many moved more than 1 m since the last call.
	void moved( char* reply, size_t size );
	void test( const char* args, char* reply, size_t size );
} // namespace units
