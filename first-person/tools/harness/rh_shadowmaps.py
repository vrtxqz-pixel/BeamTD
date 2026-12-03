"""Shadow maps, matte materials and the volume's box on a large BeamNG map (Pepper Valley: its gas station)
in the real x86_64 engine through the shim (v85, native/shadowmap_gl.h, native/shader_fix.h):
  - the engine's sun pass, traced ambient pass and volume marches are patched as they compile;
  - Options > Graphics > Shadow maps On: the canopy's shadow darkens the forecourt under it against the open
    ground beside it, which stays as it was (no acne); High: 2048 maps; the casters drawn are counted;
  - Ray tracing on: the sun still lights the ground (v85's first build put the maps on the engine's blue-noise
    texture unit and GL refused the traced sun pass's draw) and the shadow is there too.
Frames go to <out-dir>/*/ as PPM and PNG.
  rh_shadowmaps.py <render_run> <shim.so> <assets, ray tracing off> <assets, ray tracing on> <out-dir> <mod folder>
<mod folder>: beam_level.py --mod output of Pepper Valley (not in git); without it the test is skipped."""
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time

import numpy as np

render_run, shim, assets_off, assets_on, out = sys.argv[1:6]
modfolder = sys.argv[6] if len(sys.argv) > 6 else ''
mesh = os.path.join(modfolder, 'map', 'level.bmap') if modfolder else ''
try:
    mid = json.load(open(os.path.join(modfolder, 'mod.json')))['id'] if modfolder else ''
except (OSError, ValueError, KeyError):
    mid = ''
if not mesh or not os.path.exists(mesh) or mid != 'beamng-peppervalley':
    print('shadow maps: no Pepper Valley map mod given, skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
EYE, AT = (-1398.0, 121.5, 1332.0), (-1380.0, 118.4, 1348.0)  # the forecourt and the canopy over it
# fractions of the frame: the forecourt in the canopy's shadow, the open ground in front of it (below the
# FPS overlay's panel, which v89's GPU and car-physics lines bring down to about 0.51)
SHADE, OPEN = (0.40, 0.36, 0.70, 0.42), (0.06, 0.53, 0.30, 0.61)


def level_assets(src, tag):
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
    for p in ('bmap_view.txt', 'sb_damage.txt'):
        if os.path.exists(os.path.join(files, p)):
            os.remove(os.path.join(files, p))
    shutil.copy(os.path.join(adir, 'options.xml'), d)
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    t0 = time.time()
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([rr, shim, adir, d, str(frames), '640', '360', 'mission:beammap', ''], env=env, cwd=d,
                            stdout=lf, stderr=subprocess.STDOUT, timeout=5400).returncode
    log = open(os.path.join(d, 'run.log'), errors='replace').read()
    shots = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
    try:
        from PIL import Image
        for p in shots:
            Image.open(p).save(os.path.splitext(p)[0] + '.png')
    except ImportError:
        pass
    print('%s: %d frames in %.0f s' % (tag, frames, time.time() - t0))
    return rc, log, shots


def lum(path, box):
    """Mean linear luminance of a region of a PPM frame."""
    with open(path, 'rb') as f:
        data = f.read()
    m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\s', data)
    w, h = int(m.group(1)), int(m.group(2))
    a = np.frombuffer(data[m.end():m.end() + w * h * 3], dtype=np.uint8).reshape(h, w, 3).astype(np.float64) / 255.0
    x0, y0, x1, y1 = box
    r = a[int(y0 * h):int(y1 * h), int(x0 * w):int(x1 * w)] ** 2.2
    return float((r @ [0.2126, 0.7152, 0.0722]).mean())


def mod(log, frame, start):
    for line in log.splitlines():
        if line.startswith('mod +%d: %s' % (frame, start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


fails = 0


def check(ok, what):
    global fails
    print('%-110s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


hd = math.degrees(math.atan2(AT[0] - EYE[0], AT[2] - EYE[2]))
pt = math.degrees(math.atan2(AT[1] - EYE[1], math.hypot(AT[0] - EYE[0], AT[2] - EYE[2])))
view = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+6 bmap view 1000 1', '+8 tp %.1f %.1f %.1f' % (EYE[0], EYE[1] - 1.65, EYE[2]),
        '+11 sky view %.1f %.1f' % (hd, pt), '+28 sky view %.1f %.1f' % (hd, pt)]
lines = view + ['+9 shadowmaps 0', '+40 shot', '+41 shadowmaps 1', '+70 shadowmaps stat', '+71 shot',
                '+72 shadowmaps 2', '+100 shadowmaps stat', '+101 shot', '+104 end']
rc, log, shots = run('rt-off', level_assets(assets_off, 'off'), lines, 110)
check(rc == 0 and 'mod: level running' in log and len(shots) == 3, 'Ray tracing off: the map runs, three frames (rc %d, %d frames)' % (rc, len(shots)))
check('shadow maps: the sun pass is program' in log and 'sun shadow maps' in log,
      "the engine's sun pass is patched for the shadow maps and found when it links")
check("rays skip the voxel volume's box" in log, "the engine's volume marches test the volume's box first")
on, high = mod(log, 70, 'shadowmaps stat'), mod(log, 100, 'shadowmaps stat')
mm = re.search(r'mode 1 sun (\d+) res (\d+) cascades (\d+) draws (\d+) inst (\d+) chunks (\d+)', on)
check(bool(mm) and int(mm.group(1)) > 0 and int(mm.group(2)) == 1024 and int(mm.group(3)) >= 1 and int(mm.group(4)) > 0,
      'On: 1024 maps, the canopy, the forecourt and the terrain drawn into them: %s' % on[:90])
check(' res 2048 ' in high, 'High: 2048 maps: %s' % high[:60])
if len(shots) == 3:
    r = [lum(p, SHADE) / max(lum(p, OPEN), 1e-6) for p in shots]
    o = [lum(p, OPEN) for p in shots]
    print('   forecourt / open ground: off %.2f, on %.2f, high %.2f; open ground %.3f, %.3f, %.3f' % (r[0], r[1], r[2], o[0], o[1], o[2]))
    check(r[1] < 0.8 * r[0] and r[2] < 0.8 * r[0], "the canopy's shadow darkens the forecourt under it (On and High)")
    check(abs(o[1] / o[0] - 1) < 0.15, 'the open ground beside it stays as it was (no self-shadowing acne)')
lines = view + ['+9 shadowmaps 1', '+60 shadowmaps stat', '+61 shot', '+64 end']
rc, log2, shots2 = run('rt-on', level_assets(assets_on, 'on'), lines, 70)
check(rc == 0 and len(shots2) == 1, 'Ray tracing on: the map runs (rc %d)' % rc)
check('ambient occlusion: the traced ambient pass is program' in log2, 'its traced ambient pass is patched for screen-space AO on BeamNG maps')
if shots2 and len(shots) == 3:
    on_open, off_open = lum(shots2[0], OPEN), lum(shots[1], OPEN)
    r2 = lum(shots2[0], SHADE) / max(on_open, 1e-6)
    print('   ray tracing on: open ground %.3f (off %.3f), forecourt / open %.2f' % (on_open, off_open, r2))
    check(0.8 < on_open / max(off_open, 1e-6) < 1.25, 'the sun lights the ground with Ray tracing on as with it off (its pass draws)')
    check(r2 < 0.8 * r[0], "and the canopy's shadow is there too")


def darker(off, other, box):
    """Pixels of a box that other's frame has darker than the Off frame (linear luminance, > 0.01)."""
    from PIL import Image
    a = [np.asarray(Image.open(os.path.splitext(p)[0] + '.png').convert('RGB')).astype(np.float64) / 255.0 for p in (off, other)]
    h, w = a[0].shape[:2]
    x0, y0, x1, y1 = box
    lum = [(im[int(y0 * h):int(y1 * h), int(x0 * w):int(x1 * w)] ** 2.2) @ [0.2126, 0.7152, 0.0722] for im in a]
    return int(((lum[0] - lum[1]) > 0.01).sum())


# v86 (the phone: "the shadow map render distance is too low", "shadow map works only in level own sky"):
# four maps out to the draw distance; shadows under Pause > Sky; back after a pending GL error or lost objects
lines = view + ['+9 shadowmaps 2', '+30 shadowmaps stat', '+31 sky on 15 180 50 1', '+58 shadowmaps stat', '+59 shot',
                '+60 shadowmaps 0', '+86 shot', '+87 sky off', '+89 shadowmaps glerror', '+89 shadowmaps 1', '+115 shadowmaps stat',
                '+116 shot', '+117 shadowmaps lose', '+140 shadowmaps stat', '+141 shot', '+143 end']
rc, log3, shots3 = run('v86', level_assets(assets_off, 'off'), lines, 145)
check(rc == 0 and len(shots3) == 4, 'v86 run: the map runs, four frames (rc %d, %d frames)' % (rc, len(shots3)))
high, sky = mod(log3, 30, 'shadowmaps stat'), mod(log3, 58, 'shadowmaps stat')
check(' res 2048 ' in high and ' maps 4 far 800 status 1' in high, 'High on a map drawn to 1000 m: four maps to 800 m (v85: three to 220): %s' % high[-40:])
check(' maps 4 far 800 status 1' in sky, 'Pause > Sky at 15:00: the shadow maps on, from its sun: %s' % sky[-60:])
if len(shots3) == 4:
    n = darker(shots3[1], shots3[0], (0.2, 0.12, 1.0, 0.75))
    print('   Pause > Sky 15:00: %d pixels darker with the shadow maps than without' % n)
    check(n > 3000, "and they shade the frame under Pause > Sky's sun as under the level's")
    r3 = [lum(p, SHADE) / max(lum(p, OPEN), 1e-6) for p in shots3[2:]]
    print('   forecourt / open ground: after a pending GL error %.2f, after losing the maps %.2f (On, first run %.2f)' % (r3[0], r3[1], r[1] if len(shots) == 3 else -1))
    check(r3[0] < 0.85 and r3[1] < 0.85, 'after a pending GL error and after losing their GL objects the shadow maps come back')
check(' res 1024 ' in mod(log3, 115, 'shadowmaps stat') and ' status 1' in mod(log3, 140, 'shadowmaps stat') and 'the GL context was lost' in log3,
      'a pending GL error is not taken for a refusal (v85: off until a restart); lost maps are made again')
# Far shadows: the gas station from about 330 m and 45 m up, High against High capped at v85's 220 m
fx, fz = EYE[0] - AT[0], EYE[2] - AT[2]
fl = math.hypot(fx, fz)
FAR = (AT[0] + fx / fl * 330.0, AT[1] + 45.0, AT[2] + fz / fl * 330.0)
fhd = math.degrees(math.atan2(AT[0] - FAR[0], AT[2] - FAR[2]))
fpt = math.degrees(math.atan2(AT[1] - FAR[1], math.hypot(AT[0] - FAR[0], AT[2] - FAR[2])))
far_view = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+4 bmap ground %.1f %.1f' % (FAR[0], FAR[2]), '+6 bmap view 1000 1',
            '+11 sky view %.1f %.1f' % (fhd, fpt), '+28 sky view %.1f %.1f' % (fhd, fpt)]
# held up there: put back every frame, the player never lands (a fall from 45 m kills)
far_view += ['+%d tp %.1f %.1f %.1f' % (f, FAR[0], FAR[1] - 1.65, FAR[2]) for f in range(8, 122)]
# High to 800 m, capped at v85's 220 m, to 800 m again: the auto exposure drifts one way, a shadow comes and goes
lines = far_view + ['+9 shadowmaps 2', '+60 shadowmaps stat', '+61 shot', '+62 shadowmaps far 200', '+90 shadowmaps stat', '+91 shot',
                    '+92 shadowmaps far 0', '+120 shot', '+122 end']
rc, log4, shots4 = run('far', level_assets(assets_off, 'off'), lines, 125)
check(rc == 0 and len(shots4) == 3, 'far view: the map runs, three frames (rc %d)' % rc)


def mean_lum(path, box):
    """Mean linear luminance of a box, the crosshair's black dot and white rim left out."""
    from PIL import Image
    a = np.asarray(Image.open(os.path.splitext(path)[0] + '.png').convert('RGB')).astype(np.float64) / 255.0
    h, w = a.shape[:2]
    x0, y0, x1, y1 = box
    v = ((a[int(y0 * h):int(y1 * h), int(x0 * w):int(x1 * w)] ** 2.2) @ [0.2126, 0.7152, 0.0722]).ravel()
    v = v[(v > 0.02) & (v < 0.9)]
    return float(v.mean()) if v.size else 0.0


if len(shots4) == 3:
    # the forecourt under the canopy against the sand beside it, 333 m ahead (the crosshair is on it)
    shade, sand = (0.470, 0.488, 0.530, 0.508), (0.40, 0.52, 0.46, 0.55)
    k = [mean_lum(p, shade) / max(mean_lum(p, sand), 1e-6) for p in shots4]
    print('   the gas station from %.0f m, forecourt / sand: to 800 m %.3f, capped at 220 m (v85) %.3f, to 800 m again %.3f' % (
        math.dist(FAR, AT), k[0], k[1], k[2]))
    check(' maps 4 far 800 ' in mod(log4, 60, 'shadowmaps stat') and ' maps 3 far 220 ' in mod(log4, 90, 'shadowmaps stat'),
          'the cap to 220 m leaves the three near maps')
    check(k[0] < 0.92 * k[1] and k[2] < 0.92 * k[1], "330 m away the canopy's shadow is drawn by the far map (v85 drew none there)")

# v87, the v86 phone report "some random shadow appears": open desert with low bushes, the camera 12 m up
# looking down towards the level's sun (as the car camera did), the terrain alone casting. Drawn a level
# coarser than the view (v85, v86), the terrain lay above the ground in every dip and rut, and the ground
# there shadowed itself in dark streaks and blobs: 1.4% of this box on High against Off, none since.
DESERT = (-1510.0, 116.45, 1338.0)  # ground at the spot; nothing but low bushes within 60 m
dcam = (DESERT[0], DESERT[1] + 12.0, DESERT[2] - 17.0)  # 17 m short of it towards -z: looking along +z
desert = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+6 bmap view 1000 1', '+11 sky view 0 -35', '+28 sky view 0 -35']
desert += ['+%d tp %.2f %.2f %.2f' % (f, dcam[0], dcam[1] - 1.65, dcam[2]) for f in range(8, 112)]
lines = desert + ['+9 shadowmaps casters 1', '+9 shadowmaps 0', '+40 shot', '+41 shadowmaps 2', '+70 shadowmaps stat', '+71 shot',
                  '+72 shadowmaps 1', '+100 shadowmaps stat', '+101 shot', '+102 shadowmaps unpatch', '+106 shadowmaps stat', '+108 end']
rc, log5, shots5 = run('desert', level_assets(assets_off, 'off'), lines, 112)
check(rc == 0 and len(shots5) == 3, 'open desert: the map runs, three frames (rc %d)' % rc)


def dark_share(off, other, box=(0.18, 0.5, 0.56, 0.95), ratio=0.75):
    """The share of a box at least a quarter darker than with shadow maps Off (the weapon and HUD left out)."""
    from PIL import Image
    a, b = [np.asarray(Image.open(os.path.splitext(p)[0] + '.png').convert('RGB')).astype(np.float64) @ [0.2126, 0.7152, 0.0722]
            for p in (off, other)]
    h, w = a.shape
    y0, y1, x0, x1 = int(box[1] * h), int(box[3] * h), int(box[0] * w), int(box[2] * w)
    return float((b[y0:y1, x0:x1] < ratio * np.maximum(a[y0:y1, x0:x1], 1.0)).mean())


if len(shots5) == 3:
    st = mod(log5, 70, 'shadowmaps stat')
    sh, so = dark_share(shots5[0], shots5[1]), dark_share(shots5[0], shots5[2])
    print('   open desert, the terrain alone casting: %.2f%% of the ground darker on High, %.2f%% on On (v86: 1.36%%, 0.07%%)' % (100 * sh, 100 * so))
    check(' status 1 ' in st and ' inst 0 ' in st and ' chunks 0 ' not in st, 'the terrain alone is drawn into the maps (%s)' % st[:60])
    check(sh < 0.004 and so < 0.004, 'the terrain casts no stray shadow on open ground, High and On (v86: dark streaks and blobs)')
    # v88: the overlay's line - the engine draws its sun pass with the patched program, the sun's height
    # (the level's sun: 0, 0.819, 0.574, 55 degrees); a sun pass without the patch is named, not "4 maps"
    el = re.search(r' el (-?[\d.]+) last (-?\d+) plain (\d+)', st)
    check(el is not None and abs(float(el.group(1)) - 55.0) < 0.5 and el.group(2) == '1' and el.group(3) == '0',
          "the engine draws its sun pass patched; the sun's height for the overlay: %s" % (el.group(0) if el else '-'))
    un = mod(log5, 106, 'shadowmaps stat')
    check(' status 6 ' in un and ' last -1 ' in un and ' plain 0' not in un,
          'a sun pass left without the patch is told apart: off, "not patched" (%s)' % un[un.find('status'):][:40])
# v91: at night the light is the moon, 1/80 of the sun's (native/daylight.h): shadows too faint to see, so the
# maps rest (status 7, the overlay's "too dim"), and come back with the sun
lines = view + ['+9 shadowmaps 2', '+10 sky on 23 180 50 1', '+40 shadowmaps stat', '+41 sky on 15 180 50 1', '+70 shadowmaps stat',
                '+72 end']
rc, log6, shots6 = run('night', level_assets(assets_off, 'off'), lines, 74)
night, back = mod(log6, 40, 'shadowmaps stat'), mod(log6, 70, 'shadowmaps stat')
check(rc == 0 and ' status 7 ' in night and ' cascades 0 ' in night,
      'Pause > Sky at 23:00: the maps rest under the moonlight, too dim for shadows (%s)' % night[night.find('status'):][:40])
check(' maps 4 far 800 status 1' in back, 'and at 15:00 they are drawn again (%s)' % back[-50:])
print('rh_shadowmaps: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
