#pragma once

// The in-game MCP attach server (docs/mcp.md). The `RepGame --mcp` stdio
// shim connects over a unix socket; a listener thread moves newline-JSON
// lines through mutexed queues and every game-state touch happens on the
// main thread inside mcp::tick (called from game_harness.cpp right after
// script::tick). All functions are no-ops on non-REPGAME_MCP builds so
// callers don't need their own guards.

#include <string>

struct RepGameState;

namespace mcp {

// The socket path both sides use: REPGAME_MCP_SOCKET, else
// $XDG_RUNTIME_DIR/repgame-mcp.sock, else /tmp/repgame/mcp-<uid>.sock
// (parent dir 0700, socket 0600).
std::string socket_path( );

// Whether the listener is bound and the thread is up.
bool running( const RepGameState &state );

// /mcp on: bind + listen + spawn the listener thread. On failure (another
// RepGame instance owns the socket) returns false with `err` set.
bool start( RepGameState &state, std::string *err );

// /mcp off and client cleanup: join the thread, close fds, unlink the
// socket. Safe to call when not running.
void stop( RepGameState &state );

// Main-thread pump: drains the inbox, dispatches tools/call, verifies
// deferred write calls after the block-update drain, and replies to a
// parked next_request when a prompt lands or it times out.
void tick( RepGameState &state );

// /ai <prompt>: queue a request (FIFO, max 8) for the attached agent.
// False with `err` set when no agent is attached or the queue is full.
bool queue_prompt( RepGameState &state, const std::string &prompt, std::string *err );

// /ai stop: drop the active request and the queue; edit tools refuse
// with "cancelled by player" until the agent calls next_request again.
void stop_request( RepGameState &state );

// /ai undo: undo the newest journal group; the verified result lands in
// the local chat log (no socket reply).
void undo_latest( RepGameState &state );

// The HUD badge line while the socket is on — "" means draw nothing.
std::string hud_text( const RepGameState &state );

// --- chat-command helpers -------------------------------------------------

// /mcp: one status line — off/on, socket path, attached agent, pending
// verifications.
std::string status_text( const RepGameState &state );

// /mcp config: the {"mcpServers":...} snippet. `path` is $APPIMAGE when
// set (inside an AppImage /proc/self/exe resolves into the temp mount),
// else realpath(/proc/self/exe). Also copies the snippet to the
// clipboard; returns the text for the chat log.
std::string config_snippet( );

} // namespace mcp
