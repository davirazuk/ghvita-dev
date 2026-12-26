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
# (SMOKE_JOBS: this many songs at a time. A machine with no graphics chip draws the whole show at 2 to 20 pictures a second, a processor's thread going through every head in the crowd: eight songs one after
#  the other took GitHub's half an hour, the two longest over their 240 s, and build 1299 came out nowhere. Notes and scores are the same in the dark, so one song has it all and the others only the highway)
J=${SMOKE_JOBS:-$([ -n "${GITHUB_ACTIONS:-}" ] && echo 2 || echo 1)}
O=$(mktemp -d); k=0 pids=()
one() {     # NUMBER SONG PART DIFFICULTY: what came of it in $O/NUMBER, a FAIL if it isn't what it should be
    local song=$2 part=$3 diff=$4 log=$O/$1.log d=$D res rc
    [ "$J" = 1 ] || { d=$D/$1; mkdir -p $d; ln -sfn "$(readlink -f songs)" $d/songs; }
    local win=${GHV_WINDOW:-}
    if [ "$song$part" = "Test Song 10" ]; then rm -f $d/settings.txt; else printf 'backdrop = 2\nno_band = 1\nno_crowd = 1\n' > $d/settings.txt; win=640x360; fi
    # the game stays on the results screen: stop it once the result is out
    SDL_AUDIODRIVER=dummy GHV_DATA=$d/ GHV_ASSETS=${SMOKE_ASSETS:-$root/assets/} GHV_SHOTS=shots/ GHV_FIXED=1 GHV_AUTOPLAY=1 \
        GHV_WINDOW=$win GHV_SONG="$song" GHV_PART=$part GHV_DIFF=$diff timeout 600 $root/build-pc/ghvita >"$log" 2>&1 &
    local pid=$!
    while kill -0 $pid 2>/dev/null && ! grep -q "^result:" "$log"; do sleep 1; done
    sleep 1; kill $pid 2>/dev/null; wait $pid 2>/dev/null; rc=$?
    res=$(grep "^result:" "$log" | head -1)
    if [ $part = 6 ]; then      # the vocals: the bot sings the MIDI song's part through the pitch detector; finishing it is enough
        if [[ "$res" =~ ^result:\ done ]]; then echo "ok   Test Song Vocals vocals: ${res#*, score }" | cut -c1-80
        else echo "FAIL Test Song Vocals vocals (exit $rc): ${res:-no result}"; tail -5 "$log" | sed 's/^/     /'; fi
    elif [[ "$res" =~ ^result:\ done.*\ ([0-9]+)/([0-9]+)\ notes ]] && [ "${BASH_REMATCH[1]}" = "${BASH_REMATCH[2]}" ]; then
        echo "ok   $song part $part: ${BASH_REMATCH[1]} notes"
    else
        echo "FAIL $song part $part (exit $rc): ${res:-no result}"; tail -5 "$log" | sed 's/^/     /'
    fi
}
run() {
    local left=() p
    while :; do
        left=(); for p in ${pids[@]+"${pids[@]}"}; do kill -0 $p 2>/dev/null && left+=($p); done
        [ ${#left[@]} -ge "$J" ] || break
        sleep .3
    done
    k=$((k + 1)); one $k "$@" > $O/$k & pids+=($!)
}
for song in "Test Song 1" "Test Song 2"; do for part in ${SMOKE_PARTS:-0 1 4 5}; do run "$song" $part 3; done; done
[ "${SMOKE_VOCALS:-1}" = 0 ] || run "Test Song Vocals" 6 1
wait "${pids[@]}"
for ((i = 1; i <= k; i++)); do cat $O/$i; done
fail=0; cat $O/[0-9] $O/[0-9][0-9] 2>/dev/null | grep -q "^FAIL" && fail=1
rm -rf $O $D/settings.txt; [ "$J" = 1 ] || rm -rf $D/[0-9] $D/[0-9][0-9]
[ "${SMOKE_VOCALS:-1}" = 0 ] && exit $fail
# every venue's shading is for the venue as it is now (tools/venue_shade.sh makes it again)
log=$(mktemp); echo "1 quit" > $D/quit.txt
SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=${SMOKE_ASSETS:-$root/assets/} GHV_FIXED=1 GHV_NODISCFIND=1 GHV_SHADECHECK=1 GHV_SCRIPT=$D/quit.txt timeout 240 $root/build-pc/ghvita >"$log" 2>&1
res=$(grep "^venues: shading fits" "$log" | head -1)
if [[ "$res" =~ fits\ ([0-9]+)\ of\ ([0-9]+) ]] && [ "${BASH_REMATCH[1]}" = "${BASH_REMATCH[2]}" ]; then echo "ok   ${res#venues: }"
else echo "FAIL ${res:-nobody went through the venues}"; grep "^venues: " "$log" | head -5 | sed 's/^/     /'; fail=1; fi
rm -f "$log"
# a big window, a controller, a song that isn't the first thing after the start
GHV_WINDOW= bash ./bigscreen.sh || fail=1
exit $fail
