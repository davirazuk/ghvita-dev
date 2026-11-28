// World Tour's lightshow (see lightshow.h). The rig as the disc's import wrote it (<zone>.lsh, disc_band.inc's
// write_lightshow): its lights, its housings and the snapshots; played as lightshow.qb plays them.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "disc.h"
#include "lightshow.h"
#include "plat.h"

enum { NL = 256, NH = 256, NS = 64, NMS = 16 };

typedef struct {
    uint32_t key;
    int type;                   // 0 point, 1 spot, 2 ambient, 3 dir
    float pos[3], dir[3];
} Light;

typedef struct {
    uint32_t key;
    int kind;
    float pos[3];
} House;

// one light's or housing's settings in a snapshot
typedef struct {
    float col[3], inten, a0, a1;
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
    int mood_now, step_now, quality_now, at[LS_MOODS];
    bool strobe_dark;
    LsBeam beams[NH];
    int nbeams;
} ls;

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

bool ls_load(const char * zone)
{
    snaps_free();
    memset(&ls, 0, sizeof(ls));
    const char * vd = disc_venue_dir();
    if (!vd || !zone)
        return false;
    char path[700];
    snprintf(path, sizeof(path), "%s%s.lsh", vd, zone);
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    static const char * const moods[LS_MOODS] = {"intro", "blackout", "flare", "strobe", "wash", "prelude", "exposition",
                                                  "risingAction", "tension", "climax", "fallingAction", "resolution", "pyro",
                                                  "silhouette"};
    // the moods name their snapshots by key, which come after them: kept to resolve at the end
    static uint32_t mkeys[LS_MOODS][3][NMS];
    memset(mkeys, 0, sizeof(mkeys));
    char line[512];
    Snap * s = NULL;
    int cap_l = 0, cap_h = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned key;
        int a, b;
        float v[16];
        if (line[0] == 'L' && ls.nl < NL) {
            Light * L = &ls.light[ls.nl];
            if (sscanf(line + 2, "%x %d %d %f %f %f %f %f %f", &key, &a, &b, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 9) {
                L->key = key, L->type = a;
                memcpy(L->pos, v, 12);
                memcpy(L->dir, v + 3, 12);
                ls.nl++;
            }
        } else if (line[0] == 'H' && ls.nh < NH) {
            House * H = &ls.house[ls.nh];
            if (sscanf(line + 2, "%x %d %f %f %f", &key, &a, &v[0], &v[1], &v[2]) == 5) {
                H->key = key, H->kind = a;
                memcpy(H->pos, v, 12);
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
            if (sscanf(line + 2, "%d %f %f %f %f %f %f", &a, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 7 || a < 0 || a >= ls.nl)
                continue;
            if (s->nl == cap_l) {
                cap_l = cap_l ? cap_l * 2 : 32;
                s->li = realloc(s->li, (size_t)cap_l * sizeof(short));
                s->l = realloc(s->l, (size_t)cap_l * sizeof(LSet));
            }
            LSet * o = &s->l[s->nl];
            for (int c = 0; c < 3; c++)
                o->col[c] = v[c] / 255;
            o->inten = v[3], o->a0 = v[4], o->a1 = v[5];
            s->li[s->nl++] = (short)a;
        } else if (line[0] == 'h' && s) {
            if (sscanf(line + 2, "%d %f %f %f %f %f %f %f %f %f %f %f %f %f", &a, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                       &v[7], &v[8], &v[9], &v[10], &v[11], &v[12]) != 14 || a < 0 || a >= ls.nh)
                continue;
            if (s->nh == cap_h) {
                cap_h = cap_h ? cap_h * 2 : 32;
                s->hi = realloc(s->hi, (size_t)cap_h * sizeof(short));
                s->h = realloc(s->h, (size_t)cap_h * sizeof(HSet));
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

void ls_update(double t, int mood, int step, int quality)
{
    if (!ls.ok)
        return;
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
    // where everything is between what it was and the snapshot's
    float k = ls.blend_len > 0 ? (float)((t - ls.blend_t) / ls.blend_len) : 1;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    float dark = ls.strobe_dark ? 0 : 1;
    for (int i = 0; i < ls.nl; i++) {
        LSet * a = &ls.lfrom[i], * b = &ls.lto[i], * o = &ls.lnow[i];
        for (int c = 0; c < 3; c++)
            o->col[c] = a->col[c] + (b->col[c] - a->col[c]) * k;
        o->inten = (a->inten + (b->inten - a->inten) * k) * (ls.light[i].type == 2 ? 1 : dark);
        o->a0 = a->a0 + (b->a0 - a->a0) * k;
        o->a1 = a->a1 + (b->a1 - a->a1) * k;
    }
    ls.nbeams = 0;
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
        o->r0 = a->r0 + (b->r0 - a->r0) * k;
        o->r1 = a->r1 + (b->r1 - a->r1) * k;
        o->range = a->range + (b->range - a->range) * k;
        o->dens = (a->dens + (b->dens - a->dens) * k) * dark;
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
}

void ls_strobe(bool on)
{
    ls.strobe_dark = !on;
}

int ls_beams(const LsBeam ** out)
{
    *out = ls.beams;
    return ls.ok ? ls.nbeams : 0;
}

void ls_ambient(float out[3])
{
    out[0] = out[1] = out[2] = 0;
    for (int i = 0; ls.ok && i < ls.nl; i++)
        if (ls.light[i].type == 2 && ls.lon[i]) {
            for (int c = 0; c < 3; c++)
                out[c] = ls.lnow[i].col[c] * ls.lnow[i].inten;
            return;
        }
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
        col[c] = ls.lnow[i].col[c] * ls.lnow[i].inten;
    *a0 = ls.lnow[i].a0, *a1 = ls.lnow[i].a1, *type = ls.light[i].type;
    return true;
}
