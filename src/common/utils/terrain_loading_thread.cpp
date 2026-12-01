#include <math.h>
#include <unistd.h>

#include <iterator>
#include <limits>

#include "common/utils/terrain_loading_thread.hpp"
#include "common/utils/profile.hpp"
#include "common/chunk.hpp"
#include "common/constants_world.hpp"

#if TERRAIN_GEN_PROFILING
#include <chrono>
#include <atomic>
std::atomic<long long> terrain_persist_us{ 0 };
static inline long long now_us_terrain( ) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
}
#endif

// The position congruent to chunk_mod nearest center — same formula as
// ChunkLoader::reload_if_out_of_bounds. A work item's enqueued position goes
// stale as the camera moves; loading it anyway means the dequeue-time bounds
// check just re-enqueues the slot and the whole load_terrain was wasted
// (during a sustained sprint the queue latency exceeds the in-window
// lifetime and NOTHING lands — the treadmill empties only once the camera
// stops). Retarget to the currently-correct position so every processed
// item still lands a useful chunk.
static glm::ivec3 terrain_slot_pos( const glm::ivec3 &chunk_mod, const glm::ivec3 &center ) {
    const int rx = CHUNK_RADIUS_XZ * 2 + 1, ry = CHUNK_RADIUS_Y * 2 + 1, rz = CHUNK_RADIUS_XZ * 2 + 1;
    return glm::ivec3(
        static_cast<int>( floorf( static_cast<float>( center.x - chunk_mod.x + CHUNK_RADIUS_XZ ) / static_cast<float>( rx ) ) ) * rx + chunk_mod.x,
        static_cast<int>( floorf( static_cast<float>( center.y - chunk_mod.y + CHUNK_RADIUS_Y ) / static_cast<float>( ry ) ) ) * ry + chunk_mod.y,
        static_cast<int>( floorf( static_cast<float>( center.z - chunk_mod.z + CHUNK_RADIUS_XZ ) / static_cast<float>( rz ) ) ) * rz + chunk_mod.z );
}

// Index of the queued item whose retargeted position is nearest the loader
// focus. After a bulk reload (login, dimension hop, long teleport) the whole
// window queues at once in slot order — FIFO pops would generate the
// camera's surroundings last and leave the player standing in an unloaded
// hole while edge chunks generate first. The retarget in process_value keeps
// even a postponed item landing a useful position, so deferring the window
// edge while the camera moves is harmless.
size_t TerrainLoadingThread::nearest_work_index( const std::deque<TerrainWorkItem> &queue ) const {
    if ( !this->focus_valid.load( std::memory_order_relaxed ) ) {
        return 0;
    }
    const glm::ivec3 focus( this->focus_x.load( std::memory_order_relaxed ),
                            this->focus_y.load( std::memory_order_relaxed ),
                            this->focus_z.load( std::memory_order_relaxed ) );
    size_t best = 0;
    long long best_d2 = std::numeric_limits<long long>::max( );
    for ( size_t i = 0; i < queue.size( ); i++ ) {
        Chunk *chunk = queue[ i ].chunk;
        if ( chunk == nullptr ) {
            continue;
        }
        const glm::ivec3 d = terrain_slot_pos( chunk->chunk_mod, focus ) - focus;
        const long long d2 = static_cast<long long>( d.x ) * d.x + //
                             static_cast<long long>( d.y ) * d.y + //
                             static_cast<long long>( d.z ) * d.z;
        if ( d2 < best_d2 ) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

void TerrainLoadingThread::set_focus( const glm::ivec3 &chunk_pos, int render_radius ) {
    this->focus_x.store( chunk_pos.x, std::memory_order_relaxed );
    this->focus_y.store( chunk_pos.y, std::memory_order_relaxed );
    this->focus_z.store( chunk_pos.z, std::memory_order_relaxed );
    this->focus_radius.store( render_radius, std::memory_order_relaxed );
    this->focus_valid.store( 1, std::memory_order_relaxed );
}

void TerrainLoadingThread::process_value( TerrainWorkItem &item ) {
    PROFILE_SCOPE( "terrain_job" );
    Chunk &chunk = *item.chunk;
    glm::ivec3 target = item.new_chunk_pos;
#if TERRAIN_GEN_PROFILING
    long long t_persist_start = now_us_terrain( );
#endif
    // Persist the slot's CURRENT position before anything else — items whose
    // retarget lands out of window (including slots parked for the ride:
    // chunk_loader.cpp enqueues dirty parked chunks through here so their
    // edits are written off the render thread) have their data released at
    // dequeue, making this their last chance to save. persist_chunk no-ops
    // on clean chunks.
    chunk.persist( *this->map_storage );
#if TERRAIN_GEN_PROFILING
    long long t_persist = now_us_terrain( ) - t_persist_start;
    terrain_persist_us.fetch_add( t_persist, std::memory_order_relaxed );
#endif
    if ( this->focus_valid.load( std::memory_order_relaxed ) ) {
        const glm::ivec3 focus( this->focus_x.load( std::memory_order_relaxed ),
                                this->focus_y.load( std::memory_order_relaxed ),
                                this->focus_z.load( std::memory_order_relaxed ) );
        target = terrain_slot_pos( chunk.chunk_mod, focus );
        const int radius = this->focus_radius.load( std::memory_order_relaxed );
        const glm::ivec3 d = target - focus;
        if ( d.x > radius || d.x < -radius || d.z > radius || d.z < -radius ) {
            // Retarget landed outside the render window — dead work. Skip
            // the load and let the dequeue-time bounds check park the slot
            // (which now also releases its data); chunk_pos and its data
            // stay a consistent pair in the meantime.
            return;
        }
    }
    chunk.chunk_pos = target;
    chunk.load_terrain( *this->map_storage );
    // pr_debug( "Paul Loading terrain x:%d y%d: z:%d work:%d results:%d", chunk->chunk_x, chunk->chunk_y, chunk->chunk_z, work_queue.size(), result_queue.size() );
}

// ---- Async remesh jobs (shared by both threading branches) ----------------
// Buffer ownership never crosses threads in either direction: the render
// thread allocates AND frees the snapshots and result arrays — workers only
// read `cells`/`extras` and write `result` fields of the moved job.

void TerrainLoadingThread::mesh_enqueue( MeshJob &&job ) {
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        this->mesh_work_queue.push_back( std::move( job ) );
    }
    this->work_cv.notify_one( );
}

bool TerrainLoadingThread::mesh_pop_work( MeshJob *out ) {
    std::lock_guard<std::mutex> lock( this->work_mutex );
    if ( this->mesh_work_queue.empty( ) ) {
        return false;
    }
    *out = std::move( this->mesh_work_queue.front( ) );
    this->mesh_work_queue.pop_front( );
    return true;
}

bool TerrainLoadingThread::work_pop( TerrainWorkItem *out ) {
    std::lock_guard<std::mutex> lock( this->work_mutex );
    if ( this->work_queue.empty( ) ) {
        return false;
    }
    const size_t pick = this->nearest_work_index( this->work_queue );
    *out = this->work_queue[ pick ];
    this->work_queue.erase( std::next( this->work_queue.begin( ), pick ) );
    return true;
}

bool TerrainLoadingThread::mesh_pop_result( MeshJob *out ) {
    std::lock_guard<std::mutex> lock( this->result_mutex );
    if ( this->mesh_result_queue.empty( ) ) {
        return false;
    }
    *out = std::move( this->mesh_result_queue.front( ) );
    this->mesh_result_queue.pop_front( );
    return true;
}

void TerrainLoadingThread::mesh_queue_sizes( int *work, int *results ) const {
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        *work = static_cast<int>( this->mesh_work_queue.size( ) );
    }
    {
        std::lock_guard<std::mutex> lock( this->result_mutex );
        *results = static_cast<int>( this->mesh_result_queue.size( ) );
    }
}

#if defined( REPGAME_WASM ) && !defined( __EMSCRIPTEN_PTHREADS__ )
void TerrainLoadingThread::enqueue( Chunk *chunk, const glm::ivec3 &new_chunk_pos, int persist ) {
    if ( chunk ) {
        this->result_queue.push_back( TerrainWorkItem{ chunk, new_chunk_pos, persist } );
    }
}

Chunk *TerrainLoadingThread::dequeue( ) {
    if ( this->result_queue.empty( ) ) {
        return NULL;
    }
    const size_t pick = this->nearest_work_index( this->result_queue );
    TerrainWorkItem item = this->result_queue[ pick ];
    this->result_queue.erase( std::next( this->result_queue.begin( ), pick ) );
    this->process_value( item );
    return item.chunk;
}

int TerrainLoadingThread::start( MapStorage &map_storage ) {
    this->map_storage = &map_storage;
    return 0;
}

void TerrainLoadingThread::queue_sizes( int *work, int *results ) const {
    *work = 0;
    *results = this->result_queue.size( );
}

void TerrainLoadingThread::stop( ) {
}

bool TerrainLoadingThread::has_workers( ) const {
    return false;
}

#else // not REPGAME_WASM

#include <pthread.h>

pthread_t background_threads[ NUM_RENDER_THREADS ];
int num_background_threads = 0;

void *TerrainLoadingThread::process_background_tasks( void *arg ) {
    TerrainLoadingThread &self = *( TerrainLoadingThread * )arg;
    while ( true ) {
#ifdef REPGAME_WASM
        // Backpressure for wasm32's 2GB heap cap: each undrained result holds
        // its blocks + populated_blocks until program_terrain frees them on
        // the render thread, so an unbounded load-in backlog can OOM the
        // whole process.
        int work_pending, results_pending;
        self.queue_sizes( &work_pending, &results_pending );
        if ( results_pending >= WASM_TERRAIN_RESULT_BACKLOG ) {
            usleep( 20000 );
            continue;
        }
#endif
        TerrainWorkItem item;
        MeshJob mesh_job;
        bool have_mesh_job = false;
        {
            std::unique_lock<std::mutex> lock( self.work_mutex );
            self.work_cv.wait( lock, [ &self ] { return self.stopping || !self.work_queue.empty( ) || !self.mesh_work_queue.empty( ); } );
            if ( self.stopping ) {
                break;
            }
            if ( !self.mesh_work_queue.empty( ) ) {
                // Remesh jobs are small and latency-critical — they run ahead
                // of any queued terrain work.
                mesh_job = std::move( self.mesh_work_queue.front( ) );
                self.mesh_work_queue.pop_front( );
                have_mesh_job = true;
            } else {
                const size_t pick = self.nearest_work_index( self.work_queue );
                item = self.work_queue[ pick ];
                self.work_queue.erase( std::next( self.work_queue.begin( ), pick ) );
            }
        }
        if ( have_mesh_job ) {
            mesh_job_run( mesh_job );
            std::lock_guard<std::mutex> lock( self.result_mutex );
            self.mesh_result_queue.push_back( std::move( mesh_job ) );
            continue;
        }
        self.process_value( item );
        if ( item.chunk ) {
            std::lock_guard<std::mutex> lock( self.result_mutex );
            self.result_queue.push_back( item );
        }
    }
    return 0;
}

int TerrainLoadingThread::start( MapStorage &map_storage ) {
    this->map_storage = &map_storage;
    // Try to spawn up to NUM_RENDER_THREADS workers, but gracefully degrade if
    // the pthread pool is smaller (e.g. low-core WASM browser). Blocking here
    // would deadlock, so on failure we stop trying and use what we got.
    for ( int i = 0; i < NUM_RENDER_THREADS; i++ ) {
        if ( pthread_create( &background_threads[ i ], NULL, &TerrainLoadingThread::process_background_tasks, this ) ) {
            pr_debug( "Error creating background thread %d (using %d)", i, num_background_threads );
            break;
        }
        num_background_threads++;
    }
    if ( num_background_threads == 0 ) {
        return -1;
    }
    return 0;
}

void TerrainLoadingThread::enqueue( Chunk *chunk, const glm::ivec3 &new_chunk_pos, int persist ) {
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        this->work_queue.push_back( TerrainWorkItem{ chunk, new_chunk_pos, persist } );
    }
    this->work_cv.notify_one( );
}

void TerrainLoadingThread::stop( ) {
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        this->stopping = true;
    }
    this->work_cv.notify_all( );
    for ( int i = 0; i < num_background_threads; i++ ) {
        pthread_join( background_threads[ i ], NULL );
    }
    num_background_threads = 0;
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        this->work_queue.clear( );
        this->stopping = false;
        while ( !this->mesh_work_queue.empty( ) ) {
            MeshJob job = std::move( this->mesh_work_queue.front( ) );
            this->mesh_work_queue.pop_front( );
            mesh_job_free_buffers( job );
        }
    }
    {
        std::lock_guard<std::mutex> lock( this->result_mutex );
        this->result_queue.clear( );
        while ( !this->mesh_result_queue.empty( ) ) {
            MeshJob job = std::move( this->mesh_result_queue.front( ) );
            this->mesh_result_queue.pop_front( );
            mesh_job_free_buffers( job );
        }
    }
}

Chunk *TerrainLoadingThread::dequeue( ) {
    std::lock_guard<std::mutex> lock( this->result_mutex );
    if ( this->result_queue.empty( ) ) {
        return NULL;
    }
    Chunk *chunk = this->result_queue.front( ).chunk;
    this->result_queue.pop_front( );
    return chunk;
}

bool TerrainLoadingThread::has_workers( ) const {
    return num_background_threads > 0;
}

void TerrainLoadingThread::queue_sizes( int *work, int *results ) const {
    {
        std::lock_guard<std::mutex> lock( this->work_mutex );
        *work = this->work_queue.size( );
    }
    {
        std::lock_guard<std::mutex> lock( this->result_mutex );
        *results = this->result_queue.size( );
    }
}

#endif // else REPGAME_WASM
