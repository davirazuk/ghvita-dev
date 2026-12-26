#!/usr/bin/env python3
"""slow.py LOOKS LOG GAME [FROM TO]: slow.c's looks in the frames the game's log calls slow (and between FROM and TO of the song, if said): each function's milliseconds in all of them, itself and with whatever it called"""
import bisect, collections, re, subprocess, sys
looks, log, game = sys.argv[1:4]; a, b = (float(x) for x in sys.argv[4:6]) if len(sys.argv) > 5 else (-1e9, 1e9)
slow = [(float(m[3]) - float(m[1]) / 1000, float(m[3]), float(m[1]), float(m[2])) for m in re.finditer(r'slow frame ([\d.]+) ms at (-?[\d.]+) s \(([\d.]+)\)', open(log, errors='replace').read())]
slow = [s for s in slow if a <= s[3] <= b]
syms = sorted((int(l.split()[0], 16), l.split()[2]) for l in subprocess.run(['nm', '-n', '--defined-only', game], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3 and l.split()[1] in 'tTwW')
keys = [s[0] for s in syms]; own, whole, n, base = collections.Counter(), collections.Counter(), 0, 0; path = collections.Counter()
def name(p):
    i = bisect.bisect(keys, p - base) - 1; return syms[i][1] if i >= 0 and p - base < keys[-1] + 65536 else 'a library'
for l in open(looks):
    q = l.split()
    if q[0] == 'B': base = int(q[1], 16); continue
    t = float(q[0])
    if not any(s <= t <= e for s, e, _, _ in slow): continue
    f = [name(int(x, 16)) for x in q[1:]]; n += 1; own[f[0] if f[0] != 'a library' else 'a library, for ' + (f[1] if len(f) > 1 else '?')] += 1
    for x in dict.fromkeys(f): whole[x] += 1
    path[' < '.join(f[:7])] += 1
print('%d slow frames, %.1f ms of them looked at: %s' % (len(slow), n / 10, ' '.join('%.1f@%.2f' % (s[2], s[3]) for s in slow[:24])))
print('ITSELF:   ' + ', '.join('%s %.1f' % (k, v / 10) for k, v in own.most_common(16)))
print('WITH ALL IT CALLED:'); [print('  %7.1f ms  %s' % (v / 10, k)) for k, v in whole.most_common(38)]
print('HOW IT GOT THERE:'); [print('  %6.1f  %s' % (v / 10, k)) for k, v in path.most_common(14)]
