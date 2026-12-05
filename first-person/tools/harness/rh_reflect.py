#!/usr/bin/env python3
"""v94: reflections on a BeamNG map (native/shader_fix.h REFL): the engine's reflection pass traces the voxel volume,
which a BeamNG map does not fill, so the cars reflected only the sky there. With Ray tracing on, the pass now marches
a shiny pixel's (`material.g` above uFpSsr.w) missed ray against the depth buffer. The car (SB_CAR) parked by Grid Map's wall,
seen from its side, its front three-quarters and its rear three-quarters, each view shot with the screen-space
rays off ("shadowmaps ssr 0") and on in turn: the patched pass compiled and found, and the car's paint and glass
changed (from behind) while the sky did not. Frames: <out>/run/*.png and <out>/compare.png (off, on, the
difference x 8).
  rh_reflect.py <render_run> <shim.so> <assets> <out-dir> <mod folder> <car.sbc> [W H]"""
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
modfolder = sys.argv[5] if len(sys.argv) > 5 else ''
car = sys.argv[6] if len(sys.argv) > 6 else ''
W, H = (sys.argv[7], sys.argv[8]) if len(sys.argv) > 8 else ('800', '360')
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')) or not car:
    print('reflections on a BeamNG map: no map mod or car given (BMAP_MOD=..., SB_CAR=...), skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets, modfolder = os.path.abspath(assets), os.path.abspath(modfolder)
mesh = os.path.join(modfolder, 'map', 'level.bmap')
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
carname = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', carname + '.sbc'))
for f in ('sb_camera.txt', 'bmap_view.txt'):
    if os.path.exists(os.path.join(files, f)):
        os.remove(os.path.join(files, f))

d = os.path.join(out, 'assets')
shutil.rmtree(d, ignore_errors=True)
for root, dirs, fs in os.walk(assets):
    rel = os.path.relpath(root, assets)
    os.makedirs(os.path.join(d, rel), exist_ok=True)
    for f in fs:
        os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(d, rel, f))
shutil.copy(os.path.join(modfolder, 'map', 'scene.bin'), os.path.join(d, 'bin', 'beammap.bin'))

# Grid Map's wall at x 119.8, z 200.0 facing (-0.70, 0.72): the car parked 9 m in front of it, nose to it
# (heading 135.8: forward (0.70, -0.72), its side (0.72, 0.70)). A view: the player's feet and where they look.
X0, Z0, YAW = 112.6, 207.4, -0.7714
# rear34: behind the car's rear corner, over its roof to the wall: its rays land on the screen
VIEWS = [('side', (X0 + 0.72 * 4.5, Z0 + 0.70 * 4.5), 225.8, -14),
         ('front34', (X0 + 0.70 * 4.0 + 0.72 * 2.5, Z0 - 0.72 * 4.0 + 0.70 * 2.5), 290.0, -16),
         ('rear34', (X0 - 0.70 * 3.2 + 0.72 * 1.8, Z0 + 0.72 * 3.2 + 0.70 * 1.8), 145.8, -10)]
lines = ['+2 bmap load ' + mesh, '+3 bmap spawn', '+20 sb spawn %s %.2f 0 %.2f %.4f' % (carname, X0, Z0, YAW)]
f = 70
# Per view the exposure settles 60 frames, then the rays off and on in turn, 12 frames each, NAVG times, shot at
# each one's 10th frame: averaged, and interleaved so the rifle's sway and the glass's dither fall on both alike.
SETTLE, SEG, NAVG = 60, 12, 6
status = {}
for name, (x, z), head, pitch in VIEWS:
    lines += ['+%d tp %.2f 2 %.2f' % (f, x, z), '+%d sky view %.1f %d' % (f + 1, head, pitch)]
    g = f + SETTLE
    for k in range(2 * NAVG):
        lines += ['+%d shadowmaps ssr %d' % (g, k % 2), '+%d shot' % (g + SEG - 2)]
        if k == 1:
            status[name] = g + SEG - 4
            lines += ['+%d shadowmaps ssr' % status[name]]
        g += SEG
    f = g + 4
lines += ['+%d end' % (f + 2)]
run = os.path.join(out, 'run')
shutil.rmtree(run, ignore_errors=True)
os.makedirs(run)
shutil.copy(os.path.join(d, 'options.xml'), run)
p = os.path.join(run, 'options.xml')
open(p, 'w').write(re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read()))  # no FPS box
open(os.path.join(run, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(run, 'mod.txt'))
with open(os.path.join(run, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, d, run, str(f + 10), W, H, 'mission:beammap', ''], env=env, cwd=run, stdout=lf,
                        stderr=subprocess.STDOUT, timeout=5400).returncode
log = open(os.path.join(run, 'run.log'), errors='replace').read()
shots = re.findall(r'render_run: saved (\S+)', log)

fails = 0


def check(ok, what):
    global fails
    print('%-110s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(frame, start):
    for line in log.splitlines():
        if line.startswith('mod +%d: %s' % (frame, start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


check(rc == 0 and mod(2, 'bmap load').startswith('loaded'), 'Grid Map loads (rc %d): %s' % (rc, mod(2, 'bmap load')[:60]))
check('slot 0' in mod(20, 'sb spawn'), 'the car parks by the wall: %s' % mod(20, 'sb spawn')[:90])
check('screen-space reflections for BeamNG maps' in log and 'reflections: the reflection pass is program' in log,
      'the reflection pass is patched as it compiles and its program found')
check('our fix does not compile' not in log, 'every fixed engine shader compiles (Mesa)')
check(len(shots) == 2 * NAVG * len(VIEWS), '%d frames saved' % len(shots))
try:
    import numpy as np
    from PIL import Image
except ImportError:
    Image = None


def changed(a, b, box=None):  # the share of pixels 6+ levels apart (the brightest channel)
    d = np.abs(a - b).max(axis=2)
    if box:
        d = d[box[1]:box[3], box[0]:box[2]]
    return float((d >= 6).mean())


if Image and len(shots) == 2 * NAVG * len(VIEWS):
    pics = [np.asarray(Image.open(s).convert('RGB'), dtype=np.float32) for s in shots]
    for s in shots:
        Image.open(s).save(os.path.splitext(s)[0] + '.png')
    h, w = pics[0].shape[:2]
    sheet = Image.new('RGB', (w * len(VIEWS), h * 3))
    for i, (name, _, _, _) in enumerate(VIEWS):
        seq = pics[2 * NAVG * i:2 * NAVG * (i + 1)]
        off_, on_ = sum(seq[0::2]) / NAVG, sum(seq[1::2]) / NAVG
        # the null: two averages each holding half the off and half the on frames, from the same stretch of time;
        # what differs between them is noise, not the rays
        null_a = (sum(seq[0::4]) + sum(seq[3::4])) / NAVG
        null_b = (sum(seq[2::4]) + sum(seq[1::4])) / NAVG
        diff = np.clip(np.abs(on_ - off_).max(axis=2, keepdims=True) * 8, 0, 255).repeat(3, axis=2)
        for row, pic in enumerate((off_, on_, diff)):
            sheet.paste(Image.fromarray(pic.astype(np.uint8)), (w * i, h * row))
        st = mod(status[name], 'shadowmaps ssr')
        check(' on 1 ' in st, '%s: the screen-space rays on: %s' % (name, st))
        c_on, c_null = changed(on_, off_), changed(null_a, null_b)
        print('%s: %.2f %% of the picture changed with the rays on, %.2f %% between mixed halves' % (name, 100 * c_on, 100 * c_null))
        # Side-on and from the front most of the car's rays leave the screen (sky, the cubemap as before): the clear
        # change is from behind, the rear window and roof over the wall ahead. Map objects reflect too (Grid Map's
        # rails), so the sky is what must stay as it was.
        if name == 'rear34':
            check(c_on > 0.004 and c_on > 2 * c_null,
                  '%s: the car\'s glass and paint reflect the map with the rays on (%.2f %% of the picture changed, %.2f %% noise)' % (name, 100 * c_on, 100 * c_null))
        sky = (off_.min(axis=2) > 170) & (off_[..., 2] > off_[..., 0] + 8)
        sky[h // 2:] = False
        base = sky.copy()
        for k in range(1, 9):  # sky above sky: not the fogged far ground on the horizon (shiny at that angle)
            sky &= np.roll(base, -k, axis=0)
        s_on = float(((np.abs(on_ - off_).max(axis=2) >= 6) & sky).sum() / max(1, sky.sum()))
        s_null = float(((np.abs(null_a - null_b).max(axis=2) >= 6) & sky).sum() / max(1, sky.sum()))
        check(sky.mean() > 0.03 and s_on < max(0.002, 2 * s_null),
              '%s: the sky is the same (%.3f %% of its %.0f %% of the picture changed)' % (name, 100 * s_on, 100 * sky.mean()))
    sheet.save(os.path.join(out, 'compare.png'))
print('rh_reflect: %d check(s) failed' % fails if fails else 'rh_reflect: all checks passed')
