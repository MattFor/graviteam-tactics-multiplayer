// The two engines: the 64-bit one of the tactics games, and the 32-bit one of Steel Armor.
#pragma once
#include <cstddef>

constexpr bool armor = sizeof( void* ) == 4;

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
