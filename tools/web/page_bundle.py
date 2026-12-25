#!/usr/bin/env python3
"""What the browser's page is to be, for the page's own repository to take (tools/web/page_update.yml is its workflow): no key from here to there, which is what stopped the page at build 1176 for
two days when it ran out.

  tools/web/page_bundle.py SITE OUT BUILD

SITE: a clone of the page's repository with the new page in its work tree (site_sync.py has been over it). OUT/page.tar: the files that differ from the commit it was cloned at; OUT/page.json: that
commit, the build, what's gone, and every file's git hash, so whoever puts it together knows it's all there
"""
import hashlib
import json
import os
import subprocess
import sys
import tarfile


def git(site, *cmd):
    return subprocess.run(["git", "-C", site, *cmd], check=True, capture_output=True, text=True).stdout


def main():
    site, out, build = sys.argv[1], sys.argv[2], int(sys.argv[3])
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(site, "page-build.txt"), "w") as f:
        f.write("%d\n" % build)
    git(site, "add", "-A")
    changed, removed = [], []
    for ln in git(site, "diff", "--cached", "--no-renames", "--name-status", "HEAD").splitlines():
        what, name = ln.split("\t", 1)
        if not name.startswith(".github/"):
            (removed if what == "D" else changed).append(name)
    tree = {}
    for ln in git(site, "ls-files", "-s").splitlines():
        head, name = ln.split("\t", 1)
        if not name.startswith(".github/"):
            tree[name] = head.split()[1]
        if name.startswith('"') or "token" in name.lower():
            raise SystemExit("not on a public page: " + name)
    tar = os.path.join(out, "page.tar")
    with tarfile.open(tar, "w") as t:
        for n in changed:
            t.add(os.path.join(site, n), n, recursive=False)
    with open(tar, "rb") as f:
        sha = hashlib.file_digest(f, "sha256").hexdigest()
    with open(os.path.join(out, "page.json"), "w") as f:
        json.dump({"build": build, "base": git(site, "rev-parse", "HEAD").strip(), "tar": sha, "removed": removed, "tree": tree}, f, separators=(",", ":"))
    print("page %d: %d files changed, %d gone, of %d; %.1f MB" % (build, len(changed), len(removed), len(tree), os.path.getsize(tar) / 1e6))


if __name__ == "__main__":
    main()
