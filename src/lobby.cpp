#include "lobby.h"
#include "../third_party/monocypher/monocypher.h"
#include "battle.h"
#include "engine.h"
#include "hub-client.h"
#include "page.h"
#include "session.h"
#include "wire.h"
#include <cstdio>
#include <ctime>
#include <windows.h>

// clang-format off
#include <ntsecapi.h> // needs windows.h
// clang-format on

namespace
{
	enum message : uint8_t
	{
		hello = 1, // guest: the game, the name
		state,     // host: all that the lobby shows, and the own seat
		ready,     // guest
		side,      // guest
		begin,     // host
	};

	enum class step
	{
		idle,
		address, // waits for the public address
		hub,     // waits for the hub
		join,    // waits for the host
		lobby,
		begin // the start has been sent
	};

	const gtm_api*       gt;
	session              s;
	net*                 link;
	hub*                 list;
	step                 now;
	net_address          own;
	hub_server           found[page::most_servers];
	int                  found_count, wanted;
	char                 server[41], mission[33], title[80], tags[2][5];
	uint8_t              image_hash[32];
	std::vector<uint8_t> image;
	unsigned             since, updated, told;
	unsigned             came[net_max_peers]; // when a peer connected, 0 after he said who he is
	bool                 news;                // the others do not know the state yet
	int                  most_players;
	const char* const    stun_servers[] = { "stun.cloudflare.com", "stun.l.google.com" };
	const uint16_t       stun_ports[]   = { 3478, 19302 };
	int                  stun_try, waiting;

	const char* game_name()
	{
		return armor ? "armor" : GetFileAttributesA( "data\\ls" ) == INVALID_FILE_ATTRIBUTES ? "mius"
		                                                                                     : "tunisia";
	}

	void leave( const char* why )
	{
		if ( link )
		{
			net_close( link );
			link = nullptr;
		}
		if ( list && s.host && ( now == step::hub || now == step::lobby || now == step::begin ) )
		{
			hub_remove( list );
		}
		s.host = false;
		now    = step::idle;
		page::lobby( "", nullptr, 0, false, false );
		page::status( "%s", why );
	}

	void show()
	{
		char lines[session::most][80];
		int  count = 0;
		for ( const player& p : s.players )
		{
			if ( p.used )
			{
				snprintf( lines[count++], sizeof *lines, "%s   %s   %s", p.name, s.versus ? tags[p.side] : tags[0], &p == s.players ? "host" : p.ready ? "ready"
				                                                                                                                                       : "not ready" );
			}
		}
		snprintf( title, sizeof title, "%s   %s%s%s", server, mission, s.cheats ? "   cheats on" : "", s.control ? "" : "   no Direct Control" );
		page::lobby( title, lines, count, s.host, s.versus );
	}

	// Two players need the same game: the day on which its engine was built.
	void game_build( char ( &out )[33] )
	{
		if ( armor )
		{
			strcpy( out, "5.81" );
			return;
		}
		auto         base = ( const char* )gt->module( "base_shell" );
		const time_t made = ( ( const IMAGE_NT_HEADERS* )( base + ( ( const IMAGE_DOS_HEADER* )base )->e_lfanew ) )->FileHeader.TimeDateStamp + 2 * 3600; // the studio's clock
		strftime( out, sizeof out, "%Y-%m-%d", gmtime( &made ) );
	}

	void send_state()
	{
		news = false, told = GetTickCount();
		for ( int i = 1; i < session::most; ++i )
		{
			if ( !s.players[i].used )
			{
				continue;
			}
			writer w;
			w.put( ( uint8_t )state ).text( server ).text( mission ).raw( image_hash, 32 ).put( ( uint8_t )s.versus ).put( ( uint8_t )s.cheats ).put( ( uint8_t )s.control ).put( ( uint8_t )i ).raw( s.players[i].ticket, 16 ).raw( s.host_key, 32 );
			for ( const player& p : s.players )
			{
				w.put( p.used ).put( p.ready ).put( p.side ).text( p.name );
			}
			net_send( link, s.players[i].peer, true, w.data(), w.size() );
		}
		show();
	}

	bool load_mission()
	{
		image = battle::load( gt, mission );
		if ( image.empty() || !battle::sides( image, tags ) )
		{
			return false;
		}
		crypto_blake2b( image_hash, sizeof image_hash, image.data(), image.size() );
		return true;
	}

	bool open()
	{
		leave( "Connecting" );
		s = {};
		if ( !RtlGenRandom( s.secret, sizeof s.secret ) || !( link = net_open() ) )
		{
			page::status( "No network" );
			return false;
		}
		own = {}, stun_try = 0, since = GetTickCount();
		net_stun( link, stun_servers[0], stun_ports[0] );
		snprintf( s.players[0].name, sizeof s.players[0].name, "%s", page::chosen().player );
		now = step::address;
		return true;
	}

	int ends( net_address out[2] )
	{
		out[0] = own, out[1] = net_local( link );
		return out[1].ip && !( out[1] == own ) ? 2 : 1;
	}

	// The public address is known: tell the hub.
	void addressed()
	{
		net_address mine[2];
		int         count = ends( mine );
		since             = GetTickCount();
		if ( now != step::address )
		{
			return;
		}
		if ( !list )
		{
			return leave( "The server list does not answer" );
		}
		bool sent = false;
		if ( !s.host )
		{
			sent = hub_join( list, found[wanted].id, mine, count );
		}
		else
		{
			hub_server entry = {};
			snprintf( entry.name, sizeof entry.name, "%s", server );
			snprintf( entry.game, sizeof entry.game, "%s", game_name() );
			game_build( entry.build );
			snprintf( entry.mission, sizeof entry.mission, "%s", mission );
			snprintf( entry.mode, sizeof entry.mode, "%s", s.versus ? "versus" : "coop" );
			entry.players = 1, entry.max = most_players, entry.locked = *s.password;
			net_key( link, entry.key );
			sent = hub_create( list, entry, mine, count );
		}
		if ( !sent )
		{
			return leave( "The server list does not answer" );
		}
		++waiting;
		now = step::hub;
	}

	void answered( const hub_answer& a )
	{
		if ( a.task == hub_task::list )
		{
			char lines[page::most_servers][80];
			found_count = 0;
			for ( const hub_server& e : a.servers )
			{
				if ( found_count < page::most_servers )
				{
					found[found_count] = e;
					snprintf( lines[found_count++], sizeof *lines, "%.40s   %s   %s   %d/%d%s", e.name, e.mission, e.mode, e.players, e.max, e.locked ? "   password" : "" );
				}
			}
			page::servers( lines, found_count );
			if ( now == step::idle )
			{
				a.status != 200 ? page::status( "The server list does not answer (error %d)", abs( a.status ) ) : page::status( found_count ? "Choose a server" : "No servers now" );
			}
			return;
		}
		if ( a.task == hub_task::create || a.task == hub_task::join )
		{
			--waiting;
			if ( waiting > 0 || now != step::hub || ( a.task == hub_task::create ) != s.host )
			{
				return; // an older request after the player left or tried again
			}
		}
		if ( now == step::idle || a.task == hub_task::remove || ( a.status != 200 && a.task == hub_task::update ) )
		{
			return; // one lost update does no harm: the entry lives for 60 seconds
		}
		if ( a.task == hub_task::update && ( now != step::lobby || !s.host || waiting > 0 ) )
		{
			return;
		}
		if ( a.status != 200 )
		{
			gt->log( "multiplayer: the server list answers %d", a.status );
			return leave( a.status == 404 ? "This server is gone" : a.status == 429 ? "Too many tries: wait a minute"
			                                                                        : "The server list does not answer" );
		}
		switch ( a.task )
		{
			case hub_task::create:
				memcpy( s.server, a.id, sizeof s.server );
				if ( !net_host( link, s.server, s.password, most_players - 1 ) )
				{
					return leave( "No network" );
				}
				crypto_x25519_public_key( s.host_key, s.secret );
				now = step::lobby;
				page::status( "Waiting for players" );
				show();
				break;
			case hub_task::update:
				for ( const hub_guest& g : a.joins )
				{
					net_expect( link, g.endpoints, g.count );
				}
				break;
			case hub_task::join:
				memcpy( s.server, found[wanted].id, sizeof s.server );
				now = net_join( link, s.server, s.password, found[wanted].key, a.host.endpoints, a.host.count ) ? step::join : now;
				break;
			default:
				break;
		}
	}

	player* seat_of( int peer )
	{
		for ( player& p : s.players )
		{
			if ( &p != s.players && p.used && p.peer == peer )
			{
				return &p;
			}
		}
		return nullptr;
	}

	void to_host( const net_event& e )
	{
		reader  r( e.data, e.size );
		uint8_t kind = r.get<uint8_t>();
		player* p    = seat_of( e.peer );
		if ( kind == hello && !p )
		{
			char game[9], name[25];
			r.text( game ), r.text( name );
			for ( player& free : s.players )
			{
				if ( &free == s.players || free.used || !r.done() || strcmp( game, game_name() ) || now != step::lobby )
				{
					continue;
				}
				int on[2] = {};
				for ( const player& q : s.players )
				{
					on[q.side & 1] += q.used;
				}
				free = {};
				snprintf( free.name, sizeof free.name, "%s", *name ? name : "Player" );
				free.used = 1, free.peer = e.peer, free.side = s.versus && on[1] < on[0];
				RtlGenRandom( free.ticket, sizeof free.ticket );
				came[e.peer] = 0, news = true;
				return;
			}
			return net_drop( link, e.peer );
		}
		if ( !p || now != step::lobby )
		{
			return;
		}
		uint8_t value = r.get<uint8_t>();
		if ( kind == ready && r.done() )
		{
			p->ready = value != 0;
		}
		else if ( kind == side && r.done() && s.versus )
		{
			p->side = value & 1, p->ready = 0;
		}
		else
		{
			return net_drop( link, e.peer );
		}
		news = true;
	}

	void start_battle()
	{
		std::vector<uint8_t> mine = image;
		s.port                    = net_port( link );
		if ( s.players[s.me].side && !battle::other_side( mine ) )
		{
			return leave( "This battle has only one side" );
		}
		if ( s.host )
		{
			hub_remove( list );
		}
		net_close( link );
		link = nullptr;
		hub_close( list );
		list = nullptr;
		session_save( s );
		now = step::idle;
		if ( !battle::begin( gt, mine ) )
		{
			session none;
			session_load( none );
			page::status( "The battle did not start" );
		}
	}

	void to_guest( const net_event& e )
	{
		reader  r( e.data, e.size );
		uint8_t kind = r.get<uint8_t>();
		if ( kind == begin && r.done() && now == step::lobby && !image.empty() )
		{
			s.ends[0] = net_peer( link, 0 );
			return start_battle();
		}
		if ( kind != state )
		{
			return;
		}
		char    name[33];
		uint8_t hash[32];
		r.text( server ), r.text( name ), r.raw( hash, 32 );
		s.versus = r.get<uint8_t>() != 0, s.cheats = r.get<uint8_t>() != 0, s.control = r.get<uint8_t>() != 0, s.me = r.get<uint8_t>() % session::most;
		uint8_t ticket[16];
		r.raw( ticket, 16 ), r.raw( s.host_key, 32 );
		for ( player& p : s.players )
		{
			p.used = r.get<uint8_t>(), p.ready = r.get<uint8_t>(), p.side = r.get<uint8_t>() & 1;
			r.text( p.name );
		}
		memcpy( s.players[s.me].ticket, ticket, 16 );
		if ( !r.done() || !s.me )
		{
			return leave( "The host sent something wrong" );
		}
		if ( now != step::lobby )
		{
			strcpy( mission, name );
			if ( !load_mission() || memcmp( hash, image_hash, 32 ) )
			{
				return leave( "The host has another version of this battle" );
			}
			now = step::lobby;
			page::status( "Connected, %d ms", net_ping( link, 0 ) );
		}
		show();
	}

	void lost( const net_event& e )
	{
		if ( now == step::begin )
		{
			return; // he starts already
		}
		if ( s.host )
		{
			if ( player* p = seat_of( e.peer ) )
			{
				page::status( "%s left", p->name );
				*p = {};
				send_state();
			}
			return;
		}
		const char* why = e.why == net_why::refused ? "Wrong password, or the server is full" : e.why == net_why::no_answer ? "No way to the host: a router blocks the connection"
		                                                                                                                    : "The host is gone";
		leave( why );
	}

	void refresh()
	{
		const bool ok = list && hub_list( list, game_name() );
		page::status( ok ? "Asking for servers" : "The server list does not answer" );
	}

	void join( int index, const char* password )
	{
		if ( index < found_count && open() )
		{
			wanted = index;
			snprintf( s.password, sizeof s.password, "%s", password );
		}
	}

	void host( const page::settings& c )
	{
		snprintf( mission, sizeof mission, "%s", c.what->name );
		if ( !load_mission() )
		{
			return page::status( "The game cannot read this battle yet. Try again" );
		}
		if ( open() )
		{
			s.host = true, s.versus = c.versus, s.cheats = c.cheats, s.control = c.control;
			s.players[0].used = 1, s.players[0].ready = 1, s.players[0].peer = -1;
			most_players = c.players;
			snprintf( server, sizeof server, "%s", c.server );
			snprintf( s.password, sizeof s.password, "%s", c.password );
		}
	}

	void set_ready()
	{
		if ( now == step::lobby && !s.host )
		{
			writer w;
			w.put( ( uint8_t )ready ).put( ( uint8_t )!s.players[s.me].ready );
			net_send( link, 0, true, w.data(), w.size() );
		}
	}

	void set_side()
	{
		if ( now != step::lobby || !s.versus )
		{
			return;
		}
		if ( s.host )
		{
			s.players[0].side ^= 1;
			return send_state();
		}
		writer w;
		w.put( ( uint8_t )side ).put( ( uint8_t )!s.players[s.me].side );
		net_send( link, 0, true, w.data(), w.size() );
	}

	void set_begin()
	{
		if ( now != step::lobby || !s.host )
		{
			return;
		}
		int guests = 0;
		for ( const player& p : s.players )
		{
			guests += &p != s.players && p.used;
			if ( p.used && !p.ready )
			{
				return page::status( "%s is not ready", p.name );
			}
		}
		if ( !guests )
		{
			return page::status( "Nobody has joined yet" );
		}
		send_state();
		uint8_t go = begin;
		for ( const player& p : s.players )
		{
			if ( p.used && &p != s.players )
			{
				s.ends[&p - s.players] = net_peer( link, p.peer );
				net_send( link, p.peer, true, &go, 1 );
			}
		}
		page::status( "The battle starts" );
		now = step::begin, since = GetTickCount();
	}

	void quit()
	{
		leave( "Left the server" );
	}
} // namespace

void lobby::start( const gtm_api* api )
{
	gt = api;
	char url[200], file[MAX_PATH];
	snprintf( file, sizeof file, ".\\modkit\\mods\\multiplayer.ini" );
	GetPrivateProfileStringA( "multiplayer", "hub", "https://tactics.mattfor.com", url, sizeof url, file );
	list = hub_open( url );
	page::start( gt, { refresh, join, host, set_ready, set_side, set_begin, quit } );
	if ( !list )
	{
		page::status( "The address of the server list is wrong: %s", url );
	}
}

void lobby::frame()
{
	unsigned   time = GetTickCount();
	hub_answer a;
	while ( list && hub_next( list, a ) )
	{
		answered( a );
	}
	if ( !link )
	{
		return;
	}
	net_poll( link );
	net_event e;
	while ( link && net_next( link, e ) )
	{
		switch ( e.kind )
		{
			case net_kind::address:
				own = e.address;
				addressed();
				break;
			case net_kind::no_address:
				if ( ++stun_try < ( int )std::size( stun_servers ) )
				{
					net_stun( link, stun_servers[stun_try], stun_ports[stun_try] );
				}
				else if ( now == step::address )
				{
					leave( "No way to the internet" );
				}
				break;
			case net_kind::connected:
				if ( !s.host )
				{
					writer w;
					w.put( ( uint8_t )hello ).text( game_name() ).text( s.players[0].name );
					net_send( link, 0, true, w.data(), w.size() );
				}
				else
				{
					came[e.peer] = time | 1;
				}
				break;
			case net_kind::message:
				s.host ? to_host( e ) : to_guest( e );
				break;
			case net_kind::lost:
			case net_kind::failed:
				lost( e );
				break;
			default:
				break;
		}
	}
	for ( int i = 0; link && s.host && i < net_max_peers; ++i )
	{
		if ( came[i] && ( int )( time - came[i] ) > 5000 )
		{
			came[i] = 0;
			net_drop( link, i ); // he holds a place and does not say who he is
		}
	}
	if ( link && news && now == step::lobby && time - told > 200 )
	{
		send_state();
	}
	if ( link && s.host && now == step::lobby && time - updated > 3000 )
	{
		updated     = time;
		int players = 0;
		for ( const player& p : s.players )
		{
			players += p.used;
		}
		net_address mine[2];
		int         count = ends( mine );
		hub_update( list, players, mine, count );
	}
	if ( link && now == step::begin && time - since > 1500 )
	{
		start_battle(); // the others have the message by now
	}
}
