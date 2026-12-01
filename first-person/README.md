# Breakdown: first-person mode, weapons and LAN/online multiplayer

Adds walking first-person movement, six weapons, health and damage, and LAN
multiplayer to the v4.2 experimental APK, without modifying engine machine
code. The packaged app is **Breakdown** (`com.breakdown.zylxdev`): its name,
launcher icon, menu logo (`brand/`, `tools/make_brand.py`) and UI font (Barlow,
`assets/ui/font/`, OFL in `assets/licenses/barlow-OFL.txt`) are its own. It
installs alongside the original and alongside the earlier `com.teardown.zylxdev`
builds (v64 and older), whose saved settings and mods it does not see. There
are no accounts: nothing to link or verify, single player and multiplayer work
for everyone.

## Features

- Walking, sprinting, crouching, jumping, gravity, step-up (0.45 m), wall
  sliding without climbing or clipping, automatic crouch under low ceilings.
  Movement uses the engine's raycast (`native/movement.h`).
- Touch: left thumb moves, right-side drag looks, UP jumps, DOWN crouches,
  `>>` sprints, hold FIRE to use a weapon, SWAP or the top bar changes weapon.
- Grabbing like the PC game (`native/grab.h`): the crosshair turns into a hand
  over a loose object within 3 m; hold a finger still on an object (right side
  of the screen, 0.35 s) to grab it. It stays where you grabbed it on screen and
  follows your view; drag that finger to look around while carrying it, lift
  it to let go, and FIRE (shown as THROW) throws it. Up to 400 kg lifts and
  turns with you, heavier things drag along the ground, over 6 t (and cars)
  cannot be grabbed. Doors, lids and flaps swing on the map's own hinges: the
  grab only pulls at the point you hold (force-limited, through the engine's
  physics). You walk through what you hold and slow down with heavy loads.
- Six weapons: sledge (stone mallet, 0.55 m hole within 2.6 m), rifle,
  shotgun (9 pellets), pipe bomb (3 s fuse), bomb (5 s fuse), rocket (visible
  missile at 45 m/s, engine smoke and motor light).
- Weapons lit from the rendered scene (GLES 3; fixed light on GLES 2),
  optional depth of field, engine muzzle lights and smoke.
- Camera shake: walking sway (mostly roll), a kick per weapon, distance-scaled
  explosion rumble (`native/camera_shake.h`, applied by hooking `Camera::view`);
  none while in a car (driving or riding: the sway followed the car's speed).
- Health 100 (single player and PVP games; a multiplayer game with PVP off has
  no damage and no health display), fall damage, distance falloff for bullets, explosion damage; red
  overlay-blend hurt effect up to 70 %, death fade to black with the killer's
  name, respawn after 5 s (`native/damage.h`, `native/fx_gl.h`).
- LAN multiplayer over UDP (`native/net.h`, `native/mp.h`): host a packed map
  from a phone, up to 8 players, discovery list or a join code (the address
  scrambled, with a typo check; Copy on the host, Paste on the joiner), name tags,
  other players' weapons, chat with an on-screen keyboard (`assets/ui/keyboard.lua`,
  multi-touch, Copy/Paste keys), a network thread that keeps answering while a
  phone loads a level or is in the background,
  pause-menu player list with kick, ban and PVP toggle.
- Online multiplayer for phones on different networks, with nothing to set
  up: the host picks **Play: Online** and gets a code like `K7Q2M-9XDQA`
  (pause menu, with Copy); players anywhere type it in the usual join field.
  Phones meet on a free public MQTT broker (HiveMQ, then Eclipse Mosquitto,
  then mqtt.cool; `native/broker.h`), never connect to each other, so no
  player sees another's IP; every packet is ChaCha20-encrypted with a key
  from the code. Optional: your own relay server (`server/relay.py`, 6-character
  room codes, set under **Online server**), or ZeroTier/Tailscale (VPN code).
- Drivable vehicles (`native/car.h`): on the test map the pickup, the front
  loader and the semi truck. Walk up, tap **DRIVE**; a chase camera sits
  behind the car. The driving HUD (v84, `fpDriveHud` in `assets/ui/hud.lua`)
  follows the user's reference picture, a phone driving game built on
  BeamNG's UI. Its gauges are BeamNG's own apps drawn from their artwork
  (`tools/make_drive_hud.py`): the rev counter with the speed, gear,
  coolant, fuel, indicators and lights (top right), the boost gauge beside
  it, the damage diagram under that (six body sections, wheels, brakes,
  engine; a wheel broken off is named), the minimap (top left: the map's
  road network, other cars, north) and the warning lights along the
  bottom. Around them: **<** and **>** steer (bottom left), the **brake**
  and **gas** pedals (bottom right; holding the brake once stopped
  reverses), the brake disc (**handbrake**), the **horn**, **ENGINE START
  STOP** (soft-body cars), lights (low, then high beam), the camera button
  (chase distance: normal, far, close), gear **+** / **-**, the tools row
  (recover, photo, map, repair), the indicator arrows and hazard on the
  warning-light bar, and **EXIT** at the minimap's corner; dragging on the
  right looks around. The pickup and the semi seat two: in
  multiplayer a second player taps **RIDE** and rides along with no
  controls; the loader seats one. The chassis stays the engine's own dynamic
  voxel body on a ray-cast suspension (spring, damper, tyre grip, engine and
  brakes act on it before every physics step); the wheels are drawn only.
  Off the pedals at a crawl the car holds; a parked car stays put and goes to
  sleep. The chase camera is placed after the physics step, so the car does
  not shake on screen with uneven frame times. Hard hits carve the car's
  front and the wall it hit, hurt the driver and passenger (from 25 km/h of
  speed lost) and wear the car (health bar; at 0 the engine is dead); one
  hit from 50 km/h sets the hood on fire and the car explodes 5 s later
  (damage to everyone near). In multiplayer everyone sees the car being
  driven, its passenger, the crash damage, fire and explosion (the driver's
  phone decides them and sends them reliably).
  `make engine-test` runs it against the real x86_64 engine library and the
  test map on the desktop (`tools/harness/`).
- Spawn panel (v67, `assets/ui/spawn.lua`): pause menu > **Spawn** lists the
  level's drivable cars and the installed spawn mods by source, category and
  name, with search. A level car is an undamaged copy put in front of you
  (`native/spawn.h`, up to 16; copies are new engine bodies made the way the
  engine makes debris, and drive like the originals; in multiplayer every
  phone makes the same car).
- Spawn mods (v67, `docs/MOD-RUNTIME.md`): a Steam Workshop ZIP with a
  `spawn.txt` (first the Fiber-Optic KVN drone) is kept byte for byte and its
  prefabs built when spawned; its Lua scripts run unchanged in a sandboxed
  host with the Teardown API they use, phone controls mapped to their keys,
  their fonts, images and sounds read from the ZIP and their `DrawLine`s drawn
  in the engine's own line pass. A function the host lacks stops that script
  with a plain on-screen error.
- Soft-body cars (`docs/SOFTBODY.md`): BeamNG vehicles, converted on a computer
  from the player's own BeamNG data (`tools/beam_convert.py`), run BeamNG-style
  node-and-beam physics (plastic dents, breaking parts, shocks, steering, tyres,
  gearbox) and are drawn as BeamNG's own meshes and textures, skinned to the
  physics nodes on the GPU so they bend as they dent, in the engine's G-buffer
  (forward-lit on Graphics VeryLow). They are in the Spawn panel under Soft-body
  car and drive with the vehicle controls; they collide with each other (BeamNG's
  collision triangles) and with the player, hard hits carve the level and blasts
  throw them. Single player. Since v76 their windows are BeamNG's glass, seen
  through, and crack (the windshield) or shatter into shards (side windows, lamp
  lenses) when the beams BeamNG ties to them bend or break, showing BeamNG's own
  damaged materials; they have BeamNG's engine (rpm bands on and off load),
  starter, crash and glass sounds, converted with `beam_convert.py --audio
  gameengine.zip` (`docs/SOFTBODY.md`, "Glass and sounds").
- Time of day (v75, `docs/SKY.md`): **Pause > Sky** sets the hour, the sun's
  compass direction and noon height, and the scene's brightness. The sky is drawn
  to match (an atmosphere with sun, moon and stars, rendered into the cubemap the
  engine draws, fogs and reflects) and the sun's light, the sky light, the fog,
  the exposure and the shadows follow it; the moon lights the night. Off puts the
  level's own sky and light back; the setting holds in every level until then.
- BeamNG maps (v78, `docs/BEAMNG-MAP.md`): a BeamNG level (Grid Map), converted
  on a computer from the player's own BeamNG data (`tools/beam_level.py`), plays
  as a map mod (game 40, `map.mesh`) drawn as BeamNG's own models, not voxels:
  BeamNG's detail levels, frustum culling and a draw distance, its terrain and
  materials, lit with the world. The player and the soft-body cars collide with
  it; nothing can damage it. **Pause > Map** sets the draw distance and detail.
- Mods (`.tdmod`, `docs/TDMOD-FORMAT.md`; replaces the old `.bin` map
  importer): **Play > Mods > Install .tdmod** picks a file with the Android
  picker; `native/mods.h` checks the whole archive (names, sizes, CRCs, the
  manifest, the scene) before writing, unpacks only to `files/mods/<id>/` and the
  map's slot `files/user_maps/map_1NNN.bin`, and refuses native code and scripts.
  Map mods show as cards in Play beside the built-in maps; mods switch on/off or
  are deleted in the Mods tab. There is no online mod library (the Cloudflare one
  was removed in v66; a public library on another service is planned). Maps with
  snow get falling snow made of the engine's own particles, which end on roofs and ground (`native/snow_particles.h`); snow on the ground is
  baked in by the converter. `tools/tdmod_pack.py` validates, packs and converts
  Workshop maps (`convert-map`); `docs/CONVERT-WORKSHOP-MOD-PROMPT.md` walks any
  AI model through a conversion; `docs/MOD-RESEARCH.md` has the engine findings.
  `tools/harness/scene_check.cpp` loads a converted scene in the real x86_64
  engine. Format 1: map mods only, no mod Lua. **Mods > PC game data > Add data
  ZIP** keeps the player's own ZIP of the PC game's `data/vox`, `brush` and
  `prefab` on the phone (`files/tddata`, never sent anywhere) so Workshop maps
  get the `BUILT-IN/...` files they name (`native/obey_import.h` addData).
  Replacing the engine piece by piece: `docs/ENGINE-REPLACEMENT-PLAN.md`.
- No accounts (v65): the Telegram account gate, profiles, reports and the
  friends system are gone. Multiplayer protocol 7 carries no passes; older
  builds are told they run a different version. Since v66 the game uses no
  Cloudflare service at all.
- Performance: contact cap for big shape pairs, particle collision on five
  threads, debris impacts merged and budgeted at 8 ms per step. The FPS
  overlay shows frame, physics, breaking, particle and draw times.
- HUD weapon bar, crosshair, fuse countdown, health bar. First person is the
  freecam default; `options.extra.flymode = 1` restores the fly camera.

## Implementation

The shim `libTeardownPerfTest_Recompile.so` (the library `GameActivity`
loads) rewrites the engine's own PLT/GOT slots (32 hooks) and calls engine
functions via `dlsym`; the engine ships beside it as `libTeardownCore.so`.
Engine-independent logic lives in headers with desktop tests:

| Header | Purpose | Test |
| --- | --- | --- |
| `movement.h` | body collision, step-up, fall | `tools/test_move.cpp` |
| `camera_shake.h` | shake springs and view rotation | `tools/test_shake.cpp` |
| `contact_cap.h` | voxel contact reduction | `tools/test_contacts.cpp` |
| `par_pool.h`, `particle_par.h` | worker pool, particle slicing | `tools/test_particles.cpp` |
| `impact_merge.h` | debris impact merge | `tools/test_impacts.cpp` |
| `net.h`, `mp.h`, `damage.h` | UDP session, damage rules | `tools/test_mp.cpp` |
| `weapon_view.h`, `weapon_gl.h`, `fx_gl.h` | weapon and effect rendering | `tools/test_gl.cpp` |
| `touch_route.h` | FIRE/SWAP touch routing | `tools/test_touch.cpp` |
| `grab.h` | grabbing: touch and hold, pull, turn, throw | `tools/test_grab.cpp`, `make engine-test` |

Weapon and player models come from `tools/make_weapons.py`, the grab hand
(`assets/ui/fp/hand.png`, our own drawing) from `tools/make_hand.py`.

## Build and test

Requires NDK r27c, Python 3 with numpy, pillow and cryptography. `make test`
also needs a host C++ compiler, Mesa EGL/GLES (`libegl-dev libgles-dev`),
Lua 5.1 and `mosquitto` (a local MQTT broker for the online test).
`build/test/test_broker --live [0-2]` repeats that test on the real public
brokers; `tools/check_brokers.cpp` measures their delivery rate.

The Graphics step the player chose survives the start (`native/start_guard.h`):
the engine's own start-up switches to the VeryLow mesh renderer (a 0.5 s GPU
preflight, and the guard a start that did not finish leaves) would otherwise
write VeryLow over it and swap the ray-marched renderer for the mesh one. Only two
unfinished starts in a row still fall back. `make render-test` (run by
`make test`) checks this on the real x86_64 engine drawing through Mesa.

```sh
python3 tools/make_weapons.py assets native/weapons_gen.h
make APK_DIR=<extracted v4.2 apk> NDK=<android-ndk-r27c> OUT=build test
python3 tools/package_apk.py <v4.2.apk> build assets build/Breakdown-FirstPerson.apk
```

Soft-body cars are never in git (they come from BeamNG's data): `make test
SB_CAR=hatch.sbc` adds the real-car checks, and `make apk-assets
SOFTBODY_CARS="hatch.sbc ..."` bundles cars for `package_apk.py <v4.2.apk>
build build/apk_assets <out.apk>`. See `docs/SOFTBODY.md`. BeamNG levels are
not in git either: `make test BMAP_MOD=<beam_level.py --mod folder>` adds the
real-level checks (desktop and engine), and `BUNDLED_MODS` ships its `.tdmod`
(`docs/BEAMNG-MAP.md`).

With only a Breakdown release at hand (no v4.2 APK), `tools/v42_from_build.py
<breakdown.apk> <APK_DIR>` rebuilds `APK_DIR` and `tools/base_from_build.py
<breakdown.apk> <base.apk>` makes the base `package_apk.py` takes instead of the
v4.2 APK.

The packager renames the manifest package (default `com.breakdown.zylxdev`),
sets the launcher label (Breakdown) and icons (`res/`), adds
`android.permission.INTERNET`, rewrites the scripts' data path and signs v1+v2
with the key in `.signing/` (created on first use, never committed). Keep that key: an APK signed with a different key cannot install
over an earlier one.

## Limitations

Not device-tested beyond the user's reports; multiplayer has not been tried
on two phones. Online play has run on one desktop only: through the relay on
loopback, and through each of the three public brokers over the internet. The
public brokers are free test services with no uptime promise; if all three
are down, use your own relay. Destruction from before a player joined is not sent, and debris
physics differs per phone. Placed bombs and other players are hidden by a
line-of-sight ray, not a depth test. Blowtorch, extinguisher, spray can, plank
and ammo are not implemented. Soft-body cars have only run in the desktop
engine harness, not on a phone; their CPU cost there is untested. Time of day
has also run only in the desktop harness so far, as have BeamNG maps (their GPU
memory and frame time on a phone are unmeasured); the engine's own bodies
(debris, props, bombs) do not collide with a BeamNG map.
