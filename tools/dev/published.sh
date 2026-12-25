#!/bin/bash
# The Linux package as it's published, its own program and its own art, through a song: what its log misses. Not this tree's: art that never left this computer looks fine in every other test (tools/check_assets.py).
#   DATA=.. tools/dev/published.sh OUT            (1.1 GB fetched into OUT the first time)
set -eu
here=$(cd "$(dirname "$0")" && pwd); O=$1; mkdir -p "$O"; O=$(realpath "$O")
[ -f "$O/GHVita-x86_64.AppImage" ] || gh release download linux -R davirazuk/ghvita -p GHVita-x86_64.AppImage -D "$O"
[ -d "$O/squashfs-root" ] || (cd "$O" && chmod +x GHVita-x86_64.AppImage && ./GHVita-x86_64.AppImage --appimage-extract > /dev/null)
U=$O/squashfs-root/usr; echo "build $(cat "$U/share/ghvita/build.txt")"
printf '1500 shot r0\n2300 shot r1\n3100 shot r2\n3900 shot r3\n3905 quit\n' > "$O/s.txt"
GAME=$U/bin/ghvita ASSETS=$U/share/ghvita/assets bash "$here/run.sh" "$O/run" "$O/s.txt" LD_LIBRARY_PATH="$U/lib" "GHV_SONG=${SONG:-}" GHV_AUTOPLAY=1 GHV_VENUE=castle || echo "it ended with $?"
grep -a "can't open\|no sprite\|can't load\|damaged" "$O/run/log" | sort | uniq -c | sort -rn | head
echo "pictures: $O/run/shots"
