// The band's corners posed and lit on a 32-bit ARM (the Vita): the same sums as pose_part4, by hand. GCC's own vectors came out there with every
// copied number read through a table and the light's numbers fetched one by one: 283 of a Cortex-A9's cycles a corner by its timing model,
// 147 here. Each corner's place and normal by its bones' matrices, a column at a time multiplied by a lane; then the light on four at
// once, its numbers packed by fours. Included by band3d.c
#include <arm_neon.h>
#define VLA(a, b, q, i) ((i) < 2 ? vmlaq_lane_f32(a, b, vget_low_f32(q), (i) & 1) : vmlaq_lane_f32(a, b, vget_high_f32(q), (i) & 1))
#define VML(b, q, i) ((i) < 2 ? vmulq_lane_f32(b, vget_low_f32(q), (i) & 1) : vmulq_lane_f32(b, vget_high_f32(q), (i) & 1))

typedef struct {
    float32x4_t L, L2, E, Bk, H;        // the directions, times the normals' scale; fourth: -, side_k, the shine, 1 - rim_any, rim_any
    float32x4_t a, bot, span, rimc, sidec, fillc;       // a: fill, lift, hemi times the scale, 1 - hemi
    float32x4_t f, eg, tr, up, dn, m1, m2;      // the material's: m1 is 2 iw, -(1 + pos) iw, n1, 0.149; m2 ea, eb, -, 3
    float spec;
    uint32_t ta;
    bool back, shine, paint;
} NeonLight;

static float w255[256];

static float32x4_t q4(const float * v, float k, float w)
{
    const float t[4] = {v[0] * k, v[1] * k, v[2] * k, w};
    return vld1q_f32(t);
}

// the light's numbers, and a part's material's (mat_set)
static void neon_light(NeonLight * n, const float * L, const float * L2, const float * E, const float * Bk, const float * H, float nscale,
                       const float a[4], float side_k, float spec, float rim_any, const float * bot, const float * span, const float * rimc,
                       const float * sidec, const float * fillc, uint32_t ta)
{
    if (w255[255] == 0)
        for (int i = 0; i < 256; i++)
            w255[i] = i * (1 / 255.0f);
    const float c[3] = {a[0], a[1], a[2] * nscale};
    n->L = q4(L, nscale, 0), n->L2 = q4(L2, nscale, side_k), n->E = q4(E, nscale, spec), n->Bk = q4(Bk, nscale, 1 - rim_any);
    n->H = q4(H, nscale, rim_any), n->a = q4(c, 1, a[3]), n->bot = q4(bot, 1, 0), n->span = q4(span, 1, 0), n->rimc = q4(rimc, 1, 0);
    n->sidec = q4(sidec, 1, 0), n->fillc = q4(fillc, 1, 0);
    n->spec = spec, n->ta = ta, n->back = rim_any < 1, n->shine = spec > 0, n->paint = false;
}

static void neon_mat(NeonLight * n, const PartMat * m)
{
    n->paint = m->kind != 0;
    n->E = vsetq_lane_f32(n->paint ? n->spec * m->sp : n->spec, n->E, 3);
    if (!n->paint)
        return;
    float t[5][3];
    for (int k = 0; k < 3; k++)
        t[0][k] = m->f[k] - m->eg[k], t[1][k] = m->eg[k], t[2][k] = m->tr[k], t[3][k] = 1 - m->tr[k], t[4][k] = m->dk[k] - m->tr[k];
    n->f = q4(t[0], 1, 0), n->eg = q4(t[1], 1, 0), n->tr = q4(t[2], 1, 0), n->up = q4(t[3], 1, 0), n->dn = q4(t[4], 1, 0);
    const float m1[3] = {2 * m->iw, -(1 + m->pos) * m->iw, m->n1}, m2[3] = {m->ea, m->eb, 0};
    n->m1 = q4(m1, 1, 0.149f), n->m2 = q4(m2, 1, 3);
}

// its bounds and where its feet are, from every fourth corner (plenty): what pose_model reads off a pose in main memory
typedef struct {
    float32x4_t lo, hi, sum, cut;       // sum: x, y, z and how many of those under cut
} NeonBox;

static void neon_box(NeonBox * b, float cut)
{
    b->lo = vdupq_n_f32(1e9f), b->hi = vdupq_n_f32(-1e9f), b->sum = vdupq_n_f32(0), b->cut = vdupq_n_f32(cut);
}

static void neon_box_out(const NeonBox * b, float box[6], float feet[4])
{
    vst1_f32(box, vget_low_f32(b->lo)), vst1q_lane_f32(box + 2, b->lo, 2);
    vst1_f32(box + 3, vget_low_f32(b->hi)), vst1q_lane_f32(box + 5, b->hi, 2);
    vst1q_f32(feet, b->sum);
}

static inline float32x4_t neon_skin(const float32x4_t (*T)[4], const B3Vert * w, float32x4_t * nrm)
{
    const float32x4_t v0 = vld1q_f32(w->p);             // px py | pz nx, then ny nz
    const float32x2_t pxy = vget_low_f32(v0), pzx = vget_high_f32(v0), nyz = vld1_f32(w->n + 1);
    const float32x4_t * R = T[w->j[0]];
    const float32x4_t r0 = R[0], r1 = R[1], r2 = R[2];
    float32x4_t a = vmlaq_lane_f32(R[3], r0, pxy, 0), n = vmulq_lane_f32(r0, pzx, 1);
    a = vmlaq_lane_f32(a, r1, pxy, 1), n = vmlaq_lane_f32(n, r1, nyz, 0);
    a = vmlaq_lane_f32(a, r2, pzx, 0), n = vmlaq_lane_f32(n, r2, nyz, 1);
    if (w->w[1]) {
        const float32x4_t * Q = T[w->j[1]];
        float32x4_t b = vmlaq_lane_f32(Q[3], Q[0], pxy, 0);
        b = vmlaq_lane_f32(b, Q[1], pxy, 1);
        b = vmlaq_lane_f32(b, Q[2], pzx, 0);
        const float32x4_t a0 = a;
        a = vmlaq_n_f32(a, vsubq_f32(b, a0), w255[w->w[1]]);
        if (w->w[2]) {
            const float32x4_t * U = T[w->j[2]];
            b = vmlaq_lane_f32(U[3], U[0], pxy, 0);
            b = vmlaq_lane_f32(b, U[1], pxy, 1);
            b = vmlaq_lane_f32(b, U[2], pzx, 0);
            a = vmlaq_n_f32(a, vsubq_f32(b, a0), w255[w->w[2]]);
        }
    }
    *nrm = n;
    return a;
}

// own: some corner has an alpha of its own (B3Vert.w's fourth)
static void pose_part_neon(const B3Vert * v, int vc, const float32x4_t (*T)[4], const NeonLight * q, bool own, float * o, uint32_t * col, float * lo,
                           NeonBox * bx)
{
    const float32x4_t zero = vdupq_n_f32(0), one = vdupq_n_f32(1);
    const uint16x4_t al = vdup_n_u16((uint16_t)(q->ta << 8)), full = vdup_n_u16(255);
    float32x4_t low = vdupq_n_f32(*lo), blo = bx->lo, bhi = bx->hi, bsum = bx->sum;
    for (int i = 0; i < vc; i += 4, v += 4, o += 12, col += 4) {
        const int n = vc - i < 4 ? vc - i : 4;
        __builtin_prefetch(v + 8);
        __builtin_prefetch((const char *)(v + 8) + 32);
        __builtin_prefetch((const char *)(v + 8) + 64);
        __builtin_prefetch((const char *)(v + 8) + 96);
        __builtin_prefetch((const char *)(v + 8) + 128);
        float32x4_t n0, n1, n2, n3, p0, p1, p2, p3;
        p0 = neon_skin(T, v, &n0);
        p1 = neon_skin(T, v + (n > 1 ? 1 : 0), &n1);
        p2 = neon_skin(T, v + (n > 2 ? 2 : 0), &n2);
        p3 = neon_skin(T, v + (n > 3 ? 3 : 0), &n3);
        // (the four packed tight, twelve numbers in a row: the GPU's memory isn't cached, and each written over the last one's fourth number was
        // a write of its own, in pieces)
        const float32x2_t h0 = vget_high_f32(p0), l1 = vget_low_f32(p1), h2 = vget_high_f32(p2), l3 = vget_low_f32(p3);
        const float32x4_t w0 = vcombine_f32(vget_low_f32(p0), vtrn_f32(h0, l1).val[0]), w1 = vcombine_f32(vext_f32(l1, vget_high_f32(p1), 1), vget_low_f32(p2));
        const float32x4_t w2 = vcombine_f32(vtrn_f32(h2, l3).val[0], vext_f32(l3, vget_high_f32(p3), 1));
        if (n == 4)
            vst1q_f32(o, w0), vst1q_f32(o + 4, w1), vst1q_f32(o + 8, w2);
        else {
            float tmp[12];
            vst1q_f32(tmp, w0), vst1q_f32(tmp + 4, w1), vst1q_f32(tmp + 8, w2);
            memcpy(o, tmp, (size_t)n * 12);
        }
        const float32x4x2_t t0 = vtrnq_f32(n0, n1), t1 = vtrnq_f32(n2, n3);
        const float32x4_t nx = vcombine_f32(vget_low_f32(t0.val[0]), vget_low_f32(t1.val[0])), ny = vcombine_f32(vget_low_f32(t0.val[1]), vget_low_f32(t1.val[1]));
        const float32x4_t nz = vcombine_f32(vget_high_f32(t0.val[0]), vget_high_f32(t1.val[0]));
        const float32x4_t y = vcombine_f32(vtrn_f32(vget_low_f32(p0), vget_low_f32(p1)).val[1], vtrn_f32(vget_low_f32(p2), vget_low_f32(p3)).val[1]);
        low = vminq_f32(low, y);
        blo = vminq_f32(blo, p0), bhi = vmaxq_f32(bhi, p0);
        bsum = vaddq_f32(bsum, vreinterpretq_f32_u32(vandq_u32(vcltq_f32(vdupq_lane_f32(vget_low_f32(p0), 1), bx->cut), vreinterpretq_u32_f32(vsetq_lane_f32(1, p0, 3)))));
        const float32x4_t C = q->a;
#define DOT(D) VLA(VLA(VML(nx, D, 0), ny, D, 1), nz, D, 2)
        float32x4_t nl = VLA(VLA(VLA(vdupq_n_f32(0.5f), nx, q->L, 0), ny, q->L, 1), nz, q->L, 2);
        const float32x4_t up = VLA(vdupq_lane_f32(vget_high_f32(C), 1), ny, C, 2), amb = VML(up, C, 0);
        const float32x4_t lit = VLA(amb, vmulq_f32(vmulq_f32(nl, nl), up), C, 1);
        const float32x4_t s2 = vmaxq_f32(DOT(q->L2), zero), side = VML(vmulq_f32(s2, s2), q->L2, 3);
        const float32x4_t sq = vabsq_f32(DOT(q->E)), ed = vsubq_f32(one, sq), e2 = vmulq_f32(ed, ed);
        float32x4_t rim = vmulq_f32(vmulq_f32(e2, e2), ed);
        if (q->back) {
            const float32x4_t b = vminq_f32(vmaxq_f32(DOT(q->Bk), zero), one);
            rim = vmulq_f32(rim, VLA(vdupq_lane_f32(vget_high_f32(q->H), 1), b, q->Bk, 3));
        }
        float32x4_t sh = zero;
        if (q->shine) {
            float32x4_t h = vmaxq_f32(DOT(q->H), zero);
            h = vmulq_f32(h, h), h = vmulq_f32(h, h), h = vmulq_f32(h, h), h = vmulq_f32(h, h);
            sh = VML(h, q->E, 3);
        }
        const float32x4_t g = vminq_f32(vmaxq_f32(y, zero), vdupq_n_f32(CELL_H));
        uint16x4_t c[3];
        if (q->paint) {
            const float32x4_t m1 = q->m1, m2 = q->m2;
            float32x4_t t = VLA(vdupq_lane_f32(vget_low_f32(m1), 1), nl, m1, 0);
            const uint32x4_t day = vcgtq_f32(t, zero);
            t = vminq_f32(vabsq_f32(t), one);
            const float32x4_t three = vdupq_lane_f32(vget_high_f32(m2), 1);
            t = vmulq_f32(vmulq_f32(t, t), vsubq_f32(three, vaddq_f32(t, t)));
            const float32x4_t u = vminq_f32(VML(sq, m1, 2), one);
            float32x4_t f = vmlaq_f32(vdupq_lane_f32(vget_high_f32(m1), 1), u, VLA(vdupq_lane_f32(vget_low_f32(m2), 0), u, m2, 1));
            f = vmulq_f32(vmulq_f32(f, f), vsubq_f32(three, vaddq_f32(f, f)));
#define CH(k, half, l) {                                                                                                                     \
                const float32x4_t ramp = vmlaq_f32(vdupq_lane_f32(half(q->tr), l), t, vbslq_f32(day, vdupq_lane_f32(half(q->up), l), vdupq_lane_f32(half(q->dn), l))); \
                const float32x4_t alb = VLA(vdupq_lane_f32(half(q->eg), l), f, q->f, k);                                                      \
                float32x4_t e = vmlaq_f32(sh, vmulq_f32(VLA(lit, amb, q->fillc, k), ramp), alb);                                                \
                e = vmulq_f32(e, VLA(vdupq_lane_f32(half(q->bot), l), g, q->span, k));                                                        \
                e = vmlaq_f32(e, VLA(VML(rim, q->rimc, k), side, q->sidec, k), alb);                                                         \
                c[k] = vqmovn_u32(vcvtq_u32_f32(e)); }
            CH(0, vget_low_f32, 0) CH(1, vget_low_f32, 1) CH(2, vget_high_f32, 0)
#undef CH
        } else {
            const float32x4_t ls = vaddq_f32(lit, sh);
#define CH(k, half, l) {                                                                                                                     \
                float32x4_t e = vmulq_f32(VLA(ls, amb, q->fillc, k), VLA(vdupq_lane_f32(half(q->bot), l), g, q->span, k));                      \
                e = VLA(VLA(e, rim, q->rimc, k), side, q->sidec, k);                                                                        \
                c[k] = vqmovn_u32(vcvtq_u32_f32(e)); }
            CH(0, vget_low_f32, 0) CH(1, vget_low_f32, 1) CH(2, vget_high_f32, 0)
#undef CH
        }
        // (past white: 255, as the narrowing keeps it)
        uint16x4x2_t out;
        out.val[0] = vsli_n_u16(vmin_u16(c[0], full), vmin_u16(c[1], full), 8);
        out.val[1] = vorr_u16(vmin_u16(c[2], full), al);
        if (n == 4)
            vst2_u16((uint16_t *)col, out);
        else {
            uint32_t tmp[4];
            vst2_u16((uint16_t *)tmp, out);
            memcpy(col, tmp, (size_t)n * 4);
        }
        if (own)
            for (int k = 0; k < n; k++)
                if (v[k].w[3] != 255)
                    col[k] = (col[k] & 0xffffff) | (q->ta * v[k].w[3] / 255) << 24;
    }
    const float32x2_t l2 = vpmin_f32(vget_low_f32(low), vget_high_f32(low));
    *lo = vget_lane_f32(vpmin_f32(l2, l2), 0);
    bx->lo = blo, bx->hi = bhi, bx->sum = bsum;
}
