// Star Power's lightning (included by game.c, after the bolts' own drawing: Bolts, bolt_line, bolt_path, bolt_glow).
//
// World Tour's (Do_StarPower_TeslaFX) runs from the player's instrument to the stage. Here what's struck this moment is worked out first, as strikes with a place and an age, and
// everything comes off that one list: the bolts, the light on whoever stands near them (tesla_on, from the side they're on), the pools on the boards and the little the room has of
// it. (The light was one number, thrown on the whole room: every spark over the strings lit it at random thirty times a second and each strike three times over, dark and bright
// by turns, and the guitarist in the middle of it stood there as if nothing had happened: "the lightning doest properly react with the characters", "weird lighting blinking" - the user)

static float clamp01(float v);
enum { TS_SKY, TS_CHAIN, TS_BACK, TS_HIT };
typedef struct {
    float a[3], z[3];           // from where, to where
    float age, gain, wide;      // since it hit (seconds; less than nothing: not yet); how strong; its width (a close shot's more)
    uint32_t id;
    uint8_t kind;
    int8_t who;                 // who it ends in (-1: nobody)
} Strike;

#ifdef __vita__
// (its processor makes every corner: half the points and the branches there, three strikes at once)
enum { TS_MOST = 3, TS_SEGS = 16, TS_FSEGS = 4, TS_FORKS = 2, TS_ARC = 12, TS_VEINS = 3, TS_MAXQ = 440 };
#else
enum { TS_MOST = 10, TS_SEGS = 32, TS_FSEGS = 8, TS_FORKS = 5, TS_ARC = 24, TS_VEINS = 7, TS_MAXQ = 1900 };
#endif

// the light of them as points, for whoever's near: where, and how strong a metre off
enum { TL_MOST = 48 };
static struct { int n; double t; struct { float at[3], k; } p[TL_MOST]; } tesla_lit;
static float tesla_struck[4] = {9, 9, 9, 9};    // seconds since each was hit (the band jumps at it: alive.c)
static float tesla_charge[4];           // how charged each of them is, 0..1: the player all through it, the others as the chain gets to them

// a value that wanders: from one of its own to the next, `rate` of them a second, never a jump (0..1)
static float tesla_wander(uint32_t k, double t, float rate)
{
    const double at = t * rate, f = floor(at);
    const uint32_t i = (uint32_t)(int64_t)f;
    const float u = (float)(at - f), s = u * u * (3 - 2 * u), a = tesla_rand(k + i * 977u), b = tesla_rand(k + (i + 1) * 977u);
    return a + (b - a) * s;
}

// How bright a bolt is so long after it hit: at once, gone in a tenth of a second, down the same way once more, weaker
static float strike_bolt(float age, bool calm)
{
    if (age < 0)
        return 0;
    float k = expf(-age / (calm ? 0.10f : 0.07f));
    if (!calm && age > 0.105f)
        k += 0.5f * fminf(1, (age - 0.105f) / 0.012f) * expf(-(age - 0.105f) / 0.055f);
    return k;
}

// and the light it throws: up in a fiftieth and down once, slower than the bolt itself. (Never by turns: that's a lamp with a loose wire)
static float strike_light(float age)
{
    return age < 0 ? 0 : fminf(1, 0.35f + age / 0.03f) * expf(-age / 0.15f);
}

static void tesla_point(const float at[3], float k)
{
    if (tesla_lit.n >= TL_MOST || k < 0.01f)
        return;
    memcpy(tesla_lit.p[tesla_lit.n].at, at, 12);
    tesla_lit.p[tesla_lit.n++].k = k;
}

// what of it falls on somebody at a place: the way it comes from (a unit) and how strong
static float tesla_on(const float at[3], float way[3])
{
    float all = 0, l = 0;
    way[0] = way[1] = way[2] = 0;
    if (!G.sp_active || fabs(G.t - tesla_lit.t) > 0.2)
        return 0;
    for (int i = 0; i < tesla_lit.n; i++) {
        const float v[3] = {tesla_lit.p[i].at[0] - at[0], tesla_lit.p[i].at[1] - at[1], tesla_lit.p[i].at[2] - at[2]};
        const float d2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2], w = tesla_lit.p[i].k / (d2 + 0.3f), d = 1 / sqrtf(d2 + 0.02f);
        for (int c = 0; c < 3; c++)
            way[c] += v[c] * d * w;
        all += w;
    }
    for (int c = 0; c < 3; c++)
        l += way[c] * way[c];
    l = sqrtf(l);
    for (int c = 0; c < 3 && l > 1e-5f; c++)
        way[c] /= l;
    // (from all round them it's less of a side light, and no less light)
    return all;
}

// What the stage throws on one of the band beside the show's own lamps where they stand: the beams they're in - each in its colour, from the housing it comes out of, as it goes over
// them - and the lightning, from the side it's on. (The beams are the show's housings, its light on people is other lamps: one went right through somebody and they
// never knew. "properly react with the characters and vice versa" - the user)
static void flash_on(int r, Band3DDraw * d)
{
    float way[3] = {0, 0, 0}, sum[3] = {0, 0, 0}, ax[3][3], at[3];
    if (cfg.light_fx)
        return;
    member_now(r, at);
    const LsBeam * bm;
    const int nb = ls_ready() ? ls_beams(&bm) : 0;
    for (int i = 0; i < nb; i++) {
        const LsBeam * b = &bm[i];
        const float v[3] = {at[0] - b->pos[0], at[1] - b->pos[1], at[2] - b->pos[2]}, t = v[0] * b->dir[0] + v[1] * b->dir[1] + v[2] * b->dir[2];
        if (t < 0.5f || t > b->range)
            continue;
        float off = 0;
        for (int c = 0; c < 3; c++) {
            const float e = v[c] - b->dir[c] * t;
            off += e * e;
        }
        // (half a body's width to each side of the cone, soft: they walk into it, it doesn't switch on)
        const float wide = b->r0 + (b->r1 - b->r0) * t / b->range + 0.45f, q = off / (wide * wide);
        if (q >= 1)
            continue;
        const float k = (1 - q) * (1 - q) * (1 - 0.55f * t / b->range), lum = 0.3f * b->col[0] + 0.59f * b->col[1] + 0.11f * b->col[2];
        for (int c = 0; c < 3; c++)
            sum[c] += b->col[c] * k, way[c] -= b->dir[c] * k * (lum + 0.1f);
    }
    // (as many as cross on them are no more than one good one; their colours as they are, a fifth of it white)
    const float top = fmaxf(sum[0], fmaxf(sum[1], sum[2])), mean = (sum[0] + sum[1] + sum[2]) / 3, kb = top > 0.01f ? 0.62f / (1 + 0.9f * top) : 0;
    float l = sqrtf(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    for (int c = 0; c < 3; c++)
        sum[c] = (sum[c] + 0.2f * (mean - sum[c])) * kb, way[c] = l > 1e-4f ? way[c] / l * top * kb : 0;
    if (G.sp_active && cfg.flashes < 2) {
        static const float blue[3] = {0.50f, 0.70f, 1.0f};
        float from[3], k = tesla_on(at, from);
        k = k / (1 + 0.45f * k) * (cfg.flashes ? 0.55f : 1);        // (a bolt right by them isn't white paint)
        for (int c = 0; c < 3; c++)
            sum[c] += blue[c] * k, way[c] += from[c] * k;
    }
    if (sum[0] + sum[1] + sum[2] < 0.03f)
        return;
    band3d_cam_axes(d, ax[0], ax[1], ax[2]);
    for (int c = 0; c < 3; c++)
        d->zap[c] = way[0] * ax[c][0] + way[1] * ax[c][1] + way[2] * ax[c][2], d->zapc[c] = sum[c];
#ifndef __vita__
    if (getenv("GHV_ZAPLOG"))
        fprintf(stderr, "zap t%.3f r%d %.2f %.2f %.2f from %.2f %.2f %.2f\n", G.t, r, sum[0], sum[1], sum[2], way[0], way[1], way[2]);
#endif
}

// where a bolt takes hold of them: a guitar's pegs, the drummer's hands, the singer's mic
static const float tesla_dy[4] = {-0.05f, 0.28f, -0.32f, -0.32f};
static void tesla_tip(int r, float out[3])
{
    if (r >= 2 && G.live_gtr_ok[r]) {
        for (int c = 0; c < 3; c++)
            out[c] = G.live_gtr[r][0][c] + (G.live_gtr[r][1][c] - G.live_gtr[r][0][c]) * 1.04f + G.live_gtr[r][2][c] * 0.02f;
        return;
    }
    member_now(r, out);
    out[1] += tesla_dy[r];
    if (r == 0 && (G.live_pick[0][1] != 0 || G.live_palm[0][1] != 0)) {
        const float * h = G.live_pick[0][1] > G.live_palm[0][1] ? G.live_pick[0] : G.live_palm[0];
        memcpy(out, h, 12), out[1] += 0.12f;
    }
}

// one of the four lamps nearest a place, 1.5 to 9 m off, with nothing of the lens in the way
static bool tesla_lamp(const float (*node)[3], int nn, const float from[3], const float eye[3], uint32_t id, float out[3])
{
    int cand[4], nc = 0;
    float cd[4];
    for (int i = 0; i < nn; i++) {
        const float v[3] = {node[i][0] - from[0], node[i][1] - from[1], node[i][2] - from[2]}, w[3] = {eye[0] - from[0], eye[1] - from[1], eye[2] - from[2]};
        const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l < 1.5f || l > 9)
            continue;
        float t = (w[0] * v[0] + w[1] * v[1] + w[2] * v[2]) / (l * l);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float e[3] = {w[0] - v[0] * t, w[1] - v[1] * t, w[2] - v[2] * t};
        if (e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < 1.2f * 1.2f)
            continue;
        int k = nc < 4 ? nc++ : l < cd[3] ? 3 : -1;
        if (k < 0)
            continue;
        for (; k > 0 && cd[k - 1] > l; k--)
            cand[k] = cand[k - 1], cd[k] = cd[k - 1];
        cand[k] = i, cd[k] = l;
    }
    if (nc)
        memcpy(out, node[cand[tesla_hash(id * 31u + 977u) % (uint32_t)nc]], 12);
    return nc > 0;
}

// a strike: its glow, its sheath, its white middle, its branches, and what it does where it lands. It comes down in a thirtieth of a second and keeps its way for as long as it lasts
static void strike_draw(Bolts * to, const Strike * s, bool calm, float flash_k, float floor_y, int forks)
{
    float ax[3], ay[3], len, p[TS_SEGS + 1][3];
    bolt_across(s->a, s->z, ax, ay, &len);
    const float k = fminf(1.15f, strike_bolt(s->age, calm) * s->gain), k2 = sqrtf(fminf(1, k)), big = 1 + 0.6f * flash_k * expf(-s->age / 0.045f);
    if (len < 0.1f || k < 0.03f)
        return;
    const uint32_t seed = tesla_hash(s->id * 977u + 31u);
    to->wide = s->wide;
    bolt_path(p, TS_SEGS + 1, s->a, s->z, fminf(0.13f * len, 0.95f), seed, seed ^ 0x51ab3u, ax, ay);
    // (coming down: its first stretch alone)
    int n = TS_SEGS + 1;
    if (s->age < 0.03f && s->kind != TS_BACK)
        n = 2 + (int)((TS_SEGS - 1) * fminf(1, 0.45f + s->age / 0.03f * 0.55f));
    const bool down = n > TS_SEGS;
    for (int g = 0; g < 3 && down; g++)
        bolt_glow(to, p[TS_SEGS * (2 * g + 1) / 6], fminf(4.4f, 1.2f + len * 0.5f), RGBA(50, 84, 255, (int)(60 * k * flash_k)));     // (the air round it)
    bolt_line(to, (const float (*)[3])p, n, 2, 0.85f * big, 0.62f * big, RGBA(66, 92, 255, (int)(150 * k2)), RGBA(58, 100, 255, (int)(130 * k2)));
    bolt_line(to, (const float (*)[3])p, n, 1, 0.27f * big, 0.19f * big, RGBA(140, 176, 255, (int)(230 * fminf(1, k))), RGBA(140, 190, 255, (int)(215 * fminf(1, k))));
    bolt_line(to, (const float (*)[3])p, n, 1, 0.12f * big, 0.085f * big, RGBA(255, 255, 255, (int)(255 * fminf(1, k * 1.25f))), RGBA(255, 255, 255, (int)(255 * fminf(1, k * 1.2f))));
    for (int f = 0; f < forks && down; f++) {
        // off its kinks, on the way it goes and aside, thinning to nothing; every other one with a twig of its own
        const uint32_t h = seed ^ (0x3c6ef372u * (uint32_t)(f + 1));
        const int at = 2 + (int)(tesla_rand(h) * (TS_SEGS - 8));
        const float fl = len * (0.10f + 0.24f * tesla_rand(h + 1)), side = (tesla_rand(h + 2) - 0.5f) * 2.4f, lift = (tesla_rand(h + 3) - 0.5f) * 1.6f, kf = k * (0.65f + 0.35f * tesla_rand(h + 9));
        float dir[3], tip[3], fx[3], fy[3], l2, fp[TS_FSEGS + 1][3];
        for (int c = 0; c < 3; c++)
            dir[c] = (s->z[c] - s->a[c]) / len + ax[c] * side + ay[c] * lift;
        const float dl = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int c = 0; c < 3; c++)
            tip[c] = p[at][c] + dir[c] / dl * fl;
        bolt_across(p[at], tip, fx, fy, &l2);
        bolt_path(fp, TS_FSEGS + 1, p[at], tip, 0.16f * fl, h, h ^ 0x77u, fx, fy);
        bolt_line(to, (const float (*)[3])fp, TS_FSEGS + 1, 2, 0.42f, 0.1f, RGBA(60, 100, 255, (int)(120 * fminf(1, kf))), RGBA(60, 100, 255, 0));
        bolt_line(to, (const float (*)[3])fp, TS_FSEGS + 1, 1, 0.10f, 0.02f, RGBA(225, 236, 255, (int)(235 * fminf(1, kf))), RGBA(150, 190, 255, (int)(30 * fminf(1, kf))));
#ifndef __vita__
        if (f & 1) {
            float tw[5][3], e[3];
            const int m = TS_FSEGS / 2;
            for (int c = 0; c < 3; c++)
                e[c] = fp[m][c] + (dir[c] / dl * 0.6f + fx[c] * (tesla_rand(h + 4) - 0.5f) * 2.2f + fy[c] * (tesla_rand(h + 5) - 0.5f) * 2.2f) * fl * 0.42f;
            bolt_across(fp[m], e, fx, fy, &l2);
            bolt_path(tw, 5, fp[m], e, 0.17f * l2, h + 6, h ^ 0x99u, fx, fy);
            bolt_line(to, (const float (*)[3])tw, 5, 1, 0.07f, 0.015f, RGBA(190, 214, 255, (int)(170 * fminf(1, kf))), RGBA(120, 160, 255, 0));
        }
#endif
    }
    if (!down)
        return;
    // where it lands: a white burst that opens as it dies, and the boards lit round there
    const float li = strike_light(s->age);
    bolt_glow(to, s->z, (1.0f + 1.6f * fminf(1, s->age / 0.12f)) * (s->kind == TS_BACK ? 0.8f : 1), RGBA(110, 160, 255, (int)(215 * fminf(1, k))));
    bolt_glow(to, s->z, 0.4f * big, RGBA(255, 255, 255, (int)(245 * fminf(1, k))));
    const float fy_ = floor_y + 0.03f, fr = s->kind == TS_BACK ? 1.6f : 2.0f;
    const float pool[4][3] = {{s->z[0] - fr, fy_, s->z[2] - fr}, {s->z[0] + fr, fy_, s->z[2] - fr}, {s->z[0] + fr, fy_, s->z[2] + fr}, {s->z[0] - fr, fy_, s->z[2] + fr}};
    const uint32_t pc = RGBA(76, 124, 255, (int)(150 * fminf(1, li * s->gain) * flash_k));
    bolt_quad(to, pool, true, pc, pc);
}

// a thin arc through points: its glow and its white middle
static void arc_draw(Bolts * to, const float (*p)[3], int n, float fat, float k0, float k1)
{
    k0 = clamp01(k0), k1 = clamp01(k1);
    if (k0 + k1 < 0.03f)
        return;
    bolt_line(to, p, n, 1, 0.44f * fat, 0.40f * fat, RGBA(70, 110, 255, (int)(165 * k0)), RGBA(70, 110, 255, (int)(165 * k1)));
    bolt_line(to, p, n, 1, 0.115f * fat, 0.10f * fat, RGBA(232, 242, 255, (int)(250 * k0)), RGBA(232, 242, 255, (int)(250 * k1)));
}

// electricity wound round something long from a to z: round it and round again, climbing, each turn behind it as much as before it (the instrument or the body itself hides that half).
// fr: one way across it (a unit); r0, r1: how far out at each end; turns; seed: which of them
static void arc_wound(Bolts * to, const float a[3], const float z[3], const float fr[3], float r0, float r1, float turns, float jag, uint32_t seed, float fat, float k, float climb)
{
    float p[TS_ARC + 1][3], ax[3], sd[3], l = 0;
    for (int c = 0; c < 3; c++)
        ax[c] = z[c] - a[c], l += ax[c] * ax[c];
    l = sqrtf(l);
    if (l < 0.05f || k < 0.03f)
        return;
    for (int c = 0; c < 3; c++)
        ax[c] /= l;
    sd[0] = ax[1] * fr[2] - ax[2] * fr[1], sd[1] = ax[2] * fr[0] - ax[0] * fr[2], sd[2] = ax[0] * fr[1] - ax[1] * fr[0];
    const float spin = (float)fmod(G.t * climb + tesla_rand(seed) , 1) * 6.2831853f;
    // (a stretch of it at a time, sliding along and coming round: all of it lit was a spring)
    const float mid = (float)fmod(G.t * 0.9 * (0.8 + 0.4 * tesla_rand(seed + 3)) + tesla_rand(seed + 4), 1) * 1.5f - 0.25f;
    for (int i = 0; i <= TS_ARC; i++) {
        const float u = i / (float)TS_ARC, ph = u * turns * 6.2831853f - spin, r = r0 + (r1 - r0) * u;
        const float j0 = (tesla_wander(seed + (uint32_t)i * 71u, G.t, 17) - 0.5f) * 2 * jag, j1 = (tesla_wander(seed + (uint32_t)i * 71u + 9000u, G.t, 17) - 0.5f) * 2 * jag;
        for (int c = 0; c < 3; c++)
            p[i][c] = a[c] + ax[c] * (l * u + j1 * 0.6f) + (fr[c] * cosf(ph) + sd[c] * sinf(ph)) * (r + j0);
    }
    // (in pieces, each as bright as it's near that stretch)
    for (int i = 0; i < TS_ARC; i += 4) {
        const float u0 = i / (float)TS_ARC, u1 = (i + 4) / (float)TS_ARC, d0 = (u0 - mid) / 0.34f, d1 = (u1 - mid) / 0.34f;
        arc_draw(to, (const float (*)[3])p + i, 5, fat, k * fmaxf(0.10f, 1.25f - d0 * d0), k * fmaxf(0.10f, 1.25f - d1 * d1));
    }
}

// a short arc off a point into the air: it reaches out, bends about and is gone, and the next goes another way
static void arc_stream(Bolts * to, const float from[3], const float way[3], float spread, float len, uint32_t seed, float every, float fat, float k)
{
    const double at = G.t / every + tesla_rand(seed), slot = floor(at);
    const float u = (float)(at - slot);
    const uint32_t id = seed * 131u + (uint32_t)(int64_t)slot * 7u;
    const float env = sinf(u * 3.14159f), l = len * (0.55f + 0.45f * tesla_rand(id + 1)) * fminf(1, 0.35f + u * 2.4f);
    float d[3], dl = 0, z[3], ax[3], ay[3], ll, p[9][3];
    for (int c = 0; c < 3; c++)
        d[c] = way[c] + (tesla_rand(id + 2 + (uint32_t)c) - 0.5f) * 2 * spread, dl += d[c] * d[c];
    dl = sqrtf(dl) + 1e-4f;
    for (int c = 0; c < 3; c++)
        z[c] = from[c] + d[c] / dl * l;
    bolt_across(from, z, ax, ay, &ll);
    bolt_path(p, 9, from, z, 0.15f * l, id, id ^ (uint32_t)(int)(G.t * 20), ax, ay);
    arc_draw(to, (const float (*)[3])p, 9, fat, k * env, k * env * 0.15f);
}

// their instrument as it's charged: k, how much
static void tesla_instrument(Bolts * to, int r, float k, bool close, float beat_glow, float since_hit)
{
    const float fat = close ? 1.5f : 1.05f;
    float tip[3];
    tesla_tip(r, tip);
    to->wide = close ? 3.0f : 1.4f;
    if (r >= 2 && G.live_gtr_ok[r]) {
        const float (*g)[3] = (const float (*)[3])G.live_gtr[r];
        float ax[3], l = 0, a[3], z[3];
        for (int c = 0; c < 3; c++)
            ax[c] = g[1][c] - g[0][c], l += ax[c] * ax[c];
        l = sqrtf(l) + 1e-4f;
        for (int c = 0; c < 3; c++)
            ax[c] /= l, a[c] = g[0][c] + (g[1][c] - g[0][c]) * 0.36f - g[2][c] * 0.012f, z[c] = g[0][c] + (g[1][c] - g[0][c]) * 1.12f - g[2][c] * 0.012f;
        // the strings, alight: brightest where the beat's charge has got to on its way up them
        float s[7][3];
        for (int i = 0; i < 7; i++)
            for (int c = 0; c < 3; c++)
                s[i][c] = g[0][c] + (g[1][c] - g[0][c]) * (-0.10f + 1.12f * i / 6) + g[2][c] * 0.03f;
        const float run = (1 - beat_glow) * 1.5f;
        for (int i = 0; i < 6; i++) {
            const float d0 = i / 6.0f - run, d1 = (i + 1) / 6.0f - run, k0 = k * (0.30f + 0.70f * expf(-d0 * d0 * 14)), k1 = k * (0.30f + 0.70f * expf(-d1 * d1 * 14));
            bolt_line(to, (const float (*)[3])s + i, 2, 1, 0.55f * fat, 0.55f * fat, RGBA(58, 104, 255, (int)(120 * k0)), RGBA(58, 104, 255, (int)(120 * k1)));
            bolt_line(to, (const float (*)[3])s + i, 2, 1, 0.12f * fat, 0.12f * fat, RGBA(176, 208, 255, (int)(170 * k0)), RGBA(176, 208, 255, (int)(170 * k1)));
        }
        // round the neck, and off the pegs
        arc_wound(to, a, z, g[2], 0.062f, 0.05f, 2.4f, 0.014f, 0x4100u + (uint32_t)r, fat * 0.8f, k, 1.5f);
#ifndef __vita__
        arc_wound(to, z, a, g[2], 0.055f, 0.075f, 1.7f, 0.018f, 0x4200u + (uint32_t)r, fat * 0.65f, k * 0.85f, 1.1f);
        for (int i = 0; i < 3; i++)
#else
        for (int i = 0; i < 1; i++)
#endif
            arc_stream(to, tip, ax, 0.75f, 0.42f, 0x4300u + (uint32_t)(r * 16 + i), 0.23f, fat * 0.8f, k);
        // each note struck throws a few off the strings, where the hand is
        if (since_hit >= 0 && since_hit < 0.16f && (G.live_pick[r][0] != 0 || G.live_pick[r][1] != 0)) {
            const float kh = k * expf(-since_hit / 0.055f);
            float at[3];
            for (int c = 0; c < 3; c++)
                at[c] = G.live_pick[r][c] + g[2][c] * 0.05f;
            bolt_glow(to, at, close ? 0.9f : 0.7f, RGBA(120, 168, 255, (int)(190 * kh)));
            const uint32_t id = (uint32_t)(int64_t)((G.t - since_hit) * 50);
            for (int i = 0; i < (vita_lite < 1 ? 3 : 1); i++) {
                float e[3], x[3], y[3], ll, p[9][3];
                const float along = (tesla_rand(id + (uint32_t)i) - 0.5f) * 2;
                for (int c = 0; c < 3; c++)
                    e[c] = at[c] + (g[2][c] * (0.35f + 0.5f * tesla_rand(id + 40 + (uint32_t)i)) + ax[c] * along + (tesla_rand(id + 7 * (uint32_t)i + (uint32_t)c) - 0.5f) * 0.8f) * 0.30f;
                bolt_across(at, e, x, y, &ll);
                bolt_path(p, 9, at, e, 0.16f * ll, id + 90u * (uint32_t)i, id + 5u, x, y);
                arc_draw(to, (const float (*)[3])p, 9, fat * 0.8f, kh, kh * 0.1f);
            }
        }
        return;
    }
    // the drummer's off his two hands and over the drums, the singer's off the mic: up and out
    static const float up[3] = {0, 1, 0};
    const int hands = r == 0 ? 2 : 1, each = vita_lite < 1 ? r == 0 ? 2 : 4 : 1;
    for (int h = 0; h < hands; h++) {
        const float * at = r == 0 ? h ? G.live_palm[0] : G.live_pick[0] : tip;
        if (r == 0 && at[0] == 0 && at[1] == 0)
            at = tip;
        for (int i = 0; i < each; i++)
            arc_stream(to, at, up, 0.95f, r == 0 ? 0.6f : 0.42f, 0x4400u + (uint32_t)(r * 64 + h * 8 + i), 0.19f + 0.03f * i, fat, k * (r == 0 ? 0.75f + 0.25f * beat_glow : 0.9f));
        bolt_glow(to, at, close ? 0.55f : 0.9f, RGBA(100, 150, 255, (int)(120 * k * (0.4f + 0.6f * beat_glow))));
    }
}

// round somebody's body from the boards to their head: they've been hit
static void tesla_body(Bolts * to, int r, float age, float k, bool close)
{
    if (k < 0.04f || age < 0 || age > 0.5f || (G.live_chest[r][0] == 0 && G.live_chest[r][2] == 0))
        return;
    static const float fr[3] = {0, 0, 1};
    const float * ch = G.live_chest[r], * hd = G.live_ends[r][0], e = expf(-age / 0.16f) * k;
    float a[3] = {ch[0], ch[1] - (r == 0 ? 0.55f : 1.15f), ch[2]}, z[3] = {ch[0], ch[1] + 0.5f, ch[2]};
    if (hd[1] > ch[1])
        z[0] = hd[0], z[1] = hd[1] + 0.12f, z[2] = hd[2];
    to->wide = close ? 3.0f : 1.5f;
    arc_wound(to, a, z, fr, 0.34f, 0.16f, 2.6f, 0.05f, 0x4600u + (uint32_t)r, close ? 1.5f : 1.1f, e, 2.2f);
#ifndef __vita__
    arc_wound(to, z, a, fr, 0.20f, 0.30f, 1.9f, 0.06f, 0x4700u + (uint32_t)r, close ? 1.2f : 0.9f, e * 0.9f, 1.7f);
#endif
}

// (the lamps of the stage's rig a bolt can come from: the venue's own Tesla nodes are the same ten points in every one of them, half on the floor at the band's feet and half 13 m up in
// the dark. A venue with neither: points over the stage, along the truss above the band and out over its front)
static int tesla_nodes(const float (**out)[3])
{
    static float rig[16][3], made[8][3];
    static int nrig = -1;
    static const Venue3D * of;
    if (of != G.venue3d) {
        of = G.venue3d, nrig = 0;
        float hs[256][3], mid[3] = {0, 0, 0};
        const int nh = ls_housings(hs, 256);
        for (int k = 0; k < 4; k++)
            for (int c = 0; c < 3; c++)
                mid[c] += venue3d_mark(G.venue3d, k)[c] / 4;
        // the lamps 2.5 to 10 m over the stage and within 12 m of the band, spread out: every other one by distance
        for (int i = 0; i < nh && nrig < 16; i++) {
            const float dx = hs[i][0] - mid[0], dy = hs[i][1] - mid[1], dz = hs[i][2] - mid[2];
            if (dy < 2.5f || dy > 10 || dx * dx + dz * dz > 12 * 12)
                continue;
            bool near = false;
            for (int j = 0; j < nrig && !near; j++) {
                const float ex = rig[j][0] - hs[i][0], ey = rig[j][1] - hs[i][1], ez = rig[j][2] - hs[i][2];
                near = ex * ex + ey * ey + ez * ez < 1.2f * 1.2f;
            }
            if (!near)
                memcpy(rig[nrig++], hs[i], 12);
        }
#ifndef __vita__
        plat_log("tesla: %d of the rig's %d lamps to strike", nrig, nh);
        if (getenv("GHV_TESLANODES"))
            nrig = 0;                   // tests: the venue's own nodes, as World Tour has them
#endif
    }
    if (nrig >= 3)
        return *out = (const float (*)[3])rig, nrig;
    if (G.ntesla > 0)
        return *out = (const float (*)[3])G.tesla, G.ntesla;
    const float * g = venue3d_mark(G.venue3d, 2), * b = venue3d_mark(G.venue3d, 3), * dk = venue3d_mark(G.venue3d, 0);
    const float top = fmaxf(fmaxf(g[1], b[1]), dk[1]) + 5.2f;
    for (int i = 0; i < 8; i++) {
        const float u = (i & 3) / 3.0f;
        made[i][0] = b[0] + (g[0] - b[0]) * (u * 1.4f - 0.2f);
        made[i][1] = top + (i < 4 ? 0.4f : -0.6f);
        made[i][2] = i < 4 ? dk[2] - 0.6f : (g[2] + b[2]) * 0.5f + 1.2f;
    }
    return *out = (const float (*)[3])made, 8;
}

static bool jumbo_on;
static void draw_tesla(const Band3DDraw * cam)
{
    if (!jumbo_on)
        tesla_over.n = 0;
    bool off = false;
#ifndef __vita__
    static int tlog;
    if (getenv("GHV_TESLALOG") && tlog++ % 60 == 0)
        plat_log("tesla: sp %d nodes %d venue %d band %d", G.sp_active, G.ntesla, G.venue3d != NULL, G.band[member_me()] != NULL);
    off = getenv("GHV_NOTESLA") != NULL;     // tests: no Star Power lightning
#endif
    const Sprite * glow = atlas_get(res.game, "glow");
    const int me = member_me();
    if (!G.sp_active || !G.venue3d || off || !glow || !G.band[me]) {
        G.tesla_flash = 0;
        if (!jumbo_on)
            tesla_lit.n = 0, memset(tesla_charge, 0, sizeof(tesla_charge)), tesla_struck[0] = tesla_struck[1] = tesla_struck[2] = tesla_struck[3] = 9;
        return;
    }
    const float (*nodes)[3];
    const int nn = tesla_nodes(&nodes);
    // the lens, for strips that face it, and its up for the glows
    const float cp = cosf(cam->cam_pitch), sp = sinf(cam->cam_pitch), cy = cosf(cam->cam_yaw), sy = sinf(cam->cam_yaw);
    const float f[3] = {-sy * cp, -sp, -cy * cp};
    float eye[3], rt[3] = {-f[2], 0, f[0]}, rl = sqrtf(rt[0] * rt[0] + rt[2] * rt[2]);
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] - f[c] * cam->cam_dist;
    if (rl < 1e-4f)
        rt[0] = 1, rt[2] = 0, rl = 1;
    rt[0] /= rl, rt[2] /= rl;
    const float cup[3] = {rt[1] * f[2] - rt[2] * f[1], rt[2] * f[0] - rt[0] * f[2], rt[0] * f[1] - rt[1] * f[0]};
    static float q[TS_MAXQ * 4][3], uv[TS_MAXQ * 4][2];
    static uint32_t col[TS_MAXQ * 4];
    Bolts bo = {q, uv, col, 0, TS_MAXQ, {eye[0], eye[1], eye[2]}, {cup[0], cup[1], cup[2]}, cam->ppm * cam->cam_dist * 720.0f / SCREEN_H, glow}, ov = bo;
    ov.q = tesla_over.q, ov.uv = tesla_over.uv, ov.col = tesla_over.col, ov.most = OVERQ;

    // ---- what's struck, on the song's beat
    const bool calm = cfg.flashes != 0, close = G.cine_shot >= 0 && G.cine_shot != CS_LINE && cam->cam_dist < 4.0f;
    const float flash_k = cfg.flashes >= 2 ? 0 : cfg.flashes ? 0.5f : 1;
    const double bq = G.t > 0 ? chart_quarters(G.chart, G.t) : G.t * 2, b2 = G.t > 0 ? chart_quarters(G.chart, G.t + 0.1) : (G.t + 0.1) * 2;
    const float spb = b2 - bq > 1e-3 ? (float)(0.1 / (b2 - bq)) : 0.5f, beat_age = (float)((bq - floor(bq)) * spb), storm = (float)(G.t - G.sp_on_t);
    const int bi = (int)floor(bq), in_bar = ((bi % 4) + 4) % 4;
    // whose the picture is: near, or through a long lens from afar; else the player's
    int on_it = me;
    if (G.cine_shot >= 0 && G.cine_shot != CS_LINE && G.cine_who >= 0 && G.cine_who < 4 && G.band[G.cine_who] && G.live_t[G.cine_who] > G.t - 0.5 && G.live_t[G.cine_who] <= G.t + 0.5) {
        float x, y, big = 0;
        if (close || (band3d_screen(cam, G.live_chest[G.cine_who], &x, &y, &big) && big > 130))
            on_it = G.cine_who;
    }
    TeslaStage ts = {nodes, nn, {0, 0, 0}, venue3d_mark(G.venue3d, 0)[2], 1, {eye[0], eye[1], eye[2]}, {f[0], f[1], f[2]}, {rt[0], rt[1], rt[2]}, close};
    for (int k = 0; k < 4; k++)
        for (int c = 0; c < 3; c++)
            ts.mid[c] += venue3d_mark(G.venue3d, k)[c] / 4;
    ts.back_way = ts.deep < ts.mid[2] ? -1 : 1;
    Strike st[TS_MOST];
    int ns = 0;
    float hit_age[4] = {9, 9, 9, 9}, room = 0;
    // the way the chain goes: from the player to the nearest of the others, and on from there
    int chain[4] = {me}, nc = 1;
    for (int k = 1; k < 4; k++) {
        int best = -1;
        float bd = 1e9f, a[3], z[3];
        tesla_tip(chain[k - 1], a);
        for (int o = 0; o < 4; o++) {
            bool in = !G.band[o] || !G.band3d[o];
            for (int i = 0; i < nc; i++)
                in |= chain[i] == o;
            if (in)
                continue;
            tesla_tip(o, z);
            const float d = (z[0] - a[0]) * (z[0] - a[0]) + (z[2] - a[2]) * (z[2] - a[2]);
            if (d < bd)
                bd = d, best = o;
        }
        if (best < 0)
            break;
        chain[nc++] = best;
    }
    #define STRIKE(KIND, WHO, AGE, GAIN, ID) (st[ns] = (Strike){.age = (AGE), .gain = (GAIN), .wide = close ? 3.0f : 1.0f, .id = (ID), .kind = (KIND), .who = (WHO)}, &st[ns])
    // Star Power goes on: down on the player and through all the band, one after another, and a storm of them behind for half a second. Then on the beat: a bar's first the same,
    // smaller; its third one down on the player alone; the other two behind
    for (int ev = 0; ev < 3; ev++) {
        // (ev 0: its going on; 1 and 2: this beat, and the one before while its light's still there)
        const bool start = ev == 0;
        const float age = start ? storm : ev == 1 ? beat_age : beat_age + spb;
        const int beat_ = start ? 0 : (in_bar - (ev - 1) + 4) % 4;
        const uint32_t id = start ? 0x77000u + (uint32_t)(int64_t)(G.sp_on_t * 16) * 32u : 0x100000u + (uint32_t)(bi - (ev - 1)) * 32u;
        if (age < 0 || age > 0.62f || (!start && storm - age < 0.3f))
            continue;
        const float g = start ? 1.3f : beat_ == 0 ? 1.0f : beat_ == 2 ? 0.8f : 0.6f;
        room = fmaxf(room, strike_light(age) * (start ? 1.0f : beat_ == 0 ? 0.42f : 0.2f));
        const int first = close ? on_it : me;
        if ((start || !(beat_ & 1)) && ns < TS_MOST) {
            // down on them: from a lamp; in a close shot from over their shoulder, the size of the picture
            Strike * s = STRIKE(close ? TS_HIT : TS_SKY, (int8_t)first, age, g, id);
            tesla_tip(first, s->z);
            bool ok = true;
            if (close) {
                const float sd = (tesla_hash(id) & 64 ? 1 : -1) * (1.3f + 0.8f * tesla_rand(id));
                for (int c = 0; c < 3; c += 2)
                    s->a[c] = s->z[c] + rt[c] * sd - f[c] * 0.35f;
                s->a[1] = s->z[1] + 3.2f, s->wide = start ? 4.0f : 2.8f;
            } else
                ok = tesla_lamp(nodes, nn, s->z, eye, id, s->a);
            if (ok) {
                ns += age < 0.4f;
                hit_age[first] = fminf(hit_age[first], age);
            }
        }
        // on from them to the others, a twentieth of a second each
        const int hops = start || beat_ == 0 ? nc - 1 : 0;
        for (int k = 0; k < hops; k++) {
            const float a = age - 0.05f * (k + 1);
            if (a < 0)
                break;
            hit_age[chain[k + 1]] = fminf(hit_age[chain[k + 1]], a);
            if (a > 0.4f || ns >= TS_MOST || (vita_lite >= 1 && k))
                continue;
            Strike * s = STRIKE(TS_CHAIN, (int8_t)chain[k + 1], a, g * 0.9f, id + 1 + (uint32_t)k);
            tesla_tip(chain[k], s->a), tesla_tip(chain[k + 1], s->z);
            // (not through the lens)
            float near = 1e9f;
            for (int i = 0; i < 9; i++) {
                float d = 0;
                for (int c = 0; c < 3; c++) {
                    const float v = s->a[c] + (s->z[c] - s->a[c]) * i / 8 - eye[c];
                    d += v * v;
                }
                near = fminf(near, d);
            }
            ns += near > 1.0f;
        }
        // and behind the band, somewhere the picture shows
        const int behind = start ? 5 : beat_ == 0 ? 1 : (beat_ & 1) || close ? 1 : 0;
        for (int k = 0; k < behind && ns < TS_MOST; k++) {
            const float a = age - (start ? 0.09f * k : 0);
            if (a < 0 || a > 0.4f)
                continue;
            Strike * s = STRIKE(TS_BACK, -1, a, start ? 1 : 0.8f, id + 8 + (uint32_t)k);
            ns += tesla_behind(cam, &ts, s->id, s->a, s->z);
        }
    }
    #undef STRIKE
    // how charged each of them is now: the player's all through it, whoever the picture's of a little, the rest for half a second after it gets to them
    const float glow_ = expf(-beat_age / 0.2f), in = clamp01(storm / 0.25f);
    float charge[4];
    for (int o = 0; o < 4; o++) {
        const float after = hit_age[o] < 1.5f ? expf(-hit_age[o] / 0.4f) : 0;
        charge[o] = !G.band[o] || !G.band3d[o] ? 0 : fmaxf(o == me ? in : o == on_it ? 0.55f * in : 0, after);
    }
#ifndef __vita__
    if (getenv("GHV_TESLALOG"))
        for (int a = 0; a < ns; a++)
            plat_log("strike %.3f id %u kind %d on %d age %.3f: %.2f %.2f %.2f -> %.2f %.2f %.2f", G.t, st[a].id, st[a].kind, st[a].who, st[a].age, st[a].a[0], st[a].a[1], st[a].a[2], st[a].z[0], st[a].z[1], st[a].z[2]);
#endif

    // ---- its light: the strikes', a few points along each, and the charged instruments' own
    if (!jumbo_on) {
        tesla_lit.n = 0, tesla_lit.t = G.t;
        for (int a = 0; a < ns; a++) {
            const float li = strike_light(st[a].age) * st[a].gain * (st[a].kind == TS_BACK ? 0.7f : 1);
            float len = 0;
            for (int c = 0; c < 3; c++)
                len += (st[a].z[c] - st[a].a[c]) * (st[a].z[c] - st[a].a[c]);
            len = sqrtf(len);
            for (int i = 0; i < 4 && li > 0.02f; i++) {
                float at[3];
                for (int c = 0; c < 3; c++)
                    at[c] = st[a].z[c] + (st[a].a[c] - st[a].z[c]) * (0.08f + 0.26f * i);
                tesla_point(at, li * fminf(len, 5) * 0.34f);
            }
        }
        for (int o = 0; o < 4; o++) {
            float at[3];
            tesla_where(o, at);
            if (o >= 2 && G.live_gtr_ok[o])
                for (int c = 0; c < 3; c++)
                    at[c] += G.live_gtr[o][2][c] * 0.4f;
            else
                at[2] += 0.45f;
            tesla_point(at, 0.17f * charge[o] * (0.45f + 0.55f * glow_ + 0.12f * (tesla_wander(0x900u + (uint32_t)o, G.t, 9) - 0.5f)));
        }
        memcpy(tesla_charge, charge, sizeof(tesla_charge)), memcpy(tesla_struck, hit_age, sizeof(tesla_struck));
        // (the room's: once up, once down, a third of a second)
        G.tesla_flash = 0.42f * flash_k * room;
    }

    // ---- and its drawing
    const int forks = vita_lite < 1 ? TS_FORKS : 2;
    for (int a = 0; a < ns; a++)
        strike_draw(st[a].kind == TS_HIT || st[a].kind == TS_CHAIN ? &ov : &bo, &st[a], calm, flash_k, venue3d_mark(G.venue3d, st[a].who >= 0 ? st[a].who : 0)[1], forks);
    // over the boards from under whoever's been hit, the charge running off into the floor
    for (int o = 0; o < 4; o++) {
        const float age = hit_age[o], grow = fminf(1, age / 0.07f), dies = expf(-fmaxf(0, age - 0.07f) / 0.13f);
        if (age > 0.6f || dies < 0.06f)
            continue;
        float from[3];
        member_now(o, from);
        from[1] = venue3d_mark(G.venue3d, o)[1] + 0.03f;
        bo.wide = close ? 3.0f : 1.8f;
        const int veins = o == on_it || vita_lite < 1 ? TS_VEINS : 2;
        for (int k = 0; k < veins; k++) {
            const uint32_t id = (uint32_t)bi * 11u + (uint32_t)(k + o * 16) + 0x9100u;
            const float th = (k + 0.7f * tesla_rand(id)) * 6.2831853f / veins, l = (0.8f + 1.7f * tesla_rand(id ^ 0x2du)) * grow;
            const float to[3] = {from[0] + cosf(th) * l, from[1], from[2] + sinf(th) * l}, fl_[3] = {-sinf(th), 0, cosf(th)}, none[3] = {0, 0, 0};
            float p[9][3];
            bolt_path(p, 9, from, to, 0.20f * l, id, id ^ 0x5u, fl_, none);
            bolt_line(&bo, (const float (*)[3])p, 9, 1, 0.34f, 0.10f, RGBA(60, 112, 255, (int)(150 * dies)), RGBA(60, 112, 255, 0));
            bolt_line(&bo, (const float (*)[3])p, 9, 1, 0.10f, 0.03f, RGBA(225, 240, 255, (int)(240 * dies)), RGBA(150, 195, 255, (int)(40 * dies)));
        }
        tesla_body(&ov, o, age, o == on_it || !close ? 1 : 0.5f, close);
    }
    // the charged instruments
    for (int o = 0; o < 4; o++)
        if (charge[o] > 0.05f && (o == on_it || o == me || vita_lite < 1))
            tesla_instrument(&ov, o, charge[o], close && o == on_it, glow_, o == me ? (float)(G.t - G.last_hit_t) : -1);
    // the sparks off the player's: streaks flying out, each a fifth of a second, thickest on the beat
    float from[3];
    tesla_where(me, from);
    ov.wide = 0;
    for (int k = 0; k < 6; k++) {
        const double born = floor(G.t * 24) / 24 - k / 24.0;
        const float age = (float)(G.t - born);
        if (age < 0 || age > 0.2f)
            continue;
        const uint32_t h = (uint32_t)(int64_t)(born * 24) * 2654435761u;
        const float th = tesla_rand(h) * 6.2831853f, z = tesla_rand(h ^ 0x5bd1e995u) * 2 - 1, rr = sqrtf(1 - z * z), v = 4 + 0.5f * tesla_rand(h + 1);
        const float dir[3] = {rr * cosf(th), z, rr * sinf(th)};
        float sp_[2][3];
        for (int c = 0; c < 3; c++)
            sp_[1][c] = from[c] + dir[c] * v * age, sp_[0][c] = sp_[1][c] - dir[c] * 0.35f;
        const int fa = (int)(255 * (1 - age / 0.2f) * (0.25f + 0.75f * glow_));
        bolt_line(&ov, (const float (*)[3])sp_, 2, 1, 0.02f, 0.06f, RGBA(150, 190, 255, fa / 3), RGBA(215, 232, 255, fa));
    }
    tesla_over.n = jumbo_on ? 0 : ov.n, tesla_over.on = on_it, tesla_over.glow = glow;
    tesla_where(on_it, tesla_over.at);
#ifndef __vita__
    if (getenv("GHV_TESLALOG") && tlog % 60 == 2)
        plat_log("tesla: %d strips behind (of %d), %d before (of %d), %d strikes, room %.2f", bo.n, TS_MAXQ, ov.n, OVERQ, ns, G.tesla_flash);
#endif
    if (!bo.n)
        return;
    gfx_blend(BLEND_ADD);
    band3d_quads_glow(true);
    for (int at = 0; at < bo.n; at += 120)
        band3d_quads(cam, glow->tex, (const float (*)[3])q + at * 4, (const float (*)[2])uv + at * 4, col + at * 4, bo.n - at < 120 ? bo.n - at : 120);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
}
