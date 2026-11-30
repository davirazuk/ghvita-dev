#!/usr/bin/env python3
# A release on the private davirazuk/ghvita-dev mirrored on the public davirazuk/ghvita, where devices update
# from without a token: every zip and VPK rewritten without World Tour's data (disc_bake.bin, assets/disc/: a device
# imports those from the player's own disc) or the private repository's token.
# Usage: tools/release_public.py [vN]   (default: the dev repo's latest)
# PUB_TOKEN (a token that can write to davirazuk/ghvita) is used when set; otherwise gh's own login is.
import os, subprocess, sys, tempfile, zipfile
PRIV, PUB = 'davirazuk/ghvita-dev', 'davirazuk/ghvita'
env = dict(os.environ)
if os.environ.get('PUB_TOKEN'):
    env['GH_TOKEN'] = os.environ['PUB_TOKEN']      # (a job's own GH_TOKEN wins over a gh auth login)
def gh(*a, **k): return subprocess.run(['gh', *a], env=env, check=True, capture_output=True, text=True, **k).stdout
tag = sys.argv[1] if len(sys.argv) > 1 else gh('release', 'view', '-R', PRIV, '--json', 'tagName', '-q', '.tagName').strip()
src, dst = tempfile.mkdtemp(), tempfile.mkdtemp()
gh('release', 'download', tag, '-R', PRIV, '-D', src)
# what never goes public: anything taken from Guitar Hero (World Tour's bake, the venues and band rendered from the
# disc, the magazine covers) and the private repository's token
NOT_PUBLIC = ('assets/disc/', 'assets/venue3d/', 'assets/band3d/', 'assets/band/', 'assets/venues/', 'assets/avatars/')
def keep(name):
    n = name.replace('\\', '/')
    if n.startswith('assets/hw_') and not n.startswith('assets/hw_classic'):
        return False            # (highways taken from the games)
    return not (n.endswith('disc_bake.bin') or n.endswith('update_token') or any(n.startswith(d) or ('/' + d) in n for d in NOT_PUBLIC))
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
gh('release', 'create', tag, '-R', PUB, '--title', f'GH Vita build {tag[1:]}', '--notes', notes or tag, '--latest', *out)
for q in out:
    print('%8.1f MB %s' % (os.path.getsize(q) / 1048576, os.path.basename(q)))
print('public', tag)
