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
