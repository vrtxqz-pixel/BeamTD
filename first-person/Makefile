# Builds the first-person shim for all four ABIs and the patched APK.
#   make APK_DIR=/path/to/extracted/v4.2/apk NDK=/path/to/android-ndk-r27c
APK_DIR ?= /tmp/apk/x
NDK ?= /opt/ndk/android-ndk-r27c
OUT ?= build
OLD_PACKAGE := com.reteardown.xaview
# SPAWN_MOD: a spawn mod ZIP (the KVN drone) for make test's script host check; empty: sandbox checks only. Quoted in
# the recipe, so a path with spaces works: make test "SPAWN_MOD=/path/[Pelm] Fiber-Optic KVN Kamikaze Drone.zip"
SPAWN_MOD ?=
# SB_CAR: a BeamNG car converted by tools/beam_convert.py (.sbc, from the player's BeamNG data, never in
# git) for the soft-body checks on a real car, on the desktop and in the engine; empty: the synthetic car only.
SB_CAR ?=
# BMAP_MOD: a BeamNG level converted by tools/beam_level.py --mod (a map mod folder holding mod.json,
# map/scene.bin and map/level.bmap; from the player's BeamNG data, never in git) for the map checks on a
# real level, on the desktop and in the engine; empty: the synthetic map and level only.
BMAP_MOD ?=
BMAP := $(if $(BMAP_MOD),$(BMAP_MOD)/map/level.bmap)
# BMAP_BIG_MOD: a large BeamNG level's map mod (Pepper Valley, docs/BEAMNG-MAP.md; never in git) for the
# engine run from its own spawn (rh_beammap_big.py); empty: skipped.
BMAP_BIG_MOD ?=
PACKAGE ?= com.breakdown.zylxdev
TC := $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin
CXXFLAGS := -std=c++17 -O2 -fPIC -shared -fno-exceptions -fno-rtti -nostdlib++ \
  -fvisibility=hidden -Wall -Wextra -Werror -Wno-unused-parameter \
  -Wl,-soname,libTeardownPerfTest_Recompile.so -Wl,-z,max-page-size=16384

ABIS := arm64-v8a armeabi-v7a x86 x86_64
triple_arm64-v8a := aarch64-linux-android21
triple_armeabi-v7a := armv7a-linux-androideabi21
triple_x86 := i686-linux-android21
triple_x86_64 := x86_64-linux-android21

SHIMS := $(foreach a,$(ABIS),$(OUT)/lib/$(a)/libTeardownPerfTest_Recompile.so)

all: $(SHIMS)

$(OUT)/lib/%/libTeardownCore.so: $(APK_DIR)/lib/%/libTeardownPerfTest_Recompile.so tools/patch_soname.py $(OUT)/package.txt
	mkdir -p $(dir $@)
	python3 tools/patch_soname.py $< $@ libTeardownCore.so $(OLD_PACKAGE) $(PACKAGE)

OBEY_H := $(wildcard native/obey_*.h)
# every header the shim includes (a header missing here left a stale shim: mod_particles.h in v70 WIP)
NATIVE_H := $(wildcard native/*.h)
$(OUT)/lib/%/libTeardownPerfTest_Recompile.so: native/fp_shim.cpp $(NATIVE_H) $(OUT)/lib/%/libTeardownCore.so
	$(TC)/$(triple_$*)-clang++ $(CXXFLAGS) -o $@ $< $(OUT)/lib/$*/libTeardownCore.so -lGLESv3 -landroid -llog -ldl -lz
	$(TC)/llvm-strip --strip-unneeded $@

# Re-patches the engine when PACKAGE changes (the file changes only with it).
$(OUT)/package.txt: FORCE
	@mkdir -p $(OUT)
	@echo '$(PACKAGE)' | cmp -s - $@ || echo '$(PACKAGE)' > $@

.PHONY: FORCE

clean:
	rm -rf $(OUT)

# Desktop checks: touch routing, wall collision, camera shake, contact cap, particle threads, debris impacts, multiplayer (LAN, server/relay.py, and an MQTT broker: local mosquitto), the GL renderer on headless Mesa, the HUD script,
# and the shim's link against the engine on every ABI.
test: all
	mkdir -p $(OUT)/test
	# soft-body cars (native/softbody.h): a synthetic car, and SB_CAR settling, driving, steering, crashing;
	# on a synthetic BeamNG map and, with BMAP_MOD, from the real level's spawn; v97: its doors (latched through
	# hard driving, knocks and drops, opened by hard hits, stopped by their straps; SB_DOORS=1: those alone)
	c++ -std=c++17 -O2 -Wall -Wextra -Werror -o $(OUT)/test/test_softbody tools/test_softbody.cpp
	$(if $(BMAP),BMAP_FILE="$(BMAP)") $(OUT)/test/test_softbody $(if $(SB_CAR),"$(SB_CAR)")
	# the converter's lamps (v89, LMP1): BeamNG's glowMap electrics and each lamp's kind (no BeamNG data needed)
	python3 tools/test_beam_lamps.py
	# softer crash creases for drawing (native/sb_smooth.h): spikes relaxed, dents kept, nothing unbent or a hub
	# moved, tears left open; under ASan/UBSan (SB_CAR above: a real car's 90 km/h wreck, the front at the wall)
	c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -o $(OUT)/test/test_sb_smooth tools/test_sb_smooth.cpp
	$(OUT)/test/test_sb_smooth
	# the soft-body cars' sounds (native/sb_audio.h): engine bands pitched and crossfaded, load, one-shots, pan,
	# the limiter, the fade when frames stop, the decoder thread; under the address and undefined-behaviour sanitizers
	c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -o $(OUT)/test/test_sb_audio tools/test_sb_audio.cpp -lpthread
	$(OUT)/test/test_sb_audio
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_snow tools/test_snow.cpp
	$(OUT)/test/test_snow
	# the engine's normal-smoothing shader fixed as it compiles (native/shader_fix.h): the line across the
	# ground 4 m ahead; checked against the phone engine's own shader text
	c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -o $(OUT)/test/test_shader_fix tools/test_shader_fix.cpp
	$(OUT)/test/test_shader_fix $(OUT)/lib/arm64-v8a/libTeardownCore.so
	# v85: the sun's shadow-map cascades (native/shadowmap.h): every on-screen point inside its map, no shimmer
	c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -o $(OUT)/test/test_shadowmap tools/test_shadowmap.cpp
	$(OUT)/test/test_shadowmap
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_mods tools/test_mods.cpp -lz
	$(OUT)/test/test_mods
	# BeamNG maps: the game's reader and queries (native/bmap.h) on a synthetic map, truncated and damaged,
	# under ASan/UBSan; the converter (tools/beam_level.py) on a small synthetic BeamNG level and its map
	# mod (map.mesh, game 40); the renderer (native/bmap_gl.h) on headless Mesa. BMAP_MOD: the real level too.
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/test_bmap tools/test_bmap.cpp
	$(OUT)/test/test_bmap $(if $(BMAP),"$(BMAP)")
	python3 tools/test_beam_level.py $(if $(BMAP),"$(BMAP)")
	c++ -std=c++17 -O1 -Wall -Wextra -Werror -o $(OUT)/test/test_bmap_gl tools/test_bmap_gl.cpp -lEGL -lGLESv2
	EGL_PLATFORM=surfaceless $(OUT)/test/test_bmap_gl $(if $(BMAP),"$(BMAP)" $(OUT)/test/bmap)
	# Workshop ZIPs on the phone: the builder's input layer against Python (zipfile,
	# ElementTree, Pillow) and the import flow (build, cache, cancel, budget, report),
	# all under ASan/UBSan. The full byte comparison on real maps is make obey-test.
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/obey_zip_list tools/obey_zip_list.cpp -lz
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/obey_xml_dump tools/obey_xml_dump.cpp -lz
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/obey_png_dump tools/obey_png_dump.cpp -lz
	python3 tools/test_obey_zip.py $(OUT)/test
	python3 tools/test_obey_xml.py $(OUT)/test
	python3 tools/test_obey_png.py $(OUT)/test
	c++ -std=c++17 -O1 -g -ffp-contract=off -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/test_obey_import tools/test_obey_import.cpp -lz -lpthread
	$(OUT)/test/test_obey_import
	python3 tools/test_tdmod.py
	python3 tools/patch_picker_dex.py $(APK_DIR)/classes.dex $(OUT)/test/classes.dex
	python3 tools/test_picker_dex.py $(OUT)/test/classes.dex
	lua5.1 tools/test_mods.lua assets/ui/mods.lua
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/test_spawnmods tools/test_spawnmods.cpp -lz
	$(OUT)/test/test_spawnmods $(OUT)/test/spawnmods
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -I/usr/include/lua5.1 -o $(OUT)/test/test_script_host tools/test_script_host.cpp -llua5.1 -lz -lpthread
	$(OUT)/test/test_script_host $(if $(SPAWN_MOD),"$(SPAWN_MOD)")
	c++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -o $(OUT)/test/test_split_from tools/test_split_from.cpp
	$(OUT)/test/test_split_from
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_touch tools/test_touch.cpp
	$(OUT)/test/test_touch
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_grab tools/test_grab.cpp
	$(OUT)/test/test_grab
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_start_guard tools/test_start_guard.cpp
	$(OUT)/test/test_start_guard
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_upscale tools/test_upscale.cpp
	$(OUT)/test/test_upscale
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_shadow_motion tools/test_shadow_motion.cpp
	$(OUT)/test/test_shadow_motion
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_move tools/test_move.cpp
	$(OUT)/test/test_move
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_shake tools/test_shake.cpp
	$(OUT)/test/test_shake
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_wake tools/test_wake.cpp
	$(OUT)/test/test_wake
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_shadow tools/test_shadow.cpp
	$(OUT)/test/test_shadow
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_voxel_budget tools/test_voxel_budget.cpp
	$(OUT)/test/test_voxel_budget
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_scene_meta tools/test_scene_meta.cpp -lz
	$(OUT)/test/test_scene_meta
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_contacts tools/test_contacts.cpp
	$(OUT)/test/test_contacts
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_particles tools/test_particles.cpp -lpthread
	$(OUT)/test/test_particles
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_impacts tools/test_impacts.cpp
	$(OUT)/test/test_impacts
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_mp tools/test_mp.cpp
	$(OUT)/test/test_mp
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_relay tools/test_relay.cpp -lpthread
	$(OUT)/test/test_relay
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_broker tools/test_broker.cpp -lpthread
	$(OUT)/test/test_broker
	c++ -std=c++17 -Wall -Wextra -o $(OUT)/test/test_gl tools/test_gl.cpp -lEGL -lGLESv2
	EGL_PLATFORM=surfaceless $(OUT)/test/test_gl $(OUT)/test
	# soft-body cars' renderer (native/softbody_gl.h): G-buffer outputs, forward light, bending, GL state
	c++ -std=c++17 -Wall -Wextra -Werror -o $(OUT)/test/test_softbody_gl tools/test_softbody_gl.cpp -lEGL -lGLESv2
	EGL_PLATFORM=surfaceless $(OUT)/test/test_softbody_gl
	# the engine's barrel distortion and its inverse (v93, native/barrel.h): where the flares go when it is on
	c++ -std=c++17 -O2 -Wall -Wextra -Werror -o $(OUT)/test/test_barrel tools/test_barrel.cpp
	$(OUT)/test/test_barrel
	# v96: the drops on the lens (native/lensdrops.h, after raindrop-fx): stopped they slide down in jerks with
	# trails, tiny ones stay; driving they hold and shake, then spread out off the screen; air across; the caps
	c++ -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -o $(OUT)/test/test_lensdrops tools/test_lensdrops.cpp
	$(OUT)/test/test_lensdrops
	# time of day (native/daylight.h, daylight_gl.h): the sun, light and sky by the hour; the shader
	# against the model through GL's cube lookup, the CPU path, GL state
	c++ -std=c++17 -O2 -Wall -Wextra -Werror -o $(OUT)/test/test_daylight tools/test_daylight.cpp
	$(OUT)/test/test_daylight
	c++ -std=c++17 -O1 -Wall -Wextra -Werror -o $(OUT)/test/test_daylight_gl tools/test_daylight_gl.cpp -lEGL -lGLESv2
	EGL_PLATFORM=surfaceless $(OUT)/test/test_daylight_gl
	lua5.1 tools/test_hud.lua assets/ui/hud.lua
	lua5.1 tools/test_menu_mp.lua assets/ui/menu.lua
	python3 tools/check_shim.py $(OUT) $(TC)/llvm-readelf
	$(MAKE) render-test

# The player's Graphics step at start-up (native/start_guard.h), App::init of the real x86_64
# engine drawing through Mesa (tools/harness/render_run.cpp): alone, it drops to the VeryLow mesh
# renderer after a low GPU preflight score or a leftover start-up guard; with the shim the step
# stays, and only two unfinished starts in a row fall back.
RH := $(abspath $(OUT))
render-test: $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	mkdir -p $(OUT)/harness $(OUT)/rh
	python3 tools/harness/gen_bionic.py $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(TC)/llvm-readelf $(OUT)/harness $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	python3 tools/harness/gen_glfwd.py $(TC)/llvm-readelf $(OUT)/rh $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -I$(OUT)/rh -o $(OUT)/rh/render_run tools/harness/render_run.cpp $(OUT)/rh/glfwd.S -ldl -lm
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets 3 1 100
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_startup.py $(RH)/rh/render_run $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets $(RH)/rh/startup
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_autodetect.py $(RH)/rh/render_run $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets $(RH)/rh/autodetect
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_upscale.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets $(RH)/rh/upscale
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_shadows.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets $(RH)/rh/shadows
	c++ -std=c++17 -O2 -ffp-contract=off -Wall -Wextra -Werror -o $(OUT)/obey_cli tools/obey_cli.cpp -lz -lpthread
	python3 tools/make_obey_testmap.py $(OBEY_TESTMAP) $(OBEY_TESTDATA)
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_lights.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(OUT)/obey_cli $(OBEY_TESTMAP) $(RH)/rh/assets $(RH)/rh/lights $(wildcard $(BUNDLED_MODS))
	# a spawn mod's DrawLine / DebugLine (depth), an image from its ZIP, a missing function (our HUD draws scripts)
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp 3 1 100 assets
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_lines.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/lines
	# the Spawn panel tapped with a finger as phones report it (pause, Spawn, category, item, Spawn)
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_spawnui.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/spawnui
	# Pause > Sky (native/daylight_glue.h): the sky and light set, the sun's disc where the light comes
	# from, sunset and night, off restores every float, a level loaded with it on, the CPU path, the
	# panel played with a finger
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_sky.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/sky
	# the line across the ground 4 m ahead (native/shader_fix.h): the Test level at Graphics Low with ray tracing,
	# its own sky at two pitches and a sunset; the shader fixed as it compiles, no row stepping across the frame
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp_q1 1 1 100 assets
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_groundline.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp_q1 $(RH)/rh/groundline
	# SB_CAR in the engine: refused where the level is inside it, spawned, settles, drives, brakes, steers,
	# dented by a blast; again on the mesh renderer (Graphics VeryLow). No SB_CAR: skipped.
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp_q0 0 1 100 assets
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_softbody.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/assets_fp_q0 $(RH)/rh/softbody "$(SB_CAR)"
	# the driving HUD (v83) with SB_CAR: its controls given to the shim, the engine's buttons gone, the car driven
	# by its pedals, steering, START / STOP, horn and camera through the touch classifier; the damage diagram
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_drivehud.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/drivehud "$(SB_CAR)"
	# BeamNG's lamps at night (v89) with SB_CAR: lit by the electrics as BeamNG's glowMap says, casting light, red
	# braking and white reversing from behind, high beams on the street, a broken one dark. No SB_CAR or no lamps: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_carlights.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/carlights "$(SB_CAR)"
	# BMAP_MOD in the engine: its scene as the level, the map loaded, drawn into the G-buffer (detail levels,
	# draw distance) and on the mesh renderer, stood on, SB_CAR settling and driving on it, Pause > Map
	# played with a finger, the map loading with its level as the menu starts it. No BMAP_MOD: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_beammap.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/assets_fp_q0 $(RH)/rh/beammap "$(BMAP_MOD)" "$(SB_CAR)"
	# repair and recover on BMAP_MOD with SB_CAR (v93): into a wall, the new car clear of the map's triangles and
	# driven away, recovered upright off the wall; the inside view at the driver's eye. No BMAP_MOD or SB_CAR: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_repair.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/repair "$(BMAP_MOD)" "$(SB_CAR)"
	# v94 on BMAP_MOD with SB_CAR: the reflection pass's screen-space rays (from behind, the car's glass and paint
	# reflect the map; the sky unchanged; the patched pass compiled); the inside view's dashboard (PRP1: the steering wheel at full lock,
	# the needles driving, the gauges lit with the engine running). No BMAP_MOD or SB_CAR: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_reflect.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/reflect "$(BMAP_MOD)" "$(SB_CAR)"
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_inside.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/inside "$(BMAP_MOD)" "$(SB_CAR)"
	# v95 on BMAP_MOD with SB_CAR (and BMAP_BIG_MOD: Pepper Valley): the rain and the fog (native/weather.h, rain_gl.h;
	# v96: the drops sliding when still, spreading in the air, the background as sharp, streaks never darker, driving):
	# wet ground and puddles, the streaks, the drops on the lens (from the barrel pass's input or a copy of the frame),
	# nothing over the inside view's cab, dry under a canopy, Fog 100 % drawing no farther than it shows, the GPU's
	# cost. No BMAP_MOD or SB_CAR: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_rain.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/rain "$(BMAP_MOD)" "$(SB_CAR)" "$(BMAP_BIG_MOD)"
	# BMAP_BIG_MOD in the engine: a large level (Pepper Valley, Johnson Valley's desert) from its own spawn,
	# drawn at 250 m to 2 km through the cell grid, stood on, a forest rock solid to rays through its
	# shape (SCL1), SB_CAR driving on it, VeryLow. No BMAP_BIG_MOD: skipped.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_beammap_big.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/assets_fp_q0 $(RH)/rh/bigmap "$(BMAP_BIG_MOD)" "$(SB_CAR)"
	# v94 on BMAP_BIG_MOD (Pepper Valley) with SB_CAR: full throttle into a power pole, held, then resting on it:
	# stopped at the pole, the physics step resting on it within about twice driving free, the torn skin left out.
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_pole.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/pole "$(BMAP_BIG_MOD)" "$(SB_CAR)"
	# v85 on BMAP_BIG_MOD (Pepper Valley): the shadow maps (the canopy's shadow on the forecourt, none on the
	# open ground), the patched sun / ambient / volume passes, Ray tracing on and off. Not Pepper Valley: skipped.
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp_rt0 3 0 100 assets
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_shadowmaps.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp_rt0 $(RH)/rh/assets_fp $(RH)/rh/shadowmaps "$(BMAP_BIG_MOD)"

.PHONY: all clean test engine-test entity-trace maps-test apk-assets render-test
# APK assets: assets/ plus the map mods that ship inside the game (installed on
# first start by the shim, see kBundledMods). Converted mods are build output,
# not kept in git: BUNDLED_MODS=path/to/beamng-peppervalley.tdmod ...
# Then: python3 tools/package_apk.py <v4.2.apk> $(OUT) $(OUT)/apk_assets <out.apk>
BUNDLED_MODS ?=
SOFTBODY_CARS ?=
apk-assets:
	rm -rf $(OUT)/apk_assets
	mkdir -p $(OUT)/apk_assets/mods
	cp -r assets/. $(OUT)/apk_assets/
	$(if $(BUNDLED_MODS),cp $(BUNDLED_MODS) $(OUT)/apk_assets/mods/)
	$(foreach m,$(BUNDLED_MODS),python3 tools/tdmod_pack.py validate $(m) &&) true
	# HAND_PNG: the grab hand the user ships in the APK (their crosshair-hand.png from the
	# skill ZIP's user-data/, never in git); without it our drawn hand (tools/make_hand.py).
	$(if $(HAND_PNG),cp $(HAND_PNG) $(OUT)/apk_assets/ui/fp/hand.png)
	# SOFTBODY_CARS: converted BeamNG cars (.sbc, tools/beam_convert.py) for the Spawn panel's Soft-body car list
	$(if $(SOFTBODY_CARS),python3 tools/softbody_assets.py $(OUT)/apk_assets $(SOFTBODY_CARS))
# The renamed engine copies are shipped, not throwaway intermediates.
.SECONDARY:

# Vehicles against the real x86_64 engine and the test map (tools/harness/):
# car.h on its own, then the shipped x86_64 shim hooked into the engine
# (shim_run: finding the cars, DRIVE, GAS / BRAKE, chase camera, EXIT).
# ENGINE_ASSETS: a folder holding bin/test.bin from the APK's assets.
ENGINE_ASSETS ?= /tmp/hx/assets
engine-test: $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	mkdir -p $(OUT)/harness
	python3 tools/harness/gen_bionic.py $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(TC)/llvm-readelf $(OUT)/harness $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -o $(OUT)/harness/harness tools/harness/harness.cpp -ldl
	LD_LIBRARY_PATH=$(OUT)/harness $(OUT)/harness/harness $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(ENGINE_ASSETS)
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -o $(OUT)/harness/shim_run tools/harness/shim_run.cpp -ldl
	LD_LIBRARY_PATH=$(OUT)/harness:$(OUT)/lib/x86_64 $(OUT)/harness/shim_run $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so $(ENGINE_ASSETS)

# How the real x86_64 engine reads scene entities (tools/harness/entity_trace.cpp,
# docs/SCENE-ENTITIES.md): payload offset:size of each read, two entities per type.
TRACE_SCENE ?= bin/test.bin
TRACE_TYPES ?= 4,5,7,8,9,11
entity-trace:
	mkdir -p $(OUT)/harness
	python3 tools/harness/gen_bionic.py $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(TC)/llvm-readelf $(OUT)/harness
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -o $(OUT)/harness/entity_trace tools/harness/entity_trace.cpp -ldl
	LD_LIBRARY_PATH=$(OUT)/harness $(OUT)/harness/entity_trace $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(ENGINE_ASSETS) $(TRACE_SCENE) layout $(TRACE_TYPES) 2

# Every Workshop map ZIP in MAPS_DIR (as downloaded, file names without spaces) through
# convert-map --obey, the .tdmod validator and the real x86_64 engine (scene_check: parse,
# physics, ground probe), then 5 s with every body awake for tools/obey_check.py (joints
# hold, hinges within limits, ropes, water), and the level's shadow volume as the shim has the
# engine build it (native/shadow_budget.h). The test set and where to get it:
# docs/MAP-TEST-SET.md.
MAPS_DIR ?= /tmp/maps
MAP_ZIPS := $(wildcard $(MAPS_DIR)/*.zip)
maps-test: $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	mkdir -p $(OUT)/harness $(OUT)/maps/assets $(OUT)/testmaps
	python3 tools/harness/gen_bionic.py $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(TC)/llvm-readelf $(OUT)/harness $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -o $(OUT)/harness/scene_check tools/harness/scene_check.cpp -ldl
	$(foreach z,$(MAP_ZIPS),python3 tools/tdmod_pack.py convert-map $(z) -o $(OUT)/maps/$(basename $(notdir $(z))) --voxel 0.1 --obey && python3 tools/tdmod_pack.py pack $(OUT)/maps/$(basename $(notdir $(z))) -o $(OUT)/maps/$(basename $(notdir $(z))).tdmod && cp $(OUT)/maps/$(basename $(notdir $(z)))/map/scene.bin $(OUT)/maps/assets/$(basename $(notdir $(z))).bin && META=1 LD_LIBRARY_PATH=$(OUT)/harness $(OUT)/harness/scene_check $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(OUT)/maps/assets $(basename $(notdir $(z))).bin && STEPS=300 WAKE=1 DUMP_BODIES=$(OUT)/maps/$(basename $(notdir $(z))).bodies LD_LIBRARY_PATH=$(OUT)/harness $(OUT)/harness/scene_check $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(OUT)/maps/assets $(basename $(notdir $(z))).bin > /dev/null && SHIM=$(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so EXPAND=1 RENDER_PROBE=1 LD_LIBRARY_PATH=$(OUT)/harness:$(OUT)/lib/x86_64 $(OUT)/harness/scene_check $(OUT)/lib/x86_64/libTeardownCore.so $(OUT)/maps/assets $(basename $(notdir $(z))).bin > $(OUT)/maps/$(basename $(notdir $(z))).shadow && tail -1 $(OUT)/maps/$(basename $(notdir $(z))).shadow && python3 tools/obey_check.py $(OUT)/maps/$(basename $(notdir $(z)))/map/scene.bin $(OUT)/maps/$(basename $(notdir $(z))).bodies | tail -1 &&) true
	# collide="false" (make_obey_testmap.py collide.xml, no game files): the shim reads it from the
	# scene's bytes and keeps those shapes out of collisions, so the loose body rests on its box.
	python3 tools/make_obey_testmap.py $(OBEY_TESTMAP) $(OBEY_TESTDATA)
	python3 tools/tdmod_pack.py convert-map $(OBEY_TESTMAP) -o $(OUT)/maps/collide --voxel 0.1 --obey --xml collide.xml > /dev/null
	cp $(OUT)/maps/collide/map/scene.bin $(OUT)/maps/assets/collide.bin
	SHIM=$(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so META=1 META_OFF=4 STEPS=300 WAKE=1 LAST_Y="0 0.05" LD_LIBRARY_PATH=$(OUT)/harness:$(OUT)/lib/x86_64 $(OUT)/harness/scene_check $(OUT)/lib/x86_64/libTeardownCore.so $(OUT)/maps/assets collide.bin > $(OUT)/maps/collide.log
	grep -E "^meta:|after stepping" $(OUT)/maps/collide.log

# The obey phone builder (native/obey_build.h, map loader rewrite step 3) against the
# reference, tools/tdmod_pack.py convert-map --obey: mod.json and map/scene.bin byte for
# byte (and the same report) for every Workshop ZIP in MAPS_DIR at 0.1 m (what the phone
# builds), the extra scenes in OBEY_SCENES (ZIP:SCENE.xml[+LAYER,...], %20 for a space) and the voxel
# sizes in OBEY_VOXELS (ZIP@VOXEL). Missing ZIPs are skipped. tools/obey_cli.cpp is the runner.
OBEY_SCENES ?= $(MAPS_DIR)/user/cabin.zip $(MAPS_DIR)/user/boeing.zip $(MAPS_DIR)/user/boeing.zip:map.xml $(MAPS_DIR)/user/boeing.zip:map%20land.xml \
  $(MAPS_DIR)/user/widestreet.zip:ffa_widestreet.xml+day $(MAPS_DIR)/user/widestreet.zip:ffa_widestreet.xml+night \
  $(MAPS_DIR)/user/lockelle.zip $(MAPS_DIR)/user/newyork.zip
OBEY_VOXELS ?= $(MAPS_DIR)/russian-town-5-winter.zip@0.2 $(MAPS_DIR)/titanic.zip@0.4
# The synthetic map of tools/make_obey_testmap.py (generated, no game files): Teardown's built-in
# voxscripts, brush edge cases, volumes built in pieces and items over the limits (main.xml at
# 0.1 and 0.2 m), and more than the old caps of shapes, palettes and vehicles (caps.xml).
OBEY_TESTMAP := $(OUT)/testmaps/obey-testmap.zip
OBEY_TESTMAP_SCENES := $(OBEY_TESTMAP) $(OBEY_TESTMAP)@0.2 $(OBEY_TESTMAP):caps.xml $(OBEY_TESTMAP):builtin.xml $(OBEY_TESTMAP):order.xml $(OBEY_TESTMAP):order.xml@0.2 \
  $(OBEY_TESTMAP):terrain-mp.xml $(OBEY_TESTMAP):terrain-mp.xml@0.2 $(OBEY_TESTMAP):terrain-stack.xml $(OBEY_TESTMAP):terrain-stack.xml@0.2 \
  $(OBEY_TESTMAP):collide.xml $(OBEY_TESTMAP):collide.xml@0.2 $(OBEY_TESTMAP):props.xml $(OBEY_TESTMAP):props.xml@0.2 \
  $(OBEY_TESTMAP):lights.xml $(OBEY_TESTMAP):lights.xml@0.2
# builtin.xml again with the generator's synthetic Teardown data pack (BUILT-IN/ paths), and the
# maps that name BUILT-IN files with the player's own data ZIP when it is there (data/vox,
# data/brush, ...: local only, never committed or uploaded).
OBEY_TESTDATA := $(OUT)/testmaps/obey-testdata.zip
OBEY_DATA ?= $(MAPS_DIR)/user/teardown-data.zip
OBEY_DATA_SCENES ?= $(MAPS_DIR)/warehouse-ring.zip $(MAPS_DIR)/user/widestreet.zip:ffa_widestreet.xml+day \
  $(MAPS_DIR)/big/vida-hospital-mod.zip:map.xml+byounds,1st,2nd,3rd,4th,5th,6th,7th,8th,trees,lift,lights,vehicles,gates,elec
# The rule maps of tools/make_rule_maps.py (generated, no game files): one small map per rule the
# builders infer, for side-by-side screenshots with PC Teardown; rule-builtin-paths also with the
# player's data when it is there.
RULE_MAPS := $(OUT)/rulemaps
RULE_MAP_ZIPS := $(foreach r,holes wallscripts bigvoxbox brushes named-objects voxagon builtin-paths water-default water-box palette-order,$(RULE_MAPS)/rule-$(r).zip)
# Big public maps with voxboxes over 24 Mi cells or over the old caps (docs/MAP-TEST-SET.md
# "Big maps"); skipped when not downloaded.
OBEY_BIG ?= $(MAPS_DIR)/big/777td.zip $(MAPS_DIR)/big/avf-vehicles-mp.zip $(MAPS_DIR)/big/hp-witchcraft.zip:entrance.xml \
  $(MAPS_DIR)/big/vida-hospital-mod.zip:map.xml+byounds,1st,2nd,3rd,4th,5th,6th,7th,8th,trees,lift,lights,vehicles,gates,elec
obey-test:
	mkdir -p $(OUT)
	c++ -std=c++17 -O2 -ffp-contract=off -Wall -Wextra -Werror -o $(OUT)/obey_cli tools/obey_cli.cpp -lz -lpthread
	python3 tools/make_obey_testmap.py $(OBEY_TESTMAP) $(OBEY_TESTDATA)
	python3 tools/make_rule_maps.py $(RULE_MAPS)
	python3 tools/obey_compare.py --check
	python3 tools/obey_compare.py $(OUT)/obey_cli $(MAP_ZIPS) $(OBEY_SCENES) $(OBEY_VOXELS) $(OBEY_TESTMAP_SCENES) $(RULE_MAP_ZIPS) $(OBEY_BIG)
	python3 tools/obey_compare.py --data $(OBEY_TESTDATA) $(OUT)/obey_cli $(OBEY_TESTMAP):builtin.xml $(OBEY_TESTMAP):builtin.xml@0.2
	$(if $(wildcard $(OBEY_DATA)),python3 tools/obey_compare.py --data $(OBEY_DATA) $(OUT)/obey_cli $(OBEY_DATA_SCENES) $(RULE_MAPS)/rule-builtin-paths.zip)

.PHONY: obey-test

# The large-map engine run alone (rh_beammap_big.py; render-test runs it too): the harness, then the map.
bigmap-test: $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	mkdir -p $(OUT)/harness $(OUT)/rh
	python3 tools/harness/gen_bionic.py $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(TC)/llvm-readelf $(OUT)/harness $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	python3 tools/harness/gen_glfwd.py $(TC)/llvm-readelf $(OUT)/rh $(APK_DIR)/lib/x86_64/libTeardownPerfTest_Recompile.so $(OUT)/lib/x86_64/libTeardownPerfTest_Recompile.so
	c++ -std=c++17 -O1 -Wall -Wextra -rdynamic -I$(OUT)/rh -o $(OUT)/rh/render_run tools/harness/render_run.cpp $(OUT)/rh/glfwd.S -ldl -lm
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp 3 1 100 assets
	python3 tools/harness/rh_assets.py $(APK_DIR)/assets $(OUT)/rh/assets_fp_q0 0 1 100 assets
	LD_LIBRARY_PATH=$(RH)/harness:$(RH)/lib/x86_64 python3 tools/harness/rh_beammap_big.py $(RH)/rh/render_run $(RH)/lib/x86_64/libTeardownPerfTest_Recompile.so $(RH)/rh/assets_fp $(RH)/rh/assets_fp_q0 $(RH)/rh/bigmap "$(BMAP_BIG_MOD)" "$(SB_CAR)"

.PHONY: bigmap-test
