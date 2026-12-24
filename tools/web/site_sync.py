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
- old pk_wtband_* / pk_venues_* / pk_wtdisc_* files no page entry names are deleted; the cache version moves on
"""
import argparse
import glob
import json
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from update_page import matching, replace_group  # noqa: E402

EXTRA = ["calib.ogg"]           # (Calibrate audio's clicks: the browser's calibration played silence)
SKIP_DISC = {"band3d", "songsrc"}
# the game itself, with and without vectors: ghvita.js (tools/web/pick.js) asks for one of them. The workflow carries ghvita.js and ghvita.wasm by name
GAME = ["ghvita_simd.js", "ghvita_simd.wasm", "ghvita_plain.js", "ghvita_plain.wasm"]
OLD_ROUTE = '(n.indexOf("/venue3d/")>=0||n.indexOf("/disc/ui/")>=0)'
NEW_ROUTE = '(n.indexOf("/assets/disc/")>=0||n.indexOf("/assets/calib.ogg")>=0)'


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


def sync_band_packs(html, site, assets, tmp):
    """The page's own band sprites (the 2D sheets and their wild loops) are preloaded, not in the disc packs: a
    release that re-baked them left the browser showing the old ones, and the numbered loops added after the page
    was first packed (bassist_2..5, drummer_2..4, guitarist_2..5) were not there at all - on a chorus or a solo the
    browser's band vanished (2026-12: "browser models are still bad and fucked"). Rebuild those three packs from
    this release's assets/band, the sheets and their thumbnails, and point the preload lists at them."""
    band = os.path.join(assets, "band")
    if not os.path.isdir(band):
        print("warning: no assets/band in this release: the page's band sprites left as they are", file=sys.stderr)
        return html
    groups = [
        ("pk_band.data", files_under(band, "/assets/band/", ("alt", "thumb"))),
        ("pk_bandalt.data", files_under(os.path.join(band, "alt"), "/assets/band/alt/") if os.path.isdir(os.path.join(band, "alt")) else []),
        ("pk_bandthumb.data", files_under(os.path.join(band, "thumb"), "/assets/band/thumb/") if os.path.isdir(os.path.join(band, "thumb")) else []),
    ]
    for pack, files in groups:
        if not files:
            print("warning: no files for " + pack, file=sys.stderr)
            continue
        entries, size = write_pack(files, pack, site)
        html = replace_pack_block(html, pack, entries, size)
        print("page: %s has %d files (%.1f MB)" % (pack, len(files), size / 1e6))
    return html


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
    venue = make_packs(rest, "wtdisc", tmp)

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
    elif NEW_ROUTE not in html:
        raise SystemExit("the page's router isn't where it was expected")
    html = sync_band_packs(html, site, assets, tmp)
    vs = [int(x) for x in re.findall(r"\?v=([0-9]+)", html)]
    if vs:
        v = max(vs)
        html = re.sub(r"\?v=[0-9]+", "?v=%d" % (v + 1), html)

    # the old packs out, the new in
    named = set(re.findall(r'"(pk_[a-z0-9_]+\.data)"', html))
    for old in glob.glob(os.path.join(site, "pk_wtband_*.data")) + glob.glob(os.path.join(site, "pk_venues_*.data")) + \
            glob.glob(os.path.join(site, "pk_wtdisc_*.data")):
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
    size = lambda ps: sum(os.path.getsize(os.path.join(site, p["u"])) for p in ps) / 1e6
    print("band: %d files in %d packs (%.0f MB); disc: %d files in %d packs (%.0f MB)"
          % (sum(len(p["f"]) for p in band), len(band), size(band), sum(len(p["f"]) for p in venue), len(venue), size(venue)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
