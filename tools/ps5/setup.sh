#!/bin/bash
# What tools/ps5/build.py builds with, into the kit's folder (GHV_PS5_KIT, ~/.cache/ghvita-ps5): each of them pinned, and not taken if it isn't what it was.
#   tools/ps5/setup.sh            the PS5 payload SDK, the PS5 OpenGL SDK, PacBrew's libraries, the title's start-up code, SDL2 and opusfile (900 MB down, 3 GB there)
#   tools/ps5/setup.sh packer     the two tools a program's made a title with, from that start-up code's own source: built and run in a box (bwrap) with no network and nothing of the home folder in it
# Needs: clang and lld (18 or later), cmake, ninja, git, curl, unzip, python3; bwrap for the packer.
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); K=${GHV_PS5_KIT:-$HOME/.cache/ghvita-ps5}; mkdir -p "$K/dl"; K=$(realpath "$K"); cd "$K"
TEMPLATE=https://github.com/BlackBearRevived/ps5-native-app-boilerplate TEMPLATE_AT=1b8dc01
GLREPO=https://github.com/BlackBearRevived/ps5-opengl GL_AT=v1.0.4
get() { # NAME URL SHA256
    [ -f "dl/$1" ] && echo "$3  dl/$1" | sha256sum -c --quiet 2>/dev/null && return
    curl -fL --retry 3 -o "dl/$1.part" "$2"; echo "$3  dl/$1.part" | sha256sum -c --quiet; mv "dl/$1.part" "dl/$1"
}
if [ "${1:-}" = packer ]; then
    mkdir -p host packer; rm -rf packer/*; cp -r template/tooling template/runtime packer/
    # (the start-up code has this patch in it already since 1b8dc01)
    grep -q relro_origin packer/tooling/native/sce_module_writer.cpp || (cd packer && patch -p1 -s < "$K/gl-src/native-app/boilerplate-relro.patch")
    # (a title's own small heap: ours is app_heap.c's)
    sed -i 's/write_u64(result.data, result.heap_size, std::numeric_limits<std::uint64_t>::max());/write_u64(result.data, result.heap_size, 0x10000000ULL);/' packer/tooling/native/sce_module_writer.cpp
    grep -q 'heap_size, 0x10000000ULL' packer/tooling/native/sce_module_writer.cpp
    # (the box has no network of its own where the host can bring loopback up in a new one; a GitHub
    #  runner can't (RTM_NEWADDR denied): GHV_BWRAP_NET=1 keeps the host's. The sources in it are pinned)
    unshares=(--unshare-user --unshare-ipc --unshare-pid --unshare-uts --unshare-cgroup-try)
    [ -n "${GHV_BWRAP_NET:-}" ] || unshares+=(--unshare-net)
    bwrap "${unshares[@]}" --die-with-parent --ro-bind /usr /usr --ro-bind-try /etc/alternatives /etc/alternatives --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/lib64 /lib64 --proc /proc --dev /dev --tmpfs /tmp --bind "$K/host" /out --ro-bind "$K/packer" /src --chdir /out \
        --clearenv --setenv PATH /usr/bin bash -euc '
        for f in native_app_builder self_container elf_object sce_module_writer libc_builder; do clang++ -std=c++20 -O2 -w -c /src/tooling/native/$f.cpp -o /tmp/$f.o; done
        clang++ /tmp/native_app_builder.o /tmp/self_container.o /tmp/elf_object.o /tmp/sce_module_writer.o -lz -o ps5-native-tool; clang++ /tmp/libc_builder.o -o libc-builder
        ./libc-builder /src/tooling/native/runtime/api-surface.txt /src/tooling/native/runtime/imports.txt /tmp/libc.raw.elf; ./ps5-native-tool self --sign --in /tmp/libc.raw.elf --out libc.prx'
    # (made here from its source, and the same to the byte as its makers say)
    [ "$(sha256sum < host/libc.prx | cut -c1-64)" = "$(cut -c1-64 template/runtime/libc.prx.sha256)" ] || { echo "libc.prx isn't what it should be" >&2; exit 1; }
    echo "the packer's built: tools/ps5/build.py title"; exit
fi
get ps5-payload-sdk.zip https://github.com/ps5-payload-dev/sdk/releases/download/v0.50/ps5-payload-sdk.zip 2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2
get ps5-opengl-sdk.tar.gz $GLREPO/releases/download/$GL_AT/ps5-opengl-sdk-1.0.4.tar.gz 503dd4b62b497b065caeb67655e3f7c949bd72f055f5d9da248c14f1d45653f3
get ports.tar.gz https://github.com/ps5-payload-dev/pacbrew-repo/releases/download/v0.41.1/ps5-payload-dev.tar.gz e811bc2e4676c5bb7f80a8fe928d2985dce599996a5ca6b54da3e72699287887
get opusfile.tar.gz https://downloads.xiph.org/releases/opus/opusfile-0.12.tar.gz 118d8601c12dd6a44f52423e68ca9083cc9f2bfe72da7a8c1acb22a80ae3550b
[ -d sdk ] || { unzip -q dl/ps5-payload-sdk.zip -d sdk.new; mv sdk.new/ps5-payload-sdk sdk; rmdir sdk.new; }
[ -d gl ] || { mkdir gl.new; tar xzf dl/ps5-opengl-sdk.tar.gz -C gl.new --strip-components=1; mv gl.new gl; }
[ -d ports ] || { mkdir ports.new; tar xzf dl/ports.tar.gz -C ports.new --strip-components=5 --wildcards '*/target/user/homebrew/include' '*/target/user/homebrew/lib'; mv ports.new ports; }
at() { [ -d "$1" ] || git clone -q "$2" "$1"; git -C "$1" checkout -q "$3"; }
at template $TEMPLATE $TEMPLATE_AT; at gl-src $GLREPO $GL_AT; at sdl-git https://github.com/ps5-payload-dev/SDL 8c56053f13ca13a0c050de613706ff69eb615836
CC=$K/sdk/bin/prospero-clang AR=$K/sdk/bin/llvm-ar
if [ ! -f sdl/libSDL2.a ] || [ "$R/tools/ps5/sdl/SDL_ps5gl.c" -nt sdl/libSDL2.a ]; then
    rm -rf sdl-src sdl-build; mkdir sdl-src; git -C sdl-git archive HEAD | tar xf - -C sdl-src
    for p in static-ps5 ps5-joystick; do (cd sdl-src && patch -p1 -s < "$K/gl-src/integration/SDL2/$p.patch"); done
    cmake -S "$R/tools/ps5/sdl" -B sdl-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Generic -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_AR="$AR" -DCMAKE_RANLIB="$K/sdk/bin/llvm-ranlib" "-DCMAKE_C_FLAGS=-ffunction-sections -fdata-sections -Wno-unused-command-line-argument" -DSDL_SOURCE="$K/sdl-src" -DGL_SDK="$K/gl/sdk" > sdl.log
    ninja -C sdl-build >> sdl.log; mkdir -p sdl/include; cp sdl-build/sdl/libSDL2.a sdl/; cp -r sdl-build/sdl/include/SDL2 sdl/include/; cp -r sdl-build/sdl/include-config-release/SDL2/. sdl/include/SDL2/
fi
if [ ! -f opusfile/libopusfile.a ]; then
    mkdir -p opusfile/src; tar xzf dl/opusfile.tar.gz -C opusfile/src --strip-components=1; cp -r opusfile/src/include opusfile/
    for f in info internal opusfile stream; do "$CC" -c -O2 -ffunction-sections -fdata-sections -w -Iopusfile/include -isystem ports/include -isystem ports/include/opus opusfile/src/src/$f.c -o opusfile/$f.o; done
    "$AR" rcs opusfile/libopusfile.a opusfile/*.o
fi
echo "the kit's in $K: tools/ps5/build.py elf"
