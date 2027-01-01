#!/bin/bash
# A replay comes to its end. One whose last frame was a hair before its song's end stood still on it for good, and only the pause menu led out. Two runs are made up here that play nothing: one that's
# over 0.2 s after its song, by the tests' own clock (that's the one); and one six seconds longer than its song, with the sound running, as the band's moment at the end makes them.
#   test/replay_end.sh [GAME]
set -u
cd "$(dirname "$0")"
GAME=$(readlink -f "${1:-../build-pc/ghvita}") A=${SMOKE_ASSETS:-$(readlink -f ../assets)/} O=$(mktemp -d)
one() {     # NAME, SECONDS PAST THE SONG, FIXED CLOCK, WHAT IT IS
    local D=$O/$1 pid i
    mkdir -p $D; ln -s "$(readlink -f songs)" $D/songs
    printf 'setup = 1\nbackdrop = 2\nno_band = 1\nno_crowd = 1\nnofail = 1\n' > $D/settings.txt
    python3 - "$D" "$2" <<'P'
import os, re, struct, sys
d = sys.argv[1]; song = d + '/songs/GH Vita Tests - Test Song 1'
ini = open(song + '/' + ('ghvita.ini' if os.path.exists(song + '/ghvita.ini') else 'song.ini')).read()
secs = int(re.search(r'song_length\s*=\s*(\d+)', ini)[1]) / 1000
n = int((secs + float(sys.argv[2]) + 1.2) * 60)
with open(d + '/run.ghr', 'wb') as f:
    f.write(b'GHR1' + struct.pack('<3I', 1, 4, 32) + struct.pack('<256s96s96s7i4xq2ifi', song.encode(), b'Test Song 1', b'GH Vita Tests', 0, 3, 0, 0, 0, 0, 0, 0, n, 0, 0.0, 9999))
    f.write(struct.pack('<i', 8))               # (only the first of its settings, the note speed: the rest are whoever's watching)
    for i in range(n):
        f.write(struct.pack('<d4B4f4x', -1.2 + i / 60, 0, 0, 0, 0, 0, 0, -1, 0))
P
    SDL_AUDIODRIVER=dummy GHV_DATA=$D GHV_ASSETS=$A GHV_FIXED=$3 GHV_NODISCFIND=1 GHV_WINDOW=320x180 GHV_REPLAY=$D/run.ghr timeout 150 "$GAME" > $D/log 2>&1 &
    pid=$!
    for ((i = 0; i < ${REPLAY_WAIT:-140}; i++)); do grep -q '^replay: ended\|^result:' $D/log && break; kill -0 $pid 2>/dev/null || break; sleep 1; done
    kill $pid 2>/dev/null; wait $pid 2>/dev/null
    if grep -q '^replay: ended' $D/log; then echo "ok   a replay comes to its end: $4"
    else echo "FAIL a replay never came to its end: $4"; tail -3 $D/log | sed 's/^/     /' | cut -c1-140; fi
}
one short 0.2 1 "its run over just after the song" > $O/1 &
one long 6 0 "its run six seconds longer than the sound" > $O/2 &
wait
cat $O/1 $O/2; rc=0; grep -q '^FAIL' $O/1 $O/2 && rc=1
rm -rf $O
exit $rc
