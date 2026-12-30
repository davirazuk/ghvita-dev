# Packs a built PS5 title folder the way the console's updater takes it: a zip at the root of the
# title (eboot.bin, assets/, sce_sys/, sce_module/), with a manifest.txt beside them naming every
# file ("<size> <crc32 hex> <path>" lines, itself not listed — src/update.c's verify() reads it and
# every name must pass update_path_ok). The loose imported disc (assets/disc/) never goes in: the
# public releases ship no disc data. The packed bakes do (build.py title strips them from the folder
# because a hand-deployed console has the loose import; a console updating itself, or a fresh one,
# needs the bake like every other device has) — pass the assets dir they came from:
#   tools/ps5/pack.py build/ps5-1313/PPSA99477 out/GHVita-ps5.zip [assets]
import os, sys, zlib, zipfile

root, out = sys.argv[1], sys.argv[2]
bakes = sys.argv[3] if len(sys.argv) > 3 else None
skip = ('assets/disc/', 'data/', 'logs/')
items = []                              # (name in the zip, the file it comes from)
for dirpath, dirnames, names in os.walk(root):
    dirnames[:] = [d for d in dirnames if d not in ('data', 'logs')]
    for n in names:
        p = os.path.relpath(os.path.join(dirpath, n), root).replace(os.sep, '/')
        if p == 'manifest.txt' or p.startswith(skip) or '/.playden' in p:
            continue
        items.append((p, os.path.join(root, p)))
if bakes:
    for n in ('disc_bake.bin', 'disc_bake2.bin'):
        if os.path.exists(os.path.join(bakes, n)):
            items.append(('assets/' + n, os.path.join(bakes, n)))
items.sort()

def crc_of(src):
    c = zlib.crc32(b'')
    with open(src, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            c = zlib.crc32(chunk, c)
    return c & 0xffffffff

with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    z.writestr('manifest.txt', ''.join('%d %08x %s\n' % (os.path.getsize(src), crc_of(src), p)
               for p, src in items))
    for p, src in items:
        z.write(src, p)
print('%s: %d files, %.1f MB' % (out, len(items), os.path.getsize(out) / 1048576))
