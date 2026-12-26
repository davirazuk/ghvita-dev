#!/bin/bash
# Somebody pressing anything: random buttons all over the menus and into songs, hidden, muted and on a copy. Finds what nobody thought of trying: run it on a build with a detector in it, and look at the pictures.
#   GAME=.. DATA=.. ASSETS=.. tools/dev/monkey.sh OUT SEED [FRAMES] [NAME=VALUE ..]
#   a detector: cmake -S . -B build/san -G Ninja -DCMAKE_C_FLAGS="-O1 -g -fsanitize=address,undefined" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"; ASAN_OPTIONS=detect_leaks=0:halt_on_error=0
#   what's still in English: GHV_LANGLOG=1 GHV_LANG=pt, then grep nolang OUT/log       (SET="s/^ui_style = .*/ui_style = 0/": Classic's menus)
set -eu
here=$(cd "$(dirname "$0")" && pwd); O=$1 SEED=$2 N=6000; shift 2; case ${1:-} in [0-9]*) N=$1; shift;; esac; mkdir -p "$O"
python3 - "$SEED" "$N" > "$O/s.txt" <<'P'
import random, sys
r, f, n, last = random.Random(int(sys.argv[1])), 90, 0, int(sys.argv[2])
# mostly down, cross and circle, as somebody looking round; now and then anything else, tapped or held
some = ['down'] * 7 + ['up'] * 3 + ['cross'] * 8 + ['circle'] * 4 + ['left'] * 2 + ['right'] * 3 + ['triangle'] * 2 + ['square'] * 2 + ['start', 'select', 'l', 'r']
while f < last - 20:
    b, held = r.choice(some), r.choice((2, 3, 5, 30))
    print(f, 'press', b); print(f + held, 'release', b)
    f += held + r.choice((2, 6, 12, 25, 60)); n += 1
    if n % 40 == 0:
        print(f, 'shot k%02d' % (n // 40))
print(last, 'quit now')
P
# (with no network: it hosts rooms, searches the songs' sites and downloads what it finds, and nobody there asked for that)
unshare -rn --keep-caps "$here/run.sh" "$O" "$O/s.txt" "$@" || echo "monkey $SEED: the game ended badly"
echo "monkey $SEED: $(grep -acE 'ERROR: AddressSanitizer|WARNING: ThreadSanitizer|runtime error' "$O/log" || true) complaints, $(ls "$O/shots" | wc -l) pictures; $(tail -1 "$O/log" | cut -c1-120)"
