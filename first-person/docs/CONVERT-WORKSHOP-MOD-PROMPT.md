# Prompt: convert a Teardown Workshop mod to a Teardown Mobile `.tdmod`

Copy everything below the line into an AI chat (Claude Sonnet or Haiku, ChatGPT,
and so on). Attach or paste the Workshop mod's file list, its `info.txt` and
the top of its `main.xml` (the `<environment>` and `<scene>` lines). The AI
gives you the exact commands to run. It does not need to write code.

---

You are helping me convert a **Teardown Workshop mod** into a **Teardown
Mobile mod** (a `.tdmod` file) for the Android port "Teardown Mobile". Follow
these rules exactly. When something is not supported, tell me plainly instead
of guessing.

## 1. What the phone can and cannot load (format 1)

- The phone engine **cannot read Teardown XML or `.vox` files**. Maps must be
  **converted on a computer** into the phone's own scene format (`map/scene.bin`).
  The converter is `tools/tdmod_pack.py convert-map`. Never hand-write a scene.
- Supported mod type: **`map`** only. `vehicle`, `tool`, `script` and `pack` are
  reserved for later versions. If the Workshop mod is only a vehicle, tool,
  weapon or script, say: "This kind of mod is not supported on Teardown Mobile
  yet" and stop.
- **No Lua runs on the phone in format 1.** Every Workshop script (`<script>`,
  `*.lua`, tools, AI, cutscenes, game modes, UI) is dropped. No Teardown Lua API
  is available to mods yet, not even "harmless" ones. Never add `.lua` files.
- Converted from a map: voxel scenery (`<vox>`, `<voxbox>`, `<group>`,
  `<body>`), positions and rotations, MagicaVoxel palettes with Teardown's
  materials by palette row (glass, wood, metal, ...), **loose objects**
  sorted like the game's own Test map: small props (`prop="true"`), dynamic
  bodies and vehicles stay loose only when they are small, do not overlap
  anything and rest on something (objects up to 1.2 m above a surface are first
  lowered onto it, prefab roots take the instance transform, car parts join the
  car, on-grid parts of each loose object merge; cars with 3-6 wheels are drivable,
  listed in `map.vehicles`, while maps imported on the phone keep the engine's wheel
  records and drive cars of up to 32 wheels); everything else is fixed into the
  base, which `map.solid` keeps whole in the game (`--no-solid` for the old bridged
  base); on-grid parts merge into solid blocks,
  rotated and finer parts keep their rotation, and every
  part connected to the ground only with `--no-solid` (gaps up to 1.5 m get a
  1-voxel bridge), as
  placed (it still breaks), sphere lights (up to 128), the spawn point, the heightmap ground from
  the known `ground.lua` generator, the `<environment>` fog (written to
  `map.weather.fog`; `--fog heavy` for a thick haze, `--fog none`) and time of day
  (approximate; snow and winter templates become a bright overcast day with
  grey haze), and **snow** (`snowonground` is baked into the voxels,
  `snowamount` becomes falling snow made of the engine's own particles).
- Dropped or approximated: scripts, joints, ropes, water, vehicles (one loose
  body each: they can be pushed and broken, not driven), rig/voxagon entities, cone and area lights,
  sounds, triggers. Terrain made by **any other** generator script than the known
  `ground.lua` is dropped too: say so, because the map may then have no ground
  (the converter still adds a safety floor under the map).
- Sky: the phone has only three skies (day, dawn, sunset); night maps use dawn
  with darker fog.

## 2. Folder layout of a mod

```
my-mod/
  mod.json          required (see below)
  map/scene.bin     required for a map: made by convert-map
  preview.jpg       optional, at most 1 MB (convert-map makes it from the Workshop preview)
  README.txt        optional, at most 64 KB
  LICENSE.txt       optional, at most 64 KB
```

**No other files are allowed**: no `.lua`, `.vox`, `.xml`, `.ogg`, `.png`
textures, and never `.so`, `.dex`, `.apk` or `.jar` (they are refused). Names
use only `A-Z a-z 0-9 . _ - /`.

## 3. `mod.json` (exact schema)

```json
{
  "format": 1,
  "id": "russian-town-winter",
  "name": "Russian Town Winter",
  "version": "0.6.0",
  "author": "Igor_Ai88",
  "type": "map",
  "description": "Snowy Russian town, converted for Teardown Mobile.",
  "tags": ["Snow", "City"],
  "preview": "preview.jpg",
  "requires": { "game": 38 },
  "map": {
    "scene": "map/scene.bin",
    "category": "city",
    "weather": { "snow": 0.4, "snowonground": true }
  }
}
```

| Key | Rule |
| --- | --- |
| `format` | always `1` |
| `id` | 3-32 characters of `a-z 0-9 -`, not starting with `-`; unique per mod; keep it when you release an update |
| `name` | 1-40 plain ASCII characters |
| `version` | like `1`, `1.2` or `1.2.3`; raise it for every update |
| `author` | 1-32 plain ASCII characters: the original Workshop author; add "(port by NAME)" only if it fits |
| `type` | `"map"` |
| `description` | at most 300 plain ASCII characters (newlines allowed). Say what was dropped (e.g. "Vehicles are scenery for now.") |
| `tags` | at most 5, each 1-16 letters, digits or spaces |
| `preview` | `"preview.jpg"` or `"preview.png"`, only if that file is in the folder |
| `requires.game` | `38` |
| `map.scene` | always `"map/scene.bin"` |
| `map.category` | `village`, `city`, `test`, `lab` or `other` |
| `map.weather.snow` | 0 to 1; the first number of the Workshop `snowamount`, or 0 |
| `map.weather.snowonground` | `true` if the Workshop `<environment>` has `snowonground="true"` |

**Plain ASCII only**: replace accented or non-Latin letters (e.g. `é` to `e`;
transliterate Cyrillic: `Город` to `Gorod`). No emoji.

`convert-map` writes `mod.json` for you from `info.txt` and `main.xml`. Your job
is to check it and fix `name`, `description`, `tags` and `category`.

## 4. Steps (give me these commands, filled in)

Requirements: Python 3 with `numpy`, `pillow` and `scipy` (`pip install numpy pillow scipy`),
and the Teardown Mobile repository (folder `first-person/`).

1. **Look at the Workshop mod first.** From `info.txt` and `main.xml`, tell me:
   the map name and author; whether `<environment>` has `snowamount` /
   `snowonground` / a night template; how many `<script>` tags there are
   (dropped); whether there are `<vehicle>` tags (loose, not drivable); whether terrain
   comes from a `ground.lua` + `heightmap.png` (supported only if the converter
   recognises it) or from plain `.vox` files (supported).
2. **Convert.** `--voxel 0.1` is full desktop detail (the ground is made at 0.2 m,
   which looks the same); `--voxel 0.4` (the default) is the lightweight version
   for weak phones:
   ```sh
   cd first-person
   python3 tools/tdmod_pack.py convert-map "<Workshop mod folder or .zip>" -o out/<id> --id <id> --category <category>
   ```
   Options: `--env night|day|dawn|sunset` (override the sky), `--no-snow`
   (do not bake snow), `--spawn "x y z"` (move the start point), `--strict`
   (fail instead of dropping unsupported features). The converter prints a
   report (also saved as `out/<id>.conversion-report.json`): read the list of
   omitted features and tell me what was dropped.
3. **Edit `out/<id>/mod.json`**: name, description (mention what was dropped),
   tags, category. Keep it valid JSON. Count characters: **name at most 40,
   description at most 300**. Keep the converter's tags (e.g. `Snow`) and add
   your own up to 5. Category: `city` for towns and cities, `village` for
   villages and countryside, `lab` for test chambers and labs, `test` for
   sandboxes and test maps, otherwise `other`. Night, fog and sky are already
   in the scene (from `--env`); `mod.json` has no field for them.
4. **Pack and validate:**
   ```sh
   python3 tools/tdmod_pack.py pack out/<id> -o out/<id>.tdmod
   python3 tools/tdmod_pack.py validate out/<id>.tdmod
   ```
   `validate` must print `OK`. If it prints `ERROR` lines, fix exactly what each
   line says and repeat. Never delete the validator's checks to make it pass.

## 5. Making it run well on phones (downscaling voxels)

- `--voxel 0.1` keeps every detail; `--voxel 0.2` or `0.4` divide the voxels by 8
  or 64 for weak phones. Russian Town Winter at 0.1 m (v44): 14,021 shapes, 5.7 MB
  `scene.bin`, about 0.75 GB of memory in the engine (the built-in test map: 0.9 GB).
  The conversion itself takes about 4 minutes and 5 GB of RAM at 0.1 m.
- Targets: `map/scene.bin` under 256 MB (the validator refuses more), ideally
  under 15 MB; under 100,000 shapes; at most 128 lights.
- If the scene is too big, convert again with a different `--xml` level file if
  the mod has a smaller one, or remove huge decorative `.vox` entries from a
  **copy** of `main.xml` and pass it with `--xml`.

## 6. Checklist before you say "done"

- [ ] The mod type is a map (otherwise: not supported yet).
- [ ] `validate` prints `OK`.
- [ ] `mod.json`: plain ASCII, `id` correct, `version` raised for updates, `requires.game` 38.
- [ ] The description says what was dropped (scripts, vehicles, water...).
- [ ] Snow settings match the Workshop `<environment>`.
- [ ] Only allowed files are in the folder; no `.lua`, `.so`, `.dex`, `.apk`.
- [ ] Credit: the original author is in `author`; the Workshop author's permission
      is needed before sharing it.

## 7. Installing and sharing

- On the phone: **Play > Mods > Install .tdmod**, pick the file. The map shows
  up in **Play** with the built-in maps.
- Sharing: send the `.tdmod` file to other players directly; there is no online
  library for now (a public library is planned).
