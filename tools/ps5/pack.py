# Packs a built PS5 title folder the way the console's updater takes it: a zip at the root of the
# title (eboot.bin, assets/, sce_sys/, sce_module/), with a manifest.txt beside them naming every
# file ("<size> <crc32 hex> <path>" lines, itself not listed — src/update.c's verify() reads it and
# every name must pass update_path_ok). The loose imported disc (assets/disc/) never goes in: the
# game carries the bake (disc_bake.bin) and unpacks it, and the public releases ship no disc data.
#   tools/ps5/pack.py build/ps5-1313/PPSA99477 out/GHVita-ps5.zip
import os, sys, zlib, zipfile

root, out = sys.argv[1], sys.argv[2]
skip = ('assets/disc/', 'data/', 'logs/')
files = []
for dirpath, dirnames, names in os.walk(root):
    dirnames[:] = [d for d in dirnames if d not in ('data', 'logs')]
    for n in names:
        p = os.path.relpath(os.path.join(dirpath, n), root).replace(os.sep, '/')
        if p == 'manifest.txt' or p.startswith(skip) or '/.playden' in p:
            continue
        files.append(p)
files.sort()
def crc_of(p):
    c = zlib.crc32(b'')
    with open(os.path.join(root, p), 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            c = zlib.crc32(chunk, c)
    return c & 0xffffffff
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    z.writestr('manifest.txt', ''.join('%d %08x %s\n' % (os.path.getsize(os.path.join(root, p)), crc_of(p), p)
               for p in files))
    for p in files:
        z.write(os.path.join(root, p), p)
print('%s: %d files, %.1f MB' % (out, len(files), os.path.getsize(out) / 1048576))
