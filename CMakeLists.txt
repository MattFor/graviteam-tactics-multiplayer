cmake_minimum_required(VERSION 3.21)
project(graviteam-tactics-multiplayer VERSION 1.6.0 LANGUAGES CXX)

if(NOT WIN32 OR MSVC)
	message(FATAL_ERROR "Build with MinGW-w64: cmake --preset mingw, or --preset mingw32 for the 32-bit games")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_SHARED_LIBRARY_PREFIX "")
add_compile_options(-Wall -Wextra -fno-exceptions -fno-rtti)
# no runtime DLLs: the game folder has none of them
add_link_options(-static)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
	# the engine keeps the stack at 4 bytes
	add_compile_options(-msse2 -mfpmath=sse -mstackrealign)
endif()

add_library(multiplayer SHARED
	src/battle.cpp src/hub-client.cpp src/lobby.cpp src/multiplayer.cpp src/net.cpp src/orders.cpp src/page.cpp src/placement.cpp src/play.cpp
	src/session.cpp src/shots.cpp src/units.cpp third_party/monocypher/monocypher.c)
target_sources(multiplayer PRIVATE $<IF:$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>,src/menu-line-armor.cpp,src/menu-line.cpp>)
set_source_files_properties(third_party/monocypher/monocypher.c PROPERTIES LANGUAGE CXX)
set_source_files_properties(src/multiplayer.cpp PROPERTIES COMPILE_DEFINITIONS "ENGINE_MAP=\"${CMAKE_SOURCE_DIR}/src/engine.map\"" OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/src/engine.map)
target_link_libraries(multiplayer PRIVATE ws2_32 bcrypt winhttp)

# cmake --install build --prefix "<game folder>"
install(TARGETS multiplayer RUNTIME DESTINATION modkit/mods)
