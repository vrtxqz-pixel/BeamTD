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
# fractions of the frame: the forecourt in the canopy's shadow, the open ground in front of it
SHADE, OPEN = (0.40, 0.36, 0.70, 0.42), (0.06, 0.46, 0.30, 0.54)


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
print('rh_shadowmaps: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
