#!/usr/bin/env python3
"""Render the Android adaptive icon layers (mipmap-*/ic_launcher_background/_foreground.png).
Usage: export_adaptive.py [zoom] [shift] [stretch]"""
import os
import sys
from PIL import Image
import adaptive as A
REPO = A.M.REPO
RES = f"{REPO}/android/app/src/main/res"
# defaults = the shipped icon: zoom 1.25, corner raised 0.2 of the visible radius, letters 1.3x tall
zoom = float(sys.argv[1]) if len(sys.argv) > 1 else 1.25
A.SHIFT = float(sys.argv[2]) if len(sys.argv) > 2 else 0.2
A.YS = float(sys.argv[3]) if len(sys.argv) > 3 else 1.3
s, v0, uc = A.fit(zoom)
print(f"zoom {zoom}: glyph {s:.2f}, v0 {v0:.2f}, centres {uc}")
bg = A.background(zoom)
fg = A.foreground(zoom, s, v0, uc)
prev = bg.copy(); prev.alpha_composite(fg); os.makedirs(A.M.OUT, exist_ok=True)
A.masked(prev).save(os.path.join(A.M.OUT, f"adaptive_{zoom}_{A.SHIFT}_{A.YS}.png"))
for d, n in (("mdpi", 108), ("hdpi", 162), ("xhdpi", 216), ("xxhdpi", 324), ("xxxhdpi", 432)):
    bg.convert("RGB").resize((n, n), Image.LANCZOS).save(f"{RES}/mipmap-{d}/ic_launcher_background.png", optimize=True)
    fg.resize((n, n), Image.LANCZOS).save(f"{RES}/mipmap-{d}/ic_launcher_foreground.png", optimize=True)
