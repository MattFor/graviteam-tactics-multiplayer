// Encrypted UDP between players. The protocol is in docs/design.md.
#include "net.h"
#include "../third_party/monocypher/monocypher.h"

#ifdef _WIN32
	#include <winsock2.h>
	#include <ws2tcpip.h>
	#include <mswsock.h>
	#include <windows.h>
	#include <bcrypt.h>
#else
	#include <arpa/inet.h>
	#include <cerrno>
	#include <fcntl.h>
	#include <netdb.h>
	#include <sys/random.h>
	#include <sys/socket.h>
	#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>

static_assert( std::endian::native == std::endian::little );

namespace
{
#ifdef _WIN32
	using handle           = SOCKET;
	const handle no_socket = INVALID_SOCKET;
	const auto   shut      = closesocket;
	using address_size     = int;
#else
	using handle           = int;
	const handle no_socket = -1;
	const auto   shut      = close;
	using address_size     = socklen_t;
#endif

	// the first byte of a packet
	enum : uint8_t
	{
		punch,
		hello,
		offer,
		confirm,
		sealed,
	};

	// what a sealed packet has inside
	enum : uint8_t
	{
		nothing,
		piece,
		datagram,
		goodbye,
	};

	const int packet_size  = 1200;
	const int hello_size   = 200; // more than the answer, so that nobody can use the host to flood a third PC
	const int offer_size   = 1 + 32 + 16;
	const int confirm_size = 1 + 32 + 16;
	const int outer_size   = 1 + 8; // kind, counter
	const int tag_size     = 16;
	const int inner_size   = 4 + 8 + 1; // the next piece that is missing, a bit for each of the 64 after it, kind
	const int piece_size   = packet_size - outer_size - tag_size - inner_size - 5;
	static_assert( net_max_datagram == packet_size - outer_size - tag_size - inner_size );

	const uint8_t offer_name = offer, confirm_name = confirm, sealed_name = sealed; // for the hashes

	const int window   = 64;  // pieces on their way
	const int queue    = 256; // pieces that wait
	const int replays  = 1024;
	const int expected = 32;

	const int64_t resend_time = 200, handshake_time = 10000, silent_time = 10000, renew_time = 60000, stun_time = 500, refresh_time = 20000;

	struct outgoing
	{
		int64_t sent;
		int     tries, size;
		bool    last, done;
		uint8_t bytes[piece_size];
	};

	struct incoming
	{
		int     size;
		bool    here, last;
		uint8_t bytes[piece_size];
	};

	struct peer
	{
		bool        live;
		net_address address;
		uint8_t     theirs[32]; // the client's key for this connection
		uint8_t     send_key[32], receive_key[32];
		uint64_t    counter; // of the next packet
		uint64_t    top;     // one more than the highest counter that came
		uint64_t    seen[replays / 64];
		int64_t     heard, spoke;
		bool        owes; // an acknowledgement
		int64_t     trip;

		uint32_t out_first, out_sent, out_end; // oldest without an acknowledgement, first never sent, next free
		uint32_t in_next;
		int      message_size;
		outgoing out[queue];
		incoming in[window];
		uint8_t  message[net_max_message];
	};

	int64_t clock_ms();

	// A handshake costs up to 0.3 ms. A flood of them must not stop the game, and one player must not lock the others out.
	struct limit
	{
		int64_t since;
		int     count;

		bool pass( int most )
		{
			int64_t now = clock_ms();
			if ( now - since >= 1000 )
			{
				since = now, count = 0;
			}
			return count++ < most;
		}
	};

	// A player that the hub named to the host.
	struct guest
	{
		net_address endpoints[net_max_endpoints];
		int         count;
		int64_t     next, until;
		bool        came;  // he is connected: his place is taken
		int         wrong; // passwords, and their tags: the same one again is only a repeat
		uint8_t     tried[5][16];
		limit       shakes;
	};

	struct shake_keys
	{
		uint8_t up[32], down[32]; // to the host, to the player
		uint8_t tag[16];
	};

	struct lookup
	{
		std::string       name;
		uint16_t          port;
		net_address       found;
		std::atomic<bool> done;
	};

	enum class role
	{
		idle,
		host,
		joining,
		player,
	};
} // namespace

struct net
{
	handle                  socket;
	std::mutex              lock;
	std::condition_variable wake;
	std::thread             keeper;
	bool                    stop;

	role      now;
	int       max_peers;
	uint8_t   secret[32], key[32]; // of the host, for one net_open
	uint8_t   password[32];
	peer      peers[net_max_peers];
	net_event events[16];
	int       event_count;
	int64_t   polled;
	int       budget; // packets that this frame can still read
	limit     shakes;
	uint8_t   packet[packet_size + 1], plain[packet_size];

	// host
	guest   guests[expected];
	int     guest_next;
	uint8_t seed[32]; // makes the host's keys for a connection without a memory of the client
	int64_t seed_time;
	uint8_t used[8][32];
	int     used_count;

	// player
	net_address endpoints[net_max_endpoints];
	int         endpoint_count;
	uint8_t     host_key[32], own_secret[32], own_key[32];
	shake_keys  keys;
	net_address host;
	bool        answered, confirming;
	int         tries, rounds;
	int64_t     next, until;

	std::shared_ptr<lookup> stun_lookup;
	net_address             stun_server, mine;
	uint8_t                 stun_id[12];
	int                     stun_tries;
	int64_t                 stun_next;
};

namespace
{
	int64_t clock_ms()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count();
	}

	void random_bytes( uint8_t* out, size_t size )
	{
#ifdef _WIN32
		bool good = BCryptGenRandom( nullptr, out, ( ULONG )size, BCRYPT_USE_SYSTEM_PREFERRED_RNG ) == 0;
#else
		bool good = getentropy( out, size ) == 0;
#endif
		if ( !good )
		{
			abort(); // a key that can be guessed is worse
		}
	}

	template <typename T>
	T get( const uint8_t* from )
	{
		T value;
		memcpy( &value, from, sizeof value );
		return value;
	}

	template <typename T>
	void put( uint8_t* to, T value )
	{
		memcpy( to, &value, sizeof value );
	}

	sockaddr_in to_system( net_address address )
	{
		sockaddr_in out     = {};
		out.sin_family      = AF_INET;
		out.sin_addr.s_addr = htonl( address.ip );
		out.sin_port        = htons( address.port );
		return out;
	}

	net_address from_system( const sockaddr_in& address )
	{
		return { ntohl( address.sin_addr.s_addr ), ntohs( address.sin_port ) };
	}

	// A packet that the system does not take is a lost packet.
	void send_raw( net& n, net_address to, const uint8_t* data, int size )
	{
		sockaddr_in address = to_system( to );
		sendto( n.socket, ( const char* )data, ( size_t )size, 0, ( sockaddr* )&address, sizeof address );
	}

	// -1: nothing is there. 0: something to skip.
	int receive_raw( net& n, net_address& from )
	{
		sockaddr_in  address = {};
		address_size size    = sizeof address;
		int          got     = ( int )recvfrom( n.socket, ( char* )n.packet, sizeof n.packet, 0, ( sockaddr* )&address, &size );
		if ( got < 0 )
		{
#ifdef _WIN32
			return WSAGetLastError() == WSAEWOULDBLOCK ? -1 : 0;
#else
			return errno == EAGAIN ? -1 : 0;
#endif
		}
		from = from_system( address );
		return got > packet_size || size != sizeof address || address.sin_family != AF_INET ? 0 : got;
	}

	void tell( net& n, const net_event& e )
	{
		if ( n.event_count < ( int )std::size( n.events ) )
		{
			n.events[n.event_count++] = e;
		}
	}

	// ---- the sealed packets ----

	bool is_new( const peer& p, uint64_t counter )
	{
		if ( counter >= p.top )
		{
			return counter < 1ull << 62;
		}
		return p.top - counter <= replays && !( p.seen[counter % replays / 64] >> counter % 64 & 1 );
	}

	void mark( peer& p, uint64_t counter )
	{
		if ( counter >= p.top )
		{
			if ( counter - p.top >= replays )
			{
				memset( p.seen, 0, sizeof p.seen );
				p.top = counter;
			}
			for ( ; p.top <= counter; ++p.top )
			{
				p.seen[p.top % replays / 64] &= ~( 1ull << p.top % 64 );
			}
		}
		p.seen[counter % replays / 64] |= 1ull << counter % 64;
	}

	void send_sealed( net& n, peer& p, uint8_t kind, const uint8_t* body = nullptr, int size = 0 )
	{
		uint8_t  plain[packet_size], packet[packet_size], nonce[24] = {};
		uint64_t later = 0;
		for ( uint32_t i = 0; i + 1 < window; ++i )
		{
			later |= ( uint64_t )p.in[( p.in_next + 1 + i ) % window].here << i;
		}
		put( plain, p.in_next );
		put( plain + 4, later );
		plain[12] = kind;
		if ( size )
		{
			memcpy( plain + inner_size, body, ( size_t )size );
		}
		size += inner_size;
		packet[0] = sealed;
		put( packet + 1, p.counter );
		put( nonce, p.counter );
		++p.counter;
		crypto_aead_lock( packet + outer_size, packet + outer_size + size, p.send_key, nonce, packet, outer_size, plain, ( size_t )size );
		send_raw( n, p.address, packet, outer_size + size + tag_size );
		p.spoke = clock_ms();
		p.owes  = false;
	}

	// Returns the size of what is inside n.plain, or -1.
	int open_sealed( net& n, peer& p, int size )
	{
		int inner = size - outer_size - tag_size;
		if ( inner < inner_size )
		{
			return -1;
		}
		uint64_t counter   = get<uint64_t>( n.packet + 1 );
		uint8_t  nonce[24] = {};
		put( nonce, counter );
		if ( !is_new( p, counter ) || crypto_aead_unlock( n.plain, n.packet + outer_size + inner, p.receive_key, nonce, n.packet, outer_size, n.packet + outer_size, ( size_t )inner ) )
		{
			return -1;
		}
		mark( p, counter );
		p.heard = clock_ms();
		return inner;
	}

	void forget( peer& p )
	{
		crypto_wipe( p.send_key, sizeof p.send_key );
		crypto_wipe( p.receive_key, sizeof p.receive_key );
		p.live = false;
	}

	void start( peer& p, net_address address, const uint8_t send_key[32], const uint8_t receive_key[32] )
	{
		memset( ( void* )&p, 0, sizeof p ); // p = {} would put 400 KB on the stack
		p.address = address;
		p.heard = p.spoke = clock_ms();
		p.trip            = 200;
		memcpy( p.send_key, send_key, 32 );
		memcpy( p.receive_key, receive_key, 32 );
	}

	void lose( net& n, peer& p, net_why why )
	{
		if ( why != net_why::silent )
		{
			send_sealed( n, p, goodbye );
		}
		forget( p );
		if ( n.now == role::player )
		{
			n.now = role::idle;
		}
		net_event e;
		e.kind = net_kind::lost;
		e.why  = why;
		e.peer = ( int )( &p - n.peers );
		tell( n, e );
	}

	// ---- the reliable channel ----

	void flush( net& n, peer& p )
	{
		int64_t now   = clock_ms();
		int     burst = 16;
		for ( uint32_t i = p.out_first; i < p.out_end && i < p.out_first + window && burst; ++i )
		{
			outgoing& o = p.out[i % queue];
			if ( o.done )
			{
				continue;
			}
			if ( i < p.out_sent )
			{
				int64_t wait = std::clamp<int64_t>( p.trip * 3 / 2 + 50, 80, 1000 ) << std::min( o.tries - 1, 3 );
				if ( now - o.sent < std::min<int64_t>( wait, 1000 ) )
				{
					continue;
				}
			}
			uint8_t body[5 + piece_size];
			put( body, i );
			body[4] = o.last;
			memcpy( body + 5, o.bytes, ( size_t )o.size );
			send_sealed( n, p, piece, body, 5 + o.size );
			o.sent = now;
			++o.tries;
			p.out_sent = std::max( p.out_sent, i + 1 );
			--burst;
		}
	}

	void delivered( peer& p, uint32_t number )
	{
		if ( number < p.out_first || number >= p.out_sent || p.out[number % queue].done )
		{
			return;
		}
		outgoing& o = p.out[number % queue];
		o.done      = true;
		if ( o.tries == 1 ) // of a repeated one nobody knows which copy arrived
		{
			p.trip = ( p.trip * 7 + clock_ms() - o.sent ) / 8;
		}
	}

	bool acknowledge( peer& p, uint32_t next, uint64_t later )
	{
		if ( next > p.out_sent )
		{
			return false;
		}
		for ( uint32_t i = p.out_first; i < next; ++i )
		{
			delivered( p, i );
		}
		for ( uint32_t i = 0; i + 1 < window; ++i )
		{
			if ( later >> i & 1 )
			{
				delivered( p, next + 1 + i );
			}
		}
		while ( p.out_first < p.out_sent && p.out[p.out_first % queue].done )
		{
			++p.out_first;
		}
		return true;
	}

	bool take_piece( peer& p, const uint8_t* body, int size )
	{
		if ( size <= 5 || size > 5 + piece_size || body[4] > 1 || ( !body[4] && size != 5 + piece_size ) )
		{
			return false;
		}
		uint32_t number = get<uint32_t>( body );
		if ( number >= p.in_next && number - p.in_next >= window )
		{
			return true;
		}
		p.owes      = true;
		incoming& i = p.in[number % window];
		if ( number >= p.in_next && !i.here )
		{
			i.here = true;
			i.last = body[4];
			i.size = size - 5;
			memcpy( i.bytes, body + 5, ( size_t )i.size );
		}
		return true;
	}

	// Puts the pieces that are next together. True: `e` has a whole message.
	bool take_message( net& n, peer& p, net_event& e )
	{
		while ( p.live && p.in[p.in_next % window].here )
		{
			incoming& i = p.in[p.in_next % window];
			if ( p.message_size + i.size > net_max_message )
			{
				lose( n, p, net_why::bad_data );
				return false;
			}
			memcpy( p.message + p.message_size, i.bytes, ( size_t )i.size );
			p.message_size += i.size;
			i.here = false;
			++p.in_next;
			if ( i.last )
			{
				e.kind         = net_kind::message;
				e.reliable     = true;
				e.peer         = ( int )( &p - n.peers );
				e.address      = p.address;
				e.data         = p.message;
				e.size         = p.message_size;
				p.message_size = 0;
				return true;
			}
		}
		return false;
	}

	void take_inner( net& n, peer& p, int size, bool first, net_event& e )
	{
		const uint8_t* body = n.plain + inner_size;
		bool           good = acknowledge( p, get<uint32_t>( n.plain ), get<uint64_t>( n.plain + 4 ) );
		size -= inner_size;
		switch ( n.plain[12] )
		{
			case nothing:
			{
				good = good && size == 0;
				break;
			}
			case piece:
			{
				good = good && take_piece( p, body, size );
				break;
			}
			case datagram:
			{
				good = good && size > 0;
				if ( good && !first ) // the game must hear of the connection before
				{
					e.kind    = net_kind::message;
					e.peer    = ( int )( &p - n.peers );
					e.address = p.address;
					e.data    = body;
					e.size    = size;
				}
				break;
			}
			case goodbye:
			{
				lose( n, p, net_why::left );
				return;
			}
			default:
			{
				good = false;
			}
		}
		if ( !good )
		{
			lose( n, p, net_why::bad_data );
		}
	}

	// ---- the handshake ----

	bool password_key( uint8_t out[32], const char* password, const uint8_t id[16] )
	{
		memset( out, 0, 32 );
		if ( !password || !*password )
		{
			return true;
		}
		crypto_argon2_config config = { CRYPTO_ARGON2_ID, 65536, 3, 1 }; // 64 MB
		crypto_argon2_inputs inputs = { ( const uint8_t* )password, id, ( uint32_t )strlen( password ), 16 };
		void*                memory = malloc( ( size_t )config.nb_blocks * 1024 );
		if ( !memory )
		{
			return false;
		}
		crypto_argon2( out, 32, memory, config, inputs, crypto_argon2_no_extras );
		free( memory );
		return true;
	}

	// What only the two sides can know. The password comes in after the host has shown that it is the right one:
	// a tag that depends on the password would let a stranger try passwords on his own PC.
	void agree( uint8_t out[64], const uint8_t with_long[32], const uint8_t with_short[32], const uint8_t client[32], const uint8_t host[32], const uint8_t host_long[32] )
	{
		const uint8_t      start[] = { 'g', 't', 'm', 'p', net_protocol };
		crypto_blake2b_ctx hash;
		crypto_blake2b_init( &hash, 64 );
		crypto_blake2b_update( &hash, start, sizeof start );
		for ( const uint8_t* part : { with_long, with_short, client, host, host_long } )
		{
			crypto_blake2b_update( &hash, part, 32 );
		}
		crypto_blake2b_final( &hash, out );
	}

	void offer_tag( uint8_t tag[16], const uint8_t agreed[64] )
	{
		crypto_blake2b_keyed( tag, 16, agreed, 64, &offer_name, 1 );
	}

	void final_keys( shake_keys& keys, const uint8_t agreed[64], const uint8_t password[32] )
	{
		uint8_t secret[64], both[64];
		crypto_blake2b_keyed( secret, 64, agreed, 64, password, 32 );
		crypto_blake2b_keyed( keys.tag, 16, secret, 64, &confirm_name, 1 );
		crypto_blake2b_keyed( both, 64, secret, 64, &sealed_name, 1 );
		memcpy( keys.up, both, 32 );
		memcpy( keys.down, both + 32, 32 );
		crypto_wipe( secret, sizeof secret );
		crypto_wipe( both, sizeof both );
	}

	void renew( net& n )
	{
		random_bytes( n.seed, sizeof n.seed );
		n.seed_time  = clock_ms();
		n.used_count = 0;
	}

	guest* find_guest( net& n, net_address from )
	{
		int64_t now = clock_ms();
		for ( guest& g : n.guests )
		{
			for ( int i = 0; i < g.count && now < g.until && !g.came && g.wrong < ( int )std::size( g.tried ); ++i )
			{
				if ( g.endpoints[i].ip == from.ip ) // a router can give it another port for the host
				{
					return &g;
				}
			}
		}
		return nullptr;
	}

	void host_agree( net& n, net_address from, const uint8_t client[32], uint8_t own_public[32], uint8_t agreed[64] )
	{
		uint8_t text[6 + 32], own[32], with_long[32], with_short[32];
		put( text, from.ip );
		put( text + 4, from.port );
		memcpy( text + 6, client, 32 );
		crypto_blake2b_keyed( own, 32, n.seed, 32, text, sizeof text );
		crypto_x25519_public_key( own_public, own );
		crypto_x25519( with_long, n.secret, client );
		crypto_x25519( with_short, own, client );
		agree( agreed, with_long, with_short, client, own_public, n.key );
		crypto_wipe( own, sizeof own );
		crypto_wipe( with_long, sizeof with_long );
		crypto_wipe( with_short, sizeof with_short );
	}

	void on_hello( net& n, net_address from, int size )
	{
		guest* g = size == hello_size && n.packet[1] == net_protocol ? find_guest( n, from ) : nullptr;
		if ( !g || !g->shakes.pass( 20 ) || !n.shakes.pass( 200 ) )
		{
			return;
		}
		uint8_t answer[offer_size] = { offer }, agreed[64];
		host_agree( n, from, n.packet + 2, answer + 1, agreed );
		offer_tag( answer + 33, agreed );
		crypto_wipe( agreed, sizeof agreed );
		send_raw( n, from, answer, sizeof answer );
	}

	void on_confirm( net& n, net_address from, int size )
	{
		if ( size != confirm_size )
		{
			return;
		}
		const uint8_t *client = n.packet + 1, *tag = n.packet + 33;
		peer*          place = nullptr;
		for ( peer& p : n.peers )
		{
			if ( p.live && p.address == from )
			{
				place = &p;
			}
		}
		if ( place && !memcmp( place->theirs, client, 32 ) )
		{
			if ( clock_ms() - place->spoke > 100 ) // our first packet was lost
			{
				send_sealed( n, *place, nothing );
			}
			return;
		}
		for ( int i = 0; i < n.max_peers && !place; ++i )
		{
			place = n.peers[i].live ? nullptr : &n.peers[i];
		}
		guest* g = find_guest( n, from );
		if ( !g || !place )
		{
			return;
		}
		for ( int i = 0; i < g->wrong; ++i )
		{
			if ( !memcmp( g->tried[i], tag, 16 ) )
			{
				return;
			}
		}
		// A recorded packet must not start the same connection twice: it would have the same keys and counters.
		for ( int i = 0; i < n.used_count; ++i )
		{
			if ( !memcmp( n.used[i], client, 32 ) )
			{
				return;
			}
		}
		if ( !g->shakes.pass( 20 ) || !n.shakes.pass( 200 ) )
		{
			return;
		}
		uint8_t    own_public[32], agreed[64];
		shake_keys keys;
		host_agree( n, from, client, own_public, agreed );
		final_keys( keys, agreed, n.password );
		if ( crypto_verify16( keys.tag, tag ) )
		{
			memcpy( g->tried[g->wrong++], tag, 16 );
		}
		else
		{
			if ( place->live )
			{
				lose( n, *place, net_why::left );
			}
			start( *place, from, keys.down, keys.up );
			memcpy( place->theirs, client, 32 );
			memcpy( n.used[n.used_count++], client, 32 );
			place->live = g->came = true;
			if ( n.used_count == ( int )std::size( n.used ) )
			{
				renew( n );
			}
			send_sealed( n, *place, nothing );
			net_event e;
			e.kind    = net_kind::connected;
			e.peer    = ( int )( place - n.peers );
			e.address = from;
			tell( n, e );
		}
		crypto_wipe( agreed, sizeof agreed );
		crypto_wipe( &keys, sizeof keys );
	}

	void new_round( net& n )
	{
		random_bytes( n.own_secret, sizeof n.own_secret );
		crypto_x25519_public_key( n.own_key, n.own_secret );
		n.confirming = false;
		n.tries      = 0;
		n.next       = 0;
	}

	void send_confirm( net& n )
	{
		uint8_t packet[confirm_size] = { confirm };
		memcpy( packet + 1, n.own_key, 32 );
		memcpy( packet + 33, n.keys.tag, 16 );
		send_raw( n, n.host, packet, sizeof packet );
		n.next = clock_ms() + resend_time;
		++n.tries;
	}

	void on_offer( net& n, net_address from, int size )
	{
		bool known = std::any_of( n.endpoints, n.endpoints + n.endpoint_count, [&]( const net_address& a ) { return a.ip == from.ip; } );
		if ( n.confirming || size != offer_size || !known || !n.shakes.pass( 50 ) )
		{
			return;
		}
		const uint8_t* host = n.packet + 1;
		uint8_t        with_long[32], with_short[32], agreed[64], tag[16];
		crypto_x25519( with_long, n.own_secret, n.host_key );
		crypto_x25519( with_short, n.own_secret, host );
		agree( agreed, with_long, with_short, n.own_key, host, n.host_key );
		offer_tag( tag, agreed );
		if ( !crypto_verify16( tag, n.packet + 33 ) )
		{
			final_keys( n.keys, agreed, n.password );
			start( n.peers[0], from, n.keys.up, n.keys.down );
			n.host       = from;
			n.confirming = n.answered = true;
			send_confirm( n );
		}
		crypto_wipe( with_long, sizeof with_long );
		crypto_wipe( with_short, sizeof with_short );
		crypto_wipe( agreed, sizeof agreed );
	}

	void end_join( net& n )
	{
		crypto_wipe( n.own_secret, sizeof n.own_secret );
		crypto_wipe( &n.keys, sizeof n.keys );
	}

	void fail( net& n, net_why why )
	{
		end_join( n );
		forget( n.peers[0] );
		n.now = role::idle;
		net_event e;
		e.kind = net_kind::failed;
		e.why  = why;
		tell( n, e );
	}

	void poll_join( net& n, int64_t now )
	{
		if ( now >= n.until || n.rounds == 3 )
		{
			fail( n, n.answered ? net_why::refused : net_why::no_answer );
			return;
		}
		if ( now < n.next )
		{
			return;
		}
		if ( n.confirming && n.tries < 5 )
		{
			send_confirm( n );
			return;
		}
		if ( n.confirming )
		{
			++n.rounds;
			new_round( n );
		}
		uint8_t packet[hello_size] = { hello, net_protocol };
		memcpy( packet + 2, n.own_key, 32 );
		for ( int i = 0; i < n.endpoint_count; ++i )
		{
			send_raw( n, n.endpoints[i], packet, sizeof packet );
		}
		n.next = now + resend_time;
	}

	// ---- STUN, RFC 8489 ----

	const uint32_t stun_cookie = 0x2112a442;

	uint32_t get_big( const uint8_t* from, int size )
	{
		uint32_t value = 0;
		for ( int i = 0; i < size; ++i )
		{
			value = value << 8 | from[i];
		}
		return value;
	}

	bool read_stun( const uint8_t* packet, int size, const uint8_t id[12], net_address& mine )
	{
		if ( size < 20 || get_big( packet, 2 ) != 0x0101 || ( int )get_big( packet + 2, 2 ) != size - 20 || get_big( packet + 4, 4 ) != stun_cookie || memcmp( packet + 8, id, 12 ) )
		{
			return false;
		}
		for ( int at = 20; size - at >= 4; )
		{
			int kind = ( int )get_big( packet + at, 2 ), length = ( int )get_big( packet + at + 2, 2 );
			at += 4;
			if ( length > size - at )
			{
				return false;
			}
			if ( kind == 0x0020 && length == 8 && packet[at + 1] == 1 )
			{
				mine = { get_big( packet + at + 4, 4 ) ^ stun_cookie, ( uint16_t )( get_big( packet + at + 2, 2 ) ^ stun_cookie >> 16 ) };
				return true;
			}
			at += ( length + 3 ) & ~3;
		}
		return false;
	}

	void on_stun( net& n, int size )
	{
		net_address mine;
		if ( !n.stun_tries || !read_stun( n.packet, size, n.stun_id, mine ) )
		{
			return;
		}
		n.stun_tries = 0;
		n.stun_next  = clock_ms() + refresh_time;
		if ( mine != n.mine )
		{
			n.mine = mine;
			net_event e;
			e.kind    = net_kind::address;
			e.address = mine;
			tell( n, e );
		}
	}

	void no_stun( net& n )
	{
		n.stun_server = {};
		net_event e;
		e.kind = net_kind::no_address;
		tell( n, e );
	}

	void poll_stun( net& n, int64_t now )
	{
		if ( n.stun_lookup && n.stun_lookup->done )
		{
			n.stun_server = n.stun_lookup->found;
			n.stun_lookup.reset();
			n.stun_tries = 0;
			n.stun_next  = 0;
			if ( !n.stun_server.ip )
			{
				no_stun( n );
			}
		}
		if ( !n.stun_server.ip || now < n.stun_next || n.now == role::player )
		{
			return;
		}
		if ( n.stun_tries == 5 )
		{
			if ( !n.mine.ip )
			{
				no_stun( n );
				return;
			}
			n.stun_tries = 0; // the address of before is the best guess
			n.stun_next  = now + refresh_time;
			return;
		}
		if ( !n.stun_tries )
		{
			random_bytes( n.stun_id, sizeof n.stun_id );
		}
		uint8_t packet[20] = { 0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42 };
		memcpy( packet + 8, n.stun_id, 12 );
		send_raw( n, n.stun_server, packet, sizeof packet );
		++n.stun_tries;
		n.stun_next = now + stun_time;
	}

	// ----

	void take_packet( net& n, net_address from, int size, net_event& e )
	{
		if ( size < 1 )
		{
			return;
		}
		if ( n.stun_server.ip && from == n.stun_server )
		{
			on_stun( n, size );
			return;
		}
		switch ( n.packet[0] )
		{
			case hello:
			{
				if ( n.now == role::host )
				{
					on_hello( n, from, size );
				}
				break;
			}
			case offer:
			{
				if ( n.now == role::joining )
				{
					on_offer( n, from, size );
				}
				break;
			}
			case confirm:
			{
				if ( n.now == role::host )
				{
					on_confirm( n, from, size );
				}
				break;
			}
			case sealed:
			{
				bool first = n.now == role::joining && n.confirming;
				for ( peer& p : n.peers )
				{
					if ( ( p.live || ( first && &p == n.peers ) ) && p.address == from )
					{
						int inner = open_sealed( n, p, size );
						if ( inner < 0 )
						{
							return;
						}
						if ( first )
						{
							p.live = true;
							n.now  = role::player;
							end_join( n );
							net_event made;
							made.kind    = net_kind::connected;
							made.address = from;
							tell( n, made );
						}
						take_inner( n, p, inner, first, e );
						return;
					}
				}
				break;
			}
		}
	}

	void keep_alive( net* n )
	{
		std::unique_lock hold( n->lock );
		while ( !n->wake.wait_for( hold, std::chrono::seconds( 1 ), [n] { return n->stop; } ) )
		{
			for ( peer& p : n->peers )
			{
				if ( p.live && clock_ms() - p.spoke >= 900 )
				{
					send_sealed( *n, p, nothing );
				}
			}
		}
	}

	handle open_socket()
	{
#ifdef _WIN32
		static WSADATA data;
		static int     started = WSAStartup( MAKEWORD( 2, 2 ), &data ); // stays: the game has sockets too
		if ( started )
		{
			return no_socket;
		}
#endif
		return socket( AF_INET, SOCK_DGRAM, IPPROTO_UDP );
	}

	net_address own_address( handle s )
	{
		sockaddr_in  address = {};
		address_size size    = sizeof address;
		getsockname( s, ( sockaddr* )&address, &size );
		return from_system( address );
	}
} // namespace

net* net_open( uint16_t port, const uint8_t* secret )
{
	handle s = open_socket();
	if ( s == no_socket )
	{
		return nullptr;
	}
	sockaddr_in address = to_system( { 0, port } );
	int         buffer  = 1 << 19;
	setsockopt( s, SOL_SOCKET, SO_RCVBUF, ( const char* )&buffer, sizeof buffer );
	setsockopt( s, SOL_SOCKET, SO_SNDBUF, ( const char* )&buffer, sizeof buffer );
#ifdef _WIN32
	// or each packet to a closed port makes the next read fail
	BOOL   off = FALSE;
	DWORD  got;
	u_long on   = 1;
	bool   good = !ioctlsocket( s, FIONBIO, &on ) && !WSAIoctl( s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &got, nullptr, nullptr );
#else
	bool good = !fcntl( s, F_SETFL, O_NONBLOCK );
#endif
	net* n = good && !bind( s, ( sockaddr* )&address, sizeof address ) ? new ( std::nothrow ) net() : nullptr;
	if ( !n )
	{
		shut( s );
		return nullptr;
	}
	n->socket = s;
	n->polled = clock_ms();
	secret ? ( void )memcpy( n->secret, secret, sizeof n->secret ) : ( void )random_bytes( n->secret, sizeof n->secret );
	crypto_x25519_public_key( n->key, n->secret );
	n->keeper = std::thread( keep_alive, n );
	return n;
}

void net_close( net* n )
{
	if ( !n )
	{
		return;
	}
	{
		std::lock_guard hold( n->lock );
		n->stop = true;
		for ( peer& p : n->peers )
		{
			for ( int i = 0; p.live && i < 3; ++i ) // nobody repeats it if it is lost
			{
				send_sealed( *n, p, goodbye );
			}
			forget( p );
		}
	}
	n->wake.notify_all();
	n->keeper.join();
	shut( n->socket );
	end_join( *n );
	crypto_wipe( n->secret, sizeof n->secret );
	crypto_wipe( n->password, sizeof n->password );
	crypto_wipe( n->seed, sizeof n->seed );
	delete n;
}

void net_key( const net* n, uint8_t key[32] )
{
	memcpy( key, n->key, 32 );
}

uint16_t net_port( const net* n )
{
	return own_address( n->socket ).port;
}

net_address net_local( const net* n )
{
	net_address found;
	handle      s = open_socket();
	if ( s == no_socket )
	{
		return found;
	}
	sockaddr_in outside = to_system( { 0xc0000201, 9 } ); // sends nothing: the system only picks the way out
	if ( !connect( s, ( sockaddr* )&outside, sizeof outside ) )
	{
		uint32_t ip = own_address( s ).ip;
		if ( ip >> 24 == 10 || ip >> 20 == 0xac1 || ip >> 16 == 0xc0a8 ) // the hub refuses all others
		{
			found = { ip, own_address( n->socket ).port };
		}
	}
	shut( s );
	return found;
}

void net_stun( net* n, const char* server, uint16_t port )
{
	auto look  = std::make_shared<lookup>();
	look->name = server;
	look->port = port;
	std::thread( [look] {
		addrinfo hints = {}, *list = nullptr;
		hints.ai_family = AF_INET;
		if ( !getaddrinfo( look->name.c_str(), nullptr, &hints, &list ) && list )
		{
			look->found      = from_system( *( const sockaddr_in* )list->ai_addr );
			look->found.port = look->port;
			freeaddrinfo( list );
		}
		look->done = true;
	} ).detach(); // it can take many seconds, and net_close must not wait for it
	std::lock_guard hold( n->lock );
	n->stun_server = {};
	n->stun_lookup = look;
}

bool net_host( net* n, const uint8_t id[16], const char* password, int max_peers )
{
	uint8_t key[32];
	if ( n->now != role::idle || max_peers < 1 || max_peers > net_max_peers || !password_key( key, password, id ) )
	{
		return false;
	}
	std::lock_guard hold( n->lock );
	memcpy( n->password, key, 32 );
	n->max_peers = max_peers;
	n->now       = role::host;
	renew( *n );
	return true;
}

void net_expect( net* n, const net_address* endpoints, int count )
{
	if ( count < 1 || count > net_max_endpoints )
	{
		return;
	}
	std::lock_guard hold( n->lock );
	for ( guest& g : n->guests )
	{
		if ( g.count == count && std::equal( endpoints, endpoints + count, g.endpoints ) )
		{
			g.until = clock_ms() + handshake_time;
			g.came  = false;
			return;
		}
	}
	guest& g = n->guests[n->guest_next++ % expected];
	g        = {};
	g.count  = count;
	g.until  = clock_ms() + handshake_time;
	std::copy_n( endpoints, count, g.endpoints );
}

bool net_join( net* n, const uint8_t id[16], const char* password, const uint8_t key[32], const net_address* endpoints, int count )
{
	uint8_t secret[32];
	if ( n->now != role::idle || count < 1 || count > net_max_endpoints || !password_key( secret, password, id ) )
	{
		return false;
	}
	std::lock_guard hold( n->lock );
	memcpy( n->password, secret, 32 );
	memcpy( n->host_key, key, 32 );
	std::copy_n( endpoints, count, n->endpoints );
	n->endpoint_count = count;
	n->answered       = false;
	n->rounds         = 0;
	n->until          = clock_ms() + handshake_time;
	n->now            = role::joining;
	new_round( *n );
	return true;
}

void net_poll( net* n )
{
	std::lock_guard hold( n->lock );
	int64_t         now = clock_ms(), away = now - n->polled;
	n->polled = now;
	n->budget = 512;
	poll_stun( *n, now );
	if ( n->now == role::joining )
	{
		poll_join( *n, now );
	}
	if ( n->now == role::host )
	{
		if ( now - n->seed_time >= renew_time )
		{
			renew( *n );
		}
		const uint8_t knock = punch;
		for ( guest& g : n->guests )
		{
			if ( now < g.until && now >= g.next )
			{
				g.next = now + resend_time;
				for ( int i = 0; i < g.count; ++i )
				{
					send_raw( *n, g.endpoints[i], &knock, 1 );
				}
			}
		}
	}
	for ( peer& p : n->peers )
	{
		if ( !p.live )
		{
			continue;
		}
		if ( away > 1000 ) // the game was loading: what the others sent is not read yet
		{
			p.heard += away;
		}
		if ( now - p.heard >= silent_time )
		{
			lose( *n, p, net_why::silent );
			continue;
		}
		flush( *n, p );
	}
}

bool net_next( net* n, net_event& e )
{
	std::lock_guard hold( n->lock );
	e = {};
	for ( ;; )
	{
		if ( n->event_count )
		{
			e = n->events[0];
			std::copy( n->events + 1, n->events + n->event_count, n->events );
			--n->event_count;
			return true;
		}
		for ( peer& p : n->peers )
		{
			if ( take_message( *n, p, e ) )
			{
				return true;
			}
		}
		if ( n->event_count )
		{
			continue;
		}
		net_address from;
		int         size = n->budget > 0 ? receive_raw( *n, from ) : -1;
		if ( size < 0 )
		{
			break;
		}
		--n->budget;
		take_packet( *n, from, size, e );
		if ( e.kind != net_kind::none )
		{
			return true;
		}
	}
	for ( peer& p : n->peers )
	{
		if ( p.live && p.owes )
		{
			send_sealed( *n, p, nothing );
		}
	}
	return false;
}

bool net_send( net* n, int to, bool reliable, const void* data, int size )
{
	std::lock_guard hold( n->lock );
	if ( to < 0 || to >= net_max_peers || !n->peers[to].live || size < 1 || size > ( reliable ? net_max_message : net_max_datagram ) )
	{
		return false;
	}
	peer&          p     = n->peers[to];
	const uint8_t* bytes = ( const uint8_t* )data;
	if ( !reliable )
	{
		send_sealed( *n, p, datagram, bytes, size );
		return true;
	}
	if ( p.out_end - p.out_first + ( uint32_t )( ( size + piece_size - 1 ) / piece_size ) > queue )
	{
		return false;
	}
	for ( ; size > 0; bytes += piece_size, size -= piece_size )
	{
		outgoing& o = p.out[p.out_end++ % queue];
		o.sent      = 0;
		o.tries     = 0;
		o.done      = false;
		o.size      = std::min( size, piece_size );
		o.last      = size <= piece_size;
		memcpy( o.bytes, bytes, ( size_t )o.size );
	}
	flush( *n, p );
	return true;
}

void net_drop( net* n, int peer )
{
	std::lock_guard hold( n->lock );
	if ( peer >= 0 && peer < net_max_peers && n->peers[peer].live )
	{
		lose( *n, n->peers[peer], net_why::left );
	}
}

net_address net_peer( const net* n, int peer )
{
	std::lock_guard hold( const_cast<net*>( n )->lock );
	return peer >= 0 && peer < net_max_peers && n->peers[peer].live ? n->peers[peer].address : net_address{};
}

int net_ping( net* n, int peer )
{
	std::lock_guard hold( n->lock );
	return peer >= 0 && peer < net_max_peers && n->peers[peer].live ? ( int )n->peers[peer].trip : 0;
}

bool net_parse( const char* text, net_address& address )
{
	uint32_t ip = 0, port = 0;
	for ( int part = 0; part < 5; ++part )
	{
		uint32_t    value = 0;
		const char* start = text;
		for ( ; *text >= '0' && *text <= '9' && text - start < 5; ++text )
		{
			value = value * 10 + ( uint32_t )( *text - '0' );
		}
		if ( text == start || ( *start == '0' && text - start > 1 ) || value > ( part < 4 ? 255u : 65535u ) || *text != "...:"[part] )
		{
			return false;
		}
		text += part < 4;
		( part < 4 ? ip : port ) = part < 4 ? ip << 8 | value : value;
	}
	address = { ip, ( uint16_t )port };
	return port >= 1024;
}

void net_print( net_address address, char text[22] )
{
	snprintf( text, 22, "%u.%u.%u.%u:%u", address.ip >> 24, address.ip >> 16 & 255, address.ip >> 8 & 255, address.ip & 255, address.port );
}
