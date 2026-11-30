#!/bin/sh
# Publish GH Vita for every device from this machine, in one go: push, make the Vita build (release.py), mirror it to
# the public repo, then build and publish the Linux AppImage, the Windows zip and the phone's APK from the same commit.
# (GitHub Actions does the same by itself when you run the Release workflow there; this is the local way.)
#
#   tools/release_all.sh --notes "what changed"
#
# The toolchains are in ~/opt (vitasdk, mingw, android, linuxdeploy); see FUTURE_CLAUDE.md.
set -eu

cd "$(dirname "$0")/.."
gh auth status >/dev/null 2>&1 || { echo "Log in first: gh auth login" >&2; exit 1; }
git push
exec python3 tools/release.py "$@"
