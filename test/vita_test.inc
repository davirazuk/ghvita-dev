// Tests on an emulated Vita only (cmake -DGHV_VITATEST=ON): never in a release. ux0:data/ghvita/test.txt is read at
// start-up: NAME=value lines are the environment (GHV_SONG, GHV_AUTOPLAY, GHV_SCREEN... as on the PC), the rest is a
// script: "<frame> press cross", "<frame> release cross", "<frame> shot name" (raw RGBA into ux0:data/ghvita/shots),
// "<frame> audiofail", "<frame> quit"
#include <stdlib.h>
#include <psp2/kernel/clib.h>
typedef struct { int frame; char what[12], arg[40]; } TestLine;
static void card_end(void);          // (vita_card.inc)
static TestLine tl[512];
static int tl_n, tl_at, test_frame, test_audio_fail;
static uint32_t test_held;
static char test_shot[40];

void vtest_memory(const char * when);
static void vtest_files(void);

static void vtest_load(void)
{
    FILE * f = fopen(DATA_DIR "test.txt", "r");
    char line[600];
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char * eq = strchr(line, '=');
        if (line[0] == 'G' && eq) {
            *eq = 0;
            setenv(line, eq + 1, 1);
        } else if (tl_n < 512 && sscanf(line, "%d %11s %39s", &tl[tl_n].frame, tl[tl_n].what, tl[tl_n].arg) >= 2)
            tl_n++;
    }
    if (f)
        fclose(f);
    sceIoMkdir(DATA_DIR "shots", 0777);
}

static void vtest_poll(Pad * pad)
{
    static const struct { const char * n; uint32_t b; } nm[] = {{"up", BTN_UP}, {"down", BTN_DOWN}, {"left", BTN_LEFT},
        {"right", BTN_RIGHT}, {"cross", BTN_CROSS}, {"circle", BTN_CIRCLE}, {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE},
        {"l", BTN_L}, {"r", BTN_R}, {"start", BTN_START}, {"select", BTN_SELECT}};
    test_frame++;
    while (tl_at < tl_n && tl[tl_at].frame <= test_frame) {
        TestLine * t = &tl[tl_at++];
        uint32_t b = 0;
        for (size_t i = 0; i < sizeof(nm) / sizeof(nm[0]); i++)
            if (!strcmp(nm[i].n, t->arg))
                b = nm[i].b;
        if (!strcmp(t->what, "press"))
            test_held |= b;
        else if (!strcmp(t->what, "release"))
            test_held &= ~b;
        else if (!strcmp(t->what, "shot"))
            snprintf(test_shot, sizeof(test_shot), "%s", t->arg);
        else if (!strcmp(t->what, "audiofail"))
            test_audio_fail = 1;
        else if (!strcmp(t->what, "quit")) {
            plat_log("test: the end at frame %d", test_frame);
            card_end();
            log_write_out();
            sceKernelExitProcess(0);
        }
    }
    pad->buttons |= test_held;
}

static void vtest_swap(void)
{
    if (test_frame % 60 == 0)
        plat_log("test: frame %d at %.1f s", test_frame, plat_now_us() / 1e6);
    if (test_frame == 1 || test_frame == 120 || test_frame % 900 == 0)
        vtest_memory("in a frame");
    if (!test_shot[0])
        return;
    // what's on the screen now (the frame before this one), out of the display's own buffer
    static uint8_t px[SCREEN_W * SCREEN_H * 4];
    SceDisplayFrameBuf fb;
    memset(&fb, 0, sizeof(fb));
    fb.size = sizeof(fb);
    int r = sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    if (r < 0 || !fb.base)
        r = sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_IMMEDIATE);
    if (fb.base)
        for (int y = 0; y < SCREEN_H; y++)
            memcpy(px + y * SCREEN_W * 4, (const uint8_t *)fb.base + (size_t)y * fb.pitch * 4, SCREEN_W * 4);
    plat_log("test: screen %08x at %p, %dx%d", r, fb.base, (int)fb.width, (int)fb.height);
    char p[128];
    snprintf(p, sizeof(p), DATA_DIR "shots/%s.raw", test_shot);
    SceUID f = sceIoOpen(p, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (f >= 0) {
        sceIoWrite(f, px, sizeof(px));
        sceIoClose(f);
    }
    plat_log("test: shot %s", test_shot);
    test_shot[0] = 0;
}

// The emulator doesn't count vitaGL's pools (sceClibMspaceMallocStats does nothing there): counted here, so vglMemFree and
// the game's own checks see what's really left. Pools in the order they're made: cdram, ram, phycont
void * __real_sceClibMspaceCreate(void * base, uint32_t size);
void * __real_sceClibMspaceMalloc(void * m, uint32_t n);
void * __real_sceClibMspaceCalloc(void * m, uint32_t k, uint32_t n);
void * __real_sceClibMspaceMemalign(void * m, uint32_t a, uint32_t n);
void * __real_sceClibMspaceRealloc(void * m, void * p, uint32_t n);
void __real_sceClibMspaceFree(void * m, void * p);
static struct { void * m; long long cap, used, peak; int n, fails; } tp[4];
static int tp_n;
static pthread_mutex_t tp_lock = PTHREAD_MUTEX_INITIALIZER;
// (each block's size kept in a table of its own: an open-addressed hash by address)
#define TB 65536
static struct { uint32_t p, n; } tb[TB];

static int tp_of(const void * m)
{
    for (int i = 0; i < tp_n; i++)
        if (tp[i].m == m)
            return i;
    return -1;
}

static void tp_add(void * m, void * p, uint32_t n)
{
    pthread_mutex_lock(&tp_lock);
    int i = tp_of(m);
    if (i >= 0 && !p)
        tp[i].fails++;
    if (i >= 0 && p) {
        n = (n + 23) & ~7u;
        tp[i].used += n, tp[i].n++;
        if (tp[i].used > tp[i].peak)
            tp[i].peak = tp[i].used;
        for (uint32_t h = ((uint32_t)p >> 4) * 2654435761u >> 16, k = 0; k < TB; k++, h = (h + 1) % TB)
            if (tb[h].p < 2) {
                tb[h].p = (uint32_t)p, tb[h].n = n;
                break;
            }
    }
    pthread_mutex_unlock(&tp_lock);
}

static void tp_del(void * m, void * p)
{
    pthread_mutex_lock(&tp_lock);
    int i = tp_of(m);
    if (i >= 0 && p)
        for (uint32_t h = ((uint32_t)p >> 4) * 2654435761u >> 16, k = 0; k < TB && tb[h].p; k++, h = (h + 1) % TB)
            if (tb[h].p == (uint32_t)p) {
                tp[i].used -= tb[h].n, tp[i].n--;
                tb[h].p = 1;            // (gone, the chain goes on)
                break;
            }
    pthread_mutex_unlock(&tp_lock);
}

void * __wrap_sceClibMspaceCreate(void * base, uint32_t size)
{
    void * m = __real_sceClibMspaceCreate(base, size);
    if (tp_n < 4)
        tp[tp_n].m = m, tp[tp_n++].cap = size;
    return m;
}
void * __wrap_sceClibMspaceMalloc(void * m, uint32_t n) { void * p = __real_sceClibMspaceMalloc(m, n); tp_add(m, p, n); return p; }
void * __wrap_sceClibMspaceCalloc(void * m, uint32_t k, uint32_t n) { void * p = __real_sceClibMspaceCalloc(m, k, n); tp_add(m, p, k * n); return p; }
void * __wrap_sceClibMspaceMemalign(void * m, uint32_t a, uint32_t n) { void * p = __real_sceClibMspaceMemalign(m, a, n); tp_add(m, p, n + a); return p; }
void * __wrap_sceClibMspaceRealloc(void * m, void * o, uint32_t n)
{
    void * p = __real_sceClibMspaceRealloc(m, o, n);
    if (p)
        tp_del(m, o);
    tp_add(m, p, n);
    return p;
}
void __wrap_sceClibMspaceFree(void * m, void * p) { tp_del(m, p); __real_sceClibMspaceFree(m, p); }
void __wrap_sceClibMspaceMallocStats(void * m, SceClibMspaceStats * st)
{
    int i = tp_of(m);
    memset(st, 0, sizeof(*st));
    if (i >= 0)
        st->capacity = (SceSize)tp[i].cap, st->current_in_use = (SceSize)tp[i].used, st->peak_in_use = (SceSize)tp[i].peak;
}

#include <malloc.h>
#include <psp2/kernel/sysmem.h>
void vtest_memory(const char * when)
{
    SceKernelFreeMemorySizeInfo mi;
    memset(&mi, 0, sizeof(mi));
    mi.size = sizeof(mi);
    sceKernelGetFreeMemorySize(&mi);
    char t[300] = "";
    for (int i = 0; i < tp_n; i++)
        snprintf(t + strlen(t), sizeof(t) - strlen(t), " | pool %d: %d of %d MB, peak %d, %d blocks, %d refused", i, (int)(tp[i].used >> 20),
                 (int)(tp[i].cap >> 20), (int)(tp[i].peak >> 20), tp[i].n, tp[i].fails);
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof(ti));
    ti.size = sizeof(ti);
    static int told;
    if (!told++ && sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti) >= 0)
        plat_log("test: the main thread's stack: %d KB", (int)(ti.stackSize >> 10));
    plat_log("test: memory %s: heap %d MB in use; the system has %d KB left%s", when, (int)(mallinfo().uordblks >> 20), (int)(mi.size_user >> 10), t);
}

// a copy into or out of nothing: said, with who asked, instead of taking the game down (the Vita's data abort)
void * __real_sceClibMemcpy(void * d, const void * s, SceSize n);
int __real_sceDmacMemcpy(void * d, const void * s, SceSize n);
void * __real_sceClibMemset(void * d, int c, SceSize n);
static bool bad_ptr(const char * what, const void * d, const void * s, uint32_t n, const void * from)
{
    if ((uint32_t)d > 0x10000 && (uint32_t)s > 0x10000)
        return false;
    static int told;
    if (told++ < 40) {
        plat_log("test: BAD %s of %u bytes: %p <- %p, from %p", what, (unsigned)n, d, s, from);
        vtest_memory("then");
    }
    return true;
}
void * __wrap_sceClibMemcpy(void * d, const void * s, SceSize n)
{
    return n && bad_ptr("sceClibMemcpy", d, s, n, __builtin_return_address(0)) ? d : __real_sceClibMemcpy(d, s, n);
}
int __wrap_sceDmacMemcpy(void * d, const void * s, SceSize n)
{
    return n && bad_ptr("sceDmacMemcpy", d, s, n, __builtin_return_address(0)) ? 0 : __real_sceDmacMemcpy(d, s, n);
}
void * __wrap_sceClibMemset(void * d, int c, SceSize n)
{
    return n && bad_ptr("sceClibMemset", d, (void *)0x20000, n, __builtin_return_address(0)) ? d : __real_sceClibMemset(d, c, n);
}

// GHV_GXTRACE=1: each picture sent and each transfer said before it's done (the last line names the one that died)
#include <psp2/gxm.h>
static int gxt = -1;
#define GXT (gxt < 0 ? (gxt = getenv("GHV_GXTRACE") != NULL) : gxt)
void __real_glCompressedTexImage2D(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void * d);
void __wrap_glCompressedTexImage2D(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei n, const void * d)
{
    if (GXT)
        plat_log("gx: compressed level %d %dx%d fmt %x, %d bytes from %p", l, w, h, f, n, d);
    __real_glCompressedTexImage2D(t, l, f, w, h, b, n, d);
}
int __real_sceGxmTransferCopy(uint32_t w, uint32_t h, uint32_t kv, uint32_t km, SceGxmTransferColorKeyMode km2, SceGxmTransferFormat sf, SceGxmTransferType st,
                              const void * sa, uint32_t sx, uint32_t sy, int32_t ss, SceGxmTransferFormat df, SceGxmTransferType dt, void * da, uint32_t dx,
                              uint32_t dy, int32_t ds, SceGxmSyncObject * so, uint32_t fl, const SceGxmNotification * no);
int __wrap_sceGxmTransferCopy(uint32_t w, uint32_t h, uint32_t kv, uint32_t km, SceGxmTransferColorKeyMode km2, SceGxmTransferFormat sf, SceGxmTransferType st,
                              const void * sa, uint32_t sx, uint32_t sy, int32_t ss, SceGxmTransferFormat df, SceGxmTransferType dt, void * da, uint32_t dx,
                              uint32_t dy, int32_t ds, SceGxmSyncObject * so, uint32_t fl, const SceGxmNotification * no)
{
    if (GXT)
        plat_log("gx: transfer %ux%u fmt %x type %x stride %d %p -> fmt %x type %x stride %d %p", (unsigned)w, (unsigned)h, sf, st, (int)ss, sa, df, dt, (int)ds, da);
    if (!sa || !da) {
        plat_log("test: BAD transfer %p -> %p, from %p", sa, da, __builtin_return_address(0));
        return 0;
    }
    return __real_sceGxmTransferCopy(w, h, kv, km, km2, sf, st, sa, sx, sy, ss, df, dt, da, dx, dy, ds, so, fl, no);
}

// GHV_FILESTRESS=1: four threads opening, reading and closing files as fast as they can; each file's first bytes are
// known. GHV_NOFILELOCK=1: with the C library as it comes
static volatile int fs_bad, fs_none, fs_did, fs_left;
static int fs_thread(void * arg)
{
    static const char * const f[4][2] = {{"app0:assets/sfx/miss.ogg", "OggS"}, {"app0:assets/font_display.png", "\x89PNG"},
                                         {"app0:assets/game.txt", 0}, {"app0:assets/bg_title.jpg", "\xff\xd8\xff"}};
    int me = (int)(intptr_t)arg;
    for (int i = 0; i < 1500; i++) {
        FILE * h = fopen(f[me][0], "rb");
        if (!h) {
            fs_none++;
            continue;
        }
        char b[2048];
        size_t n = fread(b, 1, sizeof(b), h);
        if (f[me][1] && (n < 4 || memcmp(b, f[me][1], 3)))
            fs_bad++;
        fclose(h);
        fs_did++;
    }
    fs_left--;
    return 0;
}

static void vtest_files(void)
{
    if (!getenv("GHV_FILESTRESS"))
        return;
    if (getenv("GHV_NOFILELOCK"))
        files_on = false;
    fs_left = 4;
    for (int i = 0; i < 4; i++)
        plat_thread("files", fs_thread, (void *)(intptr_t)i, i % 3);
    for (int i = 0; i < 400 && fs_left > 0; i++)
        sceKernelDelayThread(50000);
    plat_log("test: files %s the lock: %d read, %d not opened, %d with another's bytes, %d threads never came back", files_on ? "with" : "without", fs_did, fs_none, fs_bad, fs_left);
    log_write_out();
    sceKernelExitProcess(0);
}
