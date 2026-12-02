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
rm -f "$OBJ/net.o"              # an earlier build's curl version would still be linked from the object folder
PORTS="-sUSE_SDL=2 -sUSE_VORBIS=1 -sUSE_OGG=1 -sUSE_MPG123=1 -sUSE_ZLIB=1"
# tools/web/opusfile.h stands in for libopusfile's own header (the browser build has no libopusfile)
CF="-O2 -I$ROOT/src -I$ROOT/src/ext/include -I$ROOT/tools/web -I$INC $PORTS -DGHV_BUILD=$BUILD -Wno-everything"
# the ports build once, on their own, before the parallel compile
emcc $CF -c "$ROOT/src/plat_sdl.c" -o "$OBJ/plat_sdl.o"
pids=()
for f in $SRCS tools/web/net_web.c tools/web/web_zip.c tools/web/stubs.c; do
    emcc $CF -c "$ROOT/$f" -o "$OBJ/$(basename "$f" .c).o" & pids+=($!)
    if (( ${#pids[@]} >= $(nproc) )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
done
for p in "${pids[@]}"; do wait "$p"; done
emcc "$OBJ"/*.o -o "$OUT/ghvita.js" $PORTS -O2 \
    -sLEGACY_GL_EMULATION=1 -sGL_UNSAFE_OPTS=0 -sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=262144 -sFETCH=1 \
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sSTACK_SIZE=4194304 \
    -sFORCE_FILESYSTEM=1 -lidbfs.js -sEXPORTED_RUNTIME_METHODS=FS,ENV,UTF8ToString,addRunDependency,removeRunDependency,FS_createPath,FS_createDataFile,FS_createPreloadedFile,FS_unlink \
    -sENVIRONMENT=web -sEXIT_RUNTIME=0
echo "built $OUT/ghvita.js + ghvita.wasm (build $BUILD)"
