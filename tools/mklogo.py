#!/usr/bin/env python3
"""Stage Dive's logo and title picture, remade from what a build already has.

  python3 tools/mklogo.py <assets dir> <out dir>

logo.png (512x330): World Tour's Guitar Hero lettering (the top of the carried logo.png, rows 0..271) over
"STAGE DIVE" set in World Tour's own fire face (assets/disc/ui/wt_fire.png + .fnt, VFN1), outlined and shadowed so it
reads on any menu. bg_title.jpg (1024x1024, the picture in its top-left 960x544): the title screen's brick wall,
filling the whole screen (the old one had a black strip down the left, a strip of fire along the bottom and a stray
arrow), lit from behind the logo, the logo on it.
"""
import os
import struct
import sys

from PIL import Image, ImageChops, ImageEnhance, ImageFilter

src, out = sys.argv[1], sys.argv[2]


def font(png, fnt):
    b = open(fnt, 'rb').read()
    assert b[:4] == b'VFN1'
    size, line, ascent, squeeze = struct.unpack_from('<4H', b, 4)
    (count,) = struct.unpack_from('<I', b, 12)
    g = {}
    for i in range(count):
        cp, x, y, w, h, ox, oy, adv4, _ = struct.unpack_from('<I4H2hHH', b, 16 + i * 20)
        g[cp] = (x, y, w, h, ox, oy, adv4 / 4)
    return Image.open(png).convert('RGBA'), g, ascent, (squeeze or 1000) / 1000


def words(text, f, height):
    sheet, g, ascent, squeeze = f
    pen, parts, top, bot = 0.0, [], 1e9, -1e9
    for ch in text:
        if ord(ch) not in g:
            pen += g[ord('E')][6] * 0.6
            continue
        x, y, w, h, ox, oy, adv = g[ord(ch)]
        parts.append((sheet.crop((x, y, x + w, y + h)), pen + ox, oy))
        top, bot = min(top, oy), max(bot, oy + h)
        pen += adv
    im = Image.new('RGBA', (int(pen) + 8, int(bot - top) + 8))
    for p, px, py in parts:
        im.alpha_composite(p, (int(px) + 4, int(py - top) + 4))
    im = im.crop(im.getchannel('A').getbbox())
    k = height / im.height
    return im.resize((max(1, int(im.width * k * squeeze)), height), Image.LANCZOS)


def outlined(im, r, col=(10, 6, 4)):
    a = im.getchannel('A')
    grow = a.filter(ImageFilter.MaxFilter(r * 2 + 1)).filter(ImageFilter.GaussianBlur(0.8))
    o = Image.new('RGBA', (im.width + 2 * r + 8, im.height + 2 * r + 8))
    shadow = Image.new('RGBA', o.size, col + (0,))
    sh = Image.new('L', o.size)
    sh.paste(grow, (r + 4 + 3, r + 4 + 4))
    shadow.putalpha(sh.filter(ImageFilter.GaussianBlur(3)).point(lambda v: v * 0.7))
    o.alpha_composite(shadow)
    edge = Image.new('RGBA', grow.size, col + (255,))
    edge.putalpha(grow)
    o.alpha_composite(edge, (4, 4))
    o.alpha_composite(im, (r + 4, r + 4))
    return o


fire = font(os.path.join(src, 'disc/ui/wt_fire.png'), os.path.join(src, 'disc/ui/wt_fire.fnt'))
old = Image.open(os.path.join(src, 'logo.png')).convert('RGBA')
gh = old.crop((0, 0, 512, 272))
gh = gh.crop(gh.getchannel('A').getbbox())

logo = Image.new('RGBA', (512, 330))
k = min(440 / gh.width, 262 / gh.height)
gh = gh.resize((int(gh.width * k), int(gh.height * k)), Image.LANCZOS)
gh = ImageEnhance.Sharpness(gh).enhance(1.6)
logo.alpha_composite(outlined(gh, 3, (0, 0, 0)), ((512 - gh.width) // 2 - 7, 0))
sd = outlined(words('STAGE DIVE', fire, 58), 4)
if sd.width > 500:
    sd = sd.resize((500, int(sd.height * 500 / sd.width)), Image.LANCZOS)
logo.alpha_composite(sd, ((512 - sd.width) // 2, 330 - sd.height))
logo.save(os.path.join(out, 'logo.png'))

# the title: the old picture's clean wall (right of its black strip, above its fire strip, clear of the arrow), mirrored
# into a seamless strip and stretched over the whole screen, warm light behind the logo, the logo on it
t = Image.open(os.path.join(src, 'bg_title.jpg')).convert('RGB').crop((560, 0, 960, 470))
wall = Image.new('RGB', (800, 470))
wall.paste(t, (0, 0))
wall.paste(t.transpose(Image.FLIP_LEFT_RIGHT), (400, 0))
wall = wall.resize((960, 564), Image.LANCZOS).crop((0, 10, 960, 554))
wall = ImageEnhance.Brightness(wall).enhance(0.8)
glow = Image.new('L', (960, 544))
g2 = Image.new('L', (520, 340), 0)
from PIL import ImageDraw
ImageDraw.Draw(g2).ellipse((0, 0, 519, 339), fill=150)
glow.paste(g2, (40, 40))
glow = glow.filter(ImageFilter.GaussianBlur(70))
warm = Image.new('RGB', (960, 544), (255, 150, 60))
wall = Image.composite(ImageChops.screen(wall, warm), wall, glow)
shade = Image.new('L', (960, 544))
ImageDraw.Draw(shade).rectangle((0, 400, 960, 544), fill=180)
wall = Image.composite(Image.new('RGB', (960, 544)), wall, shade.filter(ImageFilter.GaussianBlur(50)))
pic = wall.convert('RGBA')
big = logo.resize((560, int(330 * 560 / 512)), Image.LANCZOS)
pic.alpha_composite(big, (30, 22))
canvas = Image.new('RGB', (1024, 1024))
canvas.paste(pic.convert('RGB'), (0, 0))
canvas.save(os.path.join(out, 'bg_title.jpg'), quality=92)
print('logo.png and bg_title.jpg written to', out)
