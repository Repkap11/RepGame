#pragma once

#include <cmath>

#include "common/chunk_loader.hpp"

class RayTraversal {
  public:
    // Pick raycast: walks the voxel grid from `from` to `to` and returns the
    // first pickable cell (block entities, doors, tall plants; pick_mode 1
    // also hits water, pick_mode 2 hits any fluid, pick_mode 3 hits only
    // fluid source cells). `out` gets the hit cell,
    // `out_face` the entry face; `out_hit_t`, when given, gets the hit
    // distance along the normalized (to - from) direction — the box entry
    // for sub-block shapes, the cell boundary crossing for full cubes.
    // `scaffold_sides` gives scaffolding cells zero-thickness panels on
    // their lateral faces (set while holding scaffolding): the whole side
    // becomes clickable and a panel hit reports the cell face it stands
    // for, so side clicks can be told apart from top/bottom clicks.
    static bool find_block_from_to( World &world, const glm::dvec3 &from, const glm::dvec3 &to, glm::ivec3 &out, int *out_face, int pick_mode = 0, double *out_hit_t = nullptr,
                                    bool scaffold_sides = false );
    // Cell on the other side of `face` from `hit` — the placement position
    // for a ray hit.
    static glm::ivec3 placement_cell( const glm::ivec3 &hit, int face );
    // Slab test of `origin + t*dir` against the AABB [bmin, bmax]. True when
    // the ray's box entry is at t <= max_t; *out_t gets the entry distance
    // (0 when the ray starts inside the box) and *out_face, when given, the
    // cube face whose outward normal points back along the ray.
    static bool ray_aabb_entry( const glm::dvec3 &origin, const glm::dvec3 &dir,
                                const glm::dvec3 &bmin, const glm::dvec3 &bmax, double max_t, double *out_t, int *out_face = nullptr ) {
        // t0 stays >= 0: an origin inside the box reports entry distance 0
        // and a box entirely behind the ray misses (its exit t is negative).
        double t0 = 0.0, t1 = max_t;
        int entry_axis = -1;
        int entry_sign = 0;
        for ( int a = 0; a < 3; a++ ) {
            const double o = origin[ a ], d = dir[ a ];
            if ( fabs( d ) < 1e-9 ) {
                if ( o < bmin[ a ] || o > bmax[ a ] ) {
                    return false;
                }
            } else {
                double ta = ( bmin[ a ] - o ) / d, tb = ( bmax[ a ] - o ) / d;
                if ( ta > tb ) {
                    const double tmp = ta;
                    ta = tb;
                    tb = tmp;
                }
                if ( ta > t0 ) {
                    t0 = ta;
                    entry_axis = a;
                    entry_sign = d > 0.0 ? 1 : -1;
                }
                t1 = tb < t1 ? tb : t1;
            }
        }
        if ( t0 > t1 ) {
            return false;
        }
        if ( out_t != nullptr ) {
            *out_t = t0;
        }
        if ( out_face != nullptr ) {
            if ( entry_axis < 0 ) {
                // Inside-origin hit: use the dominant ray axis as a stable
                // coarse face rather than leaving placement faceless.
                entry_axis = 0;
                if ( fabs( dir.y ) > fabs( dir[ entry_axis ] ) ) {
                    entry_axis = 1;
                }
                if ( fabs( dir.z ) > fabs( dir[ entry_axis ] ) ) {
                    entry_axis = 2;
                }
                entry_sign = dir[ entry_axis ] >= 0.0 ? 1 : -1;
            }
            static const int entry_faces_positive_dir[ 3 ] = { FACE_LEFT, FACE_BOTTOM, FACE_FRONT };
            static const int entry_faces_negative_dir[ 3 ] = { FACE_RIGHT, FACE_TOP, FACE_BACK };
            *out_face = entry_sign > 0 ? entry_faces_positive_dir[ entry_axis ] : entry_faces_negative_dir[ entry_axis ];
        }
        return true;
    }
};