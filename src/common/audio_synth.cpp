#include "common/audio_synth.hpp"

#include <math.h>
#include <string.h>

// White noise per channel, decorrelated by an independent xorshift stream
// per channel (seeded apart so the channels never correlate).
static inline float synth_next_white( uint32_t &rng ) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    // int32 full-range -> [-1, 1)
    return static_cast<float>( static_cast<int32_t>( rng ) ) * ( 1.0f / 2147483648.0f );
}

// The band centres wander between these — the audible "whoosh" band. The
// first synth attempt ran white noise through a leaky integrator (corner
// ~1.5 Hz), which put ~98% of the energy below 60 Hz: inaudible rumble the
// RMS normalization happily amplified. Noise band-passed at a few hundred
// Hz is where wind actually lives.
#define WIND_FC_LO 350.0f
#define WIND_FC_HI 750.0f
// Chamberlin SVF damping = 1/Q. Low Q keeps the band broad — a peaky
// sweep reads as a whistle.
#define WIND_BP_Q 0.8f
// A 120 Hz high-pass (Q=0.707, Butterworth) strips any residual low band.
#define WIND_HP_FC 120.0f
#define WIND_HP_Q 0.707f
// A two-pole low-pass at 1 kHz trims the band-pass's upper skirt — a
// single pole left the >1.5 kHz band hissy.
#define WIND_LP_FC 1000.0f
#define WIND_LP_Q 0.707f

void audio_synth_wind( float *out, const int frames, const int channels, const int rate, const uint32_t seed ) {
    if ( frames <= 0 || channels <= 0 || rate <= 0 ) {
        return;
    }
    memset( out, 0, sizeof( float ) * static_cast<size_t>( frames ) * static_cast<size_t>( channels ) );

    uint32_t rng[ 8 ];
    // Chamberlin SVF state per channel: (band, low) for the wandering
    // band-pass plus (hp_band, hp_low) and (lp_band, lp_low) for the
    // rumble/hiss-trimming fixed filters.
    float svf_band[ 8 ], svf_low[ 8 ];
    float hp_band[ 8 ], hp_low[ 8 ];
    float lp1_band[ 8 ], lp1_low[ 8 ];
    float lp2_band[ 8 ], lp2_low[ 8 ];
    for ( int c = 0; c < 8; c++ ) {
        rng[ c ] = seed ^ ( 0x9E3779B9u * static_cast<uint32_t>( c + 1 ) );
        if ( rng[ c ] == 0 ) {
            rng[ c ] = 0x2545F491u;
        }
        svf_band[ c ] = svf_low[ c ] = hp_band[ c ] = hp_low[ c ] = 0.0f;
        lp1_band[ c ] = lp1_low[ c ] = lp2_band[ c ] = lp2_low[ c ] = 0.0f;
    }
    // Slow LFO phases come off the seed so different clips differ.
    uint32_t phase_rng = seed ? seed : 1u;
    const float ph1 = static_cast<float>( synth_next_white( phase_rng ) ); // [-1,1]
    const float ph2 = static_cast<float>( synth_next_white( phase_rng ) );
    const float ph3 = static_cast<float>( synth_next_white( phase_rng ) );
    const float gust_ph1 = static_cast<float>( synth_next_white( phase_rng ) );
    const float gust_ph2 = static_cast<float>( synth_next_white( phase_rng ) );

    const float dt = 1.0f / static_cast<float>( rate );
    const float pi = 3.14159265358979323846f;
    const float f_hp = 2.0f * sinf( pi * WIND_HP_FC * dt );
    const float f_lp = 2.0f * sinf( pi * WIND_LP_FC * dt );
    const float d_bp = 1.0f / WIND_BP_Q;
    const float d_hp = 1.0f / WIND_HP_Q;
    const float d_lp = 1.0f / WIND_LP_Q;
    float peak = 0.0f;
    double sum_sq = 0.0;
    for ( int i = 0; i < frames; i++ ) {
        const float t = static_cast<float>( i ) * dt;
        // Centre-frequency wander: sum of slow sines (0.1-0.4 Hz) ->
        // WIND_FC_LO..WIND_FC_HI, updated per frame.
        // Centre-frequency wander: incommensurate sines (~0.03-0.09 Hz,
        // seeded phases) so no sweep repeats inside a clip — a periodic
        // cutoff sweep is what made the old clip's pattern audible.
        const float wander = 0.45f * sinf( 2.0f * pi * 0.031f * t + ph1 * pi ) +
                             0.35f * sinf( 2.0f * pi * 0.057f * t + ph2 * pi ) +
                             0.20f * sinf( 2.0f * pi * 0.089f * t + ph3 * pi ); // ~[-1,1]
        const float fc = 0.5f * ( WIND_FC_LO + WIND_FC_HI ) + 0.5f * ( WIND_FC_HI - WIND_FC_LO ) * wander;
        const float f_bp = 2.0f * sinf( pi * fc * dt );
        // Gust envelope: 0.55..1.0 from two slow sines, seeded phases.
        const float gust = 0.775f + 0.15f * sinf( 2.0f * pi * 0.047f * t + gust_ph1 * pi ) +
                           0.075f * sinf( 2.0f * pi * 0.13f * t + gust_ph2 * pi );
        // Hann window: voices started every half clip-length sum to a
        // constant wash (sin^2 + cos^2 = 1).
        const float w = 0.5f - 0.5f * cosf( 2.0f * pi * static_cast<float>( i ) / static_cast<float>( frames - 1 ) );
        for ( int c = 0; c < channels; c++ ) {
            const int ci = c % 8;
            const float x = synth_next_white( rng[ ci ] );
            // Chamberlin SVF, band output: stable well past the wander
            // range at 48 kHz.
            const float high = x - svf_low[ ci ] - d_bp * svf_band[ ci ];
            svf_band[ ci ] += f_bp * high;
            svf_low[ ci ] += f_bp * svf_band[ ci ];
            // Second SVF, high output, fixed at WIND_HP_FC: kills whatever
            // rumble the band-pass skirt leaves.
            const float hp_high = svf_band[ ci ] - hp_low[ ci ] - d_hp * hp_band[ ci ];
            hp_band[ ci ] += f_hp * hp_high;
            hp_low[ ci ] += f_hp * hp_band[ ci ];
            // Two cascaded SVF low outputs at WIND_LP_FC (two-pole):
            // trims the hiss above the whoosh band.
            const float lp1_high = hp_high - lp1_low[ ci ] - d_lp * lp1_band[ ci ];
            lp1_band[ ci ] += f_lp * lp1_high;
            lp1_low[ ci ] += f_lp * lp1_band[ ci ];
            const float lp2_high = lp1_low[ ci ] - lp2_low[ ci ] - d_lp * lp2_band[ ci ];
            lp2_band[ ci ] += f_lp * lp2_high;
            lp2_low[ ci ] += f_lp * lp2_band[ ci ];
            const float v = lp2_low[ ci ] * gust * w * 6.0f;
            out[ static_cast<size_t>( i ) * channels + c ] = v;
            const float av = fabsf( v );
            if ( av > peak ) {
                peak = av;
            }
            sum_sq += static_cast<double>( v ) * v;
        }
    }
    // Normalize to an RMS target — loudness parity with the other ambience
    // clips is measured in RMS, not peak — then clamp so the peak never
    // exceeds 0.95.
    const float rms = static_cast<float>( sqrt( sum_sq / ( frames * channels ) ) );
    if ( rms > 1e-6f ) {
        float scale = 0.15f / rms;
        if ( peak * scale > 0.95f ) {
            scale = 0.95f / peak;
        }
        for ( int i = 0; i < frames * channels; i++ ) {
            out[ i ] *= scale;
        }
    }
}
