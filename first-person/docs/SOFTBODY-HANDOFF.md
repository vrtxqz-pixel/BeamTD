# BeamTD soft-body cars: handoff (2026-11-28)

## Where things are
- Repo `vrtxqz-pixel/BeamTD`, branch `hoplite/himera-aa51cff1` (pushed). Commits: `aa6657a` import v71
  sources, `ebfd6b7` converter + `tools/v42_from_build.py`, `7a15144` `native/softbody.h` + desktop test,
  `0377795` soft-body cars in the game (`native/softbody_glue.h`, wired in `native/fp_shim.cpp`),
  `d2adc39` docs (`first-person/docs/SOFTBODY.md`) + harness isolation. No PR or release made yet
  (keep any PR/release a draft; never merge or publish; leave `kvn.lua` unchanged).
- This ZIP: `source/` = the branch at `d2adc39`; `converted-cars/` = hatch (Ibishu Covet), pessima
  (Ibishu Pessima), pickup (Gavril D-Series) `.sbc` + converter reports (made from the BeamNG gamedata,
  never commit them); `evidence/` = engine screenshots; `logs/` = last test logs.

## What works (verified in the real x86_64 engine harness under Mesa, and desktop tests)
- Spawn panel lists cars ("Soft-body car"); in-front spawn with a fit check (refuses clutter or another
  soft-body car inside the car's volume; tries nearby spots); car rendered as engine voxel shapes,
  dents re-voxelized/re-uploaded on both renderers (voxel and ES2 mesh).
- Settles undamaged, drives (21.5 km/h after 1.6 s), brakes to a stop, steers, chase camera + vehicle
  HUD (GAS/BRAKE/STOP/< >/EXIT, km/h, health; engine dead at 0 health), blasts dent and throw it,
  hard hits carve the level. A 32 km/h wall crash is stable once the player brakes.
- Desktop `test_softbody` passes for all three cars (settle, park, 0-80 km/h, steer, 50 km/h crash).
- `make test` (with SB_CAR): all desktop suites pass, ABI link check OK on 4 ABIs (58 hooks).

## Not finished / known issues
1. `make test` render-test: `rh_upscale.py` FAILS (GSR pass not taken) — also fails with the shim from
   before any soft-body change (commit 7a15144), so it's this environment (Mesa 25.2.8), not ours.
   `rh_shadows.py` (moving shadows) FAILED 3 checks incl. "Off (the engine alone)" — NOT yet checked
   against the pre-change shim; check that first (build 7a15144 x86_64 into another OUT and rerun).
   lights, lines, spawn-panel UI tests pass.
2. `rh_softbody.py` after its last edit (steer window 1.5 s, mesh spawn at frame 60, second-car check)
   was interrupted before printing; the earlier run passed all but those two, which were then fixed.
   Re-run: `LD_LIBRARY_PATH=build/harness:build/lib/x86_64 python3 tools/harness/rh_softbody.py
   build/rh/render_run build/lib/x86_64/libTeardownPerfTest_Recompile.so build/rh/assets_fp
   build/rh/assets_fp_q0 build/rh/softbody <hatch.sbc>` (absolute paths are safest).
   Then run it for pessima.sbc and pickup.sbc too (only desktop-tested so far).
3. Holding GAS + full steering into a wall after a crash makes a few crushed nodes jitter at the
   60 m/s node-speed cap (bounded; braking stops it). Root cause not found (not torsion bars, not
   aligned springs; damping was one cause and is fixed by per-node damper scaling).
4. APK not built yet. Steps: make a v4.2-style base from the v71 APK (rename manifest package
   `com.breakdown.zylxdev`->`com.reteardown.xaview` and label `Breakdown`->`Teardown Mobile` with
   `tools/rename_package.py`'s `rename_manifest_package`), put the skill ZIP's
   `import-reteardown-village/signing/{key.pem,cert.der}` in `first-person/.signing/` (it IS the v71
   release key, so the APK updates the installed app), then
   `make apk-assets SOFTBODY_CARS="hatch.sbc pessima.sbc pickup.sbc"` and
   `python3 tools/package_apk.py <base.apk> build build/apk_assets Breakdown-softbody.apk`.
5. Not tested on a phone: CPU cost (~4 ms/frame per car on a desktop core at 3.4 kHz), 32-bit builds
   draw rigid pieces (no dents), soft-body cars are single-player and don't collide with each other.

## Environment notes
- NDK at `/opt/android-ndk-r27c`; APK_DIR `/tmp/apk/x` rebuilt from the v71 APK with
  `tools/v42_from_build.py`. Its classes.dex is the already-patched one, so `test_picker_dex.py`'s
  "unchanged" comparison fails; run make test with a hard-linked APK_DIR copy and the reference
  `/tmp/apk/x/classes.dex` moved aside (the script skips that comparison when it is missing).
- Use literal command paths (the sandbox blocks `$VAR` as a command and inline interpreter heredocs:
  write scripts to files). Background jobs need setsid/nohup or an explicit timeout.
- Debug: harness `fp_debug_mod("sb ...")`: spawn, stat [i], drive t s [b], enter, boom, boomat, grid,
  dumpgrid; desktop replay `SB_GRID=<dump> SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1]`.
- Test level street: clear lane x 19.8-22.2, z -23..7 (ground 1.6); clutter at x 20, z -18.
