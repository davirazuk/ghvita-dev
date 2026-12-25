// What each venue does for Star Power. World Tour's own does one thing in all of them (Do_StarPower_TeslaFX: lightning to the lamps, tesla.inc), but the lab, where the coil is, looked like it was
// made for it and nowhere else did: "per venue star power shi like look at tesla coil" (the user). So each has one of its own, out of what stands there: the coil goes off, arrows on fire over the
// castle, what's in the Bone Church comes out of its ring, a dragon of lanterns round the boat, records off Amoeba's shelves. As everything in the air: from the clock alone, nothing kept
// (included by ambient.c: its quads, its little pictures)

static float K, SINCE;                  // how much of it there is, 0 to 1 (up as Star Power's let go, away after it's done); how long it's been

static float pulse_of(float every, float sharp)      // 1 on every so many beats, dying off
{
    const float u = (float)fmod(beats / every, 1);
    return expf(-sharp * u);
}

// a ribbon from one place to another, facing the lens; its width and its colour at either end
static void ribbon(const float a[3], const float b[3], float wa, float wb, const Sprite * s, uint32_t ca, uint32_t cb)
{
    float d[3], side[3], q[4][3];
    for (int i = 0; i < 3; i++)
        d[i] = b[i] - a[i];
    const float m[3] = {L.eye[0] - (a[0] + b[0]) / 2, L.eye[1] - (a[1] + b[1]) / 2, L.eye[2] - (a[2] + b[2]) / 2};
    side[0] = d[1] * m[2] - d[2] * m[1], side[1] = d[2] * m[0] - d[0] * m[2], side[2] = d[0] * m[1] - d[1] * m[0];
    const float l = sqrtf(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]);
    if (l < 1e-5f)
        return;
    for (int i = 0; i < 3; i++) {
        const float u = side[i] / l;
        q[0][i] = a[i] + u * wa, q[1][i] = b[i] + u * wb, q[2][i] = b[i] - u * wb, q[3][i] = a[i] - u * wa;
    }
    const uint32_t cc[4] = {ca, cb, cb, ca};
    quad((const float (*)[3])q, s, cc);
}

static Sprite streak(void)              // (across it soft at both edges, along it the same: the dot's own middle column)
{
    const Sprite * d = F->dot;
    return (Sprite){d->tex, (d->u0 + d->u1) / 2, d->v0, (d->u0 + d->u1) / 2, d->v1, 1, 1};
}

// a tongue of fire standing on a place: high and wide, one colour at its foot and another at its tip. Puffs of it going up, each turning over and thinning as it goes
static void tongue(const float p[3], float high, float wide, uint32_t seed, const float foot[3], const float tip[3], float a)
{
    const int n = F->small ? 5 : 11;
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix(seed * 131u + (uint32_t)i * 7u);
        const float run = T * (1.7f + 0.5f * rnd(h, 1)) + (float)i / n, u = run - floorf(run);
        const uint32_t g = mix(h + (uint32_t)(int)floorf(run) * 23u);
        const float lick = wide * ((rnd(g, 1) - 0.5f) * 0.9f + 0.45f * sinf(T * 6 + u * 4 + rnd(h, 2) * TAU) * u);
        const float w = wide * (0.75f + 0.75f * sqrtf(u)) * (1 - 0.55f * u * u) * (0.8f + 0.4f * rnd(g, 3));
        const float c[3] = {foot[0] + (tip[0] - foot[0]) * u, foot[1] + (tip[1] - foot[1]) * u, foot[2] + (tip[2] - foot[2]) * u};
        const float q[3] = {p[0] + L.r[0] * lick, p[1] + high * u * (0.75f + 0.35f * rnd(g, 4)) + w * 0.55f, p[2] + L.r[2] * lick};
        face(q, w, w * (1.15f + 0.35f * u), (rnd(g, 5) - 0.5f) * 2 + u * (rnd(g, 6) - 0.5f) * 4, F->fire ? &F->fire[g & 3] : F->dot, ink(c, a * unit(u * 9) * (1 - u) * unit((away(p) - 2.2f) / 5)));       // (right by the lens it's a white wall)
    }
}

static void front(float x, float out, float p[3])    // a place along the stage's front, x -1 to 1 across it
{
    const StagePlace * g = F->at;
    p[0] = g->mid[0] + x * (g->half + 1.4f), p[1] = g->mark[1][1] + 0.02f, p[2] = g->edge - 0.25f + out;
}

// fires along the front, up on the beat by turns
static void fire_line(int n, float low, float high, float wide, const float foot[3], const float tip[3])
{
    n = F->small ? (n + 1) / 2 : n;
    for (int i = 0; i < n; i++) {
        float p[3];
        front(n > 1 ? (float)i / (n - 1) * 2 - 1 : 0, 0, p);
        const int b = (int)floor(beats);
        const float up = ((b + i) & 1) ? 0.25f : pulse_of(1, 2.4f);
        tongue(p, (low + (high - low) * up) * K, wide * (0.8f + 0.35f * up), (uint32_t)i * 17u + 3u, foot, tip, 0.52f * K);
    }
    send(F->fire ? F->fire : F->dot, true);
}

// sparks thrown up from a place and falling, each a short streak along the way it goes
static void fountain(const float (*from)[3], int jets, int each, float speed, float spread, float life, const float hot[3], const float cold[3], float size)
{
    const Sprite s = streak();
    each = some(each);
    for (int k = 0; k < jets; k++)
        for (int i = 0; i < each; i++) {
            const uint32_t h = mix((uint32_t)(k * 211 + i) * 3301u + 71u);
            const float run = T / life + rnd(h, 1), u = run - floorf(run), t = u * life;
            const uint32_t g = mix(h + (uint32_t)(int)floorf(run) * 97u);
            const float an = rnd(g, 2) * TAU, out = spread * sqrtf(rnd(g, 3)), up = speed * (0.7f + 0.3f * rnd(g, 4)), v[3] = {cosf(an) * out, up - 9.8f * t, sinf(an) * out};
            const float p[3] = {from[k][0] + v[0] * t, from[k][1] + up * t - 4.9f * t * t, from[k][2] + v[2] * t};
            if (p[1] < from[k][1] - 0.3f)
                continue;
            const float q[3] = {p[0] - v[0] * 0.07f, p[1] - v[1] * 0.07f, p[2] - v[2] * 0.07f}, c[3] = {hot[0] + (cold[0] - hot[0]) * u, hot[1] + (cold[1] - hot[1]) * u, hot[2] + (cold[2] - hot[2]) * u};
            const float a = K * (1 - u * u) * nearby(p);
            ribbon(p, q, size * 0.6f, size * 0.15f, &s, ink(c, a), ink(c, 0));
            face(p, size, size, 0, F->dot, ink3(0.5f + 0.5f * c[0], 0.5f + 0.5f * c[1], 0.4f + 0.6f * c[2], a));
        }
    send(&s, true);
}

// lightning between two places: a line bent at a few places and again, finer, between them; struck again every little while
static void arc(const float a[3], const float b[3], uint32_t seed, float wide, float jag, const float c[3], float k)
{
    const int bits = F->small ? 8 : 18;
    const Sprite s = streak();
    const float every = 0.09f + 0.07f * rnd(seed, 1), run = T / every + rnd(seed, 2), u = run - floorf(run);
    const uint32_t h = mix(seed * 31u + (uint32_t)(int)floorf(run));
    if (rnd(h, 1) < 0.22f)
        return;
    const float on = k * (0.55f + 0.45f * rnd(h, 2)) * (1 - 0.65f * u);
    float was[3], far_[3];
    memcpy(was, a, sizeof(was)), memcpy(far_, a, sizeof(far_));
    const float len = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
    for (int i = 1; i <= bits; i++) {
        const float w = (float)i / bits, off = i < bits ? jag * len * sinf(w * TAU / 2) : 0, at = w * 5, g = at - floorf(at), e = g * g * (3 - 2 * g);
        float p[3];
        for (int d = 0; d < 3; d++) {
            const float big = rnd(h, 7 + (int)at * 3 + d) * (1 - e) + rnd(h, 10 + (int)at * 3 + d) * e - 0.5f, fine = rnd(h, 60 + i * 3 + d) - 0.5f;
            p[d] = a[d] + (b[d] - a[d]) * w + off * (0.85f * big + 0.26f * fine);
        }
        const float thin = 1 - 0.45f * w;
        ribbon(was, p, wide * thin, wide * thin, &s, ink3(0.80f + 0.2f * c[0], 0.85f + 0.15f * c[1], 1, on), ink3(0.80f + 0.2f * c[0], 0.85f + 0.15f * c[1], 1, on));
        if (i % 3 == 0 || i == bits) {
            ribbon(far_, p, wide * 6 * thin, wide * 6 * thin, &s, ink(c, 0.24f * on), ink(c, 0.24f * on));
            memcpy(far_, p, sizeof(far_));
        }
        memcpy(was, p, sizeof(was));
    }
}

static void hue(float h, float o[3])
{
    for (int c = 0; c < 3; c++)
        o[c] = unit(0.5f + 0.75f * cosf(TAU * (h - c / 3.0f)));
}

// ---- the ballpark: rings of colour out of the middle of the flowers, over the band and away, one on every beat
static void show_rings(void)
{
    const StagePlace * g = F->at;
    const Sprite s = streak();
    const int rings = F->small ? 3 : 6, n = F->small ? 16 : 34;
    const float mid[3] = {g->mid[0], g->mark[0][1] + 2.4f, g->mark[0][2] - 1.6f};
    for (int k = 0; k < rings; k++) {
        const float run = (float)fmod(beats / rings + (float)k / rings, 1), r = 1.2f + 17 * run, a = K * 0.55f * unit(run * 8) * (1 - run) * (1 - run);
        const int born = (int)floor(beats / rings + (float)k / rings) * rings - k;
        float was[3] = {0}, c[3];
        hue(born * 0.13f, c);
        for (int i = 0; i <= n; i++) {
            const float an = (float)i / n * TAU, wob = 1 + 0.05f * sinf(an * 6 + T * 3), p[3] = {mid[0] + r * wob * cosf(an), mid[1] + r * wob * 0.8f * sinf(an), mid[2] + run * 9};
            if (i)
                ribbon(was, p, 0.10f + 0.34f * run, 0.10f + 0.34f * run, &s, ink(c, a), ink(c, a));
            memcpy(was, p, sizeof(was));
        }
    }
    send(&s, true);
}

// ---- the swamp: every firefly there is, in and round the band, and the swamp's own light burning along the boards
static void show_fireflies(void)
{
    const StagePlace * g = F->at;
    static const float foot[3] = {0.12f, 0.62f, 0.36f}, tip[3] = {0.02f, 0.24f, 0.42f};
    fire_line(9, 0.6f, 1.6f, 0.20f, foot, tip);
    const int n = some(150);
    const float in = unit(SINCE / 2.2f);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 4241u + 7u);
        const float turn = T * (0.5f + 0.5f * rnd(h, 1)) + rnd(h, 2) * TAU, r = (g->half + 1.6f) * (0.35f + 0.75f * rnd(h, 3)), high = 0.3f + 3.6f * rnd(h, 4);
        const float home[3] = {g->mid[0] + (rnd(h, 5) * 2 - 1) * 11, g->mark[1][1] + 0.5f + 4 * rnd(h, 6), g->edge + 12 * rnd(h, 7)};
        const float ring[3] = {g->mid[0] + r * cosf(turn), g->mark[1][1] + high + 0.3f * sinf(T * 1.3f + i), g->mid[2] + 0.62f * r * sinf(turn)}, e = in * in * (3 - 2 * in) * K;
        const float p[3] = {home[0] + (ring[0] - home[0]) * e, home[1] + (ring[1] - home[1]) * e, home[2] + (ring[2] - home[2]) * e};
        const float lit = 0.35f + 0.65f * unit(0.5f + 0.8f * sinf(T * (3 + 2.5f * rnd(h, 8)) + rnd(h, 9) * TAU)), a = K * lit * nearby(p);
        face(p, 0.13f, 0.13f, 0, F->dot, ink3(0.55f, 1, 0.22f, 0.34f * a));
        face(p, 0.030f, 0.030f, 0, F->dot, ink3(0.95f, 1, 0.70f, a));
    }
    send(F->dot, true);
}

// ---- the castle: a volley of arrows on fire off the walls behind the stage, over the band and the crowd, on every bar; and the bonfire roaring up
static void show_arrows(void)
{
    const StagePlace * g = F->at;
    const Sprite s = streak();
    static const float hot[3] = {1, 0.82f, 0.42f}, dull[3] = {1, 0.24f, 0.05f};
    const int each = F->small ? 7 : 17, volleys = 2;
    for (int v = 0; v < volleys; v++) {
        const double at = beats / 4 - v * 0.5;
        const int bar = (int)floor(at);
        const float secs = (float)(at - bar) * 4 * 60 / 120.0f;
        for (int i = 0; i < each; i++) {
            const uint32_t h = mix((uint32_t)bar * 977u + (uint32_t)(v * 61 + i) * 131u);
            const float fly = 2.1f + 0.4f * rnd(h, 1), t = secs - 0.55f * rnd(h, 2), u = t / fly;
            if (u <= 0 || u >= 1)
                continue;
            const float side = v ? 1 : -1, a0[3] = {g->mid[0] + side * (7 + 9 * rnd(h, 3)), g->mark[1][1] + 9 + 3 * rnd(h, 4), g->mark[0][2] - 9}, b0[3] = {g->mid[0] - side * 3 + (rnd(h, 5) * 2 - 1) * 13, g->low + 0.5f, g->edge + 17 + 13 * rnd(h, 6)};
            const float high = 5 + 2.5f * rnd(h, 7);
            float p[2][3];
            for (int e = 0; e < 2; e++) {
                const float w = u - e * 0.035f;
                for (int c = 0; c < 3; c++)
                    p[e][c] = a0[c] + (b0[c] - a0[c]) * w;
                p[e][1] += 4 * high * w * (1 - w);
            }
            const float a = K * unit(u * 9) * unit((1 - u) * 7) * nearby(p[0]);
            ribbon(p[0], p[1], 0.10f, 0.03f, &s, ink(hot, a), ink(dull, 0));
            face(p[0], 0.34f, 0.34f, 0, F->dot, ink(dull, 0.34f * a));
            face(p[0], 0.075f, 0.075f, 0, F->dot, ink3(1, 0.95f, 0.75f, a));
        }
    }
    // (both are the dot's: the ribbon is its middle column)
    send(F->dot, true);
    static const float pyre[3] = {2.65f, -1.0f, 20.0f}, core[3] = {1, 0.48f, 0.12f}, smoke[3] = {0.55f, 0.08f, 0.01f};
    const float roar = 0.55f + 0.6f * pulse_of(2, 1.5f);
    tongue(pyre, 13 * roar, 2.6f, 77u, core, smoke, 0.34f * K);
    tongue(pyre, 9 * roar, 1.9f, 78u, core, smoke, 0.30f * K);
    send(F->fire ? F->fire : F->dot, true);
    fire_line(6, 0.35f, 1.5f, 0.22f, core, smoke);
}

// ---- the Bone Church: they come out of the ring at its back, over everybody's heads and round the band, and up into its roof
static void soul_at(uint32_t h, float s, float o[3])
{
    const StagePlace * g = F->at;
    const float lane = rnd(h, 1) * 2 - 1, turn = s * (5.5f + 3 * rnd(h, 2)) * (rnd(h, 3) < 0.5f ? 1 : -1) + rnd(h, 4) * TAU;
    const float in = unit((s - 0.35f) / 0.35f), e = in * in * (3 - 2 * in), r = (1 - e) * 0.9f + e * (g->half + 1.4f) * (1.05f - 0.35f * s);
    const float from[3] = {g->mid[0] + lane * 1.8f, g->mark[1][1] + 3.6f + lane, g->edge + 24}, to[3] = {g->mid[0], g->mark[1][1] + 1.4f + 6.5f * unit((s - 0.55f) / 0.45f), g->mid[2]};
    const float w = unit(s / 0.55f);
    o[0] = from[0] + (to[0] - from[0]) * w + (r * cosf(turn) + 2.2f * lane * sinf(w * TAU / 2)), o[1] = from[1] + (to[1] - from[1]) * w + 1.5f * sinf(w * TAU / 2) + 0.35f * sinf(s * 23 + lane * 5);
    o[2] = from[2] + (to[2] - from[2]) * w + 0.7f * r * sinf(turn);
}

static void show_souls(void)
{
    const Sprite s = streak();
    const int n = F->small ? 5 : 15, tail = F->small ? 6 : 12;
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 5231u + 3u);
        const float life = 5.2f + 1.6f * rnd(h, 5), run = SINCE / life - 0.85f * (float)i / n;
        if (run < 0)
            continue;
        const float at = run - floorf(run), k = K * unit(at * 7) * unit((1 - at) * 6);
        const uint32_t me = mix(h + (uint32_t)(int)run * 41u);
        const float c[3] = {0.45f + 0.25f * rnd(me, 6), 1, 0.78f + 0.2f * rnd(me, 7)};
        float was[3], p[3];
        soul_at(me, at, was);
        const float near_ = nearby(was);
        face(was, 0.50f, 0.50f, 0, F->dot, ink(c, 0.24f * k * near_));
        face(was, 0.15f, 0.19f, 0, F->dot, ink3(0.9f, 1, 0.95f, 0.8f * k * near_));
        for (int j = 1; j <= tail; j++) {
            const float back = at - j * 0.010f;
            if (back <= 0)
                break;
            soul_at(me, back, p);
            const float w0 = 0.15f * (1 - (float)(j - 1) / tail), w1 = 0.15f * (1 - (float)j / tail), a0 = 0.62f * (1 - (float)(j - 1) / tail), a1 = 0.62f * (1 - (float)j / tail);
            ribbon(was, p, w0, w1, &s, ink(c, a0 * k * near_), ink(c, a1 * k * near_));
            memcpy(was, p, sizeof(was));
        }
    }
    send(F->dot, true);
    static const float foot[3] = {0.30f, 0.80f, 0.50f}, tip[3] = {0.06f, 0.40f, 0.45f};
    fire_line(7, 0.5f, 1.4f, 0.15f, foot, tip);
}

// ---- the state fair: the big wheel's spokes in colours, going round, and popcorn off both ends of the stage
static void show_fair(void)
{
    const Sprite s = streak();
    static const float hub[3] = {-15.05f, 7.60f, -2.50f};
    const int spokes = F->small ? 10 : 20;
    for (int i = 0; i < spokes; i++) {
        const float an = (float)i / spokes * TAU + T * 0.9f, tip_[3] = {hub[0] + 6.4f * cosf(an), hub[1] + 6.4f * sinf(an), hub[2]};
        float c[3];
        hue((float)i / spokes * 2 + (float)beats * 0.25f, c);
        ribbon(hub, tip_, 0.05f, 0.42f, &s, ink(c, 0.9f * K), ink(c, 0.25f * K));
    }
    send(&s, true);
    float from[2][3];
    front(-1.05f, -0.3f, from[0]), front(1.05f, -0.3f, from[1]);
    const int n = some(120);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 7411u + 5u);
        const float life = 1.9f, run = T / life + rnd(h, 1), u = run - floorf(run), t = u * life;
        const uint32_t g = mix(h + (uint32_t)(int)floorf(run) * 13u);
        const float an = rnd(g, 1) * TAU, out = 1.9f * sqrtf(rnd(g, 2)), up = 6.0f + 2.4f * rnd(g, 3), * b = from[i & 1];
        const float p[3] = {b[0] + cosf(an) * out * t, b[1] + up * t - 4.6f * t * t, b[2] + sinf(an) * out * t}, r = 0.050f + 0.030f * rnd(g, 4);
        const float lit = 0.62f + 0.38f * F->air[1];
        if (p[1] > b[1] - 0.2f)
            face(p, r, r * (0.7f + 0.3f * rnd(g, 5)), T * 5 + i, F->dot, ink3(lit, 0.93f * lit, 0.70f * lit, 0.95f * K * nearby(p)));
    }
    send(F->dot, false);
}

// ---- the frat house: sticks that glow, thrown from the floor, turning over and over
static void show_sticks(void)
{
    const StagePlace * g = F->at;
    const Sprite s = streak();
    static const float tone[5][3] = {{0.30f, 1, 0.25f}, {1, 0.25f, 0.75f}, {0.25f, 0.65f, 1}, {1, 0.62f, 0.12f}, {0.95f, 1, 0.30f}};
    const int n = some(96);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 2857u + 11u);
        const float life = 1.7f + 0.7f * rnd(h, 1), run = T / life + rnd(h, 2), u = run - floorf(run), t = u * life;
        const uint32_t q = mix(h + (uint32_t)(int)floorf(run) * 29u);
        const float vy = 5.4f + 2.6f * rnd(q, 1), from[3] = {g->mid[0] + (rnd(q, 2) * 2 - 1) * (g->half + 4), g->low + 1.6f, g->edge + 1 + 7 * rnd(q, 3)};
        const float p[3] = {from[0] + (rnd(q, 4) - 0.5f) * 3.4f * t, from[1] + vy * t - 4.9f * t * t, from[2] - (0.6f + 2.4f * rnd(q, 5)) * t};
        if (p[1] < g->low + 1.2f)
            continue;
        const float an = t * (7 + 7 * rnd(q, 6)) + rnd(q, 7) * TAU, tilt = rnd(q, 8) * TAU, half = 0.10f, d[3] = {cosf(an) * cosf(tilt) * half, sinf(an) * half, cosf(an) * sinf(tilt) * half};
        const float a[3] = {p[0] - d[0], p[1] - d[1], p[2] - d[2]}, b[3] = {p[0] + d[0], p[1] + d[1], p[2] + d[2]}, k = K * unit(u * 10) * nearby(p), * c = tone[q % 5];
        ribbon(a, b, 0.046f, 0.046f, &s, ink(c, 0.60f * k), ink(c, 0.60f * k));
        ribbon(a, b, 0.014f, 0.014f, &s, ink3(0.6f + 0.4f * c[0], 0.6f + 0.4f * c[1], 0.6f + 0.4f * c[2], k), ink3(0.6f + 0.4f * c[0], 0.6f + 0.4f * c[1], 0.6f + 0.4f * c[2], k));
        face(p, 0.24f, 0.24f, 0, F->dot, ink(c, 0.20f * k));
    }
    send(F->dot, true);
    float from[2][3];
    front(-1.0f, -0.4f, from[0]), front(1.0f, -0.4f, from[1]);
    static const float hot[3] = {1, 1, 1}, cold[3] = {0.6f, 0.75f, 1};
    fountain((const float (*)[3])from, 2, 40, 6.6f, 1.3f, 1.1f, hot, cold, 0.028f);
}

// ---- the Wilted Orchid: its petals off the floor and round the band, and its candles' fire in its own colour
static void show_petals(void)
{
    const StagePlace * g = F->at;
    static const float foot[3] = {0.66f, 0.16f, 0.58f}, tip[3] = {0.26f, 0.04f, 0.55f};
    fire_line(8, 0.6f, 1.6f, 0.19f, foot, tip);
    const int n = some(150);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 6733u + 23u);
        const float life = 5 + 3 * rnd(h, 1), run = T / life + rnd(h, 2), u = run - floorf(run);
        const float r = (g->half + 2.2f) * (0.45f + 0.65f * rnd(h, 3)) * (0.75f + 0.4f * u), turn = T * (1.5f - 0.5f * rnd(h, 4)) + rnd(h, 5) * TAU;
        const float p[3] = {g->mid[0] + r * cosf(turn), g->mark[1][1] + 0.1f + 5.4f * u + 0.25f * sinf(T * 2 + i), g->mid[2] + 0.7f * r * sinf(turn)};
        const float roll = T * (2.2f + 2 * rnd(h, 6)) + rnd(h, 7) * TAU, open = 0.25f + 0.75f * fabsf(sinf(roll)), sz = 0.062f + 0.040f * rnd(h, 8), lit = 0.55f + 0.45f * open;
        const float c[3] = {lit, 0.16f * lit + 0.12f * open, (0.38f + 0.25f * rnd(h, 9)) * lit};
        face(p, sz, sz * open * 0.8f, roll * 0.7f, F->dot, ink(c, 0.95f * K * unit(u * 8) * unit((1 - u) * 5) * nearby(p)));
    }
    send(F->dot, false);
}

// ---- the harbour: a dragon of lanterns round the boat and out over the water, and firecrackers off its posts
static void dragon_at(float s, float o[3])
{
    const StagePlace * g = F->at;
    o[0] = g->mid[0] + 11.5f * sinf(s), o[1] = g->mark[1][1] + 3.9f + 1.5f * sinf(s * 2 + 0.6f) + 0.40f * sinf(s * 9), o[2] = g->edge + 4.2f + 5.6f * cosf(s) + 0.5f * cosf(s * 8);
}

static void show_dragon(void)
{
    const int n = F->small ? 20 : 46;
    const float head = SINCE * 0.62f - 1.9f, step = F->small ? 0.050f : 0.024f;
    const Sprite s = streak();
    float p[3], q[3];
    for (int i = n - 1; i >= 0; i--) {                  // (its tail first)
        const float u = (float)i / n, w = 0.54f * (1 - 0.72f * u * u) * (i ? 1 : 1.15f), near_ = nearby((dragon_at(head - i * step, p), p)), k = K * near_ * unit(SINCE * 1.5f - u);
        dragon_at(head - i * step - step, q);
        const float flick = 0.86f + 0.14f * sinf(T * 11 + i * 1.9f), * c = lantern_tone[i % 4 == 0 ? 2 : i % 4 == 2 ? 1 : 0];
        ribbon(p, q, w * 1.9f, w * 1.9f, &s, ink(c, 0.22f * k), ink(c, 0.22f * k));
        face(p, w, w * 0.92f, 0, F->dot, ink3(c[0], c[1] * 0.9f, c[2] * 0.8f, 0.85f * flick * k));
        if (i % 3 == 0) {                               // (its back's fins)
            const float up[3] = {p[0], p[1] + w * 1.7f, p[2]};
            ribbon(p, up, w * 0.5f, 0.02f, &s, ink3(1, 0.85f, 0.35f, 0.65f * k), ink3(1, 0.45f, 0.1f, 0));
        }
    }
    dragon_at(head, p), dragon_at(head + 0.02f, q);
    float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
    const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-5f, k = K * nearby(p) * unit(SINCE * 1.5f), side[3] = {-d[2] / l, 0, d[0] / l};
    for (int c = 0; c < 3; c++)
        d[c] /= l;
    for (int e = -1; e <= 1; e += 2) {
        const float eye[3] = {p[0] + d[0] * 0.40f + side[0] * 0.24f * e, p[1] + 0.26f, p[2] + d[2] * 0.40f + side[2] * 0.24f * e};
        face(eye, 0.20f, 0.20f, 0, F->dot, ink3(0.6f, 1, 0.95f, 0.8f * k)), face(eye, 0.07f, 0.07f, 0, F->dot, ink3(1, 1, 1, k));
        const float horn[3] = {p[0] - d[0] * 0.55f + side[0] * 0.38f * e, p[1] + 1.05f, p[2] - d[2] * 0.55f + side[2] * 0.38f * e};
        ribbon(eye, horn, 0.10f, 0.02f, &s, ink3(1, 0.9f, 0.5f, 0.8f * k), ink3(1, 0.7f, 0.2f, 0.3f * k));
        const float beard[3] = {p[0] - d[0] * 0.2f + side[0] * 0.75f * e, p[1] - 0.6f + 0.2f * sinf(T * 5 + e), p[2] - d[2] * 0.2f + side[2] * 0.75f * e}, lip[3] = {p[0] + d[0] * 0.5f, p[1] - 0.15f, p[2] + d[2] * 0.5f};
        ribbon(lip, beard, 0.05f, 0.01f, &s, ink3(1, 0.9f, 0.5f, 0.8f * k), ink3(1, 0.7f, 0.2f, 0.1f * k));
    }
    for (int i = 0; i < 6; i++) {                       // (its breath, on the beat)
        const float u = (i + 1) / 6.0f, on = pulse_of(2, 1.8f), b[3] = {p[0] + d[0] * (0.6f + 2.4f * u), p[1] - 0.1f + d[1] * 2 * u, p[2] + d[2] * (0.6f + 2.4f * u)};
        face(b, 0.18f + 0.45f * u, 0.18f + 0.45f * u, 0, F->dot, ink3(1, 0.75f - 0.45f * u, 0.25f * (1 - u), 0.55f * on * (1 - u * 0.8f) * k));
    }
    // firecrackers: a string of them down either side, going off from the bottom up
    const StagePlace * g = F->at;
    for (int e = -1; e <= 1; e += 2)
        for (int i = 0, m = F->small ? 5 : 12; i < m; i++) {
            const uint32_t h = mix((uint32_t)(int)floorf(T * 16) * 401u + (uint32_t)(i + (e > 0) * 50) * 71u);
            const float up = 0.4f + 3.6f * fmodf(T * 0.45f + rnd(h, 1) * 0.35f, 1), at[3] = {g->mid[0] + e * (g->half + 1.9f) + (rnd(h, 2) - 0.5f) * 0.5f, g->mark[1][1] + up, g->edge - 0.8f + (rnd(h, 3) - 0.5f) * 0.5f};
            const float r = 0.05f + 0.16f * rnd(h, 4) * rnd(h, 5);
            face(at, r, r, rnd(h, 6) * TAU, F->dot, ink3(1, 0.85f, 0.55f, 0.95f * K * nearby(at)));
        }
    send(F->dot, true);
}

// ---- the lab: the coil itself, over everybody, to its chains and its walls and to the stage
static void show_coil(void)
{
    const StagePlace * g = F->at;
    static const float blue[3] = {0.35f, 0.85f, 1};
    const float ball[3] = {g->mid[0], g->mark[1][1] + 7.2f, g->edge + 8.5f}, in = unit(SINCE * 2.5f);
    const int n = F->small ? 4 : 9;
    for (int i = 0; i < n; i++) {
        const float an = (float)i / n * TAU + 0.6f * sinf(T * 0.7f + i), r = 9 + 3 * sinf(i * 2.7f), end[3] = {ball[0] + r * cosf(an), ball[1] - 2.5f + 4 * sinf(i * 1.9f + T * 0.5f), ball[2] + 0.8f * r * sinf(an)};
        arc(ball, end, (uint32_t)i * 7u + 1u, 0.044f, 0.42f, blue, K * in);
        face(end, 0.45f, 0.45f, 0, F->dot, ink(blue, 0.30f * K * (0.5f + 0.5f * sinf(T * 31 + i * 2))));
    }
    // on the beat: one down to whoever's there
    for (int r = 0; r < 4 && !F->small; r++) {
        const int b = (int)floor(beats);
        if ((b & 3) != r)
            continue;
        const float down[3] = {g->mark[r][0], g->mark[r][1] + (r ? 1.9f : 1.6f), g->mark[r][2]};
        arc(ball, down, (uint32_t)(b * 13 + r), 0.042f, 0.26f, blue, K * pulse_of(1, 3.2f));
    }
    const float sign[3] = {g->mid[0] + 0.3f, g->mark[1][1] + 6.6f, g->edge - 0.5f};
    for (int e = -1; e <= 1; e += 2)
        for (int i = 0, m = F->small ? 1 : 3; i < m; i++) {
            const float end[3] = {g->mid[0] + e * (g->half + 2.6f + 0.9f * i), g->mark[1][1] + 0.6f + 1.5f * i, g->mark[1][2] - 0.5f - 0.6f * i};
            arc(sign, end, (uint32_t)(i * 5 + (e > 0) * 40 + 200), 0.044f, 0.34f, blue, K * in);
            face(end, 0.5f, 0.5f, 0, F->dot, ink(blue, 0.32f * K * (0.5f + 0.5f * sinf(T * 27 + i * 2 + e))));
        }
    face(sign, 1.1f, 1.1f, 0, F->dot, ink(blue, 0.40f * K * in));
    const float swell = 0.75f + 0.25f * sinf(T * 23) * sinf(T * 7.3f);
    face(ball, 3.0f * swell, 3.0f * swell, 0, F->dot, ink(blue, 0.26f * K * in));
    face(ball, 1.0f, 1.0f, 0, F->dot, ink3(0.8f, 1, 1, 0.55f * K * in * swell));
    send(F->dot, true);
}

// ---- Amoeba: records off the shelves, spinning round over everybody
static void show_records(void)
{
    const StagePlace * g = F->at;
    static const float tone[5][3] = {{1, 0.30f, 0.25f}, {1, 0.80f, 0.20f}, {0.30f, 0.80f, 1}, {0.45f, 1, 0.40f}, {1, 0.45f, 0.90f}};
    static struct { float p[3], turn, tilt, far_; int i; } at[26];
    const int n = F->small ? 9 : 26;
    const Sprite s = streak();
    const float in = unit(SINCE / 1.4f), e = in * in * (3 - 2 * in);
    for (int i = 0; i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 1973u + 7u);
        const float way = i & 1 ? 1 : -1, turn = way * T * (0.75f + 0.35f * rnd(h, 1)) + rnd(h, 2) * TAU, r = (3.2f + 6.5f * rnd(h, 3)) * (0.4f + 0.6f * e);
        const float p[3] = {g->mid[0] + r * cosf(turn), g->mark[1][1] + 2.2f + 2.4f * rnd(h, 4) + 0.3f * sinf(T * 1.4f + i), g->edge + 1.5f + 0.75f * r * sinf(turn)};
        memcpy(at[i].p, p, sizeof(p)), at[i].turn = turn, at[i].tilt = 0.35f + 0.5f * rnd(h, 5), at[i].far_ = away(p), at[i].i = i;
        // the way it's come, in its label's colour
        const float * c = tone[i % 5], a = K * nearby(p);
        float was[3];
        memcpy(was, p, sizeof(was));
        for (int j = 1; j <= (F->small ? 3 : 7); j++) {
            const float b = turn - way * j * 0.075f, q[3] = {g->mid[0] + r * cosf(b), p[1], g->edge + 1.5f + 0.75f * r * sinf(b)};
            ribbon(was, q, 0.10f * (1 - (j - 1) / 7.0f), 0.10f * (1 - j / 7.0f), &s, ink(c, 0.40f * (1 - (j - 1) / 7.0f) * a), ink(c, 0.40f * (1 - j / 7.0f) * a));
            memcpy(was, q, sizeof(was));
        }
    }
    send(&s, true);
    for (int i = 1; i < n; i++)                         // (the furthest first)
        for (int j = i; j > 0 && at[j - 1].far_ < at[j].far_; j--) {
            const __typeof__(at[0]) t = at[j];
            at[j] = at[j - 1], at[j - 1] = t;
        }
    for (int i = 0; i < n; i++) {
        const float r = 0.24f, sp = T * 9 + at[i].i, ct = cosf(at[i].tilt), st = sinf(at[i].tilt), cs = cosf(sp), sn = sinf(sp);
        // (a disc lying over to one side, turning in its own plane)
        const float ax[3] = {1, 0, 0}, ay[3] = {0, st, ct}, a[3] = {(ax[0] * cs + ay[0] * sn) * r, (ax[1] * cs + ay[1] * sn) * r, (ax[2] * cs + ay[2] * sn) * r},
                    b[3] = {(ay[0] * cs - ax[0] * sn) * r, (ay[1] * cs - ax[1] * sn) * r, (ay[2] * cs - ax[2] * sn) * r};
        const float * c = tone[at[i].i % 5];
        put(at[i].p, a, b, &cell[VINYL], ink3(0.55f + 0.45f * c[0], 0.55f + 0.45f * c[1], 0.55f + 0.45f * c[2], K * nearby(at[i].p)));
    }
    send(&cell[VINYL], false);
}

// ---- the airbase: searchlights, tracers up into the clouds, and three planes low over the stage with their colours out
static void show_airbase(float loud)
{
    const StagePlace * g = F->at;
    const float foot[4][3] = {{g->mid[0] - 12, g->low, g->mark[0][2] - 6}, {g->mid[0] + 12, g->low, g->mark[0][2] - 6}, {g->mid[0] - 15, g->low, g->edge + 20}, {g->mid[0] + 15, g->low, g->edge + 20}};
    if (!F->small)
        city_beams(foot, 4, 46, pulse_of(1, 4), loud * K);
    const Sprite s = streak();
    static const float tone[2][3] = {{1, 0.55f, 0.20f}, {0.55f, 1, 0.35f}};
    for (int i = 0, n = some(44); i < n; i++) {
        const uint32_t h = mix((uint32_t)(i / 6) * 409u + 3u);
        const float run = T * 0.62f + rnd(h, 1) - (i % 6) * 0.035f, u = run - floorf(run);
        const uint32_t q = mix(h + (uint32_t)(int)floorf(run) * 7u);
        const float side = i / 6 & 1 ? 1 : -1, from[3] = {g->mid[0] + side * 15, g->low + 1, g->mark[0][2] - 4 + 20 * (i / 12 & 1)}, d[3] = {-side * (0.15f + 0.45f * rnd(q, 2)), 0.9f, 0.5f * (rnd(q, 3) - 0.5f)};
        const float r = 42 * u, a = K * unit(u * 9) * (1 - u), p[3] = {from[0] + d[0] * r, from[1] + d[1] * r, from[2] + d[2] * r}, b[3] = {p[0] - d[0] * 1.5f, p[1] - d[1] * 1.5f, p[2] - d[2] * 1.5f};
        const float far_ = a * unit((away(p) - 6) / 8);
        ribbon(p, b, 0.08f, 0.02f, &s, ink(tone[i / 6 & 1], far_), ink(tone[i / 6 & 1], 0));
    }
    // (from behind the stage to over the crowd in a second and a half; what they leave hangs there and goes)
    static const float smoke[3][3] = {{0.95f, 0.18f, 0.16f}, {0.92f, 0.92f, 0.95f}, {0.20f, 0.38f, 1}};
    const float pass = fmodf(SINCE, 9), z0 = g->mark[0][2] - 60, speed = 78;
    for (int k = 0; k < 3; k++) {
        const float x = g->mid[0] + (k - 1) * 4.2f, y = g->mark[1][1] + 12.5f - fabsf(k - 1.0f) * 0.8f, zp = z0 + pass * speed - fabsf(k - 1.0f) * 3.5f;
        const int bits = F->small ? 7 : 18;
        for (int i = 0; i < bits; i++) {
            const float a0 = i * 7.5f, a1 = (i + 1) * 7.5f, age = a0 / speed;
            if (zp - a0 < z0)
                break;
            const float p[3] = {x, y + 0.25f * age, zp - a0}, q[3] = {x, y + 0.25f * age, fmaxf(z0, zp - a1)}, w = 0.10f + 0.55f * age, a = 0.50f * K * unit(1.25f - age * 0.62f) * unit((9 - pass) * 1.2f);
            ribbon(p, q, w, w + 0.06f, &s, ink(smoke[k], a), ink(smoke[k], a));
        }
        const float nose[3] = {x, y, zp};
        face(nose, 0.5f, 0.5f, 0, F->dot, ink3(1, 0.85f, 0.6f, K * unit((9 - pass) * 2)));
    }
    send(F->dot, true);
}

// ---- Times Square: ticker tape, all of it
static void show_ticker(void)
{
    const StagePlace * g = F->at;
    const Sprite s = streak();
    static const float tone[6][3] = {{1, 1, 1}, {1, 0.92f, 0.55f}, {0.95f, 0.35f, 0.35f}, {0.45f, 0.70f, 1}, {1, 1, 1}, {0.55f, 1, 0.60f}};
    const float lit = 0.62f + 0.38f * unit((F->air[0] + F->air[1] + F->air[2]) / 3);
    for (int i = 0, n = some(460); i < n; i++) {
        const uint32_t h = mix((uint32_t)i * 9973u + 31u);
        const float fall = 9.5f, life = 4.6f + 2.5f * rnd(h, 1), run = T / life + rnd(h, 2), u = run - floorf(run);
        const uint32_t q = mix(h + (uint32_t)(int)floorf(run) * 19u);
        const float p[3] = {g->mid[0] + (rnd(q, 1) * 2 - 1) * (g->half + 5.5f) + 1.1f * sinf(T * 0.9f + rnd(q, 2) * TAU), g->mark[1][1] + fall * (1 - u), g->mark[0][2] - 1 + (g->edge - g->mark[0][2] + 10) * rnd(q, 3) + 0.6f * sinf(T * 1.3f + rnd(q, 4) * TAU)};
        const float an = T * (2 + 4 * rnd(q, 5)) + rnd(q, 6) * TAU, half = 0.12f + 0.13f * rnd(q, 7), d[3] = {cosf(an) * half, 0.5f * half * sinf(an * 1.7f), sinf(an) * half};
        const float a[3] = {p[0] - d[0], p[1] - d[1], p[2] - d[2]}, b[3] = {p[0] + d[0], p[1] + d[1], p[2] + d[2]}, * c = tone[q % 6], shine = lit * (0.55f + 0.45f * fabsf(cosf(an * 1.3f)));
        const uint32_t col = ink3(c[0] * shine, c[1] * shine, c[2] * shine, K * unit(u * 12) * unit((1 - u) * 9) * nearby(p));
        ribbon(a, b, 0.030f, 0.030f, &s, col, col);
    }
    send(&s, false);
}

// ---- the studio: the music itself, in bars of light behind the band, and rings off the amps
static void show_levels(float loud)
{
    const StagePlace * g = F->at;
    const int bars = F->small ? 14 : 30, high = F->small ? 6 : 11;
    const float wide = g->half + 2.2f, step = 2 * wide / bars, z = g->mark[0][2] - 1.5f, foot = g->mark[1][1] + 0.15f, tall = 0.26f;
    for (int i = 0; i < bars; i++) {
        const float w = (float)i / (bars - 1), lows = 1 - w, hit = pulse_of(1, 3.2f) * lows + pulse_of(0.5f, 3.6f) * (0.3f + 0.7f * w);
        const float lvl = K * (0.12f + 0.55f * (0.35f + 0.65f * loud) * (0.45f + 0.55f * sinf(T * (5 + 6 * w) + i * 1.7f) * sinf(T * 3.1f + i * 0.9f)) + 0.42f * hit * (0.6f + 0.4f * sinf(i * 2.3f + T)));
        for (int j = 0; j < high; j++) {
            const float at = (float)j / high, on = unit((lvl - at) * high);
            if (on <= 0)
                break;
            const float p[3] = {g->mid[0] - wide + (i + 0.5f) * step, foot + (j + 0.5f) * tall * 1.12f, z}, a[3] = {step * 0.38f, 0, 0}, b[3] = {0, tall * 0.42f, 0};
            const float c[3] = {unit(at * 2.0f), unit(2.1f - at * 1.9f), 0.25f * (1 - at)};
            put(p, a, b, &(Sprite){F->dot->tex, F->dot->u0 + (F->dot->u1 - F->dot->u0) * 0.42f, F->dot->v0 + (F->dot->v1 - F->dot->v0) * 0.42f, F->dot->u0 + (F->dot->u1 - F->dot->u0) * 0.58f, F->dot->v0 + (F->dot->v1 - F->dot->v0) * 0.58f, 1, 1}, ink(c, 0.62f * on));
        }
    }
    send(F->dot, true);
    const Sprite s = streak();
    for (int e = 2; e <= 3; e++)
        for (int k = 0; k < (F->small ? 1 : 3); k++) {
            const float u = (float)fmod(beats + k / 3.0, 1), r = 0.4f + 2.6f * u, a = 0.42f * K * (1 - u) * (1 - u);
            const int n = F->small ? 10 : 20;
            float was[3] = {0};
            for (int i = 0; i <= n; i++) {
                const float an = (float)i / n * TAU, p[3] = {g->mark[e][0] + r * cosf(an), g->mark[e][1] + 1.0f + r * sinf(an), g->mark[e][2] - 0.6f};
                if (i)
                    ribbon(was, p, 0.03f + 0.05f * u, 0.03f + 0.05f * u, &s, ink3(0.4f, 0.85f, 1, a), ink3(0.4f, 0.85f, 1, a));
                memcpy(was, p, sizeof(was));
            }
        }
    send(&s, true);
}

// ---- Tool's: a figure of light behind them, turning within itself, as their pictures do
static void show_figure(void)
{
    const StagePlace * g = F->at;
    const Sprite s = streak();
    const float mid[3] = {g->mid[0], g->mark[0][1] + 3.0f, g->mark[0][2] - 1.8f};
    const int arms = F->small ? 6 : 12, bits = F->small ? 5 : 9;
    for (int layer = 0; layer < 2; layer++)
        for (int k = 0; k < arms; k++) {
            float was[3] = {0};
            for (int i = 0; i <= bits; i++) {
                const float u = (float)i / bits, way = layer ? -1 : 1, an = (float)k / arms * TAU + way * (T * 0.42f + u * 2.4f + 0.25f * sinf(T * 1.1f)), r = 0.35f + (4.2f + 0.5f * pulse_of(2, 2)) * powf(u, 1.25f);
                const float p[3] = {mid[0] + r * cosf(an), mid[1] + r * sinf(an), mid[2] + 0.5f * u};
                if (i) {
                    const float c[3] = {1, 0.36f + 0.42f * (1 - u), 0.08f + 0.30f * (1 - u)}, a = 0.70f * K * (1 - 0.75f * u);
                    ribbon(was, p, 0.030f + 0.05f * u, 0.030f + 0.05f * (u + 1.0f / bits), &s, ink(c, a), ink(c, a * 0.85f));
                }
                memcpy(was, p, sizeof(was));
            }
        }
    face(mid, 0.9f, 0.9f, 0, F->dot, ink3(1, 0.7f, 0.35f, 0.5f * K));
    for (int i = 0, n = F->small ? 10 : 28; i < n; i++) {
        const float an = (float)i / n * TAU - T * 0.7f, r = 4.7f + 0.25f * sinf(T * 3 + i), p[3] = {mid[0] + r * cosf(an), mid[1] + r * sinf(an), mid[2] + 0.5f}, blink = 0.35f + 0.65f * unit(sinf(T * 2.4f + i * 1.7f) * 1.5f + 0.6f);
        face(p, 0.26f, 0.11f * blink, an, F->dot, ink3(1, 0.62f, 0.25f, 0.7f * K));
        face(p, 0.05f, 0.09f * blink, an, F->dot, ink3(1, 1, 0.9f, K));
    }
    send(F->dot, true);
}

// ---- Ozzfest: the whole front of the stage, on fire; the House of Blues: in blue; the tiki bar: what comes out of a volcano
static void show_fires(int which)
{
    static const float red0[3] = {1, 0.56f, 0.17f}, red1[3] = {0.80f, 0.13f, 0.02f}, blue0[3] = {0.16f, 0.46f, 1}, blue1[3] = {0.05f, 0.10f, 0.95f}, pale[3] = {0.65f, 0.88f, 1}, gold[3] = {1, 0.88f, 0.45f};
    float from[2][3];
    front(-1.0f, -0.4f, from[0]), front(1.0f, -0.4f, from[1]);
    if (which == 0) {
        fire_line(11, 0.55f, 2.6f, 0.34f, red0, red1);
        // (and higher, from either side, on every other bar's first)
        for (int e = 0; e < 2; e++) {
            const float up = pulse_of(4, 1.5f);
            tongue(from[e], 7.5f * up * K, 1.05f * up, 91u + (uint32_t)e, red0, red1, 0.55f * K);
        }
        send(F->fire ? F->fire : F->dot, true);
    } else if (which == 1) {
        fire_line(9, 0.7f, 2.7f, 0.36f, blue0, blue1);
        fountain((const float (*)[3])from, 2, 46, 6.4f, 1.2f, 1.15f, pale, blue1, 0.026f);
    } else {
        fire_line(6, 0.8f, 1.8f, 0.32f, red0, red1);
        fountain((const float (*)[3])from, 2, 100, 9.2f, 1.7f, 1.8f, gold, red1, 0.050f);
    }
}

void ambient_star(const StageFx * f, const Venue3D * v, const char * zone, double beat, float loud, float since, float k)
{
    if (!f || !f->dot || !f->at || !zone || k <= 0.004f || !art_make())
        return;
    (void)v;
    air_begin(f, beat);
    K = k, SINCE = since;
    if (!strcmp(zone, "ballpark"))
        show_rings();
    else if (!strcmp(zone, "bayou"))
        show_fireflies();
    else if (!strcmp(zone, "castle"))
        show_arrows();
    else if (!strcmp(zone, "cathedral"))
        show_souls();
    else if (!strcmp(zone, "fairgrounds"))
        show_fair();
    else if (!strcmp(zone, "frathouse"))
        show_sticks();
    else if (!strcmp(zone, "goth"))
        show_petals();
    else if (!strcmp(zone, "harbor"))
        show_dragon();
    else if (!strcmp(zone, "scifi"))
        show_coil();
    else if (!strcmp(zone, "recordstore"))
        show_records();
    else if (!strcmp(zone, "military"))
        show_airbase(loud);
    else if (!strcmp(zone, "newyork"))
        show_ticker();
    else if (!strcmp(zone, "tool"))
        show_figure();
    else if (!strcmp(zone, "metalfest"))
        show_fires(0);
    else if (!strcmp(zone, "hob"))
        show_fires(1);
    else if (!strcmp(zone, "hotel"))
        show_fires(2);
    else
        show_levels(loud);
}
