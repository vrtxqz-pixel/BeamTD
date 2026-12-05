"""v93: a soft-body car on a BeamNG map (Grid Map) crashed into a wall, then the driving HUD's repair and
recover (native/softbody_glue.h findPlace / recoverDriven): the new car is not put across the wall (no
node or beam of it crossing the map's triangles, "sb blocked") and drives away; and the inside view
(the HUD's camera button's 4th mode): the camera at the driver's eye (BeamNG's dash camera, CAM1).
  rh_repair.py <render_run> <shim.so> <assets> <out-dir> <mod folder> <car.sbc> [W H]
<mod folder>: beam_level.py --mod output of Grid Map; <car.sbc>: a car converted by v93's beam_convert.py
(CAM1: the inside camera). Without them the test is skipped. Frames go to <out-dir>/*/ as PPM and PNG."""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
W, H = (sys.argv[7], sys.argv[8]) if len(sys.argv) > 8 else ('640', '360')
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car:
    print('repair on a BeamNG map: no map mod or car given (BMAP_MOD=..., SB_CAR=...), skipped')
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

# Grid Map's wall at x 119.8, z 200.0 (a structure's face, 80 m high) facing (-0.70, 0.72) over flat ground:
# the car starts 18 m in front of it, nose to the wall (heading 135.8 degrees, yaw -0.771)
X0, Z0, YAW, HEAD = 107.17, 213.01, -0.7714, 135.8
lines = [
    '+2 bmap load ' + mesh, '+3 bmap spawn',
    '+5 tp %.2f 2 %.2f' % (X0 - 3, Z0 + 4), '+6 sky view %.1f -8' % HEAD,
    '+20 sb spawn %s %.2f 0 %.2f %.4f' % (carname, X0, Z0, YAW),
    '+22 sb enter', '+23 sb cam 0',
    '+60 sb stat 0', '+61 shot',
    '+62 sb drive 1 0 0',
    '+160 sb drive 0 0 1',
    '+190 sb stat 0', '+190 sb blocked 0', '+191 shot',
    '+192 sb repair', '+193 sb blocked 0', '+194 sb stat 0',
    '+199 sb stat 0', '+200 shot',
    '+201 sb cam 3', '+202 sky view %.1f -6' % HEAD, '+205 sb cam', '+206 shot',
    '+207 sky view %.1f -6' % (HEAD + 85), '+210 shot',
    '+211 sky view %.1f -38' % HEAD, '+214 shot',
    '+215 sky view %.1f -4' % HEAD,
    '+216 sb drive -1 0 0',
    '+290 sb stat 0', '+291 shot', '+292 sb cam',
    '+293 sb drive 1 0.35 0', '+335 shot', '+336 sb cam',
    '+337 sb drive 0 0 1', '+360 sb recover', '+362 sb stat 0', '+363 sb blocked 0',
    '+364 sb cam 0', '+370 shot', '+372 end',
]
run = os.path.join(out, 'run')
shutil.rmtree(run, ignore_errors=True)
os.makedirs(run)
shutil.copy(os.path.join(d, 'options.xml'), run)
open(os.path.join(run, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(run, 'mod.txt'))
with open(os.path.join(run, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, d, run, '380', W, H, 'mission:beammap', ''], env=env, cwd=run, stdout=lf, stderr=subprocess.STDOUT,
                        timeout=5400).returncode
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


def at(frame):
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h', mod(frame, 'sb stat 0'))
    return [float(v) for v in m.groups()] if m else None


def wall_dist(p):  # along the wall's normal, from its face
    return (p[0] - 119.77) * -0.70 + (p[2] - 200.05) * 0.72


def num(s, key):
    m = re.search(key + r' (-?\d+)', s)
    return int(m.group(1)) if m else None


check(rc == 0 and mod(2, 'bmap load').startswith('loaded'), 'Grid Map loads (rc %d): %s' % (rc, mod(2, 'bmap load')[:60]))
check('slot 0' in mod(20, 'sb spawn'), 'the car spawns 18 m from the wall: %s' % mod(20, 'sb spawn')[:90])
a60, a190, a194, a290, a362 = at(60), at(190), at(194), at(290), at(362)
check(a60 is not None and a190 is not None and wall_dist(a190) < 4.0,
      'it drives into the wall: %s m from its face, then %s m' % (a60 and '%.2f' % wall_dist(a60), a190 and '%.2f' % wall_dist(a190)))
print('the wreck against the wall: %s' % mod(190, 'sb blocked 0'))
rep = mod(192, 'sb repair')
check('done' in rep, 'repair: %s' % rep[:100])
b = num(mod(193, 'sb blocked 0'), 'blocked car 0:')
check(b == 0, 'the repaired car crosses none of the map\'s triangles: %s' % mod(193, 'sb blocked 0'))
check(a194 is not None and a190 is not None and wall_dist(a194) > wall_dist(a190) - 0.5,
      'it stands in front of the wall: %s m from its face' % (a194 and '%.2f' % wall_dist(a194)))
c205 = re.search(r'cam (\d) eye (\d) at .* drawn off ([-\d.]+)', mod(205, 'sb cam'))
ok = c205 and c205.group(1) == '3' and c205.group(2) == '1'
check(ok and 0 <= float(c205.group(3)) < 0.02,
      'inside: the view drawn from the driver\'s eye (BeamNG\'s dash camera): %s' % (c205 and mod(205, 'sb cam')))
check(a290 is not None and a194 is not None and wall_dist(a290) > wall_dist(a194) + 2.0,
      'the repaired car backs away from the wall: %s -> %s m' % (a194 and '%.2f' % wall_dist(a194), a290 and '%.2f' % wall_dist(a290)))
c336 = re.search(r'cam 3 eye 1 at .* drawn off ([-\d.]+)', mod(336, 'sb cam'))
check(c336 and 0 <= float(c336.group(1)) < 0.02,
      'driving, the view is drawn from the eye of the car as drawn (no lag): %s' % (c336 and mod(336, 'sb cam')))
rec = mod(360, 'sb recover')
check(rec and rec.endswith(' 0 blocked') and float(re.search(r'up ([-\d.]+)', rec).group(1)) > 0.9, 'recover: %s' % rec)
shots = re.findall(r'render_run: saved (\S+)', log)
check(len(shots) >= 9, '%d frames saved' % len(shots))
print('rh_repair: %d check(s) failed' % fails if fails else 'rh_repair: all checks passed')
sys.exit(1 if fails else 0)
