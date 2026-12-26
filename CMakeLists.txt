cmake_minimum_required(VERSION 3.21)
project(graviteam-tactics-multiplayer VERSION 0.0.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR MSVC)
	message(FATAL_ERROR "Build with MinGW-w64 for 64-bit Windows: cmake --preset mingw")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_SHARED_LIBRARY_PREFIX "")
add_compile_options(-Wall -Wextra -fno-exceptions -fno-rtti)
# no runtime DLLs: the game folder has none of them
add_link_options(-static)

add_library(multiplayer SHARED src/multiplayer.cpp src/orders.cpp src/page.cpp src/units.cpp src/battle.cpp)

# cmake --install build --prefix "<game folder>"
install(TARGETS multiplayer RUNTIME DESTINATION modkit/mods)
