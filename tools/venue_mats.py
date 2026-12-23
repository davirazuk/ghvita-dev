#!/usr/bin/env python3
"""World Tour's own materials for its venues, as numbers: src/venue_mats.inc.

The importer (src/disc.c) keeps a surface's picture and a byte of its material that isn't what it was taken for (0x78 is how
many constants its vertex program has, not how it's blended). So every surface was solid, cut at the same alpha, in the
picture's bare colours: the studio's control-room window a grey wall in front of the band, posters and grime with hard
edges, castle's banners and the hotel's waterfall glowing sheets that stood still.

What the disc's materials say, a line a material:
  0x70 the shader, 0x80/0x84 its pixel constants (how many, where), 0x78/0x7C its vertex constants,
  0x9C flags (0x40 one-sided: the importer has it), 0xA4 the drawing order, 0xA8 how it's put on the picture (0 solid, 1 its
  light added, 3 blended by its alpha), 0xB8's top byte the alpha it's cut at (0: not cut at all).
The colour a picture is multiplied by is m_psPass0MaterialColor, its place among the constants the shader's own (names in the
disc's DATA/FXFILES/MaterialLibrary.bin). The moving ones' vertex constants, by their names there:
  Wibble, Wibble_Simple, Wibble_Rot   velocity, amplitude, frequency, phase for u, then v; drot; centre u, v
  Wibble_Pos_*                        x and z frequency, amplitude, the heights it starts and ends at, x and z bias
  Wibble_Pos_Advanced_*               two waves (direction, phase direction, frequency, amplitude, bias) and a cutoff

    GHV_MATDUMP=1 GHV_DISC_ZONES=castle GHV_DISC_NOBAND=1 ./ghvdisc DATA IMAGE.iso > dir/castle.log 2>&1    (each venue)
    GHV_MATDUMP=1 ./ghvdisc DATA IMAGE.iso ui > dir/soundcheck.log 2>&1
    python3 tools/venue_mats.py dir assets/disc/venue3d > src/venue_mats.inc

World Tour's surfaces are lit by a light map, the material's last picture. It isn't read or kept: how light a surface is all
together, the mean over it, is one number a colour (the "partlm" lines, from a copy of the importer that samples it). Its
shared white and grey ones (d729d3b1, e7a5c290; fd99221e) are 1 and a half.

A venue's parts come in the order the importer makes them, so what a device made from its own disc gets the same. Only numbers:
no picture, no geometry (CLAUDE.md rule 4).
"""
import glob
import io
import math
import os
import re
import struct
import sys

# shader: (its colour's place among the pixel constants or None, how it moves)
SH = {
    'e0ab9772': (0, None), '295d9c09': (0, None), '84903f93': (0, None), '92af2fe3': (0, None), '253cd303': (0, None),
    '97aca7e4': (0, None), '7dec6ce6': (0, None), '93991fce': (0, None), '2fbf581b': (0, None), 'add175ed': (0, None),
    '199fdee5': (0, None), '0ba67e59': (0, None), 'f9d98b10': (0, None), '0993cc09': (0, None), 'a17d40ed': (0, None),
    '9893d156': (0, None), 'f76185ad': (0, None), '9224d2a1': (0, None), '12453f7e': (0, None),
    '1f7a935a': (1, None), '67aa2ae2': (1, None), 'f4e6db51': (1, None), 'fcc5667f': (1, None), '078b2497': (1, None),
    '16d7efb7': (1, None), '7244e5bb': (1, None), '300a6423': (1, None), 'aca0e469': (1, None), '4d7335f8': (2, None),
    '64f42bb4': (None, None),
    'd825b71c': (0, 'uv'), 'e2d4e7a3': (None, 'uv'), '29359206': (None, 'uv'), 'f5c05494': (1, 'uv'), '64774237': (1, 'uv'),
    '72edf169': (1, 'uv'),
    '2c9189eb': (0, 'sway'), 'd2c507f5': (0, 'sway'), '954bf282': (1, 'sway'), 'e742c741': (0, 'banner'),
}


# the shaders without a light map: the picture, the colour and the vertices' own light, whatever the room's is
UNLIT = {'295d9c09', '2fbf581b', '93991fce', 'a17d40ed', '0993cc09', '9893d156', 'f76185ad', '9224d2a1', 'f9d98b10', '12453f7e',
         'd825b71c', '2c9189eb', 'd2c507f5', '72edf169', '64f42bb4'}


def dump(path):
    mats, parts = {}, []
    for line in open(path, errors='replace'):
        m = re.match(r'mat (\w+) sh (\w+): (.*?) \| tex(.*?) \|(.*)', line)
        if m:
            mats[m[1]] = (m[2], [int(x, 16) for x in m[3].split()], [float(x) for x in m[5].split()])
            continue
        m = re.match(r'part tex (\w+) mat (\w+) flags (\w+)', line)
        if m:
            parts.append([m[1], m[2], None])
            continue
        m = re.match(r'partlm (?:none|([\d.]+) ([\d.]+) ([\d.]+)) last (\w+)', line)
        if m:
            parts[-1][2] = [float(x) / 255 for x in m.groups()[:3]] if m[1] else [0.5] * 3 if m[4] == 'fd99221e' else [1] * 3
    return mats, parts


def shipped(path):
    d = open(path, 'rb').read()
    n, at, out = struct.unpack('<i', d[4:8])[0], 56, []
    for _ in range(n):
        vc, tc, _w = struct.unpack('<3i', d[at + 32:at + 44])
        out.append(d[at:at + 8].decode('latin1'))
        at += 44 + vc * 24 + tc * 6
    return out


def pictures(path):
    """How light each picture of the venue is, all together (what shows of it), 0 to 1."""
    from PIL import Image, ImageStat
    d = open(path, 'rb').read()
    n, out = struct.unpack('<i', d[4:8])[0], {}
    at = 8 + n * 36
    for k in range(n):
        name, size = d[8 + k * 36:8 + k * 36 + 8].decode('latin1'), struct.unpack_from('<I', d, 8 + k * 36 + 32)[0]
        im = Image.open(io.BytesIO(d[at:at + size])).convert('RGBA')
        a = im.getchannel('A').point(lambda x: 255 if x > 40 else 0)
        st = ImageStat.Stat(im.convert('RGB'), a if a.getbbox() else None)
        out[name] = sum(st.mean) / 3 / 255
        at += size
    return out


def areas(path):
    """Each part's area within 25 m of the stage."""
    d = open(path, 'rb').read()
    n, at, out = struct.unpack('<i', d[4:8])[0], 56, []
    for _ in range(n):
        vc, tc, _w = struct.unpack('<3i', d[at + 32:at + 44])
        at += 44
        xs = [struct.unpack_from('<3f', d, at + k * 24) for k in range(vc)]
        ix = struct.unpack_from('<%dH' % (tc * 3), d, at + vc * 24)
        a = 0.0
        for j in range(0, len(ix), 3):
            p, q, r = xs[ix[j]], xs[ix[j + 1]], xs[ix[j + 2]]
            if abs(p[0]) > 25 or abs(p[2]) > 25:
                continue
            u, w = [q[c] - p[c] for c in range(3)], [r[c] - p[c] for c in range(3)]
            x = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
            a += 0.5 * (x[0] * x[0] + x[1] * x[1] + x[2] * x[2]) ** 0.5
        out.append(a)
        at += vc * 24 + tc * 6
    return out


def main():
    logs, venues = sys.argv[1], sys.argv[2]
    zones, moves, unknown = [], [], set()
    for v3d in sorted(glob.glob(os.path.join(venues, '*.v3d'))):
        zone = os.path.basename(v3d)[:-4]
        mats, parts = dump(os.path.join(logs, zone + '.log'))
        have = shipped(v3d)
        parts = parts[-len(have):]          # ("studio2" makes studio's too, first)
        if [p[0] for p in parts] != have:
            sys.exit('%s: the dump is not this venue' % zone)
        of, area, size, lum, light = [], areas(v3d), 0.0, 0.0, pictures(v3d[:-1] + 't')
        for i, (tex, key, lm) in enumerate(parts):
            sh, h, c = mats[key]
            g = lambda off: h[(off - 0x40) // 4]
            if sh not in SH:
                unknown.add(sh)
            row, moving = SH.get(sh, (None, None))
            vs = [c[(g(0x7C) - 0xD0) // 4 + 4 * k:][:3] for k in range(g(0x78))]
            col = [1, 1, 1, 1]
            if row is not None and g(0x80) > row:
                b = (g(0x84) - 0xD0) // 4 + 4 * row
                col = c[b:b + 4]
            mode = {0: 0, 1: 1, 3: 2, 5: 2}[g(0xA8)]        # (5: one flipbook of the menu's stage)
            lit = sh not in UNLIT
            if lit:
                lm = lm or [1] * 3
                # (half as coloured as it is: its colour is balanced by World Tour's sky and lamps, which these numbers don't have)
                lm = [(x + sum(lm) / 3) / 2 for x in lm]
                col = [max(0, x) * y for x, y in zip(col[:3], lm)] + [col[3]]
                if mode == 0 and max(col[:3]) > 0:
                    size += area[i]
                    lum += area[i] * math.log(max(0.02, sum(col[:3]) / 3))
            of.append(tuple(min(255, int(max(0, x) ** 0.5 * 128 + 0.5)) for x in col[:3]) +
                      (min(255, max(0, int(col[3] * 255 + 0.5))), g(0xB8) >> 24, mode | (4 if lit else 0), min(255, g(0xA4)), int(light[tex] * 255 + 0.5)))
            k = None
            if sh in ('a17d40ed', '0993cc09', '9224d2a1'):
                k, kind = [0], 4            # (a card that always faces the lens)
            elif moving == 'uv' and any(v[0] for v in vs[:9]):
                x = [v[0] for v in vs] + [0] * 11
                k = [x[j] for j in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)]
                kind = 1
            elif moving == 'sway':
                x = [v[0] for v in vs]
                k, kind = [x[0], x[1], x[2], x[3], x[4], x[5], x[6]], 2
            elif moving == 'banner':
                k = (vs[0] + vs[1] + [vs[2][0], vs[3][0], vs[4][0]] + vs[5] + vs[6] + [vs[7][0], vs[8][0], vs[9][0]] + vs[10] +
                     [vs[11][0], vs[12][0]])
                kind = 3
            if k:
                moves.append((len(zones), i, kind, k))
        zones.append((zone, of, math.exp(lum / size) if size else 1))
    if unknown:
        sys.exit('shaders not known: %s' % sorted(unknown))
    o = sys.stdout.write
    o('// Generated by tools/venue_mats.py from the disc\'s own materials: numbers only. Do not edit.\n')
    o('// r, g, b: the square root of the colour, 128 is 1; a: 255 is 1; ref: the alpha it\'s cut at (0 not cut); mode: 0 solid, 1 added,\n')
    o('// 2 blended, + 4 lit by the room (its light map\'s mean is in the colour); order; how light the picture is\n')
    for zone, of, _mean in zones:
        o('static const VMat vmat_%s[%d] = {\n' % (zone, len(of)))
        for i in range(0, len(of), 5):
            o('    ' + ' '.join('{%d, %d, %d, %d, %d, %d, %d, %d},' % e for e in of[i:i + 5]) + '\n')
        o('};\n')
    o('static const VMZone vmat_zones[%d] = {\n' % len(zones))
    for zone, of, mean in zones:
        o('    {"%s", %d, %.3ff, vmat_%s},\n' % (zone, len(of), mean, zone))
    o('};\n')
    o('static const VMove vmat_moves[%d] = {\n' % len(moves))
    for z, i, kind, k in moves:
        o('    {%d, %d, %d, {%s}},\n' % (z, i, kind, ', '.join(('%.4g' % x) + ('f' if '.' in '%.4g' % x or 'e' in '%.4g' % x else '') for x in k)))
    o('};\n')
    sys.stderr.write('%d venues, %d parts, %d of them moving\n' % (len(zones), sum(len(z[1]) for z in zones), len(moves)))


main()
