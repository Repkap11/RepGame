#!/usr/bin/env python3
"""Render the bridge flavor's adaptive icon background (android/app/src/bridge/res/mipmap-*/ic_launcher_background.png):
the shipped RepGame grass background (src/main, from perspective.py) in the top-left half and the 2009scape star
in the bottom-right half. The foreground is the normal app's REP/GAME cut off at the same diagonal, so the
text belongs to the RepGame half. Needs the sibling ../2009scape-client-rs checkout for the star. Run after
re-exporting the main icon."""
import os
import numpy as np
from PIL import Image, ImageDraw
REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
MAIN = f"{REPO}/android/app/src/main/res/mipmap-xxxhdpi"
RES = f"{REPO}/android/app/src/bridge/res"
STAR = os.path.join(REPO, "..", "2009scape-client-rs", "assets", "icon", "512.png")
OUT = "/tmp/repgame/icon_ideas"
N = 432                       # xxxhdpi: 108dp
RV = N * (72 / 108) / 2       # visible (masked) radius
NAVY = (29, 58, 110)          # the 2009scape client's touch-icon backdrop (#1d3a6e)
SEAM = (25, 20, 18)
SEAM_W = 3
STAR_SIZE = float(os.environ.get("STAR_SIZE", 1.6))   # star side, fraction of the visible radius
STAR_OFF = float(os.environ.get("STAR_OFF", 0.0))     # star centre along the bottom-right diagonal, fraction of the visible radius

grass = Image.open(f"{MAIN}/ic_launcher_background.png").convert("RGBA")
star_half = Image.new("RGBA", (N, N), NAVY)
n = round(RV * STAR_SIZE)
star = Image.open(STAR).convert("RGBA").resize((n, n), Image.LANCZOS)
ctr = N / 2 + RV * STAR_OFF / np.sqrt(2)
star_half.alpha_composite(star, (round(ctr - n / 2), round(ctr - n / 2)))
mask = Image.new("L", (N, N), 0)
ImageDraw.Draw(mask).polygon([(N, 0), (N, N), (0, N)], fill=255)
bg = grass.copy()
bg.paste(star_half, (0, 0), mask)
ImageDraw.Draw(bg).line([(N, 0), (0, N)], fill=SEAM, width=SEAM_W)
bg = bg.convert("RGB")
fg = Image.open(f"{MAIN}/ic_launcher_foreground.png").convert("RGBA")
fg.paste((0, 0, 0, 0), (0, 0), mask)
ImageDraw.Draw(fg).line([(N, 0), (0, N)], fill=SEAM, width=SEAM_W)

os.makedirs(OUT, exist_ok=True)
prev = bg.convert("RGBA")
prev.alpha_composite(fg)
vis = prev.crop((round(N / 2 - RV), round(N / 2 - RV), round(N / 2 + RV), round(N / 2 + RV)))
for shape in ("circle", "squircle"):
    m = Image.new("L", vis.size, 0)
    d = ImageDraw.Draw(m)
    box = [0, 0, vis.size[0] - 1, vis.size[1] - 1]
    d.ellipse(box, fill=255) if shape == "circle" else d.rounded_rectangle(box, radius=vis.size[0] * 0.22, fill=255)
    out = Image.new("RGBA", vis.size, (0, 0, 0, 0))
    out.paste(vis, (0, 0), m)
    out.save(f"{OUT}/bridge_{shape}.png")
for dpi, size in (("mdpi", 108), ("hdpi", 162), ("xhdpi", 216), ("xxhdpi", 324), ("xxxhdpi", 432)):
    os.makedirs(f"{RES}/mipmap-{dpi}", exist_ok=True)
    bg.resize((size, size), Image.LANCZOS).save(f"{RES}/mipmap-{dpi}/ic_launcher_background.png", optimize=True)
    fg.resize((size, size), Image.LANCZOS).save(f"{RES}/mipmap-{dpi}/ic_launcher_foreground.png", optimize=True)
