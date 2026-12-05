#!/usr/bin/env python3
"""v92: the lamps' flares from above and from the side, as in the user's phone screenshots: the pickup parked at
night with its lights on, seen on foot (above its front, at its front corner, behind it braking) and through
the driving camera (sb enter, the chase camera turned round it). Each view three frames: flares off, flares at
v91's points (the harness's "flare inside": the lamps' centroids) and on the front glass (v92). For every flare
in view: its centre in the final picture (the brightest point of flares on minus off, within R px of where the
picture's own matrix puts it) against the lit lens there (the centroid of the brightest pixels within R px,
flares off), in pixels here and scaled to a 2400 x 1080 phone. Also where flare 0 lands by the engine's m0
(v91's matrix) and the flares' own matrix against the picture's. Saves the frames and crops.png (per flare:
off | v91 | v92; green + the lens, magenta x the flare). Environment: RH_W / RH_H (960 x 432); everything else
passes through (RH_SET='options.gfx...' for the phone's settings).
  rh_flarepos.py <render_run> <shim.so> <assets> <out-dir> <car.sbc> [foot|drive ...]"""
import math
import os
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

rr, shim, adir, out, car = (os.path.abspath(a) for a in sys.argv[1:6])
only = sys.argv[6:]
W, H = int(os.environ.get('RH_W', '960')), int(os.environ.get('RH_H', '432'))
PHONE = 2400.0 / W
R = max(12, int(round(28 * W / 960)))
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))

# The car faces +z (yaw pi) in the Test level's street, its headlights near z -11.8 and tail lamps near -16.6
# at 2.5 m (ground 1.6, the player's eye 1.7 m over it). A view: (name, where the player stands or None to
# drive, heading, pitch, lamps: lights signal brake reverse)
RUNS = {
    'foot': [('above', '21 1.6 -10.3', 180, -27, '1 0 0 0'), ('corner', '24.5 1.6 -10.5', 245, -14, '1 0 0 0'),
             ('behind', '21 1.6 -19.0', 0, -19, '1 0 1 0')],
    # the driving camera (the phone's): the HUD covers the lamps low in the frame, so only on request
    'drive': [('chase-front', None, 180, 5, '1 0 0 0'), ('chase-corner', None, 215, 5, '1 0 0 0'),
              ('chase-behind', None, 0, 5, '1 0 1 0')],
}
KINDS = ('v91', 'v92')  # the frames after flares off: at v91's points, on the front glass
STEP = 48


def lum(a):
    return a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114


def flare_line(log, frame):
    return re.search(r'mod \+%d: flare -> flare n (\d+) facing (\d+)[^\n]*? ndc vp ([-\d.]+) ([-\d.]+) m0 ([-\d.]+) ([-\d.]+) '
                     r'view ([-\d.]+) ([-\d.]+) picture ([-\d ]+?) known (\d) ui ([-\d ]+?) at((?: [-\d.]+)*)(?: barrel ([-\d.]+))?' % frame, log)


def unbarrel(qx, qy, a):
    """native/barrel.h inverse(): the screen point (device coordinates) the barrel pass shows q at."""
    rq = math.hypot(qx, qy)
    if a is None or a <= 0 or rq < 1e-7:
        return qx, qy
    k, r = 1.0 - 0.1 * a, rq / (1.0 - 0.1 * a)
    for _ in range(4):
        r -= (r * k + 0.05 * a * r ** 3 - rq) / (k + 0.15 * a * r * r)
    return qx * r / rq, qy * r / rq


crops = []
reuse = bool(os.environ.get('RH_REUSE'))  # measure the frames of an earlier run again, without rendering
for run, views in RUNS.items():
    if (only and run not in only) or (not only and run == 'drive'):
        continue
    d = os.path.join(out, run)
    if not reuse:
        shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d, exist_ok=True)
    shutil.copy(os.path.join(adir, 'options.xml'), d)
    # no FPS overlay (as rh_sky.py): its box covers the left lamps. RH_BARREL=1: Options > Barrel distortion
    # on (v93: the user's phone; the APK's options.xml has it off)
    p = os.path.join(d, 'options.xml')
    xml = re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read())
    if os.environ.get('RH_BARREL'):
        xml = re.sub(r'(options\.gfx\.barrel"[^>]*value=")\d+"', r'\g<1>%s"' % os.environ['RH_BARREL'], xml)
    open(p, 'w').write(xml)
    lines = ['+5 tp 21 1.6 -9', '+8 sb spawn %s 21 1.6 -14 3.14159' % name, '+10 sky on 23 90 55 1']
    if run == 'drive':
        lines.append('+30 sb enter')
    t = 40
    for v, stand, hd, pt, lamps in views:
        if stand:
            lines.append('+%d tp %s' % (t, stand))
        lines += ['+%d sb lamptest 0 %s' % (t + 1, lamps), '+%d sky view %d %d' % (t + 3, hd, pt),
                  '+%d flare off' % (t + 30), '+%d shot' % (t + 34),
                  '+%d flare inside' % (t + 35), '+%d flare on' % (t + 36), '+%d flare' % (t + 39), '+%d shot' % (t + 40),
                  '+%d flare glass' % (t + 41), '+%d flare' % (t + 44), '+%d shot' % (t + 45)]
        t += STEP
    lines.append('+%d end' % t)
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    rc = 0
    if not reuse:
        with open(os.path.join(d, 'run.log'), 'w') as lf:
            rc = subprocess.run([rr, shim, adir, d, str(t + 20), str(W), str(H), 'mission:test', ''], env=env, cwd=d,
                                stdout=lf, stderr=subprocess.STDOUT, timeout=7200).returncode
    log = open(os.path.join(d, 'run.log'), errors='replace').read()
    print('%s: rc %d, %d x %d' % (run, rc, W, H))
    shots = re.findall(r'render_run: saved (\S+frame\d+\.ppm)', log)
    for i, p in enumerate(shots):
        Image.open(p).save(os.path.join(d, 'shot%d.png' % i))
    yy, xx = np.mgrid[0:H, 0:W]
    for k, (v, stand, hd, pt, lamps) in enumerate(views):
        t = 40 + STEP * k
        ms = [flare_line(log, t + 39), flare_line(log, t + 44)]
        if not ms[1] or 3 * k + 2 >= len(shots):
            print('  %s: no flares or frames' % v)
            continue
        m = ms[1]
        f = [float(x) for x in m.groups()[2:8]]
        px = [((f[2 * j] + 1) * 0.5 * W, (1 - f[2 * j + 1]) * 0.5 * H) for j in range(3)]
        print('  %s: %s flares (%s facing); flare 0: m0 %+.1f %+.1f px, the flares\' matrix %+.1f %+.1f px from the picture\'s; '
              'viewport picture %s, ui %s' % (v, m.group(1), m.group(2), px[1][0] - px[0][0], px[1][1] - px[0][1],
                                              px[2][0] - px[0][0], px[2][1] - px[0][1], m.group(9), m.group(11)))
        img = [np.asarray(Image.open(os.path.join(d, 'shot%d.png' % (3 * k + i))).convert('RGB')).astype(np.float32) for i in range(3)]
        lo = lum(img[0])
        hi = img[0].max(axis=2)  # a lit lens by its brightest channel (a red tail lamp is dim in luminance)
        diffs = [ndimage.gaussian_filter(np.clip(lum(img[i + 1]) - lo, 0, None), 1.0) for i in range(2)]
        ndcs = [[float(x) for x in mm.group(12).split()] if mm else [] for mm in ms]
        # v93: the barrel distortion the flares went through (the shim places them where the pass shows the lamp)
        bar = [float(mm.group(13)) if mm and mm.group(13) is not None and float(mm.group(13)) >= 0 else None for mm in ms]
        if bar[1] is not None:
            print('    through the barrel distortion %.2f' % bar[1])
        for j in range(len(ndcs[1]) // 2):
            # the flare's centre: its point through the picture's matrix (it is drawn round that point; the
            # streak's row below checks it); the lens: the connected bright patch nearest that point, flares off
            # (a lit lens is white already: a flare cannot brighten it, so on minus off peaks beside it)
            res = []
            for i in range(2):
                ok = 2 * j + 1 < len(ndcs[i])
                qx, qy = unbarrel(ndcs[i][2 * j], ndcs[i][2 * j + 1], bar[i]) if ok else (0, 0)
                x0, y0 = ((qx + 1) * 0.5 * W, (1 - qy) * 0.5 * H) if ok else (-1, -1)
                res.append((x0, y0) if ok and 2 * R <= x0 < W - 2 * R and 2 * R <= y0 < H - 2 * R else None)
            if not res[1]:
                continue
            x0, y0 = res[1]
            win = (yy - y0) ** 2 + (xx - x0) ** 2 <= R * R
            if diffs[1][win].max() < 15:
                print('    flare %d at (%.0f, %.0f): not drawn (hidden, or facing away)' % (j, x0, y0))
                continue
            lab_, nlab = ndimage.label(hi >= max(150.0, 0.9 * hi[win].max()))
            ly_, lx_ = np.nonzero((lab_ > 0) & win)
            if not ly_.size:
                continue
            k_ = np.argmin((ly_ - y0) ** 2 + (lx_ - x0) ** 2)
            sel = lab_ == lab_[ly_[k_], lx_[k_]]
            ly, lx = yy[sel].mean(), xx[sel].mean()
            bx0, bx1 = xx[sel].min() - 2, xx[sel].max() + 2
            txt = []
            for i, r_ in enumerate(res):
                if not r_:
                    continue
                # the streak's row: columns beside the lens within 3 R, each its brightest row (flares on minus off)
                rows = [y for c in range(int(r_[0] - 3 * R), int(r_[0] + 3 * R))
                        if 0 <= c < W and not bx0 <= c <= bx1
                        for col in [diffs[i][int(r_[1] - R):int(r_[1] + R), c]] if col.size and col.max() >= 6
                        for y in [int(r_[1] - R) + int(np.argmax(col))]]
                streak = '%+.1f' % (np.median(rows) - r_[1]) if len(rows) >= 4 else '-'
                txt.append('%s: centre (%.1f, %.1f), streak row %s, flare - lens %+.1f %+.1f px (phone %+.0f %+.0f)' % (
                    KINDS[i], r_[0], r_[1], streak, r_[0] - lx, r_[1] - ly, (r_[0] - lx) * PHONE, (r_[1] - ly) * PHONE))
            print('    flare %d: lit lens (%d px) at (%.1f, %.1f); %s' % (j, int(sel.sum()), lx, ly, '; '.join(txt)))
            cx, cy = int(max(0, min(W - 3 * R, x0 - 1.5 * R))), int(max(0, min(H - 2 * R, y0 - R)))
            s = 240.0 / (3 * R)
            row = []
            for i in range(3):
                c = Image.fromarray(img[i][cy:cy + 2 * R, cx:cx + 3 * R].astype(np.uint8)).resize((240, 160), Image.LANCZOS)
                dr = ImageDraw.Draw(c)
                ax, ay = (lx - cx) * s, (ly - cy) * s
                dr.line([(ax - 6, ay), (ax + 6, ay)], fill=(0, 255, 0))
                dr.line([(ax, ay - 6), (ax, ay + 6)], fill=(0, 255, 0))
                if i and res[i - 1]:
                    bx, by = (res[i - 1][0] - cx) * s, (res[i - 1][1] - cy) * s
                    dr.line([(bx - 5, by - 5), (bx + 5, by + 5)], fill=(255, 0, 255))
                    dr.line([(bx - 5, by + 5), (bx + 5, by - 5)], fill=(255, 0, 255))
                row.append(c)
            lab = '%s %s, flare %d' % (run, v, j)
            for i in range(2):
                if res[i]:
                    lab += '   %s %+.0f %+.0f' % (KINDS[i], (res[i][0] - lx) * PHONE, (res[i][1] - ly) * PHONE)
            crops.append((lab + ' (phone px)', row))
if crops:
    sheet = Image.new('RGB', (3 * 244 + 4, len(crops) * 182), (24, 24, 24))
    for i, (label, row) in enumerate(crops):
        for c, im in enumerate(row):
            sheet.paste(im, (4 + c * 244, i * 182 + 18))
        ImageDraw.Draw(sheet).text((6, i * 182 + 3), label + '    off | v91 | v92', fill=(230, 230, 230))
    sheet.save(os.path.join(out, 'crops.png'))
