# Guitar Hero: Stage Dive

A native Guitar Hero–style rhythm game, built from one C codebase for handhelds, phones and desktops. It plays
Clone Hero and YARG songs and can find and download them on the device itself.

## Downloads

Every build is published on the [Releases page](https://github.com/davirazuk/ghvita/releases) — the `latest` release
always has the current one:

| Platform | File | How to run |
| --- | --- | --- |
| **PS Vita** | `GHVita.vpk` | Install with VitaShell. Install `GHVitaUpdater.vpk` once alongside it for updates. |
| **Android** | `GHVita-android.apk` | Sideload the APK. Songs and saves live in `Android/data/org.ghvita.app/files`. |
| **Windows** | `GHVita-windows.zip` | Unzip and run `GHVita.exe`. It updates itself after that. |
| **Linux** | `GHVita-x86_64.AppImage` | `chmod +x` and run it. Songs and saves live in `~/GHVita`. |

Everything is built from `src/` with the platform layer chosen at build time: `plat_vita.c` or `plat_sdl.c`.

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
- PC keyboard keys can be remapped in Options → Controls → Keyboard keys
- In English, Portuguese (Brazil), Spanish, French, German and Italian: the device's own language, or another in
  Options → General. A line that could be better, or a language that's missing? It's all in `tools/lang/lines.txt`

## Updates

Once installed, the game finds new builds on GitHub by itself: press Cross when it offers one and it downloads,
checks every file, swaps them in and restarts. It needs Wi-Fi and a read-only token in
`ux0:data/ghvita/update.txt` on the Vita, because the repository was private when updates were added. Make a
fine-grained token at github.com/settings/tokens with Contents read-only, and put it alone in that file.
`tools/release.py` publishes a build.

Swapping files in is done by a tiny second Vita app, `GHVitaUpdater.vpk`: the Vita won't let a running game write
its own app directory, but another title can. Install it once alongside the game and keep it.

## Art and assets

The stage, band and crowd are built by the tools in `tools/`: `mkassets.py`, `venues.py`, `band.py`,
`band_ink.py`, `mkstage.py` and `mkdrums.py`. The baked output lives in `assets/` and is carried in each release
VPK. See [`FUTURE_CLAUDE.md`](FUTURE_CLAUDE.md) and [`docs/PORT-PLAN.md`](docs/PORT-PLAN.md) for the development
notes and the engine port plan.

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
