#!/bin/bash
# The fret hand, close: each of these rockers on a guitar (upper row) and on a bass, six moments of a song each -> OUT/hands.png, and how often it's off the neck. A smoke test can't see a hand
#   GAME= DATA= ASSETS= tools/dev/hands.sh OUT "shirley judy axel" [SONG] [NAME=VALUE ..]        (YAW=0 PITCH=0: from in front; YAW=-50 and YAW=50 PITCH=-15 show the thumb. DIST=1.8 VIS=0.36: how many metres of it)
set -u
[ $# -ge 2 ] || { sed -n 2,3p "$0"; exit 1; }
R=$(cd "$(dirname "$0")/../.." && pwd); O=$1 W=($2) S=${3:-}; shift; shift; [ $# -gt 0 ] && shift; rm -rf "$O"; mkdir -p "$O"; O=$(cd "$O" && pwd)
F=(160 240 340 440 540 640); { for f in "${F[@]}"; do printf '%d shot s%05d\n' "$f" "$f"; done; echo "1200 quit now"; } > "$O/s.txt"
for r in 2 3; do echo "0 7 $r 0 ${YAW:-0} ${PITCH:-0} ${DIST:-1.8} ${VIS:-0.36} 0.5" > "$O/shot$r.txt"; done
one() { local w=$1 r=$2; shift 2; TMO=80 "$R/tools/dev/run.sh" "$O/$w$r" "$O/s.txt" ${S:+"GHV_SONG=$S"} GHV_AUTOPLAY=1 GHV_PART=0 GHV_DIFF=3 GHV_PLANSEED=7 GHV_VIEW=1 GHV_FRETLOG=1 GHV_SHOTFILE="$O/shot$r.txt" \
    "GHV_BAND=drummer_axel vocalist_casey guitarist_$w bassist_$w" GHV_WINDOW=1000x563 GHV_NOBOTTAG=1 "$@" || echo "$w: exit $?"; }
for ((i=0;i<${#W[@]};i+=2)); do for w in "${W[@]:$i:2}"; do one "$w" 2 "$@" & one "$w" 3 "$@" & done; wait; done
python3 - "$O" "${W[@]}" <<'P'
import sys, glob, re
from PIL import Image, ImageDraw
o, w = sys.argv[1], sys.argv[2:]; X, Y = 332, 187
sheet = Image.new('RGB', (6 * X, len(w) * 2 * Y)); d = ImageDraw.Draw(sheet)
for r, n in enumerate(w):
    for role, name in ((2, 'guitarist_' + n), (3, 'bassist_' + n)):
        at = (r * 2 + role - 2) * Y
        for c, f in enumerate(sorted(glob.glob('%s/%s%d/shots/s*.ppm' % (o, n, role)))[:6]):
            sheet.paste(Image.open(f).convert('RGB').resize((X - 2, Y - 2), Image.LANCZOS), (c * X, at))
        d.text((6, at + 4), name, fill=(255, 255, 0))
        # (GHV_FRETLOG, a pose: five fingers of a root, two joints and a tip, each across the neck - its edges are -1 and 1 - and off its face and its back, cm. The knuckles belong outside -1)
        off = thumb = k = 0
        for l in open('%s/%s%d/log' % (o, n, role), errors='replace'):
            v = [float(x) for x in re.findall(r'(-?[\d.]+),-?[\d.]+,-?[\d.]+', l)] if l.startswith('fret %s ' % name) else []
            if len(v) == 20:
                k += 1; off += sum(v[f * 4] for f in range(4)) / 4 > -1; thumb = max(thumb, v[19])
        print('%-22s %s' % (name, '%4d poses, the knuckles over the neck in %.0f%%, the thumb as far as %.2f across' % (k, 100 * off / k, thumb) if k else 'no fret hand here'))
sheet.save(o + '/hands.png')
P
rm -rf "$O"/*/shots
