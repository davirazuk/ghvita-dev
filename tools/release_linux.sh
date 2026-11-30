#!/bin/bash
# The Linux AppImage released from this machine: the game built with the commit count as its build number, the repo's
# assets with World Tour's band and venues packed into disc_bake.bin (unpacked on the first run: nothing to import
# from a disc) and without the private repo's token, packed by linuxdeploy over an AppDir taken from an earlier
# AppImage, then put on the public updates repo's "linux" release with its version.txt (what a PC's updater reads).
# usage: tools/release_linux.sh [appdir (squashfs-root of an earlier AppImage)] [AppRun to keep]
#   GHV_BUILD=<the release's number> overrides the commit count (release.py passes the tag's number)
set -e
cd "$(dirname "$0")/.."
SRC=${1:-$HOME/.cache/ghv-appdir/squashfs-root} APPRUN=${2:-$HOME/.cache/ghv-appdir/AppRun.keep}
N=${GHV_BUILD:-$(git rev-list --count HEAD)}
cmake -S . -B build-rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DGHV_BUILD=$N > /dev/null
ninja -C build-rel > /dev/null
OUT=$(mktemp -d)
APPDIR=$OUT/AppDir
cp -a "$SRC" "$APPDIR"
cp build-rel/ghvita "$APPDIR/usr/bin/ghvita"
A="$APPDIR/usr/share/ghvita/assets"
python3 tools/disc_bake.py            # the band's and the venues' bake: the game unpacks it on the first run
rsync -a assets/ "$A/"
# only the loose disc folder and the repository's token stay out of a public build: the band, the venues and the
# highways ship (packed in disc_bake.bin), or the game has no 3D band at all (see release_public.py)
rm -rf "$A/disc" "$A/update_token"
chmod -R a+rX "$APPDIR"
(cd "$OUT" && ARCH=x86_64 OUTPUT=GHVita-x86_64.AppImage ~/opt/linuxdeploy/linuxdeploy --appdir "$APPDIR" --custom-apprun "$APPRUN" --output appimage > ld.log 2>&1)
echo $N > "$OUT/version.txt"
R=davirazuk/ghvita
gh release view linux -R $R > /dev/null 2>&1 || gh release create linux -R $R --prerelease --title "Linux" --notes "The Linux game (AppImage). It updates itself." > /dev/null
gh release edit linux -R $R --prerelease > /dev/null
gh release upload linux -R $R "$OUT/GHVita-x86_64.AppImage" "$OUT/version.txt" --clobber
echo "linux release: build $N"
echo "$OUT/GHVita-x86_64.AppImage"
