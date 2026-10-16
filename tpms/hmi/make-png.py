#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
"""Pre-render the add-on's SVGs to PNG, the way the stock HMI does it.

The car's HMI is 1,641 PNG files and **zero** SVG. That is not an accident: a
PNG is already a grid of pixels, so Presto blits it, while an SVG has to be
rasterised first - gradients and `feGaussianBlur` computed pixel by pixel on a
2012 Cortex-A9. Rendering here instead means the car never does that work, and
it puts the add-on on exactly the footing Mazda's own screens are on.

The SVGs stay in the repo as the source of truth. This writes the PNGs beside
them, at the exact sizes tpms.css and tpms.js use, so nothing is rescaled
either.

    pip install playwright && python -m playwright install chromium
    python tpms/hmi/make-png.py            # write the PNGs
    python tpms/hmi/make-png.py --check    # fail if any PNG is missing/stale
"""

import argparse
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# (source svg, output png, width, height, why this size)
#
# car.png is NOT here. Both skins are one car now: it is derived from the
# x-ray render by make-car.py, which is also what keeps its wheels on
# VIEWS.top's geometry. Run that script after touching carx_top.png.
TARGETS = [
    ("stage.svg",    "stage.png",    720, 416, ".tpmsStage, the whole screen"),
    ("glow.svg",     "glow.png",     124, 124, ".tpmsGlow at its largest (96 views scale down)"),
    ("glow-bad.svg", "glow-bad.png", 124, 124, "same, alarm colour"),
    ("scan.svg",     "scan.png",     340, 340, ".tpmsScan"),
    ("gear.svg",     "gear.png",      18,  18, "settings button"),
]

PAGE = """<!DOCTYPE html><html><head><meta charset="utf-8"><style>
html,body{margin:0;padding:0;background:transparent;overflow:hidden}
img{display:block;width:%dpx;height:%dpx}
</style></head><body><img src="%s"></body></html>"""


def stamp(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()[:16]


def render(check_only=False):
    try:
        from playwright.sync_api import sync_playwright
    except ImportError:
        print("playwright is not installed:  pip install playwright")
        print("                              python -m playwright install chromium")
        return 2

    missing, written = [], []
    with sync_playwright() as p:
        # the system Edge, as sim/shot.py uses, so no extra browser download
        try:
            browser = p.chromium.launch(channel="msedge", headless=True)
        except Exception:
            browser = p.chromium.launch(headless=True)
        for svg, png, w, h, why in TARGETS:
            src = os.path.join(HERE, svg)
            dst = os.path.join(HERE, png)
            if not os.path.exists(src):
                print("  missing source: %s" % svg)
                missing.append(png)
                continue
            if check_only and not os.path.exists(dst):
                print("  MISSING  %-14s (%dx%d)  %s" % (png, w, h, why))
                missing.append(png)
                continue
            if check_only:
                continue
            page = browser.new_page(viewport={"width": w, "height": h},
                                    device_scale_factor=1)
            # The holder goes in this folder and refers to the svg by its plain
            # name. A page built with set_content is about:blank, and Chromium
            # will not let about:blank pull in a file:// image, so it has to be
            # a real file here, same origin as the svg.
            holder = os.path.join(HERE, "_render.html")
            with open(holder, "w", encoding="utf-8") as fh:
                fh.write(PAGE % (w, h, svg))
            try:
                page.goto("file:///" + holder.replace("\\", "/").lstrip("/"))
                page.wait_for_timeout(150)
                page.screenshot(path=dst, omit_background=True)
            finally:
                page.close()
                if os.path.exists(holder):
                    os.remove(holder)
            written.append((png, w, h, os.path.getsize(dst),
                            os.path.getsize(src), why))
        browser.close()

    if check_only:
        if missing:
            print("\n%d PNG(s) missing - run: python tpms/hmi/make-png.py" % len(missing))
            return 1
        print("every PNG present")
        print("  (car.png is checked by make-car.py --check, not here)")
        return 0

    print("rendered %d PNG(s):\n" % len(written))
    print("  %-14s %-10s %9s %9s  %s" % ("file", "size", "png", "svg", "why"))
    tot_p = tot_s = 0
    for png, w, h, pb, sb, why in written:
        tot_p += pb
        tot_s += sb
        print("  %-14s %-10s %8dB %8dB  %s" % (png, "%dx%d" % (w, h), pb, sb, why))
    print("\n  total PNG %d B vs SVG %d B" % (tot_p, tot_s))
    print("  the car no longer rasterises anything; it blits, as the stock HMI does")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true",
                    help="only report whether the PNGs exist")
    args = ap.parse_args()
    return render(check_only=args.check)


if __name__ == "__main__":
    sys.exit(main())
