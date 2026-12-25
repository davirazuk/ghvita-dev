// src/vita_math.h against the C library's own: gcc -O2 -o /tmp/vm tools/dev/vita_math_test.c -lm && /tmp/vm
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
static float lib_sin(float x) { return sinf(x); }
static float lib_cos(float x) { return cosf(x); }
static float lib_floor(float x) { return floorf(x); }
static float lib_ceil(float x) { return ceilf(x); }
static float lib_hyp(float x, float y) { return hypotf(x, y); }
#include "../../src/vita_math.h"
static float any(float most) { return ((float)rand() / RAND_MAX * 2 - 1) * most; }
int main(void)
{
    double s = 0, c = 0, h = 0;
    long bad = 0;
    for (int k = 0; k < 6; k++) {
        const float most[6] = {0.01f, 1, 7, 100, 3000, 11999};
        double ws = 0, wc = 0;
        for (int i = 0; i < 3000000; i++) {
            const float x = any(most[k]), y = any(most[k]);
            const double a = fabs((double)vm_sin(x) - sin((double)x)), b = fabs((double)vm_cos(x) - cos((double)x));
            ws = a > ws ? a : ws, wc = b > wc ? b : wc;
            bad += vm_floor(x) != lib_floor(x) || vm_ceil(x) != lib_ceil(x) || vm_max(x, y) != (x > y ? x : y) || vm_min(x, y) != (x < y ? x : y);
            const double e = fabs((double)vm_hypot(x, y) - lib_hyp(x, y)) / (lib_hyp(x, y) + 1e-12);
            h = e > h ? e : h;
        }
        printf("to %g: sine off by %.2g, cosine %.2g (the library's %.2g)\n", most[k], ws, wc, fabs((double)lib_sin(most[k]) - sin((double)most[k])));
        s = ws > s ? ws : s, c = wc > c ? wc : c;
    }
    const float whole[] = {0, -0.0f, 1, -1, 2.5f, -2.5f, 8388607.5f, -8388607.5f, 1e9f, -1e9f, 3e9f, -3e9f, 0.99999994f, -0.99999994f, 1e-30f, -1e-30f};
    for (unsigned i = 0; i < sizeof(whole) / sizeof(whole[0]); i++)
        bad += vm_floor(whole[i]) != lib_floor(whole[i]) || vm_ceil(whole[i]) != lib_ceil(whole[i]);
    printf("hypotf off by %.2g of itself; floor, ceil, least, most wrong: %ld\n", h, bad);
    return bad || s > 2e-6 || c > 2e-6 || h > 3e-7;
}
