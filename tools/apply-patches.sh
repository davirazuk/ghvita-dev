#!/bin/sh
# Apply our small diffs to a freshly cloned upstream engine. Never run against the standalone game.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
up="$root/upstream"
[ -d "$up" ] || { echo "clone mbracali/prj-gd-engine into upstream/ first (see docs/PORT-PLAN.md)" >&2; exit 1; }
cd "$up"
for p in "$root"/patches/[0-9]*.patch; do
    [ -e "$p" ] || { echo "no patches yet"; exit 0; }
    echo "applying $(basename "$p")"
    git apply --check "$p" && git apply "$p"
done
