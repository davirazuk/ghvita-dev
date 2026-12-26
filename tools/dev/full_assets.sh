#!/bin/bash
# The game's assets as a release has them: this tree's own over the art only releases carry (assets/game.png with the notes and the cups, the fonts, the sounds: fetched once a release, as release.yml does).
# Prints the folder. The smoke test's big screen said "no cups" on this PC for want of them, whatever the game was like.
#   tools/dev/full_assets.sh [OUT]          OUT: build/full-assets
set -euo pipefail
cd "$(dirname "$0")/../.."; out=${1:-$PWD/build/full-assets}; mkdir -p build
tag=$(gh release list --limit 60 --exclude-drafts --json tagName -q '[.[].tagName | select(test("^v[0-9]+$"))] | sort_by(.[1:] | tonumber) | last' -R davirazuk/ghvita 2>/dev/null || true)
have=$(ls -d build/art-v* 2>/dev/null | sort -V | tail -1 || true)
if [ -n "$tag" ] && [ ! -d "build/art-$tag" ]; then
    t=$(mktemp -d build/art.XXXX)
    if gh release download "$tag" -R davirazuk/ghvita --pattern GHVita.vpk --dir "$t" >&2 && unzip -q "$t/GHVita.vpk" 'assets/*' -d "$t/x"; then
        rm -rf build/art-v*; mv "$t/x/assets" "build/art-$tag"; have=build/art-$tag
    fi
    rm -rf "$t"
elif [ -n "$tag" ]; then have=build/art-$tag; fi
[ -n "$have" ] || { echo "no release's art to be had" >&2; exit 1; }
rm -rf "$out"; cp -r --reflink=auto "$have" "$out"
git ls-files -z assets | xargs -0 cp --reflink=auto --parents -t build/ && cp -r --reflink=auto build/assets/. "$out/" && rm -rf build/assets
echo "$out"
