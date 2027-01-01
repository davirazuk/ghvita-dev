// A strap for every guitar and bass. They hung in the air in front of their players: the games never gave them one. It's fitted to whoever wears it, once, in a pose out of the middle of their loop:
// their body's cut along the line from the shoulder to where the strap's buttoned on, and the tightest way round that cut is where a strap under load lies. So much of it as lies on them is theirs
// from then on (bound to the bones of the cloth under it), both its ends go to the guitar wherever that is, and sag as it's drawn in
enum { STRAP_HORN = 6, STRAP_CHEST = 10, STRAP_BACK = 14, STRAP_TAIL = 8, STRAP_ON = STRAP_CHEST + STRAP_BACK, STRAP_N = STRAP_HORN + STRAP_ON + STRAP_TAIL, STRAP_LOOKS = 10 };
struct Strap {
    int part;                                                   // which part of the near body it is
    struct { uint8_t j[4]; float w[4], p[3]; } on[STRAP_ON][2];   // each edge of what lies on them
    float end[2][3], rest[2];                                   // where the guitar has it (the horn, the tail; as it's made), and how long each end usually is
    float out;                                                  // which way round its outside is (1, -1)
    double t;
};

static void cross3(const float a[3], const float b[3], float o[3]);

typedef struct { float s, d; } StrapAt;

static float strap_far(const float * a, const float * b)
{
    return (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
}

static int strap_by_s(const void * a, const void * b)
{
    const StrapAt * x = a, * y = b;
    return x->s != y->s ? (x->s < y->s ? -1 : 1) : (x->d > y->d) - (x->d < y->d);
}

// what a plane (through o, across n: both in the shoulders' own axes) cuts a body's triangles in: how far along dir, and how far back
static int strap_cut(const float (*x)[3], const int (*tri)[3], int nt, const float o[2], const float n[2], const float dir[2], StrapAt * out, int max)
{
    int k = 0;
    for (int t = 0; t < nt; t++) {
        float e[3];
        for (int c = 0; c < 3; c++)
            e[c] = (x[tri[t][c]][0] - o[0]) * n[0] + (x[tri[t][c]][1] - o[1]) * n[1];
        for (int c = 0; c < 3 && k < max; c++) {
            const int a = c, b = (c + 1) % 3;
            if (e[a] * e[b] >= 0)
                continue;
            const float f = e[a] / (e[a] - e[b]), * p = x[tri[t][a]], * q = x[tri[t][b]];
            const float r = p[0] + (q[0] - p[0]) * f, u = p[1] + (q[1] - p[1]) * f, s = (r - o[0]) * dir[0] + (u - o[1]) * dir[1];
            if (s > -0.1f && s < 0.75f)
                out[k++] = (StrapAt){s, p[2] + (q[2] - p[2]) * f};
        }
    }
    return k;
}

// the tight way round them from the top to the button (round the back: side 1, down the front -1): as many as it takes of their corners, the button's own left out
static int strap_round(StrapAt * q, int n, StrapAt button, int side, StrapAt * way, int max)
{
    q[n++] = button;            // (room's kept for it)
    qsort(q, (size_t)n, sizeof(*q), strap_by_s);
    StrapAt * h = malloc((size_t)(2 * n + 2) * sizeof(*h));
    if (!h)
        return 0;
    int k = 0;
    #define TURN(a, b, c) (((b).s - (a).s) * ((c).d - (a).d) - ((b).d - (a).d) * ((c).s - (a).s))
    for (int i = 0; i < n; i++) {
        while (k > 1 && TURN(h[k - 2], h[k - 1], q[i]) <= 0)
            k--;
        h[k++] = q[i];
    }
    for (int i = n - 2, low = k + 1; i >= 0; i--) {
        while (k >= low && TURN(h[k - 2], h[k - 1], q[i]) <= 0)
            k--;
        h[k++] = q[i];
    }
    #undef TURN
    k--;                        // (the first again)
    int to = 0, m = 0;
    for (int i = 1; i < k; i++)
        if ((h[i].s - button.s) * (h[i].s - button.s) + (h[i].d - button.d) * (h[i].d - button.d) < (h[to].s - button.s) * (h[to].s - button.s) + (h[to].d - button.d) * (h[to].d - button.d))
            to = i;
    // (it starts at the top, the least s, and goes round with d rising or falling)
    for (int i = 0; m < max && i != to; i = (i + (side > 0 ? k - 1 : 1)) % k)
        way[m++] = h[i];
    free(h);
    return m;
}

static bool strap_torso(int b)
{
    return (b >= 1 && b <= 4) || b == 7 || b == 11 || b == 21 || b == 22 || (b >= 29 && b <= 32) || (b >= 104 && b <= 107);
}

// its leather: ten of them, a hand's length of each over and over
static Tex * strap_picture(int look)
{
    char key[24];
    snprintf(key, sizeof(key), "strap:%d", look);
    for (int i = 0; i < nshared; i++)
        if (shared[i].t && !strcmp(shared[i].path, key)) {
            shared[i].refs++;
            return shared[i].t;
        }
    enum { W = 64, H = 256 };
    uint8_t * px = malloc(W * H * 4);
    if (!px)
        return NULL;
    static const uint8_t base[STRAP_LOOKS][3] = {{30, 28, 28}, {104, 62, 34}, {26, 25, 27}, {232, 228, 218}, {196, 146, 84}, {120, 34, 30}, {138, 22, 26}, {24, 22, 22}, {236, 226, 196}, {230, 226, 220}};
    static const uint8_t weave[5][3] = {{150, 40, 32}, {214, 128, 44}, {232, 214, 176}, {36, 112, 112}, {44, 34, 44}};
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float u = (x + 0.5f) / W, v = (y + 0.5f) / H, cm = u * 5.2f, along = v * 20.8f;       // (centimetres of it)
            uint32_t r = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
            r = (r ^ (r >> 13)) * 1274126177u;
            const float grain = 0.90f + 0.16f * ((r >> 16 & 255) / 255.0f) + 0.05f * sinf(cm * 9 + 2.2f * sinf(along * 6.0415f));
            float c[3] = {base[look][0], base[look][1], base[look][2]}, k = grain;
            #define INK(R, G, B, A) do { const float a_ = (A); c[0] += ((R) - c[0]) * a_, c[1] += ((G) - c[1]) * a_, c[2] += ((B) - c[2]) * a_; } while (0)
            #define EDGE(D, S) fminf(1, fmaxf(0, 0.5f - (D) / (S)))         // (1 inside a shape, D how far out of it)
            if (look == 1) {                    // tooled: leaves either side of a stem
                const float stem = 2.6f + 0.55f * sinf(along * 1.2083f), leaf = fabsf(sinf(along * 2.4166f)) * (1.5f - fabsf(cm - stem));
                k *= 1 - 0.42f * EDGE(fabsf(cm - stem) - 0.10f, 0.12f) - 0.30f * EDGE(0.55f - leaf, 0.3f) * (fabsf(cm - 2.6f) < 1.9f);
            } else if (look == 2) {             // studs, two rows
                const float q = along - 2.6f * floorf(along / 2.6f) - 1.3f, e = fabsf(cm - 2.6f) - 0.95f, l = sqrtf(q * q + e * e);
                if (l < 0.62f) {
                    const float up = sqrtf(1 - l * l / 0.40f > 0 ? 1 - l * l / 0.40f : 0), lit = 0.30f + 0.55f * up + 0.9f * powf(fmaxf(0, up - (q + e) * 0.55f), 6) * 0.35f;
                    c[0] = 205 * lit, c[1] = 207 * lit, c[2] = 214 * lit, k = 1;
                } else
                    k *= 1 - 0.5f * EDGE(l - 0.75f, 0.2f);
            } else if (look == 3) {             // checks
                if (((int)floorf(cm / 1.3f) + (int)floorf(along / 1.3f)) & 1)
                    INK(24, 22, 24, 1);
            } else if (look == 4) {             // a leopard's
                float near_ = 9, in = 0;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        const int gx = (int)floorf(cm / 1.3f) + i, gy = ((int)floorf(along / 1.3f) + j + 32) % 16;
                        const uint32_t s = ((uint32_t)(gx + 9) * 73856093u ^ (uint32_t)gy * 19349663u) * 2654435761u;
                        const float px_ = (gx + 0.2f + 0.6f * (s >> 24) / 255.0f) * 1.3f, py = ((int)floorf(along / 1.3f) + j + 0.2f + 0.6f * (s >> 16 & 255) / 255.0f) * 1.3f;
                        const float dx = cm - px_, dy = along - py, l = sqrtf(dx * dx + dy * dy * 0.8f) + 0.09f * sinf(5 * atan2f(dy, dx) + (s & 7));
                        if (l < near_)
                            near_ = l, in = (s >> 8 & 255) / 255.0f;
                    }
                const float ring = fabsf(near_ - 0.36f) - 0.11f;
                INK(116, 66, 30, 0.75f * EDGE(near_ - 0.3f, 0.15f));
                INK(28, 18, 14, EDGE(ring - 0.03f * in, 0.08f));
            } else if (look == 5) {             // woven
                const float q = along + 1.1f * fabsf(cm - 2.6f);
                const int band = ((int)floorf(q / 1.04f) % 20 + 20) % 20, of = (int[]){0, 2, 1, 4, 3, 3, 4, 1, 2, 0, 4, 2, 3, 0, 1, 1, 0, 3, 2, 4}[band];
                INK(weave[of][0], weave[of][1], weave[of][2], 1);
                k *= 0.86f + 0.14f * (((x >> 1) + (y >> 1)) & 1);
            } else if (look == 6) {             // stars
                const float q = along - 5.2f * floorf(along / 5.2f) - 2.6f, e = cm - 2.6f, l = sqrtf(q * q + e * e), a = atan2f(e, q), w = cosf(asinf(0.98f * cosf(5 * a)) * 0.4f);
                INK(238, 232, 222, EDGE(l - 1.45f * (2.0f - 1.55f * w) / 1.0f * 0.9f, 0.1f));
            } else if (look == 7) {             // flames
                const float q = along - 10.4f * floorf(along / 10.4f), t = q / 10.4f, lick = 2.5f * powf(1 - t, 0.8f) * (0.72f + 0.28f * sinf(cm * 3.6f + 1.1f)), e = fabsf(cm - 2.6f - 0.35f * sinf(q * 1.9f)) - lick * 0.62f;
                INK(206, 60, 18, EDGE(e - 0.16f, 0.1f));
                INK(246, 168, 40, EDGE(e + 0.34f, 0.25f));
                INK(252, 226, 120, EDGE(e + 0.85f, 0.4f));
            } else if (look == 8) {             // rings
                const float q = along - 5.2f * floorf(along / 5.2f) - 2.6f, e = cm - 2.6f, l = sqrtf(q * q + e * e);
                if (l < 2.35f && ((int)(l / 0.47f) & 1) == 0)
                    INK(26, 23, 22, 1);
            } else if (look == 9) {             // a zebra's
                const float q = along + 0.9f * sinf(cm * 1.5f + 0.7f * sinf(along * 1.8125f)) + 0.35f * sinf(along * 4.229f + cm * 2);
                INK(24, 22, 24, EDGE(0.12f - sinf(q * 3.9270f) * 0.5f, 0.2f));
            }
            // its edges rolled, and sewn
            const float in_ = fminf(cm, 5.2f - cm);
            if (look != 5)
                INK(20, 17, 16, EDGE(in_ - 0.22f, 0.12f) * 0.85f);
            const float st = along - 0.65f * floorf(along / 0.65f);
            if (look != 3 && look != 5 && fabsf(in_ - 0.42f) < 0.055f && st < 0.43f)
                INK(look == 0 || look == 2 ? 196 : 222, look == 0 || look == 2 ? 186 : 206, look == 0 || look == 2 ? 164 : 168, 0.9f);
            #undef INK
            #undef EDGE
            uint8_t * o = px + (y * W + x) * 4;
            for (int q = 0; q < 3; q++)
                o[q] = (uint8_t)fminf(255, fmaxf(0, c[q] * k));
            o[3] = 255;
        }
    Tex * t = tex_rgba(px, W, H, TEX_MIPMAP | TEX_REPEAT);
    free(px);
    if (!t)
        return NULL;
    // (kept with the others that are shared, and let go of as they are)
    int slot = -1;
    for (int i = 0; i < nshared && slot < 0; i++)
        if (!shared[i].t)
            slot = i;
    if (slot < 0) {
        if (nshared == capshared) {
            const int cap = capshared ? capshared * 2 : 64;
            SharedTex * n = realloc(shared, (size_t)cap * sizeof(*n));
            if (!n) {
                tex_free(t);
                return NULL;
            }
            shared = n, capshared = cap;
        }
        slot = nshared++;
    }
    memset(&shared[slot], 0, sizeof(shared[slot]));
    snprintf(shared[slot].path, sizeof(shared[slot].path), "%s", key);
    shared[slot].t = t, shared[slot].refs = 1;
    return t;
}

// which one's theirs: as they dress
static int strap_look(const char * name)
{
    static const struct { const char * who; uint8_t look; } own[] = {{"axel", 2}, {"izzy", 4}, {"judy", 3}, {"casey", 7}, {"lars", 2}, {"eddie", 1}, {"pandora", 0}, {"midori", 6}, {"jonny", 7}, {"clive", 5},
        {"zakk", 8}, {"jimi", 5}, {"billy", 0}, {"sting", 1}, {"ted", 9}, {"hayley", 6}, {"skeleton", 2}, {"rockbot", 0}, {"marcus", 1}, {"matty", 3}, {"nick", 0}, {"riki", 9}, {"shirley", 5}, {"aaron", 1}};
    for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++)
        if (strstr(name, own[i].who))
            return own[i].look;
    unsigned h = 2166136261u;
    for (; *name; name++)
        h = (h ^ (uint8_t)*name) * 16777619u;
    return (int)(h % STRAP_LOOKS);
}

static void strap_make(Band3D * m, const char * look)
{
    free(m->strap), m->strap = NULL;
    B3Mesh * me = &m->lod[0];
    if (getenv("GHV_NOSTRAP") || m->nbones != 128 || !m->mats || m->nframes < 2 || m->lbones <= 0 || me->nparts <= 0 || me->total_v > 60000)
        return;
    const float (*F)[12] = (const float (*)[12])(m->mats + (size_t)(m->nframes / 2) * m->nbones * 12);
    const size_t all = (size_t)me->total_v;
    struct Strap * st = calloc(1, sizeof(*st));
    float (*x)[3] = malloc(all * 12);
    const B3Vert ** who = malloc(all * sizeof(*who));
    int * to = malloc(all * sizeof(int)), (*tri)[3] = NULL, nv = 0, nt = 0, cap = 0, gv = 0;
    StrapAt * cut = malloc(6002 * sizeof(*cut)), * way = malloc(512 * sizeof(*way));
    bool ok = false;
    int step = 0;               // (how far it got: GHV_STRAPLOG)
    #define goto_done(n) do { step = n; goto done; } while (0)
    if (!st || !x || !who || !to || !cut || !way)
        goto_done(1);
    // the instrument, as it's made: along x (its tail the far end, its upper side up, its strings at 0.425)
    float x0 = 1e9f, x1 = -1e9f;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc - me->parts[pi].added; i++)
            if (me->parts[pi].v[i].j[0] == GUITAR_BODY)
                x0 = fminf(x0, me->parts[pi].v[i].p[0]), x1 = fmaxf(x1, me->parts[pi].v[i].p[0]), gv++;
    if (gv < 200 || x1 - x0 < 0.5f)
        goto_done(2);
    float best[2] = {1e9f, 1e9f}, sh[2][3] = {{0}}, hip[3] = {0};
    int ns[2] = {0, 0}, nh = 0;
    for (int pi = 0, base = 0; pi < me->nparts; base += me->parts[pi++].vc) {
        const B3Part * p = &me->parts[pi];
        for (int i = 0; i < p->vc; i++) {
            const B3Vert * v = &p->v[i];
            const int b = v->j[0];
            to[base + i] = -1;
            if (i >= p->vc - p->added)
                continue;
            if (b == GUITAR_BODY) {
                const float y = v->p[1] - 0.425f, tail = 0.35f * fabsf(y - 0.03f) - v->p[0], horn = v->p[0] - 0.35f * y;
                if (v->p[0] > x1 - 0.40f * (x1 - x0) && tail < best[1])
                    best[1] = tail, memcpy(st->end[1], v->p, 12);
                if (v->p[0] > x1 - 0.52f * (x1 - x0) && y > 0.040f && horn < best[0])
                    best[0] = horn, memcpy(st->end[0], v->p, 12);
            }
            if (!strap_torso(b) || v->w[3] != 255)
                continue;
            float q[3] = {0, 0, 0};
            const float w1 = v->w[1] / 255.0f, w2 = v->w[2] / 255.0f, w[3] = {1 - w1 - w2, w1, w2};
            for (int k = 0; k < 3; k++)
                if (w[k] > 0 && v->j[k] < 128) {
                    float o[3];
                    xf(F[v->j[k]], v->p, o);
                    for (int c = 0; c < 3; c++)
                        q[c] += o[c] * w[k];
                }
            if (b == 21 || b == 22) {
                for (int c = 0; c < 3; c++)
                    sh[b - 21][c] += q[c];
                ns[b - 21]++;
            }
            if (b == 1) {
                for (int c = 0; c < 3; c++)
                    hip[c] += q[c];
                nh++;
            }
            memcpy(x[nv], q, 12), who[nv] = v, to[base + i] = nv++;
        }
    }
    if (best[0] > 1e8f || best[1] > 1e8f || ns[0] < 3 || ns[1] < 3 || !nh || nv < 200)
        goto_done(3);
    for (int pi = 0, base = 0; pi < me->nparts; base += me->parts[pi++].vc)
        for (int t = 0; t < me->parts[pi].tc; t++) {
            const uint16_t * q = &me->parts[pi].idx[t * 3];
            const int a = to[base + q[0]], b = to[base + q[1]], c = to[base + q[2]];
            if (a < 0 || b < 0 || c < 0)
                continue;
            if (nt == cap) {
                void * n = realloc(tri, (size_t)(cap = cap ? cap * 2 : 2048) * sizeof(*tri));
                if (!n)
                    goto_done(4);
                tri = n;
            }
            tri[nt][0] = a, tri[nt][1] = b, tri[nt++][2] = c;
        }
    // the shoulders' own axes: to their right, up, back (the guitar's in front of them)
    float A[3][3], mid[3], btn[2][3], g[3];
    for (int c = 0; c < 3; c++)
        sh[0][c] /= ns[0], sh[1][c] /= ns[1], hip[c] /= nh, mid[c] = (sh[0][c] + sh[1][c]) / 2, A[1][c] = mid[c] - hip[c], A[0][c] = sh[1][c] - sh[0][c];
    if (unit3(A[1]) < 0.1f)
        goto_done(5);
    const float al = dot3(A[0], A[1]);
    for (int c = 0; c < 3; c++)
        A[0][c] -= al * A[1][c];
    if (unit3(A[0]) < 0.1f)
        goto_done(6);
    cross3(A[0], A[1], A[2]);
    for (int e = 0; e < 2; e++)
        xf(F[GUITAR_BODY], st->end[e], btn[e]);
    for (int c = 0; c < 3; c++)
        g[c] = (btn[0][c] + btn[1][c]) / 2 - mid[c];
    if (dot3(g, A[2]) > 0)
        A[2][0] = -A[2][0], A[2][1] = -A[2][1], A[2][2] = -A[2][2];
    #define OWN(p) do { const float v_[3] = {(p)[0] - mid[0], (p)[1] - mid[1], (p)[2] - mid[2]}; (p)[0] = dot3(v_, A[0]), (p)[1] = dot3(v_, A[1]), (p)[2] = dot3(v_, A[2]); } while (0)
    for (int i = 0; i < nv; i++)
        OWN(x[i]);
    OWN(btn[0]);
    OWN(btn[1]);
    OWN(sh[0]);
    #undef OWN
    // over the left shoulder, a little nearer the neck than the joint, on top of whatever they have on there
    float S[2] = {0.56f * sh[0][0], -1e9f};
    for (int t = 0; t < nt; t++)
        for (int c = 0; c < 3; c++) {
            const float * p = x[tri[t][c]], * q = x[tri[t][(c + 1) % 3]];
            if ((p[0] - S[0]) * (q[0] - S[0]) < 0)
                S[1] = fmaxf(S[1], p[1] + (q[1] - p[1]) * (S[0] - p[0]) / (q[0] - p[0]));
        }
    if (S[1] < -0.3f)
        goto_done(7);
    float C[STRAP_ON][2][3];
    for (int half = 0; half < 2; half++) {
        float dir[2] = {btn[half][0] - S[0], btn[half][1] - S[1]};
        const float dl = sqrtf(dir[0] * dir[0] + dir[1] * dir[1]);
        if (dl < 0.1f)
            goto_done(8);
        dir[0] /= dl, dir[1] /= dl;
        float n[2] = {-dir[1], dir[0]};
        if (n[0] < 0)
            n[0] = -n[0], n[1] = -n[1];
        for (int e = 0; e < 2; e++) {
            const float o[2] = {S[0] + n[0] * (e ? 0.026f : -0.026f), S[1] + n[1] * (e ? 0.026f : -0.026f)};
            const int nc = strap_cut((const float (*)[3])x, (const int (*)[3])tri, nt, o, n, dir, cut, 6000);
            if (nc < 8)
                goto_done(9);
            float md = 0;
            for (int i = 0; i < nc; i++)
                md += cut[i].d / nc;
            const StrapAt b = {(btn[half][0] - o[0]) * dir[0] + (btn[half][1] - o[1]) * dir[1], btn[half][2]};
            int nw = strap_round(cut, nc, b, half ? 1 : -1, way, 512);
            if (nw == 1)                // (straight from the shoulder to its button, past a flat chest: a third of that's taken as theirs)
                way[1] = (StrapAt){way[0].s + 0.3f * (b.s - way[0].s), way[0].d + 0.3f * (b.d - way[0].d)}, nw = 2;
            if (nw < 2)
                goto_done(10);
            // a little off them, all round
            const float ms = fminf(0.25f, (way[0].s + way[nw - 1].s) / 2);
            float len[512];
            for (int i = 0; i < nw; i++) {
                const float s = way[i].s - ms, d = way[i].d - md, l = sqrtf(s * s + d * d) + 1e-6f;
                way[i].s += 0.007f * s / l, way[i].d += 0.007f * d / l;
                len[i] = i ? len[i - 1] + sqrtf((way[i].s - way[i - 1].s) * (way[i].s - way[i - 1].s) + (way[i].d - way[i - 1].d) * (way[i].d - way[i - 1].d)) : 0;
            }
            const int many = half ? STRAP_BACK : STRAP_CHEST;
            for (int i = 0, k = 0; i < many; i++) {
                const float at = len[nw - 1] * i / (many - 1);
                while (k < nw - 2 && len[k + 1] < at)
                    k++;
                const float f = len[k + 1] > len[k] ? (at - len[k]) / (len[k + 1] - len[k]) : 0, s = way[k].s + (way[k + 1].s - way[k].s) * f, d = way[k].d + (way[k + 1].d - way[k].d) * f;
                float * to_ = C[half ? STRAP_CHEST + i : STRAP_CHEST - 1 - i][e];
                to_[0] = o[0] + dir[0] * s, to_[1] = o[1] + dir[1] * s, to_[2] = d;
            }
        }
    }
    // (over the top the one line turns into the other)
    for (int go = 0; go < 3; go++) {
        float D[STRAP_ON][2][3];
        memcpy(D, C, sizeof(D));
        for (int i = STRAP_CHEST - 3; i < STRAP_CHEST + 3; i++)
            for (int e = 0; e < 2; e++)
                for (int c = 0; c < 3; c++)
                    D[i][e][c] = 0.25f * C[i - 1][e][c] + 0.5f * C[i][e][c] + 0.25f * C[i + 1][e][c];
        memcpy(C, D, sizeof(C));
    }
    // each of its corners with the bones the cloth round it has (eight corners' of it)
    for (int i = 0; i < STRAP_ON; i++)
        for (int e = 0; e < 2; e++) {
            int near_[8], nn = 0;
            float nd[8], share[128] = {0};
            for (int k = 0; k < nv; k++) {
                const float d = strap_far(x[k], C[i][e]);
                if (nn == 8 && d >= nd[7])
                    continue;
                int a = nn < 8 ? nn++ : 7;
                for (; a > 0 && nd[a - 1] > d; a--)
                    nd[a] = nd[a - 1], near_[a] = near_[a - 1];
                nd[a] = d, near_[a] = k;
            }
            for (int k = 0; k < nn; k++) {
                const B3Vert * v = who[near_[k]];
                const float w1 = v->w[1] / 255.0f, w2 = v->w[2] / 255.0f;
                share[v->j[0] & 127] += 1 - w1 - w2, share[v->j[1] & 127] += w1, share[v->j[2] & 127] += w2;
            }
            float sum = 0, B[12] = {0}, inv[12], p[3];
            for (int k = 0; k < 4; k++) {
                int b = 0;
                for (int q = 1; q < 128; q++)
                    b = share[q] > share[b] ? q : b;
                st->on[i][e].j[k] = (uint8_t)b, st->on[i][e].w[k] = share[b], sum += share[b], share[b] = 0;
            }
            for (int k = 0; k < 4; k++) {
                st->on[i][e].w[k] /= sum > 1e-6f ? sum : 1;
                for (int q = 0; q < 12; q++)
                    B[q] += st->on[i][e].w[k] * F[st->on[i][e].j[k]][q];
            }
            aff_inv(B, inv);
            for (int c = 0; c < 3; c++)
                p[c] = mid[c] + A[0][c] * C[i][e][0] + A[1][c] * C[i][e][1] + A[2][c] * C[i][e][2];
            xf(inv, p, st->on[i][e].p);
        }
    // its own part of the body: a side each way, four corners a step
    {
        B3Part * parts = realloc(me->parts, (size_t)(me->nparts + 1) * sizeof(*parts));
        if (!parts)
            goto_done(11);
        me->parts = parts;
        B3Part * p = &parts[me->nparts];
        memset(p, 0, sizeof(*p));
        p->vc = p->added = STRAP_N * 4, p->tc = (STRAP_N - 1) * 4;
        p->v = calloc((size_t)p->vc, sizeof(B3Vert)), p->uv = malloc((size_t)p->vc * 8), p->idx = malloc((size_t)p->tc * 6);
        p->tex = p->v && p->uv && p->idx ? strap_picture(strap_look(look)) : NULL;
        if (!p->tex) {
            free(p->v), free(p->uv), free(p->idx);
            goto_done(12);
        }
        p->soft = SOFT_NONE;
        // (which way round a triangle's front is: as their own are)
        int way_ = 0;
        for (int t = 0; t < nt && t < 400; t++) {
            const B3Vert * a = who[tri[t][0]], * b = who[tri[t][1]], * c = who[tri[t][2]];
            float e1[3], e2[3], n[3];
            for (int k = 0; k < 3; k++)
                e1[k] = b->p[k] - a->p[k], e2[k] = c->p[k] - a->p[k];
            cross3(e1, e2, n);
            way_ += dot3(n, a->n) > 0 ? 1 : -1;
        }
        // (and which side of the strap is out: away from their middle, half way down the back. The axes may be a mirror's)
        const float (*c0)[3] = (const float (*)[3])C[STRAP_CHEST + 6], (*c1)[3] = (const float (*)[3])C[STRAP_CHEST + 7];
        float al_[3], ac[3], n[3], wa[3] = {0}, wc[3] = {0};
        for (int k = 0; k < 3; k++)
            al_[k] = c1[0][k] - c0[0][k], ac[k] = c0[1][k] - c0[0][k];
        for (int k = 0; k < 3; k++)
            for (int q = 0; q < 3; q++)
                wa[q] += al_[k] * A[k][q], wc[q] += ac[k] * A[k][q];
        cross3(wc, wa, n);
        st->out = dot3(n, A[2]) > 0 ? 1 : -1;
        float run = 0;
        for (int i = 0; i < STRAP_N; i++) {
            for (int k = 0; k < 4; k++) {
                B3Vert * v = &p->v[i * 4 + k];
                v->j[0] = 4, v->w[0] = 255, v->w[3] = 255;          // (told where they are in the chest's own place, every pose: strap_hang)
                v->uv[0] = p->uv[(i * 4 + k) * 2] = k & 1 ? 1 : 0, v->uv[1] = p->uv[(i * 4 + k) * 2 + 1] = run / 0.208f;
            }
            const int on = i - STRAP_HORN;
            run += on >= 0 && on < STRAP_ON - 1 ? sqrtf(strap_far(C[on][0], C[on + 1][0])) : 0.045f;
        }
        const bool turn = (way_ > 0) == (st->out > 0);
        for (int i = 0, t = 0; i < STRAP_N - 1; i++)
            for (int side = 0; side < 2; side++) {
                const int a = i * 4 + side * 2, b = a + 1, c = a + 4, d_ = a + 5;
                const int six[2][6] = {{a, b, c, b, d_, c}, {a, c, b, b, c, d_}};
                for (int k = 0; k < 6; k++)
                    p->idx[t * 3 + k] = (uint16_t)six[turn == (side == 0) ? 0 : 1][k];
                t += 2;
            }
        st->part = me->nparts++;
        me->total_v += p->vc;
        st->rest[0] = st->rest[1] = 0, st->t = -1e9;
    }
    ok = true;
done:
    if (getenv("GHV_STRAPLOG"))
        plat_log("strap %s: %s, %d corners of theirs, %d triangles, step %d", look, ok ? "on" : "none", nv, nt, step);
    #undef goto_done
    if (ok)
        m->strap = st;
    else
        free(st);
    free(x), free(who), free(to), free(tri), free(cut), free(way);
}

// where it is in this pose: written into its part's corners as the chest's, so what poses and lights the rest of them does it too
static void strap_hang(Band3D * m, const float (*M)[12], double stamp)
{
    struct Strap * st = m->strap;
    if (!st || st->part >= m->lod[0].nparts)
        return;
    float P[STRAP_N][2][3], inv[12];
    if (fabsf(M[4][0] * (M[4][5] * M[4][10] - M[4][6] * M[4][9]) - M[4][1] * (M[4][4] * M[4][10] - M[4][6] * M[4][8]) + M[4][2] * (M[4][4] * M[4][9] - M[4][5] * M[4][8])) < 1e-6f)
        return;
    aff_inv(M[4], inv);
    for (int i = 0; i < STRAP_ON; i++)
        for (int e = 0; e < 2; e++) {
            float * o = P[STRAP_HORN + i][e];
            o[0] = o[1] = o[2] = 0;
            for (int k = 0; k < 4; k++)
                if (st->on[i][e].w[k] > 0) {
                    float q[3];
                    xf(M[st->on[i][e].j[k]], st->on[i][e].p, q);
                    for (int c = 0; c < 3; c++)
                        o[c] += q[c] * st->on[i][e].w[k];
                }
        }
    const bool fresh = stamp < st->t || stamp - st->t > 0.5;
    float far_ = 0;
    for (int end = 0; end < 2; end++) {
        const int from = end ? STRAP_HORN + STRAP_ON - 1 : STRAP_HORN, many = end ? STRAP_TAIL : STRAP_HORN;
        float A[3], m0[3], d[3], w0[3], w1[3];
        xf(M[GUITAR_BODY], st->end[end], A);
        for (int c = 0; c < 3; c++)
            m0[c] = (P[from][0][c] + P[from][1][c]) / 2, w0[c] = (P[from][1][c] - P[from][0][c]) / 2, d[c] = A[c] - m0[c];
        const float l = unit3(d), wl = sqrtf(dot3(w0, w0)), al = dot3(w0, d);
        for (int c = 0; c < 3; c++)
            w1[c] = w0[c] - al * d[c];
        unit3(w1);
        if (st->rest[end] <= 0)
            st->rest[end] = l;
        // (as long as it's been lately: everybody's is let out to suit them)
        st->rest[end] += (l - st->rest[end]) * (fresh ? 1 : 0.004f);
        far_ = fmaxf(far_, l / fmaxf(st->rest[end], 0.05f));
        const float slack = fminf(0.10f * st->rest[end], fmaxf(0, st->rest[end] - l)), sag = sqrtf(0.375f * l * slack);
        for (int i = 1; i <= many; i++) {
            const float t = (float)i / many;
            for (int e = 0; e < 2; e++)
                for (int c = 0; c < 3; c++)
                    P[end ? from + i : from - i][e][c] = m0[c] + (A[c] - m0[c]) * t + (e ? 1 : -1) * (w0[c] * (1 - t) + w1[c] * wl * 0.72f * t) - (c == 1 ? 4 * sag * t * (1 - t) : 0);
        }
    }
    st->t = stamp;

    static int say = -1;
    if (say < 0)
        say = getenv("GHV_STRAPLOG") != NULL;
    if (say)
        fprintf(stderr, "straplen %s t%.3f horn %.3f tail %.3f stretch %.2f\n", m->name, stamp, st->rest[0], st->rest[1], far_);

    B3Vert * v = m->lod[0].parts[st->part].v;
    for (int i = 0; i < STRAP_N; i++) {
        const int a = i > 0 ? i - 1 : 0, b = i < STRAP_N - 1 ? i + 1 : i;
        float al[3], ac[3], n[3], o[3];
        for (int c = 0; c < 3; c++)
            al[c] = P[b][0][c] + P[b][1][c] - P[a][0][c] - P[a][1][c], ac[c] = P[i][1][c] - P[i][0][c];
        cross3(ac, al, n);
        if (unit3(n) < 1e-9f)
            n[1] = 1;
        for (int c = 0; c < 3; c++)
            n[c] *= st->out;
        // (the chest's own: turned back by it, unit long)
        for (int c = 0; c < 3; c++)
            o[c] = inv[c * 4] * n[0] + inv[c * 4 + 1] * n[1] + inv[c * 4 + 2] * n[2];
        unit3(o);
        for (int k = 0; k < 4; k++) {
            float q[3];
            for (int c = 0; c < 3; c++)
                q[c] = P[i][k & 1][c] + (k < 2 ? 0.001f : -0.001f) * n[c];
            xf(inv, q, v[i * 4 + k].p);
            for (int c = 0; c < 3; c++)
                v[i * 4 + k].n[c] = k < 2 ? o[c] : -o[c];
        }
    }
}
