"""A large BeamNG map (Pepper Valley, Johnson Valley's desert: tools/beam_level.py) in the real x86_64
engine through the shim, from its own default spawn: the map loaded and drawn into the G-buffer at
each draw distance (250 m to 2 km, every instance tested through the cell grid), the player standing
on its terrain, a forest rock solid through its shape's collision mesh (SCL1) to the engine's rays, a
soft-body car settling, driving and braking on it, and the mesh renderer (Graphics VeryLow) drawing it.
Frames go to <out-dir>/*/ as PPM (and PNG when Pillow is there).
  rh_beammap_big.py <render_run> <shim.so> <assets> <assets at Graphics VeryLow> <out-dir> <mod folder> [car.sbc]
<mod folder>: beam_level.py --mod output; BeamNG levels are not in git, so without it the test is skipped."""
import math
import os
import re
import shutil
import subprocess
import sys
import time

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import bmap_read as BR  # noqa: E402

render_run, shim, assets, assets_mesh, out = sys.argv[1:6]
modfolder = sys.argv[6] if len(sys.argv) > 6 else ''
car = sys.argv[7] if len(sys.argv) > 7 and sys.argv[7] else ''
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')):
    print('large BeamNG map: no converted map mod given, skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets, assets_mesh, modfolder = os.path.abspath(assets), os.path.abspath(assets_mesh), os.path.abspath(modfolder)
mesh = os.path.join(modfolder, 'map', 'level.bmap')
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
carname = ''
if car:
    carname = os.path.splitext(os.path.basename(car))[0]
    shutil.copy(car, os.path.join(files, 'softbody', carname + '.sbc'))

# the map as the game reads it: its spawn, its terrain, a rock near the spawn that collides by shape
m = BR.read(open(mesh, 'rb').read())
sp = m['spawns'][m['default']] if m['spawns'] else ('origin', (0.0, 2.0, 0.0), 0.0)
spos, syaw = [float(v) for v in sp[1]], float(sp[2])
t = m['terrain']


def ter_y(x, z):
    if t is None:
        return None
    fx, fz = (x - t['org'][0]) / t['sq'], (z - t['org'][2]) / t['sq']
    i, j = int(math.floor(fx)), int(math.floor(fz))
    if not (0 <= i < t['n'] - 1 and 0 <= j < t['n'] - 1):
        return None
    h = t['h'].astype(np.float64)
    ax, az = fx - i, fz - j
    v = (h[j, i] * (1 - ax) * (1 - az) + h[j, i + 1] * ax * (1 - az) + h[j + 1, i] * (1 - ax) * az + h[j + 1, i + 1] * ax * az)
    return t['hmin'] + v * t['hscale']


inst = m['instances']
coll = np.nonzero((inst['flags'] & BR.INST_COLLIDE) != 0)[0]
rock = None
if len(coll):
    lo, hi = inst['lo'][coll], inst['hi'][coll]
    c = (lo + hi) * 0.5
    ext = hi - lo
    d = np.hypot(c[:, 0] - spos[0], c[:, 2] - spos[2])
    for k in np.argsort(d)[:4000]:
        if not (1.5 <= ext[k, 0] <= 8 and 1.5 <= ext[k, 2] <= 8 and ext[k, 1] >= 1.0) or d[k] > 400:
            continue
        cy = float(lo[k, 1] + 0.4 * ext[k, 1])
        x0 = float(c[k, 0] - ext[k, 0] / 2 - 4)
        g0, gc = ter_y(x0, float(c[k, 2])), ter_y(float(c[k, 0]), float(c[k, 2]))
        if g0 is None or gc is None or g0 > cy - 0.4 or gc > cy - 0.2:
            continue
        # nothing else colliding between the ray's start and the rock
        near = np.nonzero((np.abs(c[:, 2] - c[k, 2]) < ext[:, 2] / 2 + 0.3) & (c[:, 0] < c[k, 0]) & (hi[:, 0] > x0) & (lo[:, 1] < cy) & (hi[:, 1] > cy))[0]
        if len(near):
            continue
        rock = (float(c[k, 0]), cy, float(c[k, 2]), float(ext[k, 0]), x0, int(coll[k]))
        break


def level_assets(src, tag):
    """The harness assets (linked) with the map mod's scene as level 'beammap'."""
    d = os.path.join(out, 'assets-' + tag)
    shutil.rmtree(d, ignore_errors=True)
    for root, dirs, fs in os.walk(src):
        rel = os.path.relpath(root, src)
        os.makedirs(os.path.join(d, rel), exist_ok=True)
        for f in fs:
            os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(d, rel, f))
    shutil.copy(os.path.join(modfolder, 'map', 'scene.bin'), os.path.join(d, 'bin', 'beammap.bin'))
    return d


def run(tag, adir, lines, frames):
    d = os.path.join(out, tag)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    if os.path.exists(files + '/bmap_view.txt'):
        os.remove(files + '/bmap_view.txt')
    if os.path.exists(files + '/sb_damage.txt'):
        os.remove(files + '/sb_damage.txt')
    shutil.copy(os.path.join(adir, 'options.xml'), d)
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    t0 = time.time()
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([rr, shim, adir, d, str(frames), '640', '360', 'mission:beammap', ''], env=env, cwd=d,
                            stdout=lf, stderr=subprocess.STDOUT, timeout=5400).returncode
    log = open(os.path.join(d, 'run.log'), errors='replace').read()
    try:
        from PIL import Image
        for p in re.findall(r'render_run: saved (\S+)', log):
            if os.path.exists(p):
                Image.open(p).save(os.path.splitext(p)[0] + '.png')
    except ImportError:
        pass
    print('%s: %d frames in %.0f s' % (tag, frames, time.time() - t0))
    return rc, log


fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(log, frame, start):
    for line in log.splitlines():
        if line.startswith('mod +%d: %s' % (frame, start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


def nums(s, key, n):
    mm = re.search(key + ' ' + ' '.join([r'([-\d.]+)'] * n), s)
    return [float(v) for v in mm.groups()] if mm else None


def stat(log, frame):
    s = mod(log, frame, 'bmap stat')
    mm = re.search(r'map (\S+) gen (\d+) inst (\d+) tris (\d+) draws (\d+) chunks (\d+) tertris (\d+) upload ([\d.]+) dist ([\d.]+) detail ([\d.]+) gpu (\d) err (.*)', s)
    if not mm:
        return None
    g = mm.groups()
    return dict(inst=int(g[2]), tris=int(g[3]), draws=int(g[4]), chunks=int(g[5]), tertris=int(g[6]), upload=float(g[7]), dist=float(g[8]), gpu=int(g[10]), err=g[11])


def carstat(log, frame):
    s = mod(log, frame, 'sb stat 0')
    mm = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h', s)
    return [float(v) for v in mm.groups()] if mm else None


print('spawn %s at %.1f %.1f %.1f, yaw %.2f; rock for the ray: %s' % (sp[0], spos[0], spos[1], spos[2], syaw, rock and 'instance %d at %.1f %.1f %.1f, %.1f m wide' % (
    rock[5], rock[0], rock[1], rock[2], rock[3])))
heading = math.degrees(math.atan2(-math.sin(syaw), -math.cos(syaw))) % 360  # the spawn's forward, as sky view takes it
lines = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+5 sky view %.1f -3' % heading,
         '+40 bmap stat', '+40 player', '+41 shot',
         '+42 bmap view 250 1', '+45 bmap stat', '+46 shot',
         '+47 bmap view 500 1', '+50 bmap stat',
         '+51 bmap view 2000 1', '+54 bmap stat', '+55 shot',
         '+56 bmap view 1000 1', '+59 bmap stat', '+60 player']
if rock:
    lines += ['+61 bmap ray %.3f %.3f %.3f 1 0 0 %.1f' % (rock[4], rock[1], rock[2], rock[0] - rock[4] + 1)]
end = 64
if carname:
    lines += ['+70 sb spawn %s' % carname, '+150 sb stat 0', '+151 shot', '+152 sb drive 1 0 0', '+242 sb stat 0', '+243 shot',
              '+244 sb drive 0 0 1', '+290 sb stat 0']
    end = 300
rc, log = run('deferred', level_assets(assets, 'fp'), lines + ['+%d end' % end], end + 10)
check(rc == 0 and 'mod: level running' in log, "deferred: the map mod's scene runs as a level (rc %d)" % rc)
check(mod(log, 2, 'bmap load').startswith('loaded'), 'the map loads: %s' % mod(log, 2, 'bmap load')[:80])
s0 = stat(log, 40)
check(s0 is not None and s0['gpu'] == 1 and s0['inst'] > 0 and s0['chunks'] > 0 and s0['err'] == '-',
      'drawn into the G-buffer at 1 km: %s' % (s0 and '%d instances, %d triangles, %d draws, %d terrain chunks, uploaded in %.0f ms' % (
          s0['inst'], s0['tris'], s0['draws'], s0['chunks'], s0['upload'])))
p40, p60 = nums(mod(log, 40, 'player'), 'feet', 3), nums(mod(log, 60, 'player'), 'feet', 3)
g60 = ter_y(p60[0], p60[2]) if p60 else None
check(p40 is not None and p60 is not None and g60 is not None and abs(p40[1] - p60[1]) < 0.05 and abs(p60[1] - g60) < 0.4,
      'the player stands on the terrain at the spawn: feet %s, then %s, terrain %s' % (p40 and '%.2f' % p40[1], p60 and '%.2f' % p60[1], g60 and '%.2f' % g60))
by = [(d, stat(log, f)) for d, f in ((250, 45), (500, 50), (1000, 59), (2000, 54))]
for d, s in by:
    if s:
        print('   %4d m: %7d instances, %9d triangles, %5d draws, %4d terrain chunks (%d triangles)' % (d, s['inst'], s['tris'], s['draws'], s['chunks'], s['tertris']))
ok = all(s for _, s in by) and all(by[i][1]['inst'] <= by[i + 1][1]['inst'] for i in range(3)) and by[0][1]['inst'] < by[3][1]['inst']
check(ok, 'each longer draw distance draws more instances (250 m %s, 2 km %s)' % (by[0][1] and by[0][1]['inst'], by[3][1] and by[3][1]['inst']))
if rock:
    hit = mod(log, 61, 'bmap ray')
    try:
        hv = float(hit)
    except ValueError:
        hv = -1
    near_face = rock[0] - rock[3] / 2 - rock[4]
    check(0 < hv <= rock[0] - rock[4] and hv >= near_face - 0.3,
          'a rock of the forest is solid to the engine\'s rays through its shape: hit at %.2f m (its box from %.2f m, centre %.2f m)' % (hv, near_face, rock[0] - rock[4]))
if carname:
    c150, c242, c290 = carstat(log, 150), carstat(log, 242), carstat(log, 290)
    g150 = ter_y(c150[0], c150[2]) if c150 else None
    check(c150 is not None and g150 is not None and -0.5 < c150[1] - g150 < 2.0 and abs(c150[4]) < 3,
          'the soft-body car settles on the map: origin %s m over the terrain, %s km/h' % (c150 and g150 and '%.2f' % (c150[1] - g150), c150 and c150[4]))
    moved = math.hypot(c242[0] - c150[0], c242[2] - c150[2]) if c150 and c242 else 0
    g242 = ter_y(c242[0], c242[2]) if c242 else None
    check(moved > 5 and g242 is not None and c242[1] - g242 > -0.5, 'it drives on it: %.1f m in 3 s, origin %s m over the terrain' % (
        moved, g242 and c242 and '%.2f' % (c242[1] - g242)))
    check(c290 is not None and abs(c290[4]) < 3, 'and brakes: %s km/h' % (c290 and c290[4]))
rc, log = run('verylow', level_assets(assets_mesh, 'q0'), ['+2 bmap load ' + mesh, '+5 sky view %.1f -3' % heading, '+40 bmap stat', '+41 shot', '+50 end'], 60)
s1 = stat(log, 40)
check(rc == 0 and s1 is not None and s1['gpu'] == 1 and s1['inst'] > 0, 'Graphics VeryLow: drawn forward, %s instances' % (s1 and s1['inst']))
print('rh_beammap_big: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
