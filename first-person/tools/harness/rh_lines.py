"""Mod lines and images in the real x86_64 engine with the shim (make render-test): a spawn mod
(make_line_mod.py) draws, every tick, a red band of DrawLine above the ground, a green band of
DrawLine under it and a blue band of DebugLine under it, and in draw() an image from its own ZIP;
a second script calls a Teardown function the game lacks. The frame with lines (60) and without
(70, "nolines"): red and blue appear, green stays hidden by the ground (depth test), the magenta
image is on both, and the missing function is a plain script error, not a crash.
  rh_lines.py <render_run> <shim.so> <assets> <out-dir>"""
import math
import os
import re
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
shim, assets, out = os.path.abspath(shim), os.path.abspath(assets), os.path.abspath(out)
os.makedirs(out, exist_ok=True)
rr = os.path.abspath(render_run)
files = '/data/data/' + rr + '/files'  # the shim's files dir (appFile reads the process name)
os.makedirs(files, exist_ok=True)
subprocess.run(['rm', '-rf', files + '/spawnmods'])
modzip = os.path.join(out, 'line-test.zip')
subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'make_line_mod.py'), modzip], check=True)
env = dict(os.environ)
env['EGL_PLATFORM'] = 'surfaceless'
env['RH_FREECAM'] = '1'


def run(script_text, n, shots=()):
    path = os.path.join(out, 'script.txt')
    open(path, 'w').write(script_text)
    env['RH_MOD_SCRIPT'] = path
    logpath = os.path.join(out, 'run.log')
    with open(logpath, 'w') as lf:
        p = subprocess.run([rr, shim, assets, out, str(n), '480', '270', 'mission:test', ''] + [str(s) for s in shots], env=env, cwd=out,
                           stdout=lf, stderr=subprocess.STDOUT, timeout=1200)
    return p.returncode, open(logpath).read()




# where the rendering camera stands and looks (the player does not move in these runs)
rc, log = run('28 player\n', 30)
m = re.search(r'cam ([-\d.]+) ([-\d.]+) ([-\d.]+) .* fwd ([-\d.]+) ([-\d.]+) ([-\d.]+)', log)
if not m:
    print(log[-3000:])
    sys.exit('rh_lines: no camera')
cx, cy, cz, fx, fy, fz = map(float, m.groups())
h = math.hypot(fx, fz) or 1.0
# the test block (2 m) floats 5 m ahead at eye height; its bottom centre is placed
bx, by, bz = cx + 5.0 * fx / h, cy - 1.0, cz + 5.0 * fz / h
steps = [
    (30, 'install ' + modzip),
    (32, 'place line-test:MOD/lines.xml %.2f %.2f %.2f' % (bx, by, bz)),
    (34, 'state'),
    # no "look": that only changes what scripts see; the bands follow the rendering camera
    (60, 'lines'), (61, 'nolines'), (71, 'nolines 0'), (72, 'state'),
]
rc, log = run(''.join('%d %s\n' % s for s in steps), 75, (60, 70))
modlines = [l for l in log.splitlines() if l.startswith('mod ')]
for l in modlines:
    print(l)
fails = 0


def check(ok, what):
    global fails
    print('%-78s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def line(frame, start):
    for l in modlines:
        if l.startswith('mod %d: %s' % (frame, start)):
            return l
    return ''


def pixels(frame):
    try:
        parts = open(os.path.join(out, 'frame%04d.ppm' % frame), 'rb').read().split(b'\n', 3)
    except OSError:
        return []
    d = parts[3] if len(parts) == 4 and parts[0] == b'P6' else b''
    return [(d[i], d[i + 1], d[i + 2]) for i in range(0, len(d) - 2, 3)]


def count(px, kind):
    if kind == 'magenta':
        return sum(1 for r, g, b in px if r > 200 and g < 70 and b > 200)
    k = 'rgb'.index(kind)
    return sum(1 for p in px if p[k] > 90 and p[k] > 1.6 * p[(k + 1) % 3] and p[k] > 1.6 * p[(k + 2) % 3])


on, off = pixels(60), pixels(70)
check(rc == 0 and len(on) == 480 * 270 and len(off) == 480 * 270, 'the engine ran with the line test mod (exit %d)' % rc)
check('placed:' in line(32, 'place'), 'the mod was placed (Spawn panel path)')
m = re.search(r'lines queued (\d+) draws (\d+)', line(60, 'lines'))
check(m is not None and int(m.group(1)) == 63 and int(m.group(2)) > 0, 'its 63 lines a tick reach the engine\'s line pass (%s)' % (m and m.group(0)))
red, green, blue = (count(on, k) - count(off, k) for k in 'rgb')
check(red > 150, 'DrawLine in the open is drawn: %d more red pixels' % red)
check(blue > 80, 'DebugLine under the ground is drawn on top: %d more blue pixels' % blue)
check(abs(green) < 20, 'DrawLine under the ground is hidden by it (depth test): %d more green pixels' % green)
mag = count(on, 'magenta'), count(off, 'magenta')
check(min(mag) > 200, 'draw()\'s UiImage("MOD/swatch.png") comes from the mod ZIP: %d / %d magenta pixels' % mag)
check("SetShapeEmissiveScale() is not in this game's mod API yet" in line(72, 'state'), 'a missing Teardown function is a plain script error: %s' % line(72, 'state')[8:])
print('mod lines: DrawLine, DebugLine and mod images' if not fails else '%d mod line checks failed' % fails)
sys.exit(1 if fails else 0)
