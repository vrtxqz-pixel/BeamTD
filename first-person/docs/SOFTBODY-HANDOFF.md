# BeamTD soft-body cars: handoff (2026-11-28, v72)

## Where things are
- Repo `vrtxqz-pixel/BeamTD` (private). Branch `hoplite/thespiai-689af0dd` holds the first soft-body
  session (`hoplite/himera-aa51cff1`, commits `aa6657a`..`2986d93`) plus this round; draft PR to
  `main`. Keep PRs and new releases drafts; never merge or publish; leave `kvn.lua` unchanged.
- Release `BeamTD` (made by the user): the v71 APK, BeamNG's data (`gamedata.7z.001`-`.005`, a 2021
  build: `gamedata/content/vehicles/*.zip`) and the v71 skill ZIP (holds the signing key).
- Draft release `FIRSTPERSON_BETA72`: `Breakdown-zylxdev-FirstPerson-v72.apk` + the v72 skill ZIP
  (holds the signing key: keep it a draft).

## v72: the first APK with soft-body cars (not run on a phone)
- The v71 APK plus the soft-body shim and three bundled cars in `assets/softbody/` (default
  configuration each): Ibishu Covet (`hatch`), Ibishu Pessima (`pessima`), Gavril D-Series
  (`pickup`). Build label v72; same key (cert 7e519bac...92dccb), so it installs over v71. Against
  v71: 4 files added (the cars and `cars.txt`), 5 changed (the four shims and `hud.lua`), the other
  458 byte-identical (engine, manifest, DEX, Russian Town Winter, the user's hand image).
- Desktop `test_softbody` passes for all three cars (settle, park, 0-80 km/h, steer, 50 km/h crash).
- `rh_softbody.py` in the real x86_64 engine passes for all three cars on both renderers: refused
  on clutter, spawned, settles undamaged, full throttle 1.6 s (Covet 21.5 km/h, Pessima 20.1, D-Series
  17.8), brakes to a stop, steers (36 / 33 / 17 degrees), a blast dents and moves it; mesh renderer:
  spawned, a second car on top refused, survives a blast.
- Fixed this round: on the mesh renderer the level's physics first steps at frame 110 in this
  harness, so the test's spawn at fixed frame 60 was always refused ("ground 0.00" = `gPhysScene`
  still null). render_run's mod script now takes `+<n>` lines (n frames after the level's first
  physics step, from `fp_debug_scene`) and its own `shot` and `end` commands; rh_softbody uses them.
- `rh_shadows.py`: "Off (the engine alone)" fails the same way with the shim from before the soft-body
  work (`7a15144`): the engine alone moves the shadow here (407 -> 91 texels where it was, 0 -> 509
  where it is). This environment, not our change. Logs: skill ZIP `logs/first-person/v72/`.
- Full `make -i test SB_CAR=hatch.sbc`: passes except the two environment failures (see below).

## make test (v72)
`make -i test APK_DIR=<hard-linked copy> SB_CAR=hatch.sbc` (log: skill ZIP
`logs/first-person/v72/make-test.txt`): every desktop suite passes and the shim links with 58 hooks
on all four ABIs; render tests startup, autodetect, lights, lines, the Spawn panel by touch and the
Covet's soft-body run pass. Two fail, the same as without the soft-body code: rh_upscale (two GSR
checks) and rh_shadows ("Off (the engine alone)"), this sandbox's Mesa 25.2.8.

## Next steps
1. Phone test of v72: pause > Spawn > Soft-body car > each car; walk up, DRIVE; GAS, BRAKE (reverses
   once stopped), STOP, < > steer, EXIT; a crash into a wall; a bomb beside a parked car. Ask for an
   FPS-overlay screenshot (Options > Extra > FPS overlay) while driving: a car costs about 4 ms of a
   desktop core per frame at 3,200-3,400 Hz; nobody has measured a phone.
2. If it is slow, measure before changing anything (FPS overlay); candidates: a lower substep rate
   for a car (converter `rate_hz`), fewer cars at once (at most 3 now).
3. Open: holding GAS with full steering into a wall after a crash makes a few crushed nodes jitter at
   the 60 m/s node-speed cap (bounded; braking stops it; cause not found: not torsion bars, not
   aligned springs, damping was one cause and is fixed by per-node damper scaling). 32-bit builds draw
   rigid pieces (no dents). Single player only.

## Environment recipe (fresh sandbox, about 15 min)
- apt: lua5.1 liblua5.1-0-dev libegl1 libgles2 libegl-dev libgles-dev libgl1-mesa-dri mosquitto gdb
  apksigner zipalign p7zip-full; pip (`--break-system-packages`): numpy pillow scipy fonttools
  cryptography. NDK r27c unzipped to `/opt/ndk/android-ndk-r27c` (the Makefile default).
- `gh release download BeamTD -R vrtxqz-pixel/BeamTD` (6.9 GB, about a minute), then
  `tools/v42_from_build.py <v71 or later APK> /tmp/apk/x` and `tools/base_from_build.py <same APK>
  base.apk` (the base `package_apk.py` takes instead of the v4.2 APK).
- `signing/` from the skill ZIP -> `first-person/.signing/` (git-ignored; never commit it).
- Cars: `7z x gamedata.7z.001 gamedata/content/vehicles/{hatch,pessima,pickup,common}.zip` (solid
  archive, a few minutes), unzip each into its own folder, then
  `python3 tools/beam_convert.py --root <car folder> --root <common folder> --vehicle hatch -o hatch.sbc
  --report hatch.json` (18-30 s a car). `.sbc` files never go into git or the skill ZIP.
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

## Debug
- Harness `fp_debug_mod("sb ...")`: spawn, stat [i], drive t s [b], enter, boom, boomat, grid,
  dumpgrid; desktop replay `SB_GRID=<dump> SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1]`.
- Test level street: clear lane x 19.8-22.2, z -23..7 (ground 1.6); clutter at x 20, z -18.
