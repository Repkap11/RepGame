#include "common/bridge/voxelize.hpp"

#include "common/block.hpp"
#include "common/bridge/scene_client.hpp"
#include "common/bridge/voxelize_entries.hpp"
#include "voxelize_internal.hpp"
#include "common/chunk.hpp"
#include "common/external_content.hpp"
#include "common/game/game_state.hpp"
#include "common/player_data.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cctype>
#include <functional>
#include <initializer_list>
#include <list>
#include <memory>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bridge2009 {

int entry_priority( BlockID id ) {
    return block_definition_get_definition( id )->collides_with_player ? 2 : 1;
}

// Equal rank keeps the established merge order (notably doors after walls),
// while a collision-bearing wall wins over a grass tuft or carpet no matter
// which loc or adjacent zone was voxelized first.
void merge_entry( EntryMap &entries, const Entry &entry ) {
    const PosKey key{ entry.x, entry.y, entry.z };
    const auto existing = entries.find( key );
    if ( existing == entries.end() || entry.priority >= existing->second.priority ) entries[ key ] = entry;
}

// Imported ground cover puts a SHORT_GRASS cell under every sampled mesh
// point — thousands of drawn instances per zone. Vertically stacked pairs
// become a two-cell tall grass plant (a run of 3 leaves a short grass on
// top), then a deterministic position hash keeps ~1/4 of plants — identical
// survivors every run and in the static bake and live overlay alike. A tall
// pair drops or survives as a unit keyed on its lower cell.
void thin_short_grass( EntryMap &entries ) {
    // Pair SHORT_GRASS cells bottom-up within each (x,z) column.
    for ( auto it = entries.begin(); it != entries.end(); ++it ) {
        const PosKey &p = it->first;
        if ( it->second.state.id != SHORT_GRASS ) continue;
        const auto below = entries.find( PosKey{ p.x, p.y - 1, p.z } );
        if ( below != entries.end() && below->second.state.id == SHORT_GRASS ) continue;
        for ( int y = p.y; ; y += 2 ) {
            const auto lo = entries.find( PosKey{ p.x, y, p.z } );
            const auto hi = entries.find( PosKey{ p.x, y + 1, p.z } );
            if ( lo == entries.end() || lo->second.state.id != SHORT_GRASS ) break;
            if ( hi == entries.end() || hi->second.state.id != SHORT_GRASS ) break;
            lo->second.state = BlockState{ TALL_GRASS, 0, 0, TALL_GRASS, 0, 0 };
            hi->second.state = BlockState{ TALL_GRASS_UPPER, 0, 0, TALL_GRASS_UPPER, 0, 0 };
        }
    }
    const auto keep = []( const PosKey &p ) {
        uint32_t h = uint32_t( p.x ) * 0x9E3779B1u + uint32_t( p.y ) * 0x85EBCA77u + uint32_t( p.z ) * 0xC2B2AE3Du;
        h ^= h >> 16;
        h *= 0x7FEB352Du;
        h ^= h >> 15;
        h *= 0x846CA68Bu;
        h ^= h >> 16;
        return h % 4 == 0;
    };
    for ( auto it = entries.begin(); it != entries.end(); ) {
        const PosKey &p = it->first;
        const BlockID id = it->second.state.id;
        // TALL_GRASS_UPPER is decided with its lower cell; skip it here.
        if ( id == TALL_GRASS_UPPER ) {
            ++it;
            continue;
        }
        if ( id != SHORT_GRASS && id != TALL_GRASS ) {
            ++it;
            continue;
        }
        if ( keep( p ) ) {
            ++it;
            continue;
        }
        if ( id == TALL_GRASS ) entries.erase( PosKey{ p.x, p.y + 1, p.z } );
        it = entries.erase( it );
    }
}

BlockState make_state( BlockID id, int rotation, bool waterlogged ) {
    return BlockState{ id, static_cast<unsigned char>( rotation ), 0, id, static_cast<unsigned char>( waterlogged ? 1 : 0 ), 0 };
}

void put_entry( EntryMap &entries, int x, int y, int z, BlockID id, int rotation, bool waterlogged, int priority ) {
    const PosKey key{ x, y, z };
    // The bridge mirrors authoritative scenery, not a fluid simulation initial
    // condition. WATER+waterlogged is otherwise redundant and marks the cell
    // static so a neighbor edit can't make an imported river reshape the world.
    entries[ key ] = Entry{ x, y, z, make_state( id, rotation, waterlogged || id == WATER ), priority >= 0 ? priority : entry_priority( id ) };
}

int round_half_even( double value ) {
    return int( std::nearbyint( value ) );
}

int terrain_row( double units ) {
    return int( std::floor( units + 0.5 ) );
}

namespace {

struct VoxelZone {
    // Static half: terrain + locs the server can't mutate. This is also the
    // restore target when a live dynamic loc disappears — the role the Python
    // bridge's SceneUnderlay played.
    std::vector<Entry> dense_static;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid_static;
    // Dynamic half: mutable locs (trees, doors, rocks, …) at their cached
    // state. Chunk generation writes it as the baseline; the live overlay only
    // stores deviations from it.
    std::vector<Entry> dense_dyn;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid_dyn;
    std::vector<GroundColumn> ground;
};

int64_t voxel_grid_key( int x, int z ) {
    constexpr int cell = 8;
    const int gx = floor_div_pos( x, cell );
    const int gz = floor_div_pos( z, cell );
    return ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
}

void index_entries( const EntryMap &entries, std::vector<Entry> &dense, std::unordered_map<int64_t, std::vector<uint32_t>> &grid ) {
    dense.reserve( entries.size() );
    for ( const auto &pair : entries ) dense.push_back( pair.second );
    for ( uint32_t i = 0; i < dense.size(); i++ ) {
        grid[ voxel_grid_key( dense[ i ].x, dense[ i ].z ) ].push_back( i );
    }
}

struct VoxelCache {
    std::mutex mutex;
    std::list<std::pair<int64_t, std::shared_ptr<const VoxelZone>>> lru;
    std::unordered_map<int64_t, std::list<std::pair<int64_t, std::shared_ptr<const VoxelZone>>>::iterator> index;
    std::unordered_map<int64_t, std::shared_ptr<std::mutex>> zone_mutexes;
};

VoxelCache &voxel_cache() {
    static VoxelCache c;
    return c;
}

int64_t scene_key( const Scene &scene ) {
    return ( int64_t( uint32_t( scene.zone_x ) ) << 32 ) | uint32_t( scene.zone_y );
}

std::shared_ptr<const VoxelZone> voxelize_zone_cached( const std::shared_ptr<const Scene> &scene ) {
    VoxelCache &c = voxel_cache();
    const int64_t key = scene_key( *scene );
    std::shared_ptr<std::mutex> zone_mutex;
    {
        std::lock_guard<std::mutex> lock( c.mutex );
        auto existing = c.index.find( key );
        if ( existing != c.index.end() ) {
            auto it = existing->second;
            c.lru.splice( c.lru.begin(), c.lru, it );
            return it->second;
        }
        zone_mutex = c.zone_mutexes[ key ];
        if ( zone_mutex == nullptr ) {
            zone_mutex = std::make_shared<std::mutex>();
            c.zone_mutexes[ key ] = zone_mutex;
        }
    }

    // Terrain workers voxelize distinct scene zones concurrently. The per-zone
    // mutex only deduplicates simultaneous requests for the same zone; holding
    // the global cache mutex across sampling would serialize the worker pool.
    std::lock_guard<std::mutex> zone_lock( *zone_mutex );
    {
        std::lock_guard<std::mutex> lock( c.mutex );
        auto existing = c.index.find( key );
        if ( existing != c.index.end() ) {
            auto it = existing->second;
            c.lru.splice( c.lru.begin(), c.lru, it );
            return it->second;
        }
    }

    auto zone = std::make_shared<VoxelZone>();
    EntryMap static_entries, dyn_entries;
    voxelize_terrain( *scene, static_entries, zone->ground, voxel_scale() );
    voxelize_scene_entries( *scene, static_entries, dyn_entries );
    index_entries( static_entries, zone->dense_static, zone->grid_static );
    index_entries( dyn_entries, zone->dense_dyn, zone->grid_dyn );
    std::shared_ptr<const VoxelZone> immutable = zone;
    std::lock_guard<std::mutex> lock( c.mutex );
    c.index.erase( key );
    c.lru.emplace_front( key, immutable );
    c.index[ key ] = c.lru.begin();
    constexpr size_t max_zones = 48;
    while ( c.lru.size() > max_zones ) {
        c.index.erase( c.lru.back().first );
        c.lru.pop_back();
    }
    return immutable;
}

// Non-blocking probe for the decoded VoxelZone — never voxelizes. The game
// thread uses this (with peek_zone) to defer live-scene application until the
// prefetch pool has warmed the zones it needs.
std::shared_ptr<const VoxelZone> peek_voxel_zone( const Scene &scene ) {
    VoxelCache &c = voxel_cache();
    std::lock_guard<std::mutex> lock( c.mutex );
    const auto existing = c.index.find( scene_key( scene ) );
    if ( existing == c.index.end() ) return nullptr;
    auto it = existing->second;
    c.lru.splice( c.lru.begin(), c.lru, it );
    return it->second;
}

// ---- live loc overlay ------------------------------------------------------
// The live scene (REPGAME_2009SCAPE_LIVE) carries the server's current loc
// state — varp/multi-loc swaps and zone-packet adds/removals. Each new record
// is voxelized here with the same loc_entries/mesh path the static zones use
// and diffed against the baked dynamic state. Only deviations become a
// world-cell overlay: unchanged cache scenery costs no writes, changed or
// server-added locs override the bake, and removed locs leave overlay
// tombstones restoring the static zone's non-dynamic content.

struct LiveLocEntries {
    EntryMap entries;
    bool door = false;
};

struct LiveOverlay {
    std::mutex mutex;
    // Live deviations from the baked dynamic state per world cell — what chunk
    // generation writes on top of the full baked scene. Guarded by mutex
    // (terrain workers read it during chunk generation).
    std::unordered_map<PosKey, BlockState, PosHash> cells;
    // cells bucketed by grid cell so chunk generation only scans its footprint.
    std::unordered_map<int64_t, std::vector<PosKey>> buckets;
    // Cells write_bulk_cell failed on — retried each poll against the current
    // target (the Python bridge's commit_observed 'failed' set).
    std::unordered_set<PosKey, PosHash> pending;
    // Game-thread-only: per-loc-entry cache keyed by the fields that feed
    // loc_entries + mesh sampling; cleared when the scene origin shifts.
    std::unordered_map<uint64_t, LiveLocEntries> loc_cache;
    int32_t cache_origin_x = INT32_MIN;
    int32_t cache_origin_y = 0;
    // Scene-origin settling: the Python mirror skipped diffing for a moment
    // after the scene frame shifted so half-streamed edges aren't mirrored.
    int32_t settle_origin_x = INT32_MIN;
    int32_t settle_origin_y = 0;
    std::chrono::steady_clock::time_point origin_changed_at;
    bool origin_pending = false;
    // Game-thread-only: a taken live scene whose zones aren't all cached yet —
    // retried every tick until live_apply_scene accepts it.
    std::shared_ptr<const Scene> deferred;
};

LiveOverlay &live_overlay() {
    static LiveOverlay ov;
    return ov;
}

uint64_t live_loc_key( const Scene &scene, const SceneLoc &loc ) {
    uint64_t h = 14695981039346656037ull;
    const int32_t fields[] = { scene.origin_x,   scene.origin_y,   loc.id,
        loc.type_id,          loc.level,          loc.tile_x,      loc.tile_y,
        loc.pos_x,            loc.pos_y,          loc.shape,       loc.rotation,
        loc.interactive ? 1 : 0, loc.animated ? 1 : 0,
        loc.min_bounds[ 0 ],  loc.min_bounds[ 1 ], loc.min_bounds[ 2 ],
        loc.max_bounds[ 0 ],  loc.max_bounds[ 1 ], loc.max_bounds[ 2 ],
        loc.color,            loc.tex,            loc.tex_color,   loc.fill,
        loc.blockwalk,        int32_t( atmosphere_tier( scene.atmosphere_ambient_at( loc.tile_x, loc.tile_y ) ) ),
        loc.geometry,         loc.geometry_pos[ 0 ], loc.geometry_pos[ 1 ], loc.geometry_pos[ 2 ] };
    h = fnv1a_update( h, fields, sizeof( fields ) );
    h = fnv1a_update( h, loc.name.data(), loc.name.size() );
    h = fnv1a_update( h, loc.options_joined.data(), loc.options_joined.size() );
    return h;
}

const LiveLocEntries &live_loc_entries( const Scene &scene, const SceneLoc &loc, LiveOverlay &ov, MeshOffsetCache &offset_cache ) {
    const uint64_t key = live_loc_key( scene, loc );
    const auto existing = ov.loc_cache.find( key );
    if ( existing != ov.loc_cache.end() ) return existing->second;
    LiveLocEntries computed;
    loc_entries( scene, loc, computed.entries );
    const std::string kind = classify_voxel_loc_impl( loc );
    computed.door = kind == "door";
    replace_with_mesh_voxels( scene, loc, kind, computed.entries, offset_cache );
    if ( kind == "roof" ) roof_stair_edges( computed.entries );
    thin_short_grass( computed.entries );
    return ov.loc_cache.emplace( key, std::move( computed ) ).first->second;
}

bool states_equal( const BlockState &a, const BlockState &b ) {
    return a.id == b.id && a.rotation == b.rotation && a.display_id == b.display_id;
}

// The fallback fill generation writes for cells no fetched zone covers.
BlockState flat_fallback_state( int y ) {
    return make_state( y <= flat_y() ? SANDSTONE : AIR );
}

// What chunk generation puts at this cell without the live overlay — the
// restore target when a live loc disappears: the covering zone's non-dynamic
// content, or the flat fallback when the cell is outside every fetched zone.

// Peek-only: reports the cached baked state without socket or voxelization
// work. Returns false when the covering zone (or its VoxelZone) isn't cached;
// callers either prefetch-and-defer (live apply) or skip the cell.
bool static_state_at( int x, int y, int z, BlockState &out ) {
    const int tx = int( std::floor( rs_tile_x_from_world_x( x ) ) );
    const int ty = int( std::floor( rs_tile_y_from_world_z( z ) ) );
    std::shared_ptr<const Scene> scene;
    if ( !peek_zone( zone_index_for_tile_x( tx ), zone_index_for_tile_y( ty ), scene ) ) return false;
    if ( scene == nullptr ) {
        out = flat_fallback_state( y );
        return true;
    }
    const std::shared_ptr<const VoxelZone> zone = peek_voxel_zone( *scene );
    if ( zone == nullptr ) return false;
    const auto bucket = zone->grid_static.find( voxel_grid_key( x, z ) );
    if ( bucket != zone->grid_static.end() ) {
        for ( const uint32_t index : bucket->second ) {
            const Entry &entry = zone->dense_static[ index ];
            if ( entry.x == x && entry.y == y && entry.z == z ) {
                out = entry.state;
                return true;
            }
        }
    }
    if ( !zone->ground.empty() ) {
        const int scale = voxel_scale();
        const int W = SCENE_SIZE * scale;
        const int off_x = ( scene->origin_x - BRIDGE_REFERENCE_X - SCENE_HALF ) * scale;
        const int off_z = ( BRIDGE_REFERENCE_Y - scene->origin_y + SCENE_HALF ) * scale;
        const int u = x - off_x;
        const int v = off_z - z;
        if ( u >= 0 && u < W && v >= 0 && v < W ) {
            const GroundColumn &col = zone->ground[ u * W + v ];
            out = make_state( y < col.top ? fill_block( col, y ) : AIR );
            return true;
        }
    }
    out = flat_fallback_state( y );
    return true;
}

// The zone lattice cells a live-scene apply touches: the stable interior
// padded by the live margin so edge-spanning models are part of the same
// baseline chunk writes. Also the set static_state_at lookups stay inside.
std::vector<std::pair<int, int>> live_covering_zones( int x1, int z1, int x2, int z2 ) {
    const int scale = voxel_scale();
    const int pad = 12 * scale;
    const double tx_a = rs_tile_x_from_world_x( x1 - pad );
    const double tx_b = rs_tile_x_from_world_x( x2 + pad );
    const double ty_a = rs_tile_y_from_world_z( z1 - pad );
    const double ty_b = rs_tile_y_from_world_z( z2 + pad );
    const int tx_lo = int( std::floor( std::min( tx_a, tx_b ) ) );
    const int tx_hi = int( std::floor( std::max( tx_a, tx_b ) ) );
    const int ty_lo = int( std::floor( std::min( ty_a, ty_b ) ) );
    const int ty_hi = int( std::floor( std::max( ty_a, ty_b ) ) );
    const int zx0 = zone_index_for_tile_x( tx_lo );
    const int zx1 = zone_index_for_tile_x( tx_hi );
    const int zy0 = zone_index_for_tile_y( ty_lo );
    const int zy1 = zone_index_for_tile_y( ty_hi );

    std::vector<std::pair<int, int>> zones;
    for ( int zx = std::min( zx0, zx1 ); zx <= std::max( zx0, zx1 ); zx += 13 ) {
        for ( int zy = std::min( zy0, zy1 ); zy <= std::max( zy0, zy1 ); zy += 13 ) {
            zones.emplace_back( zx, zy );
        }
    }
    return zones;
}

// Collect the baked dynamic-loc state covering the live scene's stable
// interior. Peek-only: zones not yet cached contribute nothing (live apply
// prefetches and defers until every covering zone is ready).
bool baked_dynamic_entries( int x1, int z1, int x2, int z2, EntryMap &baked ) {
    bool any = false;
    for ( const std::pair<int, int> &zone_coord : live_covering_zones( x1, z1, x2, z2 ) ) {
        std::shared_ptr<const Scene> zone_scene;
        // A zone that won't fetch contributes no baked entries; its cells
        // diff against the flat fallback via static_state_at instead.
        if ( !peek_zone( zone_coord.first, zone_coord.second, zone_scene ) || zone_scene == nullptr ) continue;
        const std::shared_ptr<const VoxelZone> zone = peek_voxel_zone( *zone_scene );
        if ( zone == nullptr ) continue;
        any = true;
        for ( const Entry &entry : zone->dense_dyn ) {
            const PosKey pos{ entry.x, entry.y, entry.z };
            if ( pos.x >= x1 && pos.x <= x2 && pos.z >= z1 && pos.z <= z2 ) merge_entry( baked, entry );
        }
    }
    return any;
}

// Returns false when the scene must be retried later: still settling after an
// origin shift, or some covering zone isn't fetched/voxelized yet (those are
// prefetched here so a retry never blocks the game thread on the socket).
bool live_apply_scene( World &world, const Scene &scene ) {
    LiveOverlay &ov = live_overlay();
    const auto now = std::chrono::steady_clock::now();
    if ( scene.origin_x != ov.settle_origin_x || scene.origin_y != ov.settle_origin_y ) {
        if ( ov.settle_origin_x != INT32_MIN ) {
            ov.origin_changed_at = now;
            ov.origin_pending = true;
        }
        ov.settle_origin_x = scene.origin_x;
        ov.settle_origin_y = scene.origin_y;
    }
    if ( ov.origin_pending ) {
        if ( now - ov.origin_changed_at < std::chrono::milliseconds( 2500 ) ) return false;
        ov.origin_pending = false;
    }

    const int scale = voxel_scale();
    // The outer map squares of the live scene oscillate while streaming — only
    // the stable interior is write-authoritative (Python: 12 * scale margin).
    const int margin = 12 * scale;
    const int x_lo = int( std::lround( world_x_from_rs_subtile( scene.origin_x, 0 ) ) );
    const int x_hi = int( std::lround( world_x_from_rs_subtile( scene.origin_x, SCENE_SIZE * scale - 1 ) ) );
    const int z_lo = int( std::lround( world_z_from_rs_subtile( scene.origin_y, SCENE_SIZE * scale - 1 ) ) );
    const int z_hi = int( std::lround( world_z_from_rs_subtile( scene.origin_y, 0 ) ) );
    const int x1 = std::min( x_lo, x_hi ) + margin, x2 = std::max( x_lo, x_hi ) - margin;
    const int z1 = std::min( z_lo, z_hi ) + margin, z2 = std::max( z_lo, z_hi ) - margin;
    const auto in_region = [x1, x2, z1, z2]( const PosKey &p ) { return p.x >= x1 && p.x <= x2 && p.z >= z1 && p.z <= z2; };

    // Readiness gate: every covering zone must already be fetched (peek_zone)
    // and, when present, voxelized (peek_voxel_zone) — everything below is
    // peek-only so the game thread never blocks on a socket round-trip or a
    // full zone voxelization. Missing pieces are queued on the prefetch pool
    // and the scene is deferred to a later tick.
    std::vector<std::pair<int, int>> missing;
    for ( const std::pair<int, int> &zone_coord : live_covering_zones( x1, z1, x2, z2 ) ) {
        std::shared_ptr<const Scene> zone_scene;
        if ( peek_zone( zone_coord.first, zone_coord.second, zone_scene ) &&
             ( zone_scene == nullptr || peek_voxel_zone( *zone_scene ) != nullptr ) ) {
            continue;
        }
        missing.push_back( zone_coord );
    }
    if ( !missing.empty() ) {
        prefetch_zones( missing );
        return false;
    }

    // loc_entries resolves against the scene origin; a frame shift re-keys
    // every loc.
    if ( scene.origin_x != ov.cache_origin_x || scene.origin_y != ov.cache_origin_y ) {
        ov.loc_cache.clear();
        ov.cache_origin_x = scene.origin_x;
        ov.cache_origin_y = scene.origin_y;
    }

    EntryMap desired;
    std::vector<const EntryMap *> door_maps;
    MeshOffsetCache offset_cache;
    for ( const SceneLoc &loc : scene.locs ) {
        if ( !dynamic_loc( loc ) ) continue;
        const LiveLocEntries &cached = live_loc_entries( scene, loc, ov, offset_cache );
        if ( cached.door ) {
            door_maps.push_back( &cached.entries );
        } else {
            for ( const auto &pair : cached.entries ) merge_entry( desired, pair.second );
        }
    }
    for ( const EntryMap *doors : door_maps ) {
        for ( const auto &pair : *doors ) merge_entry( desired, pair.second );
    }

    EntryMap baked;
    // No covering zone has map data: nothing to diff against, drop the scene.
    if ( !baked_dynamic_entries( x1, z1, x2, z2, baked ) ) return true;

    std::unordered_set<PosKey, PosHash> positions;
    for ( const auto &pair : desired ) {
        if ( in_region( pair.first ) ) positions.insert( pair.first );
    }
    for ( const auto &pair : baked ) positions.insert( pair.first );
    {
        std::lock_guard<std::mutex> lock( ov.mutex );
        for ( const auto &pair : ov.cells ) {
            if ( in_region( pair.first ) ) positions.insert( pair.first );
        }
        for ( const PosKey &pos : ov.pending ) {
            if ( in_region( pos ) ) positions.insert( pos );
        }
    }

    // Resolve every needed restore-target state before taking ov.mutex:
    // static_state_at is peek-only but still walks the zone caches, and terrain
    // workers block on this same mutex during chunk generation.
    std::unordered_map<PosKey, BlockState, PosHash> static_states;
    for ( const PosKey &pos : positions ) {
        if ( desired.find( pos ) != desired.end() && baked.find( pos ) != baked.end() ) continue;
        BlockState state;
        if ( static_state_at( pos.x, pos.y, pos.z, state ) ) static_states[ pos ] = state;
    }

    bool wrote = false;
    {
        std::lock_guard<std::mutex> lock( ov.mutex );

        const auto record = [&]( const PosKey &pos, const BlockState &state ) {
            if ( ov.cells.find( pos ) == ov.cells.end() ) {
                ov.buckets[ voxel_grid_key( pos.x, pos.z ) ].push_back( pos );
            }
            ov.cells[ pos ] = state;
        };
        const auto drop = [&]( const PosKey &pos ) {
            ov.cells.erase( pos );
            ov.pending.erase( pos );
            const int64_t key = voxel_grid_key( pos.x, pos.z );
            const auto bucket = ov.buckets.find( key );
            if ( bucket == ov.buckets.end() ) return;
            std::vector<PosKey> &keys = bucket->second;
            keys.erase( std::remove( keys.begin(), keys.end(), pos ), keys.end() );
            if ( keys.empty() ) ov.buckets.erase( bucket );
        };
        // Mirror a target state into a loaded chunk; failures queue for retry.
        // Unloaded chunks skip the write — chunk generation applies the
        // overlay (or the baked/static baseline, for removals) when they arrive.
        const auto apply = [&]( const PosKey &pos, const BlockState &state ) {
            const glm::ivec3 gpos( pos.x, pos.y, pos.z );
            const BlockState prev = world.get_loaded_block( gpos );
            if ( prev.id >= LAST_BLOCK_ID || states_equal( prev, state ) ) {
                ov.pending.erase( pos );
                return;
            }
            if ( world.write_bulk_cell( gpos, state ) ) {
                ov.pending.erase( pos );
                wrote = true;
            } else {
                ov.pending.insert( pos );
            }
        };

        const auto static_cached = [&]( const PosKey &pos, BlockState &out ) {
            const auto existing = static_states.find( pos );
            if ( existing == static_states.end() ) return false;
            out = existing->second;
            return true;
        };

        // Chunk generation starts with the cache's dynamic locs. The overlay
        // therefore only needs cells where the authoritative live scene
        // deviates from that bake: a live-only object, a changed object, or a
        // tombstone restoring non-dynamic content where a baked object was
        // removed. Cache-identical cells cost no writes at all.
        for ( const PosKey &pos : positions ) {
            BlockState final_state;
            const auto live = desired.find( pos );
            if ( live != desired.end() ) {
                final_state = live->second.state;
            } else if ( !static_cached( pos, final_state ) ) {
                continue;
            }

            BlockState baseline;
            const auto baked_entry = baked.find( pos );
            if ( baked_entry != baked.end() ) {
                baseline = baked_entry->second.state;
            } else if ( !static_cached( pos, baseline ) ) {
                continue;
            }

            const auto existing = ov.cells.find( pos );
            if ( states_equal( final_state, baseline ) ) {
                if ( existing != ov.cells.end() ) {
                    apply( pos, final_state );
                    drop( pos );
                }
                continue;
            }
            if ( existing != ov.cells.end() && states_equal( existing->second, final_state ) ) continue;
            apply( pos, final_state );
            record( pos, final_state );
        }
    }
    if ( wrote ) world.finish_bulk_writes();
    return true;
}

} // namespace

void register_dynamic_content() {
    (void)small_stones_block();
    (void)small_pebbles_block();
    (void)stone_shards_block();
    (void)debris_scatter_block();
    (void)leaf_litter_block();
    (void)wood_debris_block();
    // Prefetched scenes warm the VoxelZone cache on the pool thread so neither
    // terrain workers nor the live-apply gate pay for voxelization.
    set_zone_ready_hook( []( const std::shared_ptr<const Scene> &scene ) { (void)voxelize_zone_cached( scene ); } );
}

void live_tick( RepGameState &state ) {
    if ( !live_source_enabled() ) return;
    live_client_start();
    LiveOverlay &ov = live_overlay();
    std::shared_ptr<const Scene> scene = live_scene_take();
    // A newly taken scene supersedes a deferred one; a deferred scene retries
    // until live_apply_scene accepts it (settle done, zones cached).
    if ( scene == nullptr ) scene = ov.deferred;
    if ( scene == nullptr ) return;
    // Mirror semantics preserved from the Python bridge: live locs land as
    // ordinary world edits — single-player only, creative except bridge mode.
    // Bridge mode is the same single-player authoritative-write shape even
    // though it locks the visible game mode to survival for the hitpoints row.
    if ( state.multiplayer.is_active() || ( state.game_mode != GameMode_Creative && !state.bridge_mode ) ) return;
    if ( live_apply_scene( state.world, *scene ) ) {
        ov.deferred.reset();
    } else {
        ov.deferred = scene;
    }
}

bool load_chunk_from_scenes( Chunk &chunk ) {
    if ( !scene_source_enabled() ) return false;
    // The bridge fully determines this chunk's contents (zone data plus the
    // flat fallback fill): a recycled slot's stale cells must not leak into
    // cells no pass writes, e.g. above flat_y() in an uncovered column.
    chunk.free_block_storage();
    const glm::ivec3 chunk_pos = chunk.get_chunk_pos();
    const glm::ivec3 origin = chunk_pos * glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    const int min_x = origin.x - 1, max_x = origin.x + CHUNK_SIZE_X;
    const int min_z = origin.z - 1, max_z = origin.z + CHUNK_SIZE_Z;

    // A 64-cell chunk span covers at most 32 RS tiles at scale 2, so endpoints
    // identify the one or two zone lattice cells crossed on each axis.
    const int tx0 = int( floor( rs_tile_x_from_world_x( min_x ) ) );
    const int tx1 = int( floor( rs_tile_x_from_world_x( max_x ) ) );
    const int ty_far = int( floor( rs_tile_y_from_world_z( min_z ) ) );
    const int ty_near = int( floor( rs_tile_y_from_world_z( max_z ) ) );
    const int zx0 = zone_index_for_tile_x( std::min( tx0, tx1 ) );
    const int zx1 = zone_index_for_tile_x( std::max( tx0, tx1 ) );
    const int zy0 = zone_index_for_tile_y( std::min( ty_near, ty_far ) );
    const int zy1 = zone_index_for_tile_y( std::max( ty_near, ty_far ) );

    // Zones that fail to fetch leave their columns to the flat fallback below
    // rather than failing the whole chunk into procedural terrain. All but the
    // first zone are prefetch-queued so this worker mostly waits on per-zone
    // mutexes instead of fetching sequentially.
    std::vector<std::pair<int, int>> zone_coords;
    for ( int zx = zx0; zx <= zx1; zx += 13 ) {
        for ( int zy = zy0; zy <= zy1; zy += 13 ) {
            zone_coords.emplace_back( zx, zy );
        }
    }
    if ( zone_coords.size() > 1 ) {
        prefetch_zones( std::vector<std::pair<int, int>>( zone_coords.begin() + 1, zone_coords.end() ) );
    }
    std::vector<std::pair<std::shared_ptr<const Scene>, std::shared_ptr<const VoxelZone>>> zones;
    for ( const std::pair<int, int> &zone_coord : zone_coords ) {
        std::shared_ptr<const Scene> scene = load_zone( zone_coord.first, zone_coord.second );
        if ( scene != nullptr ) zones.push_back( { scene, voxelize_zone_cached( scene ) } );
    }
    const int scale = voxel_scale();
    const int W = SCENE_SIZE * scale;
    // Per-cell write precedence over the chunk's full internal footprint
    // (locals -1..CHUNK_SIZE per axis), flat instead of a ~260k-entry hash map.
    constexpr int prec_dim_x = CHUNK_SIZE_INTERNAL_X;
    constexpr int prec_dim_y = CHUNK_SIZE_INTERNAL_Y;
    constexpr int prec_dim_z = CHUNK_SIZE_INTERNAL_Z;
    thread_local std::vector<int16_t> written_precedence;
    written_precedence.assign( prec_dim_x * prec_dim_y * prec_dim_z, -1 );
    const auto write_cell = [&]( int wx, int wy, int wz, const BlockState &state, int precedence ) {
        const glm::ivec3 local( wx - origin.x, wy - origin.y, wz - origin.z );
        if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) return;
        const size_t index = size_t( local.y + 1 ) * prec_dim_x * prec_dim_z + size_t( local.x + 1 ) * prec_dim_z + size_t( local.z + 1 );
        if ( precedence < written_precedence[ index ] ) return;
        chunk.set_block( local, state );
        written_precedence[ index ] = int16_t( precedence );
    };
    // World-space rects each fetched zone's ground grid covers.
    struct GroundCover {
        int x0, x1, z0, z1;
    };
    std::vector<GroundCover> cover;
    for ( const auto &zone : zones ) {
        if ( zone.second->ground.empty() ) continue;
        const int off_x = ( zone.first->origin_x - BRIDGE_REFERENCE_X - SCENE_HALF ) * scale;
        const int off_z = ( BRIDGE_REFERENCE_Y - zone.first->origin_y + SCENE_HALF ) * scale;
        cover.push_back( { off_x, off_x + W - 1, off_z - W + 1, off_z } );
    }
    // Flat fallback: columns no fetched zone covers get a sandstone floor
    // (top cell at flat_y) down to the bottom of this chunk, like a superflat
    // world — so the streamed map's edge and unfetchable zones make a plain
    // slab instead of procedural mountains poking through the scene or holes
    // in the chunk sides.
    const int wy_flat = std::min( flat_y(), origin.y + CHUNK_SIZE_Y );
    if ( wy_flat >= origin.y - 1 ) {
        for ( int wx = min_x; wx <= max_x; wx++ ) {
            for ( int wz = min_z; wz <= max_z; wz++ ) {
                bool covered = false;
                for ( const GroundCover &c : cover ) {
                    if ( wx >= c.x0 && wx <= c.x1 && wz >= c.z0 && wz <= c.z1 ) {
                        covered = true;
                        break;
                    }
                }
                if ( covered ) continue;
                for ( int wy = wy_flat; wy >= origin.y - 1; wy-- ) {
                    write_cell( wx, wy, wz, make_state( SANDSTONE ), 0 );
                }
            }
        }
    }
    for ( const auto &pair : zones ) {
        const std::shared_ptr<const Scene> &scene = pair.first;
        const std::shared_ptr<const VoxelZone> &zone = pair.second;
        if ( !zone->ground.empty() ) {
            // Solid fill under every level-0 terrain column, down to the
            // bottom of this chunk — "lower than reasonable" chunks are pure
            // bedrock. Written before the entry pass so loc/mesh entries
            // (which can carve interiors) still win over the fill.
            const int off_x = ( scene->origin_x - BRIDGE_REFERENCE_X - SCENE_HALF ) * scale;
            const int off_z = ( BRIDGE_REFERENCE_Y - scene->origin_y + SCENE_HALF ) * scale;
            for ( int wx = min_x; wx <= max_x; wx++ ) {
                const int u = wx - off_x;
                if ( u < 0 || u >= W ) continue;
                for ( int wz = min_z; wz <= max_z; wz++ ) {
                    const int v = off_z - wz;
                    if ( v < 0 || v >= W ) continue;
                    const GroundColumn &col = zone->ground[ u * W + v ];
                    const int wy_max = std::min( col.top - 1, origin.y + CHUNK_SIZE_Y );
                    if ( wy_max < origin.y - 1 ) continue;
                    for ( int wy = wy_max; wy >= origin.y - 1; wy-- ) {
                        write_cell( wx, wy, wz, make_state( fill_block( col, wy ) ), 0 );
                    }
                }
            }
        }
        constexpr int grid_cell = 8;
        const int gx0 = floor_div_pos( min_x, grid_cell );
        const int gx1 = floor_div_pos( max_x, grid_cell );
        const int gz0 = floor_div_pos( min_z, grid_cell );
        const int gz1 = floor_div_pos( max_z, grid_cell );
        // The bake always includes the cache's dynamic locs. With the live
        // channel on, the overlay applied below carries only deviations from
        // this baseline, so an unchanged scene costs no mirror writes.
        const std::pair<const std::vector<Entry> *, const std::unordered_map<int64_t, std::vector<uint32_t>> *> layers[] = {
            { &zone->dense_static, &zone->grid_static },
            { &zone->dense_dyn, &zone->grid_dyn },
        };
        for ( size_t layer = 0; layer < 2; layer++ ) {
            for ( int gx = gx0; gx <= gx1; gx++ ) {
                for ( int gz = gz0; gz <= gz1; gz++ ) {
                    const int64_t key = ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
                    const auto bucket = layers[ layer ].second->find( key );
                    if ( bucket == layers[ layer ].second->end() ) continue;
                    for ( const uint32_t index : bucket->second ) {
                        const Entry &entry = ( *layers[ layer ].first )[ index ];
                        const glm::ivec3 local( entry.x - origin.x, entry.y - origin.y, entry.z - origin.z );
                        if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) continue;
                        write_cell( entry.x, entry.y, entry.z, entry.state, int( layer + 1 ) * 10 + entry.priority );
                    }
                }
            }
        }
    }
    if ( live_source_enabled() ) {
        LiveOverlay &ov = live_overlay();
        std::lock_guard<std::mutex> lock( ov.mutex );
        constexpr int grid_cell = 8;
        const int gx0 = floor_div_pos( min_x, grid_cell );
        const int gx1 = floor_div_pos( max_x, grid_cell );
        const int gz0 = floor_div_pos( min_z, grid_cell );
        const int gz1 = floor_div_pos( max_z, grid_cell );
        for ( int gx = gx0; gx <= gx1; gx++ ) {
            for ( int gz = gz0; gz <= gz1; gz++ ) {
                const int64_t key = ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
                const auto bucket = ov.buckets.find( key );
                if ( bucket == ov.buckets.end() ) continue;
                for ( const PosKey &pos : bucket->second ) {
                    const glm::ivec3 local( pos.x - origin.x, pos.y - origin.y, pos.z - origin.z );
                    if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) continue;
                    const auto cell = ov.cells.find( pos );
                    if ( cell == ov.cells.end() ) continue;
                    chunk.set_block( local, cell->second );
                }
            }
        }
    }
    // The bridge is authoritative for every chunk once enabled: the fallback
    // fill above covers whatever the fetched zones don't, so this path never
    // falls through to procedural mapgen.
    return true;
}

} // namespace bridge2009
