# GH Vita

A native Guitar Hero–style rhythm game for handhelds, desktops and the browser. It plays Clone Hero and YARG
songs, and can find and download them on the device itself.

The same game is built for several platforms from one C codebase:

| Platform | What you get |
| --- | --- |
| **PS Vita** | `GHVita.vpk` — the native handheld build |
| **Android** | `GHVita-android.apk` — a sideloadable APK for phones and tablets |
| **Windows** | `GHVita-windows.zip` — unzip and run `GHVita.exe` |
| **Linux** | `GHVita-x86_64.AppImage` — one file, no install |
| **Browser** | `web/index.html` — one self-contained page, five songs built in, no install or WebGL needed |

The four device builds are compiled from the same C sources (`src/`) with the platform layer chosen at build time
(`plat_vita.c` or `plat_sdl.c`).

## What it does

- Guitar, bass, keys, drums and vocals, with singing along over any instrument
- Star Power, solos, sustains and a whammy that bends the part's stem, on a stick, the rear touchpad or a key
- Drums with kicks, two button layouts, forgiving rolls and freestyle in the gaps of the chart
- Tremolo and roll lanes for what no thumb can play, and small slips forgiven without letting mashing through
- World Tour: forty gigs in eight legs, setlists picked from your own songs, an encore and a rank to earn
- Practice: any stretch of a song by its sections, looping, from 50% to full speed
- A song browser with search, ten sorts, filters, favourites and jumping between groups
- A downloader for Chorus Encore and RhythmVerse, with Clone Hero folders, `.sng` packages and Rock Band `.con`
  packages (encrypted audio included); downloads become small Opus stems on the device
- Downloads from Google Drive, Mega, MediaFire and short links, unpacking zip, 7z and RAR, solid RAR archives too
- A venue that follows the song: lights by section and loudness, moving beams, a crowd that jumps with how you're
  doing, screens with the cover, a camera that closes in on the band, and a band that plays its own parts of the chart
- Play Together: two devices anywhere (room code, direct or relayed) or two players on one device, in versus,
  battle or co-op, sharing songs and a single band meter

## Browser edition

**Play now:** <https://cdn.jsdelivr.net/gh/davirazuk/ghvita@main/web/index.html>

One page, no install, no account, no download, no file picking, and **no WebGL required** — it runs on any PC or
phone with a modern browser. Five songs and their sound are generated in the page: pick one and press PLAY.

- **Controls**: A S D F G frets, ↑/↓ strum, Space open note, Shift Star Power. Every key can be rebound in
  *Controls & settings*.
- ** highways**: toggle GH3-style note motion (notes step at 24 fps), the dark GH3 highway with the streak rail,
  hyperspeed, lefty flip, practice, no-fail and autoplay.
- **Stage**: World Tour / Stadium / Club venues, a four-piece band (drums on a riser, singer with a mic stand,
  guitarist and bassist with glowing amps), moving lights, fog and a crowd that reacts to your streak and Star Power.
- **Saving**: settings, best scores, best streaks and play counts are kept in the browser, so updating the page
  never loses them.

The file also exists locally as `web/index.html`. `web/wasm/ghvita.html` is an **experimental** build of the native
C game via Emscripten; it needs WebGL and falls back to the page above automatically when WebGL is unavailable.
`build_wasm.sh` (run in an Emscripten environment) rebuilds it. GitHub Pages is not enabled; the jsDelivr URL above
is the hosted copy — if its cache ever looks stale, purge it with
`https://purge.jsdelivr.net/gh/davirazuk/ghvita@main/web/index.html`.

## Updates

Once installed, the game finds new builds on GitHub by itself: press Cross when it offers one and it downloads,
checks every file, swaps them in and restarts. It needs Wi-Fi and a read-only token in
`ux0:data/ghvita/update.txt` on the Vita, because the repository was private when updates were added. Make a
fine-grained token at github.com/settings/tokens with Contents read-only, and put it alone in that file.
`tools/release.py` publishes a build.

Swapping files in is done by a tiny second Vita app, `GHVitaUpdater.vpk`: the Vita won't let a running game write
its own app directory, but another title can. Install it once alongside the game and keep it.

## Art and assets

The game's stage, band and crowd are built by the tools in `tools/`: `mkassets.py`, `venues.py`, `band.py`,
`band_ink.py`, `mkstage.py` and `mkdrums.py`. The baked output lives in `assets/` and is carried in each release
VPK. See [`FUTURE_CLAUDE.md`](FUTURE_CLAUDE.md) for the plan to move the stage closer to the real Guitar Hero
engine, and for the techniques learned from other ports.

## Building

For the Vita, with VitaSDK installed and these packages from vdpm: curl, libarchive, un7zip, opusfile, opus,
mpg123, bzip2, zstd.

```
cmake -S . -B build-vita -G Ninja -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
ninja -C build-vita
```

That makes `build-vita/GHVita.vpk`.

The desktop build runs the same game on SDL2 and OpenGL, for testing:

```
cmake -S . -B build-pc -G Ninja
ninja -C build-pc
cd test && GHV_DATA=data GHV_ASSETS=../assets ../build-pc/ghvita
```

`tools/rawtex.py` writes the start-up pictures to `assets/raw/` as plain pixels, which handhelds read several
times faster than they decode them. It's optional: without them the game decodes the originals.

`PLAN.md` has the file formats, the test harness and how each part works.

## Publishing a build for every platform

With the GitHub CLI logged in (`gh auth login`), `tools/release_all.sh` starts the Release workflow, which builds
and publishes the Vita VPK and then starts the Android, Windows and Linux workflows itself; the script waits for
all four and checks the release carries the APK, the zip and the AppImage too. Each workflow also has a "Run
workflow" button in Actions. The Vita's updater reads only the `latest` release.
