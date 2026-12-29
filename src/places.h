// The places in the engine: the address of a function in its library, the offset of a field, the size of a structure.
// The first number is of the 64-bit engine, in the build that engine.map was made from. engine_init() puts the numbers of
// the running game in. The second is of Steel Armor, which never changes. gtmap of the modkit reads and writes these lines:
// see "A new place in the engine" in docs/design.md.
#pragma once
#include <cstddef>

#ifdef _WIN64
struct place
{
	const char*          name;
	size_t               value;
	place*               next;
	static inline place* first = nullptr;

	place( const char* n, size_t v ) :
		name( n ),
		value( v ),
		next( first )
	{
		first = this;
	}
	place( const place& ) = delete;
	operator size_t() const
	{
		return value;
	}
};
	#define PLACE( name, tactics, steel_armor ) inline place name( #name, tactics )
#else
	#define PLACE( name, tactics, steel_armor ) inline constexpr size_t name = steel_armor
#endif

// i_opgame: the menu and the operational map
PLACE( opgame_missions, 0x6d60, 0 ); // mission[], and the count at + 0xc
PLACE( mission_size, 0xc18, 0 );
PLACE( mission_name, 0x9e6, 0 );    // char[]: the file without its ending
PLACE( mission_pack, 0xba0, 0 );    // pack*
PLACE( pack_table, 0xa8, 0 );       // what the pack holds
PLACE( find_in_pack, 0x85fe0, 0 );  // adv_opgame: u32( pack, char* name, char* folder, char* language ), -1 without it
PLACE( unpack, 0x1c3a0, 0 );        // adv_opgame: void*( pack, u32 )
PLACE( unpack_free, 0x1c420, 0 );   // adv_opgame: void( pack, void* )
PLACE( begin_battle, 0x12f420, 0 ); // adv_opgame: void( opgame, char* "*:*" )

// i_controls: the pages of the interface
PLACE( controls_vt_load_page, 0x18, 0 );   // ( out handle, table file, page, shown )
PLACE( controls_vt_show_page, 0x30, 0 );   // ( page, shown, -1, -1 )
PLACE( controls_vt_hide_line, 0x68, 0 );   // ( line, hidden )
PLACE( controls_vt_set_caption, 0x80, 0 ); // ( line, text, 3: the caption )
PLACE( controls_vt_set_help, 0x88, 0 );    // ( line, text, -1: no key of a text table )
PLACE( controls_vt_set_place, 0xc8, 0 );   // ( line, x y z w )
PLACE( controls_vt_on_click, 0x100, 0 );   // ( page, message, handler, null )
PLACE( controls_vt_shift_page, 0x1d0, 0 ); // ( page, x, y in pixels )
PLACE( controls_pages, 0x170, 0 );         // page[]
PLACE( controls_names, 0x1a0, 0 );         // name[], and the count at + 0xc
PLACE( page_size, 0x1c0, 0 );
PLACE( page_place, 0x90, 0 );  // float[4]
PLACE( page_lines, 0x150, 0 ); // line[], and the count at + 0xc
PLACE( page_font, 0x170, 0 );  // u32
PLACE( page_shown, 0x1ad, 0 ); // u8
PLACE( line_size, 0x1f0, 0 );
PLACE( line_name, 0x40, 0 ); // char*
PLACE( line_colour, 0x4c, 0 );
PLACE( line_colour2, 0x50, 0 );
PLACE( line_middle, 0x158, 0 ); // the text in the middle

// orders
PLACE( intereff_formation, 0x2f8, 0x24c );
PLACE( formation_vt_order, 0x80, 0x40 ); // int ( formation, order*, list*, extra*, queued, -1 ): the way of all orders. Steel Armor: without the -1
PLACE( object_uid, 0x70, 0x5c );
PLACE( unit_vt_code, 0x2a0, 0x14c ); // uint32 ( unit )
PLACE( unit_side, 0x820, 0x54c );

// the deployment
PLACE( intereff_deployment, 0x1009, 0 ); // u8
PLACE( placer_vt_put, 0x18, 0 );         // u8( placer, u32 squad, float[4], float* direction or NULL )
PLACE( divisions_vt_squad, 0x58, 0x30 ); // squad*( divisions, u32 code )
PLACE( divisions_vt_units, 0xa8, 0 );    // struct { void** units; u32 room, count }*( divisions, u32 )
PLACE( divisions_vt_area, 0xb8, 0 );     // float[4]*( divisions, u32 ): least x and z, greatest x and z
PLACE( squad_place, 0x100, 0 );          // float[4]
PLACE( squad_direction, 0x39c, 0 );      // u32
PLACE( squad_cell, 0x3a0, 0 );           // u32 cell, u32 kind
PLACE( squad_commander, 0x38c, 0x2a8 );  // four letters
PLACE( unit_vt_seated, 0x350, 0 );       // void( unit, u8 )
PLACE( human_seated, 0x34bf, 0 );        // u8

// the time and the end of a battle
PLACE( timer_vt_pause, 0x28, 0x1c );         // void( ctrltimer, u8 )
PLACE( timer_paused, 0x2ac, 0x110 );         // u8
PLACE( pause_key, 0x44380, 0 );              // adv_interf: what the pause key does
PLACE( pause_key2, 0x44540, 0 );             // adv_interf: and its second part
PLACE( gamespec_player_side, 0x260, 0x274 ); // and the enemy's
PLACE( gamespec_vt_set_speed, 0xa0, 0x64 );  // void( gamespec, int ): 0 is normal speed
PLACE( trigman_end_in, 0x2a8, 0x2e30 );      // float seconds, -1 without an end in sight
PLACE( trigman_over, 0xf51, 0x2e6c );        // u8
PLACE( window_goes_on, 0x2a9, 0x12b );       // u8, the engine's option lost_fwork: work while another window is in front

// shots
PLACE( techn_fire_round, 0x199e10, 0 );  // adv_physic: void( techn, weapon*, int, u64 )
PLACE( human_launch, 0x107e90, 0 );      // adv_physic: void( human, u32 weapon, int, u32 )
PLACE( shellphys_vt_spawn, 0x18, 0x14 ); // void( shellphys, round*, u32 flags, float drawn_from[4] or null, unit* or null, u32 place ); Steel Armor: without the last two
PLACE( round_speed, 0x30, 0x30 );        // float m/s
PLACE( round_weapon, 0x40, 0x38 );       // its description
PLACE( round_shooter, 0x48, 0x3c );      // unit*
PLACE( round_target, 0x50, 0x40 );       // unit*, or null
PLACE( round_number, 0x6c, 0x50 );       // u32: how many shots the weapon had fired
PLACE( techn_weapons, 0x1d58, 0x1084 );  // weapon[], and the count at + array_count
PLACE( techn_weapon_size, 0x1e0, 0x170 );
PLACE( techn_shells, 0x1d40, 0x1074 ); // shell[] the same way
PLACE( human_weapons, 0x4160, 0x1ab0 );
PLACE( human_weapon_size, 0x200, 0x180 );
PLACE( human_shells, 0x4178, 0x1aa0 );
PLACE( weapon_def, 0x58, 0x50 );    // its description
PLACE( weapon_loaded, 0xf8, 0x98 ); // u32 index of the shell
PLACE( weapon_shots, 0x11c, 0xc0 );
PLACE( weapon_pending, 0x130, 0xd4 );    // u32 shots still to fire
PLACE( weapon_def_calibre, 0x90, 0x90 ); // float m

// units
PLACE( unit_vt_place, 0x88, 0x48 );        // vehicle: void( unit, float[4], float yaw, u8 use_place, u8 use_yaw, u8 0, u8 on_ground ); man: the first five. Steel Armor: both without the last one
PLACE( unit_matrix, 0x100, 0xb0 );         // float[3][4]: right, up, forward. The physics goes on from here
PLACE( unit_position, 0x1c0, 0x1c0 );      // float[4]
PLACE( unit_velocity, 0x1e0, 0x1e0 );      // float[8]: along the axes of the map, and around those of the unit
PLACE( human_health, 0x7f8, 0x538 );       // float
PLACE( human_wound, 0xeee60, 0 );          // adv_physic: void( human, int kind, float severity, hit*, int )
PLACE( human_post, 0x4a8d, 0 );            // u8: his gun does not need him, and he waits at a random spot behind it
PLACE( techn_roll_speed, 0x3840, 0x1270 ); // float m/s
PLACE( techn_places, 0x2050, 0x2050 );     // place[], one for each man of the crew
PLACE( place_size, 0x190, 0x190 );
PLACE( place_point, 0x90, 0x90 ); // float[4]
PLACE( place_away, 0xa0, 0xa0 );  // u8: he goes to the point instead of his place, to fetch shells
