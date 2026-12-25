// The player's own Guitar Hero World Tour (Xbox 360) disc image, read here on the device (see disc.h).
// Formats as tools/disc reads them (and its README): XDVDFS, DATA/COMPRESSED's "CHNK" deflate chunks, paks of
// 32-byte big-endian records, scenes (.scn), texture dictionaries (.tex, Xenos-tiled DXT), the zones' node QB
// (.nqb: the band's start waypoints). The game's stage space is World Tour's own, so geometry goes in as it is.
#define _FILE_OFFSET_BITS 64
#include "disc.h"
#include "bakefs.h"
#include "made.h"
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <zlib.h>
#include "dl.h"
#include "plat.h"
#include "xma.h"
#include "ext/stb_image_write.h"
#ifdef __vita__
#include <psp2/io/fcntl.h>
#endif
#if !defined(__vita__) && !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(TEX_MAX)
#elif defined(__vita__)
#define TEX_MAX 256         // the Vita's memory: a venue's textures at most 256 px a side
#else
#define TEX_MAX 512
#endif

// ------------------------------------------------------------------------------------------------- the image
typedef struct {
#ifdef __vita__
    SceUID fd;
#elif defined(_WIN32)
    FILE * f;
#else
    int fd;
#endif
    int64_t base;           // where the XDVDFS volume starts
    uint32_t root, root_size;
    char dir[1024];         // an unpacked disc/mod folder (DATA/... files inside), or ""
} Disc;

static bool rd(Disc * d, int64_t off, void * buf, size_t n)
{
#ifdef __vita__
    return sceIoPread(d->fd, buf, n, off) == (int)n;
#elif defined(_WIN32)
    return _fseeki64(d->f, off, SEEK_SET) == 0 && fread(buf, 1, n, d->f) == n;
#else
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(d->fd, (char *)buf + got, n - got, (off_t)(off + (int64_t)got));
        if (r <= 0)
            return false;
        got += (size_t)r;
    }
    return true;
#endif
}

static uint32_t le32(const uint8_t * p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const uint8_t * p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t * p) { return (uint16_t)(p[0] << 8 | p[1]); }
static float bef(const uint8_t * p)
{
    uint32_t u = be32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static void disc_close(Disc * d);

static bool disc_open(Disc * d, const char * path)
{
    memset(d, 0, sizeof(*d));
#ifdef __vita__
    d->fd = -1;
#elif !defined(_WIN32)
    d->fd = -1;
#endif
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        snprintf(d->dir, sizeof(d->dir), "%s", path);
        size_t n = strlen(d->dir);
        while (n > 1 && d->dir[n - 1] == '/')
            d->dir[--n] = 0;
        return true;
    }
#ifdef __vita__
    d->fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (d->fd < 0)
        return false;
#elif defined(_WIN32)
    d->f = fopen(path, "rb");
    if (!d->f)
        return false;
#else
    d->fd = open(path, O_RDONLY);
    if (d->fd < 0)
        return false;
#endif
    static const int64_t bases[] = {0, 0xFD90000, 0x2080000, 0x18300000};
    for (int i = 0; i < 4; i++) {
        uint8_t h[28];
        if (rd(d, bases[i] + 32 * 2048, h, 28) && memcmp(h, "MICROSOFT*XBOX*MEDIA", 20) == 0) {
            d->base = bases[i];
            d->root = le32(h + 20);
            d->root_size = le32(h + 24);
            return d->root_size > 0 && d->root_size < (1 << 24);
        }
    }
    disc_close(d);
    return false;
}

static void disc_close(Disc * d)
{
    if (d->dir[0])
        return;
#ifdef __vita__
    if (d->fd >= 0)
        sceIoClose(d->fd);
#elif defined(_WIN32)
    if (d->f)
        fclose(d->f);
#else
    if (d->fd >= 0)
        close(d->fd);
#endif
}

// a file in a directory (its sector and size): the entries are a binary tree, walked whole (names compared
// ignoring case)
static bool dir_find(Disc * d, uint32_t sec, uint32_t size, const char * name, uint32_t * fsec, uint32_t * fsize,
                     bool * is_dir)
{
    uint8_t * b = malloc(size);
    if (!b || !rd(d, d->base + (int64_t)sec * 2048, b, size)) {
        free(b);
        return false;
    }
    bool found = false;
    uint32_t stack[512];
    int n = 0;
    stack[n++] = 0;
    size_t nl = strlen(name);
    while (n && !found) {
        uint32_t o = stack[--n] * 4;
        if (o + 14 > size)
            continue;
        uint16_t l = (uint16_t)(b[o] | b[o + 1] << 8), r = (uint16_t)(b[o + 2] | b[o + 3] << 8);
        if (l == 0xFFFF)
            continue;
        uint8_t len = b[o + 13];
        if (o + 14 + len <= size && len == nl) {
            bool same = true;
            for (size_t k = 0; k < nl && same; k++) {
                char a = (char)b[o + 14 + k], c = name[k];
                same = (a >= 'A' && a <= 'Z' ? a + 32 : a) == (c >= 'A' && c <= 'Z' ? c + 32 : c);
            }
            if (same) {
                *fsec = le32(b + o + 4);
                *fsize = le32(b + o + 8);
                *is_dir = (b[o + 12] & 0x10) != 0;
                found = true;
            }
        }
        if (l && n < 512)
            stack[n++] = l;
        if (r && n < 512)
            stack[n++] = r;
    }
    free(b);
    return found;
}

// a file's place on the disc by its path ("DATA/COMPRESSED/ZONES/z_studio.pak.xen"): its first sector and size
static bool disc_locate(Disc * d, const char * path, uint32_t * fsec, uint32_t * fsize)
{
    uint32_t sec = d->root, sz = d->root_size;
    bool is_dir = true;
    char part[128];
    const char * p = path;
    while (*p) {
        const char * s = strchr(p, '/');
        size_t n = s ? (size_t)(s - p) : strlen(p);
        if (n >= sizeof(part) || !is_dir)
            return false;
        memcpy(part, p, n);
        part[n] = 0;
        if (!dir_find(d, sec, sz, part, &sec, &sz, &is_dir))
            return false;
        p += n + (s ? 1 : 0);
    }
    if (is_dir)
        return false;
    *fsec = sec;
    *fsize = sz;
    return true;
}

static uint8_t * disc_read_file(const char * path, uint32_t * out_size)
{
    *out_size = 0;
    FILE * f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > (200u << 20)) {
        fclose(f);
        return NULL;
    }
    uint8_t * b = malloc((size_t)sz ? (size_t)sz : 1);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (uint32_t)sz;
    return b;
}

static uint8_t * chnk_decode_buf(const uint8_t * in, uint32_t size, uint32_t * out_size)
{
    if (size < 24 || memcmp(in, "CHNK", 4) != 0) {
        uint8_t * b = malloc(size ? size : 1);
        if (b && size)
            memcpy(b, in, size);
        *out_size = size;
        return b;
    }
    size_t total = 0, maxc = 0;
    for (uint32_t p = 0; (uint64_t)p + 24 <= size;) {
        if (memcmp(in + p, "CHNK", 4) != 0)
            break;
        uint32_t hs = be32(in + p + 4), cs = be32(in + p + 8), next = be32(in + p + 12), us = be32(in + p + 20);
        if ((uint64_t)p + hs + cs > size || us > (4u << 20))
            break;
        total += us;
        maxc = cs > maxc ? cs : maxc;
        if (!next || (uint64_t)p + next >= size)
            break;
        p += next;
    }
    uint8_t * out = malloc(total ? total : 1), * c = malloc(maxc ? maxc : 1);
    if (!out || !c) {
        free(out);
        free(c);
        *out_size = 0;
        return NULL;
    }
    size_t n = 0;
    for (uint32_t p = 0; (uint64_t)p + 24 <= size;) {
        if (memcmp(in + p, "CHNK", 4) != 0)
            break;
        uint32_t hs = be32(in + p + 4), cs = be32(in + p + 8), next = be32(in + p + 12), us = be32(in + p + 20);
        if ((uint64_t)p + hs + cs > size || us > (4u << 20) || n + us > total)
            break;
        memcpy(c, in + p + hs, cs);
        z_stream z;
        memset(&z, 0, sizeof(z));
        if (inflateInit2(&z, -15) != Z_OK)
            break;
        z.next_in = c;
        z.avail_in = cs;
        z.next_out = out + n;
        z.avail_out = (uInt)(total - n);
        int r = inflate(&z, Z_FINISH);
        n += z.total_out;
        inflateEnd(&z);
        if (r != Z_STREAM_END && r != Z_OK && r != Z_BUF_ERROR)
            break;
        if (!next || (uint64_t)p + next >= size)
            break;
        p += next;
    }
    free(c);
    *out_size = (uint32_t)n;
    return out;
}

static uint8_t * disc_unpacked_dir(Disc * d, const char * path, uint32_t * out_size)
{
    char p[1200];
    const char * alts[8] = {path, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
    char a1[900], a2[900], a3[900], a4[900], a5[900], a6[900], a7[900];
    const char * comp = strstr(path, "DATA/COMPRESSED/");
    if (comp) {
        snprintf(a1, sizeof(a1), "DATA/%s", comp + strlen("DATA/COMPRESSED/"));
        alts[1] = a1;
        const char * songs = strstr(path, "DATA/COMPRESSED/SONGS/");
        if (songs) {
            const char * base = songs + strlen("DATA/COMPRESSED/SONGS/");
            snprintf(a2, sizeof(a2), "DATA/%s", base);
            alts[2] = a2;
            // DLC/mod packs are often named a<name>_song.pak.xen in DATA/
            snprintf(a3, sizeof(a3), "DATA/a%s", base);
            alts[3] = a3;
            // also try case-preserving name from the "a" prefixed file on disk by scanning common pattern
            char low[256];
            snprintf(low, sizeof(low), "%s", base);
            for (int i = 0; low[i]; i++)
                if (low[i] >= 'A' && low[i] <= 'Z') low[i] += 32;
            snprintf(a4, sizeof(a4), "DATA/%s", low);
            alts[4] = a4;
            snprintf(a5, sizeof(a5), "DATA/a%s", low);
            alts[5] = a5;
        }
    }
    if (strstr(path, "DATA/COMPRESSED/PAK/qb.pab.xen")) {
        snprintf(a6, sizeof(a6), "DATA/PAK/qb.pab.xen");
        alts[6] = a6;
    }
    // mod music may be under MUSIC/ with same name; path is usually already DATA/MUSIC/...
    if (strstr(path, "DATA/MUSIC/")) {
        snprintf(a7, sizeof(a7), "%s", path);
        alts[7] = a7;
    }
    for (int i = 0; i < 8; i++) {
        if (!alts[i])
            continue;
        snprintf(p, sizeof(p), "%s/%s", d->dir, alts[i]);
        uint32_t sz = 0;
        uint8_t * raw = disc_read_file(p, &sz);
        if (!raw)
            continue;
        uint8_t * out = chnk_decode_buf(raw, sz, out_size);
        free(raw);
        if (out)
            return out;
    }
    // The PC mods put DLC paks in DATA/ with their original capitals (aDLC1123_song.pak.xen) while the importer
    // builds the name from the props' lower-case key. Linux and the Vita's card are case-sensitive, so match the
    // basename without case (and with the mod's "a" prefix)
    {
        const char * base = strrchr(path, '/');
        base = base ? base + 1 : path;
        char want[300], want_a[320];
        size_t wn = 0;
        for (; base[wn] && wn < sizeof(want) - 1; wn++)
            want[wn] = (char)tolower((unsigned char)base[wn]);
        want[wn] = 0;
        snprintf(want_a, sizeof(want_a), "a%s", want);
        static const char * const sub[2] = {"DATA", "DATA/MUSIC"};
        for (int s = 0; s < 2; s++) {
            char dd[1200];
            snprintf(dd, sizeof(dd), "%s/%s", d->dir, sub[s]);
            DIR * dp = opendir(dd);
            if (!dp)
                continue;
            struct dirent * de;
            while ((de = readdir(dp))) {
                char have[300];
                size_t hn = 0;
                for (; de->d_name[hn] && hn < sizeof(have) - 1; hn++)
                    have[hn] = (char)tolower((unsigned char)de->d_name[hn]);
                have[hn] = 0;
                if (strcmp(have, want) && strcmp(have, want_a))
                    continue;
                snprintf(p, sizeof(p), "%s/%s", dd, de->d_name);
                uint32_t sz = 0;
                uint8_t * raw = disc_read_file(p, &sz);
                if (!raw)
                    continue;
                uint8_t * out = chnk_decode_buf(raw, sz, out_size);
                free(raw);
                if (out) {
                    closedir(dp);
                    return out;
                }
            }
            closedir(dp);
        }
    }
    *out_size = 0;
    return NULL;
}

// a DATA/COMPRESSED file unpacked straight from the disc, a chunk at a time: only the unpacked file (sized exactly
// from the chunks' headers first) and one packed chunk are in memory, never the whole packed file beside it. The
// Vita's heap is 96 MB and a venue's pak unpacks to as much as 63 MB. Same result as disc_file + unchnk
static uint8_t * disc_unpacked(Disc * d, const char * path, uint32_t * out_size)
{
    if (d->dir[0])
        return disc_unpacked_dir(d, path, out_size);
    uint32_t sec, size;
    *out_size = 0;
    if (!disc_locate(d, path, &sec, &size) || size > (200u << 20))
        return NULL;
    int64_t base = d->base + (int64_t)sec * 2048;
    uint8_t h[24];
    if (size < 24 || !rd(d, base, h, 24) || memcmp(h, "CHNK", 4) != 0) {
        uint8_t * b = malloc(size ? size : 1);
        if (b && !rd(d, base, b, size)) {
            free(b);
            return NULL;
        }
        *out_size = size;
        return b;
    }
    // pass 1: the headers, for the unpacked size and the biggest packed chunk
    size_t total = 0, maxc = 0;
    for (uint32_t p = 0; (uint64_t)p + 24 <= size;) {
        if (!rd(d, base + p, h, 24) || memcmp(h, "CHNK", 4) != 0)
            break;
        uint32_t hs = be32(h + 4), cs = be32(h + 8), next = be32(h + 12), us = be32(h + 20);
        if ((uint64_t)p + hs + cs > size || us > (4u << 20))
            break;
        total += us;
        maxc = cs > maxc ? cs : maxc;
        if (!next || (uint64_t)p + next >= size)
            break;
        p += next;
    }
    uint8_t * out = malloc(total ? total : 1), * c = malloc(maxc ? maxc : 1);
    if (!out || !c) {
        free(out);
        free(c);
        return NULL;
    }
    // pass 2: each chunk read and inflated into its place
    size_t n = 0;
    for (uint32_t p = 0; (uint64_t)p + 24 <= size;) {
        if (!rd(d, base + p, h, 24) || memcmp(h, "CHNK", 4) != 0)
            break;
        uint32_t hs = be32(h + 4), cs = be32(h + 8), next = be32(h + 12), us = be32(h + 20);
        if ((uint64_t)p + hs + cs > size || us > (4u << 20) || n + us > total || !rd(d, base + p + hs, c, cs))
            break;
        z_stream z;
        memset(&z, 0, sizeof(z));
        if (inflateInit2(&z, -15) != Z_OK)
            break;
        z.next_in = c;
        z.avail_in = cs;
        z.next_out = out + n;
        z.avail_out = (uInt)(total - n);
        int r = inflate(&z, Z_FINISH);
        n += z.total_out;
        inflateEnd(&z);
        if (r != Z_STREAM_END && r != Z_OK && r != Z_BUF_ERROR)
            break;
        if (!next || (uint64_t)p + next >= size)
            break;
        p += next;
    }
    free(c);
    *out_size = (uint32_t)n;
    return out;
}

// ----------------------------------------------------------------------------------------------------- paks
static uint32_t qb(const char * s)
{
    // (half a byte at a time: a bit at a time, finding the bones by their names was a quarter of posing the band)
    static const uint32_t half[16] = {0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
                                      0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; s++) {
        const uint8_t ch = (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
        c = half[(c ^ ch) & 15] ^ (c >> 4);
        c = half[(c ^ (ch >> 4)) & 15] ^ (c >> 4);
    }
    return c;
}

typedef struct {
    uint32_t type;
    const uint8_t * data;
    uint32_t size;
    uint32_t full;          // its name's key (a menu picture is found by it)
} DEntry;

static int pak_entries(const uint8_t * d, uint32_t size, DEntry * out, int max)
{
    uint32_t last = qb(".last");
    int n = 0;
    for (uint32_t o = 0; o + 32 <= size && n < max; o += 32) {
        uint32_t t = be32(d + o), off = be32(d + o + 4), sz = be32(d + o + 8);
        if (t == last)
            break;
        if ((uint64_t)o + off + sz > size)
            continue;
        out[n].type = t;
        out[n].data = d + o + off;
        out[n].size = sz;
        out[n].full = be32(d + o + 16);
        n++;
    }
    return n;
}

// ------------------------------------------------------------------------------------------------- textures
typedef struct {
    uint32_t key;
    uint8_t fmt;            // the fetch constant's format (0x12 DXT1, 0x13 DXT3, 0x14 DXT5, 0x06 8888, 0x02 8, 0x31 DXN)
    int w, h;
    uint8_t * rgba;         // decoded on first use
    const uint8_t * dict;   // where it is
    uint32_t dict_size, pos;
    uint32_t rel;           // added to its pixels' offset (a lone .img: its pixels from 0x1000)
    bool tried;
    int max;                // the largest side kept (0: TEX_MAX)
} DImg;

static uint32_t tiled_off(uint32_t x, uint32_t y, uint32_t pitch, uint32_t lb)
{
    uint32_t macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (lb + 7);
    uint32_t micro = ((x & 7) + ((y & 6) << 2)) << lb;
    uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
    return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

static void rgb565(uint16_t c, uint8_t * o)
{
    o[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
    o[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
    o[2] = (uint8_t)((c & 31) * 255 / 31);
}

// one 4x4 block (little-endian after the 8in16 swap) into 16 RGBA texels
static void dxt_colour(const uint8_t * b, uint8_t out[16][4], bool one_bit)
{
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    uint8_t p[4][4];
    rgb565(c0, p[0]);
    rgb565(c1, p[1]);
    p[0][3] = p[1][3] = p[2][3] = 255;
    p[3][3] = 255;
    for (int k = 0; k < 3; k++) {
        if (c0 > c1 || !one_bit) {
            p[2][k] = (uint8_t)((2 * p[0][k] + p[1][k]) / 3);
            p[3][k] = (uint8_t)((p[0][k] + 2 * p[1][k]) / 3);
        } else {
            p[2][k] = (uint8_t)((p[0][k] + p[1][k]) / 2);
            p[3][k] = 0;
        }
    }
    if (one_bit && c0 <= c1)
        p[3][3] = 0;
    uint32_t bits = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
    for (int i = 0; i < 16; i++)
        memcpy(out[i], p[(bits >> (2 * i)) & 3], 4);
}

static void dxt5_alpha(const uint8_t * b, uint8_t out[16][4])
{
    uint8_t a[8] = {b[0], b[1]};
    for (int k = 2; k < 8; k++)
        a[k] = b[0] > b[1] ? (uint8_t)(((8 - k) * b[0] + (k - 1) * b[1]) / 7)
             : k < 6 ? (uint8_t)(((6 - k) * b[0] + (k - 1) * b[1]) / 5) : (k == 6 ? 0 : 255);
    uint64_t bits = 0;
    for (int k = 0; k < 6; k++)
        bits |= (uint64_t)b[2 + k] << (8 * k);
    for (int i = 0; i < 16; i++)
        out[i][3] = a[(bits >> (3 * i)) & 7];
}

static bool img_decode_at(DImg * im, uint32_t hdr, uint32_t base);

static bool img_decode(DImg * im)
{
    im->tried = true;
    const uint8_t * h = im->dict + im->pos;
    return img_decode_at(im, be32(h + 0x1C), be32(h + 0x24) + im->rel);
}

// hdr: the D3D header (its fetch constant 28 bytes in), base: the pixels
static bool img_decode_at(DImg * im, uint32_t hdr, uint32_t base)
{
    im->tried = true;
    const uint8_t * d = im->dict;
    if (hdr + 52 > im->dict_size)
        return false;
    const uint8_t * f = d + hdr + 28;      // the fetch constant: the D3D header's last six words
    uint32_t w0 = be32(f), w1 = be32(f + 4), w2 = be32(f + 8), w5 = be32(f + 20);
    bool tiled = (w0 >> 31) != 0;
    uint32_t pitch = ((w0 >> 22) & 0x1FF) * 32, fmt = w1 & 0x3F, endian = (w1 >> 6) & 3, dim = (w5 >> 9) & 3;
    int w = (int)(w2 & 0x1FFF) + 1, hh = (int)((w2 >> 13) & 0x1FFF) + 1;
    int bw, bpb;
    if (fmt == 0x12)
        bw = 4, bpb = 8;
    else if (fmt == 0x13 || fmt == 0x14)
        bw = 4, bpb = 16;
    else if (fmt == 0x06)
        bw = 1, bpb = 4;
    else if (fmt == 0x02)
        bw = 1, bpb = 1;
    else if (fmt == 0x03 || fmt == 0x04)
        bw = 1, bpb = 2;            // 1_5_5_5, 5_6_5: 16-bit words (the instruments' woods)
    else
        return false;
    // (a cube map, dim 3: a shiny thing's reflection; its first face is laid out as a flat picture, and stands in)
    if ((dim != 1 && dim != 3) || w > 4096 || hh > 4096)
        return false;
    int wb = (w + bw - 1) / bw, hb = (hh + bw - 1) / bw, lb = bpb == 1 ? 0 : bpb == 2 ? 1 : bpb == 4 ? 2 : bpb == 8 ? 3 : 4;
    uint32_t pb = tiled ? (uint32_t)((wb + 31) / 32 * 32) : pitch / (uint32_t)bw;
    uint8_t * rgba = calloc((size_t)wb * bw * hb * bw, 4);
    if (!rgba)
        return false;
    int W = wb * bw;
    for (int y = 0; y < hb; y++)
        for (int x = 0; x < wb; x++) {
            uint32_t so = base + (tiled ? tiled_off((uint32_t)x, (uint32_t)y, pb, (uint32_t)lb) : ((uint32_t)y * pb + (uint32_t)x) * (uint32_t)bpb);
            if (so + (uint32_t)bpb > im->dict_size)
                continue;
            uint8_t blk[16];
            memcpy(blk, d + so, (size_t)bpb);
            if (endian == 1)
                for (int k = 0; k < bpb; k += 2) {
                    uint8_t t = blk[k];
                    blk[k] = blk[k + 1];
                    blk[k + 1] = t;
                }
            else if (endian == 2)
                for (int k = 0; k < bpb; k += 4) {
                    uint8_t t0 = blk[k], t1 = blk[k + 1];
                    blk[k] = blk[k + 3], blk[k + 1] = blk[k + 2], blk[k + 2] = t1, blk[k + 3] = t0;
                }
            if (fmt == 0x02) {
                // 8: one grey (a mask or a light map)
                uint8_t * o = rgba + ((size_t)y * W + x) * 4;
                o[0] = o[1] = o[2] = blk[0], o[3] = 255;
                continue;
            }
            if (fmt == 0x03 || fmt == 0x04) {
                // a 16-bit word, big-endian on the disc (after an 8in16 swap, the bytes are the other way round)
                uint16_t v = endian == 1 ? (uint16_t)(blk[0] | blk[1] << 8) : (uint16_t)(blk[0] << 8 | blk[1]);
                uint8_t * o = rgba + ((size_t)y * W + x) * 4;
                if (fmt == 0x03) {
                    o[0] = (uint8_t)(((v >> 10) & 31) * 255 / 31), o[1] = (uint8_t)(((v >> 5) & 31) * 255 / 31);
                    o[2] = (uint8_t)((v & 31) * 255 / 31), o[3] = v & 0x8000 ? 255 : 0;
                } else {
                    o[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31), o[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
                    o[2] = (uint8_t)((v & 31) * 255 / 31), o[3] = 255;
                }
                continue;
            }
            if (fmt == 0x06) {
                // 8_8_8_8 as A R G B
                uint8_t * o = rgba + ((size_t)y * W + x) * 4;
                o[0] = blk[1], o[1] = blk[2], o[2] = blk[3], o[3] = blk[0];
                continue;
            }
            uint8_t t[16][4];
            if (fmt == 0x12)
                dxt_colour(blk, t, true);
            else {
                dxt_colour(blk + 8, t, false);
                if (fmt == 0x14)
                    dxt5_alpha(blk, t);
                else
                    for (int i = 0; i < 16; i++)
                        t[i][3] = (uint8_t)(((blk[i / 2] >> (4 * (i & 1))) & 15) * 17);
            }
            for (int i = 0; i < 16; i++)
                memcpy(rgba + ((size_t)(y * 4 + i / 4) * W + x * 4 + i % 4) * 4, t[i], 4);
        }
    // to the size kept: its own, or halved till it fits (each step a 2x2 average)
    int cw = W, ch = hb * bw;
    int keep = im->max ? im->max : TEX_MAX;
    while (cw > keep || ch > keep) {
        int nw = cw > 1 ? cw / 2 : 1, nh = ch > 1 ? ch / 2 : 1;
        uint8_t * s = malloc((size_t)nw * nh * 4);
        if (!s)
            break;
        for (int y = 0; y < nh; y++)
            for (int x = 0; x < nw; x++)
                for (int c = 0; c < 4; c++) {
                    int x0 = x * cw / nw, y0 = y * ch / nh, x1 = cw > 1 ? x0 + 1 : x0, y1 = ch > 1 ? y0 + 1 : y0;
                    s[((size_t)y * nw + x) * 4 + c] = (uint8_t)((rgba[((size_t)y0 * cw + x0) * 4 + c] + rgba[((size_t)y0 * cw + x1) * 4 + c] +
                                                                 rgba[((size_t)y1 * cw + x0) * 4 + c] + rgba[((size_t)y1 * cw + x1) * 4 + c] + 2) / 4);
                }
        free(rgba);
        rgba = s;
        // (the padding to whole blocks goes with the first halving: the picture's own size, halved)
        cw = nw, ch = nh;
    }
    im->rgba = rgba;
    im->w = cw, im->h = ch;
    (void)w;
    (void)hh;
    return true;
}

static int tex_dict(const uint8_t * d, uint32_t size, DImg * out, int max)
{
    if (size < 0x1C || be32(d) != 0xFACECAA7u)
        return 0;
    int count = be16(d + 6), n = 0;
    uint32_t table = be32(d + 8);
    for (int i = 0; i < count && n < max; i++) {
        uint32_t pos = table + (uint32_t)i * 0x28;
        if (pos + 0x28 > size)
            break;
        memset(&out[n], 0, sizeof(DImg));
        out[n].key = be32(d + pos + 4);
        uint32_t hdr = be32(d + pos + 0x1C);
        out[n].fmt = hdr + 36 <= size ? (uint8_t)(be32(d + hdr + 32) & 0x3F) : 0;
        out[n].dict = d;
        out[n].dict_size = size;
        out[n].pos = pos;
        n++;
    }
    return n;
}

// --------------------------------------------------------------------------------------------------- scenes
typedef struct {
    float p[3], uv[2];
    uint8_t l[4];
} DVert;

typedef struct {
    uint32_t tex;
    int vc, tc;
    bool wraps;
    bool one_sided;         // its material draws only its front (World Tour's 0x40 in the material's flags at 0x9C)
    uint8_t blend;          // the material's blend (0x78): 0x0b the light volumes (the spots' beams), added on
    DVert * v;
    uint16_t * idx;
    float * vl;             // World Tour's vertex lights on each vertex (r, g, b), added when the zone is written
    uint8_t alpha;                  // a see-through overlay (a screen's LED grid): its opacity x 255 (0: solid)
    uint8_t acols, arows, afps;     // AnimatedTexture: its picture a flipbook of cols x rows frames, played at fps
    uint8_t fx;                     // 1 a flipbook, 2 fire (Fire2D: its flame sheet, added on, flickering)
} DPart;

typedef struct {
    DPart * parts;
    int n, cap;
} DParts;

// World Tour's crowd: its impostor billboards (the zone's Crowd_Billboard mesh, a Billboard_Fast material on
// crowd_atlas0): per member its pivot, half width, bottom and top, which of the atlas' 4 x 2 crowd models it shows (and
// the part of that model's picture), and its baked colour at the top and bottom
typedef struct {
    float p[3], hw, y0, y1, uv[4], top[3], bot[3];
    int slot;
} DCrowdQuad;
static struct {
    DCrowdQuad * q;
    int n, cap;
} crowdq;

static float half(uint16_t h)
{
    int e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? INFINITY : ldexpf((float)(m + 1024), e - 25);
    return (h & 0x8000) ? -v : v;
}

// the scene's static meshes, each with its material's first texture found in the zone's dictionaries
static inline __attribute__((always_inline)) void qrot(const float q[4], const float v[3], float o[3]);
static void angles_quat(const float a[3], float q[4]);

// a scene sector's node in the zone's node QB (its name is the sector's key): where it stands, how it's turned, and
// whether it's there when a song plays (created at start, or on the progress flags a normal song has: LS_ALWAYS,
// LS_3_5_PRE, LS_ENCORE_PRE [gd-game-04/docs/venues.md]). 1 there, 0 not, -1 no node found
static int node_info(const DEntry * e, int ne, uint32_t key, float pos[3], float ang[3], bool * object, uint32_t * group)
{
    *group = 0;
    uint32_t NAME = qb("name"), POS = qb("pos"), ANG = qb("angles"), START = qb("createdatstart"), CLASS = qb("class"),
             OBJECT = qb("LevelObject"),
             PROG = qb("createdonprogress"), FROMVAR = qb("createdfromvariable"), nqb = qb(".nqb");
    uint32_t ok_prog[3] = {qb("LS_ALWAYS"), qb("LS_3_5_PRE"), qb("LS_ENCORE_PRE")};
    memset(pos, 0, 12);
    memset(ang, 0, 12);
    *object = false;
    for (int i = 0; i < ne; i++) {
        if (e[i].type != nqb)
            continue;
        const uint8_t * D = e[i].data;
        for (uint32_t o = 8; o + 4 <= e[i].size; o += 4) {
            if (be32(D + o) != key || be32(D + o - 4) != NAME)
                continue;
            int there = 0;
            bool variable = false;
            uint32_t q = be32(D + o - 8 + 12);
            for (int k = 0; q && q + 16 <= e[i].size && k < 64; k++) {
                uint32_t nk = be32(D + q + 4), v = be32(D + q + 8);
                if ((nk == POS || nk == ANG) && v + 16 <= e[i].size)
                    for (int a = 0; a < 3; a++)
                        (nk == POS ? pos : ang)[a] = bef(D + v + 4 + 4 * a);
                if (nk == 0 && v == START)
                    there = 1;
                if (nk == PROG)
                    for (int f = 0; f < 3; f++)
                        there |= v == ok_prog[f];
                variable |= nk == FROMVAR;
                if (nk == CLASS)
                    *object = v == OBJECT;
                if (nk == qb("lightgroup"))
                    *group = v;
                q = be32(D + q + 12);
            }
            (void)variable;     // (made from a script's variable: off, as most of them start)
            return there;
        }
    }
    return -1;
}

// ------------------------------------------------------------------------------------------------- lights
// a zone's LevelLight nodes as World Tour's light manager has them [gd-game-04/docs/venues.md, "Lights"]: the ones baked
// here are its vertex lights (flag vertexlight: the neon, the stage's spots), point or spot, lit when a song starts
typedef struct {
    float pos[3], col[3], dir[3];   // colour x intensity; a spot shines along its rotationquat x (0, -1, 0)
    float a0, a1;                   // attenstart, attenend
    float cos_in, cos_out;          // a spot's hotspot and field (full angles)
    bool spot;
    uint32_t group;                 // lightgroup (None: everywhere)
} DLight;

static float qv_float(uint32_t u)
{
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static int zone_lights(const DEntry * e, int ne, DLight * out, int max)
{
    uint32_t NAME = qb("name"), CLASS = qb("class"), LL = qb("LevelLight"), TYPE = qb("type"), nqb = qb(".nqb");
    int n = 0;
    for (int i = 0; i < ne && n < max; i++) {
        if (e[i].type != nqb)
            continue;
        const uint8_t * D = e[i].data;
        uint32_t S = e[i].size;
        for (uint32_t it = 0; it + 16 <= S && n < max; it += 4) {
            uint8_t t0 = (uint8_t)(be32(D + it) >> 8);
            if (be32(D + it + 4) != NAME || (t0 != 0x0D && t0 != 0x1A))
                continue;
            DLight L;
            memset(&L, 0, sizeof(L));
            float inten = 1, hot = 45, field = 45, q[4] = {0, 0, 0, 1};
            L.a0 = 7.5f, L.a1 = 15;
            L.col[0] = L.col[1] = L.col[2] = 1;
            bool light = false, vl = false, exclude = false, point = false;
            uint32_t p = it;
            for (int k = 0; p && p + 16 <= S && k < 64; k++) {
                uint8_t t = (uint8_t)(be32(D + p) >> 8);
                uint32_t key = be32(D + p + 4), v = be32(D + p + 8);
                if (key == CLASS)
                    light = v == LL;
                else if (key == TYPE)
                    L.spot = v == qb("spot"), point = v == qb("point");
                else if (key == qb("pos") && t == 0x06 && v + 16 <= S)
                    for (int a = 0; a < 3; a++)
                        L.pos[a] = bef(D + v + 4 + 4 * a);
                else if (key == qb("lightcolor") && t == 0x06 && v + 16 <= S)
                    for (int a = 0; a < 3; a++)
                        L.col[a] = bef(D + v + 4 + 4 * a);
                else if (key == qb("intensity") && t == 0x02)
                    inten = qv_float(v);
                else if (key == qb("attenstart") && t == 0x02)
                    L.a0 = qv_float(v);
                else if (key == qb("attenend") && t == 0x02)
                    L.a1 = qv_float(v);
                else if (key == qb("hotspot") && t == 0x02)
                    hot = qv_float(v);
                else if (key == qb("field") && t == 0x02)
                    field = qv_float(v);
                else if (key == qb("lightgroup"))
                    L.group = v;
                else if (key == qb("rotationquat") && t == 0x0C && v + 12 <= S) {
                    uint32_t c = be32(D + v + 4), first = be32(D + v + 8);
                    if (c == 4 && first + 16 <= S)
                        for (int a = 0; a < 4; a++)
                            q[a] = bef(D + first + 4 * a);
                } else if (key == 0 && (t == 0x0D || t == 0x1A)) {
                    vl |= v == qb("vertexlight");
                    exclude |= v == qb("ExcludeLevel");
                }
                p = be32(D + p + 12);
            }
            if (!light || !vl || exclude || !(point || L.spot) || inten <= 0 || L.a1 <= 0)
                continue;
            for (int a = 0; a < 3; a++)
                L.col[a] *= inten;
            static const float down[3] = {0, -1, 0};
            qrot(q, down, L.dir);
            L.cos_in = cosf(hot * 3.14159265f / 360), L.cos_out = cosf(field * 3.14159265f / 360);
            if (L.group == qb("None"))
                L.group = 0;
            out[n++] = L;
        }
    }
    return n;
}

// the vertex lights' sum at P with normal N (World Tour's vertex shader: attenuation from attenstart / end, N.L, a spot's
// cone between its field and its hotspot)
static void vertex_lights(const DLight * L, int nl, uint32_t group, const float P[3], const float N[3], float out[3])
{
    out[0] = out[1] = out[2] = 0;
    for (int i = 0; i < nl; i++) {
        if (L[i].group && L[i].group != group)
            continue;
        float d[3] = {L[i].pos[0] - P[0], L[i].pos[1] - P[1], L[i].pos[2] - P[2]};
        float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        float e2 = L[i].a1 * L[i].a1, s2 = L[i].a0 * L[i].a0;
        float att = (e2 - d2) / (e2 - s2 + 0.0001f);
        if (att <= 0)
            continue;
        att = att > 1 ? 1 : att;
        float len = sqrtf(d2) + 1e-6f, l[3] = {d[0] / len, d[1] / len, d[2] / len};
        float nl_ = N[0] * l[0] + N[1] * l[1] + N[2] * l[2];
        if (nl_ <= 0)
            continue;
        float cone = 1;
        if (L[i].spot) {
            float c = -(l[0] * L[i].dir[0] + l[1] * L[i].dir[1] + l[2] * L[i].dir[2]);
            cone = (c - L[i].cos_out) / (L[i].cos_in - L[i].cos_out + 0.0001f);
            cone = cone < 0 ? 0 : cone > 1 ? 1 : cone;
        }
        for (int c = 0; c < 3; c++)
            out[c] += L[i].col[c] * att * nl_ * cone;
    }
}

// a packed normal (11, 11, 10 bits, signed)
static void unpack_n(uint32_t v, float * n)
{
    int x = (int)(v & 0x7FF), y = (int)((v >> 11) & 0x7FF), z = (int)((v >> 22) & 0x3FF);
    x = x & 0x400 ? x - 0x800 : x, y = y & 0x400 ? y - 0x800 : y, z = z & 0x200 ? z - 0x400 : z;
    n[0] = x / 1023.0f, n[1] = y / 1023.0f, n[2] = z / 511.0f;
}

static const char * dbg_name(uint32_t k);  // (disc_band.inc: a key's name, when the disc's debug pak has it)

static void scene_parts(const uint8_t * d, uint32_t size, const DImg * tex, int ntex, DParts * out, const DEntry * e,
                        int ne)
{
    enum { MAXL = 128 };
    static DLight lights[MAXL];
    int nl = zone_lights(e, ne, lights, MAXL);
    plat_log("disc: %d vertex lights", nl);
    if (size < 0x40)
        return;
    int nmat = be16(d + 0x22);
    uint32_t p = 0x30;
    enum { MAXMAT = 1024 };
    static uint32_t mkey[MAXMAT], mtex[MAXMAT], mflag[MAXMAT], mblend[MAXMAT], mshader[MAXMAT], mfx[MAXMAT], manim[MAXMAT], malpha[MAXMAT];
    int nm = 0;
    // effects drawn by World Tour's own shaders (camera-facing crowd and flare cards, flipbook atlases, fire): as a
    // plain textured surface they're rainbow panels and mosaics, so they're left out
    static const char * const fx[] = {"Billboard", "Billboard_Fast", "Billboard_FastLit", "AnimatedTexture",
                                      "AnimatedTexture_Lit", "AnimatedTexture_Billboard", "Fire2D_Noise2", "Flare"};
    uint32_t fxk[sizeof(fx) / sizeof(fx[0])];
    for (size_t k = 0; k < sizeof(fx) / sizeof(fx[0]); k++)
        fxk[k] = qb(fx[k]);
    for (int i = 0; i < nmat && nm < MAXMAT; i++) {
        if (p + 0xD0 > size)
            return;
        uint32_t nT = be32(d + p + 0x88), oT = be32(d + p + 0x8C), msize = be32(d + p + 0x94);
        mkey[nm] = be32(d + p);
        mtex[nm] = 0;
        mflag[nm] = be32(d + p + 0x9C);
        mblend[nm] = be32(d + p + 0x78);
        uint32_t shader = be32(d + p + 0x70);
#ifndef __vita__
        if (getenv("GHV_MATDUMP")) {
            fprintf(stderr, "mat %08x sh %08x:", be32(d + p), shader);
            for (int q = 0x40; q < 0xD0; q += 4)
                fprintf(stderr, " %08x", be32(d + p + q));
            fprintf(stderr, " | tex");
            for (uint32_t k = 0; k < nT && p + oT + 4 * k + 4 <= size; k++)
                fprintf(stderr, " %08x", be32(d + p + oT + 4 * k));
            fprintf(stderr, " |");
            for (uint32_t q = 0xD0; q < msize && p + q + 4 <= size; q += 4) {
                float fv = bef(d + p + q);
                fprintf(stderr, " %g", fv);
            }
            fprintf(stderr, "\n");
        }
#endif
        bool effect = false;
        for (size_t k = 0; k < sizeof(fxk) / sizeof(fxk[0]); k++)
            effect |= shader == fxk[k];
        // the ones drawn here after all: a flipbook (its frames' grid and pace in its first constants), and fire
        manim[nm] = 0;
        // (9224d2a1: the menu set's fire sheets, a flipbook of the same layout whose name isn't in the disc's strings -
        // drawn as plain sheets they were black slabs over World Tour's logo)
        if (shader == qb("AnimatedTexture") || shader == qb("AnimatedTexture_Lit") || shader == qb("AnimatedTexture_Billboard") ||
            shader == 0x9224d2a1u) {
            uint32_t oc = be32(d + p + 0x7C);
            if (be32(d + p + 0x78) >= 3 && p + oc + 48 <= size) {
                float c = bef(d + p + oc), r = bef(d + p + oc + 16), f = bef(d + p + oc + 32);
                if (c >= 1 && c <= 16 && r >= 1 && r <= 16 && f > 0 && f < 120) {
                    manim[nm] = 1u << 24 | (uint32_t)c << 16 | (uint32_t)r << 8 | (uint32_t)(f + 0.5f);
                    effect = false;
                }
            }
            if (shader == 0x9224d2a1u)
                mblend[nm] = 0x0b;      // (flames on black: added on, and hiding nothing behind them)
        } else if (shader == qb("Fire2D_Noise2")) {
            manim[nm] = 2u << 24;
            effect = false;
        } else if ((shader == qb("Billboard") || shader == qb("Billboard_Fast") || shader == qb("Billboard_FastLit")) && nT &&
                   p + oT + 4 <= size && be32(d + p + oT) != qb("tex\\models\\real_crowd\\crowd_atlas0.dds"))
            effect = false;             // (a sign, a flare card: drawn as it stands; the crowd's are wtcrowd's)
        mshader[nm] = shader;
        mfx[nm] = 0;
        // the screens' overlay (shader 97aca7e4: its pattern twice and the screen's mask), laid over the jumbotron and
        // the stage's screens at its colour's opacity
        malpha[nm] = 0;
        if (shader == 0x97aca7e4u && be32(d + p + 0x80) >= 1 && p + be32(d + p + 0x84) + 16 <= size) {
            float a = bef(d + p + be32(d + p + 0x84) + 12);
            malpha[nm] = a > 0.02f && a < 0.98f ? (uint32_t)(a * 255 + 0.5f) : 0;
        }
        if (effect) {
            if (nT && p + oT + 4 <= size)
                mfx[nm] = be32(d + p + oT);     // (its first picture: the crowd's atlas, for one)
            nT = 0;                     // (no picture: its meshes are skipped)
        }
        if (manim[nm] >> 24 == 2)
            nT = nT > 1 ? 1 : nT;           // (fire: its flame sheet; the noise and the mask are its shader's)
        for (uint32_t k = 0; k < nT && p + oT + 4 * k + 4 <= size && !mtex[nm]; k++) {
            uint32_t key = be32(d + p + oT + 4 * k);
            // the colour picture: a material may list its normal map (DXN) first
            for (int t = 0; t < ntex; t++)
                if (tex[t].key == key && tex[t].fmt != 0x31 && tex[t].fmt != 0)
                    mtex[nm] = key;
        }
        nm++;
        if (!msize)
            return;
        p += msize;
    }
    uint32_t s = 0x20 + be32(d + 0x24);
    if (s + 8 > size || be32(d + s) != 0xBABEFACEu)
        return;
    uint32_t B = s + 8 + be32(d + s + 4);
    if (B + 0x90 > size)
        return;
    uint32_t nmesh = be32(d + B + 0x4C), oM = be32(d + B + 0x80);
    uint32_t rec = nmesh && be32(d + B + 0x8C) - oM == 0x70 * nmesh ? 0x70 : 0x90;
    // the sectors: which meshes are each one's, and its node. A level object's sector is in its node's own space,
    // placed by the node; level geometry is in the stage's already
    uint32_t ns = be32(d + B + 0x6C), oG = be32(d + B + 0x74);
    if (ns > 8192 || B + oG + 0x60 * (uint64_t)ns > size || B + 0x90 + 0x60 * (uint64_t)ns > size)
        ns = 0;
    typedef struct {
        uint32_t first, count;
        int there;
        bool local;
        float pos[3], q[4];
        uint32_t group;
    } Sec;
    Sec * sec = ns ? calloc(ns, sizeof(Sec)) : NULL;
    if (!sec)
        ns = 0;
    for (uint32_t k = 0; k < ns; k++) {
        uint32_t so = B + 0x90 + 0x60 * k, go = B + oG + 0x60 * k;
        float ang[3];
        sec[k].first = be32(d + go + 0x48);
        sec[k].count = be32(d + go + 0x4C);
        // a level object's meshes are in its node's own space (on World Tour's disc every one is, and the sector's
        // 0x20 flag is never set), the level geometry's in the stage's
        bool object = false;
        sec[k].there = node_info(e, ne, be32(d + so + 4), sec[k].pos, ang, &object, &sec[k].group);
        if (sec[k].group == qb("None"))
            sec[k].group = 0;
        sec[k].local = object || (be32(d + so + 8) & 0x20) != 0;
        angles_quat(ang, sec[k].q);
    }
    for (uint32_t k = 0; k < nmesh; k++) {
        uint32_t mo = B + oM + rec * k;
        if (mo + rec > size)
            break;
        const Sec * in = NULL;
        for (uint32_t z = 0; z < ns && !in; z++)
            if (k >= sec[z].first && k < sec[z].first + sec[z].count)
                in = &sec[z];
        if (in && in->there == 0)
            continue;                   // not on the stage while a song plays (the encore's, a script's)
#define M(o) be32(d + mo + (rec == 0x70 ? ((o) == 0x2C ? 0x58 : (o) >= 0x78 ? (o) - 0x20 : (o) >= 0x44 ? (o) - 0x18 : (o)) : (o)))
        uint32_t fl = M(0x24), counts = M(0x5C), mat = M(0x4C), prim = M(0x84);
        if (fl & 0x80) {
#ifndef __vita__
            if (getenv("GHV_FXDUMP"))
                fprintf(stderr, "skinned mesh nv %u mat %08x\n", counts & 0xFFFF, mat);
#endif
            continue;               // skinned (moving parts): not yet
        }
        uint32_t ni = counts >> 16, nv = counts & 0xFFFF;
        uint32_t vo = B + M(0x10) + 0x20, io = B + M(0x2C) + 0x20;
#undef M
        // the vertex layout from its flags (tools/disc/wt.py decl)
        int off = 0, opos = -1, ouv = -1, ocol = -1, uvkind = 0, onrm = -1;
        bool npacked = false;
        for (uint32_t i = 0; i < ((fl >> 12) & 3) + 1; i++) {
            if (i == 0)
                opos = off;
            off += fl & 1 ? 16 : 12;
        }
        if (fl & 8) {
            onrm = off, npacked = (fl & 0x28) == 0x28;
            off += npacked ? 4 : 12;
        }
        off += 4 * (int)((fl >> 10) & 3) + 4 * (int)((fl >> 8) & 3);
        if (fl & 2)
            off += 4;
        if (fl & 4)
            off += 4;
        if (fl & 0x10)
            ocol = off, off += 4;
        if (fl & 0x4000)
            off += 4;
        for (uint32_t t = fl >> 16, i = 0; t; t >>= 2, i++) {
            uint32_t c = t & 3;
            if (!c)
                continue;
            if (i == 0 || ouv < 0) {
                if (ouv < 0)
                    ouv = off, uvkind = fl & 0x40 ? 1 : 2;
            }
            off += fl & 0x40 ? (c < 3 ? 4 : 8) : (int)(4 * c);
        }
        int stride = off;
        uint32_t tk = 0, mf = 0, mb = 0, ma = 0, mal = 0;
        for (int i = 0; i < nm; i++)
            if (mkey[i] == mat) {
                tk = mtex[i], mf = mflag[i], mb = mblend[i], ma = manim[i], mal = malpha[i];
#ifndef __vita__
                if (getenv("GHV_CROWDLOG")) {
                    const char * fxn = dbg_name(mfx[i]), * tn = dbg_name(mtex[i]);
                    if ((fxn && strstr(fxn, "rowd")) || (tn && strstr(tn, "rowd")))
                        fprintf(stderr, "crowdmat fx %s tex %s stride %d opos %d nv %u ni %u\n", fxn ? fxn : "?", tn ? tn : "?", stride, opos, nv, ni);
                }
#endif
                if (mfx[i] == qb("tex\\models\\real_crowd\\crowd_atlas0.dds") && stride == 36 && opos == 0 && vo + 36u * nv <= size &&
                    io + 2 * ni <= size) {
                    // the crowd: 4 corners a member, each with the member's pivot (its middle), colour and atlas place
                    const uint8_t * ix = d + io;
                    for (uint32_t q = 0; q + 3 < ni; q += 4) {
                        if (crowdq.n == crowdq.cap) {
                            crowdq.cap = crowdq.cap ? crowdq.cap * 2 : 1024;
                            DCrowdQuad * g = realloc(crowdq.q, (size_t)crowdq.cap * sizeof(DCrowdQuad));
                            if (!g)
                                break;
                            crowdq.q = g;
                        }
                        DCrowdQuad * c = &crowdq.q[crowdq.n];
                        float piv[3], u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f, y0 = 1e9f, y1 = -1e9f, hw = 0;
                        bool ok = true;
                        for (int k = 0; k < 4 && ok; k++) {
                            uint16_t vi = be16(ix + 2 * (q + k));
                            if (vi >= nv) {
                                ok = false;
                                break;
                            }
                            const uint8_t * b = d + vo + 36u * vi;
                            float cp[3];
                            for (int a = 0; a < 3; a++)
                                cp[a] = bef(b + 4 * a), piv[a] = bef(b + 12 + 4 * a);
                            float u = half(be16(b + 32)), v = half(be16(b + 34));
                            u0 = fminf(u0, u), u1 = fmaxf(u1, u), v0 = fminf(v0, v), v1 = fmaxf(v1, v);
                            hw = fmaxf(hw, fabsf(cp[0] - piv[0]) + fabsf(cp[2] - piv[2]));
                            float * col = cp[1] > piv[1] ? c->top : c->bot;
                            for (int a = 0; a < 3; a++)
                                col[a] = fminf(1, b[29 + a] * 2 / 255.0f);
                            y0 = fminf(y0, cp[1] - piv[1]), y1 = fmaxf(y1, cp[1] - piv[1]);
                        }
                        if (!ok || hw <= 0 || y1 <= y0)
                            continue;
                        if (in && in->local && in->there > 0) {
                            float w[3];
                            qrot(in->q, piv, w);
                            for (int a = 0; a < 3; a++)
                                piv[a] = w[a] + in->pos[a];
                        }
                        memcpy(c->p, piv, 12);
                        c->hw = hw, c->y0 = piv[1] + y0, c->y1 = piv[1] + y1;
                        float um = (u0 + u1) / 2, vm = (v0 + v1) / 2;
                        int col = (int)(um * 4), row = (int)(vm * 2);
                        col = col < 0 ? 0 : col > 3 ? 3 : col, row = row < 0 ? 0 : row > 1 ? 1 : row;
                        c->slot = row * 4 + col;
                        c->uv[0] = u0 * 4 - col, c->uv[1] = v0 * 2 - row, c->uv[2] = u1 * 4 - col, c->uv[3] = v1 * 2 - row;
                        crowdq.n++;
                    }
                }
#ifndef __vita__
                if (getenv("GHV_FXDUMP") && mfx[i] && vo + (uint32_t)stride * nv <= size) {
                    fprintf(stderr, "fx sh %08x tex %08x fl %08x stride %d nv %u ni %u prim %u local %d\n", mshader[i], mfx[i], fl,
                            stride, nv, ni, prim, in && in->local);
                    for (uint32_t q = 0; q < nv && q < 8; q++) {
                        fprintf(stderr, "  v%u:", q);
                        for (int a = 0; a < stride; a += 4)
                            fprintf(stderr, " %08x", be32(d + vo + q * (uint32_t)stride + a));
                        fprintf(stderr, "\n");
                    }
                }
#endif
            }
        // (the main menu's page: its picture is the menu itself, drawn live by the game - kept, it was a black sheet
        // over half of World Tour's logo)
        if (tk == 0xb1efb12du)
            continue;
        if (!tk || !nv || ni < 3 || opos < 0 || ouv < 0 || vo + (uint32_t)stride * nv > size || io + 2 * ni > size)
            continue;
        if (out->n == out->cap) {
            out->cap = out->cap ? out->cap * 2 : 64;
            DPart * g = realloc(out->parts, (size_t)out->cap * sizeof(DPart));
            if (!g)
                break;
            out->parts = g;
        }
        DPart * pt = &out->parts[out->n];
        memset(pt, 0, sizeof(*pt));
        pt->tex = tk;
        pt->one_sided = (mf & 0x40) != 0;
        pt->blend = (uint8_t)mb;
        pt->fx = (uint8_t)(ma >> 24), pt->acols = (uint8_t)(ma >> 16), pt->arows = (uint8_t)(ma >> 8), pt->afps = (uint8_t)ma;
        pt->alpha = (uint8_t)mal;
        // the jumbotron (guitar_movies.qb's create_jumbotron: this texture, where the zone has it, shows a live camera)
        if (tk == qb("tex\\zones\\metalfest\\jg_mf_tvscreen_d.dds"))
            pt->fx = 3;
#ifndef __vita__
        if (getenv("GHV_MATDUMP"))
            fprintf(stderr, "part tex %08x mat %08x flags %08x\n", tk, mat, mf);
#endif
        pt->vc = (int)nv;
        pt->v = malloc(nv * sizeof(DVert));
        pt->idx = malloc((size_t)ni * 3 + 12);    // (a quad list's 4 indices become 6)
        pt->vl = nl && onrm >= 0 ? calloc(nv * 3, sizeof(float)) : NULL;
        if (!pt->v || !pt->idx) {
            free(pt->v);
            free(pt->idx);
            free(pt->vl);
            continue;
        }
        float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
        for (uint32_t i = 0; i < nv; i++) {
            const uint8_t * b = d + vo + i * (uint32_t)stride;
            DVert * v = &pt->v[i];
            for (int a = 0; a < 3; a++)
                v->p[a] = bef(b + opos + 4 * a);
            if (in && in->local && in->there > 0) {
                float w[3];
                qrot(in->q, v->p, w);
                for (int a = 0; a < 3; a++)
                    v->p[a] = w[a] + in->pos[a];
            }
            if (uvkind == 1)
                v->uv[0] = half(be16(b + ouv)), v->uv[1] = half(be16(b + ouv + 2));
            else
                v->uv[0] = bef(b + ouv), v->uv[1] = bef(b + ouv + 4);
            u0 = fminf(u0, v->uv[0]), u1 = fmaxf(u1, v->uv[0]), v0 = fminf(v0, v->uv[1]), v1 = fmaxf(v1, v->uv[1]);
#ifndef __vita__
            if (getenv("GHV_MATDUMP") && tk == 0xb1efb12du)
                fprintf(stderr, "menuscreen v %u: %.3f %.3f %.3f uv %.3f %.3f\n", i, v->p[0], v->p[1], v->p[2], v->uv[0], v->uv[1]);
#endif
            if (pt->vl) {
                float n[3];
                if (npacked)
                    unpack_n(be32(b + onrm), n);
                else
                    for (int a = 0; a < 3; a++)
                        n[a] = bef(b + onrm + 4 * a);
                if (in && in->local && in->there > 0) {
                    float w[3];
                    qrot(in->q, n, w);
                    memcpy(n, w, 12);
                }
                float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (int a = 0; len > 1e-6f && a < 3; a++)
                    n[a] /= len;
                vertex_lights(lights, nl, in ? in->group : 0, v->p, n, pt->vl + i * 3);
            }
            // the vertex colour is the zone's baked light (0x80 full on the 360)
            // (one level first, for a game that reads only that; then its own red, green and blue)
            int l = 255, rgb[3] = {255, 255, 255};
            if (ocol >= 0) {
#ifndef __vita__
                {
                    static long hist[8], tot;
                    if (getenv("GHV_LIGHTHIST")) {
                        int g0 = (b[ocol + 1] + b[ocol + 2] + b[ocol + 3]) / 3;
                        hist[g0 >> 5]++;
                        if (++tot % 5000 == 0)
                            fprintf(stderr, "lighthist %ld: %ld %ld %ld %ld %ld %ld %ld %ld\n", tot, hist[0], hist[1], hist[2], hist[3],
                                    hist[4], hist[5], hist[6], hist[7]);
                    }
                }
#endif
                for (int c = 0; c < 3; c++)
                    rgb[c] = b[ocol + 1 + c] * 2 > 255 ? 255 : b[ocol + 1 + c] * 2;
                int g = (b[ocol + 1] + b[ocol + 2] + b[ocol + 3]) * 2 / 3;
                l = g > 255 ? 255 : g;
            }
            v->l[0] = (uint8_t)l;
            for (int c = 0; c < 3; c++)
                v->l[1 + c] = (uint8_t)(rgb[c] ? rgb[c] : 1);     // (never all three nought: that's "one level")
        }
        pt->wraps = u0 < -0.01f || u1 > 1.01f || v0 < -0.01f || v1 > 1.01f;
        int tc = 0;
        const uint8_t * ix = d + io;
        if (prim == 0xD) {
            for (uint32_t q = 0; q + 3 < ni; q += 4) {
                uint16_t a = be16(ix + 2 * q), bb = be16(ix + 2 * q + 2), c = be16(ix + 2 * q + 4), e = be16(ix + 2 * q + 6);
                if (a >= nv || bb >= nv || c >= nv || e >= nv)
                    continue;
                uint16_t t2[6] = {a, bb, c, a, c, e};
                memcpy(pt->idx + tc * 3, t2, 12);
                tc += 2;
            }
        } else {
            for (uint32_t q = 0; q + 2 < ni; q += 3) {
                uint16_t a = be16(ix + 2 * q), bb = be16(ix + 2 * q + 2), c = be16(ix + 2 * q + 4);
                if (a >= nv || bb >= nv || c >= nv)
                    continue;
                pt->idx[tc * 3] = a, pt->idx[tc * 3 + 1] = bb, pt->idx[tc * 3 + 2] = c;
                tc++;
            }
        }
        pt->tc = tc;
        if (tc)
            out->n++;
        else {
            free(pt->v);
            free(pt->idx);
            free(pt->vl);
        }
    }
    free(sec);
}

// the band's start waypoints in a zone's node QB: {name = z_<zone>_TRG_Waypoint_<member>_Start, pos, angles}
// a node's pos by its name's key, in the zone's node QBs (false: none)
static bool node_pos(const DEntry * e, int n, uint32_t key, float out[3])
{
    uint32_t NAME = qb("name"), POS = qb("pos"), nqb = qb(".nqb"), qbt = qb(".qb");
    for (int i = 0; i < n; i++) {
        if (e[i].type != nqb && e[i].type != qbt)
            continue;
        const uint8_t * D = e[i].data;
        for (uint32_t o = 8; o + 4 <= e[i].size; o += 4) {
            if (be32(D + o) != key || be32(D + o - 4) != NAME)
                continue;
            uint32_t q = be32(D + o - 8 + 12);
            for (int k = 0; q && q + 16 <= e[i].size && k < 64; k++) {
                uint32_t nk = be32(D + q + 4), v = be32(D + q + 8);
                if (nk == POS && v + 16 <= e[i].size) {
                    for (int a = 0; a < 3; a++)
                        out[a] = bef(D + v + 4 + 4 * a);
                    return true;
                }
                q = be32(D + q + 12);
            }
        }
    }
    return false;
}

// Star Power's lightning (Do_StarPower_TeslaFX): arcs from the player's instrument to the zone's Tesla nodes
// (z_<zone>_GFX_TRG_TeslaNode_01..10). <zone>.tsl, "x y z" a line, those near the band only (Tool's were 30 m off)
static int write_tesla(const char * path, const char * zone, const DEntry * e, int n, float marks[4][3])
{
    float mid[3] = {0, 0, 0};
    for (int r = 0; r < 4; r++)
        for (int a = 0; a < 3; a++)
            mid[a] += marks[r][a] / 4;
    FILE * f = fopen(path, "w");
    int got = 0;
    for (int i = 1; f && i <= 20; i++) {
        char nm[96];
        float p[3];
        snprintf(nm, sizeof(nm), "z_%s_GFX_TRG_TeslaNode_%02d", zone, i);
        if (!node_pos(e, n, qb(nm), p)) {
            snprintf(nm, sizeof(nm), "z_%s_GFX_TRG_TeslaNode_%d", zone, i);
            if (!node_pos(e, n, qb(nm), p))
                continue;
        }
        float dx = p[0] - mid[0], dz = p[2] - mid[2], dy = p[1] - mid[1];
        if (dx * dx + dz * dz > 25 * 25 || dy < -3 || dy > 16)
            continue;
        fprintf(f, "%.3f %.3f %.3f\n", p[0], p[1], p[2]);
        got++;
    }
    if (f)
        fclose(f);
    if (!got)
        remove(path);
    return got;
}

static bool waypoints(const DEntry * e, int n, const char * zone, float marks[4][3], float angles[4][3])
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    uint32_t NAME = qb("name"), POS = qb("pos"), ANG = qb("angles"), nqb = qb(".nqb"), qbt = qb(".qb");
    int found = 0;
    memset(angles, 0, 48);
    for (int r = 0; r < 4; r++) {
        char nm[96];
        snprintf(nm, sizeof(nm), "z_%s_TRG_Waypoint_%s_Start", zone, roles[r]);
        uint32_t key = qb(nm);
        bool got = false;
        for (int i = 0; i < n && !got; i++) {
            if (e[i].type != nqb && e[i].type != qbt)
                continue;
            const uint8_t * D = e[i].data;
            for (uint32_t o = 8; o + 4 <= e[i].size && !got; o += 4) {
                if (be32(D + o) != key || be32(D + o - 4) != NAME)
                    continue;
                uint32_t it = o - 8, q = be32(D + it + 12);
                for (int k = 0; q && q + 16 <= e[i].size && k < 64; k++) {
                    uint32_t nk = be32(D + q + 4), v = be32(D + q + 8);
                    if ((nk == POS || nk == ANG) && v + 16 <= e[i].size)
                        for (int a = 0; a < 3; a++)
                            (nk == POS ? marks : angles)[r][a] = bef(D + v + 4 + 4 * a);
                    got |= nk == POS;
                    q = be32(D + q + 12);
                }
            }
        }
        found += got;
    }
    return found == 4;
}

// a rotation as a quaternion (x, y, z, w) applied to a vector
static inline __attribute__((always_inline)) void qrot(const float q[4], const float v[3], float o[3])
{
    float tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]), tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + q[1] * tz - q[2] * ty;
    o[1] = v[1] + q[3] * ty + q[2] * tx - q[0] * tz;
    o[2] = v[2] + q[3] * tz + q[0] * ty - q[1] * tx;
}

static inline __attribute__((always_inline)) void qmul(const float a[4], const float b[4], float o[4])
{
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// World Tour's node angles (radians) as a rotation: qy(a.y) * qz(a.z) * qx(a.x)
static void angles_quat(const float a[3], float q[4])
{
    float qy[4] = {0, sinf(a[1] / 2), 0, cosf(a[1] / 2)}, qz[4] = {0, 0, sinf(a[2] / 2), cosf(a[2] / 2)};
    float qx[4] = {sinf(a[0] / 2), 0, 0, cosf(a[0] / 2)}, t[4];
    qmul(qy, qz, t);
    qmul(t, qx, q);
}

// The zone's camera shots locked to a band member ({..., params {LockTo = <member>, Pos, Quat, FOV, ...}} in its
// QBs), in the stage's axes: "<member> eye.x eye.y eye.z fwd.x fwd.y fwd.z up.x up.y up.z hfov" a line (a camera
// looks down its +z, +y up), then who it keeps framed (-1 none), their head (0) or chest (1), and where on the
// screen that lands (x right, y down, -1..1) [gd-game-04/docs/venues.md, section 3]
static int write_lightshow(const char * path, const char * zone, const DEntry * e, int ne);
static int write_cameras2(const char * path, const char * zone, const DEntry * e, int ne, float marks[4][3],
                          float angles[4][3]);

static int write_cameras(const char * path, const DEntry * e, int n, float marks[4][3], float angles[4][3])
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    uint32_t mem[4], PARAMS = qb("params"), LOCK = qb("LockTo"), POS = qb("Pos"), QUAT = qb("Quat"), FOV = qb("FOV"), qbt = qb(".qb");
    uint32_t LOOK = qb("lookat"), BONE = qb("lookatbone"), SOFF = qb("screenoffset"), HEAD = qb("Bone_Head"), NECK = qb("Bone_Neck");
    for (int r = 0; r < 4; r++)
        mem[r] = qb(roles[r]);
    FILE * f = fopen(path, "w");
    if (!f)
        return 0;
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (e[i].type != qbt)
            continue;
        const uint8_t * D = e[i].data;
        uint32_t size = e[i].size;
        for (uint32_t p = 0; p + 16 <= size; p += 4) {
            if (be32(D + p + 4) != PARAMS || ((be32(D + p) >> 8) & 0xFF) != 0x0A)
                continue;
            uint32_t v = be32(D + p + 8);
            if (v + 8 > size)
                continue;
            int who = -1, look = -1, anchor = 1;
            float P[3] = {0}, Q[3] = {0}, fov = 0, so[2] = {0, 0};
            bool has_p = false, has_q = false;
            uint32_t q = be32(D + v + 4);
            for (int k = 0; q && q + 16 <= size && k < 48; k++) {
                uint32_t nk = be32(D + q + 4), val = be32(D + q + 8);
                if (nk == LOCK)
                    for (int r = 0; r < 4; r++)
                        if (val == mem[r])
                            who = r;
                if ((nk == POS || nk == QUAT) && val + 16 <= size) {
                    for (int a = 0; a < 3; a++)
                        (nk == POS ? P : Q)[a] = bef(D + val + 4 + 4 * a);
                    has_p |= nk == POS;
                    has_q |= nk == QUAT;
                }
                if (nk == FOV)
                    fov = bef(D + q + 8);
                if (nk == LOOK)
                    for (int r = 0; r < 4; r++)
                        if (val == mem[r])
                            look = r;
                if (nk == BONE)
                    anchor = val == HEAD || val == NECK ? 0 : 1;      // (the chest otherwise: most of them)
                if (nk == SOFF && val + 12 <= size)
                    so[0] = bef(D + val + 4), so[1] = bef(D + val + 8);
                q = be32(D + q + 12);
            }
            if (who < 0 || !has_p || !has_q || fov < 2 || fov > 150)
                continue;
            float frame[4], cam[4], both[4], eye[3], fwd[3], up[3];
            angles_quat(angles[who], frame);
            float w2 = 1 - Q[0] * Q[0] - Q[1] * Q[1] - Q[2] * Q[2];
            cam[0] = Q[0], cam[1] = Q[1], cam[2] = Q[2], cam[3] = w2 > 0 ? sqrtf(w2) : 0;
            qrot(frame, P, eye);
            for (int a = 0; a < 3; a++)
                eye[a] += marks[who][a];
            qmul(frame, cam, both);
            static const float z[3] = {0, 0, 1}, y[3] = {0, 1, 0};
            qrot(both, z, fwd);
            qrot(both, y, up);
            fprintf(f, "%d %.4f %.4f %.4f %.5f %.5f %.5f %.5f %.5f %.5f %.2f %d %d %.4f %.4f\n", who, eye[0], eye[1], eye[2],
                    fwd[0], fwd[1], fwd[2], up[0], up[1], up[2], fov, look, anchor, so[0], so[1]);
            count++;
        }
    }
    fclose(f);
    return count;
}

// ------------------------------------------------------------------------------------------------- writing
typedef struct {
    uint8_t * b;
    size_t n, cap;
} DBuf;

static void buf_put(void * ctx, void * data, int size)
{
    DBuf * b = ctx;
    if (b->n + (size_t)size > b->cap) {
        size_t c = (b->n + (size_t)size) * 2;
        uint8_t * g = realloc(b->b, c);
        if (!g)
            return;
        b->b = g, b->cap = c;
    }
    memcpy(b->b + b->n, data, (size_t)size);
    b->n += (size_t)size;
}

// a test card's colour bars (World Tour's stand-in on a TV whose picture it draws live): columns the same all down the
// picture's upper half, five or more bright colours across (tools/venue3d.py's colour_bars)
static bool colour_bars(const DImg * im)
{
    if (!im->rgba || im->w < 16 || im->h < 16)
        return false;
    float mean[64][3] = {{0}}, var = 0;
    for (int x = 0; x < 64; x++) {
        float sum[3] = {0}, sq[3] = {0};
        for (int y = 6; y < 38; y++) {
            const uint8_t * px = im->rgba + ((size_t)(y * im->h / 64) * im->w + (size_t)(x * im->w / 64)) * 4;
            for (int c = 0; c < 3; c++)
                sum[c] += px[c], sq[c] += (float)px[c] * px[c];
        }
        for (int c = 0; c < 3; c++) {
            mean[x][c] = sum[c] / 32;
            float v = sq[c] / 32 - mean[x][c] * mean[x][c];
            var += sqrtf(v > 0 ? v : 0) / (64 * 3);
        }
    }
    if (var >= 12)
        return false;
    bool kind[8] = {false};
    int kinds = 0;
    for (int x = 0; x < 64; x++) {
        float mx = fmaxf(mean[x][0], fmaxf(mean[x][1], mean[x][2])), mn = fminf(mean[x][0], fminf(mean[x][1], mean[x][2]));
        if (mx - mn <= 80)
            continue;
        int k = (mean[x][0] > 128) | (mean[x][1] > 128) << 1 | (mean[x][2] > 128) << 2;
        kinds += !kind[k];
        kind[k] = true;
    }
    return kinds >= 5;
}

static bool write_zone(const char * dir, const char * zone, DParts * ps, DImg * tex, int ntex, float marks[4][3])
{
    // the TVs: their test card stands in for the picture World Tour draws on them live - the band, as the jumbotron's
    // (only small parts' pictures looked at: a screen is a few triangles, and each look decodes a picture)
    for (int t = 0; t < ntex; t++) {
        bool small = false, big = false;
        for (int i = 0; i < ps->n; i++)
            if (ps->parts[i].tex == tex[t].key && ps->parts[i].fx == 0) {
                small |= ps->parts[i].tc <= 64;
                big |= ps->parts[i].tc > 64;
            }
        if (!small || big)
            continue;
        bool had = tex[t].rgba != NULL;
        if (!tex[t].tried)
            img_decode(&tex[t]);
        bool bars = colour_bars(&tex[t]);
        if (!had) {
            free(tex[t].rgba);
            tex[t].rgba = NULL;
            tex[t].tried = false;
        }
        if (!bars)
            continue;
        plat_log("disc: %s: a TV's test card (%08x) shows the live band", zone, (unsigned)tex[t].key);
        for (int i = 0; i < ps->n; i++)
            if (ps->parts[i].tex == tex[t].key)
                ps->parts[i].fx = 3;
    }
    char path[600];
    snprintf(path, sizeof(path), "%s%s.v3d.tmp", dir, zone);
    FILE * f = fopen(path, "wb");
    if (!f)
        return false;
    int32_t np = ps->n > 1023 ? 1023 : ps->n;
    // "V3D2": the light is final. World Tour's stage is lit and the rest of the place is night (what's further from the
    // band takes less of the disc's baked light, which is the place as if every lamp were on), then its vertex lights
    // (the neon, the spots) on top at full strength
    float DIM_BASE = 0.12f, DIM_BAND = 0.22f, LAMPS = 0.55f;
#ifndef __vita__
    if (getenv("GHV_DIM"))              // tests: "base band lamps"
        sscanf(getenv("GHV_DIM"), "%f %f %f", &DIM_BASE, &DIM_BAND, &LAMPS);
#endif
    bool ok = fwrite("V3D2", 4, 1, f) == 1 && fwrite(&np, 4, 1, f) == 1 && fwrite(marks, 48, 1, f) == 1;
    float mid[3] = {0, 1.4f, 0};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c += 2)
            mid[c] += marks[r][c] / 4;
    for (int i = 0; i < np; i++) {
        DPart * p = &ps->parts[i];
        for (int k = 0; k < p->vc; k++) {
            DVert * v = &p->v[k];
            float dx = v->p[0] - mid[0], dy = v->p[1] - mid[1], dz = v->p[2] - mid[2];
            float d2 = (dx * dx + dy * dy + dz * dz) / (13.0f * 13.0f), fall = 0.28f + 0.72f / (1 + d2 * d2);
            bool rgb = v->l[1] | v->l[2] | v->l[3];
            int sum = 0;
            for (int c = 0; c < 3; c++) {
                // the disc's vertex colour is the place's paint (nine in ten of the frathouse's at 224..255), not its
                // light: World Tour's room is dim, lit by its own lamps and spots. So the colour is a dim base, a little
                // more of it on the band, and the zone's lights do the lighting
                float base = (rgb ? v->l[1 + c] : v->l[0]) * (DIM_BASE + DIM_BAND * (fall - 0.28f) / 0.72f);
                float x = base + (p->vl ? p->vl[k * 3 + c] * 255 * LAMPS : 0);
                int q = x > 255 ? 255 : x < 1 ? 1 : (int)(x + 0.5f);
                v->l[1 + c] = (uint8_t)q;
                sum += q;
            }
            v->l[0] = (uint8_t)(sum / 3);
        }
    }
    for (int i = 0; ok && i < np; i++) {
        DPart * p = &ps->parts[i];
        char name[32] = {0};
        snprintf(name, sizeof(name), "%08x", (unsigned)p->tex);
        name[16] = p->one_sided ? 1 : 0;   // (after the name's end: a build that doesn't know it draws both sides)
        name[17] = (char)p->blend;
        name[18] = (char)p->acols, name[19] = (char)p->arows, name[20] = (char)p->afps, name[21] = (char)p->fx;
        name[22] = (char)p->alpha;
        int32_t c[3] = {p->vc, p->tc, p->wraps};
        ok = fwrite(name, 32, 1, f) == 1 && fwrite(c, 12, 1, f) == 1 && fwrite(p->v, sizeof(DVert), (size_t)p->vc, f) == (size_t)p->vc &&
             fwrite(p->idx, 6, (size_t)p->tc, f) == (size_t)p->tc;
    }
    ok = fclose(f) == 0 && ok;
    // the textures the parts use, as PNGs in one pack
    DBuf blobs = {0};
    char (*names)[32] = calloc((size_t)ntex, 32);
    uint32_t * lens = calloc((size_t)ntex, 4);
    int32_t nt = 0;
    for (int t = 0; ok && names && lens && t < ntex; t++) {
        bool used = false;
        for (int i = 0; i < np && !used; i++)
            used = ps->parts[i].tex == tex[t].key;
        bool dup = false;
        for (int k = 0; k < t && !dup; k++)
            dup = tex[k].key == tex[t].key;
        if (!used || dup)
            continue;
        if (!tex[t].tried)
            img_decode(&tex[t]);
        if (!tex[t].rgba)
            continue;
        size_t before = blobs.n;
        stbi_write_png_to_func(buf_put, &blobs, tex[t].w, tex[t].h, 4, tex[t].rgba, tex[t].w * 4);
        free(tex[t].rgba);
        tex[t].rgba = NULL;
        snprintf(names[nt], 32, "%08x", (unsigned)tex[t].key);
        lens[nt++] = (uint32_t)(blobs.n - before);
    }
    char tpath[600];
    snprintf(tpath, sizeof(tpath), "%s%s.v3t.tmp", dir, zone);
    FILE * g = ok ? fopen(tpath, "wb") : NULL;
    ok = g && fwrite("V3T1", 4, 1, g) == 1 && fwrite(&nt, 4, 1, g) == 1;
    for (int i = 0; ok && i < nt; i++)
        ok = fwrite(names[i], 32, 1, g) == 1 && fwrite(&lens[i], 4, 1, g) == 1;
    if (ok && blobs.n)
        ok = fwrite(blobs.b, 1, blobs.n, g) == blobs.n;
    if (g)
        ok = fclose(g) == 0 && ok;
    free(blobs.b);
    free(names);
    free(lens);
    if (ok) {
        char fin[600];
        snprintf(fin, sizeof(fin), "%s%s.v3d", dir, zone);
        remove(fin);
        ok = rename(path, fin) == 0;
        snprintf(fin, sizeof(fin), "%s%s.v3t", dir, zone);
        remove(fin);
        ok = ok && rename(tpath, fin) == 0;
    }
    if (!ok) {
        remove(path);
        remove(tpath);
    }
    return ok;
}

// -------------------------------------------------------------------------------------------------- import
// World Tour's zones with a band on stage (z_<name>.pak.xen), under the game's own venue names
static const char * const zones[] = {"ballpark", "bayou", "castle", "cathedral", "fairgrounds", "frathouse", "goth",
                                     "harbor", "hob", "hotel", "metalfest", "military", "newyork", "recordstore",
                                     "scifi", "studio", "studio2", "tool"};


static bool venue_dir_stale;        // the copy on the card changed (dropped, imported): look again

const char * disc_venue_dir(void)
{
    // A player's own import stays in data; the same World Tour bake shipped with the game lives in assets. Either
    // one is the real thing, so a device without an ISO still gets the disc's venues and camera shots.
    // (found once, kept, as disc_band_dir's: a song's loading asked a hundred times, a file looked for on the Vita's card each time)
    static char venue_dir[512], found[512];
    static double last_miss = -100;
    if (venue_dir_stale)
        found[0] = 0, last_miss = -100, venue_dir_stale = false;
    if (found[0])
        return found;
    const double now = plat_now_us() / 1e6;
    if (now - last_miss < 5)
        return NULL;
    const char * dirs[2] = { plat_data_dir(), plat_asset_dir() };
    for (int i = 0; i < 2; i++) {
        snprintf(venue_dir, sizeof(venue_dir), "%sdisc/venue3d/", dirs[i]);
        char done[600];
        snprintf(done, sizeof(done), "%sdone.txt", venue_dir);
#ifdef __EMSCRIPTEN__
        plat_wait_asset(done);  // the page's World Tour venue pack: fetch it before looking
#endif
        FILE * f = fopen(done, "r");
        if (f) {
            fclose(f);
            memcpy(found, venue_dir, sizeof(found));
            return found;
        }
    }
    last_miss = now;
    return NULL;
}

static bool disc_band_import(Disc * d, void (*progress)(float done, const char * what));

// the importer's version: raised whenever it makes the venues or the band better, so a device that imported with an
// older build imports again from the image (kept for that) after the update
#define DISC_IMPORT_VER 28

static void import_stamp_path(char * out, size_t n)
{
    snprintf(out, n, "%sdisc/import.txt", plat_data_dir());
}


// The shipped World Tour bake is one archive in a Vita update (the installed Updater moves at most 1024 files).
// Unpack it into data/disc on first start; a fresh install already has assets/disc and skips this.
static bool disc_file_same(const char * path, uint32_t size, uint32_t crc)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return false;
    if (fseek(f, 0, SEEK_END) != 0 || ftell(f) != (long)size) {
        fclose(f);
        return false;
    }
    fseek(f, 0, SEEK_SET);
    uint32_t got = 0, c = crc32(0L, Z_NULL, 0);
    unsigned char buf[64 * 1024];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
        got += (uint32_t)r;
        c = crc32(c, buf, (uInt)r);
    }
    fclose(f);
    return got == size && c == crc;
}

static bool disc_write_file(const char * path, const uint8_t * b, uint32_t n)
{
    char p[700];
    snprintf(p, sizeof(p), "%s", path);
    for (char * c = p + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(p, 0777);
            *c = '/';
        }
    FILE * f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = fwrite(b, 1, n, f) == n;
    fclose(f);
    return ok;
}

// the import version a stamp file holds (0: none)
static int stamp_read(const char * path)
{
    FILE * f = fopen(path, "r");
    int v = 0;
    if (f) {
        if (fscanf(f, "%d", &v) != 1)
            v = 0;
        fclose(f);
    }
    return v;
}

// the import version the bake's own import.txt says (0: it has none)
static int bake_version(FILE * f)
{
    uint8_t h[12];
    int v = 0;
    if (fread(h, 1, sizeof(h), f) != sizeof(h) || memcmp(h, "GHVDISC1", 8))
        return 0;
    uint32_t count = le32(h + 8);
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        uint8_t e[14];
        char rel[401];
        if (fread(e, 1, sizeof(e), f) != sizeof(e))
            break;
        uint16_t nl = e[0] | e[1] << 8;
        uint32_t size = le32(e + 2), clen = le32(e + 10);
        if (!nl || nl > 400 || fread(rel, 1, nl, f) != nl)
            break;
        rel[nl] = 0;
        if (!strcmp(rel, "import.txt") && size < 64 && clen < 4096) {
            uint8_t comp[4096], raw[65];
            unsigned long outn = size;
            if (fread(comp, 1, clen, f) == clen && (clen == size ? (memcpy(raw, comp, size), 1) : uncompress(raw, &outn, comp, clen) == Z_OK)) {
                raw[outn] = 0;
                v = atoi((const char *)raw);
            }
            break;
        }
        if (fseek(f, (long)clen, SEEK_CUR))
            break;
    }
    return v;
}

// the Vita reads the bake in place (bakefs.c): an earlier build's unpacked copy in data/disc is the same art a second
// time (and, being looked in first, would hide a newer bake) - gone once the bake is as new. What a player's own
// import made later than the bake stays. The disc songs' list (songs.txt, songsrc/) is kept either way
static void small_drop(void);
static bool band_dir_stale;         // disc_band_dir's: the copy on the card changed (dropped, imported) - look again

static void drop_unpacked_copy(void)
{
    char sp[600];
    import_stamp_path(sp, sizeof(sp));
    int have = stamp_read(sp), bake = bakefs_version();
    // (no stamp: files copied onto the card by hand, or left by an import cut short - older than any bake, and read
    // before it, so the band and venues were an old import's under new code: kept only an import newer than the bake)
    if (!bake || have > bake)
        return;
    {
        char d[700];
        snprintf(d, sizeof(d), "%sdisc/band3d/band.txt", plat_data_dir());
        FILE * t = fopen(d, "r");
        snprintf(d, sizeof(d), "%sdisc/venue3d/done.txt", plat_data_dir());
        FILE * u = t ? NULL : fopen(d, "r");
        if (t)
            fclose(t);
        if (u)
            fclose(u);
        if (!have && !t && !u)
            return;                 // (nothing unpacked here)
    }
    static const char * const sub[] = {"band3d", "venue3d", "hw", "songshow"};
    for (size_t i = 0; i < sizeof(sub) / sizeof(sub[0]); i++) {
        char d[700];
        snprintf(d, sizeof(d), "%sdisc/%s", plat_data_dir(), sub[i]);
        dl_remove_tree(d);
    }
    remove(sp);
    band_dir_stale = venue_dir_stale = true;
    plat_log("disc: the unpacked copy (import %d) removed: the bake (import %d) is read in place", have, bake);
}

void disc_drop_unpacked(void)
{
    if (bakefs_active())
        drop_unpacked_copy();
}

// one pack's files written into data/disc (only_missing: those not already there as they are)
static bool unpack_pack(FILE * f, bool only_missing, int * done_out)
{
    int done = 0;
    uint8_t h[12];
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h, "GHVDISC1", 8);
    uint32_t count = ok ? le32(h + 8) : 0;
    if (ok && count > 4096)
        ok = false;
    for (uint32_t i = 0; ok && i < count; i++) {
        uint8_t e[14];
        if (fread(e, 1, sizeof(e), f) != sizeof(e)) { ok = false; break; }
        uint16_t nl = e[0] | e[1] << 8;
        uint32_t size = le32(e + 2), crc = le32(e + 6), clen = le32(e + 10);
        if (!nl || nl > 400 || size > (64u << 20) || clen > (64u << 20)) { ok = false; break; }
        char rel[401];
        if (fread(rel, 1, nl, f) != nl) { ok = false; break; }
        rel[nl] = 0;
        if (rel[0] == '/' || strstr(rel, "..") || strchr(rel, ':')) { ok = false; break; }
        // (which of the disc's songs are made is this device's own to say. A list of one of them was in the bake by mistake: every update wrote it over the device's, and all 87 were made again
        // from the first, for hours, behind the menus - "the permanent song importing thing" (the user). The packs that have it are out there)
        if (!strcmp(rel, "songs.txt") || !strncmp(rel, "songsrc/", 8)) {
            if (fseek(f, (long)clen, SEEK_CUR) != 0) { ok = false; break; }
            continue;
        }
        if (only_missing) {
            char dest[700];
            snprintf(dest, sizeof(dest), "%sdisc/%s", plat_data_dir(), rel);
            if (disc_file_same(dest, size, crc)) {
                if (fseek(f, (long)clen, SEEK_CUR) != 0) { ok = false; break; }
                continue;
            }
        }
        uint8_t * comp = malloc(clen), * raw = malloc(size ? size : 1);
        if (!comp || !raw || fread(comp, 1, clen, f) != clen) { ok = false; free(comp); free(raw); break; }
        unsigned long outn = size;
        int zr = Z_OK;
        if (clen == size)
            memcpy(raw, comp, size);    // stored as it is (big files that don't shrink: read in place on a Vita)
        else
            zr = uncompress(raw, &outn, comp, clen);
        free(comp);
        if (zr != Z_OK || outn != size) {
            free(raw);
            ok = false;
            break;
        }
        uint32_t got_crc = crc32(crc32(0L, Z_NULL, 0), raw, (uInt)size);
        char dest[700];
        snprintf(dest, sizeof(dest), "%sdisc/%s", plat_data_dir(), rel);
        if (!disc_file_same(dest, size, got_crc) && (!disc_write_file(dest, raw, size) || got_crc != crc)) {
            free(raw);
            ok = false;
            break;
        }
        free(raw);
        done++;
    }
    *done_out += done;
    return ok;
}

bool disc_unpack_bake(int build)
{
    if (bakefs_active()) {
        drop_unpacked_copy();
        return true;
    }
    char path[600];
    snprintf(path, sizeof(path), "%sdisc_bake.bin", plat_asset_dir());
    FILE * f = fopen(path, "rb");
    if (!f)
        return false;
    // a device's own import (or a bake unpacked before) as new as this bake, or newer: kept, not written over; only
    // what it hasn't is filled in from the bake (files added to the bake without a new importer: the menus' art),
    // looked for once a build
    bool only_missing = false;
    char fill[600];
    snprintf(fill, sizeof(fill), "%sdisc/bake_fill.txt", plat_data_dir());
    {
        char sp[600];
        import_stamp_path(sp, sizeof(sp));
        int have = stamp_read(sp), bake = bake_version(f);
        {
            char p2[600];
            snprintf(p2, sizeof(p2), "%sdisc_bake2.bin", plat_asset_dir());
            FILE * f2 = fopen(p2, "rb");
            int v2 = f2 ? bake_version(f2) : 0;
            if (f2)
                fclose(f2);
            if (v2)
                bake = v2;          // (the second pack's import.txt is the newer)
        }
        if (have && have > bake) {
            fclose(f);          // the player's own import, newer than the bake: theirs
            return true;
        }
        if (have && have == bake) {
            if (stamp_read(fill) == build) {
                fclose(f);
                return true;
            }
            // the bake's art changed without a new import version (2026-12-02: the band's files; phones kept the
            // old ones and the new code posed them: members upside down, guitars held wrong): every file not the
            // bake's is written again, once a build
            only_missing = true;
        }
        fseek(f, 0, SEEK_SET);
    }
    int done = 0;
    bool ok = unpack_pack(f, only_missing, &done);
    fclose(f);
    // and the second pack (what was added or changed since the first was made: written over the first's)
    snprintf(path, sizeof(path), "%sdisc_bake2.bin", plat_asset_dir());
    FILE * f2 = ok ? fopen(path, "rb") : NULL;
    if (f2) {
        ok = unpack_pack(f2, only_missing, &done);
        fclose(f2);
    }
    if (ok)
        plat_log("disc: %d baked World Tour files unpacked from the update%s", done, only_missing ? " (the ones missing or out of date)" : "");
    if (ok && only_missing) {
        FILE * g = fopen(fill, "w");
        if (g) {
            fprintf(g, "%d\n", build);
            fclose(g);
        }
    }
    return ok;
}

bool disc_import_current(void)
{
#ifndef __vita__
    if (getenv("GHV_IMPORTNOW"))
        return false;           // tests: the importer, whatever's here
#endif
    // The shipped bake counts as current: no ISO is needed on a device that got the baked release.
    const char * dirs[2] = { plat_data_dir(), plat_asset_dir() };
    for (int i = 0; i < 2; i++) {
        char p[600];
        snprintf(p, sizeof(p), "%sdisc/import.txt", dirs[i]);
        FILE * f = fopen(p, "r");
        int v = 0;
        if (f) {
            if (fscanf(f, "%d", &v) != 1)
                v = 0;
            fclose(f);
        }
        if (v >= DISC_IMPORT_VER) {
            // and what it made is all there (an import cut short, or two at once, left the stamp without the band's
            // list or the venues' models: the old band and flat stages came back with nothing said)
            static const char * const need[] = {"disc/band3d/band.txt", "disc/venue3d/done.txt", "disc/venue3d/frathouse.v3d",
                                                "disc/venue3d/scifi.v3d"};
            bool whole = true;
            for (size_t k = 0; whole && k < sizeof(need) / sizeof(need[0]); k++) {
                snprintf(p, sizeof(p), "%s%s", dirs[i], need[k]);
                FILE * g = fopen(p, "rb");
                whole = g != NULL;
                if (g)
                    fclose(g);
            }
            if (whole)
                return true;
            plat_log("disc: the import in %s isn't whole (%s missing): importing again", dirs[i], p);
        }
    }
    return false;
}

// one of World Tour's zones (z_<zone>.pak): its model, cameras, crowd and lightshow into dir
static bool import_zone(Disc * dp, const char * dir, const char * zone)
{
    char path[160];
    snprintf(path, sizeof(path), "DATA/COMPRESSED/ZONES/z_%s.pak.xen", zone);
    uint32_t csize = 0, size = 0;
    uint8_t * pak = disc_unpacked(dp, path, &size);
    (void)csize;
    if (!pak) {
        plat_log("disc: no %s", path);
        return false;
    }
    enum { MAXE = 4096, MAXT = 2048 };
    DEntry * e = malloc(MAXE * sizeof(DEntry));
    DImg * tex = malloc(MAXT * sizeof(DImg));
    int ne = e ? pak_entries(pak, size, e, MAXE) : 0, nt = 0;
    uint32_t ttex = qb(".tex"), tscn = qb(".scn");
    for (int i = 0; tex && i < ne; i++)
        if (e[i].type == ttex)
            nt += tex_dict(e[i].data, e[i].size, tex + nt, MAXT - nt);
    DParts ps = {0};
    crowdq.n = 0;
    for (int i = 0; tex && i < ne; i++)
        if (e[i].type == tscn)
            scene_parts(e[i].data, e[i].size, tex, nt, &ps, e, ne);
    float marks[4][3], angles[4][3];
    bool ok = ps.n > 0 && waypoints(e, ne, zone, marks, angles) && write_zone(dir, zone, &ps, tex, nt, marks);
    if (ok) {
        char cpath[600];
        snprintf(cpath, sizeof(cpath), "%s%s.cam", dir, zone);
        plat_log("disc: %s: %d camera shots", zone, write_cameras(cpath, e, ne, marks, angles));
        snprintf(cpath, sizeof(cpath), "%s%s.cam2", dir, zone);
        plat_log("disc: %s: %d World Tour shots", zone, write_cameras2(cpath, zone, e, ne, marks, angles));
        snprintf(cpath, sizeof(cpath), "%s%s.tsl", dir, zone);
        plat_log("disc: %s: %d Tesla nodes", zone, write_tesla(cpath, zone, e, ne, marks));
        snprintf(cpath, sizeof(cpath), "%s%s.crq", dir, zone);
        FILE * cf = crowdq.n ? fopen(cpath, "w") : NULL;
        for (int i = 0; cf && i < crowdq.n; i++) {
            const DCrowdQuad * c = &crowdq.q[i];
            fprintf(cf, "%.3f %.3f %.3f %.3f %.3f %.3f %d %.3f %.3f %.3f %.3f %.2f %.2f %.2f %.2f %.2f %.2f\n", c->p[0], c->p[1],
                    c->p[2], c->hw, c->y0, c->y1, c->slot, c->uv[0], c->uv[1], c->uv[2], c->uv[3], c->top[0], c->top[1], c->top[2],
                    c->bot[0], c->bot[1], c->bot[2]);
        }
        if (cf)
            fclose(cf);
        else
            remove(cpath);
        plat_log("disc: %s: %d in the crowd", zone, crowdq.n);
        snprintf(cpath, sizeof(cpath), "%s%s.lsh", dir, zone);
        plat_log("disc: %s: %d lightshow snapshots", zone, write_lightshow(cpath, zone, e, ne));
    }
    int tris = 0;
    for (int i = 0; i < ps.n; i++) {
        tris += ps.parts[i].tc;
        free(ps.parts[i].v);
        free(ps.parts[i].idx);
        free(ps.parts[i].vl);
    }
    free(ps.parts);
    for (int i = 0; tex && i < nt; i++)
        free(tex[i].rgba);
    free(tex);
    free(e);
    free(pak);
    plat_log("disc: %s %s (%d parts, %d triangles)", zone, ok ? "imported" : "not imported", ps.n, tris);
    return ok;
}

bool disc_import(const char * iso, void (*progress)(float done, const char * what))
{
    Disc d;
    if (!disc_open(&d, iso)) {
        plat_log("disc: %s isn't an Xbox 360 disc image", iso);
        disc_close(&d);
        return false;
    }
    char dir[512];
    snprintf(dir, sizeof(dir), "%sdisc/venue3d/", plat_data_dir());
    dl_mkdirs(dir);
    int nz = (int)(sizeof(zones) / sizeof(zones[0])), made = 0;
    for (int z = 0; z < nz; z++) {
        char what[96];
        snprintf(what, sizeof(what), "IMPORTING WORLD TOUR VENUES  %d / %d", z + 1, nz);
        if (progress)
            progress((float)z / (float)nz, what);
#ifndef __vita__
        if (getenv("GHV_DISC_ZONES") && !strstr(getenv("GHV_DISC_ZONES"), zones[z]))
            continue;                   // tests (test/tools/disc_main.c): only these zones
#endif
        made += import_zone(&d, dir, zones[z]);
    }
    // and the band (World Tour's rockers, their instruments, their loops)
    bool band = getenv("GHV_DISC_NOBAND") ? false : disc_band_import(&d, progress);
    band_dir_stale = true;
    small_drop();
    disc_close(&d);
    if (made) {
        char done[600];
        snprintf(done, sizeof(done), "%sdone.txt", dir);
        FILE * f = fopen(done, "w");
        if (f) {
            fprintf(f, "%d\n", made);
            fclose(f);
        }
        venue_dir_stale = true;
    }
    if (made == nz && band) {
        char p[600];
        import_stamp_path(p, sizeof(p));
        FILE * f = fopen(p, "w");
        if (f) {
            fprintf(f, "%d\n", DISC_IMPORT_VER);
            fclose(f);
        }
    }
    if (progress)
        progress(1, "WORLD TOUR IMPORTED");
    return made == nz && band;
}

// ------------------------------------------------------------------------------------------------- the menus' art
// World Tour's own menu pieces (its ui_shared pack: leather panels, the red banner, the stitched card), each a lone
// .img in the pack, found by its name's key, written as disc/ui/<name>.png for the menus (res.c draws them when they're
// there, the game's own look when not). Quick: one pack, five pictures. Its own stamp, so it doesn't ask for the whole
// import again.
#define DISC_UI_VER 7
static const struct { const char * pak; uint32_t key; const char * name; } ui_art[] = {
    {"ui_shared", 0xdb44b36cu, "panel"},        // the leather panel with the emblem: behind a menu's list
    {"ui_shared", 0x99146b8au, "banner"},       // the red leather banner: the chosen item
    {"ui_shared", 0x52e415d2u, "card"},         // the stitched card with the flames: the player's
    {"ui_shared", 0x0fc0bbdfu, "bar"},          // the riveted strip: the buttons' bar
    {"ui_shared", 0xb8ac6105u, "box"},          // the glowing leather patch: a box of text
    {"setlist", 0x4ea1cda7u, "setlist_panel"},  // the setlist's stitched black panel, the crest on top: behind the songs
    {"setlist", 0x4a2f548au, "setlist_strip"},  // the setlist's red-over-white strip: the chosen song (title on red)
};

// each venue's own poster (band_mode's gig posters, matched to the zones by their art), written as disc/ui/poster_<zone>.png:
// the song's card shows the poster of where it's played, as World Tour's loading screen does
static const struct { uint32_t key; const char * zone; } ui_posters[] = {
    {0x43a63391u, "hob"},         {0xdaaf622bu, "frathouse"}, {0xada852bdu, "harbor"},    {0x33ccc71eu, "cathedral"},
    {0x44cbf788u, "bayou"},       {0xddc2a632u, "recordstore"}, {0xaac596a4u, "goth"},    {0x3a7a8b35u, "fairgrounds"},
    {0x4d7dbba3u, "military"},    {0x2dba3246u, "castle"},    {0x5abd02d0u, "ballpark"},  {0xc3b4536au, "metalfest"},
    {0xb4b363fcu, "newyork"},     {0x2ad7f65fu, "tool"},      {0x5dd0c6c9u, "hotel"},     {0xc4d99773u, "studio"},
    {0xc4d99773u, "studio2"},     {0xb3dea7e5u, "scifi"},
};

// World Tour's fonts (ui_shared's .fnt): its menu words (text_a6), the chosen one's fire (text_a6_fire), its body text
// (text_a8), written as the game's own font files (font.c's VFN1) beside the pictures. A .fnt: at 0x10 the line's height
// (float), at 0x16 the glyphs' count, from 0x18 a glyph number for every code point (u16), at 0x200a4 where its sheet's
// D3D header is (the pixels 0x1000 on), from 0x200a8 each glyph's u0 v0 u1 v1, width, height, how far its foot is under
// the line, -, its extra advance (floats, big-endian)
static const struct { uint32_t key; const char * name; float squeeze; } ui_fonts[] = {
    {0xb18b3a27u, "wt_text", 0.8f},             // (World Tour's menu face is wide: squeezed to the width the screens
    {0x3f100e80u, "wt_fire", 0.8f},             // were laid out for, as its own fit_text_in_rectangle does)
    {0x56331720u, "wt_body", 1.0f},
};

static bool wt_font_write(const uint8_t * d, uint32_t size, const char * dir, const char * name, float squeeze)
{
    if (size < 0x200a8 + 36)
        return false;
    int ng = (int)(d[0x16] << 8 | d[0x17]);
    uint32_t toff = be32(d + 0x200a4);
    float line = bef(d + 0x10);
    if (ng <= 0 || ng > 4096 || 0x200a8 + (uint32_t)ng * 36 > size || toff + 0x1000 > size || line < 8 || line > 400)
        return false;
    DImg im;
    memset(&im, 0, sizeof(im));
    im.dict = d;
    im.dict_size = size;
    im.max = 1024;
    if (!img_decode_at(&im, toff + 0x28, toff + 0x1000) || !im.rgba)
        return false;
    // the sheet on a power-of-two canvas (the Vita's textures), the glyphs where they were
    int pw = 1, ph = 1;
    while (pw < im.w)
        pw <<= 1;
    while (ph < im.h)
        ph <<= 1;
    uint8_t * pot = calloc((size_t)pw * ph, 4);
    if (!pot) {
        free(im.rgba);
        return false;
    }
    for (int y = 0; y < im.h; y++)
        memcpy(pot + (size_t)y * pw * 4, im.rgba + (size_t)y * im.w * 4, (size_t)im.w * 4);
    // the glyphs' own white is kept (the fire face its colours): the game tints it as it does its own
    char p[600];
    snprintf(p, sizeof(p), "%s%s.png", dir, name);
    bool ok = stbi_write_png(p, pw, ph, 4, pot, pw * 4) != 0;
    free(pot);
    int sw = im.w, sh = im.h;
    free(im.rgba);
    if (!ok)
        return false;
    // the glyphs, by code point (font.c looks them up in order); 0 is World Tour's "none" but for the space
    typedef struct {
        uint32_t cp;
        uint16_t x, y, w, h;
        int16_t ox, oy;
        uint16_t adv4, pad;
    } VGlyph;
    VGlyph * g = malloc(65536 * sizeof(VGlyph));
    if (!g)
        return false;
    int n = 0, base = (int)(line * 0.8f + 0.5f);
    for (uint32_t cp = 32; cp < 65536; cp++) {
        int k = (int)(d[0x18 + cp * 2] << 8 | d[0x18 + cp * 2 + 1]);
        if ((k == 0 && cp != ' ') || k >= ng)
            continue;
        const uint8_t * r = d + 0x200a8 + (uint32_t)k * 36;
        float u0 = bef(r), v0 = bef(r + 4), w = bef(r + 16), h = bef(r + 20), foot = bef(r + 24), extra = bef(r + 32);
        VGlyph * o = &g[n++];
        memset(o, 0, sizeof(*o));
        o->cp = cp;
        if (cp == ' ') {
            o->adv4 = (uint16_t)(line * 0.28f * 4);     // (its space: a little over a quarter of the line)
            continue;
        }
        o->x = (uint16_t)(u0 * sw + 0.5f);
        o->y = (uint16_t)(v0 * sh + 0.5f);
        o->w = (uint16_t)(w + 0.5f);
        o->h = (uint16_t)(h + 0.5f);
        o->ox = 0;
        o->oy = (int16_t)(base + foot - h);
        float adv = w + extra;
        o->adv4 = (uint16_t)(adv > 0 ? adv * 4 : 0);
    }
    snprintf(p, sizeof(p), "%s%s.fnt", dir, name);
    FILE * f = fopen(p, "wb");
    ok = f != NULL;
    if (f) {
        // VFN1: size, line, ascent, the squeeze (thousandths; 0 none), the count, the glyphs
        uint16_t hd[4] = {(uint16_t)line, (uint16_t)line, (uint16_t)base, (uint16_t)(squeeze * 1000)};
        uint32_t cnt = (uint32_t)n;
        ok = fwrite("VFN1", 1, 4, f) == 4 && fwrite(hd, 2, 4, f) == 4 && fwrite(&cnt, 4, 1, f) == 1 &&
             fwrite(g, sizeof(VGlyph), (size_t)n, f) == (size_t)n;
        ok = fclose(f) == 0 && ok;
    }
    free(g);
    return ok && n > 0;
}

// one of World Tour's sounds (a RIFF of raw XMA packets with an XMA2 chunk: big-endian rate at +12, samples at +32,
// the first stream's channels at +40) as a 16-bit WAV
typedef struct {
    FILE * f;
    uint32_t frames;
} WavOut;

static void wav_sink(void * ctx, const float * const * ch, int nch, int n)
{
    WavOut * w = ctx;
    for (int i = 0; i < n; i++)
        for (int c = 0; c < 2; c++) {
            float v = ch[c < nch ? c : 0][i] * 32768.0f;
            int16_t s = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            fwrite(&s, 2, 1, w->f);
        }
    w->frames += (uint32_t)n;
}

static bool xma_wav(const uint8_t * d, uint32_t size, const char * path)
{
    const uint8_t * data = NULL, * fmt = NULL;
    uint32_t dsize = 0;
    for (uint32_t o = 12; size >= 12 && memcmp(d, "RIFF", 4) == 0 && o + 8 <= size;) {
        uint32_t n = le32(d + o + 4);
        if (n > size - o - 8)
            n = size - o - 8;
        if (!memcmp(d + o, "data", 4))
            data = d + o + 8, dsize = n;
        else if (!memcmp(d + o, "XMA2", 4) && n >= 44)
            fmt = d + o + 8;
        o += 8 + ((n + 1) & ~1u);
    }
    if (!data || !fmt)
        return false;
    int rate = (int)be32(fmt + 12), ch = fmt[40];
    int64_t total = be32(fmt + 32);
    if (rate < 8000 || rate > 96000 || ch < 1 || ch > 2)
        return false;
    WavOut w = {fopen(path, "wb"), 0};
    if (!w.f)
        return false;
    uint8_t hdr[44] = {0};
    fwrite(hdr, 44, 1, w.f);
    Xma * x = xma_open(ch, rate, wav_sink, &w);
    if (x) {
        xma_feed(x, data, (int)dsize);
        xma_finish(x, total);
        xma_close(x);
    }
    uint32_t bytes = w.frames * 4;
    memcpy(hdr, "RIFF", 4);
    uint32_t v = 36 + bytes;
    memcpy(hdr + 4, &v, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    v = 16;
    memcpy(hdr + 16, &v, 4);
    const uint16_t pcm = 1, two = 2, four = 4, bits = 16;
    memcpy(hdr + 20, &pcm, 2);
    memcpy(hdr + 22, &two, 2);
    v = (uint32_t)rate;
    memcpy(hdr + 24, &v, 4);
    v = (uint32_t)rate * 4;
    memcpy(hdr + 28, &v, 4);
    memcpy(hdr + 32, &four, 2);
    memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &bytes, 4);
    fseek(w.f, 0, SEEK_SET);
    fwrite(hdr, 44, 1, w.f);
    fclose(w.f);
    return w.frames > 0;
}

bool disc_ui_import(const char * iso)
{
    char dir[512], p[600];
    snprintf(dir, sizeof(dir), "%sdisc/ui/", plat_data_dir());
    snprintf(p, sizeof(p), "%sdone.txt", dir);
    FILE * f = fopen(p, "r");
    int v = 0;
    if (f) {
        if (fscanf(f, "%d", &v) != 1)
            v = 0;
        fclose(f);
    }
    if (v >= DISC_UI_VER)
        return true;
    Disc d;
    if (!disc_open(&d, iso)) {
        disc_close(&d);
        return false;
    }
    dl_mkdirs(dir);
    int n = (int)(sizeof(ui_art) / sizeof(ui_art[0])), made = 0;
    const char * open_pak = NULL;
    uint8_t * pak = NULL;
    uint32_t size = 0;
    enum { MAXE = 1024 };
    DEntry * e = malloc(MAXE * sizeof(DEntry));
    int ne = 0;
    for (int i = 0; e && i < n; i++) {
        if (!open_pak || strcmp(open_pak, ui_art[i].pak)) {
            free(pak);
            snprintf(p, sizeof(p), "DATA/COMPRESSED/PAK/%s.pak.xen", ui_art[i].pak);
            pak = disc_unpacked(&d, p, &size);
            open_pak = ui_art[i].pak;
            ne = pak ? pak_entries(pak, size, e, MAXE) : 0;
        }
        uint32_t timg = qb(".img");
        for (int k = 0; k < ne; k++) {
            if (e[k].type != timg || e[k].full != ui_art[i].key || e[k].size < 0x1000)
                continue;
            DImg im;
            memset(&im, 0, sizeof(im));
            im.dict = e[k].data;
            im.dict_size = e[k].size;
            im.pos = 0;
            im.rel = 0x1000;
            im.max = 512;
            if (img_decode(&im)) {
                snprintf(p, sizeof(p), "%s%s.png", dir, ui_art[i].name);
                made += stbi_write_png(p, im.w, im.h, 4, im.rgba, im.w * 4) != 0;
            }
            free(im.rgba);
            break;
        }
    }
    // the venues' posters: the big ones (512 px) on the board room's walls where the venue has one (z_board_room's
    // <name>_Poster, named in dbg.pak), else band_mode's small ones (128 px, all of them)
    static const char * const big[][2] = {
        {"frathouse", "Frat_Poster"}, {"harbor", "Hongkong_Poster"}, {"bayou", "Bayou_Poster"}, {"goth", "Goth_Poster"},
        {"castle", "Castle_Poster"}, {"metalfest", "Ozzfest_Poster"}, {"newyork", "Times_Poster"},
        {"tool", "Tool_Poster"}, {"hotel", "Tiki_Poster"}, {"studio", "Studio_01_Poster"},
        {"studio2", "Studio_01_Poster"}, {"scifi", "Voltage_Poster"},
    };
    int posters = 0, np = (int)(sizeof(ui_posters) / sizeof(ui_posters[0]));
    bool got[sizeof(ui_posters) / sizeof(ui_posters[0])] = {false};
    {
        free(pak);
        pak = e ? disc_unpacked(&d, "DATA/COMPRESSED/ZONES/z_board_room.pak.xen", &size) : NULL;
        open_pak = "z_board_room";
        ne = pak ? pak_entries(pak, size, e, MAXE) : 0;
        for (int i = 0; i < np; i++)
            for (size_t b = 0; b < sizeof(big) / sizeof(big[0]); b++) {
                if (strcmp(big[b][0], ui_posters[i].zone))
                    continue;
                for (int k = 0; k < ne && !got[i]; k++) {
                    if (e[k].type != qb(".img") || e[k].full != qb(big[b][1]) || e[k].size < 0x1000)
                        continue;
                    DImg im;
                    memset(&im, 0, sizeof(im));
                    im.dict = e[k].data;
                    im.dict_size = e[k].size;
                    im.rel = 0x1000;
                    im.max = 256;
                    if (img_decode(&im)) {
                        snprintf(p, sizeof(p), "%sposter_%s.png", dir, ui_posters[i].zone);
                        got[i] = stbi_write_png(p, im.w, im.h, 4, im.rgba, im.w * 4) != 0;
                    }
                    free(im.rgba);
                }
            }
        for (int i = 0; i < np; i++)
            posters += got[i];
    }
    {
        free(pak);
        pak = disc_unpacked(&d, "DATA/COMPRESSED/PAK/band_mode.pak.xen", &size);
        open_pak = "band_mode";
        ne = pak && e ? pak_entries(pak, size, e, MAXE) : 0;
        for (int i = 0; i < np; i++)
            for (int k = 0; k < ne && !got[i]; k++) {
                if (e[k].type != qb(".img") || e[k].full != ui_posters[i].key || e[k].size < 0x1000)
                    continue;
                DImg im;
                memset(&im, 0, sizeof(im));
                im.dict = e[k].data;
                im.dict_size = e[k].size;
                im.rel = 0x1000;
                im.max = 256;
                if (img_decode(&im)) {
                    snprintf(p, sizeof(p), "%sposter_%s.png", dir, ui_posters[i].zone);
                    posters += stbi_write_png(p, im.w, im.h, 4, im.rgba, im.w * 4) != 0;
                }
                free(im.rgba);
                break;
            }
    }
    // the main menu's stage: World Tour's soundcheck set (its giant logo, speakers and sneaker), seen through its
    // ui_mainmenu_camera, which the zone's own camera list carries (menu_cameras.qb)
    char vdir[512];
    snprintf(vdir, sizeof(vdir), "%sdisc/venue3d/", plat_data_dir());
    dl_mkdirs(vdir);
    bool stage = import_zone(&d, vdir, "soundcheck");
    // and its fonts (ui_shared, the last pack opened above)
    int fonts = 0, nf = (int)(sizeof(ui_fonts) / sizeof(ui_fonts[0]));
    if (!open_pak || strcmp(open_pak, "ui_shared")) {
        free(pak);
        pak = disc_unpacked(&d, "DATA/COMPRESSED/PAK/ui_shared.pak.xen", &size);
        ne = pak && e ? pak_entries(pak, size, e, MAXE) : 0;
    }
    for (int i = 0; i < nf; i++)
        for (int k = 0; k < ne; k++)
            if (e[k].type == qb(".fnt") && e[k].full == ui_fonts[i].key) {
                fonts += wt_font_write(e[k].data, e[k].size, dir, ui_fonts[i].name, ui_fonts[i].squeeze);
                break;
            }
    free(pak);
    // the crowd clapping along through Star Power (global_sfx's Crowd_Group_Clap_01..06, played on every beat)
    int claps = 0;
    pak = e ? disc_unpacked(&d, "DATA/COMPRESSED/ZONES/global_sfx.pak.xen", &size) : NULL;
    ne = pak ? pak_entries(pak, size, e, MAXE) : 0;
    for (int i = 1; i <= 6; i++) {
        char name[32];
        snprintf(name, sizeof(name), "Crowd_Group_Clap_%02d", i);
        for (int k = 0; k < ne; k++)
            if (e[k].full == qb(name)) {
                snprintf(p, sizeof(p), "%sclap_%d.wav", dir, i);
                claps += xma_wav(e[k].data, e[k].size, p);
                break;
            }
    }
    free(pak);
    free(e);
    disc_close(&d);
    plat_log("disc: %d of %d menu pictures, %d of %d venue posters, %d of %d fonts, %d claps, the menu's stage %s", made, n, posters,
             np, fonts, nf, claps, stage ? "made" : "not made");
    if (made == n && fonts == nf && stage && claps == 6) {
        snprintf(p, sizeof(p), "%sdone.txt", dir);
        f = fopen(p, "w");
        if (f) {
            fprintf(f, "%d\n", DISC_UI_VER);
            fclose(f);
        }
    }
    return made == n && fonts == nf && stage;
}

// ------------------------------------------------------------------------------------------------- finding
// an Xbox 360 image with World Tour's zones on it (its studio's)
static bool looks_like(const char * path)
{
    Disc d;
    bool ok = disc_open(&d, path);
    uint32_t sec = d.root, sz = d.root_size;
    bool is_dir = true;
    static const char * const steps[] = {"DATA", "COMPRESSED", "ZONES", "z_studio.pak.xen"};
    for (int i = 0; ok && i < 4; i++)
        ok = is_dir && dir_find(&d, sec, sz, steps[i], &sec, &sz, &is_dir);
    ok = ok && !is_dir && sz > 0;
    disc_close(&d);
    return ok;
}

bool disc_find(char * path, int size)
{
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    if (getenv("GHV_NODISCFIND"))       // tests: no disc image looked for (its songs' import ran under every test)
        return false;
#endif
#ifdef __EMSCRIPTEN__
    (void)path;
    (void)size;
    return false;
#else
    char dirs[6][400];
    int nd = 0;
#ifdef __vita__
    snprintf(dirs[nd++], 400, "ux0:");
    snprintf(dirs[nd++], 400, "ux0:data");
#elif defined(__ANDROID__)
    snprintf(dirs[nd++], 400, "/sdcard/Download");
    snprintf(dirs[nd++], 400, "/storage/emulated/0/Download");
#else
    const char * home = getenv("USERPROFILE") ? getenv("USERPROFILE") : getenv("HOME");
    if (home)
        snprintf(dirs[nd++], 400, "%s/Downloads", home);
    if (getenv("GHV_DISC_DIR"))
        snprintf(dirs[nd++], 400, "%s", getenv("GHV_DISC_DIR"));
#endif
    snprintf(dirs[nd++], 400, "%s", plat_data_dir());
    for (int i = 0; i < nd; i++) {
        DIR * dd = opendir(dirs[i]);
        if (!dd)
            continue;
        struct dirent * e;
        while ((e = readdir(dd))) {
            size_t n = strlen(e->d_name);
            if (n < 5 || (strcasecmp(e->d_name + n - 4, ".iso") != 0))
                continue;
            const char * sep = dirs[i][strlen(dirs[i]) - 1] == '/' || dirs[i][strlen(dirs[i]) - 1] == ':' ? "" : "/";
            snprintf(path, (size_t)size, "%s%s%s", dirs[i], sep, e->d_name);
            if (looks_like(path)) {
                closedir(dd);
                return true;
            }
        }
        closedir(dd);
    }
#if !defined(__vita__) && !defined(__ANDROID__)
    // a PC: an image a folder further in too (~/ghwt-disc/GHWT360.iso, ~/Downloads/GHWT/...): the user's lay in its own
    // folder in their home, never found, and World Tour's songs never came in
    const char * h2 = getenv("USERPROFILE") ? getenv("USERPROFILE") : getenv("HOME");
    char roots[2][400];
    int nr = 0;
    if (h2) {
        snprintf(roots[nr++], 400, "%s", h2);
        snprintf(roots[nr++], 400, "%s/Downloads", h2);
    }
    for (int i = 0; i < nr; i++) {
        DIR * dd = opendir(roots[i]);
        if (!dd)
            continue;
        struct dirent * e;
        while ((e = readdir(dd))) {
            if (e->d_name[0] == '.')
                continue;           // (hidden folders: caches, other programs' own)
            char sub[600];
            snprintf(sub, sizeof(sub), "%s/%s", roots[i], e->d_name);
            DIR * d2 = opendir(sub);
            if (!d2)
                continue;
            struct dirent * f;
            while ((f = readdir(d2))) {
                size_t n = strlen(f->d_name);
                if (n < 5 || strcasecmp(f->d_name + n - 4, ".iso") != 0)
                    continue;
                snprintf(path, (size_t)size, "%s/%s", sub, f->d_name);
                if (looks_like(path)) {
                    closedir(d2);
                    closedir(dd);
                    return true;
                }
            }
            closedir(d2);
        }
        closedir(dd);
    }
#endif
    return false;
#endif
}

int disc_cameras(const char * zone, DiscCam * out, int max)
{
    const char * dir = disc_venue_dir();
    if (!dir)
        return 0;
    char path[600];
    snprintf(path, sizeof(path), "%s%s.cam", dir, zone);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);      // its camera track is in the venue's pack
#endif
    FILE * f = fopen(path, "r");
    if (!f)
        return 0;
    int n = 0;
    DiscCam c;
    char line[256];
    while (n < max && fgets(line, sizeof(line), f)) {
        c.lookat = -1, c.anchor = 1, c.sox = c.soy = 0;
        int got = sscanf(line, "%d %f %f %f %f %f %f %f %f %f %f %d %d %f %f", &c.who, &c.eye[0], &c.eye[1], &c.eye[2],
                         &c.fwd[0], &c.fwd[1], &c.fwd[2], &c.up[0], &c.up[1], &c.up[2], &c.hfov, &c.lookat, &c.anchor, &c.sox, &c.soy);
        if (got >= 11 && c.who >= 0 && c.who < 4 && c.lookat < 4)
            out[n++] = c;
    }
    fclose(f);
    return n;
}

// ---- the small files a song's start asks for over and over (a rocker's rig, the lists of songs and moments): each read once, whole, and kept. An open is hundredths of a second on a slow
// card, and one start opened the same eleven of them ninety times and read them in twenty-four thousand pieces
typedef struct {
    char path[400];
    uint8_t * d;                // (a 0 after its last byte)
    size_t n;
    unsigned used;
    int held;
} SmallFile;
typedef struct { SmallFile * f; size_t at; } Small;
static SmallFile small_files[20];
static Small small_hands[8];
static unsigned small_clock;

static SmallFile * small_find(const char * path)
{
    SmallFile * o = NULL;
    for (size_t i = 0; i < sizeof(small_files) / sizeof(small_files[0]); i++) {
        SmallFile * f = &small_files[i];
        if (f->d && !strcmp(f->path, path)) {
            f->used = ++small_clock;
            return f;
        }
        if (!f->held && (!o || !f->d || (o->d && f->used < o->used)))
            o = f;
    }
    if (!o || strlen(path) >= sizeof(o->path))
        return NULL;
    FILE * f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t * d = n > 0 && n < 400000 ? malloc((size_t)n + 1) : NULL;
    const bool ok = d && fread(d, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        free(d);
        return NULL;
    }
    d[n] = 0;
    free(o->d);
    snprintf(o->path, sizeof(o->path), "%s", path);
    o->d = d, o->n = (size_t)n, o->used = ++small_clock;
    return o;
}

const uint8_t * disc_small(const char * path, size_t * n)
{
    const SmallFile * f = small_find(path);
    *n = f ? f->n : 0;
    return f ? f->d : NULL;
}

// (they're written again: an import)
static void moments_drop(void);

static void small_drop(void)
{
    moments_drop();
    made_forget();
    for (size_t i = 0; i < sizeof(small_files) / sizeof(small_files[0]); i++)
        if (!small_files[i].held)
            free(small_files[i].d), small_files[i].d = NULL, small_files[i].path[0] = 0;
}

static Small * small_open(const char * path)
{
    for (size_t i = 0; i < sizeof(small_hands) / sizeof(small_hands[0]); i++)
        if (!small_hands[i].f) {
            SmallFile * f = small_find(path);
            if (!f)
                return NULL;
            f->held++;
            small_hands[i] = (Small){f, 0};
            return &small_hands[i];
        }
    return NULL;
}

static void small_close(Small * s)
{
    s->f->held--;
    s->f = NULL;
}

// (as fgets and fread have them)
static char * small_gets(char * out, int size, Small * s)
{
    int k = 0;
    while (k + 1 < size && s->at < s->f->n) {
        const char c = (char)s->f->d[s->at++];
        out[k++] = c;
        if (c == '\n')
            break;
    }
    out[k] = 0;
    return k ? out : NULL;
}

static size_t small_read(void * out, size_t size, size_t n, Small * s)
{
    const size_t left = s->f->n - s->at, take = size ? (left / size < n ? left / size : n) : 0;
    memcpy(out, s->f->d + s->at, take * size);
    s->at += take * size;
    return take;
}

#include "disc_band.inc"
#include "disc_crowd.inc"
#include "disc_songs.inc"
