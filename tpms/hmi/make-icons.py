#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""Draw the add-on's own icons for the HMI's button bar (Ump3Ctrl).

The tyre screen's buttons are the car's own bar, as on the Fuel Economy
Monitor, and most of its icons are the car's own (Hide and Settings, in
common/images/icons on the car). Two have no stock icon: Language and
Rotate tyres. They are drawn here the way Mazda's are:
40x40, brushed metal that is lighter at the top left, with a dark edge
under it, plus a flat grey _Ds (disabled) version. Ump3Ctrl builds the
file name as imageBase + "_En" / "_Ds" + ".png".

    pip install pillow
    python tpms/hmi/make-icons.py            # write the PNGs
    python tpms/hmi/make-icons.py --check    # fail if any is missing or stale
"""

import argparse
import io
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SIZE = 40
SS = 8                       # supersampling
S = SIZE * SS


def P(x, y):
    return (x * SS, y * SS)


def line(d, pts, w):
    pts = [P(x, y) for x, y in pts]
    d.line(pts, fill=255, width=int(w * SS), joint="curve")
    r = w * SS / 2
    for x, y in (pts[0], pts[-1]):
        d.ellipse((x - r, y - r, x + r, y + r), fill=255)


def ring(d, cx, cy, rx, ry, w):
    d.ellipse((P(cx - rx, cy - ry), P(cx + rx, cy + ry)), outline=255, width=int(w * SS))


def lang(d):
    """A globe: rim, a meridian and the equator, bold like the stock icons."""
    ring(d, 20, 20, 17.5, 17.5, 4.2)
    ring(d, 20, 20, 7.5, 16, 3.4)
    line(d, [(4, 20), (36, 20)], 3.4)


def swap(d):
    """Two arrows passing each other: tyres changing places."""
    line(d, [(5, 13), (27, 13)], 4.2)
    d.polygon([P(25, 5), P(36, 13), P(25, 21)], fill=255)
    line(d, [(13, 27), (35, 27)], 4.2)
    d.polygon([P(15, 19), P(4, 27), P(15, 35)], fill=255)


ICONS = {"IcnTpmsLang": lang, "IcnTpmsSwap": swap}


def mask(draw):
    m = Image.new("L", (S, S), 0)
    draw(ImageDraw.Draw(m))
    return m


def shrink(m):
    return m.resize((SIZE, SIZE), Image.LANCZOS)


def metal(enabled):
    """The stock icons' brushed metal: a conic sheen, lighter at the top left."""
    im = Image.new("RGB", (SIZE, SIZE))
    px = im.load()
    for y in range(SIZE):
        for x in range(SIZE):
            if enabled:
                a = math.atan2(y - 19.5, x - 19.5)
                b = 186 + 34 * math.cos(2 * a - 0.7) + (19.5 - y) * 0.9
                b = max(120, min(238, b))
                px[x, y] = (int(b), int(b), int(b) + 1)
            else:
                b = 104 + 6 * math.cos(math.atan2(y - 19.5, x - 19.5) * 2) + (19.5 - y) * 0.3
                px[x, y] = (int(b), int(b) - 2, int(b) - 2)
    return im


def icon(draw, enabled):
    m = mask(draw)
    a = shrink(m)
    # the dark edge under it, a pixel down and to the right, as on the stock icons
    sh = shrink(ImageChops.offset(m, SS // 2, SS))
    out = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    out.paste(Image.new("RGBA", (SIZE, SIZE), (8, 8, 8, 255)), (0, 0),
              sh.point(lambda v: int(v * (0.85 if enabled else 0.6))))
    top = metal(enabled).convert("RGBA")
    top.putalpha(a)
    return Image.alpha_composite(out, top)


def png_bytes(im):
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return b.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    bad = []
    for name, draw in sorted(ICONS.items()):
        for suffix, en in (("_En", True), ("_Ds", False)):
            path = os.path.join(HERE, name + suffix + ".png")
            data = png_bytes(icon(draw, en))
            old = open(path, "rb").read() if os.path.exists(path) else None
            if old == data:
                continue
            if args.check:
                bad.append(os.path.basename(path))
            else:
                with open(path, "wb") as f:
                    f.write(data)
                print("wrote", os.path.basename(path))
    if bad:
        print("missing or stale:", " ".join(bad))
        return 1
    print("icons up to date" if args.check else "done")
    return 0


if __name__ == "__main__":
    sys.exit(main())
