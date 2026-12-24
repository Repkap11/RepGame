#pragma once

// McpState — the RepGameState member behind the opt-in MCP attach server
// (docs/mcp.md). Kept deliberately light: no nlohmann, no thread/socket
// headers — the listener lives behind the McpTransport pimpl and the
// JSON stays inside src/common/mcp/*.cpp.

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "common/armor.hpp"               // ARMOR_SLOT_COUNT
#include "common/block_types.hpp"
#include "common/constants_inventory.hpp" // HOTBAR_*/SURVIVAL_* slot counts

// Sockets, the listener thread and the mutex-guarded line queues. Defined
// inside src/common/mcp/mcp_transport.cpp; nullptr while /mcp is off.
struct McpTransport;

// One journaled cell an agent write touched. `prev` is the state the cell
// held before the write was scheduled; `wrote` is what it actually
// became — the intended state for plain cells, the live (possibly
// event-adjusted) state for placements, whatever landed for pair
// partners (door uppers, bed heads). `consumed_item` is the survival item
// taken for the cell (LAST_BLOCK_ID = none) — undo refunds it. Undo
// restores `prev` only where the live cell still equals `wrote`.
struct McpJournalCell {
    glm::ivec3 pos;
    BlockState prev;
    BlockState wrote;
    bool has_wrote;
    int consumed_item;
};

// An undo group. Group 0 is the implicit "direct" group for edits made
// outside any request; groups 1.. belong to /ai requests (id == the
// request id). A group stays open while its request is active; undo
// replays it in reverse cell order.
struct McpUndoGroup {
    int id;
    std::string label;
    bool closed;
    int say_used; // say lines already spent against this group's cap
    std::vector<McpJournalCell> cells;
};

// A tools/call whose reply waits for the post-drain verification: writes
// are scheduled with delay 0 (landing in the next block-update drain),
// and mcp::tick compares each cell's live state once the tick that
// scheduled them has passed.
struct McpPendingCall {
    long long sock_id;     // the shim's request id on the socket
    int gen;               // the shim generation it belongs to (replies
                           // to a replaced shim are dropped, but deferred
                           // writes still verify + journal)
    bool no_reply;         // gen died before the reply — verify only
    bool chat_report;      // /ai undo: report the result in local chat
    long scheduled_tick;
    // true for undo replays (summary wording differs; no extra journal).
    bool is_undo;
    // The undo group this call's journal entries went into — pair
    // partners' `wrote` is filled from journal_start at verify time, so a
    // second batch scheduled before the first verifies doesn't have its
    // own partner cells prematurely filled.
    int group_id;
    size_t journal_start = 0;
    struct Cell {
        glm::ivec3 pos;
        BlockState wanted;
        // Journal index of the primary cell (writes only) — verify stores
        // the live, possibly event-adjusted state there for undo.
        size_t journal_idx;
        // The survival item this cell costs (write) or refunds (undo);
        // LAST_BLOCK_ID = free.
        int item;
        // -1: this cell never got scheduled (chunk unloaded or unknown
        // block) — its per-cell status was fixed at schedule time.
        int status; // 0 = pending, 1 = unloaded, 2 = missing_material
    };
    std::vector<Cell> cells;
};

// One queued /ai prompt (FIFO, capped at 8).
struct McpRequest {
    int id;
    std::string prompt;
};

// A parked next_request call: replies the moment a request lands or the
// deadline passes, whichever first.
struct McpWaiter {
    long long sock_id = 0; // 0 = nobody parked
    int gen = 0;
    long deadline_tick = 0;
};

// One agent-driven remote mob synced through sync_mobs. `type` is the
// MobType enum as an int so this state header stays independent of mobs.hpp.
struct McpSyncedMob {
    uint32_t uid = 0;
    int type = 0;
};

// One agent-driven dropped-item mirror synced through sync_items. `item`
// is the ItemID as an int so this state header stays independent of item.hpp.
struct McpSyncedItem {
    uint32_t id = 0;
    int item = 0;
};

// One agent-driven projectile mirror synced through sync_arrows. `kind`
// is 0 arrow, 1 fireball, 2 ender pearl so this header stays independent
// of the arrow wire flags.
struct McpSyncedArrow {
    uint32_t id = 0;
    int kind = 0;
};

// The player's real hotbar + survival grid + armor contents, stashed when
// sync_player_inventory first overwrites them so an external inventory
// mirror never destroys the player's own items. Restored when the owning
// shim generation retires; while `present` the player.dat save writes this
// stash instead of the live (mirrored) contents.
struct McpStashedInventory {
    bool present = false;
    InventorySlot hotbar[ HOTBAR_WIDTH * HOTBAR_HEIGHT ];
    InventorySlot survival[ SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT ];
    InventorySlot armor[ ARMOR_SLOT_COUNT ];
};

struct McpState {
    // The /mcp on|off toggle, persisted as mcp_enabled in player.dat.
    // `transport` non-null is the live state; `enabled` is the wanted one
    // (they differ only while a start is failing).
    bool enabled = false;
    McpTransport *transport = nullptr;
    // The bound socket path (for /mcp status).
    std::string socket_path;
    // The shim generation the session state below belongs to — a new
    // shim (or a disconnect) makes tick retire it.
    int gen = 0;
    // The attached agent's clientInfo from the {"hello":...} line —
    // empty while no shim is connected.
    std::string client_name;
    std::string client_version;
    // The 2009scape voxel bridge (tools/repgame_bridge.py) names itself
    // "2009scape-bridge" at attach; while set, chat_submit mirrors each
    // submitted line onto the socket as an {"event":"chat"} line so the
    // bridge can relay it into the other game's chat.
    bool chat_bridge = false;
    // Newest at the back, capped at 16 groups (session-only, never saved).
    std::deque<McpUndoGroup> undo_groups;
    std::deque<McpPendingCall> pending_calls;
    // Survival items earmarked by scheduled-but-unverified write calls —
    // a second batch budgets against stock minus these so concurrent
    // place_blocks/fill calls can't spend the same item twice. Released
    // when the call verifies (consumed or not).
    std::unordered_map<int, int> reserved_items;
    // /ai prompts waiting for an agent (max 8).
    std::deque<McpRequest> request_queue;
    int next_request_id = 1;
    // The request the agent is working on (0 = none); its undo group is
    // undo_groups' open entry with id == active_request_id.
    int active_request_id = 0;
    std::string active_prompt;
    // Tick the active request started (HUD elapsed clock).
    long active_start_tick = 0;
    // HUD line 2 while a request runs: `activity` is derived from the
    // agent's own tool calls (mcp_server.cpp), `status_text` from the
    // `status` tool. Both clear on request start/finish.
    std::string activity;
    std::string status_text;
    // Post-request badge state: the full badge line ("AI done[: x]" or
    // "AI stopped by player"), shown until done_until_tick; done_warn
    // picks the Warn tone (the stop case). Cleared on request start.
    std::string done_text;
    bool done_warn = false;
    long done_until_tick = 0;
    // After /ai stop: edit tools refuse with "cancelled by player" until
    // the agent calls next_request again.
    bool edits_cancelled = false;
    McpWaiter waiter;
    // Stable external key -> ephemeral remote mob for sync_mobs. These are
    // session-only visual entities; a shim replacement/disconnect removes them.
    std::unordered_map<std::string, McpSyncedMob> synced_mobs;
    // Stable external key -> ephemeral remote dropped item for sync_items.
    std::unordered_map<std::string, McpSyncedItem> synced_items;
    // Stable external key -> ephemeral remote projectile for sync_arrows.
    std::unordered_map<std::string, McpSyncedArrow> synced_arrows;
    // Chest positions whose contents were overwritten through sync_container.
    // They are cleared when the owning shim disconnects; the caller is
    // responsible for using dedicated/ephemeral chest blocks.
    std::vector<glm::ivec3> synced_containers;
    // Pre-mirror player inventory stash — see McpStashedInventory.
    McpStashedInventory stashed_inventory;
    // Tick the parked next_request was last seen alive (parked or
    // released) — the badge's "listening" grace covers the re-poll gap
    // between next_request timeouts (-1: no waiter has ever parked).
    long waiter_last_tick = -1;
    // Reply lines that had nowhere to go (no transport — unit tests read
    // them here; never populated on a real socket).
    std::deque<std::string> test_outbox;
};
