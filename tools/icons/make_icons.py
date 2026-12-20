#!/usr/bin/env python3
"""RepGame icon concept mockups. Renders isometric cubes from bitmaps/blocks.png."""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = "/tmp/repgame/icon_ideas"
ATLAS = Image.open(os.path.join(REPO, "bitmaps/blocks.png")).convert("RGBA")
TEX = {}  # name -> index, built from texture_names_gen.inc

with open(os.path.join(REPO, "src/common/texture_names_gen.inc")) as f:
    idx = 0
    for line in f:
        line = line.strip()
        if line.startswith('"'):
            TEX[line.strip('",')] = idx
            idx += 1


def tile(name):
    i = TEX[name]
    x, y = (i % 24) * 16, (i // 24) * 16
    return ATLAS.crop((x, y, x + 16, y + 16))


FONT_PIX = os.path.join(REPO, "fonts/silkscreen.ttf")
FONT_PROG = os.path.join(REPO, "fonts/proggyclean.ttf")


def persp_coeffs(src_pts, dst_pts):
    """PIL PERSPECTIVE coeffs mapping output(dst) pixels back to src coords."""
    m = []
    for (sx, sy), (dx, dy) in zip(src_pts, dst_pts):
        m.append([dx, dy, 1, 0, 0, 0, -sx * dx, -sx * dy])
        m.append([0, 0, 0, dx, dy, 1, -sy * dx, -sy * dy])
    return np.array(np.linalg.solve(np.matrix(m, dtype=float),
                                    np.array(src_pts, dtype=float).reshape(8))).reshape(8)


def warp_face(canvas, face_rgba, quad, bright=1.0):
    """Project a WxH face texture onto quad [TL,TR,BR,BL] in canvas coords."""
    w, h = face_rgba.size
    src = [(0, 0), (w, 0), (w, h), (0, h)]
    c = persp_coeffs(src, quad)
    warped = face_rgba.transform(canvas.size, Image.PERSPECTIVE, c,
                                 resample=Image.NEAREST)
    mask = Image.new("L", canvas.size, 0)
    ImageDraw.Draw(mask).polygon(quad, fill=255)
    if bright != 1.0:
        r, g, b, a = warped.split()
        rgb = Image.merge("RGB", (r, g, b)).point(lambda v: int(v * bright))
        warped = Image.merge("RGBA", (*rgb.split(), a))
    warped.putalpha(Image.composite(warped.getchannel("A"),
                                    Image.new("L", canvas.size, 0), mask))
    canvas.alpha_composite(warped)


def cube_geom(cx, cy_top, a, b, h):
    """Return (top_quad, left_quad, right_quad, outline)."""
    T = (cx, cy_top); L = (cx - a, cy_top + b); R = (cx + a, cy_top + b)
    C = (cx, cy_top + 2 * b)
    Lb = (cx - a, cy_top + b + h); Cb = (cx, cy_top + 2 * b + h)
    Rb = (cx + a, cy_top + b + h)
    top = [T, R, C, L]
    left = [L, C, Cb, Lb]
    right = [C, R, Rb, Cb]
    outline = [T, R, Rb, Cb, Lb, L]
    return top, left, right, outline


def draw_cube(canvas, top_tex, left_tex, right_tex, cx=256, cy=72,
              a=176, b=88, h=192, lb=0.80, rb=0.62, outline=True):
    tq, lq, rq, ol = cube_geom(cx, cy, a, b, h)
    warp_face(canvas, left_tex, lq, lb)
    warp_face(canvas, right_tex, rq, rb)
    warp_face(canvas, top_tex, tq, 1.0)
    if outline:
        d = ImageDraw.Draw(canvas)
        d.line(ol + [ol[0]], fill=(20, 12, 8, 255), width=4, joint="curve")
        d.line([lq[0], lq[1], rq[1]], fill=(20, 12, 8, 255), width=3)  # top-face front edges
        d.line([lq[1], lq[2]], fill=(20, 12, 8, 255), width=3)        # front vertical edge


GLYPHS = {
    "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    "G": ["01110", "10001", "10000", "10111", "10001", "10001", "01110"],
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
}


def glyph_mask(ch, w=16, h=16, cell=None, dx=0, dy=0):
    """Blocky 5x7 glyph rendered on a w x h texel grid (crisp, legible)."""
    g = GLYPHS[ch]
    gw, gh = len(g[0]), len(g)
    if cell is None:
        cell = max(1, min(w // (gw + 2), h // (gh + 1)))
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    x0 = (w - gw * cell) // 2 + dx
    y0 = (h - gh * cell) // 2 + dy
    for r, row in enumerate(g):
        for c, v in enumerate(row):
            if v == "1":
                d.rectangle([x0 + c * cell, y0 + r * cell,
                             x0 + (c + 1) * cell - 1, y0 + (r + 1) * cell - 1],
                            fill=255)
    return img


def letter_mask(ch, size=16, font_size=13, font=FONT_PIX, dx=0, dy=0):
    """Render a letter into a size x size L-image (texel grid)."""
    img = Image.new("L", (size, size), 0)
    d = ImageDraw.Draw(img)
    f = ImageFont.truetype(font, font_size)
    bb = d.textbbox((0, 0), ch, font=f)
    w, hh = bb[2] - bb[0], bb[3] - bb[1]
    d.text(((size - w) // 2 - bb[0] + dx, (size - hh) // 2 - bb[1] + dy),
           ch, font=f, fill=255)
    return img


# ---------- face painters (16x16 unless noted) ----------
def base_side(letter_fn=None, side="grass_side_carried"):
    t = tile(side).copy()
    if letter_fn:
        letter_fn(t)
    return t


def carve(tex, ch, dark=(52, 34, 22, 255), hi=(150, 105, 70, 255),
          font_size=13, dx=0, dy=0):
    m = glyph_mask(ch, dx=dx, dy=dy)
    d = ImageDraw.Draw(tex)
    d.bitmap((1, 1), m, fill=hi)      # bevel highlight (down-right)
    d.bitmap((0, 0), m, fill=dark)
    return m


def ore_fill(tex, ch, ore_name, tint=None):
    m = glyph_mask(ch)
    edge = m.filter(ImageFilter.MaxFilter(3))
    dark = Image.new("RGBA", tex.size, (0, 0, 0, 0))
    ImageDraw.Draw(dark).bitmap((0, 0), edge, fill=(30, 20, 14, 255))
    m_inv = m.point(lambda v: 255 - v)
    dark.putalpha(Image.composite(dark.getchannel("A"),
                                  Image.new("L", tex.size, 0), m_inv))
    tex.alpha_composite(dark)          # dark outline around the letter
    tex.paste(tile(ore_name), (0, 0), m)
    if tint:                           # strengthen the ore colour
        tintimg = Image.new("RGBA", tex.size, tint)
        tintimg.putalpha(m.point(lambda v: int(v * 0.45)))
        tex.alpha_composite(tintimg)
    return m


def glow_letter(tex, ch, color=(255, 60, 30, 255), font_size=13, dx=0, dy=0):
    m = glyph_mask(ch)
    halo = Image.new("RGBA", tex.size, (0, 0, 0, 0))
    hd = ImageDraw.Draw(halo)
    hd.bitmap((0, 0), m, fill=color)
    halo = halo.filter(ImageFilter.GaussianBlur(1.6))
    tex.alpha_composite(halo)
    solid = Image.new("RGBA", tex.size, (0, 0, 0, 0))
    ImageDraw.Draw(solid).bitmap((0, 0), m, fill=(255, 90, 40, 255))
    tex.alpha_composite(solid)


def grass_block(lfn=None, rfn=None, tfn=None):
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    top = tile("grass_carried").copy()
    lt = base_side(lfn)
    rt = base_side(rfn)
    if tfn:
        tfn(top)
    draw_cube(c, top, lt, rt)
    return c


# ---------- concepts ----------
def icon_a():
    return grass_block(lambda t: carve(t, "R"), lambda t: carve(t, "G"))


def icon_b():
    return grass_block(lambda t: ore_fill(t, "R", "redstone_ore", (255, 40, 20, 255)),
                       lambda t: ore_fill(t, "G", "gold_ore", (255, 200, 40, 255)))


def icon_c():
    return grass_block(lambda t: glow_letter(t, "R"),
                       lambda t: glow_letter(t, "G"))


def icon_d():
    def r_on_top(t):
        m = glyph_mask("R", cell=2)
        d = ImageDraw.Draw(t)
        d.bitmap((0, 1), m, fill=(80, 55, 36, 255))   # dirt-coloured pressed path
        d.bitmap((0, 0), m, fill=(122, 85, 56, 255))
    return grass_block(None, None, r_on_top)


def icon_e():
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    stone = tile("cobblestone").copy()
    carve(stone, "R", dark=(30, 30, 34, 255), hi=(190, 190, 195, 255), font_size=13)
    gold = tile("gold_block").copy()
    carve(gold, "G", dark=(90, 60, 10, 255), hi=(255, 240, 160, 255), font_size=13)
    draw_cube(c, stone, stone, stone, cx=200, cy=120, a=110, b=55, h=120)
    draw_cube(c, gold, gold, gold, cx=310, cy=200, a=110, b=55, h=120)
    return c


def icon_f():
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    draw_cube(c, tile("grass_carried"), tile("grass_side_carried"),
              tile("grass_side_carried"), cx=256, cy=28, a=120, b=60, h=130)
    # extruded wordmark
    text = "REPGAME"
    f = ImageFont.truetype(FONT_PIX, 62)
    tmp = Image.new("RGBA", (512, 170), (0, 0, 0, 0))
    d = ImageDraw.Draw(tmp)
    bb = d.textbbox((0, 0), text, font=f)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    x0, y0 = (512 - tw) // 2 - bb[0], 20 - bb[1]
    for i in range(6, 0, -1):             # dark extrusion
        d.text((x0 + i, y0 + i), text, font=f, fill=(28, 24, 22, 255))
    mask = Image.new("L", (512, 170), 0)
    ImageDraw.Draw(mask).text((x0, y0), text, font=f, fill=255)
    mask = mask.filter(ImageFilter.MaxFilter(5))   # chunkier letterforms
    # light stone fill, tiled at 2x for texture
    fill = Image.new("RGBA", (512, 170), (0, 0, 0, 0))
    s2 = tile("stone").resize((32, 32), Image.NEAREST).point(lambda v: min(255, int(v * 1.6)))
    for xx in range(0, 512, 32):
        for yy in range(0, 170, 32):
            fill.paste(s2, (xx, yy))
    tmp.paste(fill, (0, 0), mask)
    # white top edge highlight on the letters
    hi = mask.copy()
    ImageDraw.Draw(tmp).bitmap((0, 0), Image.composite(
        mask, Image.new("L", (512, 170), 0),
        mask.transform((512, 170), Image.AFFINE, (1, 0, 0, 0, 1, -2))), fill=(235, 235, 235, 255))
    c.alpha_composite(tmp, (0, 310))
    return c


def icon_g():
    """Single large white R with dark outline on the left face (hi-res face)."""
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    top = tile("grass_carried")
    rt = tile("grass_side_carried").copy()
    lt = tile("grass_side_carried").resize((32, 32), Image.NEAREST)
    m = glyph_mask("R", w=32, h=32, cell=4)
    d = ImageDraw.Draw(lt)
    d.bitmap((0, 0), m.filter(ImageFilter.MaxFilter(3)), fill=(25, 18, 14, 255))
    d.bitmap((0, 0), m, fill=(235, 235, 228, 255))
    draw_cube(c, top, lt, rt)
    return c


def icon_h():
    """Voxel-mosaic monogram: tiny grass-block cubes forming 'RG'."""
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    R = GLYPHS["R"]
    G = GLYPHS["G"]
    s = 16            # mini-cube screen spacing
    a, b, h = 30, 15, 32
    top, lt, rt = tile("grass_carried"), tile("grass_side_carried"), tile("grass_side_carried")
    x0 = 256 - 12 * s // 2
    y0 = 150
    # back-to-front: larger row index drawn last
    cells = []
    for r in range(7):
        for i, ch in enumerate(R[r]):
            if ch == "1":
                cells.append((r, i * s))
        for i, ch in enumerate(G[r]):
            if ch == "1":
                cells.append((r, 7 * s + i * s))
    for r, xo in cells:
        draw_cube(c, top, lt, rt, cx=x0 + xo + s // 2, cy=y0 + r * (b + h) // 2,
                  a=a // 2, b=b // 2, h=h // 2, outline=False)
    # bold pixel R behind? keep it clean — add subtle shadow
    return c


# ---------- REP | GAME word-on-face variants ----------
GLYPH3 = {
    "R": ["##.", "#.#", "##.", "#.#", "#.#"],
    "E": ["###", "#..", "##.", "#..", "###"],
    "P": ["##.", "#.#", "##.", "#..", "#.."],
    "G": ["###", "#..", "#.#", "#.#", "###"],
    "A": [".#.", "#.#", "###", "#.#", "#.#"],
    "M": ["#.#", "###", "#.#", "#.#", "#.#"],
}
GLYPH5 = {
    "R": ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
    "E": ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
    "P": ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    "G": [".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."],
    "A": [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "M": ["#...#", "##.##", "#.#.#", "#...#", "#...#", "#...#", "#...#"],
}


def word_mask(word, glyphs, w, h, cell=1, gap=1, y0=None, x0=None):
    gw = sum(len(glyphs[c][0]) * cell for c in word) + gap * (len(word) - 1)
    gh = len(glyphs[word[0]]) * cell
    if x0 is None:
        x0 = (w - gw) // 2
    if y0 is None:
        y0 = (h - gh) // 2
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    cx = x0
    for c in word:
        g = glyphs[c]
        for r, row in enumerate(g):
            for i, v in enumerate(row):
                if v != ".":
                    d.rectangle([cx + i * cell, y0 + r * cell,
                                 cx + (i + 1) * cell - 1, y0 + (r + 1) * cell - 1],
                                fill=255)
        cx += len(g[0]) * cell + gap
    return img


def paint_carve(tex, mask, dark=(48, 32, 20, 255), hi=(148, 102, 66, 255)):
    d = ImageDraw.Draw(tex)
    d.bitmap((0, 1), mask, fill=hi)
    d.bitmap((0, 0), mask, fill=dark)


def paint_white(tex, mask, scale=1):
    d = ImageDraw.Draw(tex)
    d.bitmap((0, 0), mask.filter(ImageFilter.MaxFilter(2 * scale + 1)),
             fill=(25, 18, 14, 255))
    d.bitmap((0, 0), mask, fill=(235, 235, 228, 255))


def paint_glow(tex, mask, color=(255, 60, 30, 255), fill=(255, 96, 42, 255),
               radius=1.6):
    halo = Image.new("RGBA", tex.size, (0, 0, 0, 0))
    ImageDraw.Draw(halo).bitmap((0, 0), mask, fill=color)
    tex.alpha_composite(halo.filter(ImageFilter.GaussianBlur(radius)))
    solid = Image.new("RGBA", tex.size, (0, 0, 0, 0))
    ImageDraw.Draw(solid).bitmap((0, 0), mask, fill=fill)
    tex.alpha_composite(solid)


def side_tex(face_size, painter):
    t = tile("grass_side_carried")
    if face_size != 16:
        t = t.resize((face_size, face_size), Image.NEAREST)
    else:
        t = t.copy()
    painter(t)
    return t


def rep_cube(lsize, lpaint, rsize=None, rpaint=None, **kw):
    """Cube with REP on the left face and GAME on the right."""
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    draw_cube(c, tile("grass_carried"), side_tex(lsize, lpaint),
              side_tex(rsize or lsize, rpaint), **kw)
    return c


def rep_masks(face_size, glyphs, cell, gap, dirt_top, dirt_bot):
    """(REP mask, GAME mask) placed in the dirt band of a face."""
    y0 = dirt_top + (dirt_bot - dirt_top - len(glyphs["R"]) * cell) // 2
    return (word_mask("REP", glyphs, face_size, face_size, cell, gap, y0),
            word_mask("GAME", glyphs, face_size, face_size, cell, gap, y0))


def rep_v(style, face_size, glyphs, cell, gap, dirt_top, dirt_bot, **kw):
    lm, rm = rep_masks(face_size, glyphs, cell, gap, dirt_top, dirt_bot)
    return rep_cube(face_size, lambda t: style(t, lm),
                    rpaint=lambda t: style(t, rm), **kw)


def rep1():  # 16px, 3x5 carved
    return rep_v(paint_carve, 16, GLYPH3, 1, 1, 5, 15)


def rep2():  # 16px, 3x5 glowing redstone
    return rep_v(paint_glow, 16, GLYPH3, 1, 1, 5, 15)


def rep3():  # 16px, 3x5 white + dark outline
    return rep_v(paint_white, 16, GLYPH3, 1, 1, 5, 15)


def rep4():  # 32px face, 5x7 white + dark outline
    return rep_v(lambda t, m: paint_white(t, m, scale=1), 32, GLYPH5, 1, 1,
                 10, 31)


def rep5():  # 32px face, 5x7 glowing redstone
    return rep_v(lambda t, m: paint_glow(t, m, radius=2.5), 32, GLYPH5, 1, 1,
                 10, 31)


def rep6():  # 32px face, silkscreen text; gold-texel fallback handled below
    def paint(t, word):
        m = Image.new("L", t.size, 0)
        d = ImageDraw.Draw(m)
        f = ImageFont.truetype(FONT_PIX, 11)
        bb = d.textbbox((0, 0), word, font=f)
        tw, th = bb[2] - bb[0], bb[3] - bb[1]
        d.text(((32 - tw) // 2 - bb[0], 17 - bb[1] + (24 - 17 - th) // 2),
               word, font=f, fill=255)
        # gold-block texels in the letter pixels, dark outline
        edge = m.filter(ImageFilter.MaxFilter(3))
        ImageDraw.Draw(t).bitmap((0, 0), edge, fill=(60, 42, 8, 255))
        t.paste(tile("gold_block").resize(t.size, Image.NEAREST), (0, 0), m)
    return rep_cube(32, lambda t: paint(t, "REP"),
                    rpaint=lambda t: paint(t, "GAME"))


def paint_extruded(tex, mask, off=2):
    """White letters with a dark drop-shadow extruded down-right (F style)."""
    d = ImageDraw.Draw(tex)
    sh = mask.transform(tex.size, Image.AFFINE, (1, 0, -off, 0, 1, -off))
    d.bitmap((0, 0), sh, fill=(25, 20, 18, 255))
    d.bitmap((0, 0), mask, fill=(235, 235, 228, 255))


def rep7():  # 32px face, 5x7, white + dark extrusion (F wordmark style)
    return rep_v(lambda t, m: paint_extruded(t, m, off=2), 32, GLYPH5, 1, 1,
                 10, 31)


def rep8():  # 16px face, 3x5, white + 1px extrusion
    return rep_v(lambda t, m: paint_extruded(t, m, off=1), 16, GLYPH3, 1, 1,
                 5, 15)


def grass_fringe_bottom():
    """Lowest green-dominant texel row of grass_side_carried (dirt starts after)."""
    a = np.array(tile("grass_side_carried")).astype(int)
    green = (a[..., 1] > a[..., 0] + 15) & (a[..., 1] > a[..., 2] + 15) & \
            (a[..., 3] > 200)
    rows = np.where(green.any(axis=1))[0]
    return rows.max() + 1


def rep8_face(frac, word, F=256):
    """FxF hi-res face: 3x5 glyphs at float scale, white + extruded shadow."""
    up = F // 16
    t = tile("grass_side_carried").resize((F, F), Image.NEAREST)
    dirt_top = grass_fringe_bottom() * up
    gap_px = 1                       # 1 glyph-px gap between letters
    units = 3 * len(word) + gap_px * (len(word) - 1)
    # shadow offset = 1 glyph px (same ratio as rep_8); fit word+shadow to frac
    ref_units = 3 * 4 + gap_px * 3          # GAME sets the shared scale
    s = frac * F / (ref_units + 1)
    off = s
    y0 = dirt_top + (F - dirt_top - 5 * s) / 2 - up   # centre the white glyphs, nudged up 1 block texel
    x0 = (F - units * s) / 2
    assert x0 + units * s + off <= F and y0 + 5 * s + off <= F, "shadow clips"
    print(f"{word}: y0 {y0:.1f} (dirt_top {dirt_top}), white x {x0:.1f}..{x0 + units * s:.1f}, shadow to {x0 + units * s + off:.1f} of {F}")
    d = ImageDraw.Draw(t)
    cx = x0
    for ch in word:
        g = GLYPH3[ch]
        for r, row in enumerate(g):
            for i, v in enumerate(row):
                if v != ".":
                    rect = [cx + i * s, y0 + r * s,
                            cx + (i + 1) * s, y0 + (r + 1) * s]
                    sh = [rect[0] + off, rect[1] + off,
                          rect[2] + off, rect[3] + off]
                    d.rectangle(sh, fill=(25, 20, 18, 255))
        cx += 3 * s + gap_px * s
    cx = x0
    for ch in word:
        g = GLYPH3[ch]
        for r, row in enumerate(g):
            for i, v in enumerate(row):
                if v != ".":
                    d.rectangle([cx + i * s, y0 + r * s,
                                 cx + (i + 1) * s, y0 + (r + 1) * s],
                                fill=(235, 235, 228, 255))
        cx += 3 * s + gap_px * s
    return t


def rep8_sized(frac):
    c = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    draw_cube(c, tile("grass_carried"), rep8_face(frac, "REP"),
              rep8_face(frac, "GAME"), outline=False)
    return c


def rep8s1():
    return rep8_sized(0.80)


def rep8s2():
    return rep8_sized(0.88)


def rep8s3():
    return rep8_sized(0.94)


REP8_VARIANTS = [("s1", rep8s1), ("s2", rep8s2), ("s3", rep8s3)]

REP_VARIANTS = [(1, rep1), (2, rep2), (3, rep3), (4, rep4), (5, rep5),
                (6, rep6), (7, rep7), (8, rep8)]

CONCEPTS = [("A", icon_a), ("B", icon_b), ("C", icon_c), ("D", icon_d),
            ("E", icon_e), ("F", icon_f), ("G", icon_g), ("H", icon_h)]


def main():
    os.makedirs(OUT, exist_ok=True)
    icons = {}
    for name, fn in CONCEPTS:
        img = fn()
        img.save(os.path.join(OUT, f"icon_{name}.png"))
        icons[name] = img
        print("wrote", name)

    # contact sheet: label | 256 on gray | 64/32/16 on a dark panel
    pad = 16
    row_h = 256 + 2 * pad
    label_w = 60
    small_sizes = [64, 32, 16]
    sheet_w = label_w + 256 + pad + sum(s + pad for s in small_sizes) + pad
    sheet = Image.new("RGBA", (sheet_w, row_h * len(icons)),
                      (128, 128, 128, 255))
    d = ImageDraw.Draw(sheet)
    lf = ImageFont.truetype(FONT_PIX, 40)
    dark_x = label_w + 256 + pad
    for i, (name, img) in enumerate(icons.items()):
        y = i * row_h
        d.rectangle([dark_x, y, sheet_w, y + row_h], fill=(48, 48, 52, 255))
        d.text((10, y + row_h // 2 - 20), name, font=lf, fill=(255, 220, 80, 255))
        sheet.alpha_composite(img.resize((256, 256), Image.LANCZOS),
                              (label_w, y + pad))
        x = dark_x + pad
        for s in small_sizes:
            small = img.resize((s, s), Image.LANCZOS)
            sheet.alpha_composite(small, (x, y + row_h // 2 - s // 2))
            x += s + pad
    sheet.convert("RGB").save(os.path.join(OUT, "sheet.png"))
    print("sheet done")

    # ---- REP | GAME variants ----
    reps = {}
    for n, fn in REP_VARIANTS:
        img = fn()
        img.save(os.path.join(OUT, f"rep_{n}.png"))
        reps[n] = img
        print("wrote rep", n)

    # 256px grid, 3 per row, gray 110
    cols, cell_g, gpad = 3, 256, 12
    rows = (len(reps) + cols - 1) // cols
    grid = Image.new("RGB", (cols * (cell_g + gpad) + gpad,
                             rows * (cell_g + gpad) + gpad), (110, 110, 110))
    for i, (n, img) in enumerate(reps.items()):
        r, cc = divmod(i, cols)
        grid.paste(img.resize((cell_g, cell_g), Image.LANCZOS).convert("RGB"),
                   (gpad + cc * (cell_g + gpad), gpad + r * (cell_g + gpad)),
                   img.resize((cell_g, cell_g), Image.LANCZOS).split()[3])
    grid.save(os.path.join(OUT, "rep_grid.png"))

    # rep_sheet: same layout as sheet.png
    names = list(reps.items())
    rsheet = Image.new("RGBA", (sheet_w, row_h * len(names)), (128, 128, 128, 255))
    rd = ImageDraw.Draw(rsheet)
    for i, (n, img) in enumerate(names):
        y = i * row_h
        rd.rectangle([dark_x, y, sheet_w, y + row_h], fill=(48, 48, 52, 255))
        rd.text((4, y + row_h // 2 - 20), str(n), font=lf, fill=(255, 220, 80, 255))
        rsheet.alpha_composite(img.resize((256, 256), Image.LANCZOS),
                               (label_w, y + pad))
        x = dark_x + pad
        for s in small_sizes:
            rsheet.alpha_composite(img.resize((s, s), Image.LANCZOS),
                                   (x, y + row_h // 2 - s // 2))
            x += s + pad
    rsheet.convert("RGB").save(os.path.join(OUT, "rep_sheet.png"))
    print("rep outputs done")

    # ---- refined rep8 size variants ----
    r8 = {}
    for name, fn in REP8_VARIANTS:
        img = fn()
        img.save(os.path.join(OUT, f"rep8_{name}.png"))
        r8[name] = img
        print("wrote rep8", name)
    r8["r8"] = reps[8]   # original texel-snapped rep_8 for comparison

    # 2x2 grid at 256, gray 110, labelled
    grid = Image.new("RGB", (2 * (cell_g + gpad) + gpad,
                             2 * (cell_g + gpad) + gpad), (110, 110, 110))
    gd = ImageDraw.Draw(grid)
    gf = ImageFont.truetype(FONT_PIX, 24)
    for i, (name, img) in enumerate(r8.items()):
        r, cc = divmod(i, 2)
        x, y = gpad + cc * (cell_g + gpad), gpad + r * (cell_g + gpad)
        sm = img.resize((cell_g, cell_g), Image.LANCZOS)
        grid.paste(sm.convert("RGB"), (x, y), sm.split()[3])
        gd.text((x + 6, y + 6), name, font=gf, fill=(255, 220, 80))
    grid.save(os.path.join(OUT, "rep8_grid.png"))

    # rep8_sheet: same layout as rep_sheet
    sheet8 = Image.new("RGBA", (sheet_w, row_h * len(r8)), (128, 128, 128, 255))
    sd = ImageDraw.Draw(sheet8)
    for i, (name, img) in enumerate(r8.items()):
        y = i * row_h
        sd.rectangle([dark_x, y, sheet_w, y + row_h], fill=(48, 48, 52, 255))
        sd.text((2, y + row_h // 2 - 20), name, font=lf, fill=(255, 220, 80, 255))
        sheet8.alpha_composite(img.resize((256, 256), Image.LANCZOS),
                               (label_w, y + pad))
        x = dark_x + pad
        for s_ in small_sizes:
            sheet8.alpha_composite(img.resize((s_, s_), Image.LANCZOS),
                                   (x, y + row_h // 2 - s_ // 2))
            x += s_ + pad
    sheet8.convert("RGB").save(os.path.join(OUT, "rep8_sheet.png"))
    print("rep8 outputs done")


if __name__ == "__main__":
    main()
