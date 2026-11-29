# `.tdmod` format, version 1

A `.tdmod` file is a ZIP archive with a `mod.json` manifest at its root. The
game (v38 and later) installs it from the Android file picker (or from the
APK for bundled mods), keeps it under the app's private `files/mods/<id>/`
folder, and lists it in **Play > Mods**. Map mods also appear as cards in the
Play tab next to the built-in maps.

Check and build archives with `tools/tdmod_pack.py` (see the end of this
file). Convert Teardown Workshop mods with the prompt in
`docs/CONVERT-WORKSHOP-MOD-PROMPT.md`.

## Why maps are converted before packing

The phone engine (ReTeardown v4.2, `libTeardownCore.so`) has no XML parser and
no `.vox` loader: it only reads its own compressed binary scene (`readSceneHeader`
/ `readEntity`, the format of the built-in `assets/bin/*.bin`). So a map mod
ships a ready scene (`map/scene.bin`); `tdmod_pack.py convert-map` builds it on a
computer from a Workshop `main.xml` and its `.vox` files. The phone never runs
a converter.

A `.tdmod` scene may hold bodies, shapes and lights. The engine also reads
locations, water, joints, ropes, vehicles and wheels (`docs/SCENE-ENTITIES.md`);
`tdmod_pack.py validate` still refuses them until they have been tested in the
engine (`tdmod_scene.MOD_TYPES`).

## Archive rules

| Rule | Limit |
| --- | --- |
| Archive size | 300 MiB to install from a file (maps at the mod's own 0.1 m voxels; the Android picker copies up to 512 MiB); 20 MiB for the public library (Telegram's download limit) |
| Entries | at most 32, files only (directory entries are ignored) |
| Compression | stored or deflate; no encryption, no ZIP64, no multi-disk |
| Expanded size | per file at most 256 MiB, all files together at most 300 MiB; `tdmod_pack.py` also refuses entries of 64 KiB or more that expand over 100 times |
| Names | ASCII `A-Z a-z 0-9 . _ -` and `/`; at most 96 characters and 3 folders deep; no leading `/`, no `..` or `.` parts, no `\`, no `:`; unique ignoring case; no symlinks |
| Allowed files | `mod.json` (required, at most 16 KiB), `preview.png` or `preview.jpg` (at most 1 MiB), `README.txt`, `LICENSE.txt` (at most 64 KiB each), and the files named by the type section below |

Anything else is refused, which includes every native or executable file
(`.so`, `.dex`, `.apk`, `.jar`, `.elf`, scripts). Format 1 does not run mod
Lua at all, so `.lua` files are refused too; a sandboxed script type will come
with a later format version.

## `mod.json`

```json
{
  "format": 1,
  "id": "russian-town-winter",
  "name": "Russian Town Winter",
  "version": "0.6.0",
  "author": "Igor_Ai88",
  "type": "map",
  "description": "Snowy Russian town at night. Converted for Teardown Mobile.",
  "tags": ["Snow", "City"],
  "preview": "preview.jpg",
  "requires": { "game": 39 },
  "map": {
    "scene": "map/scene.bin",
    "category": "city",
    "solid": true,
    "vehicles": [[2, 3, 4, 5, 6]],
    "weather": { "snow": 0.4, "snowonground": true,
                 "fog": { "color": [0.76, 0.79, 0.83], "start": 4, "end": 130, "density": 1, "exponent": 1.4 } }
  }
}
```

| Key | Rule |
| --- | --- |
| `format` | `1`. A game that does not know the number refuses the mod with "needs a newer game". |
| `id` | `^[a-z0-9][a-z0-9-]{2,31}$`; the install folder. Installing the same id again replaces it (an update). |
| `name` | 1-40 printable ASCII characters |
| `version` | `^[0-9]{1,4}(\.[0-9]{1,4}){0,2}$` |
| `author` | 1-32 printable ASCII characters |
| `type` | `map`. Reserved for later formats: `vehicle`, `tool`, `script`, `pack`. |
| `description` | 0-300 printable ASCII characters (newlines allowed) |
| `tags` | 0-5 strings of 1-16 characters `A-Z a-z 0-9` and space |
| `preview` | optional: `preview.png` or `preview.jpg`, which must exist in the archive |
| `requires.game` | lowest game version (build number, e.g. `38`) the mod needs |
| `map.scene` | `map/scene.bin`: a compressed engine scene, at most 256 MiB, at most 512 MiB expanded |
| `map.category` | Play tab filter: `village`, `city`, `test`, `lab` or `other` (default `other`) |
| `map.weather.snow` | 0-1: falling snow while the map is played (0 or absent: none). The flakes are the engine's own particles, so walls hide them; none fall under roofs |
| `map.weather.snowonground` | informational: the packer baked snow onto exposed top surfaces |
| `map.weather.fog` | game 39: `{"color": [r, g, b], "start": m, "end": m, "density": 0-1, "exponent": 0.1-16}` (each optional; defaults 0.70/0.74/0.80, 15, 220, 0.9, 2). Written into the scene's own fog when the mod is installed, so the engine draws it exactly like a built-in map's fog |
| `map.solid` | game 39: `true` keeps the map's fixed world (scene body 0) whole: hits carve holes but no part of it breaks off and falls. Loose objects and cars are not affected |
| `map.vehicles` | game 39: drivable cars, at most 255: `[[chassis, wheel, wheel, wheel, ...], ...]` with 3 to 6 wheels (format 1; obey-built maps list no cars, the engine's wheel records drive cars of up to 32 wheels), as the engine's body numbers (bodies in file order, the base is 0). The chassis must be a loose (dynamic) body, each wheel a static body with its shapes; the game drives them with its own car code (ray-cast suspension, steering by the front wheels, forward is the chassis's -Z) |
| `map.mesh` | game 40: `"map/level.bmap"` (at most 256 MiB): a BeamNG level converted by `tools/beam_level.py --mod` from the player's own BeamNG data: BeamNG's models, terrain, roads and water, drawn by the game as meshes with BeamNG's detail levels and a draw distance (Pause > Map), solid for the player and the soft-body cars, and indestructible. The scene then holds only the spawn, the sky and the fog (`docs/BEAMNG-MAP.md`) |

A mod that uses the game 39 keys must say `"requires": {"game": 39}`, and one with
`map.mesh` `"requires": {"game": 40}`; an older game refuses it with "needs a newer
game" rather than showing it without them.

Text is ASCII because the game's font and network messages are ASCII. Keys the
game does not know are ignored, so later versions can add keys without breaking
older games; anything that changes how a mod must be read raises `format`.

## What the game does with it

1. Reads the central directory, checks every rule above before writing a byte.
2. Unpacks `mod.json`, the preview, text files and a `map/level.bmap` (read back
   whole and checked as the game will read it) into `files/mods/.tmp-<id>/`,
   checking sizes and CRCs, then renames it to `files/mods/<id>/` (an old version
   is removed only after this succeeds). `state.txt` there holds the slot and the
   on/off switch.
3. Writes the map's scene to its slot, `files/user_maps/map_1NNN.bin` (the only
   private path the engine's patched asset reader opens; an update keeps its
   slot), and starts it with `game.startmission user_maps/map_1NNN`.
4. Mods can be switched off (they stay installed but leave the Play list) or deleted.
5. Map mods in `assets/mods/<id>.tdmod` inside the APK (game 39: Russian Town
   Winter; game 40: a BeamNG Grid Map when the APK is built with one) are installed
   the same way, one after the other, the first time the game sees each build of
   them; a marker `files/mods/.bundled-<id>-<size>` keeps a deleted one deleted.
6. Starting a map mod (`FpModWeather(snow, id)`) reads its `map.vehicles`,
   `map.solid` and `map.mesh`; they apply to the level that loads next (and to
   restarts of it). A `map.mesh` stays in `files/mods/<id>/map/level.bmap`, read
   in place when its level loads.

No mod content is ever executed: scenes are data for the engine's own reader,
and format 1 has no scripts. Mods get no access to the account, friends,
messages, clipboard, links, the network or files outside their folder.

## Public library

There is no online mod library at the moment: the Cloudflare/Telegram one was removed
in v66. A public library on another service is planned for later. Share `.tdmod` files directly for now.

## Tools

```sh
python3 tools/tdmod_pack.py validate my-mod.tdmod          # check an archive
python3 tools/tdmod_pack.py pack <folder> -o my-mod.tdmod   # folder with mod.json -> archive
python3 tools/tdmod_pack.py convert-map <workshop folder> -o <folder>  # main.xml + .vox -> map/scene.bin + mod.json
python3 tools/beam_level.py --root <unzipped BeamNG level> --level GridMap -o level.bmap --mod <folder>  # BeamNG level -> map mod folder (game 40)
```
