#include "mesh_sample_cache.hpp"
#include "voxelize_internal.hpp"

#include <algorithm>
#include <unordered_set>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bridge2009 {

MeshSampleCache::Samples MeshSampleCache::find_locked( uint64_t key ) {
    const auto it = index.find( key );
    if ( it == index.end() ) return {};
    lru.splice( lru.begin(), lru, it->second );
    return it->second->samples;
}

MeshSampleCache::Samples MeshSampleCache::find( uint64_t key ) {
    std::lock_guard<std::mutex> lock( mutex );
    return find_locked( key );
}

MeshSampleCache::Samples MeshSampleCache::remember( uint64_t key, Samples samples ) {
    std::lock_guard<std::mutex> lock( mutex );
    if ( auto hit = find_locked( key ) ) return hit;

    // Include the vector, both container entries, and an allowance for node links,
    // buckets, the shared_ptr control block and allocation headers.
    constexpr size_t overhead = sizeof( Entry ) + sizeof( Index::value_type ) + sizeof( std::vector<MeshPoint> ) + 8 * sizeof( void * );
    if ( budget < overhead || samples->capacity() > ( budget - overhead ) / sizeof( MeshPoint ) ) return samples;
    const size_t entry_bytes = overhead + samples->capacity() * sizeof( MeshPoint );
    while ( bytes > budget - entry_bytes ) {
        const Entry &oldest = lru.back();
        index.erase( oldest.key );
        bytes -= oldest.bytes;
        lru.pop_back();
    }

    List pending;
    pending.push_front( { key, samples, entry_bytes } );
    index.emplace( key, pending.begin() );
    lru.splice( lru.begin(), pending );
    bytes += entry_bytes;
    return samples;
}

namespace {

constexpr int MESH_DIRECT_KINDS_MASK = 0;

struct MeshKey {
    int x, y, z, style;
    bool operator==( const MeshKey &o ) const { return x == o.x && y == o.y && z == o.z && style == o.style; }
};

struct MeshHash {
    size_t operator()( const MeshKey &p ) const {
        return size_t( uint32_t( p.x ) * 73856093u ^ uint32_t( p.y ) * 19349663u ^ uint32_t( p.z ) * 83492791u ^ uint32_t( p.style ) * 2654435761u );
    }
};

// Scalar port of sample_mesh_model(): dense barycentric triangle samples, then
// xyz+style deduplication. Positions stay in cache units; the caller applies
// the model placement transform and voxel quantization.
std::vector<MeshPoint> sample_mesh_model( const GeometryModel &model, int scale, double vertical_scale ) {
    std::vector<MeshPoint> out;
    if ( model.vertices.size() < 3 || model.triangles.size() < 3 ) return out;
    const int tri_count = int( model.triangles.size() / 3 );
    out.reserve( size_t( tri_count ) * 32 );
    const double resolution = std::min( 128.0 / scale, 128.0 / vertical_scale ) * 0.75;
    for ( int ti = 0; ti < tri_count; ti++ ) {
        double v[ 3 ][ 3 ];
        double max_edge = 0.0;
        for ( int corner = 0; corner < 3; corner++ ) {
            const int index = model.triangles[ ti * 3 + corner ];
            if ( index < 0 || index * 3 + 2 >= int( model.vertices.size() ) ) goto next_triangle;
            for ( int axis = 0; axis < 3; axis++ ) v[ corner ][ axis ] = model.vertices[ index * 3 + axis ];
        }
        for ( int edge = 0; edge < 3; edge++ ) {
            const int a = edge, b = ( edge + 1 ) % 3;
            const double dx = v[ b ][ 0 ] - v[ a ][ 0 ], dy = v[ b ][ 1 ] - v[ a ][ 1 ], dz = v[ b ][ 2 ] - v[ a ][ 2 ];
            max_edge = std::max( max_edge, sqrt( dx * dx + dy * dy + dz * dz ) );
        }
        {
            const int steps = std::clamp( int( ceil( max_edge / resolution ) ), 2, 12 );
            const int color = ti < int( model.colors.size() ) ? model.colors[ ti ] & 0xffff : 0;
            const int texture = ti < int( model.textures.size() ) ? model.textures[ ti ] : -1;
            const int alpha = ti < int( model.alpha.size() ) ? model.alpha[ ti ] : 0;
            const int style = pack_mesh_style( color, texture, alpha );
            for ( int su = 0; su <= steps; su++ ) {
                for ( int sv = 0; sv + su <= steps; sv++ ) {
                    const double uu = double( su ) / steps;
                    const double vv = double( sv ) / steps;
                    const double ww = 1.0 - uu - vv;
                    const double px = v[ 0 ][ 0 ] * ww + v[ 1 ][ 0 ] * uu + v[ 2 ][ 0 ] * vv;
                    const double py = v[ 0 ][ 1 ] * ww + v[ 1 ][ 1 ] * uu + v[ 2 ][ 1 ] * vv;
                    const double pz = v[ 0 ][ 2 ] * ww + v[ 1 ][ 2 ] * uu + v[ 2 ][ 2 ] * vv;
                    out.push_back( MeshPoint{ int( std::nearbyint( px ) ), int( std::nearbyint( py ) ), int( std::nearbyint( pz ) ), style } );
                }
            }
        }
    next_triangle:;
    }
    std::sort( out.begin(), out.end(), []( const MeshPoint &a, const MeshPoint &b ) {
        if ( a.x != b.x ) return a.x < b.x;
        if ( a.y != b.y ) return a.y < b.y;
        if ( a.z != b.z ) return a.z < b.z;
        return a.style < b.style;
    } );
    out.erase( std::unique( out.begin(), out.end(), []( const MeshPoint &a, const MeshPoint &b ) {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.style == b.style;
    } ), out.end() );
    out.shrink_to_fit();
    return out;
}

} // namespace

uint64_t fnv1a_update( uint64_t h, const void *data, size_t size ) {
    const uint8_t *p = static_cast<const uint8_t *>( data );
    for ( size_t i = 0; i < size; i++ ) {
        h ^= p[ i ];
        h *= 1099511628211ull;
    }
    return h;
}

namespace {

template <typename T>
uint64_t fnv1a_vec( uint64_t h, const std::vector<T> &v ) {
    const uint64_t n = v.size();
    h = fnv1a_update( h, &n, sizeof( n ) );
    if ( !v.empty() ) h = fnv1a_update( h, v.data(), v.size() * sizeof( T ) );
    return h;
}

std::shared_ptr<const std::vector<MeshPoint>> sample_mesh_model_cached( const GeometryModel &model, int scale, double vertical_scale ) {
    uint64_t h = 14695981039346656037ull;
    h = fnv1a_vec( h, model.vertices );
    h = fnv1a_vec( h, model.triangles );
    h = fnv1a_vec( h, model.colors );
    h = fnv1a_vec( h, model.textures );
    h = fnv1a_vec( h, model.alpha );
    h = fnv1a_update( h, &scale, sizeof( scale ) );
    h = fnv1a_update( h, &vertical_scale, sizeof( vertical_scale ) );
    static MeshSampleCache cache( 32 * 1024 * 1024 );
    if ( auto hit = cache.find( h ) ) return hit;
    return cache.remember( h, std::make_shared<const std::vector<MeshPoint>>( sample_mesh_model( model, scale, vertical_scale ) ) );
}

} // namespace

int floor_div_pos( int value, int divisor ) {
    int q = value / divisor;
    if ( value % divisor != 0 && value < 0 ) q--;
    return q;
}

namespace {

const MeshCellOffsets *mesh_cell_offsets( int geometry, const std::vector<MeshPoint> &points, const SceneLoc &loc, int scale, double vertical_scale, MeshOffsetCache &cache, int &tx, int &ty, int &tz ) {
    const double cell_units_d = 128.0 / scale;
    const double vertical_units_d = 128.0 / vertical_scale;
    const double gx_d = loc.geometry_pos[ 0 ], gy_d = loc.geometry_pos[ 1 ], gz_d = loc.geometry_pos[ 2 ];
    if ( cell_units_d != floor( cell_units_d ) || vertical_units_d != floor( vertical_units_d ) || gx_d != floor( gx_d ) || gy_d != floor( gy_d ) || gz_d != floor( gz_d ) ) return nullptr;
    const int cell = int( cell_units_d );
    const int vcell = int( vertical_units_d );
    const int gx = int( gx_d ), gy = int( gy_d ), gz = int( gz_d );
    const int qx = floor_div_pos( gx, cell );
    const int rx = gx - qx * cell;
    const int qy = floor_div_pos( gy, vcell );
    const int ry = gy - qy * vcell;
    const int qz = floor_div_pos( gz, cell );
    const int rz = gz - qz * cell;
    tx = qx;
    ty = -qz;
    tz = qy;
    const MeshOffsetKey key{ geometry, rx, ry, rz };
    auto existing = cache.find( key );
    if ( existing != cache.end() ) return &existing->second;

    struct CellKey {
        int x, y, z, style;
        bool operator==( const CellKey &o ) const { return x == o.x && y == o.y && z == o.z && style == o.style; }
    };
    struct CellHash {
        size_t operator()( const CellKey &k ) const {
            const uint64_t h = ( uint64_t( uint32_t( k.x ) ) << 42 ) ^ ( uint64_t( uint32_t( k.y ) ) << 21 ) ^ uint64_t( uint32_t( k.z ) ) ^ ( uint64_t( uint32_t( k.style ) ) << 48 );
            return size_t( h );
        }
    };
    MeshCellOffsets out;
    out.valid = true;
    std::unordered_set<CellKey, CellHash> seen;
    for ( const MeshPoint &point : points ) {
        const int xoff = floor_div_pos( point.x + rx, cell );
        const int yoff = floor_div_pos( point.y + ry - 1, vcell );
        const int zoff = floor_div_pos( -point.z - rz, cell );
        const CellKey ck{ xoff, zoff, yoff, point.style };
        if ( seen.insert( ck ).second ) out.cells.push_back( MeshCellPoint{ ck.x, ck.y, ck.z, ck.style } );
    }
    return &cache.emplace( key, std::move( out ) ).first->second;
}

using MeshDensityCell = std::array<int, 3>; // scene subtile x, scene subtile y, base-relative vertical layer

std::vector<std::array<double, 2>> mean_shift_centers_2d( const std::vector<std::array<double, 2>> &points, double bandwidth, double merge_distance,
                                                          const std::vector<std::array<double, 2>> *seed_xy ) {
    if ( points.empty() ) return {};
    std::vector<std::array<double, 2>> seeds;
    const std::vector<std::array<double, 2>> &seed_source = seed_xy != nullptr && !seed_xy->empty() ? *seed_xy : points;
    for ( const auto &p : seed_source ) {
        seeds.push_back( { double( round_half_even( p[ 0 ] ) ), double( round_half_even( p[ 1 ] ) ) } );
    }
    std::sort( seeds.begin(), seeds.end() );
    seeds.erase( std::unique( seeds.begin(), seeds.end() ), seeds.end() );
    if ( seeds.empty() ) return {};
    std::vector<std::array<double, 2>> centers = seeds;
    const double bandwidth2 = bandwidth * bandwidth;
    for ( int iteration = 0; iteration < 12; iteration++ ) {
        double max_delta = 0.0;
        for ( auto &center : centers ) {
            double sx = 0.0, sz = 0.0;
            int count = 0;
            for ( const auto &p : points ) {
                const double dx = center[ 0 ] - p[ 0 ], dz = center[ 1 ] - p[ 1 ];
                if ( dx * dx + dz * dz <= bandwidth2 ) {
                    sx += p[ 0 ];
                    sz += p[ 1 ];
                    count++;
                }
            }
            if ( count == 0 ) continue;
            const double nx = sx / count, nz = sz / count;
            max_delta = std::max( max_delta, hypot( nx - center[ 0 ], nz - center[ 1 ] ) );
            center = { nx, nz };
        }
        if ( max_delta < 0.25 ) break;
    }

    std::vector<char> seen( centers.size(), 0 );
    std::vector<std::array<double, 2>> merged;
    for ( size_t start = 0; start < centers.size(); start++ ) {
        if ( seen[ start ] ) continue;
        std::vector<size_t> stack{ start };
        std::vector<size_t> members;
        seen[ start ] = 1;
        while ( !stack.empty() ) {
            const size_t current = stack.back();
            stack.pop_back();
            members.push_back( current );
            for ( size_t other = 0; other < centers.size(); other++ ) {
                if ( seen[ other ] ) continue;
                const double dx = centers[ current ][ 0 ] - centers[ other ][ 0 ];
                const double dz = centers[ current ][ 1 ] - centers[ other ][ 1 ];
                if ( hypot( dx, dz ) <= merge_distance ) {
                    seen[ other ] = 1;
                    stack.push_back( other );
                }
            }
        }
        double sx = 0.0, sz = 0.0;
        for ( size_t member : members ) {
            sx += centers[ member ][ 0 ];
            sz += centers[ member ][ 1 ];
        }
        merged.push_back( { sx / members.size(), sz / members.size() } );
    }
    return merged;
}

std::vector<std::set<MeshDensityCell>> voxel_edge_components( const std::set<MeshDensityCell> &cells ) {
    std::vector<MeshDensityCell> neighbor_deltas;
    for ( int dx = -1; dx <= 1; dx++ )
        for ( int dz = -1; dz <= 1; dz++ )
            for ( int dy = -1; dy <= 1; dy++ ) {
                const int axes = ( dx != 0 ) + ( dz != 0 ) + ( dy != 0 );
                if ( axes > 0 && axes <= 2 ) neighbor_deltas.push_back( { dx, dz, dy } );
            }
    std::set<MeshDensityCell> remaining = cells;
    std::vector<std::set<MeshDensityCell>> components;
    while ( !remaining.empty() ) {
        const MeshDensityCell seed = *remaining.begin();
        remaining.erase( remaining.begin() );
        std::set<MeshDensityCell> component{ seed };
        std::vector<MeshDensityCell> stack{ seed };
        while ( !stack.empty() ) {
            const MeshDensityCell cell = stack.back();
            stack.pop_back();
            for ( const MeshDensityCell &delta : neighbor_deltas ) {
                const MeshDensityCell neighbor{ cell[ 0 ] + delta[ 0 ], cell[ 1 ] + delta[ 1 ], cell[ 2 ] + delta[ 2 ] };
                auto it = remaining.find( neighbor );
                if ( it != remaining.end() ) {
                    remaining.erase( it );
                    component.insert( neighbor );
                    stack.push_back( neighbor );
                }
            }
        }
        components.push_back( std::move( component ) );
    }
    std::sort( components.begin(), components.end(), []( const auto &a, const auto &b ) { return a.size() > b.size(); } );
    return components;
}

std::vector<MeshDensityCell> voxel_connector_path( MeshDensityCell start, MeshDensityCell end, const std::set<MeshDensityCell> &allowed,
                                                   const std::function<bool( const MeshDensityCell & )> &valid, bool diagonal = true ) {
    std::vector<MeshDensityCell> path{ start };
    MeshDensityCell current = start;
    while ( current != end ) {
        std::vector<std::pair<int, int>> active;
        for ( int axis = 0; axis < 3; axis++ ) {
            const int delta = end[ axis ] - current[ axis ];
            if ( delta != 0 ) active.push_back( { axis, delta > 0 ? 1 : -1 } );
        }
        std::vector<std::vector<std::pair<int, int>>> moves;
        if ( diagonal ) {
            for ( size_t i = 0; i < active.size(); i++ )
                for ( size_t j = i + 1; j < active.size(); j++ ) moves.push_back( { active[ i ], active[ j ] } );
        }
        for ( const auto &move : active ) moves.push_back( { move } );
        MeshDensityCell best = current;
        int best_rank0 = INT32_MAX, best_rank1 = INT32_MAX, best_rank2 = INT32_MAX;
        for ( const auto &move : moves ) {
            MeshDensityCell candidate = current;
            for ( const auto &[ axis, step ] : move ) candidate[ axis ] += step;
            const int invalid = valid && !valid( candidate ) ? 1 : 0;
            const int dimensions = int( move.size() );
            const int dense = allowed.count( candidate ) != 0 ? 0 : 1;
            if ( invalid < best_rank0 || ( invalid == best_rank0 && -dimensions < best_rank1 ) ||
                 ( invalid == best_rank0 && -dimensions == best_rank1 && dense < best_rank2 ) ) {
                best = candidate;
                best_rank0 = invalid;
                best_rank1 = -dimensions;
                best_rank2 = dense;
            }
        }
        current = best;
        path.push_back( current );
    }
    return path;
}

std::set<MeshDensityCell> connect_sparse_mesh_cells( const std::set<MeshDensityCell> &sparse, const std::set<MeshDensityCell> &dense,
                                                     const std::function<bool( const MeshDensityCell & )> &valid ) {
    std::set<MeshDensityCell> connected = sparse;
    while ( true ) {
        const auto components = voxel_edge_components( connected );
        if ( components.size() <= 1 ) return connected;
        const auto &main = components[ 0 ];
        int best_distance = INT32_MAX;
        MeshDensityCell best_a{}, best_b{};
        for ( size_t component_index = 1; component_index < components.size(); component_index++ ) {
            for ( const MeshDensityCell &a : main ) {
                for ( const MeshDensityCell &b : components[ component_index ] ) {
                    const int distance = ( a[ 0 ] - b[ 0 ] ) * ( a[ 0 ] - b[ 0 ] ) + ( a[ 1 ] - b[ 1 ] ) * ( a[ 1 ] - b[ 1 ] ) +
                                         ( a[ 2 ] - b[ 2 ] ) * ( a[ 2 ] - b[ 2 ] );
                    if ( distance < best_distance ) {
                        best_distance = distance;
                        best_a = a;
                        best_b = b;
                    }
                }
            }
        }
        if ( best_distance == INT32_MAX ) return connected;
        for ( const MeshDensityCell &cell : voxel_connector_path( best_a, best_b, dense, valid ) ) connected.insert( cell );
    }
}

std::set<MeshDensityCell> support_mesh_trunk_cells( const std::set<MeshDensityCell> &cells, int trunk_top_layer, const std::set<MeshDensityCell> &dense,
                                                    const std::function<bool( const MeshDensityCell & )> &valid ) {
    if ( cells.empty() ) return cells;
    std::set<MeshDensityCell> supported = cells;
    int lowest = INT32_MAX;
    std::unordered_map<int64_t, int> counts;
    for ( const MeshDensityCell &cell : cells ) {
        lowest = std::min( lowest, cell[ 2 ] );
        counts[ int64_t( uint32_t( cell[ 0 ] ) ) << 32 | uint32_t( cell[ 1 ] ) ]++;
    }
    std::vector<std::pair<int, int>> columns;
    for ( const MeshDensityCell &cell : cells )
        if ( cell[ 2 ] == lowest ) columns.push_back( { cell[ 0 ], cell[ 1 ] } );
    std::sort( columns.begin(), columns.end() );
    columns.erase( std::unique( columns.begin(), columns.end() ), columns.end() );
    const auto column_count = [&]( const std::pair<int, int> &column ) {
        return counts[ int64_t( uint32_t( column.first ) ) << 32 | uint32_t( column.second ) ];
    };
    const auto best_column = *std::min_element( columns.begin(), columns.end(), [&]( const auto &a, const auto &b ) {
        if ( column_count( a ) != column_count( b ) ) return column_count( a ) > column_count( b );
        return a < b;
    } );
    MeshDensityCell previous{ best_column.first, best_column.second, lowest };
    for ( int layer = lowest + 1; layer <= trunk_top_layer; layer++ ) {
        std::vector<MeshDensityCell> layer_cells;
        for ( const MeshDensityCell &cell : cells )
            if ( cell[ 2 ] == layer ) layer_cells.push_back( cell );
        if ( layer_cells.empty() ) continue;
        const MeshDensityCell chosen = *std::min_element( layer_cells.begin(), layer_cells.end(), [&]( const MeshDensityCell &a, const MeshDensityCell &b ) {
            const int da = abs( a[ 0 ] - previous[ 0 ] ) + abs( a[ 1 ] - previous[ 1 ] );
            const int db = abs( b[ 0 ] - previous[ 0 ] ) + abs( b[ 1 ] - previous[ 1 ] );
            if ( da != db ) return da < db;
            if ( abs( a[ 0 ] - previous[ 0 ] ) != abs( b[ 0 ] - previous[ 0 ] ) ) return abs( a[ 0 ] - previous[ 0 ] ) < abs( b[ 0 ] - previous[ 0 ] );
            if ( abs( a[ 1 ] - previous[ 1 ] ) != abs( b[ 1 ] - previous[ 1 ] ) ) return abs( a[ 1 ] - previous[ 1 ] ) < abs( b[ 1 ] - previous[ 1 ] );
            return a < b;
        } );
        if ( chosen != previous ) {
            for ( const MeshDensityCell &cell : voxel_connector_path( previous, chosen, dense, valid, false ) ) supported.insert( cell );
        }
        previous = chosen;
    }
    return supported;
}

std::set<MeshDensityCell> ground_mesh_cells( const std::set<MeshDensityCell> &cells, const std::function<int( int, int )> &contact_layer ) {
    if ( cells.empty() ) return cells;
    std::set<MeshDensityCell> grounded = cells;
    int lowest = INT32_MAX;
    std::unordered_map<int64_t, int> counts;
    for ( const MeshDensityCell &cell : cells ) {
        lowest = std::min( lowest, cell[ 2 ] );
        counts[ int64_t( uint32_t( cell[ 0 ] ) ) << 32 | uint32_t( cell[ 1 ] ) ]++;
    }
    std::vector<std::pair<int, int>> candidates;
    for ( const MeshDensityCell &cell : cells )
        if ( cell[ 2 ] == lowest ) candidates.push_back( { cell[ 0 ], cell[ 1 ] } );
    std::sort( candidates.begin(), candidates.end() );
    candidates.erase( std::unique( candidates.begin(), candidates.end() ), candidates.end() );
    const auto count_column = [&]( const std::pair<int, int> &column ) {
        return counts[ int64_t( uint32_t( column.first ) ) << 32 | uint32_t( column.second ) ];
    };
    const auto column = *std::min_element( candidates.begin(), candidates.end(), [&]( const auto &a, const auto &b ) {
        if ( count_column( a ) != count_column( b ) ) return count_column( a ) > count_column( b );
        return a < b;
    } );
    const int target = contact_layer( column.first, column.second );
    for ( int layer = target; layer < lowest; layer++ ) grounded.insert( { column.first, column.second, layer } );
    return grounded;
}

std::set<MeshDensityCell> mesh_tree_density_cells( const std::vector<MeshPoint> &points, const GeometryModel &model, const SceneLoc &loc, int scale,
                                                   double vertical_scale ) {
    const double cell_units = 128.0 / scale;
    const double vertical_units = 128.0 / vertical_scale;
    struct AbsolutePoint {
        double x, y, z;
    };
    std::vector<AbsolutePoint> absolute;
    absolute.reserve( points.size() );
    std::unordered_map<int, std::vector<size_t>> layers;
    for ( size_t i = 0; i < points.size(); i++ ) {
        const MeshPoint &point = points[ i ];
        const double ax = point.x + loc.geometry_pos[ 0 ];
        const double ay = point.y + loc.geometry_pos[ 1 ];
        const double az = point.z + loc.geometry_pos[ 2 ];
        absolute.push_back( { ax, ay, az } );
        const int layer = int( floor( ( ay - 1e-4 ) / vertical_units ) );
        layers[ layer ].push_back( i );
    }
    std::unordered_map<int, std::vector<size_t>> vertex_layers;
    for ( size_t i = 0; i + 2 < model.vertices.size(); i += 3 ) {
        const double ay = model.vertices[ i + 1 ] + loc.geometry_pos[ 1 ];
        const int layer = int( floor( ( ay - 1e-4 ) / vertical_units ) );
        vertex_layers[ layer ].push_back( i / 3 );
    }
    std::set<MeshDensityCell> sparse;
    const double bandwidth = cell_units * 0.75;
    const double merge_distance = cell_units * 0.375;
    for ( const auto &layer_pair : layers ) {
        const int layer = layer_pair.first;
        std::vector<std::array<double, 2>> layer_points;
        for ( size_t index : layer_pair.second ) layer_points.push_back( { absolute[ index ].x, absolute[ index ].z } );
        std::vector<std::array<double, 2>> seed_points;
        auto vertex_it = vertex_layers.find( layer );
        if ( vertex_it != vertex_layers.end() ) {
            for ( size_t vertex_index : vertex_it->second ) {
                seed_points.push_back( { double( model.vertices[ vertex_index * 3 ] ) + loc.geometry_pos[ 0 ], double( model.vertices[ vertex_index * 3 + 2 ] ) + loc.geometry_pos[ 2 ] } );
            }
        }
        const auto centers = mean_shift_centers_2d( layer_points, bandwidth, merge_distance, seed_points.empty() ? nullptr : &seed_points );
        for ( const auto &center : centers ) {
            const int lx = int( floor( center[ 0 ] / cell_units ) );
            const int ly = int( floor( -center[ 1 ] / cell_units ) );
            sparse.insert( { lx, ly, layer } );
        }
    }
    return sparse;
}

bool mesh_direct_kind( const std::string &kind ) {
    return kind == "wall" || kind == "roof" || kind == "rock" || kind == "decor" || kind == "furniture" || kind == "pillar" || kind == "ground_decor" || kind == "generic" || kind == "tree";
}

} // namespace

void replace_with_mesh_voxels( const Scene &scene, const SceneLoc &loc, const std::string &kind, EntryMap &heuristic, MeshOffsetCache &offset_cache ) {
    if ( loc.geometry < 0 || loc.geometry >= int( scene.geometry_models.size() ) || heuristic.empty() || !mesh_direct_kind( kind ) ) return;
    // A walkable deck's shape comes from its plane's half-block heightfield
    // (walk_deck_entries), not the cache mesh — mesh sampling a sloped deck
    // stacks slabs at two rows.
    if ( kind == "ground_decor" && walk_deck_slab( scene, loc ) != AIR ) return;
    if ( kind == "wall" && wall_block( loc.name, loc.color, loc.tex, loc.tex_color ) == FENCE_GATE ) return;
    // Stone-button locs are deliberately one floor button. Their source mesh's
    // upright renderer bounds would otherwise expand into a tall stack of
    // floating or duplicate buttons.
    if ( stone_button_loc( loc ) ) return;
    const std::shared_ptr<const std::vector<MeshPoint>> points_owner = sample_mesh_model_cached( scene.geometry_models[ loc.geometry ], voxel_scale(), vertical_scale() );
    const std::vector<MeshPoint> &points = *points_owner;
    if ( points.empty() ) return;

    std::unordered_map<uint32_t, int> style_counts;
    std::unordered_map<uint32_t, BlockState> styles_by_key;
    std::unordered_map<PosKey, Entry, PosHash> exact;
    for ( const auto &pair : heuristic ) {
        const uint32_t style_key = uint32_t( pair.second.state.id ) | uint32_t( pair.second.state.rotation ) << 16;
        style_counts[ style_key ]++;
        styles_by_key[ style_key ] = pair.second.state;
        exact[ pair.first ] = pair.second;
    }
    BlockState donor_state = make_state( MAGENTA_WOOL );
    int best = -1;
    for ( const auto &pair : style_counts ) {
        if ( pair.second > best ) {
            best = pair.second;
            donor_state = styles_by_key[ pair.first ];
        }
    }
    const BlockID donor = donor_state.id;
    const Block *donor_def = block_definition_get_definition( donor );
    // Solid level-0 ground decor (paved ramps, path skins) hugs the terrain
    // in RS, sitting 0-1 block above the surface. Stacked on top of the
    // terrain row it forms a lip next to the bare slope (2-high steps on RS
    // ramps), so it replaces the terrain's own top cell instead, measured
    // against the same subtile heights the terrain columns use.
    const bool surface_skin = kind == "ground_decor" && loc.level == 0 && donor_def->collides_with_player && !donor_def->non_full_size &&
                              donor_def->custom_shape == BLOCK_CUSTOM_SHAPE_NONE;

    const int base = base_y();
    const double vscale = vertical_scale();
    const int scale = voxel_scale();
    const auto bbox = bbox_scene_tiles( loc, scale );
    const int sx0 = bbox[ 0 ], sy0 = bbox[ 1 ], sx1 = bbox[ 2 ], sy1 = bbox[ 3 ];
    const int cx = round_half_even( ( sx0 + sx1 + 1 ) / 2.0 );
    const int cy = round_half_even( ( sy0 + sy1 + 1 ) / 2.0 );
    const std::string tree_name = lower( loc.name );
    auto tree_species = kind == "tree" ? tree_blocks( loc.name ) : std::pair<BlockID, BlockID>{ AIR, AIR };
    tree_species.first = darken_block_for_atmosphere( tree_species.first, scene.atmosphere_ambient_at( loc.tile_x, loc.tile_y ) );
    const bool leafless_dead = kind == "tree" && tree_species.second == AIR && ( contains( tree_name, "dead" ) || contains( tree_name, "burnt" ) );
    int tree_max_y = INT32_MAX;
    int tree_contact_y = 0;
    int trunk = 0;
    if ( leafless_dead ) {
        int height = std::max( 1, std::min( 8 * scale, int( ceil( std::max( 1.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0 * vscale ) ) ) ) );
        const int short_tree_height = 3 * scale;
        if ( height > short_tree_height ) height = short_tree_height + int( ceil( ( height - short_tree_height ) * 0.5 ) );
        const ScenePlane &plane = scene.planes[ std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 ) ];
        const int u = std::clamp( cx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( cy, 0, SCENE_SIZE * scale - 1 );
        const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
        tree_contact_y = base + terrain_row( units );
        tree_max_y = tree_contact_y + height;
        const auto dims = loc_tile_dims( loc );
        const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
        const double trunk_ratio = spread_tiles >= 1.5 ? 0.55 : 0.62;
        trunk = std::max( 2, std::min( height - 1, int( ceil( height * trunk_ratio ) ) ) );
    }
    std::unordered_map<PosKey, std::unordered_map<int, int>, PosHash> styles;
    int fast_tx = 0, fast_ty = 0, fast_tz = 0;
    const MeshCellOffsets *fast = mesh_cell_offsets( loc.geometry, points, loc, scale, vscale, offset_cache, fast_tx, fast_ty, fast_tz );
    const size_t row_count = fast != nullptr ? fast->cells.size() : points.size();
    const ScenePlane &plane = scene.planes[ std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 ) ];

    auto quantize_row = [&]( size_t row_index, int &lx, int &ly, int &yy, int &style, int &layer ) {
        if ( fast != nullptr ) {
            const MeshCellPoint &row = fast->cells[ row_index ];
            lx = row.x + fast_tx;
            ly = row.y + fast_ty;
            layer = row.z + fast_tz;
            yy = layer + base + 1;
            style = row.style;
        } else {
            const MeshPoint &point = points[ row_index ];
            const double ax = point.x + loc.geometry_pos[ 0 ];
            const double ay = point.y + loc.geometry_pos[ 1 ];
            const double az = point.z + loc.geometry_pos[ 2 ];
            lx = int( floor( ax / 128.0 * scale ) );
            ly = int( floor( -az / 128.0 * scale ) );
            const double wy = base + ay / 128.0 * vscale + 1.0;
            yy = int( floor( wy - 1e-4 ) );
            layer = yy - base - 1;
            style = point.style;
        }
    };
    auto contact_for = [&]( int lx, int ly, bool exact_contact ) {
        if ( exact_contact ) {
            const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
            const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
            const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
            return base + terrain_row( units );
        }
        const int tx = std::clamp( lx / scale, 0, SCENE_SIZE - 1 );
        const int ty = std::clamp( ly / scale, 0, SCENE_SIZE - 1 );
        const double units = ( -corner_height( plane, tx, ty ) / 128.0 ) * vscale;
        return base + terrain_row( units );
    };
    auto ceiling_for = [&]( int lx, int ly ) {
        if ( loc.level + 1 >= SCENE_PLANES ) return INT32_MIN;
        const ScenePlane &upper = scene.planes[ loc.level + 1 ];
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        if ( terrain_surface( scene, u, v, loc.level + 1, scale ) == AIR ) return INT32_MIN;
        const double units = ( -subtile_height( upper, u, v, scale ) / 128.0 ) * vscale;
        return base + terrain_row( units );
    };
    auto mesh_cell_visible = [&]( int lx, int ly, int yy, bool exact_contact ) {
        const int contact = contact_for( lx, ly, exact_contact );
        // Flat sheets on upper levels are floor/ceiling surfaces themselves;
        // their meshes intentionally sit just below the plane contact row.
        const bool upper_flat_sheet = loc.level > 0 && ( loc.shape == 10 || loc.shape == 11 ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] <= 8;
        // Level-0 cells at the surface row are buried under terrain; on upper
        // levels the same row is the floor surface the loc stands on.
        if ( !upper_flat_sheet && yy < contact + ( loc.level > 0 ? 0 : 1 ) ) return false;
        const int ceiling = ceiling_for( lx, ly );
        return ceiling == INT32_MIN || yy < ceiling || kind == "stairs" || kind == "roof";
    };
    // A wall's mesh ends exactly on the tile edge, so floor() quantization
    // spills its end vertices into the next subtile — narrowing every doorway
    // by one voxel on its +x / north side. Along an axis the loc spans at
    // least a subtile, keep only cells that overlap its bounds with positive
    // length; thin axes (wall thickness) keep the any-overlap behaviour.
    const double cell_units = 128.0 / scale;
    const bool clip_x = kind == "wall" && loc.max_bounds[ 0 ] - loc.min_bounds[ 0 ] >= cell_units;
    const bool clip_y = kind == "wall" && loc.max_bounds[ 2 ] - loc.min_bounds[ 2 ] >= cell_units;
    auto outside_wall_span = [&]( int lx, int ly ) {
        if ( clip_x && ( lx * cell_units >= loc.max_bounds[ 0 ] || ( lx + 1 ) * cell_units <= loc.min_bounds[ 0 ] ) ) return true;
        return clip_y && ( ly * cell_units >= -loc.min_bounds[ 2 ] || ( ly + 1 ) * cell_units <= -loc.max_bounds[ 2 ] );
    };
    auto insert_style = [&]( int lx, int ly, int yy, int style ) {
        if ( outside_wall_span( lx, ly ) ) return;
        const int x = int( round( world_x_from_rs_subtile( scene.origin_x, lx ) ) );
        const int z = int( round( world_z_from_rs_subtile( scene.origin_y, ly ) ) );
        styles[ PosKey{ x, yy, z } ][ style ]++;
    };

    if ( leafless_dead ) {
        std::set<MeshDensityCell> dense_keys;
        for ( size_t row_index = 0; row_index < row_count; row_index++ ) {
            int lx, ly, yy, style, layer;
            quantize_row( row_index, lx, ly, yy, style, layer );
            dense_keys.insert( { lx, ly, layer } );
        }
        const std::set<MeshDensityCell> sparse_cells = mesh_tree_density_cells( points, scene.geometry_models[ loc.geometry ], loc, scale, vscale );
        auto density_cell_visible = [&]( const MeshDensityCell &cell ) {
            const int yy = cell[ 2 ] + base + 1;
            return yy <= tree_max_y && mesh_cell_visible( cell[ 0 ], cell[ 1 ], yy, true );
        };
        std::set<MeshDensityCell> visible_sparse;
        std::set<MeshDensityCell> visible_dense;
        for ( const MeshDensityCell &cell : sparse_cells )
            if ( density_cell_visible( cell ) ) visible_sparse.insert( cell );
        for ( const MeshDensityCell &cell : dense_keys )
            if ( density_cell_visible( cell ) ) visible_dense.insert( cell );
        visible_sparse = ground_mesh_cells( visible_sparse, [&]( int lx, int ly ) {
            const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
            const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
            const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
            return terrain_row( units );
        } );
        std::set<MeshDensityCell> connected_sparse = connect_sparse_mesh_cells( visible_sparse, visible_dense, density_cell_visible );
        const int trunk_top_layer = tree_contact_y + trunk - base - 1;
        connected_sparse = support_mesh_trunk_cells( connected_sparse, trunk_top_layer, visible_dense, density_cell_visible );
        for ( const MeshDensityCell &cell : connected_sparse ) insert_style( cell[ 0 ], cell[ 1 ], cell[ 2 ] + base + 1, 0 );
    } else {
        for ( size_t row_index = 0; row_index < row_count; row_index++ ) {
            int lx, ly, yy, style, layer;
            quantize_row( row_index, lx, ly, yy, style, layer );
            if ( surface_skin ) {
                const int contact = contact_for( lx, ly, true );
                if ( yy < contact ) continue;
                yy = std::max( contact, yy - 1 );
                const int ceiling = ceiling_for( lx, ly );
                if ( ceiling != INT32_MIN && yy >= ceiling ) continue;
            } else if ( yy > tree_max_y || !mesh_cell_visible( lx, ly, yy, false ) ) continue;
            insert_style( lx, ly, yy, style );
        }
    }
    if ( styles.empty() ) return;

    EntryMap mesh_entries;
    for ( const auto &cell : styles ) {
        int style = 0, count = -1;
        for ( const auto &sc : cell.second ) {
            if ( sc.second > count ) {
                count = sc.second;
                style = sc.first;
            }
        }
        Entry entry{ cell.first.x, cell.first.y, cell.first.z, donor_state };
        auto exact_it = exact.find( cell.first );
        if ( block_definition_get_definition( donor )->custom_shape != BLOCK_CUSTOM_SHAPE_NONE ) {
            // Scatter templates repeat across the 2x2 voxel cells an RS tile
            // becomes at the default bridge scale. A deterministic per-cell
            // yaw moves their small boxes into different quadrants instead of
            // stamping the same miniature arrangement four times.
            const uint32_t hash = uint32_t( cell.first.x ) * 0x9e3779b1u ^ uint32_t( cell.first.z ) * 0x85ebca6bu;
            entry.state.rotation = static_cast<unsigned char>( ( donor_state.rotation + ( hash & 3 ) ) & 3 );
        } else if ( kind == "tree" && tree_species.second != AIR ) {
            // The heuristic tree writes a full-height trunk before its small
            // canopy, so using it as an exact-state override hides most mesh
            // foliage behind wood. Mesh material evidence is better. Leaf
            // planes are sparse compared with the solid trunk, though: count
            // foliage faces double and black canopy-shade faces as weak
            // foliage, then let foliage win mixed boundary cells.
            int leaf_score = 0;
            int wood_score = 0;
            for ( const auto &sc : cell.second ) {
                const int leaf_weight = tree_mesh_leaf_weight( sc.first );
                if ( leaf_weight > 0 ) leaf_score += sc.second * leaf_weight;
                else wood_score += sc.second;
            }
            const unsigned char rotation = exact_it != exact.end() ? exact_it->second.state.rotation : donor_state.rotation;
            const bool waterlogged = exact_it != exact.end() ? exact_it->second.state.waterlogged != 0 : donor_state.waterlogged != 0;
            const BlockID block = leaf_score >= wood_score ? tree_species.second : tree_species.first;
            entry.state = make_state( block, rotation, waterlogged );
        } else if ( exact_it != exact.end() ) {
            entry.state = exact_it->second.state;
        } else if ( kind == "tree" ) {
            const int hsl = style & 0xffff;
            BlockID block = donor;
            if ( hsl > 0 ) block = tree_species.first;
            entry.state = make_state( block, donor_state.rotation, donor_state.waterlogged != 0 );
        }
        entry.priority = entry_priority( entry.state.id );
        mesh_entries[ cell.first ] = entry;
    }
    if ( !mesh_entries.empty() ) heuristic = std::move( mesh_entries );
}

int pack_mesh_style( int color, int texture, int alpha ) {
    return ( color & 0xffff ) | ( texture >= 0 ? 0x10000 | ( ( texture + 1 ) & 0x1fff ) << 18 : 0 ) | ( alpha != 0 ? 0x20000 : 0 );
}

int tree_mesh_leaf_weight( int style ) {
    const int hsl = style & 0xffff;
    const int texture = ( style & 0x10000 ) != 0 ? ( ( style >> 18 ) & 0x1fff ) - 1 : -1;
    // Cache canopy textures: 8 for normal/oak, 29 for tropical, and 30
    // for the Tirannwn tree mesh. White-tinted faces lack a green hue.
    if ( texture == 8 || texture == 29 || texture == 30 ) return 2;
    if ( hsl == 0 ) return 1;
    const auto rgb = hsl16_to_rgb( hsl );
    return rgb[ 1 ] > rgb[ 0 ] * 1.20 && rgb[ 1 ] > rgb[ 2 ] * 1.10 ? 2 : 0;
}

} // namespace bridge2009
