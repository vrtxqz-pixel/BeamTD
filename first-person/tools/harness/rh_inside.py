#!/usr/bin/env python3
"""v94: the inside view's dashboard (BeamNG's props, PRP1; the gauges' backlight): the car (SB_CAR, converted by v94's
beam_convert.py) parked on Grid Map, the driver's seat (the HUD camera button's 4th mode) looking at the dashboard:
the engine running with the lights off lights the gauges; full left lock turns the steering wheel; driving moves the
speedometer and the rev counter. Checks the props' values the shim reports ("sb props") and the lamps ("sb lamps"),
and that the picture of the wheel changed; frames: <out>/run/*.png, <out>/inside.png (parked, full lock, driving).
  rh_inside.py <render_run> <shim.so> <assets> <out-dir> <mod folder> <car.sbc> [W H]"""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
W, H = (sys.argv[7], sys.argv[8]) if len(sys.argv) > 8 else ('800', '360')
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car:
    print('the inside view on a BeamNG map: no map mod or car given (BMAP_MOD=..., SB_CAR=...), skipped')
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

# Grid Map's open ground in front of the wall at x 119.8, z 200.0 (rh_repair.py): the car 18 m from it, facing away
X0, Z0, YAW, HEAD = 107.17, 213.01, -0.7714 + 3.14159265, 315.8
lines = ['+2 bmap load ' + mesh, '+3 bmap spawn',
         '+20 sb spawn %s %.2f 0 %.2f %.4f' % (carname, X0, Z0, YAW), '+22 sb enter', '+23 sb cam 3', '+24 sky view %.1f -22' % HEAD,
         '+50 sb props', '+51 sb lamps', '+52 shot',
         '+54 sb drive 0 -1 0', '+90 sb props', '+91 shot',
         '+93 sb drive 1 0 0', '+180 sb props', '+181 sb stat 0', '+182 shot', '+184 end']
run = os.path.join(out, 'run')
shutil.rmtree(run, ignore_errors=True)
os.makedirs(run)
shutil.copy(os.path.join(d, 'options.xml'), run)
p = os.path.join(run, 'options.xml')
open(p, 'w').write(re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read()))
open(os.path.join(run, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(run, 'mod.txt'))
with open(os.path.join(run, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, d, run, '190', W, H, 'mission:beammap', ''], env=env, cwd=run, stdout=lf,
                        stderr=subprocess.STDOUT, timeout=5400).returncode
log = open(os.path.join(run, 'run.log'), errors='replace').read()
shots = re.findall(r'render_run: saved (\S+)', log)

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


def props(frame):  # function -> value (the first prop of each function)
    out_ = {}
    for fn, val in re.findall(r'\| f(\d+) ([-\d.]+)', mod(frame, 'sb props')):
        out_.setdefault(int(fn), float(val))
    return out_


PF_STEERING, PF_WHEELSPEED, PF_RPM = 1, 2, 3
check(rc == 0 and mod(2, 'bmap load').startswith('loaded'), 'Grid Map loads (rc %d)' % rc)
check('slot 0' in mod(20, 'sb spawn'), 'the car spawns: %s' % mod(20, 'sb spawn')[:80])
p50, p90, p180 = props(50), props(90), props(180)
lock = re.search(r'lock (\d+)', mod(50, 'sb props'))
print('parked: %s' % mod(50, 'sb props')[:200])
print('full left lock: %s' % mod(90, 'sb props')[:200])
print('driving: %s' % mod(180, 'sb props')[:200])
check(PF_STEERING in p50 and PF_WHEELSPEED in p50 and PF_RPM in p50, 'the car has a steering wheel, a speedometer and a rev counter (%d props)' % len(p50))
if PF_STEERING in p90 and lock:
    check(abs(p50.get(PF_STEERING, 99)) < 5 and p90[PF_STEERING] > 0.8 * float(lock.group(1)),
          'the steering wheel turns with the steering: %.0f deg parked, %.0f at full left lock (lock %s)' % (p50.get(PF_STEERING, 0), p90[PF_STEERING], lock.group(1)))
st = re.search(r'speed ([-\d.]+) km/h', mod(181, 'sb stat 0'))
if PF_WHEELSPEED in p180 and PF_RPM in p180:
    # the value is BeamNG's: clamp(electric x multiplier, min, max) + offset; the electric's change is what moved
    check(p180[PF_WHEELSPEED] - p50[PF_WHEELSPEED] > 5 and p180[PF_RPM] > p50[PF_RPM] + 500,
          'driving moves the needles: speedometer %.1f -> %.1f, rev counter %.0f -> %.0f (%s km/h)' % (
              p50[PF_WHEELSPEED], p180[PF_WHEELSPEED], p50[PF_RPM], p180[PF_RPM], st and st.group(1)))
lamps = mod(51, 'sb lamps')
m = re.search(r'dash (\d+)/(\d+) head (\d+)/', lamps)
check(m and int(m.group(1)) > 0 and int(m.group(3)) == 0, 'the gauges lit with the engine running and the lights off: %s' % lamps[:90])
check(len(shots) == 3, '%d frames saved' % len(shots))
try:
    import numpy as np
    from PIL import Image
except ImportError:
    Image = None
if Image and len(shots) == 3:
    pics = [Image.open(s).convert('RGB') for s in shots]
    for s, im in zip(shots, pics):
        im.save(os.path.splitext(s)[0] + '.png')
    a, b = (np.asarray(x, dtype=np.float32) for x in pics[:2])
    h = a.shape[0]
    moved = float((np.abs(a[h // 3:] - b[h // 3:]).max(axis=2) >= 24).mean())
    check(moved > 0.01, 'the wheel seen turned at full lock (%.1f %% of the lower picture changed)' % (100 * moved))
    w = pics[0].size[0]
    sheet = Image.new('RGB', (w, pics[0].size[1] * 3))
    for k, im in enumerate(pics):
        sheet.paste(im, (0, k * pics[0].size[1]))
    sheet.save(os.path.join(out, 'inside.png'))
print('rh_inside: %d check(s) failed' % fails if fails else 'rh_inside: all checks passed')
