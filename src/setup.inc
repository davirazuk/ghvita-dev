// The first start's questions (main.c): the language, what's played on, how it looks, how hard, how much of the show, sound and picture in time. One a page, each answered with one press, the
// best guess chosen already; back goes back. Again from Options > General. A game from before them is asked its language once, where the device's isn't English

enum { SU_LANG, SU_PLAY, SU_LOOK, SU_HARD, SU_SHOW, SU_SYNC, SU_DONE, SU_PAGES };
enum { SU_ROWS = 6 };
typedef struct { char name[64], say[200]; int val; } SetupRow;

static int su_page, su_after = S_MAIN;
static bool su_one;                     // only the language
static bool su_guitar;                  // a guitar's what they play: its buttons to be told next
static double su_t;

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
    return !su_one || page == SU_LANG;
}

static const char * su_title(int page)
{
    static const char * const t[SU_PAGES] = {"YOUR LANGUAGE", "WHAT DO YOU PLAY ON?", "HOW SHOULD IT LOOK?", "HOW GOOD ARE YOU?", "HOW MUCH OF THE SHOW?", "SOUND AND PICTURE IN TIME", "YOU'RE READY TO ROCK"};
    return t[page];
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
    default:
        n = su_add(r, n, 0, "Let's play", "Everything here can be changed under Options, any time.");
        n = su_add(r, n, 1, "Get songs", "Thousands of them, free, made by players.");
        *at = songs_count() ? 0 : 1;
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

// a small highway running off: its lanes' notes (a bit a lane, the farthest first)
static void su_board(float x, float top, float bot, float wide, const uint8_t * notes, int n)
{
    const float wn = wide / 2, wf = wide * 0.19f;
    Tex * hw = res_highway_preview(strcmp(cfg.highway, "own") ? cfg.highway : "axel");
    const float p[4][3] = {{x - wf, top, 0}, {x + wf, top, 0}, {x + wn, bot, 0}, {x - wn, bot, 0}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t far_ = hw ? RGBA(150, 150, 150, 60) : RGBA(18, 18, 26, 80), near_ = hw ? RGBA(200, 200, 200, 255) : RGBA(26, 26, 36, 255), c[4] = {far_, far_, near_, near_};
    gfx_tex(hw);
    gfx_quad(p, uv, c);
    gfx_tex(NULL);
    for (int e = 0; e <= 5; e++) {
        // the rails, and the strings between
        const float s = e / 2.5f - 1, th = e % 5 ? 0.6f : 2;
        const uint32_t a = RGBA(225, 228, 240, 40), b = RGBA(225, 228, 240, e % 5 ? 90 : 255), rc[4] = {a, a, b, b};
        const float r[4][3] = {{x + s * wf - th * 0.4f, top, 0}, {x + s * wf + th * 0.4f, top, 0}, {x + s * wn + th, bot, 0}, {x + s * wn - th, bot, 0}};
        gfx_quad(r, uv, rc);
    }
    const float line = 0.86f;
    for (int l = 0; l < 5; l++) {
        const float half = wf + (wn - wf) * line, gw = half * 0.4f;
        su_gem(l, x - half + half * 2 * (l + 0.5f) / 5, top + (bot - top) * line, gw * 0.98f);
    }
    gfx_rect(x - (wf + (wn - wf) * line), top + (bot - top) * line + wide * 0.045f, (wf + (wn - wf) * line) * 2, 2, RGBA(235, 235, 245, 150));
    // (coming down it, nearer and nearer together the further off they are)
    const float roll = (float)fmod((now_s - su_t) * 0.5, 1);
    for (int i = 0; i < n; i++) {
        const float d = (i + roll) / n, z = line * d * d * 0.92f + 0.03f, half = wf + (wn - wf) * z;
        for (int l = 0; l < 5 && z < line - 0.03f; l++)
            if (notes[(i + (int)((now_s - su_t) * 0.5) * (n - 1)) % n] >> l & 1)
                su_gem(l, x - half + half * 2 * (l + 0.5f) / 5, top + (bot - top) * z, half * 0.4f);
    }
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
        su_board(cx, y + 24, y + h - 20, w * 0.56f, some, 6);
        gfx_tex(NULL);
        const float L = cx - w * 0.29f, R = cx + w * 0.29f, by = y + h * 0.42f;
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
        su_board(cx, y + 24, y + h - 20, w * 0.74f, notes[val & 3], many[val & 3]);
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
        if (res.logo)
            gfx_sprite(&(Sprite){res.logo, 0, 0, 1, 1, 512, 330}, cx - w * 0.46f, cy - w * 0.46f * 330 / 512, w * 0.92f, w * 0.92f * 330 / 512, WHITE);
        break;
    }
    lang_hold(false);
}

static void setup_done(void)
{
    cfg.setup = 1;
    config_save();
}

static void setup_screen(void)
{
    SetupRow r[SU_ROWS];
    int at, n = su_rows(su_page, r, &at);
    static int page_was = -1, was;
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
        do
            su_page++;
        while (su_page < SU_PAGES && !su_has(su_page));
        if (page == SU_DONE || su_page >= SU_PAGES) {
            setup_done();
            go(page != SU_DONE ? su_after : val == 1 ? S_DOWNLOAD : S_MAIN);
            su_page = SU_LANG, page_was = -1;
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
        do
            su_page--;
        while (su_page > 0 && !su_has(su_page));
        n = su_rows(su_page, r, &at);
        page_was = su_page, menu_index = was = at, mix_t = now_s;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    const bool up = portrait_menu;
    banner(su_title(su_page));
    float foot = 474;
    if (up) {
        // (held upright: the answers alone, across the screen)
        menu_alone = true, menu_want0 = 257, menu_want1 = 703;
        menu_upright_foot(&foot);
        foot = foot < 474 ? 474 : foot;
    }
    const float x = up ? 262 : 32, w = up ? 436 : 540, y0 = up ? 104 : 104;
    // how far along
    int pages = 0, here = 0;
    for (int p = 0; p < SU_PAGES; p++)
        if (su_has(p))
            here = p == su_page ? pages : here, pages++;
    for (int p = 0; p < pages && pages > 1; p++) {
        const float dx = (up ? 700 : 920) - (pages - p) * 22;
        gfx_rect(dx, up ? 70 : 44, 16, 4, p == here ? RGBA(255, 210, 90, 255) : p < here ? RGBA(200, 60, 40, 255) : RGBA(90, 98, 120, 255));
    }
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
    if (!up) {
        panel(592, 104, 336, 366);
        gfx_clip(592, 104, 336, 366);
        su_picture(su_page, r[menu_index].val, 592, 104, 336, 366);
        gfx_clip_off();
    }
    static const char * const help[] = {"btn_cross", "Choose", "btn_circle", "Back"};
    help_bar(help, su_page == SU_LANG && !cfg.setup ? 2 : 4);
    gfx_end();
}
