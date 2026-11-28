# v74 work in progress (2026-11-28; stopped early, the user's usage ran out)

Branch `hoplite/thespiai-689af0dd--collisions-wip` (from v73 `4cccb9d`), not in PR #1, nothing
packaged. Converted cars are not kept: run `beam_convert.py` again (it now writes `TRI1`).

## The user's phone test of v73
"Worked really well" (BeamNG's models, crashes). Problems: cars get stuck in walls and objects after
a crash and sometimes clip and fall into the void; soft-body cars do not collide with each other; the
player walks through them. Video frames in the skill ZIP (`logs/first-person/v74-wip/`): the Pessima
hits a garage hedge at 57 km/h, ENGINE DEAD, then sinks through the ground in about a second.

## Causes found
- Every node impact over 9 m/s carved what it hit, the ground too (up to 0.55 m, 8 a frame), judged
  by the node's own speed: crushed nodes ringing at the 60 m/s cap on a parked wreck dug it into the
  floor and walls.
- A node already inside a solid cell was ignored, so it passed through floors.
- Tyre contact was 5 rays within 40 degrees of down: a kerb or wall ahead was invisible until the
  tyre had sunk 40-45% of its radius into it; wheels went into walls up to the hub.
- Nothing collided cars with each other or with the player.

## Done (compiles; desktop tests)
- `beam_jbeam.py` / `beam_convert.py`: BeamNG's `triangles` (the collision skin; NONCOLLIDABLE ones
  skipped) in an optional `TRI1` section after `MSH1` (Covet 413, Pessima 452, D-Series 448);
  `softbody.h` reads it (older files load without it).
- `softbody.h`: `Impact.carIn` with `carveRadius` / `pushSpeed` (never carve an upward face; the
  carve speed is capped by the car's own speed into the face); nodes inside solids led out
  (`World::exitDir`, at most 3 m/s); tyre contact = the nearest solid cell in the tyre's disc (the
  deepest is the rolling contact with drive and friction, the deepest facing elsewhere a plain push);
  `step` split into `stepBegin`, `substepsFor`, `throttleIn`, `stepEnd`; `stepTogether` runs touching
  cars on common substeps with node-vs-triangle contacts both ways (`buildContacts` / `contactsFor`
  broadphase every 8 substeps, `solveContacts` impulses, `kTriThick` 5 cm); `rayCar` (triangles and
  tyre cylinders) for the player's rays.
- `test_softbody.cpp`: `testCollisions` (the carve rule; a wreck held on the throttle against a wall
  with carving; a car started 15 cm inside the ground; a kerb, `SB_KERB` / `SB_KERB_T`; a 30 km/h
  rear-end; rays) and a shared `carveFrame` (the replay's `SB_CARVE` uses the new rule).
- Results (logs in the skill ZIP): all three cars: the wall is carved, the floor stays intact, the
  wreck stays on it and backs away; 78-103 sunk nodes all led out; the rear-ended car is shoved to
  16-17 km/h and the centres never come closer than 93% of a car length; rays right. Only failure:
  the Pessima does not climb a 15 cm kerb at half throttle from a stop (a rigid wheel at a step half
  its radius high needs about 6 kN of drive; it has about 2.5 kN).

## Next steps
1. Kerb check: settle on 10 cm (one voxel) at half throttle (`SB_KERB=0.1`). Wreck test: the car
   rebounds about 6 m and sits in neutral while rolling back; hold it (handbrake) through the
   rebound so it is really pinned before the throttle phases.
2. Glue (`native/softbody_glue.h`), not started: grid buffers and shape tags per car (arrays beside
   `gCars`: `s = Slot()` resets a slot); group cars whose boxes (+0.3 m + speed x dt) overlap and run
   them with `sb::stepTogether`; `impacts()` through `sb::carveRadius` / `sb::pushSpeed`, at most 3
   carves a car a frame; remove a car whose origin falls below y -120; `stat` shows `carHits`.
3. Player (`fp_shim.cpp`): `rayMove` (the movement rays) also takes `sb::rayCar` of each car (skip
   cars whose box the ray misses); `mv::pushOut` every frame near a car, so a car driving into a
   standing player pushes them; the chase camera's and exit's rays stay off cars.
4. `rh_softbody.py`: the player walks into a parked car and stops; car 0 driven into car 1; a crash
   into a wall on the throttle stays above the ground.
5. Reconvert the cars, `make test`, label v74, docs (`SOFTBODY.md`: collisions), package, skill ZIP,
   draft release, PR. Later: rockets and bullets do not hit soft-body cars (the engine's raycast).

# BeamTD soft-body cars: handoff (2026-11-28, v73)

## Where things are
- Repo `vrtxqz-pixel/BeamTD` (private). Branch `hoplite/thespiai-689af0dd` holds the first soft-body
  session (`hoplite/himera-aa51cff1`, commits `aa6657a`..`2986d93`), v72 (`079e541`) and v73; draft
  PR #1 to `main`. Keep PRs and new releases drafts; never merge or publish; leave `kvn.lua` unchanged.
- Release `BeamTD` (made by the user): the v71 APK, BeamNG's data (`gamedata.7z.001`-`.005`, a 2021
  build: `gamedata/content/vehicles/*.zip`) and the v71 skill ZIP (holds the signing key).
- Draft releases `FIRSTPERSON_BETA72` (v72, voxel cars) and `FIRSTPERSON_BETA73` (v73, BeamNG's own
  car models): each an APK plus that version's skill ZIP (holds the signing key: keep them drafts).

## v73: BeamNG's own car models (not run on a phone)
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
  contact shadow, every GL state put back).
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

## Next steps
1. Phone test of v73: pause > Spawn > Soft-body car > each car; look at it (paint, windows, lights,
   wheels), walk up, DRIVE; GAS, BRAKE (reverses once stopped), STOP, < > steer, EXIT; a crash into a
   wall (dents should follow the panels); a bomb beside a parked car. Ask for an FPS-overlay
   screenshot (Options > Extra > FPS overlay) while driving: a car costs about 4 ms of a desktop
   core per frame for the physics, plus drawing 54k-80k triangles; nobody has measured a phone.
2. If it is slow, measure before changing anything (FPS overlay); candidates: a lower texture cap
   in the converter, fewer triangles (BeamNG's lower LODs), a lower substep rate (`rate_hz`), fewer
   cars at once (at most 3 now).
3. Open: holding GAS with full steering into a wall after a crash makes a few crushed nodes jitter at
   the 60 m/s node-speed cap (bounded; braking stops it). The car casts only a contact shadow, not
   one in the voxel shadow volume; glass is opaque. Single player only. Version 1's voxel-piece code
   (`PieceDef`, `visuals`' re-voxelizing, test_softbody's synthetic voxel car) and its empty fields
   in the format remain; a version 2 car has none, so it does nothing.

## Environment recipe (fresh sandbox, about 15 min)
- apt: lua5.1 liblua5.1-0-dev libegl1 libgles2 libegl-dev libgles-dev libgl1-mesa-dri mosquitto gdb
  apksigner zipalign p7zip-full; pip (`--break-system-packages`): numpy pillow scipy fonttools
  cryptography etcpak. NDK r27c unzipped to `/opt/ndk/android-ndk-r27c` (the Makefile default).
- `gh release download BeamTD -R vrtxqz-pixel/BeamTD` (6.9 GB, about a minute), then
  `tools/v42_from_build.py <v71 or later APK> /tmp/apk/x` and `tools/base_from_build.py <same APK>
  base.apk` (the base `package_apk.py` takes instead of the v4.2 APK).
- `signing/` from the skill ZIP -> `first-person/.signing/` (git-ignored; never commit it).
- Cars: `7z x gamedata.7z.001 gamedata/content/vehicles/{hatch,pessima,pickup,common}.zip` (solid
  archive, a few minutes), unzip each into its own folder, then
  `python3 tools/beam_convert.py --root <car folder> --root <common folder> --vehicle hatch -o hatch.sbc
  --report hatch.json` (15-30 s a car). `.sbc` files never go into git or the skill ZIP.
- `make all`; full tests: hard-link `/tmp/apk/x` to another folder, move `/tmp/apk/x/classes.dex`
  aside (it is the already-patched DEX, so test_picker_dex's "unchanged" comparison would fail), then
  `make -i test APK_DIR=<copy> SB_CAR=<hatch.sbc>` and read the log for errors (`-i`: the known
  environment failures do not stop the later checks).
- Package: `make apk-assets BUNDLED_MODS=<russian-town-winter.tdmod from the previous APK>
  HAND_PNG=<skill user-data/crosshair-hand.png> SOFTBODY_CARS="hatch.sbc pessima.sbc pickup.sbc"`,
  then `python3 tools/package_apk.py base.apk build build/apk_assets <out.apk>`; check with
  `apksigner verify --print-certs` and `zipalign -c -p 4`.
- The tool runner stops a background command at its time limit: start long harness runs with
  `setsid nohup sh -c '...' &` and read their logs. `pkill -f` patterns match the shell running them
  if the same command line names the target (e.g. `render_run.cpp`): kill in a separate command.
  Harness runs share the engine's `files/softbody`: run them one at a time.

## Debug
- Harness `fp_debug_mod("sb ...")`: spawn, stat [i] (`drawn` cars, `tris` of the last frame), drive t
  s [b], enter, boom, boomat, shadow 0|1, grid, dumpgrid; desktop replay `SB_GRID=<dump> SB_AT="x
  ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1]`; `test_softbody car.sbc out.ppm` draws the
  crashed mesh from the side.
- Test level street: clear lane x 19.8-22.2, z -23..7 (ground 1.6); clutter at x 20, z -18.
