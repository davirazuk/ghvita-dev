#!/usr/bin/env python3
# A release on the private davirazuk/ghvita-dev mirrored on the public davirazuk/ghvita, where devices update
# from without a token: every zip and VPK rewritten without the loose assets/disc/ (disc_bake.bin carries the same
# band, venues and art packed, unpacked on the first run) or the private repository's token. A download then plays
# on a fresh machine with nothing imported from a disc.
# Usage: tools/release_public.py [vN]   (default: the dev repo's latest)
# PUB_TOKEN (a token that can write to davirazuk/ghvita) is used when set; otherwise gh's own login is.
import os, subprocess, sys, tempfile, time, zipfile
PRIV, PUB = 'davirazuk/ghvita-dev', 'davirazuk/ghvita'
env = dict(os.environ)
if os.environ.get('PUB_TOKEN'):
    env['GH_TOKEN'] = os.environ['PUB_TOKEN']      # (a job's own GH_TOKEN wins over a gh auth login)
def gh(*a, **k):
    # three tries (12-05: v849's download failed once, and what gh said was lost): gh's own words shown if all fail
    for n in range(3):
        r = subprocess.run(['gh', *a], env=env, capture_output=True, text=True, **k)
        if r.returncode == 0:
            return r.stdout
        print('gh %s: try %d failed: %s' % (a[0] if a else '', n + 1, (r.stderr or r.stdout).strip()[-800:]), file=sys.stderr)
        subprocess.run(['df', '-h', tempfile.gettempdir()])
    raise SystemExit('gh %s failed' % ' '.join(a[:2]))
tag = sys.argv[1] if len(sys.argv) > 1 else gh('release', 'view', '-R', PRIV, '--json', 'tagName', '-q', '.tagName').strip()
src, dst = tempfile.mkdtemp(), tempfile.mkdtemp()
gh('release', 'download', tag, '-R', PRIV, '-D', src, '--clobber')
# what never goes public: the loose assets/disc/ folder (disc_bake.bin packs it and is unpacked on the first run,
# so shipping both would double the download) and the repository's token. disc_bake.bin itself MUST ship: without
# it a fresh machine has no band, venues or highways until the player imports their own disc.
NOT_PUBLIC = ('assets/disc/',)   # (assets/raw/ is the game's textures: it ships)
def keep(name):
    n = name.replace('\\', '/')
    return not (n.endswith('update_token') or any(n.startswith(d) or ('/' + d) in n for d in NOT_PUBLIC))
out = []
for f in sorted(os.listdir(src)):
    p, q = os.path.join(src, f), os.path.join(dst, f)
    if f.endswith(('.zip', '.vpk')):
        with zipfile.ZipFile(p) as zi, zipfile.ZipFile(q, 'w', zipfile.ZIP_DEFLATED) as zo:
            for it in zi.infolist():
                if not keep(it.filename):
                    continue
                data = zi.read(it)
                if it.filename == 'manifest.txt':
                    data = ''.join(l for l in data.decode().splitlines(True) if keep(l.rstrip('\n').split(' ', 2)[-1])).encode()
                zo.writestr(it, data)
    elif f == 'manifest.txt':
        open(q, 'w').write(''.join(l for l in open(p) if keep(l.rstrip('\n').split(' ', 2)[-1])))
    else:
        continue
    out.append(q)
notes = gh('release', 'view', tag, '-R', PRIV, '--json', 'body', '-q', '.body')
subprocess.run(['gh', 'release', 'delete', tag, '-R', PUB, '--yes'], capture_output=True)
# the small updates of builds past the last eight go up after the release is out, a few at a time (GitHub takes 80 new files a minute)
def build_of(q):
    f = os.path.basename(q)
    return int(f[12:-4]) if f.startswith('update-from-') and f[12:-4].isdigit() else None
older = sorted((q for q in out if build_of(q) is not None and build_of(q) < int(tag[1:]) - 9), key=build_of, reverse=True)
gh('release', 'create', tag, '-R', PUB, '--title', f'Stage Dive build {tag[1:]}', '--notes', notes or tag, '--latest',
   *(q for q in out if q not in older))
for k in range(0, len(older), 10):
    sent = subprocess.run(['gh', 'release', 'upload', tag, '-R', PUB, '--clobber', *older[k:k + 10]], env=env, capture_output=True, text=True)
    if sent.returncode:
        print('older small updates not sent:', sent.stderr.strip()[-400:], file=sys.stderr)
    time.sleep(12)
for q in out:
    print('%8.1f MB %s' % (os.path.getsize(q) / 1048576, os.path.basename(q)))
print('public', tag)
