#!/usr/bin/env python3
"""Stage Dive's icons: the Guitar Hero wordmark (assets/raw/logo.rgba, the game's own title logo) over a dark stage
with warm spotlights, plain STAGE DIVE under it (no ribbon, no sticker, no World Tour).

    python3 tools/mkicons.py <a bold display .ttf (Anton)> [out dir, default vita/icons]

Writes icon_512.png (the master: Android's launcher sizes and Linux's 256 come from it), ghvita.ico (Windows),
and the Vita's
icon0.png (128), livearea/bg.png (840x500) and livearea/startup.png (280x158). The workflows put these over the
carried ones."""
import os
import struct
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')


def raw(name):
    d = open(os.path.join(ROOT, 'assets', 'raw', name + '.rgba'), 'rb').read()
    w, h = struct.unpack('<II', d[:8])
    return Image.frombytes('RGBA', (w, h), d[8:8 + w * h * 4])


def wordmark():
    """The Guitar Hero part of the title logo, trimmed to what's drawn."""
    logo = raw('logo')
    a = logo.getchannel('A')
    # the logo's own STAGE DIVE line sits under the wordmark: keep the rows above the gap between them
    rows = [a.crop((0, y, logo.width, y + 1)).getextrema()[1] for y in range(logo.height)]
    last = max(y for y, v in enumerate(rows) if v > 40)
    gap_end = last
    y = last
    while y > 0 and rows[y] > 40:
        y -= 1
    while y > 0 and rows[y] <= 40:
        y -= 1
    cut = y + 1 if y > logo.height * 0.5 else logo.height
    g = logo.crop((0, 0, logo.width, cut))
    return g.crop(g.getchannel('A').point(lambda v: 255 if v > 20 else 0).getbbox())


def stage(w, h, cx, cy):
    """Near black, a red-brown glow behind the logo, three warm beams from above, a little haze at the floor."""
    bg = Image.new('RGB', (w, h), (8, 5, 10))
    glow = Image.new('L', (w, h), 0)
    ImageDraw.Draw(glow).ellipse((cx - w * 0.62, cy - h * 0.55, cx + w * 0.62, cy + h * 0.55), fill=255)
    glow = glow.filter(ImageFilter.GaussianBlur(w * 0.18))
    bg = Image.composite(Image.new('RGB', (w, h), (62, 14, 14)), bg, glow)
    beams = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(beams)
    for x0, x1, spread, k in ((0.5, 0.5, 0.17, 150), (0.08, 0.30, 0.10, 120), (0.92, 0.70, 0.10, 120)):
        top = (x0 * w, -h * 0.02)
        d.polygon([top, ((x1 - spread) * w, h * 1.05), ((x1 + spread) * w, h * 1.05)], fill=k)
    beams = beams.filter(ImageFilter.GaussianBlur(w * 0.022))
    # brighter near the lamps, fading down to the floor
    fade = Image.linear_gradient('L').resize((w, h)).point(lambda v: 255 - v * 0.6)
    beams = ImageChops.multiply(beams, fade)
    warm = Image.new('RGB', (w, h), (255, 176, 84))
    bg = Image.composite(warm, bg, beams.point(lambda v: v * 0.5))
    # the lamps themselves, at the top edge
    lamps = Image.new('L', (w, h), 0)
    ld = ImageDraw.Draw(lamps)
    for x0 in (0.08, 0.5, 0.92):
        r = w * 0.03
        ld.ellipse((x0 * w - r, -r * 0.6, x0 * w + r, r * 1.4), fill=255)
    lamps = lamps.filter(ImageFilter.GaussianBlur(w * 0.02))
    bg = Image.composite(Image.new('RGB', (w, h), (255, 236, 200)), bg, lamps)
    haze = Image.new('L', (w, h), 0)
    ImageDraw.Draw(haze).rectangle((0, h * 0.78, w, h), fill=90)
    haze = haze.filter(ImageFilter.GaussianBlur(h * 0.08))
    bg = Image.composite(Image.new('RGB', (w, h), (60, 24, 20)), bg, haze)
    # a soft vignette
    vig = Image.new('L', (w, h), 0)
    ImageDraw.Draw(vig).ellipse((-w * 0.15, -h * 0.15, w * 1.15, h * 1.15), fill=255)
    vig = vig.filter(ImageFilter.GaussianBlur(w * 0.12))
    return Image.composite(bg, Image.new('RGB', (w, h), (0, 0, 0)), vig).convert('RGBA')


def shadowed(layer, blur, offset, alpha=200, glow=None):
    """A layer with a dark drop shadow under it (and an optional coloured glow)."""
    a = layer.getchannel('A')
    out = Image.new('RGBA', layer.size, (0, 0, 0, 0))
    if glow:
        g = Image.new('RGBA', layer.size, glow[:3] + (0,))
        g.putalpha(a.filter(ImageFilter.GaussianBlur(blur * 2)).point(lambda v: min(255, v * glow[3] // 255)))
        out = Image.alpha_composite(out, g)
    sh = Image.new('RGBA', layer.size, (0, 0, 0, 0))
    sh.putalpha(ImageChops.offset(a, offset[0], offset[1]).filter(ImageFilter.GaussianBlur(blur)).point(lambda v: v * alpha // 255))
    out = Image.alpha_composite(out, sh)
    return Image.alpha_composite(out, layer)


def title_text(text, font_path, height, stroke):
    """STAGE DIVE in gold to orange, a dark edge round it."""
    f = ImageFont.truetype(font_path, height)
    l, t, r, b = f.getbbox(text, stroke_width=stroke)
    w, h = r - l + 4, b - t + 4
    mask = Image.new('L', (w, h), 0)
    ImageDraw.Draw(mask).text((-l + 2, -t + 2), text, font=f, fill=255)
    edge = Image.new('L', (w, h), 0)
    ImageDraw.Draw(edge).text((-l + 2, -t + 2), text, font=f, fill=255, stroke_width=stroke, stroke_fill=255)
    grad = Image.new('RGBA', (w, h))
    for y in range(h):
        k = y / max(1, h - 1)
        c = (int(255 - 10 * k), int(222 - 110 * k), int(130 - 105 * k), 255)
        ImageDraw.Draw(grad).line((0, y, w, y), fill=c)
    out = Image.new('RGBA', (w, h), (26, 8, 4, 0))
    out.putalpha(edge)
    out = Image.alpha_composite(out, Image.composite(grad, Image.new('RGBA', (w, h), (0, 0, 0, 0)), mask))
    return out


def compose(w, h, font_path, logo_w, text_h, logo_y, gap, cx=None):
    cx = w // 2 if cx is None else cx
    base = stage(w, h, cx, logo_y + logo_w * 0.35)
    wm = wordmark()
    wm = wm.resize((logo_w, round(wm.height * logo_w / wm.width)), Image.LANCZOS)
    txt = title_text('STAGE DIVE', font_path, text_h, max(2, text_h // 9))
    if txt.width > logo_w * 1.02:
        txt = txt.resize((round(logo_w * 1.02), round(txt.height * logo_w * 1.02 / txt.width)), Image.LANCZOS)
    layer = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    layer.paste(wm, (cx - wm.width // 2, logo_y), wm)
    ty = logo_y + wm.height + gap - round(wm.height * 0.11)     # over the wordmark's clipped foot, as its banner sat
    layer.paste(txt, (cx - txt.width // 2, ty), txt)
    layer = shadowed(layer, max(2, w // 90), (0, max(1, w // 160)), 210, (255, 120, 40, 110))
    return Image.alpha_composite(base, layer)


def indexed(im):
    """256 colours, as the Vita wants its LiveArea pictures: the palette first, then dithered onto it (smooth lamps)."""
    rgb = im.convert('RGB')
    pal = rgb.quantize(256, method=Image.Quantize.MEDIANCUT)
    return rgb.quantize(palette=pal, dither=Image.Dither.FLOYDSTEINBERG)


def main():
    font = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'vita', 'icons')
    os.makedirs(os.path.join(out, 'livearea'), exist_ok=True)
    # the icon: what matters inside the Vita's round bubble (the middle 80%)
    master = compose(512, 512, font, 350, 96, 96, 0)
    master.save(os.path.join(out, 'icon_512.png'))
    # Windows' .exe icon, every size Explorer asks for
    master.save(os.path.join(out, 'ghvita.ico'), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
    icon = master.resize((128, 128), Image.LANCZOS)
    indexed(icon).save(os.path.join(out, 'icon0.png'), optimize=True)
    # the LiveArea: the logo to the left of a wide stage, as the old one stood
    bg = compose(840, 500, font, 330, 84, 70, 0, cx=230)
    indexed(bg).save(os.path.join(out, 'livearea', 'bg.png'), optimize=True)
    st = compose(280, 158, font, 140, 36, 16, 0)
    indexed(st).save(os.path.join(out, 'livearea', 'startup.png'), optimize=True)
    print('icons in', out)


if __name__ == '__main__':
    main()
