#!/usr/bin/env python3
"""Point the browser page at freshly built World Tour asset packs.

Replaces the band3d and venue3d arrays of window.__ghLazy in index.html,
stops the old whole-group preload (per-pack fetches are enough), and moves the
page's cache version on.  The songs array and every other page asset are kept.

  tools/web/update_page.py --page /tmp/site/index.html \
      --band page-packs/wtband.packs.json \
      --venue page-packs/wtvenue.packs.json --version 55
"""
import argparse
import json
import re
import sys


def matching(text, start, open_ch, close_ch):
    depth = 0
    i = start
    in_str = None
    esc = False
    while i < len(text):
        c = text[i]
        if in_str:
            if esc:
                esc = False
            elif c == "\\":
                esc = True
            elif c == in_str:
                in_str = None
        else:
            if c in "\"'":
                in_str = c
            elif c == open_ch:
                depth += 1
            elif c == close_ch:
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    raise ValueError("unbalanced %s%s" % (open_ch, close_ch))


def replace_group(text, outer_start, outer_end, group, value):
    pos = text.find(group + ":", outer_start, outer_end)
    if pos < 0:
        raise ValueError("no %s in __ghLazy" % group)
    lb = text.find("[", pos, outer_end)
    rb = matching(text, lb, "[", "]")
    return text[:lb] + value + text[rb + 1:]


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--page", required=True)
    ap.add_argument("--band", required=True)
    ap.add_argument("--venue", required=True)
    ap.add_argument("--version", type=int, required=True)
    args = ap.parse_args(argv)

    with open(args.page, encoding="utf-8") as f:
        html = f.read()
    with open(args.band, encoding="utf-8") as f:
        band = json.load(f)
    with open(args.venue, encoding="utf-8") as f:
        venue = json.load(f)

    # the map in the page's second script (the first is the empty initialiser)
    marker = "window.__ghLazy={band3d:"
    at = html.find(marker)
    if at < 0:
        raise SystemExit("cannot find window.__ghLazy={band3d: in " + args.page)
    start = html.find("{", at + len("window.__ghLazy="))
    end = matching(html, start, "{", "}")

    band_txt = json.dumps(band, separators=(",", ":"))
    venue_txt = json.dumps(venue, separators=(",", ":"))
    # replace venue first so the band indices stay valid; the function rebuilds
    # indices from the current string, so either order works, but this is clear
    mid = replace_group(html, start, end, "venue3d", venue_txt)
    end2 = matching(mid, start, "{", "}")
    html = replace_group(mid, start, end2, "band3d", band_txt)

    # each file already fetched its exact pack; loading the whole group would
    # pull hundreds of megabytes of the other models
    old = 'if(g!=="venue3d")ghLoadGroup(g);'
    if old not in html:
        raise SystemExit("the group preload call is not where it was expected")
    html = html.replace(old, "")

    old_v = "?v=%d" % (args.version - 1)
    if old_v not in html:
        # the page may already be at this version (a re-run): keep the newest
        # version already present, but still make sure every reference agrees
        found = re.findall(r"\?v=([0-9]+)", html)
        if not found:
            raise SystemExit("no ?v= cache version in " + args.page)
        current = max(int(x) for x in found)
        if current >= args.version:
            args.version = current
        old_v = "?v=%d" % args.version
        new_v = old_v
    else:
        new_v = "?v=%d" % args.version
    if old_v != new_v:
        html = html.replace(old_v, new_v)

    with open(args.page, "w", encoding="utf-8") as f:
        f.write(html)
    print("updated %s: %d band packs, %d venue packs, cache %s"
          % (args.page, len(band), len(venue), new_v))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
