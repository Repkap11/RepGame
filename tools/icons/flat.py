#!/usr/bin/env python3
"""Adaptive-icon variant: straight-on (unprojected) REP over the grass top, GAME over the two dirt faces."""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import adaptive as A
M = A.M

# 4-wide mixed-case set (rows 0-4 cap height, 5-6 descender); caps reuse the 3x5 GLYPH3
MIXED = {
    "R": ["###.", "#..#", "###.", "#.#.", "#..#"],
    "G": [".###", "#...", "#.##", "#..#", ".###"],
    "e": ["....", ".##.", "####", "#...", ".###"],
    "a": ["....", ".###", "#..#", "#..#", ".###"],
    "m": [".....", "####.", "#.#.#", "#.#.#", "#.#.#"],
    "p": ["....", "###.", "#..#", "#..#", "###.", "#...", "#..."],
}
STYLES = {"caps": (M.GLYPH3, ("REP", "GAME")), "mixed": (MIXED, ("Rep", "Game"))}

def word_w(glyphs, word, s):
    return (sum(len(glyphs[c][0]) for c in word) + len(word) - 1) * s

def word_rows(glyphs, word):
    return max(len(glyphs[c]) for c in word)

def layout(zoom, strict, ys=1.0, gap_frac=0.6, style="caps", place=0.0, scale=1.0):
    """Largest shared glyph px s (times scale); returns (s, top_xy, bottom_xy), top-left of each word's white text.
    place picks the vertical position among those that fit: 0 = highest, 0.5 = middle, 1 = lowest;
    None keeps the split between the words exactly on the block's front corner (the icon centre)."""
    glyphs, (w1, w2) = STYLES[style]
    k = A.RV / 164.6 * zoom
    slope = 88 / 176                               # iso edge: rises b per a
    fringe = A.GREEN_ROWS * (192 * k / 16)         # grass fringe depth below the top edges, px
    cx, cy = A.O
    best = None
    for s in np.arange(A.RV / 6, 1, -0.5):
        if best is not None:
            s = best * scale
        fits = []
        h1, h2 = word_rows(glyphs, w1) * s * ys, word_rows(glyphs, w2) * s * ys
        wa, wb = word_w(glyphs, w1, s), word_w(glyphs, w2, s)
        gap = gap_frac * 5 * s * ys
        for dy in ([0.0] if strict or place is None else np.linspace(-0.3 * A.RV, 0.3 * A.RV, 121)):
            if strict:
                top_bottom = cy - (wa / 2 + s) * slope - s      # top word + shadow inside the top face
                bot_top = cy + fringe                           # bottom word starts below the fringe
            else:
                top_bottom = cy + dy - gap / 2 - s
                bot_top = cy + dy + gap / 2
            p1 = (cx - wa / 2, top_bottom - h1)
            p2 = (cx - wb / 2, bot_top)
            ok = all(np.hypot(x - cx, y - cy) <= A.RS
                     for (x0, y0), w, h in ((p1, wa, h1), (p2, wb, h2))
                     for x in (x0, x0 + w + s) for y in (y0, y0 + h + s))
            if ok:
                fits.append((p1, p2))
        if fits:
            if best is None and scale != 1.0:
                best = s
                continue
            p1, p2 = fits[int(round((place or 0.0) * (len(fits) - 1)))]
            return s, p1, p2
    raise RuntimeError("no fit")

def foreground(s, p1, p2, ys=1.0, style="caps"):
    glyphs, words = STYLES[style]
    c = Image.new("RGBA", (A.H, A.H), (0, 0, 0, 0))
    d = ImageDraw.Draw(c)
    for word, (x0, y0) in zip(words, (p1, p2)):
        for off, fill in ((s, A.SHADOW), (0, A.WHITE)):
            cx = x0
            for ch in word:
                for r, row in enumerate(glyphs[ch]):
                    for i, v in enumerate(row):
                        if v != ".":
                            d.rectangle([cx + i * s + off, y0 + r * s * ys + off,
                                         cx + (i + 1) * s + off, y0 + (r + 1) * s * ys + off], fill=fill)
                cx += (len(glyphs[ch][0]) + 1) * s
    return c

def build(zoom, strict, ys=1.0, style="caps", gap_frac=0.6, place=0.0, scale=1.0):
    A.SHIFT = 0.0
    s, p1, p2 = layout(zoom, strict, ys, gap_frac, style, place, scale)
    full = A.background(zoom)
    fg = foreground(s, p1, p2, ys, style)
    full.alpha_composite(fg)
    return full, fg, s

def export(zoom=1.25, strict=False, ys=1.0, style="caps", gap_frac=0.6, place=None, scale=1.0):
    """Write the adaptive-icon layers into android mipmap-*/ (same files as export_adaptive.py)."""
    full, fg, s = build(zoom, strict, ys, style, gap_frac, place, scale)
    bg = A.background(zoom)
    res = os.path.join(M.REPO, "android/app/src/main/res")
    for d, n in (("mdpi", 108), ("hdpi", 162), ("xhdpi", 216), ("xxhdpi", 324), ("xxxhdpi", 432)):
        bg.convert("RGB").resize((n, n), Image.LANCZOS).save(f"{res}/mipmap-{d}/ic_launcher_background.png", optimize=True)
        fg.resize((n, n), Image.LANCZOS).save(f"{res}/mipmap-{d}/ic_launcher_foreground.png", optimize=True)
    os.makedirs(M.OUT, exist_ok=True)
    A.masked(full).save(os.path.join(M.OUT, f"flat_{style}_{zoom}_{strict}_{ys}.png"))
    print(f"exported flat zoom {zoom} strict {strict} stretch {ys}: glyph {s:.1f}px")

if __name__ == "__main__" and sys.argv[1:2] == ["export"]:
    export()
elif __name__ == "__main__":
    font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 34)
    opts = [("D: as before", 1.25, False, 1.0, "mixed", 0.0, 0.0, 1.0), ("D2: middle", 1.25, False, 1.0, "mixed", 0.0, 0.5, 1.0),
            ("D3: lowest", 1.25, False, 1.0, "mixed", 0.0, 1.0, 1.0), ("D4: 94% size, lower", 1.25, False, 1.0, "mixed", 0.0, 0.75, 0.94)]
    n, sm = 400, 150
    sheet = Image.new("RGBA", (30 + len(opts) * (n + 30), n + sm + 120), (230, 230, 230, 255))
    for i, (label, zoom, strict, ys, style, gf, place, scale) in enumerate(opts):
        full, _, s = build(zoom, strict, ys, style, gf, place, scale)
        print(label, f"glyph {s:.1f}px")
        im = A.masked(full)
        x = 30 + i * (n + 30)
        sheet.alpha_composite(im.resize((n, n), Image.LANCZOS), (x, 20))
        sheet.alpha_composite(im.resize((sm, sm), Image.LANCZOS), (x + (n - sm) // 2, 40 + n))
        ImageDraw.Draw(sheet).text((x, 60 + n + sm), label, fill=(0, 0, 0, 255), font=font)
    os.makedirs(M.OUT, exist_ok=True)
    sheet.save(os.path.join(M.OUT, "flat_mock.png"))
