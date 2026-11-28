# Scene entities beyond bodies, shapes and lights

How the engine stores locations, water, joints (ball, hinge, prismatic, rope), vehicles,
wheels and triggers in a compiled scene (`assets/bin/*.bin`, `map/scene.bin` in a
`.tdmod`), and the rules a loader must follow so the engine builds them as the mod
describes. The map loader rewrite (`skill/.../references/map-loader-rewrite-task.md`,
"obey the mod") writes these entities from a Workshop mod's `main.xml`:
`tools/tdmod_obey.py` (desktop reference, `convert-map --obey`) and the phone builder
(`native/obey_build.h`), which must produce the same bytes.

## How it was decoded and checked

- `tools/harness/entity_trace.cpp` runs the real x86_64 engine (`SceneFile::parse` on
  test.bin) and interposes `readEntity` (x86_64 `0x15b530`, called through the PLT).
  For chosen entity types it single-steps the engine's own reader and prints every move
  of its read cursor (`SceneReader+8`): the exact offset and size of each field
  (`make entity-trace`). Field meanings come from the values in test.bin, the engine's
  stores into its instance structs (`readEntity` jump table at `0xa3290`) and Teardown's
  XML attributes.
- `tools/tdmod_scene.py` (`LAYOUTS`, `ROPE_LAYOUT`, `Record`) reads and writes them.
  test.bin (69,492,039 bytes, 3,233 entities: 435 joints of which 73 ropes, 4 vehicles,
  20 wheels, 2 water, 3 locations, 1 trigger) re-serialises byte for byte
  (`tools/test_tdmod.py`).
- Step 2 (2026-11-20): scenes written by `convert-map --obey` from eight Workshop scenes
  (`docs/MAP-TEST-SET.md`) parse, build physics (`Physics::build`) and step in the real
  engine (`tools/harness/scene_check.cpp`, `make maps-test`); `tools/obey_check.py`
  measures joint gaps, hinge angles, rope stretch and bodies in water after 5 s with every
  body awake. Nothing here has run on a phone yet.

## Framing (unchanged, all types)

`u8 type`, `u32 id`, `u8 tag count`, tags as (key, value) C strings, name C string,
payload, `u32 child count`, children, `u32 0xBEEFBEEF`.

| Type | Entity | Status |
| --- | --- | --- |
| 1 | body | 56-byte payload (as before); byte 53 = dynamic (0 for wheel bodies) |
| 2 | shape | as before; an empty grid (0, 0, 0) has no palette field (see below) |
| 3 | light | 99 bytes + C string + 8 bytes (as before) |
| 4 | location | decoded |
| 5 | water | decoded |
| 6 | enemy | the reader's error path: not a valid type |
| 7 | joint | decoded (ball 1, hinge 2, prismatic 3, rope 4) |
| 8 | vehicle | decoded |
| 9 | wheel | decoded |
| 10 | screen | not decoded, refused |
| 11 | trigger | decoded (only one sample: field names partly guessed); refused in mods |
| 12 | script | refused: mod scripts never run |

Placement: water, locations, joints, vehicles and the trigger are root entities. A
vehicle's children are its bodies (chassis first, then its other bodies). A wheel is a
child of the chassis body and has exactly one child: the wheel's own body, which holds the
wheel shape.

Kinds below: `vec3` = 3 × f32; `quat` = x, y, z, w; `list<T>` = `u32` count (the engine
refuses 100,001 or more) then the items. Strings are NUL-terminated (under 4,096 bytes).
"Skipped" = the engine advances past the bytes without storing them.

## Entity ids: number them in file order

For every shape, `readEntity` does `table.resize(id + 1, -1); table[id] = index`, and
`SceneFile::parse` resolves joint and wheel references through that table afterwards. A
shape that is followed in the file by a shape with a **smaller** id falls out of the
table (the resize shrinks it), so joints on it attach to nothing. test.bin, whose ids are
not quite in order, loses 37 joint ends this way. The loader gives every entity an id in
file order, 1, 2, 3 … (`tdmod_obey.renumber`), and updates the ids records hold
(joint shapes, wheel vehicle/body/shape, vehicle body/wheels/refs, vital bodies).

## Location (4) — 29 bytes

| Off | Kind | Field | Notes |
| --- | --- | --- | --- |
| 0 | u8 | flags | skipped; 1 in test.bin |
| 1 | vec3 + quat | pos, rot | world transform |

Meaning lives in the tags (`p0`, `p1`, `fire` in test.bin). Inside a `<vehicle>`,
locations tagged `camera`, `player`, `exit`, `propeller`, `exhaust` and `vital` become
vehicle fields instead (below); other vehicle locations only serve scripts and are left out.

## Water (5) — 53 + 8·n bytes

| Off | Kind | Field | test.bin |
| --- | --- | --- | --- |
| 0 | u8 | flags | 0 (skipped) |
| 1 | vec3 + quat | pos, rot | |
| 29 | f32 ×5 | depth, wave, ripple, motion, foam | 1 / 10, 0.5, 1, 0.5, 0.5 |
| 49 | list<f32 x, f32 z> | vertices | 4 points, a square (±250, ±500) |

- The `<vertex pos="x z">` outline is in the water's **local XZ plane** (relative to the
  water's own position and rotation).
- `updateWaterPhysics` (called by `App::run` before each `Physics::step`) slows every awake
  loose body that is in the water, but **lifts only vehicles**: a wheel-less vehicle box
  floats while the same box as a loose body sinks; test.bin's boat floats with it and
  sinks to −1.6 m without it. Loose objects therefore sink.
- Water without `<vertex>` children (Russian Town, New York mini MODERN, AVF Vehicles MP) is
  Teardown's box water, inferred in v55 (rule maps `rule-water-box`, `rule-water-default`
  ask PC Teardown): with `size="w d"` a w x d square centred on its position; without `size`
  a square centred on it that reaches 100 m past the farthest corner of the map's shapes.
  Polygon water with fewer than 3 vertices (the engine skips those) and non-positive sizes
  are left out with an issue.
- Defaults for omitted attributes: depth 10, wave 0.5, ripple 1, motion 0.5, foam 0.5
  (foam clamped to 0–1). Water colour and visibility have no field in this engine.

## Joint (7) — 106 bytes, ropes 147 + 24·knots

| Off | Kind | Field | Notes |
| --- | --- | --- | --- |
| 0 | u32 | joint_type | 1 ball (336 in test.bin), 2 hinge (26), 3 prismatic (none), 4 rope (73) |
| 4 | u32 | shape_a | shape entity id; 0 or an id not in the table = attached to nothing |
| 8 | u32 | shape_b | shape entity id; same rule |
| 12 | vec3 | pos_a | attach point in the frame of **shape_a's body** |
| 24 | vec3 | pos_b | attach point in the frame of **shape_b's body** (world frame when 0) |
| 36 | vec3 | axis_a | hinge/prismatic axis in body A's frame (0 for ball and rope) |
| 48 | vec3 | axis_b | the same axis in body B's frame |
| 60 | u8 | connected | 1 for all |
| 61 | u8 | collide | XML `collide` (ropes: 1) |
| 62 | f32 | rot_strength | XML `rotstrength`, default 0.5 |
| 66 | f32 | rot_spring | XML `rotspring`, default 0.5 |
| 70 | quat | hinge_rot | `conj(body A rotation) * body B rotation`, **ball joints too** (identity for ropes) |
| 86 | f32 ×2 | limit_min, limit_max | hinge and ball: radians (XML `limits` is degrees); prismatic: metres; 0 0 = none |
| 94 | f32 | max_velocity | 0 in test.bin |
| 98 | f32 | strength | 0 in test.bin |
| 102 | f32 | size | XML `size`, default 0.1 (ropes 0.2) |

Frames: attach points and axes are in the two **bodies'** frames, not the shapes'. True
for all 358 attached ball and hinge joints in test.bin, as is the `hinge_rot` formula:
it is the relative rotation of the two bodies the joint holds at rest. A shape's own
offset inside its body plays no part.

Rules for building joints from XML (`tdmod_obey._joint`, checked in the engine):
- The axis a hinge turns around and a prismatic joint slides along is the `<joint>`'s
  **local Z** axis. Of 90 Russian Town hinges on one edge of a slab-shaped part (doors,
  lids, shutters), local Z runs along that edge for 88.
- Shape A is the `<vox>`/`<voxbox>` the joint sits in, else the nearest shape; shape B is
  the nearest shape of **another body** with a solid voxel within the joint's `size`. In
  test.bin every joint point is within `size` of both shapes (356 of 358 within size/2).
- An end with id 0 (or unresolved) attaches to nothing: it does **not** hold the other
  end to the world (test flaps fell). A joint with only one shape therefore does nothing;
  joints between two fixed shapes and joints on a vehicle wheel (the car code turns the
  wheels) are left out.
- Limits hold exactly: the engine's angle is shape A's turn against B (a test flap
  stopped at −45°).
- Defaults when the mod leaves an attribute out (test.bin, where every rope carries 0.5 /
  0.5 although ropes take no rotstrength/rotspring in XML, and all 26 hinges have size
  0.1): size 0.1, rotstrength 0.5, rotspring 0.5, collide false. Mods write
  `rotspring="0"` 632 times, so the default is not 0.
- `collide="false"` does not stop a jointed part colliding with a **fixed** partner (the
  static world body or its own fixed shapes): parts that touch their partner can jam.
- `<vox prop="true">` is its own loose body at any depth: car doors, hoods and boot lids
  are props inside the chassis body, hinged to it. Treating them so cut Russian Town's
  partnerless joints from 671 to 119.

Rope (type 4) continues:

| Off | Kind | Field | Notes |
| --- | --- | --- | --- |
| 106 | f32 ×4 | color | RGBA, alpha skipped; default black (72 of 73) |
| 122 | f32 | rope_unused | 0, skipped |
| 126 | f32 | rope_strength | 1 for all (XML `strength`) |
| 130 | f32 | rope_maxstretch | 0 for all, skipped |
| 134 | f32 | rope_length | rest length |
| 138 | f32 | segment_length | = rope_length / (knots − 1) exactly |
| 142 | u8 | rope_active | stored as a bool; nonzero for 54 ropes (most 60), 0 for 19 (18 of them still have knots): meaning unclear; the loader writes 60 |
| 143 | list<vec3 pos, vec3 old_pos> | knots | world space, 0–212 per rope; old_pos = pos for every knot; the engine reads pos only |

Teardown's `<rope>` has `slack`, `strength`, `maxstretch`, `color` and two `<location>`
children for the ends. The loader puts the knots on the straight line between the ends;
rope length = end distance + slack (at least 0.05 m); segments of about 0.4 m (test.bin:
0.40–0.42 m) and never fewer than 10 knots (at most 256). Each end holds the nearest
shape with a solid voxel within 0.1 m, else id 0. test.bin's knot polylines are about
2 % longer than `rope_length` (20.82 m vs 20.43 m): compiled ropes start slightly
stretched. Ropes break under heavy loads (a 0.6 m masonry cube fell; a 0.3 m wooden
lamp hangs at 5 % stretch).

## Vehicle (8) — variable

| Kind | Field | test.bin (front loader / pickup / semi / boat); loader rule |
| --- | --- | --- |
| u8 | flags | skipped; 0 |
| u32 | body | chassis body id |
| vec3 + quat | pos, rot | the `<vehicle>` transform, which is also the chassis body's frame |
| vec3 + quat | pos2, rot2 | skipped (e.g. -0.05 1.1 -0.3, identity); loader: 0, identity |
| list<u32> | wheels | wheel entity ids (4 / 4 / 12 / 0) |
| f32 | topspeed | m/s: 6.94 / 20.8 / 19.4 / 13.9 (XML km/h ÷ 3.6, default 70 km/h) |
| f32 | reverse_speed | min(topspeed, 30 km/h) in all four |
| f32 ×6 | spring, damping, acceleration, strength, friction, max_steer | defaults 1, 1, 1, 1, 1.3; max_steer 0.5236 (30°) |
| u8 | handbrake | 0 |
| f32 ×4 | antispin, steerassist, assist_multiplier, antiroll | assist_multiplier 1.5; others default 0 |
| str, f32 | sound, sound_pitch | "frontloader" 1, …, "musclecar" 0.8 (XML `sound="name pitch"`) |
| vec3 ×4 | camera, player, exit, propeller | vehicle-local; 0 = unset; only the boat has a propeller |
| f32 ×2 | difflock, health | health 1 |
| u32 | voxel_count | 17,886 / 7,601 / 15,801 / 22,246 (meaning not pinned down); loader: solid voxels of the chassis body |
| list<u32> | refs | the vehicle's body ids (chassis first) |
| list<vec3 + quat> | exhausts | from `<location tags="exhaust">`, vehicle-local |
| list<u32 body, vec3 pos, f32 radius, u32 voxels> | vitals | from `<location tags="vital">`; pos in that body's frame; radius 0.5; voxels within it |
| f32 | bounds | 11.6 / 6.1 / 17.9 / 11.3 (formula not pinned down); loader: diagonal of the vehicle's shapes' box in the vehicle frame |

- The chassis is the vehicle's **first `<body>`** (its shapes go into the vehicle's own
  body); the vehicle's other bodies and props become parts (`refs`, children after the
  chassis), in XML order.
- `updateWaterPhysics` gives buoyancy to vehicles only (see Water).
- The game has no vehicle engine sounds, so `sound` can be written as the mod names it.

## Wheel (9) — 109 bytes

| Off | Kind | Field | Notes |
| --- | --- | --- | --- |
| 0 | u8 | flags | 1 (skipped) |
| 1 | u32 ×4 | vehicle, vehicle_body, body, shape | entity ids: the vehicle, its chassis body, the wheel's body and shape |
| 17 | vec3 + quat | pos, rot | wheel body relative to the chassis body |
| 45 | vec3 + quat | pos2, rot2 | zeros and identity in test.bin |
| 73 | f32 ×4 | steer, drive, travel_min, travel_max | XML `steer`, `drive` (default 0), `travel` (default −0.1 0.1) |
| 89 | f32 | radius | = wheel shape height × voxel size / 2 (all 20) |
| 93 | f32 | width | = wheel shape thickness (x) × voxel size (all 20) |
| 97 | f32 | angular_speed | 0 at load |
| 101 | f32 | extra_a | ±width for single wheels, 0 for twin wheels (meaning unknown); loader: width signed like pos.x |
| 105 | f32 | extra_b | = −pos.y (all 20) |

A `<wheel>` in the chassis becomes this record (child of the chassis) holding its own
**static** body (body byte 53 = 0, as in the built-in maps), which holds the wheel shape.
The shim's `car.h` reads only the resolved wheel body (`WheelInstance+0x68`) and chassis
body (`+0x6c`) from a wheel record; everything else it measures from the shapes. It drives
up to 32 wheels per car (v55; it took only the last 6 wheel records of a bigger car, which then did
not move: Lockelle's 10-wheel crane). AVF Vehicles MP's 175 t 10-wheeler drives 13.6 m in 3 s.

## Trigger (11) — 66 + string + 8·points bytes (one sample)

`u8 flags`, transform (read as one 28-byte block), `u32 trigger_type` (2), `f32 radius`,
`vec3 size`, `f32 height`, `list<f32 x, f32 z> points` (skipped), sound string
(`indoor/factory2.ogg`), `f32`, `u8`, `f32`. Triggers drive scripts; the loader leaves
them out and `.tdmod` validation refuses them.

## Empty shapes

A shape with a (0, 0, 0) grid has RLE length 0 and **no palette field**: the engine reads
`f32 scale` and the 8 trailing bytes right after the RLE length (test.bin shape 923). The
reader accepts it; `.tdmod` validation still refuses empty shapes.

## Physics facts that shape the results

- One `Physics::step` per frame (dt = frame time): a body dropping more than about 2.5 m
  tunnels through a 1 m voxbox floor at 60 Hz. Placed bodies start asleep, so nothing
  moves until it is disturbed.
- Shape transforms are relative to their body; body transforms are world transforms.

## Where the engine keeps them (x86_64 SceneData)

waters `+0x60` (96 B each), locations `+0x78` (80 B), joints `+0x90` (200 B), vehicles
`+0xa8` (104 B), wheels `+0xc0` (128 B); bodies `+0x18`, shapes `+0x30`, lights `+0x48`
(164 B). Read from the vector sizes after parsing test.bin and the synthetic scene.
JointInstance (static reading of the joint branch): type +0, ids +4/+8 (resolved shape
indices +0xc/+0x10, −1 = attached to nothing), pos_a +0x14, pos_b +0x20, axis_a +0x2c,
axis_b +0x38, limits +0x44/+0x48, hinge_rot +0x4c, rot_strength +0x5c, rot_spring +0x60,
max_velocity +0x64, strength +0x68, size +0x6c, rope_length +0x70, color +0x74,
rope_strength +0x80, segment_length +0x84, rope_active +0x88, knot positions vector
+0x90, connected +0xa8.

## Open points

- Base-game assets are referenced by most maps and are in neither the mod ZIP nor the APK:
  Russian Town has 63 references to missing files (mostly base-game vehicles and boats such
  as `vehicle/van1.xml`, `boat/woodboat.xml`), the Titanic map 881 `BUILT-IN/prefab/...`
  instances (`docs/MAP-TEST-SET.md`). They cannot be built on the phone.
- Teardown's water without vertices (v55 infers a centred box or the whole map; the rule maps
  ask PC Teardown); whether a rope end with id 0 is
  pinned in the world (joints with an id-0 end are not).
- `voxel_count`, `bounds`, wheel `extra_a`, vehicle `pos2/rot2`, `rope_active` and the
  trigger fields follow test.bin conventions until their meaning is pinned down.
