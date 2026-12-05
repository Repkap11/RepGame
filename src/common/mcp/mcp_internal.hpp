#pragma once

// Shared internals for the src/common/mcp/*.cpp files (mcp_transport.cpp
// owns the listener thread and the queues; mcp_server.cpp drains/dispatches
// on the main thread). Not under include/ — nothing outside the module
// touches these.

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct RepGameState;
struct McpPendingCall;
struct McpUndoGroup;
struct McpRequest;

// One queued line plus the shim generation it belongs to: a new shim
// (newest-shim-wins) restarts sock ids at 1, so replies to an older
// generation must never reach it.
struct McpTransport {
    int listen_fd = -1;
    int client_fd = -1;
    int wake_pipe[ 2 ] = { -1, -1 }; // [0] thread reads, [1] main writes
    std::thread thread;
    std::atomic<bool> stop{ false };
    // Bumped on every accept; 0 = no shim has connected. Read on both
    // threads: inbox tagging (listener) and reply tagging (mcp::tick).
    std::atomic<int> generation{ 0 };
    std::mutex mu;
    std::deque<std::pair<int, std::string>> inbox;  // (gen, line) shim -> game
    std::deque<std::pair<int, std::string>> outbox; // (gen, line) game -> shim
    std::string path;                               // bound path — unlink()ed on stop
};

namespace mcp {

// mcp_transport.cpp — used by mcp_server.cpp.
void transport_pop_inbox( McpTransport *t, std::deque<std::pair<int, std::string>> &out );
// Queue one reply line tagged with the generation it answers and prod
// the wake pipe; the thread drops it if that generation has passed.
void transport_push_outbox( McpTransport *t, int gen, const std::string &line );

// mcp_server.cpp — reply routing shared with mcp_build.cpp's tool impls.
// `body_json` is the {"result":...}|{"error":...} payload; the line is
// tagged with the shim generation it answers. With no transport the line
// lands in state.mcp.test_outbox (unit-test seam).
void send_reply( RepGameState &state, int gen, long long sock_id, const std::string &body_json );

// mcp_server.cpp — the attach-loop tools (next_request/finish_request
// live there, not in call_tool). Returns false when the call parked
// (next_request) — the reply comes later via send_reply.
bool request_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id );

// mcp_server.cpp — dispatch one inbox line (the {"id","tool","args"}
// tool-call shape plus hello/closed/cancel). mcp::tick feeds the real
// socket; unit tests feed lines directly.
void handle_line( RepGameState &state, int gen, const std::string &line );

// mcp_build.cpp — shared by the server file's request tools.
// The get_player result object, as JSON text.
std::string player_json( RepGameState &state );
// Word-wraps `text` and sends it as [AI] chat (wire chat in multiplayer,
// a local CHAT_KIND_AI line in single-player), counting lines against the
// current group's 20-line cap. Returns the result object as JSON.
std::string say_send( RepGameState &state, const std::string &text );

// mcp_build.cpp — the tool implementations. `call_tool` fills `result` and
// returns true when the call completes now; write tools register a
// McpPendingCall and return false (mcp::tick verifies + replies later).
// `err` is a plain message; callers wrap it in {"error":...}.
bool call_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id,
                std::string &result_json, std::string &err );
// Post-drain check for deferred calls; fills result_json/err and returns
// true when this call is done (removes nothing — mcp::tick erases it).
bool verify_pending_call( RepGameState &state, McpPendingCall &call, std::string &result_json, std::string &err );
// Give back the survival items a pending write reserved at schedule
// time — called from verify and wherever a call is dropped unverified.
void release_reservations( RepGameState &state, McpPendingCall &call );
// The undo path shared by the `undo` tool and /ai undo (chat_report
// routes the verified result into local chat instead of the socket).
// False with `err` set when there's nothing to undo.
bool undo( RepGameState &state, const std::string &args_json, int gen, long long sock_id, bool chat_report, std::string &err );

// mcp_build.cpp — undo-group plumbing shared with the request loop.
// The group writes land in: the active request's group, else the
// implicit direct group (opened lazily).
McpUndoGroup *group_for_writes( RepGameState &state );
// Open the request's undo group (id == request id), closing the direct
// group; nullptr when the cap evicted it (impossible in practice).
McpUndoGroup *open_request_group( RepGameState &state, const McpRequest &req );
// Seal a group (closed); a sealed group keeps its cells for undo.
void close_group( RepGameState &state, int group_id );

} // namespace mcp
