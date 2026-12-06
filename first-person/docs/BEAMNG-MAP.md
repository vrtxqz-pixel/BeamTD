# BeamNG maps (v78, v81)

A BeamNG.drive level in the game as BeamNG's own models, not voxels: its buildings, props, trees,
terrain, roads and water drawn as meshes with BeamNG's detail levels and a draw distance, solid for
the player and the soft-body cars, and indestructible. Like the cars (`docs/SOFTBODY.md`), a level is
converted on a computer from the player's own BeamNG data (`content/levels/<name>.zip` from the
same `gamedata.7z`); nothing of BeamNG's ever goes into git or the skill ZIP.

## Converting

```sh
unzip GridMap.zip -d /tmp/levels/gridmap      # gamedata/content/levels/GridMap.zip
python3 tools/beam_level.py --root /tmp/levels/gridmap --level GridMap -o gridmap.bmap \
    --report gridmap.json --mod gridmap-mod   # the map, and a map mod folder around it
python3 tools/tdmod_pack.py pack gridmap-mod -o beamng-gridmap.tdmod
python3 tools/bmap_read.py gridmap.bmap       # what the file holds, read with the game's checks
```

`tools/beam_level.py` reads `main/**/items.level.json` (TSStatic shapes with their rotation, scale
and collision type, the terrain block, decal roads, water blocks and planes, spawn spheres, the level
info's sun and fog), the forest (`forest/*.forest4.json` and `art/forest/managedItemData.cs`), the
`.ter` terrain (v7 to v9: heights, the material of each vertex) and every `*.materials.json`
(materials and terrain materials, textures to ETC2 with mipmaps). A `.dae`'s mesh nodes are its
detail levels: the trailing number is the size in pixels from which BeamNG draws it (`rock_a400`
near, `rock_a10` far), `nulldetail<n>` draws nothing below the next size up, `Colmesh-*` is the
collision mesh (collision type "Visible Mesh" collides with the drawn mesh, "None" with nothing),
`bounds` is skipped. Coordinates are the cars' (`tools/beam_convert.py`): engine = (-x, z, y).

Grid Map: 31 MB, 42 textures (7.9 MB), 28 materials, 186 meshes in 132 shapes, 3,461 instances
(667,063 triangles at full detail, 148,196 unique on the GPU), a 1024 x 1024 terrain at 1 m, 50 roads
(25 invisible ones skipped), 6 water surfaces, 270,626 collision triangles, 5 spawns; 4 s to convert.

## The map mod (game 40)

`mod.json` names the map with `"map": {"mesh": "map/level.bmap", ...}` and `"requires": {"game":
40}` (`docs/TDMOD-FORMAT.md`). The installer reads `map/level.bmap` back whole and checks it as the
game will. The mod's scene (`map/scene.bin`) is near-empty: the level's spawn, its sun and fog, and
one 10 cm voxel 3 m under the ground at the spawn, because the engine's scene needs a shape
(`convert-map` refuses a scene with none); the BeamNG map hides it and nothing stands on it.

`make apk-assets BUNDLED_MODS="russian-town-winter.tdmod beamng-gridmap.tdmod beamng-peppervalley.tdmod"`
ships them in the APK; the game installs bundled mods one after the other on first start
(`kBundledMods`, `fp_shim.cpp`).

## A large level: Pepper Valley (v81)

RLS Pepper Valley 2.21 by Raceless ([BeamNG repository](https://www.beamng.com/resources/rls-pepper-valley.31372/),
1.4 GB) is Johnson Valley's desert with new roads and areas. Its ZIP holds the level, but many of its
shapes and materials live in the game's other levels and `gameengine.zip`'s `art/`: each of those is
one more `--root`, searched in order (a file none holds is reported under `missing_shapes`):

```sh
unzip rls_peppervalley_release.zip -d /tmp/levels/pv
unzip gamedata/gameengine.zip 'art/*' -d /tmp/roots/ge   # and each level ZIP into its own root:
# hirochi_raceway driver_training Industrial west_coast_usa Utah automation_test_track jungle_rock_island
python3 tools/beam_level.py --root /tmp/levels/pv --root /tmp/roots/ge --root /tmp/roots/hirochi ... \
    --level peppervalley -o pv.bmap --report pv.json --mod pv-mod --mod-id beamng-peppervalley \
    --mod-name "Pepper Valley (Johnson Valley)" --mod-author "Raceless (RLS), from BeamNG" \
    --mod-description "..."
python3 tools/tdmod_pack.py pack pv-mod -o beamng-peppervalley.tdmod
```

What it needed beyond Grid Map:

- **Prefabs** (`tools/beam_prefab.py`): 249 `.prefab` / `.prefab.json` files, 2,030 objects, placed
  by the Prefab's position, rotation and scale (see the module's notes on the two formats' origins).
- **PBR terrain materials** (BeamNG 1.5 on): a base colour tiled every `baseColorBaseTexSize`
  metres with grey-centred detail and macro maps, beside 0.21's diffuse and detail.
- **Opacity maps** (BeamNG 1.5 materials): a cutout's or glass's alpha is its first stage's
  `opacityMap`, not its colour map's alpha (19 of Pepper Valley's: the trees' leaves, fences, road
  lines, logos; without it they drew as solid cards). Only the maps' converter reads them
  (`tools/beam_render.py`, `opacity_maps`); the cars keep their colour maps' alpha.
- **Forest collision by shape** (`SCL1`, `native/bmap.h`): 694,963 forest items. Each shape's
  collision mesh is written once and each instance tested through its own matrix, from a grid of
  cells (written out per instance, the rocks alone would be about 45 million triangles).
- **Mesh roads**: solid on every face as in BeamNG, drawn where their material shows. Decal roads
  keep only the samples a bend or bump needs (within 3 cm, Douglas-Peucker): every sample of the 5,132
  roads would be 68 MB of vertices.
- Items placed more than 1,000 km out (21 forest items at z = -2.5e32) are skipped.
- **Hidden decal roads** (v82) are skipped like hidden objects: layouts a level's scripts show. Pepper
  Valley has 55, among them a race track's 26 `BlankWhite` guides that drew as 75,000 m^2 of plain grey
  bands across the desert.
- **Substitutes** (v82, `SUBSTITUTES` in `tools/beam_level.py`): a material of a newer BeamNG than the
  player's data (or whose textures moved there) is drawn with an older equivalent when the level finds
  nothing for it: Pepper Valley's corrugated sheds (`corrugated_modern`), sponsor boards (Hirochi's
  `sponsors`), concrete, plastic barriers (Hirochi's), dealer billboards and two trims; the report lists
  them (`materials_substituted`) and every material's name by index (`material_names`).
- **Ground overlays are matte** (v83): 38 of Pepper Valley's decal road materials (tyre marks, dirt
  edges, worn and patched asphalt, sand drifts, erosion, mud, the road lines) are translucent with an
  opacity map, so the glass rule above made them glass, and glass is glossy: in the game's lighting they
  mirrored the sky as flat white and blue patches across the roads and the gas station (the desktop map
  renderer has no reflections and showed them dark). A decal road is now blended by its opacity (dithered
  into the G-buffer like the cars' glass, blended on the mesh renderer) with the plain material, not cut
  out at half opacity; a translucent material is glossy only when its name says glass, window or
  windshield (Pepper Valley's `m_dirt_road` on a mesh was the other). Its stage's `baseColorFactor`
  tints it and `opacityFactor` scales its opacity (BeamNG 1.5; both read for the maps only, the cars
  are unchanged): the decals are 0.44-0.85 strong, and `street_asphalt1`, with no colour map, was white.
- **20 terrain materials** (v83): the terrain shader blended 16; Pepper Valley's last four (`RLS_SAND`,
  `rlsasphalt`, `asphalt2`, `rls_concrete`, 20,000 m^2 around the airport and the city) drew as
  `RLS_MYMUDBOUNTY`. Now 32 (`kTerMats`, `native/bmap_gl.h`).

Result (v82): 254.7 MB (`kMaxMesh` is 256 MiB), packed to a 139.3 MB `.tdmod`; 231 textures, 202
materials, 6,162 meshes in 5,442 shapes, 725,383 instances (632,289 colliding through 243 shapes), 5,085
roads, a 4096 x 4096 terrain at 0.75 m, 20 spawns; 100 s and 3.3 GB of memory to convert. 42 shapes (378
instances: cones, drag-strip trees, garage props) exist only in newer BeamNG versions than the data
used and are missing; what still draws without a texture (4,000 m^2 besides the water) is mostly the
power lines and light fittings, which BeamNG colours per vertex (not read). Installing it peaks at 386 MB
(Grid Map 45 MB) and takes 243 MB of storage; the desktop engine peaks at 1.37 GB with it loaded. At the 1
km draw distance from the garage spawn (v81): 7,422 instances, 248,379 triangles, 312 draws and 124 terrain
chunks a frame.

## In the game

- **Loading** (`native/bmap_glue.h`, `native/bmap.h`): starting the mod's level maps the file
  (mmap) and checks every count, size and index before use; leaving the level unloads it. A damaged
  file is refused with a message in the log and the level runs without it.
- **Drawing** (`native/bmap_gl.h`): into the engine's G-buffer after the voxel world and lit with it,
  as the soft-body cars are; forward before the particles on the mesh renderer (Graphics VeryLow).
  Each frame every instance is tested against the view (frustum culling) and the draw distance, and
  draws the detail level BeamNG would at its size on screen. The terrain is drawn in 64 x 64-square
  chunks, coarser with distance (every 1st to 64th vertex, skirts hiding the steps), with BeamNG's
  terrain materials blended. Meshes, textures and terrain go to the GPU once per load.
- **Pause > Map** (`assets/ui/bmapview.lua`, only while a BeamNG map is loaded): draw distance
  250 m, 500 m, 1 km (default) or 2 km for the models (the terrain is always drawn), and detail Low,
  Normal or High (how soon the simpler models and coarser terrain take over). Saved in the game's
  files (`bmap_view.txt`) for every BeamNG map.
- **Collision**: the player's rays (standing, walls, steps, ceilings, the soft-body cars' spawn
  search) meet the terrain and the models' collision meshes; each soft-body car's nodes and tyres
  meet the triangles round it and the terrain every physics step (`native/bmap_sb.h`). Roads and
  water are drawn only: the player walks on the ground under the water. Falling 40 m below the
  map's lowest point (or below -120 m, whichever is lower) puts the player back at the spawn.
- **Indestructible**: the map is not in the engine's scene, so weapons, explosions and the engine's
  physics cannot change it. That also means the engine's own bodies (debris, props, bombs, the
  engine's vehicles) do not meet it and fall through it.

## Lighting, materials and shadows (v85)

The engine lights the map from its G-buffer, but its sun, sky (ambient), reflection and fog passes
look for occluders in its voxel volume only, and a BeamNG map's volume is one voxel. What v85 changes:

- **Materials** (`tools/beam_level.py` `surface_params`, `gbuffer_material`): each material's G-buffer
  values come from BeamNG's own data: a 1.5 material's `roughnessMap` mean or `roughnessFactor` and
  `metallicMap` / `metallicFactor`, an older one's specular strength and `specularPower`; shininess is
  (1 - roughness)^2, reflectivity 0.04 of it plus up to 0.6 for metal. Before, every material was one
  constant (0.02, 0.2): with the engine's Fresnel, up to 28% of every surface's colour became the sky
  at a glance (the grey, mirror-like ground, worse with Ray tracing on). Maps converted earlier draw
  their old constant matte (`bmap_gl.h` `surfaceOf`); the terrain is matte (0, 0.03). Reconverting
  changes only the material table (Pepper Valley: 3 of 62,204 4 KB pages; Grid Map: 1).
- **Shadow maps** (Options > Graphics > Shadow maps: Off, On, High; experimental, Off by default;
  `native/shadowmap.h`, `native/shadowmap_gl.h`): three cascades from the sun (10 / 35 / 120 m from the
  eye at 1024 x 1024; High 14 / 50 / 220 m at 2048), drawn before the G-buffer pass from the map's
  instances and terrain (`drawShadow`: the cascade's box; the terrain at the view's detail since v87,
  the instances a detail level coarser; decals, glass and water cast nothing; cutouts by their alpha)
  and the soft-body cars. The engine's
  sun pass is patched as it compiles (`native/shader_fix.h`) to multiply the sun by four filtered
  lookups; a pixel fully in the maps' shadow skips the engine's ray march. The far cascades are redrawn
  every second and fourth frame. The cars cast their shadow through the maps alone (v88: their
  contact shadow, a fake dark patch under them, is gone).
- **Ambient occlusion**: with Ray tracing off the engine's own screen-space AO already darkens the
  map; with it on, its traced AO saw nothing on a BeamNG map, so the traced ambient pass is patched to
  multiply by the same screen-space AO (6 samples) while a BeamNG map is loaded.
- **Light balance** (`native/daylight_glue.h` `beamLight`): on a BeamNG map the sky light is 0.6 of
  the level's (or Pause > Sky's), so the sun outweighs it as in BeamNG, and the volumetric light (god
  rays, Ray tracing on) 0.35, as nothing on the map shades it.
- **Speed**: every engine pass that marches the voxel volume (sun, ambient, reflections, lamps, god
  rays) first tests the volume's box and returns at once for a ray that never enters it, and matte
  materials let the reflection pass stop early. Pepper Valley's gas station at 1200 x 540 on the desktop
  renderer (llvmpipe; relative only): Ray tracing on 697 -> 352 ms a frame (shadow maps and AO on),
  Ray tracing off 445 -> 227 ms (256 ms with shadow maps On).

### v86: farther shadow maps, sturdier on the phone

The phone test of v85: "shadow map works only in level own sky, and the shadow map render distance
is too low".
- **Distance**: a fourth cascade, as BeamNG's last split: On reaches 400 m, High 800 m (v85: 120 and
  220), never past the map's draw distance (Pause > Map; nothing past it is drawn, so nothing casts).
  The first three are unchanged; without a BeamNG map there is no fourth. The third and fourth maps
  are redrawn one frame in four each (never both in one frame), and instances smaller than about a
  texel of a cascade are left out of it (the far map's texel is 0.76 m on High: rocks and bushes).
  Harness: the gas station's canopy shadow from 333 m is there to 800 m and gone when capped at v85's 220 m.
- **Steady sizes**: the cascades' size comes from the camera's corner angle, which the planner took
  out of the view-projection matrix in single precision; 1.4 km from the origin that moved by 1% as the
  camera turned (the 800 m map's radius by 7 m), and a radius crossing a quarter-metre step changed
  every texel (shimmer while looking round, v85's near maps too). Now in double (0.1 mm), and a radius
  is kept while it still holds the view.
- **Pause > Sky**: not reproduced on the desktop engine (High, Medium, Low; Ray tracing on and off;
  9:00, 12:00, 15:00 and the level's sun all shade as the level's own sky does). What the phone may
  hit and the desktop cannot, all fixed: a GL error something else left pending when the maps are
  made was taken for the GPU refusing them and kept them off until a restart; a lost GL context left
  them drawing into names that were no longer theirs; only the newest of several sun programs got
  the uniforms; a sampler object on their unit would replace the depth comparison. The FPS overlay's
  "Shadow maps" line now says how far they reach ("4 maps to 800 m") or why they are off (the sun
  pass not found, the sun too low, the GPU refused them with its error, no camera).

### v87: no stray shadows on open ground

The phone test of v86 ("good, average fps 22-30"): "some random shadow appears" - dark streaks and
blobs on Pepper Valley's open desert with nothing above them (Shadow maps High, Ray tracing off).
- **Cause**: v85 drew the terrain into the shadow maps a detail level coarser than the view (half the
  heights). A coarser level is a chord across every dip, rut and wash, so it lies up to tens of
  centimetres above the ground the camera sees there, more than the maps' bias near the camera; the
  ground under it shadowed itself, sharp-edged and as dark as a real shadow. Pepper Valley's 0.75 m
  heights: the coarser level stands more than 10 cm above them at 1.3% of the points, 20 cm at 0.17%
  (road edges, ruts, small washes), the next coarser pair 4.1% and 0.9%.
- **Found with** `shadowmaps casters m` (harness: 1 the terrain, 2 the instances, 4 the cars): at an
  open desert spot (-1510, 1338) with the camera 12 m up looking towards the sun, every stray shadow
  came from the terrain alone, none from the bushes or cars.
- **Fix** (`bmap_gl.h` `terLevel`): the shadow maps draw each terrain chunk at the level the view draws
  it at, one function for both. On the desktop renderer the shadow maps there took 7.0 -> 10.6 ms a
  frame on High and 3.2 -> 5.1 ms on On (llvmpipe, relative only); the instances stay a level coarser.
  Harness (`rh_shadowmaps.py`, terrain alone, High against Off): 1.36% of the open ground darker before
  (1.78% at 1200 x 540), none after.

### v88: no fake shadow under the cars; Pause > Sky checked again

The phone test of v87: "it works, but the shadow mapping doesnot work with custom sky. also i noticed
theres a fake shadow under every softbody cars, remove it".
- **The cars' contact shadow is gone** (`softbody_gl.h`): the dark patch drawn on a plane through the
  tyres since v72, when nothing else shadowed a car. The cars cast their shadow through the shadow maps
  only; with Shadow maps Off they cast none. `test_softbody_gl`: nothing is drawn under the car.
- **Pause > Sky**, not reproduced on the desktop engine again, now at the panel's own settings (its
  default 10:00 / heading 0 / height 55, the four presets, headings 90 / 180 / 270, brightness 50% and
  200%), on the GPU and the CPU sky paths: shadow maps on at every one ("4 maps to 800 m"). With the sun
  in the same place (Noon, heading 0, is the level's sun) the shadows are as dark under either sky (High
  / Off 0.65 against 0.67, linear). At the Sunrise and Sunset presets the sun stands 4 degrees up: what
  it lights on flat ground is a seventh of the sky light, so the shadows there all but vanish (the maps
  are on; it is the light).
- **The overlay says more** (`hud.lua`, `FpShadowMapInfo`): on, the sun's height ("4 maps to 800 m,
  sun 45 degrees up"); off with "the sun pass is not patched on this GPU" when the engine draws its sun
  pass with a program that does not hold the patch (`shadowmap_gl.h` `gPlain`: `h_glShaderSource`
  falls back to the engine's own text when the fix does not compile on a GPU, and before v88 the
  overlay then still said "4 maps to 800 m"). Harness: `shadowmaps unpatch` takes the sun programs for
  unpatched ones; `rh_shadowmaps.py` checks both.

## Roads for the minimap (NAV1, v84)

The converter also writes the level's AI road network, which BeamNG's Navigation app draws as its
minimap, as the map's last section, `NAV1` (format in `native/bmap.h`). Every byte before it is as
without it, and a map without it loads as before. It follows BeamNG's `lua/ge/map.lua`:

- **Which roads**: every `DecalRoad` whose `drivability` is above 0, hidden ones and `road_invisible`
  AI paths included (map.lua checks neither), plus the level's `map.json` segments between
  `BeamNGWaypoint`s (radius: the waypoint's largest scale). A road without `drivability` has BeamNG's
  default -1: tyre marks, lines and dirt are not roads. Mesh roads and other classes are not part of it.
- **Nodes**: by default a road follows its subdivided spline as map.lua does (points kept a road width
  apart, then Douglas-Peucker within 0.2 m or more), or its own nodes when `useSubdivisions` is false;
  looped roads close. Each node stores engine x and z and a radius of half the road's width.
- **Drivability**: each road's own value, which the app colours (0.1 or less brown, below 0.9 olive, else
  light grey). Gated roads keep it, as BeamNG 0.36 does; 0.22's map.lua made them 0.001, which would
  draw 454 of Pepper Valley's 486 roads brown. Roads marked `hiddenInNavi` are left out.

`bmap::navSegments(map, x, z, r, out, max)` returns the links within r of a point (x0, z0, x1, z1,
radius, drivability); `bmap::hasNav(map)` says whether the map has the section. Grid Map: 37 roads,
652 nodes (8 KB). Pepper Valley: 486 roads, 7,938 nodes (99 KB; 254.8 MB in all, 13.6 MB under the limit).

## Testing

```sh
make test SB_CAR=hatch.sbc BMAP_MOD=gridmap-mod   # adds the real level to the map checks
```

- `tools/test_bmap.cpp` (ASan/UBSan): the reader and queries on a synthetic map (terrain heights,
  holes, rays from every side, triangles in a box, road links near a point), every truncation and
  random damage; with `BMAP_MOD`, the real level's spawns standing on something and the queries' cost.
- `tools/test_beam_level.py`: the converter on a small synthetic BeamNG level (detail levels and a
  nulldetail, a collision mesh, a turned and scaled shape, a v8 terrain, a road, water, a spawn), the
  reader refusing damage, and its map mod validated (game 40) and refused when wrong; and a level with
  each kind of road map.lua meets, for NAV1.
- `tools/test_bmap_gl.cpp` (headless Mesa): detail levels by distance, the draw distance, mirrored
  instances, glass, the terrain's materials, GL state put back.
- `tools/test_softbody.cpp`: a car on a synthetic map and, with `BMAP_MOD`, at the real level's spawn.
- `tools/test_mods.cpp`: a game-40 map mod installed and read back; `tools/test_hud.lua`: Pause > Map.
- `make render-test SB_CAR=... BMAP_MOD=...` runs `tools/harness/rh_beammap.py` in the real x86_64
  engine: the mod's scene as the level, the map drawn (deferred and VeryLow), stood on (terrain and a
  structure), the draw distance and detail, the car settling, driving and braking on it, Pause > Map
  played with a finger, and the player's way in: the installed mod announced as the menu does
  (`FpModWeather`), its level loaded by the engine and the map with it, kept on a restart, gone when
  another map starts.
- `make bigmap-test SB_CAR=hatch.sbc BMAP_BIG_MOD=pv-mod` (also in `render-test`) runs
  `tools/harness/rh_beammap_big.py` on a large level from its default spawn: drawn at 250 m to 2 km
  (each farther distance drawing more), stood on, a forest rock found near the spawn solid to the
  engine's rays through its shape's collision mesh, the car settling, driving and braking, VeryLow.

## v91: the frame time on the phone

The user's v89 overlay at Render scale 75 % with Sharp upscaling (Adreno 740, Pepper Valley at night):
23 FPS in the forest (GPU 24.8 ms: shadow maps 2.5, world 12.7, rest 9.6; World draw 21.4 ms on the game
thread), 42 FPS with few trees in view (GPU 14.7 ms, Frame 24.3 ms). Against 100 % (GPU 42.5: world
17.8, rest 21.7) the "rest" fell with the pixels; the world less (the trees' geometry); the game thread
now holds the frame as much as the GPU.
- The instances' buffer (`bmap_gl.h`): v90 orphaned one for every instance of the map each frame (48
  bytes x 725,000 on Pepper Valley: 34.8 MB) to send the rows drawn (about 7,400 at the garage);
  now a buffer of the rows drawn, as the shadow pass already made its own.
- Shadow maps rest while the engine's light is too dim for its shadows to show (`shadowmap_gl.h`
  `kDimLight` 0.03, brightest channel; status 7, the overlay's "off (the light is too dim for shadows:
  night)"): the moonlight is 1/80 of the sun's since v91 (`docs/SKY.md`), and the four cascades cost the
  phone 2-2.5 ms of GPU and up to 10 ms of the game thread at night. `rh_shadowmaps.py` checks 23:00
  (resting) and 15:00 (back).
- Not changed yet: each frame culls every instance of every cell in view one by one, one draw per terrain
  chunk, and the forest's far trees draw their smallest mesh to the draw distance (BeamNG's billboards are
  not converted). Pause > Map 500 m and detail Low cut that work about 4 times.

## v95: rain and fog

Pause > Sky's Rain and Fog sliders (`assets/ui/sky.lua`, `FpSetWeather`; docs/SKY.md). The state is
`native/weather.h` (no GL; test_softbody includes it), the drawing `native/rain_gl.h`, the glue in
`fp_shim.cpp` and `daylight_glue.h`.
- **Wet ground and puddles** (the map's G-buffer pass, `WX_GLSL` `wxWet` after `surface()`): the ground wets
  in about 5 s of rain and dries in about 30 s; wet, its albedo is 45 % and its shininess 0.3 (the engine's
  reflection pass adds its own Fresnel: a sheen of the sky far off, hardly any at the player's feet; under
  the screen-space rays' 0.6, so no march). Puddles (value noise, about a quarter of the flat ground at
  full rain, the same noise the tyres read) are dark water at shininess 0.96 and reflectivity 0.08: faint
  looking down, mirrors at a glance, marched by the screen-space rays with Ray tracing on, rippled by the
  rain's rings within 30 m.
- **Dry under cover**: a 256 x 256 depth map from straight above, +-32 m round the eye (`rngl::cover`,
  the shadow maps' own casters: the map and the cars standing still), redrawn once the eye is 6 m off its
  centre or every second. The ground is dry where something 1.8-2.4 m or more is over it (a roof, a canopy,
  a bridge, a tree); a car's roof is lower, so a car leaves no dry patch (it drove there in the rain). The
  streaks stop on everything in it (a parked car's roof too) and splash there.
- **Grip**: wet ground 78 % of dry; in a puddle 70 % of wet at a crawl, 25 % from 90 km/h; dry under a roof
  (a ray up from each car four times a second). Covet braking from 60 km/h: 17.8 m dry, 22.9 m wet, 28.7 m
  through puddles (`test_softbody`).
- **Streaks**: one draw of up to 4,000 thin quads within 15 m (each drop's place from its number and the
  time in the vertex shader; nothing moves on the CPU), hidden by the frame's depth, splashing for 0.12 s
  where they land; none within 1.4 m of the eye in the inside view. v96: they only ever add light ("screen"
  blending), as much as the frame has round them and overall (read from the drops' picture and its mips):
  v95's grey by the hour came out darker than an overcast sky the camera's exposure had brightened (late in
  the day, a dim custom sky), black streaks most of all when driving. Lit rain shows, rain in the dark not.
- **Drops on the lens** (v96, `native/lensdrops.h`, after raindrop-fx, github.com/SardineFish/raindrop-fx,
  MIT, its idea and not its code): up to 400, a few hundred of them tiny droplets, simulated on the CPU
  (about 0.2 ms a step for 400 on the 2-vCPU sandbox under the sanitizers). They land spread out and draw
  together; still, a drop sticks and slides down in stick-slip jerks once heavy enough (its grip drawn
  afresh every 0.1-0.4 s, at least a tenth of its most: small drops never slide by themselves), leaving a
  trail of small drops; drops that touch merge; tiny droplets stay until a running drop sweeps them up.
  Driving, the air meets the lens head-on (the camera's velocity along where it looks) and flows out from
  its centre, faster further out: the drops hold and shake, then run outward off the screen, the big ones
  first; at 90 km/h the tiny ones go too; air across the lens pushes them sideways; stopping, gravity has
  them again (the world's down along the lens). Drawn as a map (half the picture's size from 720 lines up,
  RGBA16F, else RGBA8) of their bumps summed, with where in its drop each point is and its radius; where the
  sum passes a threshold a drop shows, crisp, the frame seen through it upside down and small (read at the
  mip its shrinking calls for), darker at its bottom rim, a glint at its top left. The rest of the picture is
  left as it is: no blurred background (the user's ask). The picture is a quarter-size copy of the frame
  with its mips: with Options > Barrel distortion on, made from the barrel pass's input just before it
  draws, the drop map drawn there too (no copy of the screen: on a tiled phone GPU a mid-frame copy is a
  flush); without it, a copy of the finished frame every other frame. None inside the car (the inside view
  clears them at once), no new ones under a roof (a ray up four times a second).
- **Sky and fog**: overcast (sqrt of the rain, 0.9 x the fog) dims the sun to 20 %, greys the sky light
  and fog, and lays a cloud deck with soft lumps (the same noise in the CPU model and the shader: the
  cubemap is redrawn only when the weather changes). With Custom sky off the level's own sun is used.
  Fog 100 % hides everything by about 143 m and the map draws nothing past it (`wx::g.drawCap`).
- **Teardown levels**: the engine's own wet voxels and puddles while it rains (64-bit builds); no cover map
  there (only the cars), so rain falls through their roofs.
- **Cost**: the FPS overlay's "GPU rest" line gains "rain" (the cover map, the streaks, the drops and
  their picture) while it rains. On the desktop's software GPU (`tools/harness/rh_rain.py`, Grid Map's
  chase view): the rain 3.2 ms of a 152 ms frame (2.1 %), the streaks alone 2.4 ms; Fog 100 % on Pepper
  Valley 98 ms against 113 ms clear (102,242 triangles against 147,088 to 1000 m). v96 (the picture made
  every frame it rains, the drop map, the drops drawn): the rain 3.3 ms of 143 ms. Not measured on a phone.

## Limits

Run only in the desktop harness so far, not on a phone: the GPU memory and frame time of a whole
BeamNG level on a phone are unmeasured (Pepper Valley's are the largest yet). The installer refuses a
map file over 256 MiB. Multiplayer does not send the map: every player needs the
same mod. BeamNG's decals other than roads, its lights, particles, ground cover and triggers are not
converted.
