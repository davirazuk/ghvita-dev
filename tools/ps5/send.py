#!/usr/bin/env python3
"""A title (tools/ps5/build.py title) onto a PS5 of one's own, over FTP: into /data/homebrew/, where ShadowMountPlus finds it. The game closed first.

  send.py HOST look                         what's there: nothing's changed
  send.py HOST check build/ps5/PPSA99477    is every file of it there as it is here (after a console went off by itself)
  send.py HOST app build/ps5/PPSA99477      the files that aren't there yet or are another size, and always the program and its name, those last, each under another name till it's whole; then read back
  send.py HOST songs DIR [HOW MANY]         song folders into its data/songs: what isn't there yet, and the rest of any that was cut off
  send.py HOST add DIR                      what's in DIR put into its data/ where it isn't yet: moves/, and songs/<a song>/<a file> for the songs that are there
  send.py HOST mine DIR                     a player's own from another computer's data folder (~/GHVita): scores, players, career, ghosts, replays, settings; only what isn't there yet. Not what's that
                                            computer's own: its sound's and picture's delay, its frame rate, its keyboard and controllers
  send.py HOST see OUT.ppm                  a picture of what's on its screen, while the game's running
  send.py HOST drive [/mnt/ext0]            makes the game's own folder on an external drive: with it there, the songs downloaded in the game go on that drive (Options > Library)
  send.py HOST list                         tells it again what's in its data folders (songs and mine do that themselves)
app, songs, mine and check do nothing while any game is open there (--anyway: they do; the title itself has to be closed all the same).
Port 2121 (GHV_FTP_PORT). What the game keeps there itself (data/) is never touched by `app`, and nothing's ever deleted."""
import ftplib, hashlib, io, os, queue, re, sys, tempfile, threading, time

ROOT = os.environ.get('GHV_PS5_ROOT', '/data/homebrew/PPSA99477')         # (GHV_PS5_ROOT: the folder somewhere the console doesn't take titles from, to be put right there and moved in after)
LAST = ('sce_module/libc.prx', 'eboot.bin', 'sce_sys/param.json')


def connect(host):
    f = ftplib.FTP()
    f.connect(host, int(os.environ.get('GHV_FTP_PORT', 2121)), timeout=30)
    f.login()
    f.voidcmd('TYPE I')
    return f


def listing(f, d):
    """name -> (is it a folder, its size); nothing: it isn't there"""
    rows = []
    try:
        f.cwd(d)
        f.retrlines('LIST', rows.append)
    except ftplib.all_errors:
        return {}
    out = {}
    for r in rows:
        p = r.split(None, 8)
        if len(p) == 9 and p[8] not in ('.', '..'):
            out[p[8]] = (p[0][0] == 'd', int(p[4]) if p[4].isdigit() else 0)
    return out


def tree(f, d, rel=''):
    out = {}
    for n, (folder, size) in listing(f, d + ('/' + rel if rel else '')).items():
        r = rel + '/' + n if rel else n
        if folder:
            if r != 'data':
                out.update(tree(f, d, r))
        else:
            out[r] = size
    return out


def put_all(host, jobs, base, hands=3):
    """(where it is here, its name there) each, a few at a time. A file counts as sent when the console has said so, nothing else does"""
    q, why, done, sent, t = queue.Queue(), {}, set(), [0], time.time()
    made, lock = set(), threading.Lock()
    for j in jobs:
        q.put(j)

    def folder(f, d):
        with lock:
            if d in made or d in ('', '/', '/data', '/data/homebrew'):
                return
        folder(f, os.path.dirname(d))
        try:
            f.mkd(d)
        except ftplib.error_perm:
            pass                        # (it's there)
        with lock:
            made.add(d)

    def hand():
        f = None
        while True:
            try:
                here, there = q.get_nowait()
            except queue.Empty:
                break
            to = base + '/' + there
            for go in range(5):         # (a console that dozes off or loses its Wi-Fi for a moment)
                try:
                    f = f or connect(host)
                    folder(f, os.path.dirname(to))
                    part = os.path.dirname(to) + '/.' + os.path.basename(to) + '.up'
                    with open(here, 'rb') as b:
                        f.storbinary('STOR ' + part, b, 1 << 18)
                    try:
                        f.rename(part, to)
                    except ftplib.error_perm:
                        f.delete(to)
                        f.rename(part, to)
                    with lock:
                        done.add(there)
                        sent[0] += os.path.getsize(here)
                    break
                except ftplib.all_errors as e:
                    why[there] = str(e) or type(e).__name__
                    try:
                        f and f.close()
                    except OSError:
                        pass
                    f = None
                    time.sleep((0.5, 2, 5, 10, 0)[go])
        if f:
            f.close()

    hs = [threading.Thread(target=hand) for _ in range(min(hands, max(1, len(jobs))))]
    [h.start() for h in hs], [h.join() for h in hs]
    s, bad = time.time() - t, [r for _, r in jobs if r not in done]
    print('%d files, %.0f MB in %.0f s (%.1f MB/s)%s' % (len(done), sent[0] / 1048576, s, sent[0] / 1048576 / max(s, 0.1),
                                                          '; %d NOT SENT: ' % len(bad) + '; '.join('%s (%s)' % (r, why.get(r, 'never tried')) for r in bad[:5]) if bad else ''))
    return not bad


def closed(f):
    """the title isn't open: its sandbox is gone. A program changed under a console that has it open can take the whole console down (2026-12-25: it did, or something in the same minute). What can't be told counts as open"""
    rows = []
    try:
        f.cwd('/mnt/sandbox')
        f.retrlines('LIST', rows.append)
    except ftplib.all_errors:
        return False
    here = [r.split(None, 8)[-1] for r in rows if len(r.split(None, 8)) == 9 and r.split(None, 8)[-1].startswith(os.path.basename(ROOT) + '_')]
    if '--they-closed-it' in sys.argv:
        # (the player says it's closed and the console won't let go of the folder - 2 January 2027, one that had been looked into over FTP as it closed. Only if there's nothing at all in it)
        for name in list(here):
            inside = []
            try:
                f.retrlines('LIST /mnt/sandbox/' + name, inside.append)
            except ftplib.all_errors:
                return False
            if not [r for r in inside if r.split(None, 8)[-1] not in ('.', '..')]:
                here.remove(name)
    return not here


def others(f):
    """the games and homebrew that are open, whichever they are: nothing big is sent over somebody's game (2026-12-26: the console went off in the middle of a send)"""
    rows = []
    f.cwd('/mnt/sandbox')
    f.retrlines('LIST', rows.append)
    return sorted({r.split(None, 8)[-1] for r in rows if len(r.split(None, 8)) == 9 and re.match(r'(PPSA|CUSA|FAKE|BREW)\d+_', r.split(None, 8)[-1])})


def stage_blockers(entries):
    # This Padrino listing persisted after closing the store. Only the
    # Stage Dive installer may discount this exact set of three directories.
    padrino = {'PPSA99059_000', 'PPSA99059_001', 'PPSA99059_002'}
    if ROOT == '/data/homebrew/PPSA99477' and padrino.issubset(entries):
        return [entry for entry in entries if entry not in padrino]
    return entries


def stop_if_busy(entries):
    if not entries:
        return
    names = {'PPSA99059': 'Padrino Store', 'PPSA99477': 'Stage Dive'}
    titles = sorted({entry.split('_', 1)[0] for entry in entries})
    print('O PS5 ainda lista: ' + ', '.join(names.get(t, t) for t in titles), flush=True)
    print('Selecione cada aplicativo no PS5 e use Options → Fechar aplicativo ou Fechar jogo. Nada enviado.', flush=True)
    sys.exit(75)


def fetch(f, path, most=None):
    """what's in a file there; None: it isn't there"""
    b = io.BytesIO()
    try:
        f.retrbinary('RETR ' + path, b.write, 1 << 18)
    except ftplib.error_perm:
        return None
    return b.getvalue()


def sums(folder):
    """each file's own mark, by its name in the folder"""
    out = {}
    for d, _, fs in os.walk(folder):
        for n in fs:
            p, h = os.path.join(d, n), hashlib.sha256()
            with open(p, 'rb') as b:
                for c in iter(lambda: b.read(1 << 20), b''):
                    h.update(c)
            out[os.path.relpath(p, folder).replace(os.sep, '/')] = h.hexdigest()
    return out


def front(host, app):
    """the home screen's own copies of the title's pictures (made as it's added, and never looked at again): the new ones over them"""
    f, at = connect(host), '/user/appmeta/' + os.path.basename(ROOT)
    have, jobs = listing(f, at), []
    for n in ('icon0.png', 'pic0.dds', 'pic1.dds'):
        p = os.path.join(app, 'sce_sys', n)
        if n in have and os.path.exists(p) and fetch(f, at + '/' + n) != open(p, 'rb').read():
            jobs.append((p, n))
    f.close()
    ok = put_all(host, jobs, at, hands=1) if jobs else True
    if have:
        print('the home screen\'s pictures: ' + (('new: ' + ', '.join(n for _, n in jobs) if ok else 'NOT ALL PUT THERE') if jobs else 'the newest already'))
    return ok


def tell(host):
    """data/.tree: what's in data's folders, for a game its console won't let look for itself (title.c's by_list)"""
    f = connect(host)
    t = sorted((r for r in tree(f, ROOT + '/data') if not r.startswith(('tmp/', '.', 'update/')) and not r.endswith('.up')), key=lambda r: r.encode('utf-8', 'surrogateescape'))
    f = connect(host)
    f.storbinary('STOR %s/data/.tree' % ROOT, io.BytesIO(''.join(r + '\n' for r in t).encode('utf-8', 'surrogateescape')))
    print('its list has %d files' % len(t))


MINE = ('achievements.txt', 'arcade.txt', 'avatar.jpg', 'career.txt', 'daily.txt', 'players.txt', 'run.txt', 'runs.txt', 'scores.txt', 'settings.txt', 'tour.txt', 'avatars', 'ghosts', 'players', 'replays')
NOT_MINE = ('offset_ms', 'video_ms', 'hw_latency', 'frame_rate', 'fps_cap', 'vsync', 'render_scale', 'last_song', 'key_')


def mine(src, tmp):
    """(where it is here, its name there) of everything that's the player's; settings without the lines that are this computer's, in tmp"""
    jobs = []
    for top in MINE:
        at = os.path.join(src, top)
        for d, _, fs in os.walk(at) if os.path.isdir(at) else [(src, (), [top] if os.path.isfile(at) else [])]:
            for n in fs:
                p = os.path.join(d, n)
                r = os.path.relpath(p, src).replace(os.sep, '/')
                if os.path.islink(p) or not os.path.isfile(p):
                    continue
                if n == 'settings.txt':
                    q = os.path.join(tmp, r.replace('/', '_'))
                    with open(p, encoding='utf-8', errors='surrogateescape') as i, open(q, 'w', encoding='utf-8', errors='surrogateescape') as o:
                        o.writelines(l for l in i if not l.split('=')[0].strip().startswith(NOT_MINE))
                    p = q
                jobs.append((p, 'data/' + r))
    return jobs


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    host, what, a = sys.argv[1], sys.argv[2], sys.argv[3:]
    if what in ('check', 'app', 'songs', 'mine', 'see', 'add') and not a:
        sys.exit('%s what? (see: send.py)' % what)
    f = connect(host)
    if what in ('app', 'songs', 'mine', 'check', 'add') and '--anyway' not in sys.argv:
        up = others(f)
        if what == 'add' or what in ('app', 'check') and os.path.basename(os.path.normpath(a[0])) == 'PPSA99477':
            up = stage_blockers(up)
        if up:
            sys.exit('%s is open there: close it first (or --anyway). Nothing was sent' % ', '.join(up))
    a = [x for x in a if x not in ('--anyway', '--they-closed-it')]
    if what == 'mine':
        with tempfile.TemporaryDirectory() as tmp:
            all_, folders = mine(a[0], tmp), {}
            for _, r in all_:
                d = os.path.dirname(r)
                if d not in folders:
                    folders[d] = listing(f, ROOT + '/' + d)
            jobs = [(p, r) for p, r in all_ if os.path.basename(r) not in folders[os.path.dirname(r)]]
            print('%d files, %d of them there already (left as they are)' % (len(all_), len(all_) - len(jobs)))
            ok = put_all(host, jobs, ROOT)
        tell(host)
        sys.exit(0 if ok else 1)
    elif what == 'drive':
        # (the top of a drive is the system's: a title can't make a folder there itself)
        at = (a[0] if a else '/mnt/ext0').rstrip('/')
        try:
            f.cwd(at)
        except ftplib.all_errors:
            sys.exit('no drive at %s' % at)
        for d in (at + '/StageDive', at + '/StageDive/songs'):
            try:
                f.mkd(d)
            except ftplib.error_perm:
                pass                    # (it's there)
            f.sendcmd('SITE CHMOD 0777 ' + d)
        print('%s/StageDive/songs: new songs go there from the game\'s next start on' % at)
    elif what == 'list':
        tell(host)
    elif what == 'see':
        # (the game answers within a second, if it's running)
        try:
            f.delete(ROOT + '/data/look.ppm')
        except ftplib.all_errors:
            pass
        f.storbinary('STOR %s/data/look' % ROOT, io.BytesIO(b'?'))
        for _ in range(20):
            time.sleep(0.5)
            if 'look.ppm' in listing(f, ROOT + '/data'):
                with open(a[0], 'wb') as o:
                    f.retrbinary('RETR %s/data/look.ppm' % ROOT, o.write, 1 << 18)
                f.delete(ROOT + '/data/look.ppm')
                print('%s: %.1f MB' % (a[0], os.path.getsize(a[0]) / 1048576))
                return
        if 'look' in listing(f, ROOT + '/data'):
            f.delete(ROOT + '/data/look')
        sys.exit('it isn\'t running')
    elif what == 'look':
        print('in /data/homebrew:', ', '.join(sorted(listing(f, '/data/homebrew'))) or 'nothing')
        t = tree(f, ROOT)
        print('%s: %d files, %.0f MB; %d songs' % (ROOT, len(t), sum(t.values()) / 1048576, len(listing(f, ROOT + '/data/songs'))))
    elif what == 'check':
        # (after a console went off by itself: every file of the title read back and held against the one here)
        bad, n = [], 0
        for d, _, fs in os.walk(a[0]):
            for x in fs:
                p, h, m = os.path.join(d, x), hashlib.sha256(), hashlib.sha256()
                r = os.path.relpath(p, a[0]).replace(os.sep, '/')
                try:
                    f.retrbinary('RETR %s/%s' % (ROOT, r), h.update, 1 << 18)
                except ftplib.error_perm:
                    bad.append(r + ' (missing)')
                    continue
                with open(p, 'rb') as b:
                    for c in iter(lambda: b.read(1 << 20), b''):
                        m.update(c)
                n += 1
                if h.digest() != m.digest():
                    bad.append(r)
        print('%d files read back, %d not as they are here%s' % (n, len(bad), ': ' + ', '.join(bad[:12]) if bad else ''))
        sys.exit(1 if bad else 0)
    elif what == 'app':
        if not closed(f):
            sys.exit('the game is open there (or it can\'t be told): close it first. Nothing was sent')
        # (what's in them, not how big they are: a picture drawn anew as large as the old one was taken for it, and 1303's title had 1301's logo. .sums, there, has the marks of what was sent; what it doesn't
        # speak of is read back)
        there, jobs, last, mine_, doubt = tree(f, ROOT), [], [], sums(a[0]), []
        told = dict(reversed(l.split(' ', 1)) for l in (fetch(f, ROOT + '/.sums') or b'').decode('utf-8', 'surrogateescape').splitlines() if ' ' in l)
        for r, mark in mine_.items():
            p = os.path.join(a[0], r)
            if r in LAST:
                last.append((p, r))
            elif there.get(r) != os.path.getsize(p) or told.get(r, mark) != mark:
                jobs.append((p, r))
            elif r not in told:
                doubt.append((p, r))
        if doubt:
            print('reading back %d files, %.0f MB, that nothing says are the same' % (len(doubt), sum(os.path.getsize(p) for p, _ in doubt) / 1048576), flush=True)
            jobs += [(p, r) for p, r in doubt if hashlib.sha256(fetch(f, ROOT + '/' + r) or b'').hexdigest() != mine_[r]]
            f.close()
            f = connect(host)
            if not closed(f):
                sys.exit('the game was opened meanwhile: nothing was sent. Close it and do this again')
        if not any(r == 'eboot.bin' for _, r in last):
            sys.exit('%s isn\'t a title: there\'s no program in it' % a[0])
        print('%d of its files are there already; %d to send' % (len(there), len(jobs) + len(last)))
        if '.sums' in listing(f, ROOT):
            f.delete(ROOT + '/.sums')   # (till it's all there: cut off, the next time reads it back)
        ok = put_all(host, jobs, ROOT)
        # (looked at again: the program itself goes in only if nobody opened the game while the rest went over)
        if not closed(connect(host)):
            sys.exit('the game was opened meanwhile: its program was left as it was. Close it and do this again')
        ok = ok and all(put_all(host, [j], ROOT) for j in sorted(last, key=lambda j: LAST.index(j[1])))
        for p, r in last:               # (read back: the same to the byte)
            b = io.BytesIO()
            f = connect(host)
            f.retrbinary('RETR %s/%s' % (ROOT, r), b.write, 1 << 18)
            same = hashlib.sha256(b.getvalue()).digest() == hashlib.sha256(open(p, 'rb').read()).digest()
            print('%s: %s' % (r, 'as it is here' if same else 'NOT THE SAME'))
            ok = ok and same
        now = tree(connect(host), ROOT)
        short = [r for d, _, fs in os.walk(a[0]) for r in (os.path.relpath(os.path.join(d, n), a[0]) for n in fs) if now.get(r) != os.path.getsize(os.path.join(a[0], r))]
        print('all of it is there' if ok and not short else 'NOT ALL THERE: ' + ', '.join(short[:6]))
        if ok and not short:
            connect(host).storbinary('STOR ' + ROOT + '/.sums', io.BytesIO(''.join('%s %s\n' % (m, r) for r, m in sorted(mine_.items())).encode('utf-8', 'surrogateescape')))
            ok = front(host, a[0])
        sys.exit(0 if ok and not short else 1)
    elif what == 'add':
        # (a file of a song that isn't there would leave a folder with no song in it: not sent)
        have, jobs, gone, seen = listing(f, ROOT + '/data/songs'), [], set(), {}
        for d, _, fs in os.walk(a[0]):
            for n in fs:
                r = os.path.relpath(os.path.join(d, n), a[0]).replace(os.sep, '/')
                if r.startswith('songs/') and r.split('/')[1] not in have:
                    gone.add(r.split('/')[1])
                    continue
                q = ROOT + '/data/' + os.path.dirname(r)
                if q not in seen:
                    seen[q] = listing(f, q)
                if n not in seen[q]:
                    jobs.append((os.path.join(d, n), 'data/' + r))
        print('%d files to send%s' % (len(jobs), '; %d songs aren\'t there: %s' % (len(gone), ', '.join(sorted(gone)[:3])) if gone else ''))
        ok = not jobs or put_all(host, jobs, ROOT)
        if jobs:
            tell(host)
        print('all of it is there' if ok else 'NOT ALL THERE')
        sys.exit(0 if ok else 1)
    elif what == 'songs':
        # (a song that's there with a file missing is one that was cut off: the rest of it is sent)
        have, jobs, n, part = listing(f, ROOT + '/data/songs'), [], 0, 0
        for s in sorted(os.listdir(a[0])):
            d = os.path.join(a[0], s)
            if not os.path.isdir(d) or (len(a) > 1 and s not in have and n >= int(a[1])):
                continue
            want = {os.path.relpath(os.path.join(q, x), a[0]).replace(os.sep, '/'): os.path.join(q, x) for q, _, fs in os.walk(d) for x in fs}
            if s in have:
                there = {}
                for q in {os.path.dirname(r) for r in want}:
                    there.update((q + '/' + x, 1) for x in listing(f, ROOT + '/data/songs/' + q))
                want = {r: w for r, w in want.items() if r not in there}
                part += bool(want)
            else:
                n += 1
            jobs += [(w, 'data/songs/' + r) for r, w in want.items()]
        print('%d songs are there%s; %d to send' % (len(have), ', %d of them not whole' % part if part else '', n))
        ok = not jobs or put_all(host, jobs, ROOT)
        tell(host)
        sys.exit(0 if ok else 1)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
