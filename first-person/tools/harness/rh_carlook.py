#!/usr/bin/env python3
"""v93: how a soft-body car looks, for comparing its materials before and after a change: the car parked on the
Test level's street, seen on foot by day (front and rear three-quarters, its side and wheels, through the
driver's window, the windshield from above the hood) and at night with its lamps lit (front, rear braking, rear
with the left indicator, rear with the hazards and the brake). Saves each view as <out>/<name>.png and all of
them on <out>/sheet.png. Checks only that every view rendered; the looks are for the eye.
Environment: RH_W / RH_H (1600 x 720).
  rh_carlook.py <render_run> <shim.so> <assets> <out-dir> <car.sbc>"""
import os
import re
import shutil
import subprocess
import sys

from PIL import Image, ImageDraw

rr, shim, adir, out, car = (os.path.abspath(a) for a in sys.argv[1:6])
W, H = int(os.environ.get('RH_W', '1600')), int(os.environ.get('RH_H', '720'))
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
name = os.path.splitext(os.path.basename(car))[0]
shutil.copy(car, os.path.join(files, 'softbody', name + '.sbc'))

# The car faces +z (yaw pi) at x 21, z -14 (front near z -11.8, rear near -16.6; its left, the driver's side,
# towards +x). A view: (name, where the player's feet are, heading, pitch, sky, lamps: lights signal brake reverse)
DAY, NIGHT = '13 200 50 1', '23 90 55 1'
VIEWS = [('front34', '25 1.6 -9', 225, -12, DAY, ''), ('rear34', '18.5 1.6 -19.5', 25, -12, DAY, ''),
         ('side', '23.4 1.6 -18.4', 331, -12, DAY, ''), ('wheel', '23.4 1.6 -11.4', 232, -32, DAY, ''),
         ('cabin', '23.1 1.6 -14.4', 272, -10, DAY, ''), ('hood', '21 1.6 -9.4', 180, -24, DAY, ''),
         ('n-front34', '25 1.6 -9', 225, -12, NIGHT, '1 0 0 0'), ('n-brake', '21 1.6 -20.5', 0, -12, NIGHT, '1 0 1 0'),
         ('n-left', '21 1.6 -20.5', 0, -12, NIGHT, '1 1 0 0'), ('n-hazard-brake', '21 1.6 -20.5', 0, -12, NIGHT, '1 3 1 0')]
# v93: then from the driver's seat (the inside view, "sb cam 3"): ahead, the dashboard, out of the side window
INSIDE = [('inside', 0, -6), ('inside-dash', 0, -32), ('inside-side', 80, -8)]
STEP = 30

os.makedirs(out, exist_ok=True)
shutil.copy(os.path.join(adir, 'options.xml'), out)
p = os.path.join(out, 'options.xml')
open(p, 'w').write(re.sub(r'(fpsoverlay"[^>]*value=")1"', r'\g<1>0"', open(p).read()))  # no FPS box
lines = ['+5 tp 21 1.6 -9', '+8 sb spawn %s 21 1.6 -14 3.14159' % name]
t = 40
for v, stand, hd, pt, sky, lamps in VIEWS:
    lines += ['+%d tp %s' % (t, stand), '+%d sky on %s' % (t, sky),
              '+%d sb lamptest 0 %s' % (t + 1, lamps) if lamps else '+%d sb lamptest 0' % (t + 1),
              '+%d sky view %d %d' % (t + 3, hd, pt), '+%d shot' % (t + 24)]
    t += STEP
lines += ['+%d sky on %s' % (t, DAY), '+%d sb lamptest 0' % (t + 1), '+%d sb enter' % (t + 2), '+%d sb cam 3' % (t + 3)]
for v, hd, pt in INSIDE:
    lines += ['+%d sky view %d %d' % (t + 6, hd, pt), '+%d shot' % (t + 24)]
    t += STEP
lines += ['+%d sb cam 0' % t]
VIEWS = VIEWS + [(v, '', hd, pt, DAY, '') for v, hd, pt in INSIDE]
lines.append('+%d end' % t)
open(os.path.join(out, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(out, 'mod.txt'))
with open(os.path.join(out, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, adir, out, str(t + 20), str(W), str(H), 'mission:test', ''], env=env, cwd=out,
                        stdout=lf, stderr=subprocess.STDOUT, timeout=7200).returncode
log = open(os.path.join(out, 'run.log'), errors='replace').read()
shots = re.findall(r'render_run: saved (\S+frame\d+\.ppm)', log)
print('car look: rc %d, %d of %d views, %d x %d' % (rc, len(shots), len(VIEWS), W, H))
tiles = []
for (v, *_), p in zip(VIEWS, shots):
    im = Image.open(p).convert('RGB')
    im.save(os.path.join(out, v + '.png'))
    os.remove(p)
    tiles.append((v, im))
tw, th = W // 2, H // 2
sheet = Image.new('RGB', (2 * tw, ((len(tiles) + 1) // 2) * (th + 20)), (30, 30, 30))
dr = ImageDraw.Draw(sheet)
for i, (v, im) in enumerate(tiles):
    x, y = (i % 2) * tw, (i // 2) * (th + 20)
    sheet.paste(im.resize((tw, th), Image.LANCZOS), (x, y + 20))
    dr.text((x + 6, y + 4), v, fill=(230, 230, 230))
sheet.save(os.path.join(out, 'sheet.png'))
sys.exit(0 if rc == 0 and len(shots) == len(VIEWS) else 1)
