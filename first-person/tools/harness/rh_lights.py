#!/usr/bin/env python3
"""Breaking a lamp turns its light off in a built map (tdmod_obey._light, obey_resolve.h
resolveLight), on the real x86_64 engine: make_obey_testmap.py's lights.xml built by the phone's
builder (tools/obey_cli), loaded with the shim, each light carved at (App::carve, as a shot), and
the lights read 15 frames later (the engine's updateLights). The same scene with every light at
the top level, as builders before v64 wrote it, shows the old bug: nothing goes out.
  rh_lights.py <render_run> <shim.so> <obey_cli> <obey-testmap.zip> <assets> <out-root> [bundled.tdmod]
Older builds (all lights at the top level) are fixed by the shim at load (attachLooseLights)."""
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import tdmod_scene as S  # noqa: E402

render_run, shim, cli, testmap, assets, out_root = sys.argv[1:7]
shutil.rmtree(out_root, ignore_errors=True)
os.makedirs(out_root)

# 1. lights.xml with the phone's builder
built = os.path.join(out_root, 'built')
subprocess.run([cli, testmap, built, '--xml', 'lights.xml', '--voxel', '0.1'], check=True, capture_output=True)
scene_bin = open(os.path.join(built, 'map', 'scene.bin'), 'rb').read()

# 2. the same scene with every light at the top level, in world coordinates (as before v64)
sc = S.parse_raw(zlib.decompressobj().decompress(scene_bin))


def reroot(e, body):
    keep = []
    for c in e.children:
        if c.type == 3:
            pos = list(struct.unpack_from('<3f', c.payload, 2))
            if body is not None:
                bp = struct.unpack_from('<3f', body.payload, 1)
                M = S.matrix_from_quat(struct.unpack_from('<4f', body.payload, 13))
                pos = [bp[i] + sum(M[3 * i + k] * pos[k] for k in range(3)) for i in range(3)]
            pl = bytearray(c.payload)
            struct.pack_into('<3f', pl, 2, *pos)
            c.payload = bytes(pl)
            moved.append(c)
        else:
            reroot(c, c if c.type == 1 else body)
            keep.append(c)
    e.children = keep


moved = []
for r in list(sc.roots):
    reroot(r, r if r.type == 1 else None)
sc.roots += moved
old_bin = zlib.compress(sc.pack(), 6)

# 3. an assets folder with both scenes (the harness assets, linked)
level_assets = os.path.join(out_root, 'assets')
for root, dirs, files in os.walk(assets):
    rel = os.path.relpath(root, assets)
    os.makedirs(os.path.join(level_assets, rel), exist_ok=True)
    for f in files:
        os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(level_assets, rel, f))
open(os.path.join(level_assets, 'bin', 'lighttest.bin'), 'wb').write(scene_bin)
open(os.path.join(level_assets, 'bin', 'lighttest_old.bin'), 'wb').write(old_bin)


def run(level, attach=True, frames=40, name=None):
    d = os.path.join(out_root, name or level)
    os.makedirs(d)
    shutil.copy(os.path.join(assets, 'options.xml'), os.path.join(d, 'options.xml'))
    env = dict(os.environ, EGL_PLATFORM="surfaceless", RH_GPUSCORE="0", RH_LIGHTS="20")
    if not attach:
        env["RH_NO_LIGHT_ATTACH"] = "1"
    p = subprocess.run([render_run, shim, level_assets, d, str(frames), "320", "144", "mission:" + level, ""], env=env, cwd=d,
                       capture_output=True, text=True, timeout=600)
    log = p.stdout + p.stderr
    open(os.path.join(d, 'run.log'), 'w').write(log)
    lights = {}
    for m in re.finditer(r'light (\d+) (before|after): shape (-?\d+) body (-?\d+) voxel (\d+) active (\d+) at (\S+) (\S+) (\S+)', log):
        lights.setdefault(int(m.group(1)), {})[m.group(2)] = (int(m.group(3)), int(m.group(5)), int(m.group(6)),
                                                             tuple(float(m.group(k)) for k in (7, 8, 9)))
    attached = re.search(r'lights: (\d+) of (\d+) with no shape now belong', log)
    lights['attached'] = (int(attached.group(1)), int(attached.group(2))) if attached else (0, 0)
    return p.returncode, lights


failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print('%-72s %s' % (what, 'ok' if ok else 'FAIL'), flush=True)


rc, new = run('lighttest')
rc_old, old = run('lighttest_old', attach=False, name='old_engine_alone')
rc_fix, fix = run('lighttest_old', name='old_with_shim')
rc_ref, ref = run('test')  # the game's own map: how its lights behave
lit = lambda res: {i: v for i, v in res.items() if i != 'attached'}  # noqa: E731
new, old, fix = lit(new), lit(old), lit(fix)
check(rc == 0 and len(new) == 5 and all('before' in v and 'after' in v for v in new.values()), 'v64 build: 5 lights loaded and read')
if len(new) == 5:
    shaped = [i for i, v in new.items() if v['before'][0] >= 0]
    free = [i for i, v in new.items() if v['before'][0] < 0]
    check(len(shaped) == 4 and len(free) == 1, '4 lights belong to their lamp, the one in the open to nothing')
    check(all(v['before'][2] == 1 for v in new.values()), 'all lights on at the start')
    check(all(new[i]['after'][2] == 0 for i in shaped), 'breaking each lamp turns its light off')
    check(all(new[i]['after'][2] == 1 for i in free), 'the light in the open stays on')
check(rc_old == 0 and len(old) == 5 and all(v['before'][0] < 0 and v['after'][2] == 1 for v in old.values()),
      'a build from before v64, the engine alone: nothing goes out (the bug)')
if rc_fix == 0 and len(fix) == 5 and len(new) == 5:
    # the re-rooted scene lists its lights in another order: pair them by position
    def twin(v):
        return min(new.values(), key=lambda w: max(abs(a - b) for a, b in zip(v['before'][3], w['before'][3])))
    pairs = [(v, twin(v)) for v in fix.values()]
    check(all((v['before'][0] >= 0) == (w['before'][0] >= 0) for v, w in pairs),
          'the same build with the shim: the same 4 lights now belong to their lamp')
    check(all(v['after'][2] == w['after'][2] for v, w in pairs), 'and the same lights go out when their lamp breaks')
    check(all(max(abs(a - b) for a, b in zip(v['before'][3], w['before'][3])) < 0.02 for v, w in pairs),
          'no light moved when it joined its lamp (the turned loose body\'s too)')
else:
    check(False, 'the same build with the shim: lights read')
ref_shaped = [v for k, v in ref.items() if k != 'attached' and v['before'][0] >= 0]
ref_off = sum(v['after'][2] == 0 for v in ref_shaped)
check(rc_ref == 0 and ref_shaped and ref_off >= 0.9 * len(ref_shaped),  # a few of its lamps are out of the carves' reach
      'the game\'s own test map, same carves: %d of its %d lamp lights go out too' % (ref_off, len(ref_shaped)))
if len(sys.argv) > 7:  # the bundled Russian Town (a .tdmod): how many of its lights join a lamp
    import zipfile
    with zipfile.ZipFile(sys.argv[7]) as z:
        open(os.path.join(level_assets, 'bin', 'bundled.bin'), 'wb').write(z.read('map/scene.bin'))
    rc_b, bundled = run('bundled', frames=22)
    a, n = bundled.get('attached', (0, 0))
    check(rc_b == 0 and n > 0 and a >= 0.9 * n, 'the bundled Russian Town Winter: %d of its %d lights join a lamp' % (a, n))
print('lights: %s' % ('FAILED' if failed else 'breaking a lamp turns its light off'))
sys.exit(1 if failed else 0)
