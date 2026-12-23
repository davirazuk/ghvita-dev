#!/bin/bash
# The Vita build run on an emulated Vita (Vita3K), hidden and muted, driven by a script, with pictures of its screen.
#   tools/vita_emu.sh setup [DIR]                         the VitaSDK, the emulator and the newest release's art (2.5 GB)
#   tools/vita_emu.sh build [DIR]                         this tree's Vita program with the test hooks (test/vita_test.inc)
#   tools/vita_emu.sh run TAG SCRIPT SECONDS [DIR]        a run on a card of its own: DIR/runs/TAG/pref/ux0/data/ghvita
# SCRIPT: GHV_NAME=value lines (the PC's test switches that aren't PC only), and "<frame> press cross", "<frame> release
# cross", "<frame> shot name", "<frame> audiofail now", "<frame> quit". After: log.txt there, shots/*.png.
# What it's good for: the Vita's own code paths, threads, the C library, vitaGL's memory (counted), bad pointers (the
# emulator's log says "Invalid read at .. pc ..": addr2line it on DIR/bt/ghvita). Not for speed: that takes the real one.
set -e
R=$(cd "$(dirname "$0")/.." && pwd); C=$1; shift
case $C in
setup)
    D=${1:-$HOME/.cache/ghvita-vita}; mkdir -p "$D" && cd "$D"
    [ -d vdpm ] || git clone -q --depth 1 https://github.com/vitasdk/vdpm
    [ -d sdk ] || ./vdpm/bootstrap-vitasdk.sh --install-dir "$D/sdk"
    export VITASDK=$D/sdk PATH=$D/sdk/bin:$PATH
    (yes | vdpm install curl-mbedtls mbedtls libarchive un7zip opusfile opus mpg123 bzip2 zstd zlib libvorbis libogg vitaGL vitaShaRK libmathneon SceShaccCgExt taihen) || true
    [ -f Vita3K.AppImage ] || { gh release download continuous -R Vita3K/Vita3K -p Vita3K-x86_64.AppImage -O Vita3K.AppImage; chmod +x Vita3K.AppImage; }
    [ -d v3k ] || { mkdir v3k; (cd v3k && ../Vita3K.AppImage --appimage-extract >/dev/null); }
    mkdir -p pref/ux0/app/GHVX00001 pref/ux0/data/ghvita/songs pref/ur0/data
    [ -f pref/ux0/app/GHVX00001/eboot.bin ] || { gh release download -R davirazuk/ghvita -p GHVita.vpk -O GHVita.vpk; (cd pref/ux0/app/GHVX00001 && unzip -q -o "$D/GHVita.vpk"); }
    echo "put a Vita's libshacccg.suprx in $D/pref/ur0/data, and songs in $D/pref/ux0/data/ghvita/songs";;
build)
    D=${1:-$HOME/.cache/ghvita-vita}; export VITASDK=$D/sdk PATH=$D/sdk/bin:$PATH
    cmake -S "$R" -B "$D/bt" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DGHV_VITATEST=ON >/dev/null
    ninja -C "$D/bt" eboot.bin-self;;
run)
    T=$1 S=$2 SEC=$3 D=${4:-$HOME/.cache/ghvita-vita}; P=$D/runs/$T
    [ -d "$P" ] || { mkdir -p "$P/pref"; cp -r --reflink=auto "$D/pref/." "$P/pref/"; }
    cp "$D/bt/eboot.bin" "$P/pref/ux0/app/GHVX00001/"; G=$P/pref/ux0/data/ghvita; cp "$S" "$G/test.txt"; rm -f "$G"/log.txt "$G"/shots/*
    printf -- '---\ninitial-setup: true\npref-path: %s/\nlog-level: 2\nbackend-renderer: Vulkan\ndisable-surface-sync: false\nhigh-accuracy: true\nshow-welcome: false\ncheck-for-updates-mode: 0\ndiscord-rich-presence: false\n' "$P/pref" > "$P/config.yml"
    mkdir -p "$P"/home/{.config,.cache,.local/share}
    # (Intel's or AMD's driver: on NVIDIA's the surfaces don't come back to the Vita's memory, and the pictures are black)
    HOME=$P/home XDG_CONFIG_HOME=$P/home/.config XDG_DATA_HOME=$P/home/.local/share XDG_CACHE_HOME=$P/home/.cache SDL_AUDIODRIVER=dummy \
    SDL_VIDEODRIVER=x11 QT_QPA_PLATFORM=xcb VK_LOADER_DRIVERS_SELECT=${VKDRV:-*intel*} timeout -k 5 "$SEC" gamescope --backend headless \
    -W 960 -H 544 -w 960 -h 544 -- "$D/v3k/squashfs-root/AppRun" --frontend sdl -c "$P/config.yml" -r GHVX00001 > "$P/run.log" 2>&1 || true
    python3 -I - "$G/shots" <<'P'
import sys,glob
from PIL import Image
for f in glob.glob(sys.argv[1]+'/*.raw'):
    b=open(f,'rb').read(); Image.frombytes('RGBA',(960,544),b).convert('RGB').save(f[:-4]+'.png')
P
    tail -5 "$G/log.txt"; sed 's/\x1b\[[0-9;]*m//g' "$P/run.log" | grep -aoE 'Invalid (read|write) at .*pc 0x[0-9a-f]+\)' | sort | uniq -c | head || true;;
*) sed -n 2,12p "$0"; exit 1;;
esac
