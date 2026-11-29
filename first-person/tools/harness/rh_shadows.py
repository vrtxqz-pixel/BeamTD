#!/usr/bin/env python3
"""Moving shadows (native/shadow_motion.h) on the real x86_64 engine: in the game's test map a
loose body is pushed 6 m (render_run RH_SHADOWS), and the shadow volume's solid texels are
counted where it was and where it is 40 frames later - with moving shadows Off (the engine
alone: its shadow stays behind, none where it is), On (5 batches a second) and Smooth.
  rh_shadows.py <render_run> <shim.so> <assets> <out-root>"""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out_root = sys.argv[1:5]
shutil.rmtree(out_root, ignore_errors=True)


def run(name, mode):
    d = os.path.join(out_root, name)
    os.makedirs(d)
    shutil.copy(os.path.join(assets, 'options.xml'), os.path.join(d, 'options.xml'))
    # Assets with the first-person HUD (an APK_DIR made from a Breakdown APK): its init applies the
    # saved option (options.lua, villageColorSync) over RH_SHADOW_MODE, and on a first start makes it
    # On; so the registry holds the mode too (shadowsversion 1: that first start is behind it).
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_GPUSCORE='0', RH_SHADOWS='20', RH_SHADOW_MODE=str(mode),
               RH_SET='options.gfx.movingshadows=%d,options.fp.shadowsversion=1' % mode)
    p = subprocess.run([render_run, shim, assets, d, '62', '320', '144', 'mission:test', ''], env=env, cwd=d,
                       capture_output=True, text=True, timeout=600)
    log = p.stdout + p.stderr
    open(os.path.join(d, 'run.log'), 'w').write(log)
    a = re.search(r'shadows: body (\d+) .* where it is (-?\d+), where it goes (-?\d+)', log)
    b = re.search(r'shadows: after: moved ([\d.]+) m, solid texels where it was (-?\d+), where it is (-?\d+)', log)
    c = re.search(r'shadows: (\d+) batches', log)
    return p.returncode, a, b, int(c.group(1)) if c else -1


failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print('%-74s %s' % (what, 'ok' if ok else 'FAIL'), flush=True)


res = {}
batches = {}
for name, mode in (('off', 0), ('on', 1), ('smooth', 2)):
    rc, a, b, batches[name] = run(name, mode)
    ok = rc == 0 and a and b
    check(ok, '%s: a loose body pushed and measured' % name)
    if ok:
        res[name] = (int(a.group(1)), int(a.group(2)), int(a.group(3)), float(b.group(1)), int(b.group(2)), int(b.group(3)))
        r = res[name]
        print('  body %d: where it was %d -> %d solid texels, where it is %d -> %d (moved %.1f m), %d batches' %
              (r[0], r[1], r[4], r[2], r[5], r[3], batches[name]))
# Every run in its own mode, not the one the HUD restored (Off moves no shadows; v72-v74 ran all three On)
check(batches['off'] == 0 and batches['on'] > 0 and batches['smooth'] > 0,
      'each run in its mode (shadow batches: Off %d, On %d, Smooth %d)' % (batches['off'], batches['on'], batches['smooth']))
if 'off' in res:
    _, was0, to0, mv, was1, now1 = res['off']
    check(mv > 3 and was1 == was0, 'Off (the engine alone): the shadow stays where it was')
for name in ('on', 'smooth'):
    if name in res:
        _, was0, to0, mv, was1, now1 = res[name]
        # Off can stamp part of it where it lands: the engine redoes the volume where the impact damaged
        off_now = res['off'][5] if 'off' in res else to0
        check(mv > 3 and was1 < was0 and now1 > max(to0 + 2, off_now), '%s: the shadow leaves its old place and follows the body' % name)
print('moving shadows: %s' % ('FAILED' if failed else 'the shadow goes with the body'))
sys.exit(1 if failed else 0)
