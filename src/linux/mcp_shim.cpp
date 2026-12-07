// The `RepGame --mcp` stdio shim (docs/mcp.md) — see mcp_shim.hpp. The
// protocol core is a pure step function over stdin lines, game replies
// and disconnects; run() is only fds and poll(). That keeps tools/call
// concurrent: while one waits on the game (next_request parks up to 55 s)
// the shim still answers ping and honours notifications/cancelled, and
// replies are matched by id however they come back.

#include "common/mcp/mcp_shim.hpp"

#if defined( REPGAME_MCP )

#include "common/mcp/mcp.hpp"
#include "common/mcp/mcp_tools.hpp"
#include "common/Logging.hpp"

#include <deque>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <nlohmann/json.hpp>
using nlohmann::json;

static std::string disconnected_msg( ) {
    return "RepGame isn't running or MCP is off (no game socket at " + mcp::socket_path( ) +
           ") - type /mcp on in-game. If /mcp status shows a different socket path, set "
           "REPGAME_MCP_SOCKET to it in the MCP server's env.";
}

static std::string rpc_result( const json &id, const json &result ) {
    return json{ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } }.dump( );
}

static std::string rpc_error( const json &id, int code, const std::string &message ) {
    return json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } }.dump( );
}

// Wrap a game-side {result:...} / {error:...} reply in the MCP tools/call
// result shape.
static json tool_result_json( const json &game_reply ) {
    if ( game_reply.contains( "error" ) ) {
        const std::string msg = game_reply.value( "error", "tool error" );
        return { { "content", json::array( { json{ { "type", "text" }, { "text", msg } } } ) }, { "isError", true } };
    }
    const json r = game_reply.value( "result", json::object( ) );
    // structuredContent must be an object per the MCP spec — non-object
    // results are wrapped as {result:...}.
    const json sc = r.is_object( ) ? r : json{ { "result", r } };
    return { { "content", json::array( { json{ { "type", "text" }, { "text", r.dump( ) } } } ) },
             { "structuredContent", sc },
             { "isError", false } };
}

static json disconnected_result( ) {
    return { { "content", json::array( { json{ { "type", "text" }, { "text", disconnected_msg( ) } } } ) },
             { "isError", true } };
}

mcp_shim::Step mcp_shim::handle_input( const std::string &line, ShimState &state ) {
    Step step;
    json msg;
    try {
        msg = json::parse( line );
    } catch ( ... ) {
        step.out_lines.push_back( rpc_error( nullptr, -32700, "parse error" ) );
        return step;
    }
    const std::string method = msg.value( "method", "" );
    if ( method == "notifications/cancelled" ) {
        const json params = msg.value( "params", json::object( ) );
        if ( params.contains( "requestId" ) ) {
            const std::string want = params[ "requestId" ].dump( );
            for ( const auto &pair : state.in_flight ) {
                if ( pair.second == want ) {
                    state.cancelled.insert( pair.first );
                    // Tell the game so a parked next_request unblocks; the
                    // reply is dropped whenever it lands.
                    if ( state.sock_connected ) {
                        step.sock_lines.push_back( json{ { "cancel", pair.first } }.dump( ) );
                    }
                    break;
                }
            }
        }
        return step;
    }
    if ( !msg.contains( "id" ) ) {
        // Every other notification (notifications/initialized, ...) is
        // answered with silence.
        return step;
    }
    const json id = msg[ "id" ];
    if ( method == "initialize" ) {
        const json params = msg.value( "params", json::object( ) );
        if ( params.contains( "clientInfo" ) ) {
            state.client_info = params[ "clientInfo" ].dump( );
        }
        const std::string want = params.value( "protocolVersion", "" );
        const json result = { { "protocolVersion", mcp_tools::negotiate_version( want.c_str( ) ) },
                              { "capabilities", json{ { "tools", json::object( ) } } },
                              { "serverInfo", json{ { "name", "repgame" }, { "version", "1.0" } } },
                              { "instructions", mcp_tools::INSTRUCTIONS } };
        step.out_lines.push_back( rpc_result( id, result ) );
        return step;
    }
    if ( method == "ping" ) {
        step.out_lines.push_back( rpc_result( id, json::object( ) ) );
        return step;
    }
    if ( method == "tools/list" ) {
        json tools = json::array( );
        for ( int i = 0; i < mcp_tools::TOOL_COUNT; i++ ) {
            const mcp_tools::McpTool &t = mcp_tools::TOOLS[ i ];
            tools.push_back( { { "name", t.name }, { "description", t.description }, { "inputSchema", json::parse( t.input_schema ) } } );
        }
        step.out_lines.push_back( rpc_result( id, json{ { "tools", tools } } ) );
        return step;
    }
    if ( method == "tools/call" ) {
        const json params = msg.value( "params", json::object( ) );
        const long long sock_id = state.next_sock_id++;
        state.in_flight[ sock_id ] = id.dump( );
        step.sock_lines.push_back( json{ { "id", sock_id },
                                         { "tool", params.value( "name", "" ) },
                                         { "args", params.value( "arguments", json::object( ) ) } }
                                       .dump( ) );
        step.want_connect = !state.sock_connected;
        return step;
    }
    step.out_lines.push_back( rpc_error( id, -32601, "method not found" ) );
    return step;
}

mcp_shim::Step mcp_shim::handle_game_line( const std::string &line, ShimState &state ) {
    Step step;
    json reply;
    try {
        reply = json::parse( line );
    } catch ( ... ) {
        return step; // a malformed game line is dropped
    }
    const long long sock_id = reply.value( "id", -1LL );
    const auto it = state.in_flight.find( sock_id );
    if ( it == state.in_flight.end( ) ) {
        return step; // stale or unknown id
    }
    const std::string rpc_id = it->second;
    state.in_flight.erase( it );
    if ( state.cancelled.erase( sock_id ) > 0 ) {
        return step; // notifications/cancelled asked for no response
    }
    step.out_lines.push_back( rpc_result( json::parse( rpc_id ), tool_result_json( reply ) ) );
    return step;
}

mcp_shim::Step mcp_shim::handle_disconnect( ShimState &state ) {
    Step step;
    for ( const auto &pair : state.in_flight ) {
        if ( state.cancelled.count( pair.first ) ) {
            continue;
        }
        step.out_lines.push_back( rpc_result( json::parse( pair.second ), disconnected_result( ) ) );
    }
    state.in_flight.clear( );
    state.cancelled.clear( );
    state.sock_connected = false;
    return step;
}

std::string mcp_shim::fail_sock_line( ShimState &state, const std::string &sock_line ) {
    json req;
    try {
        req = json::parse( sock_line );
    } catch ( ... ) {
        return "";
    }
    const long long sock_id = req.value( "id", -1LL );
    const auto it = state.in_flight.find( sock_id );
    if ( it == state.in_flight.end( ) ) {
        return "";
    }
    const std::string rpc_id = it->second;
    state.in_flight.erase( it );
    if ( state.cancelled.erase( sock_id ) > 0 ) {
        return "";
    }
    return rpc_result( json::parse( rpc_id ), disconnected_result( ) );
}

std::string mcp_shim::hello_line( const ShimState &state ) {
    return std::string( "{\"hello\":{\"clientInfo\":" ) + ( state.client_info.empty( ) ? "{}" : state.client_info ) + "}}";
}

// ---- the socket side --------------------------------------------------------

namespace {

struct GameSocket {
    int fd = -1;
    std::string pending; // partial line accumulation

    void close_fd( ) {
        if ( fd >= 0 ) {
            close( fd );
            fd = -1;
        }
        pending.clear( );
    }

    bool connect_once( ) {
        close_fd( );
        fd = socket( AF_UNIX, SOCK_STREAM, 0 );
        if ( fd < 0 ) {
            return false;
        }
        sockaddr_un addr;
        memset( &addr, 0, sizeof( addr ) );
        addr.sun_family = AF_UNIX;
        const std::string path = mcp::socket_path( );
        if ( path.size( ) >= sizeof( addr.sun_path ) ) {
            close_fd( );
            return false;
        }
        strcpy( addr.sun_path, path.c_str( ) );
        if ( connect( fd, reinterpret_cast<sockaddr *>( &addr ), sizeof( addr ) ) != 0 ) {
            close_fd( );
            return false;
        }
        return true;
    }

    bool send_line( const std::string &line ) {
        const std::string out = line + "\n";
        return send( fd, out.data( ), out.size( ), MSG_NOSIGNAL ) == static_cast<ssize_t>( out.size( ) );
    }
};

} // namespace

int mcp_shim::run( ) {
    // Protocol goes on a dup of fd 1; stdout itself becomes stderr so
    // pr_debug (which writes to stdout) can't corrupt the JSON stream.
    const int proto_fd = dup( STDOUT_FILENO );
    if ( proto_fd < 0 || dup2( STDERR_FILENO, STDOUT_FILENO ) < 0 ) {
        fprintf( stderr, "mcp shim: dup/dup2 failed: %s\n", strerror( errno ) );
        return 1;
    }
    FILE *proto = fdopen( proto_fd, "w" );
    if ( proto == nullptr ) {
        fprintf( stderr, "mcp shim: fdopen failed\n" );
        return 1;
    }
    auto emit = [ & ]( const std::vector<std::string> &lines ) {
        for ( const std::string &l : lines ) {
            fputs( l.c_str( ), proto );
            fputc( '\n', proto );
        }
        fflush( proto );
    };

    ShimState state;
    GameSocket sock;
    std::deque<std::string> send_queue; // sock lines waiting for a connect

    auto flush_sends = [ & ]( const std::vector<std::string> &lines ) {
        for ( const std::string &l : lines ) {
            if ( state.sock_connected ) {
                if ( !sock.send_line( l ) ) {
                    // Dead socket: close and fail every in-flight call.
                    sock.close_fd( );
                    emit( handle_disconnect( state ).out_lines );
                }
            } else {
                send_queue.push_back( l );
            }
        }
    };

    auto try_connect = [ & ]( ) {
        if ( state.sock_connected || send_queue.empty( ) ) {
            return;
        }
        if ( !sock.connect_once( ) ) {
            // No game listening: each queued call gets the disconnected
            // isError (hello never left, so nothing in-flight exists yet
            // beyond the queue).
            std::vector<std::string> outs;
            while ( !send_queue.empty( ) ) {
                const std::string l = fail_sock_line( state, send_queue.front( ) );
                send_queue.pop_front( );
                if ( !l.empty( ) ) {
                    outs.push_back( l );
                }
            }
            emit( outs );
            return;
        }
        state.sock_connected = true;
        if ( !sock.send_line( hello_line( state ) ) ) {
            sock.close_fd( );
            emit( handle_disconnect( state ).out_lines );
            return;
        }
        while ( !send_queue.empty( ) && state.sock_connected ) {
            if ( !sock.send_line( send_queue.front( ) ) ) {
                sock.close_fd( );
                emit( handle_disconnect( state ).out_lines );
                break;
            }
            send_queue.pop_front( );
        }
    };

    std::string stdin_buf;
    char buf[ 16384 ];
    for ( ;; ) {
        pollfd fds[ 2 ] = {
            { STDIN_FILENO, POLLIN, 0 },
            { sock.fd, POLLIN, 0 },
        };
        if ( poll( fds, 2, -1 ) < 0 ) {
            if ( errno == EINTR ) {
                continue;
            }
            break;
        }
        if ( fds[ 1 ].revents & ( POLLIN | POLLHUP | POLLERR ) ) {
            const ssize_t n = sock.fd >= 0 ? recv( sock.fd, buf, sizeof( buf ), 0 ) : 0;
            if ( n <= 0 ) {
                sock.close_fd( );
                // Queued sends fail too — they belonged to this socket.
                while ( !send_queue.empty( ) ) {
                    const std::string l = fail_sock_line( state, send_queue.front( ) );
                    send_queue.pop_front( );
                    if ( !l.empty( ) ) {
                        emit( { l } );
                    }
                }
                emit( handle_disconnect( state ).out_lines );
            } else {
                sock.pending.append( buf, n );
                size_t nl;
                while ( ( nl = sock.pending.find( '\n' ) ) != std::string::npos ) {
                    const std::string l = sock.pending.substr( 0, nl );
                    sock.pending.erase( 0, nl + 1 );
                    emit( handle_game_line( l, state ).out_lines );
                }
            }
        }
        if ( fds[ 0 ].revents & ( POLLIN | POLLHUP | POLLERR ) ) {
            const ssize_t n = read( STDIN_FILENO, buf, sizeof( buf ) );
            if ( n <= 0 ) {
                break; // EOF: the MCP client went away
            }
            stdin_buf.append( buf, n );
            size_t nl;
            while ( ( nl = stdin_buf.find( '\n' ) ) != std::string::npos ) {
                const std::string req = stdin_buf.substr( 0, nl );
                stdin_buf.erase( 0, nl + 1 );
                const Step step = handle_input( req, state );
                emit( step.out_lines );
                flush_sends( step.sock_lines );
                if ( step.want_connect ) {
                    try_connect( );
                }
            }
        }
    }
    sock.close_fd( );
    fclose( proto );
    return 0;
}

#else // !REPGAME_MCP

#include <stdio.h>

int mcp_shim::run( ) {
    fprintf( stderr, "MCP is only available on the Linux client\n" );
    return 1;
}

#endif // REPGAME_MCP
