#!/usr/bin/env python3
"""The game's icons and the still pictures round it: the neon sign (tools/mklogo.py) in the dark, with its light on what's behind it, and nothing else. (The title screen is the game's own: a stage, the player's rocker, the sign.
src/main.c, title_screen.)

  mkart.py icons                     every icon: vita/icons/ (icon_512.png, icon0.png, ghvita.ico, livearea/bg.png and startup.png) and the phone's (android/app/src/main/res)
  mkart.py picture W H OUT.png       a screen of it (a PS5's as it starts: 3840 2160)
  mkart.py home W H OUT.png          the same behind a title on a PS5's home screen, which writes on the left and along the bottom
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mklogo
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def blur(a, r):
    """a soft-edged copy (three box filters: a gauss, near enough), for one plane or three"""
    if a.ndim == 3:
        return np.stack([blur(a[..., c], r) for c in range(a.shape[2])], axis=2)
    n = max(1, int(round(r * 1.18)))
    for _ in range(3):
        for ax in (0, 1):
            p = np.concatenate([np.repeat(np.take(a, [0], ax), n + 1, ax), a, np.repeat(np.take(a, [-1], ax), n, ax)], ax)
            c = np.cumsum(p, axis=ax, dtype=np.float64)
            m = a.shape[ax]
            hi, lo = np.take(c, np.arange(2 * n + 1, 2 * n + 1 + m), ax), np.take(c, np.arange(0, m), ax)
            a = ((hi - lo) / (2 * n + 1)).astype(np.float32)
    return a


def dark(w, h, lit=None, seed=1):
    """a dark room, `lit` (a picture the same size, clear but for the sign) throwing its light on the wall. In full numbers and with a little grain: slow ramps in 256 steps come out as contour lines"""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    far = np.clip(np.hypot((xx - w / 2) / w, (yy - h / 2) / h) * 1.5, 0, 1)[..., None]
    px = np.array((15, 8, 30), np.float32) * (1 - far) + np.array((4, 2, 11), np.float32) * far
    if lit is not None:
        a = np.asarray(lit, np.float32); glow = a[..., :3] * a[..., 3:] / 255; wide = np.nonzero(a[..., 3].max(0) > 40)[0]; r = max(4, np.ptp(wide)) if len(wide) else w
        px = px + sum(blur(glow, r * q) * v for q, v in ((0.07, 0.10), (0.18, 0.20), (0.42, 0.26)))
    return Image.fromarray(np.clip(px + np.random.default_rng(seed).normal(0.5, 1.6, (h, w, 1)).astype(np.float32), 0, 255).astype(np.uint8))


def hang(w, h, cx, cy, width, words=mklogo.WORDS, tall=330 / 512, bold=1.3):
    """the sign's own layer in a picture w x h: its middle at cx, cy"""
    s = mklogo.sign(int(width), int(width * tall), words, bold); a = Image.new('RGBA', (w, h)); a.paste(s, (int(cx - s.width / 2), int(cy - s.height / 2))); return a


def room(w, h, *where, **how):
    s = hang(w, h, *where, **how); im = dark(w, h, s).convert('RGBA'); im.alpha_composite(s); return im.convert('RGB')


def icon(s, wide=0.94, bold=2.6):
    """for corners that stay on: both words as wide as it goes"""
    return room(s, s, s / 2, s / 2, s * wide, words=mklogo.SQUARE, tall=1.0, bold=bold)


def wide(w, h):
    """a screen of it, lying or standing"""
    return room(w, h, w / 2, h * 0.46, w * 0.86 if h > w else min(w * 0.62, h * 1.10))


def home(w, h):
    return room(w, h, w * 0.68, h * 0.38, w * 0.44)


def livearea():
    """the Vita's screen behind the start card (840 x 500; the card on the right, style psmobile: nothing of note from 505 to 815, 155 to 345), and the card (280 x 158, its button over its foot)"""
    bg = room(840, 500, 252, 236, 440)
    k = 4; w, h = 280 * k, 158 * k; card = room(w, h, w / 2, h * 0.38, w * 0.66).convert('RGBA')
    m, rim = Image.new('L', (w, h)), Image.new('L', (w, h)); ImageDraw.Draw(m).rounded_rectangle((2, 2, w - 3, h - 3), 40, fill=255); ImageDraw.Draw(rim).rounded_rectangle((8, 8, w - 9, h - 9), 36, outline=255, width=10)
    t = np.linspace(0, 1, w, dtype=np.float32)[None, :, None]; tube = Image.fromarray(np.broadcast_to(np.array(mklogo.PINK, np.float32) * (1 - t) + np.array(mklogo.BLUE, np.float32) * t, (h, w, 3)).astype(np.uint8))
    card.paste(tube, (0, 0), rim); card.putalpha(m)
    return bg, card.resize((280, 158), Image.LANCZOS)


def themed(s, words=mklogo.SQUARE):
    """a phone's icon in one colour (Android 13's themed icons): the letters, cut out"""
    a = np.asarray(mklogo.sign(s * 2, s * 2, words, 3.2), np.float32); m = np.clip((a[..., :3].min(2) * a[..., 3] / 255 - 95) / 60, 0, 1)
    im = Image.new('RGBA', (s * 2, s * 2), (255, 255, 255, 0)); im.putalpha(Image.fromarray((m * 255).astype(np.uint8))); return im.resize((s, s), Image.LANCZOS)


def vita_png(im, path, w, h, logo=None):
    """as a Vita takes them: 8 bits, a palette of 256, dithered (its light is all slow ramps: undithered it was a map of contour lines). Some of the palette is the name's own"""
    im = im.resize((w, h), Image.LANCZOS) if im.size != (w, h) else im
    alpha = im.getchannel('A') if im.mode == 'RGBA' else None
    rgb = im.convert('RGB')
    learn = Image.new('RGB', (w, h + (h // 3 if logo else 0)))
    learn.paste(rgb, (0, 0))
    if logo:
        tubes = logo.convert('RGBA')
        tubes = Image.alpha_composite(Image.new('RGBA', tubes.size, (0, 0, 0, 255)), tubes).convert('RGB').resize((w, h // 3), Image.LANCZOS)
        learn.paste(tubes, (0, h))
    pal = learn.quantize(256 if alpha is None else 240, method=Image.Quantize.MAXCOVERAGE, kmeans=4)
    out = rgb.quantize(palette=pal, dither=Image.Dither.FLOYDSTEINBERG)
    if alpha is None:
        out.save(path, optimize=True)
        return
    # (the start card's round corners: a few steps of see-through at its edge, the rest solid)
    px, a, table = np.array(out), np.asarray(alpha), pal.getpalette()[:240 * 3]
    edge = np.array(rgb)[(a > 8) & (a < 247)]
    tone = edge.mean(axis=0) if len(edge) else np.zeros(3)
    steps = 15
    for k in range(steps + 1):
        table += [int(v) for v in tone]
    px = np.where(a >= 247, px, 240 + np.clip(np.round(a / 255 * steps), 0, steps).astype(np.uint8)).astype(np.uint8)
    q = Image.fromarray(px, 'P')
    q.putpalette(table[:768])
    q.save(path, optimize=True, transparency=bytes([255] * 240 + [int(round(k * 255 / steps)) for k in range(steps + 1)]))


def icons():
    V, A = os.path.join(ROOT, 'vita/icons'), os.path.join(ROOT, 'android/app/src/main/res')
    os.makedirs(os.path.join(V, 'livearea'), exist_ok=True)
    logo, big = mklogo.sign(512, 330), icon(1024)
    big.resize((512, 512), Image.LANCZOS).save(os.path.join(V, 'icon_512.png'), optimize=True)
    big.save(os.path.join(V, 'ghvita.ico'), sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
    vita_png(icon(512, 0.80), os.path.join(V, 'icon0.png'), 128, 128, logo)        # (a round bubble: in from the corners)
    bg, card = livearea()
    vita_png(bg, os.path.join(V, 'livearea/bg.png'), 840, 500, logo)
    vita_png(card, os.path.join(V, 'livearea/startup.png'), 280, 158)
    vita_png(wide(1920, 1088), os.path.join(V, 'pic0.png'), 960, 544, logo)
    # the phone's: two layers of 108, the middle 72 of them seen, the name inside the middle 66
    front = hang(1032, 1032, 516, 516, 1032 * 0.565, words=mklogo.SQUARE, tall=1.0, bold=2.6); back = dark(1032, 1032, front)
    one = Image.new('RGBA', (1032, 1032), (255, 255, 255, 0)); m = themed(int(1032 * 0.565)); one.paste(m, ((1032 - m.width) // 2, (1032 - m.height) // 2))
    for d, n in (('mdpi', 108), ('hdpi', 162), ('xhdpi', 216), ('xxhdpi', 324), ('xxxhdpi', 432)):
        to = os.path.join(A, 'mipmap-' + d)
        os.makedirs(to, exist_ok=True)
        back.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_back.webp'), quality=92, method=6)
        front.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_front.webp'), quality=92, method=6)
        one.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_one.webp'), lossless=True)
    # (the one lying down is everybody's, the other a phone's held upright: with both only for their own way, Android's check of the package stopped it. 1289 and 1291 reached no phone)
    for way, im in (('nodpi', wide(1600, 740)), ('port-nodpi', wide(740, 1600))):
        to = os.path.join(A, 'drawable-' + way)
        os.makedirs(to, exist_ok=True)
        im.save(os.path.join(to, 'start.webp'), quality=90, method=6)
    # what the game shows if it hasn't one of its stages to put behind the sign: the dark, its light on it
    s = hang(960, 544, 291, 195, 470); small = Image.new('RGB', (1024, 1024)); small.paste(dark(960, 544, s)); small.save(os.path.join(ROOT, 'assets/bg_title.jpg'), quality=94, subsampling=0)


def main():
    a = sys.argv[1:]
    if a == ['icons']:
        icons()
    elif len(a) == 4 and a[0] in ('home', 'picture'):
        (home if a[0] == 'home' else wide)(int(a[1]), int(a[2])).save(a[3])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
