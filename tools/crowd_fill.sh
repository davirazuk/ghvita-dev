#!/bin/bash
# Where more of the crowd could stand in World Tour's venues (src/wtcrowd.c, wtcrowd_fill_find): found by the game itself on each venue's own floor, for src/crowd_fill.inc. Ours, not the disc's: places
# nobody of World Tour's stands in. Again whenever a venue is baked again, or its lenses change
#   tools/crowd_fill.sh BUILD/ghvita DATA_DIR OUT.inc [ASSETS_DIR]      (a data dir with one song will do; half a minute)
set -e
G=$(realpath "$1"); D=$(realpath "$2"); O=$(realpath -m "$3"); A=${4:-$(cd "$(dirname "$0")/.." && pwd)/assets}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
echo "3 quit now" > "$T/s.txt"; n=0
for z in $(ls "$A"/disc/venue3d/*.crq | xargs -n1 basename | sed 's/.crq//'); do
    ( GHV_CROWDFILL=$T/$z.txt GHV_VENUE=$z GHV_HIDDEN=1 GHV_FIXED=1 GHV_AUTOPLAY=1 GHV_NODISCFIND=1 SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=$A/ \
      GHV_SONG="${SONG:-}" GHV_SCRIPT="$T/s.txt" nice timeout 200 "$G" 2>&1 | grep -a "^crowd fill" ) &
    n=$((n+1)); [ $((n%8)) = 0 ] && wait
done
wait
python3 -I "$(dirname "$0")/crowd_fill.py" "$O" "$T"/*.txt
