#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Draw the N564 desktop artwork: the Camera, Navigator and Files icons and the sway wallpaper
(dark topographic contours, matching the boot logo and the home screen).

  python3 tools/make-art.py OUTDIR

writes OUTDIR/n564-camera.png, n564-nav.png, n564-files.png (256x256) and OUTDIR/n564-wallpaper.png
(1024x1024, used with "fill" so it suits both orientations). Needs Pillow.
"""
import math
import os
import sys

from PIL import Image, ImageDraw

BG = (9, 11, 14)
PANEL = (15, 19, 24)
LINE = (46, 54, 62)
TEXT = (232, 237, 242)
DIM = (128, 138, 148)
ACCENT = (86, 240, 160)
SS = 4      # supersampling


def contour_loops(draw, cx, cy, n, r0, dr, color, width, seed, scale=1.0, wobble=0.18):
    """Nested irregular closed curves, like contour lines round a summit."""
    for k in range(n):
        r = (r0 + k * dr) * scale
        pts = []
        for i in range(181):
            a = i / 180 * 2 * math.pi
            w = (math.sin(3 * a + seed + k * 0.35) * wobble
                 + math.sin(5 * a + seed * 1.7 - k * 0.2) * wobble * 0.5
                 + math.sin(2 * a + seed * 0.3) * wobble * 0.8)
            rr = r * (1 + w * (0.4 + k * 0.08))
            pts.append((cx + math.cos(a) * rr, cy + math.sin(a) * rr * 0.82))
        draw.line(pts, fill=color, width=width, joint="curve")


def rounded_tile(size):
    img = Image.new("RGBA", (size * SS, size * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    r = int(size * SS * 0.2)
    d.rounded_rectangle((0, 0, size * SS - 1, size * SS - 1), r, fill=PANEL, outline=LINE, width=3 * SS)
    return img, d


def mask_to_tile(img, size):
    m = Image.new("L", img.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, img.size[0] - 1, img.size[1] - 1), int(size * SS * 0.2), fill=255)
    out = Image.new("RGBA", img.size, (0, 0, 0, 0))
    out.paste(img, (0, 0), m)
    return out


def camera_icon(size=256):
    img, d = rounded_tile(size)
    S = size * SS
    # body
    bw, bh = S * 0.70, S * 0.46
    x0, y0 = (S - bw) / 2, S * 0.33
    d.rounded_rectangle((x0, y0, x0 + bw, y0 + bh), int(S * 0.06), outline=TEXT, width=int(S * 0.035))
    # viewfinder hump
    d.rounded_rectangle((S * 0.36, S * 0.23, S * 0.64, y0 + S * 0.03), int(S * 0.03), outline=TEXT,
                        width=int(S * 0.035), fill=PANEL)
    d.rectangle((S * 0.38, y0 - S * 0.005, S * 0.62, y0 + S * 0.03), fill=PANEL)
    # lens
    cx, cy = S / 2, y0 + bh / 2 + S * 0.01
    for rr, col, w in ((0.17, ACCENT, 0.035), (0.10, ACCENT, 0.02)):
        d.ellipse((cx - S * rr, cy - S * rr, cx + S * rr, cy + S * rr), outline=col, width=int(S * w))
    d.ellipse((cx - S * 0.035, cy - S * 0.045, cx + S * 0.005, cy - S * 0.005), fill=(200, 255, 225))
    # flash dot
    d.ellipse((x0 + bw * 0.80, y0 + bh * 0.14, x0 + bw * 0.80 + S * 0.045, y0 + bh * 0.14 + S * 0.045),
              fill=DIM)
    img = mask_to_tile(img, size)
    return img.resize((size, size), Image.LANCZOS)


def navigator_icon(size=256):
    img, d = rounded_tile(size)
    S = size * SS
    contour_loops(d, S * 0.46, S * 0.52, 7, S * 0.06, S * 0.075, (40, 92, 70), int(S * 0.012), seed=1.3)
    # route line
    d.line([(S * 0.12, S * 0.86), (S * 0.30, S * 0.70), (S * 0.42, S * 0.74), (S * 0.56, S * 0.56)],
           fill=(120, 150, 170), width=int(S * 0.02), joint="curve")
    # position arrow
    cx, cy, r = S * 0.64, S * 0.44, S * 0.21
    a = math.radians(38)          # heading along the end of the route
    def p(ang, rad):
        return (cx + math.sin(a + ang) * rad, cy - math.cos(a + ang) * rad)
    arrow = [p(0, r), p(math.radians(140), r * 0.75), p(math.pi, r * 0.28), p(math.radians(-140), r * 0.75)]
    d.polygon(arrow, fill=ACCENT, outline=BG)
    d.line(arrow + [arrow[0]], fill=BG, width=int(S * 0.012), joint="curve")
    img = mask_to_tile(img, size)
    return img.resize((size, size), Image.LANCZOS)


def files_icon(size=256):
    img, d = rounded_tile(size)
    S = size * SS
    lw = int(S * 0.035)
    # a sheet of paper standing in the folder
    d.rounded_rectangle((S * 0.28, S * 0.20, S * 0.70, S * 0.62), int(S * 0.025), fill=PANEL,
                        outline=DIM, width=int(S * 0.022))
    for i, y in enumerate((0.29, 0.36, 0.43)):
        d.line([(S * 0.35, S * y), (S * (0.63 if i < 2 else 0.53), S * y)], fill=DIM, width=int(S * 0.018))
    # folder: back with its tab, then the front flap
    x0, x1, y0, y1 = S * 0.14, S * 0.86, S * 0.28, S * 0.80
    back = [(x0, y1), (x0, y0), (S * 0.38, y0), (S * 0.45, y0 + S * 0.07), (x1, y0 + S * 0.07), (x1, y1)]
    d.line(back + [back[0]], fill=TEXT, width=lw, joint="curve")
    front = [(x0, y1), (S * 0.19, S * 0.46), (S * 0.91, S * 0.46), (x1, y1)]
    d.polygon(front, fill=(20, 26, 32))
    d.line(front + [front[0]], fill=TEXT, width=lw, joint="curve")
    # contour lines on the flap, like the boot logo and the wallpaper
    for k, col in enumerate(((40, 92, 70), ACCENT)):
        yy = S * (0.60 + k * 0.08)
        pts = [(S * (0.24 + i * 0.03), yy + math.sin(i * 0.7 + k) * S * 0.018) for i in range(19)]
        d.line(pts, fill=col, width=int(S * (0.016 if k == 0 else 0.022)), joint="curve")
    img = mask_to_tile(img, size)
    return img.resize((size, size), Image.LANCZOS)


def wallpaper(size=1024):
    S = size * 2
    img = Image.new("RGB", (S, S), BG)
    d = ImageDraw.Draw(img)
    for (cx, cy, n, r0, seed) in ((0.30, 0.28, 11, 0.03, 0.4), (0.78, 0.62, 13, 0.025, 2.1),
                                  (0.22, 0.86, 8, 0.05, 4.0), (0.95, 0.08, 7, 0.06, 5.5)):
        contour_loops(d, S * cx, S * cy, n, S * r0, S * 0.032, (22, 30, 33), 3, seed=seed, wobble=0.22)
    return img.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    camera_icon().save(os.path.join(out, "n564-camera.png"))
    navigator_icon().save(os.path.join(out, "n564-nav.png"))
    files_icon().save(os.path.join(out, "n564-files.png"))
    wallpaper().save(os.path.join(out, "n564-wallpaper.png"), optimize=False)
    print("wrote", out)
