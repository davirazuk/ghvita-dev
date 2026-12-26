#!/bin/bash
# Two copies of the game on this machine meet, sit in the lobby, talk, and play a song together to its results: both
# must get there. (The lobby crashed for everyone from v1102 to v1148 - a row with no name - and no test opened it.)
#   test/online.sh [mode]      0 versus, 1 battle, 2 co-op
set -u
cd "$(dirname "$0")"
root=..
logs=() pids=()
rm -rf data_on0 data_on1
for i in 0 1; do
    mkdir -p data_on$i && ln -sfn ../songs data_on$i/songs
    logs+=("$(mktemp)")
    role=host; [ $i = 1 ] && role=join
    SDL_AUDIODRIVER=dummy GHV_DATA=data_on$i/ GHV_ASSETS=${SMOKE_ASSETS:-$root/assets/} GHV_SHOTS=shots/ GHV_AUTOPLAY=1 GHV_P2P_LOOPBACK=1 \
        GHV_WINDOW=960x544 GHV_MPAUTO=$role GHV_MPSONG="Test Song 1" GHV_MPMODE=${1:-0} GHV_MPSAY="hello from $i" \
        GHV_PART=$i GHV_DIFF=3 timeout 150 $root/build-pc/ghvita >"${logs[$i]}" 2>&1 &
    pids+=($!)
    sleep 1
done
for k in $(seq 140); do
    n=0; up=0
    for i in 0 1; do grep -q "^result:" "${logs[$i]}" && n=$((n + 1)); kill -0 ${pids[$i]} 2>/dev/null && up=$((up + 1)); done
    { [ $n = 2 ] || [ $up -lt 2 ]; } && break
    sleep 1
done
sleep 2             # (the results screen, drawn a while)
fail=0
for i in 0 1; do
    kill -0 ${pids[$i]} 2>/dev/null && alive=1 || alive=0
    kill ${pids[$i]} 2>/dev/null; wait ${pids[$i]} 2>/dev/null
    res=$(grep "^result:" "${logs[$i]}" | head -1)
    if [[ "$res" =~ ^result:\ done ]] && [ $alive = 1 ]; then echo "ok   online, player $((i + 1)): ${res:0:60}"
    else echo "FAIL online, player $((i + 1)): ${res:-no result}"; tail -5 "${logs[$i]}" | sed 's/^/     /'; fail=1; fi
    rm -f "${logs[$i]}"
done
rm -rf data_on0 data_on1
exit $fail
