#!/usr/bin/env python3
"""src/disc_shows.inc: what tempo each of World Tour's performances was made to, and where in the beat its player's head is lowest.

A song's guitarist and bassist play one capture of about 55 seconds (disc/band3d/song/songs.txt: "<song> <role> <female> <clip>"). They were made to
a click: the clip's own name says which (Guit_Judita_Bulls_120), and the head's height has its peak at just that rate, in step from end to end. With
the two the game plays them on the song's beat. Numbers only: nothing of the captures goes into the table.

  tools/show_beats.py <disc/band3d/song folder of an import> <dbg.pak, the disc's DATA/COMPRESSED/PAK/dbg.pak.xen unpacked> > src/disc_shows.inc
"""
import math, re, struct, sys, zlib
import numpy as np

D, DBG = sys.argv[1].rstrip('/') + '/', sys.argv[2]


def ske(f):
    d = open(D + f, 'rb').read()
    o = 20 + 512
    par = struct.unpack('<128i', d[o:o + 512])
    t = np.frombuffer(d[o + 512:o + 2048], '<f4').reshape(128, 3)
    q = np.frombuffer(d[o + 2048:o + 4096], '<f4').reshape(128, 4)
    return par, t, q


def clip(k):
    # as disc_band.inc's clip_parse has it
    d = open(D + 'clips/%s.ska' % k, 'rb').read()
    a = 0x20
    flags, dur, nb = struct.unpack('>IfH', d[a + 4:a + 14])
    oq, ot, oqs, ots = struct.unpack('>4I', d[a + 0x58:a + 0x68])
    be16 = lambda p: (d[p] << 8) | d[p + 1]
    s16 = lambda p: struct.unpack('>h', d[p:p + 2])[0]
    R, o = [], oq
    for b in range(nb):
        end, ks, p = o + be16(oqs + 2 * b), [], o
        while p < end:
            st = p
            fr = 0
            if flags & 0x100:
                fr = be16(p)
                p += 2
            w = be16(p)
            p += 2
            if not flags & 0x100:
                fr = w & 0x7ff
            c = [0, 0, 0]
            if not w & 0x4000:
                c = [s16(p), s16(p + 2), s16(p + 4)]
                p += 6
            elif not w & 0x3800:
                p += 1
            else:
                for i, bit in enumerate((0x2000, 0x1000, 0x800)):
                    if w & bit:
                        c[i] = d[p]
                        p += 1
                    else:
                        p += (p - st) & 1
                        c[i] = s16(p)
                        p += 2
            p += (p - st) & 1
            x, y, z = [v / 32768 for v in c]
            ks.append((fr, -x, -y, -z, math.sqrt(max(0, 1 - x * x - y * y - z * z))))
        R.append(np.array(ks))
        o = end
    T, o = [], ot
    for b in range(nb):
        end, ks, p = o + be16(ots + 2 * b), [], o
        while p < end:
            bb = d[p]
            p += 1
            if bb & 0x40:
                fr = bb & 0x3f
            else:
                fr = s16(p)
                p += 2
            if bb & 0x80:
                v = ks[-1][1:] if ks else (0, 0, 0)
                p += p & 1
            else:
                al = (p + 15) & ~15
                if al + 12 > len(d):
                    break
                v = struct.unpack('>3f', d[al:al + 12])
                p = al + 12
            ks.append((fr,) + tuple(v))
        T.append(np.array(ks))
        o = end
    return flags, dur, R, T


def qmul(a, b):
    ax, ay, az, aw = a.T
    bx, by, bz, bw = b.T
    return np.stack([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz], 1)


def qrot(q, v):
    u, s = q[:, :3], q[:, 3:4]
    c = np.cross(u, v)
    return v + 2 * (s * c + np.cross(u, c))


def place(k, rig, bone, hz=30):
    """a bone's place over the clip, x y z"""
    par, bt, bq = rig
    flags, dur, R, T = clip(k)
    F = np.arange(0, dur * 60, 60 / hz)
    chain, b = [], bone
    while b >= 0:
        chain.append(b)
        b = par[b]
    Q = P = None
    for b in reversed(chain):
        if b < len(R) and len(R[b]):
            r = R[b].copy()
            for i in range(1, len(r)):
                if (r[i, 1:] * r[i - 1, 1:]).sum() < 0:
                    r[i, 1:] *= -1
            q = np.stack([np.interp(F, r[:, 0], r[:, 1 + c]) for c in range(4)], 1)
            q /= np.linalg.norm(q, axis=1)[:, None]
        else:
            q = np.repeat(bq[b][None], len(F), 0)
        if b < len(T) and len(T[b]):
            t = np.stack([np.interp(F, T[b][:, 0], T[b][:, 1 + c]) for c in range(3)], 1)
            if not flags & 0x40:
                t = t + bt[b]
        else:
            t = np.repeat(bt[b][None], len(F), 0)
        P, Q = (t, q) if Q is None else (P + qrot(Q, t), qmul(Q, q))
    return F / 60, P


names = {}
for w in re.findall(rb'[A-Za-z0-9_]{4,119}', open(DBG, 'rb').read()):
    names.setdefault((~zlib.crc32(w.lower())) & 0xffffffff, w.decode())
rig = ske('guitarist_axel.rig')
FRONT = -175
used = {}
for line in open(D + 'songs.txt'):
    s, r, g, k = line.split()[:4]
    if r in '123':
        used.setdefault(int(k, 16), set()).add((int(r), int(g)))
# how hard they go: what they were playing to (The Joker; Are You Gonna Go My Way, Dammit, Hot for Teacher; Bulls on Parade, Stillborn)
heat = {'joker': 0, 'areyou': 1, 'damnit': 1, 'dammit': 1, 'hot': 1, 'demolition': 1, 'bulls': 2, 'stillborn': 2}
people = sorted({names[k].lower().split('_')[1] for k in used})
print('// World Tour\'s performances by their clips\' keys: the tempo each was made to, how hard it goes (0 easy, 1 rocking, 2 heavy), whose it is, where in\n'
      '// the beat its player\'s head is lowest, how far it swings with the beat (cm), which way they face, off the front (degrees), and how much of\n'
      '// it with their back to it (percent). Made by tools/show_beats.py: numbers, nothing of the captures')
for k in sorted(used):
    n = names[k]
    bpm = int(re.findall(r'_(\d\d\d?)(?:_|$)', n)[0])
    style = [v for w, v in heat.items() if '_' + w + '_' in n.lower()][0]
    t, y = place('%08x' % k, rig, 6)
    y = y[:, 1]
    if t[-1] < 20:
        continue            # (7 seconds, Guit_JoeS_AreYou_120_01: over in three bars)
    # which way they face, from shoulder to shoulder turned a quarter, off the way they all mostly do (FRONT)
    across = place('%08x' % k, rig, 12, 15)[1] - place('%08x' % k, rig, 8, 15)[1]
    face = (np.degrees(np.arctan2(-across[:, 2], across[:, 0])) - FRONT + 180) % 360 - 180
    turn = np.degrees(np.angle(np.exp(1j * np.radians(face)).mean()))
    away = 100 * (abs(face - turn) > 95).mean()
    y = y - np.convolve(np.pad(y, 60, 'edge'), np.ones(121) / 121, 'valid')
    w = np.hanning(len(y))
    z = (np.exp(-2j * np.pi * bpm / 60 * t) * (y * w)).sum() / w.sum() * 2
    print('{0x%08xu, %d, %d, %d, %.2ff, %.1ff, %.0f, %.0f},   // %s' % (k, bpm, style, people.index(n.lower().split('_')[1]), ((math.pi - np.angle(z)) / (2 * math.pi)) % 1, abs(z) * 100, turn, away, n))
