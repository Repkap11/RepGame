#pragma once

#include "common/constants_sim.hpp" // UPS_RATE

// Held-item swing: tick() advances `phase` once per tick — looping 0->1
// while `swinging` (a left or right button held on the world: mine/attack
// or place/use) and, once released, finishing the in-flight chop out to 1
// (back at the rest pose) where it parks at 0. `prev_phase` is the per-tick
// snapshot the renderer interpolates from, like the camera's prev_ fields.
// `held` latches the last tick's input — the local player swings the
// first-person item with it, and it's mirrored onto
// NET_PLAYER_FLAG_SWINGING so a remote avatar's arm plays the same loop.
// raise()/engage() shape the phase into a wind-up (raise peaks at
// WINDUP_END), a fast strike (bottoms out at STRIKE_END, OVERSHOOT below
// rest), then a smooth recover — shared so both views strike downward.
struct HeldSwing {
    float phase = 0.0f;
    float prev_phase = 0.0f;
    bool held = false;
    // Ticks per chop — ~0.3s at UPS_RATE.
    static constexpr float PERIOD_TICKS = UPS_RATE * 0.3f;

    static constexpr float WINDUP_END = 0.25f; // phase where the raise peaks
    static constexpr float STRIKE_END = 0.40f; // phase where the strike bottoms out
    static constexpr float OVERSHOOT = 0.35f;  // strike dips this far below rest

    // raise(p): 0 at rest, 1 fully raised, -OVERSHOOT at the strike bottom.
    static float raise( float p ) {
        if ( p <= 0.0f || p >= 1.0f ) {
            return 0.0f;
        }
        if ( p < WINDUP_END ) {
            const float t = p / WINDUP_END;
            return 1.0f - ( 1.0f - t ) * ( 1.0f - t );
        }
        if ( p < STRIKE_END ) {
            const float t = ( p - WINDUP_END ) / ( STRIKE_END - WINDUP_END );
            return 1.0f - ( 1.0f + OVERSHOOT ) * t * t;
        }
        const float t = ( p - STRIKE_END ) / ( 1.0f - STRIKE_END );
        return -OVERSHOOT * ( 1.0f - t * t * ( 3.0f - 2.0f * t ) );
    }

    // engage(p): 0 at rest, 1 from WINDUP_END..STRIKE_END — blends the
    // third-person arm from hanging into its aimed pose and back.
    static float engage( float p ) {
        if ( p <= 0.0f || p >= 1.0f ) {
            return 0.0f;
        }
        if ( p < WINDUP_END ) {
            return p / WINDUP_END;
        }
        if ( p < STRIKE_END ) {
            return 1.0f;
        }
        const float t = ( p - STRIKE_END ) / ( 1.0f - STRIKE_END );
        return 1.0f - t * t * ( 3.0f - 2.0f * t );
    }

    void tick( bool swinging ) {
        held = swinging;
        prev_phase = phase;
        if ( swinging ) {
            phase += 1.0f / PERIOD_TICKS;
            if ( phase >= 1.0f ) {
                phase -= 1.0f;
            }
        } else if ( phase > 0.0f ) {
            phase += 1.0f / PERIOD_TICKS;
            if ( phase >= 1.0f ) {
                phase = 0.0f;
            }
        }
    }
};
