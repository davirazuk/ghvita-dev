#!/usr/bin/env python3
"""Bake a real GHWT X360 scene OBJ into the game's V3D1/V3T1 venue format.

Usage:
  python3 bake_x360_venue.py <obj> <texmap.json> <pngdir> <old.v3d> <out.v3d>

The old V3D supplies the band marks and the stage transform fit: the X360 OBJ is in
native GHWT coordinates, while the baked venue is in stage coordinates.  A yaw +
uniform scale + translation is fitted between the two vertex clouds; band marks,
camera shots and the highway are untouched.
"""
import json, math, os, struct, sys
import numpy as np
from PIL import Image
from scipy.spatial import cKDTree

ROLES = ['drummer', 'vocalist', 'guitarist', 'bassist']
BEHIND = 11.0
ATLAS = 1024
TILE = 128
NTILES = (ATLAS // TILE) ** 2
MAX_TRIS = 12000


def read_obj(path):
    verts, uv, faces = [], [], []
    cur = None
    groups = {}
    for line in open(path, 'r', errors='ignore'):
        if line.startswith('v '):
            verts.append([float(x) for x in line.split()[1:4]])
        elif line.startswith('vt '):
            uv.append([float(x) for x in line.split()[1:3]])
        elif line.startswith('usemtl '):
            cur = line.split(None, 1)[1].strip()
        elif line.startswith('f '):
            f = []
            for tok in line.split()[1:]:
                a = tok.split('/')
                f.append((int(a[0]) - 1, int(a[1]) - 1 if len(a) > 1 and a[1] else 0))
            if len(f) >= 3:
                groups.setdefault(cur, []).append(f)
    return np.asarray(verts, np.float32), np.asarray(uv, np.float32), groups


def read_v3d(path):
    d = open(path, 'rb').read()
    n = struct.unpack_from('<i', d, 4)[0]
    marks = [struct.unpack_from('<3f', d, 8 + 12 * i) for i in range(4)]
    pts, at = [], 56
    for _ in range(n):
        vc, tc, _w = struct.unpack_from('<3i', d, at + 32)
        at += 44
        pts.append(np.frombuffer(d, '<f4', vc * 6, at).reshape(-1, 6)[:, :3].copy())
        at += vc * 24 + tc * 6
    return np.array(marks, np.float32), np.concatenate(pts)


def fit(old, new, seed=0):
    rng = np.random.default_rng(seed)
    o = old[rng.choice(len(old), min(3000, len(old)), replace=False)]
    n = new[rng.choice(len(new), min(3000, len(new)), replace=False)]
    oc, nc = o.mean(0), n.mean(0)
    o, n = o - oc, n - nc
    scale = math.sqrt((n * n).sum() / max((o * o).sum(), 1e-9))
    best, err = 0.0, 1e30
    for deg in range(0, 360, 3):
        a = math.radians(deg)
        c, s = math.cos(a), math.sin(a)
        R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
        q = n @ R.T * scale
        e = cKDTree(o).query(q, k=1)[0].mean()
        if e < err:
            err, best = e, a
    c, s = math.cos(best), math.sin(best)
    R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    return R, scale, oc - nc @ R.T * scale, err


def tex_for(mat, texmap, pngdir):
    for name in texmap.get(mat, []):
        if name.startswith('0x') and os.path.exists(os.path.join(pngdir, name + '.png')):
            return os.path.join(pngdir, name + '.png')
    return None


def quant(path):
    im = Image.open(path).convert('RGBA')
    if im.mode != 'P':
        im.quantize(256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE).save(path, optimize=True)


def bake(obj, texmap_path, pngdir, oldv3d, outv3d):
    P, UV, groups = read_obj(obj)
    marks, oldpts = read_v3d(oldv3d)
    R, scale, trans, err = fit(oldpts, P)
    stage = P @ R.T * scale + trans
    texmap = json.load(open(texmap_path))
    tiles, standalone = {}, {}
    parts = []
    for mat, tris in groups.items():
        src = tex_for(mat, texmap, pngdir)
        if not src or not tris:
            continue
        uv_by_v = {}
        for f in tris:
            for v, t in f:
                if v not in uv_by_v:
                    uv_by_v[v] = UV[t]
        vi = sorted(uv_by_v)
        if len(vi) < 3 or len(vi) > 60000:
            continue
        remap = {v: i for i, v in enumerate(vi)}
        p = stage[vi]
        uv = np.array([uv_by_v[v] for v in vi], np.float32)
        # keep triangles wholly behind the cameras and under the floor out of the ray tests
        t = np.array([[remap[a], remap[b], remap[c]] for a, b, c in
                      [(f[0][0], f[1][0], f[2][0]) for f in tris]])
        ok = ~((p[t][:, :, 2] > BEHIND).all(1) | (p[t][:, :, 1] < -1.5).all(1))
        t = t[ok]
        if len(t) < 3:
            continue
        uv = np.asarray(uv, np.float32)
        u0, u1 = uv[:, 0].min(), uv[:, 0].max()
        v0, v1 = uv[:, 1].min(), uv[:, 1].max()
        wraps = bool(u0 < -0.01 or u1 > 1.01 or v0 < -0.01 or v1 > 1.01)
        name = os.path.splitext(os.path.basename(src))[0]
        tile = None
        if not wraps and len(tiles) < NTILES:
            tile = len(tiles)
            tiles[tile] = src
            e = (TILE - 1) / TILE
            uv = np.stack([(tile % 8 + np.clip(uv[:, 0], 1/TILE, e)) * TILE / ATLAS,
                           (tile // 8 + np.clip(uv[:, 1], 1/TILE, e)) * TILE / ATLAS], 1)
            name = 'atlas'
        else:
            standalone[name] = src
            uv = np.stack([np.clip(uv[:, 0] % 1.0, 0, 1), np.clip(uv[:, 1] % 1.0, 0, 1)], 1)
        used = np.unique(t)
        ri = np.full(len(p), -1)
        ri[used] = np.arange(len(used))
        p, uv = p[used], uv[used]
        t = ri[t]
        d = np.clip(1.12 - np.hypot(p[:, 0], p[:, 2] - 1.5) / 60, 0.27, 1.0)
        rec = np.zeros(len(p), np.dtype([('p', '<f4', 3), ('uv', '<f4', 2), ('l', 'u1', 4)]))
        rec['p'], rec['uv'] = p, uv
        rec['l'][:, 0] = d * 255
        parts.append([name, rec, t.astype('<u2'), wraps])
    total = sum(len(x[2]) for x in parts)
    if total > MAX_TRIS:
        keep = {}
        rng = np.random.default_rng(1234)
        for i, (name, rec, t, wraps) in enumerate(parts):
            k = max(1, int(len(t) * MAX_TRIS / total))
            pick = np.sort(rng.choice(len(t), k, replace=False))
            parts[i][2] = t[pick]
        print('thinned', total, '->', sum(len(x[2]) for x in parts))
    # write the atlas and the standalone textures, then the packed V3T
    outdir = os.path.dirname(outv3d)
    texdir = os.path.join(outdir, 'tex')
    os.makedirs(texdir, exist_ok=True)
    atl = Image.new('RGBA', (ATLAS, ATLAS), (0, 0, 0, 0))
    for i, src in tiles.items():
        im = Image.open(src).convert('RGBA').resize((TILE, TILE), Image.LANCZOS)
        atl.paste(im, ((i % 8) * TILE, (i // 8) * TILE))
    if tiles:
        atl.save(os.path.join(texdir, 'atlas.png'), optimize=True)
        quant(os.path.join(texdir, 'atlas.png'))
    names = []
    if tiles:
        names.append('atlas')
    for name, src in standalone.items():
        im = Image.open(src).convert('RGBA')
        k = min(1.0, 128 / max(im.size))
        if k < 1:
            im = im.resize((max(1, int(im.width * k)), max(1, int(im.height * k))), Image.LANCZOS)
        im.save(os.path.join(texdir, name + '.png'), optimize=True)
        quant(os.path.join(texdir, name + '.png'))
        names.append(name)
    recs = []
    for name, rec, t, wraps in parts:
        used = np.unique(t)
        ri = np.full(len(rec), -1)
        ri[used] = np.arange(len(used))
        recs.append((name, rec[used], ri[t].astype('<u2'), wraps))
    with open(outv3d, 'wb') as o:
        o.write(b'V3D1' + struct.pack('<i', len(recs)))
        for m in marks:
            o.write(struct.pack('<3f', *m))
        for name, rec, t, wraps in recs:
            o.write(name.encode().ljust(32, b'\0'))
            o.write(struct.pack('<iii', len(rec), len(t), 1 if wraps else 0))
            o.write(rec.tobytes())
            o.write(t.tobytes())
    blobs = [open(os.path.join(texdir, n + '.png'), 'rb').read() for n in names]
    with open(outv3d[:-4] + '.v3t', 'wb') as o:
        o.write(b'V3T1' + struct.pack('<i', len(names)))
        for n, b in zip(names, blobs):
            o.write(n.encode().ljust(32, b'\0') + struct.pack('<I', len(b)))
        for b in blobs:
            o.write(b)
    print(os.path.basename(outv3d), 'fit', round(err, 3), 'scale', round(float(scale), 3),
          'parts', len(recs), 'tris', sum(len(r[2]) for r in recs),
          'KB', os.path.getsize(outv3d) // 1024, os.path.getsize(outv3d[:-4] + '.v3t') // 1024)


if __name__ == '__main__':
    bake(*sys.argv[1:6])
