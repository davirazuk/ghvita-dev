// A slow memory card for the emulated Vita, at the system's own calls: what each costs (GHV_SLOWCARD="open look trip MB/s entry", microseconds and
// megabytes a second; an SD2Vita: "4000 2500 60 18 120"), one at a time as a card has it, and every one of them written down with its time in
// ux0:data/ghvita/io.txt when the test ends (GHV_IOLOG=1). Only in a test build (GHV_VITATEST); tools/vita_io.py reads the list
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
enum { IO_OPEN, IO_NONE, IO_CLOSE, IO_READ, IO_WRITE, IO_LOOK, IO_LIST, IO_ENTRY, IO_CHANGE, IO_SAY };
typedef struct { uint32_t t; uint32_t n; uint32_t name; uint8_t kind, thread; } IoEvent;
static struct {
    int on;                     // 0 not asked yet, 1 yes, -1 no
    float open, look, trip, mbs, entry;
    SceUID lock;
    IoEvent * ev;
    int n;
    char * names;
    uint32_t used;
    struct { SceUID fd; uint32_t name; } fds[128];
    SceUID threads[32];
} card;
enum { CARD_EV = 60000, CARD_NAMES = 1500000 };

static uint32_t card_name(const char * s, int l)
{
    if (!card.names || card.used + (uint32_t)l + 1 > CARD_NAMES)
        return 0;
    const uint32_t at = card.used;
    memcpy(card.names + at, s, (size_t)l), card.names[at + l] = 0;
    card.used += (uint32_t)l + 1;
    return at;
}

static void card_note(int kind, uint32_t name, uint32_t n)
{
    if (!card.ev || card.n >= CARD_EV)
        return;
    const SceUID me = sceKernelGetThreadId();
    int k = 0;
    while (k < 31 && card.threads[k] && card.threads[k] != me)
        k++;
    card.threads[k] = me;
    card.ev[card.n++] = (IoEvent){(uint32_t)sceKernelGetProcessTimeWide(), n, name, (uint8_t)kind, (uint8_t)k};
}

static bool card_in(void)
{
    if (card.on <= 0)
        return false;
    sceKernelLockMutex(card.lock, 1, NULL);
    return true;
}

static void card_out(float us)
{
    if (us >= 30)
        sceKernelDelayThread((SceUInt)us);
    sceKernelUnlockMutex(card.lock, 1);
}

// (after the test's own switches are read)
static void card_start(void)
{
    const char * s = getenv("GHV_SLOWCARD");
    if (!s && !getenv("GHV_IOLOG")) {
        card.on = -1;
        return;
    }
    if (s)
        sscanf(s, "%f %f %f %f %f", &card.open, &card.look, &card.trip, &card.mbs, &card.entry);
    if (getenv("GHV_IOLOG")) {
        card.names = malloc(CARD_NAMES), card.ev = malloc(CARD_EV * sizeof(IoEvent));
        card.used = 1;
        if (card.names)
            card.names[0] = 0;
    }
    card.lock = sceKernelCreateMutex("card", 0, 0, NULL);
    card.on = 1;
}

static void card_say(const char * line, int n)
{
    if (card_in()) {
        while (n > 0 && line[n - 1] == '\n')
            n--;
        card_note(IO_SAY, card_name(line, n < 160 ? n : 160), 0);
        card_out(0);
    }
}

static void card_end(void)
{
    if (card.on <= 0 || !card.ev)
        return;
    card.on = -1;
    static const char * kinds[] = {"open", "none", "close", "read", "write", "look", "list", "entry", "change", "say"};
    FILE * f = fopen("ux0:data/ghvita/io.txt", "w");
    if (!f)
        return;
    setvbuf(f, NULL, _IOFBF, 65536);
    for (int i = 0; i < card.n; i++)
        fprintf(f, "%u.%06u %d %s %u %s\n", (unsigned)(card.ev[i].t / 1000000), (unsigned)(card.ev[i].t % 1000000), card.ev[i].thread, kinds[card.ev[i].kind], (unsigned)card.ev[i].n,
                card.names ? card.names + card.ev[i].name : "");
    fclose(f);
}

static void card_fd(SceUID fd, uint32_t name)
{
    for (int i = 0; i < 128; i++)
        if (!card.fds[i].fd) {
            card.fds[i].fd = fd, card.fds[i].name = name;
            return;
        }
}

static uint32_t card_of(SceUID fd, bool gone)
{
    for (int i = 0; i < 128; i++)
        if (card.fds[i].fd == fd) {
            if (gone)
                card.fds[i].fd = 0;
            return card.fds[i].name;
        }
    return 0;
}

#define CARD_CALL(type, fn, params, args, kind_, name_, n_, cost, after)                                                  \
    type __real_##fn params;                                                                                              \
    type __wrap_##fn params                                                                                               \
    {                                                                                                                     \
        if (!card_in())                                                                                                   \
            return __real_##fn args;                                                                                      \
        const type r = __real_##fn args;                                                                                  \
        const uint32_t name = (name_);                                                                                    \
        card_note(kind_, name, (uint32_t)(n_));                                                                           \
        after;                                                                                                            \
        card_out(cost);                                                                                                   \
        return r;                                                                                                         \
    }

#define CARD_BYTES(r) ((r) > 0 ? (r) : 0)
#define CARD_TIME(r) (card.trip + (card.mbs > 0 ? CARD_BYTES(r) / card.mbs : 0))
#define CARD_STR(s) card_name(s, (int)strlen(s))
CARD_CALL(SceUID, sceIoOpen, (const char * file, int flags, int mode), (file, flags, mode), r >= 0 ? IO_OPEN : IO_NONE, CARD_STR(file), 0, card.open, if (r >= 0) card_fd(r, name))
CARD_CALL(int, sceIoClose, (SceUID fd), (fd), IO_CLOSE, card_of(fd, true), 0, 0, (void)0)
CARD_CALL(SceSSize, sceIoRead, (SceUID fd, void * b, SceSize n), (fd, b, n), IO_READ, card_of(fd, false), CARD_BYTES(r), CARD_TIME(r), (void)0)
CARD_CALL(SceSSize, sceIoPread, (SceUID fd, void * b, SceSize n, SceOff at), (fd, b, n, at), IO_READ, card_of(fd, false), CARD_BYTES(r), CARD_TIME(r), (void)0)
CARD_CALL(SceSSize, sceIoWrite, (SceUID fd, const void * b, SceSize n), (fd, b, n), IO_WRITE, card_of(fd, false), CARD_BYTES(r), CARD_TIME(r) * 1.5f, (void)0)
CARD_CALL(int, sceIoGetstat, (const char * file, SceIoStat * st), (file, st), IO_LOOK, CARD_STR(file), r >= 0, card.look, (void)0)
CARD_CALL(SceUID, sceIoDopen, (const char * dir), (dir), IO_LIST, CARD_STR(dir), r >= 0, card.open, if (r >= 0) card_fd(r, name))
CARD_CALL(int, sceIoDread, (SceUID fd, SceIoDirent * e), (fd, e), IO_ENTRY, card_of(fd, false), r > 0, card.entry, (void)0)
CARD_CALL(int, sceIoDclose, (SceUID fd), (fd), IO_CLOSE, card_of(fd, true), 0, 0, (void)0)
CARD_CALL(int, sceIoRemove, (const char * file), (file), IO_CHANGE, CARD_STR(file), r >= 0, card.open, (void)0)
CARD_CALL(int, sceIoRename, (const char * from, const char * to), (from, to), IO_CHANGE, CARD_STR(from), r >= 0, card.open * 2, (void)0)
CARD_CALL(int, sceIoMkdir, (const char * dir, SceMode mode), (dir, mode), IO_CHANGE, CARD_STR(dir), r >= 0, card.open, (void)0)
