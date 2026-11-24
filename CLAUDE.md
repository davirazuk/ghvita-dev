# CLAUDE.md — GH project instructions

Read `FUTURE_CLAUDE.md` first. It is the running log of what was done, what the user asked for, and what is still open.

## Hard rules

1. **Do not break existing builds.** Vita VPK, Android APK, Windows ZIP, Linux AppImage and both browser editions
   must keep building. The user's words: *"eu não quero que nada que já foi feito quebre"*.
2. **Users should only have to update.** No new manual setup, no file picking, no token copying, no account.
   If a feature needs user-supplied game data, stop and ask before implementing it.
3. **The standalone game stays** until a real port is proven. The Guitar Dream Engine work is additive.
4. **Never commit game data** (disc images, extracted `.ark/.hdr/.vgs/.pss`, ripped audio/textures, screenshots
   containing game art). `upstream/` is git-ignored.
5. **Attribution/licence**: if code from `mbracali/prj-gd-engine` or `irxd/guitar-hero-vita` is used, keep their
   SPDX/attribution headers, keep this project non-commercial, and record every change in `CHANGES.md`.
6. End every task by updating `FUTURE_CLAUDE.md` with what changed and what is next.

## Layout

- `src/`, `tools/`, `assets/` — the standalone game (C, SDL2/Vita).
- `web/` — browser editions. `web/classic.html` (canvas, always works), `web/wasm/` (the C game via Emscripten).
- `.github/workflows/` — release + the four device builds. Release takes ~20 min (Blender bake + smoke tests).
- `upstream/` (git-ignored) — clean-room engine, cloned from Guitar Dream Engine; see `docs/PORT-PLAN.md`.
- `patches/` — small, reviewable diffs against upstream, applied by a script; never edit upstream in place.

## Verification tools available

- Syntax check native sources: `gcc -fsyntax-only -Isrc src/<file>.c` (stubs for SDL/GL in `/tmp/opencode/stubs`
  when not present).
- Browser classic edition: extract the `<script>` from `web/classic.html` and run `node --check`.
- WebAssembly rebuild: `/tmp/opencode/build_wasm.sh` (ephemeral emsdk at `/tmp/opencode/emsdk-main`).
- GitHub: REST API with the user's PAT stored temporarily in `/tmp/opencode/.gh_token` (delete after use).
