#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""Make the simple skin's car.png out of the x-ray render, and paint it.

The two skins used to be two different drawings: carx_top.png (a render) for
the x-ray skin, and a hand-drawn car.svg for the simple one. They disagreed
about where the car's own wheels are - the drawing put its front wheels 14px
behind the geometry tpms.js uses - so on the simple skin the front glows
floated off the metal. They are one picture now.

WHAT THIS DOES

1. Takes the shape, and only the shape. The render is flattened onto an
   opaque body of its own outline and its coverage is squared up, so nothing
   shows through the car any more. A short ramp is left at the very edge so
   the outline stays smooth rather than stair-stepped.

2. Splits it into paint, glass and rubber. The render's alpha does that for
   free, in three flat bands: 187 is the cabin behind the glazing, 230 the
   painted panels, 250+ the shell and bumpers. The four tyres come from
   tpms.js VIEWS.top's declared tyre boxes instead, to the pixel - which is
   the point of the whole exercise, because it puts the glows, tap areas,
   leader lines and tyre outlines on drawn tyres in BOTH skins.

3. Lights it like a car instead of a diagram. This is the part that makes it
   look painted:

     - Body curvature. For each row the body's own left and right edges are
       measured, and the across-the-car coordinate u that falls out of them
       drives a cosine: the crown is lit, both flanks fall away. One term,
       and most of what reads as sheet metal from above. The mirrors would
       wreck that measurement (they stick out 10px for 26 rows), so the mask
       is opened vertically first - erode then dilate by 41 rows - which
       deletes anything shorter than that and leaves the body's own line.
     - A clearcoat highlight, a narrow band where the crown faces the key
       light, with a weaker second one where the far flank catches the sky.
       Keep these small: at 0.5 they stop being paint and become chrome.
     - Lengthwise falloff, bonnet lit, tail dark.
     - The render's own detail, added back as a high pass (luminance minus a
       blur of itself). That keeps the shut lines, door seams and crease work
       without dragging the render's flat grey tone along with them.
     - A clearcoat rim: one pixel of hard sky along the outline, taken from
       the coverage ramp so it hugs the shape exactly.

   The tone that comes out of all that is mapped through a colour ramp, and
   the ramp is where the paint actually lives: a fast climb at the top end is
   what separates a clearcoat from matte plastic.

Output is 150x300, which is VIEWS.top's box exactly, so Presto blits it with
no rescale. (The carx_*.png files are 2x and the browser scales them down.)

    pip install pillow numpy
    python tpms/hmi/make-car.py            # write car.png
    python tpms/hmi/make-car.py --check    # fail if car.png is missing/stale
    python tpms/hmi/make-car.py --paint silver
"""

import argparse
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = "carx_top.png"
DST = "car.png"
BOX = (150, 300)          # tpms.js VIEWS.top box: [285, 45, 150, 300]

# tpms.js VIEWS.top tyre boxes, in box coordinates: [left, top, w, h].
# rl is 16 wide there and the other three 17; one pixel, so they are drawn
# alike here and the outline still covers the tyre.
TYRES = [(16, 43, 17, 46), (117, 43, 17, 46), (16, 214, 17, 46), (117, 214, 17, 46)]
TYRE_R = 4

# Alpha bands in the render, from its own histogram: 25k px at 187, 55k at
# 230, 48k at 250+. They are flat, so a window either side of 187 picks the
# glazing cleanly without touching the panels.
GLAZING = (150, 210)
# Coverage ramp: at or above 110 the pixel is solid, below 18 it is nothing.
COVER = (18.0, 110.0)
# Vertical opening that removes the mirrors before the body is measured.
# They are about 26 rows tall, so this has to be comfortably more than that.
MIRROR_CUT = 41

# Soul Red Crystal, roughly: near-black in the shadow, deep blood red through
# the midtones, then a fast climb to a hot highlight. That fast climb is the
# clearcoat - flatten it and the car turns to matte plastic.
PAINTS = {
    "red": [(0.00, 0x12, 0x01, 0x03), (0.18, 0x2e, 0x02, 0x06), (0.36, 0x61, 0x06, 0x0c),
            (0.52, 0x92, 0x0c, 0x15), (0.66, 0xb6, 0x14, 0x1f), (0.78, 0xd0, 0x22, 0x2d),
            (0.88, 0xe4, 0x3f, 0x48), (0.95, 0xf2, 0x72, 0x77), (1.00, 0xfd, 0xb4, 0xb6)],
    "silver": [(0.00, 0x15, 0x17, 0x1b), (0.18, 0x2c, 0x31, 0x38), (0.36, 0x55, 0x5d, 0x68),
               (0.52, 0x79, 0x83, 0x90), (0.66, 0x95, 0xa0, 0xad), (0.78, 0xb0, 0xbb, 0xc7),
               (0.88, 0xc8, 0xd2, 0xdd), (0.95, 0xe0, 0xe8, 0xf0), (1.00, 0xfa, 0xfc, 0xff)],
}
GLASS = [(0.00, 0x04, 0x06, 0x0a), (0.30, 0x0c, 0x12, 0x1b), (0.55, 0x19, 0x23, 0x31),
         (0.78, 0x31, 0x43, 0x58), (1.00, 0x7c, 0x93, 0xab)]
RUBBER = [(0.00, 0x05, 0x05, 0x07), (0.45, 0x14, 0x15, 0x19), (0.70, 0x24, 0x27, 0x2d),
          (1.00, 0x46, 0x4b, 0x54)]
RIM = (225.0, 233.0, 242.0)     # the sky, along the clearcoat edge


def build(paint="red", tyres=False):
    import numpy as np
    from PIL import Image, ImageDraw, ImageFilter

    src = os.path.join(HERE, SRC)
    if not os.path.exists(src):
        raise SystemExit("missing source: %s" % SRC)

    def roll_min(a, k):
        p = k // 2
        ap = np.pad(a, ((p, p), (0, 0)), mode="edge")
        out = ap[0:a.shape[0]].copy()
        for i in range(1, k):
            out = np.minimum(out, ap[i:i + a.shape[0]])
        return out

    def roll_max(a, k):
        p = k // 2
        ap = np.pad(a, ((p, p), (0, 0)), mode="edge")
        out = ap[0:a.shape[0]].copy()
        for i in range(1, k):
            out = np.maximum(out, ap[i:i + a.shape[0]])
        return out

    def blur(a, r):
        img = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8))
        return np.asarray(img.filter(ImageFilter.GaussianBlur(r))).astype(np.float32) / 255.0

    def ramp(l, stops):
        s = np.array(stops, dtype=np.float32)
        return np.stack([np.interp(l, s[:, 0], s[:, i + 1]) for i in range(3)], axis=-1)

    im = Image.open(src).convert("RGBA")
    w, h = im.size
    arr = np.asarray(im).astype(np.float32)
    rgb, a = arr[..., :3], arr[..., 3]

    # Flatten the see-through: lay the render on an opaque body of its shape.
    af = (a / 255.0)[..., None]
    flat = np.full_like(rgb, 150.0) * (1.0 - af) + rgb * af
    lum = flat.mean(axis=2) / 255.0

    cover = np.clip((a - COVER[0]) / (COVER[1] - COVER[0]), 0.0, 1.0)
    glass = blur(((a > GLAZING[0]) & (a < GLAZING[1])).astype(np.float32), 0.7)

    # ---- the body envelope, with the mirrors opened out of it -------------
    solid = (cover > 0.5).astype(np.float32)
    body = roll_max(roll_min(solid, MIRROR_CUT), MIRROR_CUT)
    xs = np.arange(w, dtype=np.float32)[None, :]
    with np.errstate(invalid="ignore"):
        wide = np.where(body > 0.5, xs, np.nan)
        empty = ~(body > 0.5).any(axis=1)
        xl = np.where(empty, np.nan, np.nanmin(np.where(empty[:, None], 0.0, wide), axis=1))
        xr = np.where(empty, np.nan, np.nanmax(np.where(empty[:, None], 0.0, wide), axis=1))
    # Rows with no body, and the few at the tips where it is only a handful
    # of pixels wide, borrow their envelope from the nearest rows that have
    # one - otherwise u is meaningless there and the paint comes out NaN.
    good = np.isfinite(xl) & np.isfinite(xr) & ((xr - xl) >= 24)
    idx = np.arange(h, dtype=np.float32)
    if good.any():
        xl = np.interp(idx, idx[good], xl[good])
        xr = np.interp(idx, idx[good], xr[good])
    else:                                   # no body at all: never happens
        xl, xr = np.zeros(h, np.float32), np.full(h, w - 1, np.float32)
    u = np.clip((xs - xl[:, None]) / np.maximum(xr[:, None] - xl[:, None], 1.0), 0.0, 1.0)

    # ---- the light --------------------------------------------------------
    curve = np.cos(np.clip((u - 0.44) / 0.56, -1, 1) * (np.pi / 2)) ** 0.72
    spec = 0.17 * np.exp(-(((u - 0.355) / 0.085) ** 2)) \
         + 0.07 * np.exp(-(((u - 0.70) / 0.10) ** 2))
    v = (np.arange(h, dtype=np.float32) / h)[:, None]
    lengthwise = 1.06 - 0.26 * v + 0.10 * np.exp(-(((v - 0.13) / 0.12) ** 2))
    detail = lum - blur(lum, 3.0)

    tone = np.clip(curve * lengthwise * 0.70 + spec + detail * 2.1, 0.0, 1.0)
    out = ramp(tone, PAINTS[paint])

    # ---- glass: tinted, with the sky falling across it --------------------
    gtone = np.clip(0.19 + 0.26 * curve + 0.10 * (1.0 - v) + detail * 1.3
                    + 0.15 * np.exp(-(((u - 0.37) / 0.11) ** 2)), 0.0, 1.0)
    g3 = glass[..., None]
    out = out * (1.0 - g3) + ramp(gtone, GLASS) * g3

    # ---- the tyres, placed from tpms.js rather than found in the image ----
    # Off by default (owner, 9 Oct 2026): from above a real car shows paint,
    # not rubber, and the simple skin is the one that should look like a car.
    # The x-ray skin still has its own wheels - they belong there, because
    # seeing through the body is its whole point.
    if tyres:
        sx, sy = w / float(BOX[0]), h / float(BOX[1])
        m = Image.new("L", (w, h), 0)
        draw = ImageDraw.Draw(m)
        for x, y, tw, th in TYRES:
            draw.rounded_rectangle([x * sx, y * sy, (x + tw) * sx, (y + th) * sy],
                                   radius=TYRE_R * sx, fill=255)
        rubber = np.asarray(m.filter(ImageFilter.GaussianBlur(1.2))).astype(np.float32) / 255.0
        rtone = np.clip(0.30 + 0.225 * curve + detail * 1.0, 0.0, 1.0)
        r3 = rubber[..., None]
        out = out * (1.0 - r3) + ramp(rtone, RUBBER) * r3

    # ---- clearcoat rim ----------------------------------------------------
    edge = np.clip(np.clip(cover - blur(cover, 1.6), 0.0, 1.0) * 2.2, 0.0, 1.0)
    out = out + (np.array(RIM, dtype=np.float32) - out) * edge[..., None] * 0.42

    px = np.dstack([np.clip(out, 0, 255), cover * 255.0]).astype(np.uint8)
    return Image.fromarray(px, "RGBA").resize(BOX, Image.LANCZOS)


def stamp(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()[:16]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true",
                    help="report whether car.png is missing or stale, write nothing")
    ap.add_argument("--paint", default="red", choices=sorted(PAINTS),
                    help="body colour (default: red, the owner's)")
    ap.add_argument("--tyres", action="store_true",
                    help="darken the four tyres into the paint (off by default:"
                         " from above a real car shows paint, not rubber)")
    args = ap.parse_args()

    dst = os.path.join(HERE, DST)
    try:
        img = build(args.paint, args.tyres)
    except ImportError:
        print("needs pillow and numpy:  pip install pillow numpy")
        return 2

    if args.check:
        if not os.path.exists(dst):
            print("  MISSING  %s" % DST)
            return 1
        from PIL import Image as I
        # PNG bytes are not reproducible across Pillow versions; pixels are.
        if img.tobytes() != I.open(dst).convert("RGBA").tobytes():
            print("  STALE    %s - rerun: python tpms/hmi/make-car.py" % DST)
            return 1
        print("  ok       %-10s %dx%d  from %s" % (DST, BOX[0], BOX[1], SRC))
        return 0

    img.save(dst)
    print("wrote %s  %dx%d  %d B  (%s paint, from %s)"
          % (DST, BOX[0], BOX[1], os.path.getsize(dst), args.paint, SRC))
    print("  sha %s" % stamp(dst))
    return 0


if __name__ == "__main__":
    sys.exit(main())
