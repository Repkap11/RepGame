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
struct HeldSwing {
    float phase = 0.0f;
    float prev_phase = 0.0f;
    bool held = false;
    // Ticks per chop — ~0.3s at UPS_RATE.
    static constexpr float PERIOD_TICKS = UPS_RATE * 0.3f;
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
