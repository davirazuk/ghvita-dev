// Guitar Hero's ways of playing against each other past the plain race, the battle and the band: the face-offs, and Guitar Hero 5's party
// games. Included by game.c, on top of duo and net: every player here - at this device or at another - has a state of their own (duo_state) that
// their own notes were judged in, frame by frame, so what a mode counts is worked out from those by the same rules at the same moments of the
// song on every device, and nothing more goes over the network. party_step runs in each player's state after each of their frames.
//
// The song is cut in stretches (its own sections, short ones joined and long ones cut at a bar), and most modes decide something at each one's end.

static const struct { const char * name, * how; } party_modes[PM_COUNT] = {
    {"Versus", "A race: the higher score wins."},
    {"Battle", "Star Power phrases become attacks thrown at the others. Empty their meters to win."},
    {"Co-op", "One band, one score. If one of you runs out of meter, the other carries you."},
    {"Face-Off", "You take turns: each stretch of the song is one player's, the last is everybody's. The higher score wins."},
    {"Pro Face-Off", "Everybody plays the same part at the same difficulty, every note of it. The higher score wins."},
    {"Streakers", "Every 10 notes in a row pay, and a longer streak pays more. A miss starts you over."},
    {"Perfectionist", "Each stretch of the song goes to whoever hits the most of their notes in it. All of them pays extra."},
    {"Do or Die", "Three misses and you sit out till the next stretch. Every stretch you're still standing at the end of pays."},
    {"Elimination", "The lowest score of each round is out. The last one standing wins. (Two players: three lives each.)"},
    {"Momentum", "Play well and your notes get harder, miss and they ease off. Harder notes are worth more, and the higher score wins."},
};

const char * party_name(int mode) { return party_modes[mode < 0 || mode >= PM_COUNT ? 0 : mode].name; }
const char * party_how(int mode) { return party_modes[mode < 0 || mode >= PM_COUNT ? 0 : mode].how; }

#define PARTY_SECS 64
#define PARTY_DOWN 3            // misses that put you out of a stretch (Do or Die)
#define PARTY_UP_RUN 20         // notes in a row that bring harder ones (Momentum), and misses that ease them
#define PARTY_EASE 4

typedef struct { double t0, t1; char name[40]; } PartySec;
typedef struct { int hits, misses; double score; } PartyRun;
typedef struct {
    int order;                  // whose turn is whose: the same on every device
    long points;
    int tens;                   // tens of the streak already paid
    int lives;                  // Elimination between two
    int place;                  // 0 while they're in; else what they came in
    bool sat;                   // out till the next stretch
    int sec;                    // the stretch they're in, by their own notes
    PartyRun from, run[PARTY_SECS];
    int gain;                   // the last points won, and when (told by their name)
    double gain_t;
    int up_from, ease;          // Momentum: the streak the next step up counts from, misses since the last step
    Part * part;                // and the part made of the difficulties played (its notes its own)
} PartyOne;
static struct {
    int mode, n, nsec, done;    // done: stretches decided
    PartySec sec[PARTY_SECS];
    PartyOne p[DUO_MAX];
    int cut_n;                  // Elimination's rounds, and the stretch each ends with
    int cut[DUO_MAX];
    char told[96];              // what's just been decided, and when
    double told_t, over_t;      // over_t: when one was left alone (0: not yet)
} pty;

static bool party_on(void)
{
    return pty.mode >= PM_FACEOFF && duo.on;
}

static const char * party_who(int w)
{
    static char t[4][24];
    if (net.on && w == 0)
        snprintf(t[0], sizeof(t[0]), "You");
    else if (net.on)
        snprintf(t[w], sizeof(t[w]), "%.23s", rem_at(w) > 0 ? rem[rem_at(w)].name : versus.name);
    else
        snprintf(t[w], sizeof(t[w]), "Player %d", w + 1);
    return t[w];
}

static void party_tell(const char * text)
{
    snprintf(pty.told, sizeof(pty.told), "%s", text);
    pty.told_t = duo_state(0)->t;
    plat_log("party: %.1f s: %s", pty.told_t, text);
}

static void party_pay(int w, int points)
{
    pty.p[w].points += points;
    pty.p[w].gain = points;
    pty.p[w].gain_t = duo_state(0)->t;
}

// the stretches: from the song's own sections, none under 'least' seconds nor over 'most'
static void party_cut(double first, double end, double least, double most)
{
    const Chart * c = G.chart;
    pty.nsec = 0;
    double at = first;
    char name[40] = "";
    for (int i = 0; i <= c->section_count; i++) {
        const bool last = i == c->section_count;
        const double b = last ? end : c->sections[i].time / 1e6;
        const char * nm = last || !strncasecmp(c->sections[i].name, "ugc", 3) ? "" : c->sections[i].name;
        if (b <= at + 0.01) {
            snprintf(name, sizeof(name), "%.39s", nm);          // (named, not yet begun)
            continue;
        }
        if (!last && b - at < least)
            continue;                                           // (short: on with the next)
        // long: cut at the bars nearest even parts of it
        int parts = (int)((b - at) / most) + 1;
        double from = at;
        for (int k = 1; k <= parts && pty.nsec < PARTY_SECS; k++) {
            double to = b;
            if (k < parts) {
                const double want = at + (b - at) * k / parts;
                double best = 1e9;
                for (int q = 0; q < c->beat_count; q++)
                    if (!c->beats[q].kind && fabs(c->beats[q].time / 1e6 - want) < fabs(best - want))
                        best = c->beats[q].time / 1e6;
                to = best < 1e8 && best > from + least * 0.5 && best < b - least * 0.5 ? best : want;
            }
            PartySec * s = &pty.sec[pty.nsec++];
            s->t0 = from, s->t1 = to;
            snprintf(s->name, sizeof(s->name), "%s", name);
            from = to;
        }
        at = b;
        snprintf(name, sizeof(name), "%.39s", nm);
    }
    // a scrap at the end goes with the one before it
    if (pty.nsec > 1 && pty.sec[pty.nsec - 1].t1 - pty.sec[pty.nsec - 1].t0 < least * 0.6) {
        pty.nsec--;
        pty.sec[pty.nsec - 1].t1 = pty.sec[pty.nsec].t1;
    }
    for (int k = 0; k < pty.nsec; k++)
        if (!pty.sec[k].name[0])
            snprintf(pty.sec[k].name, sizeof(pty.sec[k].name), "Part %d", k + 1);
}

static int party_sec_at(double t)
{
    int k = 0;
    while (k + 1 < pty.nsec && t >= pty.sec[k].t1)
        k++;
    return k;
}

// Face-Off: in a player's state, the notes of the others' turns gone (as if hit long ago, nothing counted for them)
static void party_deal(int order)
{
    G.base_score = 0;
    for (int i = 0, mine = 0; i < G.part->note_count; i++) {
        const Note * n = &G.part->notes[i];
        const int k = party_sec_at(n->time / 1e6);
        if (k != pty.nsec - 1 && k % pty.n != order) {
            G.state[i] = HIT;
            G.dealt_away++;
            continue;
        }
        const int mult = 1 + mine++ / 10, max = G.part_id == PART_BASS ? 6 : 4;
        G.base_score += (50 * frets_count(n->frets) + 25 * n->sustain_beats / 100.0) * (mult > max ? max : mult);
    }
}

// is a note this player's (the state in G): in a Face-Off, one of their turns
static bool party_mine(int i)
{
    if (pty.mode != PM_FACEOFF || !G.dealt_away)
        return true;
    const int k = party_sec_at(G.part->notes[i].time / 1e6);
    return k == pty.nsec - 1 || k % pty.n == pty.p[G.player_index].order % pty.n;
}

void game_party_stop(void)
{
    static const Part none;
    for (int w = 0; w < DUO_MAX; w++)
        if (pty.p[w].part) {
            if (G.part == pty.p[w].part)
                G.part = &none;                         // (Momentum's own made part goes: nothing looks at it after)
            free((void *)pty.p[w].part->notes);
            free(pty.p[w].part);
        }
    memset(&pty, 0, sizeof(pty));
}

// after every player's in (game_duo_start / game_duo_add, or game_net_join): order[w], each one's place in the turns. False: this song or these
// players can't (a singer has no notes to count here): it's a plain race
bool game_party_start(int mode, const int * order)
{
    game_party_stop();
    if (mode < PM_FACEOFF || mode >= PM_COUNT || !duo.on || !G.chart)
        return false;
    double first = 1e9, end = 0;
    for (int w = 0; w < duo.players; w++) {
        const __typeof__(G) * s = duo_state(w);
        if (s->vocal || !s->part || !s->part->note_count) {
            plat_log("party: player %d has no notes to count: a plain race", w + 1);
            return false;
        }
        first = fmin(first, s->part->notes[0].time / 1e6);
        end = fmax(end, s->last_note_end);
    }
    pty.mode = mode;
    pty.n = duo.players;
    first = fmax(0, first - 0.5), end += 0.5;
    if (mode == PM_FACEOFF)
        party_cut(first, end, 7, 16);
    else if (mode == PM_DIE)
        party_cut(first, end, 9, 24);
    else if (mode == PM_ELIM)
        party_cut(first, end, fmin(20, (end - first) / 6), fmax(30, (end - first) / 7));
    else
        party_cut(first, end, 12, 32);
    if (pty.nsec < 1) {
        game_party_stop();
        return false;
    }
    for (int w = 0; w < pty.n; w++) {
        pty.p[w].order = order ? order[w] : w;
        pty.p[w].lives = 3;
        if (mode == PM_FACEOFF) {
            duo_swap(w);
            party_deal(pty.p[w].order % pty.n);
            duo_swap(w);
        }
    }
    // Elimination of three or four: as many rounds as there are places to lose, evenly over the song
    for (int k = 1; k < pty.n; k++)
        pty.cut[pty.cut_n++] = pty.nsec * k / (pty.n - 1) - 1;
    plat_log("party: %s, %d players, %d stretches", party_name(mode), pty.n, pty.nsec);
    for (int k = 0; k < pty.nsec; k++)
        plat_log("party: stretch %d %.1f..%.1f %s", k, pty.sec[k].t0, pty.sec[k].t1, pty.sec[k].name);
    return true;
}

// Momentum: this player's notes at another difficulty from a moment ahead of now, what's on the highway nearer than that left alone
static bool party_level(PartyOne * o, int to)
{
    const Part * np = chart_part(G.chart, G.part_id, to);
    if (!np || !np->note_count || G.drums)
        return false;
    double from = G.t + 1.8;
    int keep = 0, add = 0;
    while (keep < G.part->note_count && G.part->notes[keep].time / 1e6 < from) {
        from = fmax(from, (G.part->notes[keep].time + (double)G.part->notes[keep].len) / 1e6 + 0.05);
        keep++;
    }
    while (add < np->note_count && np->notes[add].time / 1e6 < from)
        add++;
    const int n = keep + np->note_count - add;
    Note * notes = malloc((size_t)(n + 1) * sizeof(Note));
    Part * part = malloc(sizeof(Part));
    if (!notes || !part) {
        free(notes), free(part);
        return false;
    }
    memcpy(notes, G.part->notes, (size_t)keep * sizeof(Note));
    memcpy(notes + keep, np->notes + add, (size_t)(np->note_count - add) * sizeof(Note));
    *part = *np;
    part->notes = notes;
    part->note_count = n;
    // the tables for it, with what's been judged so far
    const __typeof__(G.part) was_part = G.part;
    __typeof__(G.state) st = G.state;
    __typeof__(G.got) got = G.got;
    __typeof__(G.got_t) gt = G.got_t;
    __typeof__(G.phrase) ph = G.phrase;
    __typeof__(G.phrase_ok) pok = G.phrase_ok;
    __typeof__(G.solo) so = G.solo;
    __typeof__(G.solo_hit) sh = G.solo_hit;
    G.part = part;
    if (!part_tables(G.part_id)) {
        free(G.state), free(G.got), free(G.got_t), free(G.phrase), free(G.phrase_ok), free(G.solo), free(G.solo_hit);
        G.state = st, G.got = got, G.got_t = gt, G.phrase = ph, G.phrase_ok = pok, G.solo = so, G.solo_hit = sh;
        G.part = was_part;
        free(notes), free(part);
        return false;
    }
    memset(G.state, PENDING, (size_t)n + 1);
    memset(G.got, 0, (size_t)n + 1);
    memcpy(G.state, st, (size_t)keep);
    memcpy(G.got, got, (size_t)keep);
    memcpy(G.got_t, gt, (size_t)keep * sizeof(float));
    for (int k = 0; k < part->sp_count; k++)            // (a phrase begun before the change isn't one to finish)
        G.phrase_ok[k] = part->sp[k].start / 1e6 >= from;
    free(st), free(got), free(gt), free(ph), free(pok), free(so), free(sh);
    free(G.roll), free(G.roll_mate);
    G.roll = NULL, G.roll_mate = NULL;
    G.roll_count = 0;
    find_tremolos();
    if (o->part)
        free((void *)o->part->notes), free(o->part);
    o->part = part;
    G.diff = to;
    return true;
}

static int party_left(void)
{
    int in = 0;
    for (int w = 0; w < pty.n; w++)
        in += !pty.p[w].place;
    return in;
}

// a player out of an Elimination for good
static void party_lose(int w, const char * why)
{
    char t[96];
    pty.p[w].place = party_left();
    duo_state(w)->out = true;
    duo_state(w)->out_t = duo_state(w)->t;
    duo_state(w)->streak = 0;
    if (party_left() == 1) {
        int win = 0;
        while (pty.p[win].place)
            win++;
        const bool me = net.on && win == 0;
        snprintf(t, sizeof(t), "%s %s!", party_who(win), me ? "WIN" : "WINS");
        pty.over_t = duo_state(0)->t;
    } else
        snprintf(t, sizeof(t), "%s %s OUT: %s", party_who(w), net.on && w == 0 ? "ARE" : "IS", why);
    party_tell(t);
}

// a stretch every player's notes are through: whose it is
static void party_decide(int k)
{
    char t[96];
    const PartySec * s = &pty.sec[k];
    if (pty.mode == PM_PERFECT) {
        int best = -1, who = -1, tied = 0;
        for (int w = 0; w < pty.n; w++) {
            const PartyRun * r = &pty.p[w].run[k];
            const int all = r->hits + r->misses, pm = all ? r->hits * 1000 / all : -1;
            if (pm > best)
                best = pm, who = w, tied = 1;
            else if (pm == best && pm >= 0)
                tied++;
        }
        if (who < 0)
            return;
        for (int w = 0; w < pty.n; w++) {
            const PartyRun * r = &pty.p[w].run[k];
            const int all = r->hits + r->misses;
            if (all && r->hits * 1000 / all == best)
                party_pay(w, best == 1000 ? 150 : 100);
        }
        if (tied > 1)
            snprintf(t, sizeof(t), "%s: %d TIED AT %d%%", s->name, tied, best / 10);
        else
            snprintf(t, sizeof(t), "%s: %s, %d%%", s->name, party_who(who), best / 10);
        party_tell(t);
    } else if (pty.mode == PM_DIE) {
        int stood = 0, who = 0;
        for (int w = 0; w < pty.n; w++)
            if (pty.p[w].run[k].hits >= 0)            // (put to -1 where they sat the end of it out)
                stood++, who = w;
        if (stood == pty.n)
            snprintf(t, sizeof(t), "%s: EVERYBODY MADE IT", s->name);
        else if (!stood)
            snprintf(t, sizeof(t), "%s: NOBODY MADE IT", s->name);
        else if (stood == 1)
            snprintf(t, sizeof(t), "%s: ONLY %s MADE IT", s->name, party_who(who));
        else
            snprintf(t, sizeof(t), "%s: %d MADE IT", s->name, stood);
        party_tell(t);
    } else if (pty.mode == PM_ELIM && !pty.over_t) {
        int from = k;
        if (pty.n > 2) {
            int round = -1;
            for (int c = 0; c < pty.cut_n; c++)
                if (pty.cut[c] == k)
                    round = c;
            if (round < 0)
                return;                                 // (not a round's end)
            from = round ? pty.cut[round - 1] + 1 : 0;
        }
        double low = 1e18, high = -1;
        int who = -1;
        for (int w = 0; w < pty.n; w++) {
            if (pty.p[w].place)
                continue;
            double sum = 0;
            for (int q = from; q <= k; q++)
                sum += pty.p[w].run[q].score;
            // (level: the one whose turn is later goes, the same one on every device)
            if (sum < low || (sum == low && who >= 0 && pty.p[w].order > pty.p[who].order))
                low = sum, who = w;
            high = sum > high ? sum : high;
        }
        if (who < 0 || party_left() < 2)
            return;
        if (pty.n > 2)
            party_lose(who, "THE LOWEST SCORE");
        else if (high <= low)
            party_tell("LEVEL: NOBODY LOSES A LIFE");
        else if (--pty.p[who].lives <= 0)
            party_lose(who, "NO LIVES LEFT");
        else {
            snprintf(t, sizeof(t), "%s: %s %s A LIFE, %d LEFT", s->name, party_who(who), net.on && who == 0 ? "LOSE" : "LOSES", pty.p[who].lives);
            party_tell(t);
        }
    }
}

// after each of a player's own frames, in their state
static void party_step(void)
{
    if (!party_on() || G.replaying || G.failed)
        return;
    const int w = G.player_index;
    PartyOne * o = &pty.p[w];
    while (o->sec < pty.nsec && G.t >= pty.sec[o->sec].t1 + 0.15) {      // (their last late notes are in by then)
        PartyRun * r = &o->run[o->sec];
        r->hits = G.hits - o->from.hits, r->misses = G.misses - o->from.misses, r->score = G.score - o->from.score;
        o->from = (PartyRun){G.hits, G.misses, G.score};
        o->sec++;
        if (pty.mode == PM_DIE) {
            if (o->sat) {
                r->hits = -1;
                o->sat = G.out = false;
                popup_always("BACK IN!");
            } else if (r->hits + r->misses > 0)
                party_pay(w, 100);
        }
    }
    if (pty.mode == PM_STREAK) {
        if (G.streak < o->tens * 10)
            o->tens = G.streak / 10;
        while (G.streak / 10 > o->tens)
            o->tens++, party_pay(w, 10 * (o->tens > 5 ? 5 : o->tens));
    } else if (pty.mode == PM_DIE && !o->sat && G.misses - o->from.misses >= PARTY_DOWN) {
        o->sat = G.out = true;
        G.out_t = G.t;
        G.streak = 0;
        popup_always("THREE MISSES!");
    } else if (pty.mode == PM_MOMENTUM && !G.drums) {
        if (G.streak < o->up_from)
            o->ease++, o->up_from = 0;
        const int step = o->ease >= PARTY_EASE ? -1 : G.streak - o->up_from >= PARTY_UP_RUN ? 1 : 0;
        if (step) {
            o->ease = 0, o->up_from = G.streak;
            if (G.diff + step >= 0 && G.diff + step < DIFF_COUNT && party_level(o, G.diff + step)) {
                char t[40];
                snprintf(t, sizeof(t), step > 0 ? "UP TO %s!" : "DOWN TO %s", diff_name(G.diff));
                popup_always(t);
                plat_log("party: player %d %s to %s at %.2f", w + 1, step > 0 ? "up" : "down", diff_name(G.diff), G.t);
            }
        } else if (G.streak == 0)
            o->up_from = 0;
    }
    while (pty.done < pty.nsec) {
        for (int k = 0; k < pty.n; k++)
            if (!pty.p[k].place && pty.p[k].sec <= pty.done)
                return;                                 // (somebody's still playing it)
        party_decide(pty.done++);
    }
}

// one left standing: the song goes on a few seconds under it, then it's the results
static bool party_over(void)
{
    return party_on() && pty.over_t > 0 && G.t > pty.over_t + 4.5;
}

// who came where: fills the result's places, the winner first
static void party_places(Result * r)
{
    r->party = party_on() ? pty.mode : PM_VERSUS;
    const int n = duo.on ? duo.players : 1;
    int at[DUO_MAX];
    double key[DUO_MAX];
    for (int w = 0; w < n; w++) {
        const PartyOne * o = &pty.p[w];
        const double sc = player_score(w);
        at[w] = w;
        key[w] = !party_on() || pty.mode == PM_FACEOFF || pty.mode == PM_PRO || pty.mode == PM_MOMENTUM ? sc
                 : pty.mode == PM_ELIM ? (o->place ? -o->place : 1 + o->lives) * 1e9 + sc : o->points * 1e9 + sc;
    }
    for (int i = 1; i < n; i++)                         // (a handful: by hand)
        for (int k = i; k > 0 && key[at[k]] > key[at[k - 1]]; k--) {
            const int x = at[k];
            at[k] = at[k - 1], at[k - 1] = x;
        }
    r->places_n = n;
    for (int i = 0; i < n; i++) {
        const int w = at[i];
        const __typeof__(G) * s = duo_state(w);
        r->places[i].me = w == 0;
        r->places[i].player = w;
        snprintf(r->places[i].name, sizeof(r->places[i].name), "%s", party_who(w));
        r->places[i].score = (long)player_score(w);
        r->places[i].points = pty.p[w].points;
        r->places[i].lives = pty.p[w].place ? 0 : pty.p[w].lives;
        r->places[i].part = s->part_id;
        r->places[i].diff = s->diff;
        r->places[i].pct = s->hits + s->misses ? s->hits * 100 / (s->hits + s->misses) : 0;
        r->places[i].streak = s->best_streak;
        r->places[i].place = i && key[w] == key[at[i - 1]] ? r->places[i - 1].place : i + 1;
    }
}

void game_places(Result * r)
{
    if (duo.on)
        party_places(r);
}

// ---- on the screen

// what a player's tag says of them past who they are ("": nothing yet)
static void party_tag(int w, char * t, int size)
{
    t[0] = 0;
    if (!party_on())
        return;
    const PartyOne * o = &pty.p[w];
    const double now = duo_state(0)->t;
    if (o->place)
        snprintf(t, size, "OUT, %d%s", o->place, o->place == 2 ? "ND" : o->place == 3 ? "RD" : "TH");
    else if (pty.mode == PM_FACEOFF) {
        const int k = party_sec_at(now), last = pty.nsec - 1;
        int next = k;
        while (next < last && next % pty.n != o->order % pty.n)
            next++;
        if (next == k)
            snprintf(t, size, k == last ? "EVERYBODY!" : "PLAY!");
        else if (pty.sec[next].t0 - now < 4)
            snprintf(t, size, "READY... %d", (int)ceil(pty.sec[next].t0 - now));
        else
            snprintf(t, size, "THEIR TURN");
        if (next != k && pty.sec[next].t0 - now >= 4 && !(net.on && w == 0))
            snprintf(t, size, "WAITING");
    } else if (pty.mode == PM_ELIM && pty.n == 2)
        snprintf(t, size, "%d %s", o->lives, o->lives == 1 ? "LIFE" : "LIVES");
    else if (pty.mode == PM_STREAK || pty.mode == PM_PERFECT || pty.mode == PM_DIE)
        snprintf(t, size, o->sat ? "%ld PTS  -  OUT" : "%ld PTS", o->points);
    else if (pty.mode == PM_MOMENTUM)
        snprintf(t, size, "%s", diff_name(duo_state(w)->diff));
}

// the mode, the stretch it's in and how far through it, on a plate at the top left; what's just been decided, under the words
static void draw_party_top(float y)
{
    const double now = G.t;
    const int k = party_sec_at(now);
    const PartySec * s = &pty.sec[k];
    char t[96];
    st_flat_plate(14, y, 262, 42);
    font_draw_fit(res.ui, party_name(pty.mode), 26, y + 4, 17, 150, RGBA(255, 214, 110, 255), ALIGN_LEFT);
    if (pty.mode == PM_ELIM && pty.n > 2) {
        int round = 0;
        while (round + 1 < pty.cut_n && pty.cut[round] < k)
            round++;
        snprintf(t, sizeof(t), "Round %d of %d", round + 1, pty.cut_n);
    } else
        snprintf(t, sizeof(t), "%d / %d", k + 1, pty.nsec);
    font_draw(res.ui, t, 264, y + 4, 15, RGBA(205, 212, 226, 255), ALIGN_RIGHT);
    font_draw_fit(res.ui, pty.mode == PM_PRO || pty.mode == PM_STREAK || pty.mode == PM_MOMENTUM ? "" : s->name, 26, y + 21, 13, 236, RGBA(170, 180, 200, 255), ALIGN_LEFT);
    double t0 = s->t0, t1 = s->t1;
    if (pty.mode == PM_ELIM && pty.n > 2) {
        int c = 0;
        while (c + 1 < pty.cut_n && pty.cut[c] < k)
            c++;
        t0 = c ? pty.sec[pty.cut[c - 1]].t1 : pty.sec[0].t0, t1 = pty.sec[pty.cut[c]].t1;
    }
    float f = (float)((now - t0) / fmax(0.1, t1 - t0));
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    gfx_rect(26, y + 36, 238, 2, RGBA(255, 255, 255, 40));
    gfx_rect(26, y + 36, 238 * f, 2, RGBA(255, 214, 110, 255));
    const float a = (float)(now - pty.told_t);
    if (pty.told[0] && a >= 0 && a < (pty.over_t ? 4.5f : 2.6f)) {
        Font * const face = cfg.hud_style == 1 && res.display ? res.display : res.title;
        const float in = a < 0.18f ? a / 0.18f : 1, out = pty.over_t ? 1 : a > 2.2f ? (2.6f - a) / 0.4f : 1, al = in < out ? in : out;
        const float sz = pty.over_t ? 44 : 26, tw = fminf(font_width(face, pty.told, sz), 620) + 44, ty = strip_on() ? 118 : 92;
        gfx_round_rect(SCREEN_W / 2 - tw / 2, ty - 5, tw, sz + 16, 6, with_alpha(RGBA(20, 23, 32, 235), al), with_alpha(RGBA(10, 12, 18, 235), al));
        gfx_rect(SCREEN_W / 2 - tw / 2 + 6, ty + sz + 8, tw - 12, 2, with_alpha(RGBA(255, 214, 110, 255), al));
        font_draw_fit(face, pty.told, SCREEN_W / 2, ty + (1 - in) * -8, sz, 620, with_alpha(pty.over_t ? RGBA(255, 226, 130, 255) : WHITE, al), ALIGN_CENTER);
    }
}

// a player who's out, on their own highway: for how long (mid the middle of it, in their HUD's coordinates)
static void draw_party_out(float mid, float y)
{
    const PartyOne * o = &pty.p[G.player_index];
    char t[64];
    const float k = 0.7f + 0.3f * fabsf(sinf((float)(G.t - G.out_t) * 4));
    font_draw_shadow(res.title, "OUT", mid, y, 70, with_alpha(RGBA(255, 80, 60, 255), k), ALIGN_CENTER);
    if (o->place)
        snprintf(t, sizeof(t), "You came %s", o->place == 2 ? "second" : o->place == 3 ? "third" : "fourth");
    else
        snprintf(t, sizeof(t), "Back in %d", (int)ceil(fmax(0, pty.sec[party_sec_at(G.t)].t1 + 0.15 - G.t)));
    font_draw_fit(res.ui, t, mid, y + 76, 24, 520, RGBA(235, 225, 215, 255), ALIGN_CENTER);
}
