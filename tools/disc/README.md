# Reading the player's own Guitar Hero World Tour (Xbox 360) disc image

Development prototypes (Python) for the in-game importer. They read a disc image the user supplies, on their
machine; nothing they produce is ever committed or released (CLAUDE.md rule 4).

- `xiso_ls.py <iso>`: list the disc (XDVDFS). `xiso_get.py <iso> <prefix> <outdir>`: copy files out.
- `chnk.py <in.pak.xen> <out.pak>`: undo DATA/COMPRESSED's "CHNK" wrapping (raw deflate, 512 KB chunks).
- `wt.py`: pak entries (32-byte big-endian records, types are QB keys of the extension), scenes (.scn: 0xD0-byte
  materials, 0x70-byte World Tour mesh records, vertex layout from the mesh's flags, triangle / quad lists) and
  texture dictionaries (.tex: 0xFACECAA7, Xenos-tiled DXT1/3/5 and 8888, 8in16 / 8in32 byte order).
- `wt2v3d.py <zone.pak.xen> <zone> <out> <max texture px>`: a zone as the game's V3D1/V3T1 venue: every
  triangle, the disc's baked vertex light, textures at up to the given size. No transform: the game's stage space
  is World Tour's own (the four `<zone>_TRG_Waypoint_<member>_Start` nodes in the zone's .nqb match the game's
  marks exactly), and the marks are those waypoints. (The old ghwt360_bake.py fitted a rotation and scale to
  point clouds: studio came out turned 21 degrees and 17% too big.)

Format knowledge came from the data itself and the format notes of Guitar Dream Engine
(https://github.com/mbracali/prj-gd-engine, docs/formats.md); no code was copied from it.
