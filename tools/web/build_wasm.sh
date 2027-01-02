#!/bin/bash
# Builds the browser edition (the C game through Emscripten) into $OUT (default build-web/).
# Needs: emsdk activated (source emsdk_env.sh), and the curl/libarchive/opus -dev headers installed on the host
# (they are only used for declarations; tools/web/stubs.c makes network, archives and Opus fail cleanly).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${OUT:-$ROOT/build-web}
OBJ=$OUT/obj
INC=$OUT/inc
mkdir -p "$OBJ" "$INC/opus"
# host headers for the stubbed libraries (HOSTINC: where they are, for a build off a prefix)
HOSTINC=${HOSTINC:-/usr/include}
CURLH=$(dirname "$(find "$HOSTINC" -path '*curl/curl.h' | head -1)")
cp -r "$CURLH" "$INC/"
cp "$HOSTINC/archive.h" "$HOSTINC/archive_entry.h" "$INC/"
cp "$HOSTINC"/opus/*.h "$INC/opus/"; cp "$HOSTINC"/opus/*.h "$INC/"
# GHV_BUILD: the release number (a shallow clone counts too few commits)
BUILD=${GHV_BUILD:-$(git -C "$ROOT" rev-list --count HEAD)}
SRCS=$(sed -n '/^set(SRCS/,/)$/p' "$ROOT/CMakeLists.txt" | tr -d '()' | sed 's/set\|SRCS//g' | tr -s ' \n' ' ')
# the browser's HTTPS is emscripten_fetch, not curl (tools/web/net_web.c; the curl declarations are for the other stubs)
SRCS=${SRCS//src\/net.c/}
rm -f "$OBJ/net.o" "$OBJ/stubs.o" "$OBJ/decoder.o"              # an earlier build's curl version would still be linked from the object folder
PORTS="-sUSE_SDL=2 -sUSE_VORBIS=1 -sUSE_OGG=1 -sUSE_MPG123=1 -sUSE_ZLIB=1"
# Opus: libopus + libopusfile built from Xiph's sources (Emscripten has no port), so .opus songs (most downloaded
# charts) play in the browser too. Pinned tags, fetched once into $OUT/third (OPUS_SRC / OPUSFILE_SRC: local copies).
# If they can't be fetched or built, the old stand-in (tools/web/opusfile.h + stubs) is used and Opus songs are skipped.
build_opus() {
    bash -euo pipefail -c '
        emcmake cmake -S "$OPUS_SRC" -B "$THIRD/opus-build" -DCMAKE_BUILD_TYPE=Release -DOPUS_BUILD_TESTING=OFF \
            -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF \
            -DOPUS_STACK_PROTECTOR=OFF -DOPUS_FORTIFY_SOURCE=OFF >/dev/null
        cmake --build "$THIRD/opus-build" -j"$(nproc)" >/dev/null
        mkdir -p "$THIRD/opusfile-obj"
        for f in info internal opusfile stream; do
            emcc -O2 -sUSE_OGG=1 -I"$OPUS_SRC/include" -I"$OPUSFILE_SRC/include" -DOP_DISABLE_HTTP -DOP_DISABLE_FLOAT_API \
                -DOP_FIXED_POINT -Wno-everything -c "$OPUSFILE_SRC/src/$f.c" -o "$THIRD/opusfile-obj/$f.o"
        done
        cp "$THIRD/opus-build/libopus.a" "$OPUS_LIB.tmp"
        emar rcs "$OPUS_LIB.tmp" "$THIRD"/opusfile-obj/*.o
        mv "$OPUS_LIB.tmp" "$OPUS_LIB"
    ' _
}
THIRD=$OUT/third
OPUS_SRC=${OPUS_SRC:-$THIRD/opus}
OPUSFILE_SRC=${OPUSFILE_SRC:-$THIRD/opusfile}
OPUS_LIB=$THIRD/libopus_web.a
export THIRD OPUS_SRC OPUSFILE_SRC OPUS_LIB      # (build_opus runs its steps in a bash of its own)
OPUSF=""
mkdir -p "$THIRD"
[ -d "$OPUS_SRC/src" ] || git clone -q --depth 1 -b v1.5.2 https://github.com/xiph/opus.git "$OPUS_SRC" || true
[ -d "$OPUSFILE_SRC/src" ] || git clone -q --depth 1 -b v0.12 https://github.com/xiph/opusfile.git "$OPUSFILE_SRC" || true
if [ -d "$OPUS_SRC/src" ] && [ -d "$OPUSFILE_SRC/src" ]; then
    if [ ! -f "$OPUS_LIB" ]; then
        build_opus || { rm -f "$OPUS_LIB" "$OPUS_LIB.tmp"; echo "Opus for the browser didn't build: Opus songs stay skipped there"; }
    fi
    if [ -f "$OPUS_LIB" ]; then
        mkdir -p "$THIRD/inc/opus"
        cp "$OPUS_SRC"/include/*.h "$THIRD/inc/opus/"
        cp "$OPUSFILE_SRC/include/opusfile.h" "$THIRD/inc/"
        OPUSF="-I$THIRD/inc -I$THIRD/inc/opus -DGHV_WEB_OPUS"
    fi
fi
# without them, tools/web/opusfile.h stands in for libopusfile's own header (and stubs.c fails its calls cleanly)
CF="-O2 $OPUSF -I$ROOT/src -I$ROOT/src/ext/include -I$ROOT/tools/web -I$INC $PORTS -DGHV_BUILD=$BUILD -Wno-everything"
# the ports build once, on their own, before the parallel compile
emcc $CF -c "$ROOT/src/plat_sdl.c" -o "$OBJ/plat_sdl.o"
LIBS=""
[ -n "$OPUSF" ] && LIBS="$OPUS_LIB"
# Two of them: one that works four numbers at a time (WebAssembly's vectors, in every browser since the spring of 2023), and one for a browser older
# than that. The page asks for ghvita.js, as ever: a few lines that see which this browser can have (tools/web/pick.js)
build_one() {           # name, compiler flags
    local name=$1 cf="$CF $2" o="$OBJ/$1" pids=() f p
    mkdir -p "$o"
    rm -f "$o"/*.o
    for f in $SRCS src/plat_sdl.c tools/web/net_web.c tools/web/web_zip.c tools/web/stubs.c tools/web/gl_web.c; do
        # (the band's posing as every other device compiles it: android/app/jni/CMakeLists.txt)
        local more=""; case "$f" in src/band3d.c|src/aec.c) more="-O3 -ffast-math";; esac
        emcc $cf $more -c "$ROOT/$f" -o "$o/$(basename "$f" .c).o" & pids+=($!)
        if (( ${#pids[@]} >= ${GHV_JOBS:-$(nproc)} )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
    done
    for p in "${pids[@]}"; do wait "$p"; done
    emcc "$o"/*.o $LIBS -o "$OUT/$name.js" $PORTS -O2 $2 \
    -sMIN_WEBGL_VERSION=1 -sMAX_WEBGL_VERSION=2 -sGL_TRACK_ERRORS=0 -sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=262144 -sFETCH=1 \
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sSTACK_SIZE=4194304 \
    -sFORCE_FILESYSTEM=1 -lidbfs.js -sEXPORTED_RUNTIME_METHODS=FS,ENV,UTF8ToString,addRunDependency,removeRunDependency,FS_createPath,FS_createDataFile,FS_createPreloadedFile,FS_unlink \
    -sENVIRONMENT=web -sEXIT_RUNTIME=0
}
# (GHV_WEB_CHECK=1: does it still build and link, and no more - tools/check_ports.sh. The quickest way there, nothing of it is for a browser)
if [ "${GHV_WEB_CHECK:-0}" = 1 ]; then CF="${CF/-O2/-O0}"; build_one check ""; echo "the web's builds and links"; exit 0; fi
build_one ghvita_simd "-msimd128"
build_one ghvita_plain ""
cp "$ROOT/tools/web/pick.js" "$OUT/ghvita.js"
# (the page's workflow carries ghvita.wasm along by name: the plain one's, for a page whose browser kept an older ghvita.js)
cp "$OUT/ghvita_plain.wasm" "$OUT/ghvita.wasm"
echo "built $OUT/ghvita.js, with and without vectors (build $BUILD)"
