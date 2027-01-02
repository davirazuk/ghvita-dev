// The platform under the game: the Vita (plat_vita.c) or a desktop test build on SDL2 (plat_sdl.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

// A phone (or -DGHV_GLES on the desktop, to test the same path): OpenGL ES 1.1 and a phone's budget. Said here, for every file: it was only
// said in gfx.c and plat_sdl.c, so the game itself never knew and gave phones what a PC gets (a crowd of 1024, every effect, the PC's shadows)
// (GHV_ES3: a phone strong enough for what a PC draws, on OpenGL ES 3 through gl_core.c as the PS5 is. The app has both, and starts the one the phone can hold 60 with)
#if (defined(__ANDROID__) || defined(GHV_GLES)) && !defined(GHV_ES3)
#define GHV_ES 1
#endif
// A PS5 (tools/ps5), or a PC build that shows its menus and updates as one does (-DGHV_PS5_TEST): played on a pad, no window, no keyboard
#if defined(__PROSPERO__) || defined(GHV_PS5_TEST)
#define GHV_PS5 1
#endif

// The tests' switches (GHV_...) are asked for all over, every frame: each place looks its own up once and keeps the answer (it was 270 searches
// through the whole environment a frame, a sixth of the main thread's own work). Nothing sets one while the game runs
#ifndef __vita__
#define getenv(name) __extension__({                                                                                     \
        static char * kept_;                                                                                             \
        static bool asked_;                                                                                              \
        char * it_;                                                                                                      \
        if (!__builtin_constant_p(name))                                                                                 \
            it_ = (getenv)(name);                                                                                        \
        else {                                                                                                           \
            if (!asked_)                                                                                                 \
                kept_ = (getenv)(name), asked_ = true;                                                                   \
            it_ = kept_;                                                                                                 \
        }                                                                                                                \
        it_;                                                                                                             \
    })
#endif

#define SCREEN_W 960
#define SCREEN_H 544
#define AUDIO_RATE 48000

enum {
    BTN_UP = 1 << 0, BTN_DOWN = 1 << 1, BTN_LEFT = 1 << 2, BTN_RIGHT = 1 << 3,
    BTN_CROSS = 1 << 4, BTN_CIRCLE = 1 << 5, BTN_SQUARE = 1 << 6, BTN_TRIANGLE = 1 << 7,
    BTN_L = 1 << 8, BTN_R = 1 << 9, BTN_START = 1 << 10, BTN_SELECT = 1 << 11,
};

#define MAX_TOUCH 6

typedef struct {
    uint32_t buttons;               // held
    uint8_t key_strum;              // a PC keyboard's strum keys held in a song (the arrows up and down)
    uint8_t key_frets;              // a PC keyboard's frets held in a song: bit per lane (0-4), bit 5 the open note
    float lx, ly, rx, ry;           // sticks, -1..1
    int ntouch;                     // front touch screen, in screen pixels
    float touch_x[MAX_TOUCH], touch_y[MAX_TOUCH];
    int back_n;                     // the rear touchpad: the fingers on it, and where (0..1)
    int back_id[4];
    float back_xs[4], back_ys[4];
    int touch_id[MAX_TOUCH];
    float accel[3];                 // the accelerometer (g): which way is down, in the Vita's own frame
    bool has_motion;
    bool overlay;                   // the system's quick menu is over the app (Vita)
    bool guitar;                    // a guitar controller played this frame: its frets want the strum, whatever Strum says
} Pad;

// Controllers and guitars (Options > Controls > Controllers): every device plugged in, and each one's inputs bound to a
// guitar's (frets, strum, Star Power, whammy, Start), as Clone Hero sets one up; kept per kind of device, so any guitar
// there's ever been works. Without a set-up of its own a device does what the system says it is (an Xbox pad, a 360
// guitar) and nothing if it says nothing
enum { CB_GREEN, CB_RED, CB_YELLOW, CB_BLUE, CB_ORANGE, CB_DOWN, CB_UP, CB_STAR, CB_WHAMMY, CB_START, CB_COUNT };
int plat_ctrl_count(void);
const char * plat_ctrl_name(int dev);
int plat_ctrl_kind(int dev);                 // 0 a pad, 1 a guitar (as the system knows it), 2 a drum kit, 3 the device's own buttons (a Vita)
// what was used last: 0 nothing yet, 1 the touch screen, 2 a controller or a keyboard (one plugged in counts). A phone
// hides its on-screen pads while it's 2
int plat_input_last(void);
bool plat_ctrl_pad(int dev);              // a gamepad, played as one (not a guitar)
bool plat_ctrl_bound(int dev);               // set up as a guitar here
bool plat_pad_bound(int dev);                 // this gamepad has a custom pad preset
void plat_pad_forget(int dev);                 // remove a custom pad preset
void plat_pad_capture_reset(int dev);
bool plat_pad_capture(int dev, char * what, int size);
void plat_pad_set(int dev, int lane, const char * what); // lane 0-4, or a menu button target via name
void plat_ctrl_capture_reset(int dev);       // what it shows now is its rest
bool plat_ctrl_capture(int dev, char * what, int size);  // an input gone from its rest ("b3", "h0u", "a2+"), once
void plat_ctrl_set(int dev, int bind, const char * what); // NULL: that one unset
void plat_ctrl_forget(int dev);              // its set-up gone
void plat_ctrl_restore(int dev);             // its set-up as it was saved (a set-up stopped half way)
void plat_ctrl_save(void);
void plat_ctrl_quiet(bool on);               // controllers give the game nothing (being set up)
int plat_ctrl_new(void);                     // a device just plugged in with no set-up and nothing the system knows it as: its number, once (-1 none)

void plat_init(void);
void plat_quit(void);
// reads the pad; false when the app should close (the desktop window was closed)
// in a song a PC keyboard's letters are frets (A S D F G, J K L, Space): not the Vita buttons they stand for in menus
void plat_song_keys(bool on);
void plat_key_frets(int layout);    // 0: A S D F G, 1: A S + J K L
// Keyboard keys the player can change (Options > Controls > Keyboard keys). The bindings are kept in cfg.key_sc;
// these only ask the device what a scancode looks like and what its own defaults are.
int plat_key_last(void);                  // a key pressed since the last call, as a scancode (0: none)
const char * plat_key_name(int sc);       // what it's called on this device ("A", "Left Shift", "Space")
void plat_keys_default(int * dst, int n); // this device's own binding for each action
bool plat_poll(Pad * pad);
// Several playing on one device: each has a seat, 0 to 3, and what they play with is theirs while they're there.
// plat_seats_open: who has what, worked out afresh - the device last pressed is player 1's, the others follow as they're plugged in, the device's
// own keys last (own_joins false: those are always player 1's: a phone's screen). plat_seats: 0 every device is player 1's (the menus), 1 each
// its own seat's (GET READY, to join from), 2 each the player its seat is in the song (plat_seats_play's: seat -> player)
void plat_seats_open(bool own_joins);
void plat_seats(int mode);
void plat_seats_play(const int8_t who[4]);
bool plat_seat_there(int seat);             // something to play with is there
const char * plat_seat_name(int seat);      // what it is ("the keyboard", a controller's name)
bool plat_pad_last(void);                   // a controller (not the keyboard) was the last thing pressed
bool plat_poll_player(int p, Pad * pad);    // player p's pad this frame (p >= 1; false: none)
int plat_memory_mb(void);             // how much memory the device has (0: it doesn't say)
bool plat_page(void);                   // it's a browser's page
const char * plat_language(void);       // the language the device is set to: "pt", "en" ("" unknown)
void plat_swap(void);
void plat_test_song(void);          // tests: the clock and the dice as every other run of this song has them (not the Vita's)
bool plat_web_rested(void);          // the browser: it's had its thread back since this was last asked
// where the 960x544 picture sits in the window (pixels, from the bottom left), and the window's size (not the Vita's)
void plat_view(int * x, int * y, int * w, int * h, int * full_w, int * full_h);
float plat_render_scale(void);     // the picture drawn this much smaller than plat_view's and stretched at the swap (1: as it is)
void plat_render_auto(int percent);  // no bigger than this % of the window for now, whatever the setting (a PC behind its frames)
void plat_render_whole(bool on);    // (that's been done: the rest of this frame is drawn at plat_view's own size)
// a phone held upright: the screen under the picture, in the game's units (960 across); 0 otherwise. A finger there
// comes in with y past SCREEN_H
float plat_below(void);
int plat_phone_full(int set);               // the two games in a phone's app: 1 the PC's whole picture, 0 the plain one, -1 no choice. set 0 or 1: what the next start is
void plat_too_much(const char * why);      // a song couldn't be held at 60 a second with everything let go of (a phone has a plainer game to start next time)
void * plat_gl_proc(const char * name);   // an OpenGL function past 1.1 by name (NULL: none)
void plat_portrait_song(bool on);    // a song's own portrait layout (on) or a menu's (the whole picture)
// a menu held upright: the stretch of the picture worth seeing (x0 and width, in its 960), shown as big as fits over
// the thumb pad; and where that leaves things: the picture's units shown across, and the strip under it (0: not upright)
void plat_menu_focus(float x0, float w);
float plat_menu_band(float * x0, float * w);
float plat_menu_pad(void);           // the pad's band at the bottom, in those units
// the rest of a menu's picture (its panel) under the list, drawn as a second pass of the screen: from x0, w wide, from y0 down to y1; first_to: how far down the list's own part
// goes; pad_extra: the menu's own buttons' rows over the pad, in parts of the width
void plat_menu_focus2(float x0, float w, float y0, float y1, float first_to, float pad_extra);
void plat_menu_pass(int pass);
bool plat_menu_second(void);
bool plat_pass_scissor(int sc[4]);
#define PORTRAIT_CROP 270       // held upright, this much of each side of the picture is off the screen (a song: the highway fills the width; room under it for big pads)
#define PORTRAIT_UNDER 560      // and this much under it (in its units) for the song's name and the pads
#define PORTRAIT_BAR 56.0f      // (held upright: the HUD's bar across the top of the picture ends here; the words are under it)
#define PORTRAIT_LYRIC_LEFT (PORTRAIT_CROP + 8.0f)
#define PORTRAIT_LYRIC_RIGHT (SCREEN_W - PORTRAIT_CROP - 6.0f)
// a frame not drawn (30 fps): its time passes as if it were shown, nothing new goes on the screen
void plat_skip_frame(void);
// 30 fps in songs: a drawn frame every second refresh, a frame only read (plat_skip_frame) between. The swap doesn't
// wait for the screen (it's queued), so the pacing has to be kept by the refresh count, both kinds of frame
void plat_half_rate(bool on);
// wait for the display's refresh after each frame (off: the frame cap alone paces it)
void plat_vsync(bool on);
int plat_full_screen(int to);           // a PC's window: 1 full screen, 0 not (to -1: as it is). -1: this device has no such choice
int plat_smooth(int to);                // edges smoothed by how many samples a pixel: 0 none, 2, 4, 8, 1 by the screen (to -1: what's chosen); from the next start on. -1: no choice here
int plat_screen_mode(int to, char * name, size_t size);     // a PS5's picture (1080p to 4K, 60 or 120 a second) and what it's called; to -1: what's chosen. From the next start on. -1: no choice here
int plat_mics(int i, char * name, size_t size);     // the microphones there are to choose from, and the name of one of them (0: only the one)
void plat_mic_pick(const char * name);  // the one plat_mic_open opens ("": the device's own choice)
// in songs the Vita's clocks follow the load (plat_swap watches the frame times): trouble elsewhere (the audio
// decoder falling behind) asks for full speed
void plat_perf_trouble(void);
// shows a frame drawn outside the main loop (the loading screen); the tests' fixed clock doesn't count it
void plat_present(void);
int64_t plat_now_us(void);
const char * plat_data_dir(void);       // saves, settings, songs/ (ends in '/')
bool plat_asset_here(const char * path);     // the browser: come down already, or nobody's to fetch (asked for if not); true elsewhere
void plat_wait_asset(const char * path);   // browser: fetch a file that downloads in the background, if the page has it (no-op elsewhere)
const char * plat_asset_dir(void);      // the app's own files (ends in '/')
// the player picks their World Tour disc image in the system's file picker (a phone: Android lets an app read a
// download only so); path: one this game can open. false: no picker here, or none picked
bool plat_disc_pick(char * path, int size);
bool plat_disc_remove(const char * path);   // the image gone (a picked one through the picker's own grant)
const char * plat_app_dir(void);        // where the app's installed, to write to
void plat_run_updater(const char * staged, const char * app, const char * old);     // returns only if it couldn't start
// starts the audio output: mix() fills frames of 48 kHz interleaved stereo and is called from the audio thread;
// started() is told when that buffer starts playing, as (first frame's number since start, plat_now_us())
void plat_audio_start(void (*mix)(int16_t * out, int frames), void (*started)(int64_t frame, int64_t when_us));
// the microphone: a port (<0: none), read blocks until a grain of mono samples is in
int plat_mic_open(int grain, int rate);
bool plat_mic_muted(void);              // it's open, and switched off on the controller itself (a PS5's: the button under the PS one)
void plat_mic_read(int port, short * out);
#ifdef __EMSCRIPTEN__
int plat_mic_available(int port);         // the browser: samples waiting to be read (it can't wait for them)
#endif
void plat_mic_close(int port);
// a worker thread (on the Vita: on core 1 or 2, below the audio thread's priority; core 0 runs the game), or with
// PLAT_BACKGROUND a thread below all of those (the downloader)
#define PLAT_BACKGROUND 0
// PLAT_SIDE: core 2 just below the audio decoder there (the band's second posing worker)
#define PLAT_SIDE 3
bool plat_thread(const char * name, int (*fn)(void * arg), void * arg, int core);     // false: there's no memory for one
void plat_sleep_us(int us);
// 0: light (menus), 1: full speed (a song)
void plat_set_perf(int level);
void plat_busy(bool on);            // downloads or installs working in a menu: a Vita's full clocks meanwhile
// the sound's delay the device reports beyond what the song's clock counts (its mixer, speaker, Bluetooth headphones):
// Clone Hero's hardware latency. *estimated: the system doesn't say, it's the buffers' size. -1: unknown
int plat_audio_latency_ms(bool * estimated);
struct tm;
void plat_local_time(struct tm * out);  // the date and time as the console's clock is set (its own time zone)
int plat_battery(bool * charging);      // % of charge left, -1 where there's no battery to tell
void plat_log(const char * fmt, ...) __attribute__((format(printf, 1, 2)));
// the browser: the picture's pixels a step down (dir < 0) or up; false when it can't (other platforms: always)
bool plat_web_res(int dir);
float plat_frame_busy(void);            // the last frame's own work, in milliseconds: from one's end to the next one's, without the wait between them (a PC's, a phone's)
int plat_picture_lag_ms(void);          // how long after a frame's begun the strike line of it is on the screen (0: not known here)
int plat_frame_goal(void);              // how many frames a second are being drawn for (the cap or the screen's own rate; 0: as many as come)
void plat_haptic(float strength, int ms);  // a phone's vibration: strength 0..1 for ms milliseconds (elsewhere nothing)
// the network, started on first use: false (and why) when there's no connection
bool plat_net_up(char * err, int err_size);
// while downloading: the Vita mustn't go to sleep (the screen may still turn off)
void plat_keep_awake(void);
// typing: the Vita's keyboard dialog over the game (which keeps drawing), the desktop's keyboard. poll: 0 while
// typing (text has it so far, for the desktop build to show), 1 entered (text has it), -1 cancelled
void plat_text_begin(const char * title, const char * initial);
int plat_text_poll(char * text, int size);
// a phone's own keyboard kept up beside the game's: what the game's keys typed handed to it, and it put away
void plat_text_set(const char * text);
void plat_text_end(void);
// a test build's scripted input and screenshots (no-ops on the Vita)
void plat_screenshot(const char * name);// bytes free on the card, -1 if it can't be told
long long plat_free_bytes(void);

