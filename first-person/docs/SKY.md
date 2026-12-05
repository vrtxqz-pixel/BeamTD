# Time of day (Pause > Sky)

v75. The player sets the hour, where the sun stands and the scene's brightness; the game draws a
sky to match and lights the level from it. Off puts the level's own sky and light back.

## What the player sees

**Pause > Sky** opens a panel at the side of the screen, with no blur, so the level behind it shows
each change as it is made:

| Row | Range | Meaning |
|---|---|---|
| Custom sky | On / Off | Off: the level's own sky and light. Moving any slider switches it on. |
| Time of day | 00:00 - 23:59 | The sun rises at 06:00 and sets at 18:00 (an equinox day). Nights are moonless and pitch black as in real life (v92: starlight 1/80000 of the sun's light, a faint airglow, and the engine's constant ambient floor taken out at night by the shader fix `DARK`); only lamps light the land. v91 had a dim moon (1/400 of the sun's sky, 1/80 of its light). |
| Sun direction | 0 - 359 degrees | The compass direction of the noon sun (0 = the level's +Z). It rises a quarter turn to its left, sets a quarter turn to its right. |
| Sun height | 5 - 90 degrees | How high the noon sun climbs: low for long shadows all day, 90 overhead. At night the sun still goes at least 20 degrees under (v91), so a low setting no longer keeps the whole night in twilight. |
| Brightness | 25 - 200 % | The auto exposure's target; above 100 % it also lets the night brighten further. |
| Rain (v95) | 0 - 100 % | Rain: streaks round the player, splashes where they land, drops on the screen, the ground wet and darker with puddles that mirror the sky, a grey cloud deck. Wet ground grips less (78 % of dry), puddles less again at speed. Works with Custom sky on or off (off: the level's own sun under the clouds); moving it does not switch Custom sky on. |
| Fog (v95) | 0 - 100 % | Grey mist: at 100 % everything is hidden by about 143 m, and the map draws nothing farther (cheaper). Rain alone brings some mist (30 % of the rain's). |

The panel's title is SKY & WEATHER since v95 (the pause menu's button is still Sky). The weather is
`native/weather.h` (the state, the wet ground and puddles, the tyres' grip) and `native/rain_gl.h`
(the drawing); docs/BEAMNG-MAP.md "v95: rain and fog" has the detail.

Buttons: Sunrise (06:20), Noon, Sunset (17:40), Night (23:00), **Level's sun** (the hour and
heading, and the least height, that put the sun where the level's own is), Back. The setting is
saved in the registry (`options.fp.sky.*`, v95's `options.fp.weather.rain` / `.fog`) and holds in
every level until Custom sky is off (the weather until its sliders go back to 0). It is local: in
multiplayer each player sees their own sky.

## How it works

Three files, included by `native/fp_shim.cpp`:

- `native/daylight.h` (engine independent): the sun's direction for the hour, heading and height;
  single scattering in a Rayleigh + Mie atmosphere with an ozone layer (10 - 40 km) for the sky's
  colour, the sun's light through the air for the light's colour, the sky averaged over the upper
  hemisphere for the sky light, the sky 6 degrees up round the compass (a geometric mean, so dusk's
  glow on one side does not tint all of it) for the fog colour; sun and moon discs, stars; the
  hand-over from sun to moon at dusk. `skyGlsl()` is the same function as a fragment shader.
- `native/daylight_gl.h`: renders that shader into an RGBA16F cubemap of our own (256 px faces, all
  mips, in world directions), only when the setting changes (at most 5 times a second while a
  slider moves), saving and restoring every GL state it touches. A GPU that cannot render to
  RGBA16F (no `EXT_color_buffer_half_float`) or compile the shader gets the same sky computed on the
  CPU: 32 px faces with their mips, uploaded as half floats (about 15 ms on the desktop; twice a
  second at most while dragging).
- `native/daylight_glue.h`: every frame at the swap, writes the light into the level's environment
  and puts our cubemap in the engine's `SkyRenderer`, which then draws it as the sky, fogs its
  horizon and reflects it (`Es2Scene` too, so Graphics VeryLow follows).

The environment is a 33-float block in `SceneData` (`+0x138` on 64-bit, `+0x9c` on 32-bit) that
`readSceneHeader` fills and `SkyRenderer::load` completes from the level's cubemap. Read every frame:

| Floats | Meaning | Written |
|---|---|---|
| 4 | sky rotation (the cubemap turns by rot + pi about +Y) | -pi: ours is in world directions |
| 5-7 | the sun's light colour (`SkyRenderer::load`: the cubemap's brightest texel's colour) | the light (sun or moon) |
| 8-10 | towards the sun: lighting and shadows | the sun, or the moon at night |
| 11-13 | the sky (ambient) light (`SkyRenderer::load`: the cubemap's average) | the sky light |
| 17 | volumetric light (god rays) scale | lower at a low sun and at night |
| 19-21 | exposure min, max, target | 1, 5 (4 at night) x Brightness above 100 %, Brightness |
| 22-24 | fog colour (the `SkyRenderer` keeps a copy for the sky's own fog) | the horizon colour |

5-7 and 11-13 were measured in the harness (`sky set 5 1 0 0` lights sunlit walls red; `sky set 11
1 0 0` tints the shade): an earlier note had them the other way round. Only these floats are
written and put back, so anything else that changes the environment keeps its say.

Level changes: `readSceneHeader` (only for App's own `SceneData`; `tdMain`'s tool reads are not
ours) marks a load in progress, and the frames until `SkyRenderer::load` leave the block alone. The
load hook gives the engine the level's own texture back to delete, never ours; the next frame keeps
the new level's values as the ones Off restores and writes ours over them.

Calibrated against the engine's own day sky (`data/env/day.dds`, sun 55 degrees up): at noon our
light is 0.72 0.66 0.57 (the engine's 0.72 0.69 0.63), sky light 0.26 0.45 0.78 (0.35 0.47 0.72),
zenith 0.21 0.41 0.84 (0.21 0.41 0.86), the sun's disc 2 degrees across as the engine's, its glow
within a few tenths of it. "Level's sun" on a day level looks like the level itself.

## Tests

- `tools/test_daylight.cpp` (`make test`): the sun's path, "Level's sun" giving back 108 level suns,
  noon near the engine's values, sunset red, the blue zenith at dusk, moonlight, the hand-over
  without a jump, cubemap face directions, the star density, no NaN over 1,500 settings.
- `tools/test_daylight_gl.cpp` (`make test`, Mesa): the shader against the C++ model through GL's
  own cube lookup (worst 0.2 %), the sun's and moon's discs where the light comes from, the mips,
  the CPU path (1.1 %), every GL state put back.
- `tools/test_hud.lua`: the panel's rows and values, a drag on the time slider, the presets,
  Level's sun, the switch, Back, the setting applied at a level's start, no button without the shim.
- `tools/harness/rh_sky.py` (`make render-test`, the real x86_64 engine): our cubemap in the
  `SkyRenderer`, the light from the setting's sun, its disc 0.03 degrees from the light, a frame
  looking along the light with the sun in its middle, a red sunset, a dark blue night lit by the
  moon, nothing rendered again for a setting that stays, Level's sun, Off restoring all 33 floats
  and the level's cubemap, a level loaded with the sky on, the CPU path against the GPU's sky, and
  the panel played with a finger (Pause, Sky, a drag on the time slider, Sunset, Back).
  Harness commands (`fp_debug_mod`): `sky on [hours heading height brightness]`, `sky off`,
  `sky cpu 0|1`, `sky stat`, `sky level`, `sky match`, `sky dump file [level size]` (a cubemap's
  faces as floats), `sky view heading pitch` (the camera), `sky env`, `sky set i v...`.

## Limits

- One fog colour: the engine fogs every direction alike, so at dusk the horizon away from the sun
  takes the warm fog too.
- Stars are texels of a 256 px cubemap: soft points on a phone's screen, kept faint.
- The sun's path is an equinox day: it always rises at 06:00 and sets at 18:00.
- The engine's own volumetric light is drawn towards the light, as before.
- Not yet run on a phone; GPU cost there is unmeasured (the desktop's software renderer takes
  about 75 ms per cubemap, a phone's GPU should take a few).

## Status (v75, 2026-11-29)

Draft release `FIRSTPERSON_BETA75`: `Breakdown-zylxdev-FirstPerson-v75.apk`, 101,811,557 bytes,
sha256 `fe6ce1401a5843fae80505cc11cd7c2a0cb1f5eb7ab6220f1713e1b0b3f39a2c`, v1 + v2 signatures with
the v71-v74 key (cert 7e519bac...92dccb: installs over v74), `zipalign -c -p 4` ok. Against v74:
the four shims and `ui/hud.lua` changed, `ui/sky.lua` added, the other 462 entries identical (the
bundled Russian Town Winter, the three cars and the hand image are v74's).

`make -i test APK_DIR=<the v71 APK through tools/v42_from_build.py> SB_CAR=hatch.sbc`: every check
passes, rh_sky's included, and unlike v72-v74 also rh_upscale and rh_shadows. Their failures were
the harness, not Mesa (`docs/SOFTBODY-HANDOFF.md`, environment recipe): with the HUD in APK_DIR's
assets every shadow run was On, so the old check compared three On runs (493-515 texels where the
body lands, run to run) and failed by chance, v74's shim as often as v75's. With the mode set
through the registry, three runs each with v74's and v75's shim agree: Off keeps the shadow (407 ->
407 texels, no batches), On and Smooth move it (407 -> 91). Not yet run on a phone.
