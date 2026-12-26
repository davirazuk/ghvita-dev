// The start-up pictures (assets/raw/*.rgba, tools/rawtex.py) packed in place: 62 MB the Vita read off its card before the title came up, 7 packed.
// LZ4's block format: the Vita unpacks it as fast as it copies memory. A packed one: "RGZ1", width, height, how many bytes, the bytes; one that's
// packed already is left alone. The same picture always comes out the same (an update sends what changed).
//   gcc -O2 -o rawpack tools/rawpack.c && ./rawpack assets/raw/*.rgba       ("-": anything, from stdin to stdout)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WINDOW = 65535, HASH = 1 << 16, DEPTH = 96 };

static uint32_t rd(const uint8_t * p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t hash(const uint8_t * p) { return rd(p) * 2654435761u >> 16; }

static size_t length(uint8_t * out, size_t o, size_t n)     // (what's past a token's 15)
{
    for (; n >= 255; n -= 255)
        out[o++] = 255;
    out[o++] = (uint8_t)n;
    return o;
}

static size_t pack(const uint8_t * in, size_t n, uint8_t * out)
{
    int32_t * head = malloc(HASH * sizeof(*head)), * prev = malloc(n * sizeof(*prev));
    memset(head, 0xff, HASH * sizeof(*head));
    size_t i = 0, lit = 0, o = 0;
    // (the format's: a match starts twelve bytes from the end at the latest, and the last five are as they are)
    while (n >= 13 && i + 12 <= n) {
        size_t best = 0, from = 0;
        const size_t most = n - 5 - i;
        int32_t at = head[hash(in + i)];
        for (int d = 0; d < DEPTH && at >= 0 && i - (size_t)at <= WINDOW; d++, at = prev[at]) {
            if (rd(in + at) != rd(in + i) || (best && in[at + best] != in[i + best]))
                continue;
            size_t k = 4;
            while (k < most && in[at + k] == in[i + k])
                k++;
            if (k > most)
                k = most;
            if (k > best)
                best = k, from = (size_t)at;
            if (k == most)
                break;
        }
        const size_t step = best >= 4 ? best : 1;
        if (best >= 4) {
            const size_t l = i - lit, m = best - 4;
            out[o++] = (uint8_t)((l < 15 ? l : 15) << 4 | (m < 15 ? m : 15));
            if (l >= 15)
                o = length(out, o, l - 15);
            memcpy(out + o, in + lit, l), o += l;
            out[o++] = (uint8_t)(i - from), out[o++] = (uint8_t)((i - from) >> 8);
            if (m >= 15)
                o = length(out, o, m - 15);
        }
        // (a long run's middle isn't worth remembering: only its ends)
        for (size_t k = 0; k < step && i + k + 4 <= n; k++)
            if (k < 4096 || k + 4096 > step) {
                const uint32_t h = hash(in + i + k);
                prev[i + k] = head[h], head[h] = (int32_t)(i + k);
            }
        i += step;
        if (best >= 4)
            lit = i;
    }
    const size_t l = n - lit;
    out[o++] = (uint8_t)((l < 15 ? l : 15) << 4);
    if (l >= 15)
        o = length(out, o, l - 15);
    memcpy(out + o, in + lit, l), o += l;
    free(head), free(prev);
    return o;
}

static int same(const uint8_t * s, size_t n, const uint8_t * want, size_t size)     // unpacked again, a byte at a time
{
    const uint8_t * e = s + n;
    uint8_t * d = malloc(size), * o = d;
    while (s < e) {
        const unsigned t = *s++;
        size_t l = t >> 4;
        if (l == 15) { unsigned b; do l += b = *s++; while (b == 255); }
        while (l--)
            *o++ = *s++;
        if (s >= e)
            break;
        const size_t off = s[0] | s[1] << 8;
        s += 2;
        l = t & 15;
        if (l == 15) { unsigned b; do l += b = *s++; while (b == 255); }
        for (l += 4; l--; o++)
            *o = o[-(long)off];
    }
    const int ok = (size_t)(o - d) == size && !memcmp(d, want, size);
    free(d);
    return ok;
}

// "rawpack -": whatever comes in, piece by piece (each its size, 4 bytes, and itself), packed the same way and sent on (its size then and itself; as it is where that's no smaller): tools/ready_tex.py
static int pieces(void)
{
    uint8_t h[4];
    while (fread(h, 1, 4, stdin) == 4) {
        const uint32_t n = rd(h);
        uint8_t * in = malloc((size_t)n + 1), * out = malloc((size_t)n + n / 255 + 64);
        if (!in || !out || fread(in, 1, n, stdin) != n)
            return fprintf(stderr, "a piece cut short\n"), 1;
        uint32_t c = (uint32_t)pack(in, n, out);
        if (!same(out, c, in, n))
            return fprintf(stderr, "a piece didn't come back the same\n"), 1;
        const int less = c < n;
        c = less ? c : n;
        if (fwrite(&c, 1, 4, stdout) != 4 || fwrite(less ? out : in, 1, c, stdout) != c)
            return 1;
        free(in), free(out);
    }
    return fflush(stdout) != 0;
}

int main(int argc, char ** argv)
{
    long long was = 0, is = 0;
    if (argc == 2 && !strcmp(argv[1], "-"))
        return pieces();
    for (int a = 1; a < argc; a++) {
        FILE * f = fopen(argv[a], "rb");
        uint8_t h[8];
        if (!f || fread(h, 1, 8, f) != 8)
            return fprintf(stderr, "%s: can't read it\n", argv[a]), 1;
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        if (!memcmp(h, "RGZ1", 4)) {
            fclose(f);
            is += size;
            continue;
        }
        const size_t n = (size_t)size - 8;
        if ((uint64_t)rd(h) * rd(h + 4) * 4 != n)
            return fprintf(stderr, "%s: not a picture of %u by %u\n", argv[a], rd(h), rd(h + 4)), 1;
        uint8_t * in = malloc(n + 1), * out = malloc(n + n / 255 + 64);
        fseek(f, 8, SEEK_SET);
        if (fread(in, 1, n, f) != n)
            return fprintf(stderr, "%s: cut short\n", argv[a]), 1;
        fclose(f);
        const uint32_t c = (uint32_t)pack(in, n, out);
        if (!same(out, c, in, n))
            return fprintf(stderr, "%s: didn't come back the same\n", argv[a]), 1;
        f = fopen(argv[a], "wb");
        if (!f || fwrite("RGZ1", 1, 4, f) != 4 || fwrite(h, 1, 8, f) != 8 || fwrite(&c, 1, 4, f) != 4 || fwrite(out, 1, c, f) != c || fclose(f) != 0)
            return fprintf(stderr, "%s: can't write it\n", argv[a]), 1;
        printf("%s: %ld -> %u\n", argv[a], size, c + 16);
        was += size - (c + 16), is += c + 16;
        free(in), free(out);
    }
    printf("%.1f MB, %.1f less\n", is / 1048576.0, was / 1048576.0);
    return 0;
}
