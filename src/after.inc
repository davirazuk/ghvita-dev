// after.inc - what goes on on the stage once a song's over (game.c's).
//
// A song that was lost stopped the picture dead: everybody stood as they were at the last note, the screen went red, and there was a table of numbers. One that was won had three seconds of its last chord, and then
// the same table over a photograph of the stage. World Tour filmed its musicians at both (disc_ends): they celebrate, each in their own way or all four together; or they take it out on the amps, on the crowd, and
// on whoever it was lost by - which, when it's you, is yours. The stage goes on behind the results for as long as they're up, out of their way to one side, and its camera goes round the band.
// (what there is to know of it, `after`, is declared with the rest of the game's)

static bool after_off(void)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOAFTER") != NULL;        // tests: as before
    return off;
#else
    return false;
#endif
}

static bool after_can(void)
{
    return !after_off() && G.venue3d && !G.unstaged && !G.arcade && !duo.on && !versus.on && !battle.on && !practice.on && !G.replaying && rem_n <= 0 && (!G.view_mode || after.state == AFTER_RESULTS) &&
           (G.band3d[1] || G.band3d[2] || G.band3d[3]);
}

static void after_clear(void)
{
    if (after.state == AFTER_RESULTS)
        G.view_mode = 0;
    disc_drum_close(after.drums);
    memset(&after, 0, sizeof(after));
}

// one of them does that, from then on. in: how long they take into it
static bool after_do(int r, const DiscEnd * e, double at, float in)
{
    if (!r) {
        DiscDrum * dd = disc_end_open(G.perf_rocker[0], e->key, at);
        if (!dd)
            return false;
        disc_drum_close(after.drums);
        after.drums = dd, after.drums_at = at, after.drums_till = at + e->len_ms / 1000.0;
    } else {
        const DiscPlan p = {at, e->key, 1, e->len_ms, false};
        if (G.perf[r]) {
            if (!disc_perf_more(G.perf[r], &p, in))
                return false;
        } else if (!(G.perf[r] = disc_perf_plan(G.perf_rocker[r], r, &p, 1)))
            return false;
        else
            disc_perf_quick(G.perf[r], in);
    }
    after.till[r] = at + e->len_ms / 1000.0;
    after.rest[r] = 2.5 + (rand() % 100) * 0.05;
    memmove(after.had[r] + 1, after.had[r], sizeof(after.had[r]) - sizeof(after.had[r][0]));
    after.had[r][0] = e->key;
    plat_log("after: %s at %.2f", e->name, at);
    return true;
}

// what each of them does next: all four in one of those made together (scene), or each their own. only: one of them alone (-1 everybody)
static void after_turn(double at, int scene, int only)
{
    enum { MOST = 64 };
    static DiscEnd e[MOST];
    const char kind = after.lost ? 'L' : 'W';
    const char * force = NULL;
#ifndef __vita__
    force = getenv("GHV_AFTERCLIP");        // tests: the ones with this in their name
#endif
    char taken[4][48] = {{0}};
    for (int r = 0; r < 4; r++) {
        if ((only >= 0 && r != only) || !G.band3d[r] || !G.perf_rocker[r][0])
            continue;
        const int n = disc_ends(r, e, MOST);
        int fit[MOST], k = 0;
        for (int pass = 0; pass < 2 && !k; pass++)
            for (int i = 0; i < n; i++) {
                if (force) {
                    if (strstr(e[i].name, force))
                        fit[k++] = i;
                    continue;
                }
                if (e[i].kind != kind || e[i].scene != scene)
                    continue;
                if (!scene) {
                    // (not what somebody else is doing just now, nor what they did a moment ago; and nobody goes home while the band's still up there)
                    bool no = strstr(e[i].name, "walkoff") != NULL;
                    for (int q = 0; q < 4 && !no && !pass; q++)
                        no = e[i].key == after.had[r][q] || (taken[q][0] && !strcmp(e[i].name + 2, taken[q]));
                    if (no)
                        continue;
                }
                fit[k++] = i;
            }
        if (!k)
            continue;
        const DiscEnd * p = &e[fit[rand() % k]];
        if (strlen(p->name) > 2)
            snprintf(taken[r], sizeof(taken[r]), "%s", p->name + 2);
        // (each by themselves: not all on the same frame)
        double from = at + (scene || only >= 0 ? 0 : (rand() % 100) * 0.006);
        if (r == 1 && !after.lost)
            while (from < at + 6 && vox_busy(from, from + 0.4))
                from += 0.25;               // (the last word first)
        after_do(r, p, from, after.lost ? 0.30f : 0.55f);
    }
    after.turns++;
}

static void after_begin(bool lost)
{
    if (after.state || !after_can())
        return;                         // (an import without the disc's own: they stop, and stand there, and the results come up beside them all the same)
    after_clear();
    after.state = AFTER_STAGE, after.lost = lost, after.t0 = G.t;
    int there = 0;
    for (int r = 0; r < 4; r++)
        there += G.band3d[r] && G.perf_rocker[r][0];
    for (int r = 1; r < 4; r++)
        disc_perf_cut(G.perf[r], G.t + BAND_LEAD + 0.1, lost);
    int scene = 0;
    if (there == 4)
        scene = lost ? (rand() % 10 < 6 ? 10 + member_me() : rand() % 10 < 7 ? 1 + rand() % 2 : 0) : rand() % 10 < 6 ? 1 + rand() % 3 : 0;
#ifndef __vita__
    if (getenv("GHV_AFTERSCENE"))
        scene = atoi(getenv("GHV_AFTERSCENE"));
#endif
    after_turn(G.t + BAND_LEAD + (lost ? 0.10 : 0.20), scene, -1);
    if (G.wt)
        wtcam_over(G.t, lost, lost ? 1.1 : 0.6);
}

// each frame of it: whoever's done, and has stood about a while, does something else
static void after_tick(void)
{
    if (!after.state)
        return;
    for (int r = 0; r < 4; r++)
        if (after.till[r] > 0 && G.t > after.till[r] + after.rest[r] && G.t - after.t0 < 240)
            after.till[r] = 0, after_turn(G.t + BAND_LEAD + 0.05, 0, r);
}

// And before a song: the four of them getting ready for it, as World Tour filmed them once - the singer has the crowd clapping over their heads, the others look round at each other, and then they're in place. It's
// twelve seconds of theirs; as much of its end as there's time for, its last moment on the first note anybody plays
static void before_begin(void)
{
    for (int r = 0; r < 4; r++)
        disc_drum_close(before.act[r]), before.act[r] = NULL;
#ifndef __vita__
    if (getenv("GHV_NOBEFORE"))
        return;
#endif
    if (!after_can() || !disc_ends_there())
        return;
    for (int r = 0; r < 4; r++)
        if (!G.band3d[r] || !G.perf_rocker[r][0])
            return;
    // (the first of the guitars' notes, or of the words: whoever's first has them all in place. The drummer has his own: he's often counting the song in well before the rest)
    double first[2] = {1e9, 1e9};
    for (int r = 0; r < 4; r++) {
        const Part * p = r == 1 ? NULL : G.band_part[r].part;
        if (p && p->note_count)
            first[!r] = fmin(first[!r], p->notes[0].time / 1e6);
    }
    for (double t = 0; vox_end() > 0 && t < first[0] && t < 30; t += 0.1)
        if (vox_busy(t, t + 0.1))
            first[0] = t;
    enum { MOST = 64 };
    static DiscEnd e[MOST];
    for (int r = 0; r < 4; r++) {
        const double by = first[!r];
        if (by > 1e8 || by + G.lead_in < 1.6)
            continue;
        const int n = disc_ends(r, e, MOST);
        for (int i = 0; i < n && !before.act[r]; i++) {
            if (e[i].kind != 'I')
                continue;
            const double at = by - 0.10 - e[i].len_ms / 1000.0;
            const DiscPlan p = {at, e[i].key, 1, e[i].len_ms, false};
            before.act[r] = r ? disc_perf_plan(G.perf_rocker[r], r, &p, 1) : disc_end_open(G.perf_rocker[0], e[i].key, at);
            if (r)
                disc_perf_quick(before.act[r], 0.01f);
            before.till[r] = by;
        }
    }
    plat_log("before: getting ready till %.2f, the drummer till %.2f", first[0], first[1]);
}

// whose turn it is before the song, for one of the three who stand (NULL: nobody's)
static DiscDrum * before_perf(int r)
{
    return before.act[r] && G.t < before.till[r] ? before.act[r] : NULL;
}

// What the drummer's at beside the song, getting ready for it or over it, and how far into it he is (0 not at it)
static float extra_drums(DiscDrum ** of)
{
    if (before.act[0] && G.t < before.till[0]) {
        *of = before.act[0];
        const float k = clamp01((float)(before.till[0] - 0.15 - G.t - BAND_LEAD) / 0.6f);
        return k * k * (3 - 2 * k);
    }
    *of = after.drums;
    if (!after.state || !after.drums)
        return 0;
    const double t = G.t + BAND_LEAD;
    const float in = clamp01((float)(t - after.drums_at) / 0.45f), out = clamp01((float)(after.drums_till - 0.1 - t) / 0.6f), k = fminf(in, out);
    return k * k * (3 - 2 * k);
}

// The picture moved over so that whoever it's of stands in the half that's free: World Tour's shots have them to the left of its highway, which was under the results. At a cut at once; as they move, slowly after them
static void after_aside(CineCam * c)
{
    if (after.state != AFTER_RESULTS && after.aside < 0.001f)
        return;
    if (wt_track_cam() && G.wtv.a.look >= 0 && G.wt_aimed)
        return;                         // (aimed there by the shot itself: wt_frame)
    static double key, at_t;
    static float now;
    float at[3];
    cine_target(at);
    const Band3DDraw cam = {.cx = c->cx, .cy = c->cy, .ppm = c->ppm, .cam_yaw = c->yaw, .cam_pitch = c->pitch, .cam_dist = c->dist, .cam_roll = c->roll, .pos = {-at[0], -at[1], -at[2]}};
    const float want = SCREEN_W * 0.775f;
    const int who = wt_track_cam() ? G.wtv.a.who : G.cine_shot != CS_LINE ? G.cine_who : -1;
    float sum = 0, all = 0, one = -1e9f;
    for (int r = 0; r < 4; r++) {
        float x, y, ppm;
        if (!G.band3d[r] || G.live_chest[r][1] == 0 || !band3d_screen(&cam, G.live_chest[r], &x, &y, &ppm) || x < -SCREEN_W * 0.6f || x > SCREEN_W * 1.6f)
            continue;
        if (r == who)
            one = x;
        // (the nearer they are the more they count)
        const float w = ppm * (r == member_me() ? 1.5f : 1);
        sum += x * w, all += w;
    }
    // (a close shot is of one of them; a wide one of everybody there, as far as there's room)
    float to = one > -1e8f ? want - one : all > 0 ? want - sum / all : SCREEN_W * 0.235f;
    to = to < -SCREEN_W * 0.10f ? -SCREEN_W * 0.10f : to > SCREEN_W * 0.48f ? SCREEN_W * 0.48f : to;
    const double k = cine_key();
    if (k != key)
        key = k, now = to;
    else if (G.t != at_t)
        now += (to - now) * ease(0.02f);
    at_t = G.t;
    c->cx += now * after.aside * after.aside * (3 - 2 * after.aside);
}

// The song's over and its results come up: whether the stage goes on behind them (then it's drawn with game_after_draw till game_stop). False: as it always was, a picture of it
bool game_after(bool lost)
{
    if (!after_can() || !after.state)
        return false;
    after.state = AFTER_RESULTS, after.lost = lost;
    G.view_mode = 2;
    return true;
}

bool game_after_on(void)
{
    return after.state == AFTER_RESULTS;
}

bool game_after_soon(void)
{
    return after.state == AFTER_STAGE;
}

void game_after_draw(void)
{
    const float step = fminf(G.fstep > 0 ? G.fstep : 1, 6);
    G.ustep = step;
    G.t += step / 60;
    after.aside = fminf(1, after.aside + step / 60 / 0.7f);
    G.miss_pulse *= powf(0.9f, step), G.hit_pulse *= powf(0.9f, step);
    keep_beat(false);
    house_tick();
    after_tick();
    game_draw();
}
