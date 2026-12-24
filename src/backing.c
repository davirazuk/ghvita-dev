// see backing.h. (A chart of one guitar - and one song in eight is - had a drummer going round the same two beats, a bassist copying the lead note for note, and with no guitar
// charted a guitarist strumming eighths at nothing: "animations on guitar only charts and arcade one instrument charts" - the user)
#include "backing.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Note * n;
    int count, cap;
} Out;

static void add(Out * o, int64_t t, int64_t len, int frets, int flags)
{
    if (o->count == o->cap) {
        const int cap = o->cap ? o->cap * 2 : 2048;
        Note * n = realloc(o->n, (size_t)cap * sizeof(Note));
        if (!n)
            return;
        o->n = n, o->cap = cap;
    }
    if (o->count && o->n[o->count - 1].time >= t)       // (one after another, always)
        return;
    o->n[o->count++] = (Note){.time = (int32_t)t, .len = len > 0 ? (uint32_t)len : 0, .frets = (uint8_t)frets, .flags = (uint8_t)flags};
}

static uint32_t mix(uint32_t h)
{
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu;
    return h ^ h >> 16;
}

static const Part * hardest(const Chart * c, int part)
{
    for (int d = DIFF_COUNT - 1; d >= 0; d--) {
        const Part * p = chart_part(c, part, d);
        if (p && p->note_count > 0)
            return p;
    }
    return NULL;
}

// the first note at t or after it
static int from(const Part * p, int64_t t)
{
    int lo = 0, hi = p->note_count;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (p->notes[mid].time < t)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// something sounding within `near` of t
static bool sounding(const Part * const * all, int n, int64_t t, int64_t near)
{
    for (int i = 0; i < n; i++) {
        const int k = from(all[i], t - near);
        if (k < all[i]->note_count && all[i]->notes[k].time <= t + near)
            return true;
        if (k > 0 && all[i]->notes[k - 1].time + (int64_t)all[i]->notes[k - 1].len >= t - near)
            return true;
    }
    return false;
}

static int fingers(int f)
{
    f &= 0x1f;
    return (f & 1) + (f >> 1 & 1) + (f >> 2 & 1) + (f >> 3 & 1) + (f >> 4 & 1);
}

static int lowest(int f)
{
    for (int k = 0; k < 5; k++)
        if (f >> k & 1)
            return k;
    return -1;                  // (an open string)
}

// The bass under a lead: its chords' roots, on them, and the beat kept between them; a long chord held; through a run of single notes the root goes on in eighths
static void bass_from(const Chart * c, const Part * lead, const Part * const * all, int na, Out * o)
{
    int root = 0;
    int64_t held = -1;
    for (int b = 0; b + 1 < c->beat_count; b++) {
        const int64_t t0 = c->beats[b].time, dt = c->beats[b + 1].time - t0, h = dt / 2;
        if (dt < 150000 || dt > 3000000)
            continue;
        for (int s = 0; s < 2; s++) {
            const int64_t t = t0 + s * h;
            const int k = from(lead, t - h / 2);
            const Note * n = k < lead->note_count && lead->notes[k].time < t + h / 2 ? &lead->notes[k] : NULL;
            if (n && (fingers(n->frets) > 1 || (!s && b % 2 == 0))) {
                const int l = lowest(n->frets);
                root = l < 0 ? 0 : l > 3 ? 3 : l;
            }
            if (t < held - h / 2)
                continue;
            if (!sounding(all, na, t, dt * 5 / 4))
                continue;
            // (on the lead's own time where it has one there: a push is pushed by both)
            const int64_t at = n && llabs(n->time - t) < h / 3 ? n->time : t;
            if (n && n->len > (uint32_t)(dt * 3 / 2)) {
                add(o, at, n->len - h / 2, 1 << root, 0);
                held = at + n->len;
            } else if (n || !s)
                add(o, at, 0, 1 << root, 0);
        }
    }
}

// A guitar over a bass (or keys): its roots as chords of two on the beat, single notes between
static void guitar_from(const Chart * c, const Part * low, Out * o)
{
    int b = 0;
    for (int i = 0; i < low->note_count; i++) {
        const Note * n = &low->notes[i];
        while (b + 1 < c->beat_count && c->beats[b + 1].time <= n->time)
            b++;
        const int64_t dt = b + 1 < c->beat_count ? c->beats[b + 1].time - c->beats[b].time : 500000, off = llabs((int64_t)n->time - c->beats[b].time);
        const bool on = off < dt / 6 || off > dt * 5 / 6 || n->len > (uint32_t)dt;
        int f = n->frets & 0x1f;
        if (fingers(f) <= 1 && on) {
            const int r = lowest(f) < 0 ? 0 : lowest(f);
            f = r < 4 ? 1 << r | 1 << (r + 1) : 0x18;
        }
        add(o, n->time, n->len, f ? f : 1, on ? 0 : n->flags);
    }
}

// A guitar with only drums to go by: a chord a bar, four bars round, struck where the kick and the snare are
static void guitar_from_drums(const Chart * c, const Part * drums, const Part * const * all, int na, uint32_t seed, Out * o)
{
    static const uint8_t round_[5][4] = {{0, 3, 1, 2}, {0, 0, 3, 2}, {1, 0, 3, 3}, {0, 2, 3, 1}, {2, 3, 0, 1}};
    int bar = -1;
    for (int b = 0; b + 1 < c->beat_count; b++) {
        const int64_t t0 = c->beats[b].time, dt = c->beats[b + 1].time - t0, h = dt / 2;
        bar += !c->beats[b].kind;
        if (dt < 150000 || dt > 3000000)
            continue;
        const int r = round_[(seed + (uint32_t)(bar < 0 ? 0 : bar) / 16) % 5][(bar < 0 ? 0 : bar) & 3], chord = 1 << r | 1 << (r + 1);
        for (int s = 0; s < 2; s++) {
            const int64_t t = t0 + s * h;
            if (!sounding(all, na, t, dt * 3 / 2))
                continue;
            bool struck = !s && !c->beats[b].kind;
            for (int k = from(drums, t - h / 3); k < drums->note_count && drums->notes[k].time < t + h / 3; k++)
                struck |= (drums->notes[k].frets & (FRET_OPEN | 1)) != 0;
            if (struck)
                add(o, t, 0, chord, 0);
        }
    }
}

static bool section_at(const Chart * c, int64_t t, int64_t near)
{
    for (int i = 0; i < c->section_count; i++)
        if (llabs((int64_t)c->sections[i].time - t) < near)
            return true;
    return false;
}

static bool in_chorus(const Chart * c, int64_t t)
{
    const Section * at = NULL;
    for (int i = 0; i < c->section_count && c->sections[i].time <= t + 20000; i++)
        at = &c->sections[i];
    return at && (strstr(at->name, "horus") || strstr(at->name, "CHORUS") || strstr(at->name, "efr") || strstr(at->name, "olo"));
}

// The drums: the snare on two and four, the kick where the lead leans (or on one and three), the hi-hat in eighths, the ride through a chorus; a crash as a section comes in, and every
// eighth bar a turn round the toms into the next. They wait while nothing's sounding
static void drums_from(const Chart * c, const Part * lead, const Part * const * all, int na, uint32_t seed, Out * o)
{
    int bar = -1, k = 0, of = 4;
    bool resting = true;
    for (int b = 0; b + 1 < c->beat_count; b++) {
        const int64_t t0 = c->beats[b].time, dt = c->beats[b + 1].time - t0;
        if (!c->beats[b].kind || bar < 0) {
            bar++, k = 0;
            for (of = 1; b + of < c->beat_count && c->beats[b + of].kind; of++)
                ;
        } else
            k++;
        if (dt < 150000 || dt > 3000000)
            continue;
        if (!sounding(all, na, t0, dt * 9 / 4)) {
            resting = true;
            continue;
        }
        const bool quick = dt < 375000, turn = (section_at(c, t0 + (of - k) * dt, dt / 2) && bar > 0) || bar % 8 == 7;       // (over 160 a minute: the hi-hat on the beats alone)
        const bool in = !k && (resting || section_at(c, t0, dt / 2) || (bar % 8 == 0 && bar > 0));
        const int top = in_chorus(c, t0) ? 4 : 2;
        const uint32_t h = mix(seed + (uint32_t)(bar & 3) * 31u + (uint32_t)k * 7u);
        resting = false;
        if (turn && k == of - 1 && of > 1) {
            // round the kit
            static const uint8_t way[3][4][2] = {{{1, 0}, {1, 0}, {2, NOTE_TOM_Y}, {8, NOTE_TOM_G}}, {{1, 0}, {2, NOTE_TOM_Y}, {4, NOTE_TOM_B}, {8, NOTE_TOM_G}},
                                                 {{2, NOTE_TOM_Y}, {2, NOTE_TOM_Y}, {8, NOTE_TOM_G}, {8, NOTE_TOM_G}}};
            const int w = (int)(mix(seed + (uint32_t)bar) % 3), parts = quick ? 2 : 4;
            for (int s = 0; s < parts; s++)
                add(o, t0 + dt * s / parts, 0, way[w][s * 4 / parts][0], way[w][s * 4 / parts][1]);
            continue;
        }
        const bool snare = of == 3 ? k == 2 : of == 6 ? k == 3 : (k & 1);
        for (int s = 0; s < (quick ? 1 : 2); s++) {
            const int64_t t = t0 + dt * s / 2;
            bool leans = false;             // (a chord of the lead's here)
            for (int j = lead ? from(lead, t - dt / 6) : 0; lead && j < lead->note_count && lead->notes[j].time < t + dt / 6; j++)
                leans |= fingers(lead->notes[j].frets) > 1;
            int f = in && !s ? 8 : top;
            if (snare && !s)
                f |= 1;
            else if ((!s && (k == 0 || (k == 2 && of == 4))) || (leans && (h >> (3 + s) & 3)) || (s && !(h >> 7 & 3)))
                f |= FRET_OPEN;
            add(o, t, 0, f, 0);
        }
    }
}

Part * backing_part(const Chart * c, int part)
{
    if (!c || c->beat_count < 8)
        return NULL;
    static const int lead_of[6] = {PART_GUITAR, PART_COOP, PART_RHYTHM, PART_KEYS, PART_BASS, PART_DRUMS};
    const Part * all[6], * lead = NULL, * drums = hardest(c, PART_DRUMS);
    int na = 0;
    for (int i = 0; i < 6; i++) {
        const Part * p = lead_of[i] == part ? NULL : hardest(c, lead_of[i]);
        if (!p)
            continue;
        all[na++] = p;
        // (the first of them there's anything to: a chart's bass of seven notes is no lead)
        if (lead_of[i] != PART_DRUMS && (!lead || (lead->note_count < 60 && p->note_count > lead->note_count)))
            lead = p;
    }
    if (!na)
        return NULL;
    uint32_t seed = 2166136261u;
    for (int i = 0; i < all[0]->note_count && i < 64; i++)
        seed = (seed ^ (uint32_t)all[0]->notes[i].time) * 16777619u;
    Out o = {0};
    if (part == PART_DRUMS)
        drums_from(c, lead, all, na, seed, &o);
    else if (part == PART_BASS && lead)
        bass_from(c, lead, all, na, &o);
    else if (part == PART_GUITAR && lead)
        guitar_from(c, lead, &o);
    else if (drums) {
        guitar_from_drums(c, drums, all, na, seed, &o);
        for (int i = 0; part == PART_BASS && i < o.count; i++)          // (the bass: the same chords' roots)
            o.n[i].frets = (uint8_t)(o.n[i].frets & -o.n[i].frets);
    }
    Part * p = o.count > 0 ? calloc(1, sizeof(Part)) : NULL;
    if (!p) {
        free(o.n);
        return NULL;
    }
    p->part = part, p->diff = DIFF_EXPERT, p->notes = o.n, p->note_count = o.count;
    return p;
}

void backing_free(Part * p)
{
    if (!p)
        return;
    free((void *)p->notes);
    free(p);
}
