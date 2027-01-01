#!/usr/bin/env python3
"""A PS5 download isn't put out with less in it than the last one had: the console updates itself from it, and a file that isn't there is a stage or a singer that isn't.

  whole.py LAST.zip NEW.zip           0: everything the last one had is in the new one, and each holds something"""
import sys, zipfile


def listed(z):
    return {l.split(' ', 2)[2]: int(l.split(' ', 2)[0]) for l in z.read('manifest.txt').decode('utf-8', 'surrogateescape').splitlines() if l}


if len(sys.argv) != 3:
    sys.exit(__doc__)
with zipfile.ZipFile(sys.argv[1]) as a, zipfile.ZipFile(sys.argv[2]) as b:
    had, has, held = listed(a), listed(b), set(b.namelist())
gone = sorted(n for n in had if n not in has or n not in held)
empty = sorted(n for n in had if had[n] > 0 and has.get(n, 1) == 0)
print('%d files, the last one had %d; %d of its are gone, %d are empty' % (len(has), len(had), len(gone), len(empty)))
if gone or empty:
    sys.exit('not put out: ' + ', '.join((gone + empty)[:20]))
