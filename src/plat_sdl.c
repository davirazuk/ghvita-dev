// Desktop test build: an SDL2 window with a legacy OpenGL context, the keyboard as the Vita's buttons, and for the
// tests a script of button presses, screenshots and a fixed 60 Hz clock.
//   keys: arrows = D-pad, Z = Cross, X = Circle, A = Square, S = Triangle, Q = L, W = R, Enter = Start,
//         Backspace = Select; the mouse is the touch screen
//   GHV_SCRIPT=file   lines "<frame> press|release <button...>", "<frame> touch <x> <y>", "<frame> untouch",
//                     "<frame> shot <name>", "<frame> quit"; buttons: up down left right cross circle square
//                     triangle l r start select; "<frame> suspend <ms>" jumps the fixed clock (like the Vita
//                     coming back from sleep), "<frame> overlay on|off" is the Vita's quick menu, "<frame> text
//                     <words...>" types into the keyboard (and enters it), "<frame> waitdl" holds the script (and
//                     the fixed clock) until the downloader's search and downloads are done, "<frame> sleep <ms>"
//                     waits that long in real time (a cover coming in)
//                     "<frame> bar <0..1>" holds the whammy (the right stick) that far down
//   GHV_PACE=1        with GHV_FIXED, frames take their real 1/60 s, so what SDL's disk driver writes is the game's mix
//   GHV_FIXED=1       the clock runs at exactly 1/60 s per frame (and so does the song); GHV_FIXED_FPS=n: 1/n s
//                     (a slow device's frames, e.g. 12 for a browser on software GL)
//   GHV_SHOTS=dir     where shots go (PPM files)
//   GHV_DATA=dir      the data folder (default ./data/), GHV_ASSETS=dir the assets (default ./assets/)
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE             // (RTLD_DEFAULT)
#endif
#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#endif
#ifdef __ANDROID__
#include <dlfcn.h>
#include <unistd.h>
#include <SDL.h>
#include <pthread.h>
#else
#include <SDL2/SDL.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if (defined(__ANDROID__) || defined(GHV_GLES)) && !defined(GHV_ES3)
// a phone (or GHV_GLES on the desktop, to test the same path): OpenGL ES 1.1, the screen whatever shape it is, fingers
#include <GLES/gl.h>
#elif defined(__EMSCRIPTEN__)
#include "gl_web.h"
#elif defined(GHV_CORE)
#include "gl_core.h"
#else
#include <GL/gl.h>
#endif
#include <errno.h>
#include <math.h>
#ifdef __PROSPERO__
#include <pthread.h>
#include <sched.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif
#include <stdarg.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "audio.h"
#include "dl.h"
#include "plat.h"
#include "songs.h"
#include "lang.h"
#include "phone.h"
#include "game.h"          // game_player_lanes: each player's lanes and Arcade 4-Lane's pad layout          // cfg: the keyboard's remappable keys
#ifdef __ANDROID__
#include <jni.h>
#endif
#include "update_apply.h"
#ifdef __PROSPERO__
// a PS5 (tools/ps5): SDL's own pads and sound there, the window its whole screen. Its folders are chosen before main (tools/ps5/title.c)
int sceSystemServiceHideSplashScreen(void);
int sceSystemServiceParamGetInt(int what, int * to);
int sceSystemServiceGetStatus(void * to);
#include "../tools/ps5/mic.h"
#endif

static SDL_Window * window;
static SDL_GLContext context;
static bool fixed_clock;
static int64_t frame_number;
static int64_t skip_us;                 // script "suspend"
static int64_t start_us;
static char data_dir[512] = "data/";
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
static int smooth_kept(void);
#endif
static char asset_dir[512] = "assets/";
static char shot_dir[512] = ".";

// The picture is 960x544 whatever the window is: as big as fits, in the middle (plat_view), and a finger's place is
// brought back into those 960x544
static int win_w = SCREEN_W, win_h = SCREEN_H;
#ifdef __EMSCRIPTEN__
#define WEB_RES_MAX 1280
static int web_res_top = SCREEN_W;      // (the browser: the biggest picture plat_web_res goes back up to)
#endif
static void haptic_open(void);
static bool portrait_song;      // plat_portrait_song
static bool song_keys;          // plat_song_keys
static int key_layout;          // plat_key_frets
static int last_key_sc;         // a key pressed since the last plat_key_last() (the remap screen reads it)

void plat_key_frets(int layout)
{
    key_layout = layout;
}

int plat_key_last(void)
{
    int sc = last_key_sc;
    last_key_sc = 0;
    return sc;
}

const char * plat_key_name(int sc)
{
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES)
        return "Unbound";
    const char * n = SDL_GetScancodeName((SDL_Scancode)sc);
    return n && *n ? n : "?";
}

void plat_keys_default(int * dst, int n)
{
    // the keys the game has always used; only the first n are written
    static const int def[KM_COUNT] = {
        SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_A, SDL_SCANCODE_S,
        SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_RETURN, SDL_SCANCODE_BACKSPACE,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
        SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
        SDL_SCANCODE_SPACE, SDL_SCANCODE_DOWN, SDL_SCANCODE_UP, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_H,
    };
    for (int i = 0; i < n && i < KM_COUNT; i++)
        dst[i] = def[i];
}

void plat_song_keys(bool on)
{
    song_keys = on;
}
static float menu_x0, menu_w = SCREEN_W;    // plat_menu_focus: the part with the list, across the top
static float sec_x0, sec_w;                 // and the rest of the screen (its panel), under it: 0 wide, none
static float sec_y0 = 64, sec_y1 = 504, first_y1 = 510;     // from where to where down it; and how far down the list's own part goes
static int menu_pass;                       // which of the two is being drawn
#define MENU_PAD 0.40f          // a menu held upright: the pad at the bottom, this much of the width tall (its buttons more)
static float menu_pad_extra;    // the menu's own buttons over the pad, in the width's parts

// a menu held upright: where each of its two views goes (pass 0 the list's part, 1 the panel's), and the scissor
// that keeps a view to its own stretch of the screen
static bool menu_views(int pass, int * x, int * y, int * w, int * h, int sc[4])
{
    float top = win_w * 0.09f, gap = win_w * 0.02f, pad_h = win_w * (MENU_PAD + menu_pad_extra);
    float vwA = win_w * SCREEN_W / menu_w, vhA = vwA * SCREEN_H / SCREEN_W;
    if (vhA > win_h - top - pad_h) {
        vhA = win_h - top - pad_h;
        vwA = vhA * SCREEN_W / SCREEN_H;
    }
    float shownA = menu_w * vwA / SCREEN_W;
    if (pass == 0) {
        *w = (int)vwA;
        *h = (int)vhA;
        *x = (int)((win_w - shownA) / 2 - menu_x0 * vwA / SCREEN_W);
        *y = (int)(win_h - top - vhA);
        // (a screen shown whole is short: in the middle of what's over the pad, not up at the top edge)
        if (menu_w > SCREEN_W * 0.92f && win_h - top - pad_h > vhA)
            *y -= (int)((win_h - top - pad_h - vhA) * 0.4f);
        sc[0] = (int)((win_w - shownA) / 2);
        sc[1] = *y;
        sc[2] = (int)shownA + 1;
        sc[3] = *h + 1;
        return true;
    }
    // (the picture's own foot is empty in a menu held upright, its help bar on the pad: the panel starts there, or where the list ends)
    vhA *= first_y1 / SCREEN_H;
    float avail = win_h - top - vhA - gap * 2 - pad_h;
    if (sec_w < 60 || avail < win_w * 0.15f)
        return false;
    const float y0 = sec_y0, y1 = sec_y1;
    float k = fminf(win_w * 0.98f / sec_w, avail / (y1 - y0));       // pixels a unit
    float shownB = sec_w * k, bandB = (y1 - y0) * k;
    *w = (int)(SCREEN_W * k);
    *h = (int)(SCREEN_H * k);
    *x = (int)((win_w - shownB) / 2 - sec_x0 * k);
    float band_y = win_h - top - vhA - gap - bandB - (avail - bandB) * 0.5f;     // GL's way up: the band's bottom (in the middle of its room)
    *y = (int)(band_y - (SCREEN_H - y1) * k);
    sc[0] = (int)((win_w - shownB) / 2);
    sc[1] = (int)band_y;
    sc[2] = (int)shownB + 1;
    sc[3] = (int)bandB + 1;
    return true;
}

void plat_menu_focus2(float x0, float w, float y0, float y1, float first_to, float pad_extra)
{
    sec_x0 = x0;
    sec_w = w;
    sec_y0 = y0;
    sec_y1 = y1 > y0 + 40 ? y1 : y0 + 40;
    first_y1 = first_to < 200 ? 200 : first_to > SCREEN_H ? SCREEN_H : first_to;
    menu_pad_extra = pad_extra;
}

void plat_menu_pass(int pass)
{
    menu_pass = pass;
}

bool plat_menu_second(void)
{
    int x, y, w, h, sc[4];
    return win_h > win_w && !portrait_song && menu_views(1, &x, &y, &w, &h, sc);
}

// the scissor a view keeps to (a menu held upright, its second view): false, none
bool plat_pass_scissor(int sc[4])
{
    if (!(win_h > win_w && !portrait_song) || menu_pass == 0)
        return false;
    int x, y, w, h;
    return menu_views(menu_pass, &x, &y, &w, &h, sc);
}

void plat_view(int * x, int * y, int * w, int * h, int * full_w, int * full_h)
{
    int vw = win_w, vh = win_w * SCREEN_H / SCREEN_W;
    if (win_h > win_w && !portrait_song) {
        // a menu held upright: its list's part across the top, bigger than the whole picture would be; under it the
        // rest of the screen (its panel), as big as the room leaves; at the bottom the pad
        int sc[4];
        if (!menu_views(menu_pass, x, y, w, h, sc))
            menu_views(0, x, y, w, h, sc);
        *full_w = win_w;
        *full_h = win_h;
        return;
    }
    if (win_h > win_w && portrait_song) {
        // held upright in a song: the picture's middle (PORTRAIT_CROP off each side) as wide as the screen, bigger
        vw = win_w * SCREEN_W / (SCREEN_W - 2 * PORTRAIT_CROP);
        vh = vw * SCREEN_H / SCREEN_W;
    } else if (vh > win_h) {
        vh = win_h;
        vw = win_h * SCREEN_W / SCREEN_H;
    }
    *x = (win_w - vw) / 2;
    // held upright (a phone in portrait): the picture across the top, the rest of the screen under it for the frets
    // (plat_below); on its side, in the middle
    if (win_h > win_w && portrait_song) {
        // the pads and the song's name under it, the picture over them in the middle of what's left
        int under = PORTRAIT_UNDER * vw / SCREEN_W;
        *y = under + (win_h - under - vh) / 2;
        if (*y + vh > win_h)
            *y = win_h - vh;
    } else
        *y = (win_h - vh) / 2;
    *w = vw;
    *h = vh;
    *full_w = win_w;
    *full_h = win_h;
}

// held upright, a song's screen is laid out for it (the picture's middle bigger, the pads under it); a menu shows the
// whole picture in the middle of the screen
void * plat_gl_proc(const char * name)
{
#ifdef GHV_CORE
    void * ours = gc_proc(name);        // (what the core profile hasn't got, or a console does badly)
    if (ours)
        return ours;
#endif
    return SDL_GL_GetProcAddress(name);
}

void plat_portrait_song(bool on)
{
    portrait_song = on;
}

void plat_menu_focus(float x0, float w)
{
    menu_w = w < 300 ? 300 : w > SCREEN_W ? SCREEN_W : w;
    menu_x0 = x0 < 0 ? 0 : x0 > SCREEN_W - menu_w ? SCREEN_W - menu_w : x0;
}

float plat_menu_band(float * x0, float * w)
{
    *x0 = 0;
    *w = SCREEN_W;
    if (win_h <= win_w || win_w <= 0 || portrait_song)
        return 0;
    int x, y, vw, vh, sc[4];
    menu_views(0, &x, &y, &vw, &vh, sc);
    *x0 = -(float)x * SCREEN_W / vw;
    *w = (float)win_w * SCREEN_W / vw;
    return (float)y * SCREEN_W / vw;
}

// the pad's band at the bottom of the screen, in the list view's units (a menu held upright)
float plat_menu_pad(void)
{
    int x, y, vw, vh, sc[4];
    menu_views(0, &x, &y, &vw, &vh, sc);
    return win_w * (MENU_PAD + menu_pad_extra) * SCREEN_W / vw;
}

// the screen under the picture in the game's units (its 960 across): 0 on its side, or in a menu
float plat_below(void)
{
    if (win_h <= win_w || win_w <= 0 || !portrait_song)
        return 0;
    int x, y, w, h, fw, fh;
    plat_view(&x, &y, &w, &h, &fw, &fh);
    return (float)y * SCREEN_W / w;      // the strip under it, in the picture's own units
}

// a place in the window (0..1 across and down) as the game's pixels
static void to_screen(float nx, float ny, float * sx, float * sy)
{
    int x, y, w, h, fw, fh;
    int keep = menu_pass;
    menu_pass = 0;
    {
        int bx, by, bw, bh, sc[4];
        float px = nx * win_w, py = win_h - ny * win_h;     // GL's way up
        if (win_h > win_w && !portrait_song && menu_views(1, &bx, &by, &bw, &bh, sc) &&
            px >= sc[0] && px < sc[0] + sc[2] && py >= sc[1] && py < sc[1] + sc[3])
            menu_pass = 1;
    }
    plat_view(&x, &y, &w, &h, &fw, &fh);
    menu_pass = keep;
    // (plat_view's y counts up from the bottom, as GL's viewport does; a finger's from the top)
    *sx = (nx * fw - x) * SCREEN_W / (w > 0 ? w : 1);
    *sy = (ny * fh - (fh - y - h)) * SCREEN_H / (h > 0 ? h : 1);
}

// the fingers on the screen, by SDL's ids
static struct { SDL_FingerID id; float x, y; bool down; } fingers[MAX_TOUCH];
static bool back_key;
static bool esc_key;
static int wheel;               // mouse wheel notches not yet turned into steps            // Esc: back in a menu, pause in a song
// every joystick plugged in: a pad SDL knows (gc), a guitar, or a device it has no name for; each may have a set-up of
// its own (Controllers), kept per kind of device (SDL's GUID: maker, model, version) in controllers.txt
typedef struct { uint8_t kind, idx, dir; int16_t rest; } Bind;   // kind 0 none, 1 button, 2 hat (dir: SDL_HAT bits),
                                                                // 3 axis (dir 1 up, 2 down; rest: where it sat)
typedef struct {
    SDL_Joystick * js;
    SDL_GameController * gc;
    SDL_JoystickID id;
    char guid[40], name[64];
    int kind;
    bool bound;
    Bind map[CB_COUNT];
    Bind pad_map[19];                   // 5 lanes, up/down/left/right, Cross/Circle/Square/Triangle, L/R, Start/Select, Star
    bool pad_bound;
    // a press that came and went between two frames (a guitar's strum is quicker than a frame, and the poll below only
    // sees what's still held): the events kept it, and the poll counts it once
    uint32_t press_btn, press_gc;
    uint8_t press_hat[8];
    uint8_t cb[64], ch[8];          // capture: the buttons and hats as they were, the axes where they rest
    int16_t ca[16];
    bool ca_held[16];
    uint32_t at_lo[16], at_hi[16];  // frames each axis has sat at its low end and its high end (where a trigger rests)
    int16_t rest_ry;                // a 360 guitar's tilt as it rests
    int tilt_btn;                   // a known guitar's tilt switch (Star Power when it's up); -1 none
    int seat;                       // whose it is with others playing here (plat_seats_open): 0 player 1's; -1 nobody's
} Dev;
#define MAX_DEV 8
static Dev devs[MAX_DEV];
static SDL_Joystick * vjoy;         // tests (GHV_VJOY): a virtual joystick the script plays
static SDL_Joystick * vpads[4];     // tests (GHV_VPADS=n): as many pads, "vpad <n> press|release <button..>" in the script; "vpad <n> out|in"
static int ndev;
static bool ctrl_quiet;
static int ctrl_new = -1;
static struct { char guid[40], name[64]; Bind map[CB_COUNT]; Bind pad_map[19]; bool pad_bound; } saved[32];
static int nsaved;
static const char * const cb_names[CB_COUNT] = {"green", "red", "yellow", "blue", "orange", "down", "up", "star", "whammy", "start"};

// a bind as text: "b3" a button, "h0u" a hat's direction (u d l r), "a2+@-32768" an axis moved up (or down) from rest
static bool bind_parse(const char * t, Bind * b)
{
    memset(b, 0, sizeof(*b));
    int i, r = 0, n = 0;
    char c;
    if (sscanf(t, "gc%d%n", &i, &n) == 1 && i >= 0 && i < 32) {
        b->kind = 4;
        b->idx = (uint8_t)i;
        return true;
    }
    if (sscanf(t, "b%d%n", &i, &n) == 1 && i >= 0 && i < 255) {
        b->kind = 1;
        b->idx = (uint8_t)i;
        return true;
    }
    if (sscanf(t, "h%d%c", &i, &c) == 2 && i >= 0 && i < 8) {
        b->kind = 2;
        b->idx = (uint8_t)i;
        b->dir = c == 'u' ? SDL_HAT_UP : c == 'd' ? SDL_HAT_DOWN : c == 'l' ? SDL_HAT_LEFT : SDL_HAT_RIGHT;
        return true;
    }
    if (sscanf(t, "a%d%c@%d", &i, &c, &r) >= 2 && i >= 0 && i < 64 && (c == '+' || c == '-' || c == '~')) {
        b->kind = 3;
        b->idx = (uint8_t)i;
        b->dir = c == '+' ? 1 : c == '-' ? 2 : 3;       // (3: either way from rest)
        b->rest = (int16_t)(r < -32768 ? -32768 : r > 32767 ? 32767 : r);
        return true;
    }
    return false;
}

static void bind_text(const Bind * b, char * out, int size)
{
    if (b->kind == 1)
        snprintf(out, size, "b%d", b->idx);
    else if (b->kind == 2)
        snprintf(out, size, "h%d%c", b->idx, b->dir & SDL_HAT_UP ? 'u' : b->dir & SDL_HAT_DOWN ? 'd' : b->dir & SDL_HAT_LEFT ? 'l' : 'r');
    else if (b->kind == 3)
        snprintf(out, size, "a%d%c@%d", b->idx, b->dir == 1 ? '+' : b->dir == 2 ? '-' : '~', b->rest);
    else if (b->kind == 4)
        snprintf(out, size, "gc%d", b->idx);
    else
        snprintf(out, size, "-");
}

// how far a bound input is on: 0..1 (an axis by how far it's gone from rest toward its bound side)
static float bind_amount(const Dev * d, const Bind * b)
{
    switch (b->kind) {
    case 4:
        return d->gc ? (SDL_GameControllerGetButton(d->gc, (SDL_GameControllerButton)b->idx) ? 1 : 0) : 0;
    case 1:
        return SDL_JoystickGetButton(d->js, b->idx) ? 1 : 0;
    case 2:
        return (SDL_JoystickGetHat(d->js, b->idx) & b->dir) ? 1 : 0;
    case 3: {
        int v = SDL_JoystickGetAxis(d->js, b->idx) - b->rest;
        if (b->dir == 3) {
            // either way from rest (a Rock Band whammy's lever swings the value both sides of it)
            int room = v >= 0 ? 32767 - b->rest : b->rest + 32768;
            float f = abs(v) / (float)(room > 4000 ? room : 4000);
            f = (f - 0.08f) / 0.92f;                // (a little dead zone: the lever at rest wobbles)
            return f < 0 ? 0 : f > 1 ? 1 : f;
        }
        int room = b->dir == 1 ? 32767 - b->rest : b->rest + 32768;
        float f = (b->dir == 1 ? v : -v) / (float)(room > 4000 ? room : 4000);
        return f < 0 ? 0 : f > 1 ? 1 : f;
    }
    }
    return 0;
}

static void ctrl_load(void)
{
    static bool loaded;
    if (loaded)
        return;
    loaded = true;
    char path[600], line[512];
    snprintf(path, sizeof(path), "%scontrollers.txt", data_dir);
    FILE * f = fopen(path, "r");
    while (f && nsaved < 32 && fgets(line, sizeof(line), f)) {
        // guid, tab, name, tab, the binds
        char * t1 = strchr(line, '\t'), * t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2)
            continue;
        *t1 = *t2 = 0;
        memset(&saved[nsaved], 0, sizeof(saved[0]));
        snprintf(saved[nsaved].guid, sizeof(saved[0].guid), "%s", line);
        snprintf(saved[nsaved].name, sizeof(saved[0].name), "%s", t1 + 1);
        char * tok = strtok(t2 + 1, " \r\n");
        while (tok) {
            char * eq = strchr(tok, '=');
            if (eq) {
                *eq = 0;
                for (int k = 0; k < CB_COUNT; k++)
                    if (!strcmp(tok, cb_names[k]))
                        bind_parse(eq + 1, &saved[nsaved].map[k]);
                if (!strncmp(tok, "pad", 3) && atoi(tok + 3) >= 0 && atoi(tok + 3) < 19) {
                    int p = atoi(tok + 3);
                    if (bind_parse(eq + 1, &saved[nsaved].pad_map[p]))
                        saved[nsaved].pad_bound = true;
                    else
                        memset(&saved[nsaved].pad_map[p], 0, sizeof(saved[nsaved].pad_map[p]));
                }
            }
            tok = strtok(NULL, " \r\n");
        }
        nsaved++;
    }
    if (f)
        fclose(f);
}

void plat_ctrl_save(void)
{
    // the devices here into the kept ones, then the lot to the card
    for (int i = 0; i < ndev; i++) {
        int k = 0;
        while (k < nsaved && strcmp(saved[k].guid, devs[i].guid))
            k++;
        if (!devs[i].bound && !devs[i].pad_bound) {
            // Forgetting one controller must not delete mappings for another device sharing the same record slot.
            continue;
        }
        if (k == nsaved) {
            if (nsaved >= 32)
                continue;
            nsaved++;
        }
        snprintf(saved[k].guid, sizeof(saved[k].guid), "%s", devs[i].guid);
        snprintf(saved[k].name, sizeof(saved[k].name), "%s", devs[i].name);
        memcpy(saved[k].map, devs[i].map, sizeof(saved[k].map));
        memcpy(saved[k].pad_map, devs[i].pad_map, sizeof(saved[k].pad_map));
        saved[k].pad_bound = devs[i].pad_bound;
    }
    char path[600], tmp[610];
    snprintf(path, sizeof(path), "%scontrollers.txt", data_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    if (!f)
        return;
    for (int k = 0; k < nsaved; k++) {
        fprintf(f, "%s\t%s\t", saved[k].guid, saved[k].name);
        for (int b = 0; b < CB_COUNT; b++) {
            char t[32];
            if (!saved[k].map[b].kind)
                continue;
            bind_text(&saved[k].map[b], t, sizeof(t));
            fprintf(f, "%s=%s ", cb_names[b], t);
        }
        if (saved[k].pad_bound)
            for (int b = 0; b < 19; b++) {
                char t[32];
                if (!saved[k].pad_map[b].kind)
                    continue;
                bind_text(&saved[k].pad_map[b], t, sizeof(t));
                fprintf(f, "pad%d=%s ", b, t);
            }
        fprintf(f, "\n");
    }
    fclose(f);
    remove(path);
    rename(tmp, path);
}

static int input_last;          // plat_input_last
// a "joystick" that isn't one played on: Android's accelerometer (SDL lists it as a joystick) and the like
static bool dev_sensor(SDL_Joystick * js)
{
    const char * n = js ? SDL_JoystickName(js) : NULL;
    return !js || (n && (strstr(n, "ccelerometer") || strstr(n, "ensor") || strstr(n, "fpc") || strstr(n, "gpio")));
}

// a key a keyboard sends (not the phone's own back, volume or power keys)
static bool hw_key(SDL_Keycode k)
{
    return k != SDLK_AC_BACK && k != SDLK_VOLUMEUP && k != SDLK_VOLUMEDOWN && k != SDLK_MUTE && k != SDLK_POWER &&
           k != SDLK_MENU && k != SDLK_AC_HOME && k != SDLK_AUDIOPLAY && k != SDLK_AUDIOSTOP && k != SDLK_AUDIONEXT &&
           k != SDLK_AUDIOPREV && k != SDLK_UNKNOWN;
}

// the keyboard or a controller, whichever was pressed last (the keyboard till a controller's pressed), and which controller
static bool pad_last;
static SDL_JoystickID pad_last_id = -1;

bool plat_pad_last(void)
{
#ifdef GHV_PS5
    return true;                        // (its buttons are the ones to name, whatever else is plugged in)
#endif
    return pad_last;
}

// ---- the players' seats on this device ----
// In the menus every device drives them. From GET READY on each has a seat: the one that brought GET READY up is player 1's, every other can
// join from its own, the keyboard too when player 1 has a controller. A seat stays its device's while anybody who joined is there, whatever's
// plugged in or out: one that went and came back sits where it sat. (Controllers used to be dealt out by their order in the list, from player 2
// on: with two of them, both were player 2's and nobody had player 1. "local mode dont work proper" - the user)
static int seat_mode;                   // plat_seats
static int own_seat;                    // the keyboard's
static int8_t seat_who[4] = {0, 1, 2, 3};       // which player each seat is in a song
static struct { char guid[40]; int seat; } seat_lost[4];    // devices that went with a seat of theirs
static int seat_lost_n;
static int phone_seat[PHONES] = {-1, -1, -1};   // a phone's (phone.h): kept while it's gone, a locked screen is back in a moment
#define PHONE_ID(i) (-100 - (i))                // in pad_last_id

static bool seat_taken(int s)
{
    for (int i = 0; i < PHONES; i++)
        if (phone_seat[i] == s && phone_here(i))
            return true;
    for (int i = 0; i < ndev; i++)
        if (devs[i].seat == s)
            return true;
    return own_seat == s;
}

// a device's seat: the one it had, one somebody else's left empty, or the first free from player 2's on
static void seat_give(Dev * d)
{
    d->seat = -1;
    if (dev_sensor(d->js))
        return;
    for (int same = 1; same >= 0; same--)
        for (int i = 0; i < seat_lost_n; i++)
            if ((!same || !strcmp(seat_lost[i].guid, d->guid)) && (!seat_taken(seat_lost[i].seat) || seat_lost[i].seat == 0)) {
                d->seat = seat_lost[i].seat;
                seat_lost[i] = seat_lost[--seat_lost_n];
                return;
            }
    for (int k = 1; k < 4 && d->seat < 0; k++)
        if (!seat_taken(k))
            d->seat = k;
}

// and a phone's, as it comes: its own while nobody else sat there meanwhile, or the first free
static void phone_seat_give(int i)
{
    const int had = phone_seat[i];
    phone_seat[i] = -1;
    if (had >= 0 && (had == 0 || !seat_taken(had)))
        phone_seat[i] = had;
    for (int k = 1; k < 4 && phone_seat[i] < 0; k++)
        if (!seat_taken(k))
            phone_seat[i] = k;
}

void plat_seats_open(bool own_joins)
{
#ifdef GHV_PS5
    own_joins = false;                  // (no keyboard of its own: it had player 2's place, and with a pad and three phones somebody had none)
#endif
    Dev * first = NULL;
    int first_phone = -1;
    seat_lost_n = 0;
    own_seat = 0;
    for (int i = 0; i < ndev; i++) {
        devs[i].seat = -1;
        if (pad_last && devs[i].id == pad_last_id && !dev_sensor(devs[i].js))
            first = &devs[i];
    }
    for (int i = 0; i < PHONES; i++) {
        phone_seat[i] = -1;
        if (pad_last && pad_last_id == PHONE_ID(i) && phone_here(i))
            first_phone = i;
    }
    if (first)
        first->seat = 0;
    if (first_phone >= 0)
        phone_seat[first_phone] = 0;
    if (first || first_phone >= 0)
        own_seat = own_joins ? -1 : 0;
    for (int i = 0; i < ndev; i++)
        if (&devs[i] != first)
            seat_give(&devs[i]);
    for (int i = 0; i < PHONES; i++)
        if (i != first_phone && phone_here(i))
            phone_seat_give(i);
    for (int k = 1; k < 4 && own_seat < 0; k++)
        if (!seat_taken(k))
            own_seat = k;
    if (own_seat < 0)
        own_seat = 0;                   // (four controllers: the keyboard is player 1's as well)
    for (int k = 0; k < 4; k++) {
        seat_who[k] = (int8_t)k;
        if (plat_seat_there(k))
            plat_log("seats: player %d has %s", k + 1, plat_seat_name(k));
    }
}

void plat_seats(int mode)
{
    seat_mode = mode;
}

void plat_seats_play(const int8_t who[4])
{
    memcpy(seat_who, who, sizeof(seat_who));
}

bool plat_seat_there(int s)
{
    return seat_taken(s);
}

const char * plat_seat_name(int s)
{
    for (int i = 0; i < ndev; i++)
        if (devs[i].seat == s)
            return devs[i].name;
    static const char * const phones[PHONES] = {"Phone 1", "Phone 2", "Phone 3"};
    for (int i = 0; i < PHONES; i++)
        if (phone_seat[i] == s && phone_here(i))
            return phones[i];
    return own_seat == s ? "the keyboard" : "";
}

// the player a seat's presses go to now
static int seat_player(int s)
{
    return seat_mode == 0 || s < 0 ? 0 : seat_mode == 1 ? s : seat_who[s];
}

int plat_input_last(void)
{
    if (input_last == 0) {
        // a controller already there when the game started
        for (int i = 0; i < ndev; i++)
            if (!dev_sensor(devs[i].js))
                return 2;
    }
    return input_last;
}

static void dev_add(int index)
{
    ctrl_load();
    if (ndev >= MAX_DEV)
        return;
#ifdef __PROSPERO__
    const char * called = SDL_JoystickNameForIndex(index);
    if (called && strstr(called, "Remote"))
        return;                         // (the television's remote comes as a controller: it was player 1 before the pad was)
#endif
    SDL_Joystick * js = SDL_JoystickOpen(index);
    if (!js)
        return;
    SDL_JoystickID id = SDL_JoystickInstanceID(js);
    for (int i = 0; i < ndev; i++)
        if (devs[i].id == id) {
            SDL_JoystickClose(js);              // (already ours: that open only counted it twice)
            return;
        }
    Dev * d = &devs[ndev];
    memset(d, 0, sizeof(*d));
    d->seat = -1;
    d->js = js;
    d->id = id;
    if (SDL_IsGameController(index))
        d->gc = SDL_GameControllerOpen(index);
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), d->guid, sizeof(d->guid));
    snprintf(d->name, sizeof(d->name), "%s", SDL_JoystickName(js) ? SDL_JoystickName(js) : "Controller");
    for (char * c = d->name; *c; c++)
        if (*c == '\t' || *c == '\n')
            *c = ' ';
    SDL_JoystickType t = SDL_JoystickGetType(js);
    d->kind = t == SDL_JOYSTICK_TYPE_GUITAR ? 1 : t == SDL_JOYSTICK_TYPE_DRUM_KIT ? 2 : 0;
    if (!d->kind && d->gc) {
        // Ordinary SDL GameControllers are pads. Do not infer guitar from broad names such as Rock Band,
        // because modern pads and launchers can contain that text; real USB guitars are handled by SDL type
        // or the known VID/PID table below.
        d->kind = 0;
    } else if (!d->kind) {
        static const char * const words[] = {"guitar", "Guitar", "GUITAR", "Les Paul", "Stratocaster", "Riffmaster", "Gibson",
                                             "Guitar Hero", "Kramer", "X-plorer", "Xplorer", "Fender"};
        for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++)
            if (strstr(d->name, words[w]))
                d->kind = 1;
    }
    d->tilt_btn = -1;
    d->rest_ry = d->gc ? SDL_GameControllerGetAxis(d->gc, SDL_CONTROLLER_AXIS_RIGHTY) : 0;
    // (a gamepad SDL knows plays as a pad, its own layout, whatever was once set up for it: set up in the guitar's
    // screen it was taken for a guitar - the guitar's prompts, the frets on its triggers - the user: "its detecting my
    // controller as guitar". A guitar keeps its set-up)
    for (int k = 0; k < nsaved; k++)
        if (!strcmp(saved[k].guid, d->guid)) {
            memcpy(d->map, saved[k].map, sizeof(d->map));
            d->bound = d->kind != 0;
            if (saved[k].pad_bound && d->gc) {
                memcpy(d->pad_map, saved[k].pad_map, sizeof(d->pad_map));
                d->pad_bound = true;
                plat_log("controller: %s loaded pad remap", d->name);
            }
        }
    if (!d->bound) {
        // guitars whose layout is known by their USB ids, played as guitars (SDL's own mappings for some of these read
        // them as pads: the Wii Rock Band guitar's frets on the wrong lanes). The PS3 / Wii Rock Band report: Square
        // blue, Cross green, Circle red, Triangle yellow, L1 orange, Select Star Power (R1 too: the tilt), Start, the
        // strum on the hat, the whammy on the third axis (up from rest)
        static const struct { uint16_t vid, pid; const char * binds[CB_COUNT]; } known[] = {
            {0x1bad, 0x0004, {"b1", "b2", "b3", "b0", "b4", "h0d", "h0u", "b8", "a2~@-129", "b9"}},   // Wii Rock Band guitar
            {0x1bad, 0x3010, {"b1", "b2", "b3", "b0", "b4", "h0d", "h0u", "b8", "a2~@-129", "b9"}},   // Wii Rock Band 2 guitar
            {0x1bad, 0x3110, {"b1", "b2", "b3", "b0", "b4", "h0d", "h0u", "b8", "a2~@-129", "b9"}},   // Wii Rock Band 3 Mustang
            {0x12ba, 0x0200, {"b1", "b2", "b3", "b0", "b4", "h0d", "h0u", "b8", "a2~@-129", "b9"}},   // PS3 Rock Band guitar
        };
        uint16_t vid = SDL_JoystickGetVendor(js), pid = SDL_JoystickGetProduct(js);
        for (size_t k = 0; k < sizeof(known) / sizeof(known[0]); k++)
            if (known[k].vid == vid && known[k].pid == pid) {
                for (int b = 0; b < CB_COUNT; b++)
                    bind_parse(known[k].binds[b], &d->map[b]);
                d->bound = true;
                d->kind = 1;
                d->tilt_btn = 5;            // (R1: the tilt switch)
                plat_log("controller: %04x:%04x played with its known guitar layout", vid, pid);
            }
    }
    if (seat_mode)
        seat_give(d);
    ndev++;
    if (!d->bound && !d->gc)
        ctrl_new = ndev - 1;            // nothing knows it: the game offers to set it up
    plat_log("controller: %s (%s, %s%s)", d->name, d->guid, d->kind == 1 ? "guitar" : d->kind == 2 ? "drums" : d->gc ? "pad" : "unknown",
             d->bound ? ", set up" : "");
}

static void dev_remove(SDL_JoystickID id)
{
    for (int i = 0; i < ndev; i++)
        if (devs[i].id == id) {
            if (devs[i].gc)
                SDL_GameControllerClose(devs[i].gc);
            SDL_JoystickClose(devs[i].js);
            if (devs[i].seat >= 0 && seat_lost_n < 4) {
                snprintf(seat_lost[seat_lost_n].guid, sizeof(seat_lost[0].guid), "%s", devs[i].guid);
                seat_lost[seat_lost_n++].seat = devs[i].seat;
            }
            devs[i] = devs[--ndev];
            if (ctrl_new == ndev)
                ctrl_new = -1;
            return;
        }
}

// a button or a hat direction that went down since the last poll: a strum quicker than a frame (a guitar's bar flicks
// back in a few milliseconds) never shows in the polled state, so the events are the only place it's still seen
static void joy_press(SDL_JoystickID id, int button, int hat, bool gc)
{
    for (int i = 0; i < ndev; i++) {
        Dev * d = &devs[i];
        if (d->id != id)
            continue;
        if (gc) {
            // a device set up here keeps its own binds (joystick buttons and hats): take the controller's button to
            // the one it is on the joystick, so a quick strum still lands where the poll looks
            if (d->bound && d->gc) {
                SDL_GameControllerButtonBind b = SDL_GameControllerGetBindForButton(d->gc, (SDL_GameControllerButton)button);
                if (b.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && b.value.button < 32)
                    d->press_btn |= 1u << b.value.button;
                else if (b.bindType == SDL_CONTROLLER_BINDTYPE_HAT && b.value.hat.hat < 8)
                    d->press_hat[b.value.hat.hat] |= (uint8_t)b.value.hat.hat_mask;
            } else if (button >= 0 && button < 32) {
                d->press_gc |= 1u << button;
            }
        } else if (hat >= 0) {
            if (button >= 0 && button < 8)
                d->press_hat[button] |= (uint8_t)hat;
        } else if (button >= 0 && button < 32) {
            d->press_btn |= 1u << button;
        }
        return;
    }
}

// a set-up device: a guitar's frets, strum, Star Power, whammy and Start; in menus the strum moves, green picks, red backs
// where an axis really rests, when it's a trigger's (at one end): the end it sits at most of the time. A set-up that
// caught a trigger's rest while it was held down (green=a4-@32767 on the user's DualSense: L2's rest is -32768) read
// the fret as held the whole time - the user: "it keeps holding green". 0: not known yet, or not at an end
static int axis_true_rest(const Dev * d, int i)
{
    if (i < 0 || i >= 16)
        return 0;
    uint32_t lo = d->at_lo[i], hi = d->at_hi[i];
    if (lo + hi < 180)
        return 0;                       // (three seconds of it first)
    if (lo > hi * 4)
        return -32768;
    if (hi > lo * 4)
        return 32767;
    return 0;
}

// a pad's trigger as a lane button: SDL reads it from its axis, and a pad whose trigger rests at the top end (the
// user's DualSense read L2 full at rest - "it keeps holding green") would hold the lane all song. Pressed is how far
// it is from where the trigger really rests (learnt over the menus, ~3 s in) toward its other end; before that's
// known, SDL's own reading, 0 when the trigger rests low as most do
static float trig_amount(const Dev * dv, SDL_GameControllerAxis a)
{
    SDL_GameControllerButtonBind b = SDL_GameControllerGetBindForAxis(dv->gc, a);
    if (b.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && b.value.axis < 16 && axis_true_rest(dv, b.value.axis) == 32767)
        return (32767 - SDL_JoystickGetAxis(dv->js, b.value.axis)) / 65535.0f;
    return SDL_GameControllerGetAxis(dv->gc, a) / 32767.0f;
}

// an ordinary pad's own lane inputs, in order: L2 L1 R1 R2 Triangle (5: Cross, Star Power)
static float pad_native(const Dev * dv, int n)
{
    static const SDL_GameControllerButton b[6] = {SDL_CONTROLLER_BUTTON_INVALID, SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
                                                  SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_INVALID,
                                                  SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_A};
    if (n == 0 || n == 3)       // (a quarter pull is a press: said as bind_amount's half)
        return trig_amount(dv, n ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT) * 2;
    return SDL_GameControllerGetButton(dv->gc, b[n]) || ((dv->press_gc >> b[n]) & 1) ? 1 : 0;
}

// an ordinary pad's own lanes in Arcade 4-Lane: L2 L1 R1 R2 on raw lane slots 0 1 3 4 (yellow 2 is not used)
static float pad_native4(const Dev * dv, int lane)
{
    if (lane == 0 || lane == 1)
        return pad_native(dv, lane);
    if (lane == 3)
        return pad_native(dv, 2);       // R1: blue
    if (lane == 4)
        return pad_native(dv, 3);       // R2: orange
    return 0;
}

// is this bind that same input
static bool bind_is_native(const Dev * dv, const Bind * k, int n)
{
    static const SDL_GameControllerButton b[7] = {SDL_CONTROLLER_BUTTON_INVALID, SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
                                                  SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_INVALID,
                                                  SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_DPAD_DOWN};
    if (!k->kind)
        return false;
    if (k->kind == 4)
        return n != 0 && n != 3 && k->idx == (int)b[n];
    SDL_GameControllerButtonBind g = n == 0 || n == 3
        ? SDL_GameControllerGetBindForAxis(dv->gc, n ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT)
        : SDL_GameControllerGetBindForButton(dv->gc, b[n]);
    return (k->kind == 1 && g.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && g.value.button == k->idx) ||
           (k->kind == 2 && g.bindType == SDL_CONTROLLER_BINDTYPE_HAT && g.value.hat.hat == k->idx && (g.value.hat.hat_mask & k->dir)) ||
           (k->kind == 3 && g.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && g.value.axis == k->idx);
}

// a bound axis whose rest was caught at the wrong end: the end it really rests at, pressed toward the other
static void bind_fix_rest(const Dev * d, Bind * b)
{
    if (b->kind != 3 || b->dir == 3)
        return;
    int r = axis_true_rest(d, b->idx);
    if (!r || abs(r - b->rest) < 40000)
        return;
    b->rest = (int16_t)r;
    b->dir = r < 0 ? 1 : 2;
}

static void bound_poll(Dev * d, Pad * pad)
{
    float on[CB_COUNT];
    for (int b = 0; b < CB_COUNT; b++)
    {
        Bind wb = d->map[b];
        // the whammy, either way from rest: a Rock Band lever swings the axis both sides of it, and a set-up that caught
        // it going one way (a2-@-129) read nothing when it went the other
        if (b == CB_WHAMMY && wb.kind == 3) {
            wb.dir = 3;
            // and its rest learnt as it's played: where the lever sits still a second is where it rests (a lever whose
            // rest wasn't the set-up's read as held down the whole song)
            static const Dev * who[8];
            static int last[8], still[8], rest[8];
            int slot = 0;
            while (slot < 8 && who[slot] && who[slot] != d)
                slot++;
            if (slot == 8)
                slot = 0;
            int v = SDL_JoystickGetAxis(d->js, wb.idx);
            if (who[slot] != d) {
                who[slot] = d;
                rest[slot] = wb.rest;
                last[slot] = v;
                still[slot] = 0;
            }
            still[slot] = abs(v - last[slot]) < 600 ? still[slot] + 1 : 0;
            last[slot] = v;
            if (still[slot] > 60)
                rest[slot] = v;
            wb.rest = (int16_t)rest[slot];
        }
        // (one that went down and up again since the last frame counts as down this one: the events kept it)
        if (b != CB_WHAMMY && wb.kind == 3) {
            int keep = wb.rest;
            bind_fix_rest(d, &wb);
            if (wb.rest != keep) {
                d->map[b] = wb;             // (once: the set-up's own rest was at the other end)
                plat_log("controller: %s's %d rests at %d, not %d: fixed", d->name, b, wb.rest, keep);
            }
        }
        bool tapped = wb.kind == 1 ? (wb.idx < 32 && (d->press_btn >> wb.idx & 1))
                    : wb.kind == 2 ? (wb.idx < 8 && (d->press_hat[wb.idx] & wb.dir) != 0) : false;
        on[b] = tapped ? 1.0f : bind_amount(d, &wb);
    }
    d->press_btn = 0;
    memset(d->press_hat, 0, sizeof(d->press_hat));
    static int bindlog = -1;
    if (bindlog < 0)
        bindlog = getenv("GHV_BINDLOG") != NULL;    // tests: what a set-up controller gives
    if (bindlog && (on[CB_DOWN] > 0 || on[CB_UP] > 0 || on[0] > 0))
        fprintf(stderr, "bind frame %d green %.0f down %.0f up %.0f hat %d song %d\n", (int)frame_number, on[0], on[CB_DOWN], on[CB_UP],
                SDL_JoystickNumHats(d->js) ? SDL_JoystickGetHat(d->js, 0) : -1, song_keys);
    if (song_keys) {
        for (int f = 0; f < 5; f++)
            if (on[f] > 0.5f)
                pad->key_frets |= (uint8_t)(1u << f);
        if (on[CB_UP] > 0.5f)
            pad->key_strum |= 8;
        if (on[CB_DOWN] > 0.5f)
            pad->key_strum |= 16;
        if (on[CB_STAR] > 0.5f)
            pad->buttons |= BTN_SELECT;
        if (d->tilt_btn >= 0) {
            // the tilt switch rattles as the neck moves about level: up for a sixth of a second before it counts
            static uint32_t up_since[MAX_DEV];
            int k = (int)(d - devs);
            if (SDL_JoystickGetButton(d->js, d->tilt_btn)) {
                if (!up_since[k])
                    up_since[k] = SDL_GetTicks() | 1;
                else if (SDL_GetTicks() - up_since[k] > 160)
                    pad->buttons |= BTN_SELECT;
            } else
                up_since[k] = 0;
        }
        if (d->map[CB_WHAMMY].kind && on[CB_WHAMMY] > fabsf(pad->rx))
            pad->rx = on[CB_WHAMMY];
        if (d->kind == 1 || d->kind == 2 || (!d->gc && d->bound))
            pad->guitar = true;             // true guitar/drum device or explicit custom guitar layout only
    } else {
        static const uint32_t menu[CB_COUNT] = {BTN_CROSS, BTN_CIRCLE, BTN_TRIANGLE, BTN_SQUARE, BTN_R, BTN_DOWN, BTN_UP,
                                                BTN_SELECT, 0, 0};
        for (int b = 0; b < CB_COUNT; b++)
            if (on[b] > 0.5f)
                pad->buttons |= menu[b];
    }
    if (on[CB_START] > 0.5f)
        pad->buttons |= BTN_START;
}

int plat_ctrl_count(void)
{
    return ndev;
}

const char * plat_ctrl_name(int dev)
{
    return dev >= 0 && dev < ndev ? devs[dev].name : "";
}

int plat_ctrl_kind(int dev)
{
    return dev >= 0 && dev < ndev ? devs[dev].kind : 0;
}

bool plat_ctrl_pad(int dev)
{
    return dev >= 0 && dev < ndev && devs[dev].gc && devs[dev].kind == 0 && !devs[dev].bound;
}

bool plat_ctrl_bound(int dev)
{
    return dev >= 0 && dev < ndev && devs[dev].bound;
}

bool plat_pad_bound(int dev)
{
    return dev >= 0 && dev < ndev && devs[dev].pad_bound;
}

void plat_pad_forget(int dev)
{
    if (dev < 0 || dev >= ndev)
        return;
    memset(devs[dev].pad_map, 0, sizeof(devs[dev].pad_map));
    devs[dev].pad_bound = false;
}

void plat_ctrl_quiet(bool on)
{
    ctrl_quiet = on;
}

int plat_ctrl_new(void)
{
    int n = ctrl_new;
    ctrl_new = -1;
    return n;
}

void plat_pad_capture_reset(int dev)
{
    plat_ctrl_capture_reset(dev);
    if (dev >= 0 && dev < ndev) {
        devs[dev].press_gc = 0;
        devs[dev].press_btn = 0;
        memset(devs[dev].press_hat, 0, sizeof(devs[dev].press_hat));
    }
}

bool plat_pad_capture(int dev, char * what, int size)
{
    if (dev < 0 || dev >= ndev)
        return false;
    Dev * d = &devs[dev];
    if (!d->gc)
        return plat_ctrl_capture(dev, what, size);
    static uint32_t pad_capture_seen[MAX_DEV];
    static double pad_capture_at[MAX_DEV];
    int slot = (int)(d - devs);
    double now = SDL_GetTicks() / 1000.0;
    if (now - pad_capture_at[slot] < 0.20)
        return false;
    static const SDL_GameControllerButton buttons[] = {
        SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_GUIDE, SDL_CONTROLLER_BUTTON_START,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
        SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
        SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT
    };
    for (size_t k = 0; k < sizeof(buttons) / sizeof(buttons[0]); k++) {
        SDL_GameControllerButton b = buttons[k];
        uint32_t bit = 1u << b;
        bool held = SDL_GameControllerGetButton(d->gc, b) != 0;
        if (held && !(pad_capture_seen[slot] & bit)) {
            pad_capture_seen[slot] |= bit;
            pad_capture_at[slot] = SDL_GetTicks() / 1000.0;
            snprintf(what, size, "gc%d", (int)b);
            d->press_gc &= ~bit;
            return true;
        }
        if (!held)
            pad_capture_seen[slot] &= ~bit;
    }
    return plat_ctrl_capture(dev, what, size);
}

void plat_pad_set(int dev, int lane, const char * what)
{
    if (dev < 0 || dev >= ndev || lane < 0 || lane >= 19)
        return;
    Bind next;
    if (!what || !bind_parse(what, &next)) {
        memset(&devs[dev].pad_map[lane], 0, sizeof(devs[dev].pad_map[lane]));
        return;
    }
    // A physical input belongs to one lane/action of the song, and to one of the menus: never two lanes at once. The
    // song's and the menus' are apart, though (Start and Select are in both): L1 is Red in a song and L in a menu, and
    // setting the menus' L took it off Red - after the whole set-up a pad was left with two lanes of five
#define PAD_IN_SONG(t) ((t) < 5 || (t) >= 15)
#define PAD_IN_MENU(t) ((t) >= 5 && (t) < 17)
    for (int old = 0; old < 19; old++) {
        if (old == lane || !((PAD_IN_SONG(old) && PAD_IN_SONG(lane)) || (PAD_IN_MENU(old) && PAD_IN_MENU(lane))))
            continue;
        Bind * b = &devs[dev].pad_map[old];
        if (b->kind == next.kind && b->idx == next.idx &&
            (next.kind != 2 || b->dir == next.dir) &&
            (next.kind != 3 || (b->dir == next.dir && b->rest == next.rest))) {
            memset(b, 0, sizeof(*b));
        }
    }
    devs[dev].pad_map[lane] = next;
    devs[dev].pad_bound = true;
}

void plat_ctrl_capture_reset(int dev)
{
    if (dev < 0 || dev >= ndev)
        return;
    Dev * d = &devs[dev];
    SDL_JoystickUpdate();
    int nb = SDL_JoystickNumButtons(d->js), nh = SDL_JoystickNumHats(d->js), na = SDL_JoystickNumAxes(d->js);
    for (int i = 0; i < nb && i < 64; i++)
        d->cb[i] = SDL_JoystickGetButton(d->js, i);
    for (int i = 0; i < nh && i < 8; i++)
        d->ch[i] = SDL_JoystickGetHat(d->js, i);
    for (int i = 0; i < na && i < 16; i++)
        if (!d->ca_held[i])
            d->ca[i] = SDL_JoystickGetAxis(d->js, i);
}

bool plat_ctrl_capture(int dev, char * what, int size)
{
    if (dev < 0 || dev >= ndev)
        return false;
    Dev * d = &devs[dev];
    int nb = SDL_JoystickNumButtons(d->js), nh = SDL_JoystickNumHats(d->js), na = SDL_JoystickNumAxes(d->js);
    for (int i = 0; i < nb && i < 64; i++) {
        uint8_t now = SDL_JoystickGetButton(d->js, i);
        if (now && !d->cb[i]) {
            d->cb[i] = 1;
            snprintf(what, size, "b%d", i);
            return true;
        }
        if (!now)
            d->cb[i] = 0;                       // let go: it can be the next one
    }
    for (int i = 0; i < nh && i < 8; i++) {
        uint8_t now = SDL_JoystickGetHat(d->js, i), fresh = now & ~d->ch[i];
        d->ch[i] = now;
        if (fresh) {
            snprintf(what, size, "h%d%c", i, fresh & SDL_HAT_UP ? 'u' : fresh & SDL_HAT_DOWN ? 'd' : fresh & SDL_HAT_LEFT ? 'l' : 'r');
            return true;
        }
    }
    for (int i = 0; i < na && i < 16; i++) {
        int tr = axis_true_rest(d, i);
        if (tr && abs(tr - d->ca[i]) > 40000 && !d->ca_held[i])
            d->ca[i] = (int16_t)tr;             // (a trigger held as the set-up began: its rest is its other end)
        int now = SDL_JoystickGetAxis(d->js, i), off = now - d->ca[i];
        if (d->ca_held[i]) {
            if (abs(off) < 6000)
                d->ca_held[i] = false;          // back where it rests: it can be the next one
            continue;
        }
        if (abs(off) > 16000) {
            d->ca_held[i] = true;
            snprintf(what, size, "a%d%c@%d", i, off > 0 ? '+' : '-', d->ca[i]);
            return true;
        }
    }
    return false;
}

void plat_ctrl_set(int dev, int bind, const char * what)
{
    if (dev < 0 || dev >= ndev || bind < 0 || bind >= CB_COUNT)
        return;
    Dev * d = &devs[dev];
    if (!what || !bind_parse(what, &d->map[bind]))
        memset(&d->map[bind], 0, sizeof(d->map[bind]));
    d->bound = false;
    for (int b = 0; b < CB_COUNT; b++)
        d->bound |= d->map[b].kind != 0;
}

void plat_ctrl_forget(int dev)
{
    if (dev < 0 || dev >= ndev)
        return;
    memset(devs[dev].map, 0, sizeof(devs[dev].map));
    devs[dev].bound = false;
}

void plat_ctrl_restore(int dev)
{
    plat_ctrl_forget(dev);
    if (dev < 0 || dev >= ndev)
        return;
    for (int k = 0; k < nsaved; k++)
        if (!strcmp(saved[k].guid, devs[dev].guid)) {
            memcpy(devs[dev].map, saved[k].map, sizeof(devs[dev].map));
            devs[dev].bound = true;
        }
}
static bool alt_enter;          // Alt+Enter switched the screen: not a press of Start as well           // a phone's back button: Circle for a frame

typedef struct {
    int64_t frame;
    char what[16];
    uint32_t buttons;
    float x, y;
    char name[128];
} ScriptLine;
static ScriptLine * script;
static int script_count, script_pos;
static uint32_t script_buttons;
static Uint8 script_keys[SDL_NUM_SCANCODES];     // ("key Z down": the keyboard itself, not a button of player 1's)
static bool script_typed;
static char pending_shot[128];          // taken from the next frame, before it's shown
static bool script_touch;
static float script_bar;
static int64_t audio_frames;
static float script_tx, script_ty;
static bool script_overlay;
static char script_text[256];
static bool script_text_ready;
#ifdef __PROSPERO__
bool ps5_pad_motion(const char * user, float g[3]);     // (tools/ps5/title.c)
#endif
static bool typing;                     // plat_text_begin: the keyboard types, not presses
static char typed[256];
static int text_result;                 // 1 entered, -1 cancelled

static uint32_t button_named(const char * s)
{
    static const struct { const char * name; uint32_t bit; } names[] = {
        {"up", BTN_UP}, {"down", BTN_DOWN}, {"left", BTN_LEFT}, {"right", BTN_RIGHT}, {"cross", BTN_CROSS},
        {"circle", BTN_CIRCLE}, {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE}, {"l", BTN_L}, {"r", BTN_R},
        {"start", BTN_START}, {"select", BTN_SELECT},
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(s, names[i].name) == 0)
            return names[i].bit;
    fprintf(stderr, "script: unknown button %s\n", s);
    return 0;
}

#if !defined(__ANDROID__)
// tests: a virtual pad plugged in or pulled out
static void vpad_plug(int i, bool in)
{
    if (i < 0 || i > 3 || in == (vpads[i] != NULL))
        return;
    if (!in) {
        SDL_JoystickID id = SDL_JoystickInstanceID(vpads[i]);
        SDL_JoystickClose(vpads[i]);
        vpads[i] = NULL;
        for (int k = 0; k < SDL_NumJoysticks(); k++)
            if (SDL_JoystickGetDeviceInstanceID(k) == id)
                SDL_JoystickDetachVirtual(k);
        return;
    }
    int vi = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    vpads[i] = vi >= 0 ? SDL_JoystickOpen(vi) : NULL;
}

static void vpad_press(int i, uint32_t b, bool down)
{
    static const struct { uint32_t bit; int button; } m[] = {
        {BTN_UP, SDL_CONTROLLER_BUTTON_DPAD_UP}, {BTN_DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN}, {BTN_LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT},
        {BTN_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT}, {BTN_CROSS, SDL_CONTROLLER_BUTTON_A}, {BTN_CIRCLE, SDL_CONTROLLER_BUTTON_B},
        {BTN_SQUARE, SDL_CONTROLLER_BUTTON_X}, {BTN_TRIANGLE, SDL_CONTROLLER_BUTTON_Y}, {BTN_L, SDL_CONTROLLER_BUTTON_LEFTSHOULDER},
        {BTN_R, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}, {BTN_START, SDL_CONTROLLER_BUTTON_START}, {BTN_SELECT, SDL_CONTROLLER_BUTTON_BACK}};
    for (size_t k = 0; k < sizeof(m) / sizeof(m[0]) && i >= 0 && i < 4 && vpads[i]; k++)
        if (b & m[k].bit)
            SDL_JoystickSetVirtualButton(vpads[i], m[k].button, down);
}
#endif

static void load_script(const char * path)
{
    FILE * f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "script: can't open %s\n", path);
        return;
    }
    char line[512];
    int cap = 0;
    while (fgets(line, sizeof(line), f)) {
        ScriptLine l;
        memset(&l, 0, sizeof(l));
        char * tok = strtok(line, " \t\r\n");
        if (!tok || tok[0] == '#')
            continue;
        l.frame = atoll(tok);
        tok = strtok(NULL, " \t\r\n");
        if (!tok)
            continue;
        snprintf(l.what, sizeof(l.what), "%s", tok);
        if (strcmp(l.what, "text") == 0) {
            tok = strtok(NULL, "\r\n");
            snprintf(l.name, sizeof(l.name), "%s", tok ? tok : "");
        }
        while (strcmp(l.what, "text") != 0 && (tok = strtok(NULL, " \t\r\n"))) {
            if (strcmp(l.what, "shot") == 0 || strcmp(l.what, "overlay") == 0)
                snprintf(l.name, sizeof(l.name), "%s", tok);
            else if (strcmp(l.what, "suspend") == 0 || strcmp(l.what, "sleep") == 0 || strcmp(l.what, "bar") == 0)
                l.x = atof(tok);
            else if (strcmp(l.what, "touch") == 0 || strcmp(l.what, "finger") == 0) {
                l.x = atof(tok);
                tok = strtok(NULL, " \t\r\n");
                l.y = tok ? atof(tok) : 0;
                tok = strtok(NULL, " \t\r\n");
                l.buttons = tok ? (uint32_t)atoi(tok) : 0;      // which finger (0 the first)
            } else if (strcmp(l.what, "unfinger") == 0) {
                l.buttons = (uint32_t)atoi(tok);
            } else if (strcmp(l.what, "vpad") == 0) {
                l.x = atof(tok);
                tok = strtok(NULL, " \t\r\n");
                snprintf(l.name, sizeof(l.name), "%s", tok ? tok : "");
                while ((tok = strtok(NULL, " \t\r\n")))
                    l.buttons |= button_named(tok);
            } else if (strcmp(l.what, "key") == 0) {
                snprintf(l.name, sizeof(l.name), "%s", tok);
                tok = strtok(NULL, " \t\r\n");
                l.x = tok && !strcmp(tok, "down");
            } else if (strcmp(l.what, "vjoy") == 0) {
                // tests: the virtual joystick's input ("b3 1", "h0 1", "a2 32767")
                snprintf(l.name, sizeof(l.name), "%s", tok);
                tok = strtok(NULL, " \t\r\n");
                l.x = tok ? (float)atof(tok) : 0;
            } else
                l.buttons |= button_named(tok);
        }
        if (script_count == cap) {
            cap = cap ? cap * 2 : 64;
            script = realloc(script, cap * sizeof(ScriptLine));
        }
        script[script_count++] = l;
    }
    fclose(f);
}

// whether a file can be opened now; the page asked for it if it's one of its own still to come (the browser: a menu's picture is drawn once it's here, and the menu
// goes on meanwhile)
bool plat_asset_here(const char * path)
{
#ifdef __EMSCRIPTEN__
    FILE * f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return true;
    }
    return !EM_ASM_INT({ return window.__ghNeedAsset && window.__ghNeedAsset(UTF8ToString($0)) !== false ? 1 : 0; }, path);
#else
    (void)path;
    return true;
#endif
}

void plat_wait_asset(const char * path)
{
#ifdef __EMSCRIPTEN__
    if (!path)
        return;
    FILE * f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return;
    }
    // the page fetches the pack that has it; false: none has it (a file that's optional: no wait). An older page
    // answers nothing: wait as before
    int listed = EM_ASM_INT({
        if (!window.__ghNeedAsset)
            return 0;
        return window.__ghNeedAsset(UTF8ToString($0)) === false ? 0 : 1;
    }, path);
    if (!listed)
        return;
    // Asyncify is on: sleeping yields to the browser so the fetch can finish.
    for (int i = 0; i < 6000; i++) {
        emscripten_sleep(10);
        f = fopen(path, "rb");
        if (f) {
            fclose(f);
            return;
        }
    }
#else
    (void)path;
#endif
}

#if defined(__linux__) && !defined(__ANDROID__)
// An updated AppImage runs its new binary from <data>/update/linux with the art as links into the AppImage's mount
// (/tmp/.mount_GHVitaXXXXXX/usr/share/ghvita/assets/...). That mount gets a new name every launch, and the AppRun of
// builds up to 768 never re-made links that were already there ("cp -rsn"): from the second launch after an update
// every link was dead and the game had no pictures at all. Any link into an AppImage's assets that leads nowhere is
// pointed at this launch's mount ($APPDIR) again.
static void relink_appimage(const char * dir, int depth)
{
    const char * appdir = getenv("APPDIR");
    static const char key[] = "/usr/share/ghvita/assets/";
    if (!appdir || !appdir[0] || depth > 8)
        return;
    DIR * d = opendir(dir);
    if (!d)
        return;
    static int fixed;
    struct dirent * de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        char p[1200], to[1200], now[1400];
        size_t dl = strlen(dir);
        snprintf(p, sizeof(p), "%s%s%s", dir, dl && dir[dl - 1] == '/' ? "" : "/", de->d_name);
        struct stat st;
        if (lstat(p, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            relink_appimage(p, depth + 1);
            continue;
        }
        if (!S_ISLNK(st.st_mode) || stat(p, &st) == 0)
            continue;                   // a real file, or a link that still leads somewhere
        ssize_t n = readlink(p, to, sizeof(to) - 1);
        if (n <= 0)
            continue;
        to[n] = 0;
        const char * k = strstr(to, key);
        if (!k)
            continue;
        snprintf(now, sizeof(now), "%s%s", appdir, k);
        if (unlink(p) == 0 && symlink(now, p) == 0)
            fixed++;
    }
    closedir(d);
    if (depth == 0 && fixed)
        fprintf(stderr, "assets: %d links to an old AppImage mount pointed at %s again\n", fixed, appdir);
}
#endif

void plat_init(void)
{
    const char * e;
    if ((e = getenv("GHV_DATA")))
        snprintf(data_dir, sizeof(data_dir), "%s/", e);
    if ((e = getenv("GHV_ASSETS")))
        snprintf(asset_dir, sizeof(asset_dir), "%s/", e);
    if ((e = getenv("GHV_SHOTS")))
        snprintf(shot_dir, sizeof(shot_dir), "%s", e);
#if defined(__linux__) && !defined(__ANDROID__)
    relink_appimage(asset_dir, 0);
    {
        // the player's own art beside the game's (<data>/assets/: what a public build can't carry, kept by the player):
        // both seen as one folder of links, theirs first
        char mine[600], merged[600], a[1200], b[1200];
        snprintf(mine, sizeof(mine), "%sassets", data_dir);
        DIR * dm = opendir(mine);
        if (dm) {
            snprintf(merged, sizeof(merged), "%stmp/assets_seen", data_dir);
            char cmd[1300];
            snprintf(a, sizeof(a), "%stmp", data_dir);
            mkdir(a, 0777);
            snprintf(cmd, sizeof(cmd), "%s", merged);
            DIR * old = opendir(merged);
            if (old) {
                struct dirent * de;
                while ((de = readdir(old)))
                    if (de->d_name[0] != '.') {
                        snprintf(a, sizeof(a), "%s/%s", merged, de->d_name);
                        unlink(a);
                    }
                closedir(old);
            }
            mkdir(merged, 0777);
            struct dirent * de;
            while ((de = readdir(dm)))
                if (de->d_name[0] != '.') {
                    snprintf(a, sizeof(a), "%s/%s", mine, de->d_name);
                    snprintf(b, sizeof(b), "%s/%s", merged, de->d_name);
                    if (symlink(a, b) != 0) {}
                }
            closedir(dm);
            DIR * dg = opendir(asset_dir);
            while (dg && (de = readdir(dg)))
                if (de->d_name[0] != '.') {
                    snprintf(a, sizeof(a), "%s%s", asset_dir, de->d_name);
                    snprintf(b, sizeof(b), "%s/%s", merged, de->d_name);
                    if (symlink(a, b) != 0) {}      // (already there: the player's own wins)
                }
            if (dg) {
                closedir(dg);
                snprintf(asset_dir, sizeof(asset_dir), "%s/", merged);
            }
        }
    }
#endif
    fixed_clock = getenv("GHV_FIXED") && atoi(getenv("GHV_FIXED"));
    if ((e = getenv("GHV_SCRIPT")))
        load_script(e);
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");          // fingers are fingers, not a mouse as well
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait");
#ifdef _WIN32
    SDL_SetMainReady();             // main() is the game's own, not SDL2main's
#endif
    if (getenv("GHV_VJOY") || getenv("GHV_VPADS"))
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // (tests: the window is hidden, so unfocused)
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER);
#ifdef __PROSPERO__
    ps5_mic_open(512, 16000);           // early: a late AudioIn service or port may be refused
#endif
    haptic_open();
#if !defined(__ANDROID__)
    for (int i = 0; getenv("GHV_VPADS") && i < atoi(getenv("GHV_VPADS")) && i < 4; i++)
        vpad_plug(i, true);
    if ((e = getenv("GHV_VJOY"))) {
        // tests: a joystick nothing knows (12 buttons, 4 axes, a hat), its input from the script's "vjoy" lines;
        // GHV_VJOY=gc is the same as a controller SDL recognises (a pad, 15 buttons, 6 axes)
        bool gc = strcmp(e, "gc") == 0;
        int vi = SDL_JoystickAttachVirtual(gc ? SDL_JOYSTICK_TYPE_GAMECONTROLLER : SDL_JOYSTICK_TYPE_UNKNOWN,
                                           gc ? 6 : 4, gc ? 15 : 12, 1);
        vjoy = vi >= 0 ? SDL_JoystickOpen(vi) : NULL;
        if (gc && vjoy) {
            char guid[64], map[768];
            SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(vjoy), guid, sizeof(guid));
            snprintf(map, sizeof(map), "%s,Virtual Arcade Pad,a:b0,b:b1,x:b2,y:b3,back:b4,start:b5,"
                     "leftshoulder:b6,rightshoulder:b7,lefttrigger:a4,righttrigger:a5,"
                     "leftx:a0,lefty:a1,rightx:a2,righty:a3,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,",
                     guid);
            SDL_GameControllerAddMapping(map);
        }
    }
#endif
#ifdef __ANDROID__
    // the art is unpacked into the app's own storage by GHVitaActivity before this runs; songs and saves go where a
    // file manager can reach them (Android/data/<package>/files)
    snprintf(asset_dir, sizeof(asset_dir), "%s/assets/", SDL_AndroidGetInternalStoragePath());
    const char * ext = SDL_AndroidGetExternalStoragePath();
    snprintf(data_dir, sizeof(data_dir), "%s/", ext ? ext : SDL_AndroidGetInternalStoragePath());
#endif
#if defined(GHV_ES)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#elif defined(__EMSCRIPTEN__)
    // (WebGL 2, and the first where a browser hasn't got it)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#elif defined(GHV_ES3)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#elif defined(GHV_CORE)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#ifdef GHV_CORE
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);      // (the window's only where gl_core.c's own screen is put)
#elif !defined(__EMSCRIPTEN__)
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);     // the 3D band
#endif
    Uint32 wflags = SDL_WINDOW_OPENGL;
#ifdef __PROSPERO__
    SDL_SetHint(SDL_HINT_THREAD_STACK_SIZE, "4194304");     // (its own threads' is a fraction of a PC's)
#elif defined(__ANDROID__)
    wflags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE;
#else
    // a PC: a window that can be resized, opened full screen as a game is (F11 or Alt+Enter switches; the choice is
    // kept in data/windowed.txt). Tests (a script, a set window) keep their plain window
    wflags |= SDL_WINDOW_RESIZABLE;
    if (getenv("GHV_HIDDEN"))               // tests: a window that never shows (no pop-up over the desktop)
        wflags |= SDL_WINDOW_HIDDEN;
    {
        char wp[600];
        snprintf(wp, sizeof(wp), "%swindowed.txt", data_dir);
        FILE * wf = fopen(wp, "r");
        bool windowed = wf != NULL;
        if (wf)
            fclose(wf);
        if (!windowed && !getenv("GHV_SCRIPT") && !getenv("GHV_WINDOW") && !getenv("GHV_FIXED") && !getenv("GHV_HIDDEN"))
            wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
#endif
    int ww = SCREEN_W, wh = SCREEN_H;
    if ((e = getenv("GHV_WINDOW")))                 // tests: a window of another shape ("1280x600")
        sscanf(e, "%dx%d", &ww, &wh);
#ifdef __EMSCRIPTEN__
    {
        // A page is never "full screen" here: SDL then gave the canvas the whole screen's pixels (1707x1067) while the
        // page's own style shows it in a 960:544 box, so every frame was squeezed into another shape (the band's
        // models looked wrong in the browser). Its pixels are the box it's shown in, on this screen's pixel density
        wflags &= ~SDL_WINDOW_FULLSCREEN_DESKTOP;
        // Its pixels: the box's own on the page (not times the screen's density: a 2x laptop screen had it drawing
        // 1600 wide, nearly three times the 960x544 it drew before, and a slow machine went from ~20 frames a second to
        // ~5), at most 1280 wide; the game steps it down to 960 itself while frames run slow (plat_web_res)
        int bw = EM_ASM_INT({
            var w = Math.min(window.innerWidth, window.innerHeight * 960 / 544);
            return Math.round(w) | 0;
        });
        bw = bw < SCREEN_W ? SCREEN_W : bw > WEB_RES_MAX ? WEB_RES_MAX : bw;
        web_res_top = bw;
        if (!getenv("GHV_WINDOW")) {
            ww = bw;
            wh = bw * SCREEN_H / SCREEN_W;
        }
    }
#endif
#ifndef __EMSCRIPTEN__
    // 4x anti-aliasing (the Vita has its 2x: plat_vita.c): the band's hair is solid cut shapes, as World Tour made it,
    // and without it each lock's edge was a staircase, the guitars' necks and the highway's far lines crawled. A phone
    // or a PC that can't do it gets the window without it
    bool msaa = !getenv("GHV_NOMSAA");
    int msaa_n = 4, chosen = 1;
#ifndef __ANDROID__
    chosen = smooth_kept();                         // (Options > Smooth edges)
    if (chosen != 1)
        msaa_n = chosen, msaa = msaa && chosen > 0;
#endif
    if ((e = getenv("GHV_MSAA"))) {                 // tests: another sample count (0 turns it off)
        msaa_n = atoi(e) < 0 ? 0 : atoi(e);
        msaa = msaa_n > 0;
    }
    if (msaa && chosen == 1 && (wflags & SDL_WINDOW_FULLSCREEN_DESKTOP)) {
        // a game rendered at the desktop's own size: on a 1600p or 4K screen 4x anti-aliasing over a 960x544 picture
        // is four samples of ten million pixels, for no visible gain over two (the machine's GPU and fans paid for it)
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w * dm.h > 1920 * 1080 + 1920 * 1080 / 2)
            msaa_n = 2;
    }
#ifdef GHV_CORE
    int smooth = msaa ? msaa_n : 0;                 // (its own screen's: the window has none)
    msaa = false;
#ifdef __PROSPERO__
    // (four samples a pixel or none is what its driver has; at 4K the picture's as fine as four at 1080p, and four of those would be more than its room for pictures drawn into)
    int mw = 0, mh = 0;
    if (getenv("GHV_PS5_MODE"))
        sscanf(getenv("GHV_PS5_MODE"), "%dx%d", &mw, &mh);
    smooth = !smooth || (mh > 1440 && chosen == 1) ? 0 : 4;
#endif
#endif
    if (msaa) {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, msaa_n);
    }
#endif
    window = SDL_CreateWindow("Stage Dive", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, wflags);
#ifndef __EMSCRIPTEN__
    if (!window && msaa) {
        plat_log("no anti-aliased window (%s): a plain one", SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
        msaa = false;
        window = SDL_CreateWindow("Stage Dive", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, wflags);
    }
#endif
    if (!window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        exit(1);
    }
#ifdef __EMSCRIPTEN__
    // (the page's style sizes it on the screen, not the pixel size SDL wrote onto the element)
    EM_ASM({
        var c = Module['canvas'] || document.getElementById('canvas');
        if (c) {
            c.style.width = '';
            c.style.height = '';
        }
    });
    plat_log("page: the picture %dx%d", ww, wh);
#endif
#ifdef __EMSCRIPTEN__
    // (a laptop with two graphics cards: the quick one, where the browser lets a page ask)
    EM_ASM({
        var c = Module['canvas'] || document.getElementById('canvas');
        if (c && !c.__ghAsk) {
            var ask = c.__ghAsk = c.getContext;
            c.getContext = function (kind, how) {
                how = how || {};
                how.powerPreference = 'high-performance';
                return ask.call(c, kind, how);
            };
        }
    });
#endif
    context = SDL_GL_CreateContext(window);
#ifdef __EMSCRIPTEN__
    if (!context) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        context = SDL_GL_CreateContext(window);
    }
#endif
#ifndef __EMSCRIPTEN__
    if (!context && msaa) {
        plat_log("no anti-aliased context (%s): a plain one", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
        window = SDL_CreateWindow("Stage Dive", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, wflags);
        if (!window) {
            fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
            exit(1);
        }
        context = SDL_GL_CreateContext(window);
    }
    if (context) {
        int got = 0;
        SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &got);
        plat_log("anti-aliasing: %dx", got);
    }
#endif
#ifdef __EMSCRIPTEN__
    if (!context) {
        /* Some mobile browsers reject depth/stencil combos; retry with minimal attributes. */
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
        context = SDL_GL_CreateContext(window);
    }
    if (!context) {
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
        context = SDL_GL_CreateContext(window);
    }
#endif
    if (!context) {
        const char *err = SDL_GetError();
        plat_log("SDL_GL_CreateContext: %s", err);
#ifdef __EMSCRIPTEN__
        EM_ASM({
            var msg = UTF8ToString($0);
            if (window.ghFatal) { window.ghFatal('WebGL: ' + msg); }
            else { console.error('WebGL falhou: ' + msg); }
            var l = document.getElementById('load');
            if (l) { l.classList.add('hidden'); }
        }, err);
        emscripten_exit_with_live_runtime();
        return;
#else
        exit(1);
#endif
    }
    SDL_GL_GetDrawableSize(window, &win_w, &win_h);
#ifdef GHV_CORE
    if (!gc_init(win_w, win_h, smooth)) {
        plat_log("gl core: this graphics card can't");
        exit(1);
    }
#ifdef __PROSPERO__
    sceSystemServiceHideSplashScreen();
#endif
#endif
    plat_vsync(cfg.vsync);
    start_us = (int64_t)(SDL_GetPerformanceCounter() * 1000000.0 / SDL_GetPerformanceFrequency());
}

#ifdef __PROSPERO__
void catchReturnFromMain(int status);
#endif
void plat_quit(void)
{
#ifdef __PROSPERO__
    if (mic_port >= 0)
        ps5_mic_close(mic_port);
    catchReturnFromMain(0);             // (the system closes the title: tools/ps5/title.c)
#endif
    if (getenv("GHV_FPSLOG")) {         // tests: the rate actually drawn (to check the cap and what a panel does)
        int64_t us = (int64_t)(SDL_GetPerformanceCounter() * 1000000.0 / SDL_GetPerformanceFrequency()) - start_us;
        fprintf(stderr, "fps %.1f (%u frames in %.2f s)\n", us > 0 ? frame_number * 1e6 / us : 0, (unsigned)frame_number, us / 1e6);
    }
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
}

// tests: a song's clock from the same instant each run (the menus before it take as many pictures as loading does, never twice the same, and everything that goes by the clock came out differently)
void plat_test_song(void)
{
    if (!fixed_clock)
        return;
    skip_us += 5000000000LL - plat_now_us();
    srand(1);
}

int64_t plat_now_us(void)
{
    static int64_t skew;                // tests: this copy's clock set ahead (seconds, two copies playing together)
    static bool skew_read;
    if (!skew_read) {
        skew_read = true;
        skew = getenv("GHV_CLOCK_SKEW") ? (int64_t)(atof(getenv("GHV_CLOCK_SKEW")) * 1e6) : 0;
    }
    static int64_t fixed_fps;
    if (!fixed_fps)
        fixed_fps = getenv("GHV_FIXED_FPS") && atoi(getenv("GHV_FIXED_FPS")) > 0 ? atoi(getenv("GHV_FIXED_FPS")) : 60;
    if (fixed_clock)
        return frame_number * 1000000 / fixed_fps + skip_us + skew;
    return (int64_t)(SDL_GetPerformanceCounter() * 1000000.0 / SDL_GetPerformanceFrequency()) - start_us + skew;
}

static Pad extra_pad[3];               // players 2 to 4 of this device: their pads, as this frame's plat_poll left them

bool plat_poll_player(int p, Pad * out)
{
    // (false where no device is theirs: an all-zero pad isn't somebody there with nothing pressed)
    bool there = false;
    for (int k = 0; k < 4 && p > 0 && p < 4; k++)
        there |= plat_seat_there(k) && seat_player(k) == p;
    if (there)
        *out = extra_pad[p - 1];
    else
        memset(out, 0, sizeof(*out));
    return there;
}

// a key from the settings can be unbound or stale: never index the state with a bad scancode
static bool key_down(const Uint8 * k, int sc)
{
    return sc > 0 && sc < SDL_NUM_SCANCODES && k[sc] != 0;
}

#ifdef __EMSCRIPTEN__
// The browser's picture size, stepped down while frames run slow and back up while there's time to spare: 1280 wide
// at most (the page's box on the screen), 960 at least (the game's own size). Returns false when it can't go further
bool plat_web_res(int dir)
{
    int w = win_w, to = dir < 0 ? w - 160 : w + 160;
    to = to < SCREEN_W ? SCREEN_W : to > web_res_top ? web_res_top : to;
    if (to == w || !window)
        return false;
    SDL_SetWindowSize(window, to, to * SCREEN_H / SCREEN_W);
    EM_ASM({
        var c = Module['canvas'] || document.getElementById('canvas');
        if (c) {
            c.style.width = '';
            c.style.height = '';
        }
    });
    SDL_GL_GetDrawableSize(window, &win_w, &win_h);
    plat_log("page: the picture %dx%d (frames %s)", win_w, win_h, dir < 0 ? "slow" : "quick again");
    return true;
}
#else
bool plat_web_res(int dir)
{
    (void)dir;
    return false;
}
#endif

// An unassigned Cross has exactly one job. Down is an alternative for open guitar notes.
static void pad_song_extras(Pad *tgt, bool kick, bool strumless, bool cross, bool down)
{
    if (cross && !kick && !strumless)
        tgt->buttons |= BTN_SELECT;
    if ((kick && cross) || (!kick && strumless && (cross || down)))
        tgt->key_frets |= 1u << 5;
}

bool plat_poll(Pad * pad)
{
    memset(pad, 0, sizeof(*pad));
    memset(extra_pad, 0, sizeof(extra_pad));
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT)
            return false;
        if (ev.type == SDL_WINDOWEVENT && (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESIZED))
            SDL_GL_GetDrawableSize(window, &win_w, &win_h);
        if (ev.type == SDL_FINGERDOWN || ev.type == SDL_FINGERMOTION || ev.type == SDL_FINGERUP) {
            int at = -1, spare = -1;
            for (int i = 0; i < MAX_TOUCH; i++) {
                if (fingers[i].down && fingers[i].id == ev.tfinger.fingerId)
                    at = i;
                else if (!fingers[i].down && spare < 0)
                    spare = i;
            }
            if (at < 0 && ev.type != SDL_FINGERUP)
                at = spare;
            if (at >= 0) {
                fingers[at].id = ev.tfinger.fingerId;
                fingers[at].down = ev.type != SDL_FINGERUP;
                to_screen(ev.tfinger.x, ev.tfinger.y, &fingers[at].x, &fingers[at].y);
            }
        }
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode > 0)
            last_key_sc = ev.key.keysym.scancode;    // the remap screen takes the next key pressed
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_AC_BACK)
            back_key = true;
        if (ev.type == SDL_MOUSEWHEEL && !song_keys)
            wheel += ev.wheel.y;        // the wheel scrolls a list, a step a notch
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE && !typing && !ev.key.repeat)
            esc_key = true;
        // the last thing played on: the screen, or a controller/keyboard (a phone's pads go while it's those)
        if (ev.type == SDL_FINGERDOWN)
            input_last = 1, pad_last = false;
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat && !typing && hw_key(ev.key.keysym.sym))
            input_last = 2, pad_last = false;
        if (ev.type == SDL_JOYBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_JOYHATMOTION) {
            SDL_JoystickID w = ev.type == SDL_JOYBUTTONDOWN ? ev.jbutton.which : ev.type == SDL_JOYHATMOTION ? ev.jhat.which : ev.cbutton.which;
            if (!dev_sensor(SDL_JoystickFromInstanceID(w)))
                input_last = 2, pad_last = true, pad_last_id = w;
        }
        if (ev.type == SDL_JOYDEVICEADDED) {
            int was = ndev;
            dev_add(ev.jdevice.which);
            if (ndev > was && !dev_sensor(devs[ndev - 1].js))
                input_last = 2;         // plugged in (or paired): the pads go straight away
        }
        if (ev.type == SDL_JOYDEVICEREMOVED)
            dev_remove(ev.jdevice.which);
        // a press quicker than a frame: kept for this frame's poll (a guitar's strum goes and comes back in a few ms)
        if (ev.type == SDL_JOYBUTTONDOWN)
            joy_press(ev.jbutton.which, ev.jbutton.button, -1, false);
        if (ev.type == SDL_JOYHATMOTION)
            joy_press(ev.jhat.which, ev.jhat.hat, ev.jhat.value, false);
        if (ev.type == SDL_CONTROLLERBUTTONDOWN)
            joy_press(ev.cbutton.which, ev.cbutton.button, -1, true);
#ifndef __ANDROID__
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat && (ev.key.keysym.sym == SDLK_F11 ||
            ((ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER) && (ev.key.keysym.mod & KMOD_ALT)))) {
            // full screen and back, remembered for next time
            plat_full_screen(!plat_full_screen(-1));
            SDL_GL_GetDrawableSize(window, &win_w, &win_h);
            alt_enter = true;
        }
#endif
        if (!typing)
            continue;
        if (ev.type == SDL_TEXTINPUT && strlen(typed) + strlen(ev.text.text) < sizeof(typed))
            strcat(typed, ev.text.text);
        else if (ev.type == SDL_KEYDOWN) {
            size_t n = strlen(typed);
            if (ev.key.keysym.sym == SDLK_BACKSPACE && n) {
                while (n > 0 && ((unsigned char)typed[n - 1] & 0xC0) == 0x80)
                    n--;
                typed[n ? n - 1 : 0] = 0;
            } else if (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER)
                text_result = 1;
            else if (ev.key.keysym.sym == SDLK_ESCAPE)
                text_result = -1;
        }
    }
    int nk = 0;
    const Uint8 * k = SDL_GetKeyboardState(&nk);
    if (script_typed) {
        static Uint8 both[SDL_NUM_SCANCODES];
        for (int i = 0; i < SDL_NUM_SCANCODES; i++)
            both[i] = (i < nk && k[i]) || script_keys[i];
        k = both;
    }
    Pad * const kb = seat_player(own_seat) ? &extra_pad[seat_player(own_seat) - 1] : pad;      // (whoever the keyboard is)
    static const struct { int action; uint32_t bit; } keys[] = {
        {KM_UP, BTN_UP}, {KM_DOWN, BTN_DOWN}, {KM_LEFT, BTN_LEFT},
        {KM_RIGHT, BTN_RIGHT}, {KM_CROSS, BTN_CROSS}, {KM_CIRCLE, BTN_CIRCLE},
        {KM_SQUARE, BTN_SQUARE}, {KM_TRIANGLE, BTN_TRIANGLE}, {KM_L, BTN_L},
        {KM_R, BTN_R}, {KM_START, BTN_START}, {KM_SELECT, BTN_SELECT},
    };
    if (alt_enter && !key_down(k, cfg.key_sc[KM_START]))
        alt_enter = false;              // Start's let go: it's Start again
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && !typing; i++) {
        if (keys[i].action == KM_START && alt_enter)
            continue;
        if (song_keys && keys[i].action != KM_START && keys[i].action != KM_SELECT)
            continue;                   // in a song the keyboard is frets and the strum (Start pauses, Select Star Power)
        if (key_down(k, cfg.key_sc[keys[i].action]))
            kb->buttons |= keys[i].bit;
    }
    if (song_keys && !typing) {
        // the frets as the keyboard plays them: one hand on A S D F G, or two on A S and J K L; the open note's own key
        static const struct { int action, lane, layout; } fk[] = {
            {KM_GREEN, 0, -1}, {KM_RED, 1, -1}, {KM_YELLOW, 2, 0}, {KM_BLUE, 3, 0}, {KM_ORANGE, 4, 0},
            {KM_YELLOW2, 2, 1}, {KM_BLUE2, 3, 1}, {KM_ORANGE2, 4, 1}, {KM_OPEN, 5, -1},
            // Arcade (layout 2): two hands, A S and J K L, Yellow on either hand's inside key (D or J)
            {KM_YELLOW, 2, 2}, {KM_YELLOW2, 2, 2}, {KM_BLUE2, 3, 2}, {KM_ORANGE2, 4, 2}};
        for (size_t i = 0; i < sizeof(fk) / sizeof(fk[0]); i++)
            if ((fk[i].layout < 0 || fk[i].layout == key_layout) && key_down(k, cfg.key_sc[fk[i].action]))
                kb->key_frets |= (uint8_t)(1u << fk[i].lane);
        kb->key_strum = (key_down(k, cfg.key_sc[KM_STRUM_UP]) ? 1 : 0) |
                        (key_down(k, cfg.key_sc[KM_STRUM_DOWN]) ? 2 : 0) |
                        (key_down(k, cfg.key_sc[KM_OPEN]) ? 4 : 0);
        if (key_down(k, cfg.key_sc[KM_STAR]))
            kb->buttons |= BTN_SELECT;      // Star Power
        // the whammy, held. A key can't move as a bar does, so held it works the bar up and down five times a second
        if (key_down(k, cfg.key_sc[KM_WHAMMY])) {
            float w = 0.55f + 0.45f * sinf((float)(SDL_GetTicks() % 100000) / 1000.0f * 6.2832f * 5);
            if (w > fabsf(kb->rx))
                kb->rx = w;
        }
    }
    if (back_key) {
        pad->buttons |= BTN_CIRCLE;
        back_key = false;
    }
    static bool wheel_gap;
    if (wheel && !wheel_gap) {
        // a step every other frame (a press needs a frame without it), so a quick spin moves as far as it was turned
        pad->buttons |= wheel > 0 ? BTN_UP : BTN_DOWN;
        wheel += wheel > 0 ? -1 : 1;
        wheel_gap = true;
    } else
        wheel_gap = false;
    if (esc_key) {
        kb->buttons |= song_keys ? BTN_START : BTN_CIRCLE;
        esc_key = false;
    }
    // game controllers: a device set up here plays as it was set up; else an ordinary pad plays L2 L1 R1 R2 Triangle on
    // its lanes (direct press, no strum), and a guitar SDL knows keeps its frets A B Y X and the left shoulder, the
    // strum on the D-pad, Back Star Power, the whammy on the right stick, a guitar's tilt Star Power too. In a menu,
    // the pad as a pad. (With words being typed too: only the keyboard's keys are letters then. None was read, and a PS5, or anybody on a sofa, stood before a keyboard drawn on the screen that no button moved
    // on, not even its Cancel)
    // strumless (the Strum option off, no guitar among the devices, as game.c's guitar_plugged sees them): the D-pad
    // and Cross play nothing as strum or Star Power alone, and the open note needs a button of its own
    bool strumless = false;
    if (song_keys && !cfg.strum) {
        strumless = true;
        for (int i = 0; i < ndev && strumless; i++)
            strumless = devs[i].kind != 1 && !devs[i].bound;
    }
    for (int i = 0; i < ndev && !ctrl_quiet; i++) {
        Dev * dv = &devs[i];
        const int who = seat_player(dv->seat);
        Pad * tgt = who ? &extra_pad[who - 1] : pad;
        const bool kick = song_keys && game_player_lanes(who) > 9;
        {
            int na = SDL_JoystickNumAxes(dv->js);
            for (int a = 0; a < na && a < 16; a++) {
                int v = SDL_JoystickGetAxis(dv->js, a);
                if (v > 30000 && dv->at_hi[a] < 1000000)
                    dv->at_hi[a]++;
                else if (v < -30000 && dv->at_lo[a] < 1000000)
                    dv->at_lo[a]++;
            }
        }
#ifdef __PROSPERO__
        if (ps5_pad_motion(SDL_JoystickName(dv->js), tgt->accel))
            tgt->has_motion = true;
#endif
        if (input_last != 2 && !dev_sensor(dv->js)) {
            // a button held on it (read, not only its events: they're dropped while the window isn't focused)
            int nb = SDL_JoystickNumButtons(dv->js);
            for (int b = 0; b < nb && b < 32; b++)
                if (SDL_JoystickGetButton(dv->js, b))
                    input_last = 2, pad_last = true, pad_last_id = dv->id;
        }
        if (dv->bound && (dv->kind == 1 || dv->kind == 2 || !dv->gc)) {
            bound_poll(dv, tgt);
            continue;
        }
        if (!dv->gc) {
            // a device nothing knows and not yet set up: enough to get round the menus to set it up
            if (!song_keys) {
                uint8_t h = SDL_JoystickNumHats(dv->js) ? SDL_JoystickGetHat(dv->js, 0) : 0;
                if (h & SDL_HAT_UP) tgt->buttons |= BTN_UP;
                if (h & SDL_HAT_DOWN) tgt->buttons |= BTN_DOWN;
                if (h & SDL_HAT_LEFT) tgt->buttons |= BTN_LEFT;
                if (h & SDL_HAT_RIGHT) tgt->buttons |= BTN_RIGHT;
                if (SDL_JoystickGetButton(dv->js, 0)) tgt->buttons |= BTN_CROSS;
                if (SDL_JoystickGetButton(dv->js, 1)) tgt->buttons |= BTN_CIRCLE;
            }
            continue;
        }
        SDL_GameController * gc = dv->gc;
        bool pad_remap = dv->pad_bound && dv->gc, lane_preset = false;
        if (pad_remap) {
            bool any_map = false;
            for (int b = 0; b < 19; b++)
                any_map |= dv->pad_map[b].kind != 0;
            // (lanes set to the very buttons they have anyway are the pad's own: 4-Lane's order comes with them)
            for (int lane = 0; lane < 5; lane++)
                lane_preset |= dv->pad_map[lane].kind != 0 && !bind_is_native(dv, &dv->pad_map[lane], lane);
            for (int t = 15; t < 19; t++)
                for (int lane = 0; lane < 5; lane++)
                    lane_preset |= bind_is_native(dv, &dv->pad_map[t], lane);      // (a lane's button given to Star Power)
            if (!any_map) {
                dv->pad_bound = false;
                pad_remap = false;
            }
        }
#define GB(b) SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_##b)
#define GP(b) (GB(b) || ((dv->press_gc >> SDL_CONTROLLER_BUTTON_##b) & 1))
#ifdef __PROSPERO__
#define GB_BACK (GB(BACK) || GB(TOUCHPAD))      // (the pad's Create button is the system's own)
#else
#define GB_BACK GB(BACK)
#endif
        int16_t lx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        int16_t rx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX), ry = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY);
        if (pad_remap) {
            // A remapped pad keeps its own lane buttons (isolated from the native defaults) and its mapped menu/Start/
            // Select controls. Any target the player skipped still answers to the pad's ordinary default in menus, so
            // a partial remap can never lock them out of the game.
            if (lane_preset && song_keys)
                for (int lane = 0; lane < 5; lane++) {
                    Bind wb = dv->pad_map[lane];
                    float on = 0;
                    if (wb.kind == 4 && ((dv->press_gc >> wb.idx) & 1))
                        on = 1;                 // (pressed and let go between two frames)
                    else if (wb.kind)
                        on = bind_amount(dv, &wb) * (wb.kind == 3 ? 2 : 1);    // (a trigger: a quarter pull, as ever)
                    else {
                        // a lane never set keeps its own button, unless that one was given to something else in the song
                        bool taken = false;
                        for (int t = 0; t < 19; t++)
                            taken |= PAD_IN_SONG(t) && bind_is_native(dv, &dv->pad_map[t], lane);
                        on = taken ? 0 : game_player_lanes(who) == 4 ? pad_native4(dv, lane) : pad_native(dv, lane);
                    }
                    if (on > 0.5f)
                        tgt->key_frets |= (uint8_t)(1u << lane);
                }
            for (int b = 5; b < 19; b++) {
                if (song_keys && !PAD_IN_SONG(b))
                    continue;           // (the menus' buttons are the menus': in a song they'd be a Vita's lanes)
                Bind wb = dv->pad_map[b];
                if (!wb.kind || bind_amount(dv, &wb) <= 0.5f)
                    continue;
                if (b == 5) tgt->buttons |= BTN_UP;
                else if (b == 6) tgt->buttons |= BTN_DOWN;
                else if (b == 7) tgt->buttons |= BTN_LEFT;
                else if (b == 8) tgt->buttons |= BTN_RIGHT;
                else if (b == 9) tgt->buttons |= BTN_CROSS;
                else if (b == 10) tgt->buttons |= BTN_CIRCLE;
                else if (b == 11) tgt->buttons |= BTN_SQUARE;
                else if (b == 12) tgt->buttons |= BTN_TRIANGLE;
                else if (b == 13) tgt->buttons |= BTN_L;
                else if (b == 14) tgt->buttons |= BTN_R;
                else if (b == 15) tgt->buttons |= BTN_START;
                else if (b == 16) tgt->buttons |= BTN_SELECT;
                else if (b == 17) tgt->key_strum |= 8;
                else if (b == 18) tgt->key_strum |= 16;
            }
            if (!song_keys) {
                // Menu defaults for whatever the remap skipped (including Start and Back).
                if (!dv->pad_map[5].kind && (GB(DPAD_UP) || ly < -20000)) tgt->buttons |= BTN_UP;
                if (!dv->pad_map[6].kind && (GB(DPAD_DOWN) || ly > 20000)) tgt->buttons |= BTN_DOWN;
                if (!dv->pad_map[7].kind && (GB(DPAD_LEFT) || lx < -20000)) tgt->buttons |= BTN_LEFT;
                if (!dv->pad_map[8].kind && (GB(DPAD_RIGHT) || lx > 20000)) tgt->buttons |= BTN_RIGHT;
                if (!dv->pad_map[9].kind && GB(A)) tgt->buttons |= BTN_CROSS;
                if (!dv->pad_map[10].kind && GB(B)) tgt->buttons |= BTN_CIRCLE;
                if (!dv->pad_map[11].kind && GB(X)) tgt->buttons |= BTN_SQUARE;
                if (!dv->pad_map[12].kind && GB(Y)) tgt->buttons |= BTN_TRIANGLE;
                if (!dv->pad_map[13].kind && GB(LEFTSHOULDER)) tgt->buttons |= BTN_L;
                if (!dv->pad_map[14].kind && GB(RIGHTSHOULDER)) tgt->buttons |= BTN_R;
                if (!dv->pad_map[15].kind && GB(START)) tgt->buttons |= BTN_START;
                if (!dv->pad_map[16].kind && GB_BACK) tgt->buttons |= BTN_SELECT;
                dv->press_gc = 0;
                continue;
            }
            if (lane_preset) {
                // Song defaults that are not part of the 19 remap targets: Start, Select/Star Power, strum extras and
                // the right stick's whammy. (Mapped controls above win; unmapped ones keep working.)
                if (!dv->pad_map[15].kind && GB(START)) tgt->buttons |= BTN_START;
                if (!dv->pad_map[16].kind && GB_BACK) tgt->buttons |= BTN_SELECT;
                if (dv->kind == 0) {
                    bool cross = GP(A), down = GP(DPAD_DOWN);
                    for (int t = 0; t < 19 && (cross || down); t++) {
                        // (without a strum its buttons have nothing else to do: they're the open note's. Cross on orange and
                        // Down on the strum left the purple bar with no button at all)
                        if (!PAD_IN_SONG(t) || (strumless && !kick && t >= 17)) continue;
                        if (cross && bind_is_native(dv, &dv->pad_map[t], 5)) cross = false;
                        if (down && bind_is_native(dv, &dv->pad_map[t], 6)) down = false;
                    }
                    for (int t = 17; t < 19 && strumless && !kick; t++)
                        down |= dv->pad_map[t].kind && bind_amount(dv, &dv->pad_map[t]) > 0.5f;
                    pad_song_extras(tgt, kick, strumless, cross, down);
                }
                if (dv->pad_map[17].kind == 0 && (GB(DPAD_UP) || ly < -20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_UP & 1)))
                    tgt->key_strum |= 8;
                if (dv->pad_map[18].kind == 0 && (GB(DPAD_DOWN) || ly > 20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_DOWN & 1)))
                    tgt->key_strum |= 16;
                float w = fabsf(rx / 32767.0f) > fabsf(ry / 32767.0f) ? rx / 32767.0f : ry / 32767.0f;
                if (fabsf(w) > fabsf(tgt->rx))
                    tgt->rx = w;
                dv->press_gc = 0;
                continue;
            }
            // Menu-only remap in a song: use the native lane mapping below; mapped menu/Start controls already applied.
        }
        if (GB(START))
            tgt->buttons |= BTN_START;
        if (GB_BACK)
            tgt->buttons |= BTN_SELECT;
        if (song_keys && dv->kind == 0) {
            // Ordinary pad, default lanes: L2 L1 R1 R2 Triangle for green, red, yellow, blue, orange, direct press (no
            // strum, no guitar mode). Arcade 4-Lane uses only the shoulders: L2 L1 R1 R2 for green, red, blue, orange.
            // Back activates Star Power. Cross also activates it when strumming on guitar.
            const int lanes = game_player_lanes(who);
            bool four = lanes == 4;
            // a trigger's full travel is deep for fast lanes: ~25% pull taps faster while resting at 0
            if (trig_amount(dv, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 0.25f)
                tgt->key_frets |= 1u << 0;      // (L2: green)
            if (GP(LEFTSHOULDER))
                tgt->key_frets |= 1u << 1;      // (L1: red)
            if (four) {
                if (GP(RIGHTSHOULDER))
                    tgt->key_frets |= 1u << 3;  // (R1: blue)
                if (trig_amount(dv, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 0.25f)
                    tgt->key_frets |= 1u << 4;  // (R2: orange)
            } else {
                if (GP(RIGHTSHOULDER))
                    tgt->key_frets |= 1u << 2;  // (R1: yellow)
                if (trig_amount(dv, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 0.25f)
                    tgt->key_frets |= 1u << 3;  // (R2: blue)
                if (GP(Y))
                    tgt->key_frets |= 1u << 4;  // (Triangle: orange)
            }
            pad_song_extras(tgt, kick, strumless, GP(A), GP(DPAD_DOWN));
            // (legacy extras stay quiet unless the Strum option asks for them; the right stick still bends a held
            // note as on any pad)
            if (GB(DPAD_UP) || ly < -20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_UP & 1))
                tgt->key_strum |= 8;
            if (GB(DPAD_DOWN) || ly > 20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_DOWN & 1))
                tgt->key_strum |= 16;
            float w = fabsf(rx / 32767.0f) > fabsf(ry / 32767.0f) ? rx / 32767.0f : ry / 32767.0f;
            if (fabsf(w) > fabsf(tgt->rx))
                tgt->rx = w;
        } else if (song_keys && game_player_lanes(who) == 4 && dv->kind == 2) {
            // Arcade 4-Lane on a drum controller: keep its old buttons, D-pad Left and Up for green and red, Circle
            // (B) and R1 for blue and orange; Star Power on Cross (A) or Back.
            if (GP(DPAD_LEFT) || GP(LEFTSHOULDER))
                tgt->key_frets |= 1u << 0;
            if (GP(DPAD_UP) || trig_amount(dv, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 0.25f)
                tgt->key_frets |= 1u << 1;
            if (GP(Y) || trig_amount(dv, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 0.25f)
                tgt->key_frets |= 1u << 3;
            if (GP(B) || GP(RIGHTSHOULDER))
                tgt->key_frets |= 1u << 4;
            if (GP(A))
                tgt->buttons |= BTN_SELECT;
        } else if (song_keys) {
            static const struct { SDL_GameControllerButton b; int lane; } gf[] = {
                {SDL_CONTROLLER_BUTTON_A, 0}, {SDL_CONTROLLER_BUTTON_B, 1}, {SDL_CONTROLLER_BUTTON_Y, 2},
                {SDL_CONTROLLER_BUTTON_X, 3}, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 4}};
            for (size_t f = 0; f < sizeof(gf) / sizeof(gf[0]); f++)
                if (SDL_GameControllerGetButton(gc, gf[f].b) || (dv->press_gc >> gf[f].b & 1))
                    tgt->key_frets |= (uint8_t)(1u << gf[f].lane);
            if (game_player_lanes(who) == 5 && dv->kind != 1 &&
                (GB(DPAD_UP) || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_UP & 1)))
                tgt->key_frets |= 1u << 2;      // (Arcade 5-Lane: Yellow on D-pad Up too, as the Vita has it - a column of
                                                // Yellows at nine a second, Stockholm Syndrome's riff, played thumb to thumb)
            if (GB(DPAD_UP) || ly < -20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_UP & 1))
                tgt->key_strum |= 8;
            if (GB(DPAD_DOWN) || ly > 20000 || (dv->press_gc >> SDL_CONTROLLER_BUTTON_DPAD_DOWN & 1))
                tgt->key_strum |= 16;
            if (GB(RIGHTSHOULDER))
                tgt->buttons |= BTN_SELECT;         // Star Power on a pad, too
            if (dv->kind == 1) {
                // a guitar: the whammy on the right stick's X, the tilt on its Y (Star Power, held up). As the stick
                // whichever moved more, tilting the neck bent the notes
                tgt->guitar = true;
                if (abs(ry - dv->rest_ry) > 16000)
                    tgt->buttons |= BTN_SELECT;
                float w = rx / 32767.0f;
                if (fabsf(w) > fabsf(tgt->rx))
                    tgt->rx = w;
            } else {
                float w = fabsf(rx / 32767.0f) > fabsf(ry / 32767.0f) ? rx / 32767.0f : ry / 32767.0f;
                if (fabsf(w) > fabsf(tgt->rx))
                    tgt->rx = w;
            }
        } else {
            if (GB(A)) tgt->buttons |= BTN_CROSS;
            if (GB(B)) tgt->buttons |= BTN_CIRCLE;
            if (GB(X)) tgt->buttons |= BTN_SQUARE;
            if (GB(Y)) tgt->buttons |= BTN_TRIANGLE;
            if (GB(LEFTSHOULDER)) tgt->buttons |= BTN_L;
            if (GB(RIGHTSHOULDER)) tgt->buttons |= BTN_R;
            if (GB(DPAD_UP) || ly < -20000) tgt->buttons |= BTN_UP;
            if (GB(DPAD_DOWN) || ly > 20000) tgt->buttons |= BTN_DOWN;
            if (GB(DPAD_LEFT) || lx < -20000) tgt->buttons |= BTN_LEFT;
            if (GB(DPAD_RIGHT) || lx > 20000) tgt->buttons |= BTN_RIGHT;
        }
        dv->press_gc = 0;
#undef GB
#undef GP
    }
    // the phones played on (phone.h): the frets straight on their lanes in a song, as a pad's; a pad's buttons in a menu
    for (int i = 0; i < PHONES; i++) {
        static bool was[PHONES];
        const bool here = phone_here(i);
        if (here && !was[i] && seat_mode)
            phone_seat_give(i);
        was[i] = here;
        const uint32_t b = phone_bits(i);
        const int who = seat_player(phone_seat[i]);
        if (song_keys)
            phone_lanes(i, game_player_lanes(who));
        if (!b || ctrl_quiet)
            continue;
        input_last = 2, pad_last = true, pad_last_id = PHONE_ID(i);
        Pad * tgt = who ? &extra_pad[who - 1] : pad;
        static const struct { uint32_t bit, button; } m[] = {
            {PH_UP, BTN_UP}, {PH_DOWN, BTN_DOWN}, {PH_LEFT, BTN_LEFT}, {PH_RIGHT, BTN_RIGHT}, {PH_CROSS, BTN_CROSS}, {PH_CIRCLE, BTN_CIRCLE},
            {PH_SQUARE, BTN_SQUARE}, {PH_TRIANGLE, BTN_TRIANGLE}};
        if (b & PH_START)
            tgt->buttons |= BTN_START;
        if (song_keys) {
            tgt->key_frets |= (uint8_t)((b & PH_FRETS) | (b & PH_KICK ? 1u << 5 : 0));
            if (b & PH_STAR)
                tgt->buttons |= BTN_SELECT;
        } else
            for (size_t k = 0; k < sizeof(m) / sizeof(m[0]); k++)
                if (b & m[k].bit)
                    tgt->buttons |= m[k].button;
    }
    if (getenv("GHV_PADLOG")) {
        // tests: what the controllers hold down, each change of it
        static uint32_t was_b;
        static int was_f = -1, was_s;
        if (pad->buttons != was_b || pad->key_frets != was_f || pad->key_strum != was_s)
            fprintf(stderr, "pad f%d song %d frets %02x strum %02x buttons %x\n", (int)frame_number, song_keys, pad->key_frets,
                    pad->key_strum, pad->buttons);
        was_b = pad->buttons, was_f = pad->key_frets, was_s = pad->key_strum;
    }
    for (int i = 0; i < MAX_TOUCH; i++)
        if (fingers[i].down && pad->ntouch < MAX_TOUCH) {
            pad->touch_x[pad->ntouch] = fingers[i].x;
            pad->touch_y[pad->ntouch] = fingers[i].y;
            pad->touch_id[pad->ntouch++] = i + 1;
        }
    int mx, my;
    if (!pad->ntouch && (SDL_GetMouseState(&mx, &my) & SDL_BUTTON(SDL_BUTTON_LEFT))) {
        int lw, lh;
        SDL_GetWindowSize(window, &lw, &lh);
        pad->ntouch = 1;
        to_screen((float)mx / (lw > 0 ? lw : 1), (float)my / (lh > 0 ? lh : 1), &pad->touch_x[0], &pad->touch_y[0]);
    }
#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    {
        // tests: with the kit's nodraw.so preloaded nothing's drawn but the frames just before a picture's taken (no graphics card, two slow cores)
        static int * blind;
        static bool looked;
        if (!looked)
            looked = true, blind = script_count ? dlsym(RTLD_DEFAULT, "nodraw_on") : NULL;
        if (blind) {
            *blind = 1;
            for (int i = script_pos; i < script_count && script[i].frame <= frame_number + 4; i++)
                if (!strcmp(script[i].what, "shot"))
                    *blind = 0;
            if (pending_shot[0])
                *blind = 0;
        }
    }
#endif
    // the script
    while (script_pos < script_count && script[script_pos].frame <= frame_number) {
        ScriptLine * l = &script[script_pos++];
        if (strcmp(l->what, "press") == 0)
            script_buttons |= l->buttons;
        else if (strcmp(l->what, "release") == 0)
            script_buttons &= ~l->buttons;
        else if (strcmp(l->what, "touch") == 0) {
            script_touch = true;
            input_last = 1;
            script_tx = l->x;
            script_ty = l->y;
        } else if (strcmp(l->what, "untouch") == 0)
            script_touch = false;
        else if (strcmp(l->what, "finger") == 0 || strcmp(l->what, "unfinger") == 0) {
            // a finger as the screen gives one: a place in the window (0..1 across and down), turned into the game's
            // pixels as a real touch is, by the picture's place now
            int fi = l->buttons < MAX_TOUCH ? (int)l->buttons : 0;
            fingers[fi].id = 777 + fi;
            fingers[fi].down = strcmp(l->what, "finger") == 0;
            if (fingers[fi].down)
                input_last = 1;
            if (fingers[fi].down)
                to_screen((float)l->x, (float)l->y, &fingers[fi].x, &fingers[fi].y);
        }
        else if (strcmp(l->what, "bar") == 0)
            script_bar = (float)l->x;
        else if (strcmp(l->what, "key") == 0)
            script_keys[SDL_GetScancodeFromName(l->name)] = l->x > 0, script_typed = true;
#if !defined(__ANDROID__)
        else if (strcmp(l->what, "vpad") == 0) {
            const int n = (int)l->x - 1;
            if (!strcmp(l->name, "in") || !strcmp(l->name, "out"))
                vpad_plug(n, l->name[0] == 'i');
            else
                vpad_press(n, l->buttons, !strcmp(l->name, "press"));
        }
#endif
        else if (strcmp(l->what, "vjoy") == 0 && vjoy) {
            int i = atoi(l->name + 1);
            if (l->name[0] == 'b')
                SDL_JoystickSetVirtualButton(vjoy, i, (Uint8)l->x);
            else if (l->name[0] == 'h')
                SDL_JoystickSetVirtualHat(vjoy, i, (Uint8)l->x);
            else if (l->name[0] == 'a')
                SDL_JoystickSetVirtualAxis(vjoy, i, (Sint16)l->x);
        }
        else if (strcmp(l->what, "shot") == 0)
            snprintf(pending_shot, sizeof(pending_shot), "%s", l->name);
        else if (strcmp(l->what, "suspend") == 0)
            skip_us += (int64_t)(l->x * 1000);
        else if (strcmp(l->what, "sleep") == 0)
            SDL_Delay((Uint32)l->x);
        else if (strcmp(l->what, "overlay") == 0)
            script_overlay = strcmp(l->name, "on") == 0;
        else if (strcmp(l->what, "text") == 0) {
            snprintf(script_text, sizeof(script_text), "%s", l->name);
            script_text_ready = true;
        } else if (strcmp(l->what, "waitdl") == 0) {
            // the downloads take real time: the fixed clock stands still until they're done
            int dl_jobs_active(void);
            bool dl_searching(void);
            if (dl_jobs_active() || dl_searching()) {
                script_pos--;
                frame_number--;
                SDL_Delay(50);
                break;
            }
        }
        else if (strcmp(l->what, "waitsong") == 0) {
            // a song's loading takes real time too: the fixed clock stands still until it's begun, so that two runs' frames are the same moments
            double game_time(void);
            if (game_time() == 0) {
                script_pos--;
                frame_number--;
                SDL_Delay(2);
                break;
            }
        }
        else if (strcmp(l->what, "quit") == 0)
            return false;
    }
    pad->overlay = script_overlay;
#ifdef __PROSPERO__
    {
        // (the system's own menu over the game, or the home screen: a song pauses, as it does for a Vita's. How many events there are, then a byte each: covered, in the background)
        static uint8_t st[256];
        static bool over;
        static int every;
        if (every++ % 6 == 0)
            over = sceSystemServiceGetStatus(st) == 0 && (st[4] || st[5]);
        pad->overlay = over;
    }
#endif
    pad->buttons |= script_buttons;
    if (script_bar > 0)
        pad->rx = 0.12f + 0.7f * script_bar;
    if (script_touch) {
        pad->ntouch = 1;
        pad->touch_x[0] = script_tx;
        pad->touch_y[0] = script_ty;
    }
    return true;
}

static void frame_passed(void);

static double now_ms(void)
{
    return SDL_GetPerformanceCounter() * 1000.0 / SDL_GetPerformanceFrequency();
}

static bool half_rate;
static double half_t;                   // when the last frame was drawn

#ifdef __EMSCRIPTEN__
// The browser shows a picture at each refresh of the screen, and says when. The frame's end waited on timers: SDL's swap (0 ms), the frame cap and the
// main loop's own (1 ms), and a browser makes any timer set from another at least 4 ms long. Up to 12 of a frame's 16.7 ms went on waiting, on every device,
// and what was drawn came between two refreshes as often as on one. One wait a frame, on the refresh itself; a page nobody's looking at has none, so a
// quarter of a second then (its downloads go on)
EM_ASYNC_JS(int, web_refresh, (int late), {
    return await new Promise(function (go) {
        if (late) {
            var c = Module.__ghSoon;
            if (!c) {
                c = Module.__ghSoon = new MessageChannel();
                c.port1.onmessage = function () {
                    var f = c.go;
                    c.go = null;
                    if (f)
                        f(1);
                };
            }
            c.go = go;
            c.port2.postMessage(0);
            return;
        }
        var t = setTimeout(end, 250), said = false;
        function end() {
            if (said)
                return;
            said = true;
            clearTimeout(t);
            go(1);
        }
        requestAnimationFrame(end);
    });
});
static bool web_rested;                 // (the browser's had its thread back since the main loop last asked)
static double web_due;

bool plat_web_rested(void)
{
    const bool r = web_rested;
    web_rested = false;
    return r;
}

// till the refresh nearest to when the next frame's due (a screen of 144 a second shows more than are drawn)
static void web_pace(double every)
{
    // (late already: on with the next at once, the browser gets this one up when it can. Held for the next refresh, 17 ms of work came out 30 a second)
    if (web_due > 0 && now_ms() > web_due + 1.5)
        web_refresh(1);
    else
        do
            web_refresh(0);
        while (now_ms() < web_due - 3);
    web_rested = true;
    web_due += every;
    if (web_due < now_ms() || web_due > now_ms() + 2 * every)
        web_due = now_ms() + every;
}
#endif


// wait till ms after the last drawn frame
static void wait_until(double ms)
{
#ifdef __EMSCRIPTEN__
    web_due = half_t + ms;
    web_pace(ms);
    return;
#endif
    double left = half_t + ms - now_ms();
    if (left > 0 && left < 50)
        SDL_Delay((Uint32)left);
}

void plat_half_rate(bool on)
{
    if (on && !half_rate)
        half_t = now_ms();
    half_rate = on;
}

#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
static void data_note(const char * name, const char * say)          // a file of a line in the data folder, or none
{
    char p[600];
    snprintf(p, sizeof(p), "%s%s", data_dir, name);
    if (!say) {
        remove(p);
        return;
    }
    FILE * f = fopen(p, "w");
    if (f) {
        fputs(say, f);
        fclose(f);
    }
}

int plat_full_screen(int to)
{
#ifdef __PROSPERO__
    (void)to;
    return -1;
#endif
    bool full = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
    if (to >= 0 && full != (to != 0)) {
        SDL_SetWindowFullscreen(window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
        if (full)
            SDL_SetWindowSize(window, SCREEN_W * 3 / 2, SCREEN_H * 3 / 2);
        data_note("windowed.txt", full ? "1\n" : NULL);      // (the choice is kept)
        SDL_GL_GetDrawableSize(window, &win_w, &win_h);
        full = !full;
    }
    return full;
}

static int smooth_kept(void)
{
    char p[600];
    int n = 1;
    snprintf(p, sizeof(p), "%ssmooth.txt", data_dir);
    FILE * f = fopen(p, "r");
    if (f) {
        if (fscanf(f, "%d", &n) != 1 || n < 0 || n > 8)
            n = 1;
        fclose(f);
    }
    return n;
}

// A PS5's picture: how fine and how many a second, from the next start on (tools/ps5/title.c reads what's kept here). -1: no choice of it on this device
static const char * const screen_modes[6] = {"1920x1080@60", "2560x1440@60", "3840x2160@60", "1920x1080@120", "2560x1440@120", "3840x2160@120"};
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
static int real_hz;                     // what the television really takes (refresh_watch; 0: not known yet)
#endif
int plat_screen_mode(int to, char * name, size_t size)
{
#ifdef GHV_PS5
    static int is = -1, on = 0;         // (on: what this start has. Another chosen shows once the game's opened again, and nothing said so: "the hertz and FPS shit isn't working")
    if (is < 0) {
        const char * e = getenv("GHV_PS5_MODE");
        is = 0;
        for (int i = 0; i < 6; i++)
            if (e && !strcmp(e, screen_modes[i]))
                is = i;
        on = is;
    }
    if (to >= 0) {
        char line[32];
        is = to % 6;
        snprintf(line, sizeof(line), "%s\n", screen_modes[is]);
        data_note("screen.txt", line);
    }
    int w = 0, h = 0, hz = 0;
    sscanf(screen_modes[is], "%dx%d@%d", &w, &h, &hz);
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
    // (120 asked for, and the console, or the television on that socket, gives 60: it goes on at 60 and said nothing)
    if (name && is == on && hz == 120 && real_hz == 60) {
        snprintf(name, size, h == 2160 ? "4K, 120 Hz (the PS5 gives 60)" : h == 1440 ? "1440p, 120 Hz (the PS5 gives 60)" : "1080p, 120 Hz (the PS5 gives 60)");
        return is;
    }
#endif
    if (name)
        snprintf(name, size, is != on ? h == 2160 ? "4K, %d Hz (reopen the game)" : h == 1440 ? "1440p, %d Hz (reopen the game)" : "1080p, %d Hz (reopen the game)"
                                      : h == 2160 ? "4K, %d Hz" : h == 1440 ? "1440p, %d Hz" : "1080p, %d Hz", hz);
    return is;
#else
    (void)to, (void)name, (void)size, (void)screen_modes;
    return -1;
#endif
}

int plat_smooth(int to)
{
    static int is = -1;
    if (is < 0)
        is = smooth_kept();
    if (to >= 0 && to != is) {
        char line[16];
        snprintf(line, sizeof(line), "%d\n", to);
        data_note("smooth.txt", to == 1 ? NULL : line);
        is = to;
    }
    return is;
}
#else
int plat_full_screen(int to) { (void)to; return -1; }
int plat_smooth(int to) { (void)to; return -1; }
int plat_screen_mode(int to, char * name, size_t size) { (void)to, (void)name, (void)size; return -1; }
#endif

void plat_vsync(bool on)
{
    // (0 means "swap now", 1 "swap at the refresh"; -1 would ask for adaptive vsync, which some drivers make a
    // 120 fps game out of)
#ifdef __PROSPERO__
    on = true;                          // (its screen's never torn, and it's what paces the frames)
#endif
#ifdef __PROSPERO__
    // (its driver puts a finished picture up at the refresh whatever's said here, never two in one. Told to wait for it, it has the processor stand still at every frame's end till the card's done with
    // all of it, and the two take turns; told not to, the next frame's begun meanwhile. GHV_TURNS=1: as it was, to compare)
    on = getenv("GHV_TURNS") != NULL;
#endif
    SDL_GL_SetSwapInterval(fixed_clock || !on ? 0 : 1);
}

void plat_skip_frame(void)
{
    // a shot asked for now waits for the next frame drawn
    if (half_rate && !fixed_clock)
        wait_until(1000.0 / 60);
#ifdef __EMSCRIPTEN__
    else
        web_pace(1000.0 / 60);
#else
    else if (!fixed_clock)
        SDL_Delay(16);
#endif
    frame_passed();
}

// Resolution (Options > Graphics): the picture drawn at 75% or 50% of its size in the window's corner, then stretched
// over its place as the frame is shown - a quarter of the pixels to fill at half, for old or built-in graphics (the
// user: "i want this running on pentiums"). A PC's landscape window only. (In a song the stretch comes as the stage is
// done, and the highway and the HUD go over it at the window's own size, on a card that has the time: gfx_sharp)
static bool stretched;
static int auto_scale = 100;
void plat_render_auto(int percent)      // (a PC whose graphics are behind: no bigger than this, whatever the setting)
{
    auto_scale = percent;
}

float plat_render_scale(void)
{
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    return 1;
#else
    static int env = -2;
    if (env == -2)
        env = getenv("GHV_RSCALE") ? atoi(getenv("GHV_RSCALE")) : -1;     // tests: a scale in %
    int pc = env > 0 ? env : cfg.render_scale < auto_scale ? cfg.render_scale : auto_scale;
    if (pc >= 100 || pc < 25 || win_h > win_w || stretched)
        return 1;
    return pc / 100.0f;
#endif
}

// the rest of this frame is the window's own size (what was drawn smaller has been stretched over it)
void plat_render_whole(bool on)
{
    stretched = on;
}

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F       // (Windows' GL 1.1 header hasn't it: the Windows build stopped on it)
#endif

// (and the frame's over: the next is drawn from here on)
static void swapped(void)
{
#ifdef GHV_CORE
    gc_shown();
    gc_size(win_w, win_h);
#endif
#if defined(__ANDROID__) && defined(GHV_ES3)
    static int seen;
    if (++seen == 180) {                // (three seconds of picture: this phone can start the one that draws as a PC does. Strength.java)
        char p[600];
        snprintf(p, sizeof(p), "%s/starting3.txt", SDL_AndroidGetInternalStoragePath());
        remove(p);
    }
#endif
#ifdef __PROSPERO__
    static int shown;
    if (++shown == 180) {               // (three seconds of picture: this start's a good one, whatever it's set to. tools/ps5/title.c)
        char p[600];
        snprintf(p, sizeof(p), "%sstarting.txt", data_dir);
        remove(p);
    }
#endif
}

// A phone that can't hold 60 a second with all there is to let go of let go of: the next start is the plainer game in the app's (Strength.java asks this file)
void plat_too_much(const char * why)
{
#if defined(__ANDROID__) && defined(GHV_ES3)
    char p[600];
    snprintf(p, sizeof(p), "%s/draws.txt", SDL_AndroidGetInternalStoragePath());
    FILE * f = fopen(p, "w");
    if (f)
        fprintf(f, "1 %s\n", why), fclose(f);
#endif
    plat_log("perf: too much for this device: %s", why);
}

// The two games in a phone's app, from Options: 1 the PC's whole picture, 0 the plain one, -1 nothing to choose (not a phone, or one that can only do the plain). set: what the next start is to be
int plat_phone_full(int set)
{
#ifdef __ANDROID__
    char p[600], s[80] = "";
    snprintf(p, sizeof(p), "%s/draws.txt", SDL_AndroidGetInternalStoragePath());
    FILE * f = fopen(p, set < 0 ? "r" : "w");
    if (!f)
        return -1;
    if (set >= 0) {
        fprintf(f, "%d chosen in Options\n", set ? 3 : 1), fclose(f);
        return set;
    }
    if (!fgets(s, sizeof(s), f))
        s[0] = 0;
    fclose(f);
    return s[0] == '3' ? 1 : strstr(s, "OpenGL ES") || strstr(s, "MB of memory") || s[0] != '1' ? -1 : 0;
#else
    (void)set;
    return -1;
#endif
}

#ifdef __ANDROID__
// Android turns a phone's processor down as soon as a frame is done early, and the next one that's any more work finds it half asleep: a frame of 25 thousandths now and then in a song that takes 6. What a
// game can say, from Android 13 on, is what it has to be done in and how long each one took (ADPF), and it's kept as awake as that wants
static void phone_steady(double work_ms)
{
    typedef void * (*Manager)(void);
    typedef void * (*Create)(void *, const int32_t *, size_t, int64_t);
    typedef int (*Report)(void *, int64_t);
    static Report report;
    static void * session;
    static bool tried;
    if (!tried) {
        tried = true;
        void * lib = dlopen("libandroid.so", RTLD_NOW);
        const Manager manager = lib ? (Manager)dlsym(lib, "APerformanceHint_getManager") : NULL;
        const Create create = lib ? (Create)dlsym(lib, "APerformanceHint_createSession") : NULL;
        report = lib ? (Report)dlsym(lib, "APerformanceHint_reportActualWorkDuration") : NULL;
        void * m = manager && create && report ? manager() : NULL;
        const int goal = plat_frame_goal();
        const int32_t me = (int32_t)gettid();
        // (half of a frame: told the whole of it, it'd let the work grow till it only just fits)
        session = m ? create(m, &me, 1, (int64_t)(0.5e9 / (goal > 0 ? goal : 60))) : NULL;
        plat_log("steady: Android %s", session ? "keeps the processor to a frame's time" : "has no such thing here");
    }
    if (session && work_ms > 0.05 && work_ms < 1000)
        report(session, (int64_t)(work_ms * 1e6));
}
#endif

static void upscale_frame(void)
{
#ifdef GHV_CORE
    gc_show(win_w, win_h, plat_render_scale());
#elif !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    float rs = plat_render_scale();
    if (rs >= 0.99f)
        return;
    int x, y, w, h, fw, fh;
    plat_view(&x, &y, &w, &h, &fw, &fh);
    int sw = (int)(fw * rs), sh = (int)(fh * rs);       // (the whole window's: gfx.c's pic_view)
    static GLuint tex;
    static int tw, th;
    if (!tex)
        glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (tw < sw || th < sh) {
        tw = 1, th = 1;
        while (tw < sw)
            tw <<= 1;
        while (th < sh)
            th <<= 1;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, tw, th, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, sw, sh);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_TEXTURE_2D);
    glViewport(0, 0, fw, fh);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0, fw, 0, fh, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_TEXTURE);
    glPushMatrix();
    glLoadIdentity();
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glColor4f(1, 1, 1, 1);
    float u = (float)sw / tw, v = (float)sh / th;
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0), glVertex2f(0, 0);
    glTexCoord2f(u, 0), glVertex2f((float)fw, 0);
    glTexCoord2f(u, v), glVertex2f((float)fw, (float)fh);
    glTexCoord2f(0, v), glVertex2f(0, (float)fh);
    glEnd();
    glPopClientAttrib();
    glMatrixMode(GL_TEXTURE);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glPopAttrib();
    glBindTexture(GL_TEXTURE_2D, 0);
#endif
}

int plat_memory_mb(void)
{
#ifdef __EMSCRIPTEN__
    // (Chrome and its kin say how many gigabytes, 8 at most; the others nothing: an iPhone's page has little either way)
    return EM_ASM_INT({ return navigator.deviceMemory ? navigator.deviceMemory * 1024 : /iPhone|iPad|iPod/.test(navigator.userAgent) ? 2048 : 0; });
#else
    return SDL_GetSystemRAM();
#endif
}

const char * plat_language(void)
{
    static char code[12];
    const char * e = getenv("GHV_LANG");
    if (e || getenv("GHV_SCRIPT") || getenv("GHV_FIXED"))       // tests: the same on every computer
        return e ? e : "en";
#ifdef __PROSPERO__
    {
        static const char * const of[24] = {[1] = "en", [2] = "fr", [3] = "es", [4] = "de", [5] = "it", [7] = "pt", [17] = "pt", [18] = "en", [20] = "es", [22] = "fr"};
        int l = -1;
        if (!code[0] && sceSystemServiceParamGetInt(1, &l) == 0 && l >= 0 && l < 24 && of[l])
            snprintf(code, sizeof(code), "%s", of[l]);
        return code;
    }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 14)
    // (the first of the ones they've chosen that the game has)
    SDL_Locale * l = SDL_GetPreferredLocales();
    for (int i = 0; l && l[i].language && !code[0]; i++)
        if (lang_of(l[i].language) >= 0)
            snprintf(code, sizeof(code), "%s", l[i].language);
    SDL_free(l);
#endif
    static const char * const env[3] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (int i = 0; i < 3 && !code[0]; i++)
        if ((e = getenv(env[i])) != NULL && e[0])
            snprintf(code, sizeof(code), "%s", e);
    return code;
}

bool plat_page(void)
{
#ifdef __EMSCRIPTEN__
    return true;
#else
    return false;
#endif
}

static double frame_from, frame_work;
float plat_frame_busy(void)
{
    return (float)frame_work;
}

static void swap_and_wait(void);
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
// How often the television takes a picture, by how often it does. Asked for 120 a second, the console says yes and goes on at 60 on a set that can't (its log: output-mode target=120 result=ffffffff),
// and everything worked out from 120 was half of what it should be: how late a picture is, how long a frame may take. A menu's frame has next to nothing to do: those come as often as the screen takes them
static void refresh_watch(double work, double period)
{
    static int slow, quick;
    if (work > 5)
        return;
#ifndef __PROSPERO__
    if (SDL_GL_GetSwapInterval() == 0)  // (there it's always 0, and its frames come at the screen's pace all the same: plat_vsync. Asked here too, it never found out, from 1294 to 1351: 120 was believed of a
        return;                         // television showing 60, and the notes came to the line 23 thousandths of a second behind the sound)
#endif
    if (period > 14.5 && period < 19)
        slow++;
    else if (period > 6 && period < 10.5)
        quick++;
    if (slow + quick < 90)
        return;
    const int is = slow > quick * 4 ? 60 : quick > slow * 4 ? 120 : real_hz;
    if (is != real_hz)
        plat_log("screen: it takes %d pictures a second", real_hz = is);
    slow = quick = 0;
}
#endif

// the screen's pictures a second: what its mode says, or what it was found to do. 0: nobody knows
static int screen_hz(void)
{
    SDL_DisplayMode m;
    const int d = window ? SDL_GetWindowDisplayIndex(window) : -1, hz = d >= 0 && SDL_GetCurrentDisplayMode(d, &m) == 0 ? m.refresh_rate : 0;
#ifdef GHV_PS5_TEST
    if (getenv("GHV_TESTHZ"))           // (as a console says it, whatever this screen is)
        return real_hz && real_hz < atoi(getenv("GHV_TESTHZ")) ? real_hz : atoi(getenv("GHV_TESTHZ"));
#endif
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
    if (real_hz && real_hz < hz)
        return real_hz;
#endif
    return hz;
}

void plat_swap(void)
{
#ifdef __EMSCRIPTEN__
    audio_pump();
    dl_pump();                  // the song search and its downloads, where there are no worker threads
#endif
    const double now = now_ms(), was = frame_from;
    frame_work = frame_from > 0 ? now - frame_from : 0;
#ifdef __ANDROID__
    phone_steady(frame_work);
#endif
    swap_and_wait();
    frame_from = now_ms();
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
    if (was > 0)
        refresh_watch(frame_work, frame_from - was);
#else
    (void)was;
#endif
}

#ifdef __ANDROID__
static jobject jcall(const char * name, const char * sig, bool * ok, int kind);
#endif

static void window_shot(const char * path);

static void swap_and_wait(void)
{
#ifdef GHV_PS5
    // (nobody can look over its shoulder: a file called `look` in its data folder asks for a picture of the screen, look.ppm is it - tools/ps5/send.py HOST see)
    static unsigned turn;
    if (++turn % 45 == 0) {
        char ask[560], half[560], whole[560];
        snprintf(ask, sizeof(ask), "%slook", data_dir);
        if (unlink(ask) == 0) {
            snprintf(half, sizeof(half), "%slook.part", data_dir), snprintf(whole, sizeof(whole), "%slook.ppm", data_dir);
            window_shot(half);
            rename(half, whole);
        }
    }
#endif
#ifdef __ANDROID__
    // (the game has something to show: the start's picture over it can go - GHVitaActivity's cover)
    static int shown;
    if (shown < 3 && ++shown == 3) {
        bool ok;
        jcall("gameShown", "()V", &ok, 0);
    }
#endif
#ifdef __EMSCRIPTEN__
    EM_ASM({ window.__ghFrames = (window.__ghFrames||0) + 1; });
#endif
    upscale_frame();
    stretched = false;
    if (pending_shot[0]) {
        if (getenv("GHV_HANDLOG"))
            fprintf(stderr, "shot %s\n", pending_shot);
        plat_screenshot(pending_shot);
        if (getenv("GHV_TLOG")) {
            extern double game_time(void);
            fprintf(stderr, "tlog %s %.4f\n", pending_shot, game_time());       // tests: the song's time a picture's of
        }
        pending_shot[0] = 0;
    }
    if (half_rate && !fixed_clock) {
        wait_until(1000.0 / 30);
        half_t = now_ms();
    }
    static int real_pace = -1;
    if (real_pace < 0)
        real_pace = !fixed_clock && getenv("GHV_REALPACE") != NULL;
    if (real_pace) {
        // tests: 60 frames a second on the real clock (two copies playing together, each on real time as devices are)
        static double next;
        double now = now_ms();
        next = next == 0 || now - next > 100 ? now : next + 1000.0 / 60;
        if (next > now)
            SDL_Delay((Uint32)(next - now));
    }
#ifndef __EMSCRIPTEN__
    SDL_GL_SwapWindow(window);
#endif
    swapped();
    frame_passed();
    // A frame cap of our own, whatever the panel does. Vsync alone follows the display: on a 165 or 240 Hz laptop
    // panel the Vita's 60 fps game was drawn as fast as the screen refreshed, and the CPU and GPU of a menu or a
    // song ran flat out for frames nobody sees (the user: "my pc gets hot and the fans go mad with your game").
    // 60 by default (the game's own rate); GHV_FPS=0 turns it off, GHV_FPS=n asks for another.
    // the cap is the Options' own (GHV_FPS=0 off, GHV_FPS=n another, for the tests)
    static int env_cap = -1;
    if (env_cap == -1)
        env_cap = getenv("GHV_FPS") ? atoi(getenv("GHV_FPS")) + 1 : 0;      // +1: 0 would mean "no override"
    int cap = env_cap ? env_cap - 1 : cfg.frame_rate == 30 ? 60 : cfg.fps_cap;       // (30: every other one of 60 left undrawn)
#ifdef __PROSPERO__
    cap = 0;
#endif
#ifdef __EMSCRIPTEN__
    // (the browser puts the picture up itself, at the refresh)
    if (!web_rested || !half_rate)
        web_pace(cap > 0 ? 1000.0 / cap : 1);
    return;
#endif
    if (cap > 0 && !fixed_clock) {
        // paced from the moment this frame's swap came back: the interval is the cap's, so a vsync already waiting
        // another 16 ms is not waited on again (a 60 Hz panel showed 30 fps that way)
        // (to when the next one's due, not so long after the last: waits in whole milliseconds, and each one's error handed on, 240 a second's 4.17 ms
        // came out 4 or 5 by turns)
        static double due;
        const double now = now_ms(), want = 1000.0 / cap;
        due += want;
        if (due < now || due > now + want * 2)
            due = now;                  // (late, or the first: from here on)
#ifdef __linux__
        else {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            t.tv_nsec += (long)((due - now) * 1e6);
            while (t.tv_nsec >= 1000000000L)
                t.tv_nsec -= 1000000000L, t.tv_sec++;
            while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR)
                ;
        }
#else
        else if (due - now >= 1)
            SDL_Delay((Uint32)(due - now));
#endif
    }
}

// How long a frame takes to get there. It's begun when the last one goes up, drawn, and shown when the screen next takes one: a whole refresh later. And a screen's lit from its top down, so the strike
// line, near the foot of it, is most of another after that. 31 ms at 60: every note was that much above its button at the moment it was heard, for whoever plays by ear (the user, on the PS5: their hits
// six thousandths of a second off over a whole song, and "something about note speed or highway camera feels off"). What a television adds to it only calibrating tells
int plat_picture_lag_ms(void)
{
#if defined(__vita__) || defined(__ANDROID__) || defined(__EMSCRIPTEN__)
    return 0;
#else
    static int64_t asked_us = -10000000;
    static int ms;
    if (fixed_clock && !getenv("GHV_PICLAG"))
        return 0;               // (tests: pictures of the very moment)
    const int64_t now = plat_now_us();
    if (now - asked_us > 2000000 || fixed_clock) {
        asked_us = now;
        int hz = screen_hz();
        if (hz < 50 || hz > 500)
            hz = 60;
        // (waiting for the screen: a refresh, then down to the line. Not waiting, it goes up as soon as it's drawn, half way through one on average)
#ifdef __PROSPERO__
        const bool waits = true;        // (whatever's said of it: plat_vsync)
#else
        const bool waits = SDL_GL_GetSwapInterval() != 0;
#endif
        ms = (int)(1000.0f / hz * (waits ? 1.88f : 0.95f) + 0.5f);
        if (getenv("GHV_PICLAG"))
            ms = atoi(getenv("GHV_PICLAG"));
    }
    return ms;
#endif
}

// how many frames a second are being drawn for: the cap, or the screen's own rate (0: as many as come)
int plat_frame_goal(void)
{
#ifdef __EMSCRIPTEN__
    return 60;
#else
    static int hz = -1;
    static double asked;
    const double now = now_ms();
    if (fixed_clock)
        return 60;                      // (tests: a frame a sixtieth, however quick they come)
    if (hz < 0 || now - asked > 2000) {     // (the window may have gone to another screen)
        asked = now;
        hz = screen_hz();
    }
#ifdef __PROSPERO__
    return hz > 0 ? hz : 60;
#endif
    const char * e = getenv("GHV_FPS");
    const int cap = e ? atoi(e) : cfg.frame_rate == 30 ? 60 : cfg.fps_cap;
    return cfg.vsync && hz > 0 ? (cap > 0 && cap < hz ? cap : hz) : cap;
#endif
}

static void frame_passed(void)
{
    frame_number++;
#ifndef __EMSCRIPTEN__
    static int fpslog = -1;
    if (fpslog < 0)
        fpslog = getenv("GHV_FPSLOG") ? 1 : 0;
    if (fpslog && frame_number % 120 == 0) {
        int64_t us = (int64_t)(SDL_GetPerformanceCounter() * 1000000.0 / SDL_GetPerformanceFrequency()) - start_us;
        if (us > 0)
            fprintf(stderr, "fps %.1f\n", frame_number * 1e6 / us);
    }
#endif
    if (fixed_clock && getenv("GHV_PACE")) {
        // the sound card sets the speed: the fixed clock and the frames captured can't drift apart
        static int64_t first_frame = -1, first_audio;
        if (first_frame < 0) {
            first_frame = frame_number;
            first_audio = audio_frames;
        }
        while ((audio_frames - first_audio) * 60 < (frame_number - first_frame) * AUDIO_RATE)
            SDL_Delay(1);
    }
}

void plat_present(void)
{
    // GHV_LOADSHOTS=1: each loading screen frame as a shot (loading_0, loading_1...)
    static int n;
    if (getenv("GHV_LOADSHOTS")) {
        char name[32];
        snprintf(name, sizeof(name), "loading_%d", n++);
        plat_screenshot(name);
    }
    upscale_frame();
    SDL_GL_SwapWindow(window);
    swapped();
}

const char * plat_data_dir(void)
{
    return data_dir;
}

const char * plat_asset_dir(void)
{
    return asset_dir;
}

const char * plat_app_dir(void)
{
#ifdef __PROSPERO__
    return "/app0";
#endif
    return getenv("GHV_APP") ? getenv("GHV_APP") : "./app";
}

// what updater.bin does on a Vita, then a restart is the next run
void plat_run_updater(const char * staged, const char * app, const char * old)
{
    char err[200] = "", path[512];
    int n = update_apply(staged, app, old, err, sizeof(err));
    snprintf(path, sizeof(path), "%supdate/result.txt", data_dir);
    FILE * f = fopen(path, "w");
    if (f) {
        if (n >= 0)
            fprintf(f, "ok %d\n", n);
        else
            fprintf(f, "failed %s\n", err);
        fclose(f);
    }
    snprintf(path, sizeof(path), "%supdate/pending", data_dir);
    remove(path);
    exit(n >= 0 ? 0 : 1);
}

static void (*audio_mix)(int16_t * out, int frames);
static void (*audio_started)(int64_t frame, int64_t when_us);

// GHV_MIC_ECHO=<gain>: the test mic also hears the game's own output, like the Vita's speakers: a small speaker's
// sound (no bass, rounded peaks, a reflection), GHV_MIC_ECHO_MS (default 60) after it was played
static void audio_callback(void * user, Uint8 * stream, int len)
{
    (void)user;
    int frames = len / 4;
    audio_mix((int16_t *)stream, frames);
    // what's mixed now is heard after the buffer SDL is already playing
    if (audio_started && !fixed_clock)
        audio_started(audio_frames, plat_now_us() + (int64_t)frames * 1000000 / AUDIO_RATE);
    audio_frames += frames;
}

static int audio_have_samples = 512;    // the buffer SDL gave (the clock counts one of them)

#ifdef __ANDROID__
// GHVitaActivity's static methods (pickDisc, discPicked, discDelete)
static jobject jcall(const char * name, const char * sig, bool * ok, int kind)
{
    JNIEnv * env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    jobject r = NULL;
    *ok = false;
    if (!env || !act)
        return NULL;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = cls ? (*env)->GetStaticMethodID(env, cls, name, sig) : NULL;
    if (m) {
        if (kind == 0)
            (*env)->CallStaticVoidMethod(env, cls, m), *ok = true;
        else if (kind == 1)
            *ok = (*env)->CallStaticBooleanMethod(env, cls, m) != 0;
        else
            r = (*env)->CallStaticObjectMethod(env, cls, m), *ok = true;
    }
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        *ok = false;
    }
    if (cls)
        (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return r;
}
#endif

bool plat_disc_pick(char * path, int size)
{
#ifdef __ANDROID__
    bool ok;
    jcall("pickDisc", "()V", &ok, 0);
    if (!ok)
        return false;
    // the picker covers the game; SDL holds this thread while it's away, and the answer is there when it's back
    for (int i = 0; i < 20 * 60 * 10; i++) {
        SDL_PumpEvents();
        SDL_Delay(50);
        jstring js = (jstring)jcall("discPicked", "()Ljava/lang/String;", &ok, 2);
        if (!ok || !js)
            return false;
        JNIEnv * env = (JNIEnv *)SDL_AndroidGetJNIEnv();
        const char * c = (*env)->GetStringUTFChars(env, js, NULL);
        bool done = c && c[0];
        bool got = done && strcmp(c, "-") != 0;
        if (got)
            snprintf(path, (size_t)size, "%s", c);
        if (c)
            (*env)->ReleaseStringUTFChars(env, js, c);
        (*env)->DeleteLocalRef(env, js);
        if (done)
            return got;
    }
    return false;
#else
    (void)path;
    (void)size;
    return false;
#endif
}

bool plat_disc_remove(const char * path)
{
#ifdef __ANDROID__
    if (strncmp(path, "/proc/self/fd/", 14) == 0) {
        bool ok;
        jcall("discDelete", "()Z", &ok, 1);
        return ok;
    }
#endif
    return remove(path) == 0;
}

#ifdef __ANDROID__
static int android_latency_ms(void)
{
    JNIEnv * env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!env || !act)
        return -1;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = cls ? (*env)->GetStaticMethodID(env, cls, "audioLatencyMs", "()I") : NULL;
    int v = -1;
    if (m)
        v = (*env)->CallStaticIntMethod(env, cls, m);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        v = -1;
    }
    if (cls)
        (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return v;
}
#endif

int plat_audio_latency_ms(bool * estimated)
{
    // asked every frame of a song: the phone's answer kept for two seconds (headphones plugged in show up then)
    static int64_t asked_us = -10000000;
    static int ms = -1;
    static bool est;
    int64_t now = plat_now_us();
    if (now - asked_us > 2000000) {
        asked_us = now;
        int buf = audio_have_samples * 1000 / AUDIO_RATE;
#ifdef __ANDROID__
        int total = android_latency_ms();
        est = total < 0;
        ms = total >= 0 ? total - buf : -1;         // (the clock already counts the one buffer it mixes)
        if (ms < 0 && total >= 0)
            ms = 0;
#else
        // the system says nothing: the buffer queued behind the one being mixed, and the system's mixer's own
#ifdef _WIN32
        const int mixer = 10;
#elif defined(__APPLE__)
        const int mixer = 10;
#else
        const int mixer = 20;
#endif
        ms = buf + mixer;
        est = true;
#endif
    }
    if (estimated)
        *estimated = est;
    return ms;
}

void plat_audio_start(void (*mix)(int16_t * out, int frames), void (*started)(int64_t frame, int64_t when_us))
{
    audio_mix = mix;
    audio_started = started;
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = audio_callback;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) {
        fprintf(stderr, "no audio: %s\n", SDL_GetError());
        return;
    }
    audio_have_samples = have.samples > 0 ? have.samples : 512;
    SDL_PauseAudioDevice(dev, 0);
}

#ifndef __EMSCRIPTEN__
// A thread as it begins: the ones the sound can't do without are let in before the rest, and the ones that can wait, after. (All the same, a phone's or a console's decoder stood in line behind whoever was at it:
// the PS5 had four to thirty holes of a hundredth of a second in most songs)
typedef struct { int (*fn)(void * arg); void * arg; int rank; } Begin;

static void thread_rank(int rank)
{
#ifdef __PROSPERO__
    // (its own numbers: 256 first to 767 last, 700 as they come. Left alone where they aren't what's known)
    int how = 0;
    struct sched_param pr;
    memset(&pr, 0, sizeof(pr));
    if (pthread_getschedparam(pthread_self(), &how, &pr) != 0 || pr.sched_priority != 700)
        return;
    pr.sched_priority = rank > 0 ? 640 : 740;
    pthread_setschedparam(pthread_self(), how, &pr);
#elif defined(__linux__) && !defined(__ANDROID__)
    if (rank < 0)                       // (up isn't for the asking there; the sound's own thread has it from the system)
        SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
#else
    SDL_SetThreadPriority(rank > 0 ? SDL_THREAD_PRIORITY_HIGH : SDL_THREAD_PRIORITY_LOW);
#endif
}

static int SDLCALL thread_begin(void * b_)
{
    const Begin b = *(Begin *)b_;
    free(b_);
    if (b.rank)
        thread_rank(b.rank);
    return b.fn(b.arg);
}
#endif

bool plat_thread(const char * name, int (*fn)(void * arg), void * arg, int core)
{
#ifdef __EMSCRIPTEN__
    // WebAssembly here has no pthreads (GitHub Pages cannot send the COOP/COEP headers SharedArrayBuffer needs).
    // The jobs that end are done now, in place (the game waited for the sounds' forever); the decoders are run by
    // the main loop (audio_pump), the band's posing by band3d_draw itself, and the downloader by dl_pump
    (void)core;
    static const char * const now[] = {"sounds", "replay_prune", "replay_clean", "dl_tidy", "relay dns"};
    for (size_t i = 0; i < sizeof(now) / sizeof(now[0]); i++)
        if (strcmp(name, now[i]) == 0) {
            fn(arg);
            return true;
        }
    return true;
#else
    Begin * b = malloc(sizeof(*b));
    if (!b)
        return false;
    *b = (Begin){fn, arg, !strncmp(name, "decode", 6) || !strcmp(name, "stems") || !strcmp(name, "mic") ? 1 : core == PLAT_BACKGROUND ? -1 : 0};
    SDL_Thread * t = SDL_CreateThread(thread_begin, name, b);
    if (!t)
        free(b);
    SDL_DetachThread(t);
    return t != NULL;
#endif
}

// the tests sing through vocals.c's autoplay voice; GHV_MIC=1: a test microphone, a tone gliding up and down an
// octave at the mic's real pace (with GHV_PACE, so the song keeps time with it)
static int mic_grain, mic_rate;
static double mic_phase, mic_due, mic_late;
static short * mic_file;           // GHV_MIC=<raw file>: that's what's sung
static long mic_file_n;

// a real microphone through SDL (a phone's; GHV_MIC=sdl on the desktop): what it hears goes into a ring the reader
// takes grains from
static SDL_AudioDeviceID cap_dev;
static int16_t cap_ring[48000];
static volatile int cap_w, cap_r;
static void cap_feed(void * ud, Uint8 * stream, int len)
{
    (void)ud;
    const int16_t * s = (const int16_t *)stream;
    int n = len / 2, cap = (int)(sizeof(cap_ring) / sizeof(cap_ring[0]));
    for (int i = 0; i < n; i++) {
        cap_ring[cap_w] = s[i];
        cap_w = (cap_w + 1) % cap;
        if (cap_w == cap_r)
            cap_r = (cap_r + 1) % cap;          // full: the oldest goes
    }
}

static char mic_name[128];
void plat_mic_pick(const char * name) { snprintf(mic_name, sizeof(mic_name), "%s", name ? name : ""); }

int plat_mics(int i, char * name, size_t size)
{
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
    (void)i, (void)name, (void)size;
    return 0;
#else
    // (asking takes the system a moment: every few seconds, while there's somebody to read it)
    static char had[12][128];
    static int n;
    static Uint32 at;
    if (!at || SDL_GetTicks() - at > 4000) {
        n = SDL_GetNumAudioDevices(1);
        n = n < 0 ? 0 : n > 12 ? 12 : n;
        for (int k = 0; k < n; k++) {
            const char * d = SDL_GetAudioDeviceName(k, 1);
            snprintf(had[k], sizeof(had[0]), "%s", d ? d : "");
        }
        at = SDL_GetTicks() | 1;
    }
    if (name && size)
        snprintf(name, size, "%s", i >= 0 && i < n ? had[i] : "");
    return n;
#endif
}

int plat_mic_open(int grain, int rate)
{
#ifdef __PROSPERO__
    mic_grain = grain;
    mic_rate = rate;
    return ps5_mic_open(grain, rate);
#endif
#ifdef __ANDROID__
    bool real = true;
#else
    // the computer's own microphone; tests give GHV_MIC a recording (or "1": silence) instead
    bool real = !getenv("GHV_MIC") || strcmp(getenv("GHV_MIC"), "sdl") == 0;
#endif
    if (real) {
        SDL_AudioSpec want = {0}, have;
        want.freq = rate;
        want.format = AUDIO_S16SYS;
        want.channels = 1;
        want.samples = (Uint16)(grain < 256 ? 256 : grain);
        want.callback = cap_feed;
        cap_w = cap_r = 0;
        cap_dev = mic_name[0] ? SDL_OpenAudioDevice(mic_name, 1, &want, &have, 0) : 0;
        if (!cap_dev)                   // (none chosen, or it isn't plugged in)
            cap_dev = SDL_OpenAudioDevice(NULL, 1, &want, &have, 0);
        if (!cap_dev) {
            plat_log("mic: %s", SDL_GetError());
            return -1;
        }
        if (have.freq != rate)
            plat_log("mic: %d Hz, not %d", have.freq, rate);
        mic_grain = grain;
        mic_rate = rate;
        SDL_PauseAudioDevice(cap_dev, 0);
        return 1;
    }
    if (!getenv("GHV_MIC"))
        return -1;
    mic_grain = grain;
    mic_rate = rate;
    mic_due = 0;
    const char * path = getenv("GHV_MIC");
    mic_late = getenv("GHV_MIC_LATE") ? atof(getenv("GHV_MIC_LATE")) : 0;
    FILE * f = strcmp(path, "1") && !mic_file ? fopen(path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        mic_file_n = ftell(f) / 2;
        fseek(f, 0, SEEK_SET);
        mic_file = malloc(mic_file_n * 2);
        mic_file_n = fread(mic_file, 2, mic_file_n, f);
        fclose(f);
    }
    return 0;
}

bool plat_mic_muted(void)
{
#ifdef __PROSPERO__
    return mic_port >= 0 && mic_state >= 0 && (mic_state & 4);
#else
    return false;
#endif
}

#ifdef __EMSCRIPTEN__
int plat_mic_available(int port)
{
    int cap = (int)(sizeof(cap_ring) / sizeof(cap_ring[0]));
    return port == 1 && cap_dev ? (cap_w - cap_r + cap) % cap : 0;
}
#endif

void plat_mic_read(int port, short * out)
{
    if (!mic_grain)
        return;
#ifdef __PROSPERO__
    ps5_mic_read(port, out, mic_grain, mic_rate);
    return;
#endif
    if (port == 1 && cap_dev) {
        // a grain from the ring, waiting for it as a real mic's read does
        int cap = (int)(sizeof(cap_ring) / sizeof(cap_ring[0]));
        for (int tries = 0; tries < 200 && (cap_w - cap_r + cap) % cap < mic_grain; tries++)
            SDL_Delay(2);
        SDL_LockAudioDevice(cap_dev);
        for (int i = 0; i < mic_grain; i++) {
            if (cap_r != cap_w) {
                out[i] = cap_ring[cap_r];
                cap_r = (cap_r + 1) % cap;
            } else
                out[i] = 0;
        }
        SDL_UnlockAudioDevice(cap_dev);
        return;
    }
    double now = SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
    if (mic_due < now - 0.2)
        mic_due = now;
    mic_due += (double)mic_grain / mic_rate;
    if (mic_due > now)
        SDL_Delay((Uint32)((mic_due - now) * 1000));
    if (mic_file) {
        // a recording (raw 16-bit mono at the mic's rate, song time 0 at its start), heard GHV_MIC_LATE s late
        // a steady stream like a real mic: one grain after the other, back in step only if 100 ms out (the test
        // clock jitters; the Vita's mic and speakers run off steady clocks)
        static long pos = -1000000000;
        double t = audio_song_clock() - mic_late;
        long want = (long)(t * mic_rate) - mic_grain;
        if (labs(want - pos) > mic_rate / 10)
            pos = want;
        long at = pos;
        pos += mic_grain;
        t = (double)(at + mic_grain) / mic_rate;
        float eg = getenv("GHV_MIC_ECHO") ? (float)atof(getenv("GHV_MIC_ECHO")) : 0;
        double ed = (getenv("GHV_MIC_ECHO_MS") ? atof(getenv("GHV_MIC_ECHO_MS")) : 60) / 1000;
        int16_t played[4096 + 90];
        if (eg > 0)
            audio_test_heard(t - ed - (double)(mic_grain + 90) / mic_rate, played, mic_grain + 90);
        static float hp_x, hp_y;
        for (int i = 0; i < mic_grain; i++) {
            float v = at + i >= 0 && at + i < mic_file_n ? mic_file[at + i] : 0;
            if (eg > 0) {
                float x = played[90 + i] + 0.3f * played[i], y = 0.86f * (hp_y + x - hp_x);    // high pass ~350 Hz
                hp_x = x, hp_y = y;
                v += eg * 12000 * tanhf(y / 12000);
            }
            out[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        return;
    }
    double hz = 196 * pow(2, (sin(now * 0.7) + 1) / 2);
    for (int i = 0; i < mic_grain; i++) {
        mic_phase += 2 * M_PI * hz / mic_rate;
        out[i] = (short)(9000 * sin(mic_phase) + 3000 * sin(mic_phase * 2));
    }
}

void plat_mic_close(int port)
{
#ifdef __PROSPERO__
    (void)port;                         // (kept open for the whole run; ps5_mic_open returns it again)
    mic_grain = 0;
    return;
#endif
    if (port == 1 && cap_dev) {
        SDL_CloseAudioDevice(cap_dev);
        cap_dev = 0;
    }
}

// (as long as it says: everything under a millisecond was one, or two, and what was written as "thirty millionths, twenty times at most" was twenty milliseconds of a camera's cut)
void plat_sleep_us(int us)
{
#if defined(__EMSCRIPTEN__)
    SDL_Delay(us / 1000 > 0 ? us / 1000 : 1);
#elif defined(_WIN32)
    // (its Sleep has whole milliseconds; a timer of the finer kind, Windows 10's since 2018, half a one)
    static __thread HANDLE fine;
    static __thread bool asked;
    if (!asked) {
        asked = true;
        HANDLE (WINAPI * make)(void *, const WCHAR *, DWORD, DWORD) = (HANDLE (WINAPI *)(void *, const WCHAR *, DWORD, DWORD))(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateWaitableTimerExW");
        fine = make ? make(NULL, NULL, 2, 0x1F0003) : NULL;     // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS
    }
    LARGE_INTEGER in = {.QuadPart = -10ll * us};
    if (us < 20000 && fine && SetWaitableTimer(fine, &in, 0, NULL, NULL, FALSE))
        WaitForSingleObject(fine, 1000);
    else
        SDL_Delay(us / 1000 > 0 ? us / 1000 : 1);
#else
    struct timespec t = {us / 1000000, us % 1000000 * 1000L};
    while (nanosleep(&t, &t) && errno == EINTR)
        ;                                                       // (woken by a signal: the rest of it)
#endif
}

void plat_perf_trouble(void)
{
}

void plat_set_perf(int level)
{
    (void)level;
}

void plat_busy(bool on)
{
    (void)on;
}

void plat_log(const char * fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
#ifdef __ANDROID__
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, fmt, ap);      // logcat
    va_end(ap);
#else
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
#endif
}

// a phone's vibrator (SDL lists it as a haptic device of its own, "VIBRATOR_SERVICE"): a short tick for each fret
// pressed on the glass, which has nothing under the finger to feel. Opened at start, so a song never waits on it
static SDL_Haptic * phone_haptic;

static void haptic_open(void)
{
#ifdef __ANDROID__
    if (SDL_InitSubSystem(SDL_INIT_HAPTIC) != 0)
        return;
    int n = SDL_NumHaptics();
    for (int i = 0; i < n && !phone_haptic; i++) {
        const char * name = SDL_HapticName(i);
        if (name && strstr(name, "VIBRATOR"))           // the phone's own, not a controller's rumble
            phone_haptic = SDL_HapticOpen(i);
    }
    if (phone_haptic && SDL_HapticRumbleInit(phone_haptic) != 0) {
        SDL_HapticClose(phone_haptic);
        phone_haptic = NULL;
    }
    plat_log("haptic: %s (%d devices)", phone_haptic ? "the phone's vibrator" : "none", n);
#endif
}

#ifdef __ANDROID__
// the activity's haptic(kind): the phone's own tuned tick, click and heavy click (see GHVitaActivity.haptic)
static void android_haptic(int kind)
{
    static jclass cls;
    static jmethodID m;
    static bool tried;
    JNIEnv * env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    if (!env)
        return;
    if (!tried) {
        tried = true;
        jobject act = (jobject)SDL_AndroidGetActivity();
        if (act) {
            jclass c = (*env)->GetObjectClass(env, act);
            if (c) {
                cls = (jclass)(*env)->NewGlobalRef(env, c);
                m = (*env)->GetStaticMethodID(env, cls, "haptic", "(I)V");
                (*env)->DeleteLocalRef(env, c);
            }
            (*env)->DeleteLocalRef(env, act);
        }
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            m = NULL;
        }
    }
    if (!cls || !m)
        return;
    (*env)->CallStaticVoidMethod(env, cls, m, (jint)kind);
    if ((*env)->ExceptionCheck(env))
        (*env)->ExceptionClear(env);
}
#endif

void plat_haptic(float strength, int ms)
{
    if (strength <= 0 || ms <= 0)
        return;
#ifdef __ANDROID__
    // a tick (light), a click (strong) or a heavy click (Star Power, a long one)
    android_haptic(ms >= 35 ? 2 : strength >= 0.6f || ms >= 20 ? 1 : 0);
    return;
#endif
    if (phone_haptic)
        SDL_HapticRumblePlay(phone_haptic, strength > 1 ? 1 : strength, (Uint32)ms);
#ifndef __ANDROID__
    static int logit = -1;
    if (logit < 0)
        logit = getenv("GHV_HAPTICLOG") != NULL;
    if (logit)                          // tests: what a phone would feel
        plat_log("haptic %.2f %d", strength, ms);
#endif
}

bool plat_net_up(char * err, int err_size)
{
#ifdef __PROSPERO__
    extern void ps5_net_begin(void);
    ps5_net_begin();
#endif
    (void)err;
    (void)err_size;
    return true;
}

void plat_keep_awake(void)
{
}

void plat_text_begin(const char * title, const char * initial)
{
    plat_log("text: %s", title);
    snprintf(typed, sizeof(typed), "%s", initial);
    typing = true;
    text_result = 0;
    SDL_StartTextInput();
}

void plat_text_set(const char * text)
{
    if (typing)
        snprintf(typed, sizeof(typed), "%s", text);
}

void plat_text_end(void)
{
    if (typing) {
        typing = false;
        SDL_StopTextInput();
    }
}

int plat_text_poll(char * text, int size)
{
    if (!typing)
        return -1;
    if (script_text_ready) {
        snprintf(typed, sizeof(typed), "%s", script_text);
        script_text_ready = false;
        text_result = 1;
    }
    snprintf(text, size, "%s", typed);
    if (!text_result)
        return 0;
    typing = false;
    SDL_StopTextInput();
    return text_result;
}

static void window_shot(const char * path)
{
    const int ww = win_w, wh = win_h;
    unsigned char * all = malloc((size_t)ww * (size_t)wh * 4);
    FILE * o = all ? fopen(path, "wb") : NULL;
    if (o) {
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, all);
        fprintf(o, "P6\n%d %d\n255\n", ww, wh);
        for (int y = wh - 1; y >= 0; y--) {
            unsigned char * row = all + (size_t)y * (size_t)ww * 4;
            for (int x = 0; x < ww; x++)
                row[x * 3] = row[x * 4], row[x * 3 + 1] = row[x * 4 + 1], row[x * 3 + 2] = row[x * 4 + 2];
            fwrite(row, 3, (size_t)ww, o);
        }
        fclose(o);
    }
    free(all);
}

void plat_screenshot(const char * name)
{
    static unsigned char px[SCREEN_W * SCREEN_H * 3];
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (getenv("GHV_SHOTWIN")) {
        // tests: the whole window, whatever its shape
        char p2[700];
        snprintf(p2, sizeof(p2), "%s/%s.ppm", shot_dir, name);
        window_shot(p2);
        return;
    }
    if (win_w != SCREEN_W || win_h != SCREEN_H)
        return;                 // shots are of the picture at its own size
#ifdef GHV_ES
    static unsigned char rgba[SCREEN_W * SCREEN_H * 4];
    glReadPixels(0, 0, SCREEN_W, SCREEN_H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
        memcpy(px + i * 3, rgba + i * 4, 3);
#else
    glReadPixels(0, 0, SCREEN_W, SCREEN_H, GL_RGB, GL_UNSIGNED_BYTE, px);
#endif
    char path[700];
    snprintf(path, sizeof(path), "%s/%s.ppm", shot_dir, name);
    FILE * f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int y = SCREEN_H - 1; y >= 0; y--)
        fwrite(px + y * SCREEN_W * 3, 1, SCREEN_W * 3, f);
    fclose(f);
    plat_log("shot: %s", path);
}

long long plat_free_bytes(void)
{
#ifdef GHV_PS5
    // The free-space display is optional. Never call statvfs from a PS5 menu.
    return -1;
#elif defined(_WIN32)
    ULARGE_INTEGER avail;
    return GetDiskFreeSpaceExA(".", &avail, NULL, NULL) ? (long long)avail.QuadPart : -1;
#else
    struct statvfs v;
    // on a phone the process's current directory isn't the card the songs are on: ask about the data folder (on a PS5 with a drive of its own, the drive new ones go on)
    const char * at = songs_drive() ? songs_dir() : data_dir;
    return statvfs(at, &v) ? -1 : (long long)v.f_bavail * (long long)v.f_frsize;
#endif
}

void plat_local_time(struct tm * out)
{
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    if (tm)
        *out = *tm;
    else
        memset(out, 0, sizeof(*out));
}

// a laptop's battery; GHV_BATTERY=<percent> stands one in for the tests
int plat_battery(bool * charging)
{
    const char * e = getenv("GHV_BATTERY");
    if (charging)
        *charging = false;
    if (e)
        return atoi(e);
    int secs, pct;
    SDL_PowerState st = SDL_GetPowerInfo(&secs, &pct);
    if (charging)
        *charging = st == SDL_POWERSTATE_CHARGING;
    return (st == SDL_POWERSTATE_ON_BATTERY || st == SDL_POWERSTATE_CHARGING) && pct >= 0 ? pct : -1;
}
