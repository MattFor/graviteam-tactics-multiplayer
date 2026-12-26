// The hub's list of servers over HTTPS. A worker thread asks, so no call here waits. The rules are in docs/design.md.
#pragma once

#include "net.h"

#include <vector>

struct hub_server
{
	uint8_t id[16];    // for net_host and net_join
	char    name[161]; // UTF-8, 1 to 40 characters
	char    game[8], build[33], mission[33], mode[8];
	int     players, max;
	bool    locked;
	uint8_t key[32]; // from net_key
};

struct hub_guest
{
	net_address endpoints[net_max_endpoints];
	int         count;
};

enum class hub_task
{
	list,
	create,
	update,
	remove,
	join,
};

struct hub_answer
{
	hub_task                task;
	int                     status;  // 200 is good. Below 0: an error of WinHTTP, such as -12175 for a wrong certificate. 0: a wrong answer. Others are of HTTP
	std::vector<hub_server> servers; // list
	uint8_t                 id[16];  // create
	std::vector<hub_guest>  joins;   // update: give each one to net_expect
	hub_guest               host;    // join: for net_join
};

struct hub;

hub* hub_open( const char* url ); // "https://hub.example", or "http://localhost:PORT" for a hub on this PC. Null: another kind of address
void hub_close( hub* h );         // ends the own entry too, in the background

// Each gives one hub_answer later. False: eight requests wait already.
bool hub_list( hub* h, const char* game );
bool hub_create( hub* h, const hub_server& server, const net_address* endpoints, int count ); // `id` is not read
bool hub_update( hub* h, int players, const net_address* endpoints, int count );              // each 3 seconds in the lobby
bool hub_remove( hub* h );
bool hub_join( hub* h, const uint8_t id[16], const net_address* endpoints, int count );

bool hub_next( hub* h, hub_answer& answer ); // once a frame, until it returns false
