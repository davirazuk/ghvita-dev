# CHANGES

Every change to the standalone game and to the port workspace is listed here, newest first.

## 2026-11-25

- Browser editions removed from the repository at the user's request. The project is the native game only.
- README rewritten around the four device builds and the Releases page.

- README: documented the working browser URL, the no-WebGL requirement and how to purge the jsDelivr cache.
- Browser: the default page is the canvas edition, which runs on every PC/phone; the WebAssembly build auto-redirects
  to it when WebGL is missing.

- WebAssembly edition: the real C game compiled with Emscripten, clean loading screen, IDBFS persistence for
  settings/scores/progress/songs, a graceful fallback to `classic.html` when WebGL is unavailable, and the full 3D
  band shipped as two small asset bundles (`band3d_models.data`, `band3d_tex.data`) so each file stays under GitHub's
  blob limit. `plat_sdl.c` requests a WebGL 1 context on Emscripten.
- Browser classic edition: five built-in songs with a Web Audio backing band, no file import, GH3-style note motion
  and dark-highway toggles, World Tour-style stage with band and crowd.
- Song sharing matches by charter as well as artist/name; the share list shows the charter.
- Total songs size is shown next to free space; Android free space reads the real data folder.
- Keyboard keys are remappable on PC; confirm is Z (X is Back).
- Vita release packaging fixed: `.init_array`/`.fini_array` moved out of the gap `vita-elf-create` needs.
- Port workspace scaffold added: `CLAUDE.md`, `docs/PORT-PLAN.md`, `patches/` (empty, with rules), `upstream/`
  git-ignored. The standalone game is unchanged by this.
