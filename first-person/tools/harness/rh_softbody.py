"""A BeamNG soft-body car (native/softbody.h, softbody_glue.h) in the real x86_64 engine through the
shim (render_run RH_MOD_SCRIPT, the "sb ..." harness commands): it is listed, refused where the level
would be inside it, spawned in front of the player and on a clear street, settles undamaged, drives,
brakes, steers, and is dented (not blown apart) by a blast; then a short run on the mesh renderer.
  rh_softbody.py <render_run> <shim.so> <assets> <assets at Graphics VeryLow> <out-dir> [car.sbc]
<car.sbc>: tools/beam_convert.py output (BeamNG's data is not in git; no car: skipped). The test
level's street at x 19.8-22.2, z -23..7 is clear ground; x 20, z -18 has clutter under a car."""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, assets_mesh, out = sys.argv[1:6]
car = sys.argv[6] if len(sys.argv) > 6 and sys.argv[6] else ''
if not car:
    print('soft-body car: no .sbc given (SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets, assets_mesh = os.path.abspath(assets), os.path.abspath(assets_mesh)
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'  # the shim's files dir (appFile reads the process name)
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))

# Frames count from the level's first physics step (render_run's "+<n>" lines): frame 2 on the voxel
# renderer, but about frame 110 on the mesh renderer, past the fixed frame-60 spawn this test used to
# make there. The numbers below are the frames the script was written for; rel(f) runs frame f as
# f - 15 frames after the level's first step.
LEVEL = 15


def rel(frame):
    return '+%d' % (frame - LEVEL)


def lines(steps, shots, end):
    return [rel(f) + ' ' + c for f, c in steps] + [rel(f) + ' shot' for f in shots] + [rel(end) + ' end']


script = lines([
    (20, 'tp 19 1.6 -26'),
    (22, 'sb stat'),
    (24, 'sb spawn %s 20 1.6 -18 3.14159' % name),    # clutter under it: refused
    (25, 'sb spawn %s 21 1.6 -20 3.14159' % name),    # the clear street: car 0, facing +z
    (27, 'tp -12 1.6 -8'),
    (29, 'sb spawn %s' % name),                       # in front of the player: car 1
    (75, 'sb stat 0'), (75, 'sb stat 1'),
    (76, 'tp 19 1.6 -26'),
    (77, 'sb enter'),
    (78, 'sb drive 1 0 0'),
    (126, 'sb stat 0'),
    (127, 'sb drive 0 0 1'),
    (157, 'sb stat 0'),
    (158, 'sb drive 0.5 1 0'),  # full lock from a standstill, 1.5 s
    (203, 'sb stat 0'),
    (204, 'sb drive 0 0 1'),
    (210, 'sb stat 1'),
    (211, 'sb boomat 1 0 0.6 2.6 1.0'),
    (250, 'sb stat 1'),
], [75, 110, 150, 200, 250], 251)


def run(tag, assets_dir, lines):
    d = os.path.join(out, tag)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    shutil.copy(os.path.join(assets_dir, 'options.xml'), d)  # the engine reads its options from the out-dir
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    # the script's "end" stops the run; 700 frames only if the level never loads
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([rr, shim, assets_dir, d, '700', '640', '360', 'mission:test', ''], env=env, cwd=d,
                            stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
    log = open(os.path.join(d, 'run.log')).read()
    return rc, log


fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(log, frame, start):
    for line in log.splitlines():
        if line.startswith('mod %s: %s' % (rel(frame), start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


def shots_saved(log, tag, n):
    saved = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
    check(log.count(' shot -> saved') == n and len(saved) == n, '%s: %d of %d frames saved' % (tag, len(saved), n))


def stat(log, frame, i):
    s = mod(log, frame, 'sb stat %d' % i)
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h .* bent (\d+) broken (\d+) plastic ([\d.]+) m'
                  r'.* drawn (\d+) tris (\d+)', s)
    if not m:
        return None
    x, y, z, hd, v, bent, broken, plastic, drawn, tris = m.groups()
    return dict(x=float(x), y=float(y), z=float(z), heading=float(hd), speed=float(v), bent=int(bent), broken=int(broken), plastic=float(plastic),
                drawn=int(drawn), tris=int(tris))


rc, log = run('voxel', assets, script)
for line in log.splitlines():
    if line.startswith('mod ') or 'soft-body' in line:
        print('  ' + line[:200])
check(rc == 0, 'the engine ran (exit %d)' % rc)
check('soft-body cars: 1 in the catalog' in log, 'the car from files/softbody is in the catalog')
check('blocked' in mod(log, 24, 'sb spawn'), 'refused where the level would be inside it: %s' % mod(log, 24, 'sb spawn'))
check('slot 0' in mod(log, 25, 'sb spawn'), 'spawned on the clear street: %s' % mod(log, 25, 'sb spawn'))
check('queued' in mod(log, 29, 'sb spawn'), 'a spawn in front of the player is queued: %s' % mod(log, 29, 'sb spawn'))
s0, s1 = stat(log, 75, 0), stat(log, 75, 1)
check(s1 is not None, 'and appears there')
for i, s in ((0, s0), (1, s1)):
    check(s is not None and abs(s['speed']) < 0.5 and s['bent'] == 0 and s['broken'] == 0,
          'car %d settles on its wheels undamaged: %s' % (i, s and '%.1f km/h, %d bent, %d broken' % (s['speed'], s['bent'], s['broken'])))
check(s0 is not None and s0['drawn'] >= 1 and s0['tris'] > 1000, 'drawn as its BeamNG mesh in the G-buffer: %s' % (s0 and '%d cars, %d triangles' % (s0['drawn'], s0['tris'])))
check(mod(log, 77, 'sb enter') == 'enter: 0', 'the player gets in (chase camera)')
d1 = stat(log, 126, 0)
check(d1 is not None and d1['speed'] > 15 and abs(d1['heading']) < 5 and d1['z'] > s0['z'] + 2,
      'full throttle 1.6 s: %s' % (d1 and '%.1f km/h, heading %.1f, %.1f m on' % (d1['speed'], d1['heading'], d1['z'] - s0['z'])))
check(d1 is not None and d1['bent'] == 0, 'driving bends nothing: %s' % (d1 and d1['bent']))
b1 = stat(log, 157, 0)
check(b1 is not None and abs(b1['speed']) < 1.0, 'brakes to a stop in 1 s: %s' % (b1 and '%.1f km/h' % b1['speed']))
t1 = stat(log, 203, 0)
check(t1 is not None and abs(t1['heading'] - b1['heading']) > 15, 'steers: %s' % (t1 and 'heading %.1f -> %.1f' % (b1['heading'], t1['heading'])))
e0, e1 = stat(log, 210, 1), stat(log, 250, 1)
check(e1 is not None, 'a blast beside car 1 does not blow it apart numerically')
check(e0 is not None and e1 is not None and (e1['plastic'] > e0['plastic'] or abs(e1['x'] - e0['x']) + abs(e1['z'] - e0['z']) > 0.3),
      'the blast dents or moves it: %s' % (e1 and e0 and 'plastic %.2f -> %.2f m, moved %.2f m' % (e0['plastic'], e1['plastic'], abs(e1['x'] - e0['x']) + abs(e1['z'] - e0['z']))))
shots_saved(log, 'voxel renderer', 5)

# the mesh renderer (Graphics VeryLow): spawned and dented pieces rebuilt by Es2Scene::buildShape; a second
# car on top of the first is refused
rc, log = run('mesh', assets_mesh, lines([(20, 'tp 19 1.6 -26'), (25, 'sb spawn %s 21 1.6 -20 3.14159' % name), (26, 'sb spawn %s 21 1.6 -20 3.14159' % name),
                                          (40, 'sb enter'),  # the chase camera: the car on screen
                                          (65, 'sb stat 0'), (66, 'sb boomat 0 0 0.6 2.6 1.0'), (105, 'sb stat 0')], [65, 105], 106))
check(rc == 0 and 'mesh renderer (ES2 path) 1' in log, 'mesh renderer run (exit %d)' % rc)
m0, m1 = stat(log, 65, 0), stat(log, 105, 0)
check('slot 0' in mod(log, 25, 'sb spawn'), 'spawned there: %s' % mod(log, 25, 'sb spawn'))
check('blocked' in mod(log, 26, 'sb spawn'), 'no second car on top of the first: %s' % mod(log, 26, 'sb spawn'))
check(m0 is not None and m1 is not None and m0['bent'] == 0, 'the car settles and survives a blast there: %s' % (m1 and '%.2f m bent' % m1['plastic']))
check(m0 is not None and m0['drawn'] >= 1 and m0['tris'] > 1000, 'drawn forward with the mesh renderer\'s light: %s' % (m0 and '%d cars, %d triangles' % (m0['drawn'], m0['tris'])))
shots_saved(log, 'mesh renderer', 2)
shutil.rmtree(files + '/softbody', ignore_errors=True)  # other harness runs see no Soft-body car category
print('soft-body car: in the engine' if not fails else '%d soft-body car checks failed' % fails)
sys.exit(1 if fails else 0)
