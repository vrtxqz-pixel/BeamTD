#!/usr/bin/env python3
"""v94: a soft-body car (SB_CAR) driven at full throttle into a power pole on a large BeamNG map (Pepper Valley,
BMAP_BIG_MOD: instance 25192, 6.4 m tall, 0.58 m wide, the clear lane east-south-east of it), the gas held against
the pole, then left resting on it: the car stops at the pole and not through it, the physics step resting on the
pole within about twice the step driving free (the phone's 54 ms in v93), the torn skin left out rather than
stretched (softbody_gl.h tornUpdate, "torn" in "sb stat"). Frames: <out-dir>/run/*.png (chase camera).
  rh_pole.py <render_run> <shim.so> <assets> <out-dir> <mod folder> <car.sbc> [W H]"""
import json
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
W, H = (sys.argv[7], sys.argv[8]) if len(sys.argv) > 8 else ('640', '360')
try:
    mid = json.load(open(os.path.join(modfolder, 'mod.json')))['id'] if modfolder else ''
except (OSError, ValueError, KeyError):
    mid = ''
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car or mid != 'beamng-peppervalley':
    print('a pole on Pepper Valley: no Pepper Valley map mod or car given (BMAP_BIG_MOD=..., SB_CAR=...), skipped')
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
for f in ('sb_camera.txt', 'bmap_view.txt', 'sb_damage.txt'):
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

# The pole's axis, and the car 24 m out along the clear lane (from the pole: (0.866, -0.5)), facing it
PX, PZ = -1378.2, 1268.0
LX, LZ = 0.866, -0.5
SX, SZ = PX + 24 * LX, PZ + 24 * LZ
SY = 119.4  # the terrain there (118.1 at the pole)
YAW = 2.0944  # heading 300: forward (-0.866, 0.5)
GAS, LIFT, END = 82, 330, 420
lines = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+5 tp %.2f 125 %.2f' % (SX + 4 * LX, SZ + 4 * LZ),
         '+40 sb spawn %s %.2f %.2f %.2f %.4f' % (carname, SX, SY, SZ, YAW), '+42 sb enter', '+43 sb cam 0',
         '+80 sb stat 0', '+81 shot', '+%d sb drive 1 0 0' % GAS, '+%d sb drive 0 0 0' % LIFT]
STATS = list(range(GAS + 3, END, 3))
lines += ['+%d sb stat 0' % s for s in STATS]
SHOTS = [190, 205, 220, 250, 300, 360, 410]
lines += ['+%d shot' % s for s in SHOTS] + ['+%d end' % END]
run = os.path.join(out, 'run')
shutil.rmtree(run, ignore_errors=True)
os.makedirs(run)
shutil.copy(os.path.join(d, 'options.xml'), run)
open(os.path.join(run, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(run, 'mod.txt'))
with open(os.path.join(run, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, d, run, str(END + 8), W, H, 'mission:beammap', ''], env=env, cwd=run, stdout=lf,
                        stderr=subprocess.STDOUT, timeout=5400).returncode
log = open(os.path.join(run, 'run.log'), errors='replace').read()
try:
    from PIL import Image
    for p in re.findall(r'render_run: saved (\S+)', log):
        if os.path.exists(p):
            Image.open(p).save(os.path.splitext(p)[0] + '.png')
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


def stat(frame):
    s = mod(frame, 'sb stat 0')
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h .*bent (\d+) broken (\d+) .*'
                  r'step ([\d.]+) .*torn (\d+)', s)
    if not m:
        return None
    x, y, z, hd, v, bent, broken, step, torn = (float(g) for g in m.groups())
    # along the lane from the pole's axis (the car's origin: positive is the side it came from)
    return dict(along=(x - PX) * LX + (z - PZ) * LZ, v=v, bent=int(bent), broken=int(broken), step=step, torn=int(torn), heading=hd)


check(rc == 0 and mod(2, 'bmap load').startswith('loaded'), 'Pepper Valley loads (rc %d): %s' % (rc, mod(2, 'bmap load')[:60]))
check('slot 0' in mod(40, 'sb spawn'), 'the car is put 24 m from the pole: %s' % mod(40, 'sb spawn')[:90])
st = [(f, stat(f)) for f in STATS]
st = [(f, s) for f, s in st if s]
check(len(st) > 0.9 * len(STATS), '%d of %d stats read' % (len(st), len(STATS)))
if st:
    vmax_f, vmax = max(((f, s['v']) for f, s in st), key=lambda t: t[1])
    hit = next((f for f, s in st if f > vmax_f and s['v'] < 0.5 * vmax), None)
    print('fastest %.1f km/h at +%d, %.1f m from the pole; stopped by +%s' % (vmax, vmax_f, dict(st)[vmax_f]['along'], hit))
    for f, s in st[::5]:
        print('  +%d: %5.1f m from the pole, %5.1f km/h, step %.2f ms, bent %d, broken %d, torn %d' % (
            f, s['along'], s['v'], s['step'], s['bent'], s['broken'], s['torn']))
    check(vmax > 25, 'full throttle along the lane: %.1f km/h' % vmax)
    near = min(s['along'] for f, s in st)
    check(hit is not None and near < 4.0, 'it hits the pole: down to half speed by +%s, its origin %.2f m from the pole' % (hit, near))
    # The origin (BeamNG's ref node) is about 1 m ahead of the car's centre, near the front axle: on the pole's
    # axis the front is crushed to it; a pole through the skin carries it on past (before v93 a thin pole went
    # about 1 m into the D-Series).
    ahead = 24 - st[0][1]['along']
    check(near > -0.3, 'and stops at the pole, not through it: the origin (%.1f m ahead of the centre) %.2f m short of its axis' % (ahead, near))
    last = st[-1][1]
    check(last['bent'] > 0, 'the crash bends it: %d beams bent, %d broken' % (last['bent'], last['broken']))
    if hit:
        free = [s['step'] for f, s in st if f < hit - 6]
        rest = [s['step'] for f, s in st if f > hit + 15]
        if free and rest:
            mf, mr = sum(free) / len(free), sum(rest) / len(rest)
            check(mr < 2.0 * mf + 1.0, 'the physics step resting on the pole %.2f ms (worst %.2f), driving free %.2f ms' % (mr, max(rest), mf))
        print('torn skin left out after the crash: %d triangles' % max(s['torn'] for f, s in st))
shots = re.findall(r'render_run: saved (\S+)', log)
check(len(shots) == len(SHOTS) + 1, 'frames: %d of %d saved' % (len(shots), len(SHOTS) + 1))
print('rh_pole: %d check(s) failed' % fails if fails else 'rh_pole: all checks passed')
sys.exit(1 if fails else 0)
