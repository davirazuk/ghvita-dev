# Port plan: Guitar Dream Engine → every device

Status: **planned, not started** (2026-11-25). The standalone game and its releases are untouched.

## Why

The user compared this project with `irxd/guitar-hero-vita` and wants the real Guitar Hero look: accurate band,
venue, crowd and camera. That repo is a Vita port of **Guitar Dream Engine's `gd-game-01`**, a clean-room C++20 /
SDL3 / OpenGL reimplementation of Guitar Hero (PS2, 2005). It is not a from-scratch game like ours.

Upstream: https://github.com/mbracali/prj-gd-engine — pinned commit: **[TO PIN — fetch and record before starting]**.
Reference port: https://github.com/irxd/guitar-hero-vita — read `docs/port-plan.md` and its `patches/` for proven
techniques. Its licence is PolyForm Noncommercial 1.0.0 + extra terms; keep the attribution line.

## Finding 2026-11-25: GDE is not a shortcut to World Tour

The upstream repo contains 26 clean-room games with a `completeness` score in each `game-info.yaml`:

| Game | Completeness |
|---|---|
| Guitar Hero (PS2) — what irxd ported | **0.98** |
| Guitar Hero II | 0.92 |
| Guitar Hero III | 0.87 |
| Rock Band | 0.78 |
| **Guitar Hero World Tour** | **0.30** |
| Guitar Hero 5 / Warriors of Rock / Rock Band 2/3 | 0 |

So the reference Vita port looks "simpler" because it reimplements **GH1 PS2**, the most complete engine — not World
Tour. World Tour is only 30% done upstream and still needs the player's disc. Switching this project to GDE would
therefore *lose* the World Tour accuracy the user wants. Recommendation: keep the standalone game (which already
ships baked GHWT assets) and improve its stage/band presentation instead; revisit GDE only if the user accepts the
GH1-style look and the disc requirement.

## Non-negotiable constraints from the user

- Users just update: no new setup, no file picking, no tokens, no accounts.
- Nothing already shipped may break (releases v424+ and both browser editions).
- World Tour and the other games should work too — **verify what GDE actually supports before promising this**.
  GDE currently loads the player's own disc image at runtime, which conflicts with "zero setup"; this must be
  resolved with the user before any large rewrite.

## Workspace setup (not committed)

```
git clone https://github.com/mbracali/prj-gd-engine.git upstream   # git-ignored
# record the commit SHA in the "pinned commit" line above
```

Rule: never edit `upstream/gd-game-01/` in place as our source of truth. Vita/device-specific code lives in `vita/`;
changes to upstream files are small patches in `patches/NNNN-name.patch`, applied by `tools/apply-patches.sh`.

## Phases (each verified before the next)

1. **Build upstream on PC** with its own build commands; record dependencies and the exact commit.
2. **Build the SDL3 + GL layer for desktop using our existing device workflow**; publish nothing yet.
3. **Vita platform layer**: shader compiler support (`libshacccg.suprx`), GL shim, input, movie worker, memory
   budget (<300 MB), patches for frame phases and crowd LOD from the reference port.
4. **Other devices**: reuse the device workflows already in `.github/workflows/`; the release job bakes art and
   smoke-tests. Keep the standalone VPK as the fallback if the new build fails.
5. **Content question**: World Tour / other titles. Needs a decision from the user about data and licensing.
6. **Cutover**: only when every platform passes, make the new build the default. Keep `classic.html` and the old
   sources in the tree for rollback.

## Known techniques worth adapting (from the reference port's patches)

| Patch | Idea |
|---|---|
| `0008-vita-frame-phases`, `0009-vita-venue-phases` | split each frame into budgeted phases |
| `0016-vita-view-culling` | skip venue parts outside the camera |
| `0018-vita-crowd-lod`, `0045-vita-crowd-sprites` | crowd impostors / LOD |
| `0019-vita-merged-characters` | merge character meshes at bake time |
| `0006-vita-movie-worker`, `0031-vita-fast-movie-decode`, `0033-vita-neon-mpeg2` | background movie decode |
| `0036-vita-rear-touch-strum`, `0037-vita-whammy-both-sticks`, `0024-vita-button-layout` | input options |

See `FUTURE_CLAUDE.md` for the current state of the standalone game and the browser builds.
