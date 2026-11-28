"""Render draw ops recorded by ui_preview.lua to a PNG (needs Pillow).
  python3 tools/ui_render.py <ops.json> <out.png> [--scale 0.5]
  python3 tools/ui_render.py --metrics <font.ttf> <out.lua>   # advance widths for ui_preview.lua
  python3 tools/ui_render.py --size <image>                   # prints "w h"
ops.json = {"width","height","ops":[rect|image|text|blur ...]} (see ui_preview.lua)."""
import json, sys
from functools import lru_cache
from PIL import Image, ImageFilter, ImageFont


def metrics(ttf, out):
    f = ImageFont.truetype(ttf, 100)
    asc, desc = f.getmetrics()
    adv = ",".join("[%d]=%.3f" % (c, f.getlength(chr(c))) for c in range(32, 127))
    open(out, "w").write("return {asc=%d,desc=%d,adv={%s}}\n" % (asc, desc, adv))


@lru_cache(None)
def font(path, size):
    return ImageFont.truetype(path, max(1.0, size))


@lru_cache(None)
def load(path):
    return Image.open(path).convert("RGBA")


def tint(img, rgba):
    r, g, b, a = rgba
    ch = img.split()
    ch = [c.point(lambda v, m=m: int(v * m)) for c, m in zip(ch, (r, g, b, a))]
    return Image.merge("RGBA", ch)


def blit(canvas, img, x, y):
    canvas.paste(img.convert("RGB"), (x, y), img.getchannel("A"))


def nine(img, w, h, sb, db):
    """9-slice: source border sb=(bx,by) px, destination border db=(bx,by) px."""
    W, H = img.size
    sx, sy = min(sb[0], W // 2), min(sb[1], H // 2)
    dx, dy = min(db[0], w / 2), min(db[1], h / 2)
    dx, dy = int(round(dx)), int(round(dy))
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    xs = [(0, sx, 0, dx), (sx, max(W - sx, sx + 1), dx, w - dx), (W - sx, W, w - dx, w)]
    ys = [(0, sy, 0, dy), (sy, max(H - sy, sy + 1), dy, h - dy), (H - sy, H, h - dy, h)]
    for s0, s1, d0, d1 in xs:
        for t0, t1, e0, e1 in ys:
            if s1 <= s0 or t1 <= t0 or d1 <= d0 or e1 <= e0:
                continue
            p = img.crop((s0, t0, s1, t1)).resize((d1 - d0, e1 - e0), Image.BILINEAR)
            out.paste(p, (d0, e0))
    return out


def render(ops, W, H):
    canvas = Image.new("RGB", (W, H), (0, 0, 0))
    for o in ops:
        k = o["op"]
        if k == "blur":
            canvas = canvas.filter(ImageFilter.GaussianBlur(max(0.1, 12 * o["amount"])))
        elif k == "rect":
            r, g, b, a = o["rgba"]
            w, h = int(round(o["w"])), int(round(o["h"]))
            if w > 0 and h > 0:
                layer = Image.new("RGB", (w, h), (int(r * 255), int(g * 255), int(b * 255)))
                canvas.paste(layer, (int(round(o["x"])), int(round(o["y"]))), Image.new("L", (w, h), int(a * 255)))
        elif k == "image":
            try:
                img = load(o["path"])
            except Exception as e:
                print("missing image", o["path"], e, file=sys.stderr)
                continue
            w, h = int(round(o["w"])), int(round(o["h"]))
            if w <= 0 or h <= 0:
                continue
            if o.get("nine"):
                img = nine(img, w, h, o["nine_src"], o["nine"])
            elif img.size != (w, h):
                img = img.resize((w, h), Image.BILINEAR)
            blit(canvas, tint(img, o["rgba"]), int(round(o["x"])), int(round(o["y"])))
        elif k == "text":
            f = font(o["font"], o["size"])
            x, y = o["x"], o["y"]
            l, t, r, b = f.getbbox(o["text"], anchor="ls")
            w, h = int(r - l) + 4, int(b - t) + 4
            if w <= 4 or h <= 4:
                continue
            ox, oy = int(x + l) - 1, int(y + t) - 1
            from PIL import ImageDraw
            m = Image.new("L", (w, h), 0)
            ImageDraw.Draw(m).text((x - ox, y - oy), o["text"], font=f, fill=255, anchor="ls")
            m = m.point(lambda v, a=o["rgba"][3]: int(v * a))
            canvas.paste(Image.new("RGB", (w, h), tuple(int(c * 255) for c in o["rgba"][:3])), (ox, oy), m)
    return canvas


def main(a):
    if a[0] == "--metrics":
        return metrics(a[1], a[2])
    if a[0] == "--size":
        print(*Image.open(a[1]).size)
        return
    data = json.load(open(a[0]))
    img = render(data["ops"], int(data["width"]), int(data["height"]))
    if "--scale" in a:
        s = float(a[a.index("--scale") + 1])
        img = img.resize((int(img.width * s), int(img.height * s)), Image.LANCZOS)
    img.save(a[1])


if __name__ == "__main__":
    main(sys.argv[1:])
