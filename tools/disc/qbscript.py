# World Tour (X360) QB files as text: globals (ints, floats, strings, structs, arrays) and scripts (LZSS-packed
# bytecode, decompiled to Neversoft's QB script syntax). Reads the player's own disc's qb.pak/qb.pab; prints only.
#   qbscript.py <qb.pak> <qb.pab> <names.txt> <file-name-part> [item-name]
# names.txt: "0x%08x name" lines (from dbg.pak: grep -aoE "0x[0-9a-f]{8} [^\r\n]+" dbg.pak)
import struct
import sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
from wt import pak_entries

NAMES = {}


def nm(k):
    return NAMES.get(k, '#"0x%08x"' % k)


def lzss(src, size):
    # Okumura LZSS: 4096 window, initial place 0xFEE, flag bits low first, (pos, len) = 12 + 4 bits, length + 3
    win = bytearray(4096)
    r, out, i, flags = 0xFEE, bytearray(), 0, 0
    while len(out) < size and i < len(src):
        flags >>= 1
        if not flags & 0x100:
            flags = src[i] | 0xFF00
            i += 1
        if flags & 1:
            if i >= len(src):
                break
            c = src[i]
            i += 1
            out.append(c)
            win[r] = c
            r = (r + 1) & 0xFFF
        else:
            if i + 1 >= len(src):
                break
            a, b = src[i], src[i + 1]
            i += 2
            pos, ln = a | ((b & 0xF0) << 4), (b & 0x0F) + 3
            for k in range(ln):
                c = win[(pos + k) & 0xFFF]
                out.append(c)
                win[r] = c
                r = (r + 1) & 0xFFF
    return bytes(out[:size])


def f32(b, o):
    return struct.unpack_from('<f', b, o)[0]


def i32(b, o):
    return struct.unpack_from('<i', b, o)[0]


def u32l(b, o):
    return struct.unpack_from('<I', b, o)[0]


def u16l(b, o):
    return struct.unpack_from('<H', b, o)[0]


def packed_struct(b):
    # an inline struct (0x4A): the struct's own items, big-endian like the file, offsets from the struct's start
    out = []
    p = 4 if len(b) >= 4 and struct.unpack_from('>I', b, 0)[0] == 0x00000100 else 0
    p = struct.unpack_from('>I', b, 0)[0] >> 0 if False else p
    # header: u32 0x00000100? then first item offset
    if len(b) < 8:
        return '{}'
    p = struct.unpack_from('>I', b, 4)[0]
    n = 0
    while p and p + 16 <= len(b) and n < 64:
        t, k, v, nx = struct.unpack_from('>IIII', b, p)
        tt = (t >> 8) & 0xFF
        key = nm(k) if k else ''
        if tt == 0x01:
            val = str(struct.unpack('>i', struct.pack('>I', v))[0])
        elif tt == 0x02:
            val = '%g' % struct.unpack('>f', struct.pack('>I', v))[0]
        elif tt in (0x0D, 0x1A):
            val = nm(v)
        elif tt == 0x03:
            e = b.find(b'\0', v)
            val = repr(b[v:e].decode('latin1'))
        elif tt == 0x06 and v + 16 <= len(b):
            val = '(%g, %g, %g)' % struct.unpack_from('>3f', b, v + 4)
        elif tt == 0x05 and v + 12 <= len(b):
            val = '(%g, %g)' % struct.unpack_from('>2f', b, v + 4)
        else:
            val = '<t%02x>' % tt
        out.append('%s = %s' % (key, val) if key else val)
        p = nx
        n += 1
    return '{' + ' '.join(out) + '}'


def decompile(b):
    out, line, ind = [], [], 1
    i = 0
    blocks = []                 # pending FastIf/FastElse ends (byte offsets)

    def flush():
        nonlocal line
        if line:
            out.append('    ' * ind + ' '.join(line))
        line = []
    while i < len(b):
      try:
          while blocks and blocks[-1] <= i:
              blocks.pop()
          t = b[i]
          i += 1
          if t == 0x01:
              flush()
          elif t == 0x02:
              i += 4
              flush()
          elif t == 0x03:
              line.append('{')
          elif t == 0x04:
              line.append('}')
          elif t == 0x05:
              line.append('[')
          elif t == 0x06:
              line.append(']')
          elif t == 0x07:
              line.append('=')
          elif t == 0x08:
              line.append('.')
          elif t == 0x09:
              line.append(',')
          elif t == 0x0A:
              line.append('-')
          elif t == 0x0B:
              line.append('+')
          elif t == 0x0C:
              line.append('/')
          elif t == 0x0D:
              line.append('*')
          elif t == 0x0E:
              line.append('(')
          elif t == 0x0F:
              line.append(')')
          elif t == 0x11:
              line.append('==')
          elif t == 0x12:
              line.append('<')
          elif t == 0x13:
              line.append('<=')
          elif t == 0x14:
              line.append('>')
          elif t == 0x15:
              line.append('>=')
          elif t == 0x16:
              line.append(nm(u32l(b, i)))
              i += 4
          elif t == 0x17:
              line.append(str(i32(b, i)))
              i += 4
          elif t == 0x18:
              line.append('0x%x' % u32l(b, i))
              i += 4
          elif t == 0x1A:
              line.append('%g' % f32(b, i))
              i += 4
          elif t in (0x1B, 0x1C):
              n = u32l(b, i)
              s = b[i + 4:i + 4 + n].rstrip(b'\0').decode('latin1')
              line.append(('"%s"' if t == 0x1B else "'%s'") % s)
              i += 4 + n
          elif t == 0x1E:
              line.append('(%g, %g, %g)' % struct.unpack_from('<3f', b, i))
              i += 12
          elif t == 0x1F:
              line.append('(%g, %g)' % struct.unpack_from('<2f', b, i))
              i += 8
          elif t == 0x20:
              flush()
              out.append('    ' * ind + 'begin')
              ind += 1
          elif t == 0x21:
              flush()
              ind = max(1, ind - 1)
              line.append('repeat')
          elif t == 0x22:
              line.append('break')
          elif t == 0x24:
              flush()
          elif t == 0x25:
              line.append('if')
          elif t == 0x26:
              flush()
              out.append('    ' * max(1, ind - 1) + 'else')
          elif t == 0x27:
              flush()
              ind = max(1, ind - 1)
              line.append('elseif')
              i += 4                      # (World Tour: its two jumps)
          elif t == 0x28:
              flush()
              ind = max(1, ind - 1)
              out.append('    ' * ind + 'endif')
          elif t == 0x29:
              line.append('return')
          elif t == 0x2B:
              # name table at the end: checksum + text
              k = u32l(b, i)
              e = b.find(b'\0', i + 4)
              NAMES.setdefault(k, b[i + 4:e].decode('latin1'))
              i = e + 1
          elif t == 0x2C:
              line.append('<...>')
          elif t in (0x2D, 0x4B):
              # 0x4B: a local (the script's argument), <name>; 0x2D: a global's value, $name
              if i < len(b) and b[i] == 0x16:
                  line.append(('$%s' if t == 0x4B else '<%s>') % nm(u32l(b, i + 1)))
                  i += 5
              else:
                  line.append('$' if t == 0x4B else '<')
          elif t == 0x2E:
              i += 4
          elif t in (0x2F, 0x37, 0x40, 0x41):
              n = u32l(b, i)
              i += 4
              w = [u16l(b, i + 2 * k) for k in range(n)]
              i += 2 * n
              i += 4 * n
              line.append({0x2F: 'Random', 0x37: 'Random2', 0x40: 'RandomNoRepeat', 0x41: 'RandomPermute'}[t] +
                          '(@*%s' % ','.join(map(str, w)))
          elif t == 0x30:
              line.append('RandomRange')
          elif t == 0x32:
              line.append('||')
          elif t == 0x33:
              line.append('&&')
          elif t == 0x39:
              line.append('NOT')
          elif t == 0x3A:
              line.append('&&')
          elif t == 0x3B:
              line.append('||')
          elif t == 0x3C:
              line.append('switch')
          elif t == 0x3D:
              flush()
              ind = max(1, ind - 1)
              out.append('    ' * ind + 'endswitch')
          elif t == 0x3E:
              flush()
              line.append('case')
          elif t == 0x3F:
              flush()
              line.append('default')
          elif t == 0x42:
              line.append(':')
          elif t == 0x47:
              line.append('if')
              i += 2
              ind += 0
          elif t == 0x48:
              flush()
              out.append('    ' * max(1, ind - 1) + 'else')
              i += 2
          elif t == 0x49:
              i += 2
          elif t == 0x4A:
              n = u16l(b, i)
              i += 2
              i = (i + 3) & ~3
              line.append(packed_struct(b[i:i + n]))
              i += n
          elif t == 0x4C:
              n = u32l(b, i)
              i += 4 + n
              line.append('"<wide>"')
          elif t == 0x4F:
              line.append('RandomFloat')
          elif t == 0x4D:
              line.append('!=')
          elif t == 0x4E:
              line.append(nm(u32l(b, i)))
              i += 4
          else:
              line.append('<op%02x>' % t)
      except (struct.error, IndexError):
        line.append('<cut at %d>' % i)
        break
    flush()
    # indentation for if/else from the text itself
    res, depth = [], 1
    for l in out:
        s = l.strip()
        if not s:
            continue
        if s.startswith(('endif', 'else', 'endswitch', 'repeat', 'elseif')):
            depth = max(1, depth - 1)
        res.append('    ' * depth + s)
        if s.startswith(('if', 'else', 'begin', 'switch', 'elseif')) and not s.startswith('endif'):
            depth += 1
    return '\n'.join(res)


def value(D, t, v):
    tt = (t >> 8) & 0xFF
    if tt == 0x01:
        return str(struct.unpack('>i', struct.pack('>I', v))[0])
    if tt == 0x02:
        return '%g' % struct.unpack('>f', struct.pack('>I', v))[0]
    if tt in (0x0D, 0x1A, 0x0B):
        return nm(v)
    if tt in (0x03, 0x04):
        e = D.find(b'\0', v)
        return repr(D[v:e][:80].decode('latin1'))
    if tt == 0x05:
        return '(%g, %g)' % struct.unpack_from('>2f', D, v + 4)
    if tt == 0x06:
        return '(%g, %g, %g)' % struct.unpack_from('>3f', D, v + 4)
    if tt == 0x0A:
        return qstruct(D, struct.unpack_from('>I', D, v + 4)[0], 1)
    if tt == 0x0C:
        return qarray(D, v, 1)
    return '<t%02x %08x>' % (tt, v)


def qstruct(D, p, depth):
    out, n = [], 0
    while p and p + 16 <= len(D) and n < 200:
        t, k, v, nx = struct.unpack_from('>IIII', D, p)
        tt = (t >> 8) & 0xFF
        if tt == 0x0A:
            val = qstruct(D, struct.unpack_from('>I', D, v + 4)[0], depth + 1)
        elif tt == 0x0C:
            val = qarray(D, v, depth + 1)
        else:
            val = value(D, t, v)
        out.append('%s%s' % ('  ' * depth, ('%s = %s' % (nm(k), val)) if k else val))
        p = nx
        n += 1
    return '{\n' + '\n'.join(out) + '\n' + '  ' * (depth - 1) + '}'


def qarray(D, v, depth):
    t, cnt, first = struct.unpack_from('>III', D, v)
    tt = (t >> 8) & 0xFF
    if cnt == 0:
        return '[]'
    offs = [first] if cnt == 1 else list(struct.unpack_from('>%dI' % cnt, D, first))
    items = []
    for o in offs[:400]:
        if tt == 0x0A:
            items.append(qstruct(D, struct.unpack_from('>I', D, o + 4)[0], depth + 1))
        elif tt == 0x0C:
            items.append(qarray(D, o, depth + 1))
        elif tt == 0x02:
            items.append('%g' % struct.unpack('>f', struct.pack('>I', o))[0])
        elif tt == 0x01:
            items.append(str(struct.unpack('>i', struct.pack('>I', o))[0]))
        elif tt in (0x0D, 0x1A):
            items.append(nm(o))
        elif tt == 0x06:
            items.append('(%g, %g, %g)' % struct.unpack_from('>3f', D, o + 4))
        elif tt == 0x03:
            e = D.find(b'\0', o)
            items.append(repr(D[o:e].decode('latin1')))
        else:
            items.append('<a%02x>' % tt)
    return '[\n' + '\n'.join('  ' * depth + x for x in items) + (' ...' if cnt > 400 else '') + '\n' + \
        '  ' * (depth - 1) + ']'


def dump(D, only=None):
    fid = struct.unpack_from('>I', D, 0x24)[0] if len(D) > 0x28 else 0
    res = []
    for o in range(28, len(D) - 20, 4):
        t, k, f = struct.unpack_from('>3I', D, o)
        if f != fid or (t & 0xFFFF00FF) != 0x00200000:
            continue
        if only and nm(k).lower() != only.lower():
            continue
        tt = (t >> 8) & 0xFF
        v = struct.unpack_from('>I', D, o + 12)[0]
        if tt == 0x07:
            crc, usz, csz = struct.unpack_from('>3I', D, v)
            data = D[v + 12:v + 12 + csz]
            code = data if usz == csz else lzss(data, usz)
            # the name table first (it sits at the end of the code)
            j = 0
            while True:
                j = code.find(b'\x2b', j)
                if j < 0 or j + 6 > len(code):
                    break
                k2 = u32l(code, j + 1)
                e = code.find(b'\0', j + 5)
                txt = code[j + 5:e]
                if 0 < len(txt) < 80 and all(32 <= c < 127 for c in txt):
                    NAMES.setdefault(k2, txt.decode())
                j += 1
            res.append('script %s\n%s\nendscript\n' % (nm(k), decompile(code)))
        else:
            res.append('%s = %s\n' % (nm(k), value(D, t, v)))
    return '\n'.join(res)


def main():
    pak, pab = open(sys.argv[1], 'rb').read(), open(sys.argv[2], 'rb').read()
    for l in open(sys.argv[3], encoding='latin1'):
        k, n = l.rstrip('\n').split(' ', 1)
        k = int(k, 16)
        # a plain name beats a file's path for the same key
        if k not in NAMES or ('/' in NAMES[k] or '\\' in NAMES[k]) and not ('/' in n or '\\' in n):
            NAMES[k] = n
    buf = pak[:36 * 1024] + pab
    want = sys.argv[4].lower()
    for e in pak_entries(buf):
        if want in NAMES.get(e['full'], '').lower() or want == NAMES.get(e['short'], '').lower():
            print('# ' + NAMES.get(e['full'], hex(e['full'])))
            print(dump(e['data'], sys.argv[5] if len(sys.argv) > 5 else None))


if __name__ == '__main__':
    main()
