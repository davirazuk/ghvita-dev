#!/usr/bin/env python3
"""src/crowd_fill.inc of what tools/crowd_fill.sh found: a venue's places worth the most, the ones seen most and nearest first.
  crowd_fill.py OUT.inc VENUE.txt.."""
import sys

MOST = 420      # a venue's, at most
out, T = sys.argv[1], sys.argv[2:]
L = ["// tools/crowd_fill.sh's: where the ground is under World Tour's crowd, and more of them on the floor it left bare (wtcrowd.c): x, height and z in centimetres, the ones seen most first", ""]
rows = []
for f in sorted(T):
    zone, own, P, G = None, 0, [], []
    for ln in open(f):
        w = ln.split()
        if w and w[0] == "Z":
            zone, own, P = w[1], int(w[2]), []
        elif w and w[0] == "G":
            G = [int(v) for v in w[1:]]
        elif len(w) == 4:
            P.append((float(w[3]), int(w[0]), int(w[1]), int(w[2])))
    if not zone:
        continue
    P.sort(reverse=True)
    top = P[0][0] if P else 0
    P = [p for p in P if p[0] > top * 0.004][:MOST]
    if len(G) != own:
        raise SystemExit("%s: %d grounds for %d of them" % (zone, len(G), own))
    P = P or [(0, 0, -30000, 0)]        # (nowhere to add anybody: the table's one is never reached, n is 0)
    many = 0 if P[0][2] == -30000 else len(P)
    L.append("static const int8_t crowd_ground_%s[] = {" % zone)
    for i in range(0, len(G), 48):
        L.append("    " + "".join("%d," % v for v in G[i:i + 48]))
    L.append("};")
    L.append("static const int16_t crowd_fill_%s[][3] = {" % zone)
    for i in range(0, len(P), 12):
        L.append("    " + " ".join("{%d, %d, %d}," % p[1:] for p in P[i:i + 12]))
    L.append("};")
    rows.append('    {"%s", %d, %d, crowd_ground_%s, crowd_fill_%s},' % (zone, own, many, zone, zone))
    print(zone, own, "+", many, " ground %d..%d cm" % (min(G), max(G)))
L += ["static const struct { const char * zone; int own, n; const int8_t * ground; const int16_t (*at)[3]; } crowd_fills[] = {",
      "    // (own: how many World Tour stands there - another number, another venue; ground: how far each of those is off it, centimetres, as its file has them)"] + rows + ["};"]
open(out, "w").write("\n".join(L) + "\n")
