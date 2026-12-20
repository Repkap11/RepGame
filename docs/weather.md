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
extends it (no transition restart). Natural rolls never move directly
between a precipitating kind (rain/thunderstorm) and clear/cloudy —
such a pick is replaced by OVERCAST so rain is always bracketed by
overcast (`weather_set`/commands are unrestricted). `weather_set` forces a kind
(0 duration = the profile default `min_ticks`; 0 transition = the
profile's `transition_ticks`). `weather_count_down` is the non-authority
local advance — transition/remaining wind down but never roll (the MP
client between server snaps). Sleeping through the night also clears
weather: a successful `repgame_try_sleep` on a wet kind
(`weather_kind_is_wet`) asks for CLEAR — in MP via `send_weather` (the
server broadcasts the arrive line), in SP directly; a refused sleep
leaves weather alone. Reversing mid-transition (a set or roll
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
| `arrive_msg` | chat line when `/weather` changes to this kind (e.g. "Weather is now overcast."); natural rolls are silent |
| `roll_weight` | `weather_tick` next-kind roll |
| `min_ticks`/`max_ticks`/`transition_ticks` | durations in UPS ticks (`UPS_RATE`) |
| `cloud_cover` | `sky_glsl` cloud-plane coverage threshold + grey veil |
| `sky_desaturate`/`sky_brightness` | `u_SkyGrade` (sky_resolve + shader grade) |
| `sun_visibility` | `u_SunParams.z`: sun disc/glow, moon, stars |
| `daylight_scale` | `render_daylight` — render only; mob light is unchanged |
| `fog_range_scale`/`fog_max_frac` | `weather_fog_band` in `World::draw` — fog band width/cap |
| `precipitation` | `Precipitation` drop density — drawn fraction is strength^`PRECIP_DENSITY_EXP` of `PRECIP_DROPS_PER_COLUMN` — + rain audio gain (linear in strength) |
| `mob_daylight_scale` | undead daylight-burn check (`MobTickInput`) — 0 = safe in rain |
| `thunder` | `weather_lightning_*` storm activity (0..1); `u_CloudStorm` (closes + darkens the cloud deck) |
| `wind` | `sky_resolve` → `u_CloudWind`: calm→storm cloud drift crossfade (0..1) + wind ambience gain |

Adding a kind = one table row + `WeatherKind` id (append, never renumber)
+ `weather_kind_from_name` entry **plus a `NET_PROTOCOL_VERSION` bump** —
an older peer rejects an unknown kind in the WEATHER deserialize, so a new
kind must not cross a mixed-version session. The `/weather` usage
strings, ImGui combo and tab-complete all build from
`weather_kinds_list()`/the profile table, so no string edits are needed.
Adding an effect = a column on `WeatherProfile`/`WeatherEffects` plus one
consumer.

Rows today: CLEAR (weight 6, 10–30 min, 60 s transition; clear sky,
fog_max_frac 0.38 = the legacy band), CLOUDY (weight 4, 8–20 min;
cloud 0.45, desaturate 0.25, brightness 0.9, sun 0.7, daylight 0.9,
fog range ×1.2 capped at 45%), OVERCAST (weight 2, 5–15 min;
cloud 0.85, desaturate 0.7, brightness 0.65, sun 0.1, daylight 0.7,
fog range ×2 capped at 70% of render distance), RAIN (weight 2,
4–10 min; cloud 0.95, desaturate 0.75, brightness 0.5, sun 0,
daylight 0.6, fog range ×2.5 capped at 75%, precipitation 0.6,
mob_daylight_scale 0), THUNDERSTORM (weight 1, 3–8 min; cloud 1.0,
desaturate 0.8, brightness 0.4, sun 0, daylight 0.5, fog range ×2.8
capped at 80%, precipitation 1, mob_daylight_scale 0, thunder 1).
`wind` (cloud drift, see "Clouds" below) rises clear 0 < cloudy 0.2 <
overcast 0.35 < rain 0.7 < thunderstorm 1.

`mob_daylight_scale` scales the daylight factor in the undead-burn
check (`mobs_ai.cpp`) — rain/thunderstorm set it to 0 so zombies and
skeletons stop burning during a storm. It does not change render
light (that's `daylight_scale`) or the night spawner.

## Lightning flashes & thunder

The strike schedule is a pure function of the world clock
(`weather_lightning_at`/`weather_lightning_flash` in weather.cpp):
time is bucketed into ~1.5 s buckets, a per-bucket hash picks whether a
strike lands (probability ∝ `thunder`, ~every 6–15 s at thunder 1,
never at 0) and at which tick in the bucket plus a flicker variant and
one per-strike distance. All clients agree without sync.
`weather_lightning_flash` gives the 0..1 envelope (sharp attack, ~0.25 s
decay, a second flicker on half the variants) scaled by
`weather_lightning_flash_peak(distance)` — `sky_resolve` lerps
zenith/horizon/fog toward cool white and `render_daylight` adds it
(clamped). On a strike tick `game_tick` queues a thunder SFX whose
delay is `weather_lightning_thunder_delay_s` (linear in
distance, 0.1–2 s), gain is `weather_lightning_thunder_gain` (inverse-distance)
and clip is `weather_lightning_thunder_sfx` —
`weather_thunder_near`/`_mid`/`_far` — the same distance that dims the
flash, so near strikes flash bright and rumble soon/loud, far ones
faint and late.
Strikes are sky-only: no ground damage, no lightning bolt geometry.

## Precipitation & snow

`Precipitation` (`include/common/precipitation.hpp`,
`src/common/precipitation.cpp`, `src/shaders/precip_*.glsl`), owned by
`World` and drawn in `World::draw` after the translucent pass (alpha
blend, depth-test on, depth-write off; on MEDIUM+ it blends into the
colour AND sky-colour attachments with reflection/fog masked — the fog
composite mixes colour toward the sky layer by the fog factor (1 over
open sky), so a colour-only drop vanished against the sky; painting
both layers yields drop-over-fogged-scene, matching LOW — skipped
underwater and never runs in the reflection pass). A
48×48-column grid (12 drops/cell) around the camera is animated entirely
in the vertex shader on `u_Time`: drops are world-anchored in Y and
wrap through a 48-block window centred on the camera (with short end
fades so wrapped drops don't pop); rain streaks are Y-billboarded,
snowflakes fully camera-facing; the uploaded alive-drop fraction
is `precipitation`^`PRECIP_DENSITY_EXP` so the field fades with
transitions and rain (0.6) draws ~28% density while a thunderstorm (1.0)
draws the full grid.

A CPU-side 64×64 `u_OccMap` centred on the camera column (refreshed 256
columns/frame; on recentre the old texels are remapped by
`precip_remap_map` — XZ shift plus blocker re-encode against the new
window base — and the newly exposed strips are encoded synchronously so
rain/dry never flickers in while moving; the rolling scan cursor keeps
refreshing the rest) encodes per
column in an RGBA8 texture: r = the highest rain-blocking y (first
`collides_with_player` or fluid block scanning down — plants/torch-likes
fall through, unloaded cells read open), g = the snow factor, b = the
dry factor, a unused. The shader kills drops below the blocker, so it
stays dry under roofs, trees and caves.

Snow is not a kind — it's how precipitation falls in cold columns
(`precip_snow_factor`): overworld `smoothstep(45, 65, top_y)` (the
legacy mountain-cap band), repheim `smoothstep` around `SNOW_LINE`
(rep-frame y) OR cold biome `map_gen_biome < 0.22` with a soft edge;
other bands never precipitate. Per drop `hash < snow` picks a slow
swaying flake over a fast tilted streak. Repheim desert columns add a
dry factor (`precip_dry_factor` = `smoothstep(0.635, 0.695, map_gen_biome)` ×
`smoothstep(0.685, 0.625, map_gen_weird)` — built from the two fields
mg_desert multiplies, the ramp runs mostly outside the desert edge
(`PRECIP_DESERT_FADE_OUT`) and finishes just inside (`PRECIP_DESERT_FADE_IN`;
the 0.68/0.64 edge constants must track mg_desert's thresholds): rain thins
across the border band, is light (~16%) at the edge, and the desert
interior is fully dry,
0 everywhere else): a rain drop on a dry column dies on an independent
per-drop hash — flakes are untouched, so a cold desert still snows. The
CPU side exposes the same tests for gameplay ticks: `precip_open_to_sky`
(a 64-cell blocker scan above a cell) and `precip_rain_falls_at`
(precipitating weather + not-snow + not-dry + open sky) drive cauldron
rain-filling and water freezing — see docs/fluids.md "Weather ticks".
Rain audio gain scales by `(1 - snow)` × `(1 - dry)` at the camera
column (snow and desert air are silent) × 0.3 when the head is under a
roof per the same map; wind ambience rides the `wind` column —
docs/audio.md.

## Procedural sky

`sky_resolve(world_time, alpha, dim, fx)` produces `SkyParams` once per
frame in `game_render.cpp` (both the flat and VR `World::draw` calls
share it). Sun, moon and stars all ride a celestial sphere tilted to
latitude 45° (`sky_equatorial` — celestial pole 45° above the
northern/-z horizon). The sun sits on the equator (declination 0, hour
angle `ang`): rises due east, transits due south at 45° at noon, sets
due west. The moon is exactly opposite the sun on the same track
(`moon_dir = -sun_dir`): rises due east at sunset, transits due south at
45° at midnight, sets due west at sunrise. A NIGHT/DAWN/DAY/DUSK
key palette blends by `sun_height`
(the time-of-day height `sin(ang)`, `u_SunHeight` in the shader — not the
geometric `sun_dir.y`, which tops out at sin 45°; keying the weights,
star gates and sky-light factor on it keeps twilight in sync with
`light_daylight_factor`'s terrain light; dawn vs dusk picked by the
sun's x sign). The horizon is directional:
each key carries `horizon` (sun side) and `horizon_away` (anti-sun side —
dusky blue-violet at twilight, equal to `horizon` for DAY/NIGHT so noon
and midnight stay azimuth-uniform). Weather desaturates/dims the
result and hides the sun/moon/stars. `fog_color` is the horizon-weighted
azimuth average — already darkened for time of day and tinted by the overcast
veil (`veil_grey * skylight` mixed by `cloud_cover*0.45`, kept in sync
with the shader constants in `sky_glsl.hpp`).

`sky_color(dir, clouds)` in `sky_glsl.hpp` does, per fragment: elevation
gradient (`sky_horizon_at(dir)` blends `u_SkyHorizon`/`u_SkyHorizonAway`
by azimuth — the warm side concentrates within ~±45-70° of the sun and
on the sun side the gradient is measured from the sun's elevation
(`sun_h`, faded out as the DAY key takes over) so the warm band rises
with the sun, plus a broad `twilight_glow` lobe of `u_SkyHorizon`
around the sun gated by `low_sun` — sunset colour surrounds the disc
rather than only lining the horizon), low sun scatter toward the sun,
disc + glow, the moon, stars
(see below), the 2D cloud plane (see "Clouds" below — scaled by a
sky-light factor so night clouds stay dark; its `SKY_LIGHT_LO..HI` ramp
follows the palette's twilight→night handoff, so clouds stay lit while
the dusk/dawn dome is bright), an overcast grey veil (∝ cloud_cover,
same sky-light dim), and the desaturate/brightness grade. Below-horizon
directions haze out over ~0.08 of `-dir.y`. The procedural sky skips the
`u_Daylight` multiply (it carries its own darkening) and skips
`fog_blend_color *= daylight` in `world_draw.cpp`.

The moon runs an 8-day phase cycle resolved on the CPU from the synced
world clock (`sky_moon_phase`, continuous in `alpha` so it never pops at
a day boundary; midnight of day 0 is full, day 4 is new). The shader
builds a disc-local frame locked to the celestial pole
(`moon_right = normalize(cross(u_MoonDir, u_SkyPole))` — west at the
meridian, so waxing phases light the west limb / viewer's right and the
east-sea maria land on the right like Mare Crisium), shades a sphere
normal against the phase's
terminator (`u_MoonParams.x`), and darkens the surface with a
`MOON_SPOTS` const table of soft circles — two maria seas built from
overlapping circles (silhouette is their union, tone a smooth weighted
blend so overlaps show no steps) plus rimmed craters. Spot centres are
lifted onto the sphere and sized by chord distance on its surface, so
spots foreshorten toward the limb. The unlit side is lifted by
`MOON_EARTHSHINE`. The halo scales
by illumination (`u_MoonParams.y`) so it dies at new moon, stars are
occluded by `moon_mask` (none shine through the dark limb), and a faint
22deg ring appears only under thin cloud (gated to peak around CLOUDY
and fade by overcast, drawn under the cloud layer).

### Clouds

The cloud layer is a tiling noise texture, `bitmaps/sky_clouds.png`
(512², generated by `tools/gen_cloud_texture.py`: R = large shapes,
G = detail, B = a very low-frequency "bank" field; FFT band-limited so
every channel tiles), projected onto a curved virtual plane:
`p = dir.xz / (dir.y + SKY_CLOUD_CURVE) * SKY_CLOUD_SCALE`. Clouds
foreshorten toward the horizon and pass straight overhead with no seam
or pole pinch; `textureGrad` with the plane's screen derivatives keeps
the far field mip-filtered, and the layer fades out over
`dir.y` 0.02..0.12 into the haze.

`sky_cloud_noise` mixes the three layers (base + detail at
`SKY_CLOUD_DETAIL_SCALE` + bank at `SKY_CLOUD_BANK_SCALE` shifting the
threshold regionally — its ~10-tile period spans the whole visible sky,
splitting it into clearer and cloudier regions; its weight fades as cover
saturates so rain/storm decks stay solid). Each layer scrolls at its own offset, so shapes
deform and cloud fields thicken/thin while they drift.
`u_CloudCover` sets coverage (`thr = mix(0.62, 0.08, smoothstep(0, 1,
cover))` — falls fastest near full cover): CLEAR is scattered puffs,
CLOUDY broken, OVERCAST/RAIN/THUNDERSTORM a thick deck. A `deck` factor
(0 through cloudy, 1 from overcast) moves the noise from coverage to
shading: the detail layer's coverage weight fades (0.22 → 0.06) so thick
decks aren't speckled with small holes, and its fetch is blurred (4x
footprint, dropping the finest octaves). A separate `shade` factor (a
~0.3 hint by CLOUDY, full from OVERCAST — a gradual transition; CLEAR
shades by plain density) mottles the clouds with soft darker/lighter
patches from the detail layer, and keeps thickness building past full
coverage so the large shapes still shade darker cores and lighter thin
areas. THUNDERSTORM goes past that: `u_CloudStorm` (the weather `thunder`
column, so it blends through transitions) forces density to 1 — no blue
gaps, the bank field's clear regions switched off — runs the deck down
into the horizon haze, and darkens it a further 0.6x. Shading:
sun-tinted white, greyer where thick and as cover rises, slate grey for
storms, a silver lining near the sun, and the directional twilight
horizon colour (`sky_horizon_at`) at low sun so dawn/dusk decks glow.

Motion is `sky_cloud_offsets(world_time, alpha)` in `sky.cpp`, a pure
function of the synced world clock (like the lightning schedule): every
client draws the same clouds, captures stay deterministic, and `/time
set` jumps them. Each wind set moves as one rigid deck: a shared mean
drift plus a shared heading wobble, applied to every layer in its own
texture space (scaled by the detail/bank scales), with small integer
nudges on detail and bank so shapes and clear/cloudy regions evolve
slowly (well under a base tile per in-game day relative to the deck)
instead of churning. Per layer, `fract(V*u + scale*B*(sin 2πk1u,
sin 2πk2u))` over `SKY_CLOUD_PERIOD_TICKS` (8 in-game days, long enough
for the 0.1x bank space to have integer V; `u` from a long modulo so
large clocks keep float precision). V and k are integers, so the wrap
never pops, and the wobble veers the heading without reversing it
(`2π·|B|·k < |V|`). `test_sky` checks purity, periodicity, tick
continuity, no reversal, deck rigidity and storm > calm. There are two
decks — calm (~6 base tiles/day) and storm (~3.5x faster) — crossfaded in
the shader by the weather `wind` column (`u_CloudWind`), so a speed
change never jumps: 3 texture fetches normally, 6 during a transition.
Uniforms: `u_CloudOffsetCalm`/
`u_CloudOffsetStorm` (base xy, detail zw), `u_CloudBank` (calm xy,
storm zw), `u_CloudWind`, `u_CloudStorm`.

Distant terrain fades toward the matching directional sky: where the
procedural dome is active the fog blend target is `sky_fog_color(dir)`
(same formula as `SkyParams::fog_color` but evaluated at the fragment's
azimuth — `fog_color`/`u_SkyAvgColor` remains the fallback and the
non-procedural target). `sky_apply_uniforms` uploads the set both
fragment shaders read:
`u_SkyStyle`, `u_SunDir`, `u_SunHeight`, `u_MoonDir`, `u_SkyZenith`/`u_SkyHorizon`/
`u_SkyGround`, `u_SunColor`, `u_SunParams`, `u_MoonParams`, `u_StarAlpha`,
`u_StarLimit`, `u_CloudCover`, `u_CloudOffsetCalm`/`u_CloudOffsetStorm`/
`u_CloudBank`/`u_CloudWind`/`u_CloudStorm`, `u_SkyGrade`, plus `u_FogColor`.

### Stars

The star layer is a hashed cube-face grid (`sky_star_cube_uv`, its own
dominant-axis helper so the cell key includes the face — the End sky's
`end_sky_cube_uv` is untouched) in the same tilted celestial frame as
the moon — `star_q` projects the view dir onto the rotating equatorial
axes (`u_StarAxisX`/`u_StarAxisY`, hour angle shared with the moon) and
the fixed pole (`u_SkyPole`, 45° above the northern horizon), so stars
wheel around the pole through the night and the moon sits at the fixed
frame coordinate (1, 0, 0) (the sun at (-1, 0, 0)) — both locked to the
star field. Cells are `SKY_STAR_HALF` per half-edge;
each cell's `(face, ix, iy)` feeds a highp-uint hash (the
`chunk_fragment` dither idiom — all hash vars highp). Presence scales by
`pow(1+u²+v², -1.5)` to cancel the cube-corner solid-angle crowding, the
star jitters within its cell, and the dot is a Gaussian in direction
space with σ from `fwidth(dir)` so every star stays an antialiased 1-2px
dot at any FOV/resolution.

Each star draws a magnitude `m = pow(h, 0.4)` (faint stars dominate,
~5% bright), intensity `1.3·exp2(-3.5m)`, and a luminance-normalised
colour: blue-white ↔ warm white for most, with ~30% of the dim band
(m>0.55) going orange or red. Visibility is per-star against
`u_StarLimit`, which `sky_resolve` computes as a twilight ramp
(`sun_height` -0.12 → -0.65, a smoothstep raised to 1.5 so nothing shows
before ~-10° elevation and the full field only once the sky palette is
NIGHT — lifts the limit from -0.02 to 1) minus a
moonlight washout term — so dim stars appear later at dusk, drop out
first before sunrise, and a high full moon hides the faint (and all the
red/orange) stars. The shader lowers the limit locally for moon-disc
glare and horizon extinction; `u_StarAlpha` is only the weather/day
gate (cloud cover + the last twilight sliver), and the moon disc still
occludes via `moon_mask`.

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

## Authority & sync (protocol v32)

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
- Arrive messages: natural rolls are silent — `arrive_msg` only chats
  on a `/weather` change. SP chats it locally in `dbgcmd::set_weather`;
  MP has the server broadcast it as an INFO chat line to every client
  when a `/weather` request changes the kind (the WEATHER snap itself
  never chats). `/weather` for the current kind answers
  "Weather is already <name>." and `query` reports the kind plus the time
  left in friendly terms.
- Client: singleplayer is its own authority (`weather_tick` in
  `advance_clocks`, rng seeded from world time); a connected client only
  `weather_count_down`s between snaps. SP persists the state in
  `player.dat` (`weather_kind`/`weather_prev`/`weather_transition`/
  `weather_remaining`/`weather_transition_ticks` keys; absent = CLEAR,
  rolls on first tick).
- `REPGAME_WEATHER=<clear|cloudy|overcast|rain|thunderstorm>`
  forces+freezes that kind on the client (overrides server snaps every
  tick); capture mode pins CLEAR.

## Commands & debugging

- Reversing a set mid-transition (`/weather overcast` then `/weather
  clear` before it finishes) mirrors the transition instead of popping
  — `weather_begin_transition` swaps kind/prev and complements the
  elapsed progress, so effects stay continuous.
- `/weather <clear|cloudy|overcast|rain|thunderstorm> [seconds]` — SP applies `weather_set`; MP
  sends the set request and waits for the broadcast. `/weather query`
  (or bare `/weather`) reports kind + seconds left.
- Script/mp-test verb: `weather <kind> [seconds]`
  (`dbgcmd::set_weather`); mp-test state dumps carry `"weather":"<kind>"`.
- ImGui debug overlay has a "Sky / Weather" section: kind combo +
  transition scrub (singleplayer), a **Sunlight tint** strength slider
  (0–2, always live — controls how much `sky_light_tint` hue reaches
  terrain/mobs), a **Moon phase** dial (-1 = auto from the world clock,
  0–1 pins `moon_phase` and recomputes the illumination),
  sun/palette override sliders, a precipitation
  override, a snow-factor override, and a **Flash** button that
  triggers a local lightning flash.
- `REPGAME_WEATHER` — see above.

## Future hooks

- Per-biome weather: blend `WeatherEffects` (not kinds) by biome weight
  before `sky_resolve`/`weather_fog_band` — every consumer already reads
  only the blended struct.
- Splash particles, lightning bolt geometry and ground strikes are
  not implemented — the flash/thunder are sky+audio only.
