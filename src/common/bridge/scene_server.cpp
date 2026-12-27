#include "common/bridge/scene_server.hpp"

#include "common/Logging.hpp"
#include "common/utils/env_config.hpp"

#if defined( REPGAME_LINUX ) || defined( REPGAME_ANDROID )

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <unistd.h>

namespace bridge2009 {

namespace {

// The whole launched-server state; heap-allocated and deliberately leaked so
// an exit without cleanup() can't run a std::thread destructor on a live
// monitor.
// All child bookkeeping below is touched only by the monitor thread plus
// stop_scene_server after stopping is set (it joins the monitor before
// touching fds), so it needs no lock.
struct SceneServer {
    std::atomic<bool> stopping{ false };
    std::atomic<bool> running{ false };
    std::chrono::steady_clock::time_point stop_at;
    int listener_fd = -1;    // owned for the session: respawns reuse it, connects always queue
    int pipe_read_fd = -1;   // child's fd 4: EOFs when our write end dies with us
    int pipe_write_fd = -1;  // parent-death pipe: closing it is the child's fd-4 EOF
    pid_t child = -1;
    std::chrono::steady_clock::time_point child_start;
    bool gave_up = false;
    std::string socket_path;
    std::vector<std::string> arg_storage;
    std::vector<char *> argv;
    std::thread monitor;
};

SceneServer &server() {
    static SceneServer *s = new SceneServer;
    return *s;
}

void mkdir_p( const std::string &dir ) {
    for ( size_t i = 1; i <= dir.size(); i++ ) {
        if ( dir[ i - 1 ] == '/' || i == dir.size() ) {
            mkdir( dir.substr( 0, i ).c_str(), 0755 );
        }
    }
}

// Move `fd` to >= 10 so a dup2 target (3, 4) can never equal its source —
// dup2(n, n) is a no-op and would leave CLOEXEC set, dropping the fd at exec.
int dup_high( int fd ) {
    int high = fcntl( fd, F_DUPFD_CLOEXEC, 10 );
    close( fd );
    return high;
}

int bind_listener( const std::string &path ) {
    const size_t slash = path.rfind( '/' );
    if ( slash != std::string::npos && slash > 0 ) {
        mkdir_p( path.substr( 0, slash ) );
    }
    int fd = socket( AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0 );
    if ( fd < 0 ) {
        pr_debug( "bridge: scene socket() failed: %s", strerror( errno ) );
        return -1;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if ( path.size() >= sizeof( addr.sun_path ) ) {
        pr_debug( "bridge: scene socket path too long: %s", path.c_str() );
        close( fd );
        return -1;
    }
    strcpy( addr.sun_path, path.c_str() );
    unlink( path.c_str() ); // stale socket from a previous run
    if ( bind( fd, reinterpret_cast<sockaddr *>( &addr ), sizeof( addr ) ) != 0 || //
         listen( fd, 64 ) != 0 ) {
        pr_debug( "bridge: scene bind/listen %s failed: %s", path.c_str(), strerror( errno ) );
        close( fd );
        return -1;
    }
    return fd;
}

// argv/env are built before the fork; the child does only async-signal-safe
// work (this also runs inside the Android JVM process — and bionic's
// posix_spawn needs API 28 while the bridge flavor's minSdk is 26).
// Returns the child pid, or -1.
pid_t spawn_child( SceneServer &s ) {
    const pid_t pid = fork();
    if ( pid < 0 ) {
        pr_debug( "bridge: scene fork failed: %s", strerror( errno ) );
        return -1;
    }
    if ( pid == 0 ) {
        dup2( s.listener_fd, 3 );
        dup2( s.pipe_read_fd, 4 );
        execv( s.argv[ 0 ], s.argv.data() );
        _exit( 127 );
    }
    s.child = pid;
    s.child_start = std::chrono::steady_clock::now();
    return pid;
}

void sleep_ms_interruptible( SceneServer &s, int ms ) {
    for ( int i = 0; i < ms / 50 && !s.stopping.load(); i++ ) {
        timespec ts{ 0, 50 * 1000 * 1000 };
        nanosleep( &ts, nullptr );
    }
}

// Owns the spawn/waitpid/respawn lifecycle so the GL thread never forks.
void monitor_thread( SceneServer &s ) {
    int fast_deaths = 0;
    for ( ;; ) {
        if ( s.child < 0 && !s.gave_up ) {
            if ( spawn_child( s ) < 0 ) {
                fast_deaths++;
            } else {
                pr_debug( "bridge: scene server spawned: %s pid %d on unix:%s", s.argv[ 0 ], (int)s.child, s.socket_path.c_str() );
            }
        }
        for ( ;; ) {
            if ( s.stopping.load() ) {
                // Give the child ~2 s to notice its pipe EOF, then SIGKILL.
                while ( std::chrono::steady_clock::now() < s.stop_at ) {
                    int status = 0;
                    if ( s.child > 0 && waitpid( s.child, &status, WNOHANG ) == s.child ) {
                        s.child = -1;
                        return;
                    }
                    timespec ts{ 0, 50 * 1000 * 1000 };
                    nanosleep( &ts, nullptr );
                }
                if ( s.child > 0 ) {
                    kill( s.child, SIGKILL );
                    waitpid( s.child, nullptr, 0 );
                    s.child = -1;
                }
                return;
            }
            int status = 0;
            const pid_t pid = s.child;
            if ( pid > 0 ) {
                const pid_t r = waitpid( pid, &status, WNOHANG );
                if ( r == 0 ) {
                    timespec ts{ 0, 50 * 1000 * 1000 };
                    nanosleep( &ts, nullptr );
                    continue;
                }
                if ( r == pid ) {
                    const auto lifetime = std::chrono::steady_clock::now() - s.child_start;
                    if ( WIFEXITED( status ) ) {
                        pr_debug( "bridge: scene server pid %d exited with status %d", (int)pid, WEXITSTATUS( status ) );
                    } else if ( WIFSIGNALED( status ) ) {
                        pr_debug( "bridge: scene server pid %d killed by signal %d", (int)pid, WTERMSIG( status ) );
                    }
                    fast_deaths = lifetime < std::chrono::seconds( 5 ) ? fast_deaths + 1 : 0;
                    s.child = -1;
                    break;
                }
                // r < 0: EINTR retries, ECHILD falls through to respawn.
                if ( errno == EINTR ) continue;
                s.child = -1;
                break;
            }
            break;
        }
        if ( s.stopping.load() ) {
            continue;
        }
        if ( fast_deaths >= 5 ) {
            // 5 exits each within 5 s of start: the binary is unusable.
            // Drop the listener so connects fail fast -> sandstone fallback.
            pr_debug( "bridge: scene server died 5 times in a row; giving up" );
            s.gave_up = true;
            if ( s.listener_fd >= 0 ) {
                close( s.listener_fd );
                s.listener_fd = -1;
            }
            if ( !s.socket_path.empty() ) {
                unlink( s.socket_path.c_str() );
            }
            // Stay in the loop so stop_scene_server can still shut us down.
            while ( !s.stopping.load() ) {
                timespec ts{ 0, 50 * 1000 * 1000 };
                nanosleep( &ts, nullptr );
            }
            continue;
        }
        sleep_ms_interruptible( s, 1000 ); // respawn backoff
    }
}

} // namespace

void start_scene_server_from_env() {
    const char *exe = env_get( "REPGAME_2009SCAPE_SERVER" );
    if ( exe == nullptr || exe[ 0 ] == '\0' ) {
        return;
    }
    SceneServer &s = server();
    if ( s.running.exchange( true ) ) {
        pr_debug( "bridge: scene server already running" );
        return;
    }

    // Bind address: an explicit REPGAME_2009SCAPE picks the path; otherwise
    // auto-pick and export it.
    const char *existing = env_get( "REPGAME_2009SCAPE" );
    if ( existing != nullptr && existing[ 0 ] != '\0' ) {
        if ( strncmp( existing, "unix:", 5 ) != 0 ) {
            pr_debug( "bridge: REPGAME_2009SCAPE=%s must be unix:/path with REPGAME_2009SCAPE_SERVER", existing );
            s.running = false;
            return;
        }
        s.socket_path = existing + 5;
    } else {
        char path[ 512 ];
        const char *runtime_dir = env_get( "XDG_RUNTIME_DIR" );
        if ( runtime_dir != nullptr && runtime_dir[ 0 ] != '\0' ) {
            snprintf( path, sizeof( path ), "%s/repgame/r4scene-%d.sock", runtime_dir, (int)getpid() );
        } else {
            snprintf( path, sizeof( path ), "/tmp/repgame/r4scene-%d-%d.sock", (int)getuid(), (int)getpid() );
        }
        s.socket_path = path;
        setenv( "REPGAME_2009SCAPE", ( std::string( "unix:" ) + s.socket_path ).c_str(), 1 );
    }

    s.arg_storage.push_back( exe );
    s.arg_storage.emplace_back( "--serve" );
    s.arg_storage.emplace_back( "fd:3" );
    const char *cache = env_get( "REPGAME_2009SCAPE_CACHE" );
    if ( cache != nullptr && cache[ 0 ] != '\0' ) {
        struct stat st {};
        if ( stat( cache, &st ) == 0 && S_ISDIR( st.st_mode ) ) {
            s.arg_storage.emplace_back( "--cache-dir" );
            s.arg_storage.emplace_back( cache );
        } else if ( stat( cache, &st ) == 0 && S_ISREG( st.st_mode ) ) {
            s.arg_storage.emplace_back( "--cache-manifest" );
            s.arg_storage.emplace_back( cache );
        } else {
            pr_debug( "bridge: REPGAME_2009SCAPE_CACHE=%s is neither dir nor file; ignoring", cache );
        }
    }
    s.arg_storage.emplace_back( "--parent-fd" );
    s.arg_storage.emplace_back( "4" );
    for ( std::string &arg : s.arg_storage ) {
        s.argv.push_back( arg.data() );
    }
    s.argv.push_back( nullptr );

    s.listener_fd = dup_high( bind_listener( s.socket_path ) );
    if ( s.listener_fd < 0 ) {
        s.running = false;
        return;
    }
    int pipe_fds[ 2 ];
    if ( pipe2( pipe_fds, O_CLOEXEC ) != 0 || //
         ( s.pipe_read_fd = dup_high( pipe_fds[ 0 ] ) ) < 0 ) {
        pr_debug( "bridge: scene pipe2 failed: %s", strerror( errno ) );
        close( s.listener_fd );
        s.listener_fd = -1;
        s.running = false;
        return;
    }
    s.pipe_write_fd = pipe_fds[ 1 ]; // CLOEXEC: children never hold the write end
    s.monitor = std::thread( monitor_thread, std::ref( s ) );
}

void stop_scene_server() {
    SceneServer &s = server();
    if ( !s.running.exchange( false ) ) {
        return;
    }
    s.stop_at = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
    s.stopping = true;
    if ( s.pipe_write_fd >= 0 ) {
        close( s.pipe_write_fd ); // child's fd-4 read EOFs -> it exits itself
        s.pipe_write_fd = -1;
    }
    if ( s.monitor.joinable() ) {
        s.monitor.join();
    }
    if ( s.pipe_read_fd >= 0 ) {
        close( s.pipe_read_fd );
        s.pipe_read_fd = -1;
    }
    if ( s.listener_fd >= 0 ) {
        close( s.listener_fd );
        s.listener_fd = -1;
    }
    if ( !s.socket_path.empty() ) {
        unlink( s.socket_path.c_str() );
    }
}

} // namespace bridge2009

#else

namespace bridge2009 {

void start_scene_server_from_env() {
    if ( env_is_set( "REPGAME_2009SCAPE_SERVER" ) ) {
        pr_debug( "bridge: REPGAME_2009SCAPE_SERVER is set but scene-server launch is unsupported on this platform" );
    }
}

void stop_scene_server() {
}

} // namespace bridge2009

#endif
