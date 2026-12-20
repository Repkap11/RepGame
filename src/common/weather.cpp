#include "common/weather.hpp"

#include <glm/glm.hpp>
#include <cmath>
#include <string>
#include <string.h>

#include "common/constants_sim.hpp" // UPS_RATE
#include "common/dimension_profile.hpp"

static const WeatherProfile weather_profiles[ WEATHER_COUNT ] = {
    // name        arrive_msg            weight min          max           transition  cloud desat  bright sun   daylight fog_range fog_max precip mob_dl thunder wind
    { "clear",    "Weather is now clear.", 6, 10 * 60 * UPS_RATE, 30 * 60 * UPS_RATE, 60 * UPS_RATE, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.38f, 0.0f, 1.0f, 0.0f, 0.0f },
    { "overcast", "Weather is now overcast.", 2, 5 * 60 * UPS_RATE, 15 * 60 * UPS_RATE, 60 * UPS_RATE, 0.85f, 0.7f, 0.65f, 0.1f, 0.7f, 2.0f, 0.7f, 0.0f, 1.0f, 0.0f, 0.35f },
    { "cloudy",   "Weather is now cloudy.", 4, 8 * 60 * UPS_RATE, 20 * 60 * UPS_RATE, 60 * UPS_RATE, 0.45f, 0.25f, 0.9f, 0.7f, 0.9f, 1.2f, 0.45f, 0.0f, 1.0f, 0.0f, 0.2f },
    { "rain",     "Weather is now rainy.", 2, 4 * 60 * UPS_RATE, 10 * 60 * UPS_RATE, 60 * UPS_RATE, 0.95f, 0.75f, 0.5f, 0.0f, 0.6f, 2.5f, 0.75f, 0.6f, 0.0f, 0.0f, 0.7f },
    { "thunderstorm", "A thunderstorm rolls in.", 1, 3 * 60 * UPS_RATE, 8 * 60 * UPS_RATE, 60 * UPS_RATE, 1.0f, 0.8f, 0.4f, 0.0f, 0.5f, 2.8f, 0.8f, 1.0f, 0.0f, 1.0f, 1.0f },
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
    return WeatherEffects{ p->cloud_cover,     p->sky_desaturate,    p->sky_brightness, p->sun_visibility,    p->daylight_scale,
                           p->fog_range_scale, p->fog_max_frac,      p->precipitation,  p->mob_daylight_scale, p->thunder, p->wind };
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

bool weather_kind_is_wet( const WeatherKind kind ) {
    return weather_profile( kind )->precipitation > 0.0f;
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
    // Rain is always bracketed by overcast: never roll directly between a
    // wet kind and clear/cloudy — detour through OVERCAST instead.
    if ( weather_kind_is_wet( next ) != weather_kind_is_wet( weather.kind ) &&
         next != WEATHER_OVERCAST && weather.kind != WEATHER_OVERCAST ) {
        next = WEATHER_OVERCAST;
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
    fx.precipitation = glm::mix( a.precipitation, b.precipitation, t );
    fx.mob_daylight_scale = glm::mix( a.mob_daylight_scale, b.mob_daylight_scale, t );
    fx.thunder = glm::mix( a.thunder, b.thunder, t );
    fx.wind = glm::mix( a.wind, b.wind, t );
    return fx;
}

// --- Lightning -------------------------------------------------------------
// The world clock is bucketed into ~1.5 s buckets; one hash per bucket
// decides whether a strike lands, at which tick inside the bucket, and its
// flicker variant. Pure function of world_time — every client agrees
// without sync. At thunder 1 a strike lands every ~8 s on average.

#define WEATHER_LIGHTNING_BUCKET_TICKS ( 3 * UPS_RATE / 2 )
#define WEATHER_LIGHTNING_BUCKET_P 0.19f
// Per-strike distance (blocks ~ metres) and the curves it feeds.
#define WEATHER_LIGHTNING_MIN_DIST 70.0f
#define WEATHER_LIGHTNING_MAX_DIST 1400.0f
#define WEATHER_LIGHTNING_REF_DIST 150.0f
// Thunder delay: linear in distance from MIN_DIST -> MIN_DELAY to
// MAX_DIST -> MAX_DELAY (shorter than real sound travel, which felt slow).
#define WEATHER_THUNDER_MIN_DELAY_S 0.1f
#define WEATHER_THUNDER_MAX_DELAY_S 2.0f
// Thunder clip bands: near crack, mid rumble, far rumble.
#define WEATHER_THUNDER_NEAR_DIST 300.0f
#define WEATHER_THUNDER_MID_DIST 800.0f

static uint32_t weather_lightning_hash( const long bucket, const uint32_t salt ) {
    uint64_t h = static_cast<uint64_t>( bucket ) * 0x9E3779B97F4A7C15ull + salt * 0x85EBCA6Bull;
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 31;
    return static_cast<uint32_t>( h );
}

// The strike tick of a bucket, or -1 when the bucket has none.
static long weather_lightning_strike( const long bucket, const float thunder ) {
    const uint32_t h = weather_lightning_hash( bucket, 0 );
    const float u = static_cast<float>( h & 0xFFFFFF ) / 16777216.0f;
    if ( u >= thunder * WEATHER_LIGHTNING_BUCKET_P ) {
        return -1;
    }
    return bucket * WEATHER_LIGHTNING_BUCKET_TICKS +
           weather_lightning_hash( bucket, 1 ) % WEATHER_LIGHTNING_BUCKET_TICKS;
}

// One distance per strike, hashed off the bucket — the same value dims
// the flash peak and sets the thunder delay/gain, so near strikes flash
// bright and rumble soon/loud, far ones faint and late.
static float weather_lightning_distance( const long bucket ) {
    const float u = static_cast<float>( weather_lightning_hash( bucket, 3 ) & 0xFFFFFF ) / 16777216.0f;
    return WEATHER_LIGHTNING_MIN_DIST + u * ( WEATHER_LIGHTNING_MAX_DIST - WEATHER_LIGHTNING_MIN_DIST );
}

float weather_lightning_flash_peak( const float distance ) {
    return glm::clamp( powf( WEATHER_LIGHTNING_REF_DIST / distance, 0.75f ), 0.0f, 1.0f );
}

float weather_lightning_thunder_gain( const float distance ) {
    return glm::clamp( WEATHER_LIGHTNING_REF_DIST / distance, 0.0f, 1.0f );
}

float weather_lightning_thunder_delay_s( const float distance ) {
    const float t = ( distance - WEATHER_LIGHTNING_MIN_DIST ) / ( WEATHER_LIGHTNING_MAX_DIST - WEATHER_LIGHTNING_MIN_DIST );
    return glm::mix( WEATHER_THUNDER_MIN_DELAY_S, WEATHER_THUNDER_MAX_DELAY_S, glm::clamp( t, 0.0f, 1.0f ) );
}

const char *weather_lightning_thunder_sfx( const float distance ) {
    if ( distance < WEATHER_THUNDER_NEAR_DIST ) {
        return "weather_thunder_near";
    }
    if ( distance < WEATHER_THUNDER_MID_DIST ) {
        return "weather_thunder_mid";
    }
    return "weather_thunder_far";
}

bool weather_lightning_at( const long world_time_tick, const float thunder, WeatherStrike *strike ) {
    if ( thunder <= 0.0f || world_time_tick < 0 ) {
        return false;
    }
    const long bucket = world_time_tick / WEATHER_LIGHTNING_BUCKET_TICKS;
    if ( weather_lightning_strike( bucket, thunder ) != world_time_tick ) {
        return false;
    }
    if ( strike != nullptr ) {
        strike->variant = weather_lightning_hash( bucket, 2 ) % 4;
        strike->distance = weather_lightning_distance( bucket );
    }
    return true;
}

float weather_lightning_flash( const long world_time, const float alpha, const float thunder ) {
    if ( thunder <= 0.0f || world_time < 0 ) {
        return 0.0f;
    }
    const double now = static_cast<double>( world_time ) + static_cast<double>( alpha );
    const long bucket = world_time / WEATHER_LIGHTNING_BUCKET_TICKS;
    float best = 0.0f;
    // The current bucket plus the previous one: a decay tail can outlive
    // its bucket boundary.
    for ( long b = bucket; b >= bucket - 1; b-- ) {
        const long strike = weather_lightning_strike( b, thunder );
        if ( strike < 0 ) {
            continue;
        }
        const double dt = ( now - static_cast<double>( strike ) ) / UPS_RATE;
        if ( dt < 0.0 || dt > 1.0 ) {
            continue;
        }
        const uint32_t variant = weather_lightning_hash( b, 2 ) % 4;
        // Sharp attack, ~0.25 s decay; half the variants get a second
        // flicker bump at ~160 ms.
        float f = static_cast<float>( exp( -dt * 9.0 ) );
        if ( variant & 1 ) {
            const double d2 = ( dt - 0.16 ) * 22.0;
            f += 0.6f * static_cast<float>( exp( -d2 * d2 ) );
        }
        best = fmaxf( best, fminf( f, 1.0f ) * weather_lightning_flash_peak( weather_lightning_distance( b ) ) );
    }
    return best;
}

void weather_fog_band( const float render_distance, const float base_range_blocks, const WeatherEffects &fx, float &fog_near, float &fog_far ) {
    fog_far = render_distance * 0.98f;
    fog_near = fog_far - fminf( base_range_blocks * fx.fog_range_scale, render_distance * fx.fog_max_frac );
}
