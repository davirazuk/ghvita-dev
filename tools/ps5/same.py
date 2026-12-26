#!/usr/bin/env python3
"""Two folders of the same shots (tools/dev/run.sh's), picture by picture: how far apart they are.  same.py A B [SHEET.png]
For each: the mean difference (of 255), how many pixels in a thousand are more than 12 apart, the worst. Fails (exit 1) past LIMIT pixels in a thousand (3), or when a picture's missing."""
import os, sys
import numpy as np
from PIL import Image

a, b = sys.argv[1:3]
limit, bad, rows = float(os.environ.get('LIMIT', 3)), 0, []
names = sorted(f for f in os.listdir(a) if f.endswith('.ppm'))
for f in names:
    if not os.path.exists(os.path.join(b, f)):
        print('%-12s MISSING' % f[:-4]); bad += 1
        continue
    x, y = (np.asarray(Image.open(os.path.join(d, f)).convert('RGB')).astype(np.int16) for d in (a, b))
    if x.shape != y.shape:
        print('%-12s another size: %s %s' % (f[:-4], x.shape, y.shape)); bad += 1
        continue
    d = np.abs(x - y).max(axis=2)
    far = (d > 12).mean() * 1000
    black = y.mean() < 1 and x.mean() > 4
    ok = far <= limit and not black
    bad += not ok
    print('%-12s mean %.3f, %6.2f in 1000 more than 12 apart, worst %3d%s' % (f[:-4], np.abs(x - y).mean(), far, d.max(), '' if ok else '   <-- NOT THE SAME'))
    rows.append((x, y, np.clip(d * 6, 0, 255)))
if len(sys.argv) > 3 and rows:
    w = 560
    out = []
    for x, y, d in rows:
        h = w * x.shape[0] // x.shape[1]
        out.append(np.hstack([np.asarray(Image.fromarray(q.astype(np.uint8)).convert('RGB').resize((w, h))) for q in (x, y, d)]))
    Image.fromarray(np.vstack(out)).save(sys.argv[3])
print('%d pictures, %d not the same' % (len(names), bad))
sys.exit(1 if bad or not names else 0)
