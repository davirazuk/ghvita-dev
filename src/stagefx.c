// What a big show throws at the stage, beside the jets of fire (see stagefx.h). Each effect is a few score of quads made from the time since it was set off, so a pause, a
// seek or a frame left out changes nothing, and nothing is kept.
#include "stagefx.h"
#include <math.h>
#include <string.h>
#include "plat.h"

#ifdef __vita__
enum { MOST = 260 };
#else
enum { MOST = 1000 };
#endif
static float P[MOST * 4][3], U[MOST * 4][2];
static uint32_t C[MOST * 4];
static int N;

static uint32_t mix(uint32_t x)
{
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu;
    return x ^ x >> 16;
}

static float rnd(uint32_t h, int k)
{
    return (mix(h + (uint32_t)k * 2654435761u) & 0xffff) / 65535.0f;
}

static uint32_t shade(const float c[3], float a)
{
    float v[3];
    for (int i = 0; i < 3; i++)
        v[i] = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
    a = a < 0 ? 0 : a > 1 ? 1 : a;
    return (uint32_t)(v[0] * 255) | (uint32_t)(v[1] * 255) << 8 | (uint32_t)(v[2] * 255) << 16 | (uint32_t)(a * 255) << 24;
}

// a quad about p, its two halves a and b
static void put(const float p[3], const float a[3], const float b[3], const Sprite * s, uint32_t c)
{
    if (N >= MOST)
        return;
    static const float at[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};
    for (int v = 0; v < 4; v++) {
        for (int i = 0; i < 3; i++)
            P[N * 4 + v][i] = p[i] + a[i] * at[v][0] + b[i] * at[v][1];
        U[N * 4 + v][0] = v == 0 || v == 3 ? s->u0 : s->u1, U[N * 4 + v][1] = v < 2 ? s->v0 : s->v1, C[N * 4 + v] = c;
    }
    N++;
}

static void send(const StageFx * f, const Sprite * s, bool glow)
{
    gfx_blend(glow ? BLEND_ADD : BLEND_ALPHA);
    band3d_quads_glow(true);            // (the depth is looked at and left alone)
    for (int at = 0; at < N; at += 120)
        band3d_quads(f->cam, s->tex, (const float (*)[3])P + at * 4, (const float (*)[2])U + at * 4, C + at * 4, N - at < 120 ? N - at : 120);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
    N = 0;
}

typedef struct { float r[3], u[3], b[3], eye[3]; } Lens;
static Lens lens_of(const Band3DDraw * cam)
{
    Lens l;
    band3d_cam_axes(cam, l.r, l.u, l.b);
    const float d = cam->cam_dist > 0.5f ? cam->cam_dist : 0.5f;
    for (int i = 0; i < 3; i++)
        l.eye[i] = -cam->pos[i] + l.b[i] * d;
    return l;
}

static void scaled(const float a[3], float k, float o[3])
{
    for (int i = 0; i < 3; i++)
        o[i] = a[i] * k;
}

void stagefx_place(StagePlace * p, const Venue3D * v, const float mark[4][3])
{
    memset(p, 0, sizeof(*p));
    p->of = v;
    memcpy(p->mark, mark, sizeof(p->mark));
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 3; i++)
            p->mid[i] += mark[r][i] / 4;
    p->mid[0] = (mark[2][0] + mark[3][0]) / 2, p->half = fabsf(mark[2][0] - mark[3][0]) / 2 + 0.8f;
    p->edge = mark[1][2] + 2.2f, p->low = mark[1][1];
    for (float z = mark[1][2] + 0.4f; z < mark[1][2] + 7; z += 0.25f) {
        const float y = venue3d_floor(v, p->mid[0], z, mark[1][1] + 1.2f, mark[1][1] - 5);
        if (y < mark[1][1] - 0.35f && y > mark[1][1] - 5) {
            p->edge = z, p->low = y;
            break;
        }
    }
    // the sky behind the stage, as the middle of the crowd sees it
    const float from[3] = {p->mid[0], p->low + 2.4f, p->edge + 9};
    // (as low as shows over the stage or beside it: a wide shot looks fifteen degrees up at most, and high ones went off over the picture)
    for (int i = 0; i < 48 && p->nsky < 8; i++) {
        const uint32_t h = mix((uint32_t)i * 977u + 5u);
        const float to[3] = {p->mid[0] + ((i * 5 % 8) - 3.5f) * 9 + rnd(h, 1) * 4, p->low + 6.5f + 2.2f * (i / 8) + 2.5f * rnd(h, 2), mark[0][2] - 27 - 9 * rnd(h, 3)};
        if (!venue3d_blocked(v, from, to))
            memcpy(p->sky[p->nsky++], to, 12);
    }
    if (p->nsky < 3)
        p->nsky = 0;
    // and over the crowd's heads, for whoever films them from the stage
    const float on[3] = {p->mid[0], mark[1][1] + 1.9f, mark[1][2]};
    for (int i = 0; i < 48 && p->nout < 8; i++) {
        const uint32_t h = mix((uint32_t)i * 1531u + 9u);
        const float to[3] = {p->mid[0] + ((i * 5 % 8) - 3.5f) * 9 + rnd(h, 1) * 5, p->low + 6.5f + 2.2f * (i / 8) + 2.5f * rnd(h, 2), p->edge + 40 - 5.0f * (i / 24) + 8 * rnd(h, 3)};
        if (!venue3d_blocked(v, on, to))
            memcpy(p->out[p->nout++], to, 12);
    }
    if (p->nout < 3)
        p->nout = 0;
    plat_log("stagefx: the stage ends at %.1f, %.1f over the floor; %s (%d places behind it, %d over the crowd)", p->edge, mark[1][1] - p->low, p->nsky || p->nout ? "open sky" : "a roof", p->nsky, p->nout);
}

// The lamps in the lens. A stage's lamps look at the crowd, and so does half of what's filmed of it: at that they aren't cones of light in the haze but stars, white in the middle,
// with arms. As bright as they burn and as much as they look this way
void stagefx_glare(const StageFx * f, const LsBeam * beam, int n, float k)
{
    enum { LAMPS = 72 };
    static struct { float p[3], c[3], d[3], lum; } lamp[LAMPS];
    int nl = 0;
    if (!f->dot || k <= 0)
        return;
    const Lens l = lens_of(f->cam);
    for (int i = 0; i < n; i++) {
        const float lum = fmaxf(beam[i].col[0], fmaxf(beam[i].col[1], beam[i].col[2]));
        if (lum < 0.05f)
            continue;
        // (several colours out of one housing are one lamp)
        int at = 0;
        for (; at < nl; at++) {
            const float dx = lamp[at].p[0] - beam[i].pos[0], dy = lamp[at].p[1] - beam[i].pos[1], dz = lamp[at].p[2] - beam[i].pos[2];
            if (dx * dx + dy * dy + dz * dz < 0.3f * 0.3f)
                break;
        }
        if (at == nl) {
            if (nl == LAMPS)
                continue;
            memset(&lamp[nl], 0, sizeof(lamp[nl]));
            memcpy(lamp[nl++].p, beam[i].pos, 12);
        }
        for (int c = 0; c < 3; c++)
            lamp[at].c[c] += beam[i].col[c], lamp[at].d[c] += beam[i].dir[c] * lum;
        lamp[at].lum += lum;
    }
    N = 0;
    const int most = f->small ? 14 : LAMPS;
    // (a whole truss of them turned on the lens isn't twenty suns: the more look this way, the less each)
    float all = 0;
    for (int i = 0; i < nl; i++) {
        float v[3], d = 0, face = 0, dl = 0;
        for (int c = 0; c < 3; c++)
            v[c] = l.eye[c] - lamp[i].p[c], d += v[c] * v[c], dl += lamp[i].d[c] * lamp[i].d[c], face += v[c] * lamp[i].d[c];
        face /= sqrtf(d * dl) + 1e-6f;
        if (face > 0.4f && v[0] * l.b[0] + v[1] * l.b[1] + v[2] * l.b[2] > 0.5f)
            all += (face - 0.4f) / 0.6f * fminf(1, fmaxf(lamp[i].c[0], fmaxf(lamp[i].c[1], lamp[i].c[2])));
    }
    k *= all > 3 ? sqrtf(3 / all) : 1;
    for (int i = 0, seen = 0; i < nl && seen < most; i++) {
        float v[3], d = 0, dl = 0, face = 0;
        for (int c = 0; c < 3; c++)
            v[c] = l.eye[c] - lamp[i].p[c], d += v[c] * v[c], dl += lamp[i].d[c] * lamp[i].d[c];
        d = sqrtf(d), dl = sqrtf(dl);
        if (d < 1.2f || dl < 1e-4f || (v[0] * l.b[0] + v[1] * l.b[1] + v[2] * l.b[2]) < 0.5f)
            continue;                   // (behind the lens, or on it)
        for (int c = 0; c < 3; c++)
            v[c] /= d, face += v[c] * lamp[i].d[c] / dl;
        face = (face + 0.25f) / 1.15f, face = face < 0 ? 0 : face > 1 ? 1 : face * face * (3 - 2 * face);
        const float top = fmaxf(lamp[i].c[0], fmaxf(lamp[i].c[1], lamp[i].c[2])), pale_ = fminf(lamp[i].c[0], fminf(lamp[i].c[1], lamp[i].c[2])) / top;      // (a white one's three colours at once)
        const float lum = fminf(1, top * 1.3f), a = k * (1 - 0.35f * pale_) * lum * (0.16f + 0.84f * face) * fminf(1, (d - 1.2f) / 2);
        if (a < 0.03f)
            continue;
        seen++;
        // (as big in the picture from afar as from the crowd's front, nearly: a lens makes the star, not the lamp)
        const float size = (0.13f + 0.40f * face) * (0.55f + 0.45f * lum) * fminf(2.4f, 0.35f + d * 0.070f);
        float p[3], ink[3], pale[3], ax[3], by[3];
        for (int c = 0; c < 3; c++) {
            p[c] = lamp[i].p[c] + v[c] * 0.3f;
            ink[c] = lamp[i].c[c] / top, pale[c] = 0.55f + 0.45f * ink[c];
        }
        scaled(l.r, size * 1.25f, ax), scaled(l.u, size * 1.25f, by);
        put(p, ax, by, f->dot, shade(ink, a * 0.55f));
        scaled(l.r, size * 0.36f, ax), scaled(l.u, size * 0.36f, by);
        put(p, ax, by, f->dot, shade(pale, a * 1.5f));
        if (face < 0.25f)
            continue;
        // its arms: across and up, and two shorter ones between them
        const int arms = f->small ? 2 : 4;
        for (int m = 0; m < arms; m++) {
            const float an = (m < 2 ? m * 1.5708f : 0.7854f + (m - 2) * 1.5708f) + 0.12f, len = size * (m < 2 ? 3.1f : 1.7f) * face, wd = size * 0.055f, cs = cosf(an), sn = sinf(an);
            for (int c = 0; c < 3; c++)
                ax[c] = (l.r[c] * cs + l.u[c] * sn) * len, by[c] = (l.u[c] * cs - l.r[c] * sn) * wd;
            put(p, ax, by, f->dot, shade(pale, a * (m < 2 ? 0.95f : 0.6f)));
        }
    }
    if (N)
        send(f, f->dot, true);
}

// Paper, coming down over the band and the front rows for ten seconds: each piece turns over as it falls, catches the light as it does, and lies where it lands
void stagefx_paper(const StageFx * f, double since)
{
    if (since < 0 || since > 12 || !f->paper)
        return;
    static const float ink[6][3] = {{1, 0.80f, 0.22f}, {1, 0.26f, 0.42f}, {0.30f, 0.78f, 1}, {0.62f, 0.40f, 1}, {0.95f, 0.95f, 0.98f}, {0.40f, 0.95f, 0.45f}};
    const StagePlace * g = f->at;
    const int most = f->small ? 80 : 760;
    const Lens l = lens_of(f->cam);
    const float gone = since > 10.5 ? (float)(12 - since) / 1.5f : 1, wide = g->half + 4.5f, deep = g->edge + 7 - (g->mark[0][2] - 1);
    N = 0;
    for (int i = 0; i < most; i++) {
        const uint32_t h = mix((uint32_t)i * 7919u + 3u);
        const float t = (float)since - 4.2f * rnd(h, 1) * rnd(h, 1) - 0.1f;
        if (t < 0)
            continue;
        const float x0 = g->mid[0] + (rnd(h, 2) * 2 - 1) * wide, z0 = g->mark[0][2] - 1 + deep * rnd(h, 3), floor_ = (z0 > g->edge ? g->low : g->mark[1][1]) + 0.02f;
        // (blown up out of the front of the stage at once and hanging, then down at a walk)
        const float from = g->mark[1][1] + 6.5f + 2.5f * rnd(h, 4), v = 0.95f + 0.75f * rnd(h, 5), up = 1 - expf(-t * 3.2f);
        float y = floor_ + 1 + (from - floor_ - 1) * up - fmaxf(0, t - 0.5f) * v;
        const bool lies = y <= floor_;
        const float at = lies ? (from - floor_) / v : t, sw = 0.32f + 0.3f * rnd(h, 6), w1 = 1.1f + 1.4f * rnd(h, 7), ph = rnd(h, 8) * 6.28f;
        y = lies ? floor_ : y;
        const float p[3] = {x0 + sinf(at * w1 + ph) * sw, y, z0 + cosf(at * w1 * 0.8f + ph) * sw * 0.7f};
        // (one right by the lens was a green card over a tenth of the picture: they're gone by then)
        const float ex = p[0] - l.eye[0], ey = p[1] - l.eye[1], ez = p[2] - l.eye[2], off = (sqrtf(ex * ex + ey * ey + ez * ez) - 1.0f) / 1.5f;
        if (off <= 0)
            continue;
        const float turn = ph + at * (3 + 5 * rnd(h, 9)), head = ph * 2 + at * (rnd(h, 10) - 0.5f) * 3, ct = lies ? 0.04f : cosf(turn), st = lies ? 1 : sinf(turn);
        const float sx = 0.028f + 0.013f * rnd(h, 11), sy = 0.042f + 0.022f * rnd(h, 12);
        const float a[3] = {cosf(head) * sx, 0, sinf(head) * sx}, b[3] = {-sinf(head) * st * sy, ct * sy, cosf(head) * st * sy};
        const float lit = lies ? 0.42f : 0.38f + 0.62f * fabsf(ct), * k = ink[mix(h + 99u) % 6];
        const float c[3] = {k[0] * lit * (0.6f + 0.4f * f->air[0]), k[1] * lit * (0.6f + 0.4f * f->air[1]), k[2] * lit * (0.6f + 0.4f * f->air[2])};
        put(p, a, b, f->paper, shade(c, gone * fminf(1, off)));
    }
    if (N)
        send(f, f->paper, false);
}

// Fireworks behind an open-air stage: each up on a trail of sparks for a second, and out in a ball that hangs, falls and goes out
void stagefx_rockets(const StageFx * f, double since, uint32_t seed)
{
    const StagePlace * g = f->at;
    if (since < 0 || since > 7 || !f->dot)
        return;
    static const float ink[6][3] = {{1, 0.42f, 0.12f}, {0.35f, 0.65f, 1}, {1, 0.22f, 0.32f}, {0.45f, 1, 0.45f}, {1, 0.85f, 0.45f}, {0.85f, 0.45f, 1}};
    const Lens l = lens_of(f->cam);
    const int shots = f->small ? 4 : 9, sparks = f->small ? 26 : 62;
    N = 0;
    for (int s = 0; s < shots; s++) {
        const uint32_t h = mix(seed * 31u + (uint32_t)s * 1013u);
        const float t = (float)since - s * 0.52f - 0.35f * rnd(h, 1);
        if (t < 0 || t > 3.1f)
            continue;
        // (where the lens is looking, behind the stage or out over the crowd: they go off on both sides, and only those can be seen)
        const bool out = l.b[2] < 0;
        if (!(out ? g->nout : g->nsky))
            break;
        const float * at = out ? g->out[(seed + (uint32_t)s * 3u) % (uint32_t)g->nout] : g->sky[(seed + (uint32_t)s * 3u) % (uint32_t)g->nsky], from[3] = {at[0] + (rnd(h, 2) - 0.5f) * 5, g->low, at[2]}, rise = 0.95f;
        const float * k1 = ink[mix(h) % 6], * k2 = ink[mix(h + 7u) % 6];
        if (t < rise) {
            // up: its head, and the sparks it leaves
            for (int i = 0; i < (f->small ? 5 : 12); i++) {
                const float u = t / rise - i * 0.035f;
                if (u < 0)
                    break;
                const float e = u * (2 - u), wob = sinf(u * 21 + s) * 0.10f * i * 0.15f;
                const float p[3] = {from[0] + (at[0] - from[0]) * e + wob, from[1] + (at[1] - from[1]) * e, at[2]}, sz = (i ? 0.16f : 0.42f) * (1 - i * 0.05f);
                static const float gold[3] = {1, 0.80f, 0.50f};
                float a[3], b[3];
                scaled(l.r, sz, a), scaled(l.u, sz * 1.6f, b);
                put(p, a, b, f->dot, shade(gold, (i ? 0.75f : 1) * (1 - i * 0.075f)));
            }
            continue;
        }
        const float e = t - rise, life = 2.1f, r = (3.6f + 1.8f * rnd(h, 3)) * (1 - expf(-2.8f * e)), drop = 0.9f * e * e, dim = 1 - e / life;
        if (dim <= 0)
            continue;
        if (e < 0.22f) {
            // the flash of it
            float a[3], b[3];
            const float sz = 7 * (0.5f + e / 0.22f);
            scaled(l.r, sz, a), scaled(l.u, sz, b);
            put(at, a, b, f->dot, shade(k1, (f->calm ? 0.25f : 0.6f) * (1 - e / 0.22f)));
        }
        for (int i = 0; i < sparks; i++) {
            const float y = 1 - 2 * (i + 0.5f) / sparks, rr = sqrtf(1 - y * y), an = i * 2.39996f + rnd(h, 4) * 6, far_ = r * (0.86f + 0.2f * rnd(h, 20 + i));
            const float d[3] = {rr * cosf(an), y, rr * sinf(an)}, p[3] = {at[0] + d[0] * far_, at[1] + d[1] * far_ - drop, at[2] + d[2] * far_};
            // (a streak along the way it's going, as the lens sees it)
            const float v[3] = {d[0] * exp2f(-4 * e), d[1] * exp2f(-4 * e) - 0.42f * e, d[2] * exp2f(-4 * e)};
            float vx = v[0] * l.r[0] + v[1] * l.r[1] + v[2] * l.r[2], vy = v[0] * l.u[0] + v[1] * l.u[1] + v[2] * l.u[2], vl = sqrtf(vx * vx + vy * vy) + 1e-4f;
            vx /= vl, vy /= vl;
            const float len = 0.16f + 1.0f * fminf(1, vl), wd = 0.11f, tw = e > 0.9f ? 0.35f + 0.65f * rnd(h + (uint32_t)i * 17u, (int)(f->t * 18) & 255) : 1;
            float a[3], b[3];
            for (int c = 0; c < 3; c++)
                a[c] = (l.r[c] * vx + l.u[c] * vy) * len, b[c] = (l.u[c] * vx - l.r[c] * vy) * wd;
            put(p, a, b, f->dot, shade(i & 1 ? k1 : k2, fminf(1, 1.6f * dim) * tw));
        }
    }
    if (N)
        send(f, f->dot, true);
}

// White gas shot up along the stage's front, six columns at once: four and a half metres in a quarter of a second, held there for as long again, then its foot lets go and it thins away
void stagefx_gas(const StageFx * f, double since)
{
    if (since < 0 || since > 1.6 || !f->smoke)
        return;
    const StagePlace * g = f->at;
    const Lens l = lens_of(f->cam);
    const int jets = f->small ? 4 : 6, puffs = f->small ? 6 : 13;
    const float t = (float)since, top = 4.6f * (1 - expf(-9 * t)) + 0.5f * t, foot = t < 0.55f ? 0 : 2.6f * (1 - expf(-2.2f * (t - 0.55f))), gone = t < 0.5f ? 1 : fmaxf(0, 1 - (t - 0.5f) / 1.1f);
    N = 0;
    for (int j = 0; j < jets; j++) {
        const float x = g->mid[0] + (j / (jets - 1.0f) * 2 - 1) * (g->half + 0.6f), z = g->edge - 0.45f, step = (top - foot) / puffs;
        for (int i = 0; i < puffs; i++) {
            const uint32_t h = mix((uint32_t)(j * 64 + i) + 11u);
            const float u = (i + 0.5f) / puffs, y = foot + (top - foot) * u;
            // (narrow where it leaves and wider up it; churning)
            const float wob = 0.10f * u * sinf(t * 9 + i * 1.7f + j * 2.3f) + 0.35f * u * t * (rnd(h, 1) - 0.5f), r = (0.13f + 0.42f * u) * (0.75f + 0.75f * t) * (0.85f + 0.3f * rnd(h, 2)), tall = fmaxf(r * 1.1f, step * 1.25f);
            const float p[3] = {x + wob, g->mark[1][1] + 0.1f + y, z + 0.35f * u * t * (rnd(h, 3) - 0.5f)};
            const float near_ = (l.eye[0] - p[0]) * l.b[0] + (l.eye[1] - p[1]) * l.b[1] + (l.eye[2] - p[2]) * l.b[2], thin = near_ < 4 ? fmaxf(0, (near_ - 1.8f) / 2.2f) : 1;
            const float body = 0.78f + 0.22f * rnd(h, 4), c[3] = {body * (0.70f + 0.30f * f->air[0]), body * (0.73f + 0.27f * f->air[1]), body * (0.78f + 0.22f * f->air[2])};
            float a[3], b[3];
            scaled(l.r, r * 1.25f, a);
            for (int k = 0; k < 3; k++)
                b[k] = (k == 1 ? 1 : 0) * tall * 1.25f;             // (it stands up, whatever way the lens is tilted)
            put(p, a, b, f->smoke, shade(c, 0.85f * thin * gone * (1 - 0.45f * u)));
        }
    }
    if (N)
        send(f, f->smoke, false);
}
