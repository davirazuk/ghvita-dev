#!/usr/bin/env python3
"""The game's own mark: STAGE over DIVE as a neon sign, pink over blue, nothing but tubes of light. The letters are Monoton's (tools/fonts, SIL Open Font License).
  mklogo.py OUT.png [WIDTH]      (1024 x 660 unless said; clear behind)"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont
FONT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fonts/Monoton-Regular.ttf')


PINK, BLUE = (255, 24, 140), (0, 178, 255)
WORDS = (('STAGE', .125, .86, PINK), ('DIVE', .530, .74, BLUE))         # (each one's top, a share of the height; how wide, a share of the width)
SQUARE = (('STAGE', .190, .90, PINK), ('DIVE', .505, .90, BLUE))        # (the same for an icon: both as wide as it goes)


def sign(width, height, words=WORDS, bold=1.3):
    """the sign, clear behind it. bold: how much the glass is thickened"""
    k = 2; W, H = width * k, height * k; u = W / 1024
    im = np.zeros((H, W, 4), np.float32)
    def lay(a, col):
        a = np.clip(a, 0, 1)[..., None]; col = np.asarray(col, np.float32); o = im[..., 3:]; n = a + o * (1 - a)
        im[..., :3] = np.where(n > 0, (col * a + im[..., :3] * o * (1 - a)) / np.maximum(n, 1e-6), 0); im[..., 3:] = n
    def soft(m, r):                     # (in full numbers: a glow in 256 steps ends in a line of its own)
        a, n = np.asarray(m, np.float32) / 255, max(1, int(round(r * u * 0.98)))
        for _ in range(3):
            for ax in (0, 1):
                q = [(0, 0), (0, 0)]; q[ax] = (n + 1, n); c = np.cumsum(np.pad(a, q), ax, np.float64); L = a.shape[ax]
                a = ((np.take(c, np.arange(L) + 2 * n + 1, ax) - np.take(c, np.arange(L), ax)) / (2 * n + 1)).astype(np.float32)
        return a
    hung = []
    for t, y, wide, col in words:
        f = ImageFont.truetype(FONT, 600); b = f.getbbox(t); f = ImageFont.truetype(FONT, int(600 * wide * W / (b[2] - b[0]))); b = f.getbbox(t)
        m = Image.new('L', (W, H)); ImageDraw.Draw(m).text(((W - b[0] - b[2]) / 2, H * y - b[1]), t, font=f, fill=255, stroke_width=round(bold * u), stroke_fill=255); hung.append((m, col))
    for m, col in hung: lay(1 - np.exp(-soft(m, 20) * 2.4), (8, 3, 20))                                    # (the dark it hangs in: read on anything bright)
    for m, col in hung: lay(soft(m, 30) * .75, col)
    for m, col in hung: lay(soft(m, 11) * .95, col)
    for m, col in hung:
        c = np.asarray(col, np.float32); a = np.asarray(m, np.float32) / 255
        lay(soft(m, 3.2) * 1.25, c); lay(a, c * .45 + 255 * .55)
        lay(np.clip(soft(m, 1.5) * 2.6 - 1.45, 0, 1) * a, (255, 253, 255))                     # (white hot down the middle of the glass)
    # made smaller by its light, not by what's under clear dots, and in full numbers (rounded first, the faintest of the glow came out in rings)
    small = lambda a: a.reshape(H // k, k, W // k, k, -1).mean((1, 3))
    al = small(im[..., 3:]); col = small(im[..., :3] * im[..., 3:]) / np.maximum(al, 1e-6)
    al = np.floor(al * 255 + np.random.default_rng(3).uniform(0, 1, al.shape)); al[al < 2] = 0
    return Image.fromarray(np.concatenate([np.clip(col, 0, 255) * (al > 0), al], 2).astype(np.uint8), 'RGBA')


if __name__ == '__main__':
    if len(sys.argv) < 2: sys.exit(__doc__)
    width = int(sys.argv[2]) if len(sys.argv) > 2 else 1024
    sign(width, round(width * 330 / 512)).save(sys.argv[1], optimize=True)
