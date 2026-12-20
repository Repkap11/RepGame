#pragma once

// ---------------------------------------------------------------------------
// precipitation.hpp — instanced rain/snow renderer + camera-centred
// occlusion/snow map.
//
// The GPU animates a grid of drop columns around the camera on u_Time; the
// CPU only feeds uniforms plus a 64x64 RGBA8 map: per column the top
// rain-blocker y (roofs, leaves), the snow fraction (high terrain or cold
// biome -> snow instead of rain) and the dry factor (desert columns kill
// rain drops, never flakes). The builder helpers are pure functions so
// rep_tests can drive them.
// ---------------------------------------------------------------------------

#include <climits>

#include <glm/glm.hpp>

#include "common/block_types.hpp"  // BlockState
#include "common/dimension.hpp"

class World;
struct RepGameState;
class Shader;
class Texture;
class Renderer;
class VertexArray;
class VertexBuffer;
class IndexBuffer;
class VertexBufferLayout;

// Grid coverage: instances fill PRECIP_GRID_RADIUS cells around the camera;
// the occlusion texture is wider (+-32) so edge cells still resolve.
#define PRECIP_GRID_RADIUS 24
#define PRECIP_MAP_SIZE 64
#define PRECIP_DROPS_PER_COLUMN 12
// The drawn drop fraction is precipitation^PRECIP_DENSITY_EXP, so the
// 0..1 strength stays linear for audio while density spans light rain
// to a downpour (rain 0.6 -> ~28% of 12 ≈ 3.3 drops/column,
// thunderstorm 1.0 -> all 12).
#define PRECIP_DENSITY_EXP 2.5f
// Fall window around the camera eye (blocks).
#define PRECIP_Y_BELOW 16
#define PRECIP_Y_ABOVE 32
#define PRECIP_WIN_HEIGHT ( PRECIP_Y_BELOW + PRECIP_Y_ABOVE )
// Columns rebuilt per frame (full pass in PRECIP_MAP_SIZE^2/256 frames).
#define PRECIP_COLS_PER_FRAME 256

// Rain blocker test: colliding blocks and fluids stop rain; plants,
// flowers, torches and other non-colliding decor let it through
// (Block::collides_with_player is the flag that matches "motion-blocking").
bool precip_is_blocker( const BlockState &bs );

// precip_column_top's "no blocker" result. Not -1: every y in the nether,
// Repheim's low band and overworld caves is negative.
#define PRECIP_COLUMN_OPEN INT_MIN

// Top blocker y in column (x, z), scanning [y_bottom, y_top);
// PRECIP_COLUMN_OPEN when nothing blocks or the chunk isn't loaded.
int precip_column_top( World &world, int x, int z, int y_bottom, int y_top );

// Snow fraction 0..1 for a column surface at display-frame y:
// overworld -> smoothstep over the mountain snow band (the legacy
// generator caps peaks white from ~y 40-60 up); repheim -> SNOW_LINE
// band or a cold biome (mg_biome < 0.22 = SNOWY_GRASS plains), soft-edged;
// other dimensions -> 0 (has_weather is already 0 there).
#define PRECIP_SNOW_O_LO 45
#define PRECIP_SNOW_O_HI 65
#define PRECIP_SNOW_BAND 8
float precip_snow_factor( DimensionId dim, int x, int z, int display_y );

// Rain-free dryness 0..1 for a column: repheim deserts (mg_desert) ramp it
// with a soft edge; every other dimension is 0. A drop killed by dry
// stays a snowflake there — deserts still get snow when the column is
// cold enough.
float precip_dry_factor( DimensionId dim, int x, int z );

// Sky scan depth above a cell for precip_open_to_sky — roofs/overhangs
// deeper than this still count as open.
#define PRECIP_SKY_SCAN 64
// True when nothing precip-blocking sits in the PRECIP_SKY_SCAN cells
// above pos (unloaded cells and scan end both count as open).
bool precip_open_to_sky( World &world, const glm::ivec3 &pos );
// True when rain actually lands on pos: precipitating weather at pos's
// dimension, not a snow column, not a dry desert column, open to sky.
bool precip_rain_falls_at( RepGameState &state, const glm::ivec3 &pos );

// Re-centre an occlusion map: texel (x,z) of `out` takes old texel (x+dx, z+dz)
// with its blocker offset re-encoded from old_base_y to new_base_y (clamped 1..255;
// 0 = open stays 0); texels with no old source become open (0,0,0,0).
// g (snow) and b (dry) copy through unchanged.
void precip_remap_map( const unsigned char *old_map, unsigned char *out_map, int dx, int dz, int old_base_y, int new_base_y );

class Precipitation {
    VertexArray *va = nullptr;
    VertexBuffer *vb = nullptr;
    IndexBuffer *ib = nullptr;
    VertexBufferLayout *vbl = nullptr;
    // Raw GL texture (RGBA8) + its reserved sampler unit — Texture wraps
    // atlas sources, not dynamically uploaded maps.
    unsigned int occ_tex = 0;
    int occ_unit = 0;
    unsigned char map[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ];
    // World cell the map is centred on and its scan cursor; map_base_y is
    // the window bottom (cellCamY - PRECIP_Y_BELOW) at build time.
    int map_cell_x = 0;
    int map_cell_z = 0;
    int map_base_y = 0;
    int scan_cursor = 0;
    bool map_valid = false;

  public:
    void init( );
    // Rebuild a slice of the occlusion map; recentres when the camera
    // crosses a cell. Called once per frame before draw.
    void tick_map( World &world, const glm::dvec3 &camera_pos );
    // The CPU half of tick_map (recentre + rolling scan) with no GL —
    // tests drive this directly; raw map access for the same tests.
    void update_map( World &world, const glm::dvec3 &camera_pos );
    const unsigned char *map_data( ) const { return map; }
    static constexpr int map_bytes = PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4;
    void draw( Renderer &renderer, Shader &s, const glm::mat4 &mvp,
               const glm::vec3 &renderOriginF, const glm::vec3 &camera_pos_rebased, float time_s,
               float daylight, const glm::vec3 &sky_light_tint,
               float fog_near, float fog_far, float precipitation, float snow_override );

    // Camera-column queries (audio gating): snow fraction, dry factor and
    // roofed flag read back from the built map; defaults before the first
    // build are "not snow" / "not dry" / "open sky".
    float snow_at( const glm::dvec3 &pos ) const;
    float dry_at( const glm::dvec3 &pos ) const;
    bool roofed_at( const glm::dvec3 &pos ) const;
};

// Free functions for game code that only holds RepGameState
// (src/common/game/game_tick.cpp rain-audio gating).
float repgame_precip_snow_at_camera( RepGameState &gs );
float repgame_precip_dry_at_camera( RepGameState &gs );
bool repgame_precip_roofed_at_camera( RepGameState &gs );
