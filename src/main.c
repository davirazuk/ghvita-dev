#include <ctype.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define STEP(x) EM_ASM({ window.__ghStep = UTF8ToString($0); }, x)
#else
#define STEP(x) ((void)0)
#endif
// GH Vita: the screens (title, song list, part and difficulty, the song, pause, results, options, calibration, the
// song downloader)
#include <math.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "plat.h"
#include "gfx.h"
#include "font.h"
#include "lang.h"
#include "faces.h"
#include "res.h"
#include "band3d.h"
#include "bakefs.h"
#include "lightshow.h"
#include "wtcam.h"
#include "disc.h"
#include "audio.h"
#include "shrink.h"
#include "songs.h"
#include "player.h"
#include "songconv.h"
#include "net.h"
#include "achieve.h"
#include "tour.h"
#include "crowd3d.h"
#include "career.h"
#include "chart.h"
#include "game.h"
#include "replay.h"
#include "voicefx.h"
#include "vocals.h"
#include "dl.h"
#include "update.h"
#include "mp.h"
#include "p2p.h"
#include "phone.h"

static bool mp_picking;             // the song list picks the lobby's song (PLAY TOGETHER)
static bool mp_round;               // a song played together is on (its results go back to the lobby)
static int mp_rp[3], mp_rn;          // the other players this song (mp's numbers), in game_net_join's order
// TWO ON THIS DEVICE: the next song picked has a second player on a controller (their mode, part and difficulty)
static bool duo_armed, quad_armed;
static int duo_count = 2;
static int duo_mode, duo_part = PART_BASS, duo_diff = 3;
// the band lobby's other players, Guitar Hero 5's way: a controller presses its X (A) on GET READY to take a slot; up and
// down pick its part, left and right its difficulty, Triangle (Y) co-op or versus, Circle (B) drops out. They stay in
// the band song after song till the main menu
static struct {
    bool in;
    int part, diff, lanes;
    uint32_t last;
} lobby_join[4];
static bool result_duo;             // the results are two on this device's
static void duo_begin(void);
static bool mp_final_in;            // the round's last word from the other has come (their final score)
static bool mp_they_paused;         // the pause is theirs
static bool mp_resume_mine;         // this one's resume is counting down (the host's wins when both resumed at once)
static double mp_their_pause_t = -1;    // where in the song the other one paused (-1: not heard)
static double mp_resume_at;         // a resume on both: the moment (this clock), and from where in the song
static double mp_resume_t;
static int mp_row;
static int mp_go;                   // the main menu's ONLINE submenu: 1 host a room, 2 type a code, as ONLINE opens
static void mp_round_over(void);
enum { S_TITLE, S_MAIN, S_TOUR, S_SONGS, S_SELECT, S_PRACTICE, S_PLAY, S_PAUSE, S_RESUME, S_RESULTS, S_OPTIONS, S_CALIBRATE, S_EMPTY,
       S_DOWNLOAD, S_UPDATE, S_CAREER, S_NEWS, S_PLAYERS, S_PLAYER_EDIT, S_FACEOFF, S_GIGDONE, S_REPLAYS, S_ROCKERS, S_MULTI,
       S_MLOBBY, S_MSHARE, S_CONTROLLERS, S_KEYMAP, S_ROGUE, S_SETUP };

static int screen = S_TITLE;
static double now_s, screen_t;
static double gap_s;                // since the frame before

// how many 60ths of a second that is: what a menu eases by the frame (a 240 Hz monitor's lists snapped, four times quicker)
static float frame60(void)
{
    double d = gap_s * 60;
    return d > 0.85 && d < 1.2 ? 1 : d > 6 ? 6 : d < 0 ? 0 : (float)d;
}
static int screen_frames;           // frames since the screen changed
static bool overlay_on;             // the system's quick menu just came up
static volatile bool shrink_running;    // the settings' shrink is working through the songs (menu_music stands down)
static Pad pad;
static uint32_t pressed, repeat;    // repeat: pressed, plus held directions repeating
// what the help bar drew last frame, for a finger: each button's stretch of the bar; and whether the screen's been touched
static int tap_count;
// touch_used: the screen's been touched (a Vita with its buttons still shows them); touch_only: a phone, nothing but
// the screen, so nothing on it speaks of buttons
static bool touch_used;
#ifdef __ANDROID__
static const bool touch_only = true;
#else
static bool touch_only;         // GHV_TOUCH=1 on the desktop, to look at a phone's screens
#endif
// What can be tapped on the screen, as it was last drawn: a list's row (a tap goes to it, so many steps from the choice,
// and picks it), an on-screen button (presses that button), a key of the search keyboard. A tap that lands on none of
// them does nothing, as on any touch screen; only a screen with nothing at all to tap takes it as Cross (the title)
enum { TAP_ROW, TAP_BTN, TAP_KEY, TAP_PICK };   // TAP_PICK: a row a tap only moves to (a setting: a stray tap changed it)
static struct { float x, y, w, h; int kind, val; } tap_items[96];
static int tap_item_count;
static int tapped_key = -1;     // this frame's tapped key (the keyboard's), -1 none
// a list that scrolls under the finger itself (the song list): it says so as it's drawn (list_scrolls), and the next
// frame's drag or flick comes to it as pixels (touch_scroll: how far the rows go up) instead of steps of the choice
static bool list_scrolls, list_scrolls_last, touch_dragging;
static float touch_scroll;

static bool tap_frozen;         // a second drawing of the same screen (a menu held upright): its taps are in already

static void tap_add(float x, float y, float w, float h, int kind, int val)
{
    if (tap_frozen)
        return;
    if (tap_item_count < 96) {
        tap_items[tap_item_count].x = x;
        tap_items[tap_item_count].y = y;
        tap_items[tap_item_count].w = w;
        tap_items[tap_item_count].h = h;
        tap_items[tap_item_count].kind = kind;
        tap_items[tap_item_count++].val = val;
    }
}

static void tap_item(float x, float y, float w, float h, int delta)
{
    tap_add(x, y, w, h, TAP_ROW, delta);
}

// a row whose value a tap would change (a setting): a tap on it when it isn't the chosen one only chooses it; on the chosen
// one it's Cross. (A tap meant for the row above changed the scoring engine, or turned Sudden death on)
static void tap_pick(float x, float y, float w, float h, int delta)
{
    tap_add(x, y, w, h, TAP_PICK, delta);
}

static void tap_btn(float x, float y, float w, float h, uint32_t btn)
{
    tap_add(x, y, w, h, TAP_BTN, (int)btn);
}

static void tap_key(float x, float y, float w, float h, int id)
{
    tap_add(x, y, w, h, TAP_KEY, id);
}
static bool autoplay;

// the song list: sel is the song in the library; the view is what's shown of it, searched and filtered
static int sel, top, pos;
static int * view;
static int view_n, view_cap;
static bool view_stale = true;
static char find_text[64];
// what the song list shows: the made-up lists (played long ago, never five stars, short ones), then SHOW_PART + each part
enum { SHOW_ALL, SHOW_FAVS, SHOW_NEW, SHOW_STALE, SHOW_UNSTARRED, SHOW_NOGOLD, SHOW_SHORT, SHOW_LONG, SHOW_PART };
static int show;
static double sel_t;
static Tex * art;
static int art_for = -1, preview_for = -1;
// part and difficulty
static bool mt_pedal_on;                // (a Tour together: this show's played with a pedal: its scores aren't the song's own)
static int sel_part, sel_diff;
static int want_diff;               // the difficulty last picked (a part without it gets the nearest)
static uint8_t sel_diffs[PART_COUNT];   // the difficulties each part of the chosen song has, a bit each
static int menu_index;
static Result result;
static int result_ach[6], result_ach_n;   // achievements this song unlocked
static int result_medal;                  // a better medal than the chart had, or 0
static bool result_best, result_daily;   // a new best; today's daily song done
static int result_slowed;                 // the Song speed % of a run played slower than the song (it isn't saved), or 0
static int result_faster;                 // the Song speed % of a run played faster (it's saved), or 0
// the results screen's other page: this chart's last plays (this one last)
#define HIST_MAX 10
static Played hist[HIST_MAX];
static int hist_n;
static bool results_history, hist_has_this;   // this play is hist's last (it was saved)
static int options_from;
// calibration
static double calib_hits[32];
static int calib_count;
static bool calib_playing;
static bool calib_fresh, calib_start_video;   // the menu asked for the audio or the video test
static int calib_from = S_MAIN;               // and which screen to hand back to when it's done
static int controllers_from = 10;   // (S_OPTIONS)
static void setup_begin(bool one);
static bool setup_trying(void);
static void songs_again(void);
// a controller or guitar is plugged in (the Vita's own buttons don't count): the menus name its buttons, not a keyboard
// the prompts show the keyboard's keys: a PC played on its keyboard last (a controller plugged in but not in use showed
// its buttons over the keys being pressed; the user: "the keybinds shown arent always what should be")
static bool plat_pad_last_(void);
static bool kb_prompts(void)
{
    return game_pc_keys && !touch_only && !plat_pad_last_();
}

static bool plat_pad_last_(void)
{
    return plat_pad_last();
}

// a guitar is plugged in (or a controller set up as one): a pad's A/B/X/Y glyphs mean nothing on it, so the menus
// what the settings say of the language and the microphone, put into force
static void settings_in(void)
{
    lang_set(cfg.lang);
    plat_mic_pick(cfg.mic);
}

// name its own frets and strum
static bool guitar_plugged(void)
{
    int n = plat_ctrl_count();
    for (int i = 0; i < n; i++) {
        int kind = plat_ctrl_kind(i);
        if (kind == 3)
            continue;                   // the device's own buttons (a Vita's): not a guitar
        if (kind == 1 || plat_ctrl_bound(i))
            return true;
    }
    return false;
}
static const char * guitar_hint(const char * sprite, uint32_t * col)
{
    if (!strcmp(sprite, "btn_cross")) { *col = RGBA(60, 220, 70, 255); return "Green"; }
    if (!strcmp(sprite, "btn_circle")) { *col = RGBA(250, 70, 50, 255); return "Red"; }
    if (!strcmp(sprite, "btn_square")) { *col = RGBA(255, 220, 40, 255); return "Yellow"; }
    if (!strcmp(sprite, "btn_triangle")) { *col = RGBA(70, 140, 255, 255); return "Blue"; }
    if (!strcmp(sprite, "btn_l") || !strcmp(sprite, "btn_r")) { *col = RGBA(255, 150, 40, 255); return "Orange"; }
    if (!strcmp(sprite, "btn_up") || !strcmp(sprite, "btn_down")) { *col = WHITE; return "Strum"; }
    if (!strcmp(sprite, "btn_start")) { *col = WHITE; return "Start"; }
    if (!strcmp(sprite, "btn_select")) { *col = WHITE; return "Select"; }
    *col = WHITE;
    return NULL;                        // left/right: no guitar button for them, the words alone
}
// what a PS5's pad has written where a Vita has L, R, Start and Select: its Create button is the console's own (a game never hears of it), so what Select does
// here is a press of the touch pad, and "SELECT" was a button nobody could find. NULL: it's called the same there
static const char * ps5_name(const char * sprite, bool word)
{
#ifdef GHV_PS5
    static const struct { const char * of, * pill, * said; } n[] = {
        {"btn_l", "L1", "L1"}, {"btn_r", "R1", "R1"}, {"btn_start", "OPTIONS", "Options"}, {"btn_select", "TOUCH PAD", "Touch pad"}};
    for (size_t i = 0; i < sizeof(n) / sizeof(n[0]); i++)
        if (!strcmp(sprite, n[i].of))
            return word ? n[i].said : n[i].pill;
#else
    (void)sprite, (void)word;
#endif
    return NULL;
}

// and its picture, as those there are pictures of look: h high, how wide it is (draw: false, only that)
static float ps5_pill(const char * label, float x, float y, float h, bool draw)
{
    const float w = fmaxf(h, font_width(res.ui, label, h * 0.62f) + h * 0.56f);
    if (draw) {
        const float b = h * 0.075f;
        gfx_round_rect(x, y, w, h, h * 0.3f, RGBA(206, 204, 200, 255), RGBA(206, 204, 200, 255));
        gfx_round_rect(x + b, y + b, w - 2 * b, h - 2 * b, h * 0.24f, RGBA(28, 28, 32, 255), RGBA(28, 28, 32, 255));
        font_draw(res.ui, label, x + w / 2, y + h * 0.16f, h * 0.62f, RGBA(238, 237, 234, 255), ALIGN_CENTER);
    }
    return w;
}

// a sentence with buttons in it, each called what it is on what's being played with: {X} {O} {S} {T} {L} {R} {ST} {SE}
// (Cross, Circle, Square, Triangle...) become a keyboard's keys, a guitar's frets, or the pad's own names. They were
// written into the sentences as the Vita's: "Press X" on a PC, where X is Back
static const char * bt(const char * in)
{
    in = tr(in);
    static const struct { const char * tok; int key; const char * sprite, * pad; } b[] = {
        {"{X}", KM_CROSS, "btn_cross", "X"}, {"{O}", KM_CIRCLE, "btn_circle", "Circle"}, {"{S}", KM_SQUARE, "btn_square", "Square"},
        {"{T}", KM_TRIANGLE, "btn_triangle", "Triangle"}, {"{L}", KM_L, "btn_l", "L"}, {"{R}", KM_R, "btn_r", "R"},
        {"{ST}", KM_START, "btn_start", "Start"}, {"{SE}", KM_SELECT, "btn_select", "Select"}};
    static char buf[8][360];
    static int at;
    char * o = buf[at++ & 7];
    size_t k = 0;
    const bool guitar = guitar_plugged(), keys = kb_prompts();
    while (*in && k < sizeof(buf[0]) - 1) {
        const char * w = NULL;
        for (size_t i = 0; *in == '{' && i < sizeof(b) / sizeof(b[0]) && !w; i++)
            if (!strncmp(in, b[i].tok, strlen(b[i].tok))) {
                uint32_t c;
                w = guitar ? guitar_hint(b[i].sprite, &c) : keys ? keymap_key_name(b[i].key) : ps5_name(b[i].sprite, true);
                w = w ? w : b[i].pad;
                in += strlen(b[i].tok);
            }
        if (w)
            while (*w && k < sizeof(buf[0]) - 1)
                o[k++] = *w++;
        else
            o[k++] = *in++;
    }
    o[k] = 0;
    return o;
}

// what the player does to a row: a tap on a phone, else the button
static const char * bt_press(const char * after)
{
    char t[80];
    snprintf(t, sizeof(t), touch_only ? "Tap%s" : "Press {X}%s", after);
    return bt(t);
}

// a number with its thousands apart: 412,350
static const char * commas(long long v)
{
    static char buf[8][32];
    static int at;
    char d[32], * o = buf[at++ & 7];
    int n = snprintf(d, sizeof(d), "%lld", v < 0 ? 0 : v), k = 0;
    for (int i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0)
            o[k++] = ',';
        o[k++] = d[i];
    }
    o[k] = 0;
    return o;
}

// a line in the corner for a few seconds ("Added Reptilia")
static char toast[160];
static double toast_t = -10;

static void menu_music_stop(void);

// a setlist's running totals, for its summary at the end
static struct {
    int songs, score, stars, hit, total, fcs, best_score;
    char best[96];
} gig;
static double outro_t = -1;          // the song's done: when its closing moment began (-1 none)

// a menu coming on: the direction it came from (1 deeper: from the right, -1 back out: from the left)
static int enter_dir = 1;
static double mix_t = -9;              // when what's on a menu last changed whole (another screen, tab or step): the one before melts into it (menu_mix)
static bool mix_ok;                     // the menu before was kept to do that with
#define MIX_S 0.13                      // how long that takes
static int screen_depth(int s);
static int screen_before = -1;      // the screen before this one (the main menu opens a submenu coming back, not from the title)

// The speed picked on a song's own screen is that song's: theirs (the Options') again for the next
static void speed_back(void)
{
    if (song_speed_mine)
        cfg.song_speed = song_speed_mine, song_speed_mine = 0;
}

static void go(int s)
{
    if (s != S_SELECT && s != S_PRACTICE && s != S_PLAY && s != S_PAUSE && s != S_RESUME && s != S_RESULTS && s != S_OPTIONS && s != S_CALIBRATE && s != S_KEYMAP && s != S_CONTROLLERS)
        speed_back();
    screen_before = screen;
    enter_dir = screen_depth(s) >= screen_depth(screen) ? 1 : -1;
    if (s != S_TITLE && s != S_MAIN)
        menu_music_stop();
    if (s != S_PLAY)
        outro_t = -1;           // a song's closing moment never carries over
    songs_flush();              // tier estimates made on the last screen go into the library file
    if (screen == S_RESULTS && s != S_RESULTS && game_after_on())
        game_stop();            // (left some other way)
    screen = s;
    screen_t = mix_t = now_s;
    screen_frames = 0;
    menu_index = 0;
}

static void update_repeat(void)
{
    static uint32_t held_dirs;
    static double held_since, last_rep;
    uint32_t dirs = pad.buttons & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_L | BTN_R);
    repeat = pressed;
    if (dirs != held_dirs) {
        held_dirs = dirs;
        held_since = last_rep = now_s;
        return;
    }
    if (dirs && now_s - held_since > 0.35 && now_s - last_rep > 0.065) {
        repeat |= dirs;
        last_rep = now_s;
    }
}

// a menu held upright on a phone: the help bar's actions become the pad's buttons (hb), the bar itself not drawn
static bool portrait_menu;
static float menu_seen_x, menu_seen_w = SCREEN_W;    // held upright: the part of the picture on the screen (x, width)
static struct { char label[32]; uint32_t btn; } hb[12];
static int hb_n;

enum { WTUI_PANEL, WTUI_BANNER, WTUI_CARD, WTUI_BAR, WTUI_BOX, WTUI_SETPANEL, WTUI_STRIP, WTUI_N };
static Tex * wt_ui(int which);
static void wt_ui_draw(int which, float x, float y, float w, float h, uint32_t col);
static void menu_back(uint32_t col);
static void menu_ground_tall(uint32_t col, Tex * v);

// a dim (or a fade) over a menu, to the screen's own edges: over the picture alone it left the ground at its sides, or
// over and under it, lit (a 16:10 monitor, a phone on its side)
static void dim_all(uint32_t col)
{
    const bool on = gfx_over_x() > 0 || gfx_over_y() > 0;
    if (!on)
        gfx_over(true, true);
    const bool mine = !on && (gfx_over_x() > 0 || gfx_over_y() > 0);
    if (mine)
        gfx_2d();
    gfx_rect(0, 0, SCREEN_W, SCREEN_H, col);
    if (mine) {
        gfx_over(false, false);
        gfx_2d();
    }
}
static void menu_upright_foot(float * foot);
static float menu_below(void);

// the new style's colours: Stage Tour's navy frames and hairlines with Stage Dive's own fire on them - the chosen
// thing a deep red fading out, the header's tick gold, what's secondary warm (the user: "mix styles a bit cause idk if
// it fits the highway and everything else" - its blue-violet sat apart from the game's red, gold and fire)
#define STC_TICK RGBA(255, 186, 64, 255)
#define STC_SEL_L RGBA(156, 32, 28, 255)
#define STC_SEL_R RGBA(30, 18, 22, 255)
#define STC_EDGE RGBA(255, 226, 190, 255)
#define STC_INFO RGBA(238, 196, 124, 255)
#define STC_INFO_DIM RGBA(206, 168, 112, 255)

// the buttons' bar's back: World Tour's riveted leather strip (from the player's disc), else a dark fade
static bool ui_new(void);
static bool tour_flat;
static void upper(char * out, size_t size, const char * in);
static bool ui_new(void);
#define TITLE_FONT (ui_new() ? res.display : res.title)      // (Stage Tour's style: its condensed face for titles too)

// Stage Tour's menus' ground: dark navy under a paisley drawn in fine lines (its own is a paisley print). Each motif is
// a comma - a half disc, a small disc at its foot, a small disc cut from its top so the tail curls - outlined with two
// lines nested inside, an eye in its head; little rings between them. Laid on a seamless tile, generated once
static float paisley_d(float x, float y)
{
    float big = hypotf(x, y) - 1, half = fmaxf(big, -x);
    float foot = hypotf(x, y + 0.5f) - 0.5f, cut = hypotf(x, y - 0.5f) - 0.5f;
    return fmaxf(fminf(half, foot), -cut);
}

static Tex * st_menu_pattern(void)
{
    static Tex * t;
    static bool made;
    if (!made) {
        made = true;
        enum { N = 512 };
        static uint8_t px[N * N * 4];
        static float acc[N * N];
        // the motifs packed tight as Stage Tour's print is, scattered by a fixed seed (the same every time): each tried
        // place kept if it clears every one already laid (across the tile's wrap too); then small rings in the gaps
        static float m[48][4], rings[160][3];
        int nm = 0, nr = 0;
        uint32_t seed = 0x5eed1234u;
        #define PRND() ((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.0f
        for (int tries = 0; tries < 3000 && nm < 48; tries++) {
            float cx = PRND() * N, cy = PRND() * N, r = 34 + PRND() * 40, ang = PRND() * 6.2832f;
            bool ok = true;
            for (int k = 0; k < nm && ok; k++) {
                float dx = fabsf(cx - m[k][0]), dy = fabsf(cy - m[k][1]);
                dx = fminf(dx, N - dx), dy = fminf(dy, N - dy);
                ok = hypotf(dx, dy) > (r + m[k][2]) * 0.82f;
            }
            if (ok)
                m[nm][0] = cx, m[nm][1] = cy, m[nm][2] = r, m[nm][3] = ang, nm++;
        }
        for (int tries = 0; tries < 6000 && nr < 160; tries++) {
            float cx = PRND() * N, cy = PRND() * N, r = 4 + PRND() * 9;
            bool ok = true;
            for (int k = 0; k < nm && ok; k++) {
                float dx = fabsf(cx - m[k][0]), dy = fabsf(cy - m[k][1]);
                dx = fminf(dx, N - dx), dy = fminf(dy, N - dy);
                ok = hypotf(dx, dy) > r + m[k][2] * 0.95f + 3;
            }
            for (int k = 0; k < nr && ok; k++) {
                float dx = fabsf(cx - rings[k][0]), dy = fabsf(cy - rings[k][1]);
                dx = fminf(dx, N - dx), dy = fminf(dy, N - dy);
                ok = hypotf(dx, dy) > r + rings[k][2] + 4;
            }
            if (ok)
                rings[nr][0] = cx, rings[nr][1] = cy, rings[nr][2] = r, nr++;
        }
        #undef PRND
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                float v = 0;
                for (int k = 0; k < nm; k++) {
                    float sc = m[k][2], ca = cosf(m[k][3]), sa = sinf(m[k][3]);
                    for (int oy = -1; oy <= 1; oy++)
                        for (int ox = -1; ox <= 1; ox++) {
                            float dx = x + 0.5f + ox * N - m[k][0], dy = y + 0.5f + oy * N - m[k][1];
                            if (fabsf(dx) > sc * 1.3f || fabsf(dy) > sc * 1.3f)
                                continue;
                            float lx = (dx * ca + dy * sa) / sc, ly = (-dx * sa + dy * ca) / sc;
                            float d = paisley_d(lx, ly) * sc;
                            // the outline and two lines inside it, finer
                            const float off[3] = {0, 5, 9}, wd[3] = {1.0f, 0.75f, 0.65f};
                            for (int o = 0; o < 3; o++)
                                v = fmaxf(v, fminf(1, fmaxf(0, wd[o] + 0.5f - fabsf(d + off[o]))));
                            // the eye: a ring and a dot in the head
                            float e = hypotf(lx, ly + 0.5f) * sc;
                            v = fmaxf(v, fminf(1, fmaxf(0, 1.3f - fabsf(e - sc * 0.2f))));
                            v = fmaxf(v, fminf(1, fmaxf(0, sc * 0.07f + 0.5f - e)));
                            // beads along the inside of the outline
                            if (d < -11 && d > -17 && sc > 44) {
                                float ang = atan2f(ly, lx), bead = fabsf(sinf(ang * 9));
                                v = fmaxf(v, 0.55f * fminf(1, fmaxf(0, (bead - 0.85f) * 8)) * fminf(1, fmaxf(0, 3 - fabsf(d + 14))));
                            }
                        }
                }
                for (int k = 0; k < nr; k++)
                    for (int oy = -1; oy <= 1; oy++)
                        for (int ox = -1; ox <= 1; ox++) {
                            float e = hypotf(x + 0.5f + ox * N - rings[k][0], y + 0.5f + oy * N - rings[k][1]);
                            v = fmaxf(v, fminf(1, fmaxf(0, 1.4f - fabsf(e - rings[k][2]))));
                            v = fmaxf(v, fminf(1, fmaxf(0, 2.2f - e)) * 0.8f);
                        }
                acc[y * N + x] = v;
            }
        for (int i = 0; i < N * N; i++) {
            uint8_t * o = &px[i * 4];
            o[0] = o[1] = o[2] = 255;
            o[3] = (uint8_t)(acc[i] * 255);
        }
        t = tex_rgba(px, N, N, TEX_MIPMAP | TEX_REPEAT);
    }
    return t;
}

static void help_bar_back(void)
{
    if (ui_new())
        return;                         // (Stage Tour's hints sit on its ground, small: no bar)
    if (wt_ui(WTUI_BAR))
        wt_ui_draw(WTUI_BAR, -14, SCREEN_H - 49, SCREEN_W + 28, 58, WHITE);
    else
        gfx_rect_grad(0, SCREEN_H - 42, SCREEN_W, 42, RGBA(0, 0, 0, 140), RGBA(0, 0, 0, 230));
}

static void help_bar(const char * const * items, int n)
{
    if (portrait_menu) {
        static const struct { const char * name; uint32_t btn; } pm[] = {
            {"btn_cross", BTN_CROSS}, {"btn_circle", BTN_CIRCLE}, {"btn_square", BTN_SQUARE}, {"btn_triangle", BTN_TRIANGLE},
            {"btn_l", BTN_L}, {"btn_r", BTN_R}, {"btn_start", BTN_START}, {"btn_select", BTN_SELECT}};
        hb_n = 0;
        for (int i = 0; i + 1 < n && hb_n < 12; i += 2)
            for (size_t m = 0; m < sizeof(pm) / sizeof(pm[0]); m++)
                if (!strcmp(items[i], pm[m].name) && items[i + 1][0]) {
                    snprintf(hb[hb_n].label, sizeof(hb[0].label), "%s", items[i + 1]);
                    hb[hb_n++].btn = pm[m].btn;
                }
        return;
    }
    if (guitar_plugged()) {
        // a guitar: its own frets in their colours, the strum, Start and Select (not a pad's glyphs, not the keyboard)
        help_bar_back();
        float total = 0;
        for (int i = 0; i + 1 < n; i += 2) {
            uint32_t c;
            const char * g = guitar_hint(items[i], &c);
            total += (g ? font_width(res.ui, g, 22) + 8 : 0) + font_width(res.ui, items[i + 1], 26) + 22;
        }
        float k = total - 22 > SCREEN_W - 36 ? (SCREEN_W - 36) / (total - 22) : 1, x = 18;
        for (int i = 0; i + 1 < n; i += 2) {
            uint32_t c;
            const char * g = guitar_hint(items[i], &c);
            if (g) {
                font_draw(res.ui, g, x, SCREEN_H - 33, 22 * k, c, ALIGN_LEFT);
                x += font_width(res.ui, g, 22 * k) + 8;
            }
            font_draw(res.ui, items[i + 1], x, SCREEN_H - 34, 26 * k, WHITE, ALIGN_LEFT);
            x += font_width(res.ui, items[i + 1], 26 * k) + 22;
        }
        return;
    }
    help_bar_back();
    // a long row is made smaller to fit, rather than running off the right edge
    float total = 0;
    for (int i = 0; i + 1 < n; i += 2) {
        const Sprite * b = atlas_get(res.hud, items[i]);
        const char * own = ps5_name(items[i], false);
        total += (own ? ps5_pill(own, 0, 0, 28, false) : b->w * 28.0f / b->h) + 6 + font_width(res.ui, items[i + 1], 26) + 22;
    }
    float k = total - 22 > SCREEN_W - 36 ? (SCREEN_W - 36) / (total - 22) : 1;
    if (ui_new())
        k *= 0.62f;                     // (Stage Tour's: small, quiet, along the foot)
    float x = 18;
    for (int i = 0; i + 1 < n; i += 2) {
        const Sprite * b = atlas_get(res.hud, items[i]);
        float w = b->w * 28.0f * k / b->h, x0 = x;
        if (touch_only) {
            // no buttons on a phone: the words alone, each on a chip to tap (one with no words is left out)
            if (!items[i + 1][0])
                continue;
            float tw = font_width(res.ui, items[i + 1], 26 * k);
            gfx_rect(x - 6, SCREEN_H - 38, tw + 22, 34, RGBA(255, 255, 255, 34));
            gfx_rect(x - 6, SCREEN_H - 38, tw + 22, 2, RGBA(255, 200, 90, 200));
            x += 5;
        } else if (kb_prompts()) {
            // (an action with no name: not shown - but the first of a pair, "Q W Tabs")
            if (!items[i + 1][0] && !(!strcmp(items[i], "btn_l") && i + 3 < n && !strcmp(items[i + 2], "btn_r")))
                continue;
            // a PC: the key that does it, on a keycap
            static const struct { const char * name; int action; } kk[] = {
                {"btn_cross", KM_CROSS}, {"btn_circle", KM_CIRCLE}, {"btn_square", KM_SQUARE},
                {"btn_triangle", KM_TRIANGLE}, {"btn_l", KM_L}, {"btn_r", KM_R},
                {"btn_start", KM_START}, {"btn_select", KM_SELECT}, {"btn_left", KM_LEFT},
                {"btn_up", KM_UP}, {"btn_right", KM_RIGHT}, {"btn_down", KM_DOWN}};
            const char * key = "?";
            for (size_t m = 0; m < sizeof(kk) / sizeof(kk[0]); m++)
                if (strcmp(items[i], kk[m].name) == 0)
                    key = keymap_key_name(kk[m].action);
            if (ui_new()) {
                // Stage Tour's: the key in brackets, white, plain text (its footer: "[Up] [Down] Navigate  [1] Select")
                char kb[48];
                snprintf(kb, sizeof(kb), "[%s]", key);
                x += font_draw(res.ui, kb, x, SCREEN_H - 33, 26 * k, WHITE, ALIGN_LEFT) + 6 * k;
            } else
                x += ui_keycap(key, x, SCREEN_H - 36 * k, 30 * k, 1) + 7 * k;
        } else if (ps5_name(items[i], false))
            x += ps5_pill(ps5_name(items[i], false), x, SCREEN_H - 21 - 14 * k, 28 * k, true) + 6 * k;
        else {
            gfx_sprite(b, x, SCREEN_H - 21 - 14 * k, w, 28 * k, WHITE);
            x += w + 6 * k;
        }
        x += font_draw(res.ui, items[i + 1], x, ui_new() ? SCREEN_H - 33 : SCREEN_H - 21 - 13 * k, 26 * k,
                       ui_new() ? RGBA(170, 178, 196, 255) : RGBA(245, 225, 190, 255), ALIGN_LEFT) + (!items[i + 1][0] ? 4 : ui_new() ? 30 : 22) * k;
        // each is a thing to tap: the button it shows (menu_touch)
        static const struct { const char * name; uint32_t btn; } map[] = {
            {"btn_cross", BTN_CROSS}, {"btn_circle", BTN_CIRCLE}, {"btn_square", BTN_SQUARE}, {"btn_triangle", BTN_TRIANGLE},
            {"btn_l", BTN_L}, {"btn_r", BTN_R}, {"btn_start", BTN_START}, {"btn_select", BTN_SELECT},
            {"btn_left", BTN_LEFT}, {"btn_up", BTN_UP},
        };
        for (size_t m = 0; m < sizeof(map) / sizeof(map[0]); m++)
            if (strcmp(items[i], map[m].name) == 0) {
                tap_btn(x0 - 8, SCREEN_H - 46, x - (items[i + 1][0] ? 10 * k : 0) - x0 + 8, 46, map[m].btn);
                if (map[m].btn == BTN_CIRCLE && (touch_only || (touch_used && !game_pc_keys)) && screen != S_MAIN && !portrait_menu) {
                    // back, where a thumb finds it: the top right corner
                    gfx_rect(SCREEN_W - 112, 0, 112, 34, RGBA(0, 0, 0, 190));
                    gfx_rect(SCREEN_W - 112, 32, 112, 2, RGBA(255, 200, 90, 220));
                    font_draw(res.ui, "< BACK", SCREEN_W - 56, 5, 22, RGBA(240, 240, 240, 240), ALIGN_CENTER);
                    tap_btn(SCREEN_W - 124, 0, 124, 48, BTN_CIRCLE);
                }
            }
    }
}

// Touch in the menus, as a touch screen: a tap on a row picks it, a tap on a button presses it, a key types; a tap on
// nothing does nothing. A finger dragged up or down a list scrolls it (the choice follows, a row every 46 pixels) and a
// flick carries on, slowing; dragged across, left and right. Two fingers at once are Back. In a song the notes have the
// screen: only the top corners are taken, the right one pause, the left one Star Power
// A menu on a phone held upright: the picture's list across the screen, bigger, and under it a thumb pad (a cross of
// arrows on the left, OK and Back on the right) that presses as a finger lands and repeats while it's held: the rows
// themselves are small to hit on a phone however big the picture gets
static struct { float x, y, w, h; uint32_t btn; } nav[20];
static int nav_n;

// a finger on one of the pad's buttons under a menu held upright (game pixels, as pad.touch_x/y)
static bool on_pad_button(float x, float y)
{
    for (int i = 0; i < nav_n; i++)
        if (x >= nav[i].x && x <= nav[i].x + nav[i].w && y - SCREEN_H >= nav[i].y && y - SCREEN_H <= nav[i].y + nav[i].h)
            return true;
    return false;
}

static void nav_arrow(float cx, float cy, float r, int dir, uint32_t c)
{
    // a triangle pointing dir (0 up, 1 down, 2 left, 3 right), as a quad with two corners together
    float p[4][3];
    float ax = dir == 2 ? -1 : dir == 3 ? 1 : 0, ay = dir == 0 ? -1 : dir == 1 ? 1 : 0;
    float px = -ay, py = ax;
    p[0][0] = cx + ax * r;           p[0][1] = cy + ay * r;
    p[1][0] = p[0][0];               p[1][1] = p[0][1];
    p[2][0] = cx - ax * r * 0.6f + px * r * 0.85f; p[2][1] = cy - ay * r * 0.6f + py * r * 0.85f;
    p[3][0] = cx - ax * r * 0.6f - px * r * 0.85f; p[3][1] = cy - ay * r * 0.6f - py * r * 0.85f;
    for (int i = 0; i < 4; i++)
        p[i][2] = 0;
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t cs[4] = {c, c, c, c};
    gfx_tex(NULL);
    gfx_quad(p, uv, cs);
}

static uint32_t nav_held;

static void pad_button(float x, float y, float w, float h, const char * label, uint32_t btn, bool primary)
{
    bool on = nav_held == btn, nu = ui_new();
    if (nu) {
        // (the New menus' own: dark boxes with a hairline, the main one in the choice's red)
        gfx_rect(x, y, w, h, primary ? RGBA(226, 190, 180, 255) : on ? RGBA(226, 190, 180, 255) : RGBA(58, 66, 86, 255));
        if (primary)
            gfx_rect_grad(x + 1.5f, y + 1.5f, w - 3, h - 3, on ? RGBA(224, 60, 50, 255) : RGBA(178, 34, 30, 255), on ? RGBA(160, 36, 32, 255) : RGBA(104, 20, 22, 255));
        else
            gfx_rect_grad(x + 1.5f, y + 1.5f, w - 3, h - 3, on ? RGBA(70, 78, 100, 255) : RGBA(32, 37, 50, 255), on ? RGBA(54, 60, 78, 255) : RGBA(21, 25, 34, 255));
    } else if (primary)
        gfx_rect_grad(x, y, w, h, on ? RGBA(255, 190, 80, 255) : RGBA(236, 120, 30, 245), on ? RGBA(230, 140, 40, 255) : RGBA(170, 70, 15, 245));
    else
        gfx_rect_grad(x, y, w, h, on ? RGBA(120, 100, 90, 255) : RGBA(66, 56, 50, 240), on ? RGBA(100, 84, 76, 255) : RGBA(40, 34, 30, 240));
    if (!nu)
        gfx_rect(x, y, w, 3, RGBA(255, 255, 255, primary ? 90 : 45));
    char up[40];
    size_t k = 0;
    for (; label[k] && k + 1 < sizeof(up); k++)
        up[k] = (char)(label[k] >= 'a' && label[k] <= 'z' ? label[k] - 32 : label[k]);
    up[k] = 0;
    float size = fminf(h * (primary ? 0.42f : 0.56f), 40 * (menu_seen_w > 470 ? menu_seen_w / 470 : 1));   // (as big on a screen shown whole)
    if (nu)
        font_draw_fit(res.display, up, x + w / 2, y + h / 2 - size * 0.62f, size * 1.1f, w - 16, primary ? WHITE : RGBA(214, 219, 230, 255), ALIGN_CENTER);
    else
        font_draw_fit(TITLE_FONT, up, x + w / 2, y + h / 2 - size * 0.55f, size, w - 16, primary ? RGBA(255, 246, 225, 255) : RGBA(235, 220, 200, 255), ALIGN_CENTER);
    if (nav_n < 20) {
        nav[nav_n].x = x; nav[nav_n].y = y; nav[nav_n].w = w; nav[nav_n].h = h; nav[nav_n++].btn = btn;
    }
}

// World Tour's own menu pieces, from the player's disc (disc_ui_import: disc/ui/<name>.png), loaded once when first
// drawn. NULL where the device has no disc art: the game's own look then.
static Tex * wt_ui(int which)
{
    static Tex * t[WTUI_N];
    static bool tried[WTUI_N];
    static const char * const names[WTUI_N] = {"panel", "banner", "card", "bar", "box", "setlist_panel", "setlist_strip"};
    if (which < 0 || which >= WTUI_N)
        return NULL;
    if (!tried[which]) {
        tried[which] = true;
        const char * dirs[2] = {plat_data_dir(), plat_asset_dir()};
        for (int i = 0; i < 2 && !t[which]; i++) {
            char p[600];
            snprintf(p, sizeof(p), "%sdisc/ui/%s.png", dirs[i], names[which]);
#ifdef __EMSCRIPTEN__
            if (i == 1)
                plat_wait_asset(p);     // (the page's menu pack)
#endif
            FILE * f = fopen(p, "rb");
            if (f) {
                fclose(f);
                t[which] = tex_load(p, TEX_MIPMAP);
            }
        }
    }
    return t[which];
}

static void wt_ui_draw(int which, float x, float y, float w, float h, uint32_t col)
{
    Tex * t = wt_ui(which);
    if (t)
        gfx_sprite(&(Sprite){t, 0, 0, 1, 1, (float)t->w, (float)t->h}, x, y, w, h, col);
}

static void draw_menu_pad(bool show)
{
    nav_n = 0;
    float bx, bw, below = plat_menu_band(&bx, &bw);
    if (!show || below < 60)
        return;
    gfx_below_begin(below);
    float band = fminf(plat_menu_pad(), below), top0 = below - band;      // the pad's own band, at the bottom
    const bool nu = ui_new();
    if (nu) {
        gfx_rect_grad(bx, top0, bw, band, RGBA(15, 18, 26, 255), RGBA(8, 10, 15, 255));
        gfx_rect(bx, top0, bw, 1.5f, RGBA(58, 66, 86, 255));
    } else {
        gfx_rect_grad(bx, top0, bw, band, RGBA(24, 18, 14, 255), RGBA(10, 8, 8, 255));
        gfx_rect(bx, top0, bw, 3, RGBA(255, 170, 60, 160));
    }
    // the menu's own actions (what its help bar names), big, a row of up to three under the picture
    const char * ok_label = "OK", * back_label = "BACK";
    int extra[12], ne = 0;
    for (int i = 0; i < hb_n; i++) {
        if (hb[i].btn == BTN_CROSS)
            ok_label = hb[i].label;
        else if (hb[i].btn == BTN_CIRCLE)
            back_label = hb[i].label;
        else
            extra[ne++] = i;
    }
    float m = bw * 0.025f, y = top0 + m * 1.5f;
    float ah = bw * 0.1f - m;
    for (int i = 0; i < ne; i++) {
        int row = i / 3, col = i % 3, in_row = ne - row * 3 > 3 ? 3 : ne - row * 3;
        float w = (bw - m * (in_row + 1)) / in_row;
        pad_button(bx + m + col * (w + m), y + row * (ah + m), w, ah, hb[extra[i]].label, hb[extra[i]].btn, false);
    }
    // the cross of arrows bottom left, OK (named for what it does) and BACK bottom right, where the thumbs are
    int rows = (ne + 2) / 3;
    float ph = below - (y + rows * (ah + m)) - m * 1.5f, top = below - ph - m;
    float c = fminf(ph / 3.1f, bw * 0.52f / 3), cx = bx + m + c * 1.5f, cy = top + ph / 2;
    static const int dirs[4] = {0, 1, 2, 3};
    static const uint32_t btns[4] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
    for (int k = 0; k < 4; k++) {
        float ox = dirs[k] == 2 ? -c : dirs[k] == 3 ? c : 0, oy = dirs[k] == 0 ? -c : dirs[k] == 1 ? c : 0;
        float x = cx + ox - c / 2, yy = cy + oy - c / 2;
        bool on = nav_held == btns[k];
        if (nu) {
            gfx_rect(x + 2, yy + 2, c - 4, c - 4, on ? RGBA(226, 190, 180, 255) : RGBA(58, 66, 86, 255));
            gfx_rect_grad(x + 3.5f, yy + 3.5f, c - 7, c - 7, on ? RGBA(178, 34, 30, 255) : RGBA(32, 37, 50, 255), on ? RGBA(104, 20, 22, 255) : RGBA(21, 25, 34, 255));
        } else {
            gfx_rect(x + 3, yy + 3, c - 6, c - 6, on ? RGBA(255, 150, 40, 235) : RGBA(52, 44, 38, 235));
            gfx_rect(x + 3, yy + 3, c - 6, 4, RGBA(255, 255, 255, on ? 120 : 40));
        }
        nav_arrow(cx + ox, cy + oy, c * 0.24f, dirs[k], nu ? RGBA(230, 233, 240, 255) : on ? RGBA(30, 20, 10, 255) : RGBA(240, 225, 200, 255));
        if (nav_n < 20) {
            nav[nav_n].x = x; nav[nav_n].y = yy; nav[nav_n].w = c; nav[nav_n].h = c; nav[nav_n++].btn = btns[k];
        }
    }
    if (!nu)
        gfx_rect(cx - c / 2 + 3, cy - c / 2 + 3, c - 6, c - 6, RGBA(40, 34, 30, 235));
    float rw = bw - (cx + c * 1.5f - bx) - m * 2.5f, rx = bx + bw - m - rw;
    pad_button(rx, top + ph * 0.38f, rw, ph * 0.62f, ok_label, BTN_CROSS, true);
    pad_button(rx, top, rw, ph * 0.32f, back_label, BTN_CIRCLE, false);
    gfx_below_end();
}

// what of the picture a menu held upright shows: its list's rows and a little round them, at least most of the
// picture's height worth across (the whole picture when there's no list, or it has a keyboard up)
static bool menu_alone;     // set by a screen for this frame: held upright, its list only (no panel under it)
static float menu_first;                // set by a screen for this frame: how far down its list goes (0: the whole of it)
static float menu_sec[4];               // set by a screen for this frame: held upright, what goes under the list: from x, to x, from y, to y (all 0: the rest of the picture)
static float menu_want0, menu_want1;    // set by a screen for this frame: held upright, this stretch across shown big
                                        // (as a list's rows would have it, without making it tappable)

static void menu_focus(bool snap)
{
    // held upright: the part with the list across the top (as big as the phone's width lets it be), the rest of the
    // screen (its panel: the song's details, the player's card) drawn again under it, and the pad at the bottom.
    // Nothing is cut off; a screen with no list, or a keyboard up, shows whole
    float x0 = 1e9f, x1 = -1e9f;
    bool keys = false;
    for (int i = 0; i < tap_item_count; i++) {
        if (tap_items[i].kind == TAP_KEY)
            keys = true;
        if (tap_items[i].kind != TAP_ROW && tap_items[i].kind != TAP_PICK)
            continue;
        x0 = fminf(x0, tap_items[i].x);
        x1 = fmaxf(x1, tap_items[i].x + tap_items[i].w);
    }
    bool wanted = menu_want1 > menu_want0;
    if (wanted) {
        x0 = menu_want0;
        x1 = menu_want1;
        menu_want0 = menu_want1 = 0;
    }
    float want_x = 0, want_w = SCREEN_W, sec_x = 0, sec_w = 0;
    if (keys && !wanted) {      // (a screen that says what to show big, with keys of its own to tap, has it shown)
        // a keyboard up: its keys as big as they'll go (the whole picture had them 30 pixels wide), the line typed
        // over them in the same stretch
        float k0 = 1e9f, k1 = -1e9f;
        for (int i = 0; i < tap_item_count; i++)
            if (tap_items[i].kind == TAP_KEY) {
                k0 = fminf(k0, tap_items[i].x);
                k1 = fmaxf(k1, tap_items[i].x + tap_items[i].w);
            }
        if (k1 > k0) {
            want_x = fmaxf(0, k0 - 14);
            want_w = fminf(SCREEN_W, k1 + 14) - want_x;
        }
    } else if (x1 > x0) {
        // just the list and a margin (an options page's wide rows shown as big as they'll go: the whole picture had
        // them at half size); a side too narrow to be worth a view of its own isn't shown under it
        float a0 = fmaxf(0, x0 - 12), a1 = fminf(SCREEN_W, x1 + 12);
        if (a1 - a0 < 470)
            a1 = fminf(SCREEN_W, a0 + 470);
        if (a1 - a0 < SCREEN_W * 0.92f) {
            want_x = a0;
            want_w = a1 - a0;
            if (SCREEN_W - a1 >= a0) {
                sec_x = a1;
                sec_w = SCREEN_W - a1;
            } else {
                sec_x = 0;
                sec_w = a0;
            }
            if (sec_w < 200)
                sec_x = sec_w = 0;
        }
    }
    float sec_y0 = 64, sec_y1 = 504;    // (without the title strip over it and the help bar's place under it: the pad has those)
    if (menu_sec[1] > menu_sec[0] && !(keys && !wanted)) {
        sec_x = menu_sec[0], sec_w = menu_sec[1] - menu_sec[0];
        sec_y0 = menu_sec[2], sec_y1 = menu_sec[3];
    }
    if (menu_alone)
        sec_x = sec_w = 0;
    const float first = menu_first > 0 && sec_w > 0 ? menu_first : 510;
    menu_alone = false;
    menu_first = 0;
    memset(menu_sec, 0, sizeof(menu_sec));
    int extra = 0;
    for (int i = 0; i < hb_n; i++)
        extra += hb[i].btn != BTN_CROSS && hb[i].btn != BTN_CIRCLE;
    static float fx = 0, fw = SCREEN_W, gx = 0, gw = 0;
    float k = snap ? 1 : 0.25f;
    fx += (want_x - fx) * k;
    fw += (want_w - fw) * k;
    gx += (sec_x - gx) * k;
    gw += (sec_w - gw) * k;
    plat_menu_focus(fx, fw);
    plat_menu_focus2(gx, gw, sec_y0, sec_y1, first, extra ? 0.1f * ((extra + 2) / 3) : 0);
    menu_seen_x = fx;
    menu_seen_w = fw;
}

static void menu_touch(void)
{
    static int id = -1;
    static float sx, sy, lx, ly, last_y, vel, fling, fling_acc;
    static double t0, last_t;
    static bool moved, two;
    static int land_screen = -1;    // the screen the finger landed on: lifted on another, it isn't a tap there
    static struct { float x, y, w, h; int kind, val; } taps[96];
    static int ntaps, q_moves;
    static bool q_cross, rows;
    bool playing = screen == S_PLAY;
    tapped_key = -1;
    list_scrolls_last = list_scrolls;
    list_scrolls = false;
    touch_scroll = 0;
    static float drag_y;            // the dragging finger's place last frame
    // a tap on a row: the steps to it, one a frame, then the pick
    if (q_moves && !playing) {
        uint32_t b = q_moves > 0 ? BTN_DOWN : BTN_UP;
        pressed |= b;
        repeat |= b;
        q_moves += q_moves > 0 ? -1 : 1;
        tap_count = tap_item_count = 0;
        return;
    }
    if (q_cross && !playing) {
        pressed |= BTN_CROSS;
        repeat |= BTN_CROSS;
        q_cross = false;
        tap_count = tap_item_count = 0;
        return;
    }
    q_moves = 0;
    q_cross = false;
    // the thumb pad under a menu held upright: pressed as the finger lands, the arrows repeating while it stays
    static int nav_id = -1;
    static double nav_next;
    if (!playing && nav_id < 0 && id < 0 && pad.ntouch > 0 && pad.touch_y[0] > SCREEN_H)
        for (int i = 0; i < nav_n; i++)
            if (pad.touch_x[0] >= nav[i].x && pad.touch_x[0] <= nav[i].x + nav[i].w &&
                pad.touch_y[0] - SCREEN_H >= nav[i].y && pad.touch_y[0] - SCREEN_H <= nav[i].y + nav[i].h) {
                nav_id = pad.touch_id[0];
                nav_held = nav[i].btn;
                pressed |= nav_held;
                repeat |= nav_held;
                if (cfg.haptics)
                    plat_haptic(0.25f, 10);     // a button felt as it's pressed
                nav_next = now_s + 0.38;
                touch_used = true;
                break;
            }
    if (nav_id >= 0) {
        bool still = false;
        for (int i = 0; i < pad.ntouch; i++)
            still |= pad.touch_id[i] == nav_id;
        if (!still || playing) {
            nav_id = -1;
            nav_held = 0;
        } else if ((nav_held & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)) && now_s >= nav_next) {
            pressed |= nav_held;
            repeat |= nav_held;
            nav_next = now_s + 0.085;
        }
        tap_count = tap_item_count = 0;
        return;
    }
    int at = -1;
    for (int i = 0; i < pad.ntouch; i++)
        if (pad.touch_id[i] == id)
            at = i;
    if (id < 0 && pad.ntouch > 0) {
        // a finger lands: what could be tapped, as it was drawn when it did
        id = pad.touch_id[0];
        land_screen = screen;
        at = 0;
        sx = lx = pad.touch_x[0];
        sy = ly = last_y = pad.touch_y[0];
        t0 = last_t = now_s;
        moved = two = false;
        vel = fling = 0;
        drag_y = pad.touch_y[0];
        touch_dragging = false;
        ntaps = tap_item_count < 96 ? tap_item_count : 96;
        rows = false;
        for (int i = 0; i < ntaps; i++) {
            taps[i].x = tap_items[i].x;
            taps[i].y = tap_items[i].y;
            taps[i].w = tap_items[i].w;
            taps[i].h = tap_items[i].h;
            taps[i].kind = tap_items[i].kind;
            taps[i].val = tap_items[i].val;
            rows |= taps[i].kind == TAP_ROW || taps[i].kind == TAP_PICK;
        }
        touch_used = true;
    }
    tap_count = tap_item_count = 0;     // what can be tapped is drawn again this frame
    // a step of the choice for as far as a row is tall: the choice keeps up with the finger
    float step = 46;
    for (int i = 0; i < ntaps; i++)
        if ((taps[i].kind == TAP_ROW || taps[i].kind == TAP_PICK) && taps[i].h > 20) {
            step = taps[i].h + 2;
            break;
        }
    const float wide = 80;
    if (id < 0) {
        // a flick going on by itself, slowing
        touch_dragging = false;
        const float fs = gap_s > 0.1 ? 0.1f : gap_s < 0 ? 0 : (float)gap_s;    // (by the clock: on a 120 Hz phone it ran double)
        if (fabsf(fling) > 40 && !playing && list_scrolls_last) {
            touch_scroll -= fling * fs;     // the list glides on, slowing
            fling *= powf(0.95f, fs * 60);
            return;
        }
        if (fabsf(fling) > 120 && !playing) {
            fling_acc += fling * fs;
            while (fling_acc <= -step) {
                pressed |= BTN_DOWN;
                repeat |= BTN_DOWN;
                fling_acc += step;
            }
            while (fling_acc >= step) {
                pressed |= BTN_UP;
                repeat |= BTN_UP;
                fling_acc -= step;
            }
            fling *= powf(0.93f, fs * 60);
        } else
            fling = 0;
        return;
    }
    if (pad.ntouch >= 2)
        two = true;
    if (at >= 0) {
        float x = pad.touch_x[at], y = pad.touch_y[at];
        if (fabsf(x - sx) > 14 || fabsf(y - sy) > 14)
            moved = true;
        double dt = now_s - last_t;
        if (dt > 0.001) {
            vel = vel * 0.6f + 0.4f * (float)((y - last_y) / dt);
            last_y = y;
            last_t = now_s;
        }
        if (!playing && moved && !two && list_scrolls_last && fabsf(y - sy) >= fabsf(x - sx)) {
            touch_scroll -= y - drag_y;     // the rows go with the finger
            drag_y = y;
            touch_dragging = true;
        } else if (!playing && moved && !two) {
            while (y - ly <= -step) {
                pressed |= BTN_DOWN;            // the list goes up under the finger: the choice goes down it
                repeat |= BTN_DOWN;
                ly -= step;
            }
            while (y - ly >= step) {
                pressed |= BTN_UP;
                repeat |= BTN_UP;
                ly += step;
            }
            if (!rows || fabsf(x - sx) > 2 * fabsf(y - sy)) {
                while (x - lx >= wide) {
                    pressed |= BTN_RIGHT;
                    repeat |= BTN_RIGHT;
                    lx += wide;
                }
                while (x - lx <= -wide) {
                    pressed |= BTN_LEFT;
                    repeat |= BTN_LEFT;
                    lx -= wide;
                }
            }
        }
        return;
    }
    // lifted
    id = -1;
    if (screen != land_screen)
        return;         // (a pause chip pressed in a song as it landed: its lift came as a tap on the pause menu, RESUME)
    if (moved) {
        if (rows && !playing && fabsf(vel) > (list_scrolls_last ? 250 : 700)) {
            fling = vel;                        // flicked: it carries on
            fling_acc = 0;
        }
        return;
    }
    if (now_s - t0 > 0.6)
        return;
    uint32_t b = 0;
    if (playing && game_touch_pads) {
        // the song's own buttons are the game's, each finger as it lands (game_touch_button_at): one lifting here
        // would press them a second time
    } else if (playing) {
        if ((sy < 84 || (game_vocal_part() && sy < 126)) && sx > SCREEN_W - 150)
            b = BTN_START;
        else if (sy < 84 && sx < 150)
            b = BTN_SELECT;
        else if (plat_below() > 0 && sy > SCREEN_H + plat_below() - 300 - 70 && sy < SCREEN_H + plat_below() - 300 &&
                 sx > SCREEN_W - PORTRAIT_CROP - 160)
            b = BTN_START;              // held upright: the chips over the pads
        else if (plat_below() > 0 && sy > SCREEN_H + plat_below() - 300 - 70 && sy < SCREEN_H + plat_below() - 300 &&
                 sx < PORTRAIT_CROP + 220)
            b = BTN_SELECT;
    } else if (two)
        b = BTN_CIRCLE;
    else if (!ntaps)
        b = BTN_CROSS;                          // nothing on the screen to tap: the screen itself (the title)
    else
        for (int i = 0; i < ntaps; i++)
            if (sx >= taps[i].x && sx <= taps[i].x + taps[i].w && sy >= taps[i].y && sy <= taps[i].y + taps[i].h) {
                if (taps[i].kind == TAP_BTN)
                    b = (uint32_t)taps[i].val;
                else if (taps[i].kind == TAP_KEY)
                    tapped_key = taps[i].val;
                else if (taps[i].kind == TAP_PICK && taps[i].val)
                    q_moves = taps[i].val;      // only chosen: its value stays as it was
                else if (taps[i].val) {
                    q_moves = taps[i].val;
                    q_cross = true;
                } else
                    b = BTN_CROSS;
                break;
            }
    if ((b || q_cross || tapped_key >= 0) && cfg.haptics && !playing)
        plat_haptic(0.25f, 10);
    pressed |= b;
    repeat |= b;
}

// a button's picture where a screen names one: the Vita's own, a keycap on a PC, nothing on a phone. Its width
static float btn_glyph(const char * name, float x, float y, float h)
{
    if (touch_only)
        return 0;
    if (kb_prompts()) {
        static const struct { const char * name; int action; } kk[] = {
            {"btn_cross", KM_CROSS}, {"btn_circle", KM_CIRCLE}, {"btn_square", KM_SQUARE}, {"btn_triangle", KM_TRIANGLE},
            {"btn_l", KM_L}, {"btn_r", KM_R}, {"btn_start", KM_START}, {"btn_select", KM_SELECT}};
        for (size_t m = 0; m < sizeof(kk) / sizeof(kk[0]); m++)
            if (!strcmp(name, kk[m].name))
                return ui_keycap(keymap_key_name(kk[m].action), x, y, h, 1);
    } else if (ps5_name(name, false))
        return ps5_pill(ps5_name(name, false), x, y, h, true);
    const Sprite * b = atlas_get(res.hud, name);
    float w = b->w * h / b->h;
    gfx_sprite(b, x, y, w, h, WHITE);
    return w;
}

// the new look (Options > Screen > Menu style): Stage Tour's clean layout with modern Guitar Hero's big titles
// (tour_flat: the Tour's screens, Stage Tour's flat look whatever the menus' - rogue.inc)
static bool ui_new(void)
{
    return cfg.ui_style == 2 || tour_flat;           // (0 and 1: Classic - the new look was turned down: "you messed up even more")
}

static void grad_across(float x, float y, float w, float h, uint32_t left, uint32_t right)
{
    const float q[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t c[4] = {left, right, right, left};
    gfx_tex(NULL);
    gfx_quad(q, uv, c);
}

// the new menus' sheet: dark glass over the stage, lit along its top edge; head: how tall its header is (0 none), a warm light on it from the left and
// a gold line under it running out to the right
static float sheet_k = 1;            // how solid the next ones are
static void stm_sheet(float x, float y, float w, float h, float head)
{
    gfx_rect_grad(x - 1, y - 1, 1, h + 2, RGBA(104, 116, 146, 255), RGBA(38, 44, 58, 255));
    gfx_rect_grad(x + w, y - 1, 1, h + 2, RGBA(104, 116, 146, 255), RGBA(38, 44, 58, 255));
    gfx_rect(x, y - 1, w, 1, RGBA(104, 116, 146, 255));
    gfx_rect(x, y + h, w, 1, RGBA(38, 44, 58, 255));
    gfx_rect_grad(x, y, w, h, RGBA(20, 25, 38, (int)(204 * sheet_k)), RGBA(9, 11, 18, (int)(228 * sheet_k)));
    gfx_rect(x, y, w, 1, RGBA(255, 255, 255, 26));
    if (head > 0) {
        grad_across(x, y + 1, w * 0.6f, head - 1, RGBA(150, 34, 26, 86), RGBA(150, 34, 26, 0));
        gfx_rect(x, y + head, w, 1, RGBA(46, 53, 69, 255));
        grad_across(x, y + head, w * 0.6f, 1, RGBA(255, 186, 64, 190), RGBA(255, 186, 64, 0));
    }
}

// a header's gold tick, a little light round it
static void stm_tick(float x, float y, float h)
{
    gfx_blend(BLEND_ADD);
    gfx_sprite(atlas_get(res.game, "glow"), x + 1.5f - h * 0.55f, y - h * 0.3f, h * 1.1f, h * 1.6f, RGBA(255, 150, 40, 70));
    gfx_blend(BLEND_ALPHA);
    gfx_rect(x, y, 3, h, STC_TICK);
}

static void banner(const char * text)
{
    // (held upright, at the left of what's on the screen: an options page's title was cut to "NS")
    float x = portrait_menu ? menu_seen_x : 0;
    if (ui_new()) {
        // a title over a fade, a blue bar before it, a hairline under the header across the screen
        // Stage Tour's header: a blue bar, the title in condensed capitals, a hairline under
        // the main menu's frame round the whole screen (its headers floated on the paisley, its boxes loose cards: not
        // the same game as the main menu and the song list): a hairline round a near-black navy panel, the header in it
        // - the gold tick, the title in condensed capitals - and a hairline under
        char up[96];
        upper(up, sizeof(up), text);
        if (!portrait_menu)
            stm_sheet(x + 12, 12, SCREEN_W - 24, SCREEN_H - 56, 68);
        else
            gfx_rect(x + 24, 80, SCREEN_W - 48, 1, RGBA(80, 92, 118, 255));
        stm_tick(x + 26, 32, 28);
        font_draw(res.display, up, x + 38, 25, 40, RGBA(245, 247, 255, 255), ALIGN_LEFT);
        return;
    }
    gfx_sprite(atlas_get(res.hud, "generic_title_bg"), x - 40, 4, 540, 90, WHITE);
    gfx_rect(x - 40, 92, 540, 3, RGBA(210, 40, 25, 255));       // Stage Dive's red rule under the banner
    font_draw_shadow(res.title, text, x + 30, 16, 52, RGBA(255, 224, 145, 255), ALIGN_LEFT);
}

// a round light: a disc of c fading to c2 at its edge, and a soft halo out to r_glow of glow (alpha 0: none)
static void lamp(float cx, float cy, float r, uint32_t c, uint32_t c2, float r_glow, uint32_t glow)
{
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const int n = 40;
    for (int i = 0; i < n; i++) {
        float a0 = i * 6.2831853f / n, a1 = (i + 1) * 6.2831853f / n;
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        const float q[4][3] = {{cx, cy, 0}, {cx + c0 * r, cy + s0 * r, 0}, {cx + c1 * r, cy + s1 * r, 0}, {cx + c1 * r, cy + s1 * r, 0}};
        const uint32_t cc[4] = {c, c2, c2, c2};
        gfx_quad(q, uv, cc);
        if (glow >> 24) {
            const float g[4][3] = {{cx + c0 * r, cy + s0 * r, 0}, {cx + c0 * r_glow, cy + s0 * r_glow, 0},
                                   {cx + c1 * r_glow, cy + s1 * r_glow, 0}, {cx + c1 * r, cy + s1 * r, 0}};
            uint32_t z = glow & 0x00ffffffu;
            const uint32_t gc[4] = {glow, z, z, glow};
            gfx_quad(g, uv, gc);
        }
    }
}

// a ring from r0 to r1 round (cx, cy), one colour
static void ring(float cx, float cy, float r0, float r1, uint32_t c)
{
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t cc[4] = {c, c, c, c};
    const int n = 48;
    for (int i = 0; i < n; i++) {
        float a0 = i * 6.2831853f / n, a1 = (i + 1) * 6.2831853f / n;
        const float q[4][3] = {{cx + cosf(a0) * r1, cy + sinf(a0) * r1, 0}, {cx + cosf(a1) * r1, cy + sinf(a1) * r1, 0},
                               {cx + cosf(a1) * r0, cy + sinf(a1) * r0, 0}, {cx + cosf(a0) * r0, cy + sinf(a0) * r0, 0}};
        gfx_quad(q, uv, cc);
    }
}

// a section's name in a panel, as the main menu's cards': the gold tick, the name in condensed capitals
static void section_head(const char * text, float x, float y)
{
    char up[64];
    upper(up, sizeof(up), text);
    gfx_rect(x, y + 3, 3, 14, STC_TICK);
    font_draw(res.display, up, x + 10, y, 19, RGBA(220, 224, 234, 255), ALIGN_LEFT);
}

// a song's best rank from its best accuracy (S+ needs the full combo as well), coloured like the results'
static void draw_rank(const Score * b, float x, float y, float size)
{
    int a = b->acc;
    if (!a)
        return;
    const char * rk = a >= 980 && b->fc ? "S+" : a >= 950 ? "S" : a >= 900 ? "A" : a >= 800 ? "B" : a >= 700 ? "C" : "D";
    uint32_t c = rk[0] == 'S' ? RGBA(255, 214, 70, 255) : rk[0] == 'A' ? RGBA(120, 230, 130, 255) : RGBA(210, 210, 220, 255);
    font_draw_shadow(TITLE_FONT, rk, x, y, size, c, ALIGN_LEFT);
}

static void draw_stars(int stars, float x, float y, float size)
{
    for (int i = 0; i < 5; i++) {
        const char * n = stars >= 6 ? "hud_star_gold" : i < stars ? "hud_star_on" : "hud_star_off";
        gfx_sprite(atlas_get(res.hud, n), x + i * size * 0.92f, y, size, size, WHITE);
    }
}

// what a chart has, four to the row, each with its difficulty as six bars; the y under it
static float draw_parts(const int8_t * tier, uint8_t guessed, float x, float y)
{
    float px = x;
    for (int p = 0; p < PART_COUNT; p++) {
        if (tier[p] < 0)
            continue;
        if (px > x + 3 * 76) {
            px = x;
            y += 27;
        }
        font_draw_fit(res.ui, part_name(p), px, y, 14, 72, RGBA(235, 235, 235, 255), ALIGN_LEFT);
        for (int d = 0; d < 6; d++)
            gfx_rect(px + d * 11, y + 17, 8, 5, d >= tier[p] ? RGBA(70, 70, 70, 255)
                     : guessed & (1 << p) ? RGBA(190, 150, 90, 255) : RGBA(255, 190, 60, 255));   // an estimate's paler
        px += 76;
    }
    return y + 27;
}

// a song's cover, or the game's logo where it has none
static void draw_cover(Tex * t, float x, float y, float size)
{
    if (t) {
        gfx_sprite(&(Sprite){t, 0, 0, 1, 1, t->w, t->h}, x, y, size, size, WHITE);
        return;
    }
    gfx_rect(x, y, size, size, RGBA(20, 20, 24, 255));
    if (res.logo)
        gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, x + size * 0.1f, y + size * 0.21f, size * 0.8f, size * 0.516f,
                   RGBA(255, 255, 255, 70));
}

// a panel of GHWT's stitched leather
// the menus' highlight on the chosen row: Stage Dive's bar, breathing, a soft glow sweeping along it
static void stm_sheen(float x, float y, float w, float h, float k)
{
    // (every few seconds, and never past the thing's own ends)
    const float p = (float)fmod(now_s, 3.6) / 0.9f, band = h * 1.4f, at = x - band + (w + 2 * band) * p * p * (3 - 2 * p);
    if (p >= 1 || cfg.light_fx)
        return;
    gfx_blend(BLEND_ADD);
    for (int e = 0; e < 2; e++) {
        const float a = e ? at : at - band, a2 = a < x ? x : a, b2 = a + band > x + w ? x + w : a + band;
        if (b2 <= a2)
            continue;
        const float ka = (a2 - a) / band, kb = (b2 - a) / band;
        grad_across(a2, y, b2 - a2, h, RGBA(255, 206, 160, (int)(62 * k * (e ? 1 - ka : ka))), RGBA(255, 206, 160, (int)(62 * k * (e ? 1 - kb : kb))));
    }
    gfx_blend(BLEND_ALPHA);
}

static void select_bar(float x, float y, float w, float h, uint32_t col)
{
    if (ui_new()) {
        // the main menu's chosen row on every list: Stage Dive's red going dark to its right, edged in light;
        // breathing a little
        int grey = (int)(col & 255);
        float b = (0.9f + 0.1f * sinf((float)now_s * 4)) * grey / 255.0f;
        gfx_tex(NULL);
        const float q[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}};
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        uint32_t l = RGBA((int)(156 * b), (int)(32 * b), (int)(28 * b), 250), r = RGBA(30, 18, 22, 250);
        const uint32_t cc[4] = {l, r, r, l};
        gfx_quad(q, uv, cc);
        stm_sheen(x, y, w, h, grey / 255.0f);
        uint32_t e = RGBA(255, 226, 190, (int)(255 * b));
        gfx_rect(x, y, w, 1, e), gfx_rect(x, y + h - 1, w, 1, e), gfx_rect(x, y, 1, h, e), gfx_rect(x + w - 1, y, 1, h, e);
        return;
    }
    // the main menu's mark for the choice, wherever there's a list: a wedge of stage light cut on the slant, hot at its
    // left, a bright line under it, breathing; a glint runs along it now and then. A grey col: chosen but not live
    int grey = (int)(col & 255);
    float b = (0.85f + 0.15f * sinf((float)now_s * 5)) * grey / 255.0f, cut = h * 0.7f;
    const float uvq[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const float pq[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w - cut, y + h, 0}, {x, y + h, 0}};
    uint32_t c0 = RGBA(255, 200, 60, (int)(225 * b)), c1 = RGBA(190, 25, 20, (int)(110 * b));
    const uint32_t cq[4] = {c0, c1, c1, c0};
    gfx_blend(BLEND_ADD);           // (a soft bloom round it, as the later games' highlights glow)
    gfx_sprite(atlas_get(res.game, "glow"), x - h * 0.6f, y - h * 0.9f, w * 0.75f + h * 1.2f, h * 2.8f, RGBA(255, 150, 50, (int)(60 * b)));
    gfx_blend(BLEND_ALPHA);
    gfx_tex(NULL);
    gfx_quad(pq, uvq, cq);
    gfx_rect(x, y + h - 3, w - cut, 3, RGBA(255, 235, 175, (int)(230 * b)));
    gfx_rect(x, y, 4, h, RGBA(255, 248, 220, (int)(245 * b)));
    float sweep = (float)fmod(now_s * 0.6, 1.6) - 0.3f;
    if (sweep > 0 && sweep < 1) {
        gfx_blend(BLEND_ADD);
        gfx_sprite(atlas_get(res.game, "glow"), x + w * sweep - h, y - h * 0.2f, h * 2, h * 1.4f, RGBA(255, 195, 90, 70));
        gfx_blend(BLEND_ALPHA);
    }
}

static void panel(float x, float y, float w, float h)
{
    if (ui_new()) {
        // a section of the frame (as Stage Tour's screens split theirs): a hairline round a shade lighter than the frame
        gfx_rect(x - 1, y - 1, w + 2, 1, RGBA(62, 71, 92, 255)), gfx_rect(x - 1, y + h, w + 2, 1, RGBA(36, 42, 56, 255));
        gfx_rect_grad(x - 1, y, 1, h, RGBA(62, 71, 92, 255), RGBA(36, 42, 56, 255));
        gfx_rect_grad(x + w, y, 1, h, RGBA(62, 71, 92, 255), RGBA(36, 42, 56, 255));
        gfx_rect_grad(x, y, w, h, RGBA(27, 32, 45, 226), RGBA(17, 20, 29, 238));
        gfx_rect(x, y, w, 1, RGBA(255, 255, 255, 18));
        return;
    }
    Tex * wt = wt_ui(WTUI_BOX);
    if (wt) {
        // World Tour's leather patch (from the player's disc): its glow reaching a little past the box, its stitched
        // edge kept whole at any size
        Sprite s = {wt, 0, 0, 1, 1, (float)wt->w, (float)wt->h};
        gfx_nine(&s, x - 14, y - 12, w + 28, h + 24, 70, 0.75f, WHITE);
        return;
    }
    // OG fallback: warm stitched leather, a dark inner recess, and a readable gold hem at the edge.
    gfx_rect(x - 10, y - 10, w + 20, h + 20, RGBA(36, 18, 10, 255));
    gfx_rect(x - 7, y - 7, w + 14, h + 14, RGBA(92, 48, 24, 255));
    gfx_rect(x - 4, y - 4, w + 8, h + 8, RGBA(148, 92, 44, 255));
    gfx_rect(x, y, w, h, RGBA(70, 38, 20, 255));
    gfx_rect(x + 7, y + 7, w - 14, h - 14, RGBA(82, 48, 27, 255));
    gfx_rect(x + 12, y + 12, w - 24, 2, RGBA(208, 160, 96, 150));
    gfx_rect(x + 12, y + h - 14, w - 24, 2, RGBA(208, 160, 96, 150));
    gfx_nine(atlas_get(res.hud, "list_bg"), x + 2, y + 2, w - 4, h - 4, 40, 0.32f, RGBA(255, 238, 212, 170));
}

// capitals, accented and Greek and Cyrillic letters too (the list's titles)
static void upper(char * out, size_t size, const char * in)
{
    if (lang_is_name(in) && *in != *AS_IS && size > 1)
        *out++ = *AS_IS, size--;        // (a song's name in capitals is one still)
    else if (*in != *AS_IS)
        in = tr(in);                    // (put into the player's language as it stands: there's no line for "SET 2 CLEARED")
    size_t k = 0;
    const unsigned char * p = (const unsigned char *)in;
    while (*p && k + 4 < size) {
        uint32_t c = *p++;
        if (c >= 0xE0 && p[0] && p[1]) {
            c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
            p += 2;
        } else if (c >= 0xC0 && p[0]) {
            c = ((c & 31) << 6) | (p[0] & 63);
            p++;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) ||
            (c >= 0x430 && c <= 0x44F))
            c -= 0x20;
        else if (c >= 0x450 && c <= 0x45F)
            c -= 0x50;
        else if (c == 0xFF)
            c = 0x178;
        else if (((c >= 0x100 && c <= 0x12F) || (c >= 0x132 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) && (c & 1))
            c--;
        else if (((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) && !(c & 1))
            c--;
        if (c < 0x80)
            out[k++] = (char)c;
        else if (c < 0x800) {
            out[k++] = (char)(0xC0 | c >> 6);
            out[k++] = (char)(0x80 | (c & 63));
        } else {
            out[k++] = (char)(0xE0 | c >> 12);
            out[k++] = (char)(0x80 | ((c >> 6) & 63));
            out[k++] = (char)(0x80 | (c & 63));
        }
    }
    out[k] = 0;
}

static void stop_preview(void)
{
    if (preview_for >= 0)
        audio_song_unload();
    preview_for = -1;
}

static void say(const char * text)
{
    snprintf(toast, sizeof(toast), "%s", text);
    toast_t = now_s;
}

// text in lines of max_w at most (up to max_lines), from y down; the height used
// what's good about it, but what's bad: each in the player's language, and a capital first where it's a sentence
static void two_said(char * o, size_t size, const char * good, const char * joint, const char * bad, bool sentence)
{
    snprintf(o, size, "%s%s%s", tr(good), bad[0] ? tr(joint) : "", bad[0] ? tr(bad) : "");
    if (!sentence)
        return;
    if ((unsigned char)o[0] == 0xC3 && (unsigned char)o[1] >= 0xA0)
        o[1] = (char)((unsigned char)o[1] - 32);
    else
        o[0] = (char)toupper((unsigned char)o[0]);
}

// how many lines draw_wrapped makes of it
static int wrapped_lines(const char * p, float size, float max_w)
{
    char line[256];
    int lines = 0;
    lang_hold(true);
    while (*p) {
        size_t best = 0, n = 0;
        for (;;) {
            size_t k = n;
            while (p[k] == ' ')
                k++;
            while (p[k] && p[k] != ' ')
                k++;
            if (k >= sizeof(line))
                break;
            memcpy(line, p, k);
            line[k] = 0;
            if (best && font_width(res.ui, line, size) > max_w)
                break;
            best = n = k;
            if (!p[k])
                break;
        }
        for (p += best; *p == ' '; p++)
            ;
        lines++;
    }
    lang_hold(false);
    return lines;
}

static float draw_wrapped(const char * text, float x, float y, float size, float max_w, int max_lines, uint32_t color)
{
    char line[256];
    int lines = 0;
    const char * in = text;
    text = tr(text);
    if (text != in)                     // (longer in another language: smaller, till it's all there)
        for (int i = 0; i < 6 && wrapped_lines(text, size, max_w) > max_lines; i++)
            size *= 0.955f;
    lang_hold(true);                    // (its lines are pieces of it)
    const char * p = text;
    while (*p && lines < max_lines) {
        // as many words as fit
        const char * start = p;
        size_t best = 0, n = 0;
        for (;;) {
            size_t k = n;
            while (p[k] == ' ')
                k++;
            while (p[k] && p[k] != ' ')
                k++;
            if (k >= sizeof(line))
                break;
            memcpy(line, p, k);
            line[k] = 0;
            if (best && font_width(res.ui, line, size) > max_w)
                break;
            best = k;
            n = k;
            if (!p[k])
                break;
        }
        memcpy(line, p, best);
        line[best] = 0;
        p += best;
        while (*p == ' ')
            p++;
        // the last line takes the rest, cut short with "..."
        font_draw_fit(res.ui, lines == max_lines - 1 && *p ? start : line, x, y + lines * size * 1.15f, size, max_w,
                      color, ALIGN_LEFT);
        lines++;
    }
    lang_hold(false);
    return lines * size * 1.15f;
}

static void draw_toast(void)
{
    double age = now_s - toast_t;
    if (age > 4 || !toast[0])
        return;
    const float a = age < 3.5 ? 1 : (float)((4 - age) / 0.5), size = ui_new() ? 16 : 24, pad = ui_new() ? 36 : 40;
    // (on a phone held upright only a stretch of the picture is on the screen: in that, on two lines if it has to be. Half of a long one was past the edge)
    const float right = portrait_menu ? menu_seen_x + menu_seen_w - 8 : SCREEN_W - (ui_new() ? 84 : 16), room = (portrait_menu ? menu_seen_w - 16 : right - 16) - pad, full = font_width(res.ui, toast, size);
    const bool two = full > room;
    const float in = two ? room : full, w = in + pad, more = two ? size * 1.15f : 0;
    if (ui_new()) {
        // the new style's notice: a slate card with a hairline and the gold tick, sliding in at the top right under the
        // clock (not the old style's black bar over the header)
        float k = age < 0.25 ? (float)(age / 0.25) : 1, x = right - w + (1 - k) * 40;
        gfx_rect(x - 1, 4, w + 2, 26 + more, fade_alpha(RGBA(70, 78, 96, 255), a * k));
        gfx_rect(x, 5, w, 24 + more, fade_alpha(RGBA(20, 23, 31, 250), a * k));
        gfx_rect(x + 9, 10, 3, 14 + more, fade_alpha(STC_TICK, a * k));
        const uint32_t c = fade_alpha(RGBA(240, 236, 226, 255), a * k);
        if (two)
            draw_wrapped(toast, x + 20, 8, size, in + 4, 2, c);
        else
            font_draw(res.ui, toast, x + 20, 8, size, c, ALIGN_LEFT);
        return;
    }
    gfx_rect(right - w, 58, w, 38 + more, fade_alpha(RGBA(0, 0, 0, 210), a));
    gfx_rect(right - w, 58, 4, 38 + more, fade_alpha(RGBA(215, 40, 25, 235), a));
    const uint32_t c = fade_alpha(RGBA(255, 218, 135, 255), a);
    if (two)
        draw_wrapped(toast, right - w + 20, 64, size, in + 4, 2, c);
    else
        font_draw(res.ui, toast, right - 20, 64, size, c, ALIGN_RIGHT);
}

// ------------------------------------------------------------------------------------------------------ the title

static int players_row;
// the main menu's ARCADE: the song list and GET READY are Arcade's (the whole band on one chart), till the main menu
static bool arcade_mode;
static bool arcade_once;             // Arcade for one song from GET READY's "Play in Arcade": off again back on the list
// FACE-OFF: two players take turns on the same chart. 1: the first is playing; 2: handing over; 3: the second is
// playing; 4: the verdict
static int faceoff, faceoff_p[2], faceoff_part, faceoff_diff, faceoff_pick;
static Result faceoff_r[2];
static int pause_options_at = 2;   // OPTIONS' row in the pause menu (it moves when PRACTICE THIS PART shows)
static bool players_from_title;    // the picker came up at start: back goes to the title

// how they're shown where they're being dressed: up on a round stage of their own under three spots, and the part that's being changed close (up: how high on them the lens looks)
// follow: what of theirs is kept in the middle (0 the head, 1 the chest, 2 the hips, 5 their guitar; -1 where they stand), and quickly the lens goes there (0..1)
// bare: no stage of their own under them, the title's behind them, `ink` the light on their edges
typedef struct { float up, ink[3]; int follow; float quick; bool bare; } RockerShow;
static void menu_rocker_shown(int r, const char * name, int look, float cx, float cy, float ppm, float turn, float yaw0, const RockerShow * show);
static const char * lobby_who(int r);

#define TITLE_YAW -1.75f              // (three quarters round to us, the whole of the guitar seen)
// the crowd's hands along the title's foot, two rows of them dark against the stage, up and down as they'd be to a song: down to `foot`
static void title_hands(float x0, float x1, float foot)
{
    if (!res.hands || cfg.no_crowd)
        return;
    const double beat = now_s * 100 / 60;
    gfx_tex(res.hands);
    for (int row = 0; row < 3; row++) {
        // (the farther ones smaller, paler with the light on the stage, the nearest nearly black)
        const float up = fabsf(sinf(3.14159265f * ((float)beat + row * 0.35f))) * 6, w = 560 + row * 110, h = 62 + row * 14, top = foot - h * 0.95f - up - 20 + row * 14;
        const float v0 = (((int)floor(beat * 0.5) + row) & 3) * 0.25f + 0.01f, v1 = v0 + 0.23f, k = 1 - row * 0.36f;
        for (float x = x0 - 60 - row * 170 + sinf((float)now_s * (0.4f + row * 0.1f)) * 8; x < x1; x += w) {
            const float uv[4][2] = {{0, v0}, {1, v0}, {1, v1}, {0, v1}}, p[4][3] = {{x, top, 0}, {x + w, top, 0}, {x + w, top + h + 24, 0}, {x, top + h + 24, 0}};
            const float a = fminf(1, fmaxf(0, x / SCREEN_W)), b = fminf(1, fmaxf(0, (x + w) / SCREEN_W));       // (pinker by the sign, bluer away from it)
            const uint32_t left = RGBA((int)((78 - 44 * a) * k) + 6, (int)((20 + 14 * a) * k) + 3, (int)((104 + 6 * a) * k) + 12, 255), right = RGBA((int)((78 - 44 * b) * k) + 6, (int)((20 + 14 * b) * k) + 3, (int)((104 + 6 * b) * k) + 12, 255), c[4] = {left, right, right, left};
            gfx_quad(p, uv, c);
        }
    }
}

static void title_screen(void)
{
    if (pressed & (BTN_CROSS | BTN_START)) {
        ui_sound(SND_UI_SELECT);
        // more than one player: who's playing, first
        if (player_count() > 1) {
            players_row = player_current();
            players_from_title = true;
            go(S_PLAYERS);
        } else
            go(S_MAIN);
    }
#ifdef __EMSCRIPTEN__
    // The browser doesn't always hand the canvas the first key press: don't leave anybody staring at the title art.
    if (now_s - screen_t > 2.5)
        go(S_MAIN);
#endif
    gfx_begin(0, 0, 0);
    gfx_2d();
#ifdef __EMSCRIPTEN__
    game_draw_title_band();         // the Stage Dive band standing on the title screen
#endif
    float a = 0.8f + 0.2f * sinf((float)now_s * 4);   // breathes, never fades out
    // the stage, whoever's the guitarist playing on it by the sign's light, the crowd's hands along its foot
    const char * go_on = touch_only ? "TAP TO ROCK" : kb_prompts() ? "PRESS ENTER TO ROCK" : "PRESS X TO ROCK";
#if defined(__vita__)
    const char * who = NULL;            // (the Vita's memory is tight at the start: the sign over the stage, no 3D rocker on the title)
#else
    const char * who = now_s - screen_t > 0.35 && !cfg.no_band ? lobby_who(2) : NULL;       // (the picture first: a slow card takes a moment over them)
#endif
    const RockerShow by_sign = {.ink = {0.30f, 0.62f, 1.0f}, .follow = -1, .bare = true};
    if (ui_new() && !(touch_only && plat_menu_band(&(float){0}, &(float){0}) > 0)) {
        res_title_ground();
        if (who) {
            menu_rocker_shown(2, who, band_look(2), 716, 226, 226, 0.26f, TITLE_YAW, &by_sign);
            gfx_2d();
        }
        title_hands(-gfx_over_x(), SCREEN_W + gfx_over_x(), 404);
        res_title_sign(56, 44, 470, true);
        res_title_foot(0.6f + 0.4f * (0.5f + 0.5f * sinf((float)now_s * 3)), go_on);
        gfx_end();
        return;
    }
    float tall = 0;
    if (touch_only)
        menu_upright_foot(&tall);
    if (tall > 0 && res.logo && gfx_window_begin()) {
        // held upright: the ground over the whole screen, the sign as wide as it, them under it, the words along the foot
        menu_ground_tall(RGBA(150, 130, 200, 255), NULL);
        gfx_window_end();
        menu_alone = true;
        menu_want0 = 257, menu_want1 = 703;
        tap_item(257, 20, 446, 500, 0);
        const float w = 410, h = w * 330 / 512, y = 26, feet = tall - 66, ppm = fminf(250, (feet - y - h * 0.94f) / 1.90f);
        gfx_2d_tall(menu_below());
        if (who && ppm > 90) {
            menu_rocker_shown(2, who, band_look(2), 480, feet - 1.02f * ppm, ppm, 0.26f, TITLE_YAW, &by_sign);
            gfx_2d_tall(menu_below());
        }
        res_title_sign(480 - w / 2, y, w, true);
        font_draw_shadow(ui_new() ? res.display : res.title, "TAP TO ROCK", 480, tall - 56, ui_new() ? 44 : 38, fade_alpha(ui_new() ? WHITE : RGBA(255, 220, 120, 255), a), ALIGN_CENTER);
        gfx_2d();
        gfx_end();
        return;
    }
    gfx_over(true, true);
    gfx_2d();
    // a phone held upright: the logo's half of the picture, as big as the width lets it be, the words under the logo
    float bx, bw;
    bool upright = touch_only && plat_menu_band(&bx, &bw) > 0;
    res_title_art();
    if (!upright && who) {              // (Classic's own title: the same guitarist, as tall as the picture lets them be)
        menu_rocker_shown(2, who, band_look(2), 716, 250, 262, 0.26f, TITLE_YAW, &by_sign);
        gfx_2d();
    }
    title_hands(-gfx_over_x(), SCREEN_W + gfx_over_x(), SCREEN_H + gfx_over_y() - 20);
    gfx_rect_grad(-gfx_over_x(), 420, SCREEN_W + 2 * gfx_over_x(), SCREEN_H + gfx_over_y() - 420, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 210));
    if (upright) {
        tap_item(20, 20, 490, 500, 0);
        menu_alone = true;
    }
    const float size = upright ? 40 : 46, wide = font_width(TITLE_FONT, go_on, size), room = 452;       // (longer in some languages: off the picture's side)
    font_draw_shadow(TITLE_FONT, go_on, upright ? 255 : SCREEN_W * 0.74f, upright ? 498 : 452, wide > room ? size * room / wide : size,
                     fade_alpha(RGBA(255, 220, 120, 255), a), ALIGN_CENTER);
    gfx_end();
}

// ----------------------------------------------------------------------------------------------------- main menu

static bool run_online, run_ready;
static void rogue_enter(void);
static void mt_choose(Song *song);
static void mt_snapshot(void);
#ifndef __vita__
static void mt_check_plan(void);
#endif

// a new build on GitHub: one press and it's in, or it asks again next time
static void update_screen(void)
{
    UpState st = update_state();
    char t[200];
    if (st == UP_READY)
        update_install();
#ifdef GHV_PS5
    if (st == UP_DONE && (pressed & (BTN_CROSS | BTN_CIRCLE))) {
        // (the new one starts when the title's opened again: it's closed as Quit does)
        band3d_quit();
        audio_quit();
        disc_songs_stop();
        plat_quit();
        fflush(NULL);
        _Exit(0);
    }
#endif
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        if (st == UP_DOWNLOADING) {
            update_cancel();
            return;
        }
        if (st != UP_UNPACKING) {
            go(S_MAIN);
            return;
        }
    }
    if ((pressed & BTN_CROSS) && (st == UP_AVAILABLE || st == UP_FAILED)) {
        ui_sound(SND_UI_SELECT);
        update_get();
    }
    plat_keep_awake();
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(255, 235, 215, 255));
    panel(180, 150, 600, 230);
    gfx_rect(180, 150, 600, 4, RGBA(215, 40, 25, 255));
    menu_want0 = 180, menu_want1 = 780, menu_alone = true;          // (held upright: the panel across the screen)
    font_draw_shadow(TITLE_FONT, "NEW BUILD AVAILABLE", SCREEN_W / 2, 170, 40, RGBA(255, 224, 145, 255), ALIGN_CENTER);
    snprintf(t, sizeof(t), "Stage Dive build %d", update_version());
    font_draw_shadow(res.ui, t, SCREEN_W / 2, 232, 24, RGBA(245, 225, 190, 255), ALIGN_CENTER);
    int64_t done, total;
    update_progress(&done, &total);
    t[0] = 0;
#ifdef __PROSPERO__
    if (st == UP_AVAILABLE)
        snprintf(t, sizeof(t), "%s", tr("Install from your PC after closing the game"));
    else if (st == UP_UNPACKING)
        snprintf(t, sizeof(t), "%s", tr("Contacting your PC..."));
    else if (st == UP_DONE)
        snprintf(t, sizeof(t), "%s", tr("Close now. Wait for the PC notification to reopen."));
#else
    if (st == UP_AVAILABLE)
        snprintf(t, sizeof(t), "%.1f MB to download", update_size() / 1048576.0);
    else if (st == UP_DOWNLOADING)
        snprintf(t, sizeof(t), "Downloading %.1f of %.1f MB", done / 1048576.0, total / 1048576.0);
    else if (st == UP_UNPACKING)
        snprintf(t, sizeof(t), "Unpacking and checking every file");
    else if (st == UP_READY)
        snprintf(t, sizeof(t), "Ready: it restarts to finish");
    else if (st == UP_DONE)
        snprintf(t, sizeof(t), "It's in. Close the game and open it again");
#endif
    else if (st == UP_FAILED)
        snprintf(t, sizeof(t), "%s", update_error());
    font_draw_fit(res.ui, t, SCREEN_W / 2, 270, 24, 560, st == UP_FAILED ? RGBA(255, 130, 110, 255) : RGBA(255, 218, 135, 255),
                  ALIGN_CENTER);
    if (st == UP_DOWNLOADING && total > 0) {
        gfx_rect(220, 316, 520, 18, RGBA(0, 0, 0, 190));
        gfx_rect(220, 316, 520, 2, RGBA(215, 40, 25, 255));
        gfx_rect(222, 318, 516.0f * (float)done / (float)total, 14, RGBA(255, 200, 60, 255));
    }
#ifdef __PROSPERO__
    static const char * help[] = {"btn_cross", "Update now", "btn_circle", "Not now"};
#else
    static const char * help[] = {"btn_cross", "Download now", "btn_circle", "Not now"};
#endif
    static const char * help_wait[] = {"btn_circle", "Stop update"}, * help_done[] = {"btn_cross", "Close the game"};
    if (st == UP_DOWNLOADING)
        help_bar(help_wait, 2);
    else if (st == UP_DONE)
        help_bar(help_done, 2);
    else if (st != UP_UNPACKING)
        help_bar(help, 4);
    gfx_end();
}

// a song of yours plays low under the menus, from its chorus, the way the game has its own tracks there
static bool menu_tune;
static double menu_tune_end;
static void menu_music(void)
{
    if (preview_for >= 0 || !songs_count() || cfg.no_menu_music || shrink_running)
        return;
    if (menu_tune && audio_song_time() < menu_tune_end)
        return;
    if (menu_tune)
        audio_song_unload();
    const Song * s = songs_get(rand() % songs_count());
    const char * stems[MAX_STEMS];
    for (int i = 0; i < s->stem_count; i++)
        stems[i] = s->stems[i];
    audio_preview(s->folder, stems, s->stem_count, s->preview_ms / 1000.0, 0.35f, 2.0f);
    menu_tune_end = s->preview_ms / 1000.0 + 55;
    menu_tune = true;
}

static void menu_music_stop(void)
{
    if (menu_tune)
        audio_song_unload();
    menu_tune = false;
}

// a chart's medal from its best: 0 none, 1 bronze (4 stars), 2 silver (95% of the notes), 3 gold (full combo)
enum { MEDAL_NONE, MEDAL_BRONZE, MEDAL_SILVER, MEDAL_GOLD };
static const char * const medal_names[] = {"", "BRONZE", "SILVER", "GOLD"};
static const uint32_t medal_cols[] = {0, RGBA(205, 127, 50, 255), RGBA(200, 205, 215, 255), RGBA(255, 205, 60, 255)};

static int medal_of(const Score * b)
{
    return b->fc ? MEDAL_GOLD : b->percent >= 95 ? MEDAL_SILVER : b->stars >= 4 ? MEDAL_BRONZE : MEDAL_NONE;
}

static void draw_medal(int m, float x, float y, float r)
{
    if (!m)
        return;
    gfx_rect(x - r, y - r, 2 * r, 2 * r, RGBA(0, 0, 0, 160));
    gfx_rect(x - r + 2, y - r + 2, 2 * r - 4, 2 * r - 4, medal_cols[m]);
    char c[2] = {medal_names[m][0], 0};
    font_draw(res.ui, c, x, y - r * 0.8f, r * 1.5f, RGBA(40, 30, 20, 255), ALIGN_CENTER);
}

// a full combo on some part at some difficulty
static bool song_has_gold(const Song * s)
{
    for (int p = 0; p < PART_COUNT; p++)
        for (int d = 0; d < DIFF_COUNT; d++)
            if (s->best[p][d].fc)
                return true;
    return false;
}

// all the medals won, over every song: {bronze, silver, gold}
static void medal_totals(int out[4])
{
    memset(out, 0, 4 * sizeof(int));
    for (int i = 0; i < songs_count(); i++) {
        const Song * s = songs_get(i);
        for (int p = 0; p < PART_COUNT; p++)
            for (int d = 0; d < DIFF_COUNT; d++)
                out[medal_of(&s->best[p][d])]++;
    }
}

// ---------------------------------------------------------------------------------------------------- daily song
// One song a day from the library, the same all day whatever the sort; finishing it on any part keeps a streak going.
// daily.txt: "<day> <streak> <best streak>", the day the last one was finished.

static void open_select(const Song * s);
static void draw_player_face(int i, float x, float top, float w, bool lit);
static void faceoff_screen(void);
static Tex * thumb_get(const Song * s);
static int thumb_loads;             // covers read this frame (thumb_get reads one)
static void gigdone_screen(void);
static void player_switch(int i);
static const char * player_title_text(void);

// the time and the battery, top right: a long session on the Vita shouldn't end in a flat battery mid-song
static void status_corner(void)
{
    struct tm now;
    plat_local_time(&now);
    char t[16];
    float x = SCREEN_W - 16;
    bool charging = false;
    int pct = plat_battery(&charging);
    if (pct >= 0) {
        // a battery: its outline, its nub, and how full it is in green, amber or red
        const float bw = 28, bh = 13, by = 13;
        uint32_t fill = charging ? RGBA(120, 200, 255, 255) : pct > 50 ? RGBA(110, 220, 110, 255)
                        : pct > 20 ? RGBA(240, 190, 60, 255) : RGBA(235, 70, 50, 255);
        x -= 3;
        gfx_rect(x, by + 4, 3, bh - 8, RGBA(220, 215, 205, 230));
        x -= bw;
        gfx_rect(x, by, bw, bh, RGBA(220, 215, 205, 230));
        gfx_rect(x + 2, by + 2, bw - 4, bh - 4, RGBA(10, 8, 14, 255));
        gfx_rect(x + 3, by + 3, (bw - 6) * (pct > 100 ? 100 : pct) / 100.0f, bh - 6, fill);
        snprintf(t, sizeof(t), charging ? "%d%%+" : "%d%%", pct);
        x -= 6;
        font_draw_shadow(res.ui, t, x, 8, 18, pct > 20 || charging ? RGBA(225, 220, 210, 255) : RGBA(255, 120, 100, 255),
                         ALIGN_RIGHT);
        x -= font_width(res.ui, t, 18) + 16;
    }
    snprintf(t, sizeof(t), "%d:%02d", now.tm_hour, now.tm_min);
    font_draw_shadow(res.ui, t, x, 8, 18, RGBA(225, 220, 210, 255), ALIGN_RIGHT);
}

// days since 1970 by the local calendar, so the song changes at the player's midnight
static long local_day(void)
{
    struct tm local;
    plat_local_time(&local);
    if (local.tm_year < 70)
        return (long)(time(NULL) / 86400);
    const struct tm * tm = &local;
    int y = tm->tm_year + 1900, m = tm->tm_mon + 1, d = tm->tm_mday;
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static struct {
    long done_day;          // the day the daily song was last finished
    int streak, best;
    bool loaded;
} daily;

static void daily_load(void)
{
    if (daily.loaded)
        return;
    daily.loaded = true;
    char path[400];
    snprintf(path, sizeof(path), "%sdaily.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%ld %d %d", &daily.done_day, &daily.streak, &daily.best) != 3)
            daily.done_day = daily.streak = daily.best = 0;
        fclose(f);
    }
}

// the streak as it stands today: one missed day and it's gone
static int daily_streak(void)
{
    daily_load();
    return daily.done_day >= local_day() - 1 ? daily.streak : 0;
}

static bool daily_done_today(void)
{
    daily_load();
    return daily.done_day == local_day();
}

// today's song: the one whose name hashes lowest with today's date
static int daily_pick(void)
{
    long day = local_day();
    int pick = -1;
    uint32_t low = 0xffffffffu;
    for (int i = 0; i < songs_count(); i++) {
        const Song * s = songs_get(i);
        const char * name = strrchr(s->folder, '/');
        name = name ? name + 1 : s->folder;
        uint32_t h = 2166136261u ^ (uint32_t)day;
        for (const char * c = name; *c; c++)
            h = (h ^ (uint8_t)*c) * 16777619u;
        h ^= h >> 15;
        h *= 0x2c1b3c6du;
        h ^= h >> 12;
        if (pick < 0 || h < low)
            low = h, pick = i;
    }
    return pick;
}

static bool daily_is(const Song * s)
{
    int k = daily_pick();
    return s && k >= 0 && songs_get(k) == s;
}

// a finished play of today's song: true when it made today count
static bool daily_finished(const Song * s)
{
    if (!daily_is(s) || daily_done_today())
        return false;
    long day = local_day();
    daily.streak = daily.done_day == day - 1 ? daily.streak + 1 : 1;
    daily.best = daily.streak > daily.best ? daily.streak : daily.best;
    daily.done_day = day;
    char path[400];
    snprintf(path, sizeof(path), "%sdaily.txt", player_dir());
    FILE * f = fopen(path, "w");
    if (f) {
        fprintf(f, "%ld %d %d\n", daily.done_day, daily.streak, daily.best);
        fclose(f);
    }
    return true;
}

// one of the band on a menu screen as they'll be on the stage: playing Stage Dive's loop, turning a little, a pool of
// light and their shadow under them. cx, cy: where a point 1.02 m up them lands; ppm: pixels a metre (the drummer and
// kit a little smaller); turn: how far they swing round (radians)
#ifndef __vita__
static int menu_rocker_on = -1;     // tests (models_test): the picture centred on this anchor of theirs
#endif

static void rocker_stage(float cx, float feet, float ppm, const float ink[3])
{
    // (what's behind them: the light on the back wall, the spots' three cones coming down on them, each swinging a little)
    const Sprite * glow = atlas_get(res.game, "glow");
    const float t = (float)now_s, top = -gfx_over_y() - 20;
    #define INK(k, a) RGBA((int)(255 * fminf(1, ink[0] * (k))), (int)(255 * fminf(1, ink[1] * (k))), (int)(255 * fminf(1, ink[2] * (k))), (int)(255 * (a)))
    gfx_blend(BLEND_ADD);
    gfx_sprite(glow, cx - 330, 262 - 330, 660, 660, INK(1, 0.42f));
    gfx_sprite(glow, cx - 190, 230 - 210, 380, 420, INK(1.3f, 0.30f));
    gfx_tex(NULL);
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < 3; i++) {
        const float from = cx + (i - 1) * 210, to = cx + (i - 1) * 26 + sinf(t * (0.5f + 0.13f * i) + i * 2.1f) * 34, wide = 78 + 10 * i, a = (i == 1 ? 0.20f : 0.26f) * (0.88f + 0.12f * sinf(t * 1.3f + i));
        const uint32_t c0 = i == 1 ? RGBA(255, 244, 224, (int)(255 * a)) : INK(1.15f, a), none = c0 & 0xffffffu;
        // (soft at both its sides: two halves, bright along the middle)
        const float l[4][3] = {{from - 10, top, 0}, {from, top, 0}, {to, feet, 0}, {to - wide, feet, 0}}, q[4][3] = {{from, top, 0}, {from + 10, top, 0}, {to + wide, feet, 0}, {to, feet, 0}};
        const uint32_t low = (c0 & 0xffffffu) | (uint32_t)((c0 >> 24) * 0.45f) << 24, cl[4] = {none, c0, low, none}, cq[4] = {c0, none, none, low};
        gfx_quad(l, uv, cl);
        gfx_quad(q, uv, cq);
    }
    (void)ppm;
    gfx_blend(BLEND_ALPHA);
    #undef INK
}

static void menu_rocker_shown(int r, const char * name, int look, float cx, float cy, float ppm, float turn, float yaw0, const RockerShow * show);
static void menu_rocker(int r, const char * name, int look, float cx, float cy, float ppm, float turn, float yaw0)
{
    menu_rocker_shown(r, name, look, cx, cy, ppm, turn, yaw0, NULL);
}

static void menu_rocker_shown(int r, const char * name, int look, float cx, float cy, float ppm, float turn, float yaw0, const RockerShow * show)
{
    Band3D * model = name ? res_menu_band3d(r, name, look) : NULL;     // (the menus' own: never the song's band's)
    if (!model)
        return;
    {
        double beats = now_s * 100 / 60;
        float phase = (float)(fmod(beats, 4) / 4), t = (float)now_s;
        Band3DDraw d = {0};
        d.hands.ga = -1;
        if (r >= 2) {
            // (strumming as in a song: down on the beat and up between, the pick on the strings. The clip's own arm went from pose to pose three times a beat a hand's breadth out in front of them: on
            // the women, whom it wasn't made for, it hung in the air)
            const int st = (int)(phase * 16) % 16;
            const float s_ = sinf((float)fmod(beats, 1) * 6.2831853f), stroke = s_ * (1.3f - 0.3f * s_ * s_);
            d.fa = st * 3 + 1, d.fb = ((st + 1) % 16) * 3 + 1;
            d.wb = (float)fmod(phase * 16, 1);
            d.fa2 = d.fa + 1, d.fb2 = d.fb + 1, d.w2 = 0.65f + 0.35f * stroke;
            d.spline = true;
            d.fp = ((st + 15) % 16) * 3 + 1, d.fn = ((st + 2) % 16) * 3 + 1, d.fp2 = d.fp + 1, d.fn2 = d.fn + 1;
            d.stroke = fabsf(stroke) < 0.01f ? 0.01f : stroke, d.swing = 0.066f;
            if (band3d_has_hands(model)) {
                d.hands.ga = st;
                d.hands.gb = (st + 1) % 16;
                d.hands.fret = 0.12f + 0.1f * sinf(t * 0.9f);      // (by the nut, where the hand's poses hold: further down the neck it cut through it)
                d.hands.ca = 0;
                d.hands.cb = 2;
                d.hands.wc = 0.5f + 0.5f * sinf(t * 1.7f);
            }
        } else if (r == 1) {
            d.fa = (int)(phase * 32) % 32;
            d.fb = (d.fa + 1) % 32;
            d.wb = (float)fmod(phase * 32, 1);
        } else {
            float p = (float)fmod(beats / 2, 1) * 8;
            d.fa = 48 + (int)p % 8;
            d.fb = 48 + ((int)p + 1) % 8;
            d.wb = p - (float)(int)p;
        }
        d.pos[1] = r ? -1.02f : -0.75f;
        d.yaw = yaw0 + sinf(t * 0.45f) * turn;
        d.cam_pitch = 0.07f;
        d.cam_dist = 6;
        d.cx = cx;
        d.cy = cy;
        d.ppm = r ? ppm : ppm * 0.714f;
        d.key[0] = -0.5f;
        d.key[1] = 0.6f;
        d.key[2] = 0.65f;
        d.fill = 0.36f;
        d.spec = 0.35f;         // (the menu's rocker: a shine, a shadow side, as World Tour's menus show them)
        for (int c = 0; c < 3; c++) {
            d.top[c] = 1.12f;
            d.bot[c] = 0.88f;
        }
        d.tint = WHITE;
        d.rim[0] = 1.0f;
        d.rim[1] = 0.62f;
        d.rim[2] = 0.25f;
        d.rim_k = 0.5f;
        if (show && show->bare) {
            // by the sign's light: its pink from the left and over them, its blue from below and round their edges
            static const float over[3] = {1.62f, 0.74f, 1.20f}, under[3] = {0.34f, 0.62f, 1.40f};
            for (int c = 0; c < 3; c++)
                d.top[c] = over[c], d.bot[c] = under[c], d.rim[c] = show->ink[c];
            d.key[0] = -0.66f, d.key[1] = 0.46f, d.key[2] = 0.60f;
            d.fill = 0.34f, d.spec = 0.85f, d.rim_k = 2.6f;
        } else if (show) {
            // under their own spots: the key warm and strong from the front, both edges lit from behind in the colour of the light on the wall
            static const float key[3] = {1.62f, 1.55f, 1.42f};
            for (int c = 0; c < 3; c++)
                d.top[c] = key[c], d.bot[c] = 1.02f, d.rim[c] = 0.35f + 0.75f * show->ink[c];
            d.key[0] = -0.42f, d.key[1] = 0.52f, d.key[2] = 0.74f;
            d.fill = 0.46f, d.spec = 0.75f, d.rim_k = 1.5f;
            // (they sway and the singer stands beside the stand: kept in the middle by where that part of them is, followed loosely)
            static float to[2];
            float at[3], want[2] = {0, show->up - 1.02f}, a[3], b[3], n[3];
            if (show->follow == 5 && r >= 2 && band3d_guitar(model, &d, a, b, n)) {
                const float cy_ = cosf(d.yaw), sy_ = sinf(d.yaw), x = a[0] * 0.65f + b[0] * 0.35f, z = a[2] * 0.65f + b[2] * 0.35f;
                want[0] = cy_ * x - sy_ * z, want[1] = a[1] * 0.65f + b[1] * 0.35f - 1.02f;
            } else if (show->follow >= 0 && show->follow < 3 && band3d_placed(model, &d, show->follow, at)) {
                want[0] = at[0];
                if (!show->follow)
                    want[1] = at[1] - 0.02f;
            }
            for (int k = 0; k < 2; k++)
                to[k] += (want[k] - to[k]) * show->quick;
            d.cx -= to[0] * d.ppm, d.cy += to[1] * d.ppm;
        }
        // a pool of light and their shadow on the floor under them
        const Sprite * glow = atlas_get(res.game, "glow");
        float fy = d.pos[1], rad = r ? 0.75f : 1.6f;
        const float fp[4][3] = {{-rad * 1.6f, fy, -rad}, {rad * 1.6f, fy, -rad}, {rad * 1.6f, fy, rad}, {-rad * 1.6f, fy, rad}};
        const float sp[4][3] = {{-rad * 0.8f, fy + 0.01f, -rad * 0.5f}, {rad * 0.8f, fy + 0.01f, -rad * 0.5f},
                                {rad * 0.8f, fy + 0.01f, rad * 0.5f}, {-rad * 0.8f, fy + 0.01f, rad * 0.5f}};
        const float uv[4][2] = {{glow->u0, glow->v0}, {glow->u1, glow->v0}, {glow->u1, glow->v1}, {glow->u0, glow->v1}};
        const uint32_t lc[4] = {RGBA(255, 190, 110, 90), RGBA(255, 190, 110, 90), RGBA(255, 190, 110, 90), RGBA(255, 190, 110, 90)};
        const uint32_t sc[4] = {RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200)};
        Band3DDraw floor_cam = d;       // the floor's corners are given from the camera's target already
        memset(floor_cam.pos, 0, sizeof(floor_cam.pos));
        band3d_begin(true);
        if (show && !show->bare) {
            // the round stage: its top, a bright ring at its edge, its side
            enum { N = 48 };
            const float R = r ? 0.92f : 1.75f, h = 0.10f, y = fy - 0.004f;
            for (int k = 0; k < N; k++) {
                const float a = k * 6.2831853f / N, b = (k + 1) * 6.2831853f / N, ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
                const float disc[4][3] = {{0, y, 0}, {ca * R, y, sa * R}, {cb * R, y, sb * R}, {0, y, 0}}, ring[4][3] = {{ca * R * 0.955f, y + 0.002f, sa * R * 0.955f}, {ca * R, y + 0.002f, sa * R}, {cb * R, y + 0.002f, sb * R}, {cb * R * 0.955f, y + 0.002f, sb * R * 0.955f}};
                const float side[4][3] = {{ca * R, y, sa * R}, {ca * R, y - h, sa * R}, {cb * R, y - h, sb * R}, {cb * R, y, sb * R}};
                const float lit = 0.75f + 0.25f * sa;
                #define SHADE(g, k_) RGBA((int)(255 * fminf(1, (g) + show->ink[0] * (k_))), (int)(255 * fminf(1, (g) + show->ink[1] * (k_))), (int)(255 * fminf(1, (g) + show->ink[2] * (k_))), 255)
                const uint32_t mid = SHADE(0.20f, 0.10f), out = SHADE(0.07f, 0.05f), edge = SHADE(0.30f * lit, 0.70f * lit), dark = SHADE(0.03f, 0.10f), brim = SHADE(0.08f, 0.32f);
                const uint32_t cd[4] = {mid, out, out, mid}, cr[4] = {edge, edge, edge, edge}, cs[4] = {brim, dark, dark, brim};
                #undef SHADE
                const float cuv[4][2] = {{(glow->u0 + glow->u1) / 2, (glow->v0 + glow->v1) / 2}, {(glow->u0 + glow->u1) / 2, (glow->v0 + glow->v1) / 2}, {(glow->u0 + glow->u1) / 2, (glow->v0 + glow->v1) / 2}, {(glow->u0 + glow->u1) / 2, (glow->v0 + glow->v1) / 2}};
                band3d_quad(&floor_cam, disc, glow->tex, cuv, cd);
                band3d_quad(&floor_cam, ring, glow->tex, cuv, cr);
                if (sa > -0.2f)
                    band3d_quad(&floor_cam, side, glow->tex, cuv, cs);
            }
        }
        band3d_quad(&floor_cam, fp, glow->tex, uv, lc);
        band3d_quad(&floor_cam, sp, glow->tex, uv, sc);
#ifndef __vita__
        float at[3], way[3];
        if (menu_rocker_on == 0 && getenv("GHV_MODELFACE") && band3d_looking(model, &d, way))
            d.yaw += atan2f(way[0], way[2]) - yaw0;     // (the head seen from in front, however they stand)
        if (menu_rocker_on >= 0 && band3d_placed(model, &d, menu_rocker_on, at)) {
            // (as last posed: a view's twelve frames bring it there)
            for (int k = 0; k < 3; k++)
                d.pos[k] -= at[k];
            d.cx = SCREEN_W / 2, d.cy = SCREEN_H / 2;
        }
#endif
        band3d_draw(model, &d);
        band3d_end();
        gfx_2d();
    }
}

#ifndef __vita__
#if !defined(__vita__) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
// The release's own step (tools/ready_tex.py). GHV_READYTEX=1: every rocker and every venue loaded once, as a song does, so that each of their pictures is made ready for a Vita's GPU, and left in
// tmp/texcache2. GHV_READYTEX=2, with those packed (GHV_READYPACK) and the bake read in place: once more, and what each of them reads is noted, in tmp/ahead
static void ready_note(const char * kind, const char * name, bool begins)
{
    static char key[64];
    const char * keys[1] = {key};
    if (begins) {
        snprintf(key, sizeof(key), "%s_%.50s", kind, name);
        bakefs_ahead(keys, 1, 0);
        bakefs_ahead_note(key, false);
        return;
    }
    bakefs_ahead_note(NULL, false);
    bakefs_ahead_end();
    while (bakefs_ahead_on())           // (it writes the list as it goes)
        plat_sleep_us(500);
}

static void make_ready(bool lists)
{
    int n = 0;
    for (int i = 0; i < res.band_count; i++) {
        if (!res.band_disc[i])
            continue;
        if (lists)
            ready_note("r", res.band_names[i], true);
        Band3D * m = band3d_load(res.band_names[i], 0);
        if (lists)
            ready_note("r", res.band_names[i], false);
        n += m != NULL;
        band3d_free(m);
        gfx_tidy();
    }
    plat_log("ready: %d rockers", n);
    n = 0;
    for (int i = 0; i < res.venue_count; i++) {
        char have[600];
        const char * zone = res.venue_zones[i];
        snprintf(have, sizeof(have), "%s%s.v3d", disc_venue_dir() ? disc_venue_dir() : "", zone);
        if (!disc_venue_dir() || !bakefs_there(have))
            continue;                   // (only World Tour's own are ever stood on: game.c, pick_venue)
        if (lists)
            ready_note("v", zone, true);
        Venue3D * v = venue3d_load(zone);
        if (lists) {
            // (and the rest of what pick_venue has for one)
            static DiscCam cams[64];
            disc_cameras(zone, cams, 64);
            wtcam_load(zone);
            ls_load(zone);
            ls_load(NULL);              // (not the crowd: its picture is had by another core, and a PC's own are other things)
            ready_note("v", zone, false);
        }
        n += v != NULL;
        venue3d_free(v);
        gfx_tidy();
    }
    plat_log("ready: %d venues, the fire%s", n, res_fx_ready() ? "" : " NOT");
    gfx_cache_wait();
}
#endif

// tests: GHV_MODELS="vocalist_ozzy,guitarist_axel": one after another, GHV_MODELVIEWS of them each ("yaw up ppm;..": turned
// by that many degrees, that height in the middle of the picture, a metre so many pixels), twelve frames a view
static bool models_test(void)
{
    static const char * list, * views;
    static int frame = -1;
    if (frame < 0) {
        list = getenv("GHV_MODELS");
        views = getenv("GHV_MODELVIEWS") ? getenv("GHV_MODELVIEWS") : "0 0.95 260;90 0.95 260;180 0.95 260;270 0.95 260;15 1.62 1100;0 1.05 700";
    }
    if (!list)
        return false;
    frame++;
    int nv = 1, at = frame / 12;
    for (const char * c = views; *c; c++)
        nv += *c == ';';
    const char * nm = list, * v = views;
    for (int k = 0; k < at / nv && nm; k++)
        nm = strchr(nm, ',') ? strchr(nm, ',') + 1 : NULL;
    for (int k = 0; k < at % nv && v; k++)
        v = strchr(v, ';') ? strchr(v, ';') + 1 : NULL;
    gfx_begin(0.16f, 0.17f, 0.2f);
    gfx_2d();
    if (nm && v) {
        static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
        char name[32];
        snprintf(name, sizeof(name), "%.*s", (int)strcspn(nm, ","), nm);
        int r = 1;
        for (int k = 0; k < 4; k++)
            if (!strncmp(name, roles[k], strlen(roles[k])))
                r = k;
        float yaw = 0, up = 1, ppm = 260;
        menu_rocker_on = -1;
        sscanf(v, "%f %f %f %d", &yaw, &up, &ppm, &menu_rocker_on);
        float k = r ? 1 : 0.714f;
        menu_rocker(r, name, 0, SCREEN_W / 2, SCREEN_H / 2 + (up - (r ? 1.02f : 0.75f)) * ppm * k, ppm, 0, yaw * 0.0174533f);
    }
    gfx_end();
    return true;
}
#endif

// World Tour's main menu is its soundcheck stage seen through ui_mainmenu_camera (menu_cameras.qb), the list over it.
// From the player's disc (disc/venue3d/soundcheck.*, imported with the venues); NULL: none there, the old backdrop.
// Kept while the menus are up; let go when a song starts (the song's venue needs the memory).
static Venue3D * wt_stage;
static bool wt_stage_tried;
static float wt_stage_eye[3], wt_stage_fwd[3], wt_stage_up[3], wt_stage_fov = 72;

static bool wt_stage_load(void)
{
    if (wt_stage_tried)
        return wt_stage != NULL;
    wt_stage_tried = true;
    char p[600], line[256];
    FILE * f = NULL;
    const char * dirs[2] = {plat_data_dir(), plat_asset_dir()};
    for (int i = 0; i < 2 && !f; i++) {
        snprintf(p, sizeof(p), "%sdisc/venue3d/soundcheck.cam2", dirs[i]);
#ifdef __EMSCRIPTEN__
        if (i == 1)
            plat_wait_asset(p);
#endif
        f = fopen(p, "r");
    }
    bool cam = false;
    while (f && !cam && fgets(line, sizeof(line), f)) {
        int who;
        cam = line[0] == 'C' && sscanf(line + 1, "%d %f %f %f %f %f %f %f %f %f %f", &who, &wt_stage_eye[0], &wt_stage_eye[1],
                                       &wt_stage_eye[2], &wt_stage_fwd[0], &wt_stage_fwd[1], &wt_stage_fwd[2], &wt_stage_up[0],
                                       &wt_stage_up[1], &wt_stage_up[2], &wt_stage_fov) == 11;
    }
    if (f)
        fclose(f);
    if (!cam)
        return false;
    int64_t t0 = plat_now_us();
#ifdef __vita__
    // the last song's venue and band out first: kept for the next song, they and this stage together ran the Vita out
    // of memory on the song list a song comes back to
    game_release_stage();
#else
    if (getenv("GHV_MENURELEASE"))
        game_release_stage();           // tests: the Vita's way
#endif
    wt_stage = venue3d_load("soundcheck");
    plat_log("menu: World Tour's stage %s (%d ms)", wt_stage ? "loaded" : "not loaded", (int)((plat_now_us() - t0) / 1000));
    return wt_stage != NULL;
}

// tests' switches (none on the Vita)
static bool getenv_test(const char * name)
{
#ifdef __vita__
    (void)name;
    return false;
#else
    return getenv(name) != NULL;
#endif
}

static bool wt_stage_ls;            // the set's own lightshow loaded (a song loads its venue's over it)

static void wt_stage_free(void)
{
    venue3d_free(wt_stage);
    wt_stage = NULL;
    wt_stage_tried = false;
    wt_stage_ls = false;
}

// the stage through World Tour's menu camera, a slow hand-held sway as its menus have. deeper: the other menus' camera
// (ui_game_mode_camera: further in and lower, the set behind the boxes)
static void wt_stage_render(bool deeper);

// The Vita: the set drawn twice into pictures once (the main menu's camera and the other menus'), the 3D set let go,
// and the pictures behind every menu. Drawn live, the whole venue every frame, it made the menus crawl, and loading it
// again after each song (its memory freed for the song) made coming back slow
static bool wt_stage_draw_at(bool deeper)
{
#ifdef __vita__
    const bool snapping = true;
    const int snap_w = 1024, snap_h = 512;
#else
    static int snapping = -1;
    if (snapping < 0)
        snapping = getenv("GHV_MENUSNAP") != NULL;      // tests: the Vita's way (at half size: here it's copied off the screen)
    const int snap_w = 512, snap_h = 256;
#endif
    static Tex * snap[2];
    static bool snap_failed;
    if (snapping && snap[deeper]) {
        Sprite sp = {snap[deeper], 0, 1, 1, 0, snap[deeper]->w, snap[deeper]->h};     // (a target's first row is its bottom)
        gfx_sprite(&sp, 0, 0, SCREEN_W, SCREEN_H, WHITE);
        return true;
    }
    if (snapping && !snap_failed && wt_stage_load()) {
        for (int k = 0; k < 2; k++) {
            if (snap[k])
                continue;
            Tex * t = gfx_target_new(snap_w, snap_h);
            if (t && gfx_target_begin(t)) {
                gfx_2d();
                gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 255));
                wt_stage_render(k != 0);
                gfx_target_end(t);
                gfx_target_done(t);
                gfx_2d();
                snap[k] = t;
            } else {
                tex_free(t);
                snap_failed = true;
                plat_log("menu: the set's picture couldn't be made: drawn live");
                break;
            }
        }
        if (snap[0] && snap[1]) {
            wt_stage_free();
            plat_log("menu: World Tour's set kept as two pictures, the 3D set let go");
            return wt_stage_draw_at(deeper);
        }
    }
    if (!wt_stage_load())
        return false;
    wt_stage_render(deeper);
    return true;
}

// the set's camera: World Tour's ui_mainmenu_camera, still (it has no motion; the menu's page is printed on the set,
// so a drifting camera would drift the list too); deeper: the game mode screen's, further in
static Band3DDraw wt_stage_cam(bool deeper)
{
    float f[3] = {wt_stage_fwd[0], wt_stage_fwd[1], wt_stage_fwd[2]};
    static const float to_game_mode[3] = {-29.75f + 28.3445f, -0.05f - 0.476313f, 5.2f - 7.19577f};
    float eye[3];
    for (int i = 0; i < 3; i++)
        eye[i] = wt_stage_eye[i] + (deeper ? to_game_mode[i] : 0);
    float yaw = atan2f(-f[0], -f[2]), pitch = asinf(f[1] < -1 ? 1 : f[1] > 1 ? -1 : -f[1]);
    float d = 4, rad = 3.14159265f / 180, th = tanf(wt_stage_fov * 0.5f * rad);
#ifndef __vita__
    if (getenv("GHV_MENUHOR"))          // tests: its angle a 4:3 screen's, widened to ours (Neversoft's Hor+)
        th *= (float)SCREEN_W / SCREEN_H / (4.0f / 3.0f);
#endif
    float cyw = cosf(yaw), syw = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float fa[3] = {-syw * cp, -sp, -cyw * cp}, at[3];
    for (int i = 0; i < 3; i++)
        at[i] = eye[i] + fa[i] * d;
    Band3DDraw cam = {.cx = SCREEN_W * 0.5f, .cy = SCREEN_H * 0.5f, .ppm = SCREEN_W / (2 * d * th), .cam_yaw = yaw, .cam_pitch = pitch,
                      .cam_dist = d, .pos = {-at[0], -at[1], -at[2]}};
    return cam;
}

// World Tour doesn't lay its main menu over the screen: create_viewport_ui draws the whole 1280 x 720 menu into a
// texture (CreateViewportTextureOverride, texture 0xb1efb12d) and that texture is a page in the soundcheck set, a 16:9
// sheet 1.23 m across turned to the camera, which shows it in perspective. Its corners as the disc has them (z_soundcheck,
// the one part with that texture: uv 0,0 / 1,0 / 1,1 / 0,1), and the 3x3 that takes our 960 x 544 page onto where the
// camera sees them
static const float wt_page[4][3] = {{-28.496f, 1.360f, 5.004f}, {-27.624f, 1.282f, 5.868f}, {-27.575f, 0.600f, 5.758f},
                                    {-28.448f, 0.678f, 4.894f}};

static bool wt_page_matrix(float m[16], float H[9])
{
    Band3DDraw cam = wt_stage_cam(false);
    float q[4][2];
    for (int i = 0; i < 4; i++) {
        float ppm;
        if (!band3d_screen(&cam, wt_page[i], &q[i][0], &q[i][1], &ppm))
            return false;
    }
#ifndef __vita__
    static int pagelog;
    if (getenv("GHV_PAGELOG") && !pagelog++)
        plat_log("page: %.0f %.0f | %.0f %.0f | %.0f %.0f | %.0f %.0f", q[0][0], q[0][1], q[1][0], q[1][1], q[2][0], q[2][1], q[3][0],
                 q[3][1]);
#endif
    // the unit square onto the four points (Heckbert's square-to-quad), then scaled from the page's size
    float dx1 = q[1][0] - q[2][0], dx2 = q[3][0] - q[2][0], dy1 = q[1][1] - q[2][1], dy2 = q[3][1] - q[2][1];
    float sx = q[0][0] - q[1][0] + q[2][0] - q[3][0], sy = q[0][1] - q[1][1] + q[2][1] - q[3][1];
    float den = dx1 * dy2 - dx2 * dy1;
    if (fabsf(den) < 1e-6f)
        return false;
    float g = (sx * dy2 - dx2 * sy) / den, h = (dx1 * sy - sx * dy1) / den;
    float a = q[1][0] - q[0][0] + g * q[1][0], b = q[3][0] - q[0][0] + h * q[3][0], c = q[0][0];
    float d = q[1][1] - q[0][1] + g * q[1][1], e = q[3][1] - q[0][1] + h * q[3][1], f = q[0][1];
    // (u, v) = (x / W, y / H)
    const float W = SCREEN_W, Hh = SCREEN_H;
    H[0] = a / W, H[1] = b / Hh, H[2] = c;
    H[3] = d / W, H[4] = e / Hh, H[5] = f;
    H[6] = g / W, H[7] = h / Hh, H[8] = 1;
    // as GL's 4x4 (column-major): x' = (H0 x + H1 y + H2) / w, w = H6 x + H7 y + H8
    const float M[16] = {H[0], H[3], 0, H[6], H[1], H[4], 0, H[7], 0, 0, 1, 0, H[2], H[5], 0, H[8]};
    memcpy(m, M, sizeof(M));
    return true;
}

// a point of the page where it is on the screen
static void wt_page_point(const float H[9], float x, float y, float * sx, float * sy)
{
    float w = H[6] * x + H[7] * y + H[8];
    *sx = (H[0] * x + H[1] * y + H[2]) / w;
    *sy = (H[3] * x + H[4] * y + H[5]) / w;
}

static void wt_stage_render(bool deeper)
{
    Band3DDraw cam = wt_stage_cam(deeper);
    static const float lit[3] = {1.45f, 1.4f, 1.35f}, none[3] = {0, 0, 0};
    // its own lightshow (soundcheck.lsh: its blue and red spots and their beams), as World Tour lights its menu: the
    // set was drawn under one plain white light, a black room behind the band, where its footage has the stage washed
    // in purple and pink with the spots' beams crossing it
    bool show = !getenv_test("GHV_MENUNOLS");
    if (show && !wt_stage_ls)
        wt_stage_ls = ls_load("soundcheck");
    float amb[3] = {0, 0, 0};
    if (show && wt_stage_ls) {
        ls_snapshot(now_s, (int)(now_s / 8));             // (its four snapshots in turn: it has no moods)
        ls_strobe(true);
        ls_ambient(amb);
        // Its four snapshots leave the band's dark parts (the guitar necks: a bare metal, near black when no spot is
        // on them) unreadable for the first eight seconds - the browser showed headstocks floating with no necks
        // until the snapshot changed. A floor under the ambient keeps every part there, whatever the snapshot.
        for (int i = 0; i < 3; i++)
            amb[i] = amb[i] * 0.45f + 0.08f;
    }
    venue3d_ambient(show && wt_stage_ls ? amb : none);
    band3d_begin(true);
    venue3d_time(now_s);
    venue3d_draw(wt_stage, &cam, lit);
    if (show && wt_stage_ls) {
        const LsBeam * bm;
        int nb = ls_beams(&bm);
        static float bp[64][3], bd[64][3], br[64][3], bc[64][3];
        if (nb > 64)
            nb = 64;
        for (int i = 0; i < nb; i++) {
            memcpy(bp[i], bm[i].pos, 12);
            memcpy(bd[i], bm[i].dir, 12);
            br[i][0] = bm[i].r0, br[i][1] = bm[i].r1, br[i][2] = bm[i].range;
            memcpy(bc[i], bm[i].col, 12);
        }
#ifndef __vita__
        static double said;
        if (getenv("GHV_BEAMLOG") && now_s - said > 1) {
            said = now_s;
            plat_log("menu ls: %d beams, amb %.2f %.2f %.2f%s", nb, amb[0], amb[1], amb[2], nb ? "" : "");
            for (int i = 0; i < nb && i < 3; i++)
                plat_log("  beam %d at %.1f %.1f %.1f dir %.2f %.2f %.2f r %.2f %.2f %.1f col %.2f %.2f %.2f", i, bp[i][0], bp[i][1], bp[i][2],
                         bd[i][0], bd[i][1], bd[i][2], br[i][0], br[i][1], br[i][2], bc[i][0], bc[i][1], bc[i][2]);
        }
#endif
        if (nb)
            venue3d_draw_beams(&cam, (const float (*)[3])bp, (const float (*)[3])bd, (const float (*)[3])br, (const float (*)[3])bc, nb);
    }
    band3d_end();
    gfx_2d();
}

static bool wt_stage_draw(void)
{
    return wt_stage_draw_at(false);
}

// a menu's back: World Tour's set behind it (dimmed by col's red, as the picture was), else the game's own picture.
// Not round a song (its venue and band have the memory then)
// The game's own menu on every device: World Tour's soundcheck set (and its logo) belongs to that game, and having it
// under Stage Dive's list made the menu read as two games at once. The set is still there for tests (GHV_MENUSTAGE).
static bool menu_wt_stage(void)
{
#ifndef __vita__
    return getenv("GHV_MENUSTAGE") != NULL;
#else
    return false;
#endif
}

static void menu_back_draw(uint32_t col);

static int screen_depth(int s)
{
    switch (s) {
    case S_TITLE: return 0;
    case S_MAIN: return 1;
    case S_SELECT: case S_PRACTICE: case S_PLAYER_EDIT: case S_KEYMAP: case S_MLOBBY: case S_MSHARE: case S_CALIBRATE: return 3;
    case S_PLAY: case S_PAUSE: case S_RESUME: case S_RESULTS: case S_GIGDONE: return 4;
    default: return 2;
    }
}

// the menus' back, then what's drawn over it coming in: slid from the side it came from, grown from a little under
// its size and faded up, over a third of a second (the user: "animated transitions on menu" - the back stays put)
static void menu_back(uint32_t col)
{
    menu_back_draw(col);
    bool song = screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME || screen == S_RESULTS || screen == S_GIGDONE;
    double t = (now_s - screen_t) / 0.32;
    if (song || t >= 1 || t < 0) {
        gfx_enter(0, 1, 1, false);
        return;
    }
    float e = 1 - (float)((1 - t) * (1 - t) * (1 - t));      // ease out
    // (melting in over the last menu: whole, not each thing by itself, its panels see-through one over the other)
    gfx_enter(enter_dir * 30 * (1 - e), 0.985f + 0.015f * e, mix_ok ? 1 : 0.45f + 0.55f * e, true);
}

// held upright: how far down the picture's own units go to the pad (0: not held upright)
static void menu_upright_foot(float * foot)
{
    float x, w, below = plat_menu_band(&x, &w);
    *foot = below > 60 ? SCREEN_H + below - plat_menu_pad() : 0;
}

// (and how far they go under the picture, to the screen's own foot: gfx_2d_tall's)
static float menu_below(void)
{
    float x, w;
    return plat_menu_band(&x, &w);
}

// The new menus' ground: the stage, its light turned down, with a show's light on it, and none of it still - the picture drifts, soft beams swing over it from
// above, dust floats through them. (It was dimmed to near black and stood there: every screen a slab on nothing.) W x H: what the whole of it is in
// the units drawn in, asp its shape; u0 v0 u1 v1: the part of the picture that covers it; k: how lit, 0..1
// last: it's the stage the last song ended on (game_last_stage), with its own light on it: not dimmed as a picture of an empty one is
static void stage_ground(Tex * v, float u0, float v0, float u1, float v1, float W, float H, float asp, float k, bool last)
{
    const float t = (float)fmod(now_s, 3600), us = u1 - u0, vs = v1 - v0;
    const float dx = 0.03f + 0.022f * sinf(t * 0.071f), dy = 0.03f + 0.018f * sinf(t * 0.053f + 1);
    #define LIT(R, G, B, A) RGBA((int)((R) * k), (int)((G) * k), (int)((B) * k), A)
    gfx_sprite(&(Sprite){v, u0 + us * dx, v0 + vs * dy, u1 - us * (0.06f - dx), v1 - vs * (0.06f - dy), W, H}, 0, 0, W, H, last ? LIT(168, 166, 172, 255) : LIT(112, 111, 124, 255));
    gfx_rect(0, 0, W, H, RGBA(8, 11, 22, 84));
    gfx_rect_grad(0, 0, W, H * 0.3f, RGBA(0, 0, 0, 110), RGBA(0, 0, 0, 0));
    gfx_rect_grad(0, H * 0.55f, W, H * 0.45f, RGBA(0, 0, 0, 0), RGBA(4, 5, 12, 176));
    #undef LIT
    static const struct { float at, lean, sway, slow, phase; uint8_t c[3]; } beam[5] = {
        {0.10f, 0.42f, 0.20f, 0.23f, 0.0f, {255, 150, 62}}, {0.34f, 0.10f, 0.26f, 0.17f, 2.1f, {222, 44, 38}}, {0.56f, -0.06f, 0.24f, 0.20f, 4.0f, {70, 112, 235}},
        {0.78f, -0.20f, 0.22f, 0.26f, 1.2f, {150, 66, 216}}, {0.97f, -0.44f, 0.18f, 0.19f, 3.1f, {255, 120, 52}}};
    static const float fall[4] = {1, 0.52f, 0.2f, 0}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const int beams = cfg.light_fx ? 3 : 5;
    #define AT(X, Y) {(X) / asp * W, (Y) * H, 0}
    gfx_blend(BLEND_ADD);
    gfx_tex(NULL);
    for (int b = 0; b < beams; b++) {
        const float a = beam[b].lean + beam[b].sway * sinf(t * beam[b].slow + beam[b].phase), sn = sinf(a), cs = cosf(a);
        const float ox = beam[b].at * asp, oy = -0.05f, on = (0.72f + 0.28f * sinf(t * 0.37f + b * 1.7f)) * k * (last ? 0.7f : 1);
        const uint32_t c = RGBA(beam[b].c[0], beam[b].c[1], beam[b].c[2], 0);
        for (int g = 0; g < 3; g++) {
            const float d0 = g * 0.42f, d1 = d0 + 0.42f, w0 = 0.016f + 0.115f * d0, w1 = 0.016f + 0.115f * d1;
            const float x0 = ox + sn * d0, y0 = oy + cs * d0, x1 = ox + sn * d1, y1 = oy + cs * d1;
            const uint32_t c0 = c | (uint32_t)(92 * on * fall[g]) << 24, c1 = c | (uint32_t)(92 * on * fall[g + 1]) << 24;
            for (int e = -1; e <= 1; e += 2) {
                const float q[4][3] = {AT(x0, y0), AT(x0 + cs * w0 * e, y0 - sn * w0 * e), AT(x1 + cs * w1 * e, y1 - sn * w1 * e), AT(x1, y1)};
                const uint32_t cc[4] = {c0, c, c, c1};
                gfx_quad(q, uv, cc);
            }
        }
    }
    const Sprite * glow = atlas_get(res.game, "glow");
    #ifdef __vita__
    const int motes = cfg.light_fx ? 0 : 12;
    #else
    const int motes = cfg.light_fx ? 0 : 34;
    #endif
    for (int i = 0; glow && i < motes; i++) {
        const float h0 = (float)((i * 7919 + 13) % 997) / 997, h1 = (float)((i * 6131 + 271) % 991) / 991, h2 = (float)((i * 4177 + 97) % 983) / 983;
        float y = h1 - t * (0.006f + 0.012f * h2);
        y -= floorf(y);
        const float x = h0 * asp + 0.03f * sinf(t * (0.15f + 0.2f * h2) + i), r = 0.004f + 0.009f * h2 * h2, tw = 0.5f + 0.5f * sinf(t * (0.5f + h0) + i * 2.4f);
        const float a = k * (0.18f + 0.5f * tw) * fminf(1, fminf(y, 1 - y) * 8);
        gfx_sprite(glow, (x - r) / asp * W, (y - r) * H, 2 * r / asp * W, 2 * r * H, RGBA(255, 214, 160, (int)(190 * a)));
    }
    #undef AT
    gfx_blend(BLEND_ALPHA);
}

// a venue's picture behind the menus; of one that has none (Tool's), another's
static Tex * ground_pic(const char * zone)
{
    Tex * v = res_venue_preview(zone);
    return v ? v : res_venue_preview("recordstore");
}

// the menus' ground over a tall window (0..1 both ways): the picture's middle, as tall as the window
static void menu_ground_tall(uint32_t col, Tex * v)
{
    int k = (int)(col & 255);
    Tex * last = !v && ui_new() ? game_last_stage() : NULL;
    if (v || last) {
    } else if (ui_new()) {
        const char * zone = strcmp(cfg.venue, "song") && strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic") ? cfg.venue : "recordstore";
        v = ground_pic(zone);
    } else
        v = res.bg_menu;
    gfx_rect(0, 0, 1, 1, RGBA(12 * k / 255, 16 * k / 255, 26 * k / 255, 255));
    if (last && k) {
        int ww, wh;
        gfx_window_size(&ww, &wh);
        stage_ground(last, 0, 1, 1, 0, 1, 1, (float)ww / wh, k / 255.0f, true);     // (the whole window's, as it was)
        return;
    }
    if (v) {
        int ww, wh;
        gfx_window_size(&ww, &wh);
        // the picture's 960 x 544 (its texture may be bigger, the rest of it empty), as much as covers the window
        float part = (float)ww / wh * SCREEN_H / SCREEN_W, tall = 1;
        if (part > 1)
            tall = 1 / part, part = 1;
        float u = v == res.bg_menu ? 960.0f / v->w : 1, w = v == res.bg_menu ? 544.0f / v->h : 1;
        if (ui_new() && k) {
            stage_ground(v, u * (0.5f - part / 2), w * (0.5f - tall / 2), u * (0.5f + part / 2), w * (0.5f + tall / 2), 1, 1, (float)ww / wh, k / 255.0f, false);
            return;
        }
        gfx_sprite(&(Sprite){v, u * (0.5f - part / 2), w * (0.5f - tall / 2), u * (0.5f + part / 2), w * (0.5f + tall / 2), 1, 1}, 0, 0, 1, 1,
                   ui_new() ? RGBA(96 * k / 255, 96 * k / 255, 104 * k / 255, 255) : RGBA(150 * k / 255, 142 * k / 255, 138 * k / 255, 255));
        if (!ui_new()) {
            gfx_blend(BLEND_ADD);
            gfx_sprite(atlas_get(res.game, "glow"), -0.23f, 0.2f, 0.67f, 1, RGBA(255, 120, 40, 40 * k / 255));
            gfx_blend(BLEND_ALPHA);
        }
    }
    gfx_rect(0, 0, 1, 1, ui_new() ? RGBA(8, 12, 22, 110) : RGBA(0, 0, 0, 40));
    gfx_rect_grad(0, 0, 1, 0.12f, RGBA(0, 0, 0, 160), RGBA(0, 0, 0, 0));
    gfx_rect_grad(0, 0.5f, 1, 0.5f, RGBA(0, 0, 0, 0), RGBA(4, 6, 12, 205));
}

static void menu_back_draw(uint32_t col)
{
    float gx, gw;
    int ww, wh;
    gfx_window_size(&ww, &wh);
    // (and on any screen that isn't the picture's shape: a phone on its side, a 16:10 monitor)
    if (((touch_only && plat_menu_band(&gx, &gw) > 60) || abs(ww * SCREEN_H - wh * SCREEN_W) > wh * 16) && screen != S_PLAY &&
        screen != S_PAUSE && screen != S_RESUME && !menu_wt_stage() && gfx_window_begin()) {
        // held upright: one ground from the top of the screen to the pad (it was black round the picture)
        menu_ground_tall(col, NULL);
        gfx_window_end();
        return;
    }
    bool song = screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME || screen == S_RESULTS || screen == S_GIGDONE;
    if (!song && menu_wt_stage() && wt_stage_draw_at(true)) {
        int k = (int)(col & 255);       // (RGBA: red in the low byte)
        gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 255 - k * 200 / 255));
        return;
    }
    if (ui_new()) {
        int k = (int)(col & 255);
        // the stage, sharp and dimmed (as GET READY's): the game's own venue behind its menus, not a print (the
        // user didn't take to the paisley); the frames over it carry the look
        {
            const char * zone = strcmp(cfg.venue, "song") && strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic") ? cfg.venue : "recordstore";
            Tex * last = game_last_stage(), * v = last ? last : ground_pic(zone);
            if (v) {
                stage_ground(v, 0, v == last, 1, v != last, SCREEN_W, SCREEN_H, (float)SCREEN_W / SCREEN_H, k / 255.0f, v == last);
                return;
            }
        }
        // (no picture: the dark navy and its pattern)
        gfx_rect_grad(0, 0, SCREEN_W, SCREEN_H, RGBA(14 * k / 255, 20 * k / 255, 32 * k / 255, 255), RGBA(10 * k / 255, 14 * k / 255, 24 * k / 255, 255));
        Tex * pt = st_menu_pattern();
        if (pt)
            gfx_sprite(&(Sprite){pt, 0, 0, SCREEN_W / 300.0f, SCREEN_H / 300.0f, 512, 512}, 0, 0, SCREEN_W, SCREEN_H,
                       RGBA(70, 102, 160, (int)(120 * k / 255)));
        gfx_rect_grad(0, SCREEN_H - 140, SCREEN_W, 140, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 90));
        return;
    }
    // Guitar Hero's style: World Tour's wall, sunk a little darker, a cinematic frame round it as the later games' menus
    // have - dark at the top and foot and the sides - and a warm stage light low on the left
    {
        int k = (int)(col & 255), g = (int)((col >> 8) & 255), b = (int)((col >> 16) & 255);
        draw_background(res.bg_menu, RGBA(k * 78 / 100, g * 74 / 100, b * 72 / 100, 255));
        gfx_rect_grad(0, 0, SCREEN_W, 120, RGBA(0, 0, 0, 170), RGBA(0, 0, 0, 0));
        gfx_rect_grad(0, SCREEN_H - 170, SCREEN_W, 170, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 200));
        gfx_tex(NULL);
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int side = 0; side < 2; side++) {
            float x0 = side ? SCREEN_W - 160 : 0, x1 = side ? SCREEN_W : 160;
            uint32_t a = side ? RGBA(0, 0, 0, 0) : RGBA(0, 0, 0, 150), c = side ? RGBA(0, 0, 0, 150) : RGBA(0, 0, 0, 0);
            const float q[4][3] = {{x0, 0, 0}, {x1, 0, 0}, {x1, SCREEN_H, 0}, {x0, SCREEN_H, 0}};
            const uint32_t cc[4] = {a, c, c, a};
            gfx_quad(q, uv, cc);
        }
        gfx_blend(BLEND_ADD);
        gfx_sprite(atlas_get(res.game, "glow"), -220, SCREEN_H - 420, 640, 560, RGBA(255, 120, 40, 40 * k / 255));
        gfx_blend(BLEND_ALPHA);
        return;
    }
    draw_background(res.bg_menu, col);
}

// Stage Tour's frame (its Tour screens, from the user's recording): one big near-black navy panel on the paisley ground,
// a hairline round it; its header a blue tick, a title in condensed capitals and a hairline under it
static int first_part(const Song * s);
static void stm_frame(float x, float y, float w, float h, const char * title)
{
    stm_sheet(x, y, w, h, title ? 52 : 0);
    if (!title)
        return;
    char up[96];
    upper(up, sizeof(up), title);
    stm_tick(x + 14, y + 15, 24);
    font_draw(res.display, up, x + 26, y + 9, 32, RGBA(246, 248, 255, 255), ALIGN_LEFT);
}

// Stage Tour's button: a dark box with a hairline round it, its word centred in condensed capitals; the chosen one a
// violet-navy gradient fading right, a light line round it
// a value easing to its target over a few frames - a highlight gliding to the choice instead of jumping (the user:
// "more animation"); one per slot. Back after a while away (another screen), it starts at the target
static float glide(int slot, float target)
{
    static float cur[16];
    static double seen[16] = {-1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9};
    slot &= 15;
    if (now_s - seen[slot] > 0.25)
        cur[slot] = target;
    seen[slot] = now_s;
    float k = 1 - expf(-(float)(gap_s > 0.1 ? 0.1 : gap_s) * 20);
    cur[slot] += (target - cur[slot]) * k;
    if (fabsf(target - cur[slot]) < 0.5f)
        cur[slot] = target;
    return cur[slot];
}
enum { GL_SONGS, GL_LOBBY, GL_OPTS, GL_OPTTAB, GL_MENU, GL_MP, GL_MPL };

static float stm_pop = 1;           // the chosen button's glow, brighter for a moment as the choice moves onto it

static void stm_button(float x, float y, float w, float h, const char * text, bool on, float size)
{
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    if (on) {
        // chosen: a soft red glow round it, the red fading right, a sheen over its top half, a warm edge and a gold
        // mark at its left
        gfx_blend(BLEND_ADD);
        gfx_sprite(atlas_get(res.game, "glow"), x - 24, y - h * 0.6f, w + 48, h * 2.2f, RGBA(150, 30, 20, (int)(60 * stm_pop)));
        gfx_blend(BLEND_ALPHA);
        const float q[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}};
        const uint32_t cc[4] = {STC_SEL_L, STC_SEL_R, STC_SEL_R, STC_SEL_L};
        gfx_tex(NULL);
        gfx_quad(q, uv, cc);
        gfx_rect_grad(x + 1, y + 1, w - 2, h / 2, RGBA(255, 255, 255, 30), RGBA(255, 255, 255, 4));
        stm_sheen(x, y, w, h, 1);
        uint32_t e = STC_EDGE;
        gfx_rect(x, y, w, 1, e), gfx_rect(x, y + h - 1, w, 1, e), gfx_rect(x, y, 1, h, e), gfx_rect(x + w - 1, y, 1, h, e);
        gfx_rect(x + 6, y + 7, 3, h - 14, STC_TICK);
    } else {
        // a panel lit a little from above: a hairline round it, its face darkening down, a faint highlight on its top
        gfx_rect(x, y, w, h, RGBA(46, 51, 64, 255));
        gfx_rect_grad(x + 1, y + 1, w - 2, h - 2, RGBA(25, 28, 37, 255), RGBA(15, 17, 23, 255));
        gfx_rect(x + 1, y + 1, w - 2, 1, RGBA(255, 255, 255, 16));
    }
    char up[96];
    upper(up, sizeof(up), text);
    font_draw_fit(res.display, up, x + w / 2, y + (h - size) / 2, size, w - 24, on ? WHITE : RGBA(212, 216, 226, 255),
                  ALIGN_CENTER);
}

// a card on the main menu's right side: a section of the sheet with a title and its tick
static void side_card(float x, float y, float w, float h, const char * title)
{
    panel(x, y, w, h);
    if (title) {
        stm_tick(x + 12, y + 14, 14);
        font_draw(res.display, title, x + 22, y + 11, 19, RGBA(220, 224, 234, 255), ALIGN_LEFT);
    }
}

// a title in the display face: on one line, a little smaller if that's all it takes, or on two (it was cut: "DEMOLITION MA..."). Back: how tall it came out
static float title_lines(const char * text, float x, float y, float size, float w, uint32_t c)
{
    char up[128];
    upper(up, sizeof(up), text);
    const float tw = font_width(res.display, up, size), s2 = size * 0.86f;
    size_t cut = 0;
    for (size_t i = 0; tw * 0.8f > w && up[i]; i++)
        if (up[i] == ' ') {
            up[i] = 0;
            const bool fits = font_width(res.display, up, s2) <= w;
            up[i] = ' ';
            if (!fits)
                break;
            cut = i;
        }
    if (!cut) {
        font_draw_shrink(res.display, up, x, y, size, 0.7f, w, c, ALIGN_LEFT);
        return size;
    }
    up[cut] = 0;
    font_draw(res.display, up, x, y, s2, c, ALIGN_LEFT);
    font_draw_shrink(res.display, up + cut + 1, x, y + s2 * 0.98f, s2, 0.7f, w, c, ALIGN_LEFT);
    return s2 * 2;
}

// names and what they're at, in two columns
typedef struct { char name[64], value[64]; } SideRow;
static void side_rows(float x, float y, float w, float h, const char * title, const SideRow * r, int n)
{
    side_card(x, y, w, h, title);
    const int per = (n + 1) / 2;
    const float cw = (w - 28 - 28) / 2, rh = (h - 46) / (per > 0 ? per : 1);
    gfx_rect(x + w / 2, y + 42, 1, h - 56, RGBA(52, 60, 78, 255));
    for (int i = 0; i < n; i++) {
        const float rx = x + 14 + (i / per) * (cw + 28), ry = y + 38 + (i % per) * rh + (rh - 15) / 2;
        const float vw = font_draw_fit(res.ui, r[i].value, rx + cw, ry, 14, cw * 0.6f, RGBA(236, 239, 246, 255), ALIGN_RIGHT);
        (void)vw;
        font_draw_fit(res.ui, r[i].name, rx, ry, 14, cw - fminf(font_width(res.ui, r[i].value, 14), cw * 0.6f) - 8, RGBA(170, 178, 196, 255), ALIGN_LEFT);
    }
}

// ONLINE: every way there is to play together, each in turn lit and explained
static void side_modes(float x, float y, float w, float h)
{
    side_card(x, y, w, h, "WAYS TO PLAY TOGETHER");
    static double from;
    if (screen_frames < 2 || from > now_s)
        from = now_s;
    const int at = (int)((now_s - from) / 4) % PM_COUNT;
    float cx = x + 14, cy = y + 40;
    for (int i = 0; i < PM_COUNT; i++) {
        char up[40];
        upper(up, sizeof(up), party_name(i));
        const float iw = font_width(res.display, up, 18.5f) + 18;
        if (cx + iw > x + w - 12)
            cx = x + 14, cy += 34;
        const bool on = i == at;
        gfx_rect(cx, cy, iw, 28, on ? STC_EDGE : RGBA(56, 63, 80, 255));
        if (on)
            grad_across(cx + 1, cy + 1, iw - 2, 26, STC_SEL_L, RGBA(86, 24, 26, 255));
        else
            gfx_rect_grad(cx + 1, cy + 1, iw - 2, 26, RGBA(28, 32, 43, 255), RGBA(18, 21, 29, 255));
        font_draw(res.display, up, cx + 9, cy + 5, 18.5f, on ? WHITE : RGBA(200, 205, 216, 255), ALIGN_LEFT);
        cx += iw + 7;
    }
    const float k = (float)fmin(1, fmod(now_s - from, 4) / 0.3);
    draw_wrapped(party_how(at), x + 14, cy + 40, 16, w - 28, 2, RGBA(226, 230, 240, (int)(255 * k)));
}

// YOUR BAND: the four of them, as they'll stand on the stage
static void side_band(float x, float y, float w, float h, double since)
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"}, * const what[4] = {"Drums", "Vocals", "Guitar", "Bass"};
    static const int across[4] = {2, 1, 0, 3};
    side_card(x, y, w, h, NULL);
    const float cw = (w - 20) / 4, ppm = (h - 48) / 1.86f, feet = y + h - 40;
    for (int k = 0; k < 4; k++) {
        const int r = across[k];
        const char * pick = cfg.band_pick[r], * who = !pick[0] || !strcmp(pick, "song") ? NULL : pick;
        const char * name = !strcmp(pick, "custom") ? cfg.rocker_name[r] : who ? res_band_title(who) ? res_band_title(who) : who : "The song's own";
        for (int i = 0; i < res.band_count && !who; i++)
            if (strncmp(res.band_names[i], roles[r], strlen(roles[r])) == 0)
                who = res.band_names[i];
        const float cx = x + 10 + cw * (k + 0.5f);
#ifndef __vita__
        // (loaded one after another, once the choice has rested here: going past it down the list costs nothing)
        if (since > 0.3 + 0.12 * k)
            menu_rocker(r, who, band_look(r), cx, feet - 1.02f * ppm, ppm, 0.3f, r == 2 ? 0.25f : r == 3 ? -0.25f : 0);
#else
        (void)since, (void)feet, (void)who, (void)ppm;
        font_draw(res.display, what[r], cx, y + h / 2 - 14, 26, RGBA(120, 130, 152, 255), ALIGN_CENTER);
#endif
        font_draw_fit(res.ui, name, cx, y + h - 34, 13, cw - 8, WHITE, ALIGN_CENTER);
        font_draw(res.ui, what[r], cx, y + h - 18, 11, STC_INFO_DIM, ALIGN_CENTER);
    }
}

// DOWNLOAD SONGS: how many there are, and the last ones to come in
static void side_library(float x, float y, float w, float h)
{
#ifdef GHV_PS5
    // Focus alone must not open song folders, decode artwork, or query mounted volumes.
    // Use only the metadata already loaded at startup, including after library changes.
    const float lw = 128, rx = x + lw + 18, rw = w - lw - 18;
    const int count = songs_count();
    char label[32];
    snprintf(label, sizeof(label), "%d", count);
    side_card(x, y, lw, h, "LIBRARY");
    font_draw_shrink(res.display, label, x + lw / 2, y + 48, 58, 0.5f, lw - 20, WHITE, ALIGN_CENTER);
    font_draw(res.ui, count == 1 ? "song" : "songs", x + lw / 2, y + 108, 15, STC_INFO, ALIGN_CENTER);
    side_card(rx, y, rw, h, "JUST IN");
    const Song *recent[5];
    int n = 0;
    for (int i = 0; i < count; ++i) {
        const Song *song = songs_get(i);
        if (!song) continue;
        int pos = n;
        while (pos && recent[pos - 1]->added < song->added) --pos;
        if (pos >= 5) continue;
        if (n < 5) ++n;
        for (int k = n - 1; k > pos; --k) recent[k] = recent[k - 1];
        recent[pos] = song;
    }
    if (!n)
        font_draw_fit(res.ui, "Nothing here yet: find some songs", rx + 14, y + 46, 15, rw - 28, STC_INFO, ALIGN_LEFT);
    for (int i = 0; i < n; ++i) {
        const float yy = y + 42 + i * fminf(34, (h - 50) / 5);
        font_draw_fit(res.ui, recent[i]->name, rx + 14, yy, 16, rw * 0.56f - 18, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, recent[i]->artist, rx + rw - 14, yy, 15, rw * 0.44f - 18, STC_INFO, ALIGN_RIGHT);
    }
#else
    static int newest[5], many;
    static double looked;
    static long long room = -1;
    if (screen_frames < 2 || now_s - looked > 3 || looked > now_s) {
        looked = now_s, many = 0, room = plat_free_bytes();
        for (int i = 0; i < songs_count(); i++) {
            int at = many < 5 ? many : 5;
            while (at > 0 && songs_get(newest[at - 1])->added < songs_get(i)->added)
                at--;
            if (at >= 5)
                continue;
            many += many < 5;
            for (int k = many - 1; k > at; k--)
                newest[k] = newest[k - 1];
            newest[at] = i;
        }
    }
    const float lw = 128, gap = 18, rx = x + lw + gap, rw = w - lw - gap, cov = fminf((rw - 28 - 4 * 8) / 5, h - 84);
    char t[64];
    side_card(x, y, lw, h, "LIBRARY");
    snprintf(t, sizeof(t), "%d", songs_count());
    font_draw_shrink(res.display, t, x + lw / 2, y + 48, 58, 0.5f, lw - 20, WHITE, ALIGN_CENTER);
    font_draw(res.ui, songs_count() == 1 ? "song" : "songs", x + lw / 2, y + 108, 15, STC_INFO, ALIGN_CENTER);
    if (room >= 0) {
        snprintf(t, sizeof(t), room >= (1LL << 30) ? "%.0f GB free" : "%.0f MB free", room >= (1LL << 30) ? room / 1073741824.0 : room / 1048576.0);
        font_draw_fit(res.ui, t, x + lw / 2, y + h - 26, 13, lw - 16, RGBA(170, 178, 196, 255), ALIGN_CENTER);
    }
    side_card(rx, y, rw, h, "JUST IN");
    if (!many)
        font_draw_fit(res.ui, "Nothing here yet: find some songs", rx + 14, y + 46, 15, rw - 28, RGBA(170, 178, 196, 255), ALIGN_LEFT);
    for (int k = 0; k < many; k++) {
        const Song * so = songs_get(newest[k]);
        if (!so)
            continue;
        const float cx = rx + 14 + k * ((rw - 28 - 5 * cov) / 4 + cov), cy = y + 42;
        Tex * th = thumb_get(so);
        gfx_rect(cx - 1, cy - 1, cov + 2, cov + 2, RGBA(60, 68, 86, 255));
        if (th)
            gfx_sprite(&(Sprite){th, 0, 0, 1, 1, cov, cov}, cx, cy, cov, cov, WHITE);
        else
            draw_cover(NULL, cx, cy, cov);
        draw_wrapped(so->name, cx, cy + cov + 6, 12, cov + 4, 2, RGBA(226, 230, 240, 255));
        font_draw_fit(res.ui, so->artist, cx, cy + cov + 36, 11, cov + 2, STC_INFO_DIM, ALIGN_LEFT);
    }
#endif
}

static void side_settings(float x, float y, float w, float h);
static void side_career(float x, float y, float w, float h);

// The main menu's cards (New): a song's (0 the last played, 1 today's) and who's playing
static void main_card(int card, float x, float y, float cw, float cards_h)
{
    side_card(x, y, cw, cards_h, card ? "DAILY SONG" : "LAST PLAYED");
    int si = card ? (songs_count() ? daily_pick() : -1) : (cfg.last_song[0] ? songs_find(cfg.last_song) : -1);
    const Song * cs = si >= 0 ? songs_get(si) : NULL;
    float cov = cards_h - 56, ty = y + 40;
    if (cov > cw * 0.45f)
        cov = cw * 0.45f;
    if (!cs) {
        // (nothing yet: the card laid out as a full one - a blank cover - so the two match)
        gfx_rect(x + 13, ty - 1, cov + 2, cov + 2, RGBA(52, 60, 78, 255));
        draw_cover(NULL, x + 14, ty, cov);
        font_draw_fit(res.ui, card ? "No songs yet" : "Nothing played yet", x + 14 + cov + 12, ty + 2, 15, cw - cov - 40,
                      RGBA(150, 158, 176, 255), ALIGN_LEFT);
        return;
    }
    Tex * th = thumb_get(cs);
    gfx_rect(x + 13, ty - 1, cov + 2, cov + 2, RGBA(60, 68, 86, 255));
    if (th)
        gfx_sprite(&(Sprite){th, 0, 0, 1, 1, cov, cov}, x + 14, ty, cov, cov, WHITE);
    else
        draw_cover(NULL, x + 14, ty, cov);
    float tx = x + 14 + cov + 12, tw = cw - cov - 38;
    ty += title_lines(cs->name, tx, ty - 2, 23, tw, WHITE) - 22;       // (what's under it goes down with a title of two lines)
    font_draw_fit(res.ui, cs->artist, tx, ty + 22, 14, tw, STC_INFO_DIM, ALIGN_LEFT);
    const Score * bs = &cs->best[first_part(cs)][cfg.last_diff];
    char line[64];
    if (card) {
        int st = daily_streak();
        snprintf(line, sizeof(line), daily_done_today() ? "Done today" : st ? "%d day streak" : "Not played today", st);
    } else if (bs->score)
        snprintf(line, sizeof(line), "Best %d", bs->score);
    else
        line[0] = 0;
    font_draw_fit(res.ui, line, tx, ty + 42, 13, tw, RGBA(170, 178, 196, 255), ALIGN_LEFT);
    if (bs->stars)
        draw_stars(bs->stars, tx, ty + 60, 14);
}

static void main_who(float x, float y, float w, float h)
{
    side_card(x, y, w, h, NULL);
    int me = player_current();
    draw_player_face(me, x + 14 + 28, y + 12, 56, true);
    font_draw_fit(res.display, player_name(me), x + 84, y + 10, 28, 200, WHITE, ALIGN_LEFT);
    font_draw_fit(res.ui, player_title_text(), x + 84, y + 44, 15, 200, STC_INFO, ALIGN_LEFT);
    int medals[4];
    medal_totals(medals);
    char line[64];
    const uint32_t kc = RGBA(170, 178, 196, 255), vc = RGBA(230, 233, 240, 255);
    float sx = x + w - 230;
    gfx_rect(sx - 14, y + 12, 1, h - 24, RGBA(52, 60, 78, 255));
    font_draw(res.ui, "Stars", sx, y + 12, 14, kc, ALIGN_LEFT);
    snprintf(line, sizeof(line), "%d", career.stars);
    font_draw(res.ui, line, x + w - 14, y + 12, 14, vc, ALIGN_RIGHT);
    font_draw(res.ui, "Medals", sx, y + 32, 14, kc, ALIGN_LEFT);
    snprintf(line, sizeof(line), "%d  /  %d  /  %d", medals[MEDAL_GOLD], medals[MEDAL_SILVER], medals[MEDAL_BRONZE]);
    font_draw(res.ui, line, x + w - 14, y + 32, 14, vc, ALIGN_RIGHT);
    font_draw(res.ui, "Library", sx, y + 52, 14, kc, ALIGN_LEFT);
    snprintf(line, sizeof(line), "%d song%s", songs_count(), songs_count() == 1 ? "" : "s");
    font_draw(res.ui, line, x + w - 14, y + 52, 14, vc, ALIGN_RIGHT);
}

// The same menu on a phone held upright, laid out for it: the list as wide as the screen, what the choice is under it,
// then the cards, down to the pad. It was the wide menu's left part with the right part's edge showing, cut off, and the
// rest of it repeated under it too small to read
static void main_upright(const char * head, const char * const * vl, const char * const * vw, const int * vid, int vn, int vat,
                         int daily, float below)
{
    const float x = 257, w = 446, foot = SCREEN_H + below - plat_menu_pad() - 10;
    menu_alone = true;
    menu_want0 = x, menu_want1 = x + w;
    gfx_2d_tall(below);
    stm_frame(x - 6, 4, w + 12, foot - 4, head);
    if (res.logo) {
        gfx_blend(BLEND_ADD);
        gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, x + w - 68, 9, 68, 44, WHITE);
        gfx_blend(BLEND_ALPHA);
    }
    const float gap = 9, y0 = 70;
    float bh = (foot - y0 - 70) / 6 - gap;      // (a short phone: the list and a line on the choice)
    bh = bh > 56 ? 56 : bh < 36 ? 36 : bh;
    static double anim_t, pop_t;
    static int anim_n = -1, pop_at = -1;
    static const char * anim_l;
    if (screen_frames == 0 || vn != anim_n || vl[0] != anim_l)
        anim_t = now_s, anim_n = vn, anim_l = vl[0];
    if (vat != pop_at)
        pop_t = now_s, pop_at = vat;
    float pk = (float)((now_s - pop_t) / 0.3), y = y0;
    stm_pop = 1 + 1.4f * (pk < 1 ? 1 - pk : 0);
    for (int k = 0; k < vn; k++, y += bh + gap) {
        float a = (float)((now_s - anim_t - k * 0.035) / 0.18);
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        tap_item(x + 6, y, w - 12, bh, k - vat);
        stm_button(x + 6 - 30 * (1 - a) * (1 - a) * (1 - a), y, w - 12, bh, vl[k], k == vat, bh * 0.56f);
        if (vid[k] == daily && songs_count()) {
            char d[32] = "";
            int st = daily_streak();
            if (daily_done_today())
                snprintf(d, sizeof(d), "DONE  %d", st);
            else if (st)
                snprintf(d, sizeof(d), "%d DAYS", st);
            font_draw(res.display, d, x + w - 22, y + (bh - 18) / 2, 18, daily_done_today() ? RGBA(120, 220, 130, 255) : STC_INFO, ALIGN_RIGHT);
        }
    }
    stm_pop = 1;
    y = y0 + 6 * (bh + gap) + 4;                // (a submenu's shorter list leaves the cards where they were)
    gfx_rect(x + 6, y, w - 12, 1, RGBA(46, 53, 69, 255));
    font_draw_fit(res.ui, vw[vat], x + 8, y + 12, 20, w - 16, STC_INFO, ALIGN_LEFT);
    y += 48;
    float left = foot - 12 - y;
    if (left >= 84) {
        float ph = 80, ch = left - ph - 14;
        if (ch >= 104) {
            ch = ch > 150 ? 150 : ch;
            float cw = (w - 12 - 12) / 2;
            for (int card = 0; card < 2; card++)
                main_card(card, x + 6 + card * (cw + 12), y, cw, ch);
        }
        main_who(x + 6, foot - 12 - ph, w - 12, ph);
    }
    gfx_2d();
}

// (not in a test, which drives the menus as they are: GHV_SETUP=1 there)
static bool setup_wanted(void)
{
    if (getenv("GHV_SETUP"))
        return true;
    return !getenv("GHV_SCRIPT") && !getenv("GHV_SONG") && !getenv("GHV_SCREEN") && !getenv("GHV_FIXED");
}

static void main_menu(void)
{
    run_ready = false;
    duo_armed = quad_armed = false;     // (local players last till the main menu)
    for (int k = 0; k < 4; k++)
        lobby_join[k].in = false;
    static int offered;                 // the build last put up: a newer one found later is offered too
    if (!cfg.setup && setup_wanted()) {
        setup_begin(false);             // (nobody's been asked yet)
        return;
    }
    menu_music();
    if (!cfg.no_updates)
        update_check(gap_s > 60);       // back from sleep: the Wi-Fi's up again, and builds may have come out
    const char * news = update_news();
    if (news)
        say(news);
    if (!cfg.no_updates && update_state() == UP_AVAILABLE && offered != update_version()) {
        offered = update_version();
        go(S_UPDATE);
        return;
    }
    static const char * items[] = {"QUICKPLAY", "ARCADE", "DAILY SONG", "TOUR", "PLAY NEARBY", "DOWNLOAD SONGS", "OPTIONS", "CALIBRATE", "CAREER", "ROCKERS",
#ifdef __EMSCRIPTEN__
                                   "GET THE GAME",        // (a page can't be quit: the installed game for this system instead)
#else
                                   "EXIT",
#endif
                                   "HOST A ROOM", "JOIN WITH A CODE"};
    enum { M_QUICK, M_ARCADE, M_DAILY, M_TOUR, M_TOGETHER, M_DOWNLOAD, M_OPTIONS, M_CALIBRATE, M_CAREER, M_ROCKERS, M_EXIT, M_HOST, M_CODE };
    const int n = 13;
    // A short top level, each heading opening its own submenu (the user: "there should be sub menus"): PLAY (Quickplay,
    // Tour, Arcade, the daily song), ONLINE, YOUR BAND (Rockers, Career), DOWNLOAD SONGS, SETTINGS (Options, Calibrate),
    // EXIT. menu_index stays an M_ value, so whatever comes back to OPTIONS or CAREER by its number lands on it - in its
    // submenu, open
    enum { T_PLAY, T_ONLINE, T_BAND, T_DOWNLOAD, T_SETTINGS, T_EXIT, T_N };
    static const char * const top_name[T_N] = {"PLAY", "ONLINE", "YOUR BAND", "DOWNLOAD SONGS", "SETTINGS",
#ifdef __EMSCRIPTEN__
                                               "GET THE GAME"};
#else
                                               "EXIT"};
#endif
    static const char * const top_what[T_N] = {"Quickplay, the Tour, Arcade and the daily song", "Nearby, or a room anywhere: up to four players",
                                               "Your rockers and your career", "Find and add songs", "Options and calibration",
                                               "See you on stage"};
    static const int top_leaf[T_N] = {-1, -1, -1, M_DOWNLOAD, -1, M_EXIT};
    // (ONLINE a submenu too, the user: "more stuff on online": nearby, hosting a room, joining one by its code)
    static const int top_sub[T_N] = {0, 3, 1, -1, 2, -1};
    static const int sub_items[4][4] = {{M_QUICK, M_TOUR, M_ARCADE, M_DAILY}, {M_ROCKERS, M_CAREER, -1, -1}, {M_OPTIONS, M_CALIBRATE, -1, -1},
                                        {M_TOGETHER, M_HOST, M_CODE, -1}};
    static const int sub_n[4] = {4, 2, 2, 3}, sub_top[4] = {T_PLAY, T_BAND, T_SETTINGS, T_ONLINE};
    static int open = -1, top_sel = 0;
    if (screen_frames == 0) {
        // arriving: from the title at the top; back from somewhere, where it was (its submenu open on it)
        open = -1;
        top_sel = 0;
        if (screen_before != S_TITLE) {
            for (int g = 0; g < 4; g++)
                for (int k = 0; k < sub_n[g]; k++)
                    if (sub_items[g][k] == menu_index)
                        open = g, top_sel = sub_top[g];
            for (int t = 0; t < T_N; t++)
                if (top_leaf[t] == menu_index)
                    top_sel = t;
        }
    }
    // what's on the list now
    int vn = 0, vat = 0, vid[T_N];
    const char * vl[T_N], * vw[T_N];
    if (open < 0) {
        for (int t = 0; t < T_N; t++)
            vl[vn] = top_name[t], vw[vn] = top_what[t], vid[vn++] = top_leaf[t];
        vat = top_sel;
    } else {
        for (int k = 0; k < sub_n[open]; k++) {
            int m = sub_items[open][k];
            vl[vn] = items[m], vw[vn] = "", vid[vn++] = m;
            if (m == menu_index)
                vat = k;
        }
    }
    arcade_mode = false;                // (ARCADE sets it again: the songs from it are Arcade till the main menu)
    if (repeat & (BTN_UP | BTN_DOWN)) {
        vat = (vat + (repeat & BTN_UP ? vn - 1 : 1)) % vn;
        if (open < 0)
            top_sel = vat;
        else
            menu_index = vid[vat];
        ui_sound(SND_UI_MOVE);
    }
    if (open < 0)
        menu_index = top_leaf[top_sel] >= 0 ? top_leaf[top_sel] : sub_items[top_sub[top_sel]][0];
    if (pressed & BTN_SELECT) {
        ui_sound(SND_UI_SELECT);
        players_row = player_current();
        go(S_PLAYERS);
        return;
    }
    if ((pressed & BTN_CIRCLE) && open >= 0) {
        // out of the submenu, back on its heading
        ui_sound(SND_UI_BACK);
        top_sel = sub_top[open];
        open = -1;
        vn = 0;                         // (the list is redrawn as the top level next frame)
    } else if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        go(S_TITLE);
    } else if ((pressed & BTN_CROSS) && open < 0 && top_sub[top_sel] >= 0) {
        // a heading: its submenu opens, on its first
        ui_sound(SND_UI_SELECT);
        open = top_sub[top_sel];
        menu_index = sub_items[open][0];
        vn = 0;
    } else if (pressed & BTN_CROSS) {
        ui_sound(SND_UI_SELECT);
        int which = menu_index;
        if (which == M_QUICK || which == M_ARCADE) {
            arcade_mode = which == M_ARCADE;
            go(songs_count() ? S_SONGS : S_EMPTY);
        }
        else if (which == M_DAILY) {
            int k = daily_pick();
            if (k < 0)
                go(S_EMPTY);
            else {
                sel = k;
                sel_t = now_s;
                menu_music_stop();
                open_select(songs_get(k));
            }
        } else if (which == M_TOUR)
            run_online = false, rogue_enter();                  // (a run, Stage Tour's way; the old gig-by-gig tour is retired from the menu)
        else if (which == M_TOGETHER || which == M_HOST || which == M_CODE) {
            mp_row = 0;
            mp_go = which == M_HOST ? 1 : which == M_CODE ? 2 : 0;
            go(S_MULTI);
        }
        else if (which == M_DOWNLOAD)
            go(S_DOWNLOAD);
        else if (which == M_OPTIONS) {
            options_from = S_MAIN;
            go(S_OPTIONS);
        } else if (which == M_CALIBRATE) {
            calib_count = 0;
            calib_playing = false;
            calib_start_video = false;      // the sound first; Square (or the pad's button) turns to the screen
            calib_fresh = true;
            calib_from = S_MAIN;
            go(S_CALIBRATE);
        } else if (which == M_CAREER)
            go(S_CAREER);
        else if (which == M_ROCKERS)
            go(S_ROCKERS);
        else {
#ifdef __EMSCRIPTEN__
            // the browser: this system's own build, downloaded (it updates itself once installed)
            static char got[160];
            int k = EM_ASM_INT({
                var R = "https:" + "//github.com/davirazuk/ghvita/releases/";
                var u = navigator.userAgent || "";
                var plat = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";
                var o = 0;
                var url = "";
                if (/PlayStation Vita/i.test(u)) { o = 4; url = R + "latest/download/GHVita.vpk"; }
                else if (/Android/i.test(u)) { o = 3; url = R + "download/android/GHVita-android.apk"; }
                else if (/Win/i.test(plat) || /Windows/i.test(u)) { o = 1; url = R + "download/windows/GHVita-windows.zip"; }
                else if (/iPhone|iPad|iPod|Mac/i.test(plat + " " + u)) { o = 0; }
                else if (/Linux|X11|CrOS/i.test(plat + " " + u)) { o = 2; url = R + "download/linux/GHVita-x86_64.AppImage"; }
                if (url) { try { var a = document.createElement("a"); a.href = url; a.rel = "noopener"; document.body.appendChild(a); a.click(); a.remove(); } catch (e) { window.location.href = url; } }
                return o;
            });
            static const char * const sys[5] = {NULL, "Windows", "Linux", "Android", "the PS Vita"};
            if (k > 0 && k < 5)
                snprintf(got, sizeof(got), "Downloading Stage Dive for %s. Installed, it updates itself.", sys[k]);
            else
                snprintf(got, sizeof(got), "No build for this system yet: Windows, Linux, Android and the PS Vita. Keep playing here!");
            say(got);
#else
            band3d_quit();
            audio_quit();
            disc_songs_stop();          // (the disc's songs being made: it wrote on through the shutdown and crashed)
            plat_quit();
            // (ended at once: a thread still at work - a song search, a cover download - ran into the libraries as exit()
            // took them down, and the game crashed on its way out)
            fflush(NULL);
            _Exit(0);
#endif
        }
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    bool stage = menu_wt_stage() && wt_stage_draw();    // (tests only: World Tour's soundcheck set)
    static const char * const what[13] = {
        [M_QUICK] = "Play one instrument part on its own chart", [M_ARCADE] = "The whole band in one chart, on four or five lanes",
        [M_DAILY] = "One song a day: keep the streak going", [M_TOUR] = "15 shows, pedals and bosses: one bad show ends it",
        [M_TOGETHER] = "Play with someone on another device", [M_DOWNLOAD] = "Find and add songs",
        [M_OPTIONS] = "Gameplay, controls, the look, the sound", [M_CALIBRATE] = "Line the notes up with what you hear and see",
        [M_CAREER] = "Your stars, medals and records", [M_ROCKERS] = "Pick and dress your band",
        [M_EXIT] = "See you on stage", [M_HOST] = "Open a room and give its code to up to three friends, anywhere",
        [M_CODE] = "Type the room code a friend gave you"};
    // the list as this frame's input left it
    vn = vat = 0;
    if (open < 0) {
        for (int t = 0; t < T_N; t++)
            vl[vn] = top_name[t], vw[vn] = top_what[t], vid[vn++] = top_leaf[t];
        vat = top_sel;
    } else
        for (int k = 0; k < sub_n[open]; k++) {
            int m = sub_items[open][k];
            vl[vn] = items[m], vw[vn] = what[m], vid[vn++] = m;
            if (m == menu_index)
                vat = k;
        }
    if (ui_new() && !stage) {
        // The new style's main menu, on one grid (the user: "off grid stuff", the right side and the ground): the frame,
        // 18 px of padding everywhere inside it; the left column's buttons fill the content's height exactly; the right
        // column's title row starts on the first button's top, two song cards under it (the last played, the daily
        // song), the player's card across the column's foot ending on the last button's bottom. The game's mark small
        // in the header; no rocker standing in the middle of it
        menu_back(WHITE);
        const float fx = 22, fy = 34, fw = SCREEN_W - 44, fh = SCREEN_H - 78, pad = 18;
        char head[80];
        if (open < 0)
            snprintf(head, sizeof(head), "Main Menu");
        else
            snprintf(head, sizeof(head), "Main Menu / %s", top_name[sub_top[open]]);
        float ubx, ubw, ubelow = touch_only ? plat_menu_band(&ubx, &ubw) : 0;
        if (ubelow > 60) {
            main_upright(head, vl, vw, vid, vn, vat, M_DAILY, ubelow);
            draw_toast();
            char whob[64];
            snprintf(whob, sizeof(whob), "Player: %s", player_name(player_current()));
            const char * help[] = {"btn_cross", "Choose", "btn_circle", "Back", "btn_select", whob};
            help_bar(help, 6);
            gfx_end();
            return;
        }
        stm_frame(fx, fy, fw, fh, head);
        if (res.logo) {
            gfx_blend(BLEND_ADD);
            gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, fx + fw - 16 - 68, fy + 5, 68, 44, WHITE);
            gfx_blend(BLEND_ALPHA);
        }
        const float c0 = fy + 52 + pad, c1 = fy + fh - pad;           // the content's top and foot
        const float lx0 = fx + pad, lw = 330, rx0 = lx0 + lw + pad * 2, rx1 = fx + fw - pad, rw = rx1 - rx0;
        gfx_rect(lx0 + lw + pad, fy + 53, 1, fh - 53, RGBA(46, 53, 69, 255));
        // the buttons: six fill the column; a submenu's fewer keep the same size, from the top
        {
            const float gap = 10, bh = (c1 - c0 - (T_N - 1) * gap) / T_N;
            float y = c0;
            // (animated: as the menu or a submenu opens its buttons slide in from the left one after another; the
            // chosen one's glow flares a moment as the choice moves onto it)
            static double anim_t, pop_t;
            static int anim_open = -2, pop_at = -1;
            if (screen_frames > 0 && open != anim_open)
                mix_t = now_s;
            if (screen_frames == 0 || open != anim_open)
                anim_t = now_s, anim_open = open;
            if (vat != pop_at)
                pop_t = now_s, pop_at = vat;
            float pk = (float)((now_s - pop_t) / 0.3);
            stm_pop = 1 + 1.4f * (pk < 1 ? 1 - pk : 0);
            for (int k = 0; k < vn; k++) {
                bool on = k == vat;
                float a = (float)((now_s - anim_t - k * 0.035) / 0.18);
                a = a < 0 ? 0 : a > 1 ? 1 : a;
                float dx = -30 * (1 - a) * (1 - a) * (1 - a);
                tap_item(lx0, y, lw, bh, k - vat);
                stm_button(lx0 + dx, y, lw, bh, vl[k], on, bh * 0.56f);
                if (vid[k] == M_DAILY && songs_count()) {
                    char d[32] = "";
                    int st = daily_streak();
                    if (daily_done_today())
                        snprintf(d, sizeof(d), "DONE  %d", st);
                    else if (st)
                        snprintf(d, sizeof(d), "%d DAY STREAK", st);
                    font_draw(res.display, d, lx0 + lw - 14, y + (bh - 16) / 2, 16,
                              daily_done_today() ? RGBA(120, 220, 130, 255) : STC_INFO, ALIGN_RIGHT);
                }
                y += bh + gap;
            }
            stm_pop = 1;
        }
        // the title row (easing in as the choice changes: a short slide from the right, fading up)
        {
            static int t_at = -1, t_open = -2;
            static double t_t;
            if (vat != t_at || open != t_open)
                t_at = vat, t_open = open, t_t = now_s;
            float tk = (float)((now_s - t_t) / 0.22);
            tk = tk < 0 ? 0 : tk > 1 ? 1 : tk;
            float tdx = 18 * (1 - tk) * (1 - tk);
            int ta = (int)(255 * (0.25f + 0.75f * tk));
            char up[64];
            upper(up, sizeof(up), vl[vat]);
            font_draw(res.display, up, rx0 + tdx, c0 - 6, 46, RGBA(255, 255, 255, ta), ALIGN_LEFT);
            font_draw_fit(res.ui, vw[vat], rx0 + tdx * 1.4f, c0 + 44, 15, rw, (STC_INFO & 0x00FFFFFFu) | ((uint32_t)ta << 24), ALIGN_LEFT);
            if (open < 0 && top_sub[vat] >= 0) {
                float ix = rx0;
                for (int k = 0; k < sub_n[top_sub[vat]]; k++) {
                    char iu[48];
                    upper(iu, sizeof(iu), items[sub_items[top_sub[vat]][k]]);
                    float iw = font_width(res.display, iu, 16);
                    gfx_rect(ix, c0 + 68, iw + 16, 22, RGBA(46, 51, 64, 255));
                    gfx_rect(ix + 1, c0 + 69, iw + 14, 20, RGBA(20, 23, 31, 255));
                    font_draw(res.display, iu, ix + 8, c0 + 71, 16, RGBA(200, 205, 216, 255), ALIGN_LEFT);
                    ix += iw + 24;
                }
            }
        }
        // two song cards: the last one played and today's
        // (and, for what isn't a song: the ways to play together, the band, what's come in, how it's set, how it's gone)
        thumb_loads = 0;                // (a cover a frame may be read, as in the song list: nothing set it back here, and there never were any)
        const float pc_h = 80, cards_y = c0 + 104, cards_h = c1 - pc_h - pad - cards_y, cw = (rw - pad) / 2;
        const int on = open < 0 ? vat : sub_top[open];
        static int on_was = -1;
        static double on_t;
        const int side = on == T_BAND && open >= 0 && menu_index == M_CAREER ? 100 : on;
        if (side != on_was || screen_frames == 0)
            on_was = side, on_t = now_s;
        const float sk = (float)((now_s - on_t) / 0.25);
        const bool settling = now_s - screen_t > 0.4 && sk < 1;      // (the screen's own coming in has done)
        if (settling)
            gfx_enter(16 * (1 - sk) * (1 - sk), 1, 0.2f + 0.8f * sk, true);
        if (side == T_ONLINE)
            side_modes(rx0, cards_y, rw, cards_h);
        else if (side == T_BAND)
            side_band(rx0, cards_y, rw, cards_h, now_s - on_t);
        else if (side == T_DOWNLOAD)
            side_library(rx0, cards_y, rw, cards_h);
        else if (side == T_SETTINGS)
            side_settings(rx0, cards_y, rw, cards_h);
        else if (side == 100)
            side_career(rx0, cards_y, rw, cards_h);
        else
            for (int card = 0; card < 2; card++)
                main_card(card, rx0 + card * (cw + pad), cards_y, cw, cards_h);
        if (settling)
            gfx_enter(0, 1, 1, true);
        main_who(rx0, c1 - pc_h, rw, pc_h);
        {
            char b[200];
            snprintf(b, sizeof(b), "Stage Dive build %d", GHV_BUILD);
            font_draw(res.ui, b, SCREEN_W - 22, SCREEN_H - 30, 11, RGBA(150, 160, 180, 150), ALIGN_RIGHT);
        }
        status_corner();
        char now[160], t[200];
        dl_now(now, sizeof(now));
        if (now[0]) {
            snprintf(t, sizeof(t), "Downloading %s", now);
            font_draw_fit(res.ui, t, rx0, c0 + 96, 13, rw, STC_INFO, ALIGN_LEFT);
        }
        draw_toast();
        char whob[64];
        snprintf(whob, sizeof(whob), "Player: %s", player_name(player_current()));
        const char * help[] = {"btn_cross", "Choose", "btn_circle", "Back", "btn_select", whob};
        help_bar(help, 6);
        gfx_end();
        return;
    }
    if (!stage)
        menu_back(RGBA(255, 255, 255, 255));    // (each style's own ground: Stage Tour's navy, Guitar Hero's framed wall)
    if (!stage) {
        // two stage lights drifting over the wall, in Stage Dive's gold and red (over all of the wall: on a screen wider than the picture they were cut off at its edge, a straight line down the bricks)
        const Sprite * glow = atlas_get(res.game, "glow");
        float t = (float)now_s;
        gfx_over(true, true);
        gfx_2d();
        gfx_blend(BLEND_ADD);
        for (int k = 0; k < 2; k++) {
            float x = SCREEN_W / 2 + sinf(t * (0.23f + k * 0.11f) + k * 2.4f) * 380;
            float y = 220 + sinf(t * (0.31f + k * 0.07f) + k) * 120, r = 260 + 40 * sinf(t * 0.5f + k);
            gfx_sprite(glow, x - r, y - r, r * 2, r * 2, k ? RGBA(220, 45, 30, 150) : RGBA(255, 175, 55, 150));
        }
        gfx_blend(BLEND_ALPHA);
        gfx_over(false, false);
        gfx_2d();
    }
    // the guitarist the player picked (or Stage Dive's first), playing in the middle of the screen
    {
        const char * who = cfg.band_pick[2][0] ? cfg.band_pick[2] : NULL;
        for (int i = 0; i < res.band_count && !who; i++)
            if (strncmp(res.band_names[i], "guitarist", 9) == 0)
                who = res.band_names[i];
        if (!stage)                     // (World Tour's main menu has none: create_main_menu lets every character go)
            menu_rocker(2, who, band_look(2), 575, 276, 204, 0.5f, 0);
    }
    if (res.logo && !stage) {           // Stage Dive's own mark, one game's identity on every device
        gfx_blend(BLEND_ADD);           // (its black ground gone into the wall, not a black card over it)
        gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, 28, 10, 216, 139, WHITE);
        gfx_blend(BLEND_ALPHA);
        gfx_rect(28, 153, 216, 3, RGBA(215, 40, 25, 255));
    }
    // The list down the left, in the game's own black, red and gold: no box, the choice big on a wedge of stage light
    // cut on the slant, the rest smaller and waiting. (World Tour's leather and ribbon were a second game's furniture
    // under this one's name: the user: "inconsistent naming and branding".)
    // World Tour's own list (guitar_main_menu.qb): no box, each word on its own step out from a middle line (its
    // container_pos offsets), 200 grey till chosen, the chosen one in its fire face
    // (on World Tour's 1280 x 720 page: from (640, 100) down 85 a word, each stepped -160, 0, 20, -60, 0, -40, 0, -40;
    // here on our 960 x 544 page, its ten words closer together to fit)
    // On the set's own page (seen from its camera it's a quarter of the screen) the words came out 14 px high, a
    // crowd's hand over the last of them (the user: "the menu could use work"): flat over the set's right half instead,
    // as big as World Tour's own read on its screen, its steps kept, a dark breath behind the column
    static const float stagger[11] = {-72, -36, 0, 9, -27, 0, -18, 0, -18, 6, -9};
    float mid = SCREEN_W * 0.68f, top = 46, step = n > 1 ? fminf(64, (SCREEN_H - 190 - top) / (n - 1)) : 64;
    float page[16], H[9];
    // On the set's page, as World Tour prints it (its Xbox 360 footage, set beside ours: the words big, packed, the
    // page's slant on them, the chosen one the same size in its fire face). It writes them on its 1280 x 720 page 85
    // apart from (640, 100): the whole page. The old try wrote ours 34 apart on our page and they came out 14 px high
    bool on_page = stage && wt_page_matrix(page, H);
#ifndef __vita__
    if (getenv("GHV_MENUFLAT"))
        on_page = false;                // tests: flat over the set, as before
#endif
    static const float wt_stagger[11] = {-120, -60, 0, 15, -45, 0, -30, 0, -30, 15, -15};    // (its steps, x 0.75)
    if (on_page) {
        mid = SCREEN_W * 0.5f;
        top = 100 * 0.75f;
        top = 34;
        step = n > 1 ? fminf(85 * 0.75f, (SCREEN_H + 30 - top) / (n - 1)) : 64;   // (our ten: a little past the page's foot)
    }
    if (stage && !on_page) {
        const Sprite * glow = atlas_get(res.game, "glow");
        gfx_sprite(glow, mid - 260, top - 80, 520, step * (n - 1) + 170, RGBA(0, 0, 0, 200));
    }
    if (stage) {
        Font * fire = res.fire ? res.fire : res.title;
        for (int i = 0; i < n; i++) {
            float y = top + i * step, x = mid + (on_page ? wt_stagger[i] : stagger[i]);
            bool on = i == menu_index;
            if (on_page) {
                // where the word lands on the screen, to touch
                float x0, y0, x1, y1, x2, y2, x3, y3;
                wt_page_point(H, x - 260, y - 8, &x0, &y0);
                wt_page_point(H, x + 260, y - 8, &x1, &y1);
                wt_page_point(H, x + 260, y + step - 8, &x2, &y2);
                wt_page_point(H, x - 260, y + step - 8, &x3, &y3);
                float lx = fminf(fminf(x0, x1), fminf(x2, x3)), rx = fmaxf(fmaxf(x0, x1), fmaxf(x2, x3));
                float ty = fminf(fminf(y0, y1), fminf(y2, y3)), by = fmaxf(fmaxf(y0, y1), fmaxf(y2, y3));
                tap_item(lx, ty, rx - lx, by - ty, i - menu_index);
                gfx_2d_matrix(page);
            } else
                tap_item(mid - 220, y - step / 2, 440, step, i - menu_index);
            if (on && on_page)
                font_draw_shadow(fire, items[i], x, y - step * 0.3f, step * 1.75f, WHITE, ALIGN_CENTER);  // (its size)
            else if (on) {
                // a dark breath behind it, as World Tour's lit words sit on its dim set
                const Sprite * glow = atlas_get(res.game, "glow");
                float big = 40, wb = font_width(fire, items[i], big);
                gfx_sprite(glow, x - wb * 0.75f, y - 30, wb * 1.5f, big * 2.25f, RGBA(0, 0, 0, 170));
                font_draw_shadow(fire, items[i], x, y - 8, big, WHITE, ALIGN_CENTER);
            } else
                font_draw_shadow(TITLE_FONT, items[i], x, y - (on_page ? step * 0.3f : 0), on_page ? step * 1.6f : 27, RGBA(225, 225, 225, 255), ALIGN_CENTER);
            if (i == M_DAILY && songs_count()) {
                char d[32] = "";
                int st = daily_streak();
                if (daily_done_today())
                    snprintf(d, sizeof(d), "done  %d day%s", st, st == 1 ? "" : "s");
                else if (st)
                    snprintf(d, sizeof(d), "%d day streak", st);
                font_draw_shadow(res.ui, d, x + font_width(on ? fire : TITLE_FONT, items[i], on ? (on_page ? 58 : 40) : (on_page ? 42 : 27)) / 2 + 14,
                                 y + 10, on_page ? 24 : 18,
                                 daily_done_today() ? RGBA(130, 230, 130, 255) : RGBA(255, 220, 150, 255), ALIGN_LEFT);
            }
        }
        if (on_page)
            gfx_2d();
    }
    if (!stage) {
        // a soft darkening under the list, so the wall's graffiti doesn't fight the words (no box: it fades out)
        const float uvq[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const float pq[4][3] = {{0, 172, 0}, {470, 172, 0}, {470, 500, 0}, {0, 500, 0}};
        const uint32_t cq[4] = {RGBA(0, 0, 0, 110), RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 110)};
        gfx_tex(NULL);
        gfx_quad(pq, uvq, cq);
        // (and as dark from there to the edge of a screen wider than the picture: it stopped on a straight line down the wall)
        gfx_over(true, true);
        if (gfx_over_x() > 0) {
            gfx_2d();
            gfx_rect(-gfx_over_x(), 172, gfx_over_x(), 328, RGBA(0, 0, 0, 110));
        }
        gfx_over(false, false);
        gfx_2d();
    }
    {
        // the list in its groups: each word in the title face, the chosen one bigger on its wedge of stage light with a
        // line under it saying what it is
        float y = 170;
        const float big = 42, small = 32, rest = 42, tall = 66;    // (it filled a third of the wall's height at 26 px)
        if (open >= 0) {
            // the heading it opened from, small over the submenu
            font_draw_shadow(TITLE_FONT, top_name[sub_top[open]], 46, y - 6, 22, RGBA(255, 200, 90, 255), ALIGN_LEFT);
            y += 30;
        }
        for (int k = 0; k < vn; k++) {
            const char * label = vl[k], * desc = vw[k];
            bool on = k == vat;
            float rh = on ? tall : rest;
            tap_item(8, y - 2, 430, rh, k - vat);
            if (on) {
                // (the wedge reaches past both the word and the line under it)
                float w = fmaxf(font_width(TITLE_FONT, label, big), font_width(res.ui, desc, 16)) + 104;
                float b = 0.85f + 0.15f * sinf((float)now_s * 5);
                const float uvq[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                const float pq[4][3] = {{0, y - 4, 0}, {w, y - 4, 0}, {w - 40, y + 60, 0}, {0, y + 60, 0}};
                uint32_t c0 = RGBA(214, 120, 30, (int)(240 * b)), c1 = RGBA(150, 18, 14, (int)(190 * b));
                const uint32_t cq[4] = {c0, c1, c1, c0};
                gfx_tex(NULL);
                gfx_quad(pq, uvq, cq);
                gfx_rect(0, y - 4, 5, 64, RGBA(255, 226, 150, 255));
                gfx_rect(0, y + 58, w - 40, 2, RGBA(255, 235, 175, 240));
            }
            font_draw_shadow(TITLE_FONT, label, on ? 50 : 46, on ? y - 6 : y, on ? big : small,
                             on ? RGBA(255, 250, 235, 255) : RGBA(226, 204, 168, 255), ALIGN_LEFT);
            if (on)
                font_draw_shadow(res.ui, desc, 52, y + 37, 16, RGBA(255, 240, 214, 255), ALIGN_LEFT);
            if (vid[k] == M_DAILY && songs_count()) {
                // a tick once it's done today, else the streak waiting on it
                char d[32] = "";
                int st = daily_streak();
                if (daily_done_today())
                    snprintf(d, sizeof(d), "done  %d day%s", st, st == 1 ? "" : "s");
                else if (st)
                    snprintf(d, sizeof(d), "%d day streak", st);
                font_draw_shadow(res.ui, d, (on ? 50 + font_width(TITLE_FONT, label, big) : 46 + font_width(TITLE_FONT, label, small)) + 14,
                                 y + 10, 16, daily_done_today() ? RGBA(130, 230, 130, 255) : RGBA(255, 220, 150, 255), ALIGN_LEFT);
            }
            y += rh + 2;
        }
    }
    if (menu_index == M_DAILY && songs_count()) {
        // today's song: its cover over the logo's corner, its name under
        const Song * ds = songs_get(daily_pick());
        Tex * th = thumb_get(ds);
        // (on World Tour's set: low on the left, clear of its page and its logo)
        const float cx = stage ? 24 : 790, cy = stage ? 296 : 150;
        if (th) {
            gfx_rect(cx, cy, 128, 128, RGBA(0, 0, 0, 200));
            gfx_sprite(&(Sprite){th, 0, 0, 1, 1, 120, 120}, cx + 4, cy + 4, 120, 120, WHITE);
            gfx_rect(cx, cy, 128, 2, RGBA(255, 210, 90, 255));
        }
        char d[240];
        snprintf(d, sizeof(d), "Today: %s - %s", ds->name, ds->artist);
        if (stage)
            font_draw_fit(res.ui, d, cx, cy + 134, 20, 380, RGBA(255, 230, 160, 255), ALIGN_LEFT);
        else
            font_draw_fit(res.ui, d, cx + 64, cy + 136, 17, 300, RGBA(255, 230, 160, 255), ALIGN_CENTER);
    }
    // who's playing: their card, their rank, their stars and medals (not on World Tour's own set: its main menu is the
    // logo, the page and the band, nothing else - its footage; who's playing stays in the hints at the foot)
    if (!stage) {
        const float x = 650, y = 382, w = 298, h = 96;
        if (ui_new()) {
            panel(x, y, w, h);
            gfx_rect(x + 8, y + 10, 3, h - 20, STC_TICK);
        } else {
            gfx_card(x, y, w, h, 10, RGBA(34, 24, 18, 225), RGBA(10, 7, 6, 235), RGBA(255, 210, 120, 150));
            gfx_round_rect(x + 8, y + 10, 3, h - 20, 1.5f, RGBA(255, 200, 80, 255), RGBA(200, 40, 25, 255));
        }
        int me = player_current();
        draw_player_face(me, x + 48, y + 8, 80, true);
        font_draw_fit(TITLE_FONT, player_name(me), x + 100, y + 10, 30, 190, ui_new() ? WHITE : RGBA(255, 225, 150, 255), ALIGN_LEFT);
        char line[96];
        snprintf(line, sizeof(line), "%s   %d stars", player_title_text(), career.stars);
        font_draw_fit(res.ui, line, x + 100, y + 46, 16, 190, RGBA(215, 210, 200, 255), ALIGN_LEFT);
        int medals[4];
        medal_totals(medals);
        for (int m = MEDAL_GOLD, k = 0; m >= MEDAL_BRONZE; m--, k++) {
            float mx = x + 108 + k * 44;
            draw_medal(m, mx, y + 80, 9);
            snprintf(line, sizeof(line), "%d", medals[m]);
            font_draw(res.ui, line, mx + 14, y + 70, 18, medal_cols[m], ALIGN_LEFT);
        }
        snprintf(line, sizeof(line), "%d/%d", achieve_unlocked(), achieve_count());
        font_draw(res.ui, line, x + w - 14, y + 70, 18, RGBA(255, 210, 90, 255), ALIGN_RIGHT);
    }
    char t[200], now[160];
    snprintf(t, sizeof(t), "%d %s", songs_count(), songs_count() == 1 ? "song" : "songs");
    if (!stage)
        font_draw_shadow(res.ui, t, 252, 145, 13, RGBA(220, 215, 205, 200), ALIGN_LEFT);
    // which build this is: a card can quietly keep an old one
    {
        char b[200];
        snprintf(b, sizeof(b), "Stage Dive build %d  (%s)", GHV_BUILD, __DATE__);
        if (stage)
            font_draw(res.ui, b, SCREEN_W - 12, 500, 12, RGBA(220, 200, 170, 110), ALIGN_RIGHT);   // (faint: it's ours)
        else
            font_draw(res.ui, b, SCREEN_W - 20, 484, 12, RGBA(220, 200, 170, 150), ALIGN_RIGHT);
#ifdef __ANDROID__
        // what the phone's updater last found (GHVitaActivity writes it): said where it can't be missed
        static double read_t = -10;
        static char state[160];
        if (now_s - read_t > 2) {
            read_t = now_s;
            char path[400];
            snprintf(path, sizeof(path), "%supdate_state.txt", plat_data_dir());
            FILE * f = fopen(path, "r");
            state[0] = 0;
            if (f) {
                if (!fgets(state, sizeof(state), f))
                    state[0] = 0;
                fclose(f);
                state[strcspn(state, "\r\n")] = 0;
            }
        }
        if (state[0])
            font_draw_fit(res.ui, state, SCREEN_W - 20, 468, 18, 560, RGBA(255, 224, 145, 245), ALIGN_RIGHT);
#endif
    }
    status_corner();
    dl_now(now, sizeof(now));
    if (now[0]) {
        snprintf(t, sizeof(t), "Downloading %s", now);
        font_draw_fit(res.ui, t, 190, 472, 20, 740, RGBA(255, 218, 135, 255), ALIGN_LEFT);
    }
    draw_toast();
    char who[64];
    snprintf(who, sizeof(who), "Player: %s", player_name(player_current()));
    const char * help[] = {"btn_cross", "Choose", "btn_circle", "Back", "btn_select", who};
    help_bar(help, 6);
    gfx_end();
}

static void empty_screen(void)
{
    if (pressed & (BTN_CIRCLE | BTN_CROSS)) {
        ui_sound(SND_UI_BACK);
        go(S_MAIN);
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("NO SONGS");
    panel(60, 120, 840, 330);
    char folder[500];
    snprintf(folder, sizeof(folder), "%ssongs/", plat_data_dir());
#ifdef GHV_PS5
    // (where it is to somebody with an FTP program: the game sees its own folder by another name)
#ifndef GHV_TITLE
#define GHV_TITLE "PPSA99477"
#endif
    if (songs_drive() && !cfg.songs_here)
        snprintf(folder, sizeof(folder), "%s/", songs_dir());       // (a drive has the same name inside and out)
    else if (!strncmp(plat_data_dir(), "/app0/", 6) || getenv("GHV_MORE_SONGS"))
        snprintf(folder, sizeof(folder), "/data/homebrew/" GHV_TITLE "/data/songs/");
#endif
    const char * const lines[] = {
#ifdef __ANDROID__
        "There are no songs on this phone yet.",
        "",
        "Get some with DOWNLOAD SONGS on the main menu,",
        "or copy Clone Hero song folders or .sng files to",
        "    Android/data/org.ghvita.app/files/songs/",
        "(they're made ready the next time the game starts).",
#elif defined(__EMSCRIPTEN__)
        "There are no songs here yet.", "", "Get some with DOWNLOAD SONGS on the main menu.", "", "", "",
#elif !defined(__vita__)
        "There are no songs here yet.", "", "Get some with DOWNLOAD SONGS on the main menu,",
        "or copy Clone Hero song folders or .sng files to", folder,
        "(they're made ready the next time the game starts).",
#else
        "There are no songs on the memory card yet.",
        "",
        "Get some with DOWNLOAD SONGS on the main menu (Wi-Fi),",
        "or copy Clone Hero song folders or .sng files to",
        "    ux0:data/ghvita/songs/",
        "(they're made ready the next time the game starts).",
#endif
    };
    for (int i = 0; i < 6; i++)
        font_draw_shrink(res.ui, lines[i], 100, 160 + i * 42, 28, 0.5f, 760, lines[i] == folder ? RGBA(255, 214, 120, 255) : RGBA(235, 230, 220, 255), ALIGN_LEFT);
    static const char * help[] = {"btn_circle", "Back"};
    help_bar(help, 2);
    gfx_end();
}

// ------------------------------------------------------------------------------------------------ the downloader

#define DL_ROWS 6

static int dl_site, dl_sel, dl_marked = -1;
static int dl_top;
static char dl_query[DL_SITES][128];
static bool dl_started, dl_typing;
static char dl_typed[128];
static bool kb_library;             // the keyboard's searching the song list, not the sites
static bool dl_queue_view;          // the queue's own screen: what's waiting, what failed, the retry
static int dl_jobs_sel;
static Tex * dl_art;
static char dl_art_id[80];          // the result the cover is for
static double dl_sel_t;

// the SEARCH FILTERS: a panel on start. Text rows go through the keyboard (kb_apply picks up what was typed); on
// RhythmVerse a charter or artist needs the site's own name for it, so what's typed is looked up and shown as a list
// (the picker), and the choice carries that name
static bool dl_panel;               // the filter panel is over the results
static int dl_panel_row;            // which row is being looked at
enum { FROW_CHARTER, FROW_ARTIST, FROW_GENRE, FROW_INSTRUMENT, FROW_DIFFICULTY, FROW_DECADE, FROW_YEAR, FROW_SORT,
       FROW_STEMS, FROWS };
static void (*kb_apply)(const char * text);     // when set, the keyboard hands its words here instead of the search
static const char * kb_title;                   // the phone's own keyboard's title for those words (NULL "Search")

static void dl_panel_search(void)   // filters changed, the results must know
{
    dl_search(dl_site, dl_query[dl_site]);
    dl_sel = dl_top = 0;
    dl_sel_t = now_s;
}

// the picker: the names a lookup found
static DlLookup picks[12];
static volatile int pick_state;     // -1 it's being looked up, N: how many came back, -2 none asked for
static volatile bool pick_run;      // one at a time
static char pick_words[96];
static int pick_kind;               // 0 charter, 1 artist
static int pick_sel;
static void * pick_thread(void * arg)
{
    (void)arg;
    int n = dl_lookup(pick_kind, pick_words, picks, (int)(sizeof(picks) / sizeof(picks[0])));
    pick_state = n;
    pick_run = false;
    return NULL;
}
static void pick_start(int kind, const char * words)
{
    static pthread_t t;
    snprintf(pick_words, sizeof(pick_words), "%s", words);
    pick_kind = kind;
    pick_state = -1;
    pick_sel = 0;
    if (pick_run)
        return;
    pick_run = true;
    if (pthread_create(&t, NULL, pick_thread, NULL) == 0)
        pthread_detach(t);
    else
        pick_run = false, pick_state = -2;
}

// the words and what they're for, drawn over the keyboard's line
static void dl_panel_open_kb(int row)
{
    DlFilter f;
    dl_get_filter(dl_site, &f);
    char buf[96] = "";
    if (row == FROW_CHARTER)
        snprintf(buf, sizeof(buf), "%s", f.charter_name[0] ? f.charter_name : f.charter);
    else if (row == FROW_ARTIST)
        snprintf(buf, sizeof(buf), "%s", f.artist_name[0] ? f.artist_name : f.artist);
    else if (row == FROW_YEAR) {
        if (f.year)
            snprintf(buf, sizeof(buf), "%d", f.year);
    }
    snprintf(dl_typed, sizeof(dl_typed), "%s", buf);
    dl_typing = true;
    kb_library = false;
    ui_sound(SND_UI_SELECT);
}

static void dl_panel_set(int row, const DlFilter * f)
{
    dl_set_filter(dl_site, f);
    (void)row;
    dl_panel_search();
}

static void dl_panel_clear(int row)
{
    DlFilter f;
    dl_get_filter(dl_site, &f);
    switch (row) {
    case FROW_CHARTER:
        f.charter[0] = f.charter_name[0] = 0;
        break;
    case FROW_ARTIST:
        f.artist[0] = f.artist_name[0] = 0;
        break;
    case FROW_GENRE:
        f.genre = -1;
        break;
    case FROW_INSTRUMENT:
        f.instrument = -1;
        break;
    case FROW_DIFFICULTY:
        f.difficulty = -1;
        break;
    case FROW_DECADE:
        f.decade = 0;
        break;
    case FROW_YEAR:
        f.year = 0;
        break;
    case FROW_STEMS:
        f.stems = false;
        break;
    case FROW_SORT:
        f.sort = 0;
        break;
    }
    dl_panel_set(row, &f);
    ui_sound(SND_UI_BACK);
}

static int dl_panel_rows(void)
{
    return dl_site == DL_CHORUS ? FROWS - 1 : FROWS;
}

// the panel's glyphs: what each row shows at its right
static const char * dl_panel_title(int row)
{
    static const char * const titles[FROWS] = {"Charter", "Artist", "Genre", "Instrument", "Difficulty",
                                               "Released in", "Year", "Sort", "Sound"};
    return titles[row];
}

static const char * dl_panel_value(int row, const DlFilter * f)
{
    static char buf[140];
    static const char * const diff_names[] = {"Expert", "Hard", "Medium", "Easy"};
    switch (row) {
    case FROW_CHARTER:
        return f->charter_name[0] ? f->charter_name : f->charter;
    case FROW_ARTIST:
        return f->artist_name[0] ? f->artist_name : f->artist;
    case FROW_GENRE:
        if (f->genre < 0)
            return "";
        return dl_genre_name(f->genre)[0] ? dl_genre_name(f->genre) : dl_genre_slug(f->genre);
    case FROW_INSTRUMENT:
        if (f->instrument < 0)
            return "";
        {
            const char * a, * b, * c;
            dl_instru(f->instrument, &a, &b, &c);
            return c;
        }
    case FROW_DIFFICULTY:
        return f->difficulty < 0 ? "" : diff_names[f->difficulty];
    case FROW_DECADE:
        if (f->decade) {
            snprintf(buf, sizeof(buf), "the %ds", f->decade / 10 % 100);
            return buf;
        }
        return "";
    case FROW_YEAR:
        if (f->year) {
            snprintf(buf, sizeof(buf), "%d", f->year);
            return buf;
        }
        return "";
    case FROW_SORT:
        return dl_sort_label(f->sort);
    case FROW_STEMS:
        return f->stems ? "multitrack only" : "";
    }
    return "";
}

// what a typed row does with its words; declared here, made below the panel draw (with the picker)
static void apply_kb(const char * text);

static bool pick_open;              // the names list is over the panel

// the something the panel hears each frame while it's up
static void dl_panel_input(void)
{
    DlFilter f;
    dl_get_filter(dl_site, &f);
    // the names a lookup returned? they hold the buttons until a name is picked or it's dropped
    if (pick_open) {
        if (pressed & BTN_START) {
            pick_open = false;
            pick_state = -2;
            ui_sound(SND_UI_BACK);
            return;
        }
        if (pick_state > 0) {
            if (repeat & BTN_UP)
                pick_sel--;
            if (repeat & BTN_DOWN)
                pick_sel++;
            if (pick_sel < 0)
                pick_sel = 0;
            if (pick_sel >= pick_state)
                pick_sel = pick_state - 1;
            if (pressed & BTN_CROSS) {
                DlFilter set = f;
                if (pick_kind) {
                    snprintf(set.artist, sizeof(set.artist), "%s", picks[pick_sel].id);
                    snprintf(set.artist_name, sizeof(set.artist_name), "%s", picks[pick_sel].name);
                } else {
                    snprintf(set.charter, sizeof(set.charter), "%s", picks[pick_sel].id);
                    snprintf(set.charter_name, sizeof(set.charter_name), "%s", picks[pick_sel].name);
                }
                pick_open = false;
                dl_panel_set(pick_kind ? FROW_ARTIST : FROW_CHARTER, &set);
                ui_sound(SND_UI_SELECT);
            } else if (pressed & BTN_CIRCLE) {
                pick_open = false;
                pick_state = -2;
                ui_sound(SND_UI_BACK);
            }
        }
        return;
    }
    if (pressed & (BTN_START | BTN_CIRCLE)) {
        dl_panel = false;
        pick_state = -2;
        ui_sound(SND_UI_BACK);
        return;
    }
    // left and right mustn't switch sites under the panel: the results they'd shuffle are behind it
    int rows = dl_panel_rows();
    if (repeat & BTN_UP)
        dl_panel_row = dl_panel_row == 0 ? rows - 1 : dl_panel_row - 1;
    if (repeat & BTN_DOWN)
        dl_panel_row = dl_panel_row == rows - 1 ? 0 : dl_panel_row + 1;
    int sel;
    switch (dl_panel_row) {
    case FROW_CHARTER:
    case FROW_ARTIST:
        if (pressed & BTN_CROSS) {
            kb_apply = apply_kb;
            dl_panel_open_kb(dl_panel_row);
        } else if (pressed & BTN_SQUARE)
            dl_panel_clear(dl_panel_row);
        break;
    case FROW_YEAR:
        if (pressed & BTN_CROSS) {
            kb_apply = apply_kb;
            dl_panel_open_kb(dl_panel_row);
        } else if (pressed & BTN_SQUARE && f.year)
            dl_panel_clear(dl_panel_row);
        break;
    case FROW_SORT:
        if (repeat & (BTN_LEFT | BTN_RIGHT)) {
            int n = dl_sort_count();
            f.sort = (f.sort + (repeat & BTN_RIGHT ? 1 : n - 1)) % n;
            dl_panel_set(FROW_SORT, &f);
            ui_sound(SND_UI_MOVE);
        } else if (pressed & BTN_SQUARE && f.sort)
            dl_panel_clear(FROW_SORT);
        break;
    case FROW_STEMS:
        sel = f.stems ? 1 : 0;
        if (repeat & (BTN_LEFT | BTN_RIGHT))
            sel = !sel;
        else if (pressed & BTN_SQUARE && f.stems) {
            dl_panel_clear(FROW_STEMS);
            break;
        } else
            break;
        f.stems = sel != 0;
        dl_panel_set(FROW_STEMS, &f);
        ui_sound(SND_UI_MOVE);
        break;
    case FROW_GENRE:
        if (dl_genre_count() > 0) {
            int n = dl_genre_count();
            sel = f.genre;
            if (repeat & BTN_RIGHT)
                sel = sel >= n - 1 ? -1 : sel + 1;
            else if (repeat & BTN_LEFT)
                sel = sel == -1 ? n - 1 : sel - 1;
            else if (pressed & BTN_SQUARE && f.genre >= 0) {
                dl_panel_clear(FROW_GENRE);
                break;
            } else
                break;
            if (sel != f.genre) {
                f.genre = sel;
                dl_panel_set(FROW_GENRE, &f);
                ui_sound(SND_UI_MOVE);
            }
        }
        break;
    default: {
        // instrument, difficulty, decade: the same cycle through a list, each with its own count
        int n = 0;
        switch (dl_panel_row) {
        case FROW_INSTRUMENT:
            n = dl_instru_count();
            break;
        case FROW_DIFFICULTY:
            n = dl_diff_count();
            break;
        default:
            n = 6;                      // the decades
        }
        sel = -1;
        switch (dl_panel_row) {
        case FROW_INSTRUMENT:
            sel = f.instrument;
            break;
        case FROW_DIFFICULTY:
            sel = f.difficulty;
            break;
        default:
            sel = -1;
            if (f.decade) {
                static const int decades[] = {1970, 1980, 1990, 2000, 2010, 2020};
                for (int i = 0; i < (int)(sizeof(decades) / sizeof(decades[0])); i++)
                    if (f.decade == decades[i])
                        sel = i;
            }
        }
        if (repeat & BTN_RIGHT)
            sel = sel >= n - 1 ? -1 : sel + 1;
        else if (repeat & BTN_LEFT)
            sel = sel == -1 ? n - 1 : sel - 1;
        else if (pressed & BTN_SQUARE && sel >= 0) {
            dl_panel_clear(dl_panel_row);
            break;
        } else
            break;
        int v;
        if (dl_panel_row == FROW_INSTRUMENT)
            v = sel;
        else if (dl_panel_row == FROW_DIFFICULTY)
            v = sel;
        else {
            static const int decades[] = {1970, 1980, 1990, 2000, 2010, 2020};
            v = sel < 0 ? 0 : decades[sel];
        }
        DlFilter set = f;
        if (dl_panel_row == FROW_INSTRUMENT)
            set.instrument = v;
        else if (dl_panel_row == FROW_DIFFICULTY)
            set.difficulty = v;
        else
            set.decade = v;
        dl_panel_set(dl_panel_row, &set);
        ui_sound(SND_UI_MOVE);
        break;
    }
    }
}

// the words a text row typed: a year goes in as a number, on Chorus a charter or artist's words go straight into the
// filter, on RhythmVerse they first need the site's own names, so the picker is asked
static void apply_kb(const char * text)
{
    DlFilter f;
    dl_get_filter(dl_site, &f);
    if (dl_panel_row == FROW_YEAR) {
        const char * s = text;
        while (*s == ' ')
            s++;
        bool digits = *s;
        for (const char * p = s; *p; p++)
            if (*p < '0' || *p > '9')
                digits = false;
        int y = atoi(s);
        if (y && (y < 1050 || y > 2100))
            y = 0;
        f.year = digits && y ? y : 0;
        dl_panel_set(FROW_YEAR, &f);
        return;
    }
    if (!text[0]) {
        dl_panel_clear(dl_panel_row);
        return;
    }
    if (dl_site == DL_RHYTHMVERSE) {
        if (pick_run) {
            say("Still finding names, one moment");
            return;
        }
        pick_open = true;
        pick_start(dl_panel_row == FROW_CHARTER ? 0 : 1, text);
        return;
    }
    // Chorus searches the words as they are
    DlFilter set = f;
    if (dl_panel_row == FROW_CHARTER) {
        snprintf(set.charter, sizeof(set.charter), "%s", text);
        snprintf(set.charter_name, sizeof(set.charter_name), "%s", text);
    } else {
        snprintf(set.artist, sizeof(set.artist), "%s", text);
        snprintf(set.artist_name, sizeof(set.artist_name), "%s", text);
    }
    dl_panel_set(dl_panel_row, &set);
}

static void dl_panel_draw(void)
{
    dim_all(RGBA(6, 6, 10, 246));
    panel(110, 48, 740, 452);
    // held upright: the panel shown whole (its names and their values together; the list's place cut it in two)
    menu_want0 = 110;
    menu_want1 = 850;
    menu_alone = true;
    font_draw_shadow(res.ui, "SEARCH FILTERS", SCREEN_W / 2, 66, 28, RGBA(255, 230, 150, 255), ALIGN_CENTER);
    DlFilter f;
    dl_get_filter(dl_site, &f);
    int rows = dl_panel_rows();
    for (int r = 0; r < rows; r++) {
        float y = 104 + r * 44;
        bool on = r == dl_panel_row;
        gfx_rect(126, y, 708, 40, on ? RGBA(60, 52, 30, 255) : RGBA(0, 0, 0, 60));
        font_draw(res.ui, dl_panel_title(r), 140, y + 9, 22, on ? WHITE : RGBA(180, 180, 190, 255), ALIGN_LEFT);
        const char * v = dl_panel_value(r, &f);
        bool any = !v || !v[0];
        if (r == FROW_GENRE && f.genre >= 0 && dl_genre_count() < 0)
            v = "Loading...";       // the genre list is still coming from the site
        else if (any)
            v = "Any";              // not filtered
        uint32_t c = any ? RGBA(120, 120, 130, 255) : on ? RGBA(255, 236, 170, 255) : RGBA(230, 225, 215, 255);
        font_draw_fit(res.ui, v, 818, y + 9, 22, 420, c, ALIGN_RIGHT);
    }
    font_draw_shadow(res.ui,
                     bt("{X} edit   Left/Right change   {S} clear   {ST} done"),
                     SCREEN_W / 2, 104 + rows * 44 + 16, 18, RGBA(170, 170, 180, 255), ALIGN_CENTER);
}

// the names a lookup found, over the panel
static void dl_picker_draw(void)
{
    dim_all(RGBA(6, 6, 10, 246));
    panel(130, 64, 700, 340);
    menu_want0 = 130;
    menu_want1 = 830;
    menu_alone = true;
    font_draw_shadow(res.ui, pick_kind ? "ARTISTS" : "CHARTERS", SCREEN_W / 2, 82, 28, RGBA(255, 230, 150, 255),
                     ALIGN_CENTER);
    char t[160];
    if (pick_state < 0)
        snprintf(t, sizeof(t), "Asking RhythmVerse who \"%s\" is...", pick_words);
    else if (!pick_state)
        snprintf(t, sizeof(t), "No one the site knows by \"%s\"", pick_words);
    else
        snprintf(t, sizeof(t), touch_only ? "%d found" : bt("%d found ({X} picks, {O} drops)"), pick_state);
    font_draw_fit(res.ui, t, SCREEN_W / 2, 116, 20, 640,
                  pick_state ? RGBA(190, 190, 200, 255) : RGBA(255, 150, 110, 255), ALIGN_CENTER);
    if (pick_state > 0)
        for (int i = 0; i < pick_state; i++) {
            float y = 152 + i * 40;
            bool on = i == pick_sel;
            char line[200];
            if (picks[i].releases > 0)
                snprintf(line, sizeof(line), "%s%s  (%d charts)", on ? "> " : "", picks[i].name,
                         picks[i].releases);
            else
                snprintf(line, sizeof(line), "%s%s", on ? "> " : "", picks[i].name);
            font_draw_fit(res.ui, line, 170, y, 22, 540, on ? RGBA(255, 236, 170, 255) : WHITE, ALIGN_LEFT);
        }
}

static void dl_new_search(void)
{
    dl_search(dl_site, dl_query[dl_site]);
    dl_sel = dl_top = 0;
    dl_sel_t = now_s;
}

// which results the library has (after each search, and as songs come in)
static void dl_mark(void)
{
    dl_lock();
    for (int i = 0; i < dl_count(); i++) {
        DlHit * h = dl_hit(i);
        int have = songs_have(h->id, h->artist, h->name);
        h->have = have == 2;
        h->have_name = have == 1;
    }
    dl_marked = dl_version();
    dl_unlock();
}

// what a result's row says on its right (NULL: nothing), and in what colour
static const char * hit_badge(const DlHit * h, uint32_t * color, char * buf, size_t size)
{
    int pct;
    switch (dl_job_state(h->id, &pct, NULL, 0)) {
    case JOB_QUEUED:
        *color = RGBA(210, 210, 210, 255);
        return "WAITING";
    case JOB_DOWNLOADING:
        *color = RGBA(140, 220, 255, 255);
        if (pct < 0)
            return "DOWNLOADING";
        snprintf(buf, size, "%d%%", pct);
        return buf;
    case JOB_INSTALLING:
        *color = RGBA(140, 220, 255, 255);
        return "ADDING";
    case JOB_DONE:
        *color = RGBA(120, 230, 120, 255);
        return "ADDED";
    case JOB_FAILED:
        *color = RGBA(255, 110, 90, 255);
        return "FAILED";
    default:
        break;
    }
    if (h->have) {
        *color = RGBA(120, 230, 120, 255);
        return "IN LIBRARY";
    }
    if (h->unplayable[0]) {
        *color = RGBA(130, 120, 110, 255);
        return "CAN'T GET";
    }
    if (h->have_name) {
        *color = RGBA(210, 195, 140, 255);
        return "HAVE SONG";
    }
    return NULL;
}

// The search keyboard, drawn by the game: Sony's dialog hung or crashed here on hardware (it renders over the 2X MSAA
// target). D-pad moves, Cross types, Square deletes, Triangle is a space, Start searches, Circle cancels.
static const char * kb_rows[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM-.&"};
static int kb_x, kb_y;

enum { KEY_SPACE = 40, KEY_DEL, KEY_GO, KEY_CANCEL };

static bool sys_on;                 // the phone's keyboard is up for the game's
static char sys_last[128];          // what it last had

// after the game's keys: the phone's keyboard told what they typed, and put away when the typing's over
static void kb_sync(void)
{
    if (!(touch_only || game_pc_keys) || !sys_on)
        return;
    if (!dl_typing) {
        plat_text_end();
        sys_on = false;
    } else if (strcmp(dl_typed, sys_last)) {
        plat_text_set(dl_typed);
        snprintf(sys_last, sizeof(sys_last), "%s", dl_typed);
    }
}

static void kb_update(void)
{
    // a phone: its own keyboard comes up too, and either one types (what one types the other is told); a PC: its
    // keyboard types straight in (Enter searches, Esc cancels), the on-screen keys still there for the mouse
    if (touch_only || game_pc_keys) {
        if (!sys_on) {
            plat_text_begin(kb_apply && kb_title ? kb_title : "Search", dl_typed);
            snprintf(sys_last, sizeof(sys_last), "%s", dl_typed);
            sys_on = true;
        }
        char got[128];
        int r = plat_text_poll(got, sizeof(got));
        if (r >= 0 && strcmp(got, sys_last)) {
            snprintf(dl_typed, sizeof(dl_typed), "%s", got);
            snprintf(sys_last, sizeof(sys_last), "%s", got);
        }
        if (r == 1)
            pressed |= BTN_START;
        else if (r < 0 && game_pc_keys)
            pressed |= BTN_CIRCLE;      // Esc
        else if (r < 0)
            sys_on = false;             // put away (Enter, or the phone's own way): the game's keys go on
    }
    // a key tapped: typed straight away, as a phone's keyboard does
    if (tapped_key >= 0) {
        size_t n = strlen(dl_typed);
        if (tapped_key < 40 && n + 1 < sizeof(dl_typed)) {
            char c = kb_rows[tapped_key / 10][tapped_key % 10];
            dl_typed[n] = c >= 'A' && c <= 'Z' ? c + 32 : c;
            dl_typed[n + 1] = 0;
            kb_y = tapped_key / 10;
            kb_x = tapped_key % 10;
        } else if (tapped_key == KEY_SPACE && n + 1 < sizeof(dl_typed)) {
            dl_typed[n] = ' ';
            dl_typed[n + 1] = 0;
        } else if (tapped_key == KEY_DEL && n)
            dl_typed[n - 1] = 0;
        else if (tapped_key == KEY_GO)
            pressed |= BTN_START;
        else if (tapped_key == KEY_CANCEL)
            pressed |= BTN_CIRCLE;
        ui_sound(SND_UI_MOVE);
    }
    if (repeat & BTN_LEFT)
        kb_x = (kb_x + 9) % 10;
    if (repeat & BTN_RIGHT)
        kb_x = (kb_x + 1) % 10;
    if (repeat & BTN_UP)
        kb_y = (kb_y + 3) % 4;
    if (repeat & BTN_DOWN)
        kb_y = (kb_y + 1) % 4;
    size_t l = strlen(dl_typed);
    if ((pressed & BTN_CROSS) && l + 1 < sizeof(dl_typed)) {
        char c = kb_rows[kb_y][kb_x];
        dl_typed[l] = c >= 'A' && c <= 'Z' ? c + 32 : c;
        dl_typed[l + 1] = 0;
    }
    if ((pressed & BTN_TRIANGLE) && l + 1 < sizeof(dl_typed)) {
        dl_typed[l] = ' ';
        dl_typed[l + 1] = 0;
    }
    if ((repeat & BTN_SQUARE) && l)
        dl_typed[l - 1] = 0;
    if (pressed & BTN_CIRCLE) {
        dl_typing = false;
        kb_apply = NULL;                // (left set, the next search's words went where these would have: a player's name)
        kb_title = NULL;
    }
    if (pressed & BTN_START) {
        ui_sound(SND_UI_SELECT);
        // the words, without spaces around them
        char * t = dl_typed;
        while (*t == ' ')
            t++;
        l = strlen(t);
        while (l && t[l - 1] == ' ')
            t[--l] = 0;
        dl_typing = false;
        if (kb_apply) {
            // the filter panel asked for them
            void (*apply)(const char *) = kb_apply;
            kb_apply = NULL;
            kb_title = NULL;
            plat_log("typed for a filter \"%s\"", t);
            apply(t);
            kb_sync();
            return;
        }
        if (kb_library) {
            snprintf(find_text, sizeof(find_text), "%s", t);
            plat_log("search: typed \"%s\", in the library", t);
            view_stale = true;
            kb_sync();
            return;
        }
        snprintf(dl_query[dl_site], sizeof(dl_query[0]), "%s", t);
        plat_log("search: typed \"%s\"", t);
        dl_new_search();
    }
    kb_sync();
}

static void kb_draw(void)
{
    tap_item_count = 0;         // over everything: only its keys can be tapped while it's up
    if (ui_new()) {
        // the menus' look: a framed sheet, the field a dark well under its name, navy keys with a hairline, the one
        // you're on the menus' red bar; what Enter does said on its key (a room code isn't searched for)
        dim_all(RGBA(4, 6, 10, 225));
        gfx_rect(129, 49, 702, 452, RGBA(52, 60, 78, 255));
        gfx_rect(130, 50, 700, 450, RGBA(13, 16, 23, 250));
        section_head(kb_apply && kb_title ? kb_title : "Search", 150, 66);
        gfx_rect(149, 97, 662, 54, RGBA(52, 60, 78, 255));
        gfx_rect(150, 98, 660, 52, RGBA(6, 8, 12, 255));
        char t[140];
        snprintf(t, sizeof(t), "%s%s", dl_typed, fmod(now_s, 1.0) < 0.5 ? "_" : " ");
        font_draw_fit(res.ui, t, 166, 108, 30, 630, WHITE, ALIGN_LEFT);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 10; x++) {
                float px = 150 + x * 66.6f, py = 166 + y * 60;
                bool on = x == kb_x && y == kb_y;
                if (on)
                    select_bar(px, py, 60, 54, WHITE);
                else {
                    gfx_rect(px, py, 60, 54, RGBA(52, 60, 78, 255));
                    gfx_rect(px + 1, py + 1, 58, 52, RGBA(24, 28, 38, 255));
                }
                char c[2] = {kb_rows[y][x], 0};
                font_draw(res.display, c, px + 30, py + 10, 34, on ? WHITE : RGBA(220, 224, 234, 255), ALIGN_CENTER);
                tap_key(px - 3, py - 4, 66, 62, y * 10 + x);
            }
        const char * big[4] = {"SPACE", "DELETE", kb_apply ? "OK" : "SEARCH", "CANCEL"};
        static const float bx[4] = {150, 350, 483, 683}, bw[4] = {193, 126, 193, 127};
        for (int i = 0; i < 4; i++) {
            float py = 166 + 4 * 60;
            gfx_rect(bx[i], py, bw[i], 54, i == 2 ? RGBA(255, 186, 64, 255) : RGBA(52, 60, 78, 255));
            gfx_rect(bx[i] + 1, py + 1, bw[i] - 2, 52, i == 2 ? RGBA(58, 40, 14, 255) : RGBA(24, 28, 38, 255));
            font_draw(res.display, big[i], bx[i] + bw[i] / 2, py + 12, 30, i == 2 ? RGBA(255, 214, 140, 255) : RGBA(220, 224, 234, 255), ALIGN_CENTER);
            tap_key(bx[i] - 3, py - 4, bw[i] + 6, 62, KEY_SPACE + i);
        }
        if (!touch_only) {
            char h[120];
            snprintf(h, sizeof(h), "%s", kb_prompts() ? kb_apply ? "Type on your keyboard   Enter: OK   Esc cancels" : "Type on your keyboard   Enter searches   Esc cancels"
                                                      : bt(kb_apply ? "{X} type   {S} delete   {T} space   {ST} OK   {O} cancel" : "{X} type   {S} delete   {T} space   {ST} search   {O} cancel"));
            font_draw(res.ui, h, SCREEN_W / 2, 470, 16, STC_INFO_DIM, ALIGN_CENTER);
        }
        return;
    }
    dim_all(RGBA(0, 0, 0, 238));
    char t[140];
    snprintf(t, sizeof(t), "%s%s", dl_typed, fmod(now_s, 1.0) < 0.5 ? "_" : " ");
    font_draw_fit(res.ui, t, 150, 110, 32, 660, WHITE, ALIGN_LEFT);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 10; x++) {
            float px = 150 + x * 67, py = 170 + y * 62;
            bool on = x == kb_x && y == kb_y;
            gfx_rect(px, py, 60, 54, on ? RGBA(255, 200, 80, 255) : RGBA(50, 50, 60, 255));
            char c[2] = {kb_rows[y][x], 0};
            font_draw(res.ui, c, px + 30, py + 11, 30, on ? RGBA(0, 0, 0, 255) : WHITE, ALIGN_CENTER);
            tap_key(px - 3, py - 4, 66, 62, y * 10 + x);
        }
    // the row under the letters: space, delete, search, cancel
    if (kb_apply && kb_title)
        font_draw(res.ui, kb_title, 150, 78, 22, RGBA(255, 220, 140, 255), ALIGN_LEFT);
    const char * const big[4] = {"SPACE", "DELETE", kb_apply ? "OK" : "SEARCH", "CANCEL"};   // (a name isn't searched for)
    static const float bx[4] = {150, 352, 486, 620}, bw[4] = {195, 127, 127, 127};
    for (int i = 0; i < 4; i++) {
        float py = 170 + 4 * 62;
        gfx_rect(bx[i], py, bw[i], 54, i == 2 ? RGBA(40, 130, 60, 255) : i == 3 ? RGBA(120, 40, 40, 255) : RGBA(70, 70, 82, 255));
        font_draw(res.ui, big[i], bx[i] + bw[i] / 2, py + 14, 24, WHITE, ALIGN_CENTER);
        tap_key(bx[i] - 3, py - 4, bw[i] + 6, 62, KEY_SPACE + i);
    }
    if (!touch_only)
        font_draw(res.ui, kb_prompts() ? kb_apply ? "Type on your keyboard   Enter: OK   Esc cancels" : "Type on your keyboard   Enter searches   Esc cancels"
                                       : bt(kb_apply ? "{X} type   {S} delete   {T} space   {ST} OK   {O} cancel"
                                                     : "{X} type   {S} delete   {T} space   {ST} search   {O} cancel"), SCREEN_W / 2, 486, 18,
                  RGBA(220, 220, 230, 255), ALIGN_CENTER);
}

// the queue: what's waiting, what's under way, what failed, and the retry. It's saved with the game closed, so this
// is also where a failed download is picked back up after a restart
static void dl_queue_screen(void)
{
    static DlJob jobs[24];
    int n = dl_jobs_list(jobs, 24);
    if (dl_jobs_sel >= n)
        dl_jobs_sel = n - 1;
    if (dl_jobs_sel < 0)
        dl_jobs_sel = 0;
    if ((repeat & BTN_UP) && dl_jobs_sel > 0) {
        dl_jobs_sel--;
        ui_sound(SND_UI_MOVE);
    }
    if ((repeat & BTN_DOWN) && dl_jobs_sel < n - 1) {
        dl_jobs_sel++;
        ui_sound(SND_UI_MOVE);
    }
    bool has = n > 0;
    DlJob * j = has ? &jobs[dl_jobs_sel] : NULL;
    if ((pressed & BTN_CROSS) && has && j->state == JOB_FAILED) {
        dl_queue(&j->hit);
        ui_sound(SND_UI_SELECT);
    }
    if ((pressed & BTN_SQUARE) && has) {
        if (j->state == JOB_QUEUED || j->state == JOB_DOWNLOADING || j->state == JOB_INSTALLING)
            dl_cancel(j->hit.id);
        else
            dl_forget(j->hit.id);
        ui_sound(SND_UI_BACK);
    }
    if ((pressed & BTN_TRIANGLE) && has && j->state == JOB_QUEUED) {
        dl_prioritize(j->hit.id);
        char msg[128];
        snprintf(msg, sizeof(msg), "%s downloads next", j->hit.name);
        say(msg);
        ui_sound(SND_UI_SELECT);
    }
    if ((pressed & BTN_START) && has) {
        dl_clear_done();
        say("The finished ones left the list");
        ui_sound(SND_UI_BACK);
    }
    if (pressed & (BTN_CIRCLE | BTN_SELECT)) {
        dl_queue_view = false;
        ui_sound(SND_UI_BACK);
    }

    char t[200];
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("DOWNLOAD QUEUE");
    // the running one's speed, from the byte counts a third of a second apart
    static struct {
        char id[80];
        int64_t done;
        double t, speed;
    } speed[16];
    for (int i = 0; i < n; i++) {
        if (jobs[i].state != JOB_DOWNLOADING || jobs[i].total <= 0)
            continue;
        int slot = 0;
        while (slot < 16 && speed[slot].id[0] && strcmp(speed[slot].id, jobs[i].hit.id))
            slot++;
        if (slot == 16)
            continue;
        if (!speed[slot].id[0]) {
            snprintf(speed[slot].id, sizeof(speed[slot].id), "%s", jobs[i].hit.id);
            speed[slot].t = speed[slot].speed = 0;
        }
        if (jobs[i].done < speed[slot].done)        // it started over
            speed[slot].t = 0;
        double dt = now_s - speed[slot].t;
        if (dt >= 0.3) {
            speed[slot].speed = dt > 0 ? (double)(jobs[i].done - speed[slot].done) / dt : 0;
            if (speed[slot].speed < 0)
                speed[slot].speed = 0;
            speed[slot].done = jobs[i].done;
            speed[slot].t = now_s;
        }
    }
    int rows = n < 7 ? n : 7, top = dl_jobs_sel - 3;
    if (top > n - rows)
        top = n - rows;
    if (top < 0)
        top = 0;
    for (int r = 0; r < rows; r++) {
        const DlJob * q = &jobs[top + r];
        float y = 130 + r * 56;
        bool on = top + r == dl_jobs_sel;
        tap_item(14, y, 580, 54, top + r - dl_jobs_sel);
        if (on)
            select_bar(14, y, 580, 54, WHITE);
        else
            gfx_sprite(atlas_get(res.hud, "wor_row"), 14, y, 580, 54, WHITE);
        font_draw_fit(res.ui, q->hit.site == DL_CHORUS ? "CH" : "RV", 42, y + 9, 16, 40, RGBA(135, 140, 150, 255),
                      ALIGN_LEFT);
        font_draw_fit(res.ui, q->hit.name, 80, y + 6, 22, 380, on ? RGBA(255, 220, 160, 255) : RGBA(220, 220, 225, 255),
                      ALIGN_LEFT);
        const char * badge = "WAITING";
        uint32_t bc = RGBA(210, 210, 210, 255);
        if (q->state == JOB_DOWNLOADING) {
            bc = RGBA(140, 220, 255, 255);
            if (q->percent < 0)
                badge = "DOWNLOADING";
            else
                snprintf(t, sizeof(t), "%d%%", q->percent), badge = t;
        } else if (q->state == JOB_INSTALLING) {
            badge = "ADDING";
            bc = RGBA(140, 220, 255, 255);
        } else if (q->state == JOB_DONE) {
            badge = "ADDED";
            bc = RGBA(120, 230, 120, 255);
        } else if (q->state == JOB_FAILED) {
            badge = "FAILED";
            bc = RGBA(255, 110, 90, 255);
        }
        font_draw_shadow(res.ui, badge, 572, y + 8, 20, bc, ALIGN_RIGHT);
        char line2[190];
        line2[0] = 0;
        if (q->msg[0])
            snprintf(line2, sizeof(line2), "%s", q->msg);
        if (q->state == JOB_DOWNLOADING) {
            if (q->total > 0)
                snprintf(line2 + strlen(line2), sizeof(line2) - strlen(line2), "%s%.0f of %.1f MB", line2[0] ? "  " : "",
                         (double)(q->done > 0 ? q->done : 0) / 1048576, (double)q->total / 1048576);
            double sp = 0;
            for (int k = 0; k < 8; k++)
                if (speed[k].id[0] && !strcmp(speed[k].id, q->hit.id))
                    sp = speed[k].speed;
            if (sp > 1)
                snprintf(line2 + strlen(line2), sizeof(line2) - strlen(line2), "  %.1f MB/s", sp / 1048576);
        }
        if (line2[0])
            font_draw_fit(res.ui, line2, 42, y + 30, 18, 500, q->state == JOB_FAILED ? RGBA(255, 150, 110, 255)
                                                                                    : RGBA(170, 170, 175, 255), ALIGN_LEFT);
    }
    if (!n)
        font_draw_fit(res.ui, "Nothing waiting, nothing failed", 304, 260, 26, 560, RGBA(230, 225, 215, 255),
                      ALIGN_CENTER);
    snprintf(t, sizeof(t), "RV RhythmVerse, CH Chorus. The queue carries over when the game closes; failed ones wait here for X");
    font_draw_fit(res.ui, t, 24, 470, 19, 900, RGBA(160, 175, 185, 255), ALIGN_LEFT);
    static const char * const help[] = {"btn_cross", "Retry", "btn_square", "Remove", "btn_triangle", "Next",
                                        "btn_start", "Clear done", "btn_select", "Songs", "btn_circle", "Back"};
    help_bar(help, 12);
    draw_toast();
    gfx_end();
}

// the chosen find on a phone held upright, under the list and as wide as it
static void dl_card_wide(const DlHit * h, float cx, float cy, float cw, float ch)
{
    char t[260];
    panel(cx, cy, cw, ch);
    const float cs = fminf(ch - 60, cw * 0.32f), lx = cx + 16 + cs + 18, lw = cx + cw - 16 - lx;
    if (cs < 40)
        return;
    draw_cover(dl_art && strcmp(dl_art_id, h->id) == 0 ? dl_art : NULL, cx + 16, cy + 16, cs);
    float y = cy + 14;
    font_draw_shrink(res.ui, h->name, lx, y, 30, 0.6f, lw, RGBA(255, 220, 160, 255), ALIGN_LEFT);
    y += 36;
    font_draw_fit(res.ui, h->artist, lx, y, 24, lw, RGBA(230, 230, 230, 255), ALIGN_LEFT);
    y += 31;
    if (h->album[0]) {
        snprintf(t, sizeof(t), h->year[0] ? "%s (%s)" : "%s", h->album, h->year);
        font_draw_fit(res.ui, t, lx, y, 20, lw, RGBA(200, 200, 200, 255), ALIGN_LEFT);
        y += 26;
    }
    const int secs = h->length_ms / 1000;
    int k = snprintf(t, sizeof(t), "%d:%02d", secs / 60, secs % 60);
    if (h->size > 0)
        k += snprintf(t + k, sizeof(t) - k, "   %.1f MB", h->size / 1048576.0);
    if (h->genre[0])
        snprintf(t + k, sizeof(t) - k, "   %s", h->genre);
    font_draw_fit(res.ui, t, lx, y, 20, lw, RGBA(180, 184, 196, 255), ALIGN_LEFT);
    y += 26;
    if (h->charter[0]) {
        snprintf(t, sizeof(t), "Charted by %s%s", h->charter, h->rock_band ? "  (Rock Band)" : "");
        font_draw_fit(res.ui, t, lx, y, 20, lw, RGBA(170, 170, 170, 255), ALIGN_LEFT);
        y += 26;
    }
    y = fmaxf(y + 8, cy + 16 + cs + 14);
    // what's in the chart, with how hard, across the card
    const float x0 = cx + 16, pw = (cw - 32) / 4;
    int n = 0;
    for (int p = 0; h->any_parts && p < PART_COUNT; p++) {
        if (h->parts[p] < 0)
            continue;
        const float px = x0 + n % 4 * pw, py = y + n / 4 * 42;
        if (py + 40 > cy + ch - 32)
            break;
        font_draw_fit(res.ui, part_name(p), px, py, 19, pw - 12, RGBA(235, 235, 235, 255), ALIGN_LEFT);
        for (int d = 0; d < 6; d++)
            gfx_rect(px + d * (pw - 16) / 6, py + 25, (pw - 16) / 6 - 3, 7, d >= h->parts[p] ? RGBA(70, 74, 86, 255) : RGBA(255, 190, 60, 255));
        n++;
    }
    y += (n + 3) / 4 * 42;
    // why it failed, why it can't be had, or that there's one already; else the chart author's own words
    char msg[120] = "";
    int pct;
    const JobState st = dl_job_state(h->id, &pct, msg, sizeof(msg));
    uint32_t mc = RGBA(255, 150, 110, 255);
    if (st == JOB_FAILED)
        snprintf(t, sizeof(t), "Failed: %s", msg);
    else if (st == JOB_DONE)
        snprintf(t, sizeof(t), "%s", msg[0] ? msg : "Added to your songs"), mc = RGBA(170, 230, 160, 255);
    else if (h->unplayable[0])
        snprintf(t, sizeof(t), "Can't get it: %s", h->unplayable);
    else if (h->have_name && st == JOB_NONE)
        snprintf(t, sizeof(t), "You have this song (another chart)"), mc = RGBA(170, 230, 160, 255);
    else
        snprintf(t, sizeof(t), "%s", h->comment), mc = RGBA(190, 190, 200, 255);
    const int lines = (int)((cy + ch - 30 - y) / 24);
    if (lines > 0)
        draw_wrapped(t, x0, y + 4, 20, cw - 32, lines > 3 ? 3 : lines, mc);
}

static void download_screen(void)
{
    if (!dl_started) {
#ifdef GHV_PS5
        plat_log("downloads: entering, %d songs", songs_count());
#endif
        dl_started = true;
        dl_queue_view = false;
        dl_new_search();            // the newest charts
    }
    if (dl_typing) {
        kb_update();
        pressed = repeat = 0;       // the keyboard has the buttons
    }
    if (pressed & BTN_SELECT) {
        dl_queue_view = true;
        dl_jobs_sel = 0;
        ui_sound(SND_UI_SELECT);
        return;                     // it opens next frame: the same press must not close it again here
    }
    if (dl_queue_view) {
        dl_queue_screen();
        return;
    }
    // the filters' panel over the results: its buttons don't reach the list behind it
    if (dl_panel && !dl_typing) {
        dl_panel_input();
        pressed = repeat = 0;
    }
    dl_lock();
    bool changed_results = dl_marked != dl_version();
    dl_unlock();
    if (changed_results)
        dl_mark();

    // the results the screen needs, copied (the search thread may replace them)
    DlHit rows[DL_ROWS], cur;
    int n, nrows = 0;
    bool more = dl_can_more();
    dl_lock();
    n = dl_count();
    int old = dl_sel;
    if (repeat & BTN_UP)
        dl_sel--;
    if (repeat & BTN_DOWN)
        dl_sel++;
    if (repeat & BTN_LEFT)
        dl_sel -= DL_ROWS;
    if (repeat & BTN_RIGHT)
        dl_sel += DL_ROWS;
    if (dl_sel < 0)
        dl_sel = (repeat & BTN_UP) && old == 0 && !more ? n - 1 : 0;
    if (dl_sel >= n)
        dl_sel = (repeat & BTN_DOWN) && old == n - 1 && !more ? 0 : n - 1;
    if (dl_sel < 0)
        dl_sel = 0;
    if (dl_sel < dl_top)
        dl_top = dl_sel;
    if (dl_sel >= dl_top + DL_ROWS)
        dl_top = dl_sel - DL_ROWS + 1;
    for (int r = 0; r < DL_ROWS && dl_top + r < n; r++)
        rows[nrows++] = *dl_hit(dl_top + r);
    bool has = n > 0;
    if (has)
        cur = *dl_hit(dl_sel);
    dl_unlock();
    if (dl_sel != old) {
        ui_sound(SND_UI_MOVE);
        dl_sel_t = now_s;
    }
    // near the end of what's there: the next page
    if (more && n && dl_sel >= n - 3)
        dl_more();

    if (pressed & BTN_START) {
        // the filter panel: which charter, which kind of song, and so on
        dl_panel = true;
        dl_panel_row = 0;
        pick_open = false;
        pick_state = -2;
        dl_genre_count();           // the list gets asked of the site the first time it's needed
        ui_sound(SND_UI_SELECT);
    }
    if (pressed & (BTN_L | BTN_R)) {
#ifdef __EMSCRIPTEN__
        // RhythmVerse and the hosts its files are on don't let a web page ask them (no CORS): the browser turned every
        // request down and the list stayed empty. Chorus Encore does
        dl_site = DL_CHORUS;
        say("RhythmVerse can't be reached from a browser: use Chorus Encore here, or the Vita, phone or PC game");
        ui_sound(SND_UI_BACK);
#else
        dl_site = (dl_site + 1) % DL_SITES;
        dl_new_search();
        ui_sound(SND_UI_MOVE);
#endif
    }
    if (pressed & BTN_TRIANGLE) {
        plat_log("search: keyboard open");
        char title[64];
        snprintf(title, sizeof(title), "%s", dl_site == DL_CHORUS ? "Search Chorus Encore" : "Search RhythmVerse");
        snprintf(dl_typed, sizeof(dl_typed), "%s", dl_query[dl_site]);
        dl_typing = true;
        kb_library = false;
        kb_apply = NULL;            // these words are for the search itself
        ui_sound(SND_UI_SELECT);
    }
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        dl_panel = false;
        pick_open = false;
        go(S_MAIN);
        menu_index = 5;             // back on DOWNLOAD SONGS (the main menu's M_DOWNLOAD)
        return;
    }
    if ((pressed & BTN_CROSS) && has) {
        JobState st = dl_job_state(cur.id, NULL, NULL, 0);
        if (cur.unplayable[0]) {
            char t[120];
            snprintf(t, sizeof(t), "Can't get it: %s", cur.unplayable);
            say(t);
            ui_sound(SND_UI_BACK);
        } else if (cur.have) {
            say("That one's in your library");
            ui_sound(SND_UI_BACK);
        } else if (st == JOB_QUEUED || st == JOB_DOWNLOADING || st == JOB_INSTALLING) {
            say("It's on its way");
            ui_sound(SND_UI_BACK);
        } else if (!dl_queue(&cur)) {
            say("The queue is full: one has to finish first");
            ui_sound(SND_UI_BACK);
        } else {
            ui_sound(SND_UI_SELECT);
        }
    }
    if ((pressed & BTN_SQUARE) && has) {
        JobState st = dl_job_state(cur.id, NULL, NULL, 0);
        if (st == JOB_QUEUED || st == JOB_DOWNLOADING) {
            dl_cancel(cur.id);
            say("Cancelled");
            ui_sound(SND_UI_BACK);
        }
    }
    // the cover once the choice settles
    if (has && strcmp(dl_art_id, cur.id) != 0 && now_s - dl_sel_t > 0.15) {
        const char * path = cur.art[0] ? dl_cover(&cur) : NULL;
        if (path || !cur.art[0]) {
            tex_free(dl_art);
            dl_art = path ? tex_load(path, TEX_MIPMAP) : NULL;
            snprintf(dl_art_id, sizeof(dl_art_id), "%s", cur.id);
        }
    }

    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("DOWNLOAD SONGS");
    // the two sites, L and R between them
    {
        const Sprite * bl = atlas_get(res.hud, "btn_l"), * br = atlas_get(res.hud, "btn_r");
        // (held upright, at the right of what's on the screen: they were cut to "CHOR")
        float x = (portrait_menu ? menu_seen_x + menu_seen_w : touch_only ? SCREEN_W - 104 : SCREEN_W) - 24, wr = br->w * 28.0f / br->h, wl = bl->w * 28.0f / bl->h;
        if (game_pc_keys)
            wr = wl = 30;
        if (touch_only)
            wr = wl = 0;
        btn_glyph("btn_r", x - wr, 22, 28);
        x -= wr + 12;
        float ts = portrait_menu ? 20 : 26, ty = portrait_menu ? 99 : 22;     // (upright: on the line under the title, clear of it)
        for (int s = DL_SITES - 1; s >= 0; s--) {
            const char * name = s == DL_CHORUS ? "CHORUS ENCORE" : "RHYTHMVERSE";
            float w = font_width(res.ui, name, ts);
            if (s == dl_site)
                gfx_rect(x - w - 6, ty + ts + 4, w + 12, 4, RGBA(255, 200, 90, 255));
            font_draw_shadow(res.ui, name, x, ty, ts, s == dl_site ? RGBA(255, 230, 150, 255)
                                                                    : RGBA(150, 145, 140, 255), ALIGN_RIGHT);
            x -= w + (portrait_menu ? 14 : 24);
        }
        btn_glyph("btn_l", x - wl + 12, 22, 28);
    }
    char t[200], status[200];
    dl_status(status, sizeof(status));
    if (dl_query[dl_site][0])
        snprintf(t, sizeof(t), "Search: %s", dl_query[dl_site]);
    else
        snprintf(t, sizeof(t), "Newest charts");
    font_draw_fit(res.ui, t, 24, 98, 24, portrait_menu ? 300 : 560, RGBA(255, 236, 200, 255), ALIGN_LEFT);
    if (!portrait_menu)
        font_draw_fit(res.ui, status, SCREEN_W - 24, 98, 22, 340, RGBA(200, 200, 200, 255), ALIGN_RIGHT);
    // what's filtering or ordering this site, when anything is
    char filt[192];
    dl_filter_text(dl_site, filt, sizeof(filt));
    if (filt[0])
        font_draw_fit(res.ui, filt, 24, 64, 18, 900, RGBA(150, 165, 180, 255), ALIGN_LEFT);
    if (portrait_menu)
        menu_want0 = 14, menu_want1 = 594;      // (while it's searching too: the page stood tiny till the rows came)
    // the results, on a panel as every other list is (they floated on the wall)
    if (nrows)
        panel(4, 122, 604, DL_ROWS * 56 + 30);
    for (int r = 0; r < nrows; r++) {
        const DlHit * h = &rows[r];
        float y = 130 + r * 56;
        bool on = dl_top + r == dl_sel, dim = h->unplayable[0] != 0;
        tap_item(14, y, 580, 54, dl_top + r - dl_sel);
        if (on)
            select_bar(14, y, 580, 54, WHITE);
        else
            gfx_sprite(atlas_get(res.hud, "wor_row"), 14, y, 580, 54, WHITE);
        char up[128], badge_buf[16], sub[200];
        upper(up, sizeof(up), h->name);
        if (h->charter[0])
            snprintf(sub, sizeof(sub), "%s  \xC2\xB7  %s", h->artist, h->charter);
        else
            snprintf(sub, sizeof(sub), "%s", h->artist);
        uint32_t bc = 0;
        const char * badge = hit_badge(h, &bc, badge_buf, sizeof(badge_buf));
        float bw = badge ? font_width(res.ui, badge, 20) + 16 : 0;
        font_draw_fit(res.ui, up, 40, y + 4, 26, 520 - bw, dim ? RGBA(130, 125, 120, 255) : on ? RGBA(255, 236, 170, 255)
                                                                                                 : RGBA(235, 235, 235, 255),
                      ALIGN_LEFT);
        font_draw_fit(res.ui, sub, 42, y + 28, 20, 500 - bw, dim ? RGBA(110, 105, 100, 255)
                                                                       : on ? RGBA(255, 210, 140, 255)
                                                                            : RGBA(170, 170, 175, 255), ALIGN_LEFT);
        if (badge)
            font_draw_shadow(res.ui, badge, 572, y + 16, 20, bc, ALIGN_RIGHT);
    }
    if (!nrows)
        font_draw_fit(res.ui, status, 304, 260, 26, 560, RGBA(230, 225, 215, 255), ALIGN_CENTER);
    else if (more || dl_searching())
        font_draw(res.ui, dl_searching() ? "..." : "more below", 304, 130 + DL_ROWS * 56, 18,
                  RGBA(170, 170, 170, 255), ALIGN_CENTER);
    // what room's left on the card, looked at every few seconds
    static long long room = -1;
#ifndef GHV_PS5
    static int room_wait;
    if (--room_wait <= 0) {
        room = plat_free_bytes();
        room_wait = 180;
    }
#endif
    char room_t[100] = "";
    if (room >= 0) {
        char free_t[40], used_t[40];
        snprintf(free_t, sizeof(free_t), room >= (1LL << 30) ? "%.1f GB free" : "%.0f MB free",
                 room >= (1LL << 30) ? room / 1073741824.0 : room / 1048576.0);
        long long used = songs_total_bytes();
        if (used >= 0) {
            if (used >= (1LL << 30))
                snprintf(used_t, sizeof(used_t), "songs: %.1f GB", used / 1073741824.0);
            else
                snprintf(used_t, sizeof(used_t), "songs: %d MB", (int)(used / 1048576));
            snprintf(t, sizeof(t), "%s   %s", free_t, used_t);
        } else
            snprintf(t, sizeof(t), "%s", free_t);
        snprintf(room_t, sizeof(room_t), "%.99s", t);
        font_draw_shadow(res.ui, t, 936, ui_new() ? 57 : 68, ui_new() ? 16 : 20, room < (200LL << 20) ? RGBA(255, 120, 100, 255) : RGBA(190, 230, 190, 255),
                         ALIGN_RIGHT);
    }
    // what's downloading
    char now[160];
    dl_now(now, sizeof(now));
    if (now[0]) {
        snprintf(t, sizeof(t), "Downloading %s", now);
        font_draw_fit(res.ui, t, 24, 470, 20, 570, RGBA(140, 220, 255, 255), ALIGN_LEFT);
    }
    // the chosen one
    float ubx, ubw;
    const float ub = portrait_menu && !dl_panel && !dl_typing ? plat_menu_band(&ubx, &ubw) : 0;
    if (ub > 60) {
        const float foot = SCREEN_H + ub - plat_menu_pad() - 8;
        menu_alone = true;
        gfx_2d_tall(ub);
        if (has)
            dl_card_wide(&cur, 4, 500, 604, foot - 500);
        if (room >= 0 && foot > 560)
            font_draw_fit(res.ui, room_t, 594, foot - 28, 18, 400, room < (200LL << 20) ? RGBA(255, 120, 100, 255) : RGBA(170, 205, 170, 255), ALIGN_RIGHT);
        gfx_2d();
    } else if (has) {
        panel(608, 124, 340, 370);
        draw_cover(dl_art && strcmp(dl_art_id, cur.id) == 0 ? dl_art : NULL, 716, 138, 124);
        float y = 270;
        font_draw_fit(res.ui, cur.name, 630, y, 24, 300, RGBA(255, 220, 160, 255), ALIGN_LEFT);
        y += 26;
        font_draw_fit(res.ui, cur.artist, 630, y, 20, 300, RGBA(230, 230, 230, 255), ALIGN_LEFT);
        y += 22;
        if (cur.album[0]) {
            if (cur.year[0])
                snprintf(t, sizeof(t), "%s (%s)", cur.album, cur.year);
            else
                snprintf(t, sizeof(t), "%s", cur.album);
            font_draw_fit(res.ui, t, 630, y, 18, 300, RGBA(200, 200, 200, 255), ALIGN_LEFT);
            y += 21;
        }
        if (cur.genre[0]) {
            snprintf(t, sizeof(t), "Genre: %s", cur.genre);
            font_draw_fit(res.ui, t, 630, y, 18, 300, RGBA(170, 170, 170, 255), ALIGN_LEFT);
            y += 21;
        }
        int secs = cur.length_ms / 1000;
        if (cur.size > 0)
            snprintf(t, sizeof(t), "%d:%02d   %.1f MB", secs / 60, secs % 60, cur.size / 1048576.0);
        else
            snprintf(t, sizeof(t), "%d:%02d", secs / 60, secs % 60);
        font_draw(res.ui, t, 630, y, 18, RGBA(200, 200, 200, 255), ALIGN_LEFT);
        y += 21;
        if (cur.charter[0]) {
            snprintf(t, sizeof(t), "Charted by %s%s", cur.charter, cur.rock_band ? "  (Rock Band)" : "");
            font_draw_fit(res.ui, t, 630, y, 18, 300, RGBA(170, 170, 170, 255), ALIGN_LEFT);
            y += 22;
        }
        if (cur.comment[0]) {
            font_draw_fit(res.ui, cur.comment, 630, y, 16, 300, RGBA(190, 190, 200, 255), ALIGN_LEFT);
            y += 44;
        }
        // what's in the chart, with how hard: known before it's downloaded
        if (cur.any_parts) {
            y = draw_parts(cur.parts, 0, 630, y);
        }
        // why it failed, why it can't be had, or that there's one already
        char msg[120] = "";
        int pct;
        JobState st = dl_job_state(cur.id, &pct, msg, sizeof(msg));
        uint32_t mc = RGBA(255, 150, 110, 255);
        if (st == JOB_FAILED)
            snprintf(t, sizeof(t), "Failed: %s", msg);
        else if (st == JOB_DONE)
            snprintf(t, sizeof(t), "%s", msg[0] ? msg : "Added to your songs");
        else if (cur.unplayable[0])
            snprintf(t, sizeof(t), "Can't get it: %s", cur.unplayable);
        else if (cur.have_name && st == JOB_NONE)
            snprintf(t, sizeof(t), "You have this song (another chart)");
        else
            t[0] = 0;
        if (st == JOB_DONE || (cur.have_name && st == JOB_NONE && !cur.unplayable[0]))
            mc = RGBA(170, 230, 160, 255);
        draw_wrapped(t, 630, y + 2, 18, 300, 3, mc);
    }
    // the filters over everything (the keyboard still goes on top of them)
    if (dl_panel) {
        dl_panel_draw();
        if (pick_open)
            dl_picker_draw();
    }
    if (dl_typing) {
        // the desktop build's keyboard (the Vita's draws itself over this)
        panel(150, 190, 660, 150);
        snprintf(t, sizeof(t), "%s", dl_site == DL_CHORUS ? "Search Chorus Encore" : "Search RhythmVerse");
        font_draw_shadow(res.ui, t, SCREEN_W / 2, 214, 26, RGBA(255, 230, 150, 255), ALIGN_CENTER);
        gfx_rect(190, 256, 580, 44, RGBA(10, 10, 12, 230));
        snprintf(t, sizeof(t), "%s%s", dl_typed, fmod(now_s, 1.0) < 0.5 ? "_" : " ");
        font_draw_fit(res.ui, t, 204, 264, 28, 552, WHITE, ALIGN_LEFT);
    }
    static const char * help[] = {"btn_cross", "Download", "btn_triangle", "Search", "btn_start", "Filters",
                                  "btn_l", "Site", "btn_square", "Cancel", "btn_select", "Queue",
                                  "btn_circle", "Back"};
    help_bar(help, 14);
    draw_toast();
    if (dl_typing)
        kb_draw();
    gfx_end();
}

// songs the downloader has finished join the library while no song list or song is on screen (their indexes
// mustn't move meanwhile)
// the song list's little covers: a few kept by folder, the least lately drawn going first. Read and unpacked on another core, one put up a frame at most, so
// scrolling never waits on a pile of JPEGs; asked for a few rows ahead (thumb_soon), and let go of when they've gone by first
#define THUMBS 20
static struct {
    char folder[256];
    Tex * tex;              // NULL: the song has no cover (still remembered, so it isn't looked for again)
    double used;
} thumbs[THUMBS];

static struct { char path[300]; double at; } thumb_asked[24];

static void thumb_drop(int k)
{
    if (thumbs[k].tex && art == thumbs[k].tex)      // (the big cover's the same picture)
        art = NULL, art_for = -1;
    tex_free(thumbs[k].tex);
    memset(&thumbs[k], 0, sizeof(thumbs[k]));
}

// a cover's wanted, now or in a moment. False: it can't be had on another core
static bool thumb_ask(const char * path)
{
    int at = -1, old = 0;
    for (int i = 0; i < 24 && at < 0; i++) {
        if (!strcmp(thumb_asked[i].path, path))
            at = i;
        else if (thumb_asked[i].at < thumb_asked[old].at)
            old = i;
    }
    if (at < 0) {
        // (the ones that went by: not read any more)
        for (int i = 0; i < 24; i++)
            if (thumb_asked[i].path[0] && now_s - thumb_asked[i].at > 0.3)
                gfx_ahead_drop(thumb_asked[i].path), thumb_asked[i].path[0] = 0, thumb_asked[i].at = 0, old = i;
        if (strlen(path) >= sizeof(thumb_asked[0].path) || !gfx_ahead(path, TEX_MIPMAP))
            return false;
        gfx_ahead_go();
        if (thumb_asked[old].path[0])
            gfx_ahead_drop(thumb_asked[old].path);
        snprintf(thumb_asked[old].path, sizeof(thumb_asked[0].path), "%s", path);
        at = old;
    }
    thumb_asked[at].at = now_s;
    return true;
}

static int thumb_find(const Song * s)
{
    for (int k = 0; k < THUMBS; k++)
        if (thumbs[k].folder[0] && !strcmp(thumbs[k].folder, s->folder))
            return k;
    return -1;
}

// now: whatever it takes (a screen that's about that song)
static Tex * thumb_have(const Song * s, bool now)
{
    int k = thumb_find(s);
    if (k >= 0) {
        thumbs[k].used = now_s;
        return thumbs[k].tex;
    }
    char path[400];
    snprintf(path, sizeof(path), "%s/album.jpg", s->folder);
    const bool other = thumb_ask(path);
    int is = other ? gfx_ahead_look(path) : AHEAD_NONE;
    if (!now && (thumb_loads >= 1 || is == AHEAD_WAIT))
        return NULL;
    struct stat st;
    for (int i = 0; i < THUMBS; i++)
        k = k < 0 || thumbs[i].used < thumbs[k].used ? i : k;
    thumb_drop(k);
    if (is != AHEAD_MISSING && (is != AHEAD_NONE || stat(path, &st) == 0)) {
        thumb_loads++;
        thumbs[k].tex = tex_load(path, TEX_MIPMAP);
    }
    gfx_ahead_drop(path);
    for (int i = 0; i < 24; i++)
        if (!strcmp(thumb_asked[i].path, path))
            thumb_asked[i].path[0] = 0, thumb_asked[i].at = 0;
    snprintf(thumbs[k].folder, sizeof(thumbs[0].folder), "%s", s->folder);
    thumbs[k].used = now_s;
    return thumbs[k].tex;
}

static Tex * thumb_get(const Song * s)
{
    return thumb_have(s, false);
}

// one that'll be on the screen if the list goes on that way: begun, not waited for
static void thumb_soon(const Song * s)
{
    char path[400];
    if (!s || thumb_find(s) >= 0)
        return;
    snprintf(path, sizeof(path), "%s/album.jpg", s->folder);
    thumb_ask(path);
}

// Songs with no cover get one from the chart site (dl_auto_cover), a song at a time on a background thread; each one
// tried is remembered (covers_tried.txt) so it's asked once. A cover that lands drops the song's thumbnail, to reload
static char (*cover_list)[3][256];
static int cover_n;
static volatile bool cover_running;
static char cover_landed[8][256];
static volatile int cover_lh, cover_lt;

static int cover_worker(void * arg)
{
    (void)arg;
    char tried[600];
    snprintf(tried, sizeof(tried), "%scovers_tried.txt", plat_data_dir());
    // which of them have none, and haven't been asked for: a look at the card for each song of the library (six hundred, in the frame the title came up: a second
    // and a half of it)
    char * done = NULL;
    FILE * tf = fopen(tried, "rb");
    if (tf) {
        fseek(tf, 0, SEEK_END);
        const long sz = ftell(tf);
        fseek(tf, 0, SEEK_SET);
        done = sz >= 0 ? malloc((size_t)sz + 2) : NULL;
        if (done) {
            const size_t tn = fread(done + 1, 1, (size_t)sz, tf);
            done[0] = '\n';
            done[tn + 1] = 0;
        }
        fclose(tf);
    }
    int found = 0, want = 0;
    for (int i = 0; i < cover_n; i++) {
        shrink_wait();
        char p[400], key[300];
        struct stat st;
        snprintf(p, sizeof(p), "%s/album.jpg", cover_list[i][0]);
        snprintf(key, sizeof(key), "\n%s\n", cover_list[i][0]);
        if ((done && strstr(done, key)) || stat(p, &st) == 0)
            continue;
        if (want != i)
            memcpy(cover_list[want], cover_list[i], sizeof(*cover_list));
        want++;
        if (i % 16 == 15)
            plat_sleep_us(4000);        // (the card's for whoever's waiting for it)
    }
    free(done);
    cover_n = want;
    for (int i = 0; i < cover_n; i++) {
        shrink_wait();                  // (a song being played comes first)
        bool ok = dl_auto_cover(cover_list[i][0], cover_list[i][1], cover_list[i][2]);
        FILE * f = fopen(tried, "a");
        if (f) {
            fprintf(f, "%s\n", cover_list[i][0]);
            fclose(f);
        }
        if (ok) {
            found++;
            int nx = (cover_lt + 1) % 8;
            if (nx != cover_lh) {
                snprintf(cover_landed[cover_lt], sizeof(cover_landed[0]), "%s", cover_list[i][0]);
                cover_lt = nx;
            }
        }
        plat_sleep_us(300000);          // (kind to the site)
    }
    if (cover_n)
        plat_log("covers: %d of %d coverless songs found one", found, cover_n);
    free(cover_list);
    cover_list = NULL;
    cover_running = false;
    return 0;
}

static void covers_poll(void)
{
    while (cover_lh != cover_lt) {
        for (int t = 0; t < THUMBS; t++)
            if (!strcmp(thumbs[t].folder, cover_landed[cover_lh]))
                thumb_drop(t);
        art_for = -1;
        cover_lh = (cover_lh + 1) % 8;
    }
#ifdef __EMSCRIPTEN__
    return;                             // (no worker to look with there)
#endif
    static double next;
    static int looked;                  // (how many songs there were then)
    if (next == 0)
        next = now_s + 12;              // (the start has better things to ask the card for)
    if (cover_running || now_s < next || !songs_count() || dl_jobs_active())
        return;
    next = now_s + 300;                 // (songs added meanwhile: looked at again in five minutes)
    int n = songs_count();
    if (n == looked)
        return;
    looked = n;
    cover_list = malloc((size_t)n * sizeof(*cover_list));
    cover_n = 0;
    for (int i = 0; cover_list && i < n; i++) {
        const Song * so = songs_get(i);
        if (!so->artist[0] || !so->name[0])
            continue;
        snprintf(cover_list[cover_n][0], 256, "%s", so->folder);
        snprintf(cover_list[cover_n][1], 256, "%s", so->artist);
        snprintf(cover_list[cover_n][2], 256, "%s", so->name);
        cover_n++;
    }
    if (!cover_n) {
        free(cover_list);
        cover_list = NULL;
        return;
    }
    cover_running = true;
    if (!plat_thread("covers", cover_worker, NULL, PLAT_BACKGROUND)) {
        free(cover_list);
        cover_list = NULL;
        cover_running = false;
    }
}

// what a start leaves for later: the card's own housekeeping, once the title's been up a while and no song's playing
static int chores(void * arg)
{
    (void)arg;
    plat_sleep_us(15000000);
    shrink_wait();
    gfx_cache_trim();
    return 0;
}

// chart updates under way: the new chart's id and the folder it takes the place of
#define SWAP_MAX 64
static struct {
    char id[80];
    char old[256];
} swaps[SWAP_MAX];
static int swaps_n;
static bool upd_was_running, upd_repair;

// a new download that's an update: the old folder goes and the new one takes its name, so its scores still count
static void swap_in_update(char * folder, size_t size)
{
    char ini[460], line[200], src[100] = "";
    snprintf(ini, sizeof(ini), "%s/ghvita.ini", folder);
    FILE * f = fopen(ini, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, "source = ", 9)) {
            snprintf(src, sizeof(src), "%s", line + 9);
            src[strcspn(src, "\r\n ")] = 0;
        }
    fclose(f);
    for (int i = 0; i < swaps_n; i++) {
        if (strcmp(swaps[i].id, src))
            continue;
        int k = songs_find(swaps[i].old);
        if (k >= 0)
            songs_delete(k);
        else
            dl_remove_tree(swaps[i].old);
        if (rename(folder, swaps[i].old) == 0)
            snprintf(folder, size, "%s", swaps[i].old);
        plat_log("update: %s replaced", swaps[i].old);
        swaps[i] = swaps[--swaps_n];
        return;
    }
}

// the update check: when its worker's done, what it found goes in the download queue
static void updates_poll(void)
{
    int done, total, found;
    bool running = dl_updates_progress(&done, &total, &found);
    if (running || !upd_was_running)
        return;
    upd_was_running = false;
    static DlHit hits[64];
    static char old[64][256];
    int n = dl_updates_take(hits, old, 64), queued = 0;
    if (upd_repair) {
        // the same charts again: each installs over its own folder, scores and all
        upd_repair = false;
        for (int i = 0; i < n; i++)
            queued += dl_queue(&hits[i]) ? 1 : 0;
        char t[160];
        int wp, wc, wa;
        dl_updates_reasons(&wp, &wc, &wa);
        if (!n)
            snprintf(t, sizeof(t), "All %d downloaded songs are up to date", total);
        else if (!queued)
            snprintf(t, sizeof(t), "%d outdated, but couldn't download them again: try later", n);
        else {
            char why[100] = "";
            if (wp)
                snprintf(why + strlen(why), sizeof(why) - strlen(why), "%s%d missing parts", why[0] ? ", " : "", wp);
            if (wc)
                snprintf(why + strlen(why), sizeof(why) - strlen(why), "%s%d old charts", why[0] ? ", " : "", wc);
            if (wa)
                snprintf(why + strlen(why), sizeof(why) - strlen(why), "%s%d old audio", why[0] ? ", " : "", wa);
            snprintf(t, sizeof(t), "%d outdated %s updating (%s)", queued, queued == 1 ? "song" : "songs", why);
        }
        say(t);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (swaps_n < SWAP_MAX && dl_queue(&hits[i])) {
            snprintf(swaps[swaps_n].id, sizeof(swaps[0].id), "%s", hits[i].id);
            snprintf(swaps[swaps_n].old, sizeof(swaps[0].old), "%s", old[i]);
            swaps_n++;
            queued++;
        }
    }
    char t[96];
    if (!total)
        snprintf(t, sizeof(t), "No songs from Chorus to check");
    else if (!n)
        snprintf(t, sizeof(t), "All %d Chorus songs are up to date", total);
    else
        snprintf(t, sizeof(t), "%d updated %s downloading", queued, queued == 1 ? "chart" : "charts");
    say(t);
}

static void updates_check(void)
{
    static DlUpdateAsk ask[2000];
    int n = 0;
    for (int i = 0; i < songs_count() && n < 2000; i++) {
        const Song * s = songs_get(i);
        if (strncmp(s->source, "chorus:", 7))
            continue;
        DlUpdateAsk * a = &ask[n++];
        snprintf(a->source, sizeof(a->source), "%s", s->source);
        snprintf(a->name, sizeof(a->name), "%s", s->name);
        snprintf(a->artist, sizeof(a->artist), "%s", s->artist);
        snprintf(a->charter, sizeof(a->charter), "%s", s->charter);
        snprintf(a->folder, sizeof(a->folder), "%s", s->folder);
    }
    if (!n) {
        say("No songs from Chorus to check");
        return;
    }
    if (dl_updates_start(ask, n)) {
        upd_was_running = true;
        char t[64];
        snprintf(t, sizeof(t), "Checking %d songs for newer charts", n);
        say(t);
    }
}

// outdated songs: downloaded songs missing a part their chart has now (installed before this game could convert it:
// drums, vocals...), made by an older chart converter, or with audio from before v228 (gritty highs, MP3s late). The
// site is asked about each; the outdated ones download again into their own folders, scores kept
static void repair_check(void)
{
    static DlUpdateAsk ask[2000];
    int n = 0;
    for (int i = 0; i < songs_count() && n < 2000; i++) {
        const Song * s = songs_get(i);
        if (strncmp(s->source, "chorus:", 7) && strncmp(s->source, "rv:", 3))
            continue;                   // from elsewhere: nothing to fetch it again from
        DlUpdateAsk * a = &ask[n++];
        memset(a, 0, sizeof(*a));
        a->repair = true;
        a->check = true;
        a->have = s->parts;
        a->old_chart = s->chart_ver < CHART_VERSION;
        a->old_audio = shrink_old(s->folder);
        snprintf(a->source, sizeof(a->source), "%s", s->source);
        snprintf(a->name, sizeof(a->name), "%s", s->name);
        snprintf(a->artist, sizeof(a->artist), "%s", s->artist);
        snprintf(a->charter, sizeof(a->charter), "%s", s->charter);
        snprintf(a->folder, sizeof(a->folder), "%s", s->folder);
    }
    if (!n) {
        say("No downloaded songs to check");
        return;
    }
    if (dl_updates_start(ask, n)) {
        upd_was_running = upd_repair = true;
        char t[80];
        snprintf(t, sizeof(t), "Checking %d downloaded %s against their sites", n, n == 1 ? "song" : "songs");
        say(t);
    }
}

static int setlist_n;           // (the setlist, below: songs by number)
static void view_build(void);

// World Tour's songs as the background import finishes them (the made-up starter songs go once they come)
static void take_disc_songs(void)
{
    if (screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME || screen == S_RESULTS)
        return;
    char folder[400], name[120] = "", keep[400] = "";
    int added = 0;
    const int sel_was = sel, pos_was = pos;
    while (disc_songs_take(folder, sizeof(folder))) {
        if (!added)
            snprintf(keep, sizeof(keep), "%s", songs_get(sel) ? songs_get(sel)->folder : "");
        int i = songs_add(folder);
        if (i >= 0) {
            added++;
            snprintf(name, sizeof(name), "%s", songs_get(i)->name);
        }
        for (int t = 0; t < THUMBS && i >= 0; t++)
            if (!strcmp(thumbs[t].folder, folder)) {
                tex_free(thumbs[t].tex);
                memset(&thumbs[t], 0, sizeof(thumbs[t]));
            }
    }
    if (!added)
        return;
    songs_drop_starters();
    // (the list goes on as it was: the song that was chosen, its cover and its music, the rows where they were. It went to its top and began again at every one of 87)
    int k = songs_find(keep);
    sel = k >= 0 ? k : 0;
    if (k >= 0) {
        art_for = art_for == sel_was ? sel : -1;
        preview_for = preview_for == sel_was ? sel : preview_for >= 0 ? sel : -1;
    } else {
        stop_preview();
        art_for = -1;
    }
    view_build();
    top = pos - (pos_was - top) > 0 ? pos - (pos_was - top) : 0;
    setlist_n = 0;
    char t[160];
    if (added == 1)
        snprintf(t, sizeof(t), "Added %s from World Tour", name);
    else
        snprintf(t, sizeof(t), "Added %d World Tour songs", added);
    say(t);
}

static void take_downloads(void)
{
    take_disc_songs();
#ifndef __EMSCRIPTEN__
    covers_poll();
#endif
    updates_poll();
    if (screen == S_SONGS || screen == S_SELECT || screen == S_PRACTICE || screen == S_PLAY || screen == S_PAUSE ||
        screen == S_RESUME || screen == S_RESULTS)
        return;
    char folder[400];
    if (!dl_take_installed(folder, sizeof(folder)))
        return;
    Song * cur = songs_get(sel);
    char keep[400], name[120] = "", t[160];
    snprintf(keep, sizeof(keep), "%s", cur ? cur->folder : "");
    int added = 0;
    do {
        swap_in_update(folder, sizeof(folder));
        int i = songs_add(folder);
        if (i >= 0) {
            added++;
            snprintf(name, sizeof(name), "%s", songs_get(i)->name);
        }
    } while (dl_take_installed(folder, sizeof(folder)));
    int k = songs_find(keep);
    sel = k >= 0 ? k : 0;
    art_for = -1;
    view_stale = true;
    dl_marked = -1;
    // a chart swapped in for an older one keeps the folder: its cover may be new
    for (int t = 0; t < THUMBS; t++) {
        tex_free(thumbs[t].tex);
        memset(&thumbs[t], 0, sizeof(thumbs[t]));
    }
    if (added == 1)
        snprintf(t, sizeof(t), "Added %s", name);
    else
        snprintf(t, sizeof(t), "Added %d songs", added);
    if (added)
        say(t);
}

// ------------------------------------------------------------------------------------------------- the song list

static int first_part(const Song * s)
{
    if (s->parts & (1 << cfg.last_part))
        return cfg.last_part;
    for (int p = 0; p < PART_COUNT; p++)
        if (s->parts & (1 << p))
            return p;
    return 0;
}

// what the chosen song's chart has: many custom charts are Expert only
static void read_diffs(const Song * s)
{
    memset(sel_diffs, 0, sizeof(sel_diffs));
    char path[600];
    snprintf(path, sizeof(path), "%s/notes.vhc", s->folder);
    Chart * c = chart_load(path);
    bool any = false;
    for (int p = 0; c && p < PART_COUNT; p++)
        for (int d = 0; d < DIFF_COUNT; d++) {
            const Part * pt = chart_part(c, p, d);
            if (pt && pt->note_count > 0) {
                sel_diffs[p] |= 1 << d;
                any = true;
            }
        }
    if (c)
        chart_free(c);
    if (vox_exists(s->folder)) {
        sel_diffs[PART_VOCALS] = 0xf;
        any = true;
    }
    if (!any)                       // unreadable: offer what song.ini says (the game will say if it can't)
        for (int p = 0; p < PART_COUNT; p++)
            sel_diffs[p] = s->parts & (1 << p) ? 0xf : 0;
}

// the difficulty the part has nearest to want (the harder one of two as near)
static int nearest_diff(int part, int want)
{
    for (int k = 0; k < DIFF_COUNT; k++) {
        if (want + k < DIFF_COUNT && (sel_diffs[part] & (1 << (want + k))))
            return want + k;
        if (want - k >= 0 && (sel_diffs[part] & (1 << (want - k))))
            return want - k;
    }
    return want;
}

// the part and difficulty screen for a song
// Arcade's own bests: a song's, for each lanes (4, 5) and difficulty, in the player's arcade.txt ("<lanes> <diff>
// <score> <stars> <percent> <fc> <acc> <folder>" a line). Apart from the parts' bests: its chart is the whole band's
enum { ARC_MAX = 2048 };
static struct ArcBest { char folder[200]; uint8_t lanes, diff; Score b; } * arc_b;
static int arc_n;
static char arc_for[400];               // the player whose they are

static void arcade_bests_load(void)
{
    if (!strcmp(arc_for, player_dir()))
        return;
    snprintf(arc_for, sizeof(arc_for), "%s", player_dir());
    arc_n = 0;
    if (!arc_b)
        arc_b = calloc(ARC_MAX, sizeof(*arc_b));
    char path[600], line[400];
    snprintf(path, sizeof(path), "%sarcade.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (!f || !arc_b) {
        if (f)
            fclose(f);
        return;
    }
    while (arc_n < ARC_MAX && fgets(line, sizeof(line), f)) {
        int l, d, sc, st, pc, fc, ac, at = 0;
        if (sscanf(line, "%d %d %d %d %d %d %d %n", &l, &d, &sc, &st, &pc, &fc, &ac, &at) < 7 || !at || (l != 4 && l != 5) ||
            d < 0 || d >= DIFF_COUNT)
            continue;
        struct ArcBest * a = &arc_b[arc_n++];
        snprintf(a->folder, sizeof(a->folder), "%s", line + at);
        a->folder[strcspn(a->folder, "\r\n")] = 0;
        a->lanes = (uint8_t)l;
        a->diff = (uint8_t)d;
        a->b = (Score){sc, (uint8_t)st, (uint8_t)pc, (uint8_t)fc, (uint16_t)ac};
    }
    fclose(f);
}

// (the setting: 1 4-Lane, 2 5-Lane)
static struct ArcBest * arcade_find(const Song * s, int setting, int diff, bool add)
{
    arcade_bests_load();
    int lanes = setting == 2 ? 5 : 4;
    const char * key = strrchr(s->folder, '/') ? strrchr(s->folder, '/') + 1 : s->folder;   // (the card's path can move)
    for (int i = 0; i < arc_n; i++)
        if (arc_b[i].lanes == lanes && arc_b[i].diff == diff && !strcmp(arc_b[i].folder, key))
            return &arc_b[i];
    if (!add || !arc_b || arc_n >= ARC_MAX)
        return NULL;
    struct ArcBest * a = &arc_b[arc_n++];
    memset(a, 0, sizeof(*a));
    snprintf(a->folder, sizeof(a->folder), "%s", key);
    a->lanes = (uint8_t)lanes;
    a->diff = (uint8_t)diff;
    return a;
}

static const Score * arcade_best(const Song * s, int setting, int diff)
{
    static const Score none;
    const struct ArcBest * a = arcade_find(s, setting, diff, false);
    return a ? &a->b : &none;
}

// a run kept if it beat the best (true then)
static bool arcade_record(const Song * s, int setting, int diff, const Score * run)
{
    struct ArcBest * a = arcade_find(s, setting, diff, true);
    if (!a || run->score <= a->b.score)
        return false;
    a->b = *run;
    char path[600];
    snprintf(path, sizeof(path), "%sarcade.txt", player_dir());
    FILE * f = fopen(path, "w");
    if (!f)
        return true;
    for (int i = 0; i < arc_n; i++)
        fprintf(f, "%d %d %d %d %d %d %d %s\n", arc_b[i].lanes, arc_b[i].diff, arc_b[i].b.score, arc_b[i].b.stars,
                arc_b[i].b.percent, arc_b[i].b.fc, arc_b[i].b.acc, arc_b[i].folder);
    fclose(f);
    return true;
}

// GET READY as GH and Stage Tour have it: your rocker for the part, and a row each for who, the instrument, the
// difficulty and the modifiers (the modifiers' rows are the Options' own, defined further down)
static int lobby_row = 2;
enum { LR_ROCKER, LR_PART, LR_DIFF, LR_MODS };
static int lobby_rows(void);
static void lobby_text(int row, char * name, char * value, size_t n);
static void lobby_change(int row, int d);
static int member_for(int part)
{
    return part == PART_DRUMS ? 0 : part == PART_VOCALS ? 1 : part == PART_BASS ? 3 : 2;
}

static bool tour_on;                // (defined with the tour, further down)
static bool rogue_on;

static void run_start_song(int k);
static int run_pick;
static int joined_part(int k)
{
    return arcade_mode ? lobby_join[k].lanes == 5 : lobby_join[k].part;
}
static const char * joined_name(int k)
{
    return arcade_mode ? (joined_part(k) ? "5-Lane" : "4-Lane") : part_name(lobby_join[k].part);
}
// the lobby's steps and READY's rows
enum { LS_PART, LS_DIFF, LS_READY, LS_MEMBER, LS_MODS };
enum { LI_ROCK, LI_MEMBER, LI_MODS, LI_PRACTICE, LI_BATTLE, LI_FACEOFF, LI_ARCADE, LI_HOW, LI_PHONE };
static int lobby_step, lobby_idx;
static bool phone_card;                 // the card with the phones' address and its QR code is up

// the song's parts that have a chart, in the band's order (out may be NULL: just the count)
static int lobby_parts(const Song * s, int * out)
{
    (void)s;
    static const int order[] = {PART_GUITAR, PART_BASS, PART_RHYTHM, PART_KEYS, PART_DRUMS, PART_VOCALS, PART_COOP};
    int n = 0;
    for (int k = 0; k < 7; k++)
        if (sel_diffs[order[k]]) {
            if (out)
                out[n] = order[k];
            n++;
        }
    return n;
}

// the charts Arcade can mix (vocals and co-op are not in its source list): one or fewer is the Solo Mix
static bool arcade_solo_song(void)
{
    static const int order[] = {PART_GUITAR, PART_BASS, PART_RHYTHM, PART_KEYS, PART_DRUMS};
    int n = 0;
    for (int k = 0; k < 5; k++)
        if (sel_diffs[order[k]] && ++n > 1)
            return false;
    return n <= 1;
}

// the rockers for a member: "" (a different one each song), then everyone the game has for it
static int lobby_members(int r, const char ** out, int max)
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    int n = 0, len = (int)strlen(roles[r]);
    if (n < max)
        out[n++] = "";
    for (int i = 0; i < res.band_count && n < max; i++)
        if (strncmp(res.band_names[i], roles[r], len) == 0 && (!res.band_names[i][len] || res.band_names[i][len] == '_'))
            out[n++] = res.band_names[i];
    return n;
}

// how a free seat is taken: its device by name, and its button
static const char * join_words(int seat)
{
    static char t[96];
    const char * n = plat_seat_name(seat);
    if (!strcmp(n, "the keyboard"))
        snprintf(t, sizeof(t), "Keyboard: %s to join", plat_key_name(cfg.key_sc[KM_CROSS]));
    else
        snprintf(t, sizeof(t), "%s", strstr(n, "PS") || strstr(n, "DualS") || strstr(n, "Sony") || strstr(n, "Wireless Controller") || !strncmp(n, "Phone ", 6) ? "Press X to join" : "Press A to join");
    return t;
}

static void lobby_pick_member(int k)
{
    const char * m[256];
    int r = member_for(sel_part), n = lobby_members(r, m, 256);
    if (k >= 0 && k < n)
        snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", m[k]);
}

// somebody else is on this device, and may play this
static bool lobby_joined(void)
{
    return (lobby_join[1].in || lobby_join[2].in || lobby_join[3].in) && !tour_on && !rogue_on;
}

static int lobby_ready_item(const Song * s, int k)
{
    (void)s;
    int items[9], n = 0;
    const bool more = lobby_joined();
    items[n++] = LI_ROCK;
    if (run_ready)
        return k < 0 ? 1 : k == 0 ? LI_ROCK : -1;
    if (more)
        items[n++] = LI_HOW;            // (how they play together: only a joined player's Triangle changed it, said nowhere player 1 looks)
    items[n++] = LI_MEMBER;
    items[n++] = LI_MODS;
    if (!arcade_mode) {
        if (!more)
            items[n++] = LI_PRACTICE;
        if (sel_part != PART_VOCALS && !tour_on && !more)
            items[n++] = LI_BATTLE;
        if (player_count() > 1 && !tour_on && !more)
            items[n++] = LI_FACEOFF;
        if (!tour_on)
            items[n++] = LI_ARCADE;     // (this song in Arcade: the daily one too - the user, "why cant i play the daily
                                        // song in arcade mode")
    }
    if (phone_can() && !touch_only && !tour_on && !rogue_on)
        items[n++] = LI_PHONE;          // (a phone for a controller: a code to scan)
    return k >= 0 && k < n ? items[k] : (k < 0 ? n : -1);
}

static int lobby_count(const Song * s)
{
    switch (lobby_step) {
    case LS_PART: return arcade_mode ? 2 : lobby_parts(s, NULL);
    case LS_DIFF: return DIFF_COUNT;
    case LS_READY: return lobby_ready_item(s, -1);
    case LS_MEMBER: {
        const char * m[256];
        return lobby_members(member_for(sel_part), m, 256);
    }
    default: return lobby_rows() - LR_MODS;
    }
}

// to a step, the cursor on what's picked there
static void lobby_go(const Song * s, int step)
{
    if (lobby_step != step)
        mix_t = now_s;
    lobby_step = step;
    lobby_idx = 0;
    if (step == LS_PART) {
        int parts[PART_COUNT], np = lobby_parts(s, parts);
        for (int k = 0; k < np; k++)
            if (parts[k] == sel_part)
                lobby_idx = k;
        if (arcade_mode)
            lobby_idx = cfg.arcade == 2 ? 1 : 0;
    } else if (step == LS_DIFF)
        lobby_idx = sel_diff;
    else if (step == LS_MEMBER) {
        const char * m[256];
        int r = member_for(sel_part), n = lobby_members(r, m, 256);
        for (int k = 0; k < n; k++)
            if (!strcmp(m[k], cfg.band_pick[r]))
                lobby_idx = k;
    }
}

// Arcade can be built on this part (one with frets, charted)
static bool arcade_can(int part)
{
    return part != PART_VOCALS && sel_diffs[part];       // (drums alone too: Arcade puts them on the frets)
}

static void open_select(const Song * s)
{
    speed_back();
    if (mp_picking) {
        // the lobby's song, picked: back there with it
        mp_picking = false;
        mp_choose((Song *)s);
        go(S_MLOBBY);
        return;
    }
    read_diffs(s);
    sel_part = first_part(s);
    for (int p = 0; !sel_diffs[sel_part] && p < PART_COUNT; p++)
        if (sel_diffs[p])
            sel_part = p;
    if (arcade_mode) {
        // Arcade builds its chart from the whole band at the difficulty picked; it starts from a part with frets
        // (the guitar's first), whose difficulties are the ones offered
        static const int order[] = {PART_GUITAR, PART_RHYTHM, PART_KEYS, PART_BASS, PART_COOP, PART_DRUMS};
        for (int k = 0; k < 6; k++)
            if (sel_diffs[order[k]]) {
                sel_part = order[k];
                break;
            }
    }
    want_diff = cfg.last_diff;
    sel_diff = nearest_diff(sel_part, want_diff);
    lobby_row = LR_DIFF;
    lobby_go(s, arcade_mode || lobby_parts(s, NULL) > 1 ? LS_PART : LS_DIFF);
    if (arcade_mode)
        say(arcade_solo_song() ? "Arcade Solo Mix: this song's one chart, played two hands across the lanes, no strum."
                               : "Arcade mixes the band into one 4 or 5-lane chart: no strum, press the lanes.");
    go(S_SELECT);
}

// the chosen song's cover, big: the list's own of it (it was read and unpacked a second time)
static void load_art(const Song * s)
{
    art = thumb_have(s, true);
    art_for = sel;
}

// (each frame it's on the screen: the list doesn't let it go)
static void art_keep(void)
{
    const Song * s = art && art_for >= 0 ? songs_get(art_for) : NULL;
    const int k = s ? thumb_find(s) : -1;
    if (k >= 0)
        thumbs[k].used = now_s;
}

static bool del_ask, list_menu;
static int list_row;
static void open_replays(Song * s, int back);
static double group_t;              // a jump just happened: its heading shows for a moment

static bool has_text(const char * in, const char * word, size_t n)
{
    for (; *in; in++)
        if (strncasecmp(in, word, n) == 0)
            return true;
    return false;
}

// every word found somewhere in what's known of the song
static bool song_matches(const Song * s, const char * text)
{
    while (*text) {
        while (*text == ' ')
            text++;
        size_t n = strcspn(text, " ");
        if (n && !has_text(s->name, text, n) && !has_text(s->artist, text, n) && !has_text(s->album, text, n) &&
            !has_text(s->genre, text, n) && !has_text(s->charter, text, n) && !has_text(s->year, text, n))
            return false;
        text += n;
    }
    return true;
}

// five stars or better on any part at any difficulty
static bool song_starred(const Song * s)
{
    for (int p = 0; p < PART_COUNT; p++)
        for (int d = 0; d < DIFF_COUNT; d++)
            if (s->best[p][d].stars >= 5)
                return true;
    return false;
}

static bool song_shown(const Song * s)
{
    // played, but not in the last 30 days (plays from before times were kept count as long ago)
    long month_ago = (long)time(NULL) - 30L * 24 * 3600;
    if ((show == SHOW_FAVS && !s->fav) || (show == SHOW_NEW && s->plays) ||
        (show == SHOW_STALE && (!s->plays || s->last_played > month_ago)) ||
        (show == SHOW_UNSTARRED && (!s->plays || song_starred(s))) ||
        (show == SHOW_NOGOLD && (!s->plays || song_has_gold(s))) ||
        (show == SHOW_SHORT && (s->length_ms <= 0 || s->length_ms > 180000)) ||
        (show == SHOW_LONG && s->length_ms <= 360000) ||
        (show >= SHOW_PART && !(s->parts & (1 << (show - SHOW_PART)))))
        return false;
    return song_matches(s, find_text);
}

// the list again, staying on the song it was on, or as near as the list allows
static void view_build(void)
{
    int n = songs_count();
    if (n > view_cap) {
        int * more = realloc(view, (size_t)(n + 256) * sizeof(int));
        if (more)
            view = more, view_cap = n + 256;
        else
            n = view_cap;               // (what fits)
    }
    view_n = 0;
    int near = 0;
    for (int i = 0; i < n; i++)
        if (song_shown(songs_get(i))) {
            if (i <= sel)
                near = view_n;
            view[view_n++] = i;
        }
    pos = near;
    view_stale = false;
    if (view_n && view[pos] != sel) {
        sel = view[pos];
        sel_t = now_s;
    }
}

static const char * show_name(void)
{
    static char t[32];
    if (show == SHOW_FAVS)
        return "Favourites";
    if (show == SHOW_NEW)
        return "Not played yet";
    if (show == SHOW_STALE)
        return "Not played in a month";
    if (show == SHOW_UNSTARRED)
        return "Played, never 5 stars";
    if (show == SHOW_NOGOLD)
        return "Played, no gold medal yet";
    if (show == SHOW_SHORT)
        return "Short (3 min or less)";
    if (show == SHOW_LONG)
        return "Long (over 6 min)";
    if (show >= SHOW_PART) {
        snprintf(t, sizeof(t), "Has %s", part_name(show - SHOW_PART));
        return t;
    }
    return "All songs";
}

static void change_sort(int d)
{
    Song * cur = songs_get(sel);
    char keep[256];
    snprintf(keep, sizeof(keep), "%s", cur ? cur->folder : "");
    cfg.sort = (cfg.sort + d + SORT_COUNT) % SORT_COUNT;
    songs_sort(cfg.sort);
    int k = songs_find(keep);
    sel = k >= 0 ? k : 0;
    art_for = preview_for = -1;
    view_stale = true;
    config_save();
}

// the next song under another heading
static void jump_group(int dir)
{
    char from[64], g[64];
    songs_group(songs_get(view[pos]), cfg.sort, from, sizeof(from));
    int p = pos;
    // past the last heading: round to the first (and back from the first to the last)
    {
        bool more = false;
        for (int q = pos + dir; q >= 0 && q < view_n && !more; q += dir) {
            songs_group(songs_get(view[q]), cfg.sort, g, sizeof(g));
            more = strcmp(g, from) != 0;
        }
        if (!more && view_n > 0) {
            p = dir > 0 ? 0 : view_n - 1;
            if (dir < 0) {
                // the top of the last heading
                songs_group(songs_get(view[p]), cfg.sort, from, sizeof(from));
                while (p > 0) {
                    songs_group(songs_get(view[p - 1]), cfg.sort, g, sizeof(g));
                    if (strcmp(g, from) != 0)
                        break;
                    p--;
                }
            }
            pos = p;
            group_t = now_s;
            return;
        }
    }
    while (p + dir >= 0 && p + dir < view_n) {
        p += dir;
        songs_group(songs_get(view[p]), cfg.sort, g, sizeof(g));
        if (strcmp(g, from) == 0)
            continue;
        // going back: to the top of the heading before
        while (dir < 0 && p > 0) {
            char up[64];
            songs_group(songs_get(view[p - 1]), cfg.sort, up, sizeof(up));
            if (strcmp(up, g) != 0)
                break;
            p--;
        }
        break;
    }
    pos = p;
    group_t = now_s;
}

// Select: what to sort by, what to show, this song
static void disc_progress(float done, const char * what)
{
    // the import takes minutes on a Vita: it mustn't sleep in the middle (nothing is pressed meanwhile)
    plat_keep_awake();
    res_loading(done, what);
}

// the image's venues and band in (true: all of them). The image stays: an update with a better importer makes them
// again from it
static void disc_songs_go(const char * iso)
{
    for (int i = 0; i < songs_count(); i++)
        if (!strncmp(songs_get(i)->source, "ghwt:", 5))
            disc_songs_have(songs_get(i)->source + 5, songs_get(i)->folder);
    disc_songs_start(iso);
}

static bool disc_run(const char * iso)
{
    // one import at a time in a data folder: two game windows importing at once each deleted the other's venues
    // (each removes the old model before moving its new one in, and the other had already moved the shared temp file)
    char lock[600];
    snprintf(lock, sizeof(lock), "%sdisc/importing.lock", plat_data_dir());
    struct stat ls;
    if (stat(lock, &ls) == 0 && time(NULL) - ls.st_mtime < 3 * 3600) {
        plat_log("disc: another import is running here (%s)", lock);
        return false;
    }
    FILE * lf = fopen(lock, "w");
    if (lf)
        fclose(lf);
    plat_log("disc: importing %s", iso);
    disc_songs_stop();          // (its songs read the same tables)
    plat_busy(true);
    bool all = disc_import(iso, disc_progress);
    plat_busy(false);
    remove(lock);
    res_band_list();            // World Tour's rockers, if they came in
    disc_songs_go(iso);         // and its songs, in the background
    return all;
}

static int disc_venues(void)
{
    const char * d = disc_venue_dir();
    int n = 0;
    if (d) {
        char p[600];
        snprintf(p, sizeof(p), "%sdone.txt", d);
        FILE * f = fopen(p, "r");
        if (f) {
            if (fscanf(f, "%d", &n) != 1)
                n = 0;
            fclose(f);
        }
    }
    return n;
}

static void scan_progress(int found, const char * converting);

// songs played one after another, each with its results, like a set at a gig
enum { SETLIST_MAX = 20 };
static int setlist[SETLIST_MAX], setlist_n, setlist_at = -1;

static int setlist_find(int song)
{
    for (int i = 0; i < setlist_n; i++)
        if (setlist[i] == song)
            return i;
    return -1;
}

static void list_menu_update(void)
{
    enum { ROWS = 12 };
    Song * s = songs_get(sel);
    if (repeat & BTN_UP)
        list_row = (list_row + ROWS - 1) % ROWS;
    if (repeat & BTN_DOWN)
        list_row = (list_row + 1) % ROWS;
    int d = repeat & BTN_LEFT ? -1 : repeat & BTN_RIGHT ? 1 : 0;
    if (repeat & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT))
        ui_sound(SND_UI_MOVE);
    if (d && list_row == 0)
        change_sort(d);
    if (d && list_row == 1) {
        show = (show + d + SHOW_PART + PART_COUNT) % (SHOW_PART + PART_COUNT);
        view_stale = true;
    }
    if (pressed & BTN_CROSS) {
        ui_sound(SND_UI_SELECT);
        if (list_row == 0)
            change_sort(1);
        else if (list_row == 1) {
            show = (show + 1) % (SHOW_PART + PART_COUNT);
            view_stale = true;
        } else if (list_row == 2 && s) {
            songs_set_fav(s, !s->fav);
            if (show == SHOW_FAVS)
                view_stale = true;
        } else if (list_row == 3 && s) {
            del_ask = true;
            setlist_n = 0;              // songs are by number: a gone one moves the rest
            list_menu = false;
        } else if (list_row == 4) {
            // songs changed by hand on a PC can keep their folder's time: this reads them all
            songs_again();
            list_menu = false;
        } else if (list_row == 5 && s) {
            int at = setlist_find(sel);
            if (at >= 0) {
                memmove(setlist + at, setlist + at + 1, (setlist_n - at - 1) * sizeof(setlist[0]));
                setlist_n--;
            } else if (setlist_n < SETLIST_MAX)
                setlist[setlist_n++] = sel;
        } else if (list_row == 6 && setlist_n) {
            setlist_at = 0;
            memset(&gig, 0, sizeof(gig));
            sel = setlist[0];
            list_menu = false;
            stop_preview();
            open_select(songs_get(sel));
            pressed = repeat = 0;
            return;
        } else if (list_row == 7)
            setlist_n = 0;
        else if (list_row == 8) {
            updates_check();
            list_menu = false;
        } else if (list_row == 11 && s) {
            list_menu = false;
            stop_preview();
            open_replays(s, S_SONGS);
            pressed = repeat = 0;
            return;
        } else if (list_row == 10) {
            repair_check();
            list_menu = false;
        } else if (list_row == 9 && view_n) {
            // a gig of five songs picked at random from what the list shows, played as a setlist
            setlist_n = 0;
            for (int tries = 0; setlist_n < 5 && setlist_n < view_n && tries < 200; tries++) {
                int k = view[rand() % view_n];
                if (setlist_find(k) < 0)
                    setlist[setlist_n++] = k;
            }
            setlist_at = 0;
            memset(&gig, 0, sizeof(gig));
            sel = setlist[0];
            list_menu = false;
            stop_preview();
            open_select(songs_get(sel));
            pressed = repeat = 0;
            return;
        }
    }
    if (pressed & (BTN_CIRCLE | BTN_SELECT)) {
        ui_sound(SND_UI_BACK);
        list_menu = false;
    }
    pressed = repeat = 0;
}

static void list_menu_draw(const Song * s)
{
    dim_all(RGBA(0, 0, 0, 170));
    panel(200, 62, 560, 440);
    char rows[12][64];
    snprintf(rows[0], sizeof(rows[0]), "Sort by   %s", sort_name(cfg.sort));
    snprintf(rows[1], sizeof(rows[1]), "Show   %s", show_name());
    snprintf(rows[2], sizeof(rows[2]), "%s", s && s->fav ? "Take out of favourites" : "Add to favourites");
    snprintf(rows[3], sizeof(rows[3]), "Delete this song");
    snprintf(rows[4], sizeof(rows[4]), "Read the whole card again");
    snprintf(rows[5], sizeof(rows[5]), "%s", setlist_find(sel) >= 0 ? "Take out of the setlist" : "Add to the setlist");
    snprintf(rows[6], sizeof(rows[6]), "Play the setlist (%d %s)", setlist_n, setlist_n == 1 ? "song" : "songs");
    snprintf(rows[7], sizeof(rows[7]), "Clear the setlist");
    int done, total, found;
    if (!upd_repair && dl_updates_progress(&done, &total, &found))
        snprintf(rows[8], sizeof(rows[8]), "Checking for newer charts %d/%d", done, total);
    else
        snprintf(rows[8], sizeof(rows[8]), "Check for newer charts");
    snprintf(rows[9], sizeof(rows[9]), "Random gig: 5 songs from this list");
    if (upd_repair && dl_updates_progress(&done, &total, &found))
        snprintf(rows[10], sizeof(rows[10]), "Checking for outdated songs %d/%d", done, total);
    else
        snprintf(rows[10], sizeof(rows[10]), "Find outdated songs (missing parts, old audio)");
    snprintf(rows[11], sizeof(rows[11]), "Replays of this song");
    for (int i = 0; i < 12; i++) {
        float y = 72 + i * 35.6f;
        tap_item(224, y - 4, 512, 36, i - list_row);
        if (i == list_row)
            select_bar(224, y - 4, 512, 37, WHITE);
        font_draw_fit(res.ui, rows[i], SCREEN_W / 2, y + 2, 28, 460, i == list_row ? RGBA(255, 230, 150, 255)
                                                                                   : RGBA(220, 215, 205, 255), ALIGN_CENTER);
    }
}

// the chosen song, on a card: its cover, what it is, how hard each part of it is, your best on it
static void song_card(Song * s, float cx, float cy, float cw, float ch)
{
    char t[200];
    gfx_round_rect(cx - 1, cy - 1, cw + 2, ch + 2, 7, RGBA(150, 158, 176, 255), RGBA(110, 118, 136, 255));
    gfx_round_rect(cx, cy, cw, ch, 6, RGBA(26, 30, 40, 252), RGBA(19, 22, 30, 252));
    float cs = 150, ax = cx + (cw - cs) / 2, ay = cy + 12;
    gfx_rect(ax - 1, ay - 1, cs + 2, cs + 2, RGBA(60, 68, 86, 255));
    draw_cover(art_for == sel ? art : NULL, ax, ay, cs);
    float y = ay + cs + 10, lx = cx + 14, lw = cw - 28;
    font_draw_fit(res.ui, s->name, lx, y, 20, lw, WHITE, ALIGN_LEFT);
    y += 24;
    font_draw_fit(res.ui, s->artist, lx, y, 15, lw, STC_INFO_DIM, ALIGN_LEFT);
    y += 18;
    if (s->album[0]) {
        if (s->year[0])
            snprintf(t, sizeof(t), "%s (%s)", s->album, s->year);
        else
            snprintf(t, sizeof(t), "%s", s->album);
        font_draw_fit(res.ui, t, lx, y, 14, lw, STC_INFO_DIM, ALIGN_LEFT);
        y += 17;
    }
    y += 4;
    gfx_rect(lx, y, lw, 1, RGBA(52, 60, 78, 255));
    y += 7;
    // the grey rows: a name left, its value right
    int secs = s->length_ms / 1000;
    char v[96];
    const uint32_t kc = RGBA(170, 178, 196, 255), vc = RGBA(220, 224, 234, 255);
    snprintf(v, sizeof(v), "%02d:%02d", secs / 60, secs % 60);
    font_draw(res.ui, "Duration", lx, y, 13, kc, ALIGN_LEFT);
    font_draw(res.ui, v, lx + lw, y, 13, vc, ALIGN_RIGHT);
    y += 16;
    if (s->genre[0]) {
        font_draw(res.ui, "Genre", lx, y, 13, kc, ALIGN_LEFT);
        font_draw_fit(res.ui, s->genre, lx + lw, y, 13, lw - 80, vc, ALIGN_RIGHT);
        y += 16;
    }
    if (s->charter[0]) {
        font_draw(res.ui, "Charted by", lx, y, 13, kc, ALIGN_LEFT);
        font_draw_fit(res.ui, s->charter, lx + lw, y, 13, lw - 80, vc, ALIGN_RIGHT);
        y += 16;
    }
    // the parts it has: each its name and its difficulty as Stage Tour's blue bar of steps
    songs_guess_tiers(s);
    for (int p = 0; p < PART_COUNT && y < cy + ch - 34; p++) {
        if (!(s->parts & (1 << p)))
            continue;
        int tr = s->diff[p] < 0 ? 0 : s->diff[p];
        font_draw(res.ui, part_name(p), lx, y, 13, kc, ALIGN_LEFT);
        for (int d = 0; d < 6; d++)
            gfx_rect(lx + lw - 6 * 13 + d * 13, y + 3, 10, 9,
                     d < tr ? (s->guessed & (1 << p) ? RGBA(180, 140, 80, 255) : RGBA(255, 190, 70, 255)) : RGBA(40, 46, 60, 255));
        y += 16;
    }
    const Score * b = &s->best[first_part(s)][cfg.last_diff];
    if (b->score) {
        gfx_rect(lx, cy + ch - 30, lw, 1, RGBA(52, 60, 78, 255));
        snprintf(t, sizeof(t), "%d", b->score);
        font_draw(res.ui, "Best", lx, cy + ch - 23, 14, kc, ALIGN_LEFT);
        snprintf(v, sizeof(v), "%d   %d%%%s", b->score, b->percent, b->fc ? "   FC" : "");
        font_draw(res.ui, v, lx + lw, cy + ch - 23, 14, RGBA(255, 214, 90, 255), ALIGN_RIGHT);
    }
}

// the same, wider than it's tall
static void song_card_wide(Song * s, float cx, float cy, float cw, float ch)
{
    char t[200];
    const float cs = fminf(ch - 28, cw * 0.40f), lx = cx + 14 + cs + 18, lw = cx + cw - 16 - lx;
    gfx_round_rect(cx - 1, cy - 1, cw + 2, ch + 2, 7, RGBA(150, 158, 176, 255), RGBA(110, 118, 136, 255));
    gfx_round_rect(cx, cy, cw, ch, 6, RGBA(26, 30, 40, 252), RGBA(19, 22, 30, 252));
    if (cs < 40)
        return;
    draw_cover(art_for == sel ? art : NULL, cx + 14, cy + 14, cs);
    float y = cy + 12;
    font_draw_shrink(res.ui, s->name, lx, y, 32, 0.6f, lw, WHITE, ALIGN_LEFT);
    y += 38;
    font_draw_fit(res.ui, s->artist, lx, y, 24, lw, STC_INFO, ALIGN_LEFT);
    y += 32;
    snprintf(t, sizeof(t), "%d:%02d%s%s%s%s", s->length_ms / 60000, s->length_ms / 1000 % 60, s->genre[0] ? "    " : "", s->genre, s->year[0] ? "    " : "", s->year);
    font_draw_fit(res.ui, t, lx, y, 21, lw, RGBA(170, 178, 196, 255), ALIGN_LEFT);
    y += 36;
    // under the cover, what else is known of it
    float uy = cy + 14 + cs + 10;
    if (s->album[0] && uy + 24 < cy + ch) {
        font_draw_fit(res.ui, s->album, cx + 14, uy, 19, cs, RGBA(205, 210, 222, 255), ALIGN_LEFT);
        uy += 26;
    }
    if (s->charter[0] && uy + 24 < cy + ch) {
        snprintf(t, sizeof(t), "Charted by %s", s->charter);
        font_draw_fit(res.ui, t, cx + 14, uy, 19, cs, RGBA(150, 158, 176, 255), ALIGN_LEFT);
    }
    songs_guess_tiers(s);
    int np = 0;
    for (int p = 0; p < PART_COUNT; p++)
        np += (s->parts >> p) & 1;
    const float rh = fminf(42, (cy + ch - 46 - y) / (np > 0 ? np : 1)), fs = fminf(25, rh * 0.78f);
    for (int p = 0; p < PART_COUNT && rh > 12; p++) {
        if (!(s->parts & (1 << p)))
            continue;
        const int tr = s->diff[p] < 0 ? 0 : s->diff[p];
        font_draw(res.ui, part_name(p), lx, y, fs, RGBA(205, 210, 222, 255), ALIGN_LEFT);
        for (int d = 0; d < 6; d++)
            gfx_rect(lx + lw - (6 - d) * 24, y + rh * 0.22f, 20, rh * 0.42f, d < tr ? (s->guessed & (1 << p) ? RGBA(180, 140, 80, 255) : RGBA(255, 190, 70, 255)) : RGBA(40, 46, 60, 255));
        y += rh;
    }
    const Score * b = &s->best[first_part(s)][cfg.last_diff];
    if (b->score) {
        gfx_rect(lx, cy + ch - 42, lw, 1, RGBA(52, 60, 78, 255));
        snprintf(t, sizeof(t), "%d   %d%%%s", b->score, b->percent, b->fc ? "   FC" : "");
        font_draw(res.ui, "Best", lx, cy + ch - 35, 22, RGBA(170, 178, 196, 255), ALIGN_LEFT);
        font_draw_fit(res.ui, t, lx + lw, cy + ch - 35, 22, lw - 60, RGBA(255, 214, 90, 255), ALIGN_RIGHT);
    }
}

// who stands on GET READY for role r: the player's own choice, else the first there is
static const char * lobby_who(int r)
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    if (cfg.band_pick[r][0])
        return cfg.band_pick[r];
    for (int i = 0; i < res.band_count; i++)
        if (strncmp(res.band_names[i], roles[r], strlen(roles[r])) == 0)
            return res.band_names[i];
    return NULL;
}

// the rows just off the list's either end: their covers begun, for when it goes that way
static void thumbs_near(int base, int rows, int n)
{
    for (int r = 1; r <= 4; r++) {
        if (base + rows + r < n)
            thumb_soon(songs_get(view[base + rows + r]));
        if (base - r >= 0 && base - r < n)
            thumb_soon(songs_get(view[base - r]));
    }
}

static void song_list(void)
{
    if (view_stale)
        view_build();
    int n = view_n;
    const int rows = 7;
    if (dl_typing) {
        // searching the library: the same keyboard as the downloader's
        kb_update();
        pressed = repeat = 0;
        if (view_stale)
            view_build();
        n = view_n;
    }
    if (list_menu) {
        list_menu_update();
        if (screen != S_SONGS)
            return;             // the setlist's started: this list has no say in the song now
    }
    if (view_stale)
        view_build();
    n = view_n;
    if (del_ask) {
        if (pressed & BTN_CROSS) {
            stop_preview();
            art_for = -1;
            songs_delete(sel);
            sel = sel >= songs_count() ? songs_count() - 1 : sel;
            sel = sel < 0 ? 0 : sel;
            view_stale = true;
            del_ask = false;
            ui_sound(SND_UI_SELECT);
        } else if (pressed & BTN_CIRCLE)
            del_ask = false;
        pressed = repeat = 0;
        if (view_stale)
            view_build();
        n = view_n;
    }
    if (pressed & BTN_SELECT) {
        list_menu = true;
        list_row = 0;
        pressed = repeat = 0;
        ui_sound(SND_UI_SELECT);
    }
    if (pressed & BTN_TRIANGLE) {
        snprintf(dl_typed, sizeof(dl_typed), "%s", find_text);
        dl_typing = true;
        kb_library = true;
        pressed = repeat = 0;
        ui_sound(SND_UI_SELECT);
    }
    int old = pos;
    if (n) {
        if (repeat & BTN_UP)
            pos--;
        if (repeat & BTN_DOWN)
            pos++;
        if (repeat & BTN_LEFT)
            pos -= rows;
        if (repeat & BTN_RIGHT)
            pos += rows;
        if (repeat & (BTN_L | BTN_R))
            jump_group(repeat & BTN_L ? -1 : 1);
        if (pressed & BTN_SQUARE)
            pos = rand() % n;
        if (pos < 0)
            pos = (repeat & BTN_UP) && old == 0 ? n - 1 : 0;
        if (pos >= n)
            pos = (repeat & BTN_DOWN) && old == n - 1 ? 0 : n - 1;
        sel = view[pos];
    }
    if (pos != old && !touch_scroll) {
        ui_sound(SND_UI_MOVE);
        sel_t = now_s;
    }
    // a finger on the list: the rows go with it (and glide on after a flick); the choice stays on the screen
    static float scroll_px;         // how far down the list it's scrolled, in pixels (a row is 56)
    float scroll_max = n > rows ? (float)(n - rows) * 56 : 0;
    list_scrolls = true;
    if (touch_scroll != 0 && n) {
        scroll_px += touch_scroll;
        scroll_px = scroll_px < 0 ? 0 : scroll_px > scroll_max ? scroll_max : scroll_px;
        top = (int)(scroll_px / 56);
        int lo = top + (scroll_px - top * 56 > 28 ? 1 : 0), hi = top + rows - 1 < n - 1 ? top + rows - 1 : n - 1;
        if (pos < lo)
            pos = lo;
        if (pos > hi)
            pos = hi;
        if (pos != old)
            sel_t = now_s;
        sel = view[pos];
    }
    if (pos < top)
        top = pos;
    if (pos >= top + rows)
        top = pos - rows + 1;
    if (top > 0 && top + rows > n)
        top = n > rows ? n - rows : 0;
    if (touch_scroll == 0 && !touch_dragging)
        scroll_px += ((float)top * 56 - scroll_px) * (fabsf(top * 56 - scroll_px) < 0.5f ? 1 : 0.3f);   // settles on a row
    Song * s = n ? songs_get(sel) : NULL;
    if (pressed & BTN_CIRCLE) {
        // back out of a search first
        ui_sound(SND_UI_BACK);
        if (find_text[0]) {
            find_text[0] = 0;
            view_stale = true;
            return;
        }
        stop_preview();
        go(S_MAIN);
        menu_index = arcade_mode ? 1 : 0;     // (back on QUICKPLAY or ARCADE)
        return;
    }
    if (pressed & BTN_START) {
        options_from = S_SONGS;
        stop_preview();
        go(S_OPTIONS);
        return;
    }
    if ((pressed & BTN_CROSS) && s) {
        ui_sound(SND_UI_SELECT);
        open_select(s);
        return;
    }
    // the cover once the choice settles, then the preview
    // (resting on a song: whoever stands on GET READY read ahead, for when it's opened)
    if (s && now_s - sel_t > 0.9 && screen_frames > 60) {
        const int r = member_for(first_part(s));
        game_rocker_ahead(r, lobby_who(r));
    }
    // (its big cover as soon as the list has it: not waited for)
    if (s && art_for != sel && now_s - sel_t > 0.12 && (thumb_get(s) || thumb_find(s) >= 0))
        load_art(s);
    if (s && preview_for != sel && now_s - sel_t > 0.5) {
        stop_preview();
        const char * stems[MAX_STEMS];
        for (int i = 0; i < s->stem_count; i++)
            stems[i] = s->stems[i];
        audio_preview(s->folder, stems, s->stem_count, s->preview_ms / 1000.0, 0.8f, 1.0f);
        preview_for = sel;
    }
    if (preview_for == sel && s && audio_song_time() > s->preview_ms / 1000.0 + 28)
        audio_song_fade(0, 2.0f);

    gfx_begin(0, 0, 0);
    gfx_2d();
    char t[160];
    if (ui_new()) {
        // Stage Tour's song list (built from its own pieces in the user's recording - the Tour's framed panel, its song
        // buttons, its song card): the paisley ground, one framed panel; the songs down the left as dark boxes edged in
        // a hairline, the chosen one lit violet; on the right the chosen song's card as Stage Tour draws one - its cover,
        // the title in white, the artist and album in blue, a hairline, then its numbers in grey rows
        menu_back(WHITE);
        const float fx = 14, fy = 34, fw = SCREEN_W - 28, fh = SCREEN_H - 78, colx = 618;
        stm_frame(fx, fy, fw, fh, arcade_mode ? "Arcade" : "Quickplay");
        if (find_text[0])
            snprintf(t, sizeof(t), "\"%s\"   %d OF %d", find_text, n, songs_count());
        else if (show != SHOW_ALL)
            snprintf(t, sizeof(t), "%s   %d OF %d", show_name(), n ? pos + 1 : 0, n);
        else
            snprintf(t, sizeof(t), "%d / %d   BY %s", n ? pos + 1 : 0, n, sort_name(cfg.sort));
        char tu[160];
        upper(tu, sizeof(tu), t);
        font_draw_fit(res.ui, tu, portrait_menu ? colx - 8 : fx + fw - 18, fy + 18, portrait_menu ? 21 : 17, portrait_menu ? 360 : 420, RGBA(170, 180, 200, 255), ALIGN_RIGHT);
        gfx_rect(colx, fy + 53, 1, fh - 53, RGBA(46, 53, 69, 255));
        thumb_loads = 0;
        int base = (int)floorf(scroll_px / 56);
        float frac = scroll_px - base * 56.0f;
        gfx_clip(0, 100, colx, rows * 56 + 4);
        {
            // the rows' boxes first, then the highlight gliding to the chosen one over them (it jumped), then what's
            // in the rows
            const float bx = fx + 14, bw = colx - fx - 28, bh = 50;
            for (int r = 0; r <= rows && base + r < n; r++) {
                if (base + r < 0)
                    continue;
                float y = 104 + r * 56 - frac;
                gfx_rect(bx, y, bw, bh, RGBA(46, 51, 64, 255));
                gfx_rect_grad(bx + 1, y + 1, bw - 2, bh - 2, RGBA(25, 28, 37, 255), RGBA(15, 17, 23, 255));
            }
            if (n) {
                float y = 104 + glide(GL_SONGS, pos * 56.0f) - scroll_px;
                const float q[4][3] = {{bx, y, 0}, {bx + bw, y, 0}, {bx + bw, y + bh, 0}, {bx, y + bh, 0}};
                const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                const uint32_t cc[4] = {STC_SEL_L, STC_SEL_R, STC_SEL_R, STC_SEL_L};
                gfx_tex(NULL);
                gfx_quad(q, uv, cc);
                gfx_rect_grad(bx + 1, y + 1, bw - 2, bh / 2, RGBA(255, 255, 255, 26), RGBA(255, 255, 255, 4));
                uint32_t e = STC_EDGE;
                gfx_rect(bx, y, bw, 1, e), gfx_rect(bx, y + bh - 1, bw, 1, e), gfx_rect(bx, y, 1, bh, e), gfx_rect(bx + bw - 1, y, 1, bh, e);
                gfx_rect(bx + 4, y + 6, 3, bh - 12, STC_TICK);
            }
        }
        for (int r = 0; r <= rows && base + r < n; r++) {
            if (base + r < 0)
                continue;
            int i = view[base + r];
            Song * x = songs_get(i);
            float y = 104 + r * 56 - frac, bx = fx + 14, bw = colx - fx - 28, bh = 50;
            bool on = base + r == pos;
            if (y > 90 && y + 54 < 104 + rows * 56 + 14 && !del_ask)
                tap_item(bx, y, bw, bh, base + r - pos);
            Tex * th = thumb_get(x);
            float tx = bx + 6, ty = y + 5, ts = bh - 10;
            gfx_rect(tx - 1, ty - 1, ts + 2, ts + 2, RGBA(60, 68, 86, 255));
            if (th)
                gfx_sprite(&(Sprite){th, 0, 0, 1, 1, ts, ts}, tx, ty, ts, ts, WHITE);
            else {
                gfx_rect(tx, ty, ts, ts, RGBA(24, 27, 36, 255));
                if (res.logo)
                    gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, tx + 3, ty + ts * 0.25f, ts - 6, (ts - 6) * 0.645f, RGBA(150, 150, 150, 200));
            }
            char up[128];
            upper(up, sizeof(up), x->name);
            const Score * b = &x->best[first_part(x)][cfg.last_diff];
            float room = b->acc || b->stars ? 300 : 440;
            font_draw_shrink(res.display, up, tx + ts + 12, y + 4, 24, 0.68f, room, WHITE, ALIGN_LEFT);
            font_draw_fit(res.ui, x->artist, tx + ts + 12, y + 28, 15, room, on ? STC_INFO : STC_INFO_DIM, ALIGN_LEFT);
            if (b->stars)
                draw_stars(b->stars, bx + bw - 108, y + 27, 16);
            draw_medal(medal_of(b), bx + bw - 14, y + 16, 8);
            draw_rank(b, bx + bw - 96, y + 3, 20);
            if (x->fav)
                gfx_sprite(atlas_get(res.hud, "hud_star_gold"), tx + ts - 12, ty + ts - 12, 14, 14, WHITE);
        }
        thumbs_near(base, rows, n);
        gfx_clip_off();
        if (!n) {
            font_draw(res.ui, find_text[0] ? "NO SONG MATCHES THAT" : "NO SONGS HERE", (fx + colx) / 2, 240, 28, WHITE, ALIGN_CENTER);
            font_draw(res.ui, find_text[0] ? (touch_only ? "Back clears the search" : bt("{O} clears the search")) : touch_only ? "" : bt("{SE} changes what's shown"),
                      (fx + colx) / 2, 280, 18, RGBA(150, 160, 180, 255), ALIGN_CENTER);
        }
        if (s && now_s - group_t < 0.9) {
            char g[64];
            songs_group(s, cfg.sort, g, sizeof(g));
            float a = now_s - group_t < 0.6 ? 1 : (float)((0.9 - (now_s - group_t)) / 0.3);
            if (g[0]) {
                char gu[64];
                upper(gu, sizeof(gu), g);
                gfx_rect(170, 240, 280, 70, fade_alpha(RGBA(20, 22, 32, 240), a));
                gfx_rect(170, 240, 280, 1, fade_alpha(STC_EDGE, a));
                gfx_rect(170, 309, 280, 1, fade_alpha(STC_EDGE, a));
                font_draw_fit(res.display, gu, 310, 250, 50, 260, fade_alpha(WHITE, a), ALIGN_CENTER);
            }
        }
        if (s) {
            float ubx, ubw;
            const float ub = portrait_menu ? plat_menu_band(&ubx, &ubw) : 0;
            if (ub > 60) {
                // (held upright: under the list and as wide, down to the pad. It was the wide page's right half again, a stamp in the middle)
                const float foot = SCREEN_H + ub - plat_menu_pad() - 8;
                menu_alone = true;
                gfx_2d_tall(ub);
                song_card_wide(s, fx + 4, 508, colx - fx - 8, foot - 508);
                gfx_2d();
            } else
                song_card(s, colx + 18, fy + 66, fx + fw - colx - 36, fh - 80);
        }
    } else {
    menu_back(WHITE);
    if (art && art_for == sel) {
        // the chosen song's cover, huge and soft behind the list, fading in as it changes
        static int cover_for = -1;
        static double cover_t;
        if (cover_for != sel) {
            cover_for = sel;
            cover_t = now_s;
        }
        float a = (float)((now_s - cover_t) / 0.4);
        a = a > 1 ? 1 : a;
        gfx_sprite(&(Sprite){art, 0, 0, 1, 1, 256, 256}, 0, (SCREEN_H - SCREEN_W) / 2, SCREEN_W, SCREEN_W,
                   RGBA(255, 255, 255, (int)(110 * a)));
        gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 120));
    }
    banner(arcade_mode ? "ARCADE" : "QUICKPLAY");
    if (find_text[0])
        snprintf(t, sizeof(t), "\"%s\"   %d of %d", find_text, n, songs_count());
    else if (show != SHOW_ALL)
        snprintf(t, sizeof(t), "%s   %d of %d", show_name(), n ? pos + 1 : 0, n);
    else
        snprintf(t, sizeof(t), "%d / %d   by %s", n ? pos + 1 : 0, n, sort_name(cfg.sort));
    font_draw_fit(res.ui, t, SCREEN_W - 24, 30, 24, 420, RGBA(230, 230, 230, 255), ALIGN_RIGHT);
    // the list: each row with its cover
    thumb_loads = 0;
    // the rows where the scroll has them (a part of one at either end, cut at the list's edges)
    int base = (int)floorf(scroll_px / 56);
    float frac = scroll_px - base * 56.0f;
    // World Tour's setlist: its stitched black panel behind the songs (the crest over the top), the chosen song on its
    // red-over-white strip, the names in its own menu face
    bool wt_list = !ui_new() && wt_ui(WTUI_SETPANEL) && wt_ui(WTUI_STRIP);
    if (ui_new())
        panel(8, 96, 600, rows * 56 + 16);
    if (wt_list) {
        // the panel without its crest: drawn whole, the crest sat on the first two songs. The cloth from under it
        // (v .30..86), its own bottom edge (v .86..1) under that, and the same edge turned over as the top
        Tex * sp = wt_ui(WTUI_SETPANEL);
        Sprite s = {sp, 0, 0, 1, 1, (float)sp->w, (float)sp->h};
        const float top = 40, bot = 548, eh = 66, px = -24, pw = 640;    // (its stitching clear of the covers and the names)
        gfx_sprite_uv(&s, px, top, pw, eh, 0, 1, 1, 0.86f, WHITE);
        gfx_sprite_uv(&s, px, top + eh, pw, bot - top - 2 * eh, 0, 0.30f, 1, 0.86f, WHITE);
        gfx_sprite_uv(&s, px, bot - eh, pw, eh, 0, 0.86f, 1, 1, WHITE);
    }
    gfx_clip(0, 102, 610, rows * 56 + 2);
    for (int r = 0; r <= rows && base + r < n; r++) {
        if (base + r < 0)
            continue;
        int i = view[base + r];
        Song * x = songs_get(i);
        float y = 104 + r * 56 - frac;
        bool on = base + r == pos;
        // (not while it asks about deleting one: a tap on a row came as Cross, the yes, and deleted the song)
        if (y > 90 && y + 54 < 104 + rows * 56 + 14 && !del_ask)
            tap_item(14, y, 580, 54, base + r - pos);
        if (wt_list) {
            if (on) {
                // (the strip's cloth is the middle of its picture: 12%..88% across, 22%..79% down)
                Tex * st = wt_ui(WTUI_STRIP);
                gfx_sprite_uv(&(Sprite){st, 0, 0, 1, 1, st->w, st->h}, 8, y - 4, 594, 62, 0.115f, 0.22f, 0.88f, 0.79f, WHITE);
            } else
                gfx_rect(26, y + 53, 556, 1, RGBA(160, 160, 160, 60));     // (the panel's own rows: a faint stitch between)
        } else if (on)
            select_bar(14, y, 580, 54, WHITE);
        else if (ui_new())
            gfx_rect(26, y + 53, 556, 1, RGBA(255, 255, 255, 18));
        else
            gfx_sprite(atlas_get(res.hud, "wor_row"), 14, y, 580, 54, WHITE);
        Tex * th = thumb_get(x);
        gfx_rect(26, y + 5, 44, 44, RGBA(0, 0, 0, 160));
        if (th)
            gfx_sprite(&(Sprite){th, 0, 0, 1, 1, 44, 44}, 26, y + 5, 44, 44, WHITE);
        else if (res.logo)
            gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, 29, y + 15, 38, 24, RGBA(150, 150, 150, 200));
        char up[128];
        upper(up, sizeof(up), x->name);
        if (wt_list) {
            // the title in World Tour's menu face (white on the strip's red), the artist under it (dark on its white)
            font_draw_shrink(TITLE_FONT, up, 82, y + 2, 28, 0.68f, 480, on ? WHITE : RGBA(225, 220, 210, 255), ALIGN_LEFT);
            font_draw_fit(res.ui, x->artist, 84, y + 29, 20, x->best[first_part(x)][cfg.last_diff].acc ? 340 : 370,
                          on ? RGBA(40, 30, 30, 255) : RGBA(165, 160, 155, 255), ALIGN_LEFT);
        } else {
        font_draw_shrink(res.ui, up, 82, y + 4, 26, 0.68f, 480, on ? RGBA(255, 236, 170, 255) : RGBA(235, 235, 235, 255),
                      ALIGN_LEFT);
        font_draw_fit(res.ui, x->artist, 84, y + 28, 20, x->best[first_part(x)][cfg.last_diff].acc ? 340 : 370,
                      on ? RGBA(255, 210, 140, 255) : RGBA(170, 170, 175, 255),
                      ALIGN_LEFT);
        }
        const Score * b = &x->best[first_part(x)][cfg.last_diff];
        if (b->stars)
            draw_stars(b->stars, 470, y + 30, 18);
        draw_medal(medal_of(b), 572, y + 39, 9);
        draw_rank(b, 440, y + 24, 22);
        if (x->fav)
            gfx_sprite(atlas_get(res.hud, "hud_star_gold"), 56, y + 34, 18, 18, WHITE);
    }
    thumbs_near(base, rows, n);
    gfx_clip_off();
    if (!n) {
        font_draw_shadow(res.ui, find_text[0] ? "No song matches that" : "No songs here", 304, 240, 30,
                         RGBA(240, 235, 225, 255), ALIGN_CENTER);
        font_draw(res.ui, find_text[0] ? (touch_only ? "BACK clears the search" : bt("{O} clears the search")) : touch_only ? "" : bt("{SE} changes what's shown"), 304, 282, 22,
                  RGBA(190, 190, 190, 255), ALIGN_CENTER);
    }
    // the heading a jump landed on
    if (s && now_s - group_t < 0.9) {
        char g[64];
        songs_group(s, cfg.sort, g, sizeof(g));
        float a = now_s - group_t < 0.6 ? 1 : (float)((0.9 - (now_s - group_t)) / 0.3);
        if (g[0]) {
            gfx_rect(160, 236, 300, 84, fade_alpha(RGBA(0, 0, 0, 215), a));
            font_draw_fit(TITLE_FONT, g, 310, 250, 56, 280, fade_alpha(RGBA(255, 225, 150, 255), a), ALIGN_CENTER);
        }
    }
    // the details
    if (s) {
        panel(608, 96, 340, 396);
        draw_cover(art_for == sel ? art : NULL, 698, 112, 160);
        float y = 280;
        font_draw_fit(res.ui, s->artist, 630, y, 24, 300, RGBA(255, 220, 160, 255), ALIGN_LEFT);
        y += 26;
        if (s->album[0]) {
            if (s->year[0])
                snprintf(t, sizeof(t), "%s (%s)", s->album, s->year);
            else
                snprintf(t, sizeof(t), "%s", s->album);
            font_draw_fit(res.ui, t, 630, y, 20, 300, RGBA(220, 220, 220, 255), ALIGN_LEFT);
            y += 22;
        }
        int secs = s->length_ms / 1000;
        snprintf(t, sizeof(t), "%d:%02d  %s", secs / 60, secs % 60, s->genre);
        font_draw_fit(res.ui, t, 630, y, 20, 300, RGBA(200, 200, 200, 255), ALIGN_LEFT);
        y += 22;
        if (s->charter[0]) {
            snprintf(t, sizeof(t), "Charted by %s", s->charter);
            font_draw_fit(res.ui, t, 630, y, 18, 300, RGBA(170, 170, 170, 255), ALIGN_LEFT);
            y += 22;
        }
        // the parts it has, with the chart's difficulty tier as bars
        int8_t tier[PART_COUNT];
        songs_guess_tiers(s);
        for (int p = 0; p < PART_COUNT; p++)
            tier[p] = s->parts & (1 << p) ? (s->diff[p] < 0 ? 0 : s->diff[p]) : -1;
        draw_parts(tier, s->guessed, 630, y + 4);
        const Score * b = &s->best[first_part(s)][cfg.last_diff];
        if (b->score) {
            snprintf(t, sizeof(t), "Best %d   %d%%%s", b->score, b->percent, b->fc ? "   FC" : "");
            font_draw(res.ui, t, 630, 456, 20, RGBA(255, 230, 160, 255), ALIGN_LEFT);
        }
    }
    }
    // (a phone's one Jump button goes on to the next heading: as L it went back, and did nothing at the top)
    static const char * help[] = {"btn_cross", "Play", "btn_circle", "Back", "btn_triangle", "Search", "btn_square",
                                  "Random", "btn_l", "Jump", "btn_select", "Menu", "btn_start", "Options"};
    static const char * help_touch[] = {"btn_cross", "Play", "btn_circle", "Back", "btn_triangle", "Search", "btn_square",
                                        "Random", "btn_r", "Jump", "btn_select", "Menu", "btn_start", "Options"};
    static const char * help_del[] = {"btn_cross", "Delete", "btn_circle", "Keep"};
    if (del_ask)
        help_bar(help_del, 4);          // (it said tap Delete or Keep below, and the buttons said Play and Back)
    else
        help_bar(touch_only ? help_touch : help, 14);
    if (list_menu)
        list_menu_draw(s);
    if (del_ask && s) {
        dim_all(RGBA(0, 0, 0, 200));
        font_draw(res.ui, "Delete this song?", SCREEN_W / 2, 200, 34, WHITE, ALIGN_CENTER);
        font_draw_shrink(res.ui, s->name, SCREEN_W / 2, 250, 30, 0.6f, 800, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        font_draw(res.ui, touch_only ? "Tap Delete or Keep below" : bt("{X} delete   {O} keep"), SCREEN_W / 2, 310, 26, RGBA(220, 220, 230, 255), ALIGN_CENTER);
        tap_btn(0, 0, SCREEN_W, SCREEN_H - 50, BTN_CIRCLE);    // a tap anywhere else keeps it
    }
    if (dl_typing)
        kb_draw();
    gfx_end();
}

// -------------------------------------------------------------------------------------------- part and difficulty

static bool select_starting;        // ✕ was pressed: that frame says LOADING, the next one loads the song
static bool tour_on;                // the song comes from the tour: it counts there, and that's where it goes back to

static bool rogue_back;              // the song was a run's: back to the run
static bool rogue_on;                // (rogue.inc: a run's song is being played)
static void run_after(const Result * r);
static bool run_wind_ready(void);
static void run_wind_use(void);
static int from_list(void)
{
    if (rogue_back) {
        rogue_back = false;
        return S_ROGUE;
    }
    return tour_on ? S_TOUR : S_SONGS;
}

static int tour_leg, tour_gig, tour_slot;
// the last gig of a leg ends on a boss battle: its encore against a rival who's tougher every two legs
static bool tour_boss(void)
{
    return tour_on && tour_slot == TOUR_ENCORE && tour_gig == TOUR_GIGS - 1;
}

static int tour_boss_level(void)
{
    return tour_leg / 2 > 3 ? 3 : tour_leg / 2;
}

// the lobby on World Tour's 3D soundcheck stage (tests for now: GHV_LOBBYSET)
static bool lobby_live_set(void)
{
#ifdef __vita__
    return false;
#else
    return getenv("GHV_LOBBYSET") != NULL;
#endif
}

static void draw_phone_card(void);
static void draw_select(const Song * s, bool loading)
{
    gfx_begin(0, 0, 0);
    gfx_2d();
    bool arc = arcade_mode;
    char t[160];
    // the stage you're about to play on, empty, filling the screen (Stage Tour's lobby is its stage)
    {
        const char * zone = tour_on ? tour_zone(tour_leg, tour_gig)
                            : strcmp(cfg.venue, "song") && strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic") ? cfg.venue
                                                                                                                    : "recordstore";
        // (sharp, its light turned down so it's behind the menu and not in it: out of focus it was a smear - "this blur on the menus is weird")
        bool live_set = lobby_live_set() && wt_stage_draw_at(true);
        Tex * v = live_set ? NULL : ground_pic(zone);
        float tall = 0;
        if (touch_only)
            menu_upright_foot(&tall);
        int ww, wh;
        gfx_window_size(&ww, &wh);
        if (v && (tall > 0 || abs(ww * SCREEN_H - wh * SCREEN_W) > wh * 16) && gfx_window_begin()) {
            menu_ground_tall(WHITE, v);      // (the whole screen's, not the picture's strip of it)
            gfx_window_end();
        } else if (v)
            gfx_sprite(&(Sprite){v, 0, 0, 1, 1, 960, 544}, 0, 0, SCREEN_W, SCREEN_H, RGBA(112, 109, 118, 255));
        else if (!live_set)
            menu_back(RGBA(150, 150, 150, 255));
        if (tall <= 0) {
            gfx_rect_grad(0, 0, SCREEN_W, 110, RGBA(0, 0, 0, 190), RGBA(0, 0, 0, 0));
            gfx_rect_grad(0, SCREEN_H - 160, SCREEN_W, 160, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 200));
        }
        // a pool of stage light where the rocker stands
        const Sprite * glow = atlas_get(res.game, "glow");
        gfx_blend(BLEND_ADD);
        gfx_sprite(glow, -80, -60, 460, 420, RGBA(255, 235, 200, 70));
        gfx_blend(BLEND_ALPHA);
    }
    // A phone held upright has it laid out for it: the song across the top, the rocker, and the steps as wide as the screen under them. (It was the wide page's left part, and its right
    // part again below, too small to read; and three slots for controllers nobody plugs into a phone in their hand)
    float ubx, ubw;
    const float ub = portrait_menu ? plat_menu_band(&ubx, &ubw) : 0, up_foot = SCREEN_H + ub - plat_menu_pad() - 8;
    const bool up = ub > 60;
    if (up) {
        menu_alone = true, menu_want0 = 257, menu_want1 = 703;
        gfx_2d_tall(ub);
    }
    // the players' slots along the bottom: yours lit, the others waiting to join
    const float slot_y = 448, slot_h = 40, slot_w = 220, px0 = 18;
    for (int k = 0; ui_new() && k < 4 && !up; k++) {
        // the new menus' cards: navy, a hairline, a colour strip each player's own; yours the menus' red bar
        static const uint32_t pc[4] = {RGBA(255, 186, 64, 255), RGBA(84, 170, 255, 255), RGBA(110, 220, 120, 255), RGBA(200, 120, 255, 255)};
        float x = px0 + k * (slot_w + 13);
        bool joined = k > 0 && lobby_join[k].in && !tour_on && !rogue_on;
        if (k == 0) {
            select_bar(x, slot_y, slot_w, slot_h, WHITE);
            snprintf(t, sizeof(t), "%s", player_name(player_current()));
            char up[64];
            upper(up, sizeof(up), t);
            font_draw_fit(res.display, up, x + slot_w / 2, slot_y + 6, 28, slot_w - 24, WHITE, ALIGN_CENTER);
            continue;
        }
        gfx_rect(x, slot_y, slot_w, slot_h, RGBA(52, 60, 78, joined ? 255 : 160));
        gfx_rect(x + 1, slot_y + 1, slot_w - 2, slot_h - 2, RGBA(16, 19, 27, joined ? 240 : 200));
        if (joined) {
            gfx_rect(x + 1, slot_y + 1, 4, slot_h - 2, pc[k]);
            snprintf(t, sizeof(t), "P%d", k + 1);
            font_draw(res.display, t, x + 14, slot_y + 6, 28, pc[k], ALIGN_LEFT);
            const char * pick = cfg.band_pick[member_for(lobby_join[k].part)];
            const char * who = pick[0] ? (res_band_title(pick) ? res_band_title(pick) : pick) : "The song's own";
            snprintf(t, sizeof(t), "%s  %s", joined_name(k), diff_name(lobby_join[k].diff));
            font_draw_fit(res.ui, t, x + 50, slot_y + 3, 16, slot_w - 58, WHITE, ALIGN_LEFT);
            const bool here = plat_seat_there(k);
            snprintf(t, sizeof(t), "%s  -  %s", arc ? tr("Up/Down lanes") : who, here ? plat_seat_name(k) : "unplugged");
            font_draw_fit(res.ui, t, x + 50, slot_y + 21, 13, slot_w - 58, here ? STC_INFO : RGBA(255, 110, 90, 255), ALIGN_LEFT);
        } else {
            bool can = !tour_on && !rogue_on && plat_seat_there(k);
            float pulse = 0.55f + 0.45f * (0.5f + 0.5f * sinf((float)now_s * 2.5f + k));
            font_draw_fit(res.ui, can ? join_words(k) : tour_on || rogue_on ? "Solo on a tour" : "Plug in a controller to join",
                          x + slot_w / 2, slot_y + 12, can ? 16 : 14, slot_w - 20,
                          can ? RGBA(230, 232, 240, (int)(255 * pulse)) : RGBA(120, 126, 140, 255), ALIGN_CENTER);
        }
    }
    for (int k = 0; !ui_new() && k < 4 && !up; k++) {
        float x = px0 + k * (slot_w + 13);
        bool me = k == 0;
        if (me) {
            // (both styles in Stage Dive's red now, edged in gold: the new one's blue sat apart from the game)
            gfx_card(x, slot_y, slot_w, slot_h, 8, RGBA(186, 38, 28, 245), RGBA(110, 16, 12, 245), RGBA(255, 210, 120, 230));
            snprintf(t, sizeof(t), "%s", player_name(player_current()));
            for (char * c = t; *c; c++)
                *c = (char)toupper((unsigned char)*c);
            font_draw_fit(TITLE_FONT, t, x + slot_w / 2, slot_y + 7, 26, slot_w - 24, WHITE, ALIGN_CENTER);
        } else if (lobby_join[k].in && !tour_on && !rogue_on) {
            // a player who joined: their number, part and difficulty, co-op or versus
            gfx_card(x, slot_y, slot_w, slot_h, 8, RGBA(200, 120, 40, 245), RGBA(130, 60, 20, 245), RGBA(255, 210, 140, 220));
            snprintf(t, sizeof(t), "P%d", k + 1);
            font_draw_shadow(TITLE_FONT, t, x + 12, slot_y + 7, 24, WHITE, ALIGN_LEFT);
            {
                // their part and difficulty, and who plays it (Square changes them)
                const char * pick = cfg.band_pick[member_for(lobby_join[k].part)];
                const char * who = pick[0] ? (res_band_title(pick) ? res_band_title(pick) : pick) : "The song's own";
                snprintf(t, sizeof(t), "%s  %s  -  %s", joined_name(k), diff_name(lobby_join[k].diff), who);
            }
            font_draw_fit(res.ui, t, x + 52, slot_y + 4, 16, slot_w - 60, WHITE, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%s", arc ? "Up/Down lanes   Left/Right difficulty" : run_ready ? "Co-op   Square: rocker" : "Y: mode   Square: rocker");
            font_draw_fit(res.ui, t, x + 52, slot_y + 21, 13,
                          slot_w - 60, RGBA(255, 230, 200, 255), ALIGN_LEFT);
        } else {
            // free: how to take it (a controller of its own; the band isn't on a Tour)
            bool can = !tour_on && !rogue_on && plat_seat_there(k);          // (a seat: the keyboard's counts too)
            gfx_card(x, slot_y, slot_w, slot_h, 8, RGBA(20, 20, 26, 170), RGBA(10, 10, 14, 170), RGBA(255, 255, 255, can ? 60 : 30));
            if (can) {
                float pulse = 0.7f + 0.3f * sinf((float)now_s * 3 + k);
                font_draw_fit(res.ui, join_words(k), x + slot_w / 2, slot_y + 11, 17, slot_w - 20,
                              RGBA(230, 230, 240, (int)(255 * pulse)), ALIGN_CENTER);
            } else
                font_draw_fit(res.ui, tour_on || rogue_on ? "Solo on a tour" : "Plug in a controller to join", x + slot_w / 2, slot_y + 12,
                              14, slot_w - 20, RGBA(120, 120, 130, 255), ALIGN_CENTER);
        }
    }
    // your rocker, standing on top of your panel (picking the instrument: the one for the row you're on)
    const float rh = up ? 40 : 28, z = up ? 1.32f : 1, pw = up ? 434 : 300, ph = up ? 70 + 6 * rh + 34 : 266, ppx = up ? 263 : px0, ppy = up ? up_foot - ph - 4 : slot_y - 12 - ph;
    {
        int show_part = sel_part;
        if (lobby_step == LS_PART && !arc) {
            int hp[PART_COUNT], np = lobby_parts(s, hp);
            if (lobby_idx >= 0 && lobby_idx < np)
                show_part = hp[lobby_idx];
        }
        int r = member_for(show_part);
        const char * who = lobby_who(r);
        float ppm = (r == 0 ? 74 : 86) * (up ? fmaxf(0.7f, fminf(1.5f, (ppy - 150) / 180)) : 1);
        menu_rocker(r, who, band_look(r), ppx + pw / 2, ppy - 1.02f * ppm + 2, ppm, 0.35f, 0);
        if (up)
            gfx_2d_tall(ub);            // (the model's drawing goes back to the wide page's: the panel was cut off at its foot)
    }
    // the panel: a dark road case with rounded corners, a metal lid, the steps across its top, its list
    panel(ppx, ppy, pw, ph);            // (each style's own panel: Stage Tour's slate, World Tour's leather)
    gfx_round_rect(ppx - 6, ppy - 8, pw + 12, 12, 5, RGBA(120, 120, 132, 255), RGBA(44, 44, 52, 255));
    {
        // the steps: Instrument > Difficulty > Ready, the one you're on lit
        static const char * const step[3] = {"Instrument", "Difficulty", "Ready"};
        int at = lobby_step <= LS_READY ? lobby_step : LS_READY;
        float sx = ppx + 14;
        for (int k = 0; k < 3; k++) {
            const char * w = k == 0 && arc ? "Lanes" : step[k];
            uint32_t c = k == at ? RGBA(255, 205, 90, 255) : k < at ? RGBA(200, 200, 205, 255)
                                                                                                       : RGBA(105, 105, 112, 255);
            font_draw(res.ui, w, sx, ppy + 10 - (up ? 2 : 0), 15 * z, c, ALIGN_LEFT);
            sx += font_width(res.ui, w, 15 * z) + 6;
            if (k < 2) {
                font_draw(res.ui, ">", sx, ppy + 10 - (up ? 2 : 0), 15 * z, RGBA(105, 105, 112, 255), ALIGN_LEFT);
                sx += 14 * z;
            }
        }
    }
    static const char * const titles[5] = {"CHOOSE YOUR INSTRUMENT", "CHOOSE YOUR DIFFICULTY", "READY TO ROCK?", "BAND MEMBER",
                                           "MODIFIERS"};
    font_draw_fit(TITLE_FONT, arc && lobby_step == LS_PART ? "CHOOSE YOUR LANES" : titles[lobby_step], ppx + 14, ppy + 30 + (up ? 2 : 0), 22 * (up ? 1.2f : 1),
                  pw - 28, WHITE, ALIGN_LEFT);
    gfx_rect(ppx + 12, ppy + 60, pw - 24, 1, RGBA(255, 255, 255, 40));
    int n = lobby_count(s);
    const int rows = 6;
    float ly = ppy + 68;
    int top = lobby_idx - rows / 2;
    top = top > n - rows ? n - rows : top;
    top = top < 0 ? 0 : top;
    const char * mem[256];
    int nm = lobby_step == LS_MEMBER ? lobby_members(member_for(sel_part), mem, 256) : 0;
    int parts[PART_COUNT];
    for (int k = lobby_parts(s, parts); k < PART_COUNT; k++)
        parts[k] = sel_part;            // (a song with no part charted at all: the bests card read whatever was there)
    if (ui_new()) {
        // the rows' backgrounds, then the highlight gliding to the choice (it jumped); a slot of its own each step
        for (int k = top; k < n && k < top + rows; k++)
            gfx_round_rect(ppx + 8, ly + (k - top) * rh, pw - 16, rh - 3, 6, RGBA(255, 255, 255, 14), RGBA(255, 255, 255, 8));
        if (lobby_idx >= top && lobby_idx < top + rows)
            select_bar(ppx + 8, ly + glide(8 + (lobby_step & 7), (float)(lobby_idx - top) * rh), pw - 16, rh - 3, WHITE);
    }
    for (int k = top; k < n && k < top + rows; k++) {
        float y = ly + (k - top) * rh;
        bool on = k == lobby_idx, dim = false;
        char label[96] = "", value[64] = "";
        if (lobby_step == LS_PART)
            snprintf(label, sizeof(label), "%s", arc ? (k ? "5-Lane" : "4-Lane") : part_name(parts[k]));
        else if (lobby_step == LS_DIFF) {
            snprintf(label, sizeof(label), "%s", diff_name(k));
            dim = !(sel_diffs[sel_part] & (1 << k));
        } else if (lobby_step == LS_READY) {
            static const char * const items[9] = {"Rock!", "Band Member", "Modifiers", "Practice", "Battle", "Take turns", "Play in Arcade", "Mode", "Use a phone"};
            const int it = lobby_ready_item(s, k);
            snprintf(label, sizeof(label), "%s", items[it]);
            if (it == LI_HOW)
                snprintf(value, sizeof(value), on ? "< %s >" : "%s", party_name(duo_mode));
        } else if (lobby_step == LS_MEMBER) {
            const char * nmz = k < nm ? mem[k] : "";
            snprintf(label, sizeof(label), "%s", !nmz[0] ? "Random each song" : res_band_title(nmz) ? res_band_title(nmz) : nmz);
            if (k < nm && !strcmp(nmz, cfg.band_pick[member_for(sel_part)]))
                snprintf(value, sizeof(value), "*");
        } else {
            char nm2[64];
            lobby_text(LR_MODS + k, nm2, value, sizeof(value));
            snprintf(label, sizeof(label), "%s", nm2);
        }
        // (a difficulty's row: your stars on it at the right)
        int stars = -1;
        if (lobby_step == LS_DIFF && !dim) {
            const Score * b = arc ? arcade_best(s, cfg.arcade, k) : &s->best[sel_part][k];
            stars = b->score ? b->stars : 0;
        }
        tap_item(ppx + 8, y, pw - 16, rh - 3, k - lobby_idx);
        if (ui_new())
            ;                           // (drawn above: the backgrounds and the gliding highlight)
        else if (on) {
            float b = 0.85f + 0.15f * sinf((float)now_s * 4);
            gfx_round_rect(ppx + 8, y, pw - 16, rh - 3, 6, RGBA(255, 190, 70, (int)(255 * b)), RGBA(225, 130, 30, (int)(255 * b)));
        } else
            gfx_round_rect(ppx + 8, y, pw - 16, rh - 3, 6, RGBA(255, 255, 255, 14), RGBA(255, 255, 255, 8));
        if (ui_new()) {
            char lu[96];
            upper(lu, sizeof(lu), label);
            font_draw_fit(res.display, lu, ppx + 20, y + (up ? 4 : 2), 21 * z, value[0] || stars >= 0 ? pw - 130 * z : pw - 40,
                          on ? WHITE : dim ? RGBA(95, 98, 108, 255) : RGBA(222, 226, 236, 255), ALIGN_LEFT);
        } else
            font_draw_fit(res.ui, label, ppx + 20, y + 3, 19, value[0] || stars >= 0 ? pw - 130 : pw - 40,
                          on ? RGBA(24, 14, 4, 255) : dim ? RGBA(95, 92, 88, 255) : RGBA(232, 232, 238, 255), ALIGN_LEFT);
        if (value[0])
            font_draw_fit(res.ui, value, ppx + pw - 20, y + (up ? 6 : 3), 19 * z, (lobby_step == LS_READY ? 170 : 100) * z, on ? (ui_new() ? WHITE : RGBA(24, 14, 4, 255)) : RGBA(255, 210, 120, 255),
                          ALIGN_RIGHT);
        else if (stars > 0)
            draw_stars(stars, ppx + pw - 20 - 5 * 14 * z * 0.92f, y + (up ? 9 : 5), 14 * z);
    }
    if (n > rows) {
        // where the list is: a thin bar at the panel's right
        float bh = (ph - 80) * rows / n, by = ppy + 68 + (ph - 80 - bh) * top / (n - rows);
        gfx_round_rect(ppx + pw - 6, by, 3, bh, 1, RGBA(255, 255, 255, 80), RGBA(255, 255, 255, 80));
    }
    // what's picked so far, at the panel's foot
    if (lobby_step >= LS_READY) {
        if (arc)
            snprintf(t, sizeof(t), "Arcade %s%s  %s", cfg.arcade == 2 ? "5-Lane" : "4-Lane",
                     arcade_solo_song() ? " Solo Mix" : "", diff_name(sel_diff));
        else
            snprintf(t, sizeof(t), "%s  %s", part_name(sel_part), diff_name(sel_diff));
    } else
        t[0] = 0;
    if (cfg.song_speed != 100) {
        size_t l = strlen(t);
        snprintf(t + l, sizeof(t) - l, song_speed_mine ? "%sSpeed %d%%, this song" : "%sSpeed %d%%", l ? "   " : "", cfg.song_speed);
    }
    // (a speed that isn't the song's own is said so it's seen: in the small print a stray press of R1 went by everybody)
    const float say_z = cfg.song_speed != 100 ? 20 * z : 14 * z;
    font_draw_fit(res.ui, t, ppx + pw / 2, ppy + ph - (up ? 27 : 20) - (say_z - 14 * z), say_z, pw - 24,
                  cfg.song_speed < 100 ? RGBA(255, 160, 90, 255) : RGBA(255, 215, 140, 255), ALIGN_CENTER);
    if (lobby_joined() && !up) {
        // between the two: how they're about to play, and who's in
        const float mx = 330, my = 236, mw = 248, mh = 200;
        panel(mx, my, mw, mh);
        font_draw_fit(TITLE_FONT, party_name(duo_mode), mx + mw / 2, my + 10, 28, mw - 24, RGBA(255, 214, 110, 255), ALIGN_CENTER);
        gfx_rect(mx + 14, my + 44, mw - 28, 1, RGBA(255, 255, 255, 40));
        const float hy = my + 54;
        draw_wrapped(party_how(duo_mode), mx + 16, hy, 16, mw - 32, 6, RGBA(222, 226, 236, 255));
    }
    if (up) {
        // the song, across the top
        panel(ppx, 8, pw, 124);
        draw_cover(art_for == sel ? art : NULL, ppx + 12, 20, 100);
        font_draw_shrink(TITLE_FONT, s->name, ppx + 126, 22, 34, 0.6f, pw - 140, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, s->artist, ppx + 126, 64, 22, pw - 140, RGBA(255, 205, 110, 255), ALIGN_LEFT);
        if (tour_on)
            snprintf(t, sizeof(t), "%s%s", tour_boss() ? "Boss battle at " : tour_slot == TOUR_ENCORE ? "Encore at " : "Live at ", res_venue_title(tour_zone(tour_leg, tour_gig)));
        else if (setlist_at >= 0 && setlist_n > 1)
            snprintf(t, sizeof(t), "Setlist: song %d of %d", setlist_at + 1, setlist_n);
        else
            snprintf(t, sizeof(t), "%d:%02d%s%s", s->length_ms / 60000, s->length_ms / 1000 % 60, s->genre[0] ? "   " : "", s->genre);
        font_draw_fit(res.ui, t, ppx + 126, 94, 18, pw - 140, RGBA(185, 185, 192, 255), ALIGN_LEFT);
    }
    // the song's card at the right: its cover, name, who by, your bests on each difficulty, the chart's tiers
    if (!up) {
        const float cx = 590, cy = 76, cw = 352, ch = 360;     // (its foot level with the left panel's)
        panel(cx, cy, cw, ch);
        draw_cover(art_for == sel ? art : NULL, cx + 16, cy + 16, 112);
        font_draw_shrink(TITLE_FONT, s->name, cx + 142, cy + 18, 28, 0.6f, cw - 156, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, s->artist, cx + 142, cy + 54, 19, cw - 156, RGBA(255, 205, 110, 255), ALIGN_LEFT);
        if (s->album[0]) {
            snprintf(t, sizeof(t), "%s%s%s%s", s->album, s->year[0] ? " (" : "", s->year, s->year[0] ? ")" : "");
            font_draw_fit(res.ui, t, cx + 142, cy + 78, 15, cw - 156, RGBA(185, 185, 192, 255), ALIGN_LEFT);
        }
        snprintf(t, sizeof(t), "%d:%02d%s%s", s->length_ms / 60000, s->length_ms / 1000 % 60, s->genre[0] ? "   " : "", s->genre);
        font_draw_fit(res.ui, t, cx + 142, cy + 98, 15, cw - 156, RGBA(185, 185, 192, 255), ALIGN_LEFT);
        int bp = arc ? -1 : lobby_step == LS_PART && lobby_idx >= 0 && lobby_idx < PART_COUNT ? parts[lobby_idx] : sel_part;
        snprintf(t, sizeof(t), "YOUR BESTS%s%s", arc ? " - ARCADE" : " - ", arc ? "" : part_name(bp));
        for (char * c = t; *c; c++)
            *c = (char)toupper((unsigned char)*c);
        font_draw_fit(res.ui, t, cx + 16, cy + 146, 15, cw - 32, RGBA(160, 160, 170, 255), ALIGN_LEFT);
        for (int d = 0; d < 4; d++) {
            float ry = cy + 170 + d * 34;
            const Score * b = arc ? arcade_best(s, cfg.arcade, d) : &s->best[bp][d];
            bool hl = lobby_step == LS_DIFF ? d == lobby_idx : d == sel_diff && lobby_step > LS_DIFF;
            gfx_round_rect(cx + 12, ry, cw - 24, 30, 6, hl ? RGBA(255, 255, 255, 30) : RGBA(255, 255, 255, 10),
                           hl ? RGBA(255, 255, 255, 20) : RGBA(255, 255, 255, 6));
            font_draw(res.ui, diff_name(d), cx + 22, ry + 5, 17, RGBA(225, 225, 232, 255), ALIGN_LEFT);
            if (b->score) {
                draw_stars(b->stars, cx + 112, ry + 6, 17);
                snprintf(t, sizeof(t), "%d%s", b->score, b->fc ? "  FC" : "");
                font_draw(res.ui, t, cx + cw - 22, ry + 5, 17, b->fc ? RGBA(255, 210, 70, 255) : WHITE, ALIGN_RIGHT);
            } else
                font_draw(res.ui, "-", cx + cw - 22, ry + 5, 17, RGBA(110, 110, 118, 255), ALIGN_RIGHT);
        }
        if (tour_on || (setlist_at >= 0 && setlist_n > 1)) {
            if (tour_on)
                snprintf(t, sizeof(t), "%s%s", tour_boss() ? "Boss battle at " : tour_slot == TOUR_ENCORE ? "Encore at " : "Live at ",
                         res_venue_title(tour_zone(tour_leg, tour_gig)));
            else
                snprintf(t, sizeof(t), "Setlist: song %d of %d", setlist_at + 1, setlist_n);
            font_draw_fit(res.ui, t, cx + 16, cy + ch - 28, 16, cw - 32, RGBA(255, 200, 120, 255), ALIGN_LEFT);
        }
    }
    if (up && loading) {
        gfx_rect(257, ppy + ph / 2 - 46, 446, 92, RGBA(13, 16, 23, 244));
        gfx_rect(257, ppy + ph / 2 - 46, 446, 2, STC_TICK);
        font_draw(res.display ? res.display : res.ui, "LOADING", 480, ppy + ph / 2 - 34, 36, WHITE, ALIGN_CENTER);
        font_draw_fit(res.ui, res_tip(false), 480, ppy + ph / 2 + 12, 18, 420, STC_INFO_DIM, ALIGN_CENTER);
    } else if (loading && ui_new()) {
        // the new style's: a slate strip over the foot, the gold tick, LOADING in its capitals, the tip under
        gfx_rect(0, 466, SCREEN_W, 1, RGBA(52, 60, 78, 255));
        gfx_rect(0, 467, SCREEN_W, SCREEN_H - 467, RGBA(13, 16, 23, 240));
        float lw = font_width(res.display, "LOADING", 30);
        gfx_rect(SCREEN_W / 2 - lw / 2 - 14, 480, 3, 22, STC_TICK);
        font_draw(res.display, "LOADING", SCREEN_W / 2 - lw / 2, 476, 30, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, res_tip(false), SCREEN_W / 2, 512, 16, SCREEN_W - 80, STC_INFO_DIM, ALIGN_CENTER);
    } else if (loading) {
        gfx_rect(0, 480, SCREEN_W, 64, RGBA(0, 0, 0, 200));
        font_draw_shadow(TITLE_FONT, "LOADING", SCREEN_W / 2, 482, 30, RGBA(255, 220, 120, 255), ALIGN_CENTER);
        font_draw(res.ui, res_tip(false), SCREEN_W / 2, 516, 17, RGBA(220, 215, 205, 255), ALIGN_CENTER);
    } else if (phone_card) {
        static const char * const help[] = {"btn_circle", "Back"};
        draw_phone_card();
        help_bar(help, 2);
    } else {
        const char * help[12] = {"btn_cross", "Confirm", "btn_circle", "Back", "btn_up", "Choose"};
        int nh = 6;
        if (lobby_step == LS_MODS || lobby_step == LS_MEMBER)
            help[nh++] = "btn_left", help[nh++] = "Change";
        help[nh++] = "btn_l", help[nh++] = "Speed";
        help_bar(help, nh);
    }
    if (!loading)
        draw_toast();       // (what was said on this screen - no network for a phone, no chart for Arcade, a song that won't start - was shown to nobody)
    if (up)
        gfx_2d();
    gfx_end();
}

// ------------------------------------------------------------------------------------------------------- practice

#define PR_MAX 160
#define PR_ROWS 7

// the song's sections as the chart names them, or every eight bars; one more just ends the last
static struct {
    double t;
    char name[44];
    int notes;
} pr[PR_MAX + 1];
static int pr_count, pr_from, pr_to, pr_top, pr_focus, pr_speed = 100;
// the menu goes a step at a time: where to start, where to end, then how fast
enum { PR_STEP_FROM, PR_STEP_TO, PR_STEP_SET };
static int pr_step, pr_set_row, pr_ramp, pr_target = 100;
static char pr_song[sizeof(((Song *)0)->folder)];
static int pr_song_part = -1, pr_song_diff = -1, pr_song_count;
static bool practicing, practice_starting;

// "verse_1" reads "Verse 1"
static void section_title(char * name)
{
    for (char * c = name; *c; c++)
        if (*c == '_')
            *c = ' ';
    if (name[0] >= 'a' && name[0] <= 'z')
        name[0] -= 32;
}

static void pr_add(double t, const char * name)
{
    if (pr_count == PR_MAX)
        return;
    pr[pr_count].t = t;
    pr[pr_count].notes = 0;
    // a charting tool's "ugc_section_20_40" says nothing
    if (!strncasecmp(name, "ugc", 3))
        snprintf(pr[pr_count].name, sizeof(pr[0].name), "Section %d", pr_count + 1);
    else
        snprintf(pr[pr_count].name, sizeof(pr[0].name), "%s", name);
    section_title(pr[pr_count].name);
    pr_count++;
}

static void read_sections(const Song * s)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/notes.vhc", s->folder);
    int saved_from = pr_from, saved_to = pr_to;
    pr_count = pr_from = pr_to = pr_top = pr_focus = 0;
    Chart * c = chart_load(path);
    if (!c)
        return;
    const Part * p = sel_part == PART_VOCALS ? NULL : chart_part(c, sel_part, sel_diff);
    double end = s->length_ms / 1000.0;
    if (p && p->note_count) {
        const Note * n = &p->notes[p->note_count - 1];
        if ((n->time + (double)n->len) / 1e6 + 1 < end || end <= 0)
            end = (n->time + (double)n->len) / 1e6 + 1;
    }
    if (!c->section_count || c->sections[0].time > 500000)
        pr_add(0, c->section_count ? "Start" : "Bar 1");
    for (int i = 0; i < c->section_count; i++)
        if (c->sections[i].time / 1e6 < end)
            pr_add(c->sections[i].time / 1e6, c->sections[i].name);
    if (!c->section_count)
        for (int i = 0, bar = 0; i < c->beat_count; i++)
            if (c->beats[i].kind == 0 && ++bar % 8 == 1 && bar > 1 && c->beats[i].time / 1e6 < end) {
                char t[16];
                snprintf(t, sizeof(t), "Bar %d", bar);
                pr_add(c->beats[i].time / 1e6, t);
            }
    pr[pr_count].t = end;
    for (int i = 0, k = 0; p && i < p->note_count; i++) {
        while (k + 1 < pr_count && p->notes[i].time / 1e6 >= pr[k + 1].t)
            k++;
        pr[k].notes++;
    }
    pr_to = pr_count - 1;
    chart_free(c);
    // the same song, part and difficulty as last time: the same stretch, picked already
    if (!strcmp(pr_song, s->folder) && pr_song_part == sel_part && pr_song_diff == sel_diff && pr_song_count == pr_count) {
        pr_from = saved_from, pr_to = saved_to;
        pr_step = PR_STEP_SET;
    } else
        pr_step = PR_STEP_FROM;
    pr_focus = pr_step == PR_STEP_SET ? pr_from : 0;
    pr_set_row = 0;
    snprintf(pr_song, sizeof(pr_song), "%s", s->folder);
    pr_song_part = sel_part, pr_song_diff = sel_diff, pr_song_count = pr_count;
}

static int clampi(int v, int lo, int hi);

// the settings rows of practice's last step, as what each is: Up to only while it speeds up
enum { PR_START, PR_SPEED, PR_RAMP, PR_TARGET, PR_METRO };
static int pr_rows(int kinds[5])
{
    int n = 0;
    kinds[n++] = PR_START;
    kinds[n++] = PR_SPEED;
    kinds[n++] = PR_RAMP;
    if (pr_ramp)
        kinds[n++] = PR_TARGET;
    kinds[n++] = PR_METRO;
    return n;
}

static void practice_screen(void)
{
    Song * s = songs_get(sel);
    if (!s || !pr_count) {
        go(S_SELECT);
        return;
    }
    if (practice_starting) {
        practice_starting = false;
        game_practice(pr[pr_from].t, pr[pr_to + 1].t, pr_speed / 100.0f);
        game_practice_ramp(pr_ramp, pr_target);
        if (game_start(s, sel_part, sel_diff)) {
            practicing = true;
            game_set_autoplay(autoplay);
            go(S_PLAY);
            return;
        }
        game_stop();
        plat_log("can't practice %s", s->folder);
    }
    bool moved = false, start = false;
    if (pr_step != PR_STEP_SET) {
        // a cursor over the sections; the end can't come before the start
        int lo = pr_step == PR_STEP_TO ? pr_from : 0, was = pr_focus;
        if (repeat & BTN_UP)
            pr_focus--;
        if (repeat & BTN_DOWN)
            pr_focus++;
        if (repeat & BTN_L)
            pr_focus -= PR_ROWS;
        if (repeat & BTN_R)
            pr_focus += PR_ROWS;
        pr_focus = pr_focus < lo ? lo : pr_focus >= pr_count ? pr_count - 1 : pr_focus;
        moved = pr_focus != was;
        if (pr_step == PR_STEP_FROM)
            pr_from = pr_focus, pr_to = pr_to < pr_from ? pr_from : pr_to;
        else
            pr_to = pr_focus;
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            if (pr_step == PR_STEP_FROM) {
                pr_step = PR_STEP_TO;
                pr_focus = pr_to = pr_from;
            } else {
                pr_step = PR_STEP_SET;
                pr_set_row = 0;
            }
        } else if (pressed & BTN_TRIANGLE) {
            // the whole song in one press
            ui_sound(SND_UI_SELECT);
            pr_from = 0, pr_to = pr_count - 1, pr_focus = 0;
            pr_step = PR_STEP_SET;
            pr_set_row = 0;
        } else if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            if (pr_step == PR_STEP_TO) {
                pr_step = PR_STEP_FROM;
                pr_focus = pr_from;
            } else {
                go(S_SELECT);
                return;
            }
        }
    } else {
        // Start, Speed, Speed up, Up to (only while speeding up), Metronome
        int kinds[5], rows = pr_rows(kinds), was_row = pr_set_row, sp = pr_speed, ra = pr_ramp, ta = pr_target;
        bool me = cfg.metronome;
        if (repeat & BTN_UP)
            pr_set_row = (pr_set_row + rows - 1) % rows;
        if (repeat & BTN_DOWN)
            pr_set_row = (pr_set_row + 1) % rows;
        int dir = (repeat & BTN_LEFT) ? -1 : (repeat & BTN_RIGHT) ? 1 : 0;
        int kind = kinds[pr_set_row];
        if (kind == PR_SPEED)
            pr_speed += 5 * dir;
        else if (kind == PR_RAMP)
            pr_ramp = (pr_ramp / 5 + dir + 3) % 3 * 5;     // off, +5%, +10%
        else if (kind == PR_TARGET)
            pr_target += 5 * dir;
        else if (kind == PR_METRO && dir)
            cfg.metronome = !cfg.metronome;
        pr_speed = pr_speed < 50 ? 50 : pr_speed > 150 ? 150 : pr_speed;
        pr_target = pr_target < 55 ? 55 : pr_target > 150 ? 150 : pr_target;
        if (pr_ramp && pr_target <= pr_speed)
            pr_target = pr_speed + 5 > 150 ? 150 : pr_speed + 5;
        rows = pr_rows(kinds);
        if (pr_set_row >= rows)
            pr_set_row = rows - 1;
        if (me != cfg.metronome)
            config_save();
        moved = pr_set_row != was_row || sp != pr_speed || ra != pr_ramp || ta != pr_target || me != cfg.metronome;
        if (pressed & BTN_CROSS) {
            if (pr_set_row == 0) {
                start = true;
            } else if (kinds[pr_set_row] == PR_METRO) {
                cfg.metronome = !cfg.metronome;
                config_save();
                ui_sound(SND_UI_MOVE);
            } else {
                pr_set_row = 0;
                ui_sound(SND_UI_MOVE);
            }
        } else if (pressed & BTN_START)
            start = true;
        else if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            pr_step = PR_STEP_TO;
            pr_focus = pr_to;
        }
    }
    if (moved)
        ui_sound(SND_UI_MOVE);
    if (start) {
        stop_preview();
        ui_sound(SND_UI_SELECT);
        practice_starting = true;
    }
    if (pr_focus < pr_top)
        pr_top = pr_focus;
    if (pr_focus >= pr_top + PR_ROWS)
        pr_top = pr_focus - PR_ROWS + 1;
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    banner("PRACTICE");
    char t[120];
    static const char * step_name[] = {"Pick where to start", "Pick where to end", "Set the speed"};
    const bool nu = ui_new();
    const float py0 = nu ? 112 : 104, pp = nu ? 53 : 56, hy = nu ? 87 : 64;      // (New: clear of the header's line, its frame's foot)
    font_draw(res.ui, step_name[pr_step], nu ? 30 : 40, hy, 20, RGBA(255, 225, 150, 255), ALIGN_LEFT);
    if (pr_count > PR_ROWS) {
        snprintf(t, sizeof(t), "%d to %d of %d", pr_top + 1, pr_top + PR_ROWS < pr_count ? pr_top + PR_ROWS : pr_count, pr_count);
        font_draw(res.ui, t, 320, hy + 3, 16, RGBA(170, 170, 175, 255), ALIGN_CENTER);
    }
    font_draw(res.ui, "Starts", 490, hy + 3, nu ? 16 : 18, RGBA(170, 170, 175, 255), ALIGN_RIGHT);
    if (sel_part != PART_VOCALS)
        font_draw(res.ui, "Notes", 572, hy + 3, nu ? 16 : 18, RGBA(170, 170, 175, 255), ALIGN_RIGHT);
    for (int r = 0; r < PR_ROWS && pr_top + r < pr_count; r++) {
        int i = pr_top + r;
        float y = py0 + r * pp;
        bool on = i >= pr_from && i <= pr_to, cur = pr_step != PR_STEP_SET && i == pr_focus;
        bool dim = pr_step == PR_STEP_TO && i < pr_from;
        if (pr_step != PR_STEP_SET && !dim)
            tap_item(26, y, 568, 48, i - pr_focus);
        if (nu) {
            // the menus' rows: a dark tile, the stretch picked lit warm with a gold edge, the one you're on the red bar
            gfx_rect(26, y, 568, 48, on ? RGBA(74, 46, 26, 235) : RGBA(0, 0, 0, dim ? 40 : 80));
            if (cur)
                select_bar(26, y, 568, 48, WHITE);
            if (on)
                gfx_rect(26, y, 3, 48, STC_TICK);
        } else {
            gfx_sprite(atlas_get(res.hud, on ? "wor_select" : "wor_row"), 14, y, 580, 54, dim ? RGBA(255, 255, 255, 110) : WHITE);
            if (cur)
                select_bar(22, y + 3, 562, 48, WHITE);      // (a ">" alone was all that told it from the rest picked)
        }
        if (cur && !nu)
            font_draw_shadow(TITLE_FONT, ">", 24, y + 9, 30, RGBA(255, 236, 170, 255), ALIGN_LEFT);
        font_draw_fit(res.ui, pr[i].name, 44, y + (nu ? 11 : 11), nu ? 23 : 28, 376, cur ? RGBA(255, 236, 170, 255) : on ? RGBA(240, 225, 190, 255)
                                                                                         : RGBA(190, 190, 195, dim ? 120 : 255),
                      ALIGN_LEFT);
        int secs = (int)pr[i].t;
        snprintf(t, sizeof(t), "%d:%02d", secs / 60, secs % 60);
        font_draw(res.ui, t, 490, y + 15, 22, RGBA(200, 200, 200, 255), ALIGN_RIGHT);
        if (sel_part != PART_VOCALS) {
            snprintf(t, sizeof(t), "%d", pr[i].notes);
            font_draw(res.ui, t, 572, y + 15, 22, RGBA(255, 200, 110, 255), ALIGN_RIGHT);
            // how dense the section is (notes a second against the song's busiest): the hard parts stand out
            float secs = (float)(pr[i + 1].t - pr[i].t), dens = secs > 0.5f ? pr[i].notes / secs : 0, top = 0.01f;
            for (int k = 0; k < pr_count; k++) {
                float sk = (float)(pr[k + 1].t - pr[k].t);
                if (sk > 0.5f && pr[k].notes / sk > top)
                    top = pr[k].notes / sk;
            }
            float f = dens / top;
            uint32_t dc = f > 0.8f ? RGBA(240, 80, 60, 255) : f > 0.5f ? RGBA(245, 180, 60, 255) : RGBA(110, 210, 110, 255);
            gfx_rect(430, y + 44, 140, 4, RGBA(0, 0, 0, 160));
            gfx_rect(430, y + 44, 140 * f, 4, dc);
        }
    }
    panel(608, 96, nu ? 324 : 340, nu ? 388 : 396);
    menu_want0 = 22, menu_want1 = 598, menu_first = 490;        // (held upright: the sections across the screen, the settings under them)
    menu_sec[0] = 608, menu_sec[1] = nu ? 932 : 948, menu_sec[2] = 96, menu_sec[3] = nu ? 484 : 492;
    font_draw_shrink(TITLE_FONT, s->name, 778, 112, 34, 0.55f, 300, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    snprintf(t, sizeof(t), "%s  %s", part_name(sel_part), diff_name(sel_diff));
    font_draw_fit(res.ui, t, 778, 152, 22, 300, RGBA(230, 230, 230, 255), ALIGN_CENTER);
    // the stretch: from, to, how long, how many notes
    int notes = 0;
    for (int i = pr_from; i <= pr_to; i++)
        notes += pr[i].notes;
    int len = (int)(pr[pr_to + 1].t - pr[pr_from].t + 0.5);
    snprintf(t, sizeof(t), "%s", pr[pr_from].name);
    font_draw(res.ui, "From", 636, 188, 18, RGBA(180, 180, 180, 255), ALIGN_LEFT);
    font_draw_fit(res.ui, t, 636, 206, 24, 290, RGBA(255, 236, 190, 255), ALIGN_LEFT);
    font_draw(res.ui, "To the end of", 636, 238, 18, RGBA(180, 180, 180, 255), ALIGN_LEFT);
    font_draw_fit(res.ui, pr[pr_to].name, 636, 256, 24, 290, RGBA(255, 236, 190, 255), ALIGN_LEFT);
    if (sel_part != PART_VOCALS)
        snprintf(t, sizeof(t), "%d:%02d long, %d notes", len / 60, len % 60, notes);
    else
        snprintf(t, sizeof(t), "%d:%02d long", len / 60, len % 60);
    font_draw(res.ui, t, 636, 288, 18, RGBA(200, 200, 200, 255), ALIGN_LEFT);
    // the settings: live in the last step, a summary before it
    const char * labels[] = {"START", "Speed", "Speed up", "Up to", "Metronome"};
    char vals[5][24] = {""};
    snprintf(vals[PR_SPEED], sizeof(vals[1]), "< %d%% >", pr_speed);
    snprintf(vals[PR_RAMP], sizeof(vals[2]), pr_ramp ? "< +%d%% a clear >" : "< Off >", pr_ramp);
    snprintf(vals[PR_TARGET], sizeof(vals[3]), "< %d%% >", pr_target);
    snprintf(vals[PR_METRO], sizeof(vals[4]), "< %s >", cfg.metronome ? "On" : "Off");
    int kinds[5], rows = pr_rows(kinds);
    const float gap = rows > 4 ? 34 : 40;
    for (int r = 0; r < rows; r++) {
        float y = 318 + r * gap;
        bool cur = pr_step == PR_STEP_SET && r == pr_set_row;
        if (pr_step == PR_STEP_SET) {
            if (kinds[r] == PR_START || kinds[r] == PR_METRO)
                tap_item(622, y - 4, 312, gap - 2, r - pr_set_row);
            else
                tap_pick(622, y - 4, 312, gap - 2, r - pr_set_row);     // (chosen, then the arrows change it)
        }
        if (cur)
            select_bar(622, y - 4, 312, gap - 2, WHITE);
        uint32_t col = pr_step != PR_STEP_SET ? RGBA(150, 150, 150, 255) : cur ? RGBA(255, 236, 170, 255) : RGBA(220, 220, 220, 255);
        if (kinds[r] == PR_START)
            font_draw_shadow(TITLE_FONT, labels[0], 778, y - 2, gap > 36 ? 32 : 28, col, ALIGN_CENTER);
        else {
            font_draw(res.ui, labels[kinds[r]], 636, y + (gap - 32) / 2 + 1, 20, col, ALIGN_LEFT);
            font_draw(res.ui, vals[kinds[r]], 924, y + (gap - 32) / 2 + 1, 20, col, ALIGN_RIGHT);
        }
    }
    if (start)
        font_draw_shadow(TITLE_FONT, "LOADING", SCREEN_W / 2, nu ? 502 : 488, nu ? 28 : 36, RGBA(255, 220, 120, 255), ALIGN_CENTER);
    else if (pr_step == PR_STEP_FROM) {
        static const char * help[] = {"btn_cross", "Start here", "btn_triangle", "Whole song", "btn_up", "Move", "btn_circle", "Back"};
        help_bar(help, 8);
    } else if (pr_step == PR_STEP_TO) {
        static const char * help[] = {"btn_cross", "End here", "btn_up", "Move", "btn_circle", "Change start"};
        help_bar(help, 6);
    } else {
        static const char * help[] = {"btn_cross", "Choose", "btn_left", "Change", "btn_start", "Begin", "btn_circle", "Change end"};
        help_bar(help, 8);
    }
    gfx_end();
}

// the parts a joining player can take in this song: the ones it has, but singing (one microphone)
static int join_parts(const Song * s, int * out)
{
    static const int order[] = {PART_GUITAR, PART_BASS, PART_DRUMS, PART_RHYTHM, PART_KEYS, PART_COOP};
    int n = 0;
    for (int k = 0; k < 6; k++)
        if (s->parts & (1 << order[k]))
            out[n++] = order[k];
    return n;
}

// each other controller on GET READY: its X joins, then up/down its part, left/right its difficulty, Triangle co-op or
// versus, Circle drops out (tests: GHV_JOIN="part diff [part diff ...]" joins players 2.. at once)
static void lobby_joins(const Song * s)
{
    int parts[6], np = join_parts(s, parts);
    if (arcade_mode && arcade_can(sel_part))
        parts[0] = sel_part, np = 1;
    if (!np)
        return;
#ifndef __vita__
    static bool test_done;
    if (!test_done && getenv("GHV_JOIN")) {
        test_done = true;
        int v[6] = {-1, -1, -1, -1, -1, -1};
        int got = sscanf(getenv("GHV_JOIN"), "%d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
        for (int k = 0; k < got / 2 && k < 3; k++) {
            lobby_join[k + 1].in = true;
            lobby_join[k + 1].part = v[2 * k];
            lobby_join[k + 1].diff = v[2 * k + 1];
            if (arcade_mode)
                lobby_join[k + 1].lanes = v[2 * k] == 1 ? 5 : 4;
        }
        if (got >= 2)
            duo_mode = 2;
    }
#endif
    for (int p = 1; p < 4; p++) {
        if (lobby_join[p].in) {
            int part = lobby_join[p].part;
            if (arcade_mode || part < 0 || part >= PART_COUNT || !sel_diffs[part])
                part = parts[0];
            lobby_join[p].part = part;
            lobby_join[p].diff = nearest_diff(part, lobby_join[p].diff);
            if (!lobby_join[p].lanes)
                lobby_join[p].lanes = cfg.arcade == 2 ? 5 : 4;
        }
        Pad pd;
        if (!plat_poll_player(p, &pd)) {
            lobby_join[p].last = 0;
            continue;
        }
        uint32_t now = pd.buttons, hit = now & ~lobby_join[p].last;
        lobby_join[p].last = now;
        if (!hit)
            continue;
        char t[80];
        if (!lobby_join[p].in) {
            if (hit & (BTN_CROSS | BTN_START)) {
                // in: the part the fewest are on (the third player got the second's bass), P1's difficulty
                int pick = parts[0], least = 9;
                for (int k = 0; k < np; k++) {
                    int on = parts[k] == sel_part;
                    for (int q = 1; q < 4; q++)
                        on += lobby_join[q].in && lobby_join[q].part == parts[k];
                    if (on < least)
                        least = on, pick = parts[k];
                }
                bool first = true;
                for (int k = 1; k < 4; k++)
                    first &= !lobby_join[k].in;
                lobby_join[p].lanes = cfg.arcade == 2 ? 5 : 4;
                lobby_join[p].in = true, lobby_join[p].part = pick, lobby_join[p].diff = nearest_diff(pick, sel_diff);
                if (first)
                    duo_mode = 2;               // (a band: co-op, Guitar Hero's)
                snprintf(t, sizeof(t), "Player %d joined", p + 1);
                say(t);
                ui_sound(SND_UI_SELECT);
            }
            continue;
        }
        if (hit & BTN_CIRCLE) {
            lobby_join[p].in = false;
            snprintf(t, sizeof(t), "Player %d dropped out", p + 1);
            say(t);
            ui_sound(SND_UI_BACK);
            continue;
        }
        if (hit & (BTN_UP | BTN_DOWN)) {
            if (arcade_mode)
                lobby_join[p].lanes = lobby_join[p].lanes == 5 ? 4 : 5;
            int at = 0;
            for (int k = 0; k < np; k++)
                if (parts[k] == lobby_join[p].part)
                    at = k;
            lobby_join[p].part = parts[(at + (hit & BTN_UP ? np - 1 : 1)) % np];
            lobby_join[p].diff = nearest_diff(lobby_join[p].part, lobby_join[p].diff);
            ui_sound(SND_UI_MOVE);
        }
        if (hit & (BTN_LEFT | BTN_RIGHT)) {
            // (to the next one this part is charted at: it went to ones the song hasn't)
            for (int k = 0; k < 4; k++) {
                lobby_join[p].diff = (lobby_join[p].diff + (hit & BTN_LEFT ? 3 : 1)) % 4;
                if (sel_diffs[lobby_join[p].part] & (1 << lobby_join[p].diff))
                    break;
            }
            ui_sound(SND_UI_MOVE);
        }
        if (!run_ready && (hit & BTN_TRIANGLE)) {
            duo_mode = (duo_mode + 1) % PM_LOCAL;
            ui_sound(SND_UI_MOVE);
        }
        if (hit & BTN_SQUARE) {
            // their rocker: every one who plays that part, and the song's own (the user: "select rocker")
            static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
            int r = member_for(lobby_join[p].part), found[BAND_MAX], cnt = 0, cur = 0;
            size_t len = strlen(roles[r]);
            for (int i = 0; i < res.band_count && cnt < BAND_MAX; i++)
                if (!strncmp(res.band_names[i], roles[r], len) && (!res.band_names[i][len] || res.band_names[i][len] == '_')) {
                    found[cnt++] = i;
                    if (!strcmp(res.band_names[i], cfg.band_pick[r]))
                        cur = cnt;
                }
            cur = (cur + 1) % (cnt + 1);
            snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", cur ? res.band_names[found[cur - 1]] : "");
            ui_sound(SND_UI_MOVE);
        }
    }
}

// the band from the lobby into the song's start: player 2's part and difficulty as the old set-up screen's; false: none
// joined
static bool lobby_band_arm(void)
{
    int n = 0;
    for (int k = 1; k < 4; k++)
        n += lobby_join[k].in;
    if (!n) {
        duo_armed = quad_armed = false;
        return false;
    }
    // (the song's players are who joined, in order, wherever they sit: 1, 2 and 4 are its three. A seat nobody joined from is player 1's too)
    int8_t who[4] = {0, 0, 0, 0};
    for (int k = 1, at = 1; k < 4; k++)
        if (lobby_join[k].in)
            who[k] = (int8_t)at++;
    plat_seats_play(who);
    int first = lobby_join[1].in ? 1 : lobby_join[2].in ? 2 : 3;
    duo_part = joined_part(first), duo_diff = lobby_join[first].diff;
    duo_count = n + 1;
    duo_armed = true, quad_armed = n >= 2;
    return true;
}

// GET READY's card for a phone: the page's address as a QR code, how it goes, and the phones that are there
static void draw_phone_card(void)
{
    const float x = 150, y = 84, w = 660, h = 316, q = 6;
    uint8_t m[29 * 29];
    char t[80];
    gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 170));
    panel(x, y, w, h);
    font_draw_fit(TITLE_FONT, "PLAY ON A PHONE", x + 270, y + 20, 30, w - 290, RGBA(255, 214, 110, 255), ALIGN_LEFT);
    const int n = phone_qr(m);
    gfx_rect(x + 24, y + 47, (n + 8) * q, (n + 8) * q, WHITE);          // (its edge of four squares is part of it: no reader finds it without)
    for (int r = 0; r < n; r++)
        for (int c = 0, e; c < n; c = e + 1) {
            for (e = c; e < n && m[r * n + e]; e++)
                ;
            if (e > c)
                gfx_rect(x + 24 + (c + 4) * q, y + 47 + (r + 4) * q, (e - c) * q, q, RGBA(0, 0, 0, 255));
        }
    float ty = y + 64;
    ty += draw_wrapped("Scan the code with the phone's camera. It has to be on the same Wi-Fi as this.", x + 270, ty, 18, w - 290, 3, WHITE);
    ty += 8 + draw_wrapped("Press X on the phone to join. To play alone on it, choose the song with it.", x + 270, ty + 8, 18, w - 290, 3, RGBA(200, 204, 214, 255));
    font_draw_fit(res.ui, phone_url(), x + 270, ty + 10, 17, w - 290, RGBA(255, 205, 110, 255), ALIGN_LEFT);
    for (int i = 0; i < PHONES; i++) {
        const bool here = phone_here(i);
        const float bx = x + 270 + i * 124, by = y + h - 56;
        gfx_round_rect(bx, by, 116, 34, 6, here ? RGBA(40, 150, 70, 255) : RGBA(255, 255, 255, 14), here ? RGBA(26, 110, 50, 255) : RGBA(255, 255, 255, 8));
        snprintf(t, sizeof(t), "Phone %d", i + 1);
        font_draw_fit(res.ui, t, bx + 58, by + 7, 17, 104, here ? WHITE : RGBA(120, 126, 140, 255), ALIGN_CENTER);
    }
}

static double ready_since = -1;         // GET READY's been up since then (-1: it isn't)

static void select_screen(void)
{
    Song * s = songs_get(sel);
    if (!s) {
        go(S_SONGS);
        return;
    }
    if (art_for != sel)
        load_art(s);            // straight here from the Daily Song or a setlist: the cover isn't loaded yet
    if (ready_since >= 0 && now_s - ready_since > 0.5)
        game_ready(s);          // (what this screen itself has from the card first)
    if (run_ready) {
        lobby_joins(s);
        duo_mode = PM_COOP;
        if (pressed & BTN_CIRCLE) {
            run_ready = false;
            go(S_ROGUE);
            return;
        }
        draw_select(s, false);
        if (pressed & (BTN_CROSS | BTN_START)) {
            run_ready = false;
            go(S_ROGUE);
            run_start_song(run_pick);
        }
        return;
    }
    if (select_starting) {
        // the chart, the highway picture and the stems take the Vita a second or so: the screen says so meanwhile
        select_starting = false;
        res_tip(true);
        if (tour_boss() && sel_part != PART_VOCALS)
            game_battle(tour_boss_level());
        if (game_start(s, sel_part, sel_diff)) {
            practicing = false;
            game_set_autoplay(autoplay);
            if (!tour_on && !rogue_on && lobby_band_arm())
                duo_begin();
            else if ((duo_armed || quad_armed) && !tour_on)
                duo_begin();
            go(S_PLAY);
            draw_select(s, true);
            return;
        }
        plat_log("can't start %s", s->folder);
        ui_sound(SND_UI_BACK);
        say("This song won't start: its files are damaged. Get it again");      // (nothing at all happened: Rock! was pressed again and again)
    }
    lobby_joins(s);
    if (phone_card) {
        // (the phones join meanwhile; anything player 1 presses to go on or back puts it away)
        if (pressed & (BTN_CROSS | BTN_CIRCLE | BTN_START)) {
            phone_card = false;
            ui_sound(SND_UI_BACK);
        }
        draw_select(s, false);
        return;
    }
    bool arc = arcade_mode && arcade_can(sel_part);
    // The band lobby, as Stage Tour's and Guitar Hero's: a step at a time in the panel under your rocker - the
    // instrument, the difficulty, then READY (rock, your band member, the modifiers, practice, battle)
    int n = lobby_count(s);
    if (lobby_idx >= n)
        lobby_idx = n - 1;
    if (lobby_idx < 0)
        lobby_idx = 0;
    if (repeat & (BTN_UP | BTN_DOWN)) {
        lobby_idx = (lobby_idx + (repeat & BTN_UP ? n - 1 : 1)) % n;
        ui_sound(SND_UI_MOVE);
    }
    if (repeat & (BTN_L | BTN_R)) {
        // the song's speed, 5% a press: this song's (song_speed_mine)
        int was = cfg.song_speed;
        if (!song_speed_mine)
            song_speed_mine = was;
        cfg.song_speed = clampi(cfg.song_speed + (repeat & BTN_L ? -5 : 5), 50, 150);
        if (cfg.song_speed != was)
            ui_sound(SND_UI_MOVE);
        if (cfg.song_speed == song_speed_mine)
            song_speed_mine = 0;
    }
    if (lobby_step == LS_READY && lobby_ready_item(s, lobby_idx) == LI_HOW && ((repeat & (BTN_LEFT | BTN_RIGHT)) || (pressed & BTN_CROSS))) {
        duo_mode = (duo_mode + (repeat & BTN_LEFT ? PM_LOCAL - 1 : 1)) % PM_LOCAL;
        ui_sound(SND_UI_MOVE);
        pressed &= ~BTN_CROSS;
    }
    if (lobby_step == LS_MODS && (repeat & (BTN_LEFT | BTN_RIGHT))) {
        lobby_change(LR_MODS + lobby_idx, repeat & BTN_LEFT ? -1 : 1);
        ui_sound(SND_UI_MOVE);
    }
    if (lobby_step == LS_MEMBER && (repeat & (BTN_LEFT | BTN_RIGHT))) {
        lobby_change(LR_ROCKER, repeat & BTN_LEFT ? -1 : 1);
        ui_sound(SND_UI_MOVE);
    }
    bool go_back = pressed & BTN_CIRCLE, pick = pressed & BTN_CROSS;
    if (go_back) {
        ui_sound(SND_UI_BACK);
        if (lobby_step == LS_PART || (lobby_step == LS_DIFF && lobby_parts(s, NULL) <= 1 && !arcade_mode)) {
            go(from_list());
            return;
        }
        lobby_go(s, lobby_step == LS_DIFF ? LS_PART : lobby_step == LS_READY ? LS_DIFF : LS_READY);
        return;
    }
    if (pick) {
        if (lobby_step == LS_PART) {
            int parts[PART_COUNT], np = lobby_parts(s, parts);
            if (arcade_mode)
                cfg.arcade = lobby_idx == 1 ? 2 : 1;
            else if (lobby_idx < np) {
                sel_part = parts[lobby_idx];
                sel_diff = nearest_diff(sel_part, want_diff);
            }
            ui_sound(SND_UI_SELECT);
            lobby_go(s, LS_DIFF);
            return;
        }
        if (lobby_step == LS_DIFF) {
            if (!(sel_diffs[sel_part] & (1 << lobby_idx))) {
                ui_sound(SND_UI_BACK);
            } else {
                sel_diff = want_diff = lobby_idx;
                ui_sound(SND_UI_SELECT);
                lobby_go(s, LS_READY);
            }
            return;
        }
        if (lobby_step == LS_MEMBER || lobby_step == LS_MODS) {
            if (lobby_step == LS_MEMBER) {
                // the band member picked from the list
                lobby_pick_member(lobby_idx);
            } else
                lobby_change(LR_MODS + lobby_idx, 1);
            ui_sound(SND_UI_SELECT);
            if (lobby_step == LS_MEMBER)
                lobby_go(s, LS_READY);
            return;
        }
        // READY's rows
        int what = lobby_ready_item(s, lobby_idx);
        if (what == LI_MEMBER) {
            ui_sound(SND_UI_SELECT);
            lobby_go(s, LS_MEMBER);
            return;
        }
        if (what == LI_MODS) {
            ui_sound(SND_UI_SELECT);
            lobby_go(s, LS_MODS);
            return;
        }
        if (what == LI_PHONE) {
            phone_card = phone_open();
            ui_sound(phone_card ? SND_UI_SELECT : SND_UI_BACK);
            if (!phone_card)
                say("No network here: a phone can't find this device");
            pressed &= ~BTN_CROSS;
            draw_select(s, false);
            return;
        }
        if (what == LI_ARCADE) {
            // the same song in Arcade: its lanes to pick, then its difficulty
            ui_sound(SND_UI_SELECT);
            arcade_mode = arcade_once = true;
            open_select(s);
            return;
        }
        pressed &= ~BTN_CROSS;
        if (what == LI_PRACTICE)
            pressed |= BTN_SQUARE;
        else if (what == LI_BATTLE)
            pressed |= BTN_TRIANGLE;
        else if (what == LI_FACEOFF)
            pressed |= BTN_SELECT;
        else
            pressed |= BTN_CROSS;           // ROCK!
    } else
        pressed &= ~BTN_CROSS;
    if ((pressed & BTN_SELECT) && !tour_on && !arcade_mode && player_count() > 1) {
        // a face-off: this player now, someone else after
        ui_sound(SND_UI_SELECT);
        faceoff = 1;
        faceoff_p[0] = player_current();
        faceoff_part = sel_part;
        faceoff_diff = sel_diff;
        select_starting = true;
    }
    if ((pressed & BTN_TRIANGLE) && sel_part != PART_VOCALS && !tour_on && !arcade_mode) {
        // a battle with a computer rival on this chart
        stop_preview();
        ui_sound(SND_UI_SELECT);
        game_battle(-1);
        if (game_start(s, sel_part, sel_diff)) {
            practicing = false;
            game_set_autoplay(autoplay);
            go(S_PLAY);
            return;
        }
    }
    if ((pressed & BTN_SQUARE) && !arcade_mode) {
        read_sections(s);
        ui_sound(pr_count ? SND_UI_SELECT : SND_UI_BACK);
        if (pr_count) {
            go(S_PRACTICE);
            return;
        }
    }
    if ((pressed & BTN_CROSS) && arcade_mode && !arc) {
        ui_sound(SND_UI_BACK);
        say("Arcade needs an instrument chart: this song only has vocals");
    } else if (pressed & BTN_CROSS) {
        stop_preview();
        cfg.last_part = sel_part;
        cfg.last_diff = sel_diff;
        snprintf(cfg.last_song, sizeof(cfg.last_song), "%s", s->folder);
        config_save();
        ui_sound(SND_UI_SELECT);
        select_starting = true;
    }
    draw_select(s, select_starting);
}

// --------------------------------------------------------------------------------------------- the song and pause

static bool window_ask;
static void results_screen(void);
static void tour_played(void);
static void tour_next(void);

// ------------------------------------------------------------------------------------------------------- replays

static int result_arc;                  // the run was Arcade: its lanes (4, 5), else 0
static bool result_arc_solo;            // ... and a one-instrument Solo Mix
static bool result_replay;              // the run on the results screen was kept as a replay
static int replay_back = S_RESULTS;     // where a replay goes when it's over
static Config cfg_mine;                 // yours, while a replay's settings stand in
static int replay_song_vox = 2;          // the song's own vocals: 2 full, 1 low, 0 off
#define MY_VOX game_my_voice_volume()
static int replay_view;                 // 0 all, 1 stage + lyrics, 2 stage only
enum { RL_MAX = 24 };
static char rl_paths[RL_MAX][400];
static ReplayInfo rl_info[RL_MAX];
static int rl_n, rl_row, rl_back = S_SONGS;
static bool rl_del;

static void end_replay(void)
{
    {
        Result r = game_result();
        const ReplayInfo * in = replay_info();
        if (in)
            plat_log("replay: ended at %d (the run made %d), %d of its %d misses inside Guitar Hero 3's window and outside its own", r.score, in->score, r.just_out, r.misses);
    }
    game_stop();
    replay_unload();
    if (cfg_borrowed) {
        bool style_changed = cfg_mine.voice_style != cfg.voice_style || cfg_mine.voice_level != cfg.voice_level;
        cfg_mine.voice_style = cfg.voice_style;
        cfg_mine.voice_level = cfg.voice_level;
        cfg = cfg_mine;
        cfg_borrowed = false;
        if (style_changed)
            config_save();          // the style picked in the replay is the one kept
    }
    go(replay_back);
    sel_t = now_s;
}

static void replay_note(const char * text)
{
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    dim_all(RGBA(0, 0, 0, 150));
    font_draw_shadow(TITLE_FONT, text, SCREEN_W / 2, SCREEN_H / 2 - 24, 40, RGBA(255, 225, 160, 255), ALIGN_CENTER);
    gfx_end();
}

static bool start_replay(const char * path, int back)
{
    if (replay_busy()) {
        // the song still being taken out of the singing (the speakers were on): a few seconds
        replay_note("CLEANING UP YOUR SINGING");
        replay_wait();
    }
    if (!replay_load(path)) {
        say("That replay can't be played (made by another version?)");
        return false;
    }
    const ReplayInfo * in = replay_info();
    int idx = songs_find(in->song);
    Song * s = idx >= 0 ? songs_get(idx) : NULL;
    if (!s) {
        replay_unload();
        say("That song isn't in the library any more");
        return false;
    }
    stop_preview();
    // the run's own settings (its speed, its engine, its lefty...), with your volumes and graphics
    cfg_mine = cfg;
    cfg = *replay_config();
    cfg.music_vol = cfg_mine.music_vol;
    cfg.sfx_vol = cfg_mine.sfx_vol;
    cfg.crowd_vol = cfg_mine.crowd_vol;
    cfg.frame_rate = cfg_mine.frame_rate;
    cfg.light_fx = cfg_mine.light_fx;
    cfg.show_fps = cfg_mine.show_fps;
    cfg.voice_style = cfg_mine.voice_style;
    cfg.voice_level = cfg_mine.voice_level;
    cfg_borrowed = true;
    sel = idx;
    if (in->voice_n)
        replay_note("MIXING YOUR SINGING");           // the singing's mixed into the song first: a moment
    game_set_arcade(0);                 // (a replay is the part as charted, even from Arcade's list)
    if (!game_start_replay(s)) {
        replay_unload();
        cfg = cfg_mine;
        cfg_borrowed = false;
        say("That replay's song wouldn't load");
        return false;
    }
    // under your singing the song's own is a quiet guide; muted or full from the pause menu
    replay_view = 0;
    replay_song_vox = in->voice_n && game_replay_song_vocals(1) ? 1 : 2;
    replay_back = back;
    go(S_PLAY);
    return true;
}

// your singing as a WAV (16 kHz mono) in <player>/recordings: true when written
static bool save_singing(char * where, int size)
{
    int n, chans;
    float t0;
    const int16_t * v = replay_voice(&n, &t0, &chans);
    const ReplayInfo * in = replay_info();
    if (!v || !in)
        return false;
    char dir[400], name[200];
    snprintf(dir, sizeof(dir), "%srecordings", player_dir());
    mkdir(dir, 0777);
    snprintf(name, sizeof(name), "%s - %s", in->artist, in->name);
    for (char * c = name; *c; c++)
        if (strchr("/\\:*?\"<>|", *c))
            *c = '_';
    struct tm tm;
    plat_local_time(&tm);
    snprintf(where, size, "%s/%s %04d-%02d-%02d %02d%02d.wav", dir, name, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min);
    FILE * f = fopen(where, "wb");
    if (!f)
        return false;
    // from the song's start: what was sung in the count-in is cut
    int skip = t0 < 0 ? (int)(-t0 * VOICE_RATE) : 0;
    skip = skip > n ? n : skip;
    uint32_t bytes = (uint32_t)(n - skip) * 2 * chans, rate = VOICE_RATE, brate = VOICE_RATE * 2 * chans,
             riff = 36 + bytes, fmt = 16;
    uint16_t pcm = 1, ch = (uint16_t)chans, align = (uint16_t)(2 * chans), bits = 16;
    bool ok = fwrite("RIFF", 4, 1, f) && fwrite(&riff, 4, 1, f) && fwrite("WAVEfmt ", 8, 1, f) && fwrite(&fmt, 4, 1, f) &&
              fwrite(&pcm, 2, 1, f) && fwrite(&ch, 2, 1, f) && fwrite(&rate, 4, 1, f) && fwrite(&brate, 4, 1, f) &&
              fwrite(&align, 2, 1, f) && fwrite(&bits, 2, 1, f) && fwrite("data", 4, 1, f) && fwrite(&bytes, 4, 1, f) &&
              fwrite(v + (size_t)skip * chans, 2 * chans, (size_t)(n - skip), f) == (size_t)(n - skip);
    ok &= fclose(f) == 0;
    return ok;
}

static void replay_pause_screen(void)
{
    enum { R_RESUME, R_RESTART, R_SONGVOX, R_MYVOX, R_STYLE, R_VIEW, R_WAV, R_QUIT };
    int n_voice, chans;
    float t0;
    bool voice = replay_voice(&n_voice, &t0, &chans) != NULL;
    int ids[8], n = 0;
    ids[n++] = R_RESUME;
    ids[n++] = R_RESTART;
    ids[n++] = R_SONGVOX;
    if (voice) {
        ids[n++] = R_MYVOX;
        ids[n++] = R_STYLE;
    }
    ids[n++] = R_VIEW;
    if (voice)
        ids[n++] = R_WAV;
    ids[n++] = R_QUIT;
    char rows[8][48];
    static const char * const views[3] = {"VIEW: EVERYTHING", "VIEW: STAGE + LYRICS", "VIEW: STAGE ONLY"};
    for (int i = 0; i < n; i++) {
        int id = ids[i];
        snprintf(rows[i], sizeof(rows[i]), "%s",
                 id == R_RESUME ? "RESUME" : id == R_RESTART ? "FROM THE START"
                 : id == R_SONGVOX ? (replay_song_vox == 2 ? "SONG'S VOCALS: FULL"
                                      : replay_song_vox == 1 ? "SONG'S VOCALS: LOW" : "SONG'S VOCALS: OFF")
                 : id == R_MYVOX ? "YOUR SINGING: "
                 : id == R_STYLE ? "VOICE: " : id == R_VIEW ? views[replay_view]
                 : id == R_WAV ? "SAVE YOUR SINGING" : "END REPLAY");
        if (id == R_MYVOX) {
            static const char * const lv[6] = {"OFF", "50%", "75%", "100%", "150%", "200%"};
            snprintf(rows[i], sizeof(rows[i]), "YOUR SINGING: %s", lv[cfg.voice_level < 0 || cfg.voice_level > 5 ? 3 : cfg.voice_level]);
        }
        if (id == R_STYLE) {
            char up[24];
            snprintf(up, sizeof(up), "%s", voicefx_name(cfg.voice_style));
            for (char * c = up; *c; c++)
                *c = (char)toupper((unsigned char)*c);
            snprintf(rows[i], sizeof(rows[i]), "VOICE: %s", up);
        }
    }
    if (menu_index >= n)
        menu_index = 0;
    if (repeat & BTN_UP) {
        menu_index = (menu_index + n - 1) % n;
        ui_sound(SND_UI_MOVE);
    }
    if (repeat & BTN_DOWN) {
        menu_index = (menu_index + 1) % n;
        ui_sound(SND_UI_MOVE);
    }
    bool resume = pressed & (BTN_START | BTN_CIRCLE);
    int d = repeat & (BTN_LEFT | BTN_RIGHT) ? 1 : 0;
    int id = ids[menu_index];
    if ((pressed & BTN_CROSS) || (d && (id == R_SONGVOX || id == R_MYVOX || id == R_STYLE || id == R_VIEW))) {
        ui_sound(SND_UI_SELECT);
        if (id == R_RESUME)
            resume = true;
        else if (id == R_RESTART) {
            game_pause(false);
            game_restart();
            game_replay_song_vocals(replay_song_vox);
            game_replay_my_voice(MY_VOX);
            go(S_PLAY);
            return;
        } else if (id == R_SONGVOX) {
            int step = repeat & BTN_LEFT ? 1 : 2;           // right / X: full, low, off, full...
            replay_song_vox = (replay_song_vox + step) % 3;
            if (!game_replay_song_vocals(replay_song_vox)) {
                replay_song_vox = 2;
                say("This song's vocals aren't a track of their own: they can't be muted");
            }
        } else if (id == R_MYVOX) {
            // right / X: louder (round to off after twice), left: quieter
            cfg.voice_level = (cfg.voice_level + (repeat & BTN_LEFT ? 5 : 1)) % 6;
            game_replay_my_voice(MY_VOX);
        } else if (id == R_STYLE) {
            cfg.voice_style = (cfg.voice_style + (repeat & BTN_LEFT ? VOICE_STYLES - 1 : 1)) % VOICE_STYLES;
            game_replay_voice_style(cfg.voice_style, MY_VOX);
        } else if (id == R_VIEW) {
            replay_view = (replay_view + (repeat & BTN_LEFT ? 2 : 1)) % 3;
            game_set_view(replay_view);
        } else if (id == R_WAV) {
            char where[600], msg[700];
            if (save_singing(where, sizeof(where))) {
                const char * base = strrchr(where, '/');
                snprintf(msg, sizeof(msg), "Saved in recordings: %s", base ? base + 1 : where);
                say(msg);
            } else
                say("Couldn't save the singing");
        } else {
            game_pause(false);
            end_replay();
            return;
        }
    }
    if (resume) {
        game_pause(false);
        go(S_PLAY);
        return;
    }
    game_draw();
    gfx_2d();
    gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 150));
    gfx_sprite(atlas_get(res.hud, "dialog_bg"), SCREEN_W / 2 - 210, 40, 420, 420, WHITE);
    font_draw_shadow(TITLE_FONT, "REPLAY", SCREEN_W / 2, 132, 46, RGBA(255, 150, 130, 255), ALIGN_CENTER);
    float step = n > 6 ? 29 : n > 5 ? 38 : 44, size = n > 6 ? 25 : n > 5 ? 30 : 34;
    for (int i = 0; i < n; i++) {
        float y = (n > 6 ? 174 : 186) + i * step;
        tap_item(SCREEN_W / 2 - 180, y - 4, 360, step, i - menu_index);
        if (i == menu_index)
            select_bar(SCREEN_W / 2 - 180, y - 4, 360, step - 4, WHITE);
        font_draw_fit(TITLE_FONT, rows[i], SCREEN_W / 2, y, size, 340,
                      i == menu_index ? RGBA(255, 230, 150, 255) : RGBA(210, 200, 190, 255), ALIGN_CENTER);
    }
    const ReplayInfo * in = replay_info();
    if (in) {
        char line[200];
        snprintf(line, sizeof(line), "%s  %s   %d   %d stars", part_name(in->part), diff_name(in->diff), in->score,
                 in->stars);
        gfx_rect_grad(SCREEN_W / 2 - 200, 470, 400, 44, RGBA(12, 8, 18, 230), RGBA(4, 2, 8, 240));
        font_draw_fit(res.ui, line, SCREEN_W / 2, 480, 20, 380, RGBA(255, 215, 110, 255), ALIGN_CENTER);
    }
    draw_toast();
    gfx_end();
}

static void open_replays(Song * s, int back)
{
    rl_n = replay_list(s, rl_paths, rl_info, RL_MAX);
    rl_row = 0;
    rl_back = back;
    rl_del = false;
    go(S_REPLAYS);
}

static void replays_screen(void)
{
    Song * s = songs_get(sel);
    if (rl_del) {
        if ((pressed & BTN_CROSS) && rl_row < rl_n) {
            remove(rl_paths[rl_row]);
            if (s)
                rl_n = replay_list(s, rl_paths, rl_info, RL_MAX);
            rl_row = rl_row >= rl_n ? rl_n - 1 : rl_row;
            rl_row = rl_row < 0 ? 0 : rl_row;
            ui_sound(SND_UI_SELECT);
            rl_del = false;
        } else if (pressed & BTN_CIRCLE)
            rl_del = false;
        pressed = repeat = 0;
    }
    if (rl_n && (repeat & BTN_UP)) {
        rl_row = (rl_row + rl_n - 1) % rl_n;
        ui_sound(SND_UI_MOVE);
    }
    if (rl_n && (repeat & BTN_DOWN)) {
        rl_row = (rl_row + 1) % rl_n;
        ui_sound(SND_UI_MOVE);
    }
    if ((pressed & BTN_CROSS) && rl_n) {
        ui_sound(SND_UI_SELECT);
        start_replay(rl_paths[rl_row], S_REPLAYS);
        return;
    }
    if ((pressed & BTN_SQUARE) && rl_n) {
        rl_del = true;
        ui_sound(SND_UI_SELECT);
    }
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        go(rl_back);
        sel_t = now_s;
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    dim_all(RGBA(0, 0, 0, 110));
    banner("REPLAYS");
    panel(60, 96, 840, 380);
    menu_want0 = 72, menu_want1 = 888;      // (held upright: its panel across the screen, with nothing in it too)
    font_draw_fit(res.ui, s ? s->name : "", SCREEN_W / 2, 108, 26, 780, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    if (!rl_n)
        font_draw_fit(res.ui, "No replays of this song yet: every run you finish is kept", SCREEN_W / 2, 260, 24, 760,
                      RGBA(210, 205, 195, 255), ALIGN_CENTER);
    int top = rl_row > 6 ? rl_row - 6 : 0;
    for (int i = top; i < rl_n && i < top + 7; i++) {
        const ReplayInfo * in = &rl_info[i];
        float y = 148 + (i - top) * 44;
        if (!rl_del)                    // (a tap on a row while it asks came as the yes, and deleted the chosen one)
            tap_item(84, y - 4, 792, 40, i - rl_row);
        if (i == rl_row)
            select_bar(84, y - 4, 792, 40, WHITE);
        const char * file = strrchr(rl_paths[i], '_');
        bool best = file && !strncmp(file, "_best", 5);
        char when[40], left[160], right[96];
        time_t tt = (time_t)in->when;
        struct tm * tm = localtime(&tt);
        if (tm)
            strftime(when, sizeof(when), "%d %b %H:%M", tm);
        else
            when[0] = 0;
        snprintf(left, sizeof(left), "%s%s  %s", best ? "BEST  " : "", part_name(in->part), diff_name(in->diff));
        snprintf(right, sizeof(right), "%s%d  %d%%  %s%s", in->failed ? "failed  " : "", in->score,
                 in->notes_total ? in->notes_hit * 100 / in->notes_total : 0, when, in->voice_n ? "  + singing" : "");
        uint32_t c = i == rl_row ? RGBA(255, 230, 150, 255) : RGBA(220, 215, 205, 255);
        font_draw_fit(res.ui, left, 104, y + 2, 24, 330, best ? RGBA(255, 210, 90, 255) : c, ALIGN_LEFT);
        font_draw_fit(res.ui, right, 856, y + 2, 24, 480, c, ALIGN_RIGHT);
    }
    if (rl_del)
        font_draw_shadow(res.ui, touch_only ? "Delete this replay? Tap yes or no below" : "Delete this replay?  X yes   O no", SCREEN_W / 2, 446, 24, RGBA(255, 140, 120, 255),
                         ALIGN_CENTER);
    static const char * const help[] = {"btn_cross", "Watch", "btn_square", "Delete", "btn_circle", "Back"};
    static const char * const help_del[] = {"btn_cross", "Yes, delete", "btn_circle", "No"};
    if (rl_del)
        help_bar(help_del, 4);
    else
        help_bar(help, rl_n ? 6 : 0);
    if (!rl_n) {
        static const char * const back[] = {"btn_circle", "Back"};
        help_bar(back, 2);
    }
    draw_toast();
    gfx_end();
}

static bool results_table;          // the results are on who came where (several players), not on this one's own run

static int result_song_pct;          // how far into the song it was over

static void finish_song(int how)
{
    int notes_pct;
    game_status(&result_song_pct, &notes_pct);
    result = game_result();
    result_arc = game_arcade_lanes();
    result_arc_solo = game_arcade_solo();
    result_duo = game_duo_on();
    if (result_duo) {
        // two on this device: the second player's beside the first's
        Result r2 = game_duo_result();
        long band = game_band_score();  // every local player's, not just the second's (three or four in co-op)
        snprintf(result.rival_name, sizeof(result.rival_name), "Player 2");
        result.rival_score = band > result.score ? (int)(band - result.score) : r2.score;
        result.rival_pct = r2.notes_total ? r2.notes_hit * 100 / r2.notes_total : 0;
        game_places(&result);
        if (duo_mode != PM_COOP && duo_mode != PM_BATTLE && result.places_n) {
            // (against the best of the others, by what this way of playing counts: with three or four it was all their scores together)
            const int o = result.places[0].me;
            result.versus = result.places[1].place == 1 ? 3 : result.places[0].me ? 1 : 2;
            snprintf(result.rival_name, sizeof(result.rival_name), "%s", result.places[o].name);
            result.rival_score = (int)result.places[o].score;
            result.rival_pct = result.places[o].pct;
        } else
            result.versus = duo_mode == 2 ? 4 : result.score > r2.score ? 1 : result.score < r2.score ? 2 : 3;
        if (duo_mode == 1) {
            // a battle: the one left standing (theirs emptied: result.battle 1), else the higher score
            result.versus = result.failed || result.battle == 2 ? 2 : result.battle == 1 ? 1 : result.versus;
            result.battle = 0;          // (shown as the players' win, not the computer rival's)
        }
        result.knockout = true;         // (decided here: no word to wait for)
    } else if (mp_round && game_net_on() && mp_mode() != PM_COOP && mp_mode() != PM_TOUR && mp_mode() != PM_BATTLE)
        game_places(&result);
    results_table = result.places_n > 2 && result.versus != 4;
    section_title(result.worst);
    {
        // the run, kept to watch again
        Song * rs = songs_get(sel);
        ReplayInfo ri = {0};
        ri.part = result.part;
        ri.diff = result.diff;
        ri.score = result.score;
        ri.stars = result.stars;
        ri.notes_hit = result.notes_hit;
        ri.notes_total = result.notes_total;
        ri.failed = how == GAME_FAILED;
        result_replay = rs && !practicing && !game_arcade() && replay_save(rs, &ri);   // (not Arcade: its replay would start the part as charted)
    }
    // a run counts (scores, medals, the career, the tour, achievements) at the song's own speed or faster, and not in
    // practice: a practised stretch, or a slowed song, would otherwise go down as the chart's best
    result_slowed = !practicing && game_song_speed() < 0.995f ? (int)(game_song_speed() * 100 + 0.5f) : 0;
    result_faster = !practicing && game_song_speed() > 1.005f ? (int)(game_song_speed() * 100 + 0.5f) : 0;
    bool counts = !autoplay && !practicing && !result_slowed && !game_arcade() && !rogue_on && !(mp_round && mt_pedal_on);   // (a run's pedals: its own)
    if (counts && !result_faster && !result_duo) {
        // (where they press, for the next song. Said when it's moved far enough for them to notice)
        const int by = game_learn_timing();
        if (abs(by) >= 8) {
            snprintf(toast, sizeof(toast), "%s", by < 0 ? "You press a little early: you're judged from there now" : "You press a little late: you're judged from there now");
            toast_t = now_s;
        }
        if (by)
            config_save();
    }
    if (setlist_at >= 0 && !tour_on) {
        gig.songs++;
        gig.score += result.failed ? 0 : result.score;
        gig.stars += result.failed ? 0 : result.stars;
        gig.hit += result.notes_hit;
        gig.total += result.notes_total;
        gig.fcs += result.fc;
        Song * gs = songs_get(sel);
        if (gs && result.score > gig.best_score) {
            gig.best_score = result.score;
            snprintf(gig.best, sizeof(gig.best), "%s", gs->name);
        }
    }
    if (tour_on && !result.failed && result.battle != 2 && !result_slowed)     // a boss battle lost isn't a gig played
        tour_played();
    if (mp_round && mp_mode() == PM_TOUR)
        mt_snapshot();
    if (rogue_on) {
        Result band = result;
        if (result_duo && duo_mode == PM_COOP)
            band.score = (int)game_band_score();
        run_after(&band);             // stars, the goal, the store (or the run's end)
        rogue_back = true;
    }
#ifndef __vita__
    if (getenv("GHV_PEDALS"))
        plat_log("worth: %.3f of the chart's own, perfects %d", result.worth, result.perfects);
#endif
    plat_log("result: %s, score %d, %d stars, %d/%d notes, best streak %d, %d/%d phrases, %d overhits%s; hits %+d ms "
             "on average, spread %d", how == GAME_DONE ? "done" : "failed", result.score, result.stars,
             result.notes_hit, result.notes_total, result.best_streak, result.sp_hit, result.sp_total, result.overhits,
             result.fc ? ", full combo" : "", result.off_ms, result.spread_ms);
    if (result.rank[0])
        plat_log("accuracy: %d.%d%%, rank %s, %d perfect, %d great, %d good", result.accuracy_x10 / 10, result.accuracy_x10 % 10,
                 result.rank, result.perfects, result.greats, result.goods);
    game_log_whammy();
    Song * s = songs_get(sel);
    result_best = false;
    result_medal = 0;
    if (s && !result.failed) {
        Score sc = {result.score, (uint8_t)result.stars,
                    (uint8_t)(result.notes_total ? result.notes_hit * 100 / result.notes_total : 0), result.fc,
                    (uint16_t)result.accuracy_x10};
        result_best = counts && result.score > s->best[result.part][result.diff].score;
        int had = medal_of(&s->best[result.part][result.diff]), got = medal_of(&sc);
        result_medal = got > had && counts ? got : 0;
        if (counts)
            songs_save_score(s, result.part, result.diff, sc);
        if (game_arcade() && !autoplay && !practicing && !result_slowed) {
            // Arcade: its own bests (and medals), by lanes and difficulty
            int set = game_arcade_lanes() == 5 ? 2 : 1;
            int had_a = medal_of(arcade_best(s, set, result.diff));
            result_best = arcade_record(s, set, result.diff, &sc);
            result_medal = got > had_a ? got : 0;
        }
    }
    // (an Arcade play counts for the daily song too)
    result_daily = s && !result.failed && (counts || (game_arcade() && !autoplay && !practicing && !result_slowed)) && daily_finished(s);
    hist_n = s && !practicing && !game_arcade() ? songs_history(s, result.part, result.diff, hist, HIST_MAX) : 0;
    hist_has_this = s && !result.failed && counts;
    if (result.battle)
        plat_log("battle: %s, you %d, %s %d (%d%% of notes), attacks thrown %d, taken %d", result.battle == 1 ? "won" : "lost",
                 result.score, result.rival_name, result.rival_score, result.rival_pct, result.attacks_thrown, result.attacks_taken);
    results_history = false;
    if (counts && result.battle)
        career_battle(result.battle == 1);
    if (counts)
        career_add(result.part, result.score, result.stars, result.notes_hit, result.notes_total, result.best_streak,
                   result.overhits, result.played_s, result.failed, result.fc);
    AchPlay ap = {result.part, result.diff, result.stars, result.score, result.best_streak, result.overhits, result.sp_hit,
                  result.sp_total, result.notes_total ? result.notes_hit * 100 / result.notes_total : 0, result.failed,
                  result.fc, practicing || result_slowed, autoplay, daily_streak(), songs_count(), result.battle, result.rival_level,
                  (int)(game_song_speed() * 100 + 0.5f), result.accuracy_x10, result.perfects, cfg.sudden_death, cfg.hard_rock,
                  cfg.hit_window};
    result_ach_n = achieve_check(&ap, result_ach, 6);
    for (int i = 0; i < result_ach_n && i < 6; i++)
        plat_log("achievement: %s", achieve_get(result_ach[i])->name);
    // (its stage goes on behind the results, where it can: after.inc. Then it's let go of when they're left)
    if (mp_round || result_duo || result.versus || result.battle || faceoff || plat_below() > 0 || !game_after(how == GAME_FAILED))
        game_stop();
    if (how == GAME_DONE) {
        sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.1f, false);
        sound_play(res.snd[SND_APPLAUSE], cfg.crowd_vol * 0.08f, false);
        sound_play(res.snd[result.stars >= 6 ? SND_STAR_GOLD : SND_STAR], 0.7f, false);
    }
    if (getenv("GHV_ASKWINDOW"))
        result.just_out = atoi(getenv("GHV_ASKWINDOW"));        // tests: as if so many had been
    window_ask = (counts || getenv("GHV_ASKWINDOW")) && !mp_round && !faceoff && !result_duo && !result.versus && !result.battle && result.places_n < 2 && !game_arcade() && !tour_on && !rogue_back &&
                 (cfg.hit_window == 1 || cfg.hit_window == 3 || cfg.hit_window == 5) && cfg.window_kept != cfg.hit_window && result.just_out >= 12 && result.just_out * 25 >= result.notes_total;
    plat_log("window: %d, %d of the notes missed were inside Guitar Hero 3's%s", cfg.hit_window, result.just_out, window_ask ? ": asked" : "");
    go(S_RESULTS);
}

static bool menu_clocked;         // (this frame is a menu, and the graphics card timed over it)
static bool skip_draw;             // this frame wasn't drawn: the main loop lets it pass without a swap

static bool mp_hold;                // a round loaded, waiting for the host's GO (every device loaded)
static double mp_sync_off;          // the two clocks' difference the round's start was worked out with

// played together: song time 0 at this moment of this device's clock
static void mp_sync(double zero)
{
    game_sync(zero);
    mp_sync_off = mp_clock_off();
}

// and as the round goes the difference is known better (the quickest answer of many, not of the first few), and the clocks themselves drift: the song's
// schedule goes with it, 3 ms a second at the most
static void mp_sync_trim(void)
{
    static double was;
    const double off = mp_clock_off() - mp_sync_off, most = 0.003 * fmin(0.1, fmax(0, now_s - was)), by = off > most ? most : off < -most ? -most : off;
    was = now_s;
    if (fabs(off) > 0.25)
        mp_sync_off += off;             // (not a clock known better: another link)
    else if (fabs(off) > 0.0004) {
        game_sync_shift(-by);
        mp_sync_off += by;
    }
}

static void play_screen(void)
{
    if (mp_hold && mp_round) {
        double go = mp_go_at();
        if (go > 0) {
            mp_sync(go + MP_LEAD);
            mp_hold = false;
        }
    } else
        mp_hold = false;
    if (mp_round && !mp_hold)
        mp_sync_trim();
    // in the song: the menus' rockers let go (they'd sit in memory beside the song's band; the next menu loads them again)
    if (screen_frames == 1) {
        for (int r = 0; r < 4; r++)
            res_menu_band3d(r, NULL, 0);
        game_band_fresh();              // (one of them may have stood in the menus till now)
    }
    // the audio falling behind: full clocks
    static int underruns;
    int u = audio_underruns();
    if (u != underruns) {
        underruns = u;
        plat_perf_trouble();
    }
    // back from the PS button or sleep (a long gap between frames), or the quick menu came up: wait in the pause menu
    if (screen_frames >= 2 && (gap_s > 1.0 || overlay_on)) {
        game_pause(true);
        go(S_PAUSE);
        game_draw();
        return;
    }
    if (game_duo_on()) {
        for (int w = 1; w < 4; w++) {
            Pad p;
            if (plat_poll_player(w, &p))
                game_duo_set_pad(w, &p);
        }
    }
    int r = game_update(&pad, pressed);
    if (r == GAME_PAUSE) {
        game_pause(true);
        if (mp_round) {
            mp_send_pause(game_time());     // played together: it pauses there too
            mp_they_paused = false;
            mp_their_pause_t = -1;
            mp_resume_mine = false;
        }
        go(S_PAUSE);
    } else if (r == GAME_DONE && outro_t < 0) {
        // the last note's rung out: a moment for the crowd before the results
        outro_t = now_s;
        sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.1f, false);
    }
    if (r == GAME_FAILED || (r == GAME_DONE && now_s - outro_t > 1.0)) {
        outro_t = -1;
        if (replay_playing()) {
            end_replay();
            pressed = repeat = 0;
            return;
        }
        finish_song(r);
        pressed = repeat = 0;
        results_screen();
        return;
    }
    // 30 fps: every other frame isn't drawn (the buttons were still read and judged in it)
    if (cfg.frame_rate == 30 && (screen_frames & 1) && outro_t < 0) {
        skip_draw = true;
        return;
    }
    if (r == GAME_PLAYING && !mp_hold && !practicing && !replay_playing() && outro_t < 0)
        game_draw_live();
    else
        game_draw();
    if (mp_hold) {
        // loaded here; the others still loading (a Vita takes longer): said, so the wait isn't a freeze
        gfx_2d();
        float k = 0.6f + 0.4f * sinf((float)now_s * 3);
        gfx_rect(SCREEN_W / 2 - 230, 236, 460, 64, RGBA(8, 10, 16, 220));
        gfx_rect(SCREEN_W / 2 - 230, 236, 460, 1, RGBA(52, 60, 78, 255));
        gfx_rect(SCREEN_W / 2 - 230, 299, 460, 1, RGBA(52, 60, 78, 255));
        font_draw(res.display, "WAITING FOR THE OTHERS TO LOAD", SCREEN_W / 2, 248, 26, RGBA(255, 226, 150, (int)(255 * k)), ALIGN_CENTER);
        font_draw(res.ui, "the song starts on every device together", SCREEN_W / 2, 276, 16, RGBA(200, 206, 220, 230), ALIGN_CENTER);
        gfx_end();
    }
    if (outro_t >= 0) {
        float k = (float)((now_s - outro_t) / 1.0);
        k = k > 1 ? 1 : k;
        gfx_2d();
        if (!game_after_soon())         // (the stage goes on behind the results: nothing to go dark for)
            gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, (int)(200 * k * k)));
        float sz = 64 + 20 * (1 - (k < 0.2f ? k / 0.2f : 1));
        int bs = game_battle_state();
        font_draw_shadow(res.title, bs == 1 ? "YOU WIN!" : bs ? "TIME'S UP!" : game_after_soon() ? "YOU ROCK!" : "SONG COMPLETE!", SCREEN_W / 2, 200, sz,
                         fade_alpha(RGBA(255, 220, 120, 255), k < 0.15f ? k / 0.15f : 1), ALIGN_CENTER);
        gfx_end();
    }
}

static void replay_pause_screen(void);

// Paused on a phone held upright: the song across the top, how it's going, and the choices big at the foot, where the thumbs are. (It was the wide screen's page, its left half off the edge:
// "TICE THIS PART")
static void pause_upright(const char * const * items, int n, const char * part, float under)
{
    // (420 wide: as much of the picture as a song shows held upright)
    const float x = PORTRAIT_CROP + 8, w = 404, tall = SCREEN_H + under, top = 62, foot = tall - 14;
    gfx_2d_tall(under);
    gfx_rect(0, 0, SCREEN_W, tall, RGBA(0, 0, 0, 165));
    float bh = (foot - top - 52 - 90) / n - 10;
    bh = bh > 64 ? 64 : bh < 34 ? 34 : bh;
    const float by = foot - 14 - n * (bh + 10) + 10, ex = x + w - 16, lx = x + 16;
    char t[160], up[160];
    stm_sheet(x, top, w, foot - top, 52);
    stm_tick(x + 14, top + 14, 24);
    font_draw(res.display, "PAUSED", x + 26, top + 9, 32, RGBA(246, 248, 255, 255), ALIGN_LEFT);
    int song_pct, notes_pct;
    game_status(&song_pct, &notes_pct);
    snprintf(t, sizeof(t), "%d%% through", song_pct);
    font_draw_fit(res.ui, mp_round ? mp_they_paused ? "by the other player" : "on both" : t, ex, top + 18, 18, 200, STC_INFO, ALIGN_RIGHT);
    // the song, as much of it as there's room for
    float y = top + 64;
    const float room = by - 58 - y, cs = fminf(150, room - 8);
    Song * ps = songs_get(sel);
    if (ps && art_for != sel)
        load_art(ps);
    if (ps && cs > 56) {
        const float tx = lx + cs + 14, tw = ex - tx;
        draw_cover(art_for == sel ? art : NULL, lx, y, cs);
        upper(up, sizeof(up), ps->name);
        font_draw_shrink(res.display, up, tx, y, 32, 0.6f, tw, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, ps->artist, tx, y + 36, 20, tw, STC_INFO, ALIGN_LEFT);
        int pp = -1, pd = -1;
        game_playing(&pp, &pd);
        if (game_arcade())
            snprintf(t, sizeof(t), "Arcade %d-Lane%s  %s", game_arcade_lanes() == 4 ? 4 : 5, game_arcade_solo() ? " Solo Mix" : "", pd >= 0 ? diff_name(pd) : "");
        else
            snprintf(t, sizeof(t), "%s  %s", pp >= 0 ? part_name(pp) : "", pd >= 0 ? diff_name(pd) : "");
        if (cs > 84)
            font_draw_fit(res.ui, t, tx, y + 62, 18, tw, RGBA(200, 206, 220, 255), ALIGN_LEFT);
        const Score * b = pp >= 0 && pp < PART_COUNT && pd >= 0 && pd < DIFF_COUNT && !game_arcade() ? &ps->best[pp][pd] : NULL;
        if (b && b->score)
            snprintf(t, sizeof(t), "Your best  %d  (%d%%)", b->score, b->percent);
        else
            snprintf(t, sizeof(t), "No best on this chart yet");
        if (cs > 130)
            font_draw_fit(res.ui, t, tx, y + cs - 22, 17, tw, STC_INFO_DIM, ALIGN_LEFT);
        y += cs + 14;
        if (room - cs > 84) {
            // the score, the streak, the multiplier and the notes, side by side
            int sc, sk, mu, pc;
            float rk;
            bool spo;
            game_live(&sc, &sk, &mu, &rk, &pc, &spo);
            static const char * const lab[4] = {"Score", "Streak", "Multiplier", "Notes hit"};
            for (int c = 0; c < 4; c++) {
                const float cw = (ex - lx + 8) / 4, cx = lx + c * cw;
                if (c == 3 && notes_pct < 0)
                    snprintf(t, sizeof(t), "-");
                else
                    snprintf(t, sizeof(t), c == 2 ? "%dx" : c == 3 ? "%d%%" : "%d", c == 0 ? sc : c == 1 ? sk : c == 2 ? mu : notes_pct);
                gfx_rect(cx, y, cw - 8, 58, RGBA(255, 255, 255, 10));
                font_draw_fit(res.ui, lab[c], cx + (cw - 8) / 2, y + 6, 14, cw - 14, RGBA(160, 168, 186, 255), ALIGN_CENTER);
                font_draw_fit(res.display, t, cx + (cw - 8) / 2, y + 24, 28, cw - 14, WHITE, ALIGN_CENTER);
            }
        }
    }
    // where in the song: the section, a bar; in practice how its runs have gone
    y = by - 52;
    int pspeed, pruns, pbest;
    if (practicing && game_practice_info(&pspeed, &pruns, &pbest) && pruns)
        snprintf(t, sizeof(t), "%s   %d %s, best %d%%", part, pruns, pruns == 1 ? "run" : "runs", pbest);
    else
        snprintf(t, sizeof(t), "%s", part);
    font_draw_fit(res.ui, t, lx, y, 19, ex - lx, RGBA(255, 215, 110, 255), ALIGN_LEFT);
    gfx_rect(lx - 1, y + 25, ex - lx + 2, 9 + 2, RGBA(52, 60, 78, 255));
    gfx_rect(lx, y + 25 + 1, ex - lx, 9, RGBA(0, 0, 0, 255));
    gfx_rect_grad(lx, y + 25 + 1, (ex - lx) * song_pct / 100.0f, 9, RGBA(255, 220, 120, 255), RGBA(220, 140, 40, 255));
    for (int i = 0; i < n; i++) {
        const float yy = by + i * (bh + 10);
        tap_item(lx - 4, yy, ex - lx + 8, bh, i - menu_index);
        stm_button(lx - 4, yy, ex - lx + 8, bh, items[i], i == menu_index, bh * 0.56f);
    }
    gfx_2d();
}

static void pause_screen(void)
{
    if (replay_playing()) {
        replay_pause_screen();
        return;
    }
    // RESUME, RESTART, PRACTICE THIS PART (a named section, out of practice and the tour), OPTIONS, QUIT
    enum { P_RESUME, P_RESTART, P_PART, P_OPTIONS, P_QUIT, P_WIND };
    char part[48];
    game_section_now(part, sizeof(part));
    section_title(part);
    int ids[6], n = 0;
    ids[n++] = P_RESUME;
    if (run_wind_ready())
        ids[n++] = P_WIND;              // (a Tour run's Second Wind: the crowd back at full)
    if (!mp_round && !rogue_on)         // (played together: the round goes on, or it's left; a run's song isn't restarted)
        ids[n++] = P_RESTART;
    if (part[0] && !practicing && !tour_on && !mp_round)
        ids[n++] = P_PART;
    ids[n++] = P_OPTIONS;
    ids[n++] = P_QUIT;
    static const char * const names[] = {"RESUME", "RESTART", "PRACTICE THIS PART", "OPTIONS", "QUIT", "USE SECOND WIND"};
    const char * items[5];
    for (int i = 0; i < n; i++)
        items[i] = ids[i] == P_QUIT && practicing ? "PRACTICE MENU" : names[ids[i]];
    if (menu_index >= n)
        menu_index = 0;
    for (int i = 0; i < n; i++)
        if (ids[i] == P_OPTIONS)
            pause_options_at = i;      // where Options comes back to
    if (repeat & BTN_UP) {
        menu_index = (menu_index + n - 1) % n;
        ui_sound(SND_UI_MOVE);
    }
    if (repeat & BTN_DOWN) {
        menu_index = (menu_index + 1) % n;
        ui_sound(SND_UI_MOVE);
    }
    bool resume = pressed & (BTN_START | BTN_CIRCLE);
    if (pressed & BTN_CROSS) {
        ui_sound(SND_UI_SELECT);
        int id = ids[menu_index];
        if (id == P_RESUME)
            resume = true;
        else if (id == P_RESTART) {
            game_pause(false);
            game_restart();
            go(S_PLAY);
            return;
        } else if (id == P_PART) {
            // straight into practice on the section the song was in, at the speed practice had last
            // (not game_result: half a run mustn't be kept as the chart's best ghost)
            Song * s = songs_get(sel);
            game_playing(&sel_part, &sel_diff);
            game_stop();
            setlist_at = -1;
            if (s)
                read_sections(s);
            for (int i = 0; i < pr_count; i++)
                if (!strcmp(pr[i].name, part))
                    pr_from = pr_to = pr_focus = i;
            pr_step = PR_STEP_SET;
            pr_set_row = 0;
            go(pr_count ? S_PRACTICE : S_SELECT);
            return;
        } else if (id == P_WIND) {
            run_wind_use();
            say("Second Wind: the crowd's back with you");
            resume = true;
        } else if (id == P_OPTIONS) {
            options_from = S_PAUSE;
            go(S_OPTIONS);
            return;
        } else {
            if (rogue_on) {
                // walking off in a run: the crowd's gone (a failed song)
                Result r = game_result();
                r.failed = true;
                game_stop();
                run_after(&r);
                go(S_ROGUE);
                return;
            }
            game_stop();
            setlist_at = -1;
            if (faceoff) {
                // a face-off called off mid-song: back to whoever started it
                player_switch(faceoff_p[0]);
                faceoff = 0;
            }
            go(practicing ? S_PRACTICE : from_list());
            practicing = false;
            sel_t = now_s;
            return;
        }
    }
    if (resume && mp_round) {
        // played together: both count down to one moment and go on from one place, the earlier of where each paused
        // (the second to pause had played on a little, the network's delay: from there the other skipped notes)
        mp_resume_at = plat_now_us() / 1e6 + 1.5;
        mp_resume_t = game_time();
        if (mp_their_pause_t >= 0 && mp_their_pause_t < mp_resume_t)
            mp_resume_t = mp_their_pause_t;
        mp_resume_mine = true;
        mp_send_resume(mp_resume_t, mp_resume_at);
        go(S_RESUME);
        return;
    }
    if (resume) {
        if (cfg.no_countdown) {
            game_pause(false);
            go(S_PLAY);
        } else
            go(S_RESUME);
        return;
    }
    game_draw();
    gfx_2d();
    const float under = plat_below();
    if (under > 60) {
        pause_upright(items, n, part, under);
        gfx_end();
        return;
    }
    gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 150));
    // (the new look: the menu left of the middle, the song's card beside it)
    const float PCX = ui_new() ? 300 : SCREEN_W / 2;
    float step = n > 4 ? 44 : 54, size = n > 4 ? 34 : 40;
    float pfh = 192 - 92 + n * step + 10, pcy = 92 + pfh + 10;      // (the frame round its rows, the card under it)
    if (ui_new()) {
        // the main menu's frame, its header, its buttons - growing in from a little under its size, fading up
        double pt = (now_s - screen_t) / 0.22;
        if (pt < 1) {
            float e = 1 - (float)((1 - pt) * (1 - pt) * (1 - pt));
            gfx_enter(0, 0.95f + 0.05f * e, 0.2f + 0.8f * e, true);
        }
        stm_frame(PCX - 210, 92, 420, pfh, "Paused");
    } else {
        // GHWT's stitched patch with its emblem
        gfx_sprite(atlas_get(res.hud, "dialog_bg"), PCX - 210, 40, 420, 420, WHITE);
        font_draw_shadow(TITLE_FONT, "PAUSED", PCX, 138, 46, RGBA(255, 225, 160, 255), ALIGN_CENTER);
    }
    if (mp_round)
        font_draw_fit(res.ui, mp_they_paused ? "by the other player: either can resume" : "on both: either can resume",
                      PCX, 92, 18, 380, RGBA(230, 220, 200, 255), ALIGN_CENTER);
    // (the rows close up a little when there are five: step, size above)
    for (int i = 0; i < n; i++) {
        float y = 192 + i * step;
        tap_item(PCX - 170, y - 4, 340, step, i - menu_index);
        if (ui_new()) {
            stm_button(PCX - 180, y - 2, 360, step - 8, items[i], i == menu_index, (step - 8) * 0.74f);
            continue;
        }
        if (i == menu_index)
            select_bar(PCX - 170, y - 4, 340, step - 4, WHITE);
        uint32_t col = i == menu_index ? RGBA(255, 230, 150, 255) : RGBA(210, 200, 190, 255);
        if (font_width(TITLE_FONT, items[i], size) > 320)
            font_draw_fit(TITLE_FONT, items[i], PCX, y, size, 320, col, ALIGN_CENTER);
        else
            font_draw_shadow(TITLE_FONT, items[i], PCX, y, size, col, ALIGN_CENTER);
    }
    // where in the song: the section, and a bar, on a plate of their own under the patch, clear of its stitching
    if (!ui_new())
        pcy = 464;
    if (ui_new())
        panel(PCX - 210, pcy, 420, 70);       // (as wide as the frame, just under it)
    else {
        gfx_rect_grad(PCX - 200, 464, 400, 70, RGBA(12, 8, 18, 230), RGBA(4, 2, 8, 240));
        gfx_rect(PCX - 200, 464, 400, 2, RGBA(210, 170, 90, 210));
        gfx_rect(PCX - 200, 532, 400, 2, RGBA(210, 170, 90, 120));
    }
    if (part[0])
        font_draw_fit(res.ui, part, PCX, pcy + 5, 18, 360, RGBA(255, 215, 110, 255), ALIGN_CENTER);
    int song_pct, notes_pct;
    game_status(&song_pct, &notes_pct);
    char line[64];
    if (notes_pct >= 0)
        snprintf(line, sizeof(line), "%d%% through   %d%% of notes", song_pct, notes_pct);
    else
        snprintf(line, sizeof(line), "%d%% through", song_pct);
    int pspeed, pruns, pbest;
    if (practicing && game_practice_info(&pspeed, &pruns, &pbest) && pruns) {
        // practice: the stretch, and how the runs through it have gone
        char more[64];
        snprintf(more, sizeof(more), "   %d %s, best %d%%", pruns, pruns == 1 ? "run" : "runs", pbest);
        strncat(line, more, sizeof(line) - strlen(line) - 1);
    }
    font_draw_fit(res.ui, line, PCX, pcy + 25, 20, 380, RGBA(225, 215, 200, 255), ALIGN_CENTER);
    gfx_rect(PCX - 171, pcy + 50, 342, 10, ui_new() ? RGBA(52, 60, 78, 255) : RGBA(70, 60, 50, 255));
    gfx_rect(PCX - 170, pcy + 51, 340, 8, RGBA(0, 0, 0, 255));
    gfx_rect_grad(PCX - 170, pcy + 51, 340 * song_pct / 100.0f, 8, RGBA(255, 220, 120, 255), RGBA(220, 140, 40, 255));
    if (ui_new()) {
        // the song's card: its cover, its name, what's being played, and how it's going
        const float cx = 528, cy = 92, cw = 400, ch = pcy + 70 - 92;
        stm_sheet(cx, cy, cw, ch, 0);
        Song * ps = songs_get(sel);
        if (ps && art_for != sel)
            load_art(ps);               // (a song started straight from a test or a setlist: its cover now)
        float as = 132;
        draw_cover(ps && art_for == sel ? art : NULL, cx + 18, cy + 18, as);
        if (ps) {
            char up[160];
            upper(up, sizeof(up), ps->name);
            font_draw_fit(res.display, up, cx + 18 + as + 16, cy + 18, 30, cw - as - 50, WHITE, ALIGN_LEFT);
            font_draw_fit(res.ui, ps->artist, cx + 18 + as + 16, cy + 54, 18, cw - as - 50, STC_INFO, ALIGN_LEFT);
            int pp = -1, pd = -1;
            game_playing(&pp, &pd);
            char pl[64], al[40];
            if (game_arcade())
                snprintf(al, sizeof(al), "Arcade %d-Lane%s", game_arcade_lanes() == 4 ? 4 : 5,
                         game_arcade_solo() ? " Solo Mix" : "");
            snprintf(pl, sizeof(pl), "%s  -  %s", game_arcade() ? al : pp >= 0 ? part_name(pp) : "",
                     pd >= 0 ? diff_name(pd) : "");
            font_draw_fit(res.ui, pl, cx + 18 + as + 16, cy + 80, 16, cw - as - 50, RGBA(200, 206, 220, 255), ALIGN_LEFT);
        }
        int sc, sk, mu, pc;
        float rk;
        bool spo;
        game_live(&sc, &sk, &mu, &rk, &pc, &spo);
        struct { const char * k; char v[32]; } rows[4];
        rows[0].k = "Score", snprintf(rows[0].v, 32, "%d", sc);
        rows[1].k = "Streak", snprintf(rows[1].v, 32, "%d", sk);
        rows[2].k = "Multiplier", snprintf(rows[2].v, 32, "%dx", mu);
        rows[3].k = "Notes hit", snprintf(rows[3].v, 32, notes_pct >= 0 ? "%d%%" : "-", notes_pct);
        float ry = cy + as + 34;
        gfx_rect(cx + 18, ry - 10, cw - 36, 1, RGBA(46, 53, 69, 255));
        for (int k = 0; k < 4; k++) {
            float yy = ry + k * 28;
            font_draw(res.ui, rows[k].k, cx + 22, yy, 19, RGBA(200, 206, 220, 255), ALIGN_LEFT);
            font_draw(res.display, rows[k].v, cx + cw - 22, yy - 3, 24, WHITE, ALIGN_RIGHT);
        }
        // the crowd's meter, as a line under them
        float my = ry + 4 * 28 + 6, mw = cw - 44;
        gfx_rect(cx + 22, my, mw, 6, RGBA(30, 34, 44, 255));
        uint32_t mc = rk < 0.33f ? RGBA(236, 44, 66, 255) : rk < 0.66f ? RGBA(248, 186, 40, 255) : RGBA(74, 204, 86, 255);
        gfx_rect(cx + 22, my, mw * (rk < 0 ? 0 : rk > 1 ? 1 : rk), 6, mc);
        font_draw(res.ui, "Crowd", cx + 22, my + 10, 14, RGBA(150, 158, 176, 255), ALIGN_LEFT);
        {
            // the best on this chart, to beat
            int bp = -1, bd = -1;
            game_playing(&bp, &bd);
            const Score * b = ps && bp >= 0 && bp < PART_COUNT && bd >= 0 && bd < DIFF_COUNT && !game_arcade() ? &ps->best[bp][bd] : NULL;
            char bt[64];
            if (b && b->score)
                snprintf(bt, sizeof(bt), "Your best  %d  (%d%%)", b->score, b->percent);
            else
                snprintf(bt, sizeof(bt), "No best on this chart yet");
            font_draw_fit(res.ui, bt, cx + cw / 2, cy + ch - 34, 17, cw - 40, STC_INFO_DIM, ALIGN_CENTER);
        }
    }
    gfx_end();
}

// back from the pause menu: three, two, one over the waiting highway, so the fingers are ready when it moves
static void resume_screen(void)
{
    const double step = 0.5;
    int left = 3 - (int)((now_s - screen_t) / step);
    static int said;
    bool together = mp_round && mp_resume_at > 0;
    if (together) {
        // to the moment agreed with the other device, then on from the same place in the song on both
        double to = mp_resume_at - plat_now_us() / 1e6;
        left = to > 0 ? (int)ceil(to / step) : 0;
        if (left > 3)
            left = 3;
    }
    if ((pressed & BTN_START) && !together) {
        ui_sound(SND_UI_BACK);
        go(S_PAUSE);
        return;
    }
    if (left <= 0) {
        game_pause(false);
        if (together) {
            mp_sync(mp_resume_at - mp_resume_t / game_song_speed());
            mp_resume_at = 0;
        }
        go(S_PLAY);
        return;
    }
    if (screen_frames == 0 || left != said) {
        said = left;
        ui_sound(SND_UI_MOVE);
    }
    game_draw();
    gfx_2d();
    gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 90));
    char t[4];
    snprintf(t, sizeof(t), "%d", left);
    float a = (float)fmod(now_s - screen_t, step) / (float)step;
    font_draw_shadow(res.title, t, SCREEN_W / 2, 190 - a * 8, 110 + a * 16, fade_alpha(RGBA(255, 225, 120, 255), 1 - a * a),
                     ALIGN_CENTER);
    gfx_end();
}

// ------------------------------------------------------------------------------------------------------- results

// straight from the results to the part that went worst
static bool results_can_practice(void)
{
    return !tour_on && setlist_at < 0 && !practicing && result.worst[0] && result.worst_pct < 100;
}

// who came where: the winner on top, what the mode counts big at the right, how each of them played under it
static void draw_places(const Song * s)
{
    static const uint32_t medal[4] = {RGBA(255, 208, 70, 255), RGBA(206, 214, 228, 255), RGBA(214, 142, 84, 255), RGBA(120, 126, 142, 255)};
    char t[160];
    snprintf(t, sizeof(t), AS_IS "%s   -   %s", tr(party_name(result.party < 0 ? 0 : result.party)), s ? s->name : "");
    font_draw_fit(res.ui, t, SCREEN_W / 2, 100, 20, 820, ui_new() ? STC_INFO : RGBA(230, 225, 215, 255), ALIGN_CENTER);
    const int n = result.places_n;
    const float h = n > 3 ? 74 : 84, top = 142 + (4 - n) * 24;
    menu_want0 = 100, menu_want1 = 860;
    for (int i = 0; i < n; i++) {
        float a = (float)((now_s - screen_t - 0.15 - (n - 1 - i) * 0.22) / 0.35);      // (the last first, the winner on the last beat)
        if (a <= 0)
            continue;
        a = a > 1 ? 1 : a;
        const float e = 1 - (1 - a) * (1 - a) * (1 - a), x = 110 - 30 * (1 - e), y = top + i * (h + 8), w = 740;
        const __typeof__(result.places[0]) * p = &result.places[i];
        const uint32_t c = medal[(p->place - 1) & 3];
        gfx_round_rect(x, y, w, h, 7, fade_alpha(p->me ? RGBA(74, 30, 34, 240) : RGBA(30, 35, 48, 240), e), fade_alpha(p->me ? RGBA(40, 16, 20, 240) : RGBA(18, 21, 30, 240), e));
        gfx_rect(x, y + 6, 5, h - 12, fade_alpha(c, e));
        snprintf(t, sizeof(t), "%d", p->place);
        font_draw(TITLE_FONT, t, x + 46, y + h / 2 - 27, 52, fade_alpha(c, e), ALIGN_CENTER);
        font_draw_fit(TITLE_FONT, p->name, x + 92, y + h / 2 - 32, 32, 330, fade_alpha(WHITE, e), ALIGN_LEFT);
        snprintf(t, sizeof(t), "%s %s      %d%% of notes      best streak %d", p->lanes ? (p->lanes == 4 ? "4-Lane" : "5-Lane") : part_name(p->part), diff_name(p->diff), p->pct, p->streak);
        font_draw_fit(res.ui, t, x + 92, y + h / 2 + 6, 17, 400, fade_alpha(RGBA(190, 198, 214, 255), e), ALIGN_LEFT);
        font_draw_fit(TITLE_FONT, commas((long long)(p->score * e)), x + w - 22, y + h / 2 - 32, 38, 230, fade_alpha(p->place == 1 ? RGBA(255, 226, 130, 255) : WHITE, e), ALIGN_RIGHT);
        font_draw_fit(res.ui, "score", x + w - 22, y + h / 2 + 10, 15, 230, fade_alpha(RGBA(170, 178, 196, 255), e), ALIGN_RIGHT);
    }
}

typedef struct {
    const char * label;
    char value[48];
} ResultRow;

// what a song came to, a line each: how many lines
static int results_rows(ResultRow rows[6])
{
    int pct = result.notes_total ? result.notes_hit * 100 / result.notes_total : 0;
    {
        // the score counts up as the stars come
        float a = (float)((now_s - screen_t) / 1.2);
        a = a > 1 ? 1 : a < 0 ? 0 : a;
        a = 1 - (1 - a) * (1 - a) * (1 - a);
        snprintf(rows[0].value, sizeof(rows[0].value), "%s", commas((long long)(result.score * a)));
    }
    rows[0].label = "Score";
    snprintf(rows[1].value, sizeof(rows[1].value), "%d%%  (%d / %d)", pct, result.notes_hit, result.notes_total);
    rows[1].label = "Notes hit";
    if (result.overhits || result_arc)      // (Arcade counts them as Stage Tour does, none included)
        snprintf(rows[2].value, sizeof(rows[2].value), "%d   (%d overhit%s)", result.best_streak, result.overhits,
                 result.overhits == 1 ? "" : "s");
    else
        snprintf(rows[2].value, sizeof(rows[2].value), "%d", result.best_streak);
    rows[2].label = "Best streak";
    snprintf(rows[3].value, sizeof(rows[3].value), "%d / %d", result.sp_hit, result.sp_total);
    rows[3].label = "Star Power phrases";
    snprintf(rows[4].value, sizeof(rows[4].value), "%d.%d%%   P %d  G %d  OK %d", result.accuracy_x10 / 10,
             result.accuracy_x10 % 10, result.perfects, result.greats, result.goods);
    rows[4].label = "Accuracy";
    rows[5].label = "Your timing";
    if (!result.timed)
        strcpy(rows[5].value, "-");
    else {
        // how many hits were within 30 ms, and which way the rest leaned
        int all = result.early + result.on_time + result.late, on = all ? result.on_time * 100 / all : 0;
        if (abs(result.off_ms) < 5)
            snprintf(rows[5].value, sizeof(rows[5].value), "%d%% on time, right on it", on);
        else
            snprintf(rows[5].value, sizeof(rows[5].value), "%d%% on time, %d ms %s", on, abs(result.off_ms),
                     result.off_ms > 0 ? "late" : "early");
    }
    int nrows = 6;
    if (result.part == PART_VOCALS) {
        // a singer's results: phrases, not notes; no frets, so no overhits, Star Power notes or timing
        rows[1].label = "Phrases sung";
        rows[2].label = "Best run of phrases";
        nrows = 3;
    }
    return nrows;
}

// under the lines: how it went from the song's start to its end, or a full combo said so, or the last plays side by side. x, w: how wide; top: how far down; mid: where a full combo goes
static void results_foot(float x, float w, float top, float mid, int nrows)
{
    bool strip = false;
    for (int i = 0; i < RESULT_STRIP; i++)
        strip |= result.strip[i] != 255;
    if (results_history) {
        // the last plays as bars, this one lit; the best and the average beside
        const float h = 34;
        int best = 0;
        long sum = 0;
        for (int i = 0; i < hist_n; i++) {
            best = hist[i].score.score > best ? hist[i].score.score : best;
            sum += hist[i].score.score;
        }
        gfx_rect(x - 3, top - 3, w + 6, h + 6, RGBA(0, 0, 0, 200));
        float cell = w / HIST_MAX;
        for (int i = 0; i < hist_n; i++) {
            const Score * sc = &hist[i].score;
            float bh = best ? h * sc->score / (float)best : 0;
            bh = bh < 3 ? 3 : bh;
            bool last = i == hist_n - 1 && hist_has_this;
            uint32_t c = last ? RGBA(255, 210, 90, 255) : sc->fc ? RGBA(120, 220, 255, 255) : RGBA(150, 150, 160, 255);
            gfx_rect(x + i * cell + 4, top + h - bh, cell - 8, bh, c);
            char v[16];
            snprintf(v, sizeof(v), "%d%%", sc->percent);
            font_draw(res.ui, v, x + i * cell + cell / 2, top + h - 18, 16,
                      bh >= 18 ? RGBA(20, 20, 20, 255) : RGBA(230, 230, 230, 255), ALIGN_CENTER);
        }
        char line[120];
        snprintf(line, sizeof(line), "Last %d %s   best %d   average %ld", hist_n, hist_n == 1 ? "play" : "plays", best,
                 sum / hist_n);
        font_draw_fit(res.ui, line, x, top + 40, 24, w * 0.74f, RGBA(220, 210, 200, 255), ALIGN_LEFT);
        int before = hist_n - (hist_has_this ? 2 : 1);   // the play before this one
        if (before >= 0 && !result.failed) {
            int prev = hist[before].score.score, d = result.score - prev;
            snprintf(line, sizeof(line), "%+d vs last time", d);
            font_draw_fit(res.ui, line, x + w, top + 40, 24, w * 0.25f, d >= 0 ? RGBA(130, 230, 130, 255) : RGBA(255, 150, 120, 255),
                          ALIGN_RIGHT);
        }
    } else if (result.fc && ui_new()) {
        // FULL COMBO! landing after the rows: big, settling to its size, a sweep of light across it once
        float a = (float)((now_s - screen_t - 0.2 - nrows * 0.08 - 0.15) / 0.35);
        if (a > 0) {
            a = a > 1 ? 1 : a;
            float e = 1 - (1 - a) * (1 - a), sz = 56 * (1.35f - 0.35f * e), cx = mid, cy = top + 24;
            font_draw(TITLE_FONT, "FULL COMBO!", cx, cy - sz / 2, sz, fade_alpha(RGBA(255, 210, 60, 255), e), ALIGN_CENTER);
            float sw = (float)((now_s - screen_t - 1.4) / 0.6);
            if (sw > 0 && sw < 1) {
                gfx_blend(BLEND_ADD);
                float w2 = font_width(TITLE_FONT, "FULL COMBO!", 56), x = cx - w2 / 2 + sw * w2;
                gfx_sprite(atlas_get(res.game, "glow"), x - 50, cy - 40, 100, 80, RGBA(255, 230, 150, (int)(150 * sinf(sw * 3.1416f))));
                gfx_blend(BLEND_ALPHA);
            }
        }
    } else if (result.fc)
        font_draw_shadow(TITLE_FONT, "FULL COMBO!", mid, top - 4, 56, RGBA(255, 210, 60, 255), ALIGN_CENTER);
    else if (strip) {
        // the song start to end: green all hit, down to red; it fills in as the stars come
        const float cell = w / RESULT_STRIP;
        float a = (float)((now_s - screen_t) / 1.2);
        int shown = a >= 1 ? RESULT_STRIP : (int)(a * RESULT_STRIP);
        gfx_rect(x - 3, top + 1, w + 6, 30, RGBA(0, 0, 0, 200));
        for (int i = 0; i < shown; i++) {
            int v = result.strip[i];
            if (v == 255)
                continue;
            uint32_t c = v >= 100 ? RGBA(70, 200, 90, 255) : v >= 85 ? RGBA(170, 205, 70, 255)
                         : v >= 60 ? RGBA(240, 170, 50, 255) : RGBA(225, 60, 45, 255);
            gfx_rect(x + i * cell + 0.5f, top + 4, cell - 1, 24, c);
        }
        char line[120];
        if (result.worst[0] && result.worst_pct < 100)
            snprintf(line, sizeof(line), "Toughest part: %s, %d%%", result.worst, result.worst_pct);
        else
            snprintf(line, sizeof(line), "Start to end, where the notes went");
        font_draw_fit(res.ui, line, x, top + 36, 24, w * 0.70f, RGBA(220, 210, 200, 255), ALIGN_LEFT);
        if (result.weak_pad && result.weak_pct < 100) {
            snprintf(line, sizeof(line), "%s: %d%%", result.weak_pad, result.weak_pct);
            font_draw_fit(res.ui, line, x + w, top + 36, 24, w * 0.28f, RGBA(255, 190, 120, 255), ALIGN_RIGHT);
        }
    }
}

// A phone held upright: the same page laid out for it - the song, the cover beside its stars and score, the lines across the whole width, and how it went under them. (It was the wide page's two
// halves one over the other, the cover's a stamp in the middle)
static void results_upright(const Song * s, float below)
{
    const float x = 257, w = 446, foot = SCREEN_H + below - plat_menu_pad() - 10, mid = x + w / 2;
    menu_alone = true;
    menu_want0 = x, menu_want1 = x + w;
    gfx_2d_tall(below);
    char t[200];
    if (result_arc)
        snprintf(t, sizeof(t), "Arcade %d-Lane%s  %s", result_arc, result_arc_solo ? " Solo Mix" : "", diff_name(result.diff));
    else
        snprintf(t, sizeof(t), "%s  %s", part_name(result.part), diff_name(result.diff));
    stm_frame(x - 6, 4, w + 12, foot - 4, t);
    const uint32_t red = RGBA(255, 90, 70, 255), green = RGBA(120, 230, 120, 255);
    uint32_t hc = result.failed ? red : WHITE;
    snprintf(t, sizeof(t), "%s", result.failed ? "SONG FAILED" : s ? s->name : "");
    if (result.versus) {
        hc = result.versus == 2 ? red : green;
        if (result.versus == 4)
            snprintf(t, sizeof(t), "BAND SCORE  %d", result.score + result.rival_score);
        else if (result.versus == 2)
            snprintf(t, sizeof(t), "%s WINS", result.rival_name);
        else
            snprintf(t, sizeof(t), "%s", result.versus == 1 ? result_duo ? "PLAYER 1 WINS!" : "YOU WIN!" : "A DRAW!");
        if (mp_round && !mp_final_in && result.versus != 4)
            snprintf(t, sizeof(t), "WAITING FOR %.20s...", result.rival_name);
    } else if (result.battle)
        hc = result.battle == 1 ? green : red, snprintf(t, sizeof(t), "%s", result.battle == 1 ? "YOU WIN!" : "RIVAL WINS");
    font_draw_shrink(TITLE_FONT, t, mid, 70, 42, 0.5f, w - 28, hc, ALIGN_CENTER);
    if (s) {
        snprintf(t, sizeof(t), result.failed || result.versus || result.battle ? "%s  -  %s" : "%s%s", result.failed || result.versus || result.battle ? s->name : "", s->artist);
        font_draw_fit(res.ui, t, mid, 118, 20, w - 28, STC_INFO, ALIGN_CENTER);
    }
    float y = 154;
    if (result.battle || result.versus) {
        const int top = result.score > result.rival_score ? result.score : result.rival_score;
        for (int k = 0; k < 2; k++, y += 26) {
            const int sc = k ? result.rival_score : result.score;
            const bool won = result.versus ? result.versus >= 3 || (k == 0) == (result.versus == 1) : (k == 0) == (result.battle == 1);
            font_draw_fit(res.ui, k ? result.rival_name : result_duo ? "Player 1" : "You", x + 10, y - 3, 18, 110, k ? RGBA(255, 160, 140, 255) : RGBA(150, 215, 255, 255), ALIGN_LEFT);
            gfx_rect(x + 126, y, 220, 14, RGBA(0, 0, 0, 170));
            gfx_rect(x + 126, y, 220.0f * sc / (top < 1 ? 1 : top), 14, k ? RGBA(235, 70, 55, won ? 255 : 150) : RGBA(70, 190, 255, won ? 255 : 150));
            snprintf(t, sizeof(t), "%d", sc);
            font_draw(res.ui, t, x + w - 10, y - 3, 18, WHITE, ALIGN_RIGHT);
        }
        y += 6;
    }
    // the cover, and beside it the stars, the rank and the score
    const float cv = 148, rx = x + 10 + cv + 18, rw = x + w - 10 - rx, a = (float)((now_s - screen_t) / 1.2);
    draw_cover(art_for == sel ? art : NULL, x + 10, y, cv);
    ResultRow rows[6];
    const int nrows = results_rows(rows);
    if (!result.failed) {
        int shown = (int)(a * result.stars + 0.999f);
        shown = shown > result.stars ? result.stars : shown;
        static int ticked;
        static double ticked_for;
        if (ticked_for != screen_t)
            ticked_for = screen_t, ticked = 0;
        if (shown > ticked && shown < 6) {
            ticked = shown;
            sound_play(res.snd[SND_STAR], 0.35f, false);
        }
        draw_stars(shown >= 6 || (result.stars >= 6 && a >= 1) ? 6 : shown, rx, y + 4, 40);
        if (result.rank[0] && result.part != PART_VOCALS && a >= 1) {
            const uint32_t rc = result.rank[0] == 'S' ? RGBA(255, 214, 70, 255) : result.rank[0] == 'A' ? green : result.rank[0] == 'F' ? RGBA(255, 80, 60, 255) : RGBA(220, 220, 230, 255);
            font_draw_shadow(TITLE_FONT, result.rank, x + w - 14, y + 44, 54, rc, ALIGN_RIGHT);
        }
    }
    font_draw(res.ui, "Score", rx, y + 62, 18, RGBA(170, 178, 192, 255), ALIGN_LEFT);
    font_draw_fit(res.display ? res.display : res.ui, rows[0].value, rx, y + 82, 50, rw, WHITE, ALIGN_LEFT);
    if (result_best)
        font_draw_shadow(res.ui, "NEW BEST!", rx, y + 130, 18, RGBA(120, 220, 255, 255), ALIGN_LEFT);
    else if (result_medal) {
        snprintf(t, sizeof(t), "%s MEDAL!", medal_names[result_medal]);
        font_draw_shadow(res.ui, t, rx, y + 130, 18, medal_cols[result_medal], ALIGN_LEFT);
    }
    y += cv + 20;
    // the lines, as tall as there's room for
    const float room = foot - 96 - y, rh = fmaxf(26, fminf(42, room / (nrows - 1)));
    for (int i = 1; i < nrows; i++, y += rh) {
        float in = (float)((now_s - screen_t - 0.2 - i * 0.08) / 0.3);
        in = in < 0 ? 0 : in > 1 ? 1 : in;
        const float dx = 26 * (1 - in) * (1 - in) * (1 - in);
        if (i & 1)
            gfx_rect(x + 4, y, w - 8, rh - 3, RGBA(255, 255, 255, (int)(9 * in)));
        font_draw_fit(res.ui, rows[i].label, x + 12 + dx, y + (rh - 3) / 2 - 12, 22, w * 0.40f, fade_alpha(RGBA(205, 210, 220, 255), in), ALIGN_LEFT);
        font_draw_fit(res.ui, rows[i].value, x + w - 12 + dx, y + (rh - 3) / 2 - 12, 22, w * 0.54f, fade_alpha(RGBA(255, 236, 190, 255), in), ALIGN_RIGHT);
    }
    if (y + 74 < foot)
        results_foot(x + 12, w - 24, y + 12, mid, nrows);
    y += 82;
    // and what else there's to say of it, a line each while there's room
    for (int k = 0; k < 4 && y + 24 < foot; k++) {
        t[0] = 0;
        if (k == 0 && result_slowed)
            snprintf(t, sizeof(t), "Song speed %d%%: not saved", result_slowed);
        else if (k == 0 && result_daily)
            snprintf(t, sizeof(t), "Daily song done: %d day%s in a row", daily_streak(), daily_streak() == 1 ? "" : "s");
        else if (k >= 1 && k <= 2 && k - 1 < result_ach_n)
            snprintf(t, sizeof(t), "Unlocked: %s", achieve_get(result_ach[k - 1])->name);
        else if (k == 3 && result.vox_graded)
            snprintf(t, sizeof(t), "Vocals: %d points, %d of %d phrases strong", result.vox_points, result.vox_good, result.vox_graded);
        if (!t[0])
            continue;
        font_draw_fit(res.ui, t, mid, y, 20, w - 24, RGBA(255, 210, 90, 255), ALIGN_CENTER);
        y += 26;
    }
    gfx_2d();
}

// Asked once, over the results: a timing window smaller than Guitar Hero 3's own (Strict, Pro, GH3 Precision) has just cost them notes that one would have counted. Theirs is kept if they say so, and
// nothing's said about it again
static bool window_ask;

static void window_question(void)
{
    char d[160];
    dim_all(RGBA(0, 0, 0, 170));
    gfx_rect(100, 150, 760, 214, RGBA(9, 11, 20, 250));
    if (ui_new()) {
        sheet_k = 1;
        stm_sheet(100, 150, 760, 214, 0);
    } else
        panel(100, 150, 760, 214);
    font_draw_fit(TITLE_FONT, "SO CLOSE", SCREEN_W / 2, 166, 40, 724, RGBA(255, 210, 90, 255), ALIGN_CENTER);
    snprintf(d, sizeof(d), "%d of the notes you missed were the right frets, just outside your timing window.", result.just_out);
    font_draw_fit(res.ui, d, SCREEN_W / 2, 228, 24, 724, WHITE, ALIGN_CENTER);
    font_draw_fit(res.ui, "It's set smaller than Guitar Hero 3's own, which would have counted them.", SCREEN_W / 2, 260, 24, 724, WHITE, ALIGN_CENTER);
    font_draw_fit(res.ui, "Play with Guitar Hero 3's from now on?", SCREEN_W / 2, 306, 26, 724, RGBA(255, 225, 150, 255), ALIGN_CENTER);
}

// The results with the band beside them: all there is to say of the run down the left, and the stage whole on the right (game_after_draw). Each line comes in after the one over it, the stars land one by one
static void results_beside(Song * s)
{
#ifndef __vita__
    if (getenv("GHV_BARESTAGE")) {          // tests: the stage alone
        gfx_end();
        return;
    }
#endif
    const float X = 26, Y = 22, W = 498, H = 446, in = (float)((now_s - screen_t) / 0.45), e0 = in >= 1 ? 1 : 1 - (1 - in) * (1 - in) * (1 - in);
    const float dx0 = -(W + 60) * (1 - e0), L = X + 24 + dx0, R = X + W - 24 + dx0;
    const bool lost = result.failed;
    const uint32_t red = RGBA(255, 92, 72, 255), sub_ = RGBA(196, 200, 212, 255), val = RGBA(255, 238, 200, 255);
    {
        // (the stage a little darker towards them, with no edge to it)
        const float over = gfx_over_x(), q[4][3] = {{-over, 0, 0}, {X + W + 190, 0, 0}, {X + W + 190, SCREEN_H, 0}, {-over, SCREEN_H, 0}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const uint32_t d = RGBA(0, 0, 0, (int)(150 * e0)), n = RGBA(0, 0, 0, 0), c[4] = {d, n, n, d};
        gfx_tex(NULL);
        gfx_quad(q, uv, c);
    }
    sheet_k = 0.90f;
    stm_sheet(X + dx0, Y, W, H, 0);
    sheet_k = 1;
    gfx_rect(X + dx0, Y, 4, H, lost ? RGBA(214, 52, 38, 255) : RGBA(255, 186, 60, 255));
    // the song, its cover beside its name
    draw_cover(art_for == sel ? art : NULL, R - 92, Y + 18, 92);
    char t[160];
    font_draw_shrink(TITLE_FONT, lost ? "SONG FAILED" : s ? s->name : "", L, Y + 16, 40, 0.55f, W - 156, lost ? red : WHITE, ALIGN_LEFT);
    if (s) {
        snprintf(t, sizeof(t), AS_IS "%s  -  %s", s->name, s->artist);
        font_draw_fit(res.ui, lost ? t : s->artist, L, Y + 62, 19, W - 156, STC_INFO, ALIGN_LEFT);
    }
    if (result_arc)
        snprintf(t, sizeof(t), "Arcade %d-Lane%s  %s", result_arc, result_arc_solo ? " Solo Mix" : "", diff_name(result.diff));
    else
        snprintf(t, sizeof(t), "%s  %s", part_name(result.part), diff_name(result.diff));
    font_draw_fit(res.ui, t, L, Y + 88, 17, W - 156, sub_, ALIGN_LEFT);
    float y = Y + 124;
    if (!lost) {
        const float a = (float)((now_s - screen_t - 0.35) / 1.2);
        int shown = a <= 0 ? 0 : (int)(a * result.stars + 0.999f);
        shown = shown > result.stars ? result.stars : shown;
        static int ticked;
        static double ticked_for;
        if (ticked_for != screen_t)
            ticked_for = screen_t, ticked = 0;
        if (shown > ticked && shown < 6) {
            ticked = shown;
            sound_play(res.snd[SND_STAR], 0.35f, false);
        }
        draw_stars(shown >= 6 || (result.stars >= 6 && a >= 1) ? 6 : shown, L - 4, y - 4, 50);
        if (result.rank[0] && result.part != PART_VOCALS && a >= 1) {
            const float k = fminf(1, (a - 1) / 0.16f), size = 62 * (1.8f - 0.8f * k);
            const uint32_t rc = result.rank[0] == 'S' ? RGBA(255, 214, 70, 255) : result.rank[0] == 'A' ? RGBA(120, 230, 130, 255) : result.rank[0] == 'F' ? red : RGBA(220, 220, 230, 255);
            font_draw_shadow(TITLE_FONT, result.rank, R - 30, y - 8 - (size - 62) / 2, size, fade_alpha(rc, k), ALIGN_CENTER);
        }
    } else {
        // how far they got: what's missing says more than a row of dark stars
        const int song_pct = result_song_pct;
        snprintf(t, sizeof(t), "You got through %d%% of it", song_pct);
        font_draw_fit(res.ui, t, L, y - 2, 22, W - 48, val, ALIGN_LEFT);
        gfx_rect(L, y + 30, R - L, 6, RGBA(255, 255, 255, 30));
        gfx_rect(L, y + 30, (R - L) * song_pct / 100 * (in > 1 ? 1 : in < 0 ? 0 : in), 6, red);
    }
    y += 58;
    ResultRow rows[6];
    const int nrows = results_rows(rows);
    for (int i = 0; i < nrows; i++, y += 29) {
        float a = (float)((now_s - screen_t - 0.45 - i * 0.07) / 0.3);
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        const float e = 1 - (1 - a) * (1 - a) * (1 - a), dx = -22 * (1 - e);
        if (a <= 0)
            continue;
        if (!(i & 1))
            gfx_rect(L - 10, y - 2, R - L + 20, 28, RGBA(255, 255, 255, (int)(9 * e)));
        font_draw_fit(res.ui, rows[i].label, L + dx, y, 23, 210, fade_alpha(sub_, e), ALIGN_LEFT);
        font_draw_fit(res.ui, rows[i].value, R + dx, y, 23, 250, fade_alpha(val, e), ALIGN_RIGHT);
    }
    if (result.timed && !results_history && result.part != PART_VOCALS) {
        const int all = result.early + result.on_time + result.late;
        if (all) {
            const float w = R - L, e1 = w * result.early / all, o = w * result.on_time / all;
            gfx_rect(L, y, e1, 4, RGBA(110, 170, 255, 255));
            gfx_rect(L + e1, y, o, 4, RGBA(110, 220, 120, 255));
            gfx_rect(L + e1 + o, y, w - e1 - o, 4, RGBA(255, 150, 90, 255));
        }
    }
    results_foot(L, R - L, Y + 372, (L + R) / 2, nrows);
    // what there is to be proud of, one under the other over the stage
    float ty = 30;
    #define PROUD(text, col, size) do { font_draw_shadow(TITLE_FONT, text, SCREEN_W - 30, ty, size, col, ALIGN_RIGHT); ty += (size) + 8; } while (0)
    if (result_best)
        PROUD("NEW BEST!", RGBA(120, 220, 255, 255), 36);
    if (result_medal) {
        snprintf(t, sizeof(t), "%s MEDAL!", medal_names[result_medal]);
        PROUD(t, medal_cols[result_medal], 30);
    }
    for (int i = 0; i < result_ach_n && i < 3; i++) {
        snprintf(t, sizeof(t), "UNLOCKED: %s", achieve_get(result_ach[i])->name);
        PROUD(t, RGBA(255, 210, 90, 255), 20);
    }
    if (result_slowed || (result_faster && !result_daily)) {
        snprintf(t, sizeof(t), "SONG SPEED %d%%", result_slowed ? result_slowed : result_faster);
        PROUD(t, RGBA(255, 180, 100, 255), 22);
        if (result_slowed)
            PROUD("Not saved", RGBA(255, 190, 140, 255), 18);
    }
    if (result_daily) {
        PROUD("DAILY SONG DONE", RGBA(130, 230, 130, 255), 24);
        snprintf(t, sizeof(t), "%d day%s in a row", daily_streak(), daily_streak() == 1 ? "" : "s");
        PROUD(t, RGBA(170, 235, 170, 255), 18);
    }
    #undef PROUD
    const char * help[10] = {"btn_cross", "Continue"};
    int nh = 2;
    if (s && !rogue_back)
        help[nh++] = "btn_triangle", help[nh++] = "Retry";
    if (results_can_practice())
        help[nh++] = "btn_square", help[nh++] = "Practice it";
    if (result_replay)
        help[nh++] = "btn_start", help[nh++] = "Replay";
    help_bar(help, nh);
    draw_toast();
    gfx_end();
}

static void results_screen(void)
{
    Song * s = songs_get(sel);
    if (window_ask) {
        if (now_s - screen_t > 0.8 && (pressed & BTN_CROSS)) {
            cfg.hit_window = 4;
            config_save();
            ui_sound(SND_UI_SELECT);
            say("Timing window: Guitar Hero 3");
            window_ask = false;
        } else if (now_s - screen_t > 0.8 && (pressed & BTN_CIRCLE)) {
            cfg.window_kept = cfg.hit_window;
            config_save();
            ui_sound(SND_UI_BACK);
            window_ask = false;
        }
        pressed = 0;
    }
    // (the stage behind them goes with them, before anything else is begun)
    if (game_after_on() && ((pressed & (BTN_CROSS | BTN_CIRCLE)) || ((pressed & BTN_SQUARE) && s && results_can_practice()) || ((pressed & BTN_START) && s && result_replay) ||
                            ((pressed & BTN_TRIANGLE) && s && !rogue_back)))
        game_stop();
    if ((pressed & (BTN_CROSS | BTN_CIRCLE)) && (faceoff == 1 || faceoff == 3)) {
        // a face-off's turn is over: on to the hand-over, or the verdict
        ui_sound(SND_UI_SELECT);
        faceoff_r[faceoff == 1 ? 0 : 1] = result;
        if (faceoff == 1) {
            faceoff = 2;
            faceoff_pick = (faceoff_p[0] + 1) % player_count();
        } else
            faceoff = 4;
        go(S_FACEOFF);
        return;
    }
    if ((pressed & (BTN_CROSS | BTN_CIRCLE)) && mp_round) {
        // a song played together: the lobby again for the next
        ui_sound(SND_UI_SELECT);
        mp_round_over();
        go(mp_active() ? S_MLOBBY : S_MULTI);
        return;
    }
    if (mp_round)       // a retry or practice alone would leave the other one waiting: the next is picked together
        pressed &= ~(uint32_t)(BTN_TRIANGLE | BTN_SQUARE | BTN_START);
    if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
        ui_sound(SND_UI_SELECT);
        // on to the next of the setlist, on the same part and difficulty when it has them
        if (setlist_at >= 0 && setlist_at + 1 < setlist_n) {
            sel = setlist[++setlist_at];
            Song * next = songs_get(sel);
            if (next) {
                open_select(next);
                // straight in when it has this part at this difficulty; otherwise the choice is the player's
                if (sel_diffs[result.part] & (1 << result.diff)) {
                    sel_part = result.part;
                    sel_diff = result.diff;
                    select_starting = true;
                }
            } else
                go(from_list());
            return;
        }
        bool was_gig = setlist_at >= 0 && setlist_n > 1 && !tour_on && gig.songs > 1;
        setlist_at = -1;
        go(was_gig ? S_GIGDONE : from_list());
        sel_t = now_s;
        if (tour_on)
            tour_next();
        return;
    }
    if ((pressed & BTN_SQUARE) && s && results_can_practice()) {
        ui_sound(SND_UI_SELECT);
        if (faceoff) {
            player_switch(faceoff_p[0]);
            faceoff = 0;
        }
        sel_part = result.part;
        sel_diff = result.diff;
        read_sections(s);
        for (int i = 0; i < pr_count; i++)
            if (!strcmp(pr[i].name, result.worst))
                pr_from = pr_to = pr_focus = i;
        go(pr_count ? S_PRACTICE : S_SELECT);
        return;
    }
    if ((pressed & (BTN_L | BTN_R)) && result.places_n > 1) {
        ui_sound(SND_UI_MOVE);
        results_table = !results_table;
    } else if ((pressed & (BTN_L | BTN_R | BTN_SELECT)) && hist_n >= (hist_has_this ? 2 : 1)) {
        ui_sound(SND_UI_MOVE);
        results_history = !results_history;
    }
    if ((pressed & BTN_START) && s && result_replay) {
        ui_sound(SND_UI_SELECT);
        char path[400];
        if (replay_last_path(s, result.part, result.diff, path, sizeof(path)))
            start_replay(path, S_RESULTS);
        return;
    }
    if ((pressed & BTN_TRIANGLE) && s && rogue_back)
        pressed &= ~BTN_TRIANGLE;           // (a run's song isn't played again)
    if ((pressed & BTN_TRIANGLE) && s) {
        ui_sound(SND_UI_SELECT);
        if (result.battle)
            game_battle(result.rival_level);    // a battle's retry is a battle again, at the same rival level
        if (game_start(s, result.part, result.diff)) {
            game_set_autoplay(autoplay);
            if (result_duo && (duo_armed || quad_armed))
                duo_begin();                // (two on this device: both again)
            go(S_PLAY);
        }
        return;
    }
    if (s && art_for != sel)
        load_art(s);                    // (the cover: it came up as the logo's placeholder)
    if (game_after_on()) {
        game_after_draw();              // (the stage itself, and the band on it)
        gfx_2d();
        gfx_enter(0, 1, 1, false);
        results_beside(s);
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);                   // (each style's own ground, as every other menu)
    float ubx, ubw;
    const float ubelow = touch_only ? plat_menu_band(&ubx, &ubw) : 0;
    if (ubelow > 60 && !results_table)
        results_upright(s, ubelow);
    else {
    if (ui_new()) {
        // the menus' frame round the screen (a loose panel sat apart from every other screen)
        sheet_k = game_last_stage() ? 0.84f : 1;        // (over a sharp picture the words want a ground of their own)
        stm_sheet(12, 12, SCREEN_W - 24, SCREEN_H - 56, 0);
        sheet_k = 1;
    } else
        panel(40, 30, 880, 470);
    if (result.versus) {
        char vt[80];
        snprintf(vt, sizeof(vt), "%s", result.versus == 1 ? (result_duo ? "PLAYER 1 WINS!" : "YOU WIN!") : result.versus == 3 ? "A DRAW!" : "");
        if (result.versus == 4)
            snprintf(vt, sizeof(vt), "BAND SCORE  %d", result.score + result.rival_score);
        if (result.versus == 2)
            snprintf(vt, sizeof(vt), "%s WINS", result.rival_name);
        if (mp_round && !mp_final_in && result.versus != 4)
            snprintf(vt, sizeof(vt), "WAITING FOR %.20s...", result.rival_name);    // (their last word decides it)
        font_draw_fit(TITLE_FONT, vt, SCREEN_W / 2, 44, 48, 820,
                      result.versus == 2 ? RGBA(255, 90, 70, 255) : RGBA(120, 230, 120, 255), ALIGN_CENTER);
    } else if (result.battle)
        font_draw_fit(TITLE_FONT, result.battle == 1 ? "YOU WIN!" : "RIVAL WINS", SCREEN_W / 2, 44, 48, 820,
                      result.battle == 1 ? RGBA(120, 230, 120, 255) : RGBA(255, 90, 70, 255), ALIGN_CENTER);
    else
        font_draw_shrink(TITLE_FONT, result.failed ? "SONG FAILED" : s ? s->name : "", SCREEN_W / 2, 42, 46, 0.55f, 820,
                      result.failed ? RGBA(255, 90, 70, 255) : ui_new() ? WHITE : RGBA(255, 220, 140, 255), ALIGN_CENTER);
    if (results_table) {
        draw_places(s);
        static const char * const th[] = {"btn_cross", "Continue", "btn_l", "Your run"};
        static const char * const th2[] = {"btn_cross", "Continue", "btn_triangle", "Again", "btn_l", "Your run"};
        help_bar(mp_round ? th : th2, mp_round ? 4 : 6);
        draw_toast();
        gfx_end();
        return;
    }
    if (s) {
        // failed, the big line doesn't name the song
        char who[200];
        snprintf(who, sizeof(who), AS_IS "%s  -  %s", s->name, s->artist);
        if (result.battle || result.versus) {
            // head to head: a bar each, as long as its score, the winner's lit
            int top = result.score > result.rival_score ? result.score : result.rival_score;
            if (top < 1)
                top = 1;
            const float bx = 330, bw = 420;
            for (int k = 0; k < 2; k++) {
                bool me = k == 0;
                int sc = me ? result.score : result.rival_score;
                bool won = result.versus ? result.versus >= 3 || me == (result.versus == 1) : me == (result.battle == 1);
                float y = 96 + k * 17;
                font_draw_fit(res.ui, me ? (result_duo ? "Player 1" : "You") : result.rival_name, bx - 12, y - 3, 16, 160,
                              me ? RGBA(150, 215, 255, 255) : RGBA(255, 160, 140, 255), ALIGN_RIGHT);
                gfx_rect(bx, y, bw, 12, RGBA(0, 0, 0, 170));
                gfx_rect(bx, y, bw * sc / top, 12, me ? RGBA(70, 190, 255, won ? 255 : 150)
                                                     : RGBA(235, 70, 55, won ? 255 : 150));
                snprintf(who, sizeof(who), "%d", sc);
                font_draw(res.ui, who, bx + bw + 10, y - 3, 16, WHITE, ALIGN_LEFT);
            }
            if (result.versus)
                snprintf(who, sizeof(who), "%s  -  %s      %s hit %d%% of notes", s->name, s->artist, result.rival_name,
                         result.rival_pct);
            else
                snprintf(who, sizeof(who), "%s hit %d%% of notes   attacks thrown %d, taken %d", result.rival_name,
                         result.rival_pct, result.attacks_thrown, result.attacks_taken);
            font_draw_fit(res.ui, who, SCREEN_W / 2, 464, 17, 820, RGBA(200, 195, 185, 255), ALIGN_CENTER);
        } else
            font_draw_fit(res.ui, result.failed ? who : s->artist, SCREEN_W / 2, 90, 20, 820,
                          ui_new() ? STC_INFO : RGBA(230, 230, 230, 255), ALIGN_CENTER);
    }
    draw_cover(art_for == sel ? art : NULL, 84, 150, 200);
    char t[96];
    if (result_arc)
        snprintf(t, sizeof(t), "Arcade %d-Lane%s  %s", result_arc, result_arc_solo ? " Solo Mix" : "", diff_name(result.diff));
    else
        snprintf(t, sizeof(t), "%s  %s", part_name(result.part), diff_name(result.diff));
    font_draw_fit(res.ui, t, 184, 358, 22, 200, RGBA(190, 190, 190, 255), ALIGN_CENTER);
    if (!result.failed) {
        float a = (float)((now_s - screen_t) / 1.2);
        int shown = (int)(a * result.stars + 0.999f);
        if (shown > result.stars)
            shown = result.stars;
        // a tick as each star lands
        static int ticked;
        static double ticked_for;
        if (ticked_for != screen_t) {
            ticked_for = screen_t;
            ticked = 0;
        }
        if (shown > ticked && shown < 6) {
            ticked = shown;
            sound_play(res.snd[SND_STAR], 0.35f, false);
        }
        bool h2h = result.battle || result.versus;     // the two score bars are over them: a little smaller, lower
        draw_stars(shown >= 6 || (result.stars >= 6 && a >= 1) ? 6 : shown, 460, h2h ? 148 : 136, h2h ? 46 : 56);
        if (result.rank[0] && result.part != PART_VOCALS && a >= 1) {
            // the rank lands once the stars are in
            uint32_t rc = result.rank[0] == 'S' ? RGBA(255, 214, 70, 255) : result.rank[0] == 'A' ? RGBA(120, 230, 130, 255)
                          : result.rank[0] == 'F' ? RGBA(255, 80, 60, 255) : RGBA(220, 220, 230, 255);
            font_draw_shadow(TITLE_FONT, result.rank, 395, h2h ? 132 : 112, h2h ? 58 : 72, rc, ALIGN_CENTER);
        }
    }
    ResultRow rows[6];
    const int nrows = results_rows(rows);
    // held upright: the stats big across the top, the cover and the part under them
    menu_want0 = 320;
    menu_want1 = 880;
    for (int i = 0; i < nrows; i++) {
        float y = 200 + i * 31;
        if (ui_new()) {
            // each row sliding in after the one above, as the stars land
            float a = (float)((now_s - screen_t - 0.2 - i * 0.08) / 0.3);
            a = a < 0 ? 0 : a > 1 ? 1 : a;
            float e = 1 - (1 - a) * (1 - a) * (1 - a), dx = 26 * (1 - e);
            if (a <= 0)
                continue;
            if (i & 1)
                gfx_rect(322, y - 1, 556, 30, RGBA(255, 255, 255, (int)(7 * e)));
            font_draw(res.ui, rows[i].label, 330 + dx, y, 28, fade_alpha(RGBA(220, 210, 200, 255), e), ALIGN_LEFT);
            font_draw(res.ui, rows[i].value, 870 + dx, y, 28, fade_alpha(RGBA(255, 236, 190, 255), e), ALIGN_RIGHT);
            continue;
        }
        font_draw_shadow(res.ui, rows[i].label, 330, y, 28, RGBA(220, 210, 200, 255), ALIGN_LEFT);
        font_draw_shadow(res.ui, rows[i].value, 870, y, 28, RGBA(255, 236, 190, 255), ALIGN_RIGHT);
    }
    if (result.timed && !results_history && result.part != PART_VOCALS) {
        // early, on time, late: a thin bar under the timing row
        int all = result.early + result.on_time + result.late;
        if (all) {
            const float x = 330, w = 540, y = 386;
            float e = w * result.early / all, o = w * result.on_time / all;
            gfx_rect(x, y, e, 5, RGBA(110, 170, 255, 255));
            gfx_rect(x + e, y, o, 5, RGBA(110, 220, 120, 255));
            gfx_rect(x + e + o, y, w - e - o, 5, RGBA(255, 150, 90, 255));
        }
    }
    results_foot(84, 792, 396, 330 + 540 / 2, nrows);
    if (result_best)
        font_draw_shadow(TITLE_FONT, "NEW BEST!", 870, 148, 36, RGBA(120, 220, 255, 255), ALIGN_RIGHT);
    if (result.fc || result_best || result.battle == 1) {
        // a celebration: confetti falling over the results for the first few seconds
        // (tumbling paper: each piece a thin strip turned at its own angle, flipping edge-on as it spins - its width
        // with the cosine - swaying as it falls; flat squares stretching and squashing read as broken pixels)
        static const uint32_t cols[5] = {RGBA(255, 206, 80, 255), RGBA(230, 52, 40, 255), RGBA(255, 255, 255, 255),
                                         RGBA(255, 150, 50, 255), RGBA(150, 230, 255, 255)};
        float since = (float)(now_s - screen_t);
        float fade = since > 3.5f ? (4.5f - since) : 1;
        gfx_tex(NULL);
        for (int i = 0; fade > 0 && i < 54; i++) {
            uint32_t h = (uint32_t)i * 2654435761u;
            float tau = since - (h >> 8 & 127) / 110.0f;
            if (tau < 0)
                continue;
            float x = (h >> 14 & 1023) * 0.94f + sinf(tau * 2.2f + i) * 26, y = -20 + tau * (110 + (h >> 24 & 63));
            float ang = tau * (2 + (h >> 4 & 7) * 0.5f) + i, flip = cosf(tau * (5 + (h >> 20 & 7)) + i);
            float hw = (3.5f + (i % 3)) * (0.25f + 0.75f * fabsf(flip)), hl = 7 + (i % 4);
            float c = cosf(ang), sn = sinf(ang);
            const float q[4][3] = {{x - c * hw + sn * hl, y - sn * hw - c * hl, 0}, {x + c * hw + sn * hl, y + sn * hw - c * hl, 0},
                                   {x + c * hw - sn * hl, y + sn * hw + c * hl, 0}, {x - c * hw - sn * hl, y - sn * hw + c * hl, 0}};
            const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            uint32_t col = cols[i % 5];
            if (flip < 0)       // (its back a shade darker)
                col = RGBA((col & 255) * 3 / 4, ((col >> 8) & 255) * 3 / 4, ((col >> 16) & 255) * 3 / 4, 255);
            col = fade_alpha(col, fade * 0.9f);
            const uint32_t cq[4] = {col, col, col, col};
            gfx_quad(q, uv, cq);
        }
    }
    if (result.vox_graded) {
        // two playing: the singer's share, apart from the instrument's
        char d[96];
        snprintf(d, sizeof(d), "Vocals: %d points, %d of %d phrases strong   %s: %d", result.vox_points, result.vox_good,
                 result.vox_graded, part_name(result.part), result.score - result.vox_points);
        font_draw_fit(res.ui, d, SCREEN_W / 2, 470, 20, 800, RGBA(150, 210, 255, 255), ALIGN_CENTER);
    }
    if (result_medal) {
        char d[48];
        snprintf(d, sizeof(d), "%s MEDAL!", medal_names[result_medal]);
        // stamped on once the stars are in: big, then settling
        float a = (float)((now_s - screen_t - 1.3) / 0.25);
        if (a > 0) {
            float k = a > 1 ? 1 : a, sz = 16 * (2.2f - 1.2f * k);
            draw_medal(result_medal, 70, 54, sz);
            font_draw_shadow(TITLE_FONT, d, 96, 38, 32, fade_alpha(medal_cols[result_medal], k), ALIGN_LEFT);
        }
    }
    for (int i = 0; i < result_ach_n && i < 2; i++) {
        // what this song unlocked, under the stars
        char d[96];
        if (i == 1 && result_ach_n > 2)
            snprintf(d, sizeof(d), "UNLOCKED: %s and %d more", achieve_get(result_ach[i])->name, result_ach_n - 2);
        else
            snprintf(d, sizeof(d), "UNLOCKED: %s", achieve_get(result_ach[i])->name);
        font_draw_shadow(res.ui, d, SCREEN_W - 90, 76 + i * 22, 20, RGBA(255, 210, 90, 255), ALIGN_RIGHT);
    }
    // under the cover, two lines: out of the way of the stars and the rows
    if (result_slowed) {
        char d[48];
        snprintf(d, sizeof(d), "SONG SPEED %d%%", result_slowed);
        font_draw_shadow(res.ui, d, 185, 398, 22, RGBA(255, 160, 90, 255), ALIGN_CENTER);
        font_draw_shadow(res.ui, "Not saved", 185, 424, 20, RGBA(255, 190, 140, 255), ALIGN_CENTER);
    } else if (result_faster && !result_daily) {
        char d[48];
        snprintf(d, sizeof(d), "SONG SPEED %d%%", result_faster);
        font_draw_shadow(res.ui, d, 185, 398, 22, RGBA(255, 225, 150, 255), ALIGN_CENTER);
    }
    if (result_daily) {
        char d[48];
        snprintf(d, sizeof(d), "%d day%s in a row", daily_streak(), daily_streak() == 1 ? "" : "s");
        font_draw_shadow(res.ui, "DAILY SONG DONE", 185, 398, 22, RGBA(130, 230, 130, 255), ALIGN_CENTER);
        font_draw_shadow(res.ui, d, 185, 424, 20, RGBA(170, 235, 170, 255), ALIGN_CENTER);
    }
    }
    const char * help[10] = {"btn_cross", "Continue", "btn_triangle", "Retry"};        // (five buttons at most: with eight places, practice, the replay and the history together went over its end)
    int nh = rogue_back ? 2 : 4;
    if (mp_round)
        help[1] = "Back to the lobby", nh = 2;
    else if (results_can_practice())
        help[nh++] = "btn_square", help[nh++] = "Practice it";
    if (result_replay && nh < 8 && !mp_round)
        help[nh++] = "btn_start", help[nh++] = "Replay";
    if (hist_n >= (hist_has_this ? 2 : 1))
        help[nh++] = "btn_r", help[nh++] = results_history ? "This play" : "History";
    if (window_ask) {
        window_question();
        static const char * const q[] = {"btn_cross", "Use Guitar Hero 3's", "btn_circle", "Keep mine"};
        help_bar(q, 4);
    } else
        help_bar(help, nh);
    draw_toast();
    gfx_end();
}

// ---------------------------------------------------------------------------------------------------- Stage Dive

static int tour_ids[TOUR_SET];
static bool tour_in_set;            // the cursor's in the setlist, not on the gigs
static double tour_moved;           // when the gig changed: the venue's picture comes up once it settles
static int tour_shown = -1;
static Tex * tour_stage;

static void tour_look(void)
{
    tour_setlist(tour_leg, tour_gig, cfg.last_part, tour_ids);
    tour_moved = now_s;
}

static int first_unplayed(void)
{
    for (int i = 0; i < TOUR_SET; i++)
        if (!tour_slot_stars(tour_leg, tour_gig, i) && tour_ids[i] >= 0)
            return i;
    return 0;
}

// a song went by: what it changed is said on the next screen
static void tour_played(void)
{
    bool opened = tour_leg + 1 < TOUR_LEGS && tour_leg_open(tour_leg + 1);
    tour_record(tour_leg, tour_gig, tour_slot, result.stars > 0 ? result.stars : 1);
    if (tour_leg + 1 < TOUR_LEGS && !opened && tour_leg_open(tour_leg + 1)) {
        char t[96];
        snprintf(t, sizeof(t), "On to the next leg: %s", tour_leg_name(tour_leg + 1));
        say(t);
    } else if (tour_gig_done(tour_leg, tour_gig))
        say("Gig played!");
    else if (tour_songs_done(tour_leg, tour_gig) == TOUR_ENCORE && tour_slot != TOUR_ENCORE)
        say("The crowd wants more: ENCORE!");
}

// back from a song: the next one on the setlist, or the gigs once it's all played
static void tour_next(void)
{
    tour_look();
    tour_moved = -10;
    if (tour_gig_done(tour_leg, tour_gig))
        tour_in_set = false;
    else
        tour_slot = first_unplayed();
}

#define TOUR_FACE (ui_new() ? res.display : res.ui)       // (its rows as the song list's)
static void tour_screen(void)
{
    bool leg_open = tour_leg_open(tour_leg);
    bool encore_open = true;
    for (int i = 0; i < TOUR_ENCORE; i++)
        encore_open &= tour_slot_stars(tour_leg, tour_gig, i) > 0;
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        if (tour_in_set)
            tour_in_set = false;
        else {
            tour_on = false;
            game_force_venue(NULL);
            go(S_MAIN);
            return;
        }
    }
    int dir = repeat & BTN_UP ? -1 : repeat & BTN_DOWN ? 1 : 0;
    if (dir && tour_in_set) {
        tour_slot = (tour_slot + dir + TOUR_SET) % TOUR_SET;
        ui_sound(SND_UI_MOVE);
    } else if (dir) {
        tour_gig = (tour_gig + dir + TOUR_GIGS) % TOUR_GIGS;
        tour_look();
        ui_sound(SND_UI_MOVE);
    }
    int leg_dir = pressed & BTN_L ? -1 : pressed & BTN_R ? 1 : 0;
    if (leg_dir && !tour_in_set && tour_leg + leg_dir >= 0 && tour_leg + leg_dir < TOUR_LEGS) {
        tour_leg += leg_dir;
        tour_gig = 0;
        tour_look();
        ui_sound(SND_UI_MOVE);
        leg_open = tour_leg_open(tour_leg);
    }
    if (pressed & BTN_CROSS) {
        if (!leg_open)
            ui_sound(SND_UI_BACK);
        else if (!tour_in_set) {
            ui_sound(SND_UI_SELECT);
            tour_in_set = true;
            tour_slot = first_unplayed();
        } else if (tour_ids[tour_slot] >= 0 && (tour_slot != TOUR_ENCORE || encore_open)) {
            ui_sound(SND_UI_SELECT);
            sel = tour_ids[tour_slot];
            view_stale = true;
            game_force_venue(tour_zone(tour_leg, tour_gig));
            load_art(songs_get(sel));
            open_select(songs_get(sel));
            return;
        } else
            ui_sound(SND_UI_BACK);
    }
    // the venue, once the cursor stops on it (the same pictures the gig will play on)
    int here = tour_leg * TOUR_GIGS + tour_gig;
    if (tour_shown != here && now_s - tour_moved > 0.15) {
        Tex * lights;
        tour_stage = NULL;
        if (leg_open)
            res_venue(tour_zone(tour_leg, tour_gig), &tour_stage, &lights);
        tour_shown = here;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    if (tour_stage && tour_shown == here)
        gfx_sprite(&(Sprite){tour_stage, 0, 0, 1, 1, tour_stage->w, tour_stage->h}, 0, 0, SCREEN_W, SCREEN_H,
                   RGBA(140, 140, 140, 255));
    else
        menu_back(RGBA(120, 120, 120, 255));
    banner("TOUR");
    char t[120];
    snprintf(t, sizeof(t), "%d", tour_stars());
    font_draw_shadow(TITLE_FONT, t, 886, ui_new() ? 11 : 14, ui_new() ? 38 : 44, RGBA(255, 236, 190, 255), ALIGN_RIGHT);
    gfx_sprite(atlas_get(res.hud, "hud_star_on"), 892, 14, 42, 42, WHITE);
    font_draw_shadow(res.ui, tour_rank(), 932, ui_new() ? 52 : 60, ui_new() ? 18 : 24, RGBA(230, 225, 215, 255), ALIGN_RIGHT);      // (over the header's line, not across it)
    // the leg and its gigs
    panel(20, 92, 396, 404);
    snprintf(t, sizeof(t), "%s  %d of %d", tour_leg_name(tour_leg), tour_leg + 1, TOUR_LEGS);
    font_draw_fit(TITLE_FONT, t, 218, 112, 32, 340, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    for (int g = 0; g < TOUR_GIGS; g++) {
        float y = 158 + g * 54;
        bool on = g == tour_gig;
        if (!tour_in_set)
            tap_item(30, y - 6, 376, 50, g - tour_gig);
        if (on)
            select_bar(30, y - 6, 376, 50, tour_in_set ? RGBA(150, 150, 150, 255) : WHITE);
        const char * title = res_venue_title(tour_zone(tour_leg, g));
        font_draw_fit(TOUR_FACE, leg_open ? title : "???", 56, y + 2, 28, 250,
                      on ? RGBA(255, 230, 150, 255) : leg_open ? RGBA(205, 200, 195, 255) : RGBA(100, 95, 90, 255),
                      ALIGN_LEFT);
        int have = tour_gig_stars(tour_leg, g);
        if (leg_open && tour_songs_done(tour_leg, g)) {
            snprintf(t, sizeof(t), "%d", have);
            font_draw_shadow(res.ui, t, 362, y + 3, 26, RGBA(255, 236, 190, 255), ALIGN_RIGHT);
            gfx_sprite(atlas_get(res.hud, tour_gig_done(tour_leg, g) ? "hud_star_gold" : "hud_star_on"), 364, y + 2, 26,
                       26, WHITE);
        }
    }
    // the setlist
    panel(432, 92, 508, 404);
    if (leg_open) {
        font_draw_fit(TITLE_FONT, res_venue_title(tour_zone(tour_leg, tour_gig)), 686, 112, 34, 450,
                      RGBA(255, 220, 140, 255), ALIGN_CENTER);
        for (int i = 0; i < TOUR_SET; i++) {
            float y = 162 + i * 78;
            bool on = tour_in_set && i == tour_slot, locked = i == TOUR_ENCORE && !encore_open;
            if (tour_in_set)
                tap_item(444, y - 8, 484, 74, i - tour_slot);
            if (on)
                select_bar(444, y - 8, 484, 74, WHITE);
            const Song * s = tour_ids[i] >= 0 ? songs_get(tour_ids[i]) : NULL;
            uint32_t c = locked ? RGBA(120, 115, 110, 255) : on ? RGBA(255, 230, 150, 255) : RGBA(225, 220, 212, 255);
            if (i == TOUR_ENCORE)
                font_draw(res.ui, tour_gig == TOUR_GIGS - 1 ? "BOSS BATTLE" : "ENCORE", 900, y - 2, 18,
                          tour_gig == TOUR_GIGS - 1 ? RGBA(255, 120, 90, 255) : RGBA(255, 200, 120, 255), ALIGN_RIGHT);
            font_draw_fit(TOUR_FACE, locked ? "???" : s ? s->name : "(no longer in the library)", 466, y, 28, 330, c,
                          ALIGN_LEFT);
            if (s && !locked)
                font_draw_fit(res.ui, s->artist, 466, y + 30, 20, 330, on ? RGBA(255, 240, 215, 255) : RGBA(175, 170, 165, 255),
                              ALIGN_LEFT);
            int st = tour_slot_stars(tour_leg, tour_gig, i);
            if (st)
                draw_stars(st, 800, y + 28, 22);
        }
    } else {
        snprintf(t, sizeof(t), "Play %d gigs of %s", TOUR_TO_OPEN, tour_leg_name(tour_leg - 1));
        font_draw_fit(res.ui, t, 686, 260, 28, 450, RGBA(220, 215, 205, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, "to open this leg of the tour", 686, 298, 24, 450, RGBA(190, 185, 180, 255), ALIGN_CENTER);
    }
    static const char * help[] = {"btn_cross", "Pick", "btn_circle", "Back", "btn_l", "Leg"};
    help_bar(help, 6);
    gfx_end();
}

#include "rogue.inc"

// ------------------------------------------------------------------------------------------------------- options

// the graphics presets: 0 Full, 1 Balanced, 2 Battery; 3 when the settings match none of them
static int graphics_preset(void)
{
    const bool slow = cfg.frame_rate == 30, wide = cfg.still_camera || cfg.stage_only;
    if (!slow && !wide && !cfg.light_fx && cfg.fire == 0)
        return 0;
    if (!slow && !wide && cfg.light_fx && cfg.fire == 1)
        return 1;
    if (slow && wide && cfg.light_fx && cfg.fire == 1)
        return 2;
    return 3;
}

static void set_graphics_preset(int p)
{
    cfg.frame_rate = p == 2 ? 30 : 60;
    cfg.still_camera = cfg.stage_only = p == 2;
    cfg.light_fx = p != 0;
    cfg.fire = p == 0 ? 0 : 1;
}

enum { O_SPEED, O_HIGHWAY, O_VENUE, O_BAND, O_SING, O_SINGDIFF, O_OFFSET, O_LAYOUT, O_DRUMKEYS, O_DRUMHITS, O_TILT, O_NOFAIL, O_LEFTY, O_MUSIC, O_SFX, O_CROWD, O_FPS,
       O_CAMERA, O_HWALPHA, O_VLIGHT, O_FLASH, O_POPUPS, O_TIMING, O_LIVE, O_VANISH, O_MISSSND, O_REAR, O_BEND, O_COUNTDOWN,
       O_RESET, O_FIVEPADS, O_DOUBLEKICK, O_EASYSUS, O_COUNTIN, O_SCREENS, O_PROGRESS, O_CUPS, O_DRIVE, O_AUTOREPRESS, O_FLATNOTES, O_NOTESIZE, O_WOBBLE, O_FIRE, O_CROWDHANDS, O_VIGNETTE, O_LYRICS, O_MENUMUSIC, O_SINGSP, O_SHRINKCHECK, O_GHOST, O_RIVAL, O_WINDOW, O_LIGHTFX, O_SONGSPEED,
       O_FRAMERATE, O_STILLCAM, O_PRESET,
       O_BACKDROP, O_RATINGS, O_HWLEN, O_SUDDEN, O_HARDROCK, O_TAPS, O_ARCADE, O_UISTYLE, O_HUDSTYLE, O_ENGINE, O_PICK0, O_PICK1, O_PICK2, O_PICK3, O_KEEPSING, O_VOICESTYLE, O_TOUCHFRETS, O_STRUM, O_VOFFSET, O_CALA, O_CALV, O_HITWIN, O_HAPTICS, O_PHONEFULL, O_CONTROLLERS, O_SHRINKNEW, O_HWLAT, O_KEYMAP, O_DISC, O_FPS_CAP, O_VSYNC, O_RSCALE, O_LANG, O_SETUP, O_UPDATES, O_FULL, O_SMOOTH, O_MIC, O_RESCAN, O_PICTURE, O_SPAM, O_OWN, O_SPREFILL, O_COUNT };

// the options by subject, L and R between them
enum { OPT_TABS = 12, OPT_TAB_MAX = 24 };
static const char * opt_tab_names[OPT_TABS] = {"GENERAL", "GAMEPLAY", "MODIFIERS", "CALIBRATION", "CONTROLS", "HUD & MENUS", "HIGHWAY", "STAGE", "GRAPHICS", "SOUND", "SINGING", "LIBRARY"};
static const int opt_tabs[OPT_TABS][OPT_TAB_MAX + 1] = {
    {O_LANG, O_SETUP, O_UPDATES, O_RESET, -1},
    {O_SPEED, O_WINDOW, O_SPAM, O_SPREFILL, O_ENGINE, O_ARCADE, O_EASYSUS, O_AUTOREPRESS, O_COUNTIN, O_COUNTDOWN, O_GHOST, O_RIVAL, -1},
    {O_SONGSPEED, O_NOFAIL, O_TAPS, O_HARDROCK, O_SUDDEN, O_VANISH, -1},          // (GET READY's, in its order)
    {O_CALA, O_CALV, O_OWN, O_OFFSET, O_VOFFSET, O_HWLAT, -1},
    {O_CONTROLLERS, O_KEYMAP, O_STRUM, O_TOUCHFRETS, O_LAYOUT, O_HAPTICS, O_LEFTY, O_TILT, O_REAR, O_DRUMKEYS, O_FIVEPADS, O_DOUBLEKICK, -1},
    {O_HUDSTYLE, O_UISTYLE, O_LYRICS, O_POPUPS, O_RATINGS, O_TIMING, O_HITWIN, O_LIVE, O_PROGRESS, O_FPS, -1},
    {O_HIGHWAY, O_HWALPHA, O_HWLEN, O_CAMERA, O_FLATNOTES, O_NOTESIZE, O_CUPS, O_WOBBLE, O_FIRE, -1},
    // (one row each for the camera and the band: there were two, that asked for the same thing or only meant something together)
    {O_VENUE, O_BACKDROP, O_VLIGHT, O_STILLCAM, O_BAND, O_PICK0, O_PICK1, O_PICK2, O_PICK3, O_CROWDHANDS, O_SCREENS, O_FLASH, O_VIGNETTE, -1},
    // (and for the frame rate: where the device has one of its own to follow it's O_FPS_CAP, else O_FRAMERATE. Both were shown, "Frame rate 60 fps" over
    // "Frame cap 240 fps")
    {O_PRESET, O_PICTURE, O_FULL, O_FRAMERATE, O_FPS_CAP, O_VSYNC, O_RSCALE, O_SMOOTH, O_LIGHTFX, O_PHONEFULL, -1},
    {O_MUSIC, O_SFX, O_CROWD, O_MENUMUSIC, O_DRUMHITS, O_MISSSND, O_BEND, -1},
    {O_SING, O_SINGDIFF, O_SINGSP, O_MIC, O_VOICESTYLE, O_KEEPSING, -1},
    {O_DRIVE, O_RESCAN, O_DISC, O_SHRINKNEW, O_SHRINKCHECK, -1}
};
static int opt_tab, opt_top;
// the tabs as shown: on a phone without the Vita's buttons, tilt, the rear pad and the button layouts aren't there
static int opt_list[OPT_TABS][OPT_TAB_MAX + 1];

static void opt_list_make(bool phone)
{
    for (int t = 0; t < OPT_TABS; t++) {
        int k = 0;
        for (int i = 0; opt_tabs[t][i] >= 0; i++) {
            int o = opt_tabs[t][i];
            if (phone && (o == O_TILT || o == O_REAR || o == O_LAYOUT || o == O_DRUMKEYS))
                continue;
            if (!phone && !game_pc_keys && o == O_TOUCHFRETS)
                continue;               // the touch layout is a phone's (a PC's keyboard has one of its own)
            if (!phone && o == O_HAPTICS)
                continue;               // a phone's vibration: a Vita and a PC have none to give
#ifdef GHV_PS5
            if (o == O_TILT) {
                opt_list[t][k++] = o;   // (its pad can be tilted, and shaken)
                continue;
            }
#endif
            if (game_pc_keys && (o == O_TILT || o == O_REAR || o == O_LAYOUT || o == O_DRUMKEYS))
                continue;               // a PC has no tilt, no rear pad, no Vita buttons to lay out
            if (o == O_KEYMAP && !game_pc_keys)
                continue;               // only a PC plays on its keyboard
            if ((o == O_PHONEFULL && plat_phone_full(-1) < 0) || (o == O_FULL && plat_full_screen(-1) < 0) || (o == O_SMOOTH && plat_smooth(-1) < 0) || (o == O_MIC && plat_mics(0, NULL, 0) < 2) || (o == O_PICTURE && plat_screen_mode(-1, NULL, 0) < 0) || (o == O_DRIVE && !songs_drive()))
                continue;               // (a PC's window; one microphone's no choice; and a PS5's picture)
#ifdef GHV_PS5
            if (o == O_KEYMAP || o == O_TOUCHFRETS || o == O_FULL || o == O_VSYNC || o == O_FPS_CAP || o == O_FRAMERATE)
                continue;               // (no keyboard, no window, and the screen paces it: Picture says how many a second)
#endif
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
            if (o == O_UPDATES)
                continue;               // (a phone's app sees to its own, a page is always the newest)
#endif
#if defined(__vita__) || defined(__ANDROID__) || defined(__EMSCRIPTEN__) || defined(GHV_GLES)
            if (o == O_VSYNC)
                continue;               // (a PC's: a screen quicker than theirs; nothing waits for the screen but there)
#endif
#if defined(__vita__) || defined(__EMSCRIPTEN__)
            if (o == O_FPS_CAP)
                continue;               // (60 of them, or every other one)
#else
            if (o == O_FRAMERATE)
                continue;
#endif

            opt_list[t][k++] = o;
        }
        opt_list[t][k] = -1;
    }
}
static bool opt_reset_armed;
// the shrink check: a song a frame, so the menu keeps moving. X then shrinks what the check found, on a worker
// thread; each song waits for a song being played to end before its files are swapped. The menus' tune is a preview
// whose decode would eat the worker's cores, so it rests while this runs
static int shrink_next = -1, shrink_left, shrink_seen;
static volatile int shrink_done_n, shrink_all_n;
static char shrink_cur[96];

static void shrink_check_step(void)
{
    if (shrink_running)
        return;
    if (shrink_next < 0 || shrink_next >= songs_count()) {
        shrink_next = -1;
        return;
    }
    const Song * so = songs_get(shrink_next++);
    shrink_seen++;
    if (!shrink_done(so->folder)) {
        shrink_left++;
        plat_log("not shrunk: %s", so->folder);
    }
}

static int shrink_worker(void * arg)
{
    (void)arg;
    int total = 0;
    for (int i = 0; i < songs_count(); i++)
        if (!shrink_done(songs_get(i)->folder))
            total++;
    shrink_all_n = total;
    for (int i = 0; i < songs_count() && shrink_running; i++) {
        const Song * so = songs_get(i);
        if (shrink_done(so->folder))
            continue;
        snprintf(shrink_cur, sizeof(shrink_cur), "%s", so->name);
        shrink_song(so->folder);
        shrink_done_n++;
    }
    plat_log("shrink: %d of %d songs shrunk", shrink_done_n, shrink_all_n);
    shrink_cur[0] = 0;
    shrink_running = false;
    shrink_next = shrink_left = shrink_seen = 0;    // the walk counts them again from the top
    return 0;
}

// The space the downloads' audio takes, got back while the game's left alone: after half a minute with no button or
// finger in a menu (no song, no download), each song not yet in Opus is shrunk, a song at a time, sleeping the moment
// anything's pressed. The songs' folders are copied first: the list can change under the worker meanwhile
static char (*idle_list)[400];
static int idle_n;
static double idle_next_try;

static int idle_shrink_worker(void * arg)
{
    (void)arg;
    shrink_idle_job(true);
    int done = 0;
    for (int i = 0; i < idle_n && shrink_running; i++) {
        if (shrink_done(idle_list[i]))
            continue;
        const char * base = strrchr(idle_list[i], '/');
        snprintf(shrink_cur, sizeof(shrink_cur), "%s", base ? base + 1 : idle_list[i]);
        shrink_song(idle_list[i]);
        shrink_done_n++;
        done++;
    }
    shrink_idle_job(false);
    if (done)
        plat_log("shrink: %d songs shrunk while the game was left alone", done);
    free(idle_list);
    idle_list = NULL;
    shrink_cur[0] = 0;
    shrink_running = false;
    return 0;
}

static void idle_shrink(bool idle)
{
    shrink_hold(!idle);
    if (!idle || shrink_running || now_s < idle_next_try || !songs_count())
        return;
    idle_next_try = now_s + 600;            // walked again in ten minutes (what's downloaded meanwhile)
    idle_n = songs_count();
    idle_list = malloc((size_t)idle_n * sizeof(*idle_list));
    if (!idle_list)
        return;
    for (int i = 0; i < idle_n; i++)
        snprintf(idle_list[i], sizeof(idle_list[i]), "%s", songs_get(i)->folder);
    shrink_done_n = 0;
    shrink_all_n = 0;
    shrink_running = true;
    plat_thread("shrink_idle", idle_shrink_worker, NULL, PLAT_BACKGROUND);
}

// singing everywhere: the Vita's and a phone's microphone, a computer's, the browser's (every version the same)
#define MIC_OPTIONS 1
static bool opt_visible(int o)
{
#ifdef __EMSCRIPTEN__
    if (o == O_DISC)
        return false;           // (a browser can't read an 8 GB file it wasn't handed)
#endif
    return MIC_OPTIONS || (o != O_SING && o != O_SINGDIFF && o != O_SINGSP);
}

static int opt_tab_items(int * out)
{
    int n = 0;
    for (int i = 0; opt_list[opt_tab][i] >= 0; i++)
        if (opt_visible(opt_list[opt_tab][i]))
            out[n++] = opt_list[opt_tab][i];
    return n;
}

static void option_text(int i, char * name, char * value, size_t n)
{
    switch (i) {
    case O_SPEED: strcpy(name, "Note speed"); if (cfg.speed > 10) strcpy(value, "Guitar Hero 3"); else snprintf(value, n, "%d", cfg.speed); break;
    case O_HIGHWAY: {
        strcpy(name, "Highway");
        if (!strcmp(cfg.highway, "own")) {
            snprintf(value, n, "The guitarist's own");
            break;
        }
        // gh3_judy reads Judy, GH3
        char pretty[32];
        const char * h = cfg.highway, * u = strchr(h, '_');
        snprintf(pretty, sizeof(pretty), "%s", u ? u + 1 : h);
        pretty[0] = (char)toupper((unsigned char)pretty[0]);
        if (u)
            snprintf(value, n, "%s, %.*s", pretty, (int)(u - h), h);
        else
            snprintf(value, n, "%s", pretty);
        if (u)
            for (char * v = value + strlen(pretty) + 2; *v; v++)
                *v = (char)toupper((unsigned char)*v);
        break;
    }
    case O_VENUE:
        strcpy(name, "Venue");
        snprintf(value, n, "%s", strcmp(cfg.venue, "song") == 0 || (strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic") && !res_venue_there(cfg.venue)) ? "A different one each song"
                                 : strcmp(cfg.venue, "random") == 0 ? "Random"
                                 : strcmp(cfg.venue, "classic") == 0 ? "None (plain stage)"
                                 : res_venue_title(cfg.venue));
        break;
    case O_BAND: strcpy(name, "Band on stage"); snprintf(value, n, "%s", cfg.no_band ? "Off" : cfg.band_pictures ? "Cardboard" : "On"); break;
    case O_PICK0: case O_PICK1: case O_PICK2: case O_PICK3: {
        static const char * roles[4] = {"Drummer", "Singer", "Guitarist", "Bassist"};
        int r = i - O_PICK0;
        strcpy(name, roles[r]);
        const char * p = cfg.band_pick[r], * u = strchr(p, '_');
        if (!p[0])
            snprintf(value, n, "A different one each song");
        else if (!strcmp(p, "custom"))
            snprintf(value, n, "%s", cfg.rocker_name[r]);
        else if (res_band_title(p))
            snprintf(value, n, "%s", res_band_title(p));
        else
            snprintf(value, n, "%s %s", roles[r], u ? u + 1 : "1");
        break;
    }
    case O_SING: strcpy(name, "Sing along"); snprintf(value, n, "%s", cfg.sing_along ? "On" : "Off"); break;
    case O_SINGDIFF:
        strcpy(name, "Sing along difficulty");
        snprintf(value, n, "%s", diff_name(cfg.sing_diff));
        break;
    case O_SINGSP: strcpy(name, "Singing starts Star Power"); snprintf(value, n, "%s", cfg.sing_sp ? "On" : "Off"); break;
    case O_OFFSET: strcpy(name, "Audio offset"); snprintf(value, n, "%+d ms", cfg.offset_ms); break;
    case O_VOFFSET:
        strcpy(name, "Video offset");
        if (!cfg.video_ms && plat_picture_lag_ms())
            snprintf(value, n, "Auto (%d ms)", plat_picture_lag_ms());
        else
            snprintf(value, n, "%+d ms", cfg.video_ms);
        break;
    case O_CALA: strcpy(name, "Calibrate audio"); snprintf(value, n, "%s", bt_press("")); break;
    case O_CALV: strcpy(name, "Calibrate video"); snprintf(value, n, "%s", bt_press("")); break;
    case O_CONTROLLERS: {
        int c = plat_ctrl_count(), b = 0;
        for (int i = 0; i < c; i++)
            b += plat_ctrl_bound(i);
        strcpy(name, "Controllers and guitars");
        snprintf(value, n, "%d connected, %d set up", c, b);
        break;
    }
    case O_KEYMAP: {
        char k[32];
        snprintf(k, sizeof(k), "Press %s", keymap_key_name(KM_CROSS));   // PC's confirm is Z; X is Back
        strcpy(name, "Keyboard keys");
        snprintf(value, n, "%s to change", k);
        break;
    }
    case O_OWN:
        strcpy(name, "Learns your timing");
        if (!cfg.own_on)
            strcpy(value, "Off");
        else if (!cfg.own_ms)
            strcpy(value, "On");
        else
            snprintf(value, n, cfg.own_ms < 0 ? "On (%d ms early)" : "On (%d ms late)", abs(cfg.own_ms));
        break;
    case O_HWLAT: {
        bool est = false;
        int hw = plat_audio_latency_ms(&est);
        strcpy(name, "Add the speakers' own delay");
        if (hw < 0)
            snprintf(value, n, "%s (unknown)", cfg.hw_latency ? "On" : "Off");
        else
            snprintf(value, n, "%s (%s%d ms)", cfg.hw_latency ? "On" : "Off", est ? "~" : "", hw);
        break;
    }
    case O_DRIVE: {
        static long long room = -1;
        static double asked = -1e9;
        static bool of;
        if (now_s - asked > 3 || of != cfg.songs_here)
            asked = now_s, of = cfg.songs_here, room = plat_free_bytes();
        strcpy(name, "New songs go on");
        snprintf(value, n, cfg.songs_here ? "The console (%d GB free)" : "The external drive (%d GB free)", room < 0 ? 0 : (int)(room >> 30));
        break;
    }
    case O_SHRINKNEW:
        strcpy(name, "Shrink new downloads");
        snprintf(value, n, "%s", cfg.shrink_new ? "On (saves space, slow)" : "Off (they play at once)");
        break;
    case O_HAPTICS:
        strcpy(name, "Vibration");
        snprintf(value, n, "%s", cfg.haptics == 2 ? "Strong" : cfg.haptics ? "Light" : "Off");
        break;
    case O_LAYOUT: strcpy(name, "Buttons"); snprintf(value, n, "%s", cfg.layout ? "Layout B" : "Layout A"); break;
    case O_TILT: strcpy(name, "Tilt for Star Power"); snprintf(value, n, "%s", cfg.tilt ? "On" : "Off"); break;
    case O_VOICESTYLE: strcpy(name, "My singing in replays"); snprintf(value, n, "%s", voicefx_name(cfg.voice_style)); break;
    case O_KEEPSING: strcpy(name, "Keep my singing in replays"); snprintf(value, n, "%s", cfg.keep_singing ? "On" : "Off"); break;
    case O_NOFAIL: strcpy(name, "No fail"); snprintf(value, n, "%s", cfg.nofail ? "On" : "Off"); break;
    case O_DRUMKEYS: strcpy(name, "Drum buttons"); snprintf(value, n, "%s", cfg.drum_layout == 1 ? "Shoulders" : cfg.drum_layout == 2 ? "Guitar" : "Thumbs"); break;
    case O_DRUMHITS: strcpy(name, "Drum pad sounds"); snprintf(value, n, "%s", cfg.drum_hits ? "Every hit" : "Freestyle only"); break;
    case O_LEFTY: strcpy(name, "Lefty flip"); snprintf(value, n, "%s", cfg.lefty ? "On" : "Off"); break;
    case O_MUSIC: strcpy(name, "Music volume"); snprintf(value, n, "%d", cfg.music_vol); break;
    case O_SFX: strcpy(name, "Effects volume"); snprintf(value, n, "%d", cfg.sfx_vol); break;
    case O_CROWD: strcpy(name, "Crowd volume"); snprintf(value, n, "%d", cfg.crowd_vol); break;
    case O_FPS:
        strcpy(name, "Show frame rate");
        snprintf(value, n, "%s", cfg.show_fps <= 0 ? "Off" : cfg.show_fps == 1 ? "On" : "On, with ms");
        break;
    case O_FPS_CAP:
        strcpy(name, "Frame rate");
        if (cfg.frame_rate == 30)
            strcpy(value, "30 fps");
        else if (cfg.fps_cap > 0)
            snprintf(value, n, "%d fps", cfg.fps_cap);
        else if (cfg.vsync && plat_frame_goal() > 0)
            snprintf(value, n, "The screen's (%d)", plat_frame_goal());
        else
            snprintf(value, n, "%s", cfg.vsync ? "The screen's" : "No limit");
        break;
    case O_VSYNC: strcpy(name, "V-Sync"); snprintf(value, n, "%s", cfg.vsync ? "On" : "Off"); break;
    case O_PHONEFULL:
        strcpy(name, "Phone graphics");
        snprintf(value, n, "%s", plat_phone_full(-1) == 1 ? "Full" : "Light");
        break;
    case O_RSCALE:
        strcpy(name, "Resolution");
        snprintf(value, n, "%s", cfg.render_scale >= 100 ? "Full" : cfg.render_scale >= 75 ? "3/4" : "Half");
        break;
    case O_CAMERA: {
        static const char * views[5] = {"Guitar Hero 3", "Close", "High", "Classic (old)", "World Tour"};
        strcpy(name, "Highway camera");
        snprintf(value, n, "%s", views[cfg.camera]);
        break;
    }
    case O_HWALPHA: strcpy(name, "Highway opacity"); snprintf(value, n, "%d%%", cfg.highway_alpha * 10); break;
    case O_VLIGHT: strcpy(name, "Venue brightness"); snprintf(value, n, "%d%%", cfg.venue_light * 10); break;
    case O_FLASH: {
        static const char * how[3] = {"Full", "Soft", "None"};
        strcpy(name, "Screen flashes");
        snprintf(value, n, "%s", how[cfg.flashes]);
        break;
    }
    case O_POPUPS: strcpy(name, "Popups"); snprintf(value, n, "%s", cfg.no_popups ? "Off" : "On"); break;
    case O_TIMING: strcpy(name, "Timing bar"); snprintf(value, n, "%s", cfg.timing_bar ? "On" : "Off"); break;
    case O_HITWIN: strcpy(name, "Show hit windows"); snprintf(value, n, "%s", cfg.hit_windows ? "On" : "Off"); break;
    case O_LIVE: strcpy(name, "Live accuracy"); snprintf(value, n, "%s", cfg.live_stats ? "On" : "Off"); break;
    case O_LIGHTFX: strcpy(name, "Effects"); snprintf(value, n, "%s", cfg.light_fx ? "Fewer" : "All"); break;
    case O_FRAMERATE: strcpy(name, "Frame rate"); snprintf(value, n, "%d fps", cfg.frame_rate == 30 ? 30 : 60); break;
    case O_STILLCAM: strcpy(name, "Camera"); snprintf(value, n, "%s", cfg.still_camera || cfg.stage_only ? "Whole stage" : cfg.cut_style ? "Like World Tour" : "Like Guitar Hero 3"); break;
    case O_BACKDROP: {
        static const char * const bn[3] = {"Venue and band", "Song's cover art", "Dark"};
        strcpy(name, "Song background");
        snprintf(value, n, "%s", bn[cfg.backdrop % 3]);
        break;
    }
    case O_RATINGS: {
        static const char * const rn[3] = {"Off", "On", "On, with ms"};
        strcpy(name, "Hit ratings");
        snprintf(value, n, "%s", rn[cfg.hit_ratings % 3]);
        break;
    }
    case O_HWLEN: {
        static const char * const ln[3] = {"Short", "Normal", "Long"};
        strcpy(name, "Highway length");
        snprintf(value, n, "%s", ln[cfg.hw_length % 3]);
        break;
    }
    case O_SUDDEN: strcpy(name, "Sudden death"); snprintf(value, n, "%s", cfg.sudden_death ? "On" : "Off"); break;
    case O_HARDROCK: strcpy(name, "Hard rock meter"); snprintf(value, n, "%s", cfg.hard_rock ? "On" : "Off"); break;
    case O_TAPS: strcpy(name, "Tap notes"); snprintf(value, n, "%s", cfg.taps == 2 ? "All taps" : cfg.taps == 1 ? "HOPOs to taps" : "Off"); break;
    case O_UISTYLE: strcpy(name, "Menu style"); snprintf(value, n, "%s", cfg.ui_style == 2 ? "New" : "Classic"); break;
    case O_HUDSTYLE: strcpy(name, "HUD style"); snprintf(value, n, "%s", cfg.hud_style ? "Stage Tour" : "Guitar Hero"); break;
    case O_ARCADE: strcpy(name, "Arcade lanes"); snprintf(value, n, "%s", cfg.arcade == 2 ? "5-Lane" : "4-Lane"); break;
    case O_ENGINE: strcpy(name, "Fret presses"); snprintf(value, n, "%s", cfg.engine ? "One a note (Flash)" : "Guitar Hero"); break;
    case O_PRESET: {
        static const char * const pn[] = {"Full", "Balanced", "Battery", "Custom"};
        strcpy(name, "Graphics preset");
        snprintf(value, n, "%s", pn[graphics_preset()]);
        break;
    }
    case O_SONGSPEED:
        strcpy(name, "Song speed");
        snprintf(value, n, cfg.song_speed < 100 ? "%d%%  (not saved)" : "%d%%", cfg.song_speed);
        break;
    case O_WINDOW: {
        static const char * const wn[6] = {"Normal", "Strict", "Lenient", "Pro", "Guitar Hero 3", "GH3 Precision (half)"};
        strcpy(name, "Timing window");
        snprintf(value, n, "%s", wn[cfg.hit_window % 6]);
        break;
    }
    case O_RIVAL: {
        static const char * const lv[4] = {"Easy", "Normal", "Hard", "Brutal"};
        strcpy(name, "Battle rival");
        snprintf(value, n, "%s", lv[cfg.rival & 3]);
        break;
    }
    case O_GHOST: strcpy(name, "Race your best"); snprintf(value, n, "%s", cfg.no_ghost ? "Off" : "On"); break;
    case O_VANISH: strcpy(name, "Vanishing notes"); snprintf(value, n, "%s", cfg.vanish ? "On" : "Off"); break;
    case O_MISSSND: strcpy(name, "Wrong note sounds"); snprintf(value, n, "%s", cfg.no_miss_sound ? "Off" : "On"); break;
    case O_REAR: strcpy(name, "Rear pad whammy"); snprintf(value, n, "%s", cfg.no_rear_whammy ? "Off" : "On"); break;
    case O_BEND: strcpy(name, "Whammy bends the sound"); snprintf(value, n, "%s", cfg.no_bend ? "Off" : "On"); break;
    case O_COUNTDOWN: strcpy(name, "Countdown on resume"); snprintf(value, n, "%s", cfg.no_countdown ? "Off" : "On"); break;
    case O_STRUM:
        strcpy(name, "Strum");
        snprintf(value, n, "%s", !cfg.strum ? "Off (a fret plays)" : touch_only ? "On (tap above the pads)"
                 : game_pc_keys ? "On (arrows or Space)" : "On (Down or Cross)");
        break;
    case O_TOUCHFRETS:
        if (game_pc_keys) {
            // a PC's keyboard: the keys now bound to the frets (which can all be changed under Keyboard keys)
            strcpy(name, "Keyboard frets");
            if (cfg.strum)
                snprintf(value, n, "%s %s %s %s %s (strum on)", keymap_key_name(KM_GREEN), keymap_key_name(KM_RED),
                         keymap_key_name(KM_YELLOW), keymap_key_name(KM_BLUE), keymap_key_name(KM_ORANGE));
            else if (cfg.touch_frets == 1)
                snprintf(value, n, "%s %s / %s %s %s", keymap_key_name(KM_GREEN), keymap_key_name(KM_RED),
                         keymap_key_name(KM_YELLOW2), keymap_key_name(KM_BLUE2), keymap_key_name(KM_ORANGE2));
            else
                snprintf(value, n, "%s %s %s %s %s", keymap_key_name(KM_GREEN), keymap_key_name(KM_RED),
                         keymap_key_name(KM_YELLOW), keymap_key_name(KM_BLUE), keymap_key_name(KM_ORANGE));
            break;
        }
        strcpy(name, "Touch frets");
        snprintf(value, n, "%s", cfg.touch_frets == 1 ? "Two hands (A S / J K L)" : "One hand (A S D F G)");
        break;
    case O_FIVEPADS: strcpy(name, "Drum pads"); snprintf(value, n, "%s", cfg.five_pads ? "Five, as Stage Dive" : "As charted"); break;
    case O_SCREENS: strcpy(name, "Cover art screens"); snprintf(value, n, "%s", cfg.stage_screens ? "On" : "Off"); break;
    case O_SPREFILL:        // (the other windows always fill it)
        strcpy(name, "Star Power while it's on");
        snprintf(value, n, "%s", cfg.hit_window < 4 || cfg.sp_refill ? "Fills up" : "Doesn't fill");
        break;
    case O_SPAM:            // (only Guitar Hero 3's windows have the rule; a finger on glass never does)
        strcpy(name, "Fast repeated notes");
        snprintf(value, n, "%s", cfg.hit_window < 4 || cfg.spam_help ? "Keep hitting" : "Every note counts");
        break;
    case O_AUTOREPRESS: strcpy(name, "Held frets play again"); snprintf(value, n, "%s", cfg.auto_repress ? "On" : "Off"); break;
    case O_FLATNOTES: strcpy(name, "Note angle"); snprintf(value, n, "%s", cfg.flat_notes ? "On the neck" : "Facing you"); break;
    case O_NOTESIZE: strcpy(name, "Note size"); snprintf(value, n, "%s", cfg.note_size == 0 ? "Small" : cfg.note_size == 1 ? "Normal" : "Big"); break;
    case O_WOBBLE: strcpy(name, "Sustain wobble"); snprintf(value, n, "%s", cfg.no_wobble ? "Off" : "On"); break;
    case O_FIRE: strcpy(name, "Hit fire"); snprintf(value, n, "%s", cfg.fire == 0 ? "Full" : cfg.fire == 1 ? "Small" : "Off"); break;
    case O_CROWDHANDS: strcpy(name, "Crowd"); snprintf(value, n, "%s", cfg.no_crowd ? "Off" : "On"); break;
    case O_VIGNETTE: strcpy(name, "Dark edges"); snprintf(value, n, "%s", cfg.no_vignette ? "Off" : "On"); break;
    case O_LYRICS: strcpy(name, "Lyrics"); snprintf(value, n, "%s", cfg.no_lyrics ? "Off" : "On"); break;
    case O_MENUMUSIC: strcpy(name, "Menu music"); snprintf(value, n, "%s", cfg.no_menu_music ? "Off" : "On"); break;
    case O_CUPS: strcpy(name, "Target style"); snprintf(value, n, "%s", cfg.cup_skin ? "Deep" : "Stage Dive"); break;
    case O_PROGRESS: strcpy(name, "Progress line"); snprintf(value, n, "%s", cfg.no_progress ? "Off" : "On"); break;
    case O_COUNTIN: strcpy(name, "Count-in"); snprintf(value, n, "%s", cfg.no_count_in ? "Off" : "On"); break;
    case O_EASYSUS: strcpy(name, "Easy chord sustains"); snprintf(value, n, "%s", cfg.easy_sustains ? "On" : "Off"); break;
    case O_DOUBLEKICK: strcpy(name, "Double kick"); snprintf(value, n, "%s", cfg.double_kick ? "On" : "Off"); break;
    case O_SHRINKCHECK:
        strcpy(name, "Check songs are shrunk");
        if (shrink_running)
            snprintf(value, n, "shrinking %d of %d: %s", shrink_done_n + 1 <= shrink_all_n ? shrink_done_n + 1 : shrink_all_n,
                     shrink_all_n, shrink_cur);
        else if (shrink_next >= 0)
            snprintf(value, n, "%d/%d", shrink_seen, songs_count());
        else if (!shrink_seen)
            snprintf(value, n, "%s", bt_press(" to count"));
        else if (shrink_left)
            snprintf(value, n, "%d of %d not: %s", shrink_left, shrink_seen, bt_press(" to shrink"));
        else
            snprintf(value, n, "All %d", shrink_seen);
        break;
    case O_DISC: {
        int nv = disc_venues();
        strcpy(name, "World Tour disc");
        char st[160];
        if (disc_songs_status(st, sizeof(st)))
            snprintf(value, n, "%s", st);
        else if (nv)
            snprintf(value, n, "%d venues in", nv);
        else
            snprintf(value, n, "%s", bt_press(" to import"));
        break;
    }
    case O_LANG:
        strcpy(name, "Language");
        if (cfg.lang[0])
            snprintf(value, n, "%s", lang_name(lang_now()));
        else
            snprintf(value, n, "This device's (%s)", lang_name(lang_now()));
        break;
    case O_SETUP: strcpy(name, "First-time setup"); snprintf(value, n, "%s", bt_press(" to go through it")); break;
    case O_UPDATES:
#ifdef GHV_PS5
        strcpy(name, "Look for updates");
        snprintf(value, n, "%s  (build %d)", tr(cfg.no_updates ? "Off" : "On"), update_this());
#else
        strcpy(name, "Look for updates");
        snprintf(value, n, "%s", cfg.no_updates ? "Off" : "On");
#endif
        break;
    case O_FULL: strcpy(name, "Full screen"); snprintf(value, n, "%s", plat_full_screen(-1) > 0 ? "On" : "Off"); break;
    case O_PICTURE: strcpy(name, "Picture"); plat_screen_mode(-1, value, (size_t)n); break;
    case O_SMOOTH: {
        const int k = plat_smooth(-1);
        strcpy(name, "Smooth edges");
#ifdef GHV_PS5
        snprintf(value, n, "%s", k ? "On" : "Off");
        break;
#endif
        if (k > 1)
            snprintf(value, n, "%dx", k);
        else
            snprintf(value, n, "%s", k ? "By your screen" : "Off");
        break;
    }
    case O_MIC: strcpy(name, "Microphone"); snprintf(value, n, "%.60s", cfg.mic[0] ? cfg.mic : "The computer's own choice"); break;
    case O_RESCAN: strcpy(name, "Look for songs again"); snprintf(value, n, "%s", bt_press("")); break;
    case O_RESET: strcpy(name, "Reset settings"); snprintf(value, n, "%s", opt_reset_armed ? bt_press(" again") : bt_press("")); break;
    }
}

// SETTINGS on the main menu: the ones that change how it plays, as they are now
static void side_settings(float x, float y, float w, float h)
{
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    static const int show[6] = {O_SPEED, O_WINDOW, O_ENGINE, O_HUDSTYLE, O_FRAMERATE, O_VENUE};
#else
    static const int show[6] = {O_SPEED, O_WINDOW, O_ENGINE, O_HUDSTYLE, O_FPS_CAP, O_VENUE};
#endif
    SideRow r[8];
    int n = 0;
    for (int i = 0; i < 6; i++) {
        char name[128] = "", value[256] = "";
        option_text(show[i], name, value, sizeof(value));
        snprintf(r[n].name, sizeof(r[n].name), "%.63s", name), snprintf(r[n].value, sizeof(r[n].value), "%.63s", value);
        n++;
    }
    snprintf(r[n].name, sizeof(r[n].name), "Sound offset"), snprintf(r[n++].value, 64, "%+d ms", cfg.offset_ms);
    snprintf(r[n].name, sizeof(r[n].name), "Picture offset"), snprintf(r[n++].value, 64, "%+d ms", cfg.video_ms);
    side_rows(x, y, w, h, "HOW IT'S SET", r, n);
}

// CAREER on the main menu
static void side_career(float x, float y, float w, float h)
{
    SideRow r[8] = {{"Songs finished", ""}, {"Full combos", ""}, {"Notes hit", ""}, {"Accuracy", ""}, {"Best streak", ""}, {"Best score", ""}, {"Time on stage", ""}, {"Battles won", ""}};
    snprintf(r[0].value, 64, "%d", career.finished);
    snprintf(r[1].value, 64, "%d", career.full_combos);
    snprintf(r[2].value, 64, "%s", commas(career.notes_hit));
    snprintf(r[3].value, 64, "%.1f%%", career.notes_total ? career.notes_hit * 100.0 / career.notes_total : 0.0);
    snprintf(r[4].value, 64, "%s", commas(career.best_streak));
    snprintf(r[5].value, 64, "%s", commas(career.best_score));
    snprintf(r[6].value, 64, "%lld h %02lld min", career.seconds / 3600, career.seconds / 60 % 60);
    snprintf(r[7].value, 64, "%d of %d", career.battles_won, career.battles_won + career.battles_lost);
    side_rows(x, y, w, h, "YOUR CAREER", r, 8);
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void change_option(int i, int d)
{
    switch (i) {
    case O_SPEED: cfg.speed = clampi(cfg.speed + d, 1, 11); break;         // (11: Guitar Hero 3's, by difficulty)
    case O_HIGHWAY: {
        int cur = 0;
        for (int k = 0; k < res.highway_count; k++)
            if (strcmp(res.highway_names[k], cfg.highway) == 0)
                cur = k;
        if (res.highway_count)
            snprintf(cfg.highway, sizeof(cfg.highway), "%s",
                     res.highway_names[(cur + d + res.highway_count) % res.highway_count]);
        break;
    }
    case O_LANG: {
        int k = cfg.lang[0] ? lang_now() + 1 : 0;       // (the device's own first)
        k = (k + d + LANG_COUNT + 1) % (LANG_COUNT + 1);
        snprintf(cfg.lang, sizeof(cfg.lang), "%s", k ? lang_code(k - 1) : "");
        lang_set(cfg.lang);
        break;
    }
    case O_UPDATES:
        cfg.no_updates = !cfg.no_updates;
#ifdef __PROSPERO__
        if (!cfg.no_updates)
            update_check(true);
#endif
        break;
    case O_FULL: plat_full_screen(!plat_full_screen(-1)); break;
    case O_PICTURE: plat_screen_mode((plat_screen_mode(-1, NULL, 0) + d + 6) % 6, NULL, 0); break;
    case O_SMOOTH: {
        static const int by[] = {1, 0, 2, 4, 8};
        int k = 0;
#ifdef GHV_PS5
        plat_smooth(!plat_smooth(-1));
        break;
#endif
        for (int i = 0; i < 5; i++)
            k = by[i] == plat_smooth(-1) ? i : k;
        plat_smooth(by[(k + d + 5) % 5]);
        break;
    }
    case O_MIC: {
        char nm[128];
        const int many = plat_mics(0, NULL, 0);
        int k = 0;
        for (int i = 0; i < many; i++) {
            plat_mics(i, nm, sizeof(nm));
            k = !strcmp(nm, cfg.mic) ? i + 1 : k;
        }
        k = (k + d + many + 1) % (many + 1);
        cfg.mic[0] = 0;
        if (k)
            plat_mics(k - 1, cfg.mic, sizeof(cfg.mic));
        plat_mic_pick(cfg.mic);
        break;
    }
    case O_VENUE: {
        // each song's own, random, none, then every venue by name
        int n = res.venue_count + 3, cur = 0;
        if (strcmp(cfg.venue, "random") == 0)
            cur = 1;
        else if (strcmp(cfg.venue, "classic") == 0)
            cur = 2;
        for (int k = 0; k < res.venue_count; k++)
            if (strcmp(res.venue_zones[k], cfg.venue) == 0)
                cur = k + 3;
        for (int k = 0; k < n; k++) {
            cur = (cur + (d < 0 ? n - 1 : 1)) % n;
            if (cur < 3 || res_venue_there(res.venue_zones[cur - 3]))
                break;
        }
        snprintf(cfg.venue, sizeof(cfg.venue), "%s", cur == 0 ? "song" : cur == 1 ? "random" : cur == 2 ? "classic"
                                                     : res.venue_zones[cur - 3]);
        break;
    }
    case O_BAND: {
        const int now = cfg.no_band ? 2 : cfg.band_pictures ? 1 : 0, to = (now + (d < 0 ? 2 : 1)) % 3;
        cfg.no_band = to == 2, cfg.band_pictures = to == 1;
        break;
    }
    case O_PICK0: case O_PICK1: case O_PICK2: case O_PICK3: {
        // each song's own, then every one of that role
        static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
        int r = i - O_PICK0, found[BAND_MAX], cnt = 0, cur = 0;
        size_t len = strlen(roles[r]);
        for (int i = 0; i < res.band_count && cnt < BAND_MAX; i++)
            if (strncmp(res.band_names[i], roles[r], len) == 0 && (!res.band_names[i][len] || res.band_names[i][len] == '_')) {
                found[cnt++] = i;
                if (strcmp(res.band_names[i], cfg.band_pick[r]) == 0)
                    cur = cnt;
            }
        cur = (cur + d + cnt + 1) % (cnt + 1);
        snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", cur ? res.band_names[found[cur - 1]] : "");
        break;
    }
    case O_SING: cfg.sing_along = !cfg.sing_along; break;
    case O_SINGDIFF: cfg.sing_diff = (cfg.sing_diff + d + DIFF_COUNT) % DIFF_COUNT; break;
    case O_SINGSP: cfg.sing_sp = !cfg.sing_sp; break;
    case O_OFFSET: cfg.offset_ms = clampi(cfg.offset_ms + d * 5, -300, 300); break;
    case O_VOFFSET: cfg.video_ms = clampi(cfg.video_ms + d * 5, -300, 300); break;
    case O_SHRINKNEW: cfg.shrink_new = !cfg.shrink_new; break;
    case O_DRIVE: cfg.songs_here = !cfg.songs_here; break;
    case O_HWLAT: cfg.hw_latency = !cfg.hw_latency; break;
    case O_OWN: cfg.own_on = !cfg.own_on, cfg.own_ms = 0; break;
    case O_HAPTICS:
        cfg.haptics = (cfg.haptics + d + 3) % 3;
        if (cfg.haptics)
            plat_haptic(cfg.haptics == 2 ? 0.8f : 0.4f, cfg.haptics == 2 ? 22 : 14);    // how it feels
        break;
    case O_LAYOUT: cfg.layout = !cfg.layout; break;
    case O_DRUMKEYS: cfg.drum_layout = (cfg.drum_layout + d + 3) % 3; break;
    case O_DRUMHITS: cfg.drum_hits = !cfg.drum_hits; break;
    case O_TILT: cfg.tilt = !cfg.tilt; break;
    case O_NOFAIL: cfg.nofail = !cfg.nofail; break;
    case O_KEEPSING: cfg.keep_singing = !cfg.keep_singing; break;
    case O_VOICESTYLE: cfg.voice_style = (cfg.voice_style + (d < 0 ? VOICE_STYLES - 1 : 1)) % VOICE_STYLES; break;
    case O_LEFTY: cfg.lefty = !cfg.lefty; break;
    case O_MUSIC: cfg.music_vol = clampi(cfg.music_vol + d, 0, 10); break;
    case O_SFX: cfg.sfx_vol = clampi(cfg.sfx_vol + d, 0, 10); break;
    case O_CROWD: cfg.crowd_vol = clampi(cfg.crowd_vol + d, 0, 10); break;
    case O_FPS: cfg.show_fps = (cfg.show_fps + d + 3) % 3; break;
    case O_FPS_CAP: {
        // the display's own rate, or a cap: the game doesn't need a 165 Hz panel's frames (the user: the fans)
        // (30 is every other frame of 60 left undrawn, the buttons still read at each)
        static const int caps[] = {30, 60, 90, 120, 144, 165, 240, 360, 0};
        const int many = (int)(sizeof(caps) / sizeof(caps[0])), now = cfg.frame_rate == 30 ? 30 : cfg.fps_cap;
        int i = 1;
        for (int k = 0; k < many; k++)
            if (caps[k] == now || (now > 0 && caps[k] > 0 && caps[k] <= now))
                i = k;                  // (one from the settings file between two of them: the one under it)
        i = (i + (d < 0 ? -1 : 1) + many) % many;
        cfg.frame_rate = caps[i] == 30 ? 30 : 60;
        if (caps[i] != 30)
            cfg.fps_cap = caps[i];
        break;
    }
    case O_RSCALE:
        cfg.render_scale = d < 0 ? (cfg.render_scale >= 100 ? 75 : cfg.render_scale >= 75 ? 50 : 100)
                                 : (cfg.render_scale >= 100 ? 50 : cfg.render_scale >= 75 ? 100 : 75);
        break;
    case O_VSYNC:
        cfg.vsync = !cfg.vsync;
        plat_vsync(cfg.vsync);
        break;
    case O_CAMERA: {
        static const int next[5] = {4, 2, 3, 0, 1}, back[5] = {3, 4, 1, 2, 0};      // (Guitar Hero 3's, World Tour's, then the nearer, the higher and the old one)
        cfg.camera = d < 0 ? back[cfg.camera] : next[cfg.camera];
        break;
    }
    case O_HWALPHA: cfg.highway_alpha = clampi(cfg.highway_alpha + d, 0, 10); break;
    case O_VLIGHT: cfg.venue_light = clampi(cfg.venue_light + d, 0, 10); break;
    case O_FLASH: cfg.flashes = (cfg.flashes + d + 3) % 3; break;
    case O_POPUPS: cfg.no_popups = !cfg.no_popups; break;
    case O_HITWIN: cfg.hit_windows = !cfg.hit_windows; break;
    case O_TIMING: cfg.timing_bar = !cfg.timing_bar; break;
    case O_LIVE: cfg.live_stats = !cfg.live_stats; break;
    case O_GHOST: cfg.no_ghost = !cfg.no_ghost; break;
    case O_RIVAL: cfg.rival = (cfg.rival + d + 4) % 4; break;
    case O_WINDOW: cfg.hit_window = (cfg.hit_window + d + 6) % 6; break;
    case O_LIGHTFX: cfg.light_fx = !cfg.light_fx; break;
    case O_FRAMERATE: cfg.frame_rate = cfg.frame_rate == 30 ? 60 : 30; break;
    case O_STILLCAM: {
        const int at = ((cfg.still_camera || cfg.stage_only ? 2 : cfg.cut_style) + (d < 0 ? 2 : 1)) % 3;
        cfg.still_camera = cfg.stage_only = at == 2;
        cfg.cut_style = at == 1;
        break;
    }
    case O_BACKDROP: cfg.backdrop = (cfg.backdrop + d + 3) % 3; break;
    case O_RATINGS: cfg.hit_ratings = (cfg.hit_ratings + d + 3) % 3; break;
    case O_HWLEN: cfg.hw_length = (cfg.hw_length + d + 3) % 3; break;
    case O_SUDDEN: cfg.sudden_death = !cfg.sudden_death; break;
    case O_HARDROCK: cfg.hard_rock = !cfg.hard_rock; break;
    case O_TAPS: cfg.taps = (cfg.taps + (d < 0 ? 2 : 1)) % 3; break;
    case O_ARCADE: cfg.arcade = cfg.arcade == 2 ? 1 : 2; break;
    case O_UISTYLE: cfg.ui_style = cfg.ui_style == 2 ? 0 : 2; break;
    case O_HUDSTYLE: cfg.hud_style = !cfg.hud_style; break;
    case O_ENGINE: cfg.engine = !cfg.engine; break;
    case O_PRESET: {
        int p = graphics_preset();
        set_graphics_preset(((p > 2 ? (d > 0 ? -1 : 3) : p) + d + 3) % 3);
        break;
    }
    case O_SONGSPEED: cfg.song_speed = clampi(cfg.song_speed + 5 * d, 50, 150), song_speed_mine = 0; break;
    case O_VANISH: cfg.vanish = !cfg.vanish; break;
    case O_MISSSND: cfg.no_miss_sound = !cfg.no_miss_sound; break;
    case O_REAR: cfg.no_rear_whammy = !cfg.no_rear_whammy; break;
    case O_BEND: cfg.no_bend = !cfg.no_bend; break;
    case O_COUNTDOWN: cfg.no_countdown = !cfg.no_countdown; break;
    case O_TOUCHFRETS:
        if (game_pc_keys)
            cfg.touch_frets = cfg.strum ? cfg.touch_frets : !(cfg.touch_frets == 1);     // the keyboard: two layouts
        else
            cfg.touch_frets = !cfg.touch_frets;      // one hand or two (thumbs are gone: unplayable on hard songs)
        break;
    case O_STRUM: cfg.strum = !cfg.strum; break;
    case O_FIVEPADS: cfg.five_pads = !cfg.five_pads; break;
    case O_DOUBLEKICK: cfg.double_kick = !cfg.double_kick; break;
    case O_EASYSUS: cfg.easy_sustains = !cfg.easy_sustains; break;
    case O_COUNTIN: cfg.no_count_in = !cfg.no_count_in; break;
    case O_SCREENS: cfg.stage_screens = !cfg.stage_screens; break;
    case O_PROGRESS: cfg.no_progress = !cfg.no_progress; break;
    case O_CUPS: cfg.cup_skin = !cfg.cup_skin; break;
    case O_SPAM: cfg.spam_help = !cfg.spam_help; break;
    case O_SPREFILL: cfg.sp_refill = !cfg.sp_refill; break;
    case O_PHONEFULL: plat_phone_full(plat_phone_full(-1) != 1); break;
    case O_AUTOREPRESS: cfg.auto_repress = !cfg.auto_repress; break;
    case O_FLATNOTES: cfg.flat_notes = !cfg.flat_notes; break;
    case O_NOTESIZE: cfg.note_size = (cfg.note_size + d + 3) % 3; break;
    case O_WOBBLE: cfg.no_wobble = !cfg.no_wobble; break;
    case O_FIRE: cfg.fire = (cfg.fire + d + 3) % 3; break;
    case O_CROWDHANDS: cfg.no_crowd = !cfg.no_crowd; break;
    case O_VIGNETTE: cfg.no_vignette = !cfg.no_vignette; break;
    case O_LYRICS: cfg.no_lyrics = !cfg.no_lyrics; break;
    case O_MENUMUSIC:
        cfg.no_menu_music = !cfg.no_menu_music;
        if (cfg.no_menu_music)
            menu_music_stop();
        break;
    }
    audio_set_volumes(cfg.music_vol / 10.0f, cfg.sfx_vol / 10.0f);
}

// GET READY's rows past the instrument and the difficulty: the modifiers, the Options' own (drums and singing have
// no taps or lefty-free choices that apply to them; Arcade's notes are all taps already)
static int lobby_mods(int * out)
{
    int n = 0;
    out[n++] = O_SPEED;
    out[n++] = O_SONGSPEED;
    out[n++] = O_NOFAIL;
    if (!arcade_mode && sel_part != PART_DRUMS && sel_part != PART_VOCALS)
        out[n++] = O_TAPS;
    out[n++] = O_HARDROCK;
    out[n++] = O_SUDDEN;
    if (sel_part != PART_VOCALS)
        out[n++] = O_LEFTY;
    return n;
}

static int lobby_rows(void)
{
    int m[16];
    return LR_MODS + lobby_mods(m);
}

static void lobby_text(int row, char * name, char * value, size_t n)
{
    int m[16], nm = lobby_mods(m);
    char dummy[64];
    if (row == LR_ROCKER) {
        snprintf(name, 64, "Rocker");
        option_text(O_PICK0 + member_for(sel_part), dummy, value, n);
    } else if (row == LR_PART) {
        snprintf(name, 64, "%s", arcade_mode ? "Lanes" : "Instrument");
        snprintf(value, n, "%s", arcade_mode ? (cfg.arcade == 2 ? "5-Lane" : "4-Lane") : part_name(sel_part));
    } else if (row == LR_DIFF) {
        snprintf(name, 64, "Difficulty");
        snprintf(value, n, "%s", (sel_diffs[sel_part] & (1 << sel_diff)) ? diff_name(sel_diff) : "not charted");
    } else if (row - LR_MODS < nm)
        option_text(m[row - LR_MODS], name, value, n);
    else
        name[0] = value[0] = 0;
}

static void lobby_change(int row, int d)
{
    int m[16], nm = lobby_mods(m);
    if (row == LR_ROCKER)
        change_option(O_PICK0 + member_for(sel_part), d);
    else if (row >= LR_MODS && row - LR_MODS < nm)
        change_option(m[row - LR_MODS], d);
}

// the songs folder read from the top
static void songs_again(void)
{
    stop_preview();
    art_for = preview_for = -1;
    sel = pos = top = 0;
    songs_forget();
    songs_scan(scan_progress);
    view_stale = true;
    setlist_n = 0;
}

static void options_screen(void)
{
    if (pressed & (BTN_L | BTN_R)) {
        opt_tab = (opt_tab + (pressed & BTN_L ? OPT_TABS - 1 : 1)) % OPT_TABS;
        mix_t = now_s;
        menu_index = opt_top = 0;
        opt_reset_armed = false;
        ui_sound(SND_UI_MOVE);
    }
    int items[O_COUNT], count = opt_tab_items(items);
    if (menu_index >= count)
        menu_index = 0;
    if (repeat & (BTN_UP | BTN_DOWN)) {
        menu_index = (menu_index + (repeat & BTN_UP ? count - 1 : 1)) % count;
        opt_reset_armed = false;
        ui_sound(SND_UI_MOVE);
    }
    shrink_check_step();
    int opt = items[menu_index];
    if (opt == O_SHRINKCHECK && (pressed & BTN_CROSS) && !shrink_running) {
        if (shrink_seen && shrink_left) {
            shrink_done_n = 0;
            shrink_cur[0] = 0;
            shrink_running = true;
            menu_music_stop();                          // its decode would eat the worker's cores
            plat_thread("shrink", shrink_worker, NULL, 1);      // a worker's place, not the downloader's crawl
        } else
            shrink_next = shrink_left = shrink_seen = 0;
        ui_sound(SND_UI_SELECT);
    }
    if (opt == O_DISC && (pressed & BTN_CROSS)) {
        // the picker where there's one (a phone), else where a download lands (the start-up looks there too)
        ui_sound(SND_UI_SELECT);
        char iso[600];
        if (plat_disc_pick(iso, sizeof(iso)) || disc_find(iso, sizeof(iso))) {
            menu_music_stop();
            bool all = disc_run(iso);
            say(all ? "World Tour's venues and band are in."
                    : disc_venues() ? "Some venues came in; the disc image was kept." : "That isn't a World Tour Xbox 360 disc image.");
        } else
#if defined(__vita__)
            say(bt("Copy the World Tour disc image (.iso) to the memory card's root (ux0:), then press {X} again."));
#elif defined(__ANDROID__)
            say("Pick the World Tour disc image (.iso) you downloaded.");
#else
            say(bt("Put the World Tour disc image (.iso) in your Downloads folder, then press {X} again."));
#endif
    }
    if (opt == O_RESET) {
        if (pressed & BTN_CROSS) {
            if (opt_reset_armed) {
                // what's been measured and where you were stay
                Config keep = cfg;
                config_defaults();
                cfg.offset_ms = keep.offset_ms;
                cfg.video_ms = keep.video_ms;
                cfg.own_ms = keep.own_ms, cfg.own_on = keep.own_on;
                cfg.last_part = keep.last_part;
                cfg.last_diff = keep.last_diff;
                cfg.sort = keep.sort;
                cfg.setup = 1;
                memcpy(cfg.lang, keep.lang, sizeof(cfg.lang)), memcpy(cfg.mic, keep.mic, sizeof(cfg.mic));
                memcpy(cfg.last_song, keep.last_song, sizeof(cfg.last_song));
                audio_set_volumes(cfg.music_vol / 10.0f, cfg.sfx_vol / 10.0f);
            }
            opt_reset_armed = !opt_reset_armed;
            ui_sound(SND_UI_SELECT);
        }
    } else if (opt == O_SETUP) {
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            setup_begin(false);
            return;
        }
    } else if (opt == O_RESCAN) {
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            const int had = songs_count();
            songs_again();
            const int now_ = songs_count();
            snprintf(toast, sizeof(toast), now_ > had ? "%d new songs" : "%d songs, nothing new", now_ > had ? now_ - had : now_);
            toast_t = now_s;
        }
    } else if (opt == O_CONTROLLERS) {
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            controllers_from = S_OPTIONS;
            go(S_CONTROLLERS);
            return;
        }
    } else if (opt == O_KEYMAP) {
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            go(S_KEYMAP);
            return;
        }
    } else if (opt == O_CALA || opt == O_CALV) {
        if (pressed & BTN_CROSS) {
            calib_start_video = opt == O_CALV;
            calib_fresh = true;
            calib_count = 0;
            calib_playing = false;
            calib_from = S_OPTIONS;
            ui_sound(SND_UI_SELECT);
            go(S_CALIBRATE);
            return;
        }
    } else if (repeat & (BTN_LEFT | BTN_RIGHT | BTN_CROSS)) {
        change_option(opt, repeat & BTN_LEFT ? -1 : 1);
        ui_sound(SND_UI_MOVE);
    }
    if (pressed & (BTN_CIRCLE | BTN_START)) {
        config_save();
        ui_sound(SND_UI_BACK);
        int back = options_from;
        go(back);
        if (back == S_PAUSE || back == S_MAIN)
            menu_index = back == S_MAIN ? 6 : pause_options_at;    // back on OPTIONS (M_OPTIONS)
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(255, 235, 215, 255));
    banner("OPTIONS");
    // held upright on a phone the rows are twice as tall and half as wide, so the list is shown as big again: they
    // stood three millimetres apart, and a finger landed on the row above or below
    const bool up = portrait_menu;
    float foot = 0;                     // (upright: the panel goes down to the pad, as many rows as it holds)
    if (up) {
        menu_upright_foot(&foot);
        foot = foot < 460 ? 460 : foot;
    }
    // on its side: the categories down a column at the left, the settings in a panel at the right (eleven tabs no
    // longer fit across); upright, the list alone with the tab between arrows
    if (!up) {
        panel(16, 92, 206, 382);
        panel(232, 92, 712, 382);
    } else
        gfx_2d_tall(menu_below()), panel(110, 96, 740, foot - 106);
    bool strip = false;                 // (the highway's page: its rows stop short of the highway shown beside them)
    for (int i = 0; i < count; i++)
        strip |= items[i] == O_HIGHWAY;
    const float rx = up ? 130 : 248, rw = up ? 520 : strip ? 590 : 680, pitch = up ? 46 : 34, vx = rx + rw - 30;
    if (up) {
        // the tabs one at a time: the current one's name between arrows that change it
        const char * tn = opt_tab_names[opt_tab];
        float cx = rx + rw / 2;
        font_draw(res.ui, "<", rx + 30, 104, 30, RGBA(255, 225, 140, 255), ALIGN_CENTER);
        font_draw(res.ui, ">", rx + rw - 30, 104, 30, RGBA(255, 225, 140, 255), ALIGN_CENTER);
        font_draw(res.ui, tn, cx, 106, 26, RGBA(255, 225, 140, 255), ALIGN_CENTER);
        tap_btn(rx, 98, rw * 0.35f, 38, BTN_L);
        tap_btn(rx + rw * 0.65f, 98, rw * 0.35f, 38, BTN_R);
    } else {
        // the categories: the current one lit, L / R (or a tap) between them
        select_bar(24, 106 + glide(GL_OPTTAB, opt_tab * 30.0f) - 3, 190, 28, WHITE);     // (gliding to the tab)
        for (int i = 0; i < OPT_TABS; i++) {
            bool cur = i == opt_tab;
            float y = 106 + i * 30;
            tap_btn(24, y - 3, 190, 28, i < opt_tab ? BTN_L : i > opt_tab ? BTN_R : 0);
            font_draw(res.ui, opt_tab_names[i], 40, y + 1, 19, cur ? RGBA(255, 240, 200, 255) : RGBA(200, 178, 150, 255), ALIGN_LEFT);
        }
        // this category's name over its list
        font_draw(TITLE_FONT, opt_tab_names[opt_tab], rx, 100, 28, ui_new() ? WHITE : RGBA(255, 220, 140, 255), ALIGN_LEFT);
        gfx_rect(rx, 134, rw, 1, RGBA(255, 255, 255, 40));
    }
    const int ROWS = up ? (foot < 520 ? 6 : foot > 1000 ? 16 : (int)((foot - 140 - 156) / pitch) < 6 ? 6 : (int)((foot - 140 - 156) / pitch)) : 8;
    const float row0 = up ? 140 : 142;
    if (menu_index < opt_top)
        opt_top = menu_index;
    if (menu_index >= opt_top + ROWS)
        opt_top = menu_index - ROWS + 1;
    if (menu_index >= opt_top && menu_index < opt_top + ROWS && menu_index < count) {
        // the chosen row's highlight, gliding to it (under every row's words)
        float gy = row0 + glide(GL_OPTS, menu_index * pitch) - opt_top * pitch;
        select_bar(rx, gy - 3, rw, pitch + 2, WHITE);
    }
    for (int r = 0; r < ROWS && opt_top + r < count; r++) {
        int i = items[opt_top + r];
        char name[48], value[48];
        option_text(i, name, value, sizeof(value));
        float y = row0 + r * pitch, ty = y + (pitch - 32) / 2;     // (the text in the middle of a tall row)
        bool on = opt_top + r == menu_index;
        if (on) {
            // the chosen row: its value's left half takes it down, its right half up
            tap_btn(rx + rw * 0.5f, y - 3, rw * 0.25f, pitch, BTN_LEFT);
            tap_btn(rx + rw * 0.75f, y - 3, rw * 0.25f, pitch, BTN_RIGHT);
            if (up && (touch_only || touch_used)) {
                font_draw(res.ui, "<", rx + rw * 0.53f, ty + 1, 24, RGBA(255, 240, 200, 220), ALIGN_CENTER);
                font_draw(res.ui, ">", rx + rw * 0.98f, ty + 1, 24, RGBA(255, 240, 200, 220), ALIGN_CENTER);
            }
        }
        // a tap on another row only chooses it: its value changes by the arrows (or a tap on it once chosen)
        tap_pick(rx, y - 3, rw, pitch, opt_top + r - menu_index);
        uint32_t c = on ? RGBA(255, 235, 175, 255) : RGBA(230, 210, 185, 255);
        // (upright: the name kept to the row's left part, the value to its right)
        font_draw_fit(res.ui, name, rx + (up ? 30 : 16), ty + 1, up ? 26 : 23, up ? rw * 0.5f - 34 : 330, c, ALIGN_LEFT);
        // the volumes and percentages show as a bar as well
        int bar = i == O_MUSIC ? cfg.music_vol : i == O_SFX ? cfg.sfx_vol : i == O_CROWD ? cfg.crowd_vol
                  : i == O_HWALPHA ? cfg.highway_alpha : i == O_VLIGHT ? cfg.venue_light : i == O_SPEED && cfg.speed <= 10 ? cfg.speed : -1;
        if (bar >= 0) {
            float bx = up ? rx + rw * 0.56f : rx + 360, bw = up ? rw * 0.26f : strip ? 110 : 170;
            gfx_rect(bx, ty + 13, bw, 8, RGBA(0, 0, 0, 180));
            gfx_rect(bx, ty + 13, bw, 2, RGBA(190, 30, 20, 255));
            gfx_rect(bx + 1, ty + 14, (bw - 2) * bar / 10.0f, 6, on ? RGBA(255, 200, 60, 255) : RGBA(180, 150, 105, 255));
        }
        if (!up && on) {
            // the chosen row: its value between arrows, "<  On  >", hugging it
            float vw = font_width(res.ui, value, 23);
            if (vw > (bar >= 0 ? 66 : 280))
                vw = bar >= 0 ? 66 : 280;
            float vr = rx + rw - 38;
            font_draw_fit(res.ui, value, vr, ty + 1, 23, bar >= 0 ? 66 : 280, c, ALIGN_RIGHT);
            font_draw(res.ui, "<", vr - vw - 16, ty + 1, 23, RGBA(255, 240, 200, 230), ALIGN_CENTER);
            font_draw(res.ui, ">", rx + rw - 20, ty + 1, 23, RGBA(255, 240, 200, 230), ALIGN_CENTER);
        } else
            font_draw_fit(res.ui, value, up ? vx : rx + rw - 38, ty + 1, up ? 26 : 23, bar >= 0 ? 66 : up ? rw * 0.42f : 280, c, ALIGN_RIGHT);
    }
    // upright: what the row picks is shown at the panel's foot, beside what it says
    if (up)
        menu_alone = true;
    const float pick_y = foot - 92;
    if (opt == O_VENUE && strcmp(cfg.venue, "song") && strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic")) {
        // the chosen venue, small, beside the panel as the highway's is (in the panel's corner it covered the last
        // rows' values once STAGE had nine)
        Tex * v = res_venue_preview(cfg.venue);
        if (v) {
            const float w = up ? 124 : 66, h = up ? 70 : 37, x = up ? rx + rw - 134 : 232 + 680 - 82, y = up ? pick_y : 97;
            gfx_rect(x - 3, y - 3, w + 6, h + 6, RGBA(215, 40, 25, 255));
            gfx_sprite(&(Sprite){v, 0, 0, 1, 1, 960, 544}, x, y, w, h, WHITE);
        }
    }
    if (opt >= O_PICK0 && opt <= O_PICK3 && cfg.band_pick[opt - O_PICK0][0]) {
        // who it is: their picture beside the panel
        Tex * th = res_band_thumb(cfg.band_pick[opt - O_PICK0]);
        if (th) {
            float h = up ? 130 : 48, w = h * th->w / th->h, x = up ? rx + rw - 20 - w : 232 + 680 - 12 - w, y = up ? foot - 146 : 421;
            gfx_sprite(&(Sprite){th, 0, 0, 1, 1, th->w, th->h}, x, y, w, h, WHITE);
        }
    }
    if (opt == O_HIGHWAY) {
        // the highway as it'll look: a strip of it running away into the distance beside the panel
        Tex * hw = res_highway_preview(cfg.highway);
        if (hw) {
            gfx_tex(hw);
            const float x = up ? rx + rw - 62 : 889, top = up ? foot - 142 : 130, bot = up ? foot - 16 : 440, wn = 50, wf = 20;
            const float p[4][3] = {{x - wf, top, 0}, {x + wf, top, 0}, {x + wn, bot, 0}, {x - wn, bot, 0}};
            const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            const uint32_t c[4] = {RGBA(150, 150, 150, 120), RGBA(150, 150, 150, 120), RGBA(225, 225, 225, 255),
                                   RGBA(225, 225, 225, 255)};
            gfx_quad(p, uv, c);
            gfx_tex(NULL);
            // silver rails, the strikeline, and a few notes coming down it
            for (int side = -1; side <= 1; side += 2) {
                const float r[4][3] = {{x + side * wf - 1, top, 0}, {x + side * wf + 1, top, 0}, {x + side * wn + 1.5f, bot, 0},
                                       {x + side * wn - 1.5f, bot, 0}};
                const uint32_t rc[4] = {RGBA(230, 230, 240, 80), RGBA(230, 230, 240, 80), WHITE, WHITE};
                gfx_quad(r, uv, rc);
            }
            gfx_rect(x - wn, bot - 22, wn * 2, 3, RGBA(235, 235, 245, 220));
            static const float gy[3] = {0.35f, 0.6f, 0.85f};
            static const int gl[3] = {3, 1, 0};
            for (int k = 0; k < 3; k++) {
                float fy = top + (bot - 30 - top) * gy[k], half = wf + (wn - wf) * gy[k];
                float gx = x - half + half * 2 * (gl[k] + 0.5f) / 5, gw = half * 2 / 5 * 0.95f;
                char gname[20];
                snprintf(gname, sizeof(gname), "gem_normal_%d", gl[k]);
                gfx_sprite(atlas_get(res.game, gname), gx - gw / 2, fy - gw * 0.25f, gw, gw * 0.5f, WHITE);
            }
        }
    }
    // there's more above or below
    if (opt_top > 0)
        font_draw(res.ui, "...", up ? rx + rw / 2 : rx + rw - 24, up ? 128 : 104, 22, RGBA(220, 215, 205, 255), ALIGN_CENTER);
    if (opt_top + ROWS < count)
        font_draw(res.ui, "...", up ? rx + rw / 2 : rx + rw - 24, up ? 140 + ROWS * pitch - 6 : 404, 22,
                  RGBA(220, 215, 205, 255), ALIGN_CENTER);
    static const char * about[O_COUNT] = {
        "How fast the notes come down the highway.",
        "The highway's look, from Guitar Hero 2, 3, Stage Dive and Metallica.",
        "The stage behind the highway: Stage Dive's venues, lit up with the music.",
        "Stage Dive's band on the venue's stage. Turn it off if a song runs slow.",
        "Sing into the mic over any instrument, when the song has vocals. Headphones help.",
        "What difficulty the vocals you sing along to are judged at. Your instrument keeps its own.",
        "Move the notes earlier (-) or later (+) to match the sound. Calibrate sets it for you.",
        NULL,
        NULL,
        "On top of the song: the kit answers every pad you hit, not just in the gaps.",
        "Tilt quickly to use Star Power: the Vita, a phone, or a guitar that senses tilt ({SE} always works too).",
        "The song keeps going however badly it goes.",
        "Green on the right, for left-handed players.",
        "The song's volume.",
        "The volume of misses, Star Power and menu sounds.",
        "The volume of the crowd.",
        "Shows the frame rate during a song.",
        "Guitar Hero 3's road, or World Tour's with its own lines and strings. Close, High and Classic are ours.",
        "Lower it to see more of the stage through the highway.",
        "Darken the stage if the lights make the notes hard to read.",
        "The screen flash of Star Power, and the highway's rails on a mistake.",
        "Messages like a note streak or Star Power ready.",
        "A bar under the highway: each hit left of centre was early, right was late.",
        "The percent of notes hit so far, with FC while there's been no mistake.",
        "Notes vanish before the strikeline. Play them from memory.",
        "The clank when you press a wrong fret.",
        "On a Vita, rubbing its back works the whammy. A controller's right stick always does.",
        "Off: the whammy still earns Star Power, without changing the sound.",
        "Three, two, one before the song goes on after a pause.",
        "Back to how the game came. Your audio offset stays.",
        "Lay 4-pad charts on Stage Dive's five pads: cymbals yellow and orange, toms blue and green.",
        "Expert+: play the extra kicks charted for a second foot, in new downloads that have them.",
        "One finger on a held chord keeps it ringing, so your thumbs are free for the next note.",
        "Four clicks of the sticks before the first note, when there's room for them.",
        "The song's cover on two screens hanging over the stage.",
        "A thin line along the top edge showing how far through the song you are.",
        "The look of the cups at the end of the highway.",
        [O_PHONEFULL] = "Full is the whole picture a PC has. Light is for a phone that gets hot or can't keep up. From the next start.",
        [O_SPREFILL] = "Fills up, as World Tour and the games after it: phrases and the whammy make it last longer. In Guitar Hero 3 nothing fills it till it's over. Only with the Guitar Hero 3 timing windows: the others always fill it.",
        [O_SPAM] = "Guitar Hero 3 wants every note of a fast run hit. Or keep hitting, and the run plays along.",
        [O_AUTOREPRESS] = "Green, red over it, green again: the green plays by itself even with red still down.",
        "Lying on the neck, turned with the lanes, or standing up facing you.",
        "How big the notes are.",
        "Held notes shake on the highway.",
        "The flames when you hit a note.",
        "The audience in front of the stage.",
        "Darkens the edges of the picture to keep your eye on the highway.",
        "The song's words along the top while a line is sung. Sing along is the mic, separately.",
        "One of your songs plays quietly in the menus.",
        "While Star Power is banked, singing a note in tune starts it, like YARG's voice-activated option.",
        "Counts the songs whose audio isn't shrunk to Opus yet; once more shrinks them, right on this device.",
        "GHOST +1200: how far ahead (or behind) your best run on the chart you were at this point.",
        "How good the computer rival is in a battle ({T} on GET READY).",
        "Guitar Hero 3's (116 early, 100 late) is the strict one: press where there's no note and the streak's gone. Normal 85 ms, Strict 70, Lenient 110 and Pro 55 let it go.",
        "Fewer: no hit rings, Star Power glitter, smoke, back light on the band, lasers or sparks. For a steadier frame rate.",
        "The song's speed. Below 100% the run isn't saved (scores, medals, the tour); practice has its own speed.",
        "30 fps draws every other frame and saves power; your buttons are still read 60 times a second, so timing stays exact.",
        "Like Guitar Hero 3: on the band, each shot held a while. Like World Tour: twice as quick, and out over the crowd more. Whole stage: one shot, from far back (it loads quicker too). Songs with cuts of their own keep those.",
        "Full: everything. Balanced: fewer effects. Battery: fewer effects, 30 fps and the whole stage in one shot.",
        "Behind the highway: the venue with the band, the song's cover art, or plain dark.",
        "PERFECT (25 ms), GREAT (50 ms) or GOOD over the strikeline as you hit. With ms adds how early (-) or late (+).",
        "How far up the highway you can see the notes coming. Long gives more time to read fast songs.",
        "One missed note and the song's over. For the brave.",
        "The rock meter falls twice as fast when you miss: keep the crowd with you.",
        [O_TAPS] = "All taps: every note played by its fret alone, no strum. HOPOs to taps: only the hammer-ons.",
        [O_UISTYLE] = "The menus' look: New (dark panels, clean type) or Classic (World Tour's leather and gold).",
        [O_HUDSTYLE] = "Guitar Hero: World Tour's rock dome, score plates and multiplier. Stage Tour: LCD digits, a multiplier dial, the time and the next star.",
        [O_ARCADE] = "Arcade plays the whole band on one chart, no strum. 4-Lane has four buttons, 5-Lane adds Yellow. It keeps its own scores.",
        [O_ENGINE] = "With Strum off. Guitar Hero: a fret held down plays a hammer-on it fits. One a note: every note is its own press, as in Guitar Flash.",
        [O_LANG] = "The language of everything the game says. Song names, lyrics and what other players write stay as they are.",
        [O_SETUP] = "The questions of the first start again: your language, what you play on, how it looks, and in time with the sound.",
#ifdef GHV_PS5
        [O_UPDATES] = "Check your paired PC in the main menu. The update installs after you accept and close the game.",
#else
        [O_UPDATES] = "Looks for a newer version when you're in the menus, and asks before it does anything.",
#endif
        [O_FULL] = "The whole screen or a window. F11 does it too, at any time.",
        [O_PICTURE] = "How fine the picture is and how many a second, from the next start. 120 needs the PS5's own 120 Hz Output on (Settings, Screen and Video) and a TV that takes it.",
        [O_SMOOTH] = "Smooths the staircase along slanted edges. More is cleaner and harder on the graphics card. Takes effect the next time you start the game.",
        [O_MIC] = "Which microphone you sing into, when there's more than one.",
        [O_DRIVE] = "Where the songs you download are put. The ones on the other are played all the same; those on the drive need it plugged in as the game starts.",
        [O_RESCAN] = "Reads the songs folder from the top: for songs you've added, changed or taken away by hand.",
        [O_FPS_CAP] = "How many times a second the game draws. More is smoother; fewer keeps the device cool and quiet, and saves battery.",
        [O_PICK0] = "Who's on the drums: one of the band, your own rocker, or a different one every song.",
        [O_PICK1] = "Who sings: one of the band, your own rocker, or a different one every song.",
        [O_PICK2] = "Who's on the guitar: one of the band, your own rocker, or a different one every song.",
        [O_PICK3] = "Who's on the bass: one of the band, your own rocker, or a different one every song.",
        [O_KEEPSING] = "Your voice is kept with the replay of the song, to hear back.",
        [O_VOICESTYLE] = "How your voice is mixed into the replay: as it is, like a studio, a big hall, or tuned.",
        [O_STRUM] = "On: hold the frets and strum, as on a guitar. Off: pressing a fret plays the note.",
        [O_CALA] = "Tap along to a click: it measures how late the sound reaches you and sets the audio offset.",
        [O_CALV] = "Tap as gems cross a line: it measures how late the picture reaches you (a TV) and sets the video offset.",
        [O_HITWIN] = "Draws the stretch of the highway where a note can be hit, to see how early or late counts.",
#if defined(__vita__) || defined(__ANDROID__) || defined(__EMSCRIPTEN__) || defined(GHV_GLES)
        [O_RSCALE] = "The stage and the band drawn smaller and stretched: lighter and cooler, a little softer. The notes and the scores stay sharp.",
#else
        [O_RSCALE] = "The picture drawn smaller and stretched to the window: much faster on old or built-in graphics, a little softer.",
#endif
        [O_VSYNC] = "Waits for the screen before each frame: no tearing, and never more frames than the screen can show.",
    };
    char line[160];
    const char * text = opt >= 0 && opt < O_COUNT && about[opt] ? about[opt] : "";
#ifdef GHV_PS5
    if (opt == O_UPDATES && lang_now() == LANG_PT)
        text = "Procura versões no PC pareado ao entrar no menu. A instalação começa quando você aceita e fecha o jogo.";
#endif
    if (!text)                  // an option without a description must never crash the draw
        text = "";
    if (opt == O_VOFFSET)
        text = "Draws the highway earlier (+) for a screen that shows it late (a TV, a slow display). Calibrate measures it.";
    if (opt == O_CONTROLLERS)
        text = "Any guitar or controller: press each fret, the strum, Star Power and the whammy once, and it plays as a guitar.";
    if (opt == O_KEYMAP)
        text = "The keys you play on: pick an action, press {X}, then press the key you want. {S} puts one back, {ST} puts every key back as it was.";
    if (opt == O_HAPTICS)
        text = "A tick under your finger for every fret pressed on the screen.";
    if (opt == O_OWN)
        text = "Everybody presses a little ahead of the beat or behind it. After each song the judging moves to where you do, so Perfect is where you feel it. What you see and hear stays the same.";
    if (opt == O_HWLAT)
        text = "Adds the delay your device reports for its sound (its speaker, Bluetooth headphones) to the audio offset, and follows it when you change outputs.";
    if (opt == O_DISC)
        text = "Your own Guitar Hero World Tour (Xbox 360) disc image (.iso): its real venues and its band come into the game. Keep the image: updates that improve them convert them again from it.";
    if (opt == O_SHRINKNEW)
        text = "Off: a download plays at once, and the game shrinks its audio itself when it's left alone in a menu. On: shrunk first (slow on a Vita).";
    if (opt == O_TOUCHFRETS)
        text = cfg.touch_frets == 2 ? "Holding it: green, red, yellow on the left edge for the left thumb, blue and orange on the right edge."
             : cfg.touch_frets == 1 ? "Two hands, as A S and J K L: green and red on the left, yellow, blue, orange on the right."
                                    : "One hand, as A S D F G: five side by side; anywhere in a pad's column counts.";
    if (opt == O_TOUCHFRETS && game_pc_keys)
        text = cfg.touch_frets == 1 ? "Two hands: green and red on the left, yellow, blue and orange on the right, on whatever keys you've chosen. Arcade also takes either inside key for Yellow."
             : "One hand: the five fret keys in a row, as chosen under Keyboard keys. Arcade 4-Lane uses its green, red, blue and orange keys.";
    if (opt == O_LAYOUT) {
        snprintf(line, sizeof(line), "%s   Whammy: right stick, or rub the back", cfg.layout
                 ? "Green L, Red Left, Yellow Up, Blue Triangle, Orange R, open X"
                 : "Green L, Red Left, Yellow Up or Triangle, Blue Circle, Orange R, open X");
        text = line;
    }
    if (opt == O_DRUMKEYS)
        text = cfg.drum_layout == 2 ? "The guitar's own buttons: Red Left, Yellow Up or Triangle, Blue Circle, Green L,"
                 " Orange R on five pads. Kick R, X or Down — on five pads X or Down"
               : cfg.drum_layout == 1 ? cfg.five_pads ? "Red L or Down, Yellow Up or Left, Blue Triangle or Square, Orange"
                                " Right, Green Circle or Cross, Kick R"
                                               : "Red L or Down, Yellow Up, Left or Right, Blue Triangle or Square, Green"
                                " Circle or Cross, Kick R"
               : cfg.five_pads ? "Red Left or Down, Yellow Up or Triangle, Blue Square or Circle, Orange Right, Green L,"
                                " Kick R or X"
                                               : "Red Left or Down, Yellow Up or Triangle, Blue Square or Circle, Green L,"
                                " Kick R or X";
    text = bt(text);
#ifndef __vita__
    if (getenv("GHV_ABOUTLOG")) {
        // tests: each option's help, none missing and none longer than its two lines
        static bool said;
        for (int o = 0; o < O_COUNT && !said; o++) {
            const char * a = about[o] ? about[o] : "";
            plat_log("about %d: %.1f lines \"%.40s\"", o, font_width(res.ui, a, 17) / (rw - 32), a);
        }
        said = true;
    }
#endif
    // what the option does, on up to two lines (upright: in the rows' own width, under them)
    float tw = font_width(res.ui, text, 20);
    if (up)
        draw_wrapped(text, rx + 6, 140 + ROWS * pitch + 14, 20,
                     opt == O_VENUE || opt == O_HIGHWAY || (opt >= O_PICK0 && opt <= O_PICK3) ? rw - 150 : rw - 12, 5, RGBA(200, 200, 200, 255));
    else {
        // (under the list, in its panel, past a hairline)
        gfx_rect(rx, 418, rw, 1, RGBA(255, 255, 255, 40));
        draw_wrapped(text, rx + 16, 426, 17, rw - 32, 2, RGBA(205, 200, 190, 255));
    }
    (void)tw;
    static const char * help[] = {"btn_left", "Change", "btn_l", "", "btn_r", "Tabs", "btn_circle", "Done"};
    static const char * const help_up[] = {"btn_left", "Change", "btn_l", "Previous page", "btn_r", "Next page", "btn_circle", "Done"};
    if (up)
        gfx_2d();
    help_bar(up ? help_up : help, 8);
    gfx_end();
}

// -------------------------------------------------------------------------------------------------------- career

// --------------------------------------------------------------------------------------------------------- players
// who's playing: Select on the main menu. Each has their own scores, favourites, settings, career, tour and streak.

static void player_reload(void)
{
    config_load();
    settings_in();
    career_load();
    achieve_load();
    STEP("tour_load");
    tour_load();
    STEP("after tour_load");
    songs_reload_player();
    songs_sort(cfg.sort);
    daily.loaded = false;
    view_stale = true;
    art_for = preview_for = -1;
}

// a player's title: an achievement of theirs they show on their card, by its id in title.txt ("" for their rank)
// (kept once read: the player card asked every frame, a file opened each time - on the Vita's card a slow one)
static char title_cache[460], title_cache_val[40];

static void player_title_get(int i, char * out, int size)
{
    char d[400], p[460];
    player_dir_of(i, d, sizeof(d));
    snprintf(p, sizeof(p), "%stitle.txt", d);
    if (!strcmp(p, title_cache)) {
        snprintf(out, (size_t)size, "%s", title_cache_val);
        return;
    }
    out[0] = 0;
    FILE * f = fopen(p, "r");
    if (f) {
        if (fgets(out, size, f))
            out[strcspn(out, "\r\n")] = 0;
        fclose(f);
    }
    snprintf(title_cache, sizeof(title_cache), "%s", p);
    snprintf(title_cache_val, sizeof(title_cache_val), "%s", out);
}

static void player_title_set(int i, const char * id)
{
    char d[400], p[460];
    player_dir_of(i, d, sizeof(d));
    snprintf(p, sizeof(p), "%stitle.txt", d);
    FILE * f = fopen(p, "w");
    if (f) {
        fprintf(f, "%s\n", id);
        fclose(f);
    }
    snprintf(title_cache, sizeof(title_cache), "%s", p);
    snprintf(title_cache_val, sizeof(title_cache_val), "%s", id);
}

// the title's words: the achievement's name, or the career rank when none is chosen (or it isn't theirs any more)
static const char * player_title_text(void)
{
    static char id[40];
    player_title_get(player_current(), id, sizeof(id));
    for (int k = 0; id[0] && k < achieve_count(); k++)
        if (!strcmp(achieve_get(k)->id, id) && achieve_has(k))
            return achieve_get(k)->name;
    int next;
    return career_rank(&next);
}

// another player's stars, read from their own career file (the loaded career is only the current player's)
static int player_stars_of(int i)
{
    char d[400], p[460], line[96];
    player_dir_of(i, d, sizeof(d));
    snprintf(p, sizeof(p), "%scareer.txt", d);
    FILE * f = fopen(p, "r");
    int stars = 0;
    if (f) {
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, "stars = %d", &stars) == 1)
                break;
        fclose(f);
    }
    return stars;
}

// after a delete: the current player may be someone else now
static void player_switch_force(void)
{
    player_select(player_current());
    player_reload();
}

static void player_switch(int i)
{
    if (i == player_current())
        return;
    player_select(i);
    player_reload();
    plat_log("player: %s", player_name(i));
}

static void player_named(const char * name)
{
    int i = player_add(name);
    if (i >= 0) {
        player_switch(i);
        players_row = i;
        char hi[64];
        snprintf(hi, sizeof(hi), "Hi, %s!", player_name(i));
        say(hi);
    } else
        say(player_count() >= PLAYER_MAX ? "That's as many players as there's room for" : "That name's taken");
}

// the cards' colours: two tones each, top and bottom
static const uint32_t player_tones[PLAYER_COLORS][2] = {
    {RGBA(230, 70, 60, 255), RGBA(140, 25, 30, 255)},   {RGBA(60, 140, 235, 255), RGBA(25, 60, 140, 255)},
    {RGBA(70, 200, 110, 255), RGBA(25, 110, 55, 255)},  {RGBA(250, 190, 50, 255), RGBA(170, 100, 20, 255)},
    {RGBA(170, 90, 230, 255), RGBA(85, 35, 140, 255)},  {RGBA(240, 120, 190, 255), RGBA(150, 45, 105, 255)},
    {RGBA(60, 205, 210, 255), RGBA(20, 110, 120, 255)}, {RGBA(150, 150, 160, 255), RGBA(70, 70, 80, 255)},
};

// each card's picture, loaded again whenever a picture changes
static Tex * pic_tex[PLAYER_MAX];
static int pic_tex_version = -1;

static Tex * player_tex(int i)
{
    if (pic_tex_version != player_picture_version()) {
        for (int k = 0; k < PLAYER_MAX; k++) {
            tex_free(pic_tex[k]);
            pic_tex[k] = NULL;
        }
        for (int k = 0; k < player_count(); k++) {
            char p[460];
            player_picture(k, p, sizeof(p));
            if (p[0])
                pic_tex[k] = tex_load(p, TEX_MIPMAP);
        }
        pic_tex_version = player_picture_version();
    }
    return i >= 0 && i < PLAYER_MAX ? pic_tex[i] : NULL;
}

// a player's card face: their picture, or their initial on their colour
static void draw_player_face(int i, float x, float top, float w, bool lit)
{
    const uint32_t * c = player_tones[player_color(i)];
    gfx_rect_grad(x - w / 2, top, w, w, c[0], c[1]);
    Tex * t = player_tex(i);
    if (t)
        gfx_sprite(&(Sprite){t, 0, 0, 1, 1, w, w}, x - w / 2, top, w, w, WHITE);
    else {
        char initial[2] = {player_name(i)[0], 0};
        if (initial[0] >= 'a' && initial[0] <= 'z')
            initial[0] -= 32;
        font_draw_shadow(TITLE_FONT, initial, x, top + w * 0.16f, w * 0.68f, lit ? WHITE : RGBA(170, 170, 170, 255),
                         ALIGN_CENTER);
    }
    if (!lit)
        gfx_rect(x - w / 2, top, w, w, RGBA(0, 0, 0, 90));
}

static int edit_player;     // whose card the edit screen has
static int pe_row;
static bool pe_delete_armed;

// The same on a phone held upright: everyone down the screen, a row each as wide as it is. (It was a strip of small cards across the middle, too small to hit)
static void players_upright(int n, int cards, float below)
{
    const float x = 257, w = 446, foot = SCREEN_H + below - plat_menu_pad() - 10, y0 = 72, gap = 10, rh = 96;
    menu_alone = true;
    menu_want0 = x, menu_want1 = x + w;
    gfx_2d_tall(below);
    stm_frame(x - 6, 4, w + 12, foot - 4, "Who's playing?");
    static int stars[PLAYER_MAX];
    static double stars_at = -1;
    if (stars_at != screen_t) {
        stars_at = screen_t;
        for (int i = 0; i < n && i < PLAYER_MAX; i++)
            stars[i] = player_stars_of(i);
    }
    int rows = (int)((foot - 12 - y0 + gap) / (rh + gap)), first;
    rows = rows < 1 ? 1 : rows;
    first = players_row - rows / 2;
    first = first > cards - rows ? cards - rows : first;
    first = first < 0 ? 0 : first;
    for (int i = first; i < cards && i < first + rows; i++) {
        const float y = y0 + (i - first) * (rh + gap), cx = x + 14 + (rh - 16) / 2, tx = x + 14 + rh;
        const bool on = i == players_row;
        tap_item(x + 6, y, w - 12, rh, i - players_row);
        stm_button(x + 6, y, w - 12, rh, "", on, 20);
        if (i < n) {
            draw_player_face(i, cx, y + 8, rh - 16, true);
            char up[64], t[64];
            upper(up, sizeof(up), player_name(i));
            font_draw_fit(TITLE_FONT, up, tx, y + 14, 36, w - rh - 40, WHITE, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%d stars", stars[i]);
            font_draw(res.ui, t, tx, y + 58, 20, RGBA(255, 215, 110, 255), ALIGN_LEFT);
            if (i == player_current())
                font_draw(res.ui, "last played", x + w - 22, y + 58, 18, RGBA(130, 230, 130, 255), ALIGN_RIGHT);
        } else {
            const uint32_t c = on ? WHITE : RGBA(190, 196, 210, 255);
            gfx_rect(cx - (rh - 16) / 2, y + 8, rh - 16, rh - 16, RGBA(40, 44, 56, 230));
            gfx_rect(cx - 3, y + rh * 0.29f, 6, rh * 0.42f, c);
            gfx_rect(cx - rh * 0.21f, y + rh / 2 - 3, rh * 0.42f, 6, c);
            font_draw_fit(TITLE_FONT, "ADD A PLAYER", tx, y + 30, 34, w - rh - 40, c, ALIGN_LEFT);
        }
    }
    gfx_2d();
}

static void players_screen(void)
{
    static float scroll;                // eases toward the chosen card
    int n = player_count(), cards = n < PLAYER_MAX ? n + 1 : n;   // the last card adds a player
    if (dl_typing) {
        kb_update();
        pressed = repeat = 0;
    }
    if (players_row >= cards)
        players_row = cards - 1;
    if ((repeat & (BTN_LEFT | BTN_UP)) && players_row > 0) {
        players_row--;
        ui_sound(SND_UI_MOVE);
    }
    if ((repeat & (BTN_RIGHT | BTN_DOWN)) && players_row < cards - 1) {
        players_row++;
        ui_sound(SND_UI_MOVE);
    }
    if ((pressed & BTN_SQUARE) && players_row < n) {
        ui_sound(SND_UI_SELECT);
        edit_player = players_row;
        pe_row = 0;
        pe_delete_armed = false;
        go(S_PLAYER_EDIT);
        return;
    }
    if ((pressed & BTN_TRIANGLE) && players_row < n) {
        // another colour for this player's card
        player_set_color(players_row, player_color(players_row) + 1);
        ui_sound(SND_UI_MOVE);
    }
    if (pressed & BTN_CROSS) {
        ui_sound(SND_UI_SELECT);
        if (players_row < n) {
            player_switch(players_row);
            players_from_title = false;
            go(S_MAIN);
            pressed = 0;
            return;
        }
        dl_typed[0] = 0;
        kb_apply = player_named;
        kb_title = "The new player's name";
        kb_library = false;
        dl_typing = true;
    } else if (pressed & (BTN_CIRCLE | BTN_SELECT)) {
        ui_sound(SND_UI_BACK);
        go(players_from_title ? S_TITLE : S_MAIN);
        players_from_title = false;
        return;
    }
    scroll += (players_row - scroll) * (1 - powf(0.75f, frame60()));
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(110, 110, 110, 255));
    float ubx, ubw;
    const float ub = portrait_menu && !dl_typing ? plat_menu_band(&ubx, &ubw) : 0;
    if (ub > 60) {
        players_upright(n, cards, ub);
        draw_toast();
        const char * help[] = {"btn_cross", players_row < n ? "Play" : "Add", "btn_circle", "Back", "btn_square", "Edit", "btn_triangle", "Colour"};
        help_bar(help, players_row < n ? 8 : 4);
        gfx_end();
        return;
    }
    gfx_rect_grad(0, 0, SCREEN_W, 160, RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 0));
    if (ui_new())
        banner("WHO'S PLAYING?");
    else
        font_draw_shadow(TITLE_FONT, "WHO'S PLAYING?", SCREEN_W / 2, 50, 52, RGBA(255, 225, 150, 255), ALIGN_CENTER);
    // the cards in a row, the chosen one bigger: all of them, as big as fits, and past six a row of six that moves on with it (the chosen one
    // was kept in the middle: five cards came out half a screen empty and the third cut by its edge)
    const int shown = cards < 6 ? cards : 6;
    const float wide = SCREEN_W - 80, gap = wide / shown < 210 ? wide / shown : 210, size = gap * 0.81f, cy = 270;
    static float row_at = -1;
    const int first = players_row - 3 < 0 ? 0 : players_row - 3 > cards - shown ? cards - shown : players_row - 3;
    row_at = row_at < 0 || screen_frames < 2 ? first : row_at + (first - row_at) * (1 - powf(0.75f, frame60()));
    if (first > 0)
        font_draw_shadow(res.ui, "<", 24, cy - 18, 34, RGBA(255, 210, 90, 255), ALIGN_CENTER);
    if (first + shown < cards)
        font_draw_shadow(res.ui, ">", SCREEN_W - 24, cy - 18, 34, RGBA(255, 210, 90, 255), ALIGN_CENTER);
    for (int i = 0; i < cards; i++) {
        const float x = SCREEN_W / 2 + (i - row_at - (shown - 1) / 2.0f) * gap;
        if (x < 40 || x > SCREEN_W - 40)
            continue;
        float d = fabsf(i - scroll), grow = d < 1 ? 1 + 0.18f * (1 - d) : 1;
        float w = size * grow, top = cy - w / 2;
        bool cur = i == players_row;
        uint32_t dim = cur ? WHITE : RGBA(170, 170, 170, 255);
        if (cur) {
            // a gold frame around the chosen one
            float b = 5;
            gfx_rect(x - w / 2 - b, top - b, w + 2 * b, w + 2 * b, RGBA(255, 210, 90, 255));
        }
        if (i < n) {
            draw_player_face(i, x, top, w, cur);
            font_draw_fit(res.ui, player_name(i), x, top + w + 14, cur ? 30 : 24, gap - 16,
                          cur ? RGBA(255, 236, 190, 255) : RGBA(200, 200, 200, 255), ALIGN_CENTER);
            // their stars, so the cards tell apart at a glance; who played last
            if (cur) {
                static int stars_for = -1, stars_n;
                if (stars_for != i) {
                    stars_for = i;
                    stars_n = player_stars_of(i);
                }
                char st[32];
                snprintf(st, sizeof(st), "%d stars", stars_n);
                font_draw(res.ui, st, x, top + w + 50, 18, RGBA(255, 215, 110, 255), ALIGN_CENTER);
            }
            if (i == player_current())
                font_draw(res.ui, "last played", x, top + w + (cur ? 72 : 50), 16, RGBA(130, 230, 130, 255), ALIGN_CENTER);
        } else {
            gfx_rect(x - w / 2, top, w, w, RGBA(40, 40, 48, 230));
            gfx_rect(x - 4, top + w * 0.25f, 8, w * 0.5f, dim);
            gfx_rect(x - w * 0.25f, top + w / 2 - 4, w * 0.5f, 8, dim);
            font_draw_fit(res.ui, "Add player", x, top + w + 14, cur ? 30 : 24, gap - 16,
                          cur ? RGBA(255, 236, 190, 255) : RGBA(200, 200, 200, 255), ALIGN_CENTER);
        }
    }
    draw_toast();
    if (dl_typing) {
        kb_draw();
    } else if (players_row < n) {
        static const char * help[] = {"btn_cross", "Play", "btn_left", "Choose", "btn_square", "Edit", "btn_triangle", "Colour",
                                      "btn_circle", "Back"};
        help_bar(help, 10);
    } else {
        static const char * help[] = {"btn_cross", "Add", "btn_left", "Choose", "btn_circle", "Back"};
        help_bar(help, 6);
    }
    gfx_end();
}

// ----------------------------------------------------------------------------------------------- editing a player
// Square on a card: the name, the colour, a picture (one of your songs' covers, one downloaded, or one of yours from
// the card's avatars folder), or the player gone.

enum { PE_NAME, PE_COLOR, PE_TITLE, PE_GH, PE_SONGS, PE_WEB, PE_CARD, PE_CLEAR, PE_DELETE, PE_ROWS };
static int pe_cover = -1, pe_card, pe_gh;
static char pe_ghs[48][64];                // the game's own Guitar Hero pictures (assets/avatars)
static int pe_gh_n = -1;
static Tex * pe_prev;                   // the picture the row offers, before it's taken
static char pe_prev_path[460];
static char pe_files[64][128];          // the avatars folder's pictures
static int pe_file_n = -1;
// album covers off Chorus: a search (typed), its covers, the one shown
#define PE_COVERS 40
static char pe_query[96], pe_cover_url[PE_COVERS][160], pe_cover_label[PE_COVERS][120];
static volatile int pe_cover_n, pe_search_state;    // 0 none yet, 1 searching, 2 done
static int pe_cv;

static void * pe_search_thread(void * arg)
{
    (void)arg;
    pe_cover_n = dl_cover_search(pe_query, pe_cover_url, pe_cover_label, PE_COVERS);
    pe_search_state = 2;
    return NULL;
}

static void pe_search(const char * text)
{
    if (pe_search_state == 1 || !text[0])
        return;
    snprintf(pe_query, sizeof(pe_query), "%s", text);
    pe_cover_n = pe_cv = 0;
    pe_search_state = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, pe_search_thread, NULL) != 0)
        pe_search_state = 2;
    else
        pthread_detach(t);
}

// the download: a worker fetches a cover into the preview file
static volatile int pe_web_state;       // 0 idle, 1 fetching, 2 ready, 3 failed
static char pe_web_url[200];
static int pe_web_shown = -1;           // which (style, seed) the preview is of

static void * pe_web_thread(void * arg)
{
    (void)arg;
    char * body = NULL, err[160];
    size_t len = 0;
    HttpReq r = {.url = pe_web_url, .stall_s = 15};
    int status = http_fetch(&r, &body, &len, err, sizeof(err));
    bool ok = status == 200 && len > 8 &&
              (!memcmp(body, "\x89PNG", 4) || ((unsigned char)body[0] == 0xFF && (unsigned char)body[1] == 0xD8));
    if (ok) {
        char p[460];
        snprintf(p, sizeof(p), "%stmp_cover.img", plat_data_dir());
        FILE * f = fopen(p, "wb");
        ok = f && fwrite(body, 1, len, f) == len;
        if (f)
            fclose(f);
    } else
        plat_log("avatar: %s answered %d %s", pe_web_url, status, err);
    free(body);
    pe_web_state = ok ? 2 : 3;
    return NULL;
}

static void pe_web_fetch(void)
{
    if (pe_web_state == 1)
        return;
    if (pe_cv >= pe_cover_n)
        return;
    snprintf(pe_web_url, sizeof(pe_web_url), "%s", pe_cover_url[pe_cv]);
    pe_web_state = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, pe_web_thread, NULL) != 0)
        pe_web_state = 3;
    else
        pthread_detach(t);
}

static void pe_show(const char * path)
{
    if (!strcmp(path, pe_prev_path) && pe_prev)
        return;
    tex_free(pe_prev);
    pe_prev = path[0] ? tex_load(path, TEX_MIPMAP) : NULL;
    snprintf(pe_prev_path, sizeof(pe_prev_path), "%s", path);
}

static void pe_list_gh(void)
{
    pe_gh_n = 0;
    char d[400];
    snprintf(d, sizeof(d), "%savatars", plat_asset_dir());
    DIR * dir = opendir(d);
    if (!dir)
        return;
    struct dirent * e;
    while ((e = readdir(dir)) && pe_gh_n < 48) {
        const char * x = strrchr(e->d_name, '.');
        if (x && !strcasecmp(x, ".jpg"))
            snprintf(pe_ghs[pe_gh_n++], sizeof(pe_ghs[0]), "%s", e->d_name);
    }
    closedir(dir);
    qsort(pe_ghs, pe_gh_n, sizeof(pe_ghs[0]), (int (*)(const void *, const void *))strcmp);
}

static void pe_list_files(void)
{
    pe_file_n = 0;
    char d[400];
    snprintf(d, sizeof(d), "%savatars", plat_data_dir());
    mkdir(d, 0777);
    DIR * dir = opendir(d);
    if (!dir)
        return;
    struct dirent * e;
    while ((e = readdir(dir)) && pe_file_n < 64) {
        const char * x = strrchr(e->d_name, '.');
        if (x && (!strcasecmp(x, ".png") || !strcasecmp(x, ".jpg") || !strcasecmp(x, ".jpeg")))
            snprintf(pe_files[pe_file_n++], sizeof(pe_files[0]), "%s", e->d_name);
    }
    closedir(dir);
}

// the next song (dir 1) or the one before with a cover
static void pe_next_cover(int dir)
{
    int n = songs_count();
    for (int k = 0; k < n; k++) {
        pe_cover = ((pe_cover < 0 ? (dir > 0 ? -1 : 0) : pe_cover) + dir + n) % n;
        char p[460];
        snprintf(p, sizeof(p), "%s/album.jpg", songs_get(pe_cover)->folder);
        struct stat st;
        if (stat(p, &st) == 0)
            return;
    }
    pe_cover = -1;
}

static bool pe_take_file(const char * path, bool normalise)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char * b = n > 0 && n < 16 * 1024 * 1024 ? malloc(n) : NULL;
    bool ok = b && fread(b, 1, n, f) == (size_t)n;
    fclose(f);
    if (ok && normalise) {
        // a picture of any size from the card: a 256x256 JPEG, as the song covers are
        char tmp[460];
        snprintf(tmp, sizeof(tmp), "%stmp_avatar.jpg", plat_data_dir());
        ok = songconv_cover(b, n, tmp);
        free(b);
        return ok && pe_take_file(tmp, false);
    }
    ok = ok && player_set_picture(edit_player, b, (int)n);
    free(b);
    return ok;
}

static void pe_renamed(const char * name)
{
    if (!player_rename(edit_player, name))
        say("That name's empty or taken");
}

static void player_edit_screen(void)
{
    int me = edit_player;
    if (me < 0 || me >= player_count()) {
        go(S_PLAYERS);
        return;
    }
    if (dl_typing) {
        kb_update();
        pressed = repeat = 0;
    }
    if (pe_file_n < 0)
        pe_list_files();
    if (pe_gh_n < 0)
        pe_list_gh();
    int was = pe_row;
    if (repeat & BTN_UP)
        pe_row = (pe_row + PE_ROWS - 1) % PE_ROWS;
    if (repeat & BTN_DOWN)
        pe_row = (pe_row + 1) % PE_ROWS;
    if (pe_row != was) {
        ui_sound(SND_UI_MOVE);
        pe_delete_armed = false;
    }
    int d = (repeat & BTN_LEFT) ? -1 : (repeat & BTN_RIGHT) ? 1 : 0;
    if (d) {
        ui_sound(SND_UI_MOVE);
        if (pe_row == PE_COLOR)
            player_set_color(me, player_color(me) + d);
        else if (pe_row == PE_TITLE) {
            // through the achievements this player has, and back to their rank
            char cur[40];
            player_title_get(me, cur, sizeof(cur));
            int n = achieve_count(), at = -1;
            for (int k = 0; k < n; k++)
                if (!strcmp(achieve_get(k)->id, cur))
                    at = k;
            for (int step = 0; step <= n; step++) {
                at += d;
                if (at < -1)
                    at = n - 1;
                if (at >= n)
                    at = -1;
                if (at == -1 || achieve_has(at))
                    break;
            }
            player_title_set(me, at < 0 ? "" : achieve_get(at)->id);
        }
        else if (pe_row == PE_GH && pe_gh_n > 0)
            pe_gh = (pe_gh + d + pe_gh_n) % pe_gh_n;
        else if (pe_row == PE_SONGS)
            pe_next_cover(d);
        else if (pe_row == PE_WEB && pe_cover_n > 0) {
            pe_cv = (pe_cv + d + pe_cover_n) % pe_cover_n;
            pe_web_shown = -1;
        } else if (pe_row == PE_CARD && pe_file_n > 0)
            pe_card = (pe_card + d + pe_file_n) % pe_file_n;
    }
    bool search_now = (pressed & BTN_TRIANGLE) && pe_row == PE_WEB;
    if ((pressed & BTN_CROSS) && pe_row == PE_WEB && pe_cover_n == 0 && pe_search_state != 1) {
        search_now = true;      // nothing found yet: X searches
        pressed &= ~BTN_CROSS;
    }
    if (search_now) {
        // a song, an artist or an album: its covers come back to browse
        ui_sound(SND_UI_SELECT);
        snprintf(dl_typed, sizeof(dl_typed), "%s", pe_query);
        kb_apply = pe_search;
        kb_title = "A song, artist or album";
        kb_library = false;
        dl_typing = true;
    }
    // what the row offers, in the preview
    char offer[460] = "";
    if (pe_row == PE_GH && pe_gh_n > 0)
        snprintf(offer, sizeof(offer), "%savatars/%s", plat_asset_dir(), pe_ghs[pe_gh % pe_gh_n]);
    else if (pe_row == PE_SONGS) {
        if (pe_cover < 0)
            pe_next_cover(1);
        if (pe_cover >= 0)
            snprintf(offer, sizeof(offer), "%s/album.jpg", songs_get(pe_cover)->folder);
    } else if (pe_row == PE_WEB) {
        int want = pe_search_state * 1000 + pe_cv;
        if (pe_cover_n > 0 && pe_web_shown != want && pe_web_state != 1) {
            pe_web_fetch();
            pe_web_shown = want;
        }
        if (pe_web_state == 2 && pe_cover_n > 0)
            snprintf(offer, sizeof(offer), "%stmp_cover.img", plat_data_dir());
    } else if (pe_row == PE_CARD && pe_file_n > 0)
        snprintf(offer, sizeof(offer), "%savatars/%s", plat_data_dir(), pe_files[pe_card % pe_file_n]);
    // a new download lands in the same file: load it again
    if (pe_row == PE_WEB && pe_web_state == 2 && pe_web_shown >= 0) {
        static int loaded = -1;
        if (loaded != pe_web_shown) {
            pe_prev_path[0] = 0;
            loaded = pe_web_shown;
        }
    }
    pe_show(offer);
    if (pressed & BTN_CROSS) {
        ui_sound(SND_UI_SELECT);
        bool ok = true;
        switch (pe_row) {
        case PE_NAME:
            snprintf(dl_typed, sizeof(dl_typed), "%s", player_name(me));
            kb_apply = pe_renamed;
            kb_title = "The player's name";
            kb_library = false;
            dl_typing = true;
            break;
        case PE_COLOR: player_set_color(me, player_color(me) + 1); break;
        case PE_GH:
        case PE_SONGS: ok = offer[0] && pe_take_file(offer, false); break;
        case PE_WEB: ok = pe_web_state == 2 && offer[0] && pe_take_file(offer, true); break;
        case PE_CARD: ok = offer[0] && pe_take_file(offer, true); break;
        case PE_CLEAR: player_clear_picture(me); break;
        case PE_DELETE:
            if (player_count() <= 1) {
                say("The last player can't go");
                break;
            }
            if (!pe_delete_armed) {
                pe_delete_armed = true;
                break;
            }
            {
                bool was_current = me == player_current();
                char gone[PLAYER_NAME + 16];
                snprintf(gone, sizeof(gone), "%s is gone", player_name(me));
                player_delete(me);
                if (was_current) {
                    // whoever's left first plays now
                    player_switch_force();
                }
                say(gone);
                pe_delete_armed = false;
                players_row = player_current();
                go(S_PLAYERS);
                return;
            }
        }
        if (!ok)
            say(pe_row == PE_WEB && pe_web_state == 1   ? "Still downloading, a moment"
                : pe_row == PE_WEB && pe_web_state != 2 ? bt("The download failed: {T} tries another")
                                                        : "That picture couldn't be used");
        else if (pe_row == PE_GH || pe_row == PE_SONGS || pe_row == PE_WEB || pe_row == PE_CARD)
            say("Picture set");
    } else if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        pe_delete_armed = false;
        pe_file_n = pe_gh_n = -1;
        tex_free(pe_prev);
        pe_prev = NULL;
        pe_prev_path[0] = 0;
        go(S_PLAYERS);
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(110, 110, 110, 255));
    banner("EDIT PLAYER");
    panel(30, 84, 560, 400);
#ifdef __vita__
#define PE_FILES_NAME "Picture from the card"
#else
#define PE_FILES_NAME "Picture from your files"
#endif
    char vals[PE_ROWS][96];
    static const char * const labels[PE_ROWS] = {"Name", "Colour", "Title", "Guitar Hero picture", "Picture from your songs",
                                                 "Download an album cover",
                                                 PE_FILES_NAME, "No picture", "Delete player"};
    snprintf(vals[PE_NAME], 96, "%s", player_name(me));
    snprintf(vals[PE_COLOR], 96, "< %d >", player_color(me) + 1);
    {
        char cur[40];
        player_title_get(me, cur, sizeof(cur));
        const char * tn = "Career rank";
        for (int k = 0; cur[0] && k < achieve_count(); k++)
            if (!strcmp(achieve_get(k)->id, cur))
                tn = achieve_get(k)->name;
        snprintf(vals[PE_TITLE], 96, "< %s >", tn);
    }
    if (pe_gh_n > 0)
        snprintf(vals[PE_GH], 96, "< %d of %d >", pe_gh % pe_gh_n + 1, pe_gh_n);
    else
        snprintf(vals[PE_GH], 96, "none");
    snprintf(vals[PE_SONGS], 96, "%s", pe_cover >= 0 ? songs_get(pe_cover)->name : "no covers");
    if (pe_search_state == 1)
        snprintf(vals[PE_WEB], 96, "searching...");
    else if (pe_cover_n > 0)
        snprintf(vals[PE_WEB], 96, "< %d of %d >", pe_cv + 1, pe_cover_n);
    else
        snprintf(vals[PE_WEB], 96, "%s", pe_search_state == 2 ? bt(touch_only ? "none found: tap" : "none found: {T}") : bt_press(" to search"));
    snprintf(vals[PE_CARD], 96, "%s", pe_file_n > 0 ? pe_files[pe_card % pe_file_n] : "none yet");
    snprintf(vals[PE_CLEAR], 96, "%s", "");
    snprintf(vals[PE_DELETE], 96, "%s", pe_delete_armed ? bt_press(" again to delete") : "");
    for (int i = 0; i < PE_ROWS; i++) {
        float y = 96 + i * 43;
        bool cur = i == pe_row;
        tap_item(44, y - 4, 532, 42, i - pe_row);
        if (cur)
            select_bar(44, y - 4, 532, 40, WHITE);
        uint32_t col = i == PE_DELETE ? RGBA(255, 140, 120, 255) : cur ? RGBA(255, 230, 150, 255) : RGBA(215, 205, 195, 255);
        font_draw_shadow(res.ui, labels[i], 60, y + 6, 24, col, ALIGN_LEFT);
        if (i == PE_COLOR) {                    // (the colour itself: its number said nothing)
            const uint32_t * tone = player_tones[player_color(me)];
            gfx_rect(455, y + 7, 40, 20, RGBA(0, 0, 0, 160));
            gfx_rect_grad(457, y + 9, 36, 16, tone[0], tone[1]);
        }
        font_draw_fit(res.ui, vals[i], 562, y + 9, 20, 230, cur ? RGBA(255, 236, 190, 255) : RGBA(180, 180, 185, 255),
                      ALIGN_RIGHT);
    }
    // the card as it is, and what the row offers
    menu_first = 490;
    menu_sec[0] = 600, menu_sec[1] = 940, menu_sec[2] = 90;
    menu_sec[3] = pe_row == PE_GH || pe_row == PE_SONGS || pe_row == PE_WEB || pe_row == PE_CARD ? 500 : 330;
    draw_player_face(me, 770, 100, 170, true);
    font_draw_fit(res.ui, player_name(me), 770, 280, 28, 300, RGBA(255, 236, 190, 255), ALIGN_CENTER);
    if (pe_row == PE_GH || pe_row == PE_SONGS || pe_row == PE_WEB || pe_row == PE_CARD) {
        font_draw(res.ui, "Picture:", 650, 330, 18, RGBA(180, 180, 185, 255), ALIGN_LEFT);
        if (pe_prev)
            gfx_sprite(&(Sprite){pe_prev, 0, 0, 1, 1, 120, 120}, 770 - 60, 350, 120, 120, WHITE);
        else
            font_draw(res.ui, pe_row == PE_WEB && (pe_web_state == 1 || pe_search_state == 1) ? "downloading..."
                              : pe_row == PE_WEB && pe_cover_n == 0                       ? "search for a song"
                              : pe_row == PE_WEB                                          ? "couldn't download"
                                                                                          : "-",
                      770, 400, 20, RGBA(200, 200, 205, 255), ALIGN_CENTER);
        if (pe_row == PE_WEB && pe_cover_n > 0)
            font_draw_fit(res.ui, pe_cover_label[pe_cv], 770, 476, 16, 330, RGBA(220, 215, 205, 255), ALIGN_CENTER);
        if (pe_row == PE_CARD && pe_file_n <= 0)
        {
            char where[500];
#ifdef __vita__
            snprintf(where, sizeof(where), "ux0:data/ghvita/avatars");
#else
            snprintf(where, sizeof(where), "%savatars", plat_data_dir());
#endif
            font_draw(res.ui, "Put PNG or JPEG pictures in", 770, 432, 16, RGBA(200, 200, 205, 255), ALIGN_CENTER);
            font_draw_shrink(res.ui, where, 770, 454, 16, 0.6f, 340, RGBA(255, 236, 190, 255), ALIGN_CENTER);
        }
    }
    draw_toast();
    if (dl_typing) {
        kb_draw();
    } else if (pe_row == PE_WEB) {
        static const char * help[] = {"btn_cross", "Use it", "btn_left", "Browse", "btn_triangle", "Search", "btn_circle", "Back"};
        help_bar(help, 8);
    } else if (pe_row == PE_GH || pe_row == PE_SONGS || pe_row == PE_CARD) {
        static const char * help[] = {"btn_cross", "Use it", "btn_left", "Browse", "btn_circle", "Back"};
        help_bar(help, 6);
    } else {
        static const char * help[] = {"btn_cross", "Choose", "btn_up", "Move", "btn_circle", "Back"};
        help_bar(help, 6);
    }
    gfx_end();
}

// a setlist's end: how the whole gig went
static void gigdone_screen(void)
{
    if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
        ui_sound(SND_UI_SELECT);
        memset(&gig, 0, sizeof(gig));
        go(from_list());
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_over(true, true);
    gfx_2d();
    if (ui_new())
        menu_back(WHITE);
    else {
        draw_background(res.bg_results, WHITE);
        gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 90));
    }
    panel(140, 40, 680, 440);
    font_draw_shadow(TITLE_FONT, "GIG COMPLETE!", SCREEN_W / 2, 58, 52, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    char t[128];
    float a = (float)((now_s - screen_t) / 1.2);
    a = a > 1 ? 1 : a;
    snprintf(t, sizeof(t), "%s", commas((long long)(gig.score * (1 - (1 - a) * (1 - a)))));
    font_draw_shadow(TITLE_FONT, t, SCREEN_W / 2, 124, 60, WHITE, ALIGN_CENTER);
    struct { const char * k; char v[96]; } rows[5];
    rows[0].k = "Songs played";
    snprintf(rows[0].v, 96, "%d", gig.songs);
    rows[1].k = "Stars";
    snprintf(rows[1].v, 96, "%d", gig.stars);
    rows[2].k = "Notes hit";
    snprintf(rows[2].v, 96, "%d%%  (%d / %d)", gig.total ? gig.hit * 100 / gig.total : 0, gig.hit, gig.total);
    rows[3].k = "Full combos";
    snprintf(rows[3].v, 96, "%d", gig.fcs);
    rows[4].k = "Best song";
    snprintf(rows[4].v, 96, "%s", gig.best[0] ? gig.best : "-");
    for (int i = 0; i < 5; i++) {
        float y = 214 + i * 40;
        font_draw_shadow(res.ui, rows[i].k, 190, y, 28, RGBA(220, 210, 200, 255), ALIGN_LEFT);
        font_draw_fit(res.ui, rows[i].v, 770, y, 28, 380, RGBA(255, 236, 190, 255), ALIGN_RIGHT);
    }
    static const char * help[] = {"btn_cross", "Continue"};
    help_bar(help, 2);
    gfx_end();
}

#if defined(__vita__)
#define PASS_IT "PASS THE VITA!"
#elif defined(__ANDROID__)
#define PASS_IT "PASS THE PHONE!"
#else
#define PASS_IT "NEXT PLAYER!"
#endif

// FACE-OFF: the hand-over (who plays next) and the verdict
static void faceoff_screen(void)
{
    Song * s = songs_get(sel);
    int n = player_count();
    if (faceoff == 2) {
        if (repeat & (BTN_LEFT | BTN_RIGHT)) {
            int d = repeat & BTN_LEFT ? -1 : 1;
            do
                faceoff_pick = (faceoff_pick + d + n) % n;
            while (faceoff_pick == faceoff_p[0] && n > 1);
            ui_sound(SND_UI_MOVE);
        }
        if ((pressed & BTN_CROSS) && s) {
            ui_sound(SND_UI_SELECT);
            faceoff_p[1] = faceoff_pick;
            player_switch(faceoff_pick);
            if (game_start(s, faceoff_part, faceoff_diff)) {
                faceoff = 3;
                practicing = false;
                game_set_autoplay(autoplay);
                go(S_PLAY);
                return;
            }
        }
    } else if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
        // the verdict's read: back to the first player and the list
        ui_sound(SND_UI_SELECT);
        player_switch(faceoff_p[0]);
        faceoff = 0;
        go(from_list());
        return;
    }
    if (faceoff == 2 && (pressed & BTN_CIRCLE)) {
        ui_sound(SND_UI_BACK);
        faceoff = 0;
        go(from_list());
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    banner("FACE-OFF");
    char t[120];
    if (faceoff == 2) {
        font_draw_shadow(TITLE_FONT, PASS_IT, SCREEN_W / 2, 96, 46, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        snprintf(t, sizeof(t), "%s scored %s. Who's taking them on?", player_name(faceoff_p[0]), commas(faceoff_r[0].score));
        font_draw_fit(res.ui, t, SCREEN_W / 2, 152, 24, 820, WHITE, ALIGN_CENTER);
        draw_player_face(faceoff_pick, SCREEN_W / 2, 196, 170, true);
        snprintf(t, sizeof(t), "<  %s  >", player_name(faceoff_pick));
        font_draw_shadow(TITLE_FONT, t, SCREEN_W / 2, 378, 36, RGBA(255, 236, 190, 255), ALIGN_CENTER);
        static const char * help[] = {"btn_cross", "Play", "btn_left", "Choose", "btn_circle", "Call it off"};
        help_bar(help, 6);
    } else {
        // the verdict: both cards, both scores, the winner crowned
        int win = faceoff_r[0].score == faceoff_r[1].score ? -1 : faceoff_r[0].score > faceoff_r[1].score ? 0 : 1;
        font_draw_shadow(TITLE_FONT, win < 0 ? "A DRAW!" : "WINNER!", SCREEN_W / 2, ui_new() ? 90 : 98, 42,
                         RGBA(255, 220, 140, 255), ALIGN_CENTER);
        for (int k = 0; k < 2; k++) {
            float x = SCREEN_W / 2 + (k ? 210 : -210);
            const Result * r = &faceoff_r[k];
            float sz = win == k ? 170 : 140;
            if (win == k)
                gfx_rect(x - sz / 2 - 6, 150 - 6, sz + 12, sz + 12, RGBA(255, 210, 90, 255));
            draw_player_face(faceoff_p[k], x, 150, sz, win != 1 - k);
            font_draw_shadow(TITLE_FONT, player_name(faceoff_p[k]), x, 150 + sz + 12, 32,
                             win == k ? RGBA(255, 220, 140, 255) : RGBA(210, 205, 195, 255), ALIGN_CENTER);
            snprintf(t, sizeof(t), "%s", commas(r->score));
            font_draw_shadow(TITLE_FONT, t, x, 150 + sz + 48, 34, WHITE, ALIGN_CENTER);
            int pct = r->notes_total ? r->notes_hit * 100 / r->notes_total : 0;
            snprintf(t, sizeof(t), "%d%%   streak %d%s", pct, r->best_streak, r->fc ? "   FC" : "");
            font_draw(res.ui, t, x, 150 + sz + 88, 20, RGBA(210, 205, 195, 255), ALIGN_CENTER);
        }
        font_draw_shadow(TITLE_FONT, "VS", SCREEN_W / 2, 220, 40, RGBA(255, 120, 90, 255), ALIGN_CENTER);
        static const char * help[] = {"btn_cross", "Done"};
        help_bar(help, 2);
    }
    gfx_end();
}

// the career's other pages: the achievements, fourteen to a page
static int career_page;

static void achievements_draw(int page)
{
    banner("ACHIEVEMENTS");
    panel(40, 84, 880, 400);
    char t[64];
    snprintf(t, sizeof(t), "%d of %d", achieve_unlocked(), achieve_count());
    font_draw_shadow(res.ui, t, SCREEN_W - 50, 40, 26, RGBA(255, 215, 110, 255), ALIGN_RIGHT);
    for (int k = 0; k < 14; k++) {
        int i = page * 14 + k;
        const Achievement * a = achieve_get(i);
        if (!a)
            break;
        bool got = achieve_has(i);
        float x = 70 + (k / 7) * 430, y = 104 + (k % 7) * 52;
        gfx_rect(x, y + 4, 34, 34, got ? RGBA(255, 200, 70, 255) : RGBA(60, 60, 66, 255));
        if (got) {
            // a tick
            gfx_rect(x + 7, y + 20, 8, 5, RGBA(80, 45, 0, 255));
            gfx_rect(x + 12, y + 12, 5, 13, RGBA(80, 45, 0, 255));
            gfx_rect(x + 15, y + 10, 13, 5, RGBA(80, 45, 0, 255));
        }
        font_draw_fit(res.ui, a->name, x + 46, y, 24, 360, got ? RGBA(255, 236, 190, 255) : RGBA(170, 170, 175, 255),
                      ALIGN_LEFT);
        font_draw_fit(res.ui, a->how, x + 46, y + 25, 17, 360, got ? RGBA(210, 205, 195, 255) : RGBA(130, 130, 135, 255),
                      ALIGN_LEFT);
    }
}

static void career_screen(void)
{
    int pages = 1 + (achieve_count() + 13) / 14;
    if (pressed & BTN_R && career_page < pages - 1) {
        career_page++;
        ui_sound(SND_UI_MOVE);
    }
    if (pressed & BTN_L && career_page > 0) {
        career_page--;
        ui_sound(SND_UI_MOVE);
    }
    if (pressed & (BTN_CIRCLE | BTN_CROSS)) {
        ui_sound(SND_UI_BACK);
        go(S_MAIN);
        menu_index = 8;             // back on CAREER (M_CAREER)
        career_page = 0;
        return;
    }
    if (career_page > 0) {
        gfx_begin(0, 0, 0);
        gfx_2d();
        menu_back(RGBA(170, 170, 170, 255));
        achievements_draw(career_page - 1);
        static const char * help[] = {"btn_l", "Back a page", "btn_r", "Next page", "btn_circle", "Back"};
        help_bar(help, 6);
        gfx_end();
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(170, 170, 170, 255));
    banner("CAREER");
    if (portrait_menu)
        menu_want0 = 122, menu_want1 = 838;     // (held upright: its panel across the screen)
    panel(110, 96, 740, 356);
    int next;
    const char * rank = career_rank(&next);
    font_draw_shadow(TITLE_FONT, rank, SCREEN_W / 2, 106, 44, ui_new() ? WHITE : RGBA(255, 215, 110, 255), ALIGN_CENTER);
    char line[96];
    if (next)
        snprintf(line, sizeof(line), "%d stars  -  next title at %d", career.stars, next);
    else
        snprintf(line, sizeof(line), "%d stars", career.stars);
    font_draw(res.ui, line, SCREEN_W / 2, 154, 24, RGBA(220, 215, 205, 255), ALIGN_CENTER);
    int medals[4];
    medal_totals(medals);
    for (int m = MEDAL_GOLD, k = 0; m >= MEDAL_BRONZE; m--, k++) {
        // gold, silver, bronze: how many charts have each
        snprintf(line, sizeof(line), "%d", medals[m]);
        if (ui_new()) {
            // in the header's right end, as the song list's count (they floated under it, off the frame's grid)
            float x = SCREEN_W - 44 - (2 - k) * 78 - 52 - (touch_only && !portrait_menu ? 100 : 0);     // (clear of BACK)
            draw_medal(m, x, 46, 12);
            font_draw(res.display, line, x + 18, 31, 30, medal_cols[m], ALIGN_LEFT);
            continue;
        }
        float x = SCREEN_W - 300 + k * 92 - (touch_only && !portrait_menu ? 100 : 0);     // (they lay on the title's ribbon)
        draw_medal(m, x, 50, 12);
        font_draw_shadow(res.ui, line, x + 18, 38, 24, medal_cols[m], ALIGN_LEFT);
    }
    int fav = 0;
    for (int i = 1; i < PART_COUNT; i++)
        if (career.part_plays[i] > career.part_plays[fav])
            fav = i;
    struct {
        const char * label;
        char value[48];
    } rows[9];
    rows[0].label = "Songs finished";
    snprintf(rows[0].value, 48, "%d of %d played", career.finished, career.plays);
    rows[1].label = "Full combos";
    snprintf(rows[1].value, 48, "%d", career.full_combos);
    rows[2].label = "Notes hit";
    snprintf(rows[2].value, 48, "%s %s %s", commas(career.notes_hit), tr("of"), commas(career.notes_total));
    rows[3].label = "Accuracy";
    snprintf(rows[3].value, 48, "%.1f%%", career.notes_total ? career.notes_hit * 100.0 / career.notes_total : 0.0);
    rows[4].label = "Best streak";
    snprintf(rows[4].value, 48, "%s", commas(career.best_streak));
    rows[5].label = "Best score";
    snprintf(rows[5].value, 48, "%s", commas(career.best_score));
    rows[6].label = "Time on stage";
    snprintf(rows[6].value, 48, "%lld h %02lld min", career.seconds / 3600, career.seconds / 60 % 60);
    rows[7].label = "Plays most";
    snprintf(rows[7].value, 48, "%s", career.plays ? part_name(fav) : "-");
    rows[8].label = "Battles won";
    snprintf(rows[8].value, 48, "%d of %d", career.battles_won, career.battles_won + career.battles_lost);
    for (int i = 0; i < 9; i++) {
        float y = 184 + i * 28;
        font_draw(res.ui, rows[i].label, 170, y, 26, RGBA(220, 210, 200, 255), ALIGN_LEFT);
        font_draw(res.ui, rows[i].value, 790, y, 26, RGBA(255, 236, 190, 255), ALIGN_RIGHT);
    }
    static const char * help[] = {"btn_r", "Achievements", "btn_circle", "Back"};
    help_bar(help, 4);
    gfx_end();
}

// what changed in this build, shown once the first time it starts (or after an update)
// ROCKERS: who's in the band and how they look. A tab each (the singer, the guitarist, the bassist, the drummer), and on
// each: which of Stage Dive's it is (their faces to tap, "?" a different one every song, or MY ROCKER, your own), their
// clothes' colour, their hair's dye, their instrument's colour (the guitar, the bass, the kit, the mic stand), a look
// made up at random, and back to their own. Your own rocker (Create-a-Rocker) is made of anyone's parts: their name,
// whose moves they have, a head, hair, a top, arms and hands, legs, shoes and an instrument from any of them, and a
// colour each (and a skin tone). The one being dressed stands on the right playing, turned with a finger or the right
// stick. Every choice is a thing to tap; on buttons, up and down choose the row, left and right change it, L and R the
// member
static int own_role;                    // whose own rocker the keyboard's naming

static void own_named(const char * text)
{
    if (text && text[0])
        snprintf(cfg.rocker_name[own_role], sizeof(cfg.rocker_name[own_role]), "%.23s", text);
}

// a model's name as a person reads it: "Guitarist 3", "Singer 1"
static void model_label(const char * name, char * out, size_t size)
{
    static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"}, * say[4] = {"Drummer", "Singer", "Guitarist", "Bassist"};
    if (!name || !name[0]) {
        snprintf(out, size, "Their own");
        return;
    }
    const char * us = strchr(name, '_'), * wt = res_band_title(name);
    if (wt) {
        snprintf(out, size, "%s", wt);      // World Tour's own rocker: their name
        return;
    }
    for (int i = 0; i < 4; i++)
        if (!strncmp(name, roles[i], strlen(roles[i]))) {
            snprintf(out, size, "%s %d", say[i], us ? atoi(us + 1) : 1);
            return;
        }
    snprintf(out, size, "%s", name);
}

// whose face it is, by the person: World Tour's cast look the same whatever they play
static const char * face_who(int i)
{
    const char * u = strchr(res.band_names[i], '_');
    return res.band_disc[i] && u ? u + 1 : res.band_names[i];
}

static void rockers_screen(void)
{
    static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    static const char * tabs[4] = {"SINGER", "GUITARIST", "BASSIST", "DRUMMER"};
    static const char * inst_names[4] = {"Drum kit", "Mic stand", "Guitar", "Bass"};
    static const char * dye_names[10] = {"their own", "blonde", "red", "ginger", "blue", "pink", "green", "purple",
                                         "platinum", "jet black"};
    static const uint8_t dye_rgb[10][3] = {{0, 0, 0}, {236, 196, 112}, {196, 34, 28}, {212, 104, 40}, {40, 96, 236},
                                           {244, 88, 184}, {56, 204, 84}, {136, 60, 212}, {236, 236, 242}, {26, 26, 32}};
    static const uint8_t skin_rgb[6][3] = {{0, 0, 0}, {255, 226, 210}, {238, 192, 158}, {200, 146, 104}, {146, 96, 62}, {92, 60, 40}};
    static const int order[4] = {1, 2, 3, 0};           // the tabs' members: singer, guitarist, bassist, drummer
    enum { RK_WHO, RK_CLOTHES, RK_HAIR, RK_INST, RK_RANDOM, RK_RESET, RK_ROWS };
    // your own rocker's rows, under the faces (scrolling): its name, whose moves, the parts, the colours, two buttons
    enum { OW_NAME, OW_MOVES, OW_PART0, OW_COL0 = OW_PART0 + ROCK_KINDS, OW_BUTTONS = OW_COL0 + ROCK_KINDS, OW_ROWS };
    static const char * part_names[ROCK_KINDS] = {"Head", "Hair", "Top", "Arms & hands", "Legs", "Shoes", NULL};
    static const char * col_names[ROCK_KINDS] = {"Skin tone", "Hair colour", "Top colour", "Gloves colour", "Legs colour",
                                                  "Shoes colour", NULL};
    enum { K_TAB = 100, K_WHO = 200, K_CLOTHES = 300, K_HAIR = 400, K_INST = 500, K_RANDOM = 600, K_RESET = 601,
           K_OWN = 700, K_LEFT = 800, K_RIGHT = 900, K_SWATCH = 1000 };
    static int tab, row, orow;          // row: Stage Dive's rows (0 the faces); orow: your own rocker's (-1 the faces)
    static int obutton;                 // your own rocker's buttons: 0 SURPRISE ME, 1 START AGAIN
    static float spin, spin_v, drag_x, oscroll;
    static int drag_id = -1;
    static bool dragging;
    static double last_t, changed_t;
    // what the preview shows: the look as it was a moment ago (a model's made again for each change, which takes a Vita a
    // moment: stepping through colours made one for each)
    static int shown_look[4] = {-1, -1, -1, -1};
    static char shown_name[4][BAND_NAME];
    // the models whose parts are known (the bake's .b3k): what your own rocker's parts come from
    static int parts_of[BAND_MAX], parts_n = -1;
    if (parts_n < 0) {
        parts_n = 0;
        for (int i = 0; i < res.band_count && parts_n < BAND_MAX; i++)
            if (band3d_has_kinds(res.band_names[i]))
                parts_of[parts_n++] = i;
    }
    float dt = (float)fmin(fmax(now_s - last_t, 0), 0.1);
    last_t = now_s;
    int key = tapped_key;
    tapped_key = -1;
    if (dl_typing) {
        kb_update();                    // (naming your rocker)
        pressed = repeat = 0;
        key = -1;
    }

    // a finger that lands on the one being dressed turns them round (it isn't a step through the rows meanwhile).
    // Once a frame (held upright, the screen's drawn a second time, under its rows)
    if (tap_frozen)
        ;
    else if (pad.ntouch > 0) {
        float tx = pad.touch_x[0], ty = pad.touch_y[0];
        if (pad.touch_id[0] != drag_id) {
            drag_id = pad.touch_id[0];
            dragging = tx > 540 && ty > 96 && ty < SCREEN_H - 46;
            drag_x = tx;
            spin_v = 0;
        } else if (dragging) {
            float d = (tx - drag_x) * 0.012f;
            spin += d;
            spin_v = dt > 0 ? d / dt : 0;
            drag_x = tx;
        }
    } else {
        drag_id = -1;
        dragging = false;
    }
    if (dragging) {
        pressed &= ~(BTN_LEFT | BTN_RIGHT | BTN_UP | BTN_DOWN);
        repeat &= ~(BTN_LEFT | BTN_RIGHT | BTN_UP | BTN_DOWN);
    } else if (!tap_frozen) {
        spin += spin_v * dt;            // let go: it carries on round, slowing
        spin_v *= expf(-2.5f * dt);
    }
    if (fabsf(pad.rx) > 0.25f && !tap_frozen)
        spin += pad.rx * 2.6f * dt;     // the right stick turns them too

    // the member
    int was_tab = tab;
    if (pressed & BTN_L)
        tab = (tab + 3) % 4;
    if (pressed & BTN_R)
        tab = (tab + 1) % 4;
    if (key >= K_TAB && key < K_TAB + 4)
        tab = key - K_TAB;
    if (tab != was_tab)
        ui_sound(SND_UI_MOVE);
    int r = order[tab & 3], found[BAND_MAX], cnt = 0, cur = 0;
    size_t len = strlen(roles[r]);
    for (int i = 0; i < res.band_count && cnt < BAND_MAX; i++)
        if (strncmp(res.band_names[i], roles[r], len) == 0 && (!res.band_names[i][len] || res.band_names[i][len] == '_')) {
            found[cnt++] = i;
            if (strcmp(res.band_names[i], cfg.band_pick[r]) == 0)
                cur = cnt;
        }
    // their faces, the first time: one a frame, from the chosen one out, while nothing's being pressed
    static double hands_off;
    if (pressed || repeat || pad.ntouch > 0 || tab != was_tab)
        hands_off = now_s;
    int faces_left = 0, face_next = -1;
    for (int i = 0; i < cnt && faces_can(); i++)
        if (!face_known(face_who(found[i]))) {
            faces_left++;
            if (face_next < 0 || abs(i + 1 - cur) < abs(face_next + 1 - cur))
                face_next = i;
        }
    if (faces_left && now_s - hands_off > 0.4 && !tap_frozen)
        face_take(face_who(found[face_next]), res.band_names[found[face_next]]);
    // (every one of them: World Tour's whole cast plays each role it may, a row that scrolls)
    bool own = !strcmp(cfg.band_pick[r], "custom");
    if (own)
        cur = cnt + 1;                  // the faces: "?", Stage Dive's, MY ROCKER
    bool changed = false;

    // the faces' row: on both pages
    int pick_who = -1;
    if (key >= K_WHO && key <= K_WHO + cnt + 1)
        pick_who = key - K_WHO;
    bool on_faces = own ? orow < 0 : row == RK_WHO;
    int step = (repeat & BTN_RIGHT ? 1 : 0) - (repeat & BTN_LEFT ? 1 : 0);
    bool act = (pressed & BTN_CROSS) != 0;
    if (on_faces && (step || act))
        pick_who = (cur + (step ? step : 1) + cnt + 2) % (cnt + 2);
    if (pick_who >= 0) {
        if (pick_who == cnt + 1) {
            if (!own) {
                // your own rocker: started from whoever's picked (or the first), their own parts and colours
                if (!cfg.rocker_moves[r][0]) {
                    const char * from = cur >= 1 && cur <= cnt ? res.band_names[found[cur - 1]] : cnt ? res.band_names[found[0]] : "";
                    snprintf(cfg.rocker_moves[r], sizeof(cfg.rocker_moves[r]), "%s", from);
                    memset(cfg.rocker_part[r], 0, sizeof(cfg.rocker_part[r]));
                    memset(cfg.rocker_col[r], 0, sizeof(cfg.rocker_col[r]));
                    static const char * mine[4] = {"My drummer", "My singer", "My guitarist", "My bassist"};
                    snprintf(cfg.rocker_name[r], sizeof(cfg.rocker_name[r]), "%s", mine[r]);
                }
                snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "custom");
                changed = true;
            }
        } else if (pick_who != cur || own) {
            snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", pick_who ? res.band_names[found[pick_who - 1]] : "");
            changed = true;
        }
        own = !strcmp(cfg.band_pick[r], "custom");
        cur = own ? cnt + 1 : pick_who;
        if (own)
            orow = -1;
        else
            row = RK_WHO;
        step = 0;
        act = false;
    }

    if (own) {
        // ---- your own rocker's rows
        int nrows = OW_ROWS;
        if (repeat & BTN_UP) {
            orow = orow <= -1 ? nrows - 1 : orow - 1;
            ui_sound(SND_UI_MOVE);
        }
        if (repeat & BTN_DOWN) {
            orow = orow >= nrows - 1 ? -1 : orow + 1;
            ui_sound(SND_UI_MOVE);
        }
        if (key >= K_OWN && key < K_OWN + nrows)
            orow = key - K_OWN, act = key - K_OWN == OW_NAME;
        if (key >= K_LEFT && key < K_LEFT + nrows)
            orow = key - K_LEFT, step = -1;
        if (key >= K_RIGHT && key < K_RIGHT + nrows)
            orow = key - K_RIGHT, step = 1;
        int swatch = -1;
        if (key >= K_SWATCH && key < K_SWATCH + nrows * 16)
            orow = (key - K_SWATCH) / 16, swatch = (key - K_SWATCH) % 16;
        if (key == K_RANDOM || key == K_RESET) {
            orow = OW_BUTTONS;
            obutton = key == K_RESET;
            act = true;
        }
        if (orow == OW_BUTTONS && step) {
            obutton ^= 1;
            step = 0;
            ui_sound(SND_UI_MOVE);
        }
        if (act && orow >= OW_MOVES && orow < OW_BUTTONS)
            step = 1;
        if (act && orow == OW_NAME && !dl_typing) {
            own_role = r;
            snprintf(dl_typed, sizeof(dl_typed), "%s", cfg.rocker_name[r]);
            kb_apply = own_named;
            kb_title = "Your rocker's name";
            kb_library = false;
            dl_typing = true;
            ui_sound(SND_UI_SELECT);
        }
        if (orow == OW_MOVES && step) {
            int at = 0;
            for (int i = 0; i < cnt; i++)
                if (!strcmp(res.band_names[found[i]], cfg.rocker_moves[r]))
                    at = i;
            at = (at + step + cnt) % (cnt ? cnt : 1);
            if (cnt)
                snprintf(cfg.rocker_moves[r], sizeof(cfg.rocker_moves[r]), "%s", res.band_names[found[at]]);
            changed = true;
        }
        if (orow >= OW_PART0 && orow < OW_COL0 && step) {
            // a part from anyone (the instrument: from their own kind of player), or their own (the moves' own)
            int k = orow - OW_PART0, list[BAND_MAX + 1], n = 0, at = 0;
            list[n++] = -1;
            for (int i = 0; i < parts_n; i++)
                if (k != ROCK_INST || !strncmp(res.band_names[parts_of[i]], roles[r], len))
                    list[n++] = parts_of[i];
            for (int i = 1; i < n; i++)
                if (!strcmp(res.band_names[list[i]], cfg.rocker_part[r][k]))
                    at = i;
            at = (at + step + n) % n;
            snprintf(cfg.rocker_part[r][k], 16, "%s", list[at] < 0 ? "" : res.band_names[list[at]]);
            changed = true;
        }
        if (orow >= OW_COL0 && orow < OW_BUTTONS && (step || swatch >= 0)) {
            int k = orow - OW_COL0, n = k == ROCK_HEAD ? 6 : k == ROCK_HAIR ? 10 : 11;
            int v = swatch >= 0 ? swatch : (cfg.rocker_col[r][k] + step + n) % n;
            if (v < n && v != cfg.rocker_col[r][k]) {
                cfg.rocker_col[r][k] = v;
                changed = true;
            }
        }
        bool random = (pressed & BTN_SQUARE) || (act && orow == OW_BUTTONS && obutton == 0);
        bool again = (pressed & BTN_TRIANGLE) || (act && orow == OW_BUTTONS && obutton == 1);
        if (random) {
            // a rocker made up: anyone's moves, anyone's parts (their own about a third of the time), any colours,
            // their own skin and hair colour as often as not
            if (cnt)
                snprintf(cfg.rocker_moves[r], sizeof(cfg.rocker_moves[r]), "%s", res.band_names[found[rand() % cnt]]);
            for (int k = 0; k < ROCK_KINDS; k++) {
                int i = parts_n ? parts_of[rand() % parts_n] : -1;
                if (k == ROCK_INST) {
                    i = cnt ? found[rand() % cnt] : -1;
                    if (i >= 0 && !band3d_has_kinds(res.band_names[i]))
                        i = -1;
                }
                snprintf(cfg.rocker_part[r][k], 16, "%s", i < 0 || rand() % 3 == 0 ? "" : res.band_names[i]);
                int n = k == ROCK_HEAD ? 6 : k == ROCK_HAIR ? 10 : 11;
                cfg.rocker_col[r][k] = (k == ROCK_HEAD || k == ROCK_HAIR) && rand() % 2 ? 0 : rand() % n;
            }
            changed = true;
        }
        if (again) {
            memset(cfg.rocker_part[r], 0, sizeof(cfg.rocker_part[r]));
            memset(cfg.rocker_col[r], 0, sizeof(cfg.rocker_col[r]));
            changed = true;
        }
        if (changed || step)
            ui_sound(random || again ? SND_UI_SELECT : SND_UI_MOVE);
        // the list follows the row chosen
        float want = orow < 2 ? 0 : (float)(orow - 2) * 44;
        float most = (float)OW_ROWS * 44 - 236;
        want = want > most ? most : want;
        oscroll += (want - oscroll) * (1 - powf(0.7f, frame60()));
        if (changed)
            changed_t = now_s;
    } else {
        // ---- Stage Dive's rocker: the row, and its value
        if (repeat & BTN_UP) {
            row = (row + RK_ROWS - 1) % RK_ROWS;
            ui_sound(SND_UI_MOVE);
        }
        if (repeat & BTN_DOWN) {
            row = (row + 1) % RK_ROWS;
            ui_sound(SND_UI_MOVE);
        }
        if (step && (row == RK_RANDOM || row == RK_RESET)) {
            row = row == RK_RANDOM ? RK_RESET : RK_RANDOM;      // the two buttons side by side
            step = 0;
            ui_sound(SND_UI_MOVE);
        }
        if (act && row < RK_RANDOM && row != RK_WHO)
            step = 1;                   // Cross on a row: its next
        bool random = (pressed & BTN_SQUARE) || key == K_RANDOM || (act && row == RK_RANDOM);
        bool reset = (pressed & BTN_TRIANGLE) || key == K_RESET || (act && row == RK_RESET);
        int pick_hue = -1, pick_hair = -1, pick_inst = -1, pick_w = -1;
        if (key >= K_CLOTHES && key < K_CLOTHES + 9) {
            pick_hue = key - K_CLOTHES;
            row = RK_CLOTHES;
        } else if (key >= K_HAIR && key < K_HAIR + 10) {
            pick_hair = key - K_HAIR;
            row = RK_HAIR;
        } else if (key >= K_INST && key < K_INST + 9) {
            pick_inst = key - K_INST;
            row = RK_INST;
        } else if (key == K_RANDOM || key == K_RESET)
            row = key == K_RANDOM ? RK_RANDOM : RK_RESET;
        if (step && row == RK_CLOTHES)
            pick_hue = (cfg.band_hue[r] + step + 9) % 9;
        if (step && row == RK_HAIR)
            pick_hair = (cfg.band_hair[r] + step + 10) % 10;
        if (step && row == RK_INST)
            pick_inst = (cfg.band_inst[r] + step + 9) % 9;
        if (random) {
            // a look made up: one of them (not "a different one each song": that's a look of its own), any colours,
            // their own hair as often as not
            pick_w = cnt ? 1 + rand() % cnt : 0;
            pick_hue = rand() % 9;
            pick_hair = rand() % 2 ? 0 : 1 + rand() % 9;
            pick_inst = rand() % 9;
        }
        if (reset)
            pick_hue = pick_hair = pick_inst = 0;
        if (pick_w >= 0 && pick_w != cur) {
            cur = pick_w;
            snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", cur ? res.band_names[found[cur - 1]] : "");
            changed = true;
        }
        if (pick_hue >= 0 && pick_hue != cfg.band_hue[r]) {
            cfg.band_hue[r] = pick_hue;
            changed = true;
        }
        if (pick_hair >= 0 && pick_hair != cfg.band_hair[r]) {
            cfg.band_hair[r] = pick_hair;
            changed = true;
        }
        if (pick_inst >= 0 && pick_inst != cfg.band_inst[r]) {
            cfg.band_inst[r] = pick_inst;
            changed = true;
        }
        if (changed) {
            changed_t = now_s;
            ui_sound(random || reset ? SND_UI_SELECT : SND_UI_MOVE);
        } else if (random || reset || step || pick_hue >= 0 || pick_hair >= 0 || pick_inst >= 0)
            ui_sound(SND_UI_MOVE);
    }
    if (changed)
        changed_t = now_s;
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        config_save();
        go(S_MAIN);
        menu_index = 9;     // (back on ROCKERS)
        return;
    }

    // who's shown: the look once it's settled; "a different one each song" shows the first of them
    const char * want = own ? "custom" : cur ? res.band_names[found[cur - 1]] : cnt ? res.band_names[found[0]] : NULL;
    if (want && (shown_look[r] < 0 || now_s - changed_t > (own ? 0.5 : 0.3) || !shown_name[r][0] ||
                 (strcmp(shown_name[r], want) && now_s - changed_t > 0.3))) {
        shown_look[r] = band_look(r);
        snprintf(shown_name[r], sizeof(shown_name[r]), "%s", want);
    }

    menu_music();
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("ROCKERS");
    // the members' tabs
    for (int i = 0; i < 4; i++) {
        float x = 40 + i * 121, y = 98, w = 116, h = 40;
        bool on = i == tab;
        if (ui_new() && on)
            select_bar(x, y, w, h, WHITE);
        else {
            gfx_rect(x, y, w, h, on ? RGBA(70, 40, 18, 235) : ui_new() ? RGBA(32, 37, 50, 255) : RGBA(0, 0, 0, 150));
            gfx_rect(x, y + h - 3, w, 3, on ? RGBA(255, 190, 70, 255) : RGBA(255, 255, 255, 40));
        }
        font_draw_shadow(res.ui, tabs[i], x + w / 2, y + 8, 22, on ? (ui_new() ? WHITE : RGBA(255, 232, 160, 255)) : RGBA(190, 185, 180, 255), ALIGN_CENTER);
        tap_key(x, y - 4, w, h + 6, K_TAB + i);
    }
    panel(40, 144, 480, 354);
    uint32_t label = RGBA(225, 215, 200, 255), live = RGBA(255, 230, 150, 255);
    // who: a face each (a crop of their picture), "?" for a different one every song, and MY ROCKER
    const float wy = 150;
    if (on_faces || (!own && row == RK_WHO))
        select_bar(48, wy, 464, 92, WHITE);
    font_draw(res.ui, "Who", 60, wy + 4, 22, (own ? orow < 0 : row == RK_WHO) ? live : label, ALIGN_LEFT);
    if (faces_left && faces_left < cnt) {
        char fl[40];
        snprintf(fl, sizeof(fl), "taking their pictures: %d to go", faces_left);
        font_draw(res.ui, fl, 112, wy + 9, 13, RGBA(170, 166, 180, 255), ALIGN_LEFT);
    }
    const char * who_title = !own && cur >= 1 && cur <= cnt ? res_band_title(res.band_names[found[cur - 1]]) : NULL;
    font_draw(res.ui, own ? cfg.rocker_name[r] : cur ? (who_title ? who_title : "") : "a different one every song", 506, wy + 6, 18,
              RGBA(200, 200, 205, 255), ALIGN_RIGHT);
    // seven at a time, the chosen one kept in view
    enum { FACES_SHOWN = 7 };
    int nfaces = cnt + 2, first = cur - FACES_SHOWN / 2;
    first = first > nfaces - FACES_SHOWN ? nfaces - FACES_SHOWN : first;
    first = first < 0 ? 0 : first;
    if (first > 0)
        font_draw_shadow(res.ui, "<", 50, wy + 46, 22, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    if (first + FACES_SHOWN < nfaces)
        font_draw_shadow(res.ui, ">", 510, wy + 46, 22, RGBA(255, 220, 140, 255), ALIGN_CENTER);
    for (int i = first; i <= cnt + 1 && i < first + FACES_SHOWN; i++) {
        float x = 58 + (i - first) * 64, y = wy + 30, w = 58, h = 56;
        bool on = i == cur;
        gfx_rect(x - 3, y - 3, w + 6, h + 6, on ? RGBA(255, 200, 80, 255) : RGBA(0, 0, 0, 120));
        gfx_rect(x, y, w, h, i == cnt + 1 ? RGBA(60, 34, 20, 255) : RGBA(30, 26, 34, 255));
        if (i == 0)
            font_draw_shadow(TITLE_FONT, "?", x + w / 2, y + 8, 40, on ? RGBA(255, 230, 150, 255) : RGBA(200, 195, 190, 255), ALIGN_CENTER);
        else if (i == cnt + 1) {
            font_draw_shadow(res.ui, "MY", x + w / 2, y + 8, 18, on ? WHITE : RGBA(230, 210, 180, 255), ALIGN_CENTER);
            font_draw_shadow(res.ui, "ROCKER", x + w / 2, y + 28, 14, on ? WHITE : RGBA(230, 210, 180, 255), ALIGN_CENTER);
        } else {
            Tex * fc = face_of(face_who(found[i - 1])), * th = fc ? NULL : res_band_thumb(res.band_names[found[i - 1]]);
            if (fc) {
                gfx_rect_grad(x, y, w, h, on ? RGBA(196, 84, 40, 255) : RGBA(74, 68, 96, 255), on ? RGBA(64, 18, 20, 255) : RGBA(22, 19, 32, 255));
                gfx_sprite(&(Sprite){fc, 0, 0, 1, 1, fc->w, fc->h}, x, y - (w - h), w, w, on ? WHITE : RGBA(214, 212, 222, 255));
            } else if (th) {
                // their head and shoulders (the drummer's picture is wider, the kit in it: his are further right)
                float u0 = r == 0 ? 0.40f : 0.12f, u1 = r == 0 ? 0.80f : 0.88f, v1 = r == 0 ? 0.30f : 0.46f;
                gfx_sprite(&(Sprite){th, u0, 0, u1, v1, th->w, th->h}, x, y, w, h, WHITE);
            } else {
                // a World Tour rocker from the disc (no picture of them): their name, the way the select screen's
                // cards have it (first name large, the rest under)
                const char * t = res_band_title(res.band_names[found[i - 1]]);
                const char * u = strchr(res.band_names[found[i - 1]], '_');
                char a[16] = {0}, b[24] = {0};
                snprintf(a, sizeof(a), "%s", t ? t : u ? u + 1 : "");
                char * sp = strchr(a, ' ');
                if (sp) {
                    *sp = 0;
                    snprintf(b, sizeof(b), "%s", strchr(t, ' ') + 1);
                }
                uint32_t c = on ? WHITE : RGBA(230, 210, 180, 255);
                font_draw_shadow(res.ui, a, x + w / 2, y + (b[0] ? 12 : 20), strlen(a) > 6 ? 12 : 15, c, ALIGN_CENTER);
                if (b[0])
                    font_draw_shadow(res.ui, b, x + w / 2, y + 30, strlen(b) > 7 ? 10 : 12, c, ALIGN_CENTER);
            }
        }
        tap_key(x - 3, y - 4, w + 6, h + 8, K_WHO + i);
    }
    tap_pick(48, wy, 464, 92, own ? (orow < 0 ? 0 : -1 - orow) : -row);
    if (own) {
        // your own rocker's rows, a list under the faces that scrolls with the choice
        const float top = 250, bottom = 494, rh = 44;
        gfx_clip(48, top, 464, bottom - top);
        for (int i = 0; i < OW_ROWS; i++) {
            float y = top + i * rh - oscroll;
            if (y + rh < top || y > bottom)
                continue;
            bool sel = i == orow;
            if (sel && i != OW_BUTTONS)
                select_bar(48, y, 464, rh - 4, WHITE);
            char v[48];
            if (i == OW_BUTTONS) {
                for (int k = 0; k < 2; k++) {
                    float x = k ? 292 : 56, w = k ? 212 : 224, h = rh - 6;
                    bool on = sel && k == obutton;
                    gfx_rect(x, y, w, h, on ? RGBA(200, 90, 20, 235) : RGBA(0, 0, 0, 150));
                    gfx_rect(x, y + h - 3, w, 3, RGBA(255, 200, 90, 160));
                    font_draw_shadow(res.ui, k ? "START AGAIN" : "SURPRISE ME", x + w / 2, y + 8, 22, WHITE, ALIGN_CENTER);
                    tap_key(x, y, w, h, k ? K_RESET : K_RANDOM);
                }
                continue;
            }
            const char * lab = i == OW_NAME ? "Name" : i == OW_MOVES ? "Moves like" : i < OW_COL0 ? (part_names[i - OW_PART0] ? part_names[i - OW_PART0] : inst_names[r])
                                                                                       : (col_names[i - OW_COL0] ? col_names[i - OW_COL0] : "Instrument colour");
            font_draw(res.ui, lab, 60, y + 10, 21, sel ? live : label, ALIGN_LEFT);
            if (i == OW_NAME) {
                font_draw_fit(res.ui, cfg.rocker_name[r], 496, y + 10, 21, 260, WHITE, ALIGN_RIGHT);
                tap_key(220, y, 290, rh - 4, K_OWN + i);
            } else if (i < OW_COL0) {
                // < whose part >
                model_label(i == OW_MOVES ? cfg.rocker_moves[r] : cfg.rocker_part[r][i - OW_PART0], v, sizeof(v));
                font_draw_fit(res.ui, "<", 236, y + 8, 24, 30, WHITE, ALIGN_CENTER);
                font_draw_fit(res.ui, v, 370, y + 10, 20, 220, WHITE, ALIGN_CENTER);
                font_draw_fit(res.ui, ">", 496, y + 8, 24, 30, WHITE, ALIGN_CENTER);
                tap_key(216, y, 60, rh - 4, K_LEFT + i);
                tap_key(456, y, 60, rh - 4, K_RIGHT + i);
            } else {
                // a swatch each colour, the one worn ringed
                int k = i - OW_COL0, n = k == ROCK_HEAD ? 6 : k == ROCK_HAIR ? 10 : 11;
                float pitch = 25, sw = 20, x0 = 504 - n * pitch;
                for (int c = 0; c < n; c++) {
                    float x = x0 + c * pitch, yy = y + (rh - 4 - sw) / 2;
                    uint32_t col;
                    if (c == 0)
                        col = RGBA(90, 90, 96, 255);
                    else if (k == ROCK_HEAD)
                        col = RGBA(skin_rgb[c][0], skin_rgb[c][1], skin_rgb[c][2], 255);
                    else if (k == ROCK_HAIR)
                        col = RGBA(dye_rgb[c][0], dye_rgb[c][1], dye_rgb[c][2], 255);
                    else if (c == 9)
                        col = RGBA(20, 20, 24, 255);
                    else if (c == 10)
                        col = RGBA(240, 240, 244, 255);
                    else {
                        float a = (float)c * 40 * 3.14159265f / 180;
                        col = RGBA((int)(150 + 105 * cosf(a)), (int)(150 + 105 * cosf(a - 2.094f)), (int)(150 + 105 * cosf(a + 2.094f)), 255);
                    }
                    gfx_rect(x - 2, yy - 2, sw + 4, sw + 4, c == cfg.rocker_col[r][k] ? WHITE : RGBA(255, 255, 255, 46));
                    gfx_rect(x, yy, sw, sw, col);
                    if (c == 0)
                        font_draw(res.ui, "-", x + sw / 2, yy, 18, RGBA(230, 230, 235, 255), ALIGN_CENTER);
                    tap_key(x - pitch / 2 + sw / 2, y, pitch, rh - 4, K_SWATCH + i * 16 + c);
                }
            }
            tap_pick(48, y, 464, rh - 4, i - orow);
        }
        gfx_clip_off();
    } else {
        const float row_y[RK_ROWS] = {150, 250, 304, 358, 418, 418}, row_h[RK_ROWS] = {96, 52, 52, 52, 50, 50};
        for (int i = 1; i < RK_RANDOM; i++)
            if (i == row)
                select_bar(48, row_y[i], 464, row_h[i] - 4, WHITE);
        // the clothes, the hair and the instrument: a swatch each colour, the one worn ringed. The clothes' and the
        // instrument's are their own colours turned round the wheel: the swatch is the turn's colour
        const char * names[3] = {"Clothes", "Hair", inst_names[r]};
        for (int k = 0; k < 3; k++) {
            int ri = RK_CLOTHES + k, n = ri == RK_HAIR ? 10 : 9;
            int val = ri == RK_CLOTHES ? cfg.band_hue[r] : ri == RK_HAIR ? cfg.band_hair[r] : cfg.band_inst[r];
            float y0 = row_y[ri];
            font_draw(res.ui, names[k], 60, y0 + 13, 22, row == ri ? live : label, ALIGN_LEFT);
            float pitch = n == 10 ? 31 : 34, sw = n == 10 ? 26 : 29;
            for (int c = 0; c < n; c++) {
                float x = 196 + c * pitch, y = y0 + (row_h[ri] - 4 - sw) / 2;
                uint32_t col;
                if (ri == RK_HAIR)
                    col = c ? RGBA(dye_rgb[c][0], dye_rgb[c][1], dye_rgb[c][2], 255) : RGBA(90, 90, 96, 255);
                else {
                    float a = (float)c * 40 * 3.14159265f / 180;
                    col = c ? RGBA((int)(150 + 105 * cosf(a)), (int)(150 + 105 * cosf(a - 2.094f)), (int)(150 + 105 * cosf(a + 2.094f)), 255)
                            : RGBA(90, 90, 96, 255);
                }
                gfx_rect(x - 3, y - 3, sw + 6, sw + 6, c == val ? WHITE : RGBA(255, 255, 255, 46));    // (jet black shows)
                gfx_rect(x, y, sw, sw, col);
                if (c == 0)
                    font_draw(res.ui, "-", x + sw / 2, y + sw / 2 - 11, 22, RGBA(230, 230, 235, 255), ALIGN_CENTER);     // their own
                tap_key(x - pitch / 2 + sw / 2, y0, pitch, row_h[ri] - 4, (ri == RK_CLOTHES ? K_CLOTHES : ri == RK_HAIR ? K_HAIR : K_INST) + c);
            }
        }
        // the two buttons
        for (int k = 0; k < 2; k++) {
            int ri = RK_RANDOM + k;
            float x = k ? 292 : 56, w = k ? 212 : 224, y = row_y[ri], h = row_h[ri] - 6;
            bool on = row == ri;
            gfx_rect(x, y, w, h, on ? RGBA(200, 90, 20, 235) : RGBA(0, 0, 0, 150));
            gfx_rect(x, y + h - 3, w, 3, on ? RGBA(255, 220, 140, 255) : RGBA(255, 200, 90, 120));
            font_draw_shadow(res.ui, k ? "THEIR OWN LOOK" : "SURPRISE ME", x + w / 2, y + 10, 22, on ? WHITE : RGBA(225, 215, 200, 255), ALIGN_CENTER);
            tap_key(x, y, w, h, k ? K_RESET : K_RANDOM);
        }
        // the rows themselves: a tap on one (not on a choice in it) moves to it
        for (int i = 1; i < RK_RANDOM; i++)
            tap_pick(48, row_y[i], 464, row_h[i] - 4, i - row);
    }
    // the one being dressed, playing, and what the row's on
    if (shown_name[r][0]) {
        // the lens on what the row's about: their head for the hair, their shoes for the shoes; the whole of them otherwise
        static const float ink[4][3] = {{0.25f, 0.85f, 0.45f}, {1.0f, 0.30f, 0.62f}, {1.0f, 0.55f, 0.15f}, {0.25f, 0.55f, 1.0f}};
        static const struct { float up, ppm; } part[ROCK_KINDS] = {{1.56f, 520}, {1.60f, 480}, {1.24f, 330}, {1.10f, 330}, {0.58f, 330}, {0.16f, 470}, {1.06f, 330}};
        // (the drummer sits: all of it lower, and the kit's in the way of his legs)
        static const struct { float up, ppm; } seat[ROCK_KINDS] = {{1.20f, 620}, {1.24f, 580}, {0.98f, 430}, {0.92f, 400}, {0.62f, 330}, {0.40f, 330}, {0.70f, 262}};
        int kind = -1;
        if (own && orow >= OW_PART0 && orow < OW_BUTTONS)
            kind = (orow - OW_PART0) % ROCK_KINDS;
        else if (!own && row == RK_HAIR)
            kind = ROCK_HAIR;
        else if (!own && row == RK_INST)
            kind = ROCK_INST;
        const float full = r ? 208 : 236, want_up = kind < 0 ? r ? 0.99f : 0.76f : r ? part[kind].up : seat[kind].up, want_ppm = kind < 0 ? full : r ? part[kind].ppm : seat[kind].ppm / 0.9f;
        static float up, zoom;
        static int for_tab = -1;
        const float ease_ = for_tab == tab && zoom > 0 ? 1 - expf(-dt * 7) : 1;
        for_tab = tab;
        up += (want_up - up) * ease_, zoom += (want_ppm - zoom) * ease_;
        static const int8_t follow[ROCK_KINDS] = {0, 0, 1, 1, 2, 2, 5};
        const RockerShow show = {up, {ink[r][0], ink[r][1], ink[r][2]}, kind < 0 || r == 0 ? -1 : r == 1 && kind == ROCK_INST ? -1 : follow[kind], ease_ >= 1 ? 1 : 1 - expf(-dt * 5)};
        gfx_clip(530, 86, 402, 398);
        rocker_stage(735, 470, zoom, ink[r]);
        menu_rocker_shown(r, shown_name[r], shown_look[r], 735, 276, zoom, dragging ? 0 : 0.35f, spin, &show);
        gfx_clip_off();
    }
    char cap[96];
    if (own) {
        char mv[32];
        model_label(cfg.rocker_moves[r], mv, sizeof(mv));
        snprintf(cap, sizeof(cap), "%s, moves like %s", cfg.rocker_name[r], mv);
    } else
        switch (row) {
        case RK_WHO:
            if (cur) {
                const char * us = strchr(res.band_names[found[cur - 1]], '_'), * wt = res_band_title(res.band_names[found[cur - 1]]);
                if (wt)
                    snprintf(cap, sizeof(cap), "%s", wt);
                else
                    snprintf(cap, sizeof(cap), "Stage Dive's %s %d", r == 0 ? "drummer" : r == 1 ? "singer" : r == 2 ? "guitarist" : "bassist",
                             us ? atoi(us + 1) : 1);
            } else
                snprintf(cap, sizeof(cap), "A different one every song");
            break;
        case RK_CLOTHES:
            snprintf(cap, sizeof(cap), cfg.band_hue[r] ? "Clothes: colour %d of 8" : "Clothes: their own colours", cfg.band_hue[r]);
            break;
        case RK_HAIR: snprintf(cap, sizeof(cap), "Hair: %s", dye_names[cfg.band_hair[r] % 10]); break;
        case RK_INST:
            snprintf(cap, sizeof(cap), cfg.band_inst[r] ? "%s: colour %d of 8" : "%s: its own colours", inst_names[r], cfg.band_inst[r]);
            break;
        case RK_RANDOM: snprintf(cap, sizeof(cap), "A look made up for them"); break;
        default: snprintf(cap, sizeof(cap), "Clothes, hair and %s as they came", r == 0 ? "kit" : r == 1 ? "mic" : r == 2 ? "guitar" : "bass"); break;
        }
    gfx_rect_grad(530, 424, 402, 60, RGBA(6, 8, 14, 0), RGBA(6, 8, 14, 235));
    font_draw_fit(res.ui, cap, 735, 450, 22, 380, RGBA(255, 236, 200, 255), ALIGN_CENTER);
    if (touch_only || touch_used)
        font_draw(res.ui, "drag them round", 735, 474, 17, RGBA(200, 200, 205, 200), ALIGN_CENTER);
    // held upright: the rows big, the one being dressed under them
    menu_want0 = 40;
    menu_want1 = 520;
    menu_sec[0] = 530, menu_sec[1] = 932, menu_sec[2] = 88, menu_sec[3] = 494;
    if (!own && !dl_typing)
        menu_first = 490;               // (its panel's foot)
    if (touch_only) {
        static const char * help[] = {"btn_r", "Next member", "btn_square", "Surprise me", "btn_circle", "Back"};
        help_bar(help, 6);
    } else {
        static const char * help[] = {"btn_l", "", "btn_r", "Member", "btn_up", "Choose", "btn_left", "Change",
                                      "btn_square", "Surprise me", "btn_triangle", "Own look", "btn_circle", "Back"};
        help_bar(help, 14);
    }
    if (dl_typing)
        kb_draw();
    draw_toast();
    gfx_end();
}

static void news_read(void)
{
    char path[400];
    snprintf(path, sizeof(path), "%sseen.txt", plat_data_dir());
    FILE * f = fopen(path, "w");
    if (f) {
        fprintf(f, "%d\n", GHV_BUILD);
        fclose(f);
    }
}

static void news_screen(void)
{
#ifdef __EMSCRIPTEN__
    // never hold the web player on a "press X" page
    if (now_s - screen_t > 2.0)
        go(S_TITLE);
#endif
    static const char * const lines[] = {
        "Win or fail, the stage goes on behind your results. With World Tour's disc imported on a computer, the band celebrates, or falls out over it.",
        "A held note is one straight bar that swells as you work the whammy, as in Guitar Hero 3.",
        "The stage's camera stays with the band, as Guitar Hero 3's does. World Tour's way is in Options, Stage.",
        "Follow spots on the band, and a song with a light show of its own plays all of it: its colours, its spots and its fire.",
        "On a PS5 songs load up to four seconds sooner, with no holes in their sound, and the notes reach the line together with it.",
        "Star Power fills up while you're using it again. Guitar Hero 3's way, where it doesn't, is in Options, Gameplay.",
        "With a button kept down, only the note's own buttons play the next one. And going down the neck, the finger before has a moment to let go.",
        "The highway is seen by Guitar Hero 3's own camera now. World Tour's is in Options, with its own lines and strings.",
        "The rails beside it are real metal and light up: amber, green and purple with your multiplier, blue in Star Power, red when you're about to fail. The numbers are bigger.",
        "Pressing where there's no note ends your streak, as in Guitar Hero 3, but a thumb that slips is forgiven.",
        "Strong phones have the whole picture a computer has now. Options > Graphics has the light one.",
        "Guitar Hero 3's rules are the default: its timing, its note speed for each difficulty, its meter and its overstrums. Everything else is still in Options, Gameplay.",
        "The highway comes up as a song starts and takes a knock when you lose your multiplier, and a song is over four seconds after your last note.",
        "The notes reach the line together with the sound: the game makes up for the time a screen takes to show them.",
        "Wrong notes are heard, and a hit lights up the board around it.",
        "The band: guitars with a real shine and a strap, strings that ring, chrome drum kits, hair and clothes that swing, and the stage's own light on all of them.",
        "The crowd is in the show's light: circle pits and crowd surfers when you've won them over, and the beams light whoever they land on.",
        "The stages: floors that mirror the band, lasers in the choruses, drones, sparks and fireworks, and the band's own moment after the last note.",
        "The cameras look for faces and hands: along the neck from the headstock, from under the strings, and no more shots of an empty floor.",
        "The game has a look of its own: Stage Dive in neon, from its icon to its title, where your own guitarist plays on one of the stages. (A Vita has the stage alone, and its icon when the VPK is installed again.)",
        "The small stutters are gone when the camera cuts to somebody close: a computer's graphics card kept handing the band back in the middle of a song. The band takes less work on every device.",
        "On a computer, a phone can be a controller: Use a phone, on Get Ready, shows a code to scan. Nothing to install, and up to three phones play.",
        "On a controller, X (A) is the drums' kick: no button of its played it.",
        "On a computer with a big screen the notes and the cups are there again: in the last builds they could vanish after a while in the menus.",
        "A controller types in the search, and wherever else words are asked for: its buttons did nothing there.",
        "The women's fretting hands hold the neck, whatever they play. Their arms were too short for where the hand was sent, and on a bass it hung in the air beside the strings a third of the time.",
        "A Vita's first song with a rocker or a venue it hasn't had before loads faster: their pictures are made ready by all of its processor at once.",
        "On a Vita the graphics chip poses the band now, not the processor: steadier frames, and no more hiccups when the camera cuts.",
        "Options > Graphics > Resolution is on the Vita, phones and in browsers too: a lighter stage, with the notes and scores as sharp as ever.",
        "Cardboard works on slow devices: nobody's arms and legs fly out into spikes any more, and the stage never goes dark.",
        "Star Power's show is there on every device, and the crowd on a Vita doesn't blink any more.",
        "Every note has its own strum. With notes a third of a second apart, the guitarist's hand stood still on four in every ten. It holds a pick now, too.",
        "Guitars and basses rest against whoever plays them, both hands on them. The women's hung in the air in front, and so did half the bassists'.",
        "The drummers have their own faces at last. None of them did, and their teeth stuck out of their mouths as they played.",
        "The crowd fills the whole floor and stands on it. An alley ran through it from the camera to the stage, its back and sides were bare, and everybody floated a hand above the ground.",
        "A note's fire burns down on its cup instead of floating away, and a held note keeps its own colour.",
        "The first start lets you try your frets, shows you more, and ends with a first song. Options > General asks it all again.",
        "The fire of a note hit is really here: it had been left out of every release since it was made, and a hit was a white square.",
        "The camera starts every shot where it should. One cut in six began off its place, and slid there for a second or two.",
        "Travis has his own sleeves, neck and collar, and nobody's eyes roll up till only the white is left.",
        "World Tour's songs have their missing words back: 280 of them, most in Do It Again. With the disc's image here, the songs you have are put right by themselves.",
        "Several players on one screen: names and messages no longer written over each other, and the fourth player's rail isn't off the edge.",
        "The game speaks Portuguese, Spanish, French, German and Italian now, as well as English. It follows your device's language; Options > General has them all.",
        "A first start asks a few questions and sets the game up for you: your language, what you play on, how it looks, how hard, and sound and picture in time. Options > General asks them again.",
        "The options are tidied up: a General page, the modifiers together, and new ones: full screen, smoother edges, which microphone, updates, and reading your songs folder again.",
        "The venues have their shading back on a PC, a phone and in a browser: dark corners, and shadow under the amps and the stage's edge.",
        "Everything loads faster, most of all off a Vita's memory card: the title's up in a third of the time and a song in half. Covers don't hold up the song list any more.",
        "Every rocker was gone over move by move, picture by picture: hips, knees and heads stay where they belong, no neck turns too far, and no arm flips over for an instant.",
        "Nobody stands frozen on the venue's big screen while the camera's on somebody else, or jumps into another move when it's back on them.",
        "Nobody walks in front of a close-up any more, and singers who bow their head keep the mic at their mouth.",
        "The people in the crowd right by the camera have whole faces, hands and clothes (on a PC). They used to be the rough figures of the back rows.",
        "The highway burns: new fire, sparks that bounce off the board, a current running down held notes, strings that ring, cups that jump as you hit. On a big screen the notes and cups are sharp.",
        "Everybody on stage has their own body and face at last: Lars as wide, Axel as strong and Riki as thin as World Tour made them. While they played they were all the same build.",
        "Many more close-ups of hands, when it matters: solos, runs, riffs, long notes, drum fills. And the room no longer swings round the guitar in them.",
        "Every venue has its own Star Power: arrows on fire over the castle, ghosts out of the Bone Church, a dragon of lanterns in Hong Kong, records flying at Amoeba, the coil going off in the lab, and more.",
        "Nobody melts from one move into the next any more. The singer, the guitarist and the bassist change what they do as the picture cuts.",
        "The crowd moves like people: punches, claps over the head, headbangs and hops taken from real performances (on a PC).",
        "The cameras are better: no more heads out of the picture or somebody hidden behind the highway, and the drummer's shots show his drums.",
        "Cardboard has real camera work: in on faces and hands, along the stage, and the figures go past the background like a paper theatre.",
        "World Tour songs off your disc are imported once and stay imported. Every update used to start all of them again.",
        "The whole crowd has faces and real clothes now, right to the back rows. They were blank from the third row on.",
        "The venues live: lanterns on Hong Kong's boats and more let go over the city, a fairground with its lights on, balls and balloons over the ballpark, gulls, bats, steam, embers and dust in the light.",
        "A phone held upright has screens of its own: the pause, results, songs, Get Ready, practice, the Tour and singing are laid out for it, big and in reach of a thumb. Buttons you play on are glass.",
        "The lights don't blink any more. Lamps fade like lamps, one lightning strike is one flash, and it lights the band from where it hits.",
        "The band looks at each other, at the crowd and at their hands, and their faces move: solos, slips, Star Power, the last chord.",
        "Nobody freezes on the venue's big screen any more.",
        "The crowd has faces. They turn to whoever's singing, cheer the solos and jump together in the chorus.",
        "Hands play: strumming from the wrist, chords that move along the neck, bassists with two fingers.",
        "Stage Tour's HUD is drawn again, smooth and solid, the multiplier held on its arm.",
        "TOUR's gigs are played where they say: Cairo was really Hong Kong. Every stage in the tour and in Options is a real one now.",
        "It keeps up everywhere now: the browser plays at 60 with everything on (it was half that), old phones and slow PCs let go of the extras first, and phones get 650 MB back.",
        "The stage is seen through a lens: lamps glow and glare, lightning runs along the guitar strings, paper falls and rockets go up. New camera flights in every song.",
        "The HUD is made over in steel: a solid rail down both sides, sharp digits, a cleaner multiplier. With Resolution at Half, the notes and the HUD keep your screen's full size.",
        "ONLINE: the other player's highway moves with yours and never freezes, the two songs stay together, and nobody's highway is stretched any more.",
        "Songs end like a show: the band finishes on the last chord, the jets go off with it, and the singer waves goodbye.",
        "The crowd is alive: hundreds of real 3D people dancing, clapping and jumping to the beat, each in their own way, lit by the show (on a PC).",
        "Everything on the HUD hangs on a steel rail, on both sides, and the Guitar Hero HUD is all new. The menus are sharp: no more blur.",
        "Songs with only one instrument charted have a whole band playing: the drummer, the bassist and the guitarist all get real parts.",
        "Damaged song files and bad online messages no longer crash the game; a damaged library makes itself again.",
        "Guitarists strum chords with the whole arm and pick single notes; singers' arms and mic stands no longer jump.",
        "One menu melts into the next, no more black flashes. Star Power strikes whoever's in the picture.",
        "ONLINE has Arcade: everybody plays the whole band's notes with no strum, on four lanes or five. Everyone needs this version.",
        "Tour now supports local bands and online rooms. Play 15 shows with crowd goals, pedals, bosses and a store.",
        "The guitarists hold a pick and it crosses the strings on every strum; each finger of the other hand goes down with its note.",
        "Cardboard is made over: every rocker as a figure cut out of card, really playing the song, rocking and hopping on the beat. Options > Band on stage > Cardboard.",
        "Nobody plays to silence: while their part rests the band stands and looks around, and the drummer sits it out.",
        "TOUR: all eighteen pedals made over. Each does something of its own, lights up as it does it, and grows stronger with its level.",
        "The seven party modes are gone. Versus, Battle and Co-op stay, online and on one device.",
        "Light hangs in the air along the beams, the crowd moves smoothly, and the drummer's foot works the pedal.",
        "The menus come alive: your last show is behind them, lights swinging, and the main menu shows your band and your newest songs.",
        "The HUD answers back: the dial flares as your multiplier goes up, the crowd's meter beats red when you're losing them, and Star Power shines when it's ready.",
        "Arcade makes more sense: what sounds the same is on the same key, drums keep their side, and riffs come back the way you learnt them.",
        "The stages are lit like World Tour's: every lamp of the show lights the walls, the floor and the band from where it hangs, and the rest is dark.",
        "The band has real shadows: their own bodies, arms and guitars on the floor and the steps, left behind when they jump.",
        "The whole crowd is there: up to a thousand people a venue, as in World Tour. The game drew 128 of them.",
        "Signs, screens, windows and skies shine with their own light: New York's Times Square is switched on.",
        "Options say what they mean: one Frame rate, one Camera, one Band on stage, in plain words. The stage keeps up with your frame rate by itself.",
        "Arms bend like arms: elbows stay out of the body, shoulders stay on it, and the mic stays in the singer's hand.",
        "Two to four players on one device: each controller is its own player, the keyboard too. Two controllers used to be both player 2.",
        "ONLINE finds the devices on your Wi-Fi even with a firewall on: a PC with one saw nobody, and nobody could join it.",
        "The timing window is Guitar Hero 3's now. Options > Timing window has the others.",
        "The singer, the guitarist and the bassist really perform: World Tour's full captures instead of a two-second loop, nodding exactly on your song's beat.",
        "A new stage: the Tool venue. The band plays on a clockwork floor inside a tunnel of carved faces, with a giant eye watching from behind the drums.",
        "Vita: a crash some songs had since build 1169, seconds to a minute in, is fixed. Please update.",
        "Close-ups on the hands and the instruments: fingers on the frets, the pick on the strings, sticks landing on the drums.",
        "The drummer plays the song: every note's a stroke that lands on its drum, and his cymbals swing.",
        "Guitarists hold the neck: fingers on the strings, the thumb behind it. It came out through the fretboard.",
        "Venues live: the fair's big wheel turns, fans, boats and chandeliers move, and the crowd's in time with the song.",
        "The singer goes from one move to the next without sliding across the stage.",
        "The band is in the place now: lit as the walls and the boards round them are, and standing in the smoke. They looked pasted on.",
        "Skin stays skin under a magenta or a green rig, and Star Power's lightning cracks, branches and lights the stage.",
        "PC: even frames at 144, 165 and 240 a second. The stage takes half of them, the notes all of them (Options > Graphics).",
        "Vita: the game starts with a ninth of the reading off the card, and songs load with a quarter of it after the first time in a venue. The Rockers screen opens at once.",
        "Vita: much smoother at the Metalfest and every venue with a big screen: its live picture made a stutter five times a second.",
        "Stutters are let go of sooner: a scene too heavy drops its extras within a third of a second, and doesn't try them again and again.",
        "The singer sings your song's words: the mic's at their mouth for every line, and they play to the crowd when there's nothing to sing.",
        "Fire looks like fire: the castle's great bonfire and torches have real flames, and the stage's flame jets no longer burn a white hole in the picture.",
        "Lighter to run, on the Vita most of all: the band takes a third less work and the picture is the same.",
        "A song's count-in waits for the stage to be ready, so the first notes no longer come rushing in, most of all on the Vita.",
        "After a stutter the lights, the crowd and the stage come back in seconds. They used to stay off until the song's end, most of all on the Vita.",
        "The band keeps its shape: heads and arms no longer stretch or swell when one move turns into another.",
        "Star Power and choruses: the band really jumps, all together, with World Tour's own jump.",
        "Playing together: taller highways, Stage Tour's HUD for everyone, the pitch strip for whoever sings, and battles you can follow.",
        "Flame jets are real fire: they billow, throw embers and light up the stage and the band.",
        "The venues look like World Tour's: real colours and light on every surface, glass you can see through, and banners, water, signs and smoke that move.",
        "The camera frames the band properly: faces, hands and whole guitars in the picture, clear of the notes and the clock.",
        "Vita: the guitarists play right-handed, as everywhere else. They were drawn mirrored.",
        "The band moves like people: feet stay where they come down and the legs follow the body, and one move flows into the next without a jump.",
        "The rockers wear their real colours: World Tour's own paint for every piece of clothing, skin and hair. Half the band was white, grey or pale.",
        "Drum kits have brass cymbals and black shells, guitars have wooden necks, and mics and stands lost their black and white blotches.",
        "Create-a-Rocker: mixed pieces fit together, with no jagged waists, no skin through the clothes and one skin tone all over.",
        "Vita: the crashes and freezes in songs are fixed. Four separate causes were found and mended. With the stage or the band turned off, Triangle here turns them back on.",
        "Strobe lights light up the stage instead of turning the screen grey.",
        "Wide shots put the light on the stage, and New York's confetti falls in colour instead of standing as white noise.",
        "The band is lit by the stage's own lights: skin and hair keep their colours, the show's is on the shadows and edges.",
        "The menus name the right button for your keyboard, controller or guitar, and every option says what it does.",
        "The Tour looks better and says more: covers on the tracks, what each challenge changes, stars counting up.",
        "Playing online works again (its lobby crashed), with a new lobby: everyone's card, the song's cover and a chat.",
        "Lighter to run: the band and the light show take less work a frame, and look the same.",
        "The multiplier tells the truth: Guitar Hero's HUD shows x8 in Star Power (it stayed at x4), and a bass's x5, x10 and x12.",
        "Three or four players: everyone has their rock meter and score by their own highway.",
        "The HUD's corner texts no longer run over each other; the song's progress goes edge to edge.",
        "Long song names fit whole, and the last chord's flash no longer leaves a haze over the stage.",
        "Songs on a dark stage or the cover art load less and run lighter: the venue nobody sees isn't loaded any more.",
        "Fades and pop-ups darken the whole screen, and the classic title fills it.",
        "Hitting a note looks better: the fire starts right on the note, with livelier sparks and a cleaner flash.",
        "The title and loading screens fill the whole screen on phones, tablets and 16:10 monitors.",
        "The band turns around like people: moving into some moves they used to fold flat as paper for a moment.",
        "Star Power on stage: real sparks from the sparklers, and lightning you can see from the back of the venue.",
        "Venues: the stage now lights the floor and the crowd in front of it, faces keep their colour in close-ups, and light beams are softer.",
        "Held notes keep burning with a living flame, and long notes end softly instead of in a square cut.",
        "Effects and the band move at the right speed on screens faster than 60 fps.",
        "Star Power phrases no longer cover the whole picture in a blue haze.",
        "The whammy bar earns Star Power as easily at 144 or 240 fps as at 60.",
        "The singer's hands stay on the mic and its stand: the arm now reaches for what it is holding instead of closing on the air beside it.",
        "Arcade: a riff that comes back now comes back in the same lanes and with the same chords far more often, so what you learn the first time pays off.",
        "Star Power's lightning now leaps from your player's own instrument to the lights above (it left from an empty spot on the stage).",
        "The crowd holds up its own camera flashes and lighters, in the venue, instead of white dots over the picture. Camera cuts no longer flash an empty wall or a misplaced band for an instant, and lights piling up on a beat no longer white out the stage.",
        "Songs fill the whole screen: on phones held sideways and wide monitors the venue goes on to both edges, on 16:10 and 4:3 to the top and bottom. No more black bars.",
        "Bare elbows no longer come through jacket sleeves, and the band takes less work to animate.",
        "Guitars and basses have their strings, from the bridge to the nut: up close their necks were bare.",
        "Hits burst into proper fire, and held notes glow in their own colour.",
        "Less work for every device with the venues on: fewer pieces to draw, and quicker changes of the lights.",
        "Phones held upright: the menus are laid out for it. The main menu fits the screen with nothing cut off, the options show twice as many rows, the Tour, Career and calibration are big enough to read, and the buttons at the bottom match the menus.",
        "The menus' background fills the whole screen on any shape of phone or monitor (no more black bars), and the highway shown in Options no longer covers its values.",
        "Vita: the venues should run much faster and the game use far less memory. The band was sent to the graphics chip again for every piece of clothing, nine megabytes a frame; it goes once now, and is animated about twice as fast. If you turned venues off, turn them back on.",
        "Vita: made for slow memory cards. Songs load with far fewer reads of the card, and more of them are kept whole in memory while you play. Installing the VPK by hand once also gives the game about 100 MB more memory; updating from inside the game works as before.",
        "Arcade has its chords back, where the whole band lands together: crashes, downbeats, the first hit after a break. Fast runs stay runs, and choruses are fuller than verses.",
        "Controller setup: choosing menu buttons no longer takes lanes away in songs (L1 and R1 stopped playing). Setups you saved before work again as they are.",
        "ARCADE's charts are made anew. The part most worth playing leads, moving round the band as the song does, and one other part or the singing fills in under it. Fast riffs are tapping patterns across both hands instead of one key hammered, and the same riff is always the same pattern, so it can be learned.",
        "In Arcade, hold a long note with one hand and tap on with the other. Chords come only as fast as hands can play them. Every song, on every difficulty, in 4 and 5 lanes.",
        "The Classic menus: a bigger main menu, and the Tour in the same leather and lettering as the rest. The New menus mark your choice in one colour everywhere.",
        "The band's hands stay on the neck and on their wrists in the songs that have World Tour moves of their own.",
        "Controllers: L2 L1 R1 R2 and Triangle are the lanes from the start, no strum, and every button can be remapped in Options > Controls > Controllers.",
        "Local Battle for two to four players, chat in the online lobby, and any song can be played in Arcade from GET READY.",
        "The band plays like a band: the drummer's sticks sit in his fists, the singer's and guitarists' World Tour moments fade in and out over half a second instead of cutting, and a slow lean and weight shift that never repeats with the loop runs under every song. They keep their marks (no sliding or teleporting), and the close cameras keep the hands and heads in the picture.",
        "The main menu is Stage Dive's alone now: its own logo, black, red and gold list and player card, on every device; World Tour's soundcheck set and logo are gone from it, and the mode that shared the game's name is TOUR.",
        "The browser plays the same band as every other device: the page's band sprites are rebuilt from each release (the numbered loops after the first six were missing), so the band no longer breaks up or vanishes in a chorus. On a PC the game draws at 60 frames a second and asks for two samples of anti-aliasing above 1080p, so the fans no longer run for frames nobody sees.",
        "One release still updates every device: the Vita, the phone, Windows, Linux and the browser in it.",
        "YOUR OWN WORLD TOUR DISC: leave your Guitar Hero World Tour (Xbox 360) disc image (.iso) in Downloads (on the Vita, the memory card's root; on a phone, pick it in Options > Library) and the game brings its 18 real venues in by itself, with their own camera shots. Keep the image: updates that improve the import convert it again from it. Nothing to do on a PC.",
        "World Tour's own band from your disc: Axel, Judy, Johnny, Izzy and Casey on guitar, Pandora, Midori, Clive, Eddie and Lars on bass, Casey, Izzy, Judy and Axel singing, Lars, Eddie, Clive and Pandora on drums, in their own clothes with their own painted instruments and World Tour's drum kit, moving with World Tour's own playing loops. The band is in 3D by default (Options > Band look still has the pictures).",
        "World Tour's gameplay screen: the Rock meter's dome right of the highway, the score, multiplier and streak counter on the left, the highway at World Tour's angle. On your disc's venues the stage is World Tour's night: the lit band, the dark around it, coloured smoke, and the whole stage shown through the venue's own cameras.",
        "Three or four on one device now play side by side in one row, as World Tour's band does, each with their own meter and score by their highway. Singing works on every version (the computer's or the phone's own microphone), and the Vita stays at a steady 60 in songs and menus.",
        "FOUR ON THIS DEVICE: up to four local players, each with their own smaller highway and score; plug in three controllers or guitars, pick the song, then Versus or Co-op.",
        "GHSD: the band's close shots and the stages behind them now use the real Stage Dive geometry, textures and marks lifted from the game's own disc; the old stand-in venues are gone. The highway camera is unchanged.",
        "Guitar Hero: Stage Dive now updates every device from one release: the Vita, the phone, Windows and Linux all pick up the same build, and the update screen says what's coming before it downloads.",
        "The menus have Stage Dive's black, red and gold again: the selected row's wedge is a stage light, the panels are stitched leather, and the logo has a red rule under it. The highway itself is untouched.",
        "The band's close shots now use the real Stage Dive camera framing from the game's own camera QBs (the guitarist, singer, bassist and drummer), instead of an approximation.",
        "PLAY TOGETHER, their highway beside yours: in Versus and Co-op you now see the other player's highway next to your own, their notes hit and missed as they play them (their frets, whammy and Star Power come over the network and go through the same judging as a replay, a fifth of a second behind: their score on it matched their own to the point in tests), their name and part over it, the band's score or who's ahead at the top. And synced better: a song starts late enough for the slower device to have loaded it (each says how long its last song took; a big song on a Vita came in with its first notes gone), the song resumes from the earlier of where the two paused (the second to pause had played on a moment), and if you both press Resume at once you no longer go on apart (the host's countdown wins). In tests the two stayed within 16 ms all song, through a pause.",
        "CO-OP RESCUE: in co-op (two to four on one device, or two devices playing together) a player whose meter empties is OUT, not the band: their highway goes dark red, nothing they play counts, and the others see who's out. Set off Star Power and everyone out is SAVED, back in with a little under half a meter. The band fails only when its meter is empty: everyone out at once. And the screen with several playing is cleaner: the song's bar and card once at the top, in co-op the band's one score there (in a race, who's ahead and by how much), each player's meter and score in their own corner on the outside of their highway with their part over it, and the ratings, Star Power words, solos and popups over each one's own highway (they landed off to one side before).",
        "The band's hair fixed: since the last few versions the files that say which parts of each rocker's textures are hair (and which are the instrument) were missing, and so were the textures of the parts drawn on their own: hair was drawn as clothes (no hair dye, its locks' soft ends gone solid) and some guitar and clothing pieces had no texture. They're back, from a fresh bake of the band, and the singer's planted feet and her steadier mark from before are in it now too. On a PC or a phone the picture is anti-aliased (4x): the edges of hair, guitar necks and the highway's far lines no longer step and crawl. Every build is 39 MB smaller (a second copy of the band nothing read).",
        "The singer stands at her mic: the game pulled her back to her mark every frame by a point that swung 24 cm with each sway of her hips, so her whole body jerked side to side and her feet skated (7 to 8 cm a frame). Now it's her hips' stillest point (her sway: 10 to 20 cm, not 70), only her upper body turns to the crowd (her feet stay planted), her loop is four beats where she sings where she stands, and the mic-down loop is on the same spot: her planted feet move half a centimetre to a centimetre and a half a frame. The drummer is steadier on his stool for the same reason.",
        "The band in the stage view: on a PC or a phone (and on the Vita when they're big on the screen) each member is the whole model, not the small one with a quarter of the triangles and a blurred texture: sharper faces, hair, kit and guitars.",
        "Venues: the TVs and jumbotrons showed a test card's colour bars (Stage Dive plays video on them): now they're screens that are off. Walls the export painted with a bumpy surface's blue map are plain grey, and the slabs covered in a whole sheet of crowd figures (Starwood's blue and red panels, the Forum's banner) are gone (the game draws its own crowd). Every venue is made again with these.",
        "FOUR ON THIS DEVICE: pick it on the main menu with three controllers or guitars plugged in. All four play the same song at once, each with a smaller highway and their own score; Versus is a race, Co-op one band meter and Star Power bar shared between everyone.",
        "TWO ON THIS DEVICE (Play Together, then Two on this device): a second player on a controller or a guitar plugged into the same Vita, phone or PC, their own highway beside yours. Versus (the higher score wins, nobody fails out) or Co-op (one band: one Rock meter between you, one Star Power bar, the scores added up). Player 1 plays on the device itself (its buttons, keyboard or screen), Player 2 on the controller; with two plugged in, one each. Pick Player 2's part and difficulty, then the song and your own part as usual; Retry keeps you both.",
        "CREATE-A-ROCKER (Rockers, then MY ROCKER after the faces): your own singer, guitarist, bassist and drummer, made of anyone's parts. Name them, pick whose moves they have, then a head, hair, a top, arms and hands, legs and shoes from any of Stage Dive's eighteen (a part from a woman fits a man's body and the other way round) and an instrument from any of their kind; a skin tone, a hair colour and a colour each for the top, gloves, legs, shoes and instrument (their own, eight colours, black or white). SURPRISE ME makes one up. They play in every song once picked.",
        "PLAY TOGETHER, fixed: the song started on each device once it had loaded it (a Vita takes seconds), so the two played seconds apart all through, and each showed the other's score from that far back; now both load first and the song starts at one moment on both, and a device that stalls catches up by itself (tested with one loading 2.5 s slower: 10 ms apart). The results wait for the other's final score (each decided the winner on a score from before the last notes, or none, so the two could both say YOU WIN). A pause on either pauses both, and Resume counts down on both and goes on from the same place. Co-op is one band: one Rock meter between you (fail together), one Star Power bar (either one's phrases fill it, either one sets it off for both). Battle's attacks and knockouts cross as before.",
        "The band moves smoothly: the singer went from pose to pose six to thirteen times a second and stood still between (now every frame is in between her loops' poses), and so did everyone's Star Power jump and the drummer's count-in and last chord. With no drums charted (most downloaded songs) the drummer jolted every beat: he went straight to each stroke's landing; now he winds up and lands on the beat. A new stroke on another drum starts from where the last one left him. Out of a jump they no longer lurch half a metre across the stage (the jump travelled, and the loop they landed in was somewhere else).",
        "ROCKERS, redone: a tab for each member; their faces to pick from (or \"?\", a different one every song); a colour swatch each for their clothes, their hair and now their instrument too (the guitar, the bass, the drum kit, the mic stand: changing the clothes' colour no longer changes the guitar's); SURPRISE ME for a look made up at random, THEIR OWN LOOK to go back. Everything is a thing to tap, they turn when you drag them (or with the right stick), and held upright the choices are big with the rocker playing under them.",
        "The singer's hair: half of it was taken for clothes (her hair is laid out twice in the band's pictures, and only one was marked as hair), so its strands' ends were hard and a hair dye coloured only half her head. The same for the fifth bassist. Both are hair everywhere now.",
        "Held upright, the camera shows the band's own shots, everyone in the middle of the screen (the stage's picture had the guitarists off its sides), and the whole band pulled back until they fit across.",
        "Fingers that move like fingers: each joint of a guitarist's or bassist's fret hand only bends the way a finger bends, within its reach (the old way turned the joints any way at all, the \"broken fingers\"), the fingertip's pad on the string. The close-up from the neck now looks at the fret hand, so you see it play.",
        "Held upright, STAR POWER is a button that's always there (lit when it's ready) and works with your other fingers on the frets; it and PAUSE answer where they're drawn on every phone (on 16:9 phones the taps were tested over the picture). On its side, the corners reach into the black bars.",
        "Whammy on phones: rub the finger that holds a long note up and down. On a PC keyboard: hold H, ; or ' (Space is the open note, Shift Star Power: shown at the start of a song).",
        "Add the speakers' own delay (Options, Calibration), as Clone Hero has it: the delay your device reports for its sound (its speaker, Bluetooth headphones) is added to the audio offset by itself, and follows when you switch outputs.",
        "Vibration on phones uses the phone's own crisp click effects, a heavy click when Star Power goes on.",
        "Storage: phones deleted none of the updates they downloaded (each is the whole game, 140 MB); now they do, and old art from earlier builds is cleared. The Vita clears the files an update replaced once the new build starts, replays are capped, and songs' audio is shrunk in the background while the game is left alone in a menu (every song still downloads and plays either way).",
        "Downloads are faster, the Vita's most: each connection keeps far more in flight (a site an ocean away was held to a couple of hundred KB a second), writes reach the card in long runs, and the Vita runs at full speed while it downloads. A new song plays as soon as it's in: its audio isn't re-encoded first any more (that took a Vita minutes a song and made the menus lag; Options, Library turns it back on).",
        "Songs downloaded several at once can't mix their files any more (the unpacking shared one buffer between downloads).",
        "Any guitar or controller, on PC, phone and Vita (Options, Controls, Controllers): plug it in, press each fret, the strum, Star Power (or tilt) and the whammy once, and it plays as a guitar, strummed. PS3, Wii, Rock Band, Xbox and no-name guitars, adapters, pads; on a Vita the PS TV's controllers and the ones plugins add. An Xbox 360 guitar works as it comes, its tilt now Star Power.",
        "Guitarists and bassists: the fret hand stays in its place on the neck and the fingers do the playing (a finger a colour, a fret up for orange); it moves only when the part goes somewhere else on the neck, quickly, and glides only where a held note runs into the next. Before, it slid along the neck after every note (Come As You Are). Fingers that are up now lift clear of the strings, so you can see them press.",
        "Fast runs (Through the Fire and Flames): a pull-off lifted in the same instant the next note's fret comes down plays (the Vita reads its buttons 60 times a second, and both landed in one reading: the pull-off was lost however well you timed it), and played on the buttons or the screen, a note's late window reaches half way to the next note on its own fret, as Guitar Hero 3 gives hammer-ons and pull-offs. Strumming is judged as before.",
        "Phones held upright: the options' rows are twice as tall (they stood three millimetres apart, so a tap often landed on the row above or below), and a tap on a row only chooses it; its value changes with the arrows. Before, a stray tap could switch the scoring engine or turn on Sudden death without you seeing it.",
        "Asked whether to delete a song or a replay, a tap on the list no longer counts as yes (it deleted it), and the buttons say Delete and Keep. Jump goes on to the next letter; leaving Options or Downloads puts you back on them.",
        "Vibration on phones: a tick under your finger for each fret you press on the screen, and for buttons (Options, Controls: Light, Strong or Off).",
        "CALIBRATE has Clone Hero's two: audio (tap on the clicks) and video (tap as the gem crosses the line, for a TV or a slow screen), each with APPLY. On a phone a tap counts as your finger lands (it counted as it lifted, so the offset came out late), anywhere on the screen. Video offset is in Options too.",
        "The band stays on the stage: in some venues' other camera angles the guitarist or bassist stood in the air beyond the stage's edge (an angle that can't show them where they stand is left out now). Close-ups of the singer and the drummer frame them beside the highway, not behind it.",
        "Venues fixed: Will Heilm's Keep had a black hole in the stage, a white tiled floor and frozen orange flames; the Ice Cave a black horn in front of the riser; the Large Hadron Collider white shards round the stage; Carhenge see-through sheets over the band; Paris a ghost of a riser; the Sci-Fi stage a black bolt where the singer stands; Nashville blank grey slabs for its screens.",
        "PLAY TOGETHER (main menu): two devices play the same song at the same moment, each one's score racing the other's across the top. Any mix: Vita, phone, PC. On the same Wi-Fi (or one on the other's phone hotspot) they find each other; far apart, each types the other's code. No server, no port forwarding.",
        "Share songs between them: the song the host picks comes over by itself, and Share songs copies any of the other one's songs here (or all the ones you're missing).",
        "Sixteen songs come with the game now, made for Guitar Hero: Stage Dive: six new ones (glam rock, grunge, doom, hard rock, drop-D metal and pop punk) join the ten.",
        "The built-in songs sound like a band now, not a machine: real-sounding drums and cymbals, an organ instead of a synth pad, guitars through a valve amp and a speaker cabinet, leads played with hammer-ons and slides. The guitar you play is the one you hear most (a miss silences just it), and a note keeps its fret through a section.",
        "PLAY TOGETHER far away: one picks Host a game online and gets a room code, the other types it. Any Wi-Fi or phone data, any distance, no port forwarding: the two meet through free public meeting points, talk directly when their networks allow it, and through the meeting point when they don't. What goes through is encrypted with the room code.",
        "PLAY TOGETHER modes (the host picks): Versus, a race of scores; Battle, Star Power phrases become attacks thrown at the other player (empty their meter to win); Co-op, one band and one score, and one out of meter is carried by the other.",
        "A song with singing but no singing part charted: the singer sings when the recording does (its vocals track, if it has one, heard a moment ahead so the mic comes up for the first word, her mouth moving with the voice), or else in the verses and choruses, resting through intros, solos and instrumental breaks.",
        "The band plays what's in the song: the singer's mouth opens on the sung words (it flapped to the beat), no one starts before the first note, the bassist follows a bass line charted as rhythm, your own player plays your part at your difficulty, and in an instrumental the singer keeps the mic down.",
        "The band nods to the music: guitarists and bassists dip their heads on every beat, the singer a little too.",
        "Basses and guitars hang at the hips, out in front of each player: one bassist held his bass at his chest like a violin, another's was inside his belt buckle. The Star Power jump keeps the guitar in their hands too.",
        "Song downloads find everything the sites have: the search had quietly kept only charts with an Expert guitar part, and Chorus found nothing for an artist and a song name together (\"metallica one\").",
        "Dark dyed hair shows its strands instead of a flat black slab, and the drummer's close-up looks down over his cymbals at his face.",
        "No more mashing: holding a fret above a note's highest one stops it counting, as in Guitar Hero.",
        "Strum mode plays like Clone Hero: every note wants a strum except taps, and hammer-ons after a hit note; every extra strum breaks your streak.",
        "Singers hold the mic at the mouth and their mouths move with the words. Guitars are held right-handed, across the body, strings to the crowd.",
        "Phones: 32-bit phones work too. Updates also come from the game's own build branch, so every device keeps updating.",
        "Windows and Linux (AppImage) versions: full screen (F11 or Alt+Enter for a window), keyboard, controllers and USB guitars, and they update themselves.",
    };
    int n = (int)(sizeof(lines) / sizeof(lines[0]));
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    // a phone held upright shows the middle of the picture big: the panel narrow enough to be that middle, the title
    // over it, nothing under it
    float band_x, band_w;
    bool upright = plat_menu_band(&band_x, &band_w) > 0;
    if (upright) {
        font_draw_shadow(TITLE_FONT, "WHAT'S NEW", SCREEN_W / 2, 22, 52, RGBA(255, 236, 200, 255), ALIGN_CENTER);
        menu_alone = true;
    } else
        banner("WHAT'S NEW IN THIS BUILD");
    float px = upright ? 245 : 150, pw = upright ? 470 : 660, tx = px + 20, tw = pw - 40;
    float foot = 496;                   // (held upright, the panel down to the pad)
    if (upright) {
        menu_upright_foot(&foot);
        foot = foot < 400 ? 496 : foot - 14;
        gfx_2d_tall(menu_below());
    }
    panel(px, 96, pw, foot - 96);
    // the panel's rows, for the upright phone's view (it shows them big) and a finger dragging them up and down
    for (float ry = 100; ry < foot - 16; ry += 38)
        tap_item(px, ry, pw, 36, 0);
    // up and down scroll it when it runs past the panel
    static float scroll, bottom = 114;
    if (repeat & BTN_DOWN)
        scroll += 38;
    if (repeat & BTN_UP)
        scroll -= 38;
    float most = bottom - (foot - 26) > 0 ? bottom - (foot - 26) : 0;
    scroll = scroll < 0 ? 0 : scroll > most ? most : scroll;
    float y = 114 - scroll;
    gfx_clip(px, 100, pw, foot - (upright ? 108 : 112));        // (the last item ran down into "continue"; and a hair of the next line showed under the fade)
    for (int i = 0; i < n; i++) {
        float h;
        if (lang_now() != LANG_EN && tr(lines[i]) == lines[i])
            break;                      // (only the newest are in other languages, the first of them)
        if (y > -200 && y < foot)
            h = draw_wrapped(lines[i], tx, y, 18, tw, 6, RGBA(230, 230, 235, 255));
        else
            h = 18 * 3;
        y += h + 11;
    }
    gfx_clip_off();
    bottom = y + scroll;
    if (bottom - scroll > 488 && !upright)       // (more below: the panel's foot fading out, not a line cut in half)
        gfx_rect_grad(px + 1, 448, pw - 2, 40, RGBA(20, 24, 33, 0), RGBA(20, 24, 33, 255));
    // A Vita with its stage or its band turned off, as people had it while songs crashed there: one button puts them back
#ifdef __vita__
    const bool vita = true;
#else
    static int as_vita = -1;
    if (as_vita < 0)
        as_vita = getenv("GHV_STAGEASK") != NULL;       // tests: as the Vita has it
    const bool vita = as_vita;
#endif
    const bool dark = vita && (cfg.backdrop || cfg.no_band);
    if (!upright) {                     // (upright, the pad's OK under it says it)
        const char * items[] = {"btn_cross", "Continue", "btn_triangle", "Turn the stage and the band back on"};
        help_bar(items, dark ? 4 : 2);
    }
    draw_toast();
    gfx_end();
    if (dark && (pressed & BTN_TRIANGLE)) {
        cfg.backdrop = 0;
        cfg.no_band = cfg.band_pictures = false;
        cfg.light_fx = cfg.still_camera = false;
        config_save();
        say("The stage and the band are on (Options > Stage)");
    }
    if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
        news_read();
        go(S_TITLE);
    }
}

// --------------------------------------------------------------------------------------------------- calibration

static int by_double(const void * a, const void * b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void calibrate_screen(void)
{
    // Clone Hero's two: the audio (tap on the clicks you hear: what the sound and your taps lag, the audio offset) and
    // the video (tap as the gem crosses the line, in silence: what the screen and your taps lag, the video offset)
    static bool video;
    static int64_t t0_us;
    static int ids[MAX_TOUCH], idn;
    if (calib_fresh) {                  // the options' "Calibrate audio/video" asked for one of them
        video = calib_start_video;
        calib_fresh = false;
    }
    if (!calib_playing) {
        if (!video) {
            char dir[512];
            snprintf(dir, sizeof(dir), "%s", plat_asset_dir());
            size_t l = strlen(dir);
            if (l && dir[l - 1] == '/')
                dir[l - 1] = 0;
            const char * stem = "calib";
            if (audio_song_load(dir, &stem, 1)) {
                audio_song_fade(1, 0);
                audio_song_play(0, 0);
            }
        }
        t0_us = plat_now_us();
        calib_playing = true;
        calib_count = 0;
        idn = 0;
        for (int i = 0; i < pad.ntouch && idn < MAX_TOUCH; i++)
            ids[idn++] = pad.touch_id[i];       // a finger already down isn't a tap
    }
    double t = video ? (plat_now_us() - t0_us) / 1e6 : audio_song_time();
    // a tap: the button, or a finger landing anywhere on the picture, as it lands (as the frets are judged: on its lift
    // it came late by however long the finger stayed down, and the offset with it)
    bool tap = (pressed & BTN_CROSS) != 0;
    {
        int now_ids[MAX_TOUCH], n = 0;
        for (int i = 0; i < pad.ntouch && n < MAX_TOUCH; i++) {
            bool seen = false;
            for (int k = 0; k < idn; k++)
                seen |= ids[k] == pad.touch_id[i];
            // (anywhere but a button: on its side the help bar's strip, upright the pad's buttons)
            float tx = pad.touch_x[i], ty = pad.touch_y[i];
            bool button = portrait_menu ? on_pad_button(tx, ty) : ty >= SCREEN_H - 56;
            if (!seen && !button)
                tap = true;
            now_ids[n++] = pad.touch_id[i];
        }
        memcpy(ids, now_ids, sizeof(ids));
        idn = n;
    }
    // the beats are at 1.0 s and every half second after
    static double tapped_at = -9;
    if (tap && t > 0.6 && calib_count < 32) {
        double k = floor((t - 1.0) / 0.5 + 0.5);
        double off = t - (1.0 + k * 0.5);
        calib_hits[calib_count++] = off;
        tapped_at = now_s;
        if (cfg.haptics)
            plat_haptic(0.4f, 12);
    }
    // the middle half's average: a stray tap either side doesn't move it
    int measured = 0;
    if (calib_count) {
        double sorted[32];
        memcpy(sorted, calib_hits, sizeof(double) * calib_count);
        qsort(sorted, calib_count, sizeof(double), by_double);
        double sum = 0;
        int n = 0;
        for (int i = calib_count / 4; i < (calib_count * 3 + 3) / 4 && i < calib_count; i++) {
            sum += sorted[i];
            n++;
        }
        measured = n ? (int)floor(sum / n * 1000 + 0.5) : 0;
    }
    bool done = calib_count >= 8;
    if (pressed & BTN_SQUARE) {
        // the other one, from the start
        if (!video)
            audio_song_unload();
        video = !video;
        calib_playing = false;
        ui_sound(SND_UI_MOVE);
        pressed = repeat = 0;
        return;
    }
    if (pressed & BTN_CIRCLE || (done && (pressed & BTN_TRIANGLE)) || t > 58) {
        if (done && (pressed & BTN_TRIANGLE)) {
            if (video)
                // late taps (a slow screen): the highway is drawn this far ahead. Early taps (the sound behind the
                // picture, a Bluetooth headset): it's drawn behind, and that's a negative offset, not a broken one
                cfg.video_ms = clampi(measured, -300, 300);
            else {
                // with the hardware's latency applied, the offset is what's left of the measured delay after it
                int hw = cfg.hw_latency ? plat_audio_latency_ms(NULL) : 0;
                cfg.offset_ms = clampi(measured - (hw > 0 ? hw : 0), -300, 300);
                cfg.own_ms = 0;         // (their own way of pressing's in what's just been measured)
            }
            config_save();
            ui_sound(SND_UI_SELECT);
        } else
            ui_sound(SND_UI_BACK);
        if (!video)
            audio_song_unload();
        calib_playing = false;
        video = false;
        go(calib_from);
        if (calib_from == S_MAIN)
            menu_index = 7;         // back on CALIBRATE (M_CALIBRATE)
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(140, 140, 140, 255));
    banner(video ? "CALIBRATE VIDEO" : "CALIBRATE AUDIO");
    if (portrait_menu)
        menu_alone = true, menu_want0 = 216, menu_want1 = 744;     // (held upright: its words and its lines across the screen, the panel past both edges)
    panel(110, 100, 740, 380);
    char how[160];
    if (kb_prompts())
        snprintf(how, sizeof(how), "Press %s %s", keymap_key_name(KM_CROSS),
                 tr(video ? "as each gem crosses the line." : "on every click you hear."));     // (a piece put into a line: in the player's language by itself first)
    else {
        char line[120];
        snprintf(line, sizeof(line), touch_only ? "Tap the screen %s" : "Press {X} %s", tr(video ? "as each gem crosses the line." : "on every click you hear."));
        snprintf(how, sizeof(how), "%s", bt(line));
    }
    font_draw(res.ui, how, SCREEN_W / 2, 122, 28, RGBA(240, 235, 225, 255), ALIGN_CENTER);
    const float cx = SCREEN_W / 2, cy = 204;
    if (video) {
        // a strip of highway, a gem down it every half second onto the line, the line lighting as it's crossed
        const float top = 150, line = 236, speed = 150;
        gfx_rect(cx - 70, top, 140, line - top + 26, RGBA(0, 0, 0, 190));
        double ph = t < 1.0 ? 0.5 - (1.0 - t) : fmod(t - 1.0, 0.5);    // since the last crossing
        float flash = t < 1.0 ? 0 : (float)(1 - ph / 0.5);
        flash = flash * flash * flash;
        gfx_rect(cx - 70, line - 2, 140, 4, RGBA((int)(160 + 95 * flash), (int)(160 + 95 * flash), (int)(170 + 85 * flash), 255));
        for (int g = 0; g < 2; g++) {
            double until = (g == 0 ? 0.5 - ph : -ph);   // the next crossing, and the one just gone
            float y = line - (float)until * speed;
            if (y < top - 10 || y > line + 24)
                continue;
            gfx_sprite(atlas_get(res.game, "gem_normal_2"), cx - 26, y - 13, 52, 26, g == 1 ? RGBA(255, 255, 255, 120) : WHITE);
        }
    } else {
        // the clicks are heard, not seen: a light only when you tap (a lamp on the beat had people tap to it, and
        // measured the screen's lag, not the sound's)
        float lit = (float)(1 - (now_s - tapped_at) / 0.25);
        lit = lit < 0 ? 0 : lit;
        if (ui_new()) {
            // a round lamp in a dark well: a hairline ring, the glass dark till a tap lights it gold with a halo
            lamp(cx, cy, 44, RGBA(52, 60, 78, 255), RGBA(52, 60, 78, 255), 0, 0);
            lamp(cx, cy, 42, RGBA(8, 10, 15, 255), RGBA(8, 10, 15, 255), 0, 0);
            lamp(cx, cy, 34, RGBA((int)(44 + 211 * lit), (int)(40 + 190 * lit), (int)(36 + 110 * lit), 255),
                 RGBA((int)(28 + 227 * lit), (int)(28 + 158 * lit), (int)(30 + 34 * lit), 255), 0, 0);
            if (lit > 0) {
                gfx_blend(BLEND_ADD);
                lamp(cx, cy, 34, RGBA(255, 200, 90, 0), RGBA(255, 186, 64, 0), 34 + 30 * lit, RGBA(255, 186, 64, (int)(150 * lit)));
                gfx_blend(BLEND_ALPHA);
            }
        } else {
            gfx_rect(cx - 42, cy - 42, 84, 84, RGBA(0, 0, 0, 170));
            gfx_rect(cx - 36, cy - 36, 72, 72, RGBA((int)(70 + 185 * lit), (int)(50 + 150 * lit), (int)(20 + 60 * lit), 255));
        }
    }
    // every tap on a line: left of centre was early, right was late, the newest brightest
    const float lx = 230, lw = 500, ly = 286, range = 0.15f;    // +-150 ms across
    gfx_rect(lx, ly, lw, 4, RGBA(0, 0, 0, 200));
    float green = lw / 2 * 0.03f / range;
    gfx_rect(lx + lw / 2 - green, ly, green * 2, 4, RGBA(70, 200, 90, 220));
    gfx_rect(lx + lw / 2 - 1, ly - 10, 2, 24, WHITE);
    font_draw(res.ui, "early", lx, ly + 10, 16, RGBA(150, 200, 255, 255), ALIGN_LEFT);
    font_draw(res.ui, "late", lx + lw, ly + 10, 16, RGBA(255, 170, 120, 255), ALIGN_RIGHT);
    for (int i = 0; i < calib_count; i++) {
        float off = (float)calib_hits[i];
        off = off < -range ? -range : off > range ? range : off;
        float a = i == calib_count - 1 ? 1 : 0.35f + 0.5f * i / (calib_count ? calib_count : 1);
        gfx_rect(lx + lw / 2 + off / range * lw / 2 - 2, ly - 8, 4, 20, fade_alpha(RGBA(255, 230, 150, 255), a));
    }
    // how many of the eight needed
    gfx_rect(lx, 256, lw, 6, RGBA(0, 0, 0, 180));
    gfx_rect(lx, 256, lw * (calib_count > 8 ? 8 : calib_count) / 8.0f, 6, RGBA(255, 200, 90, 255));
    char s[96];
    if (calib_count)
        snprintf(s, sizeof(s), "%d taps   measured %+d ms", calib_count, measured);
    else
        snprintf(s, sizeof(s), "%s", "Waiting for your taps");
    font_draw(res.ui, s, SCREEN_W / 2, 326, 28, RGBA(255, 230, 160, 255), ALIGN_CENTER);
    {
        int hw = cfg.hw_latency ? plat_audio_latency_ms(NULL) : -1;
        if (hw >= 0)
            snprintf(s, sizeof(s), "Now: audio %+d ms + hardware %d ms   video %+d ms", cfg.offset_ms, hw, cfg.video_ms);
        else
            snprintf(s, sizeof(s), "Now: audio offset %+d ms   video offset %+d ms", cfg.offset_ms, cfg.video_ms);
    }
    font_draw(res.ui, s, SCREEN_W / 2, 366, 22, RGBA(200, 200, 200, 255), ALIGN_CENTER);
    if (done) {
        int hw = !video && cfg.hw_latency ? plat_audio_latency_ms(NULL) : 0;
        snprintf(s, sizeof(s), touch_only ? "APPLY sets the %s offset to %+d ms" : bt("{T} applies it: the %s offset becomes %+d ms"),
                 video ? "video" : "audio", measured - (hw > 0 ? hw : 0));
        font_draw(res.ui, s, SCREEN_W / 2, 408, 26, RGBA(120, 220, 255, 255), ALIGN_CENTER);
    }
    font_draw(res.ui, touch_only ? (video ? "AUDIO: calibrate the sound instead" : "VIDEO: calibrate the screen instead (a TV, a slow display)")
              : bt(video ? "{S}: calibrate the sound instead" : "{S}: calibrate the screen instead (a TV, a slow display)"),
              SCREEN_W / 2, 446, 18, RGBA(180, 180, 180, 255), ALIGN_CENTER);
    static const char * help[] = {"btn_cross", "Tap", "btn_square", "Audio / Video", "btn_triangle", "Apply", "btn_circle", "Cancel"};
    // (on a phone the screen itself is the tap: its own button would only count as the finger came off)
    static const char * help_touch_a[] = {"btn_square", "Video", "btn_triangle", "Apply", "btn_circle", "Cancel", "btn_cross", "Tap"};
    static const char * help_touch_v[] = {"btn_square", "Audio", "btn_triangle", "Apply", "btn_circle", "Cancel", "btn_cross", "Tap"};
    // the screen's taps are counted as the finger lands (above): one that lifts is no press as well (a tap on a screen
    // with nothing to tap comes as Cross as it lifts, and counted every tap twice, the second late)
    tap_btn(0, 0, SCREEN_W, SCREEN_H - 56, 0);
    if (touch_only)                     // (upright the pad's big button says Tap, and counts as it's pressed)
        help_bar(video ? help_touch_v : help_touch_a, portrait_menu ? 8 : 6);
    else
        help_bar(help, 8);
    gfx_end();
}

// ---------------------------------------------------------------------------------------------------------- main

static void scan_progress(int found, const char * converting)
{
    char t[160];
    if (converting)
        snprintf(t, sizeof(t), "ADDING  %s", converting);
    else
        snprintf(t, sizeof(t), "FINDING SONGS  %d", found);
    res_loading(1, t);
}

// The songs gone through while the pictures are unpacked and put up: on a thread of its own from the settings being read on, waited for where they're needed
static struct {
    volatile int state;                 // 0 not begun, 1 going, 2 done
    volatile int found;
    char name[120];                     // (what's being added, "" just looking)
    pthread_mutex_t lock;
} scan = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void scan_note(int found, const char * converting)
{
    pthread_mutex_lock(&scan.lock);
    scan.found = found;
    snprintf(scan.name, sizeof(scan.name), "%s", converting ? converting : "");
    pthread_mutex_unlock(&scan.lock);
}

static int scan_thread(void * arg)
{
    (void)arg;
    songs_scan(scan_note);
    __atomic_store_n(&scan.state, 2, __ATOMIC_RELEASE);
    return 0;
}

static void scan_begin(void)
{
#ifndef __EMSCRIPTEN__
    scan.state = 1;
    if (!plat_thread("songs", scan_thread, NULL, 2))
        scan.state = 0;
#endif
}

static void scan_wait(void)
{
    if (!scan.state)
        songs_scan(scan_progress);
    for (int k = 0; scan.state && __atomic_load_n(&scan.state, __ATOMIC_ACQUIRE) != 2; k++) {
        plat_sleep_us(4000);
        if (k % 25 != 24)               // (said ten times a second at most, and only when it takes that long)
            continue;
        char name[120];
        pthread_mutex_lock(&scan.lock);
        const int found = scan.found;
        memcpy(name, scan.name, sizeof(name));
        pthread_mutex_unlock(&scan.lock);
        scan_progress(found, name[0] ? name : NULL);
    }
    scan.state = 0;
}

// ----------------------------------------------------------------------------------------------- playing together
// PLAY TOGETHER: devices on the same Wi-Fi (or one on the other's hotspot) find each other; one picks the other, and
// they're in a lobby: the host picks the song (copied to the other if it hasn't it), each picks a part and difficulty,
// both ready, and it starts on both at the same moment, each one's score across the top of the other's screen
static int mp_list_sel, mp_list_top;
static double mp_sent_t, mp_note_t;
static char mp_note[120];           // a word on the screen for a moment ("couldn't reach them")
static char mp_want[256][96];       // songs asked for from the other's list, not yet asked of it
static int mp_want_n, mp_asked, mp_got_at_ask;
static const Song * mp_diffs_for;

static void mp_say(const char * t)
{
    snprintf(mp_note, sizeof(mp_note), "%s", t);
    mp_note_t = now_s;
}

static bool mp_by_code;             // the connection being tried is to an internet code
static double mp_code_t;            // since when

static void mp_address_typed(const char * t)
{
    uint32_t ip;
    uint16_t port;
    char mine[24];
    if (p2p_my_code(mine, sizeof(mine)) == 1) {
        uint32_t mi;
        uint16_t mport;
        if (p2p_parse_code(t, &mi, &mport) && p2p_parse_code(mine, &ip, &port) && mi == ip && mport == port) {
            mp_say("That's this one's own code: type the other one's");
            return;
        }
    }
    if (p2p_room_join(t)) {
        mp_by_code = false;
        mp_say("Joining the room...");
    }
#ifdef __EMSCRIPTEN__
    else
        mp_say("In the browser it's a room code (six letters and numbers, like K7Q2MX): the host's Host a game online shows it");
    (void)ip, (void)port;
#else
    else if (p2p_parse_code(t, &ip, &port)) {
        p2p_connect_code(ip, port);
        mp_by_code = true;
        mp_code_t = now_s;
    } else if (p2p_parse_address(t, &ip, &port)) {
        p2p_connect(ip, port);
        mp_by_code = false;
        mp_say("Connecting...");
    } else
        mp_say("That's not a room code (six letters and numbers, like K7Q2MX) or an address (like 192.168.1.5)");
#endif
}

// the round's over (the song finished, or quit): the other told, the lobby again
// a Tour together (lobby_screen): this one's score in the show just played; that show not counted yet, somebody's still on it; since when
enum { MT_SHOWS = RUN_SETS * 3 };
static Result mt_result;
static void mt_snapshot(void)
{
    mt_result = result;
    mt_met = game_goals_met();
    for (int i = 0; i < 3; ++i)
        game_goal_text(i, run.res_goal[i], sizeof(run.res_goal[i]));
}

static void mt_cleanup(void)
{
    if (mt_live) {
        run_unapply();
        mt_live = false;
    }
}
static int mt_mine;
static bool mt_wait;
static double mt_since;

static void mp_round_over(void)
{
    if (!mp_round)
        return;
    mp_round = false;
    MpState st = {0};
    bool sp;
    if (screen == S_RESULTS) {
        st.score = result.score;
        st.pct = result.notes_total ? result.notes_hit * 100 / result.notes_total : 0;
        st.failed = result.failed;
    } else {
        game_live(&st.score, &st.streak, &st.mult, &st.rock, &st.pct, &sp);
        st.failed = true;               // (left the song before its end: out of it)
    }
    st.done = true;
    if (mt_live && screen != S_RESULTS)
        mt_result = (Result){.failed = true}, mt_met = 0;
    mt_cleanup();
    mt_mine = st.score;
    mt_wait = mp_mode() == PM_TOUR, mt_since = now_s;
    mp_send_state(&st);
    mp_song_over();
    game_set_mods(NULL);
    game_set_run_items(NULL, 0, NULL, NULL, 0);
    mt_pedal_on = false;
    game_versus(NULL);
}

// TWO ON THIS DEVICE: how the two play (versus or co-op), the second player's part and difficulty; then the song and the
// first player's part as for one. The first plays on the device's own buttons (its keyboard, its screen), the second on a
// controller or guitar plugged in (with two plugged in, one each)
// the second player in the song just started: their part (or the nearest the song has) at their difficulty (or the
// nearest)
static void duo_begin(void)
{
    static const int order[] = {PART_GUITAR, PART_BASS, PART_DRUMS, PART_RHYTHM, PART_KEYS, PART_COOP};
    bool ok = false;
    for (int k = -1; k < 6 && !ok; k++) {
        int part = k < 0 ? duo_part : order[k];
        for (int d = 0; d < 4 && !ok; d++)
            ok = (duo_diff - d >= 0 && game_duo_start(part, duo_diff - d, duo_mode)) ||
                 (duo_diff + d <= 3 && game_duo_start(part, duo_diff + d, duo_mode));
    }
    if (!ok) {
        say("Player 2 has nothing to play in this song: Player 1 plays alone");
        return;
    }
    if (quad_armed) {
        static const int more0[] = {PART_BASS, PART_DRUMS};
        int more[2] = {more0[0], more0[1]}, mdiff[2] = {duo_diff, duo_diff}, nmore = 2;
        int first = 0;
        for (int k = 3; k > 0; k--)
            first = lobby_join[k].in ? k : first;
        if (first) {
            // (from the lobby: whoever else joined, their own parts and difficulties)
            nmore = 0;
            for (int k = first + 1; k < 4; k++)
                if (lobby_join[k].in)
                    more[nmore] = joined_part(k), mdiff[nmore++] = lobby_join[k].diff;
        }
        for (int k = 0; k < nmore; k++) {
            bool added = false;
            for (int d = 0; d < 4 && !added; d++)
                added = (mdiff[k] - d >= 0 && game_duo_add(more[k], mdiff[k] - d)) ||
                        (mdiff[k] + d <= 3 && game_duo_add(more[k], mdiff[k] + d));
            if (!added)
                say(k ? "Player 4 has nothing to play in this song" : "Player 3 has nothing to play in this song");
        }
    }
}

static void multi_screen(void)
{
    static double opened = -1;
    if (opened != screen_t) {           // the screen's first frame (go() came in the middle of the last one)
        opened = screen_t;
        if (!p2p_open(player_name(player_current())))
            mp_say("No network: connect this device to Wi-Fi (or the other one's hotspot)");
        p2p_code_begin();
    }
    bool waiting = p2p_state() == P2P_CONNECTING;
    if (mp_active()) {
        run_online = mt_wait = false;
        mp_row = 0;
        go(S_MLOBBY);
        return;
    }
    P2PPeer peers[12];
    int n = p2p_is_open() ? p2p_peers(peers, 12) : 0, rows = n + 2;     // (two on one device: GET READY's slots now)
    int room = p2p_room(NULL, 0);
    if (mp_go && !dl_typing) {
        // come from HOST A ROOM or JOIN WITH A CODE: that row, taken at once
        if (p2p_is_open() && !room && !waiting) {
            mp_row = n + (mp_go == 1 ? 0 : 1);
            pressed |= BTN_CROSS;
        }
        mp_go = 0;
    }
    if (dl_typing) {
        kb_update();
    } else {
        if (repeat & BTN_UP)
            mp_row = (mp_row + rows - 1) % rows;
        if (repeat & BTN_DOWN)
            mp_row = (mp_row + 1) % rows;
        if (mp_row >= rows)
            mp_row = rows - 1;
        if ((pressed & BTN_CIRCLE) && (waiting || room)) {
            ui_sound(SND_UI_BACK);      // stop trying, or leave the room (and stay)
            p2p_hangup();
            mp_say(room ? "Left the room" : "Stopped");
        } else if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            p2p_close();
            go(S_MAIN);
            menu_index = 4;     // (back on ONLINE)
            return;
        }
        if ((pressed & BTN_CROSS) && p2p_is_open()) {
            ui_sound(SND_UI_SELECT);
            if (mp_row < n) {
                mp_by_code = false;
                p2p_connect(peers[mp_row].ip, peers[mp_row].port);
                char t[80];
                snprintf(t, sizeof(t), "Connecting to %s...", peers[mp_row].name);
                mp_say(t);
            } else if (mp_row == n) {
                char code[8];
                mp_by_code = false;
                if (p2p_room_host(code, sizeof(code)))
                    mp_note[0] = 0;  // the relay connection is still pending
            } else {
                dl_typed[0] = 0;
                dl_typing = true;
                kb_apply = mp_address_typed;
                kb_title = "The room code (or an address)";
            }
        }
    }
    if (p2p_state() == P2P_LOST) {
        mp_say(mp_by_code ? "Couldn't reach them: check both codes were typed (each one types the other's). Some phone "
                            "networks don't let this through: try Wi-Fi"
                          : "Couldn't reach them: is the game open on ONLINE there, on the same network?");
        p2p_hangup();
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("ONLINE");
    // (held upright, the list's panel ends where the list does: what's under it gets the room)
    const float list_h = portrait_menu ? 142 + rows * 44 + 44 - 96 : 380;
    panel(40, 96, 500, list_h);
    if (ui_new())
        section_head("Nearby", 58, 112);
    else
        font_draw_shadow(res.ui, "Nearby", 60, 108, 22, RGBA(255, 230, 150, 255), ALIGN_LEFT);
    for (int i = 0; ui_new() && i < rows; i++)
        gfx_rect(56, 142 + i * 44, 468, 40, RGBA(0, 0, 0, 70));
    if (ui_new())
        select_bar(56, glide(GL_MP, 142 + mp_row * 44.0f), 468, 40, WHITE);     // (gliding to the row, as the other lists)
    for (int i = 0; i < rows; i++) {
        float y = 142 + i * 44;
        bool on = i == mp_row;
        if (ui_new())
            ;
        else if (on)
            select_bar(56, y, 468, 40, WHITE);
        else
            gfx_rect(56, y, 468, 40, RGBA(0, 0, 0, 70));
        tap_item(56, y, 468, 40, i - mp_row);
        if (i < n) {
            char t[80];
            snprintf(t, sizeof(t), "%s", peers[i].name);
            font_draw_fit(res.ui, t, 70, y + 4, 22, 300, on ? WHITE : RGBA(220, 220, 225, 255), ALIGN_LEFT);
            snprintf(t, sizeof(t), "%s, %d songs", peers[i].device, peers[i].songs);
            font_draw_fit(res.ui, t, 512, y + 8, 17, 170, RGBA(180, 180, 190, 255), ALIGN_RIGHT);
        } else
            font_draw(res.ui, i == n ? (room == 1 ? touch_only ? "Hosting a game online" : bt("Hosting a game online ({O}: close it)") : "Host a game online...")
                                     : "Type a room code (or an address)...",
                      70, y + 8, 20, on ? WHITE : RGBA(200, 200, 210, 255), ALIGN_LEFT);
    }
#ifdef __EMSCRIPTEN__
    if (false) {                        // (a page hears no one nearby: rooms only)
#else
    if (!n && p2p_is_open()) {
#endif
        float k = 0.6f + 0.4f * sinf((float)(now_s - opened) * 3);
        if (portrait_menu)
            font_draw(res.ui, "Looking for other devices nearby...", 290, 142 + rows * 44 + 10, 18, RGBA(206, 210, 222, (int)(255 * k)), ALIGN_CENTER);
        else if (ui_new()) {
            // the empty list's middle: a slow radar - rings widening out of a small lamp and fading, the words under
            float cx = 290, cy = 142 + rows * 44 + (476 - (142 + rows * 44)) / 2 - 14;
            for (int w = 0; w < 3; w++) {
                float ph = (float)fmod((now_s - opened) / 2.4 + w / 3.0, 1.0);
                float r = 14 + ph * 86;
                ring(cx, cy, r - 1.5f, r, RGBA(255, 186, 64, (int)(150 * (1 - ph) * (1 - ph))));
            }
            lamp(cx, cy, 9, RGBA(255, 220, 140, 255), RGBA(230, 150, 40, 255), 22, RGBA(255, 186, 64, (int)(70 * k)));
            font_draw(res.ui, "Looking for other devices nearby...", cx, cy + 108, 18, RGBA(206, 210, 222, (int)(255 * k)), ALIGN_CENTER);
        } else
        font_draw_fit(res.ui, "Looking for other devices nearby...", 60, 142 + rows * 44 + 8, 18, 460,
                      RGBA(200, 200, 210, (int)(255 * k)), ALIGN_LEFT);
    }
    panel(560, 96, 360, 380);
    if (!waiting) {
        // (held upright: under the list, the panel alone)
        menu_first = 96 + list_h + 6;
        menu_sec[0] = 560, menu_sec[1] = 920, menu_sec[2] = 96, menu_sec[3] = 476;
    }
    char me[48], code[24], t[160];
    p2p_my_address(me, sizeof(me));
    float y = 112;
    if (room) {
        // a room: its code to pass on (hosting), and how it's going
        p2p_room(code, sizeof(code));
        font_draw_fit(res.ui, room == 1 ? "Room code" : "Joining room", 578, y, 18, 324, RGBA(200, 200, 210, 255), ALIGN_LEFT);
        font_draw_shadow(TITLE_FONT, code, 578, y + 24, 52, RGBA(255, 222, 120, 255), ALIGN_LEFT);
        y += 92;
        if (room == 1) {
            const char *hint = lang_now() == LANG_PT ? "Os outros jogadores digitam o código em Online. Até 4 jogadores."
                                                      : "Up to three friends can enter this code in Online.";
            draw_wrapped(hint, 578, y, 17, 324, 3, RGBA(225, 225, 230, 255));
        }
        draw_wrapped(p2p_room_status(), 578, y + 72, 17, 324, 3, RGBA(150, 220, 255, 255));
    } else {
#ifdef __EMSCRIPTEN__
        static const char * const how[] = {
            "In the browser: one picks Host a game online and gives the others the code it shows; they pick Type a room "
            "code. Up to four players, with the Vita, phone and PC game too.",
            "(Two on this device works here as well.)",
        };
#else
        static const char * const how[] = {
            "Same Wi-Fi, or one on the other's phone hotspot: open ONLINE on both and pick the other one here.",
            "Far apart, on any Wi-Fi or phone data: one picks Host a game online and gives the others the code it shows "
            "(up to four players).",
        };
#endif
        if (ui_new()) {
            section_head("How to play", 578, y);
            y += 32;
        }
        for (int i = 0; i < 2; i++)
            y += draw_wrapped(how[i], 578, y, 18, 324, 4, RGBA(225, 225, 230, 255)) + 10;
    }
    if (ui_new()) {
        section_head("This device", 578, 340);
    }
    snprintf(t, sizeof(t), "This one: %s", player_name(player_current()));
    font_draw_fit(res.ui, t, 578, 380, 20, 324, RGBA(255, 236, 190, 255), ALIGN_LEFT);
#ifndef __EMSCRIPTEN__
    const bool pt = lang_now() == LANG_PT;
    const char *address = !p2p_is_open() ? (pt ? "Sem rede" : "No network") :
                          me[0] == '?' ? (pt ? "IP indisponível" : "IP unavailable") : me;
    snprintf(t, sizeof(t), "%s: %s", pt ? "Endereço" : "Address", address);
    if (p2p_rooms_only())
        font_draw_fit(res.ui, pt ? "Só por código de sala (sem UDP)" : "Room codes only (UDP unavailable)",
                      578, 438, 16, 324, RGBA(255, 205, 135, 255), ALIGN_LEFT);
    font_draw_fit(res.ui, t, 578, 410, 20, 324, RGBA(255, 236, 190, 255), ALIGN_LEFT);
#endif
    if (waiting && mp_by_code) {
        // the other one may still be typing this one's code: say so, and how long it's been
        float k = 0.6f + 0.4f * sinf((float)now_s * 3);
        snprintf(t, sizeof(t), "Reaching them... %d s   (they type your code too)", (int)(now_s - mp_code_t));
        font_draw_fit(res.ui, t, SCREEN_W / 2, 482, 18, 860, RGBA(150, 220, 255, (int)(255 * k)), ALIGN_CENTER);
    }
    if (mp_note[0] && now_s - mp_note_t < 6 && !(waiting && mp_by_code))
        font_draw_fit(res.ui, mp_note, SCREEN_W / 2, 482, 18, 860, RGBA(255, 200, 150, 255), ALIGN_CENTER);
    static const char * help[] = {"btn_cross", "Connect", "btn_circle", "Back"};
    static const char * help_wait[] = {"btn_circle", "Stop"};
    static const char * help_room[] = {"btn_circle", "Leave the room"};
    if (room)
        help_bar(help_room, 2);
    else if (waiting)
        help_bar(help_wait, 2);
    else
        help_bar(help, 4);
    if (dl_typing)
        kb_draw();
    draw_toast();
    gfx_end();
}

// the part and difficulty rows: what the song has (sel_diffs), stepped through
// Arcade together: the lobby's "part" is how many lanes (0 four, 1 five), its difficulties any part's
static bool mp_arc(void)
{
    return mp_mode() == PM_ARCADE || (mp_mode() == PM_TOUR && mp_tour(NULL) && mp_plan.arcade);
}

static int mp_diffs(int part)
{
    if (!mp_arc())
        return sel_diffs[part];
    int all = 0;
    for (int p = 0; p < PART_COUNT; p++)
        all |= p == PART_VOCALS ? 0 : sel_diffs[p];
    return all;
}

static const char * mp_part_name(int part)
{
    return mp_arc() ? (part == 1 ? "5-Lane" : "4-Lane") : part_name(part);
}

static void mp_step_part(Song * s, int d, int * part, int * diff)
{
    if (!s)
        return;
    if (mp_arc()) {
        *part = (*part == 1) ^ (d != 0);
        for (int k = DIFF_COUNT - 1; k >= 0 && !(mp_diffs(0) & 1 << *diff); k--)
            if (mp_diffs(0) & 1 << k)
                *diff = k;
        return;
    }
    for (int k = 0; k < PART_COUNT; k++) {
        *part = (*part + d + PART_COUNT) % PART_COUNT;
        if (sel_diffs[*part])
            break;
    }
    if (!(sel_diffs[*part] & 1 << *diff))
        for (int k = DIFF_COUNT - 1; k >= 0; k--)
            if (sel_diffs[*part] & 1 << k) {
                *diff = k;
                break;
            }
}

#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
// Tests: two (or more) copies playing together on one machine, hidden, with nothing pressed (GHV_MPAUTO=host|join,
// GHV_P2P_LOOPBACK=1 so they hear each other, GHV_MPSONG a folder name's part, GHV_PART/GHV_DIFF, GHV_MPMODE 0..9,
// GHV_AUTOPLAY=1). The host waits; a guest connects to the first copy it hears; the host picks; both get ready
static void mp_auto(void)
{
    static int role = -1;
    if (role < 0) {
        const char * e = getenv("GHV_MPAUTO");
        role = !e ? 0 : !strcmp(e, "host") ? 1 : !strcmp(e, "roomhost") ? 3 : !strcmp(e, "roomjoin") ? 4 : 2;
        if (role) {
            p2p_open(player_name(player_current()));
            go(S_MULTI);
        }
    }
    if (!role)
        return;
    // a room (far away, through the relay): the host writes its code to GHV_MPROOMFILE, the guests read it there
    static bool roomed;
    const char * rf = getenv("GHV_MPROOMFILE");
    if (role == 3 && !roomed && rf) {
        char code[16];
        if (p2p_room_host(code, sizeof(code))) {
            FILE * f = fopen(rf, "w");
            if (f) {
                fprintf(f, "%s\n", code);
                fclose(f);
            }
            roomed = true;
            plat_log("mpauto: hosting room %s", code);
        }
    }
    if (role == 4 && !roomed && rf) {
        FILE * f = fopen(rf, "r");
        char code[16] = "";
        if (f) {
            if (!fgets(code, sizeof(code), f))
                code[0] = 0;
            fclose(f);
        }
        code[strcspn(code, "\r\n")] = 0;
        if (code[0] && p2p_room_join(code)) {
            roomed = true;
            plat_log("mpauto: joining room %s", code);
        }
    }
    if (role >= 3) {
        static double said;
        if (now_s - said > 3) {
            said = now_s;
            plat_log("mpauto: room says \"%s\"", p2p_room_status());
        }
        role = mp_active() ? (role == 3 ? 1 : 5) : role;
    }
    static double tried;
    if (role == 2 && !mp_active() && p2p_state() != P2P_CONNECTING && now_s - tried > 1) {
        P2PPeer pe[8];
        int np = p2p_peers(pe, 8), best = -1;
        for (int i = 0; i < np; i++)            // (the host: the first copy started, on the first port)
            if (best < 0 || pe[i].port < pe[best].port)
                best = i;
        if (best >= 0) {
            tried = now_s;
            p2p_connect(pe[best].ip, pe[best].port);
            plat_log("mpauto: connecting to %s on port %d", pe[best].name, pe[best].port);
        }
    }
    if (getenv("GHV_MPLOOP") && screen == S_RESULTS && mp_round && now_s - screen_t > 4) {
        mp_round_over();                // tests: on from the results by itself (a Tour's shows one after another)
        go(S_MLOBBY);
    }
    if (!mp_active() || screen != S_MLOBBY || (mp_mode() == PM_TOUR && (mt_wait || mp_tour(NULL) > MT_SHOWS)))
        return;
    if (role == 5)
        role = 2;                       // (in the room: a guest as any other)
    static bool picked;
    int want_n = getenv("GHV_MPPLAYERS") ? atoi(getenv("GHV_MPPLAYERS")) : 2;
    if (role == 1 && !picked && mp_players() >= want_n && mp_mode_can(atoi(getenv("GHV_MPMODE") ? getenv("GHV_MPMODE") : "0"))) {
        const char * want = getenv("GHV_MPSONG");
        for (int i = 0; want && i < songs_count(); i++)
            if (strstr(songs_get(i)->folder, want)) {
                if (getenv("GHV_MPMODE"))
                    mp_set_mode(atoi(getenv("GHV_MPMODE")));
                mp_choose(songs_get(i));
                picked = true;
                plat_log("mpauto: picked %s", songs_get(i)->folder);
                break;
            }
    }
    static bool talked;
    if (getenv("GHV_MPSAY") && !talked && mp_song()) {
        mp_send_chat(getenv("GHV_MPSAY"));          // tests: a line in the lobby's chat
        talked = true;
    }
    if (mp_song() && (mp_mode() != PM_TOUR || mp_tour(NULL)) && !mp_am_ready() && mp_start_at() <= 0 && !getenv("GHV_MPWAIT")) {      // (GHV_MPWAIT: never ready)
        int part = getenv("GHV_PART") ? atoi(getenv("GHV_PART")) : 0, diff = getenv("GHV_DIFF") ? atoi(getenv("GHV_DIFF")) : 3;
        mp_pick(part, diff);
        mp_ready(true);
        plat_log("mpauto: ready");
    }
}
#endif

// The host owns the campaign. Guests receive only the current show's rules.
static const char * mt_stage(int show)
{
    return run_zones[((show - 1) / 3) % RUN_SETS];
}

static void mt_plan(void)
{
    mp_plan = (MpTourPlan){.cycle = (run.set / RUN_SETS) % 256, .size = run.size, .arcade = run.arcade, .ndebuff = run.ndebuff, .hype = run.hype};
    for (int i = 0; i < 3; i++) {
        mp_plan.debuff[i] = run.debuff[i];
        mp_plan.goal[i] = run.goal[i];
        int sh = (int)(run.share[i] * 1000 + 0.5f);
        mp_plan.share_lo[i] = sh & 255;
        mp_plan.share_hi[i] = sh >> 8;
        run.share[i] = sh / 1000.f;
    }
    for (int i = 0; i < RUN_SLOTS; i++) {
        mp_plan.pedal[i] = run.pedal[i] + 1;
        mp_plan.level[i] = run.plevel[i];
    }
}

static bool mt_host_pick;

static void mt_choose(Song *song)
{
    mt_host_pick = true;
    int32_t tot[MP_PLAYERS];
    mp_tour(tot);
    mt_plan();
    mp_diffs_for = NULL;
    mp_tour_set(1 + run.song + 3 * (run.set % RUN_SETS), tot);
    mp_choose(song);
}

static void mt_receive(int show)
{
    memset(&run, 0, sizeof(run));
    run.set = (show - 1) / 3 + mp_plan.cycle * RUN_SETS;
    run.endless = mp_plan.cycle != 0;
    run.song = (show - 1) % 3;
    run.size = mp_plan.size < 4 ? mp_plan.size : 0;
    run.arcade = mp_plan.arcade <= 2 ? mp_plan.arcade : 0;
    run.ndebuff = mp_plan.ndebuff <= 3 ? mp_plan.ndebuff : 0;
    run.hype = !!mp_plan.hype;
    for (int i = 0; i < 3; i++) {
        run.debuff[i] = mp_plan.debuff[i] < RD_COUNT - 1 ? mp_plan.debuff[i] : 0;
        run.goal[i] = mp_plan.goal[i] < 6 ? mp_plan.goal[i] : 0;
        run.share[i] = (mp_plan.share_lo[i] + 256 * mp_plan.share_hi[i]) / 1000.f;
        if (run.share[i] > (run.goal[i] == 5 ? 12.f : 1.f))
            run.share[i] = 1.f;
    }
    for (int i = 0; i < RUN_SLOTS; i++) {
        run.pedal[i] = mp_plan.pedal[i] <= RP_COUNT ? (int)mp_plan.pedal[i] - 1 : -1;
        run.plevel[i] = mp_plan.level[i] <= 3 ? mp_plan.level[i] : 1;
    }
}

#ifndef __vita__
static void mt_check_plan(void)
{
    mt_plan();
    __typeof__(run) host = run;
    int show = 1 + run.song + 3 * (run.set % RUN_SETS);
    mt_receive(show);
    if (host.size != run.size || host.arcade != run.arcade || host.set != run.set || host.song != run.song ||
        host.ndebuff != run.ndebuff || host.hype != run.hype || memcmp(host.pedal, run.pedal, sizeof(run.pedal)) ||
        memcmp(host.plevel, run.plevel, sizeof(run.plevel)) || memcmp(host.goal, run.goal, sizeof(run.goal)) ||
        memcmp(host.share, run.share, sizeof(run.share)) || memcmp(host.debuff, run.debuff, sizeof(run.debuff)) ||
        strcmp(mt_stage(show), run_zones[run.set % RUN_SETS]))
        exit(2);
    run = host;
    plat_log("tour plan %d OK", show + run.set / RUN_SETS * MT_SHOWS);
}
#endif

// the pedal each takes into a show, better as the tour goes on (none, unless they pick one)
static int mt_pedal = -1;
static int mt_level(int show)
{
    return show >= 5 ? 3 : show >= 3 ? 2 : 1;
}

static bool mt_fits(int pd, int part)
{
    return pd < 0 || (pd < RP_COUNT && (rpedal[pd].who & (part == PART_DRUMS ? 2 : part == PART_VOCALS ? 4 : 1)));
}

static GameMods mt_mods(int pd, int show)
{
    GameMods m = run_mods();
    if (pd >= 0 && pd < RP_COUNT)
        pedal_mods(&m, pd, mt_level(show));
    return m;
}

static void mt_begin(void)
{
    const int32_t none[MP_PLAYERS] = {0};
    mt_wait = mt_host_pick = false;
    mp_ready(false);
    mp_tour_set(0, none);
    run_online = true;
#ifndef __vita__
    if (getenv("GHV_MPAUTO") && mp_song()) {
        memset(&run, 0, sizeof(run));
        for (int k = 0; k < RUN_SLOTS; k++)
            run.pedal[k] = -1;
        run.seed = 1317, run.on = true, run.diff = DIFF_EXPERT, run.size = 1;
        run_deal();
        mt_choose(mp_song());
    }
#endif
}

// the show's over: everybody's score counted once they've all finished it (or half a minute on, or they've gone)
static void mt_count(void)
{
    if (!mt_wait || !p2p_hosting() || mp_mode() != PM_TOUR)
        return;
    bool all = true;
    for (int r = 0; r < mp_rn; r++) {
        const MpState * ps = mp_player_state(mp_rp[r]);
        if (mp_player_on(mp_rp[r]) && !(ps && ps->done))
            all = false;
    }
    if (!all && now_s - mt_since < 30)
        return;
    int32_t tot[MP_PLAYERS];
    const int show = mp_tour(tot);
    mt_result.score = mt_mine;
    for (int r = 0; r < mp_rn; r++) {
        const MpState * ps = mp_player_state(mp_rp[r]);
        if (ps && mp_rp[r] >= 0 && mp_rp[r] < MP_PLAYERS) {
            tot[mp_rp[r]] += ps->score;
            mt_result.score += ps->score;
            mt_result.failed |= ps->failed;
        }
    }
    tot[mp_me() < 0 ? 0 : mp_me()] += mt_mine;
    mt_wait = false;
    run_after(&mt_result);
    mp_tour_set(0, tot);
    plat_log("tour: show %d over: %d %d %d %d", show, (int)tot[0], (int)tot[1], (int)tot[2], (int)tot[3]);
#ifndef __vita__
    if (getenv("GHV_MPAUTO") && run.on) {
        int next = songs_find(run.choice[0]);
        if (next >= 0)
            mt_choose(songs_get(next));
        return;
    }
#endif
    go(S_ROGUE);
}

static void lobby_screen(void)
{
    static int part = 0, diff = DIFF_EXPERT;
#ifndef __vita__
    static bool part_set;
    if (!part_set) {
        // tests: GHV_PART/GHV_DIFF as the lobby's own pick
        part_set = true;
        if (getenv("GHV_PART"))
            part = atoi(getenv("GHV_PART"));
        if (getenv("GHV_DIFF"))
            diff = atoi(getenv("GHV_DIFF"));
        if (part < 0 || part >= PART_COUNT)
            part = 0;
        if (diff < 0 || diff >= DIFF_COUNT)
            diff = DIFF_EXPERT;
    }
#endif
    if (!mp_active()) {
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
            p2p_hangup();
            go(S_MULTI);
            return;
        }
    }
    Song * s = mp_song();
    if (s != mp_diffs_for) {
        mp_diffs_for = s;
        if (s) {
            read_diffs(s);
            if (!mp_arc() && !sel_diffs[part])
                mp_step_part(s, 1, &part, &diff);
            mp_step_part(s, 0, &part, &diff);
        }
    }
    // (into Arcade or out of it: what was picked was an instrument, and is lanes, or the other way)
    static int mode_was, part_was;
    static bool was_arc;
    if (mp_arc() != was_arc && mp_start_at() <= 0) {
        if (mp_arc()) {
            part_was = part;
            part = cfg.arcade == 2 ? 1 : 0;
        } else
            part = part_was;
        if (s) {
            if (!mp_arc() && !sel_diffs[part])
                mp_step_part(s, 1, &part, &diff);
            mp_step_part(s, 0, &part, &diff);
        }
        mp_ready(false);                // (it isn't what they said yes to)
    }
    if (p2p_hosting() && mp_active() && mp_start_at() <= 0) {
        if (mp_mode() == PM_TOUR && (mode_was != PM_TOUR || !run_online))
            mt_begin();
        mt_count();
        if (screen != S_MLOBBY)
            return;
    }
    if (mt_host_pick && p2p_hosting() && mp_mode() == PM_TOUR) {
        mt_host_pick = false;
        part = run.arcade ? run.arcade - 1 : run.part;
        diff = run.diff;
    }
    if (!p2p_hosting() && mt_wait && now_s - mt_since > 1 && mp_song() != s)
        mt_wait = false;                // (the host's on to the next)
    s = mp_song();
    was_arc = mp_arc();
    mode_was = mp_mode();
    int32_t mt_tot[MP_PLAYERS] = {0};
    const int mt_show = mp_mode() == PM_TOUR ? mp_tour(mt_tot) : 0;
    static int mt_show_was;
    if (mt_show != mt_show_was)
        mt_show_was = mt_show, mt_wait = false;
    const bool mt_over = mt_show > MT_SHOWS, mt_board = mt_show && !mt_over && mp_pedals_can();
    if (!mt_fits(mt_pedal, part))
        mt_pedal = -1;
#ifndef __vita__
    if (getenv("GHV_TOURPEDAL"))
        mt_pedal = atoi(getenv("GHV_TOURPEDAL"));       // tests: this one
#endif
    mp_pedal(mt_board ? mt_pedal : -1);
    bool host = p2p_hosting();
    double start = mp_start_at();
    enum { L_SONG, L_MODE, L_PART, L_DIFF, L_READY, L_SHARE, L_CHAT, L_LEAVE, L_ROWS };
    if (dl_typing && (start > 0 || !mp_active())) {
        dl_typing = false;              // (the song's about to start: the keyboard goes)
        kb_apply = NULL, kb_title = NULL;
        kb_sync();
    }
    if (dl_typing) {
        kb_update();
        pressed = repeat = 0;
    }

    if (mp_active() && start <= 0) {
        if (repeat & BTN_UP)
            mp_row = (mp_row + L_ROWS - 1) % L_ROWS;
        if (repeat & BTN_DOWN)
            mp_row = (mp_row + 1) % L_ROWS;
        int lr = repeat & BTN_LEFT ? -1 : repeat & BTN_RIGHT ? 1 : 0;
        if (lr && mp_row == L_MODE && host && !mp_am_ready() && !mt_wait) {
            mp_set_mode(mp_mode() + lr);
            ui_sound(SND_UI_MOVE);
        } else if (lr && mp_row == L_MODE && !host)
            mp_say("The host chooses the mode");
        if (lr && s && !mp_am_ready()) {
            if (mp_row == L_SHARE && mt_board)
                do
                    mt_pedal = (mt_pedal + 1 + lr + RP_COUNT + 1) % (RP_COUNT + 1) - 1;
                while (!mt_fits(mt_pedal, part));
            else if (mp_row == L_PART)
                mp_step_part(s, lr, &part, &diff);
            else if (mp_row == L_DIFF)
                for (int k = 0; k < DIFF_COUNT; k++) {
                    diff = (diff + lr + DIFF_COUNT) % DIFF_COUNT;
                    if (mp_diffs(part) & 1 << diff)
                        break;
                }
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            const bool about_song = mp_row == L_SONG || mp_row == L_READY || mp_row == L_PART || mp_row == L_DIFF || mp_row == L_MODE;
            if (mt_show && about_song && mt_wait)
                mp_say("The others are still on stage");
            else if (mt_over && about_song) {
                if (host)
                    mt_begin();
                else
                    mp_say("The host starts a new tour");
            } else if (mp_mode() == PM_TOUR && host && (mp_row == L_SONG || (!mt_show && about_song))) {
                if (!mp_am_ready()) {
                    int32_t totals[MP_PLAYERS];
                    mp_tour(totals);
                    mp_tour_set(0, totals);
                    run_online = true;
                    rogue_enter();
                    return;
                }
            } else if (mp_mode() == PM_TOUR && !mt_show && about_song) {
                mp_say("Waiting for the host to choose a show");
            } else if (mp_row == L_SONG && host) {
                mp_picking = true;
                go(songs_count() ? S_SONGS : S_EMPTY);
                return;
            } else if (mp_row == L_READY || mp_row == L_PART || mp_row == L_DIFF || mp_row == L_MODE) {
                if (!s)
                    mp_say(host ? "Pick a song first" : "Waiting for the song");
                else
                    mp_ready(!mp_am_ready());
            } else if (mp_row == L_SHARE && mt_board) {
                mp_say("Left and right: another pedal");
            } else if (mp_row == L_SHARE) {
                mp_list_sel = mp_list_top = 0;
                mp_ask_list();
                go(S_MSHARE);
                return;
            } else if (mp_row == L_CHAT) {
                dl_typed[0] = 0;
                dl_typing = true;
                kb_library = false;
                kb_apply = mp_send_chat;
                kb_title = "Say to everyone";
            } else if (mp_row == L_LEAVE) {
                p2p_hangup();
                go(S_MULTI);
                return;
            }
        }
        if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            if (mp_am_ready())
                mp_ready(false);
            else {
                p2p_hangup();
                go(S_MULTI);
                return;
            }
        }
        mp_pick(part, diff);
    }
    // the start's agreed: the song's loaded now (a Vita takes seconds; the song started when each had loaded it, so they
    // played apart by that), and its time put on the shared schedule: song time 0 a moment after the start, on both
    if (start > 0 && s) {
        int idx = songs_find(s->folder);
        game_versus(p2p_other());
        game_versus_mode(mt_show ? PM_COOP : mp_mode());
        if (mp_mode() == 1)
            game_battle(-1);            // (its rival is the other device's player: game_versus_mode)
        double load0 = plat_now_us() / 1e6;
        const bool arc = mp_arc();
        game_arcade_together(arc);
        game_set_arcade(arc ? part == 1 ? 2 : 1 : 0);
        if (mt_show)
            game_force_venue(mt_stage(mt_show));
        {
            if (mt_show) {
                if (!host)
                    mt_receive(mt_show);
                mt_live = true;
                run_apply();
            }
            const GameMods mine = mt_show ? mt_mods(mt_board ? mt_pedal : -1, mt_show) : (GameMods){0};
            game_set_mods(mt_show ? &mine : NULL);
            game_set_goals(0, NULL, NULL, NULL, NULL);
            game_set_run_items(mt_board && mt_pedal >= 0 ? &mt_pedal : NULL, mt_board && mt_pedal >= 0 ? 1 : 0, NULL, NULL, 0);
            mt_pedal_on = mt_show != 0;
        }
        const bool began = idx >= 0 && game_start(s, part, diff);
        if (mt_show)
            game_force_venue(NULL);
        if (began) {
            if (mt_live) {
                run_hud();
                run.hype = 0;
            }
            sel = idx;
            mp_load_took(plat_now_us() / 1e6 - load0);
            mp_started();
            {
                // each other player's highway beside this one's (not in a battle, nor for a singer): "them" of two
                // players first, then the rest in the host's order
                mp_rn = 0;
                const int th = p2p_hosting() ? 1 : 0;
                for (int k = -1; k < mp_players() && mp_rn < 3; k++) {
                    int p = k < 0 ? th : k;
                    if ((k >= 0 && p == th) || p == mp_me() || !mp_player_on(p))
                        continue;
                    int tp, td;
                    mp_player_pick(p, &tp, &td);
                    mp_rp[mp_rn] = p;
                    game_net_join(mp_rn, mp_player_name(p), tp >= 0 && td >= 0 ? tp : PART_VOCALS, td, mt_show ? PM_COOP : mp_mode());
                    if (mt_board) {
                        const GameMods theirs = mt_mods(mp_player_pedal(p), mt_show);
                        game_net_mods(mp_rn, &theirs);
                    }
                    mp_rn++;
                }
                game_net_fast(mp_fast());
            }
            if (mp_handshake()) {
                // held till every device has loaded it (a Vita takes longer: it came in with the notes gone), then
                // the host's GO starts everyone's run-up together
                game_sync(plat_now_us() / 1e6 + 3600);
                mp_loaded();
                mp_hold = true;
            } else
                mp_sync(start + MP_LEAD);
            mp_round = true;
            mp_final_in = mp_they_paused = false;
            mp_resume_at = 0;
            mp_resume_mine = false;
            mp_their_pause_t = -1;
            practicing = false;
            game_set_autoplay(autoplay);
            menu_music_stop();
            go(S_PLAY);
            return;
        }
        mt_cleanup();
        mp_started();
        game_versus(NULL);
        mp_say("The song wouldn't start here");
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("ONLINE");
    char t[200];
    if (!mp_active()) {
        panel(180, 180, 600, 160);
        font_draw_shadow(TITLE_FONT, "CONNECTION LOST", SCREEN_W / 2, 200, 40, RGBA(255, 120, 100, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, "The other device left, or the network dropped.", SCREEN_W / 2, 262, 22, 560, WHITE, ALIGN_CENTER);
        static const char * help[] = {"btn_cross", "OK"};
        help_bar(help, 2);
        gfx_end();
        return;
    }
    // (the header's right: how many, and a hosted room's code still, for whoever's yet to come)
    char code[24] = "";
    int np = 0;
    for (int p = 0; p < mp_players(); p++)
        np += p == mp_me() || mp_player_on(p);
    if (p2p_room(code, sizeof(code)) == 1 && code[0] && np < MP_PLAYERS)
        snprintf(t, sizeof(t), "%d of %d players     Room %s", np, MP_PLAYERS, code);
    else
        snprintf(t, sizeof(t), "%d players", np);
    font_draw_fit(res.ui, t, SCREEN_W - 30, 34, 20, 420, ui_new() ? STC_INFO : RGBA(255, 226, 170, 255), ALIGN_RIGHT);
    thumb_loads = 0;
    if (portrait_menu)
        menu_want0 = 28, menu_want1 = 480, menu_first = 488, menu_sec[0] = 492, menu_sec[1] = 936, menu_sec[2] = 92, menu_sec[3] = 488;     // (held upright: the choices big, everyone and the chat under them)
    static const char * const names[] = {"Song", "Mode", "Your part", "Difficulty", "Ready", "Share songs", "Say something", "Leave"};
    _Static_assert(sizeof(names) / sizeof(names[0]) == L_ROWS, "a name for every row");
    const uint32_t dim = ui_new() ? RGBA(150, 156, 172, 255) : RGBA(190, 168, 138, 255), good = RGBA(130, 235, 130, 255);
    const uint32_t well = ui_new() ? RGBA(0, 0, 0, 70) : RGBA(0, 0, 0, 90);
    const bool me_ready = mp_am_ready();
    panel(28, 96, 452, 388);
    for (int i = 0; i < L_ROWS; i++) {
        float y = 106 + i * 37;
        gfx_rect(40, y, 428, 33, well);
    }
    select_bar(40, ui_new() ? glide(GL_MPL, 106 + mp_row * 37.0f) : 106 + mp_row * 37.0f, 428, 33, WHITE);
    for (int i = 0; i < L_ROWS; i++) {
        float y = 106 + i * 37;
        bool on = i == mp_row;
        tap_item(40, y, 428, 33, i - mp_row);
        font_draw(res.ui, i == L_PART && mp_arc() ? "Your lanes" : i == L_SHARE && mt_board ? "Pedal" : names[i], 56, y + 5, 20, on ? WHITE : RGBA(212, 214, 224, 255), ALIGN_LEFT);
        t[0] = 0;
        uint32_t c = on ? RGBA(255, 236, 190, 255) : STC_INFO;
        if (i == L_SONG)
            snprintf(t, sizeof(t), "%s", mp_mode() == PM_TOUR && !mt_show ? (host ? "Open Tour" : "Waiting for host") : mp_song_name()[0] ? mp_song_name() : host ? "Choose one" : "The host is choosing...");
        else if (i == L_MODE)
            snprintf(t, sizeof(t), host && !me_ready ? "<  %s  >" : "%s", party_name(mp_mode()));
        else if (i == L_PART)
            snprintf(t, sizeof(t), !s ? "-" : me_ready ? "%s" : "<  %s  >", mp_part_name(part));
        else if (i == L_DIFF)
            snprintf(t, sizeof(t), !s ? "-" : me_ready ? "%s" : "<  %s  >", diff_name(diff));
        else if (i == L_SHARE && mt_board)
            snprintf(t, sizeof(t), me_ready ? "%s" : "<  %s  >", mt_pedal < 0 ? "None" : rpedal[mt_pedal].name);
        else if (i == L_READY) {
            snprintf(t, sizeof(t), "%s", me_ready ? "READY" : "Not yet");
            c = me_ready ? good : c;
        }
        font_draw_fit(res.ui, t, 456, y + 6, 19, 270, c, ALIGN_RIGHT);
    }
    if (mt_board && mp_row == L_SHARE) {
        char say_[260];
        if (mt_pedal < 0)
            snprintf(say_, sizeof(say_), "A pedal for this show, better as the tour goes on: level %d now.", mt_level(mt_show));
        else {
            const char * down = pedal_down(mt_pedal, mt_level(mt_show));
            char what[220];
            two_said(what, sizeof(what), pedal_up(mt_pedal, mt_level(mt_show)), "; but ", down, false);
            snprintf(say_, sizeof(say_), "Level %d: %s", mt_level(mt_show), what);
        }
        draw_wrapped(say_, 44, 408, 15, 420, 2, STC_INFO);
    } else
        draw_wrapped(party_how(mp_mode()), 44, 408, 15, 420, 2, dim);
    // one line on what's going on: a word just said, a song on its way, or who's being waited for
    {
        char in[96] = "", out[96] = "", who[200] = "";
        int ip = 0, op = 0, q = 0, wait = 0;
        for (int p = 0; p < mp_players(); p++)
            if (p != mp_me() && mp_player_on(p) && !mp_player_ready(p)) {
                size_t l = strlen(who);
                snprintf(who + l, sizeof(who) - l, "%s%s", l ? ", " : "", mp_player_name(p));
                wait++;
            }
        bool moving = mp_transfer(in, sizeof(in), &ip, out, sizeof(out), &op, &q);
        uint32_t c = RGBA(150, 210, 255, 255);
        int bar = -1;
        if (mp_note[0] && now_s - mp_note_t < 5)
            snprintf(t, sizeof(t), "%s", mp_note), c = RGBA(255, 200, 150, 255);
        else if (moving && in[0])
            snprintf(t, sizeof(t), "Copying %s here: %d%%", in, ip), bar = ip;
        else if (moving)
            snprintf(t, sizeof(t), "Sending %s: %d%%", out[0] ? out : "a song", op), bar = op;
        else if (mp_mode() == PM_TOUR && !mt_show)
            snprintf(t, sizeof(t), "%s", host ? "Select Song to open the Tour" : "The host is managing the Tour");
        else if (mt_over) {
            int best = 0;
            for (int p = 1; p < mp_players(); p++)
                best = mt_tot[p] > mt_tot[best] ? p : best;
            snprintf(t, sizeof(t), "Tour over: %s with %s%s", best == mp_me() ? "you win" : mp_player_name(best), commas(mt_tot[best]), host ? ".  X: a new one" : ""), c = good;
        } else if (mt_show && mt_wait)
            snprintf(t, sizeof(t), "Waiting for the others to finish the show");
        else if (!mp_song_name()[0])
            snprintf(t, sizeof(t), "%s", host ? "Pick a song to begin" : "Waiting for the host to pick a song");
        else if (!s)
            snprintf(t, sizeof(t), "You haven't that song: asking for it...");
        else if (host && !mp_they_have())
            snprintf(t, sizeof(t), "Sending it over...");
        else if (!me_ready)
            snprintf(t, sizeof(t), wait ? "Get ready when you are" : "Everyone's waiting for you: get ready"), c = STC_INFO;
        else if (wait)
            snprintf(t, sizeof(t), "Waiting for %s", who);
        else
            snprintf(t, sizeof(t), "Everyone's ready"), c = good;
        font_draw_fit(res.ui, t, 44, 450, 17, 420, c, ALIGN_LEFT);
        if (bar >= 0) {
            gfx_rect(44, 474, 420, 4, RGBA(0, 0, 0, 140));
            gfx_rect(44, 474, 4.2f * (bar > 100 ? 100 : bar), 4, c);
        }
    }
    // the song: its cover, who it's by, how long it is
    const float rx = 496, rw = 436;
    panel(rx, 96, rw, 116);
    bool choosing = mp_mode() == PM_TOUR && !mt_show;
    if (s && !choosing)
        draw_cover(thumb_get(s), rx + 10, 106, 96);
    else
        draw_cover(NULL, rx + 10, 106, 96);
    if (!choosing && mp_song_name()[0]) {
        font_draw_shrink(ui_new() ? res.display : res.title, mp_song_name(), rx + 120, 110, 28, 0.6f, rw - 134, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, mp_song_artist(), rx + 120, 144, 18, rw - 134, STC_INFO, ALIGN_LEFT);
        if (s) {
            snprintf(t, sizeof(t), "%d:%02d", s->length_ms / 60000, s->length_ms / 1000 % 60);
            font_draw(res.ui, t, rx + 120, 176, 16, dim, ALIGN_LEFT);
        }
        if (mt_show && mp_plan.cycle)
            snprintf(t, sizeof(t), "Endless %d", mt_show + MT_SHOWS * mp_plan.cycle);
        else if (mt_show && !mt_over)
            snprintf(t, sizeof(t), "Show %d of %d   %s", mt_show, MT_SHOWS, res_venue_title(mt_stage(mt_show)));
        else
            snprintf(t, sizeof(t), "%s", party_name(mp_mode()));
        font_draw(res.ui, t, rx + rw - 14, 176, 16, mt_show ? STC_INFO : dim, ALIGN_RIGHT);
    } else {
        font_draw(ui_new() ? res.display : res.title, "NO SONG YET", rx + 120, 122, 28, WHITE, ALIGN_LEFT);
        font_draw_fit(res.ui, host ? "Pick one: whoever hasn't it gets it" : "The host picks it", rx + 120, 158, 17, rw - 134, dim, ALIGN_LEFT);
    }
    // everyone: a card each, in their colour, lit when they're ready
    static const uint32_t pcol[MP_PLAYERS] = {RGBA(70, 190, 90, 255), RGBA(220, 60, 50, 255), RGBA(240, 190, 50, 255), RGBA(70, 130, 240, 255)};
    for (int p = 0; p < MP_PLAYERS; p++) {
        const float w = (rw - 10) / 2, h = 62, x = rx + (p & 1) * (w + 10), y = 224 + (p >> 1) * (h + 8);
        const bool me = p == mp_me(), here = p < mp_players() && (me || mp_player_on(p));
        if (!here) {
            gfx_rect(x, y, w, h, RGBA(0, 0, 0, 60));
            font_draw(res.ui, "Open place", x + w / 2, y + 22, 16, (dim & 0x00FFFFFFu) | 120u << 24, ALIGN_CENTER);
            continue;
        }
        const bool rd = me ? me_ready : mp_player_ready(p);
        int pp = part, pd = diff;
        if (!me)
            mp_player_pick(p, &pp, &pd);
        gfx_rect(x, y, w, h, ui_new() ? RGBA(27, 32, 44, 255) : RGBA(24, 15, 10, 215));
        if (rd)
            gfx_rect(x, y, w, h, RGBA(70, 200, 90, 34));
        gfx_rect(x, y, 4, h, pcol[p]);
        gfx_rect(x, y + h - 2, w, 2, rd ? good : RGBA(255, 255, 255, 18));
        font_draw_fit(res.ui, mp_player_name(p), x + 14, y + 6, 19, w - 82, WHITE, ALIGN_LEFT);
        if (s && pp >= 0 && pp < PART_COUNT && pd >= 0 && pd < DIFF_COUNT)
            snprintf(t, sizeof(t), "%s, %s", mp_part_name(pp), diff_name(pd));
        else
            snprintf(t, sizeof(t), "%s", me ? "This device" : host ? p2p_link_device(p - 1) : p == 0 ? p2p_other_device() : "Here");
        font_draw_fit(res.ui, t, x + 14, y + 34, 15, w - 82, STC_INFO, ALIGN_LEFT);
        if (mt_show > 1)
            font_draw(TITLE_FONT, commas(mt_tot[p]), x + w - 62, y + 32, 20, RGBA(255, 226, 130, 255), ALIGN_RIGHT);
        font_draw(res.ui, rd ? "READY" : "...", x + w - 10, y + 8, 15, rd ? good : dim, ALIGN_RIGHT);
        // how far away: a guest knows the host's, the host everyone's
        double ms = me ? -1 : host ? p2p_link_ping_ms(p - 1) : p == 0 ? p2p_ping_ms() : -1;
        if (me)
            snprintf(t, sizeof(t), "YOU");
        else if (ms >= 0)
            snprintf(t, sizeof(t), "%.0f ms", ms);
        else
            t[0] = 0;
        font_draw(res.ui, t, x + w - 10, y + 36, 13, ms > 120 ? RGBA(255, 150, 110, 255) : dim, ALIGN_RIGHT);
    }
    // what's been said, the newest at the foot
    panel(rx, 368, rw, 116);
    if (!mp_chat_count())
        font_draw_fit(res.ui, "Nothing said yet: Say something, at the left", rx + rw / 2, 416, 16, rw - 24, dim, ALIGN_CENTER);
    lang_hold(true);
    for (int k = 0; k < 5 && mp_chat_line(k)[0]; k++) {
        const char * l = mp_chat_line(k), * co = strstr(l, ": ");
        float y = 460 - k * 21, x = rx + 14;
        if (co && co - l < 32) {
            snprintf(t, sizeof(t), "%.*s", (int)(co - l), l);
            uint32_t c = STC_INFO;
            for (int p = 0; p < mp_players(); p++)
                if (!strcmp(mp_player_name(p), t))
                    c = pcol[p];
            font_draw(res.ui, t, x, y, 16, c, ALIGN_LEFT);
            x += font_width(res.ui, t, 16) + 10;
            l = co + 2;
        }
        font_draw_fit(res.ui, l, x, y, 16, rx + rw - 12 - x, RGBA(232, 234, 240, 255), ALIGN_LEFT);
    }
    lang_hold(false);
    if (start > 0) {
        double left = start - plat_now_us() / 1e6;
        dim_all(RGBA(0, 0, 0, 170));
        snprintf(t, sizeof(t), "%d", (int)ceil(left > 0 ? left : 0));
        if (ui_new()) {
            // each second's number popping in a little large and settling, a ring round it emptying with the second
            float fr = (float)(left - floor(left)), pop = 1 + 0.25f * fr * fr * fr;
            ring(SCREEN_W / 2, 252, 84, 88, RGBA(52, 60, 78, 255));
            for (int k = 0; k < 64 && left > 0; k++) {
                if (k >= (int)(64 * fr))
                    break;
                float a0 = -1.5708f + k * 6.2831853f / 64, a1 = a0 + 6.2831853f / 64;
                const float q[4][3] = {{SCREEN_W / 2 + cosf(a0) * 88, 252 + sinf(a0) * 88, 0}, {SCREEN_W / 2 + cosf(a1) * 88, 252 + sinf(a1) * 88, 0},
                                       {SCREEN_W / 2 + cosf(a1) * 83, 252 + sinf(a1) * 83, 0}, {SCREEN_W / 2 + cosf(a0) * 83, 252 + sinf(a0) * 83, 0}};
                const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                const uint32_t cc[4] = {STC_TICK, STC_TICK, STC_TICK, STC_TICK};
                gfx_quad(q, uv, cc);
            }
            font_draw(res.display, t, SCREEN_W / 2, 252 - 60 * pop, 120 * pop, RGBA(255, 226, 150, 255), ALIGN_CENTER);
        } else
        font_draw_shadow(TITLE_FONT, t, SCREEN_W / 2, 190, 120, RGBA(255, 220, 120, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, mp_song_name(), SCREEN_W / 2, ui_new() ? 362 : 330, 26, 820, WHITE, ALIGN_CENTER);
    }
    static const char * help[] = {"btn_cross", "Choose", "btn_left", "Change", "btn_circle", "Leave"};
    static const char * help_ready[] = {"btn_cross", "Choose", "btn_circle", "Not ready"};
    help_bar(me_ready ? help_ready : help, me_ready ? 4 : 6);
    if (dl_typing)
        kb_draw();
    draw_toast();
    gfx_end();
}

static bool mp_queued(const char * k)
{
    for (int i = 0; i < mp_want_n; i++)
        if (!strcmp(mp_want[i], k))
            return true;
    return false;
}

// SHARE SONGS: the other one's songs, any of them copied here
static void share_screen(void)
{
    static MpSong list[2048];
    int n = mp_list(list, 2048);
    n = n > 2048 ? 2048 : n;
    if (!mp_active()) {
        go(S_MLOBBY);
        return;
    }
    if (repeat & BTN_UP)
        mp_list_sel--;
    if (repeat & BTN_DOWN)
        mp_list_sel++;
    if (repeat & BTN_LEFT)
        mp_list_sel -= 8;
    if (repeat & BTN_RIGHT)
        mp_list_sel += 8;
    mp_list_sel = mp_list_sel < 0 ? 0 : mp_list_sel >= n ? (n ? n - 1 : 0) : mp_list_sel;
    // a song asked for, once: it's queued here, a few asked of the other one at a time
#define ASKED(k) mp_queued(k)
    if ((pressed & BTN_CROSS) && n && !list[mp_list_sel].have && !ASKED(list[mp_list_sel].key) && mp_want_n < 256) {
        snprintf(mp_want[mp_want_n++], 96, "%s", list[mp_list_sel].key);
        ui_sound(SND_UI_SELECT);
    }
    if (pressed & BTN_TRIANGLE) {
        int added = 0;
        for (int i = 0; i < n && mp_want_n < 256; i++)
            if (!list[i].have && !ASKED(list[i].key)) {
                snprintf(mp_want[mp_want_n++], 96, "%s", list[i].key);
                added++;
            }
        ui_sound(added ? SND_UI_SELECT : SND_UI_BACK);
    }
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        go(S_MLOBBY);
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(WHITE);
    banner("SHARE SONGS");
    char t[200];
    int have = 0;
    for (int i = 0; i < n; i++)
        have += list[i].have;
    snprintf(t, sizeof(t), "%s's songs: %d%s, %d here already", p2p_other(), n, mp_list_done() ? "" : "...", have);
    font_draw_fit(res.ui, t, SCREEN_W - 30, 30, 20, 460, RGBA(200, 220, 255, 255), ALIGN_RIGHT);
    panel(40, 96, 880, 360);
    const int R = 9;
    if (mp_list_sel < mp_list_top)
        mp_list_top = mp_list_sel;
    if (mp_list_sel >= mp_list_top + R)
        mp_list_top = mp_list_sel - R + 1;
    for (int r = 0; r < R && mp_list_top + r < n; r++) {
        int i = mp_list_top + r;
        float y = 108 + r * 38;
        bool on = i == mp_list_sel;
        if (on)
            select_bar(56, y, 848, 34, WHITE);
        else
            gfx_rect(56, y, 848, 34, RGBA(0, 0, 0, 70));
        tap_item(56, y, 848, 34, i - mp_list_sel);
        uint32_t c = list[i].have ? RGBA(140, 140, 150, 255) : on ? WHITE : RGBA(225, 225, 230, 255);
        if (list[i].charter[0])
            snprintf(t, sizeof(t), AS_IS "%s - %s  (%s)", list[i].name, list[i].artist, list[i].charter);
        else
            snprintf(t, sizeof(t), AS_IS "%s - %s", list[i].name, list[i].artist);
        font_draw_fit(res.ui, t, 70, y + 6, 20, 640, c, ALIGN_LEFT);
        const char * tag = list[i].have ? "HERE" : ASKED(list[i].key) ? "QUEUED" : "";
        font_draw(res.ui, tag, 888, y + 8, 17, list[i].have ? RGBA(140, 140, 150, 255) : RGBA(150, 210, 255, 255), ALIGN_RIGHT);
    }
    if (!n)
        font_draw_fit(res.ui, mp_list_done() ? "They have no songs" : "Asking for their list...", SCREEN_W / 2, 250, 22, 800,
                      RGBA(200, 200, 210, 255), ALIGN_CENTER);
    char in[96], out[96];
    int ip, op, q;
    if (mp_transfer(in, sizeof(in), &ip, out, sizeof(out), &op, &q) && in[0])
        snprintf(t, sizeof(t), "Copying %s: %d%%   (%d more queued)   %d copied", in, ip,
                 mp_want_n - (mp_got() - mp_got_at_ask) - 1 > 0 ? mp_want_n - (mp_got() - mp_got_at_ask) - 1 : 0, mp_got());
    else
        snprintf(t, sizeof(t), "%d copied so far", mp_got());
    font_draw_fit(res.ui, t, SCREEN_W / 2, 462, 18, 860, RGBA(150, 210, 255, 255), ALIGN_CENTER);
    static const char * help[] = {"btn_cross", "Copy here", "btn_triangle", "Copy all missing", "btn_circle", "Back"};
    help_bar(help, 6);
    draw_toast();
    gfx_end();
#undef ASKED
}

// every frame: the network, the songs asked for from the list (a few at a time), the score both ways in a round
static void mp_frame(void)
{
    mp_poll();
    if (!mp_active()) {
        if (mp_round && screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME) {
            mp_round = false;
            mt_cleanup();
            game_versus(NULL);
        }
        mp_want_n = mp_asked = 0;
        return;
    }
    // the queue of songs to copy here: four asked at a time of the other one
    int arrived = mp_got() - mp_got_at_ask;
    while (mp_asked < mp_want_n && mp_asked - arrived < 4) {
        mp_get(mp_want[mp_asked++]);
    }
    if (mp_asked == mp_want_n && arrived >= mp_asked && mp_want_n) {
        mp_want_n = mp_asked = 0;
        mp_got_at_ask = mp_got();
    }
    if (mp_round) {
        bool in_song = screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME;
        if (in_song && now_s - mp_sent_t > 0.1) {
            mp_sent_t = now_s;
            MpState st = {0};
            game_live(&st.score, &st.streak, &st.mult, &st.rock, &st.pct, &st.sp);
            st.failed = game_failed_now();
            st.out = game_out_now();
            mp_send_state(&st);
        } else if (screen == S_RESULTS && now_s - mp_sent_t > 1.0) {
            // the song's over here: the final score, as soon as the results come up and each second after (it went
            // only when the results were left: the other's results were decided on a score a moment old, or none)
            mp_sent_t = now_s;
            MpState st = {0};
            st.score = result.score;
            st.pct = result.notes_total ? result.notes_hit * 100 / result.notes_total : 0;
            st.failed = result.failed;
            st.done = true;
            mp_send_state(&st);
        }
        for (int r = 0; r < mp_rn; r++) {
            const MpState * ps = mp_player_state(mp_rp[r]);
            if (ps)
                game_net_state(r, ps->score, ps->streak, ps->rock, ps->pct, ps->done, ps->failed, ps->out && !ps->done);
        }
        const MpState * th = mp_their_state();
        if (th) {
            game_versus_update(th->score, th->streak, th->rock, th->pct, th->done);
            game_versus_failed(th->failed);
            game_versus_out(th->out && !th->done);
            if (screen == S_RESULTS) {
                // the results as the other's last word has them: who won decided on both by the same two scores
                result.rival_score = th->score;
                result.rival_pct = th->pct;
                bool all_done = th->done;
                // more than two: the best of the others is the one to beat
                for (int r = 0; r < mp_rn; r++) {
                    const MpState * ps = mp_player_state(mp_rp[r]);
                    if (!ps || !mp_player_on(mp_rp[r]))
                        continue;
                    all_done &= ps->done;
                    if (ps->score > result.rival_score) {
                        result.rival_score = ps->score;
                        result.rival_pct = ps->pct;
                    }
                }
                if (result.versus == 4) {
                    // co-op: the band's score is every player's, not this one's and the best of the others'
                    long others = 0;
                    bool any = false;
                    for (int r = 0; r < mp_rn; r++) {
                        const MpState * ps = mp_player_state(mp_rp[r]);
                        if (ps && mp_player_on(mp_rp[r])) {
                            others += ps->score;
                            any = true;
                        }
                    }
                    if (any)
                        result.rival_score = (int)others;
                }
                if (result.places_n > 1 && result.versus != 4) {
                    game_places(&result);       // (their last scores are in what it goes by)
                    result.versus = result.places[1].place == 1 ? 3 : result.places[0].me ? 1 : 2;
                    if (result.versus == 2)
                        snprintf(result.rival_name, sizeof(result.rival_name), "%s", result.places[0].name);
                } else if (result.versus && result.versus != 4 && !result.knockout)
                    result.versus = result.score > result.rival_score ? 1 : result.score < result.rival_score ? 2 : 3;
                if (result.battle && !result.knockout)
                    result.battle = result.score >= th->score ? 1 : 2;
                mp_final_in = all_done;
            }
        }
        // a pause on either pauses both; the resume on either resumes both, at one moment, from one place
        double pt, at;
        if (mp_pause_in(&pt)) {
            mp_their_pause_t = pt;
            if (screen == S_PLAY) {
                game_pause(true);
                mp_they_paused = true;
                mp_resume_mine = false;
                go(S_PAUSE);
            }
        }
        // (both resumed at once: their resumes crossed, and each took the other's, so they went on apart. The host's
        // stands: it lets the guest's go, and the guest takes the host's)
        if (mp_resume_in(&pt, &at) && (screen == S_PAUSE || screen == S_RESUME) &&
            !(p2p_hosting() && mp_resume_mine && screen == S_RESUME)) {
            mp_resume_at = at;
            mp_resume_t = pt;
            mp_resume_mine = false;
            go(S_RESUME);
        }
        // each one's playing, for each one's highway on the other's screen
        {
            RFrame f;
            while (game_net_frame_out(&f))
                if (in_song)
                    mp_send_frame(&f);
            mp_frames_quick();          // (out now: a frame sooner on their screen)
            for (int r = 0; r < mp_rn; r++)
                while (mp_player_frame_in(mp_rp[r], &f))
                    game_net_frame_in_from(r, &f);
            while (mp_rn == 0 && mp_frame_in(&f))
                ;                       // (no other players' highways: theirs aren't kept)
        }
        // co-op's one Star Power bar, both ways
        int kind;
        float amt;
        while (game_coop_sp_out(&kind, &amt))
            mp_send_sp(kind, amt);
        while (mp_sp_in(&kind, &amt))
            game_coop_sp_in(kind, amt);
        // a battle's attacks: thrown from here, and from there
        int a;
        while ((a = game_battle_fired()) >= 0)
            mp_send_attack(a);
        while ((a = mp_attack_in()) >= 0)
            game_battle_attack(a);
        // left the song some way other than its results (quit from the pause menu): the round's over
        if (screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME && screen != S_RESULTS) {
            mp_round_over();
            go(S_MLOBBY);
        }
    }
    // the song list was opened to pick for the lobby and backed out of
    if (mp_picking && screen == S_MAIN) {
        mp_picking = false;
        go(S_MLOBBY);
    }
}

// ------------------------------------------------------------------------------------------------------ controllers
// Every controller plugged in, and any of them set up as a guitar the way Clone Hero does it: each fret, the strum, Star
// Power, the whammy and Start pressed once, kept for that kind of device. A guitar that's a joystick to the system (a
// PS3's, a Wii's through an adapter, a Rock Band one, one nobody's heard of) plays as well as one the system knows
enum { CT_SKIP = 1 << 20, CT_STOP = 1 << 21 };
static bool ct_pad_mode;      // the on-screen buttons (not the device's own, which are being set)
static int ct_row, ct_dev = -1, ct_step;
static double ct_step_t;

static void controllers_screen(void)
{
    static const char * const what[CB_COUNT] = {"Press GREEN", "Press RED", "Press YELLOW", "Press BLUE", "Press ORANGE",
                                                "Strum DOWN", "Strum UP", "Star Power: its button, or tilt the neck up",
                                                "Push the whammy bar down", "Press START"};
    static const char * const pad_what[19] = {
        "Map GREEN lane", "Map RED lane", "Map YELLOW lane", "Map BLUE lane", "Map ORANGE lane",
        "Map menu UP", "Map menu DOWN", "Map menu LEFT", "Map menu RIGHT",
        "Map CROSS / Confirm", "Map CIRCLE / Back", "Map SQUARE", "Map TRIANGLE",
        "Map L / shoulder", "Map R / shoulder", "Map START", "Map SELECT / Star Power",
        "Map Strum UP", "Map Strum DOWN"
    };
    static const uint32_t colour[CB_COUNT] = {RGBA(60, 220, 70, 255), RGBA(240, 60, 50, 255), RGBA(255, 220, 40, 255),
                                              RGBA(60, 120, 255, 255), RGBA(255, 150, 40, 255), RGBA(230, 230, 230, 255),
                                              RGBA(230, 230, 230, 255), RGBA(110, 200, 255, 255), RGBA(230, 230, 230, 255),
                                              RGBA(230, 230, 230, 255)};
    int n = plat_ctrl_count();
    if (ct_dev >= n)
        ct_dev = -1;                    // unplugged while being set up
    if (ct_dev >= 0) {
        // setting one up: the device gives the game nothing meanwhile, so its buttons can be any of them. The screen's
        // own buttons (and the keyboard's Esc, a Vita's touch screen) skip a step or stop
        bool own = plat_ctrl_kind(ct_dev) == 3;     // (the Vita's own buttons: only the touch screen skips and stops)
        bool skip = (pressed & CT_SKIP) || (!own && (pressed & BTN_TRIANGLE)), stop = (pressed & CT_STOP) || (!own && (pressed & BTN_CIRCLE));
        char got[32];
        bool captured = ct_pad_mode ? plat_pad_capture(ct_dev, got, sizeof(got)) : plat_ctrl_capture(ct_dev, got, sizeof(got));
        if (now_s - ct_step_t > 0.25 && captured) {
            if (ct_pad_mode) plat_pad_set(ct_dev, ct_step, got); else plat_ctrl_set(ct_dev, ct_step, got);
            ui_sound(SND_UI_SELECT);
            if (cfg.haptics)
                plat_haptic(0.3f, 12);
            ct_step++;
            ct_step_t = now_s;
        } else if (skip) {
            if (ct_pad_mode) plat_pad_set(ct_dev, ct_step, NULL); else plat_ctrl_set(ct_dev, ct_step, NULL);
            ui_sound(SND_UI_MOVE);
            ct_step++;
            ct_step_t = now_s;
        }
        int ct_count = ct_pad_mode ? 19 : CB_COUNT;
        if (stop || ct_step >= ct_count) {
            if (ct_step >= ct_count) {
                plat_ctrl_save();
                char t[120];
                snprintf(t, sizeof(t), ct_pad_mode ? "%s pad remap saved" : "%s is set up: it plays as a guitar", plat_ctrl_name(ct_dev));
                say(t);
            } else {
                if (ct_pad_mode) plat_pad_forget(ct_dev); else plat_ctrl_restore(ct_dev);      // stopped half way: as it was
                ui_sound(SND_UI_BACK);
            }
            plat_ctrl_quiet(false);
            ct_dev = -1;
            pressed = repeat = 0;
        }
    } else {
        if (repeat & BTN_UP)
            ct_row = (ct_row + n) % (n + 1);
        if (repeat & BTN_DOWN)
            ct_row = (ct_row + 1) % (n + 1);
        if (ct_row > n)
            ct_row = n;
        if ((pressed & BTN_CROSS) && ct_row < n) {
            ct_dev = ct_row;
            ct_pad_mode = plat_ctrl_pad(ct_dev) && !plat_ctrl_bound(ct_dev);
            ct_step = 0;
            ct_step_t = now_s;
            if (ct_pad_mode) {
                plat_pad_forget(ct_dev);
                plat_pad_capture_reset(ct_dev);
            } else {
                plat_ctrl_forget(ct_dev);
                plat_ctrl_capture_reset(ct_dev);
            }
            plat_ctrl_quiet(true);
            ui_sound(SND_UI_SELECT);
            pressed = repeat = 0;
        } else if ((pressed & BTN_SQUARE) && ct_row < n && (plat_ctrl_bound(ct_row) || plat_pad_bound(ct_row))) {
            plat_ctrl_forget(ct_row);
            plat_pad_forget(ct_row);
            plat_ctrl_save();
            say("Its custom controls are gone: defaults are back");
            ui_sound(SND_UI_BACK);
        } else if ((pressed & BTN_CIRCLE) || ((pressed & BTN_CROSS) && ct_row == n)) {
            ui_sound(SND_UI_BACK);
            go(controllers_from);
            return;
        }
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    banner("CONTROLLERS");
    panel(60, 100, 840, 360);
    if (ct_dev >= 0) {
        font_draw_fit(res.ui, plat_ctrl_name(ct_dev), SCREEN_W / 2, 118, 26, 780, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        int ct_count = ct_pad_mode ? 19 : CB_COUNT;
        int st = ct_step < ct_count ? ct_step : ct_count - 1;
        float pulse = 0.75f + 0.25f * sinf((float)now_s * 6);
        const char * label = ct_pad_mode ? pad_what[st] : what[st];
        uint32_t col = ct_pad_mode ? (st < 5 ? colour[st] : RGBA(230, 230, 230, 255)) : colour[st];
        font_draw_fit(TITLE_FONT, label, SCREEN_W / 2, 170, 54, 800, fade_alpha(col, pulse), ALIGN_CENTER);
        char t[64];
        snprintf(t, sizeof(t), "%d of %d", st + 1, ct_count);
        font_draw(res.ui, t, SCREEN_W / 2, 238, 22, RGBA(200, 200, 200, 255), ALIGN_CENTER);
        // what's been set so far, a dot each
        for (int b = 0; b < ct_count; b++) {
            float x = SCREEN_W / 2 - (ct_count - 1) * 20 + b * 40;
            uint32_t c = ct_pad_mode && b >= 5 ? RGBA(230, 230, 230, 255) : colour[b];
            gfx_rect(x - 12, 276, 24, 24, b < ct_step ? c : RGBA(60, 60, 60, 255));
        }
        font_draw(res.ui, touch_only || plat_ctrl_kind(ct_dev) == 3 ? "Not on this one? Tap SKIP." : "Not on this one? On the keyboard, S skips it and Esc stops.",
                  SCREEN_W / 2, 320, 20, RGBA(190, 190, 190, 255), ALIGN_CENTER);
        // the screen's own buttons, to be tapped
        gfx_rect(250, 380, 200, 56, RGBA(70, 70, 80, 230));
        font_draw(res.ui, "SKIP", 350, 394, 28, WHITE, ALIGN_CENTER);
        tap_btn(250, 380, 200, 56, CT_SKIP);
        gfx_rect(510, 380, 200, 56, RGBA(110, 50, 40, 230));
        font_draw(res.ui, "STOP", 610, 394, 28, WHITE, ALIGN_CENTER);
        tap_btn(510, 380, 200, 56, CT_STOP);
    } else {
        if (!n)
            font_draw_fit(res.ui, "No controller plugged in. Plug in a guitar or a pad (USB, Bluetooth, an adapter) and it shows here.",
                          SCREEN_W / 2, 200, 22, 780, RGBA(210, 205, 195, 255), ALIGN_CENTER);
        for (int i = 0; i <= n && i < 7; i++) {
            float y = 120 + i * 44;
            bool on = i == ct_row;
            tap_item(80, y - 4, 800, 40, i - ct_row);
            if (on)
                select_bar(80, y - 4, 800, 40, WHITE);
            uint32_t c = on ? RGBA(255, 230, 150, 255) : RGBA(220, 215, 205, 255);
            if (i == n) {
                font_draw(res.ui, "Done", 110, y + 2, 26, c, ALIGN_LEFT);
                continue;
            }
            int k = plat_ctrl_kind(i);
            font_draw_fit(res.ui, plat_ctrl_name(i), 110, y + 2, 24, 480, c, ALIGN_LEFT);
            const char * st = plat_pad_bound(i) ? "pad remap saved" : plat_ctrl_pad(i) ? "Pad: L2 L1 R1 R2 (+Triangle 5-Lane)"
                            : plat_ctrl_bound(i) ? "set up as a guitar" : k == 1 ? "a guitar: works, or set it up"
                            : k == 2 ? "drums" : k == 3 ? "its own buttons" : "set it up to play";
            font_draw_fit(res.ui, st, 860, y + 4, 20, 260, plat_ctrl_bound(i) ? RGBA(130, 230, 140, 255) : RGBA(190, 190, 190, 255), ALIGN_RIGHT);
        }
        font_draw_fit(res.ui, touch_only ? "Set up: remap a pad or a guitar   Forget: its custom controls" : bt("{X}: remap a pad or a guitar   {S}: forget its custom controls"),
                      SCREEN_W / 2, 432, 18, 800, RGBA(180, 180, 180, 255), ALIGN_CENTER);
    }
    static const char * help[] = {"btn_cross", "Set up", "btn_square", "Forget", "btn_circle", "Back"};
    if (ct_dev < 0)
        help_bar(help, 6);
    draw_toast();
    gfx_end();
}

// --------------------------------------------------------------------------------------------------- keyboard keys
// Which key does what, on a PC. Every binding is kept in the settings; X takes the next key pressed, Square clears one
// and Start puts them all back. A key can only play one thing: taking one that's already used swaps the two.
static int km_row, km_top;
static bool km_capture;

static void keymap_reset_one(int a)
{
    int def[KM_COUNT];
    plat_keys_default(def, KM_COUNT);
    cfg.key_sc[a] = a < KM_COUNT ? def[a] : 0;
}

static void keymap_bind(int a, int sc)
{
    int old = cfg.key_sc[a];
    for (int i = 0; i < KM_COUNT; i++)
        if (i != a && cfg.key_sc[i] == sc) {
            cfg.key_sc[i] = old;        // the other action takes this one's old key, so no two share a key
            break;
        }
    cfg.key_sc[a] = sc;
    config_save();
}

static void keymap_screen(void)
{
    if (km_row < 0 || km_row >= KM_COUNT)
        km_row = 0;
    if (km_row < km_top)
        km_top = km_row;
    if (km_row >= km_top + 12)
        km_top = km_row - 11;
    if (km_capture) {
        int sc = plat_key_last();
        if (sc == KM_ESCAPE_SC) {
            km_capture = false;
            ui_sound(SND_UI_BACK);
        } else if (sc > 0) {
            keymap_bind(km_row, sc);
            km_capture = false;
            ui_sound(SND_UI_SELECT);
            say("Key changed");
        }
        pressed = repeat = 0;
    } else {
        if (repeat & BTN_UP)
            km_row = (km_row + KM_COUNT - 1) % KM_COUNT;
        if (repeat & BTN_DOWN)
            km_row = (km_row + 1) % KM_COUNT;
        if (pressed & BTN_CROSS) {
            km_capture = true;
            plat_key_last();            // forget anything pressed before the prompt
            ui_sound(SND_UI_SELECT);
            pressed = repeat = 0;
        } else if (pressed & BTN_SQUARE) {
            keymap_reset_one(km_row);
            config_save();
            ui_sound(SND_UI_BACK);
            pressed = 0;
        } else if (pressed & BTN_START) {
            plat_keys_default(cfg.key_sc, KM_COUNT);
            config_save();
            ui_sound(SND_UI_SELECT);
            say("All keys back to normal");
            pressed = 0;
        } else if (pressed & BTN_CIRCLE) {
            config_save();
            ui_sound(SND_UI_BACK);
            go(S_OPTIONS);
            return;
        }
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    banner("KEYBOARD KEYS");
    panel(60, 96, 840, 380);
    for (int r = 0; r < 12 && km_top + r < KM_COUNT; r++) {
        int i = km_top + r;
        float y = 110 + r * 28;
        bool on = i == km_row;
        tap_item(80, y - 4, 800, 26, i - km_row);
        if (on)
            select_bar(80, y - 4, 800, 26, WHITE);
        uint32_t c = on ? RGBA(255, 230, 150, 255) : RGBA(220, 215, 205, 255);
        font_draw(res.ui, keymap_action(i), 100, y, 22, c, ALIGN_LEFT);
        const char * key = km_capture && on ? "Press a key..." : keymap_key_name(i);
        font_draw(res.ui, key, 860, y, 22, on ? RGBA(255, 235, 160, 255) : RGBA(190, 190, 190, 255), ALIGN_RIGHT);
    }
    char hint[160];
    if (km_capture)
        snprintf(hint, sizeof(hint), "Press the key you want, or Esc to cancel");
    else
        snprintf(hint, sizeof(hint), "%d to %d of %d keys", km_top + 1, km_top + 12 < KM_COUNT ? km_top + 12 : KM_COUNT, KM_COUNT);
    font_draw_fit(res.ui, hint, SCREEN_W / 2, 449, 17, 820, RGBA(190, 185, 180, 255), ALIGN_CENTER);
    const char * help[] = {"btn_cross", km_capture ? "Cancel" : "Change", "btn_square", "Reset one", "btn_start", "Reset all", "btn_circle", "Back"};
    help_bar(help, km_capture ? 2 : 8);
    draw_toast();
    gfx_end();
}

#include "setup.inc"

static void run_screen(void)
{
    game_set_arcade(arcade_mode ? (cfg.arcade == 2 ? 2 : 1) : 0);   // (read as a song starts)
    game_arcade_together(arcade_mode && lobby_joined());
    switch (screen) {
    case S_TITLE: title_screen(); break;
    case S_MAIN: main_menu(); break;
    case S_TOUR: tour_screen(); break;
    case S_ROGUE: rogue_screen(); break;
    case S_SONGS:
        if (arcade_once)
            arcade_mode = arcade_once = false;
        song_list();
        break;
    case S_SELECT:
        if (song_speed_was && screen_frames > 20) {
            char d[96];
            snprintf(d, sizeof(d), "Songs play at 100%% again (they'd been left at %d%%)", song_speed_was);
            say(d);
            song_speed_was = 0;
        }
        select_screen();
        break;
    case S_PRACTICE: practice_screen(); break;
    case S_CAREER: career_screen(); break;
    case S_PLAYERS: players_screen(); break;
    case S_PLAYER_EDIT: player_edit_screen(); break;
    case S_FACEOFF: faceoff_screen(); break;
    case S_GIGDONE: gigdone_screen(); break;
    case S_NEWS: news_screen(); break;
    case S_ROCKERS: rockers_screen(); break;
    case S_MULTI: multi_screen(); break;
    case S_MLOBBY: lobby_screen(); break;
    case S_MSHARE: share_screen(); break;
    case S_CONTROLLERS: controllers_screen(); break;
    case S_KEYMAP: keymap_screen(); break;
    case S_SETUP: setup_screen(); break;
    case S_PLAY: play_screen(); break;
    case S_PAUSE: pause_screen(); break;
    case S_RESUME: resume_screen(); break;
    case S_RESULTS: results_screen(); break;
    case S_REPLAYS: replays_screen(); break;
    case S_OPTIONS: options_screen(); break;
    case S_CALIBRATE: calibrate_screen(); break;
    case S_EMPTY: empty_screen(); break;
    case S_DOWNLOAD: download_screen(); break;
    case S_UPDATE: update_screen(); break;
    }
}

#ifdef __ANDROID__
#include <SDL.h>                // SDL's Java side calls SDL_main
int main(int argc, char * argv[])
{
#if defined(__ANDROID__) && defined(GHV_TESTENV)
    {
        // a test build on a phone (never a release's): the tests' switches out of a file beside the songs, "GHV_NAME=value" a line
        // (not by fopen: the game's own goes by where its pictures are, which nobody has said yet - asked now, it remembers the wrong place, and World Tour's whole bake is gone)
        char p[600];
        const char * at = SDL_AndroidGetExternalStoragePath();
        snprintf(p, sizeof(p), "%s/test_env.txt", at ? at : "");
        SDL_RWops * rw = SDL_RWFromFile(p, "rb");
        char * all = rw ? SDL_LoadFile_RW(rw, NULL, 1) : NULL;
        for (char * l = all ? strtok(all, "\r\n") : NULL; l; l = strtok(NULL, "\r\n")) {
            char * eq = strchr(l, '=');
            if (eq)
                *eq = 0, setenv(l, eq + 1, 1);
        }
    }
#endif
    (void)argc;
    (void)argv;
#else
int main(void)
{
#endif
#ifndef __vita__
    if (getenv("GHV_SHOTS")) {          // (tests: a line of the log written whole, whichever thread it's from)
        static char eb[1 << 15];
        setvbuf(stderr, eb, _IOLBF, sizeof(eb));
    }
#endif
    STEP("plat_init");
    plat_init();
#ifdef __EMSCRIPTEN__
    EM_ASM({ window.__ghFS = FS; });   // give the page's background downloader access to MEMFS
#endif
    STEP("after plat_init");
#ifndef __ANDROID__
#ifndef __vita__
    touch_only = getenv("GHV_TOUCH") != NULL;
#endif
#endif
#if !defined(__vita__) && !defined(__ANDROID__)
    game_pc_keys = !touch_only;
#endif
    opt_list_make(touch_only);
    update_boot();
    plat_log("Stage Dive starting");
    // QUICKPLAY's song and a random venue differ from boot to boot (test runs on the fixed clock stay repeatable)
    srand((unsigned)(getenv("GHV_FIXED") ? 1 : time(NULL)) ^ (unsigned)plat_now_us());
    STEP("gfx_init");
    gfx_init();
    STEP("after gfx_init");
    res_ahead();
    player_init();
    config_load();
    settings_in();
    career_load();
    achieve_load();
    STEP("audio_init");
    audio_init();
    STEP("after audio_init");
    audio_set_volumes(cfg.music_vol / 10.0f, cfg.sfx_vol / 10.0f);
    disc_drop_unpacked();       // (the Vita: before the band list and the venues look in data/disc)
    scan_begin();
    STEP("res_load");
    res_load();
    res_wt_fonts();
    game_before_load = wt_stage_free;
    STEP("after res_load");
#ifdef __EMSCRIPTEN__
    // Start the 3D downloads while the player is still on the title screen; nothing waits for them here. The
    // markers are fetched by disc_band_dir/disc_venue_dir before this; these warm the first model and venue packs.
    EM_ASM({ if (window.__ghNeedAsset) {
        window.__ghNeedAsset('assets/disc/band3d/guitarist_axel.b3d');
        window.__ghNeedAsset('assets/disc/venue3d/ballpark.v3d');
        window.__ghNeedAsset('data/songs/ignition/song.ogg');
    } });
#endif
    scan_wait();
#ifndef __EMSCRIPTEN__
    plat_thread("chores", chores, NULL, PLAT_BACKGROUND);
    {
        // the player's own World Tour disc image left where a download goes: its venues and band converted for this
        // game, once a version of the importer (an update with a better one converts them again)
        disc_unpack_bake(GHV_BUILD);
#ifndef __vita__
        if (getenv("GHV_ENDSFROM")) {       // (tests, and the same for a device that has no disc drive of its own to read: how the band wins and loses alone, from that disc, and out)
            const bool got = disc_ends_import(getenv("GHV_ENDSFROM"), NULL);
            plat_log("ends: %s", got ? "there" : "none");
            exit(got ? 0 : 1);
        }
#endif
        char iso[600];
        if (disc_find(iso, sizeof(iso))) {
            disc_ui_import(iso);        // (World Tour's menu pieces and fonts, once)
            if (!disc_ends_there())
                disc_ends_import(iso, disc_progress);       // (and how its band wins and loses: an import from before they were taken)
            res_wt_fonts();
            if (!disc_import_current())
                disc_run(iso);
            else
                disc_songs_go(iso);     // the disc's songs not made yet (or made by an older build)
        }
    }
    if (disc_songs_any())
        songs_drop_starters();
#endif
    tour_load();
    for (int i = 0; i < songs_count(); i++)
        if (strcmp(songs_get(i)->folder, cfg.last_song) == 0)
            sel = i;
    plat_set_perf(0);
    const char * e = getenv("GHV_AUTOPLAY");
    autoplay = e && atoi(e);
    plat_log("build " __DATE__ " " __TIME__);
#ifndef __vita__
    if (getenv("GHV_OUTDATED"))
        repair_check();                 // tests: Find outdated songs at start-up (then "waitdl" in GHV_SCRIPT)
    if (getenv("GHV_SHADECHECK"))
        venue_shade_check();            // tests: every venue loaded once
#endif
    if (getenv("GHV_SCREEN"))
        go(atoi(getenv("GHV_SCREEN")));     // tests: a menu screen (its number in the S_ list) from the start
    if (getenv("GHV_RUNVIEW"))
        rogue_enter();                  // tests: straight to a Tour screen (see rogue_enter)
    if (getenv("GHV_ARCADE")) {
        // tests: as if from the main menu's ARCADE, GHV_ARCADE=4 or 5 lanes
        arcade_mode = true;
        cfg.arcade = atoi(getenv("GHV_ARCADE")) == 5 ? 2 : 1;
        game_set_arcade(cfg.arcade);
        game_arcade_together(getenv("GHV_DUO") != NULL);
    }
    if (getenv("GHV_GOALS")) {
        // tests: three Crowd Goals on the song, as a Tour run sets them
        static const int k[3] = {2, 0, 1};
        static const float sh[3] = {0.3f, 0.05f, 0.5f};
        game_set_goals(3, k, sh, NULL, NULL);
        // and a Tour run's pedals and items with them
        static const int ped[4] = {0, 3, 9, 11}, cons[2] = {0, 3}, cn[2] = {1, 2};
        game_set_run_items(ped, 4, cons, cn, 2);
    }
    if (getenv("GHV_REPLAY")) {
        // tests: straight into a replay's file; it scores what its run did
        if (!start_replay(getenv("GHV_REPLAY"), 0)) {
            plat_log("result: can't play that replay");
            return 1;
        }
    } else if (getenv("GHV_SONG")) {
        // tests: straight into a song (GHV_SONG=index, GHV_PART, GHV_DIFF)
        const char * want = getenv("GHV_SONG");
        sel = atoi(want);
        for (int i = 0; i < songs_count(); i++)
            if (strstr(songs_get(i)->folder, want))
                sel = i;
        Song * s = songs_get(sel);
        int part = getenv("GHV_PART") ? atoi(getenv("GHV_PART")) : 0;
        int diff = getenv("GHV_DIFF") ? atoi(getenv("GHV_DIFF")) : 3;
        if (getenv("GHV_BATTLE"))
            game_battle(-1);        // tests: a battle (GHV_BATTLE=1)
#ifndef __vita__
        if (getenv("GHV_VERSUS"))
            game_versus_test(atoi(getenv("GHV_VERSUS")));       // tests: a made-up player on another device (the mode)
#endif
        if (s && getenv("GHV_PRACTICE")) {
            // tests: the song's practice menu (GHV_PRACTICE=1), to drive with GHV_SCRIPT
            sel_part = part, sel_diff = diff;
            read_sections(s);
            go(S_PRACTICE);
        } else if (s && (getenv("GHV_PEDALS") ? run_test_board(getenv("GHV_PEDALS"), part) : (void)0, game_start(s, part, diff))) {
            game_set_autoplay(autoplay);
            if (getenv("GHV_PEDALS"))
                game_set_run_items(run.pedal, RUN_SLOTS, NULL, NULL, 0);
            int dp, dd, dm;
            if (getenv("GHV_DUO") && sscanf(getenv("GHV_DUO"), "%d %d %d", &dp, &dd, &dm) == 3) {
                plat_seats_open(true);      // tests: a second player on this device (part, difficulty, mode)
                duo_mode = dm < 0 || dm >= PM_LOCAL ? 0 : dm;
                duo_armed = game_duo_start(dp, dd, dm); quad_armed = false;
                if (getenv("GHV_DUO_HUMAN"))
                    game_duo_autoplay(false);   // tests: the second player's played by the script (a virtual guitar)
                if (duo_armed && getenv("GHV_DUO_MORE")) {
                    // tests: a third and fourth player too ("part diff part diff"), the bot on them
                    int mp[2] = {-1, -1}, md[2] = {3, 3};
                    int got = sscanf(getenv("GHV_DUO_MORE"), "%d %d %d %d", &mp[0], &md[0], &mp[1], &md[1]);
                    for (int k = 0; k < got / 2; k++)
                        if (mp[k] >= 0 && game_duo_add(mp[k], md[k]))
                    game_duo_autoplay(!getenv("GHV_DUO_HUMAN"));
                }
            }
            go(S_PLAY);
        } else {
            // a test asking for a part the song hasn't got would wait at the title until its timeout
            plat_log("result: can't start %s part %d diff %d", s ? s->folder : want, part, diff);
            return 1;
        }
    } else {
#ifndef __EMSCRIPTEN__
        // the first time this build starts, say what's new; one press and it never shows again.
        // The web edition goes straight to the title: the "press X to continue" gate on the news page reads as a
        // stuck menu when the browser hasn't taken the first key press yet.
        char seen_path[400], line[32] = "";
        int seen = 0;
        snprintf(seen_path, sizeof(seen_path), "%sseen.txt", plat_data_dir());
        FILE * sf = fopen(seen_path, "r");
        if (sf) {
            if (fgets(line, sizeof(line), sf))
                seen = atoi(line);
            fclose(sf);
        }
        if (seen != GHV_BUILD && !getenv("GHV_RUNVIEW") && !getenv("GHV_SCREEN") && !cfg.setup && setup_wanted())
            news_read();                // (somebody who's never had it: nothing's new to them. The questions come after the title)
        else if (seen != GHV_BUILD && !getenv("GHV_RUNVIEW") && !getenv("GHV_SCREEN")) {     // (tests: a Tour screen, from the start)
            go(S_NEWS);
            if (cfg.setup == 2 && lang_device() != LANG_EN && setup_wanted())
                setup_begin(true), su_after = S_NEWS;       // (a game from before it spoke anything else, on a device that does)
        }
#endif
    }
    uint32_t last_buttons = 0;
    bool last_overlay = false;
    for (;;) {
#ifdef __EMSCRIPTEN__
        STEP("loop_top");
        if (!plat_web_rested())
            emscripten_sleep(1);        // (the browser gets its thread back every time round: at the frame's end, or here)
        STEP("loop_woke");
#endif
        if (!plat_poll(&pad))
            break;
        band3d_between();
#if !defined(__vita__) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
        if (getenv("GHV_READYTEX")) {
            make_ready(atoi(getenv("GHV_READYTEX")) == 2);
            break;
        }
#endif
        double t = plat_now_us() / 1e6;
        gap_s = t - now_s;
        now_s = t;
        // only the moment it comes up, so a flag that stays on can't keep pausing
        overlay_on = pad.overlay && !last_overlay;
        last_overlay = pad.overlay;
        pressed = pad.buttons & ~last_buttons;
        last_buttons = pad.buttons;
        update_repeat();
        menu_touch();
        res_band_lend(screen == S_SONGS || screen == S_SELECT);        // (nowhere a paused song can be behind)
        if (screen != S_PLAY) {
            // (put up as they're ready, and not in the middle of a song: the notes and cups made sharp for a big screen, a song's own pictures)
            res_crisp(false);
            res_later(false);
            ready_since = screen != S_SELECT ? -1 : ready_since < 0 ? now_s : ready_since;
            if (screen != S_SELECT)
                game_ready(NULL);
            if (screen != S_SELECT && screen != S_SONGS)
                game_rocker_ahead(0, NULL);
            art_keep();
        }
        // (several on a phone held upright, on controllers: the whole picture - each side of it cut off, so was each side's player)
        plat_portrait_song((screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME) && !(game_duo_on() && !game_touch_pads));
        plat_song_keys(screen == S_PLAY || setup_trying());
        plat_key_frets(game_arcade() ? (cfg.strum || cfg.touch_frets != 1 ? 0 : 2)
                                     : (cfg.strum || cfg.touch_frets != 1 ? 0 : 1));
        // a phone with a controller or a keyboard on it: those play, the on-screen pads go (a touch brings them back)
        game_touch_pads = touch_only && plat_input_last() != 2;
#ifndef __vita__
        {
            static int was = -1;
            if (getenv("GHV_INPUTLOG") && plat_input_last() != was)     // tests: what was played on last
                plat_log("input: last %d (controllers %d), touch pads %d", was = plat_input_last(), plat_ctrl_count(), game_touch_pads);
        }
#endif
        // (in menus every device drives them; on GET READY each its own seat, to join from; in a song each its player. The seats are dealt
        // as GET READY comes up with nobody joined, and kept while anybody is: a results screen passed by player 2 didn't make them player 1)
        {
            static int was_screen = -1;
            const bool local = !tour_on && !rogue_on;
            if (screen == S_SELECT && was_screen != S_SELECT && !lobby_join[1].in && !lobby_join[2].in && !lobby_join[3].in)
                plat_seats_open(!touch_only);
            was_screen = screen;
            if (screen != S_SELECT)
                phone_card = false;
            phone_mode(screen == S_PLAY || screen == S_RESUME);
            plat_seats(screen == S_PLAY && game_duo_on() ? 2 : screen == S_SELECT && local ? 1 : 0);
        }
        {
            float pbx, pbw;
            hb_n = 0;
            menu_alone = false;         // (each screen says these again as it draws)
            menu_want0 = menu_want1 = menu_first = 0;
            memset(menu_sec, 0, sizeof(menu_sec));
            portrait_menu = touch_only && screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME &&
                            plat_menu_band(&pbx, &pbw) > 60;
        }
#if !defined(__vita__) && !defined(__ANDROID__)
        game_pc_keys = !touch_only;     // a PC played on its keyboard
#endif   // the drawn pads are a phone's: a Vita's screen plays its cups as it always did
        mp_frame();
        {
            // the textures' share of graphics memory, logged as it moves by a few MB (on the Vita a full one crashed)
            static long long told = -1;
            long long tb = gfx_tex_bytes();
            if (told < 0 || llabs(tb - told) > (4 << 20)) {
                plat_log("textures: %lld MB (screen %d)", tb >> 20, screen);
                told = tb;
            }
        }
        int drawn = screen;
        plat_menu_pass(0);
#ifndef __vita__
        struct timespec prof_ts;
        clock_gettime(CLOCK_MONOTONIC, &prof_ts);
        double prof_t0 = prof_ts.tv_sec * 1e6 + prof_ts.tv_nsec / 1e3;
#endif
#ifdef __EMSCRIPTEN__
        STEP("run_screen");
#endif
        {
            // GHV_SLOWLOG (tests): every frame over 25 ms, on which screen, and how much of it was making pictures
            extern double gfx_load_us;
            double gfx_real_us(void);
            double f0 = gfx_real_us(), l0 = gfx_load_us;
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
            mp_auto();
#endif
            {
                // a menu screen fading up from dark as it comes on (a fifth of a second; not a song, not the pause)
                double since = now_s - screen_t;
                bool menu = screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME;
                gfx_end_veil(menu && since < 0.2 && !mix_ok ? (int)(110 * (1 - since / 0.2)) : 0);
            }
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
            // the menus at the screen's own size under Graphics' 75% or 50% too, their words sharp, where the card has the time (the song: its own)
            menu_clocked = cfg.render_scale < 100 && screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME;
            if (menu_clocked) {
                static GfxSharp sharpness;
                const int goal = plat_frame_goal();
                plat_render_whole(gfx_sharp_fits(&sharpness, 1000.0f / (goal > 0 ? goal : 240), 0));
                gfx_clock(1);
            }
#endif
#ifdef __EMSCRIPTEN__
            gfx_apart(screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME);
#endif
#ifndef __vita__
            if (!models_test())             // (tests: GHV_MODELS)
#endif
            run_screen();
            gfx_enter(0, 1, 1, false);      // (a menu coming in: only as far as its own frame)
            gfx_end_veil(0);
            double ft = gfx_real_us() - f0;
#ifndef __vita__
            static int slowlog = -1;
            if (slowlog < 0)
                slowlog = getenv("GHV_SLOWLOG") ? (atoi(getenv("GHV_SLOWLOG")) > 1 ? atoi(getenv("GHV_SLOWLOG")) : 25) : 0;
            if (slowlog) {
                // (and how long since the frame before began: a screen held back after a quick one is the screen's doing, or the card's)
                static double before;
                const double all = before > 0 ? f0 - before : 0;
                char gl[200] = "";
#ifdef GHV_CORE
                extern void gc_frame(char * out, size_t size);
                gc_frame(gl, sizeof(gl));
#endif
                static double last_ft, last_load;
                static char last_gl[200];
                if (all > slowlog * 1000.0)
                    plat_log("slow frame: %.1f ms, %.1f of it ours, screen %d at %.2f (pictures %.1f ms) %s", all / 1000, last_ft / 1000, drawn, game_time(), last_load / 1000, last_gl);
                before = f0, last_ft = ft, last_load = gfx_load_us - l0;
                snprintf(last_gl, sizeof(last_gl), "%s", gl);
            }
#else
            // the Vita's log: what made a menu hang. Each line is a write to the card: frames crawling one after another
            // wrote one a frame and slowed them further, so at most a line every 2 s, with how many were left out
            static double slow_logged = -10;
            static int slow_more;
            if (ft > 250000) {
                if (now_s - slow_logged >= 2) {
                    plat_log("slow frame %.0f ms screen %d (pictures %.0f ms)%s", ft / 1000, drawn, (gfx_load_us - l0) / 1000,
                             slow_more ? " (and more since the last line)" : "");
                    slow_logged = now_s;
                    slow_more = 0;
                } else
                    slow_more++;
            }
#endif
        }
#ifdef __EMSCRIPTEN__
        STEP("after_run_screen");
#endif
#ifndef __vita__
        if (getenv("GHV_PROFILE") && screen == S_PLAY) {
            // tests: the CPU a song's frame takes (its GL calls included), and the band's posing on the worker
            extern volatile double band3d_pose_us;
            extern volatile int band3d_pose_n, band3d_pose_verts;
            static double sum, worst;
            static int n, calls, calls_worst;
            int dc = gfx_draw_calls();
            static long long cp, cp_worst;
            long long cb = gfx_copy_bytes();
            cp += cb;
            cp_worst = cb > cp_worst ? cb : cp_worst;
            calls += dc;
            calls_worst = dc > calls_worst ? dc : calls_worst;
            clock_gettime(CLOCK_MONOTONIC, &prof_ts);
            double us = prof_ts.tv_sec * 1e6 + prof_ts.tv_nsec / 1e3 - prof_t0;
            static double slow;
            if (slow <= 0)
                slow = atof(getenv("GHV_PROFILE")) > 1 ? atof(getenv("GHV_PROFILE")) * 1000 : 12000;     // (GHV_PROFILE=4: every frame that took 4 ms or more)
            if (us > slow)
                plat_log("profile: slow frame %.1f ms at %.2f s (%.4f)", us / 1000, game_time(), prof_ts.tv_sec + prof_ts.tv_nsec / 1e9);     // (tools/dev/slow.sh reads this)
            sum += us;
            worst = us > worst ? us : worst;
            if (++n == 600) {
                plat_log("profile: frame %.2f ms (worst %.2f), %d draw calls (worst %d), posing %d a frame, %.2f ms each, %d verts each",
                         sum / n / 1000, worst / 1000, calls / n, calls_worst, band3d_pose_n / n,
                         band3d_pose_n ? band3d_pose_us / band3d_pose_n / 1000 : 0, band3d_pose_n ? band3d_pose_verts / band3d_pose_n : 0);
                plat_log("profile: the Vita's GL copies %.1f MB a frame (worst %.1f)", cp / 1048576.0 / n, cp_worst / 1048576.0);
                cp = cp_worst = 0;
                sum = worst = 0;
                n = calls = calls_worst = 0;
                band3d_pose_us = 0;
                band3d_pose_n = band3d_pose_verts = 0;
            }
        }
#endif
        if (portrait_menu && drawn == screen) {
            // held upright: the menu's panel drawn again under its list (its second view), nothing pressed this time
            menu_focus(screen_frames < 2);
            if (plat_menu_second()) {
                int keep_taps = tap_item_count, keep_hb = hb_n;
                uint32_t kp = pressed, kr = repeat;
                pressed = repeat = 0;
                tapped_key = -1;
                tap_frozen = true;
                plat_menu_pass(1);
                run_screen();
                plat_menu_pass(0);
                gfx_clip_off();             // its scissor off: the pad and the next frame draw anywhere
                tap_frozen = false;
                tap_item_count = keep_taps;
                hb_n = keep_hb;
                pressed = kp;
                repeat = kr;
            }
        }
        {
            // a phone held upright: the menu's list brought in close, the thumb pad under it
            bool song = screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME;
            if (!portrait_menu)
                menu_focus(true);
            draw_menu_pad(touch_only && !song && drawn == screen);
        }
        // One menu gives way to the next in a tenth of a second: a picture of the last one, still, fading over the new. (First it was three fades out of black at every
        // step; then each frame mixed with the mix before it, and all that moved left a smear for half a second: "this blur on the menus is weird" - the user.) Not into a
        // song, nor out of one
        {
            const bool menu = screen != S_PLAY && screen != S_PAUSE && screen != S_RESUME;
            const double in = now_s - mix_t;
            static double cut_at = -99;
            if (!menu)
                mix_ok = false;
            else {
                if (mix_ok && cut_at != mix_t)
                    gfx_menu_cut(), cut_at = mix_t;
                if (mix_ok && in < MIX_S) {
                    // (the frame it's chosen in draws nothing: the old one whole)
                    const float t = drawn != screen || in <= 0 ? 0 : (float)(in / MIX_S);
                    gfx_menu_over((1 - t) * (1 - t));
                }
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
                // (a phone's graphics pay dearly for reading their own picture back: only with something held down, about to choose, or giving way already)
                mix_ok = (pad.ntouch > 0 || pad.buttons || in < 0.4) && gfx_menu_keep();
#else
                mix_ok = gfx_menu_keep();
#endif
            }
        }
        if (screen != S_PLAY)
            crowd3d_prepare();          // (the crowd's people made in the background, the first time: a second or two)
        take_downloads();
        plat_busy(dl_jobs_active() > 0 || (shrink_running && !idle_list));
        {
            // left alone in a menu: the idle shrink may work (see idle_shrink)
            static double last_input;
            if (pressed || pad.buttons || pad.ntouch)
                last_input = now_s;
            bool song = screen == S_PLAY || screen == S_PAUSE || screen == S_RESUME;
            idle_shrink(!song && now_s - last_input > 30 && dl_jobs_active() == 0 && screen != S_MULTI &&
                        screen != S_MLOBBY && screen != S_MSHARE);
        }
        {
            // a controller just plugged in that nothing knows: say where it's set up
            int nd = plat_ctrl_new();
            if (nd >= 0 && screen != S_CONTROLLERS) {
                char t[160];
                snprintf(t, sizeof(t), "%s: set it up in Options, Controls, Controllers", plat_ctrl_name(nd));
                say(t);
            }
        }
        // downloads keep the Vita from sleeping (a second at a time)
        static double awake_t;
        if (now_s - awake_t > 1) {
            awake_t = now_s;
            if (dl_jobs_active())
                plat_keep_awake();
        }
        screen_frames++;
        plat_half_rate(drawn == S_PLAY && screen == S_PLAY && cfg.frame_rate == 30 && outro_t < 0);
        if (skip_draw) {
            skip_draw = false;
            plat_skip_frame();
        } else {
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
            if (menu_clocked)
                gfx_clock(-1);
#endif
            plat_swap();
        }
    }
    band3d_quit();
    audio_quit();
#ifndef __EMSCRIPTEN__
    disc_songs_stop();          // (the disc's songs being made: it wrote on through the shutdown and crashed)
#endif
    plat_quit();
#if !defined(__vita__) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    fflush(NULL);
#ifndef __vita__
    if (getenv("GHV_GPROF"))
        exit(0);                        // tests: a profiling build writes its gmon.out at exit()
#endif
    _Exit(0);                           // (as EXIT does: no tear-down under a thread still at work)
#endif
    return 0;
}
