#!/usr/bin/env python3
"""The small Android update APK's file list.

A phone keeps the art in its own storage (files/assets), so an update doesn't need the hundreds of MB of art that
hasn't moved: GHVita-android-update.apk carries the code and only the art files that changed, and the app's unpack
merges them over what's there (no full_pack marker, so no wipe). One update APK serves every recent build: it has
every file that differs from ANY of the old manifests, which is a superset of what each of those builds needs.

World Tour's content (disc_bake.bin, the loose disc folder) is never in it: when that moved, no update APK is made
and phones take the whole one, whose new bake re-imports.

  apk_update.py <assets dir (the ghv folder)> <build> <old manifest dir> <out dir>

Writes manifest-<build>.txt always; update-files.txt, update-removed.txt and update-min.txt (the oldest build it
covers) when an update APK is worth building.
Exit 2: no update APK (nothing to compare with, or World Tour's content changed).
"""
import os
import sys
import zlib


def scan(root):
    files = {}
    for d, _, names in os.walk(root):
        for n in names:
            p = os.path.join(d, n)
            rel = os.path.relpath(p, root).replace(os.sep, '/')
            if rel in ('full_pack', 'update_token', '.build', 'removed.txt'):
                continue
            with open(p, 'rb') as f:
                b = f.read()
            files[rel] = (len(b), zlib.crc32(b))
    return files


def read_manifest(path):
    had = {}
    with open(path) as f:
        for line in f:
            line = line.rstrip('\n')
            if line:
                size, crc, name = line.split(' ', 2)
                had[name] = (int(size), int(crc, 16))
    return had


def content(rel):
    return rel in ('disc_bake.bin', 'disc_bake2.bin') or rel.startswith('disc/')


def main():
    root, build, old_dir, out = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
    os.makedirs(out, exist_ok=True)
    files = scan(root)
    with open(os.path.join(out, 'manifest-%d.txt' % build), 'w') as f:
        for p in sorted(files):
            f.write('%d %08x %s\n' % (files[p][0], files[p][1], p))
    print('%d asset files' % len(files))
    changed, removed = set(), set()
    compared = 0
    oldest = build
    if os.path.isdir(old_dir):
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
            diff = {p for p in files if had.get(p) != files[p]}
            gone = {p for p in had if p not in files}
            if any(content(p) for p in diff | gone):
                print("build %d: World Tour's content changed, no update APK (the whole one updates it)" % old)
                return 2
            changed |= diff
            removed |= gone
            compared += 1
            oldest = min(oldest, old)
    if not compared:
        print('no earlier build to compare with: no update APK')
        return 2
    removed -= set(files)
    # the oldest build this update has every changed file for: a phone older than that takes the whole APK (it was
    # given an update missing what changed before the builds compared, and its art stayed old)
    with open(os.path.join(out, 'update-min.txt'), 'w') as f:
        f.write('%d\n' % oldest)
    with open(os.path.join(out, 'update-files.txt'), 'w') as f:
        f.write(''.join(p + '\n' for p in sorted(changed)))
    with open(os.path.join(out, 'update-removed.txt'), 'w') as f:
        f.write(''.join(p + '\n' for p in sorted(removed)))
    mb = sum(files[p][0] for p in changed) / 1048576
    print('update APK: %d changed art files (%.1f MB before compression), %d removed, against %d earlier builds'
          % (len(changed), mb, len(removed), compared))
    return 0


if __name__ == '__main__':
    sys.exit(main())
