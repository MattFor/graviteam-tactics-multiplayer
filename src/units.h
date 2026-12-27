// The state of units as the host sends it, and how another PC takes it over.
#pragma once
#include "gtmod.h"
#include "orders.h"
#include "wire.h"
#include <functional>

namespace units
{
	void start( const gtm_api* api );

	// What one player commands. A mission of Steel Armor can have a single platoon, so there it is the squad: a tank with its crew.
	uint32_t platoon( uint32_t code );
	uint32_t side( void* unit );
	bool     close( void* man, void* vehicle ); // he can get in
	// A person commands the squads of this side, or the computer does.
	void commanded( uint32_t side, bool by_person );

	using filter = std::function<bool( uint32_t code, float x, float z )>;
	// Writes where the next units are, at most size bytes. False: this was the last part of the round.
	bool put_places( writer& w, int size, const filter& which );
	// Host: the next vehicle whose damage has changed. Returns the number of bytes, 0 for none.
	int next_damage( orders::unit& u, uint8_t* out, int size );
	// Learns the way of the units of the host, seats the men as there, and lets die who is dead for the host.
	void take_places( reader& r );
	// Guest, in each picture: leads the units along that way.
	void follow();
	// The same in the deployment, for the units that may stand there: each one exactly, and nothing else.
	void take_deployment( reader& r, const filter& which );
	// Guest, after the host has gone: nobody tells the men any more when they may come back.
	void back_to_guns();
	// Guest: he got in or out here, and the host does not know it yet.
	void rode( void* man );

	void put_hand( writer& w, const gtm_hand& h );
	void get_hand( reader& r, gtm_hand& h );

	// Puts a unit at a place at once, on the ground, with its crew. yaw: 0 is +z, pi/2 is +x.
	void place( void* unit, const float position[3], float yaw );
	void test( const char* args, char* reply, size_t size );
	// For tests: writes one line for each unit to a file.
	void list( const char* file, char* reply, size_t size );
} // namespace units
