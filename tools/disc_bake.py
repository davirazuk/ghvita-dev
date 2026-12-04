#!/usr/bin/env python3
"""Pack assets/disc into one file an old Vita updater can move. PC/phone builds unpack it on the first run; the Vita
reads it in place (src/bakefs.c), so big files that don't shrink are STORED (stored length == size) and only small
ones that zlib takes at least 10% off are compressed (inflated into memory when opened)."""
import os, struct, sys, zlib

src = 'assets/disc'
out = 'assets/disc_bake.bin'
if not os.path.isdir(src):
    sys.exit('no baked disc assets to pack')
files = []
for dp, _, fs in os.walk(src):
    for fn in fs:
        full = os.path.join(dp, fn)
        rel = os.path.relpath(full, src).replace(os.sep, '/')
        b = open(full, 'rb').read()
        files.append((rel, b, zlib.crc32(b) & 0xffffffff))
files.sort(key=lambda x: x[0])
with open(out, 'wb') as o:
    o.write(b'GHVDISC1')
    o.write(struct.pack('<I', len(files)))
    for rel, b, crc in files:
        rb = rel.encode()
        c = zlib.compress(b, 6)
        if len(b) > (3 << 20) or len(c) > len(b) * 0.9 or len(c) >= len(b):
            c = b                   # stored
        o.write(struct.pack('<HIII', len(rb), len(b), crc, len(c)))
        o.write(rb)
        o.write(c)
print('%d files, %d bytes -> %s' % (len(files), os.path.getsize(out), out))
