<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:145c679c5d8adac4a104035bc087bccda17d23a0b6ba12580696a489b7dd7448 -->

# BeamTD soft-body cars: handoff (2026-11-29, v74; v76, v77, v89, v90, v91, v92, v93, v94, v95, v96, v97 and v98 below)

## v99: vehicle lights and durability (packaged; not phone-tested)

Based on the v98 phone test on Grid Map and Pepper Valley. Dedicated indicators now go fully dark between flashes, including with the headlights on. The Bolide’s right rear lens follows the right circuit. Up to 16 lights reach the ground pass so the headlights and brakes can share it with both banks of hazards. A crushed lamp mount can disable its bulb; its intact face, flare and ground light then disappear. The glass damage system remains separate.

Engine health now uses peak permanent beam distortion relative to the structure’s total beam length, with the previous 30 m allowance as a minimum. It no longer counts repeated movement of the same dent as fresh damage. Beam strengths, doors, tyres and collision are unchanged. In desktop wall tests at 60 km/h the Bolide retained 42% health and the K-Series 53%; both were disabled at 120 km/h. Neither broke beams during the alternating steering probe. The phone steering symptom still needs a retest.

Package: five cars reconverted with v98’s converter, two BeamNG maps rebuilt from source. Signed APK SHA-256: 73f4b783a3ec85513bc8404aab95fe6049be0a5c389925cf357c1b807af63e57. The 8 cm pole limit remains; in this toolchain the Bolide and Covet exceed it, and the Bolide backs away only 0.94 m in the wall-reverse check. The same failures reproduce on the v98 source.

<!-- /coderabbit-ai-generated:v1 -->

## v98: doors that open wide, the Civetta Bolide and the ETK K-Series, no spin-out (draft release FIRSTPERSON_BETA98, draft PR #26 stacked on #25)
- The user's v97 phone test (2026-12-06): FPS "good" (no numbers typed); the doors open "not enough" (BeamNG-like:
  unlatch in a hard hit and swing on the hinges); the car spins out; the steering wheel turns the wrong way; no
  brake lights; and a sport car from BeamNG's data: the Civetta Bolide (`super`, `350.pc`). A WIP session (commit
  a73299b, release FIRSTPERSON_BETA98_WIP) added the unlatch pop, three-point straps, the Bolide's pop-up hydros and
  limited-slip differential, the launch assist, brake lamps on BRAKE and a first K-Series steering wheel fix; this
  session finished it (docs/SOFTBODY.md "v98").
- Found and fixed: the hinge line. The Pessima's front doors, the D-Series' and the K-Series' hang on two door nodes
  each held in a cage of body nodes; v97 took the two body nodes used most, a line across the floor, so those doors'
  straps, their pop and the tests' door angles were about the wrong axis (an unlatched D-Series door swung 6 degrees,
  a flung K-Series door stopped at 42). `sb::hingeLine` / `hinge_line`: the side with fewer distinct nodes.
- The latch rule: the WIP's "pulled 9 %" could not tell a crash from a drop (the Bolide's 2.5 cm latch beam stretches
  22 % landing a 3 m drop, 11 % at 80 km/h into a wall; probes in the skin ZIP's `logs/first-person/v98/probe/`).
  Now below Low a latch also lets go once the body at the door's opening has bent 15 cm in all (`DoorWatch`,
  `kFrameBent`) and the door is pulled 4 % off its striker; with v97's `kLatchGive` (now 10 %) and BeamNG's point.
- Straps: the WIP's per-strap stiffness (then 120000 N/m and 2000 N s/m for 22.15 kg at the strap) stopped a door so
  hard that `sb unlatch 0 6` in the harness broke the Covet's right door window (rh_softbody's one FAIL; the desktop
  replays it at a 1/60 s frame), and a narrow door (the Pessima's rear) turned on past 78 degrees once softened. Now
  `door_stops` sizes the three beams together: the door held as a spring of `STRAP_W / far` rad/s (52.7 m/s over its
  far edge's distance from the hinge line) at damping ratio `STRAP_ZETA` 0.61, and from 78 degrees (`FENDER_DEG`) a
  second stop on the same nodes twice as quick (`FENDER_W`: BeamNG's fender; on the soft strap alone a Pessima rolled
  over at 100 km/h hung its doors at 87 degrees, the check's 85). All five cars: 73-74 degrees at 6 m/s, 75-78 at 12,
  76-80 at 24; windows whole at 6 m/s on the desktop and turned out at 6 m/s in a 60 Hz frame (`logs/first-person/v98/`
  `straps-*.txt`).
- Spin-out: the Bolide floored in a 60 km/h bend at a third of lock spun round even with the launch assist (coasting
  it held); `tractionThrottle` now also leaves the driven tyres only what their sideways slip leaves of the grip
  circle (`Car::wSide`); `testSpin` on every car (the tail within 7.3 degrees).
- The K-Series' steering wheel is modelled lying flat at its hub with an unrotated node: stood up by its
  baseRotation in the converter (the WIP only tilted its axis, and it orbited its hub).
- Thin poles: a third skin contact (a flat triangle sliding edge first onto a pole's corner): the Bolide into a 25 cm
  pole at 60 km/h 18 cm -> 3, the Covet's 7 -> 2. Left: into a 10 cm pole at 60 km/h the Bolide's wedge nose wraps the
  pole (a panel pinned in front of it, one past its side, a flat triangle between): 14 cm against the check's 8 cm,
  the one check that fails (test_softbody on super.sbc); the pole still stops the car in every run.
- Cars (`tools/beam_convert.py`, `--audio`): the Covet, Pessima, D-Series, Bolide (`--config 350.pc`) and K-Series
  (`--config kc6t_M.pc`), all re-converted; the APK bundles the five.
- Tests: the full suite 466 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves classes.dex aside; v97: 465), 33 min on 2 vCPUs, rh_softbody's doors run with both windows whole (skin ZIP `logs/first-person/v98/make-test.txt`). test_softbody on each of the five cars: all pass but the Bolide's 10 cm pole check above
  (skin ZIP `logs/first-person/v98/test-softbody-*.txt`). Door results: a 3 m drop, hard driving, a 15 km/h knock and a
  50 km/h wall crash open no door on any car; 80 km/h into a wall opens two doors on the Covet, Pessima (its front
  ones), Bolide (75-76 degrees) and K-Series, the D-Series' stay shut; flung doors as in "Straps".
- APK `Breakdown-zylxdev-FirstPerson-v98.apk` (271,256,687 bytes, sha256 `c820dcd4...7a7b06`, v97's certificate, v1 + v2,
  zipalign): against v97 the Bolide and K-Series added, the three cars, `cars.txt`, `hud.lua` and the four native
  libraries changed. Packaged as v97: `make apk-assets BUNDLED_MODS=<the v88 maps' .tdmod> HAND_PNG=<crosshair-hand.png>
  SOFTBODY_CARS="hatch.sbc pessima.sbc pickup.sbc super.sbc etkc.sbc"`, then `tools/package_apk.py base88.apk build
  build/apk_assets <out.apk>`.
- Nothing of v98 is phone-tested. The 60-70 FPS goal on the Adreno 740 at 2400 x 1080 is not measured.

## v97: doors that come open in a crash, as BeamNG's (draft release FIRSTPERSON_BETA97, draft PR #25 stacked on #24)
- The user's ask after v95 (2026-12-06): "I also want the doors can be opened when crash just like beamng does",
  and with v97: "make doors open in a crash just like BeamNG (they come unlatched in a hard hit and swing on their
  hinges)". v96's draft PR opened first: #24, stacked on #23.
- What holds a door in BeamNG's data (verified, not assumed): the Covet's `hatch_doors.jbeam` joins each door's back
  edge to the B-pillar with six beams in break group `doorlatch_R` / `_L` (beamDeform 13 kN, beamStrength 26 kN)
  and hangs it on `doorhinge_a_*` / `doorhinge_b_*` (four sprung beams each, from d1, d2, d7, d8 to f1rr and f6rr:
  the hinge line); push-only support beams keep it out of its frame. The Pessima: `doorlatch_FL` ... `_RR` (4-5
  beams). The D-Series: `doorlatch_FL` / `_FR` in `pickup_body.jbeam` (nine beams, 8.4 / 18.2 kN), the crew cab's
  `doorlatch_a_RL` / `_b_RL`. No couplers: the data is BeamNG 0.22 (February 2021), before openable doors.
- Why none opened: the beams were there and break groups worked, but a beam breaks only when its spring force
  passes beamStrength, and once it has given it holds only the damage setting's share (Normal 0.4) of its
  hardened beamDeform: a Covet latch needed 5 times its length (BeamNG: 2). Measured with unbreakable latches
  (a temporary probe, per substep), this physics bends door frames less than BeamNG's: a 50 km/h side hit bends the
  struck Covet latch to 1.5 times, the D-Series' 1.3; frontal crashes up to 100 km/h never bend the Covet's
  (stretched elastically, up to 0.47 of beamStrength), the Pessima's front ones 1.3 at 80 km/h; 15 km/h knocks and
  3 m drops 1.02 at most. Force alone could not tell them apart: the D-Series' latch reaches its yield in a 15 km/h
  knock and a 3 m drop as in a crash.
- v97 (docs/SOFTBODY.md "v97: doors that come open in a crash"): the converter flags door latch and hinge beams
  (`BeamDef::flags` 1, 2; door nodes `NodeDef::flags` 8), adds two check straps per door (bounded beams, flag 4,
  slack until 70 degrees open, one in each hinge group) and keeps the door's support beams from breaking once
  stretched (they go with the hinges); the solver breaks door latch and hinge beams at BeamNG's point whatever
  the damage setting holds, and below Low a latch also once bent 25 % out of true (`kLatchGive`). Against v94's
  cars nothing else changes (the Covet: 34 beam flags, 50 supports' bound and group, 28 door nodes' flags, break
  group ids renumbered where a support now meets its hinge group first, four straps appended; the beams' indices
  stay: tools-side check beam by beam). `sb unlatch [i] [m/s]`, `sb stat` ... `doors <open>/<latches>`.
- Found on the way: an unlatched door does not swing under braking (a front-hinged door is pushed along its own
  plane into the hinge); turning, a side hit or the car's spin swing it. The Covet's hinge line leans, so its door
  falls shut by itself; the Pessima's and D-Series' hang open. A door's angle measured about its crushed hinge and
  pillar read 112 degrees where its strap said 62: the test reads the strap beam's length instead.
- Drawing: the crease smoothing (sb_smooth.h) leaves out the beams joining a door to the body (a door is its own
  panel): an open door had been drawn bent back towards its frame, and the Pessima's 90 km/h wreck (front doors
  open) failed test_softbody's "rounder" check (8.1 -> 7.6 degrees); now 8.2 -> 7.4. test_particles made robust:
  its pool check failed about one run in three on 2 busy vCPUs (the caller, which works too, finished all 50
  rounds first); it now runs more rounds, yielding, until a pool thread takes a slice.
- Tests: the full suite 465 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves
  classes.dex aside; v96: 462), 30 min on 2 vCPUs; new in it: rh_softbody's doors run (3 checks: every door latched
  at spawn, both given and swung out by `sb unlatch 0 6`, the windows whole) and test_softbody's door checks, on all
  three v97 cars (the Pessima and D-Series at the log's end): no door opens driving hard, from a 15 km/h knock on the
  driver's door, a 3 m drop or a 50 km/h wall crash; 50 km/h into the driver's door opens the Covet's and the
  D-Series' latch, 80 km/h into a wall the Pessima's two front doors (out to 71 degrees); flung open at 6, 12 and
  24 m/s a door stops at its strap (71-80 degrees), never goes inside its frame, stays on its hinges, its window whole
  at 6 m/s. A first run (`make-test-run1.txt`) failed three, all fixed: test_particles' pool check (flaky on 2 busy
  vCPUs, also standalone), the doors run's windows (`sb unlatch` then pushed every door node out alike, wrenching
  the door against its hinge) and the Pessima's crease "rounder" check (above). All four ABIs built; the APK's
  libraries are those builds byte for byte. The solver's desktop cost is unchanged within run-to-run noise (the
  Covet's 6 s at full throttle: v96 155.0 ms per simulated second, v97's two runs 154.9 and 159.5). In the engine
  (evidence): the Pessima's four doors unlatched and swung out, the front ones wide, windows whole.
- Next: the user's phone test of v96 and v97 (the drops, the doors), and the FPS overlay's numbers typed out.
- Nothing of v97 is phone-tested. The 60-70 FPS goal on the Adreno 740 at 2400 x 1080 is not measured.

## v96: drops on the screen after raindrop-fx, streaks that are never black (draft release FIRSTPERSON_BETA96, draft PR #24 stacked on #23)
- The user's v95 phone test: "FPS feels smooth (i cant send screenshots sorry), but the rain particle are somehow
  black when driving. And can you change the rain drop on screen to this: https://github.com/SardineFish/raindrop-fx
  but remove the blurry background, when the car stops the rain falls down, but when the car speeds up, the rain
  stay, shaky a bit then spread out the screen just like real life".
- Black streaks (`native/rain_gl.h`): v95 drew the streaks and splashes in a fixed grey by the hour (0.2-0.85,
  from the sun's and the sky's light) over the finished, tone-mapped frame. Under the overcast late in the day
  (or a dim custom sky) the camera's exposure keeps the sky bright on screen while that grey fell to 0.3-0.5:
  darker than the sky behind, black streaks, most of all when driving (longer streaks). Reproduced in the
  harness: Grid Map at 17:30, every pixel the streaks changed went darker (22 levels on average). Now they are
  "screen" blended (they only ever add light), as much as the frame has round them and overall (read in their
  vertex shader from the picture below and its last mip): at 17:30 +15 levels, none darker; at night faint.
- Drops on the lens (`native/lensdrops.h`, new; after raindrop-fx, MIT, its idea and not its code): a CPU
  simulation of up to 400 drops (a few hundred of them tiny droplets). Still: they land spread out, stick, and
  slide down in stick-slip jerks once heavy enough (the grip drawn afresh every 0.1-0.4 s, at least a tenth of
  its most so small drops never slide by themselves), leaving trails of small drops; touching drops merge; tiny
  droplets stay until a running drop sweeps them up. Driving: the air meets the lens head-on (the camera's
  velocity along where it looks, smoothed over 0.3 s) and flows out from its centre, faster further out (as
  strong as gravity at 6 m/s at the edge): the drops hold and shake (the push against their grip, and the car's
  own shake), then run outward off the screen, the big ones first, the tiny ones from about 90 km/h; air across
  the lens pushes them sideways; stopping, gravity again (the world's down along the lens). Drawn: their bumps
  summed into a map (half the picture's size from 720 lines up, RGBA16F, else RGBA8) with where in its drop each
  point is and its radius; where the sum passes a threshold a drop shows, crisp, the frame through it upside
  down and small (at the mip its shrinking calls for), darker at its bottom rim, a glint at its top left; the
  rest of the picture untouched (no blurred background). The picture (a quarter-size copy of the frame) now has
  mips and is made every frame it rains (the streaks read it); with Barrel distortion on it and the drop map are
  made before the barrel pass draws (no mid-frame copy of the screen). The rain's clock is the engine's
  (`engineNow`, the same on a phone; the harness steps it a frame at a time).
- Harness: "rain drops <n> [tiny]" (the lens holds just these for 30 s; 0 clears and lets the rain bring its
  own), "rain air <m/s> | off" (the air head-on, as driving); "rain stat" adds big, tiny, moving, wob, air,
  map, merges, trails and how far the drops ran down, up, outward, inward. The HUD's build label (the FPS
  overlay) says v96 (it still said v93).
- `tools/test_lensdrops.cpp` (new, in the suite, 22 checks) and `tools/harness/rh_rain.py` (37 checks, 7 new).
  Tests: the full suite 462 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves
  classes.dex aside; v95: 433), 28 min on 2 vCPUs; test_softbody on all three v94 cars (the Pessima and D-Series
  at the log's end). The black streaks before and after (a probe, Grid Map at 800 x 360 in full rain): at 17:30
  every pixel v95's streaks touched went darker (-16.9 levels on average), v96's lighten them (+13.9); at noon
  both lighten; at 19:00 (dark, no lamps) v96's do not show. Desktop software GPU: the rain 3.3 ms of a 143 ms
  frame. Log and probes: the skill ZIP's `logs/first-person/v96/`.
- Next: the user's ask after v95 (2026-12-06), "I also want the doors can be opened when crash just like beamng
  does": doors that come unlatched in a hard enough hit and swing on their hinges, as BeamNG's do. Not started.
  Open v96's draft PR (stacked on #23) first.
- Nothing of v96 is phone-tested. The user says v95's FPS "feels smooth" (no numbers); the 60-70 FPS goal on
  the Adreno 740 at 2400 x 1080 is not measured.

## v95: rain, fog, wet ground and puddles, drops on the screen, the wheel's pace, more reflections (draft release FIRSTPERSON_BETA95, draft PR stacked on #22)
- The user's asks after v94 ("Actually so great!"): the steering wheel spins too fast; the car body and glass
  reflect more; fog and rain, the ground wet and a bit reflective, reflective puddles with rain splashes, less
  grip when wet, the rain as cheap as possible; realistic rain drops on the screen (their reference picture
  is in the skill ZIP's `references/v95-wip/user-rain-reference.jpg`).
- Pause > Sky (now SKY & WEATHER) has **Rain** and **Fog** sliders (`assets/ui/sky.lua`, `options.fp.weather.*`,
  `FpSetWeather`); the weather works with Custom sky on or off. docs/SKY.md; the detail in docs/BEAMNG-MAP.md
  "v95: rain and fog" (`native/weather.h`, `native/rain_gl.h`).
- From the WIP (`FIRSTPERSON_BETA95_WIP`), checked in the engine and changed where the pictures said so:
  the drop program did not link (a uniform's precision differed between its shaders: on Mesa, and by the
  spec on any GPU); the puddles were white blobs (reflectivity 0.3 at first, now dark water at 0.08 that
  mirrors at a glance) and the wet ground a white haze (shininess 0.57 against the bright overcast: now 0.3,
  its albedo 45 %); the drops were hard-edged bubbles (now soft blurred blobs as in the reference); a parked
  car left a jagged dry patch (the ground now counts only cover 1.8-2.4 m or more over it; moving cars are
  not in the cover map); `test_daylight` / `test_daylight_gl` did not compile (the WIP's `dl::lum`).
- New since the WIP: the drops' picture comes from the barrel pass's input before it draws when Barrel
  distortion is on (no mid-frame copy of the screen, a flush on a tiled GPU), else a copy every other frame;
  the inside view clears the lens and keeps streaks out of the cab; the overcast sky has cloud lumps (CPU
  and GPU alike); the cover map is redrawn every 6 m or second instead of 2 m or 0.2 s; a car under a roof
  gets dry grip; the rain is its own GPU part (the FPS overlay's "GPU rest ... rain"; `gpu programs` adds the
  rain's row and the frame); the `sbgl::gSsrSeen` fix (it could stay on with Ray tracing off).
- The steering wheel (WIP): drawn at most 720 deg/s (the touch steering's full lock in 0.25 s spun the Covet's
  wheel 540 deg in 0.25 s); the front wheels steer as before. More reflection (WIP): paint 0.05 -> 0.1, outside
  glass 0.3 -> 0.42 and more coverage; on BeamNG maps with Ray tracing the lower body keeps most of its road
  reflection. Glass breakage, strength, sounds and collision unchanged.
- `tools/harness/rh_rain.py` (new, in the suite after rh_inside, 30 checks): Grid Map (barrel on) and Pepper Valley
  (barrel off) and the Test level. In the suite's run: the wet ground 0.79 of the dry in the same light; the puddles
  brighten 26.5 % of the far ground (none darker); the streaks move 2.80 % of the sky between frames (0.00 %
  without); 40 drops put on the lens change 40.6 % of the picture (made from the barrel pass's input; on Pepper
  Valley, barrel off, a copy of the frame) and in the chase view 41 gather by themselves; the inside view clears
  the lens and nothing of the rain lands on the cab (0.089 % of it changed, 0.056 % between two dry frames); the
  ground right under the parked Covet is as wet as the open (0.717 / 0.723); Pepper Valley's open asphalt 18.3
  levels darker while the forecourt under the canopy stays dry (-1.0), the eye covered there and no new drops;
  Fog 100 % hides everything by 143 m and the map draws to 150 m at most (122,844 triangles, 146,574 clear to
  1000 m); the Test level wets its own voxels and dries back. On the desktop's software GPU (Mesa, finished at
  each switch): the rain 3.23 ms of a 148.64 ms frame at 800 x 360 (the streaks 2.56), Fog 100 % 100.68 ms against
  109.96 clear on Pepper Valley at 640 x 360. Not phone numbers.
- Tests: the full suite 433 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves
  classes.dex aside; v94: 401), 28 min on 2 vCPUs; new in it: rh_rain.py; test_softbody on all three v94 cars
  (v95 changed no converter; the Covet in the suite: braking from 60 km/h in 17.8 m dry, 22.9 m wet, 28.7 m
  through puddles, the wheel drawn at 192 deg 0.3 s into a full lock; the Pessima and D-Series after it, same
  log); test_softbody_gl expects v95's paint and glass (a first run failed only its four v94-value checks).
  Log: the skill ZIP's `logs/first-person/v95/make-test.txt`.
- APK: `Breakdown-zylxdev-FirstPerson-v95.apk`: 258,836,468 bytes, sha256
  `d6417df4f91e524c0ab5d3e60a59d51cc7ae96142fa99a89c9548f293e06978c`, same certificate (7e519bac...92dccb), v1 + v2
  signatures and zipalign verified; against v94 only the four native libraries, `hud.lua` and `sky.lua` change;
  packaged like v94 (base88 APK, the v94 cars, the v88 maps).
- Nothing is phone-tested. The 60-70 FPS goal on the Adreno 740 at 2400 x 1080 is not measured; ask for the
  FPS overlay with Rain 100 % and Fog 100 %.

## v94: crashes, the dashboard, reflections on BeamNG maps, the GPU's rest (draft release FIRSTPERSON_BETA94, draft PR stacked on #21)
- The user's v93 phone test: "The reflection only works in test map and the performance is terrible, sometimes i
  get a fps spike (60 to 13 for a few seconds). The crashes are very laggy and the parts get stretched out. The
  first person view does not have working steering wheel and the speedometer screen inside the car only light up
  when i turn on headlights and doesnt" (cut off; screenshots in the skill ZIP's `references/v94-wip/`: car physics 53.9 ms a frame
  with the wreck on a pole, the GPU's rest 29.5 ms there against 11.5 in the other shot).
- Crash cost (`softbody.h`): v93's skin contacts (`mapTriContacts`) ran two passes every substep, 2-3 times the
  rest of the physics with a wreck resting on a pole. Now a pass runs once a node of a triangle near the map could
  have moved 4 mm since the last one (every substep from 17 km/h, every 4th at 10 km/h, at most every 8th),
  sweeping from where the nodes were then; points and edges are box-pruned and only those that can have changed
  sides are tested exactly; a push moves a node at most 3 cm and never across the map. From the WIP: the map
  gather and the voxel grid cover the car's body only (`sb::bodyBounds`), so pieces left behind no longer grow
  them. `test_softbody`, all three re-converted cars: the poles as v93 (Covet: the skin at most 7.0 cm past a pole,
  32.8 without the contacts); the SB_SNAG probe is now a check (the contacts at most twice the physics without
  them, no more nodes left inside the pole; Covet 9.2 against 5.5 ms over its 90 and 50 km/h runs).
  `tools/harness/rh_pole.py` (new, in the suite): the Covet at full throttle (49 km/h) into Pepper Valley's power
  pole (instance 25192), the gas held, then resting on it: stopped with the front crushed to the pole (its origin,
  1 m ahead of its centre, on the pole's axis), the physics step 5.32 ms resting (worst 5.61) against 5.00 driving
  free on the 2-vCPU sandbox, no torn triangles.
- Stretched parts (WIP, `softbody_gl.h` tornBuild / tornUpdate): a triangle whose corners' nodes are torn apart is
  left out of the car's own index buffer instead of stretching across the gap (test_softbody_gl: 12 triangles left
  out with a node torn 5 m away, all back after repair).
- The dashboard (`PRP1`: `tools/beam_jbeam.py` / `beam_convert.py`; `softbody.h` props): BeamNG's props move by
  the electrics as its `props.lua` does: the steering wheel turns with the steering (540 degrees at full lock on the
  Covet), the speedometer and rev counter needles move (fuel and temperatures read a warm car, full tank); the gauges' backlight, which BeamNG
  lights with the headlights, is lit while the engine runs. A car with more than 16 props keeps the driven ones
  first (the D-Series). Cars must be re-converted with v94's converter for this; older `.sbc` files load without
  props. `tools/harness/rh_inside.py` (new, in the suite): the Covet's wheel at full lock, the needles moving at
  42 km/h, the dash lit with the engine on and the lights off.
- Reflections on BeamNG maps (`shader_fix.h` `REFL`, `shadowmap_gl.h` setSsr): the engine's reflection pass
  traces the voxel volume, which on a BeamNG map holds only the cars, so they reflected the sky alone. With Ray
  tracing on and a BeamNG map loaded, a shiny pixel's ray (smoothness above 0.6) that misses the volume is marched
  against the depth buffer (14 growing steps, 4 refinements) and takes the lit picture where it lands, else the
  cubemap as before. Screen-space: what is off screen is not reflected. `tools/harness/rh_reflect.py` (new, in
  the suite; the rays off and on in turn, averaged): from behind, the Covet's rear window and roof reflect Grid
  Map's wall (2.47 % of the picture changed against 0.94 % noise); Grid Map's rails reflect too; the sky does not
  change; side-on and from the front the change is within the noise (those rays leave the screen).
- The GPU's rest: the FPS overlay's new line splits "rest" (the time after the G-buffer) by the engine's pass:
  sun, ambient, reflections, lamps, fog, other (`gpu_time.h`: each program classified by its uniforms).
  `tools/harness/rh_gpucost.py` (desktop software GPU, Grid Map): the lighting passes are 4-9 ms of a 28-36 ms
  rest; the rest is the engine's own composite, bloom, exposure, TAA and tonemap ("other"). The phone's crash rest
  (29.5 ms, with world only 6.2) most likely came from the stretched skin: a long sheet / spike of shiny paint over
  much of the screen is cheap to draw into the G-buffer but shaded pixel by pixel by the reflection and ambient
  passes; v94 leaves torn triangles out. Ambient rays from pixels that cannot reach the volume now skip the trace
  (most of a BeamNG map's screen). None of this is measured on the Adreno 740: the new overlay line will tell.
- Tests: the full suite 401 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves classes.dex aside; v93: 372), 26 min on 2 vCPUs; new in it: rh_reflect.py, rh_inside.py, rh_pole.py; test_softbody on all three v94 cars (the Covet in the suite, the Pessima and D-Series in `logs/first-person/v94/test_softbody-v94-cars.txt`); the car harnesses now start from the chase camera (the inside view rh_inside.py left saved failed rh_drivehud's horn and camera checks on a second run). Log: `logs/first-person/v94/make-test.txt`.
- APK: `Breakdown-zylxdev-FirstPerson-v94.apk`: 258,761,673 bytes, sha256 `f862e17c8e6d74ab55620d511ca11ebe1f910ab0ed741a6c013607d494a35384`, same certificate (7e519bac...92dccb), v1 + v2 signatures and zipalign verified; against v93 only the four native libraries, `hud.lua` and the three re-converted cars (PRP1) change; packaged like v93 (base88 APK, the v94 cars, the v88 maps); not phone-tested.
- Next: the user's phone test (the FPS overlay, both GPU lines, in a crash into a pole and resting on it; the
  steering wheel and gauges in the inside view by day with the lights off; reflections on Grid Map / Pepper Valley
  with Ray tracing on). The 60-70 FPS goal on the Adreno 740 at 2400 x 1080 is not measured: no device here.

## v93: repair off walls, the inside view, thin poles, the car's look (draft release FIRSTPERSON_BETA93, draft PR stacked on #20)
- The user's requests: "add first person view inside the car and sometimes the fix car buttons only reset car
  in place so sometime after crash into a wall it get clip into the wall and stuck. And if you can make the soft
  body calculation more accurate when something small ahead so i give the best simulation instead of clipping
  through it"; the look: "Better paint roughness and metallic response. Proper glass reflections and
  transparency. Separate rubber, plastic, metal and glass materials. More detailed tires and wheel wells. Better
  headlights and taillights. Improved interior geometry." (glass: the look only; its cracking, shattering,
  strength, sounds and collision as they were). Also from the v93 WIP: flares through the barrel distortion,
  no flare box, amber rear indicators on the D-Series (red brake lights).
- Repair / recover into walls: `fits` tested only the level's voxels (a BeamNG map's scene has one), never the
  map's triangles, so the repair's new car could be put across the wall the wreck stood against and stay caught
  (nodes meet map triangles only by crossing them). Now `bmsb::blocked` tests the map (a node or beam crossing a
  mesh triangle, a node 25 cm under the terrain); the repair tries in place and 1 m along / beside, then rings
  2, 3 and 4 m out (away from the wall first), then the car's last 8 clear spots; recover moves the car the same
  way when turning it upright in place leaves it across the map. `test_softbody` `testPlace` (synthetic map,
  D-Series: the wreck's place 298 blocked, repaired at try 2, 0.5 m beside, backs away 11.3 m);
  `tools/harness/rh_repair.py` (Grid Map: into a wall, repair, drive away, recover: 0 blocked).
- Inside view: the HUD camera button's 4th mode (kept in `sb_camera.txt`); the eye is BeamNG's own "dash"
  camera (`camerasInternal`, `CAM1`) on three cab nodes, so it moves with the cab and its dents; touch look
  125 degrees either side, 50 down, 35 up. `rh_repair.py`: the drawn view 0.000 m from the drawn eye. Cars
  converted before v93 have no `CAM1` (the mode is skipped) and no `LOK1`: re-convert them.
- Thin poles: only nodes met the world (20-50 cm apart), so a 10 cm pole went about 1 m into the D-Series at
  30-60 km/h. `sb::mapTriContacts`: collision-triangle points (8 cm) against map faces and map edges (4 cm)
  against collision triangles, near mesh triangles only; flat walls behave as before. `testPole`: the skin
  stops within 5-7 cm of the pole (98 / 33 / 38 cm without) for the D-Series / Covet / Pessima at 10-60 km/h.
  Cost on the 2-vCPU sandbox: touching the pole 4.5 -> 8.5-9.2 ms of physics a frame; away from mesh
  triangles 3.72 -> 3.77 ms. Voxel (Teardown) props are as before.
- Look (`docs/SOFTBODY.md` v93): material classes (`beam_convert.py`: paint as a clear coat with BeamNG's
  chrominess as metallic, rubber, plastic, interior, mechanical metal, wheels, chrome, trim, mirror); `LOK1`
  (per-vertex ambient occlusion from `tools/beam_ao.py`: cabin, wheel wells and gaps darker and reflecting
  less; BeamNG's normal + spec maps as linear ETC2 detail textures: tyre tread, seams, grilles, reflectors);
  glass tinted from outside and writing its own normal (it reflects as glass, not as the seat behind it),
  nearly invisible from the driver's seat; coloured lamp lenses keep their red / amber, clear ones show the
  reflector; broken glass drawn as before.
  `tools/harness/rh_carlook.py`: 13 views (day, night lamps, inside); before/after sheets in the skill ZIP's
  `logs/first-person/v93/evidence/`.
- Flares: rh_flarepos at 2400 x 1080 on foot: Barrel distortion on, the flares within 1-4 px of the lit lens (v91's points 4-10 px); off, within 0.5-2.7 px (v91's 3-10 px); no box round them. The driving-camera views could not be measured: the chase camera leaves the lamps under the HUD at the bottom of the frame.
- Tests: the full suite 372 checks ok, no FAIL (only test_picker_dex's two known errors: the recipe moves classes.dex aside; v92: 361), 18 min on 2 vCPUs; new in it: test_barrel and rh_repair.py (the Covet on Grid Map: repaired clear of the wall, drives away, recovered upright); test_softbody on all three v93 cars; test_softbody_gl. Log: `logs/first-person/v93/make-test.txt`.
- APK: `Breakdown-zylxdev-FirstPerson-v93.apk`: 258,559,958 bytes, sha256 `4a212361122d18a2bffb2a1e7b52ce8803b1d2d3954db044a87b61bb94417b95`, same certificate (7e519bac...92dccb), v1 + v2 signatures and zipalign verified; against v92 only the four native libraries, `hud.lua` and the three re-converted cars change; packaged like v92 (base88 APK, the v93 cars, the v88 maps); not phone-tested.
- Next: the user's phone test (FPS overlay by day and at night, outside and in the inside view; a crash into a
  wall then repair; a pole at speed; the night flares with barrel distortion on). The 60-70 FPS goal on the
  Adreno 740 at 2400 x 1080 is not measured: no device here.

## v92: a pitch-black night, the red rear blinkers, flares on the front glass (draft release FIRSTPERSON_BETA92, draft PR stacked on #19)
- The user's v91 phone test (the pickup at night; a BeamNG night picture): "the fps is pretty good ngl, and
  the glow looks great but the flare is displaced to high a litte bit as you can see, and why is the back
  blinking lights are red? Also i want the night time looks like real life so make it look pitch black like
  image 4" (BeamNG at night: black sky and land, only the lamps light anything).
- Night (`docs/SKY.md`): moonless (`native/daylight.h`: no moon disc, starlight `kNightLight` 1/80000 of the
  sun's light, the airglow 1/250 of v91's, stars 1/70). The land stayed grey (46 of 255) because both engine
  ambient shaders add a constant `vec3(0.003)` a sample whatever the sky: the shader fix `DARK`
  (`native/shader_fix.h`) scales it by `1 - uFpDark`, the night's depth while Pause > Sky is on
  (`daylight_glue.h` `setDark`; 0 otherwise, the engine's look). Grid Map at 23:00: sky 26-39 -> 2-4 of 255,
  land 46 -> about 5. Facing the headlights a grey veil (about 23 of 255, bloom or the lamps' scatter) is left.
- The red rear blinkers: the D-Series (a US truck) has combined stop / turn tail lamps (lamps 11-14 and 27-30
  run on signal_L / signal_R and brake; its data has no amber rear lamp; BeamNG shows them red). Kept red;
  they now cast light and flare while blinking (`kTailBlink`, `softbody_glue.h`).
- Flares on the front glass: the converter puts a lamp at the area-weighted centroid of its material's
  triangles, inside the lamp behind the glass the camera sees (the outer lens is often another lamp layer,
  itself glass): the pickup's headlights 1.7 cm, its tail lamps 3.5-4.1 cm (a lens wrapping round the bed's
  corner), the Covet's headlights 2.7, the Pessima's 3.6. Seen from above, a point inside sits over its
  lens. At car load (`sb::lampLenses`; the existing .sbc files work) each lamp's front glass (the material
  hit farthest out along its facing, the car's glass or its own) is split into up to four patches by the
  way its triangles face; each frame the flare is the patches' centres weighted by the area each shows the
  eye (`sb::lensAt`; from behind a corner lens its back, from the side its side). The light is still cast
  from the lamp's own point. `test_softbody` (SB_CAR): from 3 m, 25 degrees above, ahead of / behind the
  car, its side and between, wherever the flare shows: the flare within 0.33 / 0.42 / 0.63 cm (pickup /
  Covet / Pessima) of the glass's centre as that eye sees it; v91's points 4.64 / 4.94 / 5.83 cm.
  `tools/harness/rh_flarepos.py` (on foot above the front, at its corner and behind it braking; frames with
  the flares off, at v91's points (`flare inside`) and on the glass (`flare glass`); `drive` for the chase
  camera; RH_W / RH_H for the phone's 2400 x 1080).
- What the glass explains: from 3 m, v91's pickup flares sat about 1 cm off the headlights' glass and
  3.4-4.6 cm off the tail lamps' (v92 0.04-0.15): about 2-3 px and up to 11-18 px on the phone at chase
  distances. The 20-28 px the user saw over the headlights (about a centred 0.905 scale towards the
  screen's middle in the v91 screenshots, by the v92 WIP) is more than that. The desktop does not show such
  a scale, on foot or in the driving camera, ray tracing on or off, at 960 x 432 or 2400 x 1080: the
  engine's m0 (v91's flare matrix), the flares' v92 matrix and the picture's agree within 1 pixel, and the
  picture's viewport is the UI's. v92 draws the flares with the cars' own camera (`Camera::viewProjStable`
  for the very camera, size and field of view the cars were drawn with, `sbgl::gGbView`) through the
  viewport the engine's tonemap pass put the 3D picture on the screen with (`gFinalVp`), so either cause on
  the phone is covered; the overlay's Flares line names both viewports when they differ. Ask for v92
  screenshots from above and from the side with the overlay on.

## v91: a dark night, headlights that glow with flares, the frame time (draft release FIRSTPERSON_BETA91, draft PR stacked on #18)
- The user's v89 overlay at Render scale 75 % with Sharp upscaling (Pepper Valley at night, the pickup, low
  beams): forest 23 FPS (GPU 24.8 ms: shadow maps 2.5, world 12.7, rest 9.6; World draw 21.4 ms), few trees
  42 FPS (GPU 14.7 ms, Frame 24.3 ms); "i noticed that the night sky looks too bright, make it darker like
  real life, also the headlights dont glow, im wondering if you can add flares into it".
- Night (`native/daylight.h`, `docs/SKY.md`): the moon 1/400 of the sun's sky (was 1/16, a second sunset),
  fading in with the night; moonlight 1/80 of the sun's light and cooler; the airglow a quarter. The
  overlay's "sun 5 degrees up" was the moon at the Sky panel's 5-degree Sun height, where the sun never
  went more than 5 degrees under: twilight all night. The night side of the sun's path now goes at least
  20 degrees under (`pathHeight`, `kNightDepth`; the same at 06:00 and 18:00). rh_sky's night frame:
  27 of 255 against the morning's 135 (v90 72).
- Lamps (`docs/SOFTBODY.md`, "Glowing lenses and flares"): lit lenses no darker than their light's colour;
  flares (`native/flare_gl.h`, `sbg::lampFlares`), forgotten on a new context like every GL module.
- The frame time (`docs/BEAMNG-MAP.md`, v91): the map's instance upload sized to the rows drawn; shadow
  maps rest under the moonlight (status 7); the held weapon's frame copy skipped while driving with no
  placed item in view (`weapon_gl.h`).

## v90: car lights after reopening the game, lights that stay out from under the car (draft release FIRSTPERSON_BETA90, draft PR stacked on #17)
- The user's v89 phone test (Adreno 740, 2400 x 1080, night, low beams): "the reversing lights looks like
  headlights", "the blinking lights and break lights some how go through under the car", "the lights
  dont work anymore after close the game then open back"; overlay: 17 FPS, Frame 28.7 ms, GPU 42.5 ms
  (shadow maps 2.9, world 17.8, rest 21.7), car physics 14.5 ms on its own thread, frame waited 0.0 ms.
- Reopening: Quit destroys the engine's EGL context (Window::destroy) but no exit() follows, so Android
  keeps the process and every static of the shim; the next launch's engine makes a new context in which
  our cached GL names mean nothing or one of its own objects. In the harness (`render_run` RH_RESTART)
  the reopened game had no soft-body car and no first-person weapon (GL_INVALID_VALUE), and the sky glue
  kept writing through the old App's freed SkyRenderer. Fix: `native/glgen.h`, a hook on the
  engine's eglCreateContext that has every module forget its names and the engine's program numbers
  (never deleting them) before the new engine compiles anything, frees the old level's cars and drops
  the old scene and SkyRenderer pointers. Pausing keeps the context (only the surface goes).
- Lights: reverse, brake and indicator lights now cast as BeamNG's props (`docs/SOFTBODY.md`, "Lamps").
  `rh_carlights.py` checks nothing lands under the car (`carlight ground`), the reverse lamps stay well
  below the low beams, and a reopened game draws the same night frame. The FPS overlay's new "Car
  lights" line says how many lights were drawn or why none were.
- Tests: the full `make -i test` (SB_CAR hatch, BMAP_MOD Grid Map, BMAP_BIG_MOD Pepper Valley): 350 checks
  ok, no FAIL; the only errors are test_picker_dex's two steps (the recipe moves `classes.dex` aside), 22 min.
  rh_carlights: reverse ground 0.70 against the low beams' 4.28, under the car 0.0 braking, reversing and
  on hazards, the reopened game 1.10 of 255 apart. Grid Map closed and opened again (the pickup, an ad-hoc
  `render_run` RH_RESTART run): 1.58 of 255 apart, 8 car lights in both runs, no GL error (v89: 35.4).

## v89: the step on a worker thread, BeamNG's lamps (draft release FIRSTPERSON_BETA89, draft PR stacked on #16)
- The user: "add real car lights (BeamNG glowMap lamps that glow, headlight/brake/reverse/blinker
  lights)"; "Goal: stable 60-70 FPS on my phone (Adreno 740, 2400x1080)" (v86 on it: 29 FPS, the cars'
  step 11.9 ms of a 23.4 ms frame on the game's thread).
- Speed: each beam's rest ratio and its inverse cached (desktop solver 17-18 % faster, crash states
  bit-exact). The cars step on a worker thread (`softbody_glue.h`, "the cars' step on a worker
  thread"): frame() hands it a copy of the cars (`sb::carCopy`) and takes the result back the next
  frame, so the cars run one step behind the controls; whatever changes a car outside frame() waits
  for the step first. A car driven into a standing player shoves them from where it will be; the
  driving HUD's repair tries nearby spots when the car's own is blocked. `sb thread 0` (harness:
  `RH_SB_THREAD=0`) and cars with voxel pieces step inline as in v88. The FPS overlay adds "Car physics
  (own thread)" and "GPU" (`native/gpu_time.h`, EXT_disjoint_timer_query, read three frames late).
- Lamps: `docs/SOFTBODY.md`, "Lamps". Tests: `test_beam_lamps.py` (the converter), `test_softbody`
  (electrics to lamp levels, broken lamps, the copy step), `test_softbody_gl` (emissive), and in
  `make test` with `SB_CAR`: `rh_carlights.py` (hatch: braking red and reversing white from behind,
  high beams lighting the street ahead, a broken lamp dark).
- Not measured on the phone: whether the frame now waits for the step or for the GPU is what the
  overlay's two new lines tell.

## v77: the engine heard rising (draft release FIRSTPERSON_BETA77, draft PR stacked on v76's)
- The user, after v76: "The glass did work well, dont change anything about the glass. The fps is
  great, but the engine sound is weird when hit throttle", then "i dont see any rising pitch here".
- Cause: at full throttle from a standstill the Covet and the Pessima spin a front wheel (open
  differential, no engine inertia on the wheels) at the rev limiter until their shift speed (the
  Covet 0.7-3.5 s, 0-50 km/h); v76's sound played that rpm, so the pitch sat at the limiter. The mixer
  and the converted bands were right (a rendered 800-6500 rpm sweep follows the rpm).
- Fix (sound only; physics, glass and cars unchanged): `sb::heardRpm` (road speed's rpm with at most
  20 % wheel spin; pulling away, BeamNG's clutch launch shape from `shiftLogic-manualGearbox.lua`)
  eased by BeamNG's sound smoothing (`sba::smooth`, `combustionEngine.lua` rates). Details in
  `docs/SOFTBODY.md`, "The rpm heard". Tests: `test_softbody` (3 checks per car: v76's rule fails
  "not at the limiter after 1 s" and "rising through first gear", a flat launch plateau fails
  "climbing while it pulls away"), `test_sb_audio` (smoothing), `rh_softbody.py` (heard rpm while
  pulling away).

## v76: glass and BeamNG sounds (draft release FIRSTPERSON_BETA76, draft PR stacked on v75's)
- The user, after v75: "make the windows on the cars actually glass and can breaks or cracks with
  beamng own textures, also crashes have beamng sfx, cars have engine sounds". How it works:
  `docs/SOFTBODY.md`, "Glass and sounds (v76)". Converter sections `DFG1` (deform groups) and `SND1`
  (`--audio gameengine.zip`, read by `tools/beam_audio.py`); runtime `native/sb_audio.h` and
  `sounds()` / `deformGroups()`; harness `sb glass`, `sb break`, `sb audio`.
- Found in the engine harness: the libc stand-ins must be regenerated after the shim imports new libc
  symbols (`pthread_attr_destroy`, `tanhf`: dlopen failed); dithered glass that wrote its own depth
  and normal never blended under the engine's TAA (it now writes albedo and material only); the
  50 km/h wall crash peaked at 99.5 % of full scale from our mix alone (soft limiter).
- Results for all three cars: `test_softbody` (desktop glass thresholds per car in `docs/SOFTBODY.md`,
  Limitations), `rh_softbody.py` 50 of 50 checks each (with the glass and sound run), `test_sb_audio`
  20 checks under ASan/UBSan, `beam_audio.py` checked against python-fsb5 and vgmstream.
- Open: the phone test; glass needs harder crashes than BeamNG for the Covet (ask the user before
  changing BeamNG's trigger ratios); the D-Series' lamps do not break (its data's material names).

## Where things are
- Repo `vrtxqz-pixel/BeamTD` (private). v74 is on branch `hoplite/samos-51de298e`: v73 (`4cccb9d`),
  the v74 WIP commit (`8c746d8`, branch `hoplite/thespiai-689af0dd--collisions-wip`) and this
  session's commits; draft PR to `main`, which also carries draft PR #1's v73 commits (review from
  `4cccb9d` on). Keep PRs and releases drafts; never merge or publish; leave `kvn.lua` unchanged.
- Release `BeamTD` (made by the user): the v71 APK, BeamNG's data (`gamedata.7z.001`-`.005`, a 2021
  build: `gamedata/content/vehicles/*.zip`) and the v71 skill ZIP (holds the signing key).
- Draft releases `FIRSTPERSON_BETA72` (v72, voxel cars), `FIRSTPERSON_BETA73` (v73, BeamNG's own car
  models; also the v74 WIP skill ZIP) and `FIRSTPERSON_BETA74` (v74, collisions): each an APK plus
  that version's skill ZIP (holds the signing key: keep them drafts).

## v74: collisions and steering, after the user's phone test of v73
The user: v73 "worked really well" (BeamNG's models, the crashes), but crashed cars got stuck in walls
and objects and sometimes clipped and fell into the void, soft-body cars did not collide with each
other, and the player walked through them; then "the steering speed too slow". Phone video frames:
`logs/first-person/v74-wip/` (the Pessima hits a garage hedge at 57 km/h and sinks in about a second).
- Causes (found in the WIP session): every node impact over 9 m/s carved what it hit, the ground too
  (up to 0.55 m, 8 a frame), judged by the node's own speed, so crushed nodes ringing at the 60 m/s cap
  on a parked wreck dug it into the floor and walls; a node already inside a solid cell was ignored
  (it fell through floors); tyre contact was 5 rays within 40 degrees of down (a kerb or wall ahead
  was seen only once the tyre had sunk 40-45% of its radius into it); nothing collided cars with each
  other or with the player.
- Physics (`native/softbody.h`): BeamNG's collision triangles (`triangles`, NONCOLLIDABLE skipped) in
  an optional `TRI1` section (Covet 413, Pessima 452, D-Series 448); a hit carves only when the car
  itself moved into a face that does not face up (`carveRadius`, `pushSpeed`); nodes inside solids led
  out (`World::exitDir`, at most 3 m/s); tyre contact = the solid cells in the tyre's disc, rolling on
  the deepest one facing up (within 66 degrees of the car's up: the ground, or a kerb edge up to about
  half the radius), the deepest facing elsewhere a plain push. The "facing up" rule is this session's:
  rolling on a wall a front wheel was pressed into gave the weight on that wheel no grip and its drive
  went up the wall; with the open differential the other wheel spun and a Pessima wreck could not
  back off the wall (friction of its nose in the hole it broke; with the wall removed it reversed).
  `stepTogether` runs touching cars on common substeps with node-on-triangle contacts both ways
  (`buildContacts` every 8 substeps, `solveContacts`, `kTriThick` 5 cm); `rayCar` for the player.
- Steering: BeamNG's hydro `inRate`/`outRate` move the hydro's length ratio every physics step
  (`gamedata/lua/vehicle/hydros.lua`), not the input. v73 applied the Covet's 1.25/s to the input:
  0.8 s to full lock, 1.6 s lock to lock. Now `stepBegin` sets `steerRate` = rate / extent (Covet
  1.25 / 0.135 = 9.3/s, full lock in 0.11 s) and every substep moves the command by it: moving it
  once a frame was a 4% length step in one substep, the steering hydros broke and the car stopped
  steering (desktop: heading change 0 deg). The glue eases the touch buttons (`steerFilter`: 4/s
  out, 8/s back, so full lock in 0.25 s; BeamNG's keyboard filter is 1.3-1.8/s for these cars).
  Hydros fed by something else steered too: the D-Series' tailgate struts (`inputSource`
  "tailgate", up to 2.15 times their length). The converter now writes each hydro's input byte
  (0 steering, 1 other) and the physics holds the others at rest length.
- Glue (`native/softbody_glue.h`): a grid and shape tags per car (`gGrids`, beside `gCars`); cars
  whose boxes (+0.3 m + speed x dt) meet run with `sb::stepTogether`, the rest alone; impacts through
  `carveRadius` / `pushSpeed`, at most 3 carves a car a frame; a car whose middle falls below y -120
  is removed ("fell out of the world"); harness: `stat` adds `steer`, `carhits` (since spawn) and the
  node `box`, `drive t s [b] [car]`, `face x z`.
- Player (`native/fp_shim.cpp`): `rayMove` = the level's ray, then `sbg::rayCars` (each car's box
  culled first); a ray down meets a car only below the feet (movement.h's ground search starts above
  step height, so a bumper sliding under the feet lifted the player onto the bonnet and the roof);
  `sbg::pushFromCars` every frame near a car with rays from 0.15 m up (movement.h's `pushOut` starts
  at 0.5 m). The chase camera and the exit use `ray` (the level only).

## Tests (v74)
- Desktop `test_softbody`, all three cars (logs `logs/first-person/v74/`): settle, park, 0-80 km/h,
  steer (27.7 / 28.3 / 25.7 deg in 1.5 s from about 80 km/h), the 50 km/h crash; collisions: the
  carving rule; the wreck, now held on the brakes through its rebound, then 3 s of full throttle and
  2 s of full lock against the wall it broke: wall carved, floor intact, lowest node 0.07 / 0.06 /
  0.16 m, then it backs 35.7 / 25.5 / 23.1 m in 4 s; started 15 cm into the ground (78 / 103 / 81
  nodes): all led out; the 10 cm kerb at half throttle climbed (tyres 17 / 19 / 18% into its face);
  a 30 km/h rear-end: centres 3.63 / 4.28 / 4.66 m apart at closest (cars 3.92 / 4.53 / 4.96 m),
  the parked car shoved to 16-17 km/h; the player's rays meet side, roof and tyre, miss beside it.
- Engine `rh_softbody.py`, all three cars, 37 checks each, all pass: as v73 (spawn, settle, drive,
  brake, blast, mesh renderer); steering at full lock 0.27 s after the button (v73 would be at a
  third of it), heading change in the 1.5 s full-lock test 41.2 / 37.7 / 18.1 deg (v73: 36 / 33 /
  17); collisions: the player walks into a parked car and stops 0.2-0.4 m from its back, on the
  ground; car 0 driven into the standing player at half throttle shoves them 0.8-1.8 m (mostly
  aside: they stood on its centre line), never inside it, never lifted; car 0 into car 1 at 35.5 /
  33.4 / 31.2 km/h: centres never closer than 3.60 / 4.32 / 4.67 m, deepest overlap 0.22 / 0.17 /
  0.25 m, car 1 shoved 6.6 / 6.7 / 3.5 m; car 2 into the wall at x 28.5 (facing west, a 35 cm kerb
  at its foot) at 26.8 / 24.9 / 25.6 km/h, then 3 s more on full throttle: lowest node 1.72 / 1.55 /
  1.77 (ground 1.60), backs away 6.9 / 7.3 / 5.4 m. Frames: `logs/first-person/v74/evidence/`.
- `make -i test APK_DIR=<hard-linked copy> SB_CAR=hatch.sbc` (`logs/first-person/v74/make-test.txt`):
  every desktop suite passes; the shim links with 58 hooks on all four ABIs; render tests startup,
  autodetect, lights, lines, the Spawn panel by touch and the Covet's soft-body run (37 checks) pass;
  rh_upscale (GSR) and rh_shadows ("Off" and "smooth") fail from this sandbox's Mesa as in v72/v73
  (v75 found the real cause, the harness: see the environment recipe).
- APK `Breakdown-zylxdev-FirstPerson-v74.apk`: 101,757,074 bytes, sha256 a95dae4f...c92d81eb,
  `apksigner verify` (v1 + v2) and `zipalign -c -p 4` pass, cert 7e519bac...92dccb (installs over
  v71-v73). Against v73: 8 entries changed (the three cars, four shims, `hud.lua` label v74), the
  other 459 identical. Only the x86_64 build runs here.

## Next steps
1. Phone test of v74 (Spawn > Soft-body car): spawn two cars and drive one into the other; drive
   into a wall and hold GAS, then reverse out; walk into a parked car; the steering (< >) at low and
   high speed; an FPS-overlay screenshot while two cars touch (they then run together at the higher
   substep rate, so a crash costs both cars' physics in one group).
2. Open: rockets and bullets go through soft-body cars (they use the engine's raycast; the shim
   would have to test `sb::rayCar` where it handles their hits); the player is pushed once a frame,
   so a car faster than about 18 m/s can pass through them; a car rammed into a hole it broke can
   still wedge there; cars converted before v74 load without collision triangles (convert again).

# v73 (2026-11-28): BeamNG's own car models
- The user asked for BeamNG's car models instead of v72's voxel cars, crashing as in BeamNG, drawn
  by Breakdown's renderer. A car is now BeamNG's flexbody meshes and textures: every vertex is bound
  to three physics nodes (as a BeamNG flexbody vertex is) and bent on the GPU each frame from the
  node positions (`native/softbody_gl.h`), so panels dent, crumple and tear as the node-and-beam
  structure does. The physics is v72's, unchanged.
- Graphics Low and up: drawn into the engine's G-buffer right after the voxel world, so the engine
  lights it like the world (sun, ambient, reflections, lamps, fog) and its TAA gets motion vectors.
  Graphics VeryLow (mesh renderer): drawn forward with the light and tone curve the particles get.
- `.sbc` version 2 (`MSH1` section, `tools/beam_render.py`): ETC2 sRGB textures with mips (1024 /
  512 / 256 px by the area a material covers), materials, skinned vertices, submeshes. Version 1
  (voxel) cars are refused by the game and by `tools/softbody_assets.py`. Covet 53,841 triangles,
  8.7 MB; Pessima 74,099, 10.7 MB; D-Series 79,712, 11.2 MB.
- Back faces are culled unless BeamNG marks the material `doubleSided` (in these cars only the tyre,
  `tire_01a`), as BeamNG draws them. Drawing both sides made each window's outer glass and its
  inner glass layer fight for pixels: dark speckles on the windscreen with Graphics VeryLow.
- The APK is v72 plus the four shims, the three cars (now meshes) and `hud.lua` (label v73); same
  key (cert 7e519bac...92dccb), so it installs over v72 and v71.

## Tests (v73)
- Desktop: `test_softbody` passes for all three cars (settle, park, 0-80 km/h, steer, 50 km/h crash,
  the mesh whole and crumpled); `test_softbody_gl` passes on headless Mesa (G-buffer outputs, ETC2
  texture, glass, cutout, two-sided and culled one-sided panels, bending, motion, forward path,
  nothing drawn under the car (v88: no contact shadow), every GL state put back).
- `rh_softbody.py` in the real x86_64 engine passes for all three cars on both renderers: refused on
  clutter, spawned, settles undamaged, drawn as its BeamNG mesh (every triangle submitted) in the
  G-buffer and forward, full throttle 1.6 s (Covet 21.5 km/h, Pessima 20.1, D-Series 17.8), brakes
  to a stop, steers (36 / 33 / 17 degrees), a blast dents and moves it; mesh renderer: a second car on
  top refused, survives a blast. Frames: skill ZIP `logs/first-person/v73/evidence/`.
- `make -i test APK_DIR=<hard-linked copy> SB_CAR=hatch.sbc` (skill ZIP
  `logs/first-person/v73/make-test.txt`): every desktop suite passes, `test_softbody_gl` included, and
  the shim links with 58 hooks on all four ABIs; render tests startup, autodetect, lights, lines, the
  Spawn panel by touch and the Covet's soft-body run pass. As in v72, rh_upscale (two GSR checks) and
  rh_shadows fail from this sandbox's Mesa: the engine alone already moves a body's shadow here
  (0 -> 515 texels where it lands), so "Off" fails, and "on"/"smooth" must beat that number and tie
  it this run (v72's run: 493, so they passed; the shim from before the soft-body work, `7a15144`,
  failed "smooth" the same way at 505 against 509).
- APK: 101.7 MB, `apksigner verify` (v1 + v2) and `zipalign -c -p 4` pass, cert 7e519bac...92dccb.
  Against v72: 8 entries changed (the three cars, four shims, `hud.lua`), the other 459 identical.
- Only the x86_64 build runs here; the other three ABIs are built from the same code (the render
  hooks are found by symbol on every ABI) but not run.

# Environment and debugging (all versions)

## Environment recipe (fresh sandbox, about 15 min)
- apt: lua5.1 liblua5.1-0-dev libegl1 libgles2 libegl-dev libgles-dev libgl1-mesa-dri mosquitto gdb
  apksigner zipalign p7zip-full; pip (`--break-system-packages`): numpy pillow scipy fonttools
  cryptography etcpak. NDK r27c unzipped to `/opt/ndk/android-ndk-r27c` (the Makefile default).
- `gh release download BeamTD -R vrtxqz-pixel/BeamTD` (6.9 GB, about a minute), then
  `tools/v42_from_build.py <v71 or later APK> /tmp/apk/x` and `tools/base_from_build.py <same APK>
  base.apk` (the base `package_apk.py` takes instead of the v4.2 APK).
- `signing/` from the skill ZIP -> `first-person/.signing/` (git-ignored; never commit it).
- Cars: `7z x gamedata.7z.001 gamedata/content/vehicles/{hatch,pessima,pickup,super,etkc,common}.zip` (solid
  archive, a few minutes), unzip each into its own folder, then
  `python3 tools/beam_convert.py --root <car folder> --root <common folder> --vehicle hatch -o hatch.sbc
  --report hatch.json` (15-30 s a car; v98: the Bolide `--vehicle super --config 350.pc`, the K-Series
  `--vehicle etkc --config kc6t_M.pc`). `.sbc` files never go into git or the skill ZIP.
- Sounds (v76): also extract `gamedata/gameengine.zip` (BeamNG's FMOD banks) and add `--audio
  gameengine.zip` (about 25-35 s a car); needs apt `ffmpeg libvorbis0a libogg0` and pip `fsb5`.
  Captured mixes (`sb audio ... file.wav`) hold BeamNG's audio: keep them out of git and the ZIP.
- `make all`; full tests: hard-link `/tmp/apk/x` to another folder, move `/tmp/apk/x/classes.dex`
  aside (it is the already-patched DEX, so test_picker_dex's "unchanged" comparison would fail), then
  `make -i test APK_DIR=<copy> SB_CAR=<hatch.sbc>` and read the log for errors (`-i`: the known
  environment failures do not stop the later checks).
- Make that APK_DIR from the v71 APK: an APK that bundles cars (v72 on) adds them to the Spawn
  catalog beside SB_CAR, so rh_spawnui (2 checks) and rh_softbody ("1 in the catalog") fail.
- rh_upscale and rh_shadows did not fail from v72 to v74 because of Mesa: the first-person HUD in
  such an APK_DIR applies the saved options when the level starts, over the harness's RH_UPSCALE and
  RH_SHADOW_MODE, so GSR never ran and all three shadow runs were On. Since v75 both scripts set the
  registry too (RH_SET), and both pass.
- Package: `make apk-assets BUNDLED_MODS=<russian-town-winter.tdmod from the previous APK>
  HAND_PNG=<skill user-data/crosshair-hand.png> SOFTBODY_CARS="hatch.sbc pessima.sbc pickup.sbc super.sbc etkc.sbc"` (v98: five cars),
  then `python3 tools/package_apk.py base.apk build build/apk_assets <out.apk>`; check with
  `apksigner verify --print-certs` and `zipalign -c -p 4`.
- The tool runner stops a background command at its time limit: start long harness runs with
  `setsid nohup sh -c '...' &` and read their logs. `pkill -f` patterns match the shell running them
  if the same command line names the target (e.g. `render_run.cpp`): kill in a separate command.
  Harness runs share the engine's `files/softbody`: run them one at a time.

## Debug
- Harness `fp_debug_mod("sb ...")`: spawn, stat [i] (`drawn` cars, `tris` of the last frame, `steer`,
  `carhits`, the node `box`), drive t s [b] [car], enter, face x z, boom, boomat, shadow 0|1, grid,
  dumpgrid; desktop replay `SB_GRID=<dump> SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1]`;
  `test_softbody car.sbc out.ppm` draws the crashed mesh from the side; `SB_TRACE=1 test_softbody`
  also prints the wheels and the nodes in the wall when the wreck does not back away.
- Test level street: clear lane x 19.8-22.2, z -27..11 (ground 1.6); clutter at x 20, z -18; a
  wall facing west at x 28.5, z -41.5..-31.5, with a 35 cm kerb at its foot and open ground west of
  it (rh_softbody's wall crash starts at x 18, z -36.5). `sb dumpgrid` a box, then map it offline to
  find such places.
