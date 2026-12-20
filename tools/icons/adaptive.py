"""Android adaptive icon: zoomed iso grass-block corner (background) + REP/GAME (foreground)."""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw
import make_icons as M

H = 1728                      # 108dp canvas, rendered 4x xxxhdpi then downsampled
O = np.array([H / 2, H / 2])
RV = H * (72 / 108) / 2       # visible (masked) radius
RS = RV * 0.95                # text radius limit (inside the 72dp visible circle)
GREEN_ROWS = M.grass_fringe_bottom()   # side-tile rows that are grass fringe
SHADOW = (25, 20, 18, 255)
WHITE = (235, 235, 228, 255)
YS = 1.0                      # glyph pixel height / width (vertical stretch)
SHIFT = 0.0                   # fraction of the visible radius to raise the front corner
BRIGHT = {"top": 1.0, "left": 0.80, "right": 0.62}

def geom(zoom):
    """Face origins/axes (canvas px per texel). zoom=1: hexagon inscribed circle == visible circle."""
    k = RV / 164.6 * zoom                 # 164.6 = inscribed radius of the a=176,b=88,h=192 hexagon
    T = O + k * np.array([0, -176.0]) + [0, -SHIFT * RV]   # front corner C (T + 2b) sits SHIFT*RV above the icon centre
    a, b, h = 176 * k, 88 * k, 192 * k
    L, R, C = T + [-a, b], T + [a, b], T + [0, 2 * b]
    Lb, Cb = L + [0, h], C + [0, h]
    return {"top": (T, (R - T) / 16, (L - T) / 16),
            "left": (L, (C - L) / 16, (Lb - L) / 16),
            "right": (C, (R - C) / 16, (Cb - C) / 16)}

# texel-space extents per face (u0,u1,v0,v1): planes run past the hexagon so any mask shape is filled
E = 48
EXT = {"top": (-E, 16, -E, 16), "left": (-E, 16, 0, 16 + E), "right": (0, 16 + E, 0, 16 + E)}

def face_texture(name, P):
    """Texture covering EXT[name] at P px per texel (tiled game tiles, NEAREST)."""
    u0, u1, v0, v1 = EXT[name]
    img = Image.new("RGBA", ((u1 - u0) * P, (v1 - v0) * P))
    for tv in range(v0, v1, 16):
        for tu in range(u0, u1, 16):
            t = M.tile("grass_carried" if name == "top" else ("grass_side_carried" if tv == 0 else "dirt"))
            img.paste(t.resize((16 * P, 16 * P), Image.NEAREST), ((tu - u0) * P, (tv - v0) * P))
    return img

def project(canvas, tex, name, g, P, bright):
    """Affine-map tex (texel (u,v) -> pixel ((u-u0)P,(v-v0)P)) onto canvas through face axes."""
    org, eu, ev = g[name]
    u0, _, v0, _ = EXT[name]
    A = np.column_stack([eu, ev])                 # canvas = org + A @ [u, v]
    Ai = np.linalg.inv(A)
    # pixel = P * (Ai @ (canvas - org) - [u0, v0])
    m = P * Ai
    off = -P * (Ai @ org) - P * np.array([u0, v0])
    w = tex.transform(canvas.size, Image.AFFINE, (m[0, 0], m[0, 1], off[0], m[1, 0], m[1, 1], off[1]),
                      resample=Image.NEAREST)
    if bright != 1.0:
        r, gg, b, a = w.split()
        w = Image.merge("RGBA", (*Image.merge("RGB", (r, gg, b)).point(lambda v: int(v * bright)).split(), a))
    canvas.alpha_composite(w)

def background(zoom, P=16):
    g = geom(zoom)
    c = Image.new("RGBA", (H, H), (0, 0, 0, 255))
    for n in ("top", "left", "right"):
        project(c, face_texture(n, P), n, g, P, BRIGHT[n])
    return c

def word_units(w):
    return 3 * len(w) + (len(w) - 1)

def text_boxes(g, s, v0, uc):
    """Canvas corners of each word's box incl. shadow, for glyph size s texels, top v0, centres uc."""
    out = []
    for name, word in (("left", "REP"), ("right", "GAME")):
        org, eu, ev = g[name]
        w = word_units(word) * s
        u0 = uc[name] - w / 2
        for du, dv in ((0, 0), (w + s, 0), (0, 5 * s + s), (w + s, 5 * s + s)):
            out.append(org + eu * (u0 + du) + ev * (v0 + dv))
    return out

def fit(zoom, margin=1.0):
    """Largest shared glyph size with both words (and shadows) inside the safe circle, below the fringe."""
    g = geom(zoom)
    best = None
    for s in np.arange(0.5, 4.0, 0.01):
        found = None
        for v0 in np.arange(GREEN_ROWS + 0.25, 16, 0.05):
            okw = {}
            for name, word in (("left", "REP"), ("right", "GAME")):
                w = word_units(word) * s
                gap = 1.0                      # keep the words a texel off the shared front edge
                lo, hi = (0.25, 16 - w - s - gap) if name == "left" else (gap, 16 - w - s - 0.25)
                cands = []
                for u0 in np.arange(lo, hi + 1e-9, 0.05):
                    org, eu, ev = g[name]
                    pts = [org + eu * (u0 + du) + ev * (v0 + dv)
                           for du in (0, w + s) for dv in (0, 5 * s * YS + s)]
                    r = max(np.linalg.norm(p - O) for p in pts)
                    if r <= RS * margin:
                        cands.append((r, u0))
                if not cands:
                    break
                okw[name] = min(cands)[1] + w / 2      # most central placement
            if len(okw) == 2:
                found = (v0, okw)
                break
        if found:
            best = (s, *found)
        else:
            break
    return best

def foreground(zoom, s, v0, uc, P=64):
    """Text-only layer (transparent elsewhere), painted in face space then projected."""
    g = geom(zoom)
    c = Image.new("RGBA", (H, H), (0, 0, 0, 0))
    for name, word in (("left", "REP"), ("right", "GAME")):
        u0e, u1e, v0e, v1e = EXT[name]
        tex = Image.new("RGBA", ((u1e - u0e) * P, (v1e - v0e) * P), (0, 0, 0, 0))
        d = ImageDraw.Draw(tex)
        x0 = uc[name] - word_units(word) * s / 2
        for off, fill in ((s, SHADOW), (0, WHITE)):
            cx = x0
            for ch in word:
                for r, row in enumerate(M.GLYPH3[ch]):
                    for i, v in enumerate(row):
                        if v != ".":
                            px = lambda uu, vv: ((uu - u0e) * P, (vv - v0e) * P)
                            a0 = px(cx + i * s + off, v0 + r * s * YS + off)
                            a1 = px(cx + (i + 1) * s + off, v0 + (r + 1) * s * YS + off)
                            d.rectangle([a0[0], a0[1], a1[0], a1[1]], fill=fill)
                cx += 4 * s
        project(c, tex, name, g, P, BRIGHT[name])
    return c

def masked(img, shape="circle"):
    vis = img.crop((int(O[0] - RV), int(O[1] - RV), int(O[0] + RV), int(O[1] + RV)))
    n = vis.size[0]
    m = Image.new("L", (n, n), 0)
    d = ImageDraw.Draw(m)
    if shape == "circle":
        d.ellipse([0, 0, n - 1, n - 1], fill=255)
    else:
        d.rounded_rectangle([0, 0, n - 1, n - 1], radius=n * 0.22, fill=255)
    out = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    out.paste(vis, (0, 0), m)
    return out

def build(zoom):
    s, v0, uc = fit(zoom)
    print(f"zoom {zoom}: glyph {s:.2f} texels, top v {v0:.2f}, centres {uc}")
    full = background(zoom)
    full.alpha_composite(foreground(zoom, s, v0, uc))
    return full, (s, v0, uc)

if __name__ == "__main__":
    zooms = [float(z) for z in sys.argv[1:]] or [1.0, 1.15, 1.3]
    cols = []
    for z in zooms:
        full, _ = build(z)
        cols.append((z, masked(full), masked(full, "squircle")))
    n = cols[0][1].size[0]
    sm = 160
    sheet = Image.new("RGBA", (40 + len(cols) * (n // 2 + 40), n // 2 + n // 2 + sm + 120), (230, 230, 230, 255))
    for i, (z, ci, sq) in enumerate(cols):
        x = 40 + i * (n // 2 + 40)
        sheet.alpha_composite(ci.resize((n // 2, n // 2), Image.LANCZOS), (x, 20))
        sheet.alpha_composite(sq.resize((n // 2, n // 2), Image.LANCZOS), (x, 40 + n // 2))
        sheet.alpha_composite(ci.resize((sm, sm), Image.LANCZOS), (x + (n // 2 - sm) // 2, 60 + n))
        ImageDraw.Draw(sheet).text((x, 60 + n + sm + 10), f"zoom {z}", fill=(0, 0, 0, 255))
    sheet.save(os.path.join(M.OUT, "adaptive2_mock.png"))
