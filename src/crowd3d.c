// see crowd3d.h
#include "crowd3d.h"
#include "plat.h"            // (GHV_ES: a phone's plain one)
#if defined(__vita__) || defined(__EMSCRIPTEN__) || defined(GHV_ES)
void crowd3d_prepare(void) { }
bool crowd3d_load(void) { return false; }
bool crowd3d_ready(void) { return false; }
unsigned crowd3d_moves(unsigned * drawn) { *drawn = 0; return 0; }
void crowd3d_free(void) { }
void crowd3d_meet(CrowdOne * who) { (void)who; }
void crowd3d_deal(CrowdOne * who, int n) { (void)who, (void)n; }
void crowd3d_surf(CrowdOne * who) { (void)who; }
void crowd3d_draw(const float mv[16], const float eye[3], const CrowdOne * const * who, const float * px, int n, const CrowdLook * look) { (void)mv, (void)eye, (void)who, (void)px, (void)n, (void)look; }
bool crowd3d_hand(const CrowdOne * who, float p[3]) { (void)who, (void)p; return false; }
#else
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef GHV_CORE
#include "gl_core.h"
#else
#include <GL/gl.h>
#endif
#include "band3d.h"
#include "disc.h"
#include "dl.h"
#include "gfx.h"
#include "plat.h"
#include "ext/stb_image.h"
#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "ext/stb_dxt.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
// (windows.h has these two as words of its own, for nothing: the Windows build of v1234 fell over a "near")
#undef near
#undef far

// ------------------------------------------------------------------------------------------------------ who they are
// The rockers who look like somebody at a concert, and how often each is one of them (out of the others of their sort). The drummers' bodies: no guitar on them
enum { BODIES = 14, LODS = 5, PIC = 256, PICS = 128, MIPS = 7 };
static const struct { const char * name; bool woman; uint8_t often; } body_of[BODIES] = {
    {"drummer_aaron", false, 5}, {"drummer_axel", false, 2}, {"drummer_clive", false, 2}, {"drummer_eddie", false, 3}, {"drummer_marcus", false, 3},
    {"drummer_matty", false, 5}, {"drummer_nick", false, 4}, {"drummer_riki", false, 2}, {"drummer_winner", false, 3}, {"drummer_jonny", false, 1},
    {"drummer_casey", true, 4}, {"drummer_judy", true, 3}, {"drummer_rina", true, 4}, {"drummer_shirley", true, 5},
};

// the bones that move here: what World Tour's hundred and twenty-eight come to for somebody in a crowd (its faces and finger ends have none of their own)
enum { P_PELVIS, P_WAIST, P_SPINE, P_CHEST, P_NECK, P_HEAD, P_HAIR, P_SIDE };
enum { S_CLAV, S_TOP, S_MID, S_UPPER, S_FORE, S_TWIST, S_HAND, S_THUMB, S_THUMB2, S_INDEX, S_INDEX2, S_MIDDLE, S_MIDDLE2, S_LITTLE, S_LITTLE2, S_SEAT, S_HIP, S_THIGH,
       S_SHIN, S_FOOT, S_TOE, S_N };
enum { PBONES = P_SIDE + 2 * S_N };         // (the left's first)

static int bone_to(int b)
{
    static const int8_t of[33] = {
        P_PELVIS, P_PELVIS, P_WAIST, P_SPINE, P_CHEST, P_NECK, P_HEAD,
        P_SIDE + S_CLAV, P_SIDE + S_UPPER, P_SIDE + S_FORE, P_SIDE + S_HAND, P_SIDE + S_N + S_CLAV, P_SIDE + S_N + S_UPPER, P_SIDE + S_N + S_FORE, P_SIDE + S_N + S_HAND,
        P_SIDE + S_THIGH, P_SIDE + S_SHIN, P_SIDE + S_FOOT, P_SIDE + S_N + S_THIGH, P_SIDE + S_N + S_SHIN, P_SIDE + S_N + S_FOOT,
        P_SIDE + S_TOP, P_SIDE + S_N + S_TOP, P_SIDE + S_MID, P_SIDE + S_N + S_MID, P_SIDE + S_TOE, P_SIDE + S_N + S_TOE, P_SIDE + S_TWIST, P_SIDE + S_N + S_TWIST,
        P_SIDE + S_SEAT, P_SIDE + S_N + S_SEAT, P_SIDE + S_HIP, P_SIDE + S_N + S_HIP};
    if (b < 33)
        return of[b];
    if (b < 57) {               // four fingers, each hand's three joints by turns: the first, the second, the middle's and the ring's as one, the little one
        static const int8_t finger[4] = {S_INDEX, S_MIDDLE, S_MIDDLE, S_LITTLE};
        const int k = b - 33;
        return P_SIDE + (k % 6 >= 3 ? S_N : 0) + finger[k / 6] + (k % 3 ? 1 : 0);
    }
    if (b < 63)
        return P_SIDE + (b >= 60 ? S_N : 0) + S_THUMB + ((b - 57) % 3 ? 1 : 0);
    if (b < 99)
        return P_HEAD;
    if (b < 104)
        return P_HAIR;
    return b == 104 ? P_CHEST : b == 105 ? P_NECK : -1;
}

// where their joints are as they're modelled, arms out and down (measured from the models: the place two bones both keep). The left's: the right's are across
typedef struct {
    float pelvis[3], waist[3], spine[3], chest[3], neck[3], head[3], clav[3], shoulder[3], elbow[3], wrist[3], hip[3], knee[3], ankle[3], toe[3], thumb[2][3], finger[3][2][3];
} Joints;
static const Joints joints_of[2] = {
    {{0, 1.010f, -0.010f}, {0, 1.080f, 0.000f}, {0, 1.205f, 0.012f}, {0, 1.345f, 0.020f}, {0, 1.555f, 0.024f}, {0, 1.625f, 0.008f}, {-0.022f, 1.490f, 0.020f},
     {-0.152f, 1.488f, 0.026f}, {-0.315f, 1.288f, 0.027f}, {-0.545f, 1.057f, 0.009f}, {-0.092f, 1.007f, -0.016f}, {-0.120f, 0.577f, -0.016f}, {-0.151f, 0.090f, 0.050f},
     {-0.151f, 0.030f, -0.090f}, {{-0.545f, 1.036f, -0.016f}, {-0.560f, 1.004f, -0.046f}},
     {{{-0.598f, 1.004f, -0.022f}, {-0.633f, 0.972f, -0.021f}}, {{-0.600f, 1.002f, 0.014f}, {-0.636f, 0.969f, 0.014f}}, {{-0.590f, 1.004f, 0.046f}, {-0.619f, 0.977f, 0.046f}}}},
    {{0, 1.075f, -0.030f}, {0, 1.169f, -0.046f}, {0, 1.252f, -0.025f}, {0, 1.334f, -0.004f}, {0, 1.556f, -0.004f}, {0, 1.626f, -0.018f}, {-0.014f, 1.485f, 0.002f},
     {-0.111f, 1.494f, -0.002f}, {-0.271f, 1.335f, -0.001f}, {-0.455f, 1.151f, 0.001f}, {-0.088f, 1.076f, -0.022f}, {-0.113f, 0.671f, -0.003f}, {-0.164f, 0.100f, 0.060f},
     {-0.170f, 0.035f, -0.060f}, {{-0.465f, 1.134f, -0.021f}, {-0.480f, 1.112f, -0.047f}},
     {{{-0.505f, 1.100f, -0.027f}, {-0.531f, 1.075f, -0.029f}}, {{-0.507f, 1.098f, -0.003f}, {-0.534f, 1.072f, -0.004f}}, {{-0.504f, 1.100f, 0.020f}, {-0.523f, 1.078f, 0.019f}}}},
};

// a corner of theirs, as the graphics card has it
typedef struct {
    float p[3];
    int8_t n[4];                // the way it faces; what garment (127 an upper one, 0 a lower one, -127 shoes and trinkets: as they are)
    int16_t uv[2];              // its place in its picture, over 4096
    uint8_t b[4];               // its two bones, how much of it is the first's, its picture
    uint8_t c[4];               // the colour its picture is multiplied by (128: 1), and what it is (1 cloth, 2 skin, 3 hair, 0 else) << 6 | its own alpha >> 2
} CVert;

typedef struct {
    CVert * v;
    uint32_t * ix;
    int nv, ni, cv, ci;
    struct { uint32_t first, n; } lod[BODIES][LODS];
    uint8_t * dxt;              // the pictures, packed, each size of all of them after the one before
    int npic;
} People;

static size_t dxt_bytes(int npic, int level)            // (one size of them all)
{
    const int s = PIC >> level, b = s < 4 ? 1 : s / 4;
    return (size_t)b * b * 16 * npic;
}

// ---------------------------------------------------------------------------------------------------------- made once
// (all of this is numbers and pictures: no graphics calls, so it can be made while the menus are up)
typedef struct {
    float p[3], n[3], uv[2];
    uint8_t j[4], w[4];
} FarVert;                      // (band3d.c's, as the files have it)

typedef struct {
    FarVert * v;
    uint16_t * ix;
    int vc, tc, pic, kind;
    float f[3];
    bool skin;                  // the bare body the clothes were put over
    int8_t garment;
    float solid;                // how much of its picture there is (1: no holes)
} FarPart;

static struct { char name[33]; uint8_t * px; } pics[PICS];
static int npics;

static uint8_t * file_all(const char * path, long * n)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t * d = *n > 0 && *n < 64 << 20 ? malloc((size_t)*n) : NULL;
    if (d && fread(d, 1, (size_t)*n, f) != (size_t)*n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    return d;
}

// one of their pictures, PIC by PIC (one size for all: they're the layers of one texture). Its see-through parts take the colour beside them: nothing dark at an edge
static int pic_of(const char * dir, const char * name)
{
    for (int i = 0; i < npics; i++)
        if (!strcmp(pics[i].name, name))
            return i;
    if (npics >= PICS)
        return 0;
    char path[800];
    long n = 0;
    snprintf(path, sizeof(path), "%s%s.png", dir, name);
    uint8_t * file = file_all(path, &n);
    int w = 0, h = 0, c;
    uint8_t * px = file ? stbi_load_from_memory(file, (int)n, &w, &h, &c, 4) : NULL, * out = px && w > 0 && h > 0 ? malloc(PIC * PIC * 4) : NULL;
    free(file);
    if (!out) {
        stbi_image_free(px);
        return 0;
    }
    for (int y = 0; y < PIC; y++)
        for (int x = 0; x < PIC; x++) {
            // (smaller: what each covers, averaged. Bigger: between the four nearest, round the edges)
            uint32_t sum[4] = {0}, cnt = 0;
            if (w >= PIC && h >= PIC) {
                for (int v = y * h / PIC; v < (y + 1) * h / PIC; v++)
                    for (int u = x * w / PIC; u < (x + 1) * w / PIC; u++, cnt++)
                        for (int k = 0; k < 4; k++)
                            sum[k] += px[((size_t)v * w + u) * 4 + k];
                for (int k = 0; k < 4; k++)
                    out[(y * PIC + x) * 4 + k] = (uint8_t)(cnt ? sum[k] / cnt : 0);
                continue;
            }
            const float fu = (x + 0.5f) * w / PIC - 0.5f, fv = (y + 0.5f) * h / PIC - 0.5f;
            const int u0 = (int)floorf(fu), v0 = (int)floorf(fv);
            const float a = fu - u0, b = fv - v0;
            for (int k = 0; k < 4; k++) {
                #define AT(U, V) px[((size_t)(((V) + h) % h) * w + ((U) + w) % w) * 4 + k]
                const float s = (AT(u0, v0) * (1 - a) + AT(u0 + 1, v0) * a) * (1 - b) + (AT(u0, v0 + 1) * (1 - a) + AT(u0 + 1, v0 + 1) * a) * b;
                #undef AT
                out[(y * PIC + x) * 4 + k] = (uint8_t)(s + 0.5f);
            }
        }
    stbi_image_free(px);
    for (int pass = 0; pass < 6; pass++)
        for (int y = 0; y < PIC; y++)
            for (int x = 0; x < PIC; x++) {
                uint8_t * q = out + (y * PIC + x) * 4;
                if (q[3] >= 32)
                    continue;
                int sum[3] = {0}, k = 0;
                for (int d = 0; d < 4; d++) {
                    const int X = (x + (d == 0) - (d == 1) + PIC) % PIC, Y = (y + (d == 2) - (d == 3) + PIC) % PIC;
                    const uint8_t * o = out + (Y * PIC + X) * 4;
                    if (o[3] >= 32 || (pass && (o[0] | o[1] | o[2])))
                        sum[0] += o[0], sum[1] += o[1], sum[2] += o[2], k++;
                }
                if (k)
                    q[0] = (uint8_t)(sum[0] / k), q[1] = (uint8_t)(sum[1] / k), q[2] = (uint8_t)(sum[2] / k);
            }
    snprintf(pics[npics].name, sizeof(pics[0].name), "%s", name);
    pics[npics].px = out;
    return npics++;
}

static const uint8_t * pic_at(int pic, const float uv[2])
{
    const float u = uv[0] - floorf(uv[0]), v = uv[1] - floorf(uv[1]);
    const int x = (int)(u * PIC) & (PIC - 1), y = (int)(v * PIC) & (PIC - 1);
    return pics[pic].px + (y * PIC + x) * 4;
}

// what stands over a place on the bare body: a piece of clothing with no holes there, facing the same way, just over it or just under
enum { CELLS = 4096 };
#define CELL 0.08f
static unsigned cell_of(int x, int y, int z)
{
    return ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) % CELLS;
}

typedef struct {
    int * head, * next;
    uint32_t * tri;             // the part << 16 | which of its triangles
    int n, cap;
} Cloth;

static bool crosses(const float o[3], const float d[3], float t0, float t1, const float * a, const float * b, const float * c)
{
    float e1[3], e2[3], pv[3], tv[3], qv[3];
    for (int i = 0; i < 3; i++)
        e1[i] = b[i] - a[i], e2[i] = c[i] - a[i], tv[i] = o[i] - a[i];
    pv[0] = d[1] * e2[2] - d[2] * e2[1], pv[1] = d[2] * e2[0] - d[0] * e2[2], pv[2] = d[0] * e2[1] - d[1] * e2[0];
    const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
    if (fabsf(det) < 1e-12f)
        return false;
    const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) / det;
    if (u < 0 || u > 1)
        return false;
    qv[0] = tv[1] * e1[2] - tv[2] * e1[1], qv[1] = tv[2] * e1[0] - tv[0] * e1[2], qv[2] = tv[0] * e1[1] - tv[1] * e1[0];
    const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) / det;
    if (v < 0 || u + v > 1)
        return false;
    const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) / det;
    return t >= t0 && t <= t1;
}

static bool covered(const FarPart * parts, const Cloth * g, const float o[3], const float n[3])
{
    int a[3], b[3];
    for (int c = 0; c < 3; c++) {
        const float e0 = o[c] - n[c] * 0.06f, e1 = o[c] + n[c] * 0.03f;
        a[c] = (int)floorf(fminf(e0, e1) / CELL), b[c] = (int)floorf(fmaxf(e0, e1) / CELL);
    }
    for (int x = a[0]; x <= b[0]; x++)
        for (int y = a[1]; y <= b[1]; y++)
            for (int z = a[2]; z <= b[2]; z++)
                for (int e = g->head[cell_of(x, y, z)]; e >= 0; e = g->next[e]) {
                    const FarPart * q = &parts[g->tri[e] >> 16];
                    const uint16_t * t = q->ix + (g->tri[e] & 0xffff) * 3;
                    float s = 0;
                    for (int k = 0; k < 3; k++)
                        s += q->v[t[k]].n[0] * n[0] + q->v[t[k]].n[1] * n[1] + q->v[t[k]].n[2] * n[2];
                    if (s > 0.9f && crosses(o, n, -0.06f, 0.03f, q->v[t[0]].p, q->v[t[1]].p, q->v[t[2]].p))
                        return true;
                }
    return false;
}

static int people_vert(People * P)
{
    if (P->nv == P->cv) {
        const int cap = P->cv ? P->cv * 2 : 65536;
        CVert * v = realloc(P->v, (size_t)cap * sizeof(CVert));
        if (!v)
            return -1;
        P->v = v, P->cv = cap;
    }
    return P->nv++;
}

static bool people_tri(People * P, int a, int b, int c)
{
    if (P->ni + 3 > P->ci) {
        const int cap = P->ci ? P->ci * 2 : 262144;
        uint32_t * x = realloc(P->ix, (size_t)cap * 4);
        if (!x)
            return false;
        P->ix = x, P->ci = cap;
    }
    P->ix[P->ni++] = (uint32_t)a, P->ix[P->ni++] = (uint32_t)b, P->ix[P->ni++] = (uint32_t)c;
    return true;
}

// The same body in fewer triangles, for further off: the edge whose going changes its shape the least goes, again and again, till there are `want` of them left (each corner knows the
// planes it was on, and how far off them a new place for it would be). Then every corner that's left takes the colour, the bones and the way it faces of what was round it - no picture
// of its own: at that size a picture is one colour
typedef struct { double q[10]; float p[3]; int head, ver; bool gone; } Knot;
typedef struct { float cost; int a, b, ver; float p[3]; } Seam;
typedef struct { Seam * h; int n, cap; } Heap;

static void quad_add(double q[10], const float n[3], double d, double w)
{
    const double v[4] = {n[0], n[1], n[2], d};
    for (int r = 0, k = 0; r < 4; r++)
        for (int c = r; c < 4; c++, k++)
            q[k] += w * v[r] * v[c];
}

static double quad_at(const double q[10], const float p[3])
{
    const double x = p[0], y = p[1], z = p[2];
    return q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y + 2 * q[5] * y * z + 2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9];
}

static bool heap_put(Heap * H, const Seam * e)
{
    if (H->n == H->cap) {
        const int cap = H->cap ? H->cap * 2 : 32768;
        Seam * h = realloc(H->h, (size_t)cap * sizeof(Seam));
        if (!h)
            return false;
        H->h = h, H->cap = cap;
    }
    int i = H->n++;
    for (int up; i && H->h[up = (i - 1) / 2].cost > e->cost; i = up)
        H->h[i] = H->h[up];
    H->h[i] = *e;
    return true;
}

static Seam heap_get(Heap * H)
{
    const Seam top = H->h[0], last = H->h[--H->n];
    int i = 0;
    for (int c; (c = 2 * i + 1) < H->n; i = c) {
        c += c + 1 < H->n && H->h[c + 1].cost < H->h[c].cost;
        if (H->h[c].cost >= last.cost)
            break;
        H->h[i] = H->h[c];
    }
    if (H->n)
        H->h[i] = last;
    return top;
}

static bool seam_put(Heap * H, const Knot * K, int a, int b)
{
    double q[10];
    for (int k = 0; k < 10; k++)
        q[k] = K[a].q[k] + K[b].q[k];
    Seam e = {0, a, b, K[a].ver + K[b].ver, {0, 0, 0}};
    // where the two would meet: the place the planes like best, if they agree on one near by; else the best of the two ends and the middle
    const double A = q[0], B = q[1], C_ = q[2], D = q[4], E = q[5], F = q[7], det = A * (D * F - E * E) - B * (B * F - E * C_) + C_ * (B * E - D * C_);
    double best = 1e30;
    float len = 0;
    for (int c = 0; c < 3; c++)
        len += (K[a].p[c] - K[b].p[c]) * (K[a].p[c] - K[b].p[c]);
    for (int t = 0; t < 4; t++) {
        float p[3];
        if (t < 3)
            for (int c = 0; c < 3; c++)
                p[c] = K[a].p[c] + (K[b].p[c] - K[a].p[c]) * t * 0.5f;
        else {
            if (fabs(det) < 1e-9)
                continue;
            const double x = -q[3], y = -q[6], z = -q[8];
            p[0] = (float)((x * (D * F - E * E) - B * (y * F - E * z) + C_ * (y * E - D * z)) / det);
            p[1] = (float)((A * (y * F - E * z) - x * (B * F - E * C_) + C_ * (B * z - y * C_)) / det);
            p[2] = (float)((A * (D * z - y * E) - B * (B * z - y * C_) + x * (B * E - D * C_)) / det);
            float far_ = 0;
            for (int c = 0; c < 3; c++)
                far_ += (p[c] - (K[a].p[c] + K[b].p[c]) / 2) * (p[c] - (K[a].p[c] + K[b].p[c]) / 2);
            if (!(far_ < len * 1.5f))
                continue;
        }
        const double v = quad_at(q, p);
        if (v < best)
            best = v, memcpy(e.p, p, sizeof(p));
    }
    e.cost = (float)(fmax(best, 0) + 1e-5 * len);         // (of two alike the shorter)
    return heap_put(H, &e);
}

// whether a corner's on the head (its face, its hair) or a hand: what makes a shape somebody
static bool telling(const CVert * v)
{
    const int b = v->b[0], s = b >= P_SIDE ? (b - P_SIDE) % S_N : -1;
    return b == P_HEAD || b == P_HAIR || (s >= S_HAND && s <= S_LITTLE2);
}

// or on the face itself, and the eyes in it: all that's kept of the next few hundred. (They'd none: from the third row back a floor of blank eggs)
static bool facing(const CVert * v)
{
    return v->b[0] == P_HEAD && (v->c[3] >> 6 == 2 || v->n[3] == -64);
}

// keep 2: with their heads and hands as they are, pictures and all; 1: their faces. (Thinned like the rest they'd no face: at the user's size the nearest hundred were pink dummies with claws, "crowd is
// still kinda ddead and weird")
static bool people_coarse(People * P, int v0, int nv, int i0, int n_ix, int want, int keep)
{
    enum { H = 32768 };
    const int nt = n_ix / 3;
    int * at = malloc((size_t)nv * sizeof(int)), * grid = malloc(H * sizeof(int)), * chain = malloc((size_t)nv * sizeof(int)), * tri = malloc((size_t)n_ix * sizeof(int)),
        * next = malloc((size_t)n_ix * sizeof(int)), * put = malloc((size_t)nv * sizeof(int));
    bool * dead = calloc((size_t)nt, sizeof(bool));
    Knot * K = calloc((size_t)nv, sizeof(Knot));
    Heap heap = {0};
    bool ok = at && grid && chain && tri && next && put && dead && K;
    int nk = 0, live = 0;
    // the corners that are in one place are one (a picture's seam is no seam of theirs)
    if (ok)
        memset(grid, -1, H * sizeof(int));
    for (int i = 0; i < nv && ok; i++) {
        const float * p = P->v[v0 + i].p;
        const int x = (int)floorf(p[0] * 1000 + 0.5f), y = (int)floorf(p[1] * 1000 + 0.5f), z = (int)floorf(p[2] * 1000 + 0.5f);
        const unsigned h = ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) & (H - 1);
        int k = grid[h];
        while (k >= 0 && (fabsf(K[k].p[0] - p[0]) > 0.0006f || fabsf(K[k].p[1] - p[1]) > 0.0006f || fabsf(K[k].p[2] - p[2]) > 0.0006f))
            k = chain[k];
        if (k < 0) {
            k = nk++;
            memcpy(K[k].p, p, 12), K[k].head = -1, chain[k] = grid[h], grid[h] = k;
        }
        at[i] = k;
    }
    for (int t = 0; t < nt && ok; t++) {
        for (int c = 0; c < 3; c++)
            tri[t * 3 + c] = at[P->ix[i0 + t * 3 + c] - (uint32_t)v0];
        const int * v = tri + t * 3;
        const uint32_t w[3] = {P->ix[i0 + t * 3], P->ix[i0 + t * 3 + 1], P->ix[i0 + t * 3 + 2]};
        if (keep == 2 ? telling(&P->v[w[0]]) && telling(&P->v[w[1]]) && telling(&P->v[w[2]]) : keep && facing(&P->v[w[0]]) && facing(&P->v[w[1]]) && facing(&P->v[w[2]])) {
            dead[t] = true;
            ok = people_tri(P, (int)w[0], (int)w[1], (int)w[2]);
            continue;
        }
        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2] || P->v[w[0]].n[3] == -64) {       // (no eyes, no teeth: from here a face is a face)
            dead[t] = true;
            continue;
        }
        live++;
        float a[3], b[3], n[3];
        for (int c = 0; c < 3; c++) {
            a[c] = K[v[1]].p[c] - K[v[0]].p[c], b[c] = K[v[2]].p[c] - K[v[0]].p[c];
            next[t * 3 + c] = K[v[c]].head, K[v[c]].head = t * 3 + c;
        }
        n[0] = a[1] * b[2] - a[2] * b[1], n[1] = a[2] * b[0] - a[0] * b[2], n[2] = a[0] * b[1] - a[1] * b[0];
        const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l < 1e-10f)
            continue;
        for (int c = 0; c < 3; c++)
            n[c] /= l;
        const double d = -(n[0] * K[v[0]].p[0] + n[1] * K[v[0]].p[1] + n[2] * K[v[0]].p[2]);
        for (int c = 0; c < 3; c++)
            quad_add(K[v[c]].q, n, d, l * 0.5);
    }
    // an edge with one triangle on it is the end of a sleeve or a lock of hair: held, or they'd shrink away
    for (int pass = 0; pass < 2 && ok; pass++)
        for (int t = 0; t < nt && ok; t++)
            for (int c = 0; c < 3 && !dead[t] && ok; c++) {
                const int a = tri[t * 3 + c], b = tri[t * 3 + (c + 1) % 3];
                int on = 0;
                for (int k = K[a].head; k >= 0; k = next[k])
                    for (int e = 0; e < 3; e++)
                        on += tri[k / 3 * 3 + e] == b;
                if (!pass && on == 1) {
                    const float * o = K[tri[t * 3 + (c + 2) % 3]].p;
                    float e[3], f[3], n[3];
                    for (int q = 0; q < 3; q++)
                        e[q] = K[b].p[q] - K[a].p[q], f[q] = o[q] - K[a].p[q];
                    const float ee = e[0] * e[0] + e[1] * e[1] + e[2] * e[2] + 1e-12f, ef = (e[0] * f[0] + e[1] * f[1] + e[2] * f[2]) / ee;
                    for (int q = 0; q < 3; q++)
                        n[q] = f[q] - e[q] * ef;
                    const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (l > 1e-7f) {
                        for (int q = 0; q < 3; q++)
                            n[q] /= l;
                        const double d = -(n[0] * K[a].p[0] + n[1] * K[a].p[1] + n[2] * K[a].p[2]);
                        quad_add(K[a].q, n, d, ee * 0.6), quad_add(K[b].q, n, d, ee * 0.6);
                    }
                }
                if (pass && (a < b || on == 1))
                    ok = seam_put(&heap, K, a, b);
            }
    while (ok && live > want && heap.n) {
        const Seam e = heap_get(&heap);
        if (K[e.a].gone || K[e.b].gone || K[e.a].ver + K[e.b].ver != e.ver)
            continue;                   // (one of the two has moved on since)
        // not if it turns what's round it over
        bool over = false;
        for (int side = 0; side < 2 && !over; side++) {
            const int me = side ? e.b : e.a, other = side ? e.a : e.b;
            for (int k = K[me].head; k >= 0 && !over; k = next[k]) {
                const int * v = tri + k / 3 * 3, i = k % 3, b = v[(i + 1) % 3], c = v[(i + 2) % 3];
                if (dead[k / 3] || b == other || c == other)
                    continue;
                float x[3], y[3], z[3], w[3];
                for (int q = 0; q < 3; q++)
                    x[q] = K[b].p[q] - K[me].p[q], y[q] = K[c].p[q] - K[me].p[q], z[q] = K[b].p[q] - e.p[q], w[q] = K[c].p[q] - e.p[q];
                const float n0[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]}, n1[3] = {z[1] * w[2] - z[2] * w[1], z[2] * w[0] - z[0] * w[2], z[0] * w[1] - z[1] * w[0]};
                const float d = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
                over = d < 0.12f * sqrtf((n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2]) * (n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]));
            }
        }
        if (over)
            continue;
        memcpy(K[e.a].p, e.p, 12);
        for (int k = 0; k < 10; k++)
            K[e.a].q[k] += K[e.b].q[k];
        K[e.a].ver++, K[e.b].gone = true;
        int last = -1;
        for (int k = K[e.b].head; k >= 0; k = next[k])
            tri[k] = e.a, last = k;
        if (last >= 0)
            next[last] = K[e.a].head, K[e.a].head = K[e.b].head;
        // what's gone to nothing is out of the list; the rest have new edges
        for (int * from = &K[e.a].head; *from >= 0;) {
            const int t = *from / 3, * v = tri + t * 3;
            if (!dead[t] && (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]))
                dead[t] = true, live--;
            if (dead[t])
                *from = next[*from];
            else
                from = &next[*from];
        }
        for (int k = K[e.a].head; k >= 0 && ok; k = next[k])
            for (int q = 1; q < 3 && ok; q++) {
                const int b = tri[k / 3 * 3 + (k % 3 + q) % 3];
                ok = seam_put(&heap, K, e.a < b ? e.a : b, e.a < b ? b : e.a);
            }
    }
    // each corner left: what was round it as it was made. (Its place in its picture is its nearest neighbour's of before, of the same picture and the same side of a seam as the triangle was: the
    // clothes keep what's on them. They'd one colour a corner, and a white shirt was a heap of grey triangles)
    enum { ROUND = 20, SAME = 12 };
    typedef struct { int n, of[ROUND]; float d[ROUND]; int made[SAME], from[SAME], nmade; } Near;
    Near * round_ = calloc((size_t)nk + 1, sizeof(Near));
    ok = ok && round_;
    for (int k = 0; k < nk; k++)
        put[k] = -1;
    for (int t = 0; t < nt && ok; t++) {
        if (dead[t])
            continue;
        int o[3];
        const CVert * was[3];
        for (int c = 0; c < 3; c++)
            was[c] = &P->v[P->ix[i0 + t * 3 + c]];
        const bool dressed = was[0]->c[3] >> 6 != 3;        // (hair's as it was: solid, its colour a corner - its strands went thin)
        const int pic = was[0]->b[3];
        const float mid[2] = {(was[0]->uv[0] + was[1]->uv[0] + was[2]->uv[0]) / 3.0f, (was[0]->uv[1] + was[1]->uv[1] + was[2]->uv[1]) / 3.0f};
        for (int c = 0; c < 3 && ok && dressed; c++) {
            const int k = tri[t * 3 + c];
            Near * r = &round_[k];
            if (!r->n)
                for (int i = 0; i < nv; i++) {          // (the twenty nearest, once a corner)
                    const CVert * v = &P->v[v0 + i];
                    const float dx = v->p[0] - K[k].p[0], dy = v->p[1] - K[k].p[1], dz = v->p[2] - K[k].p[2], d = dx * dx + dy * dy + dz * dz;
                    if (v->n[3] == -64 || v->c[3] >> 6 == 3 || (r->n == ROUND && d >= r->d[ROUND - 1]))
                        continue;
                    int at_ = r->n < ROUND ? r->n++ : ROUND - 1;
                    for (; at_ > 0 && r->d[at_ - 1] > d; at_--)
                        r->d[at_] = r->d[at_ - 1], r->of[at_] = r->of[at_ - 1];
                    r->d[at_] = d, r->of[at_] = i;
                }
            int best = -1;
            float least = 1e18f, near = 1e9f;
            for (int j = 0; j < r->n; j++)
                if (P->v[v0 + r->of[j]].b[3] == pic)
                    near = fminf(near, sqrtf(r->d[j]));
            for (int j = 0; j < r->n; j++) {
                const CVert * v = &P->v[v0 + r->of[j]];
                if (v->b[3] != pic || sqrtf(r->d[j]) > near + 0.004f)
                    continue;
                const float du = v->uv[0] - mid[0], dv = v->uv[1] - mid[1], e = du * du + dv * dv;
                if (e < least)
                    least = e, best = r->of[j];
            }
            if (best < 0) {                             // (none of that picture close by: the triangle's own corner)
                least = 1e18f;
                for (int q = 0; q < 3; q++) {
                    const float dx = was[q]->p[0] - K[k].p[0], dy = was[q]->p[1] - K[k].p[1], dz = was[q]->p[2] - K[k].p[2], d = dx * dx + dy * dy + dz * dz;
                    if (d < least)
                        least = d, best = (int)(was[q] - (P->v + v0));
                }
            }
            o[c] = -1;
            for (int j = 0; j < r->nmade; j++)
                if (r->from[j] == best)
                    o[c] = r->made[j];
            if (o[c] < 0) {
                float nr[3] = {0, 0, 0};
                const CVert m = P->v[v0 + best];
                for (int j = 0; j < r->n; j++) {
                    const CVert * v = &P->v[v0 + r->of[j]];
                    if (v->n[0] * m.n[0] + v->n[1] * m.n[1] + v->n[2] * m.n[2] > 0)
                        for (int q = 0; q < 3; q++)
                            nr[q] += v->n[q] / (0.01f + sqrtf(r->d[j]));
                }
                const float nl = sqrtf(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]);
                const int to = people_vert(P);          // (this moves them all)
                if (!(ok = to >= 0))
                    break;
                CVert v = m;
                for (int q = 0; q < 3; q++) {
                    v.p[q] = K[k].p[q];
                    if (nl > 1e-4f)
                        v.n[q] = (int8_t)(nr[q] / nl * 127);
                }
                P->v[to] = v;
                o[c] = to;
                if (r->nmade < SAME)
                    r->made[r->nmade] = to, r->from[r->nmade++] = best;
                for (int q = 0; q < 3; q++)
                    was[q] = &P->v[P->ix[i0 + t * 3 + q]];
            }
        }
        if (dressed) {
            ok = ok && people_tri(P, o[0], o[1], o[2]);
            continue;
        }
        for (int c = 0; c < 3 && ok; c++) {
            const int k = tri[t * 3 + c];
            if (put[k] < 0) {
                const int to = people_vert(P);
                ok = to >= 0;
                if (!ok)
                    break;
                float near = 1e9f, col[3] = {0, 0, 0}, nr[3] = {0, 0, 0}, sum = 0;
                int best = 0;
                for (int i = 0; i < nv; i++) {
                    const CVert * v = &P->v[v0 + i];
                    const float dx = v->p[0] - K[k].p[0], dy = v->p[1] - K[k].p[1], dz = v->p[2] - K[k].p[2], d = dx * dx + dy * dy + dz * dz;
                    if (d < near && v->n[3] != -64)
                        near = d, best = i;
                }
                const float r2 = fmaxf(near * 4, 0.03f * 0.03f);
                const CVert m = P->v[v0 + best];
                for (int i = 0; i < nv; i++) {
                    const CVert * v = &P->v[v0 + i];
                    const float dx = v->p[0] - K[k].p[0], dy = v->p[1] - K[k].p[1], dz = v->p[2] - K[k].p[2], d = dx * dx + dy * dy + dz * dz;
                    if (d > r2 || v->n[3] == -64 || v->c[3] >> 6 != m.c[3] >> 6 || v->n[0] * m.n[0] + v->n[1] * m.n[1] + v->n[2] * m.n[2] < 0)
                        continue;
                    const uint8_t * px = pic_at(v->b[3], (const float[2]){v->uv[0] / 4096.0f, v->uv[1] / 4096.0f});
                    const float w = 1.001f - d / r2;
                    for (int q = 0; q < 3; q++)
                        col[q] += w * px[q] / 255.0f * v->c[q], nr[q] += w * v->n[q];
                    sum += w;
                }
                CVert v = m;
                const float nl = sqrtf(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]) + 1e-6f;
                for (int q = 0; q < 3; q++) {
                    v.p[q] = K[k].p[q];
                    if (sum > 0)
                        v.n[q] = (int8_t)(nr[q] / nl * 127), v.c[q] = (uint8_t)fminf(255, col[q] / sum);
                }
                v.uv[0] = v.uv[1] = 2048, v.b[3] = 0;           // (the first picture is white)
                v.c[3] |= 63;
                P->v[to] = v;
                put[k] = to;
            }
            o[c] = put[k];
        }
        ok = ok && people_tri(P, o[0], o[1], o[2]);
    }
    free(at), free(grid), free(chain), free(tri), free(next), free(put), free(dead), free(K), free(heap.h), free(round_);
    return ok;
}

// One body as the bake has it, the bare skin its clothes cover left out: whole, or the far one, in a quarter of the triangles (those have mouths that don't shut and
// throats with holes in them: nothing for whoever stands beside the lens)
static bool people_layer(People * P, int which, const char * dir, bool whole)
{
    char path[800];
    long size = 0;
    snprintf(path, sizeof(path), whole ? "%s%s.b3d" : "%sfar/%s.b3d", dir, body_of[which].name);
    uint8_t * d = file_all(path, &size);
    if (!d || size < (whole ? 32 : 8) || memcmp(d, whole ? "B3D2" : "B3F1", 4)) {
        free(d);
        return false;
    }
    int32_t np;
    memcpy(&np, d + 4, 4);
    np = np < 0 ? 0 : np > 80 ? 80 : np;
    FarPart * parts = calloc((size_t)np + 1, sizeof(FarPart));
    Cloth g = {malloc(CELLS * sizeof(int)), NULL, NULL, 0, 0};
    bool ok = parts && g.head;
    long at = whole ? 32 : 8;
    int n = 0;
    for (int i = 0; i < np && ok; i++) {
        char tex[33] = {0};
        int32_t c[3];
        if (at + 44 > size)
            break;
        memcpy(tex, d + at, 32), memcpy(c, d + at + 32, 12);
        at += 44;
        const size_t vb = (size_t)c[0] * sizeof(FarVert), ib = (size_t)c[1] * 6;
        if (c[0] <= 0 || c[0] > 65535 || c[1] <= 0 || c[1] > 65535 || at + (long)(vb + ib) > size)
            break;
        FarPart * p = &parts[n];
        p->v = malloc(vb), p->ix = malloc(ib);
        if (!p->v || !p->ix) {
            free(p->v), free(p->ix);
            p->v = NULL, p->ix = NULL;
            ok = false;
            break;
        }
        memcpy(p->v, d + at, vb), memcpy(p->ix, d + at + vb, ib);
        at += (long)(vb + ib);
        p->vc = c[0], p->tc = c[1];
        int low = 255, faces = 0, other = 0;
        float mid = 0;
        for (int k = 0; k < p->vc; k++)
            low = p->v[k].j[0] < low ? p->v[k].j[0] : low, mid += p->v[k].p[1] / p->vc, faces += p->v[k].j[0] >= 63 && p->v[k].j[0] < 93, other += p->v[k].j[0] != 6 && (p->v[k].j[0] < 63 || p->v[k].j[0] > 92);
        for (int k = 0; k < p->tc * 3; k++)
            p->ix[k] = p->ix[k] < p->vc ? p->ix[k] : 0;
        if (low >= 106) {               // (the drums, the sticks)
            free(p->v), free(p->ix);
            p->v = NULL, p->ix = NULL;
            continue;
        }
        p->kind = band3d_part_paint(body_of[which].name, i, p->f);
        p->kind = p->kind > 3 ? 0 : p->kind;
        p->skin = strstr(tex, "casey_00") || strstr(tex, "axel_00") || strstr(tex, "axel_01");
        p->garment = faces && !other && p->kind != 2 && p->kind != 3 ? -64 : p->kind != 1 ? 0 : mid > 1.08f ? 127 : mid > 0.24f ? 0 : -127;     // (-64: eyes, teeth, lashes)
        p->pic = pic_of(dir, tex);
        int full = 0;
        for (int k = 0; k < PIC * PIC; k += 7)
            full += pics[p->pic].px[k * 4 + 3] > 200;
        p->solid = full / (float)(PIC * PIC / 7);
        n++;
    }
    // the clothes in a net of small boxes
    for (int i = 0; i < CELLS && ok; i++)
        g.head[i] = -1;
    for (int i = 0; i < n && ok; i++) {
        const FarPart * p = &parts[i];
        for (int t = 0; t < p->tc && !p->skin && p->kind != 3 && ok; t++) {
            const uint16_t * tri = p->ix + t * 3;
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, uv[2] = {0, 0};
            bool there = true;
            for (int k = 0; k < 3; k++) {
                const FarVert * v = &p->v[tri[k]];
                for (int c = 0; c < 3; c++)
                    lo[c] = fminf(lo[c], v->p[c]), hi[c] = fmaxf(hi[c], v->p[c]);
                uv[0] += v->uv[0] / 3, uv[1] += v->uv[1] / 3;
                there &= pic_at(p->pic, v->uv)[3] > 160;
            }
            if (!there || pic_at(p->pic, uv)[3] < 160)
                continue;           // (a hole in it shows what's under)
            int a[3], b[3];
            for (int c = 0; c < 3; c++)
                a[c] = (int)floorf(lo[c] / CELL), b[c] = (int)floorf(hi[c] / CELL);
            if ((b[0] - a[0] + 1) * (b[1] - a[1] + 1) * (b[2] - a[2] + 1) > 27)
                continue;
            for (int x = a[0]; x <= b[0] && ok; x++)
                for (int y = a[1]; y <= b[1] && ok; y++)
                    for (int z = a[2]; z <= b[2] && ok; z++) {
                        if (g.n == g.cap) {
                            const int cap = g.cap ? g.cap * 2 : 16384;
                            int * nx = realloc(g.next, (size_t)cap * sizeof(int));
                            g.next = nx ? nx : g.next;
                            uint32_t * tr = nx ? realloc(g.tri, (size_t)cap * 4) : NULL;
                            g.tri = tr ? tr : g.tri;
                            ok = tr != NULL;
                            if (!ok)
                                break;
                            g.cap = cap;
                        }
                        const unsigned h = cell_of(x, y, z);
                        g.tri[g.n] = (uint32_t)i << 16 | (uint32_t)t, g.next[g.n] = g.head[h], g.head[h] = g.n++;
                    }
        }
    }
    int * put = ok ? malloc(65536 * sizeof(int)) : NULL;
    ok = ok && put;
    for (int i = 0; i < n && ok; i++) {
        FarPart * p = &parts[i];
        for (int k = 0; k < p->vc; k++)
            put[k] = -1;
        for (int t = 0; t < p->tc && ok; t++) {
            const uint16_t * tri = p->ix + t * 3;
            if (p->skin && p->v[tri[0]].p[1] < 1.56f) {     // (never the face)
                float o[3] = {0, 0, 0}, nn[3] = {0, 0, 0};
                for (int k = 0; k < 3; k++)
                    for (int c = 0; c < 3; c++)
                        o[c] += p->v[tri[k]].p[c] / 3, nn[c] += p->v[tri[k]].n[c];
                const float l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]) + 1e-6f;
                bool hid = true, some = false;
                nn[0] /= l, nn[1] /= l, nn[2] /= l;
                for (int k = 0; k < 4; k++) {
                    float q[3];
                    for (int c = 0; c < 3; c++)
                        q[c] = k ? p->v[tri[k - 1]].p[c] * 0.9f + o[c] * 0.1f : o[c];
                    const bool in = covered(parts, &g, q, nn);
                    hid &= in, some |= in;
                }
                if (hid)
                    continue;
                if (some)           // (half under a sleeve's end: in a little, or it comes through as they move)
                    for (int k = 0; k < 3; k++) {
                        FarVert * v = &p->v[tri[k]];
                        if (v->j[3] != 255 && covered(parts, &g, v->p, v->n)) {
                            for (int c = 0; c < 3; c++)
                                v->p[c] -= v->n[c] * 0.02f;
                            v->j[3] = 255;
                        }
                    }
            }
            for (int k = 0; k < 3 && ok; k++)
                if (put[tri[k]] < 0) {
                    ok = (put[tri[k]] = people_vert(P)) >= 0;
                    if (!ok)
                        break;
                }
            ok = ok && people_tri(P, put[tri[0]], put[tri[1]], put[tri[2]]);
        }
        for (int k = 0; k < p->vc && ok; k++) {
            if (put[k] < 0)
                continue;
            const FarVert * v = &p->v[k];
            CVert * o = &P->v[put[k]];
            memset(o, 0, sizeof(*o));
            memcpy(o->p, v->p, 12);
            for (int c = 0; c < 3; c++) {
                o->n[c] = (int8_t)(fmaxf(-1, fminf(1, v->n[c])) * 127);
                o->c[c] = (uint8_t)fminf(255, p->f[c] * 128);
            }
            o->n[3] = p->garment;
            for (int c = 0; c < 2; c++)
                o->uv[c] = (int16_t)(fmaxf(-7.99f, fminf(7.99f, v->uv[c])) * 4096);
            int b0 = bone_to(v->j[0]), b1 = v->w[1] ? bone_to(v->j[1]) : b0;
            b0 = b0 < 0 ? b1 : b0, b1 = b1 < 0 ? b0 : b1;
            if (b0 < 0)             // (a trinket on a bone of its own: by where it is)
                b0 = b1 = v->p[1] > 1.56f ? P_HEAD : v->p[1] > 1.2f || fabsf(v->p[0]) < 0.2f ? (v->p[1] > 1.2f ? P_CHEST : P_PELVIS) : P_SIDE + (v->p[0] > 0 ? S_N : 0) + S_FORE;
            const int sum = v->w[0] + v->w[1];
            o->b[0] = (uint8_t)b0, o->b[1] = (uint8_t)b1, o->b[2] = (uint8_t)(sum ? v->w[0] * 255 / sum : 255), o->b[3] = (uint8_t)p->pic;
            o->c[3] = (uint8_t)(p->kind << 6 | (p->kind == 3 ? v->w[3] : 255) >> 2);
        }
    }
    for (int i = 0; i < n; i++)
        free(parts ? parts[i].v : NULL), free(parts ? parts[i].ix : NULL);
    free(parts), free(g.head), free(g.next), free(g.tri), free(put), free(d);
    return ok;
}

static bool people_body(People * P, int which, const char * dir)
{
    int v0 = P->nv, i0 = P->ni;
    const bool whole = people_layer(P, which, dir, true);
    if (!whole)                         // (none in this bake: the far one there too)
        P->nv = v0, P->ni = i0;
    P->lod[which][0].first = (uint32_t)i0, P->lod[which][0].n = (uint32_t)(P->ni - i0);
    v0 = P->nv, i0 = P->ni;
    bool ok = people_layer(P, which, dir, false);
    P->lod[which][1].first = (uint32_t)i0, P->lod[which][1].n = (uint32_t)(P->ni - i0);
    if (!whole)
        P->lod[which][0] = P->lod[which][1];
    const int far_v = P->nv - v0, far_i = P->ni - i0;
    static const int want[LODS] = {0, 0, 900, 560, 210};
    for (int l = 2; l < LODS && ok; l++) {
        P->lod[which][l].first = (uint32_t)P->ni;
        ok = people_coarse(P, v0, far_v, i0, far_i, want[l], l < 4 ? 4 - l : 0);
        P->lod[which][l].n = (uint32_t)P->ni - P->lod[which][l].first;
    }
    if (getenv("GHV_CROWDLOG"))
        plat_log("crowd3d: %s: %u, %u, %u, %u, %u triangles", body_of[which].name, P->lod[which][0].n / 3, P->lod[which][1].n / 3, P->lod[which][2].n / 3, P->lod[which][3].n / 3,
                 P->lod[which][4].n / 3);
    return ok;
}

static bool people_make(People * P)
{
    const char * dir = disc_band_dir();
    memset(P, 0, sizeof(*P));
    if (!dir)
        return false;
    npics = 0;
    pics[0].px = malloc(PIC * PIC * 4);
    if (!pics[0].px)
        return false;
    memset(pics[0].px, 255, PIC * PIC * 4);
    snprintf(pics[0].name, sizeof(pics[0].name), "white");
    npics = 1;
    int made = 0;
    for (int i = 0; i < BODIES; i++)
        made += people_body(P, i, dir);
    P->npic = npics;
    return made == BODIES;
}

static void pics_free(void)
{
    for (int i = 0; i < npics; i++)
        free(pics[i].px), pics[i].px = NULL;
    npics = 0;
}

static void people_free(People * P)
{
    free(P->v), free(P->ix), free(P->dxt);
    memset(P, 0, sizeof(*P));
}

// their pictures packed for the graphics card, in every size it wants (a hole stays as big in the small ones: hair went thin with distance)
static bool people_pack(People * P)
{
    size_t all = 0;
    for (int l = 0; l < MIPS; l++)
        all += dxt_bytes(P->npic, l);
    P->dxt = malloc(all);
    uint8_t * a = malloc(PIC * PIC * 4);
    if (!P->dxt || !a) {
        free(a);
        return false;
    }
    for (int i = 0; i < P->npic; i++) {
        memcpy(a, pics[i].px, PIC * PIC * 4);
        int solid = 0;
        for (int k = 0; k < PIC * PIC; k++)
            solid += a[k * 4 + 3] > 110;
        size_t base = 0;
        for (int l = 0, s = PIC; l < MIPS; l++, s /= 2) {
            float up = 1;
            if (l) {
                for (int y = 0; y < s; y++)
                    for (int x = 0; x < s; x++)
                        for (int c = 0; c < 4; c++)
                            a[(y * s + x) * 4 + c] = (uint8_t)((a[(2 * y * 2 * s + 2 * x) * 4 + c] + a[(2 * y * 2 * s + 2 * x + 1) * 4 + c] + a[((2 * y + 1) * 2 * s + 2 * x) * 4 + c] +
                                                                a[((2 * y + 1) * 2 * s + 2 * x + 1) * 4 + c] + 2) / 4);
                // (how much brighter its alpha has to be for as much of it to show)
                const float want = solid / (float)(PIC * PIC);
                for (int t = 0; t < 12 && want < 0.98f; t++) {
                    int k = 0;
                    for (int j = 0; j < s * s; j++)
                        k += a[j * 4 + 3] * up > 110;
                    if (k >= want * s * s)
                        break;
                    up *= 1.12f;
                }
            }
            uint8_t * out = P->dxt + base + dxt_bytes(1, l) * (size_t)i;
            for (int y = 0; y < s; y += 4)
                for (int x = 0; x < s; x += 4, out += 16) {
                    uint8_t b[64];
                    for (int k = 0; k < 16; k++) {
                        memcpy(b + k * 4, a + ((y + k / 4) * s + x + k % 4) * 4, 4);
                        const float q = b[k * 4 + 3] * up;
                        b[k * 4 + 3] = (uint8_t)(q > 255 ? 255 : q);
                    }
                    stb_compress_dxt_block(out, b, 1, STB_DXT_NORMAL);
                }
            base += dxt_bytes(P->npic, l);
        }
    }
    free(a);
    return true;
}

// ------------------------------------------------------------------------------------------------------- how they move
// a turn: three rows. Columns are where the model's right, up and back go
static inline void m3_mul(const float a[9], const float b[9], float o[9])
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            o[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
}

static inline void m3_v(const float m[9], const float v[3], float o[3])
{
    const float x = v[0], y = v[1], z = v[2];
    for (int r = 0; r < 3; r++)
        o[r] = m[r * 3] * x + m[r * 3 + 1] * y + m[r * 3 + 2] * z;
}

static inline float v3_dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void v3_cross(const float a[3], const float b[3], float o[3])
{
    const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x, o[1] = y, o[2] = z;
}
static inline float v3_unit(float v[3])
{
    const float l = sqrtf(v3_dot(v, v));
    if (l > 1e-6f)
        v[0] /= l, v[1] /= l, v[2] /= l;
    return l;
}

// bent forward by x (towards -z), round by y, over to the side by z
static void m3_rot(float x, float y, float z, float o[9])
{
    const float cx = cosf(x), sx = -sinf(x), cy = cosf(y), sy = sinf(y), cz = cosf(z), sz = sinf(z);
    const float Y[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy}, X[9] = {1, 0, 0, 0, cx, -sx, 0, sx, cx}, Z[9] = {cz, -sz, 0, sz, cz, 0, 0, 0, 1};
    float t[9];
    m3_mul(X, Z, t);
    m3_mul(Y, t, o);
}

static void m3_about(const float a[3], float r, float o[9])
{
    const float c = cosf(r), s = sinf(r), k = 1 - c, x = a[0], y = a[1], z = a[2];
    o[0] = c + x * x * k, o[1] = x * y * k - z * s, o[2] = x * z * k + y * s;
    o[3] = y * x * k + z * s, o[4] = c + y * y * k, o[5] = y * z * k - x * s;
    o[6] = z * x * k - y * s, o[7] = z * y * k + x * s, o[8] = c + z * z * k;
}

// the turn that takes one pair of ways at right angles (h0, d0) onto another (h1, d1)
static void m3_pair(const float h0[3], const float d0[3], const float h1[3], const float d1[3], float o[9])
{
    float a[3], b[3];
    v3_cross(h0, d0, a), v3_cross(h1, d1, b);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            o[r * 3 + c] = h1[r] * h0[c] + d1[r] * d0[c] + b[r] * a[c];
}

// part of the way from one turn to another (near enough for a helper bone: mixed, and squared up)
static void m3_mix(const float a[9], const float b[9], float t, float o[9])
{
    float x[3], y[3], z[3];
    for (int r = 0; r < 3; r++)
        x[r] = a[r * 3] + (b[r * 3] - a[r * 3]) * t, y[r] = a[r * 3 + 1] + (b[r * 3 + 1] - a[r * 3 + 1]) * t;
    v3_unit(y);
    const float d = v3_dot(x, y);
    for (int k = 0; k < 3; k++)
        x[k] -= y[k] * d;
    v3_unit(x);
    v3_cross(x, y, z);
    for (int r = 0; r < 3; r++)
        o[r * 3] = x[r], o[r * 3 + 1] = y[r], o[r * 3 + 2] = z[r];
}

// a bone: turned by R, its joint (modelled at j) now at p
static void bone_put(float * pal, int b, const float R[9], const float p[3], const float j[3])
{
    float t[3], * o = pal + b * 12;
    m3_v(R, j, t);
    for (int r = 0; r < 3; r++)
        o[r * 4] = R[r * 3], o[r * 4 + 1] = R[r * 3 + 1], o[r * 4 + 2] = R[r * 3 + 2], o[r * 4 + 3] = p[r] - t[r];
}

static void bone_at(const float R[9], const float p[3], const float j[3], const float q[3], float o[3])     // (where q, modelled there, is on it)
{
    const float d[3] = {q[0] - j[0], q[1] - j[1], q[2] - j[2]};
    m3_v(R, d, o);
    for (int c = 0; c < 3; c++)
        o[c] += p[c];
}

// How somebody stands: all of it can be mixed with another, so one move goes into the next by itself
typedef struct {
    float root[3], hop;         // the hips off their place (aside, up, forward), and all of them off the floor
    float turn, lean, tip;      // the hips: round, forward, over to the side
    float bend, side, twist;    // the back, the same
    float nod, look, cock;      // the head: down, round, over
    float hand[2][3];           // the wrists from between the shoulders, in arm's lengths: across (+ outwards for each), up, forward
    float out[2];               // the elbows: 0 hanging, 1 out to the side
    float pole[2][3];           // or the way each points, across the line from the shoulder to the hand (outwards, up, back): stance_of works it out of that
    float palm[2][3];           // the way the palms face (+ outwards, up, forward)
    float up[2];                // 1: that arm by the upright and the way they face, whatever their back's doing (a fist in the air); 0: by their chest
    float curl[2][4];           // thumb, first finger, the middle two, the little one: 0 straight, 1 closed
    float step[2][2];           // the feet off their places: outwards, forward
    float lift[2], heel[2];     // each off the floor, and its heel up by so much of a turn
    float toes;                 // pointing down (off the floor)
    float shrug[2];
} Stance;

static void stance_pose(const Joints * J, const Stance * s, float * pal, float hands[2][3])
{
    float Rp[9], Rs[9], R[9], Q[9], p[3], at[3], pelvis[3];
    m3_rot(s->lean, s->turn, s->tip, Rp);
    for (int c = 0; c < 3; c++)
        pelvis[c] = J->pelvis[c] + (c == 2 ? -s->root[2] : s->root[c]);
    pelvis[1] += s->hop;
    bone_put(pal, P_PELVIS, Rp, pelvis, J->pelvis);
    // the back: a third of its bend at each of its joints
    m3_rot(s->bend / 3, s->twist / 3, s->side / 3, Rs);
    m3_mul(Rp, Rs, R);
    bone_at(Rp, pelvis, J->pelvis, J->waist, p);
    bone_put(pal, P_WAIST, R, p, J->waist);
    bone_at(R, p, J->waist, J->spine, at);
    m3_mul(R, Rs, Q);
    bone_put(pal, P_SPINE, Q, at, J->spine);
    bone_at(Q, at, J->spine, J->chest, p);
    float C[9], chest[3] = {p[0], p[1], p[2]};
    m3_mul(Q, Rs, C);
    bone_put(pal, P_CHEST, C, chest, J->chest);
    bone_at(C, chest, J->chest, J->neck, p);
    m3_rot(s->nod * 0.45f, s->look * 0.4f, s->cock * 0.4f, Rs);
    m3_mul(C, Rs, R);
    bone_put(pal, P_NECK, R, p, J->neck);
    bone_at(R, p, J->neck, J->head, at);
    m3_rot(s->nod * 0.55f, s->look * 0.6f, s->cock * 0.6f, Rs);
    float H[9];
    m3_mul(R, Rs, H);
    bone_put(pal, P_HEAD, H, at, J->head);
    // (long hair hangs: it goes half as far as the head that has it)
    m3_mix(H, C, 0.5f, Q);
    bone_put(pal, P_HAIR, Q, at, J->head);
    const float mid[3] = {0, J->shoulder[1], J->shoulder[2]};
    float middle[3], Up_[9];
    bone_at(C, chest, J->chest, mid, middle);
    m3_rot(0, s->turn * 0.6f + s->twist * 0.5f, 0, Up_);
    for (int side = 0; side < 2; side++) {
        float A_[9];                                    // (what this arm goes by)
        if (s->up[side] > 0.999f)
            memcpy(A_, Up_, sizeof(A_));
        else if (s->up[side] > 0.001f)
            m3_mix(C, Up_, s->up[side], A_);
        else
            memcpy(A_, C, sizeof(A_));
        const float x = side ? -1 : 1;                  // (the joints are the left's)
        float * b = pal + (P_SIDE + side * S_N) * 12;
        #define MINE(name, q) const float name[3] = {(q)[0] * x, (q)[1], (q)[2]}
        MINE(cl, J->clav);
        MINE(sh, J->shoulder);
        MINE(el, J->elbow);
        MINE(wr, J->wrist);
        float d0[3] = {el[0] - sh[0], el[1] - sh[1], el[2] - sh[2]}, f0[3] = {wr[0] - el[0], wr[1] - el[1], wr[2] - el[2]};
        const float a = v3_unit(d0), f = v3_unit(f0), len = a + f, sgn = side ? 1 : -1;       // (outwards)
        // the shoulder goes up with the arm: a third of what's over level, and what it's told
        const float up_ = s->hand[side][1], lift = s->shrug[side] + 0.42f * fmaxf(0, fminf(1, (up_ + 0.15f) / 1.0f));
        m3_rot(0, 0, sgn * lift, Rs);
        m3_mul(C, Rs, R);
        bone_at(C, chest, J->chest, cl, p);
        bone_put(b, S_CLAV, R, p, cl);
        float S[3], T[3], u[3];
        bone_at(R, p, cl, sh, S);
        const float want[3] = {s->hand[side][0] * sgn * len, s->hand[side][1] * len, -s->hand[side][2] * len};
        m3_v(A_, want, T);
        for (int c = 0; c < 3; c++)
            T[c] += middle[c], u[c] = T[c] - S[c];
        float L = v3_unit(u);
        L = fmaxf(fabsf(a - f) + 0.09f, fminf(len * 0.992f, L));
        // where the elbow goes: hanging down and back, or out
        const float pole[3] = {sgn * s->pole[side][0], s->pole[side][1], s->pole[side][2]};
        float w[3], E[3], dU[3], dF[3], h[3];
        m3_v(A_, pole, w);
        const float wu = v3_dot(w, u);
        for (int c = 0; c < 3; c++)
            w[c] -= u[c] * wu;
        v3_unit(w);
        const float along = (a * a + L * L - f * f) / (2 * L), off = sqrtf(fmaxf(1e-6f, a * a - along * along));
        for (int c = 0; c < 3; c++)
            E[c] = S[c] + u[c] * along + w[c] * off, T[c] = S[c] + u[c] * L;
        for (int c = 0; c < 3; c++)
            dU[c] = E[c] - S[c], dF[c] = T[c] - E[c];
        v3_unit(dU), v3_unit(dF);
        // the crease: across the arm, and at right angles to the way the elbow points
        v3_cross(w, u, h);
        v3_unit(h);
        float h0[3] = {0.70710678f * (side ? 1 : 1), side ? 0.70710678f : -0.70710678f, 0}, h1[3], hq;
        if (side)
            h0[0] = 0.70710678f;
        hq = v3_dot(h0, d0);
        for (int c = 0; c < 3; c++)
            h0[c] -= d0[c] * hq;
        v3_unit(h0);
        hq = v3_dot(h, dU);
        for (int c = 0; c < 3; c++)
            h1[c] = h[c] - dU[c] * hq;
        v3_unit(h1);
        float Up[9], Swing[9], Top[9];
        m3_pair(h0, d0, h1, dU, Up);
        // the shortest way the arm could have come from the shoulder's, and how much of the roll that leaves the top of it takes: a sleeve isn't wrung
        {
            float d1[3], ax[3], M[9];
            m3_v(R, d0, d1);
            v3_cross(d1, dU, ax);
            const float sn = v3_unit(ax), cs = v3_dot(d1, dU);
            m3_about(ax, atan2f(sn, cs), M);
            m3_mul(M, R, Swing);
        }
        m3_mix(Swing, Up, 0.30f, Top);
        bone_put(b, S_TOP, Top, S, sh);
        m3_mix(Swing, Up, 0.68f, Top);
        bone_put(b, S_MID, Top, S, sh);
        bone_put(b, S_UPPER, Up, S, sh);
        // the forearm: the same crease
        float g0[3], g1[3], Fo[9];
        hq = v3_dot(h0, f0);
        for (int c = 0; c < 3; c++)
            g0[c] = h0[c] - f0[c] * hq;
        v3_unit(g0);
        hq = v3_dot(h, dF);
        for (int c = 0; c < 3; c++)
            g1[c] = h[c] - dF[c] * hq;
        v3_unit(g1);
        m3_pair(g0, f0, g1, dF, Fo);
        bone_put(b, S_FORE, Fo, E, el);
        // the palm: turned about the forearm to face where it should, as far as a wrist goes, half of it along the forearm
        const float pn0[3] = {-sgn * 0.70710678f, -0.70710678f, 0};
        float pn[3], pw[3], cr[3], M[9], Ha[9];
        const float want_p[3] = {s->palm[side][0] * sgn, s->palm[side][1], -s->palm[side][2]};
        m3_v(Fo, pn0, pn);
        m3_v(A_, want_p, pw);
        const float pq = v3_dot(pw, dF);
        for (int c = 0; c < 3; c++)
            pw[c] -= dF[c] * pq;
        float turn = 0;
        if (v3_unit(pw) > 0.05f) {
            v3_cross(pn, pw, cr);
            turn = atan2f(v3_dot(cr, dF), v3_dot(pn, pw));
            turn = turn > 1.9f ? 1.9f : turn < -1.9f ? -1.9f : turn;
        }
        m3_about(dF, turn * 0.5f, M);
        m3_mul(M, Fo, Ha);
        bone_put(b, S_TWIST, Ha, E, el);
        m3_about(dF, turn, M);
        m3_mul(M, Fo, Ha);
        bone_put(b, S_HAND, Ha, T, wr);
        for (int c = 0; c < 3 && hands; c++)
            hands[side][c] = T[c] + dF[c] * 0.12f;
        // the fingers close about the hand's own crease (the model's back), the thumb over them
        for (int k = 0; k < 4; k++) {
            const float * j0 = k ? J->finger[k - 1][0] : J->thumb[0], * j1 = k ? J->finger[k - 1][1] : J->thumb[1];
            MINE(k0, j0);
            MINE(k1, j1);
            const float c_ = s->curl[side][k];
            float ax0[3] = {0, 0, -sgn}, A[9], B[9], p0[3], p1[3];
            if (!k)
                memcpy(ax0, f0, sizeof(ax0)), ax0[0] *= -sgn, ax0[1] *= -sgn, ax0[2] *= -sgn;
            m3_about(ax0, c_ * (k ? 1.45f : 0.75f) + (k ? 0.10f : 0), M);
            m3_mul(Ha, M, A);
            bone_at(Ha, T, wr, k0, p0);
            const int to = k ? S_INDEX + (k - 1) * 2 : S_THUMB;
            bone_put(b, to, A, p0, k0);
            const float ax1[3] = {0, 0, -sgn};
            m3_about(ax1, c_ * (k ? 1.75f : 0.8f) + (k ? 0.12f : 0), M);
            m3_mul(A, M, B);
            bone_at(A, p0, k0, k1, p1);
            bone_put(b, to + 1, B, p1, k1);
        }
        // the leg: the foot where it stands, the knee forward and a little out
        MINE(hi, J->hip);
        MINE(kn, J->knee);
        MINE(an, J->ankle);
        MINE(tq, J->toe);
        float t0[3] = {kn[0] - hi[0], kn[1] - hi[1], kn[2] - hi[2]}, s0[3] = {an[0] - kn[0], an[1] - kn[1], an[2] - kn[2]}, hip[3], foot[3], k_[3], v[3], tw[3], sd[3], hn[3];
        const float ta = v3_unit(t0), sa = v3_unit(s0);
        bone_at(Rp, pelvis, J->pelvis, hi, hip);
        foot[0] = an[0] + sgn * s->step[side][0], foot[1] = an[1] + s->hop + s->lift[side] + s->toes * 0.05f, foot[2] = an[2] - s->step[side][1];
        for (int c = 0; c < 3; c++)
            v[c] = foot[c] - hip[c];
        float LL = v3_unit(v);
        if (LL > (ta + sa) * 0.998f) {                      // (further than it goes: the foot comes up)
            LL = (ta + sa) * 0.998f;
            for (int c = 0; c < 3; c++)
                foot[c] = hip[c] + v[c] * LL;
        }
        LL = fmaxf(LL, fabsf(ta - sa) + 0.1f);
        float kw[3] = {sgn * 0.22f + sinf(s->turn) * -0.6f, 0, -1};
        const float kd = v3_dot(kw, v);
        for (int c = 0; c < 3; c++)
            kw[c] -= v[c] * kd;
        v3_unit(kw);
        const float kx = (ta * ta + LL * LL - sa * sa) / (2 * LL), ko = sqrtf(fmaxf(1e-6f, ta * ta - kx * kx));
        for (int c = 0; c < 3; c++)
            k_[c] = hip[c] + v[c] * kx + kw[c] * ko;
        for (int c = 0; c < 3; c++)
            tw[c] = k_[c] - hip[c], sd[c] = foot[c] - k_[c];
        v3_unit(tw), v3_unit(sd);
        v3_cross(kw, v, hn);
        v3_unit(hn);
        float l0[3] = {-1, 0, 0}, l1[3], m0[3], m1[3], Th[9], Sh[9], Fo_[9];
        float lq = v3_dot(l0, t0), lr = v3_dot(hn, tw), ls = v3_dot(l0, s0), lt = v3_dot(hn, sd);
        for (int c = 0; c < 3; c++)
            m0[c] = l0[c] - s0[c] * ls, m1[c] = hn[c] - sd[c] * lt, l1[c] = hn[c] - tw[c] * lr;
        for (int c = 0; c < 3; c++)
            l0[c] -= t0[c] * lq;
        v3_unit(l0), v3_unit(l1), v3_unit(m0), v3_unit(m1);
        m3_pair(l0, t0, l1, tw, Th);
        m3_pair(m0, s0, m1, sd, Sh);
        bone_put(b, S_THIGH, Th, hip, hi);
        m3_mix(Rp, Th, 0.88f, Q);
        bone_put(b, S_HIP, Q, hip, hi);
        m3_mix(Rp, Th, 0.5f, Q);
        bone_put(b, S_SEAT, Q, hip, hi);
        bone_put(b, S_SHIN, Sh, k_, kn);
        m3_rot(s->toes * 0.7f + s->heel[side], sgn * -0.10f, 0, Fo_);
        bone_put(b, S_FOOT, Fo_, foot, an);
        float tp[3];
        bone_at(Fo_, foot, an, tq, tp);
        bone_put(b, S_TOE, Fo_, tp, tq);
        #undef MINE
    }
}

// ---- the moves. b: the beat they're on (their own: a little before or after the band's); r: four numbers of theirs, 0..1; go: how far into it they are
enum { MV_NOD, MV_POCKETS, MV_SWAY, MV_CLAP, MV_FIST, MV_HORNS, MV_CLAP_UP, MV_WAVE, MV_JUMP, MV_BANG, MV_VEE, MV_REACH, MV_PHONE, MV_SHOUT, MV_ARMS_CROSSED, MV_WAIT, MV_GROAN, MOVES };

static inline float on_beat(float b, float k)       // 1 on the beat, 0 half way to the next: the bigger k the shorter
{
    return powf(0.5f + 0.5f * cosf(b * 6.2831853f), k);
}
static inline float swing(float b)      // side to side, two beats there and back
{
    return sinf(b * 3.1415927f);
}

static void stance_own(int move, float b, const float r[4], int side, float go, Stance * s)
{
    memset(s, 0, sizeof(*s));
    const int o = 1 - side;             // (the other hand)
    const float hit = on_beat(b, 1.3f), sw = swing(b), am = 0.8f + 0.4f * r[1];
    // to begin with: on their feet, their weight going from one to the other, their arms hanging
    s->root[0] = 0.028f * sw * am, s->root[1] = -0.018f - 0.030f * hit * go * am, s->tip = 0.045f * sw * am;
    s->side = -0.05f * sw * am, s->bend = 0.05f, s->nod = 0.03f + (0.05f + 0.14f * go) * hit * am;
    s->look = 0.10f * (r[2] - 0.5f), s->cock = 0.04f * sw;
    for (int h = 0; h < 2; h++) {
        s->hand[h][0] = 0.37f + 0.02f * sw * (h ? 1 : -1), s->hand[h][1] = -0.955f, s->hand[h][2] = 0.10f + 0.03f * hit;
        s->palm[h][0] = -1, s->out[h] = 0.12f;
        for (int k = 0; k < 4; k++)
            s->curl[h][k] = k ? 0.30f : 0.15f;
        s->step[h][0] = -0.03f + 0.03f * r[3], s->step[h][1] = (h == side ? 0.05f : -0.03f) * r[2];
    }
    #define HAND(h, x, y, z) (s->hand[h][0] = (x), s->hand[h][1] = (y), s->hand[h][2] = (z))
    #define PALM(h, x, y, z) (s->palm[h][0] = (x), s->palm[h][1] = (y), s->palm[h][2] = (z))
    #define CURL(h, t, a, m, l) (s->curl[h][0] = (t), s->curl[h][1] = (a), s->curl[h][2] = (m), s->curl[h][3] = (l))
    switch (move) {
    case MV_NOD:                        // (one hand up at a belt now and then)
        if (r[3] > 0.6f)
            HAND(side, 0.35f, -0.72f, 0.17f), s->out[side] = 0.6f, CURL(side, 0.3f, 0.7f, 0.7f, 0.7f);
        break;
    case MV_POCKETS:
        for (int h = 0; h < 2; h++)
            HAND(h, 0.37f, -0.70f, 0.16f), s->out[h] = 0.6f, CURL(h, 0.5f, 0.6f, 0.6f, 0.6f);
        break;
    case MV_SWAY:                       // (arms bent, swinging with them)
        s->root[0] *= 2.0f, s->twist = 0.14f * sw, s->turn = -0.10f * sw;
        for (int h = 0; h < 2; h++)
            HAND(h, 0.40f, -0.42f + 0.05f * hit, 0.42f + 0.10f * sw * (h ? 1 : -1)), s->out[h] = 0.35f, CURL(h, 0.4f, 0.7f, 0.7f, 0.7f);
        break;
    case MV_CLAP: {
        const float c = on_beat(b, 2.2f), d = 0.13f + 0.24f * (1 - c);
        for (int h = 0; h < 2; h++)
            HAND(h, d, -0.20f + 0.05f * c, 0.60f), PALM(h, -1, 0.1f, 0.15f), CURL(h, 0.1f, 0.08f, 0.08f, 0.1f), s->out[h] = 0.42f;
        break;
    }
    case MV_FIST:
    case MV_HORNS: {                    // an arm up, punched out on the beat
        const float e = on_beat(b, 1.6f);
        HAND(side, 0.46f - 0.12f * e, 0.30f + 0.60f * e * am, 0.44f - 0.22f * e), PALM(side, -0.4f, 0.1f, 1), s->out[side] = 0.75f;
        if (move == MV_FIST)
            CURL(side, 1, 1, 1, 1);
        else
            CURL(side, 0.9f, 0, 1, 0), s->nod += 0.16f * hit;
        s->shrug[side] = 0.10f * e, s->side += (side ? 0.07f : -0.07f) * (0.4f + 0.6f * e), s->twist = (side ? 0.16f : -0.16f) * (0.3f + 0.7f * e), s->nod -= 0.10f;
        s->root[1] -= 0.012f;
        if (r[3] > 0.5f)
            HAND(o, 0.37f, -0.66f, 0.18f), s->out[o] = 0.55f, CURL(o, 0.4f, 0.7f, 0.7f, 0.7f);
        break;
    }
    case MV_CLAP_UP: {
        const float c = on_beat(b, 2.4f), d = 0.15f + 0.30f * (1 - c);
        for (int h = 0; h < 2; h++)
            HAND(h, d, 0.74f + 0.06f * c, 0.34f), PALM(h, -1, 0, 0.1f), CURL(h, 0.1f, 0.05f, 0.05f, 0.08f), s->out[h] = 0.85f, s->shrug[h] = 0.05f;
        s->nod -= 0.12f, s->bend = -0.03f;
        break;
    }
    case MV_WAVE:                       // both arms up, over from one side to the other
        for (int h = 0; h < 2; h++)
            HAND(h, 0.40f + (h ? 1 : -1) * 0.24f * sw, 0.98f - 0.05f * fabsf(sw), 0.14f), PALM(h, 0, 0, 1), CURL(h, 0.1f, 0.10f, 0.10f, 0.12f), s->out[h] = 0.8f, s->up[h] = 1;
        s->side = -0.13f * sw, s->root[0] *= 2.2f, s->tip = 0.07f * sw, s->nod -= 0.12f;
        break;
    case MV_JUMP: {
        // off the floor a fifth of a beat after it, down just before the next: they land on it
        const float f = b - floorf(b), t = (f - 0.20f) / 0.74f, fly = t > 0 && t < 1 ? 4 * t * (1 - t) : 0, land = t <= 0 ? 1 - f / 0.20f : t >= 1 ? 1 : 0;
        s->hop = (0.09f + 0.15f * r[0]) * fly * (0.35f + 0.65f * go), s->root[1] = -0.02f - 0.095f * land * land - 0.05f * (f < 0.20f ? sinf(f / 0.20f * 3.1415927f) : 0);
        s->toes = fly * 0.8f, s->bend = 0.06f + 0.10f * land, s->nod = 0.02f + 0.16f * land - 0.10f * fly;
        const float up = 0.74f + 0.24f * fly;
        for (int h = 0; h < 2; h++) {
            if (r[2] > 0.35f || h == side)
                HAND(h, 0.44f, up, 0.32f - 0.14f * fly), s->up[h] = 1, PALM(h, -0.3f, 0, 1), s->out[h] = 0.75f, CURL(h, r[3] > 0.5f ? 0.9f : 0.1f, r[3] > 0.5f ? 1 : 0.1f, r[3] > 0.5f ? 1 : 0.1f, r[3] > 0.5f ? 1 : 0.12f);
            else
                HAND(h, 0.46f + 0.10f * fly, -0.72f + 0.16f * fly, 0.26f), s->out[h] = 0.4f, CURL(h, 0.5f, 0.8f, 0.8f, 0.8f);
        }
        break;
    }
    case MV_BANG: {                     // the head down on the beat, all of the back in it
        const float d = on_beat(b, 1.0f);
        s->bend = 0.20f + 0.34f * d * am, s->nod = -0.30f + 0.85f * d * am, s->lean = 0.10f, s->root[2] = -0.05f, s->root[1] = -0.06f - 0.02f * d;
        s->step[side][1] = 0.16f, s->step[o][1] = -0.10f, s->cock = 0.10f * sw;
        HAND(side, 0.40f, -0.18f + 0.12f * d, 0.52f), PALM(side, -0.4f, 0, 1), CURL(side, 0.9f, 0, 1, 0), s->out[side] = 0.5f;
        HAND(o, 0.34f, -0.72f, 0.42f), PALM(o, -0.6f, -0.4f, -0.4f), s->out[o] = 0.45f;
        if (r[3] > 0.45f)               // (or both of them left to hang, swinging with it)
            for (int h = 0; h < 2; h++)
                HAND(h, 0.40f, -0.86f, 0.16f + 0.24f * d), PALM(h, -1, 0, 0), s->out[h] = 0.15f, CURL(h, 0.4f, 0.6f, 0.6f, 0.6f);
        break;
    }
    case MV_VEE:                        // both arms up and out, held, shaken on the beat
        for (int h = 0; h < 2; h++)
            HAND(h, 0.66f + 0.16f * r[0] + 0.05f * hit, 0.90f - 0.10f * r[0] + 0.07f * hit, 0.12f), s->up[h] = 1, PALM(h, -0.2f, 0, 1), s->out[h] = 0.8f,
                CURL(h, r[3] > 0.5f ? 1 : 0.1f, r[3] > 0.5f ? 1 : 0.05f, r[3] > 0.5f ? 1 : 0.05f, r[3] > 0.5f ? 1 : 0.1f);
        s->nod = -0.16f, s->bend = -0.05f;
        break;
    case MV_REACH: {                    // a hand out to the stage
        const float e = on_beat(b, 1.2f);
        HAND(side, 0.22f, 0.42f + 0.12f * e, 0.72f + 0.16f * e), s->up[side] = 1, PALM(side, 0, -0.8f, 0.4f), CURL(side, 0.1f, 0.10f, 0.15f, 0.2f), s->out[side] = 0.55f;
        s->lean = 0.06f, s->bend = 0.10f, s->nod = -0.06f, s->twist = (side ? 0.20f : -0.20f), s->root[2] = 0.04f;
        break;
    }
    case MV_PHONE:                      // a light, or a telephone, held up and going over with the song
        HAND(side, 0.32f + (side ? 1 : -1) * 0.12f * sw, 0.80f, 0.40f), s->up[side] = 1, PALM(side, -0.15f, 0, 1), CURL(side, 0.7f, 0.6f, 0.6f, 0.7f), s->out[side] = 0.5f;
        s->nod = -0.10f, s->root[0] *= 1.6f;
        break;
    case MV_SHOUT: {                    // hands round their mouth, every other bar's half
        const float e = on_beat(b * 0.25f, 1.5f);
        for (int h = 0; h < 2; h++)
            HAND(h, 0.13f, 0.13f, 0.40f), PALM(h, -1, 0, -0.5f), CURL(h, 0.2f, 0.3f, 0.3f, 0.35f), s->out[h] = 0.65f;
        s->bend = 0.02f + 0.14f * e, s->nod = -0.16f + 0.06f * e, s->root[1] = -0.02f;
        break;
    }
    case MV_ARMS_CROSSED:
        HAND(side, -0.10f, -0.32f, 0.44f), HAND(o, -0.12f, -0.40f, 0.36f);
        PALM(side, -0.5f, -0.6f, -0.5f), PALM(o, -0.5f, 0.6f, -0.5f), s->out[0] = s->out[1] = 0.35f;
        CURL(side, 0.3f, 0.5f, 0.5f, 0.5f), CURL(o, 0.3f, 0.5f, 0.5f, 0.5f);
        s->nod = 0.02f, s->look = 0.30f * sinf(b * 0.39f + r[0] * 6), s->tip = 0.03f * swing(b * 0.25f), s->root[0] = 0.03f * swing(b * 0.25f), s->root[1] = -0.015f, s->bend = 0.02f;
        break;
    case MV_WAIT:                       // nothing to dance to
        s->root[0] = 0.03f * swing(b * 0.2f + r[0]), s->tip = 0.04f * swing(b * 0.2f + r[0]), s->side = -s->tip, s->root[1] = -0.015f, s->nod = 0.04f;
        s->look = 0.35f * sinf(b * 0.31f + r[1] * 6);
        if (r[3] > 0.45f)
            for (int h = 0; h < 2; h++)
                HAND(h, 0.37f, -0.70f, 0.16f), s->out[h] = 0.6f, CURL(h, 0.5f, 0.6f, 0.6f, 0.6f);
        break;
    case MV_GROAN: {                    // "ohh!": the player's let it go. Both hands on their head, bent back from it and then down; or one over their face; or only the shoulders
        const float e = 0.5f + 0.5f * sinf(b * 1.9f + r[0] * 6);
        s->root[0] *= 0.4f, s->root[1] = -0.03f, s->nod = -0.22f + 0.42f * e, s->bend = -0.10f + 0.16f * e, s->look = 0.16f * sinf(b * 2.6f + r[1] * 6), s->cock = 0.05f * (r[2] - 0.5f);
        if (r[3] > 0.42f)
            for (int h = 0; h < 2; h++)
                HAND(h, 0.13f, 0.40f - 0.04f * e, 0.02f + 0.06f * r[2]), PALM(h, -0.8f, -0.6f, 0), CURL(h, 0.2f, 0.25f, 0.25f, 0.3f), s->out[h] = 1, s->shrug[h] = 0.10f;
        else if (r[3] > 0.2f)
            HAND(side, 0.02f, 0.20f, 0.26f), PALM(side, 0, 0, -1), CURL(side, 0.2f, 0.15f, 0.15f, 0.2f), s->out[side] = 0.45f;
        else
            for (int h = 0; h < 2; h++)
                HAND(h, 0.52f, -0.46f, 0.40f), PALM(h, 0.2f, 1, 0.3f), CURL(h, 0.2f, 0.2f, 0.25f, 0.3f), s->out[h] = 0.3f, s->shrug[h] = 0.16f;
        break;
    }
    }
    #undef HAND
    #undef PALM
    #undef CURL
    for (int h = 0; h < 2; h++) {
        const float e = s->out[h];
        s->pole[h][0] = 0.35f + 0.65f * e, s->pole[h][1] = -0.80f * (1 - e) + 0.02f, s->pole[h][2] = 0.45f - 0.25f * e;
    }
}

#include "crowd_takes.inc"

// what they do by how the band's playing, of a hundred
static int move_for(int mood, bool slow, uint32_t h)
{
    static const uint8_t how[5][MOVES] = {
        //  nod pockets sway clap fist horns clap^ wave jump bang vee reach phone shout crossed wait (and a groan: only ever at something)
        {6, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 36, 30, 18},           // badly (more of them letting the band know than waiting for it to be over)
        {24, 6, 14, 12, 14, 7, 5, 5, 0, 3, 2, 5, 3, 0, 0, 0},           // well enough
        {3, 0, 4, 4, 19, 11, 17, 11, 12, 6, 5, 6, 2, 0, 0, 0},          // well
        {0, 0, 0, 0, 13, 8, 19, 8, 36, 5, 9, 2, 0, 0, 0, 0},            // Star Power
        {8, 0, 12, 4, 3, 2, 6, 34, 0, 0, 5, 6, 20, 0, 0, 0},            // well, a slow song
    };
    const uint8_t * w = how[slow && mood > 0 && mood < 3 ? 4 : mood < 0 ? 0 : mood > 3 ? 3 : mood];
    int k = (int)(h % 100);
    for (int m = 0; m < MOVES; m++)
        if ((k -= w[m]) < 0)
            return m;
    return MV_NOD;
}

// -------------------------------------------------------------------------------------------------- THE GRAPHICS CARD
// what OpenGL 3.3 has over the 1.1 a header can be counted on for
#ifndef APIENTRY
#define APIENTRY
#endif
enum { G_ARRAY = 0x8892, G_ELEMENTS = 0x8893, G_STATIC = 0x88E4, G_STREAM = 0x88E0, G_VERTEX = 0x8B31, G_FRAGMENT = 0x8B30, G_COMPILED = 0x8B81, G_LINKED = 0x8B82, G_TEX0 = 0x84C0,
       G_LAYERS = 0x8C1A, G_RGBA32F = 0x8814, G_DXT5 = 0x83F3, G_MAX_LEVEL = 0x813D, G_ANISO = 0x84FE, G_COVERAGE = 0x809E, G_SAMPLES = 0x80A9 };
#define GL_WANTED(X) \
    X(unsigned, CreateShader, (unsigned)) X(void, ShaderSource, (unsigned, int, const char * const *, const int *)) X(void, CompileShader, (unsigned)) \
    X(void, GetShaderiv, (unsigned, unsigned, int *)) X(void, GetShaderInfoLog, (unsigned, int, int *, char *)) X(void, DeleteShader, (unsigned)) \
    X(unsigned, CreateProgram, (void)) X(void, AttachShader, (unsigned, unsigned)) X(void, LinkProgram, (unsigned)) X(void, GetProgramiv, (unsigned, unsigned, int *)) \
    X(void, GetProgramInfoLog, (unsigned, int, int *, char *)) X(void, UseProgram, (unsigned)) X(void, DeleteProgram, (unsigned)) X(int, GetUniformLocation, (unsigned, const char *)) \
    X(void, Uniform1i, (int, int)) X(void, Uniform1f, (int, float)) X(void, Uniform3fv, (int, int, const float *)) X(void, Uniform2f, (int, float, float)) X(void, GenVertexArrays, (int, unsigned *)) \
    X(void, BindVertexArray, (unsigned)) X(void, DeleteVertexArrays, (int, const unsigned *)) X(void, GenBuffers, (int, unsigned *)) X(void, BindBuffer, (unsigned, unsigned)) \
    X(void, BufferData, (unsigned, ptrdiff_t, const void *, unsigned)) X(void, BufferSubData, (unsigned, ptrdiff_t, ptrdiff_t, const void *)) \
    X(void, DeleteBuffers, (int, const unsigned *)) X(void, VertexAttribPointer, (unsigned, int, unsigned, unsigned char, int, const void *)) \
    X(void, VertexAttribIPointer, (unsigned, int, unsigned, int, const void *)) X(void, EnableVertexAttribArray, (unsigned)) X(void, VertexAttribDivisor, (unsigned, unsigned)) \
    X(void, DrawElementsInstanced, (unsigned, int, unsigned, const void *, int)) X(void, ActiveTexture, (unsigned)) \
    X(void, CompressedTexImage3D, (unsigned, int, unsigned, int, int, int, int, int, const void *))
#define X(ret, name, args) static ret (APIENTRY * gl##name##_) args;
GL_WANTED(X)
#undef X

static bool dxt_there;                  // (it reads DXT itself; a console's driver doesn't, and has the memory for them unpacked)
static bool gl_have(void)
{
    static int have = -1;
    if (have >= 0)
        return have;
    const char * v = (const char *)glGetString(GL_VERSION), * ext = (const char *)glGetString(GL_EXTENSIONS);
#ifdef GHV_ES3
    have = gl_number(v) >= 3.0 && ext;
#else
    have = gl_number(v) >= 3.3 && ext;
#endif
    dxt_there = have && strstr(ext, "GL_EXT_texture_compression_s3tc") && !getenv("GHV_NOS3TC");       // (tests: as a card without it)
#ifndef GHV_CORE
    have = dxt_there;
#endif
    #define X(ret, name, args) *(void **)&gl##name##_ = have ? plat_gl_proc("gl" #name) : NULL; have = have && gl##name##_ != NULL;
    GL_WANTED(X)
    #undef X
    if (getenv("GHV_FLATCROWD"))        // tests: their pictures, as before
        have = 0;
    plat_log("crowd3d: OpenGL %s: %s", v ? v : "?", have ? "people" : "pictures of them");
    return have;
}

#ifdef GHV_CORE
#define CROWD_HEAD GLSL_HEAD "uniform mat4 seen;\n#define UV_BY (32767.0 / 4096.0)\n"         // (its two numbers read as a share of the most they can be: as they are, a console's processor would turn them over every frame)
#else
#define CROWD_HEAD "#version 330 compatibility\n#define seen gl_ModelViewProjectionMatrix\n#define UV_BY (1.0 / 4096.0)\n"
#endif
static const char * const vertex_src = CROWD_HEAD
    "layout(location=0) in vec3 p; layout(location=1) in vec4 n; layout(location=2) in vec2 uv; layout(location=3) in uvec4 b; layout(location=4) in uvec4 c;\n"
    "layout(location=5) in vec4 i0; layout(location=6) in vec4 i1; layout(location=7) in vec4 t0; layout(location=8) in vec4 t1; layout(location=9) in vec4 t2; layout(location=10) in vec4 t3;\n"
    "uniform sampler2D bones; uniform vec3 stage; uniform vec2 wave; uniform vec3 beam[24]; uniform float beams; uniform vec3 fire[3];\n"
    "out vec3 vP; out vec3 vN; out vec3 vUV; out vec3 vB; out vec4 vC; flat out vec4 vT; out float vH; flat out float vK; flat out float vS; out vec3 vR;\n"
    "void main() {\n"
    "  int row = int(i1.y); ivec2 a = ivec2(int(b.x) * 3, row), d = ivec2(int(b.y) * 3, row); float w = float(b.z) / 255.0;\n"
    "  vec4 r0 = mix(texelFetch(bones, d, 0), texelFetch(bones, a, 0), w), r1 = mix(texelFetch(bones, d + ivec2(1, 0), 0), texelFetch(bones, a + ivec2(1, 0), 0), w),\n"
    "       r2 = mix(texelFetch(bones, d + ivec2(2, 0), 0), texelFetch(bones, a + ivec2(2, 0), 0), w), h = vec4(p, 1.0);\n"
    "  vec3 q = vec3(dot(r0, h), dot(r1, h), dot(r2, h)), m = vec3(dot(r0.xyz, n.xyz), dot(r1.xyz, n.xyz), dot(r2.xyz, n.xyz));\n"
    "  q.xz *= i1.z; q *= i1.x;\n"
    "  float s = sin(i0.w), k = cos(i0.w);\n"
    "  vP = i0.xyz + vec3(k * q.x + s * q.z, q.y, k * q.z - s * q.x);\n"
    // (won over, the floor of them heaves: a swell a hand high goes back through it from the stage on every beat)
    "  float sw = max(0.0, sin(6.2831853 * (wave.y - length(i0.xz - stage.xz) * 0.045))); vP.y += wave.x * sw * sw * (0.6 + 0.8 * i1.w); vN = vec3(k * m.x + s * m.z, m.y, k * m.z - s * m.x);\n"
    "  vR = p; vS = 0.72 + 0.56 * i1.w; vH = q.y / i1.x; vUV = vec3(uv * UV_BY, float(b.w));\n"
    // (whoever's over their heads, S_SURF: in nobody's shade, and a lamp on them)
    "  if (row == 68 || row == 69) vH = 2.0, vS = 3.3;\n"
    "  int what = int(c.w) >> 6; vK = float(what);\n"
    "  vC = vec4(vec3(c.xyz) / 128.0, float(int(c.w) & 63) / 63.0);\n"
    "  vT = what == 1 ? (n.w > 0.5 ? t0 : n.w > -0.5 ? t1 : vec4(1.0, 1.0, 1.0, 0.0)) : what == 3 ? t2 : what == 2 ? t3 : vec4(1.0, 1.0, 1.0, 0.0);\n"
    // (the show's shafts, on whoever they come down on: four of them each: the lamp, its width and how it widens, its way, its colour)
    "  vB = vec3(0.0); vec3 up = normalize(vN);\n"
    "  for (int i = 0; i < int(beams); i++) {\n"
    "    vec3 v = vP - beam[i * 4], way = beam[i * 4 + 2]; float on = dot(v, way);\n"
    "    if (on > 0.0) vB += beam[i * 4 + 3] * (1.0 - smoothstep(0.30, 1.05, length(v - way * on) / (beam[i * 4 + 1].x + beam[i * 4 + 1].y * on))) * max(0.0, 0.30 - 0.70 * dot(up, normalize(v)));\n"
    "  }\n"
    // (and a bonfire's, on the side of them that's to it)
    "  if (fire[1].x > 0.0) { vec3 v = fire[0] - vP; float d = length(v); vB += fire[2] * max(0.0, 0.22 + 0.78 * dot(up, v / d)) / (1.0 + d * d / (fire[1].x * fire[1].x)); }\n"
    "  gl_Position = seen * vec4(vP, 1.0);\n"
    "}\n";

// The light is the show's: the stage's, from its two ends, on what faces it; all of the room's, more from above; and round the edges of whoever stands between the
// lens and the stage. Their legs are in each other's shade. (Worked out in light, not in screen numbers: squares and a root)
static const char * const fragment_src =
#ifdef GHV_CORE
    GLSL_HEAD
#else
    "#version 330 compatibility\n"
#endif
    "in vec3 vP; in vec3 vN; in vec3 vUV; in vec3 vB; in vec4 vC; flat in vec4 vT; in float vH; flat in float vK; flat in float vS; in vec3 vR;\n"
    "uniform sampler2DArray pics; uniform vec3 eye, every, key, stage, flash, air; uniform float half_;\n"
    "out vec4 o;\n"
    "float hs(vec3 p) { p = fract(p * vec3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return fract((p.x + p.y) * p.z); }\n"
    "float ns(vec3 x) { vec3 i = floor(x), f = fract(x); f *= f * (3.0 - 2.0 * f); vec2 u = vec2(0.0, 1.0);\n"
    "  return mix(mix(mix(hs(i), hs(i + u.yxx), f.x), mix(hs(i + u.xyx), hs(i + u.yyx), f.x), f.y), mix(mix(hs(i + u.xxy), hs(i + u.yxy), f.x), mix(hs(i + u.xyy), hs(i + u.yyy), f.x), f.y), f.z); }\n"
    "void main() {\n"
    "  vec4 t = texture(pics, vUV); if (t.a * vC.a < 0.43) discard;\n"
    "  vec3 a = t.rgb * vC.rgb; float l = dot(a, vec3(0.30, 0.59, 0.11));\n"
    "  a = vK > 1.5 && vK < 2.5 ? a * vT.rgb : mix(a, (0.10 + 0.90 * l) * vT.rgb * 1.7, vT.a); a *= a;\n"
    "  vec3 e = eye - vP; float far_ = length(e); vec3 V = e / far_, N = normalize(vN); N -= V * min(0.0, 2.0 * dot(N, V));\n"
    // (hair has no picture, only its colour: near the lens a head of it was a bunch of bananas. Strands down it, of two widths, in the shape as it is at rest; its outline goes to strands too)
    "  float strand = 0.5, hn = vK > 2.5 ? 1.0 - smoothstep(3.5, 11.0, far_) : 0.0;\n"
    "  if (hn > 0.01) {\n"
    "    strand = 0.55 * ns(vR * vec3(230.0, 4.0, 230.0)) + 0.45 * ns(vR * vec3(560.0, 7.0, 560.0) + 7.0); float lock = ns(vR * vec3(52.0, 2.2, 52.0) + 3.0);\n"
    "    if (dot(N, V) < 0.34 * hn * (1.0 - strand * 1.55)) discard;\n"
    "    a *= mix(1.0, (0.42 + 1.12 * strand) * (0.76 + 0.48 * lock), hn); N = normalize(N + (normalize(cross(N, vec3(0.0, 1.0, 0.02))) * (strand - 0.5) * 1.1 + 0.0) * hn);\n"
    "  }\n"
    "  vec3 s0 = stage + vec3(-half_, 2.6, 0.0) - vP, s1 = stage + vec3(half_, 2.6, 0.0) - vP; float d0 = length(s0), d1 = length(s1); s0 /= d0; s1 /= d1;\n"
    "  float f0 = 1.0 / (1.0 + d0 * d0 / 190.0), f1 = 1.0 / (1.0 + d1 * d1 / 190.0);\n"
    "  float lit = max(0.0, dot(N, s0) * 0.80 + 0.20) * f0 + max(0.0, dot(N, s1) * 0.80 + 0.20) * f1;\n"
    "  float shade = mix(0.10, 1.0, smoothstep(0.35, 1.50, vH)) * mix(0.25, 1.0, smoothstep(0.05, 0.60, vH)), edge = 1.0 - max(0.0, dot(N, V)); edge *= edge * edge;\n"
    "  float back = max(0.0, dot(s0 * f0 + s1 * f1, -V)) * (0.35 + 0.65 * max(0.0, N.y));\n"
    // (skin and hair take under half of the light's colour, cloth two thirds: whole, five hundred people were one flat magenta. And no two stand in quite the same light)
    "  float keep = vK > 1.5 && vK < 2.5 ? 0.42 : vK > 2.5 ? 0.55 : 0.68, own = vS;\n"
    "  vec3 light = key; light = mix(vec3(dot(light, vec3(0.30, 0.59, 0.11)) * 1.25 + 0.10 * max(light.r, max(light.g, light.b))), light, keep) * own + flash;\n"
    "  vec3 round = mix(vec3(dot(every, vec3(0.30, 0.59, 0.11))), every, keep + 0.1) * own;\n"
    // (seen from behind they're shapes between the lens and the light: the room's light on their backs is little, and less the nearer they are)
    "  float behind = smoothstep(-0.15, 0.75, dot(normalize(vec3(s0.x + s1.x, 0.0, s0.z + s1.z)), -V)), dim = mix(1.0, mix(0.16, 0.62, smoothstep(2.0, 18.0, far_)), behind);\n"
    // (the line of light round each of them is thinner than a line of the picture from the back of a hall: there it was all that showed, a floor of orange scribbles. Out there it's
    // spread over their heads and shoulders instead, which is where the rig's light falls)
    "  float thin = smoothstep(5.0, 20.0, far_), top = max(0.0, N.y) * (f0 + f1) * behind * thin;\n"
    "  vec3 shaft = mix(vec3(dot(vB, vec3(0.30, 0.59, 0.11)) * 1.2), vB, keep + 0.15) * own;\n"
    "  vec3 c = a * (round * (0.62 + 0.38 * N.y) * dim + light * (lit * mix(1.0, 0.55, behind) + 0.42 * top) + shaft) * shade\n"
    "         + light * back * edge * shade * (0.05 + 0.62 * sqrt(a)) * (vK > 2.5 ? 1.5 : 1.0) * mix(1.0, 0.30, thin);\n"
    // (and the band of light round a head of hair, across the strands)
    "  if (hn > 0.01) { vec3 T = normalize(vec3(0.0, 1.0, 0.0) - N * N.y + N * (strand - 0.5) * 0.35); float h0 = dot(T, normalize(s0 + V)), h1 = dot(T, normalize(s1 + V));\n"
    "    c += light * (pow(max(0.0, 1.0 - h0 * h0), 26.0) * f0 * max(0.0, dot(N, s0) + 0.35) + pow(max(0.0, 1.0 - h1 * h1), 26.0) * f1 * max(0.0, dot(N, s1) + 0.35)) * (0.05 + 0.35 * a) * strand * hn * shade; }\n"
    "  c = mix(c, air, 1.0 - exp(-max(0.0, far_ - 5.0) * 0.016));\n"
    "  o = vec4(sqrt(c), 1.0);\n"
    "}\n";

// (and after everybody's: a man and a woman on their backs over the crowd, one of each holding somebody up; then, made as they're drawn, whoever's hands are on their way there)
enum { SLOTS_M = 40, SLOTS_W = 28, S_SURF = SLOTS_M + SLOTS_W, S_CARRY = S_SURF + 2, SLOTS = S_CARRY + 2, S_PIT = SLOTS, POSES = S_PIT + CROWD_PIT, LIFTERS = 24, ROWS = POSES + LIFTERS, MOST = 1400 };
// (from S_PIT on: whoever's in a pit, a pose each)
typedef char surf_row_is_the_shaders[S_SURF == 68 ? 1 : -1];
#define C3_FILE "crowd3d_5.bin"

typedef struct {
    float at[4], as[4];         // feet, which way; size, which pose, how wide, -
    uint8_t tint[4][4];         // the top, the rest of the clothes, the hair, the skin: a colour and how much of it
} Guest;

enum { RING = 3 };
static struct {
    bool ok, tried;
    unsigned prog, vao, vb, ib, inst[RING], pics, bones[RING];
    int at;                             // (which of the ring's in use: the graphics card may be reading the ones before)
    int u_eye, u_all, u_key, u_stage, u_flash, u_air, u_half, u_wave, u_seen, u_beam, u_beams, u_fire;
    struct { uint32_t first, n; } lod[BODIES][LODS];
    // the poses, two sets: what's shown, and what's being made
    float pal[2][POSES][PBONES * 12], hand[2][POSES][2][3];
    int8_t held[2][POSES];              // (which hand's up, -1 none)
    int pits[2];                        // (how many of the pit's are made)
    int shown;
    bool posed, fresh;                  // (fresh: not sent yet)
    double asked;                       // the beat last asked for
} C;

// ---- made in the background once, and kept in a file
enum { MAKE_NOT, MAKE_BUSY, MAKE_DONE, MAKE_NEVER };
static int make_state;                  // (written by the thread that makes them, last)
static People made;
static char make_path[600];

typedef struct { char magic[4]; uint32_t stamp; int32_t nv, ni, npic, bodies; uint32_t lod[BODIES][LODS][2]; } C3Head;

static uint32_t people_stamp(void)      // (what they're made of: another import, another crowd)
{
    const char * dir = disc_band_dir();
    uint32_t h = 2166136261u;
    for (int i = 0; dir && i < BODIES; i++) {
        char p[800];
        uint8_t b[64] = {0};
        snprintf(p, sizeof(p), "%sfar/%s.b3d", dir, body_of[i].name);
        FILE * f = fopen(p, "rb");
        if (!f)
            return 0;
        size_t got = fread(b, 1, sizeof(b), f);
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fclose(f);
        for (size_t k = 0; k < got; k++)
            h = (h ^ b[k]) * 16777619u;
        h = (h ^ (uint32_t)n) * 16777619u;
    }
    return dir ? h | 1 : 0;
}

static bool people_write(const People * P, const char * path, uint32_t stamp)
{
    char fresh[620];
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    FILE * f = fopen(fresh, "wb");
    if (!f)
        return false;
    C3Head h = {{'C', '3', 'D', '3'}, stamp, P->nv, P->ni, P->npic, BODIES, {{{0}}}};
    for (int b = 0; b < BODIES; b++)
        for (int l = 0; l < LODS; l++)
            h.lod[b][l][0] = P->lod[b][l].first, h.lod[b][l][1] = P->lod[b][l].n;
    size_t all = 0;
    for (int l = 0; l < MIPS; l++)
        all += dxt_bytes(P->npic, l);
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(P->v, sizeof(CVert), (size_t)P->nv, f) == (size_t)P->nv && fwrite(P->ix, 4, (size_t)P->ni, f) == (size_t)P->ni &&
              fwrite(P->dxt, 1, all, f) == all;
    ok &= fclose(f) == 0;
    remove(path);
    if (!ok || rename(fresh, path) != 0) {
        remove(fresh);
        return false;
    }
    return true;
}

static bool people_read(People * P, const char * path, uint32_t stamp)
{
    memset(P, 0, sizeof(*P));
    FILE * f = fopen(path, "rb");
    if (!f)
        return false;
    C3Head h;
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, "C3D3", 4) && h.stamp == stamp && h.bodies == BODIES && h.nv > 0 && h.nv < 4000000 && h.ni > 0 && h.ni < 20000000 &&
              h.npic > 0 && h.npic <= PICS;
    size_t all = 0;
    for (int l = 0; l < MIPS && ok; l++)
        all += dxt_bytes(h.npic, l);
    if (ok) {
        P->nv = h.nv, P->ni = h.ni, P->npic = h.npic;
        P->v = malloc((size_t)h.nv * sizeof(CVert)), P->ix = malloc((size_t)h.ni * 4), P->dxt = malloc(all);
        ok = P->v && P->ix && P->dxt && fread(P->v, sizeof(CVert), (size_t)h.nv, f) == (size_t)h.nv && fread(P->ix, 4, (size_t)h.ni, f) == (size_t)h.ni && fread(P->dxt, 1, all, f) == all;
    }
    for (int b = 0; b < BODIES && ok; b++)
        for (int l = 0; l < LODS && ok; l++) {
            P->lod[b][l].first = h.lod[b][l][0], P->lod[b][l].n = h.lod[b][l][1];
            ok = (uint64_t)h.lod[b][l][0] + h.lod[b][l][1] <= (uint64_t)h.ni;
        }
    for (int i = 0; i < h.ni && ok; i++)            // (a card gone bad: nothing drawn from beyond the end)
        ok = P->ix[i] < (uint32_t)h.nv;
    for (int i = 0; i < h.nv && ok; i++)
        ok = P->v[i].b[0] < PBONES && P->v[i].b[1] < PBONES && P->v[i].b[3] < h.npic;
    fclose(f);
    if (!ok)
        people_free(P);
    return ok;
}

static int people_thread(void * arg)
{
    (void)arg;
    const int64_t t0 = plat_now_us();
    const uint32_t stamp = people_stamp();
    bool ok = stamp && people_make(&made) && people_pack(&made);
    pics_free();
    if (ok)
        people_write(&made, make_path, stamp);      // (no room for it: made again the next time)
    else
        people_free(&made);
    plat_log("crowd3d: %s, %d corners, %d pictures, %.1f s", ok ? "made" : "can't be made", made.nv, made.npic, (plat_now_us() - t0) / 1e6);
    __atomic_store_n(&make_state, ok ? MAKE_DONE : MAKE_NEVER, __ATOMIC_RELEASE);
    return 0;
}

// (they take a second or two to make, the first time: begun while the menus are up)
void crowd3d_prepare(void)
{
    static bool asked;
    if (asked || C.ok || C.tried || make_state != MAKE_NOT || !gl_have() || !disc_band_dir())
        return;
    asked = true;
    char tmp[560];
    snprintf(tmp, sizeof(tmp), "%stmp", plat_data_dir());
    for (int old = 1; old < 5; old++) {         // (the ones older builds made)
        snprintf(make_path, sizeof(make_path), "%s/crowd3d_%d.bin", tmp, old);
        remove(make_path);
    }
    snprintf(make_path, sizeof(make_path), "%s/" C3_FILE, tmp);
    FILE * f = fopen(make_path, "rb");
    if (f) {
        C3Head h;
        const bool good = fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, "C3D3", 4) && h.stamp == people_stamp();
        fclose(f);
        if (good)
            return;
    }
    dl_mkdirs(tmp);
    make_state = MAKE_BUSY;
    if (!plat_thread("crowd3d", people_thread, NULL, PLAT_BACKGROUND))
        make_state = MAKE_NEVER;
}

static unsigned shader(unsigned kind, const char * src)
{
    const unsigned s = glCreateShader_(kind);
    int ok = 0;
    char log[600] = "";
#ifdef GHV_CORE
    gc_shader_said(kind, 1, &src);
#endif
    glShaderSource_(s, 1, &src, NULL);
    glCompileShader_(s);
    glGetShaderiv_(s, G_COMPILED, &ok);
    if (!ok) {
        glGetShaderInfoLog_(s, sizeof(log), NULL, log);
        plat_log("crowd3d: shader: %s", log);
        glDeleteShader_(s);
        return 0;
    }
    return s;
}

#ifdef GHV_CORE
// a square picture s wide out of its DXT5 blocks (16 bytes for each 4 x 4: its alpha's two ends and three bits a pixel, its colour's two and two bits a pixel)
static void dxt5_out(const uint8_t * b, int s, uint8_t * px)
{
    for (int y = 0; y < s; y += 4)
        for (int x = 0; x < s; x += 4, b += 16) {
            int a[8] = {b[0], b[1]}, c[4][3];
            for (int i = 2; i < 8; i++)
                a[i] = a[0] > a[1] ? ((8 - i) * a[0] + (i - 1) * a[1]) / 7 : i < 6 ? ((6 - i) * a[0] + (i - 1) * a[1]) / 5 : i == 6 ? 0 : 255;
            for (int e = 0; e < 2; e++) {
                const int v = b[8 + e * 2] | b[9 + e * 2] << 8, r = v >> 11, g = v >> 5 & 63, l = v & 31;
                c[e][0] = r << 3 | r >> 2, c[e][1] = g << 2 | g >> 4, c[e][2] = l << 3 | l >> 2;
            }
            for (int k = 0; k < 3; k++)
                c[2][k] = (2 * c[0][k] + c[1][k]) / 3, c[3][k] = (c[0][k] + 2 * c[1][k]) / 3;
            uint64_t al = 0;
            for (int i = 0; i < 6; i++)
                al |= (uint64_t)b[2 + i] << (8 * i);
            const uint32_t co = b[12] | b[13] << 8 | b[14] << 16 | (uint32_t)b[15] << 24;
            for (int i = 0; i < 16; i++) {
                const int qx = x + (i & 3), qy = y + (i >> 2);
                if (qx >= s || qy >= s)
                    continue;           // (the smallest sizes are less than a block)
                uint8_t * o = px + ((size_t)qy * (size_t)s + (size_t)qx) * 4;
                const int * k = c[co >> (2 * i) & 3];
                o[0] = (uint8_t)k[0], o[1] = (uint8_t)k[1], o[2] = (uint8_t)k[2], o[3] = (uint8_t)a[al >> (3 * i) & 7];
            }
        }
}
#endif

static bool people_send(const People * P)
{
    const unsigned vs = shader(G_VERTEX, vertex_src), fs = vs ? shader(G_FRAGMENT, fragment_src) : 0;
    int ok = 0;
    if (fs) {
        C.prog = glCreateProgram_();
        glAttachShader_(C.prog, vs), glAttachShader_(C.prog, fs);
        glLinkProgram_(C.prog);
        glGetProgramiv_(C.prog, G_LINKED, &ok);
        if (!ok) {
            char log[600] = "";
            glGetProgramInfoLog_(C.prog, sizeof(log), NULL, log);
            plat_log("crowd3d: program: %s", log);
        }
    }
    if (vs)
        glDeleteShader_(vs);
    if (fs)
        glDeleteShader_(fs);
    if (!ok)
        return false;
    gfx_flush();
    while (glGetError() != GL_NO_ERROR)
        ;
    glUseProgram_(C.prog);
    glUniform1i_(glGetUniformLocation_(C.prog, "pics"), 0);
    glUniform1i_(glGetUniformLocation_(C.prog, "bones"), 1);
    C.u_fire = glGetUniformLocation_(C.prog, "fire");
    C.u_eye = glGetUniformLocation_(C.prog, "eye"), C.u_all = glGetUniformLocation_(C.prog, "every"), C.u_key = glGetUniformLocation_(C.prog, "key");
    C.u_stage = glGetUniformLocation_(C.prog, "stage"), C.u_flash = glGetUniformLocation_(C.prog, "flash"), C.u_air = glGetUniformLocation_(C.prog, "air");
    C.u_half = glGetUniformLocation_(C.prog, "half_"), C.u_wave = glGetUniformLocation_(C.prog, "wave"), C.u_beam = glGetUniformLocation_(C.prog, "beam"), C.u_beams = glGetUniformLocation_(C.prog, "beams");
    glUseProgram_(0);
    glGenVertexArrays_(1, &C.vao);
    glBindVertexArray_(C.vao);
    unsigned bufs[2];
    glGenBuffers_(2, bufs);
    glGenBuffers_(RING, C.inst);
    C.vb = bufs[0], C.ib = bufs[1];
    glBindBuffer_(G_ARRAY, C.vb);
    glBufferData_(G_ARRAY, (ptrdiff_t)P->nv * (ptrdiff_t)sizeof(CVert), P->v, G_STATIC);
    glVertexAttribPointer_(0, 3, GL_FLOAT, 0, sizeof(CVert), (void *)offsetof(CVert, p));
    glVertexAttribPointer_(1, 4, GL_BYTE, 1, sizeof(CVert), (void *)offsetof(CVert, n));
#ifdef GHV_CORE
    C.u_seen = glGetUniformLocation_(C.prog, "seen");
    glVertexAttribPointer_(2, 2, GL_SHORT, 1, sizeof(CVert), (void *)offsetof(CVert, uv));
#else
    glVertexAttribPointer_(2, 2, GL_SHORT, 0, sizeof(CVert), (void *)offsetof(CVert, uv));
#endif
    glVertexAttribIPointer_(3, 4, GL_UNSIGNED_BYTE, sizeof(CVert), (void *)offsetof(CVert, b));
    glVertexAttribIPointer_(4, 4, GL_UNSIGNED_BYTE, sizeof(CVert), (void *)offsetof(CVert, c));
    for (unsigned i = 0; i < 11; i++) {
        glEnableVertexAttribArray_(i);
        if (i >= 5)
            glVertexAttribDivisor_(i, 1);
    }
    glBindBuffer_(G_ELEMENTS, C.ib);
    glBufferData_(G_ELEMENTS, (ptrdiff_t)P->ni * 4, P->ix, G_STATIC);
    for (int k = 0; k < RING; k++) {
        glBindBuffer_(G_ARRAY, C.inst[k]);
        glBufferData_(G_ARRAY, MOST * (ptrdiff_t)sizeof(Guest), NULL, G_STREAM);
    }
    glBindVertexArray_(0);
    glBindBuffer_(G_ARRAY, 0);
    glBindBuffer_(G_ELEMENTS, 0);
    glGenTextures(1, &C.pics);
    glBindTexture(G_LAYERS, C.pics);
    glTexParameteri(G_LAYERS, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(G_LAYERS, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(G_LAYERS, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(G_LAYERS, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(G_LAYERS, G_MAX_LEVEL, MIPS - 1);
    glTexParameterf(G_LAYERS, G_ANISO, 4);
    while (glGetError() != GL_NO_ERROR)
        ;                               // (no such filter here: without it)
    size_t at = 0;
    for (int l = 0; l < MIPS; l++) {
#ifdef GHV_CORE
        if (!dxt_there) {
            uint8_t * px = malloc((size_t)(PIC >> l) * (size_t)(PIC >> l) * 4 * (size_t)P->npic);
            for (int i = 0; px && i < P->npic; i++)
                dxt5_out(P->dxt + at + dxt_bytes(1, l) * (size_t)i, PIC >> l, px + (size_t)(PIC >> l) * (size_t)(PIC >> l) * 4 * (size_t)i);
            glTexImage3D(G_LAYERS, l, GL_RGBA8, PIC >> l, PIC >> l, P->npic, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            free(px);
        } else
#endif
        glCompressedTexImage3D_(G_LAYERS, l, G_DXT5, PIC >> l, PIC >> l, P->npic, 0, (int)dxt_bytes(P->npic, l), P->dxt + at);
        at += dxt_bytes(P->npic, l);
    }
    glBindTexture(G_LAYERS, 0);
    glGenTextures(RING, C.bones);
    glActiveTexture_(G_TEX0 + 1);
    for (int k = 0; k < RING; k++) {
        glBindTexture(GL_TEXTURE_2D, C.bones[k]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, G_RGBA32F, PBONES * 3, ROWS, 0, GL_RGBA, GL_FLOAT, NULL);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture_(G_TEX0);
    const unsigned err = glGetError();
    if (err)
        plat_log("crowd3d: not taken by the graphics card (%04x)", err);
    memcpy(C.lod, P->lod, sizeof(C.lod));
    return !err;
}

void crowd3d_free(void)
{
    if (C.prog)
        glDeleteProgram_(C.prog);
    if (C.vao)
        glDeleteVertexArrays_(1, &C.vao);
    const unsigned bufs[2] = {C.vb, C.ib};
    if (C.vb)
        glDeleteBuffers_(2, bufs), glDeleteBuffers_(RING, C.inst);
    if (C.pics)
        glDeleteTextures(1, &C.pics);
    if (C.bones[0])
        glDeleteTextures(RING, C.bones);
    memset(&C, 0, sizeof(C));
}

bool crowd3d_load(void)
{
    if (C.ok || C.tried)
        return C.ok;
    if (!gl_have())
        return false;
    crowd3d_prepare();
    // (still being made: a moment more of the loading screen, once)
    for (int i = 0; i < 400 && __atomic_load_n(&make_state, __ATOMIC_ACQUIRE) == MAKE_BUSY; i++)
        plat_sleep_us(10000);
    const int st = __atomic_load_n(&make_state, __ATOMIC_ACQUIRE);
    if (st == MAKE_BUSY)
        return false;                   // (the next song, then)
    const int64_t t0 = plat_now_us();
    People P = {0};
    bool ok = false;
    if (st == MAKE_DONE)
        P = made, memset(&made, 0, sizeof(made)), make_state = MAKE_NOT, ok = true;
    else if (st == MAKE_NOT)
        ok = people_read(&P, make_path, people_stamp());
    C.ok = ok && people_send(&P);
    people_free(&P);
    if (!C.ok) {
        const bool had = ok;
        crowd3d_free();
        C.tried = had || st == MAKE_NEVER;      // (it can't be done here: not asked at every song)
    }
    plat_log("crowd3d: %s (%.0f ms)", C.ok ? "ready" : "not here", (plat_now_us() - t0) / 1e3);
    if (C.ok)
        takes_make();
#ifndef __vita__
    if (C.ok && getenv("GHV_STANCEDUMP"))
        stances_dump(getenv("GHV_STANCEDUMP"), getenv("GHV_STANCEBEAT") ? (float)atof(getenv("GHV_STANCEBEAT")) : 0.5f);
#endif
    return C.ok;
}

bool crowd3d_ready(void)
{
    return C.ok;
}

static uint32_t mix(uint32_t h)
{
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu;
    return h ^ h >> 16;
}
static float rnd(uint32_t h, int k)
{
    return (mix(h + (uint32_t)k * 0x9e3779b9u) >> 8) / 16777216.0f;
}

// Every pose there is, at a beat. Each is somebody's own time: a little before or after the band's, their own strength, and now and then another move
static struct {
    int8_t mv, was;                     // what they're at, what they were at
    double since, next;                 // on which beat they changed, and will look again
    double cheers, groans;              // the cheer they've answered, and the streak lost they have
    uint32_t turn;
} dancer[SLOTS];
static double danced;
static int dance_mood;
static bool dancing;

#define HAND_TO(h, x, y, z) ((h)[0] = (x), (h)[1] = (y), (h)[2] = (z))
// Somebody lying on the crowd's hands: on their feet as ever, one arm at the sky and the other out, their legs going; then all of them tipped back about the hips, and rolled a little
// from hand to hand
static void surf_poses(const CrowdLook * look, int into)
{
    const float b = (float)(look->beat - floor(look->beat / 64) * 64), r[4] = {0.7f, 0.6f, 0.4f, 0.5f}, hit = on_beat(b, 1.3f), sw = swing(b);
    for (int w = 0; w < 2; w++) {
        Stance s;
        stance_of(MV_NOD, b, b, r, 77u + (uint32_t)w, 1, 1, &s);
        const float lie = look->surf * look->surf * (3 - 2 * look->surf);
        s.root[0] = s.root[1] = s.root[2] = s.hop = s.tip = s.side = 0;
        s.bend = -0.16f * lie, s.nod = 0.25f * lie, s.look = 0.5f * sw * lie;
        // (up is the way their front faces, lying down)
        HAND_TO(s.hand[1], 0.24f + 0.10f * sw, 0.20f + 0.10f * hit, 0.93f), HAND_TO(s.hand[0], 0.86f, 0.30f + 0.10f * sw, 0.30f + 0.15f * hit);
        s.up[0] = s.up[1] = 0;
        for (int h = 0; h < 2; h++) {
            s.step[h][0] = 0.10f * lie, s.step[h][1] = 0, s.lift[h] = lie * (0.10f + 0.12f * (h ? sw : -sw));
            s.curl[h][0] = 0.3f, s.curl[h][1] = 0, s.curl[h][2] = h ? 1 : 0.2f, s.curl[h][3] = 0;       // (horns)
        }
        float * pal = C.pal[into][S_SURF + w];
        stance_pose(&joints_of[w], &s, pal, C.hand[into][S_SURF + w]);
        const float * hips = joints_of[w].pelvis, an = 1.5f * lie, roll = lie * (0.16f * swing(b * 0.5f) + 0.05f * sw), c = cosf(an), n = sinf(an), cr = cosf(roll), sr = sinf(roll);
        // (tipped back: what was up goes behind them, what was before them up; rolled about the way they lie)
        const float A[9] = {cr, -sr * c, sr * n, sr, cr * c, -cr * n, 0, n, c};
        for (int k = 0; k < PBONES; k++) {
            float * o = pal + k * 12, m[12];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 4; j++)
                    m[i * 4 + j] = A[i * 3] * o[j] + A[i * 3 + 1] * o[4 + j] + A[i * 3 + 2] * o[8 + j];
                m[i * 4 + 3] += (i == 1 ? hips[1] * (1 - lie) : hips[i]) - (A[i * 3] * hips[0] + A[i * 3 + 1] * hips[1] + A[i * 3 + 2] * hips[2]);
            }
            memcpy(o, m, sizeof(m));
        }
        C.held[into][S_SURF + w] = -1;
        // and whoever has them on their hands
        stance_of(MV_NOD, b, b, r, 177u + (uint32_t)w, 1, 1, &s);
        s.nod = -0.30f, s.look = 0;
        for (int h = 0; h < 2; h++) {
            HAND_TO(s.hand[h], 0.26f, 0.93f + 0.04f * (h ? sw : -sw), 0.12f);
            s.palm[h][0] = 0, s.palm[h][1] = 1, s.palm[h][2] = 0, s.up[h] = 1, s.out[h] = 0.5f;
            s.curl[h][0] = s.curl[h][1] = s.curl[h][2] = s.curl[h][3] = 0.12f;
        }
        stance_pose(&joints_of[w], &s, C.pal[into][S_CARRY + w], C.hand[into][S_CARRY + w]);
        C.held[into][S_CARRY + w] = -1;
    }
}

// ---- a pit's people. They were slid round in a ring, still clapping, their feet together
static void pit_arms(Stance * s)
{
    for (int h = 0; h < 2; h++) {
        const float e = s->out[h];
        s->pole[h][0] = 0.35f + 0.65f * e, s->pole[h][1] = -0.80f * (1 - e) + 0.02f, s->pole[h][2] = 0.45f - 0.25f * e;
    }
}
static void pit_mix(Stance * s, const Stance * to, float k)
{
    float * a = (float *)s;
    const float * b = (const float *)to;
    for (size_t i = 0; i < sizeof(Stance) / sizeof(float) && k > 0; i++)
        a[i] += (b[i] - a[i]) * k;
}

// Walking, and running from two metres a second: each foot stands still on the floor for its part of the stride and comes through under them for the rest of it, the heel kicked up; the arms go against the
// legs, the shoulders against the hips
static void pit_run(const CrowdPit * p, Stance * s)
{
    const float go = fminf(1, fmaxf(0, (p->speed - 0.9f) / 1.5f)), some = fminf(1, p->speed / 0.5f), on_it = 0.60f - 0.25f * go, half = 0.5f * on_it * PIT_STRIDE(p->speed) * some, ph = p->phase * 6.2831853f;
    memset(s, 0, sizeof(*s));
    for (int h = 0; h < 2; h++) {
        const float q = p->phase + 0.5f * (float)h, u = q - floorf(q), c = cosf(ph + 3.1415927f * (float)h);
        if (u < on_it) {
            const float k = u / on_it;
            s->step[h][1] = half * (1 - 2 * k), s->heel[h] = some * 0.9f * fmaxf(0, (k - 0.62f) / 0.38f);
        } else {
            const float k = (u - on_it) / (1 - on_it), on = k * k * (3 - 2 * k);
            s->step[h][1] = half * (2 * on - 1), s->lift[h] = some * (0.07f + 0.27f * go) * powf(sinf(3.1415927f * powf(k, 0.75f)), 1.2f), s->heel[h] = some * (0.9f * (1 - k) * (1 - k) - 0.25f * k * k);
        }
        // (c: 1 as that side's foot comes down in front, so that hand's behind)
        const float fore = -c;
        s->hand[h][0] = 0.34f - 0.06f * go * fmaxf(0, fore), s->hand[h][1] = -0.94f + go * (0.44f + 0.17f * fore), s->hand[h][2] = 0.10f + some * 0.12f * fore + go * (0.14f + 0.22f * fore);
        s->palm[h][0] = -1, s->out[h] = 0.14f + 0.22f * go;
        for (int k = 0; k < 4; k++)
            s->curl[h][k] = 0.25f + 0.60f * go;
        s->step[h][0] = -0.03f;
    }
    // (lowest as a foot takes them, highest between two: and off the floor there, running)
    const float d = cosf(2 * (ph - 3.1415927f * on_it));
    s->root[1] = some * (-0.02f - 0.045f * go - (0.012f + 0.032f * go) * d), s->hop = 0.045f * go * fmaxf(0, -d);
    s->turn = -0.13f * go * cosf(ph), s->twist = (0.06f * some + 0.26f * go) * cosf(ph);
    s->lean = 0.03f * some + 0.15f * go, s->bend = 0.05f + 0.10f * go, s->nod = 0.02f - 0.14f * go, s->tip = p->tip, s->side = -0.35f * p->tip, s->cock = -0.5f * p->tip;
    if (p->r > 0.78f) {                 // (a fist up all the way round; or both hands on the back in front)
        s->hand[0][0] += (0.40f - s->hand[0][0]) * go, s->hand[0][1] += (0.86f + 0.06f * d - s->hand[0][1]) * go, s->hand[0][2] += (0.20f - s->hand[0][2]) * go, s->up[0] = go, s->out[0] = 0.7f;
    } else if (p->r < 0.20f)
        for (int h = 0; h < 2; h++)
            s->hand[h][0] += (0.24f - s->hand[h][0]) * go, s->hand[h][1] += (-0.02f + 0.04f * d - s->hand[h][1]) * go, s->hand[h][2] += (0.70f - s->hand[h][2]) * go, s->palm[h][0] = -1 + go, s->palm[h][1] = -0.5f * go, s->palm[h][2] = go, s->curl[h][1] = s->curl[h][2] = 0.2f;
    pit_arms(s);
}

// On the spot: a bounce on every beat, knees coming up by turns, elbows and fists going round
static void pit_bounce(float b, float r, Stance * s)
{
    b += r * 0.7f;
    const float f = fabsf(sinf(b * 3.1415927f)), sw = sinf(b * 3.1415927f);
    memset(s, 0, sizeof(*s));
    s->hop = (0.07f + 0.06f * r) * powf(f, 1.3f), s->root[1] = -0.05f - 0.06f * (1 - f) * (1 - f), s->root[0] = 0.05f * sw;
    s->twist = 0.42f * sw, s->turn = -0.15f * sw, s->bend = 0.20f, s->lean = 0.08f, s->nod = -0.06f + 0.22f * (1 - f), s->tip = 0.07f * sw;
    for (int h = 0; h < 2; h++) {
        const float w = 3.1415927f * (b + (float)h), up = fmaxf(0, sinf(w));
        s->hand[h][0] = 0.40f + 0.20f * cosf(w), s->hand[h][1] = -0.20f + 0.34f * sinf(w), s->hand[h][2] = 0.44f + 0.20f * cosf(w + 0.6f);
        s->palm[h][0] = -0.8f, s->palm[h][2] = 0.4f, s->out[h] = 0.92f, s->shrug[h] = 0.10f * up;
        for (int k = 0; k < 4; k++)
            s->curl[h][k] = 1;
        s->lift[h] = 0.20f * up * up, s->step[h][0] = 0.09f, s->step[h][1] = 0.05f + 0.10f * up;
    }
    pit_arms(s);
}

static void pit_poses(const CrowdLook * look, int into)
{
    const float b = (float)(look->beat - floor(look->beat / 64) * 64);
    const int n = look->pits < CROWD_PIT ? look->pits : CROWD_PIT;
    for (int i = 0; i < n; i++) {
        const CrowdPit * p = &look->pit[i];
        float * pal = C.pal[into][S_PIT + i], * as = C.pal[into][p->as];
        C.held[into][S_PIT + i] = -1;
        if (p->own > 0.999f) {
            memcpy(pal, as, sizeof(C.pal[0][0])), memcpy(C.hand[into][S_PIT + i], C.hand[into][p->as], sizeof(C.hand[0][0])), C.held[into][S_PIT + i] = C.held[into][p->as];
            continue;
        }
        Stance s, q;
        pit_run(p, &s);
        if (p->mosh > 0.01f)
            pit_bounce(b, p->r, &q), pit_mix(&s, &q, p->mosh);
        if (p->shove > 0 && p->shove < 1) {
            // drawn in, thrown out, and held there a moment
            const float t = p->shove, in = fminf(1, t / 0.22f), out = fminf(1, fmaxf(0, (t - 0.18f) / 0.16f)), k = in * fminf(1, (1 - t) / 0.35f);
            q = s;
            for (int h = 0; h < 2; h++) {
                q.hand[h][0] = 0.20f + 0.02f * out, q.hand[h][1] = -0.16f + 0.18f * out, q.hand[h][2] = 0.30f + 0.66f * out, q.palm[h][0] = 0, q.palm[h][1] = 0.3f, q.palm[h][2] = 1, q.out[h] = 0.55f - 0.25f * out;
                for (int c = 0; c < 4; c++)
                    q.curl[h][c] = 0.15f;
            }
            q.lean = 0.10f + 0.18f * out, q.bend = 0.10f + 0.12f * out, q.nod = -0.05f, q.twist = 0, q.up[0] = q.up[1] = 0, q.step[0][1] = s.step[0][1] * 0.5f + 0.24f, q.step[1][1] = s.step[1][1] * 0.5f - 0.24f, q.root[1] = -0.08f;
            pit_arms(&q), pit_mix(&s, &q, k);
        }
        if (p->fall > 0.01f) {
            // thrown back: the chest first, then the arms and the head after it, a foot behind to catch them
            const float k = p->fall * p->fall * (3 - 2 * p->fall), w = sinf(p->fall * 9 + p->r * 6);
            q = s;
            for (int h = 0; h < 2; h++) {
                q.hand[h][0] = 0.80f + 0.08f * w, q.hand[h][1] = -0.05f + 0.25f * (h ? w : -w), q.hand[h][2] = 0.34f, q.palm[h][0] = 0, q.palm[h][1] = -1, q.palm[h][2] = 0.3f, q.out[h] = 0.8f;
                for (int c = 0; c < 4; c++)
                    q.curl[h][c] = 0.2f;
            }
            q.lean = -0.20f, q.bend = -0.16f, q.nod = 0.34f, q.twist = 0.30f * (p->r - 0.5f), q.up[0] = q.up[1] = 0, q.root[1] = -0.09f, q.root[2] = -0.06f;
            q.step[p->r > 0.5f][1] = -0.34f, q.step[p->r <= 0.5f][1] = 0.14f, q.hop = 0;
            pit_arms(&q), pit_mix(&s, &q, k);
        }
        stance_pose(&joints_of[p->woman], &s, pal, C.hand[into][S_PIT + i]);
        for (int j = 0; j < PBONES * 12 && p->own > 0.001f; j++)
            pal[j] += (as[j] - pal[j]) * p->own;
    }
    C.pits[into] = n;
}

static void poses_make(const CrowdLook * look, int into)
{
    const double beat = look->beat;
    const bool jumped = !dancing || beat < danced - 0.5 || beat > danced + 8;
    takes_pace(look->beat_len, jumped);
    // In a chorus most of them are at one thing, together and on the beat, another one every eight (the claps over their heads, the jumping): a floor of people each at something of their
    // own was a room of clockwork. And something to shout about goes through them in a beat, the front ones first
    static const int8_t all_at[2][6] = {{MV_CLAP_UP, MV_JUMP, MV_FIST, MV_WAVE, MV_JUMP, MV_CLAP_UP}, {MV_WAVE, MV_PHONE, MV_CLAP_UP, MV_WAVE, MV_VEE, MV_PHONE}};
    // (and a break: the band's down to next to nothing, and a floor that's won over claps it through, hands over their heads, till it comes back in)
    const bool clap = look->quiet && !look->big && look->mood >= 2 && !look->slow, one = clap || (look->big && look->mood >= 2);
    const int eight = (int)floor(beat / 8), together = clap ? MV_CLAP_UP : all_at[look->slow][((unsigned)eight * 5u + (unsigned)(eight / 6)) % 6];
    for (int i = 0; i < S_SURF; i++) {
        const uint32_t h = mix((uint32_t)i * 7919u + 17u);
        const float r[4] = {rnd(h, 1), rnd(h, 2), rnd(h, 3), rnd(h, 4)};
        __typeof__(dancer[0]) * w = &dancer[i];
        const bool with = one && rnd(h, 6) < 0.70f;
        const double b = beat + (rnd(h, 5) - 0.5) * (with ? 0.07 : look->mood >= 2 ? 0.16 : 0.34);
        const double cheered = beat - look->cheer - 0.1 - 0.9 * rnd(h, 7), groaned = beat - look->groan - 0.10 - 0.55 * rnd(h, 8);
        if (jumped)
            w->cheers = look->cheer, w->groans = look->groan;
        else if (look->mood > 0 && w->groans != look->groan && groaned >= 0) {
            w->groans = look->groan;
            if (groaned < 2 && rnd(h, (int)(w->turn + 80)) < 0.62f) {
                if (w->mv != MV_GROAN)
                    w->was = w->mv, w->mv = MV_GROAN, w->since = beat;
                w->turn++, w->next = beat + 2.2 + 2.2 * r[1];
            }
        } else if (look->mood > 0 && w->cheers != look->cheer && cheered >= 0) {
            w->cheers = look->cheer;
            static const int8_t shouts[6] = {MV_VEE, MV_JUMP, MV_FIST, MV_VEE, MV_CLAP_UP, MV_FIST};
            const int mv = shouts[(int)(rnd(h, (int)(w->turn + 60)) * 5.99f)];
            if (cheered < 4) {
                if (mv != w->mv)
                    w->was = w->mv, w->mv = (int8_t)mv, w->since = beat;
                w->turn++, w->next = beat + 3 + 3 * r[3];
            }
        } else if (with && w->mv != together && w->mv != MV_GROAN && beat >= w->since + 1.5 + 2 * r[1] && beat - look->cheer > 5)
            w->was = w->mv, w->mv = (int8_t)together, w->since = beat, w->next = beat + 6;       // (they pick it up from each other: over a couple of beats)
        // when they look up again: at a bar or so, or as the crowd's mood turns - it goes round them in two beats
        if (jumped || (beat >= w->next && !(with && w->mv == together)) || look->mood != dance_mood) {
            if (!jumped && look->mood != dance_mood && beat < w->next)
                w->next = beat + 0.15 + 1.9 * r[2];
            else {
                w->turn++;
                const int mv = move_for(look->mood, look->slow, mix(h + w->turn * 131u + (uint32_t)look->mood * 977u));
                if (jumped)
                    w->was = w->mv = (int8_t)mv, w->since = beat - 4;
                else if (mv != w->mv)
                    w->was = w->mv, w->mv = (int8_t)mv, w->since = beat;
                w->next = floor(beat) + 5 + 2 * (int)(rnd(h, (int)w->turn + 40) * 6);
            }
        }
        const float in = (float)((beat - w->since) / 0.9);
        const int side = r[0] > 0.32f;                      // (two in three use their right)
        const float go = 0.35f + 0.65f * look->go, wide = (float)(b - floor(b / 64) * 64);
        Stance s;
        stance_of(w->mv, b, wide, r, h, side, go, &s);
        if (in < 1) {
            Stance q;
            const float k = in * in * (3 - 2 * in);
            stance_of(w->was, b, wide, r, h, side, go, &q);
            float * a = (float *)&s;
            const float * z = (const float *)&q;
            for (size_t j = 0; j < sizeof(Stance) / sizeof(float); j++)
                a[j] = z[j] + (a[j] - z[j]) * k;
        }
        C.held[into][i] = s.hand[side][1] > 0.55f ? (int8_t)side : -1;
        stance_pose(&joints_of[i >= SLOTS_M], &s, C.pal[into][i], C.hand[into][i]);
    }
    if (look->surfer)
        surf_poses(look, into);
    pit_poses(look, into);
    danced = beat, dance_mood = look->mood, dancing = true;
}

// (on a thread of its own: asked for the next frame's as this one's are taken. The song waits for none of it)
static struct {
    pthread_mutex_t lock;
    pthread_cond_t go;
    CrowdLook look;
    int state;                          // 0 nothing to do, 1 asked, 2 at it, 3 done
    bool on;
} band_of = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, {0}, 0, false};

static int poses_thread(void * arg)
{
    (void)arg;
    pthread_mutex_lock(&band_of.lock);
    for (;;) {
        while (band_of.state != 1)
            pthread_cond_wait(&band_of.go, &band_of.lock);
        band_of.state = 2;
        const CrowdLook look = band_of.look;
        const int into = !C.shown;
        pthread_mutex_unlock(&band_of.lock);
        poses_make(&look, into);
        pthread_mutex_lock(&band_of.lock);
        band_of.state = 3;
    }
    return 0;
}

static unsigned moved, drawn_;
unsigned crowd3d_moves(unsigned * drawn)
{
    *drawn = drawn_;
    return moved;
}

static void poses(const CrowdLook * look)
{
    if (C.posed && look->beat == C.asked)
        return;                         // (the big screen's picture of the same moment)
    if (!band_of.on)
        band_of.on = plat_thread("crowd3d poses", poses_thread, NULL, PLAT_SIDE);
    const double step = look->beat - C.asked;
    if (!C.posed || !band_of.on) {
        poses_make(look, C.shown);      // (the first: here, now)
        C.posed = C.fresh = true;
    } else {
        pthread_mutex_lock(&band_of.lock);
        if (band_of.state == 3)
            C.shown = !C.shown, C.fresh = true, band_of.state = 0, moved++;
        if (band_of.state == 0) {
            band_of.look = *look;
            band_of.look.beat += step > 0 && step < 0.12 ? step : 0;        // (seen a frame from now)
            band_of.state = 1;
            pthread_cond_signal(&band_of.go);
        }
        pthread_mutex_unlock(&band_of.lock);
    }
    C.asked = look->beat;
}

static int slot_for(const CrowdOne * w)
{
    if (w->way)
        return w->way - 1;
    const uint32_t h = mix(w->id * 2654435761u + 5u);
    return w->woman ? SLOTS_M + (int)(h % SLOTS_W) : (int)(h % SLOTS_M);
}

static int body_for(const CrowdOne * w)
{
    int sum = 0, k;
    for (int b = 0; b < BODIES; b++)
        sum += body_of[b].woman == w->woman ? body_of[b].often : 0;
    k = (int)(mix(w->id + 91u) % (uint32_t)sum);
    for (int b = 0; b < BODIES; b++)
        if (body_of[b].woman == w->woman && (k -= body_of[b].often) < 0)
            return b;
    return 0;
}

static void colours_for(const CrowdOne * w, uint8_t t[4][4])
{
    // what people wear to a concert: mostly black, some white and grey, now and then a colour; jeans; hair in the colours hair has, and a few that it hasn't
    static const uint8_t top[14][3] = {{34, 34, 38}, {24, 24, 26}, {44, 42, 46}, {52, 52, 58}, {150, 148, 144}, {182, 180, 174}, {96, 98, 106}, {128, 26, 28}, {32, 48, 104}, {34, 82, 52},
                                       {118, 72, 30}, {92, 36, 96}, {168, 132, 40}, {38, 96, 112}};
    static const uint8_t low[7][3] = {{44, 58, 92}, {60, 78, 118}, {30, 36, 54}, {30, 30, 33}, {74, 72, 70}, {92, 84, 66}, {24, 24, 28}};
    static const uint8_t hair[11][3] = {{26, 20, 18}, {40, 28, 22}, {62, 42, 28}, {92, 62, 36}, {150, 112, 58}, {196, 160, 92}, {128, 56, 24}, {16, 15, 17}, {168, 24, 36}, {42, 92, 160}, {60, 150, 60}};
    static const uint8_t skin[6][3] = {{255, 246, 240}, {250, 232, 220}, {232, 206, 186}, {204, 170, 146}, {160, 124, 102}, {116, 86, 70}};
    const uint32_t h = mix(w->id * 40503u + 3u);
    const uint8_t * a = top[(h >> 3) % 14], * b = low[(h >> 9) % 7], * c = hair[(h >> 14) % (h >> 28 < 14 ? 8 : 11)], * d = skin[(h >> 20) % 6];
    for (int k = 0; k < 3; k++)
        t[0][k] = a[k], t[1][k] = b[k], t[2][k] = c[k], t[3][k] = d[k];
    // (one in three as they're painted)
    t[0][3] = h % 3 ? 225 : 0, t[1][3] = (h >> 5) % 3 ? 215 : 0, t[2][3] = (h >> 7) % 4 ? 235 : 0, t[3][3] = 255;
}

void crowd3d_meet(CrowdOne * w)
{
    Guest o;
    o.at[0] = w->p[0], o.at[1] = w->p[1], o.at[2] = w->p[2], o.at[3] = w->yaw;
    w->body = (uint8_t)body_for(w), w->pose = (uint8_t)slot_for(w);
    o.as[0] = w->size * (0.93f + 0.13f * rnd(w->id, 11)), o.as[1] = w->pose, o.as[2] = 0.96f + 0.13f * rnd(w->id, 12), o.as[3] = rnd(w->id, 13);
    colours_for(w, o.tint);
    memcpy(w->guest, &o, sizeof(o));
}

// There are sixty-eight ways of moving at a time for a floor of five hundred: dealt by chance, a dozen pairs of any thirty by the lens did the very same thing at the very same moment. So each has the way that whoever
// else has it is farthest off from them; and a body that isn't that of whoever's beside them
void crowd3d_deal(CrowdOne * who, int n)
{
    for (int i = 0; i < n; i++) {
        CrowdOne * w = &who[i];
        const int from = w->woman ? SLOTS_M : 0, many = w->woman ? SLOTS_W : SLOTS_M, first = (int)(mix(w->id * 2654435761u + 5u) % (uint32_t)many);
        float far_[SLOTS_M];
        uint32_t beside = 0;
        for (int k = 0; k < many; k++)
            far_[k] = 1e9f;
        for (int j = 0; j < i; j++) {
            const float dx = who[j].p[0] - w->p[0], dz = who[j].p[2] - w->p[2], d = dx * dx + dz * dz;
            if (who[j].woman != w->woman)
                continue;
            float * f = &far_[who[j].way - 1 - from];
            *f = fminf(*f, d);
            if (d < 2.2f * 2.2f)
                beside |= 1u << who[j].body;
        }
        int best = first;
        for (int k = 1; k < many; k++)
            if (far_[(first + k) % many] > far_[best] + 0.01f)
                best = (first + k) % many;
        w->way = (uint8_t)(from + best + 1);
        for (int k = 0; k < 8 && (w->body = (uint8_t)body_for(w), beside >> w->body & 1); k++)
            w->id = mix(w->id + 7919u);
    }
    // (for the log: pairs of them who'd do the same within three metres, as it was by chance and as it's dealt)
    int chance = 0, dealt = 0, twins = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < i; j++) {
            const float dx = who[j].p[0] - who[i].p[0], dz = who[j].p[2] - who[i].p[2];
            if (dx * dx + dz * dz > 9 || who[i].woman != who[j].woman)
                continue;
            const int many = who[i].woman ? SLOTS_W : SLOTS_M;
            chance += mix(who[i].id * 2654435761u + 5u) % (uint32_t)many == mix(who[j].id * 2654435761u + 5u) % (uint32_t)many;
            dealt += who[i].way == who[j].way, twins += who[i].body == who[j].body && dx * dx + dz * dz < 2.2f * 2.2f;
        }
    plat_log("crowd3d: %d people: %d pairs doing the same within 3 m (by chance it'd be %d), %d with the same body beside them", n, dealt, chance, twins);
    for (int i = 0; i < n; i++)
        crowd3d_meet(&who[i]);
}

void crowd3d_surf(CrowdOne * w)
{
    crowd3d_meet(w);
    Guest o;
    memcpy(&o, w->guest, sizeof(o));
    w->pose = (uint8_t)(S_SURF + w->woman), o.as[1] = w->pose;
    // (in something that's seen from the stage)
    static const uint8_t bright[4][3] = {{208, 204, 196}, {196, 44, 44}, {214, 172, 48}, {70, 150, 200}};
    memcpy(o.tint[0], bright[mix(w->id + 7u) % 4], 3), o.tint[0][3] = 235;
    memcpy(w->guest, &o, sizeof(o));
}

void crowd3d_draw(const float mv[16], const float eye[3], const CrowdOne * const * who, const float * px, int n, const CrowdLook * look)
{
    typedef char fits[sizeof(Guest) == sizeof(who[0]->guest) ? 1 : -1];
    (void)sizeof(fits);
    static Guest g[MOST];
    static uint8_t key[MOST];           // (body * LODS + how much of it)
    int count[BODIES * LODS] = {0}, first[BODIES * LODS], whole = 0, near = 0, some = 0, few = 0;
    if (!C.ok || n <= 0)
        return;
    const int64_t t0 = plat_now_us();
    n = n > MOST ? MOST : n;
    gfx_flush();
    poses(look);
    drawn_++;
    for (int i = 0; i < n; i++) {
        // (whoever's right there as the band is, a couple of dozen more nearly, a hundred or so less: the rest are as big as a thumbnail)
        const float tall = px[i] * look->fine;
        const int lod = tall > 330 && whole < 10 ? 0 : tall > 230 && near < 20 ? 1 : tall > 80 && some < 140 ? 2 : tall > 38 && few < 420 ? 3 : 4;
        whole += lod == 0, near += lod == 1, some += lod == 2, few += lod == 3;
        key[i] = (uint8_t)(who[i]->body * LODS + lod);
        count[key[i]]++;
    }
    for (int k = 0, at = 0; k < BODIES * LODS; k++)
        first[k] = at, at += count[k], count[k] = 0;
    // (they turn to whoever's singing or soloing, and as it goes from one to another the whole floor does)
    static float star[2];
    static double turned;
    const float k_ = look->beat < turned || look->beat > turned + 4 ? 1 : fminf(1, (float)(look->beat - turned) * 0.55f);
    turned = look->beat;
    star[0] += (look->star[0] - star[0]) * k_, star[1] += (look->star[2] - star[1]) * k_;
    // (whoever somebody's being handed over: their own pose on its way to the one that holds them up, by how near that one is)
    static float lifting[LIFTERS][PBONES * 12];
    int lifters = 0;
    const CrowdOne * up = look->surfer;
    for (int i = 0; i < n; i++) {
        Guest * o = &g[first[key[i]] + count[key[i]]++];
        memcpy(o, who[i]->guest, sizeof(Guest));
        if (who[i] == up)
            continue;
        const int row = who[i]->pit && who[i]->pit <= C.pits[C.shown] ? S_PIT + who[i]->pit - 1 : who[i]->pose;        // (not made yet, the first picture of it: as they stood)
        o->as[1] = (float)row;
        if (up && lifters < LIFTERS) {
            const float dx = o->at[0] - up->p[0], dz = o->at[2] - up->p[2], d = sqrtf(dx * dx * 1.4f + dz * dz * 0.6f);
            float k = (1.55f - d) / 0.75f * fminf(1, look->surf * 1.5f);
            if (k > 0.01f && fabsf(up->p[1] - o->at[1]) < 3) {
                k = k > 1 ? 1 : k * k * (3 - 2 * k);
                const float * a = C.pal[C.shown][row], * b = C.pal[C.shown][S_CARRY + who[i]->woman];
                for (int j = 0; j < PBONES * 12; j++)
                    lifting[lifters][j] = a[j] + (b[j] - a[j]) * k;
                o->as[1] = (float)(POSES + lifters++);
            }
        }
        if (who[i]->pit)
            continue;                   // (they've somewhere else to look)
        float a = atan2f(o->at[0] - star[0], o->at[2] - star[1]) - o->at[3];
        a -= 6.2831853f * floorf(a / 6.2831853f + 0.5f);
        o->at[3] += (a > 1 ? 1 : a < -1 ? -1 : a) * (0.35f + 0.45f * o->as[3]);
    }
    // (light, not screen numbers: squared, as the shader wants it)
    float all[3], keyl[3], flash[3], air[3];
    for (int c = 0; c < 3; c++) {
        all[c] = look->all[c] * look->all[c], keyl[c] = look->key[c] * look->key[c], flash[c] = look->flash[c] * look->flash[c];
        air[c] = 0.05f * all[c] + 0.012f * keyl[c];
    }
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    glUseProgram_(C.prog);
#ifdef GHV_CORE
    glUniformMatrix4fv(C.u_seen, 1, GL_FALSE, gc_mvp());
#endif
    glUniform3fv_(C.u_eye, 1, eye), glUniform3fv_(C.u_all, 1, all), glUniform3fv_(C.u_key, 1, keyl), glUniform3fv_(C.u_stage, 1, look->stage), glUniform3fv_(C.u_flash, 1, flash);
    glUniform3fv_(C.u_air, 1, air), glUniform1f_(C.u_half, look->half);
    glUniform1f_(C.u_beams, (float)look->beams);
    glUniform3fv_(C.u_fire, 3, look->fire[0]);
    if (look->beams)
        glUniform3fv_(C.u_beam, look->beams * 4, look->beam[0].at);
    {
        static float amp;
        amp += ((look->mood >= 3 ? 0.085f : look->mood == 2 ? look->big ? 0.075f : 0.035f : 0) * look->go - amp) * k_ * 0.8f;
        glUniform2f_(C.u_wave, amp, (float)(look->beat - floor(look->beat / 64) * 64));
    }
    C.at = (C.at + 1) % RING;
    glActiveTexture_(G_TEX0 + 1);
    glBindTexture(GL_TEXTURE_2D, C.bones[C.at]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, PBONES * 3, SLOTS, GL_RGBA, GL_FLOAT, C.pal[C.shown]);
    if (C.pits[C.shown])
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, S_PIT, PBONES * 3, C.pits[C.shown], GL_RGBA, GL_FLOAT, C.pal[C.shown][S_PIT]);
    if (lifters)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, POSES, PBONES * 3, lifters, GL_RGBA, GL_FLOAT, lifting);
    glActiveTexture_(G_TEX0);
    glBindTexture(G_LAYERS, C.pics);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindVertexArray_(C.vao);
    glBindBuffer_(G_ARRAY, C.inst[C.at]);
    glBufferSubData_(G_ARRAY, 0, n * (ptrdiff_t)sizeof(Guest), g);
    for (int l = 0; l < LODS; l++)          // (the nearest first: they hide the rest)
        for (int b = 0; b < BODIES; b++) {
            const int k = b * LODS + l;
            if (!count[k] || !C.lod[b][l].n)
                continue;
            const size_t at = (size_t)first[k] * sizeof(Guest);
            glVertexAttribPointer_(5, 4, GL_FLOAT, 0, sizeof(Guest), (void *)(at + offsetof(Guest, at)));
            glVertexAttribPointer_(6, 4, GL_FLOAT, 0, sizeof(Guest), (void *)(at + offsetof(Guest, as)));
            for (unsigned t = 0; t < 4; t++)
                glVertexAttribPointer_(7 + t, 4, GL_UNSIGNED_BYTE, 1, sizeof(Guest), (void *)(at + offsetof(Guest, tint) + 4 * t));
            glDrawElementsInstanced_(GL_TRIANGLES, (int)C.lod[b][l].n, GL_UNSIGNED_INT, (void *)((size_t)C.lod[b][l].first * 4), count[k]);
        }
    glBindVertexArray_(0);
    glBindBuffer_(G_ARRAY, 0);
    glBindTexture(G_LAYERS, 0);
    glActiveTexture_(G_TEX0 + 1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture_(G_TEX0);
    glUseProgram_(0);
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_CROWDLOG") != NULL;
    if (say) {                          // tests: how many of each, and how long this took
        static int was[LODS + 1], frames;
        static int64_t sum;
        sum += plat_now_us() - t0, frames++;
        const int now[LODS + 1] = {whole / 4, near / 8, some / 24, few / 64, (n - whole - near - some - few) / 64, 0};
        if (memcmp(now, was, sizeof(now)) || frames > 200)
            plat_log("crowd3d: beat %.1f: %d + %d + %d + %d + %d of them, %.0f us", look->beat, whole, near, some, few, n - whole - near - some - few, (double)sum / frames), memcpy(was, now, sizeof(was)), sum = 0, frames = 0;
    }
    glEnable(GL_BLEND);
    glLoadIdentity();
}

bool crowd3d_hand(const CrowdOne * who, float p[3])
{
    if (!C.ok || !C.posed)
        return false;
    const int s = who->pose, held = C.held[C.shown][s];
    if (held < 0)
        return false;
    Guest g;
    memcpy(&g, who->guest, sizeof(g));
    const float size = g.as[0], wide = size * g.as[2], c = cosf(who->yaw), sn = sinf(who->yaw), * at = C.hand[C.shown][s][held];
    const float x = at[0] * wide, y = at[1] * size, z = at[2] * wide;
    p[0] = who->p[0] + c * x + sn * z, p[1] = who->p[1] + y, p[2] = who->p[2] + c * z - sn * x;
    return true;
}
#endif
