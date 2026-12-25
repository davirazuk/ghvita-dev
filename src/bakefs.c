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
static char bake_path[2][600];

static uint32_t le32(const uint8_t * p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

#ifdef BAKEFS_ON
FILE * __real_fopen(const char * path, const char * mode);
#else
#define __real_fopen fopen
#endif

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
static int pack_fd[2] = {-1, -1};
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
static int pack_read(int pack, void * to, int n, long at)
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
    else if (!s->mem)           // (big reads of the card, not a kilobyte at a time)
        setvbuf(f, NULL, _IOFBF, e->size < 4096 ? 4096 : e->size > 65536 ? 65536 : (size_t)e->size);
    return f;
}

#else
FILE * bakefs_open(const char * rel)
{
    (void)rel;
    return NULL;
}
#endif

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
    if (mode[0] != 'r' || strchr(mode, '+') || strncmp(path, pre, pl - 5))      // (<assets>/, without its disc/)
        return __real_fopen(path, mode);
    if (!may_be_there(path)) {
        errno = ENOENT;
        return NULL;
    }
    FILE * f = __real_fopen(path, mode);
    if (!f)
        list_folder(path);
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
