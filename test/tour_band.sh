#!/usr/bin/env bash
# Offscreen Tour smoke test using only the bundled synthetic test chart.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/songs"
cp -r test/songs/*"Test Song 1" "$work/songs/"
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy GHV_DATA="$work/" GHV_ASSETS="${GHV_ASSETS:-$PWD/assets/}"
export GHV_FIXED=1 GHV_RUNVIEW=0 GHV_SCRIPT="$work/keys" GHV_AUTOPLAY=1 GHV_JOIN="1 3 0 3 1 3"
printf '30 press cross\n34 release cross\n60 press cross\n64 release cross\n130 quit\n' >"$work/keys"
run_test() {
    timeout 90 "${GHV_BIN:-build-pc/ghvita}" >"$work/log" 2>&1 || { tail -20 "$work/log"; return 1; }
}
GHV_RUNSIM=1 run_test
grep -q 'runsim song 14: .*won 1' "$work/log"
grep -q 'tour plan 30 OK' "$work/log"
echo 'OK 15 shows and 15 Endless rules round trips'
GHV_ARCADE=4 run_test
grep -E '^(arcade:|duo:)' "$work/log"
test "$(grep -c '^arcade: .*4-lane' "$work/log")" = 2
test "$(grep -c '^arcade: .*5-lane' "$work/log")" = 2
grep -q '^duo: player 2 .*co-op' "$work/log"
grep -q '^duo: player 4 ' "$work/log"
echo 'OK four local Tour players in Arcade'
