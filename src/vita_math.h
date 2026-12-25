// The Vita's small maths, put before every file of the game's there (CMakeLists.txt: -include). Its C library's own are calls, each with the number carried from the float registers to the others and back,
// and careful about things that never come up: a frame asked for the greater or the lesser of two numbers 6,600 times, 1,600 hypotf and 2,000 sines and cosines, some two milliseconds of its main thread
// in the sixteen it has. These are a few instructions where they're used. (tools/dev/vita_math_test.c holds them against the library's)
#pragma once
#include <math.h>

static inline float vm_max(float a, float b) { return b > a ? b : a; }
static inline float vm_min(float a, float b) { return b < a ? b : a; }
static inline double vm_maxd(double a, double b) { return b > a ? b : a; }
static inline double vm_mind(double a, double b) { return b < a ? b : a; }
// (metres and pixels: nothing near what a square overflows at)
static inline float vm_hypot(float x, float y) { return __builtin_sqrtf(x * x + y * y); }
static inline float vm_floor(float x)
{
    if (!(x > -8388608.0f && x < 8388608.0f))
        return x;                       // (whole already, or no number)
    const float t = (float)(int)x;
    return t > x ? t - 1 : t;
}
static inline float vm_ceil(float x)
{
    if (!(x > -8388608.0f && x < 8388608.0f))
        return x;
    const float t = (float)(int)x;
    return t < x ? t + 1 : t;
}

// a sine: how many quarter turns, what's left of one (pi/2 in three pieces, so a few thousand turns still leave it whole), and its series; to a millionth. Past that the library's own
static inline float vm_turn(float x, int more, float far_)
{
    if (!(x > -12000.0f && x < 12000.0f))
        return far_;
    const float q = x * 0.636619772367581f;
    const int n = (int)(q + (q < 0 ? -0.5f : 0.5f)), k = n + more;
    const float f = (float)n, r = ((x - f * 1.5703125f) - f * 4.837512969970703125e-4f) - f * 7.549789948768648e-8f, r2 = r * r;
    const float v = k & 1 ? 1 + r2 * (-0.5f + r2 * (4.16666418e-2f + r2 * (-1.38873162e-3f + r2 * 2.44331571e-5f)))
                          : r + r * r2 * (-1.66666546e-1f + r2 * (8.33216087e-3f + r2 * -1.95152959e-4f));
    return k & 2 ? -v : v;
}
static float vm_far_sin(float x) __attribute__((noinline, unused));
static float vm_far_sin(float x) { return sinf(x); }
static float vm_far_cos(float x) __attribute__((noinline, unused));
static float vm_far_cos(float x) { return cosf(x); }
static float vm_sin(float x) __attribute__((unused));
static float vm_sin(float x) { return x > -12000.0f && x < 12000.0f ? vm_turn(x, 0, 0) : vm_far_sin(x); }
static float vm_cos(float x) __attribute__((unused));
static float vm_cos(float x) { return x > -12000.0f && x < 12000.0f ? vm_turn(x, 1, 0) : vm_far_cos(x); }

#undef fmaxf
#undef fminf
#undef fmax
#undef fmin
#undef hypotf
#undef floorf
#undef ceilf
#undef sinf
#undef cosf
#define fmaxf vm_max
#define fminf vm_min
#define fmax vm_maxd
#define fmin vm_mind
#define hypotf vm_hypot
#define floorf vm_floor
#define ceilf vm_ceil
#define sinf vm_sin
#define cosf vm_cos
