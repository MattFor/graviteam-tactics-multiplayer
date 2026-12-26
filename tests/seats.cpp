// Prints the session of the host or of the first guest for two games on one PC, as the lobby gives it to the battle.
// Usage: seats host|guest coop|versus PASSWORD
#include "../src/session.h"
#include "../third_party/monocypher/monocypher.h"
#include <cstdio>
#include <cstring>

int main( int count, char** words )
{
	if ( count != 4 )
	{
		return 2;
	}
	static session s;
	s.host   = !strcmp( words[1], "host" );
	s.versus = !strcmp( words[2], "versus" );
	s.port   = s.host ? 47001 : 47002;
	s.me     = s.host ? 0 : 1;
	memset( s.secret, 7, sizeof s.secret );
	memset( s.server, 5, sizeof s.server );
	crypto_x25519_public_key( s.host_key, s.secret );
	snprintf( s.password, sizeof s.password, "%s", words[3] );
	for ( int i = 0; i < 2; ++i )
	{
		player& p = s.players[i];
		p.used = p.ready = 1, p.peer = -1, p.side = i && s.versus;
		snprintf( p.name, sizeof p.name, i ? "Guest" : "Host" );
		memset( p.ticket, 3 + i, sizeof p.ticket );
	}
	s.ends[0]   = { 0x7f000001, ( uint16_t )( s.host ? 47002 : 47001 ) };
	s.end_count = 1;
	for ( size_t i = 0; i < sizeof s; ++i )
	{
		printf( "%02x", ( ( const uint8_t* )&s )[i] );
	}
}
