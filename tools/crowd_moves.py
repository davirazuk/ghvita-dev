#!/usr/bin/env python3
# src/crowd_moves.inc from an import's crowd pictures (<zone>_crowd.png): how each clip of each of World Tour's crowd models moves from one of its eight
# pictures to the next, as a whole: how far the head goes across, and how far up, with the feet where they are. src/wtcrowd.c slides and stretches the
# picture that's up along that way until the next one's, so they move at the screen's rate and not eight times in two seconds.
# Numbers only: the shift that lays one picture best over the next, found by trying them all.
#   tools/crowd_moves.py <data>/disc/venue3d > src/crowd_moves.inc
import glob, os, sys
import numpy as np
from PIL import Image
FEET = 86                       # the row they stand on
AX, AY = 12, 10                 # how far a head is looked for, either way (of a 48 x 96 cell)

def ways(cells):
    """for all of a crowd's pictures at once (n x 96 x 48 x 2: how solid, how light): the way from each to the one after it"""
    n, h, w = cells.shape[:3]
    nxt = cells.reshape(n // 8, 8, h, w, 2)[:, [1, 2, 3, 4, 5, 6, 7, 0]].reshape(n, h * w, 2)
    flat = np.concatenate([cells.reshape(n, h * w, 2), np.zeros((n, 1, 2), np.float32)], 1)            # (the last: nobody there)
    y, x = np.mgrid[0:h, 0:w]
    top, best, at = 18.0, np.full(n, 1e9, np.float32), np.zeros((n, 2), int)                           # (top: about where a head is)
    for dy in range(-AY, AY + 1):
        k = max(0.5, (FEET - top + dy) / (FEET - top))
        sy = np.round(FEET - (FEET - y) / k).astype(int)                                               # (a head further up is a longer body)
        up = np.clip((FEET - y) / (FEET - top), 0, 1.4)
        for dx in range(-AX, AX + 1):
            sx = x - np.round(dx * up).astype(int)
            idx = np.where((sy >= 0) & (sy < h) & (sx >= 0) & (sx < w), sy.clip(0, h - 1) * w + sx.clip(0, w - 1), h * w).ravel()
            m = flat[:, idx]
            # (what differs: the shape, and the light and dark where both are somebody; a longer way has to be worth it)
            e = np.abs(m[..., 0] - nxt[..., 0]).sum(1) * 2 + (np.abs(m[..., 1] - nxt[..., 1]) * np.minimum(m[..., 0], nxt[..., 0])).sum(1) * 1.5
            e *= 1 + 0.004 * (abs(dx) + abs(dy))
            b = e < best
            best[b], at[b] = e[b], (dx, dy)
    return [tuple(int(v) for v in a) for a in at]

seen = {}
print('// How each clip of a crowd model moves from one of its eight pictures to the next: how far its head goes across and up, of a cell 48 x 96 (made by')
print('// tools/crowd_moves.py). A venue\'s 6 models x seen from the front, from behind x 4 moods x 8 pictures')
rows = []
for f in sorted(glob.glob(os.path.join(sys.argv[1], '*_crowd.png'))):
    raw = np.asarray(Image.open(f).convert('RGBA')).astype(np.float32) / 255
    key = raw.tobytes()
    if key not in seen:
        c = np.stack([raw[i // 21 * 96:i // 21 * 96 + 96, i % 21 * 48:i % 21 * 48 + 48] for i in range(384)])
        seen[key] = (len(seen), ways(np.stack([c[..., 3], c[..., :3].mean(-1)], -1).astype(np.float32)))
    rows.append((os.path.basename(f)[:-10], seen[key][0]))
    print(rows[-1], file=sys.stderr)
print('static const int8_t crowd_way[%d][48][8][2] = {' % len(seen))
for n, out in sorted(seen.values()):
    print('    {')
    for clip in range(48):
        print('        {' + ', '.join('{%d, %d}' % w for w in out[clip * 8:clip * 8 + 8]) + '},')
    print('    },')
print('};\nstatic const struct { const char * zone; uint8_t way; } crowd_ways[] = {')
print('    ' + ', '.join('{"%s", %d}' % r for r in rows))
print('};')
