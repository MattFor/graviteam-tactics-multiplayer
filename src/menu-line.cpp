// The game has no function that adds a line to a page. So this loads a second page over the list, hides all of it but
// one line, and puts that line between the lines of the list.
#include "menu-line.h"
#include "engine.h"
#include <cstring>
#include <iterator>
#include <windows.h>

namespace
{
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

	template <class T>
	T& at( char* object, size_t offset )
	{
		return *reinterpret_cast<T*>( object + offset );
	}

	template <class... A>
	void call( size_t slot, A... a )
	{
		( *reinterpret_cast<void( ENGINE*** )( void*, A... )>( pages ) )[slot / sizeof( void* )]( pages, a... );
	}

	char* page( unsigned index )
	{
		return at<char*>( pages, controls_pages ) + index * page_size;
	}

	unsigned handle( unsigned index, unsigned line = 0xfff )
	{
		return index << 12 | line;
	}

	bool find_list()
	{
		page_name* names = at<page_name*>( pages, controls_names );
		unsigned   count = at<unsigned>( pages, controls_names + 0xc );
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

	bool is_the_list( char* p )
	{
		const unsigned count = at<unsigned>( p, page_lines + 0xc );
		for ( unsigned i = 0; count == std::size( known ) && i < count; ++i )
		{
			if ( strcmp( at<const char*>( at<char*>( p, page_lines ) + i * line_size, line_name ), known[i].name ) )
			{
				return false;
			}
		}
		return count == std::size( known );
	}

	// The list keeps its height: one more line fits when all move closer together.
	float squeezed( float height, bool below )
	{
		return top - ( top - height + ( below ? step : 0 ) ) * ( top - bottom ) / ( top - bottom + step );
	}

	void put( unsigned page, unsigned line, float x, float y )
	{
		float offset[4] = { x, y, 0, 0 };
		call( controls_vt_set_place, handle( page, line ), offset );
	}

	void clicked( void*, unsigned, void* )
	{
		gt->menu_show( "Multiplayer" );
	}

	// The table has a second version of the list, for the left side of the screen, that the game does not use. It has
	// its own sheet: two pages with the same sheet would move and hide their lines together.
	bool load()
	{
		if ( !is_the_list( page( list ) ) )
		{
			return false;
		}
		unsigned out = ~0u;
		call( controls_vt_load_page, &out, "tabs\\menu.cfgpack", "first_left", false );
		own = out >> 12;
		if ( out == ~0u || !is_the_list( page( own ) ) )
		{
			return false;
		}
		char *from = page( list ), *to = page( own );
		memcpy( to + page_place, from + page_place, 4 * sizeof( float ) );
		at<unsigned>( to, page_font ) = at<unsigned>( from, page_font );
		for ( const size_t field : { line_colour.value, line_colour2.value, line_middle.value } )
		{
			memcpy( at<char*>( to, page_lines ) + campaign * line_size + field, at<char*>( from, page_lines ) + campaign * line_size + field, 4 );
		}
		call( controls_vt_shift_page, handle( own ), 1, 0 ); // a change makes the game lay the page out again
		call( controls_vt_shift_page, handle( own ), 0, 0 );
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
				put( list, i, 0, squeezed( height, height < known[campaign].height ) - height );
				call( controls_vt_hide_line, handle( own, i ), i != campaign );
			}
		}
		// The lines hang on the sheet, and a hidden sheet hides them. So it leaves the screen, and the line comes back.
		put( own, back_tab, 0, -away );
		put( own, campaign, -left_sheet, away + squeezed( known[campaign].height, true ) - known[campaign].height );
		call( controls_vt_set_caption, handle( own, campaign ), "MULTIPLAYER", 3 );
		call( controls_vt_set_help, handle( own, campaign ), "Battles with other players over the internet", -1 );
		handler h = { clicked, nullptr, nullptr };
		call( controls_vt_on_click, handle( own ), "do_mm_campaign", &h, nullptr );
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
	if ( pages && at<bool>( page( own ), page_shown ) != at<bool>( page( list ), page_shown ) )
	{
		call( controls_vt_show_page, handle( own ), at<bool>( page( list ), page_shown ), ~0u, ~0u );
	}
}
