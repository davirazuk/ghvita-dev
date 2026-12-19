#!/bin/bash
# The Linux game built on this PC in about a minute, the way GitHub's linux.yml builds it (Ubuntu 22.04 in Docker, so
# it runs with the libraries the AppImage carries), then put where the installed AppImage runs its updates from:
# ~/GHVita/update/linux/GHVita (its AppRun runs that copy when its build.txt is newer than its own). The copy that
# was there is kept beside it as GHVita.before-<its build>.
#
#   tools/local_linux.sh          build the commit checked out and install it
#   tools/local_linux.sh --build  build only (build-u22/ghvita)
#
# The build number is the commit count, as every release's is; GitHub's build of the same commit, when it comes,
# has the same number, so the updater takes nothing for it. Commit first: a build of uncommitted work would carry the
# last commit's number.
set -eu
cd "$(dirname "$0")/.."
docker image inspect ghv-linux-build >/dev/null 2>&1 ||
    docker build -q -t ghv-linux-build -f tools/docker/linux.Dockerfile tools/docker
N=$(git rev-list --count HEAD)
[ -z "$(git status --porcelain -- src)" ] || echo "note: src/ has uncommitted changes; this build still says $N"
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" -w /src ghv-linux-build bash -c \
    "cmake -S . -B build-u22 -G Ninja -DCMAKE_BUILD_TYPE=Release -DGHV_BUILD=$N >/dev/null && cmake --build build-u22"
echo "built: build-u22/ghvita (build $N)"
[ "${1:-}" = "--build" ] && exit 0

UP="$HOME/GHVita/update/linux/GHVita"
mkdir -p "$UP"
OLD=$(cat "$UP/build.txt" 2>/dev/null || echo 0)
if [ -f "$UP/GHVita" ] && [ ! -e "$UP/GHVita.before-$OLD" ]; then
    cp -p "$UP/GHVita" "$UP/GHVita.before-$OLD"
fi
cp build-u22/ghvita "$UP/GHVita.new" && mv -f "$UP/GHVita.new" "$UP/GHVita"
# the art kept in git (the display font, the logo, the title picture): AppRun lays $UP/assets over the AppImage's art,
# so new ones reach this PC now and not only with the next AppImage (the font_display build showed the old face)
mkdir -p "$UP/assets"
for f in assets/hud_st.png assets/font_display.png assets/font_display.fnt assets/logo.png assets/bg_title.jpg; do
    [ -f "$f" ] && cp -p "$f" "$UP/assets/"
done
echo "$N" > "$UP/build.txt"
echo "installed build $N in $UP (was $OLD): start the game from its launcher"
