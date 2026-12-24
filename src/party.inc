// The three ways of playing against or with each other, and who came where. Included by game.c, on top of duo and net.
// (There were seven more, Guitar Hero's face-offs and party games: the user, "remove esses modo novo ... sao uma merda". They're gone for good.)

static const struct { const char * name, * how; } party_modes[PM_COUNT] = {
    {"Versus", "A race: the higher score wins."},
    {"Battle", "Star Power phrases become attacks thrown at the others. Empty their meters to win."},
    {"Co-op", "One band, one score. If one of you runs out of meter, the other carries you."},
    {"Arcade", "The whole band on one highway, no strum: everyone gets the song's best bits. The higher score wins."},
    {"Tour", "Five shows on five stages, each harder than the last. Your scores add up: the most after the fifth wins."},
};

const char * party_name(int mode) { return party_modes[mode < 0 || mode >= PM_COUNT ? 0 : mode].name; }
const char * party_how(int mode) { return party_modes[mode < 0 || mode >= PM_COUNT ? 0 : mode].how; }

// who came where: into the result's places, the winner first
void game_places(Result * r)
{
    if (!duo.on)
        return;
    r->party = G.arcade && net.on ? PM_ARCADE : PM_VERSUS;
    const int n = duo.players;
    int at[DUO_MAX];
    double sc[DUO_MAX];
    for (int w = 0; w < n; w++)
        at[w] = w, sc[w] = player_score(w);
    for (int i = 1; i < n; i++)                         // (a handful: by hand)
        for (int k = i; k > 0 && sc[at[k]] > sc[at[k - 1]]; k--) {
            const int x = at[k];
            at[k] = at[k - 1], at[k - 1] = x;
        }
    r->places_n = n;
    for (int i = 0; i < n; i++) {
        const int w = at[i], rm = net.on ? rem_at(w) : -1;
        const __typeof__(G) * s = duo_state(w);
        r->places[i].me = w == 0;
        r->places[i].player = w;
        if (net.on)
            snprintf(r->places[i].name, sizeof(r->places[i].name), "%.23s", !w ? "You" : rm > 0 ? rem[rm].name : versus.name);
        else
            snprintf(r->places[i].name, sizeof(r->places[i].name), "Player %d", w + 1);
        r->places[i].score = (long)sc[w];
        r->places[i].part = s->part_id;
        r->places[i].lanes = s->arcade ? s->lanes : 0;
        r->places[i].diff = s->diff;
        r->places[i].pct = s->hits + s->misses ? s->hits * 100 / (s->hits + s->misses) : 0;
        r->places[i].streak = s->best_streak;
        r->places[i].place = i && sc[w] == sc[at[i - 1]] ? r->places[i - 1].place : i + 1;
    }
}
