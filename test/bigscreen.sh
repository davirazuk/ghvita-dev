#!/bin/bash
# What no other part of the smoke test sees: a big window, a controller, and a song that isn't the first thing after the start. (v1286 to v1291 had no notes and no cups on any screen of 900 lines or
# more once the menus had been up for some seconds, and a search no controller could type in. Every test passed: they went straight into a song, in a small window, their buttons put in behind the
# controllers' own code.)  Exit 0: the notes and the cups are there, the search takes a pad's letters.   GAME=some/ghvita: another program than build-pc's
set -u
cd "$(dirname "$0")"
root=.. fail=0 G=${GAME:-../build-pc/ghvita} D=data_big; rm -rf $D; mkdir -p $D/shots; ln -sfn ../songs $D/songs
play() {    # NAME SECONDS ENV..: the script on stdin
    local n=$1 s=$2; shift 2; cat > $D/$n.txt
    env SDL_AUDIODRIVER=dummy GHV_DATA=$D/ GHV_ASSETS=${SMOKE_ASSETS:-$root/assets/} GHV_SHOTS=$D/shots/ GHV_FIXED=1 GHV_SHOTWIN=1 GHV_NODISCFIND=1 GHV_SCRIPT=$D/$n.txt "$@" timeout "$s" "$G" > $D/$n.log 2>&1
}
# a song, paused and begun again: by then what's made in the menus' time is in its place
play song 500 GHV_WINDOW=1600x900 GHV_SONG="Test Song 1" GHV_AUTOPLAY=1 GHV_PART=0 GHV_DIFF=3 << 'S'
300 press start
304 release start
360 press down
364 release down
390 press cross
394 release cross
700 shot big1
760 shot big2
820 shot big3
830 quit now
S
if grep -q "^notes and cups: the sharp ones are in" $D/song.log || [ -n "${GAME:-}" ]; then :; else echo "FAIL big screen: the sharp notes never came"; tail -4 $D/song.log | sed 's/^/     /'; fail=1; fi
python3 - $D/shots/big1.ppm $D/shots/big2.ppm $D/shots/big3.ppm << 'P' || fail=1
import sys
def picture(p):
    f = open(p, 'rb'); f.readline(); w, h = map(int, f.readline().split()); f.readline()
    return w, h, f.read()
# the cups across the foot of the highway: a ring of each lane's colour, in its own fifth of it
want = {'green': lambda r, g, b: g > 110 and g > r * 1.7 and g > b * 1.7, 'red': lambda r, g, b: r > 120 and r > g * 2 and r > b * 2, 'yellow': lambda r, g, b: r > 130 and g > 110 and b < min(r, g) * 0.55,
        'blue': lambda r, g, b: b > 110 and b > r * 1.6 and b > g * 1.15, 'orange': lambda r, g, b: r > 130 and r * 0.4 < g < r * 0.78 and b < g * 0.6}
least = {}
for p in sys.argv[1:]:
    try:
        w, h, px = picture(p)
    except OSError:
        print('FAIL big screen: no picture was taken'); sys.exit(1)
    y0, y1, x0, x1 = int(h * .84), int(h * .92), int(w * .30), int(w * .70)
    for i, (n, f) in enumerate(want.items()):
        a, b = x0 + (x1 - x0) * i // 5, x0 + (x1 - x0) * (i + 1) // 5
        c = sum(f(px[k], px[k + 1], px[k + 2]) for y in range(y0, y1, 2) for k in range((y * w + a) * 3, (y * w + b) * 3, 6))
        least[n] = min(least.get(n, 1 << 30), c)
bad = [n for n, c in least.items() if c < 60]
print(('FAIL big screen: no cups (%s)' % ', '.join(bad) if bad else 'ok   big screen: all five cups') + '   ' + ' '.join('%s %d' % k for k in least.items()))
sys.exit(bool(bad))
P
# the search, on a controller alone: into the songs, Triangle, two letters, one taken back, Start
{ f=240; for b in start cross cross cross cross; do echo "$f vpad 1 press $b"; echo "$((f+5)) vpad 1 release $b"; f=$((f+130)); done
  for b in triangle down cross right cross square start; do echo "$f vpad 1 press $b"; echo "$((f+5)) vpad 1 release $b"; f=$((f+40)); done; echo "$((f+60)) quit now"; } | play search 400 GHV_VPADS=1 GHV_WINDOW=1280x720
if grep -q '^text: ' $D/search.log && grep -q '^search: typed "q"' $D/search.log; then echo "ok   the search takes a controller"; else echo "FAIL the search on a controller:"; grep -aE '^text|^search|^controller' $D/search.log | tail -4 | sed 's/^/     /'; fail=1; fi
rm -rf $D
exit $fail
