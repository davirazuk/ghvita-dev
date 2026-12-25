#!/usr/bin/env python3
"""What the memory card was doing while the Vita's game started, loaded or ran: reads the list test/vita_card.inc writes.

    vita_io.py io.txt [STEP] [FROM TO] [--card "open look trip MB/s entry"]

A line for every STEP seconds (0.5) between FROM and TO in which the card was busy or the game said something, with what
cost the most then, and what cost the most in all. The game's own thread as it is, the others' with a ~ before them.
The costs are worked out here from the same five numbers the test build is given (GHV_SLOWCARD), so one list can be read
again as if from another card."""
import collections
import re
import sys

COST = dict(open=4000, look=2500, trip=60, mbs=18.0, entry=120)       # an SD2Vita: microseconds, megabytes a second


def group(path):
    p = path.replace('ux0:data/ghvita/', 'd/').replace('ux0:data/ghvita', 'd').replace('app0:', 'a/').split('/')
    if p[:2] == ['d', 'songs']:
        return 'songs/*/' + re.sub(r'.*(\.\w+)$', r'*\1', p[-1]) if len(p) > 3 else 'songs/*'
    return re.sub(r'\d+', '#', '/'.join(p[:5]))


def price(kind, n):
    if kind in ('open', 'none', 'list', 'change'):
        return COST['open']
    if kind in ('look', 'entry'):
        return COST[kind]
    one = COST['trip'] + n / COST['mbs']
    return one if kind == 'read' else one * 1.5 if kind == 'write' else 0


def main():
    args = sys.argv[1:]
    if '--card' in args:
        at = args.index('--card')
        COST.update(zip(COST, map(float, args[at + 1].split())))
        del args[at:at + 2]
    if not args:
        sys.exit(__doc__)
    step = float(args[1]) if len(args) > 1 else 0.5
    first, last = (float(args[2]), float(args[3])) if len(args) > 3 else (0.0, 1e9)
    events = []
    for line in open(args[0], errors='replace'):
        m = re.match(r'(\d+\.\d+) (\d+) (\w+) (\d+) ?(.*)', line)
        if m and first <= float(m[1]) <= last:
            events.append((float(m[1]), int(m[2]), m[3], int(m[4]), m[5]))
    if not events:
        sys.exit('nothing in it')
    own = next((e[1] for e in events if e[2] == 'say'), events[0][1])
    cost, said = collections.defaultdict(collections.Counter), collections.defaultdict(list)
    total, calls, size = collections.Counter(), collections.Counter(), collections.Counter()
    for when, thread, kind, n, path in events:
        if kind == 'say':
            said[int(when / step)].append((when, path))
            continue
        name = ('' if thread == own else '~') + ('' if kind == 'read' else kind + ' ') + group(path)
        us = price(kind, n)
        cost[int(when / step)][name] += us
        total[name] += us
        calls[name] += 1
        size[name] += n if kind in ('read', 'write') else 0
    for b in sorted(set(cost) | set(said)):
        busy = sum(cost[b].values())
        lines = [x for x in said[b] if 'test: frame' not in x[1] and 'memory' not in x[1]]
        if busy < step * 2e4 and not lines:
            continue
        print('%6.1f card %3d%%' % (b * step, busy / 1e4 / step), ' | '.join('%s %.0f ms' % (k, v / 1000) for k, v in cost[b].most_common(4))[:230])
        for when, text in lines[:4]:
            print('           >> %.2f %s' % (when, text[:120]))
    print('the card busy %.1f s in all, %d calls:' % (sum(total.values()) / 1e6, sum(calls.values())))
    for name, us in total.most_common(30):
        print('  %6.0f ms %6d calls %8.2f MB  %s' % (us / 1000, calls[name], size[name] / 1e6, name))


main()
