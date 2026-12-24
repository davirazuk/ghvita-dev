#!/bin/sh
# Does it still build where it isn't Linux? Windows, Android and the web leave out what's inside "#if ... __linux__":
# a function put there by mistake links here and nowhere else (v1156: gfx_tidy, and three of the four builds fell).
# Compiled and linked as they see it, before a push. usage: tools/check_ports.sh [build folder]
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$here/build/ports}
mkdir -p "$out"
cd "$out"
[ -f build.ninja ] || cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-O0 -g0 -w -U__linux__ -U__linux -Ulinux -D__gnu_linux__" "$here" > /dev/null
ninja 2>&1 | grep -E "error|undefined|FAILED" && exit 1
[ -x ghvita ] && echo "the other platforms' code builds and links"

# And every source as Windows itself reads it, by MinGW's own headers (v1234: a variable called "near", which windows.h
# has as a word of its own, built everywhere but there). They're taken once from Arch's mirror into a folder in the
# cache, nothing is installed; without clang or pacman this part's left out, and says so
hdr=${GHV_WINHDR:-${XDG_CACHE_HOME:-$HOME/.cache}/ghv-winhdr}
if ! command -v clang > /dev/null; then
    echo "(no clang here: Windows not checked)"
    exit 0
fi
if [ ! -f "$hdr/include/windows.h" ]; then
    mkdir -p "$hdr/get"
    for k in mingw-w64-headers mingw-w64-winpthreads; do
        u=$(pacman -Sp $k 2> /dev/null | grep "/$k-" | tail -1)
        [ -n "$u" ] && curl -sfL -o "$hdr/get/$k.tar.zst" "$u" && tar --zstd -xf "$hdr/get/$k.tar.zst" -C "$hdr/get" usr/x86_64-w64-mingw32/include
    done
    [ -d "$hdr/get/usr/x86_64-w64-mingw32/include" ] && mv "$hdr/get/usr/x86_64-w64-mingw32/include" "$hdr/include"
    rm -rf "$hdr/get"
fi
if [ ! -f "$hdr/include/windows.h" ]; then
    echo "(no Windows headers to be had here: Windows not checked)"
    exit 0
fi
# (the libraries' headers are this machine's own, by name: its C library's must stay out of it)
rm -rf "$hdr/libs" && mkdir -p "$hdr/libs"
for h in SDL2 curl opus ogg vorbis zlib.h zconf.h zlib_name_mangling.h mpg123.h fmt123.h archive.h archive_entry.h opusfile.h; do
    [ -e "/usr/include/$h" ] && ln -s "/usr/include/$h" "$hdr/libs/$h"
done
cd "$here"
bad=$(ls src/*.c | grep -vE "plat_vita|updater_main" | xargs -P "$(nproc)" -I{} sh -c "clang --target=x86_64-w64-mingw32 -std=gnu99 -fsyntax-only -w -nostdlibinc \
    -isystem '$hdr/include' -I'$hdr/libs' -I'$hdr/libs/SDL2' -I'$hdr/libs/opus' -Isrc -Isrc/ext/include -include src/wincompat.h -DGHV_BUILD=1 {} 2>&1 | grep -E 'error' | head -4")
if [ -n "$bad" ]; then
    echo "$bad"
    echo "Windows wouldn't build"
    exit 1
fi
echo "and every source builds as Windows reads it"
