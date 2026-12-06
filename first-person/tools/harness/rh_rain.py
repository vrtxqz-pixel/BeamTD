#!/usr/bin/env python3
"""v95: the rain and the fog in the engine (native/weather.h, native/rain_gl.h; Pause > Sky's Rain and Fog), the
car (SB_CAR) parked on Grid Map facing its open ground, and Pepper Valley's gas station:
  - "rain set 100 30 now": the cover map drawn, the sky overcast (ours from the level's sun), the ground wet at once;
  - the same rain with the ground pinned dry, then wet, then with puddles ("rain pin"): the open ground darker when
    wet, the puddles brighter at a glance (they mirror the grey sky), the ground under the parked car and under
    Pepper Valley's canopy left dry (dry under cover);
  - the streaks alone (frames apart differ where they fall), the drops on the lens alone ("rain drops 40": v96 after
    raindrop-fx, made from the barrel pass's input on Grid Map with the barrel on, from a copy of the frame on
    Pepper Valley with it off);
  - the chase view in full rain (the look to set against the user's reference picture);
  - the inside view: no drops on the lens (the eye covered, 2) and nothing of the rain over the cab;
  - v96: driving for real, the lens meets the air of the car's speed; on foot, 40 drops and 160 tiny droplets: still,
    the drops slide down leaving trails and the tiny ones stay; only the drops change the picture, the rest as sharp
    as without them (no blurred background); the air head-on ("rain air"): at 18 km/h they hold and shake, at
    90 km/h they spread out off the screen; at 17:30 under the overcast the streaks only lighten (v95: black);
  - under the canopy: the eye covered (1), no new drops; in the open, new drops come with the rain;
  - Fog 100 % on Pepper Valley: the fog hides everything by about 143 m and the map draws about what a 150 m draw
    distance draws, and the GPU no more than in clear weather;
  - the GPU's cost: the rain's own row ("gpu programs" with the GPU finished at each switch) and the timer
    queries' rain part (the FPS overlay's "GPU rest ... rain").
Frames: <out>/grid/*.png, <out>/pv/*.png, <out>/sheet-grid.png, <out>/sheet-pv.png.
  rh_rain.py <render_run> <shim.so> <assets> <out-dir> <map mod> <car.sbc> [<big map mod>] [W H]"""
import math
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
bigmod = sys.argv[7] if len(sys.argv) > 7 else ''
W, H = (sys.argv[8], sys.argv[9]) if len(sys.argv) > 9 else ('800', '360')
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car:
    print('rain on a BeamNG map: no map mod or car given (BMAP_MOD=..., SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets = os.path.abspath(assets)
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
carname = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', carname + '.sbc'))

try:
    import numpy as np
    from PIL import Image
except ImportError:
    np = Image = None

fails = 0


def check(ok, what):
    global fails
    print('%-118s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def level_assets(mod, tag):
    d = os.path.join(out, 'assets-' + tag)
    shutil.rmtree(d, ignore_errors=True)
    for root, dirs, fs in os.walk(assets):
        rel = os.path.relpath(root, assets)
        os.makedirs(os.path.join(d, rel), exist_ok=True)
        for f in fs:
            os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(d, rel, f))
    shutil.copy(os.path.join(os.path.abspath(mod), 'map', 'scene.bin'), os.path.join(d, 'bin', 'beammap.bin'))
    return d


def run(tag, adir, steps, barrel, size=(W, H), level='mission:beammap'):
    """steps: (frame, command); 'shot <name>' names its frame. Returns rc, the log, the commands' results by
    frame, the frames by name (PNG) and whether every frame was saved."""
    d = os.path.join(out, tag)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    for p in ('sb_camera.txt', 'bmap_view.txt', 'sb_damage.txt'):
        if os.path.exists(os.path.join(files, p)):
            os.remove(os.path.join(files, p))
    xml = open(os.path.join(adir, 'options.xml')).read()
    xml = re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', xml)  # no FPS box
    xml = re.sub(r'(options\.gfx\.barrel"[^>]*value=")\d"', r'\g<1>%d"' % barrel, xml)
    open(os.path.join(d, 'options.xml'), 'w').write(xml)
    names, lines = [], []
    for f, c in sorted(steps, key=lambda s: s[0]):
        if c.startswith('shot '):
            names.append(c[5:])
            c = 'shot'
        lines.append('+%d %s' % (f, c))
    last = max(f for f, _ in steps)
    lines.append('+%d end' % (last + 2))
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([rr, shim, adir, d, str(last + 10), size[0], size[1], level, ''], env=env, cwd=d, stdout=lf,
                            stderr=subprocess.STDOUT, timeout=5400).returncode
    log = open(os.path.join(d, 'run.log'), errors='replace').read()
    res = {}
    for m in re.finditer(r'^mod \+(\d+): ([^\n]*?)(?: -> ([^\n]*))?$', log, re.M):
        res.setdefault(int(m.group(1)), []).append((m.group(2), m.group(3) or ''))
    shots = re.findall(r'render_run: saved (\S+)', log)
    pics = {}
    for name, s in zip(names, shots):
        png = os.path.join(d, name + '.png')
        if Image:
            Image.open(s).convert('RGB').save(png)
            os.remove(s)
        pics[name] = png
    return rc, log, res, pics, len(shots) == len(names)


def get(res, frame, start):
    for c, r in res.get(frame, []):
        if c.startswith(start):
            return r
    return ''


def stat(s):
    """'rain stat' as numbers"""
    v = {}
    for k in ('rain', 'fog', 'wet', 'puddles', 'overcast', 'fogamt', 'cap', 'cover', 'streaks', 'drops', 'drawn', 'why', 'sky', 'covered', 'pic', 'voxwet',
              'big', 'tiny', 'moving', 'ymean', 'rad', 'wob', 'air', 'lat', 'map', 'merges', 'trails', 'down', 'up', 'out', 'in'):
        m = re.search(r'(?:^| )%s (-?[\d.]+)' % k, s)
        if m:
            v[k] = float(m.group(1))
    m = re.search(r'renders (\d+) ([\d.]+) ms', s)
    if m:
        v['renders'], v['coverms'] = int(m.group(1)), float(m.group(2))
    return v


def img(p):
    return np.asarray(Image.open(p).convert('RGB'), dtype=np.float32)


def box(a, b):  # a picture's part by fractions of its width and height (x0, y0, x1, y1), from the top
    h, w = a.shape[:2]
    return a[int(b[1] * h):int(b[3] * h), int(b[0] * w):int(b[2] * w)]


def luma(a):
    return float((a[..., 0] * 0.2126 + a[..., 1] * 0.7152 + a[..., 2] * 0.0722).mean())


def changed(a, b, bx=None, level=6):  # the share of pixels `level`+ apart (the brightest channel)
    d = np.abs(a - b).max(axis=2)
    if bx:
        d = box(d, bx)
    return float((d >= level).mean())


def gpu_cost(res, frame):
    m = re.search(r'\|\| rain ([\d.]+) ms of ([\d.]+) ms', get(res, frame, 'gpu programs'))
    return (float(m.group(1)), float(m.group(2))) if m else None


def sheet(rows, pics, path):
    h, w = img(pics[rows[0][0]]).shape[:2]
    s = Image.new('RGB', (w * max(len(r) for r in rows), h * len(rows)))
    for r, row in enumerate(rows):
        for i, k in enumerate(row):
            s.paste(Image.open(pics[k]), (w * i, h * r))
    s.save(path)


# ==== Grid Map, the car parked facing its open ground; Options > Barrel distortion on (as on the user's phone) ====
mesh = os.path.join(os.path.abspath(modfolder), 'map', 'level.bmap')
X0, Z0, HEAD = 107.17, 213.01, 315.8  # rh_inside.py: 18 m from the wall at x 119.8, z 200.0, facing away from it
YAW = -0.7714 + math.pi
FWD, SIDE = (-0.70, 0.72), (0.72, 0.70)
# 'open': on foot 5 m ahead of the car's nose, looking on over the open ground; 'car': beside the car, looking down
# at its side and the ground round it
VIEWS = {'open': ((X0 + FWD[0] * 5.0, Z0 + FWD[1] * 5.0), HEAD, -9),
         'car': ((X0 + SIDE[0] * 4.0, Z0 + SIDE[1] * 4.0), 225.8, -24)}
steps = [(2, 'bmap load ' + mesh), (3, 'bmap spawn'), (5, 'gpu on'), (20, 'sb spawn %s %.2f 0 %.2f %.4f' % (carname, X0, Z0, YAW))]
f = 40
STAT = {}
for name, ((x, z), head, pitch) in VIEWS.items():
    steps += [(f, 'tp %.2f 2 %.2f' % (x, z)), (f + 1, 'sky view %.1f %d' % (head, pitch)),
              (f + 2, 'rain set 0 0 now'), (f + 3, 'rain show 0 0'), (f + 30, 'shot %s-dry' % name),
              (f + 32, 'rain set 100 30 now'), (f + 33, 'rain pin 0 0'), (f + 72, 'rain stat'), (f + 73, 'shot %s-raindry' % name),
              (f + 74, 'rain pin 100 0'), (f + 75, 'shot %s-wet' % name),
              (f + 76, 'rain pin 100 100'), (f + 77, 'shot %s-puddles' % name), (f + 78, 'rain stat'), (f + 79, 'shot %s-puddles2' % name),
              (f + 80, 'rain show 1 0'), (f + 81, 'shot %s-streaks1' % name), (f + 83, 'shot %s-streaks2' % name), (f + 84, 'rain stat'),
              (f + 85, 'rain show 0 1'), (f + 86, 'rain drops 40'), (f + 89, 'rain stat'), (f + 90, 'shot %s-drops' % name),
              (f + 91, 'rain show 1 1'), (f + 92, 'rain pin off'), (f + 94, 'shot %s-all' % name)]
    STAT[name] = (f + 72, f + 78, f + 84, f + 89)
    f += 100
# v96: the drops on the lens, on foot over the open ground (wet, no puddles: the ground still between frames):
# 40 drops and 160 tiny droplets put on the lens, still: the big ones slide down leaving trails, the tiny ones stay;
# the drops shown and hidden a frame apart (only they change, the rest as sharp as without them); then the air
# head-on: at 18 km/h they hold and shake, at 90 km/h they spread out off the screen. (On foot: the harness has no
# way out of the car, so before the chase view.)
(ox, oz), ohead, opitch = VIEWS['open']
steps += [(f, 'tp %.2f 2 %.2f' % (ox, oz)), (f + 1, 'sky view %.1f %d' % (ohead, opitch)), (f + 2, 'rain set 100 30 now'),
          (f + 3, 'rain pin 100 0'), (f + 4, 'rain show 0 1'), (f + 30, 'rain drops 40 160'), (f + 31, 'rain stat'),
          (f + 91, 'rain stat'), (f + 92, 'shot drops-still'), (f + 93, 'rain show 0 0'), (f + 94, 'shot drops-off'), (f + 95, 'rain show 0 1'),
          (f + 96, 'rain drops 40 0'), (f + 97, 'rain air 5'), (f + 98, 'rain stat'), (f + 128, 'rain stat'),
          (f + 129, 'rain air 25'), (f + 135, 'shot drops-blown'), (f + 144, 'rain stat'), (f + 189, 'rain stat'),
          (f + 190, 'rain air off'), (f + 191, 'rain drops 0'), (f + 192, 'rain pin off')]
DROPS = dict(seed=f + 31, still=f + 91, held0=f + 98, held=f + 128, blown=f + 144, gone=f + 189)
f += 200
# v96: the streaks late in the day under the overcast (a custom sky at 17:30, the exposure brightening a dim sky):
# shown and hidden a frame apart, they only ever lighten what is behind them (v95's came out darker: black); two
# frames without them for the noise
steps += [(f, 'sky on 17.5 0 45 1'), (f + 1, 'sky view %.1f 2' % ohead), (f + 2, 'rain show 1 0'), (f + 40, 'shot late-streaks'),
          (f + 41, 'rain show 0 0'), (f + 42, 'shot late-none'), (f + 44, 'shot late-none2'), (f + 45, 'rain show 1 1'), (f + 46, 'sky off')]
f += 60
# the chase view in full rain: the drops come with the rain (the look to set against the reference picture)
steps += [(f, 'sb enter'), (f + 1, 'sb cam 0'), (f + 2, 'rain set 100 30 now'), (f + 3, 'rain show 1 1'), (f + 4, 'rain drops 0'),
          (f + 60, 'rain stat'), (f + 61, 'shot chase-rain')]
CHASE = f + 60
f += 70
# the inside view, looking out through the windscreen: drops put on the lens go at once, the cab stays clear
steps += [(f, 'sb cam 3'), (f + 1, 'sky view %.1f -6' % HEAD), (f + 30, 'rain drops 40'),
          (f + 34, 'rain stat'), (f + 35, 'shot inside-rain'), (f + 36, 'rain show 0 0'), (f + 38, 'shot inside-none'), (f + 40, 'shot inside-none2'),
          (f + 41, 'rain show 1 1'), (f + 42, 'sb cam 0')]
INSIDE = f + 34
f += 50
# the GPU's cost in the chase view: all of the rain (streaks, drops, cover map), the streaks alone, then dry
steps += [(f, 'rain set 100 30 now'), (f + 1, 'rain show 1 1'), (f + 10, 'rain drops 40'), (f + 12, 'gpu finish'), (f + 32, 'gpu programs'),
          (f + 33, 'gpu'), (f + 34, 'rain stat'), (f + 35, 'rain show 1 0'), (f + 36, 'gpu finish'), (f + 56, 'gpu programs'),
          (f + 57, 'rain set 0 0 now'), (f + 58, 'rain show 1 1'), (f + 59, 'rain drops 0'), (f + 80, 'gpu finish'), (f + 100, 'gpu programs'), (f + 101, 'gpu'),
          (f + 102, 'rain stat'), (f + 103, 'sb exit')]
COST = (f + 32, f + 56, f + 100, f + 33, f + 101, f + 34)
f += 110
# v96: driving for real (the chase view, still in the car): the lens meets the air of the car's own speed
steps += [(f, 'sb cam 0'), (f + 2, 'rain set 100 30 now'), (f + 3, 'rain show 1 1'), (f + 4, 'rain drops 0'),
          (f + 5, 'rain air off'), (f + 6, 'sb drive 1 0 0'), (f + 96, 'rain stat'), (f + 97, 'sb stat 0'), (f + 98, 'shot drive-rain'),
          (f + 99, 'sb drive 0 0 1')]
DRIVE = (f + 96, f + 97)
rc, log, res, pics, allshots = run('grid', level_assets(modfolder, 'grid'), steps, 1)
check(rc == 0 and get(res, 2, 'bmap load').startswith('loaded'), 'Grid Map loads (rc %d): %s' % (rc, get(res, 2, 'bmap load')[:60]))
check('slot 0' in get(res, 20, 'sb spawn'), 'the car parks facing the open ground: %s' % get(res, 20, 'sb spawn')[:80])
check(allshots, 'every frame saved (%d)' % len(pics))
check('rain: none' not in log and 'rain: a program did not link' not in log and 'rain: no ' not in log,
      'the rain\'s programs build and its targets are complete (Mesa)')
for name, (fs, fp, fst, fd) in STAT.items():
    s0, s1, s2, s3 = (stat(get(res, k, 'rain stat')) for k in (fs, fp, fst, fd))
    print('%s: %s' % (name, get(res, fs, 'rain stat')))
    check(s0.get('cover') == 1 and s0.get('sky') == 1 and s0.get('overcast', 0) > 0.95 and s0.get('wet') == 0 and s1.get('wet') == 1 and s1.get('puddles') == 1,
          '%s: rain 100 %%: the cover map drawn, our overcast sky on, the ground pinned dry then wet with puddles' % name)
    check(s2.get('streaks', 0) >= 3900 and s2.get('drawn', -1) == 0 and s2.get('why', -1) == 0, '%s: the streaks alone: %d drawn' % (name, s2.get('streaks', 0)))
    check(s3.get('drops', 0) >= 40 and s3.get('drawn') == s3.get('drops') and s3.get('streaks', -1) == 0 and s3.get('pic') == 1,
          '%s: 40 drops put on the lens (and the rain\'s own), their picture from the barrel pass\'s input (pic %d)' % (name, s3.get('pic', -1)))
sc = stat(get(res, CHASE, 'rain stat'))
print('chase: %s' % get(res, CHASE, 'rain stat'))
check(sc.get('covered') == 0 and sc.get('drops', 0) >= 10 and sc.get('drawn') == sc.get('drops') and sc.get('streaks', 0) >= 3900,
      'the chase view in the rain: streaks, and drops gathering on the lens by themselves (%d)' % sc.get('drops', 0))
si = stat(get(res, INSIDE, 'rain stat'))
print('inside: %s' % get(res, INSIDE, 'rain stat'))
check(si.get('covered') == 2 and si.get('drops') == 0 and si.get('drawn') == 0, 'the inside view: the eye covered (2), the 40 drops put on the lens gone at once')
# v96: driving for real; the drops still, then in the air
sd = stat(get(res, DRIVE[0], 'rain stat'))
m = re.search(r'speed ([\d.]+) km/h', get(res, DRIVE[1], 'sb stat'))
kmh = float(m.group(1)) if m else 0
print('driving: %s; %.1f km/h' % (get(res, DRIVE[0], 'rain stat'), kmh))
check(kmh > 20 and sd.get('air', 0) > 0.15 * kmh / 3.6 and sd.get('drawn', 0) == sd.get('drops', -1) > 0,
      'driving (%.0f km/h): the lens meets the air of its speed (%.1f m/s head-on, the chase camera looking down), %d drops drawn' % (
          kmh, sd.get('air', 0), sd.get('drawn', 0)))
D = {k: stat(get(res, fr, 'rain stat')) for k, fr in DROPS.items()}
for k in ('seed', 'still', 'held0', 'held', 'blown', 'gone'):
    print('drops %s: %s' % (k, get(res, DROPS[k], 'rain stat')))
check(D['seed'].get('big', 0) >= 38 and D['seed'].get('tiny', 0) >= 150, 'drops put on the lens: %d drops, %d tiny droplets' % (
    D['seed'].get('big', 0), D['seed'].get('tiny', 0)))
def dd(a, b, k):  # how far the drops ran (k: down, up, out, in) between two stats
    return b.get(k, 0) - a.get(k, 0)
check(dd(D['seed'], D['still'], 'down') > 0.05 and dd(D['seed'], D['still'], 'up') <= 0.1 * dd(D['seed'], D['still'], 'down') and
      D['still'].get('trails', 0) > D['seed'].get('trails', 0) and D['still'].get('tiny', 0) >= 140,
      'still: in 2 s the drops slide down (%.3f of the height down, %.3f up in all), leaving trails (%d), the tiny ones stay (%d)' % (
          dd(D['seed'], D['still'], 'down'), dd(D['seed'], D['still'], 'up'), D['still'].get('trails', 0) - D['seed'].get('trails', 0),
          D['still'].get('tiny', 0)))
held_out, blown_out, blown_in = dd(D['held0'], D['held'], 'out'), dd(D['held'], D['blown'], 'out'), dd(D['held'], D['blown'], 'in')
check(D['held'].get('wob', 0) > 0.02 and D['held'].get('big', 0) >= 30,
      '18 km/h head-on: they hold (%d on the lens after 1 s, %.3f of the height outward in all) and shake (%.3f of a radius)' % (
          D['held'].get('big', 0), held_out, D['held'].get('wob', 0)))
check(blown_out > 3 * held_out and blown_out > 3 * blown_in and D['gone'].get('big', 99) <= 16,
      '90 km/h: they spread out (%.3f of the height outward, %.3f in, in 0.5 s) and off the screen (%d of 40 left after 2 s)' % (
          blown_out, blown_in, D['gone'].get('big', 99)))

if Image and allshots:
    P = {k: img(v) for k, v in pics.items()}
    # 'open': the ground's lower middle (the car is behind the camera), the sky's top band
    GROUND, SKY = (0.10, 0.62, 0.55, 0.92), (0.05, 0.02, 0.95, 0.20)
    a, b, c = P['open-raindry'], P['open-wet'], P['open-puddles']
    lw = luma(box(b, GROUND)) / max(1e-3, luma(box(a, GROUND)))
    print('open: the ground wet / dry %.3f; dry sky %.1f, overcast sky %.1f' % (lw, luma(box(P['open-dry'], SKY)), luma(box(a, SKY))))
    check(lw < 0.85, 'open: the wet ground is darker than the dry ground in the same light (%.2f)' % lw)
    FAR = (0.05, 0.30, 0.95, 0.50)
    d = (c - b).max(axis=2)
    g = box(d, FAR)
    share_up, share_down = float((g >= 8).mean()), float((g <= -8).mean())
    print('open: puddles: %.1f %% of the far ground brighter, %.1f %% darker than wet' % (100 * share_up, 100 * share_down))
    check(share_up > 0.05 and share_up > 2 * share_down, 'open: the puddles mirror the sky: brighter than the wet ground round them (%.1f %%)' % (100 * share_up))
    # the streaks: two frames apart against two frames without them, in the sky either side of the HUD's tool bar
    def sky_changed(a, b):
        return 0.5 * (changed(a, b, (0.02, 0.0, 0.33, 0.11)) + changed(a, b, (0.67, 0.0, 0.98, 0.11)))
    st = sky_changed(P['open-streaks1'], P['open-streaks2'])
    st_none = sky_changed(P['open-puddles'], P['open-puddles2'])
    st_ground = changed(P['open-streaks1'], P['open-puddles2'], GROUND)
    print('open: streaks: %.2f %% of the sky changed between frames (without them %.2f %%), %.2f %% of the near ground against none' % (
        100 * st, 100 * st_none, 100 * st_ground))
    check(st > 0.003 and st > 3 * st_none and st < 0.3, 'open: the streaks fall, thin and visible (%.2f %% of the sky moves between frames)' % (100 * st))
    # v96: the drops alone, shown and hidden a frame apart over still wet ground: what they change, and the rest's
    # sharpness (the mean step between neighbouring pixels) as it was: no blurred background
    a, b = P['drops-still'], P['drops-off']
    diff = np.abs(a - b).max(axis=2)
    dr = float((diff >= 6).mean())
    rest = diff < 2
    def sharp(x):
        y = x.mean(axis=2)
        return np.abs(np.diff(y, axis=1))[:, :][rest[:, 1:] & rest[:, :-1]].mean()
    sa, sb = sharp(a), sharp(b)
    print('drops: they change %.2f %% of the picture; the rest\'s sharpness %.3f with them, %.3f without' % (100 * dr, sa, sb))
    check(0.002 < dr < 0.2, 'the drops on the lens show (%.2f %% of the picture), crisp' % (100 * dr))
    check(abs(sa - sb) <= 0.02 * sb, 'the rest of the picture as sharp as without them: no blurred background (%.3f, %.3f)' % (sa, sb))
    # v96: late in the day under the overcast: of the pixels the streaks change, how many go darker (the sky below
    # the HUD's tool bar), against two frames without them
    a, b, c2 = (P[k].mean(axis=2) for k in ('late-streaks', 'late-none', 'late-none2'))
    top = (slice(int(a.shape[0] * 0.13), int(a.shape[0] * 0.40)), slice(int(a.shape[1] * 0.1), int(a.shape[1] * 0.9)))
    def darker_share(x, y):
        d = (x - y)[top]
        moved = np.abs(d) >= 6  # past the sky's own flicker between frames (2-4 levels)
        return float((d[moved] < 0).mean()) if moved.any() else 0.0, float(moved.mean()), float(d[moved].mean()) if moved.any() else 0.0
    dk, mv, mean_d = darker_share(a, b)
    dk0, mv0, _ = darker_share(c2, b)
    print('17:30: the sky %.1f; the streaks change %.2f %% of it by 6+ (%.1f %% of those darker, mean %+.1f); without them %.2f %% (%.1f %% darker)' % (
        b[top].mean(), 100 * mv, 100 * dk, mean_d, 100 * mv0, 100 * dk0))
    check(mv > 0.001 and mv > 3 * mv0 and dk * mv <= mv0 + 0.0005,
          'late in the day the streaks only lighten what is behind them (%.1f %% of their pixels darker, mean %+.1f): no black rain' % (100 * dk, mean_d))
    # 'car': the ground under the parked car's sill against the open ground in front of it: a car's roof is too low
    # to count as cover (weather.h wxOpen), so it leaves no dry patch: the ground under it as wet as round it
    UNDER, OPEN = (0.40, 0.62, 0.60, 0.68), (0.30, 0.85, 0.70, 0.98)
    a, b = P['car-raindry'], P['car-puddles']
    ru = luma(box(b, UNDER)) / max(1e-3, luma(box(a, UNDER)))
    ro = luma(box(b, OPEN)) / max(1e-3, luma(box(a, OPEN)))
    print('car: wet / dry under the car %.3f, in the open %.3f' % (ru, ro))
    check(ro < 0.9 and ru < 0.93, 'car: the ground is wet right under the parked car too: no dry patch (%.2f, the open %.2f)' % (ru, ro))
    # the inside view: nothing of the rain on the cab itself (the dashboard below the windscreen, the left pillar),
    # whatever falls or splashes outside (the hood, seen through the glass, is outside)
    def cab_changed(a, b):
        return 0.5 * (changed(a, b, (0.0, 0.86, 1.0, 1.0), 10) + changed(a, b, (0.0, 0.05, 0.08, 0.8), 10))
    cab = cab_changed(P['inside-rain'], P['inside-none'])
    null = cab_changed(P['inside-none2'], P['inside-none'])
    print('inside: %.3f %% of the cab changed by the rain, %.3f %% between two frames without it' % (100 * cab, 100 * null))
    check(cab <= null + 0.002, 'the inside view: no streaks, splashes or drops over the cab (%.3f %%, noise %.3f %%)' % (100 * cab, 100 * null))
    sheet([[k + '-' + s for s in ('dry', 'raindry', 'wet', 'puddles', 'streaks1', 'drops', 'all')] for k in VIEWS] +
          [['chase-rain', 'inside-rain', 'inside-none'], ['drops-still', 'drops-blown', 'drive-rain'], ['late-streaks', 'late-none', 'drops-off']],
          pics, os.path.join(out, 'sheet-grid.png'))
c_all, c_streaks, c_dry = (gpu_cost(res, k) for k in COST[:3])
for what, cst in (('all of the rain', c_all), ('the streaks alone', c_streaks), ('dry', c_dry)):
    print('GPU (finished at each switch, Mesa) %s: %s' % (what, cst and 'rain %.2f ms of %.2f ms' % cst))
print('timer queries: rain on: %s; dry: %s' % (get(res, COST[3], 'gpu'), get(res, COST[4], 'gpu')))
print('rain stat with the cost run: %s' % get(res, COST[5], 'rain stat'))
check(c_all and c_dry and c_all[0] > 0 and c_dry[0] == 0 and c_all[0] < 0.12 * c_all[1],
      'the rain\'s own GPU row: under 12 %% of the frame on the desktop\'s software GPU (%s)' % (c_all and '%.2f of %.2f ms' % c_all))
check(re.search(r' rain [\d.]+$', get(res, COST[3], 'gpu')) is not None and ' state 1 ' in get(res, COST[3], 'gpu'),
      'the timer queries split the rain out (the overlay\'s "GPU rest ... rain")')

# ==== Pepper Valley (Options > Barrel distortion off): dry under the gas station's canopy, the eye under it, fog 100 % ====
if bigmod and os.path.exists(os.path.join(bigmod, 'map', 'level.bmap')) and 'peppervalley' in open(os.path.join(bigmod, 'mod.json')).read().lower():
    mesh = os.path.join(os.path.abspath(bigmod), 'map', 'level.bmap')
    EYE, AT = (-1398.0, 121.5, 1332.0), (-1380.0, 118.4, 1348.0)  # rh_shadowmaps.py: the forecourt and the canopy over it
    hd = math.degrees(math.atan2(AT[0] - EYE[0], AT[2] - EYE[2]))
    pt = math.degrees(math.atan2(AT[1] - EYE[1], math.hypot(AT[0] - EYE[0], AT[2] - EYE[2])))
    tp_eye = 'tp %.1f %.1f %.1f' % (EYE[0], EYE[1] - 1.65, EYE[2])
    steps = [(2, 'bmap load ' + mesh), (3, 'bmap spawn'), (5, 'gpu on'), (6, 'bmap view 1000 1')]
    steps += [(k, tp_eye) for k in range(8, 120, 4)]
    steps += [(11, 'sky view %.1f %.1f' % (hd, pt)), (12, 'rain set 100 30 now'), (13, 'rain show 0 0'), (14, 'rain pin 0 0'),
              (60, 'rain stat'), (61, 'shot canopy-raindry'), (62, 'rain pin 100 100'), (63, 'shot canopy-wet'),
              (66, 'rain pin off'), (67, 'rain show 1 1'), (70, 'rain drops 0'), (100, 'rain stat'), (101, 'shot canopy-all')]
    # the eye under the canopy: covered, no new drops while it rains; looking down at the forecourt round the feet
    # (all of it under the canopy), pinned dry then wet: unchanged
    steps += [(k, 'tp %.1f %.1f %.1f' % (AT[0], AT[1], AT[2])) for k in range(124, 180, 4)]
    steps += [(125, 'sky view %.1f -5' % hd), (130, 'rain drops 0'), (160, 'rain stat'), (161, 'shot under-canopy'),
              (162, 'sky view %.1f -50' % hd), (163, 'rain show 0 0'), (164, 'rain pin 0 0'), (172, 'shot under-dry'), (173, 'rain pin 100 100'),
              (174, 'shot under-wet'), (175, 'rain pin off'), (176, 'rain show 1 1')]
    # fog: 25 m over the station, the map drawn to 1000 m; clear, then Fog 100 %, then clear with a 150 m draw distance
    HIGH = (EYE[0] + 40, EYE[1] - 1.65 + 25, EYE[2] - 40)
    steps += [(k, 'tp %.1f %.1f %.1f' % HIGH) for k in range(180, 330, 4)]
    steps += [(182, 'sky view %.1f 0' % (hd + 180)), (183, 'rain set 0 0 now'), (200, 'gpu finish'), (220, 'gpu programs'), (221, 'bmap stat'),
              (230, 'shot fog-clear'), (231, 'rain set 0 100 now'), (250, 'gpu finish'), (270, 'gpu programs'), (271, 'rain stat'), (272, 'bmap stat'),
              (281, 'shot fog-full'), (282, 'rain set 0 0 now'), (283, 'bmap view 150 1'), (300, 'bmap stat'), (301, 'shot fog-clear150'),
              (302, 'bmap view 1000 1')]
    rc, log, res, pics, allshots = run('pv', level_assets(bigmod, 'pv'), steps, 0, ('640', '360'))  # rh_shadowmaps.py's frame
    check(rc == 0 and get(res, 2, 'bmap load').startswith('loaded') and allshots, 'Pepper Valley loads, every frame saved (rc %d)' % rc)
    s = stat(get(res, 100, 'rain stat'))
    print('canopy view: %s' % get(res, 100, 'rain stat'))
    check(s.get('covered') == 0 and s.get('drops', 0) > 0 and s.get('pic') == 2,
          'in the open the rain puts drops on the lens (%d), their picture a copy of the frame (barrel off)' % s.get('drops', 0))
    s = stat(get(res, 160, 'rain stat'))
    print('under the canopy: %s' % get(res, 160, 'rain stat'))
    check(s.get('covered') == 1 and s.get('drops', -1) == 0, 'under the canopy: the eye covered (1), no new drops on the lens')
    if Image and allshots:
        P = {k: img(v) for k, v in pics.items()}
        # from outside: the near open asphalt (lower left, clear of the rifle) darker when wet; under the canopy,
        # looking down round the feet (clear of the rifle): unchanged
        NEAR, FEET = (0.05, 0.70, 0.35, 0.80), (0.0, 0.55, 0.5, 0.95)
        dn = (box(P['canopy-wet'], NEAR) - box(P['canopy-raindry'], NEAR)).mean(axis=2)
        # (the ground's dither and the anti-aliasing's jitter speckle a few pixels from frame to frame: the median says)
        du = (box(P['under-wet'], FEET) - box(P['under-dry'], FEET)).mean(axis=2)
        print('canopy: the near open asphalt %.1f levels darker when wet (median); under the canopy, round the feet, %.1f' % (
            -float(np.median(dn)), -float(np.median(du))))
        check(float(np.median(dn)) < -8 and abs(float(np.median(du))) < 2,
              'Pepper Valley: the open asphalt gets wet (%.0f levels darker) while the forecourt under the canopy stays dry (%.1f)' % (
                  -float(np.median(dn)), -float(np.median(du))))
    s = stat(get(res, 271, 'rain stat'))
    tris = [re.search(r' tris (\d+) ', get(res, k, 'bmap stat')) for k in (221, 272, 300)]
    tris = [int(t.group(1)) if t else -1 for t in tris]
    print('fog: %s\n  triangles drawn: clear to 1000 m %d, fog 100 %% %d, clear to 150 m %d' % (get(res, 271, 'rain stat'), tris[0], tris[1], tris[2]))
    check(130 < s.get('cap', 0) < 160 and s.get('fogamt') == 1, 'Fog 100 %%: everything hidden by %.0f m' % s.get('cap', 0))
    check(min(tris) > 0 and tris[1] < tris[0] and tris[1] <= 1.15 * tris[2],
          'Fog 100 %%: the map draws no more than to 150 m (%d triangles; %d to 1000 m, %d to 150 m)' % (tris[1], tris[0], tris[2]))
    g0, g1 = gpu_cost(res, 220), gpu_cost(res, 270)
    print('fog: the frame on the GPU (finished at each switch, Mesa): clear %s ms, fog %s ms' % (g0 and '%.2f' % g0[1], g1 and '%.2f' % g1[1]))
    check(g0 and g1 and g1[1] < 1.1 * g0[1], 'Fog 100 % costs the GPU no more than clear weather')
    if Image and allshots:
        sheet([['canopy-raindry', 'canopy-wet', 'canopy-all', 'under-canopy'], ['fog-clear', 'fog-full', 'fog-clear150']], pics,
              os.path.join(out, 'sheet-pv.png'))
else:
    print('rain on Pepper Valley: no Pepper Valley map mod given, skipped')

# ==== the Test level (a Teardown voxel level): the engine's own wet voxels and puddles, the streaks, then dry again ====
# (no map in the cover map there: rain falls through its roofs, docs/BEAMNG-MAP.md)
steps = [(5, 'tp 21 1.6 -9'), (6, 'sky view 180 -12'), (8, 'rain set 0 0 now'), (40, 'shot test-dry'), (41, 'rain set 100 30 now'), (80, 'rain stat'),
         (81, 'shot test-rain'), (82, 'rain set 0 0 now'), (83, 'rain drops 0'), (170, 'rain stat'), (171, 'shot test-dryagain')]
rc, log, res, pics, allshots = run('test-level', assets, steps, 0, level='mission:test')
s1, s2 = stat(get(res, 80, 'rain stat')), stat(get(res, 170, 'rain stat'))
print('the Test level: %s' % get(res, 80, 'rain stat'))
check(rc == 0 and allshots and s1.get('voxwet') == 1 and s1.get('streaks', 0) >= 3900 and s1.get('why') == 0,
      'the Test level in the rain: its own voxels wet (voxwet 1), the streaks drawn (rc %d)' % rc)
check(s2.get('voxwet') == 0 and s2.get('streaks', -1) == 0, 'and dry again: the level\'s own wetness put back, no streaks')
if Image and allshots:
    P = {k: img(v) for k, v in pics.items()}
    # the frame's mean colour: the rain greys the warm light; dry again it comes back (the rifle's sway and the wind in
    # the foliage move pixels every frame, so not pixel by pixel)
    m0, m1, m2 = (P[k].reshape(-1, 3).mean(axis=0) for k in ('test-dry', 'test-rain', 'test-dryagain'))
    ch, back = float(np.abs(m1 - m0).max()), float(np.abs(m2 - m0).max())
    print('the Test level: the mean colour %s dry, %s in the rain, %s dry again' % tuple('%.0f %.0f %.0f' % tuple(m) for m in (m0, m1, m2)))
    check(ch > 10 and back < 7, 'the Test level looks rainy, then as before (its colour %.0f levels off in the rain, %.0f dry again)' % (ch, back))
print('rh_rain: %d check(s) failed' % fails if fails else 'rh_rain: all checks passed')
