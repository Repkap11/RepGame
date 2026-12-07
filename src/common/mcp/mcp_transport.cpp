// The unix-socket listener behind the in-game MCP server (docs/mcp.md).
// One thread polls the listen fd, the single client fd and a wake pipe,
// moving newline-terminated JSON through mutexed queues; mcp::tick does
// every game-state touch on the main thread. Newest shim wins: a second
// connecting shim replaces the first (covers an agent restart).

#include "mcp_internal.hpp"

#if defined( REPGAME_MCP )

#include "common/game/game_state.hpp"
#include "common/mcp/mcp.hpp"
#include "common/utils/env_config.hpp"
#include "common/Logging.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

std::string mcp::socket_path( ) {
    const char *override_path = env_get( "REPGAME_MCP_SOCKET" );
    if ( override_path != nullptr && override_path[ 0 ] != '\0' ) {
        return override_path;
    }
    const char *xdg = env_get( "XDG_RUNTIME_DIR" );
    if ( xdg != nullptr && xdg[ 0 ] != '\0' ) {
        return std::string( xdg ) + "/repgame-mcp.sock";
    }
    // Session-launched agents (e.g. Claude Desktop) may not inherit
    // XDG_RUNTIME_DIR — /run/user/<uid> is the same dir on systemd boxes.
    char run_user[ 64 ];
    snprintf( run_user, sizeof( run_user ), "/run/user/%ld", static_cast<long>( getuid( ) ) );
    struct stat st;
    if ( stat( run_user, &st ) == 0 && S_ISDIR( st.st_mode ) ) {
        return std::string( run_user ) + "/repgame-mcp.sock";
    }
    const std::string dir = std::string( "/tmp/repgame" );
    // The fallback dir is shared scratch (0700 keeps the socket to us).
    mkdir( dir.c_str( ), 0700 );
    char buf[ 128 ];
    snprintf( buf, sizeof( buf ), "%s/mcp-%ld.sock", dir.c_str( ), static_cast<long>( getuid( ) ) );
    return buf;
}

static void close_fd( int &fd ) {
    if ( fd >= 0 ) {
        close( fd );
        fd = -1;
    }
}

// Bind+listen on `path`. Returns the fd, or -1 with `err` set (the only
// message that matters is the live-owner case — the plan's "another
// RepGame instance owns MCP"). A stale socket (left by a crashed client)
// is unlinked and rebound.
static int bind_listen( const std::string &path, std::string *err ) {
    for ( int attempt = 0; attempt < 2; attempt++ ) {
        const int fd = socket( AF_UNIX, SOCK_STREAM, 0 );
        if ( fd < 0 ) {
            *err = std::string( "socket: " ) + strerror( errno );
            return -1;
        }
        sockaddr_un addr;
        memset( &addr, 0, sizeof( addr ) );
        addr.sun_family = AF_UNIX;
        if ( path.size( ) >= sizeof( addr.sun_path ) ) {
            *err = "socket path too long";
            close( fd );
            return -1;
        }
        strcpy( addr.sun_path, path.c_str() );
        if ( bind( fd, reinterpret_cast<sockaddr *>( &addr ), sizeof( addr ) ) == 0 ) {
            chmod( path.c_str( ), 0600 );
            if ( listen( fd, 1 ) == 0 ) {
                return fd;
            }
            *err = std::string( "listen: " ) + strerror( errno );
            close( fd );
            return -1;
        }
        close( fd );
        if ( errno != EADDRINUSE || attempt == 1 ) {
            *err = std::string( "bind " ) + path + ": " + strerror( errno );
            return -1;
        }
        // EADDRINUSE: probe the owner — a refused connect means stale.
        const int probe = socket( AF_UNIX, SOCK_STREAM, 0 );
        const bool owned = probe >= 0 && connect( probe, reinterpret_cast<sockaddr *>( &addr ), sizeof( addr ) ) == 0;
        if ( probe >= 0 ) {
            close( probe );
        }
        if ( owned ) {
            *err = "another RepGame instance owns MCP";
            return -1;
        }
        unlink( path.c_str( ) );
    }
    *err = "bind failed";
    return -1;
}

// Queue a synthetic inbox line for the main thread (shim disconnect
// notice) — same lock discipline as real input.
static void push_inbox_line( McpTransport *t, int gen, std::string line ) {
    std::lock_guard<std::mutex> g( t->mu );
    t->inbox.emplace_back( gen, std::move( line ) );
}

// Move outbox lines onto the client socket. A dead client is closed; a
// partial write or a missing client leaves the line queued for the next
// shim (the queues are small — replies only). Lines for a superseded
// generation are dropped: a new shim restarts sock ids at 1, so a stale
// reply would answer the wrong request.
static void flush_outbox( McpTransport *t ) {
    std::pair<int, std::string> entry;
    for ( ;; ) {
        {
            std::lock_guard<std::mutex> g( t->mu );
            while ( !t->outbox.empty( ) && t->outbox.front( ).first != t->generation.load( ) ) {
                t->outbox.pop_front( );
            }
            if ( t->outbox.empty( ) ) {
                return;
            }
            entry = t->outbox.front( );
        }
        if ( t->client_fd < 0 ) {
            return;
        }
        std::string line = entry.second + "\n";
        const ssize_t n = send( t->client_fd, line.data( ), line.size( ), MSG_NOSIGNAL );
        if ( n == static_cast<ssize_t>( line.size( ) ) ) {
            std::lock_guard<std::mutex> g( t->mu );
            t->outbox.pop_front( );
            continue;
        }
        if ( n < 0 && errno == EINTR ) {
            continue;
        }
        // Dead socket (EPIPE) or a client that won't drain: drop it —
        // replies are per-request, a dead shim doesn't need them.
        close_fd( t->client_fd );
        std::lock_guard<std::mutex> g( t->mu );
        t->outbox.clear( );
        return;
    }
}

static void listener_main( McpTransport *t ) {
    std::string pending; // partial line accumulation
    while ( !t->stop.load( ) ) {
        pollfd fds[ 3 ] = {
            { t->listen_fd, POLLIN, 0 },
            { t->client_fd, POLLIN, 0 },
            { t->wake_pipe[ 0 ], POLLIN, 0 },
        };
        if ( poll( fds, 3, 250 ) < 0 ) {
            if ( errno == EINTR ) {
                continue;
            }
            break;
        }
        if ( fds[ 0 ].revents & POLLIN ) {
            const int c = accept( t->listen_fd, nullptr, nullptr );
            if ( c >= 0 ) {
                // Newest shim wins — bumping the generation also retires
                // every outbox reply the replaced shim was still owed.
                if ( t->client_fd >= 0 ) {
                    push_inbox_line( t, t->generation.load( ), "{\"closed\":true}" );
                    close_fd( t->client_fd );
                }
                t->client_fd = c;
                t->generation.fetch_add( 1 );
                pending.clear( );
            }
        }
        if ( fds[ 1 ].revents & ( POLLIN | POLLHUP | POLLERR ) ) {
            char buf[ 8192 ];
            const ssize_t n = t->client_fd >= 0 ? recv( t->client_fd, buf, sizeof( buf ), 0 ) : 0;
            if ( n <= 0 ) {
                if ( t->client_fd >= 0 ) {
                    push_inbox_line( t, t->generation.load( ), "{\"closed\":true}" );
                    close_fd( t->client_fd );
                    pending.clear( );
                }
            } else {
                const int gen = t->generation.load( );
                pending.append( buf, n );
                size_t nl;
                while ( ( nl = pending.find( '\n' ) ) != std::string::npos ) {
                    std::string line = pending.substr( 0, nl );
                    pending.erase( 0, nl + 1 );
                    std::lock_guard<std::mutex> g( t->mu );
                    t->inbox.emplace_back( gen, std::move( line ) );
                }
            }
        }
        if ( fds[ 2 ].revents & POLLIN ) {
            char drain[ 64 ];
            while ( read( t->wake_pipe[ 0 ], drain, sizeof( drain ) ) > 0 ) {
            }
        }
        flush_outbox( t );
    }
}

bool mcp::running( const RepGameState &state ) {
    return state.mcp.transport != nullptr;
}

bool mcp::start( RepGameState &state, std::string *err ) {
    if ( state.mcp.transport != nullptr ) {
        return true;
    }
    const std::string path = socket_path( );
    McpTransport *t = new McpTransport( );
    t->path = path;
    t->listen_fd = bind_listen( path, err );
    if ( t->listen_fd < 0 ) {
        delete t;
        return false;
    }
    if ( pipe( t->wake_pipe ) != 0 ) {
        close_fd( t->listen_fd );
        unlink( path.c_str( ) );
        delete t;
        *err = std::string( "pipe: " ) + strerror( errno );
        return false;
    }
    fcntl( t->wake_pipe[ 0 ], F_SETFL, O_NONBLOCK );
    fcntl( t->wake_pipe[ 1 ], F_SETFL, O_NONBLOCK );
    state.mcp.transport = t;
    state.mcp.socket_path = path;
    t->thread = std::thread( listener_main, t );
    pr_debug( "MCP listener on %s", path.c_str( ) );
    return true;
}

void mcp::stop( RepGameState &state ) {
    McpTransport *t = state.mcp.transport;
    if ( t == nullptr ) {
        return;
    }
    state.mcp.transport = nullptr;
    t->stop.store( true );
    // Prod the wake pipe so poll() exits promptly.
    const char b = 1;
    ssize_t ignored = write( t->wake_pipe[ 1 ], &b, 1 );
    (void)ignored;
    t->thread.join( );
    close_fd( t->listen_fd );
    close_fd( t->client_fd );
    close_fd( t->wake_pipe[ 0 ] );
    close_fd( t->wake_pipe[ 1 ] );
    unlink( t->path.c_str( ) );
    delete t;
    state.mcp.client_name.clear( );
    state.mcp.client_version.clear( );
}

void mcp::transport_pop_inbox( McpTransport *t, std::deque<std::pair<int, std::string>> &out ) {
    std::lock_guard<std::mutex> g( t->mu );
    out.swap( t->inbox );
}

void mcp::transport_push_outbox( McpTransport *t, int gen, const std::string &line ) {
    {
        std::lock_guard<std::mutex> g( t->mu );
        t->outbox.emplace_back( gen, line );
    }
    const char b = 1;
    ssize_t ignored = write( t->wake_pipe[ 1 ], &b, 1 );
    (void)ignored;
}

#else // !REPGAME_MCP

#include "common/mcp/mcp.hpp"

std::string mcp::socket_path( ) {
    return "";
}
bool mcp::running( const RepGameState & ) {
    return false;
}
bool mcp::start( RepGameState &, std::string *err ) {
    if ( err != nullptr ) {
        *err = "MCP is only available on the Linux client";
    }
    return false;
}
void mcp::stop( RepGameState & ) {
}
void mcp::transport_pop_inbox( McpTransport *, std::deque<std::pair<int, std::string>> & ) {
}
void mcp::transport_push_outbox( McpTransport *, int, const std::string & ) {
}

#endif // REPGAME_MCP
