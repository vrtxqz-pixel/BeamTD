#!/usr/bin/env python3
"""Time of day (native/daylight_glue.h, Pause > Sky) on the real x86_64 engine: the "sky ..." harness
commands set it in the game's test map and the checks read back what the engine draws with.
  - on: our cubemap in the SkyRenderer, the sun where the setting puts it, the light (env 5-7), sky
    light (11-13), fog and exposure written; the cubemap's brightest texel is the light's direction,
    and a frame looking along the light has the sun's disc in its middle (the sky matches the light)
  - sunset: a red horizon on the sun's side; night: the light is the moon, the frame darker
  - a setting that does not change renders nothing again; "Level's sun" gives the level's sun back
  - off: every environment float and the level's own cubemap exactly as loaded
  - a level loaded with it on (minecraft_village, game.startmission): ours again over the new
    level's values, our cubemap intact; off gives that level's own sky and light
  - the CPU path (a GPU that cannot render to RGBA16F): a 32 px cubemap matching the GPU's
  rh_sky.py <render_run> <shim.so> <assets> <out-root>"""
import math
import os
import re
import shutil
import struct
import subprocess
import sys

import numpy as np
from PIL import Image

render_run, shim, assets, out_root = sys.argv[1:5]
shutil.rmtree(out_root, ignore_errors=True)
os.makedirs(out_root)
failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print('%-86s %s' % (what, 'ok' if ok else 'FAIL'), flush=True)
    return ok


def run(name, steps, touch=()):
    d = os.path.join(out_root, name)
    os.makedirs(d)
    shutil.copy(os.path.join(assets, 'options.xml'), d)
    # no FPS overlay: its box (as wide as its longest line, which v89's GPU timings vary) reached the
    # left patch of the "sun in the middle" check
    p = os.path.join(d, 'options.xml')
    open(p, 'w').write(re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read()))
    open(os.path.join(d, 'mod.txt'), 'w').write(''.join('+%d %s\n' % s for s in steps))
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    if touch:
        open(os.path.join(d, 'touch.txt'), 'w').write(''.join('%d %s\n' % t for t in touch))
        env['RH_TOUCH'] = os.path.join(d, 'touch.txt')
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(assets), d, '400', '640', '360', 'mission:test', ''],
                            env=env, cwd=d, stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
    log = open(os.path.join(d, 'run.log')).read()
    replies = {}
    for m in re.finditer(r'^mod \+(\d+): sky (\S+)[^\n]*? -> ([^\n]*)$', log, re.M):
        replies.setdefault((int(m.group(1)), m.group(2)), m.group(3))
    return d, rc, log, replies


def parse_env(r):
    e = [float(v) for v in re.findall(r' \d+:(-?[\d.e+-]+|nan|inf)', r.split('|')[0])]
    tex = re.search(r'sky tex (\d+)', r)
    return e, int(tex.group(1)) if tex else -1


def parse_stat(r):
    m = re.search(r'sky (on|off) applied (\d) applies (\d+) loads (\d+) tex (\d+) \(ours (\d+) (gpu|cpu) (\d+) px, level (\d+)\) renders (\d+) ([\d.]+) ms '
                  r'sun (\S+) (\S+) (\S+) light (\S+) (\S+) (\S+) colour (\S+) (\S+) (\S+) ambient (\S+) (\S+) (\S+) fog (\S+) (\S+) (\S+) night (\S+)', r or '')
    if not m:
        return None
    g = m.groups()
    f = [float(v) for v in g[11:]]
    return {'on': g[0] == 'on', 'applied': int(g[1]), 'applies': int(g[2]), 'loads': int(g[3]), 'tex': int(g[4]), 'ours': int(g[5]), 'mode': g[6],
            'size': int(g[7]), 'level': int(g[8]), 'renders': int(g[9]), 'ms': float(g[10]), 'sun': f[0:3], 'light': f[3:6], 'colour': f[6:9],
            'ambient': f[9:12], 'fog': f[12:15], 'night': f[15]}


def sun_dir(hours, heading, height):
    h = (hours - 12) * math.pi / 12
    e = max(1, min(90, height))
    if math.cos(h) < 0:
        e = max(e, 20)  # v91: native/daylight.h pathHeight (kNightDepth), the night side at least 20 degrees under
    e, hd = e * math.pi / 180, heading * math.pi / 180
    n, r = (math.sin(hd), 0, math.cos(hd)), (-math.cos(hd), 0, math.sin(hd))
    v = [n[i] * math.cos(h) * math.cos(e) + r[i] * math.sin(h) for i in range(3)]
    v[1] += math.cos(h) * math.sin(e)
    return v


def az_el(v):
    return math.degrees(math.atan2(v[0], v[2])) % 360, math.degrees(math.asin(max(-1, min(1, v[1]))))


def angle(a, b):
    la, lb = math.sqrt(sum(x * x for x in a)), math.sqrt(sum(x * x for x in b))
    return math.degrees(math.acos(max(-1, min(1, sum(x * y for x, y in zip(a, b)) / (la * lb)))))


def load_dump(path):
    if not os.path.exists(path):
        return None
    d = open(path, 'rb').read()
    if d[:4] != b'SKY1':
        return None
    s = struct.unpack_from('<i', d, 4)[0]
    a = np.frombuffer(d, '<f4', offset=8)
    return a.reshape(-1, s, s, 4) if a.size == 6 * s * s * 4 else None


def face_dirs(face, n):
    t = (np.arange(n) + 0.5) / n * 2 - 1
    u, v = np.meshgrid(t, t)
    one = np.ones_like(u)
    x, y, z = [(one, -v, -u), (-one, -v, u), (u, one, v), (u, -one, -v), (u, -v, one), (-u, -v, -one)][face]
    l = np.sqrt(x * x + y * y + z * z)
    return np.stack([x / l, y / l, z / l], -1)


def disc(cube):
    """The sun's (or moon's) disc: the luminance-weighted direction of the texels over half the brightest
    (the brightest texel alone wanders over the disc's flat top)."""
    lum = np.concatenate([(cube[f, ..., :3] @ np.array([0.2126, 0.7152, 0.0722])).reshape(-1) for f in range(6)])
    dirs = np.concatenate([face_dirs(f, cube.shape[1]).reshape(-1, 3) for f in range(6)])
    m = lum > 0.5 * lum.max()
    v = (dirs[m] * lum[m, None]).sum(0)
    return v / np.linalg.norm(v), float(lum.max()), int(m.sum())


def frame(d, n):
    p = os.path.join(d, 'frame%04d.ppm' % n)
    return np.asarray(Image.open(p).convert('RGB'), dtype=np.float32) if os.path.exists(p) else None


# ---- run A: the GPU path, a level change -------------------------------------------------------
MORNING, SUNSET, NIGHT, CHANGE = (9, 90, 55), (17.8, 90, 55), (23, 90, 55), (15, 200, 40)
sun = sun_dir(*MORNING)
saz, sel = az_el(sun)
dusk_az, _ = az_el(sun_dir(*SUNSET))
moon_az, _ = az_el([-v for v in sun_dir(*NIGHT)])
A = [(2, 'sky env'), (3, 'sky dump %s level 256'), (4, 'sky on %g %g %g 1' % MORNING), (8, 'sky stat'), (8, 'sky env'), (9, 'sky dump %s'),
     (10, 'sky view %.2f %.2f' % (saz, sel)), (14, 'shot'), (15, 'sky view %.2f 10' % ((saz + 180) % 360)), (30, 'shot'), (31, 'sky stat'),
     (32, 'sky on %g %g %g 1' % SUNSET), (33, 'sky view %.2f 6' % dusk_az), (40, 'shot'), (40, 'sky stat'),
     (41, 'sky on %g %g %g 1' % NIGHT), (42, 'sky view %.2f 10' % ((saz + 180) % 360)), (57, 'shot'), (57, 'sky stat'),
     (58, 'sky match'), (62, 'sky env'), (63, 'sky off'), (67, 'sky env'), (67, 'sky stat'), (68, 'shot'),
     (69, 'sky on %g %g %g 1' % CHANGE), (73, 'sky stat'),
     (130, 'sky stat'), (130, 'sky env'), (131, 'sky dump %s'), (132, 'sky off'), (136, 'sky env'), (136, 'sky stat'), (137, 'end')]
dA = os.path.join(out_root, 'gpu')
A = [(f, c % os.path.join(dA, {3: 'level.sky', 9: 'morning.sky', 131: 'after.sky'}[f]) if '%s' in c else c) for f, c in A]
dA, rc, log, R = run('gpu', A, touch=[(76, 'cmd game.startmission minecraft_village')])
check(rc == 0 and ('Error' not in log or 'GL error' not in log), 'run A: the test map, the sky set, a level loaded, exit %d' % rc)
lvl = re.search(r'mod: level running at frame (\d+)', log)
L0 = int(lvl.group(1)) if lvl else 0

e0, tex0 = parse_env(R.get((2, 'env'), ''))
s1, (e1, tex1) = parse_stat(R.get((8, 'stat'))), parse_env(R.get((8, 'env'), ''))
check(len(e0) == 33 and tex0 > 0, 'the level\'s own environment (33 floats) and cubemap %d' % tex0)
lv = load_dump(os.path.join(dA, 'level.sky'))
check(lv is not None and np.isfinite(lv).all(), 'the level\'s own cubemap reads back (6 faces of 256 px)')
ok = s1 is not None and s1['on'] and s1['applied'] == 1 and s1['mode'] == 'gpu' and s1['size'] == 256 and s1['tex'] == s1['ours'] != s1['level'] == tex0
check(ok, 'on: our 256 px cubemap (GPU) in the SkyRenderer, the level\'s kept aside')
if s1 and len(e1) == 33:
    print('  morning: light %s colour %s sky light %s fog %s, %.1f ms' % (s1['light'], s1['colour'], s1['ambient'], s1['fog'], s1['ms']))
    check(angle(e1[8:11], sun) < 0.2 and angle(s1['light'], sun) < 0.2, 'the light comes from where 09:00, heading 90, height 55 puts the sun')
    check(max(abs(a - b) for a, b in zip(e1[5:8], s1['colour'])) < 2e-3 and max(abs(a - b) for a, b in zip(e1[11:14], s1['ambient'])) < 2e-3
          and max(abs(a - b) for a, b in zip(e1[22:25], s1['fog'])) < 2e-3, 'env: the sun\'s light (5-7), the sky light (11-13), the fog (22-24) written')
    check(abs(e1[4] + math.pi) < 1e-3 and e1[19] == 1 and e1[21] == 1 and min(s1['colour']) > 0.3, 'the cubemap unrotated (4 = -pi), exposure as the day levels\', a day light')
    check(all(abs(a - b) < 1e-6 for i, (a, b) in enumerate(zip(e0, e1)) if i not in (4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 17, 19, 20, 21, 22, 23, 24)),
          'the floats the sky does not own untouched')
mo = load_dump(os.path.join(dA, 'morning.sky'))
if check(mo is not None and np.isfinite(mo).all() and mo[..., :3].min() >= 0, 'our cubemap reads back: finite, not negative'):
    bd, bl, bn = disc(mo)
    check(angle(bd, sun) < 1.0, 'its sun\'s disc (%d texels, %.1f at most) is %.2f degrees from the light' % (bn, bl, angle(bd, sun)))
    zen = mo[2, 120:136, 120:136, :3].reshape(-1, 3).mean(0)
    check(zen[2] > 2 * zen[0], 'a blue zenith: %s' % np.round(zen, 3))
fs, fa = frame(dA, L0 + 14), frame(dA, L0 + 30)
if check(fs is not None and fa is not None, 'frames looking at the sun and away'):
    h, w = fs.shape[:2]
    lum = fs.mean(2)
    # a band 40 px over the sun (clear of the crosshair, the gun and the HUD's corner): brightest in
    # the middle, the same either side. Turned, the middle would be plain sky; mirrored, one side
    # brighter. (The tone curve flattens the glow, so the margins are small; the cubemap check above
    # is the exact one.)
    y = h // 2 - 40
    mid, left, right = (lum[y - 10:y + 10, x - 10:x + 10].mean() for x in (w // 2, w // 2 - 120, w // 2 + 120))
    check(mid > max(left, right) + 4 and abs(left - right) < 3,
          'looking along the light: the sun in the middle of the frame (%.0f against %.0f %.0f either side)' % (mid, left, right))
s2 = parse_stat(R.get((31, 'stat')))
check(s1 and s2 and s2['renders'] == s1['renders'] and s2['applies'] > s1['applies'] + 15, 'a setting that stays renders nothing again (%s renders)' % (s2 and s2['renders']))
s3 = parse_stat(R.get((40, 'stat')))
fd = frame(dA, L0 + 40)
if check(s3 is not None and fd is not None, 'sunset (17:48)'):
    print('  sunset: colour %s sky light %s fog %s' % (s3['colour'], s3['ambient'], s3['fog']))
    c = s3['colour']
    check(c[0] > 2.5 * c[1] > 0 and c[1] > c[2], 'the light: red')
    band = fd[int(fd.shape[0] * 0.25):int(fd.shape[0] * 0.5), :, :].reshape(-1, 3).mean(0)
    check(band[0] > 1.2 * band[2], 'the sky towards the sun: red over blue %s' % np.round(band))
s4, fn = parse_stat(R.get((57, 'stat'))), frame(dA, L0 + 57)
if check(s4 is not None and fn is not None, 'night (23:00)'):
    moon = [-v for v in sun_dir(*NIGHT)]
    check(s4['night'] == 1 and angle(s4['light'], moon) < 0.2 and s4['light'][1] > 0.3, 'the light is the moon, up')
    check(fn.mean() < 0.6 * fa.mean(), 'the frame darker than the morning\'s, the same way (%.0f against %.0f)' % (fn.mean(), fa.mean()))
    # v92: a moonless night, pitch black: the sky (the frame's top quarter, looking 10 degrees up; its median,
    # past the HUD, the stars and the map's red beacons' glow) at most 6 of 255, the ambient passes' floor off
    top = np.median(fn[:fn.shape[0] // 4].reshape(-1, 3), 0)
    check(top.max() <= 6, 'a pitch-black night sky (%s of 255, the top quarter\'s median)' % top)
    dk = re.search(r'dark (\S+) programs (\d+)', R.get((57, 'stat')) or '')
    check(dk is not None and float(dk.group(1)) == 1 and int(dk.group(2)) >= 1,
          'the ambient passes\' constant floor off at night (%s)' % (dk.group(0) if dk else 'no "dark" in the stat'))
dk0 = re.search(r'dark (\S+) programs (\d+)', R.get((8, 'stat')) or '')
check(dk0 is not None and float(dk0.group(1)) == 0, 'and on by day, as the engine has it (%s)' % (dk0.group(0) if dk0 else 'none'))
em, _ = parse_env(R.get((62, 'env'), ''))
check(len(em) == 33 and angle(em[8:11], e0[8:11]) < 1.0, '"Level\'s sun": the light where the level\'s own sun is (%.2f degrees)' % (angle(em[8:11], e0[8:11]) if em else -1))
eo, texo = parse_env(R.get((67, 'env'), ''))
so = parse_stat(R.get((67, 'stat')))
check(eo == e0 and texo == tex0 and so and so['applied'] == 0, 'off: all 33 floats and the cubemap the level loaded')
s5, s6 = parse_stat(R.get((73, 'stat'))), parse_stat(R.get((130, 'stat')))
e6, tex6 = parse_env(R.get((130, 'env'), ''))
ch = sun_dir(*CHANGE)
ok = s5 and s6 and s6['loads'] == s5['loads'] + 1 and s6['applied'] == 1 and tex6 == s6['ours'] == s5['ours'] and s6['level'] != 0
check(ok, 'a level loaded with the sky on: ours again, the same cubemap, the new level\'s kept aside')
check(len(e6) == 33 and angle(e6[8:11], ch) < 0.2, 'its light from the setting\'s sun')
af = load_dump(os.path.join(dA, 'after.sky'))
check(af is not None and angle(disc(af)[0], ch) < 1.0, 'our cubemap alive after the load (the engine deleted the level\'s, not ours)')
e7, tex7 = parse_env(R.get((136, 'env'), ''))
s7 = parse_stat(R.get((136, 'stat')))
check(len(e7) == 33 and angle(e7[8:11], [0, 0.8192, 0.5736]) < 0.2 and abs(e7[22] - 0.82) < 1e-3 and abs(e7[23] - 0.46) < 1e-3
      and s7 and tex7 == s7['level'] != s7['ours'], 'off in the new level: minecraft_village\'s own sun, fog and cubemap')

# ---- run B: the CPU path -------------------------------------------------------------------------
dB = os.path.join(out_root, 'cpu')
B = [(2, 'sky cpu 1'), (3, 'sky on %g %g %g 1' % MORNING), (7, 'sky stat'), (8, 'sky dump ' + os.path.join(dB, 'cpu.sky')), (9, 'end')]
dB, rc, log, R = run('cpu', B)
sc = parse_stat(R.get((7, 'stat')))
check(rc == 0 and sc and sc['mode'] == 'cpu' and sc['size'] == 32 and sc['tex'] == sc['ours'] and sc['applied'] == 1,
      'run B: the CPU path draws a 32 px cubemap in its place (%s ms)' % (sc and sc['ms']))
cp = load_dump(os.path.join(dB, 'cpu.sky'))
if check(cp is not None and np.isfinite(cp).all(), 'its cubemap reads back'):
    check(angle(disc(cp)[0], sun) < 3, 'its sun where the light comes from (%.1f degrees)' % angle(disc(cp)[0], sun))
    if mo is not None:
        g = mo[..., :3].reshape(6, 32, 8, 32, 8, 3).mean((2, 4))
        dirs = np.stack([face_dirs(f, 32) for f in range(6)])
        keep = (dirs @ np.array(sun) < 0.95) & (np.abs(dirs[..., 1]) > 0.08)
        rel = np.abs(cp[..., :3] - g).max(-1) / (g.max(-1) + 1e-3)
        check(np.percentile(rel[keep], 95) < 0.08, 'and the same sky as the GPU\'s (95%% of texels within %.1f%%)' % (100 * np.percentile(rel[keep], 95)))

# ---- run C: Pause > Sky with a finger (render_run RH_TOUCH), 480x270 = UI 1920x1080 at 0.25 --------
# Pause menu (Continue, Options, Spawn, Sky, Main menu): Sky centred at (960, 587). The panel
# (sky.lua): rows of 50 + 6 from y 224, the time slider's track x 400..680 (its drag target from
# 386); v95's Rain and Fog rows under Brightness, so the presets from y 626, 48 high, 177.5 apart from
# x 70 (Sunset the third); Back centred at (597.5, 708).
def ui(x, y):
    return '%.2f %.2f' % (x * 0.25, y * 0.25)


touch = [(40, 'pause'), (60, 'down ' + ui(960, 587)), (63, 'up'),
         (75, 'down ' + ui(500, 305)), (78, 'move ' + ui(570, 305)), (81, 'move ' + ui(640, 305)), (84, 'up'),
         (95, 'down ' + ui(70 + 2 * 177.5 + 83, 650)), (98, 'up'),
         (115, 'down ' + ui(597.5, 708)), (118, 'up'), (135, 'cmd game.unpause')]
dC = os.path.join(out_root, 'panel')
os.makedirs(dC)
shutil.copy(os.path.join(assets, 'options.xml'), dC)
steps = [(54, 'sky stat'), (70, 'sky stat'), (90, 'sky stat'), (106, 'sky stat'), (108, 'shot'), (124, 'shot'), (145, 'sky stat'), (146, 'end')]
open(os.path.join(dC, 'mod.txt'), 'w').write(''.join('%d %s\n' % s for s in steps))
open(os.path.join(dC, 'touch.txt'), 'w').write(''.join('%d %s\n' % t for t in touch))
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(dC, 'mod.txt'), RH_TOUCH=os.path.join(dC, 'touch.txt'))
with open(os.path.join(dC, 'run.log'), 'w') as lf:
    rc = subprocess.run([os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(assets), dC, '400', '480', '270', 'mission:test', ''],
                        env=env, cwd=dC, stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
log = open(os.path.join(dC, 'run.log')).read()
R = {int(m.group(1)): m.group(2) for m in re.finditer(r'^mod (\d+): sky stat -> ([^\n]*)$', log, re.M)}
p0, p1, p2, p3, p4 = (parse_stat(R.get(f)) for f in (54, 70, 90, 106, 145))
check(rc == 0 and p0 and not p0['on'] and p1 and not p1['on'], 'run C: paused, Sky tapped: the panel open, the sky still the level\'s')
check(p2 and p2['on'] and p2['applied'] == 1 and angle(p2['sun'], sun_dir(22, 0, 55)) < 0.3,
      'a drag along the time slider (half its track) switches the sky on at 22:00')
check(p3 and p3['on'] and angle(p3['sun'], sun_dir(17 + 40 / 60, 0, 55)) < 0.3, 'the Sunset button: 17:40')
check(p3 and p4 and p3['on'] and p4['on'] and p4['applied'] == 1 and angle(p4['sun'], p3['sun']) < 0.01, 'Back, then playing on: the setting holds')
check(frame(dC, 108) is not None and frame(dC, 124) is not None, 'frames of the panel and the pause menu (%s)' % dC)

print('time of day: %s' % ('FAILED' if failed else 'the sky matches the light, and goes back'))
sys.exit(1 if failed else 0)
