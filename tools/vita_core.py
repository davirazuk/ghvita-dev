#!/usr/bin/env python3
"""Read a Vita crash dump (ux0:data/psp2core-*.psp2dmp, or a cut-off .psp2dmp.tmp) with no Vita toolchain.

usage: vita_core.py DUMP [ELF]
  DUMP  the .psp2dmp as it comes off the card (gzip) or already unpacked
  ELF   the build's program with symbols: the release run's "ghvita-vita-elf" artifact
        (gh run download <run> -R davirazuk/ghvita-dev -n ghvita-vita-elf). The right run: the one whose
        second segment size equals the dump's ghvita data segment (printed here) - it's exact.
Prints the crashed thread (stop 0x30004 = data abort), its pc/lr, and the game's return addresses on its stack,
named by llvm-addr2line when ELF is given (offsets in segment 1 are from 0x81000000 in the ELF)."""
import gzip, struct, subprocess, sys
raw = open(sys.argv[1], 'rb').read()
try:
    b = gzip.decompress(raw)
except Exception:
    try:
        b = gzip.GzipFile(fileobj=__import__('io').BytesIO(raw)).read()   # (a cut-off dump: what there is)
    except Exception as e:
        b = raw
u32 = lambda d, o: struct.unpack_from('<I', d, o)[0]
cstr = lambda d, o: d[o:d.find(b'\0', o)].decode('latin1')
phoff = u32(b, 0x1C); phent, phnum = struct.unpack_from('<HH', b, 0x2A)
notes, mem = {}, []
for i in range(phnum):
    t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', b, phoff + i * phent)
    if t == 4:
        o = off
        while o + 12 <= min(off + fs, len(b)):
            nsz, dsz, ty = struct.unpack_from('<III', b, o); o += 12
            name = b[o:o + nsz].rstrip(b'\0').decode('latin1'); o += (nsz + 3) & ~3
            notes[name] = b[o:o + dsz]; o += (dsz + 3) & ~3
    elif t == 1 and off < len(b):
        mem.append((va, b[off:off + fs]))
mods = []
d = notes.get('MODULE_INFO', b''); off = 8
for _ in range(u32(d, 4) if len(d) >= 8 else 0):
    h = d[off:off + 0x50]; ns = u32(h, 0x4C); name = cstr(h, 0x24); off += 0x50
    mods.append((name, [(u32(d, off + 0x14 * i + 8), u32(d, off + 0x14 * i + 12)) for i in range(ns)])); off += 0x14 * ns + 0x10
def where(a):
    for n, ss in mods:
        for i, (st, sz) in enumerate(ss):
            if st <= a < st + sz:
                return n, i + 1, a - st
    return None
def name(a):
    w = where(a)
    if not w:
        return '0x%x' % a
    s = '%s@%d+0x%x' % w
    if w[0] == 'ghvita' and w[1] == 1 and len(sys.argv) > 2:
        r = subprocess.run(['llvm-addr2line', '-f', '-C', '-e', sys.argv[2], hex(0x81000000 + (w[2] & ~1) - (1 if w[2] & 1 else 0))],
                           capture_output=True, text=True).stdout.split('\n')
        s += ' ' + r[0] + ' ' + (r[1] if len(r) > 1 else '')
    return s
for n, ss in mods:
    if n == 'ghvita':
        print('ghvita segments:', ', '.join('%#x size %#x' % s for s in ss))
th = {}
d = notes.get('THREAD_INFO', b''); off = 8
for _ in range(u32(d, 4) if len(d) >= 8 else 0):
    sz = u32(d, off); t = d[off:off + sz]; th[u32(t, 4)] = (cstr(t, 8), u32(t, 0x74)); off += sz
d = notes.get('THREAD_REG_INFO', b''); off = 8
for _ in range(u32(d, 4) if len(d) >= 8 else 0):
    sz = u32(d, off); r = d[off:off + sz]; tid = u32(r, 4); off += sz
    if tid not in th or not th[tid][1]:
        continue
    rg = [u32(r, 8 + 4 * i) for i in range(16)]
    print('crashed: thread %s, stop %#x (0x30004: data abort)' % (th[tid][0], th[tid][1]))
    print('  pc', name(rg[15])); print('  lr', name(rg[14]))
    for va, m in mem:
        if va <= rg[13] < va + len(m):
            o = rg[13] - va
            for k in range(min(512, (len(m) - o) // 4)):
                w = u32(m, o + 4 * k); x = where(w)
                if x and x[0] == 'ghvita' and x[1] == 1:
                    print('  stack', name(w))
