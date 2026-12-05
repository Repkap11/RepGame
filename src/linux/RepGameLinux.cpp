#include <string.h>
#include <stdio.h>
#include "common/RepGame.hpp"
#include "common/harness/inspect.hpp"
#include "common/mcp/mcp_shim.hpp"

int main( int argc, char **argv ) {
    const char *world_path;
    const char *host;
    bool connect_multi = true;
    int test_argc = 0;
    const char *const *test_argv = nullptr;
    if ( argc >= 2 && strcmp( argv[ 1 ], "inspect" ) == 0 ) {
        // `RepGame inspect <world> <sub> ...` — offline world-file inspector.
        // Runs before SDL_Init: no window, no GL.
        return inspect::run( argc - 2, argv + 2 );
    }
    if ( argc >= 2 && strcmp( argv[ 1 ], "--mcp" ) == 0 ) {
        // `RepGame --mcp` — the MCP stdio shim (docs/mcp.md). No window,
        // no GL: owns the JSON-RPC handshake and forwards tools/call to a
        // running game's unix socket.
        return mcp_shim::run( );
    }
    if ( argc >= 2 && strcmp( argv[ 1 ], "--tests" ) == 0 ) {
        // `RepGame --tests [filter ...]` — remaining args are test-name filters.
        world_path = argv[ 1 ];
        connect_multi = false;
        host = "";
        test_argc = argc - 2;
        test_argv = argv + 2;
    } else if ( argc == 1 ) {
        // No-arg launch joins the public server on World1.
        world_path = "World1";
        host = "www.repkap11.com";
    } else if ( argc == 2 ) {
        // A world alone is single-player.
        world_path = argv[ 1 ];
        connect_multi = false;
        host = "";
    } else if ( argc == 3 ) {
        world_path = argv[ 1 ];
        host = argv[ 2 ];
    } else {
        pr_debug( "\nusage: %s world_path\n\tWhere world_path is relative to the executable.", argv[ 0 ] );
        return -1;
    }

    // Prefer native Wayland over Xwayland when available, but fall back to
    // X11. Must be set before the first SDL_Init below — SDL_Init is
    // idempotent, so the video driver chosen here can't be changed later.
    // Respect a non-empty SDL_VIDEODRIVER env var if the user sets one;
    // an empty value (e.g. exported as "") is treated as unset.
    const char *sdl_driver_env = getenv( "SDL_VIDEODRIVER" );
    if ( !sdl_driver_env || sdl_driver_env[ 0 ] == '\0' ) {
        SDL_SetHintWithPriority( SDL_HINT_VIDEO_DRIVER, "wayland,x11", SDL_HINT_OVERRIDE );
    }
    SDL_Init( SDL_INIT_VIDEO );
    repgame_linux_install_signal_handlers( );
    return repgame_sdl2_main( world_path, host, connect_multi, test_argc, test_argv );
}