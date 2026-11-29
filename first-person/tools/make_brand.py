#!/usr/bin/env python3
"""Breakdown branding from brand/breakdown-logo.png (white wordmark on black, from the user):
  assets/ui/menu/logo.png   the main menu's logo: the wordmark in white on transparent (alpha =
                            the picture's brightness, so the edges stay smooth), on the old
                            logo's 151 px tall canvas, drawn by menu.lua at 0.8 scale
  res/<name>.png            the launcher icon at every size the v4.2 APK has, replacing the
                            original game's: legacy icons (RGB) black with the wordmark across
                            84%; adaptive-icon foregrounds (RGBA, 108 dp) opaque black with the
                            wordmark inside the 66 dp safe circle
Usage: make_brand.py <first-person dir>     (writes assets/ui/menu/logo.png and res/)"""
import os
import sys

import numpy as np
from PIL import Image

root = sys.argv[1]
src = Image.open(os.path.join(root, 'brand', 'breakdown-logo.png')).convert('L')
a = np.asarray(src)
ys, xs = np.nonzero(a > 8)
word = src.crop((int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1))  # the wordmark, tight
ww, wh = word.size


def wordmark(width):
    """The wordmark `width` px wide: white, alpha from its brightness."""
    h = max(1, round(wh * width / ww))
    lum = word.resize((width, h), Image.LANCZOS)
    out = Image.new('RGBA', lum.size, (255, 255, 255, 0))
    out.putalpha(lum)
    return out


# Menu logo: 151 px tall like the old one, the wordmark 584 px wide, centred where its glyphs were.
logo = Image.new('RGBA', (600, 151), (255, 255, 255, 0))
w = wordmark(584)
logo.alpha_composite(w, ((600 - w.width) // 2, 71 - w.height // 2))
os.makedirs(os.path.join(root, 'assets', 'ui', 'menu'), exist_ok=True)
logo.save(os.path.join(root, 'assets', 'ui', 'menu', 'logo.png'))

# Launcher icons, by the v4.2 APK's resource file names.
LEGACY = {'9w.png': 48, 'yn.png': 72, 'FS.png': 96, 'RJ.png': 144, 'o-.png': 192}
ADAPTIVE = {'QZ.png': 108, 'zr.png': 162, 'Em.png': 216, 'Lf.png': 324, 'as.png': 432}
os.makedirs(os.path.join(root, 'res'), exist_ok=True)
for name, size in LEGACY.items():
    icon = Image.new('RGBA', (size, size), (0, 0, 0, 255))
    w = wordmark(round(size * 0.84))
    icon.alpha_composite(w, ((size - w.width) // 2, (size - w.height) // 2))
    icon.convert('RGB').save(os.path.join(root, 'res', name))
for name, size in ADAPTIVE.items():
    icon = Image.new('RGBA', (size, size), (0, 0, 0, 255))
    w = wordmark(round(size * 0.58))  # within the 66/108 safe circle with a margin
    icon.alpha_composite(w, ((size - w.width) // 2, (size - w.height) // 2))
    icon.save(os.path.join(root, 'res', name))
print('make_brand: menu logo %dx%d, %d launcher icons' % (logo.width, logo.height, len(LEGACY) + len(ADAPTIVE)))
