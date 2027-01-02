// The HUD's metal, for both its styles. The rails were flat grey planks in three even greys; this is a picture of a rail as it's made - satin steel brushed along its length, a bright chamfer down its outer
// edge, a groove cut by its inner one, a screw every metre and a half - laid along them, and over it what light there is on the stage, running along that metal as the rail's seen from nearer or further.

enum { STEEL_W = 256, STEEL_H = 512, STEEL_HALF = STEEL_W / 2 };
#define STEEL_LONG 1.55f                // metres of rail the picture is
#define STEEL_BODY(u) ((1.0f + (u) * (STEEL_HALF - 2)) / STEEL_W)               // the left half: the metal, 0 its outer side .. 1 the board's
#define STEEL_GLOSS(u) ((STEEL_HALF + 1.0f + (u) * (STEEL_HALF - 2)) / STEEL_W) // the right half: how much of a light each bit of it throws back

static float steel_noise(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}

// a scratch of the brush: as fine as a dot across, and long
static float steel_brush(int x, int y, int long_)
{
    const float v = (float)y / long_, f = v - floorf(v), s = f * f * (3 - 2 * f);
    const int a = (int)floorf(v), n = STEEL_H / long_;
    return steel_noise(x, a % n) * (1 - s) + steel_noise(x, (a + 1) % n) * s;
}

// what it's like u of the way across: how light, how much it shines, how solid
static void steel_profile(float u, float * v, float * gloss, float * solid)
{
    static const struct { float u, v, g; } k[] = {
        {0.000f, 10, 0}, {0.030f, 12, 0}, {0.042f, 150, 0.9f}, {0.066f, 212, 1}, {0.090f, 168, 0.75f}, {0.116f, 112, 0.34f}, {0.170f, 101, 0.28f}, {0.300f, 96, 0.34f}, {0.430f, 88, 0.24f}, {0.630f, 76, 0.12f},
        {0.648f, 34, 0}, {0.668f, 20, 0}, {0.686f, 26, 0}, {0.700f, 128, 0.55f}, {0.718f, 92, 0.28f}, {0.800f, 74, 0.16f}, {0.900f, 60, 0.08f}, {0.935f, 92, 0.30f}, {0.958f, 44, 0}, {1.000f, 16, 0}};
    const int n = sizeof(k) / sizeof(k[0]);
    int i = 0;
    while (i + 2 < n && u > k[i + 1].u)
        i++;
    const float t = clamp01((u - k[i].u) / (k[i + 1].u - k[i].u));
    *v = k[i].v + (k[i + 1].v - k[i].v) * t, *gloss = k[i].g + (k[i + 1].g - k[i].g) * t;
    *solid = clamp01(u / 0.022f);
}

static Tex * steel_tex(void)
{
    static Tex * t;
    static bool tried;
    if (tried)
        return t;
    tried = true;
    uint8_t * px = malloc((size_t)STEEL_W * STEEL_H * 4);
    if (!px)
        return NULL;
    for (int y = 0; y < STEEL_H; y++)
        for (int x = 0; x < STEEL_HALF; x++) {
            const float u = (x - 0.5f) / (STEEL_HALF - 2);
            float v, g, a;
            steel_profile(clamp01(u), &v, &g, &a);
            const bool face = u > 0.11f && u < 0.64f, inner = u > 0.71f && u < 0.92f;
            if (face || inner) {
                // brushed: fine lines along it, a few of them deep, and broad uneven patches as a hand leaves
                const float fine = steel_brush(x, y, 64) - 0.5f, deep = steel_brush(x + 977, y, 128), patch = steel_brush(x / 9 + 31, y, 128) - 0.5f;
                v += fine * 15 + (deep > 0.90f ? 16 : deep < 0.08f ? -13 : 0) + patch * 9;
                g *= 0.80f + 0.40f * (fine + 0.5f);
            } else if (u > 0.040f && u < 0.10f)
                v -= steel_noise(x / 2, y / 5 + 400) > 0.965f ? 62 : 0;             // (the chamfer, nicked here and there)
            // the screw: sunk in the face, its slot crooked
            const float dx = (u - 0.385f) * 0.225f, dy = ((float)y / STEEL_H - 0.5f) * STEEL_LONG * 0.62f, r = sqrtf(dx * dx + dy * dy) / 0.0205f;     // (0.62: longer up the board, or it'd be seen as a dash)
            if (r < 1.34f) {
                const float up = clamp01(0.5f + dy / 0.041f);                       // (1 at its far side, which the light comes from)
                if (r > 1.0f) {
                    const float e = (1.34f - r) / 0.34f;
                    v += ((up < 0.5f ? 150 : 16) - v) * fminf(1, e * 1.8f), g *= 1 - e * 0.5f;
                } else {
                    const float slot = fabsf(dx * 0.84f + dy * 0.54f) / 0.0205f;
                    v = slot < 0.17f ? 14 : 92 + 74 * up - 30 * r * r, g = slot < 0.17f ? 0 : 0.62f * (1 - r * 0.5f);
                }
            }
            const int c = (int)(v < 0 ? 0 : v > 255 ? 255 : v);
            uint8_t * q = px + ((size_t)y * STEEL_W + x) * 4, * s = q + STEEL_HALF * 4;
            q[0] = (uint8_t)(c * 97 / 100), q[1] = (uint8_t)(c * 98 / 100), q[2] = (uint8_t)(c > 248 ? 255 : c + c / 34 + 2), q[3] = (uint8_t)(255 * a);
            s[0] = s[1] = s[2] = 255, s[3] = (uint8_t)(255 * clamp01(g) * a);
        }
    t = tex_rgba(px, STEEL_W, STEEL_H, TEX_MIPMAP | TEX_REPEAT);
    free(px);
    return t;
}

// ---- the light on it

// what the stage's lamps are, washed out as metal has them
static void steel_lamp(float c[3], float much)
{
    const float top = fmaxf(0.15f, fmaxf(G.key_col[0], fmaxf(G.key_col[1], G.key_col[2])));
    for (int i = 0; i < 3; i++)
        c[i] = (0.42f + 0.58f * clamp01(G.key_col[i] / top)) * much;
}

// the multiplier's colour, the same in both styles and as the games have it: amber, green, purple, and Star Power's blue
static uint32_t mult_colour(int base)
{
    return G.sp_active ? RGBA(120, 215, 255, 255) : base >= 4 ? RGBA(214, 122, 255, 255) : base == 3 ? RGBA(112, 240, 120, 255) : base == 2 ? RGBA(255, 178, 66, 255) : RGBA(214, 219, 228, 255);
}

static int mult_base(void)
{
    const int m = multiplier(), b = G.sp_active ? m / 2 : m;
    return b < 1 ? 1 : b > 4 ? 4 : b;
}

// what's thrown along the rails: a multiplier gained runs up them in its colour; Star Power sends a pulse on every beat. How bright at z, and in which colour
static float steel_pulse(float z, uint32_t * c)
{
    const float up = ev_at(G.ev.up, 0.42f);
    *c = mult_colour(mult_base());
    if (up < 1) {
        const float at = -0.8f + 8.5f * up, d = (z - at) / 0.85f;
        return expf(-d * d) * (1 - up * up) * 1.25f;
    }
    if (G.sp_active && cfg.flashes < 2) {
        const double q = G.t > 0 ? chart_quarters(G.chart, G.t) : 0;
        const float at = -0.8f + 8.5f * (float)(q - floor(q)), d = (z - at) / 0.7f;
        return expf(-d * d) * 0.55f;
    }
    return 0;
}

#ifdef __vita__
enum { STEEL_RUN = 4 };
#else
enum { STEEL_RUN = 10 };
#endif

// A stretch of it on the board: q its corners (x, z) - outer near, inner near, inner far, outer far - and ua, ub the part of the picture across it. dark: 1 as it is. a0, a1: how solid at either end
static void steel_lay(const float q[4][2], float ua, float ub, float dark, float a0, float a1)
{
    Tex * t = steel_tex();
    const float deep = fabsf(q[3][1] - q[0][1]);
    const int n = deep < 0.35f && STEEL_RUN > 4 ? 4 : STEEL_RUN;
    float px[STEEL_RUN + 1][2][3], zs[STEEL_RUN + 1];
    for (int i = 0; i <= n; i++) {
        // (closer together where it's near, as the screen has it)
        const float s = (float)i / n, k = s * (0.45f + 0.55f * s);
        for (int e = 0; e < 2; e++) {
            const float * a = q[e ? 1 : 0], * b = q[e ? 2 : 3];
            st_pt3(a[0] + (b[0] - a[0]) * k, 0, a[1] + (b[1] - a[1]) * k, px[i][e]);
        }
        zs[i] = q[0][1] + (q[3][1] - q[0][1]) * k;
    }
    gfx_tex(t);
    for (int i = 0; i < n; i++) {
        float p[4][3], uv[4][2];
        uint32_t c[4];
        memcpy(p[0], px[i][0], 12), memcpy(p[1], px[i][1], 12), memcpy(p[2], px[i + 1][1], 12), memcpy(p[3], px[i + 1][0], 12);
        for (int k = 0; k < 4; k++) {
            const int j = k >= 2 ? i + 1 : i;
            const float z = zs[j], far_ = clamp01(z / 9), v = dark * (0.98f - 0.30f * far_) * 255, s = (float)j / n;
            uv[k][0] = t ? STEEL_BODY(k == 0 || k == 3 ? ua : ub) : 0, uv[k][1] = -z / STEEL_LONG;
            c[k] = RGBA((int)v, (int)v, (int)v, (int)(255 * (a0 + (a1 - a0) * s)));
        }
        gfx_quad((const float (*)[3])p, (const float (*)[2])uv, c);
    }
    if (G.view_mode == 1)
        return;
    // the lamps on it: two long soft shines that wander as the lamps do, and what runs up it
    float lamp[3];
    steel_lamp(lamp, 0.62f);
    const float t_ = (float)G.t, g0 = 0.9f + 1.1f * sinf(t_ * 0.41f), g1 = 4.6f + 1.9f * sinf(t_ * 0.29f + 1.7f);
    gfx_blend(BLEND_ADD);
    for (int i = 0; i < n; i++) {
        float p[4][3], uv[4][2];
        uint32_t c[4];
        int most = 0;
        memcpy(p[0], px[i][0], 12), memcpy(p[1], px[i][1], 12), memcpy(p[2], px[i + 1][1], 12), memcpy(p[3], px[i + 1][0], 12);
        for (int k = 0; k < 4; k++) {
            const int j = k >= 2 ? i + 1 : i;
            const float z = zs[j], s = (float)j / n, a = (a0 + (a1 - a0) * s) * dark, e0 = (z - g0) / 1.0f, e1 = (z - g1) / 1.6f, sh = 0.16f + 0.74f * expf(-e0 * e0) + 0.60f * expf(-e1 * e1);
            uint32_t pc;
            const float pu = steel_pulse(z, &pc);
            int o[3];
            for (int b = 0; b < 3; b++) {
                o[b] = (int)((lamp[b] * sh * 150 + (float)((pc >> (8 * b)) & 255) * pu) * a);
                o[b] = o[b] > 255 ? 255 : o[b];
                most = o[b] > most ? o[b] : most;
            }
            uv[k][0] = t ? STEEL_GLOSS(k == 0 || k == 3 ? ua : ub) : 0, uv[k][1] = -z / STEEL_LONG;
            c[k] = RGBA(o[0], o[1], o[2], 255);
        }
        if (most > 3)
            gfx_quad((const float (*)[3])p, (const float (*)[2])uv, c);
    }
    gfx_blend(BLEND_ALPHA);
}

// a plain length of rail between two distances from the board's edge
static void steel_rail(float e, float side, float out, float in, float z0, float z1, float a0, float a1)
{
    const float q[4][2] = {{e + side * out, z0}, {e + side * in, z0}, {e + side * in, z1}, {e + side * out, z1}};
    steel_lay(q, 0, 1, 1, a0, a1);
}
