// See gl_core.h: the game's OpenGL 1.1 and 2.1 on a card whose driver has only the core profile.
// What a PS5's driver is slow at decided how (its source: github.com/BlackBearRevived/ps5-opengl, src/gallium/ps5): a copy from or to the window itself is made by the processor, a pixel at a time, so the
// screen's a picture of our own that goes on the window as one plain triangle; writing into a buffer the card may still be reading waits for the card, so every write goes somewhere nobody's reading and says
// so (GL_MAP_UNSYNCHRONIZED_BIT), and two frames at most are under way; and a picture's only put together, or copied, by the card itself between two of GL_RGBA8 with one size and no smaller ones
#ifdef GHV_CORE
#define GL_CORE_ITSELF
#include "gl_core.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "plat.h"

enum { POS, UV, COL, ATTRS, WHICH = ATTRS };
enum { QUADS = 16384 };                 // (as many as 16 bit corner numbers reach)
enum { RINGS = 3 };                     // a frame's own corners: this frame's, and the two before it that the card may be drawing from
enum { COPIES = 4 };                    // a buffer written again as the game goes (a pose): as many places, one after the other
enum { NAMES = 1 << 16 };

typedef struct { GLuint b; const uint8_t * p; int stride; bool on; } Attr;

static struct {
    bool ready;
    GLuint prog[4], show;               // (1: the alpha test, 2: one colour, the picture for its shape only)
    GLint u_m[4], u_k[4], u_r[4], u_part;
    int now;                            // ours in use (-1: none)
    GLuint user;                        // the game's own program (0: ours)
    float set_m[4][16], set_k[4][4], set_r[4];
    bool has[4];

    bool shape, test;
    float ref;
    bool on[6];                         // (what's switched on: `switches`)
    bool dark;                          // (nothing written to the picture: glColorMask)

    float proj[16], model[16], tex[4];  // (the texture's matrix: how much of each, and from where)
    float mvp[16];
    bool mvp_old;
    GLenum mode;

    GLuint bound[2];                    // the pictures, a unit each
    int unit;
    GLuint array, index;                // the buffers asked for
    Attr a[ATTRS];
    float colour[4], said[4];

    GLuint wipe, wipe_vao;              // the triangle that wipes (gcClear), its colour, and what it has to put back
    GLint u_wipe;
    float wiped[4], paper[4];
    bool shallow;                       // (depth's not written: glDepthMask)
    GLenum nearer;                      // (glDepthFunc)

    GLuint quad_idx;
    int ring;
    GLsync end[RINGS];
} W;

// many pictures in one draw (gc_many)
enum { MANY = 32 };
static struct {
    int n;                              // how many the card takes at once (0: it doesn't)
    GLuint prog[4];                     // (1: the alpha test, 2: for gc_quads, what's laid over and what's added on at once)
    GLint u_m[4], u_k[4], u_from[4], u_r[4];
    float set_m[4][16], set_k[4][4], set_r[4];
    int set_from[4];
    bool has[4];
    GLuint at[MANY];                    // the picture each unit has (the first two are W.bound's)
} M;

static const GLenum switches[6] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_POLYGON_OFFSET_FILL, GL_SAMPLE_ALPHA_TO_COVERAGE};

// the screen: what's drawn into (anti-aliased, or the picture itself), and the picture it comes to
static struct { int w, h, samples; GLuint fb, tex, ms, colour, depth; bool window; } S;
static GLuint fb_draw, fb_read;         // the ones in use (the driver's names)

// ------------------------------------------------------------------------------------ what the corners are read from

static uint32_t kept_size[NAMES];       // a buffer written again: how big one of its copies is (0: it isn't one)
static uint8_t kept_at[NAMES];          // and which of them's in use

typedef struct { uint32_t key[9]; GLuint vao; } Vao;    // (the ninth: which picture each corner has, for many at once)
enum { VAOS = 16384 };
static Vao vao[VAOS];
static int vao_n;
static GLuint vao_now, vao_loose;       // the one in use; the one whose places are set for each draw
static bool foreign;                    // (one of the game's own is)
static GLuint real_array;
static struct { GLuint b; uint32_t at; int stride; bool on; } loose[ATTRS];
static GLuint loose_idx;

static void use_vao(GLuint v)
{
    if (v != vao_now)
        glBindVertexArray(v), vao_now = v;
}

static void bind_array(GLuint b)
{
    if (b != real_array)
        glBindBuffer(GL_ARRAY_BUFFER, b), real_array = b;
}

static void bind_index(GLuint b)        // (belongs to the object in use: only ever the loose one's)
{
    if (b != loose_idx)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b), loose_idx = b;
}

static void point(int i, uint32_t at, int stride)
{
    if (i == COL)
        glVertexAttribPointer(COL, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void *)(uintptr_t)at);
    else
        glVertexAttribPointer((GLuint)i, i == POS ? 3 : 2, GL_FLOAT, GL_FALSE, stride, (const void *)(uintptr_t)at);
}

static void loose_point(int i, GLuint b, uint32_t at, int stride)
{
    if (!loose[i].on)
        glEnableVertexAttribArray((GLuint)i), loose[i].on = true;
    if (loose[i].b == b && loose[i].at == at && loose[i].stride == stride)
        return;
    bind_array(b);
    point(i, at, stride);
    loose[i].b = b, loose[i].at = at, loose[i].stride = stride;
}

static uint32_t mix(const uint32_t k[9])
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 9; i++)
        h = (h ^ k[i]) * 16777619u, h ^= h >> 15;
    return h;
}

// the object for these places, made the first time; 0: no room for more (set by hand then)
static GLuint vao_for(const uint32_t k[9])
{
    uint32_t h = mix(k) & (VAOS - 1);
    for (int tries = 0; tries < 64; tries++, h = (h + 1) & (VAOS - 1)) {
        if (vao[h].vao && !memcmp(vao[h].key, k, sizeof(vao[h].key)))
            return vao[h].vao;
        if (vao[h].vao)
            continue;
        if (vao_n > VAOS / 2)
            return 0;
        GLuint v = 0;
        glGenVertexArrays(1, &v);
        if (!v)
            return 0;
        memcpy(vao[h].key, k, sizeof(vao[h].key));
        vao[h].vao = v, vao_n++;
        use_vao(v);
        const GLuint b[ATTRS] = {k[0], k[2], k[5]};
        const uint32_t at[ATTRS] = {k[1], k[3], k[6]};
        const int stride[ATTRS] = {12, (int)k[4], 4};
        for (int i = 0; i < ATTRS; i++)
            if (b[i]) {
                glEnableVertexAttribArray((GLuint)i);
                bind_array(b[i]);
                point(i, at[i], stride[i]);
            }
        if (k[8]) {
            glEnableVertexAttribArray(WHICH);
            bind_array(k[8]);
            glVertexAttribIPointer(WHICH, 1, GL_UNSIGNED_BYTE, 1, NULL);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, k[7]);
        return v;
    }
    return 0;
}

// (a model's buffers go hundreds at a time: the table's gone through once for all of them)
static void vao_forget(const GLuint * b, int n)
{
    static uint8_t gone[NAMES / 8];
    static Vao keep[VAOS];
    int kept = 0, lost = 0;
    for (int i = 0; i < n; i++)
        if (b[i] < NAMES)
            gone[b[i] >> 3] |= (uint8_t)(1 << (b[i] & 7));
#define GONE(x) ((x) && (x) < NAMES && gone[(x) >> 3] >> ((x) & 7) & 1)
    for (int i = 0; i < VAOS; i++) {
        if (!vao[i].vao)
            continue;
        const uint32_t * k = vao[i].key;
        if (GONE(k[0]) || GONE(k[2]) || GONE(k[5]) || GONE(k[7]) || GONE(k[8])) {
            if (vao_now == vao[i].vao)
                use_vao(vao_loose);
            glDeleteVertexArrays(1, &vao[i].vao);
            lost++;
        } else
            keep[kept++] = vao[i];
    }
#undef GONE
    for (int i = 0; i < n; i++)
        if (b[i] < NAMES)
            gone[b[i] >> 3] &= (uint8_t)~(1 << (b[i] & 7));
    if (!lost)
        return;
    memset(vao, 0, sizeof(vao));
    vao_n = kept;
    for (int i = 0; i < kept; i++) {
        uint32_t h = mix(keep[i].key) & (VAOS - 1);
        while (vao[h].vao)
            h = (h + 1) & (VAOS - 1);
        vao[h] = keep[i];
    }
}

// ------------------------------------------------------------------------------------ a frame's own corners

// ------------------------------------------------------------------------------------ where the driver's time goes
// (summed from one line in the log to the next: how long its calls keep the game's thread, by kind)
enum { M_DRAW, M_PUT, M_TEX, M_FB, M_WAIT, M_KINDS };
static struct { double us[M_KINDS]; int n[M_KINDS], frames; } meter;
static double meter_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec * 1e-3;
}
#define METER(kind, what)                                                                                                \
    do {                                                                                                                 \
        const double m0_ = meter_now();                                                                                  \
        what;                                                                                                            \
        meter.us[kind] += meter_now() - m0_, meter.n[kind]++;                                                            \
    } while (0)

void gc_meter(char * out, size_t size)
{
    const double k = 1e-3 / (meter.frames ? meter.frames : 1), f = meter.frames ? meter.frames : 1;
    snprintf(out, size, "driver, a frame: %.0f draws %.1f ms, %.0f buffers written %.1f, %.0f textures %.1f, %.0f targets %.1f, waiting for the card %.1f",
             meter.n[M_DRAW] / f, meter.us[M_DRAW] * k, meter.n[M_PUT] / f, meter.us[M_PUT] * k, meter.n[M_TEX] / f, meter.us[M_TEX] * k,
             meter.n[M_FB] / f, meter.us[M_FB] * k, meter.us[M_WAIT] * k);
    memset(&meter, 0, sizeof(meter));
}

// the same for the frame just drawn alone: what made it a long one (GHV_SLOWLOG)
void gc_frame(char * out, size_t size)
{
    static double us[M_KINDS];
    static int n[M_KINDS];
    double d[M_KINDS];
    int k_[M_KINDS];
    for (int k = 0; k < M_KINDS; k++) {
        // (the meter's been read since, and began again)
        d[k] = (meter.us[k] < us[k] ? meter.us[k] : meter.us[k] - us[k]) * 1e-3, k_[k] = meter.n[k] < n[k] ? meter.n[k] : meter.n[k] - n[k];
        us[k] = meter.us[k], n[k] = meter.n[k];
    }
    snprintf(out, size, "%d draws %.1f ms, %d buffers %.1f, %d textures %.1f, %d targets %.1f, waiting %.1f", k_[M_DRAW], d[M_DRAW], k_[M_PUT], d[M_PUT], k_[M_TEX], d[M_TEX], k_[M_FB], d[M_FB], d[M_WAIT]);
}

// into a buffer where nobody's reading: said so, or the driver waits till the card's done with all of it
static void put_now(GLenum target, uint32_t at, uint32_t bytes, const void * from)
{
    void * to = glMapBufferRange(target, (GLintptr)at, (GLsizeiptr)bytes, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (to) {
        memcpy(to, from, bytes);
        if (glUnmapBuffer(target))
            return;
    }
    glBufferSubData(target, (GLintptr)at, (GLsizeiptr)bytes, from);
}

// A buffer that's written as the game goes, open for good where the driver lets it be (EXT_buffer_storage): writing's a copy then, and no call at all. Opened and shut for each write, a phone's driver took
// two thirds of a thousandth of a second over it: 35 a frame were 23 of an Adreno 830's 24 ms
static uint8_t * open_at[NAMES];
static uint32_t open_size[NAMES];
#ifdef GHV_ES3
static void (GL_APIENTRYP storage)(GLenum, GLsizeiptr, const void *, GLbitfield);
enum { OPEN = GL_MAP_WRITE_BIT | 0x0040 | 0x0080 };     // (GL_MAP_PERSISTENT_BIT_EXT, GL_MAP_COHERENT_BIT_EXT)

// (b: bound to target)
static bool open_room(GLenum target, GLuint b, uint32_t size)
{
    if (!storage || b >= NAMES)
        return false;
    while (glGetError() != GL_NO_ERROR)
        ;
    storage(target, (GLsizeiptr)size, NULL, OPEN);
    void * p = glGetError() == GL_NO_ERROR ? glMapBufferRange(target, 0, (GLsizeiptr)size, OPEN) : NULL;
    if (!p)
        return false;
    open_at[b] = p, open_size[b] = size;
    return true;
}

// does it do what it says? A buffer written so, and read back
static void storage_look(void)
{
    const char * e = (const char *)gcGetString(GL_EXTENSIONS);
    GLuint b = 0;
    if (getenv("GHV_NOOPEN") || !e || !strstr(e, "GL_EXT_buffer_storage") || !(*(void **)&storage = plat_gl_proc("glBufferStorageEXT"))) {
        storage = NULL;
        return;
    }
    glGenBuffers(1, &b);
    glBindBuffer(GL_COPY_WRITE_BUFFER, b);
    bool ok = open_room(GL_COPY_WRITE_BUFFER, b, 256);
    if (ok) {
        memset(open_at[b], 0x5a, 256);
        glDeleteBuffers(1, &b);
        open_at[b] = NULL, open_size[b] = 0;
        ok = glGetError() == GL_NO_ERROR;
    }
    if (!ok)
        storage = NULL;
}
#else
static bool open_room(GLenum target, GLuint b, uint32_t size)
{
    (void)target, (void)b, (void)size;
    return false;
}
#endif

static void put(GLenum target, uint32_t at, uint32_t bytes, const void * from)
{
    const GLuint b = target == GL_ARRAY_BUFFER ? real_array : loose_idx;
    if (b && b < NAMES && open_at[b] && at + bytes <= open_size[b]) {
        METER(M_PUT, memcpy(open_at[b] + at, from, bytes));
        return;
    }
    METER(M_PUT, put_now(target, at, bytes, from));
}

typedef struct { GLuint b[16]; int n; uint32_t at; } Ring;
enum { RING_V = 4 << 20, RING_I = 1 << 20 };        // (the 4 MB's a multiple of a quad's 96 bytes as near as makes no odds: a quad starts on one always, below)
static Ring ring_v[RINGS], ring_i[RINGS];

// room for so many bytes, at a multiple of `step`: which buffer (bound), and where in it
static GLuint ring_room(Ring * r, GLenum target, uint32_t bytes, uint32_t step, uint32_t * at)
{
    const uint32_t size = target == GL_ARRAY_BUFFER ? RING_V : RING_I;
    uint32_t from = (r->at + step - 1) / step * step;
    if (!r->n || from + bytes > size) {
        if (r->n == 16)
            glFinish(), r->n = 0;       // (64 MB in one frame, a loading's: the card done with all of it, and round again)
        r->n++, from = 0;
    }
    GLuint * b = &r->b[r->n - 1];
    if (!*b) {
        glGenBuffers(1, b);
        if (target == GL_ARRAY_BUFFER)
            bind_array(*b);
        else
            bind_index(*b);
        if (!open_room(target, *b, size))
            glBufferData(target, size, NULL, GL_DYNAMIC_DRAW);
    } else if (target == GL_ARRAY_BUFFER)
        bind_array(*b);
    else
        bind_index(*b);
    *at = from;
    r->at = from + bytes;
    return *b;
}

// ------------------------------------------------------------------------------------ a draw

static void mul(float * o, const float * a, const float * b)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

const float * gc_mvp(void)
{
    if (W.mvp_old)
        mul(W.mvp, W.proj, W.model), W.mvp_old = false;
    return W.mvp;
}

static void ready(void)
{
    if (W.user)
        return;
    const int p = W.test + W.shape * 2;
    if (W.now != p)
        glUseProgram(W.prog[p]), W.now = p;
    const float * m = gc_mvp();
    if (!W.has[p] || memcmp(W.set_m[p], m, sizeof(W.mvp)))
        glUniformMatrix4fv(W.u_m[p], 1, GL_FALSE, m), memcpy(W.set_m[p], m, sizeof(W.mvp));
    if (!W.has[p] || memcmp(W.set_k[p], W.tex, sizeof(W.tex)))
        glUniform4f(W.u_k[p], W.tex[0], W.tex[1], W.tex[2], W.tex[3]), memcpy(W.set_k[p], W.tex, sizeof(W.tex));
    if (W.test && (!W.has[p] || W.set_r[p] != W.ref))
        glUniform1f(W.u_r[p], W.ref), W.set_r[p] = W.ref;
    W.has[p] = true;
}

static void set_colour(void)
{
    if (memcmp(W.said, W.colour, sizeof(W.said)))
        glVertexAttrib4fv(COL, W.colour), memcpy(W.said, W.colour, sizeof(W.said));
}

static void many_ready(const GLuint * tex, int from, int ntex, bool mixed);
static bool soup_off, mixed_off;        // (tried as the game starts, and not right on this card: many_seen)

static void soup_points(GLuint b, uintptr_t at)
{
    enum { STEP = sizeof(SoupCorner) };
    bind_array(b);
    for (GLuint i = 0; i < 4; i++)
        glEnableVertexAttribArray(i);
    glVertexAttribPointer(POS, 3, GL_FLOAT, GL_FALSE, STEP, (const void *)(at + offsetof(SoupCorner, p)));
    glVertexAttribPointer(UV, 2, GL_FLOAT, GL_FALSE, STEP, (const void *)(at + offsetof(SoupCorner, uv)));
    glVertexAttribPointer(COL, 4, GL_UNSIGNED_BYTE, GL_TRUE, STEP, (const void *)(at + offsetof(SoupCorner, col)));
    glVertexAttribIPointer(WHICH, 1, GL_UNSIGNED_INT, STEP, (const void *)(at + offsetof(SoupCorner, which)));
}

// A draw of those, their first corner `at` bytes into the buffer: said with the draw, and where they lie stays said for the whole buffer. (OpenGL ES learnt that with 3.2, and most of the phones before it
// have it under another name; the rest are told where they lie each time)
#ifdef GHV_ES3
static void (GL_APIENTRYP draw_base)(GLenum, GLsizei, GLenum, const void *, GLint);
#define HAS_BASE (draw_base != NULL)
#else
#define draw_base glDrawElementsBaseVertex
#define HAS_BASE true
#endif
static void soup_draw(GLuint b, GLuint * from, uint32_t at, GLsizei n, const void * idx)
{
    if (HAS_BASE) {
        if (*from != b)
            soup_points(*from = b, 0);
        METER(M_DRAW, draw_base(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx, (GLint)(at / sizeof(SoupCorner))));
    } else {
        soup_points(b, at);
        METER(M_DRAW, glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx));
    }
}

int gc_quads_most(void)
{
    return W.user || W.shape || mixed_off || !M.prog[2] || !M.prog[3] ? 1 : M.n;
}

void gc_quads(const SoupCorner * corners, int n, const GLuint * tex, int ntex, bool mixed)
{
    enum { STEP = sizeof(SoupCorner) };
    static GLuint vao_quads, from_v;
    if (ntex > 1 || mixed)
        many_ready(tex, 0, ntex, true);
    else {
        gcBindTexture(GL_TEXTURE_2D, tex[0]);
        ready();
    }
    if (!vao_quads) {
        glGenVertexArrays(1, &vao_quads);
        use_vao(vao_quads);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, W.quad_idx);
    }
    while (n > 0) {
        const int k = n > QUADS ? QUADS : n;
        uint32_t at;
        const GLuint b = ring_room(&ring_v[W.ring], GL_ARRAY_BUFFER, (uint32_t)k * 4 * STEP, STEP, &at);
        put(GL_ARRAY_BUFFER, at, (uint32_t)k * 4 * STEP, corners);
        use_vao(vao_quads);
        soup_draw(b, &from_v, at, k * 6, NULL);
        corners += k * 4, n -= k;
    }
}

// where an array's kept: its place in its buffer, in the copy that's in use of one that's written again
static uint32_t place(const Attr * a)
{
    const uint32_t at = (uint32_t)(uintptr_t)a->p;
    return a->b < NAMES && kept_size[a->b] ? at + kept_size[a->b] * kept_at[a->b] : at;
}

void gcDrawElements(GLenum mode, GLsizei n, GLenum type, const void * idx)
{
    if (n <= 0)
        return;
    ready();
    if (W.a[POS].b && W.a[UV].b && (W.a[COL].b || !W.a[COL].on) && W.index && W.a[POS].stride == 12 && (!W.a[COL].on || W.a[COL].stride == 4)) {
        const uint32_t k[9] = {W.a[POS].b, place(&W.a[POS]), W.a[UV].b, place(&W.a[UV]), (uint32_t)W.a[UV].stride, W.a[COL].on ? W.a[COL].b : 0, W.a[COL].on ? place(&W.a[COL]) : 0, W.index};
        const GLuint v = vao_for(k);
        if (v) {
            use_vao(v);
            if (!W.a[COL].on)
                set_colour();
            METER(M_DRAW, glDrawElements(mode, n, type, idx));
            return;
        }
    }
    use_vao(vao_loose);
    // what's in the game's own memory goes over: as many corners as the highest number asks for
    int top = -1;
    for (int i = 0; i < ATTRS; i++)
        if (W.a[i].on && !W.a[i].b && top < 0) {
            if (W.index)
                return;                 // (numbers in the card for corners that aren't: nobody draws so)
            const uint16_t * q = idx;
            for (int c = 0; c < n; c++)
                top = q[c] > top ? q[c] : top;
        }
    static const int size[ATTRS] = {12, 8, 4};
    for (int i = 0; i < ATTRS; i++) {
        if (!W.a[i].on) {
            if (loose[i].on)
                glDisableVertexAttribArray((GLuint)i), loose[i].on = false;
            set_colour();
            continue;
        }
        const int stride = W.a[i].stride ? W.a[i].stride : size[i];
        if (W.a[i].b) {
            loose_point(i, W.a[i].b, place(&W.a[i]), stride);
            continue;
        }
        if (stride > size[i] && i == UV && W.a[POS].on && !W.a[POS].b && W.a[i].p > W.a[POS].p && W.a[i].p < W.a[POS].p + W.a[POS].stride) {
            // (between the places' own: there with them already)
            loose_point(i, loose[POS].b, loose[POS].at + (uint32_t)(W.a[i].p - W.a[POS].p), stride);
            continue;
        }
        const uint32_t bytes = (uint32_t)(top * stride + size[i]);
        uint32_t at = 0;
        GLuint b;
        if (bytes > RING_V) {
            static GLuint huge;         // (more than a ring holds: one of its own, made new each time)
            if (!huge)
                glGenBuffers(1, &huge);
            bind_array(b = huge);
            glBufferData(GL_ARRAY_BUFFER, bytes, W.a[i].p, GL_STREAM_DRAW);
            loose[i].b = 0;
        } else {
            b = ring_room(&ring_v[W.ring], GL_ARRAY_BUFFER, bytes, 4, &at);
            put(GL_ARRAY_BUFFER, at, bytes, W.a[i].p);
        }
        loose_point(i, b, at, stride);
    }
    if (W.index) {
        bind_index(W.index);
        METER(M_DRAW, glDrawElements(mode, n, type, idx));
        return;
    }
    uint32_t at = 0;
    for (int from = 0; from < n; from += (RING_I / 2) / 3 * 3) {
        const int k = n - from < (RING_I / 2) / 3 * 3 ? n - from : (RING_I / 2) / 3 * 3;
        ring_room(&ring_i[W.ring], GL_ELEMENT_ARRAY_BUFFER, (uint32_t)k * 2, 4, &at);
        put(GL_ELEMENT_ARRAY_BUFFER, at, (uint32_t)k * 2, (const uint16_t *)idx + from);
        METER(M_DRAW, glDrawElements(mode, k, type, (const void *)(uintptr_t)at));
    }
}

// ------------------------------------------------------------------------------------ the state

// Many pictures in one draw: a PS5's driver wants 33 millionths of a second for each, whatever's in it, and a rocker's clothes are twenty pictures. `tex` are bound all at once, and each corner says which is
// its own (`which`, a byte a corner in a buffer; `from`: the first of these in its count). Everything else is as for a plain draw, its corners and their numbers all in buffers. False: not here, do it one by one
static GLuint blank;

static void unit_bind(int u, GLuint t)
{
    GLuint * has = u < 2 ? &W.bound[u] : &M.at[u];
    if (*has == t)
        return;
    glActiveTexture(GL_TEXTURE0 + (GLenum)u);
    glBindTexture(GL_TEXTURE_2D, t);
    *has = t;
}

bool gc_soup_ok(void)
{
    return M.n && !soup_off;
}

int gc_many_most(void)
{
    return M.n;
}

bool gc_many(GLuint which, const GLuint * tex, int from, int ntex, GLsizei n, uintptr_t idx)
{
    if (!M.n || W.user || W.shape || ntex > M.n || !which || !W.index || !W.a[POS].b || !W.a[UV].b || !W.a[COL].on || !W.a[COL].b || W.a[POS].stride != 12 || W.a[COL].stride != 4)
        return false;
    const uint32_t k[9] = {W.a[POS].b, place(&W.a[POS]), W.a[UV].b, place(&W.a[UV]), (uint32_t)W.a[UV].stride, W.a[COL].b, place(&W.a[COL]), W.index, which};
    const GLuint v = vao_for(k);
    if (!v)
        return false;
    many_ready(tex, from, ntex, false);
    use_vao(v);
    METER(M_DRAW, glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, (const void *)idx));
    return true;
}

// The same for corners out of the game's own memory, each with its picture's number in it: a venue's flames, flags and lamps, a hundred small things that move, in one draw. SoupCorner: gl_core.h
bool gc_soup(const SoupCorner * c, int nv, const uint16_t * idx, int n, const GLuint * tex, int ntex)
{
    enum { STEP = sizeof(SoupCorner) };
    static GLuint vao_soup, from_v, from_i;
    if (!M.n || soup_off || W.user || W.shape || ntex > M.n || nv <= 0 || n <= 0 || nv > 65535 || (uint32_t)nv * STEP > RING_V || (uint32_t)n * 2 > RING_I)
        return false;
    if (!vao_soup)
        glGenVertexArrays(1, &vao_soup);
    many_ready(tex, 0, ntex, false);
    uint32_t at, iat;
    use_vao(vao_loose);                 // (whose list of numbers the ring's own are bound to as they're written)
    const GLuint b = ring_room(&ring_v[W.ring], GL_ARRAY_BUFFER, (uint32_t)nv * STEP, STEP, &at);
    put(GL_ARRAY_BUFFER, at, (uint32_t)nv * STEP, c);
    const GLuint ib = ring_room(&ring_i[W.ring], GL_ELEMENT_ARRAY_BUFFER, (uint32_t)n * 2, 4, &iat);
    put(GL_ELEMENT_ARRAY_BUFFER, iat, (uint32_t)n * 2, idx);
    use_vao(vao_soup);
    if (from_i != ib)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, from_i = ib);
    soup_draw(b, &from_v, at, n, (const void *)(uintptr_t)iat);
    return true;
}

// the program for many, its numbers and its pictures
static void many_ready(const GLuint * tex, int from, int ntex, bool mixed)
{
    const int p = W.test + mixed * 2;
    if (W.now != 16 + p)
        glUseProgram(M.prog[p]), W.now = 16 + p;
    const float * m = gc_mvp();
    if (!M.has[p] || memcmp(M.set_m[p], m, sizeof(W.mvp)))
        glUniformMatrix4fv(M.u_m[p], 1, GL_FALSE, m), memcpy(M.set_m[p], m, sizeof(W.mvp));
    if (!M.has[p] || memcmp(M.set_k[p], W.tex, sizeof(W.tex)))
        glUniform4f(M.u_k[p], W.tex[0], W.tex[1], W.tex[2], W.tex[3]), memcpy(M.set_k[p], W.tex, sizeof(W.tex));
    if (!M.has[p] || M.set_from[p] != from)
        glUniform1i(M.u_from[p], from), M.set_from[p] = from;
    if (W.test && (!M.has[p] || M.set_r[p] != W.ref))
        glUniform1f(M.u_r[p], W.ref), M.set_r[p] = W.ref;
    M.has[p] = true;
    for (int i = 0; i < ntex; i++)
        unit_bind(i, tex[i] ? tex[i] : blank);
    glActiveTexture(GL_TEXTURE0 + (GLenum)W.unit);
}

static void able(GLenum what, bool on)
{
    if (what == GL_ALPHA_TEST) {
        W.test = on;
        return;
    }
    for (int i = 0; i < 6; i++)
        if (switches[i] == what) {
            if (W.on[i] != on)
                W.on[i] = on, (on ? glEnable : glDisable)(what);
            return;
        }
    if (what != GL_TEXTURE_2D)          // (always)
        (on ? glEnable : glDisable)(what);
}

void gcEnable(GLenum what) { able(what, true); }
void gcDisable(GLenum what) { able(what, false); }

static int which(GLenum what)
{
    return what == GL_VERTEX_ARRAY ? POS : what == GL_TEXTURE_COORD_ARRAY ? UV : COL;
}

void gcEnableClientState(GLenum what) { W.a[which(what)].on = true; }
void gcDisableClientState(GLenum what) { W.a[which(what)].on = false; }

void gcAlphaFunc(GLenum how, float ref)
{
    (void)how;                          // (GL_GREATER, always)
    W.ref = ref;
}

void gcColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    W.dark = !r;
    glColorMask(r, g, b, a);
}

void gcColor4f(float r, float g, float b, float a)
{
    W.colour[0] = r, W.colour[1] = g, W.colour[2] = b, W.colour[3] = a;
}

// (GL_BLEND with one colour at both its ends, and GL_COMBINE with the corners' own: both of them the corners' colour, and the picture for its shape. gfx_shape, gfx_mesh_outline)
void gcTexEnvi(GLenum a, GLenum b, GLint c)
{
    (void)a;
    if (b == GL_TEXTURE_ENV_MODE)
        W.shape = c != GL_MODULATE;
}
void gcTexEnvfv(GLenum a, GLenum b, const float * c) { (void)a, (void)b, (void)c; }

static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

void gcMatrixMode(GLenum mode) { W.mode = mode; }

void gcLoadMatrixf(const float * m)
{
    if (W.mode == GL_TEXTURE) {
        W.tex[0] = m[0], W.tex[1] = m[5], W.tex[2] = m[12], W.tex[3] = m[13];
        return;
    }
    memcpy(W.mode == GL_PROJECTION ? W.proj : W.model, m, sizeof(W.model));
    W.mvp_old = true;
}

void gcLoadIdentity(void) { gcLoadMatrixf(ident); }

static void times(const float * m)
{
    if (W.mode == GL_TEXTURE) {         // (so much of each and from where, both times)
        W.tex[2] += W.tex[0] * m[12], W.tex[3] += W.tex[1] * m[13];
        W.tex[0] *= m[0], W.tex[1] *= m[5];
        return;
    }
    float * to = W.mode == GL_PROJECTION ? W.proj : W.model, o[16];
    mul(o, to, m);
    memcpy(to, o, sizeof(o));
    W.mvp_old = true;
}

void gcOrtho(double l, double r, double b, double t, double n, double f)
{
    const float m[16] = {(float)(2 / (r - l)), 0, 0, 0, 0, (float)(2 / (t - b)), 0, 0, 0, 0, (float)(-2 / (f - n)), 0,
                         (float)(-(r + l) / (r - l)), (float)(-(t + b) / (t - b)), (float)(-(f + n) / (f - n)), 1};
    times(m);
}

void gcTranslatef(float x, float y, float z)
{
    const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
    times(m);
}

void gcScalef(float x, float y, float z)
{
    const float m[16] = {x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1};
    times(m);
}

void gcUseProgram(GLuint p)
{
    W.user = p, W.now = -1;
    if (p)
        glUseProgram(p);
}

void gcBindVertexArray(GLuint v)
{
    foreign = v != 0;
    use_vao(v ? v : vao_loose);
}

// (the core profile has no one long string of them)
const GLubyte * gcGetString(GLenum what)
{
    static char * all;
    if (what != GL_EXTENSIONS)
        return glGetString(what);
    if (!all) {
        GLint n = 0;
        size_t size = 1, at = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; i++) {
            const char * e = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
            size += e ? strlen(e) + 1 : 0;
        }
        if (!(all = malloc(size)))
            return NULL;
        all[0] = 0;
        for (GLint i = 0; i < n; i++) {
            const char * e = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
            if (e)
                at += (size_t)snprintf(all + at, size - at, "%s ", e);
        }
    }
    return (const GLubyte *)all;
}

// ------------------------------------------------------------------------------------ pictures and buffers

void gcActiveTexture(GLenum unit)
{
    W.unit = (int)(unit - GL_TEXTURE0) & 1;
    glActiveTexture(unit);
}

void gcBindTexture(GLenum target, GLuint t)
{
    if (target == GL_TEXTURE_2D) {
        if (t == W.bound[W.unit])
            return;
        W.bound[W.unit] = t;
    }
    glBindTexture(target, t);
}

// the pictures copied into, a framebuffer each: a handful (the screen as it was, the menus', the stage's)
enum { COPIED = 16 };
static struct { GLuint tex, fb; } into[COPIED];
static int into_at;

static GLuint fb_into(GLuint tex)
{
    for (int i = 0; i < COPIED; i++)
        if (into[i].tex == tex && into[i].fb)
            return into[i].fb;
    const int i = into_at;
    into_at = (into_at + 1) % COPIED;
    if (!into[i].fb)
        glGenFramebuffers(1, &into[i].fb);
    into[i].tex = tex;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, into[i].fb);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    fb_draw = into[i].fb;
    return into[i].fb;
}

void gcDeleteTextures(GLsizei n, const GLuint * t)
{
    for (int i = 0; i < n; i++) {
        for (int u = 0; u < 2; u++)
            if (t[i] == W.bound[u])
                W.bound[u] = 0;
        for (int u = 2; u < MANY; u++)
            if (t[i] && t[i] == M.at[u])
                M.at[u] = 0;
        for (int k = 0; k < COPIED; k++)
            if (t[i] && into[k].tex == t[i])
                glDeleteFramebuffers(1, &into[k].fb), into[k].fb = into[k].tex = 0;
    }
    glDeleteTextures(n, t);
}

// (one with no alpha of its own: the card copies between two of the same kind only, so it has one, and it's read as 1)
void gcTexImage2D(GLenum target, GLint level, GLint kept, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const void * px)
{
    if (kept == GL_RGB && !px) {
        glTexParameteri(target, GL_TEXTURE_SWIZZLE_A, GL_ONE);
        glTexImage2D(target, level, GL_RGBA8, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    } else
        glTexImage2D(target, level, kept == GL_RGBA ? GL_RGBA8 : kept, w, h, border, format, type, px);
}

void gcBindBuffer(GLenum target, GLuint b)
{
    if (target == GL_ELEMENT_ARRAY_BUFFER) {
        W.index = b;
        if (foreign)
            glBindBuffer(target, b);
    } else if (target == GL_ARRAY_BUFFER)
        bind_array(W.array = b);
    else
        glBindBuffer(target, b);
}

// (the numbers of the corners belong to the object in use: never one of the kept ones')
void gcDepthMask(GLboolean on)
{
    W.shallow = !on;
    glDepthMask(on);
}

void gcDepthFunc(GLenum how)
{
    W.nearer = how;
    glDepthFunc(how);
}

void gcClearColor(float r, float g, float b, float a)
{
    W.paper[0] = r, W.paper[1] = g, W.paper[2] = b, W.paper[3] = a;
    glClearColor(r, g, b, a);
}

// Wiped with one triangle over all of what's being drawn into, as far away as there is. (It's always wiped with the view as big as that.) A PS5's driver wipes a depth buffer itself, with the
// processor: it waits till the card has done with whatever uses it and then writes every word, 1.45 ms at 1080p, three times a frame, and the quick way it has takes none with samples
void gcClear(GLbitfield what)
{
    if (!W.ready || !W.wipe || (what & ~(GLbitfield)(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT))) {
        glClear(what);
        return;
    }
    const bool deep = what & GL_DEPTH_BUFFER_BIT && !W.shallow, seen = what & GL_COLOR_BUFFER_BIT && !W.dark;
    const GLuint vao_was = vao_now;
    if (!deep && !seen)
        return;
    for (int i = 0; i < 6; i++)         // (but what's cut off stays so: a wipe's cut off too)
        if (W.on[i] && switches[i] != GL_SCISSOR_TEST && !(switches[i] == GL_DEPTH_TEST && deep))
            glDisable(switches[i]);
    if (deep) {
        if (!W.on[1])
            glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
    }
    if (!seen && !W.dark)
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glUseProgram(W.wipe), W.now = -1;
    if (memcmp(W.wiped, W.paper, sizeof(W.wiped)))
        glUniform4fv(W.u_wipe, 1, W.paper), memcpy(W.wiped, W.paper, sizeof(W.wiped));
    use_vao(W.wipe_vao);
    METER(M_DRAW, glDrawArrays(GL_TRIANGLES, 0, 3));
    use_vao(vao_was);
    if (W.user)
        glUseProgram(W.user);
    if (!seen && !W.dark)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (deep) {
        glDepthFunc(W.nearer);
        if (!W.on[1])
            glDisable(GL_DEPTH_TEST);
    }
    for (int i = 0; i < 6; i++)
        if (W.on[i] && switches[i] != GL_SCISSOR_TEST && !(switches[i] == GL_DEPTH_TEST && deep))
            glEnable(switches[i]);
}

static void really(GLenum target)
{
    if (target == GL_ELEMENT_ARRAY_BUFFER && !foreign)
        use_vao(vao_loose), bind_index(W.index);
}

void gcBufferData(GLenum target, GLsizeiptr size, const void * data, GLenum use)
{
    really(target);
    const bool again = target == GL_ARRAY_BUFFER && !data && use == GL_DYNAMIC_DRAW && W.array && W.array < NAMES && size > 0 && size < 1 << 26;
    if (target == GL_ARRAY_BUFFER && W.array < NAMES)
        kept_size[W.array] = 0;
    if (again) {
        const uint32_t each = ((uint32_t)size + 63) & ~63u;
        if (open_at[W.array] && open_size[W.array] >= each * COPIES) {
            kept_size[W.array] = each, kept_at[W.array] = 0;
            return;
        }
        if (open_at[W.array]) {
            // (an open one's size is for good: to be bigger it's made anew, under its own name)
            const GLuint b = W.array;
            use_vao(vao_loose);
            vao_forget(&b, 1);
            for (int k = 0; k < ATTRS; k++)
                if (loose[k].b == b)
                    loose[k].b = 0, loose[k].stride = -1;
            glDeleteBuffers(1, &b);
            open_at[b] = NULL, open_size[b] = 0, real_array = 0;
            bind_array(b);
        }
        if (!open_room(target, W.array, each * COPIES))
            glBufferData(target, (GLsizeiptr)each * COPIES, NULL, use);
        kept_size[W.array] = each, kept_at[W.array] = 0;
        return;
    }
    METER(M_PUT, glBufferData(target, size, data, use));
}

void gcBufferSubData(GLenum target, GLintptr at, GLsizeiptr size, const void * data)
{
    really(target);
    if (size <= 0)
        return;
    if (target == GL_ARRAY_BUFFER && W.array < NAMES && kept_size[W.array]) {
        // (its next copy, all of what's asked for: those who write again write from the start)
        const uint32_t each = kept_size[W.array];
        if (at == 0)
            kept_at[W.array] = (uint8_t)((kept_at[W.array] + 1) % COPIES);
        if ((uint64_t)at + (uint64_t)size <= each)
            put(target, each * kept_at[W.array] + (uint32_t)at, (uint32_t)size, data);
        return;
    }
    METER(M_PUT, glBufferSubData(target, at, size, data));
}

void gcDeleteBuffers(GLsizei n, const GLuint * b)
{
    use_vao(vao_loose);
    vao_forget(b, n);
    for (int i = 0; i < n; i++) {
        if (!b[i])
            continue;
        if (b[i] < NAMES)
            kept_size[b[i]] = 0, open_at[b[i]] = NULL, open_size[b[i]] = 0;
        for (int k = 0; k < ATTRS; k++)
            if (loose[k].b == b[i])
                loose[k].b = 0, loose[k].stride = -1;
        if (real_array == b[i])
            real_array = 0;
        if (loose_idx == b[i])
            loose_idx = 0;
    }
    glDeleteBuffers(n, b);
}

static void pointer(int i, GLsizei stride, const void * p)
{
    W.a[i].b = W.array, W.a[i].p = p, W.a[i].stride = stride;
}

void gcVertexPointer(GLint size, GLenum type, GLsizei stride, const void * p) { (void)size, (void)type, pointer(POS, stride, p); }
void gcTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void * p) { (void)size, (void)type, pointer(UV, stride, p); }
void gcColorPointer(GLint size, GLenum type, GLsizei stride, const void * p) { (void)size, (void)type, pointer(COL, stride, p); }

// ------------------------------------------------------------------------------------ the screen

static GLuint screen_fb(void)
{
    return S.window ? 0 : S.samples ? S.ms : S.fb;
}

static void fb_bind(GLenum target, GLuint fb)
{
    const bool d = target != GL_READ_FRAMEBUFFER, r = target != GL_DRAW_FRAMEBUFFER;
    if ((!d || fb_draw == fb) && (!r || fb_read == fb))
        return;
    METER(M_FB, glBindFramebuffer(target, fb));
    if (d)
        fb_draw = fb;
    if (r)
        fb_read = fb;
}

void gcBindFramebuffer(GLenum target, GLuint fb)
{
    fb_bind(target, fb ? fb : screen_fb());
}

void gcDeleteFramebuffers(GLsizei n, const GLuint * fb)
{
    for (int i = 0; i < n; i++)
        if (fb[i] && (fb[i] == fb_draw || fb[i] == fb_read))
            fb_bind(GL_FRAMEBUFFER, screen_fb());
    glDeleteFramebuffers(n, fb);
}

// so much of what's read from now into a picture's framebuffer: by the card (no scissor on it)
static void blit(GLuint from, GLuint to, int x, int y, int w, int h, int xo, int yo)
{
    const bool cut = W.on[3];
    if (cut)
        glDisable(GL_SCISSOR_TEST);
    fb_bind(GL_READ_FRAMEBUFFER, from);
    fb_bind(GL_DRAW_FRAMEBUFFER, to);
    METER(M_FB, glBlitFramebuffer(x, y, x + w, y + h, xo, yo, xo + w, yo + h, GL_COLOR_BUFFER_BIT, GL_NEAREST));
    if (cut)
        glEnable(GL_SCISSOR_TEST);
}

void gcCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h)
{
    const GLuint tex = W.bound[W.unit], d = fb_draw, r = fb_read;
    if (target != GL_TEXTURE_2D || level || !tex)
        return;
    const GLuint to = fb_into(tex);
#ifdef GHV_ES3
    // (OpenGL ES puts samples together only where they stand, and only into a picture of the same kind: in our own first, and from there)
    if (S.samples && r == S.ms) {
        blit(S.ms, S.fb, x, y, w, h, x, y);
        blit(S.fb, to, x, y, w, h, xo, yo);
    } else
#endif
    blit(r, to, x, y, w, h, xo, yo);
    fb_bind(GL_DRAW_FRAMEBUFFER, d);
    fb_bind(GL_READ_FRAMEBUFFER, r);
}

// (the screen put together, for whoever wants its picture)
static void resolve(void)
{
    if (S.samples)
        blit(S.ms, S.fb, 0, 0, S.w, S.h, 0, 0);
}

void gcReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void * px)
{
    const GLuint d = fb_draw, r = fb_read;
    if (S.samples && r == S.ms) {
        resolve();
        fb_bind(GL_READ_FRAMEBUFFER, S.fb);
    }
    glReadPixels(x, y, w, h, format, type, px);
    fb_bind(GL_DRAW_FRAMEBUFFER, d);
    fb_bind(GL_READ_FRAMEBUFFER, r);
}

static bool screen_make(int w, int h, int samples)
{
    while (glGetError() != GL_NO_ERROR)
        ;
    glBindFramebuffer(GL_FRAMEBUFFER, 0), fb_draw = fb_read = 0;
    const GLuint fbs[2] = {S.fb, S.ms}, rbs[2] = {S.colour, S.depth};
    glDeleteFramebuffers(2, fbs), glDeleteRenderbuffers(2, rbs);
    if (S.tex)
        gcDeleteTextures(1, &S.tex);
    memset(&S, 0, sizeof(S));
    S.w = w, S.h = h, S.samples = samples;
    glGenTextures(1, &S.tex);
    const GLuint was = W.bound[W.unit];
    gcBindTexture(GL_TEXTURE_2D, S.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gcBindTexture(GL_TEXTURE_2D, was);
    glGenFramebuffers(1, &S.fb);
    fb_bind(GL_FRAMEBUFFER, S.fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.tex, 0);
    glGenRenderbuffers(1, &S.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, S.depth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT32F, w, h);
    bool ok = true;
    if (samples) {
        ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glGenFramebuffers(1, &S.ms);
        fb_bind(GL_FRAMEBUFFER, S.ms);
        glGenRenderbuffers(1, &S.colour);
        glBindRenderbuffer(GL_RENDERBUFFER, S.colour);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, S.colour);
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, S.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
    return ok;
}

void gc_size(int w, int h)
{
    if (!W.ready || w < 16 || h < 16 || (w == S.w && h == S.h))
        return;
    const int n = S.samples;
    if (!screen_make(w, h, n))
        screen_make(w, h, 0);
}

void gc_show(int w, int h, float part)
{
    if (!W.ready)
        return;
    resolve();
    for (int i = 0; i < 6; i++)
        if (W.on[i])
            glDisable(switches[i]);
    if (W.dark)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    fb_bind(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glUseProgram(W.show), W.now = -1;
    glUniform1f(W.u_part, part);
    if (W.unit)
        glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, S.tex);
    use_vao(vao_loose);
    // (a triangle twice the window's size, its corners in the ring with the rest)
    static const float c[3][6] = {{-1, -1, 0, 0, 0, 0}, {3, -1, 0, 2, 0, 0}, {-1, 3, 0, 0, 2, 0}};
    uint32_t at;
    const GLuint b = ring_room(&ring_v[W.ring], GL_ARRAY_BUFFER, sizeof(c), 24, &at);
    put(GL_ARRAY_BUFFER, at, sizeof(c), c);
    loose_point(POS, b, 0, 24);
    loose_point(UV, b, 12, 24);
    loose_point(COL, b, 20, 24);
    glDrawArrays(GL_TRIANGLES, (GLint)(at / 24), 3);
    glBindTexture(GL_TEXTURE_2D, W.bound[0]);
    if (W.unit)
        glActiveTexture(GL_TEXTURE1);
    if (W.user)
        glUseProgram(W.user);
    for (int i = 0; i < 6; i++)
        if (W.on[i])
            glEnable(switches[i]);
    if (W.dark)
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    S.window = true;                    // (what's read now is the window)
}

void gc_shown(void)
{
    if (!W.ready)
        return;
    S.window = false;
    meter.frames++;
    fb_bind(GL_FRAMEBUFFER, screen_fb());
    // this frame's end, and the next one's place: the card's done with the frame before this one first, so no more than two are ever under way (and the game's never more than that ahead of its picture)
    if (W.end[W.ring])
        glDeleteSync(W.end[W.ring]);
    W.end[W.ring] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    const int before = (W.ring + RINGS - 1) % RINGS;
    if (W.end[before]) {
        METER(M_WAIT, glClientWaitSync(W.end[before], GL_SYNC_FLUSH_COMMANDS_BIT, 200000000));
        glDeleteSync(W.end[before]), W.end[before] = NULL;
    }
    W.ring = (W.ring + 1) % RINGS;
    ring_v[W.ring].n = ring_i[W.ring].n = 0, ring_v[W.ring].at = ring_i[W.ring].at = 0;
}

// ------------------------------------------------------------------------------------ the start

void gc_shader_said(unsigned kind, int n, const char * const * parts)
{
    static int at;
    char p[600];
    if (!getenv("GHV_SHADERDUMP"))
        return;
    snprintf(p, sizeof(p), "%s/%03d.%s", getenv("GHV_SHADERDUMP"), at++, kind == GL_VERTEX_SHADER ? "vert" : "frag");
    FILE * f = fopen(p, "w");
    for (int i = 0; f && i < n; i++)
        fputs(parts[i], f);
    if (f)
        fclose(f);
}

static GLuint shader(GLenum kind, const char * head, const char * text)
{
    const GLuint s = glCreateShader(kind);
    const char * both[3] = {GLSL_HEAD, head, text};
    gc_shader_said(kind, 3, both);
    GLint ok = 0;
    glShaderSource(s, 3, both, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char why[400] = "";
        glGetShaderInfoLog(s, sizeof(why), NULL, why);
        plat_log("gl core: a shader: %s", why);
    }
    return s;
}

static GLuint program(GLuint v, GLuint f)
{
    const GLuint p = glCreateProgram();
    GLint ok = 0;
    glAttachShader(p, v), glAttachShader(p, f);
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char why[400] = "";
        glGetProgramInfoLog(p, sizeof(why), NULL, why);
        plat_log("gl core: a program: %s", why);
        return 0;
    }
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "s"), 0);
    return p;
}

// What the driver says it does isn't what it does till it's been seen to: as many little squares as there are pictures, each its own colour, in one draw, and read back. The PS5's driver is young
static bool many_seen(void)
{
    enum { S = 4 };
    GLuint tex[MANY], fb, to, vb[3], ib;
    static uint8_t which[MANY * 4];
    static float xyz[MANY * 12], uv[MANY * 8];
    static uint32_t col[MANY * 4];
    static uint16_t idx[MANY * 6];
    uint8_t got[MANY * S * S * 4];
    const int n = M.n;
    glGenTextures(n, tex);
    glActiveTexture(GL_TEXTURE0);
    W.unit = 0;
    for (int i = 0; i < n; i++) {
        const uint8_t px[4] = {(uint8_t)(20 + i * 7), (uint8_t)(250 - i * 6), (uint8_t)(i % 5 * 50), 255};
        gcBindTexture(GL_TEXTURE_2D, tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        const float x0 = -1 + 2.0f * i / n, x1 = -1 + 2.0f * (i + 1) / n;
        const float p[12] = {x0, -1, 0, x1, -1, 0, x1, 1, 0, x0, 1, 0};
        memcpy(xyz + i * 12, p, sizeof(p));
        for (int k = 0; k < 4; k++)
            which[i * 4 + k] = (uint8_t)(i + 3), col[i * 4 + k] = 0xffffffffu, uv[(i * 4 + k) * 2] = uv[(i * 4 + k) * 2 + 1] = 0.5f;
        const uint16_t six[6] = {0, 1, 2, 2, 3, 0};
        for (int k = 0; k < 6; k++)
            idx[i * 6 + k] = (uint16_t)(i * 4 + six[k]);
    }
    glGenTextures(1, &to);
    gcBindTexture(GL_TEXTURE_2D, to);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, n * S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
    glViewport(0, 0, n * S, S);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint wb;
    glGenBuffers(3, vb), glGenBuffers(1, &ib), glGenBuffers(1, &wb);
    bind_array(vb[0]), glBufferData(GL_ARRAY_BUFFER, n * 48, xyz, GL_STATIC_DRAW);
    bind_array(vb[1]), glBufferData(GL_ARRAY_BUFFER, n * 32, uv, GL_STATIC_DRAW);
    bind_array(vb[2]), glBufferData(GL_ARRAY_BUFFER, n * 16, col, GL_STATIC_DRAW);
    bind_array(wb), glBufferData(GL_ARRAY_BUFFER, n * 4, which, GL_STATIC_DRAW);
    use_vao(vao_loose), bind_index(ib), glBufferData(GL_ELEMENT_ARRAY_BUFFER, n * 12, idx, GL_STATIC_DRAW);
    const Attr kept[ATTRS] = {W.a[0], W.a[1], W.a[2]};
    const GLuint index = W.index;
    W.a[POS] = (Attr){vb[0], NULL, 12, true}, W.a[UV] = (Attr){vb[1], NULL, 8, true}, W.a[COL] = (Attr){vb[2], NULL, 4, true}, W.index = ib;
    bool right = gc_many(wb, tex, 3, n, n * 6, 0);
    memcpy(W.a, kept, sizeof(kept)), W.index = index;
    memset(got, 0, sizeof(got));
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, n * S, S, GL_RGBA, GL_UNSIGNED_BYTE, got);
    int wrong = -1;
    for (int y = 0; y < S && right; y++)
        for (int x = 0; x < n * S && right; x++) {
            const int i = x / S;
            const uint8_t * g = got + (y * n * S + x) * 4;
            right = abs(g[0] - (20 + i * 7)) < 3 && abs(g[1] - (250 - i * 6)) < 3 && abs(g[2] - i % 5 * 50) < 3;
            wrong = right ? -1 : i;
        }
    if (wrong >= 0)
        plat_log("gl core: many pictures at once: the %dth isn't itself (%d %d %d)", wrong + 1, got[wrong * S * 4], got[wrong * S * 4 + 1], got[wrong * S * 4 + 2]);
    // the same out of the game's own memory (gc_soup), and four-cornered pieces half laid over what's there and half added to it in one go (gc_quads): each that isn't what it should be is done the old way
    for (int way = 0; way < 2 && right; way++) {
        static SoupCorner c[MANY * 4];
        for (int i = 0; i < n * 4; i++) {
            memcpy(c[i].p, xyz + i * 3, 12), memcpy(c[i].uv, uv + i * 2, 8);
            c[i].col = way ? 0x80ffffffu : 0xffffffffu, c[i].which = (uint32_t)(i / 4) | (way && (i / 4 & 1) ? 128u : 0);
        }
        const int back[3] = {40, 60, 30};
        glClearColor(40 / 255.0f, 60 / 255.0f, 30 / 255.0f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (way) {
            glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            gc_quads(c, n, tex, n, true);
            glDisable(GL_BLEND), glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else
            soup_off = !gc_soup(c, n * 4, idx, n * 6, tex, n);
        memset(got, 0, sizeof(got));
        glReadPixels(0, 0, n * S, S, GL_RGBA, GL_UNSIGNED_BYTE, got);
        bool good = way || !soup_off;
        for (int x = 0; x < n * S && good; x++) {
            const int i = x / S, is[3] = {20 + i * 7, 250 - i * 6, i % 5 * 50};
            for (int k = 0; k < 3 && good; k++) {
                const float a = way ? 128 / 255.0f : 1, want = is[k] * a + back[k] * (way && (i & 1) ? 1 : 1 - a);
                good = fabsf(got[((S / 2) * n * S + x) * 4 + k] - (want > 255 ? 255 : want)) < 3;
            }
        }
        if (!good)
            plat_log("gl core: %s: not as it should be, the old way then", way ? "pieces mixed two ways at once" : "corners from memory");
        if (way)
            mixed_off = !good;
        else
            soup_off = !good;
    }
    const GLuint bufs[5] = {vb[0], vb[1], vb[2], ib, wb};
    gcDeleteBuffers(5, bufs);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    gcDeleteTextures(1, &to);
    gcDeleteTextures(n, tex);
    return right && glGetError() == GL_NO_ERROR;
}

static void many_init(void)
{
    GLint most = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &most);
    const int n = most < MANY ? most : MANY;
    if (getenv("GHV_NOMANY") || n < 8) {        // (GHV_NOMANY=1: one picture a draw, to compare)
        plat_log("gl core: a picture a draw (the card has %d at once)", (int)most);
        return;
    }
    static const char * const vs =
        "layout(location=0) in vec3 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in uint w; uniform mat4 m; uniform vec4 k; uniform int from; out vec2 u; out vec4 v; flat out int i;\n#ifdef MIXED\nflat out float x;\n#endif\n"
        "void main() { gl_Position = m * vec4(p, 1.0); u = t * k.xy + k.zw; v = c;\n#ifdef MIXED\n  i = int(w & 127u) - from; x = w > 127u ? 0.0 : 1.0;\n#else\n  i = int(w) - from;\n#endif\n}\n";
    // (how fast the picture goes by is worked out before it's asked which: in there it's nobody's to say)
    static char fs[4000];
    int at = snprintf(fs, sizeof(fs), "uniform sampler2D s[%d]; uniform float r; in vec2 u; in vec4 v; flat in int i; out vec4 o;\n#ifdef MIXED\nflat in float x;\n#endif\nvoid main() {\n  vec2 dx = dFdx(u), dy = dFdy(u); vec4 a = vec4(1.0);\n  switch (i) {\n", n);
    for (int i = 0; i < n; i++)
        at += snprintf(fs + at, sizeof(fs) - (size_t)at, "  case %d: a = textureGrad(s[%d], u, dx, dy); break;\n", i, i);
    snprintf(fs + at, sizeof(fs) - (size_t)at, "  }\n  a *= v;\n#ifdef TEST\n  if (a.a <= r) discard;\n#endif\n#ifdef MIXED\n  o = vec4(a.rgb * a.a, a.a * x);\n#else\n  o = a;\n#endif\n}\n");
    static const char * const heads[4] = {"", "#define TEST\n", "#define MIXED\n", "#define TEST\n#define MIXED\n"};
    GLuint v[2] = {shader(GL_VERTEX_SHADER, "", vs), shader(GL_VERTEX_SHADER, heads[2], vs)};
    bool ok = true;
    for (int i = 0; i < 4 && ok; i++) {
        const GLuint f = shader(GL_FRAGMENT_SHADER, heads[i], fs), p = M.prog[i] = program(v[i / 2], f);
        glDeleteShader(f);
        ok = p != 0;
        if (!ok)
            break;
        GLint units[MANY];
        for (int u = 0; u < n; u++)
            units[u] = u;
        glUniform1iv(glGetUniformLocation(p, "s"), n, units);
        M.u_m[i] = glGetUniformLocation(p, "m"), M.u_k[i] = glGetUniformLocation(p, "k"), M.u_from[i] = glGetUniformLocation(p, "from");
        if (i & 1)
            M.u_r[i] = glGetUniformLocation(p, "r");
    }
    glDeleteShader(v[0]), glDeleteShader(v[1]);
    W.now = -1;
    if (ok) {
        static const uint8_t white[4] = {255, 255, 255, 255};
        glGenTextures(1, &blank);
        glActiveTexture(GL_TEXTURE0), W.unit = 0;
        gcBindTexture(GL_TEXTURE_2D, blank);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        M.n = n;
        ok = many_seen();
        W.now = -1;
    }
    if (!ok)
        M.n = 0;
    plat_log("gl core: %s", ok ? "many pictures in one draw" : "a picture a draw");
}

bool gc_init(int w, int h, int samples)
{
    static const char * const vs =
        "layout(location=0) in vec3 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; uniform mat4 m; uniform vec4 k; out vec2 u; out vec4 v;\n"
        "void main() { gl_Position = m * vec4(p, 1.0); u = t * k.xy + k.zw; v = c; }\n";
    static const char * const fs =
        "uniform sampler2D s; uniform float r; in vec2 u; in vec4 v; out vec4 o;\n"
        "void main() {\n#ifdef SHAPE\n  vec4 a = vec4(v.rgb, v.a * texture(s, u).a);\n#else\n  vec4 a = texture(s, u) * v;\n#endif\n"
        "#ifdef TEST\n  if (a.a <= r) discard;\n#endif\n  o = a;\n}\n";
    static const char * const show_v =
        "layout(location=0) in vec3 p; layout(location=1) in vec2 t; uniform float part; out vec2 u;\nvoid main() { gl_Position = vec4(p, 1.0); u = t * part; }\n";
    static const char * const show_f = "uniform sampler2D s; in vec2 u; out vec4 o;\nvoid main() { o = vec4(texture(s, u).rgb, 1.0); }\n";
    static const char * const heads[4] = {"", "#define TEST\n", "#define SHAPE\n", "#define TEST\n#define SHAPE\n"};
    memset(&W, 0, sizeof(W)), memset(&M, 0, sizeof(M));
#ifdef GHV_ES3
    static const char * const by[3] = {"glDrawElementsBaseVertex", "glDrawElementsBaseVertexOES", "glDrawElementsBaseVertexEXT"};
    for (int i = 0; i < 3 && !draw_base && !getenv("GHV_NOBASE"); i++)          // (GHV_NOBASE=1: as on a phone without it)
        *(void **)&draw_base = plat_gl_proc(by[i]);
    storage_look();
#endif
    const GLuint v = shader(GL_VERTEX_SHADER, "", vs);
    for (int i = 0; i < 4; i++) {
        const GLuint f = shader(GL_FRAGMENT_SHADER, heads[i], fs), p = W.prog[i] = program(v, f);
        glDeleteShader(f);
        if (!p)
            return false;
        W.u_m[i] = glGetUniformLocation(p, "m"), W.u_k[i] = glGetUniformLocation(p, "k"), W.u_r[i] = glGetUniformLocation(p, "r");
    }
    glDeleteShader(v);
    const GLuint sv = shader(GL_VERTEX_SHADER, "", show_v), sf = shader(GL_FRAGMENT_SHADER, "", show_f);
    W.show = program(sv, sf);
    glDeleteShader(sv), glDeleteShader(sf);
    if (!W.show)
        return false;
    W.u_part = glGetUniformLocation(W.show, "part");
    static const char * const wipe_v = "layout(location=0) in vec3 p;\nvoid main() { gl_Position = vec4(p, 1.0); }\n";
    static const char * const wipe_f = "uniform vec4 c; out vec4 o;\nvoid main() { o = c; }\n";
    const GLuint wv = shader(GL_VERTEX_SHADER, "", wipe_v), wf = shader(GL_FRAGMENT_SHADER, "", wipe_f);
    W.wipe = getenv("GHV_OLDWIPE") ? 0 : program(wv, wf);     // (GHV_OLDWIPE=1: the driver's own wipes, to compare)
    glDeleteShader(wv), glDeleteShader(wf);
    if (W.wipe)
        W.u_wipe = glGetUniformLocation(W.wipe, "c");
    W.wiped[0] = -1;
    W.nearer = GL_LESS;
    W.now = -1;
    memcpy(W.proj, ident, sizeof(ident)), memcpy(W.model, ident, sizeof(ident));
    W.mvp_old = true;
    W.tex[0] = W.tex[1] = 1;
    W.mode = GL_MODELVIEW;
    W.said[0] = -1;
    W.colour[0] = W.colour[1] = W.colour[2] = W.colour[3] = 1;
    static const float far_off[9] = {-1, -1, 1, 3, -1, 1, -1, 3, 1};
    GLuint corners;
    glGenVertexArrays(1, &W.wipe_vao);
    use_vao(W.wipe_vao);
    glGenBuffers(1, &corners);
    bind_array(corners);
    glBufferData(GL_ARRAY_BUFFER, sizeof(far_off), far_off, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, NULL);
    glGenVertexArrays(1, &vao_loose);
    use_vao(vao_loose);
    uint16_t * q = malloc(QUADS * 12);
    if (!q)
        return false;
    for (int i = 0; i < QUADS; i++) {
        static const uint8_t c[6] = {0, 1, 2, 2, 3, 0};
        for (int k = 0; k < 6; k++)
            q[i * 6 + k] = (uint16_t)(i * 4 + c[k]);
    }
    glGenBuffers(1, &W.quad_idx);
    bind_index(W.quad_idx);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, QUADS * 12, q, GL_STATIC_DRAW);
    free(q);
    many_init();
    GLint most = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &most);
    samples = samples > most ? most : samples < 2 ? 0 : samples;
    bool ok = screen_make(w, h, samples);
    if (!ok && samples)
        ok = screen_make(w, h, samples = 0);
    W.ready = ok;
#ifdef GHV_ES3
    plat_log("gl core: buffers %s; a draw from any corner %s", storage ? "open for good" : "opened for each write", draw_base ? "said with it" : "said before it");
#endif
    plat_log("gl core: %s, %s; a screen %d x %d, %d samples%s", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER), w, h, samples, ok ? "" : ": NOT TAKEN");
    return ok;
}

void * gc_proc(const char * name)
{
    static const struct { const char * name; void * to; } ours[] = {
        {"glBindBuffer", (void *)gcBindBuffer}, {"glBufferData", (void *)gcBufferData}, {"glBufferSubData", (void *)gcBufferSubData}, {"glDeleteBuffers", (void *)gcDeleteBuffers},
        {"glUseProgram", (void *)gcUseProgram}, {"glBindVertexArray", (void *)gcBindVertexArray}, {"glBindFramebuffer", (void *)gcBindFramebuffer},
        {"glDeleteFramebuffers", (void *)gcDeleteFramebuffers}, {"glActiveTexture", (void *)gcActiveTexture}};
    for (size_t i = 0; i < sizeof(ours) / sizeof(ours[0]); i++)
        if (!strcmp(ours[i].name, name))
            return ours[i].to;
    return NULL;
}
#else
typedef int gl_core_unused;             // (an empty file is no C)
#endif
