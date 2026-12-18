# Weather & procedural sky

The overworld and repheim run a server-authoritative weather cycle on top
of a procedural (non-texture) sky dome. Nether (`sky_style` `SKY_FOG_VOID`)
and End (`SKY_END_NOISE`) are unaffected — `has_weather = 0` in their
`dimension_profile` rows returns the CLEAR effect row everywhere.

## Pieces

- `include/common/weather.hpp` + `src/common/weather.cpp` — the state
  machine and the blended effect table. Pure code: no env, no GL, links
  into the server.
- `include/common/sky.hpp` + `src/common/sky.cpp` — `sky_resolve` (CPU
  side: sun/moon directions, palette, fog color, `SkyParams`), uniform
  upload, `render_daylight`.
- `include/common/sky_glsl.hpp` — `sky_color(dir, clouds)`, the shared
  dome fragment included by `object_fragment.glsl` and
  `chunk_fragment.glsl` (the no-framebuffer fog path's sky sample).

## Weather model

`WeatherState { kind, prev, transition_elapsed, transition_ticks,
remaining }` plus a per-world `uint32` rng. `transition_ticks` is the
length of the in-flight fade, captured when the transition begins —
natural rolls take the profile's `transition_ticks`, command sets
(`/weather`, dbgcmd, mp_test ctl) take `WEATHER_COMMAND_FADE_TICKS`
(5 s); 0 means "no transition in progress" (progress is 1). The
authority calls `weather_tick` once per game tick: `transition_elapsed`
saturates at `transition_ticks`, `remaining` counts down, and at 0 a
xorshift roll picks the next kind weighted by `roll_weight` with a
duration in `[min_ticks, max_ticks]`; re-rolling the current kind just
extends it (no transition restart). `weather_set` forces a kind
(0 duration = the profile default `min_ticks`; 0 transition = the
profile's `transition_ticks`). `weather_count_down` is the non-authority
local advance — transition/remaining wind down but never roll (the MP
client between server snaps). Reversing mid-transition (a set or roll
back to `prev` before the fade finished) swaps kind/prev and mirrors the
progress off the stored length, so the effects never pop.

`WeatherEffects weather_effects(state, dim)` smoothstep-lerps the
`prev`→`kind` profile rows over the transition; `has_weather = 0`
dimensions always get the CLEAR row.

`WeatherProfile` columns (one row per `WeatherKind`; ids are wire/disk
stable — never renumber):

| field | consumer |
|---|---|
| `name` | `/weather`, `REPGAME_WEATHER`, dumps |
| `arrive_msg` | chat line when this kind arrives (e.g. "Weather is now overcast.") |
| `roll_weight` | `weather_tick` next-kind roll |
| `min_ticks`/`max_ticks`/`transition_ticks` | durations in UPS ticks (`UPS_RATE`) |
| `cloud_cover` | `sky_glsl` sky4 cloud threshold + grey veil |
| `sky_desaturate`/`sky_brightness` | `u_SkyGrade` (sky_resolve + shader grade) |
| `sun_visibility` | `u_SunParams.z`: sun disc/glow, moon, stars |
| `daylight_scale` | `render_daylight` — render only; mob light is unchanged |
| `fog_range_scale`/`fog_max_frac` | `weather_fog_band` in `World::draw` — fog band width/cap |

Adding a kind = one table row + `WeatherKind` id (append, never renumber)
+ `weather_kind_from_name` entry **plus a `NET_PROTOCOL_VERSION` bump** —
an older peer rejects an unknown kind in the WEATHER deserialize, so a new
kind must not cross a mixed-version session. The `/weather` usage
strings, ImGui combo and tab-complete all build from
`weather_kinds_list()`/the profile table, so no string edits are needed.
Adding an effect = a column on `WeatherProfile`/`WeatherEffects` plus one
consumer.

Rows today: CLEAR (weight 3, 10–30 min, 60 s transition; clear sky,
fog_max_frac 0.38 = the legacy band), OVERCAST (weight 1, 5–15 min;
cloud 0.85, desaturate 0.7, brightness 0.65, sun 0.1, daylight 0.7,
fog range ×2 capped at 70% of render distance), and CLOUDY (weight 2,
8–20 min; cloud 0.45, desaturate 0.25, brightness 0.9, sun 0.7,
daylight 0.9, fog range ×1.2 capped at 45%).

## Procedural sky

`sky_resolve(world_time, alpha, dim, fx)` produces `SkyParams` once per
frame in `game_render.cpp` (both the flat and VR `World::draw` calls
share it). The sun rises along +x with a small z tilt, the moon sits
opposite, and a NIGHT/DAWN/DAY/DUSK key palette blends by sun elevation
(dawn vs dusk picked by the sun's x sign). The horizon is directional:
each key carries `horizon` (sun side) and `horizon_away` (anti-sun side —
dusky blue-violet at twilight, equal to `horizon` for DAY/NIGHT so noon
and midnight stay azimuth-uniform). Weather desaturates/dims the
result and hides the sun/moon/stars. `fog_color` is the horizon-weighted
azimuth average — already darkened for time of day and tinted by the overcast
veil (`veil_grey * skylight` mixed by `cloud_cover*0.45`, kept in sync
with the shader constants in `sky_glsl.hpp`).

`sky_color(dir, clouds)` in `sky_glsl.hpp` does, per fragment: elevation
gradient (`sky_horizon_at(dir)` blends `u_SkyHorizon`/`u_SkyHorizonAway`
by azimuth — the warm side concentrates within ~±60-90° of the sun and
the zenith takes over faster there, so the band hugs the horizon), low
sun scatter toward the sun, disc + glow, moon, stars
(highp `end_sky_cube_uv` hash — the same convention as
`docs/rendering.md`), an interim cloud layer sampled from the `sky4`
texture atlas's layer 0 with the seam-safe `textureGrad` equirect UV
(threshold lowered by `u_CloudCover`, sun-tinted, scaled by a sky-light
factor so night clouds stay dark), an overcast grey veil (∝ cloud_cover,
same sky-light dim), and the desaturate/brightness grade. Below-horizon
directions haze out over ~0.08 of `-dir.y`. The procedural sky skips the
`u_Daylight` multiply (it carries its own darkening) and skips
`fog_blend_color *= daylight` in `world_draw.cpp`.

The cloud layer is **interim** — a 2D reuse of `sky4` until real 3D
clouds replace it.

Distant terrain fades toward the matching directional sky: where the
procedural dome is active the fog blend target is `sky_fog_color(dir)`
(same formula as `SkyParams::fog_color` but evaluated at the fragment's
azimuth — `fog_color`/`u_SkyAvgColor` remains the fallback and the
non-procedural target). `sky_apply_uniforms` uploads the set both
fragment shaders read:
`u_SkyStyle`, `u_SunDir`, `u_MoonDir`, `u_SkyZenith`/`u_SkyHorizon`/
`u_SkyGround`, `u_SunColor`, `u_SunParams`, `u_StarAlpha`, `u_CloudCover`,
`u_SkyGrade`, plus `u_FogColor`.

Separately, `SkyParams.sky_light_tint` (u_SkyLightTint) tints the
**sky-light channel** that lights terrain/mobs — the `SkyKey.light`
column blended like the rest of the palette, normalised to Rec.709
luminance 1 so only hue changes, never brightness. Weather desaturation
(`sky_desaturate`) pulls it toward neutral; non-procedural styles get
exactly `vec3(1)`. It multiplies the skylight channel alongside
`u_Daylight` in `chunk_fragment.glsl` and `object_fragment.glsl`
(everything routed through `world_apply_frame_env`), so daylight stays
warm at dawn/dusk, cool blue at night, near-neutral at noon. The ImGui
"Sky / Weather" section's **Sunlight tint** slider (0–2,
`sky_light_tint_strength`, applied in `game_render` after
`sky_resolve`) dials the hue strength — 0 disables it entirely.

## Per-dimension style

`dimension_profile.hpp` carries `sky_style` (`SKY_PROCEDURAL` = the dome
above, `SKY_END_NOISE`, `SKY_FOG_VOID`) and `has_weather`; both shaders
and `SkyBox::get_avg_color`/`World::draw` switch on `u_SkyStyle`
(`u_EndSky` is gone). See `docs/dimensions.md`.

## Authority & sync (protocol v30)

- Server (`ServerLogic`) owns `WeatherState` + rng and ticks it lazily
  off the world clock (`advanceWeatherTicks` — one `weather_tick` per
  elapsed world-time tick while clients are connected, frozen when
  empty, like `worldTimeNow`). It persists in `world.dat` behind the
  int64 (u8 kind, u8 prev, u32 transition_elapsed, u32 remaining,
  u32 rng, u32 transition_ticks — legacy 8-byte and v29 22-byte files
  read as CLEAR defaults / the profile fade length).
- `WEATHER` (both directions): server→client snaps the full state on
  connect (after `WORLD_TIME`), on every rollover, and piggybacked on
  each periodic world-time broadcast. Client→server is a set request —
  `kind`, `remaining` and the requested `transition_ticks` are used
  (clamped to the profile's fade; `/weather` in MP).
- Arrive messages: every client chats the arriving kind's `arrive_msg`
  on a real kind change — SP when `weather_tick` rolls or `/weather`
  sets one, MP when a snap differs from the client's kind (the join
  snap is silent). `/weather` for the current kind answers
  "Weather is already <name>." and `query` reports the kind plus the time
  left in friendly terms.
- Client: singleplayer is its own authority (`weather_tick` in
  `advance_clocks`, rng seeded from world time); a connected client only
  `weather_count_down`s between snaps. SP persists the state in
  `player.dat` (`weather_kind`/`weather_prev`/`weather_transition`/
  `weather_remaining`/`weather_transition_ticks` keys; absent = CLEAR,
  rolls on first tick).
- `REPGAME_WEATHER=<clear|overcast|cloudy>` forces+freezes that kind on the
  client (overrides server snaps every tick); capture mode pins CLEAR.

## Commands & debugging

- Reversing a set mid-transition (`/weather overcast` then `/weather
  clear` before it finishes) mirrors the transition instead of popping
  — `weather_begin_transition` swaps kind/prev and complements the
  elapsed progress, so effects stay continuous.
- `/weather <clear|overcast|cloudy> [seconds]` — SP applies `weather_set`; MP
  sends the set request and waits for the broadcast. `/weather query`
  (or bare `/weather`) reports kind + seconds left.
- Script/mp-test verb: `weather <kind> [seconds]`
  (`dbgcmd::set_weather`); mp-test state dumps carry `"weather":"<kind>"`.
- ImGui debug overlay has a "Sky / Weather" section: kind combo +
  transition scrub (singleplayer), a **Sunlight tint** strength slider
  (0–2, always live — controls how much `sky_light_tint` hue reaches
  terrain/mobs), and sun/palette override sliders.
- `REPGAME_WEATHER` — see above.

## Future hooks

- Per-biome weather: blend `WeatherEffects` (not kinds) by biome weight
  before `sky_resolve`/`weather_fog_band` — every consumer already reads
  only the blended struct.
- `daylight_scale` currently affects rendering only; mob light/AI
  reactions can read `weather_effects` when they grow weather behavior.
