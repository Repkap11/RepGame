#pragma once

// The `RepGame --mcp` stdio shim (docs/mcp.md): it IS the MCP server —
// owns initialize/ping/tools/list/tools/call/notifications/cancelled over
// newline JSON-RPC on stdout — and forwards tools/call lines to the
// running game's unix socket. Compiled into every REPGAME_MCP client; the
// --mcp argv branch in RepGameLinux.cpp picks it before SDL_Init.
//
// The protocol core is a pure step function over three events — an stdin
// line, a game-socket line, a disconnect — returning the lines to write
// to each side, so test_mcp exercises negotiation, in-flight concurrency
// (ping while a call waits, out-of-order replies) and cancel/disconnect
// without sockets. run() is the thin poll() loop wiring real fds.

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mcp_shim {

struct ShimState {
    long long next_sock_id = 1;       // request ids on the game socket
    bool sock_connected = false;      // a game socket is currently live
    std::string client_info;          // initialize params.clientInfo, raw JSON
    // In-flight tools/call: sock_id -> the call's JSON-RPC id, serialized.
    std::unordered_map<long long, std::string> in_flight;
    // sock_ids whose reply must be dropped (notifications/cancelled).
    std::unordered_set<long long> cancelled;
};

// One step's outputs.
struct Step {
    std::vector<std::string> out_lines;  // JSON-RPC lines for the protocol fd
    std::vector<std::string> sock_lines; // {id,tool,args|cancel} lines for the game
    bool want_connect = false;           // a sock line waits while disconnected
};

// stdin JSON-RPC line in. initialize/ping/tools/list answer immediately
// (even mid-call); tools/call registers an in-flight entry and produces a
// sock line; notifications/cancelled produces a {"cancel":sock_id} sock
// line and marks the call's reply to be dropped.
Step handle_input( const std::string &line, ShimState &state );

// One reply line from the game: matches an in-flight sock_id (replies may
// arrive out of order) and emits the wrapped tools/call result, or ""
// worth of output when the call was cancelled. Unknown ids are dropped.
Step handle_game_line( const std::string &line, ShimState &state );

// The game socket dropped: every in-flight call gets the disconnected
// isError result ("RepGame isn't running or MCP is off - type /mcp on
// in-game"); the next call reconnects lazily.
Step handle_disconnect( ShimState &state );

// A sock line couldn't be sent (connect failed): fails just that call
// with the disconnected result. Returns the out line ("" when the id is
// already gone — e.g. cancelled between queue and connect).
std::string fail_sock_line( ShimState &state, const std::string &sock_line );

// The {"hello":{clientInfo}} line sent right after each connect.
std::string hello_line( const ShimState &state );

// The stdio loop: fd hygiene (protocol fd dup'd, stdout redirected to
// stderr so stray pr_debug can't corrupt the stream), poll() over stdin
// + the game socket, lazy reconnect.
int run( );

} // namespace mcp_shim
