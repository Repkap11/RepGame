// MCP tests (docs/mcp.md) — the shim's pure step core (in-flight calls,
// ping while parked, out-of-order replies, cancel, disconnect), the
// game-side write path (schedule -> drain -> verify, creative and
// survival), pair-block journaled undo, block_placement_rotation parity
// with the old getPlacedRotation buckets, the request loop
// (next_request/finish_request/stop) and say. Runs only on REPGAME_MCP
// builds; other platforms get the empty stub.

#include "test_util.hpp"

#if defined( REPGAME_MCP )

#include "common/mcp/mcp.hpp"
#include "common/mcp/mcp_shim.hpp"
#include "common/mcp/mcp_tools.hpp"
#include "common/dimension.hpp"
#include "common/chat.hpp"
#include "common/natural_terrain.hpp"
#include "common/external_content.hpp"

#include <chrono>
#include <sys/stat.h>
#include <unistd.h>

// For McpTransport — the HUD badge only draws while the socket is up, so
// the badge tests point state.mcp.transport at a real (fd-less) one and
// read its outbox.
#include "../mcp/mcp_internal.hpp"

#include <nlohmann/json.hpp>
using nlohmann::json;

// The game-side dispatch lives in mcp_build.cpp/mcp_server.cpp
// (mcp_internal.hpp); the test drives them directly rather than through
// a socket — replies land in gs.mcp.test_outbox.
namespace mcp {
bool call_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id,
                std::string &result_json, std::string &err );
bool verify_pending_call( RepGameState &state, McpPendingCall &call, std::string &result_json, std::string &err );
bool request_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id );
bool undo( RepGameState &state, const std::string &args_json, int gen, long long sock_id, bool chat_report, std::string &err );
} // namespace mcp

// Dispatch one tool call; a deferred write call gets game ticks of drain
// plus its post-drain verify. Returns the result/error as JSON.
static json mcp_call( RepGameState &gs, const char *tool, const char *args, long long sock_id = 1 ) {
    std::string result, err;
    if ( !mcp::call_tool( gs, tool, args, 1, sock_id, result, err ) ) {
        test_run_game_ticks( gs, 1 );
        test_run_game_ticks( gs, 1 );
        for ( auto &call : gs.mcp.pending_calls ) {
            mcp::verify_pending_call( gs, call, result, err );
        }
        gs.mcp.pending_calls.clear( );
    }
    if ( !err.empty( ) ) {
        return json{ { "error", err } };
    }
    return json::parse( result );
}

// Pull the last reply the request loop emitted (test_outbox lines are
// {"id":N,...}).
static json last_reply( const RepGameState &gs, long long sock_id ) {
    for ( auto it = gs.mcp.test_outbox.rbegin( ); it != gs.mcp.test_outbox.rend( ); ++it ) {
        const json line = json::parse( *it );
        if ( line.value( "id", -1LL ) == sock_id ) {
            return line;
        }
    }
    return json( );
}

// Count local chat lines of a kind.
static int chat_lines_of( const RepGameState &gs, ChatKind kind ) {
    int n = 0;
    for ( const ChatMessage &m : gs.chat.entries( ) ) {
        n += m.kind == kind;
    }
    return n;
}

int test_mcp( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto tool_call = []( const char *name, long long rpc_id ) {
        return std::string( "{\"id\":" ) + std::to_string( rpc_id ) +
               ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + name + "\",\"arguments\":{}}}";
    };

    // --- shim: version negotiation ---------------------------------------
    {
        mcp_shim::ShimState state;
        auto init_result = [ & ]( const char *version ) {
            const std::string line = std::string( "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"" ) +
                                     version + "\",\"clientInfo\":{\"name\":\"test\"}}}";
            const mcp_shim::Step s = mcp_shim::handle_input( line, state );
            return s.out_lines.empty( ) ? json( ) : json::parse( s.out_lines[ 0 ] );
        };
        check_bool( "shim init: supported version echoes",
                    init_result( "2024-11-05" )[ "result" ][ "protocolVersion" ] == "2024-11-05" );
        const json newest = init_result( "1999-01-01" );
        check_bool( "shim init: unknown version gets newest", newest[ "result" ][ "protocolVersion" ] == mcp_tools::PROTOCOL_VERSION );
        check_bool( "shim init: tools capability advertised", newest[ "result" ][ "capabilities" ].contains( "tools" ) );
        check_bool( "shim init: instructions present", newest[ "result" ].contains( "instructions" ) );
    }

    // --- shim: tools/list matches the compiled table -----------------------
    {
        mcp_shim::ShimState state;
        const mcp_shim::Step s = mcp_shim::handle_input( "{\"id\":2,\"method\":\"tools/list\"}", state );
        const json tools = json::parse( s.out_lines[ 0 ] )[ "result" ][ "tools" ];
        check_bool( "shim tools/list: count matches table", tools.size( ) == static_cast<size_t>( mcp_tools::TOOL_COUNT ) );
        bool all_named = true, has_place = false;
        for ( const json &t : tools ) {
            all_named &= mcp_tools::find( t.value( "name", "" ).c_str( ) ) != nullptr;
            has_place |= t.value( "name", "" ) == "place_blocks";
        }
        check_bool( "shim tools/list: every entry names a table tool", all_named && has_place );
    }

    // --- shim: unknown method + notifications -------------------------------
    {
        mcp_shim::ShimState state;
        const json resp = json::parse( mcp_shim::handle_input( "{\"id\":3,\"method\":\"bogus/method\"}", state ).out_lines[ 0 ] );
        check_bool( "shim: unknown method -> -32601", resp[ "error" ][ "code" ] == -32601 );
        check_bool( "shim: notifications get silence",
                    mcp_shim::handle_input( "{\"method\":\"notifications/initialized\"}", state ).out_lines.empty( ) );
        check_bool( "shim: ping answers {}",
                    json::parse( mcp_shim::handle_input( "{\"id\":4,\"method\":\"ping\"}", state ).out_lines[ 0 ] )[ "result" ].is_object( ) );
    }

    // --- shim: calls park on the socket, replies match by id -----------------
    {
        mcp_shim::ShimState state;
        state.sock_connected = true;
        // Two calls queue for the game; a ping between them is answered
        // immediately while both are in flight.
        mcp_shim::Step c1 = mcp_shim::handle_input( tool_call( "get_player", 10 ), state );
        mcp_shim::Step c2 = mcp_shim::handle_input( tool_call( "get_blocks", 11 ), state );
        check_bool( "shim: two calls both forwarded", c1.sock_lines.size( ) == 1 && c2.sock_lines.size( ) == 1 );
        const json s1 = json::parse( c1.sock_lines[ 0 ] ), s2 = json::parse( c2.sock_lines[ 0 ] );
        check_bool( "shim: sock ids increment", s1[ "id" ] == 1 && s2[ "id" ] == 2 && s1[ "tool" ] == "get_player" );
        const mcp_shim::Step p = mcp_shim::handle_input( "{\"id\":12,\"method\":\"ping\"}", state );
        check_bool( "shim: ping answered while calls in flight",
                    p.out_lines.size( ) == 1 && json::parse( p.out_lines[ 0 ] )[ "id" ] == 12 && state.in_flight.size( ) == 2 );
        // Replies arrive out of order — matched by sock id.
        mcp_shim::Step r2 = mcp_shim::handle_game_line( "{\"id\":2,\"result\":{\"b\":1}}", state );
        check_bool( "shim: out-of-order reply matched",
                    r2.out_lines.size( ) == 1 &&
                        json::parse( r2.out_lines[ 0 ] )[ "result" ][ "structuredContent" ][ "b" ] == 1 &&
                        json::parse( r2.out_lines[ 0 ] )[ "id" ] == 11 );
        mcp_shim::Step r1 = mcp_shim::handle_game_line( "{\"id\":1,\"result\":{\"a\":1}}", state );
        check_bool( "shim: second reply matched", r1.out_lines.size( ) == 1 && json::parse( r1.out_lines[ 0 ] )[ "id" ] == 10 );
        check_bool( "shim: unknown reply id dropped",
                    mcp_shim::handle_game_line( "{\"id\":99,\"result\":{}}", state ).out_lines.empty( ) );
        // A non-object result is wrapped so structuredContent stays an
        // object per the MCP spec.
        mcp_shim::Step c6 = mcp_shim::handle_input( tool_call( "list_blocks", 16 ), state );
        const long long arr_id = json::parse( c6.sock_lines[ 0 ] )[ "id" ];
        mcp_shim::Step ra = mcp_shim::handle_game_line(
            std::string( "{\"id\":" ) + std::to_string( arr_id ) + ",\"result\":[1,2]}", state );
        const json arr_reply = ra.out_lines.empty( ) ? json( ) : json::parse( ra.out_lines[ 0 ] )[ "result" ];
        check_bool( "shim: array result wrapped as {result:...}",
                    arr_reply[ "structuredContent" ].is_object( ) &&
                        arr_reply[ "structuredContent" ][ "result" ] == json::parse( "[1,2]" ) &&
                        arr_reply[ "content" ][ 0 ][ "text" ] == "[1,2]" );
        // Cancel: forwards {"cancel":sock_id} to the game, the late reply
        // is dropped without a protocol response.
        mcp_shim::Step c3 = mcp_shim::handle_input( tool_call( "next_request", 13 ), state );
        mcp_shim::Step cx = mcp_shim::handle_input( "{\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":13}}", state );
        check_bool( "shim: cancel forwards to the game",
                    cx.sock_lines.size( ) == 1 && json::parse( cx.sock_lines[ 0 ] )[ "cancel" ] == json::parse( c3.sock_lines[ 0 ] )[ "id" ] );
        const long long cid = json::parse( c3.sock_lines[ 0 ] )[ "id" ];
        check_bool( "shim: cancelled call's reply is dropped",
                    mcp_shim::handle_game_line( std::string( "{\"id\":" ) + std::to_string( cid ) + ",\"result\":{}}", state ).out_lines.empty( ) );
        // Disconnect fails every in-flight call with the isError result.
        mcp_shim::Step c4 = mcp_shim::handle_input( tool_call( "get_heights", 14 ), state );
        mcp_shim::Step d = mcp_shim::handle_disconnect( state );
        check_bool( "shim: disconnect fails in-flight calls",
                    d.out_lines.size( ) == 1 && json::parse( d.out_lines[ 0 ] )[ "result" ][ "isError" ] == true &&
                        json::parse( d.out_lines[ 0 ] )[ "result" ][ "content" ][ 0 ][ "text" ].get<std::string>( ).find( "/mcp on" ) != std::string::npos );
        // A call while disconnected queues for the socket; a failed
        // connect answers it with the same isError.
        state.sock_connected = false;
        mcp_shim::Step c5 = mcp_shim::handle_input( tool_call( "get_player", 15 ), state );
        check_bool( "shim: disconnected call wants connect", c5.want_connect && c5.sock_lines.size( ) == 1 );
        const std::string fail = mcp_shim::fail_sock_line( state, c5.sock_lines[ 0 ] );
        check_bool( "shim: failed connect -> isError",
                    json::parse( fail )[ "result" ][ "isError" ] == true && json::parse( fail )[ "id" ] == 15 );
        // The disconnect message names the socket it's dialing.
        const std::string msg = json::parse( fail )[ "result" ][ "content" ][ 0 ][ "text" ].get<std::string>( );
        check_bool( "shim: disconnect msg names socket + /mcp on",
                    msg.find( mcp::socket_path( ) ) != std::string::npos && msg.find( "/mcp on" ) != std::string::npos );
    }

    // --- socket_path: XDG-less boxes fall back to /run/user/<uid> --------
    {
        const char *env_sock = getenv( "REPGAME_MCP_SOCKET" );
        const char *env_xdg = getenv( "XDG_RUNTIME_DIR" );
        const std::string keep_sock = env_sock != nullptr ? env_sock : "";
        const std::string keep_xdg = env_xdg != nullptr ? env_xdg : "";
        unsetenv( "REPGAME_MCP_SOCKET" );
        unsetenv( "XDG_RUNTIME_DIR" );
        const std::string run_user = "/run/user/" + std::to_string( static_cast<long>( getuid( ) ) );
        struct stat st;
        const bool have_run_user = stat( run_user.c_str( ), &st ) == 0 && S_ISDIR( st.st_mode );
        check_bool( "sock: /run/user fallback when XDG unset",
                    !have_run_user || mcp::socket_path( ) == run_user + "/repgame-mcp.sock" );
        setenv( "REPGAME_MCP_SOCKET", "/tmp/repgame/test-sock.sock", 1 );
        check_bool( "sock: env override wins", mcp::socket_path( ) == "/tmp/repgame/test-sock.sock" );
        if ( keep_sock.empty( ) ) {
            unsetenv( "REPGAME_MCP_SOCKET" );
        } else {
            setenv( "REPGAME_MCP_SOCKET", keep_sock.c_str( ), 1 );
        }
        if ( !keep_xdg.empty( ) ) {
            setenv( "XDG_RUNTIME_DIR", keep_xdg.c_str( ), 1 );
        }
    }

    // --- block_placement_rotation parity ------------------------------------
    {
        const Block *stairs = block_definition_get_definition( OAK_STAIRS );
        const glm::ivec3 floor_mount( 0, 1, 0 );
        check_bool( "rot: stair yaw buckets",
                    block_placement_rotation( stairs, 10, 0, floor_mount, FACE_TOP, 0.5 ) == BLOCK_ROTATE_0 &&
                        block_placement_rotation( stairs, 100, 0, floor_mount, FACE_TOP, 0.5 ) == BLOCK_ROTATE_90 &&
                        block_placement_rotation( stairs, 200, 0, floor_mount, FACE_TOP, 0.5 ) == BLOCK_ROTATE_180 &&
                        block_placement_rotation( stairs, 300, 0, floor_mount, FACE_TOP, 0.5 ) == BLOCK_ROTATE_270 );
        check_bool( "rot: stair top bit on bottom face / upper side",
                    ( block_placement_rotation( stairs, 0, 0, floor_mount, FACE_BOTTOM, 0.5 ) & BLOCK_ROTATE_STAIRS_TOP ) != 0 &&
                        ( block_placement_rotation( stairs, 0, 0, glm::ivec3( 0, 0, -1 ), FACE_FRONT, 0.75 ) & BLOCK_ROTATE_STAIRS_TOP ) != 0 &&
                        ( block_placement_rotation( stairs, 0, 0, glm::ivec3( 0, 0, -1 ), FACE_FRONT, 0.25 ) & BLOCK_ROTATE_STAIRS_TOP ) == 0 );
        const Block *torch = block_definition_get_definition( TORCH );
        check_bool( "rot: torch side faces",
                    block_placement_rotation( torch, 0, 0, glm::ivec3( 1, 0, 0 ), FACE_RIGHT, 0.5 ) == 4 &&
                        block_placement_rotation( torch, 0, 0, glm::ivec3( 0, 0, 1 ), FACE_FRONT, 0.5 ) == 5 &&
                        block_placement_rotation( torch, 0, 0, glm::ivec3( -1, 0, 0 ), FACE_LEFT, 0.5 ) == 6 &&
                        block_placement_rotation( torch, 0, 0, glm::ivec3( 0, 0, -1 ), FACE_BACK, 0.5 ) == 7 &&
                        block_placement_rotation( torch, 0, 0, floor_mount, FACE_TOP, 0.5 ) == 0 );
        const Block *ladder = block_definition_get_definition( LADDER );
        const int lad_rot = block_placement_rotation( ladder, 200, 0, glm::ivec3( 0, 0, 1 ), FACE_FRONT, 0.5 );
        check_bool( "rot: ladder anchors to the clicked face", lad_rot >= 0 && lad_rot <= 3 );
    }

    // --- the write path ------------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 5.5, 12.0, 5.5 );
        gs.camera.eye_height = 1.5;
        gs.game_mode = GameMode_Creative;
        test_setup_world( gs.world );
        test_setup_inventories( gs );
        World &world = gs.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        world.set_loaded_block( glm::ivec3( 4, 10, 4 ), stone );
        world.set_loaded_block( glm::ivec3( 8, 9, 8 ), stone );  // door floor
        world.set_loaded_block( glm::ivec3( 20, 9, 20 ), stone ); // bed floor (foot + head supports)
        world.set_loaded_block( glm::ivec3( 21, 9, 20 ), stone );

        // Creative place_blocks: two cells land after the drain. In the
        // overworld band display y == world y (dim_display_block_y folds
        // bands to overworld-like ranges and overworld's offset is 0).
        const json place = mcp_call( gs, "place_blocks",
                                     "{\"blocks\":[{\"x\":4,\"y\":11,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":4,\"y\":12,\"z\":4,\"block\":\"dirt\"}]}" );
        check_bool( "place: two cells placed",
                    place[ "placed" ] == 2 && place[ "rejected" ] == 0 );
        check_bool( "place: cells actually written",
                    world.get_loaded_block( glm::ivec3( 4, 11, 4 ) ).id == STONE &&
                        world.get_loaded_block( glm::ivec3( 4, 12, 4 ) ).id == DIRT );
        // Placed cells are never listed — `cells` is the failure roster.
        check_bool( "place: placed cells not listed", place[ "cells" ].empty( ) && place[ "more" ] == 0 );
        // A non-AIR write over an occupied cell is refused by the
        // place-style call — the drain's verdict surfaces as "rejected".
        const json over = mcp_call( gs, "place_blocks",
                                    "{\"blocks\":[{\"x\":4,\"y\":10,\"z\":4,\"block\":\"dirt\"}]}" );
        check_bool( "place: write over occupied -> rejected",
                    over[ "rejected" ] == 1 && over[ "placed" ] == 0 &&
                        over[ "cells" ][ 0 ][ "status" ] == "rejected" );

        // A door writes both halves with the facing yaw — the event's own
        // rotation rewrite still verifies as placed (R4).
        const json door = mcp_call( gs, "place_blocks",
                                    "{\"blocks\":[{\"x\":8,\"y\":10,\"z\":8,\"block\":\"wooden_door\",\"facing\":\"east\"}]}" );
        check_bool( "door: lower placed", door[ "placed" ] == 1 );
        const BlockState lower = world.get_loaded_block( glm::ivec3( 8, 10, 8 ) );
        const BlockState upper = world.get_loaded_block( glm::ivec3( 8, 11, 8 ) );
        check_bool( "door: both halves + facing yaw",
                    lower.id == WOODEN_DOOR && upper.id == WOODEN_DOOR_UPPER && ( lower.rotation & 3 ) == BLOCK_ROTATE_90 );

        // A bed writes head + foot the same way.
        const json bed = mcp_call( gs, "place_blocks",
                                   "{\"blocks\":[{\"x\":20,\"y\":10,\"z\":20,\"block\":\"bed\",\"facing\":\"east\"}]}" );
        check_bool( "bed: placed", bed[ "placed" ] == 1 );
        check_bool( "bed: head landed", world.get_loaded_block( glm::ivec3( 21, 10, 20 ) ).id == BED_HEAD );

        // Unloaded cells report, never write.
        const json un = mcp_call( gs, "place_blocks",
                                  "{\"blocks\":[{\"x\":999999,\"y\":10,\"z\":999999,\"block\":\"stone\"}]}" );
        check_bool( "place: unloaded cell reported", un[ "unloaded" ] == 1 && un[ "placed" ] == 0 );

        // set_sparse: same sparse addressing as place_blocks but straight into
        // chunk storage — occupants are replaced outright (no air-clear
        // needed), state-equal cells count skipped, and the reply is immediate.
        const json sp = mcp_call( gs, "set_sparse",
                                 "{\"blocks\":[{\"x\":4,\"y\":10,\"z\":4,\"block\":\"dirt\"},"
                                 "{\"x\":4,\"y\":10,\"z\":4,\"block\":\"glowstone\"},"
                                 "{\"x\":4,\"y\":11,\"z\":4,\"block\":\"stone\"},"
                                 "{\"x\":5,\"y\":10,\"z\":5,\"block\":\"stone\",\"rotation\":1},"
                                 "{\"x\":4,\"y\":12,\"z\":4,\"block\":\"air\"},"
                                 "{\"x\":999999,\"y\":10,\"z\":999999,\"block\":\"stone\"}]}" );
        check_bool( "set_sparse: writes/skips/reports",
                    sp[ "written" ] == 4 && sp[ "skipped" ] == 1 && sp[ "unloaded" ] == 1 &&
                        sp[ "cells" ][ 0 ][ "status" ] == "unloaded" );
        check_bool( "set_sparse: cells applied in order",
                    world.get_loaded_block( glm::ivec3( 4, 10, 4 ) ).id == GLOWSTONE &&
                        world.get_loaded_block( glm::ivec3( 5, 10, 5 ) ).id == STONE &&
                        world.get_loaded_block( glm::ivec3( 4, 12, 4 ) ).id == AIR );
        check_bool( "set_sparse: raw rotation lands",
                    world.get_loaded_block( glm::ivec3( 5, 10, 5 ) ).rotation == 1 );
        gs.game_mode = GameMode_Survival;
        const json sp_denied = mcp_call( gs, "set_sparse", "{\"blocks\":[{\"x\":4,\"y\":10,\"z\":4,\"block\":\"dirt\"}]}" );
        check_bool( "set_sparse: creative only", sp_denied.contains( "error" ) );
        gs.game_mode = GameMode_Creative;

        // get_blocks: palette carries the names, y arrives in display frame.
        const json gb = mcp_call( gs, "get_blocks", "{\"x1\":4,\"y1\":10,\"z1\":4,\"x2\":8,\"y2\":11,\"z2\":8}" );
        bool saw_stone = false, saw_door = false;
        for ( const json &n : gb[ "palette" ] ) {
            const std::string s = n.get<std::string>( );
            saw_stone |= s == "STONE" || s == "stone";
            saw_door |= s == "WOODEN_DOOR" || s == "wooden_door";
        }
        check_bool( "get_blocks: palette names both", saw_stone && saw_door );
        check_bool( "get_blocks: unloaded box counts",
                    mcp_call( gs, "get_blocks", "{\"x1\":999999,\"y1\":0,\"z1\":999999,\"x2\":999999,\"y2\":1,\"z2\":999999}" )[ "unloaded" ] == 2 );

        // get_natural_blocks: the live chunk is freshly allocated (all
        // air) so natural ground reports every non-air natural cell as
        // changed. Box stays inside chunk (0,0,0) and below the surface.
        const char *nat_args = "{\"x1\":30,\"y1\":2,\"z1\":30,\"x2\":33,\"y2\":12,\"z2\":33}";
        const json nat = mcp_call( gs, "get_natural_blocks", nat_args );
        NaturalTerrain nt;
        bool nat_ok = !nat.contains( "error" ) && !nat[ "blocks" ].empty( ) && nat[ "unloaded" ] == 0;
        for ( const json &e : nat[ "blocks" ] ) {
            const glm::ivec3 p( e[ 0 ].get<int>( ), e[ 1 ].get<int>( ), e[ 2 ].get<int>( ) );
            const BlockState n = nt.get_block( p );
            const char *nname = block_definition_get_name( n.id );
            nat_ok &= nat[ "palette" ][ e[ 3 ].get<int>( ) ].get<std::string>( ) == ( nname != nullptr ? nname : "?" ) &&
                      e[ 4 ].get<int>( ) == n.rotation;
        }
        check_bool( "natural_blocks: entries match NaturalTerrain", nat_ok );
        check_bool( "natural_blocks: changed counts non-air natural cells",
                    nat[ "changed" ] == nat[ "blocks" ].size( ) );

        // Reset round-trip: change cells away from natural, let
        // changed_only list them, place the natural states back. Pick the
        // cells from NaturalTerrain: glowstone into natural air, air over
        // natural solid (place_blocks refuses solid-over-solid rewrites,
        // so the air cell must be where natural is solid and vice versa).
        glm::ivec3 air_cell( -1 ), solid_cell( -1 );
        for ( int x = 30; x <= 33 && ( air_cell.x < 0 || solid_cell.x < 0 ); x++ ) {
            for ( int y = 2; y <= 12 && ( air_cell.x < 0 || solid_cell.x < 0 ); y++ ) {
                for ( int z = 30; z <= 33 && ( air_cell.x < 0 || solid_cell.x < 0 ); z++ ) {
                    const glm::ivec3 p( x, y, z );
                    if ( nt.get_block( p ).id == AIR ) {
                        if ( air_cell.x < 0 ) {
                            air_cell = p;
                        }
                    } else if ( solid_cell.x < 0 ) {
                        solid_cell = p;
                    }
                }
            }
        }
        check_bool( "natural_blocks: box has air + solid cells", air_cell.x >= 0 && solid_cell.x >= 0 );
        if ( air_cell.x >= 0 ) {
            world.set_loaded_block( air_cell, { GLOWSTONE, 0, 0, GLOWSTONE, 0 } );
        }
        if ( solid_cell.x >= 0 ) {
            world.set_loaded_block( solid_cell, { AIR, 0, 0, AIR, 0 } );
        }
        const json co = mcp_call( gs, "get_natural_blocks",
                                  "{\"x1\":30,\"y1\":2,\"z1\":30,\"x2\":33,\"y2\":12,\"z2\":33,\"changed_only\":true}" );
        bool co_ok = co[ "unloaded" ] == 0;
        for ( const json &e : co[ "blocks" ] ) {
            const glm::ivec3 p( e[ 0 ].get<int>( ), e[ 1 ].get<int>( ), e[ 2 ].get<int>( ) );
            const BlockState n = nt.get_block( p );
            const char *nname = block_definition_get_name( n.id );
            co_ok &= co[ "palette" ][ e[ 3 ].get<int>( ) ].get<std::string>( ) == ( nname != nullptr ? nname : "?" );
        }
        check_bool( "natural_blocks: changed_only entries match natural", co_ok );
        json place_cells = json::array( );
        for ( const json &e : co[ "blocks" ] ) {
            place_cells.push_back( { { "x", e[ 0 ] }, { "y", e[ 1 ] }, { "z", e[ 2 ] },
                                     { "block", co[ "palette" ][ e[ 3 ].get<int>( ) ] }, { "rotation", e[ 4 ] } } );
        }
        const json reset = mcp_call( gs, "place_blocks", json{ { "blocks", place_cells } }.dump( ).c_str( ) );
        check_bool( "natural_blocks: reset places all listed cells",
                    reset[ "rejected" ] == 0 && reset[ "placed" ] == co[ "blocks" ].size( ) );
        bool live_ok = true;
        for ( const json &e : co[ "blocks" ] ) {
            const glm::ivec3 p( e[ 0 ].get<int>( ), e[ 1 ].get<int>( ), e[ 2 ].get<int>( ) );
            const BlockState n = nt.get_block( p );
            const BlockState l = world.get_loaded_block( p );
            live_ok &= l.id == n.id && l.rotation == n.rotation;
        }
        check_bool( "natural_blocks: cells equal natural after reset", live_ok );
        const json co2 = mcp_call( gs, "get_natural_blocks",
                                   "{\"x1\":30,\"y1\":2,\"z1\":30,\"x2\":33,\"y2\":12,\"z2\":33,\"changed_only\":true}" );
        check_bool( "natural_blocks: changed==0 after reset", co2[ "changed" ] == 0 );

        // Caps are hard errors: >32768 cells, >8 chunks (125 cells over a
        // 3x1x3 chunk grid).
        const json big = mcp_call( gs, "get_natural_blocks", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":32,\"y2\":31,\"z2\":32}" );
        check_bool( "natural_blocks: >32768 cells errors", big.contains( "error" ) );
        const json wide = mcp_call( gs, "get_natural_blocks", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":124,\"y2\":0,\"z2\":124}" );
        check_bool( "natural_blocks: >8 chunks errors",
                    wide.contains( "error" ) && wide[ "error" ].get<std::string>( ).find( "chunks" ) != std::string::npos );

        // Worst-case cost: a 32^3 box straddling 8 chunk corners (32768
        // cells, all chunks freshly generated). Timing goes to the log —
        // the assert is a generous ceiling so a pathological regression trips.
        {
            const auto t0 = std::chrono::steady_clock::now( );
            const json worst = mcp_call( gs, "get_natural_blocks",
                                         "{\"x1\":-16,\"y1\":-16,\"z1\":-16,\"x2\":15,\"y2\":15,\"z2\":15,\"changed_only\":true}" );
            const long long us = std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now( ) - t0 ).count( );
            pr_test( "  natural_blocks 8-chunk worst case: %lld us (%lld changed)", us, worst.value( "changed", -1LL ) );
            check_bool( "natural_blocks: 8-chunk box answers", !worst.contains( "error" ) );
        }

        // undo restores the batch cells and pair partners — and skips a
        // cell the player changed since.
        world.set_loaded_block( glm::ivec3( 4, 11, 4 ), { DIRT, 0, 0, DIRT, 0 } );
        mcp_call( gs, "undo", "{}" ); // newest group (the bed)
        check_bool( "undo: bed both cells restored",
                    world.get_loaded_block( glm::ivec3( 20, 10, 20 ) ).id == AIR &&
                        world.get_loaded_block( glm::ivec3( 21, 10, 20 ) ).id == AIR );
        mcp_call( gs, "undo", "{}" ); // the door
        check_bool( "undo: door both cells restored",
                    world.get_loaded_block( glm::ivec3( 8, 10, 8 ) ).id == AIR &&
                        world.get_loaded_block( glm::ivec3( 8, 11, 8 ) ).id == AIR );
        mcp_call( gs, "undo", "{}" ); // the stone/dirt batch
        check_bool( "undo: cells restored",
                    world.get_loaded_block( glm::ivec3( 4, 12, 4 ) ).id == AIR );
        check_bool( "undo: player-changed cell kept", world.get_loaded_block( glm::ivec3( 4, 11, 4 ) ).id == DIRT );

        // teleport is creative-gated and moves the feet.
        const json tp = mcp_call( gs, "teleport", "{\"x\":1.5,\"y\":24,\"z\":1.5}" );
        check_bool( "teleport: moved to display y", tp[ "ok" ] == true && dim_display_block_y( gs.camera.pos.y - gs.camera.eye_height ) >= 23 );

        // sync_player_health maps an authoritative hitpoints ratio onto the
        // 10-heart row: nearest half heart, never zero while the source lives.
        const json hp_half = mcp_call( gs, "sync_player_health", "{\"current\":5,\"max\":10}" );
        check_bool( "sync_player_health: half ratio", hp_half[ "ok" ] == true && hp_half[ "health" ] == 10.0f && gs.vitals.health == 10.0f );
        const json hp_low = mcp_call( gs, "sync_player_health", "{\"current\":1,\"max\":99}" );
        check_bool( "sync_player_health: positive minimum", hp_low[ "health" ] == 1.0f && gs.vitals.health == 1.0f );
        const json hp_zero = mcp_call( gs, "sync_player_health", "{\"current\":0,\"max\":99}" );
        check_bool( "sync_player_health: zero without death", hp_zero[ "health" ] == 0.0f && gs.vitals.health == 0.0f && !gs.vitals.dead );
        const json hp_bad = mcp_call( gs, "sync_player_health", "{\"current\":1,\"max\":0}" );
        check_bool( "sync_player_health: invalid max rejected", hp_bad.contains( "error" ) );
        gs.vitals.health = PLAYER_MAX_HEALTH;

        // sync_mobs mirrors a caller-keyed complete set into ephemeral remote
        // mobs, keeps stable keys across updates, and removes missing keys.
        const json sm = mcp_call( gs, "sync_mobs",
                                  "{\"mobs\":[{\"key\":\"cow:1\",\"type\":\"cow\",\"pos\":[10.5,11.0,10.5],\"yaw\":90,\"name\":\"Cow\"},"
                                  "{\"key\":\"npc:2\",\"type\":\"player\",\"pos\":[12.5,11.0,10.5],\"name\":\"Hans\",\"held\":\"iron_sword\","
                                  "\"armor\":[\"iron_helmet\",null,\"iron_leggings\",null],\"swinging\":true}]}" );
        check_bool( "sync_mobs: initial spawn counts", sm[ "spawned" ] == 2 && sm[ "updated" ] == 0 && sm[ "failed" ].empty( ) );
        check_bool( "sync_mobs: two remote mobs", gs.world.mobs.remote_count( ) == 2 );
        bool cow_named = false;
        bool cow_posed = false;
        bool player_cosmetics = false;
        for ( const auto &mob : gs.world.mobs.debug_mobs( ) ) {
            cow_named |= mob.type == MOB_COW && mob.remote_name == "Cow";
            cow_posed |= mob.type == MOB_COW && std::abs( mob.target.x - 10.5 ) < 0.001 && std::abs( mob.target.y - 11.0 ) < 0.001;
            player_cosmetics |= mob.type == MOB_PLAYER && mob.remote_name == "Hans" && mob.held_item == IRON_SWORD &&
                                mob.armor_items[ 0 ] == IRON_HELMET && mob.armor_items[ 1 ] == LAST_BLOCK_ID &&
                                mob.armor_items[ 2 ] == IRON_LEGGINGS && mob.swing.held;
        }
        check_bool( "sync_mobs: cow name and feet target", cow_named && cow_posed );
        check_bool( "sync_mobs: held armor and swing cosmetics", player_cosmetics );
        std::vector<MobRemoteNametag> tags;
        gs.world.mobs.fill_remote_nametags( 1.0f, tags );
        check_bool( "sync_mobs: nametags collected", tags.size( ) == 2 );
        const json sm_update = mcp_call( gs, "sync_mobs",
                                         "{\"mobs\":[{\"key\":\"cow:1\",\"type\":\"cow\",\"pos\":[14.5,11.0,10.5],\"yaw\":90,\"name\":\"Cow\"}]}" );
        check_bool( "sync_mobs: update plus removal", sm_update[ "spawned" ] == 0 && sm_update[ "updated" ] == 1 && sm_update[ "removed" ] == 1 &&
                                                        gs.world.mobs.remote_count( ) == 1 );
        const json sm_bad = mcp_call( gs, "sync_mobs",
                                      "{\"remove_missing\":false,\"mobs\":[{\"key\":\"bad\",\"type\":\"dragon\",\"pos\":[0,11,0]},"
                                      "{\"key\":\"pig:1\",\"type\":\"pig\",\"pos\":[8.5,11.0,8.5]}]}" );
        check_bool( "sync_mobs: unknown type fails only its entry",
                    sm_bad[ "spawned" ] == 1 && sm_bad[ "failed" ].size( ) == 1 && sm_bad[ "failed" ][ 0 ][ "reason" ] == "unknown_type" );
        const json sm_clear = mcp_call( gs, "sync_mobs", "{\"mobs\":[]}" );
        check_bool( "sync_mobs: empty set clears all", sm_clear[ "removed" ] == 2 && gs.world.mobs.remote_count( ) == 0 && gs.mcp.synced_mobs.empty( ) );

        // Interactable mirrors enter the crosshair raycast without becoming
        // locally damageable; get_player exposes their stable caller key.
        const json sm_click = mcp_call( gs, "sync_mobs",
                                        "{\"mobs\":[{\"key\":\"npc:9\",\"type\":\"cow\",\"pos\":[10.5,11.0,10.5],\"interactable\":true}]}" );
        check_bool( "sync_mobs: interactable spawn", sm_click[ "spawned" ] == 1 && sm_click[ "failed" ].empty( ) );
        gs.world.mobs.tick( gs.world, gs.camera.pos );
        double hit_dist = 0.0;
        const int hit_index = gs.world.mobs.resolve_target( glm::dvec3( 10.5, 11.7, 5.5 ), glm::dvec3( 0.0, 0.0, 1.0 ), 10.0, 99.0, &hit_dist );
        check_bool( "sync_mobs: interactable raycast target", hit_index >= 0 && gs.world.mobs.remote_interactable_at( hit_index ) );
        gs.block_selection.ray_origin = glm::dvec3( 10.5, 11.7, 5.5 );
        gs.block_selection.ray_dir = glm::dvec3( 0.0, 0.0, 1.0 );
        gs.block_selection.block_hit_dist = 99.0;
        RepGame::resolve_target_mob( gs, gs.block_selection.ray_origin );
        const json click_gp = mcp_call( gs, "get_player", "{}" );
        check_bool( "get_player: interactable target key", click_gp[ "target_mob" ].is_object( ) && click_gp[ "target_mob" ][ "key" ] == "npc:9" &&
                                                            click_gp[ "target_mob" ][ "interactable" ] == true );
        mcp_call( gs, "sync_mobs", "{\"mobs\":[]}" );

        // register_external_items creates session-scoped item vocabulary that
        // the ordinary item-name consumers can then use.
        const json reg = mcp_call( gs, "register_external_items",
                                   "{\"items\":[{\"key\":\"test:ectoplasm\",\"name\":\"ectoplasm\",\"icon\":\"quartz\",\"max_stack\":17}]}" );
        const ItemID ectoplasm = item_id_from_name( "ECTOPLASM" );
        check_bool( "register_external_items: registers usable item",
                    reg[ "registered" ].size( ) == 1 && reg[ "failed" ].empty( ) && ectoplasm >= EXTERNAL_ITEM_FIRST_ID &&
                        item_id_valid( ectoplasm ) && item_max_stack( ectoplasm ) == 17 && item_icon_texture( ectoplasm ) == TEX_QUARTZ &&
                        std::string( item_name( ectoplasm ) ) == "ECTOPLASM" );
        const json reg_again = mcp_call( gs, "register_external_items",
                                         "{\"items\":[{\"key\":\"test:ectoplasm\",\"name\":\"ectoplasm\",\"icon\":\"quartz\"}]}" );
        check_bool( "register_external_items: same key is idempotent",
                    reg_again[ "registered" ].size( ) == 1 && reg_again[ "registered" ][ 0 ][ "id" ] == ectoplasm );

        // sync_items mirrors caller-keyed dropped items as visual-only
        // remote entities, updates stable keys, and removes missing keys.
        const json si = mcp_call( gs, "sync_items",
                                  "{\"items\":[{\"key\":\"ground:1\",\"item\":\"bone\",\"pos\":[10.5,11.0,10.5],\"count\":2},"
                                  "{\"key\":\"ground:2\",\"item\":\"ectoplasm\",\"pos\":[12.5,11.0,10.5],\"count\":1}]}" );
        check_bool( "sync_items: initial spawn counts", si[ "spawned" ] == 2 && si[ "updated" ] == 0 && si[ "failed" ].empty( ) );
        int visual_remote_items = 0;
        for ( const auto &item : gs.world.items.test_items( ) ) {
            visual_remote_items += item.net.mirror && item.net.id == 0;
        }
        check_bool( "sync_items: two visual remote items", visual_remote_items == 2 );
        gs.block_selection.ray_origin = glm::dvec3( 10.5, 11.2, 5.5 );
        gs.block_selection.ray_dir = glm::dvec3( 0.0, 0.0, 1.0 );
        gs.block_selection.block_hit_dist = 99.0;
        RepGame::resolve_target_mob( gs, gs.block_selection.ray_origin );
        const json item_gp = mcp_call( gs, "get_player", "{}" );
        check_bool( "get_player: target item key", item_gp[ "target_item" ].is_object( ) && item_gp[ "target_item" ][ "key" ] == "ground:1" &&
                                                       item_gp[ "target_item" ][ "item" ] == "BONE" );
        gs.block_selection.ray_origin = glm::dvec3( 10.8, 11.2, 5.5 );
        RepGame::resolve_target_mob( gs, gs.block_selection.ray_origin );
        const json item_edge_gp = mcp_call( gs, "get_player", "{}" );
        check_bool( "get_player: enlarged external item hitbox", item_edge_gp[ "target_item" ].is_object( ) && item_edge_gp[ "target_item" ][ "key" ] == "ground:1" );
        const json si_update = mcp_call( gs, "sync_items",
                                         "{\"items\":[{\"key\":\"ground:1\",\"item\":\"bone\",\"pos\":[14.5,11.0,10.5],\"count\":3}]}" );
        check_bool( "sync_items: update plus removal", si_update[ "spawned" ] == 0 && si_update[ "updated" ] == 1 && si_update[ "removed" ] == 1 );
        const json si_bad = mcp_call( gs, "sync_items",
                                      "{\"remove_missing\":false,\"items\":[{\"key\":\"bad\",\"item\":\"runite_platebody\",\"pos\":[0,11,0],\"count\":1}]}" );
        check_bool( "sync_items: unknown item rejected", si_bad[ "failed" ].size( ) == 1 && si_bad[ "failed" ][ 0 ][ "reason" ] == "unknown_item" );
        const json si_clear = mcp_call( gs, "sync_items", "{\"items\":[]}" );
        visual_remote_items = 0;
        for ( const auto &item : gs.world.items.test_items( ) ) {
            visual_remote_items += item.net.mirror && item.net.id == 0;
        }
        check_bool( "sync_items: empty set clears all", si_clear[ "removed" ] == 1 && visual_remote_items == 0 && gs.mcp.synced_items.empty( ) );

        const json sa = mcp_call( gs, "sync_arrows", "{\"arrows\":[{\"key\":\"spell:1\",\"kind\":\"fireball\",\"pos\":[10.5,11.5,5.5],\"vel\":[0.1,0,0]}]}" );
        check_bool( "sync_arrows: spawn", sa[ "spawned" ] == 1 && sa[ "removed" ] == 0 );
        bool saw_remote_fireball = false;
        for ( const ArrowEntities::Arrow &arrow : gs.world.arrows.debug_arrows( ) ) {
            if ( arrow.net.mirror && arrow.net.id == 0 && arrow.fireball && glm::distance( arrow.net.pos, glm::dvec3( 10.5, 11.5, 5.5 ) ) < 0.01 ) {
                saw_remote_fireball = true;
            }
        }
        check_bool( "sync_arrows: remote fireball", saw_remote_fireball );
        const json sa_update = mcp_call( gs, "sync_arrows", "{\"arrows\":[{\"key\":\"spell:1\",\"kind\":\"fireball\",\"pos\":[11.5,11.5,5.5],\"vel\":[0.1,0,0]}]}" );
        check_bool( "sync_arrows: update", sa_update[ "updated" ] == 1 && sa_update[ "spawned" ] == 0 );
        const json sa_clear = mcp_call( gs, "sync_arrows", "{\"arrows\":[]}" );
        check_bool( "sync_arrows: empty set clears all", sa_clear[ "removed" ] == 1 && gs.mcp.synced_arrows.empty( ) );
        const json sa_bad = mcp_call( gs, "sync_arrows", "{\"arrows\":[{\"key\":\"bad\",\"kind\":\"rock\",\"pos\":[0,0,0]}]}" );
        check_bool( "sync_arrows: unknown kind rejected", sa_bad[ "failed" ].is_array( ) && sa_bad[ "failed" ].size( ) == 1 );

        const json chest_place = mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":12,\"y\":10,\"z\":12,\"block\":\"chest\"}]}" );
        check_bool( "sync_container: chest placed", chest_place[ "placed" ] == 1 );
        const json sc = mcp_call( gs, "sync_container", "{\"pos\":[12,10,12],\"items\":[{\"slot\":0,\"item\":\"bone\",\"count\":3},{\"slot\":4,\"item\":\"arrow\",\"count\":9}]}" );
        const ChestContents *synced_chest = gs.world.get_chest_contents( glm::ivec3( 12, 10, 12 ) );
        check_bool( "sync_container: writes chest slots", sc[ "written" ] == 2 && synced_chest != nullptr && synced_chest->slots[ 0 ].item_id == BONE &&
                    synced_chest->slots[ 0 ].quantity == 3 && synced_chest->slots[ 4 ].item_id == ARROW && synced_chest->slots[ 4 ].quantity == 9 );
        const json sc_clear = mcp_call( gs, "sync_container", "{\"pos\":[12,10,12],\"items\":[]}" );
        synced_chest = gs.world.get_chest_contents( glm::ivec3( 12, 10, 12 ) );
        check_bool( "sync_container: empty array clears", sc_clear[ "written" ] == 0 && synced_chest != nullptr && synced_chest->slots[ 0 ].item_id == LAST_BLOCK_ID );
        mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":12,\"y\":10,\"z\":12,\"block\":\"air\"}]}" );

        // sync_player_inventory writes the player's own hotbar (flattened
        // 0..9), survival grid (10..36) and armor slots; the first call
        // stashes the real contents and a generation retire hands them back.
        gs.hotbar.setSlotContents( 0, { STONE, 7 } );
        gs.armor[ ARMOR_FEET ] = InventorySlot{ static_cast<uint32_t>( item_id_from_name( "iron_boots" ) ), 1 };
        const json spi = mcp_call( gs, "sync_player_inventory",
                                   "{\"items\":[{\"slot\":0,\"item\":\"iron_sword\",\"count\":1},"
                                   "{\"slot\":11,\"item\":\"bone\",\"count\":3}],"
                                   "\"armor\":[{\"slot\":0,\"item\":\"iron_helmet\"}]}" );
        check_bool( "sync_player_inventory: writes land",
                    spi[ "written" ] == 3 && spi[ "failed" ].empty( ) &&
                        gs.hotbar.getSlotContents( 0 ).item_id == item_id_from_name( "iron_sword" ) &&
                        gs.survival_inventory.getSlots( )[ 1 ].item_id == BONE &&
                        gs.armor[ ARMOR_HEAD ].item_id == item_id_from_name( "iron_helmet" ) );
        check_bool( "sync_player_inventory: real contents stashed",
                    gs.mcp.stashed_inventory.present && gs.mcp.stashed_inventory.hotbar[ 0 ].item_id == STONE &&
                        gs.mcp.stashed_inventory.hotbar[ 0 ].quantity == 7 );
        const json spi_bad = mcp_call( gs, "sync_player_inventory", "{\"armor\":[{\"slot\":0,\"item\":\"bone\"}]}" );
        check_bool( "sync_player_inventory: non-armor piece rejected",
                    spi_bad[ "failed" ].size( ) == 1 && spi_bad[ "failed" ][ 0 ][ "reason" ] == "not_slot_armor" &&
                        gs.armor[ ARMOR_HEAD ].item_id == LAST_BLOCK_ID );
        mcp::handle_line( gs, 0, "{\"closed\":true}" );
        check_bool( "sync_player_inventory: disconnect restores stash",
                    !gs.mcp.stashed_inventory.present && gs.hotbar.getSlotContents( 0 ).item_id == STONE &&
                        gs.hotbar.getSlotContents( 0 ).quantity == 7 &&
                        gs.armor[ ARMOR_FEET ].item_id == item_id_from_name( "iron_boots" ) );

        // Monotonic press counters let slow MCP agents observe clicks that
        // began and ended between their own polls.
        const uint32_t before_presses = gs.input.mouse.buttons.left_press_count;
        gs.input.mouseInput( SDL_BUTTON_LEFT, false );
        gs.input.mouseInput( SDL_BUTTON_LEFT, true );
        check_bool( "input: left press edge counted", gs.input.mouse.buttons.left_press_count == before_presses + 1 );

        // get_player reports the essentials.
        const json gp = mcp_call( gs, "get_player", "{}" );
        check_bool( "get_player: mode+facing+y", gp[ "game_mode" ] == "creative" && gp.contains( "pos" ) && gp.contains( "facing" ) );
        check_bool( "get_player: press counters", gp[ "input" ][ "left_press_count" ] == gs.input.mouse.buttons.left_press_count );

        // list_blocks returns an object (structuredContent-safe) with the
        // names under "blocks".
        const json lb = mcp_call( gs, "list_blocks", "{\"filter\":\"stone\"}" );
        bool lb_named = false;
        for ( const json &b : lb[ "blocks" ] ) {
            lb_named |= b.contains( "name" ) && b.contains( "rotates" );
        }
        check_bool( "list_blocks: object with blocks array", lb.is_object( ) && lb[ "blocks" ].is_array( ) && lb_named );

        // Same-cell batch ordering: air then stone over an occupied cell
        // in one call — the writes are spaced a tick apart so the last
        // wins, and both entries report the final verdict.
        world.set_loaded_block( glm::ivec3( 12, 10, 12 ), { DIRT, 0, 0, DIRT, 0 } );
        const json seq = mcp_call( gs, "place_blocks",
                                   "{\"blocks\":[{\"x\":12,\"y\":10,\"z\":12,\"block\":\"air\"},"
                                   "{\"x\":12,\"y\":10,\"z\":12,\"block\":\"stone\"}]}" );
        check_bool( "same-cell: air-then-block both placed",
                    seq[ "placed" ] == 2 && world.get_loaded_block( glm::ivec3( 12, 10, 12 ) ).id == STONE );
        mcp_call( gs, "undo", "{}" );
        check_bool( "same-cell: undo restores original", world.get_loaded_block( glm::ivec3( 12, 10, 12 ) ).id == DIRT );

        // A non-air write over a non-replaceable block is rejected with
        // the occupant named.
        world.set_loaded_block( glm::ivec3( 14, 10, 14 ), { DIRT, 0, 0, DIRT, 0 } );
        const json occ = mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":14,\"y\":10,\"z\":14,\"block\":\"stone\"}]}" );
        check_bool( "occ: rejected with reason+by",
                    occ[ "rejected" ] == 1 && occ[ "cells" ][ 0 ][ "status" ] == "rejected" &&
                        occ[ "cells" ][ 0 ][ "reason" ] == "occupied" && occ[ "cells" ][ 0 ][ "by" ] == block_definition_get_name( DIRT ) );

        // Name aliases: bare door name places the lower+upper pair,
        // *_BLOCK strips the suffix.
        world.set_loaded_block( glm::ivec3( 22, 9, 22 ), stone );
        const json door2 = mcp_call( gs, "place_blocks",
                                     "{\"blocks\":[{\"x\":22,\"y\":10,\"z\":22,\"block\":\"DARK_OAK_DOOR\"}]}" );
        check_bool( "alias: DARK_OAK_DOOR -> pair",
                    door2[ "placed" ] == 1 && world.get_loaded_block( glm::ivec3( 22, 10, 22 ) ).id == DARK_OAK_DOOR &&
                        world.get_loaded_block( glm::ivec3( 22, 11, 22 ) ).id == DARK_OAK_DOOR_UPPER );
        const json sl = mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":24,\"y\":10,\"z\":24,\"block\":\"SLIME_BLOCK\"}]}" );
        check_bool( "alias: SLIME_BLOCK -> SLIME", sl[ "placed" ] == 1 && world.get_loaded_block( glm::ivec3( 24, 10, 24 ) ).id == SLIME );
        const json bad = mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":26,\"y\":10,\"z\":26,\"block\":\"FOOBAR_PLANKS\"}]}" );
        const std::string bad_err = bad.value( "error", "" );
        const size_t sim_at = bad_err.find( "similar:" );
        check_bool( "alias: unknown name suggests similar",
                    sim_at != std::string::npos && bad_err.find( "PLANKS", sim_at ) != std::string::npos );

        // facing up/down drive the piston's vertical rotation (head back
        // at the placer): "down" -> head up, "up" -> head down.
        const json pd = mcp_call( gs, "place_blocks",
                                  "{\"blocks\":[{\"x\":28,\"y\":10,\"z\":28,\"block\":\"piston\",\"facing\":\"down\"}]}" );
        check_bool( "facing down: piston head up",
                    pd[ "placed" ] == 1 && world.get_loaded_block( glm::ivec3( 28, 10, 28 ) ).rotation == PISTON_ROTATE_UP );
        const json pu = mcp_call( gs, "place_blocks",
                                  "{\"blocks\":[{\"x\":30,\"y\":10,\"z\":30,\"block\":\"piston\",\"facing\":\"up\"}]}" );
        check_bool( "facing up: piston head down",
                    pu[ "placed" ] == 1 && world.get_loaded_block( glm::ivec3( 30, 10, 30 ) ).rotation == PISTON_ROTATE_DOWN );
    }

    // --- the request loop -----------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 5.5, 12.0, 5.5 );
        gs.camera.eye_height = 1.5;
        gs.game_mode = GameMode_Creative;
        test_setup_world( gs.world );
        test_setup_inventories( gs );
        World &world = gs.world;
        gs.mcp.client_name = "test-agent";
        long long sid = 100;

        // No agent: prompts are refused with the config hint.
        {
            RepGameState &bare = *new RepGameState( );
            std::string err;
            check_bool( "queue: no agent -> hint error",
                        !mcp::queue_prompt( bare, "build", &err ) && err.find( "/mcp config" ) != std::string::npos );
        }

        // Parked next_request, then a queued prompt wakes it.
        check_bool( "next_request: parks on empty queue",
                    !mcp::request_tool( gs, "next_request", "{\"timeout_s\":20}", 1, sid ) );
        std::string err;
        check_bool( "queue: prompt lands", mcp::queue_prompt( gs, "build a stone platform", &err ) );
        const json r1 = last_reply( gs, sid );
        check_bool( "next_request: parked waiter got the prompt",
                    r1[ "result" ][ "request_id" ] == 1 && r1[ "result" ][ "prompt" ] == "build a stone platform" &&
                        r1[ "result" ][ "player" ].is_object( ) );
        check_bool( "request: is active", gs.mcp.active_request_id == 1 );

        // Edits land in the request's group; finish_request says the
        // summary as a local [AI] line and closes the group.
        mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":30,\"y\":10,\"z\":30,\"block\":\"stone\"}]}" );
        check_bool( "request: group id is the request id",
                    !gs.mcp.undo_groups.empty( ) && gs.mcp.undo_groups.back( ).id == 1 && !gs.mcp.undo_groups.back( ).closed );
        check_bool( "finish_request: ok + summary said",
                    mcp::request_tool( gs, "finish_request", "{\"request_id\":1,\"summary\":\"platform done\"}", 1, ++sid ) &&
                        chat_lines_of( gs, CHAT_KIND_AI ) == 1 &&
                        gs.chat.entries( ).back( ).text == "platform done" );
        check_bool( "request: group sealed + idle",
                    gs.mcp.active_request_id == 0 && gs.mcp.undo_groups.back( ).closed );

        // A second next_request with nothing queued parks; a parked call
        // honours the game's {"cancel":sock_id}.
        check_bool( "next_request: parks again", !mcp::request_tool( gs, "next_request", "{}", 1, ++sid ) );
        // Implicit finish: queue another prompt, then a new next_request
        // hands it over while closing nothing (already idle).
        mcp::queue_prompt( gs, "now a tower", &err );
        const json r2 = last_reply( gs, sid );
        check_bool( "next_request: second prompt delivered", r2[ "result" ][ "request_id" ] == 2 && gs.mcp.active_request_id == 2 );
        // A second parked waiter replaces the first.
        mcp::request_tool( gs, "next_request", "{}", 1, ++sid );
        mcp::request_tool( gs, "next_request", "{}", 1, ++sid );
        const json r3 = last_reply( gs, sid - 1 );
        check_bool( "next_request: replaced waiter answered null", r3[ "result" ].contains( "request" ) && r3[ "result" ][ "request" ].is_null( ) );
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid ); // drains the parked one... parks? timeout 0 -> immediate null
        const json r4 = last_reply( gs, sid );
        check_bool( "next_request: timeout 0 -> request:null", r4[ "result" ][ "request" ].is_null( ) );

        // Undo the request's group explicitly (a newer empty group sits
        // on top after the second request cycle).
        mcp::undo( gs, "{\"request_id\":1}", 1, ++sid, false, err );
        test_run_game_ticks( gs, 2 );
        for ( auto &call : gs.mcp.pending_calls ) {
            std::string rj, e2;
            mcp::verify_pending_call( gs, call, rj, e2 );
        }
        gs.mcp.pending_calls.clear( );
        check_bool( "undo: request cells restored", world.get_loaded_block( glm::ivec3( 30, 10, 30 ) ).id == AIR );

        // /ai stop: edits refused until the agent calls next_request.
        mcp::stop_request( gs );
        check_bool( "stop: edits refused", mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":30,\"y\":10,\"z\":30,\"block\":\"stone\"}]}" ).value( "error", "" ) ==
                                               "cancelled by player" );
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid );
        check_bool( "stop: next_request re-arms edits",
                    mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":30,\"y\":10,\"z\":30,\"block\":\"stone\"}]}" )[ "placed" ] == 1 );

        // say: single-player pushes local CHAT_KIND_AI lines, word-wrapped
        // and capped at 20 per group.
        const int before = chat_lines_of( gs, CHAT_KIND_AI );
        std::string big;
        for ( int i = 0; i < 550; i++ ) {
            big += "abcdefghij ";
        }
        const json say_r = mcp_call( gs, "say", json{ { "text", big } }.dump( ).c_str( ) );
        check_bool( "say: wrapped + capped at 20", say_r[ "lines" ] == 20 && say_r[ "dropped" ] > 0 &&
                        chat_lines_of( gs, CHAT_KIND_AI ) - before == 20 );
        check_bool( "say: formatted with the [AI] prefix",
                    chat_format( gs.chat.entries( ).back( ) ).substr( 0, 5 ) == "[AI] " );
        const json say2 = mcp_call( gs, "say", "{\"text\":\"hello there\"}" );
        check_bool( "say: cap exhausted -> all dropped", say2[ "lines" ] == 0 && say2[ "dropped" ] == 1 );
    }

    // --- chat bridging (the 2009scape bridge) ---------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.player_name = "tester";
        test_setup_world( gs.world );
        test_setup_inventories( gs );

        // chat_submit with no bridge agent attached: the line lands in the
        // local log, nothing is mirrored.
        chat_submit( gs, "hello world" );
        check_bool( "bridge chat: no agent -> no event", gs.mcp.test_outbox.empty( ) );

        // The hello names the bridge agent -> chat_bridge arms the mirror.
        mcp::handle_line( gs, 0, "{\"hello\":{\"clientInfo\":{\"name\":\"2009scape-bridge\",\"version\":\"1\"}}}" );
        check_bool( "bridge chat: hello arms the mirror", gs.mcp.chat_bridge );
        gs.mcp.test_outbox.clear( );
        chat_submit( gs, "hi rs" );
        check_bool( "bridge chat: line mirrored as event",
                    !gs.mcp.test_outbox.empty( ) &&
                        json::parse( gs.mcp.test_outbox.back( ) ) ==
                            json{ { "event", "chat" }, { "name", "tester" }, { "text", "hi rs" } } );
        chat_submit( gs, "/help" );
        check_bool( "bridge chat: slash commands not mirrored",
                    json::parse( gs.mcp.test_outbox.back( ) )[ "text" ] == "hi rs" );

        // A replacement generation drops the mirror.
        mcp::handle_line( gs, 1, "{\"hello\":{\"clientInfo\":{\"name\":\"other-agent\",\"version\":\"1\"}}}" );
        check_bool( "bridge chat: non-bridge agent disarms", !gs.mcp.chat_bridge );
        chat_submit( gs, "not mirrored" );
        check_bool( "bridge chat: disarmed -> no event",
                    json::parse( gs.mcp.test_outbox.back( ) )[ "text" ] == "hi rs" );

        // The chat tool injects local-only lines: named -> '<name> text',
        // nameless -> a plain system line.
        const json chat_r = mcp_call( gs, "chat", "{\"name\":\"RS_Bob\",\"text\":\"hi from rs\"}" );
        check_bool( "chat tool: named -> player line",
                    chat_r.value( "ok", false ) && gs.chat.entries( ).back( ).kind == CHAT_KIND_PLAYER &&
                        chat_format( gs.chat.entries( ).back( ) ) == "<RS_Bob> hi from rs" );
        mcp_call( gs, "chat", "{\"text\":\"You bury the bones.\"}" );
        check_bool( "chat tool: nameless -> system line",
                    gs.chat.entries( ).back( ).kind == CHAT_KIND_SYSTEM &&
                        chat_format( gs.chat.entries( ).back( ) ) == "You bury the bones." );
    }

    // --- the HUD badge -----------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 5.5, 12.0, 5.5 );
        gs.camera.eye_height = 1.5;
        gs.game_mode = GameMode_Creative;
        test_setup_world( gs.world );
        test_setup_inventories( gs );
        // hud_badge draws nothing while the socket is off; a stack
        // transport flips the gate (replies queue on its outbox — the
        // dead wake pipe just fails its write).
        check_bool( "hud: socket off -> nothing", mcp::hud_badge( gs ).line1.empty( ) );
        McpTransport fake;
        gs.mcp.transport = &fake;
        gs.mcp.gen = 1; // match the generation handle_line is fed with
        long long sid = 200;
        auto sock_reply = [ & ]( long long id ) {
            for ( auto it = fake.outbox.rbegin( ); it != fake.outbox.rend( ); ++it ) {
                const json line = json::parse( it->second );
                if ( line.value( "id", -1LL ) == id ) {
                    return line;
                }
            }
            return json( );
        };
        auto feed = [ & ]( const char *tool, const char *args_json ) {
            mcp::handle_line( gs, 1, std::string( "{\"id\":" ) + std::to_string( ++sid ) + ",\"tool\":\"" + tool +
                                         "\",\"args\":" + args_json + "}" );
        };

        // No agent attached -> the not-connected line in the Off tone.
        mcp::HudBadge b = mcp::hud_badge( gs );
        check_bool( "hud: not connected -> Off",
                    b.line1 == "AI: not connected - set up an agent with /mcp config" && b.tone == mcp::HudTone::Off );
        gs.mcp.client_name = "test-agent";
        // Attached but never polled -> the not-listening warn.
        b = mcp::hud_badge( gs );
        check_bool( "hud: never listened -> warn",
                    b.line1 == "AI connected - not listening for /ai" && b.tone == mcp::HudTone::Warn );

        // A parked next_request -> Ready.
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":20}", 1, sid );
        b = mcp::hud_badge( gs );
        check_bool( "hud: parked waiter -> waiting for /ai",
                    b.line1 == "AI: waiting for /ai" && b.tone == mcp::HudTone::Ready );
        // The waiter times out: Ready survives the re-poll gap (3s
        // grace), then flips to Warn.
        gs.tick_number = 20 * UPS_RATE;
        mcp::tick( gs ); // releases the deadline waiter
        b = mcp::hud_badge( gs );
        check_bool( "hud: released waiter still Ready in grace", b.tone == mcp::HudTone::Ready );
        gs.tick_number += 3 * UPS_RATE - 1;
        b = mcp::hud_badge( gs );
        check_bool( "hud: still Ready inside 3s grace", b.tone == mcp::HudTone::Ready );
        gs.tick_number += 1;
        b = mcp::hud_badge( gs );
        check_bool( "hud: warn after 3s grace",
                    b.line1 == "AI connected - not listening for /ai" && b.tone == mcp::HudTone::Warn );

        // Park a waiter, queue a prompt -> request goes active.
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":20}", 1, ++sid );
        std::string err;
        const std::string prompt = "build me a very long descriptive prompt that exceeds forty characters";
        mcp::queue_prompt( gs, prompt, &err );
        check_bool( "hud: request active", gs.mcp.active_request_id == 1 );

        // Elapsed clock: 90.5s in -> "AI working (1:30): ..."; the prompt
        // shows in full (the draw pass wraps it, no truncation).
        gs.tick_number += 90 * UPS_RATE + UPS_RATE / 2;
        b = mcp::hud_badge( gs );
        check_bool( "hud: elapsed m:ss + full prompt",
                    b.line1 == "AI working (1:30): " + prompt && b.line2.empty( ) && b.tone == mcp::HudTone::Working );

        // Automatic activity line from the agent's own tool calls.
        feed( "get_blocks", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":4,\"y2\":2,\"z2\":9}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: get_blocks activity", b.line2 == "> reading blocks 5x3x10" );
        feed( "get_natural_blocks", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":4,\"y2\":2,\"z2\":9}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: get_natural_blocks activity", b.line2 == "> reading natural terrain 5x3x10" );
        feed( "place_blocks", "{\"blocks\":[{\"x\":1,\"y\":1,\"z\":1,\"block\":\"stone\"},{\"x\":2,\"y\":1,\"z\":1,\"block\":\"dirt\"}]}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: place_blocks activity", b.line2 == "> placing 2 blocks" );
        feed( "fill", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":2,\"y2\":1,\"z2\":2,\"block\":\"Stone\",\"hollow\":true}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: fill activity hollow", b.line2 == "> filling 3x2x3 stone (hollow)" );
        feed( "fill", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":1,\"y2\":0,\"z2\":1,\"block\":\"AIR\"}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: fill air -> clearing", b.line2 == "> clearing 2x1x2" );
        feed( "say", "{\"text\":\"hi\"}" );
        b = mcp::hud_badge( gs );
        check_bool( "hud: say activity", b.line2 == "> talking" );

        // The status tool sets the label half of line 2; combined form
        // joins it with the live activity.
        check_bool( "hud: status ok", mcp::request_tool( gs, "status", "{\"text\":\"walls (2/4)\"}", 1, ++sid ) );
        b = mcp::hud_badge( gs );
        check_bool( "hud: status + activity combined", b.line2 == "> walls (2/4) (talking)" );
        // status caps at 200 chars (a runaway-agent bound, not a display
        // cut); line 2 otherwise shows status + activity in full.
        std::string long_status( 300, 's' );
        mcp::request_tool( gs, "status", json{ { "text", long_status } }.dump( ), 1, ++sid );
        check_bool( "hud: status text capped at 200", gs.mcp.status_text.size( ) == 200 );
        feed( "get_blocks", "{\"x1\":0,\"y1\":0,\"z1\":0,\"x2\":32767,\"y2\":32767,\"z2\":32767}" ); // long activity
        b = mcp::hud_badge( gs );
        check_bool( "hud: line2 shows full status + activity",
                    b.line2 == "> " + std::string( 200, 's' ) + " (reading blocks 32768x32768x32768)" );
        mcp::request_tool( gs, "status", "{\"text\":\"\"}", 1, ++sid ); // clear it back off

        // finish_request -> green "AI done: <summary>" for ~10s of ticks.
        mcp::request_tool( gs, "finish_request", "{\"request_id\":1,\"summary\":\"platform done\"}", 1, ++sid );
        b = mcp::hud_badge( gs );
        check_bool( "hud: done line + flag",
                    b.line1 == "AI done: platform done" && b.tone == mcp::HudTone::Done && b.line2.empty( ) );
        check_bool( "hud: status/activity cleared on finish", gs.mcp.status_text.empty( ) && gs.mcp.activity.empty( ) );
        // "not listening" wins over done while prompts sit unclaimed —
        // and it singularizes/pluralizes.
        mcp::queue_prompt( gs, "next job", &err );
        b = mcp::hud_badge( gs );
        check_bool( "hud: 1 request queued",
                    b.line1 == "AI not listening - 1 request queued" && b.tone == mcp::HudTone::Warn );
        mcp::queue_prompt( gs, "another job", &err );
        b = mcp::hud_badge( gs );
        check_bool( "hud: 2 requests queued", b.line1 == "AI not listening - 2 requests queued" );
        // Picking one up clears the done state entirely.
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid );
        b = mcp::hud_badge( gs );
        check_bool( "hud: new request clears done",
                    b.line1.find( "AI working (" ) == 0 && b.tone == mcp::HudTone::Working );

        // Implicit finishes while the queue drains: next_request during
        // an active request hands over the second queued prompt, then —
        // with the queue empty — leaves a bare "AI done".
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid );
        check_bool( "hud: queued prompt delivered on implicit finish", gs.mcp.active_request_id == 3 );
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid );
        b = mcp::hud_badge( gs );
        check_bool( "hud: implicit finish -> bare done", b.line1 == "AI done" && b.tone == mcp::HudTone::Done );
        // And it expires — no waiter has polled for ages, so the badge
        // settles into the not-listening warn, not Ready.
        gs.tick_number += 10 * UPS_RATE;
        b = mcp::hud_badge( gs );
        check_bool( "hud: done expires to not-listening warn",
                    b.line1 == "AI connected - not listening for /ai" && b.tone == mcp::HudTone::Warn );
        // status with no active request errors.
        mcp::request_tool( gs, "status", "{\"text\":\"hi\"}", 1, ++sid );
        const json st = sock_reply( sid );
        check_bool( "hud: status needs active request", st.value( "error", "" ) == "no active request" );

        // /ai stop -> "stopped by player" in the Warn tone.
        mcp::stop_request( gs );
        b = mcp::hud_badge( gs );
        check_bool( "hud: stop -> stopped by player",
                    b.line1 == "AI stopped by player" && b.tone == mcp::HudTone::Warn );

        // A 300-char summary caps at 200 in the done line (runaway-agent
        // bound; the draw pass wraps it, no "..." cut).
        mcp::queue_prompt( gs, "cap check", &err );
        mcp::request_tool( gs, "next_request", "{\"timeout_s\":0}", 1, ++sid );
        const std::string big_summary( 300, 'm' );
        mcp::request_tool( gs, "finish_request",
                           json{ { "request_id", gs.mcp.active_request_id }, { "summary", big_summary } }.dump( ), 1, ++sid );
        b = mcp::hud_badge( gs );
        check_bool( "hud: done summary capped at 200",
                    b.line1 == "AI done: " + std::string( 200, 'm' ) && b.tone == mcp::HudTone::Done );
    }

    // --- hud_badge_rows -------------------------------------------------------
    {
        // Fixed-width measure (1 unit per char) so wrap points are exact.
        const auto measure = []( const std::string &s ) { return static_cast<float>( s.size( ) ); };

        // line1 wraps to its width; line2's rows follow line1's and are
        // flagged detail (the renderer dims them per-tone).
        const mcp::HudBadge two{ "aaaa bbbb cccc dddd", "> xx yy zz", mcp::HudTone::Working };
        const std::vector<mcp::HudRow> rows = mcp::hud_badge_rows( two, 10.0f, measure );
        check_bool( "rows: wrap both lines, line2 last",
                    rows.size( ) == 3 && rows[ 0 ].text == "aaaa bbbb" && rows[ 1 ].text == "cccc dddd" &&
                        rows[ 2 ].text == "> xx yy zz" );
        check_bool( "rows: detail flags mark line2 rows",
                    !rows[ 0 ].detail && !rows[ 1 ].detail && rows[ 2 ].detail );

        // An empty line2 contributes nothing.
        const mcp::HudBadge solo{ "aaaa bbbb", "", mcp::HudTone::Ready };
        check_bool( "rows: empty line2 -> no extra rows", mcp::hud_badge_rows( solo, 10.0f, measure ).size( ) == 1 );

        // More than 8 rows: keep 8, the last ends "..." and fits.
        std::string many;
        for ( int i = 0; i < 30; i++ ) {
            many += "ww ";
        }
        const mcp::HudBadge big{ many, "", mcp::HudTone::Done };
        const std::vector<mcp::HudRow> capped = mcp::hud_badge_rows( big, 10.0f, measure );
        check_bool( "rows: capped at 8 with ellipsized tail",
                    capped.size( ) == 8 && capped[ 7 ].text.size( ) >= 3 &&
                        capped[ 7 ].text.substr( capped[ 7 ].text.size( ) - 3 ) == "..." &&
                        measure( capped[ 7 ].text ) <= 10.0f );

        // Wrapped rows draw within the cap even with both lines long;
        // detail flags still track which line each row came from.
        const mcp::HudBadge both{ "line one", many, mcp::HudTone::Working };
        const std::vector<mcp::HudRow> mixed = mcp::hud_badge_rows( both, 10.0f, measure );
        bool flags_ok = mixed.size( ) == 8 && !mixed[ 0 ].detail;
        for ( size_t i = 1; i < mixed.size( ); i++ ) {
            flags_ok &= mixed[ i ].detail;
        }
        check_bool( "rows: two long lines cap at 8, detail flags hold", flags_ok );
    }

    // --- survival --------------------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 5.5, 12.0, 5.5 );
        gs.camera.eye_height = 1.5;
        gs.game_mode = GameMode_Survival;
        test_setup_world( gs.world );
        test_setup_inventories( gs );
        World &world = gs.world;
        gs.hotbar.setSlotContents( 0, InventorySlot{ STONE, 2 } );
        gs.survival_inventory.getSlotsMut( )[ 0 ] = InventorySlot{ DIRT, 3 };

        // Budget: 2 stone held, 3 requested in list order — the third
        // clips as missing_material with a missing:{item:n} tally.
        const json place = mcp_call( gs, "place_blocks",
                                     "{\"blocks\":[{\"x\":4,\"y\":11,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":4,\"y\":12,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":4,\"y\":13,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":4,\"y\":14,\"z\":4,\"block\":\"dirt\"}]}" );
        check_bool( "surv: clipped by stock", place[ "placed" ] == 3 && place[ "missing_material" ] == 1 );
        check_bool( "surv: missing tally", place[ "missing" ][ "STONE" ] == 1 );
        check_bool( "surv: consume only placed",
                    gs.hotbar.countItem( STONE ) == 0 && gs.survival_inventory.countItem( DIRT ) == 2 );
        check_bool( "surv: cells written",
                    world.get_loaded_block( glm::ivec3( 4, 11, 4 ) ).id == STONE &&
                        world.get_loaded_block( glm::ivec3( 4, 14, 4 ) ).id == DIRT );

        // Undo refunds only what actually reverted.
        mcp_call( gs, "undo", "{}" );
        check_bool( "surv: undo refunds",
                    gs.hotbar.countItem( STONE ) + gs.survival_inventory.countItem( STONE ) == 2 &&
                        gs.hotbar.countItem( DIRT ) + gs.survival_inventory.countItem( DIRT ) == 3 );
        check_bool( "surv: undo cells cleared",
                    world.get_loaded_block( glm::ivec3( 4, 11, 4 ) ).id == AIR &&
                        world.get_loaded_block( glm::ivec3( 4, 14, 4 ) ).id == AIR );

        // Removal in survival drops like a player's break (BreakDrops).
        gs.hotbar.setSlotContents( 0, InventorySlot{ STONE, 1 } );
        world.set_loaded_block( glm::ivec3( 4, 10, 4 ), BlockState{ STONE, 0, 0, STONE, 0 } );
        const json rm = mcp_call( gs, "place_blocks",
                                  "{\"blocks\":[{\"x\":4,\"y\":10,\"z\":4,\"block\":\"air\"}]}" );
        check_bool( "surv: removal placed", rm[ "placed" ] == 1 && world.get_loaded_block( glm::ivec3( 4, 10, 4 ) ).id == AIR );

        // teleport stays creative-only outside the bridge; bridge mode needs
        // it for authoritative position corrections even though the visible
        // game mode is survival. Bridge MCP writes are maintenance writes and
        // don't consume the mirrored inventory.
        check_bool( "surv: teleport refused",
                    mcp_call( gs, "teleport", "{\"x\":0,\"y\":0,\"z\":0}" ).value( "error", "" ) == "teleport is creative only" );
        gs.bridge_mode = true;
        const json bridge_tp = mcp_call( gs, "teleport", "{\"x\":5.5,\"y\":12,\"z\":5.5}" );
        check_bool( "surv bridge: teleport allowed", bridge_tp[ "ok" ] == true );
        for ( int i = 0; i < HOTBAR_WIDTH * HOTBAR_HEIGHT; i++ ) {
            gs.hotbar.setSlotContents( i, InventorySlot{ LAST_BLOCK_ID, 0 } );
        }
        const json bridge_place = mcp_call( gs, "place_blocks", "{\"blocks\":[{\"x\":6,\"y\":11,\"z\":4,\"block\":\"chest\"}]}" );
        check_bool( "surv bridge: mirror write is free",
                    bridge_place[ "placed" ] == 1 && bridge_place[ "missing_material" ] == 0 &&
                        world.get_loaded_block( glm::ivec3( 6, 11, 4 ) ).id == CHEST );
        gs.bridge_mode = false;

        // Two batches scheduled before the first verifies share one
        // stock: batch 1 reserves its spend so batch 2 clips entirely —
        // nothing is free and the reservation bookkeeping drains.
        for ( int i = 0; i < HOTBAR_WIDTH * HOTBAR_HEIGHT; i++ ) {
            gs.hotbar.setSlotContents( i, InventorySlot{ LAST_BLOCK_ID, 0 } );
        }
        gs.hotbar.setSlotContents( 0, InventorySlot{ STONE, 2 } );
        std::string res, err;
        check_bool( "conc: batch 1 queued",
                    !mcp::call_tool( gs, "place_blocks",
                                     "{\"blocks\":[{\"x\":10,\"y\":11,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":10,\"y\":12,\"z\":4,\"block\":\"stone\"}]}",
                                     1, 9, res, err ) &&
                        gs.mcp.pending_calls.size( ) == 1 );
        check_bool( "conc: batch 2 queued",
                    !mcp::call_tool( gs, "place_blocks",
                                     "{\"blocks\":[{\"x\":11,\"y\":11,\"z\":4,\"block\":\"stone\"},"
                                     "{\"x\":11,\"y\":12,\"z\":4,\"block\":\"stone\"}]}",
                                     1, 10, res, err ) &&
                        gs.mcp.pending_calls.size( ) == 2 );
        test_run_game_ticks( gs, 1 );
        test_run_game_ticks( gs, 1 );
        std::string r1, e1, r2, e2;
        mcp::verify_pending_call( gs, gs.mcp.pending_calls[ 0 ], r1, e1 );
        mcp::verify_pending_call( gs, gs.mcp.pending_calls[ 1 ], r2, e2 );
        gs.mcp.pending_calls.clear( );
        const json j1 = json::parse( r1 ), j2 = json::parse( r2 );
        check_bool( "conc: first batch placed", j1[ "placed" ] == 2 );
        check_bool( "conc: second batch missing_material",
                    j2[ "placed" ] == 0 && j2[ "missing_material" ] == 2 && j2[ "missing" ][ "STONE" ] == 2 );
        check_bool( "conc: no free blocks", world.get_loaded_block( glm::ivec3( 11, 11, 4 ) ).id == AIR &&
                                              world.get_loaded_block( glm::ivec3( 11, 12, 4 ) ).id == AIR );
        check_bool( "conc: inventory non-negative + reservations drained",
                    gs.hotbar.countItem( STONE ) == 0 && gs.survival_inventory.countItem( STONE ) == 0 &&
                        gs.mcp.reserved_items.empty( ) );
    }
    return failures;
}

#else // !REPGAME_MCP

int test_mcp( ) {
    return 0;
}

#endif // REPGAME_MCP
