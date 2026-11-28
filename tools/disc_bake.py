#!/usr/bin/env python3
"""Pack assets/disc into one file an old Vita updater can move (then the game unpacks it)."""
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
        o.write(struct.pack('<HIII', len(rb), len(b), crc, len(c)))
        o.write(rb)
        o.write(c)
print('%d files, %d bytes -> %s' % (len(files), os.path.getsize(out), out))
