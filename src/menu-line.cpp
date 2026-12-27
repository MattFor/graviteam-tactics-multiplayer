// The game has no function that adds a line to a page. So this loads a second page over the list, hides all of it but
// one line, and puts that line between the lines of the list.
#include "menu-line.h"
#include "engine.h"
#include <cstring>
#include <iterator>
#include <windows.h>

namespace
{
	// basic_game, Dec 18 2026: i_controls:controls has the pages of the interface.
	enum slot
	{
		load_page   = 0x18,  // ( out handle, table file, page, shown )
		show_page   = 0x30,  // ( page, shown, -1, -1 )
		hide_line   = 0x68,  // ( line, hidden )
		set_caption = 0x80,  // ( line, text, 3: the caption )
		set_help    = 0x88,  // ( line, text, -1: no key of a text table )
		set_place   = 0xc8,  // ( line, x y z w )
		on_click    = 0x100, // ( page, message, handler, null )
		shift_page  = 0x1d0  // ( page, x, y in pixels )
	};

	constexpr int line_size = 0x1f0;

	struct page
	{
		char     a[0x90];
		float    place[4];
		char     b[0xb0];
		char*    lines;
		char     c[4];
		unsigned count;
		char     d[0x10];
		unsigned font;
		char     e[0x39];
		bool     shown;
		char     f[0x12];
	};
	static_assert( sizeof( void* ) == 4 || sizeof( page ) == 0x1c0 ); // the size in the 32-bit engine is not known

	struct page_name
	{
		uint16_t length;
		char     text[62];
		unsigned index;
	};
	static_assert( sizeof( page_name ) == 0x44 );

	struct handler
	{
		void ( *fn )( void*, unsigned, void* );
		void* object;
		void* adjust;
	};

	struct line
	{
		const char* name;
		float       height; // on the sheet
	};
	constexpr line known[] = {
		{ "back", 0 },
		{ "back_tab", 0 },
		{ "profile", 51.502f },
		{ "train", 37.485f },
		{ "qbattle", 27.393f },
		{ "campaign", 17.301f },
		{ "skirmish", 3.389f },
		{ "qbattle_edit", -6.703f },
		{ "options", -21.709f },
		{ "redefine", -31.801f },
		{ "encycl", -45.713f },
		{ "credits", -55.805f },
		{ "exit", -65.898f },
	};
	constexpr int   back_tab = 1, first_line = 2, campaign = 5;
	constexpr float away = 1000, left_sheet = 37.22f; // how far right the own sheet has its lines
	constexpr float top = known[first_line].height, bottom = known[std::size( known ) - 1].height, step = 10.092f;

	const gtm_api* gt;
	char*          pages; // i_controls:controls
	unsigned       list, own;
	bool           done;

	template <class... A>
	void call( slot s, A... a )
	{
		( *reinterpret_cast<void( ENGINE*** )( void*, A... )>( pages ) )[s / sizeof( void* )]( pages, a... );
	}

	page& at( unsigned index )
	{
		return ( *reinterpret_cast<page**>( pages + 0x170 ) )[index];
	}

	unsigned handle( unsigned index, unsigned line = 0xfff )
	{
		return index << 12 | line;
	}

	bool find_list()
	{
		page_name* names = *reinterpret_cast<page_name**>( pages + 0x1a0 );
		unsigned   count = *reinterpret_cast<unsigned*>( pages + 0x1ac );
		for ( unsigned i = 0; i < count; ++i )
		{
			if ( !strcmp( names[i].text, "first" ) )
			{
				list = names[i].index;
				return true;
			}
		}
		return false;
	}

	bool is_the_list( const page& p )
	{
		for ( unsigned i = 0; p.count == std::size( known ) && i < p.count; ++i )
		{
			if ( strcmp( *reinterpret_cast<const char**>( p.lines + i * line_size + 0x40 ), known[i].name ) )
			{
				return false;
			}
		}
		return p.count == std::size( known );
	}

	// The list keeps its height: one more line fits when all move closer together.
	float squeezed( float height, bool below )
	{
		return top - ( top - height + ( below ? step : 0 ) ) * ( top - bottom ) / ( top - bottom + step );
	}

	void place( unsigned page, unsigned line, float x, float y )
	{
		float offset[4] = { x, y, 0, 0 };
		call( set_place, handle( page, line ), offset );
	}

	void clicked( void*, unsigned, void* )
	{
		gt->menu_show( "Multiplayer" );
	}

	// The table has a second version of the list, for the left side of the screen, that the game does not use. It has
	// its own sheet: two pages with the same sheet would move and hide their lines together.
	bool load()
	{
		if ( !is_the_list( at( list ) ) )
		{
			return false;
		}
		unsigned out = ~0u;
		call( load_page, &out, "tabs\\menu.cfgpack", "first_left", false );
		own = out >> 12;
		if ( out == ~0u || !is_the_list( at( own ) ) )
		{
			return false;
		}
		page &from = at( list ), &to = at( own );
		memcpy( to.place, from.place, sizeof to.place );
		to.font = from.font;
		for ( int field : { 0x4c, 0x50, 0x158 } ) // the colours, and the text in the middle
		{
			memcpy( to.lines + campaign * line_size + field, from.lines + campaign * line_size + field, 4 );
		}
		call( shift_page, handle( own ), 1, 0 ); // a change makes the game lay the page out again
		call( shift_page, handle( own ), 0, 0 );
		return true;
	}

	bool add()
	{
		if ( !load() )
		{
			return false;
		}
		for ( unsigned i = 0; i < std::size( known ); ++i )
		{
			if ( i >= first_line )
			{
				float height = known[i].height;
				place( list, i, 0, squeezed( height, height < known[campaign].height ) - height );
				call( hide_line, handle( own, i ), i != campaign );
			}
		}
		// The lines hang on the sheet, and a hidden sheet hides them. So it leaves the screen, and the line comes back.
		place( own, back_tab, 0, -away );
		place( own, campaign, -left_sheet, away + squeezed( known[campaign].height, true ) - known[campaign].height );
		call( set_caption, handle( own, campaign ), "MULTIPLAYER", 3 );
		call( set_help, handle( own, campaign ), "Battles with other players over the internet", -1 );
		handler h = { clicked, nullptr, nullptr };
		call( on_click, handle( own ), "do_mm_campaign", &h, nullptr );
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
		if ( !pages || !find_list() )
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
		call( show_page, handle( own ), at( list ).shown, ~0u, ~0u );
	}
}
