#pragma once

// The whole client game state RepGame owns, and the named pieces it's
// composed of (player_state.hpp, ui_state.hpp, vr_state.hpp).
// RepGame.hpp is the API; this header is the data.

#include <unordered_map>
#include <unordered_set>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

// GameMode must exist before any UI header is pulled (ui_overlay.hpp's
// draw() signature takes it) — same role the old RepGame.hpp's early
// typedef played.
#include "common/player_data.hpp"

#include "common/chat.hpp"

#include <entt/entity/registry.hpp>
#include "common/RenderChain.hpp"
#include "common/RenderLink.hpp"

#include "common/utils/map_storage.hpp"
#include "common/chunk_loader.hpp"
#include "common/world.hpp"
#include "common/multiplayer.hpp"
#include "common/BlockUpdateQueue.hpp"
#include "common/crafting.hpp"
#include "common/input.hpp"
#include "common/armor.hpp"
#include "common/game/ui_state.hpp"
#include "common/hotbar.hpp"
#include "common/survival_inventory.hpp"
#include "common/renderer/texture.hpp"
#include "common/game/player_state.hpp"
#include "common/game/vr_state.hpp"
#include "common/game/mcp_state.hpp"
#include "common/portal.hpp"
#include "common/weather.hpp"

struct ScreenState {
    float width;
    float height;
    glm::mat4 proj;
    glm::mat4 ortho;
    glm::mat4 ortho_center;
};

struct RepGameState {
    // World and session simulation.
    MapStorage map_storage;
    World world;
    Multiplayer multiplayer;
    BlockUpdateQueue blockUpdateQueue;
    // The redstone clock's queue: tick_number fields here are in MC game
    // ticks (redstone_tick_now), not physics ticks.
    BlockUpdateQueue redstoneQueue;
    GameMode game_mode;
    // True while REPGAME_2009SCAPE terrain streaming owns this world: the
    // game is locked to survival hearts as a display layer for the bridge,
    // player.dat persistence is off, and RepGame-local damage is disabled.
    bool bridge_mode = false;
    // Peaceful (default) = hostile mobs never target the local player;
    // hostile = they do. Game mode no longer factors in (see
    // RepGame::player_targetable). Persisted in player.dat.
    bool peaceful;
    // Requested display name, sent as PLAYER_NAME once WELCOME lands and
    // re-sent on /name; the server-accepted spelling lives in
    // multiplayer.player_names. Persisted in player.dat.
    std::string player_name;
    // Session chat log (net frames + local lines feed it; the chat UI
    // only reads it). Session-only — never persisted.
    ChatLog chat;
    long tick_number;
    // Day/night clock in ticks (see DAY_LENGTH_TICKS in light.hpp).
    // Persisted in player.dat via PlayerData::world_time.
    long world_time;
    // Weather state (weather.hpp): ticked by the local authority in
    // singleplayer, counted down between server syncs in multiplayer.
    WeatherState weather;
    // xorshift32 state for weather_tick's kind/duration rolls; seeded from
    // world_time on first use.
    uint32_t weather_rng = 0;
    // Fresh spawns (no player.dat) start on the terrain-height estimate but
    // can't see structure blocks until the spawn column is generated. While
    // true, RepGame::tick waits for the column to load and snaps the player
    // onto the topmost colliding block.
    bool spawn_pending;
    // Respawn point set by right-clicking a bed (repgame_try_sleep —
    // docs/player.md). While spawn_point_set, spawn_pending/resolve_pending_spawn
    // target this column instead of the (0,0) world spawn; a missing or
    // obstructed bed clears it back to the world spawn. Persisted in
    // player.dat.
    glm::ivec3 spawn_point;
    bool spawn_point_set;
    // /spawn (chat_commands.cpp): a pending spawn aimed at the (0,0) world
    // column that ignores spawn_point_set — the recorded bed point survives
    // the teleport. Cleared when the spawn resolves or repgame_respawn
    // retargets the pending spawn.
    bool spawn_world_pending;
    double frame_rate;
    // Pressure plates with a live PressurePlateEvent check chain. Positions
    // are added when the player steps on a plate and removed by the event
    // when nobody is on it (or it was broken/unloaded), so exactly one check
    // chain exists per plate.
    std::unordered_set<glm::ivec3> watched_pressure_plates;
    // Containers this player broke while connected to a server: the server
    // answers the block removal with a CONTAINER_CONTENTS snapshot used for
    // looting, so contents are never lost to a client that never opened it.
    std::unordered_set<glm::ivec3> pending_container_loot;
    // Natural leaves with a decay check queued: added when a neighbor change
    // may have removed their supporting log, erased by the LeafDecayEvent
    // when it fires. At most one check is queued per leaf.
    std::unordered_set<glm::ivec3> pending_leaf_decay;
    // Fluid cells with a FluidUpdateEvent queued: added when a face neighbor
    // changed (or a random tick rescues a flow frozen by chunk unload),
    // erased by the event when it fires. At most one update per fluid cell.
    std::unordered_set<glm::ivec3> pending_fluid_updates;
    // Repeater cells with a RepeaterEvent queued: added when a neighbor
    // change left the input disagreeing with the output (or the event
    // re-arms itself for pulse extension), erased when the event fires.
    // At most one pending tick per repeater.
    std::unordered_set<glm::ivec3> pending_repeater_ticks;
    // Observer cells with an ObserverEvent queued: added when a watched
    // cell changes (observer_notify_change) or the event re-arms itself
    // for the off-half of the pulse, erased when the event fires.
    std::unordered_set<glm::ivec3> pending_observer_ticks;
    // Cells written since the last drain-end redstone settle: added by
    // queue_neighbor_block_updates (every power-affecting write funnels
    // through it), consumed by redstone_settle at the end of
    // repgame_drain_block_updates. The settle recomputes the seeded
    // neighborhoods synchronously to their power/shape fixed point —
    // wire is instant, only gates keep queued delays (docs/redstone.md).
    std::unordered_set<glm::ivec3> redstone_dirty_seeds;
    // Simulation-authority tallies (mp_test `sim` dump fields): events the
    // drains executed vs discarded because their target cell isn't locally
    // owned. Session-scoped.
    long sim_events_run = 0;
    long sim_events_dropped = 0;
    // Gate cells (torches/repeaters) queued by the load-time revival scan
    // for a later, confirmed re-evaluation (redstone_persist). `seen` is
    // the cell state the scan observed — a changed cell means someone is
    // actively simulating it and the candidate is dropped.
    // `first_seen_gt` is when the confirmation window started (reset
    // while inputs are unloaded); `unloaded_since_gt` tracks how long the
    // cell has waited on an unloaded frontier (-1 = all inputs loaded),
    // giving the staleness cap a clock first_seen_gt's resets can't.
    struct RevivalCandidate {
        BlockState seen;
        long first_seen_gt;
        long unloaded_since_gt;
    };
    std::unordered_map<glm::ivec3, RevivalCandidate> redstone_revival_candidates;
    // Cells mid piston slide, keyed by the MOVING_PISTON cell they hold.
    // The map keeps the carried block's full state (repeater delay, power)
    // that a cell can't encode — the cell itself only stores {display_id,
    // rotation} as a persistence-safe fallback. `base` ties movers to their
    // piston so a reverse can finish the move first; `body_id` is the
    // BODY_PISTON kinematic drawing the slide (0 = none).
    struct PistonMove {
        BlockState carried;
        glm::ivec3 base;
        uint32_t body_id;
    };
    std::unordered_map<glm::ivec3, PistonMove> piston_moves;
    // Cells a piston move landed on during the current redstone tick (dst ->
    // base), cleared by repgame_drain_block_updates once redstone_tick_now
    // moves past piston_landed_gt. A retract edge fires after the batched
    // land events — in the drain-end settle, or a drain later via the
    // queued PistonEvent (several drains share one gt) — so a power drop
    // arriving the gt the extension lands would otherwise look settled. MC
    // runs block events before block entities finish moving, so the
    // block-drop check must count them.
    std::unordered_map<glm::ivec3, glm::ivec3> piston_landed;
    long piston_landed_gt = -1;

    // Last redstone tick the hopper sim ran (repgame_tick_containers edges
    // it against redstone_tick_now — the sim runs once per MC game tick).
    long hopper_last_gt = -1;

    // Local player: input, camera, block interaction, and the player's own
    // inventories (persisted in player.dat; the panels in `ui` render them).
    Input input;
    CameraState camera;
    PlayerVitals vitals;
    // Nether portal dwell/cooldown — portal.hpp, ticked by repgame_portal_tick.
    PortalState portal;
    Hotbar hotbar;
    SurvivalInventory survival_inventory;
    // Equipped armor pieces, one slot per ArmorSlot (armor.hpp); reduces
    // incoming damage in player_damage, persisted in player.dat.
    InventorySlot armor[ ARMOR_SLOT_COUNT ];
    BlockSelection block_selection;
    BlockMining block_mining;
    HeldSwing held_swing;

    // Display state and the block-atlas texture.
    ScreenState screen;
    Texture blocksTexture;

    // The opt-in MCP attach server (docs/mcp.md): /mcp on|off, the bound
    // socket, the attached agent, the undo journal and deferred write
    // calls. Session-only except `enabled`, persisted as mcp_enabled.
    McpState mcp;

    // Panels, overlays, and the dragged-slot cursor.
    UiState ui;

    // OpenXR session state.
    VrState vr;
};
