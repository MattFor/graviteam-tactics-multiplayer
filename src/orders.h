// The orders of a player as plain fields: read from the engine, checked, and given to the engine again.
#pragma once
#include "engine.h"
#include "gtmod.h"
#include <cstdint>

namespace orders
{
	const int max_units = 64;
	const int extras    = armor ? 7 : 5;

	struct unit
	{
		uint32_t uid;  // the place in the engine's list of objects, the same on each PC that loaded the same battle
		uint32_t code; // the engine's number for the man or vehicle; both must fit
	};

	struct order
	{
		uint32_t type;
		float    place[4], direction[4];
		unit     target;        // uid 0: none
		uint32_t extra[extras]; // the first four are numbers, the rest are marks: bits, or bytes in Steel Armor
		uint8_t  has_extra, queued;
		uint32_t count;
		unit     units[max_units];
	};

	// Called for each order that a player or the computer gives. True: the engine does not carry it out now.
	using given_fn = bool ( * )( const order&, bool by_player );

	bool  start( const gtm_api* api, given_fn given );
	unit  name_of( void* object );
	void* find( const unit& wanted ); // a man or a vehicle, or nullptr
	// Why the order must not go to the engine, or nullptr. side: every unit must belong to it.
	const char* fault( const order& o, uint32_t side );
	// A number for all units with their sides. The same on two PCs: they can play together.
	uint32_t fingerprint( int* count );
	// For tests: the player orders a vehicle and its crew to a point. Returns what came of it.
	const char* drive( void* vehicle, float x, float z );
	// Gives a checked order to the engine. False when the engine refused it.
	bool carry_out( const order& o );
} // namespace orders
