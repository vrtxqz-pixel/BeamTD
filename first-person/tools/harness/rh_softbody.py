"""A BeamNG soft-body car (native/softbody.h, softbody_glue.h) in the real x86_64 engine through the
shim (render_run RH_MOD_SCRIPT, the "sb ..." harness commands): it is listed, refused where the level
would be inside it, spawned in front of the player and on a clear street, settles undamaged, drives,
brakes, steers (at full lock 0.27 s after the button), and is dented (not blown apart) by a blast;
then the collisions (v74): the player walks into a parked car and stops, a car driven into the
standing player shoves them, one car into another at about 30 km/h, and one into a wall on full
throttle stays on the ground and backs away; then a short run on the mesh renderer.
  rh_softbody.py <render_run> <shim.so> <assets> <assets at Graphics VeryLow> <out-dir> [car.sbc]
<car.sbc>: tools/beam_convert.py output (BeamNG's data is not in git; no car: skipped). The test
level's street at x 19.8-22.2, z -27..11 is clear ground (x 20, z -18 has clutter under a car); the
open ground west of x 28.5 at z -37 faces a wall (z -41.5..-31.5) with a 35 cm kerb at its foot."""
import math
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
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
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
    (92, 'sb audio 20'), (124, 'sb audio 20'),       # the engine as heard while it pulls away (v77)
    (100, 'shake'), (125, 'shake'), (165, 'shake'),  # the view in the car (v82: no shake)
    (126, 'sb stat 0'),
    (127, 'sb drive 0 0 1'),
    (157, 'sb stat 0'),
    (158, 'sb drive 0.5 1 0'),  # full lock from a standstill, 1.5 s
    (166, 'sb stat 0'),         # 0.27 s on: the steering is at full lock (v73 took 0.8 s)
    (203, 'sb stat 0'),
    (204, 'sb drive 0 0 1'),
    (210, 'sb stat 1'),
    (211, 'sb boomat 1 0 0.6 2.6 1.0'),
    (250, 'sb stat 1'),
], [75, 110, 150, 200, 250], 251)


def run(tag, assets_dir, lines):
    if os.environ.get('RH_SB_THREAD'):  # RH_SB_THREAD=0: the cars' step inline (v89's worker thread off)
        lines = ['+1 sb thread %s' % os.environ['RH_SB_THREAD']] + lines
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
    r = dict(x=float(x), y=float(y), z=float(z), heading=float(hd), speed=float(v), bent=int(bent), broken=int(broken), plastic=float(plastic),
             drawn=int(drawn), tris=int(tris))
    # v74: the steering command, car-to-car contacts so far, the node box
    m = re.search(r'steer ([-\d.]+) carhits (\d+) box ' + ' '.join(['([-\\d.]+)'] * 6), s)
    if m:
        r.update(steer=float(m.group(1)), carhits=int(m.group(2)), lo=[float(v) for v in m.groups()[2:5]], hi=[float(v) for v in m.groups()[5:8]])
    return r


def player(log, frame):
    m = re.search(r'feet ([-\d.]+) ([-\d.]+) ([-\d.]+)', mod(log, frame, 'player'))
    return [float(v) for v in m.groups()] if m else None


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
# v82: the walking sway followed the car's speed and crashes kicked the view; in a car nothing shakes it
sh = [mod(log, f, 'shake') for f in (100, 125, 165)]
check(all('driving 1' in s and 'idle 1' in s for s in sh), 'no camera shake in the car, pulling away and at full lock: %s' % ' | '.join(sh))
# v77: the engine heard rising as it pulls away, not held at the rev limiter by a spinning front wheel
h0, h1 = (re.search(r'engine0 on [\d.]+ rpm (\d+)', mod(log, f, 'sb audio')) for f in (92, 124))
m = re.search(r'rpm (\d+)', mod(log, 126, 'sb stat 0'))
if h0 and h1 and m:
    check(int(h0.group(1)) < int(h1.group(1)) < 4500, 'pulling away at full throttle the engine is heard rising: %s -> %s rpm (the physics: %s rpm)' % (
        h0.group(1), h1.group(1), m.group(1)))
else:
    check(False, 'the heard rpm is reported: %s / %s' % (mod(log, 92, 'sb audio')[:80], mod(log, 124, 'sb audio')[:80]))
b1 = stat(log, 157, 0)
check(b1 is not None and abs(b1['speed']) < 1.0, 'brakes to a stop in 1 s: %s' % (b1 and '%.1f km/h' % b1['speed']))
t1 = stat(log, 203, 0)
check(t1 is not None and abs(t1['heading'] - b1['heading']) > 15, 'steers: %s' % (t1 and 'heading %.1f -> %.1f' % (b1['heading'], t1['heading'])))
q1 = stat(log, 166, 0)
check(q1 is not None and q1.get('steer', 0) > 0.85, 'at full lock 0.27 s after the button: %s' % (q1 and 'steering %.2f' % q1.get('steer', 0)))
e0, e1 = stat(log, 210, 1), stat(log, 250, 1)
check(e1 is not None, 'a blast beside car 1 does not blow it apart numerically')
check(e0 is not None and e1 is not None and (e1['plastic'] > e0['plastic'] or abs(e1['x'] - e0['x']) + abs(e1['z'] - e0['z']) > 0.3),
      'the blast dents or moves it: %s' % (e1 and e0 and 'plastic %.2f -> %.2f m, moved %.2f m' % (e0['plastic'], e1['plastic'], abs(e1['x'] - e0['x']) + abs(e1['z'] - e0['z']))))
shots_saved(log, 'voxel renderer', 5)

# v74 collisions. Car 1 parked 18 m ahead of car 0 in the street; car 2 on the open ground west of the
# wall at x 28.5 (z -41.5..-31.5, a 35 cm kerb in front of it), facing it 8 m away. The player walks
# into car 1 and stops at it; car 0 drives into the standing player and shoves them along, then into
# car 1 at about 30 km/h; car 2 hits the wall on full throttle, is held there 3 s, then backs away.
collide = lines([
    (20, 'tp 19 1.6 -26'),
    (25, 'sb spawn %s 21 1.6 -20 3.14159' % name),     # car 0, facing +z
    (26, 'sb spawn %s 21 1.6 -2 3.14159' % name),      # car 1
    (27, 'sb spawn %s 18 1.6 -36.5 -1.5708' % name),   # car 2, facing +x
    (60, 'sb stat 0'), (60, 'sb stat 1'), (60, 'sb stat 2'),
    # 2 s at a walk (9 m) from 6 m behind car 1: without collisions the player ends up inside it
    (61, 'tp 21 1.6 -10'), (62, 'sb face 21 0'), (63, 'player'), (64, 'touch 0 1 0 0'),
    (124, 'player'), (124, 'touch 0 0 0 0'), (124, 'sb stat 1'),
    (125, 'tp 21 1.6 -14.5'), (125, 'sb face 21 -20'), (126, 'player'), (127, 'sb drive 0.5 0 0'),
] + [(f, c) for f in range(170, 206, 5) for c in ('player', 'sb stat 0')] + [
    (206, 'tp 18.5 1.6 -9'), (206, 'sb face 21 -4'), (207, 'sb drive 1 0 0'),
] + [(f, 'sb stat %d' % i) for f in range(212, 272, 2) for i in (0, 1)] + [
    (272, 'sb drive 0 0 1'),
    (300, 'sb stat 0'), (300, 'sb stat 1'),
    (301, 'tp 15 1.6 -30'), (301, 'sb face 27 -36.5'), (302, 'sb drive 1 0 0 2'),
] + [(f, 'sb stat 2') for f in range(310, 460, 10)] + [
    (460, 'sb drive 0 0 1 2'), (490, 'sb stat 2'), (491, 'sb drive -1 0 0 2'), (550, 'sb stat 2'),
] + [(f, 'sb audio 333 %s/wall%03d.wav' % (os.path.join(out, 'collide'), f)) for f in range(310, 460, 10)], [124, 200, 250, 360, 550], 551)
rc, log = run('collide', assets, collide)
for line in log.splitlines():
    if (line.startswith('mod ') and ' sb stat ' not in line) or 'soft-body' in line:
        print('  ' + line[:200])
check(rc == 0, 'collisions: the engine ran (exit %d)' % rc)
check(all('slot %d' % i in mod(log, 25 + i, 'sb spawn') for i in range(3)), 'three cars spawned: %s' % ' / '.join(mod(log, 25 + i, 'sb spawn')[:40] for i in range(3)))
c0, c1, c2 = stat(log, 60, 0), stat(log, 60, 1), stat(log, 60, 2)
check(all(s is not None and abs(s['speed']) < 0.5 and s['bent'] == 0 for s in (c0, c1, c2)), 'all three settle undamaged')
# the player against a parked car
p0, p1, s1 = player(log, 63), player(log, 124), stat(log, 124, 1)
check(p0 is not None and p1 is not None and s1 is not None and p1[2] > p0[2] + 3 and p1[2] < s1['lo'][2] - 0.05,
      'the player walks up to the parked car and stops at its back: %s' % (p1 and s1 and p0 and 'feet z %.2f -> %.2f, the car\'s back %.2f' % (p0[2], p1[2], s1['lo'][2])))
q0 = player(log, 126)
push = [(player(log, f), stat(log, f, 0)) for f in range(170, 206, 5)]
push = [(p, s) for p, s in push if p and s and 'lo' in s]


def inside(p, s):  # the feet within the car's node box, 15 cm in from its sides
    return s['lo'][0] + 0.15 < p[0] < s['hi'][0] - 0.15 and s['lo'][2] + 0.15 < p[2] < s['hi'][2] - 0.15


q1 = push[-1][0] if push else None
moved = math.hypot(q1[0] - q0[0], q1[2] - q0[2]) if q0 and q1 else 0
check(len(push) == 8 and moved > 0.5 and not any(inside(p, s) for p, s in push) and max(abs(p[1] - q0[1]) for p, _ in push) < 0.2,
      'a car driven into the standing player shoves them, on the ground and never inside it: %s' %
      (q1 and q0 and 'feet %.2f %.2f %.2f -> %.2f %.2f %.2f (%.2f m), %d of 8 samples, %d inside' %
       (q0[0], q0[1], q0[2], q1[0], q1[1], q1[2], moved, len(push), sum(inside(p, s) for p, s in push))))
# car 0 into car 1
pairs = [(stat(log, f, 0), stat(log, f, 1)) for f in range(212, 272, 2)]
pairs = [(a, b) for a, b in pairs if a and b and 'lo' in a and 'lo' in b]
e0, e1 = stat(log, 300, 0), stat(log, 300, 1)
length = c0['hi'][2] - c0['lo'][2] if c0 and 'hi' in c0 else 4.0
closest = min((b['z'] - a['z'] for a, b in pairs), default=0)
overlap = max((a['hi'][2] - b['lo'][2] for a, b in pairs), default=9)
fastest = max((a['speed'] for a, _ in pairs), default=0)
hits = max((a['carhits'] + b['carhits'] for a, b in pairs), default=0)
check(len(pairs) == 30 and e0 is not None and e1 is not None, 'both cars there through the crash and after (%d of 30 samples)' % len(pairs))
check(fastest > 20 and hits > 0, 'car 0 hits car 1: %.1f km/h, %d contacts' % (fastest, hits))
check(closest > 0.6 * length and overlap < 0.5, 'neither passes through the other: centres %.2f m apart at closest (car %.2f m long), deepest overlap %.2f m' % (closest, length, overlap))
check(e1 is not None and c1 is not None and e1['z'] - c1['z'] > 0.5, 'the parked car is shoved on: %s' % (e1 and c1 and '%.2f m' % (e1['z'] - c1['z'])))
# car 2 into the wall
w = [stat(log, f, 2) for f in range(310, 460, 10)]
w = [s for s in w if s and 'lo' in s]
r0, r1 = stat(log, 490, 2), stat(log, 550, 2)
low = min((s['lo'][1] for s in w), default=-9)
front = max((s['hi'][0] for s in w), default=99)
check(len(w) == 15 and max(s['speed'] for s in w) > 15, 'car 2 drives at the wall: %s' % ('%.1f km/h at most' % max(s['speed'] for s in w) if w else 'no stats'))
check(w and w[-1]['plastic'] > 0.5 and front < 29.0, 'it crashes into the wall and stops at it: %s' % (w and 'plastic %.2f m, front at x %.2f (face 28.5)' % (w[-1]['plastic'], front)))
check(low > 1.45 and r0 is not None, 'held on full throttle against it 3 s, it stays on the ground: lowest node %.2f (ground 1.60)' % low)
check(r0 is not None and r1 is not None and r0['x'] - r1['x'] > 1.0, 'then it backs away: %s' % (r0 and r1 and '%.2f m' % (r0['x'] - r1['x'])))
shots_saved(log, 'collisions', 5)
# sounds through the wall crash (sb audio: the mix rendered every 10 frames, 333 ms each, as it plays)
aud = [(f, mod(log, f, 'sb audio')) for f in range(310, 460, 10)]
aud = [(f, a, re.search(r'rms (\d+) (\d+) peak (\d+).*voices (\d+), engine0 on ([\d.]+) rpm (\d+) load ([\d.]+) bands (\d+)', a)) for f, a in aud]
eng = [m for f, a, m in aud if m]
if eng and 'samples 0 ' not in aud[0][1]:  # a car converted with --audio
    crash = [(f, m) for f, a, m in aud if m and int(m.group(4)) > 0]
    check(len(eng) == 15 and all(int(m.group(8)) > 0 for m in eng), 'car 2\'s engine runs while the autopilot drives it: %s' % (eng and '%d bands, rpm %s' % (
        int(eng[0].group(8)), ' '.join(m.group(6) for m in eng[:6]))))
    check(crash and max(int(m.group(3)) for f, m in crash) > 2000, 'the crash is heard (BeamNG\'s impacts): %s' % (
        ', '.join('frame %d: %s voices, peak %s' % (f, m.group(4), m.group(3)) for f, m in crash[:4]) or 'no one-shots'))
    try:
        import wave
        with wave.open(os.path.join(out, 'collide', 'wall-crash.wav'), 'wb') as wo:
            wo.setnchannels(2), wo.setsampwidth(2), wo.setframerate(44100)
            for f in range(310, 460, 10):
                with wave.open(os.path.join(out, 'collide', 'wall%03d.wav' % f), 'rb') as wi:
                    wo.writeframes(wi.readframes(wi.getnframes()))
    except Exception as e:  # evidence only
        print('wall-crash.wav: %s' % e)

# windows (v76): BeamNG's glass seen through, then a windshield cracked and the door windows shattered by
# their deform groups ("sb break": as if their beams had gone), with BeamNG's glass sounds; the engine
# started by BeamNG's starter and heard while the autopilot drives
glass = lines([
    (20, 'tp 19.3 1.6 -16.2'),                         # the street at its front left (x 17.8 is inside a house)
    (25, 'sb spawn %s 21 1.6 -20 3.14159' % name),     # car 0, facing +z: its windshield and left door window to the camera
    (40, 'sb face 21 -20'), (41, 'sb glass 0'), (42, 'sb audio 300'),
    (70, 'sb audio 300'),                              # every sample decoded by now
    (75, 'sb drive 0 0 1'),                            # the autopilot holds it: the engine starts, the camera stays
    (78, 'sb audio 400 %s/starter.wav' % os.path.join(out, 'glass')),
    (110, 'sb drive 0.4 0 0'), (120, 'sb drive 0 0 1'), (122, 'sb stat 0'), (123, 'sb audio 600 %s/engine.wav' % os.path.join(out, 'glass')),
    (140, 'sb break windshield 0'), (141, 'sb glass 0'), (142, 'sb audio 400 %s/windshield.wav' % os.path.join(out, 'glass')),
    (160, 'sb break doorglass 0'), (161, 'sb glass 0'), (162, 'sb audio 400 %s/doorglass.wav' % os.path.join(out, 'glass')),
], [60, 150, 163, 175], 176)
rc, log = run('glass', assets, glass)
check(rc == 0, 'glass and sounds: the engine ran (exit %d)' % rc)
g0 = mod(log, 41, 'sb glass')
check(re.search(r'\d+ groups', g0) and '=1' not in g0, 'every window and lens whole after spawning: %s' % g0[:120])
a0, a1, a2, a3 = (mod(log, f, 'sb audio') for f in (42, 70, 78, 123))
if 'samples 0 ' not in a1:
    rm = lambda a: [int(x) for x in re.search(r'rms (\d+) (\d+)', a).groups()] if re.search(r'rms (\d+) (\d+)', a) else [0, 0]
    check(max(rm(a0)) < 5 and 'failed 0' in a1 and re.search(r'samples (\d+) ready \1 ', a1),
          'parked with the engine off it is silent; its samples decode (%s)' % (re.search(r'samples \d+ ready \d+ failed \d+', a1) or re.search('', '')).group(0))
    check(re.search(r'voices [1-9]', a2) and max(rm(a2)) > 300, 'entering it starts the engine with BeamNG\'s starter: %s' % a2[:90])
    m = re.search(r'engine0 on ([\d.]+) rpm (\d+) load ([\d.]+) bands (\d+)', a3)
    check(m and float(m.group(1)) > 0.9 and int(m.group(4)) > 10 and max(rm(a3)) > 300, 'the engine runs at idle, heard: %s' % a3[:150])
    w1, w2 = mod(log, 142, 'sb audio'), mod(log, 162, 'sb audio')
    check(re.search(r'voices [1-9]', w1) and re.search(r'voices [1-9]', w2), 'a cracked windshield and a shattered window are heard: %s / %s' % (w1[:60], w2[:60]))
g1, g2 = mod(log, 141, 'sb glass'), mod(log, 161, 'sb glass')
check('windshield_break=1' in g1 and re.search(r'doorglass_\w+=1', g2), 'the windshield cracks and the door windows go: %s' % ' '.join(
    t for t in g2.split() if t.endswith('=1')))
check('windshield_break went (cracked)' in log, 'the windshield is cracked, not gone (BeamNG\'s *_windshield_dmg)')
check(re.search(r'doorglass_\w+_break went \(shattered\)', log), 'a door window falls out in shards (BeamNG\'s *_glass_dmg)')
shots_saved(log, 'glass', 4)

# doors (v97): a hard hit leaves a door's latch given way ("sb unlatch": as it does) and throws the door out;
# both swing on their hinges to their straps, drawn with them, their windows whole
rc, log = run('doors', assets, lines([
    (20, 'tp 19.3 1.6 -16.2'),
    (25, 'sb spawn %s 21 1.6 -20 3.14159' % name),     # car 0, facing +z, its front right quarter to the camera
    (40, 'sb face 21 -20'), (41, 'sb stat 0'), (42, 'sb glass 0'),
    (45, 'sb unlatch 0 10'),
    (90, 'sb stat 0'), (91, 'sb glass 0'),
], [44, 52, 90], 92))
check(rc == 0, 'doors: the engine ran (exit %d)' % rc)
d0, d1, u = mod(log, 41, 'sb stat 0'), mod(log, 90, 'sb stat 0'), mod(log, 45, 'sb unlatch')
m0, m1 = re.search(r' doors (\d+)/(\d+)', d0), re.search(r' doors (\d+)/(\d+)', d1)
check(m0 and int(m0.group(1)) == 0 and int(m0.group(2)) >= 2, 'spawned, every door is latched: %s' % (m0 and m0.group(0)))
check(m1 and m1.group(1) == m1.group(2) and int(m1.group(2)) >= 2 and 'door nodes at 10.0' in u,
      'unlatched and thrown out, the doors swing on their hinges: %s (%s)' % (m1 and m1.group(0), u[:70]))
check('=1' not in mod(log, 91, 'sb glass'), 'their windows stay whole: %s' % mod(log, 91, 'sb glass')[:100])
shots_saved(log, 'doors', 3)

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
