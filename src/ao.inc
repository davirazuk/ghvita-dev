// Where the light from all round doesn't get to: under a chin, in an armpit, between the thighs, the belly behind a guitar. Lit by where each corner faces and nothing else, the band had none of it, and
// read as cut out of something and stuck together. Worked out once, as they load: in a pose out of the middle of their loop they're put on a grid, two centimetres to a side, and each corner looks out
// over the way it faces to see how much of it is stopped within a forearm's length, and how near. What moves about leaves no shadow on what it passes (an arm on the chest, a hand on the neck of the
// guitar: it'd be there when the hand wasn't); a hand's own darker where it meets what it's on. Kept in the byte of a corner's bones that no bone uses; the light's taken down by it (pose_part4)
static double real_us(void);

enum { AO_ARM = 1, AO_BODY = 2, AO_TOOL = 4, AO_HAIR = 8, AO_DIRS = 48, AO_STEPS = 16 };

static int ao_class(const B3Part * p, int b)
{
    if ((b >= 112 && b <= 121) || b >= 128)
        return AO_TOOL;
    if (b >= 122)
        return 0;               // (a mic and its stand: now in the hand, now a metre off)
    if ((b >= 8 && b <= 10) || (b >= 12 && b <= 14) || b == 23 || b == 24 || b == 27 || b == 28 || (b >= 33 && b <= 62))
        return AO_ARM;
    return p->mat.kind == 3 || (b >= 95 && b <= 103) ? AO_HAIR : AO_BODY;
}

static void ao_pose(const Band3D * m, const float (*F)[12], const B3Vert * v, float p[3], float n[3])
{
    const float w1 = v->w[1] / 255.0f, w2 = v->w[2] / 255.0f, w[3] = {1 - w1 - w2, w1, w2};
    p[0] = p[1] = p[2] = 0;
    for (int k = 0; k < 3; k++)
        if (w[k] > 0.004f) {
            float q[3];
            xf(F[v->j[k] < m->nbones ? v->j[k] : m->nbones - 1], v->p, q);         // (the kit's cymbals hang on the kit)
            for (int c = 0; c < 3; c++)
                p[c] += q[c] * w[k];
        }
    const float * R = F[v->j[0] < m->nbones ? v->j[0] : m->nbones - 1];
    for (int c = 0; c < 3; c++)
        n[c] = R[c * 4] * v->n[0] + R[c * 4 + 1] * v->n[1] + R[c * 4 + 2] * v->n[2];
    unit3(n);
}

static void ao_make(Band3D * m)
{
    for (int l = 0; l < 2; l++)
        for (int pi = 0; pi < m->lod[l].nparts; pi++)
            for (int i = 0; i < m->lod[l].parts[pi].vc; i++)
                m->lod[l].parts[pi].v[i].j[3] = 0;
    if (getenv("GHV_NOAO") || !m->mats || m->nbones < 128 || m->lod[0].nparts <= 0)
        return;
    const double t0 = real_us();
    const float (*F)[12] = (const float (*)[12])(m->mats + (size_t)(m->nframes / 2) * m->nbones * 12);
    const float H = 0.02f;
    const int pad = AO_STEPS + 4;
    const B3Mesh * me = &m->lod[0];
    float (*x)[3] = malloc((size_t)me->total_v * 12), lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    uint8_t * grid = NULL;
    if (!x)
        return;
    for (int pi = 0, at = 0; pi < me->nparts; at += me->parts[pi++].vc)
        for (int i = 0; i < me->parts[pi].vc - me->parts[pi].added; i++) {
            float n[3];
            ao_pose(m, F, &me->parts[pi].v[i], x[at + i], n);
            if (ao_class(&me->parts[pi], me->parts[pi].v[i].j[0]))
                for (int c = 0; c < 3; c++)
                    lo[c] = fminf(lo[c], x[at + i][c]), hi[c] = fmaxf(hi[c], x[at + i][c]);
        }
    int dim[3];
    for (int c = 0; c < 3; c++)
        dim[c] = hi[c] > lo[c] && hi[c] - lo[c] < 4.5f ? (int)((hi[c] - lo[c]) / H) + 2 + 2 * pad : 0;
    if (dim[0] && dim[1] && dim[2])
        grid = calloc((size_t)dim[0] * (size_t)dim[1], (size_t)dim[2]);
    if (!grid) {
        free(x);
        return;
    }
    const long sy = dim[0], sz = (long)dim[0] * dim[1];
    #define CELL(P) ((long)(((P)[0] - lo[0]) / H + pad) + (long)(((P)[1] - lo[1]) / H + pad) * sy + (long)(((P)[2] - lo[2]) / H + pad) * sz)
    for (int pi = 0, at = 0; pi < me->nparts; at += me->parts[pi++].vc) {
        const B3Part * p = &me->parts[pi];
        for (int t = 0; t < p->tc; t++) {
            const uint16_t * q = &p->idx[t * 3];
            if (q[0] >= p->vc - p->added || q[1] >= p->vc - p->added || q[2] >= p->vc - p->added)
                continue;
            const int cl = ao_class(p, p->v[q[0]].j[0]);
            const float * a = x[at + q[0]], * b = x[at + q[1]], * c = x[at + q[2]];
            float e[3], f[3], le = 0, lf = 0;
            for (int k = 0; k < 3; k++)
                e[k] = b[k] - a[k], f[k] = c[k] - a[k], le += e[k] * e[k], lf += f[k] * f[k];
            const int n = (int)(sqrtf(fmaxf(le, lf)) / (H * 0.7f)) + 1;
            if (!cl || n > 120)
                continue;
            for (int i = 0; i <= n; i++)
                for (int j = 0; j <= n - i; j++) {
                    const float u = (float)i / n, v = (float)j / n, o[3] = {a[0] + e[0] * u + f[0] * v, a[1] + e[1] * u + f[1] * v, a[2] + e[2] * u + f[2] * v};
                    grid[CELL(o)] |= (uint8_t)cl;
                }
        }
    }
    free(x);
    // the ways it looks, and how far along the grid each step of one is
    static const float R = 0.32f;
    float dir[AO_DIRS][3], far_[AO_STEPS];
    long step[AO_DIRS][AO_STEPS];
    for (int s = 0; s < AO_STEPS; s++)
        far_[s] = 1 - (1.2f * H + s * (R - 1.2f * H) / (AO_STEPS - 1)) / (R * 1.08f);
    for (int d = 0; d < AO_DIRS; d++) {
        const float y = 1 - 2 * (d + 0.5f) / AO_DIRS, r = sqrtf(1 - y * y), a = d * 2.39996323f;
        dir[d][0] = r * cosf(a), dir[d][1] = y, dir[d][2] = r * sinf(a);
        for (int s = 0; s < AO_STEPS; s++) {
            const float l = (1.2f * H + s * (R - 1.2f * H) / (AO_STEPS - 1)) / H;
            step[d][s] = lrintf(dir[d][0] * l) + lrintf(dir[d][1] * l) * sy + lrintf(dir[d][2] * l) * sz;
        }
    }
    long all = 0;
    double sum = 0;
    for (int l = 0; l < 2; l++) {
        B3Mesh * to = &m->lod[l];
        const int nv = to->total_v;
        float * ao = nv > 0 ? malloc((size_t)nv * 3 * sizeof(float)) : NULL, * acc = ao ? ao + nv : NULL, * cnt = ao ? acc + nv : NULL;
        int * one = ao ? malloc((size_t)nv * 2 * sizeof(int)) : NULL, * next = one ? one + nv : NULL, head[4096];
        if (!one) {
            free(ao);
            continue;
        }
        memset(head, -1, sizeof(head));
        for (int pi = 0, at = 0; pi < to->nparts; at += to->parts[pi++].vc) {
            const B3Part * p = &to->parts[pi];
            for (int i = 0; i < p->vc; i++) {
                const B3Vert * v = &p->v[i];
                const int w = at + i, cl = i < p->vc - p->added ? ao_class(p, v->j[0]) : 0;
                ao[w] = 0, one[w] = w, next[w] = -1;
                if (!cl)
                    continue;
                // (corners in one place and facing one way are one: a picture's seam showed as a line in the shade)
                const unsigned k = ((unsigned)(int)lrintf(v->p[0] * 2000) * 73856093u ^ (unsigned)(int)lrintf(v->p[1] * 2000) * 19349663u ^ (unsigned)(int)lrintf(v->p[2] * 2000) * 83492791u) & 4095;
                float q[3], n[3];
                ao_pose(m, F, v, q, n);
                for (int c = 0; c < 3; c++)
                    q[c] += n[c] * 1.3f * H;
                const long o = CELL(q);
                const uint8_t stops = cl == AO_ARM ? AO_ARM | AO_BODY | AO_TOOL : cl == AO_BODY ? AO_BODY | AO_TOOL | AO_HAIR : cl == AO_TOOL ? AO_TOOL : AO_HAIR | AO_BODY;
                bool in = true;
                for (int c = 0; c < 3; c++)
                    in &= q[c] > lo[c] - 2 * H && q[c] < hi[c] + 2 * H;
                float got = 0, could = 1e-6f;
                for (int d = 0; d < AO_DIRS && in; d++) {
                    const float f = dir[d][0] * n[0] + dir[d][1] * n[1] + dir[d][2] * n[2];
                    if (f < 0.12f)
                        continue;
                    // (from above it counts for more: that's where a stage's light is)
                    const float g = f * (1.0f + 0.35f * dir[d][1]);
                    could += g;
                    for (int s = 0; s < AO_STEPS; s++) {
                        const uint8_t hit = grid[o + step[d][s]] & stops;
                        if (hit) {
                            got += g * far_[s] * (hit == AO_HAIR && cl != AO_HAIR ? 0.55f : 1);
                            break;
                        }
                    }
                }
                const int b = v->j[0];
                const bool head_ = b == 5 || b == 6 || (b >= 63 && b <= 92);
                ao[w] = fminf(1, fmaxf(0, got / could - 0.07f) * 1.25f) * (cl == AO_TOOL ? 0.55f : cl == AO_HAIR ? 0.50f : head_ ? 0.58f : 0.82f);
                int q_ = head[k];
                while (q_ >= 0) {
                    // (which one that was: found again by its place in the parts)
                    int r = q_, pj = 0;
                    while (r >= to->parts[pj].vc)
                        r -= to->parts[pj++].vc;
                    const B3Vert * u = &to->parts[pj].v[r];
                    if (fabsf(u->p[0] - v->p[0]) < 5e-4f && fabsf(u->p[1] - v->p[1]) < 5e-4f && fabsf(u->p[2] - v->p[2]) < 5e-4f && u->n[0] * v->n[0] + u->n[1] * v->n[1] + u->n[2] * v->n[2] > 0.5f)
                        break;
                    q_ = next[q_];
                }
                if (q_ >= 0)
                    one[w] = one[q_];
                next[w] = head[k], head[k] = w;
            }
        }
        // eased along the cloth twice: each with what's round it
        for (int go = 0; go < 2; go++) {
            memset(acc, 0, (size_t)nv * 2 * sizeof(float));
            for (int pi = 0, at = 0; pi < to->nparts; at += to->parts[pi++].vc)
                for (int t = 0; t < to->parts[pi].tc; t++) {
                    const uint16_t * q = &to->parts[pi].idx[t * 3];
                    const int a = at + q[0], b = at + q[1], c = at + q[2];
                    const float mean = (ao[a] + ao[b] + ao[c]) / 3;
                    acc[one[a]] += mean, cnt[one[a]]++, acc[one[b]] += mean, cnt[one[b]]++, acc[one[c]] += mean, cnt[one[c]]++;
                }
            for (int w = 0; w < nv; w++)
                if (cnt[one[w]] > 0)
                    ao[w] = acc[one[w]] / cnt[one[w]];
        }
        for (int pi = 0, at = 0; pi < to->nparts; at += to->parts[pi++].vc)
            for (int i = 0; i < to->parts[pi].vc - to->parts[pi].added; i++)
                if (ao_class(&to->parts[pi], to->parts[pi].v[i].j[0]))
                    to->parts[pi].v[i].j[3] = (uint8_t)(255 * fminf(0.85f, ao[at + i])), sum += ao[at + i], all++;
        free(ao), free(one);
    }
    #undef CELL
    free(grid);
    if (getenv("GHV_AOLOG"))
        plat_log("ao %s: %ld corners, %.2f of their light on average, %.1f ms, a grid of %d x %d x %d", m->name, all, all ? sum / all : 0, (real_us() - t0) / 1000.0, dim[0], dim[1], dim[2]);
}
