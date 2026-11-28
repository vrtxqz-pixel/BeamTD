# Soft-body cars

BeamNG vehicles running BeamNG-style node-and-beam physics inside Breakdown, drawn as BeamNG's own
meshes by the game's renderer. A car is converted once on a computer from the player's BeamNG data
(`tools/beam_convert.py` → `.sbc`), then spawned from the Spawn panel like any other vehicle.
Converted cars and BeamNG's data are never kept in git.

## How it works

| Part | Where |
| --- | --- |
| JBeam reader: parts, slots, variables, nodes, beams, hydros, torsion bars, slide nodes, wheels, powertrain | `tools/beam_jbeam.py` |
| Collada meshes (positions, normals, uvs) and materials, read incrementally | `tools/beam_mesh.py` |
| Render mesh: vertices bound to nodes, texture stages baked to ETC2, the MSH1 section | `tools/beam_render.py` |
| Converter: physics tables, substep rate, the mesh, the file | `tools/beam_convert.py` |
| Simulation (engine independent): beams with plastic deformation and breaking, shocks, support beams, steering hydros, anti-roll bars, rails, tyres, automatic gearbox | `native/softbody.h` |
| Drawing: the mesh bent on the GPU, into the engine's G-buffer or forward; contact shadow | `native/softbody_gl.h` |
| The game: spawning, world collision, driving, camera, blasts, the draw hooks | `native/softbody_glue.h` (included by `native/fp_shim.cpp`) |

- **Physics.** Symplectic Euler at the rate the converter picks for the car's stiffest mode
  (3,400 Hz for the Covet), run inside the engine's physics step. Crash-only stiffness is kept
  stable at load time: each node's dampers are scaled to the explicit limit, torsion bars are capped
  per node, and tyre and node speeds are bounded.
- **The mesh.** Every vertex of BeamNG's meshes is bound to three nodes the way BeamNG binds a
  flexbody vertex: `p = n0 + c0 e1 + c1 e2 + c2 e3` with `e1 = n1 - n0`, `e2 = n2 - n0`,
  `e3 = (e1 × e2) / √|e1 × e2|`. Its normal is carried as a covector `m = (e1·n, e2·n, e3·n)`, so the
  bent normal is `m0 (e2 × e3) + m1 (e3 × e1) + m2 (e1 × e2)` (the frame's inverse transpose). The
  converter checks that the binding gives back every vertex and normal at rest. Wheel meshes are
  bound to three pseudo-nodes at their hub (centre, centre + axle, centre + spoke) that turn with
  the wheel. So the panels crumple, bend and tear exactly as the node-and-beam structure does.
- **Drawing.** Each frame the car's node positions (this frame's and the last frame's) go into a
  small float texture; the vertex shader bends the mesh from it. With the engine's deferred
  renderer (Graphics Low and up) the car is drawn into the engine's G-buffer right after the voxel
  world (`VoxelRenderer::render`, hooked), with the voxel shader's outputs: linear albedo, material
  (reflectivity, shininess, metallic, emissive), normal and motion. The engine then lights it like
  the world: sun with the voxel shadow volume, ambient, reflections, lamps and fog. With the mesh
  renderer (Graphics VeryLow) it is drawn forward before the particles, with the light and tone
  curve the particles get (`ParticleRenderer::ForwardLight`). As in BeamNG, back faces are culled
  unless the material is `doubleSided` (one material in each of the three cars): a window's outer
  glass and its inner layer are separate one-sided surfaces, and drawing both from outside made them
  fight for the same pixels (dark speckles on the mesh renderer). A two-sided panel's normal turns
  towards the viewer.
- **Materials.** Each BeamNG material's texture stages (the paint layer included, in the car's paint
  colour) are baked into one sRGB ETC2 texture with its mips: 1024 px for materials covering more
  than 2 m², 512 above 0.25 m², else 256. Its alpha is the opacity on glass, the coverage on
  alpha-tested materials, and elsewhere how much of the texel is paint, which is glossier than the
  trim around it. Glass is drawn opaque, darkened by its opacity, with the engine's own glass
  material (reflectivity 0.1, shininess 1): dark windows that reflect the sky. Lamps, which BeamNG
  fills in at run time, get their lens colour (clear, amber, red).
- **Contact shadow.** The car is not in the engine's voxel shadow volume, so it casts no shadow of
  its own. A soft patch on the plane under its tyres darkens what is below it (the G-buffer's
  albedo only, so the engine's light falls on darker ground; the colour with the mesh renderer).
  It is left out while the car is airborne or on its side.
- **World.** Every frame the level's shapes around a car are sampled into a 10 cm grid. Nodes collide
  with it; tyres ray-cast against it. Hard hits (over 9 m/s) carve the level like the built-in cars
  do, and loose bodies are pushed. The car itself is not an engine body.
- **Spawning.** The car is placed on the highest ground under its wheels and is refused where any of
  the level (or another soft-body car) would be inside it more than 12 cm above the tyres; the Spawn
  panel tries a few spots around the one in front of the player.

## Converting a car

1. Extract the BeamNG data (the release's `gamedata.7z.001`–`.005`) with 7-Zip, then extract the
   vehicle's ZIP and `common.zip` from `content/vehicles/` into one folder each, so that each holds a
   `vehicles/` directory. A car that borrows textures from another vehicle (the Covet's engine uses
   the Sport Coupe's) needs that vehicle's folder as one more `--root`; without it those parts are a
   dark neutral colour.
2. Convert (Python 3 with numpy, scipy, Pillow and etcpak):

   ```sh
   python3 tools/beam_convert.py --root <vehicle folder> --root <common folder> --vehicle hatch -o hatch.sbc --report hatch.json
   ```

   `--config` picks a `.pc` configuration (default: the vehicle's default), `--paint` one of its
   colours. The Covet takes about 15 s and makes 8.7 MB (54k triangles, 6.3 MB of textures); the
   report lists every material, its texture size and how far the binding is from the mesh.
3. Either bundle it into the APK (`make apk-assets SOFTBODY_CARS="hatch.sbc ..."`, listed in
   `softbody/cars.txt`), or copy the `.sbc` to the app's `files/softbody/` folder on the phone.
   Cars converted before version 2 (voxels) are refused with a message to convert them again.

Cars appear in the Spawn panel under **Soft-body car**. Walk up to one and press **DRIVE**; **GAS**,
**BRAKE** (reverses once stopped), **STOP** and **< >** steer, **EXIT** leaves. The HUD shows the
speed and the car's health (from how far its beams have bent); at 0 the engine is dead.

## Testing

- `make test SB_CAR=hatch.sbc`: `tools/test_softbody.cpp` (a synthetic car, then the real car
  settling, parking, accelerating, steering and hitting a wall, with its mesh checked whole and
  crumpled; `test_softbody car.sbc out.ppm` draws the crashed mesh from the side),
  `tools/test_softbody_gl.cpp` (the renderer on headless Mesa with a synthetic car: G-buffer
  outputs, a texture, glass, a cutout, a two-sided panel from behind and a one-sided one culled,
  bending and motion, the forward path, the contact shadow, every GL state put back; needs no
  BeamNG data) and `tools/harness/rh_softbody.py`
  in the real x86_64 engine on both renderers. Without `SB_CAR` the real-car checks are skipped.
  `rh_softbody.py` times its steps from the level's first physics step (render_run's `+<n>` script
  lines): the mesh renderer's level takes over 100 frames to load in the harness.
- Harness commands through `fp_debug_mod("sb ...")`: `spawn`, `stat [i]` (with `drawn` cars and
  `tris` of the last frame), `drive t s [b]`, `enter`, `boom`, `boomat`, `shadow 0|1`, `grid`,
  `dumpgrid`.
- A level's ground as the game samples it can be replayed on the desktop:
  `sb dumpgrid x0 y0 z0 x1 y1 z1 file` in the harness, then
  `SB_GRID=file SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1] build/test/test_softbody car.sbc`.

## Limitations

- Single player: other phones do not see soft-body cars, and they do not collide with each other.
- About 4 ms of a desktop core per car per frame for the physics at 3,400 Hz; at most 3 cars.
  Drawing is 54k-80k triangles per car. Phone cost is untested.
- The car casts only its contact shadow (it is not in the voxel shadow volume); the ground under it
  is darkened on a plane through its tyres, so on a step or a slope's edge the patch can float or be
  cut off. Glass is opaque (as the engine's own glass): the cabin is not seen through the windows.
- Holding GAS with full steering into a wall after a crash can make a few crushed nodes jitter
  (bounded, the car stays together).
- Converted and tested (desktop and engine harness, default configuration each): the Ibishu Covet
  (`hatch`), the Ibishu Pessima (`pessima`) and the Gavril D-Series (`pickup`).
