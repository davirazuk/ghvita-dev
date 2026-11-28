#!/usr/bin/env python3
"""World Tour's song audio (DATA/MUSIC/<song>_N.fsb.xen): decrypted and its XMA stream taken out.

The files are FMOD FSB4 encrypted as FMOD does it (each byte's bits reversed, XORed with a repeating key, 10 or 31
bytes); each file has its own key, found from the header's known bytes (the magic, the version, the zeros, the sample
name "multichannel sound").

  fsbxen.py IN.fsb.xen OUT.raw      -> prints channels, rate, samples (the raw XMA packets go to OUT.raw)"""
import collections, struct, sys

REV = bytes(int('{:08b}'.format(b)[::-1], 2) for b in range(256))


# what an FSB4 of World Tour's starts with: the magic, one sample, version 4.0, zeros, and the sample's name
KNOWN = {0: 0x46, 1: 0x53, 2: 0x42, 3: 0x34, 4: 1, 5: 0, 6: 0, 7: 0, 16: 0, 17: 0, 18: 4, 19: 0}
KNOWN.update({24 + i: 0 for i in range(8)})
KNOWN.update({50 + i: c for i, c in enumerate(b'multichannel sound'.ljust(30, b'\0'))})


def find_key(d):
    """the shortest key (up to 32 bytes) the header's known bytes agree on"""
    for L in range(1, 33):
        key = {}
        if all(key.setdefault(p % L, REV[d[p]] ^ v) == REV[d[p]] ^ v for p, v in KNOWN.items()) and len(key) == L:
            return bytes(key[i] for i in range(L))
    # another sample name: the stream's 0xFF padding, the commonest byte at each place in a 10-byte key
    return bytes((~REV[collections.Counter(d[k:4000000:10]).most_common(1)[0][0]]) & 255 for k in range(10))


def decrypt(d):
    key = find_key(d)
    L = len(key)
    out = bytes(REV[b] ^ key[i % L] for i, b in enumerate(d))
    assert out[:4] == b'FSB4', 'not an FSB4 after decrypting'
    return out


def parse(out):
    n, sh, ds = struct.unpack_from('<III', out, 4)
    f = struct.unpack_from('<IIIIIIHHHH', out, 48 + 32)
    return dict(samples=f[0], rate=f[5], channels=f[9], data=out[48 + sh:48 + sh + ds])


if __name__ == '__main__':
    info = parse(decrypt(open(sys.argv[1], 'rb').read()))
    open(sys.argv[2], 'wb').write(info['data'])
    print(info['channels'], info['rate'], info['samples'])
