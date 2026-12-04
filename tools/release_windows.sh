#!/bin/bash
# The Windows build released from this machine (GitHub Actions is off): cross-built with MinGW against MSYS2's
# mingw64 libraries unpacked in ~/opt/mingw/root (see FUTURE_CLAUDE.md), packed as the zip a PC's updater takes, with
# World Tour's band and venues packed into disc_bake.bin (unpacked on the first run: nothing to import from a disc)
# and without the repository's token, on the public "windows" release
set -e
cd "$(dirname "$0")/.."
R=$HOME/opt/mingw/root/mingw64
N=${GHV_BUILD:-$(git rev-list --count HEAD)}
mkdir -p build-win
(cd build-win && PKG_CONFIG_LIBDIR=$R/lib/pkgconfig cmake .. -G Ninja -DCMAKE_TOOLCHAIN_FILE=$HOME/opt/mingw/toolchain.cmake \
  -DCMAKE_BUILD_TYPE=Release -DSDL2_DIR=$R/lib/cmake/SDL2 -DGHV_BUILD=$N -DCMAKE_C_FLAGS="-I$R/include" \
  -DCMAKE_EXE_LINKER_FLAGS="-L$R/lib -static-libgcc" \
  -DCMAKE_C_STANDARD_LIBRARIES="-Wl,-Bstatic -lpthread -Wl,-Bdynamic -lkernel32 -luser32 -lgdi32 -lshell32 -lole32 -ladvapi32" >/dev/null && ninja >/dev/null)
W=$(mktemp -d); O=$W/GHVita
mkdir -p $O/data/songs $O/assets
cp build-win/ghvita.exe $O/GHVita.exe
# every DLL it loads that isn't Windows' own, and theirs
need() { x86_64-w64-mingw32-objdump -p "$1" | sed -n 's/.*DLL Name: //p'; }
todo=$(need $O/GHVita.exe)
while [ -n "$todo" ]; do
  next=""
  for d in $todo; do
    f=$(ls $R/bin/ 2>/dev/null | grep -ix "$d" | head -1)
    [ -n "$f" ] && [ ! -f "$O/$f" ] && { cp "$R/bin/$f" $O/; next="$next $(need $O/$f)"; }
  done
  todo=$next
done
for d in /usr/lib/gcc/x86_64-w64-mingw32/*-posix/libwinpthread-1.dll /usr/x86_64-w64-mingw32/lib/libwinpthread-1.dll; do [ -f $d ] && [ ! -f $O/libwinpthread-1.dll ] && cp $d $O/; done
# Git for Windows can check text assets out with CRLF; the readers expect LF (CRLF in band.txt hides players)
git config core.autocrlf false 2>/dev/null || true
find assets -type f \( -name '*.txt' -o -name '*.inst' -o -name '*.hair' -o -name '*.rig' -o -name '*.cam' -o -name '*.cam2' -o -name '*.lsh' -o -name '*.crq' \) -exec sed -i 's/\r$//' {} +
python3 tools/disc_bake.py            # the band's and the venues' bake: the game unpacks it on the first run
rsync -a assets/ $O/assets/
rm -rf $O/assets/update_token
printf 'Guitar Hero: Stage Dive for Windows, build %s\r\n\r\nRun GHVita.exe. Put songs (Clone Hero / YARG folders) in data\\songs, or download them in the game.\r\nIt updates itself.\r\n' $N > $O/README.txt
(cd $W && zip -qr GHVita-windows.zip GHVita)
echo $N > $W/version.txt
P=davirazuk/ghvita
gh release view windows -R $P >/dev/null 2>&1 || gh release create windows -R $P --prerelease --title "Guitar Hero: Stage Dive for Windows" --notes "Download GHVita-windows.zip, unzip it anywhere and run GHVita.exe. It updates itself."
gh release upload windows -R $P $W/GHVita-windows.zip $W/version.txt --clobber
ls $O; du -sh $W/GHVita-windows.zip
echo "windows release: build $N"
