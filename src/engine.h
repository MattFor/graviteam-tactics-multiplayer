// The two engines: the 64-bit one of the tactics games, and the 32-bit one of Steel Armor.
#pragma once
#include "gtmod.h"
#include "places.h"
#include <cstddef>

constexpr bool armor = sizeof( void* ) == 4;

// Finds the places of places.h in this build of the game. False when one of them is not found.
bool engine_init( const gtm_api* gt );

// Where a thing is in each of them.
constexpr size_t offset( size_t tactics, size_t steel_armor )
{
	return armor ? steel_armor : tactics;
}

// How the engine calls its virtual functions: 32-bit code keeps the object in ecx.
#ifdef _WIN64
	#define ENGINE
#else
	#define ENGINE __thiscall
#endif
