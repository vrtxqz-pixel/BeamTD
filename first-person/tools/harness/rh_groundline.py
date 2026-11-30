"""The line across the ground 4 m ahead (make render-test): the engine's normal-smoothing pass added and
normalised the G-buffer's stored normals (n * 0.5 + 0.5) for pixels nearer than 4 m, so everything that
near was lit with its normal turned about 23 degrees and the light stepped in a straight line across
the ground (native/shader_fix.h fixes the shader as the engine compiles it). The real x86_64 engine
with the shim on the Test level's street, Graphics Low with ray tracing (the phone's): the level's own
sky looking down 14 and 24 degrees, and a sunset (Pause > Sky). Checks the shader was fixed and that
no row of the ground steps in brightness across most of the frame at once.
  rh_groundline.py <render_run> <shim.so> <assets (Graphics Low)> <out-dir>"""
import os
import re
import subprocess
import sys

import numpy as np
from PIL import Image

render_run, shim, assets, out = sys.argv[1:5]
shim, assets, out = os.path.abspath(shim), os.path.abspath(assets), os.path.abspath(out)
os.makedirs(out, exist_ok=True)
rr = os.path.abspath(render_run)
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333')
W, H = 1200, 540
fails = 0


def check(ok, what):
    global fails
    print('%-86s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def run(tag, lines, frames=130):
    d = os.path.join(out, tag)
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, 'mod.txt')
    open(path, 'w').write('\n'.join(lines) + '\n')
    env['RH_MOD_SCRIPT'] = path
    logpath = os.path.join(d, 'run.log')
    with open(logpath, 'w') as lf:
        rc = subprocess.run([rr, shim, assets, d, str(frames), str(W), str(H), 'mission:test', ''], env=env, cwd=d,
                            stdout=lf, stderr=subprocess.STDOUT, timeout=1800).returncode
    log = open(logpath, errors='replace').read()
    shots = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
    return rc, log, shots


def worst_row(png):
    """The ground row (lower half) where the most 40 px column bands step the same way at once."""
    im = np.asarray(Image.open(png).convert('RGB')).astype(np.float64)
    luma = im @ np.array([0.299, 0.587, 0.114])
    h, w = luma.shape
    nb = w // 40
    bands = luma[:, :nb * 40].reshape(h, nb, 40).mean(axis=2)
    d = np.zeros_like(bands)
    d[2:h - 2] = bands[4:] - bands[:-4]
    noise = np.median(np.abs(bands[1:] - bands[:-1]), axis=0) + 0.5
    z = d / (4 * noise)
    best = (0, 0, 0.0)
    for r in range(h // 2, h - 30):
        pos, neg = int(np.sum(z[r] > 1.0)), int(np.sum(z[r] < -1.0))
        s = max(pos, neg)
        if s > best[0]:
            best = (s, r, float(np.mean(d[r])))
    return best, nb


cases = [
    ('own-14', ['+5 sky off', '+80 tp 21 1.8 -10', '+82 sky view 180 -14', '+120 shot', '+121 end']),
    ('own-24', ['+5 sky off', '+80 tp 21 1.8 -10', '+82 sky view 180 -24', '+120 shot', '+121 end']),
    ('sunset-14', ['+5 sky on 17.8 90 55 1', '+80 tp 21 1.8 -10', '+82 sky view 180 -14', '+120 shot', '+121 end']),
]
for tag, lines in cases:
    rc, log, shots = run(tag, lines)
    check(rc == 0 and len(shots) == 1, '%s: the level ran and the frame was saved (rc %d)' % (tag, rc))
    check('normal smoothing shader' in log and 'fixed' in log, '%s: the engine\'s normal-smoothing shader fixed as it compiled' % tag)
    if not shots:
        continue
    png = os.path.splitext(shots[0])[0] + '.png'
    Image.open(shots[0]).save(png)
    (bands, row, mean), nb = worst_row(png)
    print('  %s: the most column bands stepping together: %d of %d at row %d (mean step %+.1f)' % (tag, bands, nb, row, mean))
    # the bug, the v78 shim on these frames: 16-17 of 30 bands at the 4 m row (19-25 on other views); fixed: 7-10
    check(bands < 13, '%s: no line across the ground (%d of %d bands step at once)' % (tag, bands, nb))
print('rh_groundline: %s' % ('all checks passed' if not fails else '%d failed' % fails))
sys.exit(1 if fails else 0)
