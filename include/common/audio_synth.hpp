#pragma once

// ---------------------------------------------------------------------------
// audio_synth.hpp — procedurally generated SFX clips (no SDL, no assets).
// Pure float-PCM synthesizers so tests can drive them directly; audio.cpp
// serves the result through the normal SFX pool as a synthetic variant.
// ---------------------------------------------------------------------------

#include <stdint.h>

// Length of a generated wind clip in seconds. Voices overlap by half a
// clip (the Hann window sums to ~constant), so the ambience loop starts a
// new voice every ~WIND_CLIP_SECONDS/2.
#define WIND_CLIP_SECONDS 12
// Number of distinct generated clips (different seeds) the SFX pool
// rotates through — identical clips restarted every half length make the
// cutoff sweep audibly periodic.
#define WIND_VARIANTS 4

// Fill `out` with `frames` * `channels` interleaved float samples of wind
// ambience at `rate` Hz: white noise through a slowly wandering band-pass
// ("whoosh") under a gust LFO, Hann-windowed so overlapped voices blend to
// a constant wash. Deterministic per `seed`; RMS ~0.15, peak <= 0.95.
void audio_synth_wind( float *out, int frames, int channels, int rate, uint32_t seed );
