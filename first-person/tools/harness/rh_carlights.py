"""BeamNG's lamps on a soft-body car at night (v89: native/softbody.h LMP1, softbody_glue.h lampsFrame /
lampLights, softbody_gl.h, carlight_gl.h): the converted car (SB_CAR, from tools/beam_convert.py) parked on
the test level's street under Pause > Sky at 23:00, its electrics set as if it were driven ("sb lamptest":
lights, indicators held lit, brake, reverse). Checks what the game says its lamps do (BeamNG's glowMap
rule: low beam lights the headlights, tail lamps and the indicators as markers; braking the tail lamps and
CHMSL; reverse the reverse lamps; hazard every indicator; high beam the parking lamps and longer cones),
that their light is drawn into the engine's light buffer, and what is seen: from behind, the tail lamps
glow red braking and the reverse lamps white; from in front, the high beams light the street; a tail lamp
whose beams broke stays dark.
  rh_carlights.py <render_run> <shim.so> <assets> <out-dir> [car.sbc]
No car, or a car converted before v89 (no lamps): skipped."""
import os
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

render_run, shim, assets, out = sys.argv[1:5]
car = sys.argv[5] if len(sys.argv) > 5 and sys.argv[5] else ''
if not car:
    print('car lamps: no .sbc given (SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out, assets = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out), os.path.abspath(assets)
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))

# the car on the clear street (x 19.8-22.2, z -27..11) facing +z (rear at z -16, front at -12); the player 6 m behind
# it, then 7 m in front
SHOTS = {'off': 64, 'brake': 70, 'reverse': 77, 'hazard': 84, 'front off': 96, 'high beam': 104}
lines = ['+5 tp 21 1.6 -22', '+8 sb spawn %s 21 1.6 -14 3.14159' % name, '+10 sky on 23 90 55 1',
         '+58 sb face 21 -14', '+62 sb lamps 0', '+64 shot',
         '+65 sb lamptest 0 1 0 1 0', '+69 sb lamps 0', '+70 shot',
         '+71 sb lamptest 0 0 0 0 1', '+76 sb lamps 0', '+77 shot',
         '+78 sb lamptest 0 0 3 0 0', '+83 sb lamps 0', '+84 shot',
         '+85 tp 21 1.6 -5', '+86 sb face 21 -14', '+87 sb lamptest 0 0 0 0 0', '+96 shot',
         '+97 sb lamptest 0 2 0 0 0', '+103 sb lamps 0', '+103 carlight', '+104 shot',
         '+105 sb break taillight_R 0', '+107 sb lamptest 0 1 0 1 0', '+108 sb lamps 0', '+110 end']
d = os.path.join(out, 'night')
shutil.rmtree(d, ignore_errors=True)
os.makedirs(d)
shutil.copy(os.path.join(assets, 'options.xml'), d)
open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
with open(os.path.join(d, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, assets, d, '400', '640', '360', 'mission:test', ''], env=env, cwd=d,
                        stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
log = open(os.path.join(d, 'run.log')).read()

fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def lamps(frame):
    m = re.search(r'mod \+%d: sb lamps 0 -> (lamps .*)' % frame, log)
    if not m:
        return None
    s = m.group(1)
    v = {k: (int(a), int(b)) for k, a, b in re.findall(r'(dash|head|tail|reverse|signal|other) (\d+)/(\d+)', s)}
    for k in ('lamps', 'gone', 'lights'):
        g = re.search(r'\b%s (\d+)' % k, s)
        v[k] = int(g.group(1)) if g else -1
    v['text'] = s
    return v


saved = {int(f): p for p, f in re.findall(r'render_run: saved (\S+frame(\d+)\.ppm)', log)}
check(rc == 0 and len(saved) >= len(SHOTS), 'the night street runs with the car (rc %d, %d frames)' % (rc, len(saved)))
off, brake, rev, haz, high, broke = lamps(62), lamps(69), lamps(76), lamps(83), lamps(103), lamps(108)
if not off or off['lamps'] <= 0:
    print('car lamps: %s has no lamps (converted before v89): %s' % (name, off and off['text']))
    sys.exit(1 if fails else 0)
lit = lambda v, k: v[k][0] if v else -1  # noqa: E731
total = lambda v, k: v[k][1] if v else -1  # noqa: E731
check(all(lit(off, k) == 0 for k in ('head', 'tail', 'reverse', 'signal', 'other')) and off['lights'] == 0,
      'parked, nothing on: every lamp dark, no light cast: %s' % off['text'][:110])
check(brake and lit(brake, 'head') >= 2 and lit(brake, 'tail') == total(brake, 'tail') and lit(brake, 'signal') >= 2
      and lit(brake, 'reverse') == 0 and brake['lights'] >= 4,
      'low beam and braking: headlights, tail lamps, indicators as markers lit, not reverse; %s lights' % (brake and brake['lights']))
check(rev and lit(rev, 'reverse') == total(rev, 'reverse') > 0 and lit(rev, 'head') == 0 and lit(rev, 'tail') == 0 and rev['lights'] >= 1,
      'reverse gear: the reverse lamps lit and casting light (%s), nothing else' % (rev and rev['lights']))
check(haz and lit(haz, 'signal') == total(haz, 'signal') and haz['lights'] >= 2, 'hazard: every indicator lit and casting amber (%s lights)' % (haz and haz['lights']))
check(high and lit(high, 'head') >= 2 and high['lights'] >= 2,
      'high beam: the headlights lit, each casting its cone (%s lights)' % (high and high['lights']))
check(broke and broke['gone'] >= 1 and lit(broke, 'tail') < total(broke, 'tail'),
      'a tail lamp whose beams broke stays dark (%s groups gone, tail lamps %s of %s lit)' % (broke and broke['gone'], lit(broke, 'tail'), total(broke, 'tail')))
cl = re.search(r'mod \+103: carlight -> carlight drawn (\d+) why (\d+)', log)
check(cl and int(cl.group(1)) >= 2 and cl.group(2) == '0',
      'their light drawn into the engine\'s light buffer after its lamps: %s' % (cl and cl.group(0).split('-> ')[1]))


def frame_of(tag):
    # "+n shot" saves the frame n after the level's first step: the n-th of the shots in order
    keys = sorted(saved)
    i = list(SHOTS).index(tag)
    return np.asarray(Image.open(saved[keys[i]]).convert('RGB')).astype(np.float64) if i < len(keys) else None


A, B, C, D, E, F = (frame_of(t) for t in SHOTS)
if all(x is not None for x in (A, B, C, D, E, F)):
    h, w = A.shape[:2]
    mid = (slice(int(0.2 * h), int(0.9 * h)), slice(int(0.2 * w), int(0.8 * w)))
    red = lambda im: int(((im[..., 0] > 140) & (im[..., 0] > 2.2 * im[..., 1]) & (im[..., 0] > 2.2 * im[..., 2]))[mid].sum())  # noqa: E731
    white = lambda im: int(((im.min(axis=2) > 170))[mid].sum())  # noqa: E731
    amber = lambda im: int(((im[..., 0] > 150) & (im[..., 1] > 0.35 * im[..., 0]) & (im[..., 1] < 0.85 * im[..., 0]) & (im[..., 2] < 0.45 * im[..., 0]))[mid].sum())  # noqa: E731
    def ahead(im):  # what is in front of the car seen from behind it (the crates and the container), linear luminance
        r = (im[int(0.25 * h):int(0.62 * h), int(0.25 * w):int(0.65 * w)] / 255.0) ** 2.2
        return float((r @ [0.2126, 0.7152, 0.0722]).mean())
    lens = lambda im: int(((im[..., 0] > 200) & (im[..., 1] > 170))[int(0.55 * h):int(0.85 * h), int(0.3 * w):int(0.7 * w)].sum())  # noqa: E731
    print('   from behind: red pixels %d -> %d braking; white %d -> %d reversing; amber %d -> %d on hazard' % (red(A), red(B), white(A), white(C), amber(A), amber(D)))
    print('   ahead of the car on low beam: %.3f -> %.3f; from in front, bright headlight pixels %d -> %d on high beam' % (ahead(A), ahead(B), lens(E), lens(F)))
    check(red(B) >= red(A) + 40, 'from behind at night the tail lamps glow red while braking')
    check(white(C) >= white(A) + 15, 'and the reverse lamps glow white in reverse')
    check(amber(D) >= amber(A) + 15, 'and the indicators amber on hazard')
    check(ahead(B) > ahead(A) * 1.5, 'the low beams light what is ahead of the car')
    check(lens(F) >= lens(E) + 100, 'and from in front the high beams glow')
    for tag, im in zip(SHOTS, (A, B, C, D, E, F)):
        Image.fromarray(im.astype(np.uint8)).save(os.path.join(out, 'lamps-%s.png' % tag.replace(' ', '-')))
else:
    check(False, 'the six frames were saved')
print('rh_carlights: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
