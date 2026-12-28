#include "common/bridge/scene_client.hpp"

#include "common/utils/env_config.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <deque>
#include <list>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined( REPGAME_LINUX ) || defined( REPGAME_ANDROID )
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace bridge2009 {

namespace {

int floor_div( int value, int divisor ) {
    int q = value / divisor;
    if ( value % divisor != 0 && ( value < 0 ) != ( divisor < 0 ) ) q--;
    return q;
}

} // namespace

int voxel_scale() {
    static const int scale = env_int( "RT4_VOXEL_SCALE", 2 ) < 1 ? 1 : env_int( "RT4_VOXEL_SCALE", 2 );
    return scale;
}

float vertical_scale() {
    static const float scale = env_float( "RT4_VERTICAL_SCALE", static_cast<float>( voxel_scale() ) );
    return scale;
}

int base_y() {
    static const int y = env_int( "RT4_BASE_Y", 64 );
    return y;
}

int flat_y() {
    static const int y = env_int( "RT4_FLAT_Y", base_y() );
    return y;
}

bool scene_source_enabled() {
    const char *value = scene_source_address();
    return value != nullptr && value[ 0 ] != '\0';
}

const char *scene_source_address() {
    return env_get( "REPGAME_2009SCAPE" );
}

bool live_source_enabled() {
    const char *value = live_source_address();
    return value != nullptr && value[ 0 ] != '\0';
}

const char *live_source_address() {
    return env_get( "REPGAME_2009SCAPE_LIVE" );
}

int zone_index_for_tile_x( int tile_x ) {
    const int patch = floor_div( tile_x - ZONE_LATTICE_ANCHOR_X, SCENE_SIZE );
    return ZONE_LATTICE_ANCHOR_X / 8 + 6 + patch * 13;
}

int zone_index_for_tile_y( int tile_y ) {
    const int patch = floor_div( tile_y - ZONE_LATTICE_ANCHOR_Y, SCENE_SIZE );
    return ZONE_LATTICE_ANCHOR_Y / 8 + 6 + patch * 13;
}

double rs_tile_x_from_world_x( double x ) {
    return x / voxel_scale() + BRIDGE_REFERENCE_X + SCENE_HALF;
}

double rs_tile_y_from_world_z( double z ) {
    return BRIDGE_REFERENCE_Y + SCENE_HALF - z / voxel_scale();
}

double world_x_from_rs_subtile( int scene_origin_x, double subtile_x ) {
    return ( scene_origin_x - BRIDGE_REFERENCE_X ) * voxel_scale() + subtile_x - SCENE_HALF * voxel_scale();
}

double world_z_from_rs_subtile( int scene_origin_y, double subtile_y ) {
    return ( BRIDGE_REFERENCE_Y - scene_origin_y ) * voxel_scale() + SCENE_HALF * voxel_scale() - subtile_y;
}

#if defined( REPGAME_LINUX ) || defined( REPGAME_ANDROID )

namespace {

class SceneSocket {
  public:
    ~SceneSocket() { disconnect(); }

    bool connect( const char *address ) {
        disconnect();
        if ( address == nullptr || strncmp( address, "unix:", 5 ) != 0 ) return false;
        fd_ = socket( AF_UNIX, SOCK_STREAM, 0 );
        if ( fd_ < 0 ) return false;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const char *path = address + 5;
        if ( strlen( path ) >= sizeof( addr.sun_path ) ) {
            disconnect();
            return false;
        }
        strcpy( addr.sun_path, path );
        if ( ::connect( fd_, reinterpret_cast<sockaddr *>( &addr ), sizeof( addr ) ) != 0 ) {
            disconnect();
            return false;
        }
        return true;
    }

    void disconnect() {
        if ( fd_ >= 0 ) close( fd_ );
        fd_ = -1;
    }

    bool connected() const {
        return fd_ >= 0;
    }

    bool read_exact( void *out, size_t n ) {
        uint8_t *p = static_cast<uint8_t *>( out );
        while ( n > 0 ) {
            const ssize_t got = recv( fd_, p, n, 0 );
            if ( got <= 0 ) return false;
            p += got;
            n -= static_cast<size_t>( got );
        }
        return true;
    }

    bool write_exact( const void *data, size_t n ) {
        const uint8_t *p = static_cast<const uint8_t *>( data );
        while ( n > 0 ) {
            const ssize_t sent = send( fd_, p, n, MSG_NOSIGNAL );
            if ( sent <= 0 ) return false;
            p += sent;
            n -= static_cast<size_t>( sent );
        }
        return true;
    }

    bool request_zone( int zx, int zy, std::vector<uint8_t> &payload, uint8_t &status ) {
        uint8_t request[ 13 ] = {};
        auto put_i32 = [&]( size_t offset, int32_t value ) {
            const uint32_t u = static_cast<uint32_t>( value );
            request[ offset ] = uint8_t( u );
            request[ offset + 1 ] = uint8_t( u >> 8 );
            request[ offset + 2 ] = uint8_t( u >> 16 );
            request[ offset + 3 ] = uint8_t( u >> 24 );
        };
        put_i32( 0, 9 );
        request[ 4 ] = 1;
        put_i32( 5, zx );
        put_i32( 9, zy );
        if ( !write_exact( request, sizeof( request ) ) ) return false;
        uint8_t len_bytes[ 4 ];
        if ( !read_exact( len_bytes, 4 ) ) return false;
        const uint32_t response_len = uint32_t( len_bytes[ 0 ] ) | uint32_t( len_bytes[ 1 ] ) << 8 | uint32_t( len_bytes[ 2 ] ) << 16 | uint32_t( len_bytes[ 3 ] ) << 24;
        if ( response_len < 1 || response_len > 384u * 1024u * 1024u ) return false;
        payload.resize( response_len - 1 );
        return read_exact( &status, 1 ) && ( payload.empty() || read_exact( payload.data(), payload.size() ) );
    }

    // The live-scene socket's rev-gated poll (type 2): send the revision the
    // caller holds; the reply carries the server's rev, then the record when
    // status is 0 (1 = no scene yet, 2 = unchanged).
    bool request_live( uint64_t known_rev, uint64_t &rev, std::vector<uint8_t> &payload, uint8_t &status ) {
        uint8_t request[ 13 ] = {};
        request[ 4 ] = 2;
        for ( int i = 0; i < 8; i++ ) {
            request[ 5 + i ] = uint8_t( known_rev >> ( 8 * i ) );
        }
        request[ 0 ] = 9;
        if ( !write_exact( request, sizeof( request ) ) ) return false;
        uint8_t len_bytes[ 4 ];
        if ( !read_exact( len_bytes, 4 ) ) return false;
        const uint32_t response_len = uint32_t( len_bytes[ 0 ] ) | uint32_t( len_bytes[ 1 ] ) << 8 | uint32_t( len_bytes[ 2 ] ) << 16 | uint32_t( len_bytes[ 3 ] ) << 24;
        if ( response_len < 9 || response_len > 384u * 1024u * 1024u ) return false;
        uint8_t head[ 9 ];
        if ( !read_exact( head, sizeof( head ) ) ) return false;
        status = head[ 0 ];
        rev = 0;
        for ( int i = 0; i < 8; i++ ) {
            rev |= uint64_t( head[ 1 + i ] ) << ( 8 * i );
        }
        payload.resize( response_len - 9 );
        return payload.empty() || read_exact( payload.data(), payload.size() );
    }

  private:
    int fd_ = -1;
};

struct ZoneCache {
    std::mutex mutex;
    std::list<std::pair<int64_t, std::shared_ptr<const Scene>>> lru;
    std::unordered_map<int64_t, std::list<std::pair<int64_t, std::shared_ptr<const Scene>>>::iterator> index;
    std::unordered_map<int64_t, std::shared_ptr<std::mutex>> zone_mutexes;
};

// Leaked like prefetch_pool(): detached workers may still touch it during exit.
ZoneCache &cache() {
    static ZoneCache *c = new ZoneCache;
    return *c;
}

int64_t zone_key( int zx, int zy ) {
    return ( int64_t( uint32_t( zx ) ) << 32 ) | uint32_t( zy );
}

void remember_zone( ZoneCache &c, int64_t key, const std::shared_ptr<const Scene> &scene ) {
    c.index.erase( key );
    c.lru.emplace_front( key, scene );
    c.index[ key ] = c.lru.begin();
    constexpr size_t max_zones = 24;
    while ( c.lru.size() > max_zones ) {
        c.index.erase( c.lru.back().first );
        c.lru.pop_back();
    }
}

// ---- live scene worker -----------------------------------------------------
// The newest parsed live scene, handed to the game thread by live_scene_take.

struct LiveChannel {
    std::mutex mutex;
    std::shared_ptr<const Scene> scene;
    bool fresh = false;
};

LiveChannel &live_channel() {
    static LiveChannel c;
    return c;
}

void live_worker() {
    SceneSocket socket;
    uint64_t rev = 0;
    for ( ;; ) {
        if ( !socket.connected() ) {
            if ( !socket.connect( live_source_address() ) ) {
                std::this_thread::sleep_for( std::chrono::seconds( 1 ) );
                continue;
            }
            rev = 0;
        }
        std::vector<uint8_t> payload;
        uint8_t status = 1;
        uint64_t server_rev = rev;
        if ( !socket.request_live( rev, server_rev, payload, status ) ) {
            socket.disconnect();
            continue;
        }
        rev = server_rev;
        if ( status == 0 ) {
            auto scene = std::make_shared<Scene>();
            std::string error;
            if ( parse_scene_record( payload.data(), payload.size(), *scene, &error ) ) {
                LiveChannel &c = live_channel();
                std::lock_guard<std::mutex> lock( c.mutex );
                c.scene = scene;
                c.fresh = true;
            }
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
    }
}

// ---- prefetch pool ---------------------------------------------------------
// Background zone fetches so neither the game thread nor the terrain worker
// that first needs a zone pays the socket round-trip. Workers share load_zone's
// per-zone mutexes, so prefetch never duplicates an in-flight fetch; each
// worker keeps load_zone's thread_local socket like the terrain workers do.

struct PrefetchPool {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::pair<int, int>> queue;
    std::unordered_set<int64_t> pending;
};

// Leaked on purpose: the detached workers block on cv forever, and glibc's
// pthread_cond_destroy at exit waits for those waiters, hanging shutdown.
PrefetchPool &prefetch_pool() {
    static PrefetchPool *p = new PrefetchPool;
    return *p;
}

std::atomic<void ( * )( const std::shared_ptr<const Scene> & )> &zone_ready_hook() {
    static std::atomic<void ( * )( const std::shared_ptr<const Scene> & )> hook{ nullptr };
    return hook;
}

void prefetch_worker() {
    PrefetchPool &p = prefetch_pool();
    for ( ;; ) {
        std::pair<int, int> zone;
        {
            std::unique_lock<std::mutex> lock( p.mutex );
            p.cv.wait( lock, [&] { return !p.queue.empty(); } );
            zone = p.queue.front();
            p.queue.pop_front();
            p.pending.erase( zone_key( zone.first, zone.second ) );
        }
        const std::shared_ptr<const Scene> scene = load_zone( zone.first, zone.second );
        void ( *hook )( const std::shared_ptr<const Scene> & ) = zone_ready_hook().load();
        if ( scene != nullptr && hook != nullptr ) hook( scene );
    }
}

} // namespace

std::shared_ptr<const Scene> load_zone( int zx, int zy ) {
    if ( !scene_source_enabled() ) return nullptr;
    ZoneCache &c = cache();
    const int64_t key = zone_key( zx, zy );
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

    // Decode distinct zones concurrently on the terrain workers. The per-zone
    // mutex deduplicates the many chunk requests covering the same zone while
    // each worker keeps its own socket, so a large export does not serialize
    // the whole pool behind one connection.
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

    thread_local SceneSocket socket;
    thread_local bool connected = false;
    thread_local std::chrono::steady_clock::time_point next_retry{};
    const auto now = std::chrono::steady_clock::now();
    if ( !connected ) {
        if ( now < next_retry ) return nullptr;
        if ( !socket.connect( scene_source_address() ) ) {
            next_retry = now + std::chrono::seconds( 2 );
            return nullptr;
        }
        connected = true;
    }

    std::vector<uint8_t> payload;
    uint8_t status = 1;
    if ( !socket.request_zone( zx, zy, payload, status ) ) {
        socket.disconnect();
        connected = false;
        next_retry = std::chrono::steady_clock::now() + std::chrono::seconds( 1 );
        return nullptr;
    }
    std::shared_ptr<const Scene> immutable;
    if ( status == 0 ) {
        auto scene = std::make_shared<Scene>();
        std::string error;
        if ( parse_scene_record( payload.data(), payload.size(), *scene, &error ) ) {
            immutable = scene;
        }
    }

    std::lock_guard<std::mutex> lock( c.mutex );
    remember_zone( c, key, immutable );
    return immutable;
}

bool peek_zone( int zx, int zy, std::shared_ptr<const Scene> &out ) {
    out = nullptr;
    if ( !scene_source_enabled() ) return false;
    ZoneCache &c = cache();
    std::lock_guard<std::mutex> lock( c.mutex );
    const auto existing = c.index.find( zone_key( zx, zy ) );
    if ( existing == c.index.end() ) return false;
    auto it = existing->second;
    c.lru.splice( c.lru.begin(), c.lru, it );
    out = it->second;
    return true;
}

void prefetch_zones( const std::vector<std::pair<int, int>> &zones ) {
    if ( !scene_source_enabled() || zones.empty() ) return;
    static std::once_flag once;
    std::call_once( once, [] {
        for ( int i = 0; i < 3; i++ ) std::thread( prefetch_worker ).detach();
    } );
    PrefetchPool &p = prefetch_pool();
    {
        std::lock_guard<std::mutex> lock( p.mutex );
        for ( const std::pair<int, int> &zone : zones ) {
            if ( p.pending.insert( zone_key( zone.first, zone.second ) ).second ) {
                p.queue.push_back( zone );
            }
        }
    }
    p.cv.notify_all();
}

void set_zone_ready_hook( void ( *hook )( const std::shared_ptr<const Scene> & ) ) {
    zone_ready_hook().store( hook );
}

void live_client_start() {
    static std::once_flag once;
    std::call_once( once, [] { std::thread( live_worker ).detach(); } );
}

std::shared_ptr<const Scene> live_scene_take() {
    LiveChannel &c = live_channel();
    std::lock_guard<std::mutex> lock( c.mutex );
    if ( !c.fresh ) return nullptr;
    c.fresh = false;
    return c.scene;
}

#else

std::shared_ptr<const Scene> load_zone( int, int ) {
    return nullptr;
}

bool peek_zone( int, int, std::shared_ptr<const Scene> &out ) {
    out = nullptr;
    return false;
}

void prefetch_zones( const std::vector<std::pair<int, int>> & ) {
}

void set_zone_ready_hook( void ( * )( const std::shared_ptr<const Scene> & ) ) {
}

void live_client_start() {
}

std::shared_ptr<const Scene> live_scene_take() {
    return nullptr;
}

#endif

std::shared_ptr<const Scene> zone_for_rs_tile( int tile_x, int tile_y ) {
    return load_zone( zone_index_for_tile_x( tile_x ), zone_index_for_tile_y( tile_y ) );
}

} // namespace bridge2009
