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
#include "common/chat.hpp" // chat_wrap for hud_badge_rows (below the guard)

#if defined( REPGAME_MCP )

#include "common/game/game_state.hpp"
#include "common/constants_sim.hpp"
#include "common/utils/env_config.hpp"
#include "common/Logging.hpp"

#include <ctype.h>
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
    state.mcp.activity.clear( );
    state.mcp.status_text.clear( );
}

// The green "done" badge after a request closes: `summary` becomes
// "AI done: <summary>" (or bare "AI done" when empty — the implicit
// finish), held for ~10s.
static void set_done( RepGameState &state, const std::string &summary ) {
    std::string s = summary;
    if ( s.size( ) > 200 ) {
        s = s.substr( 0, 200 );
    }
    state.mcp.done_text = s.empty( ) ? "AI done" : "AI done: " + s;
    state.mcp.done_warn = false;
    state.mcp.done_until_tick = state.tick_number + 10 * UPS_RATE;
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
    state.mcp.active_start_tick = state.tick_number;
    state.mcp.activity.clear( );
    state.mcp.status_text.clear( );
    state.mcp.done_text.clear( );
    state.mcp.done_warn = false;
    state.mcp.done_until_tick = 0;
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
        state.mcp.waiter_last_tick = state.tick_number;
    }
    // Calling next_request while a request is active implicitly finishes
    // it — the badge drops to a bare "done".
    const bool was_active = state.mcp.active_request_id != 0;
    finish_active_request( state );
    if ( was_active ) {
        set_done( state, "" );
    }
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
    state.mcp.waiter_last_tick = state.tick_number;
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
    const std::string summary = args.value( "summary", "" );
    mcp::say_send( state, summary );
    finish_active_request( state );
    set_done( state, summary );
    reply_result( state, gen, sock_id, json{ { "ok", true } } );
    return true;
}

// status {text}: the agent's own progress line on HUD badge line 2 —
// it wraps in the HUD; the 200-char cap only stops a runaway agent from
// flooding it. Requires an active request.
static bool tool_status( RepGameState &state, const json &args, int gen, long long sock_id ) {
    if ( state.mcp.active_request_id == 0 ) {
        reply_error( state, gen, sock_id, "no active request" );
        return true;
    }
    std::string text = args.value( "text", "" );
    if ( text.size( ) > 200 ) {
        text = text.substr( 0, 200 );
    }
    state.mcp.status_text = text;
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
    if ( tool == "status" ) {
        return tool_status( state, args, gen, sock_id );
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
        state.mcp.waiter_last_tick = state.tick_number;
        start_next_request( state, gen, sid );
        return;
    }
    if ( state.tick_number >= state.mcp.waiter.deadline_tick ) {
        reply_result( state, state.mcp.waiter.gen, state.mcp.waiter.sock_id, json{ { "request", nullptr } } );
        state.mcp.waiter = McpWaiter{ };
        state.mcp.waiter_last_tick = state.tick_number;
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
    state.mcp.chat_bridge = false;
    // A bridge agent's mob-suppression dies with its generation.
    state.world.mobs.set_bridge_mode( false );
    if ( state.mcp.waiter.sock_id != 0 && state.mcp.waiter.gen != gen ) {
        // The old waiter's reply never reaches the dead shim.
        state.mcp.waiter = McpWaiter{ };
        state.mcp.waiter_last_tick = state.tick_number;
    }
    for ( McpPendingCall &call : state.mcp.pending_calls ) {
        if ( call.gen != gen ) {
            call.no_reply = true;
        }
    }
    // Ephemeral external mirrors belong to the dead shim generation.
    for ( const auto &pair : state.mcp.synced_mobs ) {
        state.world.mobs.remove_remote( pair.second.uid );
    }
    state.mcp.synced_mobs.clear( );
    for ( const auto &pair : state.mcp.synced_items ) {
        state.world.items.remove_remote( pair.second.id );
    }
    state.mcp.synced_items.clear( );
    for ( const auto &pair : state.mcp.synced_arrows ) {
        state.world.arrows.remove_remote( pair.second.id );
    }
    state.mcp.synced_arrows.clear( );
    for ( const glm::ivec3 &pos : state.mcp.synced_containers ) {
        ChestContents empty;
        state.world.set_chest_contents( pos, empty );
    }
    state.mcp.synced_containers.clear( );
    if ( state.mcp.stashed_inventory.present ) {
        // An external inventory mirror hands the player's real contents
        // back (they were never the agent's to keep).
        for ( int i = 0; i < HOTBAR_WIDTH * HOTBAR_HEIGHT; i++ ) {
            state.hotbar.setSlotContents( i, state.mcp.stashed_inventory.hotbar[ i ] );
        }
        InventorySlot *survival = state.survival_inventory.getSlotsMut( );
        for ( int i = 0; i < SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT; i++ ) {
            survival[ i ] = state.mcp.stashed_inventory.survival[ i ];
            state.survival_inventory.inventory_renderer.changeSlotItem( i, survival[ i ] );
        }
        memcpy( state.armor, state.mcp.stashed_inventory.armor, sizeof( state.armor ) );
        state.mcp.stashed_inventory.present = false;
    }
}

// The HUD badge's automatic activity line: one phrase per tool so the
// player sees what the agent is doing without the agent cooperating.
static std::string describe_call( const std::string &tool, const json &args ) {
    auto box_dims = []( const json &a, int &w, int &h, int &d ) {
        w = abs( a.value( "x2", 0 ) - a.value( "x1", 0 ) ) + 1;
        h = abs( a.value( "y2", 0 ) - a.value( "y1", 0 ) ) + 1;
        d = abs( a.value( "z2", 0 ) - a.value( "z1", 0 ) ) + 1;
    };
    char buf[ 128 ];
    if ( tool == "get_player" ) {
        return "checking your position";
    }
    if ( tool == "get_blocks" ) {
        int w, h, d;
        box_dims( args, w, h, d );
        snprintf( buf, sizeof( buf ), "reading blocks %dx%dx%d", w, h, d );
        return buf;
    }
    if ( tool == "get_natural_blocks" ) {
        int w, h, d;
        box_dims( args, w, h, d );
        snprintf( buf, sizeof( buf ), "reading natural terrain %dx%dx%d", w, h, d );
        return buf;
    }
    if ( tool == "get_heights" ) {
        int w = abs( args.value( "x2", 0 ) - args.value( "x1", 0 ) ) + 1;
        int d = abs( args.value( "z2", 0 ) - args.value( "z1", 0 ) ) + 1;
        snprintf( buf, sizeof( buf ), "checking terrain %dx%d", w, d );
        return buf;
    }
    if ( tool == "list_blocks" ) {
        const std::string filter = args.value( "filter", "" );
        return "looking up blocks" + ( filter.empty( ) ? std::string( ) : ": " + filter );
    }
    if ( tool == "place_blocks" ) {
        const size_t n = args.contains( "blocks" ) && args[ "blocks" ].is_array( ) ? args[ "blocks" ].size( ) : 0;
        snprintf( buf, sizeof( buf ), "placing %zu blocks", n );
        return buf;
    }
    if ( tool == "fill" ) {
        int w, h, d;
        box_dims( args, w, h, d );
        std::string block = args.value( "block", "" );
        for ( char &c : block ) {
            c = static_cast<char>( tolower( c ) );
        }
        if ( block == "air" ) {
            snprintf( buf, sizeof( buf ), "clearing %dx%dx%d", w, h, d );
        } else {
            snprintf( buf, sizeof( buf ), "filling %dx%dx%d %s", w, h, d, block.c_str( ) );
        }
        std::string s = buf;
        if ( args.value( "hollow", false ) ) {
            s += " (hollow)";
        }
        return s;
    }
    if ( tool == "undo" ) {
        return "undoing";
    }
    if ( tool == "teleport" ) {
        return "teleporting you";
    }
    if ( tool == "sync_mobs" ) {
        const size_t n = args.contains( "mobs" ) && args[ "mobs" ].is_array( ) ? args[ "mobs" ].size( ) : 0;
        snprintf( buf, sizeof( buf ), "syncing %zu entities", n );
        return buf;
    }
    if ( tool == "sync_player_inventory" ) {
        return "syncing your inventory";
    }
    if ( tool == "say" ) {
        return "talking";
    }
    if ( tool == "chat" ) {
        return "relaying chat";
    }
    return "";
}

void mcp::handle_line( RepGameState &state, int gen, const std::string &line ) {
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
        // The 2009scape bridge owns the mob population while attached —
        // natural spawning stops (and live locals are culled) since its
        // mobs only arrive through sync_mobs — and it gets the player's
        // chat lines mirrored as {"event":"chat"} socket lines.
        const bool bridge = state.mcp.client_name == "2009scape-bridge";
        state.world.mobs.set_bridge_mode( bridge );
        state.mcp.chat_bridge = bridge;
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
            state.mcp.waiter_last_tick = state.tick_number;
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
    if ( tool == "next_request" || tool == "finish_request" || tool == "status" ) {
        mcp::request_tool( state, tool, args.dump( ), gen, sock_id );
        return;
    }
    // Every other call updates the badge's automatic activity line while
    // a request is running.
    if ( state.mcp.active_request_id != 0 ) {
        state.mcp.activity = describe_call( tool, args );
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
    state.mcp.done_text = "AI stopped by player";
    state.mcp.done_warn = true;
    state.mcp.done_until_tick = state.tick_number + 10 * UPS_RATE;
}

// chat_submit mirror: while the attached agent is the 2009scape bridge,
// push the player's submitted line as an unsolicited {"event":"chat"}
// line — the bridge relays it into the other game's chat (or runs it as
// a ::command there).
void mcp::chat_submitted( RepGameState &state, const std::string &text ) {
    if ( !state.mcp.chat_bridge ) {
        return;
    }
    const std::string line =
        json{ { "event", "chat" }, { "name", state.player_name }, { "text", text } }.dump( );
    if ( state.mcp.transport == nullptr ) {
        state.mcp.test_outbox.push_back( std::move( line ) );
        return;
    }
    transport_push_outbox( state.mcp.transport, state.mcp.gen, line );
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

// The HUD badge while the socket is on (line1 "" = draw nothing) —
// not-connected/working/not-listening/done/waiting states per
// docs/mcp.md. Line 2 is the live "> status (activity)" detail, only
// while a request runs.
mcp::HudBadge mcp::hud_badge( const RepGameState &state ) {
    HudBadge b;
    if ( state.mcp.transport == nullptr ) {
        return b;
    }
    if ( state.mcp.client_name.empty( ) ) {
        b.line1 = "AI: not connected - set up an agent with /mcp config";
        return b; // tone stays Off
    }
    if ( state.mcp.active_request_id != 0 ) {
        const std::string prompt = state.mcp.active_prompt;
        long elapsed = state.tick_number - state.mcp.active_start_tick;
        if ( elapsed < 0 ) {
            elapsed = 0;
        }
        const long secs = elapsed / UPS_RATE;
        char clock_buf[ 32 ];
        snprintf( clock_buf, sizeof( clock_buf ), "%ld:%02ld", secs / 60, secs % 60 );
        b.line1 = "AI working (" + std::string( clock_buf ) + "): " + prompt;
        b.tone = HudTone::Working;
        if ( !state.mcp.status_text.empty( ) && !state.mcp.activity.empty( ) ) {
            b.line2 = "> " + state.mcp.status_text + " (" + state.mcp.activity + ")";
        } else if ( !state.mcp.status_text.empty( ) ) {
            b.line2 = "> " + state.mcp.status_text;
        } else if ( !state.mcp.activity.empty( ) ) {
            b.line2 = "> " + state.mcp.activity;
        }
        return b;
    }
    // "Listening" = a next_request is parked, or one was released within
    // the last ~3s — agents re-poll after each timeout, so the brief gap
    // must not flicker to Warn.
    const bool listening = state.mcp.waiter.sock_id != 0 ||
                           ( state.mcp.waiter_last_tick >= 0 &&
                             state.tick_number - state.mcp.waiter_last_tick < 3 * UPS_RATE );
    if ( !state.mcp.request_queue.empty( ) && !listening ) {
        const size_t n = state.mcp.request_queue.size( );
        b.line1 = "AI not listening - " + ( n == 1 ? std::string( "1 request queued" )
                                                 : std::to_string( n ) + " requests queued" );
        b.tone = HudTone::Warn;
        return b;
    }
    if ( state.tick_number < state.mcp.done_until_tick && !state.mcp.done_text.empty( ) ) {
        b.line1 = state.mcp.done_text;
        b.tone = state.mcp.done_warn ? HudTone::Warn : HudTone::Done;
        return b;
    }
    if ( listening ) {
        b.line1 = "AI: waiting for /ai";
        b.tone = HudTone::Ready;
    } else {
        b.line1 = "AI connected - not listening for /ai";
        b.tone = HudTone::Warn;
    }
    return b;
}

std::string mcp::config_snippet( const RepGameState &state ) {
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
    // Pin the shim to the game's socket — a client without
    // XDG_RUNTIME_DIR would otherwise land on the /tmp fallback.
    const std::string sock = state.mcp.socket_path.empty( ) ? socket_path( ) : state.mcp.socket_path;
    server[ "env" ] = { { "REPGAME_MCP_SOCKET", sock } };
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
void mcp::chat_submitted( RepGameState &, const std::string & ) {
}
void mcp::undo_latest( RepGameState & ) {
}
std::string mcp::status_text( const RepGameState & ) {
    return "MCP is only available on the Linux client";
}
mcp::HudBadge mcp::hud_badge( const RepGameState & ) {
    return HudBadge{ };
}
std::string mcp::config_snippet( const RepGameState & ) {
    return "MCP is only available on the Linux client";
}

#endif // REPGAME_MCP

// Wraps the badge's logical lines to the badge width and caps the row
// count — line1's rows first, then line2's (marked detail); a dropped
// tail ellipsizes the last kept row. Compiled on every platform: no
// game state.
std::vector<mcp::HudRow> mcp::hud_badge_rows( const HudBadge &badge, float max_w,
                                            const std::function<float( const std::string & )> &measure, int max_rows ) {
    std::vector<HudRow> rows;
    if ( !badge.line1.empty( ) ) {
        for ( std::string &w : chat_wrap( badge.line1, max_w, measure ) ) {
            rows.push_back( HudRow{ std::move( w ), false } );
        }
    }
    if ( !badge.line2.empty( ) ) {
        for ( std::string &w : chat_wrap( badge.line2, max_w, measure ) ) {
            rows.push_back( HudRow{ std::move( w ), true } );
        }
    }
    if ( static_cast<int>( rows.size( ) ) > max_rows ) {
        rows.resize( max_rows );
        std::string &tail = rows.back( ).text;
        while ( !tail.empty( ) && measure( tail + "..." ) > max_w ) {
            tail.pop_back( );
        }
        tail += "...";
    }
    return rows;
}
