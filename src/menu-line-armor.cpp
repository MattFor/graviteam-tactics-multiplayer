// The line MULTIPLAYER of menu-line.cpp for Steel Armor. Its list is another page, and here the page that the game does
// not use is the list of the older games. This interface has a number for a page and one for a line, no handles.
#include "engine.h"
#include "menu-line.h"
#include <cstring>
#include <iterator>
#include <windows.h>

namespace
{
	// basic_game of Steel Armor 5.81: i_controls:controls has the pages of the interface.
	enum slot
	{
		load_page   = 0x14, // int ( table file, page, shown ), -1 without it
		find_page   = 0x18, // int ( page )
		show_page   = 0x20, // ( page, shown )
		hide_line   = 0x40, // ( page, line, hidden )
		set_caption = 0x48, // ( page, line, text )
		set_help    = 0x50, // ( page, line, text, -1: no key of a text table )
		set_place   = 0x70, // ( page, line, x y z w )
		on_click    = 0x88  // ( page, message, handler, null )
	};
	constexpr size_t lay_out = 0x54460; // ( controls, page, 0 )

	struct line
	{
		char        a[0x40];
		const char* name;
		char        b[4];
		unsigned    colours[2];
		char        c[0xac];
		int         side; // where the text begins
		char        d[0x70];
	};
	static_assert( sizeof( line ) == 0x170 );

	struct page
	{
		char     a[0x8c];
		float    place[9]; // the shift, the place and the scale of the sheet
		char     b[0x60];
		line*    lines;
		char     c[4];
		unsigned count;
		char     d[0x10d];
		bool     shown;
		char     e[6];
		bool     on_top; // gets a click before the other pages
		char     f[0xf];
	};
	static_assert( sizeof( page ) == 0x240 );

	struct handler
	{
		void ( *fn )( void*, unsigned, void* );
		void* object;
	};

	constexpr const char* list_lines[] = { "back", "back_menu", "profile", "single", "campaign", "qbattle", "encycl", "options", "redefine", "misc", "credits", "exit" };
	constexpr const char* own_lines[]  = { "back", "back_menu", "profile", "campaign", "qbattle", "encycl", "options", "redefine", "misc", "credits", "exit" };
	constexpr unsigned    back_menu = 1, first_line = 2, list_campaign = 4, own_campaign = 3;
	constexpr float       step = 16.2f, away = 1000, own_x = 74, own_y = -19.4f; // on the sheet

	const gtm_api* gt;
	char*          pages; // i_controls:controls
	int            list, own;
	bool           done;

	template <class R = void, class... A>
	R call( slot s, A... a )
	{
		return ( *reinterpret_cast<R( ENGINE*** )( void*, A... )>( pages ) )[s / sizeof( void* )]( pages, a... );
	}

	page& at( int index )
	{
		return ( *reinterpret_cast<page**>( pages + 0x10c ) )[index];
	}

	template <unsigned count>
	bool has( const page& p, const char* const ( &names )[count] )
	{
		for ( unsigned i = 0; p.count == count && i < count; ++i )
		{
			if ( strcmp( p.lines[i].name, names[i] ) )
			{
				return false;
			}
		}
		return p.count == count;
	}

	void place( int page, unsigned line, float x, float y )
	{
		float offset[4] = { x, y, 0, 0 };
		call( set_place, page, line, offset );
	}

	void clicked( void*, unsigned, void* )
	{
		gt->menu_show( "Multiplayer" );
	}

	bool add()
	{
		own = has( at( list ), list_lines ) ? call<int>( load_page, "tabs\\menu.cfgpack", "first", 0 ) : -1;
		if ( own < 0 || !has( at( own ), own_lines ) )
		{
			return false;
		}
		page &from = at( list ), &to = at( own );
		memcpy( to.place, from.place, sizeof to.place );
		to.on_top = true; // the sheet of the list is under the line too
		memcpy( to.lines[own_campaign].colours, from.lines[list_campaign].colours, sizeof line::colours );
		to.lines[own_campaign].side = from.lines[list_campaign].side;
		( ( void( ENGINE* )( void*, page*, char ) )( ( char* )gt->module( "basic_game" ) + lay_out ) )( pages, &to, 0 );
		for ( unsigned i = first_line; i < std::size( list_lines ); ++i )
		{
			place( list, i, 0, i <= list_campaign ? step / 2 : -step / 2 );
		}
		for ( unsigned i = first_line; i < std::size( own_lines ); ++i )
		{
			call( hide_line, own, i, i != own_campaign );
		}
		// The lines hang on the sheet, and a hidden sheet hides them. So it leaves the screen, and the line comes back.
		place( own, back_menu, 0, -away );
		place( own, own_campaign, own_x, away + own_y );
		call( set_caption, own, own_campaign, "MULTIPLAYER" );
		call( set_help, own, own_campaign, "Battles with other players over the internet", -1 );
		handler h = { clicked, nullptr };
		call( on_click, own, "do_mm_campaign", &h, nullptr );
		return true;
	}
} // namespace

void menu_line::start( const gtm_api* api )
{
	gt = api;
}

void menu_line::frame()
{
	if ( !done )
	{
		pages = static_cast<char*>( gt->find( "i_controls", "controls" ) );
		list  = pages ? call<int>( find_page, "first_mtc80" ) : -1;
		if ( list < 0 )
		{
			return;
		}
		done = true;
		if ( !add() )
		{
			gt->log( "multiplayer: the main menu is not the known one, the page opens with the key of the mods only" );
			pages = nullptr;
		}
	}
	if ( pages && at( own ).shown != at( list ).shown )
	{
		call( show_page, own, at( list ).shown );
	}
}
