#!/bin/sh
# Does it still build where it isn't Linux? Windows, Android and the web leave out what's inside "#if ... __linux__":
# a function put there by mistake links here and nowhere else (v1156: gfx_tidy, and three of the four builds fell).
# Compiled and linked as they see it, before a push (tools/local_smoke.sh begins with this). usage: tools/check_ports.sh [build folder]
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$here/build/ports}
mkdir -p "$out"
# (each device's a part of its own, and none waits for another: side by side, a quarter of the processor each. What they say comes at the end, in this order)
n=$(nproc); j=$((n / 4 > 2 ? n / 4 : 2))

others() {
cd "$out"
[ -f build.ninja ] || cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-O0 -g0 -w -U__linux__ -U__linux -Ulinux -D__gnu_linux__" "$here" > /dev/null
if ! ninja -j$j > ninja.log 2>&1; then
    grep -E "error|undefined|FAILED" ninja.log || tail -20 ninja.log
    echo "the other platforms' code wouldn't build"
    exit 1
fi
echo "the other platforms' code builds and links"
}

# The phone's two (OpenGL ES 1.1 as it always had it, and OpenGL ES 3: android/app/jni/CMakeLists.txt) and the web's, linked: 1344 to 1348 each passed all there was here with a function the
# phone and the browser don't have (gfx_smoothed), and neither had an update for a day. Nobody looked
phone() {
and=$HOME/opt/android; ndk=$and/sdk/ndk/27.2.12479018       # (~/opt/android/setup.sh fetches it)
if [ -d "$ndk" ] && [ -d "$and/vcpkg/installed/arm64-android/lib" ]; then
    mkdir -p "$out/deps" && ln -sfn "$and/vcpkg/installed/arm64-android" "$out/deps/arm64-v8a"
    if ! { cmake -S "$here/android/app/jni" -B "$out/phone" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 \
           -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Debug -DSDL_SRC="$and/SDL2-2.30.9" -DDEPS="$out/deps" -DGHV_BUILD=1 -DGHV_QUICK=ON > "$out/phone.log" 2>&1 &&
           ninja -j$j -C "$out/phone" >> "$out/phone.log" 2>&1; }; then
        grep -E "error|undefined|FAILED" "$out/phone.log" | head -20 || true
        echo "the phone's wouldn't build"
        exit 1
    fi
    echo "the phone's builds and links"
else
    echo "(no Android NDK here: the phone not checked)"
fi
}

web() {
em=${EMSDK:-$HOME/.cache/ssd-tmp/emsdk}
if [ -f "$em/emsdk_env.sh" ]; then
    if ! (export EMSDK_QUIET=1; . "$em/emsdk_env.sh" > /dev/null 2>&1; GHV_WEB_CHECK=1 GHV_JOBS=$((j * 2)) OUT="$out/web" bash "$here/tools/web/build_wasm.sh" > "$out/web.log" 2>&1); then
        grep -E "error|undefined" "$out/web.log" | sort -u | head -20
        echo "the web's wouldn't build"
        exit 1
    fi
    echo "the web's builds and links"
else
    echo "(no emsdk here: the web not checked)"
fi
}

pictures() {
# What Android's own check stops a package for, and no compiler sees: a picture that's only there for one way of holding the phone, or one language, with none
# for the rest (1289 and 1291: the picture the game starts with, one lying down and one upright. Every other device had its update, no phone did)
python3 - "$here/android/app/src/main/res" <<'P'
import os, re, sys
kinds = {}
for d in os.listdir(sys.argv[1]):
    kind, *how = d.split('-')
    if kind in ('drawable', 'mipmap', 'layout', 'raw', 'xml', 'anim', 'font'):
        for f in os.listdir(os.path.join(sys.argv[1], d)):
            kinds.setdefault((kind, f.split('.')[0]), []).append(all(re.fullmatch(r'([lmhtv]|x+h|no|any)dpi|v\d+', h) for h in how))
bad = ['/'.join(k) for k, v in sorted(kinds.items()) if not any(v)]
if bad:
    print('for one way of holding a phone only, and none for the rest: ' + ', '.join(bad))
    print("Android's package wouldn't be made")
    sys.exit(1)
print("Android's pictures are there for everybody")
P
}

vita() {
# And the Vita's own, everything of it a release makes, with a release's settings: the game AND the little updater beside it (v1284: the game had been built
# a dozen times here, by its own name, the updater not once, and it was the updater that didn't build: no release came out, and nobody noticed for an evening)
sdk=${VITASDK:-}
for d in "$HOME/opt/vitasdk" "$HOME/.cache/ghvita-vita/sdk" "$HOME/.cache/ssd-tmp/vita/sdk"; do
    [ -n "$sdk" ] || { [ -x "$d/bin/arm-vita-eabi-gcc" ] && sdk=$d; } || true
done
if [ -n "$sdk" ] && [ -x "$sdk/bin/arm-vita-eabi-gcc" ]; then
    if ! (export VITASDK="$sdk" PATH="$sdk/bin:$PATH"
          cmake -S "$here" -B "$out/vita" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$sdk/share/vita.toolchain.cmake" > "$out/vita.log" 2>&1 &&
          ninja -j$j -C "$out/vita" eboot.bin-self updater.bin-self >> "$out/vita.log" 2>&1); then
        grep -E "error|undefined|FAILED|overlaps" "$out/vita.log" || tail -20 "$out/vita.log"
        echo "the Vita wouldn't build"
        exit 1
    fi
    echo "the Vita's game and its updater build"
else
    echo "(no VitaSDK here: the Vita not checked)"
fi
}

headers() {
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
bad=$(ls src/*.c | grep -vE "plat_vita|updater_main" | xargs -P $j -I{} sh -c "clang --target=x86_64-w64-mingw32 -std=gnu99 -fsyntax-only -w -nostdlibinc \
    -isystem '$hdr/include' -I'$hdr/libs' -I'$hdr/libs/SDL2' -I'$hdr/libs/opus' -Isrc -Isrc/ext/include -include src/wincompat.h -DGHV_BUILD=1 {} 2>&1 | grep -E 'error' | head -4")
if [ -n "$bad" ]; then
    echo "$bad"
    echo "Windows wouldn't build"
    exit 1
fi
echo "and every source builds as Windows reads it"

# And as a phone reads it, a 64 bit one and a 32 bit one, by Android's own C headers (bionic's, open source: from its repository, once) and Khronos'
# OpenGL ES 1.1 ones: what's only in glibc, a type of another size, a function the phone calls by another name
bio=${GHV_BIONIC:-${XDG_CACHE_HOME:-$HOME/.cache}/ghv-bionic}
aosp=https://android.googlesource.com/platform
if [ ! -f "$bio/ready" ]; then
    mkdir -p "$bio/gl/GLES" "$bio/gl/KHR" "$bio/log/android"
    b=refs/heads/android14-release ok=1
    for x in "bionic/+archive/$b/libc/include include" "bionic/+archive/$b/libc/kernel/uapi uapi" "bionic/+archive/$b/libc/kernel/android/uapi android-uapi" \
             "libnativehelper/+archive/$b/include_jni jni"; do
        mkdir -p "$bio/${x##* }" && curl -sfL "$aosp/${x% *}.tar.gz" | tar xz -C "$bio/${x##* }" 2> /dev/null || ok=0
    done
    for h in gl glext glplatform; do curl -sfL -o "$bio/gl/GLES/$h.h" "https://registry.khronos.org/OpenGL/api/GLES/$h.h" || ok=0; done
    curl -sfL -o "$bio/gl/KHR/khrplatform.h" https://registry.khronos.org/EGL/api/KHR/khrplatform.h || ok=0
    curl -sfL "$aosp/system/logging/+/$b/liblog/include/android/log.h?format=TEXT" | base64 -d > "$bio/log/android/log.h" || ok=0
    [ $ok = 1 ] && touch "$bio/ready"
fi
if [ ! -f "$bio/ready" ]; then
    echo "(no Android headers to be had here: phones not checked)"
    exit 0
fi
for t in aarch64-linux-android26 armv7a-linux-androideabi26; do
    arch=asm-arm64; [ "${t#armv7a}" = "$t" ] || arch=asm-arm
    bad=$(ls src/*.c | grep -vE "plat_vita|updater_main" | xargs -P $j -I{} sh -c "clang --target=$t -std=gnu99 -fsyntax-only -w -nostdlibinc \
        -isystem '$bio/include' -isystem '$bio/uapi' -isystem '$bio/uapi/$arch' -isystem '$bio/android-uapi' -isystem '$bio/jni' -isystem '$bio/gl' -isystem '$bio/log' \
        -I'$hdr/libs' -I'$hdr/libs/SDL2' -I'$hdr/libs/opus' -Isrc -Isrc/ext/include -DGHV_BUILD=1 {} 2>&1 | grep -E 'error' | head -4")
    if [ -n "$bad" ]; then
        echo "$bad"
        echo "Android ($t) wouldn't build"
        exit 1
    fi
done
echo "and as a phone does, 64 bit and 32 bit"
}

parts="others phone web pictures vita headers"
for k in $parts; do (set -e; $k) > "$out/said-$k" 2>&1 & eval "pid_$k=$!"; done
bad=0
for k in $parts; do
    eval "wait \$pid_$k" || bad=1
    cat "$out/said-$k"
done
exit $bad
