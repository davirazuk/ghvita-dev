#!/bin/bash
# The release's smoke test on this PC, hidden and muted: about 3 minutes here (with a GPU) against about 20 on
# GitHub's runner (software GL). When it passes, put [smoked] beside [release] in the commit message and the release
# workflow skips its own run of it (.github/workflows/release.yml), so an update is out in about 10 minutes.
#
#   tools/local_smoke.sh && git commit -m "... [release] [smoked]" && git push
set -eu
cd "$(dirname "$0")/.."
# (first: a picture only this PC has would be in nobody's release)
python3 tools/check_assets.py
# (and what doesn't build on another device, or in the release itself, comes out nowhere)
tools/check_ports.sh "${GHV_PORTS:-$PWD/build/ports}"
cmake --build build-pc -j"$(nproc)"
# Arcade's charts playable by two hands (the test songs, and this PC's own library when there is one)
gcc -O2 -Isrc test/arcade_test.c src/arcade.c src/chart.c -lm -o build-pc/arcade_test
[ -d test/songs ] && ls test/songs | grep -q "Test Song Vocals" || (cd test && python3 ../tools/mktestsong.py songs --count 2 >/dev/null)
nice build-pc/arcade_test test/songs/* "$HOME"/GHVita/songs/*
# (with a release's art under this tree's: the notes and the cups are only in it, and the big screen's check found neither here, whatever the game was like)
SMOKE_ASSETS=$(tools/dev/full_assets.sh)/ || { echo "smoke: no release's art, so no big screen's check worth the name"; exit 1; }
export SMOKE_ASSETS
# the parts side by side, each with a data folder of its own
run() {
    GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia \
        SMOKE_BUILT=1 SMOKE_DATA="data_$1" SMOKE_PARTS="$2" SMOKE_VOCALS="$3" \
        systemd-run --user --scope -q -p MemoryMax=4G timeout 900 bash test/smoke.sh
}
pids=()
run a 0 0 & pids+=($!)
run b 1 0 & pids+=($!)
run c 4 0 & pids+=($!)
run d 5 1 & pids+=($!)
# two copies playing a song together over the network code
GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia \
    systemd-run --user --scope -q -p MemoryMax=4G timeout 300 bash test/online.sh & pids+=($!)
# and replays, watched to their end
GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia \
    systemd-run --user --scope -q -p MemoryMax=4G timeout 300 bash test/replay_end.sh & pids+=($!)
ok=1
for p in "${pids[@]}"; do wait "$p" || ok=0; done
rm -rf test/data_a test/data_b test/data_c test/data_d
# (after them: copies on one machine find each other, the two pairs would get mixed up)
GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia \
    systemd-run --user --scope -q -p MemoryMax=4G timeout 420 bash test/online_tour.sh 1 || ok=0
[ $ok = 1 ] || { echo "smoke test FAILED"; exit 1; }
echo "smoke test passed: commit with [release] [smoked]"
