// World Tour's crowd on its own venues: the zone's impostor billboards (<zone>.crq), each showing one of the zone's
// crowd models (<zone>_crowd.png, <zone>.crp: rendered by the import from the zone's crowd peds and their clips) in the
// crowd's mood, facing the lens about the upright as Billboard_Fast does, seen from the front or behind.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "disc.h"
#include "lightshow.h"
#include "plat.h"
#include "wtcrowd.h"
#include "wtcam.h"
#include "crowd_boxes.inc"
#include "crowd_moves.inc"
#include "crowd_fill.inc"

enum { MAXQ = BAND3D_CROWD, MAXM = 8, MOODS = 4 };

typedef struct {
    float p[3], hw, y0, y1, uv[4];
    float iu, iv;               // one over how much of its cell it shows, across and down
    uint8_t top[3], bot[3];     // baked colour
    uint8_t model, rank;        // rank: who's left out first when there's room for fewer (any order that isn't theirs)
    uint16_t nth;               // which of World Tour's they are, as its file has them
    float phase;
} Q;

static CrowdOne one_[MAXQ];             // the same, as people (crowd3d.c)
static struct {
    bool ok;
    int n, own;                 // (own: how many of them World Tour stood there)
    bool grounded;              // their feet are on the ground: crowd_fill.inc knew where it is
    Q q[MAXQ];
    int cols, rows, cw, ch, frames, views, moods;
    float per[MAXM][MOODS];
    Tex * tex;
    char zone[32];
    const uint8_t (*box)[4];    // the part of its cell each clip's in (crowd_boxes.inc)
    const int8_t (*way)[8][2];  // and how it moves from one of its pictures to the next (crowd_moves.inc)
    int mood, mood_was;         // what they're feeling, what they were, and since which beat
    double mood_at;
    bool had_mood, ones, surf;  // (surf: the ways over their heads have been looked for)
    float ones_at[3];           // (the stage they were turned to)
    bool riders;                // (some of them are on boats)
    struct { float eye[3], back[3]; int keep; } shot[2];        // the shot each view had last, and how many of them it draws, of 256
} C;

static int by_z(const void * a, const void * b)
{
    const float x = ((const Q *)a)->p[2], y = ((const Q *)b)->p[2];
    return x < y ? -1 : x > y;
}

// the places World Tour left bare (crowd_fill.inc): each somebody like those round them, the first to be left out where there's room for fewer
static void fill(const char * zone)
{
    const int own = C.own;
#ifndef __vita__
    if (getenv("GHV_CROWDFILL"))        // (the tool's own look)
        return;
#endif
    for (size_t i = 0; i < sizeof(crowd_fills) / sizeof(crowd_fills[0]); i++) {
        if (strcmp(zone, crowd_fills[i].zone) || crowd_fills[i].own != own)
            continue;
        // (the ground under those of World Tour's, worked out once and for all: seven thousand questions of a venue's triangles were a tenth of a second of a Vita's loading)
        for (int j = 0; j < own; j++) {
            const float by = crowd_fills[i].ground[C.q[j].nth] * 0.01f;
            C.q[j].y0 += by, C.q[j].y1 += by;
        }
        C.grounded = true;
#ifndef __vita__
        if (getenv("GHV_NOFILLCROWD"))  // (tests: World Tour's alone)
            return;
#endif
        for (int k = 0; k < crowd_fills[i].n && C.n < MAXQ; k++) {
            const int16_t * a = crowd_fills[i].at[k];
            const float x = a[0] * 0.01f, y = a[1] * 0.01f, z = a[2] * 0.01f;
            const uint32_t h = (uint32_t)(k + 5) * 2654435761u;
            int by = 0, like = (int)((h >> 9) % (uint32_t)own);
            float best = 1e9f;
            for (int j = 0; j < own; j++) {
                const float dx = C.q[j].p[0] - x, dz = C.q[j].p[2] - z, d = dx * dx + dz * dz;
                if (d < best)
                    best = d, by = j;
            }
            Q * q = &C.q[C.n];
            *q = C.q[like];
            // (as tall as those they're with, in their light)
            const float tall = C.q[by].y1 - C.q[by].y0, was = q->y1 - q->y0;
            q->hw *= tall / was;
            q->p[0] = x, q->p[1] = C.q[by].p[1], q->p[2] = z;
            q->y1 = y + tall * (0.8855f - q->uv[1]) * q->iv, q->y0 = q->y1 - tall;
            memcpy(q->top, C.q[by].top, 3), memcpy(q->bot, C.q[by].bot, 3);
            q->phase = (h >> 8 & 1023) / 1024.0f;
            q->rank = (uint8_t)(200 + (h >> 20) % 56);
            C.n++;
        }
        return;
    }
}

void wtcrowd_free(void)
{
    if (C.tex)
        tex_free(C.tex);
    memset(&C, 0, sizeof(C));
}

bool wtcrowd_load(const char * zone)
{
    if (zone && C.ok && !strcmp(zone, C.zone))
        return true;
    wtcrowd_free();
    const char * vd = disc_venue_dir();
    if (!zone || !vd)
        return false;
    snprintf(C.zone, sizeof(C.zone), "%s", zone);
    char path[700], line[300];
    snprintf(path, sizeof(path), "%s%s.crp", vd, zone);
    plat_wait_asset(path);      // the page's venue pack
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    while (fgets(line, sizeof(line), f)) {
        int m, md;
        float per;
        if (line[0] == 'G')
            sscanf(line + 2, "%d %d %d %d %d %d %d", &C.cols, &C.rows, &C.cw, &C.ch, &C.frames, &C.views, &C.moods);
        else if (line[0] == 'M' && sscanf(line + 2, "%d %d %f", &m, &md, &per) == 3 && m >= 0 && m < MAXM && md >= 0 && md < MOODS)
            C.per[m][md] = per > 0.1f ? per : 1;
    }
    fclose(f);
    snprintf(path, sizeof(path), "%s%s.crq", vd, zone);
    plat_wait_asset(path);
    f = fopen(path, "r");
    if (!f)
        return false;
    while (C.n < MAXQ && fgets(line, sizeof(line), f)) {
        Q * q = &C.q[C.n];
        float t[3], b[3];
        int slot;
        if (sscanf(line, "%f %f %f %f %f %f %d %f %f %f %f %f %f %f %f %f %f", &q->p[0], &q->p[1], &q->p[2], &q->hw, &q->y0, &q->y1,
                   &slot, &q->uv[0], &q->uv[1], &q->uv[2], &q->uv[3], &t[0], &t[1], &t[2], &b[0], &b[1], &b[2]) != 17)
            continue;
        // the atlas' slots: three across, two down (crowd1..3 above, 4..6 below)
        int m = (slot / 4) * 3 + slot % 4;
        q->model = (uint8_t)(m < MAXM ? m : 0);
        for (int c = 0; c < 3; c++)
            q->top[c] = (uint8_t)(fminf(1, t[c]) * 255), q->bot[c] = (uint8_t)(fminf(1, b[c]) * 255);
        q->iu = 1 / fmaxf(0.01f, q->uv[2] - q->uv[0]), q->iv = 1 / fmaxf(0.01f, q->uv[3] - q->uv[1]);
        uint32_t h = (uint32_t)(C.n + 13) * 2654435761u;
        q->phase = (h >> 8 & 1023) / 1024.0f;
        q->rank = (uint8_t)(h >> 20);
        // (ours have a tenth of their picture empty under their shoes, and World Tour's quads go a little into the floor: every crowd stood a hand over the ground. wtcrowd_ground has the rest)
        q->y0 -= 0.13f, q->y1 -= 0.13f;
        q->nth = (uint16_t)C.n;
        C.n++;
    }
    fclose(f);
    C.own = C.n;
    fill(zone);
    qsort(C.q, (size_t)C.n, sizeof(Q), by_z);           // (from the stage out: drawn from the lens out, whichever side it's on)
    for (size_t i = 0; i < sizeof(crowd_boxes) / sizeof(crowd_boxes[0]); i++)
        if (!strcmp(zone, crowd_boxes[i].zone) && C.cw == 48 && C.ch == 96 && C.views == 2 && C.moods == 4)
            C.box = crowd_boxes[i].box;
    for (size_t i = 0; i < sizeof(crowd_ways) / sizeof(crowd_ways[0]) && C.box && C.frames == 8; i++)
        if (!strcmp(zone, crowd_ways[i].zone))
            C.way = crowd_way[crowd_ways[i].way];
    snprintf(path, sizeof(path), "%s%s_crowd.png", vd, zone);
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    const int flags = 0;
#else
    const int flags = TEX_MIPMAP;       // (a thousand of them twenty pixels high: their arms came and went)
#endif
    C.tex = C.n && C.cols > 0 && C.frames > 0 ? tex_load(path, flags) : NULL;
    C.ok = C.tex != NULL;
    if (C.ok)
        crowd3d_load();
    plat_log("wtcrowd: %s: %d in the crowd%s", zone, C.n, C.ok ? "" : " (no pictures)");
    return C.ok;
}

// where somebody's feet are: that far down their picture
static inline float feet_of(const Q * q)
{
    return q->y1 - (q->y1 - q->y0) * (0.8855f - q->uv[1]) * q->iv;
}

// The ground they stand on where it isn't flat: their feet on it, if it's no further off than a step (World Tour's own stand over a field's hollows, and knee deep in its humps)
void wtcrowd_ground(const struct Venue3D * v)
{
    if (!C.ok || !v || C.grounded)
        return;
#ifndef __vita__
    if (getenv("GHV_CROWDFILL"))
        return;
#endif
    int n = 0;
    float most = 0;
    for (int i = 0; i < C.n; i++) {
        Q * q = &C.q[i];
        const float y = feet_of(q), f = venue3d_ground(v, q->p[0], q->p[2], y + 0.55f, y - 0.7f), by = f - y;
        if (fabsf(by) < 0.03f || fabsf(by) > 0.55f)
            continue;
        q->y0 += by, q->y1 += by, n++, most = fmaxf(most, fabsf(by));
    }
    C.ones = false;
    plat_log("wtcrowd: %d of them set down on the ground (%.2f at most)", n, most);
}

// Each of them as somebody who stands there: their feet where the picture's were, as tall, turned to the stage (nobody quite the same way)
static void ones_make(const float stage[3], const struct Venue3D * venue)
{
    if (C.ones && !memcmp(C.ones_at, stage, sizeof(C.ones_at)))
        return;
    for (int i = 0; i < C.n; i++) {
        const Q * q = &C.q[i];
        CrowdOne * o = &one_[i];
        const float tall = q->y1 - q->y0, dx = stage[0] - q->p[0], dz = stage[2] - q->p[2];
        const uint32_t h = (uint32_t)(i + 7) * 2654435761u ^ (uint32_t)(int)(q->p[0] * 97) * 40503u ^ (uint32_t)(int)(q->p[2] * 89) * 30011u;
        // (the cell's a camera's picture of them, 2.594 m of it, their feet .8855 of the way down)
        o->p[0] = q->p[0], o->p[1] = feet_of(q), o->p[2] = q->p[2];
        o->size = tall * q->iv / 2.594f;
        o->yaw = atan2f(-dx, -dz) + ((h >> 7 & 255) / 255.0f - 0.5f) * 0.7f;
        o->id = h, o->woman = q->model % 6 >= 4 || (h >> 16) % 5 == 0;
        o->ride = venue ? (uint8_t)venue3d_afloat(venue, o->p) : 0;
        C.riders |= o->ride != 0;
    }
    crowd3d_deal(one_, C.n);
    memcpy(C.ones_at, stage, sizeof(C.ones_at)), C.ones = true, C.surf = false;
}

// Who'd stand before whoever the shot is on: their head or their hands across the line from the lens to that one's chest, no wider than the two of them are. It went to where the lens
// is aimed (the floor, often) and as wide as a door, and a straight alley ran through the floor of people from the lens to the stage: "weird empty crowd spaces" - the user
typedef struct { float x, y, z, ux, uz, up, l; } Sight;

static Sight sight_of(const float eye[3], const float to[3])
{
    const float x = to[0] - eye[0], z = to[2] - eye[2], l = sqrtf(x * x + z * z) + 1e-6f;
    return (Sight){eye[0], eye[1], eye[2], x / l, z / l, (to[1] - eye[1]) / l, l};
}

static inline bool in_the_way(const Sight * s, float x, float feet, float z, float size)
{
    const float dx = x - s->x, dz = z - s->z, along = dx * s->ux + dz * s->uz, off = fabsf(dx * s->uz - dz * s->ux);
    return along > 0 && along < s->l - 0.4f && off < 0.34f * size + 0.30f * along / s->l && s->y + s->up * along < feet + 1.95f * size;
}

// ---- somebody carried over their heads. Where there's a way for it: a line through the thick of them towards the stage, a dozen hands under it all along
static CrowdOne surfer;
static struct { int n; float a[6][3], b[6][3]; } ways;

static void ways_find(const float stage[3], float half)
{
    ways.n = 0;
    for (int t = 0; t < 90 && ways.n < 6 && C.n > 60; t++) {
        const uint32_t h = (uint32_t)(t + 11) * 2654435761u;
        const CrowdOne * s = &one_[(h >> 7) % (uint32_t)C.n];
        // (the front row's where it is before them: some floors go round the stage)
        float front = 1e9f;
        for (int i = 0; i < C.n; i++)
            if (fabsf(one_[i].p[0] - (stage[0] + (s->p[0] - stage[0]) * 0.7f)) < 1.3f && one_[i].p[2] > stage[2] + 1 && fabsf(one_[i].p[1] - s->p[1]) < 0.5f)
                front = fminf(front, one_[i].p[2] - stage[2]);
        const float back = s->p[2] - stage[2] - front;
        if (s->ride || back < 4.5f || back > 8.5f || fabsf(s->p[0] - stage[0]) > half + 4)
            continue;
        const float end[2] = {stage[0] + (s->p[0] - stage[0]) * 0.55f, stage[2] + front + 0.9f};
        float y0 = 0, y1 = 0;
        bool good = true;
        for (int k = 0; k <= 8 && good; k++) {
            const float u = k / 8.0f, x = s->p[0] + (end[0] - s->p[0]) * u, z = s->p[2] + (end[1] - s->p[2]) * u;
            float y = 0;
            int n = 0;
            for (int i = 0; i < C.n; i++) {
                const float dx = one_[i].p[0] - x, dz = one_[i].p[2] - z;
                if (!one_[i].ride && dx * dx + dz * dz < 1.3f)
                    y += one_[i].p[1], n++;
            }
            good = n >= 2;
            if (k == 0 && n)
                y0 = y / n;
            if (good)
                y1 = y / n, good = fabsf(y1 - y0) < 0.5f;
        }
        for (int k = 0; k < ways.n && good; k++)
            good = fabsf(ways.a[k][0] - s->p[0]) > 1.2f;
        if (!good)
            continue;
        ways.a[ways.n][0] = s->p[0], ways.a[ways.n][1] = y0, ways.a[ways.n][2] = s->p[2];
        ways.b[ways.n][0] = end[0], ways.b[ways.n][1] = y1, ways.b[ways.n][2] = end[1];
        ways.n++;
    }
    plat_log("wtcrowd: %d ways over their heads", ways.n);
}

// ---- a pit. In a loud chorus of a fast song, with the floor won over, those about one place step back into a ring, and those in the middle of it go: round and round it at a run, or at each other. (There was
// one that slid a ring of people round like a carousel, each of them clapping on the spot.)
// Worked out as it goes, a small world of its own: everybody has a place, a speed and a weight, they go round each other, and into each other.
enum { PIT_RUN = 24 };                          // so many go in; the rest of who's there are its edge
#define PIT_R 2.75f                             // how far out they go in it
typedef struct {
    int who, at;                                // which of the floor's; whom they're after (-1: nobody)
    bool in;
    float x, z, vx, vz, yaw, phase, lane, r;
    float home[3], place[3];                    // where they stand in any case, and by the ring: x, z, which way
    float shove, fall, mosh, own, next;
    bool landed;                                // (that shove's been felt)
} Pitter;
static struct {
    int n, kind, turn;
    Pitter p[CROWD_PIT];
    float c[3], open, t, kind_for;
    double beat;
    bool on, live;
    uint32_t dice;
} pit;

static float pit_dice(void)
{
    pit.dice ^= pit.dice << 13, pit.dice ^= pit.dice >> 17, pit.dice ^= pit.dice << 5;
    return (pit.dice >> 8) / 16777216.0f;
}
static float pit_turn(float from, float to)     // (the short way round)
{
    const float d = to - from;
    return d - 6.2831853f * floorf(d / 6.2831853f + 0.5f);
}

static void pit_find(const float stage[3], float half)
{
    memset(&pit, 0, sizeof(pit));
    int best = 15;
    bool found = false;
    for (int t = 0; t < 160 && C.n > 90; t++) {
        const CrowdOne * s = &one_[((uint32_t)(t + 5) * 2654435761u >> 7) % (uint32_t)C.n];
        float front = 1e9f;
        int n = 0;
        for (int i = 0; i < C.n; i++) {
            const float dx = one_[i].p[0] - s->p[0], dz = one_[i].p[2] - s->p[2];
            if (fabsf(one_[i].p[1] - s->p[1]) > 0.3f || one_[i].ride)
                continue;
            n += dx * dx + dz * dz < PIT_R * PIT_R;
            if (fabsf(dx) < 1.5f && one_[i].p[2] > stage[2] + 1)
                front = fminf(front, one_[i].p[2]);
        }
        // (where the stage sees it: behind the first few rows, and not off to one side)
        if (s->ride || s->p[2] - front < 3.6f || s->p[2] - front > 9 || fabsf(s->p[0] - stage[0]) > half + 2 || n <= best)
            continue;
        best = n, memcpy(pit.c, s->p, sizeof(pit.c)), found = true;
    }
    if (!found)
        return;
    // whoever's there, the nearest to its middle first
    float far_[CROWD_PIT];
    for (int i = 0; i < C.n; i++) {
        const float dx = one_[i].p[0] - pit.c[0], dz = one_[i].p[2] - pit.c[2], d = sqrtf(dx * dx + dz * dz);
        if (one_[i].ride || fabsf(one_[i].p[1] - pit.c[1]) > 0.3f || d > PIT_R + 1.25f || (pit.n == CROWD_PIT && d >= far_[pit.n - 1]))
            continue;
        int k = pit.n < CROWD_PIT ? pit.n++ : pit.n - 1;
        for (; k > 0 && far_[k - 1] > d; k--)
            far_[k] = far_[k - 1], pit.p[k] = pit.p[k - 1];
        far_[k] = d, pit.p[k].who = i;
    }
    pit.dice = 0x9e3779b9u ^ (uint32_t)(pit.c[0] * 977) ^ (uint32_t)C.n * 7919u;
    const int go = pit.n * 2 / 5 < PIT_RUN ? pit.n * 2 / 5 : PIT_RUN;
    int edge = 0, row[CROWD_PIT];
    for (int i = 0; i < pit.n; i++) {
        Pitter * p = &pit.p[i];
        const CrowdOne * o = &one_[p->who];
        p->in = i < go, p->at = -1, p->own = 1, p->r = pit_dice(), p->phase = pit_dice(), p->lane = 1.15f + 1.35f * sqrtf(pit_dice());
        p->x = p->home[0] = p->place[0] = o->p[0], p->z = p->home[1] = p->place[1] = o->p[2], p->yaw = p->home[2] = p->place[2] = o->yaw;
        if (!p->in)
            row[edge++] = i;
    }
    // the ring: each as near as can be to the way they were from its middle, in two rows, with room to stand
    float a[CROWD_PIT];
    for (int i = 0; i < edge; i++)
        a[i] = atan2f(pit.p[row[i]].home[0] - pit.c[0], pit.p[row[i]].home[1] - pit.c[2]);
    for (int i = 1; i < edge; i++)
        for (int k = i; k > 0 && a[k - 1] > a[k]; k--) {
            const float t = a[k];
            const int w = row[k];
            a[k] = a[k - 1], a[k - 1] = t, row[k] = row[k - 1], row[k - 1] = w;
        }
    for (int turns = 0; turns < 60 && edge > 4; turns++)
        for (int i = 0; i < edge; i++) {
            const int k = (i + 2) % edge;               // (the next in the same row)
            float d = a[k] - a[i];
            d += k < i ? 6.2831853f : 0;
            const float want = fminf(0.62f / (PIT_R + 0.5f), 6.2831853f * 2 / edge);
            if (d < want)
                a[i] -= (want - d) * 0.25f, a[k] += (want - d) * 0.25f;
        }
    for (int i = 0; i < edge; i++) {
        Pitter * p = &pit.p[row[i]];
        const float r = PIT_R + (i & 1 ? 1.15f : 0.52f) + 0.12f * (p->r - 0.5f);
        p->place[0] = pit.c[0] + r * sinf(a[i]), p->place[1] = pit.c[2] + r * cosf(a[i]), p->place[2] = atan2f(sinf(a[i]), cosf(a[i])) + 0.5f * (p->r - 0.5f);        // (looking in)
    }
    plat_log("wtcrowd: a pit of %d at %.1f %.1f %.1f, %d about it", go, pit.c[0], pit.c[1], pit.c[2], edge);
}

static void pit_hit(Pitter * p, float dx, float dz, float how)     // (somebody runs into them from there)
{
    p->vx += dx * how, p->vz += dz * how, p->fall = fmaxf(p->fall, fminf(1, how * 0.42f)), p->at = -1, p->next = 0.5f + 0.5f * pit_dice();
}

static void pit_step(float dt, float go)
{
    const bool going = pit.on && pit.open > 0.45f;
    for (int i = 0; i < pit.n; i++) {
        Pitter * p = &pit.p[i];
        float wx = 0, wz = 0, quick = 7, look_ = p->yaw;
        const float dx = p->x - pit.c[0], dz = p->z - pit.c[2], r = fmaxf(0.05f, sqrtf(dx * dx + dz * dz)), ux = dx / r, uz = dz / r;
        float bounce = 0;
        bool there = false;
        if (p->in && going && pit.kind == 0) {
            // round it, all one way: each at their own speed, in and out of their own lane
            const float v = (2.35f + 1.0f * p->r + 0.40f * sinf(pit.t * 0.9f + p->r * 20)) * go, lane = p->lane + 0.28f * sinf(pit.t * 0.7f + p->r * 9), out = fmaxf(-1.5f, fminf(1.5f, (lane - r) * 2.4f));
            wx = uz * v + ux * out, wz = -ux * v + uz * out;
        } else if (p->in && going) {
            // at each other: bouncing about the middle, and every so often one goes for another
            p->next -= dt;
            if (p->at >= 0 && (p->next <= 0 || pit.p[p->at].fall > 0.5f))
                p->at = -1, p->next = 0.4f + 1.0f * pit_dice();
            else if (p->at < 0 && p->next <= 0 && p->fall < 0.1f) {
                int pick = -1;
                float near_ = 2.4f;
                for (int k = 0; k < pit.n; k++) {
                    const float d = k == i || !pit.p[k].in || pit.p[k].fall > 0.3f ? 1e9f : hypotf(pit.p[k].x - p->x, pit.p[k].z - p->z) * (0.5f + pit_dice());
                    if (d < near_)
                        near_ = d, pick = k;
                }
                p->at = pick, p->next = 1.1f;
            }
            if (p->at >= 0) {
                const Pitter * q = &pit.p[p->at];
                const float ex = q->x - p->x, ez = q->z - p->z, el = fmaxf(0.05f, hypotf(ex, ez)), v = (p->shove > 0.35f ? 0.3f : 3.0f) * go;
                wx = ex / el * v, wz = ez / el * v, quick = 9, look_ = atan2f(-ex, -ez);
            } else {
                // (back towards where the others are, a little to and fro)
                const float w = pit.t * (0.5f + 0.6f * p->r) + p->r * 30, in_ = fmaxf(0, r - 1.5f) * 1.6f;
                wx = 0.55f * sinf(w) - ux * in_, wz = 0.55f * cosf(w * 1.3f) - uz * in_, bounce = 1, look_ = atan2f(dx, dz) + 0.9f * sinf(w);
            }
        } else {
            const float * to = !pit.on ? p->home : p->in ? NULL : p->place;
            const float ex = to ? to[0] - p->x : 0, ez = to ? to[1] - p->z : 0, el = hypotf(ex, ez), v = fminf(p->in ? 1.9f : 1.45f, el * 2.6f);
            if (el > 0.03f)
                wx = ex / el * v, wz = ez / el * v;
            there = to && el < 0.10f, look_ = to ? el > 0.45f ? atan2f(-ex, -ez) : to[2] : p->yaw;
            bounce = p->in && pit.on ? pit.open * 2 : 0;       // (those in the middle, waiting for it)
        }
        quick = p->fall > 0.25f ? 1.6f : quick;
        const float k = fminf(1, quick * dt);
        p->vx += (wx - p->vx) * k, p->vz += (wz - p->vz) * k, p->x += p->vx * dt, p->z += p->vz * dt;
        const float v = hypotf(p->vx, p->vz), ahead = p->vx * -sinf(p->yaw) + p->vz * -cosf(p->yaw);
        // which way they look: where they're going, unless they've just been thrown there
        if (p->in && going && pit.kind == 0 && v > 0.5f)
            look_ = atan2f(-p->vx, -p->vz);
        if (p->fall < 0.3f) {
            const float d = pit_turn(p->yaw, look_), most = (p->in ? 9.0f : 4.5f) * dt;
            p->yaw += fmaxf(-most, fminf(most, d * fminf(1, 10 * dt)));
        }
        p->phase += (ahead < -0.2f ? -1 : 1) * v * dt / PIT_STRIDE(v), p->phase -= floorf(p->phase);
        bounce *= 1 - fminf(1, fmaxf(0, (v - 0.9f) / 0.9f));
        p->mosh += (fminf(1, bounce) - p->mosh) * fminf(1, 5 * dt);
        p->shove = p->shove > 0 ? p->shove + dt / 0.62f : 0, p->fall = fmaxf(0, p->fall - dt / 0.80f);
        if (p->shove >= 1)
            p->shove = 0;
        const float own = there && v < 0.25f && p->shove == 0 && p->fall < 0.05f ? 1 : 0;
        p->own += (own - p->own) * fminf(1, (own > 0 ? 4 : 7) * dt), p->own = own > 0 && p->own > 0.995f ? 1 : p->own;
    }
    // into each other
    for (int i = 0; i < pit.n && pit.on; i++) {
        Pitter * p = &pit.p[i];
        if (!p->in || !going)
            continue;
        for (int k = 0; k < pit.n; k++) {
            Pitter * q = &pit.p[k];
            if (k == i || (q->in && k < i && p->at != k && q->at != i))
                continue;
            const float ex = q->x - p->x, ez = q->z - p->z, d = fmaxf(0.02f, hypotf(ex, ez)), nx = ex / d, nz = ez / d;
            if (d > 0.95f)
                continue;
            if (p->at == k && p->shove == 0 && d < 0.90f)
                p->shove = 0.01f, p->landed = false;
            if (p->at == k && p->shove > 0.30f && !p->landed)
                p->landed = true, pit_hit(q, nx, nz, 1.9f + 0.9f * p->r), p->vx *= 0.3f, p->vz *= 0.3f, p->at = -1, p->next = 0.5f + 0.9f * pit_dice();
            if (d < 0.50f) {
                // (two bodies can't be in one place: apart, and each takes some of what the other had)
                const float over = 0.50f - d, mine = q->in ? 0.5f : 1, hit = (p->vx - q->vx) * nx + (p->vz - q->vz) * nz;
                p->x -= nx * over * mine, p->z -= nz * over * mine, q->x += nx * over * (1 - mine), q->z += nz * over * (1 - mine);
                if (hit > 0) {
                    p->vx -= nx * hit * 0.75f * mine, p->vz -= nz * hit * 0.75f * mine, q->vx += nx * hit * 0.75f * (1 - mine), q->vz += nz * hit * 0.75f * (1 - mine);
                    if (hit > 1.5f && q->in)
                        p->fall = fmaxf(p->fall, 0.35f), q->fall = fmaxf(q->fall, 0.5f);
                }
            }
            // (the edge shoves back whoever comes at it)
            if (!q->in && d < 0.85f && q->shove == 0 && (p->vx * nx + p->vz * nz > 0.6f || pit_dice() < 0.02f))
                q->shove = 0.01f, p->vx -= nx * 1.3f, p->vz -= nz * 1.3f, p->fall = fmaxf(p->fall, 0.30f);
        }
        const float dx = p->x - pit.c[0], dz = p->z - pit.c[2], r = hypotf(dx, dz);
        if (r > PIT_R)
            p->x = pit.c[0] + dx / r * PIT_R, p->z = pit.c[2] + dz / r * PIT_R, p->vx -= dx / r * 1.2f, p->vz -= dz / r * 1.2f;
    }
}

static void pit_now(CrowdLook * look)
{
    static int always = -1;
    if (always < 0)
#ifndef __vita__
        always = getenv("GHV_PIT") ? atoi(getenv("GHV_PIT")) : 4;               // tests: all the time (1; 2 only round it, 3 only at each other), none (0)
#else
        always = 0;
#endif
    look->pits = 0;
    if (!pit.n || !always)
        return;
    const double gone = look->beat - pit.beat;
    pit.beat = look->beat;
    const bool on = (always > 0 && always < 4) || (look->mood >= 2 && look->big && !look->slow && look->beat > 16);
    if (on && !pit.live)
        pit.live = true, pit.open = 0, pit.kind = always == 2 ? 0 : always == 3 ? 1 : pit.turn++ & 1, pit.kind_for = 0;
    if (gone < 0 || gone > 8) {
        // (somewhere else in the song: everybody where they belong)
        for (int i = 0; i < pit.n; i++) {
            Pitter * p = &pit.p[i];
            p->x = p->home[0], p->z = p->home[1], p->yaw = p->home[2], p->vx = p->vz = p->shove = p->fall = p->mosh = 0, p->own = 1, p->at = -1;
        }
        pit.open = 0;
    }
    pit.on = on;
    if (!pit.live)
        return;
    float dt = gone > 0 && gone < 8 ? (float)gone * look->beat_len : 0;
    dt = fminf(dt, 0.25f);
    pit.t += dt, pit.kind_for += dt;
    pit.open = fmaxf(0, fminf(1, pit.open + (on ? dt / 2.2f : -dt / 1.0f)));
    if (on && always == 4 && pit.kind_for > 15)
        pit.kind ^= 1, pit.kind_for = 0;                // (one into the other, if it goes on)
    for (float left = dt; left > 1e-5f; left -= 1 / 60.0f)
        pit_step(fminf(left, 1 / 60.0f), 0.75f + 0.25f * look->go);
    bool home = !on;
    for (int i = 0; i < pit.n; i++) {
        const Pitter * p = &pit.p[i];
        CrowdOne * o = &one_[p->who];
        home = home && p->own >= 1 && hypotf(p->x - p->home[0], p->z - p->home[1]) < 0.12f;
        const float now[4] = {p->x, o->p[1], p->z, p->yaw}, v = hypotf(p->vx, p->vz);
        memcpy(o->guest, now, sizeof(now));
        o->pit = (uint8_t)(i + 1);
        // (leaning into it: to the right, they all go round that way)
        const float lean = p->in && pit.on && pit.kind == 0 ? fminf(0.24f, v * v / (9.8f * fmaxf(0.8f, hypotf(p->x - pit.c[0], p->z - pit.c[2])))) : 0;
        look->pit[i] = (CrowdPit){.speed = v, .phase = p->phase, .tip = lean, .mosh = p->mosh, .shove = p->shove, .fall = p->fall, .own = p->own, .r = p->r, .as = o->pose, .woman = o->woman};
    }
    look->pits = pit.n;
    if (home && pit.open <= 0) {
        for (int i = 0; i < pit.n; i++)
            one_[pit.p[i].who].pit = 0, crowd3d_meet(&one_[pit.p[i].who]);              // (each as they stood)
        pit.live = false, look->pits = 0;
    }
}

// whether somebody's up there at this beat, and where. Every 56 beats, if the night's going well when it comes round; 30 of them from one end to the other
static bool surf_now(CrowdLook * look)
{
    enum { EVERY = 56, LONG = 30 };
    static int asked = -1, going = -1;
    static const float * ways_of;
    if (ways_of != &one_[0].p[0] || !C.surf) {
        ways_find(look->stage, look->half);
        pit_find(look->stage, look->half);
        ways_of = &one_[0].p[0], C.surf = true, asked = going = -1;
    }
    look->surfer = NULL, look->surf = 0;
    const double at = look->beat - 20;
    if (!ways.n || at < 0)
        return false;
    const int turn = (int)(at / EVERY);
    const float u = (float)(at - (double)turn * EVERY) / LONG;
    static int always = -1;
#ifndef __vita__
    if (always < 0)
        always = getenv("GHV_SURF") ? atoi(getenv("GHV_SURF")) : 2;             // tests: one every time (1), nobody (0)
#else
    always = 0;
#endif
    if (turn != asked && u < 1) {
        asked = turn;
        if (u < 0.1f && (always == 1 || (always == 2 && look->mood >= 2 && !look->slow))) {
            going = turn;
            memset(&surfer, 0, sizeof(surfer));
            surfer.id = (uint32_t)(turn + 3) * 40503u + (uint32_t)(ways.a[0][0] * 100), surfer.woman = surfer.id >> 9 & 1, surfer.size = 0.98f;
            crowd3d_surf(&surfer);
        }
    }
    if (turn != going || u >= 1)
        return false;
    const int w = turn % ways.n;
    const float * a = ways.a[w], * b = ways.b[w], up = fminf(1, fminf(u / 0.12f, (1 - u) / 0.10f)), lie = up * up * (3 - 2 * up), t = u < 0.10f ? 0 : fminf(1, (u - 0.10f) / 0.82f);
    const float bob = 0.05f * sinf((float)fmod(look->beat, 64) * 3.14159f);
    // (passed on by arm's lengths: on, and a wait, and on)
    const float go = t + 0.018f * sinf(t * 44), sway = 0.22f * sinf(t * 9 + (float)w);
    surfer.p[0] = a[0] + (b[0] - a[0]) * go + sway, surfer.p[2] = a[2] + (b[2] - a[2]) * go;
    surfer.p[1] = a[1] + (b[1] - a[1]) * go + lie * (2.02f + bob);
    surfer.yaw = atan2f(-(look->stage[0] - surfer.p[0]), -(look->stage[2] - surfer.p[2])) + 0.35f * sinf(t * 7 + 1) * lie;
    float now[4] = {surfer.p[0], surfer.p[1], surfer.p[2], surfer.yaw};
    memcpy(surfer.guest, now, sizeof(now));
    look->surfer = &surfer, look->surf = lie;
    return true;
}

bool wtcrowd_surfer(float p[3])
{
    const bool up = surfer.size > 0;            // (nobody up there: the pit)
    memcpy(p, up ? surfer.p : pit.c, sizeof(surfer.p));
    return up || pit.n;
}

// The show's shafts that come down among them, the brightest first: those light whoever's in them (they went over a floor of people and through it, and nobody in them was any brighter)
static void shafts_find(CrowdLook * look)
{
    static float lo[3], hi[3];
    static const void * of;
    static int n_of;
    if (of != look->venue || n_of != C.n) {
        of = look->venue, n_of = C.n;
        for (int c = 0; c < 3; c++)
            lo[c] = 1e9f, hi[c] = -1e9f;
        for (int i = 0; i < C.n; i++)
            for (int c = 0; c < 3; c++)
                lo[c] = fminf(lo[c], one_[i].p[c]), hi[c] = fmaxf(hi[c], one_[i].p[c] + (c == 1 ? 1.8f : 0));
    }
    const LsBeam * b;
    const int nb = ls_ready() && C.n ? ls_beams(&b) : 0;
    float best[CROWD_BEAMS];
    look->beams = 0;
    for (int i = 0; i < nb; i++) {
        const float lum = 0.35f * b[i].col[0] + 0.5f * b[i].col[1] + 0.15f * b[i].col[2];
        if (lum < 0.02f || b[i].range < 1)
            continue;
        // (how much of its way is among them: it comes in over their heads and goes on to the floor)
        int in = 0;
        for (int k = 1; k <= 16; k++) {
            bool on = true;
            const float d = b[i].range * 1.5f * k / 16, r = b[i].r0 + (b[i].r1 - b[i].r0) * d / b[i].range;
            for (int c = 0; c < 3; c++) {
                const float at = b[i].pos[c] + b[i].dir[c] * d;
                on = on && at > lo[c] - r * 0.5f && at < hi[c] + (c == 1 ? 0 : r * 0.5f);
            }
            in += on;
        }
        if (!in)
            continue;
        const float worth = lum * fminf(1, in / 3.0f);
        int at = CROWD_BEAMS - 1;
        if (look->beams < CROWD_BEAMS)
            at = look->beams++;
        else if (worth <= best[at])
            continue;
        for (; at > 0 && best[at - 1] < worth; at--)
            best[at] = best[at - 1], look->beam[at] = look->beam[at - 1];
        best[at] = worth;
        for (int c = 0; c < 3; c++)
            look->beam[at].at[c] = b[i].pos[c], look->beam[at].way[c] = b[i].dir[c], look->beam[at].col[c] = b[i].col[c] * b[i].col[c] * 2.2f;
        look->beam[at].wide[0] = fmaxf(b[i].r0, 0.15f), look->beam[at].wide[1] = fmaxf((b[i].r1 - b[i].r0) / b[i].range, 0.02f), look->beam[at].wide[2] = 0;
    }
#ifndef __vita__
    static int say = -1, n_say;
    if (say < 0)
        say = getenv("GHV_SHAFTLOG") != NULL;
    if (say && ++n_say % 30 == 0) {
        fprintf(stderr, "shafts %d of %d; key %.2f %.2f %.2f all %.2f %.2f %.2f", look->beams, nb, look->key[0], look->key[1], look->key[2], look->all[0], look->all[1], look->all[2]);
        for (int i = 0; i < look->beams; i++)
            fprintf(stderr, " | %.2f %.2f %.2f", look->beam[i].col[0], look->beam[i].col[1], look->beam[i].col[2]);
        fprintf(stderr, "\n");
    }
#endif
}

static void ones_draw(const Band3DDraw * cam, const CrowdLook * look, const float right[3], const float up[3], const float back[3], const float eye[3], float k, int most)
{
    static const CrowdOne * see[MAXQ];
    static float tall[MAXQ];
    float mv[16];
    int n = 0;
    ones_make(look->stage, look->venue);
    // (whoever's on a boat goes up and down with it: it rocked under them, and they stood where they were, in the air by turns and in the deck)
    for (int i = 0; C.riders && look->venue && i < C.n; i++)
        if (one_[i].ride) {
            float now[3];
            venue3d_aboard(look->venue, one_[i].ride, one_[i].p, now);
            memcpy(one_[i].guest, now, sizeof(now));
        }
    const Sight way = sight_of(eye, look->guard);
    const float mx = SCREEN_W + gfx_over_x(), my = SCREEN_H + gfx_over_y(), lx = -gfx_over_x(), ly = -gfx_over_y();
    const int step = back[2] > 0 ? -1 : 1;
#ifndef __vita__
    static int why = -1;                // tests: GHV_CROWDWHY=seconds, once that far into the pictures: everybody in view, and which rule left them out
    if (why < 0)
        why = getenv("GHV_CROWDWHY") != NULL;
    static int why_f;
    const bool say_why = why > 0 && ++why_f % 40 == 0;
    if (say_why)
        fprintf(stderr, "why eye %.2f %.2f %.2f to %.2f %.2f %.2f screen %.0f %.0f %.0f %.0f k %.0f\n", eye[0], eye[1], eye[2], look->guard[0] - eye[0], look->guard[1] - eye[1], look->guard[2] - eye[2], lx, ly, mx, my, k);
#define WHY(r) do { if (say_why) fprintf(stderr, "why %d at %.2f %.2f %.2f on screen %.0f %.0f px %.0f far %.1f\n", r, o->p[0], o->p[1], o->p[2], X, Y, px * o->size, far); } while (0)
#else
#define WHY(r) (void)0
#endif
    for (int i = step > 0 ? 0 : C.n - 1; i >= 0 && i < C.n && n < most; i += step) {
        const CrowdOne * o = &one_[i];
        const float * p_ = o->pit ? (const float *)o->guest : o->p;             // (in a pit they're where they've run to)
        const float dx = p_[0] - eye[0], dz = p_[2] - eye[2], dy = p_[1] + o->size - eye[1], far = -(dx * back[0] + dy * back[1] + dz * back[2]);
        if (far < 1.5f)
            continue;
        const float px = k / far, X = cam->cx + (dx * right[0] + dy * right[1] + dz * right[2]) * px, Y = cam->cy - (dx * up[0] + dy * up[1] + dz * up[2]) * px, r = 1.45f * o->size * px;
        if (X + r < lx || X - r > mx || Y + r < ly || Y - r > my)
            continue;
        // (whoever's bigger than the picture stands to one side of it: an arm of theirs went across the whole of it)
        if (px * o->size > 330 && fabsf(X - (lx + mx) / 2) < (mx - lx) * (px * o->size > 620 ? 0.36f : 0.25f)) {
            WHY(1);
            continue;
        }
        if (in_the_way(&way, p_[0], p_[1], p_[2], o->size)) {
            WHY(2);
            continue;
        }
        WHY(0);
        see[n] = o, tall[n++] = 1.8f * o->size * px;
    }
    CrowdLook with = *look;
    const bool aloft = surf_now(&with);
    shafts_find(&with);
    pit_now(&with);
    if (aloft && n < MAXQ) {
        const float dx = surfer.p[0] - eye[0], dz = surfer.p[2] - eye[2], dy = surfer.p[1] - eye[1], far = -(dx * back[0] + dy * back[1] + dz * back[2]);
        // (nobody lies across the lens, or across whoever the shot's on)
        if (far > 2.6f && !in_the_way(&way, surfer.p[0], surfer.p[1] - 1.55f * with.surf, surfer.p[2], 1.3f))
            see[n] = &surfer, tall[n++] = 1.8f * k / far;
    }
    band3d_cam_matrix(cam, mv);
    crowd3d_draw(mv, eye, see, tall, n, &with);
}

bool wtcrowd_ready(void)
{
    return C.ok;
}

// World Tour's audience is a floor of people. Its files have up to a thousand of them a venue (840 in the castle), and 128 were drawn, the first in the file
// the lens could see: the rest of every hall stood empty (the user: "crowd andn screen take a look at real world tour gameplay"). All of them now, or a
// device's share of them spread over the whole floor, in one draw, no more of each than the box they're in.
// Their light is World Tour's too: a dim one all round, and a strong one from the stage, onto the fronts they turn to it. So from the stage they're faces
// and hands, and from among them the dark shapes between the lens and the light
void wtcrowd_draw(const Band3DDraw * cam, double beat, double beat_len, int mood, const float all[3], const float from_stage[3], const float stage[3], float bounce, int most,
                  int view_n, const CrowdLook * look)
{
    if (!C.ok)
        return;
    // Their clips go round in the song's beats, a whole number of them each, so arms go up and come down with it. (Each ran at its own second or two from
    // its own start: a floor of people none of whom heard the music.) Won over, they start on the beat, give or take a tenth; else anywhere in it
    float per_beat[2][MAXM];            // (their mood's, and the one before)
    float right[3], up[3], back[3], eye[3];
    band3d_cam_axes(cam, right, up, back);
    const float rl = sqrtf(right[0] * right[0] + right[2] * right[2]) + 1e-6f, rx = right[0] / rl, rz = right[2] / rl;
    const float D = cam->cam_dist > 0.5f ? cam->cam_dist : 0.5f, k = cam->ppm * D;
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] + back[c] * D;
    if (look && crowd3d_ready()) {
        ones_draw(cam, look, right, up, back, eye, k, most);
        return;
    }
    static float P[MAXQ * 4][3], UV[MAXQ * 4][2];
    static uint32_t CO[MAXQ * 4];
    // whoever's between the lens and the stage has its light round their edges: the same shape again a line behind them, a little up, in the show's colour (a front
    // row was one flat black cut-out)
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    enum { RIMS = 1 };
    const bool rims = false;
#else
    enum { RIMS = 320 };
    const bool rims = true;
#endif
    static float RP[RIMS * 4][3], RUV[RIMS * 4][2];
    static uint32_t RC[RIMS * 4];
    int nr = 0;
    float rim[3], rl_ = fmaxf(0.05f, fmaxf(from_stage[0], fmaxf(from_stage[1], from_stage[2])));
    for (int c = 0; c < 3; c++)                         // (its hue, and a trace of its strength: in World Tour's own recordings they're shapes with no line round them)
        rim[c] = fminf(0.34f, 0.03f + 0.42f * rl_) * (0.12f + 0.88f * from_stage[c] / rl_);
    most = most > MAXQ ? MAXQ : most;
    mood = mood < 0 ? 0 : mood >= C.moods ? C.moods - 1 : mood;
    // a change of heart goes round them in a couple of beats, each in their own moment (a thousand people changed what they were doing in one frame)
    if (mood != C.mood && beat >= 0) {
        C.mood_was = C.had_mood ? C.mood : mood, C.mood = mood, C.mood_at = beat, C.had_mood = true;
    }
    const float gone = beat < C.mood_at ? 99 : (float)fmin(beat - C.mood_at, 99);
    for (int m = 0; m < 2 * MAXM; m++) {
        const float has = C.per[m % MAXM][m < MAXM ? mood : C.mood_was], per = has > 0 ? has : 1;
        per_beat[m / MAXM][m % MAXM] = 1 / fmaxf(1, floorf(per / (float)fmax(beat_len, 0.2) + 0.5f));
    }
    // (and lean with it from side to side, over two beats, each a little after the last)
    const float lean = 0.012f + 0.05f * bounce;
    double two = beat * 0.25;
    two -= (double)(int)two;
    const float ls = sinf((float)two * 6.2831853f), lc = cosf((float)two * 6.2831853f);
    const float aw = 1.0f / (float)(C.cols * C.cw), iw = 1.0f / (float)C.cw, ih = 1.0f / (float)C.ch;
    float ah = 64;
    while (ah < C.rows * C.ch)
        ah *= 2;
    ah = 1 / ah;
    // the light on them by which side of them is seen and how big they are in the picture (eight sizes: the nearest go dark. They're pictures a hundred
    // pixels high, and lit, at the lens, they were shop dummies), of 256
    int lit[2][8][3];
    for (int s = 0; s < 8; s++)
        for (int c = 0; c < 3; c++) {
            const float near = s / 7.0f;
            lit[0][s][c] = (int)(256 * fminf(1.6f, (all[c] + 0.85f * from_stage[c]) * (1 - 0.6f * near)));
            lit[1][s][c] = (int)(256 * fminf(1.6f, (0.62f * all[c] + 0.75f * from_stage[c]) * (1 - 0.60f * near)));
        }
    const float aim[3] = {-cam->pos[0], -cam->pos[1], -cam->pos[2]};
    const Sight way = sight_of(eye, look ? look->guard : aim);
    const float mx = SCREEN_W + gfx_over_x() + 20, my = SCREEN_H + gfx_over_y() + 20, lx = -gfx_over_x() - 20, ly = -gfx_over_y() - 20;
    __typeof__(C.shot[0]) * shot = &C.shot[view_n & 1];
    // (a shot's own share of them, kept while it lasts: worked out anew as it moved, people came and went)
    const float mv = fabsf(eye[0] - shot->eye[0]) + fabsf(eye[1] - shot->eye[1]) + fabsf(eye[2] - shot->eye[2]),
                tn = back[0] * shot->back[0] + back[1] * shot->back[1] + back[2] * shot->back[2];
    const bool cut = !shot->keep || mv > 1.2f || tn < 0.97f;
    memcpy(shot->eye, eye, sizeof(eye)), memcpy(shot->back, back, sizeof(back));
    const int step = back[2] > 0 ? -1 : 1;              // (looking at the stage: the last row's the nearest)
    // (the big ones from the front of the arrays, the small ones from the back: a draw each, their edges are made another way)
    int n = 0, big = 0;
#ifndef __vita__
    if (!view_n && getenv("GHV_CROWDWHY"))
        fprintf(stderr, "why eye %.2f %.2f %.2f to %.2f %.2f %.2f screen %.0f %.0f %.0f %.0f k %.0f\n", eye[0], eye[1], eye[2], way.ux * way.l, way.up * way.l, way.uz * way.l, lx, ly, mx, my, k);
#endif
    for (int pass = cut ? 0 : 1; pass < 2; pass++) {
        const int keep = pass ? shot->keep : 256;
        int seen = 0;
        for (int i = step > 0 ? 0 : C.n - 1; i >= 0 && i < C.n; i += step) {
            const Q * q = &C.q[i];
            if (q->rank >= keep)
                continue;
            const float dx = q->p[0] - eye[0], dz = q->p[2] - eye[2], tall = q->y1 - q->y0, dy = q->y0 + tall * 0.5f - eye[1];
            const float far = -(dx * back[0] + dy * back[1] + dz * back[2]);
            if (far < 1.3f)
                continue;               // (behind the lens, or at it: one filled the picture)
            const float px = k / far, X = cam->cx + (dx * right[0] + dy * right[1] + dz * right[2]) * px, Y = cam->cy - (dx * up[0] + dy * up[1] + dz * up[2]) * px;
            const float half = tall * 0.5f * px;
            if (X + half < lx || X - half > mx || Y + half < ly || Y - half > my)
                continue;
            if (in_the_way(&way, q->p[0], feet_of(q), q->p[2], tall * q->iv / 2.594f)) {
#ifndef __vita__
                if (pass && !view_n && getenv("GHV_CROWDWHY"))
                    fprintf(stderr, "why 2 at %.2f %.2f %.2f on screen %.0f %.0f px %.0f far %.1f\n", q->p[0], q->y0, q->p[2], X, Y, 2 * half, far);
#endif
                continue;
            }
#ifndef __vita__
            if (pass && !view_n && getenv("GHV_CROWDWHY"))
                fprintf(stderr, "why 0 at %.2f %.2f %.2f on screen %.0f %.0f px %.0f far %.1f\n", q->p[0], q->y0, q->p[2], X, Y, 2 * half, far);
#endif
            seen++;
            if (!pass)
                continue;
            if (n >= most)
                break;
            // seen from the front (they face the stage) or from behind
            const int view = C.views > 1 && dx * (stage[0] - q->p[0]) + dz * (stage[2] - q->p[2]) > 0 ? 1 : 0;
            // its clip's bounce, each member its own way into it
            const bool yet = gone < 0.2f + 1.8f * q->phase;             // (not come round to it yet)
            const int md = yet ? C.mood_was : mood;
            const float pb = per_beat[yet][q->model], ph = q->phase / pb, whole = (float)(int)ph;        // (which of its beats they're on, and how far into it)
            double u = beat * pb + (md >= 2 ? whole + (ph - whole) * 0.14f : ph) * pb;
            u -= (double)(int)u;        // (fmod's a loop over the bits of a double on the Vita)
            u += u < 0 ? 1 : 0;
            const int clip = (q->model * C.views + view) * C.moods + md, at_f = (int)((float)u * C.frames) % C.frames, cell = clip * C.frames + at_f;
            const float cu = (float)((cell % C.cols) * C.cw), cv = (float)((cell / C.cols) * C.ch);
            // the box they're in, of the part of the cell this one shows
            static const uint8_t any[4] = {4, 11, 44, 87};
            const uint8_t * b = C.box && clip < 48 ? C.box[clip] : any;
            const float a0 = fmaxf(q->uv[0], b[0] * iw), a1 = fminf(q->uv[2], b[2] * iw), b0 = fmaxf(q->uv[1], b[1] * ih), b1 = fminf(q->uv[3], b[3] * ih);
            const float w0 = q->hw * (2 * (a0 - q->uv[0]) * q->iu - 1), w1 = q->hw * (2 * (a1 - q->uv[0]) * q->iu - 1);
            // a hop on the beat, each one a little before or after the next (a whole floor jumping at once is a machine)
            float hop = 0;
            if (bounce > 0) {
                // (|sin(pi b)| by Bhaskara's fraction: within two thousandths of it)
                double t = beat + q->phase * 0.3;
                t -= (double)(int)t;
                const float h = (float)(t < 0 ? t + 1 : t), hh = h * (1 - h);
                hop = bounce * 0.09f * 16 * hh / (5 - 4 * hh);
            }
            // Between one picture of them and the next (eight, over a second or two: the front rows ticked like a clock beside a stage at 240) the one that's up
            // slides and stretches along the way the whole of them goes there, their feet where they are: half of it before the change, the next one's the
            // other half after, so the change itself is only their arms'
            float go_x = 0, go_y = 0;
            if (C.way && clip < 48) {
                const float w_ = (float)u * C.frames - (float)(int)((float)u * C.frames) - 0.5f;
                const int8_t * d_ = C.way[clip][w_ > 0 ? at_f : (at_f + 7) & 7];
                const float high_ = w_ * (b1 - b0) * (float)C.ch / 68;          // (measured at the head, sixty-eight texels off the floor: hands go further)
                go_x = high_ * d_[0] * 2 * q->hw * q->iu * iw, go_y = high_ * d_[1] * tall * q->iv * ih;        // (a cell's texels in metres)
            }
            const float y1 = q->y1 + hop - tall * (b0 - q->uv[1]) * q->iv + go_y, y0 = q->y1 + hop - tall * (b1 - q->uv[1]) * q->iv;
            const float over = lean * (ls + (0.6f * q->phase - 0.3f) * lc) + go_x, tx_ = rx * over, tz_ = rz * over;       // (sin(a + d) for a small d)
            const int at = 2 * half >= 95 ? big++ : MAXQ - 1 - (n - big);
            float (*o)[3] = P + at * 4, (*uv)[2] = UV + at * 4;
            o[0][0] = q->p[0] + rx * w0 + tx_, o[0][1] = y1, o[0][2] = q->p[2] + rz * w0 + tz_;
            o[1][0] = q->p[0] + rx * w1 + tx_, o[1][1] = y1, o[1][2] = q->p[2] + rz * w1 + tz_;
            o[2][0] = q->p[0] + rx * w1, o[2][1] = y0, o[2][2] = q->p[2] + rz * w1;
            o[3][0] = q->p[0] + rx * w0, o[3][1] = y0, o[3][2] = q->p[2] + rz * w0;
            const float u0 = (cu + a0 * C.cw) * aw, u1 = (cu + a1 * C.cw) * aw, v0 = (cv + b0 * C.ch) * ah, v1 = (cv + b1 * C.ch) * ah;
            uv[0][0] = uv[3][0] = u0, uv[1][0] = uv[2][0] = u1, uv[0][1] = uv[1][1] = v0, uv[2][1] = uv[3][1] = v1;
            const float size = (2 * half - 70) * (7 / 200.0f);
            const int * L = lit[view][size <= 0 ? 0 : size >= 7 ? 7 : (int)size];
            uint32_t ct = 0xff000000u, cb = 0xff000000u;
            for (int c = 0; c < 3; c++) {
                // (seen from behind the stage's light is on their heads and shoulders, and gone by their legs)
                const int t = (q->top[c] + 10) * L[c] >> 8, m = (q->bot[c] + 10) * L[c] >> (view ? 11 : 8);
                ct |= (uint32_t)(t > 255 ? 255 : t) << (8 * c), cb |= (uint32_t)(m > 255 ? 255 : m) << (8 * c);
            }
            CO[at * 4] = CO[at * 4 + 1] = ct, CO[at * 4 + 2] = CO[at * 4 + 3] = cb;
            if (rims && view && nr < RIMS && 2 * half >= 44) {
                const float up_ = 1.5f / px, by = 0.7f / px * (q->rank & 1 ? 1 : -1);     // (a pixel and a half of it, whatever their size)
                const float ax_ = q->p[0] - stage[0], az_ = q->p[2] - stage[2], off_ = sqrtf(ax_ * ax_ + az_ * az_);
                const float lit_ = off_ < 5 ? 1.15f : off_ > 24 ? 0.3f : 1.15f - 0.85f * (off_ - 5) / 19;    // (less of it the further back they stand)
                float (*r)[3] = RP + nr * 4;
                // (heads, shoulders and raised hands: it's gone by the chest. All the way down it was a line drawn round their legs)
                const float far_ = 0.4f / fmaxf(b1 - b0, 0.01f), f_ = far_ < 1 ? far_ : 1, end_ = far_ > 1 ? 1 - 1 / far_ : 0;
                for (int v = 0; v < 4; v++) {
                    const int up__ = 3 - v;         // (the corner over a lower one: 1 over 2, 0 over 3)
                    const float t_ = v < 2 ? 0 : 1 - f_;
                    r[v][0] = o[v][0] + (o[up__][0] - o[v][0]) * t_ - back[0] * 0.02f + rx * by;
                    r[v][1] = o[v][1] + (o[up__][1] - o[v][1]) * t_ + up_;
                    r[v][2] = o[v][2] + (o[up__][2] - o[v][2]) * t_ - back[2] * 0.02f + rz * by;
                    RUV[nr * 4 + v][0] = uv[v][0], RUV[nr * 4 + v][1] = uv[v][1] + (uv[up__][1] - uv[v][1]) * t_;
                    const float k_ = lit_ * 255 * (v < 2 ? 1 : end_);
                    RC[nr * 4 + v] = 0xff000000u | (uint32_t)(rim[0] * k_) | (uint32_t)(rim[1] * k_) << 8 | (uint32_t)(rim[2] * k_) << 16;
                }
                nr++;
            }
            n++;
        }
        if (!pass)
            shot->keep = seen <= most ? 256 : 256 * most / seen < 1 ? 1 : 256 * most / seen;
    }
#ifndef __vita__
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_CROWDLOG") != NULL;
    if (say && cut)
        fprintf(stderr, "crowd %d: %d of %d drawn, keeping %d of 256\n", view_n, n, C.n, shot->keep);
#endif
    if (big)
        band3d_crowd(cam, C.tex, (const float (*)[3])P, (const float (*)[2])UV, CO, big, false);
    if (nr && gfx_mesh_outline(true)) {
        band3d_crowd(cam, C.tex, (const float (*)[3])RP, (const float (*)[2])RUV, RC, nr, false);
        gfx_mesh_outline(false);
    }
    if (n > big) {
        const int at = (MAXQ - (n - big)) * 4;
        band3d_crowd(cam, C.tex, (const float (*)[3])(P + at), (const float (*)[2])(UV + at), CO + at, n - big, true);
    }
}

bool wtcrowd_hand(uint32_t n, float p[3])
{
    if (!C.ok || C.n < 1)
        return false;
    if (C.ones && crowd3d_ready()) {
        // (somebody who has a hand up)
        for (uint32_t j = 0; j < 8; j++)
            if (crowd3d_hand(&one_[(n + j * 7919u) % (uint32_t)C.n], p))
                return true;
        return false;
    }
    const Q * q = &C.q[n % (uint32_t)C.n];
    p[0] = q->p[0], p[1] = q->y0 + (q->y1 - q->y0) * 0.86f, p[2] = q->p[2];
    return true;
}

// how many of them stand within so far of the front of the stage (its middle at their feet; the crowd's toward z)
int wtcrowd_near(const float mid[3], float front, float deep)
{
    int n = 0;
    for (int i = 0; C.ok && i < C.n; i++) {
        const float x = C.q[i].p[0] - mid[0], z = C.q[i].p[2] - front;
        n += z > -1 && z < deep && fabsf(x) < 7;
    }
    return n;
}

#ifndef __vita__
// tools/crowd_fill.sh: where more of them could stand. World Tour left its floors of people bare where none of its own lenses looked - a hole round each place one stood, nobody at the back or past
// the ends of the rows - and ours look there, a phone held upright most of all. Every place an arm's length or more from anybody, on the same floor as whoever's nearest, with nothing over it, nothing
// between them and nobody's lens in it, that some lens of the venue's sees. Written as src/crowd_fill.inc has them (centimetres)
void wtcrowd_fill_find(const struct Venue3D * v, const float (*mark)[3], const char * out)
{
    enum { MOST = 3000, CAMS = 1600 };
    static float at[MAXQ + MOST][3], worth[MAXQ + MOST];
    static WtCam cam[CAMS];
    int n = 0, nc = 0;
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    // how far each of World Tour's is off the ground; where that's nothing like it is for those round them (a gap between two planks, a cable) it's theirs
    static float off[MAXQ], by[MAXQ];
    for (int i = 0; i < C.own; i++) {
        const float y = feet_of(&C.q[i]), g = venue3d_ground(v, C.q[i].p[0], C.q[i].p[2], y + 0.55f, y - 0.7f) - y;
        off[i] = fabsf(g) > 0.55f ? 9 : g;
    }
    for (int i = 0; i < C.own; i++) {
        float near[9][2];
        int m = 0;
        for (int j = 0; j < C.own; j++) {
            const float dx = C.q[j].p[0] - C.q[i].p[0], dz = C.q[j].p[2] - C.q[i].p[2], d = dx * dx + dz * dz;
            if (j == i || off[j] > 8 || d > 9 || fabsf(C.q[j].p[1] - C.q[i].p[1]) > 0.5f)
                continue;
            int k = m < 9 ? m++ : 9;
            for (; k > 0 && near[k - 1][0] > d; k--)
                if (k < 9)
                    near[k][0] = near[k - 1][0], near[k][1] = near[k - 1][1];
            if (k < 9)
                near[k][0] = d, near[k][1] = off[j];
        }
        for (int a = 0; a < m; a++)     // (the middle one of them)
            for (int b = a + 1; b < m; b++)
                if (near[b][1] < near[a][1]) {
                    const float t = near[a][1];
                    near[a][1] = near[b][1], near[b][1] = t;
                }
        const float mid = m ? near[m / 2][1] : 0;
        by[i] = off[i] > 8 || (m >= 3 && fabsf(off[i] - mid) > 0.12f) ? mid : off[i];
    }
    for (; n < C.n && n < C.own; n++) {
        const Q * q = &C.q[n];
        at[n][0] = q->p[0], at[n][1] = feet_of(q) + by[n], at[n][2] = q->p[2];
        for (int c = 0; c < 2; c++)
            lo[c] = fminf(lo[c], at[n][c * 2]), hi[c] = fmaxf(hi[c], at[n][c * 2]);
    }
    while (nc < CAMS && wtcam_shot(nc, &cam[nc]))
        nc++;
    const int had = n;
    if (getenv("GHV_CROWDFILLLOG")) {           // (how the floor is under those who stand there already)
        int none = 0, h[9] = {0};
        for (int i = 0; i < had; i++) {
            const float f = venue3d_ground(v, at[i][0], at[i][2], at[i][1] + 2.2f, at[i][1] - 1.5f), d = f - at[i][1];
            if (f < -1e8f)
                none++;
            else
                h[d < -0.6f ? 0 : d < -0.3f ? 1 : d < -0.15f ? 2 : d < -0.05f ? 3 : d < 0.05f ? 4 : d < 0.15f ? 5 : d < 0.3f ? 6 : d < 0.6f ? 7 : 8]++;
        }
        const clock_t t0 = clock();
        for (int i = 0; i < had; i++) {
            const Q * q = &C.q[i];
            const float f = venue3d_ground(v, q->p[0], q->p[2], at[i][1] + 1.2f, at[i][1] - 1.5f);
            if (i % 60 == 0 && getenv("GHV_QUADS"))
                fprintf(stderr, "quad %s floor %.2f bottom %+.2f feet %+.2f top %+.2f tall %.2f uv %.2f..%.2f size %.2f\n", C.zone, f, q->y0 - f, at[i][1] - f, q->y1 - f, q->y1 - q->y0, q->uv[1], q->uv[3],
                        (q->y1 - q->y0) * q->iv / 2.594f);
        }
        plat_log("crowd fill: %s: %d floors in %.2f ms", C.zone, had, (double)(clock() - t0) * 1e3 / CLOCKS_PER_SEC);
        plat_log("crowd fill: %s: floor under them: none %d, lower %d %d %d %d, the same %d, higher %d %d %d %d", C.zone, none, h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8]);
    }
    uint32_t seed = 40503;
    #define RND() ((seed = seed * 1664525u + 1013904223u) >> 8 & 0xffff) / 65535.0f
    // outwards from who's there: a ring of places round each, and round each of those (four times over)
    for (int from = 0, turn = 0; turn < 7; turn++) {
        const int to = n;
        for (int i = turn ? from : 0; i < to && n < had + MOST; i++)
            for (int k = 0; k < 10 && n < had + MOST; k++) {
                const float back = at[i][2] - lo[1], gap = back < 9 ? 0.95f : back < 18 ? 1.15f : 1.45f;
                const float a = (k + RND()) * 0.6283f, r = gap * (1.02f + 0.35f * RND()), x = at[i][0] + cosf(a) * r, z = at[i][2] + sinf(a) * r, y = at[i][1];
                if (x < lo[0] - 5 || x > hi[0] + 5 || z < lo[1] || z > hi[1] + 8)
                    continue;
                bool ok = true;
                for (int j = 0; j < n && ok; j++) {
                    const float dx = at[j][0] - x, dz = at[j][2] - z;
                    ok = dx * dx + dz * dz > gap * gap;
                }
                for (int m = 0; m < 4 && ok; m++)
                    ok = hypotf(mark[m][0] - x, mark[m][2] - z) > 3.6f;
                // its floor, and the same all round their feet
                float f = ok ? venue3d_ground(v, x, z, y + 2.2f, y - 0.7f) : -1e9f;
                ok = ok && fabsf(f - y) < 0.30f;
                for (int m = 0; m < 6 && ok; m++) {
                    const float g = venue3d_ground(v, x + cosf(m * 1.0472f) * 0.34f, z + sinf(m * 1.0472f) * 0.34f, y + 2.2f, y - 0.7f);
                    ok = fabsf(g - f) < 0.16f;
                }
                for (int m = 0; m < 3 && ok; m++) {
                    const float h = m == 0 ? 0.35f : m == 1 ? 1.0f : 1.7f, p0[3] = {at[i][0], at[i][1] + h, at[i][2]}, p1[3] = {x, f + h, z};
                    ok = !venue3d_blocked(v, p0, p1);
                }
                if (!ok)
                    continue;
                // who sees them (an upright phone looks as wide as World Tour does, and a lot further down)
                float w = 0;
                for (int c = 0; c < nc && ok; c++) {
                    const float d[3] = {x - cam[c].eye[0], f + 1.2f - cam[c].eye[1], z - cam[c].eye[2]}, far = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    if (hypotf(d[0], d[2]) < 2.0f && fabsf(d[1]) < 1.6f)
                        ok = false;     // (standing on it)
                    const float * F = cam[c].fwd, fl = hypotf(F[0], F[2]) + 1e-4f, along = (d[0] * F[0] + d[2] * F[2]) / fl, side = fabsf(d[0] * F[2] - d[2] * F[0]) / fl;
                    const float down = atan2f(-d[1], fmaxf(along, 0.01f)) + asinf(fmaxf(-1, fminf(1, F[1])));
                    if (along < 1.5f || far > 45 || side > along * tanf(cam[c].hfov * 0.00873f) + 0.5f || down > 0.85f || down < -0.6f)
                        continue;
                    const float p1[3] = {x, f + 1.5f, z};
                    if (!venue3d_blocked(v, cam[c].eye, p1))
                        w += 1 / (4 + far * far);
                }
                if (!ok || w <= 0)
                    continue;
                at[n][0] = x, at[n][1] = f, at[n][2] = z, worth[n] = w, n++;
            }
        from = to;
    }
    #undef RND
    FILE * o = fopen(out, "a");
    if (!o)
        return;
    fprintf(o, "Z %s %d %d\nG", C.zone, C.own, n - had);
    for (int k = 0; k < C.own; k++) {
        int j = 0;
        while (j < had - 1 && C.q[j].nth != k)
            j++;
        fprintf(o, " %d", (int)lroundf(by[j] * 100));
    }
    fputc('\n', o);
    for (int i = had; i < n; i++)
        fprintf(o, "%d %d %d %.5f\n", (int)lroundf(at[i][0] * 100), (int)lroundf(at[i][1] * 100), (int)lroundf(at[i][2] * 100), worth[i]);
    fclose(o);
    plat_log("crowd fill: %s: %d more places than its %d, %d lenses", C.zone, n - had, C.own, nc);
}
#endif
