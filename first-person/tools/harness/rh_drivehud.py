"""The driving HUD (v84: hud.lua fpDriveHud after the user's reference, the shim's FpDriveControl /
FpDriveInfo) in the real x86_64 engine through the shim, with a BeamNG soft-body car: once in the driver's
seat the HUD gives the shim its controls (steering, pedals, handbrake, horn, START / STOP, camera, lights,
gear + / -, the indicators and hazard on its warning-light bar, recover, photo, map, repair) and the
engine's own buttons (JUMP, CROUCH, >> as GAS, BRAKE, STOP) are gone; then only the HUD's controls drive
the car, pressed through the touch classifier as a finger's would be ("hudpress"): the gas pedal pulls
away, the brake pedal slows it, START / STOP switches the engine off (the gas does nothing then) and on
again, the horn is heard, the left button steers, the camera button moves the chase camera back. A blast
beside its front leaves the damage diagram something to show; then the lights go low and high beam, the
indicator and hazard blink, + / - shift by hand (the automatic leaves the gear alone), recover puts the
dented car back on its wheels with its dents, and repair gives a new one in its place. Frames at the
phone's shape (20:9).
  rh_drivehud.py <render_run> <shim.so> <assets> <out-dir> [car.sbc]
<car.sbc>: tools/beam_convert.py output (not in git; no car: skipped). The car is spawned on the test
level's clear street (x 21, z -20) facing +z, as rh_softbody.py's car 0."""
import math
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
car = sys.argv[5] if len(sys.argv) > 5 and sys.argv[5] else ''
if not car:
    print('driving HUD: no .sbc given (SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out, assets = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out), os.path.abspath(assets)
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))
for p in ('sb_damage.txt',):
    if os.path.exists(os.path.join(files, p)):
        os.remove(os.path.join(files, p))
LEVEL = 15  # frames count from the level's first physics step (as rh_softbody.py)


def rel(frame):
    return '+%d' % (frame - LEVEL)


steps = [
    (25, 'sb spawn %s 21 1.6 -20 3.14159' % name),
    (75, 'sb stat 0'),
    (76, 'tp 19 1.6 -26'), (77, 'sb enter'), (78, 'sb auto off'),
    (84, 'hudctl'), (84, 'overlay'), (84, 'player'), (76, 'sb dmg 0'), (96, 'sb dmg 0'), (124, 'sb dmg 0'), (146, 'sb dmg 0'), (262, 'sb dmg 0'),
    (85, 'hudpress gas 1'),
    (125, 'sb stat 0'),
    (126, 'hudpress gas 0'), (126, 'hudpress brake 1'),
    (146, 'sb stat 0'),
    (147, 'hudpress brake 0'),
    (175, 'sb stat 0'),
    (176, 'hudpress engine 1'), (177, 'hudpress engine 0'),
    (178, 'hudpress gas 1'),
    (200, 'sb stat 0'), (200, 'sb audio 20'),
    (201, 'hudpress gas 0'), (201, 'hudpress horn 1'),
    (206, 'sb audio 20'),
    (207, 'hudpress horn 0'),
    (212, 'sb audio 40'), (216, 'sb audio 20'),
    (213, 'hudpress engine 1'), (214, 'hudpress engine 0'),
    (240, 'hudpress gas 1'), (240, 'hudpress left 1'),
    (262, 'sb stat 0'),
    (263, 'hudpress left 0'), (263, 'hudpress gas 0'), (263, 'hudpress brake 1'),
    (290, 'player'), (290, 'sb stat 0'),
    (291, 'hudpress camera 1'), (292, 'hudpress camera 0'),
    (320, 'player'), (320, 'sb stat 0'),
    (321, 'hudpress brake 0'),
    (322, 'sb boomat 0 -0.7 0.4 -1.9 1.2'),
    (360, 'sb stat 0'), (360, 'sb dmg 0'),
    # v84: lights (low, then high beam), the left indicator, hazard on and off
    (361, 'hudpress lights 1'), (362, 'hudpress lights 0'), (363, 'hudstate'),
    (364, 'hudpress lights 1'), (365, 'hudpress lights 0'), (366, 'hudstate'),
    (367, 'hudpress sigleft 1'), (368, 'hudpress sigleft 0'), (369, 'hudstate'),
    (370, 'hudpress hazard 1'), (371, 'hudpress hazard 0'), (372, 'hudstate'),
    (373, 'hudpress hazard 1'), (374, 'hudpress hazard 0'), (375, 'hudstate'),
    # + twice: third gear by hand, kept while standing (the automatic would go down to first)
    (376, 'sb stat 0'), (377, 'hudpress up 1'), (378, 'hudpress up 0'), (379, 'hudpress up 1'), (380, 'hudpress up 0'),
    (381, 'sb stat 0'), (395, 'sb stat 0'), (396, 'hudpress down 1'), (397, 'hudpress down 0'), (398, 'sb stat 0'),
    # recover: back on its wheels with its dents; repair: a new car where it stood
    (399, 'sb dmg 0'), (400, 'hudpress recover 1'), (401, 'hudpress recover 0'), (402, 'sb stat 0'), (430, 'sb stat 0'), (430, 'sb dmg 0'),
    (431, 'hudpress repair 1'), (432, 'hudpress repair 0'), (460, 'sb stat 0'), (460, 'sb dmg 0'),
]
shots = [110, 255, 359, 368]
end = 462
lines = [rel(f) + ' ' + c for f, c in steps] + [rel(f) + ' shot' for f in shots] + [rel(end) + ' end']
d = os.path.join(out, 'drive')
shutil.rmtree(d, ignore_errors=True)
os.makedirs(d)
shutil.copy(os.path.join(assets, 'options.xml'), d)
open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
with open(os.path.join(d, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, assets, d, '800', '1200', '540', 'mission:test', ''], env=env, cwd=d,
                        stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
log = open(os.path.join(d, 'run.log'), errors='replace').read()
fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(frame, start):
    for line in log.splitlines():
        if line.startswith('mod %s: %s' % (rel(frame), start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


def stat(frame):
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h .* bent (\d+) broken (\d+) plastic ([\d.]+) m',
                  mod(frame, 'sb stat 0'))
    if not m:
        return None
    x, y, z, hd, v, bent, broken, plastic = m.groups()
    r = dict(x=float(x), y=float(y), z=float(z), heading=float(hd), speed=float(v), bent=int(bent), broken=int(broken), plastic=float(plastic))
    m = re.search(r'steer ([-\d.]+)', mod(frame, 'sb stat 0'))
    r['steer'] = float(m.group(1)) if m else 0.0
    return r


def rms(frame):
    m = re.search(r'rms ([\d.]+) ([\d.]+)', mod(frame, 'sb audio 20'))
    return max(float(m.group(1)), float(m.group(2))) if m else -1.0


def cam_dist(frame):
    s = mod(frame, 'player')
    m = re.search(r'cam ([-\d.]+) ([-\d.]+) ([-\d.]+)', s)
    st = stat(frame)
    if not m or not st:
        return -1.0
    return math.hypot(float(m.group(1)) - st['x'], float(m.group(3)) - st['z'])


check(rc == 0, 'the engine ran (exit %d)' % rc)
ctl = dict((k, [float(v) for v in r.split(',')]) for k, r in re.findall(r' (\w+)@([-\d.,]+)', mod(84, 'hudctl')))
check(set(ctl) >= {'left', 'right', 'gas', 'brake', 'handbrake', 'horn', 'engine', 'camera', 'lights', 'up', 'down', 'sigleft',
                   'sigright', 'hazard', 'recover', 'photo', 'map', 'repair'},
      "in the driver's seat the HUD gives the shim its controls: %s" % ' '.join(sorted(ctl)))
inside = all(0 <= r[0] and r[0] + r[2] <= 1200 and 0 <= r[1] and r[1] + r[3] <= 540 for r in ctl.values())
check(inside and ctl.get('left', [2000])[0] < 600 < ctl.get('gas', [0])[0], 'all on screen, the steering left and the pedals right')
ov = mod(84, 'overlay')
check(ov != '' and not any(t in ov for t in ("'GAS", ' GAS', 'BRAKE', 'STOP', "'<", ' <', 'JUMP', 'CROUCH')),
      "the engine's own buttons (GAS / BRAKE / STOP, < >) are gone: %s" % ov)
s0, s1, s2, s3 = stat(75), stat(125), stat(146), stat(175)
check(s0 and s1 and s1['speed'] > 10 and s1['z'] > s0['z'] + 2, 'the gas pedal pulls away: %s' % (s1 and '%.1f km/h, %.1f m on' % (s1['speed'], s1['z'] - s0['z'])))
check(s1 and s2 and s2['speed'] < s1['speed'] - 5, 'the brake pedal slows it: %s' % (s2 and '%.1f -> %.1f km/h' % (s1['speed'], s2['speed'])))
s4 = stat(200)
check(s3 and s4 and s4['speed'] < 3 and abs(s4['z'] - s3['z']) < 1.0,
      'START / STOP switches the engine off: the gas does nothing (%s)' % (s4 and '%.1f km/h, %.2f m' % (s4['speed'], s4['z'] - s3['z'])))
h0, h1, h2 = rms(200), rms(206), rms(216)  # 212 takes the horn's ease out (the harness mixes only when asked)
check(h1 > 500 and h1 > 3 * max(h0, h2, 1), 'the horn is heard while held, and stops: rms %.0f, %.0f, %.0f' % (h0, h1, h2))
s5 = stat(262)
check(s5 and s5['speed'] > 5 and s5['steer'] < -0.5, 'the engine on again, gas and the left button steer it left: %s' % (s5 and '%.1f km/h, steer %.2f' % (s5['speed'], s5['steer'])))
d0, d1 = cam_dist(290), cam_dist(320)
check(d0 > 2 and d1 > d0 * 1.25, 'the camera button moves the chase camera back: %.1f -> %.1f m' % (d0, d1))
s6 = stat(360)
check(s6 and s6['bent'] > 0, 'a blast beside its front dents it (for the damage diagram): %s bent' % (s6 and s6['bent']))


def dmg(frame):
    m = re.search(r'zone ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+) wheel (\d) (\d) (\d) (\d) bent (\d+)', mod(frame, 'sb dmg 0'))
    return ([float(v) for v in m.groups()[:6]], [int(v) for v in m.groups()[6:10]], int(m.group(11))) if m else None


g0, g1 = dmg(124), dmg(360)
check(g0 and max(g0[0]) == 0 and max(g0[1]) == 0, 'the damage diagram is clean after driving and braking: %s' % (g0,))
check(g1 and max(g1[0]) > 0.3, 'and shows where the blast bent it (BeamNG\'s six sections): zones %s' % (g1 and g1[0]))


def hudstate(frame):
    m = re.search(r'lights (\d) signal (\d)', mod(frame, 'hudstate'))
    return (int(m.group(1)), int(m.group(2))) if m else None


hs = [hudstate(f) for f in (363, 366, 369, 372, 375)]
check(hs[0] and hs[1] and hs[0][0] == 1 and hs[1][0] == 2, 'the lights button: low beam, then high beam: %s' % (hs[:2],))
check(hs[2] and hs[3] and hs[4] and hs[2][1] == 1 and hs[3][1] == 3 and hs[4][1] == 0,
      'the bar\'s left arrow and hazard: indicator left, hazard on, off: %s' % (hs[2:],))
g = [stat(f) for f in (376, 381, 395, 398)]
gear = [int(re.search(r'gear (-?\d+)', mod(f, 'sb stat 0')).group(1)) if re.search(r'gear (-?\d+)', mod(f, 'sb stat 0')) else None
        for f in (376, 381, 395, 398)]
want = (gear[0] + 2 if gear[0] >= 1 else 2) if gear[0] is not None else None  # + from R or N selects first
check(gear[1] is not None and gear[1] == want and gear[2] == gear[1] and gear[3] == gear[1] - 1,
      '+ / - shift by hand and the automatic leaves the gear alone: %s' % gear)
r0, r1, r2 = dmg(399), stat(402), dmg(430)
s7 = stat(430)
check(r0 and r2 and r1 and s7 and r2[2] >= r0[2] and s7['y'] > 0 and r1 is not None,
      'recover keeps the car and its dents: %s bent before, %s after' % (r0 and r0[2], r2 and r2[2]))
r3, s8 = dmg(460), stat(460)
check(r3 and s8 and max(r3[0]) == 0 and r3[2] == 0 and abs(s8['x'] - s7['x']) < 3 and abs(s8['z'] - s7['z']) < 3,
      'repair: a new car where it stood: %s' % (r3 and 'zones %s, %d bent, moved %.1f m' % (r3[0], r3[2], math.hypot(s8['x'] - s7['x'], s8['z'] - s7['z']))))
shot_paths = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
check(len(shot_paths) == len(shots), 'frames: %d of %d saved' % (len(shot_paths), len(shots)))
try:
    from PIL import Image
    for p in shot_paths:
        Image.open(p).save(os.path.splitext(p)[0] + '.png')
except ImportError:
    pass
print('rh_drivehud: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
