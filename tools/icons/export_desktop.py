#!/usr/bin/env python3
"""Render the desktop/Windows/legacy-Android icon (iso grass block, REP/GAME) into
bitmaps/icons/ and android mipmap-*/ic_launcher.png."""
import os
from PIL import Image
import make_icons as M
REPO = M.REPO
K, FACE = 4, 1024
big = Image.new("RGBA", (512 * K, 512 * K), (0, 0, 0, 0))
M.draw_cube(big, M.tile("grass_carried"), M.rep8_face(0.88, "REP", FACE),
            M.rep8_face(0.88, "GAME", FACE), cx=256 * K, cy=72 * K, a=176 * K,
            b=88 * K, h=192 * K, outline=False)
x0, y0, x1, y1 = big.getchannel("A").getbbox()
side = int(max(x1 - x0, y1 - y0) * 1.04)
sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
sq.alpha_composite(big.crop((x0, y0, x1, y1)), ((side - (x1 - x0)) // 2, (side - (y1 - y0)) // 2))
os.makedirs(M.OUT, exist_ok=True)
sq.save(os.path.join(M.OUT, "master.png"))
rs = lambda n: sq.resize((n, n), Image.LANCZOS)
rs(512).save(f"{REPO}/bitmaps/icons/icon_512.png", optimize=True)
rs(1184).save(f"{REPO}/bitmaps/icons/icon.png", optimize=True)
rs(256).save(f"{REPO}/bitmaps/icons/icon.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
for d, n in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
    rs(n).save(f"{REPO}/android/app/src/main/res/mipmap-{d}/ic_launcher.png", optimize=True)
print("square", side, "from bbox", (x0, y0, x1, y1))
