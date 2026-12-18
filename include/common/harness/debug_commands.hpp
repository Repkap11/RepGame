#pragma once
#include <string>
#include <glm/glm.hpp>

#include "common/block.hpp" // BlockID, ItemID
#include "common/mobs.hpp" // MobType
#include "common/chunk_loader.hpp"
#include "common/container.hpp" // NetContainerKindDef, ContainerContents

struct RepGameState;

// World-action commands shared between the mp-test ctl parser
// (src/common/mp_test.cpp) and the script runner
// (src/common/harness/script.cpp, REPGAME_SCRIPT). Both call into
// `dbgcmd::*`; mp_test keeps its own line parsing/event stream and the
// script runner reports through results::event/assert_ instead. Each
// mutating function reports failures via `err` and returns false so the
// caller picks the error channel.
namespace dbgcmd {
// Block/item name lookup (every defined block name plus pure item names,
// case-insensitive; LAST_BLOCK_ID on miss). block_from_name additionally
// accepts a numeric id.
ItemID item_from_name( const char *name );
BlockID block_from_name( const char *name );
MobType mob_from_name( const char *name );
// True when the terrain loader and light queues have no work outstanding —
// the shared settle predicate behind wait_idle, fly settle and capture
// settle.
bool loader_idle( const ChunkLoader &loader );

void goto_( RepGameState &state, const glm::dvec3 &pos );
bool drop( RepGameState &state, const char *item, int count, const glm::dvec3 &pos, const glm::dvec3 &vel, std::string *err );
bool mob( RepGameState &state, const char *type, const glm::dvec3 &pos, std::string *err );
bool cart( RepGameState &state, const glm::dvec3 &pos, const glm::dvec2 &vel_xz, std::string *err );
// Spawn a vehicle of the named type ("minecart", "oak_boat", ...) — the
// generic form of `cart`.
bool vehicle( RepGameState &state, const char *type_name, const glm::dvec3 &pos, const glm::dvec2 &vel_xz, float yaw, std::string *err );
// Mount the nearest cart within `max_dist` of the player, or dismount.
bool ride( RepGameState &state, double max_dist, std::string *err );
bool dismount( RepGameState &state, std::string *err );
bool hit( RepGameState &state, unsigned long long net_id, std::string *err );
// Right-click feed on the mob nearest `pos` (empty `item` picks the type's
// first breed food); mirrors route through ENTITY_ACTION/NET_ACTION_FEED.
bool feed( RepGameState &state, const glm::dvec3 &pos, const char *item, std::string *err );
// Right-click shear on the shearable mob nearest `pos` (shears held);
// mirrors route through ENTITY_ACTION/NET_ACTION_SHEAR.
bool shear( RepGameState &state, const glm::dvec3 &pos, std::string *err );
bool fall( RepGameState &state, const char *item, const glm::ivec3 &pos, std::string *err );
bool tnt( RepGameState &state, const glm::vec3 &center, std::string *err );
// `shoot fx fy fz dx dy dz` — releases an arrow from (f) along (d) at full
// draw speed, like a bow release (dir normalized; causer-simulated spawn
// announcement included).
bool shoot( RepGameState &state, const glm::dvec3 &from, const glm::dvec3 &dir, std::string *err );
bool setblock( RepGameState &state, const glm::ivec3 &pos, const char *block_name, std::string *err, unsigned char rotation = 0 );
// Inclusive box; refuses volumes > 65536 cells.
bool fill( RepGameState &state, const glm::ivec3 &a, const glm::ivec3 &b, const char *block_name, std::string *err );
// Container kind lookup by name ("chest"/"furnace"), nullptr on miss.
const NetContainerKindDef *container_from_name( const char *name );
// CONTAINER_* drivers: copen/cclose subscribe on the server; cset writes
// the slot optimistically into World then sends SET_SLOT (same shape as the
// UI drag paths — the server either accepts and relays it to other viewers
// or pushes a correcting CONTENTS snapshot back).
bool copen( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, std::string *err );
bool cclose( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, std::string *err );
bool cset( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, int slot, const char *item, int count,
           std::string *err );
// Fills `out` with the world-owned contents at `pos` (exact-arity empties
// when nothing is stored); *is_container reports the live block. False only
// when the chunk the container would live in isn't loaded.
bool cprobe( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, ContainerContents *out, bool *is_container,
             std::string *err );
// `mode survival|creative`; force_survival (when non-null) also reasserts
// the mode each tick (mp_test semantics).
bool mode( RepGameState &state, const char *name, bool *force_survival, std::string *err );
// `peaceful on|off` — off makes the player targetable by hostile mobs.
bool peaceful( RepGameState &state, const char *name, std::string *err );
// `fly on|off` — toggles input.player_flying (the F key's flag), so scripted
// runs can drop a spawned-flying player (flat worlds) to the ground.
bool fly( RepGameState &state, const char *name, std::string *err );
// `swing on|off` — pin/release the left mouse button's held state so the
// world-aimed arm swing (HeldSwing + NET_PLAYER_FLAG_SWINGING) runs in
// scripted/headless clients. A real button event still overrides it.
bool swing( RepGameState &state, const char *name, std::string *err );
// `camera first|back|front` — sets input.camera_mode, the F5 / pause-menu
// "Camera" cycle's state. VR and capture mode override it at render time.
bool camera( RepGameState &state, const char *name, std::string *err );
void set_time( RepGameState &state, long ticks );
// `weather <clear|overcast> [seconds]` — server-authoritative in
// multiplayer (sends the WEATHER set request; the broadcast snap applies
// it), applied directly in singleplayer. `seconds` null/omitted = the
// profile default duration.
bool set_weather( RepGameState &state, const char *kind_name, const char *seconds, std::string *err );
// `give <item> [count]` adds to the hotbar like a real pickup; `slot N`
// selects a hotbar slot. Both refresh the held-item overlay.
bool give( RepGameState &state, const char *item_name, int count, std::string *err );
bool slot( RepGameState &state, int slot, std::string *err );
// `armor <head|chest|legs|feet|0-3> <item|none>` writes an equipment slot
// directly; only items valid for the slot are accepted.
bool armor( RepGameState &state, const char *slot_name, const char *item_name, std::string *err );
} // namespace dbgcmd
