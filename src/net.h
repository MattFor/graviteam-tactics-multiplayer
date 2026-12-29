// The network between players: one host and up to seven others over encrypted UDP. The protocol is in docs/design.md.
// All calls come from one thread, but not from DllMain. A password costs about 0.2 s in net_host and net_join, all else
// returns at once. A small thread keeps the connections alive while the game loads and does not call.
#pragma once

#include <cstdint>

const int net_protocol      = 3;
const int net_max_peers     = 7;
const int net_max_message   = 16384; // reliable
const int net_max_datagram  = 1162;  // unreliable
const int net_max_endpoints = 4;

// IPv4 in the byte order of the PC; ip 0 is none
struct net_address
{
	uint32_t ip                                     = 0;
	uint16_t port                                   = 0;
	bool     operator==( const net_address& ) const = default;
};

enum class net_kind
{
	none,
	address,    // the public address of this PC is known or has changed: `address`
	no_address, // the STUN server gave no answer: try another
	connected,  // host: `peer` is new. Player: the host accepted
	message,    // `data` and `size` from `peer`
	lost,       // `peer` is gone: `why`. Its number is free for the next one
	failed,     // player: no connection: `why`
};

enum class net_why
{
	none,
	left,      // it closed the connection, or net_drop did
	silent,    // nothing for 10 seconds
	bad_data,  // it broke the protocol
	no_answer, // the host did not answer: wrong address, or a router in the way
	refused,   // the host answered and then did not accept: wrong password, or no free place
};

struct net_event
{
	net_kind       kind     = net_kind::none;
	net_why        why      = net_why::none;
	int            peer     = 0; // for a player the host is 0
	bool           reliable = false;
	net_address    address;
	const uint8_t* data = nullptr; // until the next call of net_next
	int            size = 0;
};

struct net;

// port 0: a free one. secret: the 32 bytes of the host's key, null for a new one. Never use one secret twice. Null: no socket
net* net_open( uint16_t port = 0, const uint8_t* secret = nullptr );
void net_close( net* n ); // says goodbye to all peers

void        net_key( const net* n, uint8_t key[32] ); // the public key for the list, new for each net_open
uint16_t    net_port( const net* n );                 // on this PC
net_address net_local( const net* n );                // the address in the home network, ip 0 if it has none
void        net_stun( net* n, const char* server, uint16_t port );

// `id` is the server id from the hub, 16 bytes. No password: null or "".
bool net_host( net* n, const uint8_t id[16], const char* password, int max_peers );
// Host: one player may come from here in the next 10 seconds. No others get an answer. The same addresses again: 10 more.
void net_expect( net* n, const net_address* endpoints, int count );
bool net_join( net* n, const uint8_t id[16], const char* password, const uint8_t key[32], const net_address* endpoints, int count );

// Once a frame: net_poll, then net_next until it returns false.
void net_poll( net* n );
bool net_next( net* n, net_event& e );

// Reliable messages arrive once and in order. Unreliable ones can be lost or late: put a frame number in them.
// False: no such peer, a wrong size, or too much is waiting for this peer.
bool        net_send( net* n, int peer, bool reliable, const void* data, int size );
void        net_drop( net* n, int peer );
net_address net_peer( const net* n, int peer ); // where this peer is, ip 0 if he is gone
int         net_ping( net* n, int peer );       // the way there and back in ms

bool net_parse( const char* text, net_address& address ); // "1.2.3.4:5000", ports from 1024
void net_print( net_address address, char text[22] );
