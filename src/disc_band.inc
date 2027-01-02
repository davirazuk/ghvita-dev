// The band from the player's own World Tour disc: its rockers (Axel, Judy, Johnny, ...) as World Tour dresses them,
// with their instruments painted as World Tour paints them, posed by World Tour's own loops, written as the game's
// 3D band models (band3d.c's "B3D2") into data/disc/band3d/. Part of disc.c (included at its end: its readers).
//
// Formats (learnt from the data and Guitar Dream Engine's format notes; no code copied):
// - the presets: qb.pak + qb.pab's `Preset_Musician_Profiles_Modifiable`, each `{Name, appearance = {CAS_<part> =
//   {desc_id, CAP, chosen_materials}}}`; a part's desc is in the array named as the part (`CAS_Male_Torso`), its
//   `mesh` a path whose base name finds it in DATA/PAK/CAS's paks (32-byte records: +16 the path's key, +20 the base
//   name's, +24 the parent .tex's), or DATA/COMPRESSED/MODELS
// - entries may be "GZ\0\0", u32 size, 8 bytes, then raw deflate
// - .skin: a scene (0xD0-byte materials, 0x70-byte mesh records); a skinned mesh's positions, weights and normals in
//   its CPU block (0xCAFEBAB4 x 4, the counts of 0..3-bone groups, each group's vertex count, 4 bone bytes, the
//   count again, 0xFACEF00x, then 32-byte vertices), its UVs in stream 1
// - .ske: u16 bone count at 6, table offsets at 16: names, parents, ..., inverse binds, translations, rotations.
//   The rotations are stored conjugated (as the game's row vectors have them)
// - .ska: World Tour's compressed rotation keys (flags 0x100: a u16 frame first; w & 0x4000: short forms), byte-coded
//   translation keys (offsets from the bind), a bone mask; difference clips (flags 0x200) compose before the pose
// - CAP: a base texture, then layers (a texture's alpha as the mask, in a colour of `color_lookup_table`)

// ------------------------------------------------------------------------------------------------ the scripts
typedef struct {
    const uint8_t * d;
    uint32_t n;
    uint8_t t;              // the value's type (0: none; 0x0A struct, 0x0C array, 0x0D key, 0x03 string, ...)
    uint32_t v;
} QV;

typedef struct {
    uint8_t * buf;
    uint32_t size;
    DEntry * e;
    int ne;
    struct BSec {
        uint32_t key;
        int entry;
        uint32_t at;
    } * sec;
    int nsec;
} QBank;

static QBank qbank;

static int bsec_cmp(const void * a, const void * b)
{
    uint32_t x = ((const struct BSec *)a)->key, y = ((const struct BSec *)b)->key;
    return x < y ? -1 : x > y;
}

static bool qbank_load(Disc * d)
{
    uint32_t ks = 0, bs = 0, kn = 0, bn = 0;
    uint8_t * k = disc_unpacked(d, "DATA/COMPRESSED/PAK/qb.pak.xen", &kn), * b = disc_unpacked(d, "DATA/COMPRESSED/PAK/qb.pab.xen", &bn);
    (void)ks, (void)bs;
    if (!k || !b || kn < 32) {
        free(k);
        free(b);
        return false;
    }
    // the pak's header (its records, up to the lowest data offset) followed by the pab. Some mods keep records past
    // that split, so scan the full pak for headers and read their data from the combined buffer.
    uint32_t lo = kn;
    for (uint32_t o = 0; o + 32 <= kn; o += 32) {
        if (be32(k + o) == qb(".last"))
            break;
        uint32_t at = o + be32(k + o + 4);
        lo = at < lo ? at : lo;
    }
    qbank.size = lo + bn;
    qbank.buf = malloc(qbank.size);
    if (!qbank.buf) {
        free(k);
        free(b);
        return false;
    }
    memcpy(qbank.buf, k, lo);
    memcpy(qbank.buf + lo, b, bn);
    qbank.e = malloc(4096 * sizeof(DEntry));
    qbank.ne = 0;
    uint32_t tqb = qb(".qb"), last = qb(".last");
    for (uint32_t o = 0; qbank.e && o + 32 <= kn && qbank.ne < 4096; o += 32) {
        uint32_t t = be32(k + o), off = be32(k + o + 4), sz = be32(k + o + 8);
        if (t == last)
            break;
        uint64_t at = (uint64_t)o + off;
        if (at + sz > qbank.size)
            continue;
        qbank.e[qbank.ne].type = t;
        qbank.e[qbank.ne].data = qbank.buf + at;
        qbank.e[qbank.ne].size = sz;
        qbank.ne++;
    }
    free(k);
    free(b);
    // every section of every script, sorted by its name's key
    int cap = 65536;
    qbank.sec = malloc((size_t)cap * sizeof(struct BSec));
    for (int i = 0; qbank.sec && i < qbank.ne; i++) {
        if (qbank.e[i].type != tqb)
            continue;
        const uint8_t * D = qbank.e[i].data;
        uint32_t N = qbank.e[i].size;
        for (uint32_t o = 28; o + 20 <= N && qbank.nsec < cap; o += 4)
            if ((be32(D + o) & 0xFFFF00FFu) == 0x00200000u)
                qbank.sec[qbank.nsec++] = (struct BSec){be32(D + o + 4), i, o};
    }
    if (qbank.sec)
        qsort(qbank.sec, (size_t)qbank.nsec, sizeof(struct BSec), bsec_cmp);
    return qbank.nsec > 0;
}

static void write_songshows(Disc * d);
static void write_crowds(Disc * d, const char * dir);
static void qbank_free(void)
{
    free(qbank.buf);
    free(qbank.e);
    free(qbank.sec);
    memset(&qbank, 0, sizeof(qbank));
}

static QV qv_section(uint32_t key)
{
    QV r = {0};
    int lo = 0, hi = qbank.nsec - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (qbank.sec[m].key < key)
            lo = m + 1;
        else if (qbank.sec[m].key > key)
            hi = m - 1;
        else {
            const DEntry * e = &qbank.e[qbank.sec[m].entry];
            uint32_t o = qbank.sec[m].at;
            r.d = e->data, r.n = e->size, r.t = (uint8_t)(be32(e->data + o) >> 8), r.v = be32(e->data + o + 12);
            return r;
        }
    }
    return r;
}

// a struct's member by its name's key: its own, else one of the structs its flags name (as World Tour's own lookups)
static QV qv_get_d(QV s, uint32_t key, int depth)
{
    QV r = {0};
    if (s.t != 0x0A || s.v + 8 > s.n)
        return r;
    uint32_t first = be32(s.d + s.v + 4), p = first;
    for (int n = 0; p && p + 16 <= s.n && n < 1000; n++) {
        if (be32(s.d + p + 4) == key) {
            r.d = s.d, r.n = s.n, r.t = (uint8_t)(be32(s.d + p) >> 8), r.v = be32(s.d + p + 8);
            return r;
        }
        p = be32(s.d + p + 12);
    }
    p = first;
    for (int n = 0; depth < 3 && p && p + 16 <= s.n && n < 1000; n++) {
        uint8_t t = (uint8_t)(be32(s.d + p) >> 8);
        if (be32(s.d + p + 4) == 0 && (t == 0x0D || t == 0x1A)) {
            QV sub = qv_section(be32(s.d + p + 8));
            r = qv_get_d(sub, key, depth + 1);
            if (r.t)
                return r;
        }
        p = be32(s.d + p + 12);
    }
    return r;
}

static QV qv_get(QV s, const char * name)
{
    return qv_get_d(s, qb(name), 0);
}

static int qv_count(QV a)
{
    return a.t == 0x0C && a.v + 12 <= a.n ? (int)be32(a.d + a.v + 4) : 0;
}

static QV qv_at(QV a, int i)
{
    QV r = {0};
    int n = qv_count(a);
    if (i < 0 || i >= n)
        return r;
    uint32_t first = be32(a.d + a.v + 8), o = n == 1 ? first : (first + 4u * (uint32_t)i + 4 <= a.n ? be32(a.d + first + 4u * (uint32_t)i) : 0);
    r.d = a.d, r.n = a.n, r.t = (uint8_t)(be32(a.d + a.v) >> 8), r.v = o;
    return r;
}

static uint32_t qv_key(QV v)
{
    return v.t ? v.v : 0;
}

static const char * qv_str(QV v)
{
    return (v.t == 0x03 || v.t == 0x04) && v.v < v.n ? (const char *)v.d + v.v : NULL;
}

static float qv_num(QV v, float def)
{
    if (v.t == 0x01)
        return (float)(int32_t)v.v;
    if (v.t == 0x02) {
        float f;
        memcpy(&f, &v.v, 4);
        return f;
    }
    return def;
}

// a struct's members in turn (key, value); false at the end
static bool qv_member(QV s, uint32_t * p, uint32_t * key, QV * val)
{
    if (s.t != 0x0A)
        return false;
    if (*p == 0xFFFFFFFFu)
        return false;
    uint32_t q = *p ? *p : be32(s.d + s.v + 4);
    if (!q || q + 16 > s.n)
        return false;
    *key = be32(s.d + q + 4);
    val->d = s.d, val->n = s.n, val->t = (uint8_t)(be32(s.d + q) >> 8), val->v = be32(s.d + q + 8);
    uint32_t nx = be32(s.d + q + 12);
    *p = nx ? nx : 0xFFFFFFFFu;
    return true;
}

// a part's desc: the element of the array named as the part whose desc_id is this
static QV cas_desc(uint32_t category, uint32_t desc_id)
{
    QV a = qv_section(category), none = {0};
    for (int i = 0; i < qv_count(a); i++) {
        QV e = qv_at(a, i);
        if (qv_key(qv_get(e, "desc_id")) == desc_id)
            return e;
    }
    return none;
}

// --------------------------------------------------------------------------------------------- the part index
typedef struct {
    uint32_t type, full, shrt, parent;
    int src;
    uint32_t off, size;
} BEnt;

typedef struct {
    int64_t at;             // a raw pak on the disc: its first byte
    uint8_t * mem;          // or a pak in memory (unwrapped)
    uint32_t size;
} BSrc;

static struct {
    BEnt * e;
    int n, cap;
    BSrc src[32];
    int nsrc;
} bidx;

static void bidx_add_table(const uint8_t * tbl, uint32_t tn, int src)
{
    uint32_t last = qb(".last");
    for (uint32_t o = 0; o + 32 <= tn; o += 32) {
        uint32_t t = be32(tbl + o);
        if (t == last)
            break;
        if (bidx.n >= bidx.cap) {
            int c = bidx.cap ? bidx.cap * 2 : 4096;
            BEnt * g = realloc(bidx.e, (size_t)c * sizeof(BEnt));
            if (!g)
                return;
            bidx.e = g, bidx.cap = c;
        }
        bidx.e[bidx.n++] = (BEnt){t, be32(tbl + o + 16), be32(tbl + o + 20), be32(tbl + o + 24), src, o + be32(tbl + o + 4), be32(tbl + o + 8)};
    }
}

// a raw pak on the disc: only its records are read now, its entries when they're wanted
static void bidx_raw(Disc * d, const char * path)
{
    uint32_t sec = d->root, sz = d->root_size;
    bool is_dir = true;
    char part[128];
    const char * p = path;
    while (*p) {
        const char * s = strchr(p, '/');
        size_t n = s ? (size_t)(s - p) : strlen(p);
        if (n >= sizeof(part) || !is_dir)
            return;
        memcpy(part, p, n);
        part[n] = 0;
        if (!dir_find(d, sec, sz, part, &sec, &sz, &is_dir))
            return;
        p += n + (s ? 1 : 0);
    }
    if (is_dir || sz < 64 || bidx.nsrc >= 32)
        return;
    int64_t at = d->base + (int64_t)sec * 2048;
    uint32_t tn = 65536 < sz ? 65536 : sz;
    uint8_t * tbl = malloc(tn);
    if (!tbl || !rd(d, at, tbl, tn)) {
        free(tbl);
        return;
    }
    int src = bidx.nsrc++;
    bidx.src[src] = (BSrc){at, NULL, sz};
    bidx_add_table(tbl, tn, src);
    free(tbl);
}

static void bidx_mem(Disc * d, const char * path)
{
    uint32_t cs = 0, n = 0;
    uint8_t * m = disc_unpacked(d, path, &n);
    (void)cs;
    if (!m || bidx.nsrc >= 32) {
        free(m);
        return;
    }
    int src = bidx.nsrc++;
    bidx.src[src] = (BSrc){0, m, n};
    bidx_add_table(m, n, src);
}

static void bidx_free(void)
{
    for (int i = 0; i < bidx.nsrc; i++)
        free(bidx.src[i].mem);
    free(bidx.e);
    memset(&bidx, 0, sizeof(bidx));
}

// an entry's bytes, unwrapped ("GZ"); the caller frees them
static uint8_t * bent_read(Disc * d, const BEnt * e, uint32_t * size)
{
    const BSrc * s = &bidx.src[e->src];
    if ((uint64_t)e->off + e->size > s->size)
        return NULL;
    uint8_t * raw = malloc(e->size ? e->size : 1);
    if (!raw)
        return NULL;
    if (s->mem)
        memcpy(raw, s->mem + e->off, e->size);
    else if (!rd(d, s->at + e->off, raw, e->size)) {
        free(raw);
        return NULL;
    }
    if (e->size >= 16 && memcmp(raw, "GZ\0\0", 4) == 0) {
        uint32_t n = be32(raw + 4);
        uint8_t * out = n < (64u << 20) ? malloc(n ? n : 1) : NULL;
        z_stream z;
        memset(&z, 0, sizeof(z));
        if (out && inflateInit2(&z, -15) == Z_OK) {
            z.next_in = raw + 16;
            z.avail_in = e->size - 16;
            z.next_out = out;
            z.avail_out = n;
            int r = inflate(&z, Z_FINISH);
            inflateEnd(&z);
            if (r == Z_STREAM_END || r == Z_OK || r == Z_BUF_ERROR) {
                free(raw);
                *size = (uint32_t)z.total_out;
                return out;
            }
        }
        free(out);
        free(raw);
        return NULL;
    }
    *size = e->size;
    return raw;
}

static const BEnt * bidx_find(uint32_t shrt, uint32_t type)
{
    for (int i = 0; i < bidx.n; i++)
        if (bidx.e[i].shrt == shrt && bidx.e[i].type == type)
            return &bidx.e[i];
    return NULL;
}

static const BEnt * bidx_full(uint32_t full, uint32_t type)
{
    for (int i = 0; i < bidx.n; i++)
        if (bidx.e[i].full == full && bidx.e[i].type == type)
            return &bidx.e[i];
    return NULL;
}

// a mesh path's base name ("models/CAR/Male/M_Metl_Torso_Axel2.skin" -> "M_Metl_Torso_Axel2")
static void base_name(const char * path, char * out, size_t n)
{
    const char * b = path;
    for (const char * p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            b = p + 1;
    snprintf(out, n, "%s", b);
    char * dot = strrchr(out, '.');
    if (dot)
        *dot = 0;
}

// ------------------------------------------------------------------------------------------------ textures
typedef struct {
    uint32_t key;
    uint8_t * rgba;
    int w, h;
} BTex;

#define BSWAPS 16

// a swap's texture name as its key is made: with ".dds" (some are cut short at ".d", some have none)
static void swap_name(const char * in, char * out, size_t n)
{
    snprintf(out, n, "%s", in);
    size_t l = strlen(out);
    if (l > 2 && strcmp(out + l - 2, ".d") == 0)
        out[l - 2] = 0;
    if (!strstr(out, ".dds"))
        strncat(out, ".dds", n - strlen(out) - 1);
}

static struct {
    BTex t[256];
    int n;
    DImg * glob;            // global_model_tex's dictionaries (eyes, the skin's details)
    int nglob;
    uint8_t * glob_buf;
    uint32_t swap_from[BSWAPS], swap_to[BSWAPS];     // a rocker's own texture swaps (a body's other head)
    char swap_path[BSWAPS][200];                  // and where the one swapped in is: DATA/COMPRESSED/TEX's own file
    int nswap;
    Disc * disc;
} btex;

static void btex_clear(void)
{
    for (int i = 0; i < btex.n; i++)
        free(btex.t[i].rgba);
    btex.n = 0;
    btex.nswap = 0;
}

static void btex_globals(Disc * d)
{
    uint32_t cs = 0, n = 0;
    btex.glob_buf = disc_unpacked(d, "DATA/COMPRESSED/PAK/global_model_tex.pak.xen", &n);
    (void)cs;
    if (!btex.glob_buf)
        return;
    DEntry * e = malloc(512 * sizeof(DEntry));
    int ne = e ? pak_entries(btex.glob_buf, n, e, 512) : 0;
    btex.glob = malloc(512 * sizeof(DImg));
    for (int i = 0; btex.glob && i < ne; i++)
        if (e[i].type == qb(".tex"))
            btex.nglob += tex_dict(e[i].data, e[i].size, btex.glob + btex.nglob, 512 - btex.nglob);
    free(e);
}

static BTex * btex_keep(uint32_t key, DImg * im)
{
    if (!im->tried)
        img_decode(im);
    if (!im->rgba || btex.n >= 256)
        return NULL;
    BTex * t = &btex.t[btex.n++];
    t->key = key, t->w = im->w, t->h = im->h;
    t->rgba = im->rgba;
    im->rgba = NULL;
    im->tried = false;
    return t;
}

// a texture's own file on the disc ("tex/models/.../x.dds" -> DATA/COMPRESSED/TEX/models/.../x.img.xen)
static BTex * btex_loose(Disc * d, uint32_t key, const char * path)
{
    char p[300];
    const char * r = path;
    if (!strncasecmp(r, "tex/", 4) || !strncasecmp(r, "tex\\", 4))
        r += 4;
    snprintf(p, sizeof(p), "DATA/COMPRESSED/TEX/%s", r);
    for (char * q = p; *q; q++)
        if (*q == '\\')
            *q = '/';
    char * dot = strrchr(p, '.');
    if (dot && dot > strrchr(p, '/'))
        *dot = 0;
    strncat(p, ".img.xen", sizeof(p) - strlen(p) - 1);
    uint32_t cs = 0, n = 0;
    uint8_t * u = disc_unpacked(d, p, &n);
    (void)cs;
    BTex * t = NULL;
    if (u && n > 0x1000) {
        DImg im = {0};
        im.key = key, im.dict = u, im.dict_size = n, im.pos = 0, im.rel = 0x1000;
        t = btex_keep(key, &im);
        free(im.rgba);
    }
    free(u);
    return t;
}

// a texture by its key: decoded once a rocker; from the part's own dictionary, a lone .img among the paks, the global
// ones, or (a rocker's own swap) its own file
static BTex * btex_get(Disc * d, uint32_t key, DImg * dict, int ndict)
{
    const char * swap = NULL;
    for (int i = 0; i < btex.nswap; i++)
        if (btex.swap_from[i] == key)
            key = btex.swap_to[i], swap = btex.swap_path[i];
    for (int i = 0; i < btex.n; i++)
        if (btex.t[i].key == key)
            return &btex.t[i];
    for (int i = 0; i < ndict; i++)
        if (dict[i].key == key)
            return btex_keep(key, &dict[i]);
    const BEnt * e = bidx_full(key, qb(".img"));
    if (e) {
        uint32_t n = 0;
        uint8_t * b = bent_read(d, e, &n);
        BTex * t = NULL;
        if (b && n > 0x1000) {
            DImg im = {0};
            im.key = key, im.dict = b, im.dict_size = n, im.pos = 0, im.rel = 0x1000;
            t = btex_keep(key, &im);
            free(im.rgba);
        }
        free(b);
        if (t)
            return t;
    }
    for (int i = 0; i < btex.nglob; i++)
        if (btex.glob[i].key == key) {
            DImg im = btex.glob[i];
            return btex_keep(key, &im);
        }
    return swap ? btex_loose(d, key, swap) : NULL;
}

// a normal map, not a picture: red and green about the middle, blue all but gone (two-channel) or high (three)
static bool btex_normal(const BTex * t)
{
    if (!t || t->w * t->h < 64)
        return false;
    double m[3] = {0};
    long n = (long)t->w * t->h;
    for (long i = 0; i < n; i++)
        for (int c = 0; c < 3; c++)
            m[c] += t->rgba[i * 4 + c];
    for (int c = 0; c < 3; c++)
        m[c] /= n;
    return fabs(m[0] - 128) < 24 && fabs(m[1] - 128) < 24 && (m[2] < 16 || m[2] > 180);
}

// --------------------------------------------------------------------------------------------- skins
typedef struct {
    uint32_t key, shader, tex[8];
    int ntex;
    float c2[16][4];            // its shader's constants, a row each (tools/wt_mats.py names them)
    int nc2;
} BMat;

static bool mat_shine_first;    // tests, tools/wt_mats.py: as the shipped bake was made, the shine's picture taken first
// the shaders whose first picture is the colour (EnvMask_D_N_S_2ChkBox, D_S_3ChkBox_Pass0, Env_D_N_S_Decal_3ChkBox,
// D_3ChkBox_Pass0, D_N_S_4ChkBox: instruments, stands, the kit), the shine's after it: the skins' and
// D_N_S_1SeperateChnl have the normal map first, the colour second
static bool colour_first(uint32_t shader)
{
    return shader == 0xF4E6DB51u || shader == 0x67AA2AE2u || shader == 0x078B2497u || shader == 0xE0AB9772u || shader == 0x1F7A935Au;
}

// a material's picture: its colour slot, else the first there is; never a normal map
static BTex * mat_picture(Disc * d, const BMat * mat, DImg * dict, int nd, uint32_t * src)
{
    // (the kit's, the stands' and the mics' shine maps were taken for their colour: grey cymbals and shells)
    if (mat && mat->ntex && colour_first(mat->shader) && !mat_shine_first) {
        BTex * t = btex_get(d, mat->tex[0], dict, nd);
        if (t && t->w >= 16 && !btex_normal(t)) {
            if (src)
                *src = mat->tex[0];
            return t;
        }
    }
    for (int pass = 0; mat && pass < 2; pass++)
        for (int k = pass ? 0 : 1; k < mat->ntex; k++) {
            BTex * t = btex_get(d, mat->tex[k], dict, nd);
            if (t && t->w >= 16 && !btex_normal(t)) {
                if (src)
                    *src = mat->tex[k];
                return t;
            }
        }
    return NULL;
}

typedef struct {
    uint32_t mat;
    int nv, nt;
    float * pos, * nrm, * uv;
    uint8_t (*bones)[3];
    float (*w)[3];
    uint16_t * idx;
} BMesh;

typedef struct {
    BMat mats[64];
    int nmat;
    BMesh m[64];
    int nm;
} BSkin;

static void skin_free(BSkin * s)
{
    for (int i = 0; i < s->nm; i++) {
        free(s->m[i].pos);
        free(s->m[i].nrm);
        free(s->m[i].uv);
        free(s->m[i].bones);
        free(s->m[i].w);
        free(s->m[i].idx);
    }
    s->nm = 0;
}

static void hend3n(uint32_t v, float * n)
{
    int x = (int)(v & 0x7FF), y = (int)((v >> 11) & 0x7FF), z = (int)((v >> 22) & 0x3FF);
    x = x & 0x400 ? x - 0x800 : x, y = y & 0x400 ? y - 0x800 : y, z = z & 0x200 ? z - 0x400 : z;
    n[0] = x / 1023.0f, n[1] = y / 1023.0f, n[2] = z / 511.0f;
}

static bool skin_parse(const uint8_t * d, uint32_t size, BSkin * s)
{
    memset(s, 0, sizeof(*s));
    if (size < 0x40)
        return false;
    int nmat = be16(d + 0x22);
    uint32_t p = 0x30;
    for (int i = 0; i < nmat && i < 64; i++) {
        if (p + 0xD0 > size)
            return false;
        BMat * m = &s->mats[s->nmat++];
        m->key = be32(d + p), m->shader = be32(d + p + 0x70);
        uint32_t nt = be32(d + p + 0x88), ot = be32(d + p + 0x8C), n2 = be32(d + p + 0x80), o2 = be32(d + p + 0x84);
        for (uint32_t k = 0; k < nt && k < 8 && p + ot + 4 * k + 4 <= size; k++)
            m->tex[m->ntex++] = be32(d + p + ot + 4 * k);
        for (uint32_t k = 0; k < n2 && k < 16 && p + o2 + 16 * k + 16 <= size; k++, m->nc2++)
            for (int c = 0; c < 4; c++)
                m->c2[k][c] = bef(d + p + o2 + 16 * k + 4 * c);
        uint32_t step = be32(d + p + 0x94);
        if (step < 0xD0 || p + step > size)
            return false;
        p += step;
    }
    uint32_t sc = 0x20 + be32(d + 0x24);
    if (sc + 16 > size || be32(d + sc) != 0xBABEFACEu)
        return false;
    uint32_t B = sc + 8 + be32(d + sc + 4);
    if (B + 0x90 > size)
        return false;
    uint32_t nmesh = be32(d + B + 0x4C), om = be32(d + B + 0x80);
    for (uint32_t k = 0; k < nmesh && s->nm < 64; k++) {
        uint32_t mo = B + om + 0x70 * k;
        if (mo + 0x70 > size)
            break;
        uint32_t fl = be32(d + mo + 0x24), stride = be32(d + mo + 0x28) & 0xFF, cnt = be32(d + mo + 0x44);
        uint32_t ni = cnt >> 16, nv = cnt & 0xFFFF, prim = be32(d + mo + 0x64);
        if (!(fl & 0x80) || prim != 4 || !nv || ni < 3)
            continue;           // (only the skinned triangle lists: every character part is)
        uint32_t vo = B + be32(d + mo + 0x10) + 0x20, io = B + be32(d + mo + 0x58) + 0x20, sb = B + be32(d + mo + 0x5C);
        if (vo + nv * stride > size || io + ni * 2 > size || sb + 32 > size || be32(d + sb) != 0xCAFEBAB4u)
            continue;
        // the first UV set's place in stream 1
        uint32_t uvo = 0;
        bool uvh = (fl & 0x40) != 0, have_uv = false;
        {
            uint32_t off = 0;
            if (fl & 0x10)
                off += 4;
            if (fl & 0x4000)
                off += 4;
            for (uint32_t t = fl >> 16; t && !have_uv; t >>= 2)
                if (t & 3)
                    uvo = off, have_uv = true;
        }
        BMesh * m = &s->m[s->nm];
        memset(m, 0, sizeof(*m));
        m->mat = be32(d + mo + 0x34);
        m->nv = (int)nv, m->nt = (int)(ni / 3);
        m->pos = malloc(nv * 12), m->nrm = malloc(nv * 12), m->uv = calloc(nv, 8);
        m->bones = calloc(nv, 3), m->w = calloc(nv, 12), m->idx = malloc((size_t)m->nt * 6);
        if (!m->pos || !m->nrm || !m->uv || !m->bones || !m->w || !m->idx) {
            s->nm++;
            skin_free(s);
            return false;
        }
        for (uint32_t i = 0; i < (uint32_t)m->nt * 3; i++) {
            m->idx[i] = be16(d + io + 2 * i);
            if (m->idx[i] >= nv)
                m->idx[i] = 0;
        }
        for (uint32_t i = 0; have_uv && i < nv; i++) {
            const uint8_t * u = d + vo + i * stride + uvo;
            m->uv[i * 2] = uvh ? half(be16(u)) : bef(u);
            m->uv[i * 2 + 1] = uvh ? half(be16(u + 2)) : bef(u + 4);
        }
        uint32_t q = sb + 32, vi = 0;
        for (int nb = 0; nb < 4; nb++) {
            uint32_t groups = be32(d + sb + 16 + 4 * nb);
            for (uint32_t g = 0; g < groups; g++) {
                if (q + 16 > size)
                    break;
                uint32_t gv = be32(d + q);
                uint8_t bb[4];
                memcpy(bb, d + q + 4, 4);
                q += 12;
                if ((be32(d + q) & 0xFFFFFFF0u) != 0xFACEF000u)
                    break;
                q += 4;
                for (uint32_t j = 0; j < gv && vi < nv && q + 32 <= size; j++, vi++, q += 32) {
                    for (int c = 0; c < 3; c++)
                        m->pos[vi * 3 + c] = bef(d + q + 4 * c);
                    uint32_t ww = be32(d + q + 12);
                    float w0 = (ww & 0xFFFF) / 65535.0f, w1 = (ww >> 16) / 65535.0f;
                    hend3n(be32(d + q + 16), m->nrm + vi * 3);
                    int nbones = nb < 1 ? 1 : nb;
                    for (int c = 0; c < nbones; c++)
                        m->bones[vi][c] = bb[c];
                    m->w[vi][0] = nbones == 1 ? 1 : w0;
                    m->w[vi][1] = nbones == 1 ? 0 : nbones == 2 ? 1 - w0 : w1;
                    m->w[vi][2] = nbones == 3 ? fmaxf(0, 1 - w0 - w1) : 0;
                }
            }
        }
        if (vi != nv) {
            s->nm++;
            skin_free(s);
            return false;
        }
        s->nm++;
    }
    return s->nm > 0;
}

// ------------------------------------------------------------------------------------------- skeletons
#define BBONES 128
typedef struct {
    int n;
    uint32_t name[BBONES];
    int parent[BBONES];
    float t[BBONES][3], q[BBONES][4];      // the bind, as column vectors have it (the file's rotations conjugated)
    float ib[BBONES][12];                   // the inverse bind (3 x 4, columns)
} BSke;
static BSke cr_ske;           // the crowd's skeleton (global.pak's gh3_ped)

// the bones a part's own accessory skeleton placed (hair, chains...): World Tour moves them by its physics, never
// the clips (which have them on the pelvis): they ride the bone they hang from, as they were made
static bool bacc[BBONES];

static bool ske_parse(const uint8_t * d, uint32_t size, BSke * s)
{
    memset(s, 0, sizeof(*s));
    if (size < 48)
        return false;
    int n = be16(d + 6);
    if (n <= 0 || n > BBONES)
        return false;
    uint32_t o[8];
    for (int i = 0; i < 8; i++)
        o[i] = be32(d + 16 + 4 * i);
    if (o[0] + 4 * n > size || o[1] + 4 * n > size || o[5] + 64 * n > size || o[6] + 16 * n > size || o[7] + 16 * n > size)
        return false;
    s->n = n;
    for (int i = 0; i < n; i++)
        s->name[i] = be32(d + o[0] + 4 * i);
    for (int i = 0; i < n; i++) {
        uint32_t pk = be32(d + o[1] + 4 * i);
        s->parent[i] = -1;
        for (int j = 0; j < n && pk; j++)
            if (s->name[j] == pk)
                s->parent[i] = j;
        for (int c = 0; c < 3; c++)
            s->t[i][c] = bef(d + o[6] + 16 * i + 4 * c);
        for (int c = 0; c < 4; c++)
            s->q[i][c] = bef(d + o[7] + 16 * i + 4 * c);
        s->q[i][0] = -s->q[i][0], s->q[i][1] = -s->q[i][1], s->q[i][2] = -s->q[i][2];
        // the file's row-vector inverse bind, transposed: a column matrix
        float M[16];
        for (int k = 0; k < 16; k++)
            M[k] = bef(d + o[5] + 64 * i + 4 * k);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
                s->ib[i][r * 4 + c] = M[c * 4 + r];
    }
    return true;
}

static int ske_bone(const BSke * s, const char * name)
{
    uint32_t k = qb(name);
    for (int i = 0; i < s->n; i++)
        if (s->name[i] == k)
            return i;
    return -1;
}

// The same for a pose worked out every frame: the name's hash kept, and looked for first where it was the last time (sixty of these a
// frame, most of them printed into a buffer from their pieces before)
typedef struct {
    uint32_t key;
    int at;
} BoneAt;

static int bone_kept(const BSke * s, const char * name, BoneAt * b)
{
    if (!b->key)
        b->key = qb(name);
    const uint32_t k = b->key;
    const int was = __atomic_load_n(&b->at, __ATOMIC_RELAXED);
    if (was < s->n && s->name[was] == k)
        return was;
    for (int i = 0; i < s->n; i++)
        if (s->name[i] == k) {
            __atomic_store_n(&b->at, i, __ATOMIC_RELAXED);
            return i;
        }
    return -1;
}
#define BONE(s, name) __extension__({ static BoneAt kept_; bone_kept(s, "" name, &kept_); })

// both sides' limbs: [leg][right] the three joints
enum { LIMB_ROOT, LIMB_MID, LIMB_END };
static int limb_bone(const BSke * s, int leg, int right, int joint)
{
    static const char * const nm[2][2][3] = {{{"bone_bicep_l", "bone_forearm_l", "bone_palm_l"}, {"bone_bicep_r", "bone_forearm_r", "bone_palm_r"}},
                                             {{"bone_thigh_l", "bone_knee_l", "bone_ankle_l"}, {"bone_thigh_r", "bone_knee_r", "bone_ankle_r"}}};
    static BoneAt kept[2][2][3];
    return bone_kept(s, nm[leg][right][joint], &kept[leg][right][joint]);
}

// a part's accessory skeleton (desc's acc_skeleton, a "GZ" packed .ske of the whole body in cas_acc_bones) laid on
// the rocker's own: the bones the desc lists (acc_bones) as that skeleton has them, hung from its bones
static void acc_overlay(Disc * d, BSke * rs, QV desc)
{
    QV sk = qv_get(desc, "acc_skeleton"), list = qv_get(desc, "acc_bones");
    const BEnt * e = sk.t && qv_count(list) ? bidx_full(qv_key(sk), qb(".ske")) : NULL;
    uint32_t n = 0;
    uint8_t * raw = e ? bent_read(d, e, &n) : NULL;
    if (!raw)
        return;
    uint8_t * un = NULL;
    uint32_t un_n = 0;
    if (n > 16 && raw[0] == 'G' && raw[1] == 'Z') {
        un_n = be32(raw + 4);
        un = un_n && un_n < (1u << 20) ? malloc(un_n) : NULL;
        z_stream z;
        memset(&z, 0, sizeof(z));
        if (un && inflateInit2(&z, -15) == Z_OK) {
            z.next_in = raw + 16, z.avail_in = n - 16, z.next_out = un, z.avail_out = un_n;
            int r = inflate(&z, Z_FINISH);
            inflateEnd(&z);
            if (r != Z_STREAM_END || z.total_out != un_n) {
                free(un);
                un = NULL;
            }
        }
    }
    static BSke a;
    bool ok = ske_parse(un ? un : raw, un ? un_n : n, &a);
    free(un);
    free(raw);
    int got = 0;
    for (int i = 0; ok && i < qv_count(list); i++) {
        uint32_t k = qv_key(qv_at(list, i));
        int ia = -1, ir = -1, pr = -1;
        for (int j = 0; j < a.n; j++)
            ia = a.name[j] == k ? j : ia;
        for (int j = 0; j < rs->n; j++)
            ir = rs->name[j] == k ? j : ir;
        if (ia < 0 || ir < 0)
            continue;
        uint32_t pk = a.parent[ia] >= 0 ? a.name[a.parent[ia]] : 0;
        for (int j = 0; j < rs->n && pk; j++)
            pr = rs->name[j] == pk ? j : pr;
        if (pr < 0 || pr >= ir)
            continue;
        rs->parent[ir] = pr;
        memcpy(rs->t[ir], a.t[ia], 12);
        memcpy(rs->q[ir], a.q[ia], 16);
        memcpy(rs->ib[ir], a.ib[ia], 48);
        bacc[ir] = true;
        got++;
    }
    if (got)
        plat_log("disc band: %d accessory bones", got);
}

// ----------------------------------------------------------------------------------------------- clips
typedef struct {
    float f;
    float v[4];
} BKey;

typedef struct {
    uint32_t flags;
    float dur;
    int nb;
    BKey * rk[BBONES], * tk[BBONES];
    int nr[BBONES], nt[BBONES];
    uint16_t ar[BBONES], at[BBONES];    // the key each track was last read at: the next frame's is that one or the one after
} BClip;

// the first key at f or after (k[0].f < f): near where it was last found, or looked for (a performance has thousands)
static int key_at(const BKey * k, int n, float f, uint16_t * last)
{
    int i = *last;
    if (i >= 1 && i < n && k[i - 1].f < f) {
        if (k[i].f >= f)
            return i;
        if (i + 1 < n && k[i + 1].f >= f)
            return *last = (uint16_t)(i + 1);
    }
    i = 1;
    for (int hi = n; i < hi;) {
        int mid = (i + hi) / 2;
        if (k[mid].f < f)
            i = mid + 1;
        else
            hi = mid;
    }
    *last = (uint16_t)(i < 65535 ? i : 0);
    return i;
}

static void clip_free(BClip * c)
{
    for (int b = 0; b < BBONES; b++) {
        free(c->rk[b]);
        free(c->tk[b]);
    }
    memset(c, 0, sizeof(*c));
}

static bool clip_parse(const uint8_t * d, uint32_t size, BClip * c)
{
    memset(c, 0, sizeof(*c));
    const uint32_t a = 0x20;
    if (size < 0x100 || be32(d + a) != 0x68)
        return false;
    c->flags = be32(d + a + 4);
    c->dur = bef(d + a + 8);
    int nb = be16(d + a + 0xC);
    c->nb = nb > BBONES ? BBONES : nb;
    uint32_t oq = be32(d + a + 0x58), ot = be32(d + a + 0x5C), oqs = be32(d + a + 0x60), ots = be32(d + a + 0x64);
    if (oqs + 2 * nb > size || ots + 2 * nb > size || oq > size || ot > size)
        return false;
    bool single = (c->flags & 0x40) != 0, sep = (c->flags & 0x100) != 0;
    uint32_t o = oq;
    for (int b = 0; b < nb; b++) {
        uint32_t end = o + be16(d + oqs + 2 * b);
        if (end > size)
            return false;
        int cap = single ? (int)((end - o) / 16) + 1 : (int)((end - o) / 3) + 1;
        BKey * k = b < BBONES && end > o ? malloc((size_t)cap * sizeof(BKey)) : NULL;
        int n = 0;
        for (uint32_t p = o; p < end && k && n < cap;) {
            if (single) {
                for (int i = 0; i < 4; i++)
                    k[n].v[i] = bef(d + p + 4 * i);
                k[n].f = 0;
                k[n].v[0] = -k[n].v[0], k[n].v[1] = -k[n].v[1], k[n].v[2] = -k[n].v[2];
                n++, p += 16;
                continue;
            }
            uint32_t st = p, fr = 0;
            if (sep)
                fr = be16(d + p), p += 2;
            uint16_t w = be16(d + p);
            p += 2;
            if (!sep)
                fr = w & 0x7FF;
            int cc[3] = {0, 0, 0};
            if (!(w & 0x4000)) {
                for (int i = 0; i < 3; i++)
                    cc[i] = (int16_t)be16(d + p + 2 * i);
                p += 6;
            } else if (!(w & 0x3800))
                p += 1;
            else {
                static const uint16_t bits[3] = {0x2000, 0x1000, 0x0800};
                for (int i = 0; i < 3; i++)
                    if (w & bits[i])
                        cc[i] = d[p++];
                    else {
                        p += (p - st) & 1;
                        cc[i] = (int16_t)be16(d + p);
                        p += 2;
                    }
            }
            p += (p - st) & 1;
            float x = cc[0] / 32768.0f, y = cc[1] / 32768.0f, z = cc[2] / 32768.0f, n2 = x * x + y * y + z * z;
            k[n].f = (float)fr;
            // conjugated, as the skeleton's (column vectors)
            k[n].v[0] = -x, k[n].v[1] = -y, k[n].v[2] = -z, k[n].v[3] = sqrtf(fmaxf(0, 1 - n2));
            n++;
        }
        if (b < BBONES)
            c->rk[b] = k, c->nr[b] = n;
        else
            free(k);
        o = end;
    }
    o = ot;
    for (int b = 0; b < nb; b++) {
        uint32_t end = o + be16(d + ots + 2 * b);
        if (end > size)
            return false;
        int cap = (int)((end - o) / 2) + 2;
        BKey * k = b < BBONES && end > o ? malloc((size_t)cap * sizeof(BKey)) : NULL;
        int n = 0;
        for (uint32_t p = o; p < end && k && n < cap;) {
            if (single) {
                for (int i = 0; i < 3; i++)
                    k[n].v[i] = bef(d + p + 4 * i);
                k[n].f = 0;
                n++, p += 16;
                continue;
            }
            uint8_t bb = d[p++];
            float fr;
            if (bb & 0x40)
                fr = (float)(bb & 0x3F);
            else
                fr = (float)(int16_t)be16(d + p), p += 2;
            if (bb & 0x80) {
                if (n)
                    memcpy(k[n].v, k[n - 1].v, 12);
                p += p & 1;
            } else {
                uint32_t al = (p + 15) & ~15u;
                if (al + 12 > size)
                    break;
                for (int i = 0; i < 3; i++)
                    k[n].v[i] = bef(d + al + 4 * i);
                p = al + 12;
            }
            k[n].f = fr;
            n++;
        }
        if (b < BBONES)
            c->tk[b] = k, c->nt[b] = n;
        else
            free(k);
        o = end;
    }
    return true;
}

static int clip_frames(const BClip * c)
{
    return (int)(c->dur * 60 + 0.5f);
}

// A clip cut to what a song plays of it (song/clips/<key>.bka): each bone's keys from the last before f0 to the first
// after f1, their frames from f0 (in half frames, 60 a second). Small: a track that never moves is one key; a key the
// keys either side already give (within half a degree, 3 mm) is left out; rotations 3 x 16 bits (the 4th from them,
// kept positive), translations 16 bits (a quarter millimetre, +-8 m). A moment plays a few seconds of a clip half a
// minute long: whole, World Tour's moments were 200 MB; cut as floats, 82
static float key_err(const BKey * a, const BKey * b, const BKey * m, bool rot)
{
    float t = (m->f - a->f) / fmaxf(1e-6f, b->f - a->f), v[4], e = 0;
    if (rot) {
        float s = a->v[0] * b->v[0] + a->v[1] * b->v[1] + a->v[2] * b->v[2] + a->v[3] * b->v[3] < 0 ? -1.0f : 1.0f, l = 0;
        for (int c = 0; c < 4; c++)
            v[c] = a->v[c] * (1 - t) + s * b->v[c] * t, l += v[c] * v[c];
        l = 1 / sqrtf(fmaxf(l, 1e-12f));
        float d = 0;
        for (int c = 0; c < 4; c++)
            d += v[c] * l * m->v[c];
        d = fminf(1, fabsf(d));
        return 2 * acosf(d);            // radians between
    }
    for (int c = 0; c < 3; c++) {
        float x = a->v[c] * (1 - t) + b->v[c] * t - m->v[c];
        e += x * x;
    }
    return sqrtf(e);
}

static bool clip_cut_write(const BClip * c, float f0, float f1, const char * path)
{
    FILE * f = fopen(path, "wb");
    if (!f)
        return false;
    float dur = (f1 - f0) / 60;
    int32_t h[2] = {c->nb, (int32_t)c->flags};       // (flags: 0x40, translations whole, not from the bind)
    bool ok = fwrite("BKA2", 4, 1, f) == 1 && fwrite(h, 8, 1, f) == 1 && fwrite(&dur, 4, 1, f) == 1;
    static int keep[8192];
    for (int b = 0; ok && b < c->nb && b < BBONES; b++) {
        for (int kind = 0; kind < 2 && ok; kind++) {
            bool rot = kind == 0;
            const BKey * k = rot ? c->rk[b] : c->tk[b];
            int n = rot ? c->nr[b] : c->nt[b], i0 = 0, i1 = n;
            while (i0 + 1 < n && k[i0 + 1].f <= f0)
                i0++;
            while (i1 - 1 > i0 && k[i1 - 2].f >= f1)
                i1--;
            int nk = 0;
            if (n && i1 > i0) {
                // a track that stays put: its first key
                float spread = 0;
                for (int i = i0 + 1; i < i1; i++)
                    spread = fmaxf(spread, key_err(&k[i0], &k[i0], &k[i], rot));
                keep[nk++] = i0;
                if (spread > (rot ? 0.002f : 0.001f)) {
                    int p = i0;
                    for (int q = i0 + 1; q < i1 && nk < 8190;) {
                        // as far on as the keys between come back from p and the next within the tolerance
                        int r = q + 1;
                        bool fine = r < i1;
                        for (int m = p + 1; fine && m < r; m++)
                            fine = key_err(&k[p], &k[r], &k[m], rot) < (rot ? 0.01f : 0.003f);
                        if (fine) {
                            q = r;
                            continue;
                        }
                        keep[nk++] = q;
                        p = q;
                        q = p + 1;
                    }
                    if (keep[nk - 1] != i1 - 1 && nk < 8191)
                        keep[nk++] = i1 - 1;
                }
            }
            uint16_t cnt = (uint16_t)nk;
            ok = fwrite(&cnt, 2, 1, f) == 1;
            for (int a = 0; ok && a < nk; a++) {
                const BKey * kk = &k[keep[a]];
                float fr = (kk->f - f0) * 2;
                int16_t w[4];
                w[0] = (int16_t)(fr < -32767 ? -32767 : fr > 32767 ? 32767 : fr);
                if (rot) {
                    float sg = kk->v[3] < 0 ? -1.0f : 1.0f;
                    for (int c2 = 0; c2 < 3; c2++)
                        w[1 + c2] = (int16_t)lrintf(fmaxf(-1, fminf(1, sg * kk->v[c2])) * 32767);
                } else
                    for (int c2 = 0; c2 < 3; c2++)
                        w[1 + c2] = (int16_t)lrintf(fmaxf(-8, fminf(8, kk->v[c2])) * 4096);
                ok = fwrite(w, 8, 1, f) == 1;
            }
        }
    }
    if (fclose(f) != 0 || !ok) {
        remove(path);
        return false;
    }
    return true;
}

static bool clip_cut_read(const uint8_t * d, uint32_t n, BClip * c)
{
    memset(c, 0, sizeof(*c));
    if (n < 16 || memcmp(d, "BKA2", 4))
        return false;
    int32_t nb;
    memcpy(&nb, d + 4, 4);
    memcpy(&c->flags, d + 8, 4);
    memcpy(&c->dur, d + 12, 4);
    if (nb <= 0 || nb > BBONES)
        return false;
    c->nb = nb;
    uint32_t o = 16;
    for (int b = 0; b < nb; b++)
        for (int kind = 0; kind < 2; kind++) {
            if (o + 2 > n)
                return false;
            uint16_t cnt;
            memcpy(&cnt, d + o, 2);
            o += 2;
            if (o + (uint32_t)cnt * 8 > n)
                return false;
            BKey * k = cnt ? malloc((size_t)cnt * sizeof(BKey)) : NULL;
            if (cnt && !k)
                return false;
            for (int i = 0; i < cnt; i++, o += 8) {
                int16_t w[4];
                memcpy(w, d + o, 8);
                k[i].f = w[0] * 0.5f;
                if (!kind) {
                    float x = w[1] / 32767.0f, y = w[2] / 32767.0f, z = w[3] / 32767.0f;
                    k[i].v[0] = x, k[i].v[1] = y, k[i].v[2] = z;
                    k[i].v[3] = sqrtf(fmaxf(0, 1 - x * x - y * y - z * z));
                } else
                    for (int c2 = 0; c2 < 3; c2++)
                        k[i].v[c2] = w[1 + c2] / 4096.0f;
            }
            if (kind)
                c->tk[b] = k, c->nt[b] = cnt;
            else
                c->rk[b] = k, c->nr[b] = cnt;
        }
    return true;
}

// a bone's rotation (true) and translation (true) at a frame (60 a second), where the clip has them
static bool clip_rot(const BClip * c, int b, float f, float q[4])
{
    if (b >= c->nb || !c->nr[b])
        return false;
    const BKey * k = c->rk[b];
    int n = c->nr[b];
    if (f <= k[0].f || n == 1) {
        memcpy(q, k[0].v, 16);
        return true;
    }
    const int i = key_at(k, n, f, (uint16_t *)&c->ar[b]);
    if (i >= n) {
        memcpy(q, k[n - 1].v, 16);
        return true;
    }
    float t = (f - k[i - 1].f) / fmaxf(1e-6f, k[i].f - k[i - 1].f), s = 1;
    if (k[i - 1].v[0] * k[i].v[0] + k[i - 1].v[1] * k[i].v[1] + k[i - 1].v[2] * k[i].v[2] + k[i - 1].v[3] * k[i].v[3] < 0)
        s = -1;
    float l = 0;
    for (int c2 = 0; c2 < 4; c2++) {
        q[c2] = k[i - 1].v[c2] * (1 - t) + s * k[i].v[c2] * t;
        l += q[c2] * q[c2];
    }
    l = 1 / sqrtf(fmaxf(l, 1e-12f));
    for (int c2 = 0; c2 < 4; c2++)
        q[c2] *= l;
    return true;
}

static bool clip_pos(const BClip * c, int b, float f, float v[3])
{
    if (b >= c->nb || !c->nt[b])
        return false;
    const BKey * k = c->tk[b];
    int n = c->nt[b];
    if (f <= k[0].f || n == 1) {
        memcpy(v, k[0].v, 12);
        return true;
    }
    const int i = key_at(k, n, f, (uint16_t *)&c->at[b]);
    if (i >= n) {
        memcpy(v, k[n - 1].v, 12);
        return true;
    }
    float t = (f - k[i - 1].f) / fmaxf(1e-6f, k[i].f - k[i - 1].f);
    for (int c2 = 0; c2 < 3; c2++)
        v[c2] = k[i - 1].v[c2] * (1 - t) + k[i].v[c2] * t;
    return true;
}

// ------------------------------------------------------------------------------------------------- posing
// A rocker's own build on the poses made as they play. World Tour's people are one skeleton made over: Lars a head broader with half as much again round the chest, Axel's arms, Riki's legs like sticks,
// Midori and Aaron a hand shorter than the rest. Their models' own frames have that in them; every live pose - nearly the whole of a song - was the plain skeleton's, and they all played with one body
// (a drummer grew by a fourteenth at his first note). What it is can be read back from any frame of the model (disc_build_note)
typedef struct {
    float u;                            // how big they are, all of them
    float dt[BBONES][3], tr[BBONES];    // each joint's place moved by so much, and then this much further from the one it's on
    float all[BBONES][3];               // and how big what's on it is, along its own three axes
    uint8_t has[BBONES];                // 1: its place, 2: its size, 4: not just carried along by the bone it's on
} LiveBuild;

typedef struct {
    const BSke * s;
    const LiveBuild * lb;               // (NULL: made as the maker has it, bshape)
    float lq[BBONES][4], lt[BBONES][3];
    float wq[BBONES][4], wt[BBONES][3];
    // what wq and wt were last worked out from (pose_world does only what changed): none yet after pose_bind
    int have;                           // bshape_gen then, 0: nothing
    float hq[BBONES][4], ht[BBONES][3];
} BPose;

static void qnorm(float q[4])
{
    float l = 1 / sqrtf(fmaxf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], 1e-12f));
    for (int i = 0; i < 4; i++)
        q[i] *= l;
}

// one a hair off already (two unit turns multiplied): the root's first step is all of it, no division nor square root
static inline void qnorm_near(float q[4])
{
    const float l2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], l = 1.5f - 0.5f * l2;
    if (l2 < 0.99f || l2 > 1.01f) {
        qnorm(q);
        return;
    }
    for (int i = 0; i < 4; i++)
        q[i] *= l;
}

// whose each live skeleton is
static struct {
    const BSke * s;
    LiveBuild * b;
} live_of[96];
static int nlive_of;

static const LiveBuild * live_build_of(const BSke * s)
{
    for (int i = 0; i < nlive_of; i++)
        if (live_of[i].s == s)
            return live_of[i].b;
    return NULL;
}

static void live_forget(const BSke * s)
{
    for (int i = 0; i < nlive_of; i++)
        if (live_of[i].s == s) {
            free(live_of[i].b);
            live_of[i] = live_of[--nlive_of];
            return;
        }
}

// the builds of the last few models read in, by their names
static struct {
    char who[40];
    bool on;
    float u, dt[BBONES][3], all[BBONES][3];
} build_seen[10];
static int build_next;

// a live skeleton's: this rocker's, or plain. seat: a drummer's (the kit, the stool and what they hold are the size they are, whoever sits there)
static void live_build(const BSke * s, const char * rocker, bool seat)
{
    live_forget(s);
    if (nlive_of >= (int)(sizeof(live_of) / sizeof(live_of[0])))
        return;
    LiveBuild * b = malloc(sizeof(LiveBuild));
    if (!b)
        return;
    int at = -1;
    for (size_t i = 0; rocker && i < sizeof(build_seen) / sizeof(build_seen[0]); i++)
        if (build_seen[i].on && !strcmp(build_seen[i].who, rocker))
            at = (int)i;
#ifndef __vita__
    if (getenv("GHV_NOBUILD"))
        at = -1;                        // tests: everybody the plain skeleton, as before
#endif
    b->u = at < 0 ? 1 : build_seen[at].u;
    for (int i = 0; i < BBONES; i++) {
        const int pa = i < s->n ? s->parent[i] : -1;
        const bool top = pa < 0 || pa >= i, off_kit = seat && pa == 0;
        b->tr[i] = top || off_kit ? 1 : b->u;
        for (int k = 0; k < 3; k++) {
            b->dt[i][k] = at < 0 || i < 1 || i > 111 ? 0 : build_seen[at].dt[i][k];
            b->all[i][k] = at < 0 ? 1 : off_kit && i > 1 ? 1 : i > 111 ? b->u : build_seen[at].all[i][k];
        }
        const float * a = b->all[i], * d = b->dt[i];
        const bool moved = b->tr[i] != 1 || d[0] != 0 || d[1] != 0 || d[2] != 0, sized = a[0] != 1 || a[1] != 1 || a[2] != 1;
        // (one that stands as it's bound to the bone it's on has the same matrix, if they're one size)
        bool rides = !top && d[0] == 0 && d[1] == 0 && d[2] == 0;
        for (int k = 0; k < 3 && rides; k++)
            rides = fabsf(a[k] - b->tr[i]) < 1e-5f && fabsf(b->all[pa][k] - b->tr[i]) < 1e-5f;
        b->has[i] = (uint8_t)((moved ? 1 : 0) | (sized ? 2 : 0) | (rides ? 0 : 4));
    }
    live_of[nlive_of].s = s, live_of[nlive_of++].b = b;
}

static void pose_bind(BPose * p, const BSke * s)
{
    p->s = s;
    p->lb = live_build_of(s);
    p->have = 0;
    memcpy(p->lq, s->q, sizeof(p->lq));
    memcpy(p->lt, s->t, sizeof(p->lt));
}

static const char * dbg_name(uint32_t k);
static void pose_clip(BPose * p, const BClip * c, float f, bool diff)
{
    for (int b = 0; b < p->s->n; b++) {
        float q[4], t[3];
        if (bacc[b])
            continue;
        if (clip_rot(c, b, f, q)) {
            if (diff) {
                float o[4];
                qmul(q, p->lq[b], o);
                memcpy(p->lq[b], o, 16);
            } else
                memcpy(p->lq[b], q, 16);
            qnorm_near(p->lq[b]);
        }
        if (clip_pos(c, b, f, t)) {
            for (int k = 0; k < 3; k++)
                p->lt[b][k] = diff ? p->lt[b][k] + t[k] : (c->flags & 0x40) ? t[k] : p->s->t[b][k] + t[k];
#ifndef __vita__
            if (getenv("GHV_LENLOG") && !diff) {
                float * u = p->lt[b], lc = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), * r = p->s->t[b];
                float lr = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                static uint8_t said[BBONES];
                if (lr > 0.02f && fabsf(lc - lr) > 0.05f * lr && !said[b]) {
                    said[b] = 1;
                    const char * nm = dbg_name(p->s->name[b]);
                    fprintf(stderr, "len bone %d %s rest %.3f clip %.3f flags %x\n", b, nm ? nm : "?", lr, lc, c->flags);
                }
            }
#endif
        }
    }
}

// the rocker's own build (Create-a-Rocker's face sliders and physique): on each bone an extra move, turn and scale
// in its own axes (x along the bone), the scale passed on to the bones under it or not (no_propagate). Applied to
// every pose, so the IK and every baked frame see the same body; all zero / one: World Tour's plain skeleton
static struct {
    bool on;
    float dt[BBONES][3], dq[BBONES][4], sc[BBONES][3];
    bool keep[BBONES];                  // the scale stays on this bone alone
    float ws[BBONES][3];                // (each pose: the scale each bone hands down)
} bshape;
static int bshape_gen = 1;              // one more each time it changes
static const BSke * bshape_ws;          // the skeleton its ws were last handed down

static void shape_clear(void)
{
    bshape_gen++;
    memset(&bshape, 0, sizeof(bshape));
    for (int b = 0; b < BBONES; b++) {
        bshape.dq[b][3] = 1;
        for (int k = 0; k < 3; k++)
            bshape.sc[b][k] = bshape.ws[b][k] = 1;
    }
}

// Only the bones whose own place changed since the last time, and those under them: bending an arm onto a guitar asks for
// the pose five times over, and four fifths of the work was the legs, the face and the other hand again
static inline bool bone_same(const float * q0, const float * q1, const float * t0, const float * t1)
{
    // (seven words looked at in place: two calls of memcmp for each of 128 bones, sixteen times a pose, were a third of it)
    uint32_t a[7], b[7], d = 0;
    memcpy(a, q0, 16), memcpy(a + 4, t0, 12), memcpy(b, q1, 16), memcpy(b + 4, t1, 12);
    for (int i = 0; i < 7; i++)
        d |= a[i] ^ b[i];
    return d == 0;
}

// bone i where its parent has it now (the parent's own place is right)
static inline void bone_world(BPose * p, int i)
{
    const int pa = p->s->parent[i];
    float lq[4], lt[3];
    memcpy(lq, p->lq[i], 16);
    memcpy(lt, p->lt[i], 12);
    if (p->lb) {
        if (p->lb->has[i] & 1)
            for (int k = 0; k < 3; k++)
                lt[k] = (lt[k] + p->lb->dt[i][k]) * p->lb->tr[i];
    } else if (bshape.on) {
        qmul(p->lq[i], bshape.dq[i], lq);
        qnorm(lq);
        for (int k = 0; k < 3; k++) {
            lt[k] += bshape.dt[i][k];
            // the parent's handed-down scale stretches the way to this joint
            lt[k] *= pa >= 0 && pa < i ? bshape.ws[pa][k] : 1;
            bshape.ws[i][k] = (pa >= 0 && pa < i ? bshape.ws[pa][k] : 1) * (bshape.keep[i] ? 1 : bshape.sc[i][k]);
        }
    }
    if (pa < 0 || pa >= i) {
        memcpy(p->wq[i], lq, 16);
        memcpy(p->wt[i], lt, 12);
        return;
    }
    qmul(p->wq[pa], lq, p->wq[i]);
    qnorm_near(p->wq[i]);
    float r[3];
    qrot(p->wq[pa], lt, r);
    for (int k = 0; k < 3; k++)
        p->wt[i][k] = p->wt[pa][k] + r[k];
}

// one bone's place and nobody else's: it and what it stands on, up from the root (what's under it isn't brought along till pose_world,
// which sees it changed: hq and ht are left as they were)
static void bone_up(BPose * p, int b)
{
    int up[16], n = 0;
    for (; b >= 0 && n < 16; b = p->s->parent[b])
        up[n++] = b;
    while (n)
        bone_world(p, up[--n]);
}

static void pose_world_do(BPose * p, bool all)
{
    uint8_t redo[BBONES];
    for (int i = 0; i < p->s->n; i++) {
        int pa = p->s->parent[i];
        redo[i] = all || (pa >= 0 && pa < i && redo[pa]) || !bone_same(p->hq[i], p->lq[i], p->ht[i], p->lt[i]);
        if (!redo[i])
            continue;
        memcpy(p->hq[i], p->lq[i], 16);
        memcpy(p->ht[i], p->lt[i], 12);
        bone_world(p, i);
    }
}

static void pose_world(BPose * p)
{
    bool all = p->have != bshape_gen || (bshape.on && bshape_ws != p->s);
#ifndef __vita__
    static int chk = -1;
    if (chk < 0)
        chk = getenv("GHV_POSEALL") ? 2 : getenv("GHV_POSECHK") ? 1 : 0;      // tests: always all of it; both, compared
    all |= chk == 2;
#endif
    pose_world_do(p, all);
    p->have = bshape_gen;
    bshape_ws = p->s;
#ifndef __vita__
    if (chk == 1) {
        static BPose q;
        static long calls, bad;
        q = *p;
        pose_world_do(&q, true);
        calls++;
        size_t n = (size_t)p->s->n;
        if (memcmp(q.wq, p->wq, n * 16) || memcmp(q.wt, p->wt, n * 12))
            bad++;
        if (calls % 20000 == 0 || (bad && calls % 500 == 0))
            plat_log("posechk: %ld poses, %ld not the same", calls, bad);
    }
#endif
}

static void qconj(const float q[4], float o[4])
{
    o[0] = -q[0], o[1] = -q[1], o[2] = -q[2], o[3] = q[3];
}

// a joint put exactly at a world point (its local translation moved, its parent left alone): World Tour's hand targets
// sit on the instrument, and the arm's own reach is short of them, so the two-bone solve left the hand short of the
// strings, waving beside the guitar. Aiming the arm first keeps its direction natural; this takes the wrist the rest
// of the way, so the hand is ON the guitar. (The singer's mic is hung on a hand with this too.)
static void set_world_pos(BPose * p, int i, const float at[3])
{
    int pa = p->s->parent[i];
    if (pa < 0) {
        memcpy(p->lt[i], at, 12);
        return;
    }
    float d[3] = {at[0] - p->wt[pa][0], at[1] - p->wt[pa][1], at[2] - p->wt[pa][2]}, c[4], l[3];
    qconj(p->wq[pa], c);
    qrot(c, d, l);
    for (int k = 0; k < 3; k++)
        p->lt[i][k] = p->lb ? l[k] / p->lb->tr[i] - p->lb->dt[i][k] : bshape.on ? l[k] / (bshape.ws[pa][k] != 0 ? bshape.ws[pa][k] : 1) - bshape.dt[i][k] : l[k];
}

static void set_world_rot(BPose * p, int i, const float q[4])
{
    int pa = p->s->parent[i];
    if (pa < 0) {
        memcpy(p->lq[i], q, 16);
        return;
    }
    float c[4];
    qconj(p->wq[pa], c);
    qmul(c, q, p->lq[i]);
    qnorm(p->lq[i]);
}

static void qfrom_dirs(const float a0[3], const float b0[3], float q[4])
{
    float a[3], b[3], la = sqrtf(a0[0] * a0[0] + a0[1] * a0[1] + a0[2] * a0[2]), lb = sqrtf(b0[0] * b0[0] + b0[1] * b0[1] + b0[2] * b0[2]);
    if (la < 1e-6f || lb < 1e-6f) {
        q[0] = q[1] = q[2] = 0, q[3] = 1;
        return;
    }
    for (int k = 0; k < 3; k++)
        a[k] = a0[k] / la, b[k] = b0[k] / lb;
    float c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    float dd = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (dd < -0.9999f) {
        // (the other way altogether: half a turn, about anything square to it. It was always about the upright: the hand of an arm that had to come right round was
        // put down upside down of where it goes for a picture, a metre off)
        const int k = fabsf(a[0]) < 0.6f ? 0 : fabsf(a[2]) < 0.6f ? 2 : 1;
        float e[3] = {k == 0, k == 1, k == 2};
        q[0] = a[1] * e[2] - a[2] * e[1], q[1] = a[2] * e[0] - a[0] * e[2], q[2] = a[0] * e[1] - a[1] * e[0], q[3] = 0;
        qnorm(q);
        return;
    }
    q[0] = c[0], q[1] = c[1], q[2] = c[2], q[3] = 1 + dd;
    qnorm(q);
}

// b0 and b1 turned so b2's joint reaches the target, the bend kept in its own plane
// (the places of the pose are right when it begins, and the three bones' when it ends: theirs alone are worked out again on the way. The
// whole body was, twenty-nine times a pose)
// crease: which way the middle joint folds about its own z, +1 an elbow, -1 a knee. World Tour's clips turn the upper arm and leave the
// bend to this; the men's elbows are modelled 3 degrees bent, and the plane to bend in was read from that. The women's are modelled dead
// straight: theirs was read from rounding, and their elbows went any way at all, into their own chests as a rule - "the arms are a bit
// broken and go insiide the body" (the user)
static void two_bone_at(BPose * p, int b0, int b1, int b2, const float target[3], float crease)
{
    if (b0 < 0 || b1 < 0 || b2 < 0)
        return;
    float S[3], E[3], X[3], es[3], ex[3], st[3];
    memcpy(S, p->wt[b0], 12), memcpy(E, p->wt[b1], 12), memcpy(X, p->wt[b2], 12);
    for (int k = 0; k < 3; k++)
        es[k] = S[k] - E[k], ex[k] = X[k] - E[k], st[k] = target[k] - S[k];
    float a = sqrtf(es[0] * es[0] + es[1] * es[1] + es[2] * es[2]), b = sqrtf(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]);
    float dist = sqrtf(st[0] * st[0] + st[1] * st[1] + st[2] * st[2]);
    if (a < 1e-5f || b < 1e-5f)
        return;
    dist = fminf(fmaxf(dist, fabsf(a - b) + 1e-4f), a + b - 1e-4f);
    float n[3] = {-es[1] * ex[2] + es[2] * ex[1], -es[2] * ex[0] + es[0] * ex[2], -es[0] * ex[1] + es[1] * ex[0]};
    float ln = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    static int noise = -1;
#ifndef __vita__
    if (noise < 0)
        noise = getenv("GHV_ANYELBOW") != NULL;         // tests: from rounding, as before
#else
    noise = 0;
#endif
    if (ln < (noise ? 1e-6f : 0.02f * a * b)) {
        const float z[3] = {0, 0, crease};
        qrot(p->wq[b1], z, n);
        ln = 1;
    }
    for (int k = 0; k < 3; k++)
        n[k] /= ln;
    float cur = acosf(fmaxf(-1, fminf(1, (es[0] * ex[0] + es[1] * ex[1] + es[2] * ex[2]) / (a * b))));
    float want = acosf(fmaxf(-1, fminf(1, (a * a + b * b - dist * dist) / (2 * a * b))));
    float ang = want - cur, s2 = sinf(-ang / 2), qa[4] = {n[0] * s2, n[1] * s2, n[2] * s2, cosf(-ang / 2)}, nq[4];
    qmul(qa, p->wq[b1], nq);
    set_world_rot(p, b1, nq);
    bone_world(p, b1), bone_world(p, b2);
    float sx[3];
    for (int k = 0; k < 3; k++)
        sx[k] = p->wt[b2][k] - S[k];
    float qs[4];
    qfrom_dirs(sx, st, qs);
    qmul(qs, p->wq[b0], nq);
    set_world_rot(p, b0, nq);
    bone_world(p, b0), bone_world(p, b1), bone_world(p, b2);
}

// a vector (x, y, z) or one number for all three
#ifndef __vita__
// tests: a value printed, structs and arrays all the way down (keys in hex, strings as they are)
static void qv_dump(QV v, int depth)
{
    if (depth > 10)
        return;
    if (v.t == 0x0A) {
        uint32_t it = 0, k;
        QV m;
        while (qv_member(v, &it, &k, &m)) {
            fprintf(stderr, "%*s%08x:", depth * 2, "", k);
            if (m.t == 0x0A || m.t == 0x0C) {
                fprintf(stderr, "\n");
                qv_dump(m, depth + 1);
            } else
                qv_dump(m, -1);
        }
    } else if (v.t == 0x0C) {
        int n = qv_count(v);
        for (int i = 0; i < n; i++) {
            QV x = qv_at(v, i);
            fprintf(stderr, "%*s[%d]", (depth < 0 ? 0 : depth) * 2, "", i);
            if (x.t == 0x0A || x.t == 0x0C) {
                fprintf(stderr, "\n");
                qv_dump(x, depth + 1);
            } else
                qv_dump(x, -1);
        }
    } else {
        const char * str = qv_str(v);
        fprintf(stderr, " t%02x %08x %s\n", v.t, v.v, str ? str : "");
    }
}
#endif

static bool qv_vec3(QV v, float o[3])
{
    if (v.t == 0x06 && v.v + 16 <= v.n) {
        for (int k = 0; k < 3; k++) {
            uint32_t u = be32(v.d + v.v + 4 + 4 * k);
            memcpy(&o[k], &u, 4);
        }
        return true;
    }
    if (v.t == 0x01 || v.t == 0x02) {
        o[0] = o[1] = o[2] = qv_num(v, 0);
        return true;
    }
    return false;
}

// a struct's "(flag) = name"
static bool qv_flag(QV st, const char * name)
{
    uint32_t it = 0, key, want = qb(name);
    QV val;
    while (qv_member(st, &it, &key, &val))
        if (key == 0 && (val.t == 0x0D || val.t == 0x1A) && val.v == want)
            return true;
    return false;
}

// a flag on the struct or on one of the structs its flags name (as qv_get_d looks members up)
static bool qv_flag_deep(QV st, const char * name, int depth)
{
    if (qv_flag(st, name))
        return true;
    uint32_t it = 0, key;
    QV val;
    while (depth < 3 && qv_member(st, &it, &key, &val))
        if (key == 0 && (val.t == 0x0D || val.t == 0x1A) && qv_flag_deep(qv_section(val.v), name, depth + 1))
            return true;
    return false;
}

// degrees about x, y, z (each in the bone's own axes, x first) as a turn
static void euler_q(const float e[3], float q[4])
{
    float o[4] = {0, 0, 0, 1};
    for (int a = 0; a < 3; a++) {
        float h = e[a] * 3.14159265f / 360, r[4] = {0, 0, 0, cosf(h)}, t[4];
        r[a] = sinf(h);
        qmul(o, r, t);
        memcpy(o, t, 16);
    }
    memcpy(q, o, 16);
}

// one bone's change: scaling (added to 1), translation (metres), rotation (degrees), each at fraction f of the way
// from "from" to "to" (direct: a physique's own "value")
static void shape_bone(const BSke * s, QV entry, float f, bool direct)
{
    int b = -1;
    uint32_t bk = qv_key(qv_get(entry, "Bone"));
    for (int i = 0; i < s->n && b < 0; i++)
        if (s->name[i] == bk)
            b = i;
    if (b < 0)
        return;
    static const char * const kinds[3] = {"scaling", "translation", "rotation"};
    for (int k = 0; k < 3; k++) {
        QV c = qv_get(entry, kinds[k]);
        if (c.t != 0x0A)
            continue;
        float v[3], a[3], z[3];
        if (direct) {
            if (!qv_vec3(qv_get(c, "value"), v))
                continue;
        } else {
            if (!qv_vec3(qv_get(c, "from"), a) || !qv_vec3(qv_get(c, "to"), z))
                continue;
            for (int i = 0; i < 3; i++)
                v[i] = a[i] + (z[i] - a[i]) * f;
            if (getenv("GHV_SHAPELOG"))
                fprintf(stderr, "  %08x %s from %.3f %.3f %.3f to %.3f %.3f %.3f\n", bk, kinds[k], a[0], a[1], a[2], z[0], z[1], z[2]);
        }
        if (k == 0) {
            for (int i = 0; i < 3; i++)
                bshape.sc[b][i] += v[i];
            if (qv_flag(c, "no_propagate"))
                bshape.keep[b] = true;
        } else if (k == 1) {
            for (int i = 0; i < 3; i++)
                bshape.dt[b][i] += v[i];
        } else {
            float q[4], o[4];
            euler_q(v, q);
            qmul(bshape.dq[b], q, o);
            qnorm(o);
            memcpy(bshape.dq[b], o, 16);
        }
        bshape.on = true;
        bshape_gen++;
        if (getenv("GHV_SHAPELOG")) {
            static const char * const nm[] = {"bone_pelvis", "control_root", "bone_thigh_l", "bone_thigh_r", "bone_knee_l",
                "bone_knee_r", "bone_ankle_l", "bone_ankle_r", "bone_toe_l", "bone_toe_r", "bone_stomach_lower",
                "bone_stomach_upper", "bone_chest", "bone_neck", "bone_head", "bone_bicep_l", "bone_bicep_r"};
            const char * n = "?";
            for (size_t j = 0; j < sizeof(nm) / sizeof(nm[0]); j++)
                if (qb(nm[j]) == bk)
                    n = nm[j];
            fprintf(stderr, "shape %s(%08x) %s %.3f %.3f %.3f%s f %.3f\n", n, bk, kinds[k], v[0], v[1], v[2], direct ? " [physique]" : "", f);
        }
    }
}

// the preset's build on its skeleton: CAS_Body's face sliders through CAR_Bones_<sex>_Face (a slider's value is the
// fraction of the way from each bone's "from" to its "to" over the group's min..MAX, 0..1 when not given, held to
// that range as the slider is: some presets set -2 or -4, and taken past the ends a -2 scaled a face bone by -1 - to
// nothing, the jaw folded into the neck - and a -4 pushed two more 3.4 cm out), then CAS_Physique's own transforms
static void shape_build(const BSke * s, QV body, QV physique, bool female)
{
    shape_clear();
    QV sliders = qv_get(body, "bones"), table = qv_section(qb(female ? "CAR_Bones_Female_Face" : "CAR_Bones_Male_Face"));
    int ng = qv_count(table), used = 0;
    for (int g = 0; g < ng && sliders.t == 0x0A; g++) {
        QV grp = qv_at(table, g);
        QV val = qv_get_d(sliders, qv_key(qv_get(grp, "group_name")), 3);
        if (!val.t)
            continue;
        float lo = qv_num(qv_get(grp, "min"), 0), hi = qv_num(qv_get(grp, "MAX"), 1);
        float f = (qv_num(val, 0) - lo) / (hi - lo != 0 ? hi - lo : 1);
#ifndef __vita__
        if (!getenv("GHV_SLIDERWIDE"))      // tests: past the ends, as before
#endif
            f = f < 0 ? 0 : f > 1 ? 1 : f;
        if (getenv("GHV_SHAPELOG"))
            fprintf(stderr, "slider %08x value %.3f min %.3f max %.3f -> %.3f\n", qv_key(qv_get(grp, "group_name")), qv_num(val, 0), lo, hi, f);
        QV bl = qv_get(grp, "bones");
        for (int i = 0; i < qv_count(bl); i++)
            shape_bone(s, qv_at(bl, i), f, false);
        used++;
    }
    QV extra = qv_get(physique, "additional_bone_transforms");
    for (int i = 0; i < qv_count(extra); i++)
        shape_bone(s, qv_at(extra, i), 0, true);
    plat_log("disc band: build: %d face sliders, %d body transforms", used, qv_count(extra));
}

// each bone's skin matrix (3 x 4 rows): its posed world times its inverse bind
static void pose_skin(BPose * p, float (*out)[12])
{
    pose_world(p);
    for (int i = 0; i < p->s->n; i++) {
        const int pa = p->s->parent[i];
        if ((p->lb ? !(p->lb->has[i] & 4) : !bshape.on) && pa >= 0 && pa < i && bone_same(p->lq[i], p->s->q[i], p->lt[i], p->s->t[i])) {
            memcpy(out[i], out[pa], sizeof(out[i]));        // (as it hangs on what it's on: the same matrix. A third of them, the face)
            continue;
        }
        const float * q = p->wq[i];
        float x = q[0], y = q[1], z = q[2], w = q[3];
        float R[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                      2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                      2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)};
        const float * IB = p->s->ib[i];
        if (p->lb) {
            if (p->lb->has[i] & 2)
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 3; k++)
                        R[r * 3 + k] *= p->lb->all[i][k];
        } else if (bshape.on)   // the bone's own scale (handed down and kept), in its own axes: R S
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 3; k++)
                    R[r * 3 + k] *= bshape.ws[i][k] * (bshape.keep[i] ? bshape.sc[i][k] : 1);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                float v = 0;
                for (int k = 0; k < 3; k++)
                    v += R[r * 3 + k] * IB[k * 4 + c];
                out[i][r * 4 + c] = v + (c == 3 ? p->wt[i][r] : 0);
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------ a rocker
typedef struct {
    uint8_t * rgba;
    int w, h;
} BImg;

static uint32_t path_key(const char * path)
{
    char b[256];
    snprintf(b, sizeof(b), "%s", path);
    for (char * p = b; *p; p++)
        if (*p == '/')
            *p = '\\';
    return qb(b);
}

// the colour table's hair shade of a colour: only the reds and oranges have one (hairred_3 for red_3...)
static uint32_t hair_shade(uint32_t key)
{
    static const char * const fam[3] = {"red_orange", "red", "orange"};
    char n[32], h[40];
    for (int f = 0; f < 3; f++)
        for (int i = 1; i <= 5; i++) {
            snprintf(n, sizeof(n), "%s_%d", fam[f], i);
            if (qb(n) == key) {
                snprintf(h, sizeof(h), "hair%s", n);
                return qb(h);
            }
        }
    return 0;
}

static const float * color_of(uint32_t name)
{
    QV t = qv_section(qb("color_lookup_table")), c = qv_get_d(qv_get_d(t, name, 0), qb("diffuse"), 0);
    static float out[3];
    if (qv_count(c) < 3)
        return NULL;
    for (int i = 0; i < 3; i++)
        out[i] = qv_key(qv_at(c, i)) / 255.0f;
    return out;
}

// a value of a CAP entry that names a texture: a key, or a path
static uint32_t tex_ref(QV v)
{
    const char * s = qv_str(v);
    return s ? path_key(s) : qv_key(v);
}

// a CAP entry's picture: its base, then each layer's mask (its alpha, else its brightness) in its colour
static bool cap_paint(Disc * d, QV e, DImg * dict, int ndict, BImg * out, BTex * under)
{
    uint32_t base_key = tex_ref(qv_get(e, "base_tex"));
    BTex * base = btex_get(d, base_key, dict, ndict);
    if (!base)
        return false;
    // a blank base (Global_Blank_Head: flat grey) is World Tour's canvas for makeup: the layers go on the material's
    // own picture (the face) instead
    if (under && under->w >= 16) {
        // (by its name, else by look: nearly every texel within a little of the mean)
        long n = (long)base->w * base->h, near = 0;
        double m[3] = {0};
        for (long i = 0; i < n; i++)
            for (int c = 0; c < 3; c++)
                m[c] += base->rgba[i * 4 + c] / (double)n;
        for (long i = 0; i < n; i++) {
            const uint8_t * px = base->rgba + i * 4;
            near += fabs(px[0] - m[0]) < 16 && fabs(px[1] - m[1]) < 16 && fabs(px[2] - m[2]) < 16;
        }
        if (base_key == path_key("tex\\models\\characters\\global\\global_blank_head_dnc.dds") ||
            base_key == path_key("tex\\models\\Characters\\Global\\Global_Blank_Head_dnc.dds") || near > n * 95 / 100)
            base = under;
    }
    int W = base->w, H = base->h;
    float * f = malloc((size_t)W * H * 4 * sizeof(float));
    if (!f)
        return false;
    for (int i = 0; i < W * H * 4; i++)
        f[i] = base->rgba[i] / 255.0f;
    // the layers under the paint, then over it (makeup, the lips): each its texture's alpha (else brightness) as the
    // mask, in its colour or its own
    QV lists[3] = {qv_get(e, "pre_layer"), qv_get(e, "layers"), qv_get(e, "post_layer")};
    int n0 = qv_count(lists[0]), n1 = qv_count(lists[1]);
    for (int li = 0; li < n0 + n1 + qv_count(lists[2]); li++) {
        QV L = li < n0 ? qv_at(lists[0], li) : li < n0 + n1 ? qv_at(lists[1], li - n0) : qv_at(lists[2], li - n0 - n1);
        BTex * t = btex_get(d, tex_ref(qv_get(L, "texture")), dict, ndict);
        if (!t)
            continue;
        QV cv = qv_get(L, "Color");
        const float * col = cv.t ? color_of(qv_key(cv)) : NULL;
        float op = qv_num(qv_get(L, "a"), 100) / 100.0f;
        bool has_alpha = false;
        for (int i = 0; i < t->w * t->h && !has_alpha; i++)
            has_alpha = t->rgba[i * 4 + 3] < 250;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const uint8_t * s = t->rgba + ((size_t)(y * t->h / H) * t->w + x * t->w / W) * 4;
                float m = (has_alpha ? s[3] : (s[0] + s[1] + s[2]) / 3.0f) / 255.0f * op;
                float * o = f + ((size_t)y * W + x) * 4;
                for (int c = 0; c < 3; c++) {
                    float v = s[c] / 255.0f * (col ? col[c] : 1);
                    o[c] = o[c] * (1 - m) + v * m;
                }
            }
    }
    out->w = W, out->h = H;
    out->rgba = malloc((size_t)W * H * 4);
    if (out->rgba)
        for (int i = 0; i < W * H * 4; i++)
            out->rgba[i] = (uint8_t)(fminf(1, fmaxf(0, f[i])) * 255 + 0.5f);
    free(f);
    return out->rgba != NULL;
}

// the game's vertex (band3d.c's B3Vert)
typedef struct {
    float p[3], n[3], uv[2];
    uint8_t j[4], w[4];
} BVert;

typedef struct {
    char tex[32];
    int vc, tc;
    BVert * v;
    uint16_t * idx;
} BOut;

typedef struct {
    BOut p[96];
    int n;
} BOuts;

// World Tour faces +z, the game's models -z: turned half round
static void flip(float * v)
{
    v[0] = -v[0], v[2] = -v[2];
}

// every picture written by this import, by what's in it: the same picture (a rocker's body in each of their roles,
// a shared instrument finish) is one file, the models naming it
static struct {
    uint64_t * hash;
    char (*name)[32];
    int n, cap;
} pngs;

static void pngs_clear(void)
{
    free(pngs.hash);
    free(pngs.name);
    memset(&pngs, 0, sizeof(pngs));
}

// name: the file's name (in), or the one already holding the same picture (out)
static void png_out(const char * dir, char name[32], const uint8_t * rgba, int w, int h, const float * tint)
{
    uint8_t * c = NULL;
    if (tint) {
        c = malloc((size_t)w * h * 4);
        if (!c)
            return;
        for (int i = 0; i < w * h; i++) {
            // (past white the whole colour comes down together: its hue kept, not the reds clipped to orange)
            float v[3], top = 255;
            for (int k = 0; k < 3; k++)
                v[k] = rgba[i * 4 + k] * tint[k], top = v[k] > top ? v[k] : top;
            for (int k = 0; k < 3; k++)
                c[i * 4 + k] = (uint8_t)(v[k] * 255 / top);
            c[i * 4 + 3] = rgba[i * 4 + 3];
        }
    }
    const uint8_t * px = c ? c : rgba;
    uint64_t hsh = 1469598103934665603ull ^ (uint64_t)w * 31 ^ (uint64_t)h << 20;
    for (size_t i = 0; i < (size_t)w * h * 4; i++)
        hsh = (hsh ^ px[i]) * 1099511628211ull;
    for (int i = 0; i < pngs.n; i++)
        if (pngs.hash[i] == hsh) {
            snprintf(name, 32, "%s", pngs.name[i]);
            free(c);
            return;
        }
    char path[700];
    snprintf(path, sizeof(path), "%s%s.png", dir, name);
    stbi_write_png(path, w, h, 4, px, w * 4);
    free(c);
    if (pngs.n == pngs.cap) {
        int cap = pngs.cap ? pngs.cap * 2 : 256;
        uint64_t * nh = realloc(pngs.hash, (size_t)cap * sizeof(uint64_t));
        if (nh)
            pngs.hash = nh;
        char (*nn)[32] = realloc(pngs.name, (size_t)cap * 32);
        if (nn)
            pngs.name = nn;
        if (!nh || !nn)
            return;
        pngs.cap = cap;
    }
    pngs.hash[pngs.n] = hsh;
    snprintf(pngs.name[pngs.n++], 32, "%s", name);
}

// the pictures a rocker's parts have written, so two parts on the same picture share one file (the Vita's memory)
static struct {
    uint32_t src;
    float tint[3];
    char name[32];
} written[96];
static int nwritten;

// one part of the rocker (a .skin) into the game's parts, its pictures written beside them
static void rocker_part(Disc * d, const char * mesh, QV app, QV desc, const char * dir, const char * tag, BOuts * outs,
                        const float * skin_tone, float head_tone[3], int fixed_bone)
{
    char bn[128];
    base_name(mesh, bn, sizeof(bn));
    const BEnt * e = bidx_find(qb(bn), qb(".skin"));
    uint8_t * sk = NULL, * tx = NULL;
    uint32_t skn = 0, txn = 0;
    if (e) {
        sk = bent_read(d, e, &skn);
        const BEnt * te = bidx_full(e->parent, qb(".tex"));
        if (!te)
            te = bidx_find(qb(bn), qb(".tex"));
        tx = te ? bent_read(d, te, &txn) : NULL;
    } else {
        // a loose one: DATA/COMPRESSED/MODELS/<path after models/>.skin.xen (and its .tex)
        char p[300], rest[256];
        const char * r = mesh;
        if (!strncasecmp(r, "models/", 7) || !strncasecmp(r, "models\\", 7))
            r += 7;
        snprintf(rest, sizeof(rest), "%s", r);
        for (char * q = rest; *q; q++)
            if (*q == '\\')
                *q = '/';
        char * dot = strrchr(rest, '.');
        if (dot)
            *dot = 0;
        snprintf(p, sizeof(p), "DATA/COMPRESSED/MODELS/%s.skin.xen", rest);
        sk = disc_unpacked(d, p, &skn);
        snprintf(p, sizeof(p), "DATA/COMPRESSED/MODELS/%s.tex.xen", rest);
        tx = disc_unpacked(d, p, &txn);
    }
    if (!sk) {
        plat_log("disc band: no %s", mesh);
        free(tx);
        return;
    }
    static DImg dict[256];
    int nd = tx ? tex_dict(tx, txn, dict, 256) : 0;
    static BSkin s;
    if (!skin_parse(sk, skn, &s)) {
        plat_log("disc band: %s isn't a skin", bn);
        free(sk);
        free(tx);
        return;
    }
    // the rocker's own paint (CAP, by material) and colours (chosen_materials, by the desc's own material list)
    uint32_t cap_mat[8];
    BImg cap_img[8];
    int ncap = 0;
    QV caps = qv_get(app, "CAP");
    for (int i = 0; i < qv_count(caps) && ncap < 8; i++) {
        QV c = qv_at(caps, i);
        QV mn = qv_get(c, "Material");
        BTex * under = NULL;
        for (int k = 0; mn.t && k < s.nmat && !under; k++)
            if (s.mats[k].key == qv_key(mn))
                under = mat_picture(d, &s.mats[k], dict, nd, NULL);
        if (mn.t && cap_paint(d, c, dict, nd, &cap_img[ncap], under))
            cap_mat[ncap++] = qv_key(mn);
    }
    uint32_t tint_mat[4];
    float tint_col[4][3];
    int ntint = 0;
    QV chosen = qv_get(app, "chosen_materials"), named = qv_get(desc, "materials");
    // modify_all_materials (hair, the common settings say): material1's colour on every material of the part, from
    // the table's hair shade of it ("hair" + name) when there is one
    bool all_mats = qv_flag_deep(desc, "modify_all_materials", 0);
    float all_col[3];
    bool all_on = false;
    for (int i = 0; i < 4; i++) {
        char k[16];
        snprintf(k, sizeof(k), "material%d", i + 1);
        QV cv = qv_get(chosen, k);
        const float * col = NULL;
        if (cv.t && all_mats && i == 0 && hair_shade(qv_key(cv)))
            col = color_of(hair_shade(qv_key(cv)));
        if (!col)
            col = cv.t ? color_of(qv_key(cv)) : NULL;
        if (col && all_mats && i == 0) {
            memcpy(all_col, col, 12);
            all_on = true;
        } else if (col && i < qv_count(named)) {
            tint_mat[ntint] = qv_key(qv_at(named, i));
            memcpy(tint_col[ntint++], col, 12);
        }
    }
    // the head's own skin colour, for the parts of the body World Tour paints at run time
    for (int k = 0; k < s.nmat; k++)
        if (s.mats[k].key == qb("CAR_Male_Head") || s.mats[k].key == qb("CAR_Female_Head")) {
            BTex * t = mat_picture(d, &s.mats[k], dict, nd, NULL);
            if (t) {
                double sum[3] = {0};
                int n = 0;
                for (int y = t->h / 3; y < t->h * 2 / 3; y++)
                    for (int x = t->w / 3; x < t->w * 2 / 3; x++, n++)
                        for (int c = 0; c < 3; c++)
                            sum[c] += t->rgba[((size_t)y * t->w + x) * 4 + c];
                for (int c = 0; n && c < 3; c++)
                    head_tone[c] = (float)(sum[c] / n / 255);
            }
        }
    for (int mi = 0; mi < s.nm && outs->n < 96; mi++) {
        BMesh * m = &s.m[mi];
        const BMat * mat = NULL;
        for (int k = 0; k < s.nmat; k++)
            if (s.mats[k].key == m->mat)
                mat = &s.mats[k];
        BOut * o = &outs->p[outs->n];
        snprintf(o->tex, sizeof(o->tex), "%s_%02d", tag, outs->n);
        // its picture: the paint, else the material's colour slot (after the normal map), else the first there is
        const uint8_t * px = NULL;
        int pw = 0, ph = 0;
        float tint[3] = {1, 1, 1};
        bool tinted = false;
        uint32_t src = 0;
        for (int k = 0; mat && k < ncap && !px; k++)
            if (cap_mat[k] == mat->key)
                px = cap_img[k].rgba, pw = cap_img[k].w, ph = cap_img[k].h, src = mat->key ^ 0xCA9CA9u;
        if (mat && !px) {
            BTex * t = mat_picture(d, mat, dict, nd, &src);
            if (t)
                px = t->rgba, pw = t->w, ph = t->h;
        }
        if (mat && mat->shader == 0x6F3F03F3u && mat->nc2 > 1) {
            for (int c = 0; c < 3; c++)
                tint[c] = fminf(2, mat->c2[1][c] * 2.2f);       // hair: its colour
            tinted = true;
        }
        bool hair = mat && all_on;
        if (mat && all_on) {
            memcpy(tint, all_col, 12);
            tinted = true;
        }
        for (int k = 0; mat && k < ntint; k++)
            if (tint_mat[k] == mat->key) {
                memcpy(tint, tint_col[k], 12);
                tinted = true;
            }
        uint8_t flat[8 * 8 * 4];
        bool skin_slot = mat && mat->shader == 0x4EC03414u;    // the body's skin: World Tour paints it at run time
        if (!px || (skin_slot && mat->ntex > 1 && !btex_get(d, mat->tex[1], dict, nd))) {
            const float * c = skin_tone ? skin_tone : head_tone;
            for (int i = 0; i < 64; i++)
                flat[i * 4] = (uint8_t)(c[0] * 255), flat[i * 4 + 1] = (uint8_t)(c[1] * 255), flat[i * 4 + 2] = (uint8_t)(c[2] * 255), flat[i * 4 + 3] = 255;
            if (!px || skin_slot)
                px = flat, pw = 8, ph = 8, src = 0x5C1E70E5u;
        }
        if (!tinted)
            tint[0] = tint[1] = tint[2] = 1;
#ifndef __vita__
        if (getenv("GHV_BANDDUMP"))
            plat_log("banddump %s %s mesh %d mat %08x shader %08x ntex %d tex1 %08x flat %d src %08x verts %d", tag, bn, mi,
                     mat ? mat->key : 0, mat ? mat->shader : 0, mat ? mat->ntex : 0, mat && mat->ntex > 1 ? mat->tex[1] : 0,
                     px == flat, src, m->nv);
#endif
        // hair: World Tour's hair shader brings the strands' grey to the colour on average (the portraits' hair is the
        // table's diffuse), so the tint is over the texture's own mean brightness where it's opaque
        if (tinted && hair && px && pw * ph > 64) {
            double sum = 0;
            long n = 0;
            for (long i = 0; i < (long)pw * ph; i++)
                if (px[i * 4 + 3] > 128)
                    sum += (px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2]) / (3.0 * 255), n++;
            float mean = n > 16 ? (float)(sum / n) : 0;
            if (mean > 0.05f)
                for (int c = 0; c < 3; c++)
                    tint[c] = fminf(4, tint[c] / mean);
        }
#ifndef __vita__
        // tools/wt_mats.py: what World Tour paints this part with (GHV_MATDUMP): the look, the part's place in it, its
        // size, its shader and constants, the colour chosen for it, and the tint already in the picture written here
        if (getenv("GHV_MATDUMP")) {
            char b[2600];
            int n = snprintf(b, sizeof(b), "matdump %s %d %s %d %d %08x %08x tint %d %.4f %.4f %.4f flat %d", tag, outs->n, bn, m->nv, m->nt,
                             mat ? mat->key : 0, mat ? mat->shader : 0, tinted, tint[0], tint[1], tint[2], px == flat);
            uint32_t ck = 0;
            for (int i = 0; mat && i < 4; i++) {
                char kn[16];
                snprintf(kn, sizeof(kn), "material%d", i + 1);
                QV cv = qv_get(chosen, kn);
                if (cv.t && ((all_mats && i == 0) || (!all_mats && i < qv_count(named) && qv_key(qv_at(named, i)) == mat->key)))
                    ck = all_mats && hair_shade(qv_key(cv)) ? hair_shade(qv_key(cv)) : qv_key(cv);
            }
            QV ce = ck ? qv_get_d(qv_section(qb("color_lookup_table")), ck, 0) : (QV){0};
            static const char * const cn[4] = {"diffuse", "transition", "dark", "edge"};
            for (int i = 0; i < 4; i++) {
                QV c = ck ? qv_get_d(ce, qb(cn[i]), 0) : (QV){0};
                if (qv_count(c) >= 3)
                    n += snprintf(b + n, sizeof(b) - (size_t)n, " %s %d,%d,%d", cn[i], (int)qv_key(qv_at(c, 0)), (int)qv_key(qv_at(c, 1)), (int)qv_key(qv_at(c, 2)));
            }
            double sum[4] = {0};
            long cnt = 0;
            for (long i = 0; px && i < (long)pw * ph; i++)
                if (px[i * 4 + 3] > 128) {
                    for (int c = 0; c < 3; c++)
                        sum[c] += px[i * 4 + c] / 255.0;
                    cnt++;
                }
 // the kit's atlas has a dozen things on it, each its own colour; anything else is one
            BTex * own = mat && mat->ntex && colour_first(mat->shader) ? btex_get(d, mat->tex[0], dict, nd) : NULL;
            BTex * got = own ? mat_picture(d, mat, dict, nd, NULL) : NULL;
            if (own && got && own != got && px == got->rgba && !btex_normal(own)) {
                static const float kit[][4] = {{0, 0.09f, 0.51f, 0.505f}, {0.08f, 0, 0.51f, 0.09f}, {0.695f, 0, 1, 0.31f}, {0.44f, 0.4f, 0.57f, 0.505f},
                                               {0.745f, 0.395f, 1, 0.505f}, {0, 0.6f, 0.395f, 1}, {0.41f, 0.655f, 0.745f, 1}, {0.745f, 0.93f, 1, 1}};
                static const float stand[][4] = {{0, 0, 0.755f, 0.25f}, {0, 0.25f, 0.4f, 0.57f}, {0.4f, 0.25f, 0.755f, 0.57f}, {0, 0.57f, 0.52f, 1},
                                                 {0.52f, 0.57f, 0.755f, 1}, {0.755f, 0, 1, 1}};
                static const float whole[1][4] = {{0, 0, 1, 1}};
                bool is_kit = mat->key == 0x8A17B6C6u || mat->key == 0x7B006BBCu, is_stand = mat->key == 0xFBC3C053u;
                const float (*rc)[4] = is_kit ? kit : is_stand ? stand : whole;
                int nr = is_kit ? 8 : is_stand ? 6 : 1;
                n += snprintf(b + n, sizeof(b) - (size_t)n, " fix %d", nr);
                for (int r = 0; r < nr; r++) {
                    double st[2][5];
                    memset(st, 0, sizeof(st));
                    for (int w2 = 0; w2 < 2; w2++) {
                        const BTex * t = w2 ? own : got;
                        long cn = 0;
                        for (int y = (int)(rc[r][1] * t->h); y < (int)(rc[r][3] * t->h); y++)
                            for (int x = (int)(rc[r][0] * t->w); x < (int)(rc[r][2] * t->w); x++) {
                                const uint8_t * q = t->rgba + ((size_t)y * t->w + x) * 4;
                                double l = (q[0] * 0.3 + q[1] * 0.59 + q[2] * 0.11) / 255;
                                if (is_kit && l > 0.985)
                                    continue;           // (the atlas's white background round the discs)
                                for (int c = 0; c < 3; c++)
                                    st[w2][c] += q[c] / 255.0;
                                st[w2][3] += l, st[w2][4] += l * l, cn++;
                            }
                        for (int c = 0; cn && c < 5; c++)
                            st[w2][c] /= cn;
                        st[w2][4] = sqrt(fmax(0, st[w2][4] - st[w2][3] * st[w2][3]));
                    }
                    n += snprintf(b + n, sizeof(b) - (size_t)n, " %.3f,%.3f,%.3f,%.3f:%.3f,%.3f,%.3f,%.3f:%.3f,%.3f,%.3f,%.3f", rc[r][0], rc[r][1], rc[r][2], rc[r][3],
                                  st[0][0], st[0][1], st[0][2], st[0][4], st[1][0], st[1][1], st[1][2], st[1][4]);
                }
            }
            n += snprintf(b + n, sizeof(b) - (size_t)n, " mean %.3f,%.3f,%.3f c", cnt ? sum[0] / cnt : 0, cnt ? sum[1] / cnt : 0, cnt ? sum[2] / cnt : 0);
            for (int i = 0; mat && i < mat->nc2; i++)
                n += snprintf(b + n, sizeof(b) - (size_t)n, " %.3f,%.3f,%.3f", mat->c2[i][0], mat->c2[i][1], mat->c2[i][2]);
            plat_log("%s", b);
        }
#endif
        int same = -1;
        for (int k = 0; k < nwritten && same < 0; k++)
            if (written[k].src == src && src && !memcmp(written[k].tint, tint, sizeof(tint)))
                same = k;
        if (same >= 0)
            snprintf(o->tex, sizeof(o->tex), "%s", written[same].name);
        else {
            png_out(dir, o->tex, px, pw, ph, tinted ? tint : NULL);
            if (nwritten < 96) {
                written[nwritten].src = src;
                memcpy(written[nwritten].tint, tint, sizeof(tint));
                snprintf(written[nwritten++].name, sizeof(written[0].name), "%s", o->tex);
            }
        }
        o->vc = m->nv, o->tc = m->nt;
        o->v = malloc((size_t)m->nv * sizeof(BVert));
        o->idx = malloc((size_t)m->nt * 6);
        if (!o->v || !o->idx) {
            free(o->v);
            free(o->idx);
            continue;
        }
        memcpy(o->idx, m->idx, (size_t)m->nt * 6);
        for (int i = 0; i < m->nv; i++) {
            BVert * v = &o->v[i];
            memcpy(v->p, m->pos + i * 3, 12);
            memcpy(v->n, m->nrm + i * 3, 12);
            flip(v->p);
            flip(v->n);
            v->uv[0] = m->uv[i * 2], v->uv[1] = m->uv[i * 2 + 1];
            // all three of World Tour's bones, heaviest first (with only the two heaviest, the skin under a shirt
            // and the shirt bent apart: the skin showed through in shards at the shoulders and the waist)
            int a = 0, b = 1, c = 2;
            for (int k = 0; k < 3; k++)
                if (m->w[i][k] > m->w[i][a])
                    a = k;
            b = a == 0 ? 1 : 0;
            for (int k = 0; k < 3; k++)
                if (k != a && m->w[i][k] > m->w[i][b])
                    b = k;
            c = 3 - a - b;
            float wa = m->w[i][a], wb = m->w[i][b], wc = m->w[i][c], sum = wa + wb + wc > 1e-6f ? wa + wb + wc : 1;
            if (wc < 0.02f * sum)
                wc = 0, sum = wa + wb > 1e-6f ? wa + wb : 1;
            v->j[0] = m->bones[i][a], v->j[1] = m->bones[i][b], v->j[2] = wc > 0 ? m->bones[i][c] : 0, v->j[3] = 0;
            v->w[1] = wb > 0 ? (uint8_t)(wb / sum * 255 + 0.5f) : 0;
            v->w[2] = wc > 0 ? (uint8_t)(wc / sum * 255 + 0.5f) : 0;
            v->w[0] = (uint8_t)(255 - v->w[1] - v->w[2]), v->w[3] = 255;
            if (fixed_bone >= 0)
                v->j[0] = v->j[1] = (uint8_t)fixed_bone, v->w[0] = 255, v->w[1] = 0;     // (the kit: where it stands)
        }
        outs->n++;
    }
    for (int k = 0; k < ncap; k++)
        free(cap_img[k].rgba);
    for (int i = 0; i < nd; i++)
        free(dict[i].rgba);
    skin_free(&s);
    free(sk);
    free(tx);
}

// --------------------------------------------------------------------------------------------- the frames
// the clips a rocker plays: the body's loop (World Tour's own for the instrument, 100 bpm), its strum and its chord
typedef struct {
    BClip body, strum, chord;
    bool ok;
} BClips;

static bool clip_from(const uint8_t * pak, uint32_t size, const char * name, BClip * c)
{
    DEntry * e = malloc(2048 * sizeof(DEntry));
    int ne = e ? pak_entries(pak, size, e, 2048) : 0;
    bool ok = false;
    // (pak_entries keeps no names: the record's path key is read from the table again)
    uint32_t want = qb(name);
    for (uint32_t o = 0, i = 0; o + 32 <= size && (int)i < ne && !ok; o += 32) {
        if (be32(pak + o) == qb(".last"))
            break;
        if (be32(pak + o + 16) == want || be32(pak + o + 20) == want) {
            uint32_t at = o + be32(pak + o + 4), n = be32(pak + o + 8);
            ok = at + n <= size && clip_parse(pak + at, n, c);
        }
        i++;
    }
    free(e);
    return ok;
}

static uint8_t * pak_load(Disc * d, const char * name, uint32_t * size)
{
    char path[200];
    snprintf(path, sizeof(path), "DATA/COMPRESSED/PAK/%s.pak.xen", name);
    uint32_t cs = 0;
    (void)cs;
    return disc_unpacked(d, path, size);
}

// a bar of the loop that closes on itself: the start whose pose a bar on is nearest
static int loop_start_score(const BClip * c, const BSke * s, int span, float * out);
static int loop_start(const BClip * c, const BSke * s, int span)
{
    return loop_start_score(c, s, span, NULL);
}

static int loop_start_score(const BClip * c, const BSke * s, int span, float * out)
{
    static const char * const names[] = {"bone_pelvis", "bone_chest", "bone_head", "bone_guitar_body", "bone_neck"};
    int best = 0;
    float score = 1e30f;
    for (int st = 60; st + span + 60 < clip_frames(c); st += 6) {
        float dsum = 0;
        for (int k = 0; k < 5; k++) {
            int b = ske_bone(s, names[k]);
            float q0[4], q1[4], t0[3], t1[3];
            if (b >= 0 && clip_rot(c, b, (float)st, q0) && clip_rot(c, b, (float)(st + span), q1))
                dsum += 1 - fabsf(q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3]);
            if (b >= 0 && clip_pos(c, b, (float)st, t0) && clip_pos(c, b, (float)(st + span), t1))
                dsum += 2 * sqrtf((t0[0] - t1[0]) * (t0[0] - t1[0]) + (t0[1] - t1[1]) * (t0[1] - t1[1]) + (t0[2] - t1[2]) * (t0[2] - t1[2]));
        }
        if (dsum < score)
            score = dsum, best = st;
    }
    if (out)
        *out = score;
    return best;
}

// a joint's place at the bind, in the model's space (facing -z)
static void joint_at(const BSke * s, int b, float at[3])
{
    const float * IB = s->ib[b];
    for (int k = 0; k < 3; k++)
        at[k] = -(IB[0 * 4 + k] * IB[3] + IB[1 * 4 + k] * IB[7] + IB[2 * 4 + k] * IB[11]);
    flip(at);
}

static bool bone_under(const BSke * s, int i, int top)
{
    for (int n = 0; i >= 0 && n < BBONES; n++, i = s->parent[i])
        if (i == top)
            return true;
    return false;
}

// a clip on the bones under `top` alone (one finger's chain from the clip that brings it down)
static void pose_clip_under(BPose * p, const BClip * c, float f, bool diff, int top, int skip1, int skip2)
{
    for (int b = 0; b < p->s->n; b++) {
        if (bacc[b] || !bone_under(p->s, b, top) || (skip1 >= 0 && bone_under(p->s, b, skip1)) || (skip2 >= 0 && bone_under(p->s, b, skip2)))
            continue;
        float q[4], t[3];
        if (clip_rot(c, b, f, q)) {
            if (diff) {
                float o[4];
                qmul(q, p->lq[b], o);
                memcpy(p->lq[b], o, 16);
            } else
                memcpy(p->lq[b], q, 16);
            qnorm(p->lq[b]);
        }
        if (clip_pos(c, b, f, t))
            for (int k = 0; k < 3; k++)
                p->lt[b][k] = diff ? p->lt[b][k] + t[k] : (c->flags & 0x40) ? t[k] : p->s->t[b][k] + t[k];
    }
}

static void mat_inv34(const float * A, float * o)
{
    // rotation-scale part inverted in full (the build may scale bones), then the translation
    float a = A[0], b = A[1], c = A[2], d = A[4], e = A[5], f = A[6], g = A[8], h = A[9], i = A[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    det = fabsf(det) < 1e-12f ? 1e-12f : det;
    float r[9] = {(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det, (f * g - d * i) / det, (a * i - c * g) / det,
                  (c * d - a * f) / det, (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++)
            o[row * 4 + col] = r[row * 3 + col];
        o[row * 4 + 3] = -(r[row * 3] * A[3] + r[row * 3 + 1] * A[7] + r[row * 3 + 2] * A[11]);
    }
}

static void mat_mul34(const float * A, const float * B, float * o)
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = A[r * 4] * B[c] + A[r * 4 + 1] * B[4 + c] + A[r * 4 + 2] * B[8 + c] + (c == 3 ? A[r * 4 + 3] : 0);
}

// v turned by angle a about the unit axis k (Rodrigues)
static void turn_vec(const float v[3], const float k[3], float a, float o[3])
{
    float c = cosf(a), sn = sinf(a), d = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    float x[3] = {k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
    for (int i = 0; i < 3; i++)
        o[i] = v[i] * c + x[i] * sn + k[i] * d * (1 - c);
}

// the mean bind place of the vertices that hang mostly on bone b (a lid's skin)
static bool verts_on(const BOuts * o, int b, float out[3])
{
    double sum[3] = {0};
    long n = 0;
    for (int i = 0; i < o->n; i++)
        for (int k = 0; k < o->p[i].vc; k++) {
            const BVert * v = &o->p[i].v[k];
            if (v->j[0] == b && v->w[0] > 200) {
                for (int c = 0; c < 3; c++)
                    sum[c] += v->p[c];
                n++;
            }
        }
    for (int c = 0; n && c < 3; c++)
        out[c] = (float)(sum[c] / n);
    return n >= 3;
}

static bool write_face(FILE * f, const BOuts * o, const BSke * s)
{
    int jaw = BONE(s, "Bone_Jaw"), head = BONE(s, "Bone_Head"), el = BONE(s, "Bone_Eye_L"), er = BONE(s, "Bone_Eye_R");
    if (jaw < 0 || head < 0 || el < 0 || er < 0)
        return true;                    // (no face to move: nothing more written)
    float J[3], L[3], R[3], axis[3], chin[3];
    joint_at(s, jaw, J);
    joint_at(s, el, L);
    joint_at(s, er, R);
    float len = 0;
    for (int k = 0; k < 3; k++)
        axis[k] = L[k] - R[k], len += axis[k] * axis[k];
    len = sqrtf(len) + 1e-9f;
    for (int k = 0; k < 3; k++)
        axis[k] /= len;
    int lm = BONE(s, "Bone_Lip_Lower_Mid");
    if (lm >= 0)
        joint_at(s, lm, chin);
    else
        chin[0] = J[0], chin[1] = J[1] - 0.05f, chin[2] = J[2] - 0.05f;
    float rel[3] = {chin[0] - J[0], chin[1] - J[1], chin[2] - J[2]}, t[3];
    turn_vec(rel, axis, 0.2f, t);
    if (t[1] > rel[1])
        for (int k = 0; k < 3; k++)
            axis[k] = -axis[k];         // (turned the other way, the chin went up)
    // the jaw: its bone, what goes with it (the lower lips, the tongue), its joint and axis
    static const char * const lower[] = {"Bone_Lip_Lower_Mid", "Bone_Lip_Lower_L", "Bone_Lip_Lower_R", "Bone_Lip_Lower_Corner_L",
                                         "Bone_Lip_Lower_Corner_R", "Bone_Tongue"};
    int32_t moved[BBONES];
    int nm = 0;
    for (int i = 0; i < s->n && nm < 64; i++) {
        bool m = bone_under(s, i, jaw);
        for (size_t k = 0; k < sizeof(lower) / sizeof(lower[0]) && !m; k++)
            m = s->name[i] == qb(lower[k]);
        if (m)
            moved[nm++] = i;
    }
    int32_t hd[2] = {jaw, nm};
    float ja[6] = {J[0], J[1], J[2], axis[0], axis[1], axis[2]};
    bool ok = fwrite("JAW1", 4, 1, f) == 1 && fwrite(hd, 8, 1, f) == 1 && fwrite(moved, 4, (size_t)nm, f) == (size_t)nm &&
              fwrite(ja, 24, 1, f) == 1;
    // the head: everything it carries (the face, the jaw, the hair on its accessory bones), its joint, the same axis
    float H[3];
    joint_at(s, head, H);
    nm = 0;
    for (int i = 0; i < s->n && nm < 160; i++)
        if (bone_under(s, i, head))
            moved[nm++] = i;
    float hrel[3] = {chin[0] - H[0], chin[1] - H[1], chin[2] - H[2]}, hax[3] = {axis[0], axis[1], axis[2]};
    turn_vec(hrel, hax, 0.2f, t);
    if (t[1] > hrel[1])
        for (int k = 0; k < 3; k++)
            hax[k] = -hax[k];
    int32_t hh[2] = {head, nm};
    float ha[6] = {H[0], H[1], H[2], hax[0], hax[1], hax[2]};
    ok = ok && fwrite("HED1", 4, 1, f) == 1 && fwrite(hh, 8, 1, f) == 1 && fwrite(moved, 4, (size_t)nm, f) == (size_t)nm &&
         fwrite(ha, 24, 1, f) == 1;
    // the upper lids: how far each turns down to shut (85% of the opening between the lids' skins, seen from the eye's
    // centre about the axis), the eye's centre and the axis that brings the lid down
    uint8_t lids[2][32];
    int32_t nl = 0;
    static const char * const sd[2][3] = {{"Bone_Eyelid_Upper_L", "Bone_Eyelid_Lower_L", "Bone_Eye_L"},
                                          {"Bone_Eyelid_Upper_R", "Bone_Eyelid_Lower_R", "Bone_Eye_R"}};
    for (int k = 0; k < 2; k++) {
        int up = ske_bone(s, sd[k][0]), lo = ske_bone(s, sd[k][1]), eye = ske_bone(s, sd[k][2]);
        float E[3], U[3], D[3];
        if (up < 0 || lo < 0 || eye < 0 || !verts_on(o, up, U) || !verts_on(o, lo, D))
            continue;
        joint_at(s, eye, E);
        float u[3], l[3], du = 0, dl = 0, uu = 0, ll = 0, ul = 0;
        for (int c = 0; c < 3; c++)
            u[c] = U[c] - E[c], l[c] = D[c] - E[c], du += u[c] * axis[c], dl += l[c] * axis[c];
        for (int c = 0; c < 3; c++) {
            u[c] -= du * axis[c], l[c] -= dl * axis[c];
            uu += u[c] * u[c], ll += l[c] * l[c], ul += u[c] * l[c];
        }
        if (uu < 1e-10f || ll < 1e-10f)
            continue;
        float gap = acosf(fmaxf(-1, fminf(1, ul / sqrtf(uu * ll)))) * 180 / 3.14159265f;
        if (gap < 15)
            continue;
        gap = gap > 80 ? 80 : gap;
        float lax[3] = {axis[0], axis[1], axis[2]};
        turn_vec(u, lax, 0.2f, t);
        if (t[1] > u[1])
            for (int c = 0; c < 3; c++)
                lax[c] = -lax[c];       // (the lid went up)
        int32_t bi = up;
        float shut = 0.85f * gap * 3.14159265f / 180, at6[6] = {E[0], E[1], E[2], lax[0], lax[1], lax[2]};
        memcpy(lids[nl], &bi, 4);
        memcpy(lids[nl] + 4, &shut, 4);
        memcpy(lids[nl] + 8, at6, 24);
        nl++;
    }
    ok = ok && fwrite("LID1", 4, 1, f) == 1 && fwrite(&nl, 4, 1, f) == 1 && fwrite(lids, 32, (size_t)nl, f) == (size_t)nl;
    plat_log("disc band: face: jaw %d bones, head %d, %d lids", hd[1], hh[1], nl);
    return ok;
}

// the fret hand's layers (band3d.c's pose_model): each groove step with the hand at each of a few places along the neck
// (one hand shape: the frames' own), the bones that differ between the places (the fret arm and hand)
enum { LGROOVE = 16, LFRETS = 4 };
typedef struct {
    int n;                                  // (0: none)
    int32_t bone[BBONES];
    float (*m)[LFRETS][BBONES][12];          // [groove][fret][bone (of the skeleton)]
    int palm, nf;                           // the fret hand's fingers: the palm, its bones under it
    int32_t fb[32];
    float fing[16][32][12];                 // [fingers down][bone]: its skin matrix as the palm's times this
} BLayers;

// the far body (band3d.c's lod[1], "B3F1": the parts again, fewer vertices), for wide and side shots: a Vita skins
// every vertex every frame, and four disc rockers were ~65k. Vertices close together (a grid of `cell` metres) on the
// same main bone and near the same spot of the picture become one; triangles left with no area go
static bool write_far(const char * path, const BOuts * o, float cell, int * kept_v)
{
    FILE * f = fopen(path, "wb");
    if (!f)
        return false;
    int32_t np = 0;
    for (int i = 0; i < o->n; i++)
        np += o->p[i].tc > 0;
    bool ok = fwrite("B3F1", 4, 1, f) == 1 && fwrite(&np, 4, 1, f) == 1;
    int total = 0;
    for (int i = 0; ok && i < o->n; i++) {
        const BOuts * oo = o;
        const int vc = oo->p[i].vc, tc = oo->p[i].tc;
        if (tc <= 0)
            continue;
        int cap = 1;
        while (cap < vc * 2)
            cap <<= 1;
        int32_t * slot = malloc((size_t)cap * 4), * rep = malloc((size_t)vc * 4), * newi = malloc((size_t)vc * 4);
        uint64_t * key = malloc((size_t)cap * 8);
        BVert * nv = malloc((size_t)vc * sizeof(BVert));
        uint16_t * ni = malloc((size_t)tc * 6);
        if (!slot || !rep || !newi || !key || !nv || !ni) {
            free(slot), free(rep), free(newi), free(key), free(nv), free(ni);
            ok = false;
            break;
        }
        memset(slot, -1, (size_t)cap * 4);
        int nvc = 0;
        for (int k = 0; k < vc; k++) {
            const BVert * v = &oo->p[i].v[k];
            int32_t gx = (int32_t)floorf(v->p[0] / cell), gy = (int32_t)floorf(v->p[1] / cell), gz = (int32_t)floorf(v->p[2] / cell);
            int32_t gu = (int32_t)floorf(v->uv[0] * 8), gv = (int32_t)floorf(v->uv[1] * 8);
            uint64_t kk = ((uint64_t)(gx & 0x3ff)) | ((uint64_t)(gy & 0x3ff) << 10) | ((uint64_t)(gz & 0x3ff) << 20) |
                          ((uint64_t)(gu & 0x3ff) << 30) | ((uint64_t)(gv & 0x3ff) << 40) | ((uint64_t)v->j[0] << 50);
            uint32_t hsh = (uint32_t)((kk * 0x9E3779B97F4A7C15ull) >> 32) & (uint32_t)(cap - 1);
            while (slot[hsh] >= 0 && key[hsh] != kk)
                hsh = (hsh + 1) & (uint32_t)(cap - 1);
            if (slot[hsh] < 0) {
                slot[hsh] = nvc;
                key[hsh] = kk;
                nv[nvc++] = *v;
            }
            newi[k] = slot[hsh];
        }
        int ntc = 0;
        for (int t = 0; t < tc; t++) {
            int a = newi[oo->p[i].idx[t * 3]], b = newi[oo->p[i].idx[t * 3 + 1]], c = newi[oo->p[i].idx[t * 3 + 2]];
            if (a == b || b == c || a == c)
                continue;
            ni[ntc * 3] = (uint16_t)a, ni[ntc * 3 + 1] = (uint16_t)b, ni[ntc * 3 + 2] = (uint16_t)c;
            ntc++;
        }
        if (!ntc) {                     // (a part gone to nothing: one triangle of it kept, the count already said)
            ni[0] = 0, ni[1] = (uint16_t)(nvc > 1), ni[2] = (uint16_t)(nvc > 2 ? 2 : nvc > 1);
            ntc = 1;
        }
        int32_t c3[3] = {nvc, ntc, 1};
        ok = fwrite(oo->p[i].tex, 32, 1, f) == 1 && fwrite(c3, 12, 1, f) == 1 && fwrite(nv, sizeof(BVert), (size_t)nvc, f) == (size_t)nvc &&
             fwrite(ni, 6, (size_t)ntc, f) == (size_t)ntc;
        total += nvc;
        free(slot), free(rep), free(newi), free(key), free(nv), free(ni);
    }
    ok = fclose(f) == 0 && ok;
    if (kept_v)
        *kept_v = total;
    return ok;
}

static bool write_b3d(const char * path, const BOuts * o, float (*mats)[BBONES][12], int nframes, const BSke * s, bool kit,
                      const BLayers * lay)
{
    FILE * f = fopen(path, "wb");
    if (!f)
        return false;
    // (a drummer's kit: one bone more, still in every frame, that it stands on)
    bool layered = lay && lay->n > 0 && lay->m;
    // the groove's steps a bar, as band3d_steps() reads them: 16 in an old bake, 48 in a full-rate one
    int lsteps = nframes >= 48 ? (nframes - 16) / 3 : LGROOVE;
    if (lsteps < 1 || lsteps > 64)
        lsteps = LGROOVE;
    int32_t head[7] = {o->n, s->n + (kit ? 1 : 0), nframes, layered ? lay->n : 0, layered ? lsteps : 0, layered ? LFRETS : 0, layered ? 1 : 0};
    bool ok = fwrite("B3D2", 4, 1, f) == 1 && fwrite(head, 28, 1, f) == 1;
    for (int i = 0; ok && i < o->n; i++) {
        int32_t c[3] = {o->p[i].vc, o->p[i].tc, 1};
        ok = fwrite(o->p[i].tex, 32, 1, f) == 1 && fwrite(c, 12, 1, f) == 1 &&
             fwrite(o->p[i].v, sizeof(BVert), (size_t)o->p[i].vc, f) == (size_t)o->p[i].vc &&
             fwrite(o->p[i].idx, 6, (size_t)o->p[i].tc, f) == (size_t)o->p[i].tc;
    }
    // each frame's skin matrices, turned to face -z: R M R with R = diag(-1, 1, -1)
    for (int fr = 0; ok && fr < nframes; fr++)
        for (int b = 0; ok && b < s->n; b++) {
            float m[12];
            static const float sg[3] = {-1, 1, -1};
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++)
                    m[r * 4 + c] = sg[r] * mats[fr][b][r * 4 + c] * sg[c];
                m[r * 4 + 3] = sg[r] * mats[fr][b][r * 4 + 3];
            }
            ok = fwrite(m, 48, 1, f) == 1;
            if (ok && kit && b == s->n - 1) {
                static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
                ok = fwrite(id, 48, 1, f) == 1;
            }
        }
    // the layers: their bones, then [groove][fret][chord (one)][bone] matrices, turned as the frames are
    if (ok && layered) {
        ok = fwrite(lay->bone, 4, (size_t)lay->n, f) == (size_t)lay->n;
        for (int g = 0; ok && g < lsteps; g++)
            for (int fr = 0; ok && fr < LFRETS; fr++)
                for (int i = 0; ok && i < lay->n; i++) {
                    const float * M = lay->m[g][fr][lay->bone[i]];
                    float m[12];
                    static const float sg[3] = {-1, 1, -1};
                    for (int r = 0; r < 3; r++) {
                        for (int c = 0; c < 3; c++)
                            m[r * 4 + c] = sg[r] * M[r * 4 + c] * sg[c];
                        m[r * 4 + 3] = sg[r] * M[r * 4 + 3];
                    }
                    ok = fwrite(m, 48, 1, f) == 1;
                }
    }
    // the camera's anchors: the head, the chest and the pelvis, each its joint's place at the bind
    static const char * const an[3] = {"bone_head", "bone_chest", "bone_pelvis"};
    int32_t na = 3;
    ok = ok && fwrite(&na, 4, 1, f) == 1;
    for (int i = 0; ok && i < 3; i++) {
        int32_t b = ske_bone(s, an[i]);
        if (b < 0)
            b = 0;
        const float * IB = s->ib[b];
        // the joint: -R^T t of the inverse bind
        float at[3];
        for (int k = 0; k < 3; k++)
            at[k] = -(IB[0 * 4 + k] * IB[3] + IB[1 * 4 + k] * IB[7] + IB[2 * 4 + k] * IB[11]);
        flip(at);
        ok = fwrite(&b, 4, 1, f) == 1 && fwrite(at, 12, 1, f) == 1;
    }
    // no fingers of their own (their block first, empty: the jaw's follows), then the jaw, the head and the eyelids, as
    // tools/band.py writes them, for the game to open the mouth as they sing, nod the head and blink
    bool fingered = layered && lay->nf > 0;
    int32_t fng[2] = {fingered ? lay->palm : -1, fingered ? lay->nf : 0};
    ok = ok && fwrite("FNG1", 4, 1, f) == 1 && fwrite(fng, 8, 1, f) == 1;
    if (ok && fingered) {
        ok = fwrite(lay->fb, 4, (size_t)lay->nf, f) == (size_t)lay->nf;
        for (int m = 0; ok && m < 16; m++)
            for (int i = 0; ok && i < lay->nf; i++) {
                const float * M = lay->fing[m][i];
                float o2[12];
                static const float sg[3] = {-1, 1, -1};
                for (int r = 0; r < 3; r++) {
                    for (int c = 0; c < 3; c++)
                        o2[r * 4 + c] = sg[r] * M[r * 4 + c] * sg[c];
                    o2[r * 4 + 3] = sg[r] * M[r * 4 + 3];
                }
                ok = fwrite(o2, 48, 1, f) == 1;
            }
    }
    if (ok)
        ok = write_face(f, o, s);
    ok = fclose(f) == 0 && ok;
    return ok;
}

// ------------------------------------------------------------------------------------------------ the band
typedef struct {
    char who[32];           // a preset's Name
    int role;               // 0 drummer, 1 vocalist, 2 guitarist, 3 bassist
    char nick[12];          // the game's name for them after the role's ("guitarist_axel")
} BWho;

// World Tour's rockers as its character select has them: every preset, the ten of the box and the ones unlocked
// (the talent, the skeleton, Rockbot...) and the four the band starts with (Matty Cannz, Riki Lee, Marcus Fretshreder,
// Shirley Crowley, named for their roles), each in every role its allowed_parts lets it play. Not the game's
// fallbacks (RandomAppearance, the Worst* and EmptyGuy)
enum { BWHO_MAX = 112 };
static BWho band_who[BWHO_MAX];
static int nband_who;

// the talent's own skeletons (global.pak's skeletons/gh_rocker_*.ske, keyed by path), read with the four
enum { OWN_SKE = 16 };
static struct {
    int n;
    uint32_t key[OWN_SKE];
    BSke * s[OWN_SKE];
} own_ske;

static void own_ske_free(void)
{
    for (int i = 0; i < own_ske.n; i++)
        free(own_ske.s[i]);
    own_ske.n = 0;
}

// a whole body's skeleton by its desc's skeleton_path ("skeletons/GH_Rocker_Male_Ted.ske")
static bool ske_own(const char * path, BSke * out)
{
    if (!path)
        return false;
    char full[160];
    snprintf(full, sizeof(full), "c:/gh4/data/%s.xen", path);
    uint32_t k = qb(full);
    for (int i = 0; i < own_ske.n; i++)
        if (own_ske.key[i] == k) {
            *out = *own_ske.s[i];
            return true;
        }
    return false;
}

static void roster_build(void)
{
    static const char * const lists[2] = {"Preset_Musician_Profiles_Modifiable", "Preset_Musician_Profiles_Locked"};
    static const char * const skip[] = {"EmptyGuy"};
    // their names here: the ones the game has always used, then the talent's short ones
    static const char * const nicks[][2] = {{"Johnny", "jonny"}, {"NickArnold", "nick"}, {"Aaron Steele", "aaron"},
                                           {"GH4_CAR_Winner", "winner"}, {"TedNugent", "ted"}, {"ZakkWylde", "zakk"},
                                           {"travis", "travis"}, {"Hayley", "hayley"}, {"drummer", "matty"},
                                           {"singer", "riki"}, {"guitarist", "marcus"}, {"bassist", "shirley"}};
    static const char * const known[] = {"Axel", "Casey", "Izzy", "Judy", "Johnny", "Lars", "Midori", "Clive", "Pandora", "Eddie",
                                         "NickArnold", "Aaron Steele", "rina", "GH4_CAR_Winner", "jimi", "Hayley", "TedNugent",
                                         "skeleton", "travis", "Sting", "ZakkWylde", "Ozzy", "Billy", "Rockbot", "drummer",
                                         "singer", "guitarist", "bassist"};
    static const char * const parts[4] = {"drum", "vocals", "guitar", "bass"};
    nband_who = 0;
    // in the order they come: the box's ten first (the roles the game has had first among them), the rest after
    for (int pass = 0; pass < 2; pass++)
        for (size_t k = 0; k < sizeof(known) / sizeof(known[0]); k++) {
            const char * who = known[k];
            bool box = k < 10;
            if (box != (pass == 0))
                continue;
            QV pre = {0};
            for (int l = 0; l < 2 && !pre.t; l++) {
                QV a = qv_section(qb(lists[l]));
                for (int i = 0; i < qv_count(a) && !pre.t; i++)
                    if (qv_key(qv_get(qv_at(a, i), "Name")) == qb(who))
                        pre = qv_at(a, i);
            }
            if (!pre.t)
                continue;
            bool stand_in = false;
            for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); i++)
                stand_in |= qb(skip[i]) == qb(who);
            if (stand_in)
                continue;
            char nick[12];
            snprintf(nick, sizeof(nick), "%s", who);
            for (size_t i = 0; i < sizeof(nicks) / sizeof(nicks[0]); i++)
                if (qb(nicks[i][0]) == qb(who))
                    snprintf(nick, sizeof(nick), "%s", nicks[i][1]);
            for (char * c = nick; *c; c++)
                *c = (char)(*c >= 'A' && *c <= 'Z' ? *c - 'A' + 'a' : *c);
            QV allowed = qv_get(pre, "allowed_parts");
            // the box's own order: guitar, bass, vocals, drums (as the game's list had them)
            static const int order[4] = {2, 3, 1, 0};
            for (int o = 0; o < 4 && nband_who < BWHO_MAX; o++) {
                int r = order[o];
                bool ok = qv_count(allowed) == 0;
                for (int i = 0; i < qv_count(allowed); i++)
                    ok |= qv_key(qv_at(allowed, i)) == qb(parts[r]);
                if (!ok)
                    continue;
                BWho * w = &band_who[nband_who++];
                snprintf(w->who, sizeof(w->who), "%s", who);
                w->role = r;
                snprintf(w->nick, sizeof(w->nick), "%s", nick);
            }
        }
}

static int is_instrument(uint32_t k, int role)
{
    static const char * const g[] = {"CAS_Guitar_Body", "CAS_Guitar_Neck", "CAS_Guitar_Head", "CAS_Guitar_Pickguards", "CAS_Guitar_Bridges",
                                      "CAS_Guitar_Knobs", "CAS_Guitar_Pickups", "CAS_Guitar_Strings"};
    static const char * const b[] = {"CAS_Bass_Body", "CAS_Bass_Neck", "CAS_Bass_Head", "CAS_Bass_Pickguards", "CAS_Bass_Bridges",
                                      "CAS_Bass_Knobs", "CAS_Bass_Pickups", "CAS_Bass_Strings"};
    for (int i = 0; i < 8; i++)
        if (k == qb(g[i]))
            return role == 2 ? 1 : -1;
    for (int i = 0; i < 8; i++)
        if (k == qb(b[i]))
            return role == 3 ? 1 : -1;
    if (k == qb("CAS_Drums"))
        return role == 0 ? 2 : -1;          // (2: the kit itself)
    if (k == qb("CAS_Drums_Sticks"))
        return role == 0 ? 1 : -1;
    if (k == qb("CAS_Mic") || k == qb("CAS_Mic_Stand"))
        return role == 1 ? 1 : -1;
    return 0;
}

static QV preset_of(const char * who)
{
    static const char * const lists[2] = {"Preset_Musician_Profiles_Modifiable", "Preset_Musician_Profiles_Locked"};
    QV none = {0};
    for (int l = 0; l < 2; l++) {
        QV a = qv_section(qb(lists[l]));
        for (int i = 0; i < qv_count(a); i++) {
            QV e = qv_at(a, i);
            if (qv_key(qv_get(e, "Name")) == qb(who))
                return e;
        }
    }
    return none;
}

// hands (and feet) onto their targets: a guitar's, or the singer's and drummer's own (the clip moves them)
static bool grip_turn;          // the singer's hands turned as the mic's grips are
static bool drum_grip;          // a drummer's palms turned as the hand targets are: the sticks are skinned to the palm's
                                // bones, and an arm IK'd to the target with the palm left as the capture had it put the
                                // stick through the wrist instead of in the fist (the user: "holds the thing wrong")

// a drummer whose arms are shorter than the clip's (a woman playing Andy's moves: 0.486 m of arm to his 0.577): a
// target past her arms' reach is brought back onto it, so her hand lands on the stick instead of falling short of it
// (the 0.90 floor this replaced pulled *every* target and still left the far ones out of reach - the user: "issue in
// the drummers hands"); the sticks (the clip places them, not her hands) moved with her hands so she holds them
static bool arm_cap = false;

static void reach(BPose * p, const BSke * s, const char * hand_target)
{
    const bool guitar = strstr(hand_target, "guitar") != NULL, slave = strstr(hand_target, "slave") != NULL;
    const int apart[4] = {BONE(s, "bone_ik_hand_slave_l"), BONE(s, "bone_ik_hand_slave_r"), BONE(s, "bone_ik_foot_slave_l"), BONE(s, "bone_ik_foot_slave_r")};
    const int hand_at[2] = {guitar ? BONE(s, "bone_ik_hand_guitar_l") : apart[0], guitar ? BONE(s, "bone_ik_hand_guitar_r") : apart[1]};
    pose_world(p);                      // (once: each limb leaves its own bones' places right, and the others' weren't touched)
    for (int leg = 0; leg < 2; leg++)
        for (int i = 0; i < 2; i++) {
            const int t = leg ? apart[2 + i] : hand_at[i];
            if (t < 0)
                continue;
            float at[3], was[3];
            memcpy(at, p->wt[t], 12);
            memcpy(was, at, 12);
            const int sh = limb_bone(s, leg, i, LIMB_ROOT), mid = limb_bone(s, leg, i, LIMB_MID), hand = limb_bone(s, leg, i, LIMB_END);
            bool shrink = !leg && arm_cap && sh >= 0 && slave;
            if (shrink) {
                // her arm's own length (bicep to elbow, elbow to wrist); a target past it comes back onto it, the
                // ones within it keep the clip's own bend
                float R = 0;
                for (int q = 0; q < 2; q++) {
                    const float * t = s->t[q == 0 ? sh : mid];
                    if (t)
                        R += sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                }
                R *= 0.995f * (p->lb ? p->lb->u : 1);
                float dx[3] = {at[0] - p->wt[sh][0], at[1] - p->wt[sh][1], at[2] - p->wt[sh][2]};
                float dd = sqrtf(dx[0] * dx[0] + dx[1] * dx[1] + dx[2] * dx[2]);
                if (dd > R && dd > 0.01f)
                    for (int k = 0; k < 3; k++)
                        at[k] = p->wt[sh][k] + dx[k] * (R / dd);
            }
#ifndef __vita__
            const bool say = !leg && getenv("GHV_REACHLOG") && sh >= 0;
            float s0[3], e0[3], x0[3], qb0[4], qf0[4];
            if (say)
                memcpy(s0, p->wt[sh], 12), memcpy(e0, p->wt[mid], 12), memcpy(x0, p->wt[hand], 12), memcpy(qb0, p->lq[sh], 16), memcpy(qf0, p->lq[mid], 16);
#endif
            two_bone_at(p, sh, mid, hand, at, leg ? -1.0f : 1.0f);
#ifndef __vita__
            if (say)
                fprintf(stderr, "reach %s %c upper %.3f shape %d | S %.3f %.3f %.3f E %.3f %.3f %.3f X %.3f %.3f %.3f to %.3f %.3f %.3f | now E %.3f %.3f %.3f X %.3f %.3f %.3f | fore local %.2f %.2f %.2f %.2f now %.2f %.2f %.2f %.2f\n",
                        hand_target, i ? 'R' : 'L', s->t[mid][0], bshape.on, s0[0], s0[1], s0[2], e0[0], e0[1], e0[2], x0[0], x0[1], x0[2], at[0], at[1], at[2], p->wt[mid][0], p->wt[mid][1], p->wt[mid][2],
                        p->wt[hand][0], p->wt[hand][1], p->wt[hand][2], qf0[0], qf0[1], qf0[2], qf0[3], p->lq[mid][0], p->lq[mid][1], p->lq[mid][2], p->lq[mid][3]);
            if (say)
                fprintf(stderr, "reachq %s %c upper %.3f | upper arm's turn %.3f %.3f %.3f %.3f the skeleton's %.3f %.3f %.3f %.3f | place %.3f %.3f %.3f its %.3f %.3f %.3f | collar %.3f %.3f %.3f %.3f its %.3f %.3f %.3f %.3f\n", hand_target, i ? 'R' : 'L', s->t[mid][0],
                        qb0[0], qb0[1], qb0[2], qb0[3], s->q[sh][0], s->q[sh][1], s->q[sh][2], s->q[sh][3], p->lt[sh][0], p->lt[sh][1], p->lt[sh][2], s->t[sh][0], s->t[sh][1], s->t[sh][2],
                        p->lq[s->parent[sh]][0], p->lq[s->parent[sh]][1], p->lq[s->parent[sh]][2], p->lq[s->parent[sh]][3], s->q[s->parent[sh]][0], s->q[s->parent[sh]][1], s->q[s->parent[sh]][2], s->q[s->parent[sh]][3]);
#endif
            if (shrink) {
                // the stick nearest this hand's old target (the root's children: the clip moves them) moved as the hand was
                float d[3] = {p->wt[hand][0] - was[0], p->wt[hand][1] - was[1], p->wt[hand][2] - was[2]};
                int best = -1;
                float bd = 0.35f * 0.35f;
                const int pelvis = BONE(s, "bone_pelvis");
                for (int b = 1; b < s->n; b++) {
                    if (s->parent[b] != 0 || b == t || b == pelvis)
                        continue;
                    float e0 = p->wt[b][0] - was[0], e1 = p->wt[b][1] - was[1], e2 = p->wt[b][2] - was[2];
                    float dd = e0 * e0 + e1 * e1 + e2 * e2;
                    bool other_target = b == apart[0] || b == apart[1] || b == apart[2] || b == apart[3];
                    if (!other_target && dd < bd)
                        bd = dd, best = b;
                }
                if (best >= 0) {
                    // into the root's own axes (its world turn undone), onto the stick's place under it
                    float inv[4] = {-p->wq[0][0], -p->wq[0][1], -p->wq[0][2], p->wq[0][3]}, ld[3];
                    qrot(inv, d, ld);
                    for (int k = 0; k < 3; k++)
                        p->lt[best][k] += ld[k];
                    bone_world(p, best);
                }
            }
            if (!leg && slave && grip_turn) {
                // a singer's mic goes with the hand on it: where her arm is shorter than the performer's was, the hand stopped short of its
                // target and the mic went on without it, up to 25 cm beside an empty hand (the women, a head shorter in the arm). Not one
                // that's in the stand's clip: that stays, and she comes to it
                const int mic = BONE(s, "bone_mic_microphone"), clip = mic >= 0 ? s->parent[mic] : -1;      // (the stand's clip)
                float g[3], gl = 0, to = 0, in = 1;
                for (int k = 0; k < 3; k++) {
                    g[k] = p->wt[hand][k] - was[k], gl += g[k] * g[k];
                    to += mic >= 0 ? (p->wt[mic][k] - was[k]) * (p->wt[mic][k] - was[k]) : 9;
                }
                if (mic >= 0 && clip >= 0) {
                    in = 0;
                    for (int k = 0; k < 3; k++)
                        in += (p->wt[mic][k] - p->wt[clip][k]) * (p->wt[mic][k] - p->wt[clip][k]);
                }
                if (mic >= 0 && gl > 0.005f * 0.005f && to < 0.12f * 0.12f && in > 0.12f * 0.12f) {
                    const float m1[3] = {p->wt[mic][0] + g[0], p->wt[mic][1] + g[1], p->wt[mic][2] + g[2]};
                    set_world_pos(p, mic, m1);
                    bone_world(p, mic);
                }
            }
            if (!leg && guitar) {
                // the hand on its target, not merely as near as the arm reaches (see set_world_pos); the singer's
                // hands are left to the clip's own reach (the slave targets are at the stand, not at the mic)
                set_world_pos(p, hand, at);
                bone_world(p, hand);
            }
            if (!leg && (guitar || (slave && (grip_turn || drum_grip)))) {
                // and the hand turned as its target is (World Tour's IK carries the hand's turn: the fret hand, left as
                // the clip had it, faced away from the neck once the arm had moved, its fingers curling off the board)
                set_world_rot(p, hand, p->wq[t]);
                bone_world(p, hand);
            }
        }
}

// the strum hand's own place on the guitar: World Tour's IK target sits in the middle of the body's wood, so the hand
// strummed inside the guitar and only its wrist showed. The body is the end of the mesh nearest the bone; the hand
// goes a fifth of the way along it, over the pickups, lifted onto the strings.
static bool strum_offset(const BSke * s, const BOuts * o, float off[3])
{
    int gb = BONE(s, "bone_guitar_body"), t = BONE(s, "bone_ik_hand_guitar_r");
    if (gb < 0 || t < 0)
        return false;
    float mn = 1e30f, mx = -1e30f;
    int n = 0;
    for (int p = 0; p < o->n; p++)
        for (int v = 0; v < o->p[p].vc; v++) {
            const BVert * bv = &o->p[p].v[v];
            int dom = bv->j[0], best = bv->w[0];
            for (int k = 1; k < 4; k++)
                if (bv->w[k] > best)
                    best = bv->w[k], dom = bv->j[k];
            if (dom != gb || best < 128)
                continue;
            // the part is turned to face -z (the skin matrices are turned with it): back to the skeleton's own axes
            float raw[3] = {-bv->p[0], bv->p[1], -bv->p[2]};
            const float * IB = s->ib[gb];
            float x = IB[0] * raw[0] + IB[1] * raw[1] + IB[2] * raw[2] + IB[3];
            if (x < mn)
                mn = x;
            if (x > mx)
                mx = x;
            n++;
        }
    if (n < 8 || mx - mn < 0.2f)
        return false;
    float tx = s->t[t][0];
    float nx = fabsf(mn - tx) < fabsf(mx - tx) ? mn : mx;
    float fx = nx == mn ? mx : mn;
    // a fifth of the way along the guitar from its body's bottom: over the pickups, where the strings are strummed
    off[0] = nx + 0.2f * (fx - nx) - tx;
    off[1] = 0.035f;       // and lifted onto the strings (the pickups are under the hand otherwise)
    off[2] = 0;
    return true;
}

// the strum hand on that place (the fret hand is the IK target's own, the target bone moving along the neck)
static void reach_strum(BPose * p, const BSke * s, const float off[3])
{
    int t = BONE(s, "bone_ik_hand_guitar_r"), gb = BONE(s, "bone_guitar_body");
    int b0 = BONE(s, "bone_bicep_r"), b1 = BONE(s, "bone_forearm_r"), b2 = BONE(s, "bone_palm_r");
    if (t < 0 || gb < 0 || b0 < 0 || b1 < 0 || b2 < 0)
        return;
    pose_world(p);
    float o[3];
    qrot(p->wq[gb], off, o);
    float at[3] = {p->wt[t][0] + o[0], p->wt[t][1] + o[1], p->wt[t][2] + o[2]};
    two_bone_at(p, b0, b1, b2, at, 1);
    set_world_pos(p, b2, at);
    bone_world(p, b2);
    set_world_rot(p, b2, p->wq[t]);
}

// the singer's mic in their hand, as World Tour carries it: its clips leave the mic on its stand (a metre and more
// away) and move the hand to the mouth; the game hangs the mic on the hand. Pulling the hand to the mic instead (as
// for a hand at the stand) dragged it down to the stand, the mic at the chest while they sang. A hand already at the
// mic (singing at the stand) grips it there
static void mic_in_hand(BPose * p, const BSke * s)
{
    int mic = BONE(s, "bone_mic_microphone"), hd = BONE(s, "bone_head");
    int sl[2] = {BONE(s, "bone_ik_hand_slave_l"), BONE(s, "bone_ik_hand_slave_r")};
    int pm[2] = {BONE(s, "bone_palm_l"), BONE(s, "bone_palm_r")};
    bool old = mic < 0 || hd < 0 || sl[0] < 0 || sl[1] < 0 || pm[0] < 0 || pm[1] < 0;
    // (tried 2026-11-29: World Tour's singing clips hang the hands at the sides and carry the mic themselves, so the
    // mic hung on a hand fell to the hip. Kept for tests: GHV_HANDMIC)
#ifndef __vita__
    old = old || !getenv("GHV_HANDMIC");
#else
    old = true;
#endif
    if (!old) {
        pose_world(p);
        float dm[2], dh[2];
        for (int i = 0; i < 2; i++) {
            float a = 0, b = 0;
            for (int k = 0; k < 3; k++) {
                a += (p->wt[pm[i]][k] - p->wt[sl[i]][k]) * (p->wt[pm[i]][k] - p->wt[sl[i]][k]);
                b += (p->wt[pm[i]][k] - p->wt[hd][k]) * (p->wt[pm[i]][k] - p->wt[hd][k]);
            }
            dm[i] = sqrtf(a), dh[i] = sqrtf(b);
        }
        old = (dm[0] < dm[1] ? dm[0] : dm[1]) < 0.3f;
        if (!old) {
            int h = dh[0] < dh[1] ? 0 : 1;
            // the grip as posed (the slave's turn and place on the mic), then the mic where that grip on this hand puts it
            float cm[4], gq[4], gt[3], d[3], q[4], c[4], r[3], t[3];
            qconj(p->wq[mic], cm);
            qmul(cm, p->wq[sl[h]], gq);
            for (int k = 0; k < 3; k++)
                d[k] = p->wt[sl[h]][k] - p->wt[mic][k];
            qrot(cm, d, gt);
            qconj(gq, c);
            qmul(p->wq[pm[h]], c, q);
            qnorm(q);
            qrot(q, gt, r);
            for (int k = 0; k < 3; k++)
                t[k] = p->wt[pm[h]][k] - r[k];
            set_world_rot(p, mic, q);
            pose_world(p);
            set_world_pos(p, mic, t);
            return;
        }
    }
    grip_turn = true;
    reach(p, s, "bone_ik_hand_slave_");
    grip_turn = false;
}

// where in a singing clip its stretch of singing frames starts: the stretch where the mic stays nearest the mouth
// (from loop_start's, the mic dropped to the chest for a while in the middle of the sung lines)
static int mouth_start(const BClip * c, const BSke * s, int span, int dflt)
{
    int mic = BONE(s, "bone_mic_microphone"), hd = BONE(s, "bone_head"), n = clip_frames(c), best = dflt;
    if (mic < 0 || hd < 0 || n < span + 2)
        return dflt;
    static BPose p;
    float bestd = 1e9f;
    for (int st = 0; st + span < n; st += 6) {
        float sum = 0;
        for (int i = 0; i < 12; i++) {
            pose_bind(&p, s);
            pose_clip(&p, c, (float)(st + i * span / 12), false);
            pose_world(&p);
            float d = 0;
            for (int k = 0; k < 3; k++)
                d += (p.wt[mic][k] - p.wt[hd][k]) * (p.wt[mic][k] - p.wt[hd][k]);
            sum += sqrtf(d);
        }
        // and it must loop: the pose at its end near its start (head, hands, mic), or it jumps each time round
        float seam = 0, a[4][3];
        int sb[4] = {hd, mic, BONE(s, "bone_palm_l"), BONE(s, "bone_palm_r")};
        for (int e = 0; e < 2; e++) {
            pose_bind(&p, s);
            pose_clip(&p, c, (float)(st + e * span), false);
            pose_world(&p);
            for (int b = 0; b < 4; b++) {
                if (sb[b] < 0)
                    continue;
                if (!e)
                    memcpy(a[b], p.wt[sb[b]], 12);
                else
                    seam += sqrtf((a[b][0] - p.wt[sb[b]][0]) * (a[b][0] - p.wt[sb[b]][0]) + (a[b][1] - p.wt[sb[b]][1]) * (a[b][1] - p.wt[sb[b]][1]) +
                                  (a[b][2] - p.wt[sb[b]][2]) * (a[b][2] - p.wt[sb[b]][2]));
            }
        }
        sum += seam * 6;
        if (sum < bestd - 1e-4f)
            bestd = sum, best = st;
    }
#ifndef __vita__
    if (getenv("GHV_MICLOG"))
        plat_log("mouth_start: %d (loop_start %d) of %d", best, dflt, n);
#endif
    return best;
}

// the frame where a hand comes lowest in the clip's first bar (a drum's stroke landing)
static int lowest_hand(const BSke * s, const BClip * c, const char * side, int from, int span)
{
    char tg[48];
    snprintf(tg, sizeof(tg), "bone_ik_hand_slave_%s", side);
    int t = ske_bone(s, tg), best = from;
    float y = 1e9f;
    static BPose p;
    for (int f = from; f < from + span && f < clip_frames(c) && t >= 0; f++) {
        pose_bind(&p, s);
        pose_clip(&p, c, (float)f, false);
        pose_world(&p);
        if (p.wt[t][1] < y)
            y = p.wt[t][1], best = f;
    }
    return best;
}

// A groove's bar on the song's beat: the left stick's snare hits (where it comes down fastest, over 9 frames) on beats
// 2 and 4. The frames from where the loop closes put them anywhere: the ride's a third of a beat early. The frames to
// move the bar by (its loop, from its start, wrapping round)
static int snare_shift(const BSke * s, const BClip * c, int st, int span)
{
    int t = BONE(s, "bone_ik_hand_slave_l");
    if (t < 0 || span < 16)
        return 0;
    static BPose p;
    float y[400];
    int n = span < 400 ? span : 400;
    for (int f = 0; f < n; f++) {
        pose_bind(&p, s);
        pose_clip(&p, c, (float)(st + f), false);
        pose_world(&p);
        y[f] = p.wt[t][1];
    }
    int hit = 0;
    float best = -1e9f;
    for (int f = 0; f < n; f++) {
        float drop = y[(f + n - 9) % n] - y[f];
        if (drop > best)
            best = drop, hit = f;
    }
    int half = span / 2, sh = ((hit - span / 4) % half + half) % half;
    return sh > half / 2 ? sh - half : sh;
}

// one rocker in one role: their parts, their pictures, 64 frames of World Tour's own clips; false: not made
// The frames, as game.c takes them: guitars 16 steps of a bar x 3 strum places then 16 of the jump; the singer 32 of
// a bar singing, 16 of another, 16 more; the drummer 6 strokes x 8 (snare, hi-hat, tom, crash, floor tom, hi-hat and
// snare: the stick lands on the 4th), 8 of World Tour's idle, 8 of its arms up

// ------------------------------------------------------------------------------- each song's own playing loop
// World Tour's "Jimi" loops are played left-handed (the guitar the wrong way round, the neck upside down next to the
// rest of the band): never used, as the bake never used them (66d4729)
static bool left_handed_clip(uint32_t k)
{
    static const char * const names[] = {"Guit_Jimi_Joker_075", "Guit_Jimi_Joker_100", "Guit_Jimi_Joker_120",
                                         "Guit_Jimi_Joker_150", "Guit_Jimi_Joker_075_01", "Guit_Jimi_Joker_100_01",
                                         "Guit_Jimi_Joker_120_01"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (qb(names[i]) == k)
            return true;
    return false;
}

// World Tour gives every song its own loops (the song pak's car_male_anim_struct_<song> / car_female_...: for each
// role a pak and an anim set; the set's stance_a > idle > normal > slow / med / fast, a clip each). The guitarist's
// and the bassist's frames are baked again from the song's clip, at the song's tempo (its fretbars), as a bank beside
// the model (song/<rocker>/<clip>.b3a, B3A2 as an alt loop; song/<rocker>/map.txt: "<song> <clip>"), which the game
// plays in that song instead of the one loop every song had
static QV zone_section(const DEntry * e, int ne, uint32_t key);
static int32_t * song_ints(const DEntry * e, int ne, const char * low, const char * what, int * n);
enum { SA_MAX = 200 };
enum { DRUM_CUES = 12 };
typedef struct {
    char low[48];
    uint32_t pak[3][2], clip[3][2];         // [guitar, bass, vocals][male, female]
    // the drummer's own performance, where World Tour has one (11 songs: a full-song motion capture in 70 s parts,
    // the song's <song>_performance starting each with Band_PlaySimpleAnim at its time)
    uint32_t drum_pak, drum_clip[DRUM_CUES];
    int32_t drum_ms[DRUM_CUES];
    int ndrum;
    int nband;                          // the band's own moments (song/band.txt lines written for it)
} SongAnim;
static char band_song_dir[700];        // where song_anims_read puts the moments' clips (set by the import)

// ---------------------------------------------------------------------- the debug names (dbg.pak's strings)
// The songs' scripts name a moment's clip by its key alone; its members' own clips are named from its name
// (GSB_Jam02_Overkill: gsb_g_jam02, gsb_s_jam02, gsb_b_jam02). World Tour's debug pak has every name as text
typedef struct {
    uint32_t key;
    uint32_t at;                        // where in dbgn_text, +1 (0: empty)
} DbgName;
static DbgName * dbgn;
static uint32_t dbgn_cap;
static char * dbgn_text;
static uint32_t dbgn_len;

static void dbg_names_free(void)
{
    free(dbgn);
    free(dbgn_text);
    dbgn = NULL, dbgn_text = NULL, dbgn_cap = dbgn_len = 0;
}

static void dbg_names_load(Disc * d)
{
    dbg_names_free();
    uint32_t n = 0;
    uint8_t * b = disc_unpacked(d, "DATA/COMPRESSED/PAK/dbg.pak.xen", &n);
    if (!b)
        return;
    uint32_t count = 0;
    dbgn_cap = 1u << 19;
    dbgn = calloc(dbgn_cap, sizeof(DbgName));
    dbgn_text = malloc(n + 1);
    for (uint32_t i = 0; dbgn && dbgn_text && i < n;) {
        uint32_t j = i;
        while (j < n && (isalnum(b[j]) || b[j] == '_'))
            j++;
        if (j - i >= 4 && j - i < 120) {
            char tmp[128];
            memcpy(tmp, b + i, j - i);
            tmp[j - i] = 0;
            uint32_t k = qb(tmp), h = (k * 2654435761u) & (dbgn_cap - 1);
            while (dbgn[h].at && dbgn[h].key != k)
                h = (h + 1) & (dbgn_cap - 1);
            if (!dbgn[h].at && dbgn_len + (j - i) + 1 < n) {
                dbgn[h].key = k;
                dbgn[h].at = dbgn_len + 1;
                memcpy(dbgn_text + dbgn_len, tmp, j - i + 1);
                dbgn_len += j - i + 1;
                count++;
            }
        }
        i = j > i ? j : i + 1;
    }
    free(b);
    plat_log("disc band: %u debug names", (unsigned)count);
}

static const char * dbg_name(uint32_t k)
{
    if (!dbgn)
        return NULL;
    for (uint32_t h = (k * 2654435761u) & (dbgn_cap - 1); dbgn[h].at; h = (h + 1) & (dbgn_cap - 1))
        if (dbgn[h].key == k)
            return dbgn_text + dbgn[h].at - 1;
    return NULL;
}
static SongAnim song_anims[SA_MAX];
static int nsong_anims;

// a directory's file whose name (less suffix, any case) has this key: World Tour names paks by key
static bool disc_name_by_key(Disc * d, const char * dirpath, uint32_t key, const char * suffix, char * out, size_t n)
{
    uint32_t sec = d->root, sz = d->root_size;
    bool is_dir = true;
    char part[128];
    const char * p = dirpath;
    while (*p) {
        const char * sl = strchr(p, '/');
        size_t l = sl ? (size_t)(sl - p) : strlen(p);
        if (l >= sizeof(part))
            return false;
        memcpy(part, p, l);
        part[l] = 0;
        if (!dir_find(d, sec, sz, part, &sec, &sz, &is_dir) || !is_dir)
            return false;
        p += l + (sl ? 1 : 0);
    }
    uint8_t * b = malloc(sz);
    if (!b || !rd(d, d->base + (int64_t)sec * 2048, b, sz)) {
        free(b);
        return false;
    }
    bool found = false;
    size_t sl = strlen(suffix);
    for (uint32_t o = 0; o + 14 <= sz && !found; ) {
        uint16_t l = (uint16_t)(b[o] | b[o + 1] << 8);
        uint8_t len = b[o + 13];
        if (l == 0xFFFF || o + 14 + len > sz) {
            o = (o / 2048 + 1) * 2048;          // (the rest of this sector's padding)
            continue;
        }
        if (len > sl && len < 120) {
            char nm[128];
            memcpy(nm, b + o + 14, len);
            nm[len] = 0;
            if (strcasecmp(nm + len - sl, suffix) == 0) {
                nm[len - sl] = 0;
                if (qb(nm) == key) {
                    snprintf(out, n, "%s", nm);
                    found = true;
                }
            }
        }
        o = (o + 14 + len + 3) & ~3u;
    }
    free(b);
    return found;
}

// The guitarists' own highways (PAK/highway_<who>.pak.xen: a 512x1024 skin each), out as disc/hw/hw_<who>.png for the
// game's Highway list: World Tour plays each guitarist's own
static int highways_import(Disc * d)
{
    uint32_t sec = d->root, sz = d->root_size;
    bool is_dir = true;
    static const char * const path[3] = {"DATA", "COMPRESSED", "PAK"};
    for (int i = 0; i < 3; i++)
        if (!dir_find(d, sec, sz, path[i], &sec, &sz, &is_dir) || !is_dir)
            return 0;
    uint8_t * b = malloc(sz);
    if (!b || !rd(d, d->base + (int64_t)sec * 2048, b, sz)) {
        free(b);
        return 0;
    }
    char dir[600];
    snprintf(dir, sizeof(dir), "%sdisc/hw/", plat_data_dir());
    dl_mkdirs(dir);
    int made = 0;
    for (uint32_t o = 0; o + 14 <= sz;) {
        uint16_t l = (uint16_t)(b[o] | b[o + 1] << 8);
        uint8_t len = b[o + 13];
        if (l == 0xFFFF || o + 14 + len > sz) {
            o = (o / 2048 + 1) * 2048;
            continue;
        }
        char nm[128] = "";
        if (len < 120) {
            memcpy(nm, b + o + 14, len);
            nm[len] = 0;
        }
        o = (o + 14 + len + 3) & ~3u;
        size_t nl = strlen(nm);
        if (strncasecmp(nm, "highway_", 8) != 0 || nl < 17 || strcasecmp(nm + nl - 8, ".pak.xen") != 0)
            continue;
        char who[64], full[200];
        snprintf(who, sizeof(who), "%.*s", (int)(nl - 16), nm + 8);
        for (char * c = who; *c; c++)
            *c = (char)tolower((unsigned char)*c);
        snprintf(full, sizeof(full), "DATA/COMPRESSED/PAK/%s", nm);
        uint32_t n = 0;
        uint8_t * pak = disc_unpacked(d, full, &n);
        if (!pak)
            continue;
        DEntry * e = malloc(256 * sizeof(DEntry));
        static DImg im[64];
        int ne = e ? pak_entries(pak, n, e, 256) : 0, ni = 0;
        for (int i = 0; i < ne; i++)
            if (e[i].type == qb(".tex"))
                ni += tex_dict(e[i].data, e[i].size, im + ni, 64 - ni);
        // the skin: the dictionary's biggest picture, taller than wide
        int best = -1;
        for (int i = 0; i < ni; i++)
            if (im[i].h >= im[i].w && (best < 0 || im[i].w * im[i].h > im[best].w * im[best].h))
                best = i;
        // (a 32 x 32 swatch isn't a highway: Axel's pack has one, and his highway came out a white sheet)
        if (best >= 0 && img_decode(&im[best]) && im[best].rgba && im[best].w >= 64 && im[best].h >= 64) {
            char out[700];
            snprintf(out, sizeof(out), "%shw_%s.png", dir, who);
            if (stbi_write_png(out, im[best].w, im[best].h, 4, im[best].rgba, im[best].w * 4))
                made++;
        }
        for (int i = 0; i < ni; i++) {
            free(im[i].rgba);
            im[i].rgba = NULL;
        }
        free(e);
        free(pak);
    }
    free(b);
    plat_log("disc band: %d guitarists' highways", made);
    return made;
}

// The song's band moments (its performance script's band_playclip: a clip a member, or two or three together, from a
// frame to a frame at a time): each member's part cut to what's played (song/clips/<key>.bka) and a line in
// song/band.txt: "<song> <role> <ms> <length ms> <key> <clip> <beat ms> <phase>" (role 1 the singer, 2 the guitarist,
// 3 the bassist; clip: the member's own clip's name, what kind of moment it is (g_metalsolo04, gsb_s_jam02 ...); beat
// ms: the song's beat there, phase: where in the beat it starts, thousandths - so a song not World Tour's can play it
// on its own beat at its own tempo)
static FILE * band_list;

static int band_moments(const char * low, QV perf, const DEntry * e, int ne, const int32_t * fb, int nfb)
{
    int made = 0;
    uint32_t ska = qb(".ska");
    for (int i = 0; i < qv_count(perf) && band_list; i++) {
        QV ev = qv_at(perf, i), pr = qv_get(ev, "params");
        if (qv_key(qv_get(ev, "scr")) != qb("band_playclip"))
            continue;
        const char * nm = dbg_name(qv_key(qv_get(pr, "clip")));
        if (!nm)
            continue;
        char lo[128], pre[16];
        snprintf(lo, sizeof(lo), "%s", nm);
        for (char * q = lo; *q; q++)
            *q = (char)tolower((unsigned char)*q);
        const char * us = strchr(lo, '_');
        if (!us || us - lo >= (int)sizeof(pre))
            continue;
        memcpy(pre, lo, (size_t)(us - lo));
        pre[us - lo] = 0;
        // its name less the song's (GSB_Jam02_Overkill: jam02), or as it is (G_Attached01)
        char base[2][128];
        snprintf(base[0], sizeof(base[0]), "%s", us + 1);
        snprintf(base[1], sizeof(base[1]), "%s", us + 1);
        char * cut = strrchr(base[1], '_');
        if (cut)
            *cut = 0;
        int32_t ms = (int32_t)qv_num(qv_get(ev, "time"), 0);
        float sf = qv_num(qv_get(pr, "startframe"), 0), ef = qv_num(qv_get(pr, "endframe"), -1);
        for (const char * m = pre; *m; m++) {
            int role = *m == 's' ? 1 : *m == 'g' ? 2 : *m == 'b' ? 3 : 0;
            if (!role)
                continue;
            const DEntry * got = NULL;
            char cand_used[200] = "";
            for (int bi = 0; bi < 2 && !got; bi++)
                for (int form = 0; form < 3 && !got; form++) {
                    char cand[200];
                    if (form == 0 && pre[1] == 0)
                        snprintf(cand, sizeof(cand), "%s_%s", pre, base[bi]);
                    else if (form == 1 && pre[1])
                        snprintf(cand, sizeof(cand), "%s_%c_%s", pre, *m, base[bi]);
                    else if (form == 2 && pre[1])
                        snprintf(cand, sizeof(cand), "%s_%s_%c", pre, base[bi], *m);
                    else
                        continue;
                    uint32_t k = qb(cand);
                    for (int j = 0; j < ne && !got; j++)
                        if (e[j].type == ska && e[j].full == k)
                            got = &e[j];
                    if (got)
                        snprintf(cand_used, sizeof(cand_used), "%s", cand);
                }
            if (!got)
                continue;
            static BClip c;
            if (!clip_parse(got->data, got->size, &c))
                continue;
            float f0 = sf * 2, f1 = ef >= 0 ? ef * 2 : (float)clip_frames(&c);
            if (f1 > clip_frames(&c))
                f1 = (float)clip_frames(&c);
            if (f1 - f0 >= 30) {
                char key[64], path[800];
                snprintf(key, sizeof(key), "%08x_%d_%d", got->full, (int)f0, (int)f1);
                uint32_t kk = qb(key);
                snprintf(path, sizeof(path), "%ssong/clips/%08x.bka", band_song_dir, kk);
                FILE * t = fopen(path, "rb");
                bool there = t != NULL;
                if (t)
                    fclose(t);
                if (there || clip_cut_write(&c, f0, f1, path)) {
                    int beat = 500, phase = 0;
                    for (int b = 0; fb && b + 1 < nfb; b++)
                        if (fb[b] <= ms && ms < fb[b + 1]) {
                            beat = fb[b + 1] - fb[b];
                            phase = beat > 0 ? (int)((ms - fb[b]) * 1000LL / beat) : 0;
                            break;
                        }
                    fprintf(band_list, "%s %d %d %d %08x %s %d %d\n", low, role, ms, (int)((f1 - f0) / 60 * 1000), kk, cand_used,
                            beat, phase);
                    made++;
                }
            }
            clip_free(&c);
        }
    }
    return made;
}

static void song_anims_read(Disc * d)
{
    nsong_anims = 0;
    dbg_names_load(d);
    {
        char path[800];
        snprintf(path, sizeof(path), "%ssong/clips/", band_song_dir);
        dl_mkdirs(path);
        snprintf(path, sizeof(path), "%ssong/band.txt", band_song_dir);
        band_list = band_song_dir[0] ? fopen(path, "w") : NULL;
    }
    QV list = qv_section(qb("gh_songlist")), props = qv_section(qb("permanent_songlist_props"));
    int ns = qv_count(list);
    for (int i = 0; i < ns && nsong_anims < SA_MAX; i++) {
        uint32_t k = qv_key(qv_at(list, i));
        QV s = {0}, v;
        uint32_t it = 0, mk;
        while (qv_member(props, &it, &mk, &v))
            if (mk == k) {
                s = v;
                break;
            }
        const char * nm = qv_str(qv_get(s, "name"));
        if (!nm)
            continue;
        SongAnim * a = &song_anims[nsong_anims];
        memset(a, 0, sizeof(*a));
        int j = 0;
        for (; nm[j] && j < 47; j++)
            a->low[j] = (char)tolower((unsigned char)nm[j]);
        a->low[j] = 0;
        char path[200];
        snprintf(path, sizeof(path), "DATA/COMPRESSED/SONGS/%s_song.pak.xen", a->low);
        uint32_t size = 0;
        uint8_t * pak = disc_unpacked(d, path, &size);
        if (!pak)
            continue;
        enum { MAXE = 512 };
        DEntry * e = malloc(MAXE * sizeof(DEntry));
        int ne = e ? pak_entries(pak, size, e, MAXE) : 0;
        // the tempo: the beats' middle spacing
        int nfb = 0;
        int32_t * fb = song_ints(e, ne, a->low, "fretbars", &nfb);
        double bpm = 100;
        if (fb && nfb > 8) {
            int nd = nfb - 1;
            int32_t * dd = malloc(sizeof(int32_t) * (size_t)nd);
            for (int q = 0; q < nd; q++)
                dd[q] = fb[q + 1] - fb[q];
            for (int x = 1; x < nd; x++)         // (insertion sort: a few hundred beats)
                for (int y = x; y > 0 && dd[y - 1] > dd[y]; y--) {
                    int32_t t = dd[y];
                    dd[y] = dd[y - 1];
                    dd[y - 1] = t;
                }
            if (dd[nd / 2] > 0)
                bpm = 60000.0 / dd[nd / 2];
            free(dd);
        }
        const char * bucket = bpm < 87.5 ? "slow" : bpm < 110 ? "med" : "fast";
        static const char * const sx[2] = {"car_male_anim_struct_%s", "car_female_anim_struct_%s"};
        static const char * const rn[3] = {"guitar", "bass", "vocals"};
        for (int g = 0; g < 2; g++) {
            char key[128];
            snprintf(key, sizeof(key), sx[g], a->low);
            QV st = zone_section(e, ne, qb(key));
            for (int r = 0; r < 3; r++) {
                QV ro = qv_get(st, rn[r]);
                uint32_t set = qv_key(qv_get(ro, "anim_set")), pk = qv_key(qv_get(ro, "pak"));
                QV arr = qv_get(qv_get(qv_get(qv_get(qv_section(set), "stance_a"), "idle"), "normal"), bucket);
                for (int i = 0; i < qv_count(arr) && pk; i++) {
                    uint32_t ck = qv_key(qv_at(arr, i));
                    if (left_handed_clip(ck))
                        continue;
                    a->clip[r][g] = ck;
                    a->pak[r][g] = pk;
                    break;
                }
            }
        }
        {
            char key[128];
            snprintf(key, sizeof(key), "car_male_anim_struct_%s", a->low);
            a->drum_pak = qv_key(qv_get(qv_get(zone_section(e, ne, qb(key)), "drum"), "pak"));
            snprintf(key, sizeof(key), "%s_performance", a->low);
            QV perf = zone_section(e, ne, qb(key));
            for (int i = 0; i < qv_count(perf) && a->drum_pak && a->ndrum < DRUM_CUES; i++) {
                QV ev = qv_at(perf, i), pr = qv_get(ev, "params");
                if (qv_key(qv_get(ev, "scr")) != qb("Band_PlaySimpleAnim") || qv_key(qv_get(pr, "name")) != qb("drummer"))
                    continue;
                uint32_t ck = qv_key(qv_get(pr, "anim"));
                if (!ck)
                    continue;
                a->drum_clip[a->ndrum] = ck;
                a->drum_ms[a->ndrum++] = (int32_t)qv_num(qv_get(ev, "time"), 0);
            }
            a->nband = band_moments(a->low, perf, e, ne, fb, nfb);
        }
        free(fb);
        free(e);
        free(pak);
        if (a->clip[0][0] || a->clip[1][0] || a->clip[2][0] || a->ndrum || a->nband)
            nsong_anims++;
    }
    int moments = 0;
    for (int i = 0; i < nsong_anims; i++)
        moments += song_anims[i].nband;
    plat_log("disc band: %d songs with their own loops; %d band moments", nsong_anims, moments);
    if (band_list)
        fclose(band_list);
    band_list = NULL;
    dbg_names_free();
}


// A song's own loop is one performer's motion capture, for everyone: its hair and coat-tail bones (95-111) are that
// performer's, and turned this rocker's hair and tails as they were his - twisted, stretched off the head. Theirs as
// they hang (the bind) instead
// The instrument brought within the arms' reach: a song's loop is one man's motion capture, and on a rocker with shorter
// arms (the women most) the hands' targets on the guitar were past where the arm goes - the hand was pulled off the end
// of a straight arm, the arm "way too far out". The guitar slides toward whichever shoulder is short, as far as it's
// short (a few percent over the arm's length is World Tour's own: the hand placing takes that)
static void fit_guitar(BPose * p, const BSke * s)
{
    int gb = BONE(s, "bone_guitar_body");
    if (gb < 0)
        return;
    pose_world(p);
    float worst = 0, dir[3] = {0, 0, 0};
    for (int i = 0; i < 2; i++) {
        const int b0 = limb_bone(s, 0, i, LIMB_ROOT), b1 = limb_bone(s, 0, i, LIMB_MID), b2 = limb_bone(s, 0, i, LIMB_END);
        const int t = i ? BONE(s, "bone_ik_hand_guitar_r") : BONE(s, "bone_ik_hand_guitar_l");
        if (b0 < 0 || b1 < 0 || b2 < 0 || t < 0)
            continue;
        float len, d[3], dl = 0;
        float u[3] = {p->wt[b1][0] - p->wt[b0][0], p->wt[b1][1] - p->wt[b0][1], p->wt[b1][2] - p->wt[b0][2]};
        float v[3] = {p->wt[b2][0] - p->wt[b1][0], p->wt[b2][1] - p->wt[b1][1], p->wt[b2][2] - p->wt[b1][2]};
        len = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]) + sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int k = 0; k < 3; k++) {
            d[k] = p->wt[t][k] - p->wt[b0][k];
            dl += d[k] * d[k];
        }
        dl = sqrtf(dl);
        float over = dl - len * 1.03f;
        if (len > 0.05f && dl > 1e-4f && over > worst) {
            worst = over;
            for (int k = 0; k < 3; k++)
                dir[k] = d[k] / dl;
        }
    }
    if (worst <= 0)
        return;
    float at[3];
    for (int k = 0; k < 3; k++)
        at[k] = p->wt[gb][k] - dir[k] * worst;
    set_world_pos(p, gb, at);
}

static void keep_hair(BPose * p, const BSke * s)
{
    for (int b = 95; b <= 111 && b < s->n; b++) {
        memcpy(p->lq[b], s->q[b], sizeof(p->lq[b]));
        memcpy(p->lt[b], s->t[b], sizeof(p->lt[b]));
    }
}

// a guitarist's frames and fret-hand layers from another loop, as build_rocker makes them from its own: the same
// strum, chord and fret places, the layers on the model's own layer bones. Out as the model holds them (turned to face
// -z): mats [steps*3+16][s->n][12], layers [steps][LFRETS][1][nl][12]
// steps: the groove's steps a bar (16 in a bake; a song's own loop posed at the song's start takes 48, every third of
// World Tour's frames: at 16 it moved in nine-frame strides the curve between couldn't hide). Mats [steps x 3 strum
// poses, then 16 more]
static bool guitar_frames(const BSke * s, const BClip * loop, const BClip * strum, const BClip * chord, const float fz[4][3],
                          const float soff[3], int fpb, const int32_t * lbone, int nl, float * out_mats, float * out_lay,
                          int steps)
{
    enum { SPAN = 144 };
    static BPose p;
    static float fm[BBONES][12];
    static const float sg[3] = {-1, 1, -1};
    int st = loop_start(loop, s, SPAN), ir = BONE(s, "bone_ik_hand_guitar_r"), fup = 0, fdown = 0;
    float yup = -1e9f, ydown = 1e9f;
    for (int f = 0; f <= clip_frames(strum) && ir >= 0; f++) {
        pose_bind(&p, s);
        pose_clip(&p, loop, (float)st, false);
        pose_clip(&p, strum, (float)f, true);
        pose_world(&p);
        if (p.wt[ir][1] > yup)
            yup = p.wt[ir][1], fup = f;
        if (p.wt[ir][1] < ydown)
            ydown = p.wt[ir][1], fdown = f;
    }
    float sf[3] = {(float)fup, (float)(fup + fdown) / 2, (float)fdown};
#define TURN(dst, M) do { for (int r_ = 0; r_ < 3; r_++) { for (int c_ = 0; c_ < 3; c_++) (dst)[r_ * 4 + c_] = sg[r_] * (M)[r_ * 4 + c_] * sg[c_]; (dst)[r_ * 4 + 3] = sg[r_] * (M)[r_ * 4 + 3]; } } while (0)
    for (int k = 0; k < steps; k++)
        for (int j = 0; j < 3; j++) {
            pose_bind(&p, s);
            pose_clip(&p, loop, (float)st + (float)k * SPAN / steps, false);
            keep_hair(&p, s);
            pose_clip(&p, chord, 0, true);
            pose_clip(&p, strum, sf[j], true);
            if (fpb >= 0)
                memcpy(p.lt[fpb], fz[1], 12);
            fit_guitar(&p, s);
            reach(&p, s, "bone_ik_hand_guitar_");
            reach_strum(&p, s, soff);
            pose_skin(&p, fm);
            for (int b = 0; b < s->n; b++)
                TURN(out_mats + ((size_t)(k * 3 + j) * s->n + b) * 12, fm[b]);
        }
    for (int k = 0; k < 16; k++)
        memcpy(out_mats + (size_t)(steps * 3 + k) * s->n * 12, out_mats + (size_t)(k * steps / 16 * 3 + 1) * s->n * 12,
               sizeof(float) * 12 * (size_t)s->n);
    // the fret hand's layers at the groove's own steps (16 in a bake; 48 for a song's own loop): each posed with the
    // body exactly where the frame of that step has it, so the runtime's guitar-body correction (band3d.c) carries
    // the hand from the very pose it was made on (at 16 layers under a 48-step loop it read another step's guitar,
    // and the fret hand came off the neck)
    for (int k = 0; out_lay && k < steps; k++)
        for (int i = 0; i < LFRETS; i++) {
            pose_bind(&p, s);
            pose_clip(&p, loop, (float)st + (float)k * SPAN / steps, false);
            keep_hair(&p, s);
            pose_clip(&p, chord, 0, true);
            pose_clip(&p, strum, sf[1], true);
            if (fpb >= 0)
                memcpy(p.lt[fpb], fz[i], 12);
            fit_guitar(&p, s);
            reach(&p, s, "bone_ik_hand_guitar_");
            reach_strum(&p, s, soff);
            pose_skin(&p, fm);
            for (int q = 0; q < nl; q++)
                TURN(out_lay + ((size_t)(k * LFRETS + i) * nl + q) * 12, fm[lbone[q]]);
        }
#undef TURN
    return true;
}

// a singer's frames from another loop, as build_rocker makes them from its own (two bars, a stretch further on, the bar
// after), out as the model holds them
static bool singer_frames(const BSke * s, const BClip * loop, float * out_mats, int nframes)
{
    enum { SPAN = 144 };
    // 64 as a bake has them (a bar singing, a bar's mic down, 16 more), then the song's next bars singing, 32 frames each:
    // the same bar over and over was the singer's whole song
    int NF = nframes >= 64 && (nframes - 64) % 32 == 0 ? nframes : 64, len = clip_frames(loop);
    static BPose p;
    static float fm[BBONES][12];
    static const float sg[3] = {-1, 1, -1};
    int st = loop_start(loop, s, SPAN), st2 = loop_start(loop, s, SPAN * 2) + SPAN / 2, sm = mouth_start(loop, s, SPAN, st);
    for (int i = 0; i < NF; i++) {
        float f = i < 32 ? (float)(sm + i * SPAN / 32) : i < 48 ? (float)(st2 + (i - 32) * SPAN / 16) : i < 64 ? (float)(st + SPAN + (i - 48) * SPAN / 16)
                         : (float)(sm + (32 + (i - 64)) * SPAN / 32);
        if (len > 1)
            f = fmodf(f, (float)len);       // (past the clip's end it held its last frame: round to its start)
        pose_bind(&p, s);
        pose_clip(&p, loop, f, false);
        keep_hair(&p, s);
#ifndef __vita__
        if (!getenv("GHV_NOREACH"))
#endif
        mic_in_hand(&p, s);
#ifndef __vita__
        if (getenv("GHV_MICLOG") && (i % 8) == 0) {
            pose_world(&p);
            static const char * const nm[] = {"bone_head", "bone_palm_l", "bone_palm_r", "bone_mic_microphone", "bone_ik_hand_slave_l",
                                              "bone_ik_hand_slave_r", "bone_mic_stand"};
            char line[600];
            int o = snprintf(line, sizeof(line), "mic f%d:", i);
            for (int k = 0; k < 7; k++) {
                int b = ske_bone(s, nm[k]);
                if (b >= 0)
                    o += snprintf(line + o, sizeof(line) - (size_t)o, " %s(%.2f %.2f %.2f)", nm[k] + 5, p.wt[b][0], p.wt[b][1], p.wt[b][2]);
            }
            plat_log("%s", line);
        }
#endif
        pose_skin(&p, fm);
        for (int b = 0; b < s->n; b++) {
            float * d = out_mats + ((size_t)i * s->n + b) * 12;
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++)
                    d[r * 4 + c] = sg[r] * fm[b][r * 4 + c] * sg[c];
                d[r * 4 + 3] = sg[r] * fm[b][r * 4 + 3];
            }
        }
    }
    return true;
}

// a clip's file bytes by its key, from a pak named by its key (the last pak kept: songs share them)
static uint8_t * song_clip_raw(Disc * d, uint32_t pak, uint32_t clip, uint32_t * n_out)
{
    static uint32_t have_key;
    static uint8_t * have;
    static uint32_t have_n;
    if (!d) {
        free(have);
        have = NULL;
        have_key = 0;
        return NULL;
    }
    if (pak != have_key) {
        free(have);
        have = NULL;
        have_key = pak;
        char nm[128];
        if (disc_name_by_key(d, "DATA/COMPRESSED/PAK", pak, ".pak.xen", nm, sizeof(nm)))
            have = pak_load(d, nm, &have_n);
    }
    if (!have)
        return NULL;
    for (uint32_t o = 0; o + 32 <= have_n; o += 32) {
        if (be32(have + o) == qb(".last"))
            break;
        if (be32(have + o + 16) == clip || be32(have + o + 20) == clip) {
            uint32_t at = o + be32(have + o + 4), n = be32(have + o + 8);
            if (at + n > have_n)
                return NULL;
            uint8_t * b = malloc(n);
            if (b)
                memcpy(b, have + at, n);
            *n_out = n;
            return b;
        }
    }
    return NULL;
}

// a clip from a pak in memory, its bytes as they are (the game reads them again at a song's start)
static bool clip_save(const uint8_t * pak, uint32_t size, uint32_t want, const char * path)
{
    for (uint32_t o = 0; o + 32 <= size; o += 32) {
        if (be32(pak + o) == qb(".last"))
            break;
        if (be32(pak + o + 16) == want || be32(pak + o + 20) == want) {
            uint32_t at = o + be32(pak + o + 4), n = be32(pak + o + 8);
            return at + n <= size && disc_write_file(path, pak + at, n);
        }
    }
    return false;
}

// The songs' clips, once each (song/clips/<key>.ska), and which song plays which (song/songs.txt: "<song> <role>
// <female> <clip>"): what the game needs, with each rocker's rig, to pose a song's own loop at its start
static void song_clips_write(Disc * d, const char * dir)
{
    char cd[700], path[800];
    snprintf(cd, sizeof(cd), "%ssong/clips/", dir);
    dl_mkdirs(cd);
    snprintf(path, sizeof(path), "%ssong/songs.txt", dir);
    FILE * f = fopen(path, "w");
    int saved = 0;
    for (int i = 0; i < nsong_anims && f; i++)
        for (int r = 0; r < 3; r++)
            for (int g = 0; g < 2; g++) {
                uint32_t ck = song_anims[i].clip[r][g];
                if (!ck)
                    continue;
                snprintf(path, sizeof(path), "%s%08x.ska", cd, ck);
                FILE * t = fopen(path, "rb");
                bool there = t != NULL;
                if (t)
                    fclose(t);
                uint32_t n = 0;
                uint8_t * b = there ? NULL : song_clip_raw(d, song_anims[i].pak[r][g], ck, &n);
                if (b) {
                    there = disc_write_file(path, b, n);
                    saved += there;
                    free(b);
                }
                if (there)
                    fprintf(f, "%s %d %d %08x\n", song_anims[i].low, r < 2 ? r + 2 : 1, g, ck);
            }
    if (f)
        fclose(f);
    // the drummers' own performances: "<song> <ms> <clip>", a part a line, in order (song/drums.txt)
    snprintf(path, sizeof(path), "%ssong/drums.txt", dir);
    f = fopen(path, "w");
    int dsongs = 0;
    for (int i = 0; i < nsong_anims && f; i++) {
        bool all = song_anims[i].ndrum > 0;
        for (int c = 0; c < song_anims[i].ndrum && all; c++) {
            uint32_t ck = song_anims[i].drum_clip[c];
            snprintf(path, sizeof(path), "%s%08x.ska", cd, ck);
            FILE * t = fopen(path, "rb");
            bool there = t != NULL;
            if (t)
                fclose(t);
            uint32_t n = 0;
            uint8_t * b = there ? NULL : song_clip_raw(d, song_anims[i].drum_pak, ck, &n);
            if (b) {
                there = disc_write_file(path, b, n);
                saved += there;
                free(b);
            }
            all = there;
        }
        if (!all)
            continue;
        for (int c = 0; c < song_anims[i].ndrum; c++)
            fprintf(f, "%s %d %08x\n", song_anims[i].low, song_anims[i].drum_ms[c], song_anims[i].drum_clip[c]);
        dsongs++;
    }
    if (f)
        fclose(f);
    song_clip_raw(NULL, 0, 0, NULL);
    plat_log("disc band: %d of the songs' own clips, %d drummers' performances", saved, dsongs);
}

// a guitarist's or bassist's rig (song/<rocker>.rig): the skeleton as built, the fret places, the strum's and chord's
// clips (saved beside the songs'), for the game to pose a song's loop on
static void rig_write(const char * dir, const char * name, const BSke * s, const float fz[4][3], const float soff[3], int fpb,
                      bool female, const uint8_t * perm, uint32_t perm_n, const char * strum, const char * chord)
{
    char path[800];
    uint32_t sk = strum[0] ? qb(strum) : 0, ck = chord[0] ? qb(chord) : 0;
    if (sk) {
        snprintf(path, sizeof(path), "%ssong/clips/%08x.ska", dir, sk);
        clip_save(perm, perm_n, sk, path);
    }
    if (ck) {
        snprintf(path, sizeof(path), "%ssong/clips/%08x.ska", dir, ck);
        clip_save(perm, perm_n, ck, path);
    }
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, name);
    FILE * f = fopen(path, "wb");
    if (!f)
        return;
    int32_t h[3] = {(int32_t)sizeof(BSke), fpb, female ? 1 : 0};
    bool ok = fwrite("RIG1", 4, 1, f) == 1 && fwrite(h, 12, 1, f) == 1 && fwrite(s, sizeof(BSke), 1, f) == 1 &&
              fwrite(fz, 48, 1, f) == 1 && fwrite(&sk, 4, 1, f) == 1 && fwrite(&ck, 4, 1, f) == 1 &&
              fwrite(soff, 12, 1, f) == 1;
    if (fclose(f) != 0 || !ok)
        remove(path);
}

// ---- how a song is won and lost. World Tour filmed its musicians at both, and nothing of it was ever taken: a hundred and eighty ways to celebrate (a kick, kung fu, Elvis, a robot, a dive off the stage) and over
// a hundred to lose (depressed, a tantrum, a kick at the amps, walking off), by each of the four, and some of all four together - among them one for each of them being the one it was lost by, the others
// turning on them. Each a small file of its own on the disc. In a folder of their own with the player's data, moves/, whoever the band is from (a phone's or a Vita's comes with the game, and can have these on top),
// cut to 60 frames a second as the songs' clips are, and listed in ends.txt there:
//   <kind: W won, L lost, I coming on> <scene: 0 one alone; else which, its four made together> <role> <key> <ms> <name>
static const struct { char kind; uint8_t scene; const char * name; } ends_take[] = {
    // all four in one
    {'W', 1, "gsbd_%c_win_crowdhype01"}, {'W', 2, "gsbd_%c_win_elvis01"}, {'W', 3, "gsbd_%c_win_pointing01"},
    {'L', 1, "gsbd_%c_lose_angryatcrowd01"}, {'L', 2, "gsbd_%c_lose_tantrum01"},
    {'L', 10, "bdgs_%c_drummer_lose_01"}, {'L', 11, "bdgs_%c_singer_lose_01"}, {'L', 12, "bdgs_%c_guitarist_lose_01"}, {'L', 13, "bdgs_%c_bassist_lose_01"},      // (10 + whose fault it was)
    {'I', 1, "gsbd_uj_intro01_%c"},
    // each by themselves
    {'W', 0, "%c_alla_win_generic"}, {'W', 0, "%c_alla_win_jump"}, {'W', 0, "%c_jeff_win_adjust"}, {'W', 0, "%c_jeff_win_kick"}, {'W', 0, "%c_jeff_win_kungfu"},
    {'W', 0, "%c_jeff_win_pretentious"}, {'W', 0, "%c_jeff_win_robot"}, {'W', 0, "%c_jeff_win_scary"}, {'W', 0, "%c_jeff_win_stagedive"}, {'W', 0, "%c_jeff_win_waving"},
    {'W', 0, "%c_kris_win_crowdhype01"}, {'W', 0, "%c_kris_win_elvis"}, {'W', 0, "%c_kris_win_kick"}, {'W', 0, "%c_kris_win_kungfu"}, {'W', 0, "%c_kris_win_pretentious"},
    {'W', 0, "%c_kris_win_robot"}, {'W', 0, "%c_kris_win_scary"}, {'W', 0, "%c_kris_win_stagedive"}, {'W', 0, "%c_kris_win_waving"}, {'W', 0, "%c_ringers_take02_wins01"}, {'W', 0, "%c_ringers_take03_wins02"},
    {'L', 0, "%c_jeff_lose_depressed"}, {'L', 0, "%c_jeff_lose_fearful"}, {'L', 0, "%c_jeff_lose_kickinstrument"}, {'L', 0, "%c_jeff_lose_pretentious"}, {'L', 0, "%c_jeff_lose_walkoff"},
    {'L', 0, "%c_jeff_lose_smash"}, {'L', 0, "%c_kris_lose_angryatcrowd"}, {'L', 0, "%c_kris_lose_depressed"}, {'L', 0, "%c_kris_lose_pretentious"}, {'L', 0, "%c_kris_lose_tantrum"},
};

static int ends_write(Disc * d, void (*progress)(float done, const char * what))
{
    enum { MANY = sizeof(ends_take) / sizeof(ends_take[0]), MAXE = 64 };
    char path[800], tmp[800], fin[800];
    snprintf(path, sizeof(path), "%smoves/", plat_data_dir());
    dl_mkdirs(path);
    snprintf(tmp, sizeof(tmp), "%smoves/ends.txt.tmp", plat_data_dir()), snprintf(fin, sizeof(fin), "%smoves/ends.txt", plat_data_dir());
    FILE * f = fopen(tmp, "w");
    if (!f)
        return 0;
    const uint32_t ska = qb(".ska");
    int made = 0;
    for (int i = 0; i < MANY; i++)
        for (int r = 0; r < 4; r++) {
            if (progress && r == 0)
                progress((float)i / MANY, "HOW THE BAND WINS AND LOSES");
            char name[48];
            snprintf(name, sizeof(name), ends_take[i].name, "dsgb"[r]);
            snprintf(path, sizeof(path), "DATA/COMPRESSED/PAK/%s.pak.xen", name);
            uint32_t size = 0;
            uint8_t * pak = disc_unpacked(d, path, &size);
            if (!pak)
                continue;               // (not every one of them was filmed doing every one)
            static DEntry e[MAXE];
            const int ne = pak_entries(pak, size, e, MAXE);
            const DEntry * got = NULL;
            for (int k = 0; k < ne; k++)
                if (e[k].type == ska && (!got || e[k].full == qb(name)))
                    got = &e[k];
            static BClip c;
            if (got && clip_parse(got->data, got->size, &c)) {
                const int nf = clip_frames(&c);
                char key[80];
                snprintf(key, sizeof(key), "end_%s", name);
                const uint32_t kk = qb(key);
                snprintf(path, sizeof(path), "%smoves/%08x.bka", plat_data_dir(), kk);
                if (nf >= 30 && clip_cut_write(&c, 0, (float)nf, path)) {
                    fprintf(f, "%c %d %d %08x %d %s\n", ends_take[i].kind, ends_take[i].scene, r, kk, (int)(nf / 60.0f * 1000), name);
                    made++;
                }
                clip_free(&c);
            }
            free(pak);
        }
    const bool ok = fclose(f) == 0 && made > 0;
    remove(fin);                        // (Windows won't rename over a file)
    if (ok)
        rename(tmp, fin);
    else
        remove(tmp);
    plat_log("disc band: %d ways to win and to lose", made);
    return made;
}

// those of a member (role 0 drummer, 1 singer, 2 guitarist, 3 bassist)
int disc_ends(int role, DiscEnd * out, int max)
{
    if (!out)
        return 0;
    char path[800], line[200];
    snprintf(path, sizeof(path), "%smoves/ends.txt", plat_data_dir());
    Small * f = small_open(path);
    int n = 0;
    while (f && n < max && small_gets(line, sizeof(line), f)) {
        DiscEnd e = {0};
        char kind;
        int scene, r, ms;
        unsigned k;
        if (sscanf(line, "%c %d %d %x %d %47s", &kind, &scene, &r, &k, &ms, e.name) != 6 || r != role || ms < 400)
            continue;
        e.kind = kind, e.scene = scene, e.key = k, e.len_ms = ms;
        out[n++] = e;
    }
    if (f)
        small_close(f);
    return n;
}

// what the game asks at a song's start: this rocker's frames and layers from the song's own loop (disc/band3d/song)
bool disc_song_frames(const char * rocker, const char * song, int role, bool female, int nbones, int nframes,
                      const int32_t * lbone, int nl, float * mats, float * lay)
{
    const char * dir = disc_band_dir();
    // a singer's loop: 64 frames and bars of 32 more; a guitarist's or bassist's: steps x 3 + 16
    if (!dir || !song || !song[0] || (role == 1 ? nframes < 64 || (nframes - 64) % 32 : nframes < 64 || (nframes - 16) % 3))
        return false;
    char path[800], line[200];
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, rocker);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);      // the per-song rig comes down on demand
#endif
    size_t n = 0;
    const uint8_t * rig = disc_small(path, &n);
    int32_t h[3];
    static BSke s;
    float fz[4][3], soff[3] = {0, 0, 0};
    uint32_t keys[2];
    bool ok = rig && n == 16 + sizeof(BSke) + 48 + 8 + 12 && !memcmp(rig, "RIG1", 4);
    if (ok) {
        memcpy(h, rig + 4, 12);
        ok = h[0] == (int32_t)sizeof(BSke);
    }
    if (ok) {
        memcpy(&s, rig + 16, sizeof(BSke));
        memcpy(fz, rig + 16 + sizeof(BSke), 48);
        memcpy(keys, rig + 16 + sizeof(BSke) + 48, 8);
        memcpy(soff, rig + 16 + sizeof(BSke) + 48 + 8, 12);
        ok = s.n == nbones;
    }
    if (!ok)
        return false;
    live_build(&s, rocker, false);
    snprintf(path, sizeof(path), "%ssong/songs.txt", dir);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    if (!f)
        return false;
    uint32_t clip = 0;
    size_t sl = strlen(song);
    while (small_gets(line, sizeof(line), f)) {
        int r = 0, g = 0;
        unsigned k = 0;
        if (!strncmp(line, song, sl) && line[sl] == ' ' && sscanf(line + sl + 1, "%d %d %x", &r, &g, &k) == 3 && r == role &&
            g == h[2]) {
            clip = k;
            break;
        }
    }
    if (!clip && song[0] == '~' && role >= 1) {
        // a song World Tour hasn't: one of its songs' loops for this role (and a man's or a woman's), picked by the
        // song's name, so the same song always moves the same (the singer too: World Tour's songs' singing loops)
        uint32_t hsh = 2166136261u, n = 0, pickn;
        for (const char * k = song + 1; *k; k++)
            hsh = (hsh ^ (uint8_t)*k) * 16777619u;
        for (int pass = 0; pass < 2; pass++) {
            f->at = 0;
            uint32_t i = 0;
            pickn = n ? hsh % n : 0;
            while (small_gets(line, sizeof(line), f)) {
                char nm[100];
                int r = 0, g = 0;
                unsigned k = 0;
                if (sscanf(line, "%99s %d %d %x", nm, &r, &g, &k) != 4 || r != role || g != h[2] || left_handed_clip(k))
                    continue;
                if (pass == 1 && i == pickn) {
                    clip = k;
                    break;
                }
                i++;
            }
            n = i;
            if (!n)
                break;
        }
    }
    small_close(f);
    if (clip && left_handed_clip(clip))
        clip = 0;           // (an import or bake made before they were left out: the rocker's own loop instead)
    if (!clip)
        return false;
    (void)female;
    BClip c[3];
    memset(c, 0, sizeof(c));
    uint32_t want[3] = {clip, keys[0], keys[1]};
    int nc = role == 1 ? 1 : 3;
    for (int i = 0; i < nc && ok; i++) {
        snprintf(path, sizeof(path), "%ssong/clips/%08x.ska", dir, want[i]);
#ifdef __EMSCRIPTEN__
        plat_wait_asset(path);
#endif
        FILE * cf = fopen(path, "rb");
        ok = cf != NULL;
        if (ok) {
            fseek(cf, 0, SEEK_END);
            long cn = ftell(cf);
            fseek(cf, 0, SEEK_SET);
            uint8_t * b = malloc((size_t)cn);
            ok = b && fread(b, 1, (size_t)cn, cf) == (size_t)cn && clip_parse(b, (uint32_t)cn, &c[i]);
            free(b);
            fclose(cf);
        }
    }
    if (role == 1)
        ok = ok && singer_frames(&s, &c[0], mats, nframes);
    else
        ok = ok && guitar_frames(&s, &c[0], &c[1], &c[2], (const float (*)[3])fz, soff, h[1], lbone, nl, mats, lay, (nframes - 16) / 3);
    for (int i = 0; i < 3; i++)
        clip_free(&c[i]);
    return ok;
}

// ------------------------------------------------------------------- a member's own performance in a song
// World Tour's drummer in 11 songs plays a motion capture of the whole song (70 s parts, each started at its time by
// the song's performance script); in 62 songs the singer, the guitarist and the bassist have their moments (the
// script's band_playclip: a few seconds of a clip at a time). The game poses them from those at the song's time,
// frame by frame (baked as frames, a drummer's song alone was 40 MB)
enum { PERF_CUES = 96 };
#define KEEP_OVER 0.18                  // how long past its end a moment may stay for a cut (seconds)
struct DiscDrum {
    BSke s;
    int role, n;
    char who[48];                               // whose
    uint32_t key[PERF_CUES];                    // and which of World Tour's captures each is (0: a song's own)
    bool arm_cap;                               // (a woman at the kit: the song's own capture posed within her reach too)
    double at[PERF_CUES], len[PERF_CUES];       // each one's start and length, seconds (the drummer's: till the next)
    BClip c[PERF_CUES];
    float soff[3];                              // (a guitarist's strum offset, as their rig has it)
    float off[PERF_CUES][2];                    // where a moment's clip starts its pelvis, across the floor (x, z)
    float off_end[PERF_CUES][2];                // and where it ends it
    bool own;                                   // a World Tour song's own script (its moments placed for its stage)
    int pel;                                    // their pelvis bone (-1: none, the drummer), and where it is at rest
    float base[2];
    float rate[PERF_CUES];                      // played this much faster than its own song had it (1: as it was)
    float tail[PERF_CUES];                      // seconds added at its end: its last as much again, slowed to a stop
    float from[PERF_CUES];                      // seconds into the clip it's played from (a leap: from the crouch before it)
    float fade_in, fade_out;                    // how long it takes them in and out of it (0: by its length)
    float quick[PERF_CUES];                     // one that's to be there at once: how long in (0: the others' time)
    bool at_stand[PERF_CUES];                   // a singer's: brought to the stand of their performance (disc_perf_stand)
    bool together[PERF_CUES];                   // DiscPlan's
    uint8_t in[PERF_CUES], out[PERF_CUES];      // how each has begun (0 as it comes, 1 it's waiting for the picture to cut, 2 at a cut: there at once, 3 mixed in from in_at); 1: over, at a cut
    bool keep[PERF_CUES];                       // and it stays whole till the cut that ends it
    double in_at[PERF_CUES];
    bool stands;                                // and that's been done: one that isn't leaves the stand where it is
    bool cut;                                   // a drummer's, of those cut to 60 frames a second as the others' are (disc_end_open)
};

static bool clip_file(const char * dir, uint32_t key, BClip * c, bool cut)
{
    char path[800];
    snprintf(path, sizeof(path), "%ssong/clips/%08x.%s", dir, key, cut ? "bka" : "ska");
    FILE * cf = NULL;
    if (cut) {
        // (one of the ways to win or lose: in a folder of their own, disc_ends)
        char own[800];
        snprintf(own, sizeof(own), "%smoves/%08x.bka", plat_data_dir(), key);
        cf = fopen(own, "rb");
    }
    if (!cf) {
#ifdef __EMSCRIPTEN__
        plat_wait_asset(path);
#endif
        cf = fopen(path, "rb");
    }
    if (!cf)
        return false;
    fseek(cf, 0, SEEK_END);
    long cn = ftell(cf);
    fseek(cf, 0, SEEK_SET);
    uint8_t * b = cn > 0 ? malloc((size_t)cn) : NULL;
    bool ok = b && fread(b, 1, (size_t)cn, cf) == (size_t)cn &&
              (cut ? clip_cut_read(b, (uint32_t)cn, c) : clip_parse(b, (uint32_t)cn, c));
    free(b);
    fclose(cf);
    return ok;
}

static DiscDrum * perf_finish(DiscDrum * dd, const char * rocker, const char * song, const uint32_t * keys, int role);

#ifndef __vita__
// tests (GHV_SOLOLOG): a guitarist's hands in a moment - each target's distance over the arm's length, the wrist's bend
// from its rest (degrees), and the strum target's distance from its place on the body at rest (cm)
static void solo_log(BPose * p, const BSke * s, double t, float f, const char * tag)
{
    static const char * const side[2] = {"l", "r"};
    pose_world(p);
    fprintf(stderr, "solo %s t%.3f f%.1f", tag, t, f);
    int gb = BONE(s, "bone_guitar_body");
    for (int i = 0; i < 2; i++) {
        char n[48];
        snprintf(n, sizeof(n), "bone_bicep_%s", side[i]);
        int b0 = ske_bone(s, n);
        snprintf(n, sizeof(n), "bone_forearm_%s", side[i]);
        int b1 = ske_bone(s, n);
        snprintf(n, sizeof(n), "bone_palm_%s", side[i]);
        int b2 = ske_bone(s, n);
        snprintf(n, sizeof(n), "bone_ik_hand_guitar_%s", side[i]);
        int t2 = ske_bone(s, n);
        if (b0 < 0 || b1 < 0 || b2 < 0 || t2 < 0)
            continue;
        float len = 0, d = 0;
        for (int q = 1; q <= 2; q++) {
            const float * tt = s->t[q == 1 ? b1 : b2];
            len += sqrtf(tt[0] * tt[0] + tt[1] * tt[1] + tt[2] * tt[2]);
        }
        for (int k = 0; k < 3; k++)
            d += (p->wt[t2][k] - p->wt[b0][k]) * (p->wt[t2][k] - p->wt[b0][k]);
        float c[4], rel[4], dq[4];
        qconj(p->wq[b1], c);
        qmul(c, p->wq[b2], rel);
        qconj(s->q[b2], c);
        qmul(c, rel, dq);
        float bend = 2 * acosf(fminf(1, fabsf(dq[3]))) * 57.29578f;
        float rest = -1;
        if (gb >= 0 && s->parent[t2] == gb) {
            float dl[3] = {p->wt[t2][0] - p->wt[gb][0], p->wt[t2][1] - p->wt[gb][1], p->wt[t2][2] - p->wt[gb][2]}, lq[4], l[3];
            qconj(p->wq[gb], lq);
            qrot(lq, dl, l);
            rest = 100 * sqrtf((l[0] - s->t[t2][0]) * (l[0] - s->t[t2][0]) + (l[1] - s->t[t2][1]) * (l[1] - s->t[t2][1]) +
                               (l[2] - s->t[t2][2]) * (l[2] - s->t[t2][2]));
        }
        static BPose bp;
        pose_bind(&bp, s);
        pose_world(&bp);
        float bc[4], bo[4];
        qconj(bp.wq[t2], bc);
        qmul(bc, bp.wq[b2], bo);
        float bind_off = 2 * acosf(fminf(1, fabsf(bo[3]))) * 57.29578f;
        qconj(p->wq[t2], bc);
        qmul(bc, p->wq[b2], bo);
        float now_off = 2 * acosf(fminf(1, fabsf(bo[3]))) * 57.29578f;
        fprintf(stderr, " %s reach %.2f bend %.0f off %.0f bindoff %.0f nowoff %.0f par %d", side[i], sqrtf(d) / len, bend, rest, bind_off, now_off, s->parent[t2]);
    }
    fprintf(stderr, "\n");
}
#endif

DiscDrum * disc_perf_open(const char * rocker, const char * song, int role)
{
    const char * dir = disc_band_dir();
    if (!dir || !rocker || !song || !song[0] || song[0] == '~' || role < 0 || role > 3)
        return NULL;
    char path[800], line[200];
    snprintf(path, sizeof(path), "%ssong/%s", dir, role ? "band.txt" : "drums.txt");
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    if (!f)
        return NULL;
    DiscDrum * dd = calloc(1, sizeof(DiscDrum));
    uint32_t keys[PERF_CUES];
    size_t sl = strlen(song);
    while (dd && small_gets(line, sizeof(line), f) && dd->n < PERF_CUES) {
        int ms = 0, r = 0, lms = 0;
        unsigned k = 0;
        if (strncmp(line, song, sl) || line[sl] != ' ')
            continue;
        if (!role && sscanf(line + sl + 1, "%d %x", &ms, &k) == 2)
            dd->len[dd->n] = -1;
        else if (role && sscanf(line + sl + 1, "%d %d %d %x", &r, &ms, &lms, &k) == 4 && r == role)
            dd->len[dd->n] = lms / 1000.0;
        else
            continue;
        if (role) {
            // (the spin jump kept: its arms are the move's own as it turns the guitar round - band3d's carry_keep.
            // GHV_NOSPINS leaves it out, as for a while it was)
            char nm[48] = "";
            sscanf(line + sl + 1, "%*d %*d %*d %*x %47s", nm);
            bool spin = false;
#ifndef __vita__
            if (getenv("GHV_NOSPINS"))
                spin = strstr(nm, "spinjump") != NULL;
#endif
            if (spin)
                continue;
        }
        dd->at[dd->n] = ms / 1000.0;
        keys[dd->n++] = k;
    }
    small_close(f);
    if (!dd || !dd->n) {
        free(dd);
        return NULL;
    }
    return perf_finish(dd, rocker, song, keys, role);
}

static void perf_drop(DiscDrum * dd, int i)
{
    clip_free(&dd->c[i]);
    const int n = --dd->n - i;
    #define OUT(a) memmove(&dd->a[i], &dd->a[i + 1], sizeof(dd->a[0]) * (size_t)n)
    OUT(key), OUT(at), OUT(len), OUT(c), OUT(off), OUT(off_end), OUT(rate), OUT(tail), OUT(from), OUT(quick), OUT(at_stand), OUT(together), OUT(in), OUT(out), OUT(keep), OUT(in_at);
    #undef OUT
    memset(&dd->c[dd->n], 0, sizeof(dd->c[0]));
}

// the rest of a member's performance, its cues listed (keys): their rig, the clips, where each starts and ends them
static DiscDrum * perf_finish(DiscDrum * dd, const char * rocker, const char * song, const uint32_t * keys, int role)
{
    const char * dir = disc_band_dir();
    char path[800];
    dd->role = role;
    snprintf(dd->who, sizeof(dd->who), "%s", rocker);
    for (int i = 0; i < dd->n; i++) {
        dd->key[i] = keys[i];
        if (dd->rate[i] <= 0)
            dd->rate[i] = 1;
    }
    // their skeleton, as their rig has it (and a guitarist's strum offset)
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, rocker);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    bool ok = false;
    Small * rf = small_open(path);
    if (rf) {
        char mg[4];
        int32_t h[3];
        float fz[4][3];
        uint32_t ks[2];
        ok = small_read(mg, 4, 1, rf) == 1 && !memcmp(mg, "RIG1", 4) && small_read(h, 12, 1, rf) == 1 && h[0] == (int32_t)sizeof(BSke) &&
             small_read(&dd->s, sizeof(BSke), 1, rf) == 1;
        dd->arm_cap = role == 0 && ok && h[2] != 0 && !getenv("GHV_NOREACHK");
        // (the rig's skeleton is the drummer's own: the cap poses the song's capture within her arms' reach, as the
        // import does her own loops - the sticks left her hands on the far drums otherwise)
        if (ok && small_read(fz, 48, 1, rf) == 1 && small_read(ks, 8, 1, rf) == 1 && small_read(dd->soff, 12, 1, rf) != 1)
            memset(dd->soff, 0, sizeof(dd->soff));
        small_close(rf);
    }
    if (ok)
        live_build(&dd->s, rocker, role == 0);
    for (int i = 0; i < dd->n && ok; i++)
        ok = clip_file(dir, keys[i], &dd->c[i], role != 0 || dd->cut);
    // A moment of two or three together (GSB_...) is in the stage's space, each where World Tour's stage had them (the
    // bassist's pelvis 3 m off): taken from where it starts, so each starts it on their own mark and moves from there
    int pel = ok && role ? BONE(&dd->s, "bone_pelvis") : -1;
    dd->pel = pel;
    dd->own = song != NULL;
    if (pel >= 0) {
        static BPose p;
        pose_bind(&p, &dd->s);
        pose_world(&p);
        float bx = p.wt[pel][0], bz = p.wt[pel][2];
        dd->base[0] = bx, dd->base[1] = bz;
        for (int i = 0; i < dd->n; i++)
            for (int e2 = 0; e2 < 2; e2++) {
                pose_bind(&p, &dd->s);
                pose_clip(&p, &dd->c[i], e2 ? (float)clip_frames(&dd->c[i]) : 0, false);
                pose_world(&p);
                float * o = e2 ? dd->off_end[i] : dd->off[i];
                o[0] = p.wt[pel][0] - bx;
                o[1] = p.wt[pel][2] - bz;
            }
    }
    if (!ok) {
        disc_drum_close(dd);
        return NULL;
    }
    // A moment let go of, not dropped. World Tour played a part of each move (its startframe to endframe) and went
    // on into another; the import kept that part, so ours ended mid-swing and faded back to the loop - the move cut
    // off (the user: "mid-animation they just switch back to the main loop"). Its last half second now runs on to a
    // second, slowing to a stop (ease-out: the speed it had at first, none at the end) while it fades into the loop.
    // A song's own cues (World Tour's, followed by its next) stay as cut. GHV_CUECUT: as before
    if (!song && role) {
        bool cuecut = false;
#ifndef __vita__
        cuecut = getenv("GHV_CUECUT") != NULL;
#endif
        for (int i = 0; i < dd->n && !cuecut; i++)
            if (dd->len[i] > 1.5) {
                dd->tail[i] = 0.5f;
                dd->len[i] += dd->tail[i];
            }
    }
    // (and none of a World Tour song's own that stands them on what isn't there: game.c leaves them out of the ones it chooses)
    for (int i = dd->n - 1; i >= 0 && song && role; i--) {
        float feet;
        const float high = disc_perf_held_high(dd, i, NULL, &feet);
        if (dd->n > 1 && (high > PERF_HELD || feet > PERF_FEET))
            perf_drop(dd, i);
    }
#ifndef __vita__
    if (getenv("GHV_CUTLOG"))           // tests: each cue's length against its clip's (a cue shorter cuts it short)
        for (int i = 0; i < dd->n; i++)
            fprintf(stderr, "cue %s %d at %.2f len %.2f clip %.2f rate %.2f\n", rocker, i, dd->at[i], dd->len[i],
                    clip_frames(&dd->c[i]) / 60.0 / dd->rate[i], dd->rate[i]);
#endif
    if (song)
        plat_log("disc band: %s has %s's own %s (%d)", rocker, song, role ? "moments" : "performance", dd->n);
    else
        plat_log("disc band: %s has %d of World Tour's moments", rocker, dd->n);
    return dd;
}

DiscDrum * disc_perf_plan(const char * rocker, int role, const DiscPlan * plan, int n)
{
    if (!disc_band_dir() || !rocker || role < 1 || role > 3 || n <= 0)
        return NULL;
    DiscDrum * dd = calloc(1, sizeof(DiscDrum));
    uint32_t keys[PERF_CUES];
    for (int i = 0; dd && i < n && dd->n < PERF_CUES; i++) {
        if (plan[i].rate <= 0 || plan[i].len_ms <= 0)
            continue;
        dd->at[dd->n] = plan[i].at;
        dd->rate[dd->n] = plan[i].rate;
        dd->len[dd->n] = plan[i].len_ms / 1000.0 / plan[i].rate;
        dd->together[dd->n] = plan[i].together;
        keys[dd->n++] = plan[i].key;
    }
    if (!dd || !dd->n) {
        free(dd);
        return NULL;
    }
    return perf_finish(dd, rocker, NULL, keys, role);
}

// a drummer at one of the ways to win or lose, from `at` on
DiscDrum * disc_end_open(const char * rocker, uint32_t key, double at)
{
    if (!disc_band_dir() || !rocker || !rocker[0])
        return NULL;
    DiscDrum * dd = calloc(1, sizeof(DiscDrum));
    if (!dd)
        return NULL;
    dd->n = 1, dd->len[0] = -1, dd->at[0] = at, dd->cut = true;
    return perf_finish(dd, rocker, NULL, &key, 0);
}

// what was still to come of theirs from t on is let go of (the song's over); stop: and what's on is wound up in half a second (it's been lost)
void disc_perf_cut(DiscDrum * dd, double t, bool stop)
{
    if (!dd || dd->role < 1)
        return;
    while (dd->n > 0 && dd->len[dd->n - 1] >= 0 && dd->at[dd->n - 1] >= t) {
        dd->n--;
        clip_free(&dd->c[dd->n]);
        memset(&dd->c[dd->n], 0, sizeof(dd->c[0]));
    }
    const int i = dd->n - 1;
    if (stop && i >= 0 && dd->len[i] > 0 && dd->at[i] + dd->len[i] > t + 0.5)
        dd->len[i] = t + 0.5 - dd->at[i], dd->tail[i] = 0, dd->keep[i] = false;
}

void disc_perf_quick(DiscDrum * dd, float in)
{
    for (int i = 0; dd && i < dd->n; i++)
        dd->quick[i] = in;
}

// the last of them, from so many seconds into its clip
void disc_perf_from(DiscDrum * dd, float s)
{
    if (dd && dd->n)
        dd->from[dd->n - 1] = s;
}

// one more, after all of them (a song's ending). in: how long it takes them into it. False: this import hasn't its clip, or there's a later one
bool disc_perf_more(DiscDrum * dd, const DiscPlan * p, float in)
{
    const char * dir = disc_band_dir();
    if (!dir || !dd || !p || dd->role < 1 || dd->n >= PERF_CUES || p->rate <= 0 || p->len_ms <= 0 || (dd->n && dd->at[dd->n - 1] > p->at))
        return false;
    const int i = dd->n;
    if (!clip_file(dir, p->key, &dd->c[i], true))
        return false;
    dd->at[i] = p->at, dd->rate[i] = p->rate, dd->len[i] = p->len_ms / 1000.0 / p->rate;
    dd->key[i] = p->key;
    dd->together[i] = p->together, dd->at_stand[i] = false, dd->from[i] = dd->tail[i] = 0, dd->quick[i] = in;
    if (dd->pel >= 0) {
        static BPose q;
        for (int e = 0; e < 2; e++) {
            pose_bind(&q, &dd->s);
            pose_clip(&q, &dd->c[i], e ? (float)clip_frames(&dd->c[i]) : 0, false);
            pose_world(&q);
            float * o = e ? dd->off_end[i] : dd->off[i];
            o[0] = q.wt[dd->pel][0] - dd->base[0], o[1] = q.wt[dd->pel][2] - dd->base[1];
        }
    }
    dd->n++;
    return true;
}

// (the list gone through once for each role, not a dozen times a song: a line of eight numbers and names at a time)
static struct { DiscMoment * m; int n; } moment_list[4];

static void moments_drop(void)
{
    for (int r = 0; r < 4; r++)
        free(moment_list[r].m), moment_list[r].m = NULL, moment_list[r].n = 0;
}

static int moments_read(int role, DiscMoment * out, int max);

int disc_moments(int role, DiscMoment * out, int max)
{
    enum { MOST = 2000 };
    if (!disc_band_dir() || !out || max <= 0 || role < 0 || role > 3)
        return 0;
    if (!moment_list[role].m) {
        DiscMoment * m = malloc(MOST * sizeof(*m));
        if (!m)
            return moments_read(role, out, max);
        const int n = moments_read(role, m, MOST);
        if (!n) {
            free(m);
            return 0;
        }
        DiscMoment * fit = realloc(m, (size_t)n * sizeof(*m));
        moment_list[role].m = fit ? fit : m, moment_list[role].n = n;
    }
    const int n = moment_list[role].n < max ? moment_list[role].n : max;
    memcpy(out, moment_list[role].m, (size_t)n * sizeof(*out));
    return n;
}

static int moments_read(int role, DiscMoment * out, int max)
{
    const char * dir = disc_band_dir();
    if (!dir)
        return 0;
    char path[800], line[300];
    snprintf(path, sizeof(path), "%ssong/band.txt", dir);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    int n = 0;
    while (f && n < max && small_gets(line, sizeof(line), f)) {
        char song[80], name[40];
        int r, ms, lms, beat, phase;
        unsigned k;
        if (sscanf(line, "%79s %d %d %d %x %39s %d %d", song, &r, &ms, &lms, &k, name, &beat, &phase) != 8 || r != role)
            continue;
        bool dup = false;              // (the same cut of the same clip, played again in its song: once)
        for (int i = 0; i < n && !dup; i++)
            dup = out[i].key == k;
        if (dup || beat < 250 || beat > 1500)
            continue;
        out[n].key = k;
        snprintf(out[n].name, sizeof(out[n].name), "%s", name);
        out[n].len_ms = lms, out[n].beat_ms = beat, out[n].phase = phase;
        n++;
    }
    if (f)
        small_close(f);
    return n;
}

// how far off the floor a clip has them, a sample every two frames of it (the lower foot's lower end over where it's lowest)
static int feet_up(DiscDrum * dd, int i, float * up, int max)
{
    static const char * const nm[4] = {"bone_ankle_l", "bone_ankle_r", "bone_toe_l", "bone_toe_r"};
    int b[4], n = 0, nf = clip_frames(&dd->c[i]);
    for (int k = 0; k < 4; k++)
        b[k] = ske_bone(&dd->s, nm[k]);
    static BPose p;
    float lo[4] = {1e9f, 1e9f, 1e9f, 1e9f};
    for (int pass = 0; pass < 2; pass++)
        for (n = 0; n * 2 <= nf && n < max; n++) {
            pose_bind(&p, &dd->s);
            pose_clip(&p, &dd->c[i], (float)(n * 2), false);
            pose_world(&p);
            float least = 1e9f;
            for (int k = 0; k < 4; k++)
                if (b[k] >= 0) {
                    if (!pass)
                        lo[k] = fminf(lo[k], p.wt[b[k]][1]);
                    else
                        least = fminf(least, p.wt[b[k]][1] - lo[k]);
                }
            up[n] = least < 1e8f ? least : 0;
        }
    return n;
}

#define LEAP_TOP 0.6f                   // seconds into a leap (disc_leap_open) its highest is
// Star Power's leap, and a chorus's: World Tour's own jumps, cut from the songs' moments to the jump itself - the crouch, up, and
// landed. The first (which 0) is the three of them jumping together, all from one capture, so they go up as one; the others
// each one's own. (It was a bar of the groove squeezed into 0.86 s and lifted: their heads whipped from side to side, 70
// degrees a frame, their legs walking in the air.) Started by disc_leap_go. NULL: this import hasn't got that one
DiscDrum * disc_leap_open(const char * rocker, int role, int which)
{
    static const char * const nm[4][3] = {{NULL}, {"gsb_s_jump01", "gsb_s_clapjump01"}, {"gsb_g_jump01", "g_jump01", "gsb_g_clapjump01"}, {"gsb_b_jump01"}};
    if (role < 1 || role > 3 || which < 0 || which > 2 || !nm[role][which])
        return NULL;
    enum { MOVES = 400, SAMPLES = 700 };
    DiscMoment * all = malloc(sizeof(DiscMoment) * MOVES);
    int n = all ? disc_moments(role, all, MOVES) : 0;
    DiscDrum * dd = NULL;
    const float before = LEAP_TOP, after = 1.25f;   // (seconds of it either side of its highest)
    for (int i = 0; i < n && !dd; i++) {
        if (strcmp(all[i].name, nm[role][which]) || all[i].len_ms < 2500)
            continue;
        const DiscPlan p = {.at = 1e9, .key = all[i].key, .rate = 1, .len_ms = all[i].len_ms};
        static float up[SAMPLES];
        int top = 0;
        // (where its highest is, how high and how long it is, remembered: the ones that won't do aren't even read)
        struct { int32_t top; float up, len, from; } was;
        const uint64_t mk = made_key(made_word(made_word(0, "leap from"), rocker), &all[i].key, 4);
        const bool known = made_get(mk, &was, sizeof(was)) && was.top >= 0 && was.top < SAMPLES;
        // (from: how high they stand as it begins. The guitarist's clapping one is off a riser World Tour had there, 38 cm of it: here it was off nothing)
        #define LEAP_WONT (was.up < 0.35f || was.top / 30.0f < before + 0.05f || was.top / 30.0f + after > was.len || was.from > 0.3f)
        if (known && LEAP_WONT)
            continue;
        dd = disc_perf_plan(rocker, role, &p, 1);
        if (!dd)
            continue;
        if (known)
            top = was.top, up[top] = was.up;
        else {
            const int ns = feet_up(dd, 0, up, SAMPLES);
            for (int k = 1; k < ns; k++)
                if (up[k] > up[top])
                    top = k;
            was.top = top, was.up = ns ? up[top] : 0, up[top] = was.up, was.len = clip_frames(&dd->c[0]) / 60.0f;
            was.from = ns && top >= (int)(before * 30) ? up[top - (int)(before * 30)] : 0;
            made_put(mk, &was, sizeof(was));
        }
        const float at = top / 30.0f;
#ifndef __vita__
        if (getenv("GHV_LEAPLOG")) {
            const float len = clip_frames(&dd->c[0]) / 60.0f;
            const int ns = feet_up(dd, 0, up, SAMPLES), s0 = top - (int)(before * 30), s1 = top + (int)(after * 30);
            fprintf(stderr, "leap %s %s %08x: %.2f m at %.2f of %.2f s, from %.2f to %.2f:", rocker, nm[role][which], (unsigned)all[i].key, up[top], at, len, s0 >= 0 ? up[s0] : -1,
                    s1 < ns ? up[s1] : -1);
            for (int k = s0 < 0 ? 0 : s0; k < ns && k <= s1; k += 3)
                fprintf(stderr, " %.2f", up[k]);
            fprintf(stderr, "\n");
        }
#endif
        if (LEAP_WONT) {
            disc_drum_close(dd);        // (another song's cut of it has more round the jump)
            dd = NULL;
            continue;
        }
        dd->from[0] = at - before;
        dd->len[0] = before + after;
        dd->tail[0] = 0;
        dd->fade_in = 0.22f, dd->fade_out = 0.5f;
        // (their mark: where they are as it starts, and as it ends)
        for (int e = 0; e < 2 && dd->pel >= 0; e++) {
            static BPose q;
            pose_bind(&q, &dd->s);
            pose_clip(&q, &dd->c[0], (at + (e ? after : -before)) * 60, false);
            pose_world(&q);
            float * o = e ? dd->off_end[0] : dd->off[0];
            o[0] = q.wt[dd->pel][0] - dd->base[0];
            o[1] = q.wt[dd->pel][2] - dd->base[1];
        }
    }
    free(all);
    return dd;
}

void disc_leap_go(DiscDrum * dd, double t)
{
    if (dd)
        dd->at[0] = t, dd->in[0] = dd->out[0] = 0, dd->keep[0] = false;
}

bool disc_leap_up(const DiscDrum * dd, double t)
{
    return dd && dd->n && dd->len[0] >= 0 && t > dd->at[0] - 0.75 && t < dd->at[0] + LEAP_TOP + 0.2;
}

// when a member's moment is on (a World Tour song's own script has its places in it). False: there's no such one
bool disc_perf_when(const DiscDrum * dd, int i, double * at, double * len)
{
    if (!dd || i < 0 || i >= dd->n || dd->len[i] < 0)
        return false;
    *at = dd->at[i], *len = dd->len[i];
    return true;
}

DiscDrum * disc_drum_open(const char * rocker, const char * song)
{
    return disc_perf_open(rocker, song, 0);
}

// How a drummer ends a song: World Tour filmed its drummer through whole songs, and some go on for seconds after the last hit. That much of one of them,
// its last hit when this song's is (last). NULL: this import hasn't got it
DiscDrum * disc_drum_wait(const char * rocker)
{
    return disc_drum_ending(rocker, DRUM_ENDINGS, 0);
}

DiscDrum * disc_drum_ending(const char * rocker, int which, double last)
{
    static const struct { const char * song; float hit; } of[DRUM_ENDINGS + 1] = {{"overkill", 286.738f}, {"floaton", 197.287f}, {"onearmedscissor", 226.093f},
                                                                                 {"satchboogie", 189.886f}, {"souldoubt", 166.215f}, {"freakonaleash", 249.270f},
                                                                                 {"thekill", 214.424f}};       // (his part's over 27 s before the song: how he waits)
    const char * dir = disc_band_dir();
    if (!dir || !rocker || which < 0 || which > DRUM_ENDINGS)
        return NULL;
    char path[800], line[200], nm[80];
    snprintf(path, sizeof(path), "%ssong/drums.txt", dir);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    int ms = -1, t;
    uint32_t keys[PERF_CUES] = {0};
    unsigned k;
    while (f && small_gets(line, sizeof(line), f))
        if (sscanf(line, "%79s %d %x", nm, &t, &k) == 3 && !strcmp(nm, of[which].song) && t > ms)
            ms = t, keys[0] = k;                // (its last piece)
    if (f)
        small_close(f);
    if (ms < 0 || of[which].hit < ms / 1000.0f)
        return NULL;
    DiscDrum * dd = calloc(1, sizeof(DiscDrum));
    if (!dd)
        return NULL;
    dd->n = 1, dd->len[0] = -1;
    dd->at[0] = last - (of[which].hit - ms / 1000.0);
    dd = perf_finish(dd, rocker, of[which].song, keys, 0);
    if (dd) {
        // (only what's shown of it: from a second before the hit on)
        const float from = (float)((of[which].hit - ms / 1000.0 - 1) * 60);
        for (int i = 0; i < BBONES; i++)
            for (int e = 0; e < 2; e++) {
                BKey ** kp = e ? &dd->c[0].tk[i] : &dd->c[0].rk[i];
                int * n = e ? &dd->c[0].nt[i] : &dd->c[0].nr[i], drop = 0;
                while (drop + 1 < *n && (*kp)[drop + 1].f <= from)
                    drop++;
                if (drop) {
                    memmove(*kp, *kp + drop, sizeof(BKey) * (size_t)(*n - drop));
                    *n -= drop;
                    BKey * less = realloc(*kp, sizeof(BKey) * (size_t)*n);
                    *kp = less ? less : *kp;
                }
            }
    }
    return dd;
}

// when the last of their moments, or a drummer's performance, is over
double disc_perf_end(const DiscDrum * dd)
{
    double t = -1e9;
    for (int i = 0; dd && i < dd->n; i++)
        t = fmax(t, dd->at[i] + (dd->len[i] >= 0 ? dd->len[i] : clip_frames(&dd->c[i]) / 60.0 / dd->rate[i]));
    return t;
}

int disc_drum_bones(const DiscDrum * dd)
{
    return dd ? dd->s.n : 0;
}

// how much of a cue shows at t (0: it isn't going), and where in its clip it is (frames)
// The picture's just cut (now: 1), or they're out of it (2): a moment that's due is there at once and one that's nearly over is over, nobody saw how. One that's due with a cut about to come (next:
// in so many seconds) waits for it, and one that's nearly over holds till it does. True: something began or ended so
#ifndef __vita__
#define MOMENT_SAID(what_) do { const char * w_ = what_; if (w_ && getenv("GHV_SINGLOG")) fprintf(stderr, "moment r%d t%.3f %d of %.1f s %s (began %.3f, now %d, next %.2f)\n", dd->role, t, i, dd->len[i], w_, dd->at[i], now, next); } while (0)
#else
#define MOMENT_SAID(what_) do { } while (0)
#endif
static bool perf_cuts(DiscDrum * dd, double t, int now, double next)
{
    bool any = false;
    for (int i = 0; i < dd->n; i++) {
        if (dd->len[i] < 0)
            continue;
        if (t < dd->at[i]) {
            dd->in[i] = dd->out[i] = 0, dd->keep[i] = false;
            continue;
        }
        const double into = t - dd->at[i], left = dd->len[i] - into + (dd->keep[i] ? KEEP_OVER : 0);
        if (left <= 0 || dd->out[i])
            continue;
        if (dd->quick[i] > 0) {
            dd->in[i] = dd->in[i] ? dd->in[i] : 3;          // (one that answers something: a leap, a last chord. Not waited with)
            dd->in_at[i] = dd->at[i];
        } else if (dd->in[i] < 2) {
            if (now && into < fmin(1.4, dd->len[i] / 3))
                dd->in[i] = 2, any = true;
            else if (into + next < fmin(0.8, dd->len[i] / 4))
                dd->in[i] = 1;
            else
                dd->in[i] = 3, dd->in_at[i] = into < 0.1 ? dd->at[i] : t;
            MOMENT_SAID(dd->in[i] == 2 ? "in at once" : dd->in[i] == 3 ? "in, seen" : NULL);
        }
        if (dd->in[i] >= 2) {
            const double soon = fmin(1.25, dd->len[i] / 3);
            if (now && left < (now == 1 ? soon : 0.12)) {
                dd->out[i] = 1, any = true;
                MOMENT_SAID("out at once");
            } else if (!now && !dd->keep[i] && left < 0.02)
                MOMENT_SAID("out, seen");
            // (one whose end's a hair before the cut stays for it, on its last frame)
            dd->keep[i] = !now && dd->len[i] - into < 2 && next < dd->len[i] - into + KEEP_OVER - 0.02;
        }
    }
    return any;
}

// whether one's to begin or be over at a cut now
bool disc_perf_turn(const DiscDrum * dd, double t)
{
    for (int i = 0; dd && i < dd->n; i++) {
        const double into = t - dd->at[i], left = dd->len[i] - into;
        if (dd->len[i] >= 0 && into >= 0 && left > -KEEP_OVER && !dd->out[i] && dd->quick[i] <= 0 && (dd->in[i] < 2 || left < fmin(1.25, dd->len[i] / 3)))
            return true;
    }
    return false;
}

static float perf_weight(const DiscDrum * dd, int i, double t, float * frame)
{
    double into = t - dd->at[i];
    if (dd->tail[i] > 0 && dd->len[i] >= 0) {
        // its tail: the clip's last D seconds over 2D, slowing to a stop (h(u) = 2u - u^2: full speed in, none out)
        double D = dd->tail[i], from = dd->len[i] - 2 * D;
        if (into > from) {
            double u = (into - from) / (2 * D);
            u = u > 1 ? 1 : u;
            into = from + D * (2 * u - u * u);
        }
    }
    float f = (float)((into + dd->from[i]) * 60 * dd->rate[i]), w = 1;
    *frame = f;
    into = t - dd->at[i];       // (the fade by the time that passes)
    int nf = clip_frames(&dd->c[i]);
    if (dd->len[i] < 0) {
        if (f > nf + 30)
            return 0;                   // (past its end: the song's over)
    } else {
        // a moment: in and out of it over a half second (the member's own moves either side). A quarter second was
        // still a cut the eye caught, especially the singer coming back to her loop (the user: "they don't
        // transition between animations, they just are doing their loop then suddenly do a cool animation and go
        // back"). Never more than a third of the moment each side, so a short one still plays.
        double left = dd->len[i] - into;
        if (left <= (dd->keep[i] ? -KEEP_OVER : 0) || dd->out[i] || dd->in[i] == 1)
            return 0;
        float fade = (float)fmin(0.75, dd->len[i] / 3.0);     // (0.5 s still showed as a lurch: measured)
        fade = fade < 0.12f ? 0.12f : fade;
        // (going out over its slowed tail: the whole second of it)
        float fade_out = dd->tail[i] > 0 ? (float)(2 * dd->tail[i]) : fade;
        if (dd->fade_in > 0)
            fade = dd->fade_in, fade_out = dd->fade_out;
        if (dd->quick[i] > 0)
            fade = dd->quick[i];
        w = (float)fmin(1.0, fmin(dd->in[i] == 2 ? 1 : (dd->in[i] == 3 ? t - dd->in_at[i] : into) / fade, dd->keep[i] ? 1 : left / fade_out));
        w = w < 0 ? 0 : w;
        w = w * w * (3 - 2 * w);              // eased, not a straight ramp
        if (w <= 0.001f)
            return 0;
    }
#ifndef __vita__
    if (getenv("GHV_PERFFLOG"))         // tests: which cue, where in its clip, and its travel
        fprintf(stderr, "perf role%d t%.3f cue%d f%.1f nf%d len%.2f\n", dd->role, t, i, f, nf, dd->len[i]);
#endif
    return w;
}

// a pose carried over the floor so it stands on its mark: from (ox, oz), and whatever's more than a step from there eased off (roam).
// World Tour's captures walk its own players across its own stage (a solo to the front edge, a bassist over to the drummer, two of
// them back to back on the other's side), metres from where this band stands - into the kit, into the singer, off the front. What it
// travels is let through as it is up to about 0.6 m (a step, a lunge, a stomp), eased off to at most 1.1 m: they still move, but round
// their own spot (the user: "smarter positioning")
static void pose_mark(BPose * p, int pel, const float base[2], float ox, float oz, bool roam)
{
    if (pel >= 0 && pel < p->s->n && roam) {
        static int roam_off = -1;
        if (roam_off < 0)
            roam_off = getenv("GHV_NOMOMENTROAM") != NULL;
        const float MOMENT_ROAM = 1.1f;
        bone_up(p, pel);
        float ex = p->wt[pel][0] - base[0] - ox, ez = p->wt[pel][2] - base[1] - oz;
        float el = sqrtf(ex * ex + ez * ez);
        if (!roam_off && el > 0.6f) {
            float keep = 0.6f + (MOMENT_ROAM - 0.6f) * tanhf((el - 0.6f) / (MOMENT_ROAM - 0.6f));
            float k = 1 - keep / el;
            ox += ex * k;
            oz += ez * k;
        }
    }
    // (the root's: everything stands on it)
    p->lt[0][0] -= ox;
    p->lt[0][2] -= oz;
}

// what a rocker's build is, from the frames of their model as it's read in: their rig says how each bone was bound, so each frame's matrix gives its place, its turn and its size. A joint that stands
// still to the bone it's on in all three frames looked at stands where the build has it
void disc_build_note(const char * who, const float * mats, int nb, int nf)
{
    const char * dir = disc_band_dir();
    if (!dir || !who || !mats || nb < BBONES || nf < 1)
        return;
    for (size_t i = 0; i < sizeof(build_seen) / sizeof(build_seen[0]); i++)
        if (build_seen[i].on && !strcmp(build_seen[i].who, who))
            return;
    char path[800];
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, who);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    if (!f)
        return;
    static BSke s;
    char mg[4];
    int32_t h[3];
    const bool ok = small_read(mg, 4, 1, f) == 1 && !memcmp(mg, "RIG1", 4) && small_read(h, 12, 1, f) == 1 && h[0] == (int32_t)sizeof(BSke) && small_read(&s, sizeof(BSke), 1, f) == 1 && s.n > 1 && s.n <= BBONES;
    small_close(f);
    if (!ok)
        return;
    static const float sg[3] = {-1, 1, -1};
    float (*const at)[BBONES][12] = malloc(3 * sizeof(*at));     // (each frame's bones: the turn's three columns, then where)
    if (!at)
        return;
    int slot = build_next;
    build_next = (build_next + 1) % (int)(sizeof(build_seen) / sizeof(build_seen[0]));
    build_seen[slot].on = false;
    float (*all)[3] = build_seen[slot].all, (*dt)[3] = build_seen[slot].dt;
    bool good = true, any = false;
    for (int k = 0; k < 3; k++)
        for (int b = 0; b < s.n; b++) {
            const float * M = mats + (size_t)(k * (nf - 1) / 2) * nb * 12 + b * 12, * IB = s.ib[b];
            float * o = at[k][b];
            for (int c = 0; c < 3; c++) {
                float l = 0;
                for (int r = 0; r < 3; r++) {
                    o[r * 4 + c] = sg[r] * (M[r * 4] * sg[0] * IB[c * 4] + M[r * 4 + 1] * sg[1] * IB[c * 4 + 1] + M[r * 4 + 2] * sg[2] * IB[c * 4 + 2]);
                    l += o[r * 4 + c] * o[r * 4 + c];
                }
                l = sqrtf(l);
                good = good && l > 0.05f && l < 5;
                if (!k)
                    all[b][c] = l;
            }
            for (int r = 0; r < 3; r++) {
                o[r * 4 + 3] = sg[r] * M[r * 4 + 3];
                for (int c = 0; c < 3; c++)
                    o[r * 4 + 3] -= o[r * 4 + c] * IB[c * 4 + 3];
            }
            for (int c = 0; c < 3 && good; c++)
                for (int r = 0; r < 3; r++)
                    o[r * 4 + c] /= sqrtf(o[c] * o[c] + o[4 + c] * o[4 + c] + o[8 + c] * o[8 + c]) + 1e-12f * (r + 1);
        }
    float u = (all[0][0] + all[0][1] + all[0][2]) / 3;
    u = fabsf(u - 1) < 0.003f ? 1 : u;
    good = good && u > 0.6f && u < 1.5f;
    for (int b = 0; b < BBONES && good; b++) {
        dt[b][0] = dt[b][1] = dt[b][2] = 0;
        for (int c = 0; c < 3; c++) {
            all[b][c] = b >= s.n || fabsf(all[b][c] - u) < 0.003f ? u : fabsf(all[b][c] - 1) < 0.003f ? 1 : fmaxf(0.3f, fminf(2.6f, all[b][c]));
            any = any || all[b][c] != 1;
        }
        const int pa = b < s.n ? s.parent[b] : -1;
        if (pa < 0 || pa >= b)
            continue;
        float v[3][3], off = 0, far_ = 0;
        for (int k = 0; k < 3; k++)
            for (int c = 0; c < 3; c++) {
                v[k][c] = 0;
                for (int r = 0; r < 3; r++)
                    v[k][c] += at[k][pa][r * 4 + c] * (at[k][b][r * 4 + 3] - at[k][pa][r * 4 + 3]);
                off = fmaxf(off, fabsf(v[k][c] - v[0][c]));
            }
        for (int c = 0; c < 3; c++)
            dt[b][c] = v[0][c] / u - s.t[b][c], far_ = fmaxf(far_, fabsf(dt[b][c]));
        if (off > 0.001f || far_ < 0.0012f || far_ > 0.15f)
            dt[b][0] = dt[b][1] = dt[b][2] = 0;
        any = any || dt[b][0] != 0 || dt[b][1] != 0 || dt[b][2] != 0;
    }
    free(at);
    build_seen[slot].u = u;
    snprintf(build_seen[slot].who, sizeof(build_seen[slot].who), "%s", who);
    build_seen[slot].on = good && any;
#ifndef __vita__
    if (getenv("GHV_BUILDLOG"))
        for (int b = 0; b < s.n && b < 63; b++)
            if (all[b][0] != 1 || all[b][1] != 1 || all[b][2] != 1 || dt[b][0] != 0 || dt[b][1] != 0 || dt[b][2] != 0)
                fprintf(stderr, "build %s %d size %.3f %.3f %.3f moved %.4f %.4f %.4f\n", who, b, all[b][0], all[b][1], all[b][2], dt[b][0], dt[b][1], dt[b][2]);
#endif
}

static void perf_local(DiscDrum * dd, int i, float f, BPose * p)
{
    int nf = clip_frames(&dd->c[i]);
    pose_bind(p, &dd->s);
    pose_clip(p, &dd->c[i], f < nf ? f : (float)nf, false);
    // (a moment from its start's place, and to its end's: what it travelled spread over it, so it ends where it began - a walk away and
    // a slide back to the mark in the quarter second out was a jump: the user, "no teleporting")
    float f0 = dd->from[i] * 60 * dd->rate[i], f1 = dd->from[i] > 0 ? f0 + (float)dd->len[i] * 60 * dd->rate[i] : nf;
    float pg = f1 > f0 ? fminf(1, fmaxf(0, (f - f0) / (f1 - f0))) : 0;
    // (a World Tour song's own: placed for its stage already, no roam to ease off)
    pose_mark(p, dd->pel, dd->base, dd->off[i][0] + (dd->off_end[i][0] - dd->off[i][0]) * pg, dd->off[i][1] + (dd->off_end[i][1] - dd->off[i][1]) * pg,
              !dd->own);
}

// Two poses mixed into the first, w of the way to the second: each bone turned from where its parent has it, so no head or arm is
// pressed flat between them. The guitar as it hangs on the body (its bone's the stage's, and the body turning would have left it)
// The way round each bone goes from the one pose to the other, kept while a mix lasts: both move, and where they come to stand half a turn apart the shorter way
// round became the other one from a frame to the next - an elbow flung round its arm in five frames, twenty centimetres each (Ozzy's, several times a song)
typedef struct {
    double t;
    int key;
    int8_t way[BBONES + 1];
} MixWay;
static MixWay mix_way[4][13];           // (a member's: 0..3 disc_show_pose's own, 4..6 a performance round again, 7..9 the one it's leaving, 10..12 from the one to the other)

static void pose_mix(BPose * a, BPose * b, float w, MixWay * m, double t, int key)
{
    const BSke * s = a->s;
    if (m) {
        if (m->key != key || t < m->t || t - m->t > 0.12)
            memset(m->way, 0, sizeof(m->way));
        m->t = t, m->key = key;
    }
    const int gb = BONE(s, "bone_guitar_body"), hang = BONE(s, "bone_stomach_upper");
    const bool g = gb >= 0 && hang >= 0 && s->parent[gb] == 0;
    float rq[2][4], rt[2][3];
    for (int k = 0; k < 2 && g; k++) {
        BPose * p = k ? b : a;
        float c[4], d[3];
        bone_up(p, hang), bone_up(p, gb);
        qconj(p->wq[hang], c);
        qmul(c, p->wq[gb], rq[k]);
        for (int i = 0; i < 3; i++)
            d[i] = p->wt[gb][i] - p->wt[hang][i];
        qrot(c, d, rt[k]);
    }
#define TURN_TO(P, Q, B) do { float d_ = 0; for (int c_ = 0; c_ < 4; c_++) d_ += (P)[c_] * (Q)[c_]; int8_t y_ = d_ < 0 ? -1 : 1; \
        if (m && m->way[B] && d_ * m->way[B] > -0.55f) y_ = m->way[B]; \
        if (m) m->way[B] = y_; \
        const float s_ = y_ * w; \
        for (int c_ = 0; c_ < 4; c_++) (P)[c_] = (P)[c_] * (1 - w) + (Q)[c_] * s_; qnorm(P); } while (0)
    for (int i = 0; i < s->n; i++) {
        TURN_TO(a->lq[i], b->lq[i], i);
        for (int c = 0; c < 3; c++)
            a->lt[i][c] += (b->lt[i][c] - a->lt[i][c]) * w;
    }
    if (g) {
        TURN_TO(rq[0], rq[1], BBONES);
        float r[3], at[3], q[4];
        for (int c = 0; c < 3; c++)
            rt[0][c] += (rt[1][c] - rt[0][c]) * w;
        bone_up(a, hang);
        qrot(a->wq[hang], rt[0], r);
        for (int c = 0; c < 3; c++)
            at[c] = a->wt[hang][c] + r[c];
        qmul(a->wq[hang], rq[0], q);
        set_world_pos(a, gb, at);
        set_world_rot(a, gb, q);
    }
#undef TURN_TO
}

// a pose once it's whole: the hair as it hangs, the hands on what they hold; its bones as the model has them (turned to face -z)
static void pose_done(BPose * p, const BSke * s, int role, const float soff[3], double t, float f, float * mats)
{
    static float out[BBONES][12];
    if (role == 0) {
        // (the hair as the capture has it, as his own frames from World Tour's other drum clips: the same performer's)
        // the palms carried round as their IK targets are, as World Tour's own BandAnimator.Solve does it: the sticks
        // are skinned to the palms, and left unturned they pointed out through the wrist
        static int nogrip = -1;         // (tests: the old hands, for the stick's place in them)
        if (nogrip < 0)
            nogrip = getenv("GHV_NOGRIP") != NULL;
        drum_grip = !nogrip;
        reach(p, s, "bone_ik_hand_slave_");
        drum_grip = false;
    }
    else if (role == 1) {
        keep_hair(p, s);
        mic_in_hand(p, s);
    } else {
        keep_hair(p, s);
#ifndef __vita__
        if (getenv("GHV_SOLOLOG"))
            solo_log(p, s, t, f, "pre");
#endif
        fit_guitar(p, s);
        reach(p, s, "bone_ik_hand_guitar_");
        reach_strum(p, s, soff);
#ifndef __vita__
        if (getenv("GHV_SOLOLOG"))
            solo_log(p, s, t, f, "post");
#endif
    }
    (void)t, (void)f;
    pose_skin(p, out);
    // turned to face -z, as the model's frames are (R M R, R = diag(-1, 1, -1))
    static const float sg[3] = {-1, 1, -1};
    for (int bn = 0; bn < s->n; bn++)
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++)
                mats[bn * 12 + r * 4 + c] = sg[r] * out[bn][r * 4 + c] * sg[c];
            mats[bn * 12 + r * 4 + 3] = sg[r] * out[bn][r * 4 + 3];
        }
}

// a cue going at t (started, not yet over)
static bool perf_on(const DiscDrum * dd, int i, double t)
{
    return t >= dd->at[i] && (dd->len[i] < 0 || t < dd->at[i] + dd->len[i] + (dd->keep[i] ? KEEP_OVER : 0));
}

// how high a moment's capture holds its pelvis: the highest it stays for 0.7 s on end (metres, the capture's own
// floor) - one made up on a riser, a wedge, World Tour's drum riser that this stage hasn't got, stood the member in
// the air (the user: "the guy started floating"); and the lowest it's ever at, standing
// feet: how high both feet are kept as long: a monitor stepped up on, World Tour's drum riser jumped down from, 30 cm of air here (their hips told only for the taller ones)
float disc_perf_held_high(DiscDrum * dd, int i, float * low, float * feet)
{
    if (low)
        *low = 0;
    if (feet)
        *feet = 0;
    if (!dd || i < 0 || i >= dd->n || dd->len[i] < 0 || dd->pel < 0)
        return 0;
    int nf = clip_frames(&dd->c[i]);
    if (nf <= 0)
        return 0;
    // (remembered: thirty moments a member, hundreds of poses each, at every song's start)
    float was[3];
    const uint64_t mk = dd->key[i] ? made_key(made_word(made_word(0, "held, and both feet"), dd->who), &dd->key[i], 4) : 0;
    if (mk && made_get(mk, was, sizeof(was))) {
        if (low)
            *low = was[1];
        if (feet)
            *feet = was[2];
        return was[0];
    }
    static BPose p;
    enum { STEP = 3, HOLD = 42 / STEP };            // (capture frames at 60 a second: 0.7 s)
    static const char * const nm[4] = {"bone_ankle_l", "bone_ankle_r", "bone_toe_l", "bone_toe_r"};
    int foot[4];
    float ys[2048], up[2048], rest[4] = {0, 0, 0, 0};
    pose_bind(&p, &dd->s);
    pose_world(&p);
    for (int k = 0; k < 4; k++) {
        foot[k] = ske_bone(&dd->s, nm[k]);
        rest[k] = foot[k] >= 0 ? p.wt[foot[k]][1] : 0;
    }
    const float stood = p.wt[dd->pel][1];
    int n = 0;
    for (int f = 0; f < nf && n < 2048; f += STEP) {
        pose_bind(&p, &dd->s);
        pose_clip(&p, &dd->c[i], (float)f, false);
        pose_world(&p);
        if (dd->pel >= p.s->n)
            return 0;
        up[n] = 1e9f;
        for (int k = 0; k < 4; k++)
            up[n] = foot[k] >= 0 ? fminf(up[n], p.wt[foot[k]][1] - rest[k]) : up[n];
        if (up[n] < 1e8f && p.wt[dd->pel][1] - up[n] < 0.78f * stood)
            up[n] = 0;                              // (on their knees, on their back: their feet up behind them)
        ys[n++] = p.wt[dd->pel][1];
    }
    float best = -1e9f, lo = 1e9f, high = 0;
    for (int k = 0; k < n; k++) {
        lo = fminf(lo, ys[k]);
        if (k + HOLD > n)
            continue;
        float m = 1e9f, h = 1e9f;       // (the lowest over the next 0.7 s: held that high all through it)
        for (int j = k; j < k + HOLD; j++)
            m = fminf(m, ys[j]), h = fminf(h, up[j]);
        best = fmaxf(best, m);
        high = h < 1e8f ? fmaxf(high, h) : high;
    }
    if (low)
        *low = lo;
    if (feet)
        *feet = high;
    was[0] = best > -1e8f ? best : lo, was[1] = lo, was[2] = high;
    if (mk)
        made_put(mk, was, sizeof(was));
    return was[0];
}

int disc_perf_count(const DiscDrum * dd)
{
    return dd ? dd->n : 0;
}

bool disc_perf_busy(const DiscDrum * dd, double t0, double t1)
{
    for (int i = 0; dd && i < dd->n; i++)
        if (dd->len[i] >= 0 && dd->at[i] < t1 && dd->at[i] + dd->len[i] > t0)
            return true;
    return false;
}

// ------------------------------------------------------------------- the whole song on stage
// What World Tour's guitarists and bassists do all song long: one capture of about 55 seconds, from end to end and round again. (Ours was
// 2.4 seconds of it, played at whatever speed made that a bar, over and over: hurried, off the beat, and it didn't join up.) They were
// made to a click (disc_shows.inc), so they're played on the song's beat, the head going down where the beat falls
typedef struct {
    uint32_t key;
    uint8_t bpm, heat, who;
    float low, swing;
    int8_t turn, away;
} ShowInfo;
static const ShowInfo show_info[] = {
#include "disc_shows.inc"
};

// One of World Tour's captures by itself, as joints, for whoever has other bones than the band's (the crowd): where each is (metres, the capture's own stage) and how it's turned from how it
// stands with the arms out. By the name its songs have it by, or a performance's key
struct DiscMove {
    BSke s;
    BClip c;
    int bone[MJ_COUNT];
    float rest[MJ_COUNT][4];
    float beat, first;                  // the beat it was made to, seconds (0: nobody says), and how long into it one falls
};

DiscMove * disc_move_open(const char * rocker, const char * name, uint32_t key)
{
    static const char * const bn[MJ_COUNT] = {"bone_pelvis", "bone_stomach_upper", "bone_chest", "bone_head", "bone_bicep_l", "bone_bicep_r", "bone_forearm_l", "bone_forearm_r", "bone_palm_l",
                                              "bone_palm_r", "bone_thigh_l", "bone_thigh_r", "bone_knee_l", "bone_knee_r", "bone_ankle_l", "bone_ankle_r", "bone_toe_l", "bone_toe_r"};
    const char * dir = disc_band_dir();
    if (!dir || !rocker)
        return NULL;
    float beat = 0, first = 0;
    if (name) {
        enum { MOVES = 500 };
        DiscMoment * all = malloc(sizeof(DiscMoment) * MOVES);
        int best = -1;
        key = 0;
        for (int r = 1; r < 4 && all && best < 0; r++) {
            const int n = disc_moments(r, all, MOVES);
            for (int i = 0; i < n; i++)
                if (!strcmp(all[i].name, name) && (best < 0 || all[i].len_ms > all[best].len_ms))
                    best = i;           // (the longest cut of it there is)
            if (best >= 0)
                key = all[best].key, beat = all[best].beat_ms / 1000.0f, first = beat * (1 - all[best].phase / 1000.0f);
        }
        free(all);
        if (!key)
            return NULL;
    }
    DiscMove * m = calloc(1, sizeof(*m));
    char path[800];
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, rocker);
    Small * rf = m ? small_open(path) : NULL;
    char mg[4];
    int32_t h[3];
    bool ok = rf && small_read(mg, 4, 1, rf) == 1 && !memcmp(mg, "RIG1", 4) && small_read(h, 12, 1, rf) == 1 && h[0] == (int32_t)sizeof(BSke) && small_read(&m->s, sizeof(BSke), 1, rf) == 1;
    if (rf)
        small_close(rf);
    if (ok)
        live_build(&m->s, NULL, false);
    ok = ok && clip_file(dir, key, &m->c, name != NULL);      // (a performance is a whole file)
    for (size_t i = 0; i < sizeof(show_info) / sizeof(show_info[0]) && !name; i++)
        if (show_info[i].key == key)
            beat = 60.0f / show_info[i].bpm;
    if (ok) {
        static BPose p;
        pose_bind(&p, &m->s);
        pose_world(&p);
        for (int k = 0; k < MJ_COUNT; k++) {
            m->bone[k] = ske_bone(&m->s, bn[k]);
            ok = ok && m->bone[k] >= 0;
            if (m->bone[k] >= 0)
                qconj(p.wq[m->bone[k]], m->rest[k]);
        }
        m->beat = beat, m->first = first;
    }
    if (!ok) {
        disc_move_close(m);
        return NULL;
    }
    return m;
}

void disc_move_close(DiscMove * m)
{
    if (m)
        clip_free(&m->c), live_forget(&m->s);
    free(m);
}

float disc_move_long(const DiscMove * m, float * beat, float * first)
{
    if (beat)
        *beat = m ? m->beat : 0;
    if (first)
        *first = m ? m->first : 0;
    return m ? clip_frames(&m->c) / 60.0f : 0;
}

void disc_move_at(DiscMove * m, float secs, DiscJoints * o)
{
    static BPose p;
    const float nf = (float)clip_frames(&m->c), f = secs * 60;
    pose_bind(&p, &m->s);
    pose_clip(&p, &m->c, f < 0 ? 0 : f > nf ? nf : f, false);
    pose_world(&p);
    reach(&p, &m->s, "bone_ik_hand_slave_");            // (the arms: the capture has where the hands are)
    pose_world(&p);
    for (int k = 0; k < MJ_COUNT; k++) {
        const int b = m->bone[k];
        bone_up(&p, b);
        memcpy(o->at[k], p.wt[b], sizeof(o->at[k]));
        float q[4];
        qmul(p.wq[b], m->rest[k], q);
        for (int c = 0; c < 3; c++) {
            const float e[3] = {c == 0, c == 1, c == 2};
            float v[3];
            qrot(q, e, v);
            for (int r = 0; r < 3; r++)
                o->turn[k][r * 3 + c] = v[r];
        }
    }
}

// how they stand with their arms out, as their model's made
void disc_move_rest(DiscMove * m, DiscJoints * o)
{
    static BPose p;
    pose_bind(&p, &m->s);
    pose_world(&p);
    memset(o, 0, sizeof(*o));
    for (int k = 0; k < MJ_COUNT; k++) {
        memcpy(o->at[k], p.wt[m->bone[k]], sizeof(o->at[k]));
        o->turn[k][0] = o->turn[k][4] = o->turn[k][8] = 1;
    }
}

#ifndef __vita__
// tests (GHV_MOVEDUMP=file): every one of the singers' and the guitarists' captures as joints, thirty a second
void disc_moves_dump(const char * path)
{
    FILE * f = fopen(path, "wb");
    enum { MOVES = 500 };
    DiscMoment * all = malloc(sizeof(DiscMoment) * MOVES);
    char done[MOVES][40];
    int nd = 0;
    for (int r = 1; r < 3 && f && all; r++) {
        const int n = disc_moments(r, all, MOVES);
        for (int i = 0; i < n && nd < MOVES; i++) {
            bool was = false;
            for (int k = 0; k < nd && !was; k++)
                was = !strcmp(done[k], all[i].name);
            if (was)
                continue;
            snprintf(done[nd++], sizeof(done[0]), "%s", all[i].name);
            DiscMove * m = disc_move_open(r == 1 ? "vocalist_ozzy" : "guitarist_marcus", all[i].name, 0);
            float beat, first;
            const float len = disc_move_long(m, &beat, &first);
            const int32_t k = m ? (int32_t)(len * 30) : 0;
            if (!m || k < 10 || k > 2000) {
                disc_move_close(m);
                continue;
            }
            char nm[40] = "";
            snprintf(nm, sizeof(nm), "%s", all[i].name);
            fwrite(nm, 36, 1, f), fwrite(&first, 4, 1, f), fwrite(&k, 4, 1, f), fwrite(&beat, 4, 1, f);
            for (int q = 0; q < k; q++) {
                DiscJoints o;
                disc_move_at(m, q / 30.0f, &o);
                fwrite(&o, sizeof(o), 1, f);
            }
            disc_move_close(m);
        }
    }
    free(all);
    for (size_t i = 0; i < sizeof(show_info) / sizeof(show_info[0]) && f; i++) {
        DiscMove * m = disc_move_open("vocalist_ozzy", NULL, show_info[i].key);
        float beat, first;
        const int32_t k = m ? (int32_t)(disc_move_long(m, &beat, &first) * 30) : 0;
        char nm[36] = "";
        snprintf(nm, sizeof(nm), "show_%08x_%d_h%d_w%d", show_info[i].key, show_info[i].bpm, show_info[i].heat, show_info[i].who);
        if (k > 10)
            fwrite(nm, 36, 1, f), fwrite(&first, 4, 1, f), fwrite(&k, 4, 1, f), fwrite(&beat, 4, 1, f);
        for (int q = 0; q < k && k > 10; q++) {
            DiscJoints o;
            disc_move_at(m, q / 30.0f, &o);
            fwrite(&o, sizeof(o), 1, f);
        }
        disc_move_close(m);
    }
    if (f)
        fclose(f);
}
#endif

#define STAND_AHEAD 0.38f                // a singer's stand is this far before their mark

struct DiscShow {
    BSke s;
    int role;
    BClip c;
    const ShowInfo * is;
    float soff[3], base[2], mid[2];     // (the strum's offset; the pelvis at rest, and where it stands on the whole)
    float face[4];                      // turned to face the front, as they stand on the whole
    int stand;                          // a singer's mic stand (-1 none)
    int pel;
    float len, fade;                    // the stretch that goes round, whole bars of it, and what its end's mixed into its start over (frames)
};

// a track without the keys the ones either side already give (half a degree, 2 mm): a performance's a fraction of the memory
static void track_thin(BKey ** kp, int * np, bool rot)
{
    BKey * k = *kp;
    const int n = *np;
    int nk = 1, p = 0;                  // (kept so far, at the front; the last of them, where it was)
    if (n < 3)
        return;
    for (int q = 1; q < n; q++) {
        bool skip = q + 1 < n && q - p < 40;
        if (skip) {
            const BKey * a = &k[p], * b = &k[q + 1];
            const float wide = fmaxf(1e-6f, b->f - a->f), least = rot ? 0.0045f * 0.0045f : 0.002f * 0.002f;
            const float ab = rot ? a->v[0] * b->v[0] + a->v[1] * b->v[1] + a->v[2] * b->v[2] + a->v[3] * b->v[3] : 0;
            const float A[4] = {a->v[0], a->v[1], a->v[2], rot ? a->v[3] : 0}, B[4] = {b->v[0], b->v[1], b->v[2], rot ? b->v[3] : 0};
            // (the last one passed first: it's the one this step is likeliest to fail)
            for (int m = q; skip && m > p; m--) {
                const BKey * x = &k[m];
                const float t = (x->f - a->f) / wide, tb = rot && ab < 0 ? -t : t, ta = 1 - t;
                const float v0 = A[0] * ta + tb * B[0], v1 = A[1] * ta + tb * B[1], v2 = A[2] * ta + tb * B[2], v3 = A[3] * ta + tb * B[3];
                const float x3 = rot ? x->v[3] : 0, side = rot && v0 * x->v[0] + v1 * x->v[1] + v2 * x->v[2] + v3 * x3 < 0 ? -1 : 1;
                const float e0 = v0 - side * x->v[0], e1 = v1 - side * x->v[1], e2 = v2 - side * x->v[2], e3 = v3 - side * x3;
                skip = e0 * e0 + e1 * e1 + e2 * e2 + e3 * e3 < least;
            }
        }
        if (!skip)
            k[nk++] = k[q], p = q;      // (never written past where it's read: nk <= q)
    }
    BKey * r = realloc(k, (size_t)nk * sizeof(BKey));
    *kp = r ? r : k;
    *np = nk;
}

void disc_show_close(DiscShow * w)
{
    if (!w)
        return;
    clip_free(&w->c);
    live_forget(&w->s);
    free(w);
}

// which of the performances the import has for this role (and a man's or a woman's build) suits a song: made to its tempo, or to half or
// twice it, near enough that nobody's hurried; as hard as it wants (heat); not one spent with their back to the crowd; World Tour's own choice when it's one of its songs. Another
// song, another one: pick is the song's number. not_this: what the one beside them has
static uint32_t show_choose(const char * dir, int role, int female, const char * song, uint32_t pick, float bpm, int heat, uint32_t not_this)
{
    char path[800], line[200];
    snprintf(path, sizeof(path), "%ssong/songs.txt", dir);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    if (!f)
        return 0;
    uint32_t best = 0;
    float least = 1e9f;
    while (small_gets(line, sizeof(line), f)) {
        char nm[100];
        int r = 0, g = 0;
        unsigned k = 0;
        if (sscanf(line, "%99s %d %d %x", nm, &r, &g, &k) != 4 || r != role || g != female)
            continue;
        const ShowInfo * is = NULL;
        for (size_t i = 0; i < sizeof(show_info) / sizeof(show_info[0]) && !is; i++)
            if (show_info[i].key == k)
                is = &show_info[i];
        if (!is)
            continue;
        const float l = log2f(fmaxf(30, bpm) / is->bpm), whole = roundf(l);
        uint32_t h = (k ^ pick) * 2654435761u;
        h ^= h >> 15;
        float cost = 4 * fabsf(l - whole) + (whole != 0 ? 0.15f : 0) + 0.4f * fabsf((float)(heat - is->heat)) + 0.35f * (h & 1023) / 1023.0f + 0.03f * is->away;
        if (song && !strcmp(nm, song))
            cost -= 0.6f;
        if (k == not_this)
            cost += 0.8f;
        if (cost < least)
            least = cost, best = k;
    }
    small_close(f);
    return best;
}

uint32_t disc_show_key(const DiscShow * w)
{
    return w ? w->is->key : 0;
}

float disc_show_bpm(const DiscShow * w)
{
    return w ? w->is->bpm : 120;
}

// a performance's frame, faced to the front
static void show_frame(const DiscShow * w, float f, BPose * p)
{
    pose_bind(p, &w->s);
    pose_clip(p, &w->c, f, false);
    float q[4], t[3];
    qmul(w->face, p->lq[0], q);
    qrot(w->face, p->lt[0], t);
    memcpy(p->lq[0], q, sizeof(q));
    memcpy(p->lt[0], t, sizeof(t));
}

static DiscShow * show_open(const char * rocker, int role, const char * song, uint32_t pick, float bpm, int heat, uint32_t not_this, bool calm);

DiscShow * disc_show_open(const char * rocker, int role, const char * song, uint32_t pick, float bpm, int heat, uint32_t not_this)
{
    return show_open(rocker, role, song, pick, bpm, heat, not_this, false);
}

// How they wait while their part's silent: the stillest of World Tour's performances there are for them (The Joker's: the head goes four millimetres with the
// beat, against five and ten centimetres in the rest), a dozen bars of it. not_this: what the one beside them waits in
DiscShow * disc_show_calm(const char * rocker, int role, float bpm, uint32_t not_this)
{
    return show_open(rocker, role, NULL, 0, bpm, 0, not_this, true);
}

// (the stillest first; the singers' by how far from their mouth they have the mic besides)
static uint32_t show_choose_calm(const char * dir, int role, int female, uint32_t not_this)
{
    static const uint32_t g_[] = {0xfdda79a8u, 0xc33371d7u, 0xcfec1b2au, 0x780dd605u, 0xc1574924u, 0xc3f6174bu, 0x6c946317u}, b_[] = {0x8ff5b6a3u, 0xc1574924u, 0xb936442bu, 0xf794bbacu, 0xfdda79a8u, 0xcfec1b2au},
                          s_[] = {0xc434eb96u, 0x7cf8912cu, 0x6e3d231du, 0x8e442353u};
    const uint32_t * want = role == 1 ? s_ : role == 2 ? g_ : b_;
    const int n = role == 1 ? 4 : role == 2 ? 7 : 6;
    char path[800], line[200];
    snprintf(path, sizeof(path), "%ssong/songs.txt", dir);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    Small * f = small_open(path);
    int best = n;
    while (f && small_gets(line, sizeof(line), f)) {
        int r = 0, g = 0;
        unsigned k = 0;
        if (sscanf(line, "%*s %d %d %x", &r, &g, &k) != 3 || r != role || g != female || k == not_this)
            continue;
        for (int i = 0; i < best; i++)
            if (want[i] == k)
                best = i;
    }
    if (f)
        small_close(f);
#ifndef __vita__
    if (getenv("GHV_CALM") && role == atoi(getenv("GHV_CALM")))
        return (uint32_t)strtoul(strchr(getenv("GHV_CALM"), ' ') + 1, NULL, 16);        // tests: this one ("role key")
#endif
    return best < n ? want[best] : 0;
}

static DiscShow * show_open(const char * rocker, int role, const char * song, uint32_t pick, float bpm, int heat, uint32_t not_this, bool calm)
{
    const char * dir = disc_band_dir();
    if (!dir || !rocker || role < 1 || role > 3)
        return NULL;
    DiscShow * w = calloc(1, sizeof(DiscShow));
    if (!w)
        return NULL;
    char path[800];
    int female = 0;
    snprintf(path, sizeof(path), "%ssong/%s.rig", dir, rocker);
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    bool ok = false;
    Small * rf = small_open(path);
    if (rf) {
        char mg[4];
        int32_t h[3];
        ok = small_read(mg, 4, 1, rf) == 1 && !memcmp(mg, "RIG1", 4) && small_read(h, 12, 1, rf) == 1 && h[0] == (int32_t)sizeof(BSke) &&
             small_read(&w->s, sizeof(BSke), 1, rf) == 1 && (rf->at += 48 + 8, true);
        female = ok && h[2] != 0;
        if (ok && small_read(w->soff, 12, 1, rf) != 1)
            memset(w->soff, 0, sizeof(w->soff));
        small_close(rf);
    }
    w->role = role;
    const uint32_t key = !ok ? 0 : calm ? show_choose_calm(dir, role, female, not_this) : show_choose(dir, role, female, song, pick, bpm, heat, not_this);
    for (size_t i = 0; key && i < sizeof(show_info) / sizeof(show_info[0]); i++)
        if (show_info[i].key == key)
            w->is = &show_info[i];
    if (w->is) {
        snprintf(path, sizeof(path), "%ssong/clips/%08x.ska", dir, (unsigned)key);
#ifdef __EMSCRIPTEN__
        plat_wait_asset(path);
#endif
        long n = 0;
        FILE * f = fopen(path, "rb");
        uint8_t * b = NULL;
        if (f) {
            fseek(f, 0, SEEK_END);
            n = ftell(f);
            fseek(f, 0, SEEK_SET);
            b = n > 0 ? malloc((size_t)n) : NULL;
            if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
                free(b);
                b = NULL;
            }
            fclose(f);
        }
        ok = b && clip_parse(b, (uint32_t)n, &w->c);
        free(b);
    } else
        ok = false;
    if (ok)
        live_build(&w->s, rocker, role == 0);
    w->pel = ok ? BONE(&w->s, "bone_pelvis") : -1;
    w->stand = ok && role == 1 ? BONE(&w->s, "bone_mic_stand") : -1;
    const float bar = ok ? 4 * 3600.0f / w->is->bpm : 1;
    w->fade = bar / 2;
    w->len = ok ? floorf((clip_frames(&w->c) - 2 - w->fade) / bar) * bar : 0;
    if (calm && w->len > 12 * bar) {
        w->len = 12 * bar;              // (half a minute: nobody waits longer than that at a time, and it's kept in memory for each of them)
        for (int i = 0; ok && i < BBONES; i++)
            for (int e = 0; e < 2; e++) {
                const BKey * k = e ? w->c.tk[i] : w->c.rk[i];
                int * n = e ? &w->c.nt[i] : &w->c.nr[i];
                while (*n > 2 && k[*n - 2].f > w->len + w->fade + 2)
                    --*n;
            }
    }
    if (!ok || w->pel < 0 || w->len < bar * 2) {
        disc_show_close(w);
        return NULL;
    }
    long keys = 0;
    for (int i = 0; i < BBONES; i++) {
        if ((i >= 95 && i <= 111) || (i >= 122 && role != 1)) {     // (the hair, the tails: theirs hang; the singer's mic)
            free(w->c.rk[i]), free(w->c.tk[i]);
            w->c.rk[i] = w->c.tk[i] = NULL;
            w->c.nr[i] = w->c.nt[i] = 0;
        }
        track_thin(&w->c.rk[i], &w->c.nr[i], true);
        track_thin(&w->c.tk[i], &w->c.nt[i], false);
        keys += w->c.nr[i] + w->c.nt[i];
    }
    static BPose p;
    pose_bind(&p, &w->s);
    pose_world(&p);
    w->base[0] = p.wt[w->pel][0], w->base[1] = p.wt[w->pel][2];
    // (up to a tenth of a turn aside is how they stand; more, and they're turned back)
    const float off = w->is->turn, a = -(off - (off > 12 ? 12 : off < -12 ? -12 : off)) * 3.14159265f / 360;
    w->face[0] = w->face[2] = 0, w->face[1] = sinf(a), w->face[3] = cosf(a);
    int m = 0;
    for (float f = w->fade; f < w->fade + w->len; f += 60, m++) {
        show_frame(w, f, &p);
        bone_up(&p, w->pel);
        w->mid[0] += p.wt[w->pel][0], w->mid[1] += p.wt[w->pel][2];
    }
    w->mid[0] /= m, w->mid[1] /= m;
    if (w->stand >= 0) {
        // (a singer by their stand: its foot where it stands the most of the time - the frame nearest all the others. One performance's and
        // the next's stand in the same place, and nobody pushes it across the floor on the way from one to the other)
        float at[64][2], least = 1e9f;
        int n = 0, best = 0;
        for (float f = w->fade; f < w->fade + w->len && n < 64; f += w->len / 60, n++) {
            show_frame(w, f, &p);
            bone_up(&p, w->stand);
            at[n][0] = p.wt[w->stand][0], at[n][1] = p.wt[w->stand][2];
        }
        for (int i = 0; i < n; i++) {
            float sum = 0;
            for (int j = 0; j < n; j++)
                sum += hypotf(at[i][0] - at[j][0], at[i][1] - at[j][1]);
            if (sum < least)
                least = sum, best = i;
        }
        w->mid[0] = at[best][0], w->mid[1] = at[best][1] - STAND_AHEAD;
    }
    plat_log("disc band: %s performs %08x: %d bpm (the song %.0f), heat %d, %.0f s round, %ld keys", rocker, (unsigned)key, w->is->bpm, bpm,
             w->is->heat, w->len / 60, keys);
    return w;
}

// where a performance's beat is in its stretch, and how far that is into the mix of its end with its start (0 or less: not yet)
static float show_round(const DiscShow * w, double beat, float * f)
{
    double u = fmod((beat + w->is->low) * 3600.0 / w->is->bpm, w->len);
    if (u < 0)
        u += w->len;
    *f = w->fade + (float)u;
    return ((float)u - (w->len - w->fade)) / w->fade;
}

static void hips_xz(BPose * p, int pel, float o[2])
{
    bone_up(p, pel);
    o[0] = p->wt[pel][0], o[1] = p->wt[pel][2];
}

// a performance at its own beat (whole ones fall on the song's). slid: how far that mix has moved the hips since it was at `was` (NULL: not asked)
static void show_local_from(DiscShow * w, double beat, double was, BPose * p, float * slid, int lane)
{
    float f, f0;
    const float k = show_round(w, beat, &f);
    show_frame(w, f, p);
    pose_mark(p, w->pel, w->base, w->mid[0] - w->base[0], w->mid[1] - w->base[1], w->role != 1);
    if (k > 0) {
        // round again: its last half bar over the half bar before where it starts, both on the beat
        static BPose q;
        show_frame(w, f - w->len, &q);
        pose_mark(&q, w->pel, w->base, w->mid[0] - w->base[0], w->mid[1] - w->base[1], w->role != 1);
        if (slid && w->pel >= 0 && fabs(beat - was) < 1) {
            const float k0 = fminf(1, fmaxf(0, show_round(w, was, &f0)));
            float a[2], b[2];
            hips_xz(p, w->pel, a), hips_xz(&q, w->pel, b);
            for (int c = 0; c < 2 && k >= k0; c++)
                slid[c] = (b[c] - a[c]) * (k * k * (3 - 2 * k) - k0 * k0 * (3 - 2 * k0));
        }
        pose_mix(p, &q, k * k * (3 - 2 * k), lane < 0 ? NULL : &mix_way[w->role & 3][lane], beat, 0);
    }
}

static void show_local(DiscShow * w, double beat, BPose * p)
{
    show_local_from(w, beat, beat, p, NULL, -1);
}

// how far apart two bones are at a frame of a clip. Only what each stands on is worked out (a whole pose for each of five hundred was a tenth of a
// second of the Vita's loading)
static float clip_apart(const BSke * s, const BClip * c, float f, int b0, int b1)
{
    static BPose p;
    float at[2][3];
    p.s = s;
    for (int k = 0; k < 2; k++) {
        const int bone = k ? b1 : b0;
        for (int b = bone; b >= 0; b = s->parent[b]) {
            memcpy(p.lq[b], s->q[b], 16), memcpy(p.lt[b], s->t[b], 12);
            float t[3];
            if (clip_rot(c, b, f, p.lq[b]))
                qnorm_near(p.lq[b]);
            if (clip_pos(c, b, f, t))
                for (int i = 0; i < 3; i++)
                    p.lt[b][i] = (c->flags & 0x40) ? t[i] : s->t[b][i] + t[i];
        }
        bone_up(&p, bone);
        memcpy(at[k], p.wt[bone], 12);
    }
    const float x = at[0][0] - at[1][0], y = at[0][1] - at[1][1], z = at[0][2] - at[1][2];
    return sqrtf(x * x + y * y + z * z);
}

// how far a singer's mic is from their head in a moment, `in` seconds into it (metres; at their mouth it's a third of one). -1: it can't be told
float disc_perf_mic(const DiscDrum * dd, int i, double in)
{
    if (!dd || dd->role != 1 || i < 0 || i >= dd->n)
        return -1;
    const int mic = BONE(&dd->s, "bone_mic_microphone"), head = BONE(&dd->s, "bone_head");
    const float f = (float)((dd->from[i] + in) * 60 * dd->rate[i]), nf = (float)clip_frames(&dd->c[i]);
    return mic < 0 || head < 0 ? -1 : clip_apart(&dd->s, &dd->c[i], f < nf ? f : nf, mic, head);
}

static int by_size(const void * a, const void * b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

// How far a singer has the mic from their mouth over a performance, a beat at a time from its first bar's first: 0 as near as when they sing ..
// 1 held out to the crowd, or hanging. How many beats (0: not a singer's, or it can't be told)
int disc_show_mic(const DiscShow * w, float * away, int most)
{
    enum { EACH = 3, MOST = 240 };
    static float d[MOST * EACH], sorted[MOST * EACH];
    if (!w || w->role != 1)
        return 0;
    const int bones[2] = {BONE(&w->s, "bone_mic_microphone"), BONE(&w->s, "bone_head")};
    int n = (int)lroundf(w->len * w->is->bpm / 3600);
    n = n > MOST ? MOST : n > most ? most : n;
    if (bones[0] < 0 || bones[1] < 0 || n < 8)
        return 0;
    for (int i = 0; i < n * EACH; i++) {
        double u = fmod(((double)i + 0.5) / EACH * 3600.0 / w->is->bpm + w->is->low * 3600.0 / w->is->bpm, w->len);
        const float f = w->fade + (float)(u < 0 ? u + w->len : u);
        d[i] = sorted[i] = clip_apart(&w->s, &w->c, f, bones[0], bones[1]);
    }
    qsort(sorted, (size_t)(n * EACH), sizeof(float), by_size);
    const float near = sorted[n * EACH / 6];
#ifndef __vita__
    if (getenv("GHV_PLANLOG"))
        plat_log("mic: %08x near %.3f, half %.3f, most %.3f", (unsigned)w->is->key, near, sorted[n * EACH / 2], sorted[n * EACH - 1]);
#endif
    for (int b = 0; b < n; b++) {
        away[b] = 0;
        for (int e = 0; e < EACH; e++)
            away[b] += fminf(1, fmaxf(0, (d[b * EACH + e] - near - 0.07f) / 0.10f)) / EACH;
    }
    return n;
}

// A singer's moments at the stand their performance is at: its foot where theirs is, as each begins and as it ends (they were placed by the
// hips, and the stand slid a metre over the floor on the way into every one). A moment with the mic off its stand and that somewhere
// else on World Tour's stage: placed by the hips as ever, and the stand left where it is
void disc_perf_stand(DiscDrum * dd)
{
    if (!dd || dd->role != 1 || dd->pel < 0)
        return;
    const int sb = BONE(&dd->s, "bone_mic_stand");
    static BPose p;
    for (int i = 0; i < dd->n && sb >= 0; i++) {
        const float f0 = dd->from[i] * 60 * dd->rate[i], nf = (float)clip_frames(&dd->c[i]);
        const float f[2] = {f0, dd->from[i] > 0 ? fminf(nf, f0 + (float)dd->len[i] * 60 * dd->rate[i]) : nf};
        float at[2][2];
        for (int e = 0; e < 2; e++) {
            pose_bind(&p, &dd->s);
            pose_clip(&p, &dd->c[i], f[e], false);
            bone_up(&p, dd->pel), bone_up(&p, sb);
            at[e][0] = p.wt[sb][0], at[e][1] = p.wt[sb][2];
            if (!e)
                dd->at_stand[i] = hypotf(at[0][0] - p.wt[dd->pel][0], at[0][1] - p.wt[dd->pel][2]) < 1.1f;
        }
        for (int e = 0; e < 2 && dd->at_stand[i]; e++) {
            float * o = e ? dd->off_end[i] : dd->off[i];
            o[0] = at[e][0] - dd->base[0], o[1] = at[e][1] - dd->base[1] - STAND_AHEAD;
        }
    }
    dd->stands = sb >= 0;
}

// the stand of the first pose in the second too (its mic as the second has it: in the hand)
static void stand_stays(const BPose * a, BPose * b)
{
    const BSke * s = b->s;
    const int st = BONE(s, "bone_mic_stand"), mic = BONE(s, "bone_mic_microphone");
    if (st < 0 || mic < 0)
        return;
    bone_up(b, mic);
    float at[3], q[4];
    memcpy(at, b->wt[mic], sizeof(at));
    memcpy(q, b->wq[mic], sizeof(q));
    for (int i = s->parent[mic]; i >= st; i = s->parent[i]) {
        memcpy(b->lq[i], a->lq[i], sizeof(b->lq[i]));
        memcpy(b->lt[i], a->lt[i], sizeof(b->lt[i]));
        if (i == st)
            break;
    }
    // (the foot's place is the stage's: under each one's own root)
    float r[3], c[4], d[3];
    bone_up(b, 0);
    const float * w0 = a->lt[0];
    qrot(a->lq[0], a->lt[st], r);
    for (int k = 0; k < 3; k++)
        d[k] = w0[k] + r[k] - b->wt[0][k];
    qconj(b->wq[0], c);
    qrot(c, d, b->lt[st]);
    float wq[4];
    qmul(a->lq[0], a->lq[st], wq);
    qmul(c, wq, b->lq[st]);
    qnorm(b->lq[st]);
    bone_up(b, s->parent[mic]);
    set_world_pos(b, mic, at);
    set_world_rot(b, mic, q);
}

void disc_show_shape(DiscShow * w, double beat, float * o)
{
    static const char * const nm[SHOW_SHAPE / 3] = {"bone_pelvis", "bone_head", "bone_forearm_l", "bone_palm_l", "bone_forearm_r", "bone_palm_r",
                                                    "bone_ankle_l", "bone_ankle_r", "bone_toe_l", "bone_toe_r", NULL};
    static BPose p;
    memset(o, 0, SHOW_SHAPE * sizeof(float));
    if (!w || w->pel < 0)
        return;
    show_local(w, beat, &p);
    bone_up(&p, w->pel);
    const float x = p.wt[w->pel][0], z = p.wt[w->pel][2];
    for (int i = 0; i < SHOW_SHAPE / 3; i++) {
        const int b = ske_bone(&w->s, nm[i] ? nm[i] : w->role == 1 ? "bone_mic_stand" : "bone_guitar_body");
        if (b < 0)
            continue;
        bone_up(&p, b);
        o[i * 3] = p.wt[b][0] - x, o[i * 3 + 1] = p.wt[b][1], o[i * 3 + 2] = p.wt[b][2] - z;
    }
}

float disc_show_apart(const float * a, const float * b)
{
    float sum = 0;
    for (int i = 0; i < SHOW_SHAPE; i += 3)
        sum += sqrtf((a[i] - b[i]) * (a[i] - b[i]) + (a[i + 1] - b[i + 1]) * (a[i + 1] - b[i + 1]) + (a[i + 2] - b[i + 2]) * (a[i + 2] - b[i + 2]));
    return sum / (SHOW_SHAPE / 3);
}

// A mix of two poses standing apart carries a member across the stage as the one's share grows: not a walk, the feet just slide. Half a metre to a
// metre of it each time a singer went from one place in a performance to another, to the harder one and back, into a moment and out. What the
// change of shares moves the hips by is taken out, that and nothing else, and given back as they move about by themselves, or quickly while
// they're out of the picture
typedef struct {
    double t;                   // when they were last posed (0: never)
    double beat[3], was[3];     // their beats then
    float in[3], to, rest, w[2];    // the shares, and of which moments
    int going[2];
    float off[2], at[2];        // how far from their own place they're kept; where the mix had the hips
} Carry;
static Carry carry[4];

// Everything a member's doing at t: their performance of the song (one, or on the way to another), and the moment going over it, or a
// second one coming in over the first (a long solo with a short moment in it: one in six of World Tour's follow on so; the long one
// vanished the moment the short began and came back at full strength when it ended - the user: "they cut the animations in the middle
// and teleport"). How much of the pose is theirs: all of it with a performance, else the moments' share over the loop
// (on the way from one place in a performance to another, which has the mic where the words want it: both, mixed. slid: how far that moved the
// hips since the last)
static void show_from(DiscShow * w, const DiscShowAt * at, int k, BPose * p, const Carry * c, bool cut, float slid[2])
{
    const float in = at->in[k] < 0 ? 0 : at->in[k], was = in < c->in[k] ? 0 : c->in[k];     // (less than it was: another begun)
    slid[0] = slid[1] = 0;
    show_local_from(w, at->beat[k], cut ? at->beat[k] : c->beat[k], p, slid, 4 + k);
    if (in < 0.999f || (was < 0.999f && !cut)) {
        static BPose old;
        const float x = in * in * (3 - 2 * in), x0 = was * was * (3 - 2 * was);
        float round_[2] = {0, 0};
        show_local_from(w, at->was[k], cut ? at->was[k] : in < c->in[k] ? c->beat[k] : c->was[k], &old, round_, 7 + k);
        if (!cut && w->pel >= 0) {
            float a[2], b[2];
            hips_xz(&old, w->pel, a), hips_xz(p, w->pel, b);
            for (int i = 0; i < 2; i++)
                slid[i] = slid[i] * x + round_[i] * (1 - x) + (b[i] - a[i]) * (x - x0);
        }
        if (in < 0.999f)
            pose_mix(p, &old, 1 - x, &mix_way[w->role & 3][10 + k], at->beat[k], (int)floor((at->beat[k] - at->was[k]) * 4 + 0.5));
    }
}

float disc_show_pose(DiscShow * const show[3], const DiscShowAt * at, DiscDrum * dd, double t, float * mats, bool * anew)
{
    static BPose p, q;
    const BSke * s = NULL;
    const float * soff = NULL;
    const bool shown = show && (show[0] || show[1]);
    int role = shown ? show[!show[0]]->role : dd ? dd->role : 2, going[2] = {-1, -1}, pel = -1;
    float w = 0, fr[2] = {0, 0}, wt[2] = {0, 0}, slid[2] = {0, 0};
    Carry * const c = &carry[role & 3];
    const double dt = t - c->t;
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_SLIDE") != NULL;      // tests: the mixes as they were, sliding
#else
    off = 0;
#endif
    bool over = anew && *anew;
    if (dd && shown && at)
        over = perf_cuts(dd, t, at->now, at->next) || over;
    // (and at a cut a member kept far from their own place by all that goes back to it)
    over = over || (shown && at && at->now == 1 && hypotf(c->off[0], c->off[1]) > 0.15f);
    if (anew)
        *anew = over;
    const bool cut = off || !shown || c->t == 0 || dt < 0 || dt > 0.25 || over;
    if (dd && dd->n && t >= dd->at[0]) {
        // (the latest started that's still going, and the one under it)
        int i = dd->n - 1;
        for (int k = 1; k >= 0 && i >= 0; k--, i--) {
            while (i >= 0 && !perf_on(dd, i, t))
                i--;
            if (i < 0)
                break;
            wt[k] = perf_weight(dd, i, t, &fr[k]);
            going[k] = wt[k] > 0 ? i : -1;
            if (wt[k] >= 0.999f)
                break;
#ifndef __vita__
            if (getenv("GHV_NOMOMENTSTACK"))
                break;                  // tests: the old cut
#endif
        }
    }
    // (a move with the stand somewhere else on World Tour's stage: this one's is where the performance has it, however much of the move there is. All of it, and
    // the performance wasn't posed at all: the stand was three metres off for as long as it lasted)
    bool stand = false;
    for (int k = 0; k < 2 && dd && dd->stands; k++)
        stand = stand || (going[k] >= 0 && !dd->at_stand[going[k]]);
    if (shown && ((wt[1] < 0.999f && wt[0] < 0.999f) || stand)) {
        const float to = at->to, rest = show[2] ? at->rest : 0;
        const int one = rest >= 0.999f ? 2 : !show[0] || (show[1] && to >= 0.999f);
        s = &show[one]->s, soff = show[one]->soff, role = show[one]->role, pel = show[one]->pel;
        show_from(show[one], at, one, &p, c, cut, slid);
        if (one != 2 && rest > 0.001f && !(!one && show[1] && to > 0.001f)) {
            // their part's silent, or just about to be: on the way to how they wait, or from it
            float more[2], a[2] = {0, 0}, b[2] = {0, 0};
            show_from(show[2], at, 2, &q, c, cut, more);
            if (!cut && pel >= 0)
                hips_xz(&p, pel, a), hips_xz(&q, pel, b);
            for (int k = 0; k < 2; k++)
                slid[k] = slid[k] * (1 - rest) + more[k] * rest + (cut ? 0 : (rest - c->rest) * (b[k] - a[k]));
            pose_mix(&p, &q, rest, &mix_way[role & 3][0], t, 0);
        }
        if (!one && show[1] && to > 0.001f) {
            float more[2], a[2] = {0, 0}, b[2] = {0, 0};
            show_from(show[1], at, 1, &q, c, cut, more);
            if (!cut && pel >= 0)
                hips_xz(&p, pel, a), hips_xz(&q, pel, b);
            for (int k = 0; k < 2; k++)
                slid[k] = slid[k] * (1 - to) + more[k] * to + (cut ? 0 : (to - c->to) * (b[k] - a[k]));
            pose_mix(&p, &q, to, &mix_way[role & 3][1], t, 0);
        }
        w = 1;
    }
    for (int k = 0; k < 2; k++) {
        if (going[k] < 0)
            continue;
        perf_local(dd, going[k], fr[k], s ? &q : &p);
        if (s) {
            if (dd->stands && !dd->at_stand[going[k]])
                stand_stays(&p, &q);
            // (one with somebody else, or at the stand they're both at, or World Tour's for this very song: its own place is where they go)
            if (!cut && pel >= 0 && !dd->own && !dd->together[going[k]] && !dd->at_stand[going[k]]) {
                float a[2], b[2], was = 0;
                for (int o = 0; o < 2; o++)
                    was = c->going[o] == going[k] ? c->w[o] : was;
                hips_xz(&p, pel, a), hips_xz(&q, pel, b);
                for (int o = 0; o < 2; o++)
                    slid[o] = slid[o] * (1 - wt[k]) + (wt[k] - was) * (b[o] - a[o]);
            } else
                slid[0] *= 1 - wt[k], slid[1] *= 1 - wt[k];
            pose_mix(&p, &q, wt[k], &mix_way[role & 3][2 + k], t, going[k]);
        }
        w += (1 - w) * wt[k];
        s = &dd->s, soff = dd->soff, role = dd->role, pel = dd->pel;
    }
    if (!s)
        return 0;
    if (shown && pel >= 0) {
        float now[2];
        hips_xz(&p, pel, now);
        if (cut)
            c->off[0] = c->off[1] = 0;
        else {
            for (int k = 0; k < 2; k++)
                c->off[k] -= slid[k];
            // (what they move by themselves hides a third as much again)
            const float own = hypotf(now[0] - c->at[0] - slid[0], now[1] - c->at[1] - slid[1]), far_ = hypotf(c->off[0], c->off[1]);
            const float give = fmaxf((at->hidden ? 2 : 0.03f) * (float)dt + (role == 1 ? 0.15f : 0.35f) * own, far_ - 1.2f), keep = far_ > give ? 1 - give / far_ : 0;
            c->off[0] *= keep, c->off[1] *= keep;
        }
        p.lt[0][0] += c->off[0], p.lt[0][2] += c->off[1];
        c->at[0] = now[0], c->at[1] = now[1];
#ifndef __vita__
        if (getenv("GHV_SINGLOG"))
            fprintf(stderr, "carry r%d t%.4f slid %.4f off %.3f %.3f\n", role, t, hypotf(slid[0], slid[1]) / fmaxf((float)dt, 1e-4f), c->off[0], c->off[1]);
#endif
    }
    c->t = t;
    if (at) {
        c->to = at->to, c->rest = at->rest;
        for (int k = 0; k < 3; k++)
            c->in[k] = at->in[k], c->beat[k] = at->beat[k], c->was[k] = at->was[k];
    }
    for (int k = 0; k < 2; k++)
        c->going[k] = going[k], c->w[k] = wt[k];
    arm_cap = dd ? dd->arm_cap : false;
    pose_done(&p, s, role, soff, t, fr[1], mats);
    return w;
}

float disc_perf_pose(DiscDrum * dd, double t, float * mats)
{
    return disc_show_pose(NULL, NULL, dd, t, mats, NULL);
}

bool disc_drum_pose(DiscDrum * dd, double t, float * mats)
{
    return disc_perf_pose(dd, t, mats) > 0;
}

void disc_drum_close(DiscDrum * dd)
{
    if (!dd)
        return;
    for (int i = 0; i < PERF_CUES; i++)
        clip_free(&dd->c[i]);
    live_forget(&dd->s);
    free(dd);
}

static bool build_rocker(Disc * d, const BWho * w, const char * dir, BSke ske[4], uint8_t * perm, uint32_t perm_n)
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    char name[40], tag[40];
    snprintf(name, sizeof(name), "%s_%s", roles[w->role], w->nick);
    snprintf(tag, sizeof(tag), "wt_%c%s", roles[w->role][0], w->nick);
    QV pre = preset_of(w->who), app = qv_get(pre, "appearance");
    if (!app.t) {
        plat_log("disc band: no %s", w->who);
        return false;
    }
    // the body first: whose skeleton, whose clips, its texture swaps
    btex_clear();
    shape_clear();          // (nothing of the last rocker's build)
    nwritten = 0;
    QV body = qv_get(app, "CAS_Body"), bdesc = cas_desc(qb("CAS_Body"), qv_key(qv_get(body, "desc_id")));
    // the talent (and the skeleton, Rockbot...): one whole body of their own on their own skeleton, no parts
    QV full = qv_get(app, "CAS_Full_Body");
    bool whole = full.t == 0x0A;
    if (whole) {
        body = full;
        bdesc = cas_desc(qb("CAS_Full_Body"), qv_key(qv_get(full, "desc_id")));
    }
#ifndef __vita__
    mat_shine_first = getenv("GHV_SHINEFIRST") != NULL;
    if (getenv("GHV_MATDUMP")) {        // tools/wt_mats.py: the rocker's skin tone
        QV sk = qv_get(qv_get(body, "chosen_materials"), "skin");
        QV ce = sk.t ? qv_get_d(qv_section(qb("color_lookup_table")), qv_key(sk), 0) : (QV){0};
        static const char * const cn[4] = {"diffuse", "transition", "dark", "edge"};
        char b[200];
        int n = snprintf(b, sizeof(b), "matskin %s", tag);
        for (int i = 0; i < 4 && sk.t; i++) {
            QV c = qv_get_d(ce, qb(cn[i]), 0);
            if (qv_count(c) >= 3)
                n += snprintf(b + n, sizeof(b) - (size_t)n, " %s %d,%d,%d", cn[i], (int)qv_key(qv_at(c, 0)), (int)qv_key(qv_at(c, 1)), (int)qv_key(qv_at(c, 2)));
        }
        if (sk.t)
            plat_log("%s ", b);
    }
#endif
    const char * bmesh = qv_str(qv_get(bdesc, "mesh"));
    bool female = whole ? qv_num(qv_get(bdesc, "is_female"), 0) != 0 : bmesh && strstr(bmesh, "emale");
    // every part's texture swaps (the body's other head, CAS_Eyes' colour, CAS_*_Age's older face...): replace / with
    // and replace2 / with2, whatever part they're in
    {
        static const char * const sw[2][2] = {{"replace", "with"}, {"replace2", "with2"}};
        uint32_t si = 0, sk;
        QV sv;
        bool body_done = false;
        for (;;) {
            QV from;
            if (!body_done)
                from = bdesc, body_done = true;
            else if (qv_member(app, &si, &sk, &sv)) {
                if (sv.t != 0x0A || sk == qb("CAS_Body") || sk == qb("CAS_Full_Body"))
                    continue;
                from = cas_desc(sk, qv_key(qv_get(sv, "desc_id")));
            } else
                break;
            for (int i = 0; i < 2; i++) {
                const char * a = qv_str(qv_get(from, sw[i][0])), * b = qv_str(qv_get(from, sw[i][1]));
                if (a && b && btex.nswap < BSWAPS) {
                    char x[256], y[256];
                    swap_name(a, x, sizeof(x));
                    swap_name(b, y, sizeof(y));
                    snprintf(btex.swap_path[btex.nswap], sizeof(btex.swap_path[0]), "%s", y);
                    btex.swap_from[btex.nswap] = path_key(x), btex.swap_to[btex.nswap++] = path_key(y);
                }
            }
        }
    }
    const BSke * s = &ske[(w->role == 0 ? 2 : 0) + (female ? 1 : 0)];
    // a whole body's own skeleton (the standard 128 bones in the standard order, their own build)
    static BSke own;
    if (whole && ske_own(qv_str(qv_get(bdesc, "skeleton_path")), &own))
        s = &own;
    if (!s->n) {
        plat_log("disc band: %s: no skeleton", name);
        return false;
    }
    // the rocker's own skeleton: World Tour's, with each part's accessory bones (its hair's...) as that part has them
    static BSke rs;
    rs = *s;
    memset(bacc, 0, sizeof(bacc));
    {
        uint32_t ai = 0, ak;
        QV av;
        while (qv_member(app, &ai, &ak, &av))
            if (av.t == 0x0A && ak != qb("CAS_Body") && ak != qb("CAS_Full_Body"))
                acc_overlay(d, &rs, cas_desc(ak, qv_key(qv_get(av, "desc_id"))));
    }
#ifndef __vita__
    if (w->role == 0 && getenv("GHV_LENLOG")) {
        const BSke * ms = &ske[2];
        int idx[4] = {93, 94, 112, 113};
        for (int k = 0; k < 4; k++)
            fprintf(stderr, "lenlog bone %d parent %d (palm_l %d palm_r %d slave_l %d slave_r %d)\n", idx[k], rs.parent[idx[k]],
                    BONE(&rs, "bone_palm_l"), BONE(&rs, "bone_palm_r"), BONE(&rs, "bone_ik_hand_slave_l"), BONE(&rs, "bone_ik_hand_slave_r"));
        const char * nm[3] = {"bone_bicep_r", "bone_forearm_r", "bone_palm_r"};
        for (int k = 0; k < 3; k++) {
            int a1 = ske_bone(ms, nm[k]), b1 = ske_bone(&rs, nm[k]);
            float la = a1 >= 0 ? sqrtf(ms->t[a1][0] * ms->t[a1][0] + ms->t[a1][1] * ms->t[a1][1] + ms->t[a1][2] * ms->t[a1][2]) : -1;
            float lb = b1 >= 0 ? sqrtf(rs.t[b1][0] * rs.t[b1][0] + rs.t[b1][1] * rs.t[b1][1] + rs.t[b1][2] * rs.t[b1][2]) : -1;
            fprintf(stderr, "lenlog %s male %.3f her %.3f\n", nm[k], la, lb);
        }
    }
#endif
    arm_cap = false;
    if (w->role == 0 && female && !getenv("GHV_NOREACHK")) {
        const BSke * ms = &ske[2];
        float lm = 0, lf = 0;
        const char * nm[3] = {"bone_bicep_r", "bone_forearm_r", "bone_palm_r"};
        for (int k = 0; k < 3; k++) {
            int a1 = ske_bone(ms, nm[k]), b1 = ske_bone(&rs, nm[k]);
            if (a1 >= 0 && b1 >= 0) {
                lm += sqrtf(ms->t[a1][0] * ms->t[a1][0] + ms->t[a1][1] * ms->t[a1][1] + ms->t[a1][2] * ms->t[a1][2]);
                lf += sqrtf(rs.t[b1][0] * rs.t[b1][0] + rs.t[b1][1] * rs.t[b1][1] + rs.t[b1][2] * rs.t[b1][2]);
            }
        }
        // (the cap needs her two arm bones only; the palm's offset is the hand itself)
        if (lm > 0.2f && lf > 0.2f && lf < lm)
            arm_cap = true;
        plat_log("disc band: %s: arms %.3f of the clip's %.3f: far targets brought onto them", name, lf, lm);
    }
    if (w->role == 0 && female && !getenv("GHV_NODRUMSEAT")) {
        // (a woman at the kit plays Andy's clips, which move the hips from the skeleton's own rest: the female rest
        // stands 8 cm taller, and she hovered over the stool, legs straight down to the pedals - the user: "pandora is
        // fucked". The clip's hips where they were made, on the male rest: she sits on the stool)
        int pm = BONE(&ske[2], "bone_pelvis"), pf = BONE(&rs, "bone_pelvis");
        if (pm >= 0 && pf >= 0)
            memcpy(rs.t[pf], ske[2].t[pm], 12);
    }
    s = &rs;
    shape_build(s, body, qv_get(app, "CAS_Physique"), female);
    // the clips
    enum { NCLIP = 8 };
    static BClip cl[NCLIP];
    memset(cl, 0, sizeof(cl));
    bool ok = true;
    const char * pk = NULL;
    if (w->role >= 2)
        pk = w->role == 2 ? (female ? "L_GUIT_Judita_Joker_anims" : "L_GUIT_Dan_Joker_anims")
                          : (female ? "L_GUIT_Ginger_Joker_anims" : "L_GUIT_ChrisVance_Joker_anims");
    else
        pk = w->role == 1 ? "L_SING_RockG_Joker_anims" : "L_DRUM_Loops_Standard_anims";
    uint32_t ln = 0;
    char sn[64] = "", cn[64] = "";      // (a guitarist's strum and chord clips, by name)
    uint8_t * loops = pak_load(d, pk, &ln);
    ok = loops != NULL;
    if (ok && w->role >= 2) {
        const char * lc = w->role == 2 ? (female ? "Guit_Judita_Joker_100" : "Guit_Dan_Joker_100")
                                       : (female ? "Guit_Ginger_Joker_100_01" : "Guit_ChrisVance_Joker_100_01");
        snprintf(sn, sizeof(sn), "GH_Rocker_%s_Strum_%s_Shrt_01", female ? "Fmale" : "Male", w->role == 2 ? "Norm" : "Bass");
        snprintf(cn, sizeof(cn), "GH3_Hnd_Guit_Chord_%s_Bar1", female ? "fmale" : "male");
        ok = clip_from(loops, ln, lc, &cl[0]) && clip_from(perm, perm_n, sn, &cl[1]) && clip_from(perm, perm_n, cn, &cl[2]);
    } else if (ok && w->role == 1)
        ok = clip_from(loops, ln, "Sing_RockG_Joker_100_01", &cl[0]);
    else if (ok) {
        static const char * const dc[NCLIP] = {"Drum_Andy_StandardLP_SS_100_01", "Drum_Andy_StandardLP_HS_100_01", "Drum_Andy_StandardLP_T1S_100_01",
                                               "Drum_Andy_StandardLP_C2S_100_01", "Drum_Andy_StandardLP_T3S_100_01", "Drum_Andy_StandardLP_RS_100_01",
                                               "Drum_Andy_StandardLP_NoTempo", "Drum_Andy_SS_arms_up_120"};
        for (int i = 0; i < NCLIP && ok; i++)
            ok = clip_from(loops, ln, dc[i], &cl[i]);
    }
    free(loops);
    if (!ok) {
        plat_log("disc band: %s: its clips aren't there", name);
        for (int i = 0; i < NCLIP; i++)
            clip_free(&cl[i]);
        return false;
    }
    // the parts: the body, the clothes, the role's instrument (a drummer's kit stands on its own still bone)
    static BOuts outs;
    memset(&outs, 0, sizeof(outs));
    float head_tone[3] = {0.78f, 0.62f, 0.52f};
    uint32_t it = 0, key;
    QV val;
    bool kit = false, sticks = false;
    if (bmesh)
        rocker_part(d, bmesh, body, bdesc, dir, tag, &outs, NULL, head_tone, -1);
    while (qv_member(app, &it, &key, &val)) {
        int inst = is_instrument(key, w->role);
        if (key == qb("CAS_Body") || key == qb("CAS_Full_Body") || val.t != 0x0A || inst < 0)
            continue;
        if (whole && !inst)
            continue;               // (a whole body: only its instrument besides)
        QV desc = cas_desc(key, qv_key(qv_get(val, "desc_id")));
        const char * mesh = qv_str(qv_get(desc, "mesh"));
        if (!mesh)
            continue;
        rocker_part(d, mesh, val, desc, dir, tag, &outs, NULL, head_tone, inst == 2 ? s->n : -1);
        kit = kit || inst == 2;
        sticks = sticks || key == qb("CAS_Drums_Sticks");
    }
    if (w->role == 0 && !sticks) {
        // a drummer whose look names no sticks (14 of them: they drummed with empty fists) gets World Tour's first
        // pair, as its own drummers are given (the 2026-12-02 bake had them added to the files by hand)
        QV list = qv_section(qb("CAS_Drums_Sticks")), none = {0};
        QV desc = qv_count(list) > 0 ? qv_at(list, 0) : none;
        const char * mesh = qv_str(qv_get(desc, "mesh"));
        if (mesh)
            rocker_part(d, mesh, none, desc, dir, tag, &outs, NULL, head_tone, -1);
    }
    // (a drummer has 64 more: a bar of World Tour's hi-hat groove, 32 steps, then a bar of its ride groove)
    // (a singer 64 + 7 bars more of their own clip's singing, 32 frames each: one bar of it was their whole song - the
    // user: "singer just loops")
    // (a guitarist's or bassist's body loop at 48 steps a bar, every third of World Tour's frames: at 16 the body
    // moved in nine-frame strides and non-World-Tour songs looked steppy - the user: "non official songs have poor
    // animation". NF = 48 x 3 strum places + 16 jump frames, band3d_steps() reads it back)
    enum { STEPS = 48, NF = STEPS * 3 + 16, NF_DRUM = 224, NF_SING = 64 + 7 * 32 };
    const int nf = w->role == 0 ? NF_DRUM : w->role == 1 ? NF_SING : NF;
    float soff[3] = {0, 0, 0};
    if (w->role >= 2 && !strum_offset(s, &outs, soff))
        soff[0] = soff[1] = soff[2] = 0;
    const int nmax = NF_SING > NF_DRUM ? (NF_SING > NF ? NF_SING : NF) : (NF_DRUM > NF ? NF_DRUM : NF);
    float (*mats)[BBONES][12] = malloc((size_t)nmax * sizeof(*mats));
    ok = mats != NULL && outs.n > 0;
    static BPose p;
    static BLayers lay;
    lay.n = 0, lay.m = NULL, lay.nf = 0;
    const int span = 144;           // a bar at 100 bpm, at 60 frames a second
    if (ok && w->role >= 2) {
        int st = loop_start(&cl[0], s, span), ir = BONE(s, "bone_ik_hand_guitar_r"), fup = 0, fdown = 0;
        float yup = -1e9f, ydown = 1e9f;
        // the strum's two ends: where its hand is highest and lowest
        for (int f = 0; f <= clip_frames(&cl[1]) && ir >= 0; f++) {
            pose_bind(&p, s);
            pose_clip(&p, &cl[0], (float)st, false);
            pose_clip(&p, &cl[1], (float)f, true);
            pose_world(&p);
            if (p.wt[ir][1] > yup)
                yup = p.wt[ir][1], fup = f;
            if (p.wt[ir][1] < ydown)
                ydown = p.wt[ir][1], fdown = f;
        }
        float sf[3] = {(float)fup, (float)(fup + fdown) / 2, (float)fdown};
        // the fret hand along the neck: World Tour's own fret poses (frets 1, 6, 11 and 16, difference clips on the
        // neck's fret place); the frames hold it at the 6th, the layers move it, the arm reaching it again
        int fpb = BONE(s, "BONE_GUITAR_FRET_POS");
        lay.m = fpb >= 0 ? malloc(sizeof(*lay.m) * STEPS) : NULL;
        static const int frets[LFRETS] = {1, 6, 11, 16};
        float fz[LFRETS][3];
        bool have = lay.m != NULL;
        for (int i = 0; i < LFRETS && have; i++) {
            char fn[64];
            // a woman's own fret places when the disc has them (the men's put her fret hand 30 cm from her shoulder,
            // short of the neck by up to 11 cm)
            BClip fc;
            memset(&fc, 0, sizeof(fc));
            have = false;
            if (female) {
                snprintf(fn, sizeof(fn), w->role == 3 ? "GH_Rocker_Fmale_Fret_Bass_%02d_D" : "GH_Rocker_Fmale_Fret_%02d_D", frets[i]);
                have = clip_from(perm, perm_n, fn, &fc) && clip_pos(&fc, fpb, 0, fz[i]);
                if (!have)
                    clip_free(&fc), memset(&fc, 0, sizeof(fc));
            }
            if (!have) {
                snprintf(fn, sizeof(fn), w->role == 3 ? "GH_Rocker_Male_Fret_Bass_%02d_D" : "GH_Rocker_Male_Fret_%02d_D", frets[i]);
                have = clip_from(perm, perm_n, fn, &fc) && clip_pos(&fc, fpb, 0, fz[i]);
            }
            if (have)                   // (difference clips, as every hand clip: from the bind)
                for (int k = 0; k < 3; k++)
                    fz[i][k] += s->t[fpb][k];
            clip_free(&fc);
        }
        for (int k = 0; k < STEPS; k++)
            for (int j = 0; j < 3; j++) {
                pose_bind(&p, s);
                pose_clip(&p, &cl[0], (float)(st + k * span / STEPS), false);
                pose_clip(&p, &cl[2], 0, true);
                pose_clip(&p, &cl[1], sf[j], true);
                if (have)
                    memcpy(p.lt[fpb], fz[1], 12);
                reach(&p, s, "bone_ik_hand_guitar_");
                reach_strum(&p, s, soff);
                pose_skin(&p, mats[k * 3 + j]);
            }
        // the 16 jump frames: one in three of the groove's steps (as guitar_frames does for a song's own loop)
        for (int k = 0; k < 16; k++)
            memcpy(mats[STEPS * 3 + k], mats[(k * STEPS / 16) * 3 + 1], sizeof(mats[0]));
        for (int k = 0; k < STEPS && have; k++)
            for (int i = 0; i < LFRETS; i++) {
                pose_bind(&p, s);
                pose_clip(&p, &cl[0], (float)(st + k * span / STEPS), false);
                pose_clip(&p, &cl[2], 0, true);
                pose_clip(&p, &cl[1], sf[1], true);
                memcpy(p.lt[fpb], fz[i], 12);
                reach(&p, s, "bone_ik_hand_guitar_");
                reach_strum(&p, s, soff);
                pose_skin(&p, lay.m[k][i]);
            }
        // the layer's bones: those that move between the places
        for (int b = 0; have && b < s->n; b++) {
            float spread = 0;
            for (int k = 0; k < STEPS; k++)
                for (int i = 1; i < LFRETS; i++)
                    for (int q = 0; q < 12; q++)
                        spread = fmaxf(spread, fabsf(lay.m[k][i][b][q] - lay.m[k][0][b][q]));
            if (spread > 1e-4f)
                lay.bone[lay.n++] = b;
        }
        if (!have || !lay.n) {
            free(lay.m);
            lay.m = NULL;
            lay.n = 0;
        }
        // the fingers, as GH has them (green the index, red the middle, yellow the ring, blue the little one): for
        // each of the 16 sets, the fingers down from the clip that brings each down (World Tour's roll3_1..4), the rest
        // lifted (its empty hand), the thumb as the furthest finger down has it
        int palm = BONE(s, "Bone_Palm_L");
        static const char * const fbase[5] = {"Bone_Hand_Index_Base_L", "Bone_Hand_Middle_Base_L", "Bone_Hand_Ring_Base_L",
                                              "Bone_Hand_Pinkey_Base_L", "Bone_Hand_Thumb_Base_L"};
        int fbi[5];
        bool fok = lay.n > 0 && palm >= 0;
        for (int k = 0; k < 5; k++)
            fok = fok && (fbi[k] = ske_bone(s, fbase[k])) >= 0;
        BClip fcl[5];
        memset(fcl, 0, sizeof(fcl));
        for (int k = 0; k < 5 && fok; k++) {
            char fn[64];
            if (k < 4)
                snprintf(fn, sizeof(fn), "GH3_Hnd_Guit_Chord_%s_Roll3_%d", female ? "fmale" : "male", k + 1);
            else
                snprintf(fn, sizeof(fn), "%s_Chord_%s_Empty", female ? "GH3_Hnd_Guit" : "Gh3_hnd_guit", female ? "fmale" : "male");
            fok = clip_from(perm, perm_n, fn, &fcl[k]);
            if (!fok && k == 4)
                fok = clip_from(perm, perm_n, female ? "Gh3_hnd_guit_chord_fmale_Empty" : "GH3_Hnd_Guit_Chord_male_Empty", &fcl[k]);
        }
        for (int b = 0; fok && b < s->n && lay.nf < 32; b++)
            if (b != palm && bone_under(s, b, palm))
                lay.fb[lay.nf++] = b;
        static float fm[BBONES][12];
        for (int mask = 0; fok && mask < 16; mask++) {
            pose_bind(&p, s);
            pose_clip(&p, &cl[0], (float)st, false);
            float keepq[32][4], keept[32][3];
            for (int i = 0; i < lay.nf; i++)
                memcpy(keepq[i], p.lq[lay.fb[i]], 16), memcpy(keept[i], p.lt[lay.fb[i]], 12);
            pose_clip(&p, &cl[2], 0, true);         // (the chord's wrist and arm; its fingers taken back off)
            for (int i = 0; i < lay.nf; i++)
                memcpy(p.lq[lay.fb[i]], keepq[i], 16), memcpy(p.lt[lay.fb[i]], keept[i], 12);
            // the empty hand on every finger not down, then each finger down from its own clip
            int top = -1;
            for (int k = 0; k < 4; k++)
                if (mask & (1 << k))
                    top = k;
            for (int k = 0; k < 4; k++)
                pose_clip_under(&p, (mask & (1 << k)) ? &fcl[k] : &fcl[4], 0, true, fbi[k], -1, -1);
            pose_clip_under(&p, top >= 0 ? &fcl[top] : &fcl[4], 0, true, fbi[4], -1, -1);
            pose_clip(&p, &cl[1], sf[1], true);
            memcpy(p.lt[fpb], fz[1], 12);
            reach(&p, s, "bone_ik_hand_guitar_");
            pose_skin(&p, fm);
            float ip[12];
            mat_inv34(fm[palm], ip);
            for (int i = 0; i < lay.nf; i++)
                mat_mul34(ip, fm[lay.fb[i]], lay.fing[mask][i]);
        }
        for (int k = 0; k < 5; k++)
            clip_free(&fcl[k]);
        if (!fok)
            lay.nf = 0;
        lay.palm = palm;
        plat_log("disc band: %s: fret hand %s (%d bones), %d fingers", name, lay.n ? "along the neck" : "fixed", lay.n, lay.nf);
        if (have && fpb >= 0 && nsong_anims)
            rig_write(dir, name, s, (const float (*)[3])fz, soff, fpb, female, perm, perm_n, sn, cn);
    } else if (ok && w->role == 1) {
        int st = loop_start(&cl[0], s, span), st2 = loop_start(&cl[0], s, span * 2) + span / 2, sm = mouth_start(&cl[0], s, span, st);
        int clen = clip_frames(&cl[0]);
        plat_log("disc band: %s: singing clip %d frames (%.1f bars)", name, clen, clen / (float)span);
        for (int i = 0; i < nf; i++) {
            float f = i < 32 ? (float)(sm + i * span / 32) : i < 48 ? (float)(st2 + (i - 32) * span / 16) : i < 64 ? (float)(st + span + (i - 48) * span / 16)
                             : (float)(sm + (32 + (i - 64)) * span / 32);     // the bars after the first, on through the clip
            if (clen > 1)
                f = fmodf(f, (float)clen);
            pose_bind(&p, s);
            pose_clip(&p, &cl[0], f, false);
            mic_in_hand(&p, s);
            pose_skin(&p, mats[i]);
        }
        if (nsong_anims) {
            static const float nofz[4][3];
            static const float noff[3];
            rig_write(dir, name, s, nofz, noff, -1, female, perm, perm_n, "", "");
        }
    } else if (ok) {
        static const char * const hand[6] = {"r", "l", "r", "r", "r", "r"};
        // the palms carried round as the hand targets are (the sticks are skinned to them: see drum_grip)
        drum_grip = true;
        // (the head and neck through every stroke as the hi-hat groove holds them where its loop starts: each stroke
        // is a different clip, its head turned its own way, and going drum to drum the head snapped side to side - the
        // user: "she did not drum correctly")
        int neck = BONE(s, "bone_neck"), head_st = loop_start(&cl[1], s, span);
        for (int row = 0; row < 6; row++) {
            int land = lowest_hand(s, &cl[row], hand[row], 60, span / 2);
            for (int k = 0; k < 8; k++) {
                pose_bind(&p, s);
                pose_clip(&p, &cl[row], (float)(land + (k - 3) * 2), false);
                if (neck >= 0)
                    pose_clip_under(&p, &cl[1], (float)head_st, false, neck, -1, -1);
                reach(&p, s, "bone_ik_hand_slave_");
                pose_skin(&p, mats[row * 8 + k]);
            }
        }
        for (int k = 0; k < 8; k++) {
            int n6 = clip_frames(&cl[6]), n7 = clip_frames(&cl[7]);
            pose_bind(&p, s);
            // World Tour's idle at its own pace: two beats of it (the game loops these 8 over two), from where the
            // pose comes back round to itself - the whole clip squeezed into 8 frames turned the head side to side
            // from one to the next and ran several times too fast (the user: "her idle animation is completely fucked")
            // (the length too: of a second to two and a half, the stretch whose end comes back to its start - a fixed
            // length's end was the head turned the other way, and every loop it snapped back)
            static int idle_st, idle_len;
            if (k == 0) {
                idle_st = 0, idle_len = n6 > 1 ? n6 - 1 : 0;
                float best = 1e30f;
                for (int len = 60; len <= 150 && n6 > len + 130; len += 6) {
                    float sc;
                    int st = loop_start_score(&cl[6], s, len, &sc);
                    if (sc < best)
                        best = sc, idle_st = st, idle_len = len;
                }
                plat_log("disc band: %s: idle loop %d frames from %d of %d (off by %.3f)", name, idle_len, idle_st, n6, best);
                if (getenv("GHV_SHAPELOG")) {
                    int pel = BONE(s, "bone_pelvis"), an = BONE(s, "bone_ankle_l"), rt = 0;
                    BPose q;
                    pose_bind(&q, s);
                    pose_world(&q);
                    fprintf(stderr, "pelvis %s: bind local %.3f %.3f %.3f world y %.3f ankle y %.3f\n", name, s->t[pel][0], s->t[pel][1], s->t[pel][2], q.wt[pel][1], an >= 0 ? q.wt[an][1] : -9);
                    pose_clip(&q, &cl[6], (float)idle_st, false);
                    pose_world(&q);
                    fprintf(stderr, "pelvis %s: idle world y %.3f ankle y %.3f (parent %d)\n", name, q.wt[pel][1], an >= 0 ? q.wt[an][1] : -9, s->parent[pel]);
                    (void)rt;
                }
            }
            pose_clip(&p, &cl[6], (float)idle_st + (float)(k * idle_len) / 8, false);
            reach(&p, s, "bone_ik_hand_slave_");
            pose_skin(&p, mats[48 + k]);
            pose_bind(&p, s);
            pose_clip(&p, &cl[7], (float)(k * (n7 > 1 ? n7 - 1 : 0) / 7), false);
            reach(&p, s, "bone_ik_hand_slave_");
            pose_skin(&p, mats[56 + k]);
        }
        // the grooves World Tour's drummer keeps time with, a bar each in 32 steps from where its loop closes on
        // itself: the hi-hat's (64-95) and the ride's (96-127). The game plays them on the song's beat while the
        // part keeps time on that cymbal (the strokes above only for the crashes, toms and fills): stroke by stroke,
        // his body never moved, only an arm came down on each note
        // then the crash's, the tom's and the floor tom's (128-223): a stretch on those was stroke by stroke, one arm
        // coming down and the other dead at her knee (the user: "she did not drum correctly")
        static const int groove[5] = {1, 5, 3, 2, 4};
        for (int g = 0; g < 5; g++) {
            int st = loop_start(&cl[groove[g]], s, span), shift = snare_shift(s, &cl[groove[g]], st, span);
            for (int k = 0; k < 32; k++) {
                pose_bind(&p, s);
                pose_clip(&p, &cl[groove[g]], (float)st + fmodf((float)k * span / 32 + shift + span, (float)span), false);
                reach(&p, s, "bone_ik_hand_slave_");
                pose_skin(&p, mats[64 + g * 32 + k]);
            }
        }
        // his rig, for the game to pose a song's own performance on (song/drums.txt)
        static const float dfz[4][3];
        static const float doff[3];
        drum_grip = false;
        rig_write(dir, name, s, dfz, doff, -1, female, perm, perm_n, "", "");
    }
    char path[700];
    snprintf(path, sizeof(path), "%s%s.b3d", dir, name);
    ok = ok && write_b3d(path, &outs, mats, nf, s, kit, &lay);
    if (ok) {
        char fdir[700], fpath[760];
        snprintf(fdir, sizeof(fdir), "%sfar/", dir);
        dl_mkdirs(fdir);
        snprintf(fpath, sizeof(fpath), "%s%s.b3d", fdir, name);
        int kept = 0;
        if (write_far(fpath, &outs, 0.05f, &kept))
            plat_log("disc band: %s far body %d vertices", name, kept);
    }
    free(lay.m);
    int verts = 0;
    for (int i = 0; i < outs.n; i++) {
        verts += outs.p[i].vc;
        free(outs.p[i].v);
        free(outs.p[i].idx);
    }
    free(mats);
    for (int i = 0; i < NCLIP; i++)
        clip_free(&cl[i]);
    btex_clear();
    plat_log("disc band: %s %s (%d parts, %d vertices)", name, ok ? "made" : "not made", outs.n, verts);
    return ok;
}

const char * disc_band_dir(void)
{
    // found once, kept (it opened band.txt to see, each time it was asked - 200 times in a second of menus, for every
    // texture of a rocker, each an open on the Vita's SD card); not found, looked for again at most every 5 s (an
    // import making it)
    static char dir[600], found[600];
    static double last_miss = -100;
    if (band_dir_stale)
        found[0] = 0, last_miss = -100, band_dir_stale = false;
    if (found[0])
        return found;
    double now = plat_now_us() / 1e6;
    if (now - last_miss < 5)
        return NULL;
    // data is a player's own import; assets is the World Tour bake shipped in the release. Both are real.
    const char * dirs[2] = { plat_data_dir(), plat_asset_dir() };
    for (int i = 0; i < 2; i++) {
        snprintf(dir, sizeof(dir), "%sdisc/band3d/", dirs[i]);
        char done[700];
        snprintf(done, sizeof(done), "%sband.txt", dir);
#ifdef __EMSCRIPTEN__
        plat_wait_asset(done);  // the page's World Tour band pack: fetch it before looking
#endif
        FILE * f = fopen(done, "r");
        if (f) {
            fclose(f);
            snprintf(found, sizeof(found), "%s", dir);
            return found;
        }
    }
    last_miss = now;
    return NULL;
}

// World Tour's rockers from the disc: true when every one was made
static bool disc_band_import(Disc * d, void (*progress)(float done, const char * what))
{
    char dir[600];
    snprintf(dir, sizeof(dir), "%sdisc/band3d/", plat_data_dir());
    dl_mkdirs(dir);
    if (progress)
        progress(0, "IMPORTING WORLD TOUR'S BAND");
    bool ready = qbank_load(d);
#ifndef __vita__
    if (getenv("GHV_ANIMSET") && ready) {
        // tests: a qb section (an anim set's struct) printed, by its key in hex, and paks named by their keys
        char * keys = strdup(getenv("GHV_ANIMSET"));
        for (char * t = strtok(keys, " ,"); t; t = strtok(NULL, " ,")) {
            uint32_t k = (uint32_t)strtoul(t, NULL, 16);
            fprintf(stderr, "== section %08x\n", k);
            qv_dump(qv_section(k), 1);
        }
        free(keys);
        qbank_free();
        return false;
    }
#endif
    static BSke ske[4];         // male, female, and their drummers'
    uint32_t gk = 0, gb = 0, gkn = 0, gbn = 0, pn = 0;
    uint8_t * gku = ready ? disc_unpacked(d, "DATA/COMPRESSED/ZONES/global.pak.xen", &gkn) : NULL;
    uint8_t * gbu = ready ? disc_unpacked(d, "DATA/COMPRESSED/ZONES/global.pab.xen", &gbn) : NULL;
    (void)gk, (void)gb;
    // the skeletons: ZONES/global's pak header, then its pab
    bool skel = false;
    if (gku && gbu && gkn >= 32) {
        uint32_t lo = gkn;
        for (uint32_t o = 0; o + 32 <= gkn && be32(gku + o) != qb(".last"); o += 32) {
            uint32_t at = o + be32(gku + o + 4);
            lo = at < lo ? at : lo;
        }
        uint8_t * g = malloc(lo + gbn);
        if (g) {
            memcpy(g, gku, lo);
            memcpy(g + lo, gbu, gbn);
            uint32_t gn = lo + gbn, tske = qb(".ske");
            static const char * const sk[4] = {"GH_Rocker_Male_original", "GH_Rocker_Female_original", "GH_Rocker_Male_Drummer",
                                               "GH_Rocker_Female_Drummer"};
            bool got[4] = {false, false, false, false};
            for (uint32_t o = 0; o + 32 <= gn && be32(g + o) != qb(".last"); o += 32) {
                uint32_t full = be32(g + o + 16), at = o + be32(g + o + 4), n = be32(g + o + 8);
                if (be32(g + o) != tske || at + n > gn)
                    continue;
                for (int k = 0; k < 4; k++)
                    if (full == qb(sk[k]))
                        got[k] = ske_parse(g + at, n, &ske[k]);
                if (full == qb("gh3_ped"))
                    ske_parse(g + at, n, &cr_ske);      // (the crowd's)
                if (own_ske.n < OWN_SKE) {
                    BSke * x = malloc(sizeof(BSke));
                    if (x && ske_parse(g + at, n, x) && x->n >= 100) {
                        own_ske.key[own_ske.n] = full;
                        own_ske.s[own_ske.n++] = x;
                    } else
                        free(x);
                }
            }
            skel = got[0] && got[1];
            free(g);
        }
    }
    free(gku);
    free(gbu);
    uint8_t * perm = ready && skel ? pak_load(d, "perm_anims", &pn) : NULL;
    static const char * const raw[] = {"cas_basspak", "cas_basspak_finishes_0", "cas_basspak_finishes_1", "cas_basspak_finishes_2",
                                       "cas_basspak_nh", "cas_drumspak", "cas_female_accpak", "cas_female_bodypak", "cas_female_legspak",
                                       "cas_female_shoespak", "cas_female_torsopak", "cas_full_parts", "cas_guitarpak",
                                       "cas_guitarpak_finishes_0", "cas_guitarpak_finishes_1", "cas_guitarpak_finishes_2", "cas_guitarpak_nh",
                                       "cas_male_accpak", "cas_male_bodypak", "cas_male_legspak", "cas_male_shoespak", "cas_male_torsopak",
                                       "cas_preset_texswaps", "cas_vocalspak"};
    if (perm)
        roster_build();
    pngs_clear();
    int made = 0, want = nband_who;
    if (perm) {
        for (size_t i = 0; i < sizeof(raw) / sizeof(raw[0]); i++) {
            char path[200];
            snprintf(path, sizeof(path), "DATA/PAK/CAS/%s.pak.xen", raw[i]);
            bidx_raw(d, path);
        }
        bidx_mem(d, "DATA/COMPRESSED/PAK/cas_globalpak.pak.xen");
        bidx_mem(d, "DATA/COMPRESSED/PAK/cas_acc_bones.pak.xen");     // (each hair's and accessory's own bones)
        btex_globals(d);
        FILE * list = NULL;
        char lp[700];
        snprintf(lp, sizeof(lp), "%sband.txt.tmp", dir);
        list = fopen(lp, "w");
        highways_import(d);
        {
            char sd[700];
            snprintf(sd, sizeof(sd), "%ssong/", dir);
            dl_remove_tree(sd);
            snprintf(band_song_dir, sizeof(band_song_dir), "%s", dir);
        }
        song_anims_read(d);                 // (each song's own guitar and bass loops: their clips, and a rig per rocker;
        song_clips_write(d, dir);           // the band's moments' clips cut, as it reads them)
        ends_write(d, NULL);
        for (int i = 0; i < want; i++) {
            char what[96];
            snprintf(what, sizeof(what), "IMPORTING WORLD TOUR'S BAND  %d / %d", i + 1, want);
            if (progress)
                progress((float)i / (float)want, what);
#ifndef __vita__
            if (getenv("GHV_BANDONLY")) {
                // tests: only these rockers ("drummer_pandora ..."): the rest left as they are
                static const char * const rn[4] = {"drummer", "vocalist", "guitarist", "bassist"};
                char full[40];
                snprintf(full, sizeof(full), "%s_%s", rn[band_who[i].role & 3], band_who[i].nick);
                if (!strstr(getenv("GHV_BANDONLY"), full))
                    continue;
            }
#endif
            if (build_rocker(d, &band_who[i], dir, ske, perm, pn)) {
                static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
                if (list)
                    fprintf(list, "%s_%s\n", roles[band_who[i].role], band_who[i].nick);
                made++;
            }
        }
        if (list) {
            fclose(list);
            char fin[700];
            snprintf(fin, sizeof(fin), "%sband.txt", dir);
            if (made) {
                remove(fin);            // (Windows won't rename over a file)
                rename(lp, fin);
                // the pictures an older import wrote that no model names now (each picture is one file now)
                DIR * dd = opendir(dir);
                struct dirent * de;
                while (dd && (de = readdir(dd))) {
                    size_t ln = strlen(de->d_name);
                    if (ln < 5 || ln > 36 || strcmp(de->d_name + ln - 4, ".png") || strncmp(de->d_name, "wt_", 3))
                        continue;
                    bool used = false;
                    for (int k = 0; k < pngs.n && !used; k++)
                        used = strlen(pngs.name[k]) == ln - 4 && !strncmp(pngs.name[k], de->d_name, ln - 4);
                    if (!used) {
                        char old[800];
                        snprintf(old, sizeof(old), "%s%s", dir, de->d_name);
                        remove(old);
                    }
                }
                if (dd)
                    closedir(dd);
            }
            else
                remove(lp);
        }
    }
    free(perm);
    own_ske_free();
    pngs_clear();
    bidx_free();
    btex_clear();
    free(btex.glob);
    free(btex.glob_buf);
    btex.glob = NULL, btex.glob_buf = NULL, btex.nglob = 0;
    write_songshows(d);
    {
        char vdir[600];
        snprintf(vdir, sizeof(vdir), "%sdisc/venue3d/", plat_data_dir());
        write_crowds(d, vdir);
    }
    qbank_free();
    plat_log("disc band: %d of %d rockers", made, want);
    // (most of them is the band: the image isn't kept, and imported again every start, for one that won't come)
    return made >= want - 2;
}

// ------------------------------------------------------------------------------------------ the venue's cameras
// World Tour's camera director's shots, as its zone scripts list them (`z_<zone>_cameras<suffix>` arrays): every
// shot, world-placed ones included, each with its name, type, motion script (CameraCuts_TwoCam's two ends,
// CameraCuts_HandCam's one), depth of field and flags. Written as <zone>.cam2 (text):
//   A <suffix>                                    an array ("-" the main one)
//   S <name> <type> <control> <dof> <flags> <orbit degrees> <cameras>     flags: 1 crowdoff, 2 UseHandCam,
//                                         4 handcamcloseup, 8 UseHandCamSmooth, 16 << member: a single shot's player
//   C <who> ex ey ez fx fy fz ux uy uz hfov look bone sox soy             who: -1 the world, else the member it's
//      locked to (its eye/axes already carried into the stage's); look: the member it keeps framed (-1 none); bone:
//      0 head, 1 chest, 2 neck, 3 pelvis
static QV zone_section(const DEntry * e, int ne, uint32_t key)
{
    QV r = {0};
    uint32_t tqb = qb(".qb");
    for (int i = 0; i < ne; i++) {
        if (e[i].type != tqb)
            continue;
        const uint8_t * D = e[i].data;
        for (uint32_t o = 28; o + 20 <= e[i].size; o += 4)
            if ((be32(D + o) & 0xFFFF00FFu) == 0x00200000u && be32(D + o + 4) == key) {
                r.d = D, r.n = e[i].size, r.t = (uint8_t)(be32(D + o) >> 8), r.v = be32(D + o + 12);
                return r;
            }
    }
    return r;
}

static const char * key_name(uint32_t k, const char * const * names, int n)
{
    for (int i = 0; i < n; i++)
        if (qb(names[i]) == k)
            return names[i];
    return NULL;
}

static bool cam2_vec(QV v, float * out, int n)
{
    if ((v.t != 0x06 && v.t != 0x05) || v.v + 4 + 4 * (uint32_t)n > v.n)
        return false;
    for (int a = 0; a < n; a++)
        out[a] = bef(v.d + v.v + 4 + 4 * a);
    return true;
}

static bool cam2_one(char * out, size_t cap, QV c, float marks[4][3], float angles[4][3])
{
    static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    uint32_t lock = qv_key(qv_get(c, "lockto")), look = qv_key(qv_get(c, "lookat")), bone = qv_key(qv_get(c, "lookatbone"));
    float P[3], Q[3], so[2] = {0, 0};
    if (!cam2_vec(qv_get(c, "pos"), P, 3) || !cam2_vec(qv_get(c, "quat"), Q, 3))
        return false;
    if (qv_get(c, "locktobone").t)
        return false;                   // (a bone of the song's own mocap: World Tour's songs only)
    float fov = qv_num(qv_get(c, "fov"), 72);
    cam2_vec(qv_get(c, "screenoffset"), so, 2);
    int who = lock == qb("world") ? -1 : -2, lk = -1;
    for (int r = 0; r < 4; r++) {
        who = lock == qb(roles[r]) ? r : who;
        lk = look == qb(roles[r]) ? r : lk;
    }
    if (who == -2 || fov < 2 || fov > 150)
        return false;
    int bn = bone == qb("bone_head") ? 0 : bone == qb("bone_neck") ? 2 : bone == qb("bone_pelvis") ? 3 : 1;
    float frame[4] = {0, 0, 0, 1}, cam[4], both[4], eye[3], fwd[3], up[3];
    float w2 = 1 - Q[0] * Q[0] - Q[1] * Q[1] - Q[2] * Q[2];
    cam[0] = Q[0], cam[1] = Q[1], cam[2] = Q[2], cam[3] = w2 > 0 ? sqrtf(w2) : 0;
    if (who >= 0) {
        angles_quat(angles[who], frame);
        qrot(frame, P, eye);
        for (int a = 0; a < 3; a++)
            eye[a] += marks[who][a];
    } else
        memcpy(eye, P, sizeof(eye));
    qmul(frame, cam, both);
    static const float z[3] = {0, 0, 1}, y[3] = {0, 1, 0};
    qrot(both, z, fwd);
    qrot(both, y, up);
    size_t at = strlen(out);
    snprintf(out + at, cap - at, "C %d %.4f %.4f %.4f %.5f %.5f %.5f %.5f %.5f %.5f %.2f %d %d %.4f %.4f\n", who, eye[0], eye[1], eye[2],
            fwd[0], fwd[1], fwd[2], up[0], up[1], up[2], fov, lk, bn, so[0], so[1]);
    return true;
}

static int write_cameras2(const char * path, const char * zone, const DEntry * e, int ne, float marks[4][3],
                          float angles[4][3])
{
    static const char * const suffix[] = {"", "_moments", "_guitarist", "_singer", "_bassist", "_drummer", "_solo",
                                          "_single", "_special", "_audience", "_zoom", "_spotlight", "_intro",
                                          "_fastintro", "_win", "_lose", "_encore", "_preencore", "_headtohead",
                                          "_no_band", "_good", "_normal", "_poor", "_2p", "_closeups"};
    static const char * const controls[] = {"CameraCuts_StaticCamControl", "CameraCuts_TwoCam", "CameraCuts_HandCam",
                                            "CameraCuts_Orbit", "CameraCuts_OrbitAndMorphTwoCam", "CameraCuts_Pan",
                                            "CameraCuts_HandCamZoom2", "CameraCuts_QuickZoom", "CameraCuts_ThreePos",
                                            "CameraCuts_FourPos", "CameraCuts_SpecialStepMove", "CameraCuts_SplineMorph",
                                            "CameraCuts_Encore"};
    FILE * f = fopen(path, "w");
    if (!f)
        return 0;
    int count = 0;
    char name[96];
    for (size_t s = 0; s < sizeof(suffix) / sizeof(suffix[0]); s++) {
        snprintf(name, sizeof(name), "z_%s_cameras%s", zone, suffix[s]);
        QV a = zone_section(e, ne, qb(name));
        int n = qv_count(a);
        if (!n)
            continue;
        fprintf(f, "A %s\n", suffix[s][0] ? suffix[s] + 1 : "-");
        for (int i = 0; i < n; i++) {
            QV sh = qv_at(a, i), pr = qv_get(sh, "params");
            QV c1 = qv_get(pr, "cam1"), c2 = qv_get(pr, "cam2");
            const char * ctl = key_name(qv_key(qv_get(sh, "controlscript")), controls, (int)(sizeof(controls) / sizeof(controls[0])));
            int flags = (qv_flag(sh, "crowdoff") || qv_flag(pr, "crowdoff") ? 1 : 0) | (qv_flag(pr, "UseHandCam") ? 2 : 0) |
                        (qv_flag(pr, "handcamcloseup") ? 4 : 0) | (qv_flag(pr, "UseHandCamSmooth") ? 8 : 0);
            // the shot's name and type as text from the debug names would need dbg.pak: their keys do
            uint32_t nk = qv_key(qv_get(sh, "name")), tk = qv_key(qv_get(sh, "type")), dk = qv_key(qv_get(sh, "dof"));
            if (!dk)
                dk = qv_key(qv_get(pr, "dof"));
            // a "single" shot's player (World Tour shows the one of the player's instrument)
            static const char * const roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
            uint32_t sp = qv_key(qv_get(sh, "singleplayer"));
            for (int r = 0; sp && r < 4; r++)
                if (sp == qb(roles[r]))
                    flags |= 16 << r;
            QV cams[2];
            int nc = 0;
            if (c1.t == 0x0A) {
                cams[nc++] = c1;
                if (c2.t == 0x0A)
                    cams[nc++] = c2;
            } else
                cams[nc++] = pr.t == 0x0A ? pr : sh;
            // the camera lines first, kept only if all are good
            char buf[512] = {0};
            int good = 0;
            for (int k = 0; k < nc; k++)
                good += cam2_one(buf, sizeof(buf), cams[k], marks, angles);
            if (good == nc && nc) {
                fprintf(f, "S %08x %08x %s %08x %d %.2f %d\n%s", nk, tk, ctl ? ctl : "-", dk, flags,
                        qv_num(qv_get(pr, "orbitangle"), qv_num(qv_get(sh, "orbitangle"), 0)), nc, buf);
                count++;
            }
        }
    }
    fclose(f);
    return count;
}

// ------------------------------------------------------------------------------------------- the venue's lightshow
// World Tour's light rig, as its zone files have it: the lights (z_<zone>_lfx's LevelLight nodes), the housings that
// throw the beams (its gameobjects with a lightvolumetype), the snapshots (z_<zone>_snp: per light a colour, intensity
// and falloff; per housing where it stands, where it points, its cone and the beam's colour and density), the moods'
// snapshots by how well the band plays (z_<zone>_lightshow_mapping) and its colour overrides. Written as <zone>.lsh:
//   L <key> <type: 0 point, 1 spot, 2 ambient, 3 dir> <vertexlight> px py pz dx dy dz
//   H <key> <volume: 0 none, 1 2d, 2 2d soft edge, 3 3d> px py pz
//   C <colour> r g b                      (LightShow_OverrideColor's colours)
//   P <colour|off> <snapshot>             (the spotlights' snapshots)
//   M <mood> <0 poor, 1 medium, 2 good> <processor|-> <snapshot>...
//   S <snapshot>, then its lines: l <light> r g b intensity attenstart attenend hotspot field
//                                 h <housing> px py pz qx qy qz startradius endradius range vr vg vb density
// (a beam shines along its quat's -z)
static QV zone_section_t(const DEntry * e, int ne, uint32_t key, uint32_t type)
{
    QV r = {0};
    for (int i = 0; i < ne; i++) {
        if (e[i].type != type)
            continue;
        const uint8_t * D = e[i].data;
        for (uint32_t o = 28; o + 20 <= e[i].size; o += 4)
            if ((be32(D + o) & 0xFFFF00FFu) == 0x00200000u && be32(D + o + 4) == key) {
                r.d = D, r.n = e[i].size, r.t = (uint8_t)(be32(D + o) >> 8), r.v = be32(D + o + 12);
                return r;
            }
    }
    return r;
}

static int write_lightshow(const char * path, const char * zone, const DEntry * e, int ne)
{
    char nm[96];
    snprintf(nm, sizeof(nm), "z_%s_lfx_NodeArray", zone);
    QV nodes = zone_section_t(e, ne, qb(nm), qb(".nqb"));
    snprintf(nm, sizeof(nm), "z_%s_snapshots", zone);
    QV snaps = zone_section(e, ne, qb(nm));
    snprintf(nm, sizeof(nm), "z_%s_snapshot_names", zone);
    QV names = zone_section(e, ne, qb(nm));
    snprintf(nm, sizeof(nm), "z_%s_lightshow_mapping", zone);
    QV map = zone_section(e, ne, qb(nm));
    if (!qv_count(nodes) || snaps.t != 0x0A || !qv_count(names))
        return 0;
    FILE * f = fopen(path, "w");
    if (!f)
        return 0;
    enum { NL = 256, NH = 256 };
    static uint32_t lk[NL], hk[NH];
    int nl = 0, nh = 0;
    static const char * const vtypes[] = {"none", "volume2d", "volume2dsoftedge", "volume3d"};
    for (int i = 0; i < qv_count(nodes); i++) {
        QV n = qv_at(nodes, i);
        uint32_t key = qv_key(qv_get(n, "name")), cls = qv_key(qv_get(n, "class")), type = qv_key(qv_get(n, "type"));
        float pos[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1};
        cam2_vec(qv_get(n, "pos"), pos, 3);
        if (cls == qb("levellight") && nl < NL) {
            int t = type == qb("spot") ? 1 : type == qb("ambient") ? 2 : type == qb("dir") ? 3 : 0;
            QV rq = qv_get(n, "rotationquat");
            for (int a = 0; a < 4 && qv_count(rq) == 4; a++)
                q[a] = qv_num(qv_at(rq, a), a == 3);
            float d[3];
            static const float down[3] = {0, -1, 0};
            qrot(q, down, d);
            fprintf(f, "L %08x %d %d %.4f %.4f %.4f %.4f %.4f %.4f\n", key, t, qv_flag(n, "vertexlight") ? 1 : 0, pos[0], pos[1],
                    pos[2], d[0], d[1], d[2]);
            lk[nl++] = key;
        } else if (cls == qb("gameobject") && nh < NH) {
            uint32_t vt = qv_key(qv_get(n, "lightvolumetype"));
            int v = 0;
            for (int k = 0; k < 4; k++)
                if (vt == qb(vtypes[k]))
                    v = k;
            if (!vt)
                continue;           // (not a light's housing)
            fprintf(f, "H %08x %d %.4f %.4f %.4f\n", key, v, pos[0], pos[1], pos[2]);
            hk[nh++] = key;
        }
    }
    QV co = qv_get(map, "color_overrides");
    static const char * const cols[] = {"red", "orange", "yellow", "green", "blue", "purple", "magenta", "white", "off"};
    for (int c = 0; c < 8; c++) {
        float v[3];
        if (cam2_vec(qv_get(co, cols[c]), v, 3))
            fprintf(f, "C %s %.0f %.0f %.0f\n", cols[c], v[0], v[1], v[2]);
    }
    QV sp = qv_get(map, "spotlight_snapshots");
    for (int c = 0; c < 9; c++)
        if (qv_key(qv_get(sp, cols[c])))
            fprintf(f, "P %s %08x\n", cols[c], qv_key(qv_get(sp, cols[c])));
    static const char * const moods[] = {"intro", "blackout", "flare", "strobe", "wash", "prelude", "exposition", "risingAction",
                                         "tension", "climax", "fallingAction", "resolution", "pyro", "silhouette"};
    static const char * const qual[3] = {"poor", "medium", "good"};
    for (size_t m = 0; m < sizeof(moods) / sizeof(moods[0]); m++) {
        QV mv = qv_get(map, moods[m]);
        for (int k = 0; k < 3 && mv.t == 0x0A; k++) {
            QV qv = qv_get(mv, qual[k]);
            if (qv.t != 0x0A)
                continue;
            uint32_t proc = qv_key(qv_get(qv, "processor"));
            QV list = qv_get(qv, "snapshots");
            if (list.t != 0x0C)
                list = zone_section(e, ne, qv_key(list));      // (a global array of them, by name)
            fprintf(f, "M %s %d %s", moods[m], k, proc == qb("Poor_Generic") ? "poor" : proc == qb("Blackout_Generic") ? "blackout"
                                                   : proc == qb("Flare_Generic") ? "flare" : proc == qb("Strobe_Generic") ? "strobe" : "-");
            for (int i = 0; i < qv_count(list); i++)
                fprintf(f, " %08x", qv_key(qv_at(list, i)));
            fprintf(f, "\n");
        }
    }
    int count = 0;
    uint32_t it = 0, skey;
    QV sv;
    while (qv_member(snaps, &it, &skey, &sv)) {
        if (sv.t != 0x0C)
            continue;
        // its name as the zone lists it (the moods name them by key)
        const char * sname = NULL;
        for (int i = 0; i < qv_count(names) && !sname; i++) {
            const char * c = qv_str(qv_at(names, i));
            if (c && qb(c) == skey)
                sname = c;
        }
        fprintf(f, "S %08x %s\n", skey, sname ? sname : "-");
        for (int i = 0; i < qv_count(sv); i++) {
            QV x = qv_at(sv, i);
            uint32_t l = qv_key(qv_get(x, "lightchecksum")), h = qv_key(qv_get(x, "housingchecksum"));
            int li = -1, hi = -1;
            for (int k = 0; l && k < nl && li < 0; k++)
                if (lk[k] == l)
                    li = k;
            for (int k = 0; h && k < nh && hi < 0; k++)
                if (hk[k] == h)
                    hi = k;
            if (li >= 0)
                fprintf(f, "l %d %.0f %.0f %.0f %.4f %.3f %.3f %.2f %.2f\n", li, qv_num(qv_get(x, "r"), 255), qv_num(qv_get(x, "g"), 255),
                        qv_num(qv_get(x, "b"), 255), qv_num(qv_get(x, "intensity"), 1), qv_num(qv_get(x, "attenstart"), 5),
                        qv_num(qv_get(x, "attenend"), 10), qv_num(qv_get(x, "hotspot"), 45), qv_num(qv_get(x, "field"), 45));
            else if (hi >= 0) {
                float pos[3] = {0, 0, 0}, q[3] = {0, 0, 0};
                cam2_vec(qv_get(x, "pos"), pos, 3);
                cam2_vec(qv_get(x, "quat"), q, 3);
                fprintf(f, "h %d %.4f %.4f %.4f %.5f %.5f %.5f %.3f %.3f %.3f %.0f %.0f %.0f %.4f\n", hi, pos[0], pos[1], pos[2], q[0], q[1],
                        q[2], qv_num(qv_get(x, "startradius"), 0), qv_num(qv_get(x, "endradius"), 1), qv_num(qv_get(x, "range"), 8),
                        qv_num(qv_get(x, "volumecolorred"), 255), qv_num(qv_get(x, "volumecolorgreen"), 255),
                        qv_num(qv_get(x, "volumecolorblue"), 255), qv_num(qv_get(x, "volumedensity"), 0.5f));
            }
        }
        count++;
    }
    fclose(f);
    return count;
}

// ------------------------------------------------------------------------------------------ the songs' own shows
// World Tour's songs carry their own lightshow and camera cuts (<song>_lightshow_notes, <song>_cameras_notes in their
// song paks: time ms, then a note packed as velocity << 24 | note << 16 | length ms). Written per song as
// disc/songshow/<name>.lsn, with its title and artist from the disc's strings, for a chart of the same song to play:
//   T <title>  /  A <artist>  /  l <ms> <note> <len>  /  c <ms> <note> <len>
static int songshow_strings(Disc * d, const uint32_t * want, int nwant, char (*out)[96])
{
    uint32_t n = 0;
    uint8_t * q = disc_unpacked(d, "DATA/COMPRESSED/PAK/qs.pak.xen", &n);
    if (!q)
        return 0;
    int got = 0;
    // its strings are UTF-16 lines: <key hex> "\L<text>"
    for (uint32_t o = 0; o + 24 < n; o += 2) {
        if (!(o == 0 || (q[o - 2] == '\n' && q[o - 1] == 0)))
            continue;
        uint32_t key = 0;
        int k = 0;
        for (; k < 8; k++) {
            int c = q[o + 2 * k];
            if (q[o + 2 * k + 1])
                break;
            int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (v < 0)
                break;
            key = key << 4 | (uint32_t)v;
        }
        if (k != 8)
            continue;
        int w = -1;
        for (int i = 0; i < nwant && w < 0; i++)
            if (want[i] == key && !out[i][0])
                w = i;
        if (w < 0)
            continue;
        uint32_t p = o + 16;
        while (p + 1 < n && !(q[p] == '"' && !q[p + 1]))
            p += 2;
        p += 2;
        if (p + 3 < n && q[p] == '\\' && q[p + 2] == 'L')
            p += 4;
        int len = 0;
        while (p + 1 < n && !(q[p] == '"' && !q[p + 1]) && !(q[p] == '\n' && !q[p + 1]) && len < 94) {
            unsigned c = q[p] | q[p + 1] << 8;
            if (c < 0x80)
                out[w][len++] = (char)c;
            else if (c < 0x800 && len < 93)
                out[w][len++] = (char)(0xC0 | c >> 6), out[w][len++] = (char)(0x80 | (c & 63));
            p += 2;
        }
        out[w][len] = 0;
        got++;
    }
    free(q);
    return got;
}

static int songshow_notes(const DEntry * e, int ne, const char * key, FILE * f, char kind)
{
    QV a = zone_section(e, ne, qb(key));
    if (a.t != 0x0C || a.v + 12 > a.n)
        return 0;
    uint32_t at = be32(a.d + a.v), cnt = be32(a.d + a.v + 4), first = be32(a.d + a.v + 8);
    if (((at >> 8) & 0xFF) != 0x01 || cnt < 2 || first + 4 * cnt > a.n)
        return 0;
    for (uint32_t i = 0; i + 1 < cnt; i += 2) {
        uint32_t t = be32(a.d + first + 4 * i), v = be32(a.d + first + 4 * i + 4);
        fprintf(f, "%c %u %u %u\n", kind, t, (v >> 16) & 0xFF, v & 0xFFFF);
    }
    return (int)cnt / 2;
}

static void write_songshows(Disc * d)
{
    QV list = qv_section(qb("gh_songlist")), props = qv_section(qb("permanent_songlist_props"));
    int n = qv_count(list);
    if (n <= 0 || props.t != 0x0A)
        return;
    if (n > 256)
        n = 256;
    static uint32_t want[512];
    static char text[512][96];
    static char names[256][48];
    memset(text, 0, sizeof(text));
    for (int i = 0; i < n; i++) {
        uint32_t k = qv_key(qv_at(list, i));
        QV s = {0}, v;
        uint32_t it = 0, mk;
        while (qv_member(props, &it, &mk, &v))
            if (mk == k) {
                s = v;
                break;
            }
        const char * nm = qv_str(qv_get(s, "name"));
        snprintf(names[i], sizeof(names[i]), "%s", nm ? nm : "");
        want[2 * i] = qv_key(qv_get(s, "title"));
        want[2 * i + 1] = qv_key(qv_get(s, "artist"));
    }
    songshow_strings(d, want, 2 * n, text);
    char dir[600];
    snprintf(dir, sizeof(dir), "%sdisc/songshow/", plat_data_dir());
    dl_mkdirs(dir);
    int made = 0;
    char ipath[700];
    snprintf(ipath, sizeof(ipath), "%sindex.txt", dir);
    FILE * index = fopen(ipath, "w");
    for (int i = 0; i < n; i++) {
        if (!names[i][0])
            continue;
        char low[48], path[700];
        int k = 0;
        for (; names[i][k] && k < 47; k++)
            low[k] = (char)tolower((unsigned char)names[i][k]);
        low[k] = 0;
        snprintf(path, sizeof(path), "DATA/COMPRESSED/SONGS/%s_song.pak.xen", low);
        uint32_t size = 0;
        uint8_t * pak = disc_unpacked(d, path, &size);
        if (!pak)
            continue;
        enum { MAXE = 512 };
        DEntry * e = malloc(MAXE * sizeof(DEntry));
        int ne = e ? pak_entries(pak, size, e, MAXE) : 0;
        snprintf(path, sizeof(path), "%s%s.lsn", dir, low);
        FILE * f = fopen(path, "w");
        if (f) {
            fprintf(f, "T %s\nA %s\n", text[2 * i], text[2 * i + 1]);
            char key[96];
            snprintf(key, sizeof(key), "%s_lightshow_notes", low);
            int nl = songshow_notes(e, ne, key, f, 'l');
            snprintf(key, sizeof(key), "%s_cameras_notes", low);
            int nc = songshow_notes(e, ne, key, f, 'c');
            fclose(f);
            if (nl + nc) {
                made++;
                if (index)
                    fprintf(index, "%s.lsn\t%s\t%s\n", low, text[2 * i][0] ? text[2 * i] : names[i], text[2 * i + 1]);
            } else
                remove(path);
        }
        free(e);
        free(pak);
    }
    if (index)
        fclose(index);
    plat_log("disc: %d songs' own lightshows and camera cuts", made);
}

bool disc_ends_there(void)
{
    char path[800];
    snprintf(path, sizeof(path), "%smoves/ends.txt", plat_data_dir());
    FILE * f = fopen(path, "r");
    if (f)
        fclose(f);
    return f != NULL;
}

bool disc_ends_import(const char * iso, void (*progress)(float done, const char * what))
{
    if (!disc_band_dir())
        return false;                       // (no band of the disc's here to do them)
    Disc d;
    const bool ok = disc_open(&d, iso) && ends_write(&d, progress) > 0;
    disc_close(&d);
    small_drop();
    return ok;
}
