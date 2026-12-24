#!/usr/bin/env python3
"""World Tour's own paint for the rockers, as numbers: src/band_mats.inc.

On the disc a shirt, a head or a mane is a plain picture and a material that says how it's painted: a colour the
picture is multiplied by (Midori's purple blouse is a white picture times 0.44, 0.14, 0.55), the colours its light side
falls to (the transition and the dark side: skin goes warm in the shade, not grey), and the colour its edges take on.
The importer (src/disc_band.inc) wrote the pictures alone, so half the clothes came out white, the hair orange and the
skin pale. The numbers are put on when the band is lit (src/band3d.c, wt_mat): nothing is imported again, no picture
changes, and what a device made from its own disc gets them too.

The dump comes from the importer's own reading of the disc, on the machine of whoever has it:

    gcc ... -o ghvdisc test/tools/disc_main.c ...                    (tools/disc/README.md)
    GHV_MATDUMP=1 GHV_DISC_ZONES=none ./ghvdisc DATA IMAGE.iso 2>&1 | tee dump.log
    python3 tools/wt_mats.py dump.log assets/disc/band3d > src/band_mats.inc

The shaders' constants, row by row (their names are in the disc's MaterialLibrary.bin): SkinShader and its kin 0 the
material's colour, 1 transition, 2 dark, 3 the transition's width, 4 its place, 6 specular power, 7 specular colour,
8 edge colour, 9 edge power, 10 edge amount (with an environment map the edge's three are 11 to 13, 8 the map's
strength); HairShader 1 the colour, 2 the shine's colour, 8 edge colour, 9 how much of it.
"""
import glob
import os
import re
import struct
import sys

SKIN = {'852105c8', 'acd09a98', '4ec03414', '185e808f', 'a0ce5538'}
SKIN_ENV = {'96a8d9b5', '9c2d3c81', '3b485ccb'}
HAIR = {'6f3f03f3'}
# an instrument's, a stand's: where the material's colour is, and the shine's
HARD = {'078b2497': (1, 4), 'f4e6db51': (1, 3), '67aa2ae2': (1, 3), '4d7335f8': (2, 3), 'e0ab9772': (0, None), '1f7a935a': (1, 3)}
# what takes the rocker's skin tone (CAS_Body's "skin" materials, both bodies)
TONED = {'2eec1055', 'd4e32d36', '5700c7bc', 'b2089802', '41ad2b08', 'bba2166b', '42b5abce', 'dd49a35f'}
ROLE = {'g': 'guitarist', 'b': 'bassist', 'v': 'vocalist', 'd': 'drummer'}


def qb(s):
    import zlib
    return '%08x' % (zlib.crc32(s.lower().encode()) ^ 0xffffffff)


TONED |= {qb(n) for n in ('CAR_Male_Head', 'CAR_Female_Head', 'CAR_Male_Body', 'CAR_Female_Body')}


def rgb(s):
    return [int(x) / 255 for x in s.split(',')]


def read_dump(path):
    out, skin = {}, {}
    for line in open(path, errors='replace'):
        m = re.search(r'matskin (\S+) (.*)', line)
        if m:
            skin[m[1]] = {k: rgb(v) for k, v in re.findall(r'(diffuse|transition|dark|edge) (\d+,\d+,\d+)', m[2])}
            continue
        m = re.search(r'matdump (\S+) (\d+) (\S+) (\d+) (\d+) (\S+) (\S+) tint (\d) (\S+) (\S+) (\S+) flat (\d)(.*?) mean (\S+) c(.*)', line)
        if not m:
            continue
        rows = [[float(x) for x in r.split(',')] for r in m[15].split()]
        out.setdefault(m[1], []).append(dict(
            mesh=m[3], vc=int(m[4]), tc=int(m[5]), key=m[6], shader=m[7], tinted=m[8] == '1', tint=[float(m[k]) for k in (9, 10, 11)],
            flat=m[12] == '1', extra=m[13], chosen={k: rgb(v) for k, v in re.findall(r'(diffuse|transition|dark|edge) (\d+,\d+,\d+)', m[13])},
            mean=[float(x) for x in m[14].split(',')], rows=rows))
    return out, skin


def fixes(p):
    """the shine's picture that stands where the colour's should (the importer took the wrong one for an instrument's, a
    stand's, the kit's: colour_first in src/disc_band.inc): each region's colour against what's there, and its contrast"""
    m = re.search(r' fix (\d+)((?: \S+){1,12}?)(?= |$)', p['extra'] + ' ')
    if not m:
        return None
    n = int(m[1])
    regs = p['extra'].split(' fix %d ' % n)[1].split()[:n]
    baked = p['tint'] if p['tinted'] else [1, 1, 1]
    kit = n == 8
    out = []
    for i, r in enumerate(regs):
        rect, was, own = [[float(x) for x in q.split(',')] for q in r.split(':')]
        ws, os_ = lum(was) or 1.0, lum(own)
        con = own[3] * ws / max(1e-3, was[3] * os_)
        # (a cymbal's shine is a bright cross with a dark one between: half of it is a cymbal under the lamps; a stand's
        # is a camouflage no pole has)
        con = min(con, 0.5 if kit and i in (0, 1, 2) else 0.3 if n == 6 else 1)
        b = lambda x, s: max(0, min(255, int(round(x * s))))
        row = [b(x, 255) for x in rect] + [b(o * t, 255) for o, t in zip(own[:3], baked)] + [b(max(con, 0.2), 100)]
        if kit and i == 1:              # (the big cymbal's top: the rest of the region before it, src/gfx.c's gfx_mend)
            row[4:] = list(out[0][4:7]) + [0]
        out.append(tuple(row))
    # what the wrong one averages, as it was written: how it's told from the right one
    return tuple(max(0, min(255, int(round(m2 * t * 255)))) for m2, t in zip(p['mean'], baked)), tuple(out)


def category(mesh):
    """what of a rocker the piece is, by World Tour's own name for it: band3d.h's ROCK_ kinds from 1 (0: a body, the talent's
    whole selves - by its bones, as before)"""
    n = mesh.lower()
    if re.match(r'(guitar_|gtr|cab_|mic_|singlebasskit|quadbasskit|cad_|drumsticks)', n):
        return 7
    for word, kind in (('_fhair_', 1), ('_glasses_', 1), ('_hair_', 2), ('_torso_', 3), ('_acc_', 4), ('_legs_', 5), ('_shoe', 6)):
        if word in n:
            return kind
    return 0


def lum(c):
    return c[0] * 0.3 + c[1] * 0.59 + c[2] * 0.11


def material(p, skin):
    """what's left to do to this part's picture: (kind, 20 bytes)"""
    r, sh = p['rows'], p['shader']
    baked = p['tint'] if p['tinted'] else [1, 1, 1]
    ch = dict(p['chosen'])
    if p['key'] in TONED and skin:
        ch = dict(skin)
    one = [1, 1, 1]
    if sh in SKIN or sh in SKIN_ENV:
        env = sh in SKIN_ENV
        col, tr, dk = ch.get('diffuse', r[0]), ch.get('transition', r[1]), ch.get('dark', r[2])
        width, pos, sp, spw = r[3][0], r[4][0], r[7], r[6][0]
        e = 11 if env else 8
        ec, ep, ea = ch.get('edge', r[e]) if len(r) > e else one, r[e + 1][0] if len(r) > e + 1 else 1, r[e + 2][0] if len(r) > e + 2 else 0
        kind = 2 if p['key'] in TONED else 1
        if env:
            # the map's light, spread over what faces away (no map here): as its strength against the picture's own
            k = 1 + 0.35 * r[8][0] / max(0.2, lum(p['mean']))
            col = [c * k for c in col]
    elif sh in HAIR:
        col, tr, dk = ch.get('diffuse', r[1]), one, [0.62, 0.6, 0.6]
        width, pos, sp, spw = 0.9, 0.1, r[2], r[3][0]
        ec, ep, ea = r[8], 1, min(1, r[9][0])
        kind = 3
    elif sh in HARD:
        a, b = HARD[sh]
        col = ch.get('diffuse', r[a])
        tr, dk, width, pos, ec, ep, ea = one, one, 1, 0, one, 1, 0
        sp, spw = (r[b] if b is not None else [0, 0, 0]), r[0][0] if a else 0
        kind = 4
    else:
        return None
    f = [c / max(b, 1e-3) for c, b in zip(col, baked)]
    if kind == 3:
        # hair is lit twice over in World Tour (two shines along the strands, in the shine's own colour, that a vertex's
        # light can't draw): the colour lifted by about what they add, as the disc's own photographs of them show it
        f = [x * 1.55 for x in f]
        if col[0] >= col[1] > col[2] * 1.12 and col[1] > col[0] * 0.55:
            # a blond's shade is gold and its light warm: a yellow under a grey picture alone is olive
            f = [f[0] * 1.08, f[1] * 0.9, f[2] * 0.8]
            tr, dk = [1, 0.93, 0.8], [0.72, 0.56, 0.4]
    # the edge: what the picture has to be multiplied by there to come out as World Tour's
    eg = []
    for k in range(3):
        m = max(p['mean'][k] * baked[k], 0.12)
        eg.append(f[k] * (1 - min(ea, 1)) + min(ea, 1) * ec[k] / m)
    b = lambda x, s: max(0, min(255, int(round(x * s))))
    rec = [b(x, 127.5) for x in f] + [b(x, 255) for x in tr] + [b(x, 255) for x in dk] + [b(x, 127.5) for x in eg]
    rec += [b(pos, 100), b(max(width, 0.05), 100), b(ep, 50), b(lum(sp), 200), b(spw, 1), kind]
    return tuple(rec)


def shipped(path):
    d = open(path, 'rb').read()
    n, o, r = struct.unpack_from('<i', d, 4)[0], 32, []
    for _ in range(n):
        vc, tc, _w = struct.unpack_from('<3i', d, o + 32)
        r.append((vc, tc))
        o += 44 + vc * 40 + tc * 6
    return r


def main():
    dump, skins = read_dump(sys.argv[1])
    models, recs, at = [], [], {}
    pics, pat = [], {}
    for path in sorted(glob.glob(sys.argv[2] + '/*.b3d')):
        name = os.path.basename(path)[:-4]
        role, who = name.split('_', 1)
        parts = dump.get('wt_%s%s' % (role[0], who))
        have = shipped(path)
        if not parts or [(p['vc'], p['tc']) for p in parts] != have:
            sys.exit('%s: the dump is not this model (%d parts, %d here)' % (name, len(parts or []), len(have)))
        ids, fx = [], []
        for p in parts:
            f = fixes(p)
            if f and f not in pat:
                pat[f] = len(pics) + 1
                pics.append(f)
            fx.append(pat[f] if f else 0)
            m = material(p, skins.get('wt_%s%s' % (role[0], who)))
            if m is None:
                ids.append(0)
                continue
            if m not in at:
                at[m] = len(recs) + 1
                recs.append(m)
            ids.append(at[m])
        fx = [f | category(p['mesh']) << 8 for f, p in zip(fx, parts)]
        models.append((name, ids, [p['vc'] for p in parts], fx))
    w = sys.stdout.write
    w('// Made by tools/wt_mats.py from World Tour\'s own materials: numbers only. Do not edit.\n')
    w('// a record: the picture times (3, over 127.5), its transition (3) and dark side (3), its edge (3, over 127.5), where\n'
      '// the light turns and how softly (over 100), the edge\'s power (over 50), the shine (over 200) and its power, the kind\n'
      '// (1 cloth, 2 skin, 3 hair, 4 an instrument, a stand)\n')
    w('static const uint8_t wt_mat_rec[%d][18] = {\n' % len(recs))
    for r in recs:
        w('    {%s},\n' % ', '.join(map(str, r)))
    w('};\n// a picture that is the shine\'s, not the colour\'s (tools/wt_mats.py, fixes): what it averages, its regions in the next\n'
      '// table; a region: its place (over 255), what it should average (3), its contrast (over 100)\n')
    w('static const struct { uint8_t mean[3], n; uint16_t first; } wt_pic[%d] = {\n' % len(pics))
    at_r = 0
    for mean, regs in pics:
        w('    {{%d, %d, %d}, %d, %d},\n' % (mean + (len(regs), at_r)))
        at_r += len(regs)
    w('};\nstatic const uint8_t wt_pic_region[%d][8] = {\n' % at_r)
    for _, regs in pics:
        for r in regs:
            w('    {%s},\n' % ', '.join(map(str, r)))
    w('};\n// each part\'s record (from 1, 0 none), how many corners it has (a model that differs is left as it is), and its\n'
      '// picture\'s (wt_pic, from 1) with what of a rocker it is above (band3d.h\'s ROCK_ kinds from 1; 0 by its bones)\n')
    w('static const uint16_t wt_mat_part[][3] = {\n')
    first = []
    n = 0
    for name, ids, vcs, fx in models:
        first.append(n)
        w('    ' + ' '.join('{%d,%d,%d},' % (i, v, f) for i, v, f in zip(ids, vcs, fx)) + '\n')
        n += len(ids)
    w('};\nstatic const struct { char name[20]; uint16_t first, n; } wt_mat_model[%d] = {\n' % len(models))
    for (name, ids, _, _x), f in zip(models, first):
        w('    {"%s", %d, %d},\n' % (name, f, len(ids)))
    w('};\n')
    sys.stderr.write('%d models, %d parts, %d records, %d pictures to mend\n' % (len(models), n, len(recs), len(pics)))


main()
