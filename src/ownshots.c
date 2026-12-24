// Shots of our own for a venue, beside World Tour's. Its cameras are a dozen places a lens stands at or drifts between, the same in every song; these are flown:
// each has the lens on a curve through three places, its aim, its width and its tilt changing on the way. They're laid out from where the band stands and where the stage
// ends, a little differently for every song, and one that would pass through a wall or lose who it's of behind a lamp is tried another way or left out.
#include "ownshots.h"
#include <math.h>
#include <string.h>
#include "plat.h"

static uint32_t seed_;
static float rnd(float a, float b)
{
    seed_ = seed_ * 1664525u + 1013904223u;
    return a + (b - a) * ((seed_ >> 8) & 0xffff) / 65535.0f;
}

static float side_(void)
{
    return rnd(0, 1) < 0.5f ? -1 : 1;
}

// the lens at t of its way: a curve through all three of its places
void own_eye(const OwnShot * s, float t, float out[3])
{
    const float a = (1 - t) * (1 - 2 * t), b = 4 * t * (1 - t), c = t * (2 * t - 1);
    for (int i = 0; i < 3; i++)
        out[i] = s->eye[0][i] * a + s->eye[1][i] * b + s->eye[2][i] * c;
}

// what it's of at t
static void own_at(const OwnStage * g, const OwnShot * s, float t, float out[3])
{
    if (s->look >= 0) {
        memcpy(out, g->mark[s->look], 12);
        out[1] += (s->bone == 1 ? 1.25f : s->bone == 3 ? 1.0f : 1.55f) - (s->look == 0 ? 0.35f : 0);
    } else
        for (int i = 0; i < 3; i++)
            out[i] = s->at[0][i] + (s->at[1][i] - s->at[0][i]) * t;
}

// nothing of the venue's right by the lens: half a metre each way, and a little more ahead
static bool room(const Venue3D * v, const float e[3], const float at[3], float r)
{
    float f[3] = {at[0] - e[0], at[1] - e[1], at[2] - e[2]};
    const float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]) + 1e-6f, k = sqrtf(f[0] * f[0] + f[2] * f[2]) + 1e-6f;
    const float rt[3] = {-f[2] / k, 0, f[0] / k};
    const float to[5][3] = {{e[0] + rt[0] * r, e[1], e[2] + rt[2] * r}, {e[0] - rt[0] * r, e[1], e[2] - rt[2] * r}, {e[0], e[1] + r, e[2]}, {e[0], e[1] - r * 0.6f, e[2]},
                            {e[0] + f[0] / l * r * 2.5f, e[1] + f[1] / l * r * 2.5f, e[2] + f[2] / l * r * 2.5f}};
    for (int i = 0; i < 5; i++)
        if (venue3d_blocked(v, e, to[i]))
            return false;
    return true;
}

// the whole way clear: five places on it, each with room, a way to the next one, and a sight of who it's of (their chest and to both sides of it)
static bool flies(const OwnStage * g, const OwnShot * s)
{
    float was[3];
    for (int i = 0; i < 5; i++) {
        const float t = i * 0.25f;
        float e[3], at[3];
        own_eye(s, t, e), own_at(g, s, t, at);
        if (i && venue3d_blocked(g->v, was, e))
            return false;
        if (!room(g->v, e, at, 0.4f))
            return false;
        const float dx = at[0] - e[0], dz = at[2] - e[2], l = sqrtf(dx * dx + dz * dz) + 1e-6f, wide = s->look >= 0 ? 0.35f : 1.2f;
        for (int k = -1; k < 2; k++) {
            const float to[3] = {at[0] - dz / l * k * wide, at[1], at[2] + dx / l * k * wide};
            if (venue3d_blocked(g->v, e, to))
                return false;
        }
        memcpy(was, e, 12);
    }
    return true;
}

// round one of them: from az0 to az1 (degrees; 0 is the audience's side, more is to its left), r off, h up from the floor they stand on
static void arc(OwnShot * s, const float m[3], float az0, float az1, float r0, float r1, float h0, float h1)
{
    for (int i = 0; i < 3; i++) {
        const float u = i * 0.5f, a = (az0 + (az1 - az0) * u) * 0.0174533f, r = r0 + (r1 - r0) * u;
        s->eye[i][0] = m[0] + sinf(a) * r, s->eye[i][1] = m[1] + h0 + (h1 - h0) * u, s->eye[i][2] = m[2] + cosf(a) * r;
    }
}

static void line(OwnShot * s, float x0, float y0, float z0, float x1, float y1, float z1, float bow)
{
    const float a[3] = {x0, y0, z0}, b[3] = {x1, y1, z1};
    for (int c = 0; c < 3; c++)
        s->eye[0][c] = a[c], s->eye[2][c] = b[c], s->eye[1][c] = (a[c] + b[c]) / 2;
    s->eye[1][1] += bow;
}

static void lens(OwnShot * s, float f0, float f1, float roll0, float roll1)
{
    s->hfov[0] = f0, s->hfov[1] = f1, s->roll[0] = roll0, s->roll[1] = roll1;
}

static void on_screen(OwnShot * s, float x0, float x1, float y)
{
    s->sox[0] = x0, s->sox[1] = x1, s->soy[0] = s->soy[1] = y;
}

int ownshots_make(const OwnStage * g, OwnShot * out, int most)
{
    enum { TRIES = 5 };
    const int64_t t0 = plat_now_us();
    seed_ = g->seed | 1;
    int n = 0, tried = 0;
    // the stage: its middle, how far it goes towards the crowd before the floor drops, and the floor they're on
    const float * d = g->mark[0], * v = g->mark[1], * gt = g->mark[2], * b = g->mark[3];
    const float mid = (gt[0] + b[0]) / 2, half = fabsf(gt[0] - b[0]) / 2;
    float edge = v[2] + 2.2f, low = v[1];
    for (float z = v[2] + 0.4f; z < v[2] + 7; z += 0.25f) {
        const float y = venue3d_floor(g->v, mid, z, v[1] + 1.2f, v[1] - 5);
        if (y < v[1] - 0.35f && y > v[1] - 5) {
            edge = z, low = y;
            break;
        }
    }
    static const struct { uint8_t kind, who; bool crowd; } plan[] = {
        {OWN_WIDE, 1, true},    {OWN_WIDE, 1, true},    {OWN_WIDE, 1, true},  {OWN_WIDE, 1, false}, {OWN_WIDE, 1, false},
        {OWN_GUITAR, 2, false}, {OWN_GUITAR, 2, false}, {OWN_GUITAR, 2, false}, {OWN_BASS, 3, false}, {OWN_BASS, 3, false}, {OWN_BASS, 3, false},
        {OWN_SINGER, 1, false}, {OWN_SINGER, 1, false}, {OWN_DRUMS, 0, false}, {OWN_DRUMS, 0, false},
        {OWN_CROWD, 2, true},   {OWN_CROWD, 1, true},   {OWN_CROWD, 3, true},
    };
    int of[8] = {0};
    for (size_t i = 0; i < sizeof(plan) / sizeof(plan[0]) && n < most; i++) {
        const int nth = of[plan[i].kind]++, w = plan[i].who;
        if ((plan[i].crowd && !g->people) || !g->on[w])
            continue;
        const float * m = g->mark[w];
        for (int t = 0; t < TRIES; t++) {
            OwnShot s;
            memset(&s, 0, sizeof(s));
            s.kind = plan[i].kind, s.look = w, s.bone = 1;
            const float sd = side_() * (t & 1 ? -1 : 1), k = 1 - 0.12f * t;     // (each try a little shorter, from the other side)
            tried++;
            switch (plan[i].kind) {
            case OWN_WIDE:
                if (nth == 0) {
                    // past the front row, over their heads, the hands going by; the singer kept ahead of it
                    const float y = fmaxf(low + rnd(1.95f, 2.25f), v[1] + 0.35f), z = edge + rnd(1.6f, 2.8f);
                    line(&s, mid - sd * (half + 1.6f) * k, y, z + 0.5f, mid + sd * (half + 0.8f) * k, y + rnd(0, 0.3f), z, 0);
                    lens(&s, 66, 60, sd * rnd(3, 6), -sd * rnd(2, 5)), on_screen(&s, sd * 0.10f, -sd * 0.10f, -0.42f);
                } else if (nth == 1) {
                    // up out of the crowd: from among them to over them, and in
                    const float z = edge + rnd(8, 12) * k, x = mid + sd * rnd(1.5f, 4.5f);
                    line(&s, x, low + 2.0f, z, mid + sd * rnd(0, 1.2f), low + rnd(4.2f, 5.4f) * k, z - rnd(3, 5), 0.5f);
                    lens(&s, 56, 50, sd * rnd(0, 5), 0), on_screen(&s, 0, 0, -0.45f);
                } else if (nth == 2) {
                    // across the floor, slowly, a head or two in front of it
                    const float z = edge + rnd(4.5f, 7) * k, y = low + rnd(1.8f, 2.1f);
                    line(&s, mid + sd * 3.4f * k, y, z, mid - sd * 1.6f * k, y + 0.25f, z - 0.8f, 0);
                    lens(&s, 52, 47, -sd * rnd(2, 5), sd * rnd(0, 3)), on_screen(&s, 0, 0, -0.42f);
                } else if (nth == 3) {
                    // from the side of the stage, all of them in a row
                    line(&s, mid + sd * (half + 2.4f) * k, v[1] + rnd(1.1f, 1.5f), v[2] + 1.4f, mid + sd * (half + 1.5f) * k, v[1] + 1.7f, v[2] + 2.0f, 0);
                    s.look = 1, lens(&s, 58, 50, sd * rnd(2, 6), 0), on_screen(&s, -sd * 0.05f, sd * 0.12f, -0.40f);
                } else {
                    // low over the boards from the front, up at them
                    line(&s, mid + sd * 1.7f * k, v[1] + 0.30f, edge - 0.35f, mid - sd * 1.2f * k, v[1] + 0.42f, edge - 0.6f, 0);
                    lens(&s, 74, 68, sd * rnd(4, 9), -sd * rnd(2, 5)), on_screen(&s, sd * 0.22f, -sd * 0.18f, -0.30f);
                }
                break;
            case OWN_GUITAR:
            case OWN_BASS: {
                // (they play right-handed, turned a little to the middle: seen from the neck's side the hand's on it, from the other the strumming one)
                const float to = m[0] > mid ? -1 : 1;                   // (the middle's that way)
                if (nth == 0) {
                    arc(&s, m, to * -14 + sd * 46 * k, to * 14 - sd * 30 * k, rnd(1.9f, 2.2f), rnd(1.6f, 1.8f), rnd(0.55f, 0.8f), rnd(1.1f, 1.35f));
                    lens(&s, 66, 58, sd * rnd(6, 11), -sd * rnd(3, 6));
                } else if (nth == 1) {
                    arc(&s, m, to * 20 + sd * 18, to * 20 - sd * 14, rnd(1.5f, 1.7f), rnd(1.3f, 1.5f), rnd(1.9f, 2.2f), rnd(1.6f, 1.8f));      // (from above, down on to it)
                    lens(&s, 62, 56, -sd * rnd(5, 10), sd * rnd(0, 5));
                } else {
                    arc(&s, m, to * 34 + sd * 6, to * 12, rnd(3.0f, 3.6f), rnd(1.8f, 2.1f), 0.45f, rnd(0.8f, 1.0f));       // (in at them, from the floor)
                    lens(&s, 52, 60, sd * rnd(0, 6), -sd * rnd(4, 8));
                }
                {
                    const float x = sd > 0 ? 0.40f : -0.42f;
                    on_screen(&s, x, x * 0.9f, -0.30f);
                }
                break;
            }
            case OWN_SINGER:
                if (nth == 0) {
                    arc(&s, m, sd * 58 * k, -sd * 34 * k, rnd(1.8f, 2.1f), rnd(1.6f, 1.8f), rnd(0.8f, 1.1f), rnd(1.3f, 1.55f));
                    lens(&s, 56, 50, sd * rnd(4, 9), -sd * rnd(2, 5));
                } else {
                    arc(&s, m, sd * 26, sd * 8, rnd(3.0f, 3.6f), rnd(1.7f, 2.0f), rnd(0.35f, 0.6f), rnd(1.0f, 1.2f));
                    lens(&s, 50, 54, -sd * rnd(2, 6), sd * rnd(2, 6));
                }
                s.bone = 0, on_screen(&s, sd * 0.38f, sd * 0.34f, -0.34f);
                break;
            case OWN_DRUMS:
                if (nth == 0) {
                    arc(&s, m, sd * 44 * k, -sd * 26 * k, rnd(2.9f, 3.3f), rnd(2.4f, 2.7f), rnd(2.5f, 2.9f), rnd(1.8f, 2.1f));
                    lens(&s, 54, 48, -sd * rnd(3, 8), sd * rnd(0, 4));
                } else {
                    arc(&s, m, sd * 74, sd * 38, rnd(2.5f, 2.8f), rnd(2.3f, 2.5f), rnd(1.1f, 1.3f), rnd(1.6f, 1.9f));
                    lens(&s, 58, 52, sd * rnd(4, 9), 0);
                }
                on_screen(&s, sd * 0.30f, sd * 0.26f, -0.36f);
                break;
            default: {
                // over their shoulder, at the crowd: the one it's by at the picture's side, everybody else in front of them
                const float back = w == 1 ? 1.7f : 1.45f, off = sd * rnd(0.55f, 0.8f);
                line(&s, m[0] + off * 1.5f, m[1] + rnd(1.55f, 1.8f), m[2] - back, m[0] + off * 0.7f, m[1] + rnd(1.75f, 2.0f), m[2] - back * 0.8f, 0);
                s.look = -1;
                for (int e = 0; e < 2; e++)
                    s.at[e][0] = m[0] + (mid - m[0]) * 0.5f - off * (e ? 1.5f : 4), s.at[e][1] = low + 1.5f, s.at[e][2] = edge + 7;
                lens(&s, 72, 66, sd * rnd(3, 7), -sd * rnd(1, 4));
                break;
            }
            }
            if (d[2] > s.eye[0][2] && plan[i].kind == OWN_WIDE)
                continue;
            if (!flies(g, &s))
                continue;
            out[n++] = s;
            break;
        }
    }
    plat_log("ownshots: %d of our own (%d tried, %.1f ms); the stage ends at %.1f, the crowd's floor %.1f under it", n, tried, (plat_now_us() - t0) / 1000.0, edge, v[1] - low);
    return n;
}
