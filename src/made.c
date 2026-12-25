// What a song's loading works out and always comes out the same for the same things: which of a rocker's skin their clothes cover, how high a move holds its hips.
// Seconds of a Vita's processor each time, a few bytes to keep. One file, <data>/tmp/made.bin: "GHVMADE1", the build, then each one's key, size and bytes; what's new
// is added at its end. From the thread that loads only
#include "made.h"
#include "dl.h"
#include "plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif

enum { MADE_MOST = 3 << 20 };           // (past this it's begun again)
static uint8_t * all;                   // the records one after another: u64 key, u32 size, the bytes
static size_t used, room, on_card;
static uint32_t * slot;                 // where each is in it, +1, by its key
static uint32_t slots, count;
static bool looked;
static volatile bool saving;

uint64_t made_key(uint64_t h, const void * data, size_t size)
{
    const uint8_t * p = data;
    h ^= 0xcbf29ce484222325ull + size;
    for (; size >= 4; size -= 4, p += 4) {
        uint32_t w;
        memcpy(&w, p, 4);
        h = (h ^ w) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; size; size--)
        h = (h ^ *p++) * 0x100000001b3ull;
    return h ^ h >> 32;
}

uint64_t made_word(uint64_t h, const char * word)
{
    return made_key(h, word, strlen(word));
}

static void made_path(char * out, size_t size, const char * end)
{
    snprintf(out, size, "%stmp/made.bin%s", plat_data_dir(), end);
}

static bool index_room(void)
{
    if ((count + 1) * 2 <= slots)
        return true;
    const uint32_t n = slots ? slots * 2 : 1024;
    uint32_t * s = calloc(n, sizeof(*s));
    if (!s)
        return false;
    for (uint32_t i = 0; i < slots; i++)
        if (slot[i]) {
            uint64_t k;
            memcpy(&k, all + slot[i] - 1, 8);
            uint32_t at = (uint32_t)k & (n - 1);
            while (s[at])
                at = (at + 1) & (n - 1);
            s[at] = slot[i];
        }
    free(slot);
    slot = s, slots = n;
    return true;
}

static const uint8_t * find(uint64_t key)
{
    for (uint32_t at = (uint32_t)key & (slots - 1); slots && slot[at]; at = (at + 1) & (slots - 1)) {
        uint64_t k;
        memcpy(&k, all + slot[at] - 1, 8);
        if (k == key)
            return all + slot[at] - 1;
    }
    return NULL;
}

static bool add(uint64_t key, const void * data, size_t size)
{
    const size_t need = 12 + size;
    if (used + need > MADE_MOST || !index_room())
        return false;
    if (used + need > room) {
        size_t r = room ? room * 2 : 64 << 10;
        while (r < used + need)
            r *= 2;
        uint8_t * a = realloc(all, r);
        if (!a)
            return false;
        all = a, room = r;
    }
    const uint32_t n = (uint32_t)size;
    memcpy(all + used, &key, 8), memcpy(all + used + 8, &n, 4), memcpy(all + used + 12, data, size);
    uint32_t at = (uint32_t)key & (slots - 1);
    while (slot[at])
        at = (at + 1) & (slots - 1);
    slot[at] = (uint32_t)used + 1, count++;
    used += need;
    return true;
}

static void look(void)
{
    if (looked)
        return;
    looked = true;
    char path[600];
    made_path(path, sizeof(path), "");
    FILE * f = fopen(path, "rb");
    if (!f)
        return;
    uint32_t build = 0;
    char head[8];
    fseek(f, 0, SEEK_END);
    const long size = ftell(f) - 12;
    fseek(f, 0, SEEK_SET);
    uint8_t * d = NULL;
    size_t at = 0;
    if (fread(head, 1, 8, f) == 8 && fread(&build, 4, 1, f) == 1 && !memcmp(head, "GHVMADE1", 8) && build == (uint32_t)GHV_BUILD && size > 0 && size <= MADE_MOST &&
        (d = malloc((size_t)size)) != NULL && fread(d, 1, (size_t)size, f) == (size_t)size)
        while (at + 12 <= (size_t)size) {
            uint64_t k;
            uint32_t n;
            memcpy(&k, d + at, 8), memcpy(&n, d + at + 8, 4);
            if (n > (size_t)size - at - 12)         // (cut short as it was written: what's before it holds)
                break;
            if (!find(k) && !add(k, d + at + 12, n))
                break;
            at += 12 + n;
        }
    fclose(f);
    free(d);
    on_card = d && at == (size_t)size ? used : 0;       // (damaged: written afresh, all of it)
}

bool made_get(uint64_t key, void * out, size_t size)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOMADE") != NULL;         // tests: everything worked out afresh
    if (off)
        return false;
#endif
    look();
    const uint8_t * r = find(key);
    uint32_t n = 0;
    if (r)
        memcpy(&n, r + 8, 4);
    if (!r || n != size)
        return false;
    memcpy(out, r + 12, size);
    return true;
}

void made_put(uint64_t key, const void * data, size_t size)
{
    look();
    if (!find(key) && !add(key, data, size) && used > MADE_MOST / 2 && !saving) {
        // (full: begun again with this)
        used = on_card = 0, count = 0;
        memset(slot, 0, slots * sizeof(*slot));
        char path[600];
        made_path(path, sizeof(path), "");
        remove(path);
        add(key, data, size);
    }
}

typedef struct { size_t n; bool fresh; uint8_t d[]; } Tail;

static int save_worker(void * arg)
{
    Tail * t = arg;
    char path[600];
    made_path(path, sizeof(path), "");
    FILE * f = fopen(path, t->fresh ? "wb" : "ab");
    if (!f) {
        char dir[600];
        snprintf(dir, sizeof(dir), "%stmp/", plat_data_dir());
        dl_mkdirs(dir);
        f = fopen(path, t->fresh ? "wb" : "ab");
    }
    const uint32_t build = GHV_BUILD;
    if (f) {
        if (t->fresh)
            fwrite("GHVMADE1", 1, 8, f), fwrite(&build, 4, 1, f);
        fwrite(t->d, 1, t->n, f);
        fclose(f);
    }
    free(t);
    saving = false;
    return 0;
}

void made_save(void)
{
#ifndef __EMSCRIPTEN__
    if (used <= on_card || saving)
        return;
    Tail * t = malloc(sizeof(*t) + used - on_card);
    if (!t)
        return;
    t->n = used - on_card, t->fresh = on_card == 0;
    memcpy(t->d, all + on_card, t->n);
    on_card = used;
    saving = true;
    if (!plat_thread("made", save_worker, t, PLAT_BACKGROUND))
        save_worker(t);
#endif
}

void made_forget(void)
{
    char path[600];
    used = on_card = 0, count = 0;
    if (slot)
        memset(slot, 0, slots * sizeof(*slot));
    looked = true;
    made_path(path, sizeof(path), "");
    remove(path);
}
