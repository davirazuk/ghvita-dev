// ---- moves that were somebody's
// Sines on every joint made people of clockwork: everybody's hands on top of their heads, everybody's knees at the same half circle ("fix the crowd cause ther animations are weird as hell" -
// the user). What World Tour's singers and guitarists did in front of its cameras is on every device, the band's made of it: stretches of it that go round by themselves, on the beat and on the
// spot, become stances here - so anybody can do them at their own size, a little more or less of it than the next one, one's legs under another's arms. Read once, as a song's loaded, off the
// player's own copy (crowd3d_load); without them, the sines
enum { TAKE_KEYS = 12, TAKE_MOST = 16 };
enum { TK_PUMP, TK_PUMP_LOW, TK_CLAP_BIG, TK_CLAP_HIGH, TK_CLAP,                // arms
       TK_BANG, TK_BANG2, TK_BANG3, TK_BANG4, TK_HOP, TK_HOP2,                   // bodies: hard
       TK_GROOVE, TK_GROOVE2, TK_GROOVE3, TK_GROOVE4, TK_GROOVE5, TK_GROOVE6, TK_GROOVE7, TK_CALM, TK_CALM2, TK_CALM3, TK_CALM4, TAKES };

static const struct {
    const char * name;                  // the capture, as its songs have it (NULL: a performance, by its key)
    uint32_t key;
    uint8_t n, every;                   // so many marks in it, and how many beats from one to the next
    float at[6];                        // when they are (seconds): a clap, the top of a punch, or the beat it goes round on
    float up;                           // how much of its own stoop stays (a guitarist looks at his hands; people at a concert look at him)
} take_of[TAKES] = {
    [TK_PUMP] = {"s_sing02", 0, 3, 2, {2.77f, 3.50f, 4.27f}, 0.8f},
    [TK_PUMP_LOW] = {NULL, 0x36fdca6cu, 3, 2, {41.30f, 42.13f, 42.90f}, 0.8f},
    [TK_CLAP_BIG] = {"s_crazy_clap_grabmic_01", 0, 2, 2, {1.40f, 2.30f}, 0.8f},
    [TK_CLAP_HIGH] = {"gsb_s_clapjump01", 0, 5, 2, {1.93f, 2.60f, 3.30f, 4.03f, 4.70f}, 0.8f},
    [TK_CLAP] = {"s_crazy_armsapart_clapping_01", 0, 3, 1, {4.03f, 4.50f, 4.93f}, 0.8f},
    [TK_BANG] = {NULL, 0xd228274du, 2, 8, {36.0f, 40.8f}, 0.45f},
    [TK_BANG2] = {NULL, 0x96528107u, 2, 8, {40.0f, 44.0f}, 0.45f},
    [TK_BANG3] = {NULL, 0xa8e8742du, 2, 16, {6.0f, 14.0f}, 0.45f},
    [TK_BANG4] = {NULL, 0x61a7e829u, 2, 8, {14.4f, 19.2f}, 0.55f},
    [TK_HOP] = {NULL, 0xd228274du, 2, 16, {2.4f, 12.0f}, 0.35f},
    [TK_HOP2] = {NULL, 0x645f11feu, 2, 4, {2.4f, 4.8f}, 0.35f},
    [TK_GROOVE] = {NULL, 0x1dffa8a5u, 2, 8, {4.0f, 8.0f}, 0.2f},
    [TK_GROOVE2] = {NULL, 0xcf4ae68eu, 2, 8, {28.8f, 32.0f}, 0.6f},
    [TK_GROOVE3] = {NULL, 0x119cbd67u, 2, 8, {50.0f, 54.0f}, 0.3f},
    [TK_GROOVE4] = {NULL, 0x65165fc9u, 2, 8, {6.4f, 9.6f}, 0.3f},
    [TK_GROOVE5] = {NULL, 0x36af2982u, 2, 8, {26.4f, 31.2f}, 0.3f},
    [TK_GROOVE6] = {NULL, 0x43a17a71u, 2, 8, {4.8f, 8.0f}, 0.6f},
    [TK_GROOVE7] = {"s_areyou_headbang01", 0, 2, 8, {14.89f, 18.73f}, 0.6f},
    [TK_CALM] = {"g_attached01", 0, 2, 16, {23.29f, 29.37f}, 0.3f},
    [TK_CALM2] = {"gs_s_freak_leash_04", 0, 2, 16, {9.45f, 18.73f}, 0.6f},
    [TK_CALM3] = {NULL, 0xad032cceu, 2, 16, {28.8f, 35.2f}, 0.3f},
    [TK_CALM4] = {NULL, 0xcf4ae68eu, 2, 16, {4.8f, 11.2f}, 0.6f},
};

typedef struct {
    Stance key[TAKE_MOST * TAKE_KEYS], mean;
    int beats;                          // it goes round after these (0: not here)
    float beat;                         // how long one was (seconds)
    float pace;                         // the song's beats to one of its own: 1, 2 for a slow one, a half for a fast
} Take;
static Take * take_;                    // (a megabyte: only where the crowd's of people)

enum { STANCE_N = sizeof(Stance) / sizeof(float) };

static void stance_mix(Stance * a, const Stance * b, float k)
{
    float * x = (float *)a;
    const float * y = (const float *)b;
    for (int i = 0; i < STANCE_N; i++)
        x[i] += (y[i] - x[i]) * k;
}

// bent, round, over: what m3_rot made a turn of
static void m3_angles(const float m[9], float o[3])
{
    const float x = m[5] < -1 ? -1 : m[5] > 1 ? 1 : m[5];
    o[0] = asinf(x), o[1] = atan2f(m[2], m[8]), o[2] = atan2f(m[3], m[4]);
}

// a moment of a capture as a stance. from: which way they face on the whole and where they stand; rest: them with their arms out, as they're modelled
static void stance_from(const DiscJoints * J, const DiscJoints * rest, const float from[3], Stance * s)
{
    memset(s, 0, sizeof(*s));
    // into the crowd's own axes: they face down -z, their left at -x
    const float c = cosf(from[0]), n = sinf(from[0]);
    float at[MJ_COUNT][3], r0[MJ_COUNT][3], T[MJ_COUNT][9];
    for (int k = 0; k < MJ_COUNT; k++) {
        const float x = J->at[k][0] - from[1], z = J->at[k][2] - from[2];
        at[k][0] = -(c * x + n * z), at[k][1] = J->at[k][1], at[k][2] = -(-n * x + c * z);
        r0[k][0] = -rest->at[k][0], r0[k][1] = rest->at[k][1], r0[k][2] = -rest->at[k][2];
        const float Y[9] = {c, 0, n, 0, 1, 0, -n, 0, c};
        float Q[9];
        m3_mul(Y, J->turn[k], Q);
        for (int i = 0; i < 9; i++)
            T[k][i] = Q[i] * ((i / 3 == 1) == (i % 3 == 1) ? 1 : -1);          // (half a turn about the upright, both sides of it)
    }
    float e[3], M[9];
    s->root[0] = at[MJ_PELVIS][0], s->root[1] = at[MJ_PELVIS][1] - r0[MJ_PELVIS][1], s->root[2] = -at[MJ_PELVIS][2];
    m3_angles(T[MJ_PELVIS], e);
    s->lean = e[0], s->turn = e[1], s->tip = e[2];
    #define ACROSS(a, b) do { for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) M[i * 3 + j] = (a)[i] * (b)[j] + (a)[3 + i] * (b)[3 + j] + (a)[6 + i] * (b)[6 + j]; } while (0)
    ACROSS(T[MJ_PELVIS], T[MJ_CHEST]);
    m3_angles(M, e);
    s->bend = e[0], s->twist = e[1], s->side = e[2];
    ACROSS(T[MJ_CHEST], T[MJ_HEAD]);
    m3_angles(M, e);
    s->nod = e[0], s->look = e[1], s->cock = e[2];
    #undef ACROSS
    float mid[3], v[3];
    for (int k = 0; k < 3; k++)
        v[k] = (r0[MJ_SHOULDER][k] + r0[MJ_SHOULDER + 1][k]) / 2 - r0[MJ_CHEST][k];
    m3_v(T[MJ_CHEST], v, mid);
    for (int k = 0; k < 3; k++)
        mid[k] += at[MJ_CHEST][k];
    for (int h = 0; h < 2; h++) {
        const float sg = h ? 1 : -1, * S = at[MJ_SHOULDER + h], * E = at[MJ_ELBOW + h], * W = at[MJ_WRIST + h];
        float a[3], b[3], u[3], d[3], o[3], len;       // (v: from between the shoulders)
        for (int k = 0; k < 3; k++)
            a[k] = r0[MJ_ELBOW + h][k] - r0[MJ_SHOULDER + h][k], b[k] = r0[MJ_WRIST + h][k] - r0[MJ_ELBOW + h][k], v[k] = W[k] - mid[k], u[k] = W[k] - S[k], d[k] = E[k] - S[k];
        len = v3_unit(a) + v3_unit(b);
        // (by the upright: these arms are other backs' too)
        s->hand[h][0] = sg * v[0] / len, s->hand[h][1] = v[1] / len, s->hand[h][2] = -v[2] / len, s->up[h] = 1;
        // the elbow, off the line from the shoulder to the hand (an arm that's nearly straight hasn't a say: out and down then)
        v3_unit(u);
        const float du = v3_dot(d, u);
        for (int k = 0; k < 3; k++)
            d[k] -= u[k] * du;
        const float off = v3_unit(d), w = off > 0.09f ? 1 : off / 0.09f;
        s->pole[h][0] = sg * d[0] * w + 0.68f * (1 - w), s->pole[h][1] = d[1] * w - 0.38f * (1 - w), s->pole[h][2] = d[2] * w + 0.32f * (1 - w);
        const float pn[3] = {-sg * 0.70710678f, -0.70710678f, 0};
        m3_v(T[MJ_WRIST + h], pn, o);
        s->palm[h][0] = sg * o[0], s->palm[h][1] = o[1], s->palm[h][2] = -o[2];
        const float * A = at[MJ_ANKLE + h], * A0 = r0[MJ_ANKLE + h];
        s->step[h][0] = sg * (A[0] - A0[0]), s->step[h][1] = -(A[2] - A0[2]), s->lift[h] = A[1] - A0[1];
        m3_angles(T[MJ_ANKLE + h], e);
        s->heel[h] = e[0];
    }
}

static bool take_make(int which, Take * t)
{
    DiscMove * m = disc_move_open("vocalist_ozzy", take_of[which].name, take_of[which].key);
    if (!m)
        return false;
    const float * mark = take_of[which].at;
    const int gaps = take_of[which].n - 1, every = take_of[which].every, beats = gaps * every, n = beats * TAKE_KEYS;
    const float from = mark[0], len = mark[gaps] - from;
    DiscJoints rest, J;
    disc_move_rest(m, &rest);
    if (beats > TAKE_MOST || disc_move_long(m, NULL, NULL) < mark[gaps] - 0.05f) {
        disc_move_close(m);
        return false;
    }
    // which way they face on the whole, and where they stand
    float f[2] = {0, 0}, place[3] = {0, 0, 0};
    for (int i = 0; i < 32; i++) {
        disc_move_at(m, from + len * (i + 0.5f) / 32, &J);
        const float x = J.at[MJ_SHOULDER][0] - J.at[MJ_SHOULDER + 1][0], z = J.at[MJ_SHOULDER][2] - J.at[MJ_SHOULDER + 1][2], l = 1 / sqrtf(x * x + z * z + 1e-6f);
        f[0] += x * l, f[1] += z * l, place[1] += J.at[MJ_PELVIS][0] / 32, place[2] += J.at[MJ_PELVIS][2] / 32;
    }
    place[0] = atan2f(f[1], f[0]);
    // the last quarter of it goes over into what came before its start: it comes round without a step
    const int over = n / 4;
    float low = 1e9f;
    for (int i = 0; i < n; i++) {
        const int g = i / (every * TAKE_KEYS);
        const float at = mark[g] + (mark[g + 1] - mark[g]) * (i - g * every * TAKE_KEYS) / (float)(every * TAKE_KEYS);
        disc_move_at(m, at, &J);
        stance_from(&J, &rest, place, &t->key[i]);
        if (i >= n - over && at - len > 0) {
            Stance q;
            float k = (i - (n - over) + 0.5f) / over;
            k = k * k * (3 - 2 * k);
            disc_move_at(m, at - len, &J);
            stance_from(&J, &rest, place, &q);
            stance_mix(&t->key[i], &q, k);
        }
        low = fminf(low, fminf(t->key[i].lift[0], t->key[i].lift[1]));
    }
    disc_move_close(m);
    float * mean = (float *)&t->mean;
    memset(mean, 0, sizeof(Stance));
    for (int i = 0; i < n; i++) {
        t->key[i].lift[0] -= low, t->key[i].lift[1] -= low, t->key[i].root[1] -= low;
        for (int j = 0; j < STANCE_N; j++)
            mean[j] += ((const float *)&t->key[i])[j] / n;
    }
    t->beats = beats, t->beat = len / beats, t->pace = 1;
#ifndef __vita__
    if (getenv("GHV_CROWDLOG"))
        fprintf(stderr, "take %d: %d beats of %.2f s, lowest %.3f; mean root %.2f lean %.2f bend %.2f nod %.2f turn %.2f twist %.2f look %.2f; hands %.2f %.2f %.2f | %.2f %.2f %.2f\n", which, beats, t->beat, low,
                t->mean.root[1], t->mean.lean, t->mean.bend, t->mean.nod, t->mean.turn, t->mean.twist, t->mean.look, t->mean.hand[0][0], t->mean.hand[0][1], t->mean.hand[0][2], t->mean.hand[1][0],
                t->mean.hand[1][1], t->mean.hand[1][2]);
#endif
    return true;
}

static void takes_make(void)
{
    if (take_ || !(take_ = calloc(TAKES, sizeof(Take))))
        return;
    const uint64_t t0 = plat_now_us();
    int have = 0;
    for (int i = 0; i < TAKES; i++)
        have += take_make(i, &take_[i]);
    plat_log("crowd3d: %d of %d of their moves from captures (%.0f ms)", have, TAKES, (plat_now_us() - t0) / 1e3);
}

// how fast each goes in this song: on its beat, or on every other one, or twice to it - whichever's nearest to how it was done
static void takes_pace(float beat_len, bool anew)
{
    for (int i = 0; take_ && i < TAKES; i++) {
        Take * t = &take_[i];
        if (!t->beats || beat_len <= 0.05f)
            continue;
        const float rate = beat_len * t->pace / t->beat, most = anew ? 1.42f : 1.7f;        // (how slow it is now; not back and forth at an edge)
        if (rate > most && t->pace > 0.5f)
            t->pace *= 0.5f;
        else if (rate < 1 / most && t->pace < 2)
            t->pace *= 2;
    }
}

// a take at a beat of the song's: between its keys on a curve
static void take_at(const Take * t, double beat, int off, Stance * s)
{
    const int n = t->beats * TAKE_KEYS;
    double x = (beat / t->pace + off) * TAKE_KEYS;
    x -= floor(x / n) * n;
    const int i = (int)x % n;
    const float f = (float)(x - floor(x)), f2 = f * f, f3 = f2 * f;
    const float w[4] = {(-f3 + 2 * f2 - f) * 0.5f, (3 * f3 - 5 * f2 + 2) * 0.5f, (-3 * f3 + 4 * f2 + f) * 0.5f, (f3 - f2) * 0.5f};
    const float * k[4];
    for (int q = 0; q < 4; q++)
        k[q] = (const float *)&t->key[(i + q - 1 + n) % n];
    float * o = (float *)s;
    for (int j = 0; j < STANCE_N; j++)
        o[j] = k[0][j] * w[0] + k[1][j] * w[1] + k[2][j] * w[2] + k[3][j] * w[3];
}

// left for right
static void stance_flip(Stance * s)
{
    s->root[0] = -s->root[0], s->turn = -s->turn, s->tip = -s->tip, s->side = -s->side, s->twist = -s->twist, s->look = -s->look, s->cock = -s->cock;
    #define SWAP(a) do { __typeof__((a)[0]) q_; memcpy(&q_, &(a)[0], sizeof(q_)); memcpy(&(a)[0], &(a)[1], sizeof(q_)); memcpy(&(a)[1], &q_, sizeof(q_)); } while (0)
    SWAP(s->hand); SWAP(s->up); SWAP(s->pole); SWAP(s->palm); SWAP(s->step); SWAP(s->lift); SWAP(s->heel); SWAP(s->out); SWAP(s->curl); SWAP(s->shrug);
    #undef SWAP
}

// somebody's body from a take (legs, hips, back and head): am of what it does, about how they stand
static void body_from(const Take * t, int which, double b, uint32_t h, float am, Stance * s)
{
    Stance q;
    const Stance * m = &t->mean;
    take_at(t, b, (int)(h >> 9) % t->beats & ~1, &q);
    const float up = take_of[which].up;
    #define OFF(f, keep) (m->f * (keep) + (q.f - m->f) * am)
    Stance o = *s;
    for (int k = 0; k < 3; k++)
        o.root[k] = OFF(root[k], k == 1 ? 1 : 0);
    // (their knees as they bent, whatever they do less of: feet stay where they stood)
    o.turn = OFF(turn, 0.6f), o.lean = OFF(lean, up), o.tip = OFF(tip, 0.7f), o.bend = OFF(bend, up), o.side = OFF(side, 0.7f), o.twist = OFF(twist, 0.4f);
    o.nod = OFF(nod, up) - 0.06f, o.look = OFF(look, 0.3f), o.cock = OFF(cock, 0.7f);
    for (int k = 0; k < 2; k++) {
        o.step[k][0] = m->step[k][0] * 0.55f + (q.step[k][0] - m->step[k][0]) * am, o.step[k][1] = m->step[k][1] * 0.75f + (q.step[k][1] - m->step[k][1]) * am;
        o.lift[k] = q.lift[k] * am, o.heel[k] = q.heel[k];
    }
    #undef OFF
    if (h & 64)
        stance_flip(&o);
    // (the arms are whoever's called)
    s->turn = o.turn, s->lean = o.lean, s->tip = o.tip, s->bend = o.bend, s->side = o.side, s->twist = o.twist, s->nod = o.nod, s->look = o.look, s->cock = o.cock;
    memcpy(s->root, o.root, sizeof(s->root)), memcpy(s->step, o.step, sizeof(s->step)), memcpy(s->lift, o.lift, sizeof(s->lift)), memcpy(s->heel, o.heel, sizeof(s->heel));
}

// their arms from one (left: with the left hand what it did with the right; high: held that much higher, in arm's lengths)
static void arms_from(const Take * t, double b, bool left, float high, Stance * s)
{
    Stance q;
    take_at(t, b, 0, &q);
    if (left)
        stance_flip(&q);
    memcpy(s->hand, q.hand, sizeof(s->hand)), memcpy(s->pole, q.pole, sizeof(s->pole)), memcpy(s->palm, q.palm, sizeof(s->palm)), memcpy(s->up, q.up, sizeof(s->up));
    s->hand[0][1] += high, s->hand[1][1] += high;
    memset(s->shrug, 0, sizeof(s->shrug));
}

// Somebody at a beat (b: their own, a little off the band's; wide: that within 64): what they're at, and what their body's doing under it. h: who they are
static void stance_of(int move, double b, float wide, const float r[4], uint32_t h, int side, float go, Stance * s)
{
    stance_own(move, wide, r, side, go, s);
    if (!take_)
        return;
    static const int8_t hard[4] = {TK_BANG, TK_BANG2, TK_BANG3, TK_BANG4}, hops[2] = {TK_HOP, TK_HOP2},
                        groove[7] = {TK_GROOVE, TK_GROOVE2, TK_GROOVE3, TK_GROOVE4, TK_GROOVE5, TK_GROOVE6, TK_GROOVE7}, calm[4] = {TK_CALM, TK_CALM2, TK_CALM3, TK_CALM4};
    const uint32_t g = h >> 4;
    int body = -1;
    float am = (0.75f + 0.5f * r[1]) * (0.55f + 0.45f * go);
    const float hop = s->hop, toes = s->toes, sway = s->root[0], over = s->side;
    switch (move) {
    case MV_NOD: case MV_SWAY: case MV_CLAP: case MV_CLAP_UP: case MV_VEE: case MV_REACH:
        body = groove[g % 7];
        break;
    case MV_FIST: case MV_HORNS:
        body = g % 5 < 2 ? hard[g % 4] : groove[g % 7], am *= g % 5 < 2 ? 0.6f : 1.1f;
        break;
    case MV_BANG:
        body = hard[g % 4], am *= 1.1f;
        break;
    case MV_JUMP:
        body = g % 3 ? groove[g % 7] : hops[g % 2];
        break;
    default:
        body = calm[g % 4];
        break;
    }
    if (body >= 0 && take_[body].beats)
        body_from(&take_[body], body, b, g, am, s);
    // their arms: a fist's, horns', a clap's, as they were done
    const bool left = !side;
    int arms = -1;
    if (move == MV_FIST || move == MV_HORNS)
        arms = g % 4 == 3 ? TK_PUMP_LOW : TK_PUMP;
    else if (move == MV_CLAP_UP)
        arms = g % 3 == 0 ? TK_CLAP_BIG : TK_CLAP_HIGH;
    else if (move == MV_CLAP)
        arms = TK_CLAP;
    if (arms >= 0 && take_[arms].beats) {
        float own[2][3];
        memcpy(own, s->hand, sizeof(own));
        const float other[4] = {s->pole[!side][0], s->pole[!side][1], s->pole[!side][2], 0};
        arms_from(&take_[arms], b, left, move == MV_CLAP ? -0.06f + 0.12f * r[2] : 0.04f + 0.16f * r[2], s);
        if (move == MV_FIST || move == MV_HORNS) {
            // (the hand that held a microphone: at their side, or a belt)
            memcpy(s->hand[!side], own[!side], sizeof(own[0]));
            memcpy(s->pole[!side], other, sizeof(own[0]));
            s->up[!side] = 0;
        }
    }
    if (move == MV_JUMP)
        s->hop = hop, s->toes = toes, s->root[1] = s->root[1] * 0.5f - 0.02f;
    else if (move == MV_WAVE || move == MV_PHONE)
        s->root[0] += sway, s->side += over;
}

#ifndef __vita__
// tests (GHV_STANCEDUMP=file): every move by six people, four beats of it, as joints: for the kit's eyes
static void stances_dump(const char * path, float beat_len)
{
    FILE * f = fopen(path, "wb");
    takes_pace(beat_len, true);
    for (int mv = 0; mv < MOVES && f; mv++)
        for (int who = 0; who < 6; who++)
            for (int i = 0; i < 48; i++) {
                const uint32_t h = (uint32_t)(who * 7919 + 17) * 2654435761u;
                const float r[4] = {(h >> 3 & 255) / 255.0f, (h >> 11 & 255) / 255.0f, (h >> 19 & 255) / 255.0f, (h >> 7 & 255) / 255.0f};
                Stance s;
                static float pal[PBONES * 12];
                float hands[2][3], o[18][3];
                const Joints * J = &joints_of[who & 1];
                stance_of(mv, i / 12.0, i / 12.0f, r, h, r[0] > 0.32f, 1, &s);
                stance_pose(J, &s, pal, hands);
                const float * j[4] = {J->pelvis, J->spine, J->chest, J->head};
                static const int b4[4] = {P_PELVIS, P_SPINE, P_CHEST, P_HEAD};
                int n = 0;
                #define PUT(bone, q, x) do { const float * m_ = pal + (bone) * 12, v_[3] = {(q)[0] * (x), (q)[1], (q)[2]}; for (int c_ = 0; c_ < 3; c_++) \
                    { o[n][c_] = m_[c_ * 4] * v_[0] + m_[c_ * 4 + 1] * v_[1] + m_[c_ * 4 + 2] * v_[2] + m_[c_ * 4 + 3]; } \
                    n++; } while (0)
                for (int k = 0; k < 4; k++)
                    PUT(b4[k], j[k], 1);
                static const int lb[7] = {S_UPPER, S_FORE, S_HAND, S_THIGH, S_SHIN, S_FOOT, S_TOE};
                const float * lj[7] = {J->shoulder, J->elbow, J->wrist, J->hip, J->knee, J->ankle, J->toe};
                for (int k = 0; k < 7; k++)
                    for (int h_ = 0; h_ < 2; h_++)
                        PUT(P_SIDE + h_ * S_N + lb[k], lj[k], h_ ? -1 : 1);
                #undef PUT
                fwrite(o, sizeof(o), 1, f);
            }
    if (f)
        fclose(f);
}
#endif
