// ------------------------------------------------------------------------------------------------------ the crowd
// World Tour's crowd (guitar_crowd.qb, create_crowd_models): each zone has up to six crowd models
// (z_<zone>_crowd_models: Real_Crowd\Crowd_Ped_01C.skin ... on skeletons/gh3_ped), animated with the crowd's clips
// (anims/crowd/<performer>/gh3xp1_crowd_<performer>_<mood>...), rendered live into the crowd atlas, which the zone's
// billboards (<zone>.crq, written with the zone) show a member each. Here those renders are made once, as a flipbook:
// per model, seen from the front (from the stage) and from behind (from the crowd), each mood's clip over FRAMES
// frames. Written as <zone>_crowd.png and <zone>.crp:
//   G <cols> <rows> <cell w> <cell h> <frames> <views> <moods>
//   M <model> <mood> <seconds the clip loops in>        (per model and mood, in atlas order)
// cell (model, view, mood, frame) = ((model * VIEWS + view) * MOODS + mood) * FRAMES + frame, row-major
enum { CR_FRAMES = 8, CR_VIEWS = 2, CR_MOODS = 4, CR_CW = 48, CR_CH = 96, CR_COLS = 21, CR_MODELS = 6 };
// the impostor camera's picture of a member: 21 degrees across at 3.5 m, aimed a metre up (crowd_ped_camera_*)
#define CR_W 1.297f
#define CR_H 2.594f
#define CR_Y0 (-0.297f)

typedef struct {
    float * z;          // depth (bigger is nearer)
    uint8_t * c;        // rgba
    int w, h;
} CrBuf;

static void cr_tri(CrBuf * b, const float P[3][3], const float UV[3][2], const float L[3], const DImg * t)
{
    // P: x, y in pixels, z depth; plain barycentric fill with a depth test
    float x0 = fminf(P[0][0], fminf(P[1][0], P[2][0])), x1 = fmaxf(P[0][0], fmaxf(P[1][0], P[2][0]));
    float y0 = fminf(P[0][1], fminf(P[1][1], P[2][1])), y1 = fmaxf(P[0][1], fmaxf(P[1][1], P[2][1]));
    int ix0 = (int)floorf(x0) < 0 ? 0 : (int)floorf(x0), ix1 = (int)ceilf(x1) >= b->w ? b->w - 1 : (int)ceilf(x1);
    int iy0 = (int)floorf(y0) < 0 ? 0 : (int)floorf(y0), iy1 = (int)ceilf(y1) >= b->h ? b->h - 1 : (int)ceilf(y1);
    float den = (P[1][1] - P[2][1]) * (P[0][0] - P[2][0]) + (P[2][0] - P[1][0]) * (P[0][1] - P[2][1]);
    if (fabsf(den) < 1e-8f)
        return;
    for (int y = iy0; y <= iy1; y++)
        for (int x = ix0; x <= ix1; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float a = ((P[1][1] - P[2][1]) * (px - P[2][0]) + (P[2][0] - P[1][0]) * (py - P[2][1])) / den;
            float bb = ((P[2][1] - P[0][1]) * (px - P[2][0]) + (P[0][0] - P[2][0]) * (py - P[2][1])) / den;
            float c = 1 - a - bb;
            if (a < 0 || bb < 0 || c < 0)
                continue;
            float z = a * P[0][2] + bb * P[1][2] + c * P[2][2];
            int o = y * b->w + x;
            if (z <= b->z[o])
                continue;
            float u = a * UV[0][0] + bb * UV[1][0] + c * UV[2][0], v = a * UV[0][1] + bb * UV[1][1] + c * UV[2][1];
            uint8_t tc[4] = {200, 200, 200, 255};
            if (t && t->rgba) {
                u -= floorf(u), v -= floorf(v);
                int tx = (int)(u * t->w), ty = (int)(v * t->h);
                tx = tx >= t->w ? t->w - 1 : tx, ty = ty >= t->h ? t->h - 1 : ty;
                memcpy(tc, t->rgba + ((size_t)ty * t->w + tx) * 4, 4);
            }
            if (tc[3] < 100)
                continue;               // (cut out: hair's edges)
            float l = a * L[0] + bb * L[1] + c * L[2];
            b->z[o] = z;
            for (int k = 0; k < 3; k++) {
                int v2 = (int)(tc[k] * l);
                b->c[o * 4 + k] = (uint8_t)(v2 > 255 ? 255 : v2);
            }
            b->c[o * 4 + 3] = 255;
        }
}

// one frame of one model into its cell: the posed skin seen along -z (view 0, its front) or +z (view 1, its back)
static void cr_render(const BSkin * s, float (*mats)[12], DImg * const * mtex, int view, uint8_t * atlas, int aw, int cell)
{
    enum { SS = 3 };
    static float zb[CR_CW * SS * CR_CH * SS];
    static uint8_t cb[CR_CW * SS * CR_CH * SS * 4];
    CrBuf b = {zb, cb, CR_CW * SS, CR_CH * SS};
    for (int i = 0; i < b.w * b.h; i++)
        zb[i] = -1e9f;
    memset(cb, 0, sizeof(cb));
    float side = view ? -1 : 1;
    static const float light[3] = {0.25f, 0.75f, 0.61f};
    for (int m = 0; m < s->nm; m++) {
        const BMesh * M = &s->m[m];
        enum { MAXV = 8192 };
        static float P[MAXV][3], Lv[MAXV];
        int nv = M->nv < MAXV ? M->nv : MAXV;
        for (int i = 0; i < nv; i++) {
            float p[3] = {0, 0, 0}, n[3] = {0, 0, 0};
            for (int k = 0; k < 3; k++) {
                float w = M->w[i][k];
                if (w <= 0)
                    continue;
                const float * X = mats[M->bones[i][k] < cr_ske.n ? M->bones[i][k] : 0];
                for (int r = 0; r < 3; r++) {
                    p[r] += w * (X[r * 4] * M->pos[i * 3] + X[r * 4 + 1] * M->pos[i * 3 + 1] + X[r * 4 + 2] * M->pos[i * 3 + 2] + X[r * 4 + 3]);
                    n[r] += w * (X[r * 4] * M->nrm[i * 3] + X[r * 4 + 1] * M->nrm[i * 3 + 1] + X[r * 4 + 2] * M->nrm[i * 3 + 2]);
                }
            }
            float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-6f;
            float lx = side * light[0], lz = side * light[2];
            float d = (n[0] * lx + n[1] * light[1] + n[2] * lz) / nl;
            Lv[i] = 0.5f + 0.6f * (d > 0 ? d : 0);
            // seen from its front: x to the picture's right is the model's -x (it faces +z)
            P[i][0] = (side * -p[0] + CR_W / 2) / CR_W * b.w;
            P[i][1] = (CR_Y0 + CR_H - p[1]) / CR_H * b.h;
            P[i][2] = side * p[2];
        }
        DImg * t = mtex[m];
        if (t && !t->rgba && !t->tried)
            img_decode(t);
        for (int k = 0; k < M->nt; k++) {
            int a = M->idx[k * 3], bb = M->idx[k * 3 + 1], c = M->idx[k * 3 + 2];
            if (a >= nv || bb >= nv || c >= nv)
                continue;
            const float T[3][3] = {{P[a][0], P[a][1], P[a][2]}, {P[bb][0], P[bb][1], P[bb][2]}, {P[c][0], P[c][1], P[c][2]}};
            const float UV[3][2] = {{M->uv[a * 2], M->uv[a * 2 + 1]}, {M->uv[bb * 2], M->uv[bb * 2 + 1]}, {M->uv[c * 2], M->uv[c * 2 + 1]}};
            const float L[3] = {Lv[a], Lv[bb], Lv[c]};
            cr_tri(&b, T, UV, L, t && t->rgba ? t : NULL);
        }
    }
    // down to the cell, its edges soft (coverage as alpha)
    int cx = (cell % CR_COLS) * CR_CW, cy = (cell / CR_COLS) * CR_CH;
    for (int y = 0; y < CR_CH; y++)
        for (int x = 0; x < CR_CW; x++) {
            int sum[4] = {0, 0, 0, 0}, n = 0;
            for (int j = 0; j < SS; j++)
                for (int i = 0; i < SS; i++) {
                    const uint8_t * q = cb + (((size_t)(y * SS + j) * b.w) + x * SS + i) * 4;
                    if (q[3]) {
                        for (int k = 0; k < 3; k++)
                            sum[k] += q[k];
                        n++;
                    }
                }
            uint8_t * o = atlas + ((size_t)(cy + y) * aw + cx + x) * 4;
            for (int k = 0; k < 3; k++)
                o[k] = (uint8_t)(n ? sum[k] / n : 0);
            o[3] = (uint8_t)(n * 255 / (SS * SS));
        }
}

// the clip's shortest repeat (its bounce: a beat or two), seconds; the whole clip when nothing repeats
static float cr_period(const BClip * c)
{
    int nf = clip_frames(c);
    enum { MAXF = 600 };
    if (nf < 8)
        return c->dur > 0 ? c->dur : 1;
    nf = nf > MAXF ? MAXF : nf;
    static float W[MAXF][BBONES][3];
    for (int f = 0; f < nf; f++) {
        BPose p;
        pose_bind(&p, &cr_ske);
        pose_clip(&p, c, (float)f, false);
        pose_world(&p);
        memcpy(W[f], p.wt, sizeof(float) * 3 * cr_ske.n);
    }
    float fps = c->dur > 0 ? (float)clip_frames(c) / c->dur : 30;
    // how far every bone is from where it was lag frames before; the first clear dip is the bounce
    int l0 = (int)(0.35f * fps), l1 = (int)(2.5f * fps);
    l1 = l1 > nf / 2 ? nf / 2 : l1;
    static float D[MAXF];
    float mean = 0;
    int nd = 0;
    for (int lag = l0; lag <= l1; lag++) {
        float sum = 0;
        int n = 0;
        for (int f = 0; f + lag < nf; f += 2, n++)
            for (int b = 0; b < cr_ske.n; b++)
                for (int k = 0; k < 3; k++) {
                    float d = W[f][b][k] - W[f + lag][b][k];
                    sum += d * d;
                }
        D[lag] = sum / (n > 0 ? n : 1);
        mean += D[lag], nd++;
    }
    mean /= nd > 0 ? nd : 1;
    int best = 0;
    for (int lag = l0 + 1; lag < l1 && !best; lag++)
        if (D[lag] <= D[lag - 1] && D[lag] <= D[lag + 1] && D[lag] < 0.35f * mean)
            best = lag;
    if (!best) {
        best = l0;
        for (int lag = l0; lag <= l1; lag++)
            if (D[lag] < D[best])
                best = lag;
    }
    if (best <= l0 + 1)
        best = (int)(1.0f * fps);       // (only nearer is more alike: a slow sway, a second of it)
    else if (D[best] > 0.8f * mean)
        best = (int)(1.0f * fps);       // (no bounce to speak of: a second of it)
    return best > 0 ? best / fps : (c->dur > 0 ? c->dur : 1);
}

static bool cr_clip(const uint8_t * perm, uint32_t pn, const char * who, int mood, BClip * c)
{
    static const char * const moods[CR_MOODS] = {"bad", "reg", "good", "starpower"};
    static const char * const tempo[3] = {"med", "slow", "fast"};
    char name[96];
    if (mood == 0) {
        for (int i = 1; i <= 6; i++) {
            snprintf(name, sizeof(name), "gh3xp1_crowd_%s_bad%d", who, i);
            if (clip_from(perm, pn, name, c))
                return true;
        }
        return false;
    }
    for (int t = 0; t < 3; t++)
        for (int i = 1; i <= 7; i++) {
            snprintf(name, sizeof(name), "gh3xp1_crowd_%s_%s_%s%d", who, moods[mood], tempo[t], i);
            if (clip_from(perm, pn, name, c))
                return true;
        }
    return false;
}

static void write_crowds(Disc * d, const char * dir)
{
    if (!cr_ske.n) {
        plat_log("disc crowd: no gh3_ped skeleton");
        return;
    }
    uint32_t pn = 0;
    uint8_t * perm = pak_load(d, "perm_anims_in_game", &pn);
    if (!perm) {
        plat_log("disc crowd: no crowd clips");
        return;
    }
    int nz = (int)(sizeof(zones) / sizeof(zones[0])), done = 0;
    const int aw = 1024, ah = 2048;
    uint8_t * atlas = malloc((size_t)aw * ah * 4);
    for (int z = 0; atlas && z < nz; z++) {
#ifndef __vita__
        if (getenv("GHV_DISC_ZONES") && !strstr(getenv("GHV_DISC_ZONES"), zones[z]))
            continue;
#endif
        char nm[96];
        snprintf(nm, sizeof(nm), "z_%s_crowd_models", zones[z]);
        QV list = qv_section(qb(nm));
        int nmod = qv_count(list);
        if (nmod <= 0)
            continue;
        nmod = nmod > CR_MODELS ? CR_MODELS : nmod;
        char path[160];
        snprintf(path, sizeof(path), "DATA/COMPRESSED/ZONES/z_%s.pak.xen", zones[z]);
        uint32_t size = 0;
        uint8_t * pak = disc_unpacked(d, path, &size);
        if (!pak)
            continue;
        enum { MAXE = 4096, MAXT = 2048 };
        DEntry * e = malloc(MAXE * sizeof(DEntry));
        DImg * tex = malloc(MAXT * sizeof(DImg));
        int ne = e ? pak_entries(pak, size, e, MAXE) : 0, nt = 0;
        for (int i = 0; tex && i < ne; i++)
            if (e[i].type == qb(".tex"))
                nt += tex_dict(e[i].data, e[i].size, tex + nt, MAXT - nt);
        memset(atlas, 0, (size_t)aw * ah * 4);
        char crp[600];
        snprintf(crp, sizeof(crp), "%s%s.crp", dir, zones[z]);
        FILE * f = fopen(crp, "w");
        if (f)
            fprintf(f, "G %d %d %d %d %d %d %d\n", CR_COLS, (CR_MODELS * CR_VIEWS * CR_MOODS * CR_FRAMES + CR_COLS - 1) / CR_COLS, CR_CW,
                    CR_CH, CR_FRAMES, CR_VIEWS, CR_MOODS);
        int made = 0;
        for (int m = 0; m < nmod && f; m++) {
            const char * model = qv_str(qv_get(qv_at(list, m), "model"));
            if (!model)
                continue;
            // the zone's copy of it: keyed by "models\real_crowd\<name>.skin"
            char key[160];
            snprintf(key, sizeof(key), "models\\%s", model);
            uint32_t want = qb(key);
            const uint8_t * sk = NULL;
            uint32_t skn = 0;
            for (uint32_t o = 0, i = 0; o + 32 <= size && (int)i < ne; o += 32, i++) {
                if (be32(pak + o) == qb(".last"))
                    break;
                if (be32(pak + o + 16) == want)
                    sk = pak + o + be32(pak + o + 4), skn = be32(pak + o + 8);
            }
            static BSkin s;
            if (!sk || !skin_parse(sk, skn, &s)) {
                plat_log("disc crowd: %s: no %s", zones[z], model);
                continue;
            }
            // its pictures (the colour one of each material)
            DImg * mt[64] = {0};
            for (int k = 0; k < s.nm; k++)
                for (int j = 0; j < s.nmat && !mt[k]; j++)
                    if (s.mats[j].key == s.m[k].mat)
                        for (int q = 0; q < s.mats[j].ntex && !mt[k]; q++)
                            for (int t = 0; t < nt; t++)
                                if (tex[t].key == s.mats[j].tex[q] && tex[t].fmt != 0x31) {
                                    mt[k] = &tex[t];
                                    break;
                                }
            // whose clips: the four men's and two women's of World Tour's crowd
            char low[64];
            snprintf(low, sizeof(low), "%s", model);
            for (char * c = low; *c; c++)
                *c = (char)tolower((unsigned char)*c);
            static const char * const men[4] = {"bill", "colin", "jerod", "rick"}, * const women[2] = {"genna", "becki"};
            const char * fem = strstr(low, "pedf_");
            const char * who = fem ? women[(fem[5] == '2') ? 1 : 0] : men[(strstr(low, "ped_0") ? (strstr(low, "ped_0")[5] - '1') : 0) & 3];
            for (int mood = 0; mood < CR_MOODS; mood++) {
                BClip c;
                memset(&c, 0, sizeof(c));
                bool have = cr_clip(perm, pn, who, mood, &c) || cr_clip(perm, pn, who, 1, &c);
                // one turn of its bounce, from a second in (past its lead-in)
                float per = have ? cr_period(&c) : 1, fps = have && c.dur > 0 ? clip_frames(&c) / c.dur : 30;
                float from = have && c.dur > per + 1.2f ? 1.0f : 0;
                fprintf(f, "M %d %d %.3f\n", m, mood, per);
                for (int fr = 0; fr < CR_FRAMES; fr++) {
                    BPose p;
                    pose_bind(&p, &cr_ske);
                    if (have)
                        pose_clip(&p, &c, (from + per * fr / CR_FRAMES) * fps, false);
                    static float mats[BBONES][12];
                    pose_skin(&p, mats);
                    for (int v = 0; v < CR_VIEWS; v++)
                        cr_render(&s, mats, mt, v, atlas, aw, ((m * CR_VIEWS + v) * CR_MOODS + mood) * CR_FRAMES + fr);
                }
                clip_free(&c);
            }
            skin_free(&s);
            made++;
        }
        if (f)
            fclose(f);
        if (made) {
            char png[600];
            snprintf(png, sizeof(png), "%s%s_crowd.png", dir, zones[z]);
            int rows = (CR_MODELS * CR_VIEWS * CR_MOODS * CR_FRAMES + CR_COLS - 1) / CR_COLS;
            int used = rows * CR_CH, th = 64;
            while (th < used)
                th *= 2;
            if (!stbi_write_png(png, aw, th, 4, atlas, aw * 4))
                made = 0;
            done++;
        }
        plat_log("disc crowd: %s: %d crowd models", zones[z], made);
        for (int i = 0; tex && i < nt; i++)
            free(tex[i].rgba);
        free(tex);
        free(e);
        free(pak);
    }
    free(atlas);
    free(perm);
    plat_log("disc crowd: %d venues' crowds", done);
}
