# The PS5 version

The PC's game, whole, as a title of its own on a PS5 that already runs homebrew (ShadowMountPlus shows what's in `/data/homebrew` on the home screen). Nothing here makes a console run homebrew.

```sh
tools/ps5/setup.sh                                    # once: what it's built with, pinned (900 MB down)
tools/ps5/setup.sh packer                             # once: the tools that make a program a title
tools/mkart.py home 3840 2160 home.png && tools/ps5/art.py home.png ~/.cache/ghvita-ps5/art/pic0.dds                            # behind it on the home screen
tools/mkart.py picture 3840 2160 start.png && tools/ps5/art.py start.png ~/.cache/ghvita-ps5/art/pic1.dds      # and as it starts
tools/ps5/build.py title ASSETS                       # build/ps5/PPSA99477
tools/ps5/send.py PS5_ADDRESS app build/ps5/PPSA99477 # over FTP (2121); `songs ~/GHVita/songs`, `mine ~/GHVita` (scores, players, ghosts). Cut off: the same again, it sends the rest
```

`ASSETS`: a package's assets with World Tour's `disc/` loose, not in its packs. They stay on this computer and that console: none of it goes in the repository or in a release for the PS5.

## How it's put together
- **Drawing**: `src/gl_core.c`, the PC's drawing calls on OpenGL 3.3's core profile, which is what the PS5 OpenGL SDK (Mesa on the console's own graphics chip) is tested for. `-DGHV_CORE=ON` builds the PC's game on it too: `same.sh`
  and `many.sh` hold its pictures against the PC's own way. Any change to `src/gfx.c`'s or `src/crowd3d.c`'s calls: run them. What that driver is slow at is at the top of the file.
- **Sound, pads, window**: SDL2 (ps5-payload-dev's port), its window by `sdl/SDL_ps5gl.c`.
- **`title.c`**: what a title hasn't got. `build.py` refuses a program that asks for something no library of a title's has: it would link, start, and jump to address 0.
- **Where things are**: the game's folder is `/app0` to itself, `/data/homebrew/PPSA99477` over FTP. `data/` in it has the songs, the settings and `log.txt`; `data/test.txt`, lines of `GHV_NAME=value`, has the tests' switches.
  If the folder can't be written, all that is in the title's own storage (`/download0`) and it can't update itself; the songs are still played from `data/songs`, and what `send.py mine` put in `data/` is brought over (not the replays).
- **Phones as controllers** (GET READY > Use a phone): `src/phone.c`, read in `src/plat_sdl.c` beside the pads, not through SDL. The page is on port 8270 of the console, only once somebody's asked for it.
- **An external drive**: only with a file `data/use_drive.txt` (a start that didn't get anywhere takes it away). `send.py HOST drive` makes `StageDive/songs` on it, once. ShadowMountPlus shows a title the drives that are plugged in; the game finds the folder as it starts (`GHV_DRIVE`), puts the songs it downloads there
  unless Options > Library say otherwise, and plays what's in either place. Its settings, scores and what was there before stay in `data/`.
- **A start that doesn't get three seconds in** leaves `data/starting.txt`: the next is at 1080p with nothing smoothed, whatever Options said.
- **Updates** use a paired PC on the same home network. From build 1318 the game asks the PC for a newer numbered build at the main menu. Options → General → Look for updates controls the check. The PC waits for explicit acceptance and for the game to exit. The in-place ZIP updater is for desktop tests only.
- `-DGHV_PS5_TEST` in a PC build's C flags: its menus as they are there.

## Licence
The PS5 OpenGL SDK and the start-up code are GPL-3.0-or-later (BlackBearReloaded, John Törnblom's SDK under both), so a program made with them can only be passed on together with all of its source, this repository.


## Pairing this PC

Close Stage Dive. Open **Stage Dive PS5 - Ativar atualizações automáticas** once on this PC. This installs the latest numbered package, saves the PC address in the title's data folder and enables the user service `stage-dive-updates.service`. Run the shortcut again if either local IP changes. The game needs writable `/app0/data`. Keep the PC logged in and awake.

The service listens on the paired LAN address on TCP 18271. Use it only on a trusted LAN. It only accepts the paired PS5 address and confirms each request against a one-time marker written by the game. It never looks for consoles in the background. The game checks every ten minutes in the menus. Accept the offer, close the game when prompted and wait for the PC notification before reopening. A request expires after 150 seconds if the title stays open.

To offer a new build, use a fresh number greater than the installed one. For example, when the next number is 1319, run `GHV_BUILD=1319 python3 tools/ps5/build.py title ASSETS build/ps5-1319` with the local assets directory. Only completed numbered packages with a SHA-256 inventory appear. No public release is required. Local updates back up changed files under `~/ps5-backup/logs`, verify them after transfer and attempt rollback on failure. If the connection drops, check the log before reopening the game.

The log is `~/.local/state/stage-dive/ps5-update.log`. Stop and disable the listener with `systemctl --user disable --now stage-dive-updates.service` when idle. Run `python3 tools/ps5/companion_test.py` for the offline checks.
