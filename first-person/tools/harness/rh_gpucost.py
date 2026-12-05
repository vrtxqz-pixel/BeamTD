#!/usr/bin/env python3
"""v94: where the GPU's time after the G-buffer goes on a BeamNG map (native/gpu_time.h: the "rest" of the FPS
overlay split by the engine's pass): Grid Map with Ray tracing on, the car (SB_CAR) driven into the wall, then seen
as in the user's v93 screenshots: with the horizon (half sky) and close over the ground (no sky), each with the
reflections' screen-space rays off and on. Prints each view's parts (ms, this machine's GPU: relative only) and
checks that the parts are measured and add up. Frames: <out>/run/*.png.
  rh_gpucost.py <render_run> <shim.so> <assets> <out-dir> <mod folder> <car.sbc> [W H]"""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
W, H = (sys.argv[7], sys.argv[8]) if len(sys.argv) > 8 else ('960', '432')
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car:
    print('GPU cost on a BeamNG map: no map mod or car given (BMAP_MOD=..., SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets, modfolder = os.path.abspath(assets), os.path.abspath(modfolder)
mesh = os.path.join(modfolder, 'map', 'level.bmap')
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
carname = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', carname + '.sbc'))
for f in ('sb_camera.txt', 'bmap_view.txt'):
    if os.path.exists(os.path.join(files, f)):
        os.remove(os.path.join(files, f))
d = os.path.join(out, 'assets')
shutil.rmtree(d, ignore_errors=True)
for root, dirs, fs in os.walk(assets):
    rel = os.path.relpath(root, assets)
    os.makedirs(os.path.join(d, rel), exist_ok=True)
    for f in fs:
        os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(d, rel, f))
shutil.copy(os.path.join(modfolder, 'map', 'scene.bin'), os.path.join(d, 'bin', 'beammap.bin'))

# Grid Map's wall at x 119.8, z 200.0 facing (-0.70, 0.72): the car starts 18 m from it, nose to it (rh_repair.py)
X0, Z0, YAW, HEAD = 107.17, 213.01, -0.7714, 135.8
lines = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+5 gpu on',
         '+20 sb spawn %s %.2f 0 %.2f %.4f' % (carname, X0, Z0, YAW), '+22 sb enter', '+23 sb cam 0',
         '+30 sb drive 1 0 0', '+120 sb drive 0 0 1', '+150 sb exit']
# the views from beside the wreck: (name, the player's feet, heading, pitch)
WX, WZ = X0 + 0.70 * 13.5, Z0 - 0.72 * 13.5
VIEWS = [('horizon', (WX - 0.72 * 6.0 - 0.70 * 3.0, WZ - 0.70 * 6.0 + 0.72 * 3.0), 60.0, -8),
         ('ground', (WX - 0.72 * 3.0, WZ - 0.70 * 3.0), 45.0, -48)]
f = 160
RUNS = []
for name, (x, z), head, pitch in VIEWS:
    lines += ['+%d tp %.2f 2 %.2f' % (f, x, z), '+%d sky view %.1f %d' % (f + 1, head, pitch)]
    for k, ssr in enumerate((0, 1)):
        g = f + 20 + 40 * k
        lines += ['+%d shadowmaps ssr %d' % (g, ssr), '+%d gpu finish' % (g + 6), '+%d gpu programs' % (g + 30)]
        for s in range(5):
            lines += ['+%d gpu' % (g + 16 + 4 * s)]
        RUNS.append((name, ssr, [g + 16 + 4 * s for s in range(5)], g + 30))
        lines += ['+%d shot' % (g + 38)]
    f += 110
lines += ['+%d end' % (f + 2)]
run = os.path.join(out, 'run')
shutil.rmtree(run, ignore_errors=True)
os.makedirs(run)
shutil.copy(os.path.join(d, 'options.xml'), run)
p = os.path.join(run, 'options.xml')
open(p, 'w').write(re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read()))
open(os.path.join(run, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(run, 'mod.txt'))
with open(os.path.join(run, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, d, run, str(f + 10), W, H, 'mission:beammap', ''], env=env, cwd=run, stdout=lf,
                        stderr=subprocess.STDOUT, timeout=7200).returncode
log = open(os.path.join(run, 'run.log'), errors='replace').read()
try:
    from PIL import Image
    for s in re.findall(r'render_run: saved (\S+)', log):
        if os.path.exists(s):
            Image.open(s).save(os.path.splitext(s)[0] + '.png')
except ImportError:
    pass

fails = 0


def check(ok, what):
    global fails
    print('%-110s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(frame, start):
    for line in log.splitlines():
        if line.startswith('mod +%d: %s' % (frame, start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


KEYS = ('total', 'shadowmaps', 'world', 'sun', 'ambient', 'reflect', 'lamps', 'fog', 'other', 'rain')  # rain: v95
check(rc == 0 and mod(2, 'bmap load').startswith('loaded'), 'Grid Map loads (rc %d)' % rc)
rows = []
for name, ssr, frames, progs in RUNS:
    # the wall-clock table (the GPU finished at each program switch): the costliest programs first
    for part in mod(progs, 'gpu programs').split(' | '):
        print('   %s' % part[:150])
    vals = []
    for fr in frames:
        s = mod(fr, 'gpu')
        m = re.search(r'gpu state (\d) ' + ' '.join(k + r' ([-\d.]+)' for k in KEYS), s)
        if m and m.group(1) == '1':
            vals.append([float(v) for v in m.groups()[1:]])
    if not vals:
        check(False, '%s ssr %d: no GPU times (%s)' % (name, ssr, mod(frames[0], 'gpu')))
        continue
    mean = [sum(v[i] for v in vals) / len(vals) for i in range(len(KEYS))]
    rows.append((name, ssr, mean))
    print('%-8s ssr %d: ' % (name, ssr) + ', '.join('%s %.1f' % (k, v) for k, v in zip(KEYS, mean)))
    check(all(v >= 0 for v in mean) and abs(sum(mean[1:]) - mean[0]) < 0.02 * mean[0] + 0.1,
          '%s ssr %d: every part measured, the parts add up to the total' % (name, ssr))
    check(mean[3] + mean[4] + mean[5] > 0, '%s ssr %d: the lighting passes are told apart (sun, ambient, reflections)' % (name, ssr))
print('rh_gpucost: %d check(s) failed' % fails if fails else 'rh_gpucost: all checks passed')
