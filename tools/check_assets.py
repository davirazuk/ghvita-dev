#!/usr/bin/env python3
"""Art that only this computer has: assets/ isn't in git (all of it but what's added by hand), and a release's art is the last release's with this commit's own over it. A picture made here and
not added to git reaches nobody: the hits' fire (assets/hwfx*) wasn't in one package from v1270 to v1275, and every note hit was a white square, or nothing.

  tools/check_assets.py            what's in assets/, in neither git nor the newest release. Exit 1: something is. (tools/local_smoke.sh asks it first)
"""
import io
import os
import re
import subprocess
import sys
import urllib.request
import zipfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
# made while a release is built
MADE = re.compile(r"assets/(disc/|disc_bake2?\.bin$|raw/|update_token$)")


class Far(io.RawIOBase):
    """a file on the web read here and there (a package's list of what's in it is its last few kilobytes: not the 670 MB before that)"""

    def __init__(self, url):
        with urllib.request.urlopen(urllib.request.Request(url, headers={"Range": "bytes=0-0"}), timeout=30) as r:
            self.url, self.size, self.at = r.geturl(), int(r.headers["Content-Range"].rsplit("/", 1)[1]), 0

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.at

    def seek(self, to, whence=0):
        self.at = to + (0, self.at, self.size)[whence]
        return self.at

    def read(self, n=-1):
        n = self.size - self.at if n is None or n < 0 else min(n, self.size - self.at)
        if n <= 0:
            return b""
        with urllib.request.urlopen(urllib.request.Request(self.url, headers={"Range": "bytes=%d-%d" % (self.at, self.at + n - 1)}), timeout=60) as r:
            got = r.read()
        self.at += len(got)
        return got


def lines(*cmd):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, check=True).stdout.split("\n")


def main():
    tracked = set(lines("git", "ls-files", "assets"))
    try:
        tags = [t for t in lines("gh", "release", "list", "-R", "davirazuk/ghvita", "--limit", "30", "--json", "tagName", "-q", ".[].tagName") if re.match(r"v\d+$", t)]
        newest = max(tags, key=lambda t: int(t[1:]))
        shipped = set(zipfile.ZipFile(Far("https://github.com/davirazuk/ghvita/releases/download/%s/GHVita.vpk" % newest)).namelist())
    except (OSError, ValueError, KeyError, zipfile.BadZipFile, subprocess.CalledProcessError) as e:
        print("skip assets: the newest release can't be asked (%s)" % e)
        return 0
    alone = []
    for root, _, names in os.walk(os.path.join(ROOT, "assets")):
        for n in names:
            p = os.path.relpath(os.path.join(root, n), ROOT).replace(os.sep, "/")
            if not os.path.islink(os.path.join(ROOT, p)) and p not in tracked and p not in shipped and not MADE.match(p):
                alone.append(p)
    if alone:
        print("FAIL assets: only this computer has %s: git add -f them, or nobody else gets them" % ", ".join(sorted(alone)[:12]))
        return 1
    print("ok   assets: everything here is in git or in %s" % newest)
    return 0


if __name__ == "__main__":
    sys.exit(main())
