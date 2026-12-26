#!/bin/bash
# same.sh over many of the game's sights: menus, venues (one with a big screen), Star Power, Cardboard, the picture at 75% and 50%, two players.  DATA= ASSETS= A= B= tools/ps5/many.sh OUT [ONLY]
# The builds: -DCMAKE_C_FLAGS=-DGHV_POSE_MAIN, or the band's poses come from other threads and no two runs are the same
set -u
R=$(cd "$(dirname "$0")/../.." && pwd); O=$1; ONLY=${2:-.}; mkdir -p "$O"
song() { printf '140 shot %s_1\n330 shot %s_2\n520 shot %s_3\n540 quit now\n' "$1" "$1" "$1" > "$O/$1.txt"; }
menu() {
    local f=60 n=1
    { for b in $2; do
          if [ "$b" = shot ]; then echo "$f shot $1_$n"; n=$((n+1)); else echo "$f press $b"; echo "$((f+3)) release $b"; fi
          f=$((f+40))
      done; echo "$((f+5)) quit now"; } > "$O/$1.txt"
}
go() { local t=$1; shift; [[ $t =~ $ONLY ]] || return 0; echo "== $t"; "$R/tools/ps5/same.sh" "$O/$t" "$O/$t.txt" "$@" | grep -v '^the PC'; }
# (without anti-aliasing: a window and a picture have their samples in other places, and every edge would be a little different)
export GHV_NOMSAA=${GHV_NOMSAA-1}; [ -n "$GHV_NOMSAA" ] || unset GHV_NOMSAA
S="GHV_AUTOPLAY=1 GHV_PART=0 GHV_DIFF=3 GHV_PLANSEED=7"
menu title "shot cross shot down shot down shot down shot cross shot circle shot"
go title
for v in metalfest scifi harbor castle hob; do song $v; SET="s/^venue = .*/venue = $v/" go $v GHV_SONG=Everlong $S; done
song small; SET="s/^render_scale = .*/render_scale = 50/" go small GHV_SONG=Everlong $S
song mid; SET="s/^render_scale = .*/render_scale = 75/" go mid GHV_SONG=Everlong $S GHV_NOSHARP=1
song cards; SET="s/^band_pictures = .*/band_pictures = 1/" go cards GHV_SONG=Everlong $S
printf '1500 shot star_1\n1700 shot star_2\n1800 shot star_3\n2000 shot star_4\n2010 quit now\n' > "$O/star.txt"; go star "GHV_SONG=Holy Wars" $S
