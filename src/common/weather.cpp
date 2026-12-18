#include "common/weather.hpp"

#include <glm/glm.hpp>
#include <string>
#include <string.h>

#include "common/constants_sim.hpp" // UPS_RATE
#include "common/dimension_profile.hpp"

static const WeatherProfile weather_profiles[ WEATHER_COUNT ] = {
    // name        arrive_msg            weight min          max           transition  cloud desat  bright sun   daylight fog_range fog_max
    { "clear",    "Weather is now clear.", 3, 10 * 60 * UPS_RATE, 30 * 60 * UPS_RATE, 60 * UPS_RATE, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.38f },
    { "overcast", "Weather is now overcast.", 1, 5 * 60 * UPS_RATE, 15 * 60 * UPS_RATE, 60 * UPS_RATE, 0.85f, 0.7f, 0.65f, 0.1f, 0.7f, 2.0f, 0.7f },
    { "cloudy",   "Weather is now cloudy.", 2, 8 * 60 * UPS_RATE, 20 * 60 * UPS_RATE, 60 * UPS_RATE, 0.45f, 0.25f, 0.9f, 0.7f, 0.9f, 1.2f, 0.45f },
};

// "<kind>|<kind>|..." in table order — shared by /weather usage strings,
// the ImGui combo and the dbgcmd error so a new row needs no string edits.
const char *weather_kinds_list( ) {
    static const std::string list = [ ] {
        std::string s;
        for ( int i = 0; i < WEATHER_COUNT; i++ ) {
            if ( i ) {
                s += '|';
            }
            s += weather_profiles[ i ].name;
        }
        return s;
    }( );
    return list.c_str( );
}

const WeatherProfile *weather_profile( const WeatherKind kind ) {
    if ( kind >= WEATHER_COUNT ) {
        return &weather_profiles[ WEATHER_CLEAR ];
    }
    return &weather_profiles[ kind ];
}

WeatherKind weather_kind_from_name( const char *name ) {
    if ( name == nullptr ) {
        return WEATHER_COUNT;
    }
    for ( int i = 0; i < WEATHER_COUNT; i++ ) {
        if ( strcmp( name, weather_profiles[ i ].name ) == 0 ) {
            return static_cast<WeatherKind>( i );
        }
    }
    return WEATHER_COUNT;
}

static WeatherEffects weather_profile_effects( const WeatherProfile *p ) {
    return WeatherEffects{ p->cloud_cover, p->sky_desaturate, p->sky_brightness, p->sun_visibility, p->daylight_scale, p->fog_range_scale, p->fog_max_frac };
}

static uint32_t weather_rng_next( uint32_t &rng_state ) {
    // xorshift32; a zero state would stick, so reseed it.
    if ( rng_state == 0 ) {
        rng_state = 0x9e3779b9u;
    }
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

// Start a transition toward `next`, fading over `len` ticks. Reversing
// mid-transition (next == prev while the fade is still running) mirrors
// the progress instead of popping to the fully-arrived row and fading
// back: kind/prev swap and the elapsed count is recomputed from the
// stored length's progress, so the effects stay continuous whatever the
// two transition lengths are.
static void weather_begin_transition( WeatherState &weather, const WeatherKind next, const uint32_t len ) {
    if ( next == weather.prev && weather.transition_ticks > 0 &&
         weather.transition_elapsed < weather.transition_ticks ) {
        const float progress = static_cast<float>( weather.transition_elapsed ) /
                               static_cast<float>( weather.transition_ticks );
        const WeatherKind old = weather.kind;
        weather.kind = next;
        weather.prev = old;
        weather.transition_ticks = len;
        weather.transition_elapsed = static_cast<uint32_t>( len * ( 1.0f - progress ) + 0.5f );
        return;
    }
    weather.prev = weather.kind;
    weather.kind = next;
    weather.transition_ticks = len;
    weather.transition_elapsed = 0;
}

static void weather_roll_next( WeatherState &weather, uint32_t &rng_state ) {
    int total_weight = 0;
    for ( int i = 0; i < WEATHER_COUNT; i++ ) {
        total_weight += weather_profiles[ i ].roll_weight;
    }
    int pick = static_cast<int>( weather_rng_next( rng_state ) % static_cast<uint32_t>( total_weight ) );
    WeatherKind next = WEATHER_CLEAR;
    for ( int i = 0; i < WEATHER_COUNT; i++ ) {
        pick -= weather_profiles[ i ].roll_weight;
        if ( pick < 0 ) {
            next = static_cast<WeatherKind>( i );
            break;
        }
    }
    const WeatherProfile *p = weather_profile( next );
    const uint32_t span = p->max_ticks - p->min_ticks;
    weather.remaining = p->min_ticks + ( span > 0 ? weather_rng_next( rng_state ) % ( span + 1 ) : 0 );
    if ( next == weather.kind ) {
        // Same kind again: just extend the stay, no transition restart.
        return;
    }
    // Natural rolls always take the profile's full transition length.
    weather_begin_transition( weather, next, p->transition_ticks );
}

void weather_tick( WeatherState &weather, uint32_t &rng_state ) {
    if ( weather.transition_elapsed < weather.transition_ticks ) {
        weather.transition_elapsed++;
    }
    if ( weather.remaining > 0 ) {
        weather.remaining--;
    }
    if ( weather.remaining == 0 ) {
        weather_roll_next( weather, rng_state );
    }
}

void weather_count_down( WeatherState &weather ) {
    if ( weather.transition_elapsed < weather.transition_ticks ) {
        weather.transition_elapsed++;
    }
    if ( weather.remaining > 0 ) {
        weather.remaining--;
    }
}

void weather_set( WeatherState &weather, const WeatherKind kind, const uint32_t duration_ticks, const uint32_t transition_ticks ) {
    const WeatherProfile *p = weather_profile( kind );
    weather.remaining = duration_ticks > 0 ? duration_ticks : p->min_ticks;
    if ( kind == weather.kind ) {
        return;
    }
    weather_begin_transition( weather, kind,
                              transition_ticks > 0 ? transition_ticks : p->transition_ticks );
}

WeatherEffects weather_effects( const WeatherState &weather, const DimensionId dim ) {
    if ( !dimension_profile( dim )->has_weather ) {
        return weather_profile_effects( &weather_profiles[ WEATHER_CLEAR ] );
    }
    const WeatherEffects a = weather_profile_effects( weather_profile( weather.prev ) );
    const WeatherEffects b = weather_profile_effects( weather_profile( weather.kind ) );
    float t = weather.transition_ticks > 0
                  ? static_cast<float>( weather.transition_elapsed ) / static_cast<float>( weather.transition_ticks )
                  : 1.0f;
    t = glm::clamp( t, 0.0f, 1.0f );
    t = t * t * ( 3.0f - 2.0f * t );
    WeatherEffects fx;
    fx.cloud_cover = glm::mix( a.cloud_cover, b.cloud_cover, t );
    fx.sky_desaturate = glm::mix( a.sky_desaturate, b.sky_desaturate, t );
    fx.sky_brightness = glm::mix( a.sky_brightness, b.sky_brightness, t );
    fx.sun_visibility = glm::mix( a.sun_visibility, b.sun_visibility, t );
    fx.daylight_scale = glm::mix( a.daylight_scale, b.daylight_scale, t );
    fx.fog_range_scale = glm::mix( a.fog_range_scale, b.fog_range_scale, t );
    fx.fog_max_frac = glm::mix( a.fog_max_frac, b.fog_max_frac, t );
    return fx;
}

void weather_fog_band( const float render_distance, const float base_range_blocks, const WeatherEffects &fx, float &fog_near, float &fog_far ) {
    fog_far = render_distance * 0.98f;
    fog_near = fog_far - fminf( base_range_blocks * fx.fog_range_scale, render_distance * fx.fog_max_frac );
}
