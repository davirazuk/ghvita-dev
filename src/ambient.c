// What lives in a venue's air (see ambient.h). The places World Tour built are still ones: a harbour whose boats have nobody's lamps on them, a castle with nothing in its sky, a swamp at
// night without a light. Each thing here is a few score of quads made from the song's time, in the stage's own depth: whoever stands in front of it covers it, and a pause stops it.
// Nothing is kept from frame to frame, so nothing can drift apart after a seek. Its small pictures (a bat's wing and a gull's, a paper lantern, a ball, a balloon) are drawn here once.
#include "ambient.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.2831853f
#ifdef __vita__
enum { MOST = 160 };
#else
enum { MOST = 640 };
#endif
static float P[MOST * 4][3], U[MOST * 4][2];
static uint32_t C[MOST * 4];
static int N;
static const StageFx * F;
static struct { float r[3], u[3], b[3], eye[3]; } L;
static float T;                         // the song's time, wrapped where nothing shows it

static uint32_t mix(uint32_t x)
{
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu;
    return x ^ x >> 16;
}

static float rnd(uint32_t h, int k)
{
    return (mix(h + (uint32_t)k * 2654435761u) & 0xffff) / 65535.0f;
}

static float unit(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static uint32_t ink3(float r, float g, float b, float a)
{
    return (uint32_t)(unit(r) * 255) | (uint32_t)(unit(g) * 255) << 8 | (uint32_t)(unit(b) * 255) << 16 | (uint32_t)(unit(a) * 255) << 24;
}

static uint32_t ink(const float c[3], float a)
{
    return ink3(c[0], c[1], c[2], a);
}

// four corners, a colour each: across the picture's width from 0 to 1, down it from 1 to 2
static void quad(const float q[4][3], const Sprite * s, const uint32_t c[4])
{
    if (N >= MOST)
        return;
    memcpy(P[N * 4], q, sizeof(float) * 12);
    for (int v = 0; v < 4; v++)
        U[N * 4 + v][0] = v == 0 || v == 3 ? s->u0 : s->u1, U[N * 4 + v][1] = v < 2 ? s->v0 : s->v1, C[N * 4 + v] = c[v];
    N++;
}

// a quad about p, its two halves a and b
static void put(const float p[3], const float a[3], const float b[3], const Sprite * s, uint32_t c)
{
    static const float at[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};
    float q[4][3];
    const uint32_t cc[4] = {c, c, c, c};
    for (int v = 0; v < 4; v++)
        for (int i = 0; i < 3; i++)
            q[v][i] = p[i] + a[i] * at[v][0] + b[i] * at[v][1];
    quad((const float (*)[3])q, s, cc);
}

// facing the lens, w and h its halves, turned by an angle
static void face(const float p[3], float w, float h, float turn, const Sprite * s, uint32_t c)
{
    float a[3], b[3];
    const float cs = turn ? cosf(turn) : 1, sn = turn ? sinf(turn) : 0;
    for (int i = 0; i < 3; i++)
        a[i] = (L.r[i] * cs + L.u[i] * sn) * w, b[i] = (L.u[i] * cs - L.r[i] * sn) * h;
    put(p, a, b, s, c);
}

static void send(const Sprite * s, bool glow)
{
    if (!N)
        return;
    gfx_blend(glow ? BLEND_ADD : BLEND_ALPHA);
    band3d_quads_glow(true);            // (the depth is looked at and left alone)
    for (int at = 0; at < N; at += 120)
        band3d_quads(F->cam, s->tex, (const float (*)[3])P + at * 4, (const float (*)[2])U + at * 4, C + at * 4, N - at < 120 ? N - at : 120);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
    N = 0;
}

// how far off along the line of sight; and how much of a small thing is left right by the lens, where it's a blot over the picture
static float away(const float p[3])
{
    return (L.eye[0] - p[0]) * L.b[0] + (L.eye[1] - p[1]) * L.b[1] + (L.eye[2] - p[2]) * L.b[2];
}

static float nearby(const float p[3])
{
    return unit((away(p) - 1.2f) / 2.2f);
}

static int some(int n)
{
    return F->small ? (n + 2) / 3 : n;
}

// ------------------------------------------------------------------------------------------------ the small pictures

enum { BAT, GULL, LANTERN, BALL, BALLOON, VINYL, MIRROR, DRONE, CELLS };
enum { CELL = 64, ACROSS = 256, DOWN = 128 };
static Tex * art;
static Sprite cell[CELLS];

static void art_at(int k, float u, float v, float o[4])
{
    o[0] = o[1] = o[2] = 1, o[3] = 0;
    if (k == BAT || k == GULL) {
        // a wing from its root (u 0) to its tip, its front edge up: arched to the wrist, then swept back
        float front, back;
        if (k == BAT) {
            front = u < 0.42f ? 0.44f - 0.36f * powf(u / 0.42f, 0.7f) : 0.08f + 0.54f * powf((u - 0.42f) / 0.58f, 1.5f);
            back = 0.94f - 0.26f * u - 0.20f * fabsf(sinf(TAU / 2 * u * 2.95f));
        } else {
            front = u < 0.40f ? 0.46f - 0.22f * sinf(u / 0.40f * 1.5708f) : 0.24f + 0.34f * powf((u - 0.40f) / 0.60f, 1.4f);
            back = 0.70f - 0.10f * u - 0.04f * u * u;
        }
        o[3] = v > front && v < back ? 1 : 0;
    } else if (k == LANTERN) {
        const float x = (u - 0.5f) / 0.42f, y = (v - 0.46f) / 0.34f, r = x * x + y * y * (1 + 0.25f * y * y);
        const bool cap = fabsf(u - 0.5f) < 0.17f && ((v > 0.10f && v < 0.17f) || (v > 0.75f && v < 0.82f)), tail = fabsf(u - 0.5f) < 0.035f && v >= 0.82f && v < 0.99f;
        if (cap || tail) {
            o[0] = o[1] = o[2] = cap ? 0.42f : 0.62f, o[3] = 1;
            return;
        }
        if (r < 1 && v > 0.12f && v < 0.80f) {
            // (lit from inside: its paper brightest over the flame, darker to its sides, a wire round it every so often)
            const float rib = powf(fabsf(cosf(TAU / 2 * (v - 0.12f) / 0.68f * 8)), 12), glow = 1.06f - 0.55f * x * x - 0.30f * (y - 0.25f) * (y - 0.25f);
            o[0] = o[1] = o[2] = unit(glow * (1 - 0.35f * rib)), o[3] = 1;
        }
    } else if (k == BALL) {
        const float x = (u - 0.5f) / 0.47f, y = (0.5f - v) / 0.47f, r = x * x + y * y;
        if (r >= 1)
            return;
        const float z = sqrtf(1 - r);
        // (its six panels, seen a little from over its pole)
        const float py = y * 0.80f + z * 0.60f, pz = z * 0.80f - y * 0.60f, an = atan2f(pz, x) / TAU + 1;
        static const float panel[6][3] = {{0.96f, 0.95f, 0.92f}, {0.90f, 0.14f, 0.12f}, {0.96f, 0.95f, 0.92f}, {0.12f, 0.36f, 0.86f}, {0.96f, 0.95f, 0.92f}, {0.98f, 0.76f, 0.10f}};
        const float * c = py > 0.965f ? panel[0] : panel[(int)(an * 6) % 6];
        const float lit = 0.50f + 0.50f * unit(0.35f * -x + 0.70f * y + 0.62f * z), shine = powf(unit(-0.35f * x + 0.55f * y + 0.76f * z), 30) * 0.5f;
        for (int i = 0; i < 3; i++)
            o[i] = unit(c[i] * lit + shine);
        o[3] = 1;
    } else if (k == VINYL) {
        const float x = (u - 0.5f) / 0.47f, y = (v - 0.5f) / 0.47f, r = sqrtf(x * x + y * y);
        if (r >= 1 || r < 0.035f)
            return;
        // (its label takes the colour it's drawn in; the rest is black, with the light in its grooves, two shines across it)
        const float an = atan2f(y, x), shine = powf(fabsf(cosf(an - 0.6f)), 14) * 0.42f, groove = 0.05f + 0.035f * cosf(r * 95);
        const bool label = r < 0.36f, ring = r > 0.30f && r < 0.33f, mark = label && y > 0.10f && y < 0.17f && fabsf(x) < 0.17f;
        o[0] = o[1] = o[2] = label ? ring || mark ? 0.25f : 0.95f : unit(groove + shine), o[3] = 1;
    } else if (k == MIRROR) {
        // (little mirrors in rows, each showing another bit of the room)
        const float x = (u - 0.5f) / 0.47f, y = (0.5f - v) / 0.47f, r = x * x + y * y;
        if (r >= 1)
            return;
        const float z = sqrtf(1 - r), lat = asinf(y) / 1.5708f * 7, lon = atan2f(x, z) / 1.5708f * 7, a = lat - floorf(lat), b = lon - floorf(lon);
        const float bit = rnd(mix((uint32_t)((int)floorf(lat) * 57 + (int)floorf(lon) * 131 + 9000)), 1), gap = a < 0.10f || b < 0.10f ? 0.35f : 1;
        o[0] = o[1] = o[2] = unit((0.16f + 0.80f * bit * bit) * (0.45f + 0.55f * z) * gap), o[3] = 1;
    } else if (k == DRONE) {
        // (from the side: its body, an arm to either side and a rotor turning over the end of each)
        const float x = fabsf(u - 0.5f), y = v - 0.52f, bx = x / 0.15f, by = y / 0.10f;
        const bool body = bx * bx + by * by < 1, arm = x < 0.40f && fabsf(y + 0.03f) < 0.020f, mast = fabsf(x - 0.37f) < 0.016f && y > -0.13f && y < 0;
        const float rx = (x - 0.37f) / 0.125f, ry = (y + 0.14f) / 0.020f;
        if (body || arm || mast)
            o[0] = o[1] = 0.20f - 0.5f * y, o[2] = o[0] + 0.03f, o[3] = 1;
        else if (rx * rx + ry * ry < 1)
            o[0] = o[1] = o[2] = 0.5f, o[3] = 0.55f;
    } else {
        const float x = (u - 0.5f) / 0.36f, y = (v - 0.44f) / 0.42f, r = x * x + y * y * (y > 0 ? 1.15f : 1);
        if (r < 1) {
            const float z = sqrtf(1 - r);
            o[0] = o[1] = o[2] = unit(0.62f + 0.38f * z + 0.6f * powf(unit(-0.42f * x - 0.50f * y + 0.75f * z), 22)), o[3] = 0.94f;
        } else if (v > 0.84f && v < 0.90f && fabsf(u - 0.5f) < (v - 0.82f) * 0.6f)
            o[0] = o[1] = o[2] = 0.7f, o[3] = 1;
    }
}

static bool art_make(void)
{
    if (art)
        return true;
    uint8_t * px = calloc(ACROSS * DOWN, 4);
    if (!px)
        return false;
    for (int k = 0; k < CELLS; k++) {
        const int x0 = k % (ACROSS / CELL) * CELL, y0 = k / (ACROSS / CELL) * CELL;
        for (int y = 1; y < CELL - 1; y++)
            for (int x = 1; x < CELL - 1; x++) {
                // (four looks at each dot: its edges are smooth)
                float sum[4] = {0};
                for (int s = 0; s < 4; s++) {
                    float o[4];
                    art_at(k, (x - 1 + 0.25f + 0.5f * (s & 1)) / (CELL - 2), (y - 1 + 0.25f + 0.5f * (s >> 1)) / (CELL - 2), o);
                    for (int c = 0; c < 3; c++)
                        sum[c] += o[c] * o[3];
                    sum[3] += o[3];
                }
                uint8_t * o = px + ((y0 + y) * ACROSS + x0 + x) * 4;
                for (int c = 0; c < 3; c++)
                    o[c] = (uint8_t)(255 * unit(sum[3] > 0 ? sum[c] / sum[3] : 1));
                o[3] = (uint8_t)(255 * unit(sum[3] / 4));
            }
        cell[k] = (Sprite){NULL, (x0 + 1.0f) / ACROSS, (y0 + 1.0f) / DOWN, (x0 + CELL - 1.0f) / ACROSS, (y0 + CELL - 1.0f) / DOWN, CELL - 2, CELL - 2};
    }
    art = tex_rgba(px, ACROSS, DOWN, TEX_MIPMAP);
    free(px);
    for (int k = 0; k < CELLS; k++)
        cell[k].tex = art;
    return art != NULL;
}

void ambient_free(void)
{
    if (art)
        tex_free(art);
    art = NULL;
}

// ----------------------------------------------------------------------------------------------------- what there is

// Dust, turning over in the light: the show's colour, brighter where a lamp's on it
static void motes(int n, const float lo[3], const float hi[3], float size, float k, float rise, const float tint[3])
{
    n = some(n);
    const float span = hi[1] - lo[1];
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 7919u + 17u);
        const float w = 0.10f + 0.22f * rnd(h, 1), ph = rnd(h, 2) * TAU, up = fmodf(rnd(h, 3) * span + T * rise * (0.4f + rnd(h, 4)) + span * 64, span);
        const float p[3] = {lo[0] + (hi[0] - lo[0]) * rnd(h, 5) + 0.7f * sinf(T * w + ph), lo[1] + up + 0.12f * sinf(T * w * 2.3f + ph * 2), lo[2] + (hi[2] - lo[2]) * rnd(h, 6) + 0.6f * cosf(T * w * 0.8f + ph)};
        const float turn = 0.45f + 0.55f * (0.5f + 0.5f * sinf(T * (0.7f + 1.8f * rnd(h, 7)) + ph * 3)), ends = unit(up / 0.5f) * unit((span - up) / 0.5f);
        const float a = k * turn * ends * nearby(p) * (0.5f + 0.5f * rnd(h, 8));
        if (a < 0.02f)
            continue;
        const float r = size * (0.6f + 0.9f * rnd(h, 9));
        face(p, r, r, 0, F->dot, ink(tint, a));
    }
    send(F->dot, true);
}

// Sparks off a fire, from each of these places: up in a wandering line, white hot to a dull red
static void embers(const float (*from)[3], int fires, int each, float high, float spread, float size)
{
    each = some(each);
    for (int k = 0; k < fires; k++)
        for (int i = 0; i < each; i++) {
            const uint32_t h = mix((uint32_t)(k * 97 + i) * 5281u + 3u);
            const float life = 2.6f + 2.8f * rnd(h, 1), u = fmodf(T / life + rnd(h, 2), 1), ph = rnd(h, 3) * TAU;
            const uint32_t turn = mix(h + (uint32_t)(int)(T / life + rnd(h, 2)) * 31u);
            const float gone = 1 - u, a = unit(u * 12) * gone * (0.65f + 0.35f * sinf(T * (9 + 9 * rnd(h, 4)) + ph));
            const float p[3] = {from[k][0] + (rnd(turn, 1) - 0.5f) * 0.3f + spread * u * (sinf(u * 7 + ph) * 0.4f + (rnd(turn, 2) - 0.5f) * 2), from[k][1] + high * (1 - (1 - u) * (1 - u)) * (0.6f + 0.5f * rnd(turn, 3)),
                                from[k][2] + (rnd(turn, 4) - 0.5f) * 0.3f + spread * u * (cosf(u * 6 + ph) * 0.4f + (rnd(turn, 5) - 0.5f) * 2)};
            const float r = size * (0.030f + 0.022f * rnd(h, 5));
            face(p, r, r * 1.5f, 0, F->dot, ink3(1, 0.42f + 0.45f * gone, 0.10f + 0.45f * gone * gone, a * nearby(p)));
        }
    send(F->dot, true);
}

// Moths round the lamps over the stage: quick loops, pale as they cross the light
static void moths(int lamps, int each, float high)
{
    const StagePlace * g = F->at;
    each = some(each);
    for (int k = 0; k < lamps; k++)
        for (int i = 0; i < each; i++) {
            const uint32_t h = mix((uint32_t)(k * 43 + i) * 6151u + 29u);
            const float w = 2.4f + 1.8f * rnd(h, 1), ph = rnd(h, 2) * TAU, r = 0.18f + 0.40f * rnd(h, 3), x = lamps > 1 ? (float)k / (lamps - 1) * 2 - 1 : 0;
            const float p[3] = {g->mid[0] + x * (g->half + 0.8f) + r * cosf(T * w + ph) + 0.12f * sinf(T * w * 2.9f + ph), g->mark[1][1] + high + 0.20f * sinf(T * w * 1.7f + ph * 2) + 0.10f * sinf(T * 9 + ph),
                                g->mark[1][2] - 0.6f + r * sinf(T * w + ph)};
            const float beat = 0.45f + 0.55f * fabsf(sinf(T * 23 + ph)), a = (0.35f + 0.45f * unit(0.5f + 0.6f * sinf(T * w + ph))) * nearby(p);
            face(p, 0.030f * beat, 0.022f, ph + T * 2, F->dot, ink3(1, 0.93f, 0.78f, a));
        }
    send(F->dot, true);
}

// A flock round a place: each on a ring of its own, beating its wings and gliding by turns, banked into its turn
static void flock(int n, int wing, const float mid[3], float wide, float tall, float speed, float size, const float tint[3], float a)
{
    n = some(n);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 3571u + (uint32_t)wing * 7u + 41u);
        const float r = wide * (0.45f + 0.75f * rnd(h, 1)), way = rnd(h, 2) < 0.75f ? 1 : -1, an = way * T * speed / r + rnd(h, 3) * TAU, ph = rnd(h, 4) * TAU, oval = 0.6f + 0.4f * rnd(h, 5);
        const float jit = wing == BAT ? 0.7f : 0.15f;
        const float p[3] = {mid[0] + r * cosf(an) + jit * sinf(T * 2.3f + ph), mid[1] + tall * (rnd(h, 6) - 0.5f) + tall * 0.16f * sinf(T * 0.45f + ph) + jit * 0.6f * sinf(T * 3.1f + ph * 2), mid[2] + r * oval * sinf(an)};
        if (away(p) < 2)
            continue;
        float fw[3] = {-way * sinf(an), 0.10f * cosf(T * 0.45f + ph), way * oval * cosf(an)};
        const float fl = sqrtf(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
        for (int c = 0; c < 3; c++)
            fw[c] /= fl;
        const float glide = wing == BAT ? 0 : unit(1.6f * sinf(T * (0.35f + 0.2f * rnd(h, 7)) + ph)), beat = sinf(T * (wing == BAT ? 17 + 5 * rnd(h, 8) : 8 + 2 * rnd(h, 8)) + ph);
        const float flap = (wing == BAT ? 0.85f : 0.62f) * beat * (1 - glide) + 0.14f, bank = 0.30f * way, sz = size * (0.8f + 0.4f * rnd(h, 9));
        for (int side = -1; side <= 1; side += 2) {
            // (out to its side and up or down with the beat; the wing's own width along the way it flies)
            const float up = sinf(flap + side * bank), out = cosf(flap + side * bank) * side, sx = -fw[2], sz_ = fw[0];
            const float tip[3] = {sx * out * sz * 0.5f, up * sz * 0.5f, sz_ * out * sz * 0.5f}, along[3] = {fw[0] * sz * 0.27f, fw[1] * sz * 0.27f, fw[2] * sz * 0.27f};
            const float c[3] = {p[0] + tip[0], p[1] + tip[1], p[2] + tip[2]};
            put(c, tip, along, &cell[wing], ink(tint, a));
        }
    }
    send(&cell[wing], false);
}

// Paper lanterns on a line between two places, sagging, swinging each in its own time; going up and down with the boat they're on, their light on what's behind them and long in the water
typedef struct { float a[3], b[3], sag, size; int n; uint8_t tone; } LanternLine;
static const float lantern_tone[3][3] = {{1, 0.24f, 0.13f}, {1, 0.55f, 0.16f}, {1, 0.80f, 0.42f}};

static void lanterns(const Venue3D * v, const LanternLine * line, int lines, float water, float loud)
{
    static struct { float p[3], turn, size; uint8_t tone; } at[48];
    int n = 0;
    for (int k = 0; k < lines; k++) {
        const LanternLine * s = &line[k];
        const float half[3] = {(s->a[0] + s->b[0]) / 2, (s->a[1] + s->b[1]) / 2, (s->a[2] + s->b[2]) / 2};
        const int boat = venue3d_afloat(v, half);
        for (int i = 0; i < s->n && n < 48; i++, n++) {
            const float u = s->n > 1 ? (float)i / (s->n - 1) : 0, sway = 0.10f * sinf(T * 1.1f + i * 0.9f + k * 2) + 0.05f * sinf(T * 1.9f + i * 1.7f);
            const float p[3] = {s->a[0] + (s->b[0] - s->a[0]) * u + sway * 0.2f, s->a[1] + (s->b[1] - s->a[1]) * u - s->sag * 4 * u * (1 - u) - s->size, s->a[2] + (s->b[2] - s->a[2]) * u + sway * 0.2f};
            venue3d_aboard(v, boat, p, at[n].p);
            at[n].turn = sway, at[n].size = s->size, at[n].tone = (uint8_t)((s->tone + i) % 3);
        }
    }
    for (int i = 0; i < n; i++) {
        const float * c = lantern_tone[at[i].tone], lit = 0.90f + 0.08f * sinf(T * 7.3f + i * 2.1f) + 0.10f * loud, near_ = unit((away(at[i].p) - 0.6f) / 0.8f);
        face(at[i].p, at[i].size * 0.92f, at[i].size * 1.1f, at[i].turn, &cell[LANTERN], ink3(c[0] * lit, c[1] * lit * 1.15f, c[2] * lit * 1.2f, near_));
    }
    send(&cell[LANTERN], false);
    for (int i = 0; i < n; i++) {
        const float * c = lantern_tone[at[i].tone], * p = at[i].p, flick = 0.88f + 0.12f * sinf(T * 7.3f + i * 2.1f), near_ = nearby(p);
        face(p, at[i].size * 2.6f, at[i].size * 2.6f, 0, F->dot, ink(c, 0.42f * flick * near_));
        // (on the hull under it, and on whoever's there)
        const float low[3] = {p[0] + L.b[0] * at[i].size * 3, p[1] - at[i].size * 4.5f, p[2] + L.b[2] * at[i].size * 3};
        face(low, at[i].size * 5, at[i].size * 6, 0, F->dot, ink(c, 0.20f * flick * near_));
        // in the water: where the lens sees it, a streak along the line of sight, broken by the ripples
        const float up = L.eye[1] - water, hang = p[1] - water;
        if (up < 0.3f || hang < 0.1f)
            continue;
        const float k = up / (up + hang), dx = p[0] - L.eye[0], dz = p[2] - L.eye[2], d = sqrtf(dx * dx + dz * dz) + 1e-3f;
        for (int j = 0; j < (F->small ? 1 : 3); j++) {
            const float along = d * k + (j - 1) * 0.55f + 0.22f * sinf(T * (2.1f + j * 0.7f) + i * 1.3f + j * 2), wide = at[i].size * (0.55f + 0.30f * sinf(T * (3.2f + j) + i + j * 1.9f));
            const float q[3] = {L.eye[0] + dx / d * along, water + 0.03f, L.eye[2] + dz / d * along}, ax[3] = {-dz / d * wide, 0, dx / d * wide}, by[3] = {dx / d * 0.34f, 0, dz / d * 0.34f};
            put(q, ax, by, F->dot, ink(c, 0.40f * flick * (j == 1 ? 1 : 0.7f)));
        }
    }
    send(F->dot, true);
}

// Bulbs: on a wire between two places, or round a ride's edge (lying down, or standing as a wheel does), lit three by three in turn on the song's half beats
static double beats;
static const float bulb_warm[3] = {1, 0.80f, 0.46f}, bulb_tone[4][3] = {{1, 0.30f, 0.20f}, {1, 0.80f, 0.30f}, {0.35f, 0.75f, 1}, {0.45f, 1, 0.45f}};

static void bulb(const float p[3], float size, const float c[3], int i, float run)
{
    const float at = (float)fmod(beats * run, 3), off = fabsf((float)(i % 3) - at), d = off > 1.5f ? 3 - off : off, on = run > 0 ? 0.42f + 0.58f * unit(1.35f - d * 1.35f) : 0.90f, near_ = nearby(p);
    face(p, size * 5.5f, size * 5.5f, 0, F->dot, ink(c, 0.40f * on * near_));
    face(p, size, size, 0, F->dot, ink3(0.55f + 0.45f * c[0], 0.55f + 0.45f * c[1], 0.45f + 0.55f * c[2], 1.0f * on * near_));
}

static void bulb_line(const float a[3], const float b[3], float sag, int n)
{
    // (its wire first: a dark thread against whatever's lit behind it)
    for (int pass = F->small ? 1 : 0; pass < 2; pass++) {
        float was[3] = {0};
        for (int i = 0; i < n; i++) {
            const float u = (float)i / (n - 1), sway = 0.05f * sinf(T * 0.9f + u * 5) * sinf(u * TAU / 2);
            const float p[3] = {a[0] + (b[0] - a[0]) * u + sway, a[1] + (b[1] - a[1]) * u - sag * 4 * u * (1 - u), a[2] + (b[2] - a[2]) * u};
            if (pass)
                bulb(p, 0.05f, bulb_warm, i, 0.5f);
            else if (i) {
                const float m[3] = {(p[0] + was[0]) / 2, (p[1] + was[1]) / 2 + 0.04f, (p[2] + was[2]) / 2}, h[3] = {(p[0] - was[0]) / 2, (p[1] - was[1]) / 2, (p[2] - was[2]) / 2}, up[3] = {0, 0.007f + 0.0006f * fmaxf(0, away(m)), 0};
                put(m, h, up, F->dot, ink3(0.02f, 0.02f, 0.02f, 0.9f));
            }
            memcpy(was, p, sizeof(was));
        }
        send(F->dot, pass);
    }
}

static void bulb_ring(const float mid[3], float r, bool standing, int n, float size, bool tones, float run)
{
    n = F->small ? n / 2 : n;
    for (int i = 0; i < n; i++) {
        const float an = (float)i / n * TAU, x = r * cosf(an), y = r * sinf(an), p[3] = {mid[0] + x, mid[1] + (standing ? y : 0), mid[2] + (standing ? 0 : y)};
        bulb(p, size, tones ? bulb_tone[i / 3 % 4] : bulb_warm, i, run);
    }
    send(F->dot, true);
}

// Lanterns let go over the city, one after another: up, slowly, and away
static void sky_lanterns(int n, const float lo[3], const float hi[3], float size)
{
    n = some(n);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const uint32_t h = mix((uint32_t)i * 2503u + 13u);
            const float life = 70 + 45 * rnd(h, 1), run = T / life + rnd(h, 2), u = run - floorf(run);
            const uint32_t turn = mix(h + (uint32_t)(int)run * 71u);
            const float p[3] = {lo[0] + (hi[0] - lo[0]) * rnd(turn, 3) + 5 * u + 1.2f * sinf(T * 0.21f + rnd(h, 4) * TAU), lo[1] + (hi[1] - lo[1]) * u, lo[2] + (hi[2] - lo[2]) * rnd(turn, 5)};
            const float a = unit(u * 12) * unit((1 - u) * 5), flick = 0.86f + 0.14f * sinf(T * (5 + 3 * rnd(h, 6)) + i), r = size * (0.8f + 0.4f * rnd(h, 7));
            if (pass)
                face(p, r * 2.4f, r * 2.4f, 0, F->dot, ink3(1, 0.56f, 0.20f, 0.40f * a * flick));
            else
                face(p, r * 0.80f, r, 0.08f * sinf(T * 0.7f + i), &cell[LANTERN], ink3(flick, 0.72f * flick, 0.36f * flick, a));
        }
        send(pass ? F->dot : &cell[LANTERN], pass);
    }
}

// Beams swept over a city from its roofs, in the show's colours, up on the beat
static void city_beams(const float (*from)[3], int n, float length, float pulse, float loud)
{
    const Sprite mid = {F->dot->tex, (F->dot->u0 + F->dot->u1) / 2, F->dot->v0, (F->dot->u0 + F->dot->u1) / 2, F->dot->v1, 1, 1};
    static const float own[4][3] = {{0.45f, 0.70f, 1}, {1, 0.45f, 0.75f}, {0.50f, 1, 0.80f}, {0.95f, 0.88f, 0.70f}};
    for (int i = 0; i < n; i++) {
        const float an = 0.55f * sinf(T * (0.17f + 0.05f * (i % 3)) + i * 1.9f) + 0.12f * sinf(T * 0.41f + i), dir[3] = {sinf(an), cosf(an), 0.12f * sinf(T * 0.13f + i)};
        const float side[3] = {L.b[1] * dir[2] - L.b[2] * dir[1], L.b[2] * dir[0] - L.b[0] * dir[2], L.b[0] * dir[1] - L.b[1] * dir[0]};
        const float sl = sqrtf(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]) + 1e-4f, w0 = 0.7f, w1 = length * 0.036f, * c = own[i % 4];
        float q[4][3];
        for (int k = 0; k < 3; k++) {
            const float s = side[k] / sl;
            q[0][k] = from[i][k] + s * w0, q[1][k] = from[i][k] + dir[k] * length + s * w1, q[2][k] = from[i][k] + dir[k] * length - s * w1, q[3][k] = from[i][k] - s * w0;
        }
        const float a = (0.44f + 0.16f * loud + (F->calm ? 0.05f : 0.18f) * pulse) * (0.75f + 0.25f * sinf(T * 0.33f + i * 2.2f));
        const float tint[3] = {c[0] * 0.55f + 0.45f * F->air[0], c[1] * 0.55f + 0.45f * F->air[1], c[2] * 0.55f + 0.45f * F->air[2]};
        const uint32_t foot = ink(tint, a), end = ink(tint, 0), cc[4] = {foot, end, end, foot};
        quad((const float (*)[3])q, &mid, cc);
    }
    send(&mid, true);
}

// Steam or mist: slow soft clouds, each swelling and thinning as it goes
static void clouds(const float (*from)[3], int vents, int each, float life, float rise, float drift, float r0, float r1, const float tint[3], float k)
{
    each = some(each);
    for (int j = 0; j < vents; j++)
        for (int i = 0; i < each; i++) {
            const uint32_t h = mix((uint32_t)(j * 61 + i) * 3307u + 19u);
            const float run = T / life + (i + 0.4f * rnd(h, 1)) / each, u = run - floorf(run);
            const uint32_t turn = mix(h + (uint32_t)(int)run * 53u);
            const float p[3] = {from[j][0] + drift * u + (rnd(turn, 1) - 0.5f) * r1 * 0.8f * u, from[j][1] + rise * u + r0 * 0.4f, from[j][2] + (rnd(turn, 2) - 0.5f) * r1 * 0.8f * u};
            const float r = r0 + (r1 - r0) * sqrtf(u), a = k * unit(u * 6) * (1 - u) * (1 - u * 0.4f) * unit((away(p) - 1.5f) / 3);
            if (a > 0.01f)
                face(p, r, r * (0.75f + 0.2f * rnd(turn, 3)), rnd(turn, 4) * TAU + u * (rnd(turn, 5) - 0.5f) * 1.5f, F->smoke, ink(tint, a));
        }
    send(F->smoke, false);
}

// how much of the fun has gone out of the crowd (0..1): a ball going round over people who were booing said they weren't
static float sour;
void ambient_mood(bool turned, float steps)
{
    sour += ((turned ? 1 : 0) - sour) * (1 - powf(turned ? 0.97f : 0.985f, steps));
}

// Balls kept up over the crowd: from hands to hands, turning
static void balls(int n, float size)
{
    const StagePlace * g = F->at;
    if (sour > 0.97f)
        return;
    for (int b = 0; b < n; b++) {
        const float hop = 1.55f + 0.2f * b, run = T / hop + b * 0.37f, u = run - floorf(run);
        const int k = (int)floorf(run);
        float at[2][3];
        for (int e = 0; e < 2; e++) {
            const uint32_t h = mix((uint32_t)(k + e) * 911u + (uint32_t)b * 77u);
            const float w = (k + e) * 0.55f + b * 2.4f;
            at[e][0] = g->mid[0] + (b & 1 ? 3.2f : -3.2f) + 3.4f * sinf(w) + 0.9f * (rnd(h, 1) - 0.5f), at[e][1] = g->low + 2.05f, at[e][2] = g->edge + 4.6f + 2.2f * cosf(w * 0.8f) + 0.8f * (rnd(h, 2) - 0.5f);
        }
        const float high = 1.5f + 1.3f * rnd(mix((uint32_t)k * 37u + (uint32_t)b), 3);
        const float p[3] = {at[0][0] + (at[1][0] - at[0][0]) * u, at[0][1] + 4 * high * u * (1 - u), at[0][2] + (at[1][2] - at[0][2]) * u};
        const float lit = 0.42f + 0.58f * unit((F->air[0] + F->air[1] + F->air[2]) / 3);
        face(p, size, size, T * (1.3f + 0.5f * b) * (b & 1 ? -1 : 1), &cell[BALL], ink3(lit * (0.6f + 0.4f * F->air[0]), lit * (0.6f + 0.4f * F->air[1]), lit * (0.6f + 0.4f * F->air[2]), unit((away(p) - 1.9f) / 1.3f) * (1 - sour)));     // (gone before it's a third of the picture)
    }
    send(&cell[BALL], false);
}

// A balloon somebody lets go of now and then: up out of the crowd, swinging on its string
static void balloons(int n, float every)
{
    static const float tone[5][3] = {{0.95f, 0.16f, 0.16f}, {0.16f, 0.46f, 0.95f}, {0.98f, 0.78f, 0.12f}, {0.22f, 0.78f, 0.30f}, {0.92f, 0.36f, 0.82f}};
    const StagePlace * g = F->at;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const float life = every * n, run = T / life + (float)i / n, u = run - floorf(run), age = u * life;
            const uint32_t h = mix((uint32_t)(int)floorf(run) * 401u + (uint32_t)i * 57u + 5u);
            const float rise = 1.15f * age + 0.012f * age * age, sway = 0.35f * sinf(age * 0.9f + rnd(h, 1) * TAU);
            const float p[3] = {g->mid[0] + (rnd(h, 2) * 2 - 1) * 9 + 0.10f * age + sway, g->low + 2.0f + rise, g->edge + 4 + 8 * rnd(h, 3) + 0.05f * age}, a = unit((life - age) / 3) * unit((away(p) - 1) / 1.5f);
            const float * c = tone[mix(h) % 5], lit = 0.55f + 0.45f * unit(F->air[0] * 0.33f + F->air[1] * 0.33f + F->air[2] * 0.33f);
            if (pass)
                face(p, 0.17f, 0.17f, -0.25f * cosf(age * 0.9f + rnd(h, 1) * TAU) * 0.35f, &cell[BALLOON], ink3(c[0] * lit, c[1] * lit, c[2] * lit, a));
            else {
                const float s[3] = {p[0], p[1] - 0.50f, p[2]};
                face(s, 0.006f + 0.0007f * fmaxf(0, away(p)), 0.36f, 0.06f * sinf(age * 1.3f), F->dot, ink3(0.8f, 0.8f, 0.8f, a * 0.8f));
            }
        }
        send(pass ? &cell[BALLOON] : F->dot, false);
    }
}

// A shaft of light from a place, along dir (a unit): bright where it starts, gone at its end
static void ray(const float from[3], const float dir[3], float length, float w0, float w1, const Sprite * s, const float c[3], float a)
{
    float side[3] = {L.b[1] * dir[2] - L.b[2] * dir[1], L.b[2] * dir[0] - L.b[0] * dir[2], L.b[0] * dir[1] - L.b[1] * dir[0]}, q[4][3];
    const float sl = sqrtf(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]);
    if (sl < 0.05f || a < 0.01f)
        return;                         // (looked at along its length)
    for (int k = 0; k < 3; k++) {
        const float n = side[k] / sl, end = from[k] + dir[k] * length;
        q[0][k] = from[k] + n * w0, q[1][k] = end + n * w1, q[2][k] = end - n * w1, q[3][k] = from[k] - n * w0;
    }
    const uint32_t foot = ink(c, a), out = ink(c, 0), cc[4] = {foot, out, out, foot};
    quad((const float (*)[3])q, s, cc);
}

static Sprite dot_middle(void)
{
    const float u = (F->dot->u0 + F->dot->u1) / 2;
    return (Sprite){F->dot->tex, u, F->dot->v0, u, F->dot->v1, 1, 1};
}

// Drones on patrol over the crowd, in a ring: their rotors a blur, a searchlight going over the heads below, a red light that blinks
static void drones(int n, float pulse)
{
    const StagePlace * g = F->at;
    const Sprite mid = dot_middle();
    float at[6][3];
    n = F->small ? 2 : n > 6 ? 6 : n;
    for (int i = 0; i < n; i++) {
        const float an = T * 0.16f + i * TAU / n + 0.25f * sinf(T * 0.23f + i * 1.7f), ph = i * 2.1f;
        at[i][0] = g->mid[0] + (g->half + 3.0f) * cosf(an), at[i][1] = g->mark[1][1] + 4.1f + 0.5f * (i & 1) + 0.16f * sinf(T * 1.1f + ph) + 0.05f * sinf(T * 3.7f + ph), at[i][2] = g->edge + 6.0f + 4.0f * sinf(an);
        face(at[i], 0.52f, 0.52f, 0.10f * sinf(T * 0.8f + ph), &cell[DRONE], ink3(0.55f + 0.45f * F->air[0], 0.55f + 0.45f * F->air[1], 0.60f + 0.40f * F->air[2], unit((away(at[i]) - 1.6f) / 1.5f)));
    }
    send(&cell[DRONE], false);
    static const float white[3] = {0.62f, 0.88f, 1};
    for (int i = 0; i < n; i++) {
        const float sx = 0.42f * sinf(T * 0.55f + i * 2.4f), sz = 0.34f * cosf(T * 0.43f + i * 1.3f), l = 1 / sqrtf(1 + sx * sx + sz * sz), dir[3] = {sx * l, -l, sz * l};
        const float eye[3] = {at[i][0], at[i][1] - 0.07f, at[i][2]};
        ray(eye, dir, 5.6f, 0.05f, 1.15f, &mid, white, (0.34f + (F->calm ? 0.03f : 0.10f) * pulse) * nearby(eye));
    }
    send(&mid, true);
    for (int i = 0; i < n; i++) {
        const float eye[3] = {at[i][0], at[i][1] - 0.07f, at[i][2]}, back[3] = {at[i][0] - 0.16f * L.r[0], at[i][1] + 0.03f, at[i][2] - 0.16f * L.r[2]}, u = T * 0.9f + i * 0.37f, on = unit(1 - fabsf(u - floorf(u) - 0.12f) * 9);
        face(eye, 0.20f, 0.20f, 0, F->dot, ink(white, 0.85f * nearby(eye)));
        if (on > 0)
            face(back, 0.22f, 0.22f, 0, F->dot, ink3(1, 0.10f, 0.06f, on * nearby(back)));
    }
    send(F->dot, true);
}

// A mirror ball on its wire, turning: a spray of thin beams through the smoke, and a glint here and there on it
static void mirror_ball(const float p[3], float r, float loud)
{
    const Sprite mid = dot_middle();
    const float wire[3] = {p[0], p[1] + r + 1.5f, p[2]}, half[3] = {L.r[0] * 0.008f, 0, L.r[2] * 0.008f}, up[3] = {0, 1.5f, 0};
    put(wire, half, up, F->dot, ink3(0.02f, 0.02f, 0.02f, 0.9f));
    send(F->dot, false);
    const float lit = 0.45f + 0.55f * unit((F->air[0] + F->air[1] + F->air[2]) / 3);
    face(p, r, r, 0, &cell[MIRROR], ink3(lit * (0.5f + 0.5f * F->air[0]), lit * (0.5f + 0.5f * F->air[1]), lit * (0.5f + 0.5f * F->air[2]), nearby(p)));
    send(&cell[MIRROR], false);
    const int n = some(34);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            // (spread evenly over the lower part of it, turning with it)
            const float y = 0.25f - 1.10f * (i + 0.5f) / n, out = sqrtf(1 - y * y), an = i * 2.39996f + T * 0.32f, dir[3] = {out * cosf(an), y, out * sinf(an)};
            const float c[3] = {0.45f + 0.55f * F->air[0], 0.45f + 0.55f * F->air[1], 0.45f + 0.55f * F->air[2]}, k = 0.5f + 0.5f * sinf(T * 0.9f + i * 4.1f);
            if (!pass) {
                const float from[3] = {p[0] + dir[0] * r, p[1] + dir[1] * r, p[2] + dir[2] * r};
                ray(from, dir, 7.5f, 0.012f, 0.10f, &mid, c, (0.13f + 0.12f * k) * (0.6f + 0.4f * loud));
            } else if (dir[0] * L.b[0] + dir[1] * L.b[1] + dir[2] * L.b[2] > 0.72f) {
                const float on[3] = {p[0] + dir[0] * r * 1.04f, p[1] + dir[1] * r * 1.04f, p[2] + dir[2] * r * 1.04f};
                const float wink = k * k * k * k * k * k;           // (one or two at a time: all of them, and it was a white blob)
                face(on, r * (0.16f + 0.34f * wink), r * (0.16f + 0.34f * wink), 0, F->dot, ink3(1, 1, 1, wink * nearby(p)));
            }
        }
        send(pass ? F->dot : &mid, true);
    }
}

// Flyers somebody's thrown about: down over the crowd, turning over as they come
static void flyers(int n)
{
    static const float tone[4][3] = {{0.95f, 0.94f, 0.88f}, {0.98f, 0.84f, 0.25f}, {0.95f, 0.45f, 0.55f}, {0.45f, 0.85f, 0.90f}};
    const StagePlace * g = F->at;
    n = some(n);
    const float lit = 0.35f + 0.65f * unit((F->air[0] + F->air[1] + F->air[2]) / 3), high = g->mark[1][1] + 3.9f - g->low;
    for (int i = 0; i < n && F->paper; i++) {
        const uint32_t h = mix((uint32_t)i * 4409u + 23u);
        const float life = 7 + 5 * rnd(h, 1), run = T / life + rnd(h, 2), u = run - floorf(run), ph = rnd(h, 3) * TAU;
        const uint32_t turn = mix(h + (uint32_t)(int)floorf(run) * 67u);
        const float p[3] = {g->mid[0] + (rnd(turn, 1) * 2 - 1) * (g->half + 4) + 0.55f * sinf(T * 1.3f + ph), g->low + high * (1 - u) + 0.10f * sinf(T * 2.6f + ph * 2), g->edge + 1.5f + 7 * rnd(turn, 2) + 0.35f * cosf(T * 1.1f + ph)};
        const float th = T * (0.8f + 1.2f * rnd(h, 4)) + ph, tip = 1.25f * sinf(T * (2.0f + rnd(h, 5)) + ph), w = 0.085f, l = 0.115f, * c = tone[turn % 4];
        const float a[3] = {cosf(th) * w, 0, sinf(th) * w}, b[3] = {-sinf(th) * sinf(tip) * l, cosf(tip) * l, cosf(th) * sinf(tip) * l}, k = lit * (0.72f + 0.28f * fabsf(cosf(tip)));
        put(p, a, b, F->paper, ink3(c[0] * k, c[1] * k, c[2] * k, unit(u * 10) * unit((1 - u) * 8) * unit((away(p) - 1.3f) / 1.5f)));
    }
    if (F->paper)
        send(F->paper, false);
}

// and a record sent over the heads like a frisbee, every so often, one way and then the other
static void records(float every)
{
    static const float label[4][3] = {{1, 0.25f, 0.20f}, {1, 0.80f, 0.20f}, {0.35f, 0.75f, 1}, {0.55f, 1, 0.45f}};
    const StagePlace * g = F->at;
    const float run = T / every, age = (run - floorf(run)) * every, u = age / 2.3f;
    if (u >= 1 || sour > 0.97f)
        return;
    const int k = (int)floorf(run);
    const uint32_t h = mix((uint32_t)k * 733u + 11u);
    const float way = k & 1 ? -1 : 1, wide = g->half + 4.5f, lean = 0.35f * way, spin = T * 11, sz = 0.23f;
    const float p[3] = {g->mid[0] + way * wide * (2 * u - 1), g->low + 2.1f + 5.2f * u * (1 - u) + 0.3f * rnd(h, 1), g->edge + 3.5f + 3 * rnd(h, 2) + 1.2f * sinf(u * 3)};
    // (flat in the air, its far side up; turning about its middle)
    const float e[3] = {cosf(lean), sinf(lean), 0}, f[3] = {0, 0.34f, 0.94f}, cs = cosf(spin) * sz, sn = sinf(spin) * sz;
    float a[3], b[3];
    for (int i = 0; i < 3; i++)
        a[i] = e[i] * cs + f[i] * sn, b[i] = f[i] * cs - e[i] * sn;
    const float * c = label[h % 4], there = unit(u * 12) * unit((1 - u) * 12) * unit((away(p) - 1.3f) / 1.5f);
    // (black on a dark shop's nobody's to see: the light it catches, and a little of it left behind along its way)
    for (int i = 0; i < 7; i++) {
        const float w = fmaxf(0, u - 0.016f * i), q[3] = {g->mid[0] + way * wide * (2 * w - 1), p[1] + 5.2f * (w * (1 - w) - u * (1 - u)), g->edge + 3.5f + 3 * rnd(h, 2) + 1.2f * sinf(w * 3)};
        face(q, sz * (1.9f - 0.16f * i), sz * (1.1f - 0.10f * i), 0, F->dot, ink(c, there * (i ? 0.20f - 0.025f * i : 0.42f)));
    }
    send(F->dot, true);
    put(p, a, b, &cell[VINYL], ink3(0.35f + 0.65f * c[0], 0.35f + 0.65f * c[1], 0.35f + 0.65f * c[2], there));
    send(&cell[VINYL], false);
}

// What walks a place like this at night: pale lights that wander over the crowd, each with a tail of itself behind it, there for a while and gone
static void wisps(int n, const float tint[3])
{
    const StagePlace * g = F->at;
    const int tail = F->small ? 7 : 16;
    n = some(n);
    for (int i = 0; i < n; i++) {
        const float ph = i * 2.7f + 1, show = unit(1.6f * sinf(T * 0.13f + ph * 1.9f) + 0.75f);
        if (show < 0.02f)
            continue;
        for (int k = tail - 1; k >= 0; k--) {
            const float t = T - k * 0.11f, u = (float)k / tail;
            const float p[3] = {g->mid[0] + (g->half + 3.5f) * sinf(t * 0.11f + ph) + 0.55f * sinf(t * 0.7f + ph * 3), g->mark[1][1] + 2.6f + 0.9f * sinf(t * 0.27f + ph * 2) + 0.28f * sinf(t * 1.2f + ph),
                                g->edge + 4.0f + 4.2f * sinf(t * 0.09f + ph * 1.4f) + 0.35f * cosf(t * 0.8f + ph)};
            const float a = show * (1 - u) * (1 - u) * (0.85f + 0.15f * sinf(T * 7 + i * 2)) * nearby(p), r = 0.30f - 0.20f * u;
            face(p, r, r * (1 + 0.25f * u), 0, F->dot, ink(tint, 0.34f * a));
            if (!k)
                face(p, 0.11f, 0.13f, 0, F->dot, ink3(0.5f + 0.5f * tint[0], 0.5f + 0.5f * tint[1], 0.5f + 0.5f * tint[2], a));
        }
    }
    send(F->dot, true);
}

// Smoke lying in layers under a low roof, over the front of the stage and the first rows
static void haze(const float tint[3], float k, float up)
{
    const StagePlace * g = F->at;
    const float y = g->mark[1][1] + up, lie[4][3] = {{g->mid[0] - 6, y, g->edge + 3}, {g->mid[0] + 1, y + 0.4f, g->edge + 6}, {g->mid[0] + 3, y - 0.2f, g->edge + 1}, {g->mid[0] - 3, y + 0.2f, g->mark[1][2] - 1}};
    clouds(lie, 4, 6, 24, 0.25f, 2.8f, 0.8f, 2.4f, tint, k);
}

// ------------------------------------------------------------------------------------------------- venue by venue

static void air_begin(const StageFx * f, double beat)
{
    F = f, N = 0, beats = beat;
    T = (float)fmod(f->t + 400, 3600);          // (a song's seconds, kept where a float still tells a hundredth of one; from before its count-in)
    band3d_cam_axes(f->cam, L.r, L.u, L.b);
    const float d = f->cam->cam_dist > 0.5f ? f->cam->cam_dist : 0.5f;
    for (int i = 0; i < 3; i++)
        L.eye[i] = -f->cam->pos[i] + L.b[i] * d;
}

#include "starshow.inc"

// Lasers, from both sides of the back of the stage: out over the band's heads and the crowd's, as they're hung. They went down through the two of them, eighteen blue lines over whoever was playing, the same ones on
// every stage at the same time: one side's in the one colour now and the other's in the other, and a stage begins with a figure of its own
void ambient_lasers(const StageFx * f, double beat, float k, const float colour[3], const float other[3])
{
    if (!f || !f->dot || !f->at || k < 0.02f)
        return;
    air_begin(f, beat);
    const StagePlace * g = F->at;
    const Sprite mid = dot_middle();
    const int beams = F->small ? 4 : 8;
    const float hit = expf(-4 * (float)(beat - floor(beat))), b = (float)fmod(beat, 64), strong = k * (F->calm ? 0.55f : 0.55f + 0.45f * hit);
    const unsigned own = (unsigned)(int)(g->half * 130 + g->edge * 57 + 4000);
    const int way = ((int)floor(beat / 4) + (int)(own & 3)) & 3;        // (another figure every bar: a fan that sweeps, one that opens and shuts, a sheet that rises and falls, all of it crossed)
    const float turn = (float)(beat / 4 - floor(beat / 4)), in = fminf(1, fminf(turn, 1 - turn) * 9);      // (dark for a moment between two)
    const float high = g->mark[1][1] + 4.9f, back = g->mark[0][2] + 0.4f;
    float heads[2][3];
    for (int side = 0; side < 2; side++) {
        const float sg = side ? 1 : -1, from[3] = {g->mid[0] + sg * (g->half * 0.62f + 0.6f), high, back}, * in_ = side ? other : colour;
        memcpy(heads[side], from, sizeof(from));
        for (int i = 0; i < beams; i++) {
            const float u = (i - (beams - 1) / 2.0f) / (beams - 1);           // (-0.5 .. 0.5 across the fan)
            float pan, tilt;
            if (way == 0)
                pan = u * 1.1f - sg * (0.10f + 0.38f * sinf(b * 0.785398f)), tilt = 0.02f + 0.05f * fabsf(u);
            else if (way == 1)
                pan = u * (0.25f + 1.35f * fabsf(sinf(b * 0.785398f))) - sg * 0.18f, tilt = 0.14f - 0.22f * fabsf(u);
            else if (way == 2)
                pan = u * 1.5f - sg * 0.10f, tilt = 0.06f + 0.10f * sinf(b * 1.570796f + sg);
            else
                pan = u * 0.9f - sg * 0.42f, tilt = -0.02f + 0.20f * (i & 1) + 0.04f * sinf(b * 1.570796f);
            // (out over the crowd, towards +z)
            const float c = cosf(tilt), dir[3] = {sinf(pan) * c, sinf(tilt), cosf(pan) * c};
            ray(from, dir, 34, 0.018f, 0.050f, &mid, in_, 0.70f * strong * in);
            ray(from, dir, 34, 0.085f, 0.300f, &mid, in_, 0.15f * strong * in);
        }
    }
    send(&mid, true);
    for (int side = 0; side < 2; side++) {
        face(heads[side], 0.55f, 0.55f, 0, F->dot, ink(side ? other : colour, 0.65f * strong * in));
        face(heads[side], 0.16f, 0.16f, 0, F->dot, ink3(1, 1, 1, strong * in));
    }
    send(F->dot, true);
}

void ambient_draw(const StageFx * f, const Venue3D * v, const char * zone, double beat, float loud)
{
    if (!f || !f->dot || !f->at || !zone || !art_make())
        return;
    air_begin(f, beat);
    const float pulse = expf(-5 * (float)(beat - floor(beat)));
    const StagePlace * g = f->at;
    const float air[3] = {0.45f + 0.55f * f->air[0], 0.42f + 0.55f * f->air[1], 0.38f + 0.55f * f->air[2]};
    // round the stage, from a little over its floor to where the lamps are
    const float lo[3] = {g->mid[0] - g->half - 3.5f, g->mark[1][1] + 0.3f, g->mark[0][2] - 1.5f}, hi[3] = {g->mid[0] + g->half + 3.5f, g->mark[1][1] + 5.0f, g->edge + 4};

    if (!strcmp(zone, "harbor")) {
        static const LanternLine line[] = {
            {{-12.88f, 0.46f, 13.03f}, {-6.62f, 0.36f, 21.05f}, 0.14f, 0.19f, 9, 0},    // along the covered boat's roof, on the stage's side
            {{-15.54f, -0.80f, 3.13f}, {-11.65f, -1.55f, 3.75f}, 0.12f, 0.13f, 5, 0},   // the three sampans, from the pole at their stern
            {{19.75f, -0.85f, 5.44f}, {15.95f, -1.60f, 4.55f}, 0.12f, 0.13f, 5, 1},
            {{11.60f, -0.85f, 13.0f}, {9.30f, -1.60f, 9.9f}, 0.12f, 0.13f, 5, 2},
        };
        static const float roof[7][3] = {{-20, 22, 100}, {30, 24, 102}, {96, 26, 82}, {4, 18, 98}, {66, 24, 96}, {-62, 26, 84}, {114, 24, 52}};
        const float slo[3] = {-80, 6, 44}, shi[3] = {100, 44, 84};
        city_beams(roof, f->small ? 4 : 7, 85, pulse, loud);
        sky_lanterns(28, slo, shi, 1.05f);
        lanterns(v, line, 4, -3.45f, loud);
    } else if (!strcmp(zone, "bayou")) {
        // (a bar on stilts: its smoke lies in layers under the roof, and what comes in off the swamp goes round the lamps)
        const float lie[4][3] = {{g->mid[0] - 6, g->mark[1][1] + 2.9f, g->edge + 3}, {g->mid[0] + 1, g->mark[1][1] + 3.3f, g->edge + 6}, {g->mid[0] + 4, g->mark[1][1] + 2.7f, g->edge + 1}, {g->mid[0] - 3, g->mark[1][1] + 3.1f, g->mark[1][2]}};
        const float grey[3] = {0.62f * air[0], 0.60f * air[1], 0.56f * air[2]};
        clouds(lie, 4, 6, 24, 0.25f, 2.8f, 0.8f, 2.4f, grey, 0.075f);
        moths(4, 5, 3.3f);
        motes(80, lo, hi, 0.026f, 0.75f, 0.03f, air);
    } else if (!strcmp(zone, "castle")) {
        const float tower[3] = {g->mid[0] - 6, g->mark[1][1] + 9.5f, g->mark[0][2] - 6}, out[3] = {g->mid[0] + 9, g->mark[1][1] + 12, g->edge + 16};
        flock(13, BAT, tower, 9, 4, 7, 0.85f, (const float[3]){0.02f, 0.015f, 0.03f}, 0.96f);
        flock(9, BAT, out, 12, 5, 8, 0.9f, (const float[3]){0.02f, 0.015f, 0.03f}, 0.96f);
        static const float pyre[1][3] = {{2.65f, 1.2f, 20.0f}};         // (the bonfire in the middle of the crowd: a fire that size throws sparks over the walls)
        embers(pyre, 1, 90, 14, 5.0f, 4.0f);
        motes(56, lo, hi, 0.026f, 0.70f, 0.05f, air);
    } else if (!strcmp(zone, "goth") || !strcmp(zone, "cathedral")) {
        const float roof[3] = {g->mid[0], g->mark[1][1] + 6.4f, g->mark[1][2] + 3}, up[3] = {hi[0] + 1, g->mark[1][1] + 7, hi[2] + 3};
        motes(130, lo, up, 0.027f, 0.85f, 0.03f, air);
        flock(4, BAT, roof, 5, 1.4f, 5, 0.5f, (const float[3]){0.02f, 0.015f, 0.03f}, 0.95f);
        wisps(5, zone[0] == 'g' ? (const float[3]){0.50f, 0.68f, 1} : (const float[3]){0.42f, 1, 0.62f});
    } else if (!strcmp(zone, "fairgrounds")) {
        // (a fair with its lights on: over the crowd from the barn to the gate and to the ring, round the wheel, the cups and the ring's roof. Its rides stood in the dark)
        static const float wheel[3] = {-15.05f, 7.60f, -2.50f}, cups[3] = {-20.6f, -1.10f, 15.9f}, ring[3] = {15.1f, 4.98f, 20.6f};
        bulb_line((const float[3]){-5.2f, 4.05f, 4.7f}, (const float[3]){-14.2f, 5.05f, 23.6f}, 0.9f, 20);
        bulb_line((const float[3]){5.1f, 4.05f, 4.7f}, (const float[3]){10.6f, 4.95f, 15.8f}, 0.6f, 13);
        bulb_line((const float[3]){-10.8f, 5.05f, 26.6f}, (const float[3]){8.8f, 4.95f, 21.5f}, 1.3f, 20);
        bulb_ring(wheel, 6.55f, true, 42, 0.075f, true, 1);
        bulb_ring(cups, 8.55f, false, 48, 0.065f, true, 1);
        bulb_ring(ring, 6.35f, false, 42, 0.065f, false, 1);
        balloons(4, 6.5f);
        balls(1, 0.30f);
        motes(48, lo, hi, 0.026f, 0.65f, 0.05f, air);
    } else if (!strcmp(zone, "ballpark")) {
        const float up[3] = {g->mid[0] + 4, g->low + 17, g->edge + 26};
        balloons(4, 7);
        balls(2, 0.32f);
        flock(8, GULL, up, 17, 5, 7, 1.15f, (const float[3]){0.55f, 0.56f, 0.60f}, 0.9f);
    } else if (!strcmp(zone, "metalfest")) {
        const float up[3] = {g->mid[0], g->low + 15, g->mark[0][2] - 14}, dust[3][3] = {{g->mid[0] - 7, g->low + 0.2f, g->edge + 6}, {g->mid[0] + 6, g->low + 0.2f, g->edge + 9}, {g->mid[0], g->low + 0.2f, g->edge + 13}};
        const float brown[3] = {0.62f * air[0], 0.52f * air[1], 0.44f * air[2]};
        flock(12, BAT, up, 13, 5, 6.5f, 1.1f, (const float[3]){0.03f, 0.025f, 0.03f}, 0.95f);
        clouds(dust, 3, 6, 12, 0.9f, 2.2f, 0.7f, 2.4f, brown, 0.07f + 0.06f * loud);
        balls(2, 0.32f);
    } else if (!strcmp(zone, "military")) {
        const float up[3] = {g->mid[0] - 3, g->low + 11, g->edge + 10}, deck[3][3] = {{g->mid[0] - 9, g->low + 0.05f, g->edge + 5}, {g->mid[0] - 9, g->low + 0.05f, g->edge + 12}, {g->mid[0] + 10, g->low + 0.05f, g->edge + 8}};
        const float white[3] = {0.70f * air[0], 0.74f * air[1], 0.80f * air[2]};
        clouds(deck, 3, 8, 6, 2.6f, 1.8f, 0.35f, 1.5f, white, 0.20f);
        flock(9, GULL, up, 15, 5, 7.5f, 1.2f, (const float[3]){0.62f, 0.64f, 0.68f}, 0.92f);
    } else if (!strcmp(zone, "newyork")) {
        const float grate[3][3] = {{g->mid[0] - 8.5f, g->low + 0.05f, g->edge + 3}, {g->mid[0] + 9, g->low + 0.05f, g->edge + 6}, {g->mid[0] - 5, g->low + 0.05f, g->edge + 14}};
        const float white[3] = {0.72f * air[0], 0.72f * air[1], 0.76f * air[2]};
        static const float roof[4][3] = {{-60, 40, 90}, {-20, 60, 120}, {25, 55, 120}, {65, 42, 95}};
        city_beams(roof, f->small ? 2 : 4, 110, pulse, loud);
        clouds(grate, 3, 9, 7, 5.0f, 1.2f, 0.35f, 1.9f, white, 0.17f);
        balloons(5, 5);
    } else if (!strcmp(zone, "scifi")) {
        const float tint[3] = {0.45f, 0.95f, 1}, up[3] = {hi[0] + 2, hi[1] + 2, hi[2] + 2};
        motes(190, lo, up, 0.036f, 0.95f, 0.22f, tint);
        drones(5, pulse);
    } else if (!strcmp(zone, "tool")) {
        const float tint[3] = {1, 0.62f, 0.28f}, up[3] = {hi[0] + 3, hi[1] + 4, hi[2] + 3};
        motes(260, lo, up, 0.036f, 1, 0.30f, tint);
    } else if (!strcmp(zone, "hob")) {
        const float blue[3] = {0.56f * air[0], 0.58f * air[1], 0.66f * air[2]}, ball[3] = {g->mid[0], g->mark[1][1] + 3.9f, g->edge + 3.2f};
        haze(blue, 0.075f, 2.9f);
        mirror_ball(ball, 0.34f, loud);
        motes(70, lo, hi, 0.024f, 0.70f, 0.03f, air);
    } else if (!strcmp(zone, "frathouse")) {
        const float warm[3] = {0.66f * air[0], 0.56f * air[1], 0.60f * air[2]};
        haze(warm, 0.06f, 2.6f);
        balls(2, 0.27f);
        motes(70, lo, hi, 0.024f, 0.75f, 0.03f, air);
    } else if (!strcmp(zone, "hotel")) {
        // (a tiki bar: what its torches give off)
        const float amber[3] = {1, 0.62f, 0.26f}, warm[3] = {0.66f * air[0], 0.54f * air[1], 0.42f * air[2]};
        haze(warm, 0.06f, 2.8f);
        motes(75, lo, hi, 0.034f, 0.90f, 0.16f, amber);
        motes(45, lo, hi, 0.024f, 0.70f, 0.03f, air);
    } else if (!strcmp(zone, "recordstore")) {
        flyers(30);
        records(7.5f);
        motes(70, lo, hi, 0.024f, 0.70f, 0.03f, air);
    } else if (!strcmp(zone, "studio") || !strcmp(zone, "studio2")) {
        const float grey[3] = {0.60f * air[0], 0.58f * air[1], 0.55f * air[2]};
        haze(grey, 0.05f, 2.3f);
        moths(2, 4, 2.7f);
        motes(90, lo, hi, 0.024f, 0.75f, 0.03f, air);
    } else
        motes(90, lo, hi, 0.024f, 0.75f, 0.03f, air);
}
