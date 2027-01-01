// What a note does as it's hit, held and let go of, and how the cups and the strings answer. Its fire, light, sparks and glints are a sheet of their own (assets/hwfx, drawn by tools/hwfx.py, nobody
// else's), a burst sixteen pictures long with each two mixed, so it moves as smoothly as the screen does. (It was a sheet of World Tour's: sixteen of 64 x 128, blown up to four times that on a big
// screen, with a flat foot; a ring of light like a doughnut; seven loose dots. "also better highway and note effects btw" - the user. The notes and cups themselves stay the ones they are)

static uint32_t tint_mix(uint32_t a, uint32_t b, float k)
{
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    uint32_t o = 0;
    for (int i = 0; i < 32; i += 8)
        o |= (uint32_t)((float)(a >> i & 255) + ((float)(b >> i & 255) - (float)(a >> i & 255)) * k + 0.5f) << i;
    return o;
}

#define FIRE_S 0.26f                    // how long a burst lasts

// a picture of one of the fire's films (8 x 2 of them in a sprite), standing at (x, y, z)
static void fire_board(const Sprite * s, int i, bool turned, float x, float y, float z, float w, float h, float a)
{
    if (a < 0.004f)
        return;
    const float e = 0.004f;
    float u0 = (i & 7) / 8.0f + e, u1 = u0 + 0.125f - 2 * e, v0 = ((i >> 3) & 1) * 0.5f + e, v1 = v0 + 0.5f - 2 * e;
    if (turned) {
        const float t = u0;
        u0 = u1, u1 = t;
    }
    board(x, y, z, w, h, s, u0, v0, u1, v1, RGBA(255, 255, 255, (int)(255 * fminf(1, a))));
}

// the film at a moment of it: the picture it's on going over into the next
static void fire_film(const char * name, float at, bool round_, bool turned, float x, float y, float z, float w, float h, float a)
{
    const Sprite * s = atlas_get(G.sp_active ? res.fx_sp : res.fx, name);
    const int i = (int)at, j = round_ ? (i + 1) & 15 : i + 1;
    const float f = at - (float)i;
#ifdef __vita__
    fire_board(s, f < 0.5f ? i & 15 : j & 15, turned, x, y, z, w, h, f >= 0.5f && j > 15 ? 0 : a);
#else
    if (i < 16)
        fire_board(s, i & 15, turned, x, y, z, w, h, a * (1 - f));
    if (j < 16)
        fire_board(s, j, turned, x, y, z, w, h, a * f);
#endif
}

// how far a cup's head is out of it (Guitar Hero's buttons: a note hit makes it jump and it sinks back; it stays up through a held one, trembling; with the fret down it stands ready)
static uint32_t fx_holding(void)
{
    uint32_t h = 0;
    for (int k = 0; k < MAX_SUS; k++)
        if (G.sus[k].note >= 0 && G.sus[k].lost_t < 0)
            h |= G.sus[k].frets;
    return h;
}

static float cup_out(int l, uint32_t holding)
{
    const float k = (float)(G.t - G.flame_t[l]), rest = G.held & (1u << l) ? 0.17f : 0;
    if (holding & (1u << l))
        return 0.62f + 0.05f * sinf((float)G.t * 61 + l * 1.7f) + 0.14f * G.whammy * sinf((float)G.t * 25 + l);
    if (k < 0 || k > 0.26f)
        return rest;
    const float up = k < 0.026f ? 0.45f + 0.55f * k / 0.026f : k < 0.05f ? 1 : 1 - (k - 0.05f) / 0.13f;       // (up at once: it's what says the note was hit)
    return fmaxf(rest - (k > 0.18f && k < 0.24f ? 0.05f : 0), up > 0 ? up * up * (3 - 2 * up) : 0);
}

// a spark: a short streak of light the way it's going, its head first
static void spark_streak(const Sprite * s, const float eye[3], const float p[3], const float d[3], float len, float w, uint32_t c)
{
    const float v[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    float sd[3] = {d[1] * v[2] - d[2] * v[1], d[2] * v[0] - d[0] * v[2], d[0] * v[1] - d[1] * v[0]};
    const float l = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
    if (l < 1e-5f)
        return;
    const float h = w * 0.5f / l, dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-6f, a = len * 0.12f / dl, b = len * 0.88f / dl;
    float q[4][3];
    for (int k = 0; k < 3; k++) {
        q[0][k] = p[k] + d[k] * a - sd[k] * h, q[1][k] = p[k] + d[k] * a + sd[k] * h;
        q[2][k] = p[k] - d[k] * b + sd[k] * h, q[3][k] = p[k] - d[k] * b - sd[k] * h;
    }
    const float uv[4][2] = {{s->u0, s->v0}, {s->u1, s->v0}, {s->u1, s->v1}, {s->u0, s->v1}};
    const uint32_t cc[4] = {c, c, c, c};
    gfx_tex(s->tex);
    gfx_quad((const float (*)[3])q, uv, cc);
}

static bool board_old(void)
{
#ifndef __vita__
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_OLDBOARD") != NULL;         // tests: the board's light as it was
    return v;
#else
    return false;
#endif
}

// the light the hits throw on the board, and what the stage's lamps do on its lacquer: under the strings and the notes
static void fx_board_light(void)
{
    const Sprite * pool = atlas_get(res.fx, "pool");
    if (!pool->tex || cfg.fire == 2)
        return;
    gfx_blend(BLEND_ADD);
    if (!cfg.light_fx) {
        // (two lamps' shine, wandering; brighter on the beat. It was a picture under glass with no light on it)
        const double beat = G.t > 0 ? chart_quarters(G.chart, G.t) : 0;
        const float on = 0.62f + 0.38f * expf(-(float)(beat - floor(beat)) * 3.2f), t = (float)G.t;
        for (int i = 0; i < 2; i++) {
            const float * c = i ? G.key_col : G.stage_col, most = fmaxf(0.25f, fmaxf(c[0], fmaxf(c[1], c[2])));
            const float a = (i ? 0.22f : 0.30f) * on * fminf(1, most) * (G.sp_active ? 0.5f : 1), x = (i ? -1.25f : 1.25f) + 0.8f * sinf(t * (i ? 0.31f : 0.23f) + i * 2.4f),
                        z = (i ? 8.2f : 5.4f) + 1.3f * sinf(t * (i ? 0.19f : 0.27f) + i);
            const float x0 = fmaxf(-HALF_W, x - 2.6f), x1 = fminf(HALF_W, x + 2.6f), z0 = z - 3.6f, z1 = z + 4.6f;
            const float u0 = pool->u0 + (pool->u1 - pool->u0) * (x0 - x + 2.6f) / 5.2f, u1 = pool->u0 + (pool->u1 - pool->u0) * (x1 - x + 2.6f) / 5.2f;
            const uint32_t col = RGBA((int)(255 * fminf(1, c[0] / most)), (int)(255 * fminf(1, c[1] / most)), (int)(255 * fminf(1, c[2] / most)), (int)(255 * a));
            const float p[4][3] = {{x0, 0.004f, z0}, {x1, 0.004f, z0}, {x1, 0.004f, z1}, {x0, 0.004f, z1}}, uv[4][2] = {{u0, pool->v0}, {u1, pool->v0}, {u1, pool->v1}, {u0, pool->v1}};
            const uint32_t cc[4] = {with_alpha(col, a * fade(z0)), with_alpha(col, a * fade(z0)), with_alpha(col, a * fade(z1)), with_alpha(col, a * fade(z1))};
            gfx_tex(pool->tex);
            gfx_quad(p, uv, cc);
        }
    }
    const uint32_t holding = fx_holding();
    for (int l = 0; l < G.lanes; l++) {
        const float k = (float)(G.t - G.flame_t[l]);
        const bool on = (holding & (1u << l)) != 0;
        if ((k < 0 || k > 0.5f) && !on)
            continue;
        // (as bright as the fire over it is: at half of this, and gone in a tenth of a second, the board under a burst of flame was as dark as ever)
        const float a = on ? 0.34f + 0.07f * sinf((float)G.t * 33 + l * 2.1f) : board_old() ? 0.50f * expf(-k / 0.085f) : 0.95f * expf(-k / 0.13f), x = lane_x(l);
        const uint32_t c = G.sp_active ? RGBA(110, 195, 255, 255) : lane_colour[lane_art(l)];
        const float x0 = fmaxf(-HALF_W, x - 1.7f), x1 = fminf(HALF_W, x + 1.7f), u0 = pool->u0 + (pool->u1 - pool->u0) * (x0 - x + 1.7f) / 3.4f, u1 = pool->u0 + (pool->u1 - pool->u0) * (x1 - x + 1.7f) / 3.4f;
        const float p[4][3] = {{x0, 0.005f, -1.5f}, {x1, 0.005f, -1.5f}, {x1, 0.005f, 2.7f}, {x0, 0.005f, 2.7f}}, uv[4][2] = {{u0, pool->v0}, {u1, pool->v0}, {u1, pool->v1}, {u0, pool->v1}};
        const uint32_t w = with_alpha(c, a), cc[4] = {w, w, w, w};
        gfx_tex(pool->tex);
        gfx_quad(p, uv, cc);
        if (!on && !board_old() && k < 0.26f) {
            // and a flash that runs up the lane from it
            const float run = k / 0.26f, z = 0.9f + 4.6f * run * (2 - run), b = 0.85f * (1 - run) * (1 - run), w0 = fmaxf(-HALF_W, x - 0.85f), w1 = fminf(HALF_W, x + 0.85f),
                        s0 = pool->u0 + (pool->u1 - pool->u0) * (w0 - x + 0.85f) / 1.7f, s1 = pool->u0 + (pool->u1 - pool->u0) * (w1 - x + 0.85f) / 1.7f;
            const float q[4][3] = {{w0, 0.005f, z - 2.6f}, {w1, 0.005f, z - 2.6f}, {w1, 0.005f, z + 2.6f}, {w0, 0.005f, z + 2.6f}},
                        qv[4][2] = {{s0, pool->v0}, {s1, pool->v0}, {s1, pool->v1}, {s0, pool->v1}};
            const uint32_t e = with_alpha(c, b), ec[4] = {e, e, e, e};
            gfx_quad(q, qv, ec);
        }
    }
    // the notes' own colours on the lacquer under them, more as they come near
    const Part * part = G.part;
    for (int i = G.first; !board_old() && !cfg.light_fx && !G.vocal && i < part->note_count; i++) {
        const Note * n = &part->notes[i];
        const float z = time_z(n->time / 1e6);
        if (z > 7.5f)
            break;
        if (G.state[i] == HIT || z < -1.2f || (n->frets & FRET_OPEN))
            continue;
        const float near_ = 1 - fmaxf(0, z) / 7.5f, a = (G.state[i] == MISSED ? 0.08f : 0.72f) * near_ * (2 - near_) * (z < 0 ? 1 + z / 1.2f : 1);
        for (int l = 0; l < G.lanes; l++) {
            if (!(n->frets & (1u << l)))
                continue;
            const float x = lane_x(l), x0 = fmaxf(-HALF_W, x - 1.05f), x1 = fminf(HALF_W, x + 1.05f), u0 = pool->u0 + (pool->u1 - pool->u0) * (x0 - x + 1.05f) / 2.1f,
                        u1 = pool->u0 + (pool->u1 - pool->u0) * (x1 - x + 1.05f) / 2.1f;
            const float p[4][3] = {{x0, 0.006f, z - 1.05f}, {x1, 0.006f, z - 1.05f}, {x1, 0.006f, z + 1.0f}, {x0, 0.006f, z + 1.0f}},
                        uv[4][2] = {{u0, pool->v0}, {u1, pool->v0}, {u1, pool->v1}, {u0, pool->v1}};
            const uint32_t w = with_alpha(G.sp_active || (n->flags & NOTE_SP) ? RGBA(110, 195, 255, 255) : lane_colour[lane_art(l)], a), cc[4] = {w, w, w, w};
            gfx_tex(pool->tex);
            gfx_quad(p, uv, cc);
        }
    }
    gfx_blend(BLEND_ALPHA);
}

// how far a string's off its line at z, and how lit it is: struck, it rings and dies away; held, it goes on
static float string_off(int l, float z, float end, uint32_t holding, float * lit)
{
    const float k = (float)(G.t - G.flame_t[l]);
    const bool on = (holding & (1u << l)) != 0;
    *lit = on ? 0.8f : k >= 0 && k < 0.5f ? expf(-k / 0.12f) : 0;
    if (cfg.no_wobble || *lit < 0.02f)
        return 0;
    const float n = z / end * 3.14159265f, a = (on ? 0.030f + 0.05f * G.whammy : 0.062f * *lit);
    return a * (0.7f * sinf(n * 3) + 0.4f * sinf(n * 7 + 0.6f)) * sinf((float)G.t * 2 * 3.14159265f * 23 + l);
}

// (over the notes: the fire and what goes out over the board, front false. Then the cups' heads, and over those the glints and the sparks: front true)
static void fx_hits(bool front)
{
    const Sprite * wave = atlas_get(res.fx, "wave"), * glint = atlas_get(res.fx, "glint"), * streak = atlas_get(res.fx, "streak"), * dot = atlas_get(res.game, "glow");
    const uint32_t holding = fx_holding();
    const float big = cfg.fire ? 0.62f : 1;
    int lo = -1, hi = -1, lit = 0;
    for (int l = 0; l < 6 && cfg.fire != 2; l++) {
        const float k = (float)(G.t - G.flame_t[l]);
        const bool on = (holding & (1u << l)) != 0;
        if ((k < 0 || k > 0.40f) && !on)
            continue;
        const uint32_t lc = G.sp_active ? RGBA(140, 215, 255, 255) : lane_colour[l == LANE_OPEN ? 6 : lane_art(l)], hot = tint_mix(lc, WHITE, 0.45f);
        if (l == LANE_OPEN && front)
            continue;
        if (l == LANE_OPEN) {
            // the open note: its own line across flares and is gone, and light runs out of its two ends
            const float q = k / 0.30f;
            if (q >= 1)
                continue;
            board(0, 0, -0.1f, 5.4f, 0.62f, atlas_get(res.game, "cup_glow"), 0, 0, 1, 1, with_alpha(lc, 0.95f * (1 - q)));
            board(0, -0.02f, -0.12f, 5.2f, 0.30f * (1 - q) + 0.05f, dot, 0, 0, 1, 1, with_alpha(WHITE, 0.8f * (1 - q) * (1 - q)));
            for (int e = -1; e <= 1; e += 2)
                board(e * HALF_W, 0, -0.1f, 1.0f + q, 0.9f * (1 - q * 0.4f), dot, 0, 0, 1, 1, with_alpha(hot, 0.8f * (1 - q)));
            continue;
        }
        if (k < 0.06f && !on)
            lo = lo < 0 ? l : lo, hi = l, lit++;
        // (its foot is under the neck, nearer the lens than the cup: off the middle lane it stood outside its cup)
        const float x = lane_x(l), xf_ = x * 0.965f, up = 0.20f * cup_out(l, holding);
        const uint32_t h = (uint32_t)(int64_t)(G.flame_t[l] * 1000) * 2654435761u + (uint32_t)l * 40503u;
        const bool turned = h >> 9 & 1;
        if (front)
            ;
        else if (on && k > HOLD_AGE - 0.02f) {
            // held: it stands and burns, each lane at its own point, taller with the whammy
            const float at = fmodf((float)G.t * 26 + l * 5.3f + 1600, 16);
            fire_film("fire_hold", at, true, l & 1, xf_, 0.10f, -0.16f, 1.30f * big, (0.95f + 0.45f * G.whammy) * big, 0.80f);
        } else if (k >= 0 && k < FIRE_S) {
            const float grow = 0.92f + 0.22f * ((h >> 12 & 255) / 255.0f);
            fire_film(h >> 10 & 1 ? "fire_a" : "fire_b", 1.6f + k / FIRE_S * 14.4f, false, turned, xf_, 0.10f, -0.16f, 1.45f * big * grow, 1.42f * big * grow, 0.90f);
        }
        if (k < 0)
            continue;
        // the hit itself: a white-hot heart and a glint over it, on the picture it's played and gone in five
        if (k < 0.10f && glint->tex && (front || dot)) {
            const float q = k / 0.10f, a = (1 - q) * (1 - q), s = (1.55f + 1.3f * q) * (0.85f + 0.3f * ((h >> 20 & 255) / 255.0f)) * big;
            if (front)
                board(x, 0.20f + up - s * 0.31f, -0.05f, s, s * 0.62f, glint, 0, 0, 1, 1, with_alpha(hot, 0.85f * a));
            else
                lay(x, 0.07f, 0, 1.35f, 1.1f, dot, with_alpha(lc, 0.7f * a));
        }
        // and a thin edge of light going out from it over the neck
        if (!front && !cfg.light_fx && k < 0.20f && wave->tex) {
            const float q = k / 0.20f, r = (0.48f + 0.52f * (1 - (1 - q) * (1 - q))) / 0.86f;
            const uint32_t c = with_alpha(tint_mix(lc, WHITE, 0.25f), 0.72f * (1 - q) * (1 - q));
            const float x0 = fmaxf(-HALF_W, x - r), x1 = fminf(HALF_W, x + r), u0 = wave->u0 + (wave->u1 - wave->u0) * (x0 - x + r) / (2 * r), u1 = wave->u0 + (wave->u1 - wave->u0) * (x1 - x + r) / (2 * r);
            const float p[4][3] = {{x0, 0.03f, r * 0.78f}, {x1, 0.03f, r * 0.78f}, {x1, 0.03f, -r * 0.78f}, {x0, 0.03f, -r * 0.78f}};     // (as far as the board goes)
            const float uv[4][2] = {{u0, wave->v0}, {u1, wave->v0}, {u1, wave->v1}, {u0, wave->v1}};
            const uint32_t cc[4] = {c, c, c, c};
            gfx_tex(wave->tex);
            gfx_quad(p, uv, cc);
        }
    }
    // a chord: they're struck together, and a flash runs between them
    if (!front && lit > 1 && hi > lo && dot) {
        const float a = lane_x(lo), b = lane_x(hi), q = 1 - (float)(G.t - G.flame_t[lo]) / 0.06f;
        board((a + b) / 2, 0.02f, -0.02f, fabsf(b - a) + 1.0f, 0.34f, dot, 0, 0, 1, 1, with_alpha(G.sp_active ? RGBA(170, 225, 255, 255) : RGBA(255, 236, 200, 255), 0.75f * q));
    }
    if (!front)
        return;
    // sparks: hot, thrown out and up, falling back and off the board again
    float eye[3];
    for (int c = 0; c < 3; c++)
        eye[c] = -(G.view[c * 4] * G.view[12] + G.view[c * 4 + 1] * G.view[13] + G.view[c * 4 + 2] * G.view[14]);
    for (int i = 0; i < SPARKS && streak->tex; i++) {
        const typeof(G.spark[0]) * s = &G.spark[i];
        if (s->life <= 0)
            continue;
        const float p[3] = {s->x, s->y, s->z}, d[3] = {s->vx, s->vy, s->vz}, sp = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), lf = fminf(1, s->life), len = fminf(0.80f, 0.14f + sp * 7.5f);
        // (white, then its colour, then a dull red)
        const uint32_t c = lf > 0.55f ? tint_mix(s->col, WHITE, (lf - 0.55f) / 0.45f * 0.85f) : tint_mix(RGBA(255, 70, 20, 255), s->col, lf / 0.55f);
        spark_streak(streak, eye, p, d, len, 0.075f + 0.055f * lf, with_alpha(c, fminf(1, lf * 2.4f)));
    }
}
