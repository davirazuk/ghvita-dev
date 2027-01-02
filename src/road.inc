// The road, as Guitar Hero 3 itself has it: measured off the game running, beside ours with the same song, line by line. Ours had World Tour's: a hair of a line on every beat, strings a pixel wide, and steel rails
// wide of the buttons. Where it lies and how fast it goes were Guitar Hero 3's already, and still it felt slower and flatter: what says how fast a road goes is what's painted on it. So: a bar on every beat and a
// thinner one on every half, a few lines of the screen thick however far off; wound strings as thick as they are there, each into a black clip behind its button; and a thin line for an edge, right at the
// outer buttons, that changes colour on every beat, and into others with Star Power to use, or on, or with the crowd about to throw them out.

enum { ROAD_TW = 32, ROAD_TH = 64 };
#define ROAD_COIL 0.27f                 // how much of the road the picture's wire is (eight turns of it)

// one small picture for all of it: a wound wire on the left, going round; on the right a soft edged line, white, for the bars, the edges and the clips
static Tex * road_tex(void)
{
    static Tex * t;
    static bool tried;
    if (tried)
        return t;
    tried = true;
    static uint8_t px[ROAD_TW * ROAD_TH * 4];
    for (int y = 0; y < ROAD_TH; y++)
        for (int x = 0; x < ROAD_TW; x++) {
            uint8_t * q = px + (y * ROAD_TW + x) * 4;
            const bool wire = x < ROAD_TW / 2;
            const float s = ((float)(x % (ROAD_TW / 2)) + 0.5f) / (ROAD_TW / 4) - 1, a = 1 - fabsf(s);
            float v = 255;
            if (wire) {
                // (theirs is a dark wire with a small light bead on every turn, right along its middle, and from half way up the road the beads are gone and it's a thin dark line. Stripes all across it, as it
                // had at first, made a pale grey stick of it)
                const float turn = (float)y / 8 + 0.16f * s + 8, p = turn - floorf(turn), up = powf(sinf(3.14159265f * p), 1.4f);
                v = 62 + 14 * up + 172 * up * expf(-s * s * 5.5f);
            }
            q[0] = q[1] = q[2] = (uint8_t)(v > 255 ? 255 : v);
            q[3] = (uint8_t)(255 * fminf(1, a * (wire ? 4.0f : 2.6f)));
        }
    t = tex_rgba(px, ROAD_TW, ROAD_TH, TEX_MIPMAP | TEX_REPEAT);
    return t;
}
#define ROAD_U(k) ((ROAD_TW / 2 + 1 + (k) * (ROAD_TW / 2 - 2)) / (float)ROAD_TW)       // across its line, 0..1
#define ROAD_W(k) ((1 + (k) * (ROAD_TW / 2 - 2)) / (float)ROAD_TW)                     // across its wire

// how many lines of a 720 line screen a length of the road is there
static float road_lines_a(float z, float * line)
{
    float x, y0, y1;
    project(0, 0, z, &x, &y0), project(0, 0, z + 0.1f, &x, &y1);
    *line = y0 * 720 / SCREEN_H;
    return fmaxf(1, (y0 - y1) * 10 * 720 / SCREEN_H);
}

// a bar across it, thick and thin as theirs are where they are on the screen: from string to string and a little over, and not into the edges (theirs stop at 2.43 lanes), the road showing through a little
#define BAR_HALF 2.43f
static void road_bar(float z, bool strong)
{
    float line;
    const float per = road_lines_a(z, &line), px = strong ? 3.0f + 2.4f * fmaxf(-0.2f, (line - 374) / 212) : 2.3f, d = px * 0.66f / per;
    const uint32_t c = with_alpha(strong ? RGBA(172, 173, 171, 226) : RGBA(150, 151, 149, 160), fade(z));
    const float p[4][3] = {{-BAR_HALF, 0.005f, z - d}, {BAR_HALF, 0.005f, z - d}, {BAR_HALF, 0.005f, z + d}, {-BAR_HALF, 0.005f, z + d}};
    const float uv[4][2] = {{ROAD_U(0), 0.5f}, {ROAD_U(0), 0.5f}, {ROAD_U(1), 0.5f}, {ROAD_U(1), 0.5f}};
    const uint32_t cc[4] = {c, c, c, c};
    gfx_quad(p, uv, cc);
}

static void road_bars(float t)
{
    const Chart * c = G.chart;
    int lo = 0, hi = c->beat_count;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (c->beats[mid].time / 1e6 < t - 1.0)
            lo = mid + 1;
        else
            hi = mid;
    }
    gfx_tex(road_tex());
    for (int i = lo; i < c->beat_count; i++) {
        const double at = c->beats[i].time / 1e6, next = i + 1 < c->beat_count ? c->beats[i + 1].time / 1e6 : at;
        const float z = time_z(at);
        if (z > Z_FAR)
            break;
        if (z > Z_NEAR)
            road_bar(z, true);
        // (the half beats too, in a song of up to 180 a minute: thin_fretbar_8note_params in its scripts. They name quarters as well, up to 120 - and the game itself draws none at 111)
        const float half = time_z((at + next) / 2);
        if (next - at > 1 / 3.05 && next - at < 4 && half < Z_FAR && half > Z_NEAR)
            road_bar(half, false);
    }
}

// What holds a string behind its button: a collar that opens out of the button's rim and draws in along the string till it's as thin as that is, soft at its sides. (It was a low bell, flat black, with a hard edge:
// "the black thingy is too black and doesnt point right" - an arrowhead standing straight up, with the string leaving it at a slant. It lies along the road now, longer, so it leans as its string does, and it's dark
// steel: lit down the one side, lighter to where the string comes out of it)
#define CLIP_TIP 0.325f
static void road_clip(float x)
{
#ifdef __vita__
    enum { N = 6, COLS = 4 };
    static const float at[COLS + 1] = {-1, -0.62f, 0, 0.62f, 1};
    static const uint8_t lit[COLS + 1] = {10, 62, 26, 8, 0}, solid[COLS + 1] = {0, 255, 255, 255, 0};
#else
    enum { N = 11, COLS = 6 };
    static const float at[COLS + 1] = {-1, -0.84f, -0.46f, 0, 0.46f, 0.84f, 1};
    static const uint8_t lit[COLS + 1] = {0, 20, 62, 30, 14, 4, 0}, solid[COLS + 1] = {0, 255, 255, 255, 255, 255, 0};
#endif
    const float mid = ROAD_U(0.5f), from = 0.075f;
    float z0 = 0, w0 = 0, g0 = 0;
    for (int k = 0; k <= N; k++) {
        const float u = (float)k / N, in = 1 - u, z = from + (CLIP_TIP - from) * u, w = 0.046f + 0.215f * in * in * sqrtf(in), g = 22 + 46 * u * u;
        for (int c = 0; k && c < COLS; c++) {
            const float p[4][3] = {{x + at[c] * w0, 0.0100f, z0}, {x + at[c + 1] * w0, 0.0100f, z0}, {x + at[c + 1] * w, 0.0100f, z}, {x + at[c] * w, 0.0100f, z}}, uv[4][2] = {{mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}};
            uint32_t cc[4];
            for (int i = 0; i < 4; i++) {
                const int q = i == 0 || i == 3 ? c : c + 1;
                const float v = (i < 2 ? g0 : g) + lit[q] * (0.55f + 0.45f * (i < 2 ? (float)(k - 1) / N : u));
                cc[i] = RGBA((int)v, (int)(v * 1.01f), (int)(v * 1.07f), solid[q]);
            }
            gfx_quad(p, uv, cc);
        }
        z0 = z, w0 = w, g0 = g;
    }
}

// the strings, and what holds each behind its button. A struck one shakes on its line and dies away, bright in its colour (string_off)
static void road_strings(void)
{
    const uint32_t holding = fx_holding();
    const float start = CLIP_TIP - 0.03f, end = Z_FAR;
    gfx_tex(road_tex());
    for (int l = 0; l < G.lanes; l++) {
        const float x = lane_x(l);
        float lit, was = string_off(l, start, end, holding, &lit);
        const uint32_t c0 = tint_mix(RGBA(118, 118, 122, 255), tint_mix(lane_colour[G.sp_active ? 5 : lane_art(l)], WHITE, 0.35f), lit);
        float z = start;
        while (z < end) {
            const float seg = z < 4 ? 0.32f : 0.7f, zb = fminf(end, z + seg), now = string_off(l, zb, end, holding, &lit), h0 = (0.041f + 0.0003f * z) * (1 + 0.4f * lit), h1 = (0.041f + 0.0003f * zb) * (1 + 0.4f * lit);
            const float p[4][3] = {{x + was - h0, 0.008f, z}, {x + was + h0, 0.008f, z}, {x + now + h1, 0.008f, zb}, {x + now - h1, 0.008f, zb}};
            const float v0 = z / ROAD_COIL, v1 = zb / ROAD_COIL, uv[4][2] = {{ROAD_W(0), v0}, {ROAD_W(1), v0}, {ROAD_W(1), v1}, {ROAD_W(0), v1}};
            const uint32_t a = with_alpha(c0, fade(z)), b = with_alpha(c0, fade(zb)), cc[4] = {a, a, b, b};
            gfx_quad(p, uv, cc);
            was = now, z = zb;
        }
        road_clip(x);
    }
}

// Its edges: a thin line down either side from its far end to the foot of the screen, inside the steel rail and under the outer buttons' rims. White on the one beat and on the next what's to be known: pale blue, bluer with Star Power to use, red when it's nearly over
static void road_edges(void)
{
    const Chart * c = G.chart;
    int lo = 0, hi = c->beat_count;
    const double t = draw_now();
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (c->beats[mid].time / 1e6 <= t)
            lo = mid + 1;
        else
            hi = mid;
    }
    const bool other = (lo & 1) || cfg.flashes >= 2;            // (Screen flashes off: lit, and still)
    uint32_t col = RGBA(222, 224, 226, 255);
    if (other)
        col = G.sp_active ? RGBA(150, 232, 255, 255) : G.rock < 0.167f && !cfg.nofail ? RGBA(255, 74, 74, 255) : G.sp >= 0.5f ? RGBA(112, 184, 255, 255) : RGBA(160, 224, 226, 255);
    if (G.miss_flash > 0.05f && cfg.flashes < 2)
        col = tint_mix(col, RGBA(255, 40, 36, 255), fminf(1, G.miss_flash * (cfg.flashes ? 0.35f : 0.8f)));
    gfx_tex(road_tex());
    for (int side = -1; side <= 1; side += 2) {
        const float x = side * 2.50f;       // (where Guitar Hero 3's road ends)
        float z = Z_NEAR;
        while (z < Z_FAR) {
            const float zb = fminf(Z_FAR, z + (z < 3 ? 0.9f : 1.6f)), h0 = 0.030f + 0.0030f * fmaxf(0, z), h1 = 0.030f + 0.0030f * fmaxf(0, zb);
            const float p[4][3] = {{x - h0, 0.011f, z}, {x + h0, 0.011f, z}, {x + h1, 0.011f, zb}, {x - h1, 0.011f, zb}}, uv[4][2] = {{ROAD_U(0), 0.5f}, {ROAD_U(1), 0.5f}, {ROAD_U(1), 0.5f}, {ROAD_U(0), 0.5f}};
            const uint32_t a = with_alpha(col, fade(z)), b = with_alpha(col, fade(zb)), cc[4] = {a, a, b, b};
            gfx_quad(p, uv, cc);
            z = zb;
        }
    }
}

// A long note that was missed, or let go of: a dull charcoal bar as wide as it was, dark at its edges, going on down the road and off the screen's foot. (It was a pale blur, like breath on a window)
static void road_dead(float x, float z0, float z1, float z_true)
{
    z0 = fmaxf(z0, Z_NEAR);
    gfx_tex(road_tex());
    const float mid = ROAD_U(0.5f), cap = fminf(0.10f, (z_true - z0) * 0.5f);
    float z = z0;
    while (z < z1 - 1e-3f) {
        float zb = z < z_true - cap ? fminf(z1, z_true - cap) : z1;
        zb = zb <= z + 1e-3f ? z1 : zb;
        for (int i = 0; i < 3; i++) {           // (cut where the road fades, as held_cut: else all of a long one is half gone)
            const float from = cfg.speed > 10 ? 0.8f : 0.6f, f = Z_FAR * (from + (1 - from) * (float)i * 0.36f);
            if (f > z + 0.01f && f < zb - 0.01f) {
                zb = f;
                break;
            }
        }
        for (int k = 0; k < 2; k++) {
            // the dark of it, then the bar itself on that, lighter along its middle
            const float w = (k ? 0.100f : 0.118f), wa = w * (z > z_true - cap ? fmaxf(0.45f, (z_true - z) / cap) : 1), wb = w * (zb > z_true - cap ? fmaxf(0.45f, (z_true - zb) / cap) : 1);
            const uint32_t edge = k ? RGBA(42, 42, 45, 255) : RGBA(8, 8, 10, 230), on = k ? RGBA(84, 84, 88, 255) : edge;
            for (int side = -1; side <= 1; side += 2) {
                const float p[4][3] = {{x, 0.0115f, z}, {x + side * wa, 0.0115f, z}, {x + side * wb, 0.0115f, zb}, {x, 0.0115f, zb}}, uv[4][2] = {{mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}};
                const uint32_t cc[4] = {with_alpha(on, fade(z)), with_alpha(edge, fade(z)), with_alpha(edge, fade(zb)), with_alpha(on, fade(zb))};
                gfx_quad(p, uv, cc);
            }
        }
        z = zb;
    }
}

// ---- a note that's being held, as Guitar Hero 3 has it: measured on the game itself, a green one of sixteen seconds with the whammy worked. A straight bar of the lane's own colour, a quarter of a lane wide and round at
// its end, white-hot along its middle, and a soft light a lane's third out to either side. It doesn't sway: what the whammy does is make it thicker, three times at the most, where it begins; and that goes on up it,
// at a third of the road's speed (0.364 of it), so that how the bar was worked can be read off it. (Ours swung from side to side like a snake, with the string it lies on standing still or shaking by itself beside it)
#define HELD_HALF 0.120f
#define HELD_MOST 0.390f
#define HELD_CLIMB 0.364f

// the picture of it, across: light in the middle and solid to its edges, gone within a hair of them; on the right, only the line down its middle
static Tex * held_tex(void)
{
    static Tex * t;
    static bool tried;
    enum { W = 64, H = 4 };
    if (tried)
        return t;
    tried = true;
    static uint8_t px[W * H * 4];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t * q = px + (y * W + x) * 4;
            const bool line = x >= W / 2;
            const float s = fabsf(((float)(x % (W / 2)) + 0.5f) / (W / 4) - 1);
            const float v = line ? 1 : 1 - 0.20f * s * s * s;           // (its sides a shade down: round, not a strip of tape)
            q[0] = q[1] = q[2] = (uint8_t)(255 * v);
            q[3] = (uint8_t)(255 * (line ? expf(-s * s * 7) * fminf(1, (1 - s) * 4) : fminf(1, (1 - s) * 7)));
        }
    return t = tex_rgba(px, W, H, 0);
}

// how thick it is for where the whammy was `i` sixtieths ago (0 .. 1): square in the shoulders, as the real one's. Pushed half way it's most of the way thick, and a quick shake is beads on a string, not a row of diamonds
#define WHAM_MANY ((int)(sizeof(G.wham.v) / sizeof(G.wham.v[0])))
static float held_bar(int i)
{
    const float v = i < 0 || i >= WHAM_MANY - 1 ? 0 : fminf(1, fmaxf(0, (G.wham.v[(G.wham.at - i + WHAM_MANY) % WHAM_MANY] - 0.06f) / 0.62f));
    return v * v * (3 - 2 * v);
}

// one more cut across it, and those it needs on the way where the road fades out far off (from its foot to there in one piece, all of it was half faded)
static int held_cut(float * z, float * w, int n, float at, float v)
{
    const float from = cfg.speed > 10 ? 0.8f : 0.6f, was = z[n - 1], width = w[n - 1];
    for (int i = 0; i < 3; i++) {
        const float f = Z_FAR * (from + (1 - from) * (float)i * 0.36f);
        if (f > was + 0.01f && f < at - 0.01f)
            z[n] = f, w[n] = width + (v - width) * (f - was) / (at - was), n++;
    }
    z[n] = at, w[n] = v;
    return n + 1;
}

// `on`: it's being held (lit, and moved by the whammy); off, it's the tail of a note still on its way: the same bar, unlit, so that nothing but its light changes as it's hit. `open`: the one across the whole board
static void held_note(float x, float z0, float z_end, float z_true, uint32_t col, bool on, bool open)
{
#ifdef __vita__
    enum { MOST = 40, EVERY = 4 };
#else
    enum { MOST = 150, EVERY = 2 };
#endif
    // where it's cut across. What the whammy did is cut at the very moments it was done, so that the cuts go up the road with it: a swelling keeps its shape all the way (cut at set places, it changed shape as it
    // went from one to the next). And only where its thickness changes
    float z[MOST + 16], w[MOST + 16];
    const bool moved = on && G.wham.any && !cfg.no_wobble;
    const float half = open ? 1.55f : HELD_HALF, most = open ? 1.95f : HELD_MOST;
    const float cap = fminf(HELD_HALF * 1.7f, fmaxf(0, z_true - z0) * 0.5f), straight = fmaxf(z0, fminf(z_end, z_true - cap));
    int n = 0;
    z[n] = z0, w[n++] = moved ? held_bar(0) : 0;
    if (moved) {
        const float step = fmaxf(1, (float)G.speed) * HELD_CLIMB / 60;         // (the road a swelling climbs in a sixtieth)
        float was = w[0];
        for (int i = G.wham.at % EVERY; i < WHAM_MANY - EVERY && n < MOST; i += EVERY) {
            const float at = ((float)i + G.wham.us) * step, v = held_bar(i);
            if (at >= straight)
                break;
            if (at > z0 + 0.01f && (fabsf(v - was) > 0.004f || fabsf(held_bar(i + EVERY) - v) > 0.004f))
                n = held_cut(z, w, n, at, v);
            was = v;
        }
    }
    const float last = w[n - 1];
    n = held_cut(z, w, n, straight, last);
    const int round_ = on ? 5 : 3, body_ = n;
    for (int i = 1; i <= round_ && z_end > straight + 1e-4f; i++) {
        const float u = (float)i / round_, at = straight + cap * u;
        z[n] = fminf(at, z_end), w[n++] = open ? 1 - 0.06f * u * u : sqrtf(fmaxf(0.0009f, 1 - u * u));
    }
    for (int i = 0; i < n; i++)
        w[i] = i < body_ ? half + (most - half) * w[i] : w[i] * (half + (most - half) * last);
    const float beat = 0.90f + 0.10f * sinf((float)G.t * 14);
    const Sprite * soft = atlas_get(res.game, "glow");
    Tex * const body = held_tex();
    const uint32_t glow_ = with_alpha(col, (open ? 0.45f : 0.78f) * beat), line = on ? tint_mix(col, WHITE, 0.82f) : with_alpha(tint_mix(col, WHITE, 0.55f), 0.60f);
    for (int pass = on ? 0 : 1; pass < 3; pass++) {
        // (its light, added on; the bar; the line down its middle)
        gfx_blend(pass ? BLEND_ALPHA : BLEND_ADD);
        gfx_tex(pass ? body : soft->tex);
        const float um = (soft->v0 + soft->v1) * 0.5f, ua = pass == 0 ? soft->u0 : pass == 1 ? 0.5f / 64 : 32.5f / 64, ub = pass == 0 ? soft->u1 : pass == 1 ? 31.5f / 64 : 63.5f / 64, v = pass ? 0.5f : um;
        const uint32_t c = pass == 0 ? glow_ : pass == 1 ? open ? with_alpha(col, on ? 0.80f : 0.55f) : on ? col | 0xff000000u : tint_mix(col, RGBA(0, 0, 0, 255), 0.14f) | 0xff000000u : line;
        const float y = 0.0110f + 0.0008f * (float)pass;
        for (int i = 0; i + 1 < n; i++) {
            // (the open one's wide already: its light's a little way past it, and the line down it is no wider than a string's)
            const float a = pass == 0 ? open ? w[i] * 1.25f : w[i] * 1.9f + 0.30f : pass == 1 ? w[i] : open ? 0.16f : w[i] * 0.46f;
            const float b = pass == 0 ? open ? w[i + 1] * 1.25f : w[i + 1] * 1.9f + 0.30f : pass == 1 ? w[i + 1] : open ? 0.16f : w[i + 1] * 0.46f;
            const float p[4][3] = {{x - a, y, z[i]}, {x + a, y, z[i]}, {x + b, y, z[i + 1]}, {x - b, y, z[i + 1]}}, uv[4][2] = {{ua, v}, {ub, v}, {ub, v}, {ua, v}};
            const uint32_t ca = with_alpha(c, fade(z[i])), cb = with_alpha(c, fade(z[i + 1])), cc[4] = {ca, ca, cb, cb};
            gfx_quad(p, uv, cc);
        }
    }
    gfx_blend(BLEND_ALPHA);
}
