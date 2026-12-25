#!/bin/bash
# Garbage at what reads other people's files and packets, for SECONDS each (default 40): charts, the band's messages, raw packets, JSON. And at the languages. Needs clang.
# Nothing leaves the machine: every socket call is a stub.   test/fuzz/run.sh [SECONDS]
set -u
cd "$(dirname "$0")"
src=../../src; out=$(mktemp -d); sec=${1:-40}; fail=0
F="-std=gnu11 -DGHV_BUILD=1 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -I$src -I$src/ext"
clang $F chart.c stubs.c $src/chart.c $src/songconv.c $src/cues.c -lm -o $out/chart || exit 1
clang $F messages.c -lm -o $out/messages || exit 1
clang $F packets.c -lm -o $out/packets || exit 1
clang $F json.c $src/json.c -lm -o $out/json || exit 1
clang -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I$src lang.c -o $out/lang || exit 1
(cd $out && nice -n 19 ./lang $sec > lang.log 2>&1 && echo "ok   $(cat lang.log)" || { echo "FAIL lang"; tail -3 lang.log; touch lang.bad; }) &
for t in chart messages packets json; do
    mkdir -p $out/c_$t
    (cd $out && nice -n 19 ./$t c_$t -max_len=4000 -max_total_time=$sec -timeout=5 -close_fd_mask=1 > $t.log 2>&1; echo $? > $t.rc) &
done
wait
for t in chart messages packets json; do
    if [ "$(cat $out/$t.rc)" = 0 ]; then echo "ok   $t: $(grep -o 'Done [0-9]* runs' $out/$t.log)"
    else echo "FAIL $t"; grep -m3 -E "ERROR|runtime error|SUMMARY" $out/$t.log; fail=1; fi
done
[ -e $out/lang.bad ] && fail=1
rm -rf $out /dev/shm/ghvfz_*
exit $fail
