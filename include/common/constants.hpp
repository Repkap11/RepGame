#pragma once

// Compatibility umbrella for the domain-specific constants headers. New
// code should include only the domain it needs; this header preserves the
// old single-include contract while include sites are migrated.

#include "common/constants_sim.hpp"
#include "common/constants_world.hpp"
#include "common/constants_render.hpp"
#include "common/constants_inventory.hpp"
#include "common/constants_physics.hpp"
#include "common/constants_player.hpp"
#include "common/constants_redstone.hpp"
#include "common/constants_net.hpp"

// Cube-topology defines (FACE_*, ISO_FACE_*, BLOCK_ROTATE_*,
// NUM_FACES_IN_CUBE, CORNER_OFFSET_*) and the NO_LIGHT_* packed-lighting
// sentinels moved to common/block_types.hpp.
