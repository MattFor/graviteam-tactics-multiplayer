// The deployment before a battle: each player puts his own squads into the cells of the map.
#pragma once
#include "gtmod.h"

namespace placement
{
	struct spot
	{
		uint32_t squad = 0;
		float    x = 0, z = 0;
		uint8_t  direction = 0; // 0..7
		uint8_t  seated    = 0; // the men start in their vehicle
	};

	// may: this PC may place the squad. Else a click on it does nothing.
	void start( const gtm_api* api, bool ( *may )( uint32_t squad ) );
	// The battle has this phase, and it is not over on this PC.
	bool open();
	// The next squad that stands otherwise than at the last call or put. False: no more.
	bool changed( spot& out );
	// False: the engine refuses, because the cell is taken or not in the squad's area.
	bool put( const spot& s );
	// How this squad stands now, and the same for the squad with this index. False: no such squad.
	bool now( uint32_t squad, spot& out );
	bool nth( int index, spot& out );
	// For tests: what a click on a cell does with this squad.
	bool click( uint32_t squad, float x, float z );
	// The squad may stand here.
	bool inside( uint32_t squad, float x, float z );
} // namespace placement
