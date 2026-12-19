#!/usr/bin/env python3
# The Tour's icons (pedals, consumables): bold white line art with a dark outline, Stage Tour's way, drawn at 4x and
# scaled down, packed 8 to the row in 128px cells, written as src/run_icons.h (a PNG in bytes, so every platform's
# build has it without a new asset file). Run: python3 tools/mkicons.py
import io, math, os
from PIL import Image, ImageDraw, ImageFilter

CELL, SS = 128, 4
S = CELL * SS
W = 9 * SS           # the stroke
ORDER = ['overdrive', 'compressor', 'fuzz', 'wah', 'delay', 'chorus', 'tuner', 'noisegate', 'phaser', 'octave', 'reverb',
         'bigmuff', 'talkbox', 'looper', 'metronome', 'sustainer', 'booster', 'feedback',
         'shield', 'reroll', 'hype', 'secondwind']


def P(x, y):
    return (x * S, y * S)


def poly(d, pts, fill=None, width=W):
    pts = [P(*p) for p in pts]
    if fill:
        d.polygon(pts, fill=255)
    else:
        d.line(pts + [pts[0]], fill=255, width=width, joint='curve')


def line(d, pts, width=W):
    d.line([P(*p) for p in pts], fill=255, width=width, joint='curve')
    for p in (pts[0], pts[-1]):
        x, y = P(*p)
        d.ellipse((x - width / 2, y - width / 2, x + width / 2, y + width / 2), fill=255)


def circle(d, cx, cy, r, fill=False, width=W):
    x, y, rr = cx * S, cy * S, r * S
    if fill:
        d.ellipse((x - rr, y - rr, x + rr, y + rr), fill=255)
    else:
        d.ellipse((x - rr, y - rr, x + rr, y + rr), outline=255, width=width)


def arc(d, cx, cy, r, a0, a1, width=W):
    x, y, rr = cx * S, cy * S, r * S
    d.arc((x - rr, y - rr, x + rr, y + rr), a0, a1, fill=255, width=width)
    for a in (a0, a1):
        px, py = x + math.cos(math.radians(a)) * (rr - width / 2), y + math.sin(math.radians(a)) * (rr - width / 2)
        d.ellipse((px - width / 2, py - width / 2, px + width / 2, py + width / 2), fill=255)


def wave(d, x0, x1, cy, amp, cycles, width=W, sharp=False):
    pts = []
    n = 80
    for i in range(n + 1):
        t = i / n
        ph = t * cycles * 2 * math.pi
        v = (2 / math.pi) * math.asin(math.sin(ph)) if sharp else math.sin(ph)
        pts.append((x0 + (x1 - x0) * t, cy - amp * v))
    line(d, pts, width)


def note(d, x, y, s=1.0, flag=True):
    circle(d, x, y, 0.075 * s, fill=True)
    line(d, [(x + 0.06 * s, y - 0.02 * s), (x + 0.06 * s, y - 0.36 * s)], width=int(W * 0.75))
    if flag:
        line(d, [(x + 0.06 * s, y - 0.36 * s), (x + 0.17 * s, y - 0.27 * s), (x + 0.17 * s, y - 0.2 * s)], width=int(W * 0.75))


def arrow(d, x0, y0, x1, y1, head=0.11):
    line(d, [(x0, y0), (x1, y1)])
    a = math.atan2(y1 - y0, x1 - x0)
    for s in (-1, 1):
        line(d, [(x1, y1), (x1 - head * math.cos(a + s * 0.7), y1 - head * math.sin(a + s * 0.7))])


def star(d, cx, cy, r, fill=True):
    pts = []
    for i in range(10):
        rr = r if i % 2 == 0 else r * 0.45
        a = -math.pi / 2 + i * math.pi / 5
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    poly(d, pts, fill=fill)


def draw(name, d):
    if name == 'overdrive':          # a lightning bolt
        poly(d, [(0.56, 0.1), (0.28, 0.55), (0.47, 0.55), (0.38, 0.9), (0.72, 0.42), (0.52, 0.42), (0.62, 0.1)], fill=True)
    elif name == 'compressor':       # two arrows pressing a wave flat
        wave(d, 0.2, 0.8, 0.5, 0.05, 2.5)
        arrow(d, 0.5, 0.1, 0.5, 0.34)
        arrow(d, 0.5, 0.9, 0.5, 0.66)
    elif name == 'fuzz':             # a jagged, clipped wave
        pts = [(0.12, 0.5), (0.22, 0.25), (0.3, 0.25), (0.4, 0.75), (0.5, 0.75), (0.6, 0.25), (0.7, 0.25), (0.8, 0.75), (0.88, 0.5)]
        line(d, pts)
    elif name == 'wah':              # a wah's rocker pedal from the side, a foot's arc over it
        poly(d, [(0.16, 0.74), (0.84, 0.74), (0.84, 0.84), (0.16, 0.84)], fill=True)
        line(d, [(0.2, 0.66), (0.78, 0.44)])
        circle(d, 0.5, 0.62, 0.06, fill=True)
        arc(d, 0.5, 0.48, 0.3, 200, 340)
    elif name == 'delay':            # a note and its two echoes, fading
        note(d, 0.3, 0.68, 1.0)
        for i, x in enumerate((0.55, 0.76)):
            circle(d, x, 0.62 - i * 0.0, 0.07 - i * 0.015, fill=False, width=int(W * 0.6))
    elif name == 'chorus':           # two waves, doubled
        wave(d, 0.14, 0.86, 0.4, 0.1, 1.5)
        wave(d, 0.14, 0.86, 0.62, 0.1, 1.5, width=int(W * 0.7))
    elif name == 'tuner':            # a gauge and its needle
        arc(d, 0.5, 0.66, 0.36, 200, 340)
        for a in (215, 245, 270, 295, 325):
            r0, r1 = 0.25, 0.3
            ra = math.radians(a)
            line(d, [(0.5 + r0 * math.cos(ra), 0.66 + r0 * math.sin(ra)), (0.5 + r1 * math.cos(ra), 0.66 + r1 * math.sin(ra))], width=int(W * 0.55))
        line(d, [(0.5, 0.66), (0.62, 0.38)])
        circle(d, 0.5, 0.66, 0.06, fill=True)
    elif name == 'noisegate':        # a padlock: its shackle, the body outlined, a keyhole
        arc(d, 0.5, 0.42, 0.16, 180, 360)
        line(d, [(0.34, 0.42), (0.34, 0.5)]), line(d, [(0.66, 0.42), (0.66, 0.5)])
        d.rounded_rectangle((0.24 * S, 0.48 * S, 0.76 * S, 0.86 * S), radius=0.06 * S, outline=255, width=W)
        circle(d, 0.5, 0.63, 0.05, fill=True)
        line(d, [(0.5, 0.64), (0.5, 0.75)])
    elif name == 'phaser':           # a swirl
        pts = []
        for i in range(120):
            t = i / 119
            a = t * 4.2 * math.pi
            r = 0.04 + 0.32 * t
            pts.append((0.5 + r * math.cos(a), 0.5 + r * math.sin(a)))
        line(d, pts)
    elif name == 'octave':           # two notes, the second an octave up, an arrow
        note(d, 0.3, 0.78, 0.9, flag=False)
        note(d, 0.6, 0.55, 0.9)
        arrow(d, 0.78, 0.82, 0.78, 0.2, head=0.09)
    elif name == 'reverb':           # a speaker's cone and the room's echoes
        poly(d, [(0.14, 0.4), (0.26, 0.4), (0.42, 0.24), (0.42, 0.76), (0.26, 0.6), (0.14, 0.6)], fill=True)
        for r in (0.14, 0.26, 0.38):
            arc(d, 0.42, 0.5, r, -50, 50, width=int(W * 0.7))
    elif name == 'bigmuff':          # a big fuzzy cloud of sound
        for cx, cy, r in ((0.36, 0.56, 0.17), (0.56, 0.44, 0.2), (0.7, 0.6, 0.14), (0.5, 0.64, 0.16)):
            circle(d, cx, cy, r, fill=True)
    elif name == 'talkbox':          # a speech bubble and a mouth's waves in it
        d.rounded_rectangle((0.14 * S, 0.18 * S, 0.86 * S, 0.66 * S), radius=0.12 * S, outline=255, width=W)
        poly(d, [(0.3, 0.62), (0.44, 0.62), (0.26, 0.84)], fill=True)
        wave(d, 0.28, 0.72, 0.42, 0.08, 2, width=int(W * 0.6))
    elif name == 'looper':           # a loop, nearly round, an arrowhead closing it
        arc(d, 0.5, 0.52, 0.28, -60, 230)
        a = math.radians(-60)
        x, y = 0.5 + 0.28 * math.cos(a), 0.52 + 0.28 * math.sin(a)
        poly(d, [(x + 0.1, y + 0.06), (x - 0.1, y - 0.02), (x + 0.04, y - 0.13)], fill=True)
    elif name == 'metronome':        # a metronome and its swinging arm
        poly(d, [(0.36, 0.14), (0.64, 0.14), (0.8, 0.86), (0.2, 0.86)])
        line(d, [(0.5, 0.74), (0.68, 0.26)])
        circle(d, 0.62, 0.42, 0.05, fill=True)
    elif name == 'sustainer':        # a note held: a gem and its long tail
        circle(d, 0.22, 0.6, 0.12, fill=True)
        line(d, [(0.3, 0.6), (0.86, 0.6)], width=int(W * 1.4))
        wave(d, 0.34, 0.86, 0.36, 0.04, 3, width=int(W * 0.55))
    elif name == 'booster':          # chevrons up
        for y in (0.3, 0.52, 0.74):
            line(d, [(0.24, y + 0.12), (0.5, y - 0.1), (0.76, y + 0.12)])
    elif name == 'feedback':         # an amp and a squeal off it
        d.rounded_rectangle((0.14 * S, 0.3 * S, 0.56 * S, 0.86 * S), radius=0.05 * S, outline=255, width=W)
        circle(d, 0.35, 0.6, 0.11)
        for i, r in enumerate((0.14, 0.26)):
            arc(d, 0.58, 0.36, r, -80, 10, width=int(W * 0.7))
        poly(d, [(0.82, 0.12), (0.74, 0.3), (0.84, 0.28), (0.76, 0.46), (0.92, 0.24), (0.82, 0.26), (0.88, 0.12)], fill=True)
    elif name == 'shield':           # a shield and a star in it
        pts = [(0.5, 0.12), (0.82, 0.22), (0.78, 0.56), (0.5, 0.88), (0.22, 0.56), (0.18, 0.22)]
        poly(d, pts)
        star(d, 0.5, 0.48, 0.17)
    elif name == 'reroll':           # a die
        d.rounded_rectangle((0.2 * S, 0.2 * S, 0.8 * S, 0.8 * S), radius=0.1 * S, outline=255, width=W)
        for cx, cy in ((0.36, 0.36), (0.64, 0.36), (0.5, 0.5), (0.36, 0.64), (0.64, 0.64)):
            circle(d, cx, cy, 0.055, fill=True)
    elif name == 'hype':             # a full battery and its bolt
        d.rounded_rectangle((0.3 * S, 0.2 * S, 0.7 * S, 0.88 * S), radius=0.06 * S, outline=255, width=W)
        poly(d, [(0.42, 0.12), (0.58, 0.12), (0.58, 0.2), (0.42, 0.2)], fill=True)
        poly(d, [(0.54, 0.3), (0.4, 0.56), (0.5, 0.56), (0.45, 0.78), (0.6, 0.5), (0.5, 0.5), (0.56, 0.3)], fill=True)
    elif name == 'secondwind':       # a heart and a plus
        h = Image.new('L', (S, S))
        hd = ImageDraw.Draw(h)
        circle(hd, 0.36, 0.38, 0.17, fill=True)
        circle(hd, 0.64, 0.38, 0.17, fill=True)
        poly(hd, [(0.2, 0.45), (0.8, 0.45), (0.5, 0.86)], fill=True)
        d.bitmap((0, 0), h, fill=255)
        line(d, [(0.5, 0.36), (0.5, 0.6)], width=int(W * 0.8))
        line(d, [(0.38, 0.48), (0.62, 0.48)], width=int(W * 0.8))
    else:
        raise SystemExit('no icon ' + name)


def icon(name):
    m = Image.new('L', (S, S))
    draw(name, ImageDraw.Draw(m))
    if name == 'secondwind':
        # (the plus cut out of the heart: drawn white on white, so punch it)
        cut = Image.new('L', (S, S))
        cd = ImageDraw.Draw(cut)
        line(cd, [(0.5, 0.36), (0.5, 0.6)], width=int(W * 0.8))
        line(cd, [(0.38, 0.48), (0.62, 0.48)], width=int(W * 0.8))
        m = Image.composite(Image.new('L', (S, S)), m, cut)
    # a dark outline round the white, as Stage Tour's icons have
    edge = m.filter(ImageFilter.MaxFilter(2 * (3 * SS) + 1))
    out = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    out.paste((14, 16, 22, 255), (0, 0), edge)
    out.paste((255, 255, 255, 255), (0, 0), m)
    return out.resize((CELL, CELL), Image.LANCZOS)


def main():
    cols = 8
    rows = (len(ORDER) + cols - 1) // cols
    sheet = Image.new('RGBA', (cols * CELL, rows * CELL), (0, 0, 0, 0))
    for i, n in enumerate(ORDER):
        sheet.paste(icon(n), ((i % cols) * CELL, (i // cols) * CELL))
    buf = io.BytesIO()
    sheet.save(buf, 'PNG', optimize=True)
    data = buf.getvalue()
    here = os.path.dirname(os.path.abspath(__file__))
    if os.environ.get('ICON_PREVIEW'):
        sheet.save(os.environ['ICON_PREVIEW'])
    with open(os.path.join(here, '..', 'src', 'run_icons.h'), 'w') as f:
        f.write('// the Tour\'s icons: tools/mkicons.py writes this (a PNG, 8 icons of 128px to the row); order:\n// ')
        f.write(' '.join(ORDER) + '\n')
        f.write('#define RUN_ICON_CELL %d\n#define RUN_ICON_COLS %d\n#define RUN_ICON_COUNT %d\n' % (CELL, cols, len(ORDER)))
        f.write('static const unsigned char run_icons_png[%d] = {\n' % len(data))
        for i in range(0, len(data), 24):
            f.write('    ' + ', '.join('%d' % b for b in data[i:i + 24]) + ',\n')
        f.write('};\n')
    print('run_icons.h: %d icons, %d bytes' % (len(ORDER), len(data)))


main()
