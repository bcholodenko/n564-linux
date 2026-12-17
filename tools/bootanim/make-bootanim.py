#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Make the three layers n564-bootanim animates, from the boot logo's own
terrain (same seed as tools/n564-splash), so the animation starts from the
picture the bootloader showed.

  make-bootanim.py OUTDIR        writes base.rgb, lines.u8, elev.u8 (600x1024)
  make-bootanim.py OUTDIR --png  also preview.png
Needs numpy and Pillow.
"""
import importlib.machinery
import importlib.util
import os
import sys

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 600, 1024


def splash_module():
    path = os.path.join(HERE, "..", "n564-splash")
    if not os.path.exists(path):
        path = "/usr/local/sbin/n564-splash"
    loader = importlib.machinery.SourceFileLoader("n564splash", path)
    spec = importlib.util.spec_from_loader("n564splash", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    sp = splash_module()
    S = 3
    n = 150
    E = sp._fbm(np, int(n * H / W), n, seed=11, base=420, octaves=4)   # as make_default
    # elevation per pixel
    elev = Image.fromarray((E * 255).astype(np.uint8)).resize((W, H), Image.BILINEAR)
    # the lines alone (white), with the same glow as the logo
    img = Image.new("L", (W * S, H * S), 0)
    d = ImageDraw.Draw(img)
    k = W * S / (n - 1)
    for i, lv in enumerate(np.linspace(0.04, 0.96, 34)):
        index = i % 5 == 0
        for x0, y0, x1, y1 in sp._contours(np, E, lv):
            d.line((x0 * k, y0 * k, x1 * k, y1 * k), fill=255 if index else 150,
                   width=(3 if index else 2) * S // 2)
    g = img.filter(ImageFilter.GaussianBlur(6 * S))
    img = ImageChops.add(img, Image.eval(g, lambda v: int(v * 0.9)))
    a = np.asarray(img).astype(float)
    h, w = a.shape
    y, x = np.mgrid[0:h, 0:w]
    r = np.hypot((x - w / 2) / (w / 2), (y - h / 2) / (h / 2)) / 1.3
    a *= np.clip(1 - 0.6 * r ** 2.4, 0, 1)
    lines = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).resize((W, H), Image.LANCZOS)
    # the logo itself, dimmed: what the lines light up from
    base = sp.make_default((W, H))
    base = Image.fromarray((np.asarray(base).astype(float) * 0.45).astype(np.uint8))
    open(os.path.join(out, "base.rgb"), "wb").write(base.tobytes())
    open(os.path.join(out, "lines.u8"), "wb").write(lines.tobytes())
    open(os.path.join(out, "elev.u8"), "wb").write(elev.tobytes())
    if "--png" in sys.argv:
        base.save(os.path.join(out, "preview.png"))
    print("wrote %s/{base.rgb,lines.u8,elev.u8}" % out)


if __name__ == "__main__":
    main()
