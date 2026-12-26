#!/bin/bash
# Smoke test: builds the desktop game, makes the test songs if they're missing, then has autoplay play each part of
# each test song and checks it finishes with every note hit. Exit 0 = good. Used by tools/release.py before uploading.
#   test/smoke.sh            all of it
#   SMOKE_PARTS="0 5" ...    only these parts (0 guitar, 1 bass, 4 keys, 5 drums)
set -u
cd "$(dirname "$0")"
root=..
# CMakeLists' PCDEPS has the -dev packages' headers a machine without them lacks; let it pick (overriding it with
# /usr/include made a fresh build fail where the system has the libraries but not all their headers)
[ -f $root/build-pc/build.ninja ] || cmake -S $root -B $root/build-pc -G Ninja >/dev/null
# (SMOKE_BUILT: whoever starts several of these at once has built it already. Four builds of one folder in the same moment tripped over its log)
[ -n "${SMOKE_BUILT:-}" ] || out=$(ninja -C $root/build-pc 2>&1) || { echo "$out" | grep -E "error|FAILED" | head -20; echo "smoke: desktop build failed"; exit 1; }
[ -d songs ] && ls songs | grep -q "Test Song Vocals" || python3 $root/tools/mktestsong.py songs --count 2 >/dev/null
# (SMOKE_DATA: a data folder of its own, so parts can run side by side; SMOKE_VOCALS=0: without the vocals' run)
D=${SMOKE_DATA:-data}
mkdir -p $D shots && ln -sfn ../songs $D/songs
if [ -z "${DISPLAY:-}" ]; then
    pgrep -f "Xvfb :77" >/dev/null || { Xvfb :77 -screen 0 1280x720x24 >/dev/null 2>&1 & sleep 1; }
    export DISPLAY=:77
fi
fail=0
for song in "Test Song 1" "Test Song 2"; do
    for part in ${SMOKE_PARTS:-0 1 4 5}; do
        log=$(mktemp)
        # the game stays on the results screen: stop it once the result is out
        SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=$root/assets/ GHV_SHOTS=shots/ GHV_FIXED=1 GHV_AUTOPLAY=1 \
            GHV_SONG="$song" GHV_PART=$part GHV_DIFF=3 timeout 240 $root/build-pc/ghvita >"$log" 2>&1 &
        pid=$!
        while kill -0 $pid 2>/dev/null && ! grep -q "^result:" "$log"; do sleep 1; done
        sleep 1; kill $pid 2>/dev/null; wait $pid 2>/dev/null; rc=$?
        res=$(grep "^result:" "$log" | head -1)
        if [[ "$res" =~ ^result:\ done.*\ ([0-9]+)/([0-9]+)\ notes ]] && [ "${BASH_REMATCH[1]}" = "${BASH_REMATCH[2]}" ]; then
            echo "ok   $song part $part: ${BASH_REMATCH[1]} notes"
        else
            echo "FAIL $song part $part (exit $rc): ${res:-no result}"; tail -5 "$log" | sed 's/^/     /'; fail=1
        fi
        rm -f "$log"
    done
done
[ "${SMOKE_VOCALS:-1}" = 0 ] && exit $fail
# the vocals: the bot sings the MIDI song's part through the pitch detector; finishing it is enough
log=$(mktemp)
SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=$root/assets/ GHV_SHOTS=shots/ GHV_FIXED=1 GHV_AUTOPLAY=1 \
    GHV_SONG="Test Song Vocals" GHV_PART=6 GHV_DIFF=1 timeout 240 $root/build-pc/ghvita >"$log" 2>&1 &
pid=$!
while kill -0 $pid 2>/dev/null && ! grep -q "^result:" "$log"; do sleep 1; done
sleep 1; kill $pid 2>/dev/null; wait $pid 2>/dev/null
res=$(grep "^result:" "$log" | head -1)
if [[ "$res" =~ ^result:\ done ]]; then echo "ok   Test Song Vocals vocals: ${res#*, score }" | cut -c1-80
else echo "FAIL Test Song Vocals vocals: ${res:-no result}"; tail -5 "$log" | sed 's/^/     /'; fail=1; fi
rm -f "$log"
# every venue's shading is for the venue as it is now (tools/venue_shade.sh makes it again)
log=$(mktemp); echo "1 quit" > $D/quit.txt
SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=$root/assets/ GHV_FIXED=1 GHV_NODISCFIND=1 GHV_SHADECHECK=1 GHV_SCRIPT=$D/quit.txt timeout 240 $root/build-pc/ghvita >"$log" 2>&1
res=$(grep "^venues: shading fits" "$log" | head -1)
if [[ "$res" =~ fits\ ([0-9]+)\ of\ ([0-9]+) ]] && [ "${BASH_REMATCH[1]}" = "${BASH_REMATCH[2]}" ]; then echo "ok   ${res#venues: }"
else echo "FAIL ${res:-nobody went through the venues}"; grep "^venues: " "$log" | head -5 | sed 's/^/     /'; fail=1; fi
rm -f "$log"
# a big window, a controller, a song that isn't the first thing after the start
GHV_WINDOW= bash ./bigscreen.sh || fail=1
exit $fail
