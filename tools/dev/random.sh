#!/bin/bash
# Random moments of songs, nobody's choice: sixteen of each on one sheet. Look at these before calling anything done, not at the moments a fix was made on.
#   GAME=.. DATA=.. tools/dev/random.sh OUT.png SEED "SONG|VENUE|PART" ["SONG|VENUE|PART" ..]      (more switches: EX="GHV_ARCADE=5")
set -eu
here=$(cd "$(dirname "$0")" && pwd); png=$1 seed=$2; shift 2; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; i=0
for e in "$@"; do
    IFS='|' read -r song venue part <<< "$e"
    python3 - "$seed" $i > "$T/$i.txt" <<'P'
import random, sys
random.seed(int(sys.argv[1]) * 100 + int(sys.argv[2]))
t = sorted(random.sample(range(900, 9000), 16))
for k, a in enumerate(t):
    print(a, 'shot v%02d' % k)
print(t[-1] + 4, 'quit')
P
    bash "$here/run.sh" "$T/r$i" "$T/$i.txt" "GHV_SONG=$song" GHV_VENUE="$venue" GHV_PART="${part:-0}" GHV_AUTOPLAY=1 GHV_NOBOTTAG=1 GHV_PLANSEED=$((seed + i)) ${EX:-} || true &
    i=$((i + 1))
    [ $((i % 4)) != 0 ] || wait
done
wait
python3 - "$T" $i "$png" <<'P'
import glob, sys
from PIL import Image
T, n = sys.argv[1], int(sys.argv[2])
o = Image.new('RGB', (8 * 480, 2 * n * 300))
for s in range(n):
    for k in range(16):
        g = glob.glob('%s/r%d/shots/v%02d*' % (T, s, k))
        if g:
            o.paste(Image.open(g[0]).convert('RGB').resize((480, 300)), (k % 8 * 480, (2 * s + k // 8) * 300))
o.save(sys.argv[3])
P
