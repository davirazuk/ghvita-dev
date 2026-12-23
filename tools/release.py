#!/usr/bin/env python3
"""Puts the build at HEAD on GitHub, where Vitas with update.txt pick it up: release.py [--notes "what changed"]
Builds the VPK from a clean tree, tags v<commit count>, and uploads:
  GHVita.vpk               the whole thing, for a first install
  GHVitaUpdater.vpk        the little app that swaps updates in; install it once, alongside the game
  update-full.zip          every file the game has, for a Vita more than one release behind
  update-from-<last>.zip   only what changed since the last release
  manifest.txt             what the next release compares itself with
The VPK holds art made from your own games: the repository has to stay private."""
import argparse, json, os, re, shutil, subprocess, sys, tempfile, zipfile, zlib

ap = argparse.ArgumentParser(); ap.add_argument('--notes', default=''); ap.add_argument('--dry', action='store_true')
ap.add_argument('--no-smoke', action='store_true', help='skip test/smoke.sh')
ap.add_argument('--no-devices', action='store_true', help='only the Vita build (the phone, Windows and Linux builds are separate)')
a = ap.parse_args()
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(root)
run = lambda *c, **k: subprocess.run(c, check=True, text=True, capture_output=True, **k).stdout.strip()
# (the repository is public now, by the owner's choice: GitHub Actions is free for public repositories)
if run('git', 'status', '--porcelain', '--', '.', ':!assets'):      # (the art is made on the build machine: assets/ changes)
    sys.exit('commit first: a release is exactly what HEAD is')
n = int(run('git', 'rev-list', '--count', 'HEAD')); tag = f'v{n}'
# the bot plays the test songs on the desktop build first: a build that crashes or drops notes never goes out
if not a.no_smoke and subprocess.run(['bash', 'test/smoke.sh']).returncode != 0:
    sys.exit('the smoke test failed (test/smoke.sh): fix it, or --no-smoke to release anyway')
# the build number also has to pass the newest release (a squash or a merge can leave the count behind it), or the
# Vita's updater would never offer it
# (the newest vN, not GitHub's "latest": another kind of release, made after one, can be that)
newest = subprocess.run(['gh', 'release', 'list', '--limit', '60', '--exclude-drafts', '--json', 'tagName', '-q',
                         '[.[].tagName | select(test("^v[0-9]+$"))] | sort_by(.[1:] | tonumber) | last'],
                        capture_output=True, text=True).stdout.strip()
if newest[1:].isdigit() and int(newest[1:]) >= n:
    n = int(newest[1:]) + 1; tag = f'v{n}'
if subprocess.run(['gh', 'release', 'view', tag], capture_output=True).returncode == 0:
    sys.exit(f'{tag} is out already')
sdk = os.environ.get('VITASDK', os.path.expanduser('~/opt/vitasdk'))
env = dict(os.environ, VITASDK=sdk, PATH=sdk + '/bin:' + os.environ['PATH'])
ninja = shutil.which('ninja', path=env['PATH'])
if not ninja:
    sys.exit('ninja not found on the path: install it (apt install ninja-build, or pip install ninja)')
# the release builds in its own tree, so a test build's settings never leak into it
subprocess.run(['cmake', '-S', '.', '-B', 'build-release', '-G', 'Ninja', f'-DCMAKE_TOOLCHAIN_FILE={sdk}/share/vita.toolchain.cmake', f'-DCMAKE_MAKE_PROGRAM={ninja}', f'-DGHV_BUILD={n}'], check=True, env=env, stdout=subprocess.DEVNULL)
# The Vita toolchain's gcc can fall over when several of the very large sources are compiled at once (a runner
# died with exit 139 here). Keep the parallelism low, show what happened, and try once more one file at a time.
def vita_build(jobs):
    r = subprocess.run([ninja, '-C', 'build-release', '-j', str(jobs)], env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        print('the Vita build failed (ninja -j %d):\n%s' % (jobs, r.stdout[-12000:]))
        try:
            ninja_file = open('build-release/build.ninja').read().splitlines()
            for i, line in enumerate(ninja_file):
                if 'build ghvita: ' in line or 'LINK_LIBRARIES = ' in line or 'LINK_FLAGS = ' in line:
                    print('\n'.join(ninja_file[i:i + 4]))
        except OSError:
            pass
        try:
            print('ELF segments:\n' + subprocess.run([sdk + '/bin/arm-vita-eabi-readelf', '-l', 'build-release/ghvita'],
                                                      capture_output=True, text=True).stdout)
        except OSError:
            pass
    return r.returncode == 0
if not vita_build(2) and not vita_build(1):
    sys.exit('the Vita build failed twice: no release is published')
vpk = 'build-release/GHVita.vpk'
updater_vpk = 'build-release/GHVitaUpdater.vpk'
tmp = tempfile.mkdtemp()
z = zipfile.ZipFile(vpk); z.extractall(tmp)
files = {}
for d, _, fs in os.walk(tmp):
    for f in fs:
        p = os.path.relpath(os.path.join(d, f), tmp)
        if p in ('eboot.bin', 'updater.bin') or p.startswith('assets/'):
            # Updaters already on Vitas move at most 1024 files. The band's and venue's texture sheets are baked
            # into GHVita.vpk for fresh installs and don't change between builds, so keeping them out of the
            # update manifest leaves room under that cap. They stay in the VPK and in a fresh install. Only the
            # band's sheets themselves: the hair's and the instruments' places beside them and the textures of the
            # parts drawn alone are small and do change (they were missing for a while, the hair drawn as clothes)
            if (p.startswith('assets/band3d/tex/') and p.endswith(('_atlas.png', '_far.png'))) or p.startswith('assets/venue3d/tex/'):
                continue
            # the World Tour bake is hundreds of files; one updatable archive carries it, and the game unpacks it
            if p.startswith('assets/disc/'):
                continue
            b = open(os.path.join(d, f), 'rb').read()
            files[p] = (len(b), zlib.crc32(b))
        if f == 'disc_bake.bin' and d.endswith('assets'):
            b = open(os.path.join(d, f), 'rb').read()
            files['assets/disc_bake.bin'] = (len(b), zlib.crc32(b))
line = lambda p: '%d %08x %s\n' % (files[p][0], files[p][1], p)
def pack(path, names):
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as o:
        o.writestr('manifest.txt', ''.join(line(p) for p in sorted(names)))
        for p in sorted(names):
            o.write(os.path.join(tmp, p), p)
# the Updater app on Vitas out there moves 1024 files and no more (update_apply.c MAX_FILES as it was): past that it
# stopped short, the program never went in, and the update was offered again for ever
if len(files) > 1000:
    sys.exit(f'{len(files)} files: more than the installed Updater app can move (1024); pack some together')
out = tempfile.mkdtemp()
pack(out + '/update-full.zip', files)
if not os.path.exists(updater_vpk):
    sys.exit('the build made no updater VPK')
up = [vpk, updater_vpk, out + '/update-full.zip', out + '/manifest.txt']
open(out + '/manifest.txt', 'w').write(''.join(line(p) for p in sorted(files)))
# A Vita can be many releases behind: it asks for update-from-<its own build>.zip, so there's a delta for every old release that still has its
# manifest, not the last few: one that skipped a couple of weeks was sent the whole game, 615 MB over its Wi-Fi, for 3 MB of changes (the art
# hardly moves; the program does). Only when it's small: past a quarter of the whole, the whole is what it takes. Most are the same
# files, packed once
import concurrent.futures
SMALL = 60 * 1048576
listed = subprocess.run(['gh', 'release', 'list', '--limit', '100', '--exclude-drafts', '--json', 'tagName', '-q',
                         '[.[].tagName | select(test("^v[0-9]+$"))] | .[]'], capture_output=True, text=True).stdout.split()
tags = sorted({t for t in listed if int(t[1:]) < n}, key=lambda t: -int(t[1:]))[:80]
def manifest_of(t):
    d = tempfile.mkdtemp()
    for attempt in range(2):
        if subprocess.run(['gh', 'release', 'download', t, '-p', 'manifest.txt', '-D', d, '--clobber'],
                          capture_output=True, text=True).returncode == 0 and os.path.exists(d + '/manifest.txt'):
            had = {}
            for l in open(d + '/manifest.txt'):
                s, c, p = l.rstrip('\n').split(' ', 2); had[p] = (int(s), int(c, 16))
            return had
    return None
with concurrent.futures.ThreadPoolExecutor(8) as pool:
    manifests = list(pool.map(manifest_of, tags))
packed, older = {}, []             # (older: past the last eight, sent after the release is out)
for last, had in zip(tags, manifests):
    if had is None:
        continue
    changed = tuple(sorted(p for p in files if had.get(p) != files[p]))
    size = sum(files[p][0] for p in changed)
    print(f'{len(changed)} of {len(files)} files changed since {last}, {size / 1048576:.1f} MB')
    if not changed or size > SMALL:
        continue
    path = f'{out}/update-from-{last[1:]}.zip'
    if changed in packed:
        shutil.copyfile(packed[changed], path)
    else:
        pack(path, changed); packed[changed] = path
    (up if int(last[1:]) >= n - 9 else older).append(path)
for p in up:
    print('%8.1f MB %s' % (os.path.getsize(p) / 1048576, os.path.basename(p)))
if a.dry:
    sys.exit(print('dry run: nothing uploaded', tag))
notes = a.notes or run('git', 'log', '-1', '--format=%s')
# GitHub has refused this now and then (HTTP 403 "Resource not accessible by integration", everything else done): the
# release made empty first, the files then, with a retry each; a half-made release is cleared before the next try
import time
head = run('git', 'rev-parse', 'HEAD')
for attempt in range(4):
    made = subprocess.run(['gh', 'release', 'create', tag, '--target', head, '--title', f'Stage Dive build {n}', '--notes', notes, '--latest'],
                          capture_output=True, text=True)
    if made.returncode == 0:
        up_ok = subprocess.run(['gh', 'release', 'upload', tag, '--clobber', *up], capture_output=True, text=True)
        if up_ok.returncode == 0:
            break
        print('upload failed:', up_ok.stderr.strip())
    else:
        print('create failed:', made.stderr.strip())
    subprocess.run(['gh', 'release', 'delete', tag, '--yes', '--cleanup-tag'], capture_output=True)
    time.sleep(30 * (attempt + 1))
else:
    sys.exit('the release could not be made')
print('released', tag)
# the older ones' small updates a few at a time (GitHub takes 80 new files a minute); one that doesn't go up costs that Vita the whole
# download, never the release
for k in range(0, len(older), 10):
    sent = subprocess.run(['gh', 'release', 'upload', tag, '--clobber', *older[k:k + 10]], capture_output=True, text=True)
    if sent.returncode:
        print('older small updates not sent:', sent.stderr.strip()[-400:])
    time.sleep(12)
print(len(older), 'older small updates')

# Every device updates from its own channel on the public repo: the Vita from this release (mirrored), the PC from
# the "linux"/"windows" pre-releases, the phone from "android". A host with the toolchains makes them all here, so a
# release is one command; GitHub Actions runs them in their own workflows instead (release.yml passes --no-devices).
if not a.no_devices and not os.environ.get('GITHUB_ACTIONS'):
    steps = [
        ('the public Vita release (all devices update from davirazuk/ghvita)', [sys.executable, 'tools/release_public.py', tag]),
        ('the Linux AppImage', ['bash', 'tools/release_linux.sh']),
        ('the Windows zip', ['bash', 'tools/release_windows.sh']),
        ('the phone APK', ['bash', 'tools/release_android.sh']),
    ]
    denv = dict(os.environ, GHV_BUILD=str(n))
    failed = []
    for what, cmd in steps:
        if not os.path.exists(cmd[1]):
            print('skip', what + ':', cmd[1], 'is missing')
            continue
        print('\n===', what, '===', flush=True)
        if subprocess.run(cmd, env=denv).returncode:
            failed.append(what)
    if failed:
        sys.exit('released ' + tag + ', but these did not publish: ' + ', '.join(failed))
    print('released', tag, 'for every device')
