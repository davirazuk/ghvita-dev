#!/usr/bin/env python3
"""Split a shipped asset tree into the page's lazy .data packs.

The browser page (davirazuk/davirazuk.github.io) keeps most assets out of
index.html and asks for a pack the first time the game opens a file.  A pack is
just the files' bytes concatenated, plus a list of (path, start, end) spans.
This is the same shape the page's ghPackDone() already creates.

Example:
  tools/web/make_page_packs.py --src assets/disc/band3d \
      --url-prefix /assets/disc/band3d --name wtband --out page-packs
"""
import argparse
import json
import os
import sys


def walk_files(src):
    out = []
    for root, dirs, names in os.walk(src):
        dirs.sort()
        names.sort()
        for n in names:
            p = os.path.join(root, n)
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            rel = os.path.relpath(p, src).replace(os.sep, "/")
            out.append((rel, p))
    out.sort(key=lambda x: x[0])
    return out


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True, help="directory to package")
    ap.add_argument("--url-prefix", required=True,
                    help="path the game sees, e.g. /assets/disc/band3d")
    ap.add_argument("--name", required=True, help="pack name, e.g. wtband")
    ap.add_argument("--out", required=True, help="directory for .data files and the json")
    ap.add_argument("--max-bytes", type=int, default=2_000_000,
                    help="soft maximum per pack (a single larger file gets its own)")
    args = ap.parse_args(argv)

    src = os.path.abspath(args.src)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    prefix = "/" + args.url_prefix.strip("/") + "/"
    files = walk_files(src)
    if not files:
        print("no files in " + src, file=sys.stderr)
        return 1

    packs = []
    entries = []
    blob = bytearray()
    pack_no = 0

    def flush():
        nonlocal blob, entries, pack_no
        if not entries:
            return
        name = "pk_%s_%03d.data" % (args.name, pack_no)
        with open(os.path.join(out, name), "wb") as f:
            f.write(blob)
        packs.append({"u": name, "f": entries})
        pack_no += 1
        blob = bytearray()
        entries = []

    for rel, path in files:
        with open(path, "rb") as f:
            data = f.read()
        if entries and len(blob) + len(data) > args.max_bytes:
            flush()
        start = len(blob)
        blob.extend(data)
        entries.append([prefix + rel, start, start + len(data)])
    flush()

    manifest = os.path.join(out, args.name + ".packs.json")
    with open(manifest, "w", encoding="utf-8") as f:
        json.dump(packs, f, separators=(",", ":"))
        f.write("\n")
    total = sum(os.path.getsize(os.path.join(out, p["u"])) for p in packs)
    print("%s: %d files, %d packs, %.1f MB" % (args.name, len(files), len(packs), total / 1e6))
    print(manifest)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
