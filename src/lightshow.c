// World Tour's lightshow (see lightshow.h). The rig as the disc's import wrote it (<zone>.lsh, disc_band.inc's
// write_lightshow): its lights, its housings and the snapshots; played as lightshow.qb plays them.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "disc.h"
#include "lightshow.h"
#include "band3d.h"
#include "plat.h"
#include "light_groups.inc"

enum { NL = 256, NH = 256, NS = 64, NMS = 16 };

typedef struct {
    uint32_t key;
    int type;                   // 0 point, 1 spot, 2 ambient, 3 dir
    bool world;                 // World Tour's "vertexlight": it lights the venue's own walls and floor, corner by corner (the others only who stands in it)
    uint8_t of;                 // what it lights: LS_ROOM, LS_BAND, ... (light_groups.inc)
    float pos[3], dir[3];
} Light;

// what a lamp of World Tour's lights, by its name's checksum (one the table hasn't: the room)
static uint8_t group_of(uint32_t key)
{
    int lo = 0, hi = (int)(sizeof(light_groups) / sizeof(light_groups[0])) - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (light_groups[m].key == key)
            return light_groups[m].of;
        if (light_groups[m].key < key)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return LS_ROOM;
}

typedef struct {
    uint32_t key;
    int kind;
    float pos[3];
} House;

// one light's or housing's settings in a snapshot
typedef struct {
    float col[3], inten, a0, a1;
    float hot, field;           // a spot's cone, whole angles in degrees: full light within the first, none past the second (0: not said)
} LSet;

typedef struct {
    float pos[3], q[4], r0, r1, range, col[3], dens;
} HSet;

typedef struct {
    uint32_t key;
    int nl, nh;
    short * li, * hi;
    LSet * l;
    HSet * h;
} Snap;

static struct {
    bool ok;
    int nl, nh, ns;
    Light light[NL];
    House house[NH];
    Snap snap[NS];
    int mood[LS_MOODS][3][NMS], nmood[LS_MOODS][3];
    char proc[LS_MOODS][3];         // 'b' blackout, 'f' flare, 's' strobe, 'p' poor, '-' generic
    // now: each light's and housing's settings blended from what they were to the snapshot's
    LSet lfrom[NL], lto[NL], lnow[NL];
    HSet hfrom[NH], hto[NH], hnow[NH];
    bool lon[NL], hon[NH];
    double blend_t, blend_len;
    // and as the lamps show it: a filament comes up in a twentieth of a second and goes down in a fifth, and a housing takes its time to turn
    LSet lshow[NL];
    HSet hshow[NH];
    float lheat[NL][3], hheat[NH][3];
    double shown_t, least;      // (least: no look sooner than this after the last)
    int mood_now, step_now, quality_now, at[LS_MOODS];
    bool strobe_dark;
    int snap_now;               // the snapshot last played
    LsBeam beams[NH + 4];
    int nbeams;
    // a colour over the whole show (LightShow_OverrideColor: the song's own script asks for it), how far it's in, and the venue's own for each name
    float over[3], over_k;
    bool over_on;
    float named[8][3];
    // the follow spots: on each of the band, by how much, and what the lamp at the back of the hall sees of them
    struct { float k, want, col[3], at[3], from[3]; } follow[4];
} ls;

enum { LC_RED, LC_ORANGE, LC_YELLOW, LC_GREEN, LC_BLUE, LC_PURPLE, LC_MAGENTA, LC_WHITE };
static const char * const colour_names[8] = {"red", "orange", "yellow", "green", "blue", "purple", "magenta", "white"};

static void snaps_free(void)
{
    for (int i = 0; i < ls.ns; i++) {
        free(ls.snap[i].li);
        free(ls.snap[i].hi);
        free(ls.snap[i].l);
        free(ls.snap[i].h);
    }
    ls.ns = 0;
}

static void qrot3(const float q[4], const float v[3], float o[3])
{
    // o = q v q*
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float t[3] = {2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])};
    o[0] = v[0] + w * t[0] + (y * t[2] - z * t[1]);
    o[1] = v[1] + w * t[1] + (z * t[0] - x * t[2]);
    o[2] = v[2] + w * t[2] + (x * t[1] - y * t[0]);
}

// two lists of the same length made longer; false: no memory, both as they were
static bool grow(void ** a, void ** b, int cap, size_t as, size_t bs)
{
    void * x = realloc(*a, (size_t)cap * as);
    if (!x)
        return false;
    *a = x;
    x = realloc(*b, (size_t)cap * bs);
    if (!x)
        return false;
    *b = x;
    return true;
}

bool ls_load(const char * zone)
{
    snaps_free();
    memset(&ls, 0, sizeof(ls));
    const char * vd = disc_venue_dir();
    if (!vd || !zone)
        return false;
    char path[700];
    float off[3];
    snprintf(path, sizeof(path), "%s%s.lsh", vd, venue3d_lends(zone, off));
    plat_wait_asset(path);      // the page's venue pack
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    static const char * const moods[LS_MOODS] = {"intro", "blackout", "flare", "strobe", "wash", "prelude", "exposition",
                                                  "risingAction", "tension", "climax", "fallingAction", "resolution", "pyro",
                                                  "silhouette"};
    // the moods name their snapshots by key, which come after them: kept to resolve at the end
    static uint32_t mkeys[LS_MOODS][3][NMS];
    memset(mkeys, 0, sizeof(mkeys));
    static const float usual[8][3] = {{1, 0.05f, 0.03f}, {0.97f, 0.50f, 0.16f}, {0.99f, 0.86f, 0.22f}, {0.20f, 0.90f, 0.32f}, {0.08f, 0.48f, 0.97f}, {0.60f, 0.28f, 0.91f}, {0.94f, 0.27f, 1}, {1, 1, 1}};
    memcpy(ls.named, usual, sizeof(ls.named));
    char line[512];
    Snap * s = NULL;
    int cap_l = 0, cap_h = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned key;
        int a, b;
        float v[16];
        if (line[0] == 'C') {
            char nm[16];
            if (sscanf(line + 1, "%15s %f %f %f", nm, &v[0], &v[1], &v[2]) == 4)
                for (int k = 0; k < 8; k++)
                    if (!strcasecmp(nm, colour_names[k]))
                        for (int q = 0; q < 3; q++)
                            ls.named[k][q] = v[q] / 255;
            continue;
        }
        if (line[0] == 'L' && ls.nl < NL) {
            Light * L = &ls.light[ls.nl];
            if (sscanf(line + 2, "%x %d %d %f %f %f %f %f %f", &key, &a, &b, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 9) {
                L->key = key, L->type = a, L->world = b != 0, L->of = group_of(key);
                for (int k = 0; k < 3; k++)
                    L->pos[k] = v[k] + off[k];
                memcpy(L->dir, v + 3, 12);
                ls.nl++;
            }
        } else if (line[0] == 'H' && ls.nh < NH) {
            House * H = &ls.house[ls.nh];
            if (sscanf(line + 2, "%x %d %f %f %f", &key, &a, &v[0], &v[1], &v[2]) == 5) {
                H->key = key, H->kind = a;
                for (int k = 0; k < 3; k++)
                    H->pos[k] = v[k] + off[k];
                ls.nh++;
            }
        } else if (line[0] == 'M') {
            char mood[32], proc[16];
            int q, n = 0;
            if (sscanf(line + 2, "%31s %d %15s%n", mood, &q, proc, &n) < 3 || q < 0 || q > 2)
                continue;
            int m = -1;
            for (int k = 0; k < LS_MOODS; k++)
                if (!strcmp(moods[k], mood))
                    m = k;
            if (m < 0)
                continue;
            ls.proc[m][q] = proc[0] == '-' ? '-' : proc[0];
            const char * p = line + 2 + n;
            int used, c = 0;
            while (c < NMS && sscanf(p, "%x%n", &key, &used) == 1) {
                mkeys[m][q][c++] = key;
                p += used;
            }
            ls.nmood[m][q] = c;
        } else if (line[0] == 'S' && ls.ns < NS) {
            s = &ls.snap[ls.ns++];
            memset(s, 0, sizeof(*s));
            sscanf(line + 2, "%x", &key);
            s->key = key;
            cap_l = cap_h = 0;
        } else if (line[0] == 'l' && s) {
            v[6] = v[7] = 0;
            if (sscanf(line + 2, "%d %f %f %f %f %f %f %f %f", &a, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) < 7 || a < 0 || a >= ls.nl)
                continue;
            if (s->nl == cap_l) {
                if (!grow((void **)&s->li, (void **)&s->l, cap_l ? cap_l * 2 : 32, sizeof(short), sizeof(LSet)))
                    continue;
                cap_l = cap_l ? cap_l * 2 : 32;
            }
            LSet * o = &s->l[s->nl];
            for (int c = 0; c < 3; c++)
                o->col[c] = v[c] / 255;
            o->inten = v[3], o->a0 = v[4], o->a1 = v[5], o->hot = v[6], o->field = v[7];
            s->li[s->nl++] = (short)a;
        } else if (line[0] == 'h' && s) {
            if (sscanf(line + 2, "%d %f %f %f %f %f %f %f %f %f %f %f %f %f", &a, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                       &v[7], &v[8], &v[9], &v[10], &v[11], &v[12]) != 14 || a < 0 || a >= ls.nh)
                continue;
            if (s->nh == cap_h) {
                if (!grow((void **)&s->hi, (void **)&s->h, cap_h ? cap_h * 2 : 32, sizeof(short), sizeof(HSet)))
                    continue;
                cap_h = cap_h ? cap_h * 2 : 32;
            }
            HSet * o = &s->h[s->nh];
            memcpy(o->pos, v, 12);
            float qq = v[3] * v[3] + v[4] * v[4] + v[5] * v[5];
            o->q[0] = v[3], o->q[1] = v[4], o->q[2] = v[5], o->q[3] = qq < 1 ? sqrtf(1 - qq) : 0;
            o->r0 = v[6], o->r1 = v[7], o->range = v[8];
            for (int c = 0; c < 3; c++)
                o->col[c] = v[9 + c] / 255;
            o->dens = v[12];
            s->hi[s->nh++] = (short)a;
        }
    }
    fclose(f);
    for (int m = 0; m < LS_MOODS; m++)
        for (int q = 0; q < 3; q++) {
            int n = 0;
            for (int i = 0; i < ls.nmood[m][q]; i++)
                for (int k = 0; k < ls.ns; k++)
                    if (ls.snap[k].key == mkeys[m][q][i] && n < NMS)
                        ls.mood[m][q][n++] = k;
            ls.nmood[m][q] = n;
        }
    ls.ok = ls.ns > 0 && (ls.nh > 0 || ls.nl > 0);
    ls.mood_now = -1;
    ls.blend_len = 0.15;            // lightshow_defaultblendtime
    ls.shown_t = ls.blend_t = -1e9;
    plat_log("lightshow: %s: %d lights, %d housings, %d snapshots", zone, ls.nl, ls.nh, ls.ns);
    return ls.ok;
}

bool ls_ready(void)
{
    return ls.ok;
}

static void play(int snap, double t)
{
    const Snap * s = &ls.snap[snap];
    ls.snap_now = snap;
    memcpy(ls.lfrom, ls.lnow, sizeof(ls.lfrom));
    memcpy(ls.hfrom, ls.hnow, sizeof(ls.hfrom));
    for (int i = 0; i < s->nl; i++) {
        ls.lto[s->li[i]] = s->l[i];
        if (!ls.lon[s->li[i]])
            ls.lfrom[s->li[i]] = s->l[i];   // (first time: no blend in from nothing's position)
        ls.lon[s->li[i]] = true;
    }
    for (int i = 0; i < s->nh; i++) {
        ls.hto[s->hi[i]] = s->h[i];
        if (!ls.hon[s->hi[i]]) {
            ls.hfrom[s->hi[i]] = s->h[i];
            ls.hfrom[s->hi[i]].dens = 0;
        }
        ls.hon[s->hi[i]] = true;
    }
    ls.blend_t = t;
}

static void blend(double t);

// how long a look stays at the least: a song's own show steps them on its sixteenths, with no time between them, and back and forth between two of them the whole room was light and
// dark eight times a second ("some weird lighting blinking" - the user, in Assassin). One a beat, or a half of a slow one
void ls_pace(double beat_len)
{
    double d = beat_len < 0.2 ? 0.2 : beat_len > 2 ? 2 : beat_len;
    while (d * 0.5 >= 0.28)
        d *= 0.5;
    ls.least = (d < 0.28 ? 0.28 : d) * 0.92;
}

void ls_update(double t, int mood, int step, int quality)
{
    if (!ls.ok)
        return;
    if (t >= ls.blend_t && t - ls.blend_t < ls.least && ls.mood_now >= 0) {
        blend(t);                   // (what it's asked for now it's asked for still when this one's had its time)
        return;
    }
    mood = mood < 0 || mood >= LS_MOODS ? LS_WASH : mood;
    // the quality's snapshots, or the nearest the venue has
    int q = quality < 0 ? 0 : quality > 2 ? 2 : quality;
    if (!ls.nmood[mood][q])
        q = ls.nmood[mood][1] ? 1 : ls.nmood[mood][2] ? 2 : 0;
    if (!ls.nmood[mood][q]) {
        mood = LS_WASH;
        q = ls.nmood[mood][1] ? 1 : ls.nmood[mood][2] ? 2 : 0;
    }
    int n = ls.nmood[mood][q];
    if (n && (mood != ls.mood_now || q != ls.quality_now)) {
        // a mood enters: its next snapshot (CycleNextSnapshot)
        ls.at[mood] = (ls.at[mood] + 1) % n;
        play(ls.mood[mood][q][ls.at[mood]], t);
        ls.mood_now = mood, ls.quality_now = q, ls.step_now = step;
    } else if (n && step != ls.step_now) {
        // its event: the generic moods step on to the next; a blackout or a flare holds its one
        char p = ls.proc[mood][q];
        if (p != 'b' && p != 'f') {
            ls.at[mood] = (ls.at[mood] + 1) % n;
            play(ls.mood[mood][q][ls.at[mood]], t);
        }
        ls.step_now = step;
    }
    blend(t);
}

// a set's snapshot by its place in the file, played and blended to (a venue with snapshots but no moods: the main
// menu's soundcheck set, its four)
void ls_snapshot(double t, int index)
{
    static int now = -1;
    if (!ls.ok || ls.ns <= 0)
        return;
    index %= ls.ns;
    if (index < 0)
        index += ls.ns;
    if (index != now || ls.mood_now != -1) {
        play(index, t);
        now = index;
        ls.mood_now = -1;
    }
    blend(t);
}

// a lamp's light on its way to what it's set to, each of its colours by itself
static float heat(float now[3], const float col[3], float k, float up, float down, float out[3])
{
    float m = 0;
    for (int c = 0; c < 3; c++) {
        const float to = col[c] * k;
        now[c] += (to - now[c]) * (to > now[c] ? up : down);
        m = fmaxf(m, now[c]);
    }
    for (int c = 0; c < 3; c++)
        out[c] = m > 1e-5f ? now[c] / m : 0;
    return m;
}

// a lamp's colour with the song's own over it: as bright as it was
static void coloured(float c[3])
{
    const float m = fmaxf(c[0], fmaxf(c[1], c[2])), k = ls.over_k;
    for (int q = 0; q < 3; q++)
        c[q] += (ls.over[q] * m - c[q]) * k;
}

static void lamps(double t)
{
    const float dt = (float)(t - ls.shown_t);
    const bool cut = dt < 0 || dt > 0.3f;
    ls.shown_t = t;
    const float up = cut ? 1 : 1 - expf(-dt / 0.05f), down = cut ? 1 : 1 - expf(-dt / 0.20f), turn = cut ? 1 : 1 - expf(-dt / 0.11f);
    for (int i = 0; i < ls.nl; i++) {
        LSet * o = &ls.lshow[i];
        const LSet * w = &ls.lnow[i];
        if (!ls.lon[i])
            continue;
        const bool dark = o->inten < 0.01f;
        o->inten = heat(ls.lheat[i], w->col, w->inten, up, down, o->col);
        const float k = dark ? 1 : turn;
        o->a0 += (w->a0 - o->a0) * k, o->a1 += (w->a1 - o->a1) * k, o->hot += (w->hot - o->hot) * k, o->field += (w->field - o->field) * k;
    }
    ls.nbeams = 0;
    for (int i = 0; i < ls.nh; i++) {
        HSet * o = &ls.hshow[i];
        const HSet * w = &ls.hnow[i];
        if (!ls.hon[i])
            continue;
        // (dark, it's turned already when it comes on)
        const float k = o->dens < 0.02f ? 1 : turn, sg = o->q[0] * w->q[0] + o->q[1] * w->q[1] + o->q[2] * w->q[2] + o->q[3] * w->q[3] < 0 ? -1 : 1;
        float l = 0;
        for (int c = 0; c < 4; c++)
            o->q[c] = k >= 1 ? w->q[c] : o->q[c] + (sg * w->q[c] - o->q[c]) * k, l += o->q[c] * o->q[c];
        l = l > 1e-9f ? 1 / sqrtf(l) : 1;
        for (int c = 0; c < 4; c++)
            o->q[c] *= l;
        for (int c = 0; c < 3; c++)
            o->pos[c] += (w->pos[c] - o->pos[c]) * k;
        o->r0 += (w->r0 - o->r0) * k, o->r1 += (w->r1 - o->r1) * k, o->range += (w->range - o->range) * k;
        o->dens = heat(ls.hheat[i], w->col, w->dens, up, down, o->col);
        if (o->dens < 0.01f || o->range < 0.1f || !ls.house[i].kind)
            continue;
        LsBeam * B = &ls.beams[ls.nbeams++];
        static const float fwd[3] = {0, 0, -1};
        memcpy(B->pos, o->pos, 12);
        qrot3(o->q, fwd, B->dir);
        B->r0 = o->r0, B->r1 = o->r1, B->range = o->range, B->kind = ls.house[i].kind;
        for (int c = 0; c < 3; c++)
            B->col[c] = o->col[c] * o->dens;
    }
    // (the song's colour comes in and goes out in an eighth of a second or so; a follow spot comes up as its shutter's opened)
    const float in = cut ? 1 : 1 - expf(-dt / 0.09f), iris = cut ? 1 : 1 - expf(-dt / 0.16f);
    ls.over_k += ((ls.over_on ? 0.88f : 0) - ls.over_k) * in;
    for (int r = 0; r < 4; r++) {
        ls.follow[r].k += (ls.follow[r].want - ls.follow[r].k) * iris;
        if (ls.follow[r].k < 0.02f)
            continue;
        LsBeam * B = &ls.beams[ls.nbeams++];
        float l = 0;
        for (int c = 0; c < 3; c++)
            B->pos[c] = ls.follow[r].from[c], B->dir[c] = ls.follow[r].at[c] - B->pos[c], l += B->dir[c] * B->dir[c];
        l = sqrtf(l > 1e-6f ? l : 1e-6f);
        for (int c = 0; c < 3; c++)
            B->dir[c] /= l, B->col[c] = ls.follow[r].col[c] * ls.follow[r].k * 1.35f;
        // (on past them, into the boards: a beam's drawn fading out over its second half, and this one's brightest where it lands)
        B->r0 = 0.09f, B->r1 = 1.30f, B->range = l * 1.5f, B->kind = 2;
    }
}

// The follow spots: who's in one (0..1 each), where they are (their chest), and where each lamp stands, at the back of the hall. col: NULL, as they come: white, a touch warm
void ls_follow(const float want[4], const float at[4][3], const float from[4][3], const float * col)
{
    for (int r = 0; r < 4; r++) {
        ls.follow[r].want = want[r];
        memcpy(ls.follow[r].at, at[r], 12);
        memcpy(ls.follow[r].from, from[r], 12);
        for (int c = 0; c < 3; c++)
            ls.follow[r].col[c] = col ? col[c] : c == 0 ? 1 : c == 1 ? 0.95f : 0.86f;
    }
}

float ls_followed(int r, float col[3])
{
    if (!ls.ok || r < 0 || r > 3)
        return 0;
    memcpy(col, ls.follow[r].col, 12);
    return ls.follow[r].k;
}

// a colour over the whole show (LS_*'s names' order: red orange yellow green blue purple magenta white; -1: its own again)
void ls_colour(int which)
{
    ls.over_on = which >= 0 && which < 8;
    if (ls.over_on)
        memcpy(ls.over, ls.named[which], 12);
}

static void blend(double t)
{
    // where everything is between what it was and the snapshot's
    float k = ls.blend_len > 0 ? (float)((t - ls.blend_t) / ls.blend_len) : 1;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    float dark = ls.strobe_dark ? 0 : 1;
    for (int i = 0; i < ls.nl; i++) {
        LSet * a = &ls.lfrom[i], * b = &ls.lto[i], * o = &ls.lnow[i];
        for (int c = 0; c < 3; c++)
            o->col[c] = a->col[c] + (b->col[c] - a->col[c]) * k;
        if (ls.over_k > 0.001f && ls.light[i].type != 2)
            coloured(o->col);
        o->inten = (a->inten + (b->inten - a->inten) * k) * (ls.light[i].type == 2 ? 1 : dark);
        o->a0 = a->a0 + (b->a0 - a->a0) * k;
        o->a1 = a->a1 + (b->a1 - a->a1) * k;
        o->hot = a->hot + (b->hot - a->hot) * k, o->field = a->field + (b->field - a->field) * k;
    }
    for (int i = 0; i < ls.nh; i++) {
        HSet * a = &ls.hfrom[i], * b = &ls.hto[i], * o = &ls.hnow[i];
        if (!ls.hon[i])
            continue;
        float qa[4], d = a->q[0] * b->q[0] + a->q[1] * b->q[1] + a->q[2] * b->q[2] + a->q[3] * b->q[3], sg = d < 0 ? -1 : 1, l = 0;
        for (int c = 0; c < 4; c++)
            qa[c] = a->q[c] + (sg * b->q[c] - a->q[c]) * k, l += qa[c] * qa[c];
        l = l > 0 ? 1 / sqrtf(l) : 1;
        for (int c = 0; c < 4; c++)
            o->q[c] = qa[c] * l;
        for (int c = 0; c < 3; c++) {
            o->pos[c] = a->pos[c] + (b->pos[c] - a->pos[c]) * k;
            o->col[c] = a->col[c] + (b->col[c] - a->col[c]) * k;
        }
        if (ls.over_k > 0.001f)
            coloured(o->col);
        o->r0 = a->r0 + (b->r0 - a->r0) * k;
        o->r1 = a->r1 + (b->r1 - a->r1) * k;
        o->range = a->range + (b->range - a->range) * k;
        o->dens = (a->dens + (b->dens - a->dens) * k) * dark;
    }
    lamps(t);
}

void ls_strobe(bool on)
{
    ls.strobe_dark = !on;
}

// Animate the rendered cones only. Each blend rebuilds these from the rig,
// so a second view of the same frame never feeds motion back into the lamps.
void ls_sweep(double beat, float energy, bool star)
{
    if (ls.mood_now == LS_BLACKOUT || ls.mood_now == LS_STROBE || ls.mood_now == LS_SILHOUETTE)
        return;
    const float phase = (float)fmod(beat, 16.0) * 0.39269908f;
    const float drive = fminf(1, fmaxf(0, energy));
    for (int i = 0; i < ls.nbeams; i++) {
        LsBeam *b = &ls.beams[i];
        // Opposite banks cross slowly, followed by a travelling accent.
        const float side = b->pos[0] < 0 ? -1 : 1;
        const float offset = b->pos[2] * 0.32f + fabsf(b->pos[0]) * 0.22f;
        const float angle = side * (0.055f + 0.13f * drive) * sinf(phase * 2 + offset);
        const float x = b->dir[0], y = b->dir[1], c = cosf(angle), s = sinf(angle);
        b->dir[0] = c * x - s * y;
        b->dir[1] = s * x + c * y;
        const float wave = 0.5f + 0.5f * cosf(phase * 4 - b->pos[0] * 0.55f);
        const float accent = wave * wave * drive;
        b->r1 *= 0.94f + 0.18f * wave;
        for (int k = 0; k < 3; k++) {
            float gain = 0.96f + 0.34f * accent;
            if (star) gain *= k == 0 ? 0.72f : k == 1 ? 1.08f : 1.24f;
            b->col[k] = fminf(1, b->col[k] * gain);
        }
    }
}

int ls_beams(const LsBeam ** out)
{
    *out = ls.beams;
    return ls.ok ? ls.nbeams : 0;
}

// (each venue has one for the room, one for the band and one for the crowd, very different: asked for one it hasn't, the room's)
void ls_aimed_at(int what, float out[3])
{
    out[0] = out[1] = out[2] = 0;
    for (int i = 0; ls.ok && i < ls.nl; i++)
        if (ls.light[i].of == what && ls.light[i].type == 3 && ls.lon[i])
            for (int c = 0; c < 3; c++)
                out[c] += ls.lshow[i].col[c] * ls.lshow[i].inten;
}

int ls_ambient_light(int what)
{
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; ls.ok && i < ls.nl; i++) {
            const int of = ls.light[i].of;
            if (ls.light[i].type == 2 && (pass == 2 || of == (!pass ? what : what > LS_BAND && what < LS_CROWD ? LS_BAND : LS_ROOM)))
                return i;
        }
    return -1;
}

void ls_ambient_of(int what, float out[3])
{
    const int i = ls_ambient_light(what);
    for (int c = 0; c < 3; c++)
        out[c] = i >= 0 && ls.lon[i] ? ls.lshow[i].col[c] * ls.lshow[i].inten : 0;
}

void ls_ambient(float out[3])
{
    ls_ambient_of(LS_ROOM, out);
}

// how much of a spot's light there is off its line (cs: the cosine of how far), softly out of its cone; one that doesn't say its cone: a wide one
float ls_cone(float cs, float hot, float field)
{
    float in = 0.87f, out = 0.5f;
    if (field > 1) {
        // (half a degree from the full light to none in most: a hard edge a floor's corners can't draw. A fifth of the cone, inside and out)
        const float f = field * 0.5f * 1.15f, h = fminf(hot * 0.5f, field * 0.5f * 0.75f);
        in = cosf(h * 0.0174533f), out = cosf(f * 0.0174533f);
    }
    const float k = (cs - out) / fmaxf(1e-4f, in - out);
    return k <= 0 ? 0 : k >= 1 ? 1 : k * k * (3 - 2 * k);
}

// how much of light i there is at a point (the venue's metres) and the unit way toward it: a point light and a spot by their falloff (full to
// attenstart, none past attenend; a spot only inside its cone), a directional one whole
static float light_at(int i, const float p[3], float v[3])
{
    const Light * L = &ls.light[i];
    const LSet * s = &ls.lshow[i];
    if (!ls.lon[i] || L->type == 2 || s->inten <= 0)
        return 0;
    if (L->type == 3) {
        for (int c = 0; c < 3; c++)
            v[c] = -L->dir[c];
        return 1;
    }
    for (int c = 0; c < 3; c++)
        v[c] = L->pos[c] - p[c];
    const float d = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (d < 1e-3f || d >= s->a1)
        return 0;
    for (int c = 0; c < 3; c++)
        v[c] /= d;
    const float w = d <= s->a0 ? 1 : (s->a1 - d) / (s->a1 - s->a0);
    return L->type == 1 ? w * ls_cone(-(v[0] * L->dir[0] + v[1] * L->dir[1] + v[2] * L->dir[2]), s->hot, s->field) : w;
}

void ls_on(int who, const float p[3], LsOn * o)
{
    memset(o, 0, sizeof(*o));
    ls_ambient_of(LS_DRUMMER + who, o->amb);
    float lum[3] = {0, 0, 0}, low = 0;
    for (int i = 0; ls.ok && i < ls.nl; i++) {
        const int of = ls.light[i].of;
        float v[3];
        if (of != LS_ROOM && of != LS_BAND && of != LS_DRUMMER + who)
            continue;                   // (somebody else's, the crowd's, a thing's)
        const float w = light_at(i, p, v);
        if (w <= 0)
            continue;
        // from the crowd's side of them, or from behind: from the left or from the right (one level with them is some of both)
        float f = (v[2] + 0.25f) * 2;
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        const float part[3] = {f, (1 - f) * (v[0] < 0), (1 - f) * (v[0] >= 0)};
        const float * c = ls.lshow[i].col, in = ls.lshow[i].inten * w, l = (0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]) * in;
        for (int k = 0; k < 3; k++) {
            lum[k] += l * part[k];
            for (int q = 0; q < 3; q++)
                o->from[k].col[q] += c[q] * in * part[k], o->from[k].dir[q] += v[q] * l * part[k];
        }
        low += v[1] < -0.1f ? l : 0;
    }
    if (ls.ok && who >= 0 && who < 4 && ls.follow[who].k > 0.02f) {
        // (the follow spot's: from the crowd's side, over their heads)
        const float * c = ls.follow[who].col, in = ls.follow[who].k * 0.85f, l = (0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]) * in;
        float v[3], d = 0;
        for (int q = 0; q < 3; q++)
            v[q] = ls.follow[who].from[q] - p[q], d += v[q] * v[q];
        d = sqrtf(d > 1e-6f ? d : 1e-6f);
        lum[0] += l;
        for (int q = 0; q < 3; q++)
            o->from[0].col[q] += c[q] * in, o->from[0].dir[q] += v[q] / d * l;
    }
    for (int k = 0; k < 3; k++)
        for (int q = 0; q < 3 && lum[k] > 0; q++)
            o->from[k].dir[q] /= lum[k];
    const float all = lum[0] + lum[1] + lum[2];
    o->low = all > 0 ? low / all : 0;
}

// the lamps that light the venue itself, up to max: which of its lights each is (ls_light), where it hangs, which way it points, its kind, how far it
// reaches (full to a0, none past a1: the middle of what the snapshots set) and how strong it usually is
static int fcmp(const void * a, const void * b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

int ls_world_lights(LsLamp * out, int max)
{
    int n = 0;
    for (int i = 0; ls.ok && i < ls.nl && n < max; i++) {
        const Light * L = &ls.light[i];
        if (!L->world || L->type == 2 || (L->of != LS_ROOM && L->of != LS_THING))
            continue;
        float a[5][NS];
        int k = 0;
        for (int s = 0; s < ls.ns; s++)
            for (int q = 0; q < ls.snap[s].nl; q++) {
                const LSet * o = &ls.snap[s].l[q];
                if (ls.snap[s].li[q] != i || o->inten <= 0 || k >= NS)
                    continue;
                a[3][k] = o->hot, a[4][k] = o->field;
                a[0][k] = o->a0, a[1][k] = o->a1, a[2][k++] = o->inten * fmaxf(o->col[0], fmaxf(o->col[1], o->col[2]));
            }
        if (!k)
            continue;                   // (never lit)
        for (int c = 0; c < 5; c++)
            qsort(a[c], (size_t)k, sizeof(float), fcmp);
        LsLamp * o = &out[n++];
        o->light = i, o->type = L->type, o->a0 = a[0][k / 2], o->a1 = a[1][k / 2], o->power = a[2][k / 2], o->hot = a[3][k / 2], o->field = a[4][k / 2];
        memcpy(o->pos, L->pos, 12), memcpy(o->dir, L->dir, 12);
    }
    return n;
}

// where the light behind the band comes from, all the show's snapshots together: the lamps that point down and at the crowd
bool ls_behind(float out[3])
{
    float d[3] = {0, 0, 0};
    for (int s = 0; ls.ok && s < ls.ns; s++)
        for (int q = 0; q < ls.snap[s].nl; q++) {
            const Light * L = &ls.light[ls.snap[s].li[q]];
            const LSet * o = &ls.snap[s].l[q];
            if ((L->type != 1 && L->type != 3) || L->of >= LS_CROWD || L->dir[1] > -0.1f || L->dir[2] < 0.1f)
                continue;
            for (int c = 0; c < 3; c++)
                d[c] -= L->dir[c] * o->inten * fmaxf(o->col[0], fmaxf(o->col[1], o->col[2]));
        }
    const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int c = 0; c < 3; c++)
        out[c] = l > 0.01f ? d[c] / l : 0;
    return l > 0.01f;
}

int ls_snap_now(void)
{
    return ls.ok ? ls.snap_now : -1;
}

int ls_snaps(void)
{
    return ls.ok ? ls.ns : 0;
}

bool ls_snap_light(int s, int light, float col[3])
{
    for (int q = 0; s >= 0 && s < ls.ns && q < ls.snap[s].nl; q++)
        if (ls.snap[s].li[q] == light) {
            for (int c = 0; c < 3; c++)
                col[c] = ls.snap[s].l[q].col[c] * ls.snap[s].l[q].inten;
            return true;
        }
    col[0] = col[1] = col[2] = 0;
    return false;
}

int ls_light_count(void)
{
    return ls.ok ? ls.nl : 0;
}

bool ls_light(int i, float pos[3], float col[3], float * a0, float * a1, int * type)
{
    if (!ls.ok || i < 0 || i >= ls.nl || !ls.lon[i])
        return false;
    memcpy(pos, ls.light[i].pos, 12);
    for (int c = 0; c < 3; c++)
        col[c] = ls.lshow[i].col[c] * ls.lshow[i].inten;
    *a0 = ls.lshow[i].a0, *a1 = ls.lshow[i].a1, *type = ls.light[i].type;
    return true;
}

// ------------------------------------------------------------------------------- the song's own lightshow notes
// A World Tour song's own show (disc/songshow/<name>.lsn, written by the import): its mood changes, its snapshot steps,
// strobes and blend times, played as lightshow_iterator does.
static struct {
    int n, at;
    uint32_t * t;
    uint8_t * note;
    int nc;
    uint32_t * ct;
    uint8_t * cnote;
    char file[64];
    int mood, step, blend_ms;
    bool strobe;
    bool loaded;
    bool spots;                     // it says who's in a follow spot
    uint8_t spot;                   // who is: a bit each
    int spot_col;                   // and its colour (-1 as it comes)
    unsigned pyro;                  // jets it's asked for since anybody last looked (ls_song_pyro)
} sn;

static void norm(const char * s, char * o, int n)
{
    int k = 0;
    // the title squashed: letters and digits, lower case, "(live)" and the like dropped
    int depth = 0;
    for (; *s && k + 1 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '(' || c == '[')
            depth++;
        else if ((c == ')' || c == ']') && depth)
            depth--;
        else if (!depth && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            o[k++] = (char)(c | 0x20);
    }
    o[k] = 0;
}

// a script's file, its notes into sn
static bool sn_read(const char * dir, const char * best)
{
    char ip[700], line[400];
    snprintf(ip, sizeof(ip), "%s%s", dir, best);
    FILE * f = fopen(ip, "r");
    if (!f)
        return false;
    int cap = 0, ccap = 0;
    snprintf(sn.file, sizeof(sn.file), "%s", best);
    while (fgets(line, sizeof(line), f)) {
        unsigned t, note, len;
        if (line[0] == 'c' && sscanf(line + 2, "%u %u %u", &t, &note, &len) == 3) {
            if (sn.nc == ccap) {
                if (!grow((void **)&sn.ct, (void **)&sn.cnote, ccap ? ccap * 2 : 256, 4, 1))
                    continue;
                ccap = ccap ? ccap * 2 : 256;
            }
            sn.ct[sn.nc] = t, sn.cnote[sn.nc++] = (uint8_t)note;
            continue;
        }
        if (line[0] != 'l' || sscanf(line + 2, "%u %u %u", &t, &note, &len) != 3)
            continue;
        if (sn.n == cap) {
            if (!grow((void **)&sn.t, (void **)&sn.note, cap ? cap * 2 : 512, 4, 1))
                continue;
            cap = cap ? cap * 2 : 512;
        }
        sn.t[sn.n] = t, sn.note[sn.n++] = (uint8_t)note;
        sn.spots = sn.spots || (note >= 91 && note <= 97 && (note & 1));
    }
    fclose(f);
    plat_log("lightshow: the song's own (%s, %d notes, %d camera notes)", best, sn.n, sn.nc);
    return sn.n > 0 || sn.nc > 0;
}

static bool sn_try(const char * dir, const char * want_title, const char * want_artist)
{
    char ip[700];
    // every song the import wrote: the one whose title (and artist, when both have one) is this chart's
    snprintf(ip, sizeof(ip), "%sindex.txt", dir);
    FILE * idx = fopen(ip, "r");
    if (!idx)
        return false;
    char line[400], best[64] = "";
    while (fgets(line, sizeof(line), idx)) {
        char file[64], title[160], artist[160];
        char * a = strchr(line, '\t'), * b = a ? strchr(a + 1, '\t') : NULL;
        if (!a || !b)
            continue;
        *a = 0, *b = 0;
        b[strcspn(b + 1, "\r\n") + 1] = 0;
        snprintf(file, sizeof(file), "%s", line);
        norm(a + 1, title, sizeof(title));
        norm(b + 1, artist, sizeof(artist));
        if (title[0] && !strcmp(title, want_title) && (!artist[0] || !want_artist[0] || !strcmp(artist, want_artist) ||
                                                      strstr(artist, want_artist) || strstr(want_artist, artist))) {
            snprintf(best, sizeof(best), "%s", file);
            break;
        }
    }
    fclose(idx);
    if (!best[0])
        return false;
    return sn_read(dir, best);
}

// own: the song's folder ("": none to look in), where it may have a script of its own: show.lsn, as the import writes World Tour's (T and A lines, and "l <ms> <note> <length>" and "c <ms> <note> <length>", in
// World Tour's numbers: LightShow_NoteMapping, CameraCuts_NoteMapping)
bool ls_song(const char * title, const char * artist, const char * own)
{
    free(sn.t);
    free(sn.note);
    free(sn.ct);
    free(sn.cnote);
    memset(&sn, 0, sizeof(sn));
    sn.mood = -1, sn.blend_ms = -1, sn.spot_col = -1;
    ls_colour(-1);
    if (!title)
        return false;
    char t[160], a[160];
#ifndef __vita__
    if (getenv("GHV_LSSONG"))
        title = getenv("GHV_LSSONG"), artist = "";      // (a test: this disc song's show on whatever chart)
#endif
    if (own && own[0] && sn_read(own, "show.lsn"))
        return sn.loaded = true;
    norm(title, t, sizeof(t));
    norm(artist ? artist : "", a, sizeof(a));
    const char * vd = disc_venue_dir();
    if (!vd || !t[0])
        return false;
    char dir[700];
    snprintf(dir, sizeof(dir), "%s../songshow/", vd);
    sn.loaded = sn_try(dir, t, a);
    return sn.loaded;
}

bool ls_song_at(double t, int * mood, int * step, bool * strobe)
{
    if (!sn.loaded || !sn.n)
        return false;
    uint32_t ms = t < 0 ? 0 : (uint32_t)(t * 1000);
    if (sn.at > 0 && sn.at <= sn.n && sn.t[sn.at - 1] > ms) {
        // (back in time: a restart) from the top
        sn.at = 0, sn.mood = -1, sn.step = 0, sn.strobe = false, sn.spot = 0, sn.spot_col = -1, sn.pyro = 0;
        ls_colour(-1);
    }
    static const int moods[] = {LS_SILHOUETTE, LS_PYRO, LS_RESOLUTION, LS_FALLING, LS_CLIMAX, LS_TENSION, LS_RISING,
                                LS_EXPOSITION, LS_PRELUDE, LS_WASH, LS_STROBE, LS_FLARE, LS_BLACKOUT, LS_INTRO};   // 71..84
    static const float times[] = {0, 0.05f, 0.1f, 0.15f, 0.2f, 0.25f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1};  // 40..53
    while (sn.at < sn.n && sn.t[sn.at] <= ms) {
        int n = sn.note[sn.at++];
        if (n >= 71 && n <= 84)
            sn.mood = moods[n - 71], sn.step++;
        else if (n == 57 || n == 58)
            sn.step++;
        else if (n == 60)
            sn.strobe = !sn.strobe, sn.step++;
        else if (n >= 40 && n <= 53)
            ls.blend_len = times[n - 40];
        else if (n == 39)
            ls.blend_len = 0.15;                            // (LightShow_SetTime Default)
        else if (n >= 61 && n <= 69) {
            // LightShow_OverrideColor: 69 red, orange, yellow, green, blue, purple, magenta, 62 white, 61 off
            ls_colour(n == 61 ? -1 : 69 - n);
        } else if (n >= 90 && n <= 97) {
            // LightShow_EnableSpotlights: the drummer off and on, the bassist, the guitarist, the singer
            static const uint8_t who[4] = {0, 3, 2, 1};
            const int r = who[(n - 90) >> 1];
            sn.spot = (uint8_t)(n & 1 ? sn.spot | 1u << r : sn.spot & ~(1u << r));
        } else if (n >= 98 && n <= 105) {
            // LightShow_SpotlightColor: 105 red .. 98 white
            sn.spot_col = 105 - n == LC_WHITE ? -1 : 105 - n;
        } else if (n >= 20 && n <= 37 && sn.t[sn.at - 1] + 250 > ms)
            sn.pyro |= n >= 32 ? 1 : n >= 28 ? 2 : n >= 24 ? 4 : 8;      // LightShow_PyroEvent: the front row, from above, in the middle, at the back (not ones gone by: a seek)
    }
    if (sn.mood < 0)
        return false;
    *mood = sn.mood, *step = sn.step, *strobe = sn.strobe;
    return true;
}

// who the song's own script has in a follow spot (a bit each: 1 the drummer, 2 the singer, 4 the guitarist, 8 the bassist) and its colour; -1: it says nothing of them
int ls_song_spots(const float ** col)
{
    *col = sn.spot_col >= 0 ? ls.named[sn.spot_col] : NULL;
    return sn.loaded && sn.spots ? sn.spot : -1;
}

// the jets it's asked for since the last time: 1 the front row, 2 from above, 4 the middle, 8 the back
unsigned ls_song_pyro(void)
{
    const unsigned p = sn.loaded ? sn.pyro : 0;
    sn.pyro = 0;
    return p;
}

int ls_song_cams(const uint32_t ** at, const uint8_t ** notes)
{
    *at = sn.ct, *notes = sn.cnote;
    return sn.loaded ? sn.nc : 0;
}

int ls_housings(float (*out)[3], int max)
{
    int n = 0;
    for (int i = 0; ls.ok && i < ls.nh && n < max; i++)
        memcpy(out[n++], ls.house[i].pos, 12);
    return n;
}
