// The hub's list of servers over HTTPS. The rules are in docs/design.md.
#include "hub-client.h"

#ifdef _WIN32
	#include <windows.h>
	#include <winhttp.h>
#endif

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace
{
	const size_t most_bytes = 65536, most_servers = 200, most_joins = 16;

	// ---- JSON: exactly the hub's answers, each key once and no others ----

	struct reader
	{
		const char *at, *end;
	};

	bool take( reader& r, char c )
	{
		while ( r.at < r.end && ( *r.at == ' ' || *r.at == '\n' || *r.at == '\r' || *r.at == '\t' ) )
		{
			++r.at;
		}
		if ( r.at == r.end || *r.at != c )
		{
			return false;
		}
		++r.at;
		return true;
	}

	bool is_utf8( const char* text )
	{
		const uint8_t* at = ( const uint8_t* )text;
		while ( *at )
		{
			int      more  = *at < 0x80 ? 0 : *at >> 5 == 6 ? 1
			                        : *at >> 4 == 14        ? 2
			                        : *at >> 3 == 30        ? 3
			                                                : -1;
			uint32_t value = more > 0 ? *at & 0x3f >> more : *at;
			if ( more < 0 )
			{
				return false;
			}
			++at;
			for ( int i = 0; i < more; ++i, ++at )
			{
				if ( *at >> 6 != 2 )
				{
					return false;
				}
				value = value << 6 | ( *at & 0x3f );
			}
			const uint32_t least[] = { 0, 0x80, 0x800, 0x10000 };
			if ( value < least[more] || value > 0x10ffff || value >> 11 == 0x1b )
			{
				return false;
			}
		}
		return true;
	}

	bool read_text( reader& r, char* out, size_t size )
	{
		if ( !take( r, '"' ) )
		{
			return false;
		}
		for ( size_t used = 0; r.at < r.end && used < size; )
		{
			char c = *r.at++;
			if ( c == '"' )
			{
				out[used] = 0;
				return is_utf8( out );
			}
			if ( c == '\\' )
			{
				if ( r.at == r.end || ( *r.at != '"' && *r.at != '\\' ) ) // the hub sends no others
				{
					return false;
				}
				c = *r.at++;
			}
			if ( ( uint8_t )c < 0x20 || c == 0x7f )
			{
				return false;
			}
			out[used++] = c;
		}
		return false;
	}

	bool read_word( reader& r, char* out, size_t size, bool capitals )
	{
		if ( !read_text( r, out, size ) || !*out )
		{
			return false;
		}
		for ( const char* c = out; *c; ++c )
		{
			bool small = ( *c >= 'a' && *c <= 'z' ) || ( *c >= '0' && *c <= '9' ) || *c == '_';
			if ( !small && !( capitals && ( ( *c >= 'A' && *c <= 'Z' ) || *c == '.' || *c == '-' ) ) )
			{
				return false;
			}
		}
		return true;
	}

	bool read_hex( reader& r, uint8_t* out, size_t size )
	{
		char text[65];
		if ( !read_text( r, text, size * 2 + 1 ) || strlen( text ) != size * 2 )
		{
			return false;
		}
		for ( size_t i = 0; i < size * 2; ++i )
		{
			const char* digits = "0123456789abcdef";
			const char* found  = strchr( digits, text[i] );
			if ( !found )
			{
				return false;
			}
			out[i / 2] = ( uint8_t )( out[i / 2] << 4 | ( found - digits ) );
		}
		return true;
	}

	bool read_number( reader& r, int& out, int low, int high ) // of one digit
	{
		for ( out = low; out <= high; ++out )
		{
			if ( take( r, ( char )( '0' + out ) ) )
			{
				return r.at == r.end || *r.at < '0' || *r.at > '9';
			}
		}
		return false;
	}

	bool read_flag( reader& r, bool& out )
	{
		out              = take( r, 't' );
		const char* rest = out ? "rue" : "alse";
		size_t      size = strlen( rest );
		if ( ( !out && !take( r, 'f' ) ) || ( size_t )( r.end - r.at ) < size || memcmp( r.at, rest, size ) )
		{
			return false;
		}
		r.at += size;
		return true;
	}

	template <typename F>
	bool read_list( reader& r, size_t most, F item )
	{
		if ( !take( r, '[' ) )
		{
			return false;
		}
		if ( take( r, ']' ) )
		{
			return true;
		}
		for ( size_t i = 0; i < most; ++i )
		{
			if ( !item() )
			{
				return false;
			}
			if ( !take( r, ',' ) )
			{
				return take( r, ']' );
			}
		}
		return false;
	}

	// `value` reads the value of the key with this number.
	template <size_t N, typename F>
	bool read_object( reader& r, const char* const ( &keys )[N], F value )
	{
		bool seen[N] = {};
		if ( !take( r, '{' ) )
		{
			return false;
		}
		for ( size_t i = 0; i < N; ++i )
		{
			char   key[16];
			size_t k = 0;
			if ( ( i && !take( r, ',' ) ) || !read_text( r, key, sizeof key ) )
			{
				return false;
			}
			while ( k < N && strcmp( key, keys[k] ) )
			{
				++k;
			}
			if ( k == N || seen[k] || !take( r, ':' ) || !value( k ) )
			{
				return false;
			}
			seen[k] = true;
		}
		return take( r, '}' );
	}

	bool read_server( reader& r, hub_server& s )
	{
		return read_object( r, { "id", "name", "game", "build", "mission", "mode", "players", "max", "locked", "key" }, [&]( size_t k ) {
			switch ( k )
			{
				case 0:
					return read_hex( r, s.id, sizeof s.id );
				case 1:
					return read_text( r, s.name, sizeof s.name ) && *s.name;
				case 2:
					return read_word( r, s.game, sizeof s.game, false );
				case 3:
					return read_word( r, s.build, sizeof s.build, true );
				case 4:
					return read_word( r, s.mission, sizeof s.mission, false );
				case 5:
					return read_word( r, s.mode, sizeof s.mode, false );
				case 6:
					return read_number( r, s.players, 1, 8 );
				case 7:
					return read_number( r, s.max, 2, 8 );
				case 8:
					return read_flag( r, s.locked );
				default:
					return read_hex( r, s.key, sizeof s.key );
			}
		} );
	}

	bool read_guest( reader& r, hub_guest& g )
	{
		return read_object( r, { "peer", "endpoints" }, [&]( size_t k ) {
			uint8_t peer[8];
			if ( k == 0 )
			{
				return read_hex( r, peer, sizeof peer );
			}
			g.count = 0;
			return read_list( r, net_max_endpoints, [&] {
					   char text[22];
					   return read_text( r, text, sizeof text ) && net_parse( text, g.endpoints[g.count++] );
				   } ) &&
			       g.count;
		} );
	}

	bool read_answer( const char* text, size_t size, hub_answer& a, char token[65] )
	{
		reader r    = { text, text + size };
		bool   good = false;
		switch ( a.task )
		{
			case hub_task::list:
			{
				good = read_list( r, most_servers, [&] {
					a.servers.emplace_back();
					return read_server( r, a.servers.back() );
				} );
				break;
			}
			case hub_task::create:
			{
				good = read_object( r, { "id", "token" }, [&]( size_t k ) {
					return k ? read_word( r, token, 65, false ) : read_hex( r, a.id, sizeof a.id );
				} );
				break;
			}
			case hub_task::update:
			{
				good = read_object( r, { "joins" }, [&]( size_t ) {
					return read_list( r, most_joins, [&] {
						a.joins.emplace_back();
						return read_guest( r, a.joins.back() );
					} );
				} );
				break;
			}
			case hub_task::remove:
			{
				good = take( r, '{' ) && take( r, '}' );
				break;
			}
			case hub_task::join:
			{
				good = read_guest( r, a.host );
				break;
			}
		}
		take( r, '\n' ); // skips spaces
		return good && r.at == r.end;
	}

	// ---- the requests ----

	void add_text( std::string& out, const char* text )
	{
		out += '"';
		for ( ; *text; ++text )
		{
			if ( *text == '"' || *text == '\\' )
			{
				out += '\\';
			}
			out += *text;
		}
		out += '"';
	}

	std::string hex( const uint8_t* bytes, size_t size )
	{
		std::string out;
		for ( size_t i = 0; i < size * 2; ++i )
		{
			out += "0123456789abcdef"[bytes[i / 2] >> ( i % 2 ? 0 : 4 ) & 15];
		}
		return out;
	}

	std::string endpoints_body( const net_address* endpoints, int count )
	{
		std::string out = "{\"endpoints\":[";
		for ( int i = 0; i < count; ++i )
		{
			char text[22];
			net_print( endpoints[i], text );
			out += i ? "," : "";
			add_text( out, text );
		}
		return out + "]";
	}

	std::string create_body( const hub_server& s, const net_address* endpoints, int count )
	{
		std::string out = endpoints_body( endpoints, count ) + ",\"protocol\":" + std::to_string( net_protocol );
		out += ",\"players\":" + std::to_string( s.players ) + ",\"max\":" + std::to_string( s.max ) + ",\"locked\":" + ( s.locked ? "true" : "false" );
		const char* const parts[][2] = { { "name", s.name }, { "game", s.game }, { "build", s.build }, { "mission", s.mission }, { "mode", s.mode } };
		for ( auto& part : parts )
		{
			out += ",";
			add_text( out, part[0] );
			out += ":";
			add_text( out, part[1] );
		}
		return out + ",\"key\":\"" + hex( s.key, sizeof s.key ) + "\"}";
	}

	std::string update_body( int players, const net_address* endpoints, int count )
	{
		return endpoints_body( endpoints, count ) + ",\"players\":" + std::to_string( players ) + "}";
	}
} // namespace

#ifdef _WIN32

namespace
{
	struct request
	{
		hub_task    task;
		std::string path, body;
	};

	std::wstring wide( const std::string& ascii )
	{
		return { ascii.begin(), ascii.end() };
	}
} // namespace

struct hub
{
	std::mutex              lock;
	std::condition_variable wake;
	std::deque<request>     requests;
	std::deque<hub_answer>  answers;
	bool                    stop = false;
	std::shared_ptr<hub>    self; // until hub_close

	// the worker's own
	std::wstring host, base;
	uint16_t     port;
	bool         plain;      // only for a hub on this PC
	std::string  own, token; // the id and the token of the own entry
};

namespace
{
	int exchange( HINTERNET connection, bool plain, const wchar_t* method, const std::wstring& path, const std::string& body, const std::string& token, std::string& answer )
	{
		HINTERNET r = WinHttpOpenRequest( connection, method, path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, plain ? 0 : WINHTTP_FLAG_SECURE );
		if ( !r )
		{
			return 0;
		}
		DWORD        off    = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_KEEP_ALIVE; // Wine fails on a kept connection that the server has closed
		DWORD        status = 0, size = sizeof status, got = 0;
		ULONGLONG    began   = GetTickCount64();
		std::wstring headers = L"Content-Type: application/json\r\n";
		if ( !token.empty() )
		{
			headers += L"Authorization: Bearer " + wide( token ) + L"\r\n";
		}
		bool good = WinHttpSetOption( r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off ) && WinHttpSendRequest( r, headers.c_str(), ( DWORD )-1, ( void* )body.data(), ( DWORD )body.size(), ( DWORD )body.size(), 0 ) && WinHttpReceiveResponse( r, nullptr ) && WinHttpQueryHeaders( r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr );
		char part[4096];
		// a read waits until `part` is full, so it asks for no more than there is
		while ( good && ( good = WinHttpQueryDataAvailable( r, &got ) && WinHttpReadData( r, part, std::min<DWORD>( got, sizeof part ), &got ) ) && got )
		{
			answer.append( part, got );
			good = answer.size() <= most_bytes && GetTickCount64() - began < 10000;
		}
		int error = ( int )GetLastError();
		WinHttpCloseHandle( r );
		return good ? ( int )status : -error;
	}

	void carry_out( hub& h, HINTERNET connection, const request& q, hub_answer& a )
	{
		const wchar_t* const methods[] = { L"GET", L"POST", L"PUT", L"DELETE", L"POST" };
		bool                 owner     = q.task == hub_task::update || q.task == hub_task::remove;
		std::string          text;
		char                 token[65];
		a.task   = q.task;
		a.status = 0;
		if ( !connection || ( owner && h.token.empty() ) )
		{
			return;
		}
		a.status = exchange( connection, h.plain, methods[( int )q.task], h.base + wide( owner ? "/v1/servers/" + h.own : q.path ), q.body, owner ? h.token : "", text );
		if ( a.status == 200 && !read_answer( text.data(), text.size(), a, token ) )
		{
			a.status = 0;
		}
		if ( a.status == 200 && q.task == hub_task::create )
		{
			h.own   = hex( a.id, sizeof a.id );
			h.token = token;
		}
		if ( q.task == hub_task::remove )
		{
			h.token.clear();
		}
	}

	void work( std::shared_ptr<hub> h )
	{
		HINTERNET session = WinHttpOpen( L"graviteam-tactics-multiplayer", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
		DWORD     modern = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3, older = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
		HINTERNET connection = nullptr;
		if ( session && WinHttpSetTimeouts( session, 5000, 5000, 5000, 5000 ) && ( WinHttpSetOption( session, WINHTTP_OPTION_SECURE_PROTOCOLS, &modern, sizeof modern ) || WinHttpSetOption( session, WINHTTP_OPTION_SECURE_PROTOCOLS, &older, sizeof older ) ) )
		{
			connection = WinHttpConnect( session, h->host.c_str(), h->port, 0 );
		}
		std::unique_lock hold( h->lock );
		for ( ;; )
		{
			h->wake.wait( hold, [h] { return h->stop || !h->requests.empty(); } );
			if ( h->stop )
			{
				break;
			}
			request q = std::move( h->requests.front() );
			h->requests.pop_front();
			hold.unlock();
			hub_answer a = {};
			carry_out( *h, connection, q, a );
			hold.lock();
			h->answers.push_back( std::move( a ) );
		}
		hold.unlock();
		if ( !h->token.empty() )
		{
			hub_answer a = {};
			carry_out( *h, connection, { hub_task::remove, "", "" }, a );
		}
		WinHttpCloseHandle( connection );
		WinHttpCloseHandle( session );
	}

	bool add( hub* h, hub_task task, std::string path = "", std::string body = "" )
	{
		{
			std::lock_guard hold( h->lock );
			if ( h->requests.size() + h->answers.size() >= 8 )
			{
				return false;
			}
			h->requests.push_back( { task, std::move( path ), std::move( body ) } );
		}
		h->wake.notify_one();
		return true;
	}
} // namespace

hub* hub_open( const char* url )
{
	std::wstring   text    = wide( url );
	URL_COMPONENTS parts   = {};
	parts.dwStructSize     = sizeof parts;
	parts.dwHostNameLength = parts.dwUrlPathLength = ( DWORD )-1;
	if ( !WinHttpCrackUrl( text.c_str(), 0, 0, &parts ) || !parts.dwHostNameLength )
	{
		return nullptr;
	}
	auto h = std::make_shared<hub>();
	h->host.assign( parts.lpszHostName, parts.dwHostNameLength );
	h->plain = parts.nScheme != INTERNET_SCHEME_HTTPS;
	if ( h->plain && h->host != L"localhost" )
	{
		return nullptr;
	}
	h->base.assign( parts.lpszUrlPath, parts.dwUrlPathLength );
	while ( h->base.ends_with( L'/' ) )
	{
		h->base.pop_back();
	}
	h->port = parts.nPort;
	h->self = h;
	std::thread( work, h ).detach();
	return h.get();
}

void hub_close( hub* h )
{
	if ( !h )
	{
		return;
	}
	auto            self = std::move( h->self ); // the worker can end before this call does
	std::lock_guard hold( h->lock );
	h->stop = true;
	h->wake.notify_one();
}

bool hub_list( hub* h, const char* game )
{
	return add( h, hub_task::list, std::string( "/v1/servers?game=" ) + game + "&protocol=" + std::to_string( net_protocol ) );
}

bool hub_create( hub* h, const hub_server& server, const net_address* endpoints, int count )
{
	return add( h, hub_task::create, "/v1/servers", create_body( server, endpoints, count ) );
}

bool hub_update( hub* h, int players, const net_address* endpoints, int count )
{
	return add( h, hub_task::update, "", update_body( players, endpoints, count ) );
}

bool hub_remove( hub* h )
{
	return add( h, hub_task::remove );
}

bool hub_join( hub* h, const uint8_t id[16], const net_address* endpoints, int count )
{
	return add( h, hub_task::join, "/v1/servers/" + hex( id, 16 ) + "/join", endpoints_body( endpoints, count ) + "}" );
}

bool hub_next( hub* h, hub_answer& answer )
{
	std::lock_guard hold( h->lock );
	if ( h->answers.empty() )
	{
		return false;
	}
	answer = std::move( h->answers.front() );
	h->answers.pop_front();
	return true;
}

#endif
