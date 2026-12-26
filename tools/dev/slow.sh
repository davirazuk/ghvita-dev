#!/bin/bash
# What the slow frames of a song were busy with (the main thread's; hidden and muted, on this computer's graphics card).
#   DATA=~/some/copy ASSETS=.. tools/dev/slow.sh OUT FPS FRAMES MS [NAME=VALUE ..]      frames of MS milliseconds or more, FPS a second, of the first FRAMES
# e.g. DATA=.. tools/dev/slow.sh /tmp/x 240 4800 3.5 GHV_SONG=Bodysnatchers GHV_VENUE=scifi GHV_AUTOPLAY=1 GHV_PART=0 GHV_DIFF=3
set -eu
here=$(cd "$(dirname "$0")" && pwd); root=$here/../..; O=$1 FPS=$2 N=$3 MS=$4; shift 4; B=${BUILD:-$root/build/fp}; mkdir -p "$O" "$B"
[ -f "$B/build.ninja" ] || cmake -S "$root" -B "$B" -G Ninja -DCMAKE_C_FLAGS="-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer" > /dev/null
nice ninja -C "$B" ghvita | tail -1; gcc -O2 -shared -fPIC -o "$B/slow.so" "$here/slow.c"
echo "$N quit" > "$O/s.txt"
GAME=$B/ghvita "$here/run.sh" "$O" "$O/s.txt" LD_PRELOAD="$B/slow.so" SLOW_OUT="$(realpath "$O")/looks" GHV_FIXED_FPS="$FPS" GHV_PROFILE="$MS" "$@" || true
python3 "$here/slow.py" "$O/looks" "$O/log" "$B/ghvita" ${FROM:-} ${TO:-}
