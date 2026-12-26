#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bridge2009 {

constexpr int SCENE_SIZE = 104;
constexpr int SCENE_PLANES = 4;
constexpr uint32_t SCENE_FORMAT_VERSION = 1;

struct ScenePlane {
    // Heights are the tile-sized prefix of the cache's corner-height grid.
    // Newer scene records carry the 105th corner row/column in EDGE; without
    // that optional section height_at() extrapolates it as before.
    std::array<int32_t, SCENE_SIZE * SCENE_SIZE> heights{};
    std::array<int32_t, SCENE_SIZE + 1> edge_east{};
    std::array<int32_t, SCENE_SIZE + 1> edge_north{};
    bool edge_valid = false;
    std::array<uint8_t, SCENE_SIZE * SCENE_SIZE> underlays{};
    std::array<uint8_t, SCENE_SIZE * SCENE_SIZE> overlays{};
    std::array<uint8_t, SCENE_SIZE * SCENE_SIZE> shapes{};
    std::array<uint8_t, SCENE_SIZE * SCENE_SIZE> angles{};
    std::array<uint8_t, SCENE_SIZE * SCENE_SIZE> flags{};

    int height_at( int x, int y ) const;
};

struct FloorType {
    int32_t color = 0;
    int32_t texture = -1;
    uint8_t water = 0;
    int32_t water_color = 1190717;
};

struct SceneLoc {
    int32_t id = -1;
    int32_t type_id = -1;
    int32_t level = 0;
    int32_t tile_x = 0;
    int32_t tile_y = 0;
    int32_t pos_x = 0;
    int32_t pos_y = 0;
    int32_t shape = -1;
    int32_t rotation = 0;
    bool interactive = false;
    bool animated = false;
    int32_t min_bounds[ 3 ] = { 0, 0, 0 };
    int32_t max_bounds[ 3 ] = { 0, 0, 0 };
    int32_t color = -1;
    int32_t tex = -1;
    int32_t tex_color = -1;
    int32_t fill = -1;
    // cache blockwalk flag; -1 when the record has no WALK section
    int32_t blockwalk = -1;
    int32_t geometry = -1;
    int32_t geometry_pos[ 3 ] = { 0, 0, 0 };
    std::string name;
    std::string options_joined;
    std::string params_json;

    std::vector<std::string> options() const;
};

struct GeometryModel {
    // vertices are xyz triples and triangles are index triples, both in the
    // exporter's cache-unit coordinate frame. colors/textures/alpha are per triangle.
    std::vector<int16_t> vertices;
    std::vector<int16_t> triangles;
    std::vector<int16_t> colors;
    std::vector<int16_t> textures;
    std::vector<int8_t> alpha;
};

struct Scene {
    int32_t zone_x = 0;
    int32_t zone_y = 0;
    int32_t origin_x = 0;
    int32_t origin_y = 0;
    std::array<ScenePlane, SCENE_PLANES> planes;
    std::vector<FloorType> underlay_types;
    std::vector<FloorType> overlay_types;
    std::vector<SceneLoc> locs;
    std::vector<GeometryModel> geometry_models;
};

bool parse_scene_record( const uint8_t *data, size_t size, Scene &out, std::string *error = nullptr );

} // namespace bridge2009
