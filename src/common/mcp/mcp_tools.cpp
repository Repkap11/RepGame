// The MCP tool table — see mcp_tools.hpp. Every src/common/mcp/*.cpp body
// is REPGAME_MCP-guarded because the cmake glob compiles the directory for
// platforms (windows/wasm/android) where the feature is off. The shim and
// the game both need this table, and both define REPGAME_MCP whenever they
// compile it, so the whole body can sit under one guard.

#if defined( REPGAME_MCP )

#include "common/mcp/mcp_tools.hpp"

#include <string.h>

namespace mcp_tools {

const char *const PROTOCOL_VERSION = "2025-06-18";

static const char *const SUPPORTED_VERSIONS[] = { "2025-06-18", "2025-03-26", "2024-11-05" };

const char *negotiate_version( const char *requested ) {
    if ( requested != nullptr ) {
        for ( const char *v : SUPPORTED_VERSIONS ) {
            if ( strcmp( v, requested ) == 0 ) {
                return v;
            }
        }
    }
    return PROTOCOL_VERSION;
}

const char *const INSTRUCTIONS =
    "RepGame build assistant. Loop: call next_request; when it returns a "
    "prompt, inspect with get_player/get_blocks/get_heights/get_natural_blocks, build with "
    "place_blocks/fill, report progress with status, talk to the player "
    "with say, then call finish_request; repeat. "
    "Coordinates are integer world blocks. Y is the display frame the "
    "in-game chat commands use (overworld-like everywhere). Pass "
    "relative:true to make coordinates relative to the player's feet "
    "block. 'facing' is the direction a placing player would look: "
    "north=-z, east=+x, south=+z, west=-x. Blocks needing a support "
    "(torches, ladders, buttons) take 'attach': the direction of the "
    "supporting neighbour (north|east|south|west|top|bottom). "
    "Stairs/slabs take 'half':'top' for the upside-down/top variant. A "
    "raw 'rotation' integer overrides facing/half/attach. Cells outside "
    "loaded chunks report 'unloaded'. place_blocks/fill are free in "
    "creative; in survival they consume matching items from the "
    "inventory (cells you can't afford report missing_material), and "
    "removals drop like a player's. undo restores the cells a batch "
    "wrote, refunding what reverts and skipping anything the player "
    "changed since. get_natural_blocks returns the natural generated "
    "terrain; with changed_only it lists only cells that differ from it, "
    "so resetting an area is place_blocks with those entries (pass "
    "rotation; write air over non-air cells first, since non-air over "
    "non-air is rejected, and skip upper-half entries — the lower half "
    "places its partner).";

#define VEC3                                                                                                                           \
    "\"x1\":{\"type\":\"integer\"},\"y1\":{\"type\":\"integer\"},\"z1\":{\"type\":\"integer\"},"                                          \
    "\"x2\":{\"type\":\"integer\"},\"y2\":{\"type\":\"integer\"},\"z2\":{\"type\":\"integer\"}"

const McpTool TOOLS[] = {
    { "next_request",
      "Wait for the player's next /ai prompt. Returns {request_id,prompt,player} or {request:null} on timeout. "
      "Call again to keep waiting.",
      "{\"type\":\"object\",\"properties\":{\"timeout_s\":{\"type\":\"number\",\"maximum\":55,\"default\":25}}}" },
    { "finish_request",
      "Close the active request: seals its undo group and posts `summary` to the player via say.",
      "{\"type\":\"object\",\"properties\":{\"request_id\":{\"type\":\"integer\"},\"summary\":{\"type\":\"string\"}},"
      "\"required\":[\"request_id\",\"summary\"]}" },
    { "status",
      "Show a short progress line (wraps in the HUD; keep it short, capped at 200 chars) in the player's AI HUD badge, "
      "e.g. 'building walls (2/4)'. "
      "Call at each step of a multi-step build; cleared when the request finishes.",
      "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}" },
    { "say",
      "Say something to the player. Multiplayer: sent as normal chat prefixed [AI]. Single-player: a local chat line.",
      "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}" },
    { "get_player",
      "Player snapshot: feet position (display y), block, dimension, yaw + compass facing, game mode, health, flying, "
      "the targeted block/face, selected slot, and hotbar + survival inventory {item,count} lists.",
      "{\"type\":\"object\",\"properties\":{}}" },
    { "get_blocks",
      "Read a block box (<=32768 cells). Returns a name palette plus non-air [x,y,z,palette_idx,rotation] entries, "
      "an unloaded-cell count and a truncated flag. Y is the display frame.",
      "{\"type\":\"object\",\"properties\":{" //
      VEC3 ",\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"y1\",\"z1\",\"x2\",\"y2\",\"z2\"]}" },
    { "get_natural_blocks",
      "Read the natural generated terrain of a block box (<=32768 cells, <=8 chunks) with no saved edits — "
      "what the area looked like before anyone built. Returns a name palette plus non-air "
      "[x,y,z,palette_idx,rotation] entries, an unloaded-cell count and a changed-cell count. "
      "changed_only:true lists only cells whose live state differs (their natural state), for resets.",
      "{\"type\":\"object\",\"properties\":{\"changed_only\":{\"type\":\"boolean\",\"default\":false}," //
      VEC3 ",\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"y1\",\"z1\",\"x2\",\"y2\",\"z2\"]}" },
    { "get_heights",
      "Top non-air block display-y per column of a rectangle (<=128x128), for building on terrain. "
      "Columns in unloaded chunks report null.",
      "{\"type\":\"object\",\"properties\":{"
      "\"x1\":{\"type\":\"integer\"},\"z1\":{\"type\":\"integer\"},"
      "\"x2\":{\"type\":\"integer\"},\"z2\":{\"type\":\"integer\"},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"z1\",\"x2\",\"z2\"]}" },
    { "list_blocks",
      "Placeable block names with flags: rotates (yaw matters), pair (two-cell: door/bed/tall plant), "
      "half (stairs/slabs take half:'top'). Optional case-insensitive substring filter.",
      "{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\",\"maximum\":200,"
      "\"default\":200}}}" },
    { "place_blocks",
      "Write cells like a player placing blocks (<=4096 entries, applied in order). Each entry: "
      "{x,y,z,block,facing?,half?,attach?,rotation?}; block:'air' removes. Replies after the writes land with "
      "a per-cell status (placed|rejected|unloaded|missing_material).",
      "{\"type\":\"object\",\"properties\":{\"blocks\":{\"type\":\"array\",\"maxItems\":4096,\"items\":{\"type\":\"object\","
      "\"properties\":{\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},\"z\":{\"type\":\"integer\"},"
      "\"block\":{\"type\":\"string\"},\"facing\":{\"enum\":[\"north\",\"east\",\"south\",\"west\"]},"
      "\"half\":{\"enum\":[\"bottom\",\"top\"]},"
      "\"attach\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"top\",\"bottom\"]},"
      "\"rotation\":{\"type\":\"integer\"}},\"required\":[\"x\",\"y\",\"z\",\"block\"]}},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},\"required\":[\"blocks\"]}" },
    { "fill",
      "Fill an inclusive box (<=65536 cells) with one block; block:'air' clears. hollow:true writes only the shell. "
      "Replies after the writes land like place_blocks.",
      "{\"type\":\"object\",\"properties\":{" VEC3 ",\"block\":{\"type\":\"string\"},"
      "\"facing\":{\"enum\":[\"north\",\"east\",\"south\",\"west\"]},"
      "\"hollow\":{\"type\":\"boolean\",\"default\":false},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"y1\",\"z1\",\"x2\",\"y2\",\"z2\",\"block\"]}" },
    { "undo",
      "Restore the cells an undo group wrote, skipping cells changed since. With no request_id undoes the "
      "most recent group.",
      "{\"type\":\"object\",\"properties\":{\"request_id\":{\"type\":\"integer\"}}}" },
    { "teleport",
      "Move the player to feet coords (display y). Creative mode only.",
      "{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}},"
      "\"required\":[\"x\",\"y\",\"z\"]}" },
};

const int TOOL_COUNT = static_cast<int>( sizeof( TOOLS ) / sizeof( TOOLS[ 0 ] ) );

const McpTool *find( const char *name ) {
    for ( int i = 0; i < TOOL_COUNT; i++ ) {
        if ( strcmp( TOOLS[ i ].name, name ) == 0 ) {
            return &TOOLS[ i ];
        }
    }
    return nullptr;
}

} // namespace mcp_tools

#endif // REPGAME_MCP
