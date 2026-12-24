#pragma once

class World;
struct RepGameState;
struct NetContainerLeaseEntry;
struct SkyParams;

#include <set>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "common/container.hpp"
#include "common/world_draw_quality.hpp"
#include "chunk_loader.hpp"
#include "common/multiplayer_avatars.hpp"
#include "common/block_debris.hpp"
#include "common/heart_particles.hpp"
#include "common/arrows.hpp"
#include "common/block_bodies.hpp"
#include "common/block_instance_batch.hpp"
#include "common/item_entities.hpp"
#include "common/vehicles.hpp"
#include "common/mobs.hpp"
#include "common/precipitation.hpp"
#include "common/renderer/full_screen_quad.hpp"
#include "common/world_text.hpp"

class World {
    friend class RepGame;
    friend class Multiplayer;
    friend class MobManager;
    friend int test_mobs( );
    friend int test_farming( );
    friend int test_grass( );
    friend int test_grass_persist( );
    friend int test_weather_ticks( );
    friend int test_cake( );
    friend void test_setup_world( World &world );
    friend void test_setup_chunk( World &world, const glm::ivec3 &chunk_pos );
    friend int test_dimension( );

    friend int test_lighting( );
    friend int test_container_lease( );
    friend int test_async_remesh( );
    friend int test_chunk_diff_gate( );
    friend int test_chunk_diff_stale( );
    friend int test_falling_blocks( );
    friend int test_arrows( );
    friend int test_furnace( );
    friend int test_redstone_revival( );
    friend int test_redstone_revival_stable( );
    friend int test_redstone_revival_frontier( );
    friend int test_timer_sidecar( );
    friend int test_observer_timer_sidecar( );
    friend int test_piston_orphan_rescue( );
    friend int test_sim_authority( );
    // Portal travel's readiness gate (portal_travel.cpp) — needs the
    // private ChunkLoader handle for the active-window/live-chunk check.
    friend bool portal_destination_ready( RepGameState &state, int &unmet );

    ChunkLoader chunkLoader;
    // Chunks a write_bulk_cell batch touched since the last
    // finish_bulk_writes (which also clears it) — see those two methods.
    std::unordered_set<Chunk *> bulk_touched;
    // World-owned xorshift state for random ticks — kept off rand() so debug
    // callers seeding rand() can't perturb growth timing.
    uint32_t random_tick_state = 0x243F6A88u;
    // Back-pointer to the owning RepGameState's Multiplayer, bound after
    // world.init(): lets an edit into a not-yet-live slot queue itself as a
    // pending diff so it lands at the next load's finalize (the sender's own
    // BLOCK_UPDATE never loops back from the server).
    Multiplayer *multiplayer = nullptr;
    // Back-pointer to the world's MapStorage (bound in init): render()
    // holds its chunk_io_enabled gate to multiplayer_mode() &&
    // !scene_source_enabled() so chunk and container files are only
    // touched in local non-bridge sessions.
    MapStorage *map_storage = nullptr;
    // Chunks finalized since the last drain, queued for the redstone
    // load-time convergence scan (redstone_revive_chunk) — pushed by the
    // adoption loop in render(), drained at the top of
    // repgame_drain_block_updates where RepGameState is available.
    std::vector<glm::ivec3> redstone_revival_pending;
    Renderer renderer;
    SkyBox skyBox;
    MultiplayerAvatars multiplayer_avatars;
    BlockDebris blockDebris;
    HeartParticles heartParticles;
    VertexBufferLayout vbl_block;
    VertexBufferLayout vbl_coords;
    VertexBufferLayout vbl_object_vertex;
    VertexBufferLayout vbl_object_position;
    VertexBufferLayout vbl_debris_instance;
    VertexBufferLayout vbl_primed_tnt_instance;
    VertexBufferLayout vbl_block_object_instance;
    VertexBufferLayout vbl_mob_instance;
    VertexBufferLayout vbl_item_instance;
    Texture reflectionTexture;
    Texture blockTexture;
    Texture fogTexture;
    Texture skyColorTexture;
    Texture depthStencilTexture;
    // Mob skins: one 64x64 layer per MOB_SKIN_*, nearest filtering, no mips
    // (tiny UV islands would bleed). MobManager draws through this array.
    Texture mobsTexture;
    // Copy of the scene depth used by the water shader for screen-space
    // reflections. Filled by a depth blit into depthFrameBuffer after the
    // scene pass (multisample depth-stencil views and split depth/stencil
    // attachments are unsupported on some drivers).
    Texture depthTexture;
    FrameBuffer frameBuffer;
    FrameBuffer depthFrameBuffer;
    int fboWidth = 0;
    int fboHeight = 0;
    FullScreenQuad fullScreenQuad;
    MouseSelection mouseSelection;
    WorldTextRenderer worldText;
    Shader object_shader;
    Shader debris_shader;
    Shader primed_tnt_shader;
    Shader block_object_shader;
    Shader mob_shader;
    Shader heart_shader;
    Shader item_sprite_shader;
    Shader precip_shader;
    // Rain/snow field around the camera + its occlusion/snow map
    // (include/common/precipitation.hpp). tick_map runs per frame; the
    // instanced draw lands after the translucent pass in World::draw.
    Precipitation precipitation;
    // FLUID_MEDIUM_* screen wash for the last World::draw (fully submerged
    // eye only). The in-hand item draws after the framebuffer composite, so
    // it applies this wash in-shader on every quality tier.
    int screen_wash_medium = 0;

    int can_fixup_chunk( const Chunk &chunk, const glm::ivec3 &offset ) const;
    void fixup_chunk( const Chunk &chunk, const glm::ivec3 &offset, const glm::ivec3 &pos, const BlockState &blockState );

    // Grass random tick: grass_covered gates both the covered-grass death
    // and target eligibility; grass_random_tick runs one source cell's tick.
    bool grass_covered( const glm::ivec3 &pos ) const;
    void grass_random_tick( RepGameState &state, const glm::ivec3 &world_pos, const BlockState &cell );
    // Weather random tick: freezing cold-open still water ices over
    // (shoreline inward), and rain fills an open-sky empty cauldron.
    void weather_random_tick( RepGameState &state, const glm::ivec3 &world_pos, const BlockState &cell );

  public:
    // Crop random tick: advances one stage of the cell's crop_next chain
    // in place — a natural write that notifies watching observers itself
    // (the neighbour queue stays out of random ticks).
    void crop_random_tick( RepGameState &state, const glm::ivec3 &world_pos, const BlockState &cell );
    // Drains redstone_revival_pending: re-converges redstone in chunks
    // finalized since the last drain and restores their timer events
    // (redstone_persist). Runs at the top of repgame_drain_block_updates.
    void redstone_drain_revival( RepGameState &state );
    // Client-local mob simulation and rendering (REPGAME_MOBS=0 disables).
    MobManager mobs;
    BlockState get_loaded_block( const glm::ivec3 &block_pos ) const;

    // Non-const: block edits seed the light propagation queues on chunkLoader.
    void set_loaded_block( const glm::ivec3 &block_pos, BlockState blockState );
    // Like set_loaded_block but restores the owning chunk's player_edited
    // flag: used by natural growth (random ticks), which isn't a player edit.
    void set_loaded_block_natural( const glm::ivec3 &block_pos, BlockState blockState );

    // Bulk direct-storage writes (the MCP set_blocks tool and large undo
    // replays): write_bulk_cell does the same cell mutation + neighbour
    // apron propagation as set_loaded_block, but defers that call's
    // per-cell bookkeeping — dirty/save flags, repop queueing, lighting —
    // to finish_bulk_writes, which marks each touched chunk once and
    // relights it wholesale instead of one light recheck per cell.
    // Returns false when the home chunk isn't loaded/live; an unloaded
    // apron neighbour just skips its copy. No placement, pair, loot or
    // hopper handling — raw cell data.
    bool write_bulk_cell( const glm::ivec3 &block_pos, const BlockState &blockState );
    void finish_bulk_writes( );

    // Chest containers. Contents for the chest at block_pos, or nullptr when
    // the block isn't a chest, its chunk isn't loaded, or no contents exist.
    const ChestContents *get_chest_contents( const glm::ivec3 &block_pos ) const;
    // Same, but creates an empty entry when the block is a chest with none.
    ChestContents *get_or_create_chest_contents( const glm::ivec3 &block_pos );
    // Optimistic per-slot write; false when not a chest / chunk unloaded.
    bool set_chest_slot( const glm::ivec3 &block_pos, int slot, const InventorySlot &value );
    // Full-state write (CONTAINER_CONTENTS packet / local open); null when not a chest.
    void set_chest_contents( const glm::ivec3 &block_pos, const ChestContents &contents );

    // Double-chest pair resolution. If the block at pos is one half of a
    // consistent latch pair (complementary halves, shared yaw), fills
    // left_pos / right_pos with the two cell positions — left_pos is the
    // pair's LEFT_LATCH cell, which fills the merged UI's top rows — and
    // returns true. A plain CHEST or an orphan half returns false and opens
    // as a single chest.
    bool get_chest_pair( const glm::ivec3 &pos, glm::ivec3 &left_pos, glm::ivec3 &right_pos ) const;
    // A chest-family block with no consistent partner: a plain CHEST or an
    // orphan half. Merge candidates are exactly these on the lateral axis.
    bool chest_is_unpaired( const glm::ivec3 &pos ) const;

    // Furnace containers — same shape as the chest API above. The lit
    // (LIT_FURNACE) and unlit (FURNACE) blocks share one contents entry.
    const FurnaceContents *get_furnace_contents( const glm::ivec3 &block_pos ) const;
    FurnaceContents *get_or_create_furnace_contents( const glm::ivec3 &block_pos );
    // Optimistic per-slot write; false when not a furnace / chunk unloaded.
    bool set_furnace_slot( const glm::ivec3 &block_pos, int slot, const InventorySlot &value );
    // Full-state write (CONTAINER_CONTENTS packet / local open); null when not a furnace.
    void set_furnace_contents( const glm::ivec3 &block_pos, const FurnaceContents &contents );
    // Hopper containers — same shape as the furnace API above. Hoppers
    // tick via hopper_sim (repgame_tick_containers), not tick_furnaces.
    const HopperContents *get_hopper_contents( const glm::ivec3 &block_pos ) const;
    HopperContents *get_or_create_hopper_contents( const glm::ivec3 &block_pos );
    bool set_hopper_slot( const glm::ivec3 &block_pos, int slot, const InventorySlot &value );
    void set_hopper_contents( const glm::ivec3 &block_pos, const HopperContents &contents );
    // Advances every loaded chunk's furnaces one tick (fuel burn, cook
    // progress, output). Swaps FURNACE<->LIT_FURNACE blocks as furnaces
    // light/extinguish. `authority` (null = every position) skips
    // non-authoritative cells (in multiplayer only the chunk owner ticks);
    // `lit_swap` (null = plain set_loaded_block) receives the lit/unlit
    // edge write so callers can route it through sim_write_block.
    void tick_furnaces( RepGameState *state = nullptr,
                        bool ( *authority )( RepGameState &, const glm::ivec3 &pos ) = nullptr,
                        void ( *lit_swap )( RepGameState &, const glm::ivec3 &pos, const BlockState &bs ) = nullptr );
    // Advances every loaded chunk's hoppers one game tick (hopper_sim's
    // per-hopper step); gated per-cell by container_authority.
    void tick_hoppers( RepGameState &state );

    // Sign front text — same storage pattern as the chest API above.
    // Text for the sign at block_pos, or nullptr when the block isn't a
    // sign, its chunk isn't loaded, or no text is stored.
    const SignText *get_sign_text( const glm::ivec3 &block_pos ) const;
    // Sanitized write; false when the block isn't a sign or its chunk isn't
    // loaded. Empty text erases the record. Marks the chunk dirty.
    bool set_sign_text( const glm::ivec3 &block_pos, const SignText &text );
    // Same write but skips the dirty mark — inbound SIGN_TEXT on a
    // multiplayer client, which never writes side files.
    bool set_sign_text_from_net( const glm::ivec3 &block_pos, const SignText &text );

  private:
    // Shared body of the two writers above (friend-scoped Chunk access).
    bool set_sign_text_impl( const glm::ivec3 &block_pos, const SignText &text, bool mark_dirty );

  public:
    // Append every stored sign in loaded chunks whose cell falls within
    // `radius` blocks of `center` (chebyshev). The world-text renderer
    // uses this once per frame.
    void collect_signs_near( const glm::ivec3 &center, int radius, std::vector<WorldSign> &out ) const;
    // GL init for the sign-text pass — needs the font atlas, so it runs
    // after ui.font.init() rather than inside init().
    void init_sign_text( const FontRenderer &font );

    // Kind-keyed container access — the CONTAINER_* wire family and code
    // that doesn't know the concrete container type use these; they route
    // to the typed chest/furnace API above by NetContainerKindDef.
    // `get` fills `out` (blob shape) and returns false when the block isn't
    // that container kind, its chunk isn't loaded, or no contents exist.
    bool get_container_contents( NetContainerKind kind, const glm::ivec3 &block_pos, ContainerContents &out ) const;
    // Full-state write (CONTAINER_CONTENTS apply / local open).
    void set_container_contents( NetContainerKind kind, const glm::ivec3 &block_pos, const ContainerContents &contents );
    // Optimistic per-slot write; false when not a container / chunk unloaded.
    bool set_container_slot( NetContainerKind kind, const glm::ivec3 &block_pos, int slot, const InventorySlot &value );

    // Multiplayer dirty tracking (CONTAINER_STATE uploads): every
    // container mutator and the hopper/furnace sims mark (kind,pos) here;
    // NetContainers flushes the leased-chunk subset and clears the rest.
    std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> container_dirty;
    // Positions whose next CONTAINER_STATE carries NET_CONTAINER_STATE_SEED
    // (fortress-chest entries kept through a LEASE apply — first upload
    // seeds the server's store).
    std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> container_seed;
    void mark_container_dirty( NetContainerKind kind, const glm::ivec3 &pos );
    void take_container_dirty( std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> &out );
    void take_container_seed( std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> &out );

    // CONTAINER_LEASE apply / CONTAINER_RELEASE upload: the chunk's full
    // container snapshot across all kinds. collect fills `entries`;
    // replace swaps the chunk's per-kind maps (preserving live hopper sim
    // fields for positions that still exist) and marks the slot ticking.
    void collect_chunk_containers( const glm::ivec3 &chunk_pos, std::vector<NetContainerLeaseEntry> &entries ) const;
    void replace_chunk_containers( const glm::ivec3 &chunk_pos, const std::vector<NetContainerLeaseEntry> &entries );
    // Spawns break particles if prev_state was a real block that new_id
    // removed. No-op for air, same-id state changes, and liquids.
    void spawn_block_debris( const glm::ivec3 &block_pos, const BlockState &prev_state, BlockID new_id, int num_particles = DEBRIS_PER_BLOCK );
    // CPU physics bodies: falling blocks (sand, gravel, concrete powder,
    // anvils), primed TNT and kinematic piston movers, ticked from the game
    // loop right after mobs.tick. TNT keeps its own flash chain; the rest
    // emit their full block model into body_batch, which ChunkLoader::draw
    // renders through the chunk shader after each order's terrain.
    BlockBodies bodies;
    BlockInstanceBatch body_batch;
    // Dropped item entities: client-local physics + pickup; ticked right
    // after bodies, rendered as mini cubes (isometric block items) or
    // extruded sprites.
    ItemEntities items;
    // Arrow projectiles: causer-simulated like bodies, ticked right after
    // items; rendered as velocity-aligned extruded sprites.
    ArrowEntities arrows;
    // Vehicles: local rail-following entities, ticked right after bodies;
    // rendered as model cubes through the mob shader/texture.
    Vehicles vehicles;
    // void overlay_blocks( const glm::ivec3 &block_pos, BlockState *blockStates, int numBlockStates );

    static BlockState get_block_from_chunk( const Chunk &chunk, const glm::ivec3 &block );
    Chunk *get_loaded_chunk( const glm::ivec3 &block ) const;
    // True when `chunk_pos` is loaded and CHUNK_LIVE (net lease plumbing).
    bool chunk_is_live( const glm::ivec3 &chunk_pos ) const;
    // Precipitation map queries (rain audio gating): snow fraction and
    // roofed flag at a world position; 0/false before the map builds.
    float precip_snow_at( const glm::dvec3 &pos ) const { return precipitation.snow_at( pos ); }
    float precip_dry_at( const glm::dvec3 &pos ) const { return precipitation.dry_at( pos ); }
    bool precip_roofed_at( const glm::dvec3 &pos ) const { return precipitation.roofed_at( pos ); }
    void init( const glm::dvec3 &camera_pos, int width, int height, MapStorage &map_storage, int render_radius );
    void change_size( int width, int height );
    void render( Multiplayer &multiplayer, const glm::dvec3 &camera_pos, int limit_render, const glm::mat4 &rotation );
    void draw( const Texture &blocksTexture, const glm::mat4 &mvp, const glm::mat4 &inv_mvp, const glm::mat4 &view_look, const glm::mat4 &mvp_reflect, const glm::mat4 &mvp_sky, const glm::mat4 &mvp_sky_reflect, int debug, int draw_mouse_selection, float y_height, BlockID head_fluid,
               WorldDrawQuality worldDrawQuality, const glm::dvec3 &camera_pos, const glm::ivec3 &renderOrigin, float time_s, float daylight, float min_ambient, float alpha, int spawn_overlay, const SkyParams &sky );
    // Random ticks: samples a handful of cells per nearby live chunk each
    // game tick — sapling/crop growth and the grass lifecycle. Gated off by
    // the caller in capture/fly/flat/block-world runs (same gates mobs use).
    void process_random_ticks( RepGameState &state );
    void set_selected_block( const glm::ivec3 &selected, bool shouldDraw );
    void screenshot( const std::string &prefix ) const;
    // Binds u_DebugFlags on the chunk shader: REPGAME_CAPTURE per-view flags,
    // plus bit 32 in normal play when the mipmapped light volume is off.
    void set_chunk_debug_flags( int flags );
    int get_chunk_debug_flags( ) const { return chunkLoader.debug_flags; }
    void cleanup( MapStorage &map_storage );
    int get_num_drawable_chunks( ) const { return chunkLoader.num_drawable; }
    int get_num_remeshed_chunks( ) const { return chunkLoader.num_remeshed_this_frame; }
    // Chunks that have gone live so far (ChunkLoader::live_finalize_count);
    // the portal pending wait retriggers its early-adopt scan when it moves.
    long get_live_finalize_count( ) const { return chunkLoader.live_finalize_count; }
    // A remote player's feet position (last entity-sync location), false
    // when no update has arrived for player_id — /tp <player> uses this.
    bool avatar_position_of( int player_id, glm::dvec3 &feet ) const;
    // Vehicle net id ridden by the remote avatar behind `uid` (0 = standing)
    // — the mp_test dump reads this without friend access.
    uint64_t avatar_riding_vehicle_of_uid( uint32_t uid ) const;
};