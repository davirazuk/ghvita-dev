// The 3D crowd (src/crowd3d.c) without the game or a graphics card: its people and its moves drawn in software, a sheet of them, in a second or two.
//   gcc -O2 -std=gnu99 -Isrc -o /tmp/crowd_view test/crowd_view.c -lm && /tmp/crowd_view <band3d dir> out.ppm moves|bodies|lods|one <move>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "ext/stb_image.h"
#undef STB_IMAGE_IMPLEMENTATION
#include "../src/crowd3d.c"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "band_mats.inc"

static const char * dir_;
const char * disc_band_dir(void) { return dir_; }
void plat_log(const char * f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); fputc('\n', stderr); va_end(a); }
int64_t plat_now_us(void) { return 0; }
int band3d_part_paint(const char * name, int part, float f[3])
{
    f[0] = f[1] = f[2] = 1;
    for (size_t i = 0; i < sizeof(wt_mat_model) / sizeof(wt_mat_model[0]); i++)
        if (!strcmp(wt_mat_model[i].name, name) && part < wt_mat_model[i].n) {
            const uint16_t * p = wt_mat_part[wt_mat_model[i].first + part];
            if (!p[0])
                return 0;
            const uint8_t * r = wt_mat_rec[p[0] - 1];
            for (int c = 0; c < 3; c++)
                f[c] = r[c] / 127.5f * 1.24f;
            return r[17];
        }
    return 0;
}

static uint8_t * img;
static float * zb;
static int W, H;

static void draw_body(const People * P, int body, int lod, const float * pal, int ox, int oy, int w, int h, float ppm, float yaw, float feet)
{
    static float X[70000][3], N[70000][3];
    const uint32_t * ix = P->ix + P->lod[body][lod].first;
    const uint32_t n = P->lod[body][lod].n;
    const float cy = cosf(yaw), sy = sinf(yaw), lx = 0.35f, ly = 0.62f, lz = 0.70f;
    uint32_t lo = 0xffffffffu, hi = 0;
    for (uint32_t i = 0; i < n; i++)
        lo = ix[i] < lo ? ix[i] : lo, hi = ix[i] > hi ? ix[i] : hi;
    for (uint32_t i = lo; i <= hi; i++) {
        const CVert * v = &P->v[i];
        float q[3] = {0, 0, 0}, m[3] = {0, 0, 0};
        const float wa = v->b[2] / 255.0f;
        for (int k = 0; k < 2; k++) {
            const float * M = pal + v->b[k] * 12, wk = k ? 1 - wa : wa;
            for (int r = 0; r < 3; r++)
                q[r] += wk * (M[r * 4] * v->p[0] + M[r * 4 + 1] * v->p[1] + M[r * 4 + 2] * v->p[2] + M[r * 4 + 3]), m[r] += wk * (M[r * 4] * v->n[0] + M[r * 4 + 1] * v->n[1] + M[r * 4 + 2] * v->n[2]);
        }
        // (looked at from in front of them: they face -z)
        const float x = q[0] * cy + q[2] * sy, z = -q[0] * sy + q[2] * cy, a = m[0] * cy + m[2] * sy, b = -m[0] * sy + m[2] * cy, l = sqrtf(a * a + m[1] * m[1] + b * b) + 1e-6f;
        X[i - lo][0] = ox + w / 2.0f - x * ppm, X[i - lo][1] = oy + h - feet - q[1] * ppm, X[i - lo][2] = z;
        N[i - lo][0] = -a / l, N[i - lo][1] = m[1] / l, N[i - lo][2] = -b / l;
    }
    for (uint32_t t = 0; t < n; t += 3) {
        const uint32_t a = ix[t] - lo, b = ix[t + 1] - lo, c = ix[t + 2] - lo;
        const float * A = X[a], * B = X[b], * C = X[c], d = (B[0] - A[0]) * (C[1] - A[1]) - (C[0] - A[0]) * (B[1] - A[1]);
        if (fabsf(d) < 1e-7f)
            continue;
        int x0 = (int)floorf(fminf(A[0], fminf(B[0], C[0]))), x1 = (int)ceilf(fmaxf(A[0], fmaxf(B[0], C[0]))), y0 = (int)floorf(fminf(A[1], fminf(B[1], C[1]))), y1 = (int)ceilf(fmaxf(A[1], fmaxf(B[1], C[1])));
        x0 = x0 < ox ? ox : x0, y0 = y0 < oy ? oy : y0, x1 = x1 >= ox + w ? ox + w - 1 : x1, y1 = y1 >= oy + h ? oy + h - 1 : y1;
        const CVert * va = &P->v[a + lo], * vb = &P->v[b + lo], * vc = &P->v[c + lo];
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                const float px = x + 0.5f, py = y + 0.5f, u = ((px - A[0]) * (C[1] - A[1]) - (C[0] - A[0]) * (py - A[1])) / d, v = ((B[0] - A[0]) * (py - A[1]) - (px - A[0]) * (B[1] - A[1])) / d, k = 1 - u - v;
                if (u < 0 || v < 0 || k < 0)
                    continue;
                const float z = k * A[2] + u * B[2] + v * C[2];
                if (z >= zb[y * W + x])
                    continue;
                const float uv[2] = {(k * va->uv[0] + u * vb->uv[0] + v * vc->uv[0]) / 4096, (k * va->uv[1] + u * vb->uv[1] + v * vc->uv[1]) / 4096};
                const uint8_t * tx = pic_at(va->b[3], uv);
                if (tx[3] * (va->c[3] & 63) / 63 < 110)
                    continue;
                float nn[3], l = 0;
                for (int q = 0; q < 3; q++)
                    nn[q] = k * N[a][q] + u * N[b][q] + v * N[c][q];
                l = 0.38f + 0.62f * fabsf(nn[0] * lx + nn[1] * ly + nn[2] * lz) / (sqrtf(v3_dot(nn, nn)) + 1e-6f);
                for (int q = 0; q < 3; q++) {
                    const float o = tx[q] * (k * va->c[q] + u * vb->c[q] + v * vc->c[q]) / 128 * l;
                    img[(y * W + x) * 3 + q] = (uint8_t)(o > 255 ? 255 : o);
                }
                zb[y * W + x] = z;
            }
    }
}

int main(int n, char ** v)
{
    if (n < 4)
        return 1;
    dir_ = v[1];
    static People P;
    if (!people_make(&P)) {
        fprintf(stderr, "not made\n");
        return 1;
    }
    for (int b = 0; b < BODIES; b++)
        fprintf(stderr, "%-16s %6u %6u %6u %6u triangles\n", body_of[b].name, P.lod[b][0].n / 3, P.lod[b][1].n / 3, P.lod[b][2].n / 3, P.lod[b][3].n / 3);
    fprintf(stderr, "%d corners (%zu KB), %d indices, %d pictures\n", P.nv, P.nv * sizeof(CVert) / 1024, P.ni, P.npic);
    const bool moves = !strcmp(v[3], "moves"), one = !strcmp(v[3], "one"), lods = !strcmp(v[3], "lods");
    const int cw = one ? 230 : 118, ch = one ? 420 : 215, cols = moves ? 16 : one ? 8 : BODIES, rows = moves ? MOVES : one ? 2 : lods ? LODS : 2;
    const float ppm = one ? 165 : 84;
    W = cols * cw, H = rows * ch;
    img = malloc((size_t)W * H * 3), zb = malloc((size_t)W * H * sizeof(float));
    for (int i = 0; i < W * H; i++)
        zb[i] = 1e9f, img[i * 3] = img[i * 3 + 1] = img[i * 3 + 2] = (uint8_t)(46 + (((i % W) / cw + (i / W) / ch) & 1) * 8);
    static float pal[PBONES * 12];
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            const int mv = moves ? r : one ? atoi(v[4]) : MV_NOD, body = moves ? (c < 8 ? (r * 3) % 10 : 10 + r % 4) : one ? (n > 5 ? atoi(v[5]) : 0) : c;
            const float b = moves ? (c % 8) * 0.25f : one ? c * 0.25f : 0, rnd[4] = {0.5f, 0.5f, 0.6f, moves ? (c < 8 ? 0.8f : 0.2f) : 0.3f};
            Stance s;
            stance_of(mv, b, rnd, r & 1, 1, &s);
            stance_pose(&joints_of[body_of[body].woman], &s, pal, NULL);
            draw_body(&P, body, lods ? r : 0, pal, c * cw, r * ch, cw, ch, ppm, moves ? 0.45f : one ? (r ? 3.1416f + 0.5f : 0.4f) : r == 1 && !lods ? 3.1416f : 0.25f, 10);
        }
    FILE * f = fopen(v[2], "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(img, 3, (size_t)W * H, f);
    fclose(f);
    return 0;
}
