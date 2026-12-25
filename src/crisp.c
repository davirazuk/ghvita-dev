// crisp.c: small pictures made twice as big without going soft. World Tour's notes and cups are 128 x 64, and a big screen draws them half as large again and more: stretched, they were a blur
// ("the cups could be IMPROVED not redesigned and gems too" - the user). Each is enlarged smoothly, then every soft edge is drawn together: a point near an edge takes its colour from a little
// further into its own side of it (what's called warping: no halo, nothing new in the picture, the same edge narrower), and what's left is sharpened no further than its neighbours go
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "crisp.h"

typedef struct { float v[4]; } Px;

static inline int in(int i, int n)
{
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

// a place in a picture, by the sixteen round it
static Px at(const Px * a, int w, int h, float x, float y)
{
    const int i = (int)floorf(x), j = (int)floorf(y);
    const float f = x - (float)i, g = y - (float)j;
#define CUBIC(t, k) const float k[4] = {(-(t) * (t) * (t) + 2 * (t) * (t) - (t)) * 0.5f, (3 * (t) * (t) * (t) - 5 * (t) * (t) + 2) * 0.5f, (-3 * (t) * (t) * (t) + 4 * (t) * (t) + (t)) * 0.5f, ((t) * (t) * (t) - (t) * (t)) * 0.5f}
    CUBIC(f, kx);
    CUBIC(g, ky);
    Px o = {{0, 0, 0, 0}};
    for (int m = 0; m < 4; m++) {
        const Px * r = a + (size_t)in(j + m - 1, h) * w;
        for (int n = 0; n < 4; n++) {
            const float k = ky[m] * kx[n], * p = r[in(i + n - 1, w)].v;
            for (int c = 0; c < 4; c++)
                o.v[c] += p[c] * k;
        }
    }
    for (int c = 0; c < 4; c++)
        o.v[c] = o.v[c] < 0 ? 0 : o.v[c] > 1 ? 1 : o.v[c];
    return o;
}

static void soften(float * m, float * t, int w, int h, int times)
{
    for (; times > 0; times--) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                t[y * w + x] = (m[in(y - 1, h) * w + x] + 2 * m[y * w + x] + m[in(y + 1, h) * w + x]) * 0.25f;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                m[y * w + x] = (t[y * w + in(x - 1, w)] + 2 * t[y * w + x] + t[y * w + in(x + 1, w)]) * 0.25f;
    }
}

void crisp_one(const uint8_t * px, int row, int w, int h, uint8_t * out, int out_row)
{
    const int W = w * 2, H = h * 2;
    Px * a = malloc(sizeof(Px) * (size_t)w * h), * b = malloc(sizeof(Px) * (size_t)W * H);
    float * m = malloc(sizeof(float) * (size_t)W * H), * t = malloc(sizeof(float) * (size_t)W * H);
    if (!a || !b || !m || !t) {
        for (int y = 0; y < H; y++)             // (no room: just larger)
            for (int x = 0; x < W; x++)
                memcpy(out + y * out_row + x * 4, px + (y / 2) * row + (x / 2) * 4, 4);
        goto done;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t * p = px + y * row + x * 4;
            const float k = p[3] / 255.0f;
            a[y * w + x] = (Px){{p[0] / 255.0f * k, p[1] / 255.0f * k, p[2] / 255.0f * k, k}};
        }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            b[y * W + x] = at(a, w, h, (x + 0.5f) * 0.5f - 0.5f, (y + 0.5f) * 0.5f - 0.5f);
    // how much of an edge each point's on, by the strongest of its colours and what it covers
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float * l = b[y * W + in(x - 1, W)].v, * r = b[y * W + in(x + 1, W)].v, * u = b[in(y - 1, H) * W + x].v, * d = b[in(y + 1, H) * W + x].v;
            float e = 0;
            for (int c = 0; c < 4; c++)
                e += (c < 3 ? 0.5f : 1.0f) * hypotf(r[c] - l[c], d[c] - u[c]);
            m[y * W + x] = e > 0.42f ? 1 : e / 0.42f;
        }
    soften(m, t, W, H, 2);
    // each from down the slope of that: out of the edge, on the side it's on
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float ox = -(m[y * W + in(x + 1, W)] - m[y * W + in(x - 1, W)]) * 2.4f, oy = -(m[in(y + 1, H) * W + x] - m[in(y - 1, H) * W + x]) * 2.4f;
            ox = ox < -1.2f ? -1.2f : ox > 1.2f ? 1.2f : ox, oy = oy < -1.2f ? -1.2f : oy > 1.2f ? 1.2f : oy;
            b[y * W + x] = at(a, w, h, (x + ox + 0.5f) * 0.5f - 0.5f, (y + oy + 0.5f) * 0.5f - 0.5f);
        }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float * n[4] = {b[y * W + in(x - 1, W)].v, b[y * W + in(x + 1, W)].v, b[in(y - 1, H) * W + x].v, b[in(y + 1, H) * W + x].v}, * p = b[y * W + x].v;
            float o[4];
            for (int c = 0; c < 4; c++) {
                float lo = p[c], hi = p[c], mean = 0;
                for (int k = 0; k < 4; k++)
                    lo = n[k][c] < lo ? n[k][c] : lo, hi = n[k][c] > hi ? n[k][c] : hi, mean += n[k][c] * 0.25f;
                o[c] = p[c] + (p[c] - mean) * 0.8f;
                o[c] = o[c] < lo ? lo : o[c] > hi ? hi : o[c];
            }
            uint8_t * q = out + y * out_row + x * 4;
            const float k = o[3] > 1e-3f ? 1 / o[3] : 0;
            for (int c = 0; c < 3; c++)
                q[c] = (uint8_t)(fminf(1, o[c] * k) * 255 + 0.5f);
            q[3] = (uint8_t)(o[3] * 255 + 0.5f);
        }
done:
    free(a), free(b), free(m), free(t);
}
