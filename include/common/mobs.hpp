#pragma once

#include <algorithm>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "common/constants_player.hpp"
#include "common/armor.hpp"
#include "common/held_swing.hpp"
#include "common/Particle.hpp"
#include "common/RenderChain.hpp"
#include "common/mob_types.hpp"
#include "common/mob_stress.hpp"
#include "common/net/packet.hpp"
#include "common/net/net_sync.hpp"
#include "common/utils/map_storage.hpp"
#include "common/light.hpp" // LIGHT_RAW_PER_LEVEL for the spawn light gate

class World;
class Chunk;
class ChunkLoader;
class HeartParticles;
class NetEntities;
struct RepGameState;
struct MovingBoxPushSet;

// Gameplay cap on how many mobs a client may *create* locally (spawns,
// spawner, natural roll products). It is not a storage/render limit: the
// mobs vector must hold anything beyond it — avatars and network mobs
// (mirrors, owned transfers) never count and are never refused.
#define MAX_MOBS 256

// A remote player's targeting data (built from MultiplayerAvatars): hostile
// owned mobs pick the nearest targetable player among local + remote.
struct MobRemoteTarget {
    int32_t player_id;
    glm::dvec3 eye_pos;
    float eye_height;
    bool targetable;
};

// A remote mob carrying a caller-supplied nametag. `name` points into the
// live mob and is only valid until the next mob tick/removal — world drawing
// consumes it immediately after fill_remote_nametags.
struct MobRemoteNametag {
    uint32_t uid;
    glm::dvec3 head;
    float sneak;
    const std::string *name;
};

// Optional input to MobManager::tick: NULL means the player isn't targetable,
// world_time is noon, and the night spawner stays off.
struct MobTickInput {
    bool player_targetable;
    long world_time;
    float player_eye_height; // player_pos is the eye; feet = pos - eye_height
    // Current physical pose height for crowding collision (sneaking is
    // shorter than PLAYER_HEIGHT). player_pushable includes the player as a
    // soft crowd participant; targetability is a separate combat/AI flag.
    float player_height = PLAYER_HEIGHT;
    bool player_pushable = false;
    // Tempting ignores a no-clipping player — a spectator-style camera
    // shouldn't pull livestock.
    bool player_no_clip = false;
    // The local player's held item — breedable animals walk toward the
    // player while it is one of their breed foods (MobTypeDef::breed_items).
    ItemID held_item = LAST_BLOCK_ID;
    // Remote players (multiplayer): hostile targeting and despawn distance
    // consider these alongside the local player.
    std::vector<MobRemoteTarget> remote_targets = {};
    // Weather's mob_daylight_scale for the overworld band — rain hides the
    // sun so undead stop burning. Dimensions without weather get 1 (and
    // nether/end types never burn anyway).
    float mob_daylight_scale = 1.0f;
};

// One armor cube riding a same-named player bone: set_remote_armor rebuilds
// this list per equipped piece (ARMOR_PIECES in mobs_render.cpp picks model,
// bones and skin by ArmorSlot/ArmorMaterial) and update_render composes
// base * player_bone_world * cube_mat each frame. cube_mat/uv/mirror are
// baked at rebuild; skin is the MobSkin layer index as float for uv_b.y.
struct MobArmorPart {
    entt::entity entity;
    glm::mat4 cube_mat;
    glm::vec4 uv_a;
    float depth;      // uv_b.x — the cube's un-inflated z size
    float mirror;     // uv_b.z
    float skin;       // uv_b.y
    int player_bone;  // bone index in the mob's own model
};

// A hostile mob's melee hit on the player (damage is informational — there is
// no player health yet; RepGame turns it into knockback + player_hurt sfx).
struct MobPlayerHit {
    glm::dvec3 from;
    float damage;
    int32_t target_player_id = -1; // -1 = local player; else PLAYER_HIT target
};

// A ranged hostile's bow shot: the caller spawns a mob-fired ArrowEntities
// arrow with this launch state (the mob owns the sound + cooldown).
struct MobArrowShot {
    glm::dvec3 pos;
    glm::dvec3 vel;
    float damage;
    int fireball = 0; // blaze fireball: flat flight, bursts on impact
};

// Per-tick results for RepGame: melee hits to apply, ranged bow shots to
// spawn as mob-fired arrows, creeper explosions to turn into
// TntExplodeEvents, and farmland cells a mob trampled (the caller owns the
// world write).
struct MobTickOutput {
    std::vector<MobPlayerHit> player_hits;
    std::vector<MobArrowShot> arrow_shots;
    std::vector<glm::dvec3> explosions;
    // Terrain-resolved horizontal crowding displacement for the local player.
    // MobManager computes but never applies it; RepGame owns camera state.
    glm::dvec3 player_push = glm::dvec3( 0.0 );
    std::vector<glm::ivec3> tramples;
    // Grass cells a grazing sheep finished eating (converted to dirt by the
    // caller, which owns the world write — same hand-off as tramples).
    std::vector<glm::ivec3> grazes;
};

// Zombies burn while daylighted under open sky (and not in water). The 0.8
// threshold is crossed just after sunrise (sun height ~0.05) on
// light_daylight_factor's pre-dawn ramp. Pure helper for rep_tests.
inline bool mob_burns_in_daylight( float daylight, float sky ) {
    return daylight > 0.8f && sky >= 0.95f;
}

// Java 1.18+ night-spawner light gate, in raw light units (17/level): block
// light must be level 0, and max(sky*daylight, block) must floor to a level
// <= roll — the roll is uniform in [0,7] drawn per attempt by the caller.
// Pure helper for rep_tests.
inline bool hostile_spawn_light_ok( int sky_raw, int block_raw, float daylight, int roll ) {
    if ( block_raw >= LIGHT_RAW_PER_LEVEL ) {
        return false;
    }
    const float v = std::max( static_cast<float>( sky_raw ) * daylight, static_cast<float>( block_raw ) );
    return v < static_cast<float>( ( roll + 1 ) * LIGHT_RAW_PER_LEVEL );
}

// Debug-overlay tally of the live mob list by provenance/ownership: owned
// mobs split into seed-derived naturals (natural_id != 0 — cap-exempt),
// despawnables (the near-player spawner's mob_cap pool) and everything
// else persistent (eggs, bred babies, restored non-naturals); remote-owned
// mobs count as mirrors and remote players as avatars. `frozen` overlaps
// the others: local mobs with no_ai set (showcase / frozen stress mobs).
struct MobPopulation {
    int natural = 0;
    int despawnable = 0;
    int other = 0;
    int mirror = 0;
    int players = 0;
    int frozen = 0;
};

// Cumulative near-player spawner outcomes — which gate rejects each
// attempt. The "0 mobs" breakdown for the debug overlay and mp-test dumps.
struct MobSpawnDiag {
    long attempts = 0;
    long no_floor = 0;    // scan window found no solid
    long no_headroom = 0; // first solid's two cells above blocked or liquid
    long not_live = 0;    // destination chunk not CHUNK_LIVE
    long not_owned = 0;   // MP: destination chunk has another/no owner
    long light_unsettled = 0; // feet cell's light not converged (unfinalized/stale/queued work nearby)
    long too_bright = 0;  // light gate rejected
    long bad_floor = 0;   // rolled type's spawn_on whitelist rejected the floor
    long spawned = 0;
};

// Client-local passive mobs. Simulation (physics, wander AI) runs on the game
// tick; rendering rebuilds one instanced RenderChain<ParticleVertex,
// MobPartInstance> per frame with CPU-evaluated bone transforms from the
// generated mob_models[] table. REPGAME_MOBS=0 disables everything;
// REPGAME_MOB_TEST="type,x,y,z,yaw;..." spawns exact mobs for captures;
// capture mode freezes AI and physics.
class MobManager {
    friend int test_mobs( );
    friend int test_piston_entities( );
    friend int test_net_mobs( );
    friend int test_vitals( );
    friend int test_third_person( );
    struct Mob {
        MobType type;
        int variant;
        glm::dvec3 pos;      // feet
        glm::dvec3 prev_pos; // previous tick's feet, for render interpolation
        float yaw;           // facing, degrees; forward = (sin(yaw), 0, -cos(yaw))
        float prev_yaw;
        glm::dvec3 vel;      // blocks/tick; y is gravity-owned like the player's y_speed
        int standing;
        float health;
        int ai_state;   // 0 = idle, 1 = wandering
        int ai_ticks;   // idle countdown or wander timeout
        int panic_ticks;
        glm::dvec3 target;    // wander destination
        int leg_locked = 0;   // wander leg: heading committed — no more steering
        int blocked_ticks = 0; // pinned ticks; >~0.5 s latches a stand-still for the leg
        int hurt_ticks;
        int death_ticks; // >0 while the 0.5s tip-over plays; removed at the end
        float walk_dist; // horizontal distance walked, drives the gait phase
        float leg_amp;   // eased 0..1 gait amplitude
        float head_yaw;  // eased look-at offsets on the head bone, degrees
        float head_pitch;
        int persistent;   // REPGAME_MOB_TEST spawns are non-persistent
        int no_ai = 0;    // block-world showcase: no AI/physics/sounds, only hurt flash + death
        // Soft crowding participation. Remote avatars clear this while the
        // sender no-clips or is dead; ordinary mobs keep it set.
        int crowd_collides = 1;
        int say_ticks;    // ambient "say" countdown
        // In-flight say clip (bee buzz loops run ~5 s): cut on death/removal
        // so it doesn't outlive the mob. 0 = none / stale.
        uint64_t say_sfx = 0;
        float step_acc;   // horizontal distance since the last step sound
        glm::dvec3 kb;    // knockback impulse, decays ~x0.85/tick
        uint32_t uid;     // != 0 for network-driven mobs (MOB_AI_REMOTE)
        // Optional caller-supplied overhead label (MCP-synced external NPCs).
        // Real multiplayer avatars still use the PLAYER_NAME table instead.
        std::string remote_name;
        // MCP-synced external entities opt into crosshair selection. They
        // still never take local damage; clicks are reported to the agent.
        int remote_interactable = 0;
        float look_yaw;   // remote look target, degrees (angle_H convention)
        float look_pitch; // remote look target, degrees (angle_V convention)
        float sneak;        // eased 0..1 crouch amount (remote pose anim)
        float prev_sneak;
        float sneak_target;
        int seated;         // remote avatar sits in a minecart (set_remote_seated)
        float seat_yaw;     // body yaw while seated = the cart's yaw
        // 1 = exact-pose remote (the local player's third-person avatar):
        // set_remote_exact_pose writes pos/target each tick and tick_remote
        // skips the 0.35 ease toward target.
        int exact_pose = 0;
        // Remote avatar's arm swing: set_remote_swinging latches the input
        // (NET_PLAYER_FLAG_SWINGING) and tick_remote advances the same
        // HeldSwing chop the sender's first-person item plays.
        HeldSwing swing;
        // Remote avatar flying off the ground (NET_PLAYER_FLAG_FLYING):
        // tick_remote eases the walk gait to rest instead of advancing it.
        int flying = 0;
        // Hostile AI state.
        int despawnable;    // night-spawner mobs: removed on distance/unload, never persisted
        int targeting;      // currently chasing the player
        int attack_ticks;   // melee cooldown (zombie: 1 s); bow cooldown (skeleton ~2 s)
        int strafe_ticks;   // ranged strafe: ticks left on the current side
        int strafe_dir;     // ranged strafe: +1/-1 side the mob is circling
        int fuse_ticks;     // creeper fuse; >0 while lit, counts down to defuse
        int volley_ticks = 0; // blaze: >0 during a 3-shot volley, fires every 5 ticks
        int burn_acc;       // daylight-burn damage accumulator ticks
        float wing_phase;   // wing-flap oscillator
        float anim_phase;   // constant-rate tick clock for fixed-speed bone animators (blaze rods)
        // Breeding (types with MobTypeDef::breed_items): love_ticks > 0 is
        // love mode — the mob seeks a same-type partner also in love until
        // a close pair produces a baby (no expiry); breed_cooldown > 0
        // blocks re-entry (2 min after mating). age_ticks < 0 is a baby counting up toward
        // 0 = adult, persisted through MobFileRecord::grow_ticks and
        // NetEntityRecord::age_ticks; babies render/collide at BABY_SCALE
        // and drop nothing. fall_dist accumulates downward travel for the
        // farmland-trample landing check.
        int love_ticks;
        int breed_cooldown;
        int age_ticks;
        // Shearing (types with MobTypeDef::shear_drop): wool is off while
        // sheared — rendered with sheared_model until the mob grazes it
        // back. graze_ticks > 0 pins the mob head-down over the grass it's
        // eating (a started graze interrupts on knockback/landing loss);
        // persisted through MobFileRecord::flags and NET_MOB_FLAG_SHEARED.
        int sheared;
        int graze_ticks;
        // A baby just grew (the age tick or a finishing feed): the adult
        // hitbox is twice the baby's and may now overlap a block it was
        // pressed against — tick_mob pushes the mob back out next pass.
        int needs_unstick;
        // Settled-mob physics skip: counts ticks since check_move last ran
        // on a resting mob; reset by any unsettled tick, capped re-run at
        // MOB_SETTLE_RECHECK_TICKS so removed floors still drop the mob.
        int settle_ticks = 0;
        float fall_dist;
        // Heart particles (client-side visuals, update_render): feeding
        // opens a heart_ticks window (~5 s) puffing one heart every ~half
        // second — mirrors get the window from the NET_MOB_FLAG_LOVE
        // rising edge since feed() only runs on the owner. next_heart_at
        // runs on the HeartParticles clock; was_emitting detects the
        // window's rising edge. heart_burst queues a one-shot puff group
        // on top (newborn or fed baby). Bounded — love never expires, so
        // keying the cadence to love_ticks would emit forever.
        int heart_ticks;
        float next_heart_at;
        int was_emitting;
        int heart_burst;
        // Multiplayer sync (net.id 0 / net.mirror false in single player):
        // mirrors run no sim — tick_mirror eases pos/yaw toward the net
        // targets and derives gait from the applied motion.
        NetSync net;
        float net_yaw;        // mirror look target, degrees
        uint32_t net_flags;   // last seen/sent NET_MOB_FLAG_* bits
        bool net_natural;     // our own natural-spawn roll product
        // Natural-mob provenance: the deterministic roll assigns every
        // product a net_natural_mob_id (home chunk + roll index); SP stores
        // it in the file record's net_id, MP keeps it as net.id. 0 for
        // non-natural mobs. `touched` is the sticky player-interacted bit —
        // pristine naturals (natural && !touched) are never persisted.
        NetEntityId natural_id = 0;
        bool touched = false;
        // Outbound tracking for fields beyond the shared pos/vel throttle.
        float net_sent_yaw;
        float net_sent_health;
        uint32_t net_sent_flags;
        std::vector<entt::entity> parts; // one render entity per model cube
        // Item drawn in the right hand: remote players stream it in
        // NetPlayerPayload (set_remote_held_item). held_drawn is the item the
        // current held_parts instances were built for (LAST_BLOCK_ID = none);
        // held_cube picks which render chain owns them (block-object cube vs
        // extruded sprite).
        ItemID held_item = LAST_BLOCK_ID;
        ItemID held_drawn = LAST_BLOCK_ID;
        bool held_cube = false;
        std::vector<entt::entity> held_parts;
        // Equipped armor, one ItemID per ArmorSlot (LAST_BLOCK_ID = empty) —
        // remote players stream it in NetPlayerPayload. armor_drawn is what
        // armor_parts was built for; a diff triggers a rebuild.
        ItemID armor_items[ ARMOR_SLOT_COUNT ];
        ItemID armor_drawn[ ARMOR_SLOT_COUNT ];
        std::vector<MobArmorPart> armor_parts;
    };
    // A chunk this manager took ownership of via adopt_chunk: its mobs file
    // was loaded (or the natural-spawn roll ran) and its mobs persist back to
    // the same file when the chunk leaves the active window. `removed` holds
    // the tombstoned natural-roll indices (touched/killed naturals) written
    // alongside the records.
    struct OwnedChunk {
        glm::ivec3 pos;
        int file_present;
        std::set<uint8_t> removed;
    };
    bool enabled;
    bool spawner_enabled; // REPGAME_MOB_SPAWNER=0 disables the night spawner
    bool test_mode;       // REPGAME_MOB_TEST set: no natural spawn/load/persist
    bool render_inited;
    std::vector<Mob> mobs;
    std::vector<OwnedChunk> owned_chunks;
    std::mt19937 rng;
    uint32_t next_uid;
    MapStorage *storage;
    long poll_count;
    long spawn_ticks; // 2 s countdown for the night spawner
    MobSpawnDiag spawn_diag;
    RenderChain<ParticleVertex, MobPartInstance> render_chain;
    // Held items (remote-player avatars): same meshes/shaders as
    // ItemEntities' dropped items — isometric block items draw as small
    // cubes, everything else as an extruded sprite. Instances live on the
    // mob (held_parts) so they die with it.
    RenderChain<ParticleVertex, BlockObjectInstance> render_held_cube;
    RenderChain<ParticleVertex, ItemSpriteInstance> render_held_sprite;
    // Inventory paperdoll: a private Mob (never in `mobs`, never ticked)
    // whose parts live in the preview chains, so the world draw can't see
    // it and draw_preview can draw it screen-space.
    Mob preview_mob;
    bool preview_spawned = false;
    RenderChain<ParticleVertex, MobPartInstance> render_chain_preview;
    RenderChain<ParticleVertex, BlockObjectInstance> render_chain_preview_held_cube;
    RenderChain<ParticleVertex, ItemSpriteInstance> render_chain_preview_held_sprite;
    // Multiplayer sync hub; bound while multiplayer_mode (hostname given).
    NetEntities *net = nullptr;
    bool mp_mode = false;
    // Set while the 2009scape bridge is attached (the MCP agent that calls
    // itself "2009scape-bridge"): mobs only come from 2009scape, so every
    // local spawn path is off — adopt_chunk drops chunk sidecar records
    // (naturals and file restores alike), the MP owner re-roll and the
    // night spawner are gated, and enabling culls the locals already live.
    bool bridge_mode = false;
    // Mob stress world (REPGAME_MOB_WORLD, common/mob_stress.hpp): every
    // mob in this manager is a stress mob. tick() tops the population back
    // up to stress_target once a second (undead burn, creepers, kills) and
    // trims the newest past it; stress_next cycles grid cells and types.
    MobStressSpec stress;
    int stress_target = 0;
    bool stress_ai = true;
    long stress_next = 0;
    long stress_ticks = 0;
    // Reused crowding-pass storage. The cell table uses epoch tags rather than
    // clearing every bucket each tick; it grows to the densest crowd seen.
    struct CrowdAgent {
        glm::dvec3 min;
        glm::dvec3 max;
        double width;
        double height;
        int mob_index;
        bool resolvable;
        bool apply_here;
        size_t first_insert;
        int x0, x1, z0, z1;
    };
    struct CrowdCellInsert {
        uint64_t key;
        int agent;
        int next;
        size_t slot;
    };
    std::vector<CrowdAgent> crowd_agents;
    std::vector<CrowdCellInsert> crowd_inserts;
    std::vector<glm::dvec2> crowd_pushes;
    std::vector<uint32_t> crowd_pair_seen;
    std::vector<uint64_t> crowd_cell_keys;
    std::vector<int> crowd_cell_heads;
    std::vector<uint32_t> crowd_cell_epochs;
    uint32_t crowd_epoch = 0;
    void stress_spawn_one( );
    void stress_rebalance( );

    void tick_mob( World &world, Mob &mob, const MobTypeDef &def, const glm::dvec3 &player_pos,
                   const MobTickInput *in, MobTickOutput *out );
    // Soft horizontal crowd separation between mobs and the local player.
    // Repositions only locally owned mobs; the player's resolved displacement
    // is handed back through MobTickOutput::player_push.
    void tick_crowding( World &world, const glm::dvec3 &player_pos, const MobTickInput *in, MobTickOutput *out );
    void tick_remote( Mob &mob );
    void tick_mirror( Mob &mob, const glm::dvec3 &player_pos );
    void poll_owned( World &world );
    void tick_spawner( World &world, const glm::dvec3 &player_feet, const MobTickInput &in );
    std::vector<Mob>::iterator remove_mob( std::vector<Mob>::iterator it );
    static void stop_say( Mob &mob );
    // Releases the mob's held-item render instances (item changed or mob
    // going away) from the given chains — the world chains for live mobs,
    // the preview chains for the inventory paperdoll.
    void drop_held_parts( Mob &mob, RenderChain<ParticleVertex, BlockObjectInstance> &cube, RenderChain<ParticleVertex, ItemSpriteInstance> &sprite );
    // Releases the mob's armor render instances (gear changed or mob
    // going away) from `chain`.
    void drop_armor_parts( Mob &mob, RenderChain<ParticleVertex, MobPartInstance> &chain );
    // Fills one mob's part-instance transforms — body cubes, held item,
    // equipped armor — into the given chains (world chains for live
    // mobs, preview chains for the paperdoll).
    void compose_parts( Mob &mob, const MobTypeDef &def, int model_i, const glm::mat4 &base, const glm::mat4 *bone_world, const glm::vec2 &light, float fuse_f,
                        RenderChain<ParticleVertex, MobPartInstance> &chain, RenderChain<ParticleVertex, BlockObjectInstance> &held_cube,
                        RenderChain<ParticleVertex, ItemSpriteInstance> &held_sprite );
    // Allocates the paperdoll's private Mob + part entities (lazy, on the
    // first update_preview).
    void spawn_preview( );
    bool spawn_any( MobType type, const glm::dvec3 &pos, float yaw, int persistent );
    // True while locally owned non-natural world mobs (uid == 0 &&
    // !net.mirror && natural_id == 0 — not avatars, not mirrors, not
    // seed-derived roll products) are under MAX_MOBS. Naturals are exempt:
    // the deterministic roll bounds the farm-animal population so a loaded
    // window full of livestock can't starve emergent spawns. Storage itself
    // is uncapped.
    bool under_mob_cap( ) const;
    // Streamed NET_MOB_FLAG_* bits for a mob (dynamic + provenance bits).
    static uint32_t mob_net_flags( const Mob &mob );
    // Multiplayer: mint a net id for a just-spawned local mob and announce it
    // with ENTITY_SPAWN (no-op unbound / net_id already set).
    void announce_spawn( Mob &mob );
    void send_net_remove( Mob &mob, uint8_t reason );
    Mob *find_by_net_id( NetEntityId net_id );
    // First player interaction with an owned mob: sets `touched` and, for a
    // natural mob, tombstones its roll index — into the home chunk's
    // OwnedChunk when owned, else straight into its sidecar (SP only; the
    // server does this bookkeeping in multiplayer).
    void mark_touched( Mob &mob );
    // Spawn one entity from a wire record (mirror or freshly owned).
    bool spawn_record( const NetEntityRecord &rec, bool mirror );
    // Render/collision scale for a mob (0.5 for babies, 1.0 otherwise).
    static float scale_of( const Mob &mob );

  public:
    MobManager( );
    void init( const VertexBufferLayout &vbl_object_vertex, const VertexBufferLayout &vbl_mob_instance,
               const VertexBufferLayout &vbl_block_object_instance, const VertexBufferLayout &vbl_item_instance );
    void init_storage( MapStorage *storage ) { this->storage = storage; }
    // capped=false: bypass MAX_MOBS — adopted mobs (persisted restores must
    // never be dropped, and natural roll products are seed-bounded rather
    // than capped) and explicit player/debug spawns (spawn eggs, `n`,
    // dbgcmd) always go through; the cap only bounds non-seed emergent
    // population (the despawnable spawner gates on it).
    bool spawn( MobType type, const glm::dvec3 &pos, float yaw, int persistent = 1, bool capped = true );
    // Block world (REPGAME_BLOCK_WORLD): one of each mob type in a column at
    // x=-3 (z = 2,5,8,...), facing the block grid with `no_ai` set — they
    // stand still but can still be hit and killed. Called once from init()
    // unless REPGAME_MOB_TEST overrides it.
    void spawn_block_world_showcase( );
    // Mob stress world: adopt `spec` (called from init() with the
    // REPGAME_MOB_WORLD spec; rep_tests pass their own) and fill the arena
    // grid to spec.count. A disabled spec turns the mode off.
    void init_stress( const MobStressSpec &spec );
    bool stress_active( ) const { return this->stress.enabled( ); }
    const MobStressSpec &stress_spec( ) const { return this->stress; }
    int stress_target_count( ) const { return this->stress_target; }
    // Clamped to [0, spec.capacity]; applied immediately.
    void set_stress_target( int target );
    bool stress_ai_enabled( ) const { return this->stress_ai; }
    // false freezes every local stress mob (no_ai), true resumes AI/physics.
    void set_stress_ai( bool ai );
    // Network-driven mobs (remote players): spawned/posed/removed by the
    // multiplayer layer via a stable uid. persistent=0, invisible to the
    // raycast and the mob count, immune to the chunk-live freeze. Works even
    // with REPGAME_MOBS=0.
    uint32_t spawn_remote( MobType type );
    // Local player's third-person avatar: a MOB_PLAYER remote with
    // exact_pose set and crowd_collides cleared (only alive while the
    // third-person camera is — never persisted).
    uint32_t spawn_self_avatar( );
    bool has_remote( uint32_t uid ) const;
    void set_remote_pose( uint32_t uid, const glm::dvec3 &eye_pos, float look_yaw_deg, float look_pitch_deg,
                          float eye_height = PLAYER_EYE_HEIGHT );
    // Exact-pose variant for the self avatar: `feet` becomes pos directly
    // (prev_pos = the previous pose so render interpolation still works)
    // instead of the eased target.
    void set_remote_exact_pose( uint32_t uid, const glm::dvec3 &feet, float look_yaw_deg, float look_pitch_deg,
                                float eye_height );
    // Whether the remote avatar participates in soft crowding collision
    // (false while the sender no-clips or is dead).
    void set_remote_crowd_collides( uint32_t uid, bool collides );
    // The remote player's selected hotbar item (from NetPlayerPayload);
    // drawn in the avatar's right hand when the model has arm bones.
    void set_remote_held_item( uint32_t uid, ItemID item );
    // NET_PLAYER_FLAG_SWINGING: latches the avatar's arm-swing input —
    // tick_remote advances Mob::swing while set.
    void set_remote_swinging( uint32_t uid, bool swinging );
    // NET_PLAYER_FLAG_FLYING: arms and legs hold still while set.
    void set_remote_flying( uint32_t uid, bool flying );
    // The remote player's equipped armor (NetPlayerPayload::armor — one
    // ItemID per ArmorSlot, LAST_BLOCK_ID for empty). update_render draws
    // each piece's cubes on the avatar's same-named bones.
    void set_remote_armor( uint32_t uid, const ItemID armor[ ARMOR_SLOT_COUNT ] );
    // Seat/unseat a remote avatar in a minecart: seated=true pins its feet
    // to `seat_pos` (Vehicles::seat_pos — a leg-length below the cart's
    // seat so the hips rest inside the cart), faces the body along
    // `cart_yaw` (Vehicles::rider_yaw — flipped while the cart runs
    // backwards) and folds the legs forward; seated=false returns to the
    // streamed pose. While seated, set_remote_pose only steers the head.
    void set_remote_seated( uint32_t uid, const glm::dvec3 &seat_pos, float cart_yaw, bool seated = true );
    // Caller-supplied overhead label for an agent-driven remote mob. Empty
    // clears it; real multiplayer avatars are labelled by the network name
    // table instead.
    void set_remote_name( uint32_t uid, const std::string &name );
    // Agent-driven external entities may opt into crosshair selection so the
    // attaching agent can forward clicks to its own authoritative world.
    void set_remote_interactable( uint32_t uid, bool interactable );
    bool remote_interactable_at( int index ) const;
    uint32_t remote_uid_at( int index ) const;
    // Every named remote mob's interpolated hitbox-top anchor at render alpha.
    void fill_remote_nametags( float alpha, std::vector<MobRemoteNametag> &out ) const;
    void remove_remote( uint32_t uid );
    // Interpolated top-of-hitbox anchor for a remote mob (feet mix of
    // prev/pos at render alpha + hitbox height * scale) — the same eased
    // pose update_render draws with, so nametags never detach from the
    // body. `sneak` gets the alpha-blended crouch amount for dimming.
    // False when no remote mob carries `uid`.
    bool remote_head_pos( uint32_t uid, float alpha, glm::dvec3 &out, float &sneak ) const;
    // Remote-player hurt feedback (avatar): red flash + "player_hurt" faded
    // by distance to the local camera — driven by health drops in the
    // player's streamed NetPlayerPayload.
    void flash_remote_hurt( uint32_t uid, const glm::dvec3 &listener_pos );
    // Spawn `type` three blocks in front of `camera_pos` along `look`, dropped
    // onto the ground (persistent). Debug spawn key.
    bool spawn_in_front( MobType type, const glm::dvec3 &camera_pos, const glm::dvec3 &look, World &world );
    // AABB slab test against every live (non-dying) mob's hitbox. Returns the
    // mob index or -1; *out_dist gets the entry distance when hit.
    int raycast( const glm::dvec3 &origin, const glm::dvec3 &dir, double max_dist, double *out_dist, bool include_interactable_remote = false ) const;
    // The crosshair's mob target: the ray's mob hit when its entry distance
    // is nearer than `block_dist` — the pick ray's hit distance on the
    // selected block (block_selection.block_hit_dist; pass >= max_dist when
    // nothing is selected), else -1. -1 as well when mobs are disabled.
    int resolve_target( const glm::dvec3 &origin, const glm::dvec3 &dir, double max_dist, double block_dist, double *out_dist ) const;
    // Apply damage + knockback away from attacker_pos; returns true if this
    // hit started the death animation. The hurt/death sfx gain falls off
    // against listener_pos (the local camera — an arrow's impact point is
    // at the mob, not the ear).
    bool hurt( int index, float damage, const glm::dvec3 &attacker_pos, const glm::dvec3 &listener_pos );
    // Feeding (breeding): whether the mob accepts `item` right now — a valid
    // breed food for the type, and it can take effect (a baby always eats
    // for the growth boost; an adult only while neither in love nor on the
    // post-mating cooldown). feed() applies the effect and marks the mob
    // touched; both return false on a mirror/remote/dead mob so the click
    // can fall through to block use.
    bool feedable( int index, ItemID item ) const;
    bool feed( int index, ItemID item );
    // Shearing (sheep): whether right-clicking this mob with `item` shears
    // it — shears on an unshorn adult of a shearable type. shear() applies
    // it (marks sheared + touched, plays the snip at `sound_pos`) and the
    // caller spawns MobTypeDef::shear_drop. Mirrors report shearable for
    // the click but shear() refuses — ENTITY_ACTION/NET_ACTION_SHEAR
    // reaches the owner for the authoritative apply.
    bool shearable( int index, ItemID item ) const;
    bool shear( int index, ItemID item, const glm::dvec3 &sound_pos );
    // Baby while age_ticks < 0 (also true for mirrors via NET_MOB_FLAG_BABY).
    bool is_baby_at( int index ) const;
    // Wool sheared off (also true for mirrors via NET_MOB_FLAG_SHEARED).
    bool is_sheared_at( int index ) const;
    // A live hostile mob (MOB_AI_HOSTILE_*, mirrors included) within `radius`
    // of `pos` — the bed-sleep "monsters nearby" check (docs/player.md).
    bool hostiles_within( const glm::dvec3 &pos, double radius ) const;
    const MobTypeDef &def_at( int index ) const { return mob_types[ this->mobs[ index ].type ]; }
    // The mob's feet position (for dropping items where it died).
    glm::dvec3 pos_at( int index ) const { return this->mobs[ index ].pos; }
    // Drain a just-finalized chunk's pending_mobs into live mobs and record
    // ownership. Skips chunks already owned, parked/loading leftovers, and
    // test mode.
    void adopt_chunk( World &world, Chunk &chunk );
    void tick( World &world, const glm::dvec3 &player_pos, const MobTickInput *in = nullptr, MobTickOutput *out = nullptr );
    // Positional piston-contact correction for owned live mobs. Mirrors,
    // remote-owned mobs, dead/seated mobs, no-ai showcases, and mobs in frozen
    // chunks are not repositioned locally.
    void push_with_moving_boxes( World &world, const MovingBoxPushSet &push );
    // Per-bone world matrices in model space (pixels) at render alpha: rest
    // pose + walk/head-look animator rotations, then the sneak pose as a
    // model-space pre-multiply. Shared by update_render and rep_tests.
    static void bone_worlds( const Mob &mob, const MobTypeDef &def, float alpha, glm::mat4 *out );
    // Rebuilds every mob part transform and emits love-heart particles
    // into `hearts` (null skips emission — tests and pre-init paths).
    void update_render( float alpha, const ChunkLoader &chunk_loader, HeartParticles *hearts, float time_s );
    void draw( const Renderer &renderer, const Shader &shader );
    // Held items: the item_sprite/block_object shaders carry the same world
    // uniforms as the dropped-item draw — call wherever mobs.draw runs.
    void draw_held( const Renderer &renderer, const Shader &block_object_shader, const Shader &item_sprite_shader );
    // Inventory paperdoll: rebuilds the preview mob's part transforms —
    // the local player standing at the model origin, head tracking the
    // cursor — then draw_preview renders the preview chains under the
    // caller's doll MVP (ortho space, the armor_doll layout rect). The
    // shaders need the usual object uniforms (u_MVP + u_Texture at least;
    // the rest carry over from the world draw).
    void update_preview( const ItemID armor[ ARMOR_SLOT_COUNT ], ItemID held_item, float head_yaw, float head_pitch, float sneak );
    void draw_preview( const Renderer &renderer, const Shader &mob_shader, const Shader &block_object_shader, const Shader &item_sprite_shader );
    // Persist every owned chunk's mobs (World::cleanup).
    void persist_all( );

    // 2009scape bridge attach/detach (its MCP hello names
    // "2009scape-bridge"): on = mobs only come from the bridge — all local
    // spawning suppressed and live locals culled; off = normal spawning.
    void set_bridge_mode( bool on );

    // ---- Multiplayer sync (NetEntities drives these; all no-ops in single
    // player). Local mobs_* file reads/writes are off in multiplayer mode.
    void set_multiplayer_mode( bool mp_mode, NetEntities *net );
    bool multiplayer_mode( ) const { return this->mp_mode; }
    // Whether a raycast-resolved mob is a remote-owned mirror (hitting it
    // sends ENTITY_ACTION instead of applying damage locally).
    bool net_mirror_at( int index ) const { return index >= 0 && this->mobs[ index ].net.mirror; }
    NetEntityId net_id_at( int index ) const { return index >= 0 ? this->mobs[ index ].net.id : 0; }
    // Local hurt feedback for a mirror hit (flash + sfx, no damage). The
    // sfx gain falls off against listener_pos (the local camera).
    void mirror_hit_feedback( int index, const glm::dvec3 &listener_pos );
    // Incoming record handlers (called by NetEntities).
    void net_apply_spawn( const NetEntityRecord &rec, bool mirror );
    // listener_pos (the local camera) fades the flag-edge sfx playback.
    void net_apply_state( const NetEntityStateEntry &e, const glm::dvec3 &listener_pos );
    void net_apply_remove( NetEntityId net_id );
    // ENTITY_ACTION forwarded to us as the chunk's owner (HIT).
    void net_apply_action( RepGameState &state, const NetEntityActionPayload &p );
    // CHUNK_ROLE: drop the chunk (NONE) or re-sync its mob records
    // (VIEWER -> mirrors, OWNER -> locally simulated; populated==0 re-runs
    // the deterministic natural roll on the live chunk — skipping
    // `removed_natural` indices and ids already live locally — and reports
    // CHUNK_POPULATED).
    void net_apply_chunk_role( RepGameState &state, const glm::ivec3 &chunk, uint8_t role, uint8_t populated, const std::vector<NetEntityRecord> &records,
                               const std::vector<uint8_t> &removed_natural, const std::set<NetEntityId> &keep_ids );
    // ENTITY_TRANSFER adopt=0: become a mirror if still viewed, else drop.
    void net_release_entity( const NetEntityRecord &rec, bool still_viewed );
    // Owner-side outbound batch (same cadence/keyframes as items).
    void collect_net_state( NetEntities &net, std::vector<NetEntityStateEntry> &out, long tick_number );
    // Sync state of a live mob by net id (ENTITY_STATE delta baselines).
    const NetSync *find_net_sync( NetEntityId net_id );

    size_t count( ) const { return this->mobs.size( ); }
    // mp_test dump seam: snapshot of every live mob (remote players
    // included).
    std::vector<Mob> debug_mobs( ) const { return this->mobs; }
    size_t remote_count( ) const {
        size_t n = 0;
        for ( const Mob &mob : this->mobs ) {
            n += mob.uid != 0;
        }
        return n;
    }
    void population( MobPopulation &out ) const {
        for ( const Mob &mob : this->mobs ) {
            if ( mob.uid != 0 ) {
                out.players++;
            } else if ( mob.net.mirror ) {
                out.mirror++;
            } else if ( mob.natural_id != 0 ) {
                out.natural++;
            } else if ( mob.despawnable ) {
                out.despawnable++;
            } else {
                out.other++;
            }
            out.frozen += mob.uid == 0 && mob.no_ai != 0;
        }
    }
    bool is_enabled( ) const { return this->enabled; }
    const MobSpawnDiag &spawner_diag( ) const { return this->spawn_diag; }
    void cleanup( );
};

// Recovers angle_H/angle_V (degrees) from the rotation matrix the network
// layer ships in player-location packets: RepGame::build_camera_view makes
// rot = RY(180 - H) * RX(V). Pure math, kept here for rep_tests.
inline void mob_look_from_camera_rotation( const glm::mat4 &rot, float *yaw_deg, float *pitch_deg ) {
    // M = RY(a)*RX(b): M[1][2] = -sin b, M[2][0] = -sin a, M[0][0] = cos a
    // (glm is column-major: m[col][row]).
    *pitch_deg = glm::degrees( asinf( glm::clamp( -rot[ 2 ][ 1 ], -1.0f, 1.0f ) ) );
    const float a = atan2f( -rot[ 0 ][ 2 ], rot[ 0 ][ 0 ] );
    float yaw = 180.0f - glm::degrees( a );
    yaw = fmodf( yaw + 360.0f, 360.0f );
    *yaw_deg = yaw;
}

// Head-look animator angles for update_render's bone_anim (added to the
// bone's rest rotation in mob_bone_local_matrix). head_yaw > 0 turns the
// head in the +yaw sense of the forward convention (sin yaw, 0, -cos yaw);
// head_pitch > 0 looks up. In the bone's pivot frame a +X rotation pitches
// the face up and a -Y rotation turns it toward +yaw.
inline glm::vec3 mob_head_anim( float head_yaw, float head_pitch ) {
    return glm::vec3( head_pitch, -head_yaw, 0.0f );
}

// Model-space transform helpers (model pixels, 1/16 block), shared by
// MobManager::update_render and other model consumers (minecarts).
// mob_bone_local_matrix is a bone's pivot rotation + anim; mob_bone_worlds
// composes locals through the parent chain (null anim args = rest pose);
// mob_cube_matrix is a cube's origin/size box plus an optional cube.rot
// spin about the bone pivot.
glm::mat4 mob_bone_local_matrix( const MobBoneDef &bone, const glm::vec3 &anim_rot, const glm::vec3 &anim_offset );
void mob_bone_worlds( const MobModelDef &model, const glm::vec3 *anim_rot, const glm::vec3 *anim_offset, glm::mat4 *out );
glm::mat4 mob_cube_matrix( const MobBoneDef &bone, const MobCubeDef &cube );

// Bone-name → animator-role bindings, resolved once per (MobType, model)
// pair in mobs.cpp instead of per-frame strcmp probes. Indices are into the
// matching MobTypeDef name array (-1 = no match); a bone can hold several
// roles at once. Exposed for the rep_tests equivalence check.
struct MobBoneBinding {
    int8_t leg = -1;      // MobTypeDef::bone_legs[0..3]
    int8_t arm = -1;      // bone_arms[0..1]
    int8_t wing = -1;     // bone_wings[0..1]
    int8_t tentacle = -1; // atoi suffix of "tentacles_N"
    int8_t rod = -1;      // atoi suffix of "upperBodyPartsN"
    uint8_t head = 0;     // bone == bone_head
    uint8_t body = 0;     // bone == bone_body
};
struct MobTypeBindings {
    MobBoneBinding bones[ 32 ]; // only the first min(bone_count, 32) resolve
    int8_t held_arm_bone = -1;  // bone index matching bone_arms[1]
};
const MobTypeBindings &mob_bone_bindings( MobType type, bool sheared );
