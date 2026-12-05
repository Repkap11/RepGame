// The game side of the MCP attach server (docs/mcp.md): mcp::tick drains
// the listener's inbox on the main thread, dispatches tools/call (read
// and write tools in mcp_build.cpp; the attach loop — next_request,
// finish_request — here), and replies to deferred write calls once the
// block-update drain that applied them has run. Also the /mcp
// status/config helpers — the SDL clipboard call lives here because
// chat_commands.cpp must build on every platform.

#include "mcp_internal.hpp"

#include "common/mcp/mcp.hpp"
#include "common/mcp/mcp_tools.hpp"

#if defined( REPGAME_MCP )

#include "common/game/game_state.hpp"
#include "common/constants_sim.hpp"
#include "common/utils/env_config.hpp"
#include "common/Logging.hpp"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <SDL3/SDL.h>

#include <nlohmann/json.hpp>
using nlohmann::json;

void mcp::send_reply( RepGameState &state, int gen, long long sock_id, const std::string &body_json ) {
    if ( sock_id == 0 ) {
        return;
    }
    // body_json is {"result":...} or {"error":...}; splice the id in.
    std::string line = "{\"id\":" + std::to_string( sock_id ) + "," + body_json.substr( 1 );
    if ( state.mcp.transport == nullptr ) {
        state.mcp.test_outbox.push_back( std::move( line ) );
        return;
    }
    mcp::transport_push_outbox( state.mcp.transport, gen, line );
}

static void reply_result( RepGameState &state, int gen, long long sock_id, const json &result ) {
    mcp::send_reply( state, gen, sock_id, json{ { "result", result } }.dump( ) );
}
static void reply_error( RepGameState &state, int gen, long long sock_id, const std::string &err ) {
    mcp::send_reply( state, gen, sock_id, json{ { "error", err } }.dump( ) );
}

// --- the request loop -------------------------------------------------------

// Close the active request (its group seals) without a reply side
// effect — next_request's implicit finish and /ai stop both use it.
static void finish_active_request( RepGameState &state ) {
    if ( state.mcp.active_request_id == 0 ) {
        return;
    }
    mcp::close_group( state, state.mcp.active_request_id );
    state.mcp.active_request_id = 0;
    state.mcp.active_prompt.clear( );
}

// Pop the next queued prompt into the active slot and answer `sock_id`.
// Returns false when the queue is empty.
static bool start_next_request( RepGameState &state, int gen, long long sock_id ) {
    if ( state.mcp.request_queue.empty( ) ) {
        return false;
    }
    const McpRequest req = state.mcp.request_queue.front( );
    state.mcp.request_queue.pop_front( );
    mcp::open_request_group( state, req );
    state.mcp.active_request_id = req.id;
    state.mcp.active_prompt = req.prompt;
    const json player = json::parse( mcp::player_json( state ) );
    reply_result( state, gen, sock_id,
                  json{ { "request_id", req.id }, { "prompt", req.prompt }, { "player", player } } );
    return true;
}

// next_request {timeout_s<=55, default 25}: an active request is
// implicitly finished first; then a queued prompt answers immediately
// (clearing /ai stop's edit refusal), else the call parks until the
// deadline. One parked waiter at a time — a second call answers the
// first with {request:null}.
static bool tool_next_request( RepGameState &state, const json &args, int gen, long long sock_id ) {
    if ( state.mcp.waiter.sock_id != 0 ) {
        reply_result( state, state.mcp.waiter.gen, state.mcp.waiter.sock_id, json{ { "request", nullptr } } );
        state.mcp.waiter = McpWaiter{ };
    }
    finish_active_request( state );
    state.mcp.edits_cancelled = false;
    if ( start_next_request( state, gen, sock_id ) ) {
        return true;
    }
    double timeout = args.value( "timeout_s", 25.0 );
    if ( timeout < 0 ) {
        timeout = 0;
    }
    if ( timeout > 55.0 ) {
        timeout = 55.0;
    }
    if ( timeout <= 0.0 ) {
        reply_result( state, gen, sock_id, json{ { "request", nullptr } } );
        return true;
    }
    state.mcp.waiter = McpWaiter{ sock_id, gen, state.tick_number + static_cast<long>( timeout * UPS_RATE ) };
    return false; // parked — mcp::tick replies when a prompt lands or the deadline passes
}

// finish_request {request_id, summary}: says the summary (counted on the
// group's say cap), seals the group, HUD goes back to idle.
static bool tool_finish_request( RepGameState &state, const json &args, int gen, long long sock_id ) {
    const int req_id = args.value( "request_id", 0 );
    if ( req_id == 0 || req_id != state.mcp.active_request_id ) {
        reply_error( state, gen, sock_id, "no active request with id " + std::to_string( req_id ) );
        return true;
    }
    mcp::say_send( state, args.value( "summary", "" ) );
    finish_active_request( state );
    reply_result( state, gen, sock_id, json{ { "ok", true } } );
    return true;
}

// Dispatch for the attach-loop tools — socket lines route here from
// handle_line; tests drive it directly.
bool mcp::request_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id ) {
    json args;
    try {
        args = json::parse( args_json.empty( ) ? "{}" : args_json );
    } catch ( ... ) {
        reply_error( state, gen, sock_id, "bad args JSON" );
        return true;
    }
    if ( tool == "next_request" ) {
        return tool_next_request( state, args, gen, sock_id );
    }
    if ( tool == "finish_request" ) {
        return tool_finish_request( state, args, gen, sock_id );
    }
    reply_error( state, gen, sock_id, "unknown tool " + tool );
    return true;
}

// A parked waiter or a queued prompt just got something to do — answer
// it (also the /ai command's wake point).
static void waiter_progress( RepGameState &state ) {
    if ( state.mcp.waiter.sock_id == 0 ) {
        return;
    }
    if ( !state.mcp.request_queue.empty( ) ) {
        const long long sid = state.mcp.waiter.sock_id;
        const int gen = state.mcp.waiter.gen;
        state.mcp.waiter = McpWaiter{ };
        start_next_request( state, gen, sid );
        return;
    }
    if ( state.tick_number >= state.mcp.waiter.deadline_tick ) {
        reply_result( state, state.mcp.waiter.gen, state.mcp.waiter.sock_id, json{ { "request", nullptr } } );
        state.mcp.waiter = McpWaiter{ };
    }
}

// The shim generation changed (a new shim replaced the old, or the old
// one disconnected): the session resets — agent name, the parked waiter
// and the reply routing of anything the old generation was owed. The
// request queue and journals survive (deferred writes still verify).
static void retire_generation( RepGameState &state, int gen ) {
    state.mcp.gen = gen;
    state.mcp.client_name.clear( );
    state.mcp.client_version.clear( );
    if ( state.mcp.waiter.sock_id != 0 && state.mcp.waiter.gen != gen ) {
        // The old waiter's reply never reaches the dead shim.
        state.mcp.waiter = McpWaiter{ };
    }
    for ( McpPendingCall &call : state.mcp.pending_calls ) {
        if ( call.gen != gen ) {
            call.no_reply = true;
        }
    }
}

static void handle_line( RepGameState &state, int gen, const std::string &line ) {
    if ( gen != state.mcp.gen ) {
        retire_generation( state, gen );
    }
    json msg;
    try {
        msg = json::parse( line );
    } catch ( ... ) {
        return; // a malformed line is dropped — no id to answer to
    }
    if ( msg.contains( "closed" ) ) {
        // The listener's disconnect notice: the agent went away.
        retire_generation( state, -1 );
        return;
    }
    if ( msg.contains( "hello" ) ) {
        // {"hello":{clientInfo:{name,version}}} — the shim announces the
        // agent so /mcp status can name it.
        const json &h = msg[ "hello" ];
        const json &info = h.contains( "clientInfo" ) ? h[ "clientInfo" ] : h;
        state.mcp.client_name = info.value( "name", "" );
        state.mcp.client_version = info.value( "version", "" );
        return;
    }
    if ( msg.contains( "cancel" ) ) {
        // {"cancel":sock_id} — the client cancelled a call. Only a parked
        // next_request honours it (answered {request:null}); in-flight
        // writes can't be un-scheduled and are ignored.
        const long long cid = msg.value( "cancel", 0LL );
        if ( state.mcp.waiter.sock_id == cid && state.mcp.waiter.gen == gen ) {
            reply_result( state, gen, cid, json{ { "request", nullptr } } );
            state.mcp.waiter = McpWaiter{ };
        }
        return;
    }
    if ( !msg.contains( "id" ) || !msg.contains( "tool" ) ) {
        return;
    }
    const long long sock_id = msg.value( "id", 0LL );
    const std::string tool = msg.value( "tool", "" );
    const json args = msg.contains( "args" ) ? msg[ "args" ] : json::object( );
    if ( mcp_tools::find( tool.c_str( ) ) == nullptr ) {
        reply_error( state, gen, sock_id, "unknown tool " + tool );
        return;
    }
    // The attach loop lives here (it replies through send_reply); the
    // other tools go through mcp_build's dispatch.
    if ( tool == "next_request" || tool == "finish_request" ) {
        mcp::request_tool( state, tool, args.dump( ), gen, sock_id );
        return;
    }
    std::string result_json, err;
    if ( mcp::call_tool( state, tool, args.dump( ), gen, sock_id, result_json, err ) ) {
        if ( err.empty( ) ) {
            reply_result( state, gen, sock_id, json::parse( result_json ) );
        } else {
            reply_error( state, gen, sock_id, err );
        }
    }
    // else: call_tool registered a McpPendingCall — the reply goes out
    // after the drain (see below).
}

// The /ai command and friend: queue a prompt (max 8) and wake the parked
// waiter. `err` gets the no-agent message.
bool mcp::queue_prompt( RepGameState &state, const std::string &prompt, std::string *err ) {
    if ( state.mcp.client_name.empty( ) ) {
        *err = "no agent attached — start one with the config from /mcp config";
        return false;
    }
    if ( state.mcp.request_queue.size( ) >= 8 ) {
        *err = "request queue is full (8)";
        return false;
    }
    state.mcp.request_queue.push_back( McpRequest{ state.mcp.next_request_id++, prompt } );
    waiter_progress( state );
    return true;
}

void mcp::stop_request( RepGameState &state ) {
    finish_active_request( state );
    state.mcp.edits_cancelled = true;
    state.mcp.request_queue.clear( );
}

void mcp::undo_latest( RepGameState &state ) {
    std::string err;
    if ( !mcp::undo( state, "{}", 0, 0, true, err ) ) {
        state.chat.push( CHAT_KIND_ERROR, "", "", "AI undo: " + err, state.tick_number );
    }
}

void mcp::tick( RepGameState &state ) {
    McpTransport *t = state.mcp.transport;
    if ( t == nullptr ) {
        // Dropped unverified: hand their item reservations back.
        for ( McpPendingCall &call : state.mcp.pending_calls ) {
            release_reservations( state, call );
        }
        state.mcp.pending_calls.clear( );
        return;
    }
    std::deque<std::pair<int, std::string>> lines;
    transport_pop_inbox( t, lines );
    for ( const auto &entry : lines ) {
        handle_line( state, entry.first, entry.second );
    }
    waiter_progress( state );
    // Deferred write calls verify once the drain following their schedule
    // tick has run (delay-0 events land in the next drain). Replies to a
    // dead generation are skipped — the writes still verify + journal.
    for ( auto it = state.mcp.pending_calls.begin( ); it != state.mcp.pending_calls.end( ); ) {
        if ( state.tick_number <= it->scheduled_tick ) {
            ++it;
            continue;
        }
        const long long sock_id = it->sock_id;
        const int gen = it->gen;
        const bool no_reply = it->no_reply || it->chat_report;
        std::string result_json, err;
        verify_pending_call( state, *it, result_json, err );
        const bool chat = it->chat_report;
        it = state.mcp.pending_calls.erase( it );
        if ( chat ) {
            // /ai undo reports into the local chat log as a summary, not
            // the raw result JSON.
            std::string text;
            if ( !err.empty( ) ) {
                text = err;
            } else {
                const json r = json::parse( result_json );
                text = "restored " + std::to_string( r.value( "placed", 0 ) ) + ", skipped " + std::to_string( r.value( "skipped", 0 ) );
                if ( r.value( "unloaded", 0 ) > 0 ) {
                    text += ", unloaded " + std::to_string( r.value( "unloaded", 0 ) );
                }
            }
            state.chat.push( CHAT_KIND_INFO, "", "", "AI undo: " + text, state.tick_number );
        } else if ( !no_reply ) {
            if ( err.empty( ) ) {
                reply_result( state, gen, sock_id, json::parse( result_json ) );
            } else {
                reply_error( state, gen, sock_id, err );
            }
        }
    }
}

std::string mcp::status_text( const RepGameState &state ) {
    if ( state.mcp.transport == nullptr ) {
        return "MCP off — /mcp on to start the agent socket (default " + socket_path( ) + ")";
    }
    std::string s = "MCP on " + state.mcp.socket_path;
    if ( state.mcp.client_name.empty( ) ) {
        s += " — waiting for agent";
    } else {
        s += " — agent " + state.mcp.client_name;
        if ( !state.mcp.client_version.empty( ) ) {
            s += " " + state.mcp.client_version;
        }
        if ( state.mcp.waiter.sock_id != 0 ) {
            s += " (listening)";
        }
    }
    if ( state.mcp.active_request_id != 0 ) {
        s += " — request " + std::to_string( state.mcp.active_request_id ) + " active";
    }
    if ( !state.mcp.request_queue.empty( ) ) {
        char buf[ 64 ];
        snprintf( buf, sizeof( buf ), ", %zu request(s) queued", state.mcp.request_queue.size( ) );
        s += buf;
    }
    if ( !state.mcp.pending_calls.empty( ) ) {
        char buf[ 64 ];
        snprintf( buf, sizeof( buf ), ", %zu write(s) pending", state.mcp.pending_calls.size( ) );
        s += buf;
    }
    return s;
}

// The HUD badge line while the socket is on ("" = draw nothing):
// waiting/ready/working/not-listening per docs/mcp.md.
std::string mcp::hud_text( const RepGameState &state ) {
    if ( state.mcp.transport == nullptr ) {
        return "";
    }
    if ( state.mcp.client_name.empty( ) ) {
        return "MCP: waiting for agent";
    }
    const std::string who = state.mcp.client_name;
    if ( state.mcp.active_request_id != 0 ) {
        std::string prompt = state.mcp.active_prompt;
        if ( prompt.size( ) > 40 ) {
            prompt = prompt.substr( 0, 40 ) + "...";
        }
        return "AI: " + who + " - working: " + prompt;
    }
    if ( !state.mcp.request_queue.empty( ) && state.mcp.waiter.sock_id == 0 ) {
        return "AI: " + who + " - not listening (" + std::to_string( state.mcp.request_queue.size( ) ) + " queued)";
    }
    return "AI: " + who + " - ready";
}

std::string mcp::config_snippet( ) {
    std::string exe;
    const char *appimage = env_get( "APPIMAGE" );
    if ( appimage != nullptr && appimage[ 0 ] != '\0' ) {
        exe = appimage;
    } else {
        char buf[ PATH_MAX ];
        const ssize_t n = readlink( "/proc/self/exe", buf, sizeof( buf ) - 1 );
        if ( n > 0 ) {
            buf[ n ] = '\0';
            exe = buf;
        }
    }
    // Inside an AppImage /proc/self/exe points into the temporary mount —
    // $APPIMAGE is the path the user actually has.
    json server{ { "command", exe }, { "args", json::array( { "--mcp" } ) } };
    const char *sock = env_get( "REPGAME_MCP_SOCKET" );
    if ( sock != nullptr && sock[ 0 ] != '\0' ) {
        server[ "env" ] = { { "REPGAME_MCP_SOCKET", sock } };
    }
    const std::string snippet = json{ { "mcpServers", { { "repgame", server } } } }.dump( );
    SDL_SetClipboardText( snippet.c_str( ) );
    return "MCP config (copied to clipboard): " + snippet;
}

#else // !REPGAME_MCP

#include "common/game/game_state.hpp"

void mcp::tick( RepGameState & ) {
}
bool mcp::queue_prompt( RepGameState &, const std::string &, std::string *err ) {
    *err = "MCP is only available on the Linux client";
    return false;
}
void mcp::stop_request( RepGameState & ) {
}
void mcp::undo_latest( RepGameState & ) {
}
std::string mcp::status_text( const RepGameState & ) {
    return "MCP is only available on the Linux client";
}
std::string mcp::hud_text( const RepGameState & ) {
    return "";
}
std::string mcp::config_snippet( ) {
    return "MCP is only available on the Linux client";
}

#endif // REPGAME_MCP
