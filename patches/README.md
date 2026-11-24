# patches

Small, reviewable diffs against the upstream engine, applied in numeric order by `tools/apply-patches.sh`.

Rules (see `CLAUDE.md`):

- Never edit `upstream/gd-game-01/` as the source of truth. Vita/device-specific code belongs in `vita/`.
- Prefer `#if defined(__vita__)` guards that leave other platforms byte-identical.
- Name files `NNNN-short-name.patch` and add a dated row to root `CHANGES.md` in the same commit.
- Keep upstream SPDX/attribution headers. Non-commercial only.
- This directory is empty until the port phase starts; the standalone game does not use patches.
