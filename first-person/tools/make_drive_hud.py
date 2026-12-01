#!/usr/bin/env python3
"""Artwork for the in-car driving HUD (assets/ui/fp/drive/*.png).

White images (disc, ring, chev_left/right, horn, handbrake, brake_warn, engine, abs,
camera, exit, fire, wheel) are pure white with the anti-aliasing in alpha, so
assets/ui/hud.lua tints them with UiColor. Final-colour images: pedal_gas/pedal_brake
(+ _on pressed variants), gauge (tachometer face) and strip (9-slice backdrop).
Everything is drawn at 4x and downsampled with LANCZOS (Pillow + numpy, deterministic).
Usage: make_drive_hud.py [out_dir]   (default: ../assets/ui/fp/drive)"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

S = 4  # supersampling factor
INK, CLEAR = (255, 255, 255, 255), (255, 255, 255, 0)


class Canvas:
    """RGBA canvas drawn at S x resolution in output pixels. Shape methods return boolean
    masks that combine with | & ~ and are painted with fill()/ink()/erase()."""

    def __init__(self, w, h, bg=CLEAR):
        self.w, self.h = w, h
        self.px = np.empty((h * S, w * S, 4), np.uint8)
        self.px[:] = bg
        self.X, self.Y = np.meshgrid((np.arange(w * S, dtype=np.float32) + .5) / S,
                                     (np.arange(h * S, dtype=np.float32) + .5) / S)

    def fill(self, mask, colour): self.px[mask] = colour
    def ink(self, mask): self.fill(mask, INK)
    def erase(self, mask): self.fill(mask, CLEAR)

    def disc(self, cx, cy, r): return np.hypot(self.X - cx, self.Y - cy) <= r
    def ring(self, cx, cy, r, w): return np.abs(np.hypot(self.X - cx, self.Y - cy) - r) <= w / 2

    def box(self, x0, y0, x1, y1):
        return (self.X >= x0) & (self.X <= x1) & (self.Y >= y0) & (self.Y <= y1)

    def rrect(self, x0, y0, x1, y1, r, inset=0):
        """Rounded rectangle, shrunk by `inset` (negative grows it)."""
        r = max(r - inset, 0)
        qx = np.abs(self.X - (x0 + x1) / 2) - ((x1 - x0) / 2 - inset - r)
        qy = np.abs(self.Y - (y0 + y1) / 2) - ((y1 - y0) / 2 - inset - r)
        d = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0)
        return d <= r

    def frame(self, x0, y0, x1, y1, r, w):
        """Rounded-rectangle outline stroked about the given path."""
        return self.rrect(x0, y0, x1, y1, r, -w / 2) & ~self.rrect(x0, y0, x1, y1, r, w / 2)

    def dee(self, x0, y0, x1, y1):
        """'D' shape: flat left edge, semicircular right end."""
        r = (y1 - y0) / 2
        return self.box(x0, y0, x1 - r, y1) | self.disc(x1 - r, (y0 + y1) / 2, r)

    def seg(self, a, b, w):
        (ax, ay), (bx, by) = a, b
        dx, dy = bx - ax, by - ay
        t = np.clip(((self.X - ax) * dx + (self.Y - ay) * dy) / max(dx * dx + dy * dy, 1e-9), 0, 1)
        return np.hypot(self.X - ax - t * dx, self.Y - ay - t * dy) <= w / 2

    def path(self, pts, w):
        """Polyline stroke with round joins and caps."""
        m = np.zeros(self.X.shape, bool)
        for a, b in zip(pts, pts[1:]):
            m |= self.seg(a, b, w)
        return m

    def arc(self, cx, cy, r, a0, a1, w):
        """Arc stroke with round caps; degrees run clockwise from 3 o'clock."""
        dx, dy = self.X - cx, self.Y - cy
        m = (np.abs(np.hypot(dx, dy) - r) <= w / 2) & ((np.degrees(np.arctan2(dy, dx)) - a0) % 360 <= a1 - a0)
        for a in (a0, a1):
            m |= self.disc(cx + r * np.cos(np.radians(a)), cy + r * np.sin(np.radians(a)), w / 2)
        return m

    def poly(self, pts):
        im = Image.new("L", (self.w * S, self.h * S), 0)
        ImageDraw.Draw(im).polygon([(x * S, y * S) for x, y in pts], fill=255)
        return np.asarray(im) > 0

    def image(self, centre=False):
        px = self.px
        if centre:  # centre the painted bounding box in the canvas
            ys, xs = np.nonzero(px[..., 3])
            px = np.roll(px, ((self.h * S - ys.min() - ys.max() - 1) // 2,
                              (self.w * S - xs.min() - xs.max() - 1) // 2), (0, 1))
        # RGB and alpha are filtered separately so transparent texels keep the edge colour
        # (no dark fringes when the game filters the texture).
        size = (self.w, self.h)
        img = Image.fromarray(np.ascontiguousarray(px[..., :3])).resize(size, Image.LANCZOS)
        img.putalpha(Image.fromarray(np.ascontiguousarray(px[..., 3])).resize(size, Image.LANCZOS))
        return img


def curve(start, *segs, n=24):
    """Polygon through cubic Bezier segments, each given as (control1, control2, end)."""
    pts, p = [], np.array(start, float)
    t = np.linspace(0, 1, n, endpoint=False)[:, None]
    for c1, c2, e in segs:
        p1, p2, p3 = (np.array(v, float) for v in (c1, c2, e))
        u = 1 - t
        pts += [tuple(v) for v in u ** 3 * p + 3 * u ** 2 * t * p1 + 3 * u * t ** 2 * p2 + t ** 3 * p3]
        p = p3
    return pts


# ---- white icons (128 px unless noted) ----

def chev(c, d):  # bold chevron, d = -1 for "<" and +1 for ">"
    c.ink(c.path([(64 - d * 11, 43.2), (64 + d * 11, 64), (64 - d * 11, 84.8)], 16))


def horn(c):
    xs = np.linspace(45, 74, 40)
    hh = 5.5 + 27 * ((xs - 45) / 29) ** 2.2
    bell = c.poly([(x, 64 - h) for x, h in zip(xs, hh)] + [(x, 64 + h) for x, h in zip(xs[::-1], hh[::-1])])
    c.ink(c.rrect(15, 53, 34, 75, 4) | c.box(30, 58.5, 48, 69.5) | bell | c.rrect(72, 29, 82, 99, 5)
          | c.arc(78, 64, 15.5, -40, 40, 8) | c.arc(78, 64, 29.5, -40, 40, 8))


def telltale(c, glyph):
    """Dashboard warning light: ring with a glyph inside and two concentric side arcs."""
    c.ink(c.ring(64, 64, 33, 7.5) | c.arc(64, 64, 45.5, 140, 220, 7.5) | c.arc(64, 64, 45.5, -40, 40, 7.5))
    glyph(c)


def glyph_p(c):
    x, y, t = 51, 44, 9  # stem left/top edge, stroke
    bowl = c.dee(x, y, x + 26, y + 26) & ~c.dee(x + t, y + t, x + 26 - t, y + 26 - t)
    c.ink(c.box(x, y, x + t, y + 40) | bowl)


def glyph_bang(c):
    c.ink(c.rrect(59.5, 41, 68.5, 70, 4.5) | c.disc(64, 81.5, 5.5))


def glyph_abs(c):
    t, y0, y1, ym = 4.4, 55.2, 72.8, 64  # stroke, centre-line top/bottom/middle
    x = 64 - 48.5 / 2  # left edge of the A; widths A 15.5, B 13, S 13.2, gaps 3.4
    xl, xa, xr = x + t / 2, x + 7.75, x + 15.5 - t / 2
    f = .3  # crossbar height as a fraction of the leg
    c.ink(c.path([(xl, y1), (xa, y0), (xr, y1)], t)
          | c.seg((xl + (xa - xl) * f, y1 - (y1 - y0) * f), (xr - (xr - xa) * f, y1 - (y1 - y0) * f), t))
    xs, xe, rb = x + 18.9 + t / 2, x + 18.9 + 13 - t / 2, (ym - y0) / 2  # B: stem, right edge, bowl radius
    c.ink(c.path([(xs, y0), (xs, y1)], t) | c.path([(xs, y0), (xe - rb, y0)], t)
          | c.path([(xs, ym), (xe - rb, ym)], t) | c.path([(xs, y1), (xe - rb, y1)], t)
          | c.arc(xe - rb, y0 + rb, rb, -90, 90, t) | c.arc(xe - rb, ym + rb, rb, -90, 90, t))
    sx, r = x + 35.3 + 6.6, (y1 - y0) / 4  # S: two bowls
    c.ink(c.arc(sx, y0 + r, r, 90, 335, t) | c.arc(sx, y1 - r, r, 270, 515, t))


def engine(c):
    w = 8.5
    c.ink(c.frame(38, 50, 90, 92, 5, w)                                        # block
          | c.path([(58, 50), (58, 36)], w) | c.path([(44, 36), (72, 36)], w)  # intake
          | c.path([(38, 74), (24, 74)], w) | c.path([(21, 63), (21, 85)], w)  # front line and bump
          | c.path([(90, 68), (104, 68)], w) | c.path([(107, 52), (107, 84)], w))  # rear bump


def camera(c):
    c.ink(c.frame(20, 40, 78, 88, 9, 10) | c.path([(78, 64), (107, 41), (107, 87), (78, 64)], 10))


def exit_door(c):
    w, x0, x1, y0, y1, r = 10.5, 21, 62, 22, 106, 10
    c.ink(c.path([(x1, y0), (x0 + r, y0)], w) | c.arc(x0 + r, y0 + r, r, 180, 270, w)
          | c.path([(x0, y0 + r), (x0, y1 - r)], w) | c.arc(x0 + r, y1 - r, r, 90, 180, w)
          | c.path([(x0 + r, y1), (x1, y1)], w)
          | c.path([(44, 64), (105, 64)], w) | c.path([(85, 44), (105, 64), (85, 84)], w))


def fire(c):
    flame = curve((64, 114),
                  ((86, 114), (99, 100), (99, 80)),   # right belly
                  ((99, 62), (86, 52), (80, 30)),     # up the right side
                  ((78, 22), (76, 16), (72, 10)),     # to the tip
                  ((64, 26), (52, 36), (51, 55)),     # down to the notch
                  ((49, 48), (44, 42), (42, 32)),     # left lick
                  ((34, 40), (29, 62), (29, 82)),
                  ((29, 100), (42, 114), (64, 114)))  # left belly
    core = curve((68, 62),
                 ((68, 74), (79, 80), (79, 92)), ((79, 100), (72, 106), (64, 106)),
                 ((56, 106), (49, 100), (49, 92)), ((49, 82), (62, 76), (68, 62)))

    def fit(pts):  # shrink into the padded content box
        return c.poly([(64 + (x - 64) * .94, 64 + (y - 62) * .94) for x, y in pts])

    c.ink(fit(flame))
    c.erase(fit(core))


def wheel(c):
    c.ink(c.ring(64, 64, 43, 11) | c.disc(64, 64, 13)
          | c.path([(21, 64), (107, 64)], 10) | c.path([(64, 64), (64, 107)], 10))


WHITE = {  # name: (size, drawing)
    "disc": (256, lambda c: c.ink(c.disc(128, 128, 127))),
    "ring": (256, lambda c: c.ink(c.ring(128, 128, 122, 10))),
    "chev_left": (128, lambda c: chev(c, -1)),
    "chev_right": (128, lambda c: chev(c, 1)),
    "horn": (128, horn),
    "handbrake": (128, lambda c: telltale(c, glyph_p)),
    "brake_warn": (128, lambda c: telltale(c, glyph_bang)),
    "engine": (128, engine),
    "abs": (128, lambda c: telltale(c, glyph_abs)),
    "camera": (128, camera),
    "exit": (128, exit_door),
    "fire": (128, fire),
    "wheel": (128, wheel),
}


# ---- final-colour images ----

def pedal(w, h, ridges, fill, ridge):
    edge = (120, 120, 125, 230)
    c = Canvas(w, h, edge[:3] + (0,))
    c.fill(c.rrect(1, 1, w - 1, h - 1, .18 * w), edge)
    c.fill(c.rrect(1, 1, w - 1, h - 1, .18 * w, inset=5), fill + (205,))
    bar = .07 * h
    pitch = (.8 * h - bar) / (ridges - 1)  # ridges span the middle 80% of the height
    for i in range(ridges):
        y = .1 * h + i * pitch
        c.fill(c.rrect(.15 * w, y, .85 * w, y + bar, bar / 2), ridge + (235,))
    return c.image()


def gauge():
    rim = (90, 90, 95)
    c = Canvas(512, 512, rim + (0,))
    c.fill(c.disc(256, 256, 255), rim + (230,))
    c.fill(c.disc(256, 256, 249), (18, 18, 20, 200))
    return c.image()


def strip():  # 9-slice backdrop: corners stay inside the 20 px borders
    c = Canvas(64, 64, (15, 15, 18, 0))
    c.fill(c.rrect(0, 0, 64, 64, 14), (15, 15, 18, 170))
    return c.image()


def build():
    imgs = {}
    for name, (size, draw) in WHITE.items():
        c = Canvas(size, size)
        draw(c)
        imgs[name] = c.image(centre=True)
    for kind, n, h in (("gas", 6, 340), ("brake", 5, 280)):
        imgs[f"pedal_{kind}"] = pedal(200, h, n, (38, 38, 40), (150, 150, 155))
        imgs[f"pedal_{kind}_on"] = pedal(200, h, n, (70, 70, 74), (215, 215, 220))
    imgs["gauge"], imgs["strip"] = gauge(), strip()
    return imgs


if __name__ == "__main__":
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "assets/ui/fp/drive"
    out.mkdir(parents=True, exist_ok=True)
    for name, img in build().items():
        img.save(out / f"{name}.png", optimize=True)
        print(f"{name}.png {img.width}x{img.height}")
