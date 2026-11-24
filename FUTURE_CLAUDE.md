# FUTURE_CLAUDE.md — read this before working on this repo

## The user's actual goal (as of 2026-11-24)

The user found **irxd/guitar-hero-vita** and says it is "better on every aspect". They want this project moved
toward it. Their words: *"make the stuff better and built more on real GH stuff to be more accurate cause the plan
was a port from the start"*. They also asked for **notes for future Claude work** — this file is it. Keep it
updated at the end of every task.

They explicitly asked to **remove the "your own copies of the games" language** from the README/descriptions.
That text is gone from README now. Do not add it back.

## What the other repo actually is

`https://github.com/irxd/guitar-hero-vita` — **not** a from-scratch game. It is a PS Vita port of
**Guitar Dream Engine's `gd-game-01`**, a clean-room C++20/SDL3/OpenGL reimplementation of Guitar Hero (PS2, 2005).
Upstream: `https://github.com/mbracali/prj-gd-engine`. The Vita repo contains **only a platform layer (`vita/`),
~54 small patches (`patches/NNNN-*.patch`), tools and docs**. It does not contain the game itself or any game
assets; the user supplies their own PS2 disc image at runtime.

That is why its band, venues, crowd and camera look like real Guitar Hero: it renders the engine's actual scene.
Our repo's `tools/band.py` / `tools/venue3d.py` bake approximations from exported art, which is why the user says
the band/venue look "totally different".

Licence of the reference port: PolyForm Noncommercial 1.0.0 plus extra terms. **Do not copy its code or ship its
assets.** Reading its patches to learn techniques is fine. Keep attribution if any code is adapted.

## What is already done here (2026-11-24)

- Release **v424** published with all four builds: Vita VPK, Android APK, Windows ZIP, Linux AppImage.
- Vita build was broken for days: `vita-elf-create` needed ~5.5 KB between the first LOAD segment (ends
  `0x8137fc00`) and the next one. `.init_array`/`.fini_array` landed at `0x81380000`, inside that gap. Fixed in
  `CMakeLists.txt` by `--section-start=.init_array=0x81382000`. **Do not remove that flag.** Moving `.data` or
  `.bss` instead does NOT work (a separate `.bss` LOAD makes libelf report "Layout error: overlapping sections").
- Browser edition in `web/index.html`: single self-contained file, **no file import at all** — five built-in songs
  with charts generated in JS and a Web Audio backing band (kick/snare/hats/bass/chords from each song's BPM), so
  it plays immediately. GH3-style note motion toggle (24 steps/s), GH3 dark highway + streak rail, World Tour-ish
  stage with four-piece band and crowd, rebindable keys. Working URL:
  <https://raw.githack.com/davirazuk/ghvita/main/web/index.html>
  The user rejected the folder/file picker entirely: *"Remova importação inteiramente tudo deveria estar pronto
  direto"*. Do not bring it back.
- The user also asked that **every version stay equal** (same features across Vita/Android/Windows/Linux/browser).
  Check all platforms before finishing a feature; the browser's GH3 highway toggle corresponds to the native
  `O_STEPS` option, and the keyboard remap option is native-only but has a browser equivalent in its settings panel.
  GitHub Pages is **not enabled** (the fine-grained PAT returns 404/422 on `/pages`). If a token with Pages
  permission is available, set Pages source to `/web` on `main` and update the README link to
  `https://davirazuk.github.io/ghvita/`.
- Song sharing now matches by **charter** as well as artist/name; the share list shows the charter.
- Free-space display on Android reads the real data folder; total songs size is shown.
- PC keyboard remapping (Options > Controls > Keyboard keys) — confirm is **Z**, X is Back.

## Techniques worth porting from irxd/guitar-hero-vita (highest value first)

These are the ideas that made the other port fast and accurate. Read the actual patches before implementing;

| Their patch | What it does | How it could apply here |
|---|---|---|
| `0008-vita-frame-phases`, `0009-vita-venue-phases` | Splits a frame into phases so GPU/CPU work overlaps and spikes are bounded | `src/plat_vita.c` already has `plat_perf_trouble`/eco clocks; add explicit phase budgeting in `game_draw` |
| `0016-vita-view-culling` | Skips venue parts outside the camera | `src/band3d.c` / venue drawing currently draws all parts; add frustum test |
| `0018-vita-crowd-lod`, `0045-vita-crowd-sprites` | Crowd LOD and sprite impostors | our crowd is procedural in the browser build; the native build's crowd is in `band3d.c` |
| `0019-vita-merged-characters` | Merges character meshes to cut draw calls | `tools/band.py` bakes `.b3d`; merge at bake time |
| `0006-vita-movie-worker`, `0031-vita-fast-movie-decode`, `0033-vita-neon-mpeg2` | Background movie decode | `src/decoder.c` / `moggdec.c` operate on the main worker; consider a dedicated thread |
| `0036-vita-rear-touch-strum`, `0037-vita-whammy-both-sticks`, `0039-vita-joypad-strum`, `0024-vita-button-layout` | Input options | check `src/plat_vita.c` — we already have rear whammy and several layouts; add rear-touch **strum** and whammy on **both** sticks if missing |
| `0028-vita-crowd-at-60`, `0049-vita-default-60fps` | 60 fps targets | our eco clock mode starts at 333/222; consider defaulting to full clocks when the venue is small |
| `0053-vita-free-crowd-render-targets`, `0052-vita-free-flare-queries` | Frees GPU resources between songs | `src/gfx.c` / `res.c` resource lifetime audit |
| `docs/port-plan.md` | Exhaustive hardware measurements and plan | use as the template for our own `docs/PORT-PLAN.md` |

Full copies of the reference docs and the most relevant patches were downloaded to
`/tmp/opencode/refgh/` during this session (ephemeral — re-download if needed).

## Strategic direction to discuss with the user (not done)

The user says the plan was always a port. There are two honest paths:

1. **Pivot to a real port**: create `upstream/` (git-ignored) with `mbracali/prj-gd-engine`, keep this repo's
   `vita/` platform layer and small `#if defined(__vita__)` patches, and retire `tools/band.py`/`venue3d.py`
   approximations. This is a large task and needs the user to confirm the licence (PolyForm NC) and supply a disc.
   Do NOT start this without asking — it changes the project's nature and licence.
2. **Keep the standalone game but make the stage accurate**: rework `tools/band.py` + `tools/venue3d.py` to match
   World Tour's actual stage layout (drums back-centre on a riser, singer front-centre at the mic, guitarist left,
   bassist right), with the real venue camera shots and crowd LOD. This is what the browser edition now imitates in
   canvas; port that composition back into the native renderer.

Ask the user which one they want before doing a large rewrite.

## Known rough edges in this repo

- `web/index.html` has no automated test yet; run `node --check` on the extracted `<script>` after edits
  (extract with a regex, write to a temp `.js`, then `node --check`).
- GitHub Actions: the Release job bakes art with Blender and smoke-tests the desktop build; it takes ~20 min.
  Watch with `/actions/runs/{id}`; the PAT is not stored in the repo.
- Windows build needs `stat`, not `lstat`, in `songs.c` (MinGW has no `lstat`). Already fixed.
- The SmartScreen dialog on the user's Windows machine has no "More info" button (managed/school PC). The browser
  edition is the reliable workaround there; alternatively `Unblock-File` or disable SmartScreen temporarily.
