# Map test set

Map work must hold for any Workshop map, not one. Every change to the converter or the
coming on-phone map builder runs on all of these with `make maps-test MAPS_DIR=<folder of
ZIPs>`: each ZIP, exactly as downloaded, goes through `convert-map`, the `.tdmod` validator
and the real x86_64 engine (`tools/harness/scene_check.cpp`: parse, build physics, step 2 s,
probe the ground). The ZIPs are not kept in git.

| ZIP (save as) | Source | Licence | What it exercises |
| --- | --- | --- | --- |
| `russian-town-5-winter.zip` | release `TEARDOWN_BETA` (`Russian.Town.5.Winter...zip`, 215 MB) | the author's Workshop mod | 1,505 joints, 36 ropes, 14 vehicles, heightmap ground script, 63 references to files not in the ZIP (mostly base-game vehicles and boats), snow environment |
| `titanic.zip` | https://github.com/AgeOfAlgorithms/teardown-titanic-map (58 MB) | MIT | 1,188 .vox with shared palettes, 1,709 loose bodies, 2 water polygons (135 points each, colour, visibility), 881 base-game prefabs (`BUILT-IN/prefab/door/...`, boats), 521 lights |
| `titanic-wreck.zip` | https://github.com/AgeOfAlgorithms/teardown-titanic-wreck-map (52 MB) | MIT | underwater: deep water polygon, a base-game boat prefab, scripts |
| `warehouse-ring.zip` | https://github.com/AgeOfAlgorithms/teardown-warehouse-ring-map (2 MB) | MIT | indoor night map: floor and roof voxboxes, 4 spawn points, cone lights, fog settings, script-driven crowd |

Download the GitHub maps as ZIPs from `https://codeload.github.com/<owner>/<repo>/zip/refs/heads/main`.

The user's own maps on the release `Maps` ("MAPS FOR RESEARCHING (DO NOT BAKE THESE MAPS
INTO THE GAME)") are research input only: run them locally, never bundle, upload or modify
them. Off The Grid Cabin (`2481708623_Off_The_Grid_Cabin.1.zip`, SHA-256
`be0023fa…a5ddb9`, `main.xml`) and Boeing 737 (`Boeing.737.Full.Version.MP.zip`, SHA-256
`a577ae9f…18efae`, three scenes: `main.xml`, `map.xml`, `map land.xml`). With the four
maps above that makes eight scenes. [TDWF] Widestreet
(`3601800503__TDWF__Widestreet_____Warface_Voxel.zip`, SHA-256 `4847fd5a…a996ad`): its main.xml
is a menu and the level is `ffa_widestreet.xml` (layers day / sunset / night; see KNOWN-ISSUES
"Widestreet"). Since v52 it builds and `make obey-test` runs it with layers day and night
(`widestreet.zip:ffa_widestreet.xml+day`), which makes ten scenes.

### Big maps (v53, `$(MAPS_DIR)/big/`, `make obey-test` OBEY_BIG)

Public GitHub repositories with voxboxes over 24 Mi cells (v52: "voxbox is too large") or more
than the old caps, found with `scripts/research/scan_bigboxes.py`. Local test input only, like
the research maps: never bundled, uploaded or modified. Download each from
`https://codeload.github.com/<owner>/<repo>/zip/refs/heads/<branch>`.

| ZIP (save as) | Source | Licence | What it exercises |
| --- | --- | --- | --- |
| `777td.zip` | hltdev8642/777td (main) | none stated | Boeing 777 on a 4000 x 1 x 10000 voxbox runway (38 Mi cells: 640 pieces) |
| `vida-hospital-mod.zip` | foxyplayzYT/hospitaly (main), then `repack_subdir.py vida-hospital.zip "hospitaly-main/Vida Hospital [BETA]/" vida-hospital-mod.zip` (the mod sits two folders deep) | none stated | `map.xml` with every floor on (`+byounds,1st,...,8th,trees,lift,lights,vehicles,gates,elec`, what its menu starts): 11 solid background buildings up to 439 x 608 x 500 voxels (127 Mi cells each, 1.28 billion in all), 14,365 shapes, 128-light cap, 27 vehicles |
| `hp-witchcraft.zip` | deffcolony/HP-Witchcraft-and-Wizardry (main, 482 MiB) | GPL-3.0 | `entrance.xml`: a 2000 x 10 x 2000 voxbox; five more levels |
| `avf-vehicles-mp.zip` | anmaes55/AVF-Vehicles-MP (main) | none stated | the next limits: 19,035 shapes and 55 vehicles (246 wheels) |

## v57 (2026-11-21): the level's shadow volume

`make maps-test` now also loads the shipped x86_64 shim on the engine (`scene_check` with SHIM)
and checks the level's shadow volume (`native/shadow_budget.h`): Russian Town 139 MB, Titanic
42 MB, Titanic wreck 33 MB, Warehouse ring 0 MB, all at the engine's own 0.5 m. New York is
the only test map the budget changes (802 MB at 0.5 m -> 101 MB at 1 m). `make obey-test`: 38 of
38 byte-identical, 2 of 2 with the synthetic data, 4 of 4 with the user's data.

## v56 (2026-11-21): memory, stacked terrain copies

The game closed loading New York mini MODERN (v55). The engine keeps every voxel cell of every
shape, so memory follows the scene's `voxel_cells`. Peak memory of the x86_64 engine
(`scene_check` under `/usr/bin/time -f %M`; the phone adds the GPU's copy):

| Scene (phone import unless noted) | Voxel cells | Engine | On the phone |
| --- | --- | --- | --- |
| New York v54 (no ground) | 187 M | 0.40 GB | loaded |
| Russian Town Winter 0.7.4 (bundled, classic) | 355 M | 0.75 GB | loads |
| Lockelle | 384 M | 0.83 GB | loaded (v54) |
| New York v56 | 465 M | 0.95 GB | not tested yet |
| Russian Town | 805 M | 1.65 GB | not tested |
| New York v55 | 948 M | 1.90 GB | closed the game |

New York stacks three copies of one terrain 0.1 m apart; v56 builds them as one shape per tile
(1,215 tiles -> 405, the same surface: `scene_check`'s ground probe is unchanged). `make
obey-test`: 38 of 38 scenes byte-identical (adds the test map's terrain-stack.xml at 0.1 and
0.2 m), 2 of 2 with the synthetic data, 4 of 4 with the user's data; `make maps-test` 4 of 4.
Other imports' cells: AVF Vehicles MP 606 M, Widestreet day 564 M, Vida Hospital 1.28 G.

## v55 (2026-11-21): palette order, heightmap variants, water boxes, many-wheel and tracked cars

The user's two new research maps (`Maps` release, local only, never bundled or uploaded):
Hub Lockelle Teardown Building Sandbox (`/tmp/maps/user/lockelle.zip`, SHA-256 `c35f3c89…9ace74`)
and New York mini MODERN (`newyork.zip`, `4d37a821…34ea53`), both in OBEY_SCENES.

`make obey-test`: 36 of 36 scenes byte-identical (adds the test map's order.xml and
terrain-mp.xml at 0.1 and 0.2 m and the rule maps water-default, water-box, palette-order), 2 of
2 with the synthetic data, 4 of 4 with the user's data. AVF Vehicles MP now builds its
300 x 400 m terrain (the multiplayer form of the heightmap script): 19,807 shapes, Python 10.4 s,
C++ 3.8 s, 106 MB peak. `make maps-test` 4 of 4.

Cars (`tools/harness/mod_cars.cpp` on obey builds at 0.1 m; it drives each car 3 s forward, then
back, and counts more than 5 m as driving):

| Map | Stand | Drive | Notes |
| --- | --- | --- | --- |
| Widestreet `ffa_widestreet.xml` + day (user's data) | 1 / 1 | 1 / 1 | its 16-wheel vehicles are in XML files the level does not place |
| Lockelle (user's data) | 3 / 3 | 2 / 3 | the 10-wheel crane drives; the `nodrive` train does not |
| Russian Town (phone import) | 36 / 36 | 28 / 36 | 27 before tracked vehicles were lifted onto their wheels (the Tank now drives 15 m); the rest are parked against something |
| Russian Town Winter 0.7.4 (bundled, classic) | 22 / 22 | 16 / 22 | 0.7.3 with the same car code: 17 (one car stops at an obstacle after 4.8 m instead of 5.2 m) |
| AVF Vehicles MP | 37 / 37 | 30 / 37 | 37 cars of 55 vehicles (17 have no wheels, one 2); the 650 t 10-wheeler and 1,169 t 12-wheeler drive; the 410 t T-72s move 0.4-1.1 m (two of the six, one model, measured) and take about 0.5 s per physics step while driven (cars 16-36 were driven one at a time) |

## v54 (2026-11-21): the player's Teardown data, rule maps

Desktop only. `BUILT-IN/...` paths read the player's own data ZIP (Mods tab on the phone,
`--data` in both builders). The user's PC `data/vox` + `data/brush` (local
`$(MAPS_DIR)/user/teardown-data.zip`, 44 MB: never committed or uploaded) is `make obey-test`'s
OBEY_DATA; the synthetic `obey-testdata.zip` from `tools/make_obey_testmap.py` always runs.

| Scene (0.1 m) | without data | with the user's data | Python / C++ |
| --- | --- | --- | --- |
| Widestreet `ffa_widestreet.xml` + day | 6,558 shapes, 3 BUILT-IN files left out | 6,581 shapes, none left out | 7.6 / 3.6 s, 124 MB peak |
| Vida Hospital `map.xml` (every floor) | 27 BUILT-IN models left out | +506 shapes | 9.8 / 4.1 s, 92 MB peak |
| rule-builtin-paths | 17 shapes, 5 left out | 21 shapes, only the missing model left out | |

`make obey-test`: 27 of 27 scenes byte-identical (v53's 19, test map `builtin.xml`, the seven
rule maps of `tools/make_rule_maps.py`), 2 of 2 with the synthetic data, 4 of 4 with the user's
data (also warehouse-ring). The rule maps (holes, wallscripts, bigvoxbox, brushes,
named-objects, voxagon, builtin-paths) are generated, so they can be shared: each has numbered
red studs and WHAT-TO-LOOK-FOR.txt for PC-vs-phone screenshots.

## v53 (2026-11-21): built-in voxscripts, big volumes in pieces, higher caps

Desktop only. Teardown's built-in walls/floor/roof/foundation voxscripts are drawn natively;
voxboxes, voxagons and voxscript shapes over 24 Mi cells are built in pieces of up to 256 cells
a side; caps raised to what the real x86_64 engine loads (100,000 shapes: it reads at most
100,000 children per entity; 8,192 palettes; 255 vehicles); work budget 2,047 Mi cells, past it a
model or volume is left out with an issue instead of failing the build. Phone builder version 7.

`make obey-test`: 19 of 19 scenes byte-identical (the 12 of v52, the synthetic test map
`tools/make_obey_testmap.py`: main.xml at 0.1 and 0.2 m, caps.xml, and the four big maps).

| Scene (0.1 m) | v52 phone builder | v53 | Python / C++ | C++ peak |
| --- | --- | --- | --- | --- |
| 777td `main.xml` | voxbox is too large | 1,027 shapes | 0.7 / 0.45 s | 48 MB |
| Vida Hospital `map.xml` (every floor) | voxbox is too large | 14,365 shapes | 8.1 / 2.9 s | 78 MB |
| HP `entrance.xml` | voxbox is too large | 158 shapes | 1.2 / 0.9 s | 212 MB |
| AVF Vehicles MP `main.xml` | shape limit of 18000 exceeded (then 55 vehicles, limit 48) | 19,035 shapes, 55 vehicles | 6.1 / 1.4 s | 49 MB |
| test map `main.xml` / `caps.xml` | (voxscripts left out, voxbox too large / shape limit) | 476 / 20,905 shapes | 0.6 / 0.7 s, 3.1 / 0.4 s | 65 / 35 MB |
| Widestreet +day (user) | walls left out | 148 walls built | 6.9 / 3.7 s | 123 MB |

Real engine (`build/harness/scene_check`, x86_64): all four big maps and both test-map scenes
parse, step and keep their ground. Vida Hospital needs 2.5 GB and 19.6 s to load on the desktop
(about 2 bytes per cell). Stress scenes (`scripts/research/make_stress.py`): 99,010 shapes load;
100,010 children in one body load nothing (no error), hence the 100,000 cap; 8,194 palettes and
300 vehicles load. `make maps-test`: the four public maps as in v52 (Russian Town 22 of 1,299
joints > 10 cm). Bundled Russian Town Winter rebuilt with v53: scene.bin identical to 0.7.3.

## v52 (2026-11-21): holes, start layers, Widestreet

Desktop only (x86_64 engine, 2-vCPU / 8 GiB sandbox). Teardown's hole material (palette index
255, `brush="hole"`) cuts the shapes of its body made before it; scenes take start layers;
attribute names may start with a digit; 1,020-byte palettes; heightmap colour parameters.
Hole volumes and the voxels they opened (phone build, 0.1 m): Russian Town 102 / 147,350 (no
shape emptied; 12,963 shapes, v51 12,987: index-255-only objects build nothing), Widestreet
270 / 24,252; Titanic, Titanic wreck, Warehouse ring, Cabin and Boeing have none.
[TDWF] Widestreet (user's, research only) builds `ffa_widestreet.xml` with layers day and night
(the import screen also offers sunset), without Teardown's built-in walls/floor/roof/foundation
voxscripts.

`make obey-test`: 12 of 12 scenes byte-identical, phone builder version 6.

| Scene | Python | C++ | C++ peak |
| --- | --- | --- | --- |
| Russian Town 0.1 m | 21.4 s | 8.0 s | 309 MB |
| Titanic wreck / Titanic 0.1 m | 4.1 / 4.6 s | 2.6 / 1.9 s | 129 / 154 MB |
| Warehouse ring 0.1 m | 0.1 s | 0.02 s | 2 MB |
| Off The Grid Cabin (user) | 18.9 s | 10.8 s | 201 MB |
| Boeing `main.xml` / `map.xml` / `map land.xml` (user) | 0.6 / 0.8 / 2.3 s | 0.22 / 0.23 / 0.61 s | 19 / 20 / 39 MB |
| Widestreet `ffa_widestreet.xml` +day / +night (user) | 7.8 / 7.6 s | 3.6 / 3.7 s | 117 / 117 MB |
| Russian Town 0.2 m, Titanic 0.4 m | 9.7 / 3.8 s | 2.7 / 1.1 s | 132 / 136 MB |

`make maps-test` (0.1 m, obey): all four public maps convert, validate, load, step and hold
their ground. Russian Town: 2,554 bodies / 12,963 shapes, 1,600 / 1,600 ground rays, all awake
5 s: 22 of 1,299 joints > 10 cm apart, median 2.1 cm, 2 of 601 hinges past limits (v51: 10),
36 ropes. Titanic, Titanic wreck and Warehouse ring as in v51.

Bundled Russian Town Winter 0.7.3 (classic converter, 0.1 m, 79 s, 4.7 GB peak): 102 hole
volumes, 147,344 voxels opened, no red hole voxels left (v51's 0.7.2: 1,826,447 in 78 shapes),
13,776 shapes, 22 cars; `mod_cars` 22 of 22 standing, 17 drive. 5,863,908 bytes.

## v51 (2026-11-20): named VOX objects centred on their filled voxels

Desktop only (x86_64 engine, 2-vCPU / 8 GiB sandbox). A `<vox object="...">` now stands on the
box its voxels fill, not the model's declared size. Named-object elements that move, of all
named-object elements in the scene: Boeing `main.xml` 7 of 620 (cockpit shell 1.55 m, tail fin
1.35 m), Russian Town 178 of 8,487 (median 5 cm, at most 0.4 m), Cabin 0 of 2,654, Warehouse
ring 0 of 19, both Titanics have none.

`make obey-test`: 10 of 10 scenes byte-identical, phone builder version 5. Python reference /
C++ phone builder and its peak (this run was slower than v50's on the same sandbox):

| Scene | Python | C++ | C++ peak |
| --- | --- | --- | --- |
| Russian Town 0.1 m | 20.2 s | 7.5 s | 309 MB |
| Titanic wreck 0.1 m | 4.1 s | 2.4 s | 129 MB |
| Titanic 0.1 m | 4.5 s | 1.7 s | 154 MB |
| Warehouse ring 0.1 m | 0.1 s | 0.02 s | 2 MB |
| Off The Grid Cabin (user) | 17.8 s | 10.2 s | 200 MB |
| Boeing `main.xml` / `map.xml` / `map land.xml` (user) | 0.5 / 0.7 / 2.2 s | 0.20 / 0.21 / 0.56 s | 19 / 20 / 39 MB |
| Russian Town 0.2 m, Titanic 0.4 m | 9.1 / 3.5 s | 2.6 / 1.1 s | 132 / 136 MB |

`make maps-test` (0.1 m, obey): all four public maps convert, validate, load, step and hold
their ground; as placed nothing moves in any of them.

| Map | Bodies / shapes | Ground rays | All awake 5 s |
| --- | --- | --- | --- |
| Russian Town | 2,554 / 12,987 | 1,600 / 1,600 | 22 of 1,299 joints > 10 cm apart (v50: 53), median 2.2 cm (2.5); 10 of 601 hinges past limits (v50: 20); 36 ropes |
| Titanic | 1,710 / 2,790 | 800 / 1,600 | nothing moves |
| Titanic wreck | 1 / 573 | 880 / 1,600 | – |
| Warehouse ring | 1 / 92 | 24 / 1,600 (rays stop on the roof) | – |

Bundled Russian Town Winter 0.7.2 (classic converter, 0.1 m, 62 s, 4.9 GB peak): 13,778 shapes
(v50: 13,764), the same 22 cars (entity ids +4); `mod_cars` 22 of 22 standing, 17 drive.
5,866,947 bytes (v50: 5,867,091), so phones that installed v50's copy install this one.

## v50 (2026-11-20): v49's loader rules (layers, voxagons, voxbox colour and material, density)

Desktop only (x86_64 engine, 2-vCPU / 8 GiB sandbox). `make obey-test`: 10 of 10 scenes
byte-identical (mod.json, scene.bin, preview, report), phone builder version 4. Times,
Python reference / C++ phone builder and its peak:

| Scene | Python | C++ | C++ peak |
| --- | --- | --- | --- |
| Russian Town 0.1 m | 12.6 s | 5.4 s | 309 MB |
| Titanic wreck 0.1 m | 2.6 s | 1.8 s | 129 MB |
| Titanic 0.1 m | 2.5 s | 1.2 s | 154 MB |
| Warehouse ring 0.1 m | 0.0 s | 0.01 s | 2 MB |
| Off The Grid Cabin (user) | 11.7 s | 7.7 s | 200 MB |
| Boeing `main.xml` / `map.xml` / `map land.xml` (user) | 0.4 / 0.4 / 1.3 s | 0.13 / 0.13 / 0.35 s | 19 / 20 / 39 MB |
| Russian Town 0.2 m, Titanic 0.4 m | 5.6 / 2.0 s | 1.8 / 0.7 s | 132 / 136 MB |

`make maps-test` (0.1 m, obey): all four public maps convert, validate, load, step and hold
their ground; as placed nothing moves in any of them.

| Map | Bodies / shapes | Ground rays | All awake 5 s |
| --- | --- | --- | --- |
| Russian Town | 2,554 / 12,987 | 1,600 / 1,600 | 53 of 1,299 joints > 10 cm apart (v48: 70), median 2.5 cm; 20 of 601 hinges past limits (v48: 17); 36 ropes |
| Titanic | 1,710 / 2,790 | 800 / 1,600 | nothing moves |
| Titanic wreck | 1 / 573 | 880 / 1,600 | – |
| Warehouse ring | 1 / 92 | 24 / 1,600 (rays stop on the roof) | – |

Boeing `main.xml` (user) at 0.1 m: v48 built 823 loose bodies and 2,167 shapes (the cut-open
second plane in layer "old"), v50 41 and 925. Bundled Russian Town Winter 0.7.2 (classic
converter, 0.1 m): 13,764 shapes, 22 cars listed (0.7.1: 25); `mod_cars` 22 of 22 standing,
17 drive (0.7.1: 25, 20). The classic build needed more than 7 GiB with v49's voxagons until
`tdmod_solid.Voxels` stopped holding every cell's coordinates at once (now 63 s, 4.9 GB peak;
output byte-identical to before on Russian Town at 0.2 m and two `--no-solid` maps).

## v48 (2026-11-20): rotation order Y, Z, X

`rot` is now turned as Teardown's QuatEuler: Y, then Z, then X. Pieces turned about both Y and Z
were misplaced before: Cabin 926 of 4,348 rotations, Russian Town 133 of 4,286. `make obey-test`:
10 of 10 byte-identical. `make maps-test` at 0.1 m: all four public maps pass; Russian Town all
awake: 70 of 1,299 joints > 10 cm apart (v47: 82), median 2.5 cm, 17 of 601 hinges past their
limits. Cabin (user): as placed nothing moves; all awake, 56/56 joints hold (worst 4.7 cm).
Physics alone did not catch the misplaced pieces (v47 gave the same joint numbers): compare
`tools/render_scene.py` pictures with the mod's preview.

## Obey mode at the mod's own 0.1 m voxels (v47, 2026-11-20)

The phone now builds every map at 0.1 m, the ground included (v46: 0.2 m, ground 0.2 m),
with the scene at zlib level 6. `make obey-test`: all 10 scenes (the 8 below at 0.1 m, Russian
Town at 0.2 m, Titanic at 0.4 m) byte-identical to Python. Desktop x86_64 engine:

| Scene | C++ build | Scene raw / compressed | As placed, 2 s | All awake 5 s: moved > 5 cm, > 3 m, still awake | Joints > 10 cm apart |
| --- | --- | --- | --- | --- | --- |
| Russian Town | 6.8 s, 283 MB peak | 50 / 9.4 MB | nothing moves | – | 82 / 1,296 (0.2 m: 69) |
| Titanic | 1.8 s | 18 / 2.5 MB | nothing moves | – | – |
| Titanic wreck | 2.5 s | 21 / 6.6 MB | nothing moves | – | – |
| Warehouse ring | 0.02 s | 0.4 / 0.02 MB | nothing moves | – | – |
| Off The Grid Cabin (user) | 11 s, 200 MB peak | 88 / 19.6 MB | nothing moves | 59 / 127, 0, 0 (0.2 m: 106, 3, 79) | 0 / 56, worst 4.7 cm (0.2 m: 6, worst 1.6 m) |
| Boeing `map land.xml` (user) | 0.6 s | 18 / 0.7 MB | nothing moves | 3,129 / 4,008, 37, 116 | 226 / 3,249 (0.2 m: 217) |

What 0.2 m did to the Cabin: its logs, planks and furniture are 0.1 m voxboxes (one log is six
overlapping 1x1x5 strips); at 0.2 m each strip became eight times its volume, so neighbours
overlapped and burst apart when woken, and the ground sat up to 0.2 m lower than the props on it.
The Cabin's remaining movers are mostly logs whose second row hangs past the rack's shelf in the
mod itself. Hit-sized boxes over the Cabin (`SPLIT_GRID`) break off only small fixed pieces at
0.1 m (bush clusters, one log, a roof detail).

## Obey mode results 2026-11-20 (`convert-map --obey --voxel 0.2`, desktop x86_64 engine)

Every scene parses, builds physics and steps. As placed (bodies asleep, as the player
finds them) nothing moves in any scene; a step takes 0.00–0.15 ms. Then every body is
woken for 5 s (`STEPS=300 WAKE=1`, `tools/obey_check.py`):

| Scene | Obey entities | All awake 5 s: ms per step avg / worst | Joints > 10 cm apart | Hinges past limits |
| --- | --- | --- | --- | --- |
| Russian Town | 2,016 loose, 36 vehicles (173 wheels), 1,296 joints, 36 ropes | 21.2 / 51.7 (v45 classic wake-all 48.5) | 69 / 1,296 | 2 / 599 |
| Titanic | 1,709 loose, 2 water, 26 locations | 23.5 / 59.0 | – | – |
| Titanic wreck | 1 water | 0 | – | – |
| Warehouse ring | fixed world only | 0 | – | – |
| Off The Grid Cabin (user) | 127 loose, 56 joints, 3 ropes, 1 water | 9.1 / 11.7 | 6 / 56 | 0 / 2 |
| Boeing `main.xml` (user) | 823 loose, 642 joints, 36 ropes | 5.2 / 11.7 | 37 / 642 | 34 / 490 |
| Boeing `map.xml` (user) | 3,869 loose, 3,188 joints, 297 ropes | 20.6 / 48.4 | 182 / 3,188 | 209 / 2,510 |
| Boeing `map land.xml` (user) | 4,003 loose, 5 vehicles, 3,249 joints, 343 ropes | 33.6 / 148 | 217 / 3,249 | 191 / 2,551 |

For comparison, the game's own test.bin under the same stress: 19 of 362 joints over
10 cm apart, 2 of 26 hinges past their limits. Cars (`tools/harness/mod_cars.cpp`, the
shim's car code): Russian Town obey finds 36 cars, 33 stand and 26 drive (v45 classic: 24
listed, 19 drive). The misses: three heavy 6-wheel trucks (100–170 t) do not move, two
cars flip while settling, four stop under the 5 m bar. Boeing `map land.xml`: 3 cars, 2
drive. Engine rules behind these numbers: `docs/SCENE-ENTITIES.md`.

## Classic converter results 2026-11-20 (`make maps-test` before obey mode, 0.2 m)

All four convert from the original ZIP, pack into a valid `.tdmod`, and load in the real
engine with physics running 2 s and nothing falling through:

| Map | Convert | Scene | Ground probe |
| --- | --- | --- | --- |
| Russian Town | 17 s, 1.06 GB | 896 bodies, 12,257 shapes | 1,600 / 1,600 |
| Titanic | 9 s, 0.84 GB | 1,433 bodies, 3,066 shapes | 800 / 1,600 (the sea around the ship is open) |
| Titanic wreck | 8 s, 0.75 GB | 1 body, 577 shapes | 880 / 1,600 |
| Warehouse ring | 0.5 s, 0.10 GB | 1 body, 50 shapes | 24 / 1,600: rays stop on the roof; the floor slab is present under the whole building |

Fixed while running them: the converter needed `main.xml` at the top of the ZIP (Workshop
ZIPs usually wrap the mod in one folder; Russian Town had to be unzipped by hand), gave every
.vox its own palette (the Titanic map went over the 512-palette cap), and reported every
loose `<body>` and extra `<spawnpoint>` as an unknown element.

What every map loses today, and what the obey-the-mod builder has to cover:
- **Base-game prefabs and models are missing everywhere**: `BUILT-IN/...` and `vehicle/...`,
  `boat/...` paths point into Teardown's own data, which is in neither the mod nor the APK
  (Titanic 881 instances; Russian Town 63 missing files, mostly base-game vehicles and
  boats plus a few the mod itself lacks; warehouse 36 models; wreck 1 boat).
- Voxagons and triggers are dropped in every mode; water, joints and ropes were dropped by
  the classic converter and are built by obey mode (`docs/SCENE-ENTITIES.md`).
- Lights over the 128 cap (Titanic 393, Russian Town 329) and cone/area lights are dropped.
- Lua scripts never run, so scripted content (crowds, animated parts) is static or absent.
- Water colour and visibility have no field in this engine.
