// SFX voice-budget / retrigger-throttle policy tests — the helpers live in
// include/common/audio.hpp outside REPGAME_AUDIO so they run on every build.
#include "test_util.hpp"
#include "common/audio.hpp"
#include "common/audio_synth.hpp"

#include <vector>
#include <cmath>

// audio_sfx_pick_victim: -1 room left, -2 drop the new play (not louder
// than the quietest), i >= 0 fade-stop the quietest (first index on ties).
int test_audio_sfx_budget( ) {
    int failures = 0;
    auto check = [ & ]( const char *name, int actual, int expected ) {
        const bool ok = actual == expected;
        pr_test( "  %-55s got=%-3d want=%-3d  %s", name, actual, expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    const float quiet[] = { 0.5f };
    check( "room left -> play", audio_sfx_pick_victim( quiet, 1, 0.1f, 4 ), -1 );
    check( "empty -> play", audio_sfx_pick_victim( quiet, 0, 0.1f, 4 ), -1 );
    const float full[] = { 0.5f, 0.9f, 0.2f, 0.7f };
    check( "full, new quieter -> drop", audio_sfx_pick_victim( full, 4, 0.1f, 4 ), -2 );
    check( "full, new == quietest -> drop", audio_sfx_pick_victim( full, 4, 0.2f, 4 ), -2 );
    check( "full, new louder -> evict min idx 2", audio_sfx_pick_victim( full, 4, 0.3f, 4 ), 2 );
    const float tied[] = { 0.2f, 0.9f, 0.2f, 0.7f };
    check( "tie on min -> first index", audio_sfx_pick_victim( tied, 4, 0.5f, 4 ), 0 );
    check( "louder than all -> evict min", audio_sfx_pick_victim( full, 4, 1.0f, 4 ), 2 );
    return failures;
}

// audio_sfx_throttled: same-pool restart within the window is dropped
// unless it's louder; last_start_ms == 0 means never started.
int test_audio_sfx_throttle( ) {
    int failures = 0;
    auto check = [ & ]( const char *name, bool actual, bool expected ) {
        const bool ok = actual == expected;
        pr_test( "  %-55s got=%d want=%d  %s", name, ( int )actual, ( int )expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    check( "never started -> not throttled", audio_sfx_throttled( 0, 1.0f, 100, 0.5f, 40 ), false );
    check( "inside window, quieter -> throttled", audio_sfx_throttled( 100, 0.5f, 120, 0.3f, 40 ), true );
    check( "inside window, equal -> throttled", audio_sfx_throttled( 100, 0.5f, 120, 0.5f, 40 ), true );
    check( "inside window, louder -> not throttled", audio_sfx_throttled( 100, 0.5f, 120, 0.8f, 40 ), false );
    check( "window elapsed -> not throttled", audio_sfx_throttled( 100, 0.5f, 141, 0.3f, 40 ), false );
    check( "window boundary -> throttled", audio_sfx_throttled( 100, 0.5f, 140, 0.3f, 40 ), true );
    check( "clock went backwards -> not throttled", audio_sfx_throttled( 100, 0.5f, 90, 0.3f, 40 ), false );
    return failures;
}

// audio_synth_wind: the generated weather_wind clip is finite, Hann-windowed
// (silent ends), peak-normalized to 0.5, stereo-decorrelated and seed-
// deterministic.
int test_audio_wind( ) {
    int failures = 0;
    auto check = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const int rate = 48000, channels = 2;
    const int frames = WIND_CLIP_SECONDS * rate;
    std::vector<float> a( ( size_t )frames * channels ), b( ( size_t )frames * channels ), c( ( size_t )frames * channels );
    audio_synth_wind( a.data( ), frames, channels, rate, 1234u );
    audio_synth_wind( b.data( ), frames, channels, rate, 1234u );
    audio_synth_wind( c.data( ), frames, channels, rate, 1235u ); // another "variant" seed
    bool finite = true, ch_differ = false;
    float peak = 0.0f, head = 0.0f, tail = 0.0f;
    for ( int i = 0; i < frames * channels; i++ ) {
        finite &= std::isfinite( a[ i ] );
        const float av = fabsf( a[ i ] );
        if ( av > peak ) {
            peak = av;
        }
    }
    for ( int i = 0; i < 10; i++ ) {
        head = fmaxf( head, fabsf( a[ i * channels ] ) );
        tail = fmaxf( tail, fabsf( a[ ( frames - 1 - i ) * channels ] ) );
    }
    for ( int i = 0; i < frames; i++ ) {
        if ( a[ i * channels ] != a[ i * channels + 1 ] ) {
            ch_differ = true;
            break;
        }
    }
    bool same = true, diff_seed = false;
    for ( int i = 0; i < frames * channels; i++ ) {
        if ( a[ i ] != b[ i ] ) {
            same = false;
        }
        if ( a[ i ] != c[ i ] ) {
            diff_seed = true;
        }
    }
    double sum_sq = 0.0;
    for ( int i = 0; i < frames * channels; i++ ) {
        sum_sq += static_cast<double>( a[ i ] ) * a[ i ];
    }
    const float rms = static_cast<float>( sqrt( sum_sq / ( frames * channels ) ) );
    check( "wind: all samples finite", finite );
    check( "wind: rms normalized to 0.15", rms > 0.135f && rms < 0.165f );
    check( "wind: peak under 0.95", peak > 0.1f && peak <= 0.95f + 1e-4f );
    check( "wind: Hann-faded start", head < 0.01f );
    check( "wind: Hann-faded end", tail < 0.01f );
    check( "wind: channels decorrelated", ch_differ );
    check( "wind: same seed identical", same );
    check( "wind: variant seeds differ", diff_seed );
    // Cheap spectral proxy (verified against an FFT band analysis): a
    // one-pole 100 Hz low-passed copy must hold < 20% of the energy —
    // the clip's energy lives in the 150-2000 Hz whoosh band, not in
    // subsonic rumble.
    {
        double lo_sq = 0.0, all_sq = 0.0;
        float lp = 0.0f;
        const float a_lp = 1.0f - expf( -2.0f * 3.14159265f * 100.0f / rate );
        for ( int i = 0; i < frames; i++ ) {
            const float x = a[ i * channels ];
            lp += a_lp * ( x - lp );
            lo_sq += static_cast<double>( lp ) * lp;
            all_sq += static_cast<double>( x ) * x;
        }
        check( "wind: <20% energy below ~100 Hz", lo_sq < 0.2 * all_sq );
        // High-band proxy: first-difference energy relative to the signal
        // (measured 0.007 on the shipped recipe; white noise would be ~2).
        double diff_sq = 0.0;
        for ( int i = 1; i < frames; i++ ) {
            const float dx = a[ i * channels ] - a[ ( i - 1 ) * channels ];
            diff_sq += static_cast<double>( dx ) * dx;
        }
        check( "wind: no hiss (diff energy < 2%)", diff_sq < 0.02 * all_sq );
    }
    return failures;
}
