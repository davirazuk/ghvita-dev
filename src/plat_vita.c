// The Vita: vitaGL on the screen, SceCtrl/SceTouch/SceMotion for input, a SceAudioOut port fed by a high-priority
// thread, and the CPU/GPU clocks by what's on screen (menus run slower to save battery).
#include <psp2/audioin.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/sysmem.h>      // (sceKernelGetModel: some versions of the SDK have it along with another, some not)
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/motion.h>
#include <psp2/audioout.h>
#include <psp2/power.h>
#include <psp2/display.h>
#include <psp2/rtc.h>
#include <time.h>
#include <psp2/apputil.h>
#include <psp2/appmgr.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <psp2/sysmodule.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/ime_dialog.h>
#include <psp2/common_dialog.h>
#include <vitaGL.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <psp2/io/devctl.h>
#include <vitasdk/utils.h>
#include "plat.h"

// (the Vita's own screen is a frame behind at most, and what its players have got used to stays as it is)
int plat_picture_lag_ms(void)
{
    return 0;
}

int plat_full_screen(int to) { (void)to; return -1; }
int plat_smooth(int to) { (void)to; return -1; }
int plat_screen_mode(int to, char * name, size_t size) { (void)to, (void)name, (void)size; return -1; }
int plat_mics(int i, char * name, size_t size) { (void)i, (void)name, (void)size; return 0; }
void plat_mic_pick(const char * name) { (void)name; }

const char * plat_language(void)
{
    int is = 1;
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &is);
    static const char * const code[] = {"ja", "en", "fr", "es", "de", "it", "nl", "pt", "ru", "ko", "zh", "zh", "fi", "sv", "da", "no", "pl", "pt", "en", "tr"};
    return is >= 0 && is < (int)(sizeof(code) / sizeof(code[0])) ? code[is] : "";
}

// The Vita's C library is built for programs of one thread: every lock in its stdio is an empty word (newlib's
// sys/lock.h without _RETARGETABLE_LOCKING). Two threads opening a file in the same instant - a decoder and the loader,
// the sounds and the menus - were given the same FILE: one read the other's file, both freed its buffer, and the heap
// went, and the game some time after. The lock it's missing, round the one thing they share: taking a free FILE
static SceKernelLwMutexWork files_lock;
static bool files_on;
FILE * __real___sfp(struct _reent * r);
FILE * __wrap___sfp(struct _reent * r)
{
    if (!files_on)
        return __real___sfp(r);
    sceKernelLockLwMutex(&files_lock, 1, NULL);
    FILE * f = __real___sfp(r);
    sceKernelUnlockLwMutex(&files_lock, 1);
    return f;
}

long long plat_free_bytes(void)
{
    SceIoDevInfo info;
    memset(&info, 0, sizeof(info));
    return sceIoDevctl("ux0:", 0x3001, NULL, 0, &info, sizeof(info)) < 0 ? -1 : (long long)info.free_size;
}

#define DATA_DIR "ux0:data/ghvita/"
#define AUDIO_GRAIN 512

unsigned int _newlib_heap_size_user = 112 * 1024 * 1024;     // (the 16 MB more: from vitaGL's pool, below)
unsigned int sceUserMainThreadStackSize = 1024 * 1024;       // (256 KB otherwise, over which nothing says a word)

static int64_t start_us;

// ---- the log (LOG_TEST: this part alone, run on a PC by test/vita_log_test.c)
// Lines wait in memory; a thread of its own puts them on the card every 2 s, opening the file, adding to it and CLOSING
// it. It was a file kept open the whole run and flushed: the card's file system notes a file's size as it's closed, so
// after a crash, or the game closed from the bubble, log.txt was there with nothing in it (seen on the user's card: 0
// bytes after a run whose settings, saved 4 minutes in, were there). The game's own thread never waits for the card.
static char log_buf[24576];
static int log_len, log_lost;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER, log_file_lock = PTHREAD_MUTEX_INITIALIZER;

static void log_write_out(void)
{
    static char out[sizeof(log_buf)];
    pthread_mutex_lock(&log_file_lock);
    pthread_mutex_lock(&log_lock);
    const int n = log_len;
    memcpy(out, log_buf, n);
    pthread_mutex_unlock(&log_lock);
    if (n > 0) {
        int done = 0;
        SceUID f = sceIoOpen(DATA_DIR "log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
        if (f >= 0) {
            done = sceIoWrite(f, out, n);
            sceIoClose(f);
        }
        if (done > 0) {
            // (what came in meanwhile, or didn't fit on the card, stays for the next time)
            pthread_mutex_lock(&log_lock);
            memmove(log_buf, log_buf + done, log_len - done);
            log_len -= done;
            pthread_mutex_unlock(&log_lock);
        }
    }
    pthread_mutex_unlock(&log_file_lock);
}

static int log_thread(SceSize args, void * argp)
{
    (void)args, (void)argp;
    for (;;) {
        sceKernelDelayThread(2000000);
        log_write_out();
    }
    return 0;
}

static void log_start(void)
{
    // above the game's workers for the moment it takes (it mostly waits for the card), under the sound; not on the
    // game's own core
    SceUID th = sceKernelCreateThread("log", log_thread, 90, 0x4000, 0, 0x40000, NULL);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);
}

#ifdef GHV_VITATEST
static void card_say(const char * line, int n);
#endif

void plat_log(const char * fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int)sizeof(line) - 2)
        n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    pthread_mutex_lock(&log_lock);
    if (log_lost && log_len + n + 48 <= (int)sizeof(log_buf)) {
        log_len += snprintf(log_buf + log_len, 48, "log: %d lines left out\n", log_lost);
        log_lost = 0;
    }
    if (log_len + n <= (int)sizeof(log_buf)) {
        memcpy(log_buf + log_len, line, n);
        log_len += n;
    } else
        log_lost++;
    pthread_mutex_unlock(&log_lock);
#ifdef GHV_VITATEST
    card_say(line, n);
    if (!getenv("GHV_IOLOG"))
        log_write_out();        // (tests: every line on the card before the next thing happens)
#endif
}
// ---- the log's end

void plat_wait_asset(const char * path) { (void)path; }
bool plat_asset_here(const char * path) { (void)path; return true; }
bool plat_disc_pick(char * path, int size) { (void)path; (void)size; return false; }   // (the card's root is looked at)
bool plat_disc_remove(const char * path) { return sceIoRemove(path) >= 0; }

#ifdef GHV_VITATEST
#include "../test/vita_test.inc"
#include "../test/vita_card.inc"
#endif

void plat_init(void)
{
    files_on = sceKernelCreateLwMutex(&files_lock, "files", 2 /* the same thread again */, 0, NULL) >= 0;     // (before any thread)
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(DATA_DIR, 0777);
    sceIoMkdir(DATA_DIR "songs", 0777);
    // the last run's log kept beside this one's (a freeze or a crash, then a restart, wrote over what said why)
    sceIoRemove(DATA_DIR "log_prev.txt");
    sceIoRename(DATA_DIR "log.txt", DATA_DIR "log_prev.txt");
    log_start();
#ifdef GHV_VITATEST
    vtest_load();
    card_start();
#endif

    SceAppUtilInitParam init_param;
    SceAppUtilBootParam boot_param;
    memset(&init_param, 0, sizeof(init_param));
    memset(&boot_param, 0, sizeof(boot_param));
    sceAppUtilInit(&init_param, &boot_param);

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);
    sceMotionStartSampling();
    plat_set_perf(1);

    // 2x MSAA keeps the highway's far lines and the gem rims from crawling
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x10000);      // core 0: the game's own
    // What a frame's draws copy: vitaGL keeps 32 MB for it, three frames' worth. The band's poses go in buffers of their
    // own now (band3d.c, pose_stream) and a frame copies half a megabyte at most
    vglSetCircularPoolSize(12 * 1024 * 1024);
    vglInitExtended(0, SCREEN_W, SCREEN_H, 8 * 1024 * 1024, SCE_GXM_MULTISAMPLE_2X);
    vglSetupRuntimeShaderCompiler(SHARK_OPT_UNSAFE, SHARK_ENABLE, SHARK_ENABLE, SHARK_ENABLE);
    vglWaitVblankStart(GL_TRUE);
#ifdef GHV_VITATEST
    vtest_memory("after vitaGL");
    vtest_files();
#endif
    start_us = sceKernelGetProcessTimeWide();
}

void plat_quit(void)
{
    plat_log("the game closed by itself (no crash)");
    log_write_out();
    sceKernelExitProcess(0);
}

int64_t plat_now_us(void)
{
    return (int64_t)sceKernelGetProcessTimeWide() - start_us;
}

static float stick(unsigned char v)
{
    float f = (v - 127.5f) / 127.5f;
    if (fabsf(f) < 0.15f)
        return 0;
    return f;
}

// The controllers: the Vita's own buttons (port 0), and ports 1-4: a PS TV's DualShocks, or whatever a plugin puts there
// (a pad over Bluetooth, a guitar through an adapter). Any of them can be set up as a guitar (Controllers), kept in
// controllers.txt: a button by its bit ("b4"), a stick's axis by its number and side ("a2+@128": rx up from 128)
typedef struct { uint8_t kind, idx, dir; int16_t rest; } VBind;
static const char * const vcb_names[CB_COUNT] = {"green", "red", "yellow", "blue", "orange", "down", "up", "star", "whammy", "start"};
static struct {
    bool on, bound;
    VBind map[CB_COUNT];
    SceCtrlData now;
    uint32_t cap_b;
    uint8_t cap_a[4];
    bool cap_held[4];
} vp[5];
static bool vquiet;
static bool vsong;              // in a song (plat_song_keys): a set-up guitar plays its frets, not menus
static int vnew = -1;
static const struct { unsigned int sce; uint32_t bit; } vmap[] = {
    {SCE_CTRL_UP, BTN_UP}, {SCE_CTRL_DOWN, BTN_DOWN}, {SCE_CTRL_LEFT, BTN_LEFT}, {SCE_CTRL_RIGHT, BTN_RIGHT},
    {SCE_CTRL_CROSS, BTN_CROSS}, {SCE_CTRL_CIRCLE, BTN_CIRCLE}, {SCE_CTRL_SQUARE, BTN_SQUARE},
    {SCE_CTRL_TRIANGLE, BTN_TRIANGLE}, {SCE_CTRL_LTRIGGER, BTN_L}, {SCE_CTRL_RTRIGGER, BTN_R},
    {SCE_CTRL_L1, BTN_L}, {SCE_CTRL_R1, BTN_R},             // (a DualShock's L1 and R1 as the Vita's L and R)
    {SCE_CTRL_START, BTN_START}, {SCE_CTRL_SELECT, BTN_SELECT},
};

static uint8_t vaxis(const SceCtrlData * c, int a)
{
    return a == 0 ? c->lx : a == 1 ? c->ly : a == 2 ? c->rx : c->ry;
}

static float vbind_amount(int port, const VBind * b)
{
    if (b->kind == 1)
        return vp[port].now.buttons & (1u << b->idx) ? 1 : 0;
    if (b->kind == 3) {
        int v = vaxis(&vp[port].now, b->idx) - b->rest, room = b->dir == 1 ? 255 - b->rest : b->rest;
        float f = (b->dir == 1 ? v : -v) / (float)(room > 20 ? room : 20);
        return f < 0 ? 0 : f > 1 ? 1 : f;
    }
    return 0;
}

static bool vbind_parse(const char * t, VBind * b)
{
    memset(b, 0, sizeof(*b));
    int i, r = 128;
    char c;
    if (sscanf(t, "b%d", &i) == 1 && i >= 0 && i < 32) {
        b->kind = 1;
        b->idx = (uint8_t)i;
        return true;
    }
    if (sscanf(t, "a%d%c@%d", &i, &c, &r) >= 2 && i >= 0 && i < 4 && (c == '+' || c == '-')) {
        b->kind = 3;
        b->idx = (uint8_t)i;
        b->dir = c == '+' ? 1 : 2;
        b->rest = (int16_t)(r < 0 ? 0 : r > 255 ? 255 : r);
        return true;
    }
    return false;
}

static bool vloaded;

static void vctrl_load(void)
{
    if (vloaded)
        return;
    vloaded = true;
    char path[256], line[512];
    snprintf(path, sizeof(path), "%scontrollers.txt", DATA_DIR);
    FILE * f = fopen(path, "r");
    while (f && fgets(line, sizeof(line), f)) {
        int port;
        char * t1 = strchr(line, '\t'), * t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2 || sscanf(line, "vita_port%d", &port) != 1 || port < 0 || port > 4)
            continue;
        char * tok = strtok(t2 + 1, " \r\n");
        while (tok) {
            char * eq = strchr(tok, '=');
            if (eq) {
                *eq = 0;
                for (int k = 0; k < CB_COUNT; k++)
                    if (!strcmp(tok, vcb_names[k]) && vbind_parse(eq + 1, &vp[port].map[k]))
                        vp[port].bound = true;
            }
            tok = strtok(NULL, " \r\n");
        }
    }
    if (f)
        fclose(f);
}

void plat_ctrl_save(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%scontrollers.txt", DATA_DIR);
    FILE * f = fopen(path, "w");
    if (!f)
        return;
    for (int p = 0; p < 5; p++) {
        if (!vp[p].bound)
            continue;
        fprintf(f, "vita_port%d\t%s\t", p, p ? "External controller" : "Vita buttons");
        for (int b = 0; b < CB_COUNT; b++) {
            const VBind * m = &vp[p].map[b];
            if (m->kind == 1)
                fprintf(f, "%s=b%d ", vcb_names[b], m->idx);
            else if (m->kind == 3)
                fprintf(f, "%s=a%d%c@%d ", vcb_names[b], m->idx, m->dir == 1 ? '+' : '-', m->rest);
        }
        fprintf(f, "\n");
    }
    fclose(f);
}

// the API's devices are the connected ports in order, the Vita's own first
static int vport_of(int dev)
{
    for (int p = 0; p < 5; p++)
        if (vp[p].on && dev-- == 0)
            return p;
    return -1;
}

int plat_ctrl_count(void)
{
    int n = 0;
    for (int p = 0; p < 5; p++)
        n += vp[p].on;
    return n;
}

const char * plat_ctrl_name(int dev)
{
    static char names[5][40];
    int p = vport_of(dev);
    if (p < 0)
        return "";
    if (!p)
        return "Vita buttons";
    snprintf(names[p], sizeof(names[p]), "Controller on port %d", p);
    return names[p];
}

int plat_ctrl_kind(int dev)
{
    return vport_of(dev) == 0 ? 3 : 0;
}

bool plat_ctrl_pad(int dev)
{
    (void)dev;
    return false;
}

bool plat_ctrl_bound(int dev)
{
    int p = vport_of(dev);
    return p >= 0 && vp[p].bound;
}

bool plat_pad_bound(int dev)
{
    (void)dev;
    return false;
}

void plat_pad_forget(int dev)
{
    (void)dev;
}

void plat_pad_capture_reset(int dev)
{
    (void)dev;
}

bool plat_pad_capture(int dev, char * what, int size)
{
    (void)dev;
    if (what && size)
        what[0] = 0;
    return false;
}

void plat_pad_set(int dev, int lane, const char * what)
{
    (void)dev;
    (void)lane;
    (void)what;
}

void plat_ctrl_quiet(bool on)
{
    vquiet = on;
}

int plat_ctrl_new(void)
{
    int n = vnew;
    vnew = -1;
    return n;
}

void plat_ctrl_capture_reset(int dev)
{
    int p = vport_of(dev);
    if (p < 0)
        return;
    vp[p].cap_b = vp[p].now.buttons;
    for (int a = 0; a < 4; a++)
        if (!vp[p].cap_held[a])
            vp[p].cap_a[a] = vaxis(&vp[p].now, a);
}

bool plat_ctrl_capture(int dev, char * what, int size)
{
    int p = vport_of(dev);
    if (p < 0)
        return false;
    uint32_t fresh = vp[p].now.buttons & ~vp[p].cap_b;
    vp[p].cap_b = vp[p].now.buttons;
    if (fresh) {
        snprintf(what, size, "b%d", __builtin_ctz(fresh));
        return true;
    }
    for (int a = 0; a < 4; a++) {
        int off = vaxis(&vp[p].now, a) - vp[p].cap_a[a];
        if (vp[p].cap_held[a]) {
            if (abs(off) < 24)
                vp[p].cap_held[a] = false;
            continue;
        }
        if (abs(off) > 64) {
            vp[p].cap_held[a] = true;
            snprintf(what, size, "a%d%c@%d", a, off > 0 ? '+' : '-', vp[p].cap_a[a]);
            return true;
        }
    }
    return false;
}

void plat_ctrl_set(int dev, int bind, const char * what)
{
    int p = vport_of(dev);
    if (p < 0 || bind < 0 || bind >= CB_COUNT)
        return;
    if (!what || !vbind_parse(what, &vp[p].map[bind]))
        memset(&vp[p].map[bind], 0, sizeof(vp[p].map[bind]));
    vp[p].bound = false;
    for (int b = 0; b < CB_COUNT; b++)
        vp[p].bound |= vp[p].map[b].kind != 0;
}

void plat_ctrl_forget(int dev)
{
    int p = vport_of(dev);
    if (p < 0)
        return;
    memset(vp[p].map, 0, sizeof(vp[p].map));
    vp[p].bound = false;
}

void plat_ctrl_restore(int dev)
{
    // every port's set-up read again from the card (only this one has changed since)
    (void)dev;
    for (int p = 0; p < 5; p++) {
        memset(vp[p].map, 0, sizeof(vp[p].map));
        vp[p].bound = false;
    }
    vloaded = false;
    vctrl_load();
}

// the players' seats (see plat.h): the Vita's own buttons are one, each controller paired with it another. (With one controller there was never a
// second player: only the controllers were counted, and one isn't two)
static int seat_mode, vseat[5], vlast;      // (vlast: the port last pressed, 0 the Vita's own)
static int8_t seat_who[4] = {0, 1, 2, 3};
static Pad extra_pad[3];

// a PlayStation TV has no buttons of its own: its first controller answers on port 0 as well as on 1
static bool vita_tv(void)
{
    static int v = -1;
    if (v < 0)
        v = sceKernelGetModel() == SCE_KERNEL_MODEL_VITATV;
    return v;
}

bool plat_pad_last(void)
{
    return true;
}

bool plat_seat_there(int s)
{
    for (int p = 0; p < 5; p++)
        if (vp[p].on && vseat[p] == s)
            return true;
    return false;
}

static void seat_give(int p)
{
    vseat[p] = -1;
    for (int k = 1; k < 4 && vseat[p] < 0; k++) {
        bool taken = false;
        for (int q = 0; q < 5; q++)
            taken |= q != p && vp[q].on && vseat[q] == k;
        if (!taken)
            vseat[p] = k;
    }
}

void plat_seats_open(bool own_joins)
{
    (void)own_joins;
    const int first = vita_tv() ? (vlast > 0 ? vlast : 1) : vlast;
    for (int p = 0; p < 5; p++)
        vseat[p] = p == first ? 0 : -1;
    for (int p = 1; p < 5; p++)
        if (p != first && vp[p].on)
            seat_give(p);
    if (vita_tv())
        vseat[0] = vseat[1];
    else if (first)
        seat_give(0);
    if (vseat[0] < 0)
        vseat[0] = 0;
    for (int k = 0; k < 4; k++)
        seat_who[k] = (int8_t)k;
}

void plat_seats(int mode)
{
    seat_mode = mode;
}

void plat_seats_play(const int8_t who[4])
{
    memcpy(seat_who, who, sizeof(seat_who));
}

const char * plat_seat_name(int s)
{
    static char t[24];
    for (int p = 0; p < 5; p++)
        if (vp[p].on && vseat[p] == s) {
            if (!p && !vita_tv())
                return "the Vita's own buttons";
            snprintf(t, sizeof(t), "controller %d", p ? p : 1);
            return t;
        }
    return "";
}

static int seat_player(int s)
{
    return seat_mode == 0 || s < 0 ? 0 : seat_mode == 1 ? s : seat_who[s];
}

bool plat_poll_player(int p, Pad * out)
{
    bool there = false;
    for (int k = 0; k < 4 && p > 0 && p < 4; k++)
        there |= plat_seat_there(k) && seat_player(k) == p;
    if (there)
        *out = extra_pad[p - 1];
    else
        memset(out, 0, sizeof(*out));
    return there;
}

bool plat_poll(Pad * pad)
{
    Pad * const own_pad = pad;
    memset(pad, 0, sizeof(*pad));
    memset(extra_pad, 0, sizeof(extra_pad));
    vctrl_load();
    // which ports have something on them (asked now and then: it's a call into the system)
    static int ask;
    if (ask-- <= 0) {
        ask = 60;
        SceCtrlPortInfo pi;
        memset(&pi, 0, sizeof(pi));
        bool any = sceCtrlGetControllerPortInfo(&pi) >= 0;
        for (int p = 1; p < 5; p++) {
            bool on = any && pi.port[p] != SCE_CTRL_TYPE_UNPAIRED;
            if (on && !vp[p].on && !vp[p].bound) {
                int n = 0;
                for (int q = 0; q < p; q++)
                    n += vp[q].on || !q;
                vnew = n;               // a new one: the game offers to set it up
            }
            const bool came = on && !vp[p].on;
            vp[p].on = on;
            if (came && seat_mode && (vseat[p] < 0 || vseat[p] > 3))
                seat_give(p);           // (one that went and came back is on its port again, and in its seat)
        }
    }
    vp[0].on = true;
    for (int p = 0; p < 5; p++) {
        if (!vp[p].on)
            continue;
        pad = seat_player(vseat[p]) ? &extra_pad[seat_player(vseat[p]) - 1] : own_pad;     // (its player's)
        memset(&vp[p].now, 0, sizeof(vp[p].now));
        if (p == 0)
            sceCtrlPeekBufferPositive(0, &vp[0].now, 1);
        else
            sceCtrlPeekBufferPositiveExt2(p, &vp[p].now, 1);
        if (vquiet && p != 0)
            continue;                   // being set up: nothing to the game (the Vita's own still navigate)
        const SceCtrlData * c = &vp[p].now;
        if (c->buttons)
            vlast = p;
        if (vp[p].bound && !(vquiet && p == 0)) {
            // set up as a guitar: in a song its frets, strum, Star Power and whammy; in a menu the strum moves, green
            // picks, red backs. The Vita's own buttons so set up play only as set up in a song
            float on[CB_COUNT];
            for (int b = 0; b < CB_COUNT; b++)
                on[b] = vbind_amount(p, &vp[p].map[b]);
            if (vsong) {
                for (int f = 0; f < 5; f++)
                    if (on[f] > 0.5f)
                        pad->key_frets |= (uint8_t)(1u << f);
                if (on[CB_UP] > 0.5f)
                    pad->key_strum |= 8;
                if (on[CB_DOWN] > 0.5f)
                    pad->key_strum |= 16;
                if (on[CB_STAR] > 0.5f)
                    pad->buttons |= BTN_SELECT;
                if (vp[p].map[CB_WHAMMY].kind && on[CB_WHAMMY] > fabsf(pad->rx))
                    pad->rx = on[CB_WHAMMY];
                if (vp[p].map[CB_DOWN].kind || vp[p].map[CB_UP].kind)
                    pad->guitar = true;
                if (on[CB_START] > 0.5f || (c->buttons & SCE_CTRL_START))
                    pad->buttons |= BTN_START;
                continue;
            }
            if (p != 0) {
                static const uint32_t menu[CB_COUNT] = {BTN_CROSS, BTN_CIRCLE, BTN_TRIANGLE, BTN_SQUARE, BTN_R, BTN_DOWN,
                                                        BTN_UP, BTN_SELECT, 0, BTN_START};
                for (int b = 0; b < CB_COUNT; b++)
                    if (on[b] > 0.5f)
                        pad->buttons |= menu[b];
                continue;
            }
        }
        for (size_t i = 0; i < sizeof(vmap) / sizeof(vmap[0]); i++)
            if (c->buttons & vmap[i].sce)
                pad->buttons |= vmap[i].bit;
        float sx[4] = {stick(c->lx), stick(c->ly), stick(c->rx), stick(c->ry)};
        if (fabsf(sx[0]) > fabsf(pad->lx)) pad->lx = sx[0];
        if (fabsf(sx[1]) > fabsf(pad->ly)) pad->ly = sx[1];
        if (fabsf(sx[2]) > fabsf(pad->rx)) pad->rx = sx[2];
        if (fabsf(sx[3]) > fabsf(pad->ry)) pad->ry = sx[3];
    }

    pad = own_pad;
#ifdef GHV_VITATEST
    vtest_poll(pad);
#endif
    SceTouchData touch;
    memset(&touch, 0, sizeof(touch));
    sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
    for (unsigned int i = 0; i < touch.reportNum && pad->ntouch < MAX_TOUCH; i++) {
        pad->touch_x[pad->ntouch] = touch.report[i].x * 0.5f;
        pad->touch_y[pad->ntouch] = touch.report[i].y * 0.5f;
        pad->touch_id[pad->ntouch] = touch.report[i].id;
        pad->ntouch++;
    }
    sceTouchPeek(SCE_TOUCH_PORT_BACK, &touch, 1);
    for (unsigned int i = 0; i < touch.reportNum && pad->back_n < 4; i++) {
        pad->back_id[pad->back_n] = touch.report[i].id;
        pad->back_xs[pad->back_n] = touch.report[i].x / 1920.0f;
        pad->back_ys[pad->back_n] = (touch.report[i].y - 108) / 782.0f;
        pad->back_n++;
    }

    SceMotionSensorState motion;
    memset(&motion, 0, sizeof(motion));
    if (sceMotionGetSensorState(&motion, 1) >= 0) {
        pad->accel[0] = motion.accelerometer.x;
        pad->accel[1] = motion.accelerometer.y;
        pad->accel[2] = motion.accelerometer.z;
        pad->has_motion = true;
    }

    // the PS button's quick menu over the app (asked a few times a second)
    static int every;
    static bool overlay;
    if (++every >= 6) {
        every = 0;
        SceAppMgrAppState st;
        memset(&st, 0, sizeof(st));
        overlay = _sceAppMgrGetAppState(&st, sizeof(st), 0x03600011) >= 0 && st.isSystemUiOverlaid;
    }
    pad->overlay = overlay;
    return true;
}

static int perf_level = -1;
static bool menu_busy;
static void clocks(int arm, int bus, int gpu, int xbar);

// downloads unpacking and installing in a menu: noted (menus now run at full clocks anyway, plat_set_perf)
void plat_busy(bool on)
{
    if (on == menu_busy)
        return;
    menu_busy = on;
}

// Battery: a song loads onto eco clocks (333/166 MHz) and stays there, because changing them holds a frame or two up:
// mid-song that was a stutter, and read as a late frame it sent the clocks straight back, so no song ever stayed on eco.
// Now they change where nothing's on the screen to miss, and the frames just after a change aren't judged. A real late
// frame (or the audio falling behind) puts them back at full for the rest of the run, and the next two runs start there.
// Nothing is logged mid-song (a card write could make a frame late): a song's frame times go to the log when it ends or
// pauses.
#define ECO_GRACE 30
static bool eco, trouble;
static int eco_grace, eco_skip;
static int64_t last_swap;
static struct {
    int frames, late, eco_frames, eco_tries, eco_fails;
    int64_t dt_sum, dt_max, busy_sum, busy_max;
} st;

static void clocks(int arm, int bus, int gpu, int xbar)
{
    scePowerSetArmClockFrequency(arm);
    scePowerSetBusClockFrequency(bus);
    scePowerSetGpuClockFrequency(gpu);
    scePowerSetGpuXbarClockFrequency(xbar);
}

// dt: since the frame before, busy: the main thread's part of it (microseconds)
static void govern(int64_t dt, int64_t busy)
{
    st.frames++;
    st.dt_sum += dt;
    st.busy_sum += busy;
    if (dt > st.dt_max)
        st.dt_max = dt;
    if (busy > st.busy_max)
        st.busy_max = busy;
    if (eco)
        st.eco_frames++;
    st.late += dt > 20000;
    if (eco_grace > 0) {
        eco_grace--;
        trouble = false;
        return;
    }
    if (eco && (dt > 20000 || trouble)) {
        eco = false;
        clocks(444, 222, 222, 166);
        st.eco_fails++;
        eco_skip = 2;
    }
    trouble = false;
}

void plat_perf_trouble(void)
{
    trouble = true;
}

// the main thread's own part of the last frame (ms), the wait for the GPU and the screen left out: which of the two is short (game.c)
static float frame_work;
float plat_frame_busy(void)
{
    return frame_work;
}

static bool ime_active;

static bool half_rate;
static unsigned half_vc;                // the refresh count at the last drawn frame

void plat_half_rate(bool on)
{
    if (on && !half_rate)
        half_vc = sceDisplayGetVcount();
    half_rate = on;
}

void plat_vsync(bool on)
{
    (void)on;           // the Vita's swap already waits for the display
}

void plat_swap(void)
{
#ifdef GHV_VITATEST
    vtest_swap();
#endif
    int64_t before = sceKernelGetProcessTimeWide();
    frame_work = last_swap ? (before - last_swap) / 1000.0f : 0;
    if (half_rate) {
        // two refreshes on from the last drawn frame (no more than two waits: a slow frame doesn't fall further behind)
        for (int k = 0; k < 2 && (int)(sceDisplayGetVcount() - half_vc) < 2; k++)
            sceDisplayWaitVblankStart();
        half_vc = sceDisplayGetVcount();
    }
    vglSwapBuffers(ime_active ? GL_TRUE : GL_FALSE);     // GL_TRUE: the keyboard dialog is drawn too
    int64_t after = sceKernelGetProcessTimeWide();
    if (perf_level == 1) {
        // during a song the screen mustn't dim (the buttons the game reads don't always count as activity)
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        if (last_swap)
            govern(after - last_swap, before - last_swap);
    }
    last_swap = after;
}

void plat_skip_frame(void)
{
    // the frame on the screen stays a second vblank
    int64_t before = sceKernelGetProcessTimeWide();
    if (!half_rate || (int)(sceDisplayGetVcount() - half_vc) < 1)
        sceDisplayWaitVblankStart();
    int64_t after = sceKernelGetProcessTimeWide();
    if (perf_level == 1) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        if (last_swap)
            govern(after - last_swap, before - last_swap);
    }
    last_swap = after;
}

void plat_present(void)
{
    vglSwapBuffers(GL_FALSE);
}

const char * plat_data_dir(void)
{
    return DATA_DIR;
}

const char * plat_asset_dir(void)
{
    return "app0:assets/";
}

// (by the name the system runs it under: GHVT00001 where it was put on before 25 November 2026. Its param.sfo says GHVX00001 there too, an update brought that)
const char * plat_app_dir(void)
{
    static char dir[80];
    if (!dir[0]) {
        char id[64] = "";
        if (sceAppMgrGetNameById(sceKernelGetProcessId(), id) < 0 || strlen(id) != 9)
            snprintf(id, sizeof(id), "GHVX00001");
        snprintf(dir, sizeof(dir), "ux0:app/%s", id);
    }
    return dir;
}

void plat_run_updater(const char * staged, const char * app, const char * old)
{
    (void)staged, (void)app, (void)old;
    // A different title: a running game can't write its own ux0:app directory, but the updater can. It applies the
    // staged files and starts this game again.
    int r = sceAppMgrLaunchAppByUri(0xFFFFF, "psgm:play?titleid=GHVUPD001");
    if (r < 0) {
        plat_log("update: the updater app wouldn't start: %08x", r);    // back to the game, which must never stop starting
        return;
    }
    plat_log("closed for the updater (no crash)");
    log_write_out();
    sceKernelExitProcess(0);
}

static void (*audio_mix)(int16_t * out, int frames);
static void (*audio_started)(int64_t frame, int64_t when_us);
static int audio_port = -1;

// The game's own port (48 kHz, the only rate it takes), the background music's if there's none. It was the background
// music's: the system mutes and takes that one for the music player, and a player kept going behind the game by a plugin
// (MusicPremium) holds on to it
static int audio_open(void)
{
    static const int kind[2] = {SCE_AUDIO_OUT_PORT_TYPE_MAIN, SCE_AUDIO_OUT_PORT_TYPE_BGM};
    int port = -1;
    for (int k = 0; k < 2 && port < 0; k++)
        port = sceAudioOutOpenPort(kind[k], AUDIO_GRAIN, AUDIO_RATE, SCE_AUDIO_OUT_MODE_STEREO);
    if (port >= 0) {
        int vol[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
        sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vol);
    }
    return port;
}

static int audio_thread(SceSize args, void * argp)
{
    (void)args;
    (void)argp;
    static int16_t buf[2][AUDIO_GRAIN * 2];
    int64_t frames = 0;
    int which = 0, bad = 0;
    for (;;) {
        audio_mix(buf[which], AUDIO_GRAIN);
        // returns once the port has taken this buffer, which is when the one before it has finished playing:
        // this one starts now
        int r = audio_port;
#ifdef GHV_VITATEST
        if (test_audio_fail)
            r = -1;
        else
#endif
        if (r >= 0)
            r = sceAudioOutOutput(audio_port, buf[which]);
        if (r < 0) {
            // No port, or it's gone: a buffer's time is slept instead, so the song goes on in silence. It answered at once and
            // was asked again at once, by the most urgent thread there is: the song ran out in a second, and the whole
            // game stood still behind it for good (the decoders, the band and the mixer's lock all wait on this one)
            sceKernelDelayThread(AUDIO_GRAIN * 1000000 / AUDIO_RATE);
            if (++bad == 1)
                plat_log("audio: the port won't take a buffer (%08x), trying to get one back", r);
            if (bad % 90 == 0) {        // (about once a second)
                if (audio_port >= 0)
                    sceAudioOutReleasePort(audio_port);
                audio_port = audio_open();
            }
        } else if (bad) {
            plat_log("audio: the sound's back after %d buffers", bad);
            bad = 0;
        }
        if (audio_started)
            audio_started(frames, plat_now_us());
        frames += AUDIO_GRAIN;
        which ^= 1;
    }
    return 0;
}

// A thread, with a smaller stack where there's no memory for the one asked for: < 0 none at all
static SceUID thread_new(const char * name, SceKernelThreadEntry fn, int prio, int stack, int cores)
{
    SceUID th = -1;
    for (int st = stack; st >= 0x8000; st /= 2) {
        th = sceKernelCreateThread(name, fn, prio, st, 0, cores, NULL);
        if (th >= 0) {
            if (st != stack)
                plat_log("thread %s: %d KB of stack, no memory for %d", name, st >> 10, stack >> 10);
            return th;
        }
    }
    plat_log("thread %s: can't be made (%08x)", name, th);
    return th;
}

void plat_audio_start(void (*mix)(int16_t * out, int frames), void (*started)(int64_t frame, int64_t when_us))
{
    audio_mix = mix;
    audio_started = started;
    audio_port = audio_open();
    if (audio_port < 0)
        plat_log("audio: can't open a port (%08x), trying again as it goes", audio_port);
    // the highest user priority, on its own core
    SceUID th = thread_new("audio", audio_thread, 64, 0x10000, 0x20000 /* core 1 */);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);
}

typedef struct {
    int (*fn)(void * arg);
    void * arg;
} ThreadStart;

// What pthread gives each thread it makes, and ours, made without it, never had: three words, the last an event flag its waits look at for word of being cancelled. Waiting on a condition in a thread of ours
// read that at address 8, and the game was gone (decoder.c does, for a song's sound that isn't off the card yet; found when gfx.c's rows did). pte_osInit is pthread's own way to give it to a thread it didn't make
extern int pte_osInit(void);

static void thread_waits(bool may)
{
    int32_t ** own = vitasdk_get_pthread_data(0);
    if (may && !*own)
        pte_osInit();
    else if (!may && *own) {
        sceKernelDeleteEventFlag((*own)[2]);
        free(*own);
        *own = NULL;
    }
}

static int thread_entry(SceSize args, void * argp)
{
    ThreadStart * ts = (ThreadStart *)argp;
    (void)args;
    thread_waits(true);
    int r = ts->fn(ts->arg);
    thread_waits(false);
    vitasdk_delete_thread_reent(0);     // (its place in the C library's table of threads: 256 of them, never given back)
    sceKernelExitDeleteThread(r);       // a one-off (the sound loader) leaves nothing behind
    return r;
}

bool plat_thread(const char * name, int (*fn)(void * arg), void * arg, int core)
{
    ThreadStart ts = {fn, arg};
    // the arguments are copied onto the new thread's stack
    // 64 is the most urgent a program's thread can be, 191 the least; the game's own thread runs at 160. A background
    // thread at 120 outranked it: a download converting audio could take the game's core from it (the lag while
    // downloading). Now below everything, and the game's thread is kept on core 0, which no worker uses
    int prio = core == PLAT_BACKGROUND ? 185 : core == PLAT_SIDE ? 96 : 80,
        cores = core == PLAT_BACKGROUND ? 0x60000 : core == 1 ? 0x20000 : 0x40000;
    SceUID th = thread_new(name, thread_entry, prio, 0x40000, cores);
    return th >= 0 && sceKernelStartThread(th, sizeof(ts), &ts) >= 0;
}

bool plat_mic_muted(void) { return false; }

int plat_mic_open(int grain, int rate)
{
    int port = sceAudioInOpenPort(SCE_AUDIO_IN_PORT_TYPE_VOICE, grain, rate, SCE_AUDIO_IN_PARAM_FORMAT_S16_MONO);
    if (port < 0)
        plat_log("mic: 0x%08x", port);
    return port;
}

void plat_mic_read(int port, short * out)
{
    // a muted or lost mic returns at once: this must not spin
    if (sceAudioInInput(port, out) < 0) {
        memset(out, 0, 512 * sizeof(short));
        sceKernelDelayThread(32000);
    }
}

void plat_mic_close(int port)
{
    sceAudioInReleasePort(port);
}

void plat_sleep_us(int us)
{
    sceKernelDelayThread(us);
}

void plat_set_perf(int level)
{
    if (level == perf_level)
        return;
    if (perf_level == 1 && st.frames > 0)
        plat_log("song frames: %d, avg %.1f ms, slowest %.1f ms, %d late; main thread avg %.1f ms, max %.1f ms; "
                 "eco clocks %d%% of it (%d tries, %d back to full)", st.frames, st.dt_sum / 1000.0 / st.frames,
                 st.dt_max / 1000.0, st.late, st.busy_sum / 1000.0 / st.frames, st.busy_max / 1000.0,
                 st.eco_frames * 100 / st.frames, st.eco_tries, st.eco_fails);
    perf_level = level;
    eco = trouble = false;
    last_swap = 0;                      // the first frame after a change carries the loading
    memset(&st, 0, sizeof(st));
    if (!level)
        clocks(444, 222, 222, 166);     // menus too: their 3D rocker and lights lagged at 333/166 MHz
    else {
        // Songs run at full clocks, always. Eco clocks (333 MHz CPU, 166 MHz GPU) only came back to full on a frame the
        // CPU saw late (over 20 ms), and the GPU missing its vblank under the 3D band and venue mostly isn't seen there:
        // a song could stay on eco all the way through at an unsteady 60. The 30 fps setting is the battery saver.
        clocks(444, 222, 222, 166);
    }
}

int plat_audio_latency_ms(bool * estimated)
{
    // the grain queued behind the one the clock counts: the Vita's own outputs have no more than that
    if (estimated)
        *estimated = false;
    return AUDIO_GRAIN * 1000 / AUDIO_RATE;
}

void plat_haptic(float strength, int ms)
{
    (void)strength;             // the Vita has no vibration motor
    (void)ms;
}

void plat_screenshot(const char * name)
{
    (void)name;
}

bool plat_net_up(char * err, int err_size)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static bool started;
    pthread_mutex_lock(&lock);
    if (!started) {
        sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
        static char pool[4 * 1024 * 1024];      // (room for three downloads' big receive buffers, and the rest)
        SceNetInitParam p = {pool, sizeof(pool), 0};
        int r = sceNetInit(&p);
        if (r < 0 && r != (int)SCE_NET_ERROR_EBUSY)
            plat_log("net: sceNetInit %08x", r);
        r = sceNetCtlInit();
        if (r < 0)
            plat_log("net: sceNetCtlInit %08x", r);
        started = true;
    }
    pthread_mutex_unlock(&lock);
    int state = 0;
    if (sceNetCtlInetGetState(&state) < 0 || state != SCE_NETCTL_STATE_CONNECTED) {
        snprintf(err, err_size, "no Wi-Fi: connect the Vita to the internet");
        return false;
    }
    return true;
}

void plat_keep_awake(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
}

static SceWChar16 ime_title[64], ime_text[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1], ime_initial[128];

static void to_utf16(SceWChar16 * out, int size, const char * in)
{
    int k = 0;
    const unsigned char * p = (const unsigned char *)in;
    while (*p && k + 1 < size) {
        uint32_t c = *p++;
        if (c >= 0xE0 && p[0] && p[1]) {
            c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
            p += 2;
        } else if (c >= 0xC0 && p[0]) {
            c = ((c & 31) << 6) | (p[0] & 63);
            p++;
        }
        out[k++] = (SceWChar16)c;
    }
    out[k] = 0;
}

void plat_text_begin(const char * title, const char * initial)
{
    if (ime_active)
        return;
    to_utf16(ime_title, 64, title);
    to_utf16(ime_initial, 128, initial);
    memset(ime_text, 0, sizeof(ime_text));
    SceImeDialogParam p;
    sceImeDialogParamInit(&p);
    p.supportedLanguages = SCE_IME_LANGUAGE_ENGLISH;
    p.languagesForced = SCE_FALSE;
    p.type = SCE_IME_TYPE_DEFAULT;
    p.option = 0;
    p.textBoxMode = SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    p.title = ime_title;
    p.maxTextLength = 100;
    p.initialText = ime_initial;
    p.inputTextBuffer = ime_text;
    int r = sceImeDialogInit(&p);
    if (r < 0)
        plat_log("ime: %08x", r);
    ime_active = r >= 0;
}

void plat_text_set(const char * text)
{
    (void)text;
}

void plat_text_end(void)
{
}

int plat_text_poll(char * text, int size)
{
    if (!ime_active)
        return -1;
    if (sceImeDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED)
        return 0;
    SceImeDialogResult res;
    memset(&res, 0, sizeof(res));
    sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    ime_active = false;
    if (res.button != SCE_IME_DIALOG_BUTTON_ENTER)
        return -1;
    int k = 0;
    for (int i = 0; ime_text[i] && k + 4 < size; i++) {
        uint32_t c = ime_text[i];
        if (c < 0x80)
            text[k++] = (char)c;
        else if (c < 0x800) {
            text[k++] = (char)(0xC0 | c >> 6);
            text[k++] = (char)(0x80 | (c & 63));
        } else {
            text[k++] = (char)(0xE0 | c >> 12);
            text[k++] = (char)(0x80 | ((c >> 6) & 63));
            text[k++] = (char)(0x80 | (c & 63));
        }
    }
    text[k] = 0;
    return 1;
}

// the Vita's own clock and time zone: the C library's localtime() has no time zone here and gives UTC
void plat_local_time(struct tm * out)
{
    SceDateTime t;
    memset(out, 0, sizeof(*out));
    if (sceRtcGetCurrentClockLocalTime(&t) < 0) {
        time_t now = time(NULL);
        struct tm * g = gmtime(&now);
        if (g)
            *out = *g;
        return;
    }
    static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    out->tm_year = t.year - 1900;
    out->tm_mon = t.month - 1;
    out->tm_mday = t.day;
    out->tm_hour = t.hour;
    out->tm_min = t.minute;
    out->tm_sec = t.second;
    out->tm_wday = sceRtcGetDayOfWeek(t.year, t.month, t.day);
    out->tm_yday = before[(t.month + 11) % 12] + t.day - 1 + (t.month > 2 && sceRtcIsLeapYear(t.year));
}

int plat_battery(bool * charging)
{
    int pct = scePowerGetBatteryLifePercent();
    if (charging)
        *charging = scePowerIsBatteryCharging();
    return pct >= 0 && pct <= 100 ? pct : -1;
}

void plat_key_frets(int layout)
{
    (void)layout;
}

void plat_song_keys(bool on)
{
    vsong = on;
}

float plat_below(void)
{
    return 0;
}

void plat_too_much(const char * why) { (void)why; }
int plat_phone_full(int set) { (void)set; return -1; }

void * plat_gl_proc(const char * name)
{
    (void)name;
    return NULL;
}

void plat_portrait_song(bool on)
{
    (void)on;
}

void plat_menu_focus(float x0, float w)
{
    (void)x0;
    (void)w;
}

float plat_menu_pad(void)
{
    return 0;
}

void plat_menu_focus2(float x0, float w, float y0, float y1, float first_to, float pad_extra)
{
    (void)x0;
    (void)w;
    (void)y0;
    (void)y1;
    (void)first_to;
    (void)pad_extra;
}

void plat_menu_pass(int pass)
{
    (void)pass;
}

bool plat_menu_second(void)
{
    return false;
}

bool plat_pass_scissor(int sc[4])
{
    (void)sc;
    return false;
}

float plat_menu_band(float * x0, float * w)
{
    *x0 = 0;
    *w = SCREEN_W;
    return 0;
}

// A Vita has no keyboard to remap: the option isn't shown there, but the settings code still asks for these.
int plat_key_last(void)
{
    return 0;
}

const char * plat_key_name(int sc)
{
    (void)sc;
    return "Unbound";
}

void plat_keys_default(int * dst, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = 0;
}

int plat_frame_goal(void)
{
    return 60;
}

bool plat_web_res(int dir)
{
    (void)dir;
    return false;
}

int plat_input_last(void)
{
    return 2;           // (the Vita's own buttons: its touch pads are never the only way)
}
