#include "page.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace
{
	enum row
	{
		about,
		player,
		list_title,
		first_server,
		join_password = first_server + page::most_servers,
		refresh,
		host_title,
		server_name,
		mission_choice,
		mode,
		players,
		host_password,
		cheats,
		control,
		host,
		lobby_title,
		first_player,
		ready = first_player + page::most_players,
		side,
		begin,
		leave,
		rows
	};

	const char* const modes[] = { "together against the computer", "against each other", nullptr };

	const gtm_api* gt;
	page::actions  act;
	page::mission  missions[page::most_missions];
	const char*    mission_names[page::most_missions + 1];
	int            mission_count;
	gtm_option     options[rows];
	const char*    normal[rows]; // the label of a row while it is shown
	char           server_lines[page::most_servers][80], player_lines[page::most_players][80], title[80], message[80];
	char           my_name[25] = "Player", my_server[41] = "Graviteam battle", password_in[33], password_out[33];
	float          mission_value, mode_value, players_value = 2, cheats_value, control_value = 1;
	bool           in_lobby, is_host, two_sides;

	void find_missions( const char* folder )
	{
		char             pattern[MAX_PATH];
		WIN32_FIND_DATAA found;
		snprintf( pattern, sizeof pattern, "%s\\*", folder );
		HANDLE search = FindFirstFileA( pattern, &found );
		if ( search == INVALID_HANDLE_VALUE )
		{
			return;
		}
		do
		{
			char  path[MAX_PATH], name[MAX_PATH];
			char* end;
			snprintf( pattern, sizeof pattern, "%s\\%s\\shared\\missions\\*.mispack", folder, found.cFileName );
			WIN32_FIND_DATAA file;
			HANDLE           files = *found.cFileName == '.' ? INVALID_HANDLE_VALUE : FindFirstFileA( pattern, &file );
			if ( files == INVALID_HANDLE_VALUE )
			{
				continue;
			}
			do
			{
				snprintf( name, sizeof name, "%s", file.cFileName );
				end        = strrchr( name, '.' );
				*end       = 0;
				int length = snprintf( path, sizeof path, "%s\\%s\\shared\\missions\\%s", folder, found.cFileName, file.cFileName );
				if ( mission_count < page::most_missions && strlen( name ) < sizeof missions->name && length < ( int )sizeof path )
				{
					page::mission& m = missions[mission_count++];
					strcpy( m.name, name );
					strcpy( m.file, path );
				}
			} while ( FindNextFileA( files, &file ) );
			FindClose( files );
		} while ( FindNextFileA( search, &found ) );
		FindClose( search );
	}

	void layout()
	{
		for ( int i = 0; i < rows; ++i )
		{
			bool lobby       = i >= lobby_title;
			bool shown       = i == about || lobby == in_lobby;
			shown            = shown && ( i != begin || is_host ) && ( i != ready || !is_host ) && ( i != side || two_sides );
			options[i].label = shown ? normal[i] : "";
		}
	}

	void changed( int index, void* )
	{
		if ( index >= first_server && index < first_server + page::most_servers )
		{
			act.join( index - first_server, password_in );
		}
		switch ( index )
		{
			case refresh:
				return act.refresh();
			case host:
				return act.host( page::chosen() );
			case ready:
				return act.ready();
			case side:
				return act.side();
			case begin:
				return act.begin();
			case leave:
				return act.leave();
		}
	}

	void set( int index, int kind, const char* label, const char* key = nullptr, float* value = nullptr )
	{
		options[index] = { kind, "multiplayer", key, label, value, 0, 0, 0, nullptr };
		normal[index]  = label;
	}

	void text( int index, const char* label, const char* key, char* buffer, size_t size, bool hidden = false )
	{
		set( index, GTM_TEXT, label, key );
		options[index].choices = ( const char* const* )buffer;
		options[index].high    = ( float )size;
		options[index].low     = hidden;
	}
} // namespace

page::settings page::chosen()
{
	return { my_name, my_server, password_out, mission_count ? &missions[( int )mission_value] : nullptr, ( int )players_value, mode_value != 0, cheats_value != 0, control_value != 0 };
}

void page::servers( const char ( *lines )[80], int count )
{
	for ( int i = 0; i < most_servers; ++i )
	{
		snprintf( server_lines[i], sizeof *server_lines, "%s", i < count ? lines[i] : "" );
	}
}

void page::test( const char* args, char* reply, size_t size )
{
	const char* wanted = strncmp( args, "press ", 6 ) ? nullptr : args + 6;
	size_t      used   = ( size_t )snprintf( reply, size, "%s\n", wanted ? "error: no such row" : message );
	for ( int i = 1; i < rows; ++i )
	{
		const char* label = options[i].label;
		if ( !label || !*label )
		{
			continue;
		}
		if ( wanted && options[i].kind == GTM_ACTION && !strncmp( label, wanted, strlen( wanted ) ) )
		{
			changed( i, nullptr );
			snprintf( reply, size, "ok" );
			return;
		}
		if ( !wanted && used < size )
		{
			used += ( size_t )snprintf( reply + used, size - used, "%s\n", label );
		}
	}
}

void page::status( const char* fmt, ... )
{
	va_list args;
	va_start( args, fmt );
	vsnprintf( message, sizeof message, fmt, args );
	va_end( args );
}

void page::lobby( const char* name, const char ( *lines )[80], int count, bool host, bool versus )
{
	snprintf( title, sizeof title, "%s", name );
	for ( int i = 0; i < most_players; ++i )
	{
		snprintf( player_lines[i], sizeof *player_lines, "%s", i < count ? lines[i] : "" );
	}
	in_lobby  = count > 0;
	is_host   = host;
	two_sides = versus;
	layout();
}

void page::start( const gtm_api* api, const actions& what )
{
	gt = api, act = what;
	find_missions( "data" );
	find_missions( "data\\common" );
	std::sort( missions, missions + mission_count, []( const mission& a, const mission& b ) { return strcmp( a.name, b.name ) < 0; } );
	for ( int i = 0; i < mission_count; ++i )
	{
		mission_names[i] = missions[i].name;
	}
	set( about, GTM_HEADING, message );
	text( player, "Player name", "name", my_name, sizeof my_name );
	set( list_title, GTM_HEADING, "Servers" );
	for ( int i = 0; i < most_servers; ++i )
	{
		set( first_server + i, GTM_ACTION, server_lines[i] );
	}
	text( join_password, "Password for the server", nullptr, password_in, sizeof password_in, true );
	set( refresh, GTM_ACTION, "Refresh the list" );
	set( host_title, GTM_HEADING, "Own server" );
	text( server_name, "Name", "server", my_server, sizeof my_server );
	set( mission_choice, GTM_CHOICE, "Battle", "battle", &mission_value );
	options[mission_choice].choices = mission_names;
	set( mode, GTM_CHOICE, "Players fight", "versus", &mode_value );
	options[mode].choices = modes;
	set( players, GTM_NUMBER, "Players", "players", &players_value );
	options[players].low = 2, options[players].high = most_players, options[players].step = 1;
	text( host_password, "Password, empty for none", nullptr, password_out, sizeof password_out, true );
	set( cheats, GTM_TOGGLE, "Allow cheats", "cheats", &cheats_value );
	set( control, GTM_TOGGLE, "Allow Direct Control", "control", &control_value );
	set( host, GTM_ACTION, "Open the server" );
	set( lobby_title, GTM_HEADING, title );
	for ( int i = 0; i < most_players; ++i )
	{
		set( first_player + i, GTM_HEADING, player_lines[i] );
	}
	set( ready, GTM_ACTION, "Ready" );
	set( side, GTM_ACTION, "Change the side" );
	set( begin, GTM_ACTION, "Start the battle" );
	set( leave, GTM_ACTION, "Leave" );
	layout();
	if ( !mission_count || gt->menu( "Multiplayer", options, rows, changed, nullptr ) )
	{
		gt->log( "multiplayer: no page in the menu, %d missions found", mission_count );
	}
	status( "Players see each other's IP address." );
}
