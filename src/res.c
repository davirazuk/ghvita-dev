#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "res.h"
#include "crisp.h"
#include "bakefs.h"
#include "plat.h"
#include "songs.h"
#include "band3d.h"
#include "disc.h"

Res res;

typedef struct {
    char name[40];
    Sprite sprite;
} Entry;

struct Atlas {
    Tex * tex;
    int count;
    Entry * entries;
};

static int by_name(const void * a, const void * b)
{
    return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}

Atlas * atlas_load(const char * png, const char * txt, int flags)
{
    FILE * f = fopen(txt, "r");
    if (!f) {
        plat_log("atlas: can't open %s", txt);
        return NULL;
    }
    Atlas * a = calloc(1, sizeof(Atlas));
    if (!a) {
        fclose(f);
        return NULL;
    }
    a->tex = tex_load(png, flags);
    int cap = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        Entry e;
        int x, y, w, h;
        if (sscanf(line, "%39s %d %d %d %d", e.name, &x, &y, &w, &h) != 5)
            continue;
        if (a->count == cap) {
            Entry * more = realloc(a->entries, (size_t)(cap ? cap * 2 : 128) * sizeof(Entry));
            if (!more)
                break;
            a->entries = more;
            cap = cap ? cap * 2 : 128;
        }
        float iw = a->tex ? 1.0f / a->tex->w : 0, ih = a->tex ? 1.0f / a->tex->h : 0;
        Sprite s = {a->tex, x * iw, y * ih, (x + w) * iw, (y + h) * ih, w, h};
        e.sprite = s;
        a->entries[a->count++] = e;
    }
    fclose(f);
    qsort(a->entries, a->count, sizeof(Entry), by_name);
    return a;
}

// NULL when the atlas hasn't it (atlas_get gives a clear one, and says so in the log once)
const Sprite * atlas_find(Atlas * a, const char * name)
{
    if (!a)
        return NULL;
    // (by halves, the name as it's given: printed into a key first, forty times a frame, it cost more than the search)
    for (int lo = 0, hi = (int)a->count - 1; lo <= hi;) {
        const int mid = (lo + hi) / 2, c = strcmp(name, a->entries[mid].name);
        if (!c)
            return &a->entries[mid].sprite;
        if (c < 0)
            hi = mid - 1;
        else
            lo = mid + 1;
    }
    return NULL;
}

// (what isn't there isn't seen: it was a white square, on every note hit where the hits' fire hadn't come along, and a line in the log each frame, a write to a Vita's card)
const Sprite * atlas_get(Atlas * a, const char * name)
{
    static Sprite missing = {NULL, 0, 0, 1, 1, 4, 4};
    static const char * said[32];
    static int said_n;
    const Sprite * s = atlas_find(a, name);
    if (s)
        return s;
    if (!missing.tex) {
        static const uint8_t clear[4 * 4 * 4];
        missing.tex = tex_rgba(clear, 4, 4, 0);
    }
    int i = 0;
    while (i < said_n && said[i] != name)
        i++;
    if (i == said_n && said_n < 32) {
        said[said_n++] = name;
        plat_log("atlas: no sprite %s", name);
    }
    return &missing;
}

// a sheet with its fire turned blue: the edges deep, the heart still white
static void to_blue(uint8_t * px, int w, int h)
{
    for (size_t i = 0; i < (size_t)w * h; i++) {
        uint8_t * p = px + i * 4;
        const int r = p[0], g = p[1], b = p[2], o = (r * 10 + g * 26 + b * 205) >> 8, q = (r * 72 + g * 179) >> 8;
        p[0] = (uint8_t)(o > 255 ? 255 : o), p[1] = (uint8_t)(q > 255 ? 255 : q), p[2] = (uint8_t)r;
    }
}

static Atlas * atlas_blue(const Atlas * from, const char * png)
{
    Atlas * a = from ? calloc(1, sizeof(Atlas)) : NULL;
    if (a && (a->entries = malloc((size_t)from->count * sizeof(Entry))) != NULL) {
        a->tex = tex_changed(png, TEX_MIPMAP | TEX_COMPRESS, 0xb1e51bu, to_blue);
        a->count = from->count;
        for (int i = 0; i < a->count; i++)
            a->entries[i] = from->entries[i], a->entries[i].sprite.tex = a->tex;
    }
    if (a && !a->tex) {
        free(a->entries), free(a);
        return NULL;
    }
    return a;
}

// (the release's own step, main.c's make_ready: the fire of a hit as a hand-held has it, in both its colours. The two dearest of all a Vita makes, and its start waits for them)
bool res_fx_ready(void)
{
    char a[400];
    snprintf(a, sizeof(a), "%shwfx_s.png", plat_asset_dir());
    Tex * t = tex_load(a, TEX_MIPMAP | TEX_COMPRESS), * sp = tex_changed(a, TEX_MIPMAP | TEX_COMPRESS, 0xb1e51bu, to_blue);
    const bool ok = t && sp;
    tex_free(t), tex_free(sp);
    return ok;
}

// ---- the notes and the cups on a big screen: each made twice as big with its edges kept (crisp.c), on a thread of its own while the menus are up, and put where the small one was
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
#define CRISP 1
static struct {
    char png[520];
    uint8_t * px;
    int w, h, state;            // state: 0 nothing, 1 being made, 2 made, 3 in (or not to be); __atomic
} crisp;

static bool crisp_of(const char * n)
{
    return !strncmp(n, "gem_", 4) || !strncmp(n, "star_normal", 11) || !strncmp(n, "star_hopo", 9) || !strncmp(n, "star_tap", 8) || !strncmp(n, "cap_", 4) || !strncmp(n, "open", 4) ||
           (!strncmp(n, "cup", 3) && strcmp(n, "cup_glow"));
}

// where the nth of them goes in the big sheet (the same way round each time)
static void crisp_at(int * x, int * y, int * row, int w, int h)
{
    if (*x + w > crisp.w)
        *x = 0, *y += *row, *row = 0;
    *row = h + 8 > *row ? h + 8 : *row;
}

static int crisp_thread(void * arg)
{
    (void)arg;
    int w = 0, h = 0, x = 0, y = 0, row = 0;
    uint8_t * px = gfx_load_pixels(crisp.png, &w, &h), * out = calloc((size_t)crisp.w * crisp.h, 4);
    for (int i = 0; px && out && i < res.game->count; i++) {
        const Sprite * s = &res.game->entries[i].sprite;
        if (!crisp_of(res.game->entries[i].name))
            continue;
        crisp_at(&x, &y, &row, s->w * 2, s->h * 2);
        if (y + s->h * 2 <= crisp.h)
            crisp_one(px + ((size_t)(s->v0 * h + 0.5f) * w + (size_t)(s->u0 * w + 0.5f)) * 4, w * 4, s->w, s->h, out + ((size_t)y * crisp.w + x) * 4, crisp.w * 4);
        x += s->w * 2 + 8;
    }
    if (!px || !w || !h)
        free(out), out = NULL;              // (nothing to make it from: the small ones stay. An empty sheet put in their place was a highway with no notes on it)
    free(px);
    crisp.px = out;
    __atomic_store_n(&crisp.state, 2, __ATOMIC_RELEASE);
    return 0;
}

void res_crisp(bool now)
{
    int st = __atomic_load_n(&crisp.state, __ATOMIC_ACQUIRE);
    if (st == 0) {
        int ww, wh;
        int x_, y_, vw, vh;
        plat_view(&x_, &y_, &vw, &vh, &ww, &wh);
        wh = vh < wh ? vh : wh;
        if (!res.game || !res.game->tex || wh < 900 || getenv("GHV_NOCRISP")) {
            crisp.state = wh < 900 ? 0 : 3;         // (a small window may be made a big one)
            return;
        }
        crisp.w = 4096, crisp.h = 2048;
        snprintf(crisp.png, sizeof(crisp.png), "%sgame.png", plat_asset_dir());
        crisp.state = 1;
        if (!plat_thread("crisp", crisp_thread, NULL, PLAT_BACKGROUND))
            crisp.state = 3;
        return;
    }
    for (int i = 0; now && st == 1 && i < 5000; i++) {
        plat_sleep_us(1000);
        st = __atomic_load_n(&crisp.state, __ATOMIC_ACQUIRE);
    }
    if (st != 2)
        return;
    crisp.state = 3;
    Tex * t = crisp.px ? tex_rgba(crisp.px, crisp.w, crisp.h, TEX_MIPMAP) : NULL;
    plat_log("notes and cups: %s", t ? "the sharp ones are in" : "as they are (no sharp ones to be had)");
    int x = 0, y = 0, row = 0;
    for (int i = 0; t && i < res.game->count; i++) {
        Sprite * s = &res.game->entries[i].sprite;
        if (!crisp_of(res.game->entries[i].name))
            continue;
        crisp_at(&x, &y, &row, s->w * 2, s->h * 2);
        const int w = s->w * 2, h = s->h * 2, at = x;
        x += w + 8;
        if (y + h > crisp.h)
            continue;
        s->tex = t;
        s->u0 = (float)at / crisp.w, s->u1 = (float)(at + w) / crisp.w, s->v0 = (float)y / crisp.h, s->v1 = (float)(y + h) / crisp.h;
    }
    free(crisp.px);
    crisp.px = NULL;
}
#else
void res_crisp(bool now)
{
    (void)now;
}
#endif

static Tex * load_tex(const char * name, int flags)
{
    char path[512];
    snprintf(path, sizeof(path), "%s%s", plat_asset_dir(), name);
    return tex_load(path, flags);
}

static Tex * load_tex_p8(const char * name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s%s", plat_asset_dir(), name);
    return tex_load_paletted(path, 0);
}

static Sound * load_sound(const char * name)
{
    char path[512];
    snprintf(path, sizeof(path), "%ssfx/%s.ogg", plat_asset_dir(), name);
    return sound_load(path);
}

static int by_string(const void * a, const void * b)
{
    return strcmp((const char *)a, (const char *)b);
}

// the sign: STAGE over DIVE, each a half of its picture, with its light on what's behind it, and now and then one of them stutters as a tube does (`live`: not on a loading screen, which stands still as often as not; never with
// the flashes turned down)
void res_title_sign(float x, float y, float w, bool live)
{
    if (!res.logo)
        return;
    static const float dips[4][2] = {{0.06f, 0.35f}, {0.13f, 1}, {0.20f, 0.25f}, {0.27f, 0.94f}};       // (till then, this bright)
    const float h = w * 330 / 512, cut = 0.492f;
    float on[2] = {1, 1};
    for (int k = 0; k < 2 && live && !cfg.flashes; k++) {
        const double at = fmod(plat_now_us() / 1e6 + (k ? 5.2 : 10.0), k ? 9.7 : 14.3);
        for (int i = 3; i >= 0; i--)
            on[k] = at < dips[i][0] ? dips[i][1] : on[k];
    }
    if (res.game) {
        gfx_sprite(atlas_get(res.game, "glow"), x - w * 0.16f, y - h * 0.16f, w * 1.32f, h * 1.32f, RGBA(4, 0, 12, 190));       // (the dark it hangs in)
        gfx_blend(BLEND_ADD);
        gfx_sprite(atlas_get(res.game, "glow"), x - w * 0.36f, y - h * 0.62f, w * 1.72f, h * 1.70f, RGBA(255, 20, 120, (int)(105 * on[0])));
        gfx_sprite(atlas_get(res.game, "glow"), x - w * 0.36f, y - h * 0.08f, w * 1.72f, h * 1.70f, RGBA(0, 120, 255, (int)(105 * on[1])));
        gfx_blend(BLEND_ALPHA);
    }
    for (int k = 0; k < 2; k++) {
        const float v0 = k ? cut : 0, part = k ? 1 - cut : cut;
        gfx_sprite(&(Sprite){res.logo, 0, v0, 1, v0 + part, res.logo->w, res.logo->h * part}, x, y + v0 * h, w, part * h, RGBA(255, 255, 255, (int)(255 * on[k])));
    }
}

static Tex * res_venue_preview_(const char * zone);
// the title's ground: one of the game's own stages with its light down, over the strips round the picture too (a phone on its side, a 16:10 monitor, a tablet), grown to cover them. The sign's hung on it afterwards, and whoever plays
// stands on it
void res_title_ground(void)
{
    gfx_over(true, true);
    gfx_2d();
    const float ox = gfx_over_x(), oy = gfx_over_y(), fw = SCREEN_W + 2 * ox, fh = SCREEN_H + 2 * oy;
    Tex * v = strcmp(cfg.venue, "song") && strcmp(cfg.venue, "random") && strcmp(cfg.venue, "classic") ? res_venue_preview_(cfg.venue) : NULL;
    v = v ? v : res_venue_preview_("recordstore");
    if (v) {
        const float g = fmaxf(fw / SCREEN_W, fh / SCREEN_H), w = SCREEN_W * g, h = SCREEN_H * g;
        gfx_sprite(&(Sprite){v, 0, 0, 1, 1, 960, 544}, (SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h, RGBA(74, 62, 104, 255));
    } else if (res.bg_title) {
        const float g = fmaxf(fw / SCREEN_W, fh / SCREEN_H), w = SCREEN_W * g, h = SCREEN_H * g;
        const Sprite s = sprite_whole(res.bg_title);
        gfx_sprite_uv(&s, (SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h, 0, 0, 960.0f / res.bg_title->w, 544.0f / res.bg_title->h, WHITE);
    } else
        gfx_rect(-ox, -oy, fw, fh, RGBA(12, 8, 26, 255));
    gfx_rect_grad(-ox, -oy, fw, 200 + oy, RGBA(4, 0, 14, 150), RGBA(4, 0, 14, 0));
    gfx_rect_grad(-ox, 250, fw, SCREEN_H + oy - 250, RGBA(4, 0, 14, 0), RGBA(4, 0, 14, 230));
}

// (what a screen of the old look has behind it: the same, the sign on it)
void res_title_art(void)
{
    res_title_ground();
    res_title_sign(SCREEN_W * 0.285f - 235, SCREEN_H * 0.362f - 151.5f, 470, true);
}

// a hint for while something loads: a different one each time it's asked for a new one
static const char * const tips[] = {
#ifdef __vita__
    "Tilt the Vita up quickly to use Star Power. Select works too.",
    "Rub the rear touchpad to whammy a sustain and fill Star Power faster.",
#else
    "Tilt your guitar up quickly to use Star Power, or press its Star Power button.",
    "Whammy a sustain to fill Star Power faster.",
#endif
    "Pause a song and pick PRACTICE THIS PART to loop the section you're stuck on.",
    "Practice can speed up by itself each time you clear the section: Speed up, +5% a clear.",
    "Triangle on GET READY starts a battle. Star Power phrases become attacks.",
#ifdef __vita__
    "Select on GET READY starts a FACE-OFF: pass the Vita to a friend for the same song.",
#else
    "Select on GET READY starts a FACE-OFF: hand the guitar to a friend for the same song.",
#endif
    "Gold medal: a full combo. Silver: 95% of the notes. Bronze: four stars.",
    "R on the results screen shows your last ten plays of that chart.",
    "Calibrate from the main menu if the notes feel early or late.",
    "The Daily Song changes at midnight. Finish it every day to keep your streak.",
    "Check for newer charts from the song list's Select menu.",
    "Each leg of the Stage Dive ends on a boss battle.",
    "Pick a title for your player card from any achievement you've unlocked.",
    "Race your best: GHOST shows how far ahead of your best run you are.",
};
static int tip_at = -1;

const char * res_tip(bool next)
{
    int n = (int)(sizeof(tips) / sizeof(tips[0]));
    if (tip_at < 0)
        tip_at = (int)(plat_now_us() / 1000) % n;
    else if (next)
        tip_at = (tip_at + 1) % n;
    return tips[tip_at];
}

// the new menus' look for the title and the loading (the user: "the first menus before the main menu and loading screen
// need visual changes to match the selected style"): the stage out of focus behind, dimmed, the logo, and a frame along
// the foot - the menus' navy and hairline, their condensed capitals, a gold tick
static Tex * res_venue_preview_(const char * zone);
static bool new_look(void)
{
    return cfg.ui_style == 2;
}

static float words_y, words_z;          // where a loading screen's words go, and how big

// the menus' frame along the title's foot, and what to press
void res_title_foot(float pulse, const char * prompt)
{
    const float ox = gfx_over_x(), oy = gfx_over_y(), fw = SCREEN_W + 2 * ox;
    gfx_rect(-ox, 404, fw, 1, RGBA(52, 60, 78, 255));
    gfx_rect(-ox, 405, fw, SCREEN_H + oy - 405, RGBA(13, 16, 23, 246));
    if (prompt) {
        const Font * f = res.display ? res.display : res.ui;
        float w = f ? font_width(f, prompt, 34) : 0;
        int a = (int)(255 * pulse);
        gfx_rect(SCREEN_W / 2 - w / 2 - 22, 448, 3, 26, RGBA(255, 186, 64, a));
        gfx_rect(SCREEN_W / 2 + w / 2 + 19, 448, 3, 26, RGBA(255, 186, 64, a));
        if (f)
            font_draw(f, prompt, SCREEN_W / 2, 443, 34, RGBA(245, 247, 255, a), ALIGN_CENTER);
    }
}

// a loading screen's ground: the title's, nobody on it yet
void res_title_new(void)
{
    res_title_ground();
    const float oy = gfx_over_y(), fh = SCREEN_H + 2 * oy;
    words_y = 424, words_z = 1;
    if (fh > (SCREEN_W + 2 * gfx_over_x()) * 1.2f) {
        // (held upright: the sign as wide as the screen, the words well under it)
        res_title_sign(SCREEN_W / 2 - 400, -oy + fh * 0.30f, 800, false);
        words_y = -oy + fh * 0.72f, words_z = 1.8f;
        return;
    }
    res_title_sign(SCREEN_W / 2 - 245, 42, 490, false);
    res_title_foot(1, NULL);
}

void res_loading(float done, const char * text)
{
    const bool say = getenv("GHV_STEPS") != NULL;
    if (say) plat_log("step: loading %.2f", done);
    gfx_begin(0, 0, 0);
    if (say) plat_log("step: begun");
    gfx_2d();
    if (new_look()) {
        res_title_new();
        const Font * f = res.display ? res.display : res.ui;
        if (f)
            font_draw(f, text, SCREEN_W / 2, words_y, 26 * words_z, RGBA(245, 247, 255, 255), ALIGN_CENTER);
        // a thin track in the frame's hairline colour, the fill the menus' gold, its head glowing
        const float z = words_z, w = 360 * z, x = (SCREEN_W - w) / 2, y = words_y + 38 * z, k = done < 0 ? 0 : done > 1 ? 1 : done;
        gfx_rect(x, y, w, 4 * z, RGBA(40, 46, 60, 255));
        if (k > 0.01f) {
            gfx_rect_grad(x, y, w * k, 4 * z, RGBA(255, 206, 110, 255), RGBA(230, 150, 40, 255));
            if (res.game) {
                gfx_blend(BLEND_ADD);
                gfx_sprite(atlas_get(res.game, "glow"), x + w * k - 12 * z, y - 10 * z, 24 * z, 24 * z, RGBA(255, 200, 100, 130));
                gfx_blend(BLEND_ALPHA);
            }
        }
        if (res.ui)
            font_draw_fit(res.ui, res_tip(false), SCREEN_W / 2, words_y + 60 * z, 16 * z, SCREEN_W - 40, RGBA(206, 168, 112, 235), ALIGN_CENTER);
        if (say) plat_log("step: drawn");
        gfx_end();
        if (say) plat_log("step: ended");
        plat_present();
        if (say) plat_log("step: shown");
        return;
    }
    gfx_over(true, true);
    gfx_2d();
    res_title_art();
    gfx_rect_grad(0, 420, SCREEN_W, 90, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 210));
    if (res.title)
        font_draw_shadow(res.title, text, SCREEN_W / 2, 440, 34, RGBA(255, 220, 120, 255), ALIGN_CENTER);
    // the bar: a rounded dark track, the fill a gold gradient with a soft bright head
    float w = 320, x = (SCREEN_W - w) / 2, y = 485, k = done < 0 ? 0 : done > 1 ? 1 : done;
    gfx_round_rect(x - 2, y - 2, w + 4, 12, 6, RGBA(0, 0, 0, 230), RGBA(20, 18, 16, 230));
    if (k > 0.01f) {
        gfx_round_rect(x, y, w * k, 8, 4, RGBA(255, 222, 120, 255), RGBA(230, 150, 40, 255));
        gfx_rect(x + 4, y + 1, w * k - 8 > 0 ? w * k - 8 : 0, 2, RGBA(255, 255, 255, 70));
        if (res.game) {
            gfx_blend(BLEND_ADD);
            gfx_sprite(atlas_get(res.game, "glow"), x + w * k - 14, y - 10, 28, 28, RGBA(255, 210, 120, 120));
            gfx_blend(BLEND_ALPHA);
        }
    }
    if (res.ui)
        font_draw(res.ui, res_tip(false), SCREEN_W / 2, 504, 17, RGBA(220, 215, 205, 220), ALIGN_CENTER);
    gfx_end();
    plat_present();
}

static const char * sound_names[SND_COUNT] = {
    "miss", "overstrum_1", "overstrum_2", "overstrum_3", "overstrum_4", "sp_award", "sp_deploy", "sp_ready",
    "sp_release", "star", "star_gold", "sp_crowd", "crowd_good", "crowd_neutral", "crowd_bad", "cheer_1",
    "cheer_2", "cheer_3", "boo_1", "boo_2", "boo_3", "applause", "ui_move", "ui_select", "ui_back",
    "drum_kick_1", "drum_kick_2", "drum_kick_3", "drum_snare_1", "drum_snare_2", "drum_snare_3", "drum_hat_1",
    "drum_hat_2", "drum_hat_3", "drum_tom_hi_1", "drum_tom_hi_2", "drum_tom_mid_1", "drum_tom_mid_2", "drum_tom_lo_1",
    "drum_tom_lo_2", "drum_ride_1", "drum_ride_2", "drum_crash_1", "drum_crash_2",
};
static volatile bool sounds_ready;

// unpacking a minute of Vorbis takes the Vita seconds: it happens while the title is up
static int load_sounds(void * arg)
{
    (void)arg;
    int64_t t0 = plat_now_us();
    for (int i = 0; i < SND_COUNT; i++)
        if (!res.snd[i])
            res.snd[i] = load_sound(sound_names[i]);
    plat_log("loaded: sounds %d ms", (int)((plat_now_us() - t0) / 1000));
    __sync_synchronize();
    sounds_ready = true;
    return 0;
}

void res_wait_sounds(void)
{
    while (!sounds_ready)
        plat_sleep_us(2000);
}
// a file of a highways folder ("hw_<name>.png") offered in Options, once
static void highway_offer(const char * file, void * user)
{
    (void)user;
    size_t n = strlen(file);
    if (res.highway_count >= 48 || n <= 7 || strncmp(file, "hw_", 3) != 0 || strcmp(file + n - 4, ".png") != 0 || n - 7 >= 32)
        return;
    char nm[32];
    memcpy(nm, file + 3, n - 7);
    nm[n - 7] = 0;
    for (int k = 0; k < res.highway_count; k++)
        if (!strcmp(res.highway_names[k], nm))
            return;
    snprintf(res.highway_names[res.highway_count++], 32, "%s", nm);
}


void res_wt_fonts(void)
{
    static bool done;
    if (done)
        return;
    const char * dirs[2] = {plat_data_dir(), plat_asset_dir()};
    for (int i = 0; i < 2 && !done; i++) {
        char a[600], b[600];
        snprintf(b, sizeof(b), "%sdisc/ui/wt_text.fnt", dirs[i]);
#ifdef __EMSCRIPTEN__
        if (i == 1) {
            // the page's menu pack (an older page has none: no wait)
            static const char * const all[] = {"wt_text.fnt", "wt_text.png", "wt_body.fnt", "wt_body.png", "wt_fire.fnt", "wt_fire.png"};
            for (int k = 0; k < 6; k++) {
                snprintf(a, sizeof(a), "%sdisc/ui/%s", dirs[i], all[k]);
                plat_wait_asset(a);
            }
        }
#endif
        FILE * f = fopen(b, "rb");
        if (!f)
            continue;
        fclose(f);
        static const char * const names[3] = {"wt_text", "wt_body", "wt_fire"};
        Font * got[3] = {NULL, NULL, NULL};
        for (int k = 0; k < 3; k++) {
            snprintf(a, sizeof(a), "%sdisc/ui/%s.png", dirs[i], names[k]);
            snprintf(b, sizeof(b), "%sdisc/ui/%s.fnt", dirs[i], names[k]);
            got[k] = font_load(a, b);
        }
        // (the game's own kept where one didn't load)
        font_fallback(got[0], res.title);
        font_fallback(got[1], res.ui);
        font_fallback(got[2], res.title);
        if (got[0])
            res.title = got[0];
        if (got[1])
            res.ui = got[1];
        res.fire = got[2];
        done = got[0] != NULL;
        plat_log("res: World Tour's fonts %s", done ? "in use" : "didn't load");
    }
}

// World Tour's fonts are in the data folder where the disc was imported there, and in the package else
static bool wt_fonts_own(void)
{
    static int own = -1;
    if (own < 0) {
        char a[600];
        snprintf(a, sizeof(a), "%sdisc/ui/wt_text.fnt", plat_data_dir());
        FILE * f = fopen(a, "rb");
        if (f)
            fclose(f);
        own = f != NULL;
    }
    return own;
}

// what a song and its results need and no menu does: put up once the title's there, one a frame as they come (res_later), or at the latest as a song starts
static struct { const char * name; Tex ** to; } const later[] = {{"crowd_hands.png", &res.hands}, {"bg_stage.jpg", &res.bg_stage}, {"bg_results.jpg", &res.bg_results}};
static int later_n;                     // (how many are up)
static bool later_on;                   // (res_load's been)

// The pictures res_load and res_wt_fonts will ask for, in that order, begun on another core as early as there's an asset folder to have them from
void res_ahead(void)
{
    static const struct { const char * name; int flags; } all[] = {
        {"bg_title.jpg", 0},
        {"logo.png", TEX_MIPMAP}, {"font_title.png", TEX_MIPMAP}, {"font_ui.png", TEX_MIPMAP}, {"font_display.png", TEX_MIPMAP}, {"game.png", TEX_MIPMAP},
        {"hud.png", TEX_MIPMAP}, {"stage.png", TEX_MIPMAP}, {"bg_menu.jpg", 0},
    };
    char a[600];
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        for (int k = 0; k < 3 && i == 5; k++) {         // (its letters after the first ones: res_load)
            static const char * const names[3] = {"wt_text", "wt_body", "wt_fire"};
            snprintf(a, sizeof(a), "%sdisc/ui/%s.png", wt_fonts_own() ? plat_data_dir() : plat_asset_dir(), names[k]);
            gfx_ahead(a, TEX_MIPMAP);
        }
        snprintf(a, sizeof(a), "%s%s", plat_asset_dir(), all[i].name);
        gfx_ahead(a, all[i].flags);
    }
    for (size_t i = 0; i < sizeof(later) / sizeof(later[0]); i++) {
        snprintf(a, sizeof(a), "%s%s", plat_asset_dir(), later[i].name);
        gfx_ahead(a, 0);
    }
    gfx_ahead_go();
}

void res_later(bool all)
{
    static const char * const peds[6] = {"crowd_ped_01", "crowd_ped_02", "crowd_ped_03", "crowd_ped_04", "crowd_pedf_1", "crowd_pedf_2"};
    enum { PICS = sizeof(later) / sizeof(later[0]) };
    while (later_on && later_n < PICS + 6) {
        char path[600];
        if (later_n < PICS) {
            snprintf(path, sizeof(path), "%s%s", plat_asset_dir(), later[later_n].name);
            if (!all && gfx_ahead_look(path) == AHEAD_WAIT)
                return;
            *later[later_n].to = load_tex(later[later_n].name, 0);
        } else {
            snprintf(path, sizeof(path), "crowd/%s.png", peds[later_n - PICS]);
            res.crowd[later_n - PICS] = load_tex_p8(path);
        }
        later_n++;
        if (!all)
            return;
    }
}

void res_load(void)
{
    char a[512], b[512];
    const char * dir = plat_asset_dir();
    int64_t t0 = plat_now_us();
    // first what the loading screen shows: the title picture and the title font
    res.bg_title = load_tex("bg_title.jpg", 0);
    res.logo = load_tex("logo.png", TEX_MIPMAP);
    snprintf(a, sizeof(a), "%sfont_title.png", dir);
    snprintf(b, sizeof(b), "%sfont_title.fnt", dir);
    res.title = font_load(a, b);
    res_loading(0.08f, "LOADING");
    snprintf(a, sizeof(a), "%sfont_ui.png", dir);
    snprintf(b, sizeof(b), "%sfont_ui.fnt", dir);
    res.ui = font_load(a, b);
    // Stage Tour's style's display face: Bebas Neue (SIL OFL, tools/fonts), tall condensed capitals as its titles and
    // buttons have; the UI face where it isn't there
    snprintf(a, sizeof(a), "%sfont_display.png", dir);
    snprintf(b, sizeof(b), "%sfont_display.fnt", dir);
    res.display = font_load(a, b);
    if (!res.display)
        res.display = res.ui;
    // (World Tour's letters now, not after the rest: the loading screen's tip was in the stand-in's till then, another typeface for a second at every start)
    res_wt_fonts();
    res_loading(0.15f, "LOADING");
    snprintf(a, sizeof(a), "%sgame.png", dir);
    snprintf(b, sizeof(b), "%sgame.txt", dir);
    res.game = atlas_load(a, b, TEX_MIPMAP);
    res_loading(0.42f, "LOADING");
    snprintf(a, sizeof(a), "%shud.png", dir);
    snprintf(b, sizeof(b), "%shud.txt", dir);
    res.hud = atlas_load(a, b, TEX_MIPMAP);
    snprintf(a, sizeof(a), "%sstage.png", dir);
    snprintf(b, sizeof(b), "%sstage.txt", dir);
    res.stage = atlas_load(a, b, TEX_MIPMAP);
    // (a hand-held's or a browser's: a quarter of it, which is all its screen shows)
#if defined(__vita__) || defined(GHV_ES) || defined(__EMSCRIPTEN__)
    static const char fxn[] = "hwfx_s";
#else
    static const char fxn[] = "hwfx";
#endif
    snprintf(a, sizeof(a), "%s%s.png", dir, fxn);
    snprintf(b, sizeof(b), "%s%s.txt", dir, fxn);
    res.fx = atlas_load(a, b, TEX_MIPMAP | TEX_COMPRESS);
    res.fx_sp = atlas_blue(res.fx, a);
    if (!res.fx_sp)
        res.fx_sp = res.fx;
    res_loading(0.82f, "LOADING");
    res.bg_menu = load_tex("bg_menu.jpg", 0);
    later_on = true;
    res_loading(1, "LOADING");
    plat_log("loaded: pictures %d ms", (int)((plat_now_us() - t0) / 1000));
    // the menus' own sounds now, the rest on a thread
    for (int i = SND_UI_MOVE; i <= SND_UI_BACK; i++)
        res.snd[i] = load_sound(sound_names[i]);
    if (!plat_thread("sounds", load_sounds, NULL, 2))
        load_sounds(NULL);              // (waited for before a song: here and now, then)
    // the highways on offer: "own" (the guitarist's, as World Tour has it), assets/hw_<name>.png and the ones the
    // disc import made (data/disc/hw/hw_<who>.png)
    snprintf(res.highway_names[res.highway_count++], 32, "own");
    char hwd[2][512];
    snprintf(hwd[0], sizeof(hwd[0]), "%s", dir);
    snprintf(hwd[1], sizeof(hwd[1]), "%sdisc/hw/", plat_data_dir());
    for (int w = 0; w < 3; w++) {
        if (w == 2) {
            // the shipped bake's (assets/disc/hw: a folder on a PC, read out of disc_bake.bin on a Vita)
            char ad[512];
            snprintf(ad, sizeof(ad), "%sdisc/hw/", plat_asset_dir());
            DIR * d = opendir(ad);
            if (d) {
                struct dirent * e;
                while ((e = readdir(d)))
                    highway_offer(e->d_name, NULL);
                closedir(d);
            } else
                bakefs_list("hw/", highway_offer, NULL);
            continue;
        }
        DIR * d = opendir(hwd[w]);
        if (!d)
            continue;
        struct dirent * e;
        while ((e = readdir(d)))
            highway_offer(e->d_name, NULL);
        closedir(d);
    }
#ifdef __EMSCRIPTEN__
    {
        // (the page's come down when they're chosen, so the folder hasn't got them: their names, tools/web/site_sync.py)
        char lp[512], ln[80];
        snprintf(lp, sizeof(lp), "%shw_list.txt", dir);
        FILE * lf = fopen(lp, "r");
        while (lf && fgets(ln, sizeof(ln), lf)) {
            ln[strcspn(ln, "\r\n")] = 0;
            highway_offer(ln, NULL);
        }
        if (lf)
            fclose(lf);
    }
#endif
    qsort(res.highway_names + 1, res.highway_count - 1, sizeof(res.highway_names[0]), by_string);
    // the venues on offer: "<zone>|<title>|<where the band stands>" lines
    char path[512];
    snprintf(path, sizeof(path), "%svenues/venues.txt", dir);
    FILE * f = fopen(path, "r");
    char line[640];
    while (f && fgets(line, sizeof(line), f) && res.venue_count < 48) {
        char * bar = strchr(line, '|');
        if (!bar || bar - line >= 16)
            continue;
        *bar = 0;
        char * title = bar + 1, * end = strchr(title, '|');
        if (end) {
            *end = 0;
            static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
            for (int r = 0; r < 4; r++) {
                char * m = strstr(end + 1, roles[r]);
                float * v = res.venue_marks[res.venue_count][r];
                if (m)
                    sscanf(m + strlen(roles[r]), "%f %f %f", &v[0], &v[1], &v[2]);
            }
        }
        // "|<marks>" again for each of the camera's other shots
        int shots = 1;
        for (char * seg = end ? strchr(end + 1, '|') : NULL; seg && shots < VENUE_SHOTS; seg = strchr(seg + 1, '|')) {
            static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
            char * next = strchr(seg + 1, '|');
            if (next)
                *next = 0;
            bool any = false;
            for (int r = 0; r < 4; r++) {
                char * m = strstr(seg + 1, roles[r]);
                float * v = res.venue_shot_marks[res.venue_count][shots - 1][r];
                memcpy(v, res.venue_marks[res.venue_count][r], sizeof(float) * 3);
                if (m && sscanf(m + strlen(roles[r]), "%f %f %f", &v[0], &v[1], &v[2]) == 3)
                    any = true;
            }
            if (next)
                *next = '|';
            if (!any)
                break;
            shots++;
        }
        res.venue_shots[res.venue_count] = shots;
        snprintf(res.venue_zones[res.venue_count], 16, "%s", line);
        snprintf(res.venue_titles[res.venue_count], 32, "%s", title);
        res.venue_count++;
    }
    if (f)
        fclose(f);
    // World Tour's venues the list hasn't (no picture was ever made of them) but the disc's model is there for: on
    // offer by the disc's own title (venuelist.qb's text), the band standing where the Keep's picture has them
    static const char * const wt_only[][2] = {{"tool", "Tool"}};
    const char * vd = disc_venue_dir();
    for (size_t k = 0; vd && k < sizeof(wt_only) / sizeof(wt_only[0]) && res.venue_count < 48; k++) {
        bool listed = false;
        int like = 0;
        for (int i = 0; i < res.venue_count; i++) {
            listed |= strcmp(res.venue_zones[i], wt_only[k][0]) == 0;
            if (strcmp(res.venue_zones[i], "castle") == 0)
                like = i;
        }
        char have[600];
        snprintf(have, sizeof(have), "%s%s.v3d", vd, wt_only[k][0]);
        FILE * m = listed ? NULL : fopen(have, "rb");
        if (!m)
            continue;
        fclose(m);
        int n = res.venue_count++;
        snprintf(res.venue_zones[n], 16, "%s", wt_only[k][0]);
        snprintf(res.venue_titles[n], 32, "%s", wt_only[k][1]);
        res.venue_shots[n] = 1;
        if (n != like && res.venue_count > 1)
            memcpy(res.venue_marks[n], res.venue_marks[like], sizeof(res.venue_marks[n]));
        else {
            static const float def[4][3] = {{480, 191, 80.8f}, {480, 411, 122}, {880, 380, 114.4f}, {80, 380, 114.4f}};
            memcpy(res.venue_marks[n], def, sizeof(def));
        }
    }
    res_band_list();
}

// the band on offer (assets/band/band.txt, World Tour's own rockers from the player's disc in the roles they play),
// again after an import
void res_band_list(void)
{
    const char * dir = plat_asset_dir();
    char path[512], line[640];
    FILE * f;
    res.band_count = 0;
    memset(res.band_disc, 0, sizeof(res.band_disc));
    memset(res.band_has_rise, 0, sizeof(res.band_has_rise));
    snprintf(path, sizeof(path), "%sband/band.txt", dir);
    f = fopen(path, "r");
    while (f && fgets(line, sizeof(line), f) && res.band_count < BAND_MAX) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0])
            snprintf(res.band_names[res.band_count++], BAND_NAME, "%s", line);
    }
    if (f)
        fclose(f);
    res.drawn_count = res.band_count < 24 ? res.band_count : 24;
    memcpy(res.drawn_names, res.band_names, sizeof(res.drawn_names[0]) * (size_t)res.drawn_count);
    // World Tour's own rockers from the player's disc take the roles they play: the game's own for those go
    const char * bd = disc_band_dir();
    if (bd) {
        static char disc[BAND_MAX][BAND_NAME];
        int nd = 0;
        snprintf(path, sizeof(path), "%sband.txt", bd);
        f = fopen(path, "r");
        while (f && fgets(line, sizeof(line), f) && nd < BAND_MAX) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] && strlen(line) < BAND_NAME)
                snprintf(disc[nd++], BAND_NAME, "%s", line);
        }
        if (f)
            fclose(f);
        static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
        for (int r = 0; r < 4; r++) {
            size_t len = strlen(roles[r]);
            bool has = false;
            for (int i = 0; i < nd; i++)
                has = has || !strncmp(disc[i], roles[r], len);
            for (int i = 0; has && i < res.band_count;)
                if (!strncmp(res.band_names[i], roles[r], len)) {
                    memmove(res.band_names[i], res.band_names[i + 1], (size_t)(res.band_count - i - 1) * sizeof(res.band_names[0]));
                    res.band_count--;
                } else
                    i++;
        }
        for (int i = 0; i < nd && res.band_count < BAND_MAX; i++) {
            res.band_disc[res.band_count] = true;
            snprintf(res.band_names[res.band_count++], BAND_NAME, "%s", disc[i]);
        }
    }
    snprintf(path, sizeof(path), "%sband/rise.txt", dir);
    f = fopen(path, "r");
    static char rn[64][32];
    static float rv[64][16];
    int nro = 0;
    while (f && fgets(line, sizeof(line), f) && nro < 64) {
        char nm[32];
        float v[16];
        if (sscanf(line, "%31s %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", nm, &v[0], &v[1], &v[2], &v[3], &v[4],
                   &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13], &v[14], &v[15]) != 17)
            continue;
        snprintf(rn[nro], sizeof(rn[nro]), "%s", nm);
        memcpy(rv[nro], v, sizeof(v));
        nro++;
    }
    if (f)
        fclose(f);
    // the rows came with the built-in sheets, whose names the disc's own rockers replace: World Tour's guitarist
    // takes its role's row ("guitarist"), so it leaps on Star Power as the built-in one does (it never did - the
    // user: "on 888 all animations all shit still the same"); a row of one model's own ("guitarist_2") fits it only
    for (int i = 0; i < res.band_count; i++)
        for (int j = 0; j < nro && !res.band_has_rise[i]; j++) {
            size_t ln = strlen(rn[j]);
            bool hit = !strncmp(res.band_names[i], rn[j], ln) && (strchr(rn[j], '_') ? !strcmp(res.band_names[i], rn[j]) : true);
            if (hit) {
                memcpy(res.band_rise[i], rv[j], sizeof(rv[j]));
                res.band_has_rise[i] = true;
            }
        }
}

// a highway's picture; one under 64 px isn't one (the disc's import took a 32 x 32 white square for Axel's: his highway
// came out a white sheet)
static Tex * hw_load(const char * path, int flags)
{
    Tex * t = tex_load(path, flags);
    if (t && (t->w < 64 || t->h < 64)) {
        tex_free(t);
        t = NULL;
    }
    return t;
}

static char highway_up[32], venue_up[48];       // (which of them are up)

Tex * res_highway(const char * name)
{
    static Tex * tex;
    char * const loaded = highway_up;
    if (tex && strcmp(loaded, name) == 0)
        return tex;
    tex_free(tex);
    char path[96], full[600];
    snprintf(full, sizeof(full), "%sdisc/hw/hw_%s.png", plat_data_dir(), name);
    tex = hw_load(full, TEX_MIPMAP | TEX_REPEAT);        // the disc's own first (a player's import, then the shipped bake's)
    if (!tex) {
        snprintf(full, sizeof(full), "%sdisc/hw/hw_%s.png", plat_asset_dir(), name);
        tex = hw_load(full, TEX_MIPMAP | TEX_REPEAT);
    }
    snprintf(path, sizeof(path), "hw_%s.png", name);
    if (!tex)
        tex = load_tex(path, TEX_MIPMAP | TEX_REPEAT);
    if (!tex && strcmp(name, "classic") != 0) {
        // World Tour's own classic highway, then the game's
        snprintf(full, sizeof(full), "%sdisc/hw/hw_classic.png", plat_data_dir());
        tex = hw_load(full, TEX_MIPMAP | TEX_REPEAT);
        if (!tex) {
            snprintf(full, sizeof(full), "%sdisc/hw/hw_classic.png", plat_asset_dir());
            tex = hw_load(full, TEX_MIPMAP | TEX_REPEAT);
        }
        if (!tex)
            tex = load_tex("hw_classic.png", TEX_MIPMAP | TEX_REPEAT);
    }
    snprintf(loaded, sizeof(highway_up), "%s", name);
    return tex;
}

// the Options' preview of a highway: its own copy, so the one a paused song is drawing is never freed under it
Tex * res_highway_preview(const char * name)
{
    static Tex * tex;
    static char loaded[32];
    if (tex && strcmp(loaded, name) == 0)
        return tex;
#ifdef __EMSCRIPTEN__
    if (strcmp(name, "own")) {
        char w[600];
        snprintf(w, sizeof(w), "%sdisc/hw/hw_%s.png", plat_asset_dir(), name);
        if (!plat_asset_here(w))
            return NULL;
        snprintf(w, sizeof(w), "%shw_%s.png", plat_asset_dir(), name);
        if (!plat_asset_here(w))
            return NULL;
    }
#endif
    tex_free(tex);
    snprintf(loaded, sizeof(loaded), "%s", name);
    if (!strcmp(name, "own")) {
        // the guitarist picked in Options (guitarist_casey: casey's), else Judy's
        const char * p = cfg.band_pick[2], * us = strchr(p, '_');
        name = p[0] && us ? us + 1 : "judy";
    }
    char path[96], full[600];
    snprintf(full, sizeof(full), "%sdisc/hw/hw_%s.png", plat_data_dir(), name);
    tex = hw_load(full, TEX_MIPMAP);
    if (!tex) {
        snprintf(full, sizeof(full), "%sdisc/hw/hw_%s.png", plat_asset_dir(), name);
        tex = hw_load(full, TEX_MIPMAP);
    }
    snprintf(path, sizeof(path), "hw_%s.png", name);
    if (!tex)
        tex = load_tex(path, TEX_MIPMAP);
    if (!tex)
        tex = load_tex("hw_classic.png", TEX_MIPMAP);
    return tex;
}

// the Options' look at a venue: its own copy, apart from the one a paused song is drawing
static Tex * res_venue_preview_(const char * zone)
{
    return res_venue_preview(zone);
}

Tex * res_venue_preview(const char * zone)
{
    // four kept, the least lately asked for going (the menus' back, GET READY's stage, the song's venue: each was
    // the one slot's in turn). Its name had 16 bytes - "recordstore_blur" and its end never fitted, so it never
    // matched: the JPEG was read off the card and decoded again every frame of every menu (on a Vita, the menus'
    // crawl - the user: "the menus on the vita take long to load")
    enum { SLOTS = 4 };
    static Tex * tex[SLOTS];
    static char name[SLOTS][48];
    static uint32_t used[SLOTS], clock_;
    clock_++;
    // (one that isn't there - Tool's never was - is as good as known: it was looked for on the card again every frame of every menu, twice)
    for (int i = 0; i < SLOTS; i++)
        if (name[i][0] && !strcmp(name[i], zone)) {
            used[i] = clock_;
            return tex[i];
        }
    int v = 0;
    for (int i = 1; i < SLOTS; i++)
        if (used[i] < used[v])
            v = i;
    char path[96];
    snprintf(path, sizeof(path), "venues/%s.jpg", zone);
#ifdef __EMSCRIPTEN__
    {
        char w[600];
        snprintf(w, sizeof(w), "%s%s", plat_asset_dir(), path);
        if (!plat_asset_here(w))
            return NULL;
    }
#endif
    tex_free(tex[v]);
    tex[v] = load_tex(path, 0);
    snprintf(name[v], sizeof(name[v]), "%s", zone);
    used[v] = clock_;
    return tex[v];
}

// the venue out of focus (tools/venue_blur.py), behind a close shot of the 3D band; NULL: none
Tex * res_venue_blur(const char * zone)
{
    static Tex * tex;
    static char loaded[48];
    if (!zone) {
        tex_free(tex);
        tex = NULL;
        loaded[0] = 0;
        return NULL;
    }
    if (strcmp(loaded, zone) == 0)
        return tex;                     // (or none: looked for once)
    tex_free(tex);
    char path[96];
    snprintf(path, sizeof(path), "venues/%s_blur.jpg", zone);
    tex = load_tex(path, 0);
    snprintf(loaded, sizeof(loaded), "%s", zone);
    return tex;
}

bool res_venue(const char * zone, Tex ** stage, Tex ** lights)
{
    static Tex * base, * glow;
    char * const loaded = venue_up;
    if (!zone || !base || strcmp(loaded, zone) != 0) {
        tex_free(base);
        tex_free(glow);
        base = glow = NULL;
        loaded[0] = 0;
        if (!zone) {                    // (let go)
            *stage = *lights = NULL;
            return false;
        }
        char path[64];
        snprintf(path, sizeof(path), "venues/%s.jpg", zone);
        base = load_tex(path, 0);
        if (!base && disc_venue_dir()) {
            // a World Tour venue only the disc's model shows (no picture was made of it): the night behind it
            char have[600];
            snprintf(have, sizeof(have), "%s%s.v3d", disc_venue_dir(), zone);
            if (bakefs_there(have)) {
                static const uint8_t night[4] = {8, 6, 14, 255};
                base = tex_rgba(night, 1, 1, 0);
            }
        }
        snprintf(path, sizeof(path), "venues/%s_glow.jpg", zone);
        glow = base ? load_tex(path, 0) : NULL;
        if (base)
            snprintf(loaded, sizeof(venue_up), "%s", zone);
    }
    *stage = base;
    *lights = glow;
    return base != NULL;
}

// The pictures a song's loading will ask for on its own core, begun on another: the venue's (NULL: they're up), its crowd's, the highway's. over: it's loaded, and any of
// them nobody asked for goes
static char song_pics[4][600];

void res_song_ahead(const char * zone, const char * highway)
{
    int n = 0;
    memset(song_pics, 0, sizeof(song_pics));
    if (zone && strcmp(venue_up, zone)) {
        snprintf(song_pics[n], sizeof(song_pics[0]), "%svenues/%s.jpg", plat_asset_dir(), zone);
        gfx_ahead(song_pics[n++], 0);
        snprintf(song_pics[n], sizeof(song_pics[0]), "%svenues/%s_glow.jpg", plat_asset_dir(), zone);
        gfx_ahead(song_pics[n++], 0);
    }
    if (highway && strcmp(highway_up, highway)) {
        // (whichever res_highway will find first)
        const char * const dirs[3][2] = {{plat_data_dir(), "disc/hw/hw_"}, {plat_asset_dir(), "disc/hw/hw_"}, {plat_asset_dir(), "hw_"}};
        for (int k = 0; k < 6; k++) {
            snprintf(song_pics[n], sizeof(song_pics[0]), "%s%s%s.png", dirs[k % 3][0], dirs[k % 3][1], k < 3 ? highway : "classic");
            if (bakefs_there(song_pics[n])) {
                gfx_ahead(song_pics[n++], TEX_MIPMAP | TEX_REPEAT);
                break;
            }
            song_pics[n][0] = 0;
        }
    }
    if (zone && disc_venue_dir()) {
        snprintf(song_pics[n], sizeof(song_pics[0]), "%s%s_crowd.png", disc_venue_dir(), zone);
#if defined(__vita__) || defined(__EMSCRIPTEN__)
        gfx_ahead(song_pics[n++], 0);
#else
        gfx_ahead(song_pics[n++], TEX_MIPMAP);
#endif
    }
    gfx_ahead_go();
}

void res_song_ahead_over(void)
{
    for (int i = 0; i < 4; i++)
        if (song_pics[i][0])
            gfx_ahead_drop(song_pics[i]);
    memset(song_pics, 0, sizeof(song_pics));
}

// the other shots load with the song (a venue's whole set, about 7.5 MB more): never mid-song
bool res_venue_shot(const char * zone, int shot, Tex ** stage, Tex ** lights)
{
    static Tex * base[VENUE_SHOTS], * glow[VENUE_SHOTS];
    static char loaded[VENUE_SHOTS][48];
    *stage = *lights = NULL;
    if (shot < 1 || shot >= VENUE_SHOTS)
        return false;
    if (!zone) {
        // let them all go (the songs are over)
        for (int i = 1; i < VENUE_SHOTS; i++) {
            tex_free(base[i]);
            tex_free(glow[i]);
            base[i] = glow[i] = NULL;
            loaded[i][0] = 0;
        }
        return false;
    }
    if (!base[shot] || strcmp(loaded[shot], zone) != 0) {
        tex_free(base[shot]);
        tex_free(glow[shot]);
        base[shot] = glow[shot] = NULL;
        loaded[shot][0] = 0;
        char path[64];
        snprintf(path, sizeof(path), "venues/%s_s%d.jpg", zone, shot);
        base[shot] = load_tex(path, 0);
        snprintf(path, sizeof(path), "venues/%s_s%d_glow.jpg", zone, shot);
        glow[shot] = base[shot] ? load_tex(path, 0) : NULL;
        if (base[shot])
            snprintf(loaded[shot], sizeof(loaded[shot]), "%s", zone);
    }
    *stage = base[shot];
    *lights = glow[shot];
    return base[shot] != NULL;
}

int res_venue_shot_count(const char * zone)
{
    for (int i = 0; i < res.venue_count; i++)
        if (strcmp(res.venue_zones[i], zone) == 0)
            return res.venue_shots[i];
    return 1;
}

const float (*res_venue_shot_marks(const char * zone, int shot))[3]
{
    for (int i = 0; i < res.venue_count; i++)
        if (strcmp(res.venue_zones[i], zone) == 0)
            return shot <= 0 ? (const float (*)[3])res.venue_marks[i]
                   : shot < res.venue_shots[i] ? (const float (*)[3])res.venue_shot_marks[i][shot - 1] : NULL;
    return NULL;
}

const float (*res_venue_marks(const char * zone))[3]
{
    for (int i = 0; i < res.venue_count; i++)
        if (strcmp(res.venue_zones[i], zone) == 0)
            return (const float (*)[3])res.venue_marks[i];
    return NULL;
}

static Tex * sheet[4], * alt_sheet[4];
static char loaded[4][BAND_NAME];

// about 17 MB of pictures, wanted only during a song
void res_band_free(void)
{
    for (int r = 0; r < 4; r++) {
        tex_free(sheet[r]);
        tex_free(alt_sheet[r]);
        sheet[r] = alt_sheet[r] = NULL;
        loaded[r][0] = 0;
    }
}

// a rocker's name as World Tour has it ("guitarist_ted": Ted Nugent); NULL for the game's own
const char * res_band_title(const char * name)
{
    static const char * const t[][2] = {
        {"axel", "Axel Steel"}, {"casey", "Casey Lynch"}, {"izzy", "Izzy Sparks"}, {"judy", "Judy Nails"},
        {"jonny", "Johnny Napalm"}, {"lars", "Lars Umlaut"}, {"midori", "Midori"}, {"clive", "Clive Winston"},
        {"pandora", "Pandora"}, {"eddie", "Eddie Knox"}, {"matty", "Matty Cannz"}, {"riki", "Riki Lee"},
        {"marcus", "Marcus Fretshreder"}, {"shirley", "Shirley Crowley"}, {"nick", "Nick"}, {"aaron", "Aaron Steele"},
        {"rina", "Rina"}, {"winner", "Johnny Viper Thorne"}, {"jimi", "Jimi Hendrix"}, {"hayley", "Hayley Williams"},
        {"ted", "Ted Nugent"}, {"skeleton", "Skeleton"}, {"travis", "Travis Barker"}, {"sting", "Sting"},
        {"zakk", "Zakk Wylde"}, {"ozzy", "Ozzy Osbourne"}, {"billy", "Billy Corgan"}, {"rockbot", "Rockubot"},
    };
    const char * u = name ? strchr(name, '_') : NULL;
    for (size_t i = 0; u && i < sizeof(t) / sizeof(t[0]); i++)
        if (strcmp(u + 1, t[i][0]) == 0)
            return t[i][1];
    return NULL;
}

// a member's picture for the options (assets/band/thumb/<name>.png), the last few kept
Tex * res_band_thumb(const char * name)
{
    static Tex * cache[4];
    static char names[4][BAND_NAME];
    static int next;
    for (int i = 0; i < 4; i++)
        if (cache[i] && strcmp(names[i], name) == 0)
            return cache[i];
    // (one that isn't there is looked for once: the Rockers screen asked for seven a frame, three files each, off the Vita's card)
    static uint32_t missing[256];
    static int nmissing;
    uint32_t h = 2166136261u;
    for (const char * c = name; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < nmissing; i++)
        if (missing[i] == h)
            return NULL;
    char path[64];
    snprintf(path, sizeof(path), "band/thumb/%s.png", name);
#ifdef __EMSCRIPTEN__
    {
        char w[600];
        snprintf(w, sizeof(w), "%s%s", plat_asset_dir(), path);
        if (!plat_asset_here(w))
            return NULL;
    }
#endif
    Tex * t = load_tex(path, 0);
    if (!t) {
        if (nmissing < 256)
            missing[nmissing++] = h;
        return NULL;
    }
    tex_free(cache[next]);
    cache[next] = t;
    snprintf(names[next], sizeof(names[next]), "%s", name);
    next = (next + 1) % 4;
    return t;
}

// a member's 3D model (assets/band3d), one per role kept - two sets: the song's band and the menus' rockers. (One set
// shared: GET READY's rocker took the role's slot while the song's band still held the model it freed, and the song
// crashed drawing it - band3d_anchor, the user's crash)
static Band3D * band3d_cached(Band3D * model[4], char names[4][BAND_NAME], int hues[4], int role, const char * name, int hue)
{
    if (role < 0 || role > 3)
        return NULL;
    if (!name) {
        band3d_free(model[role]);
        model[role] = NULL;
        names[role][0] = 0;
        return NULL;
    }
    if (strcmp(names[role], name) != 0 || hues[role] != hue) {
        band3d_free(model[role]);
        // "custom": the role's own rocker (Create-a-Rocker), as the settings have it now (hue: its rocker_hash)
        if (!strcmp(name, "custom"))
            model[role] = cfg.rocker_moves[role][0] ? band3d_load_look(cfg.rocker_moves[role], cfg.rocker_part[role], cfg.rocker_col[role])
                                                    : NULL;
        else
            model[role] = band3d_load(name, hue);
#ifndef __vita__
        if (getenv("GHV_B3DLOG"))
            fprintf(stderr, "b3dload role %d %s hue %d (was %s %d)\n", role, name, hue, names[role], hues[role]);
#endif
        snprintf(names[role], sizeof(names[role]), "%s", name);
        hues[role] = hue;
    }
    return model[role];
}

static struct {
    Band3D * model[4];
    char names[4][BAND_NAME];
    int hues[4];
} on_stage, in_menu;

Band3D * res_band3d(int role, const char * name, int hue)
{
    return band3d_cached(on_stage.model, on_stage.names, on_stage.hues, role, name, hue);
}

// (still there from the last song: nothing to load)
bool res_band3d_there(int role, const char * name, int hue)
{
    return on_stage.model[role] && !strcmp(on_stage.names[role], name) && on_stage.hues[role] == hue;
}

static bool lends;

void res_band_lend(bool on)
{
    lends = on;
}

Band3D * res_menu_band3d(int role, const char * name, int hue)
{
    const bool loads = role >= 0 && role < 4 && name && (strcmp(in_menu.names[role], name) || in_menu.hues[role] != hue);
    if (loads) {
        char key[64];
        snprintf(key, sizeof(key), "r_%.50s", name);
        bakefs_ahead_note(key, false);
    }
    if (loads && lends && strcmp(name, "custom") && on_stage.model[role] && res_band3d_there(role, name, hue)) {
        // (they're on the stage, and no song's being played: the same one, not another copy of them)
        band3d_cached(in_menu.model, in_menu.names, in_menu.hues, role, NULL, 0);
        return on_stage.model[role];
    }
    Band3D * m = band3d_cached(in_menu.model, in_menu.names, in_menu.hues, role, name, hue);
    if (loads)
        bakefs_ahead_note(NULL, false);
    return m;
}

// The rocker standing in the menus, just as the song wants them (take: they go on stage, and the menus' place is empty). They were loaded twice, one after the other
bool res_band3d_waits(int role, const char * name, int hue, bool take)
{
    Band3D * m = in_menu.model[role];
    if (!m || strcmp(in_menu.names[role], name) || in_menu.hues[role] != hue || !strcmp(name, "custom"))
        return false;
    if (take) {
        band3d_fresh(m);
        band3d_free(on_stage.model[role]);
        on_stage.model[role] = m, on_stage.hues[role] = hue;
        snprintf(on_stage.names[role], sizeof(on_stage.names[role]), "%s", name);
        in_menu.model[role] = NULL, in_menu.names[role][0] = 0;
    }
    return true;
}

Tex * res_band_alt(int role)
{
    return role >= 0 && role < 4 ? alt_sheet[role] : NULL;
}

Tex * res_band_sheet(int role, const char * name)
{
    if (!name) {
        // none wanted (the 3D model's there): what was loaded goes
        tex_free(sheet[role]);
        tex_free(alt_sheet[role]);
        sheet[role] = alt_sheet[role] = NULL;
        loaded[role][0] = 0;
        return NULL;
    }
    if (!sheet[role] || strcmp(loaded[role], name) != 0) {
        tex_free(sheet[role]);
        char path[64];
        snprintf(path, sizeof(path), "band/%s.png", name);
        sheet[role] = load_tex_p8(path);
        // its wilder loop for the big sections, when there is one (tools/band.py --alt)
        tex_free(alt_sheet[role]);
        snprintf(path, sizeof(path), "band/alt/%s.png", name);
        char full[512];
        snprintf(full, sizeof(full), "%s%s", plat_asset_dir(), path);
        FILE * f = fopen(full, "rb");
        alt_sheet[role] = f ? load_tex_p8(path) : NULL;
        if (f)
            fclose(f);
        snprintf(loaded[role], sizeof(loaded[role]), "%s", name);
    }
    return sheet[role];
}

const char * res_venue_title(const char * zone)
{
    // World Tour's own names for its venues (the venue list had working names for some: "Scifi", "Studio 2")
    static const char * const wt[][2] = {{"scifi", "Tesla's Coil"}, {"studio", "Recording Studio"},
                                         {"studio2", "Recording Studio"}, {"metalfest", "Ozzfest"}, {"tool", "Tool"},
                                         {"ballpark", "AT&T Park"}, {"newyork", "Times Square"}};
    for (size_t i = 0; i < sizeof(wt) / sizeof(wt[0]); i++)
        if (!strcmp(zone, wt[i][0]))
            return wt[i][1];
    for (int i = 0; i < res.venue_count; i++)
        if (strcmp(res.venue_zones[i], zone) == 0)
            return res.venue_titles[i];
    return zone;
}

// The list has the names of other games' stages too, from when a venue was a picture: with World Tour's there as models those are played somewhere else
bool res_venue_there(const char * zone)
{
    static int8_t there[48];            // (0 not looked)
    static int any;
    const char * vd = disc_venue_dir();
    if (!vd)
        return true;
    if (!any) {
        any = -1;
        for (int i = 0; i < res.venue_count && i < 48; i++) {
            char have[600];
            snprintf(have, sizeof(have), "%s%s.v3d", vd, res.venue_zones[i]);
            there[i] = bakefs_size(have) > 0 ? 1 : -1;
            any = there[i] > 0 ? 1 : any;
        }
    }
    for (int i = 0; i < res.venue_count && i < 48 && any > 0; i++)
        if (!strcmp(res.venue_zones[i], zone))
            return there[i] > 0;
    return any < 0;
}

void ui_sound(int which)
{
    sound_play(res.snd[which], 0.6f, false);
}

void draw_background(Tex * t, uint32_t color)
{
    if (!t) {
        gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(10, 10, 14, 255));
        return;
    }
    Sprite s = sprite_whole(t);
    gfx_sprite_uv(&s, 0, 0, SCREEN_W, SCREEN_H, 0, 0, 960.0f / t->w, 544.0f / t->h, color);
}
