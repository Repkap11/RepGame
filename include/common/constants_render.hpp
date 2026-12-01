#pragma once

// Render distance, window, camera, and framebuffer constants.

#include "common/chunk_dimensions.hpp"

// Runtime render distance is a single horizontal radius (y stays at
// CHUNK_RADIUS_Y): starts at RENDER_RADIUS_DEFAULT, clamped to the torus
// capacity.
#define RENDER_RADIUS_MAX CHUNK_RADIUS_XZ
#define RENDER_RADIUS_DEFAULT CHUNK_RADIUS_XZ_DEFAULT

#define DEFAULT_WINDOW_WIDTH 1600
#define DEFAULT_WINDOW_HEIGHT 800

// This can be useful when debugging and you want to stop at a breakpoint.
#define ALLOW_GRAB_MOUSE 1

#define SHOW_IMGUI 0

#define BLOCK_SCALE_OFFSET 0.2f

#define CAMERA_SIZE 0.01f // Defines how much crop is in front (low for minecraft)
#define PERSON_HEIGHT 1.62f
#define DRAW_DISTANCE 1000

// MSAA sample count for the offscreen FBO. Capped at 4x: above that the
// per-sample cost grows steeply while geometric edge quality barely improves.
// Alpha-to-coverage for foliage also gets 4 levels of edge smoothing at 4x.
#define MSAA_SAMPLES 4

// Opaque chunk quads are pushed outward this many pixels in screen
// space (chunk_vertex.glsl) so greedy-meshed neighbours overlap on screen
// instead of meeting at T-junctions, where rounding leaves pinhole cracks
// that leak the sky — even on faces seen nearly edge-on.
#define CHUNK_FACE_GROW_PX 0.125f

#define CAMERA_FOV 60.0f
