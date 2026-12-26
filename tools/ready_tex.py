#!/usr/bin/env python3
"""What a Vita would make ready for itself, made with the build: assets/ready_tex.bin (read in place by src/bakefs.c, `ready`), and ready_tex.txt, which says which one goes with this bake.

  ready_tex.py make [OUT]               into OUT (assets/ready_tex.bin), unless what's there is made from the same things. This tree's game is built and run twice, hidden: every rocker and every
                                        venue loaded once, which leaves their pictures as a Vita's GPU takes them, and once more with those packed, to note what each one's loading reads.
                                        tools/release.py does it before a release
  ready_tex.py is OUT                   is OUT made from what's here? (exit 0: yes)
  ready_tex.py list OUT                 what's in it
  ready_tex.py loose OUT DIR            its pictures as the files the game keeps in <data>/tmp/texcache2

A Vita made each picture itself the first time it came up: 39 of the 42 seconds its first song took to load. What isn't in it (a rocker in colours of the player's own) is still made there, once.
The file: src/bakefs.c has it. (tests: READY_ASSETS another assets folder, READY_BUILD the build's)"""
import glob, hashlib, os, shutil, struct, subprocess, sys, tempfile, time, zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS = (os.environ.get('READY_ASSETS') or os.path.join(ROOT, 'assets')).rstrip('/')
OUT = os.path.join(ASSETS, 'ready_tex.bin')
PACKS = ('disc_bake.bin', 'disc_bake2.bin')
FROM = PACKS + ('hwfx_s.png',)
VER = b'4'          # (another when src/gfx.c's dxt_level, half_size, keep_coverage or the loading's flags change what comes out, or this file's format does)
HEAD, ENT, LIST, IDS = 64, 28, 0x5453494c, 0x53444950


def stamp():
    h = hashlib.sha1(b'ready ' + VER)
    for p in FROM:
        p = os.path.join(ASSETS, p)
        if os.path.exists(p):
            with open(p, 'rb') as f:
                for b in iter(lambda: f.read(1 << 20), b''):
                    h.update(b)
    return h.digest()[:16]


def bake():
    """the bake's two packs' sizes and counts, as src/bakefs.c's idx_key has them"""
    k = b''
    for p in PACKS:
        try:
            with open(os.path.join(ASSETS, p), 'rb') as f:
                h = f.read(12)
            k += struct.pack('<I', os.path.getsize(os.path.join(ASSETS, p))) + (h[8:12] if len(h) == 12 else bytes(4))
        except OSError:
            k += bytes(8)
    return k


def fits(out):
    try:
        with open(out, 'rb') as f:
            h = f.read(HEAD)
        return len(h) == HEAD and h[:8] == b'GHVRDY02' and struct.unpack('<I', h[12:16])[0] == os.path.getsize(out) and h[16:32] == stamp()
    except OSError:
        return False


def packed(things):
    """each one packed by tools/rawpack.c, a few packers side by side"""
    with tempfile.TemporaryDirectory() as t:
        tool = os.path.join(t, 'rawpack')
        subprocess.run(['cc', '-O2', '-o', tool, os.path.join(ROOT, 'tools', 'rawpack.c')], check=True)
        many = min(8, os.cpu_count() or 1)

        def some(k):
            mine = things[k::many]
            r = subprocess.run([tool, '-'], input=b''.join(struct.pack('<I', len(b)) + b for b in mine), stdout=subprocess.PIPE, check=True).stdout
            at, got = 0, []
            for _ in mine:
                n = struct.unpack('<I', r[at:at + 4])[0]
                got.append(r[at + 4:at + 4 + n])
                at += 4 + n
            assert at == len(r)
            return got

        out = [None] * len(things)
        with ThreadPoolExecutor(many) as pool:
            for k, got in enumerate(pool.map(some, range(many))):
                out[k::many] = got
    return out


def pictures(folder):
    ent = []
    for p in glob.glob(os.path.join(folder, '*.gtc')):
        k = [int(x, 16) for x in os.path.basename(p)[:-4].split('_')]
        with open(p, 'rb') as f:
            b = f.read()
        assert len(k) == 4 and b[:4] == b'GTC1', p
        ent.append((k, b))
    ent.sort(key=lambda e: e[0])
    assert len(ent) > 1000, 'only %d pictures' % len(ent)
    return ent


def named(what, name, b):
    return [zlib.crc32(name.encode()), len(name), what, 0], b


def ids(folder):
    """what each venue's pictures are (src/band3d.c vpics_open): or all of its picture file is read to know"""
    ent = []
    for p in sorted(glob.glob(os.path.join(folder, '*.ids'))):
        with open(p, 'rb') as f:
            b = f.read()
        assert b[:4] == b'PIDS', p
        ent.append(named(IDS, os.path.basename(p), b))
    assert len(ent) > 10, 'only %d venues\' ids' % len(ent)
    return ent


def lists(folder):
    """what each loading read (src/bakefs.c wants_save): the packs' stretches; not the loose files, which are where they are on this machine"""
    ent = []
    for p in sorted(glob.glob(os.path.join(folder, '[rv]_*'))):
        with open(p, 'rb') as f:
            b = f.read()
        assert b[:8] == b'GHVAHD03', p
        at, keep = 28, []
        for _ in range(struct.unpack('<I', b[24:28])[0]):
            nl = struct.unpack('<H', b[at + 9:at + 11])[0]
            if not nl:
                keep.append(b[at:at + 11])
            at += 11 + nl
        if keep:
            ent.append(named(LIST, os.path.basename(p), struct.pack('<I', len(keep)) + b''.join(keep)))
    return ent


def write(out, pics, small, notes):
    """the pictures first, in the same places with the lists and without: the lists say where they are"""
    data, index, at = [], [], HEAD
    for (k, b), s in list(zip(pics, small)) + [((k, b), b) for k, b in notes]:
        index.append((k, struct.pack('<7I', *k, at, len(s), len(b))))
        data.append(s)
        at += len(s)
    idx = b''.join(e for _, e in sorted(index, key=lambda e: e[0]))
    with open(out + '.part', 'wb') as o:
        o.write(b'GHVRDY02' + struct.pack('<II', len(index), at + len(idx)) + stamp() + struct.pack('<II', at, zlib.crc32(idx)) + bake() + bytes(8))
        for s in data:
            o.write(s)
        o.write(idx)
    os.replace(out + '.part', out)


def make(out):
    with open(os.path.join(os.path.dirname(os.path.abspath(out)), 'ready_tex.txt'), 'w') as f:
        f.write(stamp().hex() + '\n')
    if fits(out):
        print('ready_tex: made from this bake already')
        return
    t = time.time()
    build = os.environ.get('READY_BUILD') or os.path.join(ROOT, 'build-ready')
    subprocess.run(['cmake', '-S', ROOT, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DGHV_BAKEFS_TEST=ON'], check=True, stdout=subprocess.DEVNULL)
    r = subprocess.run(['ninja', '-C', build, 'ghvita'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit('ready_tex: the game wouldn\'t build:\n' + r.stdout[-4000:])
    data = tempfile.mkdtemp(prefix='ready')

    def run(which, **more):
        env = dict(os.environ, GHV_READYTEX=str(which), GHV_BAKEFS='1', GHV_TEXCACHE='1', GHV_DATA=data + '/', GHV_ASSETS=ASSETS + '/', GHV_NODISCFIND='1', GHV_FIXED='1', GHV_HIDDEN='1',
                   SDL_AUDIODRIVER='dummy', **more)
        r = subprocess.run([os.path.join(build, 'ghvita')], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace', timeout=1500)
        said = [l for l in r.stdout.splitlines() if l.startswith('ready: ')]
        print(' / '.join(said), '(%d s)' % (time.time() - t), flush=True)
        if len(said) < 2 or 'NOT' in said[1] or r.returncode:
            sys.exit('ready_tex: the game didn\'t get to the end of it (exit %s):\n%s' % (r.returncode, r.stdout[-3000:]))

    try:
        # (nothing of ours there already: every one's to be made)
        run(1, GHV_READYPACK='/nowhere')
        pics = pictures(os.path.join(data, 'tmp', 'texcache2'))
        known = ids(os.path.join(data, 'tmp', 'texcache2'))
        small = packed([b for _, b in pics])
        first = os.path.join(data, 'first.bin')
        write(first, pics, small, known)
        shutil.rmtree(os.path.join(data, 'tmp'))
        run(2, GHV_READYPACK=first, GHV_FLATCROWD='1')
        left = glob.glob(os.path.join(data, 'tmp', 'texcache2', '*.gtc'))
        assert not left, '%d pictures were made again with the pack there: %s' % (len(left), left[:3])
        notes = lists(os.path.join(data, 'tmp', 'ahead'))
        assert len(notes) > 100, 'only %d lists' % len(notes)
        write(out, pics, small, known + notes)
    finally:
        shutil.rmtree(data, ignore_errors=True)
    print('ready_tex: %d pictures (%.1f MB, %.1f packed) and %d lists (%d KB) in %s, %d s' % (
        len(pics), sum(len(b) for _, b in pics) / 1048576, sum(map(len, small)) / 1048576, len(notes), sum(len(b) for _, b in notes) >> 10, out, time.time() - t))


def unpack(s, raw):
    if len(s) == raw:
        return s
    o, i = bytearray(), 0
    while i < len(s):
        t = s[i]; i += 1
        n = t >> 4
        while n >= 15 and s[i] == 255:
            n += 255; i += 1
        if n >= 15:
            n += s[i]; i += 1
        o += s[i:i + n]; i += n
        if i >= len(s):
            break
        off = s[i] | s[i + 1] << 8; i += 2
        n = t & 15
        while n >= 15 and s[i] == 255:
            n += 255; i += 1
        if n >= 15:
            n += s[i]; i += 1
        n += 4
        while n:
            c = o[len(o) - off:][:n]
            o += c; n -= len(c)
    assert len(o) == raw
    return bytes(o)


def entries(out):
    with open(out, 'rb') as f:
        b = f.read()
    n, at = struct.unpack('<I', b[8:12])[0], struct.unpack('<I', b[32:36])[0]
    for i in range(n):
        k = struct.unpack('<7I', b[at + i * ENT:at + (i + 1) * ENT])
        yield k[:4], b[k[4]:k[4] + k[5]], k[6]


def main():
    c, a = sys.argv[1] if len(sys.argv) > 1 else '', sys.argv[2:]
    if c == 'make':
        make(a[0] if a else OUT)
    elif c == 'is' and len(a) == 1:
        ok = fits(a[0])
        print('made from this bake' if ok else 'not made from this bake')
        sys.exit(0 if ok else 1)
    elif c == 'list' and len(a) == 1:
        for k, s, raw in entries(a[0]):
            print('%08x_%x_%x_%x %d of %d bytes%s' % (*k, len(s), raw, ', a list' if k[2] == LIST else ', a venue\'s ids' if k[2] == IDS else ''))
    elif c == 'loose' and len(a) == 2:
        os.makedirs(a[1], exist_ok=True)
        for k, s, raw in entries(a[0]):
            if k[2] not in (LIST, IDS):
                with open(os.path.join(a[1], '%08x_%x_%x_%x.gtc' % k), 'wb') as f:
                    f.write(unpack(s, raw))
    else:
        sys.exit(__doc__)


main()
