#!/usr/bin/env python3
# src/light_groups.inc from a dump of the venues' LevelLight nodes (their name's checksum and their "lightgroup"): what each of World Tour's lamps lights.
#   tools/light_groups.py DUMP > src/light_groups.inc
# (the dump: a line a node, "<key> name=<...> ... class=LevelLight type=<...> ... lightgroup=<...>", "== <zone> ..." before each venue's)
import re, sys
G = {'none': 0, 'band': 1, 'alt_band': 1, 'drummer': 2, 'vocalist': 3, 'guitarist': 4, 'bassist': 5, 'crowd': 6}
rows = []
for l in open(sys.argv[1]):
    m = re.match(r'([0-9a-f]{8}) name=(\S+)', l)
    if not m:
        continue
    g = re.search(r'lightgroup=\[\d+ ([^\]]*)\]', l) or re.search(r'lightgroup=(\S+)', l)
    names = g.group(1).lower().split() if g else ['none']
    k = [G.get(x, 7) for x in names] or [0]         # 7: one thing of the venue's own (a moat, a deck, a screen)
    rows.append((int(m.group(1), 16), min(k)))
rows = sorted(set(rows))
print('// What each lamp of World Tour\'s venues lights (its "lightgroup"), by its name\'s checksum: made by tools/light_groups.py')
print('// 0 the room, 1 the band, 2 the drummer, 3 the singer, 4 the guitarist, 5 the bassist, 6 the crowd, 7 one thing of the room\'s')
print('static const struct { uint32_t key; uint8_t of; } light_groups[] = {')
for i in range(0, len(rows), 8):
    print('    ' + ' '.join('{0x%08x, %d},' % r for r in rows[i:i + 8]))
print('};')
