#!/bin/bash
# Is what the core-profile layer draws (src/gl_core.c, what a PS5 runs) what the PC's own way of drawing does? Both builds through one script, hidden and muted, side by side; then their pictures compared.
#   DATA=a/copy/of/a/data/folder ASSETS=assets A=build-pc/ghvita B=build-core/ghvita tools/ps5/same.sh OUT SCRIPT [NAME=VALUE ..]
# B runs as a card without DXT too, as the console's is (GHV_NOS3TC). OUT/sheet.png: the PC's, the layer's, and where they differ (six times over)
set -u
export GHV_LOUD=${GHV_LOUD-0.6}      # (the band moves by how loud the song is, measured by the real clock: held, or no two runs have them in quite the same place)
R=$(cd "$(dirname "$0")/../.." && pwd); O=$1 S=$2; shift 2; mkdir -p "$O"
GAME=$(realpath "$A") "$R/tools/dev/run.sh" "$O/a" "$S" "$@" & p=$!
GAME=$(realpath "$B") "$R/tools/dev/run.sh" "$O/b" "$S" GHV_NOS3TC=1 "$@"; b=$?
wait $p; a=$?
echo "the PC's way: exit $a, the layer: exit $b"; grep -a 'gl core' "$O/b/log" | head -5
[ $a = 0 ] && [ $b = 0 ] && python3 "$R/tools/ps5/same.py" "$O/a/shots" "$O/b/shots" "$O/sheet.png"
