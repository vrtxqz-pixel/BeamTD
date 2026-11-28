# Soft-body cars

BeamNG vehicles running BeamNG-style node-and-beam physics inside Breakdown and drawn by the
engine's own voxel renderer. A car is converted once on a computer from the player's BeamNG data
(`tools/beam_convert.py` → `.sbc`), then spawned from the Spawn panel like any other vehicle.
Converted cars and BeamNG's data are never kept in git.

## How it works

| Part | Where |
| --- | --- |
| JBeam reader: parts, slots, variables, nodes, beams, hydros, torsion bars, slide nodes, wheels, powertrain | `tools/beam_jbeam.py` |
| Collada meshes and materials, read incrementally | `tools/beam_mesh.py` |
| Converter: physics tables, substep rate, mesh voxelized into pieces bound to nodes, palette | `tools/beam_convert.py` |
| Simulation (engine independent): beams with plastic deformation and breaking, shocks, support beams, steering hydros, anti-roll bars, rails, tyres, automatic gearbox | `native/softbody.h` |
| The game: spawning, drawing, world collision, driving, camera, blasts | `native/softbody_glue.h` (included by `native/fp_shim.cpp`) |

- **Physics.** Symplectic Euler at the rate the converter picks for the car's stiffest mode
  (3,400 Hz for the Covet), run inside the engine's physics step. Crash-only stiffness is kept
  stable at load time: each node's dampers are scaled to the explicit limit, torsion bars are capped
  per node, and tyre and node speeds are bounded.
- **Drawing.** Each piece of the car is an engine voxel shape on one static body, posed every step
  from the best-fit rotation of its nodes. A piece whose voxels have moved off their cells is
  voxelized again and re-uploaded (`VoxelRenderer::uploadShape` or `Es2Scene::buildShape`), so dents
  appear as they happen. Wheels are one shape each, turned by their spin.
- **World.** Every frame the level's shapes around a car are sampled into a 10 cm grid. Nodes collide
  with it; tyres ray-cast against it. Hard hits (over 9 m/s) carve the level like the built-in cars
  do, and loose bodies are pushed.
- **Spawning.** The car is placed on the highest ground under its wheels and is refused where any of
  the level (or another soft-body car) would be inside it more than 12 cm above the tyres; the Spawn
  panel tries a few spots around the one in front of the player.

## Converting a car

1. Extract the BeamNG data (the release's `gamedata.7z.001`–`.005`) with 7-Zip, then extract the
   vehicle's ZIP and `common.zip` from `content/vehicles/` into one folder each, so that each holds a
   `vehicles/` directory.
2. Convert (Python 3 with numpy):

   ```sh
   python3 tools/beam_convert.py --root <vehicle folder> --root <common folder> --vehicle hatch -o hatch.sbc --report hatch.json
   ```

   `--config` picks a `.pc` configuration (default: the vehicle's default), `--paint` one of its
   colours, `--voxel` the voxel size (0.05 m). The Covet takes about 30 s and 1.1 MB.
3. Either bundle it into the APK (`make apk-assets SOFTBODY_CARS="hatch.sbc ..."`, listed in
   `softbody/cars.txt`), or copy the `.sbc` to the app's `files/softbody/` folder on the phone.

Cars appear in the Spawn panel under **Soft-body car**. Walk up to one and press **DRIVE**; **GAS**,
**BRAKE** (reverses once stopped), **STOP** and **< >** steer, **EXIT** leaves. The HUD shows the
speed and the car's health (from how far its beams have bent); at 0 the engine is dead.

## Testing

- `make test SB_CAR=hatch.sbc`: `tools/test_softbody.cpp` (a synthetic car, then the real car
  settling, parking, accelerating, steering and hitting a wall) and `tools/harness/rh_softbody.py` in
  the real x86_64 engine on both renderers. Without `SB_CAR`, only the synthetic car runs.
  `rh_softbody.py` times its steps from the level's first physics step (render_run's `+<n>` script
  lines): the mesh renderer's level takes over 100 frames to load in the harness.
- Harness commands through `fp_debug_mod("sb ...")`: `spawn`, `stat [i]`, `drive t s [b]`, `enter`,
  `boom`, `boomat`, `grid`, `dumpgrid`.
- A level's ground as the game samples it can be replayed on the desktop:
  `sb dumpgrid x0 y0 z0 x1 y1 z1 file` in the harness, then
  `SB_GRID=file SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1] build/test/test_softbody car.sbc`.

## Limitations

- Single player: other phones do not see soft-body cars, and they do not collide with each other.
- About 4 ms of a desktop core per car per frame at 3,400 Hz; at most 3 cars. Phone cost is
  untested.
- Dents are redrawn on 64-bit phones only; 32-bit builds draw rigid pieces.
- Holding GAS with full steering into a wall after a crash can make a few crushed nodes jitter
  (bounded, the car stays together).
- Converted and tested so far (desktop and engine harness, default configuration each): the Ibishu
  Covet (`hatch`), the Ibishu Pessima (`pessima`) and the Gavril D-Series (`pickup`).
