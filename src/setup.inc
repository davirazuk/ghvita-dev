// The first start's questions (main.c): the language, what's played on (and a try of it), how it looks, how hard, how much of the show, sound and picture in time, and a first song. One a page, each
// answered with one press, the best guess chosen already; back goes back. Again from Options > General. A game from before them is asked its language once, where the device's isn't English

enum { SU_LANG, SU_PLAY, SU_TRY, SU_LOOK, SU_HARD, SU_SHOW, SU_SYNC, SU_DONE, SU_PAGES };
enum { SU_ROWS = 6 };
typedef struct { char name[64], say[200]; int val; } SetupRow;

static int su_page, su_after = S_MAIN;
static bool su_one;                     // only the language
static bool su_guitar;                  // a guitar's what they play: its buttons to be told next
static double su_t;
#define SU_TAP 20                       // (the try's own buttons on a touch screen: these bits of pressed, a fret each)
static struct {
    unsigned was, done;                 // the frets down last time; those that have been played
    bool strum_was;
    double hit[5], end;                 // when each was last played; when the last of them was (0: not yet)
} su_try;
static int su_song = -1;                // the song the last page offers

// the page's frets being tried: keys, a controller and a guitar are read as they are in a song
static bool setup_trying(void)
{
    return screen == S_SETUP && su_page == SU_TRY;
}

static void setup_begin(bool one)
{
    su_page = SU_LANG, su_one = one, su_guitar = false, su_after = S_MAIN;
    go(S_SETUP);
    su_t = now_s;
}

static bool su_has(int page)
{
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    if (page == SU_SHOW)
        return false;                   // (they see to it themselves)
#endif
    if (page == SU_TRY && su_one)
        return false;
    return !su_one || page == SU_LANG;
}

static const char * su_title(int page)
{
    static const char * const t[SU_PAGES] = {"YOUR LANGUAGE", "WHAT DO YOU PLAY ON?", "TRY IT", "HOW SHOULD IT LOOK?", "HOW GOOD ARE YOU?", "HOW MUCH OF THE SHOW?", "SOUND AND PICTURE IN TIME", "YOU'RE READY TO ROCK"};
    return t[page];
}

// a song to start with: of a length people know, with a guitar, the easiest there is of them, and at the difficulty they've just said (half of what players make is Expert alone: somebody who'd chosen Easy
// was offered one). Each looked into is a file read: a dozen of them at most
static int su_first_song(void)
{
    enum { TRIES = 12 };
    int tried[TRIES], n = 0, first = -1;
    while (n < TRIES) {
        int best = -1, bw = 1 << 30;
        for (int i = 0; i < songs_count(); i++) {
            const Song * g = songs_get(i);
            if (!g || !(g->parts & 1 << PART_GUITAR) || g->length_ms < 90000 || g->length_ms > 330000)
                continue;
            bool was = false;
            for (int k = 0; k < n; k++)
                was |= tried[k] == i;
            const int hard = g->diff[PART_GUITAR] < 0 ? 3 : g->diff[PART_GUITAR], w = hard * 4000 + (g->length_ms > 240000 ? 2500 : 0) - (g->plays > 0 ? 3000 : 0) + (int)((uint8_t)g->name[0] * 131u % 997);
            if (!was && w < bw)
                bw = w, best = i;
        }
        if (best < 0)
            break;
        first = first < 0 ? best : first;
        read_diffs(songs_get(best));
        if (sel_diffs[PART_GUITAR] >> (cfg.last_diff < 0 || cfg.last_diff > 3 ? 1 : cfg.last_diff) & 1)
            return best;
        tried[n++] = best;
    }
    return first;
}

static int su_add(SetupRow * r, int n, int val, const char * name, const char * say)
{
    if (n < SU_ROWS) {
        snprintf(r[n].name, sizeof(r[n].name), "%s", name);
        snprintf(r[n].say, sizeof(r[n].say), "%s", say);
        r[n].val = val;
        n++;
    }
    return n;
}

// a page's answers; at: the one that's so now
static int su_rows(int page, SetupRow * r, int * at)
{
    int n = 0;
    *at = 0;
    switch (page) {
    case SU_LANG:
        for (int i = 0; i < LANG_COUNT; i++)
            n = su_add(r, n, i, lang_name(i), "");
        *at = lang_now();
        break;
    case SU_PLAY:
        if (touch_only) {
            n = su_add(r, n, 0, "The screen, two hands", "Green and red under your left hand, yellow, blue and orange under your right.");
            n = su_add(r, n, 1, "The screen, one hand", "The five frets side by side.");
            n = su_add(r, n, 2, "A controller", "Its buttons are the frets: a press plays the note.");
            n = su_add(r, n, 3, "A guitar", "Hold the frets and strum. You'll press each of its buttons once.");
            *at = guitar_plugged() ? 3 : plat_ctrl_count() ? 2 : cfg.touch_frets == 1 ? 0 : 1;
        } else {
            const char * first = game_pc_keys ? "The keyboard" : "The buttons";
            n = su_add(r, n, 0, first, "Press a fret as its note arrives, and it plays.");
            n = su_add(r, n, 1, game_pc_keys ? "The keyboard, with a strum" : "The buttons, with a strum",
                       game_pc_keys ? "Hold the frets with one hand and strum with the arrows or Space, as on a guitar." : "Hold the frets and strum with Down or Cross, as on a guitar.");
            if (game_pc_keys)
                n = su_add(r, n, 2, "A controller", "Its buttons are the frets: a press plays the note.");
            n = su_add(r, n, 3, "A guitar", "Hold the frets and strum. You'll press each of its buttons once.");
            *at = guitar_plugged() ? n - 1 : cfg.strum ? 1 : game_pc_keys && plat_ctrl_count() ? 2 : 0;
        }
        break;
    case SU_LOOK:
        n = su_add(r, n, 1, "Stage Tour", "Steel rails with the score, the time and the stars, and your multiplier on a dial.");
        n = su_add(r, n, 0, "Guitar Hero", "The rock meter, the score plate and the big multiplier.");
        *at = cfg.hud_style ? 0 : 1;
        break;
    case SU_HARD:
        n = su_add(r, n, 0, "Easy", "Three frets and time to think. For a first time.");
        n = su_add(r, n, 1, "Medium", "Four frets, and the song starts to sound like itself.");
        n = su_add(r, n, 2, "Hard", "All five, with chords and hammer-ons.");
        n = su_add(r, n, 3, "Expert", "Every note the band played.");
        *at = cfg.last_diff < 0 || cfg.last_diff > 3 ? 1 : cfg.last_diff;
        break;
    case SU_SHOW: {
        n = su_add(r, n, 0, "All of it", game_pc_keys ? "Every effect, and as many frames a second as your screen shows." : "Every effect, the band and the crowd.");
        n = su_add(r, n, 1, "Balanced", "The band and the venue with fewer effects. For an older device.");
        n = su_add(r, n, 2, "Save the battery", "30 frames a second and the whole stage in one shot.");
        const int p = graphics_preset();
        *at = p > 2 ? 0 : p;
        break;
    }
    case SU_SYNC:
        n = su_add(r, n, 0, "Set it now", "Tap along to a click, then to a picture. Half a minute, and hits land where you hear them.");
        n = su_add(r, n, 1, "Later", "It's under Options, Calibration. Worth it with a TV or wireless headphones.");
        *at = 0;
        break;
    case SU_TRY:
        break;                          // (nothing to choose: the frets themselves)
    default:
        if (su_song >= 0 && su_song < songs_count()) {
            const Song * g = songs_get(su_song);
            char say_[200];
            snprintf(say_, sizeof(say_), "%s - %s", g->artist, g->name);
            n = su_add(r, n, 2, "Play a first song", "");
            snprintf(r[n - 1].say, sizeof(r[n - 1].say), "%s", say_);
        }
        n = su_add(r, n, 1, "Get songs", "Thousands of them, free, made by players.");
        n = su_add(r, n, 0, su_song >= 0 ? "Look around" : "Let's play", "Everything here can be changed under Options, any time.");
        *at = 0;
        break;
    }
    return n;
}

static void su_answer(int page, int val)
{
    switch (page) {
    case SU_LANG:
        // (the one the device is in: it goes with the device)
        snprintf(cfg.lang, sizeof(cfg.lang), "%s", val == lang_device() ? "" : lang_code(val));
        lang_set(cfg.lang);
        break;
    case SU_PLAY:
        su_guitar = val == 3;
        cfg.strum = val == 3 || (!touch_only && val == 1);
        if (touch_only && val < 2)
            cfg.touch_frets = val == 0 ? 1 : 0;
        break;
    case SU_LOOK: cfg.hud_style = val; break;
    case SU_HARD: {
        static const int speed[4] = {4, 5, 6, 7};
        if (cfg.last_diff != val || !cfg.setup)
            cfg.speed = speed[val];
        cfg.last_diff = val;
        break;
    }
    case SU_SHOW:
        set_graphics_preset(val);
        if (game_pc_keys && val == 0 && cfg.fps_cap == 60)
            cfg.fps_cap = 0, cfg.vsync = true, plat_vsync(true);
        break;
    }
}

// ---- what a page is about, beside its answers

static void su_gem(int lane, float x, float y, float w)
{
    char nm[32];
    snprintf(nm, sizeof(nm), "gem_normal_%d", lane);
    gfx_sprite(atlas_get(res.game, nm), x - w / 2, y - w * 0.25f, w, w * 0.5f, WHITE);
}

// a cup, its head out of it by so much, and the fire a hit leaves on it (age: how long ago, seconds; the game's own film of it: tools/hwfx.py)
static void su_cup(int lane, float x, float y, float w, float out)
{
    char nm[32];
    snprintf(nm, sizeof(nm), "%s_%d", cfg.cup_skin ? "cupdeep" : "cup", lane);
    const Sprite * s = atlas_get(res.game, nm);
    gfx_sprite_uv(s, x - w / 2, y - w * 0.17f, w, w * 0.36f, 0, 0.27f, 1, 1, WHITE);
    if (out > 0.01f) {
        snprintf(nm, sizeof(nm), "cap_%d", lane);
        gfx_sprite(atlas_get(res.game, nm), x - w * 0.45f, y - w * (0.24f + 0.10f * out), w * 0.9f, w * 0.44f, WHITE);
    }
}

static void su_fire(int lane, float x, float y, float w, float age)
{
    const Sprite * s = atlas_get(res.fx, lane & 1 ? "fire_b" : "fire_a");
    if (!s || !s->tex || age < 0 || age > 0.34f)
        return;
    const float at = 1.6f + age / 0.34f * 13.4f, f = at - floorf(at), fw = w * 1.35f, fh = fw * 1.55f;
    gfx_blend(BLEND_ADD);
    for (int k = 0; k < 2; k++) {
        const int i = (int)at + k;
        if (i > 15)
            break;
        const float u = (i % 8) / 8.0f, v = i / 8 * 0.5f, a = k ? f : 1 - f;
        gfx_sprite_uv(s, x - fw / 2, y - fh * 0.93f, fw, fh, u + 0.002f, v + 0.002f, u + 0.123f, v + 0.498f, RGBA(255, 255, 255, (int)(235 * a)));
    }
    gfx_blend(BLEND_ALPHA);
}

static float su_out(float age)
{
    const float up = age < 0 || age > 0.2f ? 0 : age < 0.04f ? 1 : 1 - (age - 0.04f) / 0.16f;
    return up * up * (3 - 2 * up);
}

// A small highway, as the big one is: the board coming at you, its notes a bit a lane, one row after another for ever, each hit as it's at the cups and gone in fire. top, bot: where on the page it's
// from and to; wide: how wide it is where it ends; hit: rather than notes, the frets as somebody plays them (when each was last, NULL: the notes)
static void su_board(float x, float top, float bot, float wide, const uint8_t * notes, int n, const double * hit, unsigned down)
{
    const float r = 0.36f, line = bot - (bot - top) * 0.13f, half_at = wide / 2 * 0.93f, van = (top - line * r) / (1 - r), far_ = 1 / r - 1;     // (how much narrower at its far end; where it'd end)
    #define SU_AT(d) (1 / (1 + (d) * far_))       // (d: 0 at the cups, 1 at the far end, less than 0 nearer)
    #define SU_Y(k) (van + (line - van) * (k))
    Tex * hw = res_highway_preview(strcmp(cfg.highway, "own") ? cfg.highway : "axel");
    const double t = now_s - su_t, per = 0.42;
    const float ahead = 2.1f, go = (float)fmod(t / ahead, 1);
    const float near_d = -0.105f;
    enum { CUTS = 14 };
    for (int i = 0; i < CUTS; i++) {
        const float d0 = near_d + (1 - near_d) * i / CUTS, d1 = near_d + (1 - near_d) * (i + 1) / CUTS, k0 = SU_AT(d0), k1 = SU_AT(d1);
        const float v0 = 1 - (d0 + go), v1 = 1 - (d1 + go), h0 = half_at * k0, h1 = half_at * k1;
        const float l0 = fminf(1, (1 - d0) * 1.7f), l1 = fminf(1, (1 - d1) * 1.7f);
        const int g = hw ? 205 : 30;
        const float p[4][3] = {{x - h1, SU_Y(k1), 0}, {x + h1, SU_Y(k1), 0}, {x + h0, SU_Y(k0), 0}, {x - h0, SU_Y(k0), 0}};
        const float vb = floorf(v1), uv[4][2] = {{0, v1 - vb}, {1, v1 - vb}, {1, v0 - vb}, {0, v0 - vb}};
        const uint32_t c0 = RGBA(g, g, g, (int)(255 * l0)), c1 = RGBA(g, g, g, (int)(255 * l1)), c[4] = {c1, c1, c0, c0};
        gfx_tex(hw);
        gfx_quad(p, uv, c);
    }
    gfx_tex(NULL);
    const float kn = SU_AT(near_d), kf = SU_AT(1), none[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int e = 0; e <= 5; e++) {
        // the rails, and the strings between
        const float q = e / 2.5f - 1, th = e % 5 ? 0.7f : 3.2f;
        const uint32_t a = RGBA(225, 228, 240, 0), b = e % 5 ? RGBA(225, 228, 240, 120) : RGBA(196, 202, 218, 255), rc[4] = {a, a, b, b};
        const float at = e % 5 ? 0 : q * 3;
        const float rp[4][3] = {{x + q * half_at * kf - th * 0.4f, SU_Y(kf), 0}, {x + q * half_at * kf + th * 0.4f, SU_Y(kf), 0}, {x + q * half_at * kn + at + th, SU_Y(kn), 0}, {x + q * half_at * kn + at - th, SU_Y(kn), 0}};
        gfx_quad(rp, none, rc);
    }
    const float lw = half_at * 0.4f, cw = lw * 1.02f;
    float age[5];
    for (int l = 0; l < 5; l++)
        age[l] = hit ? (float)(now_s - hit[l]) : 9;
    const int now_row = (int)floor(t / per);
    for (int j = now_row; notes && !hit && j >= 0 && j > now_row - 2; j--)
        for (int l = 0; l < 5; l++)
            if (notes[j % n] >> l & 1)
                age[l] = fminf(age[l], (float)(t - j * per));
    #define SU_X(l, k) (x + ((l) - 2) * lw * (k))
    for (int l = 0; l < 5; l++)
        su_cup(l, SU_X(l, 1), line, cw, fmaxf(su_out(age[l]), down >> l & 1 ? 0.45f : 0));
    // (the furthest first)
    for (int j = now_row + (int)(ahead / per) + 1; notes && j > now_row; j--) {
        const float d = (float)((j * per - t) / ahead);
        if (d <= 0 || d >= 1)
            continue;
        const float k = SU_AT(d);
        for (int l = 0; l < 5; l++)
            if (notes[j % n] >> l & 1)
                su_gem(l, SU_X(l, k), SU_Y(k), cw * k);
    }
    for (int l = 0; l < 5; l++)
        su_fire(l, SU_X(l, 1), line - cw * 0.02f, cw, age[l]);
    gfx_tex(NULL);
    #undef SU_X
    #undef SU_AT
    #undef SU_Y
}

// a key's cap or a button, lit in its fret's colour
static void su_cap(float x, float y, float w, float h, uint32_t col, const char * say, bool down)
{
    y += down ? 3 : 0;
    gfx_rect(x, y + (down ? 1 : 4), w, h, RGBA(0, 0, 0, 160));
    gfx_rect_grad(x, y, w, h, col, RGBA((col & 255) * 5 / 9, (col >> 8 & 255) * 5 / 9, (col >> 16 & 255) * 5 / 9, 255));
    gfx_rect(x + 2, y + 2, w - 4, 2, RGBA(255, 255, 255, 90));
    font_draw_shrink(res.ui, say, x + w / 2, y + h / 2 - 13, 24, 0.5f, w - 8, WHITE, ALIGN_CENTER);
}

static void su_picture(int page, int val, float x, float y, float w, float h)
{
    static const uint32_t fret[5] = {RGBA(40, 170, 60, 255), RGBA(200, 40, 36, 255), RGBA(212, 172, 30, 255), RGBA(40, 96, 210, 255), RGBA(220, 120, 24, 255)};
    const float cx = x + w / 2, cy = y + h / 2;
    const int beat = (int)((now_s - su_t) * 2.2) % 8;
    const char * space = tr("Space");
    lang_hold(true);
    switch (page) {
    case SU_LANG: {
        static const char * const hi[LANG_COUNT] = {"Hello!", "Olá!", "¡Hola!", "Salut !", "Hallo!", "Ciao!"};
        font_draw_shadow(TITLE_FONT, hi[val], cx, cy - 62, 96, RGBA(255, 236, 200, 255), ALIGN_CENTER);
        for (int l = 0; l < 5; l++)
            su_gem(l, cx + (l - 2) * 46, cy + 66, 50);
        break;
    }
    case SU_PLAY: {
        static const uint8_t play[8] = {0, 1, 3, 2, 4, 1, 0, 3};
        const bool strum = val == 3 || (!touch_only && val == 1), guitar = val == 3, ctrl = val == 2, screen_ = touch_only && val < 2;
        const char * key[5] = {"L", "<", "^", "O", "R"};
        if (game_pc_keys && val < 2) {
            const bool two = cfg.touch_frets == 1 && !strum;
            key[0] = keymap_key_name(KM_GREEN), key[1] = keymap_key_name(KM_RED), key[2] = keymap_key_name(two ? KM_YELLOW2 : KM_YELLOW);
            key[3] = keymap_key_name(two ? KM_BLUE2 : KM_BLUE), key[4] = keymap_key_name(two ? KM_ORANGE2 : KM_ORANGE);
        }
        if (guitar) {
            // a neck with its five frets, and the body with the strum bar on it
            const float ny = cy - 26;
            gfx_rect_grad(x + 8, ny, w * 0.62f, 52, RGBA(58, 40, 30, 255), RGBA(34, 22, 18, 255));
            gfx_rect_grad(x + w * 0.62f + 8, ny - 44, w * 0.32f, 140, RGBA(150, 26, 28, 255), RGBA(70, 10, 16, 255));
            for (int l = 0; l < 5; l++)
                su_cap(x + 16 + l * w * 0.115f, ny + 7, w * 0.1f, 36, fret[l], "", l == play[beat]);
            const float up = (float)fmod((now_s - su_t) * 2.2, 1) < 0.25f ? 5 : 0;
            gfx_rect_grad(x + w * 0.74f, ny + 14 + up, w * 0.13f, 16, RGBA(235, 235, 240, 255), RGBA(130, 134, 146, 255));
            break;
        }
        for (int l = 0; l < 5; l++) {
            const float gap = screen_ && val == 0 ? (l < 2 ? -14 : 14) : game_pc_keys && !strum && val == 0 && cfg.touch_frets == 1 ? (l < 2 ? -10 : 10) : 0;
            su_cap(cx + (l - 2.5f) * 54 + gap, cy - (strum ? 62 : 28), 48, screen_ ? 84 : 48, fret[l], screen_ ? "" : key[l], l == play[beat]);
        }
        if (strum && !ctrl)
            su_cap(cx - 70, cy + 28, 140, 40, RGBA(70, 76, 92, 255), game_pc_keys ? space : "X", (float)fmod((now_s - su_t) * 2.2, 1) < 0.3f);
        break;
    }
    case SU_LOOK: {
        static const uint8_t some[6] = {1, 4, 2, 8, 16, 5};
        su_board(cx, y + 14, y + h - 6, fminf(w * 0.60f, h * 0.62f), some, 6, NULL, 0);
        gfx_tex(NULL);
        const float L = cx - w * 0.29f, R = cx + w * 0.29f, by = y + h * 0.40f;
        if (val) {
            // Stage Tour's: two steel boxes a side on the rail, the dial on its arm, the meters in the rails
            for (int s = 0; s < 2; s++)
                for (int k = 0; k < 2; k++) {
                    const float bx = s ? R - w * 0.12f : x + 6, bw = w * 0.31f;
                    gfx_rect_grad(bx, by + k * 26, bw, 22, RGBA(58, 64, 78, 255), RGBA(26, 29, 38, 255));
                    gfx_rect(bx, by + k * 26, bw, 1, RGBA(170, 180, 200, 255));
                    font_draw(res.ui, s ? k ? "* * *" : "2:41" : k ? "124" : "39,056", s ? bx + 8 : bx + bw - 8, by + k * 26 + 2, 18, k && s ? RGBA(255, 210, 70, 255) : RGBA(150, 220, 255, 255), s ? ALIGN_LEFT : ALIGN_RIGHT);
                }
            gfx_sprite(atlas_get(res.game, "glow"), L - 62, by + 62, 76, 76, RGBA(60, 130, 220, 160));
            font_draw_shadow(TITLE_FONT, "4x", L - 24, by + 78, 40, RGBA(190, 230, 255, 255), ALIGN_CENTER);
        } else {
            // Guitar Hero's: the rock meter at the right, the score plate and the multiplier at the left
            static const uint32_t zone[3] = {RGBA(190, 34, 30, 255), RGBA(214, 170, 32, 255), RGBA(44, 160, 58, 255)};
            for (int k = 0; k < 3; k++)
                gfx_rect_grad(R - 4 + k * w * 0.07f, by + 70, w * 0.068f, 44, zone[k], RGBA(20, 16, 18, 255));
            gfx_rect(R - 4 + w * 0.145f + sinf((float)now_s * 1.7f) * 4, by + 62, 3, 52, WHITE);
            gfx_rect_grad(x + 4, by + 72, w * 0.3f, 34, RGBA(70, 40, 34, 255), RGBA(26, 14, 14, 255));
            gfx_rect(x + 4, by + 72, w * 0.3f, 1, RGBA(230, 180, 90, 255));
            font_draw(res.ui, "39,056", x + w * 0.3f - 4, by + 76, 24, RGBA(255, 214, 120, 255), ALIGN_RIGHT);
            font_draw_shadow(TITLE_FONT, "x4", x + w * 0.16f, by + 8, 56, RGBA(190, 120, 255, 255), ALIGN_CENTER);
        }
        break;
    }
    case SU_HARD: {
        static const uint8_t notes[4][8] = {{1, 0, 2, 0, 4, 0, 2, 0}, {1, 2, 0, 8, 4, 0, 3, 0}, {3, 8, 4, 16, 0, 12, 2, 1}, {1, 2, 4, 9, 24, 8, 20, 6}};
        static const int many[4] = {6, 7, 8, 8};
        su_board(cx, y + 14, y + h - 6, fminf(w * 0.86f, h * 0.98f), notes[val & 3], many[val & 3], NULL, 0);
        break;
    }
    case SU_SHOW: {
        static const float much[3][3] = {{1, 1, 0.45f}, {0.55f, 0.7f, 0.7f}, {0.4f, 0.35f, 1}};
        static const char * const what[3] = {"Effects", "Frames a second", "Battery"};
        static float is[3];
        lang_hold(false);
        for (int k = 0; k < 3; k++) {
            const float by = y + h * 0.24f + k * h * 0.2f;
            is[k] += (much[val % 3][k] - is[k]) * 0.18f * frame60();
            font_draw_fit(res.ui, what[k], x + 24, by - 26, 20, w - 48, RGBA(220, 214, 204, 255), ALIGN_LEFT);
            gfx_rect(x + 24, by, w - 48, 12, RGBA(0, 0, 0, 170));
            gfx_rect_grad(x + 25, by + 1, (w - 50) * is[k], 10, RGBA(255, 214, 110, 255), RGBA(210, 90, 30, 255));
        }
        lang_hold(true);
        break;
    }
    case SU_SYNC: {
        // a click's rings going out, and a note reaching the line with it
        const float p = (float)fmod((now_s - su_t) * 1.1, 1);
        gfx_blend(BLEND_ADD);
        for (int k = 0; k < 2; k++) {
            const float q = p - k * 0.16f, s = 40 + q * 190;
            if (q > 0)
                gfx_sprite(atlas_get(res.game, "glow"), cx - s / 2, y + h * 0.32f - s / 2, s, s, RGBA(255, 170, 60, (int)(210 * (1 - q))));
        }
        gfx_blend(BLEND_ALPHA);
        const float line = y + h * 0.80f, from = y + h * 0.45f;
        gfx_rect(cx - 90, line, 180, 3, RGBA(235, 235, 245, 220));
        su_gem(2, cx, from + (line - from) * (p < 0.02f ? 1 : p), 64);
        break;
    }
    default:
        if (val == 2 && su_song >= 0 && su_song < songs_count()) {
            // the song it offers: its sleeve
            Tex * sleeve = thumb_get(songs_get(su_song));
            const float z = fminf(w, h) * 0.72f;
            gfx_rect(cx - z / 2 - 3, cy - z / 2 - 3, z + 6, z + 6, RGBA(0, 0, 0, 170));
            if (sleeve) {
                gfx_sprite(&(Sprite){sleeve, 0, 0, 1, 1, 256, 256}, cx - z / 2, cy - z / 2, z, z, WHITE);
                break;
            }
        }
        if (res.logo)
            gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, res.logo->w, res.logo->h}, cx - w * 0.46f, cy - w * 0.46f * 330 / 512, w * 0.92f, w * 0.92f * 330 / 512, WHITE);
        break;
    }
    lang_hold(false);
}

static void setup_done(void)
{
    cfg.setup = 1;
    config_save();
}

// on to the next page that's asked here, or back to the one before
static void su_step(int way)
{
    do
        su_page += way;
    while (su_page > 0 && su_page < SU_PAGES && !su_has(su_page));
    if (su_page == SU_TRY)
        memset(&su_try, 0, sizeof(su_try)), su_try.was = 0x1f;     // (what's down as it comes up was the last page's answer)
    if (su_page == SU_DONE)
        su_song = su_first_song();
    su_t = now_s;
}

// a page's title, and how far along it is
static void su_head(bool up)
{
    banner(su_title(su_page));
    int pages = 0, here = 0;
    for (int p = 0; p < SU_PAGES; p++)
        if (su_has(p))
            here = p == su_page ? pages : here, pages++;
    for (int p = 0; p < pages && pages > 1; p++) {
        const float dx = (up ? 700 : 920) - (pages - p) * 22;
        gfx_rect(dx, up ? 70 : 44, 16, 4, p == here ? RGBA(255, 210, 90, 255) : p < here ? RGBA(200, 60, 40, 255) : RGBA(90, 98, 120, 255));
    }
}

// What they've said they play on, played: each fret once, its cup lit and burning as it is in a song. A set of keys nobody told them, a controller read as another one or a guitar with its frets crossed
// was found out in the middle of the first song
static void su_try_screen(void)
{
    const bool up = portrait_menu, taps = touch_only && plat_input_last() != 2 && !guitar_plugged(), strums = !taps && (cfg.strum || guitar_plugged());
    const unsigned down = taps ? pressed >> SU_TAP & 0x1f : game_try_frets(&pad);
    const bool strum = pad.key_strum || (pad.buttons & (BTN_DOWN | BTN_CROSS));
    const unsigned fresh = taps ? down : strums ? (strum && !su_try.strum_was ? down : 0) : down & ~su_try.was;
    su_try.was = down, su_try.strum_was = strum;
    menu_music();
    if (fresh) {
        for (int l = 0; l < 5; l++)
            if (fresh >> l & 1)
                su_try.hit[l] = now_s;
        su_try.done |= fresh;
        ui_sound(SND_UI_MOVE);
        if (cfg.haptics)
            plat_haptic(0.4f, 14);
        if (su_try.done == 0x1f && !su_try.end)
            su_try.end = now_s, ui_sound(SND_STAR);
    }
    if ((pressed & BTN_START) || (taps && (pressed & BTN_CROSS)) || (su_try.end && now_s - su_try.end > 1.7)) {
        ui_sound(SND_UI_SELECT);
        su_step(1);
        return;
    }
    if ((pressed & BTN_SELECT) || (taps && (pressed & BTN_CIRCLE))) {
        ui_sound(SND_UI_BACK);
        su_step(-1);
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    su_head(up);
    float foot = 474;
    if (up) {
        menu_alone = true, menu_want0 = 257, menu_want1 = 703;
        menu_upright_foot(&foot);
        foot = foot < 474 ? 474 : foot - 8;
        gfx_2d_tall(menu_below());
    }
    const float x = up ? 262 : 32, w = up ? 436 : 896, cx = x + w / 2, top = up ? 214 : 116, bot = foot - (up ? 54 : 46), wide = up ? 400 : 470;
    panel(x, 104, w, foot - 104);
    const char * what = su_try.end ? "That's it. You've got it." : taps ? "Tap each of the five." : strums ? "Hold each fret and strum." : "Press each of the five frets.";
    const char * tip = su_try.end ? "" : now_s - su_t > 14 && !su_try.done ? "Nothing lighting up? Its buttons can be set under Options, Controllers." : strums ? "The colour lights as you hold it, and burns as you strum." : "Each one lights and burns, as it will when you play its note.";
    if (up) {
        font_draw_fit(res.ui, what, cx, 118, 29, w - 30, su_try.end ? RGBA(255, 220, 120, 255) : RGBA(255, 240, 210, 255), ALIGN_CENTER);
        draw_wrapped(tip, x + 24, 158, 18, w - 48, 2, RGBA(196, 194, 204, 255));
    } else {
        draw_wrapped(what, x + 26, 132, 29, 250, 3, su_try.end ? RGBA(255, 220, 120, 255) : RGBA(255, 240, 210, 255));
        draw_wrapped(tip, x + 26, 232, 18, 236, 5, RGBA(188, 186, 198, 255));
        // those that have been, at the right
        for (int l = 0; l < 5; l++) {
            const float y = 146 + l * 50, gx = x + w - 96;
            gfx_rect(gx - 50, y - 20, 124, 40, su_try.done >> l & 1 ? RGBA(255, 220, 140, 26) : RGBA(0, 0, 0, 70));
            su_gem(l, gx - 18, y + 2, 46);
            if (su_try.done >> l & 1) {
                // (a tick)
                const float p[2][4][3] = {{{gx + 20, y - 1, 0}, {gx + 24, y - 5, 0}, {gx + 32, y + 5, 0}, {gx + 31, y + 11, 0}}, {{gx + 31, y + 11, 0}, {gx + 28, y + 6, 0}, {gx + 47, y - 13, 0}, {gx + 51, y - 9, 0}}}, uv[4][2] = {{0}};
                const uint32_t c[4] = {RGBA(120, 230, 110, 255), RGBA(120, 230, 110, 255), RGBA(120, 230, 110, 255), RGBA(120, 230, 110, 255)};
                gfx_tex(NULL);
                gfx_quad(p[0], uv, c);
                gfx_quad(p[1], uv, c);
            }
        }
    }
    su_board(cx, top, bot, wide, NULL, 0, su_try.hit, su_try.was);
    const float line = bot - (bot - top) * 0.13f, lw = wide * 0.93f * 0.2f;
    for (int l = 0; l < 5; l++) {
        const float gx = cx + (l - 2) * lw;
        if (taps)
            tap_btn(gx - lw / 2, line - lw * 1.4f, lw, lw * 2.2f, 1u << (SU_TAP + l));
        else if (!guitar_plugged())
            game_fret_hint(l, gx, line + lw * 0.42f, up ? 30 : 32);
    }
    static const char * const h1[] = {"btn_start", "Next", "btn_select", "Back"}, * const h2[] = {"btn_cross", "Next", "btn_circle", "Back"};
    if (up)
        gfx_2d();
    help_bar(taps ? h2 : h1, 4);
    gfx_end();
}

static void setup_screen(void)
{
    static int page_was = -1, was;
    if (su_page == SU_TRY) {
        page_was = -1;
        su_try_screen();
        return;
    }
    SetupRow r[SU_ROWS];
    int at, n = su_rows(su_page, r, &at);
    if (page_was != su_page || screen_frames == 0) {
        page_was = su_page;
        menu_index = was = at;
        mix_t = now_s;
    }
    menu_music();
    if (repeat & (BTN_UP | BTN_DOWN)) {
        menu_index = (menu_index + (repeat & BTN_UP ? n - 1 : 1)) % n;
        ui_sound(SND_UI_MOVE);
    }
    menu_index = menu_index < 0 || menu_index >= n ? 0 : menu_index;
    if (su_page == SU_LANG && menu_index != was)
        lang_set(lang_code(r[menu_index].val));         // (each as it's looked at)
    was = menu_index;
    if (pressed & (BTN_CROSS | BTN_START)) {
        const int val = r[menu_index].val, page = su_page;
        ui_sound(SND_UI_SELECT);
        su_answer(page, val);
        su_step(1);
        if (page == SU_DONE || su_page >= SU_PAGES) {
            setup_done();
            su_page = SU_LANG, page_was = -1;
            if (page == SU_DONE && val == 2 && su_song >= 0 && su_song < songs_count()) {
                sel = su_song;
                open_select(songs_get(sel));
                return;
            }
            go(page != SU_DONE ? su_after : val == 1 ? S_DOWNLOAD : S_MAIN);
            return;
        }
        config_save();
        if (page == SU_PLAY && su_guitar) {
            controllers_from = S_SETUP;
            go(S_CONTROLLERS);
            return;
        }
        if (page == SU_SYNC && val == 0) {
            calib_start_video = false, calib_fresh = true, calib_count = 0, calib_playing = false, calib_from = S_SETUP;
            go(S_CALIBRATE);
            return;
        }
        if (su_page == SU_TRY)
            return;
        n = su_rows(su_page, r, &at);
        page_was = su_page, menu_index = was = at, mix_t = now_s;
    } else if (pressed & BTN_CIRCLE) {
        if (su_page == SU_LANG) {
            lang_set(cfg.lang);         // (as it was)
            if (!cfg.setup)
                return;                 // (the first page of the first start: nowhere to go back to)
            setup_done();
            ui_sound(SND_UI_BACK);
            go(su_one ? su_after : S_OPTIONS);
            return;
        }
        ui_sound(SND_UI_BACK);
        su_step(-1);
        if (su_page == SU_TRY)
            return;
        n = su_rows(su_page, r, &at);
        page_was = su_page, menu_index = was = at, mix_t = now_s;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    const bool up = portrait_menu;
    su_head(up);
    float foot = 474;
    if (up) {
        // (held upright: the answers across the screen, and what they're about under them)
        menu_alone = true, menu_want0 = 257, menu_want1 = 703;
        menu_upright_foot(&foot);
        foot = foot < 474 ? 474 : foot - 8;
        gfx_2d_tall(menu_below());
    }
    const float x = up ? 262 : 32, w = up ? 436 : 540, y0 = 104;
    const float each = su_page == SU_LANG ? 54 : n > 3 ? 82 : 96;
    for (int i = 0; i < n; i++) {
        const float y = y0 + i * (each + 6);
        const bool on = i == menu_index;
        panel(x, y, w, each);
        if (on)
            select_bar(x, y, w, each, WHITE);
        tap_item(x, y, w, each, i - menu_index);
        const uint32_t c = on ? RGBA(255, 240, 200, 255) : RGBA(222, 214, 200, 255);
        lang_hold(su_page == SU_LANG);
        font_draw_fit(res.ui, r[i].name, x + 20, r[i].say[0] ? y + 8 : y + each / 2 - 15, 27, w - 40, c, ALIGN_LEFT);
        lang_hold(false);
        if (r[i].say[0])
            draw_wrapped(r[i].say, x + 20, y + 40, 17, w - 40, 2, on ? RGBA(238, 222, 200, 255) : RGBA(170, 170, 178, 255));
    }
    const float px = up ? x : 592, py = up ? y0 + n * (each + 6) + 4 : 104, pw = up ? w : 336, ph = up ? foot - py - 6 : 366;
    if (ph > 90) {
        panel(px, py, pw, ph);
        gfx_clip(px, py, pw, ph);
        su_picture(su_page, r[menu_index].val, px, py, pw, ph);
        gfx_clip_off();
    }
    static const char * const help[] = {"btn_cross", "Choose", "btn_circle", "Back"};
    if (up)
        gfx_2d();
    help_bar(help, su_page == SU_LANG && !cfg.setup ? 2 : 4);
    gfx_end();
}
