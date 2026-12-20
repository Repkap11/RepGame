#!/usr/bin/env python3
"""Adaptive-icon variant: the grass block under a true perspective camera instead of isometric,
with the same straight-on REP/GAME lettering as flat.py."""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import adaptive as A
import flat as F
M = A.M

ELEV = np.radians(30)          # camera elevation; 30 deg matches the 2:1 iso look
# Faces in texel space (cube = [0,16]^3, y up, camera looks from +x+z): origin, u axis, v axis (unit texels),
# oriented like adaptive.geom so face_texture()/EXT apply unchanged.
FACES = {
    "top": (np.array([0, 16, 0.]), np.array([1, 0, 0.]), np.array([0, 0, 1.])),     # T -> R, T -> L
    "left": (np.array([0, 16, 16.]), np.array([1, 0, 0.]), np.array([0, -1, 0.])),  # L -> C, L -> Lb
    "right": (np.array([16, 16, 16.]), np.array([0, 0, -1.]), np.array([0, -1, 0.])),  # C -> R, C -> Cb
}
C3 = np.array([16, 16, 16.])   # front-top corner: pinned to the icon centre
OUTLINE = [np.array(p, float) for p in ([0, 16, 0], [16, 16, 0], [16, 0, 0], [16, 0, 16], [0, 0, 16], [0, 16, 16])]

def camera(dist):
    """Project 3D texel points to unscaled image coords for a camera `dist` cube-widths from the cube centre."""
    centre = np.array([8, 8, 8.])
    fwd = -np.array([np.cos(ELEV) / np.sqrt(2), np.sin(ELEV), np.cos(ELEV) / np.sqrt(2)])
    eye = centre - fwd * dist * 16
    right = np.cross(fwd, [0, 1, 0]); right /= np.linalg.norm(right)
    up = np.cross(right, fwd)
    def proj(p):
        d = p - eye
        z = d @ fwd
        return np.array([d @ right, -(d @ up)]) / z
    return proj

def placer(dist, zoom):
    """Screen mapping: front corner at the icon centre, scaled so the single block's outline sits RV*zoom away."""
    proj = camera(dist)
    c = proj(C3)
    pts = [proj(p) - c for p in OUTLINE]
    def seg_dist(a, b):                      # distance from the icon centre (origin here) to segment a-b
        t = np.clip(-(a @ (b - a)) / ((b - a) @ (b - a)), 0, 1)
        return np.linalg.norm(a + t * (b - a))
    dmin = min(seg_dist(a, b) for a, b in zip(pts, pts[1:] + pts[:1]))
    k = A.RV * zoom * 0.956 / dmin           # 0.956: same nearest-edge distance as the iso block at equal zoom
    return lambda p: A.O + k * (proj(p) - c)

def background(dist, zoom, P=16):
    to_px = placer(dist, zoom)
    canvas = Image.new("RGBA", (A.H, A.H), (0, 0, 0, 255))
    for name in ("top", "left", "right"):
        org, eu, ev = FACES[name]
        u0, u1, v0, v1 = A.EXT[name]
        quad = [tuple(to_px(org + eu * u + ev * v)) for u, v in ((u0, v0), (u1, v0), (u1, v1), (u0, v1))]
        M.warp_face(canvas, A.face_texture(name, P), quad, A.BRIGHT[name])
    return canvas

def build(dist, zoom=1.0):
    A.SHIFT = 0.0
    s, p1, p2 = F.layout(zoom, False, 1.0, 0.6, "caps", None, 1.0)   # text is sized to the circle, not the block
    fg = F.foreground(s, p1, p2, 1.0, "caps")
    full = background(dist, zoom)
    full.alpha_composite(fg)
    return full, fg

EXT = {k: (max(v[0], -32), min(v[1], 48), max(v[2], -32), min(v[3], 48)) for k, v in A.EXT.items()}

def export(dist=3.0, zoom=1.0):
    """Write the adaptive-icon layers into android mipmap-*/ (same files as flat.py export)."""
    A.EXT = EXT
    full, fg = build(dist, zoom)
    bg = background(dist, zoom)
    res = os.path.join(M.REPO, "android/app/src/main/res")
    for d, n in (("mdpi", 108), ("hdpi", 162), ("xhdpi", 216), ("xxhdpi", 324), ("xxxhdpi", 432)):
        bg.convert("RGB").resize((n, n), Image.LANCZOS).save(f"{res}/mipmap-{d}/ic_launcher_background.png", optimize=True)
        fg.resize((n, n), Image.LANCZOS).save(f"{res}/mipmap-{d}/ic_launcher_foreground.png", optimize=True)
    os.makedirs(M.OUT, exist_ok=True)
    A.masked(full).save(os.path.join(M.OUT, f"perspective_{dist}_{zoom}.png"))
    print(f"exported perspective dist {dist} zoom {zoom}")

if __name__ == "__main__" and sys.argv[1:2] == ["export"]:
    export()
elif __name__ == "__main__":
    font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 34)
    A.EXT = EXT
    opts = [("A: iso (current)", None), ("B: far camera", 6.0), ("C: medium", 3.0), ("D: close", 2.0)]
    n, sm = 400, 150
    sheet = Image.new("RGBA", (30 + len(opts) * (n + 30), n + sm + 120), (230, 230, 230, 255))
    for i, (label, dist) in enumerate(opts):
        if dist is None:
            full, _, _ = F.build(1.0, False, 1.0, "caps", 0.6, None, 1.0)
        else:
            full, _ = build(dist)
        im = A.masked(full)
        x = 30 + i * (n + 30)
        sheet.alpha_composite(im.resize((n, n), Image.LANCZOS), (x, 20))
        sheet.alpha_composite(im.resize((sm, sm), Image.LANCZOS), (x + (n - sm) // 2, 40 + n))
        ImageDraw.Draw(sheet).text((x, 60 + n + sm), label, fill=(0, 0, 0, 255), font=font)
    os.makedirs(M.OUT, exist_ok=True)
    sheet.save(os.path.join(M.OUT, "perspective_mock.png"))
