#!/usr/bin/env python3
"""Small PC updates (Windows and Linux).

The full GHVita-windows.zip is hundreds of MB, almost all of it art that doesn't move between builds, and the
game's updater already merges a partial GHVita/ folder over the install (win_move_tree in update.c: a running exe
or DLL is renamed aside, data/ is left alone). So a release also carries update-from-<build>.zip: only the files
that differ from that build's manifest. A build with no delta still gets the whole zip.

  pc_updates.py <package dir (the GHVita folder)> <build> <old manifest dir> <out dir>

Writes <out>/manifest-<build>.txt (every packaged file's size and CRC, for the next releases to compare with) and
one <out>/update-from-<old build>.zip per manifest-<old build>.txt found in the old manifest dir.
"""
import os
import sys
import zipfile
import zlib


def scan(root):
    """path in the zip -> (size, crc), data/ (the player's songs and saves) left out."""
    files = {}
    for d, _, names in os.walk(root):
        for n in names:
            p = os.path.join(d, n)
            rel = os.path.relpath(p, root).replace(os.sep, '/')
            if rel.split('/')[0] == 'data':
                continue
            with open(p, 'rb') as f:
                b = f.read()
            files['GHVita/' + rel] = (len(b), zlib.crc32(b))
    return files


def read_manifest(path):
    had = {}
    with open(path) as f:
        for line in f:
            line = line.rstrip('\n')
            if not line:
                continue
            size, crc, name = line.split(' ', 2)
            had[name] = (int(size), int(crc, 16))
    return had


def main():
    root, build, old_dir, out = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
    os.makedirs(out, exist_ok=True)
    files = scan(root)
    with open(os.path.join(out, 'manifest-%d.txt' % build), 'w') as f:
        for p in sorted(files):
            f.write('%d %08x %s\n' % (files[p][0], files[p][1], p))
    print('%d packaged files' % len(files))
    if not os.path.isdir(old_dir):
        return
    for name in sorted(os.listdir(old_dir)):
        if not name.startswith('manifest-') or not name.endswith('.txt'):
            continue
        try:
            old = int(name[len('manifest-'):-len('.txt')])
        except ValueError:
            continue
        if old >= build:
            continue
        had = read_manifest(os.path.join(old_dir, name))
        changed = [p for p in files if had.get(p) != files[p]]
        gone = [p for p in had if p not in files]
        # World Tour's content (its bake, or the loose disc folder) is not in a delta. A PC unpacks the bake into
        # its data folder on the first run and reads that copy first, so a loose file that changed in an update
        # would never even be seen; and it's hundreds of MB. When the content really did change, no delta is made:
        # the updater falls back to the full package, whose new bake re-imports.
        # (the second pack, disc_bake2.bin - what changed since the first was made - is small and goes in a delta:
        # the new build unpacks it on its first run)
        content = [p for p in changed if p == 'GHVita/assets/disc_bake.bin' or p.startswith('GHVita/assets/disc/')]
        if content or any(p == 'GHVita/assets/disc_bake.bin' or p.startswith('GHVita/assets/disc/') for p in gone):
            print('build %d -> %d: World Tour content changed, no delta (the full package updates it)' % (old, build))
            continue
        if not changed:
            print('build %d: nothing changed, no delta' % old)
            continue
        path = os.path.join(out, 'update-from-%d.zip' % old)
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
            # the manifest of what's in here, so a later tool can check a delta too
            for p in sorted(changed):
                z.write(os.path.join(root, p[len('GHVita/'):]), p)
            z.writestr('manifest.txt', ''.join('%d %08x %s\n' % (files[p][0], files[p][1], p) for p in sorted(changed)))
        mb = os.path.getsize(path) / 1048576
        print('build %d -> %d: %d files, %.1f MB%s' % (old, build, len(changed), mb,
              ' (%d files only in the old build are left alone)' % len(gone) if gone else ''))


if __name__ == '__main__':
    main()
