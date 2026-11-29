# Mod system research (2026-11-19, before v38)

What was checked before building the `.tdmod` system, with the evidence. "Verified"
means checked here on the desktop; nothing in this file has run on a phone.

## 1. What the phone engine loads

- **Only its own binary scene.** `libTeardownCore.so` (v4.2 recompile) exports
  `readSceneHeader(SceneReader&, ...)`, `readEntity(SceneReader&, ...)` and
  `SceneFile::parse`; it has no XML parser symbols (no TinyXML, no `<scene`
  strings; the one `<?xml` string writes `options.xml`) and no `.vox` loader.
  APK `assets/vox/tool/*.vox` exist but no loader references `.vox`. Verified by
  symbol and string scans of all of `nm -DC` and `strings`.
- So a map mod must ship a converted scene, made on a computer. This is how the
  built-in "NYC (from .vox)" maps were made.
- The patched asset reader opens private files only at the exact path
  `bin/user_maps/map_DDDD.bin` (logs/v4/README.md); levels start with
  `Command("game.startmission", "user_maps/map_DDDD")`. Map mods use slots
  1000-1999; the old importer used 0001-0099 (those files are left alone).
- The scene header (decoded in `tools/tdmod_scene.py`): 104 fixed bytes (spawn
  position +44, rotation +56), the skybox path (`data/env/day.dds`, `daw.dds` or
  `sunset.dds`, the only three skies on the phone), 130 bytes (fog colour at +81,
  fog start/end/amount/exponent at +97; a float at +56 follows time of day but is
  not identified), the ambience sound and volume, a boundary polygon, a 34-byte
  tail. 7 of 8 built-in maps round-trip byte-exact; `test.bin` has vehicles and
  joints (entity type 5+) the writer does not handle yet.
- **No snow anywhere in the engine** (no `snow` string or symbol). Rain/wetness
  /puddle shader inputs exist.

## 1b. Bodies, materials and particles (v40, checked on the x86_64 engine)

- Body record (56 bytes after the entity header): byte 0, position at 1, quaternion
  (x, y, z, w) at 13, then zeros; **byte 53 = dynamic, byte 54 = awake at load**.
  Shape transforms are relative to their body (the engine computes the world
  pose). `tools/harness/scene_check.cpp`: a dynamic body 20 m up fell to the
  ground; a static one stayed.
- Material number in each palette entry (byte 0): 0 none, 1 glass, 2 wood,
  3 masonry, 4 plaster, 5 metal, 6 heavy metal, 7 rock, 8 dirt, 9 foliage,
  10 plastic, 11 hard metal, 12 hard masonry, 13 ice, 14 unphysical
  (TTFH/Teardown-Converter `src/scene.h`; the built-in maps use exactly 0-13).
  Teardown takes a `.vox` voxel's material from its palette row of 8
  (`src/vox_writer.cpp` td_notes): glass 1-8, foliage 9-24, dirt 25-40, rock 41-56,
  wood 57-72, masonry 73-104, plaster 105-120, metal 121-136, heavy metal 137-152,
  plastic 153-168, hard metal 169-176, hard masonry 177-184, ice 185-192,
  unphysical 225-240. Before v40 every converted voxel was plaster.
- Russian Town has 1,779 `prop="true"` vox and 14 dynamic bodies; before v40 they
  were all part of the static world (the floating objects in the user's video).
  Written as dynamic bodies asleep at load (woken all at once, 2,000 props
  settling cost 60 ms a physics step on a desktop; asleep: 0.03 ms).
- Particles: `ParticleSystems::spawn(system, ParticleParams const&, pos, vel, life, sprite)`;
  ParticleParams (66 B): colour start/end at 0x00/0x10, radius start/end 0x28/0x2c,
  vertical acceleration start/end 0x30/0x34, drag 0x38/0x3c, two flags 0x40/0x41
  (from spawnFireEmber/spawnFireSmoke, ParticleSystems::age/integrate). Systems
  0, 1, 3, 7 have the collide flag, but `collideParticles` did not stop falling
  flakes on the converted ground in `tools/harness/particle_check.cpp`, so snow
  flakes are traced once with `raycastScene` at spawn instead (snow_particles.h).
- **How the built-in Test map is built (v41, `scene_check` DUMP_BODIES):** 596
  bodies: 74 fixed (409.7 M voxel cells: buildings, ground) and 522 loose, all
  asleep at load, 1.9 M cells together; 494 of them under 10,000 cells (10 m^3 at
  0.1 m), the biggest are the vehicles (up to 137k cells, 12 m). v40's Russian
  Town had 1,974 loose bodies (8.4 M cells, 110 longer than 6 m), 433 of them
  hanging or floating and 275 overlapping something: a shot woke a cluster that
  fell or pushed itself apart (user video). The converter now sorts objects the
  way the Test map is built (`sort_loose`): loose only if small (props <= 10 m^3
  and 4.5 m; vehicles/dynamic bodies <= 160 m^3 and 13 m), overlapping solid
  voxels < 2 % (vehicles 6 %), and resting on something (voxels 0.15 m under its
  lowest layer); others join the fixed world as placed. Russian Town: 1,017 loose,
  957 fixed (249 too big, 275 overlapping, 433 hanging/floating). Real engine,
  every loose body woken at once: 9.1 ms/step (Test map 7.1 ms; v40 48 ms), none
  through the floor; everything within 15 m of the spawn woken: 18 moved
  (v40: 61), 0.58 ms/step (v40: 1.79 ms).
- **v42, user's v41 phone report ("still loose, some even floats"; a shot moves too
  much):** three converter bugs and one engine behaviour. (1) A prefab file keeps the
  pos/rot its top entity had where it was saved in the editor (Russian Town's
  `trashcan-big.xml`: `pos="6.5 0.4 9.0" rot="0 92 0"`); Teardown replaces it with the
  `<instance>` transform, the converter added both, so every such prefab was metres
  off, turned and 0.4 m in the air. (2) Desktop physics drops an object placed a little
  above the ground as the map starts; ours load asleep, so `settle_objects` lowers each
  object onto the first solid voxel under it (at most 1.2 m; Russian Town: 388 lowered,
  big bins now 0-0.1 m from the ground instead of 0.4-0.5 m). (3) Car parts (nested
  dynamic bodies, jointed props such as the radio and switches outside `<vehicle>`)
  were separate loose bodies; joints are not supported, so they join the car
  (`join_jointed`, 107 parts). (4) `App::carve` wakes every sleeping body whose shape
  bounds are within max(1 m, hole) of the hole (`Physics::wakeNear`, x86_64 0x1452a0);
  the shim now passes half the hole radius for bullets, the sledge and debris (blasts
  of 1 m and more unchanged; `native/wake_limit.h`). Real engine: rifle-sized holes at
  12 objects woke 16 instead of 30; everything woken at once moves 206 of 1,104 (v41:
  296 of 1,017), none through the floor; ground rays 1600/1600.
- **v43, user's v42 phone report (screenshot; "still lags a lot", "everything feels
  unconnected, even the street lights ... toys with a stand", "group everything that
  is not supposed to be independent into a solid, the same for the independent
  objects"):** how the engine keeps the fixed world in place, found on x86_64 and
  checked in the harness (`scene_check` SPLIT, SPLIT_GRID): after a hit,
  `App::splitDamaged` runs `splitBodyIntoIslands(scene, body, boxLo, boxHi, ...)`; the
  body's shapes are grouped by `shapesTouch` (solid voxels within (scale a + scale b)/2
  + 0.04 m, constants at 0x80250/0x802d0, so only face neighbours), and every group
  lying inside the box that does not touch a shape reaching outside it becomes a new
  dynamic body. `splitVoxelComponents` (offset table at 0xa4100) splits a carved shape
  with 6-connectivity. v42 Russian Town: 951 parts of the fixed world (3,301 shapes,
  87 M cells, whole building parts, every street light) touched nothing; 6,750 hit-sized
  boxes (6 m) over the map broke 120 pieces off (then 15.8 ms/step); the Test map: 0.
  The converter (`tools/tdmod_solid.py`) now voxelises the fixed world again on one
  world grid (later parts win; half-cell placements nudged by 1e-4 so they leave no
  holes), finds its face-connected parts (39,139 in Russian Town, mostly leaves and thin
  rotated details), treats parts touching the heightmap ground, unbreakable shapes or
  at least 4 m wide as held, bridges every other part with one straight line of voxels
  (<= 1.5 m, its own material, shortest of the six directions, down first) to the
  nearest other part or the ground, and cuts the result into 64^3-voxel blocks with
  shared palettes (<= 250 colours, 25 palettes). Each loose object with several shapes
  becomes one shape in its own frame, its parts bridged to its biggest part (81
  objects). `seat_loose` then moves loose objects up or down (<= 0.15 m) to rest on
  the rebuilt surfaces. Russian Town 0.6.4: 5,278 shapes (12,200), 385 M cells, 1,941
  small parts (96 k voxels, 0.3 %) more than 1.5 m from anything stay unconnected.
  Real engine: the same 6,750 boxes break 5 pieces off (8 k cells), 0.68 ms/step
  after; harness peak 0.80 GB (v42 0.62, test.bin 0.88); all loose objects woken at
  once 21 ms/step (v42 30; Test map 11.5 for half as many objects), 245 of 1,104 move
  more than 5 cm (Test map 152 of 522); ground rays 1600/1600.
- **v44, user's v43 phone screenshot and video ("this looks weird ... can the voxels
  rotate freely?"):** they can: every shape has its own rotation and voxel size, and
  v42 kept them. v43 re-gridded every fixed shape onto the world grid, so slanted
  curbs, fences and signs became stairs and stripes. Now only shapes already on the
  grid (axis-aligned, the map's voxel size, placed on the grid: 1,321 of 5,769 in
  Russian Town) are merged into blocks; the other 4,448 keep their rotation and size
  (all 4,751 such v42 shapes are in v44 unchanged) and take part in the connection
  step as "ghost" cells, which connect only within their own shape. A bridge that
  meets one fills the cells it overlaps, so the engine sees them touch. Kept shapes
  hold on the ground only where a cell lies wholly under the surface (an 8 mm sign
  near the ground broke off otherwise). Parts >= 8 m wide hold by themselves (a 4 m
  part fits inside a 6 m hit). Moving an object onto the ground now moves its origin
  too, so its parts stay on its grid. Russian Town 0.6.5: 14,021 shapes; 6,750 hit
  boxes break 11 small pieces off (v42 120, v43 5); 0.75 GB; 0.02 ms/step idle, 40
  ms/step with all 1,104 loose objects woken at once (v42 30, v43 21).
- **v45, user's v44 report and request ("the fence falls, some clipping through the
  floor"; "make your own version of this mod which only has two groups: solid base
  and independent objects, cars are drivable, with the foggy sky and environment ...
  in the APK"; "the mod loader system has the foggy option so mods can use it, use
  the game's graphic engine"):** three mod-system options (game 39, `TDMOD-FORMAT.md`),
  all applied by the game with the engine's own systems:
  - `map.solid`: the shim hooks `splitBodyIntoIslands` (one PLT slot on all four
    ABIs; its result is unused by `App::splitDamaged`) and skips it for body 0 of a
    map mod that asks for it, so the base never breaks into falling pieces while hits
    still carve. No converter bridges are needed for such mods.
  - `map.vehicles`: `car::init` builds cars from the level's wheel records and, now,
    from a list of [chassis, wheel bodies] (wheel record -1, like spawned cars).
    `Physics::build` is called only by `App::loadLevel` (x86_64 call graph); its hook
    marks a level load, and the mod's list applies to the next level (and to restarts,
    recognised by the same body count). The converter writes each `<wheel>` of a
    `<vehicle>` as its own static body (as in `test.bin`), keeps it with its car while
    sorting/settling, and lists cars with 3-6 wheels. Russian Town: 24 cars; real
    engine (`tools/harness/mod_cars.cpp`): all 24 found and upright, 19 drive 5 m or
    more forward or back from where they are parked (the rest are boxed in).
  - `map.weather.fog`: patched into the scene header (fog colour at mid+81, params at
    mid+97) at install, so the engine draws it as the scene's own fog. `--fog heavy`
    (0.76/0.79/0.83, 4-130 m, density 1, exponent 1.4) for Russian Town Winter 0.7.0.
  Loose objects that still overlap the base after seating join the base (40), so they
  cannot clip through it when woken. The mod ships inside the APK
  (`assets/mods/russian-town-winter.tdmod`, `make apk-assets`) and installs itself on
  first start. Real engine: 12,702 shapes, 0.64 GB, idle 0.01 ms/step, all 1,064 loose
  objects woken 15 ms/step, ground rays 1600/1600.
- Particle sprite: `ParticleSystems::spawn`'s last argument is stored at particle
  +0x6c (-1 becomes 0); smoke passes -1, embers 4. `gfx/particles.png` is a 4x4
  sheet: 0 smoke, 1 sparks, 2 bubbles, 3 foam, 4 solid disc, 5 smoke wisp, 12 rain
  streaks, 13 blur, 14 splash, 15 rings. Snow uses 4 (v40 used the smoke puff:
  faint, user report).
- Memory (harness peak RSS): Russian Town at 0.1 m with solid ground columns to
  the foundation 2.9 GB; with a 2 m ground crust 1.5 GB; with the ground at 0.2 m
  and everything else at 0.1 m 0.62 GB. Built-in test.bin: 0.88 GB.

## 2. Russian Town Winter (TEARDOWN_BETA asset, 216 MB)

- `main.xml`: `<environment template="winter_night_snow" slippery="0.3"
  snowamount="0.4 0.2" snowonground="true"/>`, scene version 2.0.3, 6 `<vehicle>`
  entries, about 20 `<script>` tags (rotating props, police lights, tanks, sandbox),
  360 `.vox`, 106 `.ogg`, 49 `.lua`.
- Ground comes from `MOD/assets/ground.lua` + `heightmap.png` (the converter
  recognises this generator by SHA-256 and bakes it without running it; the v0.2
  converter did the same, confirmed walkable on the user's phone).
- Snow on the phone, as built: snow on the ground is **baked into the voxels**
  at conversion (the top voxel of every column open to the sky, 893,402 voxels on
  this map); falling snow is **drawn by the game** (`native/snow.h`,
  `snow_gl.h`): GL ES 2/3 points around the camera, fading out under roofs (one
  ray up every 0.3 s). Rendered and state-checked on headless Mesa (`test_gl`).
- The converted scene loads in the **real x86_64 engine** on the desktop
  (`tools/harness/scene_check.cpp`): parsed (1 body, 6424 shapes), 120 physics
  steps, 1600/1600 ground rays hit with the same height range (-5.1 .. 32.9 m) as
  the phone-confirmed v0.2 map.

## 3. Workshop mods and the Teardown Lua API

- A Workshop mod is `info.txt`, `main.xml` (+ other level XML), `.vox`, `.lua`
  scripts against the Teardown API, sounds, `preview.jpg`.
- On the phone, the engine's Lua binds a game API for its own UI and HUD scripts
  (`UiText`, `GetString`, `Command`, ...) **plus the full `io` and `os` libraries**
  (the old importer used `io.open`, `os.rename`, `os.remove`). Running a mod's Lua
  in that state would give it the account file (`tg_account`), the shim's
  `FpAccount*` / `FpSocial*` / `FpNet*` / clipboard bindings and any file in the
  app folder. Converted scenes carry no script entities, so a map mod brings no
  code with it.
- Decision for format 1: **no mod Lua at all.** `.lua` files are refused by the
  game, the packer and the bot. A later format can add a script type that runs in
  a fresh `lua_State` with only an allow-listed API (no `io`, `os`, `require`,
  `loadfile`, `dofile`, no `Fp*` bindings, no `Command`), which needs native work
  in the shim to create and drive that state.

## 4. Vehicle mods

- `native/spawn.h` copies a level's own car (chassis body + wheel bodies) with
  `spawnDebrisBodies`, `Physics::addBody`, `addShapes`; `car.h` drives any
  chassis that has wheel records (entity data from the scene: `VehicleInstance`,
  `WheelInstance 0x80 B`; references/vehicles.md).
- A vehicle mod therefore needs a scene fragment with a vehicle + wheel entities
  in the engine's format. The converter writes only bodies, shapes and lights;
  `test.bin`'s vehicle/wheel/joint entity layouts (type 5+) are not decoded yet.
  Workshop vehicles in Russian Town are kept as static scenery. Next step: decode
  those entity types from `test.bin` (the writer already refuses them cleanly),
  then emit them in converted maps and as `type: vehicle` mods spawned via
  `spawn.h`, synced like built-in cars (protocol 5+).

## 5. Library storage

The Cloudflare Workers/D1 + Telegram design was removed in v66 (the user does not want
Cloudflare). A public library on another service is to be planned later.
