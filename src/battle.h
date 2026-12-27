// Starts a shipped battle from the main menu, seen from one of its two sides.
#pragma once
#include "gtmod.h"
#include <cstdint>
#include <vector>

namespace battle
{
	// The start file of a mission, as the game's own menu extracts it. Steel Armor has none: the mission itself.
	// Empty: not in the menu, or no such mission.
	std::vector<uint8_t> load( const gtm_api* api, const char* mission );
	// The names of the two sides, such as "USA": first the one that the mission gives to the player.
	bool sides( const std::vector<uint8_t>& image, char ( &names )[2][5] );
	// Turns the start file round: the player gets the other side and its squads. False: the file has no two sides.
	bool other_side( std::vector<uint8_t>& image );
	// Ends the menu and starts the battle. It does not touch the saved games. Main thread only.
	bool begin( const gtm_api* api, const std::vector<uint8_t>& image );
} // namespace battle
