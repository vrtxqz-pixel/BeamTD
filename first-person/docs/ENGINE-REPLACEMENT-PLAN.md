# Replacing the engine piece by piece

Plan (2026-11-21, after v53). The game is still the v4.2 APK's closed engine
(`libTeardownCore.so`) with our shim (`native/fp_shim.cpp`, 36 hooked engine functions) on top.
Pieces of the engine get replaced one at a time; each piece ships alone, keeps the engine's own
code as the fallback, and has a desktop test before it reaches the phone.

Already replaced: loading Workshop maps (the obey builders write the engine's `scene.bin`),
first-person movement, weapons, particles and snow, parked cars and mods.

## Rules for every piece

1. Measure what mods need first (static scans of the map test set; no mod Lua runs).
2. Build it next to the engine's code, behind a switch, in both places it has to agree
   (the Python reference and the phone, like the builders).
3. Desktop gate: the x86_64 engine harness (`make engine-test`, `build/harness/scene_check`) and
   a small generated map per rule (`tools/make_rule_maps.py`) that the user can also load on PC.
4. Phone gate: one draft APK, the user's feedback, then the switch is on by default.
5. Never weaken the mod security rules (`MOD-RESEARCH.md` section 3, `mod-loader-task.md`).

## Step 1: sandboxed mod scripts

Today both builders leave every `<script>` out ("Lua script not run"). Scripts are what make
most maps work: the 17 local test map ZIPs carry 1 to 58 `.lua` files each and call about 350
different API functions (a static scan of capitalised global calls with the skill's
`scripts/research/scan_lua_api.py`; no script was run). The 70
calls most maps use fall into a few groups:

| Group | Examples (maps using it, of 17) | Needs from the engine |
|---|---|---|
| Math helpers | `Vec`, `VecAdd`, `Transform`, `QuatEuler` (13) | nothing: plain Lua |
| Registry | `GetBool`, `SetInt`, `GetString` (12) | a key/value store of our own |
| Tags and lookups | `FindBody`, `FindShape`, `HasTag`, `SetTag` (11-12) | scene entities with names and tags |
| Bodies and shapes | `GetBodyTransform`, `GetShapeBody`, `IsShapeBroken` (8-11) | engine body/shape reads |
| Sound | `LoadSound`, `PlaySound`, `PlayLoop` (10-13) | the engine's sound calls |
| Input | `InputPressed`, `InputDown` (10-13) | the touch controls' state |
| Mod UI | `UiPush`, `UiText`, `UiImageBox` (8-12) | a draw list of our own (never the menu's Lua state) |
| Joints, lights, particles | `SetJointMotorTarget`, `SetShapeEmissiveScale`, `SpawnParticle` (8-9) | engine writes |

### 1a. The host (no game API yet)

- A separate `lua_State` per mod from `lua_newstate` with our own allocator: a hard memory cap
  (about 32 MiB per mod), counted like the builders' budget. The engine exports the full Lua 5.1
  C API (`lua_newstate`, `lua_sethook`, `luaL_loadbuffer`, ...), so no new VM is needed.
- Only `base`, `string`, `table` and `math`; removed: `io`, `os`, `package`, `require`, `debug`,
  `dofile`, `loadfile`, `load`, `string.dump`, `getfenv`/`setfenv`, `collectgarbage` beyond
  "count". `loadstring` only for text: chunks starting with `\27` (bytecode) are refused, since
  Lua 5.1 bytecode can break memory safety.
- An instruction budget per callback through `lua_sethook(LUA_MASKCOUNT)`: a script over its
  budget gets an error; three in a row and it is stopped for the session, with a notice.
- None of the `Fp*` bindings, `Command`, files, network, clipboard or links ever exist in that
  state. Scripts come only from the mod's own `.tdmod` (`scripts/`, size-limited), checked by the
  installer and the packer like every other file.
- Callbacks `init()`, `tick(dt)`, `update(dt)`, `draw()` from the shim's frame hook, each under
  `lua_pcall`; errors go to the build report's log, never crash the game.
- Desktop test corpus (`tools/test_sandbox.*`, run under ASan like `test_obey_import`):
  endless loops, memory and `string.rep` bombs, bytecode, attempts to reach `io`/`os`/`Fp*`
  through `_G`, metatables and `getfenv`, errors inside `pcall`, deep recursion, coroutines that
  never yield. Every case must end with the script stopped and the game state unchanged.

### 1b. The builders keep the scripts

- `.tdmod` format 2: `<script>` entities become script instances (file, `<parameters>`, the
  entities inside them with their names and tags) next to `scene.bin`; both builders write the
  same bytes, `make obey-test` compares them. Format 1 mods keep working.
- The scene's names and tags must survive to `FindBody`/`FindShape`: map them to the engine's
  body and shape indices at load time.

### 1c. The API in tiers

1. Math helpers, registry, `GetTime`/`GetTimeStep`, `DebugPrint` (to the log): enough for
   scripts that only keep state.
2. Read-only queries: `Find*`, `HasTag`, `GetTagValue`, body and shape transforms and
   velocities, `GetPlayerTransform`, `QueryRaycast`.
3. Writes limited to the mod's own map: `SetTag`, `SetBodyVelocity`, `SetShapeEmissiveScale`,
   `Delete`, joints and lights, `SpawnParticle`, sound.
4. Mod UI through our own draw list, input from the touch controls.

Each tier ships with rule maps whose scripts use only that tier (a door that opens, a light that
blinks, a counter on screen), first checked against PC Teardown by the user.

## Later steps (after scripts)

In the order the map test set needs them: triggers and `<sound>` entities, joints and vehicles
with their parts (`references/vehicles.md`), water, then the remaining engine systems as mods
show they matter. Each one follows the same rules: measure, build beside the engine, desktop
gate, phone gate.
