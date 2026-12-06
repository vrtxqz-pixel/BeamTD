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
| Simulation (engine independent): beams with plastic deformation and breaking, shocks, support beams, steering hydros, anti-roll bars, rails, tyres, automatic gearbox; car against car on BeamNG's collision triangles; rays for the player | `native/softbody.h` |
| Drawing: the mesh bent on the GPU, into the engine's G-buffer or forward | `native/softbody_gl.h` |
| The game: spawning, world collision, cars run together, the player against cars, driving, camera, blasts, the draw hooks | `native/softbody_glue.h` (included by `native/fp_shim.cpp`) |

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
- **World.** Every frame the level's shapes around each car are sampled into a 10 cm grid of its
  own. A node that enters a solid cell is put back on the face it came through, with friction along
  it; a node already inside one (the world changed round it) is led out at up to 3 m/s. Each tyre
  meets the nearest solid cell in its disc: it rolls on the deepest one facing up (the ground, or a
  kerb's edge up to about half its radius), and the deepest facing elsewhere (a wall, the kerb's
  face) pushes the hub back. The car itself is not an engine body.
- **Breaking things.** A hit carves the level only when the car as a whole was moving into the face
  (its speed into it, plus 2 m/s, over 9 m/s), never an upward face (BeamNG leaves the ground alone),
  and at most 3 holes a car a frame; loose bodies are pushed no faster than the car came at them.
  v73 judged by each node's own speed, so crushed nodes ringing at the speed cap on a parked wreck dug
  it through the floor and into walls.
- **Car against car.** BeamNG's collision skin (the JBeam `triangles`, the `TRI1` section) is kept.
  Cars whose boxes meet (grown by 0.3 m and how far they move in the frame) run together on the same
  substeps; every 8 substeps each car's nodes near another car's triangles are listed, and after each
  substep a node closing on a triangle closer than 5 cm is stopped against it (an impulse shared with
  the triangle's three nodes, with friction), both ways round, as BeamNG collides vehicles.
- **The player.** The player's movement rays also meet the cars' collision triangles and tyres, so
  the player walks up to a car and stops, and can stand on one; standing near a car, the player is
  pushed out of it every frame, so a car driven into them shoves them along. The chase camera's and
  the exit's rays ignore the cars. A car whose middle falls below y -120 is removed.
- **Steering.** BeamNG's steering hydro rate moves the hydro's length ratio, not the input (a Covet:
  1.25/s over its 0.135 extent, full lock in 0.11 s), every substep. The touch buttons are eased like
  BeamNG's keyboard steering, faster: full lock in 0.25 s, back to the middle in 0.12 s (v73 took
  0.8 s each way). Hydros driven by something else (the D-Series' tailgate struts) are held at rest.
- **Spawning.** The car is placed on the highest ground under its wheels and is refused where any of
  the level (or another soft-body car) would be inside it more than 12 cm above the tyres; the Spawn
  panel tries a few spots around the one in front of the player.

## Glass and sounds (v76)

- **Glass.** BeamNG's translucent window materials are drawn as glass: on Graphics VeryLow alpha
  blended; in the G-buffer dithered by their opacity (a pattern that changes every frame) into the
  albedo and material only, so each kept pixel keeps the depth, normal and motion of what is behind
  it and the engine's TAA, which blends a pixel with its history only within its neighbours' range,
  averages the glass and the cabin behind it. Glass that wrote its own depth and normal stayed a
  visible mesh of dots (the first v76 build; measured in the engine harness: the door window's
  local contrast 9.4 with its glass, 5.7 now, 4.4 with the window gone). Each car draws its opaque
  parts, then its glass. The converter keeps each flexbody's `deformGroup`, `deformMaterialBase` /
  `deformMaterialDamaged`, `deformSound` and `deformVolume`, and each beam's
  `deformationTriggerRatio` (the `DFG1` section: per group its switched materials, keyed
  `material@group`, and its trigger beams). A group goes as in BeamNG's `beamstate.lua`: when any
  of its trigger beams has stretched or shortened past its ratio from its length at spawn, or has
  broken. Then each of its materials switches to the damaged one or disappears: the windshield shows
  BeamNG's cracked glass (its `*_windshield_dmg` crack meshes, hidden until then), side windows and
  lamp lenses fall out in shards (engine particles that bounce: 36 for a window, 12 for a lens), and
  the group's glass sound plays.
- **Sounds** (the optional `SND1` section, `beam_convert.py --audio gameengine.zip`;
  `tools/beam_audio.py` reads BeamNG's FMOD Studio banks: the event paths, the events' instruments
  and crossfade curves, the FSB5 audio in Vorbis, PCM16 and FADPCM). The engine is BeamNG's: its
  `soundConfig` (engine, the muffled or open variant by `intakeMuffling`) and `soundConfigExhaust`
  (open) layers at their `mainGain`, each a set of rpm bands, a recording per reference rpm on and
  off load, faded in and out over BeamNG's rpm ranges with their trims; the starter is the
  `starterSample` event's recording at `starterVolume`; crashes are the metal impacts of BeamNG's
  `vehicle_part_break` event by size (very small to very large), its low thump for big hits and the
  shrapnel of parts breaking off; each `deformSound` event gives a glass set (all of its takes: in
  0.21 every glass event holds the same 12 side-window recordings). Samples are Ogg Vorbis at
  32 kHz (the Covet: 100 samples, 2.3 MB, 51 bands).
- **Lamps** (the optional `LMP1` section after `SND1`, v89; runtime `softbody_glue.h` `lampsFrame` /
  `lampLights`, `native/carlight_gl.h`). BeamNG's glowMap: each lamp is a mesh material (keyed
  `material@group` by its flexbody's deform group, so each lamp has its own) with its electrics and
  factors (BeamNG's simpleFunction) and its lit looks. A sum over 0.0001 draws the `on` look with the
  engine's emissive, from 0.5 the `intense` one. The driven car's electrics come from the driving HUD
  (lights off / low / high, the indicators and hazards blinking, the brake, reverse gear); every other
  car's lamps are off. Lit headlights cast cones from their lens; reverse lamps, braking tail lamps and
  lit indicators cast as BeamNG's SPOTLIGHT props do (v90): tipped 35 degrees down out of their lens in
  a 120-degree cone that fades from its axis, so nothing lands on the ground under the car (v89 cast them
  all round, through the car), the reverse lamps at about a sixth of the low beams' brightest. At most 8
  lights a frame, headlights first, added to the
  engine's light buffer right after its own lamps (its fire lights never reach the deferred lamp pass),
  no shadows. A lamp goes dark for good once a trigger beam of its group bends past its ratio or
  breaks (as `DFG1`'s groups). Harness: `sb lamps`, `sb lamptest`, `lights n`, `signal n`, `carlight`,
  `carlight ground i` (the brightest ground each kind of lamp lights, and under the car);
  `tools/harness/rh_carlights.py` (a night street, and the game closed and opened again).
- **Glowing lenses and flares** (v91; the user: "the headlights dont glow, im wondering if you can add
  flares into it"). A lit lens draws no darker than its light's colour x 0.85 (`softbody_gl.h` `uLit`;
  the glass pass untouched): the pickup's headlights are two lamp layers and the front one, 1.6 cm ahead
  of the bright one, lit with a dark green-grey look (the converter's `bake_lit` does not read BeamNG's
  emissive maps). Each lit lamp also glares at the camera (`native/flare_gl.h`, from `sbg::lampFlares`):
  over the finished frame before the HUD and the held weapon, a soft core, a halo and a thin horizontal
  streak in its colour, strongest looking into the lamp (headlights most, high beam more; braking tail
  lamps, reverse lamps and blinking indicators less; tail lamps with the lights a little), a
  lens's world radius on screen (at least 3 pixels, at most 9 % of the height). The lens is tested in
  the vertex shader against this frame's G-buffer depth (9 taps): a lamp behind a wall, or the car's own
  body seen from behind, shows none. A quarter as strong by day (the engine's light and sky light).
  Placed (v92) on the lamp's front glass where the eye sees it (`sb::lensAt`): at car load
  (`sb::lampLenses`) the glass is the material hit farthest out along the lamp's facing (the car's glass
  or the lamp's own), its triangles near the lamp split into up to four patches by the way they face; each
  frame the flare is the patches' centres weighted by the area each shows the eye (a lens round a corner:
  its back from behind, its side from the side). The converter's centroid, where the light is still cast
  from, sits 1-4 cm inside the lamp. Drawn with the camera the cars were drawn with, unjittered
  (`Camera::viewProjStable`, `sbgl::gGbView`; after the anti-aliasing), through the viewport the engine's
  tonemap pass put the 3D picture on the screen with. Harness: `flare`, `flare off|on|all`, `flare
  inside|glass` (v91's points or the glass); `rh_carlights.py` (glare from in front, none of the
  headlights' from behind, faint by day); `rh_flarepos.py` (v92: views from above, the corner and behind,
  each flare's centre against its lit lens).
- **The mixer** (`native/sb_audio.h`). The engine plays clips by name with a volume only, so the cars
  bring their own mixer, added to each block `Audio::mixInto` fills on the audio thread (44.1 kHz
  stereo), at the player's sound volume (`Audio::setVolumes`). The Ogg samples are decoded by the
  engine's own `stb_vorbis` on a thread when a car model is first spawned. Each band plays pitched by
  rpm / reference rpm, its gain eased over a block; one-shots go through a lock-free queue to 24
  voices, a little higher or lower each time, attenuated past a few metres and panned to the
  camera; everything fades out within 0.2 s when the game stops drawing (pause, background). Our part
  is passed unchanged up to half scale and saturates smoothly above (several crash voices at once
  reached full scale alone), and the sum with the game's own sounds is held at full scale.
- **When they play** (`sounds()` in `native/softbody_glue.h`). The engine runs while the car is
  driven: the starter first, the engine catching 0.6 s later; load from the throttle (at idle the
  on-load bands). A crash's size is how fast the car bends (metres of plastic
  change a second over all its beams: 0.15, 0.6, 2, 6 and 16 for the five sizes), the thump with the
  two largest, shrapnel when six or more beams break in a frame.
- **The rpm heard** (v77, `sb::heardRpm`). From a standstill at full throttle the two-wheel-drive cars
  spin a front wheel (an open differential) at the rev limiter until they reach their shift speed
  (the Covet 0.7-3.5 s, 0-50 km/h; the Pessima likewise; the D-Series does not), and v76 played the
  physics' rpm: the engine screamed at one pitch, never rising. The engine is now heard at the
  physics' rpm but at most the road speed's rpm in the gear with 20 % wheel spin; pulling away in
  first or reverse it is heard as BeamNG's automatic clutch holds it (`shiftLogic-manualGearbox.lua`:
  the clutch bites as the revs pass the car's `clutchLaunchStartRPM`, an integral term rising over
  2 s lets them climb, 1.55-1.6 times for these three cars): from the physics' launch rpm / 1.55 up
  to it, until the road speed takes over. Rpm and load are eased as BeamNG eases its engine sound
  (`combustionEngine.lua`: rpm 25/s rising, 15/s falling; load 20/s; `filters.lua`'s implicit
  smoother, `sba::smooth`). The physics itself is unchanged.

## Paint reflections and softer crash creases (v79, drawing only)

- **Reflections** (`material()` in `native/softbody_gl.h`, Graphics Low and up). The engine reflects by
  the G-buffer's material: reflectivity, plus its Fresnel term `exp2(-8.66 cos) (1 - r) (0.1 + 0.9 shininess)`,
  the sky cubemap blurred by roughness. The converter gives paint reflectivity 0.25 (shininess 0.7): a
  quarter mirror head-on, and since cars are not in the engine's voxel shadow volume, every reflection ray
  saw the sky, so a car mirrored the bright sky (below the horizon: the fog's colour) all over. Paint now
  reflects 0.05 head-on, a clear coat's (the Fresnel term still brightens grazing angles), and a pixel whose
  reflection leaves below the horizon keeps a quarter of its reflectivity and a third of its shininess
  (`smoothstep(-0.35, 0, r.y)`, from the camera's position the shim takes from the view-projection matrix,
  `eyeFromVp`). The glass's own material (`kGlassMat`) is not touched; nothing changes on Graphics VeryLow.
- **Softer crash creases** (`native/sb_smooth.h`, called by `carNodes` before the nodes go to the GPU).
  In a hard crash neighbouring nodes end up far apart and the mesh bound to them creases and spikes.
  Each node whose beams have bent for good (its beams' rest lengths changed by 0.5 % to 5 % and more, or
  broken) is pulled, two passes, 40 % of the way (60 % in v79) towards where its rest shape puts it among its unbroken
  beam neighbours: their centre now plus its rest offset turned the way those neighbours turned (the
  rotation nearest their rest-to-now covariance, leaning on the car's when they are all in one plane).
  At most 6 cm a pass. Nodes whose beams never bent (suspension travel, steering, driving), the wheel
  hubs and the wheels' pseudo-nodes are never moved; torn parts (fewer than 3 unbroken beams) are left
  alone; the physics keeps its own nodes (collisions, glass triggers and sounds are unchanged).
  Measured on the 90 km/h wall crash (`test_softbody`): crash-made folds turned over 30 degrees 3.7 ->
  2.1 % (Covet), 4.8 -> 3.0 % (Pessima), 2.1 -> 1.2 % (D-Series); the very front can be drawn a few cm
  further forward than the physics' nodes (the D-Series' bumper about 5 cm against a wall, 10 cm after).

## Crash damage and the Damage setting (v80)

The user, after v79: "the damage is too little, even on high speed". The car data was checked against
BeamNG 0.22's own loader (`lua/vehicle/jbeam/stage2.lua` `obj:setBeam`: strength, spring, damp,
dampCutoffHz, deform, deformLimit, deformLimitExpansion, precompression; `jbeam/scaling.lua`; the Covet's
info files: 940-955 kg, ours 902 without fuel): the converted values and masses are BeamNG's. The
difference is in BeamNG's closed physics core, so v80 changes ours (`substep`, `native/softbody.h`):

- **The force at yield.** A beam that yielded still pushed that substep with the spring force of its old
  rest length, more than beamDeform, and the more the faster it was crushed: a fast crash made the car
  stiffer. It now pushes with what it yields at (about 15 % more crush).
- **The damper counts.** A beam yields when spring and damper together pass the yield force (Rigs of
  Rods' rule, BeamNG's ancestor), so a fast crash yields sooner; the flow leaves spring and damper holding
  exactly the yield force.
- **Hardening and tearing** (BeamNG's documentation: "beamDeform increases as the beam deforms"): the
  yield force is beamDeform times the rest length at spawn over the rest length now when compressed (the
  inverse when stretched), so it rises the further a beam has gone and falls when pushed back. A beam
  hardened past beamStrength breaks: parts can tear off in hard crashes (before, the yield cap kept
  nearly every beam below its strength).
- **The Damage setting** (Spawn panel, shown with a soft-body car selected: Low, Normal, High; saved in
  `files/sb_damage.txt`, applied to the cars already out too; `FpCarDamage`/`FpSetCarDamage`, harness
  `sb damage [setting]`): a beam first gives at BeamNG's beamDeform (hardened as above), then holds only
  1.0 (Low: BeamNG's values), 0.4 (Normal, the default) or 0.2 (High) of it, as a crush rail folds on at a
  lower force than its first buckle. So nothing bends that BeamNG's values would not bend: spawning,
  parking, full throttle and full lock bend nothing at any setting (`probe` in the v80 logs); a full stop
  from 78 km/h moves four of the Pessima's engine-mount beams by 0.1-1.4 mm, at Low as well. A first
  version scaled the yield force itself (0.5 / 0.3): the Covet's engine-mount beams (about 4 MN/m against
  7-16 kN of beamDeform, under 2 mm of give) then bent as it settled after spawning, which the engine
  harness caught, and High bent beams while driving.
- **How much** (`sweep-v80.txt` and `v79-vs-v80.txt` in the v80 logs; the crush measure below), Covet /
  Pessima / D-Series, 50 / 90 / 120 km/h into a wall:
  - v79: 0.14 / 0.19 / 0.12 m at 50, 0.34 / 0.46 / 0.35 m at 90, 0.55 / 0.70 / 0.54 m at 120.
  - Low: 0.16 / 0.25 / 0.20 m at 50, 0.44 / 0.60 / 0.42 m at 90, 0.76 / 0.91 / 0.63 m at 120.
  - Normal: 0.30 / 0.39 / 0.34 m at 50, 0.82 / 1.06 / 0.70 m at 90, 1.65 m (Pessima) and 1.03 m
    (D-Series) at 120; the Covet tips over against the wall at 120 (the measure reads 2.4 m).
  - High: 0.42 / 0.56 / 0.44 m at 50, 1.22 / 1.47 / 0.95 m at 90, 1.93 / 2.23 / 1.40 m at 120.

  Against v79 the same crash crushes the front two to three times as far and bends about three times as
  much metal (plastic change: Covet at 90 km/h 23 m in v79, 71 m at Normal). At Normal a 50 km/h wall
  crash leaves the Covet 0.38 m and the Pessima 0.42 m shorter as drawn, bumper to tail (a real compact
  car's front crushes about 0.4 m), and cracks all three windshields, as BeamNG's own trigger ratios
  expect. Every `test_softbody` check passes at Normal for the three cars. At Low and High
  (`SB_DAMAGE=1.0` / `0.2 test_softbody car.sbc`) driving, parking, steering, the map and car-to-car
  pass; what differs are checks tuned on Normal's crashes: at Low the Covet's drawn length after 50 km/h
  (a torn-off front part lies at the wall) and the D-Series' crease smoothing (a mild crash, little to
  smooth); at High the Covet's drawn front 11 cm past the physics' (8 cm allowed), the Pessima's crease
  smoothing and its pushed wreck (below, Known).
- Measure it: `SB_CRASH_SWEEP=15,30,50,90,120 SB_DAMAGE=0.4 test_softbody car.sbc` (crush, rebound, broken
  beams, the windshield's progress per speed). Crush is how much shorter the body is between its 10th and
  90th percentile nodes along the run, so it leaves out the very front (which crushes more) and any part
  torn off: the Covet at Low and 50 km/h loses a low front part (17 nodes, 8.5 kg) that stays at the wall
  while the car rolls back.

## Far from the origin: no damage from standing or driving (v82)

On a BeamNG map the cars bent while parked and while driving and steering (Pepper Valley on the phone,
after v81): with nothing hit, the steering rack's mounts (the Covet's 5 MN/m beams at the rack ends, 25 kN
of beamDeform) folded by centimetres, and v80's Damage setting then left those beams weak, so every
further turn bent them more. The cause was float precision, not the damage rule:

- **Positions.** A float 1.5 km from the origin moves in 0.12 mm steps (Pepper Valley's highway, 5.6 km
  out: 0.5 mm). At 3,400 substeps a second a node there could not move slower than about 0.2 m/s: it
  stuck, then jumped a step, and the tie rods (7 MN/m) felt each step as about 800 N. Each car's nodes are
  now kept relative to an anchor (`Car::anchor`, whole metres): 0 within 64 m of the origin (every voxel
  level, every test there: unchanged), else the spawn point, moved with the car once it is 128 m away
  (`rebase`, exact). `nodeP`, `bounds`, `origin`, impacts and the drawn nodes are in the world's frame;
  the beams, hydros, torsion bars and rails work in the car's (`nodeL`). The voxel grid is shifted into
  the car's frame for its substeps; the map's triangles stay in the world's, their depths worked out in
  double (`nearestOffsetMapTri`, `mapNode`).
- **The tyre's depth.** Its damper takes its rate from the change of the depth over a substep, so 0.1 mm
  of rounding read as 0.4 m/s, and on Grid Map's 20 km^2 ground triangle (float nearest points: mm off)
  as metres a second. With the anchor and the double-precision depths it is exact again. (Taking the rate
  from the hub's velocity instead was tried: it removed the twitch a tyre gets crossing a voxel cell's
  edge, which the crash tuning relies on; the Pessima's wreck then went 0.37 m deeper into the test wall
  and stuck there.)

Measured with a probe on the converted maps (`logs/first-person/v82/`): standing after spawn, v81 bent
beams at 8 of 12 car-and-spot cases on Pepper Valley and Grid Map's far ground (up to 49 beams, 82 mm; at
Pepper Valley's south highway the Covet bent 131 and broke 3); v82 none. 12 s at 60 km/h with lane
changes and a firm stop there: none. On the voxel ground nothing changes: full-lock figure-eights bend
nothing, a 10 cm kerb at 34 km/h and the figure-eights after it bend one beam by 0.1 mm. The cars do not
collide with their own parts (only with other cars and the world); that is unchanged.

## The driving HUD (v84: after the user's reference)

v84 redraws the HUD after the user's reference picture, a phone driving game built on BeamNG's UI.
Its gauges are BeamNG's own UI apps (BeamNG.ui is MIT licensed; `BEAMNG-UI-LICENSE.txt` ships beside
them), rendered by `tools/make_drive_hud.py`: headless Chrome loads each app's SVG and runs the app's
own script on synthetic data, so the scale, ticks, labels, needle and icons are BeamNG's, then splits
each gauge into a face, an overlay and the parts that move (`assets/ui/fp/drive/`, their geometry in the
generated `assets/ui/drivehud_art.lua`). Positions are the reference's pixels (1080 x 720) scaled to the
screen's height and kept from the edge each element sits by (`fpDriveHud` in `hud.lua`).

- **Rev counter** (Tacho2), top right: a face per scale (BeamNG's: max rpm rounded to 1000, plus 1000),
  the white band to the revs drawn from one tile turned about the centre (5 degree tiles every 4: they
  overlap, so no seam), the red line and ticks per car over it, the needle, the speed and gear in Squada
  One, the coolant's bar (21 states rendered by the app), the warning lamps (lights low green / high
  blue, handbrake, ABS, indicators, fuel, temperature). The engine's own cars have no engine to read:
  their revs and gear are estimated from the speed (a five-speed automatic, `FpDriveInfo`).
- **Boost gauge** (Forcedinduction), -1 to 2 bar as the app scales it. The cars have no turbo: it reads
  the intake's pressure, a closed throttle's vacuum (-0.65 bar) easing to the air's at full throttle.
- **Damage** (DamageAppVehicleSimple) under it: the body in BeamNG's six sections (`damageMap`: thirds
  of the car's length, left and right) coloured as the app does (`rgba(150 + d, 150 - d, 0, 0.6)`), a
  broken-off wheel's axle and tyre red with the app's message ("Front Left Axle Broken"), a bent hub's
  tyre orange, a dead engine red ("Engine Disabled"); parts flash as they go (0.4 s, five times) and the
  messages show two seconds each. Shown while the car is damaged.
- **Minimap** (Navigation), top left: BeamNG's 60 % grey panel and border, the map turned so the car
  drives up with the car a third up from the bottom, a 50 m grid, the roads from the map's NAV1
  (BeamNG's navigation graph, docs/BEAMNG-MAP.md) drawn three times their half-width wide and coloured by
  drivability, other cars as the app's green dots, the north marker on the edge towards north; it zooms
  out with speed. On the game's own levels (no roads stored) it shows the grid and the cars.
- **Warning-light bar** (SimpleDash) along the bottom, with the reference's hazard and fog lamps.
- **Controls** (the game's own, drawn after the reference): < > bottom left; the brake and slanted gas
  pedals bottom right; the brake disc (handbrake), horn, ENGINE START STOP, headlights (off, low, high:
  two warm lights ahead of the nose, a third far ahead on high beam, `carHeadlights`), camera (chase
  distance) and the gear + / - (`sb::shiftGear`: the gearbox stays manual until the car is entered
  again); the bar's arrows and hazard switch the indicators (a relay click per blink, `sb_audio.h`); the
  row of tools: recover (`sb::upright`: back on its wheels where it is, dents kept), photo (everything
  hidden but that button), map (the minimap on or off), repair (`repairDriven`: a new car of its kind
  where it stands). EXIT is the door at the minimap's corner. Recover, repair, + / - and START / STOP
  are for soft-body cars and dimmed in the engine's own.

`FpDriveControl(name, x, y, w, h)` gives the shim each control's touch area every frame it is drawn
(`HUD_LEFT` .. `HUD_REPAIR` in `fp_shim.cpp`; their fingers are captured like the DRIVE button's, and
while the pedals are shown the engine's JUMP / CROUCH / >> are hidden and ignored); `FpDriveInfo()`
returns the car's state, `FpMiniMap()` the minimap's view and `FpMapRoads(x, z, r)` the roads around.
The player's health bar is hidden in a car (the reference has none). `rh_drivehud.py` drives a car with
the HUD's controls only, through the touch classifier (`hudpress`); `tools/test_hud.lua` checks the
layout's logic.

## v93: repair off walls, the inside view, thin props, the car's look

- **Repair and recover on BeamNG maps** (`softbody_glue.h` `fits`, `findPlace`, `recoverDriven`). Nodes
  meet a map's mesh triangles only by crossing them (`sb::mapNode`), so a car put down across a wall
  stays caught in it; `fits` used to test only the level's voxels (a BeamNG map's scene has one), so the
  repair's new car could be put into the wall the wreck was against. Now `bmsb::blocked` also tests the
  map: a segment from the car's rest centre to any node, or any beam, crossing a mesh triangle, or a node
  over 25 cm under the terrain, blocks the place. The repair tries where the car stands and up to a metre
  along or beside it, then rings 2, 3 and 4 m out every 30 degrees, the side away from what blocked it
  first (`sb::placeTries`; only ground within 1 m above and 2 m below the car's lowest node, so not onto a
  roof or down a drop), then the car's last clear spots (`noteClear`: every half second while it is upright
  on three wheels or more and unhit for a second, 1.5 m apart, the last 8; the new car keeps them).
  Recover turns the car upright where it is (`sb::upright`); when that leaves it across the map it is
  moved, damage kept, to where a repair would put a new one. The Spawn panel's `fits` gets the map test too.
  Harness: `sb repair`, `sb recover`, `sb blocked [i]`; `tools/harness/rh_repair.py` (Grid Map: into a
  wall, repair, recover); `test_softbody` `testPlace` (the synthetic map's wall).
- **The inside view** (the HUD camera button's 4th mode after chase, far and near; `files/sb_camera.txt`).
  The eye is BeamNG's own driver camera: the jbeam's `camerasInternal` row "dash" (x, y, z, fov and up to
  six cab nodes), exported by `beam_convert.py` as `CAM1` and bound to three of its nodes like a lamp's
  point, so it moves with the cab and its crash damage (`sb::eyeAt`). The view turns and tilts with the
  car; the finger looks round at most 125 degrees to either side and 50 down / 35 up from the nose and it
  swings back ahead as the chase view does. From inside, the windows show only at grazing angles (`uGlassSeen`).
  `sb cam [mode]` reports the eye, the camera and how far the drawn view is from the drawn car's eye
  (`drawn off`, 0 in `rh_repair.py`). Cars converted before v93 have no `CAM1`: the 4th mode is skipped.
- **Thin props against the skin** (`sb::mapTrisNear`, `sb::mapTriContacts`, each substep after the nodes
  moved). Only nodes meet the world and they sit 20-50 cm apart, so a pole could slip between them: on the
  synthetic map a 10 cm pole went about 1 m into the D-Series at 30-60 km/h. Each collision triangle near
  the map's mesh this frame (not the terrain) now also stops (1) its points, 8 cm apart, where their move
  across the substep (from the nodes' start positions, `c.xo`) crosses a mesh face, and (2) the mesh's
  edges, points 4 cm apart, where the triangle sweeps past them (a corner or a rod pokes through between
  its points otherwise). Each push and velocity change (the speed into the face, Coulomb friction) is
  shared by the triangle's nodes by weight and inverse mass; a pair is only sampled when a corner changed
  sides of the other's plane, and the pass runs twice (the second only on triangles pushed in the first).
  Against a flat wall the nodes already hold the triangles (convex mixes of them), so walls behave as before.
  `test_softbody` `testPole`: the skin within 5-7 cm of the pole face (triangles wrapping its corners;
  98 / 33 / 38 cm without) for the D-Series / Covet / Pessima at 10-60 km/h; the physics' cost while
  touching the pole about doubles (4.5 -> 8.5-9.2 ms a frame on the 2-vCPU sandbox), nothing extra away
  from mesh triangles (the synthetic map's drive 3.72 -> 3.77 ms).
- **The look** (drawing only: glass breaks, its groups, sounds and collision as before).
  - Materials (`beam_convert.py` `material_look`, by BeamNG's names): paint is a clear coat (shininess
    0.92, its metallic flake from the paint's fourth value, BeamNG's legacy "chrominess"), the painted
    material's unpainted part black trim; rubber (tyres, seals) matte; interior, plastic trim, mechanical
    metal, steel and alloy wheels, chrome (lamp housings, lettering) and mirror glass each their own
    reflectivity, shininess and metallic.
  - Glass (`softbody_gl.h` `material`): the G-buffer holds one surface a pixel, so intact glass is a dither
    over what is behind it, writing its colour, material and normal (so it reflects as glass, not as the seat
    behind it; depth and motion stay the cabin's for the TAA). A window from outside is tinted: 0.3 + 0.4 x
    its opacity + 0.6 x Fresnel (Schlick, 4 % head-on) of its pixels, each 0.3 of its colour and 0.3
    reflective, so it shows the sky without bright dots; from the driver's seat only 0.5 x Fresnel. A lamp's
    glass (`uFlags` 32: its own material, or glass whose break group shatters as a lens) keeps a coloured
    lens's colour and opacity (red, amber: the WIP's look); a clear one shows its reflector (a quarter of
    its tint + 0.9 x Fresnel, 0.9 reflective). A broken one (its
    damaged material, `uFlags` 16) is drawn as before so its cracks show.
  - `LOK1` (after `CAM1`, tag + size; v2): each render vertex's ambient occlusion (`beam_ao.py`: 32
    cosine-weighted rays to 0.9 m through a 3 cm occupancy grid of the car without its glass, a ground
    plane at the tyres' bottom; a wheel's vertices see only their own wheel) darkens the cabin, wheel wells
    and gaps (`ao = 0.18 + 0.82 x`, on albedo, its square on reflectivity; not glass or lit lamps); and each
    material's detail map, BeamNG's normal and spec maps (RG the normal, OpenGL Y+; B the spec map; linear
    ETC2, unit 2), applied through the surface's cotangent frame (no tangents stored): the tyres' tread, panel
    seams, grilles and lamp reflectors. DDS channel layouts: BC5U x = R, y = G; ATI2 x = G, y = R; DXT5nm
    x = A, y = G. `test_softbody` `testLook` checks `CAM1` and `LOK1`; `rh_carlook.py` draws the car by day,
    at night with its lamps, and from the driver's seat.
  - `PRP1` (v94, optional, after `LOK1`, tag + size): BeamNG's props, the meshes that move by an electric:
    the count (at most 16; the driven ones first), the steering wheel's lock (degrees), then each prop
    (`PropDef`, 64 bytes: its electric (`PropFunc`), three nodes, the pivot in their frame, the axis and
    translation in the car's frame at rest, and BeamNG's `deg`, `min`, `max`, `offset`, `multiplier`). A render
    vertex's `MeshVert::prop` is its prop's slot + 1 (0: none). Each frame a prop turns `deg x value` degrees
    about its axis through its pivot and moves `trans x value`, value = clamp(electric x multiplier, min, max)
    + offset, as `props.lua`: the steering wheel by the steering, the speedometer by the wheels' speed, the rev
    counter by the rpm, the pedals and the indicator stalk; fuel and temperatures read a warm car, full tank.
    The gauges' backlight (a dash lamp BeamNG lights with the headlights) is also lit while the engine runs.
    `test_softbody` checks the wheel's turn and the needle; `rh_inside.py` checks them in the engine.

## v97: doors that come open in a crash

The user's ask after v95: "I also want the doors can be opened when crash just like beamng does".

- **How BeamNG holds a door.** A break group of latch beams joins the door's back edge to the body: the
  Covet's `doorlatch_R` (six beams, beamDeform 13 kN, beamStrength 26 kN), the Pessima's `doorlatch_FL`
  (four), the D-Series' `doorlatch_FL` in its body file (nine, 8.4 / 18.2 kN) and `doorlatch_a_RL` /
  `_b_RL` on the crew cab's rear doors. Two hinge groups (`doorhinge_a_*`, `doorhinge_b_*`) join the
  door's front edge to two body nodes, the hinge line (the Covet's `f1rr` and `f6rr`); push-only support
  beams keep the door out of its frame. When one latch beam breaks the group goes and the door swings.
- **Why no door opened.** A beam breaks when its spring force passes beamStrength, and once it has given
  it holds only the damage setting's share (Normal 0.4, v80) of its beamDeform, hardened as it gives (by
  its rest length over its length at spawn). A Covet latch had to be stretched to 5 times its length
  (BeamNG: 2), and this physics bends door frames less than BeamNG's: measured with unbreakable latches,
  a 50 km/h side hit bends the struck Covet latch 1.5 times, the D-Series' 1.3; the Covet's are never bent
  in a frontal crash up to 100 km/h (only stretched elastically), the Pessima's front ones 1.3 at
  80 km/h; knocks at 15 km/h and 3 m drops 1.02 at most.
- **The converter** (`tools/beam_convert.py` `door_beams`, `door_stops`): a beam of a break group named
  door...latch... or door...hinge... that joins a door's node (its part's node group, `hatch_door_R`) to
  the body is flagged (`BeamDef::flags` 1 latch, 2 hinge); the doors' nodes get `NodeDef::flags` 8. Each
  door gets a check strap in each hinge group (flag 4): a bounded beam from the latch beam's door end
  farthest from the hinge line to its body end, slack until the door stands 70 degrees open, so it
  holds until the door tears off (BeamNG 0.22's doors swing on until their fender meets them by
  self-collision, which this physics leaves out). The door's support beams no longer break once
  stretched (BeamNG's break past 7 times their length, its self-collision keeping the door out of its
  frame after; here they do that) and go with the hinges instead. The report lists each door. Against
  v94's Covet nothing else changes: the flags, the support beams' bound and group (break group ids renumbered
  where a support now meets its hinge group first) and four straps appended (the beams' indices, which the
  deform and lamp triggers use, stay).
- **The solver** (`native/softbody.h` `substep`): a door's latch and hinge beams break as BeamNG's do,
  once the beam has given so far that its hardened beamDeform passes beamStrength, whatever share of it
  the damage setting holds; below Low a latch also lets go once bent `kLatchGive` (25 %) out of true.
  At Low a latch keeps BeamNG's own point only.
- **Drawing:** the crease smoothing (v79, `native/sb_smooth.h`) leaves out the beams joining a door's nodes to
  the body's, so a door is smoothed as its own panel: one swung open was drawn bent back towards its frame (up
  to 12 cm), and the Pessima's 90 km/h wreck, its front doors open, rounded only 8.1 to 7.6 degrees; now 8.2 to
  7.4 (v96: 8.1 to 7.3). Cars converted before v97 have no door nodes and draw as before.
- **What happens** (Normal; `test_softbody`'s door checks on all three cars): hard driving, a 15 km/h
  knock on the driver's door, a 3 m drop and a 50 km/h wall crash open no door. Into the driver's door
  the Covet's latch gives from 40 km/h (the door stays pushed in, as in a real side hit), the D-Series'
  from 50 km/h (it springs out to its strap); into a wall the Pessima's front doors come open from about
  80 km/h and swing out to their straps. A door flung open stops at its strap (71-75 degrees), swings
  back no further than its frame and stays on its hinges; the Covet's hinge line leans, so an open
  Covet door falls shut by itself, the Pessima's and D-Series' hang open. The door's mesh, glass and
  collision triangles are BeamNG's, bound to its nodes: they swing with it, and its windows crack and
  shatter as before (a door flung open at 12 m/s or more breaks its window against its strap, by the
  glass's own trigger ratios; at 6 m/s it stays whole).
- **Harness:** `sb unlatch [i] [m/s]` (car i's latches given way, each door turned outward about its hinge line,
  its far edge at that speed; `sb::doorsOf` finds the doors from the flags);
  `sb stat` ends with `doors <open>/<latches>`; `rh_softbody.py`'s doors run.

## v98: doors that open wide, the Civetta Bolide and the ETK K-Series, no spin-out

The user's v97 phone test: the doors open "not enough"; the car spins out; and a sport car from BeamNG's data
(they chose the Civetta Bolide, `super` with `350.pc`).

- **The hinge line** (`sb::hingeLine`, `tools/beam_convert.py` `hinge_line`, the test's `findDoors`): BeamNG hangs a
  door either from two body nodes (the Covet's, the Bolide's) or by two door nodes, `d1` and `d7`, each held in a
  cage of six or seven body nodes (the Pessima's front doors, the D-Series', the K-Series'). v97 took the two body
  nodes the hinge beams join most, which for a cage is a line across the floor: those doors' straps, the turn
  that pops them open and the tests' angles were about the wrong axis (an unlatched D-Series door swung 6 degrees
  in full-lock turns, a K-Series door flung open stopped at 42). Now the side with fewer distinct nodes holds the
  line: the D-Series' and K-Series' doors swing out to their straps and stay there.
- **Opening:** a door whose latch lets go gets a 1 rad/s turn outward about its hinge line (`doorPop`, its seal
  pushing it ajar), and the support beams it squeezes as it opens go with its latch (one sprang the Covet's door
  shut from 47 degrees). Its check strap is three bounded beams (the latch node and the door's far edge, top and
  bottom). Together they hold the door about its hinge line as a spring of `STRAP_W / far` rad/s (52.7 m/s over
  how far its far edge is from the hinge line) damped at `STRAP_ZETA` 0.61, each beam's share by how fast it
  lengthens at the stop: a door flung as fast at its edge stops in as many degrees whatever its weight, width and
  strap geometry (73-74 degrees at 6 m/s, 75-78 at 12 on all five cars), its window whole at 6 m/s, also turned out
  in a 60 Hz game frame (`sb unlatch`), where the WIP's stiffer 120000 / 2000 strap bent the Covet's window frame past
  its glass's trigger. At 78 degrees a second, twice as quick stop on the same nodes stands in for the fender that
  stops BeamNG's door (no self-collision here): a door flung at 24 m/s stops at 76-80 degrees, and a Pessima rolled
  over at 100 km/h hangs its doors at 80 (87 on the strap alone).
- **When a latch lets go** (`substep`, below Low): as v97, at BeamNG's point or once bent `kLatchGive` (now 10 %)
  out of true; and, new, once the body at the door's opening has been bent out of shape (`DoorWatch::frame`: the
  body's beams with both ends within 25 cm of a door node; their rest lengths moved `kFrameBent` 15 cm in all) and
  the door is pulled 4 % off its striker. A latch's stretch alone could not tell a crash from a drop (the Bolide's
  2.5 cm latch beam stretches further landing a 3 m drop than in an 80 km/h wall crash); the opening's bending
  does: 3 m drops 3-7 cm, 15 km/h knocks 5, 50 km/h into a wall 1-25, 64 km/h 11-79, 80 km/h 16-219.
- **What happens** (Normal; `test_softbody`'s door checks, all five cars): hard driving, a 15 km/h knock, a 3 m
  drop and a 50 km/h wall crash open no door. Into a wall the Covet's and the Bolide's front doors come open from
  64 km/h, the Pessima's from 80, the D-Series' at 64 and 100; into the driver's door the struck latch gives from
  30 km/h (the Covet, D-Series and K-Series; the Bolide from 50, the Pessima from 64). An open door swings with
  the car (full lock at 40 km/h: out to its strap) and stays on its hinges.
- **The Civetta Bolide** (`super`, `350.pc`, mid-engined, 344 Nm to the rear wheels): its pop-up headlights are
  hydros on the light switch (`HydroDef::input` 2, `Car::lights`, moved at their rate; up with the lights, folded
  without); its rear differential is BeamNG's limited-slip one (`DIF1`: 80 Nm preload, 0.10 lock); two vertices
  without a normal take their triangle's.
- **No spin-out** (`sb::tractionThrottle`, the touch GAS being full or nothing): the launch assist eases the
  throttle the driven tyres cannot take (their peak grip against the engine through the gear, and a slow
  correction from their slip), and, new, the grip circle: the drive left to the driven tyres shrinks with their
  sideways slip (`Car::wSide`, all of it at 0.35 m/s, substep's tyre). The Bolide floored in a 60 km/h bend at a
  third of lock had spun round (coasting it held); now its tail stays within 3.4 degrees, every car's within 7.3
  (`testSpin`). Only the input changes; the cars are BeamNG's.
- **The ETK K-Series** (`etkc`, `kc6t_M.pc`): its steering wheel is modelled lying flat at its hub with an unrotated
  node (the other cars' wheels are modelled in place, their nodes carrying the tilt), so it is stood up by its
  `baseRotation` about the hub and turns about that column (it had been drawn lying down and turning about the
  vertical, then orbiting its hub); its tail lamps' `brakelights` is the brake, its dashboard's `lowbeam` a
  telltale, and a headlight material shining down on its number plate glows without a beam.
- **Brake lamps:** lit while BRAKE is held, also stopped, until it backs up (`gBrakeLamp`; BRAKE reverses once
  stopped).
- **Thin poles** (`mapTriContacts`, 3): a flat triangle sliding edge first onto a pole's corner edge was seen by
  neither of the skin contacts (a point across a face, an edge across a triangle): the Bolide's low hood went 18 cm
  into a 25 cm pole at 60 km/h. Where a steep mesh edge's point through a triangle has come inside it across a side
  since the last pass (at most 2 cm), the triangle is put back out there: 3 cm (the Covet's 7 -> 2). Into a 10 cm
  pole at 60 km/h the Bolide's wedge nose still wraps it, a panel pinned in front of the pole and one past its side
  joined by a flat triangle through it: 14 cm (16 before), the one pole check over its 8 cm.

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
   `--audio <gameengine.zip>` (from the same BeamNG data, about 400 MB) adds BeamNG's sounds (the
   Covet: 14.1 MB, 25 s); it needs ffmpeg with libvorbis, and for the Vorbis samples the `fsb5`
   package (`pip install fsb5`) with the libvorbis and libogg libraries (Debian/Ubuntu `libvorbis0a`,
   `libogg0`). `python3 tools/beam_audio.py gameengine.zip bands I4_2_engine` lists an engine's
   bands; `event`, `list` and `wav` show an event's samples, the sample names and one sample.
3. Either bundle it into the APK (`make apk-assets SOFTBODY_CARS="hatch.sbc ..."`, listed in
   `softbody/cars.txt`), or copy the `.sbc` to the app's `files/softbody/` folder on the phone.
   Cars converted before version 2 (voxels) are refused with a message to convert them again. Cars
   converted before v74 still load, but without collision triangles (they do not meet other cars or
   the player) and with any tailgate struts turning with the steering: convert them again.

Cars appear in the Spawn panel under **Soft-body car**. Walk up to one and press **DRIVE**; **GAS**,
**BRAKE** (reverses once stopped), **STOP** and **< >** steer, **EXIT** leaves. The HUD shows the
speed and the car's health (from how far its beams have bent); at 0 the engine is dead.

## Testing

- `make test SB_CAR=hatch.sbc`: `tools/test_softbody.cpp` (a synthetic car, then the real car
  settling, parking, accelerating (with the engine as heard: not at the rev limiter after 1 s, climbing
  while it pulls away and through first gear; `SB_SOUND_TRACE=file` writes the physics' and the heard
  rpm per frame), steering and hitting a wall, with its mesh checked whole and
  crumpled; then the collisions: the carving rule, a wreck held on full throttle and full lock
  against a wall it broke (the floor holds, it backs away after), a car started 15 cm inside the
  ground, a 10 cm kerb at half throttle (`SB_KERB`, `SB_KERB_T`), a 30 km/h rear-end and the player's
  rays; `test_softbody car.sbc out.ppm` draws the crashed mesh from the side),
  `tools/test_softbody_gl.cpp` (the renderer on headless Mesa with a synthetic car: G-buffer
  outputs, a texture, glass, a cutout, a two-sided panel from behind and a one-sided one culled,
  bending and motion, the forward path, nothing drawn under the car, every GL state put back; needs no
  BeamNG data) and `tools/harness/rh_softbody.py`
  in the real x86_64 engine on both renderers, with a third run for the collisions: the player walks
  into a parked car and stops, a car driven into the standing player shoves them, one car driven
  into another at about 30 km/h, and a car on full throttle into a wall stays on the ground and backs
  away. Without `SB_CAR` the real-car checks are skipped.
  `rh_softbody.py` times its steps from the level's first physics step (render_run's `+<n>` script
  lines): the mesh renderer's level takes over 100 frames to load in the harness. With a car
  converted with `--audio`, the wall crash is also heard (its mix in `collide/wall-crash.wav`) and a
  fourth run checks the glass and sounds: every window whole after spawning and silent while parked,
  the starter then the idling engine, the windshield cracked and the door windows shattered with their
  glass sounds (`glass/*.ppm`, `starter.wav`, `engine.wav`, `windshield.wav`, `doorglass.wav`).
  The first run also reads the heard rpm twice while the car pulls away at full throttle (v77).
  `tools/test_sb_audio.cpp` checks the mixer on its own under ASan and UBSan, and the smoothing.
- `tools/beam_audio.py` was checked against BeamNG 0.21's banks with two independent readers: all
  6,148 FSB5 sample headers agree with python-fsb5, and every sample the three cars use decodes like
  vgmstream's (284 Vorbis within 2 of 32768; 90 FADPCM samples checked as well, identical).
- Harness commands through `fp_debug_mod("sb ...")`: `spawn`, `stat [i]` (with `drawn` cars and
  `tris` of the last frame, the steering command, car-to-car contacts and the node box),
  `drive t s [b] [car]`, `enter`, `face x z` (the player looks at that point), `boom`, `boomat`,
  `shadow 0|1`, `grid`, `dumpgrid`, `glass [i]` (each deform group, 1 when gone), `break <group> [i]`
  (as if its trigger beams had gone), `audio [ms] [file.wav]` (the cars' mix rendered: the harness has
  no audio device).
- A level's ground as the game samples it can be replayed on the desktop:
  `sb dumpgrid x0 y0 z0 x1 y1 z1 file` in the harness, then
  `SB_GRID=file SB_AT="x ground z yaw" SB_INPUTS="50:1,0,0" [SB_CARVE=1] build/test/test_softbody car.sbc`.

## Limitations

- Single player: other phones do not see soft-body cars.
- Rockets and bullets go through soft-body cars (the engine's own raycast does not see them); blasts
  do throw and dent them.
- A car driven into the player faster than about 18 m/s (65 km/h) can pass through them: the push
  is done once a frame. A car rammed into a hole it broke can still wedge there.
- About 4 ms of a desktop core per car per frame for the physics at 3,400 Hz; at most 3 cars.
  Drawing is 54k-80k triangles per car. Phone cost is untested.
- The car is not in the engine's voxel shadow volume: it casts a shadow only through the shadow maps
  (Options > Graphics > Shadow maps). Its contact shadow, a dark patch on a plane through its tyres,
  was removed in v88 at the user's request ("a fake shadow under every softbody car"); with shadow
  maps Off a car casts none. Since v76 the windows are see-through glass (before, opaque as the engine's own glass).
- Glass breaks by BeamNG's trigger ratios, so it follows the Damage setting: at Normal (v80's default) a
  50 km/h wall crash cracks the windshields of all three cars, as those ratios expect; at Low (BeamNG's
  beam values in this physics) the Covet's needs between 50 and 90 km/h. BeamNG's ratios are kept as
  they are.
- At High (v80) the crease smoothing can draw the very front up to 11 cm past the physics' nodes against
  a wall (the Covet; within 8 cm at Normal). A wreck held at full throttle against a wall can get stuck:
  the Pessima at High, after 50 km/h and 5 s of full throttle and full lock into the wall, sits with its
  crushed front in the hole it broke (80 nodes past the wall face), one driven front wheel in the air and
  the other nearly unloaded, so its open differential spins the lifted wheel and it cannot reverse out
  (at Normal it backs 18 m).
- The D-Series' lamps do not break: its 0.21 data names lamp materials (`gavril_lights`,
  `pickup_glass`) that its lamp meshes do not have (`gavril_highbeam`, `pickup_lowbeamglass`, ...),
  and a material switches only where the names match. Its windows do.
- Sounds: the engine is heard from outside the car (no cabin filter, reverb, occlusion or Doppler);
  of BeamNG's engine event parameters only rpm and load are played (no turbo, transmission, wind or
  tyre sounds); the intake's muffled and open variants are not crossfaded, the car picks one. Load is
  the throttle, not the engine's torque share, and BeamNG's minLoadMix/maxLoadMix and on/off-load
  gains are not applied.
- At full throttle from a standstill the Covet and the Pessima spin a front wheel until about 50 km/h
  (the physics: no engine inertia on the wheels, an open differential); the engine is heard at the
  road speed instead (above).
- Holding GAS with full steering into a wall after a crash can make a few crushed nodes jitter
  (bounded, the car stays together).
- Converted and tested (desktop and engine harness, default configuration each): the Ibishu Covet
  (`hatch`), the Ibishu Pessima (`pessima`) and the Gavril D-Series (`pickup`).
- Doors (v97): no self-collision, so a check strap at 70 degrees stops an open door where BeamNG's fender
  would. The Covet's doors do not come open in frontal wall crashes (up to 100 km/h its latches are only
  stretched, never bent: this physics hardly distorts its door frames there); side hits open them. They
  cannot be opened or shut by hand (BeamNG 0.22 had no such doors either). The D-Series' crew cab rear
  doors (not the default configuration) are converted with their latches but not tested.
