// Rounder people. World Tour's bodies have a dozen corners round an arm, and close by, on a big screen, a shoulder, a chin or a boot is made of straight lines. Once, as they load: where the line between two
// corners should be an arc - the surface at its ends faces two ways - there's a corner in the middle of it, out on the arc (a PN triangle's edge), and the triangles on both sides are cut there. How far out is
// worked out from where the two ends are and nothing else, whoever's part they're of, so what met still meets. GHV_NOROUND=1: as they were; GHV_ROUNDLOG=1 says how many
static inline unsigned round_key(const float * p)
{
    return (unsigned)(int)lrintf(p[0] * 4000) * 73856093u ^ (unsigned)(int)lrintf(p[1] * 4000) * 19349663u ^ (unsigned)(int)lrintf(p[2] * 4000) * 83492791u;
}

enum { RND_HASH = 1 << 16 };

// how far the middle of an arc from a to b (facing na and nb) is off the straight line, as a vector; 0 for a hollow (rounded in, it had what's under it through it)
static float round_out(const float * a, const float * b, const float * na, const float * nb, float out[3])
{
    float wa = 0, wb = 0, l = 0;
    for (int c = 0; c < 3; c++)
        wa += (b[c] - a[c]) * na[c], wb += (a[c] - b[c]) * nb[c];
    for (int c = 0; c < 3; c++)
        out[c] = -(wa * na[c] + wb * nb[c]) * 0.125f, l += out[c] * out[c];
    return wa < 0 && wb < 0 ? sqrtf(l) : 0;
}

// a corner between two: half each, and out by o. Its bones are the three that hold the two of them most
static void round_mid(const B3Vert * a, const B3Vert * b, const float o[3], B3Vert * v)
{
    float nl = 0;
    for (int c = 0; c < 3; c++)
        v->p[c] = (a->p[c] + b->p[c]) * 0.5f + o[c], v->n[c] = a->n[c] + b->n[c], nl += v->n[c] * v->n[c];
    nl = nl > 1e-8f ? 1 / sqrtf(nl) : 0;
    for (int c = 0; c < 3; c++)
        v->n[c] = nl > 0 ? v->n[c] * nl : a->n[c];
    v->uv[0] = (a->uv[0] + b->uv[0]) * 0.5f, v->uv[1] = (a->uv[1] + b->uv[1]) * 0.5f;
    int bone[6], n = 0;
    float w[6];
    for (int s = 0; s < 2; s++) {
        const B3Vert * q = s ? b : a;
        const float by[3] = {255.0f - q->w[1] - q->w[2], q->w[1], q->w[2]};
        for (int k = 0; k < 3; k++) {
            if (by[k] <= 0)
                continue;
            int at = 0;
            while (at < n && bone[at] != q->j[k])
                at++;
            if (at == n)
                bone[n] = q->j[k], w[n++] = 0;
            w[at] += by[k] * 0.5f;
        }
    }
    for (int i = 1; i < n; i++)             // (the most first; as many are in the order of their numbers, whichever end came first)
        for (int k = i; k > 0 && (w[k] > w[k - 1] + 0.01f || (fabsf(w[k] - w[k - 1]) <= 0.01f && bone[k] < bone[k - 1])); k--) {
            const int t = bone[k];
            const float u = w[k];
            bone[k] = bone[k - 1], w[k] = w[k - 1], bone[k - 1] = t, w[k - 1] = u;
        }
    const float all = w[0] + (n > 1 ? w[1] : 0) + (n > 2 ? w[2] : 0);
    v->j[0] = (uint8_t)bone[0], v->j[1] = (uint8_t)(n > 1 ? bone[1] : bone[0]), v->j[2] = (uint8_t)(n > 2 ? bone[2] : bone[0]), v->j[3] = 0;
    v->w[1] = (uint8_t)(n > 1 ? w[1] * 255 / all + 0.5f : 0), v->w[2] = (uint8_t)(n > 2 ? w[2] * 255 / all + 0.5f : 0);
    v->w[0] = (uint8_t)(255 - v->w[1] - v->w[2]);
    v->w[3] = (uint8_t)((a->w[3] + b->w[3] + 1) / 2);
}

typedef struct { int a, b, mid; } RoundCut;         // (the two corners' numbers, the lower first; the one between them)

static int round_find(const RoundCut * cut, const int * table, int a, int b)
{
    const int lo = a < b ? a : b, hi = a < b ? b : a;
    unsigned h = ((unsigned)lo * 2654435761u ^ (unsigned)hi * 40503u) >> 7 & (RND_HASH - 1);
    while (table[h] >= 0) {
        if (cut[table[h]].a == lo && cut[table[h]].b == hi)
            return cut[table[h]].mid;
        h = (h + 1) & (RND_HASH - 1);
    }
    return -1;
}

// a list of triangles cut where its edges are
static uint16_t * round_list(const uint16_t * idx, int tc, const RoundCut * cut, const int * table, int * out)
{
    uint16_t * o = malloc((size_t)tc * 4 * 6 + 6);
    int n = 0;
    for (int t = 0; t < tc && o; t++) {
        const int q[3] = {idx[t * 3], idx[t * 3 + 1], idx[t * 3 + 2]};
        const int m[3] = {round_find(cut, table, q[0], q[1]), round_find(cut, table, q[1], q[2]), round_find(cut, table, q[2], q[0])};
        const int many = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
#define TRI(A, B, C) (o[n++] = (uint16_t)(A), o[n++] = (uint16_t)(B), o[n++] = (uint16_t)(C))
        if (!many)
            TRI(q[0], q[1], q[2]);
        else if (many == 3)
            TRI(q[0], m[0], m[2]), TRI(m[0], q[1], m[1]), TRI(m[2], m[1], q[2]), TRI(m[0], m[1], m[2]);
        else {
            // (turned about so the one that's cut, or the one that isn't, is the first)
            int r = 0;
            while (many == 1 ? m[r] < 0 : m[r] >= 0)
                r++;
            const int a = q[r], b = q[(r + 1) % 3], c = q[(r + 2) % 3];
            if (many == 1)
                TRI(a, m[r], c), TRI(m[r], b, c);
            else {
                const int bc = m[(r + 1) % 3], ca = m[(r + 2) % 3];
                TRI(c, ca, bc), TRI(a, b, bc), TRI(a, bc, ca);
            }
        }
#undef TRI
    }
    *out = n / 3;
    return o;
}

// (a guitar and a mic are what they are: the hands, the strings and the strap are all put on them by their own corners)
static inline bool round_body(const B3Vert * v)
{
    return v->j[0] < 112 || v->j[0] >= 128;
}

// What lies over what: skin under leggings, shorts under a kilt. Rounded out, the one underneath came through the one on top, whose corners aren't where its own are. So each place looks out along the way it
// faces, two centimetres: with something over it there, it's left as it is. (It can't be seen)
typedef struct { const float * a, * b, * c; float n[3], mid[3], r2; int next; short cell[3]; } RoundTri;
enum { RND_CELLS = 1 << 14 };
#define RND_CELL 0.034f

static inline int round_cell(int x, int y, int z)
{
    return (int)(((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) & (RND_CELLS - 1));
}

static bool round_under(const int * head, const RoundTri * tri, const float * p, const float * f)
{
    const float from = 0.0006f, to = 0.021f;
    int a[3], b[3];
    for (int c = 0; c < 3; c++) {
        const float e0 = p[c] + f[c] * from, e1 = p[c] + f[c] * to;
        a[c] = (int)floorf(fminf(e0, e1) / RND_CELL), b[c] = (int)floorf(fmaxf(e0, e1) / RND_CELL);
    }
    for (int x = a[0]; x <= b[0]; x++)
        for (int y = a[1]; y <= b[1]; y++)
            for (int z = a[2]; z <= b[2]; z++)
                for (int e = head[round_cell(x, y, z)]; e >= 0; e = tri[e].next) {
                    const RoundTri * t = &tri[e];
                    if (t->cell[0] != x || t->cell[1] != y || t->cell[2] != z || t->n[0] * f[0] + t->n[1] * f[1] + t->n[2] * f[2] < 0.3f)
                        continue;
                    const float v[3] = {t->mid[0] - p[0], t->mid[1] - p[1], t->mid[2] - p[2]}, on = v[0] * f[0] + v[1] * f[1] + v[2] * f[2];
                    if (v[0] * v[0] + v[1] * v[1] + v[2] * v[2] - on * on <= t->r2 && seg_tri(p, f, from, to, t->a, t->b, t->c))
                        return true;
                }
    return false;
}

// how many triangles a line between two places is a side of: two, or it's the edge of a sheet, that may only lie against its neighbour's (rounded, it came away from it)
enum { RND_EDGES = 1 << 17 };
typedef struct { int a, b; uint8_t n; bool hard; float f[3]; } RoundEdge;         // (hard: its two sides face well apart. A hoop, a rim)

static RoundEdge * round_side(RoundEdge * edge, int a, int b)
{
    const int lo = a < b ? a : b, hi = a < b ? b : a;
    unsigned h = ((unsigned)lo * 2654435761u ^ (unsigned)hi * 2246822519u) >> 11 & (RND_EDGES - 1);
    while (edge[h].n && (edge[h].a != lo || edge[h].b != hi))
        h = (h + 1) & (RND_EDGES - 1);
    edge[h].a = lo, edge[h].b = hi;
    return &edge[h];
}

static inline bool round_kit(const B3Vert * v)
{
    return v->j[0] >= 128;              // (a drummer's kit, its cymbals with it)
}

// a rim goes round as its neighbours along it say: how far out the middle of one piece of it is, by the way it comes in and the way it goes on. turn: each place's two neighbours on its rim
static float round_rim(const float * const * at, const int (*turn)[2], int a, int b, float out[3])
{
    const int pa = turn[a][0] == b ? turn[a][1] : turn[a][1] == b ? turn[a][0] : -1, nb = turn[b][0] == a ? turn[b][1] : turn[b][1] == a ? turn[b][0] : -1;
    if (pa < 0 || nb < 0 || pa == nb)
        return 0;
    float ta[3], tb[3], la = 0, lb = 0, l = 0, far = 0, d[3], on = 0;
    for (int c = 0; c < 3; c++)
        d[c] = at[b][c] - at[a][c], ta[c] = at[b][c] - at[pa][c], tb[c] = at[nb][c] - at[a][c], la += ta[c] * ta[c], lb += tb[c] * tb[c], l += d[c] * d[c];
    la = sqrtf(la), lb = sqrtf(lb), l = sqrtf(l);
    if (la < 1e-5f || lb < 1e-5f || l < 1e-5f)
        return 0;
    for (int c = 0; c < 3; c++)
        on += ta[c] * tb[c] / (la * lb);
    if (on < 0.44f)
        return 0;
    for (int c = 0; c < 3; c++)
        out[c] = (ta[c] / la - tb[c] / lb) * l * 0.125f, far += out[c] * out[c];
    return sqrtf(far);
}

static bool round_takes(const B3Part * p)
{
    if (OWN_VC(p) > 0 && p->tc > 0 && round_kit(&p->v[0]))
        return p->vc < 40000;
    return p->vc > 0 && p->tc > 0 && p->mat.kind != 3 && p->mat.kind != 4 && !p->metal && OWN_VC(p) > 0 && p->vc < 40000;
}

// a line between two corners that can be an arc: both on somebody, and no more than sixty-odd degrees of it (a spike's side, from its foot to its point, swelled into a leaf)
static bool round_edge(const B3Part * p, int a, int b, const float * fa, const float * fb)
{
    return round_body(&p->v[a]) && round_body(&p->v[b]) && round_kit(&p->v[a]) == round_kit(&p->v[b]) && fa[0] * fb[0] + fa[1] * fb[1] + fa[2] * fb[2] > 0.44f;
}

// which arc a line's on and how far out its middle is (s): a rim's, by the rim, the surface's by its faces. False: it's on none, or it's the edge of a sheet. a, b: its two corners in the part, qa, qb their places
static bool round_way(RoundEdge * edge, const int (*turn)[2], const float * const * at, float (*face)[3], const B3Part * p, int a, int b, int qa, int qb, float o[3], float * s)
{
    const RoundEdge * e = round_side(edge, qa, qb);
    if (turn && round_kit(&p->v[a]) && round_kit(&p->v[b]) && (e->hard || e->n == 1)) {
        *s = turn[qa][0] >= 0 && turn[qb][0] >= 0 ? round_rim(at, turn, qa, qb, o) : 0;
        return *s > 0;
    }
    if (e->n != 2 || !round_edge(p, a, b, face[qa], face[qb]))
        return false;
    *s = round_out(p->v[a].p, p->v[b].p, face[qa], face[qb], o);
    return true;
}

static void round_parts(B3Mesh * me, const char * name)
{
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOROUND") != NULL;
    int all = 0, added = 0;
    for (int i = 0; i < me->nparts; i++)
        all += me->parts[i].vc;
    if (off || all <= 0 || all > 40000)
        return;
    const double t0 = real_us();
    // which way the surface faces at each place, all the parts that meet there together
    int * head = malloc(RND_HASH * sizeof(int)), * next = malloc((size_t)all * sizeof(int)), * table = malloc(RND_HASH * sizeof(int));
    float (*face)[3] = malloc((size_t)all * 12);
    int * same = malloc((size_t)all * sizeof(int));
    const float ** at = malloc((size_t)all * sizeof(*at));
    int * cells = malloc(RND_CELLS * sizeof(int)), ntri = 0, room3 = 0;
    RoundTri * tri = NULL;
    uint8_t * under = calloc((size_t)all, 1);
    RoundEdge * edge = calloc(RND_EDGES, sizeof(*edge));
    B3Vert ** gone = malloc((size_t)(me->nparts + 1) * sizeof(*gone));       // (the corners there were: looked at to the end)
    int ngone = 0, (*turn)[2] = NULL;
    if (!head || !next || !table || !face || !same || !at || !cells || !under || !edge || !gone)
        goto out;
    memset(head, -1, RND_HASH * sizeof(int));
    for (int i = 0, w = 0; i < me->nparts; i++)
        for (int k = 0; k < me->parts[i].vc; k++, w++) {
            const B3Vert * v = &me->parts[i].v[k];
            const unsigned h = round_key(v->p) & (RND_HASH - 1);
            int q = head[h];
            while (q >= 0 && (fabsf(at[q][0] - v->p[0]) > 2e-4f || fabsf(at[q][1] - v->p[1]) > 2e-4f || fabsf(at[q][2] - v->p[2]) > 2e-4f))
                q = next[q];
            at[w] = v->p;
            if (q < 0)
                next[w] = head[h], head[h] = w, same[w] = w, memcpy(face[w], v->n, 12);
            else {
                same[w] = q;
                for (int c = 0; c < 3; c++)
                    face[q][c] += v->n[c];
            }
        }
    for (int w = 0; w < all; w++)
        if (same[w] == w) {
            const float l = sqrtf(face[w][0] * face[w][0] + face[w][1] * face[w][1] + face[w][2] * face[w][2]);
            for (int c = 0; c < 3; c++)
                face[w][c] = l > 0.2f ? face[w][c] / l : 0;         // (two sides of one sheet: no way out of it)
        }
    memset(cells, -1, RND_CELLS * sizeof(int));
    for (int i = 0; i < me->nparts; i++) {
        const B3Part * p = &me->parts[i];
        for (int t = 0; p->mat.kind != 3 && p->soft != SOFT_ALL && t < p->tc; t++) {
            const B3Vert * q[3] = {&p->v[p->idx[t * 3]], &p->v[p->idx[t * 3 + 1]], &p->v[p->idx[t * 3 + 2]]};
            if (!round_body(q[0]))
                continue;
            RoundTri T = {q[0]->p, q[1]->p, q[2]->p};
            float e[3], f[3], l = 0;
            int a[3], b[3];
            for (int c = 0; c < 3; c++) {
                const float lo = fminf(T.a[c], fminf(T.b[c], T.c[c])), hi = fmaxf(T.a[c], fmaxf(T.b[c], T.c[c]));
                e[c] = T.b[c] - T.a[c], f[c] = T.c[c] - T.a[c], T.mid[c] = (lo + hi) * 0.5f, a[c] = (int)floorf(lo / RND_CELL), b[c] = (int)floorf(hi / RND_CELL);
            }
            for (int c = 0; c < 3; c++)
                T.n[c] = e[(c + 1) % 3] * f[(c + 2) % 3] - e[(c + 2) % 3] * f[(c + 1) % 3], l += T.n[c] * T.n[c];
            l = l > 1e-16f ? 1 / sqrtf(l) : 0;
            // (which way round its corners go isn't the same in every part: the way they say they face)
            if (T.n[0] * q[0]->n[0] + T.n[1] * q[0]->n[1] + T.n[2] * q[0]->n[2] < 0)
                l = -l;
            for (int c = 0; c < 3; c++)
                T.n[c] *= l;
            for (int k = 0; k < 3; k++) {
                const float * v = q[k]->p, d2 = (v[0] - T.mid[0]) * (v[0] - T.mid[0]) + (v[1] - T.mid[1]) * (v[1] - T.mid[1]) + (v[2] - T.mid[2]) * (v[2] - T.mid[2]);
                T.r2 = fmaxf(T.r2, d2);
            }
            if ((b[0] - a[0] + 1) * (b[1] - a[1] + 1) * (b[2] - a[2] + 1) > 150)
                continue;
            for (int x = a[0]; x <= b[0]; x++)
                for (int y = a[1]; y <= b[1]; y++)
                    for (int z = a[2]; z <= b[2]; z++) {
                        if (ntri == room3) {
                            RoundTri * more = realloc(tri, (size_t)(room3 = room3 ? room3 * 2 : 32768) * sizeof(*tri));
                            if (!more)
                                goto out;
                            tri = more;
                        }
                        const int h = round_cell(x, y, z);
                        T.cell[0] = (short)x, T.cell[1] = (short)y, T.cell[2] = (short)z, T.next = cells[h];
                        tri[ntri] = T, cells[h] = ntri++;
                    }
        }
    }
    // (asked only where there's something to round: 1 not, 2 there is something over it, 0 not asked yet)
#define UNDER(W) ((under[W] ? under[W] : (under[W] = (uint8_t)(1 + round_under(cells, tri, at[W], face[W])))) == 2)
    int lines = 0;
    for (int i = 0, w = 0; i < me->nparts; w += me->parts[i++].vc)
        for (int t = 0; t < me->parts[i].tc && lines < RND_EDGES * 3 / 4; t++) {
            const uint16_t * q = &me->parts[i].idx[t * 3];
            const float * P[3] = {me->parts[i].v[q[0]].p, me->parts[i].v[q[1]].p, me->parts[i].v[q[2]].p};
            float f[3], l = 0;
            for (int c = 0; c < 3; c++) {
                const int d = (c + 1) % 3, e = (c + 2) % 3;
                f[c] = (P[1][d] - P[0][d]) * (P[2][e] - P[0][e]) - (P[1][e] - P[0][e]) * (P[2][d] - P[0][d]), l += f[c] * f[c];
            }
            l = l > 1e-18f ? 1 / sqrtf(l) : 0;
            for (int k = 0; k < 3; k++) {
                RoundEdge * s = round_side(edge, same[w + q[k]], same[w + q[(k + 1) % 3]]);
                if (!s->n)
                    lines++, s->f[0] = f[0] * l, s->f[1] = f[1] * l, s->f[2] = f[2] * l;
                else if ((s->f[0] * f[0] + s->f[1] * f[1] + s->f[2] * f[2]) * l < 0.75f)
                    s->hard = true;
                s->n += s->n < 200;
            }
        }
    // the kit's rims: the hard edges end to end
    bool kit = false;
    for (int i = 0; i < me->nparts && !kit; i++)
        kit = me->parts[i].vc > 0 && round_kit(&me->parts[i].v[0]);
    if (kit && (turn = malloc((size_t)all * sizeof(*turn)))) {
        uint8_t * many = calloc((size_t)all, 1);
        memset(turn, -1, (size_t)all * sizeof(*turn));
        for (int h = 0; h < RND_EDGES && many; h++)
            if (edge[h].n == 1 || (edge[h].n && edge[h].hard))
                for (int s = 0; s < 2; s++) {
                    const int from = s ? edge[h].b : edge[h].a, to = s ? edge[h].a : edge[h].b;
                    if (many[from] < 2)
                        turn[from][many[from]] = to;
                    many[from] += many[from] < 9;
                }
        for (int w = 0; w < all && many; w++)
            if (many[w] != 2)
                turn[w][0] = turn[w][1] = -1;       // (three of them meet there: a corner)
        free(many);
    }
    // how far off a line has to be to be worth a corner: as many as there's room for, the worst first
    static const float steps[] = {0.0008f, 0.0011f, 0.0015f, 0.0021f, 0.003f, 0.0045f, 0.007f};
    const int levels = (int)(sizeof(steps) / sizeof(steps[0]));
    long hist[8] = {0};
    for (int i = 0, w = 0; i < me->nparts; w += me->parts[i++].vc) {
        const B3Part * p = &me->parts[i];
        for (int t = 0; round_takes(p) && t < p->tc * 3; t++) {
            const int a = p->idx[t], b = p->idx[t % 3 == 2 ? t - 2 : t + 1];
            float o[3], s;
            if (!round_way(edge, turn, at, face, p, a, b, same[w + a], same[w + b], o, &s) || s <= steps[0] || (!round_kit(&p->v[a]) && (UNDER(same[w + a]) || UNDER(same[w + b]))))
                continue;
            for (int k = 0; k < levels; k++)
                hist[k] += s > steps[k];
        }
    }
    int level = 0;
    while (level < levels - 1 && hist[level] / 2 > all * 6 / 10)        // (each edge is two triangles')
        level++;
    for (int i = 0, w = 0; i < me->nparts; i++) {
        B3Part * p = &me->parts[i];
        const int was = p->vc;
        if (!round_takes(p)) {
            w += was;
            continue;
        }
        int room = 1024, n = 0;
        RoundCut * cut = malloc((size_t)room * sizeof(*cut));
        memset(table, -1, RND_HASH * sizeof(int));
        B3Vert * v = NULL;
        int vroom = 0, vc = was;
        for (int t = 0; cut && t < p->tc * 3; t++) {
            const int a = p->idx[t], b = p->idx[t % 3 == 2 ? t - 2 : t + 1];
            float o[3], s, d2 = 0;
            if (a == b || !round_way(edge, turn, at, face, p, a, b, same[w + a], same[w + b], o, &s) || round_find(cut, table, a, b) >= 0)
                continue;
            const bool kit_ = round_kit(&p->v[a]);
            for (int c = 0; c < 3; c++)
                d2 += (p->v[a].p[c] - p->v[b].p[c]) * (p->v[a].p[c] - p->v[b].p[c]);
            // (and no further out than a seventh of its length: that's a fold, not an arc)
            if (s <= steps[level] || s * s > d2 * 0.0200f || d2 > 0.30f * 0.30f || vc >= 65500 || n >= RND_HASH / 2 || (!kit_ && (UNDER(same[w + a]) || UNDER(same[w + b]))))
                continue;
            // (and its middle's in the open too: a hem that hangs across it)
            float mid[3], out_[3], fl = 0;
            for (int c = 0; c < 3; c++)
                mid[c] = (p->v[a].p[c] + p->v[b].p[c]) * 0.5f, out_[c] = face[same[w + a]][c] + face[same[w + b]][c], fl += out_[c] * out_[c];
            fl = 1 / (sqrtf(fl) + 1e-9f);
            for (int c = 0; c < 3; c++)
                out_[c] *= fl;
            if (!kit_ && round_under(cells, tri, mid, out_))
                continue;
            if (n == room) {
                RoundCut * more = realloc(cut, (size_t)(room *= 2) * sizeof(*cut));
                if (!more)
                    break;
                cut = more;
            }
            if (vc + 1 > vroom) {
                B3Vert * more = realloc(v, (size_t)(vroom = vc + 1024) * sizeof(*v));
                if (!more)
                    break;
                if (!v)
                    memcpy(more, p->v, (size_t)was * sizeof(*v));
                v = more;
            }
            round_mid(&p->v[a < b ? a : b], &p->v[a < b ? b : a], o, &v[vc]);
            cut[n] = (RoundCut){a < b ? a : b, a < b ? b : a, vc++};
            unsigned h = ((unsigned)cut[n].a * 2654435761u ^ (unsigned)cut[n].b * 40503u) >> 7 & (RND_HASH - 1);
            while (table[h] >= 0)
                h = (h + 1) & (RND_HASH - 1);
            table[h] = n++;
        }
        if (n) {
            int tc = 0, stc = 0;
            uint16_t * idx = round_list(p->idx, p->tc, cut, table, &tc), * sidx = p->sidx && p->stc ? round_list(p->sidx, p->stc, cut, table, &stc) : NULL;
            float * uv = malloc((size_t)vc * 8);
            if (idx && uv && (sidx || !p->sidx || !p->stc)) {
                for (int k = 0; k < vc; k++)
                    uv[k * 2] = v[k].uv[0], uv[k * 2 + 1] = v[k].uv[1];
                gone[ngone++] = p->v, free(p->idx), free(p->uv);
                p->v = v, p->idx = idx, p->uv = uv, p->round = vc - was, p->vc = vc, p->tc = tc;
                if (sidx)
                    free(p->sidx), p->sidx = sidx, p->stc = stc;
                added += vc - was;
                v = NULL;
            } else
                free(idx), free(uv), free(sidx);
        }
        free(v), free(cut);
        w += was;
    }
#undef UNDER
    me->total_v += added;
    if (getenv("GHV_ROUNDLOG"))
        plat_log("round %s: %d corners and %d more, for %.1f mm and over; %.1f ms", name, all, added, steps[level] * 1000, (real_us() - t0) / 1000.0);
out:
    free(head), free(next), free(table), free(face), free(same), free(at), free(cells), free(tri), free(under), free(edge), free(turn);
    for (int i = 0; i < ngone; i++)
        free(gone[i]);
    free(gone);
}
