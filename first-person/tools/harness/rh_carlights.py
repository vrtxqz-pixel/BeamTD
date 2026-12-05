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
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))

# the car on the clear street (x 19.8-22.2, z -27..11) facing +z (rear at z -16, front at -12); the player 6 m behind
# it, then 7 m in front
SHOTS = {'off': 64, 'brake': 70, 'reverse': 77, 'hazard': 84, 'front off': 96, 'high beam': 104}
lines = ['+5 tp 21 1.6 -22', '+8 sb spawn %s 21 1.6 -14 3.14159' % name, '+10 sky on 23 90 55 1',
         '+58 sb face 21 -14', '+62 sb lamps 0', '+64 shot',
         '+65 sb lamptest 0 1 0 1 0', '+69 sb lamps 0', '+69 carlight ground 0', '+70 shot',
         '+71 sb lamptest 0 0 0 0 1', '+76 sb lamps 0', '+76 carlight ground 0', '+77 shot',
         '+78 sb lamptest 0 0 3 0 0', '+83 sb lamps 0', '+83 carlight ground 0', '+84 shot',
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


def ground(frame):  # "carlight ground": the brightest ground each kind of lamp lights, and under the car
    m = re.search(r'mod \+%d: carlight ground 0 -> ground lights (\d+) head ([\d.]+) tail ([\d.]+) reverse ([\d.]+) '
                  r'signal ([\d.]+) under ([\d.]+)' % frame, log)
    return dict(zip(('lights', 'head', 'tail', 'reverse', 'signal', 'under'), (float(x) for x in m.groups()))) if m else None


gb, gr, gh = ground(69), ground(76), ground(83)
print('   ground lit (brightest): low beam %s, braking %s, reverse %s, hazard %s; under the car %s / %s / %s' % (
    gb and gb['head'], gb and gb['tail'], gr and gr['reverse'], gh and gh['signal'], gb and gb['under'], gr and gr['under'], gh and gh['under']))
# v90: BeamNG's tail, reverse and indicator lights are spotlights tipped down and out of their lens; v89 cast
# them all round, through the car onto the ground under it
check(gb and gh and gb['tail'] > 0.03 and gh['signal'] > 0.01 and max(gb['under'], gh['under']) < 0.01,
      'braking and the indicators light the ground behind and beside the car, none under it')
check(gb and gr and 0.02 < gr['reverse'] < 0.35 * gb['head'] and gr['under'] < 0.01,
      'the reverse lamps light the ground behind it, well below the low beams (%.2f against %.2f)' % (
          gr and gr['reverse'] or 0, gb and gb['head'] or 0))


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

# Closed and opened again (v90): the game's Quit destroys its GL context but Android keeps the process,
# and the shim's statics with it. render_run RH_RESTART does the same (App::shutdown, the context
# destroyed, a new one through the engine's eglCreateContext, a new App); the second run's lamps must
# still light the street and the car must look as it did in the first.
d2 = os.path.join(out, 'restart')
shutil.rmtree(d2, ignore_errors=True)
os.makedirs(d2)
shutil.copy(os.path.join(assets, 'options.xml'), d2)
once = ['+5 tp 21 1.6 -22', '+8 sb spawn %s 21 1.6 -14 3.14159' % name, '+10 sky on 23 90 55 1', '+58 sb face 21 -14',
        '+60 sb lamptest 0 1 0 1 0', '+66 carlight', '+66 sb stat 0', '+67 shot', '+68 end']
for k in (1, 2):
    open(os.path.join(d2, 'mod%d.txt' % k), 'w').write('\n'.join(once) + '\n')
env2 = dict(env, RH_RESTART='1', RH_MOD_SCRIPT=os.path.join(d2, 'mod1.txt'), RH_MOD_SCRIPT2=os.path.join(d2, 'mod2.txt'))
with open(os.path.join(d2, 'run.log'), 'w') as lf:
    rc2 = subprocess.run([rr, shim, assets, d2, '700', '640', '360', 'mission:test', ''], env=env2, cwd=d2,
                         stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
log2 = open(os.path.join(d2, 'run.log')).read()
runs = log2.split('render_run: restart at frame')
check(rc2 == 0 and len(runs) == 2, 'closed and opened again in the same process (rc %d): %s' % (
    rc2, (re.search(r'restart at frame [^\n]*', log2) or re.search(r'$', '')).group(0)))
cls = [re.search(r'mod \+66: carlight -> carlight drawn (\d+) why (\d+)', r) for r in runs]
stats = [re.search(r'mod \+66: sb stat 0 -> car0 [^\n]* drawn (\d+) tris (\d+)', r) for r in runs]
shots = [re.findall(r'render_run: saved (\S+frame\d+\.ppm)', r) for r in runs]
desc = lambda m: m.group(0).split('-> ')[1] if m else 'none'  # noqa: E731
check(len(cls) == 2 and cls[0] and int(cls[0].group(1)) >= 2 and cls[0].group(2) == '0', 'first run: the lamps\' light drawn: %s' % desc(cls[0]))
check(len(cls) == 2 and cls[1] and int(cls[1].group(1)) >= 2 and cls[1].group(2) == '0',
      'opened again: the lamps\' light drawn again: %s' % (desc(cls[1]) if len(cls) == 2 else 'no second run'))
if len(shots) == 2 and shots[0] and shots[1]:
    S1, S2 = (np.asarray(Image.open(s[-1]).convert('RGB')).astype(np.float64) for s in shots)
    h, w = S1.shape[:2]
    mid = (slice(int(0.2 * h), int(0.9 * h)), slice(int(0.2 * w), int(0.8 * w)))
    redn = lambda im: int(((im[..., 0] > 140) & (im[..., 0] > 2.2 * im[..., 1]) & (im[..., 0] > 2.2 * im[..., 2]))[mid].sum())  # noqa: E731
    diff = float(np.abs(S1 - S2).mean())
    print('   opened again: red pixels %d -> %d, mean difference %.2f of 255 (car drawn %s / %s)' % (
        redn(S1), redn(S2), diff, stats[0] and stats[0].group(1), len(stats) == 2 and stats[1] and stats[1].group(1)))
    check(redn(S2) >= 0.7 * redn(S1) and redn(S1) >= 40 and diff < 6.0,
          'and the car, its lamps and the night look as they did before (red %d -> %d, difference %.2f)' % (redn(S1), redn(S2), diff))
    for k, im in ((1, S1), (2, S2)):
        Image.fromarray(im.astype(np.uint8)).save(os.path.join(out, 'restart-run%d.png' % k))
else:
    check(False, 'opened again: a frame from each run')

# Flares (v91, native/flare_gl.h): from in front at night the low beams glare (frames without and with the
# flares); from behind, the car's own body hides its headlights' glare ("flare all": the lenses facing away,
# the headlights, drawn as if they faced the camera, add nothing to the tail lamps' own); by day the glare is
# a quarter as strong.
d3 = os.path.join(out, 'flares')
shutil.rmtree(d3, ignore_errors=True)
os.makedirs(d3)
shutil.copy(os.path.join(assets, 'options.xml'), d3)
fl = ['+5 tp 21 1.6 -5', '+8 sb spawn %s 21 1.6 -14 3.14159' % name, '+10 sky on 23 90 55 1', '+58 sb face 21 -14',
      '+60 sb lamptest 0 1 0 0 0', '+62 flare off', '+66 shot', '+67 flare on', '+70 flare', '+71 shot',
      '+72 tp 21 1.6 -22', '+73 sb face 21 -14', '+78 flare', '+79 shot', '+80 flare all', '+84 flare', '+85 shot',
      '+86 flare on', '+87 sky on 12 90 55 1', '+95 flare', '+96 end']
open(os.path.join(d3, 'mod.txt'), 'w').write('\n'.join(fl) + '\n')
env3 = dict(env, RH_MOD_SCRIPT=os.path.join(d3, 'mod.txt'))
with open(os.path.join(d3, 'run.log'), 'w') as lf:
    rc3 = subprocess.run([rr, shim, assets, d3, '400', '640', '360', 'mission:test', ''], env=env3, cwd=d3,
                         stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
log3 = open(os.path.join(d3, 'run.log')).read()
fs = {int(m.group(1)): m for m in re.finditer(
    r'mod \+(\d+): flare -> flare n (\d+) facing (\d+) why (\d+) gain ([\d.]+) drawn (\d+) program (\d+)', log3)}
fshots = re.findall(r'render_run: saved (\S+frame\d+\.ppm)', log3)
fdesc = lambda k: fs[k].group(0).split('-> ')[1] if k in fs else 'none'  # noqa: E731
fv = lambda k, g: int(fs[k].group(g)) if k in fs else -1  # noqa: E731
check(rc3 == 0 and len(fshots) >= 4, 'the flares run (rc %d, %d frames)' % (rc3, len(fshots)))
check(fv(70, 2) >= 2 and fv(70, 3) >= 2 and fv(70, 4) == 0 and fv(70, 6) == 1 and fv(70, 7) == 1 and float(fs[70].group(5)) > 0.9,
      'from in front at night: the headlights\' flares drawn at full strength: %s' % fdesc(70))
check(78 in fs and fv(78, 3) < fv(78, 2), 'from behind: the headlights do not face the camera: %s' % fdesc(78))
m84 = re.search(r'mod \+84: flare -> (flare [^\n]* forced (\d+))', log3)
check(m84 and int(m84.group(2)) >= 2, 'from behind, "flare all": the headlights\' flares drawn though they face away: %s' % (
    m84.group(1) if m84 else 'none'))
check(95 in fs and float(fs[95].group(5)) < 0.4, 'by day (noon) the flares are faint: %s' % fdesc(95))
if len(fshots) >= 4:
    G = [np.asarray(Image.open(p).convert('RGB')).astype(np.float64) for p in fshots[:4]]
    h, w = G[0].shape[:2]
    luma = lambda im: im @ [0.2126, 0.7152, 0.0722]  # noqa: E731
    # round the car only: the overlay's numbers and the burning crate change from frame to frame
    car = (slice(int(0.45 * h), int(0.9 * h)), slice(int(0.3 * w), int(0.62 * w)))
    glare = int((luma(G[1]) - luma(G[0]) > 30)[car].sum())
    # behind: the light added on average round the car (the frames' sub-pixel jitter moves edges both ways,
    # adding nothing; two headlight flares in view would add about 2.6 of 255 there)
    added = float((luma(G[3]) - luma(G[2]))[car].mean())
    print('   flares: from in front %d pixels brighter by 30+ with them; from behind, every lens facing the camera: %+.2f of 255 round the car' % (glare, added))
    check(glare >= 600, 'and from in front the low beams glare (%d pixels brighter)' % glare)
    check(added < 0.5, 'behind the car its body hides the headlights\' glare (%+.2f of 255)' % added)
    for tag, im in zip(('front-off', 'front-on', 'behind-on', 'behind-all'), G):
        Image.fromarray(im.astype(np.uint8)).save(os.path.join(out, 'flare-%s.png' % tag))
else:
    check(False, 'the flares run: four frames')
print('rh_carlights: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
