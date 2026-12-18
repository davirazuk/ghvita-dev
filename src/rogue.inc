// TOUR, a run (included by main.c): Stage Tour's roguelite, made harder and wider. Fifteen songs in five sets of
// three, the third of each set a boss with its debuffs; one song failed ends the run. Stars from each song and its
// Crowd Goal buy pedals (an upside and a downside each) and consumables in the store after every song. You start with
// a Signature pedal picked from three, kept all run. Any instrument (drums, vocals, Arcade too), any difficulty; the
// Tour Size sets the goals, how fast the crowd turns and how many debuffs a boss brings - and from Professional up
// every song has one. The run is saved after each step (<player>/run.txt): quit and come back to it.
// (Stage Tour's own, its reviews: too easy at the start, too few modifiers, dull early effects, no drums or vocals.)

enum { RP_COUNT = 18, RC_COUNT = 4, RD_COUNT = 6, RUN_SLOTS = 4, RUN_SETS = 5 };
static const struct {
    const char * name, * up, * down;
    int cost;
} rpedal[RP_COUNT] = {
    {"Overdrive", "+35% score", "the crowd turns 30% faster", 16},
    {"Compressor", "misses cost half as much crowd", "-15% score", 14},
    {"Fuzz", "Star Power fills 60% faster", "a 10% tighter timing window", 14},
    {"Wah", "the multiplier goes one higher", "misses cost double", 18},
    {"Delay", "every song starts with half a Star Power bar", "-10% score", 12},
    {"Chorus", "held notes score triple", "hits win the crowd 40% slower", 12},
    {"Tuner", "a 25% wider timing window", "-20% score", 14},
    {"Noise Gate", "stray presses never break the streak", "-10% score", 12},
    {"Phaser", "hits win the crowd twice as fast", "Star Power fills half as fast", 12},
    {"Octave", "+70% score", "the multiplier tops out one lower", 18},
    {"Reverb", "misses cost 25% less crowd", "", 20},
    {"Big Muff", "+20% score", "", 20},
    {"Talk Box", "Star Power fills 30% faster", "", 18},
    {"Looper", "+1 multiplier", "the crowd turns 20% faster", 16},
    {"Metronome", "a 15% wider timing window", "-5% score", 10},
    {"Sustainer", "held notes score double, Star Power fills 20% faster", "", 18},
    {"Booster", "hits win the crowd 50% faster", "-5% score", 12},
    {"Feedback", "double score", "the crowd turns twice as fast", 22},
};
static const struct {
    const char * name, * what;
    int cost;
} rcons[RC_COUNT] = {
    {"Encore Shield", "a failed song counts as played (0 stars), once", 12},
    {"Reroll", "three new tracks to choose from", 6},
    {"Hype", "the next song starts with a full Star Power bar", 8},
    {"Second Wind", "mid-song, from the pause menu: the crowd back at full", 14},
};
static const char * const rdebuff[RD_COUNT] = {"Hyperspeed", "Hard Rock meter", "Lefty flip", "Vanishing notes", "Fast song (110%)",
                                               "Sudden Death"};
static const char * const rsize_name[4] = {"Debut Act (easy)", "Skilled (normal)", "Professional (hard)", "Stage Legend (brutal)"};

static struct {
    bool on;                    // a run under way (saved)
    int size, part, diff, arcade;   // arcade: 0 off, 1 4-Lane, 2 5-Lane
    int set, song;              // 0..4, 0..2
    int stars, earned, best_score;
    long score_total;           // every song's score on the run
    int pedal[RUN_SLOTS];       // -1 empty; [0] the Signature, never sold
    int plevel[RUN_SLOTS];      // each pedal's level, 1..3 (0 read as 1): +10% score and crowd a level past the first
    int cons[RC_COUNT];         // how many of each
    char choice[3][200];        // the three tracks offered (folders)
    int debuff[3], ndebuff;     // this song's
    int goal[3];                // the three Crowd Goals (game.c's kinds: streak, notes, phrases, Star Power notes,
    float share[3];             // score without Star Power, misses) and their share of the song
    int offer[3], offer_cons;   // the store's
    int shop;                    // after a song: the store's up
    int hype;                   // the next song starts with full Star Power
    int view;                   // 0 hub, 1 store, 2 setup, 3 over, 4 signature pick
    int setup_step, row, sig[3];
    bool won, playing;
    bool endless;               // past the fifteenth song: touring on, set after set, till one's failed
    int reward_pedal;           // a set cleared: the free pedal on offer with the reward (view 5), -1 none
    // the last song's breakdown (view 6), Stage Tour's: its goals and how they went, the stars it made and from what
    char res_goal[3][80];
    int res_met, res_perf, res_goals, res_boss, res_prev, res_score, res_next_view;
    long res_prev_score;
    char res_song[120];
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
    fprintf(f, "%d %d %d %d %d %d %d %d %d %d %u %d %d %d\n", run.on, run.size, run.part, run.diff, run.arcade, run.set, run.song,
            run.stars, run.earned, run.best_score, run.seed, run.view == 5 || (run.view == 6 && run.res_next_view == 5) ? 2 : run.shop, run.hype, run.reward_pedal);
    fprintf(f, "%d %d %d %d %d %d %d %d\n", run.pedal[0], run.pedal[1], run.pedal[2], run.pedal[3], run.cons[0], run.cons[1], run.cons[2],
            run.cons[3]);
    fprintf(f, "%d %d %d %d\n", run.plevel[0], run.plevel[1], run.plevel[2], run.plevel[3]);
    fprintf(f, "%d %d %d %d %d %d %d %d %d %d %d\n", run.offer[0], run.offer[1], run.offer[2], run.offer_cons, run.goal[0],
            run.goal[1], run.goal[2], (int)(run.share[0] * 1000), (int)(run.share[1] * 1000), (int)(run.share[2] * 1000), run.ndebuff);
    fprintf(f, "%d %d %d %ld %d\n", run.debuff[0], run.debuff[1], run.debuff[2], run.score_total, run.endless);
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
    int on = 0, shop = 0, sh[3] = {0, 0, 0};
    bool ok = fscanf(f, "%d %d %d %d %d %d %d %d %d %d %u %d %d %d", &on, &run.size, &run.part, &run.diff, &run.arcade, &run.set,
                     &run.song, &run.stars, &run.earned, &run.best_score, &run.seed, &shop, &run.hype, &run.reward_pedal) == 14 &&
              fscanf(f, "%d %d %d %d %d %d %d %d", &run.pedal[0], &run.pedal[1], &run.pedal[2], &run.pedal[3], &run.cons[0],
                     &run.cons[1], &run.cons[2], &run.cons[3]) == 8 &&
              fscanf(f, "%d %d %d %d", &run.plevel[0], &run.plevel[1], &run.plevel[2], &run.plevel[3]) == 4 &&
              fscanf(f, "%d %d %d %d %d %d %d %d %d %d %d", &run.offer[0], &run.offer[1], &run.offer[2], &run.offer_cons, &run.goal[0],
                     &run.goal[1], &run.goal[2], &sh[0], &sh[1], &sh[2], &run.ndebuff) == 11 &&
              fscanf(f, "%d %d %d", &run.debuff[0], &run.debuff[1], &run.debuff[2]) == 3;
    if (ok && fscanf(f, "%ld", &run.score_total) != 1)
        run.score_total = 0;            // (a run saved before the tour's score was kept)
    int endless = 0;
    if (ok && fscanf(f, "%d", &endless) == 1)
        run.endless = endless != 0;
    if (ok) {
        int ch;
        while ((ch = fgetc(f)) != EOF && ch != '\n')
            ;
    }
    for (int k = 0; ok && k < 3; k++) {
        if (!fgets(run.choice[k], sizeof(run.choice[k]), f))
            ok = false;
        else
            run.choice[k][strcspn(run.choice[k], "\r\n")] = 0;
    }
    fclose(f);
    for (int k = 0; k < 3; k++)
        run.share[k] = sh[k] / 1000.0f;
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

// what the store asks, rising 15% a set (Endless keeps the stars worth something)
static int run_price(int base)
{
    return base * (100 + run.set * 15) / 100;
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
    if (run.endless && run.set >= RUN_SETS)
        run.ndebuff = run.ndebuff + 1 + (run.set - RUN_SETS) / 2 > 3 ? 3 : run.ndebuff + 1 + (run.set - RUN_SETS) / 2;   // (on the road for good: more each two sets)
    if (run.size == 0 && boss && run.set == 0)
        run.ndebuff = 0;                // (the very first boss of an easy run: a fair start)
    for (int k = 0; k < run.ndebuff; k++) {
        int d;
        do
            d = (int)(run_rand() % (run.size >= 2 || run.set >= 3 ? RD_COUNT : RD_COUNT - 1));   // (Sudden Death: later, harder)
        while ((k > 0 && d == run.debuff[0]) || (k > 1 && d == run.debuff[1]));
        run.debuff[k] = d;
    }
    // three Crowd Goals, each its own kind, stricter with the size and the set (Stage Tour's: three a song, 5 stars each)
    float hard = 0.06f * run.size + 0.02f * run.set;
    for (int k = 0; k < 3; k++) {
        int kind, tries = 0;
        do
            kind = (int)(run_rand() % 6);
        while (((k > 0 && kind == run.goal[0]) || (k > 1 && kind == run.goal[1])) && ++tries < 30);
        run.goal[k] = kind;
        switch (kind) {
        case 0: run.share[k] = 0.18f + hard; break;           // a streak of this share of the notes
        case 1: run.share[k] = 0.84f + hard * 0.5f; break;    // notes hit
        case 2: run.share[k] = 0.5f + hard; break;            // phrases finished
        case 3: run.share[k] = 0.7f + hard; break;            // notes in phrases hit
        case 4: run.share[k] = 0.35f + hard; break;           // score without Star Power, of the base
        default: run.share[k] = (float)(run.size >= 3 ? 4 : run.size == 2 ? 7 : 12) - run.set; break;   // misses at most
        }
        if (run.share[k] > 0.97f && kind != 5)
            run.share[k] = 0.97f;
        if (kind == 5 && run.share[k] < 2)
            run.share[k] = 2;
    }
}

static void run_goal_text(int k, char * t, size_t n)
{
    int pct = (int)(run.share[k] * 100 + 0.5f);
    switch (run.goal[k]) {
    case 0: snprintf(t, n, "A streak of %d%% of the song's notes", pct); break;
    case 1: snprintf(t, n, "Hit %d%% of the notes", pct); break;
    case 2: snprintf(t, n, "Finish %d%% of the Star Power phrases", pct); break;
    case 3: snprintf(t, n, "Hit %d%% of the Star Power notes", pct); break;
    case 4: snprintf(t, n, "Score %d%% of the base without Star Power", pct); break;
    default: snprintf(t, n, "No more than %d misses", (int)run.share[k]); break;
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
        case 13: m.mult_bonus += 1, m.rock_loss_k *= 1.2f; break;
        case 14: m.window_k *= 1.15f, m.score_k *= 0.95f; break;
        case 15: m.sus_k *= 2, m.sp_gain_k *= 1.2f; break;
        case 16: m.rock_gain_k *= 1.5f, m.score_k *= 0.95f; break;
        case 17: m.score_k *= 2, m.rock_loss_k *= 2; break;
        default: break;
        }
    for (int k = 0; k < RUN_SLOTS; k++)
        if (run.pedal[k] >= 0 && run.plevel[k] > 1) {
            float up = 1 + 0.1f * (run.plevel[k] - 1);
            m.score_k *= up, m.rock_gain_k *= up;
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
    game_set_goals(0, NULL, NULL, NULL, NULL);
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
        if (run.endless)
            snprintf(where, sizeof(where), "ENDLESS SHOW %d  -  CROWD GOALS", run.set * 3 + run.song + 1);
        else
            snprintf(where, sizeof(where), "SHOW %d/15  -  CROWD GOALS", run.set * 3 + run.song + 1);
        game_set_goals(3, run.goal, run.share, card, where);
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
    int met_mask = rogue_on ? game_goals_met() : 0;     // (before the goals are taken off)
    for (int k = 0; k < 3; k++)
        if (rogue_on)
            game_goal_text(k, run.res_goal[k], sizeof(run.res_goal[k]));
    {
        const Song * cs = songs_get(sel);
        snprintf(run.res_song, sizeof(run.res_song), "%s - %s", cs ? cs->name : "", cs ? cs->artist : "");
    }
    run.res_prev = run.stars;
    run.res_prev_score = run.score_total;
    run.res_score = r->score;
    run_unapply();
    rogue_on = false;
    run.playing = false;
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
    // Stage Tour's sums: the performance (two a star), five a goal met
    int perf = r->failed ? 0 : (r->stars > 5 ? 5 : r->stars) * 2 + (r->stars >= 6 ? 2 : 0);
    int goals = r->failed ? 0 : __builtin_popcount(met_mask & 7);
    int boss = r->failed ? 0 : run.ndebuff * 2;          // (each debuff survived: two stars)
    run.stars += perf + goals * 5 + boss;
    run.earned += perf + goals * 5 + boss;
    run.res_met = met_mask, run.res_perf = perf, run.res_goals = goals * 5, run.res_boss = boss;
    run.score_total += r->score;
    if (r->score > run.best_score)
        run.best_score = r->score;
    if (!run.last[0] || !strstr(run.last, "Shield"))
        snprintf(run.last, sizeof(run.last), "Performance +%d   Crowd Goals %d/3 +%d%s   =  +%d stars", perf, goals, goals * 5,
                 boss ? "   Boss debuffs" : "", perf + goals * 5 + boss);
    else
        run.last[0] = 0;
    bool set_done = false;
    if (++run.song >= 3) {
        run.song = 0;
        set_done = true;
        if (++run.set >= RUN_SETS && !run.endless) {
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
    if (set_done) {
        // the boss beaten: a reward first, picked from three (a pedal for nothing, stars, a shield)
        int tries = 0;
        do
            run.reward_pedal = (int)(run_rand() % RP_COUNT);
        while (run_owns(run.reward_pedal) && ++tries < 40);
        run.view = 5;
    }
    run.res_next_view = run.view;
    run.view = 6;                       // (the song's breakdown first)
    run_save();
}

// a song's intensity on a part, Stage Tour's five: density, peak, long notes, chords, rhythms (0..1 each) and a
// rating out of 10; worked out once a song (its chart read)
static bool song_radar(const Song * s, int part, int diff, float out[5], float * rating)
{
    static char for_folder[3][200];
    static float cache[3][6];
    static int slot_next;
    for (int k = 0; k < 3; k++)
        if (!strcmp(for_folder[k], s->folder)) {
            memcpy(out, cache[k], sizeof(float) * 5);
            *rating = cache[k][5];
            return true;
        }
    char path[600];
    snprintf(path, sizeof(path), "%s/notes.vhc", s->folder);
    Chart * c = chart_load(path);
    if (!c)
        return false;
    const Part * pt = chart_part(c, part, diff);
    for (int p = 0; !pt && p < PART_COUNT; p++)
        pt = chart_part(c, p, diff);
    if (!pt || pt->note_count < 8) {
        chart_free(c);
        return false;
    }
    int n = pt->note_count, longs = 0, chords = 0, peak = 0;
    double t0 = pt->notes[0].time / 1e6, t1 = pt->notes[n - 1].time / 1e6, gsum = 0, gsq = 0;
    for (int i = 0, j = 0; i < n; i++) {
        longs += pt->notes[i].len > 0;
        chords += __builtin_popcount(pt->notes[i].frets & 0x1f) > 1;
        while (pt->notes[i].time - pt->notes[j].time > 2000000)
            j++;
        peak = i - j + 1 > peak ? i - j + 1 : peak;
        if (i) {
            double g = (pt->notes[i].time - pt->notes[i - 1].time) / 1e6;
            gsum += g, gsq += g * g;
        }
    }
    double len = t1 - t0 > 1 ? t1 - t0 : 1, mg = gsum / (n - 1), sd = sqrt(fmax(0, gsq / (n - 1) - mg * mg));
    float v[5] = {(float)fmin(1, n / len / 9.0), (float)fmin(1, peak / 2.0 / 16.0), (float)fmin(1, longs * 2.5 / n),
                  (float)fmin(1, chords * 2.0 / n), (float)fmin(1, sd / (mg + 1e-6) / 1.6)};
    float r = (v[0] * 0.35f + v[1] * 0.3f + v[2] * 0.1f + v[3] * 0.15f + v[4] * 0.1f) * 10;
    chart_free(c);
    int k = slot_next++ % 3;
    snprintf(for_folder[k], sizeof(for_folder[k]), "%s", s->folder);
    memcpy(cache[k], v, sizeof(v));
    cache[k][5] = r;
    memcpy(out, v, sizeof(v));
    *rating = r;
    return true;
}

static void draw_radar(float cx, float cy, float rad, const float v[5])
{
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int ring = 1; ring >= 0; ring--)
        for (int k = 0; k < 5; k++) {
            float a0 = -1.5708f + k * 1.2566f, a1 = -1.5708f + (k + 1) * 1.2566f, rr = ring ? rad : rad * 0.5f;
            uint32_t c = ring ? RGBA(255, 255, 255, 40) : RGBA(255, 255, 255, 20);
            const float q[4][3] = {{cx, cy, 0}, {cx + cosf(a0) * rr, cy + sinf(a0) * rr, 0}, {cx + cosf(a1) * rr, cy + sinf(a1) * rr, 0}, {cx, cy, 0}};
            const uint32_t cc[4] = {c, c, c, c};
            gfx_quad(q, uv, cc);
        }
    for (int k = 0; k < 5; k++) {
        int k2 = (k + 1) % 5;
        float a0 = -1.5708f + k * 1.2566f, a1 = -1.5708f + k2 * 1.2566f;
        float r0 = rad * (0.12f + 0.88f * v[k]), r1 = rad * (0.12f + 0.88f * v[k2]);
        uint32_t c = RGBA(120, 190, 255, 190);
        const float q[4][3] = {{cx, cy, 0}, {cx + cosf(a0) * r0, cy + sinf(a0) * r0, 0}, {cx + cosf(a1) * r1, cy + sinf(a1) * r1, 0}, {cx, cy, 0}};
        const uint32_t cc[4] = {c, c, c, c};
        gfx_quad(q, uv, cc);
    }
}

// the pause menu's Second Wind: there's one to use on this run's song
static bool run_wind_ready(void)
{
    return rogue_on && run.cons[3] > 0;
}

static void run_wind_use(void)
{
    if (!run_wind_ready())
        return;
    run.cons[3]--;
    game_crowd_refill();
    run_save();
}

static void rogue_enter(void)
{
    if (!songs_count()) {
        go(S_EMPTY);
        return;
    }
#ifndef __vita__
    if (getenv("GHV_RUNSIM")) {
        // tests: a whole run and five Endless sets, each song a 5-star pass, through the run's own steps
        memset(&run, 0, sizeof(run));
        for (int k = 0; k < RUN_SLOTS; k++)
            run.pedal[k] = -1;
        run.size = 2, run.part = PART_GUITAR, run.diff = 3, run.seed = 12345, run.stars = 10, run.on = true;
        run.pedal[0] = 3;
        run_deal();
        run_restock();
        for (int song = 0; song < 30 && run.on; song++) {
            Result r;
            memset(&r, 0, sizeof(r));
            r.stars = 5, r.score = 100000 + song, r.notes_hit = r.notes_total = 500, r.best_streak = 500;
            run_after(&r);
            plat_log("runsim song %d: set %d song %d view %d stars %d debuffs %d endless %d on %d won %d | %s", song, run.set,
                     run.song, run.view, run.stars, run.ndebuff, run.endless, run.on, run.won, run.last);
            if (run.view == 3 && run.won) {
                run.on = true, run.endless = true, run.won = false;     // (X on the finish: Endless)
                run_deal();
                run_restock();
            }
        }
        exit(0);
    }
#endif
    run_load();
    runrec_io(false);
    run.view = run.on ? (run.shop == 2 ? 5 : run.shop ? 1 : 0) : 2;
    run.setup_step = 0;
    run.row = 0;
    tour_on = false;
    go(S_ROGUE);
}

// ---------------------------------------------------------------------------------------------- the run's screens

// the run's cards: dark, rounded, a soft shadow; the chosen one lifted, lit and edged in Stage Dive's gold
static void run_card(float x, float y, float w, float h, bool on)
{
    if (on) {
        float b = 0.85f + 0.15f * sinf((float)now_s * 4);
        gfx_card(x, y - 2, w, h, 8, RGBA(70, 52, 30, 245), RGBA(40, 26, 18, 245), RGBA(255, 200, 80, (int)(255 * b)));
        gfx_round_rect(x + 2, y, 5, h - 4, 2, RGBA(255, 215, 110, 255), RGBA(230, 120, 40, 255));
    } else
        gfx_card(x, y, w, h, 8, RGBA(30, 30, 36, 232), RGBA(16, 16, 20, 232), RGBA(255, 255, 255, 28));
}

// a pedal's badge: a round icon in its kind's colour (score red, crowd green, Star Power blue, timing violet, risk
// orange) with its initial
static void run_badge(float cx, float cy, float r, int pd)
{
    static const uint32_t kind[RP_COUNT] = {
        RGBA(230, 70, 60, 255), RGBA(80, 200, 110, 255), RGBA(80, 160, 255, 255), RGBA(240, 140, 40, 255), RGBA(80, 160, 255, 255),
        RGBA(230, 70, 60, 255), RGBA(170, 110, 240, 255), RGBA(170, 110, 240, 255), RGBA(80, 200, 110, 255), RGBA(240, 140, 40, 255),
        RGBA(80, 200, 110, 255), RGBA(230, 70, 60, 255), RGBA(80, 160, 255, 255), RGBA(240, 140, 40, 255), RGBA(170, 110, 240, 255),
        RGBA(80, 160, 255, 255), RGBA(80, 200, 110, 255), RGBA(240, 140, 40, 255)};
    uint32_t c = pd >= 0 && pd < RP_COUNT ? kind[pd] : RGBA(90, 90, 96, 255);
    gfx_round_rect(cx - r - 1, cy - r - 1, r * 2 + 2, r * 2 + 2, r + 1, RGBA(255, 255, 255, 90), RGBA(0, 0, 0, 120));
    gfx_round_rect(cx - r, cy - r, r * 2, r * 2, r, c, RGBA((c & 255) / 2, (c >> 8 & 255) / 2, (c >> 16 & 255) / 2, 255));
    char in[2] = {pd >= 0 ? rpedal[pd].name[0] : '+', 0};
    font_draw_shadow(res.title, in, cx, cy - r * 0.75f, r * 1.5f, WHITE, ALIGN_CENTER);
}

static void run_draw_pedals(float x, float y)
{
    font_draw(res.ui, "PEDALS", x, y, 18, RGBA(200, 195, 185, 255), ALIGN_LEFT);
    for (int k = 0; k < RUN_SLOTS; k++) {
        float py = y + 24 + k * 44;
        run_card(x, py, 300, 40, false);
        int pd = run.pedal[k];
        run_badge(x + 22, py + 20, 13, pd);
        if (pd < 0) {
            font_draw(res.ui, k == 0 ? "-" : "empty slot", x + 44, py + 10, 17, RGBA(120, 120, 125, 255), ALIGN_LEFT);
            continue;
        }
        char nm[64];
        snprintf(nm, sizeof(nm), "%s%s", rpedal[pd].name, run.plevel[k] >= 3 ? "  III" : run.plevel[k] == 2 ? "  II" : "");
        font_draw_fit(res.ui, nm, x + 44, py + 2, 18, 250, k == 0 ? RGBA(255, 215, 120, 255) : WHITE, ALIGN_LEFT);
        char t[120];
        snprintf(t, sizeof(t), "%s%s%s", rpedal[pd].up, rpedal[pd].down[0] ? ", but " : "", rpedal[pd].down);
        font_draw_fit(res.ui, t, x + 44, py + 21, 13, 248, RGBA(190, 190, 195, 255), ALIGN_LEFT);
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
    if (run.score_total) {
        snprintf(t, sizeof(t), "Tour score %ld", run.score_total);
        font_draw(res.ui, t, SCREEN_W - 140, 66, 16, RGBA(200, 230, 255, 255), ALIGN_RIGHT);
    }
    gfx_sprite(atlas_get(res.hud, "hud_star_gold"), SCREEN_W - 44, 60, 28, 28, WHITE);
    // the run's road: five sets, three songs each, where you are
    // (a line through them, gold as far as the run's got; dots for songs, a ringed badge for each boss)
    {
        int at = run.endless ? 15 : run.set * 3 + run.song;
        gfx_round_rect(380, 84, 13 * 30 + 6, 4, 2, RGBA(70, 70, 78, 255), RGBA(50, 50, 56, 255));
        float gx = at >= 14 ? 13 * 30 + 6 : at * 30.0f;
        gfx_round_rect(380, 84, gx, 4, 2, RGBA(255, 215, 110, 255), RGBA(230, 150, 50, 255));
    }
    for (int st = 0; st < RUN_SETS; st++)
        for (int sg = 0; sg < 3; sg++) {
            float x = 383 + (st * 3 + sg) * 30, y = 86;
            int idx = st * 3 + sg, at = run.endless ? 99 : run.set * 3 + run.song;
            bool done = idx < at, now = idx == at;
            float r = sg == 2 ? 10 : 6;
            uint32_t c = done ? RGBA(255, 205, 80, 255) : now ? WHITE : RGBA(70, 70, 78, 255);
            if (now) {
                const Sprite * glow = atlas_get(res.game, "glow");
                gfx_blend(BLEND_ADD);
                gfx_sprite(glow, x - 18, y - 18, 36, 36, RGBA(255, 220, 140, 150));
                gfx_blend(BLEND_ALPHA);
            }
            gfx_round_rect(x - r - 2, y - r - 2, r * 2 + 4, r * 2 + 4, r + 2, RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200));
            gfx_round_rect(x - r, y - r, r * 2, r * 2, r, c, c);
            if (sg == 2)
                gfx_round_rect(x - r + 3, y - r + 3, r * 2 - 6, r * 2 - 6, r - 3, done ? RGBA(150, 90, 20, 255) : RGBA(190, 35, 30, 255),
                               done ? RGBA(120, 70, 15, 255) : RGBA(120, 20, 20, 255));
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
        static const char * const step_title[4] = {"Tour challenge: how hard the run is", "Instrument", "Difficulty", "Signature pedal"};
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
                run.stars = 10;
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
                run_card(180, y - 4, 600, step == 1 ? 27 : 35, true);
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
        if ((pressed & BTN_CROSS) && run.won) {
            // the tour's done: on the road for good (Endless), harder each set, till a song's failed
            ui_sound(SND_UI_SELECT);
            run.on = true, run.endless = true, run.won = false;
            run_deal();
            run_restock();
            run.view = 1, run.shop = true, run.row = 0;
            snprintf(run.last, sizeof(run.last), "ENDLESS: the road goes on, harder each set");
            run_save();
        } else if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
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
        font_draw(res.ui, run.won ? "X: keep touring (Endless, harder each set)     O: a new tour" : "X: a new tour", SCREEN_W / 2, 400, 20,
                  RGBA(190, 185, 175, 255), ALIGN_CENTER);
        gfx_end();
        return;
    }
    run_header();
    if (run.view == 6) {
        // the song's breakdown, Stage Tour's: the goals and how they went, the stars from each, the totals
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
            ui_sound(SND_UI_SELECT);
            run.view = run.res_next_view, run.row = 0;
            if (pressed & BTN_CIRCLE) {             // (save and leave)
                run_save();
                go(S_MAIN);
                gfx_end();
                return;
            }
            run_save();
        }
        font_draw_shadow(res.title, "SHOW RESULTS", 304, 104, 30, RGBA(255, 220, 140, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, run.res_song, 304, 138, 18, 540, RGBA(200, 195, 185, 255), ALIGN_CENTER);
        for (int k = 0; k < 3; k++) {
            bool met = run.res_met & (1 << k);
            float y = 166 + k * 52;
            gfx_card(30, y, 260, 46, 8, met ? RGBA(30, 100, 200, 240) : RGBA(90, 26, 24, 230), met ? RGBA(16, 60, 130, 240) : RGBA(50, 14, 14, 230),
                     met ? RGBA(140, 200, 255, 160) : RGBA(255, 120, 100, 120));
            font_draw(res.ui, met ? "SUCCESS" : "FAILED", 40, y + 4, 15, met ? RGBA(160, 210, 255, 255) : RGBA(255, 140, 120, 255), ALIGN_LEFT);
            font_draw_fit(res.ui, run.res_goal[k], 40, y + 22, 15, 200, WHITE, ALIGN_LEFT);
            font_draw(res.ui, met ? "+5" : "+0", 280, y + 12, 20, RGBA(255, 215, 80, 255), ALIGN_RIGHT);
        }
        static const char * const lab[5] = {"Performance", "Crowd Goals", "Boss debuffs", "Before", "TOTAL"};
        int val[5] = {run.res_perf, run.res_goals, run.res_boss, run.res_prev, run.stars};
        for (int k = 0; k < 5; k++) {
            float y = 170 + k * 30 + (k == 4 ? 8 : 0);
            if (k == 4)
                gfx_rect(320, y - 6, 260, 1, RGBA(255, 255, 255, 80));
            font_draw(res.ui, lab[k], 330, y, k == 4 ? 22 : 18, k == 4 ? WHITE : RGBA(220, 215, 205, 255), ALIGN_LEFT);
            snprintf(t, sizeof(t), k < 3 ? "+%d" : "%d", val[k]);
            font_draw(res.ui, t, 570, y, k == 4 ? 22 : 18, RGBA(255, 215, 80, 255), ALIGN_RIGHT);
        }
        snprintf(t, sizeof(t), "Score %d   -   the tour so far %ld", run.res_score, run.score_total);
        font_draw_fit(res.ui, t, 304, 352, 18, 540, RGBA(200, 230, 255, 255), ALIGN_CENTER);
        run_draw_pedals(610, 110);
        static const char * help[] = {"btn_cross", "Continue", "btn_circle", "Save and leave"};
        help_bar(help, 4);
        gfx_end();
        return;
    }
    if (run.view == 5) {
        if (repeat & (BTN_UP | BTN_DOWN)) {
            run.row = (run.row + (repeat & BTN_UP ? 2 : 1)) % 3;
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CROSS) {
            int slot = -1;
            for (int k = 1; k < RUN_SLOTS && slot < 0; k++)
                if (run.pedal[k] < 0)
                    slot = k;
            if (run.row == 0 && slot < 0) {
                say("Your pedalboard's full: take another reward");
                ui_sound(SND_UI_BACK);
            } else {
                if (run.row == 0)
                    run.pedal[slot] = run.reward_pedal, run.plevel[slot] = 1;
                else if (run.row == 1)
                    run.stars += 15 + 2 * run.set, run.earned += 15 + 2 * run.set;
                else
                    run.cons[0]++;
                ui_sound(SND_UI_SELECT);
                run.view = 1, run.row = 0;
                run_save();
            }
        }
        panel(150, 120, 660, 340);
        snprintf(t, sizeof(t), "SET %d CLEARED!", run.set);
        font_draw_shadow(res.title, t, SCREEN_W / 2, 132, 40, RGBA(255, 215, 80, 255), ALIGN_CENTER);
        font_draw(res.ui, "The boss is beaten. Pick your reward:", SCREEN_W / 2, 184, 20, RGBA(220, 215, 205, 255), ALIGN_CENTER);
        for (int i = 0; i < 3; i++) {
            float y = 226 + i * 64;
            bool on = i == run.row;
            run_card(190, y - 6, 580, 56, on);
            if (i == 0) {
                snprintf(t, sizeof(t), "Free pedal: %s", rpedal[run.reward_pedal].name);
                font_draw_fit(res.ui, t, 214, y, 24, 520, on ? WHITE : RGBA(220, 215, 205, 255), ALIGN_LEFT);
                snprintf(t, sizeof(t), "%s%s%s", rpedal[run.reward_pedal].up, rpedal[run.reward_pedal].down[0] ? ", but " : "",
                         rpedal[run.reward_pedal].down);
                font_draw_fit(res.ui, t, 214, y + 28, 15, 520, RGBA(190, 190, 195, 255), ALIGN_LEFT);
            } else if (i == 1) {
                snprintf(t, sizeof(t), "%d stars", 15 + 2 * run.set);
                font_draw_fit(res.ui, t, 214, y + 10, 24, 520, on ? WHITE : RGBA(255, 215, 90, 255), ALIGN_LEFT);
            } else {
                font_draw_fit(res.ui, "Encore Shield", 214, y, 24, 520, on ? WHITE : RGBA(180, 230, 255, 255), ALIGN_LEFT);
                font_draw_fit(res.ui, rcons[0].what, 214, y + 28, 15, 520, RGBA(190, 190, 195, 255), ALIGN_LEFT);
            }
        }
        static const char * help[] = {"btn_cross", "Take it", "btn_up", "Choose"};
        help_bar(help, 4);
        gfx_end();
        return;
    }
    if (run.view == 1) {
        // the store: three pedals, a consumable, selling; X buys, Square sells the pedal in the slot picked
        int n = 7;      // 3 pedals, the consumable, refresh, upgrade, "on to the next song"
        // the pedal an upgrade raises: the lowest-levelled one under 3
        int up_slot = -1;
        for (int k = 0; k < RUN_SLOTS; k++)
            if (run.pedal[k] >= 0 && (run.plevel[k] < 1 ? 1 : run.plevel[k]) < 3 &&
                (up_slot < 0 || (run.plevel[k] < 1 ? 1 : run.plevel[k]) < (run.plevel[up_slot] < 1 ? 1 : run.plevel[up_slot])))
                up_slot = k;
        int up_cost = up_slot >= 0 ? run_price(12 * (run.plevel[up_slot] < 1 ? 1 : run.plevel[up_slot])) : 0;
        if (repeat & (BTN_UP | BTN_DOWN)) {
            run.row = (run.row + (repeat & BTN_UP ? n - 1 : 1)) % n;
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CROSS) {
            if (run.row == 4) {
                // new items for 5 stars (Stage Tour's "refresh items")
                if (run.stars < 5)
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= 5;
                    run_restock();
                    ui_sound(SND_UI_SELECT);
                    run_save();
                }
            } else if (run.row == 5) {
                if (up_slot < 0)
                    say("Every pedal's at its top level"), ui_sound(SND_UI_BACK);
                else if (run.stars < up_cost)
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= up_cost;
                    run.plevel[up_slot] = (run.plevel[up_slot] < 1 ? 1 : run.plevel[up_slot]) + 1;
                    snprintf(t, sizeof(t), "%s is level %d now", rpedal[run.pedal[up_slot]].name, run.plevel[up_slot]);
                    say(t);
                    ui_sound(SND_UI_SELECT);
                    run_save();
                }
            } else if (run.row == 6) {
                ui_sound(SND_UI_SELECT);
                run.shop = false, run.view = 0, run.row = 0;
                run_save();
            } else if (run.row < 3 && run.offer[run.row] >= 0) {
                int pd = run.offer[run.row], slot = -1;
                for (int k = 1; k < RUN_SLOTS && slot < 0; k++)
                    if (run.pedal[k] < 0)
                        slot = k;
                if (run.stars < run_price(rpedal[pd].cost))
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else if (slot < 0)
                    say("Your pedalboard's full: sell one first (Square)"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= run_price(rpedal[pd].cost);
                    run.pedal[slot] = pd;
                    run.plevel[slot] = 1;
                    run.offer[run.row] = -1;
                    ui_sound(SND_UI_SELECT);
                    run_save();
                }
            } else if (run.row == 3 && run.offer_cons >= 0) {
                int c = run.offer_cons;
                if (run.stars < run_price(rcons[c].cost))
                    say("Not enough stars"), ui_sound(SND_UI_BACK);
                else {
                    run.stars -= run_price(rcons[c].cost);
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
                    run.plevel[k] = 0;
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
            float y = 172 + i * 42;
            bool on = i == run.row;
            run_card(40, y - 4, 528, 38, on);
            if (i < 3) {
                int pd = run.offer[i];
                if (pd < 0) {
                    font_draw(res.ui, "sold", 60, y + 8, 20, RGBA(120, 120, 125, 255), ALIGN_LEFT);
                    continue;
                }
                font_draw_fit(res.ui, rpedal[pd].name, 60, y, 22, 300, on ? RGBA(255, 240, 200, 255) : WHITE, ALIGN_LEFT);
                snprintf(t, sizeof(t), "%s%s%s", rpedal[pd].up, rpedal[pd].down[0] ? ", but " : "", rpedal[pd].down);
                font_draw_fit(res.ui, t, 60, y + 24, 14, 420, RGBA(190, 190, 195, 255), ALIGN_LEFT);
                snprintf(t, sizeof(t), "%d", run_price(rpedal[pd].cost));
                font_draw(res.ui, t, 540, y + 8, 22, run.stars >= run_price(rpedal[pd].cost) ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
            } else if (i == 3) {
                int c = run.offer_cons;
                if (c < 0) {
                    font_draw(res.ui, "sold", 60, y + 8, 20, RGBA(120, 120, 125, 255), ALIGN_LEFT);
                    continue;
                }
                font_draw_fit(res.ui, rcons[c].name, 60, y, 22, 300, on ? RGBA(255, 240, 200, 255) : RGBA(180, 230, 255, 255), ALIGN_LEFT);
                font_draw_fit(res.ui, rcons[c].what, 60, y + 24, 14, 420, RGBA(190, 190, 195, 255), ALIGN_LEFT);
                snprintf(t, sizeof(t), "%d", run_price(rcons[c].cost));
                font_draw(res.ui, t, 540, y + 8, 22, run.stars >= run_price(rcons[c].cost) ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
            } else if (i == 4) {
                font_draw_fit(res.ui, "Refresh items", 60, y + 8, 22, 300, on ? WHITE : RGBA(200, 200, 210, 255), ALIGN_LEFT);
                font_draw(res.ui, "5", 540, y + 8, 22, run.stars >= 5 ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
            } else if (i == 5) {
                if (up_slot >= 0) {
                    snprintf(t, sizeof(t), "Upgrade %s to level %d", rpedal[run.pedal[up_slot]].name,
                             (run.plevel[up_slot] < 1 ? 1 : run.plevel[up_slot]) + 1);
                    font_draw_fit(res.ui, t, 60, y + 2, 20, 440, on ? WHITE : RGBA(200, 220, 255, 255), ALIGN_LEFT);
                    font_draw_fit(res.ui, "+10% score and crowd for each level", 60, y + 24, 14, 420, RGBA(190, 190, 195, 255), ALIGN_LEFT);
                    snprintf(t, sizeof(t), "%d", up_cost);
                    font_draw(res.ui, t, 540, y + 8, 22, run.stars >= up_cost ? RGBA(255, 215, 80, 255) : RGBA(160, 90, 80, 255), ALIGN_RIGHT);
                } else
                    font_draw(res.ui, "Pedals all at their top level", 60, y + 8, 18, RGBA(120, 120, 125, 255), ALIGN_LEFT);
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
    snprintf(t, sizeof(t), "%sSET %d  -  %s", run.endless ? "ENDLESS  " : "", run.set + 1, boss ? "BOSS SONG" : run.song ? "SONG 2" : "SONG 1");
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
            run_card(30, y, 548, 60, true);
        else
            run_card(30, y, 548, 60, false);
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
        font_draw_fit(res.ui, s->artist, 100, y + 34, 18, 380, on ? RGBA(255, 220, 150, 255) : RGBA(170, 170, 175, 255), ALIGN_LEFT);
        // its intensity, Stage Tour's radar, and the rating out of ten
        float rv[5], rating;
        if (song_radar(s, run.arcade ? PART_GUITAR : run.part, run.diff, rv, &rating)) {
            draw_radar(500, y + 30, 25, rv);
            snprintf(t, sizeof(t), "%.1f", rating);
            font_draw_shadow(res.title, t, 566, y + 16, 26, rating >= 7 ? RGBA(255, 120, 90, 255) : rating >= 4 ? RGBA(255, 215, 90, 255)
                                                                                                    : RGBA(140, 230, 140, 255), ALIGN_RIGHT);
        }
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
    // the three Crowd Goals, under the pedals: 5 stars each
    font_draw(res.ui, "CROWD GOALS", 610, 318, 18, RGBA(200, 195, 185, 255), ALIGN_LEFT);
    for (int k = 0; k < 3; k++) {
        char goal[80];
        run_goal_text(k, goal, sizeof(goal));
        float gy = 342 + k * 40;
        run_card(610, gy, 300, 36, false);
        gfx_round_rect(612, gy + 4, 4, 28, 2, RGBA(110, 190, 255, 255), RGBA(60, 120, 220, 255));
        font_draw_fit(res.ui, goal, 622, gy + 9, 15, 236, WHITE, ALIGN_LEFT);
        font_draw(res.ui, "+5", 900, gy + 8, 18, RGBA(255, 215, 80, 255), ALIGN_RIGHT);
    }
    if (run.cons[0] || run.hype || run.cons[3]) {
        snprintf(t, sizeof(t), "%s%s%s%s%s", run.cons[0] ? "Encore Shield ready" : "", run.cons[0] && run.hype ? "   " : "",
                 run.hype ? "Hype: full Star Power" : "", run.cons[3] ? "   Second Wind (pause menu)" : "", "");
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
