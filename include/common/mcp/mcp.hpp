#pragma once

// The in-game MCP attach server (docs/mcp.md). The `RepGame --mcp` stdio
// shim connects over a unix socket; a listener thread moves newline-JSON
// lines through mutexed queues and every game-state touch happens on the
// main thread inside mcp::tick (called from game_harness.cpp right after
// script::tick). All functions are no-ops on non-REPGAME_MCP builds so
// callers don't need their own guards.

#include <functional>
#include <string>
#include <vector>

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

// chat_submit hooks: while the attached agent is the 2009scape bridge
// (state.mcp.chat_bridge), mirror the submitted line onto the socket as
// an {"event":"chat","name":..,"text":..} line for the bridge to relay.
// A no-op otherwise and on non-REPGAME_MCP builds.
void chat_submitted( RepGameState &state, const std::string &text );

// The badge's colour tone per state (docs/mcp.md): Off = the
// not-connected grey, Ready = idle blue, Working = amber, Done = the
// green post-request state, Warn = orange-red (not listening / stopped).
enum class HudTone { Off, Ready, Working, Done, Warn };

// The HUD badge while the socket is on. line1 "" means draw nothing;
// line2 (the live status/activity detail) only fills while a request
// runs. `tone` picks the line-1 colour (detail rows are always dim
// white).
struct HudBadge {
    std::string line1, line2;
    HudTone tone = HudTone::Off;
};
HudBadge hud_badge( const RepGameState &state );

// One drawn badge row. `detail` marks rows that came from line2 — the
// renderer colours them softer than the tone colour.
struct HudRow {
    std::string text;
    bool detail;
};

// Word-wraps the badge's logical lines to `max_w` — line1's rows first,
// then line2's (marked detail) — and caps at `max_rows`; when rows are
// dropped the last kept row's tail is replaced with "...". Pure (no
// game state), so it compiles on every platform.
std::vector<HudRow> hud_badge_rows( const HudBadge &badge, float max_w,
                                    const std::function<float( const std::string & )> &measure, int max_rows = 8 );

// --- chat-command helpers -------------------------------------------------

// /mcp: one status line — off/on, socket path, attached agent, pending
// verifications.
std::string status_text( const RepGameState &state );

// /mcp config: the {"mcpServers":...} snippet. `path` is $APPIMAGE when
// set (inside an AppImage /proc/self/exe resolves into the temp mount),
// else realpath(/proc/self/exe). Also copies the snippet to the
// clipboard; returns the text for the chat log.
std::string config_snippet( const RepGameState &state );

} // namespace mcp
