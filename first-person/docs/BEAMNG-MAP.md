# BeamNG maps (v78)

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

`make apk-assets BUNDLED_MODS="russian-town-winter.tdmod beamng-gridmap.tdmod"` ships it in the APK;
the game installs bundled mods one after the other on first start (`kBundledMods`, `fp_shim.cpp`).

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

## Testing

```sh
make test SB_CAR=hatch.sbc BMAP_MOD=gridmap-mod   # adds the real level to the map checks
```

- `tools/test_bmap.cpp` (ASan/UBSan): the reader and queries on a synthetic map (terrain heights,
  holes, rays from every side, triangles in a box), every truncation and random damage; with
  `BMAP_MOD`, the real level's spawns standing on something and the queries' cost.
- `tools/test_beam_level.py`: the converter on a small synthetic BeamNG level (detail levels and a
  nulldetail, a collision mesh, a turned and scaled shape, a v8 terrain, a road, water, a spawn), the
  reader refusing damage, and its map mod validated (game 40) and refused when wrong.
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

## Limits

Run only in the desktop harness so far, not on a phone: the GPU memory and frame time of a whole
BeamNG level on a phone are unmeasured. Multiplayer does not send the map: every player needs the
same mod. BeamNG's decals other than roads, its lights, particles, ground cover and triggers are not
converted.
