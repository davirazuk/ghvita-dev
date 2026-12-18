#!/bin/bash
# The release's smoke test on this PC, hidden and muted: about 3 minutes here (with a GPU) against about 20 on
# GitHub's runner (software GL). When it passes, put [smoked] beside [release] in the commit message and the release
# workflow skips its own run of it (.github/workflows/release.yml), so an update is out in about 10 minutes.
#
#   tools/local_smoke.sh && git commit -m "... [release] [smoked]" && git push
set -eu
cd "$(dirname "$0")/.."
cmake --build build-pc -j"$(nproc)"
GHV_HIDDEN=1 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy \
    __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia systemd-run --user --scope -q -p MemoryMax=4G timeout 900 bash test/smoke.sh
echo "smoke test passed: commit with [release] [smoked]"
