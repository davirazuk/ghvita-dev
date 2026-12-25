// See gl_web.h: the game's OpenGL 1.1, on WebGL. One small shader (a picture times a colour, with or without the alpha test), the matrices worked out here,
// and nothing sent twice: what the card has already is only asked for by name.
#define GL_WEB_ITSELF
#include "gl_web.h"
#include <GLES3/gl3.h>
#include <emscripten/html5.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { POS, UV, COL, ATTRS };
enum { RINGS = 3 };                     // (a frame's corners are left alone for two frames more: the card may still be drawing from them)
enum { QUADS = 16384 };                 // (as many as 16 bit corner numbers reach)

typedef struct { GLuint b; const uint8_t * p; int stride; bool on; } Attr;

static struct {
    int version;
    bool vaos;
    GLuint prog[3];
    GLint u_m[3], u_t[3], u_r;
    int now;                            // the program in use (-1: none yet)
    float set_m[3][16], set_t[3][4], set_r;     // what each has in it
    bool has_m[3], has_t[3];
    bool shape;                         // (the third: one colour)

    bool test;                          // the alpha test
    float ref;
    bool blend, depth, cull, scissor, offset;
    GLenum b_src, b_dst, d_func, cull_which, front;
    signed char d_mask;
    int view[4];

    float proj[16], model[16], tex[4];  // (the texture's matrix: how much of each, and from where)
    float mvp[16];
    bool mvp_old;
    GLenum mode;

    GLuint bound;                       // the picture
    GLuint array, index;                // the buffers asked for (GL's own names for them)
    Attr a[ATTRS];
    float colour[4];

    GLuint quad_idx;
    int ring;
} W;

// ------------------------------------------------------------------------------------ what the attributes point at

// a draw's three arrays and its corners' numbers, all of them in buffers: an object of the card's own for each, asked for by one name
typedef struct { uint32_t key[8]; GLuint vao; } Vao;
enum { VAOS = 8192 };
static Vao vao[VAOS];
static int vao_n;
static GLuint vao_now, vao_loose;       // the one in use; and the one whose pointers are set for each draw

static GLuint real_array;               // (what's really bound)
static struct { GLuint b; uint32_t at; int stride; bool on; } loose[ATTRS];
static GLuint loose_idx;

static void use_vao(GLuint v)
{
    if (W.vaos && v != vao_now)
        glBindVertexArray(v), vao_now = v;
}

static void bind_array(GLuint b)
{
    if (b != real_array)
        glBindBuffer(GL_ARRAY_BUFFER, b), real_array = b;
}

static void bind_index(GLuint b)        // (belongs to the object in use)
{
    if (b != loose_idx)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b), loose_idx = b;
}

static void point(int i, GLuint b, uint32_t at, int stride)
{
    if (i == COL)
        glVertexAttribPointer(COL, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void *)(uintptr_t)at);
    else
        glVertexAttribPointer(i, i == POS ? 3 : 2, GL_FLOAT, GL_FALSE, stride, (const void *)(uintptr_t)at);
    (void)b;
}

static void loose_point(int i, GLuint b, uint32_t at, int stride)
{
    if (!loose[i].on)
        glEnableVertexAttribArray(i), loose[i].on = true;
    if (loose[i].b == b && loose[i].at == at && loose[i].stride == stride)
        return;
    bind_array(b);
    point(i, b, at, stride);
    loose[i].b = b, loose[i].at = at, loose[i].stride = stride;
}

static void loose_colour(void)
{
    if (loose[COL].on)
        glDisableVertexAttribArray(COL), loose[COL].on = false;
}

static uint32_t mix(const uint32_t k[8])
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 8; i++)
        h = (h ^ k[i]) * 16777619u, h ^= h >> 15;
    return h;
}

// the object for these places, made the first time; 0: no room for more (set by hand then)
static GLuint vao_for(const uint32_t k[8])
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
                glEnableVertexAttribArray(i);
                bind_array(b[i]);
                point(i, b[i], at[i], stride[i]);
            }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, k[7]);
        return v;
    }
    return 0;
}

static void vao_forget(GLuint b)
{
    // (all of a model's go at once: the table's made again out of those left)
    static Vao keep[VAOS];
    int n = 0, gone = 0;
    for (int i = 0; i < VAOS; i++) {
        if (!vao[i].vao)
            continue;
        const uint32_t * k = vao[i].key;
        if (k[0] == b || k[2] == b || k[5] == b || k[7] == b) {
            if (vao_now == vao[i].vao)
                use_vao(vao_loose);
            glDeleteVertexArrays(1, &vao[i].vao);
            gone++;
        } else
            keep[n++] = vao[i];
    }
    if (!gone)
        return;
    memset(vao, 0, sizeof(vao));
    vao_n = n;
    for (int i = 0; i < n; i++) {
        uint32_t h = mix(keep[i].key) & (VAOS - 1);
        while (vao[h].vao)
            h = (h + 1) & (VAOS - 1);
        vao[h] = keep[i];
    }
}

// ------------------------------------------------------------------------------------ a frame's own corners

// buffers written from the front as the frame goes, new places every time: nothing the card is still reading is touched
typedef struct { GLuint b[16]; int size, n, at; } Ring;
static Ring ring_v[RINGS], ring_i[RINGS], ring_q[RINGS];

static GLuint ring_room(Ring * r, GLenum target, int bytes, int size, uint32_t * at)
{
    if (r->n > 0 && r->at + bytes > r->size)
        r->n++, r->at = 0;
    if (r->n == 0)
        r->n = 1, r->at = 0;
    if (r->n > 16)
        r->n = 16, r->at = 0;           // (24 MB in one frame: written over, wrong for that frame and no longer)
    if (!r->b[r->n - 1]) {
        r->size = size;
        glGenBuffers(1, &r->b[r->n - 1]);
        if (target == GL_ARRAY_BUFFER)
            bind_array(r->b[r->n - 1]);
        else
            bind_index(r->b[r->n - 1]);
        glBufferData(target, size, NULL, GL_DYNAMIC_DRAW);
    }
    *at = (uint32_t)r->at;
    r->at += (bytes + 3) & ~3;
    return r->b[r->n - 1];
}

static bool big(int bytes, int size)
{
    return bytes > size;
}

// ------------------------------------------------------------------------------------ a draw

static void mul(float * o, const float * a, const float * b)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

static void ready(void)
{
    const int p = W.shape ? 2 : W.test;
    if (W.now != p)
        glUseProgram(W.prog[p]), W.now = p;
    if (W.mvp_old)
        mul(W.mvp, W.proj, W.model), W.mvp_old = false;
    if (!W.has_m[p] || memcmp(W.set_m[p], W.mvp, sizeof(W.mvp))) {
        glUniformMatrix4fv(W.u_m[p], 1, GL_FALSE, W.mvp);
        memcpy(W.set_m[p], W.mvp, sizeof(W.mvp)), W.has_m[p] = true;
    }
    if (!W.has_t[p] || memcmp(W.set_t[p], W.tex, sizeof(W.tex))) {
        glUniform4f(W.u_t[p], W.tex[0], W.tex[1], W.tex[2], W.tex[3]);
        memcpy(W.set_t[p], W.tex, sizeof(W.tex)), W.has_t[p] = true;
    }
    if (p == 1 && W.set_r != W.ref)
        glUniform1f(W.u_r, W.ref), W.set_r = W.ref;
}

static void set_colour(void)
{
    static float was[4] = {-1, -1, -1, -1};
    if (memcmp(was, W.colour, sizeof(was)))
        glVertexAttrib4fv(COL, W.colour), memcpy(was, W.colour, sizeof(was));
}

void wg_shape(bool on)
{
    W.shape = on;
}

void wg_quads(const void * corners, int n)
{
    const uint8_t * from = corners;
    ready();
    use_vao(vao_loose);
    while (n > 0) {
        const int k = n > QUADS ? QUADS : n;
        uint32_t at;
        const GLuint b = ring_room(&ring_q[W.ring], GL_ARRAY_BUFFER, k * 96, QUADS * 96, &at);
        bind_array(b);
        glBufferSubData(GL_ARRAY_BUFFER, at, k * 96, from);
        // (the pointers stay where they are for the whole buffer: which quad it starts at is in the corners' numbers)
        loose_point(POS, b, 0, 24);
        loose_point(UV, b, 12, 24);
        loose_point(COL, b, 20, 24);
        bind_index(W.quad_idx);
        glDrawElements(GL_TRIANGLES, k * 6, GL_UNSIGNED_SHORT, (const void *)(uintptr_t)(at / 96 * 12));
        from += k * 96, n -= k;
    }
}

void wgDrawElements(GLenum mode, GLsizei n, GLenum type, const void * idx)
{
    if (n <= 0)
        return;
    ready();
    const bool in_card = W.a[POS].b && W.a[UV].b && (W.a[COL].b || !W.a[COL].on) && W.index;
    if (in_card && W.vaos) {
        const uint32_t k[8] = {W.a[POS].b, (uint32_t)(uintptr_t)W.a[POS].p, W.a[UV].b, (uint32_t)(uintptr_t)W.a[UV].p, (uint32_t)W.a[UV].stride,
                               W.a[COL].on ? W.a[COL].b : 0, W.a[COL].on ? (uint32_t)(uintptr_t)W.a[COL].p : 0, W.index};
        const GLuint v = W.a[POS].stride == 12 && (!W.a[COL].on || W.a[COL].stride == 4) ? vao_for(k) : 0;
        if (v) {
            use_vao(v);
            if (!W.a[COL].on)
                set_colour();
            glDrawElements(mode, n, type, idx);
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
    enum { VROOM = 1 << 21, IROOM = 1 << 19 };
    static GLuint huge_v, huge_i;       // (more than a ring holds: one of its own, made new each time)
    for (int i = 0; i < ATTRS; i++) {
        if (!W.a[i].on) {
            loose_colour();
            set_colour();
            continue;
        }
        if (W.a[i].b) {
            loose_point(i, W.a[i].b, (uint32_t)(uintptr_t)W.a[i].p, W.a[i].stride);
            continue;
        }
        const int stride = W.a[i].stride ? W.a[i].stride : size[i], bytes = top * stride + size[i];
        if (stride > size[i] && i == UV && W.a[POS].on && !W.a[POS].b && W.a[i].p > W.a[POS].p && W.a[i].p < W.a[POS].p + W.a[POS].stride) {
            // (between the places' own: there with them already)
            loose_point(i, loose[POS].b, loose[POS].at + (uint32_t)(W.a[i].p - W.a[POS].p), stride);
            continue;
        }
        uint32_t at = 0;
        GLuint b;
        if (big(bytes, VROOM)) {
            if (!huge_v)
                glGenBuffers(1, &huge_v);
            b = huge_v;
            bind_array(b);
            glBufferData(GL_ARRAY_BUFFER, bytes, W.a[i].p, GL_DYNAMIC_DRAW);
        } else {
            b = ring_room(&ring_v[W.ring], GL_ARRAY_BUFFER, bytes, VROOM, &at);
            bind_array(b);
            glBufferSubData(GL_ARRAY_BUFFER, at, bytes, W.a[i].p);
        }
        loose_point(i, b, at, stride);
    }
    if (W.index) {
        bind_index(W.index);
        glDrawElements(mode, n, type, idx);
        return;
    }
    const int bytes = n * 2;
    uint32_t at = 0;
    if (big(bytes, IROOM)) {
        if (!huge_i)
            glGenBuffers(1, &huge_i);
        bind_index(huge_i);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes, idx, GL_DYNAMIC_DRAW);
    } else {
        const GLuint b = ring_room(&ring_i[W.ring], GL_ELEMENT_ARRAY_BUFFER, bytes, IROOM, &at);
        bind_index(b);
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, at, bytes, idx);
    }
    glDrawElements(mode, n, type, (const void *)(uintptr_t)at);
}

void wg_frame(void)
{
    W.ring = (W.ring + 1) % RINGS;
    ring_v[W.ring].n = ring_i[W.ring].n = ring_q[W.ring].n = 0;
    ring_v[W.ring].at = ring_i[W.ring].at = ring_q[W.ring].at = 0;
}

// ------------------------------------------------------------------------------------ the state, each said once

static void flip(bool * was, bool on, GLenum what)
{
    if (*was == on)
        return;
    *was = on;
    if (on)
        glEnable(what);
    else
        glDisable(what);
}

static void able(GLenum what, bool on)
{
    switch (what) {
    case GL_ALPHA_TEST: W.test = on; break;
    case GL_BLEND: flip(&W.blend, on, what); break;
    case GL_DEPTH_TEST: flip(&W.depth, on, what); break;
    case GL_CULL_FACE: flip(&W.cull, on, what); break;
    case GL_SCISSOR_TEST: flip(&W.scissor, on, what); break;
    case GL_POLYGON_OFFSET_FILL: flip(&W.offset, on, what); break;
    default: break;                     // (GL_TEXTURE_2D: always; what isn't there isn't missed)
    }
}

void wgEnable(GLenum what) { able(what, true); }
void wgDisable(GLenum what) { able(what, false); }

static int which(GLenum what)
{
    return what == GL_VERTEX_ARRAY ? POS : what == GL_TEXTURE_COORD_ARRAY ? UV : COL;
}

void wgEnableClientState(GLenum what) { W.a[which(what)].on = true; }
void wgDisableClientState(GLenum what) { W.a[which(what)].on = false; }

void wgAlphaFunc(GLenum how, float ref)
{
    (void)how;                          // (GL_GREATER, always)
    W.ref = ref;
}

void wgBlendFunc(GLenum src, GLenum dst)
{
    if (src != W.b_src || dst != W.b_dst)
        glBlendFunc(src, dst), W.b_src = src, W.b_dst = dst;
}

void wgDepthMask(GLboolean on)
{
    if (W.d_mask != (signed char)on)
        glDepthMask(on), W.d_mask = (signed char)on;
}

void wgDepthFunc(GLenum how)
{
    if (W.d_func != how)
        glDepthFunc(how), W.d_func = how;
}

void wgCullFace(GLenum face)
{
    if (W.cull_which != face)
        glCullFace(face), W.cull_which = face;
}

void wgFrontFace(GLenum way)
{
    if (W.front != way)
        glFrontFace(way), W.front = way;
}

void wgColor4f(float r, float g, float b, float a)
{
    W.colour[0] = r, W.colour[1] = g, W.colour[2] = b, W.colour[3] = a;
}

void wgViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (x != W.view[0] || y != W.view[1] || w != W.view[2] || h != W.view[3])
        glViewport(x, y, w, h), W.view[0] = x, W.view[1] = y, W.view[2] = w, W.view[3] = h;
}

void wgTexEnvi(GLenum a, GLenum b, GLint c) { (void)a, (void)b, (void)c; }
GLenum wgGetError(void) { return GL_NO_ERROR; }         // (the browser asks the card and waits for its answer: never in a frame)

// ------------------------------------------------------------------------------------ matrices

static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

void wgMatrixMode(GLenum mode) { W.mode = mode; }

void wgLoadMatrixf(const float * m)
{
    if (W.mode == GL_TEXTURE) {
        W.tex[0] = m[0], W.tex[1] = m[5], W.tex[2] = m[12], W.tex[3] = m[13];
        return;
    }
    memcpy(W.mode == GL_PROJECTION ? W.proj : W.model, m, sizeof(W.model));
    W.mvp_old = true;
}

void wgLoadIdentity(void) { wgLoadMatrixf(ident); }

static void times(const float * m)
{
    if (W.mode == GL_TEXTURE)
        return;
    float * to = W.mode == GL_PROJECTION ? W.proj : W.model, o[16];
    mul(o, to, m);
    memcpy(to, o, sizeof(o));
    W.mvp_old = true;
}

void wgOrtho(double l, double r, double b, double t, double n, double f)
{
    const float m[16] = {(float)(2 / (r - l)), 0, 0, 0, 0, (float)(2 / (t - b)), 0, 0, 0, 0, (float)(-2 / (f - n)), 0,
                         (float)(-(r + l) / (r - l)), (float)(-(t + b) / (t - b)), (float)(-(f + n) / (f - n)), 1};
    times(m);
}

void wgTranslatef(float x, float y, float z)
{
    const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
    times(m);
}

void wgScalef(float x, float y, float z)
{
    const float m[16] = {x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1};
    times(m);
}

// ------------------------------------------------------------------------------------ pictures and buffers

void wgBindTexture(GLenum target, GLuint t)
{
    if (t != W.bound)
        glBindTexture(target, t), W.bound = t;
}

void wgDeleteTextures(GLsizei n, const GLuint * t)
{
    for (int i = 0; i < n; i++)
        if (t[i] == W.bound)
            W.bound = 0;
    glDeleteTextures(n, t);
}

void wgBindBuffer(GLenum target, GLuint b)
{
    if (target == GL_ELEMENT_ARRAY_BUFFER)
        W.index = b;
    else
        W.array = b;
}

static void really(GLenum target)
{
    use_vao(vao_loose);                 // (the corners' numbers are the object's in use: never one of the kept ones')
    if (target == GL_ELEMENT_ARRAY_BUFFER)
        bind_index(W.index);
    else
        bind_array(W.array);
}

void wgBufferData(GLenum target, ptrdiff_t size, const void * data, GLenum use)
{
    really(target);
    glBufferData(target, size, data, use);
}

void wgBufferSubData(GLenum target, ptrdiff_t at, ptrdiff_t size, const void * data)
{
    really(target);
    glBufferSubData(target, at, size, data);
}

void wgDeleteBuffers(GLsizei n, const GLuint * b)
{
    use_vao(vao_loose);
    for (int i = 0; i < n; i++) {
        if (!b[i])
            continue;
        if (W.vaos)
            vao_forget(b[i]);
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

void wgVertexPointer(GLint size, GLenum type, GLsizei stride, const void * p)
{
    (void)size, (void)type;
    W.a[POS].b = W.array, W.a[POS].p = p, W.a[POS].stride = stride;
}

void wgTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void * p)
{
    (void)size, (void)type;
    W.a[UV].b = W.array, W.a[UV].p = p, W.a[UV].stride = stride;
}

void wgColorPointer(GLint size, GLenum type, GLsizei stride, const void * p)
{
    (void)size, (void)type;
    W.a[COL].b = W.array, W.a[COL].p = p, W.a[COL].stride = stride;
}

// ------------------------------------------------------------------------------------ pictures drawn into

static struct { int w, h; GLuint depth; } deep[8];

unsigned wg_target(unsigned tex, int w, int h)
{
    int at = 0;
    while (at < 8 && deep[at].depth && (deep[at].w != w || deep[at].h != h))
        at++;
    if (at == 8)
        return 0;
    if (!deep[at].depth) {
        glGenRenderbuffers(1, &deep[at].depth);
        glBindRenderbuffer(GL_RENDERBUFFER, deep[at].depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        deep[at].w = w, deep[at].h = h;
    }
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, deep[at].depth);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        glDeleteFramebuffers(1, &fb);
        return 0;
    }
    return fb;
}

void wg_target_free(unsigned fbo)
{
    GLuint f = fbo;
    glDeleteFramebuffers(1, &f);
}

void wg_target_on(unsigned fbo)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

// ------------------------------------------------------------------------------------ the start

int wg_version(void) { return W.version; }

bool wg_has(const char * extension)
{
    return emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), extension);
}

static GLuint shader(GLenum kind, const char * head, const char * text)
{
    const GLuint s = glCreateShader(kind);
    const char * both[2] = {head, text};
    glShaderSource(s, 2, both, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char why[400] = "";
        glGetShaderInfoLog(s, sizeof(why), NULL, why);
        fprintf(stderr, "webgl: a shader: %s\n", why);
    }
    return s;
}

bool wg_init(void)
{
    static const char * const vs =
        "attribute vec3 p; attribute vec2 t; attribute vec4 c; uniform mat4 m; uniform vec4 k; varying vec2 u; varying vec4 v;\n"
        "void main() { gl_Position = m * vec4(p, 1.0); u = t * k.xy + k.zw; v = c; }\n";
    static const char * const fs =
        "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
        "uniform sampler2D s; varying vec2 u; varying lowp vec4 v;\n"
        "#ifdef TEST\nuniform mediump float r;\n#endif\n"
        "void main() {\n#ifdef SHAPE\ngl_FragColor = vec4(v.rgb, v.a * texture2D(s, u).a);\n#else\nlowp vec4 a = texture2D(s, u) * v;\n"
        "#ifdef TEST\nif (a.a <= r) discard;\n#endif\ngl_FragColor = a;\n#endif\n}\n";
    memset(&W, 0, sizeof(W));
    const char * said = (const char *)glGetString(GL_VERSION);
    W.version = said && strstr(said, "OpenGL ES 3") ? 2 : 1;
    W.vaos = W.version == 2 || wg_has("OES_vertex_array_object");
    const GLuint v = shader(GL_VERTEX_SHADER, "", vs);
    for (int i = 0; i < 3; i++) {
        const GLuint f = shader(GL_FRAGMENT_SHADER, i == 1 ? "#define TEST\n" : i ? "#define SHAPE\n" : "", fs);
        const GLuint p = W.prog[i] = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glBindAttribLocation(p, POS, "p");
        glBindAttribLocation(p, UV, "t");
        glBindAttribLocation(p, COL, "c");
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            fprintf(stderr, "webgl: the program didn't link\n");
            return false;
        }
        W.u_m[i] = glGetUniformLocation(p, "m");
        W.u_t[i] = glGetUniformLocation(p, "k");
        if (i == 1)
            W.u_r = glGetUniformLocation(p, "r");
        glUseProgram(p);
        glUniform1i(glGetUniformLocation(p, "s"), 0);
    }
    W.now = 2;
    W.set_r = -1;
    memcpy(W.proj, ident, sizeof(ident)), memcpy(W.model, ident, sizeof(ident));
    W.mvp_old = true;
    W.tex[0] = W.tex[1] = 1;
    W.mode = GL_MODELVIEW;
    W.colour[0] = W.colour[1] = W.colour[2] = W.colour[3] = 1;
    // (as WebGL starts)
    W.b_src = GL_ONE, W.b_dst = GL_ZERO, W.d_func = GL_LESS, W.cull_which = GL_BACK, W.front = GL_CCW, W.d_mask = 1;
    W.view[2] = -1;
    if (W.vaos) {
        glGenVertexArrays(1, &vao_loose);
        use_vao(vao_loose);
    }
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
    fprintf(stderr, "webgl: version %d, %s\n", W.version, W.vaos ? "with vertex array objects" : "without vertex array objects");
    return true;
}
