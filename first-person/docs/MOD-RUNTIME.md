# Mod runtime: spawn mods and their scripts on the phone

How a PC Teardown spawn mod (a Workshop ZIP with `spawn.txt`, first the `[Pelm] Fiber-Optic KVN
Kamikaze Drone`) runs inside the untouched engine. The rule is the user's: **the system obeys the
mod, the mod is never modified to fit the game**. The ZIP stays byte for byte as installed;
everything it needs is provided by the shim.

## Pieces

| File | Role |
| --- | --- |
| `native/spawnmods.h` | Install and index: `<files>/spawnmods/<id>/mod.zip` (the picked ZIP, unchanged), `items.txt` (one line per `spawn.txt` entry, checked against the ZIP), `info.txt`, `state.txt`. Refuses native code and APKs inside a mod. |
| `assets/ui/spawn.lua` | The pause menu's **Spawn** panel: sources (level vehicles, each spawn mod), categories, items, search. |
| `native/spawn_prefab.h` | Builds a prefab XML of the ZIP exactly as the map builder does (`obey_*.h`): tags, names, script scopes. |
| `native/spawn_instance.h` | Places a built prefab through a `Builder` (bodies, shapes, joints, lights), registers its entities with their tags and starts its `<script>`s. |
| `native/script_host.h`, `script_prelude.h` | One sandboxed Lua 5.1 state per script (the engine's own Lua): base/string/table/math only, memory cap, instruction budget per callback, no files, network, `load*`, `Fp*` or `Command`. Implements the Teardown API over a `World` function table. |
| `native/mod_glue.h` | The `World` and `Builder` over the real engine, the scripts' frame (`frame`, `beforeStep`), camera, input, sounds, lines, Ui files, the harness's `fp_debug_mod` commands. |
| `native/line_gl.h` | Draws the scripts' `DrawLine` / `DebugLine` inside the engine's line pass. |
| `tools/test_script_host.cpp` | Desktop: sandbox checks, and the KVN played on a fake world (`make test SPAWN_MOD=<zip>`). |
| `tools/harness/rh_mod.py` | The KVN in the real x86_64 engine with the shim, played with the phone controls. |
| `tools/harness/rh_lines.py` | `make render-test`: a generated test mod (`make_line_mod.py`) in the real engine: `DrawLine` shown in front of a block and hidden behind it, `DebugLine` on top, an image from its ZIP, a missing function as a plain error. |
| `tools/harness/rh_spawnui.py` | `make render-test`: the Spawn panel tapped with a finger as phones report it (`render_run` `RH_TOUCH`): pause, Spawn, a category, an item, Spawn; the item spawns and the game resumes. |

Menus on phones: in menus the engine gives the UI one finger through `App::updateTouchControls`
(`Input::setPointer(x, y, true)` while it is down, `Input::releasePointer()` when it lifts), and
`Input::update` puts the window's mouse position back every frame, which touches never move. So
a UI script must decide from where the finger went down; in the frame it lifts the position is
stale (v67's Spawn panel picked rows there: nothing could be picked on a phone).

## A script's life

- `init()` once when its prefab is placed, `tick(dt)` once a frame from the engine's frame update
  (`h_updateShooting` -> `modrt::frame`), `update(dt)` before each `Physics::step`
  (`modrt::beforeStep`), `draw()` inside the HUD's draw (`hud.lua` calls `FpScriptDraw`).
- Errors are caught per callback, logged and shown on screen for 8 s; a script that fails or runs
  over its budget three times is stopped. A call to a Teardown function the host does not have
  shows as `<file>:<line>: Name() is not in this game's mod API yet`. The game never crashes on it.
- `Spawn("MOD/x.xml", t)` builds and places another prefab of the same mod (the KVN's fiber tube).
  Inline XML in `Spawn` is not supported yet (clear log line).
- The registry (`GetBool` ... `SetString`, `HasKey`, `ListKeys`) is the host's own table, shared
  by the mod's scripts; nothing is written to the game's save or options, and the game's own keys
  are not readable (`regRead` returns nothing). `hud.hide` set in `draw()` hides the game's HUD.

## Input on a phone

The KVN reads keys like a PC mod; the shim turns the phone's controls into them:

- Stick = W/A/S/D: the stick's direction is measured by running the engine's `Camera::applyTouch`
  on a scratch camera copy, so it matches the game's own walking.
- JUMP = space, CROUCH = ctrl, the look drag = the mouse (`mousedx`/`mousedy`, PC units: the
  engine turns 0.00245 rad per unit).
- Any other key a script reads (KVN: E, F, U) gets a HUD button on the right, below DRIVE's place
  (`FpSetKeyButton`, routed like DRIVE).
- While a script holds the camera (piloting), the stick and look go to the script only, the
  weapon HUD and held weapon are hidden, and `hud.hide` from its `draw()` hides the game's HUD.
- What stays on screen while piloting (v69): the engine's PAUSE button and its stick (drawn where
  the left thumb lands); JUMP / CROUCH only when a running script reads space / ctrl (labelled
  SPACE / CTRL), `>>`, FIRE and SWAP never. For the first 12 s of each piloting a "TOUCH CONTROLS"
  box (top centre, clear of the KVN's readouts) says which thumb gives which keys: the stick's
  directions for the W/A/S/D a script reads, "drag: the mouse" when it reads `mousedx`/`mousedy`.
  The mod's own controls are a PC's; nothing else tells a phone player.

## What the engine does for a script

- **Bodies, shapes, joints**: made with the engine's own builder; hinges with motors
  (`SetJointMotor`), jointed pairs kept from colliding, centre of mass from `PhysicsBody+0x54`.
  `MakeHole` is queued and spread over frames so a blast does not stall one frame.
- **Sounds**: `LoadSound("MOD/snd/x.ogg")` plays as `data/fpmod/<mod>/snd/x.ogg`; the engine asks
  `PlatformFile::readAsset` for `fpmod/<mod>/snd/x.ogg`, which `h_readAsset` serves from the ZIP.
- **Fonts and images** (v67): the engine opens Ui files as `ui/<path>` through the same
  `readAsset` (`Ui::font` -> `FontCache::load` -> `Content::readFile`; `Ui::image` ->
  `TextureCache::load` -> `Content::readImage`, which drops `data/`). A script's `MOD/<path>` in
  `UiFont`, `UiImage`, `UiImageBox` and `UiGetImageSize` is renamed `fpmod/<mod>/<path>` when the
  ZIP has that file, so `readAsset("ui/fpmod/<mod>/<path>")` is served from the ZIP. A file the ZIP
  lacks keeps the fallback (the game's regular font, the image skipped): the engine is never handed
  a file it cannot open. Teardown's own font names `regular.ttf` / `bold.ttf` map to the game's.
- **Lines** (v67): `DrawLine` / `DebugLine` are queued during the tick (cleared at each new tick:
  Teardown's lines last one frame) and drawn by `h_lineRender` right after the engine's
  `LineRenderer::render(viewProj, tracers)`, which `App::run` calls every frame in the forward pass
  after ropes and particles. There the frame's target, its depth buffer and the matrix are current,
  so a `DrawLine` hides behind walls (depth test, no depth writes) and gets the same
  post-processing as the engine's tracers; `DebugLine` skips the depth test. Thin GL lines,
  alpha-blended, up to 8192 a frame.
- **Camera**: `SetCameraTransform` drives the view (`Camera::view` hook) and its FOV
  (`Camera::viewProj` / `viewProjStable` hooks); the engine camera's own position follows for
  aim, sound and culling.
- **Delete and pieces** (v70): the engine cannot remove a body, so `Delete` hides its shapes,
  parks it far below asleep and marks its shapes never to be carved again (ShapeInstance byte
  +0xf8 / +0xd0 that `App::carve` and `damageScene` skip by). The engine makes a new body of each
  piece that breaks off another (`splitBodyIntoIslands`, `spawnDebrisBodies`, both hooked):
  `native/split_from.h` notes where each came from, `Delete` of a mod's body takes all its pieces
  along and `Delete` of a piece takes the mod body it broke off (a split can move a joint's shape
  into a piece). A script's big hole (radius >= 0.5) is cut after its tick, after its Deletes.
- **Particles** (v70, `native/mod_particles.h`): Teardown's particle state goes to the engine's
  system for its kind (flames, embers, smoke, smoke without collision), colours from on-screen
  (sRGB) to linear, smoke puffs with the engine's soft sprite and their own shade (the engine does
  not turn particles), glowing particles mostly unlit, and the drag of Teardown's 60 steps a second
  per frame of the engine (it drags once a frame). v71: a puff gets the radius at which the soft
  sprite covers what the mod's tile covers in Teardown (x0.755 smoke, x0.590 wisps), and a tick or
  update spawning more than 256 puffs (`kBurstPuffs`) makes 256, evenly over the spawn order. The
  particle draw keeps an overdraw budget of 16 screens of quads a frame (`native/particle_par.h`,
  `h_particleRender`): above it each system but the embers draws its first share, for that draw only.

## Engine entry points

Hooks (PLT slots, all four ABIs, enforced by `tools/check_shim.py`):
`PlatformFile::readAsset`, `Camera::viewProj`, `Camera::viewProjStable`,
`LineRenderer::render(Mat4 const&, std::vector<Tracer> const&)`, `splitBodyIntoIslands` and
`spawnDebrisBodies` (what broke off what), plus the first-person hooks the
mod code shares (`Camera::applyTouch`, `Camera::view`, `Physics::step`, ...).

`dlsym` (exports checked by `check_shim.py`): the Lua 5.1 C API (`lua_newstate` ... `lua_replace`,
`luaopen_base/string/table/math`), `Es2Scene::buildPalettes`, `Physics::addAngularVelocity`,
`Physics::bodyMass`, `FireSystem::spawn`, `closestScenePoint`, `VoxelRenderer::retireShape`,
`Audio::setLoop`.

`LineRenderer::render` (x86_64, read from the code): uploads the vector's bytes (24 per tracer:
two `Vec3`), uses its shader with the given matrix and one constant colour, enables
`GL_DEPTH_TEST`, turns depth writes off and draws `GL_LINES`.

## Struct layouts used (64-bit / 32-bit)

| Constant | 64-bit | 32-bit | Meaning |
| --- | --- | --- | --- |
| `kShScale` | 0x28 | 0x28 | Shape: voxel size |
| `kShPal` | 0x2c | 0x2c | Shape: palette index |
| `kShDensity` | 0x88 | 0x60 | Shape: density |
| `kShCount` | 0xb0 | - | Shape: voxel count (int64, 64-bit only) |
| `kBodyShapes` | 0x40 | 0x40 | Body: shape list |
| `kBodyDyn` | 0x34 | 0x34 | Body: dynamic flag |
| `kSdJoints` | 0x90 | 0x48 | SceneData: joint vector |
| `kJointSz` | 0xc8 | 0xb8 | Joint size |
| `kJointConnected` | 0xa8 | 0x9c | Joint: connected flag |
| `kPalSz` | 0x2000 | 0x2000 | Palette record |
| `kVoxPalTex` / `kVoxParTex` / `kVoxPalCount` | 0xc8 / 0xcc / 0xd8 | 0x94 / 0x98 / 0xa4 | VoxelRenderer palette textures and count |
| `kPbCom` | 0x54 | 0x54 | PhysicsBody: centre of mass in the body frame |

The 64-bit values were traced in the x86_64 engine (`render_run`, `rh_mod.py`); the 32-bit ones
are static reads of the armeabi-v7a/x86 code and are not exercised by a desktop run.

## Limits

- The API covers what the KVN uses (see the table in `script_host.h`); other mods may call more.
  Check a new mod in `rh_mod.py`-style runs before claiming support.
- Lines are 1 pixel wide (GL lines) and get the frame's depth of field and other post-processing.
  Checked on the ray-marched renderer (`rh_lines.py`); the VeryLow mesh renderer is not checked.
  `DebugCross`, `DebugWatch`, `SetJointMotorTarget`, light setters and `QueryRejectVehicle` are
  accepted and do nothing.
- Images and fonts must be inside the mod's own ZIP (`MOD/`) or be the game's.
- A static `<body>` of a spawned prefab is merged into one static body with the prefab's other
  static shapes (as the map builder does), so its own tags are lost: `FindBody` cannot find it.
  Tags on its shapes are kept (`FindShape` works). Dynamic bodies keep theirs (the KVN's).

## Testing

```sh
make test "SPAWN_MOD=/path/[Pelm] Fiber-Optic KVN Kamikaze Drone.zip"   # spaces are fine
make render-test                                       # builds build/rh/render_run
python3 tools/harness/rh_assets.py /tmp/apk/x/assets build/rh/assets_fp 3 1 100 assets
LD_LIBRARY_PATH=$PWD/build/harness:$PWD/build/lib/x86_64 python3 tools/harness/rh_mod.py \
  $PWD/build/rh/render_run $PWD/build/lib/x86_64/libTeardownPerfTest_Recompile.so \
  $PWD/build/rh/assets_fp /tmp/rhmod /tmp/kvn.zip      # absolute paths, about 5 minutes
```

Rebuild `render_run` (`make render-test`) after the shim starts using a new GL function: its GL
forwarders are generated from the shim's imports.
