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

// What holds a string behind its button: a low black bell of a thing, half under the button's rim, with a faint light round its edge. (Its first shape here was a spike as tall again, sides drawn in: a row
// of witches' hats)
static void road_clip(float x)
{
    enum { N = 8 };
    static const float cz[N] = {0.095f, 0.132f, 0.162f, 0.192f, 0.216f, 0.234f, 0.246f, 0.252f}, cw[N] = {0.262f, 0.226f, 0.190f, 0.146f, 0.103f, 0.064f, 0.032f, 0.006f};
    const float mid = ROAD_U(0.5f);
    for (int side = -1; side <= 1; side += 2)
        for (int k = 0; k + 1 < N; k++) {
            const float p[4][3] = {{x, 0.010f, cz[k]}, {x + side * cw[k], 0.010f, cz[k]}, {x + side * cw[k + 1], 0.010f, cz[k + 1]}, {x, 0.010f, cz[k + 1]}}, uv[4][2] = {{mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}, {mid, 0.5f}};
            const uint32_t in = RGBA(9, 10, 12, 255), out = RGBA(3, 3, 5, 255), cc[4] = {in, out, out, in};
            gfx_quad(p, uv, cc);
        }
    for (int side = -1; side <= 1; side += 2)
        for (int k = 1; k + 1 < N; k++) {
            // (the light: a soft line along its side, strongest over its shoulder)
            const float h = 0.011f, dx = cw[k + 1] - cw[k], dz = cz[k + 1] - cz[k], l = sqrtf(dx * dx + dz * dz), nx = dz / l * h, nz = -dx / l * h;
            const float p[4][3] = {{x + side * (cw[k] - nx), 0.0105f, cz[k] - nz}, {x + side * (cw[k] + nx), 0.0105f, cz[k] + nz},
                                   {x + side * (cw[k + 1] + nx), 0.0105f, cz[k + 1] + nz}, {x + side * (cw[k + 1] - nx), 0.0105f, cz[k + 1] - nz}};
            const float uv[4][2] = {{ROAD_U(0), 0.5f}, {ROAD_U(1), 0.5f}, {ROAD_U(1), 0.5f}, {ROAD_U(0), 0.5f}};
            const uint32_t a = RGBA(74, 90, 100, 165), cc[4] = {a, a, a, a};
            gfx_quad(p, uv, cc);
        }
}

// the strings, and what holds each behind its button. A struck one shakes on its line and dies away, bright in its colour (string_off)
static void road_strings(void)
{
    const uint32_t holding = fx_holding();
    const float start = 0.245f, end = Z_FAR;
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
