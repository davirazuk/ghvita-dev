#!/usr/bin/env python3
"""Pack assets/disc into files an old Vita updater can move. PC/phone builds unpack them on the first run; the Vita
reads them in place (src/bakefs.c), so big files that don't shrink are STORED (stored length == size) and only small
ones that zlib takes at least 10% off are compressed (inflated into memory when opened).

Two packs. An update ships a changed file whole, and the bake is one file of ~440 MB: a 29 MB addition (the band's
moments) made every device download all of it again. So:
  disc_bake.bin   assets/disc as it was at the base commit (tools/disc_bake_base.txt): byte for byte the same pack
                  every build, never in an update again
  disc_bake2.bin  every file added or changed since the base (the game reads it over the first: a name in both is
                  the second's)
A file deleted since the base stays in the first pack (nothing reads it). When the second pack grows big, move the
base to a newer commit (one full download for every device, then small updates again).
Without git or the base commit (a shallow checkout): one pack of everything, as before."""
import os, struct, subprocess, sys, zlib

src = 'assets/disc'
out, out2 = 'assets/disc_bake.bin', 'assets/disc_bake2.bin'
if not os.path.isdir(src):
    sys.exit('no baked disc assets to pack')


def write_pack(path, files):
    files = sorted(files, key=lambda x: x[0])
    with open(path, 'wb') as o:
        o.write(b'GHVDISC1')
        o.write(struct.pack('<I', len(files)))
        for rel, b in files:
            rb = rel.encode()
            c = zlib.compress(b, 6)
            if len(b) > (3 << 20) or len(c) > len(b) * 0.9 or len(c) >= len(b):
                c = b                   # stored
            o.write(struct.pack('<HIII', len(rb), len(b), zlib.crc32(b) & 0xffffffff, len(c)))
            o.write(rb)
            o.write(c)
    print('%d files, %d bytes -> %s' % (len(files), os.path.getsize(path), path))


cur = {}
for dp, _, fs in os.walk(src):
    for fn in fs:
        full = os.path.join(dp, fn)
        cur[os.path.relpath(full, src).replace(os.sep, '/')] = open(full, 'rb').read()


def git(*a, **k):
    return subprocess.run(['git', *a], check=True, capture_output=True, **k).stdout


base_files = None
try:
    base = open('tools/disc_bake_base.txt').read().split()[0]
    tree = git('ls-tree', '-r', '-z', base, '--', src).split(b'\0')
    blobs = {}
    for ent in tree:
        if ent:
            meta, path = ent.split(b'\t', 1)
            blobs[os.path.relpath(path.decode(), src).replace(os.sep, '/')] = meta.split()[2].decode()
    if not blobs:
        raise RuntimeError('no %s at %s' % (src, base))
    # every base blob in one go (git cat-file --batch: "<sha> blob <size>\n<bytes>\n" each)
    names = sorted(blobs)
    raw = git('cat-file', '--batch', input=''.join(blobs[n] + '\n' for n in names).encode())
    base_files, at = {}, 0
    for n in names:
        nl = raw.index(b'\n', at)
        size = int(raw[at:nl].split()[2])
        base_files[n] = raw[nl + 1:nl + 1 + size]
        at = nl + 1 + size + 1
except Exception as e:
    print('disc_bake: no base (%s): one pack of everything' % e)

if base_files is None:
    write_pack(out, cur.items())
    if os.path.exists(out2):
        os.remove(out2)
else:
    write_pack(out, base_files.items())
    extra = [(n, b) for n, b in cur.items() if base_files.get(n) != b]
    gone = [n for n in base_files if n not in cur]
    if gone:
        print('disc_bake: %d files deleted since the base stay in the first pack' % len(gone))
    write_pack(out2, extra)
