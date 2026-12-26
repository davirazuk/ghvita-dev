#!/usr/bin/env python3
"""A picture as a PS5's home screen has a title's: 3840 x 2160, BC7 in a DDS file (sce_sys/pic0.dds behind the title when it's chosen, pic1.dds as it starts).

  art.py IN.png OUT.dds [LOGO.png]      cut to 16:9 and brought to size; the logo laid over it, if there's one
  art.py check OUT.dds SEEN.png         read back, a quarter of the size: is it the picture?

The pictures are tools/mkart.py's (`home` and `picture`), into the kit's folder (kit/art): 8 MB each, made again in half a minute.
Every 4 x 4 of it is one of BC7's plainest blocks (mode 6): a line between two colours and sixteen steps along it."""
import struct, sys
import numpy as np
from PIL import Image

W, H = 3840, 2160
STEP = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], dtype=np.float32) / 64


def blocks(px):
    """16 bytes for each of n blocks of 16 pixels (n, 16, 3)"""
    n = len(px)
    p = px.astype(np.float32)
    mid = p.mean(axis=1, keepdims=True)
    d = p - mid
    # the way the colours lie: a few turns of the crank on their covariance
    cov = np.einsum('nij,nik->njk', d, d)
    v = d[np.arange(n), np.abs(d).sum(axis=2).argmax(axis=1)] + 1e-3
    for _ in range(6):
        v = np.einsum('njk,nk->nj', cov, v)
        v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-9
    t = np.einsum('nij,nj->ni', d, v)
    ends = np.stack([mid[:, 0] + v * t.min(axis=1, keepdims=True), mid[:, 0] + v * t.max(axis=1, keepdims=True)], axis=1)
    e = np.clip(np.rint((ends - 1) / 2), 0, 127).astype(np.int32)       # (seven bits each, the eighth always 1: solid, the alpha's 255 so)
    full = (e * 2 + 1).astype(np.float32)
    way = full[:, 1] - full[:, 0]
    along = np.einsum('nij,nj->ni', p - full[:, :1], way) / np.maximum((way * way).sum(axis=1, keepdims=True), 1)
    k = np.abs(np.clip(along, 0, 1)[:, :, None] - STEP).argmin(axis=2).astype(np.uint64)
    turn = k[:, 0] >= 8                 # (the first one's top bit isn't kept: it's 0, or the ends change places)
    e[turn] = e[turn][:, ::-1]
    k[turn] = 15 - k[turn]
    lo, hi, at = np.full(n, 1 << 6, dtype=np.uint64), np.zeros(n, dtype=np.uint64), 7

    def put(x, bits):
        nonlocal at
        x = x.astype(np.uint64)
        if at < 64:
            lo[:] |= x << np.uint64(at)
            if at + bits > 64:
                hi[:] |= x >> np.uint64(64 - at)
        else:
            hi[:] |= x << np.uint64(at - 64)
        at += bits

    for c in range(3):
        put(e[:, 0, c], 7), put(e[:, 1, c], 7)
    for bits in (7, 7, 1, 1):
        put(np.full(n, (1 << bits) - 1), bits)
    put(k[:, 0], 3)
    for i in range(1, 16):
        put(k[:, i], 4)
    assert at == 128
    return np.stack([lo, hi], axis=1).astype('<u8').tobytes()


def read(b):
    """a DDS of ours back into pixels"""
    q = np.frombuffer(b[148:], dtype='<u8').reshape(-1, 2)
    bits = lambda at, n: ((q[:, 0] >> np.uint64(at) if at < 64 else q[:, 1] >> np.uint64(at - 64)) | (q[:, 1] << np.uint64(64 - at) if at < 64 < at + n else np.uint64(0))) & np.uint64((1 << n) - 1)
    e = np.stack([np.stack([bits(7 + c * 14 + s * 7, 7) for c in range(3)], axis=1) for s in range(2)], axis=1).astype(np.float32) * 2 + 1
    k = np.stack([bits(65, 3)] + [bits(68 + (i - 1) * 4, 4) for i in range(1, 16)], axis=1).astype(int)
    p = e[:, :1] + (e[:, 1:] - e[:, :1]) * STEP[k][:, :, None]
    return np.rint(p).astype(np.uint8).reshape(H // 4, W // 4, 4, 4, 3).swapaxes(1, 2).reshape(H, W, 3)


def main():
    if sys.argv[1] == 'check':
        Image.fromarray(read(open(sys.argv[2], 'rb').read())).resize((W // 4, H // 4), Image.LANCZOS).save(sys.argv[3])
        return
    im = Image.open(sys.argv[1]).convert('RGB')
    w, h = im.size
    cw, ch = min(w, h * 16 // 9), min(h, w * 9 // 16)
    im = im.crop(((w - cw) // 2, (h - ch) // 2, (w + cw) // 2, (h + ch) // 2)).resize((W, H), Image.LANCZOS)
    if len(sys.argv) > 3:
        logo = Image.open(sys.argv[3]).convert('RGBA')
        lw = W * 36 // 100
        logo = logo.resize((lw, logo.size[1] * lw // logo.size[0]), Image.LANCZOS)
        im.paste(logo, ((W - lw) // 2, (H - logo.size[1]) // 2), logo)
    a = np.asarray(im)
    b = blocks(a.reshape(H // 4, 4, W // 4, 4, 3).swapaxes(1, 2).reshape(-1, 16, 3))
    head = b'DDS ' + struct.pack('<7I', 124, 0xa1007, H, W, W * H, 0, 1) + bytes(44) + struct.pack('<2I4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0) + struct.pack('<5I', 4096, 0, 0, 0, 0) + struct.pack('<5I', 98, 3, 0, 1, 0)
    assert len(head) == 148 and len(b) == W * H
    with open(sys.argv[2], 'wb') as f:
        f.write(head + b)
    far = np.abs(read(head + b).astype(int) - a.astype(int))
    print('%s: %.2f of 255 off on average' % (sys.argv[2], far.mean()))


main()
