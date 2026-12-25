#!/bin/bash
# The game hidden, muted and on a copy of a data folder, driven by a script: what every other tool here runs.
#   GAME=build-pc/ghvita DATA=~/some/copy ASSETS=assets/ tools/dev/run.sh OUT SCRIPT [NAME=VALUE ..]
# SCRIPT: lines of "FRAME press|release BUTTON", "FRAME shot NAME", "FRAME quit" (60 a second; a song's clock begins about 78 frames in). OUT/log, OUT/shots/NAME.ppm. DATA is copied, never written: never the
# player's own folder itself, and never links into it. The settings asked for are NAME=VALUE for the game's test switches (GHV_*; grep getenv src) or SET="s/^x = .*/x = 1/" for its settings file
set -eu
O=$1 SCR=$(realpath "$2"); shift 2; mkdir -p "$O"; O=$(realpath "$O"); rm -rf "${O:?}/d" "${O:?}/shots"; mkdir -p "$O/shots"
cp -r --reflink=auto "${DATA:?a copy of a data folder}" "$O/d"
[ -z "${SET:-}" ] || sed -i "$SET" "$O/d/settings.txt"
rc=0
env GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy GHV_NODISCFIND=1 GHV_FIXED=1 GHV_SHOTWIN=1 GHV_WINDOW=1280x800 GHV_DATA="$O/d/" GHV_ASSETS="$(realpath "${ASSETS:-assets}")/" \
    GHV_SHOTS="$O/shots/" GHV_SCRIPT="$SCR" "$@" nice -n 19 timeout "${TMO:-120}" "${GAME:-build-pc/ghvita}" > "$O/log" 2>&1 || rc=$?
rm -rf "${O:?}/d"
exit $rc
