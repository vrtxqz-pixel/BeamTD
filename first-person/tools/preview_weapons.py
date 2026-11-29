#!/usr/bin/env python3
"""Draw the quads printed by preview_weapons over a background frame.
Usage: preview_weapons | preview_weapons.py <background.jpg> <out-dir>"""
import os, sys
from PIL import Image, ImageDraw

bg = Image.open(sys.argv[1]).convert('RGB').resize((1280, 576))
out = sys.argv[2]
os.makedirs(out, exist_ok=True)
img = name = None


def flush():
    if img is not None:
        dr = ImageDraw.Draw(img)
        cx, cy = 640, 288
        dr.rectangle((cx - 2, cy - 2, cx + 2, cy + 2), fill=(255, 255, 255))
        img.save('%s/%s.png' % (out, name))


for line in sys.stdin:
    p = line.split()
    if p[0] == 'frame':
        flush()
        name, img = p[1], bg.copy()
        draw = ImageDraw.Draw(img)
    elif p[0] == 'q':
        v = list(map(float, p[1:9]))
        draw.polygon([(v[0], v[1]), (v[2], v[3]), (v[4], v[5]), (v[6], v[7])], fill=tuple(map(int, p[9:12])))
flush()
