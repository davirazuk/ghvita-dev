#!/bin/bash
# How open every place of the 3D venues is to the light over it (src/band3d.c, venue_shade): worked out from their shapes by the
# game itself and kept in assets/venue_shade/. Ours, not the disc's: no light map is read. Again whenever a venue is baked again
# or SPLIT_EDGE or part_shaded change.
#   tools/venue_shade.sh BUILD/ghvita DATA_DIR OUT_DIR [ASSETS_DIR]      (a data dir with one song will do; about a minute)
set -e
G=$(realpath "$1"); D=$(realpath "$2"); O=$3; A=${4:-$(cd "$(dirname "$0")/.." && pwd)/assets}
mkdir -p "$O"; O=$(realpath "$O"); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
echo "3 quit now" > "$T/s.txt"; n=0
for z in $(ls "$A"/disc/venue3d/*.v3d | xargs -n1 basename | sed 's/.v3d//' | grep -v soundcheck); do
    ( GHV_SHADEBAKE=$O GHV_VENUE=$z GHV_HIDDEN=1 GHV_FIXED=1 GHV_AUTOPLAY=1 GHV_NODISCFIND=1 SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=$A/ \
      GHV_SONG="${SONG:-}" GHV_SCRIPT="$T/s.txt" nice timeout 400 "$G" 2>&1 | grep -a "^shade:" ) &
    n=$((n+1)); [ $((n%8)) = 0 ] && wait
done
wait
