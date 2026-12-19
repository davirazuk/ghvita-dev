#!/usr/bin/env python3
"""Stage Tour style HUD art for the game's own HUD (Options > HUD: Stage Tour's): drawn here as pictures - bevels,
gradients, gloss, soft shadows, smooth edges - instead of flat shapes put together at run time (the user: "cheap / low
quality"). Everything is drawn 4x and scaled down.

    tools/mkhud_st.py [out.png]      (default assets/hud_st.png; kept in git, as the display font is)

The atlas (1024 x 1024), every slot at a fixed place game.c knows (HST_* there):
    plate        0,   0, 640 x 112   a score / streak plate: shadow, metal bezel, glossy body, an inset LCD window
                                     from x 112 (the icon's room left of it)
    dial         0, 128, 320 x 320   the multiplier's dial: shadow, metal bezel, the segments' dark track, the inner
                                     bevel, a glass face
    segment    320, 128, 320 x 320   one of its twelve segments, at twelve o'clock, white (tinted and turned in code)
    seg glow   640, 128, 320 x 320   the same, blurred (added over lit ones)
    metal        0, 464, 256 x 512   brushed gunmetal, streaks running down (the housings' top, stretched along them)
    tube       256, 464, 256 x  32   a glass tube's shading across its width (white, times the meter's colour)
    cap        512, 464, 128 x 128   a soft round glow (the fill's end)
"""
import math
import os
import random
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

SS = 4
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'assets',
                                                          'hud_st.png')


def vgrad(w, h, top, bottom):
    """a vertical gradient, RGBA"""
    g = Image.new('RGBA', (w, h))
    px = g.load()
    for y in range(h):
        t = y / max(1, h - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(4))
        for x in range(w):
            px[x, y] = c
    return g


def vgrad_fast(w, h, top, bottom):
    col = Image.new('RGBA', (1, h))
    px = col.load()
    for y in range(h):
        t = y / max(1, h - 1)
        px[0, y] = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(4))
    return col.resize((w, h))


def rmask(w, h, box, r):
    m = Image.new('L', (w, h), 0)
    ImageDraw.Draw(m).rounded_rectangle(box, r, fill=255)
    return m


def paste_masked(dst, src, mask):
    dst.alpha_composite(Image.composite(src, Image.new('RGBA', src.size, (0, 0, 0, 0)), mask))


def plate(W=640, H=112):
    w, h = W * SS, H * SS
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    pad = 8 * SS
    box = (pad, pad, w - pad, h - pad - 4 * SS)
    r = 18 * SS
    # the shadow under it
    sh = rmask(w, h, (box[0], box[1] + 6 * SS, box[2], box[3] + 6 * SS), r).filter(ImageFilter.GaussianBlur(7 * SS))
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, h), 0),) * 3 + (sh.point(lambda v: v * 150 // 255),)))
    # the bezel: brushed metal, light at its top edge, dark at its foot
    paste_masked(im, vgrad_fast(w, h, (196, 202, 214, 255), (70, 74, 84, 255)), rmask(w, h, box, r))
    # the body inset in it: dark glossy, a shade lighter at its top
    b = 4 * SS
    body = (box[0] + b, box[1] + b, box[2] - b, box[3] - b)
    paste_masked(im, vgrad_fast(w, h, (58, 62, 72, 255), (22, 23, 28, 255)), rmask(w, h, body, r - b))
    # the gloss over its top half
    gl = rmask(w, h, (body[0] + 2 * SS, body[1] + 2 * SS, body[2] - 2 * SS, (body[1] + body[3]) // 2), r - b - 2 * SS)
    paste_masked(im, vgrad_fast(w, h, (255, 255, 255, 46), (255, 255, 255, 0)).crop((0, 0, w, h)), gl)
    # the LCD window: recessed (its inner shadow at its top), glass across it
    lw = (112 * SS, body[1] + 9 * SS, body[2] - 12 * SS, body[3] - 9 * SS)
    paste_masked(im, Image.new('RGBA', (w, h), (150, 156, 170, 90)),
                 rmask(w, h, (lw[0] - SS, lw[1] - SS, lw[2] + SS, lw[3] + 2 * SS), 9 * SS))
    paste_masked(im, vgrad_fast(w, h, (4, 5, 7, 255), (12, 13, 17, 255)), rmask(w, h, lw, 8 * SS))
    inner = rmask(w, h, lw, 8 * SS)
    shadow = Image.new('L', (w, h), 0)
    ImageDraw.Draw(shadow).rectangle((lw[0], lw[1], lw[2], lw[1] + 7 * SS), fill=170)
    shadow = ImageChops.multiply(shadow.filter(ImageFilter.GaussianBlur(3 * SS)), inner)
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, h), 0),) * 3 + (shadow,)))
    glass = rmask(w, h, (lw[0] + 3 * SS, lw[1] + 3 * SS, lw[2] - 3 * SS, (lw[1] + lw[3]) // 2), 6 * SS)
    paste_masked(im, Image.new('RGBA', (w, h), (255, 255, 255, 14)), glass)
    # a fine light line along the bezel's top edge
    line = Image.new('L', (w, h), 0)
    ImageDraw.Draw(line).rounded_rectangle(box, r, outline=255, width=SS)
    top_only = Image.new('L', (w, h), 0)
    ImageDraw.Draw(top_only).rectangle((0, 0, w, box[1] + r), fill=255)
    line = ImageChops.multiply(line, top_only)
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, h), 255),) * 3 + (line.point(lambda v: v * 180 // 255),)))
    return im.resize((W, H), Image.LANCZOS)


def ring(w, cx, cy, r0, r1):
    m = Image.new('L', (w, w), 0)
    d = ImageDraw.Draw(m)
    d.ellipse((cx - r1, cy - r1, cx + r1, cy + r1), fill=255)
    d.ellipse((cx - r0, cy - r0, cx + r0, cy + r0), fill=0)
    return m


def disc(w, cx, cy, r):
    m = Image.new('L', (w, w), 0)
    ImageDraw.Draw(m).ellipse((cx - r, cy - r, cx + r, cy + r), fill=255)
    return m


def dial(S=320):
    w = S * SS
    c = w / 2
    R = w * 0.44             # the bezel's outer radius (room left for the shadow)
    im = Image.new('RGBA', (w, w), (0, 0, 0, 0))
    sh = disc(w, c, c + 7 * SS, R).filter(ImageFilter.GaussianBlur(9 * SS))
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, w), 0),) * 3 + (sh.point(lambda v: v * 170 // 255),)))
    # the bezel: metal lit from the top left
    bz = Image.new('RGBA', (w, w))
    px = bz.load()
    for y in range(0, w, 2):
        for x in range(0, w, 2):
            dx, dy = (x - c) / R, (y - c) / R
            lit = max(0.0, min(1.0, 0.55 - 0.45 * (dx * 0.6 + dy * 0.8)))
            v = int(60 + 150 * lit)
            col = (v, v + 4, v + 14, 255)
            px[x, y] = col
            px[x + 1, y] = col
            px[x, y + 1] = col
            px[x + 1, y + 1] = col
    paste_masked(im, bz, ring(w, c, c, R * 0.86, R))
    # the segments' track: dark
    paste_masked(im, Image.new('RGBA', (w, w), (16, 17, 21, 255)), disc(w, c, c, R * 0.86))
    # the inner bevel ring: lit at the top, dark at the foot
    paste_masked(im, vgrad_fast(w, w, (150, 156, 170, 255), (40, 42, 48, 255)), ring(w, c, c, R * 0.52, R * 0.6))
    # the face: dark glass, a little light at its middle, a sheen over its top
    face = Image.new('RGBA', (w, w))
    fp = face.load()
    for y in range(0, w, 2):
        for x in range(0, w, 2):
            d = math.hypot(x - c, y - c) / (R * 0.52)
            v = int(30 - 14 * min(1.0, d))
            col = (v, v + 1, v + 4, 255)
            fp[x, y] = col
            fp[x + 1, y] = col
            fp[x, y + 1] = col
            fp[x + 1, y + 1] = col
    paste_masked(im, face, disc(w, c, c, R * 0.52))
    sheen = Image.new('L', (w, w), 0)
    ImageDraw.Draw(sheen).ellipse((c - R * 0.44, c - R * 0.48, c + R * 0.44, c + R * 0.02), fill=40)
    sheen = ImageChops.multiply(sheen.filter(ImageFilter.GaussianBlur(4 * SS)), disc(w, c, c, R * 0.5))
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, w), 255),) * 3 + (sheen,)))
    # light on the bezel's outer edge
    edge = ring(w, c, c, R - 1.5 * SS, R)
    im.alpha_composite(Image.merge('RGBA', (Image.new('L', (w, w), 230),) * 3 + (edge.point(lambda v: v * 120 // 255),)))
    return im.resize((S, S), Image.LANCZOS)


def segment(S=320, glow=False):
    """the twelve o'clock segment of the dial's ring, white, its edges soft (its track: radius 0.62..0.84 of R)"""
    w = S * SS
    c = w / 2
    R = w * 0.44
    m = ring(w, c, c, R * 0.62, R * 0.84)
    wedge = Image.new('L', (w, w), 0)
    half = math.radians(15 - 3.2)          # 30 degrees each, a gap between
    pts = [(c, c)]
    for k in range(21):
        a = -math.pi / 2 - half + 2 * half * k / 20
        pts.append((c + math.cos(a) * R * 1.2, c + math.sin(a) * R * 1.2))
    ImageDraw.Draw(wedge).polygon(pts, fill=255)
    m = ImageChops.multiply(m, wedge)
    if glow:
        m = m.filter(ImageFilter.GaussianBlur(10 * SS)).point(lambda v: min(255, v * 2))
    im = Image.merge('RGBA', (Image.new('L', (w, w), 255),) * 3 + (m,))
    return im.resize((S, S), Image.LANCZOS)


def metal(W=256, H=512):
    random.seed(7)
    im = Image.new('L', (W, H), 128)
    px = im.load()
    for x in range(W):
        base = 128 + random.randint(-10, 10)
        for y in range(H):
            px[x, y] = max(0, min(255, base + random.randint(-4, 4)))
    im = im.filter(ImageFilter.GaussianBlur((0.6, 0)))
    im = im.resize((W, H)).filter(ImageFilter.BoxBlur(0))
    # streaks run down the picture (along the housing): blur along y
    im = im.filter(ImageFilter.GaussianBlur((0.4, 6)))
    rgb = im.point(lambda v: v)
    return Image.merge('RGBA', (rgb, rgb, rgb.point(lambda v: min(255, v + 6)), Image.new('L', (W, H), 255)))


def tube(W=256, H=32):
    """across a glass tube: darker at its edges, a bright band a third of the way in, white (times the colour)"""
    im = Image.new('RGBA', (W, H))
    px = im.load()
    for x in range(W):
        t = x / (W - 1)
        body = 0.62 + 0.38 * math.sin(math.pi * t)
        hi = math.exp(-((t - 0.32) / 0.09) ** 2) * 0.55
        v = min(1.0, body + hi)
        a = 255
        for y in range(H):
            px[x, y] = (int(255 * v), int(255 * v), int(255 * v), a)
    return im


def cap(S=128):
    w = S
    im = Image.new('L', (w, w), 0)
    ImageDraw.Draw(im).ellipse((w * 0.3, w * 0.3, w * 0.7, w * 0.7), fill=255)
    im = im.filter(ImageFilter.GaussianBlur(w * 0.12))
    return Image.merge('RGBA', (Image.new('L', (w, w), 255),) * 3 + (im,))


def main():
    atlas = Image.new('RGBA', (1024, 1024), (0, 0, 0, 0))
    atlas.paste(plate(), (0, 0))
    atlas.paste(dial(), (0, 128))
    atlas.paste(segment(), (320, 128))
    atlas.paste(segment(glow=True), (640, 128))
    atlas.paste(metal(), (0, 464))
    atlas.paste(tube(), (256, 464))
    atlas.paste(cap(), (512, 464))
    atlas.save(OUT, optimize=True)
    print('wrote', OUT)


if __name__ == '__main__':
    main()
