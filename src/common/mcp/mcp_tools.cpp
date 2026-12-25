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
    "north=-z, east=+x, south=+z, west=-x, plus up and down. Pistons and "
    "observers orient back at the placer — facing:'north' points a "
    "piston head south and facing:'down' points it up (observers watch "
    "the facing way and output toward the placer). Blocks needing a support "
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
    "rotation; a non-air write over a non-air cell is rejected with "
    "reason 'occupied' — an earlier air entry for the same cell in the "
    "same place_blocks batch clears it first, and skip upper-half "
    "entries — the lower half places its partner).";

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
      "Call at each step of a multi-step build; works only during an active /ai request (after next_request "
      "returned a prompt) and is cleared when the request finishes.",
      "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}" },
    { "say",
      "Say something to the player. Multiplayer: sent as normal chat prefixed [AI]. Single-player: a local chat line.",
      "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}" },
    { "chat",
      "Inject a line into the player's local chat log — it never goes on the wire. With 'name' it renders as a "
      "player line '<name> text'; without a name it renders as a plain system line. External chat relays "
      "(the 2009scape bridge) use this to show the other game's chat.",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\",\"maxLength\":16},"
      "\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}" },
    { "get_player",
      "Player snapshot: feet position (display y), block, dimension, yaw + compass facing, game mode, health, flying, "
      "mouse button/click-delay state, the targeted block/face, selected slot, and hotbar + survival inventory {item,count} lists.",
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
      "Call this first to get exact block names. Returns placeable block names with flags: rotates (yaw "
      "matters), pair (two-cell: door/bed/tall plant), half (stairs/slabs take half:'top'). Optional "
      "case-insensitive substring filter.",
      "{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\",\"maximum\":200,"
      "\"default\":200}}}" },
    { "place_blocks",
      "Write cells like a player placing blocks (<=4096 entries, applied in order). Each entry: "
      "{x,y,z,block,facing?,half?,attach?,rotation?}; block:'air' removes. Use exact names from list_blocks; "
      "for doors/beds/tall plants write only the lower/foot half — the partner is placed automatically, never "
      "write *_UPPER or BED_HEAD. A non-air write over a non-replaceable block is rejected with reason "
      "'occupied' — clear with block:'air' first (an earlier air entry for the same cell in the same batch "
      "works). Replies after the writes land with a per-cell status "
      "(placed|rejected|unloaded|missing_material) and a reason on rejections.",
      "{\"type\":\"object\",\"properties\":{\"blocks\":{\"type\":\"array\",\"maxItems\":4096,\"items\":{\"type\":\"object\","
      "\"properties\":{\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},\"z\":{\"type\":\"integer\"},"
      "\"block\":{\"type\":\"string\",\"description\":\"exact block name from list_blocks; 'air' removes\"},"
      "\"facing\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"up\",\"down\"],"
      "\"description\":\"direction the placing player looks (north=-z, east=+x, south=+z, west=-x, up, "
      "down). Stairs/doors face away from the placer like a player's placement; pistons and observers point "
      "back AT the placer, so facing:'north' makes a piston head point south and facing:'down' points it up "
      "(an observer watches the facing direction and outputs toward the placer).\"},"
      "\"half\":{\"enum\":[\"bottom\",\"top\"],\"description\":\"'top' for upside-down stairs/top-half slabs\"},"
      "\"attach\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"top\",\"bottom\"],"
      "\"description\":\"direction of the supporting neighbour for torches/ladders/buttons\"},"
      "\"rotation\":{\"type\":\"integer\",\"description\":\"raw rotation value; overrides facing/half/attach\"}},"
      "\"required\":[\"x\",\"y\",\"z\",\"block\"]}},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},\"required\":[\"blocks\"]}" },
    { "fill",
      "Fill an inclusive box (<=65536 cells) with one block; block:'air' clears. hollow:true writes only the shell. "
      "Use an exact name from list_blocks; a non-air fill over non-replaceable blocks is rejected with reason "
      "'occupied' — run a block:'air' fill over the box first to clear it. Replies after the writes land with "
      "the same per-cell statuses as place_blocks.",
      "{\"type\":\"object\",\"properties\":{" VEC3 ",\"block\":{\"type\":\"string\",\"description\":\"exact block name from list_blocks; 'air' clears\"},"
      "\"facing\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"up\",\"down\"],"
      "\"description\":\"direction the placing player looks; pistons/observers orient back at the placer (see place_blocks)\"},"
      "\"hollow\":{\"type\":\"boolean\",\"default\":false},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"y1\",\"z1\",\"x2\",\"y2\",\"z2\",\"block\"]}" },
    { "set_blocks",
      "Write a dense box (<=238328 cells, one chunk) straight into chunk storage — bypasses the block-update "
      "queue and placement rules entirely, so it's far cheaper per cell than fill/place_blocks for bulk "
      "imports and can't overflow the event queue. Takes a box like fill plus 'palette' (an array of exact "
      "block names from list_blocks) and 'cells' (a flat [palette_idx,rotation] pair for EVERY box cell, in "
      "get_blocks order: x outer, y middle, z inner). Every cell in the box is written — sparse writes need "
      "explicit air entries. Creative only. No occupied/support/pair checks — door uppers, bed heads and "
      "waterlogged halves are your cells to write. Replies immediately with {written,skipped,unloaded}; "
      "journaled for undo like other writes.",
      "{\"type\":\"object\",\"properties\":{" VEC3 ",\"palette\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},"
      "\"cells\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},"
      "\"relative\":{\"type\":\"boolean\",\"default\":false}},"
      "\"required\":[\"x1\",\"y1\",\"z1\",\"x2\",\"y2\",\"z2\",\"palette\",\"cells\"]}" },
    { "set_sparse",
      "Write scattered cells (<=8192 entries, applied in order) straight into chunk storage like set_blocks — "
      "bypasses the event queue and placement rules and relights once per touched chunk instead of once per "
      "cell, so it's the bulk path for sparse writes (imports, scene mirrors) where place_blocks would queue "
      "one block-update event per entry. Each entry is the place_blocks shape "
      "{x,y,z,block,facing?,half?,attach?,rotation?}; block:'air' removes. Writes replace occupants directly — "
      "no air-clear needed — and there are no occupied/support/pair checks, so door uppers, bed heads and "
      "waterlogged halves are the caller's cells. Same-position entries: the last wins immediately. Creative "
      "only. Replies immediately with {written,skipped,unloaded,cells,more} (cells lists failed positions like "
      "place_blocks). Journaled for undo.",
      "{\"type\":\"object\",\"properties\":{\"blocks\":{\"type\":\"array\",\"maxItems\":8192,\"items\":{\"type\":\"object\","
      "\"properties\":{\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},\"z\":{\"type\":\"integer\"},"
      "\"block\":{\"type\":\"string\",\"description\":\"exact block name from list_blocks; 'air' removes\"},"
      "\"facing\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"up\",\"down\"]},"
      "\"half\":{\"enum\":[\"bottom\",\"top\"]},"
      "\"attach\":{\"enum\":[\"north\",\"east\",\"south\",\"west\",\"top\",\"bottom\"]},"
      "\"rotation\":{\"type\":\"integer\",\"description\":\"raw rotation value; overrides facing/half/attach\"}},"
      "\"required\":[\"x\",\"y\",\"z\",\"block\"]}},\"relative\":{\"type\":\"boolean\",\"default\":false}},\"required\":[\"blocks\"]}" },
    { "undo",
      "Restore the cells an undo group wrote, skipping cells changed since. With no request_id undoes the "
      "most recent group.",
      "{\"type\":\"object\",\"properties\":{\"request_id\":{\"type\":\"integer\"}}}" },
    { "teleport",
      "Move the player to feet coords (display y). Creative mode only.",
      "{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}},"
      "\"required\":[\"x\",\"y\",\"z\"]}" },
    { "sync_mobs",
      "Synchronize ephemeral external entities as remote mobs. Each entry needs a stable key, exact mob type from the game "
      "(player/cow/chicken/pig/sheep/zombie/etc.), feet pos [x,y,z] in display-y world coordinates, plus optional yaw/pitch/name/collides "
      "and cosmetic held/armor/swinging state. "
      "Keys absent from the next call are removed unless remove_missing is false. These visual entities are session-only and vanish "
      "when the MCP agent disconnects.",
      "{\"type\":\"object\",\"properties\":{\"remove_missing\":{\"type\":\"boolean\",\"default\":true},"
      "\"mobs\":{\"type\":\"array\",\"maxItems\":256,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"key\":{\"type\":\"string\",\"maxLength\":96},\"type\":{\"type\":\"string\"},"
      "\"pos\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3},"
      "\"yaw\":{\"type\":\"number\",\"default\":0},\"pitch\":{\"type\":\"number\",\"default\":0},"
      "\"name\":{\"type\":\"string\",\"maxLength\":64},\"collides\":{\"type\":\"boolean\",\"default\":true},"
      "\"held\":{\"type\":[\"string\",\"null\"],\"description\":\"optional exact RepGame item shown in the avatar hand; null clears it\"},"
      "\"armor\":{\"type\":[\"array\",\"null\"],\"items\":{\"type\":[\"string\",\"null\"]},\"minItems\":4,\"maxItems\":4,\"description\":\"head,chest,legs,feet armor item names or null; array null clears all\"},"
      "\"swinging\":{\"type\":\"boolean\",\"description\":\"hold the remote avatar arm-swing animation\"},"
      "\"interactable\":{\"type\":\"boolean\",\"default\":false,\"description\":\"include this mirror in crosshair target_mob reports and consume local clicks without applying local damage/use\"}},"
      "\"required\":[\"key\",\"type\",\"pos\"]}}},\"required\":[\"mobs\"]}" },
    { "register_external_items",
      "Register session-scoped external items for later exact-name use in sync_items/sync_container/sync_player_inventory. "
      "Each entry needs a caller-stable key; name is normalized to RepGame's uppercase item-token form (default: the key's last "
      "path/colon segment), icon is an existing block-atlas texture name, and max_stack defaults to 64. Registration is idempotent "
      "by key; later item fields accept either the key or normalized name. External items are visual/inventory vocabulary only: "
      "they do not craft, eat, equip, place, or run local gameplay behavior.",
      "{\"type\":\"object\",\"properties\":{\"items\":{\"type\":\"array\",\"maxItems\":256,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"key\":{\"type\":\"string\",\"maxLength\":96},\"name\":{\"type\":\"string\",\"maxLength\":64},"
      "\"icon\":{\"type\":\"string\",\"description\":\"existing texture name such as iron_sword, bread, or wool_colored_gray\"},"
      "\"max_stack\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":127,\"default\":64}},"
      "\"required\":[\"key\"]}}},\"required\":[\"items\"]}" },
    { "sync_items",
      "Synchronize ephemeral external ground items as dropped-item entities. Each entry needs a stable key, exact RepGame item name, "
      "bottom-center pos [x,y,z] in display-y world coordinates, and count. Keys absent from the next call are removed unless "
      "remove_missing is false. These visual entities are session-only, never locally collectable, and vanish when the MCP agent disconnects.",
      "{\"type\":\"object\",\"properties\":{\"remove_missing\":{\"type\":\"boolean\",\"default\":true},"
      "\"items\":{\"type\":\"array\",\"maxItems\":256,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"key\":{\"type\":\"string\",\"maxLength\":96},\"item\":{\"type\":\"string\"},"
      "\"pos\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3},"
      "\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":4096}},"
      "\"required\":[\"key\",\"item\",\"pos\",\"count\"]}}},\"required\":[\"items\"]}" },
    { "sync_arrows",
      "Synchronize ephemeral external projectiles as remote arrow/fireball/ender-pearl visuals. Each entry needs a stable key and center "
      "pos [x,y,z] in display-y world coordinates; optional vel [x,y,z] is blocks/tick and drives orientation/dead-reckoning, and kind is "
      "arrow, fireball, or ender_pearl (default arrow). Keys absent from the next call are removed unless remove_missing is false. These "
      "visual entities are session-only, never collide or damage, and vanish when the MCP agent disconnects.",
      "{\"type\":\"object\",\"properties\":{\"remove_missing\":{\"type\":\"boolean\",\"default\":true},"
      "\"arrows\":{\"type\":\"array\",\"maxItems\":256,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"key\":{\"type\":\"string\",\"maxLength\":96},\"kind\":{\"type\":\"string\",\"enum\":[\"arrow\",\"fireball\",\"ender_pearl\"]},"
      "\"pos\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3},"
      "\"vel\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3}},"
      "\"required\":[\"key\",\"pos\"]}}},\"required\":[\"arrows\"]}" },
    { "sync_container",
      "Overwrite a single chest's 27 slots from exact RepGame item names for read-only-style external container mirrors. pos is the chest cell "
      "(display y); items are {slot,item,count}. Unspecified slots are cleared, and contents are cleared again when the MCP agent disconnects. "
      "Use a dedicated ephemeral chest: this deliberately overwrites any prior contents and RepGame's normal chest UI can still mutate them between syncs.",
      "{\"type\":\"object\",\"properties\":{\"pos\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3},"
      "\"items\":{\"type\":\"array\",\"maxItems\":27,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":26},\"item\":{\"type\":\"string\"},"
      "\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":4096}},"
      "\"required\":[\"slot\",\"item\",\"count\"]}}},\"required\":[\"pos\",\"items\"]}" },
    { "sync_player_inventory",
      "Overwrite the player's own hotbar + survival grid + armor slots from exact RepGame item names for external inventory mirrors "
      "(the 2009scape bridge). items are {slot,item,count} over the flattened space 0..9 = hotbar, 10..36 = survival grid; unspecified "
      "slots are cleared. armor is {slot,item} over the 4 worn slots (0 head, 1 chest, 2 legs, 3 feet) — one piece each, must be an armor "
      "item for that slot; unspecified slots are cleared. Omit either array to leave it alone. The player's prior contents are restored "
      "when the agent disconnects and a save while mirrored keeps the pre-mirror contents, not the mirror's.",
      "{\"type\":\"object\",\"properties\":{"
      "\"items\":{\"type\":\"array\",\"maxItems\":37,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":36},\"item\":{\"type\":\"string\"},"
      "\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":4096}},"
      "\"required\":[\"slot\",\"item\",\"count\"]}},"
      "\"armor\":{\"type\":\"array\",\"maxItems\":4,\"items\":{\"type\":\"object\",\"properties\":{"
      "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":3},\"item\":{\"type\":\"string\"}},"
      "\"required\":[\"slot\",\"item\"]}}}}" },
    { "sync_player_health",
      "Set the local player's health from an authoritative external current/max hitpoints pair (the 2009scape bridge). "
      "The current/max ratio is mapped onto RepGame's 10-heart row and rounded to the nearest half heart; any positive "
      "current hitpoints keeps at least a half heart. This is a display/state synchronization tool: it does not apply "
      "damage, trigger the death screen, or play hurt feedback.",
      "{\"type\":\"object\",\"properties\":{"
      "\"current\":{\"type\":\"number\",\"minimum\":0},\"max\":{\"type\":\"number\",\"exclusiveMinimum\":0}},"
      "\"required\":[\"current\",\"max\"]}" },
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
