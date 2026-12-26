#!/usr/bin/env python3
"""The game's icon, and the pictures round it: a guitarist in the middle of a stage dive over a crowd with its hands up, the stage's lights behind them. All of it is drawn here, from capsules and light;
the one thing taken from anywhere is the game's own lettering (assets/logo.png).

  mkart.py icons LOGO.png            every icon: vita/icons/ (icon_512.png, icon0.png, ghvita.ico, livearea/bg.png and startup.png) and the phone's (android/app/src/main/res)
  mkart.py picture LOGO.png W H OUT.png [nologo]     the scene at any size (a PS5's as it starts: 3840 2160)
  mkart.py home W H OUT.png          the same behind a title on a PS5's home screen
"""
import math, os, random, sys
import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


# ---------------------------------------------------------------------------------------------- shapes
# A figure is a field of distances: tapered capsules melted into each other, as limbs do. Its own units, y up, turned into pixels by the place it's put

class Shape:
    def __init__(self, w, h, at, scale, turn=0.0, flip=False):
        self.w, self.h, self.at, self.s = w, h, at, scale
        self.c, self.sn, self.f = math.cos(turn), math.sin(turn), -1 if flip else 1
        self.d = np.full((h, w), 1e6, np.float32)

    def px(self, p):
        x, y = p[0] * self.f, p[1]
        x, y = x * self.c - y * self.sn, x * self.sn + y * self.c
        return self.at[0] + x * self.s, self.at[1] - y * self.s

    def _box(self, pts, r):
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        x0, x1 = max(0, int(min(xs) - r)), min(self.w, int(max(xs) + r) + 1)
        y0, y1 = max(0, int(min(ys) - r)), min(self.h, int(max(ys) + r) + 1)
        return (x0, y0, x1, y1) if x1 > x0 and y1 > y0 else None

    def _melt(self, box, d, k):
        x0, y0, x1, y1 = box
        old = self.d[y0:y1, x0:x1]
        if k > 0:
            h = np.maximum(k - np.abs(old - d), 0) / k
            new = np.minimum(old, d) - h * h * k / 4
        else:
            new = np.minimum(old, d)
        self.d[y0:y1, x0:x1] = new

    def limb(self, a, ra, b, rb, k=0.0):
        a, b, ra, rb, k = self.px(a), self.px(b), ra * self.s, rb * self.s, k * self.s
        box = self._box((a, b), max(ra, rb) + k + 3)
        if not box:
            return
        x0, y0, x1, y1 = box
        yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        dx, dy = b[0] - a[0], b[1] - a[1]
        t = np.clip(((xx - a[0]) * dx + (yy - a[1]) * dy) / max(dx * dx + dy * dy, 1e-6), 0, 1)
        self._melt(box, np.hypot(xx - a[0] - t * dx, yy - a[1] - t * dy) - (ra + (rb - ra) * t), k)

    def path(self, pts, k=0.0):                 # (x, y, r) one after another
        for a, b in zip(pts, pts[1:]):
            self.limb(a[:2], a[2], b[:2], b[2], k)

    def poly(self, pts, r=0.0, k=0.0):          # filled, its corners rounded by r
        P = [self.px(p) for p in pts]
        r, k = r * self.s, k * self.s
        box = self._box(P, r + k + 3)
        if not box:
            return
        x0, y0, x1, y1 = box
        yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        d = np.full(xx.shape, 1e12, np.float32)
        inside = np.zeros(xx.shape, bool)
        for (ax, ay), (bx, by) in zip(P, P[1:] + P[:1]):
            ex, ey, wx, wy = bx - ax, by - ay, xx - ax, yy - ay
            t = np.clip((wx * ex + wy * ey) / max(ex * ex + ey * ey, 1e-6), 0, 1)
            d = np.minimum(d, (wx - ex * t) ** 2 + (wy - ey * t) ** 2)
            c = (ay > yy) != (by > yy)
            if abs(by - ay) > 1e-6:
                inside ^= c & (xx < (bx - ax) * (yy - ay) / (by - ay) + ax)
        d = np.sqrt(d)
        self._melt(box, np.where(inside, -d, d) - r, k)

    def mask(self, soft=1.0):
        return np.clip(0.5 - self.d / soft, 0, 1)


def curve(p0, p1, p2, p3, n, r0, r1):
    out = []
    for i in range(n + 1):
        t = i / n
        a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3
        out.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1], r0 + (r1 - r0) * t ** 1.4))
    return out


def smooth(pts, n=10):
    """a closed line through the points, rounded (Catmull-Rom)"""
    out, m = [], len(pts)
    for i in range(m):
        a, b, c, d = pts[i - 1], pts[i], pts[(i + 1) % m], pts[(i + 2) % m]
        for j in range(n):
            t = j / n
            out.append(tuple(0.5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t * t + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t ** 3) for k in (0, 1)))
    return out


def hand(s, wrist, way, size, kind, side=1, k=0.012):
    """a hand from its wrist, pointing that way (radians, up is pi/2): 'open', 'fist', 'horns', 'point'"""
    c, sn = math.cos(way), math.sin(way)
    at = lambda u, v: (wrist[0] + (u * c - v * side * sn) * size, wrist[1] + (u * sn + v * side * c) * size)
    s.limb(at(0, 0), 0.20 * size, at(0.38, 0.0), 0.27 * size, k)                    # the palm
    s.limb(at(0.42, -0.14), 0.17 * size, at(0.42, 0.14), 0.17 * size, k)
    up = {'open': (1, 1, 1, 1), 'fist': (0, 0, 0, 0), 'horns': (1, 0, 0, 1), 'point': (1, 0, 0, 0)}[kind]
    for i in range(4):
        v = 0.235 - 0.157 * i
        fan = (0.30 - 0.20 * i) * (1.0 if kind == 'open' else 0.45)
        ln = (0.44, 0.50, 0.47, 0.36)[i]
        a = at(0.52, v)
        if up[i]:
            m = at(0.52 + ln * 0.55 * math.cos(fan), v + ln * 0.55 * math.sin(fan))
            e = at(0.52 + ln * 1.12 * math.cos(fan * 1.15), v + ln * 1.12 * math.sin(fan * 1.15))
            s.limb(a, 0.080 * size, m, 0.074 * size, k * 0.4)
            s.limb(m, 0.074 * size, e, 0.058 * size, k * 0.4)
        else:
            s.limb(a, 0.085 * size, at(0.66, v * 0.92), 0.088 * size, k * 0.4)
    if kind == 'open' or kind == 'point' and side:
        s.limb(at(0.12, 0.20), 0.10 * size, at(0.34, 0.46), 0.080 * size, k)
        s.limb(at(0.34, 0.46), 0.080 * size, at(0.56, 0.58), 0.060 * size, k * 0.5)
    else:
        s.limb(at(0.14, 0.18), 0.10 * size, at(0.46, 0.26), 0.085 * size, k)
        s.limb(at(0.46, 0.26), 0.085 * size, at(0.60, 0.04), 0.075 * size, k * 0.5)


def diver(w, h, at, scale, turn=0.0):
    """the guitarist: a leap, one knee up, the other leg kicked back, one arm thrown up. Layers, back to front, so that the guitar stands off the body: (body, guitar, what's on the guitar, the hand on its neck)"""
    b, g, f = (Shape(w, h, at, scale, turn) for _ in range(3))
    k = 0.045
    # the jacket, open and caught by the air behind them
    b.poly(smooth([(-0.10, 1.34), (-0.20, 1.20), (-0.36, 1.10), (-0.56, 1.12), (-0.47, 1.03), (-0.60, 0.98), (-0.42, 0.92), (-0.46, 0.84), (-0.22, 0.86), (-0.04, 0.98)], 6), 0.004)
    # legs: thigh, calf, boot
    b.path([(0.06, 0.80, 0.112), (0.26, 0.845, 0.100), (0.455, 0.865, 0.074)], k)
    b.path([(0.46, 0.86, 0.072), (0.435, 0.66, 0.066), (0.385, 0.44, 0.044)], 0.03)
    b.poly([(0.325, 0.50), (0.445, 0.48), (0.435, 0.375), (0.56, 0.315), (0.595, 0.275), (0.585, 0.255), (0.405, 0.265), (0.395, 0.285), (0.345, 0.262), (0.318, 0.275)], 0.008, 0.01)
    b.path([(-0.09, 0.80, 0.112), (-0.27, 0.675, 0.096), (-0.43, 0.565, 0.072)], k)
    b.path([(-0.43, 0.565, 0.070), (-0.61, 0.635, 0.066), (-0.80, 0.675, 0.044)], 0.03)
    b.poly([(-0.745, 0.735), (-0.765, 0.612), (-0.862, 0.632), (-0.905, 0.602), (-0.93, 0.616), (-0.915, 0.665), (-0.935, 0.68), (-1.005, 0.84), (-0.995, 0.862), (-0.955, 0.858), (-0.865, 0.735)], 0.008, 0.01)
    # body, neck, head: the face to the right, its chin up
    b.path([(-0.015, 0.83, 0.128), (-0.01, 0.99, 0.108), (0.0, 1.21, 0.140)], k)
    b.limb((-0.165, 1.305), 0.078, (0.165, 1.295), 0.078, k)
    b.limb((0.0, 1.33), 0.070, (0.03, 1.42), 0.060, 0.05)
    b.limb((0.035, 1.490), 0.088, (0.055, 1.535), 0.092, 0.02)
    b.limb((0.065, 1.455), 0.056, (0.115, 1.425), 0.030, 0.02)
    b.limb((0.125, 1.500), 0.022, (0.156, 1.494), 0.012, 0.015)
    # hair, thrown back and up by the jump
    rnd = random.Random(11)
    for i in range(17):
        u = i / 16
        a0 = 3.35 - 2.35 * u
        x0, y0 = 0.045 + 0.078 * math.cos(a0), 1.525 + 0.084 * math.sin(a0)
        ln, to = (0.37 - 0.17 * u) * rnd.uniform(0.80, 1.18), 2.95 - 0.95 * u + rnd.uniform(-0.10, 0.10)
        ex, ey = x0 + ln * math.cos(to), y0 + ln * math.sin(to) * 0.9
        b.path(curve((x0, y0), (x0 + ln * 0.35 * math.cos(a0 * 0.55 + 1.3), y0 + ln * 0.45 * math.sin(a0 * 0.55 + 0.6)), (ex + 0.10 * ln, ey + 0.16 * ln), (ex, ey), 9, 0.034, 0.003), 0.006)
    # the arm thrown up and out
    b.path([(-0.17, 1.32, 0.070), (-0.31, 1.42, 0.060), (-0.46, 1.50, 0.050)], k)
    b.path([(-0.46, 1.50, 0.050), (-0.535, 1.64, 0.047), (-0.60, 1.80, 0.033)], 0.02)
    b.limb((-0.578, 1.745), 0.046, (-0.590, 1.775), 0.046, 0.004)                  # (a wristband)
    hand(b, (-0.605, 1.815), 1.86, 0.165, 'horns', 1)
    # the arm at the neck
    b.path([(0.17, 1.30, 0.068), (0.30, 1.19, 0.058), (0.43, 1.10, 0.050)], k)
    b.path([(0.43, 1.10, 0.050), (0.52, 1.17, 0.046), (0.60, 1.26, 0.034)], 0.02)
    # the guitar, low on the hip, its neck up to the right
    a = 0.52
    ca, sa = math.cos(a), math.sin(a)
    G = lambda u, v: (-0.10 + u * ca - v * sa, 0.93 + u * sa + v * ca)
    body = [(-0.33, 0.00), (-0.31, 0.14), (-0.20, 0.20), (-0.06, 0.150), (0.05, 0.160), (0.20, 0.235), (0.215, 0.18), (0.13, 0.080), (0.13, -0.055), (0.20, -0.145), (0.175, -0.195), (0.05, -0.150),
            (-0.06, -0.140), (-0.20, -0.205), (-0.31, -0.145)]
    g.poly([G(*p) for p in smooth(body, 8)], 0.004)
    g.poly([G(0.10, 0.032), G(0.80, 0.024), G(0.80, -0.024), G(0.10, -0.032)], 0.002)
    g.poly([G(*p) for p in ((0.79, 0.030), (0.86, 0.058), (0.985, 0.050), (1.01, 0.010), (0.93, -0.012), (0.79, -0.028))], 0.008)
    for i in range(6):
        g.limb(G(0.855 + 0.024 * i, 0.055), 0.006, G(0.858 + 0.024 * i, 0.088), 0.010)
    t = Shape(w, h, at, scale, turn)
    for u in (0.045, -0.045, -0.135):                       # pickups, the bridge, the knobs, the strings
        t.poly([G(u, -0.040), G(u + 0.030, -0.040), G(u + 0.030, 0.040), G(u, 0.040)], 0.006)
    t.poly([G(-0.225, -0.036), G(-0.205, -0.036), G(-0.205, 0.036), G(-0.225, 0.036)], 0.006)
    for u, v in ((-0.12, -0.105), (-0.185, -0.125), (-0.245, -0.120)):
        t.limb(G(u, v), 0.0135, G(u, v), 0.0135)
    for v in (-0.0175, -0.0105, -0.0035, 0.0035, 0.0105, 0.0175):
        t.limb(G(-0.215, v * 1.5), 0.0014, G(0.82, v), 0.0014)
    f.path([(0.585, 1.245, 0.036), (0.625, 1.295, 0.044)], 0.02)
    for i in range(4):
        f.limb(G(0.655 + 0.036 * i, -0.045), 0.017, G(0.660 + 0.036 * i, 0.030), 0.014, 0.006)
    return b, g, t, f


# ---------------------------------------------------------------------------------------------- the crowd

def reveller(s, x, y, size, rnd, arms=None):
    """somebody seen from behind, from the shoulders up, in s's own pixels (y up from its foot): their arms where the music has them"""
    lean = rnd.uniform(-0.10, 0.10)
    P = lambda u, v: (x + (u + v * lean) * size, y + v * size)
    k = 0.05 * size
    s.path([(*P(0, -0.9), 0.36 * size), (*P(0, 0.0), 0.30 * size)], k)
    s.limb(P(-0.24, 0.06), 0.13 * size, P(0.24, 0.06), 0.13 * size, k)
    s.limb(P(0, 0.1), 0.09 * size, P(0.01, 0.30), 0.085 * size, 0.04 * size)
    s.limb(P(0.0, 0.40), 0.145 * size, P(0.01, 0.47), 0.150 * size, 0.03 * size)
    look = rnd.choice(('short', 'long', 'long', 'spikes', 'mohawk', 'bun', 'cap', 'short', 'curls'))
    if look == 'long':
        for i in range(7):
            u = -0.15 + 0.05 * i
            s.path(curve(P(u * 0.9, 0.50), P(u * 1.5, 0.35), P(u * 1.7, 0.15), P(u * 1.9 + rnd.uniform(-.04, .04), rnd.uniform(-0.10, 0.02)), 6, 0.055 * size, 0.012 * size), 0.02 * size)
    elif look == 'spikes':
        for i in range(9):
            a = 0.35 + 2.45 * i / 8
            s.limb(P(0.11 * math.cos(a), 0.46 + 0.11 * math.sin(a)), 0.045 * size, P(0.24 * math.cos(a), 0.46 + rnd.uniform(0.21, 0.27) * math.sin(a)), 0.006 * size)
    elif look == 'mohawk':
        for i in range(6):
            a = 0.9 + 1.35 * i / 5
            s.limb(P(0.10 * math.cos(a), 0.47 + 0.10 * math.sin(a)), 0.035 * size, P(0.20 * math.cos(a), 0.50 + 0.27 * math.sin(a)), 0.012 * size)
    elif look == 'bun':
        s.limb(P(0.0, 0.64), 0.075 * size, P(0.01, 0.67), 0.070 * size, 0.01 * size)
    elif look == 'cap':
        s.limb(P(-0.13, 0.50), 0.055 * size, P(0.13, 0.50), 0.055 * size, 0.02 * size)
        s.limb(P(0.12, 0.47), 0.026 * size, P(0.27, 0.45), 0.020 * size, 0.01 * size)
    elif look == 'curls':
        for i in range(12):
            a = -0.5 + 4.1 * i / 11
            s.limb(P(0.15 * math.cos(a), 0.46 + 0.15 * math.sin(a)), 0.060 * size, P(0.17 * math.cos(a), 0.46 + 0.17 * math.sin(a)), 0.050 * size, 0.01 * size)
    for side in arms if arms is not None else rnd.choice(((-1, 1), (-1, 1), (-1,), (1,))):
        raise_arm(s, P(0.28 * side, 0.06), size, side, rnd)


def raise_arm(s, sh, size, side, rnd, kind=None):
    up = rnd.uniform(0.78, 1.12)
    a1 = math.pi / 2 - side * rnd.uniform(0.10, 0.62)
    a2 = math.pi / 2 - side * rnd.uniform(-0.32, 0.20)
    el = (sh[0] + 0.46 * size * up * math.cos(a1), sh[1] + 0.46 * size * up * math.sin(a1))
    wr = (el[0] + 0.44 * size * up * math.cos(a2), el[1] + 0.44 * size * up * math.sin(a2))
    s.path([(*sh, 0.105 * size), (*el, 0.074 * size)], 0.05 * size)
    s.path([(*el, 0.074 * size), ((el[0] * 2 + wr[0]) / 3, (el[1] * 2 + wr[1]) / 3, 0.072 * size), (*wr, 0.045 * size)], 0.03 * size)
    if rnd.random() < 0.3:
        q = (el[0] * 0.25 + wr[0] * 0.75, el[1] * 0.25 + wr[1] * 0.75)
        s.limb(q, 0.064 * size, (q[0] * 0.8 + wr[0] * 0.2, q[1] * 0.8 + wr[1] * 0.2), 0.064 * size, 0.005 * size)
    hand(s, wr, a2 + rnd.uniform(-0.12, 0.12), 0.26 * size, kind or rnd.choice(('open', 'open', 'fist', 'horns', 'horns', 'point')), side, 0.012 * size)


# ---------------------------------------------------------------------------------------------- light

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


def cloud(w, h, rng, cells, octaves=4):
    out, amp, tot = np.zeros((h, w), np.float32), 1.0, 0
    for o in range(octaves):
        n = cells * 2 ** o
        g = rng.random((max(2, n * h // max(w, h) + 2), max(2, n * w // max(w, h) + 2))).astype(np.float32)
        out += amp * np.asarray(Image.fromarray(g).resize((w, h), Image.BICUBIC))
        tot += amp
        amp *= 0.5
    return out / tot


def ramp(t, stops):
    t = np.clip(t, 0, 1)
    xs = [s[0] for s in stops]
    return np.stack([np.interp(t, xs, [s[1][c] for s in stops]) for c in range(3)], axis=2).astype(np.float32)


HOT = [(0.0, (0.016, 0.008, 0.052)), (0.20, (0.070, 0.016, 0.150)), (0.40, (0.290, 0.026, 0.190)), (0.58, (0.820, 0.110, 0.055)), (0.75, (1.45, 0.420, 0.055)), (0.90, (2.20, 1.15, 0.32)), (1.0, (2.80, 2.20, 1.25))]


def scene(w, h, sun, unit, man=None, crowd=None, seed=3, beams=None, dim=1.0):
    """the stage at w x h: the light behind it all at `sun` (pixels), `unit` how big things are (the leap's own height over 1.75), the guitarist at `man` (x, y, scale, turn), the crowd's
    rows (y of their shoulders, size, how dark, how many). Linear light, to be shown by finish()"""
    rng, rnd = np.random.default_rng(seed), random.Random(seed)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    dx, dy = (xx - sun[0]) / unit, (yy - sun[1]) / unit
    r, th = np.hypot(dx, dy), np.arctan2(dy, dx)
    smoke = cloud(w, h, rng, 5, 5)
    # the light itself, with rays
    n = 720
    ray = rng.random(n).astype(np.float32)
    f = np.fft.rfft(ray - ray.mean())
    q = np.arange(len(f))
    turns = np.append(np.arange(n), n)
    def fan(fine):                      # (light and dark round the light, so fine: 0..1)
        v = np.fft.irfft(f * np.exp(-((q - fine) / (fine * 0.55)) ** 2), n)
        v = 0.5 + 0.5 * v / (np.abs(v).max() + 1e-6)
        return np.interp((th + np.pi) / (2 * np.pi) * n, turns, np.append(v, v[0])).astype(np.float32)
    rays = 0.62 * fan(15) + 0.38 * fan(44)
    far = np.clip((r - 0.10) / 0.55, 0, 1)
    glow = 0.90 * np.exp(-(r / 0.56) ** 1.35) + 0.36 * np.exp(-(r / 1.55) ** 1.7)
    # (its colours in rings, the rays only lighter and darker: let into the colours they came out as a flower)
    img = ramp(glow * (0.94 + 0.12 * smoke), HOT) * (1 + far * np.clip(1.35 - r * 0.35, 0, 1) * (1.10 * rays - 0.52))[..., None]
    # spots from the truss over the picture's top
    for (bx, ang, wide, col, power) in beams or ():
        ox, oy = bx * w, -0.05 * h
        vx, vy = math.sin(ang), math.cos(ang)
        along = ((xx - ox) * vx + (yy - oy) * vy) / unit
        off = np.abs((xx - ox) * vy - (yy - oy) * vx) / unit
        half = 0.02 + np.clip(along, 0, None) * math.tan(wide)
        core = np.exp(-(off / half) ** 2 * 1.6) * (along > 0) / (0.35 + np.clip(along, 0, None) * 0.9)
        img += (core * power * (0.45 + 1.1 * smoke))[..., None] * np.array(col, np.float32)
        img += np.exp(-(np.hypot(xx - ox, yy - oy) / unit / 0.10) ** 1.1)[..., None] * np.array(col, np.float32) * 2.2 * power
    img *= dim
    # (what's bright blooms before anybody stands in front of it: over them it took the dark out of the figures)
    hot = np.clip(img - 0.80, 0, 4)
    img += blur(hot, unit * 0.022) * 0.30 + blur(hot, unit * 0.10) * 0.34
    lit = blur(img, unit * 0.05)

    def sparks(many, big, seed_):
        nonlocal img
        rs, spark = random.Random(seed_), np.zeros((h, w), np.float32)
        for _ in range(int(many * w * h / (unit * unit) / 6)):
            a, d = rs.uniform(0, 2 * math.pi), abs(rs.gauss(0, 0.75)) + 0.12
            x, y = sun[0] + math.cos(a) * d * unit * 1.25, sun[1] + math.sin(a) * d * unit * 0.95 - 0.1 * unit
            q = rs.uniform(0.0020, 0.0065) * unit * rs.choice((1, 1, 1, 1.8)) * big
            x0, x1, y0, y1 = int(x - 4 * q - 2), int(x + 4 * q + 3), int(y - 4 * q - 2), int(y + 4 * q + 3)
            if x0 < 0 or y0 < 0 or x1 >= w or y1 >= h:
                continue
            spark[y0:y1, x0:x1] += np.exp(-(np.hypot(xx[y0:y1, x0:x1] - x, yy[y0:y1, x0:x1] - y) / q) ** 2) * rs.uniform(0.3, 1.0)
        img += spark[..., None] * np.array((2.2, 1.05, 0.30), np.float32)

    sparks(90, 0.62, seed)

    def lay(m, dark, edge, wrap):
        """a layer of figures: dark, with the light behind them coming round their edges"""
        nonlocal img
        def over(k):                    # (how open the sky is a little above each point of it)
            d = max(1, int(round(k)))
            up = np.ones_like(m)
            up[d:] = 1 - m[:-d]
            return blur(up, k * 0.8)
        e = np.clip(m * over(unit * 0.0050) * 1.15, 0, 1) ** 1.8 * edge + np.clip(m * over(unit * 0.020) * 1.05, 0, 1) ** 2.4 * wrap
        body = np.array(dark, np.float32) + lit * e[..., None]
        img = img * (1 - m[..., None]) + body * m[..., None]

    rows = crowd or ()
    for i, (y, size, dark, count, gap) in enumerate(rows):
        if man is not None and i == len(rows) - 1:
            for s_, d_, e_, w_ in zip(diver(w, h, man[:2], man[2], man[3]), ((0.006, 0.003, 0.016), (0.034, 0.005, 0.012), (0.150, 0.040, 0.030), (0.012, 0.004, 0.020)), (0.62, 1.10, 0.25, 0.80), (0.10, 0.16, 0.0, 0.10)):
                lay(s_.mask(1.4), d_, e_, w_)
        # (each a figure of their own, not melted into the next: two halves of the row, the second over the first)
        order = list(range(count))
        m = np.zeros((h, w), np.float32)
        for half in (0, 1):
            s = Shape(w, h, (0, h), 1.0)
            for j in order[half::2]:
                x = w * (j + 0.5 + rnd.uniform(-0.22, 0.22)) / count
                near = abs(x / w - 0.5) * 2
                reveller(s, x, h - y + size * (rnd.uniform(-0.12, 0.10) + gap * near ** 1.6), size * rnd.uniform(0.93, 1.07), rnd)
            half_m = s.mask(1.4)
            lay(half_m, dark, 0.75 if half else 0.5, 0.16)
        # (down among them it's dark: no floor to be seen, and no hard edge where it ends)
        deep = np.clip((yy - (y + size * 0.02)) / (size * 0.85), 0, 1)
        deep = deep * deep * (3 - 2 * deep)
        img = img * (1 - deep[..., None]) + np.array(dark, np.float32) * 0.55 * deep[..., None]
        img += lit * (0.055 * (len(rows) - 1 - i) * np.clip((yy - y + size * 1.6) / (size * 2.5), 0, 1) * (0.5 + smoke))[..., None]     # (haze between one row and the next)
    return img


def finish(img, unit, edge=0.55, gain=1.0):
    """light to a picture: what's bright blooms, the corners fall off, a film's shoulder, sRGB"""
    h, w = img.shape[:2]
    hot = np.clip(img - 0.85, 0, 4)
    img = img + blur(hot, unit * 0.030) * 0.10
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    v = np.hypot((xx / w - 0.5) * 1.05, (yy / h - 0.5) * 1.05) * 2
    img = img * (1 - edge * np.clip((v - 0.45) / 1.0, 0, 1) ** 1.6)[..., None] * gain
    img = np.clip((img * (2.51 * img + 0.03)) / (img * (2.43 * img + 0.59) + 0.14), 0, 1)
    img = np.where(img <= 0.0031308, img * 12.92, 1.055 * np.power(np.clip(img, 1e-6, 1), 1 / 2.4) - 0.055)
    return img


def dither(img, seed=1):
    n = np.random.default_rng(seed).random(img.shape[:2] + (1,)).astype(np.float32)
    return Image.fromarray(np.clip(img * 255 + n, 0, 255).astype(np.uint8))


def lettering(im, logo, cx, cy, width, shade=0.75):
    """the game's name laid on, a soft dark round it so that it reads on anything"""
    k = width / logo.width
    lg = logo.resize((int(width), int(logo.height * k)), Image.LANCZOS)
    a = Image.new('L', im.size, 0)
    a.paste(lg.getchannel('A'), (int(cx - lg.width / 2), int(cy - lg.height / 2)))
    halo = np.clip(blur(np.asarray(a, np.float32) / 255, width * 0.045) * 1.7, 0, 1) * shade
    base = np.asarray(im, np.float32) * (1 - halo[..., None])
    im = Image.fromarray(base.astype(np.uint8))
    im.paste(lg, (int(cx - lg.width / 2), int(cy - lg.height / 2)), lg)
    return im


# ---------------------------------------------------------------------------------------------- the pictures

VIOLET, ROSE = (0.30, 0.22, 1.7), (1.7, 0.30, 0.75)
SPOTS = [(0.05, 0.50, 0.075, VIOLET, 0.55), (0.27, 0.20, 0.055, ROSE, 0.36), (0.73, -0.20, 0.055, ROSE, 0.36), (0.95, -0.50, 0.075, VIOLET, 0.55)]
ROWS = ((0.074, (0.075, 0.014, 0.085), 1.0), (0.110, (0.032, 0.007, 0.045), 0.66), (0.175, (0.006, 0.002, 0.013), 0.40))    # each row of the crowd: how big, how dark, how many


def rows(w, h, size, ys, many=15, gap=(0.2, 0.4, 0.7)):
    return [(h * y, size * k, dark, max(4, int(many * n * w / size * 0.98)), g) for (k, dark, n), y, g in zip(ROWS, ys, gap)]


def square(s, logo):
    """for corners that stay on: a PS5's, a PC's"""
    u = s * 0.40
    im = scene(s, s, (s * 0.50, s * 0.27), u, man=(s * 0.49, s * 0.622, s * 0.303, 0.08), crowd=rows(s, s, s, (0.74, 0.83, 0.955)), beams=SPOTS, seed=4)
    return lettering(dither(finish(im, u)), logo, s * 0.5, s * 0.692, s * 0.80)


def rounded(s, logo=None, out=0.0):
    """for a round cut (the Vita's bubble, a phone's icon): the same, drawn in from the corners. out: how much more of it there is round the part that shows, a share of that"""
    S = int(round(s * (1 + 2 * out)))
    o = (S - s) / 2
    u = s * 0.36
    ys = [(o + s * y) / S for y in (0.715, 0.80, 0.915)]
    im = scene(S, S, (S * 0.50, o + s * 0.275), u, man=(o + s * 0.49, o + s * 0.585, s * 0.262, 0.08), crowd=rows(S, S, s, ys), beams=SPOTS, seed=4)
    im = dither(finish(im, u, edge=0.55 if not out else 0.35))
    return lettering(im, logo, S * 0.5, o + s * 0.625, s * 0.655) if logo else im


def wide(w, h, logo=None):
    """a screen of it, lying or standing: the leap over the middle, the name under it"""
    u = min(h * 0.40, w * 0.40)
    tall = h > w
    top = h * (0.30 if tall else 0.285)
    ks = u / 0.40
    ys = (0.80, 0.865, 0.955) if not tall else (0.80, 0.85, 0.915)
    im = scene(w, h, (w * 0.5, top), u, man=(w * 0.5 - 0.02 * u, top + 0.86 * u, u * 0.76, 0.08), crowd=rows(w, h, ks * 0.92, ys), beams=SPOTS, seed=4)
    im = dither(finish(im, u))
    return lettering(im, logo, w * 0.5, top + 1.09 * u, u * 1.62) if logo else im


def home(w, h):
    """behind a title on a PS5's home screen, which writes on the left and along the bottom: the leap on the right, no name"""
    u = h * 0.50
    im = scene(w, h, (w * 0.685, h * 0.40), u, man=(w * 0.675, h * 0.845, h * 0.385, 0.08), crowd=rows(w, h, h * 1.10, (0.835, 0.90, 0.985)),
               beams=[(0.10, 0.50, 0.075, VIOLET, 0.42), (0.42, 0.24, 0.055, ROSE, 0.34), (0.56, 0.12, 0.050, VIOLET, 0.36), (0.80, -0.16, 0.050, ROSE, 0.36), (0.97, -0.44, 0.075, VIOLET, 0.50)], seed=4)
    return dither(finish(im, u, edge=0.45))


def livearea(logo, k=3):
    """the Vita's screen behind the start card (840 x 500; the card on the right, style psmobile: nothing of note from 505 to 815, 155 to 345), and the card (280 x 158, its button over its foot)"""
    w, h = 840 * k, 500 * k
    u = h * 0.40
    im = scene(w, h, (w * 0.30, h * 0.275), u, man=(w * 0.292, h * 0.615, h * 0.300, 0.08), crowd=rows(w, h, h * 0.95, (0.80, 0.87, 0.965)),
               beams=[(0.02, 0.45, 0.075, VIOLET, 0.55), (0.17, 0.20, 0.055, ROSE, 0.36), (0.46, -0.22, 0.055, ROSE, 0.36), (0.64, -0.50, 0.070, VIOLET, 0.50), (0.93, -0.42, 0.080, ROSE, 0.40)], seed=4)
    bg = lettering(dither(finish(im, u, edge=0.45)), logo, w * 0.30, h * 0.700, h * 0.82).resize((840, 500), Image.LANCZOS)
    w, h = 280 * 4, 158 * 4
    u = h * 0.62
    im = scene(w, h, (w * 0.50, h * 0.36), u, man=None, crowd=[(h * 0.80, h * 0.24, ROWS[0][1], 13, 0.2), (h * 1.02, h * 0.42, ROWS[2][1], 6, 0.3)], beams=SPOTS, seed=9)
    card = dither(finish(im, u, edge=0.5)).resize((280, 158), Image.LANCZOS).convert('RGBA')
    m = Image.new('L', (280 * 4, 158 * 4), 0)
    from PIL import ImageDraw
    ImageDraw.Draw(m).rounded_rectangle((2, 2, 280 * 4 - 3, 158 * 4 - 3), 40, fill=255)
    rim = Image.new('L', m.size, 0)
    ImageDraw.Draw(rim).rounded_rectangle((3, 3, 280 * 4 - 4, 158 * 4 - 4), 38, outline=150, width=7)
    card.paste((255, 214, 170), (0, 0), rim.resize((280, 158), Image.LANCZOS))
    card.putalpha(m.resize((280, 158), Image.LANCZOS))
    return bg, card


def themed(s):
    """a phone's icon in one colour (Android 13's themed icons): the leap, cut out"""
    k = 4
    b, g, _, f = diver(s * k, s * k, (s * k * 0.535, s * k * 0.855), s * k * 0.345, 0.08)
    body, axe, fing = b.mask(k), g.mask(k), f.mask(k)
    line = np.clip(blur(axe, s * k * 0.006) * 4, 0, 1)
    m = np.clip(body * (1 - line) + axe * (1 - np.clip(blur(fing, s * k * 0.003) * 4, 0, 1)) + fing, 0, 1)
    im = Image.new('RGBA', (s, s), (255, 255, 255, 0))
    im.putalpha(Image.fromarray((m * 255).astype(np.uint8)).resize((s, s), Image.LANCZOS))
    return im


def vita_png(im, path, w, h, logo=None):
    """as a Vita takes them: 8 bits, a palette of 256, dithered (its light is all slow ramps: undithered it was a map of contour lines). Some of the palette is the name's own"""
    im = im.resize((w, h), Image.LANCZOS) if im.size != (w, h) else im
    alpha = im.getchannel('A') if im.mode == 'RGBA' else None
    rgb = im.convert('RGB')
    learn = Image.new('RGB', (w, h + (h // 3 if logo else 0)))
    learn.paste(rgb, (0, 0))
    if logo:
        flames = logo.crop((0, int(logo.height * 0.80), logo.width, logo.height)).convert('RGBA')
        flames = Image.alpha_composite(Image.new('RGBA', flames.size, (0, 0, 0, 255)), flames).convert('RGB').resize((w, h // 3), Image.LANCZOS)
        learn.paste(flames, (0, h))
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


def icons(logo):
    from concurrent.futures import ProcessPoolExecutor
    V, A = os.path.join(ROOT, 'vita/icons'), os.path.join(ROOT, 'android/app/src/main/res')
    os.makedirs(os.path.join(V, 'livearea'), exist_ok=True)
    with ProcessPoolExecutor(min(6, os.cpu_count() or 1)) as pool:        # (each is a picture of its own)
        big, bubble, area, boot = pool.submit(square, 1024, logo), pool.submit(rounded, 1024, logo), pool.submit(livearea, logo), pool.submit(wide, 1920, 1088, logo)
        back, one = pool.submit(rounded, 688, None, 0.25), pool.submit(themed, 688)
        land, port = pool.submit(wide, 1600, 740, logo), pool.submit(wide, 740, 1600, logo)
    big, back, mono = big.result(), back.result(), one.result()
    big.resize((512, 512), Image.LANCZOS).save(os.path.join(V, 'icon_512.png'), optimize=True)
    big.save(os.path.join(V, 'ghvita.ico'), sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
    vita_png(bubble.result(), os.path.join(V, 'icon0.png'), 128, 128, logo)
    bg, card = area.result()
    vita_png(bg, os.path.join(V, 'livearea/bg.png'), 840, 500, logo)
    vita_png(card, os.path.join(V, 'livearea/startup.png'), 280, 158)
    vita_png(boot.result(), os.path.join(V, 'pic0.png'), 960, 544, logo)
    # the phone's: two layers of 108, the middle 72 of them seen, the name inside the middle 66
    front, lw = Image.new('RGBA', (1032, 1032), (0, 0, 0, 0)), int(688 * 0.655)
    lg = logo.resize((lw, logo.height * lw // logo.width), Image.LANCZOS)
    at = (516 - lg.width // 2, int(172 + 688 * 0.625) - lg.height // 2)
    soft = Image.new('L', front.size, 0)
    soft.paste(lg.getchannel('A'), at)
    halo = np.clip(blur(np.asarray(soft, np.float32) / 255, lw * 0.045) * 1.7, 0, 1) * 0.75
    front.putalpha(Image.fromarray((halo * 255).astype(np.uint8)))
    front.alpha_composite(lg, at)
    one = Image.new('RGBA', (1032, 1032), (255, 255, 255, 0))
    one.paste(mono, (172, 172))
    for d, n in (('mdpi', 108), ('hdpi', 162), ('xhdpi', 216), ('xxhdpi', 324), ('xxxhdpi', 432)):
        to = os.path.join(A, 'mipmap-' + d)
        os.makedirs(to, exist_ok=True)
        back.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_back.webp'), quality=92, method=6)
        front.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_front.webp'), quality=92, method=6)
        one.resize((n, n), Image.LANCZOS).save(os.path.join(to, 'icon_one.webp'), lossless=True)
    # (the one lying down is everybody's, the other a phone's held upright: with both only for their own way, Android's check of the package stopped it. 1289 and 1291 reached no phone)
    for way, im in (('nodpi', land.result()), ('port-nodpi', port.result())):
        to = os.path.join(A, 'drawable-' + way)
        os.makedirs(to, exist_ok=True)
        im.save(os.path.join(to, 'start.webp'), quality=88, method=6)


def main():
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == 'icons':
        icons(Image.open(a[1]).convert('RGBA'))
    elif len(a) == 4 and a[0] == 'home':
        home(int(a[1]), int(a[2])).save(a[3])
    elif len(a) >= 5 and a[0] == 'picture':
        wide(int(a[2]), int(a[3]), None if 'nologo' in a[5:] else Image.open(a[1]).convert('RGBA')).save(a[4])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
