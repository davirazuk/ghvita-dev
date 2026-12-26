#!/bin/bash
# The PS5's own update, start to end, on this computer: a PC build that updates as a PS5 does, against a release on this machine.
#   (what it would do if it could put its own files in: a console's can't yet, src/update.c)
#   GAME=a build with -DCMAKE_C_FLAGS='-DGHV_PS5_TEST -DWEB=\"http://127.0.0.1:18765\"' -DGHV_CORE=ON -DGHV_BUILD=1000   DATA= ASSETS=   tools/ps5/update_test.sh OUT
# good: every file goes in, the program marked as one, and the next start says so. damaged: a file that isn't what the list says: nothing's touched. stuck: one that can't be moved in: what had gone in comes back out
set -u; export GHV_PS5_INPLACE=1
R=$(cd "$(dirname "$0")/../.." && pwd); O=$1; rm -rf "$O"; mkdir -p "$O/web/releases/download/ps5"; O=$(realpath "$O"); G=$(realpath "$GAME"); ok=1
python3 -m http.server 18765 --bind 127.0.0.1 --directory "$O/web" > "$O/web.log" 2>&1 & W=$!; trap 'kill $W' EXIT
make_zip() {        # what's in the update; "damaged": one of them not what the list says
    python3 -I - "$O/web/releases/download/ps5/update-from-1000.zip" "$1" <<'P'
import sys, zipfile, zlib
new = {'eboot.bin': b'the new program ' * 9000, 'assets/a.txt': b'new a', 'assets/deep/er/b.txt': b'new b, in folders that are not there yet', 'sce_sys/param.json': b'{"new": 1}'}
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('manifest.txt', ''.join('%d %08x %s\n' % (len(b), zlib.crc32(b), p) for p, b in new.items()))
    for p, b in new.items():
        z.writestr(p, b[:-1] + b'!' if sys.argv[2] == 'damaged' and p == 'assets/a.txt' else b)
P
}
echo 1001 > "$O/web/releases/download/ps5/version.txt"
{ for f in 100 200 300; do echo "$f press cross"; echo "$((f+3)) release cross"; done; echo "420 shot offer"; echo "440 press cross"; echo "443 release cross"; echo "500 waitdl"; echo "800 shot after"; echo "840 press cross"; echo "843 release cross"; echo "1000 quit now"; } > "$O/s.txt"
go() {              # one start of the game: its data and its app folder are what the last one left
    mkdir -p "$O/$1/shots$2"
    env GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy GHV_NODISCFIND=1 GHV_REALPACE=1 GHV_FPS=60 GHV_SHOTWIN=1 GHV_WINDOW=1280x720 GHV_APP="$O/$1/app" GHV_DATA="$O/$1/app/data/" GHV_ASSETS="$(realpath "$ASSETS")/" GHV_SHOTS="$O/$1/shots$2" \
        GHV_SCRIPT="$O/s.txt" GHV_LANG="${LANG_:-en}" timeout 50 nice -n 19 "$G" > "$O/$1/log$2" 2>&1
}
say() { if [ "$2" = "$3" ]; then echo "  ok    $1"; else echo "  WRONG $1: '$2', not '$3'"; ok=0; fi; }
for how in ${ONLY:-good damaged stuck}; do
    A=$O/$how/app; mkdir -p "$A/assets" "$A/sce_sys"; echo old > "$A/eboot.bin"; echo old > "$A/assets/a.txt"; echo old > "$A/sce_sys/param.json"; chmod 644 "$A/eboot.bin"
    cp -r --reflink=auto "$DATA" "$A/data"; rm -rf "$A/data/songs" "$A/data/disc" "$A/data/update"; mkdir -p "$A/data/songs"; echo 1000 > "$A/data/seen.txt"
    make_zip $how; [ $how = stuck ] && { mkdir -p "$A/assets/deep"; echo "a file where a folder should go" > "$A/assets/deep/er"; }
    echo "== $how"; go $how 1; grep -a 'update' "$O/$how/log1" | cut -c1-120 | sed 's/^/        /'
    if [ $how = good ]; then
        say "the program's the new one" "$(head -c 15 "$A/eboot.bin")" "the new program"; say "and marked as one" "$(stat -c %a "$A/eboot.bin")" 777
        say "a picture" "$(cat "$A/assets/a.txt")" "new a"; say "one in new folders" "$(head -c 5 "$A/assets/deep/er/b.txt")" "new b"; say "its name" "$(cat "$A/sce_sys/param.json")" '{"new": 1}'
        echo 1000 > "$O/web/releases/download/ps5/version.txt"; go $how 2; say "the next start says so" "$(grep -ac 'updated to build\|update' "$O/$how/log2" | sed 's/^[1-9].*/said/')" said
        say "nothing left over" "$(ls "$A/data/update" 2>/dev/null | tr '\n' ' ')" ""; echo 1001 > "$O/web/releases/download/ps5/version.txt"
    else
        say "the program's untouched" "$(cat "$A/eboot.bin")" old; say "the picture too" "$(cat "$A/assets/a.txt")" old; say "and its name" "$(cat "$A/sce_sys/param.json")" old
    fi
done
[ $ok = 1 ] && echo "the update works" || echo "THE UPDATE DOESN'T WORK"; [ $ok = 1 ]
