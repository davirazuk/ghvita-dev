// Arcade's charter. Four steps:
//   1. who leads: over the song's bars, the part that's most worth playing (a riff, a solo, a fill), found for the song as
//      a whole (Viterbi) so it moves round the band on phrases and sections, not in the middle of a riff
//   2. what's under it: one companion for a stretch, not a note from everybody - its hits in the lead's gaps, up to a
//      density that follows the band's own; a lead's rest filled by a whole run of whoever plays there
//   3. chords: the lead's own where hands can play them, and the crash on the lead's accents
//   4. lanes: what sounds the same is on the same key. The lead's line as charted; a note repeated too fast for one finger
//      shares with two more keys, the same two for four bars and none that's another sound's; what's under it on the hand
//      that's free, the snare always the one key. A riff that comes back comes back as it was, with a note or two of it
//      changed too. Then the cheapest way for two hands to play it (Viterbi again): no hammering one key, no hand doing a
//      run by itself. test/arcade_sense.c measures it
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "arcade.h"

enum { K_GUITAR, K_KEYS, K_RHYTHM, K_BASS, K_DRUMS, K_VOX, KN };
static const uint8_t k_part[KN] = {PART_GUITAR, PART_KEYS, PART_RHYTHM, PART_BASS, PART_DRUMS, PART_VOCALS};

typedef struct {
    int64_t time;
    uint64_t len;
    uint16_t beats;         // the sustain in quarters x 100
    uint8_t frets;          // on five lanes
    uint8_t accent;         // drums: 1 a snare, 2 a crash
    uint8_t tom;
} Ev;

typedef struct {
    Ev * e;
    int n;
    float rate;             // its notes a second, over the bars it plays in
} Line;

typedef struct {
    Ev e;
    uint8_t k, lead;
    uint8_t slot;           // its place in the beat: 0-3 sixteenths, 4-5 a triplet's second and third
    uint8_t beat;           // the beat in its bar
    uint8_t want;           // the lanes it asks for
    uint8_t got;
    uint8_t avoid;          // keys it can't have: one about to be held, or only just let go
    uint8_t pal;            // the two keys its repeats share with it for these bars (mates: the first, the second << 4)
    uint8_t other;          // keys that are another sound's just here: not for a note its own fingers push off its own
    uint8_t add;            // a chord made of it: 1 + the lane the band's hit with it is on
    uint8_t lean;           // the lanes the same riff had where it first came (0: none, or not solved yet)
    int twin;               // that note of it (itself: a first time)
    bool fill;
    bool rest;              // a fill that has a rest of the lead's to itself: a line of its own, both hands'
} Out;

// by difficulty
static const int64_t GAP[4] = {260000, 170000, 100000, 62000};      // between two notes, at least
static const int64_t CHORD_GAP[4] = {0, 500000, 300000, 230000};    // between two chords
static const int64_t REST_FILL[4] = {0, 1000000, 420000, 330000};   // a rest this long is another part's to fill
static const float CHORDS[4] = {0, 0, 0.14f, 0.21f};                // the share of the notes that are chords, about
static const float DENSE[4] = {0, 0, 5.5f, 8.5f};                   // the companion fills up to this many a second

static const float LEAN = 3.5f;                                     // how much a riff keeps to its first time's lanes

static int bits(unsigned v)
{
    return __builtin_popcount(v);
}

static int lane_of(uint8_t f)
{
    return f ? __builtin_ctz(f) : 0;
}

static int top_of(uint8_t f)
{
    return f ? 31 - __builtin_clz(f) : 0;
}

static int first_at(const Line * l, int64_t t)
{
    int lo = 0, hi = l->n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (l->e[m].time < t)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

static bool line_from(const Part * p, bool drums, Line * l)
{
    l->n = 0;
    l->e = calloc((size_t)p->note_count + 1, sizeof(Ev));
    if (!l->e)
        return false;
    for (int i = 0; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        if (n->time > 2100000000)
            break;                                      // (35 minutes: where the times in a chart run out)
        Ev e = {n->time, n->len, n->sustain_beats, 0, 0, 0};
        if (drums) {
            // the kit on the lanes: kick Green, snare Red, hi-hat Yellow, toms Blue, the crash Orange. A kick under a hit
            // is the hit alone, and the second foot's kicks are nobody's hands
            uint8_t d = n->frets & 0x80 ? (uint8_t)((n->frets & 0x1f) | FRET_OPEN) : n->frets;
            if (n->flags & NOTE_KICK2)
                d &= (uint8_t)~FRET_OPEN;
            e.len = 0, e.beats = 0;
            if (d & 0x1f)
                e.frets = (uint8_t)((d & 1 ? 2 : 0) | (d & 2 ? 4 : 0) | (d & 4 ? 8 : 0) | (d & 0x18 ? 16 : 0));
            else if (d & FRET_OPEN)
                e.frets = 1;
            e.accent = d & 0x18 && !(n->flags & NOTE_TOM_G) ? 2 : d & 1 ? 1 : 0;
            e.tom = (n->flags & (NOTE_TOM_Y | NOTE_TOM_B | NOTE_TOM_G)) != 0;
        } else
            e.frets = n->frets & FRET_OPEN ? 1 : (uint8_t)(n->frets & 0x1f);
        if (!e.frets)
            continue;
        if (l->n && e.time - l->e[l->n - 1].time < 4000) {
            l->e[l->n - 1].frets |= e.frets;            // (one moment, written as two)
            if (e.accent > l->e[l->n - 1].accent)
                l->e[l->n - 1].accent = e.accent;
            continue;
        }
        l->e[l->n++] = e;
    }
    return true;
}

// where a time falls in its bar
static void place(const Chart * c, int64_t t, int * hint, uint8_t * beat, uint8_t * slot)
{
    int b = *hint;
    while (b + 1 < c->beat_count && c->beats[b + 1].time <= t + 6000)
        b++;
    *hint = b;
    int in = 0;
    for (int k = b; k > 0 && c->beats[k].kind != 0 && in < 15; k--)
        in++;
    *beat = (uint8_t)in;
    double len = b + 1 < c->beat_count ? c->beats[b + 1].time - c->beats[b].time : 500000;
    double f = len > 0 ? (t - c->beats[b].time) / len : 0;
    f = f < 0 ? 0 : f > 0.999 ? 0.999 : f;
    double s = fabs(f * 4 - rint(f * 4)) / 4, tr = fabs(f * 3 - rint(f * 3)) / 3;
    int q = (int)rint(f * 4), r = (int)rint(f * 3);
    *slot = (uint8_t)(tr < s - 0.02 && r > 0 && r < 3 ? 3 + r : q & 3);
}

// ---- 1. who leads ----

static bool in_solo(const Part * p, int64_t a, int64_t b)
{
    for (int i = 0; p && i < p->solo_count; i++)
        if (p->solos[i].start < b - 50000 && p->solos[i].end > a + 50000)
            return true;
    return false;
}

static float worth(const Line * l, int k, const Part * p, int64_t a, int64_t b, int diff)
{
    static const float weight[KN] = {1.0f, 0.95f, 0.80f, 0.80f, 0.64f, 0.62f};
    int from = first_at(l, a), n = 0, moves = 0, toms = 0;
    float held = 0, hits = 0;
    uint8_t prev = 0;
    for (int i = from; i < l->n && l->e[i].time < b; i++, n++) {
        moves += prev && l->e[i].frets != prev;
        prev = l->e[i].frets;
        toms += l->e[i].tom;
        held += l->e[i].len / 1e6f;
        // (a hi-hat keeping time says less than anything else in the kit)
        hits += k == K_DRUMS && l->e[i].frets == 4 && !l->e[i].tom ? 0.45f : 1;
    }
    if (!n)
        return -1;
    float secs = (b - a) / 1e6f;
    secs = secs < 0.4f ? 0.4f : secs;
    float rate = hits / secs, move = n > 1 ? (float)moves / (n - 1) : 0;
    float w = rate / (rate + 3.5f) * (0.62f + 0.55f * move);
    // a line held out is still a line: a sung or a ringing one
    w += 0.10f * (held / secs > 1 ? 1 : held / secs);
    // its own best parts: busier than it mostly is
    float own = l->rate > 0.2f ? rate / l->rate : 1;
    w *= 0.8f + 0.25f * (own > 1.6f ? 1.6f : own);
    w *= weight[k];
    if (k == K_DRUMS && diff < 2)
        w *= 0.65f;
    if (k == K_DRUMS && toms >= 4)
        w += 0.14f;                                     // a fill, a tom groove
    if (in_solo(p, a, b))
        w += 0.45f;
    return w;
}

enum { AGES = 9 };

static bool pick_leads(const Chart * c, const Line * l, const Part * const * parts, const int64_t * bar, int nbar, int diff,
                       uint8_t * lead)
{
    float * w = malloc(sizeof(float) * KN * (size_t)nbar);
    int16_t * back = malloc(sizeof(int16_t) * KN * AGES * (size_t)nbar);
    if (!w || !back) {
        free(w), free(back);
        return false;
    }
    for (int b = 0; b < nbar; b++) {
        float best = 0;
        for (int k = 0; k < KN; k++) {
            w[b * KN + k] = l[k].n ? worth(&l[k], k, parts[k], bar[b], bar[b + 1], diff) : -9;
            if (w[b * KN + k] > best)
                best = w[b * KN + k];
        }
        for (int k = 0; k < KN; k++)
            if (w[b * KN + k] == -1)
                w[b * KN + k] = best > 0 ? -0.55f : 0;  // resting while someone else plays
    }
    float now[KN * AGES], next[KN * AGES];
    for (int s = 0; s < KN * AGES; s++)
        now[s] = s % AGES == 0 ? w[s / AGES] : -1e9f;
    int since = 0;                                      // bars since a section began
    for (int b = 1; b < nbar; b++) {
        bool section = false;
        for (int q = 0; q < c->section_count && !section; q++)
            section = c->sections[q].time >= bar[b] - 30000 && c->sections[q].time < bar[b + 1] - 30000;
        since = section ? 0 : since + 1;
        float cost = section ? 0.02f : since % 4 == 0 ? 0.14f : since % 2 == 0 ? 0.32f : 0.62f;
        for (int s = 0; s < KN * AGES; s++)
            next[s] = -1e9f;
        for (int s = 0; s < KN * AGES; s++) {
            if (now[s] < -1e8f)
                continue;
            int k = s / AGES, age = s % AGES;
            // staying: past four bars it wears thin
            int a2 = age + 1 < AGES ? age + 1 : AGES - 1;
            float v = now[s] + w[b * KN + k] - (a2 >= 4 ? 0.05f * (a2 - 3) : 0);
            if (v > next[k * AGES + a2])
                next[k * AGES + a2] = v, back[b * KN * AGES + k * AGES + a2] = (int16_t)s;
            for (int j = 0; j < KN; j++) {
                if (j == k || !l[j].n)
                    continue;
                v = now[s] + w[b * KN + j] - cost - (age < 1 ? 0.35f : 0);
                if (v > next[j * AGES])
                    next[j * AGES] = v, back[b * KN * AGES + j * AGES] = (int16_t)s;
            }
        }
        memcpy(now, next, sizeof(now));
    }
    int s = 0;
    for (int i = 1; i < KN * AGES; i++)
        if (now[i] > now[s])
            s = i;
    for (int b = nbar - 1; b >= 0; b--) {
        lead[b] = (uint8_t)(s / AGES);
        if (b)
            s = back[b * KN * AGES + s];
    }
    free(w), free(back);
    return true;
}

// ---- 2. what's under it ----

typedef struct {
    Out * o;
    int n, cap;
} List;

static bool clear_at(const List * L, int from, int64_t t, int64_t room)
{
    for (int i = L->n - 1; i >= from && L->o[i].e.time > t - room; i--)
        if (L->o[i].e.time < t + room)
            return false;
    return true;
}

static void put(List * L, int from, const Ev * e, int k, int lead, bool fill, bool rest)
{
    if (L->n >= L->cap)
        return;
    int at = L->n;
    while (at > from && L->o[at - 1].e.time > e->time)
        at--;
    memmove(&L->o[at + 1], &L->o[at], sizeof(Out) * (size_t)(L->n - at));
    memset(&L->o[at], 0, sizeof(Out));
    L->o[at].e = *e;
    L->o[at].k = (uint8_t)k;
    L->o[at].lead = (uint8_t)lead;
    L->o[at].fill = fill, L->o[at].rest = rest;
    L->n++;
}

// a companion's hit worth having: a kick by itself only when there's little else
static bool good_fill(const Ev * e, int k, bool sparse)
{
    return !(k == K_DRUMS && e->frets == 1 && !sparse);
}

static int count_clear(const List * L, int from, const Line * l, int k, int64_t a, int64_t b, int64_t room, bool sparse)
{
    int n = 0;
    int64_t last = -((int64_t)1 << 60);
    for (int i = first_at(l, a); i < l->n && l->e[i].time < b; i++)
        if (good_fill(&l->e[i], k, sparse) && l->e[i].time - last >= room && clear_at(L, from, l->e[i].time, room))
            n++, last = l->e[i].time;
    return n;
}

static void add_bars(const Chart * c, List * L, const Line * l, int lead, int64_t a, int64_t b, int64_t beat_us, int diff,
                     bool holds, float loud)
{
    int from = L->n;
    int64_t gap = GAP[diff];
    for (int i = first_at(&l[lead], a); i < l[lead].n && l[lead].e[i].time < b; i++)
        put(L, L->n, &l[lead].e[i], lead, lead, false, false);
    if (diff < 1)
        return;
    int64_t room = diff >= 3 ? 70000 : diff == 2 ? 115000 : 240000;
    // a rest: the whole of what someone plays there, whoever has the most to say (two notes at least)
    int64_t rest = REST_FILL[diff] > beat_us * 9 / 10 ? REST_FILL[diff] : beat_us * 9 / 10;
    int nl = L->n;
    int64_t * edge = malloc(sizeof(int64_t) * 2 * (size_t)(nl - from + 2));
    if (!edge)
        return;
    int ne = 0;
    int64_t at = a;
    for (int i = from; i <= nl; i++) {
        int64_t t = i < nl ? L->o[i].e.time : b;
        // (under a note held out too, with the other hand: Hard and Expert)
        if (t - at >= rest)
            edge[ne * 2] = at, edge[ne * 2 + 1] = t, ne++;
        if (i < nl) {
            int64_t end = L->o[i].e.time + (int64_t)L->o[i].e.len;
            at = holds && diff >= 2 && (bits(L->o[i].e.frets) == 1 || L->o[i].e.len >= 700000) ? L->o[i].e.time : end;
        }
    }
    for (int g = 0; g < ne; g++) {
        int best = -1;
        float bs = 0;
        static const float like[KN] = {1.1f, 1.1f, 0.9f, 1.0f, 0.9f, 1.15f};
        for (int k = 0; k < KN; k++) {
            if (k == lead || !l[k].n)
                continue;
            int n = count_clear(L, from, &l[k], k, edge[g * 2], edge[g * 2 + 1], room, true);
            if (n >= 2 && n * like[k] > bs)
                bs = n * like[k], best = k;
        }
        if (best < 0)
            continue;
        for (int i = first_at(&l[best], edge[g * 2]); i < l[best].n && l[best].e[i].time < edge[g * 2 + 1]; i++)
            if (clear_at(L, from, l[best].e[i].time, room))
                put(L, from, &l[best].e[i], best, lead, true, true);
    }
    free(edge);
    if (diff < 2)
        return;
    // and a companion for the stretch where the lead alone is thinner than the band: one part's, by the beat's places -
    // all its beats, then its eighths, then the rest - so what's added is a rhythm, not odd hits
    float secs = (b - a) / 1e6f;
    secs = secs < 0.4f ? 0.4f : secs;
    int all = 0;
    for (int k = 0; k < KN; k++) {
        int n = 0;
        for (int i = first_at(&l[k], a); i < l[k].n && l[k].e[i].time < b; i++)
            n++;
        all = n > all ? n : all;
    }
    float band = all / secs * (diff >= 3 ? 1.45f : 0.85f);
    float aim = (band < DENSE[diff] ? band : DENSE[diff]) * (0.90f + 0.22f * loud);     // (a verse breathes, a chorus is full)
    int room_for = (int)(aim * secs + 0.5f) - (L->n - from);
    if (room_for < 2)
        return;
    int comp = -1;
    float bs = 0;
    for (int k = 0; k < KN; k++) {
        static const float like[KN] = {0.9f, 1.0f, 0.75f, 0.85f, 1.15f, 1.0f};
        if (k == lead || !l[k].n)
            continue;
        int n = count_clear(L, from, &l[k], k, a, b, gap > room ? gap : room, false);
        float s = (n > room_for ? room_for : n) * like[k];
        if (n >= 2 && s > bs)
            bs = s, comp = k;
    }
    if (comp < 0)
        return;
    int hint = 0;
    for (int lo = 0, hi = c->beat_count - 1; lo <= hi;) {
        int m = (lo + hi) / 2;
        if (c->beats[m].time <= a)
            hint = m, lo = m + 1;
        else
            hi = m - 1;
    }
    for (int pass = 0; pass < 3 && room_for > 0; pass++) {
        // this place in the beat, all of them or (when that's far past the room) none
        int n = 0, h = hint;
        for (int write = 0; write < 2; write++) {
            h = hint;
            for (int i = first_at(&l[comp], a); i < l[comp].n && l[comp].e[i].time < b; i++) {
                const Ev * e = &l[comp].e[i];
                uint8_t bt, sl;
                place(c, e->time, &h, &bt, &sl);
                int rank = sl == 0 ? 0 : sl == 2 ? 1 : 2;
                // (the snare and the crash are the beat's backbone, wherever they fall)
                if (e->accent)
                    rank = 0;
                if (rank != pass || !good_fill(e, comp, false) || !clear_at(L, from, e->time, room))
                    continue;
                if (write)
                    put(L, from, e, comp, lead, true, false);
                else
                    n++;
            }
            if (!write && (n == 0 || n > room_for * 3 / 2 + 1))
                break;
            if (write)
                room_for -= n;
        }
    }
}

// ---- riffs that come back ----

// Bars note for note the same (the part, the frets, the places to 12 ms) are one riff: each note told which it is of the
// riff's first time. Its chords and lanes then follow that first time's - learnt once, it's known (chords alone had made
// it worse: the same riff wholly the same in 62% of its bars, from 69.5%)
static void find_twins(List * L, const int64_t * bar, int nbar)
{
    enum { HASH = 4096 };
    Out * o = L->o;
    for (int i = 0; i < L->n; i++)
        o[i].twin = i, o[i].lean = 0;
    int * from = malloc(sizeof(int) * (size_t)(nbar + 1)), * chain = malloc(sizeof(int) * (size_t)(nbar + 1));
    int * head = malloc(sizeof(int) * HASH);
    if (!from || !chain || !head) {
        free(from), free(chain), free(head);            // (no memory: every bar its own)
        return;
    }
    for (int i = 0; i < HASH; i++)
        head[i] = -1;
    int at = 0;
    for (int b = 0; b <= nbar; b++) {
        while (at < L->n && b < nbar && o[at].e.time < bar[b])
            at++;
        from[b] = b < nbar ? at : L->n;
    }
    for (int b = 0; b < nbar; b++) {
        int n = from[b + 1] - from[b];
        if (n < 3)
            continue;
        uint32_t h = 2166136261u;
        for (int i = 0; i < n; i++) {
            const Out * x = &o[from[b] + i];
            h = (h ^ (uint32_t)(x->e.frets | x->k << 5 | x->fill << 8)) * 16777619u;
        }
        h = (h ^ (uint32_t)n) % HASH;
        int c = head[h];
        for (; c >= 0; c = chain[c]) {
            if (from[c + 1] - from[c] != n)
                continue;
            bool same = true;
            for (int i = 0; same && i < n; i++) {
                const Out * x = &o[from[b] + i], * y = &o[from[c] + i];
                int64_t d = (x->e.time - bar[b]) - (y->e.time - bar[c]);
                same = d > -12000 && d < 12000 && x->k == y->k && x->fill == y->fill && x->e.frets == y->e.frets;
            }
            if (same)
                break;
        }
        if (c >= 0) {
            for (int i = 0; i < n; i++)
                o[from[b] + i].twin = from[c] + i;
            continue;
        }
        // none note for note. One with a note or two changed, a bar's end turned another way, is that riff still: what's the same of it (two thirds and
        // more) follows its first time, the nearest one back that has the most of it
        int most = 0, which = -1;
        for (int d = b - 1, seen = 0; d >= 0 && seen < 48; d--) {
            const int dn = from[d + 1] - from[d];
            if (dn < 3 || o[from[d]].twin != from[d])
                continue;                               // (a first time)
            seen++;
            const int big = n > dn ? n : dn;
            if ((n < dn ? n : dn) * 3 < big * 2 || (n < dn ? n : dn) <= most)
                continue;
            int hit = 0;
            for (int i = 0, j = 0; i < n && j < dn;) {
                const Out * x = &o[from[b] + i], * y = &o[from[d] + j];
                const int64_t df = (x->e.time - bar[b]) - (y->e.time - bar[d]);
                if (df > 12000)
                    j++;
                else if (df < -12000)
                    i++;
                else
                    hit += x->k == y->k && x->fill == y->fill && x->e.frets == y->e.frets, i++, j++;
            }
            if (hit * 3 >= big * 2 && hit > most)
                most = hit, which = d;
        }
        for (int i = 0, j = 0; which >= 0 && i < n && j < from[which + 1] - from[which];) {
            Out * x = &o[from[b] + i];
            const Out * y = &o[from[which] + j];
            const int64_t df = (x->e.time - bar[b]) - (y->e.time - bar[which]);
            if (df > 12000)
                j++;
            else if (df < -12000)
                i++;
            else {
                if (x->k == y->k && x->fill == y->fill && x->e.frets == y->e.frets)
                    x->twin = y->twin;                  // (that note's own first time)
                i++, j++;
            }
        }
        chain[b] = head[h], head[h] = b;
    }
    free(from), free(chain), free(head);
}

// ---- 3. chords ----

// Where the band lands together: the crash, the downbeat, two parts on one hit, the first note after a rest. Each of the
// lead's notes is scored by what's under it, and the song's best are chords, about CHORDS of its notes. By score, not by
// turns: a riff that comes back has its chords in the same places
static bool pick_chords(List * L, const Line * l, const Part * const * parts, const int64_t * bar, const float * loud, int nbar,
                        int diff)
{
    Out * o = L->o;
    int n = L->n;
    float * sc = malloc(sizeof(float) * (size_t)n);
    if (!sc)
        return false;
    int64_t near = diff >= 3 ? 82000 : 150000;
    int at = 0, own = 0;
    for (int i = 0; i < n; i++) {
        sc[i] = -9;
        int64_t t = o[i].e.time, before = i ? t - o[i - 1].e.time : 4000000, after = i + 1 < n ? o[i + 1].e.time - t : 4000000;
        while (at + 1 < nbar && bar[at + 1] <= t)
            at++;
        if (bits(o[i].e.frets) > 1) {
            own++;
            continue;
        }
        if (o[i].fill || before < near || after < near)
            continue;
        float s = loud[at], with = 0;
        int lane = -1;
        for (int k = 0; k < KN; k++) {
            if (k == o[i].k || !l[k].n)
                continue;
            int e = first_at(&l[k], t - 12000);
            if (e >= l[k].n || l[k].e[e].time > t + 12000)
                continue;
            const Ev * h = &l[k].e[e];
            if (k == K_DRUMS)
                s += h->accent == 2 ? 3 : h->accent == 1 ? 1.2f : h->tom ? 1 : h->frets == 1 ? 0.6f : 0.1f;
            else
                with += 0.9f;
            if (lane < 0 || (k == K_DRUMS && h->accent))
                lane = lane_of(h->frets);
        }
        s += with > 1.8f ? 1.8f : with;
        s += o[i].slot == 0 ? (o[i].beat == 0 ? 1.7f : 1.0f) : o[i].slot == 2 ? 0.2f : -0.8f;
        s += before >= 450000 ? 0.8f : 0;
        s += o[i].e.len >= 400000 ? 0.6f : 0;
        if (o[i].e.accent == 2)
            s += 2.5f;                                  // (the drums lead: their own crash)
        if (o[i].k < K_VOX && in_solo(parts[o[i].k], t - 60000, t + 60000))
            s -= 1.2f;                                  // (a solo is a line)
        if (before < 108000 || after < 108000)
            s -= 0.7f;                                  // (inside a quick run: only the big ones)
        sc[i] = s;
        o[i].add = (uint8_t)(1 + (lane < 0 ? 4 - lane_of(o[i].e.frets) : lane));
    }
    // the same riff, the same chords: scored together, by the middle of its times
    float * sum = calloc((size_t)n * 2, sizeof(float));
    if (sum) {
        for (int i = 0; i < n; i++)
            if (sc[i] > -9)
                sum[o[i].twin * 2] += sc[i], sum[o[i].twin * 2 + 1] += 1;
        for (int i = 0; i < n; i++)
            if (sc[i] > -9) {
                sc[i] = sum[o[i].twin * 2] / sum[o[i].twin * 2 + 1];
                if (o[o[i].twin].add)
                    o[i].add = o[o[i].twin].add;
            }
        free(sum);
    }
    // the lowest score that keeps to the share
    float take = 1e9f;
    for (float th = 6; th > 2.35f; th -= 0.3f) {
        int made = 0;
        int64_t last = -((int64_t)1 << 60);
        for (int i = 0; i < n; i++) {
            if (bits(o[i].e.frets) > 1)
                last = o[i].e.time;
            else if (sc[i] >= th && o[i].e.time - last >= CHORD_GAP[diff])
                made++, last = o[i].e.time;
        }
        if (own + made > CHORDS[diff] * n && take < 1e8f)
            break;
        take = th;
    }
    int64_t last = -((int64_t)1 << 60);
    for (int i = 0; i < n; i++) {
        int64_t t = o[i].e.time;
        if (bits(o[i].e.frets) > 1) {
            last = t, o[i].add = 0;
            continue;
        }
        bool yes = sc[i] >= take;
        // in a fast run, one a beat or so: the hands come back to the run between
        int64_t before = i ? t - o[i - 1].e.time : 4000000, after = i + 1 < n ? o[i + 1].e.time - t : 4000000;
        int64_t gap = before < 170000 || after < 170000 ? CHORD_GAP[diff] * 9 / 5 : CHORD_GAP[diff];
        if (t - last < gap)
            yes = false;
        for (int j = i + 1; yes && j < n && o[j].e.time - t < gap; j++)
            yes = bits(o[j].e.frets) == 1 && sc[j] <= sc[i] + 0.4f;     // (a bigger hit is coming: that one)
        if (yes)
            last = t;
        else
            o[i].add = 0;
    }
    free(sc);
    return true;
}

// ---- 4. lanes ----

// A repeated note's other two keys, where hands need to share it: the other hand's first, and the ones the riff's other sounds have least to do with (use: how
// much each key's used round here). A riff on one low note with an accent over it went Green, Yellow, Red for the same note, or onto the accent's own key
static void mates(int f, const float * use, bool four, int out[2])
{
    out[0] = out[1] = f;
    for (int n = 0; n < 2; n++) {
        float best = 1e9f;
        for (int l = 0; l < 5; l++) {
            if (l == f || (four && l == 2) || (n && l == out[0]))
                continue;
            const bool same = f != 2 && l != 2 && (f < 2) == (l < 2);
            const float c = use[l] + (same ? 1.6f : l == 2 && f != 2 ? 0.8f : 0) + 0.12f * abs(l - (f < 2 ? 3 : f > 2 ? 1 : 3));
            if (c < best)
                best = c, out[n] = l;
        }
    }
}

// Which hand a companion has: the one the lead isn't on, four bars at a time, and the one it had unless the lead has clearly come over to it. 1 the left, 2 the
// right. (It was judged at each hit from the notes round it: the same snare went from one side to the other and back)
static void take_sides(const List * L, const int64_t * bar, int nbar, uint8_t * side)
{
    const Out * o = L->o;
    int now = 0;
    uint8_t who = 255;
    for (int i = 0, b = 0; i < L->n;) {
        while (b + 1 < nbar && bar[b + 1] <= o[i].e.time)
            b++;
        const int z = b + 4 < nbar ? b + 4 : nbar;
        const uint8_t lead = o[i].lead;
        int j = i, left = 0, right = 0;
        for (; j < L->n && o[j].e.time < bar[z] && o[j].lead == lead; j++)
            if (!o[j].fill)
                left += lane_of(o[j].e.frets) < 2, right += top_of(o[j].e.frets) > 2;
        j = j == i ? i + 1 : j;
        if (!now || lead != who)
            now = right > left ? 1 : 2;
        else if (now == 1 ? left > right * 3 / 2 + 2 : right > left * 3 / 2 + 2)
            now = 3 - now;
        who = lead;
        memset(side + i, now, (size_t)(j - i));
        i = j;
    }
}

// the lane a note asks for before anything's done about repeats: what it sounds like, on the board there is
static uint8_t base_lane(const Out * o, int side, bool held, bool four, bool low)
{
    const uint8_t f = o->e.frets;
    if (bits(f) != 1)
        return f;
    int l = lane_of(f);
    const bool one = o->fill && (!o->rest || held);
    if (o->k == K_DRUMS) {
        // the kit, the same way round whether it's under the lead or by itself: the snare the inner key of its hand, the hi-hat in the middle, the kick outside.
        // Under the lead one hand has all of it
        int w = l == 1 ? 1 : l == 2 ? (four ? 0 : 2) : l == 0 || one ? 0 : l;
        if (four && l == 2 && !one)
            w = 3;
        if (o->fill && side == 2)
            w = 4 - w;
        return (uint8_t)(1 << w);
    }
    if (one) {
        // another's line, squeezed into one hand: up still goes up
        const int w = four ? l > 1 : l < 2 ? 0 : l == 2 ? 1 : 2;
        return (uint8_t)(1 << (side == 1 ? w : four ? 3 + w : 2 + w));
    }
    if (four && l == 2)
        l = low ? 1 : 3;                                // (no Yellow: with whichever of its neighbours the line has less of)
    return (uint8_t)(1 << l);
}

static bool ask_lanes(List * L, const int64_t * bar, int nbar, bool four)
{
    Out * o = L->o;
    uint8_t * side = malloc((size_t)L->n);
    int hold = -1;
    int * prev = malloc(sizeof(int) * 2 * (size_t)L->n), * next = prev ? prev + L->n : NULL;
    if (!side || !prev) {
        free(side), free(prev);
        return false;
    }
    take_sides(L, bar, nbar, side);
    for (int i = 0, b = 0; i < L->n;) {
        // (four bars of one lead: where its Yellows go on four lanes)
        while (b + 1 < nbar && bar[b + 1] <= o[i].e.time)
            b++;
        const int z = b + 4 < nbar ? b + 4 : nbar;
        int j = i, red = 0, blue = 0, was = 0;
        for (; j < L->n && o[j].e.time < bar[z] && o[j].lead == o[i].lead; j++) {
            if (o[j].fill)
                continue;
            // (how often the line steps between Yellow and each of its neighbours: the one it steps to more has to be another key)
            red += (was | o[j].e.frets) == 6, blue += (was | o[j].e.frets) == 12;
            was = o[j].e.frets;
        }
        j = j == i ? i + 1 : j;
        for (int q = i; q < j; q++) {
            // (under a note held out: the hand that isn't holding it)
            if (hold >= 0 && o[hold].e.time + (int64_t)o[hold].e.len <= o[q].e.time)
                hold = -1;
            const bool held = hold >= 0 && o[q].fill;
            o[q].want = base_lane(&o[q], held ? lane_of(o[hold].want) <= 2 ? 2 : 1 : side[q], held, four, red < blue);
            if (o[q].e.len > 0 && q + 1 < L->n && o[q].e.time + (int64_t)o[q].e.len > o[q + 1].e.time)
                hold = q;
        }
        // and each sound's two mates for these bars: the same ones whenever it repeats, by how much the rest of what's played uses each key
        float all[5] = {0}, own[KN][5][5] = {{{0}}};
        for (int q = i; q < j; q++)
            for (int l = 0; l < 5; l++)
                if (o[q].want >> l & 1) {
                    all[l] += 1;
                    if (bits(o[q].e.frets) == 1)
                        own[o[q].k][lane_of(o[q].e.frets)][l] += 1;
                }
        for (int q = i; q < j; q++) {
            if (bits(o[q].want) != 1)
                continue;
            float use[5];
            int m[2];
            for (int l = 0; l < 5; l++)
                use[l] = 6 * (all[l] - own[o[q].k][lane_of(o[q].e.frets)][l]) / (j - i);
            mates(lane_of(o[q].want), use, four, m);
            o[q].pal = (uint8_t)(m[0] | m[1] << 4);
        }
        i = j;
    }
    // a chord strummed over and over leans to the next shape on the odd beats
    for (int i = 2; i < L->n; i++)
        if (bits(o[i].e.frets) == 2 && o[i - 1].e.frets == o[i].e.frets && o[i].e.time - o[i - 1].e.time < 330000 &&
            o[i].beat & 1) {
            uint8_t f = o[i].e.frets;
            o[i].want = f & 16 ? (uint8_t)(f >> 1) : (uint8_t)(f << 1);
        }
    // runs of one note from one part, wherever another's notes fall between (a companion has one hand: none of it here)
    int last[KN];
    for (int k = 0; k < KN; k++)
        last[k] = -1;
    for (int i = 0; i < L->n; i++)
        next[i] = -1;
    for (int i = 0; i < L->n; i++) {
        int k = o[i].k;
        if (o[i].fill && !o[i].rest)
            continue;
        prev[i] = last[k];
        if (last[k] >= 0)
            next[last[k]] = i;
        last[k] = i;
    }
    for (int i = 0; i < L->n; i++) {
        if ((o[i].fill && !o[i].rest) || bits(o[i].e.frets) != 1 ||
            (prev[i] >= 0 && o[prev[i]].e.frets == o[i].e.frets && o[i].e.time - o[prev[i]].e.time < 330000))
            continue;                                   // (not where a run starts)
        int n = 1, j = i;
        while (next[j] >= 0 && o[next[j]].e.frets == o[i].e.frets && o[next[j]].e.time - o[j].e.time < 330000)
            j = next[j], n++;
        if (n < 3 && !(n == 2 && o[next[i]].e.time - o[i].e.time < 200000))
            continue;                                   // (two quick ones trade hands as well)
        const int f = lane_of(o[i].want), m[2] = {o[i].pal & 15, o[i].pal >> 4};
        // with a note of it on a beat, the beats (and halves, where there are sixteenths) are its own key's; without, every other one from its first
        bool beat = false;
        for (int q = i;; q = next[q]) {
            beat |= o[q].slot == 0;
            if (q == j)
                break;
        }
        int64_t home = o[i].e.time - 1000000;           // when its own key was last struck
        int idx = 0;
        for (int q = i, p = -1; q >= 0; p = q, q = q == j ? -1 : next[q], idx++) {
            const int64_t g = p >= 0 ? o[q].e.time - o[p].e.time : o[next[q]].e.time - o[q].e.time;
            const int sl = o[q].slot;
            bool own;
            if (g >= 330000 || (p >= 0 && q - p > 1 && o[q].e.time - home >= 165000))
                own = true;                             // (slow; or somebody's in between, on the other hand: they take turns as it is)
            else if (!beat || n == 2)
                own = !(idx & 1);
            else if (sl == 0)
                own = true;
            else if (sl == 2) {
                // (its half: with a sixteenth either side it's the roll's, else from hand to hand)
                const bool quick = (p >= 0 && g < 160000) || (q != j && o[next[q]].e.time - o[q].e.time < 160000);
                own = quick && o[q].e.time - home >= 130000;
            } else
                own = false;
            const int w = own ? f : m[sl == 3 || sl == 5];
            o[q].want = (uint8_t)(1 << w);
            if (own)
                home = o[q].e.time;
        }
    }
    // whose the keys round each note are, when they aren't its own sound's
    for (int i = 0; i < L->n; i++) {
        uint8_t mine = o[i].want, theirs = 0;
        for (int way = -1; way <= 1; way += 2)
            for (int q = i + way; q >= 0 && q < L->n && llabs((long long)o[q].e.time - o[i].e.time) < 1000000; q += way)
                if (o[q].k == o[i].k && o[q].e.frets != o[i].e.frets)
                    theirs |= o[q].want;
                else if (o[q].k == o[i].k)
                    mine |= o[q].want;
        o[i].other = theirs & (uint8_t)~mine;
    }
    // a riff that came back asks for what it asked for the first time
    for (int i = 0; i < L->n; i++)
        if (o[i].twin != i && bits(o[o[i].twin].want) == bits(o[i].want))
            o[i].want = o[o[i].twin].want;
    free(prev), free(side);
    return true;
}

enum { CANDS = 12 };

static int candidates(const Out * o, bool four, uint8_t * m)
{
    int n = 0, c = bits(o->want);
    if (c <= 1) {
        for (int l = 0; l < 5; l++)
            if (!(four && l == 2))
                m[n++] = (uint8_t)(1 << l);
        return n;
    }
    uint8_t w = o->want;
    if (four && (w & 4)) {                              // (4-Lane has no Yellow: to a free lane beside it)
        w &= (uint8_t)~4;
        w |= !(w & 2) ? 2 : !(w & 8) ? 8 : 0;
    }
    m[n++] = w;
    if (bits(w) == 2) {
        int a = lane_of(w), b = top_of(w);
        // the same shape a lane along, and opened to a note a hand
        int s[4][2] = {{a - 1, b - 1}, {a + 1, b + 1}, {a, b + 1}, {a - 1, b}};
        for (int k = 0; k < 4; k++) {
            int x = s[k][0], y = s[k][1];
            if (x < 0 || y > 4 || (four && (x == 2 || y == 2)))
                continue;
            m[n++] = (uint8_t)(1 << x | 1 << y);
        }
        // and a note a hand, any of them; one made here may go back to the line's own note where nothing fits
        static const uint8_t split[4] = {1 | 8, 1 | 16, 2 | 8, 2 | 16};
        for (int k = 0; k < 4; k++) {
            bool had = false;
            for (int j = 0; j < n; j++)
                had |= m[j] == split[k];
            if (!had)
                m[n++] = split[k];
        }
        if (o->add)
            m[n++] = (uint8_t)(1 << a), m[n++] = (uint8_t)(1 << b);
    }
    return n;
}

// hands: 1 left, 2 right, 0 either (Yellow)
static int hand_of(uint8_t m)
{
    return (m & 3 ? 1 : 0) | (m & 0x18 ? 2 : 0);
}

static float middle(uint8_t m)
{
    return (lane_of(m) + top_of(m)) * 0.5f;
}

static float key_cost(uint8_t m, uint8_t p, int64_t g)
{
    if (!(m & p))
        return 0;
    if (bits(m) > 1 && m == p)
        return g < 230000 ? 12 : 0.3f;
    return g < 135000 ? 60 : g < 165000 ? 9 : g < 200000 ? 1.5f : g < 270000 ? 0.4f : 0;
}

static float step_cost(const Out * o, int i, uint8_t m, uint8_t p, uint8_t q)
{
    float c = 0;
    const Out * x = &o[i];
    // what the line asks for
    float d = fabsf(middle(m) - middle(x->want));
    c += d * (x->fill && !x->rest ? 0.8f : 1.0f) + (m != x->want ? 0.9f : 0);
    if (m != x->want && (m & x->other))
        c += 1.6f;
    if (x->add && bits(m) == 1)
        c += 6;
    if (x->lean && m != x->lean)
        c += LEAN;                                      // (a riff come back: as it was, where hands can)
    if (i < 1)
        return c;
    int64_t g1 = x->e.time - o[i - 1].e.time;
    c += key_cost(m, p, g1);
    if (g1 < 600000 && o[i - 1].k == x->k) {
        // up goes up and down goes down
        float w = middle(x->want) - middle(o[i - 1].want), h = middle(m) - middle(p);
        if (w * h < 0 || (w != 0 && h == 0))
            c += 0.9f;
    }
    if (g1 < 90000 && hand_of(m) && hand_of(m) == hand_of(p))
        c += 0.7f;
    if (i < 2)
        return c;
    int64_t g2 = x->e.time - o[i - 2].e.time;
    if ((m & q) && !(m & p))
        c += g2 < 135000 ? 14 : g2 < 160000 ? 1.5f : 0;
    if ((m & p) && (p & q) && g2 < 640000)
        c += 3;                                         // a third in a row on a key
    if (hand_of(m) && hand_of(m) == hand_of(p) && hand_of(p) == hand_of(q) && g2 < 210000)
        c += g2 < 170000 ? 5 : 2;
    return c;
}

static bool lay_lanes(List * L, bool four)
{
    Out * o = L->o;
    int n = L->n;
    typedef uint8_t Back[CANDS][CANDS];
    Back * back = malloc(sizeof(Back) * (size_t)n);
    uint8_t (*cand)[CANDS] = malloc((size_t)n * CANDS);
    uint8_t * nc = malloc((size_t)n);
    if (!back || !cand || !nc) {
        free(back), free(cand), free(nc);
        return false;
    }
    // the held notes' keys first (fixed where they're asked for), and the notes round them kept off those keys: a finger
    // needs a moment to come off a key, or onto it
    for (int i = 0; i + 1 < n; i++) {
        int64_t end = o[i].e.time + (int64_t)o[i].e.len;
        if (!o[i].e.len || end <= o[i + 1].e.time)
            continue;
        if (four && o[i].want == 4)
            o[i].want = 2;
        if (o[i].want & o[i].avoid)
            for (int l = 0; l < 5; l++)
                if (!(four && l == 2) && !(o[i].avoid >> l & 1)) {
                    o[i].want = (uint8_t)(1 << l);
                    break;
                }
        for (int j = i - 1; j >= 0 && o[i].e.time - o[j].e.time < 140000; j--)
            o[j].avoid |= o[i].want;
        for (int j = i + 1; j < n && o[j].e.time < end + 140000; j++)
            o[j].avoid |= o[i].want;
    }
    float now[CANDS][CANDS], next[CANDS][CANDS];        // [this note's][the one before's]
    // a held note's lane is taken till it ends: what its holder asks for (its own cost keeps it there)
    int hold = -1;
    for (int i = 0; i < n; i++) {
        nc[i] = (uint8_t)candidates(&o[i], four, cand[i]);
        if (hold >= 0 && o[hold].e.time + (int64_t)o[hold].e.len <= o[i].e.time)
            hold = -1;
        if (hold >= 0) {
            // only what the hand that's free can reach, off the held key
            uint8_t h = o[hold].want;
            int hh = lane_of(h) <= 2 ? 1 : 2, k = 0;
            for (int j = 0; j < nc[i]; j++)
                if (!(hand_of(cand[i][j]) & hh) && !(cand[i][j] & h))
                    cand[i][k++] = cand[i][j];
            nc[i] = (uint8_t)k;
            if (!k)
                cand[i][0] = h == 16 ? 2 : 16, nc[i] = 1;
        }
        if (o[i].e.len > 0 && i + 1 < n && o[i].e.time + (int64_t)o[i].e.len > o[i + 1].e.time) {
            hold = i;                                   // (fixed: where it's asked for)
            cand[i][0] = o[i].want, nc[i] = 1;
        } else if (o[i].avoid) {
            int k = 0;
            for (int j = 0; j < nc[i]; j++)
                if (!(cand[i][j] & o[i].avoid))
                    cand[i][k++] = cand[i][j];
            if (!k)                                     // (a chord with nowhere to go: a note of it)
                for (int l = 0; l < 5; l++)
                    if (!(four && l == 2) && !(o[i].avoid >> l & 1))
                        cand[i][k++] = (uint8_t)(1 << l);
            nc[i] = (uint8_t)(k ? k : 1);
        }
        for (int a = 0; a < CANDS; a++)
            for (int b = 0; b < CANDS; b++)
                next[a][b] = 1e18f;
        for (int a = 0; a < nc[i]; a++) {
            if (i == 0) {
                next[a][0] = step_cost(o, 0, cand[0][a], 0, 0);
                continue;
            }
            for (int b = 0; b < nc[i - 1]; b++) {
                int ncc = i > 1 ? nc[i - 2] : 1;
                for (int d = 0; d < ncc; d++) {
                    float v = now[b][d] + step_cost(o, i, cand[i][a], cand[i - 1][b], i > 1 ? cand[i - 2][d] : 0);
                    if (v < next[a][b])
                        next[a][b] = v, back[i][a][b] = (uint8_t)d;
                }
            }
        }
        float low = 1e18f;                              // (kept small, for a float's sake)
        for (int a = 0; a < CANDS; a++)
            for (int b = 0; b < CANDS; b++)
                low = next[a][b] < low ? next[a][b] : low;
        for (int a = 0; a < CANDS; a++)
            for (int b = 0; b < CANDS; b++)
                now[a][b] = next[a][b] < 1e17f ? next[a][b] - low : 1e18f;
    }
    int a = 0, b = 0;
    for (int x = 0; x < CANDS; x++)
        for (int y = 0; y < CANDS; y++)
            if (now[x][y] < now[a][b])
                a = x, b = y;
    for (int i = n - 1; i >= 0; i--) {
        o[i].got = cand[i][a];
        if (i) {
            int d = back[i][a][b];
            a = b, b = d;
        }
    }
    free(back), free(cand), free(nc);
    return true;
}

bool arcade_make(const Chart * c, int diff, bool four, bool holds, const ArcSung * sung, int nsung, const Range * sp, int nsp,
                 ArcChart * out)
{
    memset(out, 0, sizeof(*out));
    diff = diff < 0 ? 0 : diff > 3 ? 3 : diff;
    if (diff < 2)
        holds = false;
    Line l[KN];
    const Part * parts[KN] = {0};
    memset(l, 0, sizeof(l));
    int have = 0, total = 0;
    bool ok = false;
    List L = {0};
    int64_t * bar = NULL;
    float * loud = NULL;
    uint8_t * lead = NULL;
    for (int k = 0; k < K_VOX; k++) {
        parts[k] = chart_part(c, k_part[k], diff);
        if (!parts[k] || !parts[k]->note_count)
            continue;
        if (!line_from(parts[k], k == K_DRUMS, &l[k]))
            goto done;
        have += l[k].n > 0;
        total += l[k].n;
    }
    if (!have || c->beat_count < 2)
        goto done;
    if (nsung > 0 && (l[K_VOX].e = calloc((size_t)nsung, sizeof(Ev)))) {
        int hint = 0;
        for (int i = 0; i < nsung; i++) {
            int64_t t = sung[i].time;
            if (l[K_VOX].n && t - l[K_VOX].e[l[K_VOX].n - 1].time < 90000)
                continue;
            // sung a hair off the beat, played on it
            while (hint + 1 < c->beat_count && c->beats[hint + 1].time <= t)
                hint++;
            if (hint + 1 < c->beat_count && t >= c->beats[hint].time) {
                double b = c->beats[hint].time, s = (c->beats[hint + 1].time - b) / 4.0;
                double g = b + rint((t - b) / s) * s;
                if (s > 0 && fabs(g - t) < 45000)
                    t = (int64_t)g;
            }
            if (l[K_VOX].n && t - l[K_VOX].e[l[K_VOX].n - 1].time < 90000)
                continue;
            float h = sung[i].height < 0 ? 0 : sung[i].height > 1 ? 1 : sung[i].height;
            Ev e = {t, sung[i].len > 450000 ? sung[i].len : 0, 0, (uint8_t)(1 << (int)lrintf(h * 4)), 0, 0};
            l[K_VOX].e[l[K_VOX].n++] = e;
        }
        total += l[K_VOX].n;
    }
    int nbar = 0;
    for (int b = 0; b < c->beat_count; b++)
        nbar += c->beats[b].kind == 0;
    if (nbar < 2)
        goto done;
    bar = malloc(sizeof(int64_t) * (size_t)(nbar + 1));
    lead = calloc((size_t)nbar, 1);
    loud = calloc((size_t)nbar, sizeof(float));
    L.cap = total + 1;
    L.o = malloc(sizeof(Out) * (size_t)(L.cap + 1));
    if (!bar || !lead || !loud || !L.o)
        goto done;
    nbar = 0;
    for (int b = 0; b < c->beat_count; b++)
        if (c->beats[b].kind == 0)
            bar[nbar++] = c->beats[b].time - 25000;     // (a note a hair ahead of its bar is its bar's)
    int64_t bar_len = nbar > 1 ? bar[nbar - 1] - bar[nbar - 2] : 2000000;
    int64_t end = bar[nbar - 1] + bar_len;
    for (int k = 0; k < KN; k++)
        if (l[k].n && l[k].e[l[k].n - 1].time >= end)
            end = l[k].e[l[k].n - 1].time + 1;
    bar[nbar] = end;
    for (int k = 0; k < KN; k++)
        if (l[k].n && l[k].e[0].time < bar[0])
            bar[0] = l[k].e[0].time;
    for (int k = 0; k < KN; k++) {
        int used = 0, n = 0;
        float secs = 0;
        for (int b = 0; b < nbar && l[k].n; b++) {
            int from = first_at(&l[k], bar[b]), to = first_at(&l[k], bar[b + 1]);
            if (to > from)
                used++, n += to - from, secs += (bar[b + 1] - bar[b]) / 1e6f;
        }
        l[k].rate = used && secs > 0 ? n / secs : 0;
    }
    // how full the band is in each bar, 0 to 1 against the song's own fullest (over three bars: a section, not a fill)
    {
        float top = 0.5f;
        for (int b = 0; b < nbar; b++) {
            int a = b > 0 ? b - 1 : 0, z = b + 2 < nbar ? b + 2 : nbar;
            float v = 0;
            for (int k = 0; k < KN; k++)
                if (l[k].n)
                    v += first_at(&l[k], bar[z]) - first_at(&l[k], bar[a]);
            loud[b] = v / ((bar[z] - bar[a]) / 1e6f + 0.1f);
            top = loud[b] > top ? loud[b] : top;
        }
        for (int b = 0; b < nbar; b++) {
            float v = loud[b] / (top * 0.85f);
            loud[b] = v > 1 ? 1 : v;
        }
    }
    if (!pick_leads(c, l, parts, bar, nbar, diff, lead))
        goto done;
    // two bars at a time, the lead's stretch permitting: long enough for a companion's rhythm to settle
    for (int b = 0; b < nbar;) {
        int e = b + 1;
        if (e < nbar && lead[e] == lead[b])
            e++;
        int beats = 0;
        for (int q = 0; q < c->beat_count; q++)
            beats += c->beats[q].time - 25000 >= bar[b] && c->beats[q].time - 25000 < bar[e];
        add_bars(c, &L, l, lead[b], bar[b], bar[e], beats ? (bar[e] - bar[b]) / beats : 500000, diff, holds,
                 loud[b]);
        b = e;
    }
    // room between notes: too close and the companion's goes first. A blur no hands keep up (past 15 a second, a dozen
    // and more of them) is every other note from its start to its end, so it's still one even run
    int w = 0;
    for (int i = 0; i < L.n; i++) {
        int64_t g = w ? L.o[i].e.time - L.o[w - 1].e.time : (int64_t)1 << 60;
        if (g < GAP[diff]) {
            if (L.o[w - 1].fill && !L.o[i].fill && (w < 2 || L.o[i].e.time - L.o[w - 2].e.time >= GAP[diff]))
                L.o[w - 1] = L.o[i];
            continue;
        }
        L.o[w++] = L.o[i];
    }
    L.n = w, w = 0;
    for (int i = 0; i < L.n;) {
        int j = i + 1;
        while (j < L.n && L.o[j].e.time - L.o[j - 1].e.time < 66000)
            j++;
        for (int q = i; q < j; q++)
            if (j - i <= 12 || !((q - i) & 1))
                L.o[w++] = L.o[q];
        i = j;
    }
    L.n = w;
    if (L.n < 8)
        goto done;
    find_twins(&L, bar, nbar);
    // ---- 3. chords, sustains ----
    int hint = 0;
    int64_t last_chord = -((int64_t)1 << 60);
    for (int i = 0; i < L.n; i++) {
        Out * o = &L.o[i];
        place(c, o->e.time, &hint, &o->beat, &o->slot);
        int64_t before = i ? o->e.time - L.o[i - 1].e.time : 4000000;
        int64_t after = i + 1 < L.n ? L.o[i + 1].e.time - o->e.time : 4000000;
        int n = bits(o->e.frets);
        if (n > 1) {
            bool keep = diff > 0 && o->e.time - last_chord >= CHORD_GAP[diff] && before >= (diff >= 3 ? 125000 : 140000) &&
                        after >= (diff >= 3 ? 125000 : 140000);
            if (diff == 1 && !(o->e.len > 0 && before >= 400000))
                keep = false;
            if (o->fill && bits(o->e.frets) > 1 && before < 240000)
                keep = false;
            // three notes: a hit with room round it, else its two ends
            bool three = n >= 3 && diff >= 2 && before >= 220000 && after >= 220000 && o->e.time - last_chord >= 380000;
            if (!keep)
                o->e.frets = (uint8_t)(1 << top_of(o->e.frets));
            else {
                if (n >= 3 && !three)
                    o->e.frets = (uint8_t)(1 << lane_of(o->e.frets) | 1 << top_of(o->e.frets));
                else if (n > 3)                         // (no five-finger walls)
                    o->e.frets = (uint8_t)(1 << lane_of(o->e.frets) | 1 << top_of(o->e.frets) | (o->e.frets & 4 ? 4 : o->e.frets & 2 ? 2 : 8));
                last_chord = o->e.time;
            }
        }
    }
    if (diff >= 2 && !pick_chords(&L, l, parts, bar, loud, nbar, diff))
        goto done;
    for (int i = 0; i + 1 < L.n; i++) {
        Out * o = &L.o[i];
        if (!o->e.len)
            continue;
        int64_t stop = o->e.time + (int64_t)o->e.len;
        // held on under the other hand's taps: one key, long enough to be worth it, till the lead's next note
        int j = i + 1;
        if (holds && bits(o->e.frets) > 1 && !o->fill && o->e.len >= 700000 && L.o[j].fill && L.o[j].e.time < stop - 200000)
            o->e.frets = (uint8_t)(1 << lane_of(o->e.frets));   // (a chord held: one key of it, the other hand's free)
        if (holds && bits(o->e.frets) == 1 && !o->fill)
            while (j < L.n && L.o[j].fill && L.o[j].e.time < stop)
                j++;
        int64_t lim = j < L.n ? (int64_t)L.o[j].e.time - 60000 : stop;
        if (j > i + 1 && (stop < lim ? stop : lim) - o->e.time < 450000)
            lim = (int64_t)L.o[i + 1].e.time - 60000;   // (too short to hold under anything)
        if (stop > lim) {
            int64_t len = lim - o->e.time;
            if (len < 90000)
                len = 0;
            o->e.beats = (uint16_t)(o->e.beats * (double)len / o->e.len);
            o->e.len = (uint64_t)len;
        }
        if (j > i + 1 && o->e.len)
            o->add = 0;                                 // (one key held, the other hand's free)
        // nothing under a hold is held itself, and nothing under it is a chord
        for (int q = i + 1; q < L.n && L.o[q].e.time < o->e.time + (int64_t)o->e.len; q++) {
            L.o[q].e.len = 0, L.o[q].e.beats = 0, L.o[q].add = 0;
            if (bits(L.o[q].e.frets) > 1)
                L.o[q].e.frets = (uint8_t)(1 << top_of(L.o[q].e.frets));
        }
    }
    if (!ask_lanes(&L, bar, nbar, four))
        goto done;
    // the chords' second notes, on the hand the line isn't on: the crash its outer key, anything else the inner one, and not a key that hand has only just had or
    // is about to
    for (int i = 0; i < L.n; i++)
        if (L.o[i].add) {
            const int f = lane_of(L.o[i].want), x = L.o[i].add - 1;
            const bool right = f < 2 || (f == 2 && x > 2);
            int w = right ? x == 4 ? 4 : 3 : x == 4 ? 0 : 1;
            uint8_t busy = 0;
            if (i && L.o[i].e.time - L.o[i - 1].e.time < 200000)
                busy |= L.o[i - 1].want;
            if (i + 1 < L.n && L.o[i + 1].e.time - L.o[i].e.time < 200000)
                busy |= L.o[i + 1].want;
            const int other = right ? 7 - w : 1 - w;
            if ((busy >> w & 1) && !(busy >> other & 1))
                w = other;
            L.o[i].want |= (uint8_t)(1 << w);
        }
    // the lanes, twice: the second time with every riff that came back leaning to what its first time was given
    {
        uint8_t * want = malloc((size_t)L.n);
        int back = 0;
        for (int i = 0; want && i < L.n; i++)
            want[i] = L.o[i].want;
        if (!lay_lanes(&L, four)) {
            free(want);
            goto done;
        }
        // (by vote: each time it comes says where the note fell, and what the most of them say it leans to. Its first time alone decided, whatever that one was
        // squeezed by)
        uint8_t * say = want ? calloc((size_t)L.n * 2, 1) : NULL;
        for (int i = 0; say && i < L.n; i++) {
            const int t = L.o[i].twin;
            uint8_t * v = say + t * 2;                  // (whose turn it is, and by how many)
            if (v[1] == 0)
                v[0] = L.o[i].got, v[1] = 1;
            else if (v[0] == L.o[i].got)
                v[1] += v[1] < 255;
            else
                v[1]--;
        }
        for (int i = 0; say && i < L.n; i++) {
            const int t = L.o[i].twin;
            if (t != i && bits(say[t * 2]) == bits(want[i]))
                L.o[i].lean = say[t * 2], L.o[t].lean = say[t * 2], back++;
        }
        free(say);
        if (back) {
            for (int i = 0; i < L.n; i++) {
                L.o[i].want = want[i], L.o[i].avoid = 0;
            }
            if (!lay_lanes(&L, four)) {
                free(want);
                goto done;
            }
        }
        free(want);
    }
    out->notes = calloc((size_t)L.n + 1, sizeof(Note));
    out->src = calloc((size_t)L.n + 1, 1);
    out->lead = calloc((size_t)L.n + 1, 1);
    out->sp = calloc((size_t)(nsp > 0 ? nsp : 0) + 1, sizeof(Range));
    if (!out->notes || !out->src || !out->lead || !out->sp) {
        free(out->notes), free(out->src), free(out->lead), free(out->sp);
        memset(out, 0, sizeof(*out));
        goto done;
    }
    for (int i = 0; i < L.n; i++) {
        const Out * o = &L.o[i];
        Note * n = &out->notes[i];
        n->time = (int32_t)o->e.time;
        n->len = o->e.len;
        n->sustain_beats = o->e.beats;
        if (n->len && !n->sustain_beats) {
            double q = (chart_quarters(c, (n->time + (double)n->len) / 1e6) - chart_quarters(c, n->time / 1e6)) * 100;
            n->sustain_beats = (uint16_t)(q > 65000 ? 65000 : q);
        }
        n->frets = four ? (uint8_t)((o->got & 3) | ((o->got >> 1) & 0x0c)) : o->got;
        n->flags = NOTE_TAP;
        out->src[i] = k_part[o->k];
        out->lead[i] = k_part[o->lead];
    }
    out->count = L.n;
    out->solo = have == 1;
    // the Star Power phrases that have notes in them, their last note marked
    for (int r = 0; r < nsp; r++) {
        int last = -1;
        for (int i = 0; i < L.n; i++)
            if (out->notes[i].time >= sp[r].start && out->notes[i].time < sp[r].end)
                out->notes[i].flags |= NOTE_SP, last = i;
        if (last >= 0) {
            out->notes[last].flags |= NOTE_SP_END;
            out->sp[out->sp_count++] = sp[r];
        }
    }
    ok = true;
done:
    for (int k = 0; k < KN; k++)
        free(l[k].e);
    free(L.o), free(bar), free(lead), free(loud);
    return ok;
}
