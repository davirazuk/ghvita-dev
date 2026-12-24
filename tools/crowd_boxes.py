#!/usr/bin/env python3
# src/crowd_boxes.inc from an import's crowd pictures (<zone>_crowd.png): how much of its 48 x 96 cell each clip of each of World Tour's crowd models uses,
# so no more of it is drawn than there is somebody in (a cell is 13% person, and a cut-out's empty part costs a small GPU as much as the rest).
#   tools/crowd_boxes.py <data>/disc/venue3d > src/crowd_boxes.inc
import glob, os, sys
import numpy as np
from PIL import Image
print('// The part of its 48 x 96 cell each clip of a crowd model is in (left, top, right, bottom): made by tools/crowd_boxes.py')
print('// a venue\'s 6 models x seen from the front, from behind x 4 moods')
print('static const struct { const char * zone; uint8_t box[48][4]; } crowd_boxes[] = {')
for f in sorted(glob.glob(os.path.join(sys.argv[1], '*_crowd.png'))):
    a = np.asarray(Image.open(f).convert('RGBA'))[..., 3] > 60
    out = []
    for clip in range(48):
        x0, y0, x1, y1 = 48, 96, 0, 0
        for i in range(clip * 8, clip * 8 + 8):
            c, r = i % 21, i // 21
            b = a[r * 96:r * 96 + 96, c * 48:c * 48 + 48]
            ys, xs = np.where(b.any(1))[0], np.where(b.any(0))[0]
            if len(xs):
                x0, y0, x1, y1 = min(x0, xs[0]), min(y0, ys[0]), max(x1, xs[-1] + 1), max(y1, ys[-1] + 1)
        out.append((max(0, x0 - 1), max(0, y0 - 1), min(48, x1 + 1), min(96, y1 + 1)) if x1 else (4, 11, 44, 87))
    print('    {"%s", {' % os.path.basename(f)[:-10])
    for i in range(0, 48, 8):
        print('        ' + ' '.join('{%d, %d, %d, %d},' % o for o in out[i:i + 8]))
    print('    }},')
print('};')
