// The two engines: the 64-bit one of the tactics games (Dec 27 and Dec 18 2026), and the 32-bit one of Steel Armor.
#pragma once
#include <cstddef>

constexpr bool armor = sizeof( void* ) == 4;

void engine_init( void* base_shell );
bool engine_dec27();

// Where a thing is in each of them.
constexpr size_t offset( size_t tactics, size_t steel_armor )
{
	return armor ? steel_armor : tactics;
}

inline size_t offset( size_t dec27, size_t dec18, size_t steel_armor )
{
	return armor ? steel_armor : engine_dec27() ? dec27
	                                            : dec18;
}

inline size_t tactics_rva( size_t dec27, size_t dec18 )
{
	return engine_dec27() ? dec27 : dec18;
}

// How the engine calls its virtual functions: 32-bit code keeps the object in ecx.
#ifdef _WIN64
	#define ENGINE
#else
	#define ENGINE __thiscall
#endif
