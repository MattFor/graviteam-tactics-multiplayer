// How the engine calls its virtual functions: 32-bit code keeps the object in ecx.
#pragma once

#ifdef _WIN64
	#define ENGINE
#else
	#define ENGINE __thiscall
#endif
