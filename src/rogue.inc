// TOUR, a run (included by main.c): Stage Tour's roguelite, made harder and wider. Fifteen songs in five sets of
// three, the third of each set a boss with its debuffs; one song failed ends the run. Stars from each song and its
// Crowd Goal buy pedals (an upside and a downside each) and consumables in the store after every song. You start with
// a Signature pedal picked from three, kept all run. Any instrument (drums, vocals, Arcade too), any difficulty; the
// Tour Size sets the goals, how fast the crowd turns and how many debuffs a boss brings - and from Professional up
// every song has one. The run is saved after each step (<player>/run.txt): quit and come back to it.
// (Stage Tour's own, its reviews: too easy at the start, too few modifiers, dull early effects, no drums or vocals.)

enum { RP_COUNT = 14, RC_COUNT = 3, RD_COUNT = 6, RUN_SLOTS = 4, RUN_SETS = 5 };
static const struct {
    const char * name, * up, * down;
    int cost;
} rpedal[RP_COUNT] = {
    {"Overdrive", "+35% score", "the crowd turns 30% faster", 8},
    {"Compressor", "misses cost half as much crowd", "-15% score", 7},
    {"Fuzz", "Star Power fills 60% faster", "a 10% tighter timing window", 7},
    {"Wah", "the multiplier goes one higher", "misses cost double", 9},
    {"Delay", "every song starts with half a Star Power bar", "-10% score", 6},
    {"Chorus", "held notes score triple", "hits win the crowd 40% slower", 6},
    {"Tuner", "a 25% wider timing window", "-20% score", 7},
    {"Noise Gate", "stray presses never break the streak", "-10% score", 6},
    {"Phaser", "hits win the crowd twice as fast", "Star Power fills half as fast", 6},
    {"Octave", "+70% score", "the multiplier tops out one lower", 9},
    {"Reverb", "misses cost 25% less crowd", "", 10},
    {"Big Muff", "+20% score", "", 10},
    {"Talk Box", "Star Power fills 30% faster", "", 9},
    {"Looper", "+1 multiplier", "every song starts with no crowd to spare (meter at a third)", 8},
};
static const struct {
    const char * name, * what;
    int cost;
} rcons[RC_COUNT] = {
    {"Encore Shield", "a failed song counts as played (0 stars), once", 6},
    {"Reroll", "three new tracks to choose from", 3},
    {"Hype", "the next song starts with a full Star Power bar", 4},
};
static const char * const rdebuff[RD_COUNT] = {"Hyperspeed", "Hard Rock meter", "Lefty flip", "Vanishing notes", "Fast song (110%)",
                                               "Sudden Death"};
static const char * const rsize_name[4] = {"Debut Act", "Skilled", "Professional", "Stage Legend"};

static struct {
    bool on;                    // a run under way (saved)
    int size, part, diff, arcade;   // arcade: 0 off, 1 4-Lane, 2 5-Lane
    int set, song;              // 0..4, 0..2
    int stars, earned, best_score;
    int pedal[RUN_SLOTS];       // -1 empty; [0] the Signature, never sold
    int cons[RC_COUNT];         // how many of each
    char choice[3][200];        // the three tracks offered (folders)
    int debuff[3], ndebuff;     // this song's
    int goal, goal_n;           // the Crowd Goal: 0 streak, 1 percent, 2 stars, 3 every phrase, 4 no more than n misses
    int offer[3], offer_cons;   // the store's
    bool shop;                  // after a song: the store's up
    int hype;                   // the next song starts with full Star Power
    int view;                   // 0 hub, 1 store, 2 setup, 3 over, 4 signature pick
    int setup_step, row, sig[3];
    bool won, playing;
    uint32_t seed;
    char last[160];             // what the last song did, said on the hub
} run;
static bool rogue_on;           // a run's song is being played (back to the run after it)
// every run's mark, by Tour Size: the furthest got (songs played), the tours finished, the runs started
static struct {
    int best[4], wins[4], runs[4];
} runrec;

static void runrec_io(bool save)
{
    char p[600];
    snprintf(p, sizeof(p), "%sruns.txt", player_dir());
    FILE * f = fopen(p, save ? "w" : "r");
    if (!f)
        return;
    for (int k = 0; k < 4; k++) {
        if (save)
            fprintf(f, "%d %d %d\n", runrec.best[k], runrec.wins[k], runrec.runs[k]);
        else if (fscanf(f, "%d %d %d", &runrec.best[k], &runrec.wins[k], &runrec.runs[k]) != 3)
            break;
    }
    fclose(f);
}

// a run's end: its mark kept
static void runrec_end(bool won)
{
    runrec_io(false);
    int sz = run.size & 3, got = run.set * 3 + run.song;
    if (got > runrec.best[sz])
        runrec.best[sz] = got;
    if (won)
        runrec.wins[sz]++;
    runrec_io(true);
}
static Config run_cfg;          // the settings a boss's debuffs change, put back after its song

static uint32_t run_rand(void)
{
    run.seed = run.seed * 1664525u + 1013904223u;
    return run.seed >> 8;
}

static void run_save(void)
{
    char p[600];
    snprintf(p, sizeof(p), "%srun.txt", player_dir());
    FILE * f = fopen(p, "w");
    if (!f)
        return;
    fprintf(f, "%d %d %d %d %d %d %d %d %d %d %u %d %d\n", run.on, run.size, run.part, run.diff, run.arcade, run.set, run.song,
            run.stars, run.earned, run.best_score, run.seed, run.shop, run.hype);
    fprintf(f, "%d %d %d %d %d %d %d\n", run.pedal[0], run.pedal[1], run.pedal[2], run.pedal[3], run.cons[0], run.cons[1], run.cons[2]);
    fprintf(f, "%d %d %d %d %d %d %d\n", run.offer[0], run.offer[1], run.offer[2], run.offer_cons, run.goal, run.goal_n, run.ndebuff);
    fprintf(f, "%d %d %d\n", run.debuff[0], run.debuff[1], run.debuff[2]);
    for (int k = 0; k < 3; k++)
        fprintf(f, "%s\n", run.choice[k]);
    fclose(f);
}

static void run_load(void)
{
    char p[600];
    snprintf(p, sizeof(p), "%srun.txt", player_dir());
    FILE * f = fopen(p, "r");
    memset(&run, 0, sizeof(run));
    for (int k = 0; k < RUN_SLOTS; k++)
        run.pedal[k] = -1;
    if (!f)
        return;
    int on = 0, shop = 0;
    bool ok = fscanf(f, "%d %d %d %d %d %d %d %d %d %d %u %d %d", &on, &run.size, &run.part, &run.diff, &run.arcade, &run.set,
                     &run.song, &run.stars, &run.earned, &run.best_score, &run.seed, &shop, &run.hype) == 13 &&
              fscanf(f, "%d %d %d %d %d %d %d", &run.pedal[0], &run.pedal[1], &run.pedal[2], &run.pedal[3], &run.cons[0],
                     &run.cons[1], &run.cons[2]) == 7 &&
              fscanf(f, "%d %d %d %d %d %d %d", &run.offer[0], &run.offer[1], &run.offer[2], &run.offer_cons, &run.goal,
                     &run.goal_n, &run.ndebuff) == 7 &&
              fscanf(f, "%d %d %d ", &run.debuff[0], &run.debuff[1], &run.debuff[2]) == 3;
    for (int k = 0; ok && k < 3; k++) {
        if (!fgets(run.choice[k], sizeof(run.choice[k]), f))
            ok = false;
        else
            run.choice[k][strcspn(run.choice[k], "\r\n")] = 0;
    }
    fclose(f);
    run.on = ok && on;
    run.shop = shop;
    if (!run.on)
        for (int k = 0; k < RUN_SLOTS; k++)
            run.pedal[k] = -1;
}

// the song can be played as the run's instrument at its difficulty
static bool run_song_ok(const Song * s)
{
    read_diffs(s);
    int part = run.arcade ? PART_GUITAR : run.part;
    if (run.arcade) {
        // Arcade: any part with frets at that difficulty
        for (int p = 0; p < PART_COUNT; p++)
            if (p != PART_VOCALS && (sel_diffs[p] & (1 << run.diff)))
                return true;
        return false;
    }
    return (sel_diffs[part] & (1 << run.diff)) != 0;
}

static bool run_owns(int pd)
{
    for (int k = 0; k < RUN_SLOTS; k++)
        if (run.pedal[k] == pd)
            return true;
    return false;
}

// the next song: three tracks to pick from, its debuffs, its Crowd Goal
static void run_deal(void)
{
    int n = songs_count(), got = 0;
    for (int k = 0; k < 3; k++)
        run.choice[k][0] = 0;
    for (int tries = 0; tries < 400 && got < 3 && n > 0; tries++) {
        const Song * s = songs_get((int)(run_rand() % (uint32_t)n));
        bool dup = false;
        for (int k = 0; k < got; k++)
            dup |= !strcmp(run.choice[k], s->folder);
        if (dup || !run_song_ok(s))
            continue;
        snprintf(run.choice[got++], sizeof(run.choice[0]), "%s", s->folder);
    }
    // the debuffs: a boss (each set's third song) brings one, two from Professional, three on Stage Legend; from
    // Professional up every other song has one too (the first set's first songs spared)
    bool boss = run.song == 2;
    run.ndebuff = boss ? (run.size >= 3 ? 3 : run.size >= 2 ? 2 : 1) : run.size >= 2 && (run.set > 0 || run.song > 0) ? 1 : 0;
    if (run.size == 0 && boss && run.set == 0)
        run.ndebuff = 0;                // (the very first boss of an easy run: a fair start)
    for (int k = 0; k < run.ndebuff; k++) {
        int d;
        do
            d = (int)(run_rand() % (run.size >= 2 || run.set >= 3 ? RD_COUNT : RD_COUNT - 1));   // (Sudden Death: later, harder)
        while ((k > 0 && d == run.debuff[0]) || (k > 1 && d == run.debuff[1]));
        run.debuff[k] = d;
    }
    // the Crowd Goal, stricter with the size and the set
    static const int streak[4] = {60, 100, 150, 220}, pct[4] = {85, 90, 94, 97};
    run.goal = (int)(run_rand() % 5);
    int sz = run.size;
    switch (run.goal) {
    case 0: run.goal_n = streak[sz] + run.set * 20; break;
    case 1: run.goal_n = pct[sz] + (run.set >= 3 ? 1 : 0); break;
    case 2: run.goal_n = sz >= 2 ? 5 : 4; break;
    case 3: run.goal_n = 0; break;
    default: run.goal_n = sz >= 3 ? 3 : sz == 2 ? 6 : 10; break;
    }
}

static void run_goal_text(char * t, size_t n)
{
    switch (run.goal) {
    case 0: snprintf(t, n, "a %d note streak", run.goal_n); break;
    case 1: snprintf(t, n, "%d%% of the notes", run.goal_n); break;
    case 2: snprintf(t, n, "%d stars", run.goal_n); break;
    case 3: snprintf(t, n, "every Star Power phrase"); break;
    default: snprintf(t, n, "no more than %d misses", run.goal_n); break;
    }
}

static void run_restock(void)
{
    for (int k = 0; k < 3; k++) {
        int pd, tries = 0;
        do
            pd = (int)(run_rand() % RP_COUNT);
        while ((run_owns(pd) || (k > 0 && pd == run.offer[0]) || (k > 1 && pd == run.offer[1])) && ++tries < 50);
        run.offer[k] = pd;
    }
    run.offer_cons = (int)(run_rand() % RC_COUNT);
}

// the pedals on the song about to be played, the Tour Size's crowd and the debuffs' settings
static void run_apply(void)
{
    GameMods m = {1, 1, 1, 1, 1, 0, false, 0, 1};
    static const float drain[4] = {1.0f, 1.15f, 1.3f, 1.5f};
    m.rock_loss_k = drain[run.size];
    for (int k = 0; k < RUN_SLOTS; k++)
        switch (run.pedal[k]) {
        case 0: m.score_k *= 1.35f, m.rock_loss_k *= 1.3f; break;
        case 1: m.rock_loss_k *= 0.5f, m.score_k *= 0.85f; break;
        case 2: m.sp_gain_k *= 1.6f, m.window_k *= 0.9f; break;
        case 3: m.mult_bonus += 1, m.rock_loss_k *= 2; break;
        case 4: m.sp_start = m.sp_start > 0.5f ? m.sp_start : 0.5f, m.score_k *= 0.9f; break;
        case 5: m.sus_k *= 3, m.rock_gain_k *= 0.6f; break;
        case 6: m.window_k *= 1.25f, m.score_k *= 0.8f; break;
        case 7: m.overhit_safe = true, m.score_k *= 0.9f; break;
        case 8: m.rock_gain_k *= 2, m.sp_gain_k *= 0.5f; break;
        case 9: m.score_k *= 1.7f, m.mult_bonus -= 1; break;
        case 10: m.rock_loss_k *= 0.75f; break;
        case 11: m.score_k *= 1.2f; break;
        case 12: m.sp_gain_k *= 1.3f; break;
        case 13: m.mult_bonus += 1; break;
        default: break;
        }
    if (run.hype)
        m.sp_start = 1;
    game_set_mods(&m);
    run_cfg = cfg;
    cfg.nofail = false;                 // (a run is played for real)
    for (int k = 0; k < run.ndebuff; k++)
        switch (run.debuff[k]) {
        case 0: cfg.speed = cfg.speed + 3 > 10 ? 10 : cfg.speed + 3; break;
        case 1: cfg.hard_rock = true; break;
        case 2: cfg.lefty = !cfg.lefty; break;
        case 3: cfg.vanish = true; break;
        case 4: cfg.song_speed = 110; break;
        default: cfg.sudden_death = true; break;
        }
}

// after the song (or leaving it): the player's own settings back, no pedals on what comes next
static void run_unapply(void)
{
    game_set_goal(-1, 0, NULL, NULL);
    if (!rogue_on)
        return;
    int speed = run_cfg.song_speed;
    cfg.speed = run_cfg.speed, cfg.hard_rock = run_cfg.hard_rock, cfg.lefty = run_cfg.lefty, cfg.vanish = run_cfg.vanish;
    cfg.song_speed = speed, cfg.sudden_death = run_cfg.sudden_death, cfg.nofail = run_cfg.nofail;
    game_set_mods(NULL);
}

static void run_start_song(int k)
{
    int idx = songs_find(run.choice[k]);
    Song * s = idx >= 0 ? songs_get(idx) : NULL;
    if (!s) {
        say("That song isn't on the card any more: dealt again");
        run_deal();
        return;
    }
    sel = idx;
    read_diffs(s);
    run_apply();
    rogue_on = true;
    arcade_mode = run.arcade != 0;
    if (run.arcade)
        cfg.arcade = run.arcade;
    game_set_arcade(arcade_mode ? (cfg.arcade == 2 ? 2 : 1) : 0);
    int part = run.part;
    if (run.arcade) {
        part = PART_GUITAR;
        static const int order[] = {PART_GUITAR, PART_RHYTHM, PART_KEYS, PART_BASS, PART_COOP, PART_DRUMS};
        for (int q = 0; q < 6; q++)
            if (sel_diffs[order[q]] & (1 << run.diff)) {
                part = order[q];
                break;
            }
    }
    static const char * const zones[] = {"recordstore", "frathouse", "goth", "hob", "metalfest"};
    game_force_venue(zones[run.set % 5]);
    stop_preview();
    if (!game_start(s, part, run.diff)) {
        run_unapply();
        rogue_on = false;
        say("That song wouldn't start: dealt again");
        run_deal();
        return;
    }
    {
        // the run on the song's screen: where it is, the goal live, a boss's debuffs on a card as it starts
        char card[120] = "", where[48];
        for (int k = 0; k < run.ndebuff; k++) {
            size_t l = strlen(card);
            snprintf(card + l, sizeof(card) - l, "%s%s", k ? ", " : run.song == 2 ? "BOSS:  " : "DEBUFF:  ", rdebuff[run.debuff[k]]);
        }
        snprintf(where, sizeof(where), "SET %d  SONG %d  -  CROWD GOAL", run.set + 1, run.song + 1);
        game_set_goal(run.goal, run.goal_n, card, where);
    }
    run.hype = 0;
    run.playing = true;
    run_save();
    practicing = false;
    game_set_autoplay(autoplay);
    go(S_PLAY);
}

// a song's over (or failed): stars, the goal, on to the store - or the run's end
static void run_after(const Result * r)
{
    run_unapply();
    rogue_on = false;
    run.playing = false;
    char goal[64];
    run_goal_text(goal, sizeof(goal));
    bool failed = r->failed;
    if (failed && run.cons[0] > 0) {
        run.cons[0]--;
        failed = false;
        snprintf(run.last, sizeof(run.last), "Failed - the Encore Shield held: the song counts, no stars.");
    }
    if (failed) {
        run.on = false;
        run.won = false;
        run.view = 3;
        runrec_end(false);
        snprintf(run.last, sizeof(run.last), "The crowd turned on you in set %d, song %d.", run.set + 1, run.song + 1);
        run_save();
        return;
    }
    int got = r->failed ? 0 : r->stars;
    bool met = false;
    if (!r->failed) {
        int pct = r->notes_total ? r->notes_hit * 100 / r->notes_total : 0;
        met = run.goal == 0 ? r->best_streak >= run.goal_n
              : run.goal == 1 ? pct >= run.goal_n
              : run.goal == 2 ? r->stars >= run.goal_n
              : run.goal == 3 ? r->sp_total > 0 && r->sp_hit == r->sp_total
                              : r->notes_total - r->notes_hit <= run.goal_n;
    }
    int bonus = met ? 3 + run.size / 2 : 0;
    run.stars += got + bonus;
    run.earned += got + bonus;
    if (r->score > run.best_score)
        run.best_score = r->score;
    if (!run.last[0] || !strstr(run.last, "Shield"))
        snprintf(run.last, sizeof(run.last), "+%d stars%s%s", got + bonus, met ? "  -  Crowd Goal met: " : "  -  Crowd Goal missed: ",
                 goal);
    else
        run.last[0] = 0;
    if (++run.song >= 3) {
        run.song = 0;
        if (++run.set >= RUN_SETS) {
            run.on = false;
            run.won = true;
            run.view = 3;
            runrec_end(true);
            run_save();
            return;
        }
    }
    run_deal();
    run_restock();
    run.shop = true;
    run.view = 1;
    run.row = 0;
    run_save();
}

static void rogue_enter(void)
{
    if (!songs_count()) {
        go(S_EMPTY);
        return;
    }
    run_load();
    runrec_io(false);
    run.view = run.on ? (run.shop ? 1 : 0) : 2;
    run.setup_step = 0;
    run.row = 0;
    tour_on = false;
    go(S_ROGUE);
}

// ---------------------------------------------------------------------------------------------- the run's screens

static void run_draw_pedals(float x, float y)
{
    font_draw(res.ui, "PEDALS", x, y, 18, RGBA(200, 195, 185, 255), ALIGN_LEFT);
    for (int k = 0; k < RUN_SLOTS; k++) {
        float py = y + 24 + k * 44;
        gfx_rect(x, py, 300, 40, RGBA(0, 0, 0, 120));
        gfx_rect(x, py, 4, 40, k == 0 ? RGBA(255, 200, 60, 255) : RGBA(120, 200, 255, 255));
        int pd = run.pedal[k];
        if (pd < 0) {
            font_draw(res.ui, k == 0 ? "-" : "empty slot", x + 12, py + 10, 18, RGBA(120, 120, 125, 255), ALIGN_LEFT);
            continue;
        }
        font_draw_fit(res.ui, rpedal[pd].name, x + 12, py + 2, 18, 280, k == 0 ? RGBA(255, 215, 120, 255) : WHITE, ALIGN_LEFT);
        char t[120];
        snprintf(t, sizeof(t), "%s%s%s", rpedal[pd].up, rpedal[pd].down[0] ? ", but " : "", rpedal[pd].down);
        font_draw_fit(res.ui, t, x + 12, py + 21, 14, 282, RGBA(190, 190, 195, 255), ALIGN_LEFT);
    }
}

static void run_header(void)
{
    char t[160];
    snprintf(t, sizeof(t), "%s   %s %s", rsize_name[run.size],
             run.arcade ? (run.arcade == 2 ? "Arcade 5-Lane" : "Arcade 4-Lane") : part_name(run.part), diff_name(run.diff));
    font_draw_fit(res.ui, t, SCREEN_W - 24, 30, 20, 520, RGBA(220, 215, 205, 255), ALIGN_RIGHT);
    snprintf(t, sizeof(t), "%d", run.stars);
    font_draw_shadow(res.title, t, SCREEN_W - 50, 56, 34, RGBA(255, 215, 80, 255), ALIGN_RIGHT);
    gfx_sprite(atlas_get(res.hud, "hud_star_gold"), SCREEN_W - 44, 60, 28, 28, WHITE);
    // the run's road: five sets, three songs each, where you are
    for (int st = 0; st < RUN_SETS; st++)
        for (int sg = 0; sg < 3; sg++) {
            float x = 30 + st * 92 + sg * 26, y = 72;
            bool done = st < run.set || (st == run.set && sg < run.song), now = st == run.set && sg == run.song;
            uint32_t c = done ? RGBA(255, 200, 70, 255) : now ? WHITE : RGBA(80, 80, 88, 255);
            float r = sg == 2 ? 11 : 7;
            gfx_rect(x - r, y - r, r * 2, r * 2, c);
            if (sg == 2)
                gfx_rect(x - r + 3, y - r + 3, r * 2 - 6, r * 2 - 6, now ? RGBA(200, 40, 30, 255) : RGBA(30, 30, 34, 255));
        }
}

static void rogue_screen(void)
{
    gfx_begin(0, 0, 0);
    gfx_2d();
    menu_back(RGBA(150, 150, 150, 255));
    banner("TOUR");
    char t[200];
    if (run.view == 2 || run.view == 4) {
        // setting a run up: the Tour Size, the instrument, the difficulty, then the Signature from three
        static const char * const step_title[4] = {"Tour Size", "Instrument", "Difficulty", "Signature pedal"};
        int step = run.view == 4 ? 3 : run.setup_step;
        int n = step == 0 ? 4 : step == 1 ? PART_COUNT + 2 : step == 2 ? DIFF_COUNT : 3;
        if (repeat & (BTN_UP | BTN_DOWN)) {
            run.row = (run.row + (repeat & BTN_UP ? n - 1 : 1)) % n;
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            if (step == 0) {
                go(S_MAIN);
                gfx_end();
                return;
            }
            run.view = 2;
            run.setup_step = step - 1;
            run.row = 0;
        } else if (pressed & BTN_CROSS) {
            ui_sound(SND_UI_SELECT);
            if (step == 0)
                run.size = run.row, run.setup_step = 1, run.row = 0;
            else if (step == 1) {
                run.arcade = run.row >= PART_COUNT ? run.row - PART_COUNT + 1 : 0;
                run.part = run.row < PART_COUNT ? run.row : PART_GUITAR;
                run.setup_step = 2, run.row = 3;
            } else if (step == 2) {
                run.diff = run.row;
                run.seed = (uint32_t)(plat_now_us() & 0xffffffff) | 1;
                for (int k = 0; k < 3; k++) {
                    int pd;
                    do
                        pd = (int)(run_rand() % RP_COUNT);
                    while ((k > 0 && pd == run.sig[0]) || (k > 1 && pd == run.sig[1]));
                    run.sig[k] = pd;
                }
                run.view = 4, run.row = 0;
            } else {
                int keep_size = run.size, keep_part = run.part, keep_diff = run.diff, keep_arc = run.arcade, sig = run.sig[run.row];
                uint32_t seed = run.seed;
                memset(&run, 0, sizeof(run));
                run.size = keep_size, run.part = keep_part, run.diff = keep_diff, run.arcade = keep_arc, run.seed = seed;
                for (int k = 0; k < RUN_SLOTS; k++)
                    run.pedal[k] = -1;
                run.pedal[0] = sig;
                run.stars = 6;
                run.cons[0] = run.size == 0 ? 1 : 0;      // (Debut Act: an Encore Shield to start)
                run.on = true;
                run_deal();
                run_restock();
                runrec_io(false);
                runrec.runs[run.size & 3]++;
                runrec_io(true);
                run.view = 0, run.row = 0;
                run_save();
            }
        }
        panel(150, 110, 660, 360);
        font_draw_shadow(res.title, step_title[step], SCREEN_W / 2, 122, 34, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        static const char * const size_what[4] = {"The crowd's patient, goals are easy, an Encore Shield to start",
                                                  "Bosses bring a debuff, the crowd turns 15% faster",
                                                  "Every song a debuff, bosses two, the crowd 30% faster",
                                                  "Bosses three debuffs, Sudden Death from the start, the crowd 50% faster"};
        for (int i = 0; i < n && i < 9; i++) {
            float y = 172 + i * (step == 1 ? 30 : 40);
            bool on = i == run.row;
            if (on)
                select_bar(180, y - 4, 600, step == 1 ? 28 : 36, WHITE);
            const char * label = "";
            char lb[96];
            if (step == 0)
                label = rsize_name[i];
            else if (step == 1)
                label = i < PART_COUNT ? part_name(i) : i == PART_COUNT ? "Arcade 4-Lane" : "Arcade 5-Lane";
            else if (step == 2)
                label = diff_name(i);
            else {
                snprintf(lb, sizeof(lb), "%s", rpedal[run.sig[i]].name);
                label = lb;
            }
            font_draw_fit(res.ui, label, 200, y, step == 1 ? 22 : 26, 240, on ? RGBA(255, 240, 200, 255) : RGBA(220, 215, 205, 255), ALIGN_LEFT);
            if (step == 0) {
                font_draw_fit(res.ui, size_what[i], 440, y + 6, 15, 330, RGBA(190, 185, 175, 255), ALIGN_LEFT);
                if (runrec.runs[i]) {
                    snprintf(lb, sizeof(lb), "best: %d of 15 songs   %d finished   %d runs", runrec.best[i], runrec.wins[i], runrec.runs[i]);
                    font_draw_fit(res.ui, lb, 440, y + 22, 12, 330, runrec.wins[i] ? RGBA(255, 215, 90, 255) : RGBA(150, 150, 155, 255), ALIGN_LEFT);
                }
            }
            if (step == 3) {
                snprintf(t, sizeof(t), "%s%s%s", rpedal[run.sig[i]].up, rpedal[run.sig[i]].down[0] ? ", but " : "", rpedal[run.sig[i]].down);
                font_draw_fit(res.ui, t, 420, y + 6, 15, 350, RGBA(190, 185, 175, 255), ALIGN_LEFT);
            }
        }
        if (step == 3)
            font_draw(res.ui, "Your Signature: kept the whole run, never sold", SCREEN_W / 2, 440, 17, RGBA(255, 210, 120, 255), ALIGN_CENTER);
        static const char * help[] = {"btn_cross", "Pick", "btn_circle", "Back"};
        help_bar(help, 4);
        gfx_end();
        return;
    }
    if (run.view == 3) {
        // the run's over: won or lost, what it came to
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
            ui_sound(SND_UI_SELECT);
            run.view = 2, run.setup_step = 0, run.row = 0;
            run.on = false;
            run_save();
        }
        panel(180, 120, 600, 330);
        font_draw_shadow(res.title, run.won ? "TOUR COMPLETE!" : "TOUR OVER", SCREEN_W / 2, 140, 48,
                         run.won ? RGBA(255, 215, 80, 255) : RGBA(255, 110, 90, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, run.last, SCREEN_W / 2, 210, 20, 540, RGBA(225, 220, 210, 255), ALIGN_CENTER);
        snprintf(t, sizeof(t), "%s  -  %d songs played  -  %d stars earned", rsize_name[run.size], run.set * 3 + run.song,
                 run.earned);
        font_draw_fit(res.ui, t, SCREEN_W / 2, 250, 20, 540, WHITE, ALIGN_CENTER);
        snprintf(t, sizeof(t), "Best score on the road: %d", run.best_score);
        font_draw(res.ui, t, SCREEN_W / 2, 282, 20, RGBA(255, 220, 150, 255), ALIGN_CENTER);
        font_draw(res.ui, "X: a new tour", SCREEN_W / 2, 400, 20, RGBA(190, 185, 175, 255), ALIGN_CENTER);
        gfx_end();
        return;
    }
    run_header();
    if (run.view == 1) {
        // the store: three pedals, a consumable, selling; X buys, Square sells the pedal in the slot picked
        int n = 5;      // 3 pedals, the consumable, "on to the next song"
        if (repeat & (BTN_UP | BTN_DOWN)) {
            run.row = (run.row + (repeat & BTN_UP ? n - 1 : 1)) % n;
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CROSS) {
            if (run.row == 4 || (pressed & 0)) {
                ui_sound(SND_UI_SELECT);
                run.shop = false, run.view = 0, run.row = 0;
                run_save();
            } else if (run.row < 3 && run.offer[run.row] >= 0) {
                int pd = run.offer[run.row], slot = -1;
                for (int k = 1; k < RUN_SLOTS && slot < 0; k++)
                    if (run.pedal[k] < 0)
                        slot = k;
                if (run.stars < rpedal[pd].cost)
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else if (slot < 0)
                    say("Your pedalboard's full: sell one first (Square)"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= rpedal[pd].cost;
                    run.pedal[slot] = pd;
                    run.offer[run.row] = -1;
                    ui_sound(SND_UI_SELECT);
                    run_save();
                }
            } else if (run.row == 3 && run.offer_cons >= 0) {
                int c = run.offer_cons;
                if (run.stars < rcons[c].cost)
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= rcons[c].cost;
                    if (c == 1)
                        run_deal();     // (Reroll: used at once on the next song's tracks)
                    else if (c == 2)
                        run.hype = 1;
                    else
                        run.cons[c]++;
                    run.offer_cons = -1;
                    ui_sound(SND_UI_SELECT);
                    run_save();
                }
            }
        }
        if (pressed & BTN_SQUARE) {
            // sell the last bought pedal for half its price (never the Signature)
            for (int k = RUN_SLOTS - 1; k >= 1; k--)
                if (run.pedal[k] >= 0) {
                    run.stars += rpedal[run.pedal[k]].cost / 2;
                    snprintf(t, sizeof(t), "Sold %s for %d stars", rpedal[run.pedal[k]].name, rpedal[run.pedal[k]].cost / 2);
                    say(t);
                    run.pedal[k] = -1;
                    run_save();
                    break;
                }
        }
        if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            run.shop = false, run.view = 0, run.row = 0;
            run_save();
        }
        panel(24, 110, 560, 360);
        font_draw_shadow(res.title, "TOUR STORE", 304, 118, 32, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        if (run.last[0])
            font_draw_fit(res.ui, run.last, 304, 152, 16, 520, RGBA(150, 230, 150, 255), ALIGN_CENTER);
        for (int i = 0; i < n; i++) {
            float y = 180 + i * 54;
            bool on = i == run.row;
            if (on)
                select_bar(40, y - 4, 528, 48, WHITE);
            if (i < 3) {
                int pd = run.offer[i];
                if (pd < 0) {
                    font_draw(res.ui, "sold", 60, y + 8, 20, RGBA(120, 120, 125, 255), ALIGN_LEFT);
                    continue;
                }
                font_draw_fit(res.ui, rpedal[pd].name, 60, y, 22, 300, on ? RGBA(255, 240, 200, 255) : WHITE, ALIGN_LEFT);
                snprintf(t, sizeof(t), "%s%s%s", rpedal[pd].up, rpedal[pd].down[0] ? ", but " : "", rpedal[pd].down);
                font_draw_fit(res.ui, t, 60, y + 24, 14, 420, RGBA(190, 190, 195, 255), ALIGN_LEFT);
                snprintf(t, sizeof(t), "%d", rpedal[pd].cost);
                font_draw(res.ui, t, 540, y + 8, 22, run.stars >= rpedal[pd].cost ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
            } else if (i == 3) {
                int c = run.offer_cons;
                if (c < 0) {
                    font_draw(res.ui, "sold", 60, y + 8, 20, RGBA(120, 120, 125, 255), ALIGN_LEFT);
                    continue;
                }
                font_draw_fit(res.ui, rcons[c].name, 60, y, 22, 300, on ? RGBA(255, 240, 200, 255) : RGBA(180, 230, 255, 255), ALIGN_LEFT);
                font_draw_fit(res.ui, rcons[c].what, 60, y + 24, 14, 420, RGBA(190, 190, 195, 255), ALIGN_LEFT);
                snprintf(t, sizeof(t), "%d", rcons[c].cost);
                font_draw(res.ui, t, 540, y + 8, 22, run.stars >= rcons[c].cost ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
            } else
                font_draw_shadow(res.title, "ON TO THE NEXT SONG", 304, y + 6, 26, on ? WHITE : RGBA(220, 215, 205, 255), ALIGN_CENTER);
        }
        run_draw_pedals(610, 110);
        static const char * help[] = {"btn_cross", "Buy", "btn_square", "Sell a pedal", "btn_circle", "Leave the store"};
        help_bar(help, 6);
        gfx_end();
        return;
    }
    // the hub: the next song's three tracks, its debuffs and its Crowd Goal
    if (repeat & (BTN_UP | BTN_DOWN)) {
        run.row = (run.row + (repeat & BTN_UP ? 2 : 1)) % 3;
        ui_sound(SND_UI_MOVE);
    }
    if (pressed & BTN_CIRCLE) {
        ui_sound(SND_UI_BACK);
        run_save();
        go(S_MAIN);
        gfx_end();
        return;
    }
    if (pressed & BTN_TRIANGLE) {
        ui_sound(SND_UI_SELECT);
        run.view = 1, run.row = 0;
    }
    bool boss = run.song == 2;
    snprintf(t, sizeof(t), "SET %d  -  %s", run.set + 1, boss ? "BOSS SONG" : run.song ? "SONG 2" : "SONG 1");
    font_draw_shadow(res.title, t, 304, 108, 30, boss ? RGBA(255, 110, 90, 255) : RGBA(255, 220, 140, 255), ALIGN_CENTER);
    if (run.last[0])
        font_draw_fit(res.ui, run.last, 304, 142, 16, 540, RGBA(150, 230, 150, 255), ALIGN_CENTER);
    font_draw(res.ui, "CHOOSE YOUR NEXT TRACK", 40, 166, 18, RGBA(200, 195, 185, 255), ALIGN_LEFT);
    for (int k = 0; k < 3; k++) {
        float y = 192 + k * 66;
        bool on = k == run.row;
        int idx = songs_find(run.choice[k]);
        const Song * s = idx >= 0 ? songs_get(idx) : NULL;
        tap_item(30, y, 548, 60, k - run.row);
        if (on)
            select_bar(30, y, 548, 60, WHITE);
        else
            gfx_rect(30, y, 548, 60, RGBA(0, 0, 0, 120));
        if (!s) {
            font_draw(res.ui, "-", 60, y + 18, 22, RGBA(150, 150, 150, 255), ALIGN_LEFT);
            continue;
        }
        Tex * th = thumb_get(s);
        gfx_rect(38, y + 6, 48, 48, RGBA(0, 0, 0, 160));
        if (th)
            gfx_sprite(&(Sprite){th, 0, 0, 1, 1, 44, 44}, 38, y + 6, 48, 48, WHITE);
        char up[128];
        upper(up, sizeof(up), s->name);
        font_draw_fit(res.title, up, 98, y + 6, 26, 460, on ? WHITE : RGBA(230, 225, 215, 255), ALIGN_LEFT);
        font_draw_fit(res.ui, s->artist, 100, y + 34, 18, 460, on ? RGBA(255, 220, 150, 255) : RGBA(170, 170, 175, 255), ALIGN_LEFT);
    }
    // the debuffs and the goal
    float y = 396;
    if (run.ndebuff) {
        char db[160] = "";
        for (int k = 0; k < run.ndebuff; k++) {
            size_t l = strlen(db);
            snprintf(db + l, sizeof(db) - l, "%s%s", k ? ", " : "", rdebuff[run.debuff[k]]);
        }
        snprintf(t, sizeof(t), "%s: %s", boss ? "Boss debuffs" : "Debuff", db);
        font_draw_fit(res.ui, t, 40, y, 18, 540, RGBA(255, 130, 110, 255), ALIGN_LEFT);
        y += 24;
    }
    char goal[64];
    run_goal_text(goal, sizeof(goal));
    snprintf(t, sizeof(t), "Crowd Goal: %s  (+%d stars)", goal, 3 + run.size / 2);
    font_draw_fit(res.ui, t, 40, y, 18, 540, RGBA(150, 220, 255, 255), ALIGN_LEFT);
    if (run.cons[0] || run.hype) {
        snprintf(t, sizeof(t), "%s%s%s", run.cons[0] ? "Encore Shield ready" : "", run.cons[0] && run.hype ? "   " : "",
                 run.hype ? "Hype: full Star Power" : "");
        font_draw_fit(res.ui, t, 40, y + 24, 16, 540, RGBA(255, 215, 120, 255), ALIGN_LEFT);
    }
    run_draw_pedals(610, 110);
    static const char * help[] = {"btn_cross", "Play", "btn_up", "Choose", "btn_triangle", "Store", "btn_circle", "Save and leave"};
    help_bar(help, 8);
    gfx_end();
    if ((pressed & BTN_CROSS) && run.choice[run.row][0]) {
        ui_sound(SND_UI_SELECT);
        run_start_song(run.row);
    }
}
