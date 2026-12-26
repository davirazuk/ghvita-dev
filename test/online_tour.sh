#!/bin/bash
# Two copies play a Tour together, its first two shows: a pedal each: the points must add up the same on both, and the next show be dealt.
set -u
cd "$(dirname "$0")"
root=..; bin=${GHV_BIN:-$root/build-pc/ghvita}; shows=${1:-2}
logs=() pids=()
rm -rf data_ot0 data_ot1
for i in 0 1; do
    mkdir -p data_ot$i/songs && for t in 1 2; do cp -r "songs/Test Song $t" data_ot$i/songs/ 2>/dev/null || cp -r songs/*"Test Song $t"* data_ot$i/songs/; done
    logs+=("$(mktemp)")
    role=host; [ $i = 1 ] && role=join
    SDL_AUDIODRIVER=dummy GHV_DATA=data_ot$i/ GHV_ASSETS=${GHV_ASSETS:-${SMOKE_ASSETS:-$root/assets/}} GHV_SHOTS=shots/ GHV_AUTOPLAY=1 GHV_P2P_LOOPBACK=1 GHV_P2P_PORT=${PORT:-} \
        GHV_WINDOW=960x544 GHV_MPAUTO=$role GHV_MPSONG="Test Song 1" GHV_MPMODE=4 GHV_MPLOOP=1 GHV_TOURSHORT=1 GHV_TOURPEDAL=$((i * 11)) \
        GHV_PART=0 GHV_DIFF=$((3 - i)) timeout 400 $bin >"${logs[$i]}" 2>&1 &
    pids+=($!)
    sleep 1
done
for k in $(seq 390); do
    grep -q "^tour: show $shows over" "${logs[0]}" && break
    kill -0 ${pids[0]} 2>/dev/null && kill -0 ${pids[1]} 2>/dev/null || break
    sleep 1
done
sleep 3
kill ${pids[@]} 2>/dev/null; wait 2>/dev/null
want=0
for r in $(grep -h "^result: done" "${logs[0]}" "${logs[1]}" | sed 's/.*score \([0-9]*\).*/\1/'); do want=$((want + r)); done
line=$(grep "^tour: show $shows over" "${logs[0]}"); got=$(echo "$line" | awk '{print $5 + $6 + $7 + $8}')
if [ -n "$line" ] && [ "$got" = "$want" ]; then echo "ok   a tour online: ${line:6}"; rc=0; else echo "FAIL a tour online: ${line:-no show counted}, $want between them"; tail -4 "${logs[0]}" | sed 's/^/     /'; rc=1; fi
[ -n "${KEEP:-}" ] && cp "${logs[0]}" "$KEEP.h" && cp "${logs[1]}" "$KEEP.g"
rm -f "${logs[@]}"; rm -rf data_ot0 data_ot1
exit $rc
