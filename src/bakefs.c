// The World Tour bake read in place: <assets>/disc/<file> served straight out of <assets>/disc_bake.bin, with nothing
// unpacked. On the Vita the bake was unpacked into ux0:data/ghvita/disc and the packed copy stayed in the app (which a
// running game can't delete): the same art twice, ~815 MB of the card. Read in place it's the bake alone (~380 MB).
//
// The bake (tools/disc_bake.py): "GHVDISC1", u32 count, then per file u16 name length, u32 size, u32 crc, u32 stored
// length, the name, the bytes. Stored length == size: the bytes as they are (read through a window on the bake); less:
// zlib (small files only, inflated into memory when opened).
//
// Two packs (tools/disc_bake.py): disc_bake.bin, the same every build, and disc_bake2.bin, what was added or changed
// since (so an update doesn't ship the whole bake again). A name in both is the second's.
//
// A phone does as the Vita does (2026-12-24): it had the package, the art unpacked out of it and the bake unpacked out of that, the last one 650 MB
// written on its first start and gone through again after every update.
//
// The Vita and Android link with --wrap=fopen, so every fopen in the game (stb_image's, opusfile's) comes here first. Tests on a
// PC: GHV_BAKEFS=1 in a build linked the same way (see CMakeLists.txt, GHV_BAKEFS_TEST).
#define _GNU_SOURCE             // (fopencookie, for the PC test build)
#include "bakefs.h"
#include "plat.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <pthread.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef __vita__
#include <psp2/io/fcntl.h>
#else
#include <fcntl.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#endif
#if defined(__vita__) || defined(__ANDROID__) || defined(GHV_BAKEFS_TEST)
#define BAKEFS_ON 1
#endif

typedef struct {
    char * name;                // relative to disc/, e.g. "band3d/band.txt"
    uint32_t size, clen, crc;   // (crc: the whole file's, as crc32 has it)
    long off;
    int pack;                   // 0 disc_bake.bin, 1 disc_bake2.bin
} BakeEntry;

static BakeEntry * ents;
static int nents = -1;          // -1: not looked yet
static char bake_path[3][600];           // (the third: the pictures made ready for a Vita, `ready` below)
static uint8_t pack_key[28];            // (the packs' sizes and counts and the build: what a list of places in them is good for)

static uint32_t le32(const uint8_t * p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

#ifdef BAKEFS_ON
FILE * __real_fopen(const char * path, const char * mode);
#else
#define __real_fopen fopen
#endif

// LZ4's blocks unpacked (tools/rawpack.c packs them): the bytes made, -1 for ones that make no sense
long unlz4(const uint8_t * s, size_t n, uint8_t * d, size_t cap)
{
    const uint8_t * const e = s + n;
    uint8_t * o = d, * const oe = d + cap;
    while (s < e) {
        const unsigned t = *s++;
        size_t l = t >> 4;
        for (unsigned b = l == 15 ? 255 : 0; b == 255; l += b) {
            if (s >= e)
                return -1;
            b = *s++;
        }
        if (l > (size_t)(e - s) || l > (size_t)(oe - o))
            return -1;
        memcpy(o, s, l);
        o += l, s += l;
        if (s >= e)
            break;                      // (the last has nothing to repeat)
        if (e - s < 2)
            return -1;
        const size_t off = s[0] | s[1] << 8;
        s += 2;
        l = t & 15;
        for (unsigned b = l == 15 ? 255 : 0; b == 255; l += b) {
            if (s >= e)
                return -1;
            b = *s++;
        }
        l += 4;
        if (!off || off > (size_t)(o - d) || l > (size_t)(oe - o))
            return -1;
        // (a run repeats itself: what's there so far twice over, and so on)
        for (size_t have = off; l;) {
            const size_t c = have < l ? have : l;
            memcpy(o, o - have, c);
            o += c, l -= c, have += c;
        }
    }
    return o - d;
}

static int by_name(const void * a, const void * b)
{
    return strcmp(((const BakeEntry *)a)->name, ((const BakeEntry *)b)->name);
}

// the same name: the later pack's first
static int by_name_pack(const void * a, const void * b)
{
    int c = by_name(a, b);
    return c ? c : ((const BakeEntry *)b)->pack - ((const BakeEntry *)a)->pack;
}

static void load_index_now(void);

// once, whichever thread asks first (the game's loader threads start at once): the others wait for it, never seeing a
// half-made index (an early "none there" made the band list come out without World Tour's rockers)
static void load_index(void)
{
    static int state;           // 0 not yet, 1 being read, 2 done
    int expect = 0;
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2)
        return;
    if (__atomic_compare_exchange_n(&state, &expect, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        load_index_now();
        __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2)
        plat_sleep_us(500);
}

// one pack's entries added to e (*n of them so far, room for *cap); false: not there, or damaged (none of it)
static bool read_pack(int pack, BakeEntry ** e, uint32_t * n, uint32_t * cap)
{
    FILE * f = __real_fopen(bake_path[pack], "rb");
    if (!f)
        return false;
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "GHVDISC1", 8) || le32(h + 8) > 8192) {
        fclose(f);
        return false;
    }
    uint32_t count = le32(h + 8), first = *n;
    if (*n + count > *cap) {
        BakeEntry * g = realloc(*e, (size_t)(*n + count + 1) * sizeof(**e));
        if (!g) {
            fclose(f);
            return false;
        }
        *e = g, *cap = *n + count + 1;
    }
    long at = 12;
    uint32_t got = 0;
    for (; got < count; got++) {
        uint8_t r[14];
        if (fread(r, 1, 14, f) != 14)
            break;
        uint16_t nl = r[0] | r[1] << 8;
        uint32_t size = le32(r + 2), clen = le32(r + 10);
        char * nm = malloc((size_t)nl + 1);
        if (!nm || !nl || clen > size || fread(nm, 1, nl, f) != nl) {
            free(nm);
            break;
        }
        nm[nl] = 0;
        at += 14 + nl;
        (*e)[first + got] = (BakeEntry){nm, size, clen, le32(r + 6), at, pack};
        at += clen;
        if (fseek(f, at, SEEK_SET) != 0) {
            got++;
            break;
        }
    }
    fclose(f);
    if (got != count) {         // a pack cut short: none of it (the files' own places are looked in as before)
        for (uint32_t i = 0; i < got; i++)
            free((*e)[first + i].name);
        plat_log("bakefs: %s is damaged (%u of %u files)", bake_path[pack], got, count);
        return false;
    }
    *n += count;
    return true;
}

// The index kept in the data folder once made (bake.idx), and read back in one go. The packs hold each file's name beside its
// bytes: finding them all is a seek and a small read for each of 2,200 files, all over 400 MB, at every start - on a Vita's
// slow card. It holds for the build and the packs it was made from (their sizes and counts), and is made again otherwise.
// "GHVIDX02", build, then each pack's size and count, entries, the entries' bytes, their crc; an entry: u16 name length,
// u8 pack, u32 size, stored length, offset, the file's crc, the name
enum { IDX_HEAD = 8 + 4 + 16 + 12, IDX_ENT = 19 };
#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif

static void wr32(uint8_t * p, uint32_t v) { p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24; }

// the header's part that says what it was made from
static void idx_key(uint8_t k[28])
{
    memcpy(k, "GHVIDX02", 8);
    wr32(k + 8, GHV_BUILD);
    for (int i = 0; i < 2; i++) {
        uint8_t h[12] = {0};
        uint32_t size = 0, count = 0;
        FILE * f = __real_fopen(bake_path[i], "rb");
        if (f) {
            count = fread(h, 1, 12, f) == 12 ? le32(h + 8) : 0;
            size = fseek(f, 0, SEEK_END) == 0 ? (uint32_t)ftell(f) : 0;
            fclose(f);
        }
        wr32(k + 12 + i * 8, size);
        wr32(k + 16 + i * 8, count);
    }
}

static bool idx_load(const char * path, const uint8_t key[28])
{
    FILE * f = __real_fopen(path, "rb");
    if (!f)
        return false;
    uint8_t h[IDX_HEAD], * d = NULL;
    BakeEntry * e = NULL;
    uint32_t n = 0, bytes = 0, w = 0;
    bool ok = fread(h, 1, IDX_HEAD, f) == IDX_HEAD && !memcmp(h, key, 28);
    if (ok) {
        n = le32(h + 28), bytes = le32(h + 32);
        ok = n > 0 && n <= 16384 && bytes <= (4u << 20) && (d = malloc(bytes + 1)) && (e = malloc((size_t)n * sizeof(*e))) &&
             fread(d, 1, bytes, f) == bytes && crc32(0, d, bytes) == le32(h + 36);
    }
    fclose(f);
    // (each name is moved down over its entry's numbers, and ended with a 0 there: no copy of its own)
    for (uint32_t at = 0; ok && w < n; w++) {
        if (at + IDX_ENT > bytes)
            break;
        uint8_t * r = d + at;
        uint32_t nl = r[0] | r[1] << 8;
        if (!nl || at + IDX_ENT + nl > bytes || r[2] > 1)
            break;
        e[w] = (BakeEntry){(char *)r, le32(r + 3), le32(r + 7), le32(r + 15), (long)le32(r + 11), r[2]};
        memmove(r, r + IDX_ENT, nl);
        r[nl] = 0;
        at += IDX_ENT + nl;
    }
    if (!ok || w != n) {
        free(d);
        free(e);
        return false;
    }
    ents = e;
    nents = (int)n;
    return true;
}

static void idx_save(const char * path, const uint8_t key[28])
{
    size_t bytes = 0, at = 0;
    for (int i = 0; i < nents; i++)
        bytes += IDX_ENT + strlen(ents[i].name);
    uint8_t h[IDX_HEAD], * d = malloc(bytes + 1);
    if (!d)
        return;
    for (int i = 0; i < nents; i++) {
        const BakeEntry * e = &ents[i];
        size_t nl = strlen(e->name);
        uint8_t * r = d + at;
        r[0] = (uint8_t)nl, r[1] = (uint8_t)(nl >> 8), r[2] = (uint8_t)e->pack;
        wr32(r + 3, e->size), wr32(r + 7, e->clen), wr32(r + 11, (uint32_t)e->off), wr32(r + 15, e->crc);
        memcpy(r + IDX_ENT, e->name, nl);
        at += IDX_ENT + nl;
    }
    memcpy(h, key, 28);
    wr32(h + 28, (uint32_t)nents), wr32(h + 32, (uint32_t)bytes), wr32(h + 36, (uint32_t)crc32(0, d, (uInt)bytes));
    char tmp[700];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE * f = __real_fopen(tmp, "wb");
    if (f) {
        bool ok = fwrite(h, 1, IDX_HEAD, f) == IDX_HEAD && fwrite(d, 1, bytes, f) == bytes;
        ok = fclose(f) == 0 && ok;
        remove(path);               // (the Vita's rename won't go over a file that's there)
        if (!ok || rename(tmp, path) != 0)
            remove(tmp);
    }
    free(d);
}

static void load_index_now(void)
{
    nents = 0;
    snprintf(bake_path[0], sizeof(bake_path[0]), "%sdisc_bake.bin", plat_asset_dir());
    snprintf(bake_path[1], sizeof(bake_path[1]), "%sdisc_bake2.bin", plat_asset_dir());
    char ipath[600];
    uint8_t key[28];
    snprintf(ipath, sizeof(ipath), "%sbake.idx", plat_data_dir());
    idx_key(key);
    memcpy(pack_key, key, sizeof(pack_key));
    if (idx_load(ipath, key)) {
        plat_log("bakefs: %d World Tour files read from %s in place (its index kept from before)", nents, bake_path[0]);
        return;
    }
    BakeEntry * e = NULL;
    uint32_t n = 0, cap = 0;
    if (!read_pack(0, &e, &n, &cap)) {
        free(e);
        return;                 // (the second alone is only what changed: not a bake)
    }
    uint32_t n0 = n;
    read_pack(1, &e, &n, &cap);
    // sorted by name, the second pack's first; its names' first-pack copies dropped
    qsort(e, n, sizeof(*e), by_name_pack);
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (w && !strcmp(e[w - 1].name, e[i].name)) {
            free(e[i].name);
            continue;
        }
        e[w++] = e[i];
    }
    ents = e;
    nents = (int)w;
    plat_log("bakefs: %d World Tour files read from %s in place (%u of them from the second pack)", nents, bake_path[0], n - n0);
    idx_save(ipath, key);
}

static const BakeEntry * find(const char * rel)
{
    load_index();
    if (nents <= 0)
        return NULL;
    BakeEntry key = {.name = (char *)rel};
    return bsearch(&key, ents, (size_t)nents, sizeof(*ents), by_name);
}

bool bakefs_active(void)
{
#ifdef BAKEFS_ON
#ifdef GHV_BAKEFS_TEST
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_BAKEFS") != NULL;
    if (!on)
        return false;
#endif
    load_index();
    return nents > 0;
#else
    return false;
#endif
}

int bakefs_version(void)
{
    const BakeEntry * e = bakefs_active() ? find("import.txt") : NULL;
    if (!e)
        return 0;
    FILE * f = bakefs_open(e->name);
    int v = 0;
    if (f) {
        if (fscanf(f, "%d", &v) != 1)
            v = 0;
        fclose(f);
    }
    return v;
}

int bakefs_list(const char * dir, void (*fn)(const char * name, void * user), void * user)
{
    if (!bakefs_active())
        return 0;
    size_t dl = strlen(dir);
    int n = 0;
    for (int i = 0; i < nents; i++)
        if (!strncmp(ents[i].name, dir, dl) && !strchr(ents[i].name + dl, '/')) {
            fn(ents[i].name + dl, user);
            n++;
        }
    return n;
}

// ------------------------------------------------------------------------------------------------- the streams
#ifdef BAKEFS_ON
// Each pack opened once and read from where asked, straight into the reader's own memory. Every file opened the 380 MB
// pack again and came through two streams of newlib's 1 KB: twenty thousand small reads a song's loading, on an SD card
// (the user: "the vita runs the game on" a slow one)
static int pack_fd[3] = {-1, -1, -1};
static pthread_mutex_t pack_lock = PTHREAD_MUTEX_INITIALIZER;

static int raw_open(const char * p)
{
#ifdef __vita__
    return sceIoOpen(p, SCE_O_RDONLY, 0);
#else
    return open(p, O_RDONLY);
#endif
}

static int raw_pread(int fd, void * to, int n, long at)
{
#ifdef __vita__
    return sceIoPread(fd, to, (SceSize)n, at);
#else
    return (int)pread(fd, to, (size_t)n, at);
#endif
}

// n bytes of a pack from at: how many came, -1 none could be read. A handle that stopped working (the Vita slept: files
// left open don't come back) is opened again
static bool ahead_pack(int pack, void * to, int n, long at);
static int pack_read_now(int pack, void * to, int n, long at);

static int pack_read(int pack, void * to, int n, long at)
{
    return ahead_pack(pack, to, n, at) ? n : pack_read_now(pack, to, n, at);
}

static int pack_read_now(int pack, void * to, int n, long at)
{
    int got = 0;
    for (int tries = 0; got < n;) {
        pthread_mutex_lock(&pack_lock);
        if (pack_fd[pack] < 0)
            pack_fd[pack] = raw_open(bake_path[pack]);
        int fd = pack_fd[pack];
        pthread_mutex_unlock(&pack_lock);
        int r = fd < 0 ? -1 : raw_pread(fd, (char *)to + got, n - got, at + got);
        if (r > 0) {
            got += r;
#ifdef GHV_BAKEFS_TEST
            static long long all, told;
            if ((all += r) - told > 1 << 20 && getenv("GHV_BAKELOG"))
                fprintf(stderr, "bakefs: %.1f MB read of the packs so far\n", (told = all) / 1e6);
#endif
            continue;
        }
        if (r == 0)
            break;
        // (left open, not closed: another thread may be reading with it)
        pthread_mutex_lock(&pack_lock);
        if (pack_fd[pack] == fd)
            pack_fd[pack] = -1;
        pthread_mutex_unlock(&pack_lock);
        if (++tries >= 3)
            return got ? got : -1;
        plat_log("bakefs: reading pack %d again (%x)", pack, (unsigned)r);
        plat_sleep_us(20000);
    }
    return got;
}

// ---- what's made ready for a Vita ----
// A third pack beside the bake's two (tools/ready_tex.py, ready_tex.bin): the band's and the venues' pictures as its GPU takes them, each found by what it was made of (gfx.c), and what each venue's and
// each rocker's loading reads (a list as wants_save writes them, found by its key), so that the first time has it read ahead too. A Vita made every picture itself the first time it came up: 39 seconds of
// the 42 its first song took. ready_tex.txt says which one goes with this build's bake; it's the package's own, or one brought into the data folder since (update.c).
// "GHVRDY02", how many there are, the file's size, 16 bytes of what they were made from; the index's place and its crc; the sizes and counts of the bake's two packs; 8 bytes of nothing. In the index: the
// four numbers it's found by, its place, how many bytes there and how many unpacked (LZ4's blocks; the same number: as they are)
enum { RDY_HEAD = 64, RDY_ENT = 28 };
typedef struct { uint32_t of[4], at, n, raw; } Ready;
static struct {
    pthread_mutex_t lock;
    bool looked, lists;         // (lists: they're of the bake that's here)
    uint32_t id;                // (its index's crc: what a list of places in it is good for)
    Ready * e;
    int n;
} ready = {.lock = PTHREAD_MUTEX_INITIALIZER};

static int by_of(const void * a, const void * b)
{
    const uint32_t * x = ((const Ready *)a)->of, * y = ((const Ready *)b)->of;
    for (int i = 0; i < 4; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

// want: the one made from that (32 letters), NULL: whichever it is
static bool ready_try(const char * path, const char * want)
{
    FILE * f = __real_fopen(path, "rb");
    if (!f)
        return false;
    uint8_t h[RDY_HEAD], * b = NULL;
    Ready * e = NULL;
    bool ok = fread(h, 1, RDY_HEAD, f) == RDY_HEAD && !memcmp(h, "GHVRDY02", 8);
    for (int i = 0; i < 16 && ok && want; i++) {
        char two[3];
        snprintf(two, sizeof(two), "%02x", h[16 + i]);
        ok = !strncmp(two, want + i * 2, 2);
    }
    const uint32_t n = ok ? le32(h + 8) : 0;
    ok = ok && n && n < 20000 && fseek(f, 0, SEEK_END) == 0 && (uint32_t)ftell(f) == le32(h + 12) &&          // (cut short by a full card: left alone)
         (b = malloc((size_t)n * RDY_ENT)) && (e = malloc((size_t)n * sizeof(*e))) && fseek(f, (long)le32(h + 32), SEEK_SET) == 0 && fread(b, RDY_ENT, n, f) == n &&
         crc32(0, b, n * RDY_ENT) == le32(h + 36);
    for (uint32_t i = 0; i < n && ok; i++) {
        const uint8_t * r = b + i * RDY_ENT;
        for (int k = 0; k < 4; k++)
            e[i].of[k] = le32(r + k * 4);
        e[i].at = le32(r + 16), e[i].n = le32(r + 20), e[i].raw = le32(r + 24);
    }
    fclose(f);
    free(b);
    if (!ok) {
        free(e);
        return false;
    }
    snprintf(bake_path[2], sizeof(bake_path[2]), "%s", path);
    ready.lists = !memcmp(h + 40, pack_key + 12, 16);
    ready.id = le32(h + 36), ready.e = e, ready.n = (int)n;
    return true;
}

static void ready_open(void)
{
    pthread_mutex_lock(&ready.lock);
    if (!ready.looked) {
        ready.looked = true;
        char at[2][600], want[40] = "";
        snprintf(at[0], sizeof(at[0]), "%sready_tex.bin", plat_data_dir());
        snprintf(at[1], sizeof(at[1]), "%sready_tex.txt", plat_asset_dir());
        FILE * f = __real_fopen(at[1], "r");
        if (f) {
            if (fscanf(f, "%39s", want) != 1 || strlen(want) != 32)
                want[0] = 0;
            fclose(f);
        }
        snprintf(at[1], sizeof(at[1]), "%sready_tex.bin", plat_asset_dir());
#ifdef GHV_BAKEFS_TEST
        if (getenv("GHV_READYPACK"))
            snprintf(at[1], sizeof(at[1]), "%s", getenv("GHV_READYPACK"));
#endif
        // (another bake's is still good for every picture that hasn't changed)
        for (int any = !want[0]; any < 2 && !ready.n; any++)
            for (int i = 0; i < 2 && !ready.n; i++)
                ready_try(at[i], any ? NULL : want);
        if (ready.n)
            plat_log("bakefs: %d pictures and lists ready made, from %s%s", ready.n, bake_path[2], ready.lists ? "" : " (another bake's)");
    }
    pthread_mutex_unlock(&ready.lock);
}

uint8_t * bakefs_ready(const uint32_t of[4], long * n)
{
    if (!bakefs_active())
        return NULL;
    ready_open();
    Ready want;
    memcpy(want.of, of, sizeof(want.of));
    const Ready * r = ready.n ? bsearch(&want, ready.e, (size_t)ready.n, sizeof(*ready.e), by_of) : NULL;
    uint8_t * in = r ? malloc(r->n ? r->n : 1) : NULL, * out = NULL;
    if (in && pack_read(2, in, (int)r->n, (long)r->at) == (int)r->n) {
        if (r->n == r->raw)
            out = in, in = NULL;
        else if ((out = malloc(r->raw)) != NULL && unlz4(in, r->n, out, r->raw) != (long)r->raw)
            free(out), out = NULL;
    }
    free(in);
    if (out)
        *n = (long)r->raw;
    return out;
}

typedef struct {
    int pack;                   // the bake it's in (a stored file)
    uint8_t * mem;              // the inflated bytes (a zlib one)
    int kept;                   // (whose they are: the kept ones' this one, from 1; 0 its own)
    long base, size, pos;
} Stream;

// The small ones kept a while once inflated, for whoever opens them next. A song's loading opened the list of the songs' moments twelve times, the list of
// their clips eleven, a rocker's rig nine: each a read of the card and the whole of it inflated again
enum { KEEP_ONE = 160 << 10, KEEP_ALL = 640 << 10, KEEP_N = 24 };
static struct { const BakeEntry * e; uint8_t * mem; int users; unsigned last; } kept[KEEP_N];
static unsigned kept_n;
static long kept_bytes;
static pthread_mutex_t kept_lock = PTHREAD_MUTEX_INITIALIZER;

static uint8_t * keep_find(const BakeEntry * e, int * at)
{
    uint8_t * mem = NULL;
    pthread_mutex_lock(&kept_lock);
    for (int i = 0; i < KEEP_N && !mem; i++)
        if (kept[i].mem && kept[i].e == e)
            mem = kept[i].mem, kept[i].users++, kept[i].last = ++kept_n, *at = i + 1;
    pthread_mutex_unlock(&kept_lock);
    return mem;
}

// (which one it is there, 0: no room, or somebody was quicker: the stream's own then)
static int keep_put(const BakeEntry * e, uint8_t * mem)
{
    int at = 0;
    if (e->size > KEEP_ONE)
        return 0;
    pthread_mutex_lock(&kept_lock);
    for (;;) {
        int free_at = 0, old = 0;
        bool there = false;
        for (int i = 0; i < KEEP_N; i++) {
            there |= kept[i].mem && kept[i].e == e;
            if (!kept[i].mem)
                free_at = i + 1;
            else if (!kept[i].users && (!old || kept[i].last < kept[old - 1].last))
                old = i + 1;
        }
        if (there)
            break;
        if (free_at && kept_bytes + (long)e->size <= KEEP_ALL) {
            at = free_at;
            kept[at - 1].e = e, kept[at - 1].mem = mem, kept[at - 1].users = 1, kept[at - 1].last = ++kept_n;
            kept_bytes += e->size;
            break;
        }
        if (!old)
            break;
        kept_bytes -= kept[old - 1].e->size;
        free(kept[old - 1].mem);
        kept[old - 1].mem = NULL, kept[old - 1].e = NULL;
    }
    pthread_mutex_unlock(&kept_lock);
    return at;
}

static void keep_drop(int at)
{
    pthread_mutex_lock(&kept_lock);
    kept[at - 1].users--;
    pthread_mutex_unlock(&kept_lock);
}

static int s_read(void * c, char * buf, int n)
{
    Stream * s = c;
    long left = s->size - s->pos;
    if (n > left)
        n = (int)left;
    if (n <= 0)
        return 0;
    if (s->mem)
        memcpy(buf, s->mem + s->pos, (size_t)n);
    else {
        n = pack_read(s->pack, buf, n, s->base + s->pos);
        if (n < 0)
            return -1;
    }
    s->pos += n;
    return n;
}

static long s_seek_to(Stream * s, long off, int whence)
{
    long to = whence == SEEK_SET ? off : whence == SEEK_CUR ? s->pos + off : s->size + off;
    if (to < 0 || to > s->size)
        return -1;
    s->pos = to;
    return to;
}

static int s_close(void * c)
{
    Stream * s = c;
    if (s->kept)
        keep_drop(s->kept);
    else
        free(s->mem);
    free(s);
    return 0;
}

#ifdef __vita__
static fpos_t s_seek(void * c, fpos_t off, int whence) { return (fpos_t)s_seek_to(c, (long)off, whence); }
static int s_read_n(void * c, char * buf, _READ_WRITE_BUFSIZE_TYPE n) { return s_read(c, buf, (int)n); }
#elif defined(__ANDROID__)
static fpos_t s_seek(void * c, fpos_t off, int whence) { return (fpos_t)s_seek_to(c, (long)off, whence); }
#else
static ssize_t c_read(void * c, char * buf, size_t n) { return s_read(c, buf, n > 1 << 30 ? 1 << 30 : (int)n); }
static int c_seek(void * c, off64_t * off, int whence)
{
    long r = s_seek_to(c, (long)*off, whence);
    if (r < 0)
        return -1;
    *off = r;
    return 0;
}
#endif

static FILE * stream_open(Stream * s)
{
#ifdef __vita__
    FILE * f = funopen(s, s_read_n, NULL, s_seek, s_close);
#elif defined(__ANDROID__)
    FILE * f = funopen(s, s_read, NULL, s_seek, s_close);
#else
    cookie_io_functions_t io = {c_read, NULL, c_seek, s_close};
    FILE * f = fopencookie(s, "rb", io);
#endif
    if (!f)
        s_close(s);
    return f;
}

FILE * bakefs_open(const char * rel)
{
    const BakeEntry * e = find(rel);
    if (!e)
        return NULL;
    Stream * s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->size = e->size;
    s->base = e->off;
    s->pack = e->pack;
    if (e->clen != e->size && !(s->mem = keep_find(e, &s->kept))) {
        uint8_t * comp = malloc(e->clen ? e->clen : 1);
        s->mem = malloc(e->size ? e->size : 1);
        unsigned long out = e->size;
        bool ok = comp && s->mem && pack_read(e->pack, comp, (int)e->clen, e->off) == (int)e->clen &&
                  uncompress(s->mem, &out, comp, e->clen) == Z_OK && out == e->size;
        free(comp);
        if (!ok) {
            plat_log("bakefs: %s won't inflate", rel);
            free(s->mem);
            free(s);
            return NULL;
        }
        s->kept = keep_put(e, s->mem);
#ifdef GHV_BAKEFS_TEST
        if (getenv("GHV_BAKELOG"))
            fprintf(stderr, "bakefs: inflated %s (%d)\n", rel, s->kept);
#endif
    }
    FILE * f = stream_open(s);
    if (f && !s->mem)           // (big reads of the card, not a kilobyte at a time)
        setvbuf(f, NULL, _IOFBF, e->size < 4096 ? 4096 : e->size > 65536 ? 65536 : (size_t)e->size);
    return f;
}

#else
FILE * bakefs_open(const char * rel)
{
    (void)rel;
    return NULL;
}
void bakefs_ahead(const char * const * keys, int n, uint32_t song) { (void)keys, (void)n, (void)song; }
void bakefs_ahead_note(const char * key, bool poses) { (void)key, (void)poses; }
void bakefs_ahead_end(void) { }
bool bakefs_ahead_on(void) { return false; }
uint8_t * bakefs_ready(const uint32_t of[4], long * n) { (void)of, (void)n; return NULL; }
#endif

uint8_t * bakefs_ready_named(const char * name, uint32_t what, long * n)
{
    const uint32_t of[4] = {(uint32_t)crc32(0, (const uint8_t *)name, (uInt)strlen(name)), (uint32_t)strlen(name), what, 0};
    return bakefs_ready(of, n);
}

#ifdef BAKEFS_ON
// A folder of the package's, once something looked for in it wasn't there: its names, read once. The package doesn't change while the game runs,
// and a song's loading looked for three hundred files it hasn't (a picture's masks, most of them), each a search through the Vita's card
typedef struct {
    char dir[160];
    uint32_t * names;           // hashes, sorted
    int n;
} Listed;
static Listed listed[32];
static int nlisted;
static pthread_mutex_t listed_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t name_hash(const char * s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s)) * 16777619u;
    return h;
}

static int by_hash(const void * a, const void * b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static const Listed * listed_find(const char * path, size_t dl)
{
    for (int i = 0; i < nlisted; i++)
        if (!strncmp(listed[i].dir, path, dl) && !listed[i].dir[dl])
            return &listed[i];
    return NULL;
}

// false: it isn't there, for certain
static bool may_be_there(const char * path)
{
    const char * slash = strrchr(path, '/');
    if (!slash || (size_t)(slash - path) >= sizeof(listed[0].dir))
        return true;
    const uint32_t h = name_hash(slash + 1);
    pthread_mutex_lock(&listed_lock);
    const Listed * l = listed_find(path, (size_t)(slash - path));
    const bool there = !l || (l->n && bsearch(&h, l->names, (size_t)l->n, sizeof(h), by_hash));
    pthread_mutex_unlock(&listed_lock);
    return there;
}

// something wasn't there: what is
static void list_folder(const char * path)
{
    const char * slash = strrchr(path, '/');
    if (!slash || (size_t)(slash - path) >= sizeof(listed[0].dir))
        return;
    pthread_mutex_lock(&listed_lock);
    if (nlisted < 32 && !listed_find(path, (size_t)(slash - path))) {
        Listed l = {{0}, NULL, 0};
        int cap = 0;
        memcpy(l.dir, path, (size_t)(slash - path));
        errno = 0;
        DIR * d = opendir(l.dir);
        bool ok = d || errno == ENOENT || errno == ENOTDIR;     // (the folder itself isn't there, the second is how the Vita says it: nothing's in it)
        for (struct dirent * e; d && ok && (e = readdir(d));) {
            if (l.n == cap) {
                uint32_t * nn = realloc(l.names, (size_t)(cap = cap ? cap * 2 : 128) * sizeof(*nn));
                if (!nn) {
                    ok = false;
                    break;
                }
                l.names = nn;
            }
            l.names[l.n++] = name_hash(e->d_name);
        }
        if (d)
            closedir(d);
        if (ok) {
            if (l.n)
                qsort(l.names, (size_t)l.n, sizeof(l.names[0]), by_hash);
            listed[nlisted++] = l;
        } else
            free(l.names);
    }
    pthread_mutex_unlock(&listed_lock);
}

static char pre[600];               // <assets>/disc/
static size_t pl;

// path's place in the bake, NULL not in it (what: the name it was looked for by, for the tests' log)
static const BakeEntry * in_bake(const char * path, char * what, size_t size)
{
    if (!pl) {
        snprintf(pre, sizeof(pre), "%sdisc/", plat_asset_dir());
        pl = strlen(pre);
    }
    what[0] = 0;
    if (strncmp(path, pre, pl) || !bakefs_active())
        return NULL;
    // "venue3d/../songshow/index.txt" (the light show finds its folder from the venues'): as the bake names it
    snprintf(what, size, "%s", path + pl);
    for (char * up; (up = strstr(what, "/../"));) {
        char * seg = up;
        while (seg > what && seg[-1] != '/')
            seg--;
        memmove(seg, up + 4, strlen(up + 4) + 1);
    }
    return find(what);
}

// A file of its own, read and written in pieces worth a trip to the card. The Vita's C library has 1 KB of any file at a time, however much is asked for in one go (its __swhatbuf_r says 1024 and
// nothing else, and fread fills that over and over): a song's fourteen megabytes of textures were fourteen thousand reads, on a card where each costs about as much as sixty-four KB does. A phone's 4 KB
static FILE * roomy(FILE * f)
{
    if (f)
        setvbuf(f, NULL, _IOFBF, 32 * 1024);
    return f;
}

// ------------------------------------------------------------------------------------------------- read ahead
// A song's loading was one core and the card by turns: a piece read, made something of, the next one read - on a slow card two thirds of it waiting. What a venue's or a
// rocker's loading reads is the same every time, so it's noted once, and after that a thread has it all from the card in that order, a few megabytes ahead of the loading.
// An entry: a stretch of one of the packs, or a file whole (a made texture, a posed loop). Whatever isn't as noted is read when it's asked for, as ever
enum { AHEAD_BYTES = 8 << 20, AHEAD_ONE = 256 << 10, AHEAD_FILE = 3 << 20, AHEAD_KEYS = 8 };
typedef struct {
    char * path;                // a file (NULL: of the packs)
    long at;
    uint32_t n, used;
    uint8_t * mem;
    uint8_t pack;
    uint8_t state;              // 0 to be read, 1 being read, 2 there, 3 done with
} Want;
typedef struct {
    char key[72];
    Want * e;
    int n, cap;
    bool over;                  // (its loading's done: whatever of it nobody took isn't wanted)
} WantList;
static struct {
    pthread_mutex_t lock;
    bool live, on, ready;       // on: the reader's there; live: and what it has may be taken; ready: it has the lists
    WantList list[AHEAD_KEYS];  // as they were kept, in the order they're loaded
    int nlist;
    long bytes;
    uint32_t song;
    WantList note[AHEAD_KEYS];  // as they're loaded now
    int nnote, now;             // (now: whose, -1 nobody's)
    bool poses;
    pthread_t who;              // the thread that loads
    int hits, misses;
} ahead = {.lock = PTHREAD_MUTEX_INITIALIZER, .now = -1};

static void wants_free(WantList * l)
{
    for (int i = 0; i < l->n; i++)
        free(l->e[i].path), free(l->e[i].mem);
    free(l->e);
    memset(l, 0, sizeof(*l));
}

static Want * wants_add(WantList * l)
{
    if (l->n == l->cap) {
        Want * m = l->n < 4000 ? realloc(l->e, (size_t)(l->cap ? l->cap * 2 : 128) * sizeof(*m)) : NULL;
        if (!m)
            return NULL;
        l->e = m, l->cap = l->cap ? l->cap * 2 : 128;
    }
    memset(&l->e[l->n], 0, sizeof(Want));
    return &l->e[l->n++];
}

// (what a list's good for: the packs it was noted with)
static void ahead_key(uint8_t k[16])
{
    ready_open();
    memcpy(k, pack_key + 12, 16);
    wr32(k + 12, le32(k + 12) ^ ready.id * 2654435761u);
}

static void ahead_path(char * out, size_t size, const char * key)
{
    snprintf(out, size, "%stmp/ahead/%s", plat_data_dir(), key);
}

// a posed loop's name has the song in it: "#" in its place in a list
static char * pose_name(const char * path, uint32_t song, bool out)
{
    char hex[12];
    snprintf(hex, sizeof(hex), "_%08x_", (unsigned)song);
    const char * from = out ? hex : "_#_", * to = out ? "_#_" : hex, * at = strstr(path, "/songpose/") ? strstr(path, from) : NULL;
    char * r = malloc(strlen(path) + 16);
    if (r && at)
        sprintf(r, "%.*s%s%s", (int)(at - path), path, to, at + strlen(from));
    else if (r)
        strcpy(r, path);
    return r;
}

static uint8_t * file_whole(const char * path, uint32_t * n)
{
    const int fd = raw_open(path);
    if (fd < 0)
        return NULL;
#ifdef __vita__
    const long size = (long)sceIoLseek(fd, 0, SCE_SEEK_END);
#else
    const long size = (long)lseek(fd, 0, SEEK_END);
#endif
    uint8_t * m = size > 0 && size <= AHEAD_FILE ? malloc((size_t)size) : NULL;
    long got = 0;
    while (m && got < size) {
        const int r = raw_pread(fd, m + got, (int)(size - got), got);
        if (r <= 0)
            break;
        got += r;
    }
#ifdef __vita__
    sceIoClose(fd);
#else
    close(fd);
#endif
    if (m && got != size)
        free(m), m = NULL;
    *n = m ? (uint32_t)size : 0;
    return m;
}

// a list's entries: how many, then each one's pack, place, bytes and name
static void wants_take(WantList * l, const uint8_t * b, long size, uint32_t song)
{
    long at = 4;
    for (uint32_t i = 0, n = size >= 4 ? le32(b) : 0; i < n && i < 4000 && at + 11 <= size; i++) {
        const uint8_t * r = b + at;
        const int nl = r[9] | r[10] << 8;
        char name[600];
        at += 11;
        if (nl >= (int)sizeof(name) || at + nl > size)
            break;
        memcpy(name, b + at, (size_t)nl), name[nl] = 0;
        at += nl;
        Want * w = wants_add(l);
        if (!w)
            break;
        w->pack = r[0] < 3 ? r[0] : 0, w->at = (long)le32(r + 1), w->n = le32(r + 5);
        if (nl && !(w->path = pose_name(name, song, false)))
            w->state = 3;
        else if (!nl && w->n > AHEAD_ONE)
            w->state = 3;
    }
}

static void wants_load(WantList * l, const char * key, uint32_t song)
{
    char path[700];
    snprintf(l->key, sizeof(l->key), "%s", key);
    ahead_path(path, sizeof(path), key);
    // (good for the packs it was noted with, whatever the build: a list that's gone stale only has things read that nobody asks for)
    uint32_t n = 0;
    uint8_t * b = file_whole(path, &n), key_[16];
    ahead_key(key_);
    if (b && n >= 28 && !memcmp(b, "GHVAHD03", 8) && !memcmp(b + 8, key_, 16))
        wants_take(l, b + 24, (long)n - 24, song);
    free(b);
    if (l->n || !ready.lists)
        return;
    // (never loaded here yet: the one that came with the game)
    long size = 0;
    b = bakefs_ready_named(key, READY_LIST, &size);
    if (b)
        wants_take(l, b, size, song);
    free(b);
}

static void wants_save(const WantList * l, uint32_t song)
{
    char path[700], tmp[710], dir[700];
    ahead_path(path, sizeof(path), l->key);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE * f = __real_fopen(tmp, "wb");
    if (!f) {
        snprintf(dir, sizeof(dir), "%stmp", plat_data_dir());
        mkdir(dir, 0777);
        snprintf(dir, sizeof(dir), "%stmp/ahead", plat_data_dir());
        mkdir(dir, 0777);
        f = __real_fopen(tmp, "wb");
    }
    if (!f)
        return;
    setvbuf(f, NULL, _IOFBF, 32 * 1024);
    uint8_t h[28];
    memcpy(h, "GHVAHD03", 8), ahead_key(h + 8), wr32(h + 24, (uint32_t)l->n);
    bool ok = fwrite(h, 1, sizeof(h), f) == sizeof(h);
    for (int i = 0; ok && i < l->n; i++) {
        const Want * w = &l->e[i];
        char * name = w->path ? pose_name(w->path, song, true) : NULL;
        const size_t nl = name ? strlen(name) : 0;
        uint8_t r[11] = {w->pack};
        wr32(r + 1, (uint32_t)w->at), wr32(r + 5, w->path ? 0 : w->n), r[9] = (uint8_t)nl, r[10] = (uint8_t)(nl >> 8);
        ok = fwrite(r, 1, sizeof(r), f) == sizeof(r) && (!nl || fwrite(name, 1, nl, f) == nl);
        free(name);
    }
    ok = fclose(f) == 0 && ok;
    remove(path);
    if (!ok || rename(tmp, path) != 0)
        remove(tmp);
}

// all of a is in b already (some of a thing's files may still be in memory from the last time, and not read)
static bool wants_within(const WantList * a, const WantList * b)
{
    int at = 0;
    for (int i = 0; i < a->n; i++) {
        const Want * x = &a->e[i];
        bool in = false;
        for (int k = 0; k < b->n && !in; k++, at = at + 1 < b->n ? at + 1 : 0) {        // (in the same order, as a rule)
            const Want * y = &b->e[at];
            in = !x->path == !y->path && (x->path ? !strcmp(x->path, y->path) : x->pack == y->pack && x->at >= y->at && x->at + (long)x->n <= y->at + (long)y->n);
            if (in)
                break;
        }
        if (!in)
            return false;
    }
    return true;
}

static void ahead_lock_ready(void)
{
    pthread_mutex_lock(&ahead.lock);
    while (!ahead.ready) {
        pthread_mutex_unlock(&ahead.lock);
        plat_sleep_us(300);
        pthread_mutex_lock(&ahead.lock);
    }
}

// (with the lock) nobody wants the rest of it: a rocker in other colours reads other pictures than their list has, and what's left of one thing's took the room the next one's needed
static void wants_drop(WantList * l)
{
    l->over = true;
    for (int i = 0; i < l->n; i++) {
        Want * w = &l->e[i];
        if (w->state == 2 && w->mem)
            ahead.bytes -= (long)w->n, free(w->mem), w->mem = NULL;
        w->state = w->state == 1 ? 1 : 3;           // (the one being read now goes when it's there)
    }
}

static int ahead_reader(void * arg)
{
    (void)arg;
    int li = 0, i = 0;
    for (int k = 0; k < ahead.nlist; k++) {
        char key[sizeof(ahead.list[0].key)];
        snprintf(key, sizeof(key), "%s", ahead.list[k].key);
        wants_load(&ahead.list[k], key, ahead.song);
    }
    pthread_mutex_lock(&ahead.lock);
    ahead.ready = true;
    while (ahead.live && li < ahead.nlist) {
        WantList * l = &ahead.list[li];
        if (i >= l->n) {
            li++, i = 0;
            continue;
        }
        Want * w = &l->e[i];
        if (w->state != 0) {
            i++;
            continue;
        }
        const long most = w->path ? 400 << 10 : (long)w->n;
        if (ahead.bytes > 0 && ahead.bytes + most > AHEAD_BYTES) {
            pthread_mutex_unlock(&ahead.lock);
            plat_sleep_us(1000);
            pthread_mutex_lock(&ahead.lock);
            continue;
        }
        w->state = 1;
        pthread_mutex_unlock(&ahead.lock);
        uint32_t n = w->n;
        uint8_t * m = w->path ? file_whole(w->path, &n) : malloc(n ? n : 1);
        if (m && !w->path && pack_read_now(w->pack, m, (int)n, w->at) != (int)n)
            free(m), m = NULL;
        pthread_mutex_lock(&ahead.lock);
        w->mem = m, w->n = m ? n : w->n;
        ahead.bytes += m ? (long)n : 0;
        w->state = m ? 2 : 3;
        if (l->over)
            wants_drop(l);
        i++;
    }
    // (as long as it may be asked for)
    while (ahead.live) {
        pthread_mutex_unlock(&ahead.lock);
        plat_sleep_us(5000);
        pthread_mutex_lock(&ahead.lock);
    }
    const int hits = ahead.hits, misses = ahead.misses;
    pthread_mutex_unlock(&ahead.lock);
    int fresh = 0;
    for (int k = 0; k < ahead.nnote; k++) {
        const WantList * nw = &ahead.note[k], * old = NULL;
        for (int q = 0; q < ahead.nlist && !old; q++)
            old = !strcmp(ahead.list[q].key, nw->key) ? &ahead.list[q] : NULL;
        if (nw->n && (!old || !wants_within(nw, old)))
            wants_save(nw, ahead.song), fresh++;
    }
    if (hits + misses)
        plat_log("bakefs: %d of the %d things the loading read were there already (%d lists noted afresh)", hits, hits + misses, fresh);
    for (int k = 0; k < AHEAD_KEYS; k++)
        wants_free(&ahead.list[k]), wants_free(&ahead.note[k]);
    ahead.nlist = ahead.nnote = 0;
    ahead.bytes = 0;
    __atomic_store_n(&ahead.on, false, __ATOMIC_RELEASE);
    return 0;
}

void bakefs_ahead(const char * const * keys, int n, uint32_t song)
{
    if (!bakefs_active() || getenv("GHV_NOREADAHEAD"))
        return;
    if (ahead.live) {                   // (begun while the player was getting ready)
        bool same = ahead.song == song;
        for (int i = 0; i < n && same; i++) {
            bool has = false;
            for (int k = 0; k < ahead.nlist && !has; k++)
                has = !strcmp(ahead.list[k].key, keys[i]);
            same = has;
        }
        if (same) {
            ahead.who = pthread_self();
            return;
        }
        bakefs_ahead_end();
    }
    while (__atomic_load_n(&ahead.on, __ATOMIC_ACQUIRE))
        plat_sleep_us(1000);
    ahead.song = song, ahead.nlist = 0, ahead.nnote = 0, ahead.now = -1, ahead.bytes = 0, ahead.hits = ahead.misses = 0, ahead.who = pthread_self();
    for (int i = 0; i < n && i < AHEAD_KEYS; i++)
        snprintf(ahead.list[ahead.nlist++].key, sizeof(ahead.list[0].key), "%s", keys[i]);
    ahead.ready = false;
    ahead.on = ahead.live = true;
    if (!plat_thread("ahead", ahead_reader, NULL, 1)) {
        ahead.on = ahead.live = false;
        for (int k = 0; k < AHEAD_KEYS; k++)
            wants_free(&ahead.list[k]);
        ahead.nlist = 0;
    }
}

bool bakefs_ahead_on(void)
{
    return __atomic_load_n(&ahead.on, __ATOMIC_ACQUIRE);
}

void bakefs_ahead_note(const char * key, bool poses)
{
    if (!ahead.live)
        return;
    if (!key && ahead.now >= 0) {
        ahead_lock_ready();
        for (int i = 0; i < ahead.nlist; i++)
            if (!strcmp(ahead.list[i].key, ahead.note[ahead.now].key))
                wants_drop(&ahead.list[i]);
        pthread_mutex_unlock(&ahead.lock);
    }
    ahead.now = -1, ahead.poses = poses;
    for (int i = 0; i < ahead.nnote && key; i++)
        if (!strcmp(ahead.note[i].key, key))
            ahead.now = i;
    if (key && ahead.now < 0 && ahead.nnote < AHEAD_KEYS) {
        ahead.now = ahead.nnote++;
        snprintf(ahead.note[ahead.now].key, sizeof(ahead.note[0].key), "%s", key);
    }
}

void bakefs_ahead_end(void)
{
    pthread_mutex_lock(&ahead.lock);
    ahead.live = false;
    ahead.now = -1;
    pthread_mutex_unlock(&ahead.lock);
}

// (one of the packs' stretches had by the loading thread: noted, one with the last where it goes on from it)
static void note_pack(int pack, int n, long at)
{
    if (ahead.now < 0 || ahead.poses || n <= 0)
        return;
    WantList * l = &ahead.note[ahead.now];
    Want * was = l->n ? &l->e[l->n - 1] : NULL;
    if (was && !was->path && was->pack == pack && was->at + (long)was->n == at && was->n + (uint32_t)n <= AHEAD_ONE) {
        was->n += (uint32_t)n;
        return;
    }
    for (int done = 0; done < n;) {
        const int k = n - done < AHEAD_ONE ? n - done : AHEAD_ONE;
        Want * w = wants_add(l);
        if (!w)
            return;
        w->pack = (uint8_t)pack, w->at = at + done, w->n = (uint32_t)k;
        done += k;
    }
}

// n bytes of a pack from at, out of what's been read ahead: false, they aren't (or not all of them)
static bool ahead_pack(int pack, void * to, int n, long at)
{
    if (!ahead.live || !pthread_equal(ahead.who, pthread_self()))
        return false;
    note_pack(pack, n, at);
    int done = 0;
    ahead_lock_ready();
    for (int li = 0; li < ahead.nlist && done < n && ahead.live; li++)
        for (int i = 0; i < ahead.list[li].n && done < n; i++) {
            Want * w = &ahead.list[li].e[i];
            if (w->path || w->state == 3 || w->pack != pack || at + done < w->at || at + done >= w->at + (long)w->n)
                continue;
            if (w->state == 0) {        // (not come to yet: read now, and not again)
                w->state = 3;
                break;
            }
            while (w->state == 1) {
                pthread_mutex_unlock(&ahead.lock);
                plat_sleep_us(200);
                pthread_mutex_lock(&ahead.lock);
            }
            if (w->state != 2)
                break;
            const long off = at + done - w->at;
            const int k = n - done < (int)(w->n - off) ? n - done : (int)(w->n - off);
            memcpy((char *)to + done, w->mem + off, (size_t)k);
            done += k, w->used += (uint32_t)k;
            if (w->used >= w->n) {
                ahead.bytes -= (long)w->n;
                free(w->mem);
                w->mem = NULL, w->state = 3;
            }
        }
    ahead.hits += done == n, ahead.misses += done != n;
    if (done != n && getenv("GHV_AHEADLOG"))
        plat_log("ahead: not there: pack %d %ld +%d (%s, %ld KB waiting)", pack, at, n, ahead.now >= 0 ? ahead.note[ahead.now].key : "-", ahead.bytes >> 10);
    pthread_mutex_unlock(&ahead.lock);
    return done == n;
}

// (a file opened by the loading thread, there to be read)
static void note_file(const char * path, bool had)
{
    if (!ahead.live || ahead.now < 0 || (ahead.poses && !strstr(path, "/songpose/")) || !pthread_equal(ahead.who, pthread_self()))
        return;
    ahead.misses += !had;
    if (!had && getenv("GHV_AHEADLOG"))
        plat_log("ahead: not there: %s (%s, %ld KB waiting)", path, ahead.note[ahead.now].key, ahead.bytes >> 10);
    Want * w = wants_add(&ahead.note[ahead.now]);
    if (w && !(w->path = strdup(path)))
        ahead.note[ahead.now].n--;
}

// a file read ahead whole: its bytes (the caller's now), NULL it isn't
static uint8_t * ahead_file(const char * path, uint32_t * n)
{
    if (!ahead.live || !pthread_equal(ahead.who, pthread_self()))
        return NULL;
    uint8_t * m = NULL;
    ahead_lock_ready();
    for (int li = 0; li < ahead.nlist && !m && ahead.live; li++)
        for (int i = 0; i < ahead.list[li].n && !m; i++) {
            Want * w = &ahead.list[li].e[i];
            if (!w->path || w->state == 3 || strcmp(w->path, path))
                continue;
            if (w->state == 0) {
                w->state = 3;
                li = AHEAD_KEYS;
                break;
            }
            while (w->state == 1) {
                pthread_mutex_unlock(&ahead.lock);
                plat_sleep_us(200);
                pthread_mutex_lock(&ahead.lock);
            }
            if (w->state != 2)
                continue;
            m = w->mem, *n = w->n;
            ahead.bytes -= (long)w->n;
            w->mem = NULL, w->state = 3;
        }
    ahead.hits += m != NULL;
    pthread_mutex_unlock(&ahead.lock);
    return m;
}

#ifdef __vita__
// Read only, a file of the card's own: through the system itself. The C library asks whether the name's a folder before it opens it, a second search through the
// card's folders for every file there is
static int p_read(void * c, char * buf, _READ_WRITE_BUFSIZE_TYPE n)
{
    const int r = sceIoRead((SceUID)(intptr_t)c, buf, (SceSize)n);
    if (r < 0)
        errno = r & 0xff;
    return r < 0 ? -1 : r;
}

static fpos_t p_seek(void * c, fpos_t off, int whence)
{
    const SceOff r = sceIoLseek((SceUID)(intptr_t)c, off, whence == SEEK_SET ? SCE_SEEK_SET : whence == SEEK_CUR ? SCE_SEEK_CUR : SCE_SEEK_END);
    if (r < 0)
        errno = (int)(r & 0xff);
    return r < 0 ? -1 : (fpos_t)r;
}

static int p_close(void * c)
{
    return sceIoClose((SceUID)(intptr_t)c) < 0 ? -1 : 0;
}

static FILE * plain_open(const char * path, const char * mode)
{
    if (mode[0] != 'r' || strchr(mode, '+') || !strchr(path, ':'))
        return __real_fopen(path, mode);
    const SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) {
        errno = fd & 0xff;
        return NULL;
    }
    FILE * f = funopen((void *)(intptr_t)fd, p_read, NULL, p_seek, p_close);
    if (!f)
        sceIoClose(fd);
    return f;
}
#else
#define plain_open __real_fopen
#endif

// every fopen: a read of <assets>/disc/<file> comes out of the bake when the bake has it
FILE * __wrap_fopen(const char * path, const char * mode)
{
    char rel[600];
    const BakeEntry * e = mode[0] == 'r' && !strchr(mode, '+') ? in_bake(path, rel, sizeof(rel)) : NULL;
    if (e) {
        FILE * f = bakefs_open(rel);
#ifdef GHV_BAKEFS_TEST
        if (f && getenv("GHV_BAKELOG"))
            fprintf(stderr, "bakefs: read %s\n", rel);
#endif
        if (f)
            return f;
    }
    if (mode[0] == 'r' && !strchr(mode, '+') && ahead.live) {
        uint32_t n = 0;
        uint8_t * m = ahead_file(path, &n);
        Stream * s = m ? calloc(1, sizeof(*s)) : NULL;
        if (s)
            s->mem = m, s->size = (long)n;
        else
            free(m);
        FILE * f = s ? stream_open(s) : NULL;
        if (f) {
            note_file(path, true);
            return f;
        }
    }
    if (mode[0] != 'r' || strchr(mode, '+') || strncmp(path, pre, pl - 5))      // (<assets>/, without its disc/)
    {
        FILE * f = roomy(plain_open(path, mode));
        if (f && mode[0] == 'r')
            note_file(path, false);
        return f;
    }
    if (!may_be_there(path)) {
        errno = ENOENT;
        return NULL;
    }
    FILE * f = roomy(plain_open(path, mode));
    if (!f)
        list_folder(path);
    else
        note_file(path, false);
    return f;
}
#endif

#if defined(GHV_BAKEFS_TEST) || defined(__ANDROID__)
// (a file built with _FILE_OFFSET_BITS 64, disc.c, calls fopen64 with glibc and on a 32 bit phone - the Vita's newlib has only fopen)
FILE * __real_fopen64(const char * path, const char * mode);
FILE * __wrap_fopen64(const char * path, const char * mode)
{
    FILE * f = __wrap_fopen(path, mode);
    return f ? f : __real_fopen64(path, mode);
}
#endif

// a file's size without opening it (-1: there's none): known from the index where it's in the bake. Opened to see, a compressed one is read and
// inflated whole: the Rockers screen did it to ninety-eight models, one after another, before it came up
long bakefs_size(const char * path)
{
#ifdef BAKEFS_ON
    char rel[600];
    const BakeEntry * e = in_bake(path, rel, sizeof(rel));
    if (e)
        return (long)e->size;
#endif
    FILE * f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fclose(f);
    return n;
}

// a file of the bake's size and crc32, known without reading it (false: it isn't in the bake)
bool bakefs_id(const char * path, uint32_t * size, uint32_t * crc)
{
#ifdef BAKEFS_ON
    char rel[600];
    const BakeEntry * e = in_bake(path, rel, sizeof(rel));
    if (e)
        *size = e->size, *crc = e->crc;
    return e != NULL;
#else
    (void)path, (void)size, (void)crc;
    return false;
#endif
}

bool bakefs_there(const char * path)
{
#ifdef __EMSCRIPTEN__
    // (in one of the page's packs: there, and it comes down when it's opened. Only what had come down already was "there": a different venue each song was
    // one of the two or three seen before)
    if (EM_ASM_INT({
            var w = window;
            if (!w.__ghListed) {
                var all = w.__ghListed = new Set();
                Object.keys(w.__ghLazy || {}).forEach(function (g) {
                    (w.__ghLazy[g] || []).forEach(function (p) {
                        p.f.forEach(function (f) { all.add(f[0]); });
                    });
                });
            }
            var n = UTF8ToString($0).replace("./", "");
            return w.__ghListed.has(n[0] === "/" ? n : "/" + n) ? 1 : 0;
        }, path))
        return true;
#endif
#ifdef BAKEFS_ON
    char rel[600];
    if (in_bake(path, rel, sizeof(rel)))
        return true;
#endif
    FILE * f = fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

static volatile bool loading;

void bakefs_loading(bool on)
{
    loading = on;
}

bool bakefs_ahead_busy(void)
{
    return loading;
}
