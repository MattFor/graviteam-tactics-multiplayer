// Tests of the network layer, over 127.0.0.1. Run tests/net.
#include "../src/net.cpp" // the test needs the parts inside too
#include "../src/hub-client.cpp"

#include <functional>
#include <numeric>
#include <random>
#include <sanitizer/asan_interface.h>

namespace
{
	std::mt19937 dice( 1 );
	int          failed;

	void check( const char* what, bool good )
	{
		printf( "%s %s\n", good ? "ok  " : "FAIL", what );
		fflush( stdout );
		failed += !good;
	}

	int roll( int below )
	{
		return ( int )( dice() % ( unsigned )below );
	}

	const uint32_t loopback   = 0x7f000001;
	const uint8_t  id[16]     = { 1, 2, 3 };
	const char*    password   = "correct horse";
	const int      as_it_came = 0, gone = -1;

	net_address at( const net* n )
	{
		return { loopback, own_address( n->socket ).port };
	}

	struct message
	{
		int                  peer;
		bool                 reliable;
		std::vector<uint8_t> data;
	};

	// One player with all that happened to it.
	struct side
	{
		net*                   n = net_open();
		std::vector<message>   messages;
		std::vector<net_event> connected, lost, failed, addresses;
		int                    no_address = 0;

		side()                         = default;
		side( const side& )            = delete;
		side& operator=( const side& ) = delete;
		~side()
		{
			net_close( n );
		}
		void step()
		{
			net_event e;
			net_poll( n );
			while ( net_next( n, e ) )
			{
				switch ( e.kind )
				{
					case net_kind::message:
						messages.push_back( { e.peer, e.reliable, { e.data, e.data + e.size } } );
						break;
					case net_kind::connected:
						connected.push_back( e );
						break;
					case net_kind::lost:
						lost.push_back( e );
						break;
					case net_kind::failed:
						failed.push_back( e );
						break;
					case net_kind::address:
						addresses.push_back( e );
						break;
					default:
						no_address += e.kind == net_kind::no_address;
				}
			}
		}
		void join( const side& host, net_address to, const char* word = password )
		{
			uint8_t key[32];
			net_key( host.n, key );
			net_join( n, id, word, key, &to, 1 );
		}
	};

	// Stands between one player and the host. `rule` can change a packet, and returns how many ms it waits, or `gone`.
	struct relay
	{
		using bytes = std::vector<uint8_t>;
		struct waiting
		{
			int64_t time;
			bool    up;
			bytes   data;
		};
		handle                                       front = open_socket(), back = open_socket();
		net_address                                  host, player;
		std::vector<waiting>                         line;
		std::function<int( bool up, bytes& packet )> rule = []( bool, bytes& ) { return as_it_came; };

		explicit relay( const side& to ) :
			host( at( to.n ) )
		{
			for ( handle s : { front, back } )
			{
				sockaddr_in any = to_system( { loopback, 0 } );
				if ( bind( s, ( sockaddr* )&any, sizeof any ) )
				{
					abort();
				}
				fcntl( s, F_SETFL, O_NONBLOCK );
			}
		}
		relay( const relay& )            = delete;
		relay& operator=( const relay& ) = delete;
		~relay()
		{
			shut( front );
			shut( back );
		}
		void send( bool up, const bytes& data ) const
		{
			sockaddr_in to = to_system( up ? host : player );
			sendto( up ? back : front, data.data(), data.size(), 0, ( sockaddr* )&to, sizeof to );
		}
		void step()
		{
			for ( bool up : { true, false } )
			{
				uint8_t     data[2000];
				sockaddr_in from = {};
				socklen_t   size = sizeof from;
				for ( ssize_t got; ( got = recvfrom( up ? front : back, data, sizeof data, 0, ( sockaddr* )&from, &size ) ) >= 0; )
				{
					if ( up )
					{
						player = from_system( from );
					}
					bytes packet( data, data + got );
					int   wait = rule( up, packet );
					if ( wait >= 0 )
					{
						line.push_back( { clock_ms() + wait, up, packet } );
					}
				}
			}
			int64_t now = clock_ms();
			std::erase_if( line, [&]( const waiting& w ) {
				if ( w.time <= now )
				{
					send( w.up, w.data );
				}
				return w.time <= now;
			} );
		}
	};

	bool run( int ms, std::initializer_list<side*> sides, std::initializer_list<relay*> relays, const std::function<bool()>& until )
	{
		for ( int64_t end = clock_ms() + ms; clock_ms() < end; )
		{
			for ( side* s : sides )
			{
				s->step();
			}
			for ( relay* r : relays )
			{
				r->step();
			}
			if ( until() )
			{
				return true;
			}
			std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
		}
		return false;
	}

	bool never()
	{
		return false;
	}

	std::vector<uint8_t> noise( int size )
	{
		std::vector<uint8_t> out( ( size_t )size );
		for ( uint8_t& b : out )
		{
			b = ( uint8_t )dice();
		}
		return out;
	}

	void expect( side& host, net_address player )
	{
		net_expect( host.n, &player, 1 );
	}

	// Sends `count` messages of each kind both ways, and compares what arrives.
	bool talk( side& host, side& player, relay& r, int count, int most, int ms, bool all_unreliable )
	{
		std::vector<std::vector<uint8_t>> sent[2], loose[2];
		side*                             sides[2] = { &host, &player };
		int                               next[2]  = {};
		for ( auto& list : sent )
		{
			for ( int i = 0; i < count; ++i )
			{
				list.push_back( noise( 1 + roll( most ) ) );
			}
		}
		host.messages.clear();
		player.messages.clear();
		auto reliable = []( const side& s ) {
			return ( int )std::count_if( s.messages.begin(), s.messages.end(), []( const message& m ) { return m.reliable; } );
		};
		bool done = run( ms, { &host, &player }, { &r }, [&] {
			for ( int s = 0; s < 2; ++s )
			{
				if ( next[s] < count && net_send( sides[s]->n, 0, true, sent[s][( size_t )next[s]].data(), ( int )sent[s][( size_t )next[s]].size() ) )
				{
					++next[s];
					loose[s].push_back( noise( 16 + roll( net_max_datagram - 16 ) ) );
					net_send( sides[s]->n, 0, false, loose[s].back().data(), ( int )loose[s].back().size() );
				}
			}
			return reliable( host ) == count && reliable( player ) == count;
		} );
		run( 200, { &host, &player }, { &r }, never );
		for ( int s = 0; s < 2; ++s )
		{
			size_t in_order = 0;
			for ( const message& m : sides[1 - s]->messages )
			{
				if ( m.reliable )
				{
					done = done && in_order < sent[s].size() && m.data == sent[s][in_order];
					++in_order;
				}
				else
				{
					auto found = std::find( loose[s].begin(), loose[s].end(), m.data );
					done       = done && found != loose[s].end(); // unchanged, and not twice
					if ( found != loose[s].end() )
					{
						loose[s].erase( found );
					}
				}
			}
			done = done && in_order == sent[s].size() && ( !all_unreliable || loose[s].empty() );
		}
		return done && host.lost.empty() && player.lost.empty();
	}

	void test_addresses()
	{
		net_address a;
		char        text[22];
		bool        good = net_parse( "255.255.255.255:65535", a ) && a == net_address{ 0xffffffff, 65535 };
		net_print( a, text );
		good = good && !strcmp( text, "255.255.255.255:65535" ) && net_parse( "1.2.3.4:1024", a ) && a == net_address{ 0x01020304, 1024 };
		for ( const char* wrong : { "", "1.2.3.4", "1.2.3.4:", "1.2.3.4:1023", "1.2.3.4:65536", "1.2.3.4:99999", "1.2.3.4:100000", "1.2.3:5000", "1.2.3.4.5:5000", "256.2.3.4:5000", "01.2.3.4:5000", "1.2.3.4:05000", "1.2.3.4:5000 ", " 1.2.3.4:5000", "-1.2.3.4:5000", "a.2.3.4:5000" } )
		{
			good = good && !net_parse( wrong, a );
		}
		check( "addresses", good );
	}

	void test_window()
	{
		auto p    = std::make_unique<peer>();
		bool good = is_new( *p, 0 ) && !is_new( *p, UINT64_MAX );
		for ( uint64_t counter : { 0, 3, 1023, 1024, 5000, 4999, 3977, 6023 } )
		{
			good = good && is_new( *p, counter );
			mark( *p, counter );
			good = good && !is_new( *p, counter );
		}
		// now 5000 to 6023 are in the window, and two of them are used
		for ( uint64_t counter = 0; counter < 7000; ++counter )
		{
			good = good && is_new( *p, counter ) == ( counter > 5000 && counter != 6023 );
		}
		check( "the window of 1024 packets", good );
	}

	void test_session()
	{
		side host;
		side players[4];
		bool good = net_host( host.n, id, password, 3 ) && !net_host( host.n, id, password, 3 );
		for ( side& p : players )
		{
			expect( host, at( p.n ) );
		}
		for ( int i = 0; i < 3; ++i )
		{
			players[i].join( host, at( host.n ) );
		}
		std::initializer_list<side*> all = { &host, &players[0], &players[1], &players[2], &players[3] };
		good                             = good && run( 5000, all, {}, [&] { return host.connected.size() == 3 && players[0].connected.size() == 1 && players[1].connected.size() == 1 && players[2].connected.size() == 1; } );
		check( "three players connect at the same time, with a password", good );

		players[3].join( host, at( host.n ) );
		check( "a fourth has no place: refused", run( 9000, all, {}, [&] { return !players[3].failed.empty(); } ) && players[3].failed[0].why == net_why::refused );

		std::vector<uint8_t> largest = noise( net_max_message ), datagram = noise( net_max_datagram ), one = noise( 1 );
		good = !net_send( host.n, 0, true, largest.data(), net_max_message + 1 ) && !net_send( host.n, 0, false, largest.data(), net_max_datagram + 1 ) && !net_send( host.n, 0, true, largest.data(), 0 ) && !net_send( host.n, 3, true, one.data(), 1 ) && !net_send( host.n, -1, true, one.data(), 1 ) && !net_send( host.n, 7, true, one.data(), 1 );
		check( "a wrong size or peer is not sent", good );

		good = true;
		for ( side* s : { &host, &players[0] } )
		{
			good = good && net_send( s->n, 0, true, largest.data(), net_max_message ) && net_send( s->n, 0, true, one.data(), 1 ) && net_send( s->n, 0, false, datagram.data(), net_max_datagram );
		}
		int player = -1; // the one that is peer 0 of the host
		for ( int i = 0; i < 3; ++i )
		{
			player = at( players[i].n ) == host.connected[0].address ? i : player;
		}
		good = good && run( 3000, all, {}, [&] { return host.messages.size() >= 3 && players[player].messages.size() >= 3; } );
		for ( const side* s : { &host, &players[player] } )
		{
			std::vector<std::vector<uint8_t>> got;
			for ( const message& m : s->messages )
			{
				if ( m.reliable )
				{
					got.push_back( m.data );
				}
				else
				{
					good = good && m.data == datagram;
				}
			}
			good = good && got.size() == 2 && got[0] == largest && got[1] == one;
		}
		check( "the largest message and the largest datagram, both ways", good );

		run( 200, all, {}, never ); // until nothing waits
		int sent = 0;
		while ( net_send( host.n, 0, true, largest.data(), net_max_message ) )
		{
			++sent;
		}
		host.messages.clear();
		players[player].messages.clear();
		check( "a full queue says so, and all of it arrives", sent == queue / 15 && run( 5000, all, {}, [&] { return ( int )players[player].messages.size() == sent; } ) );

		net_drop( host.n, 0 );
		good = run( 1000, all, {}, [&] { return !players[player].lost.empty() && !host.lost.empty(); } ) && players[player].lost[0].why == net_why::left && host.lost[0].peer == 0;
		check( "a dropped player hears of it", good && host.lost.size() == 1 );
		expect( host, at( players[player].n ) );
		players[player].connected.clear();
		players[player].join( host, at( host.n ) );
		good = run( 5000, all, {}, [&] { return players[player].connected.size() == 1 && host.connected.size() == 4; } );
		check( "it can come back, in the same place", good && host.connected[3].peer == 0 );

		net_close( host.n );
		host.n = net_open();
		good   = run( 1000, all, {}, [&] { return players[0].lost.size() + players[1].lost.size() + players[2].lost.size() == 4; } );
		check( "all players hear that the host has left", good );
	}

	void test_refusals()
	{
		side host, open, wrong, empty, stranger, other_key, extra;
		net_host( host.n, id, password, 7 );
		net_host( open.n, id, nullptr, 7 );
		for ( side* s : { &wrong, &empty, &other_key } )
		{
			expect( host, at( s->n ) );
		}
		expect( open, at( extra.n ) );
		wrong.join( host, at( host.n ), "Correct horse" );
		empty.join( host, at( host.n ), "" );
		other_key.join( wrong, at( host.n ) ); // a man in the middle has another key
		extra.join( open, at( open.n ), password );
		bool good = run( 9000, { &host, &open, &wrong, &empty, &other_key, &extra }, {}, [&] { return !wrong.failed.empty() && !empty.failed.empty() && !extra.failed.empty(); } );
		check( "a wrong password, none, or one too many: refused", good && wrong.failed[0].why == net_why::refused && empty.failed[0].why == net_why::refused && extra.failed[0].why == net_why::refused );
		good = run( 11000, { &host, &other_key }, {}, [&] { return !other_key.failed.empty(); } );
		check( "a host with another key than the list says: no answer", good && other_key.failed[0].why == net_why::no_answer );

		int guesses = 0;
		for ( const guest& g : host.n->guests )
		{
			guesses += g.wrong;
		}
		check( "the host counts wrong passwords and tells the game nothing", guesses > 0 && guesses <= 15 && host.connected.empty() && host.lost.empty() );

		side quiet;
		net_host( quiet.n, id, nullptr, 7 );
		stranger.join( quiet, at( quiet.n ), nullptr );
		good = run( 11000, { &quiet, &stranger }, {}, [&] { return !stranger.failed.empty(); } );
		check( "a player that the hub did not name gets no answer", good && stranger.failed[0].why == net_why::no_answer );

		side        busy, friendly;
		net_address loud = { loopback + 1, 4000 };
		net_host( busy.n, id, nullptr, 7 );
		expect( busy, loud );
		expect( busy, at( friendly.n ) );
		friendly.join( busy, at( busy.n ), nullptr );
		good = run( 5000, { &busy, &friendly }, {}, [&] {
			std::lock_guard hold( busy.n->lock );
			for ( int i = 0; i < 50; ++i )
			{
				net_event e;
				memset( busy.n->packet, 1, hello_size ); // hello
				busy.n->packet[1] = net_protocol;
				take_packet( *busy.n, loud, hello_size, e );
			}
			return !busy.connected.empty();
		} );
		check( "a player who floods the host with handshakes does not lock the others out", good );
	}

	void connect( side& host, side& player, relay& r )
	{
		net_host( host.n, id, nullptr, 7 );
		expect( host, { loopback, own_address( r.back ).port } );
		player.join( host, { loopback, own_address( r.front ).port }, nullptr );
	}

	bool connected( side& host, side& player, relay& r )
	{
		connect( host, player, r );
		return run( 10000, { &host, &player }, { &r }, [&] { return !host.connected.empty() && !player.connected.empty(); } );
	}

	void test_bad_ways()
	{
		{
			side  host, player;
			relay r( host );
			bool  good = connected( host, player, r );
			check( "through a clean relay all datagrams arrive", good && talk( host, player, r, 300, 3000, 10000, true ) );
			int changed = 0;
			r.rule      = [&]( bool, relay::bytes& p ) {
				if ( !roll( 5 ) )
				{
					p[( size_t )roll( ( int )p.size() )] ^= ( uint8_t )( 1 << roll( 8 ) );
					++changed;
				}
				return as_it_came;
			};
			good = talk( host, player, r, 300, 3000, 30000, false );
			check( "a packet with one changed bit counts as lost", good && changed > 100 );
		}
		{
			side                      host, player;
			relay                     r( host );
			std::vector<relay::bytes> tape[2];
			r.rule = [&]( bool up, relay::bytes& p ) {
				r.line.push_back( { clock_ms(), up, p } );
				r.line.push_back( { clock_ms() + 30, up, p } );
				tape[up].push_back( p );
				return as_it_came;
			};
			bool good = connected( host, player, r ) && talk( host, player, r, 600, 2000, 20000, true );
			for ( int up = 0; up < 2; ++up ) // the oldest are far out of the window
			{
				( up ? host : player ).messages.clear();
				for ( const relay::bytes& p : std::vector( tape[up] ) )
				{
					r.send( up, p );
					run( 0, {}, {}, never );
					( up ? host : player ).step();
				}
			}
			check( "a repeated packet has no effect", good && tape[0].size() > 1200 && host.messages.empty() && player.messages.empty() && host.connected.size() == 1 );

			auto recorded = tape[1];
			net_drop( host.n, 0 );
			for ( const relay::bytes& p : recorded )
			{
				r.send( true, p );
				host.step();
			}
			check( "a recorded handshake does not connect again", host.connected.size() == 1 && host.lost.size() == 1 );
		}
		{
			side  host, player;
			relay r( host );
			int   lost = 0, total = 0;
			r.rule = [&]( bool, relay::bytes& ) {
				++total;
				if ( roll( 5 ) == 0 )
				{
					++lost;
					return gone;
				}
				return roll( 60 );
			};
			bool good = connected( host, player, r ) && talk( host, player, r, 300, 4000, 60000, false );
			for ( auto [from, to] : { std::pair( &host, &player ), std::pair( &player, &host ) } )
			{
				auto largest = noise( net_max_message );
				to->messages.clear();
				good = good && net_send( from->n, 0, true, largest.data(), net_max_message ) && run( 20000, { &host, &player }, { &r }, [&] { return !to->messages.empty(); } ) && to->messages[0].data == largest;
			}
			char text[100];
			snprintf( text, sizeof text, "20 %% loss and packets out of order: %d of %d packets lost", lost, total );
			check( text, good );
		}
	}

	void test_silence()
	{
		side  host, player, loading_host, loading;
		relay r( host ), other( loading_host );
		bool  good = connected( host, player, r ) && connected( loading_host, loading, other );
		run( 500, { &host, &player, &loading_host, &loading }, { &r, &other }, never );
		r.rule        = []( bool, relay::bytes& ) { return gone; };
		int64_t start = clock_ms();
		good          = good && !run( 9000, { &host, &player, &loading_host }, { &r, &other }, [&] { return !host.lost.empty() || !player.lost.empty(); } );
		good          = good && run( 2500, { &host, &player, &loading_host }, { &r, &other }, [&] { return !host.lost.empty() && !player.lost.empty(); } );
		check( "a silent peer is gone after 10 seconds, on both sides", good && host.lost[0].why == net_why::silent && player.lost[0].why == net_why::silent );
		run( ( int )( 12500 - ( clock_ms() - start ) ), { &loading_host }, { &other }, never );
		run( 1500, { &loading_host, &loading }, { &other }, never );
		check( "a game that loads for 12 seconds stays connected", loading_host.lost.empty() && loading.lost.empty() && talk( loading_host, loading, other, 20, 3000, 5000, true ) );
	}

	void test_bad_peer()
	{
		int       caught  = 0;
		const int attacks = 8;
		for ( int attack = 0; attack < attacks; ++attack )
		{
			side  host, player;
			relay r( host );
			if ( !connected( host, player, r ) )
			{
				break;
			}
			peer&                p    = player.n->peers[0];
			std::vector<uint8_t> body = noise( 5 + piece_size );
			put<uint32_t>( body.data(), 0 );
			body[4] = 0;
			switch ( attack )
			{
				case 0: // a message without an end
				{
					for ( uint32_t i = 0; i < 15; ++i )
					{
						put( body.data(), i );
						send_sealed( *player.n, p, piece, body.data(), ( int )body.size() );
					}
					break;
				}
				case 1: // a short piece that is not the last
				{
					send_sealed( *player.n, p, piece, body.data(), 100 );
					break;
				}
				case 2: // no bytes
				{
					body[4] = 1;
					send_sealed( *player.n, p, piece, body.data(), 5 );
					break;
				}
				case 3:
				{
					send_sealed( *player.n, p, piece, body.data(), 3 );
					break;
				}
				case 4:
				{
					body[4] = 2;
					send_sealed( *player.n, p, piece, body.data(), 100 );
					break;
				}
				case 5: // unknown
				{
					send_sealed( *player.n, p, 9 );
					break;
				}
				case 6: // an answer to what nobody sent
				{
					p.in_next = 5;
					send_sealed( *player.n, p, nothing );
					break;
				}
				case 7:
				{
					send_sealed( *player.n, p, nothing, body.data(), 1 );
					break;
				}
			}
			caught += run( 500, { &host }, { &r }, [&] { return !host.lost.empty(); } ) && host.lost[0].why == net_why::bad_data && host.messages.empty();
		}
		check( "a peer that breaks the protocol is dropped", caught == attacks );
	}

	// RFC 5769, 2.2
	const uint8_t sample[] = { 0x01, 0x01, 0x00, 0x3c, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae, 0x80, 0x22, 0x00, 0x0b, 0x74, 0x65, 0x73, 0x74, 0x20, 0x76, 0x65, 0x63, 0x74, 0x6f, 0x72, 0x20, 0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xa1, 0x47, 0xe1, 0x12, 0xa6, 0x43, 0x00, 0x08, 0x00, 0x14, 0x2b, 0x91, 0xf5, 0x99, 0xfd, 0x9e, 0x90, 0xc3, 0x8c, 0x74, 0x89, 0xf9, 0x2a, 0xf9, 0xba, 0x53, 0xf0, 0x6b, 0xe7, 0xd7, 0x80, 0x28, 0x00, 0x04, 0xc0, 0x7d, 0x4c, 0x96 };

	void test_stun()
	{
		net_address mine;
		check( "the STUN answer of RFC 5769", read_stun( sample, sizeof sample, sample + 8, mine ) && mine == net_address{ 0xc0000201, 32853 } );

		side   player;
		handle server = open_socket();
		auto   any    = to_system( { loopback, 0 } );
		bool   good   = !bind( server, ( sockaddr* )&any, sizeof any );
		fcntl( server, F_SETFL, O_NONBLOCK );
		uint16_t port = own_address( server ).port;
		net_stun( player.n, "127.0.0.1", port );
		int asked = 0;
		good      = good && run( 4000, { &player }, {}, [&] {
				   uint8_t     data[100];
				   sockaddr_in from = {};
				   socklen_t   size = sizeof from;
				   if ( recvfrom( server, data, sizeof data, 0, ( sockaddr* )&from, &size ) == 20 )
				   {
					   uint8_t answer[32] = { 1, 1, 0, 12, 0x21, 0x12, 0xa4, 0x42 };
					   ++asked;
					   memcpy( answer + 8, data + 8, 12 );
					   answer[8] ^= asked == 1; // to another question
					   const uint8_t field[] = { 0, 0x20, 0, 8, 0, 1, 0x32, 0x9a, 0x21 ^ 9, 0x12 ^ 9, 0xa4 ^ 9, 0x42 ^ 9 };
					   memcpy( answer + 20, field, 12 );
					   sendto( server, answer, sizeof answer, 0, ( sockaddr* )&from, size );
				   }
				   return !player.addresses.empty();
					} );
		check( "a STUN server tells the address, and a wrong answer does not count", good && asked == 2 && player.addresses[0].address == net_address{ 0x09090909, 5000 } );
		shut( server );
		side other;
		net_stun( other.n, "127.0.0.1", port );
		check( "a STUN server that is silent", run( 4000, { &other }, {}, [&] { return other.no_address == 1; } ) );
		net_stun( other.n, "no-such-name.invalid", port );
		check( "a STUN server that does not exist", run( 20000, { &other }, {}, [&] { return other.no_address == 2; } ) );
	}

	// ---- the hub's answers ----

	const std::string hex16 = "00112233445566778899aabbccddeeff", hex32 = hex16 + hex16;
	const std::string line = "{\"id\":\"" + hex16 + "\",\"name\":\"\\\"Tiger\\\" \\\\ \xc5\xbb\xc3\xb3\xc5\x82w\",\"game\":\"mius\",\"build\":\"7.90-B\",\"mission\":\"hill_609\",\"mode\":\"versus\",\"players\":1,\"max\":8,\"locked\":true,\"key\":\"" + hex32 + "\"}";

	const struct
	{
		hub_task    task;
		std::string text;
	} answers[] = {
		{ hub_task::list, "[" + line + "," + line + "]" },
		{ hub_task::create, "{\"id\":\"" + hex16 + "\",\"token\":\"" + hex32 + "\"}" },
		{ hub_task::update, "{\"joins\":[{\"peer\":\"0011223344556677\",\"endpoints\":[\"1.2.3.4:5000\",\"192.168.0.2:5000\"]}]}" },
		{ hub_task::remove, "{}" },
		{ hub_task::join, "{\"peer\":\"0011223344556677\",\"endpoints\":[\"1.2.3.4:5000\"]}" },
	};

	bool read( hub_task task, const std::string& text, hub_answer& a )
	{
		char token[65];
		a      = {};
		a.task = task;
		std::vector<char> exact( text.begin(), text.end() ); // the sanitizer sees a read after its end
		return read_answer( exact.data(), exact.size(), a, token );
	}

	std::string with( std::string text, const char* old, const char* now )
	{
		return text.replace( text.find( old ), strlen( old ), now );
	}

	void test_answers()
	{
		hub_answer a;
		bool       good = true;
		for ( auto& [task, text] : answers )
		{
			good = good && read( task, text, a ) && read( task, " " + text + "\n", a );
			for ( size_t cut = 0; cut < text.size(); ++cut )
			{
				good = good && !read( task, text.substr( 0, cut ), a );
			}
			good = good && !read( task, text + "x", a );
		}
		check( "each answer of the hub, whole and cut off at each byte", good );
		good               = read( hub_task::list, answers[0].text, a ) && a.servers.size() == 2;
		const hub_server s = a.servers[1];
		check( "the fields of a server", good && !strcmp( s.name, "\"Tiger\" \\ \xc5\xbb\xc3\xb3\xc5\x82w" ) && !strcmp( s.game, "mius" ) && !strcmp( s.build, "7.90-B" ) && !strcmp( s.mission, "hill_609" ) && !strcmp( s.mode, "versus" ) && s.players == 1 && s.max == 8 && s.locked && s.key[17] == 0x11 && s.id[15] == 0xff );
		good = read( hub_task::update, answers[2].text, a ) && a.joins.size() == 1 && a.joins[0].count == 2 && a.joins[0].endpoints[1] == net_address{ 0xc0a80002, 5000 } && read( hub_task::update, "{\"joins\":[]}", a ) && read( hub_task::list, "[]", a );
		check( "the players that join", good );
		good = true;
		for ( auto [old, now] : std::initializer_list<std::pair<const char*, const char*>>{
					  { "hill_609", "../../hill" },
					  { "hill_609", "" },
					  { "hill_609", "123456789012345678901234567890123" },
					  { "hill_609", "Hill" },
					  { "\"mius\"", "5" },
					  { ":true", ":1" },
					  { ":true", ":truth" },
					  { ":8", ":9" },
					  { ":8", ":80" },
					  { ":1", ":0" },
					  { ":1", ":-1" },
					  { ":1", ":1.0" },
					  { ":1", ":01" },
					  { "0011", "001g" },
					  { "0011", "001" },
					  { "0011", "00111" },
					  { "Tiger", "a\nb" },
					  { "Tiger", "\\u0041" },
					  { "Tiger", "\xff" },
					  { "Tiger", "\xc0\x80" },
					  { "Tiger", "\xed\xa0\x80" },
					  { "Tiger", "\xe2\x82" },
					  { "\"max\"", "\"players\"" },
					  { "\"max\"", "\"most\"" },
					  { "\"max\":8,", "" },
					  { "\"max\":8,", "\"max\":8,\"max\":8," },
					  { "\"max\":8,", "\"max\":8,\"more\":8," },
					  { "\"max\":8,", "\"max\":8,," } } )
		{
			std::string text = "[" + line + "]";
			if ( read( hub_task::list, with( text, old, now ), a ) )
			{
				printf( "     %s for %s\n", now, old );
				good = false;
			}
		}
		std::string many = "[" + line;
		for ( int i = 1; i < 200; ++i )
		{
			many += "," + line;
		}
		good = good && read( hub_task::list, many + "]", a ) && !read( hub_task::list, many + "," + line + "]", a );
		good = good && !read( hub_task::join, with( answers[4].text, "\"1.2.3.4:5000\"", "" ), a ) && !read( hub_task::join, with( answers[4].text, "5000", "80" ), a ) && !read( hub_task::join, with( answers[4].text, "\"1.2.3.4:5000\"", "\"1.2.3.4:5000\",\"1.2.3.4:5000\",\"1.2.3.4:5000\",\"1.2.3.4:5000\",\"1.2.3.4:5000\"" ), a );
		check( "a wrong answer of the hub is refused", good );

		const net_address endpoints[] = { { 0x01020304, 5000 }, { 0xc0a80002, 5000 } };
		good                          = update_body( 3, endpoints, 2 ) == "{\"endpoints\":[\"1.2.3.4:5000\",\"192.168.0.2:5000\"],\"players\":3}";
		good                          = good && create_body( s, endpoints, 1 ) == "{\"endpoints\":[\"1.2.3.4:5000\"],\"protocol\":2,\"players\":1,\"max\":8,\"locked\":true,\"name\":\"\\\"Tiger\\\" \\\\ \xc5\xbb\xc3\xb3\xc5\x82w\",\"game\":\"mius\",\"build\":\"7.90-B\",\"mission\":\"hill_609\",\"mode\":\"versus\",\"key\":\"" + hex32 + "\"}";
		check( "the requests to the hub", good );
	}

	// ---- random bytes ----

	void mutate( std::vector<uint8_t>& data )
	{
		for ( int i = roll( 4 ); i >= 0 && !data.empty(); --i )
		{
			size_t place = ( size_t )roll( ( int )data.size() );
			switch ( roll( 4 ) )
			{
				case 0:
					data[place] = ( uint8_t )dice();
					break;
				case 1:
					data[place] ^= ( uint8_t )( 1 << roll( 8 ) );
					break;
				case 2:
					data.resize( place );
					break;
				default:
					data.insert( data.begin() + ( ptrdiff_t )place, data.begin(), data.begin() + ( ptrdiff_t )place );
			}
		}
	}

	void feed( side& s, net_address from, const std::vector<uint8_t>& data )
	{
		net_event        e;
		int              size = std::min( ( int )data.size(), packet_size );
		std::unique_lock hold( s.n->lock );
		std::copy_n( data.begin(), size, s.n->packet );
		ASAN_POISON_MEMORY_REGION( s.n->packet + size, sizeof s.n->packet - ( size_t )size );
		take_packet( *s.n, from, size, e );
		ASAN_UNPOISON_MEMORY_REGION( s.n->packet, sizeof s.n->packet );
		s.n->shakes = {};
		for ( guest& g : s.n->guests )
		{
			g.shakes = {};
		}
		hold.unlock();
		s.step();
	}

	void feed_inside( side& s, const std::vector<uint8_t>& data )
	{
		net_event        e;
		std::unique_lock hold( s.n->lock );
		peer&            p = s.n->peers[0];
		p.live             = true;
		std::copy( data.begin(), data.end(), s.n->plain );
		ASAN_POISON_MEMORY_REGION( s.n->plain + data.size(), sizeof s.n->plain - data.size() );
		take_inner( *s.n, p, ( int )data.size(), false, e );
		if ( e.kind == net_kind::message )
		{
			dice.discard( ( unsigned )std::accumulate( e.data, e.data + e.size, 0 ) & 1 ); // reads each byte
		}
		ASAN_UNPOISON_MEMORY_REGION( s.n->plain, sizeof s.n->plain );
		hold.unlock();
		s.step();
	}

	void test_random( int seconds )
	{
		side  host, player;
		relay r( host );
		bool  good = connected( host, player, r );
		side  joining;
		joining.join( host, { loopback, 9 }, nullptr );
		net_address peer_address = host.n->peers[0].address, stranger = { loopback, 7 };
		long        packets = 0, insides = 0, texts = 0;

		std::vector<std::vector<uint8_t>> packets_seen = { std::vector<uint8_t>( hello_size ), std::vector<uint8_t>( offer_size ), std::vector<uint8_t>( 100 ), std::vector<uint8_t>( 1200 ) };
		packets_seen[0][0]                             = hello;
		packets_seen[0][1]                             = net_protocol;
		packets_seen[1][0]                             = offer;
		packets_seen[2][0] = packets_seen[3][0] = sealed;
		packets_seen.push_back( packets_seen[1] );
		packets_seen.back()[0] = confirm;
		std::vector<uint8_t> stun( sample, sample + sizeof sample );

		for ( int64_t end = clock_ms() + seconds * 1000; clock_ms() < end; )
		{
			for ( int i = 0; i < 200; ++i )
			{
				auto data = roll( 2 ) ? noise( roll( 1201 ) ) : packets_seen[( size_t )roll( ( int )packets_seen.size() )];
				if ( roll( 4 ) )
				{
					mutate( data );
				}
				if ( i % 10 == 0 )
				{
					expect( host, stranger );
				}
				std::unique_lock hold( joining.n->lock );
				joining.n->now        = role::joining;
				joining.n->confirming = roll( 2 );
				joining.n->until = joining.n->next = clock_ms() + 5000;
				hold.unlock();
				feed( host, roll( 2 ) ? peer_address : stranger, data );
				feed( joining, roll( 2 ) ? joining.n->peers[0].address : stranger, data );
				++packets;

				// what a hostile player can put into a sealed packet
				auto  inside = noise( inner_size + ( roll( 2 ) ? roll( 40 ) : roll( packet_size - outer_size - tag_size - inner_size + 1 ) ) );
				peer& p      = host.n->peers[0];
				if ( roll( 8 ) )
				{
					put( inside.data(), p.out_first + ( uint32_t )roll( 4 ) );
				}
				inside[12] = ( uint8_t )roll( 5 );
				if ( inside[12] == piece && inside.size() >= inner_size + 5 && roll( 8 ) )
				{
					put( inside.data() + inner_size, p.in_next + ( uint32_t )roll( 70 ) - 3 );
					inside[inner_size + 4] = ( uint8_t )roll( 2 );
					if ( !inside[inner_size + 4] )
					{
						inside.resize( inner_size + 5 + piece_size );
					}
				}
				uint8_t some[3000];
				net_send( host.n, 0, roll( 2 ), some, 1 + roll( 1000 ) );
				feed_inside( host, inside );
				if ( !p.live )
				{
					std::lock_guard hold( host.n->lock );
					uint8_t         key[32] = {};
					start( p, peer_address, key, key );
				}
				++insides;

				auto        text = stun;
				net_address mine;
				mutate( text );
				std::vector<uint8_t> exact( text.begin(), text.end() );
				read_stun( exact.data(), ( int )exact.size(), sample + 8, mine );

				auto&      known = answers[( size_t )roll( ( int )std::size( answers ) )];
				hub_answer a;
				auto       bytes = roll( 4 ) ? std::vector<uint8_t>( known.text.begin(), known.text.end() ) : noise( roll( 300 ) );
				mutate( bytes );
				read( known.task, { bytes.begin(), bytes.end() }, a );
				std::string address           = "1.2.3.4:5000";
				address[( size_t )roll( 12 )] = ( char )dice();
				net_parse( address.c_str(), mine );
				++texts;
			}
		}
		char text[120];
		snprintf( text, sizeof text, "%d seconds of random bytes: %ld packets, %ld insides, %ld texts", seconds, packets, insides, texts );
		check( text, good );
	}
} // namespace

int main( int, char** arguments )
{
	test_addresses();
	test_answers();
	test_stun();
	test_window();
	test_session();
	test_refusals();
	test_bad_ways();
	test_bad_peer();
	test_silence();
	test_random( atoi( arguments[1] ) );
	return failed > 0;
}
