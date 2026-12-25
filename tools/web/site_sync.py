#!/usr/bin/env python3
"""Bring the browser page's game content up to a release's.

The page (davirazuk/davirazuk.github.io) was packed by hand once; the Web workflow only swaps ghvita.js/.wasm, so
its band, venues, song shows and highways fell behind every other device (2026-12-06: 1196 of the bake's files
missing, the singers and drummers from before their re-bakes, no calibration clicks). This rebuilds them from a
release's own asset tree (an extracted AppImage's usr/share/ghvita/assets: the same files the PC plays):

  tools/web/site_sync.py --assets /tmp/x/squashfs-root/usr/share/ghvita/assets --site /tmp/site

- band3d group: <assets>/disc/band3d -> pk_wtband_NNN.data
- venue3d group (every other /assets/disc/ file, and the loose files a screen opens late): <assets>/disc/* except
  band3d and songsrc (a disc song's audio: not on a public page) -> pk_wtdisc_NNN.data, plus EXTRA
- the page's router: every /assets/disc/ path and EXTRA to the venue3d group (before, only venue3d and disc/ui:
  the song shows, highways and song list were never fetched)
- what the page fetched before the game could start and only some songs or settings want (the venues' pictures, the
  drawn band, the highways: 32 of its 43 MB): into the venue3d group too, fetched when they're opened
- the packs still fetched first (fonts, HUD, sounds, menus): each file as this release has it. They were packed by hand once and
  kept: the headings' font and the Stage Tour's HUD weren't there, the title, the logo and 218 venue pictures were old ones
- old pk_wtband_* / pk_venues_* / pk_wtdisc_* files no page entry names are deleted; the cache version moves on
"""
import argparse
import glob
import json
import os
import re
import shutil
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from update_page import matching, replace_group  # noqa: E402

EXTRA = ["calib.ogg"]           # (Calibrate audio's clicks: the browser's calibration played silence)
SKIP_DISC = {"band3d", "songsrc"}
# the game itself, with and without vectors: ghvita.js (tools/web/pick.js) asks for one of them. The workflow carries ghvita.js and ghvita.wasm by name
GAME = ["ghvita_simd.js", "ghvita_simd.wasm", "ghvita_plain.js", "ghvita_plain.wasm"]
OLD_ROUTE = '(n.indexOf("/venue3d/")>=0||n.indexOf("/disc/ui/")>=0)'
NEW_ROUTE = '(n.indexOf("/assets/disc/")>=0||n.indexOf("/assets/calib.ogg")>=0)'
PICS_ROUTE = ('(n.indexOf("/assets/disc/")>=0||n.indexOf("/assets/calib.ogg")>=0||n.indexOf("/assets/venues/")>=0||n.indexOf("/assets/band/")>=0'
              '||n.indexOf("/assets/hw_")>=0)')
LAZY_ROUTE = PICS_ROUTE[:-1] + '||n.indexOf("/assets/venue_shade/")>=0)'
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
# in the core pack whatever else is in it: what the page never had, and what's read (not drawn) of the ones that come later
CORE = ["font_display.fnt", "font_display.png", "hud_st.png", "venues/venues.txt", "venues/recordstore.jpg", "band/band.txt", "band/rise.txt"]
LATER = re.compile(r"(venues/.*\.(jpg|png)|band/.*\.(png|jpg)|hw_[a-z0-9_]+\.png)$")
# whole folders of the release fetched with the venues: their baked shading
FOLDERS = ["venue_shade"]
# what the release has and a page doesn't want: other devices' versions of a file it has, what only a device with files of its own reads. Anything else at the top of
# assets/ the page hasn't goes into its core pack by itself (2026-12-25: the hits' fire was new that day, and every note hit on the page would have been a white square)
NOT_HERE = re.compile(r"(.*token.*|cacert\.pem|disc_bake2?\.bin|hwfx\.(png|txt)|calib\.ogg|raw/.*|band3d/.*|venue3d/.*)$")


def files_under(src, prefix, skip_top=()):
    out = []
    for root, dirs, names in os.walk(src):
        rel_root = os.path.relpath(root, src).replace(os.sep, "/")
        if rel_root == ".":
            dirs[:] = sorted(d for d in dirs if d not in skip_top)
        dirs.sort()
        for n in sorted(names):
            p = os.path.join(root, n)
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            rel = os.path.relpath(p, src).replace(os.sep, "/")
            out.append((prefix + rel, p))
    return out


def make_packs(files, name, out, max_bytes=2_000_000):
    packs, entries, blob, no = [], [], bytearray(), 0

    def flush():
        nonlocal entries, blob, no
        if not entries:
            return
        u = "pk_%s_%03d.data" % (name, no)
        with open(os.path.join(out, u), "wb") as f:
            f.write(blob)
        packs.append({"u": u, "f": entries})
        no += 1
        entries, blob = [], bytearray()

    for path, real in files:
        with open(real, "rb") as f:
            data = f.read()
        if entries and len(blob) + len(data) > max_bytes:
            flush()
        entries.append([path, len(blob), len(blob) + len(data)])
        blob.extend(data)
    flush()
    return packs


def write_pack(files, name, out):
    blob = bytearray()
    entries = []
    for path, real in files:
        with open(real, "rb") as f:
            data = f.read()
        entries.append([path, len(blob), len(blob) + len(data)])
        blob.extend(data)
    with open(os.path.join(out, name), "wb") as f:
        f.write(blob)
    return entries, len(blob)


def replace_pack_block(html, pack, entries, size):
    """Swap a preload block's files and size (the data file's name stays; the page's ?v bumps)."""
    at = html.find('"%s"' % pack)
    if at < 0:
        raise SystemExit("no preload block for " + pack)
    start = html.find("files:[", at)
    if start < 0:
        raise SystemExit("no files list for " + pack)
    start += len("files:")
    end = html.find("],remote_package_size:", start)
    if end < 0:
        raise SystemExit("no size for " + pack)
    num = end + len("],remote_package_size:")
    num_end = num
    while num_end < len(html) and html[num_end].isdigit():
        num_end += 1
    body = json.dumps([{"filename": e[0], "start": e[1], "end": e[2]} for e in entries], separators=(",", ":"))
    return html[:start] + body + ",remote_package_size:" + str(size) + html[num_end:]


class Release:
    """A file of this release by its name under assets/: the repository's own (this very build's), the Vita's package the workflow has just fetched
    (every device's art is in it), the asset tree given; None: none of them has it."""

    def __init__(self, assets):
        self.assets = assets
        vpk = os.path.join(os.path.dirname(assets), "vpk", "GHVita.vpk")
        self.zip = zipfile.ZipFile(vpk) if os.path.isfile(vpk) else None
        self.names = set(self.zip.namelist()) if self.zip else set()

    def get(self, rel):
        if "token" in rel:
            return None                 # (the updater's: never on a public page)
        for base in (os.path.join(ROOT, "assets"), self.assets):
            p = os.path.join(base, rel)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    return f.read()
        return self.zip.read("assets/" + rel) if "assets/" + rel in self.names else None

    def top(self):
        """the names of the files at the top of assets/"""
        have = {n[len("assets/"):] for n in self.names if n.startswith("assets/")}
        for base in (os.path.join(ROOT, "assets"), self.assets):
            have |= {n for n in os.listdir(base) if os.path.isfile(os.path.join(base, n)) and not os.path.islink(os.path.join(base, n))}
        return sorted(n for n in have if n and "/" not in n and not NOT_HERE.match(n) and not LATER.match(n))

    def all(self):
        """every name there is"""
        have = {n[len("assets/"):] for n in self.names if n.startswith("assets/") and not n.endswith("/")}
        for base in (os.path.join(ROOT, "assets"), self.assets):
            have |= {n for n, _ in files_under(base, "")}
        return have

    def later(self):
        """the names of what's fetched when it's opened"""
        have = {n[len("assets/"):] for n in self.names if n.startswith("assets/")}
        for sub in ("venues", "band"):
            for name, _ in files_under(os.path.join(self.assets, sub), sub + "/"):
                have.add(name)
        for p in glob.glob(os.path.join(self.assets, "hw_*.png")):
            have.add(os.path.basename(p))
        return sorted(n for n in have if LATER.match(n))


def preloaded(html):
    """the packs the page fetches before the game starts: name -> its files as [name, start, end]"""
    out = {}
    for m in re.finditer(r't="(pk_[a-z0-9_]+\.data)"', html):
        at = html.find("files:[", m.end())
        end = html.find("],remote_package_size:", at)
        body = html[at:end]
        out[m.group(1)] = [[n, int(a), int(b)] for n, a, b in
                           re.findall(r'"?filename"?:"([^"]+)","?start"?:(\d+),"?end"?:(\d+)', body)]
    return out


def page_files(html, site, names):
    """these files as the page has them now, wherever they are (a release without the package: what was there stays)"""
    where = {}
    for m in re.finditer(r'"u":"(pk_[a-z0-9_]+\.data)"|\["(/assets/[^"]+)",(\d+),(\d+)\]', html):
        if m.group(1):
            pack = m.group(1)
        else:
            where[m.group(2)] = (pack, int(m.group(3)), int(m.group(4)))
    for pack, files in preloaded(html).items():
        for n, a, b in files:
            where[n] = (pack, a, b)
    out = {}
    for name in names:
        if "/assets/" + name in where:
            pack, a, b = where["/assets/" + name]
            with open(os.path.join(site, pack), "rb") as f:
                f.seek(a)
                out[name] = f.read(b - a)
    return out


def sync_preloaded(html, site, rel):
    """The packs fetched first: what's wanted later out of them, the rest as this release has it. Returns the page and the names taken out"""
    out = []
    packed = {n[len("/assets/"):] for fs in preloaded(html).values() for n, _, _ in fs if n.startswith("/assets/")} | own_files(site)
    want = CORE + [n for n in rel.top() if n not in CORE and n not in packed]
    core = page_files(html, site, want)
    core.update({r: d for r, d in ((r, rel.get(r)) for r in want) if d is not None})
    for pack, files in preloaded(html).items():
        with open(os.path.join(site, pack), "rb") as f:
            old = f.read()
        blob, entries, names = bytearray(), [], []
        for name, a, b in files:
            r = name[len("/assets/"):] if name.startswith("/assets/") else None
            if r and LATER.match(r) and r not in CORE:
                out.append(r)
                continue
            data = rel.get(r) if r else None
            names.append((name, old[a:b] if data is None else data))
        if pack == "pk_core.data":
            hw = sorted(set(os.path.basename(n) for n in rel.later() if n.startswith("hw_")) | {n for n in out if n.startswith("hw_")} | later_named(html, "hw_"))
            have = {n for n, _ in names}
            names += [("/assets/" + r, core[r]) for r in want if r in core and "/assets/" + r not in have]
            names = [x for x in names if x[0] != "/assets/hw_list.txt"] + [("/assets/hw_list.txt", ("\n".join(hw) + "\n").encode())]
        else:
            # (what the core pack has now)
            names = [x for x in names if x[0][len("/assets/"):] not in CORE]
        for name, data in names:
            entries.append([name, len(blob), len(blob) + len(data)])
            blob.extend(data)
        if not blob:
            blob = bytearray(b"\0")      # (an empty block still asks for its file)
        if bytes(blob) != old or entries != files:
            with open(os.path.join(site, pack), "wb") as f:
                f.write(blob)
            html = replace_pack_block(html, pack, entries, len(blob))
            print("page: %s has %d files (%.1f MB)" % (pack, len(entries), len(blob) / 1e6))
    return html, out


def own_files(site):
    """what the game's own first package (ghvita.data) has, by its names under assets/"""
    p = os.path.join(site, "ghvita_data.js")
    if not os.path.isfile(p):
        return set()
    with open(p, encoding="utf-8", errors="replace") as f:
        return set(re.findall(r'"filename":\s*"/assets/([^"]+)"', f.read()))


def on_page(html, site):
    """every file under assets/ the page has, wherever it is"""
    have = {n[len("/assets/"):] for fs in preloaded(html).values() for n, _, _ in fs if n.startswith("/assets/")}
    return have | set(re.findall(r'\["/assets/([^"]+)",\d+,\d+\]', html)) | own_files(site)


WORDS = """<script id=ghwords>(function(){var T={
pt:["Carregando a banda, o palco e as suas m\\u00fasicas...","Baixar pro ","Downloads","Instalado, ele se atualiza sozinho. Outros sistemas: ","Ainda n\\u00e3o tem vers\\u00e3o pra este sistema: jogue aqui, ou baixe a de outro: ","Vire o celular de lado pra jogar"],
es:["Cargando la banda, el escenario y tu m\\u00fasica...","Descargar para ","Descargas","Instalado, se actualiza solo. Otros sistemas: ","Todav\\u00eda no hay versi\\u00f3n para este sistema: juega aqu\\u00ed, o baja la de otro: ","Gira el m\\u00f3vil para jugar"],
fr:["Chargement du groupe, de la sc\\u00e8ne et de ta musique...","T\\u00e9l\\u00e9charger pour ","T\\u00e9l\\u00e9chargements","Install\\u00e9, il se met \\u00e0 jour tout seul. Autres syst\\u00e8mes : ","Pas encore de version pour ce syst\\u00e8me : joue ici, ou prends celle d'un autre : ","Tourne ton t\\u00e9l\\u00e9phone pour jouer"],
de:["Band, B\\u00fchne und deine Musik werden geladen...","Herunterladen f\\u00fcr ","Downloads","Installiert aktualisiert es sich selbst. Andere Systeme: ","F\\u00fcr dieses System gibt es noch keine Version: Spiel hier oder lade eine andere: ","Dreh dein Handy quer zum Spielen"],
it:["Carico la band, il palco e la tua musica...","Scarica per ","Download","Installato, si aggiorna da solo. Altri sistemi: ","Non c'\\u00e8 ancora una versione per questo sistema: gioca qui, o prendi quella di un altro: ","Gira il telefono per giocare"]
}[(navigator.language||"").slice(0,2)];if(!T)return;var q=function(i){return document.getElementById(i)},p=document.querySelector("#load p"),m=q("ghdlmsg");if(p)p.textContent=T[0];
["ghdl","ghdl2"].forEach(function(i){var a=q(i);if(a)a.textContent=/^Download for /.test(a.textContent)?T[1]+a.textContent.slice(13):T[2]});
if(m&&m.firstChild&&m.firstChild.nodeType==3)m.firstChild.data=/^Inst/.test(m.firstChild.data)?T[3]:T[4];var t=q("turn");if(t)t.textContent=T[5]})();</script>"""


def page_words(html):
    """the page's own words in the visitor's language, and its download button gone once the game's up (it lay over the menus' titles and the songs; GET THE GAME is in the main menu)"""
    html = re.sub(r"<script id=ghwords>.*?</script>", "", html, flags=re.S)
    end = html.rindex("</body>")
    html = html[:end] + WORDS + html[end:]
    if "@keyframes ghdl" not in html and "#ghdl{position:fixed;" in html:
        html = html.replace("#ghdl{position:fixed;", "@keyframes ghdl{to{opacity:0;visibility:hidden}}#ghdl{animation:ghdl 1s 25s forwards;position:fixed;", 1)
    return html


def later_named(html, prefix):
    return {n for n in re.findall(r'\["/assets/([^"]+)",\d+,\d+\]', html) if n.startswith(prefix)}


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", required=True, help="a release's asset tree (has disc/band3d)")
    ap.add_argument("--site", required=True, help="the page's checkout")
    args = ap.parse_args(argv)
    assets, site = os.path.abspath(args.assets), os.path.abspath(args.site)
    disc = os.path.join(assets, "disc")
    if not os.path.isdir(os.path.join(disc, "band3d")):
        raise SystemExit("no disc/band3d in " + assets)
    page = os.path.join(site, "index.html")
    with open(page, encoding="utf-8") as f:
        html = f.read()

    # new packs beside the old ones under temporary names, the old ones removed once the page is written
    tmp = os.path.join(site, ".sync")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    band = make_packs(files_under(os.path.join(disc, "band3d"), "/assets/disc/band3d/"), "wtband", tmp)
    rest = files_under(disc, "/assets/disc/", SKIP_DISC)
    for e in EXTRA:
        p = os.path.join(assets, e)
        if os.path.isfile(p):
            rest.append(("/assets/" + e, p))
        else:
            print("warning: no %s in the assets" % e, file=sys.stderr)
    for d in FOLDERS:
        for base in (os.path.join(ROOT, "assets", d), os.path.join(assets, d)):
            if os.path.isdir(base):
                rest += files_under(base, "/assets/" + d + "/")
                break
        else:
            print("warning: no %s in the assets" % d, file=sys.stderr)
    # and what isn't fetched first any more, as this release has it (or as the page did)
    rel = Release(assets)
    first = sum(os.path.getsize(os.path.join(site, p)) for p in preloaded(html))
    kept = page_files(html, site, later_named(html, "venues/") | later_named(html, "band/") | later_named(html, "hw_") |
                      {f[0][len("/assets/"):] for fs in preloaded(html).values() for f in fs if LATER.match(f[0][len("/assets/"):])})
    html, _ = sync_preloaded(html, site, rel)
    more, pics = os.path.join(tmp, "more"), []
    for n in sorted(set(kept) | set(rel.later())):
        if n in CORE:
            continue
        data = rel.get(n)
        if data is None and not rel.zip:
            data = kept.get(n)          # (without the package: what was there; with it, what it no longer has is gone)
        if data is None:
            continue
        p = os.path.join(more, n)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)
        pics.append(("/assets/" + n, p))
    # (small packs for these: a menu asks for one picture at a time)
    venue = make_packs(rest, "wtdisc", tmp) + make_packs(pics, "pics", tmp, 400_000)

    marker = "window.__ghLazy={band3d:"
    at = html.find(marker)
    if at < 0:
        raise SystemExit("no window.__ghLazy={band3d: in the page")
    start = html.find("{", at + len("window.__ghLazy="))
    end = matching(html, start, "{", "}")
    mid = replace_group(html, start, end, "venue3d", json.dumps(venue, separators=(",", ":")))
    end2 = matching(mid, start, "{", "}")
    html = replace_group(mid, start, end2, "band3d", json.dumps(band, separators=(",", ":")))
    if OLD_ROUTE in html:
        html = html.replace(OLD_ROUTE, NEW_ROUTE)
    if LAZY_ROUTE not in html:
        was = PICS_ROUTE if PICS_ROUTE in html else NEW_ROUTE
        if was not in html:
            raise SystemExit("the page's router isn't where it was expected")
        html = html.replace(was, LAZY_ROUTE)
    print("page: %.1f MB before the game starts (it was %.1f)" % (sum(os.path.getsize(os.path.join(site, p)) for p in preloaded(html)) / 1e6, first / 1e6))
    html = page_words(html)
    vs = [int(x) for x in re.findall(r"\?v=([0-9]+)", html)]
    if vs:
        v = max(vs)
        html = re.sub(r"\?v=[0-9]+", "?v=%d" % (v + 1), html)

    # the old packs out, the new in
    named = set(re.findall(r'"(pk_[a-z0-9_]+\.data)"', html))
    for old in glob.glob(os.path.join(site, "pk_wtband_*.data")) + glob.glob(os.path.join(site, "pk_venues_*.data")) + \
            glob.glob(os.path.join(site, "pk_wtdisc_*.data")) + glob.glob(os.path.join(site, "pk_pics_*.data")):
        if os.path.basename(old) not in named:
            os.remove(old)              # (a name the new page uses is overwritten by the move below)
    for p in band + venue:
        shutil.move(os.path.join(tmp, p["u"]), os.path.join(site, p["u"]))
    shutil.rmtree(tmp, ignore_errors=True)
    build = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build-web")
    game = [n for n in GAME if os.path.exists(os.path.join(build, n))]
    if game and len(game) != len(GAME):
        raise SystemExit("half of the game's versions: " + ", ".join(game))
    for n in game:
        shutil.copyfile(os.path.join(build, n), os.path.join(site, n))
    print("the game: " + (", ".join(game) if game else "as the workflow left it"))
    leftover = [n for n in named if not os.path.exists(os.path.join(site, n))]
    if leftover:
        raise SystemExit("the page names packs that aren't there: %s" % leftover[:5])
    with open(page, "w", encoding="utf-8") as f:
        f.write(html)
    lacks = sorted(n for n in rel.all() - on_page(html, site) if not NOT_HERE.match(n) and not n.startswith("disc/songsrc/"))
    if lacks:
        print("::warning::the page hasn't %d of the release's files: %s" % (len(lacks), ", ".join(lacks[:12])))
    size = lambda ps: sum(os.path.getsize(os.path.join(site, p["u"])) for p in ps) / 1e6
    print("band: %d files in %d packs (%.0f MB); disc: %d files in %d packs (%.0f MB)"
          % (sum(len(p["f"]) for p in band), len(band), size(band), sum(len(p["f"]) for p in venue), len(venue), size(venue)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
