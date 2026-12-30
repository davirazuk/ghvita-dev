// TOUR, a run (included by main.c): Stage Tour's roguelite, made harder and wider. Fifteen songs in five sets of
// three, the third of each set a boss with its debuffs; one song failed ends the run. Stars from each song and its
// Crowd Goal buy pedals (an upside and a downside each) and consumables in the store after every song. You start with
// a Signature pedal picked from three, kept all run. Any instrument (drums, vocals, Arcade too), any difficulty; the
// Tour Size sets the goals, how fast the crowd turns and how many debuffs a boss brings - and from Professional up
// every song has one. The run is saved after each step (<player>/run.txt): quit and come back to it.
// (Stage Tour's own, its reviews: too easy at the start, too few modifiers, dull early effects, no drums or vocals.)

enum { RP_COUNT = 18, RC_COUNT = 4, RD_COUNT = 6, RUN_SLOTS = 4, RUN_SETS = 5 };
// Each pedal: its price, who it does anything for (1 frets, 2 drums, 4 a voice: the rest are never offered one of no use to them) and how much of what it gives
// at each of its three levels. The numbers are here once: what the store says (pedal_say) and what a song gets (run_apply) are both made of them. (They were
// "+30% score", "+20% score", "+70% score": numbers nobody could feel, some of them not even applied, one worse than another in every way for more stars, and
// a level was the same ten per cent whatever it was on. "revise todos os pedais do tour" - the user)
static const struct {
    const char * name;
    int cost, who;
    float v[3];
} rpedal[RP_COUNT] = {
    {"Overdrive", 16, 7, {1, 2, 3}},                    // Star Power's multiplier over the usual two
    {"Compressor", 14, 7, {0.50f, 0.60f, 0.70f}},       // this much less of the crowd lost
    {"Fuzz", 14, 3, {0.60f, 0.85f, 1.10f}},             // Star Power so much faster
    {"Wah", 14, 1, {4, 5, 6}},                          // whammied, held notes pay so many times
    {"Delay", 16, 7, {0.25f, 0.35f, 0.45f}},            // the echo's share
    {"Chorus", 14, 3, {1.00f, 1.35f, 1.70f}},           // chords so much more
    {"Tuner", 14, 3, {0.25f, 0.35f, 0.45f}},            // the window so much wider
    {"Noise Gate", 10, 3, {-0.05f, 0, 0.05f}},          // the score that goes with it
    {"Phaser", 14, 7, {0.60f, 0.80f, 1.00f}},           // Star Power so much longer
    {"Octave", 18, 3, {1.00f, 1.35f, 1.70f}},           // from the fiftieth note on so much more
    {"Reverb", 20, 7, {0, 0.15f, 0.30f}},               // besides the step: less of the crowd lost
    {"Big Muff", 20, 7, {0.25f, 0.35f, 0.45f}},         // more score
    {"Talk Box", 16, 7, {1000, 1400, 1800}},            // a phrase's points
    {"Looper", 16, 3, {8, 11, 14}},                     // how many notes it plays back
    {"Metronome", 14, 3, {0.15f, 0.20f, 0.25f}},        // the window so much wider
    {"Sustainer", 14, 1, {0, 0.25f, 0.50f}},            // held notes so much more, besides ringing on
    {"Booster", 16, 7, {2.0f, 2.7f, 3.4f}},             // the last quarter so much more
    {"Feedback", 20, 3, {0.020f, 0.027f, 0.034f}},      // each Perfect in a row so much more
};

static float pedal_v(int pd, int lv)
{
    return rpedal[pd].v[lv < 1 ? 0 : lv > 3 ? 2 : lv - 1];
}

// what a pedal does at a level, and what it takes for it ("": nothing)
static void pedal_say(int pd, int lv, char up[140], char down[80])
{
    const float v = pedal_v(pd, lv);
    const int pc = (int)lroundf(fabsf(v) * 100);
    down[0] = 0;
    #define UP(...) snprintf(up, 140, __VA_ARGS__)
    #define DOWN(...) snprintf(down, 80, __VA_ARGS__)
    switch (pd) {
    case PD_OVERDRIVE: UP("Star Power pays x%d instead of x2", 2 + (int)v), DOWN("it runs out 20%% sooner"); break;
    case PD_COMPRESSOR: UP("misses cost %d%% less crowd", pc), DOWN("hits win 25%% less of it"); break;
    case PD_FUZZ: UP("Star Power fills %d%% faster", pc), DOWN("a 10%% tighter timing window"); break;
    case PD_WAH: UP("whammy a held note and it pays x%d", (int)v), DOWN("left alone it pays half"); break;
    case PD_DELAY: UP("every hit echoes half a beat later: %d%% of its points again", pc), DOWN("misses cost 10%% more crowd"); break;
    case PD_CHORUS: UP("chords pay %d%% more", pc), DOWN("single notes pay 10%% less"); break;
    case PD_TUNER: UP("a %d%% wider timing window", pc), DOWN("-15%% score"); break;
    case PD_GATE:
        if (v > 0)
            UP("stray presses never break the streak, and +%d%% score", pc);
        else
            UP("stray presses never break the streak");
        if (v < 0)
            DOWN("-%d%% score", pc);
        break;
    // (it filled a quarter slower: in a song of two phrases it never came to the half it takes, and the pedal cost a fifth of the score)
    case PD_PHASER: UP("Star Power lasts %d%% longer", pc), DOWN("misses cost 15%% more crowd"); break;
    case PD_OCTAVE:
        if (lv <= 1)
            UP("from the 50th note in a row everything pays double");
        else
            UP("from the 50th note in a row everything pays x%.2f", 1 + v);
        DOWN("misses cost 50%% more crowd");
        break;
    case PD_REVERB:
        if (v > 0)
            UP("a miss takes the multiplier down one step, not to x1, and costs %d%% less crowd", pc);
        else
            UP("a miss takes the multiplier down one step, not to x1");
        break;
    case PD_MUFF: UP("+%d%% score, all song", pc); break;
    case PD_TALKBOX: UP("a finished Star Power phrase pays %d x your multiplier and lifts the crowd", (int)v), DOWN("a broken one drops it"); break;
    case PD_LOOPER: UP("every 25 notes in a row the last %d pay again", (int)v), DOWN("misses cost 15%% more crowd"); break;
    case PD_METRONOME: UP("a %d%% wider timing window", pc); break;
    case PD_SUSTAINER:
        if (v > 0)
            UP("held notes ring on when you let go, and pay %d%% more", pc);
        else
            UP("held notes ring on when you let go");
        break;
    case PD_BOOSTER: UP("the song's last quarter pays x%.1f", 1 + v), DOWN("its first quarter pays half"); break;
    default: UP("each Perfect in a row adds %.1f%% score, up to %d%%", v * 100, (int)lroundf(v * 5000)), DOWN("misses cost twice the crowd"); break;
    }
    #undef UP
    #undef DOWN
}
static const char * pedal_up(int pd, int lv)
{
    static char up[140], down[80];
    pedal_say(pd, lv, up, down);
    return up;
}
static const char * pedal_down(int pd, int lv)
{
    static char up[140], down[80];
    pedal_say(pd, lv, up, down);
    return down;
}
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
                                               "Hard Rock meter"};     // (was Sudden Death: a saved run's plays as Hard Rock)
static const char * const rsize_name[4] = {"Debut Act (easy)", "Skilled (normal)", "Professional (hard)", "Stage Legend (brutal)"};

static struct {
    bool on;                    // a run under way (saved)
    int size, part, diff, arcade;   // arcade: 0 off, 1 4-Lane, 2 5-Lane
    int set, song;              // 0..4, 0..2
    int stars, earned, best_score;
    long score_total;           // every song's score on the run
    int pedal[RUN_SLOTS];       // -1 empty; [0] the Signature, never sold
    int plevel[RUN_SLOTS];      // each pedal's level, 1..3 (0 read as 1): more of what it does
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
static bool mt_live;
static int mt_met;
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
    snprintf(p, sizeof(p), run_online ? "%srun_online.txt" : "%srun.txt", player_dir());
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
    snprintf(p, sizeof(p), run_online ? "%srun_online.txt" : "%srun.txt", player_dir());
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
    // Old/corrupt run.txt values must never create a negative set, an impossible instrument/difficulty,
    // or an out-of-range pedal/debuff. Treat a malformed run as no run, not a partially broken Tour.
    ok &= run.size >= 0 && run.size < 4;
    ok &= run.part >= 0 && run.part < PART_COUNT;
    ok &= run.diff >= 0 && run.diff < DIFF_COUNT;
    ok &= run.arcade >= 0 && run.arcade <= 2;
    ok &= run.set >= 0 && run.song >= 0 && run.song < 3;
    ok &= run.stars >= 0 && run.earned >= 0;
    for (int k = 0; k < RUN_SLOTS; k++)
        ok &= run.pedal[k] == -1 || (run.pedal[k] >= 0 && run.pedal[k] < RP_COUNT);
    for (int k = 0; k < 4; k++)
        ok &= run.cons[k] >= 0;
    for (int k = 0; k < 3; k++) {
        ok &= run.goal[k] >= 0 && run.goal[k] < 6;
        ok &= run.share[k] >= 0 && run.share[k] <= 1;
    }
    ok &= run.ndebuff >= 0 && run.ndebuff <= 3;
    for (int k = 0; k < run.ndebuff; k++)
        ok &= run.debuff[k] >= 0 && run.debuff[k] < RD_COUNT - 1;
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

// a pedal that does something for who the run's played as
static bool pedal_fits(int pd)
{
    const int who = run.arcade ? 1 : run.part == PART_DRUMS ? 2 : run.part == PART_VOCALS ? 4 : 1;
    return (rpedal[pd].who & who) != 0;
}

static bool run_owns(int pd)
{
    for (int k = 0; k < RUN_SLOTS; k++)
        if (run.pedal[k] == pd)
            return true;
    return false;
}

// where each set's shows are
static const char * const run_zones[5] = {"recordstore", "frathouse", "goth", "hob", "metalfest"};

// the next song: three tracks to pick from, its debuffs, its Crowd Goal
static void run_deal(void)
{
    int n = songs_count(), got = 0;
    for (int k = 0; k < 3; k++)
        run.choice[k][0] = 0;
    for (int tries = 0; tries < 400 && got < 3 && n > 0; tries++) {
        const Song * s = songs_get((int)(run_rand() % (uint32_t)n));
        if (!s)
            continue;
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
            d = (int)(run_rand() % (RD_COUNT - 1));     // (never Sudden Death: the user, "sudden death is evil" - out of the Tour)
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
        // (one of those that are of use to them, not on the board, not beside it on the shelf already)
        int can[RP_COUNT], n = 0;
        for (int q = 0; q < RP_COUNT; q++)
            if (pedal_fits(q) && !run_owns(q) && (k < 1 || q != run.offer[0]) && (k < 2 || q != run.offer[1]))
                can[n++] = q;
        run.offer[k] = n ? can[run_rand() % (uint32_t)n] : -1;
    }
    run.offer_cons = (int)(run_rand() % RC_COUNT);
}

// saving the settings mid-song (Options from the pause): the player's own, not the debuffs the song has on
static void run_before_save(Config * c)
{
    if (!rogue_on && !mt_live)
        return;
    c->speed = run_cfg.speed, c->hard_rock = run_cfg.hard_rock, c->lefty = run_cfg.lefty, c->vanish = run_cfg.vanish;
    c->song_speed = run_cfg.song_speed, c->sudden_death = run_cfg.sudden_death, c->nofail = run_cfg.nofail;
}

// what a pedal does to a song (what pedal_say says)
static void pedal_mods(GameMods * m_, int pd, int lv)
{
    GameMods m = *m_;
    const float v = pedal_v(pd, lv);
    switch (pd) {
    case PD_OVERDRIVE: m.sp_more += v, m.sp_drain *= 1.2f; break;
    case PD_COMPRESSOR: m.rock_loss_k *= 1 - v, m.rock_gain_k *= 0.75f; break;
    case PD_FUZZ: m.sp_gain_k *= 1 + v, m.window_k *= 0.9f; break;
    case PD_WAH: m.wah = v; break;
    case PD_DELAY: m.echo = v, m.rock_loss_k *= 1.1f; break;
    case PD_CHORUS: m.chord = v, m.lone = 0.1f; break;
    case PD_TUNER: m.window_k *= 1 + v, m.score_k *= 0.85f; break;
    case PD_GATE: m.overhit_safe = true, m.score_k *= 1 + v; break;
    case PD_PHASER: m.sp_drain /= 1 + v, m.rock_loss_k *= 1.15f; break;
    case PD_OCTAVE: m.octave = v, m.rock_loss_k *= 1.5f; break;
    case PD_REVERB: m.soft_miss = true, m.rock_loss_k *= 1 - v; break;
    case PD_MUFF: m.score_k *= 1 + v; break;
    case PD_TALKBOX: m.phrase_pay = v; break;
    case PD_LOOPER: m.loop = (int)v, m.rock_loss_k *= 1.15f; break;
    case PD_METRONOME: m.window_k *= 1 + v; break;
    case PD_SUSTAINER: m.ring_on = true, m.sus_k *= 1 + v; break;
    case PD_BOOSTER: m.finale = v; break;
    case PD_FEEDBACK: m.feedback = v, m.rock_loss_k *= 2; break;
    }
    *m_ = m;
}

// the pedals on the song about to be played, the Tour Size's crowd and the debuffs' settings
static GameMods run_mods(void)
{
    GameMods m = {1, 1, 1, 1, 1, 0, false, 0, 1, 1, 1};
    static const float drain[4] = {1.0f, 1.15f, 1.3f, 1.5f};
    m.rock_loss_k = drain[run.size];
    for (int k = 0; k < RUN_SLOTS; k++) {
        const int pd = run.pedal[k];
        if (pd < 0 || pd >= RP_COUNT)
            continue;
        pedal_mods(&m, pd, run.plevel[k]);
    }
    if (run.hype)
        m.sp_start = 1;
    for (int k = 0; k < run.ndebuff; k++)
        if (run.debuff[k] == 0)
            m.speed_k = 1.35f;          // Hyperspeed: the highway a third faster than the player's own speed
    return m;
}

static void run_apply(void)
{
    GameMods m = run_mods();
    game_set_mods(&m);
    run_cfg = cfg;
    config_before_save = run_before_save;
    if (mt_live)
        cfg.song_speed = 100;
    cfg.nofail = false;                 // (a run is played for real)
    for (int k = 0; k < run.ndebuff; k++)
        switch (run.debuff[k]) {
        case 0: break;      // (Hyperspeed: the mods' speed_k, set above - +3 on the setting did nothing at its top of 10)
        case 1: cfg.hard_rock = true; break;
        case 2: cfg.lefty = !cfg.lefty; break;
        case 3: cfg.vanish = true; break;
        case 4: cfg.song_speed = 110; break;
        default: cfg.hard_rock = true; break;     // (a saved run's old Sudden Death: Hard Rock instead)
        }
}

// tests (GHV_PEDALS="9:1 3:2": a pedal and its level): the next song with these on the board
static void run_test_board(const char * s, int part)
{
    int n = 0, pd, lv, at = 0;
    for (int k = 0; k < RUN_SLOTS; k++)
        run.pedal[k] = -1, run.plevel[k] = 0;
    for (int got; n < RUN_SLOTS && sscanf(s, "%d:%d%n", &pd, &lv, &got) == 2; s += got, n++)
        if (pd >= 0 && pd < RP_COUNT) {
            run.pedal[at] = pd, run.plevel[at++] = lv;
            plat_log("pedal: %s %d: %s%s%s", rpedal[pd].name, lv, pedal_up(pd, lv), pedal_down(pd, lv)[0] ? "; but " : "", pedal_down(pd, lv));
        }
    run.part = part;
    run_apply();
}

// after the song (or leaving it): the player's own settings back, no pedals on what comes next
static void run_unapply(void)
{
    game_set_goals(0, NULL, NULL, NULL, NULL);
    game_set_run_items(NULL, 0, NULL, NULL, 0);
    if (!rogue_on && !mt_live)
        return;
    int speed = run_cfg.song_speed;
    cfg.speed = run_cfg.speed, cfg.hard_rock = run_cfg.hard_rock, cfg.lefty = run_cfg.lefty, cfg.vanish = run_cfg.vanish;
    cfg.song_speed = speed, cfg.sudden_death = run_cfg.sudden_death, cfg.nofail = run_cfg.nofail;
    game_set_mods(NULL);
}

static void run_hud(void)
{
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
    {
        // the pedals across the HUD's top, the consumables down its left (Hype's used as the song starts)
        static const int cons[2] = {0, 3};
        int cn[2] = {run.cons[0], run.cons[3]};
        game_set_run_items(run.pedal, RUN_SLOTS, cons, cn, 2);
    }
}

static void run_start_song(int k)
{
    int idx = songs_find(run.choice[k]);
    Song * s = idx >= 0 ? songs_get(idx) : NULL;
    if (!s) {
        say("That song isn't in the library any more: dealt again");
        run_deal();
        return;
    }
    sel = idx;
    read_diffs(s);
    game_arcade_together(run.arcade && lobby_joined());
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
    game_force_venue(run_zones[run.set % 5]);
    stop_preview();
    if (!game_start(s, part, run.diff)) {
        run_unapply();
        rogue_on = false;
        say("That song wouldn't start: dealt again");
        run_deal();
        return;
    }
    run_hud();
    run.hype = 0;
    run.playing = true;
    run_save();
    practicing = false;
    game_set_autoplay(autoplay);
    if (lobby_band_arm())
        duo_begin();
    go(S_PLAY);
}

// a song's over (or failed): stars, the goal, on to the store - or the run's end
static void run_after(const Result * r)
{
    int met_mask = rogue_on ? game_goals_met() : run_online ? mt_met : 0;     // (before the goals are taken off)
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
    // (and past the gold one a star for each quarter more: a board that makes points is worth something to somebody who has five stars anyway)
    int perf = r->failed ? 0 : (r->stars > 5 ? 5 : r->stars) * 2 + (r->stars >= 6 ? 2 : 0);
    if (!r->failed && r->worth > 1.4f && (run.arcade || run.part != PART_VOCALS))       // (a singer's score isn't measured by the chart's)
        perf += r->worth > 2.65f ? 6 : (int)((r->worth - 1.15f) / 0.25f);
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
        while ((run_owns(run.reward_pedal) || !pedal_fits(run.reward_pedal)) && ++tries < 200);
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
        uint32_t c = cfg.ui_style == 2 ? RGBA(120, 190, 255, 190) : RGBA(255, 180, 70, 190);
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
            mt_check_plan();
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
    if (getenv("GHV_RUNVIEW")) {
        // tests: a run part way through (set 2, pedals, stars), on view N (0 the hub, 1 the store, 2 new tour)
        memset(&run, 0, sizeof(run));
        for (int k = 0; k < RUN_SLOTS; k++)
            run.pedal[k] = -1;
        run.size = 1, run.part = PART_GUITAR, run.diff = 3, run.seed = 777, run.stars = 34, run.on = true;
        run.pedal[0] = 3, run.pedal[1] = 0, run.pedal[2] = 9, run.plevel[1] = 2;
        run.set = 1, run.song = 1;
        run.cons[0] = 1, run.cons[3] = 2;
        run_deal();
        run_restock();
        if (getenv("GHV_ARCADE"))
            run.arcade = atoi(getenv("GHV_ARCADE")) == 5 ? 2 : 1;
        run.view = atoi(getenv("GHV_RUNVIEW"));
        run.shop = run.view == 1;
        run.row = getenv("GHV_RUNROW") ? atoi(getenv("GHV_RUNROW")) : 0;
        run.setup_step = getenv("GHV_RUNSTEP") ? atoi(getenv("GHV_RUNSTEP")) : 0;
        run.score_total = 412350;
        run.reward_pedal = 6, run.sig[0] = 3, run.sig[1] = 8, run.sig[2] = 11;
        run.res_met = 5, run.res_perf = 6, run.res_goals = 10, run.res_boss = 4, run.res_prev = 14, run.res_score = 128400;
        run.earned = 58, run.best_score = 214020, run.won = getenv("GHV_RUNWON") != NULL;
        run.song = getenv("GHV_RUNBOSS") ? 2 : 1;
        if (getenv("GHV_RUNBOSS"))
            run.ndebuff = 2, run.debuff[0] = 1, run.debuff[1] = 4;
        for (int k = 0; k < 3; k++)
            run_goal_text(k, run.res_goal[k], sizeof(run.res_goal[k]));
        snprintf(run.res_song, sizeof(run.res_song), "Holy Wars... The Punishment Due");
        tour_on = false;
        go(S_ROGUE);
        return;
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


// (a badge's tile: slate in New, dark leather in Classic - a blue one sat on the leather like a sticker)
#define RUN_TILE0 (cfg.ui_style == 2 ? RGBA(44, 50, 66, 255) : RGBA(74, 50, 34, 255))
#define RUN_TILE1 (cfg.ui_style == 2 ? RGBA(24, 28, 38, 255) : RGBA(34, 22, 15, 255))

// a pedal's badge: a round icon in its kind's colour (score red, crowd green, Star Power blue, timing violet, risk
// orange) with its initial
static void run_badge(float cx, float cy, float r, int pd)
{
    // a dark tile with the pedal's white icon, a line of its kind's colour (score red, crowd green, Star Power blue,
    // timing violet, risk orange) along its foot
    static const uint32_t kind[RP_COUNT] = {
        RGBA(230, 70, 60, 255), RGBA(80, 200, 110, 255), RGBA(80, 160, 255, 255), RGBA(240, 140, 40, 255), RGBA(80, 160, 255, 255),
        RGBA(230, 70, 60, 255), RGBA(170, 110, 240, 255), RGBA(170, 110, 240, 255), RGBA(80, 200, 110, 255), RGBA(240, 140, 40, 255),
        RGBA(80, 200, 110, 255), RGBA(230, 70, 60, 255), RGBA(80, 160, 255, 255), RGBA(240, 140, 40, 255), RGBA(170, 110, 240, 255),
        RGBA(80, 160, 255, 255), RGBA(80, 200, 110, 255), RGBA(240, 140, 40, 255)};
    float s = r * 2.3f, x = cx - s / 2, y = cy - s / 2, rr = s * 0.16f;
    gfx_round_rect(x, y, s, s, rr, RUN_TILE0, RUN_TILE1);
    if (pd < 0 || pd >= RP_COUNT)
        return;
    run_icon(pd, x + s * 0.1f, y + s * 0.08f, s * 0.8f, WHITE);
    gfx_round_rect(x + s * 0.2f, y + s - s * 0.09f, s * 0.6f, s * 0.05f, s * 0.025f, kind[pd], kind[pd]);
}

// a consumable's tile: the same, its icon (Encore Shield, Reroll, Hype, Second Wind), a blue line
static void run_cons_badge(float cx, float cy, float r, int c)
{
    float s = r * 2.3f, x = cx - s / 2, y = cy - s / 2, rr = s * 0.16f;
    gfx_round_rect(x, y, s, s, rr, RUN_TILE0, RUN_TILE1);
    run_icon(18 + c, x + s * 0.1f, y + s * 0.08f, s * 0.8f, WHITE);
    gfx_round_rect(x + s * 0.2f, y + s - s * 0.09f, s * 0.6f, s * 0.05f, s * 0.025f, STC_TICK, STC_TICK);
}



// ---- Stage Tour's look for the Tour (from its own screens): a navy patterned back, one slate panel split in columns
// by hairlines, headers with a blue bar in condensed capitals, dark slate buttons, the chosen one a navy-violet
// gradient edged in light
#define ST_PANEL RGBA(24, 29, 40, 246)
#define ST_CLASSIC (cfg.ui_style != 2)
#define ST_LINE (ST_CLASSIC ? RGBA(120, 84, 48, 170) : RGBA(52, 60, 80, 255))
#define ST_TILE (ST_CLASSIC ? RGBA(0, 0, 0, 120) : RGBA(32, 37, 50, 255))
#define ST_EMPTY (ST_CLASSIC ? RGBA(74, 54, 38, 255) : RGBA(44, 52, 70, 255))
#define ST_ROW (ST_CLASSIC ? RGBA(232, 212, 178, 255) : RGBA(215, 220, 232, 255))
// the words on buttons and headings: Guitar Hero's lettering in Classic, the plain face in New
#define ST_FONT (ST_CLASSIC ? res.title : res.ui)
#define ST_DIM (ST_CLASSIC ? RGBA(190, 168, 138, 255) : RGBA(150, 156, 172, 255))

static const char * tup(const char * in)
{
    static char buf[4][160];
    static int at;
    char * o = buf[at++ & 3];
    upper(o, 160, in);
    return o;
}

static void st_back(void)
{
    menu_back(WHITE);                   // (each style's own ground, the one behind all its menus)
}

static void st_vline(float x, float y, float h)
{
    gfx_rect(x, y, 1, h, ST_LINE);
}

static void st_hline(float x, float y, float w)
{
    gfx_rect(x, y, w, 1, ST_LINE);
}

// a header: the gold tick, the title in condensed capitals, a hairline under it - where the other menus' banner() has
// them, so going from the main menu to the Tour nothing jumps (its own was smaller and higher: off the menus' grid)
static void st_head(float x, float y, float w, const char * text)
{
    (void)x, (void)y, (void)w;
    if (cfg.ui_style == 2) {
        gfx_rect(12, 80, SCREEN_W - 24, 1, RGBA(46, 53, 69, 255));
        const float x0 = portrait_menu ? menu_seen_x : 0;       // (held upright, at the left of what's on the screen)
        gfx_rect(x0 + 26, 32, 3, 28, STC_TICK);
        font_draw(res.display, tup(text), x0 + 38, 25, 40, RGBA(245, 247, 255, 255), ALIGN_LEFT);
    } else {
        // (the menus' ribbon, a little smaller and without its rule: these screens' first row starts right under it)
        gfx_sprite(atlas_get(res.hud, "generic_title_bg"), -34, 2, 470, 74, WHITE);
        font_draw_shadow(res.title, text, 30, 11, 44, RGBA(255, 224, 145, 255), ALIGN_LEFT);
    }
}

// words wrapped to max_w, each line centred on cx
static void st_wrap(const char * text, float cx, float y, float size, float max_w, uint32_t col)
{
    char line[200] = "", word[80];
    const char * p = tr(text);
    if (p != text)                      // (longer in another language: a line more at most, smaller past that)
        for (int i = 0, most = wrapped_lines(text, size, max_w) + 1; i < 6 && wrapped_lines(p, size, max_w) > most; i++)
            size *= 0.955f;
    lang_hold(true);
    while (*p) {
        int n = 0;
        while (*p == ' ')
            p++;
        while (*p && *p != ' ' && n < 79)
            word[n++] = *p++;
        word[n] = 0;
        if (!n)
            break;
        char test[200];
        snprintf(test, sizeof(test), "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && font_width(res.ui, test, size) > max_w) {
            font_draw(res.ui, line, cx, y, size, col, ALIGN_CENTER);
            y += size * 1.3f;
            snprintf(line, sizeof(line), "%s", word);
        } else
            snprintf(line, sizeof(line), "%s", test);
    }
    if (line[0])
        font_draw(res.ui, line, cx, y, size, col, ALIGN_CENTER);
    lang_hold(false);
}

static void st_btn(float x, float y, float w, float h, bool on)
{
    if (on)
        select_bar(x, y, w, h, WHITE);
    else if (ST_CLASSIC) {
        gfx_rect(x, y, w, h, RGBA(0, 0, 0, 90));
        gfx_rect(x, y + h - 1, w, 1, ST_LINE);
    } else
        gfx_rect(x, y, w, h, ST_TILE);
}

static void st_star(float x, float y, float size)
{
    gfx_sprite(atlas_get(res.hud, "hud_star_gold"), x, y, size, size, WHITE);
}

// a price or a count with its star, its right end at x
static void st_cost(float x, float y, int n, float size, bool afford)
{
    char t[16];
    snprintf(t, sizeof(t), "%d", n);
    font_draw(res.ui, t, x, y, size, afford ? WHITE : RGBA(200, 100, 90, 255), ALIGN_RIGHT);
    st_star(x - font_width(res.ui, t, size) - size - 4, y + size * 0.05f, size);
}

// the run's fifteen shows, Stage Tour's way: a row of tiles, the set's number over each three, the boss's marked;
// played ones lit, the next outlined
static void st_shows(float x, float y)
{
    int at = run.endless ? 15 : run.set * 3 + run.song;
    const uint32_t lit = ST_CLASSIC ? RGBA(240, 222, 186, 255) : RGBA(235, 238, 245, 255);
    const uint32_t off = ST_CLASSIC ? RGBA(44, 31, 22, 255) : RGBA(34, 40, 54, 255);
    for (int k = 0; k < 15; k++) {
        float tx = x + k * 26 + (k / 3) * 8, w = 22, h = 40;
        bool done = k < at, now = k == at;
        if (k % 3 == 1) {
            char n[4];
            snprintf(n, sizeof(n), "%d", k / 3 + 1);
            font_draw(res.ui, n, tx + w / 2, y - 22, 14, k / 3 == run.set ? WHITE : ST_DIM, ALIGN_CENTER);
        }
        gfx_rect(tx, y, w, h, done ? lit : off);
        // (a guitar's outline in it: the body, the neck, the head)
        uint32_t g = done ? RGBA(24, 24, 32, 255) : now ? RGBA(225, 222, 220, 255) : ST_CLASSIC ? RGBA(100, 74, 52, 255) : RGBA(58, 66, 86, 255);
        gfx_round_rect(tx + 4, y + 24, 14, 12, 6, g, g);        // (the lower bout)
        gfx_round_rect(tx + 6, y + 18, 10, 9, 4, g, g);         // (the upper bout)
        gfx_rect(tx + 10, y + 5, 2, 15, g);                     // (the neck)
        gfx_rect(tx + 9, y + 2, 4, 4, g);                       // (the head)
        gfx_rect(tx + 8, y + 29, 6, 2, done ? lit : off);   // (the bridge)
        if (k % 3 == 2)
            gfx_rect(tx, y + h + 3, w, 3, done ? RGBA(255, 200, 70, 255) : RGBA(200, 50, 40, 255));     // (the boss's)
        if (now) {
            gfx_rect(tx - 2, y - 2, w + 4, 2, WHITE), gfx_rect(tx - 2, y + h, w + 4, 2, WHITE);
            gfx_rect(tx - 2, y, 2, h, WHITE), gfx_rect(tx + w, y, 2, h, WHITE);
        }
    }
}

#define st_num commas

// when the Tour's screen last changed: what comes in on it is timed from here
static double st_since;

// 0..1 over `took` seconds from `after` seconds into the screen, easing out
static float st_in(float after, float took)
{
    float k = (float)(now_s - st_since - after) / took;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    return 1 - (1 - k) * (1 - k) * (1 - k);
}

// the radar with its axes named; the rating beside it, in words, in a number and as a bar of segments
static void st_radar(float cx, float cy, float r, const float v[5], float rating, float x, float w)
{
    static const char * const ax[5] = {"DENSITY", "PEAK", "LONG NOTES", "CHORDS", "RHYTHMS"};
    draw_radar(cx, cy, r, v);
    for (int k = 0; k < 5; k++) {
        float a = -1.5708f + k * 1.2566f;
        float lx = cx + cosf(a) * (r + 10), ly = cy + sinf(a) * (r + 12) - 7;
        font_draw(res.ui, ax[k], lx, ly, 12, ST_DIM, cosf(a) > 0.3f ? ALIGN_LEFT : cosf(a) < -0.3f ? ALIGN_RIGHT : ALIGN_CENTER);
    }
    static const char * const word[5] = {"GENTLE", "STEADY", "BUSY", "HARD", "BRUTAL"};
    static const uint32_t wc[5] = {RGBA(120, 220, 140, 255), RGBA(190, 225, 120, 255), RGBA(255, 205, 90, 255), RGBA(255, 150, 70, 255), RGBA(255, 100, 85, 255)};
    int lv = (int)(rating / 2);
    lv = lv < 0 ? 0 : lv > 4 ? 4 : lv;
    char t[8];
    snprintf(t, sizeof(t), "%.1f", rating);
    font_draw(res.ui, "INTENSITY", x, cy - 46, 12, ST_DIM, ALIGN_LEFT);
    font_draw(ST_CLASSIC ? res.title : res.display, t, x, cy - 32, 40, WHITE, ALIGN_LEFT);
    font_draw(ST_FONT, word[lv], x + w, cy - 16, 17, wc[lv], ALIGN_RIGHT);
    float seg = w / 16;
    for (int k = 0; k < 16; k++)
        gfx_rect(x + k * seg, cy + 16, seg - 3, 14, rating / 10 * 16 > k ? wc[lv] : ST_EMPTY);
}

// the top line of a run's screens: the show, the score, the stars; the challenge and the instrument at the right
static void st_runline(float x, float y, float w)
{
    char t[96];
    if (run.endless)
        snprintf(t, sizeof(t), "ENDLESS  SET %d", run.set + 1);
    else
        snprintf(t, sizeof(t), "SHOW %d/15", run.set * 3 + run.song + 1);
    font_draw(res.ui, t, x + 16, y, 16, WHITE, ALIGN_LEFT);
    float tx = x + 30 + font_width(res.ui, t, 16);
    gfx_sprite(atlas_get(res.hud, "hud_star_on"), tx, y, 0, 0, WHITE);
    snprintf(t, sizeof(t), "%s", st_num(run.score_total));
    font_draw(res.ui, "SCORE", tx, y + 2, 12, ST_DIM, ALIGN_LEFT);
    font_draw(res.ui, t, tx + 44, y, 16, WHITE, ALIGN_LEFT);
    tx += 60 + font_width(res.ui, t, 16);
    st_star(tx, y, 17);
    snprintf(t, sizeof(t), "%d", run.stars);
    font_draw(res.ui, t, tx + 22, y, 16, WHITE, ALIGN_LEFT);
    // what kind of tour, on the one line: its challenge, the instrument, the difficulty
    char sz[40];
    snprintf(sz, sizeof(sz), "%s", rsize_name[run.size]);
    char * par = strchr(sz, '(');
    if (par && par > sz)
        par[-1] = 0;
    snprintf(t, sizeof(t), "%s \xC2\xB7 %s \xC2\xB7 %s", sz, run.arcade ? (run.arcade == 2 ? "Arcade 5" : "Arcade 4") : part_name(run.part), diff_name(run.diff));
    font_draw_fit(res.ui, t, x + w - 16, y + 2, 13, 190, ST_DIM, ALIGN_RIGHT);
}

// the pedalboard as an inventory column: a badge, the name, its level
static void st_inventory(float x, float y, float w)
{
    font_draw(ST_FONT, "PEDALS", x + w / 2, y, 22, ST_DIM, ALIGN_CENTER);
    for (int k = 0; k < RUN_SLOTS; k++) {
        float py = y + 40 + k * 48;
        int pd = run.pedal[k];
        if (pd < 0) {
            gfx_round_rect(x + 30, py + 6, 26, 26, 13, ST_EMPTY, ST_EMPTY);
            font_draw(ST_FONT, "+", x + 43, py + 7, 20, RGBA(90, 100, 124, 255), ALIGN_CENTER);
            continue;
        }
        run_badge(x + 43, py + 19, 14, pd);
        char nm[64];
        snprintf(nm, sizeof(nm), "%s%s", tup(rpedal[pd].name), run.plevel[k] >= 3 ? "  III" : run.plevel[k] == 2 ? "  II" : "");
        font_draw_fit(res.ui, nm, x + 66, py + 2, 17, w - 80, k == 0 ? RGBA(255, 215, 120, 255) : ST_ROW, ALIGN_LEFT);
        font_draw_fit(res.ui, pedal_up(pd, run.plevel[k]), x + 66, py + 22, 12, w - 80, ST_DIM, ALIGN_LEFT);
    }
    // the consumables held: their tiles in a row, how many on each
    float cy = y + 40 + RUN_SLOTS * 48 + 10, cx = x + 30;
    font_draw(res.ui, "ITEMS", x + w / 2, cy, 16, ST_DIM, ALIGN_CENTER);
    cy += 26;
    int held[3] = {run.cons[0], run.cons[3], run.hype}, which[3] = {0, 3, 2};
    for (int k = 0; k < 3; k++)
        if (held[k]) {
            run_cons_badge(cx + 18, cy + 18, 15, which[k]);
            if (held[k] > 1) {
                char t[8];
                snprintf(t, sizeof(t), "x%d", held[k]);
                font_draw_shadow(res.ui, t, cx + 36, cy + 22, 14, WHITE, ALIGN_RIGHT);
            }
            cx += 46;
        }
    if (cx == x + 30)
        font_draw(res.ui, "none", x + w / 2, cy + 8, 14, RGBA(90, 98, 118, 255), ALIGN_CENTER);
}

static void rogue_screen(void)
{
    if (run_online && (!mp_active() || !p2p_hosting() || mp_mode() != PM_TOUR)) {
        run_online = false;
        go(S_MLOBBY);
        return;
    }
    gfx_begin(0, 0, 0);
    gfx_2d();
    tour_flat = cfg.ui_style == 2;
    thumb_loads = 0;                    // (one cover a frame may load here too: the list resets it only on its own screen)
    st_back();
    char t[200];
    static int was_view = -1;
    if (was_view != run.view || screen_frames == 0) {
        was_view = run.view;
        st_since = now_s;
    }
    // (the panel all the Tour's screens sit in)
    // (the frame round the screen as banner()'s; what's in it starts under the header's hairline at 80)
    const float PX = 16, PY = 32, PW = SCREEN_W - 32, PH = 469;
    if (cfg.ui_style == 2) {
        stm_sheet(12, 12, SCREEN_W - 24, SCREEN_H - 56, 0);
    } else
        panel(20, 80, SCREEN_W - 40, 418);
    if (run.view == 2 || run.view == 4) {
        // setting a run up: the Tour Size, the instrument, the difficulty, then the Signature from three
        int step = run.view == 4 ? 3 : run.setup_step;
        int n = step == 0 ? 4 : step == 1 ? PART_COUNT + 2 : step == 2 ? DIFF_COUNT : 3;
        if (repeat & (BTN_UP | BTN_DOWN)) {
            run.row = (run.row + (repeat & BTN_UP ? n - 1 : 1)) % n;
            ui_sound(SND_UI_MOVE);
        }
        if (pressed & BTN_CIRCLE) {
            ui_sound(SND_UI_BACK);
            if (step == 0) {
                go(run_online ? S_MLOBBY : S_MAIN), menu_index = 3;     // (back on TOUR)
                tour_flat = false, gfx_end();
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
                    while (!pedal_fits(pd) || (k > 0 && pd == run.sig[0]) || (k > 1 && pd == run.sig[1]));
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
        st_head(PX, PY, PW, step == 3 ? "Choose your Signature" : "New Tour");
        if (portrait_menu) {
            menu_want0 = PX + 8, menu_want1 = PX + 492;     // (held upright: the choices big, what they mean under them)
            menu_sec[0] = PX + 502, menu_sec[1] = PX + PW, menu_sec[2] = PY + 70, menu_sec[3] = PY + 440;
            menu_first = step == 1 ? PY + 460 : PY + 370;
        }
        static const char * const step_name[4] = {"Challenge", "Instrument", "Difficulty", "Signature"};
        // the steps across the top of the left column
        for (int k = 0; k < 4; k++) {
            float sx = PX + 24 + k * 118;
            font_draw(res.ui, tup(step_name[k]), sx, PY + 62, 14, k == step ? WHITE : k < step ? RGBA(120, 220, 140, 255) : ST_DIM, ALIGN_LEFT);
            gfx_rect(sx, PY + 82, 104, 3, k == step ? STC_TICK : k < step ? RGBA(120, 220, 140, 255) : ST_LINE);
        }
        st_vline(PX + 500, PY + 49, PH - 49);
        static const char * const ask[4] = {"How hard a tour?", "Choose your instrument...", "Choose your difficulty...",
                                            "Choose your Signature..."};
        font_draw(ST_FONT, tup(ask[step]), PX + 250, PY + 100, 26, WHITE, ALIGN_CENTER);
        float rh = step == 1 ? 30 : 48, ry = PY + 144;
        for (int i = 0; i < n && i < 9; i++) {
            float y = ry + i * (rh + (step == 1 ? 4 : 6));
            bool on = i == run.row;
            tap_item(PX + 20, y, 460, rh, i - run.row);
            st_btn(PX + 20, y, 460, rh, on);
            const char * label = "";
            char lb[96];
            if (step == 0) {
                snprintf(lb, sizeof(lb), "%s", rsize_name[i]);
                char * par = strchr(lb, '(');
                if (par && par > lb)
                    par[-1] = 0;
                label = lb;
            } else if (step == 1)
                label = i < PART_COUNT ? part_name(i) : i == PART_COUNT ? "Arcade 4-Lane" : "Arcade 5-Lane";
            else if (step == 2)
                label = diff_name(i);
            else
                label = rpedal[run.sig[i]].name;
            if (step == 3)
                run_badge(PX + 50, y + rh / 2, 15, run.sig[i]);
            font_draw(ST_FONT, tup(label), step == 3 ? PX + 76 : PX + 250, y + (rh - 22) / 2, 22, on ? WHITE : ST_ROW,
                      step == 3 ? ALIGN_LEFT : ALIGN_CENTER);
        }
        // the right column: what the row picked means
        {
            float cx = PX + 500 + (PW - 500) / 2, y = PY + 100;
            const float fx = PX + 528, fw = PW - 556;
            if (step == 0) {
                static const char * const level[4] = {"EASY", "NORMAL", "HARD", "BRUTAL"};
                static const uint32_t lc[4] = {RGBA(120, 220, 140, 255), RGBA(255, 205, 90, 255), RGBA(255, 150, 70, 255), RGBA(255, 100, 85, 255)};
                const int z = run.row & 3;
                font_draw((ST_CLASSIC ? res.title : res.display), level[z], cx, y - 22, 46, lc[z], ALIGN_CENTER);
                for (int k = 0; k < 4; k++)
                    gfx_rect(cx - 90 + k * 46, y + 34, 42, 6, k <= z ? lc[z] : ST_EMPTY);
                // what each changes, side by side
                static const char * const what[5] = {"The crowd turns", "Crowd Goals", "A boss brings", "Other shows bring", "To start with"};
                static const char * const is[4][5] = {
                    {"patiently", "easy", "1 debuff (not the first)", "none", "10 stars, a shield"},
                    {"15% faster", "a little harder", "1 debuff", "none", "10 stars"},
                    {"30% faster", "hard", "2 debuffs", "1 debuff", "10 stars"},
                    {"50% faster", "brutal", "3 debuffs", "1 debuff", "10 stars"}};
                for (int k = 0; k < 5; k++) {
                    float ly = y + 60 + k * 31;
                    font_draw(res.ui, what[k], fx, ly, 16, ST_DIM, ALIGN_LEFT);
                    font_draw_fit(res.ui, is[z][k], fx + fw, ly, 16, fw - 130, WHITE, ALIGN_RIGHT);
                    st_hline(fx, ly + 24, fw);
                }
                if (runrec.runs[z])
                    snprintf(t, sizeof(t), "Your best: %d of 15 shows, finished %d of %d", runrec.best[z], runrec.wins[z], runrec.runs[z]);
                else
                    snprintf(t, sizeof(t), "Not tried yet");
                font_draw_fit(res.ui, t, cx, y + 230, 16, fw, STC_TICK, ALIGN_CENTER);
                st_wrap("5 sets of 3 shows, the third of each a boss. Crowd Goals and good playing earn stars; stars buy pedals between shows.",
                        cx, y + 270, 15, PW - 560, ST_DIM);
            } else if (step == 3) {
                int pd = run.sig[run.row % 3];
                run_badge(cx, y + 90, 56, pd);
                font_draw(ST_FONT, tup(rpedal[pd].name), cx, y + 168, 26, WHITE, ALIGN_CENTER);
                two_said(t, sizeof(t), pedal_up(pd, 1), ", but ", pedal_down(pd, 1), true);
                st_wrap(t, cx, y + 206, 17, PW - 560, WHITE);
                font_draw(res.ui, "Kept the whole tour, never sold", cx, y + 270, 15, RGBA(255, 210, 120, 255), ALIGN_CENTER);
            } else {
                // the instrument, or the difficulty: its name, what it's played with, a word on it, what's been picked so far
                static const char * const part_what[PART_COUNT] = {
                    "The riffs and the solos", "The low end: steadier, and a multiplier up to x6", "The second guitar, where the song has one",
                    "The co-op chart's guitar, where the song has one", "Keyboards on the five frets", "The kit: four pads and the kick",
                    "Sing it into the microphone"};
                static const char * const diff_what[4] = {"Three frets, slow and few notes", "Four frets, the tune's main notes",
                                                          "All five frets, most of the notes", "Every note the band played"};
                const int arc = step == 1 ? (run.row >= PART_COUNT ? run.row - PART_COUNT + 1 : 0) : run.arcade;
                const int prt = step == 1 ? (run.row < PART_COUNT ? run.row : PART_GUITAR) : run.part;
                const char * name = step == 2 ? diff_name(run.row) : arc ? (arc == 2 ? "Arcade 5-Lane" : "Arcade 4-Lane") : part_name(prt);
                font_draw(ST_CLASSIC ? res.title : res.display, tup(name), cx, y + 24, 46, WHITE, ALIGN_CENTER);
                if (prt != PART_VOCALS || arc) {
                    // its lanes, lit as this difficulty uses them
                    static const uint32_t gem[5] = {RGBA(60, 200, 80, 255), RGBA(225, 60, 50, 255), RGBA(245, 205, 60, 255), RGBA(70, 140, 250, 255),
                                                    RGBA(245, 140, 40, 255)};
                    const int lanes = arc == 1 ? 4 : 5, used = step == 2 && !arc && prt != PART_DRUMS ? (run.row == 0 ? 3 : run.row == 1 ? 4 : 5) : lanes;
                    for (int k = 0; k < lanes; k++) {
                        float gx = cx + (k - (lanes - 1) * 0.5f) * 46, gy = y + 116;
                        ring(gx, gy, 15, 18, k < used ? RGBA(225, 228, 236, 255) : ST_EMPTY);
                        if (k < used)
                            lamp(gx, gy, 14, gem[k], (gem[k] >> 1 & 0x007F7F7Fu) | 0xFF000000u, 26, (gem[k] & 0x00FFFFFFu) | 70u << 24);
                    }
                }
                st_wrap(step == 2 ? (arc || prt == PART_VOCALS || prt == PART_DRUMS
                                         ? (run.row == 0 ? "Slow, with few notes" : run.row == 1 ? "The tune's main notes" : run.row == 2 ? "Most of the notes" : "Everything the song has")
                                         : diff_what[run.row & 3])
                                  : arc ? "The whole band on one chart, on the buttons" : part_what[prt],
                        cx, y + 160, 18, PW - 560, WHITE);
                font_draw(res.ui, "YOUR TOUR SO FAR", cx, y + 246, 12, ST_DIM, ALIGN_CENTER);
                snprintf(t, sizeof(t), "%s", rsize_name[run.size]);
                char * par = strchr(t, '(');
                if (par && par > t)
                    par[-1] = 0;
                if (step == 2) {
                    size_t l = strlen(t);
                    snprintf(t + l, sizeof(t) - l, "  \xC2\xB7  %s", run.arcade ? (run.arcade == 2 ? "Arcade 5-Lane" : "Arcade 4-Lane") : part_name(run.part));
                }
                font_draw_fit(res.ui, t, cx, y + 266, 20, fw, RGBA(120, 220, 140, 255), ALIGN_CENTER);
            }
        }
        static const char * help[] = {"btn_cross", "Pick", "btn_circle", "Back"};
        help_bar(help, 4);
        tour_flat = false, gfx_end();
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
        st_head(PX, PY, PW, "Tour Mode: the end");
        const float pop = 1 + 0.35f * (1 - st_in(0, 0.5f));
        font_draw(ST_FONT, run.won ? "TOUR COMPLETE!" : "TOUR OVER", SCREEN_W / 2, PY + 104 - 26 * pop, 52 * pop,
                  run.won ? RGBA(255, 210, 80, 255) : RGBA(255, 110, 90, 255), ALIGN_CENTER);
        font_draw_fit(res.ui, run.last, SCREEN_W / 2, PY + 146, 18, PW - 80, ST_ROW, ALIGN_CENTER);
        static const char * const lab[4] = {"CHALLENGE", "SHOWS PLAYED", "STARS EARNED", "BEST SCORE"};
        for (int k = 0; k < 4; k++) {
            float x = PX + 60 + k * (PW - 120) / 4, w = (PW - 120) / 4 - 16, y = PY + 184;
            if (portrait_menu)
                w = 212, x = SCREEN_W / 2 - 220 + k % 2 * 228, y = PY + 184 + k / 2 * 96;
            gfx_rect(x, y, w, 84, ST_TILE);
            gfx_rect(x, y, w, 2, run.won ? STC_TICK : ST_LINE);
            font_draw(res.ui, lab[k], x + w / 2, y + 12, 14, ST_DIM, ALIGN_CENTER);
            if (k == 0) {
                snprintf(t, sizeof(t), "%s", tup(rsize_name[run.size]));
                char * par = strchr(t, '(');
                if (par && par > t)
                    par[-1] = 0;
            } else {
                int shows = run.set * 3 + run.song;
                if (run.won && !run.endless && run.set >= RUN_SETS)
                    shows = RUN_SETS * 3;
                snprintf(t, sizeof(t), "%s", st_num((long)((k == 1 ? shows : k == 2 ? run.earned : run.best_score) * st_in(0.3f + 0.15f * k, 0.8f))));
            }
            font_draw_fit(ST_FONT, t, x + w / 2, y + 40, 26, w - 16, WHITE, ALIGN_CENTER);
        }
        // the board it was played on
        const float dy = portrait_menu ? 96 : 0;
        if (portrait_menu)
            menu_want0 = SCREEN_W / 2 - 236, menu_want1 = SCREEN_W / 2 + 236, menu_alone = true;     // (held upright: its middle across the screen)
        font_draw(res.ui, "YOUR PEDALBOARD", SCREEN_W / 2, PY + 284 + dy, 12, ST_DIM, ALIGN_CENTER);
        for (int k = 0; k < RUN_SLOTS; k++) {
            float bx = SCREEN_W / 2 + (k - (RUN_SLOTS - 1) * 0.5f) * 58;
            if (run.pedal[k] >= 0)
                run_badge(bx, PY + 326 + dy, 20, run.pedal[k]);
            else
                gfx_round_rect(bx - 23, PY + 303 + dy, 46, 46, 8, ST_TILE, ST_TILE);
        }
        float by = PY + 362 + dy;
        tap_btn(PX + PW / 2 - 220, by, 440, 46, BTN_CROSS);
        st_btn(PX + PW / 2 - 220, by, 440, 46, true);
        font_draw(ST_FONT, run.won ? "KEEP TOURING (ENDLESS)" : "A NEW TOUR", SCREEN_W / 2, by + 10, 26, WHITE, ALIGN_CENTER);
        if (run.won) {
            tap_btn(PX + PW / 2 - 220, by + 54, 440, 40, BTN_CIRCLE);
            st_btn(PX + PW / 2 - 220, by + 54, 440, 40, false);
            font_draw(ST_FONT, "A NEW TOUR", SCREEN_W / 2, by + 62, 20, ST_ROW, ALIGN_CENTER);
        }
        static const char * help_won[] = {"btn_cross", "Keep touring", "btn_circle", "A new tour"};
        static const char * help_over[] = {"btn_cross", "A new tour"};
        help_bar(run.won ? help_won : help_over, run.won ? 4 : 2);
        tour_flat = false, gfx_end();
        return;
    }
    if (run.view == 6) {
        // the song's breakdown, Stage Tour's: the goals and how they went, the stars from each, the totals
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) {
            ui_sound(SND_UI_SELECT);
            run.view = run.res_next_view, run.row = 0;
            if (pressed & BTN_CIRCLE) {             // (save and leave)
                run_save();
                go(run_online ? S_MLOBBY : S_MAIN), menu_index = 3;     // (back on TOUR)
                tour_flat = false, gfx_end();
                return;
            }
            run_save();
        }
        if (portrait_menu) {
            menu_want0 = PX + 314, menu_want1 = PX + PW - 14;
            menu_sec[0] = PX + 4, menu_sec[1] = PX + 296, menu_sec[2] = PY + 58, menu_sec[3] = PY + 442;
            menu_first = PY + 466;
        }
        st_head(PX, PY, PW, "Tour Mode: Results");
        st_vline(PX + 300, PY + 49, PH - 49);
        for (int k = 0; k < 3; k++) {
            bool met = run.res_met & (1 << k);
            float in = st_in(0.12f * k, 0.35f), y = PY + 64 + k * 128, x = PX + 16 - 40 * (1 - in), w = 268;
            if (in <= 0)
                continue;                   // (they come in one after another)
            gfx_rect(x, y, w, 118, ST_TILE);
            gfx_rect(x, y, w, 24, met ? RGBA(40, 130, 240, 255) : RGBA(180, 50, 40, 255));
            font_draw(res.ui, met ? "SUCCESS" : "FAILED", x + w / 2, y + 3, 17, WHITE, ALIGN_CENTER);
            font_draw_fit(res.ui, run.res_goal[k], x + w / 2, y + 40, 15, w - 20, WHITE, ALIGN_CENTER);
            font_draw(res.ui, "Reward for finishing", x + w / 2, y + 70, 13, met ? RGBA(90, 160, 255, 255) : ST_DIM, ALIGN_CENTER);
            st_cost(x + w / 2 + 14, y + 88, met ? 5 : 0, 17, true);
            if (met) {
                gfx_rect(x, y, w, 1, RGBA(60, 150, 255, 255)), gfx_rect(x, y + 117, w, 1, RGBA(60, 150, 255, 255));
                gfx_rect(x, y, 1, 118, RGBA(60, 150, 255, 255)), gfx_rect(x + w - 1, y, 1, 118, RGBA(60, 150, 255, 255));
            }
        }
        float rx = PX + 320, rw = PW - 340;
        {
            char sh[48];
            int done = run.set * 3 + run.song;
            snprintf(sh, sizeof(sh), "SHOW %d/15", done < 1 ? 1 : done);
            font_draw(ST_FONT, sh, rx, PY + 62, 28, WHITE, ALIGN_LEFT);
            font_draw_fit(res.ui, run.res_song, rx, PY + 96, 15, rw / 2, ST_DIM, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%s - %s", tup(run.arcade ? (run.arcade == 2 ? "Arcade 5-Lane" : "Arcade 4-Lane") : part_name(run.part)),
                     tup(diff_name(run.diff)));
            font_draw(res.ui, t, rx + rw, PY + 70, 15, WHITE, ALIGN_RIGHT);
        }
        static const char * const lab[5] = {"PERFORMANCE", "CROWD GOALS", "BOSS DEBUFFS", "BEFORE", "TOTAL"};
        int val[5] = {run.res_perf, run.res_goals, run.res_boss, run.res_prev, run.stars};
        float cw = rw / 2 - 20;
        for (int k = 0; k < 5; k++) {
            float y = PY + 130 + k * 26 + (k == 4 ? 12 : 0);
            if (k == 4)
                st_hline(rx, y - 8, cw);
            font_draw(res.ui, lab[k], rx, y, k == 4 ? 18 : 15, WHITE, ALIGN_LEFT);
            st_star(rx + cw - 70, y, 15);
            // (what the show earned, then the total counting up to it)
            if (k == 4)
                val[k] = run.res_prev + (int)((run.stars - run.res_prev) * st_in(0.5f, 0.9f));
            snprintf(t, sizeof(t), k < 3 ? "+%d" : "%d", val[k]);
            font_draw(res.ui, t, rx + cw, y, k == 4 ? 18 : 15, WHITE, ALIGN_RIGHT);
        }
        {
            float x2 = rx + rw / 2 + 10;
            font_draw(res.ui, "THIS SHOW", x2, PY + 130, 15, WHITE, ALIGN_LEFT);
            snprintf(t, sizeof(t), "+%s", st_num(run.res_score));
            font_draw(res.ui, t, x2 + cw, PY + 130, 15, WHITE, ALIGN_RIGHT);
            font_draw(res.ui, "BEFORE", x2, PY + 156, 15, WHITE, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%s", st_num(run.score_total - run.res_score));
            font_draw(res.ui, t, x2 + cw, PY + 156, 15, WHITE, ALIGN_RIGHT);
            // (level with the stars' total)
            st_hline(x2, PY + 238, cw);
            font_draw(res.ui, "TOTAL", x2, PY + 246, 18, WHITE, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%s", st_num(run.score_total - run.res_score + (long)(run.res_score * st_in(0.5f, 0.9f))));
            font_draw(res.ui, t, x2 + cw, PY + 246, 18, WHITE, ALIGN_RIGHT);
            font_draw(res.ui, "STARS", rx + cw, PY + 112, 12, ST_DIM, ALIGN_RIGHT);
            font_draw(res.ui, "SCORE", x2 + cw, PY + 112, 12, ST_DIM, ALIGN_RIGHT);
        }
        // the pedalboard as tiles
        for (int k = 0; k < RUN_SLOTS; k++) {
            const float tw = (rw - 24) / 4;
            float tx = rx + k * (tw + 8), ty = PY + 286;
            gfx_rect(tx, ty, tw, 72, ST_TILE);
            if (run.pedal[k] >= 0) {
                run_badge(tx + 28, ty + 36, 17, run.pedal[k]);
                font_draw_fit(res.ui, tup(rpedal[run.pedal[k]].name), tx + 54, ty + 18, 14, tw - 60, WHITE, ALIGN_LEFT);
                static const char * const roman[4] = {"", "Level I", "Level II", "Level III"};
                int lv = run.plevel[k] < 1 ? 1 : run.plevel[k] > 3 ? 3 : run.plevel[k];
                font_draw_fit(res.ui, k == 0 && lv == 1 ? "Signature" : roman[lv], tx + 54, ty + 38, 12, tw - 60, ST_DIM, ALIGN_LEFT);
            } else
                font_draw(res.ui, "Empty", tx + tw / 2, ty + 28, 13, ST_DIM, ALIGN_CENTER);
        }
        tap_btn(rx, PY + 372, rw, 44, BTN_CROSS);
        tap_btn(rx, PY + 420, rw, 40, BTN_CIRCLE);
        st_btn(rx, PY + 372, rw, 44, true);
        font_draw(ST_FONT, "CONTINUE", rx + rw / 2, PY + 380, 26, WHITE, ALIGN_CENTER);
        st_btn(rx, PY + 420, rw, 40, false);
        font_draw(ST_FONT, "SAVE AND LEAVE", rx + rw / 2, PY + 428, 20, ST_ROW, ALIGN_CENTER);
        static const char * help[] = {"btn_cross", "Continue", "btn_circle", "Save and leave"};
        help_bar(help, 4);
        tour_flat = false, gfx_end();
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
        snprintf(t, sizeof(t), "Set %d cleared: your reward", run.set);
        st_head(PX, PY, PW, t);
        st_vline(PX + 560, PY + 49, PH - 49);
        menu_first = PY + 344;
        menu_sec[0] = PX + 562, menu_sec[1] = PX + PW, menu_sec[2] = PY + 90, menu_sec[3] = PY + 460;
        font_draw(ST_FONT, "THE BOSS IS BEATEN. PICK ONE:", PX + 280, PY + 70, 20, ST_DIM, ALIGN_CENTER);
        for (int i = 0; i < 3; i++) {
            float y = PY + 110 + i * 76;
            bool on = i == run.row;
            tap_item(PX + 20, y, 520, 64, i - run.row);
            st_btn(PX + 20, y, 520, 64, on);
            if (i == 0) {
                run_badge(PX + 52, y + 32, 18, run.reward_pedal);
                snprintf(t, sizeof(t), "FREE PEDAL: %s", tup(rpedal[run.reward_pedal].name));
                font_draw_fit(ST_FONT, t, PX + 84, y + 20, 22, 440, WHITE, ALIGN_LEFT);
            } else if (i == 1) {
                st_star(PX + 38, y + 18, 28);
                snprintf(t, sizeof(t), "%d STARS", 15 + 2 * run.set);
                font_draw(ST_FONT, t, PX + 84, y + 20, 22, WHITE, ALIGN_LEFT);
            } else {
                run_cons_badge(PX + 52, y + 32, 18, 0);
                font_draw(ST_FONT, "ENCORE SHIELD", PX + 84, y + 20, 22, WHITE, ALIGN_LEFT);
            }
        }
        {
            float cx = PX + 560 + (PW - 560) / 2;
            const char * what = run.row == 0 ? NULL : run.row == 1 ? "Stars to spend in the store" : rcons[0].what;
            if (run.row == 0) {
                run_badge(cx, PY + 170, 56, run.reward_pedal);
                two_said(t, sizeof(t), pedal_up(run.reward_pedal, 1), ", but ", pedal_down(run.reward_pedal, 1), true);
                st_wrap(t, cx, PY + 260, 17, PW - 620, WHITE);
            } else {
                if (run.row == 1)
                    st_star(cx - 50, PY + 120, 100);
                else {
                    run_cons_badge(cx, PY + 170, 56, 0);
                }
                st_wrap(what, cx, PY + 260, 17, PW - 620, WHITE);
            }
            st_cost(cx + 30, PY + 420, run.stars, 30, true);
        }
        static const char * help[] = {"btn_cross", "Take it", "btn_up", "Choose"};
        help_bar(help, 4);
        tour_flat = false, gfx_end();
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
                    say(bt("Your pedalboard's full: sell one first ({S})")), ui_sound(SND_UI_BACK);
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
        st_head(PX, PY, PW, "Tour Store");
        const float c1 = PX + 320, c2 = PX + 620;
        if (portrait_menu) {
            menu_want0 = PX + 8, menu_want1 = c2 - 8;       // (held upright: what's for sale and what it does, the board under them)
            menu_sec[0] = c2 + 2, menu_sec[1] = PX + PW, menu_sec[2] = PY + 54, menu_sec[3] = PY + 380;
            menu_first = PY + 460;
        }
        st_vline(c1, PY + 49, PH - 49);
        st_vline(c2, PY + 49, PH - 49);
        font_draw(ST_FONT, "FOR SALE", PX + 160, PY + 62, 24, WHITE, ALIGN_CENTER);
        for (int i = 0; i < n; i++) {
            float y = PY + 100 + i * 50;
            bool on = i == run.row;
            tap_item(PX + 14, y, 292, 44, i - run.row);
            st_btn(PX + 14, y, 292, 44, on);
            uint32_t tc = on ? WHITE : ST_ROW;
            if (i < 3) {
                int pd = run.offer[i];
                if (pd < 0) {
                    font_draw(res.ui, "SOLD", PX + 160, y + 12, 18, RGBA(90, 98, 118, 255), ALIGN_CENTER);
                    continue;
                }
                run_badge(PX + 36, y + 22, 13, pd);
                font_draw_fit(res.ui, tup(rpedal[pd].name), PX + 58, y + 12, 18, 170, tc, ALIGN_LEFT);
                st_cost(PX + 294, y + 12, run_price(rpedal[pd].cost), 18, run.stars >= run_price(rpedal[pd].cost));
            } else if (i == 3) {
                int c = run.offer_cons;
                if (c < 0) {
                    font_draw(res.ui, "SOLD", PX + 160, y + 12, 18, RGBA(90, 98, 118, 255), ALIGN_CENTER);
                    continue;
                }
                run_cons_badge(PX + 36, y + 22, 13, c);
                font_draw_fit(res.ui, tup(rcons[c].name), PX + 58, y + 12, 18, 170, tc, ALIGN_LEFT);
                st_cost(PX + 294, y + 12, run_price(rcons[c].cost), 18, run.stars >= run_price(rcons[c].cost));
            } else if (i == 4) {
                run_cons_badge(PX + 36, y + 22, 13, 1);
                font_draw(res.ui, "REFRESH ITEMS", PX + 58, y + 12, 18, tc, ALIGN_LEFT);
                st_cost(PX + 294, y + 12, 5, 18, run.stars >= 5);
            } else if (i == 5) {
                if (up_slot >= 0) {
                    snprintf(t, sizeof(t), "UPGRADE %s", tup(rpedal[run.pedal[up_slot]].name));
                    run_badge(PX + 36, y + 22, 13, run.pedal[up_slot]);
                    font_draw_fit(res.ui, t, PX + 58, y + 12, 18, 170, tc, ALIGN_LEFT);
                    st_cost(PX + 294, y + 12, up_cost, 18, run.stars >= up_cost);
                } else
                    font_draw(res.ui, "PEDALS ALL MAXED", PX + 160, y + 12, 18, RGBA(90, 98, 118, 255), ALIGN_CENTER);
            } else
                font_draw(ST_FONT, "NEXT SHOW", PX + 160, y + 10, 22, tc, ALIGN_CENTER);
        }
        // the middle: your stars, the chosen thing big, its name, what kind of thing it is and what it does - the good
        // and the bad on lines of their own (the user: "upgrades on tour mode i dont understand": a sentence of
        // "x, but y" under a badge didn't say what a pedal is, nor what a level does)
        {
            float cx = (c1 + c2) / 2, mw = c2 - c1 - 36;
            st_cost(cx + 34, PY + 62, run.stars, 28, true);
            font_draw(res.ui, "YOUR STARS", cx, PY + 96, 12, ST_DIM, ALIGN_CENTER);
            const char * kind = NULL, * name = NULL, * good = NULL, * bad = NULL, * note = NULL;
            char nb[96], gb[160];
            if (run.row < 3 && run.offer[run.row] >= 0) {
                int pd = run.offer[run.row];
                run_badge(cx, PY + 170, 48, pd);
                name = rpedal[pd].name, good = pedal_up(pd, 1), bad = pedal_down(pd, 1)[0] ? pedal_down(pd, 1) : NULL;
                kind = "PEDAL  -  STAYS ON YOUR BOARD ALL TOUR";
            } else if (run.row == 3 && run.offer_cons >= 0) {
                run_cons_badge(cx, PY + 170, 48, run.offer_cons);
                name = rcons[run.offer_cons].name, good = rcons[run.offer_cons].what;
                kind = "ITEM  -  USED ONCE";
            } else if (run.row == 4) {
                name = "Refresh items", kind = "NEW STOCK";
                good = "Three new pedals and a new item on the shelves in place of these";
            } else if (run.row == 5 && up_slot >= 0) {
                int lv = run.plevel[up_slot] < 1 ? 1 : run.plevel[up_slot];
                static const char * const roman[4] = {"", "I", "II", "III"};
                run_badge(cx, PY + 170, 48, run.pedal[up_slot]);
                snprintf(nb, sizeof(nb), "%s  %s > %s", rpedal[run.pedal[up_slot]].name, roman[lv], roman[lv + 1]);
                name = nb, kind = "UPGRADE A PEDAL YOU HAVE";
                good = pedal_up(run.pedal[up_slot], lv + 1);
                bad = pedal_down(run.pedal[up_slot], lv + 1)[0] ? pedal_down(run.pedal[up_slot], lv + 1) : NULL;
                note = "Your lowest pedal is upgraded first; level III is the top";
            } else if (run.row == 5) {
                name = "All maxed", kind = "UPGRADE", note = "Every pedal you have is at level III";
            } else if (run.row == 6) {
                name = "Next show", kind = "LEAVE THE STORE", note = "Unspent stars are kept for the next store";
            }
            if (!name) {
                // (bought: an empty column looked broken)
                gfx_round_rect(cx - 55, PY + 115, 110, 110, 18, ST_TILE, ST_TILE);
                name = "Sold", kind = "GONE FROM THE SHELF", note = "Refresh items for new ones, or come back after the next show";
            }
            float y = PY + 226;
            if (name) {
                font_draw_fit((ST_CLASSIC ? res.title : res.display), tup(name), cx, y, 30, mw, WHITE, ALIGN_CENTER);
                y += 36;
            }
            if (kind) {
                font_draw_fit(res.ui, kind, cx, y, 13, mw, RGBA(255, 186, 64, 255), ALIGN_CENTER);
                y += 30;
            }
            if (good) {
                char g2[160];
                snprintf(g2, sizeof(g2), "%s%s", good[0] == '+' ? "" : "+  ", good);     // ("+1 multiplier" has its own)
                snprintf(gb, sizeof(gb), "%s", g2);
                st_wrap(gb, cx, y, 17, mw, RGBA(130, 226, 150, 255));
                y += font_width(res.ui, gb, 17) > mw ? 46 : 26;
            }
            if (bad) {
                snprintf(gb, sizeof(gb), "-  %s", bad);
                st_wrap(gb, cx, y, 17, mw, RGBA(255, 132, 112, 255));
                y += font_width(res.ui, gb, 17) > mw ? 46 : 26;
            }
            if (note)
                st_wrap(note, cx, y + 6, 14, mw, ST_DIM);
            if (run.last[0])
                font_draw_fit(res.ui, run.last, cx, PY + 420, 14, c2 - c1 - 30, RGBA(120, 220, 140, 255), ALIGN_CENTER);
        }
        st_inventory(c2, PY + 62, PX + PW - c2);
        static const char * help[] = {"btn_cross", "Buy", "btn_square", "Sell a pedal", "btn_circle", "Leave the store"};
        help_bar(help, 6);
        tour_flat = false, gfx_end();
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
        go(run_online ? S_MLOBBY : S_MAIN), menu_index = 3;     // (back on TOUR)
        tour_flat = false, gfx_end();
        return;
    }
    if (pressed & BTN_TRIANGLE) {
        ui_sound(SND_UI_SELECT);
        run.view = 1, run.row = 0;
    }
    bool boss = run.song == 2;
    st_head(PX, PY, PW, "Tour Progress");
    const float split = PX + 500;
    st_vline(split, PY + 49, PH - 49);
    menu_first = PY + 474;              // (held upright: the tracks across the screen, the next show's card alone under them)
    menu_sec[0] = split + 1, menu_sec[1] = PX + PW, menu_sec[2] = PY + 50, menu_sec[3] = PY + 466;
    st_runline(PX, PY + 60, 500);
    st_shows(PX + 28, PY + 112);
    font_draw(ST_FONT, boss ? "BOSS SHOW! CHOOSE YOUR TRACK..." : "CHOOSE THE NEXT TRACK...", PX + 250, PY + 182, 24,
              boss ? RGBA(255, 120, 100, 255) : WHITE, ALIGN_CENTER);
    for (int k = 0; k < 3; k++) {
        float y = PY + 222 + k * 52;
        bool on = k == run.row;
        int idx = songs_find(run.choice[k]);
        const Song * s = idx >= 0 ? songs_get(idx) : NULL;
        tap_item(PX + 20, y, 460, 46, k - run.row);
        st_btn(PX + 20, y, 460, 46, on);
        if (!s) {
            font_draw(ST_FONT, "-", PX + 250, y + 11, 22, ST_ROW, ALIGN_CENTER);
            continue;
        }
        // its cover, its name, who it's by; how long it is
        draw_cover(thumb_get(s), PX + 26, y + 3, 40);
        font_draw_shrink(ST_FONT, tup(s->name), PX + 78, y + 4, 20, 0.75f, 336, on ? WHITE : ST_ROW, ALIGN_LEFT);
        font_draw_fit(res.ui, s->artist, PX + 78, y + 27, 13, 336, on ? RGBA(255, 226, 180, 255) : ST_DIM, ALIGN_LEFT);
        snprintf(t, sizeof(t), "%d:%02d", s->length_ms / 60000, s->length_ms / 1000 % 60);
        font_draw(res.ui, t, PX + 470, y + 15, 15, on ? WHITE : ST_DIM, ALIGN_RIGHT);
    }
    // the debuffs and the goals under the tracks
    {
        float y = PY + 386;
        if (run.ndebuff) {
            char db[160] = "";
            for (int k = 0; k < run.ndebuff; k++) {
                size_t l = strlen(db);
                snprintf(db + l, sizeof(db) - l, "%s%s", k ? ", " : "", rdebuff[run.debuff[k]]);
            }
            snprintf(t, sizeof(t), "%s: %s", boss ? "BOSS DEBUFFS" : "DEBUFF", tup(db));
            font_draw_fit(res.ui, t, PX + 250, y, 15, 460, RGBA(255, 120, 100, 255), ALIGN_CENTER);
            y += 22;
        }
        for (int k = 0; k < 3; k++) {
            char goal[80];
            run_goal_text(k, goal, sizeof(goal));
            gfx_rect(PX + 24, y + 5, 6, 6, STC_TICK);
            font_draw_fit(res.ui, goal, PX + 38, y, 14, 380, ST_ROW, ALIGN_LEFT);
            st_cost(PX + 476, y, 5, 14, true);
            y += 19;
        }
    }
    // the right: the next show's track - its radar, its card
    {
        int idx = songs_find(run.choice[run.row]);
        const Song * s = idx >= 0 ? songs_get(idx) : NULL;
        const float rx = split + 20, rw = PX + PW - split - 40;
        font_draw(res.ui, boss ? "BOSS SHOW" : "NEXT SHOW", rx, PY + 60, 15, boss ? RGBA(255, 120, 100, 255) : ST_DIM, ALIGN_LEFT);
        const char * at = res_venue_title(run_zones[run.set % 5]);
        if (at)
            font_draw_fit(res.ui, at, rx + rw, PY + 60, 15, rw - 110, ST_ROW, ALIGN_RIGHT);
        if (s) {
            // the cover, and the song beside it
            const float cs = 144, cy = PY + 86, tx = rx + cs + 18, tw = rw - cs - 18;
            uint32_t edge = boss ? RGBA(210, 70, 55, 255) : ST_CLASSIC ? RGBA(168, 118, 66, 255) : RGBA(90, 100, 124, 255);
            gfx_rect(rx - 1, cy - 1, cs + 2, cs + 2, edge);
            draw_cover(thumb_get(s), rx, cy, cs);
            font_draw_shrink(ST_CLASSIC ? res.title : res.display, tup(s->name), tx, cy + 2, 30, 0.6f, tw, WHITE, ALIGN_LEFT);
            font_draw_fit(res.ui, s->artist, tx, cy + 42, 18, tw, ST_CLASSIC ? RGBA(255, 200, 90, 255) : RGBA(110, 170, 255, 255), ALIGN_LEFT);
            if (s->album[0])
                font_draw_fit(res.ui, s->album, tx, cy + 68, 14, tw, ST_DIM, ALIGN_LEFT);
            if (s->year[0])
                font_draw_fit(res.ui, s->year, tx, cy + 88, 14, tw, ST_DIM, ALIGN_LEFT);
            snprintf(t, sizeof(t), "%d:%02d", s->length_ms / 60000, s->length_ms / 1000 % 60);
            font_draw(res.ui, t, tx, cy + cs - 20, 17, WHITE, ALIGN_LEFT);
        }
        float rv[5], rating;
        if (s && song_radar(s, run.arcade ? PART_GUITAR : run.part, run.diff, rv, &rating))
            st_radar(rx + 116, PY + 326, 54, rv, rating, rx + 232, rw - 232);
        if (run.last[0])
            font_draw_fit(res.ui, run.last, rx + rw / 2, PY + 402, 14, rw, RGBA(120, 220, 140, 255), ALIGN_CENTER);
        // the pedalboard along the right column's foot, and the items held at its right
        for (int k = 0; k < RUN_SLOTS; k++) {
            float bx = rx + 16 + k * 40;
            if (run.pedal[k] >= 0)
                run_badge(bx, PY + 442, 14, run.pedal[k]);
            else
                gfx_round_rect(bx - 16, PY + 426, 32, 32, 5, ST_TILE, ST_TILE);
        }
        int held[3] = {run.cons[0], run.cons[3], run.hype};
        static const int which[3] = {0, 3, 2};
        float ix = rx + rw - 16;
        for (int k = 2; k >= 0; k--)
            if (held[k]) {
                run_cons_badge(ix, PY + 442, 14, which[k]);
                if (held[k] > 1) {
                    snprintf(t, sizeof(t), "x%d", held[k]);
                    font_draw_shadow(res.ui, t, ix + 18, PY + 446, 13, WHITE, ALIGN_RIGHT);
                }
                ix -= 40;
            }
    }
    static const char * help[] = {"btn_cross", "Play", "btn_up", "Choose", "btn_triangle", "Store", "btn_circle", "Save and leave"};
    help_bar(help, 8);
    tour_flat = false, gfx_end();
    if ((pressed & BTN_CROSS) && run.choice[run.row][0]) {
        ui_sound(SND_UI_SELECT);
        run_pick = run.row;
        sel = songs_find(run.choice[run_pick]);
        if (sel < 0) {
            run_deal();
            return;
        }
        Song * song = songs_get(sel);
        if (run_online) {
            mt_choose(song);
            go(S_MLOBBY);
            return;
        }
        arcade_mode = run.arcade != 0;
        if (run.arcade)
            cfg.arcade = run.arcade;
        open_select(song);
        if (!run.arcade)
            sel_part = run.part;
        else
            for (int i = 0; i < PART_COUNT; i++)
                if (i != PART_VOCALS && (sel_diffs[i] & (1 << run.diff))) {
                    sel_part = i;
                    break;
                }
        sel_diff = run.diff;
        run_ready = true;
        duo_mode = PM_COOP;
        lobby_go(song, LS_READY);
        say("Co-op: press X on each extra controller to join");
    }
}
