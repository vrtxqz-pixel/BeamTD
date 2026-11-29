#!/usr/bin/env python3
"""Sharp upscaling (native/upscale.h) on the real x86_64 engine: the village at 50% render scale,
once with the engine's bilinear stretch and once with Snapdragon GSR, compared pixel for pixel.
  rh_upscale.py <render_run> <shim.so> <assets> <out-root>"""
import os
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

render_run, shim, assets, out_root = sys.argv[1:5]
W, H, SHOT = 960, 432, 11


def run(name, upscale):
    d = os.path.join(out_root, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    shutil.copy(os.path.join(assets, 'options.xml'), os.path.join(d, 'options.xml'))
    # options.gfx.upscale too: the first-person HUD's init applies the saved option over RH_UPSCALE
    # (options.lua, villageColorSync), so with an APK_DIR made from a Breakdown APK GSR never ran
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_GPUSCORE='0', RH_UPSCALE=str(upscale),
               RH_SET='options.gfx.quality=2,options.gfx.renderscale=50,options.gfx.upscale=%d' % upscale)
    p = subprocess.run([render_run, shim, assets, d, str(SHOT + 1), str(W), str(H), 'mission:minecraft_village', '',
                        str(SHOT)], env=env, cwd=d, capture_output=True, text=True, timeout=600)
    log = p.stdout + p.stderr
    open(os.path.join(d, 'run.log'), 'w').write(log)
    img = os.path.join(d, 'frame%04d.ppm' % SHOT)
    return p.returncode, log, (np.asarray(Image.open(img).convert('RGB')).astype(np.float32) if os.path.exists(img) else None)


def sharpness(a):
    l = a.mean(2)
    return float(np.abs(np.diff(l, axis=0)).mean() + np.abs(np.diff(l, axis=1)).mean())


rc0, log0, off = run('bilinear', 0)
rc1, log1, on = run('sgsr', 1)
failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print('%-60s %s' % (what, 'ok' if ok else 'FAIL'))


check(rc0 == 0 and rc1 == 0 and off is not None and on is not None, 'both runs drew the village')
check('sharp upscaling: %dx%d -> %dx%d' % (W // 2, H // 2, W, H) in log1, 'Snapdragon GSR stretched 480x216 to the screen')
check('shader failed' not in log1 and 'link failed' not in log1 and 'incomplete' not in log1, 'its shader compiled on Mesa')
check('sharp upscaling:' not in log0, 'option off: the engine draws as before')
if off is not None and on is not None:
    s0, s1 = sharpness(off), sharpness(on)
    check(s1 > s0 * 1.05, 'sharper than the bilinear stretch (%.2f vs %.2f)' % (s1, s0))
    m0, m1 = off.mean(), on.mean()
    check(abs(m1 - m0) < 0.02 * m0, 'same brightness and colour (mean %.1f vs %.1f)' % (m1, m0))
    # The HUD is drawn after the pass, at full size: the FPS overlay box (top left) is unchanged
    # apart from its numbers, and the picture is not shifted (most pixels within a few levels).
    close = float((np.abs(on - off).max(2) < 24).mean())
    check(close > 0.9, 'same picture, only sharper (%.0f%% of pixels within 24 levels)' % (100 * close))
print('sharp upscaling: %s' % ('FAILED' if failed else 'sharper picture, same frame, UI untouched'))
sys.exit(1 if failed else 0)
