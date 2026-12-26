#!/usr/bin/env python3
"""A PS5 build where the PS5s out there look for one (src/update.c): davirazuk/ghvita's release "ps5".

  publish.py APP BUILD [--dry OUT]      APP: build/ps5/PPSA99477 (tools/ps5/build.py title). --dry: only made, into OUT, nothing sent

  version.txt              the build
  update-from-<old>.zip    what changed since that one, for every build whose list is there; its own list (manifest.txt) in it, that the game checks every file by
  GHVita-ps5.zip           all of it, for one that's from before those
  manifest-<build>.txt     this one's list, for the next ones to be held against
World Tour's art (assets/disc) is in none of them: a console has it from the computer that sent it the game. When it changes: tools/ps5/send.py."""
import os, subprocess, sys, tempfile, zipfile, zlib

REPO, TAG, SMALL = 'davirazuk/ghvita', 'ps5', 200 << 20
app, build = sys.argv[1].rstrip('/'), int(sys.argv[2])
dry = sys.argv[4] if len(sys.argv) > 4 and sys.argv[3] == '--dry' else None
out = dry or tempfile.mkdtemp()
os.makedirs(out, exist_ok=True)


def gh(*a, ok=True):
    r = subprocess.run(['gh', *a], capture_output=True, text=True)
    if ok and r.returncode:
        sys.exit('gh %s: %s' % (a[1], r.stderr.strip()[-400:]))
    return r.stdout


files = {}
for d, _, fs in os.walk(app):
    for f in fs:
        p = os.path.join(d, f)
        r = os.path.relpath(p, app)
        if r.startswith(('assets/disc/', 'data/')) or r.endswith('update_token'):
            continue
        b = open(p, 'rb').read()
        files[r] = (len(b), zlib.crc32(b))
assert 'eboot.bin' in files, 'there\'s no program in ' + app
line = lambda p: '%d %08x %s\n' % (*files[p], p)


def pack(name, ps):
    with zipfile.ZipFile(os.path.join(out, name), 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('manifest.txt', ''.join(map(line, sorted(ps))))
        for p in sorted(ps):
            z.write(os.path.join(app, p), p)
    print('%8.1f MB  %s, %d files' % (os.path.getsize(os.path.join(out, name)) / 1048576, name, len(ps)))


old = tempfile.mkdtemp()
gh('release', 'download', TAG, '-R', REPO, '-p', 'manifest-*.txt', '-D', old, ok=False)
for m in sorted(os.listdir(old)):
    n = int(m[9:-4])
    had = {l.rstrip('\n').split(' ', 2)[2]: l.rstrip('\n').split(' ', 2)[:2] for l in open(os.path.join(old, m))}
    changed = [p for p in files if had.get(p) != ['%d' % files[p][0], '%08x' % files[p][1]]]
    if n < build and changed and sum(files[p][0] for p in changed) < SMALL:
        pack('update-from-%d.zip' % n, changed)
pack('GHVita-ps5.zip', files)
with open(os.path.join(out, 'manifest-%d.txt' % build), 'w') as f:
    f.write(''.join(map(line, sorted(files))))
if dry:
    sys.exit(print('made in %s, nothing sent' % out))
gh('release', 'create', TAG, '-R', REPO, '--prerelease', '--title', 'Guitar Hero: Stage Dive for PS5', '--notes', 'For a PS5 that runs homebrew. It updates itself from here. GPL-3.0-or-later: its source is davirazuk/ghvita-dev.', ok=False)
gh('release', 'upload', TAG, '-R', REPO, '--clobber', *(os.path.join(out, f) for f in sorted(os.listdir(out))))
# (last: whoever looks sees the new number only when everything it stands for is there)
with open(os.path.join(out, 'version.txt'), 'w') as f:
    f.write('%d\n' % build)
gh('release', 'upload', TAG, '-R', REPO, '--clobber', os.path.join(out, 'version.txt'))
print('PS5s see build %d now' % build)
