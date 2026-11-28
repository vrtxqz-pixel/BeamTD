#!/usr/bin/env python3
"""The phone builder's PNG decoder (native/obey_png.h, via tools/obey_png_dump) against
Pillow's convert("RGBA") colour channels, on generated images of every supported
kind (incl. Adam7, low bit depths, short palettes, every filter) and on every PNG
in the given ZIPs that Pillow opens in a supported mode; damaged and 16-bit files
must be refused.

    python3 tools/test_obey_png.py BUILD_DIR [map.zip ...]
"""
import hashlib
import io
import os
import random
import struct
import subprocess
import sys
import tempfile
import zlib

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tdmod_pack as P  # noqa: E402


def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)


def filtered(rows, bpp, rng):
    out, prev = [], bytes(len(rows[0])) if rows else b""
    for r in rows:
        f = rng.randrange(5)
        o = bytearray([f])
        for x in range(len(r)):
            a = r[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 0:
                p = 0
            elif f == 1:
                p = a
            elif f == 2:
                p = b
            elif f == 3:
                p = (a + b) // 2
            else:
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                p = a if pa <= pb and pa <= pc else b if pb <= pc else c
            o.append((r[x] - p) & 255)
        out.append(bytes(o))
        prev = r
    return b"".join(out)


def pack_row(vals, depth):
    if depth == 8:
        return bytes(vals)
    out, acc, nbits = bytearray(), 0, 0
    for v in vals:
        acc = acc << depth | v
        nbits += depth
        if nbits == 8:
            out.append(acc)
            acc = nbits = 0
    if nbits:
        out.append(acc << (8 - nbits))
    return bytes(out)


def make_png(w, h, ctype, depth, pix, plte=None, interlace=0, rng=None):
    """pix[y][x] = tuple of channel samples."""
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    bpp = max(1, ch * depth // 8)
    passes = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)] if interlace else [(0, 0, 1, 1)]
    data = b""
    for x0, y0, dx, dy in passes:
        xs, ys = list(range(x0, w, dx)), list(range(y0, h, dy))
        if not xs or not ys:
            continue
        rows = [pack_row([s for x in xs for s in pix[y][x]], depth) for y in ys]
        data += filtered(rows, bpp, rng)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, ctype, 0, 0, interlace))
    out += chunk(b"tEXt", b"Comment\0x")
    if plte is not None:
        out += chunk(b"PLTE", plte)
    z = zlib.compress(data, 6)
    return out + chunk(b"IDAT", z[:len(z) // 2]) + chunk(b"IDAT", z[len(z) // 2:]) + chunk(b"IEND", b"")


def pillow(data):
    try:
        im = Image.open(io.BytesIO(data))
        if im.mode not in ("1", "L", "P", "RGB", "RGBA", "LA"):
            return None, "mode %s" % im.mode
        rgb = np.ascontiguousarray(np.asarray(im.convert("RGBA"))[..., :3])
        return (im.size[0], im.size[1], hashlib.sha256(rgb.tobytes()).hexdigest()), None
    except Exception as e:
        return None, str(e)


def generated(tmp):
    rng = random.Random(7)
    cases = {}
    for ctype, depths in ((0, (1, 2, 4, 8)), (2, (8,)), (3, (1, 2, 4, 8)), (4, (8,)), (6, (8,))):
        for depth in depths:
            for interlace in (0, 1):
                for w, h in ((1, 1), (7, 5), (33, 17)):
                    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
                    top = (1 << depth) - 1
                    pix = [[tuple(rng.randint(0, top) for _ in range(ch)) for _ in range(w)] for _ in range(h)]
                    plte = None
                    if ctype == 3:
                        n = rng.randint(1, 1 << depth)  # short palettes too: indices past it are black
                        plte = bytes(rng.randrange(256) for _ in range(3 * n))
                    name = "c%d-d%d-i%d-%dx%d.png" % (ctype, depth, interlace, w, h)
                    cases[name] = make_png(w, h, ctype, depth, pix, plte, interlace, rng)
    good = cases["c2-d8-i0-7x5.png"]
    cases["bad-crc.png"] = good[:40] + bytes([good[40] ^ 1]) + good[41:]
    cases["truncated.png"] = good[:len(good) - 30]
    cases["not-png.png"] = b"GIF89a" + bytes(40)
    cases["16bit.png"] = make_png(3, 2, 0, 16 // 2, [[(1,)] * 3] * 2, rng=rng).replace(
        chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 8, 0, 0, 0, 0)), chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 16, 0, 0, 0, 0)))
    big = Image.new("RGB", (300, 200))
    big.putdata([(x % 256, (x * 7) % 256, (x * 13) % 256) for x in range(300 * 200)])
    b = io.BytesIO()
    big.save(b, "PNG", optimize=True)
    cases["pillow-rgb.png"] = b.getvalue()
    b = io.BytesIO()
    big.convert("P", palette=Image.ADAPTIVE, colors=37).save(b, "PNG")
    cases["pillow-p.png"] = b.getvalue()
    b = io.BytesIO()
    big.convert("L").save(b, "PNG")
    cases["pillow-l.png"] = b.getvalue()
    paths = []
    for n, d in cases.items():
        p = os.path.join(tmp, n)
        with open(p, "wb") as fh:
            fh.write(d)
        paths.append(p)
    return cases, paths


def run(tool, args):
    r = subprocess.run([tool] + args, capture_output=True, text=True, errors="replace", timeout=900)
    out = {}
    for line in r.stdout.split("\n"):
        f = line.split("\t")
        if len(f) >= 3 and f[1] == "error":
            out[f[0]] = (None, f[2])
        elif len(f) == 4:
            out[f[0]] = ((int(f[1]), int(f[2]), f[3]), None)
    return out, r.returncode, "leak\t" in r.stdout


def main():
    tool = os.path.join(sys.argv[1], "obey_png_dump")
    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        cases, paths = generated(tmp)
        got, rc, leak = run(tool, paths)
        if rc or leak:
            print("tool failed (%d) or leaked" % rc)
            fails += 1
        for n, d in cases.items():
            want, werr = pillow(d)
            have, herr = got.get(n, (None, "missing"))
            ok = want == have and (werr is None) == (herr is None)
            if not ok:
                fails += 1
                print("%-24s MISMATCH py %s %s | c++ %s %s" % (n, want, werr, have, herr))
        print("%d generated PNGs checked" % len(cases))
    for z in sys.argv[2:]:
        got, rc, leak = run(tool, [z])
        src = P.Source(z)
        n = bad = 0
        for key, (name, zi) in src.entries.items():
            if not name.lower().endswith(".png"):
                continue
            want, werr = pillow(src.read(name))
            have, herr = got.get(name, (None, "missing"))
            if werr and werr.startswith("mode "):
                continue  # Pillow decodes a mode the phone refuses: the Python obey path refuses it too
            n += 1
            if want != have or (werr is None) != (herr is None):
                bad += 1
                if bad <= 3:
                    print("   %s py %s %s | c++ %s %s" % (name, want, werr, have, herr))
        print("%-26s %d PNGs, %d differ%s" % (os.path.basename(z), n, bad, "" if not (rc or leak) else " (tool failed/leaked)"))
        fails += bad + (1 if rc or leak else 0)
    print("%d mismatch(es)" % fails if fails else "obey_png matches Pillow on every image")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
