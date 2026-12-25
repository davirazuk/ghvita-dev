#!/bin/bash
# How far the picture's framing moves in the second after each cut of a song: it should begin where it stays. (2026-12-25: one cut in six began up to 300 pixels off and crept back, for weeks, and in stills nobody could tell.)
#   GAME=.. DATA=.. tools/dev/slides.sh "SONG" VENUE [PART] [SEED]
set -eu
here=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; echo "13500 quit" > "$T/s.txt"
bash "$here/run.sh" "$T/r" "$T/s.txt" "GHV_SONG=$1" GHV_VENUE="$2" GHV_PART="${3:-0}" GHV_PLANSEED="${4:-7}" GHV_AUTOPLAY=1 GHV_FRAMINGLOG=1 GHV_CAMLOG=1 GHV_WINDOW="${WIN:-640x400}" || true
python3 - "$T/r/log" <<'P'
import re, sys
frames, kind = [], ''
for l in open(sys.argv[1], errors='replace'):
    if l.startswith('cine:'):
        kind = l[5:80].strip()
    m = re.match(r'framing t(\S+) shot (\S+) who (\S+) big (\S+?)( cut| go)?: .* at (\S+) (\S+) x(\S+);', l)
    if m:
        e = [float(m[1]), m[5] == ' cut', float(m[6]), float(m[7]), m[2], m[3], kind]
        if frames and frames[-1][0] == e[0]:        # (several tried in one frame: the last is the one that's seen)
            e[1] = e[1] or frames[-1][1]
            frames[-1] = e
        else:
            frames.append(e)
cuts = [i for i, e in enumerate(frames) if e[1]]
moved = []
for a, b in zip(cuts, cuts[1:] + [len(frames)]):
    j = a
    while j + 1 < b and frames[j + 1][0] <= frames[a][0] + 1:
        j += 1
    moved.append((max(abs(frames[j][2] - frames[a][2]), abs(frames[j][3] - frames[a][3])), frames[a]))
print('%d cuts; framing moved over 60 pixels in the next second: %d, over 30: %d' % (len(moved), sum(x[0] > 60 for x in moved), sum(x[0] > 30 for x in moved)))
for d, e in sorted(moved, key=lambda x: -x[0])[:5]:
    print('   at %.2f s, shot %s of %s: %.0f; %s' % (e[0], e[4], e[5], d, e[6]))
P
