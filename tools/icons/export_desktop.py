#!/usr/bin/env python3
"""Render the desktop/Windows/web/legacy-Android icon: the shipped Android adaptive icon
(perspective.py) cropped to its visible 72dp area with rounded-square corners. Writes
bitmaps/icons/{icon_512.png,icon.png,icon.ico} and android mipmap-*/ic_launcher.png."""
import os
from PIL import Image, ImageDraw
import adaptive as A
import perspective as P
REPO = A.M.REPO
CORNER = 0.18                     # corner radius / side

A.EXT = P.EXT
full, _ = P.build(3.0, 1.0)
lo, hi = int(A.O[0] - A.RV), int(A.O[0] + A.RV)
vis = full.crop((lo, lo, hi, hi))
n = vis.size[0]
mask = Image.new("L", (n, n), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, n - 1, n - 1], radius=int(n * CORNER), fill=255)
icon = Image.new("RGBA", (n, n), (0, 0, 0, 0))
icon.paste(vis, (0, 0), mask)
os.makedirs(A.M.OUT, exist_ok=True)
icon.save(os.path.join(A.M.OUT, "master.png"))
rs = lambda s: icon.resize((s, s), Image.LANCZOS)
rs(512).save(f"{REPO}/bitmaps/icons/icon_512.png", optimize=True)
rs(1184).save(f"{REPO}/bitmaps/icons/icon.png", optimize=True)
rs(256).save(f"{REPO}/bitmaps/icons/icon.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])
for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
    rs(s).save(f"{REPO}/android/app/src/main/res/mipmap-{d}/ic_launcher.png", optimize=True)
print(f"rendered {n}px master, rounded corners {CORNER:.0%}")
