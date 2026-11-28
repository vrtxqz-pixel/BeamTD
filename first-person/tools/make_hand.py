#!/usr/bin/env python3
"""Draws the grab hand the HUD shows over something that can be grabbed (assets/ui/fp/hand.png):
an open hand with spread fingers in a white outline (a soft dark edge keeps it readable on
bright walls), 50 x 64 like PC's crosshair hand. Our own drawing: Teardown's file stays out
of git and the APK (skill NEXT-CHAT.md, user rules).
Run: python3 tools/make_hand.py [out.png]"""
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

W, H, S = 50, 64, 8  # size and supersampling
STROKE = 2.4         # white line, px at 1x


def bar(mask, cx, base, length, width, angle):
    """A finger: a rounded bar `length` long rising from (cx, base), turned `angle` degrees
    about its base (positive leans left)."""
    layer = Image.new("L", mask.size, 0)
    r = width / 2
    ImageDraw.Draw(layer).rounded_rectangle([(cx - r) * S, (base - length) * S, (cx + r) * S, (base + r) * S], radius=r * S, fill=255)
    layer = layer.rotate(angle, center=(cx * S, base * S), resample=Image.BICUBIC)
    mask.paste(255, (0, 0), layer)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "assets/ui/fp/hand.png"
    mask = Image.new("L", (W * S, H * S), 0)
    ImageDraw.Draw(mask).rounded_rectangle([15 * S, 31 * S, 40 * S, 58 * S], radius=8 * S, fill=255)  # palm
    for cx, length, width, angle in ((18.0, 24, 5.6, 13), (24.2, 28, 5.8, 4), (30.4, 26, 5.6, -5), (36.0, 20, 5.2, -15)):
        bar(mask, cx, 36, length, width, angle)
    bar(mask, 18.5, 47, 17, 6.2, 52)  # thumb, out to the left
    grow = int(STROKE * S) * 2 + 1
    outer = mask.filter(ImageFilter.MaxFilter(grow))
    line = ImageChops.subtract(outer, mask.filter(ImageFilter.MinFilter(5)))
    shadow = outer.filter(ImageFilter.MaxFilter(int(1.6 * S) * 2 + 1)).filter(ImageFilter.GaussianBlur(1.2 * S))
    shadow = ImageChops.subtract(shadow, mask.filter(ImageFilter.MinFilter(int(1.2 * S) * 2 + 1)))  # hollow inside
    img = Image.new("RGBA", mask.size, (0, 0, 0, 0))
    img.paste((15, 15, 20, 120), (0, 0), shadow)
    img.paste((255, 255, 255, 255), (0, 0), line)
    img.resize((W, H), Image.LANCZOS).save(out, optimize=True)
    print("make_hand: wrote", out)


if __name__ == "__main__":
    main()
