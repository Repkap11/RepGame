#pragma once

// World mode, chunk geometry, terrain generation, and meshing constants.

#include <stdlib.h>

// REPGAME_MOB_WORLD="<count>[,...]" runs the mob stress world: the block
// world's no-terrain/no-disk/no-network mode with a walled mob arena in
// place of the block grid (spec parsing: common/mob_stress.hpp).
static inline bool repgame_mob_world( ) {
    static const bool enabled = getenv( "REPGAME_MOB_WORLD" ) != nullptr &&
                                atoi( getenv( "REPGAME_MOB_WORLD" ) ) > 0;
    return enabled;
}

// REPGAME_BLOCK_WORLD=1 runs the "block world" debug mode: a flat sandstone
// floor with every defined block laid out on a grid instead of generated
// terrain. No map gen, structures, mobs, disk I/O or server connection.
// The mob world implies it (same plumbing, different layout).
static inline bool repgame_block_world( ) {
    static const bool enabled = repgame_mob_world( ) || ( getenv( "REPGAME_BLOCK_WORLD" ) != nullptr &&
                                                           atoi( getenv( "REPGAME_BLOCK_WORLD" ) ) != 0 );
    return enabled;
}

// Per-world "flat" mode: a save dir containing a `world_type` file whose
// first token is `flat` generates a plain sandstone floor at y=0 with air
// above instead of terrain. Set by MapStorage::detect_flat_world before any
// chunk generation starts; tools/model_to_world.py writes pre-voxelized
// chunk files into such worlds.
inline bool g_repgame_flat_world = false;
static inline bool repgame_flat_world( ) {
    return g_repgame_flat_world;
}

// CHUNK_SIZE_*/CHUNK_RADIUS_*/CHUNK_SIZE_INTERNAL_* live in
// chunk_dimensions.hpp, which shaders also #include (see SHADER_PP).
#include "common/chunk_dimensions.hpp"

#ifdef REPGAME_WASM
// Cap the worker->render result queue: each undrained chunk holds MBs of
// populated_blocks/blocks data, so an unbounded backlog blows the 2GB heap
// during initial load-in.
#define WASM_TERRAIN_RESULT_BACKLOG 16
#endif

static_assert( CHUNK_RADIUS_XZ > 0, "CHUNK_RADIUS_XZ too small" );
static_assert( CHUNK_RADIUS_Y > 0, "CHUNK_RADIUS_Y too small" );

// Frames to defer freeing a parked chunk's terrain data. Parking flips
// load_state so every light/draw path skips the slot, but a light worker
// already inside a job that passed its load_state gate can still be
// touching the chunk's pooled buffers — freeing them mid-job recycles the
// memory under the worker (UAF). Light jobs are time-budgeted (~ms), so a
// frames defer is margin rather than a queue.
#define PARK_RELEASE_DEFER_FRAMES 30


#define CHUNK_SIZE_I glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z )
#define CHUNK_SIZE_F glm::vec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z )


#ifdef REPGAME_BUILD_WITH_CUDA
#define LOAD_CHUNKS_SUPPORTS_CUDA 1
#else
#define LOAD_CHUNKS_SUPPORTS_CUDA 0
#endif

#ifdef REPGAME_BUILD_WITH_HIP
#define LOAD_CHUNKS_SUPPORTS_HIP 1
#else
#define LOAD_CHUNKS_SUPPORTS_HIP 0
#endif

// WebGPU mapgen exists only on WASM (emdawnwebgpu port, --use-port in
// wasm.mk). The host shim is src/wasm/webgpu_mapgen.cpp.
#ifdef REPGAME_WASM
#define LOAD_CHUNKS_SUPPORTS_WEBGPU 1
#else
#define LOAD_CHUNKS_SUPPORTS_WEBGPU 0
#endif

#define REMEMBER_BLOCKS 1
#define CULL_NON_VISIBLE 1
#define FOREST_DEBUG 0
#define DEBUG_CYCLE_AUTO_ROTATING_BLOCKS 0
#define TERRAIN_GEN_PROFILING 0
#define MESH_VERIFY 0 // When 1, runs both CPU and GPU meshing and compares results
#define MAPGEN_VERIFY 0 // When 1, runs CPU mapgen alongside WebGPU and diffs chunk cells

// MAP_SEED and the world-layout constants moved to map_gen_consts.hpp so the
// WGSL generation pass can see them without pulling in C++ declarations —
// included here to keep this header's old contract.
#include "common/map_gen_consts.hpp"

#define DISABLE_GROUPING_BLOCKS 0

#if defined( REPGAME_WINDOWS )
#define NUM_RENDER_THREADS 1
#else
#define NUM_RENDER_THREADS 8
#endif
