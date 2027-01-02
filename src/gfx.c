#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <vitaGL.h>
#include <malloc.h>
#include <psp2/gxm.h>
#elif (defined(__ANDROID__) || defined(GHV_GLES)) && !defined(GHV_ES3)
// a phone's OpenGL ES 1.1: the same fixed-function calls
#include <GLES/gl.h>
#define glOrtho glOrthof
#elif defined(__EMSCRIPTEN__)
#include "gl_web.h"         // (tools/web: those same calls, straight onto WebGL)
#elif defined(GHV_CORE)
#include "gl_core.h"        // (and on OpenGL's core profile: a console's driver has no other)
#else
#include <GL/gl.h>
#endif
// Windows' own gl.h stops at OpenGL 1.1: these two came after
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif
#include "gfx.h"
#include "bakefs.h"
#include "plat.h"
#include <pthread.h>
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STB_IMAGE_IMPLEMENTATION
#include "ext/stb_image.h"

#define MAX_QUADS 4096

typedef struct {
    float x, y, z;
    float u, v;
    uint32_t c;
#ifdef GHV_CORE
    uint32_t how;               // which of the batch's pictures it's cut from; + 128: it's added on
#endif
} Vtx;

#ifdef __vita__
// vitaGL copies each array it's given from its first number to its last, and goes through every index for the highest: one array of all three was
// copied three times a draw. Each its own here, tight, and drawn as its own quads
static float q_xyz[MAX_QUADS * 4][3], q_uv[MAX_QUADS * 4][2];
static uint32_t q_col[MAX_QUADS * 4];
#else
static Vtx verts[MAX_QUADS * 4];
#endif
static uint16_t indices[MAX_QUADS * 6];
static int quad_count;
static Tex * current_tex;
static Tex * white;
static int current_blend = -1;
static long long copy_bytes;    // (see gfx_copy_bytes)
static int draw_calls;

#ifdef GHV_CORE
// A batch here is as many pictures as the card takes at once, and what's added on together with what's laid over (gc_quads): the gauge's lamps, the notes and the flames go from one to the other all the time,
// each time was a draw, and a PS5's driver wants 33 millionths of a second for one
static Tex * q_tex[32];
static int q_ntex, q_modes;             // (q_modes: 1 some are laid over, 2 some are added on, 4 mixed some other way)
static void blend_tell(int mode);
static uint32_t quad_how(void);
#define BEFORE_STATE() gfx_flush()      // (what's drawn another way from here on: what's waiting goes first. It went by itself, at the last change of a picture)
#else
#define BEFORE_STATE() ((void)0)
#endif

// ---------------------------------------------------------------------------------------- buffers the GPU keeps
// What never changes (a venue's shape, a model's texture places and triangles) handed over once instead of every
// frame: vitaGL and a phone's driver copy client arrays at every draw. Where buffers can't be had (an old driver),
// every draw gives its arrays as before
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#endif
#if defined(__vita__) || defined(GHV_ES) || defined(__EMSCRIPTEN__)
#define vbo_gen glGenBuffers
#define vbo_bind glBindBuffer
#define vbo_data glBufferData
#define vbo_sub glBufferSubData
#define vbo_del glDeleteBuffers
static bool vbo_ready(void)
{
    return true;
}
#else
#ifndef APIENTRY
#define APIENTRY
#endif
typedef void (APIENTRY * VboGen)(GLsizei, GLuint *);
typedef void (APIENTRY * VboBind)(GLenum, GLuint);
typedef void (APIENTRY * VboData)(GLenum, ptrdiff_t, const void *, GLenum);
typedef void (APIENTRY * VboSub)(GLenum, ptrdiff_t, ptrdiff_t, const void *);
typedef void (APIENTRY * VboDel)(GLsizei, const GLuint *);
static VboGen vbo_gen;
static VboBind vbo_bind;
static VboData vbo_data;
static VboSub vbo_sub;
static VboDel vbo_del;
static bool vbo_ready(void)
{
    static int tried;
    if (!tried) {
        tried = 1;
        if (!getenv("GHV_NO_VBO")) {
            vbo_gen = (VboGen)plat_gl_proc("glGenBuffers");
            vbo_bind = (VboBind)plat_gl_proc("glBindBuffer");
            vbo_data = (VboData)plat_gl_proc("glBufferData");
            vbo_sub = (VboSub)plat_gl_proc("glBufferSubData");
            vbo_del = (VboDel)plat_gl_proc("glDeleteBuffers");
        }
    }
    return vbo_gen && vbo_bind && vbo_data && vbo_sub && vbo_del;
}
#endif
static pthread_mutex_t vbo_lock = PTHREAD_MUTEX_INITIALIZER;
// let go of off the drawing thread (a model freed elsewhere): deleted at the next frame. As many as there are: it held
// 512, and a World Tour rocker has up to 45 parts of two or three buffers each - a band, a venue or the menu stage let
// go at once lost the rest, never deleted, and every song took more of the Vita's graphics memory for good (until its
// models came out exploded, their pictures missing, and it crashed)
static unsigned * vbo_dead;
static int vbo_dead_n, vbo_dead_cap;

unsigned gfx_vbo(const void * data, size_t bytes, bool index)
{
    if (!data || !bytes || !vbo_ready())
        return 0;
#ifdef __vita__
    // no buffer without room for it and the frame's own: the part is drawn from main memory instead
    if (vglMemFree(VGL_MEM_ALL) < bytes + (12u << 20))
        return 0;
#endif
    GLuint id = 0;
    glGetError();
    vbo_gen(1, &id);
    if (!id)
        return 0;
    GLenum target = index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
    vbo_bind(target, id);
    vbo_data(target, (ptrdiff_t)bytes, data, GL_STATIC_DRAW);
    vbo_bind(target, 0);
    if (glGetError() != GL_NO_ERROR) {
        // (refused - out of memory: a buffer that isn't there drew its triangles out of whatever was, the model
        // exploded into spikes) the part from main memory instead
        vbo_del(1, &id);
        return 0;
    }
    return id;
}

// a buffer written again every few frames (a rocker's pose): room for bytes, nothing in it yet
unsigned gfx_vbo_stream(size_t bytes)
{
    if (!bytes || !vbo_ready())
        return 0;
#ifdef __vita__
    if (vglMemFree(VGL_MEM_ALL) < bytes + (12u << 20))
        return 0;
#endif
    GLuint id = 0;
    glGetError();
    vbo_gen(1, &id);
    if (!id)
        return 0;
    vbo_bind(GL_ARRAY_BUFFER, id);
    vbo_data(GL_ARRAY_BUFFER, (ptrdiff_t)bytes, NULL, GL_DYNAMIC_DRAW);
    vbo_bind(GL_ARRAY_BUFFER, 0);
    if (glGetError() != GL_NO_ERROR) {
        vbo_del(1, &id);
        return 0;
    }
    return id;
}

// where a stream's buffer is, to write straight into (the Vita: the GPU reads the same memory; never while one of the last three frames is
// drawn from it). NULL elsewhere: gfx_vbo_update sends it. Asked once, as it's made, and never updated through GL after: vitaGL gives a buffer
// drawn in the last four frames new memory on an update, or on being asked again, and the old place is somebody else's
void * gfx_vbo_at(unsigned id)
{
#ifdef __vita__
    if (!id)
        return NULL;
    vbo_bind(GL_ARRAY_BUFFER, id);
    void * at = glMapBuffer(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
    if (at)
        glUnmapBuffer(GL_ARRAY_BUFFER);
    vbo_bind(GL_ARRAY_BUFFER, 0);
    return at;
#else
    (void)id;
    return NULL;
#endif
}

void gfx_vbo_update(unsigned id, const void * data, size_t bytes)
{
    if (!id || !vbo_ready())
        return;
    vbo_bind(GL_ARRAY_BUFFER, id);
    vbo_sub(GL_ARRAY_BUFFER, 0, (ptrdiff_t)bytes, data);
    vbo_bind(GL_ARRAY_BUFFER, 0);
}

void gfx_vbo_free(unsigned id)
{
    if (!id)
        return;
    pthread_mutex_lock(&vbo_lock);
    if (vbo_dead_n == vbo_dead_cap) {
        int cap = vbo_dead_cap ? vbo_dead_cap * 2 : 1024;
        unsigned * n = realloc(vbo_dead, (size_t)cap * sizeof(*n));
        if (n)
            vbo_dead = n, vbo_dead_cap = cap;
    }
    if (vbo_dead_n < vbo_dead_cap)
        vbo_dead[vbo_dead_n++] = id;
    pthread_mutex_unlock(&vbo_lock);
}

static void vbo_reap(void)
{
    pthread_mutex_lock(&vbo_lock);
    if (vbo_dead_n && vbo_ready()) {
        GLuint ids[256];
        for (int at = 0; at < vbo_dead_n;) {
            int n = vbo_dead_n - at > 256 ? 256 : vbo_dead_n - at;
            for (int i = 0; i < n; i++)
                ids[i] = vbo_dead[at + i];
            vbo_del(n, ids);
            at += n;
        }
    }
    vbo_dead_n = 0;
    pthread_mutex_unlock(&vbo_lock);
}

void gfx_init(void)
{
#ifdef __EMSCRIPTEN__
    wg_init();
#endif
    for (int i = 0; i < MAX_QUADS; i++) {
        indices[i * 6 + 0] = i * 4 + 0;
        indices[i * 6 + 1] = i * 4 + 1;
        indices[i * 6 + 2] = i * 4 + 2;
        indices[i * 6 + 3] = i * 4 + 2;
        indices[i * 6 + 4] = i * 4 + 3;
        indices[i * 6 + 5] = i * 4 + 0;
    }
    uint8_t px[4 * 4 * 4];
    memset(px, 255, sizeof(px));
    white = tex_rgba(px, 4, 4, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    gfx_blend(BLEND_ALPHA);
}

// the next mip level: a 2x2 box filter, the colours weighted by alpha so transparent edges don't darken the sprites
static uint8_t * half_size(const uint8_t * src, int w, int h)
{
    int w2 = w / 2, h2 = h / 2;
    uint8_t * dst = malloc((size_t)w2 * h2 * 4);
    if (!dst)
        return NULL;                    // (whoever asked stops at the level before)
    // (its divisions as multiplications: the Vita's processor has no divide, and three a pixel were most of this. 2^32 / a and one more: exact for all that's divided here, under
    // 2^18 by at most 1020)
    static uint32_t inv[1021];
    static int inv_ok;
    if (!__atomic_load_n(&inv_ok, __ATOMIC_ACQUIRE)) {
        for (uint32_t a = 2; a <= 1020; a++)
            inv[a] = (uint32_t)(0x100000000ull / a) + 1;
        __atomic_store_n(&inv_ok, 1, __ATOMIC_RELEASE);
    }
    for (int y = 0; y < h2; y++) {
        const uint8_t * p = src + (size_t)y * 2 * w * 4, * q = p + (size_t)w * 4;
        uint8_t * d = dst + (size_t)y * w2 * 4;
        for (int x = 0; x < w2; x++, d += 4, p += 8, q += 8) {
            const unsigned a0 = p[3], a1 = p[7], a2 = q[3], a3 = q[7], a = a0 + a1 + a2 + a3;
            if (a == 1020 || a == 0)            // (solid, or clear all four: as they are)
                for (int c = 0; c < 3; c++)
                    d[c] = (uint8_t)((p[c] + p[4 + c] + q[c] + q[4 + c] + 2u) / 4);
            else {
                const uint32_t k = inv[a];
                for (int c = 0; c < 3; c++) {
                    const uint32_t s = p[c] * a0 + p[4 + c] * a1 + q[c] * a2 + q[4 + c] * a3 + a / 2;
                    d[c] = (uint8_t)(a > 1 ? (uint32_t)((uint64_t)s * k >> 32) : s);
                }
            }
            d[3] = (uint8_t)((a + 2) / 4);
        }
    }
    return dst;
}

// how much of a picture an alpha test at `ref` keeps (an alpha a pixel, scaled by k)
static float coverage(const uint8_t * px, int n, float k, int ref)
{
    int kept = 0;
    for (int i = 0; i < n; i++)
        kept += px[i * 4 + 3] * k > ref;
    return (float)kept / (n ? n : 1);
}

// a smaller level's alpha scaled so the alpha test keeps as much of it as of the full size: averaged, thin cut-out
// strands (hair, lashes) fall under the test and vanish when the texture's drawn small or at a slant
static void keep_coverage(uint8_t * px, int w, int h, float want)
{
    const int ref = 115;                // the band's alpha test (0.45)
    int n = w * h;
    if (want <= 0 || want >= 1 || n < 1)
        return;
    // (how many of each alpha there are: gone through once, not once a try)
    int many[256] = {0};
    for (int i = 0; i < n; i++)
        many[px[i * 4 + 3]]++;
    float lo = 1, hi = 4;
    for (int it = -1; it < 10; it++) {
        const float mid = it < 0 ? 1 : (lo + hi) / 2;
        int kept = 0;
        for (int v = 0; v < 256; v++)
            kept += v * mid > ref ? many[v] : 0;
        const bool enough = (float)kept / n >= want;
        if (it < 0 && enough)
            return;
        if (it >= 0)
            *(enough ? &hi : &lo) = mid;
    }
    uint8_t to[256];
    for (int v = 0; v < 256; v++) {
        const int a = (int)(v * hi + 0.5f);
        to[v] = (uint8_t)(a > 255 ? 255 : a);
    }
    for (int i = 0; i < n; i++)
        px[i * 4 + 3] = to[px[i * 4 + 3]];
}

#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
// A phone or a browser short of memory (2 GB, or a 32 bit phone) has its solid pictures at 16 bits a pixel, their steps dithered away: half the memory (a song's
// were 160 MB there), and half of what its graphics fetch for every pixel. What's drawn into, and what has holes in it, stays as it was
static bool tex_keep;                   // (this one stays whatever the device)
static bool tex_thin(void)
{
    static int thin = -1;
    if (thin < 0)
        thin = getenv("GHV_TEX16") ? atoi(getenv("GHV_TEX16")) : sizeof(void *) == 4 && !plat_page() ? 1 : plat_memory_mb() > 0 && plat_memory_mb() <= 2600;
    return thin && !tex_keep;
}

static bool tex_solid(const uint8_t * px, int n)
{
    for (int i = 0; i < n; i++)
        if (px[i * 4 + 3] < 255)
            return false;
    return true;
}

static bool tex_now16;                  // (the picture being sent: at 16 bits)
static void put_level(int level, int w, int h, const uint8_t * px)
{
    uint16_t * q = tex_now16 ? malloc((size_t)w * h * 2 + 2) : NULL;
    if (tex_now16 && !q)
        return;
    if (!q) {
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        return;
    }
    static const uint8_t step[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t * c = px + ((size_t)y * w + x) * 4;
            const int d = step[y & 3][x & 3], r = (c[0] + d) >> 3, g = (c[1] + d / 2) >> 2, b = (c[2] + d) >> 3;
            q[(size_t)y * w + x] = (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b));
        }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glTexImage2D(GL_TEXTURE_2D, level, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, q);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    free(q);
}
#endif

// A picture's smaller sizes made ahead of its upload (on another core: no graphics call here): how many
static int mip_make(const uint8_t * px, int w, int h, uint8_t * lv[14])
{
    float cover = 0;
    {
        int n = w * h, part = 0;
        for (int i = 0; i < n; i++)
            part += px[i * 4 + 3] > 8 && px[i * 4 + 3] < 247;
        if (part > n / 200)
            cover = coverage(px, n, 1, 115);
    }
    int n = 0;
    for (const uint8_t * cur = px; n < 14; cur = lv[n++]) {
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
        if (w <= 1 && h <= 1)
            break;
        if (w > 1 && h > 1)
            lv[n] = half_size(cur, w, h);
        else {
            const int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
            lv[n] = malloc((size_t)nw * nh * 4);
            for (int i = 0; lv[n] && i < nw * nh; i++)
                memcpy(lv[n] + i * 4, cur + (size_t)i * 2 * 4, 4);
        }
#else
        if (w <= 1 || h <= 1)
            break;
        lv[n] = half_size(cur, w, h);
#endif
        if (!lv[n])
            break;
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
        keep_coverage(lv[n], w, h, cover);
    }
    return n;
}

static void mip_put(uint8_t * const * lv, int n, int w, int h)
{
#ifdef __vita__
    glGenerateMipmap(GL_TEXTURE_2D);
    sceGxmTransferFinish();
#endif
    for (int i = 0; i < n; i++) {
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
        put_level(i + 1, w, h, lv[i]);
#elif defined(__vita__)
        glTexSubImage2D(GL_TEXTURE_2D, i + 1, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, lv[i]);
#else
        glTexImage2D(GL_TEXTURE_2D, i + 1, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, lv[i]);
#endif
    }
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, n);
#endif
}

// (the picture tex_rgba's given has its smaller sizes made already)
static uint8_t * const * mip_ready;
static int mip_ready_n;

// every level down to where a side is 1 pixel, as vitaGL lays its chains out
static void upload_mipmaps(const uint8_t * px, int w, int h)
{
    // the cut-out share of the full picture, kept on every level (none to keep for an opaque one)
    float cover = 0;
    {
        int n = w * h, part = 0;
        for (int i = 0; i < n; i++)
            part += px[i * 4 + 3] > 8 && px[i * 4 + 3] < 247;
        if (part > n / 200)
            cover = coverage(px, n, 1, 115);
    }
#ifdef __vita__
    // vitaGL makes the chain with its own quick downscale (the top level just point-sampled), then gets ours
    glGenerateMipmap(GL_TEXTURE_2D);
    sceGxmTransferFinish();
#endif
    const uint8_t * cur = px;
    uint8_t * owned = NULL;
    int level = 0;
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    // ES and WebGL 1 want the whole chain, down to one pixel (there's no "last level"): a side that's reached 1 stays there
    while (w > 1 || h > 1) {
        uint8_t * next;
        if (w > 1 && h > 1)
            next = half_size(cur, w, h);
        else {
            int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
            next = malloc((size_t)nw * nh * 4);
            for (int i = 0; next && i < nw * nh; i++)
                memcpy(next + i * 4, cur + (size_t)i * 2 * 4, 4);
        }
        if (!next)
            break;
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
        level++;
        keep_coverage(next, w, h, cover);
        put_level(level, w, h, next);
        free(owned);
        owned = next;
        cur = next;
    }
    free(owned);
    return;
#endif
    while (w > 1 && h > 1) {
        uint8_t * next = half_size(cur, w, h);
        if (!next)
            break;
        w /= 2;
        h /= 2;
        level++;
        keep_coverage(next, w, h, cover);
#ifdef __vita__
        glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, next);
#else
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, next);
#endif
        free(owned);
        owned = next;
        cur = next;
    }
    free(owned);
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
#endif
}

static bool power_of_two(int v)
{
    return v > 0 && (v & (v - 1)) == 0;
}

// live texture bytes (a mip chain counted as a third more): GHV_TEXLOG logs it, the Vita's crash came from running out
static long long tex_bytes;
double gfx_load_us;                     // time spent making textures (decode + upload), for GHV_SLOWLOG
static const char * tex_from;           // (GHV_TEXLOG: which file the next picture came from)
long long gfx_tex_bytes(void) { return tex_bytes; }

// the GPU's memory still free, in MB (the Vita's; -1 where nobody counts it)
int gfx_heap_used_mb(void)
{
#ifdef __vita__
    return (int)(mallinfo().uordblks >> 20);
#else
    return -1;
#endif
}

int gfx_gpu_free_mb(void)
{
#ifdef __vita__
    return (int)(vglMemFree(VGL_MEM_ALL) >> 20);
#else
    return -1;
#endif
}

Tex * tex_rgba(const uint8_t * px, int w, int h, int flags)
{
    Tex * t = calloc(1, sizeof(Tex));
    if (!t)
        return NULL;
    {
        // (a few hundred of its pixels will do)
        uint32_t sum[3] = {0, 0, 0}, n = 0, every = (uint32_t)(w * h) / 331 + 1;
        for (uint32_t i = 0; i < (uint32_t)(w * h); i += every, n++)
            for (int k = 0; k < 3; k++)
                sum[k] += px[i * 4 + (uint32_t)k];
        for (int k = 0; k < 3 && n; k++)
            t->mean[k] = (uint8_t)(sum[k] / n);
    }
    t->w = w;
    t->h = h;
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
#ifdef GHV_NO_MIPMAPS
    bool mip = false;               // Vita3K hangs in vitaGL's mipmap downscale: its test builds go without
#else
    bool mip = (flags & TEX_MIPMAP) && power_of_two(w) && power_of_two(h);
#endif
#ifdef __vita__
    // A full graphics memory made vitaGL's mipmap chain come back empty and glGenerateMipmap wrote through it: the
    // Vita crash of 2026-12-03 (tex_load > tex_rgba > glGenerateMipmap > gpu_alloc_mipmaps, data abort at 0). The
    // chain costs a third more; without room for it (and a margin for the frame's own buffers) the picture goes
    // without, a touch softer far away, instead of taking the game down.
    if (mip) {
        // (a compressed picture's levels too: vitaGL grows its buffer a level at a time, copying where it can't grow
        // in place without checking its new allocation - dxt_upload's note. Room for that, with a margin for pieces)
        size_t need = (size_t)w * h * 4 * 2 + 16u * 1024 * 1024;
        size_t have = vglMemFree(VGL_MEM_ALL);
        if (have < need) {
            static int told;
            if (told++ < 8)
                plat_log("gfx: %dx%d texture without mipmaps (%u KB graphics memory free)", w, h, (unsigned)(have >> 10));
            mip = false;
        }
    }
#endif
    GLint mag = flags & TEX_NEAREST ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_LINEAR : mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
    GLint wrap = flags & TEX_REPEAT ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
#ifdef __vita__
    // TEX_COMPRESS: the GPU's own block compression (DXT1 opaque, half a byte a pixel; DXT5 with alpha, one byte),
    // vitaGL compressing as it uploads - World Tour's pictures were DXT on its disc, so it's what they were made as.
    // The band and the venues: their 150 MB of RGBA was more than the Vita's graphics memory holds
    if ((flags & TEX_COMPRESS) && power_of_two(w) && power_of_two(h) && w >= 4 && h >= 4) {
        bool alpha = false;
        for (int i = 0, n = w * h; i < n && !alpha; i++)
            alpha = px[i * 4 + 3] < 250;
        GLenum fmt = alpha ? GL_COMPRESSED_RGBA_S3TC_DXT5_EXT : GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
        glGetError();
        glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if (glGetError() != GL_NO_ERROR) {
            static int told;
            if (!told++)
                plat_log("gfx: compressed textures refused, as RGBA");
            goto rgba;
        }
        long long bytes = (long long)w * h / (alpha ? 1 : 2);
        if (mip) {
            float cover = 0;
            if (alpha)
                cover = coverage(px, w * h, 1, 115);
            const uint8_t * cur = px;
            uint8_t * owned = NULL;
            int lw = w, lh = h, level = 0;
            while (lw > 4 && lh > 4) {          // (a block is 4x4: the chain stops there)
                uint8_t * next = half_size(cur, lw, lh);
                if (!next)
                    break;
                lw /= 2;
                lh /= 2;
                level++;
                if (alpha)
                    keep_coverage(next, lw, lh, cover);
                glTexImage2D(GL_TEXTURE_2D, level, fmt, lw, lh, 0, GL_RGBA, GL_UNSIGNED_BYTE, next);
                free(owned);
                owned = next;
                cur = next;
            }
            free(owned);
            bytes = bytes * 4 / 3;
        }
        t->bytes = bytes;
        tex_bytes += bytes;
        current_tex = NULL;
        return t;
    }
rgba:
#endif
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    tex_now16 = tex_thin() && tex_solid(px, w * h);
    put_level(0, w, h, px);
#else
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
#endif
    if (mip && mip_ready_n)
        mip_put(mip_ready, mip_ready_n, w, h);
    else if (mip)
        upload_mipmaps(px, w, h);
    t->bytes = (long long)w * h * 4 * (mip ? 4 : 3) / 3;
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    if (tex_now16)
        t->bytes /= 2;
#endif
    tex_bytes += t->bytes;
#ifndef __vita__
    if (getenv("GHV_TEXLOG"))
        fprintf(stderr, "tex %dx%d %s %lld KB %s\n", w, h, mip ? "mip" : "-", t->bytes >> 10, tex_from ? tex_from : "(mem)");
#endif
    current_tex = NULL;
    return t;
}

// The game's own pictures as tools/rawtex.py lays them out in assets/raw/: reading those is several times quicker than
// decoding them on the Vita. Without them (or for any other picture) it decodes as usual
static uint8_t * load_raw(const char * path, int * w, int * h)
{
    char raw[400];
    const char * dir = plat_asset_dir(), * dot = strrchr(path, '.');
    size_t len = strlen(dir);
    if (!dot || strncmp(path, dir, len) != 0)
        return NULL;
    snprintf(raw, sizeof(raw), "%sraw/%.*s.rgba", dir, (int)(dot - path - len), path + len);
    FILE * f = fopen(raw, "rb");
    if (!f)
        return NULL;
    uint32_t head[2];
    uint8_t * px = NULL;
    // ("RGZ1", then width, height, how many bytes, and those, packed; or width and height and the pixels as they are)
    uint32_t more[2] = {0, 0};
    bool ok = fread(head, sizeof(head), 1, f) == 1;
    const bool packed = ok && !memcmp(head, "RGZ1", 4);
    if (packed) {
        ok = fread(more, sizeof(more), 1, f) == 1;
        head[0] = head[1], head[1] = more[0];
    }
    if (ok && head[0] && head[1] && head[0] <= 4096 && head[1] <= 4096) {
        const size_t size = (size_t)head[0] * head[1] * 4;
        px = malloc(size);
        uint8_t * in = packed && more[1] <= size + size / 255 + 64 ? malloc(more[1] + 1) : NULL;
        ok = px && (packed ? in && fread(in, 1, more[1], f) == more[1] && unlz4(in, more[1], px, size) == (long)size : fread(px, 1, size, f) == size);
        free(in);
        if (!ok) {
            free(px);
            px = NULL;
        }
        *w = (int)head[0];
        *h = (int)head[1];
    }
    fclose(f);
    return px;
}

// The pictures loaded next have their colours turned round the wheel by this many degrees (0: as they are): a band
// member's clothes in another colour. Skin (and wood) keeps its own: what's in skin's range of hue and not vivid is
// left alone, and so is anything near grey
static int load_hue;

void gfx_load_hue(int degrees)
{
    load_hue = ((degrees % 360) + 360) % 360;
}

static int hair_dye, inst_hue;
static const uint8_t * cover_mask;
static int cover_w, cover_h, cover_key;
static bool load_lift;
int gfx_load_state(void)
{
    return load_hue | hair_dye << 9 | inst_hue << 13 | cover_key << 22 | (load_lift ? 1 << 30 : 0);
}

void gfx_load_lift(bool on)
{
    load_lift = on;
#ifndef __vita__
    if (getenv("GHV_NOLIFT"))
        load_lift = false;              // tests: the pictures' own black
#endif
}

// Black that light can fall on. World Tour's leather, feathers and black guitars are pure black in their pictures and get their shape from the
// shine laid over it; ours multiplies the picture by the light, and nothing times anything is a hole in the picture. Only the darkest: from a
// quarter up a colour's as it was
static void lift_black(uint8_t * px, int w, int h)
{
    if (!load_lift)
        return;
    for (int i = 0; i < w * h; i++) {
        uint8_t * p = px + i * 4;
        const int m = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : p[1] > p[2] ? p[1] : p[2];
        if (m >= 64)
            continue;
        const int k = (64 - m) * (64 - m) * 30 / 4096;
        for (int c = 0; c < 3; c++)
            p[c] = (uint8_t)(p[c] + k + (c == 2 ? k / 8 : 0));
    }
}

// (one picture can be covered differently by each part on it: the mask's own key, so each gets its own copy)
void gfx_load_cover(const uint8_t * mask, int mw, int mh)
{
    cover_mask = mw > 0 && mh > 0 ? mask : NULL;
    cover_w = mw;
    cover_h = mh;
    cover_key = 0;
    if (cover_mask) {
        uint32_t k = 2166136261u;
        for (int i = 0; i < mw * mh; i++)
            k = (k ^ mask[i]) * 16777619u;
        cover_key = 1 + (int)(k % 255);
    }
}

// The next picture is a shine map standing where the colour's should: the importer took the wrong one of a drum kit's, a
// mic stand's, a guitar neck's pictures (World Tour's own material has the colour first there), and that's how the
// band ships. Its regions brought to the colour's averages: cymbals gold, shells black, necks wood. mean: what the wrong
// one averages - a device's own later import has the right one, left alone. A region: x0 y0 x1 y1 (over 255), what it
// should average, its contrast (over 100; 0: the rest of the thing in the region before, turned as that one was - the cymbal's top fifth was brought to an
// average of its own, and a straight line ran across every hi-hat, crash and ride). NULL: nothing to mend
static const uint8_t * mend_mean, (* mend_reg)[8];
static int mend_n;

void gfx_load_mend(const uint8_t mean[3], const uint8_t (*regions)[8], int n)
{
    mend_mean = n > 0 ? mean : NULL;
    mend_reg = regions;
    mend_n = n;
    cover_key = 0;              // (never on a picture that's covered: skin's)
    if (mend_mean) {
        uint32_t k = 2166136261u;
        for (int i = 0; i < n * 8; i++)
            k = (k ^ regions[i / 8][i % 8]) * 16777619u;
        cover_key = 1 + (int)(k % 255);
    }
}

void gfx_mend(uint8_t * px, int w, int h)
{
    if (!mend_mean || !px || w < 1 || h < 1)
        return;
    double m[3] = {0};
    long n = 0;
    for (size_t i = 0; i < (size_t)w * h; i++)
        if (px[i * 4 + 3] > 128) {
            for (int c = 0; c < 3; c++)
                m[c] += px[i * 4 + c];
            n++;
        }
    for (int c = 0; c < 3; c++)
        if (!n || fabs(m[c] / n - mend_mean[c]) > 8)
            return;
    double a[3] = {0};
    float con[3] = {0};
    for (int r = 0; r < mend_n; r++) {
        const uint8_t * q = mend_reg[r];
        const bool same = r && !q[7];
        int x0 = q[0] * w / 255, y0 = q[1] * h / 255, x1 = q[2] * w / 255, y1 = q[3] * h / 255;
        long k = 0;
        for (int c = 0; c < 3 && !same; c++)
            a[c] = 0;
        for (int y = y0; y < y1 && !same; y++)
            for (int x = x0; x < x1; x++) {
                const uint8_t * p = px + ((size_t)y * w + x) * 4;
                if (p[0] + p[1] + p[2] > 753 && mend_n > 1)
                    continue;           // (an atlas's white, round what's on it)
                a[0] += p[0], a[1] += p[1], a[2] += p[2], k++;
            }
        for (int c = 0; c < 3 && !same; c++)
            a[c] = k ? a[c] / k : 255;
        for (int c = 0; c < 3 && !same; c++)    // (its light and shade as strong against the new average as against the old)
            con[c] = q[7] / 100.0f * fminf(2, q[4 + c] / fmaxf((float)a[c], 1));
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                uint8_t * p = px + ((size_t)y * w + x) * 4;
                for (int c = 0; c < 3; c++) {
                    float v = q[4 + c] + (p[c] - (float)a[c]) * con[c];
                    p[c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
            }
    }
}

// The next picture is a skin whose pieces end sooner than the body they're for: past them is the one flat colour the picture's empty places have, with the dotted line
// the pieces were cut out along. The skin beside it is grown over it instead. of: that colour; boxes: where in the picture (x0 y0 x1 y1, over 255). NULL: nothing to fill
static const uint8_t * fill_of, (* fill_boxes)[4];
static int fill_n;

void gfx_load_fill(const uint8_t of[3], const uint8_t (*boxes)[4], int n)
{
    fill_of = of, fill_boxes = boxes, fill_n = n;
    if (of)
        cover_key = 252;            // (a copy of its own in the cache)
}

static void fill_place(uint8_t * px, int w, int h, const uint8_t * fill_box)
{
    const int x0 = fill_box[0] * w / 255, y0 = fill_box[1] * h / 255, bw = fill_box[2] * w / 255 - x0, bh = fill_box[3] * h / 255 - y0;
    if (bw < 8 || bh < 8)
        return;
    enum { SKIN, SEEN, FLAT, EDGE };
    uint8_t * m = calloc((size_t)bw, (size_t)bh);
    int * at = malloc((size_t)bw * bh * sizeof(int));
    if (!m || !at) {
        free(m), free(at);
        return;
    }
#define FILL_PX(i) (px + (((size_t)y0 + (i) / bw) * w + x0 + (i) % bw) * 4)
    // its flat places, each in one piece: the big ones
    for (int s = 0; s < bw * bh; s++) {
        if (m[s])
            continue;
        int n = 0, done = 0;
        at[n++] = s, m[s] = SEEN;
        while (done < n) {
            const int i = at[done++], x = i % bw, y = i / bw;
            const uint8_t * p = FILL_PX(i);
            if (abs(p[0] - fill_of[0]) > 3 || abs(p[1] - fill_of[1]) > 3 || abs(p[2] - fill_of[2]) > 3) {
                m[i] = SKIN, at[done - 1] = -1;
                continue;
            }
            const int to[4] = {x ? i - 1 : -1, x < bw - 1 ? i + 1 : -1, y ? i - bw : -1, y < bh - 1 ? i + bw : -1};
            for (int k = 0; k < 4; k++)
                if (to[k] >= 0 && !m[to[k]])
                    at[n++] = to[k], m[to[k]] = SEEN;
        }
        int flat = 0;
        for (int k = 0; k < n; k++)
            flat += at[k] >= 0;
        for (int k = 0; k < n; k++)
            if (at[k] >= 0 && flat * 100 > bw * bh)
                m[at[k]] = FLAT;
    }
    // and two pixels more round each: the line it was cut out along
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < bw * bh; i++) {
            if (m[i] == FLAT)
                continue;
            const int x = i % bw, y = i / bw;
            for (int b = y > 0 ? -1 : 0; b <= (y < bh - 1); b++)
                for (int a = x > 0 ? -1 : 0; a <= (x < bw - 1); a++)
                    if (m[i + b * bw + a] == FLAT)
                        m[i] = EDGE;
        }
        for (int i = 0; i < bw * bh; i++)
            m[i] = m[i] == EDGE ? FLAT : m[i];
    }
    // each of their pixels the nearest skin's colour first, from both sides, then evened out
    float * c = malloc((size_t)bw * bh * 4 * sizeof(float));
    for (int i = 0; c && i < bw * bh; i++) {
        const uint8_t * p = FILL_PX(i);
        for (int k = 0; k < 3; k++)
            c[i * 4 + k] = p[k];
        c[i * 4 + 3] = m[i] == FLAT ? 1e6f : 0;         // (how far the colour's come)
    }
    for (int pass = 0; c && pass < 2; pass++)
        for (int q = 0; q < bw * bh; q++) {
            const int i = pass ? bw * bh - 1 - q : q, x = i % bw, y = i / bw;
            const int by[2] = {pass ? (x < bw - 1 ? i + 1 : -1) : x ? i - 1 : -1, pass ? (y < bh - 1 ? i + bw : -1) : y ? i - bw : -1};
            for (int k = 0; k < 2 && c[i * 4 + 3] > 0; k++)
                if (by[k] >= 0 && c[by[k] * 4 + 3] + 1 < c[i * 4 + 3]) {
                    memcpy(c + i * 4, c + by[k] * 4, 3 * sizeof(float));
                    c[i * 4 + 3] = c[by[k] * 4 + 3] + 1;
                }
        }
    for (int round = 0; c && round < 60; round++)
        for (int q = 0; q < bw * bh; q++) {
            const int i = round & 1 ? bw * bh - 1 - q : q, x = i % bw, y = i / bw;
            if (!(c[i * 4 + 3] > 0))
                continue;
            const int to[4] = {x ? i - 1 : i, x < bw - 1 ? i + 1 : i, y ? i - bw : i, y < bh - 1 ? i + bw : i};
            for (int k = 0; k < 3; k++)
                c[i * 4 + k] = (c[to[0] * 4 + k] + c[to[1] * 4 + k] + c[to[2] * 4 + k] + c[to[3] * 4 + k]) / 4;
        }
    for (int i = 0; c && i < bw * bh; i++)
        if (c[i * 4 + 3] > 0) {
            uint8_t * p = FILL_PX(i);
            for (int k = 0; k < 3; k++)
                p[k] = (uint8_t)(c[i * 4 + k] + 0.5f);
        }
#undef FILL_PX
    free(c), free(m), free(at);
}

static void fill_skin(uint8_t * px, int w, int h)
{
    for (int i = 0; fill_of && i < fill_n; i++)
        fill_place(px, w, h, fill_boxes[i]);
}

// the covered places' skin as cloth: a dark grey top, the skin's own light and shade kept
static void cover_rows(uint8_t * px, int w, int h, int from, int to)
{
    if (!cover_mask)
        return;
    for (int y = from; y < to; y++)
        for (int x = 0; x < w; x++) {
            if (!cover_mask[(y * cover_h / h) * cover_w + x * cover_w / w])
                continue;
            uint8_t * c = px + ((size_t)y * w + x) * 4;
            float l = (c[0] * 0.30f + c[1] * 0.59f + c[2] * 0.11f) / 175.0f;
            if (l > 1.25f)
                l = 1.25f;
            c[0] = (uint8_t)(58 * l);
            c[1] = (uint8_t)(54 * l);
            c[2] = (uint8_t)(58 * l);
        }
}

static void cover_skin(uint8_t * px, int w, int h) { cover_rows(px, w, h, 0, h); }

// the hair's places in the next picture (its pixels; all of it for a hair texture of its own), and its dye (0: none)
typedef struct { int x, y, w, h; } PlaceRect;
static PlaceRect hair_rect[32];
static int hair_n;
static bool hair_all;

void gfx_load_hair(int dye, const int * rects, int n, bool all)
{
    hair_dye = dye;
    hair_all = all;
    hair_n = n > 32 ? 32 : n;
    for (int i = 0; i < hair_n; i++) {
        hair_rect[i].x = rects[i * 4];
        hair_rect[i].y = rects[i * 4 + 1];
        hair_rect[i].w = rects[i * 4 + 2];
        hair_rect[i].h = rects[i * 4 + 3];
    }
}

// a dye: the hair's own light and shade, in the dye's colour (black hair comes out dark, but the colour shows)
static const uint8_t dyes[10][3] = {{0, 0, 0}, {236, 196, 112}, {196, 34, 28}, {212, 104, 40}, {40, 96, 236},
                                    {244, 88, 184}, {56, 204, 84}, {136, 60, 212}, {236, 236, 242}, {26, 26, 32}};

// the instrument's places in the next picture, and its turn round the wheel (0: its own colour)
static PlaceRect inst_rect[32];
static int inst_n;
static bool inst_all;

void gfx_load_inst(int degrees, const int * rects, int n, bool all)
{
    inst_hue = ((degrees % 360) + 360) % 360;
    inst_all = all;
    inst_n = n > 32 ? 32 : n;
    for (int i = 0; i < inst_n; i++) {
        inst_rect[i].x = rects[i * 4];
        inst_rect[i].y = rects[i * 4 + 1];
        inst_rect[i].w = rects[i * 4 + 2];
        inst_rect[i].h = rects[i * 4 + 3];
    }
}

// what each pixel of the next picture is: 0 clothes and the rest, 1 hair, 2 the instrument (NULL: all of it the rest)
enum { PART_REST, PART_HAIR, PART_INST };
static void mask_rects(uint8_t * m, int w, int h, const PlaceRect * r, int n, uint8_t v)
{
    for (int i = 0; i < n; i++)
        for (int y = r[i].y > 0 ? r[i].y : 0; y < r[i].y + r[i].h && y < h; y++)
            for (int x = r[i].x > 0 ? r[i].x : 0; x < r[i].x + r[i].w && x < w; x++)
                m[(size_t)y * w + x] = v;
}

static uint8_t * part_mask(int w, int h)
{
    if (!hair_n && !hair_all && !inst_n && !inst_all)
        return NULL;
    uint8_t * m = calloc((size_t)w * h, 1);
    if (!m)
        return NULL;
    if (inst_all)
        memset(m, PART_INST, (size_t)w * h);
    mask_rects(m, w, h, inst_rect, inst_n, PART_INST);
    if (hair_all)
        memset(m, PART_HAIR, (size_t)w * h);
    mask_rects(m, w, h, hair_rect, hair_n, PART_HAIR);
    return m;
}

static void dye_hair(uint8_t * px, const uint8_t * mask, int w, int h)
{
    if (!mask || hair_dye <= 0 || hair_dye > 9)
        return;
    const uint8_t * d = dyes[hair_dye];
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
        if (mask[i] != PART_HAIR)
            continue;
        uint8_t * p = px + i * 4;
        float lum = (0.3f * p[0] + 0.59f * p[1] + 0.11f * p[2]) / 255, k = 0.16f + 1.15f * lum;
        for (int c = 0; c < 3; c++) {
            float v = d[c] * k;
            p[c] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
}

// the pixels of one kind (mask: what each is; NULL, all of them the rest) turned this many degrees round the wheel
static void turn_hue(uint8_t * px, int w, int h, const uint8_t * mask, int kind, int degrees)
{
    // a rotation about the grey axis (YIQ), as a 3 x 3 in 8.8 fixed point
    float a = (float)degrees * 3.14159265f / 180, c = cosf(a), s = sinf(a);
    const float M[9] = {0.299f + 0.701f * c + 0.168f * s, 0.587f - 0.587f * c + 0.330f * s, 0.114f - 0.114f * c - 0.497f * s,
                        0.299f - 0.299f * c - 0.328f * s, 0.587f + 0.413f * c + 0.035f * s, 0.114f - 0.114f * c + 0.292f * s,
                        0.299f - 0.300f * c + 1.250f * s, 0.587f - 0.588f * c - 1.050f * s, 0.114f + 0.886f * c - 0.203f * s};
    int m[9];
    for (int i = 0; i < 9; i++)
        m[i] = (int)(M[i] * 256);
    for (size_t i = 0, n = (size_t)w * h; i < n; i++, px += 4) {
        if (mask ? mask[i] != kind : kind != PART_REST)
            continue;                   // another kind's (hair: its own colour, or its dye)
        int r = px[0], g = px[1], b = px[2];
        int hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b), sat = hi - lo;
        if (sat < 24)
            continue;                   // grey: nothing to turn
        // skin (and wood): a hue from rose round to orange-yellow (about -25 to 50 degrees) and not a vivid colour. Pale
        // skin is often a touch more blue than green, which the old test ("red, then green, then blue") turned blue
        if (r == hi && sat * 100 < hi * 66) {
            int hue6 = g >= b ? (g - b) * 60 / (sat ? sat : 1) : -((b - g) * 60 / (sat ? sat : 1));   // -60..60, 0 red
            if (hue6 >= -25 && hue6 <= 50)
                continue;
        }
        int nr = (m[0] * r + m[1] * g + m[2] * b) >> 8, ng = (m[3] * r + m[4] * g + m[5] * b) >> 8;
        int nb = (m[6] * r + m[7] * g + m[8] * b) >> 8;
        px[0] = (uint8_t)(nr < 0 ? 0 : nr > 255 ? 255 : nr);
        px[1] = (uint8_t)(ng < 0 ? 0 : ng > 255 ? 255 : ng);
        px[2] = (uint8_t)(nb < 0 ? 0 : nb > 255 ? 255 : nb);
    }
}

uint8_t * gfx_load_pixels(const char * path, int * w, int * h)
{
    uint8_t * px = load_raw(path, w, h);
    if (px)
        return px;
    int n;
    uint8_t * s = stbi_load(path, w, h, &n, 4);
    if (!s)
        return NULL;
    px = malloc((size_t)*w * *h * 4);
    if (px)
        memcpy(px, s, (size_t)*w * *h * 4);
    stbi_image_free(s);
    return px;
}

// ---- pictures read ahead ----
// The start's pictures, and a song's: read, unpacked and their smaller sizes made on another core, in the order they'll be asked for, while this one hands the one
// before to the graphics chip. One after another on one core, a Vita sat still for the card, then the card for the Vita
typedef struct {
    char path[300];
    int flags, w, h, n;
    uint8_t * px, * lv[14];
    unsigned turn;              // (which was asked for first)
    int state;                  // 0 free, 1 to be done, 2 being done, 3 there to take, 4 being done and nobody wants it any more
} Ahead;
static Ahead ahead[32];
static pthread_mutex_t ahead_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned ahead_turn;
static int ahead_kb;                    // (how much of it's waiting)
static bool ahead_on;
enum { AHEAD_N = sizeof(ahead) / sizeof(ahead[0]), AHEAD_MOST_KB = 44 << 10 };

static void ahead_free(Ahead * a)
{
    if (a->px)
        ahead_kb -= a->w * a->h / 192;
    free(a->px);
    for (int i = 0; i < a->n; i++)
        free(a->lv[i]);
    a->px = NULL, a->n = 0, a->state = 0;
}

static int ahead_worker(void * arg)
{
    (void)arg;
    pthread_mutex_lock(&ahead_lock);
    for (;;) {
        Ahead * a = NULL;
        for (int i = 0; i < AHEAD_N; i++)
            if (ahead[i].state == 1 && (!a || (int)(ahead[i].turn - a->turn) < 0))
                a = &ahead[i];
        if (!a)
            break;
        if (ahead_kb > AHEAD_MOST_KB) {
            pthread_mutex_unlock(&ahead_lock);
            plat_sleep_us(3000);
            pthread_mutex_lock(&ahead_lock);
            continue;
        }
        a->state = 2;
        pthread_mutex_unlock(&ahead_lock);
        int w = 0, h = 0, n = 0;
        uint8_t * px = gfx_load_pixels(a->path, &w, &h);
        if (px && (a->flags & TEX_MIPMAP) && !(w & (w - 1)) && !(h & (h - 1)))
            n = mip_make(px, w, h, a->lv);
        pthread_mutex_lock(&ahead_lock);
        a->px = px, a->w = w, a->h = h, a->n = n;
        ahead_kb += px ? w * h / 192 : 0;
        if (a->state == 4)
            ahead_free(a);
        else
            a->state = 3;
    }
    ahead_on = false;
    pthread_mutex_unlock(&ahead_lock);
    return 0;
}

// asked for by path and by how they'll be loaded, in the order they'll be. False: there's no other core to do it, or no room now (it's to be loaded when it's wanted, then)
bool gfx_ahead(const char * path, int flags)
{
#ifdef __EMSCRIPTEN__
    (void)path, (void)flags;
    return false;
#else
    pthread_mutex_lock(&ahead_lock);
    Ahead * a = NULL;
    bool ok = false;
    for (int i = 0; i < AHEAD_N && !ok; i++) {
        ok = ahead[i].state && !strcmp(ahead[i].path, path) && ahead[i].state != 4;
        if (!ahead[i].state && !a)
            a = &ahead[i];
    }
    if (!ok && a && strlen(path) < sizeof(a->path) && !getenv("GHV_NOAHEAD"))
        strcpy(a->path, path), a->flags = flags, a->turn = ++ahead_turn, a->state = 1, ok = true;
    pthread_mutex_unlock(&ahead_lock);
    return ok;
#endif
}

void gfx_ahead_go(void)
{
    pthread_mutex_lock(&ahead_lock);
    bool go = false;
    for (int i = 0; i < AHEAD_N && !ahead_on; i++)
        go |= ahead[i].state == 1;
    ahead_on |= go;
    pthread_mutex_unlock(&ahead_lock);
    if (go && !plat_thread("pictures", ahead_worker, NULL, 1)) {
        pthread_mutex_lock(&ahead_lock);
        for (int i = 0; i < AHEAD_N; i++)
            if (ahead[i].state == 1)
                ahead[i].state = 0;     // (each when it's asked for, then)
        ahead_on = false;
        pthread_mutex_unlock(&ahead_lock);
    }
}

// (a song's loaded: whatever of these it didn't ask for goes)
void gfx_ahead_drop(const char * path)
{
    pthread_mutex_lock(&ahead_lock);
    for (int i = 0; i < AHEAD_N; i++)
        if (ahead[i].state && !strcmp(ahead[i].path, path)) {
            if (ahead[i].state == 2)
                ahead[i].state = 4;
            else if (ahead[i].state != 4)
                ahead_free(&ahead[i]);
        }
    pthread_mutex_unlock(&ahead_lock);
}

int gfx_ahead_look(const char * path)
{
    int is = AHEAD_NONE;
    pthread_mutex_lock(&ahead_lock);
    for (int i = 0; i < AHEAD_N; i++)
        if (ahead[i].state && ahead[i].state != 4 && !strcmp(ahead[i].path, path))
            is = ahead[i].state < 3 ? AHEAD_WAIT : ahead[i].px ? AHEAD_THERE : AHEAD_MISSING;
    pthread_mutex_unlock(&ahead_lock);
    return is;
}

// what's been read of it (out's, to be freed with ahead_done), false: it's done here
static bool ahead_take(const char * path, Ahead * out)
{
    bool got = false;
    pthread_mutex_lock(&ahead_lock);
    for (int i = 0; i < AHEAD_N; i++) {
        Ahead * a = &ahead[i];
        if (!a->state || a->state == 4 || strcmp(a->path, path))
            continue;
        if (a->state == 1) {            // (not begun)
            a->state = 0;
            break;
        }
        while (a->state == 2) {
            pthread_mutex_unlock(&ahead_lock);
            plat_sleep_us(300);
            pthread_mutex_lock(&ahead_lock);
        }
        got = a->state == 3 && a->px;
        if (got) {
            *out = *a;
            ahead_kb -= a->w * a->h / 192;
            a->px = NULL, a->n = 0;
        }
        a->state = 0;
        break;
    }
    pthread_mutex_unlock(&ahead_lock);
    return got;
}

static void ahead_done(Ahead * a)
{
    free(a->px);
    for (int i = 0; i < a->n; i++)
        free(a->lv[i]);
}

// what's skin (and wood): a hue from rose round to orange-yellow and not a vivid colour (as turn_hue leaves alone)
static bool skin_like(const uint8_t * p)
{
    int r = p[0], g = p[1], b = p[2];
    int hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b), sat = hi - lo;
    if (sat < 24 || r != hi || sat * 100 >= hi * 66)
        return false;
    int hue6 = g >= b ? (g - b) * 60 / (sat ? sat : 1) : -((b - g) * 60 / (sat ? sat : 1));
    return hue6 >= -25 && hue6 <= 50;
}

void gfx_recolour(uint8_t * px, int w, int h, int how, int value)
{
    size_t n = (size_t)w * h;
    if (value <= 0)
        return;
    if (how == RECOLOUR_HAIR) {
        int keep = hair_dye;
        uint8_t * all = malloc(n);
        if (!all)
            return;
        memset(all, PART_HAIR, n);
        hair_dye = value % 10;
        dye_hair(px, all, w, h);
        hair_dye = keep;
        free(all);
        return;
    }
    if (how == RECOLOUR_SKIN) {
        // the skin's own light and shade, in the tone's colour
        static const uint8_t tones[6][3] = {{0, 0, 0}, {255, 226, 210}, {238, 192, 158}, {200, 146, 104}, {146, 96, 62}, {92, 60, 40}};
        const uint8_t * t = tones[value % 6];
        for (size_t i = 0; i < n; i++) {
            uint8_t * p = px + i * 4;
            if (!skin_like(p))
                continue;
            float lum = (0.3f * p[0] + 0.59f * p[1] + 0.11f * p[2]) / 255, k = 0.25f + 1.05f * lum;
            for (int c = 0; c < 3; c++) {
                float v = t[c] * k;
                p[c] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
        return;
    }
    if (value <= 8) {
        turn_hue(px, w, h, NULL, PART_REST, value * 40);
        return;
    }
    // black or white: the cloth's own shading kept, its colour mostly gone
    for (size_t i = 0; i < n; i++) {
        uint8_t * p = px + i * 4;
        if (skin_like(p))
            continue;
        float lum = (0.3f * p[0] + 0.59f * p[1] + 0.11f * p[2]) / 255;
        for (int c = 0; c < 3; c++) {
            float v = p[c] / 255.0f * 0.15f + lum * 0.85f;
            v = value == 9 ? v * 0.32f : 1 - (1 - v) * 0.28f;
            p[c] = (uint8_t)(v * 255 + 0.5f);
        }
    }
}

static uint8_t ** amask_out;
static int * amask_dims[4];

void gfx_load_alpha_mask(uint8_t ** mask, int * mw, int * mh, int * w, int * h)
{
    amask_out = mask;
    amask_dims[0] = mw;
    amask_dims[1] = mh;
    amask_dims[2] = w;
    amask_dims[3] = h;
    if (mask)
        *mask = NULL;
}

uint8_t * gfx_alpha_mask(const uint8_t * px, int w, int h, int * mw_, int * mh_)
{
    int mw = (w + 7) / 8, mh = (h + 7) / 8;
    uint8_t * m = calloc((size_t)mw * mh, 1);
    if (m)
        for (int y = 0; y < h; y++) {
            const uint8_t * row = px + (size_t)y * w * 4;
            uint8_t * mrow = m + (size_t)(y / 8) * mw;
            for (int x = 0; x < w; x++)
                if (row[x * 4 + 3] < 250)
                    mrow[x / 8] = 1;
        }
    *mw_ = mw, *mh_ = mh;
    return m;
}

static void alpha_mask_take(const uint8_t * px, int w, int h)
{
    if (!amask_out)
        return;
    int mw, mh;
    uint8_t * m = gfx_alpha_mask(px, w, h, &mw, &mh);
    *amask_out = m;
    *amask_dims[0] = mw;
    *amask_dims[1] = mh;
    *amask_dims[2] = w;
    *amask_dims[3] = h;
    amask_out = NULL;
}


#ifdef __vita__
// vitaGL's collector (its gxm.c): what's let go of waits four frames before it's freed, for the GPU to be done with it
extern void drain_garbage_collector(void);
#endif

// All that's waiting to be freed, freed now. No frames go by while a song loads: the menus' stage, 60 MB of it, was still
// there beside the song's own venue and band. Between frames
void gfx_tidy(void)
{
    vbo_reap();
#ifdef __vita__
    glFinish();
    drain_garbage_collector();
#endif
}

// ------------------------------------------------------------------------------------------- the texture cache
static GfxTexTally tex_tally;           // (nothing's ever in it where there's no such cache)
GfxTexTally gfx_tex_tally(void)
{
    const GfxTexTally t = tex_tally;
    memset(&tex_tally, 0, sizeof(tex_tally));
    return t;
}

// The band's and the venues' pictures (TEX_COMPRESS) kept on the card ready for the GPU: DXT1 (opaque) / DXT5 (alpha),
// every mip level, and the alpha mask the band asks for. The first load decodes the PNG and compresses it; every load
// after reads the GPU's own bytes and uploads them - no PNG decode, no compression. On the Vita those were most of a
// menu's or a song's wait (a menu "takes ages to load", 2026-12-03). Keyed by a CRC of the file's bytes, the colour
// changes and the flags: a new import or another dye is another entry. Kept under 160 MB, oldest out first.
// (PC: GHV_TEXCACHE=1, to test it here)
#if defined(__vita__) || (defined(__linux__) && !defined(__ANDROID__) && !defined(GHV_GLES) && !defined(__EMSCRIPTEN__))
#define TEXCACHE 1
#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include "ext/stb_dxt.h"
#include <zlib.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "folder.h"
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif

static bool texcache_on(void)
{
#ifdef __vita__
    return true;
#else
    // a PC too now (the user: "loads fast and runs fast on lower end devices"): the band's and the venues' pictures
    // read back ready for the GPU instead of decoded and compressed again every song - where the graphics take S3TC
    // (any PC's since the early 2000s; else the usual way). GHV_TEXCACHE=0 turns it off
    static int on = -1;
    if (on < 0) {
        const char * e = getenv("GHV_TEXCACHE");
        const char * ext = (const char *)glGetString(GL_EXTENSIONS);
        on = e ? atoi(e) != 0 : ext && strstr(ext, "GL_EXT_texture_compression_s3tc") != NULL;
    }
    return on;
#endif
}

static void texcache_dir(char * out, size_t size)
{
    snprintf(out, size, "%stmp/texcache2/", plat_data_dir());
}

// The folder's housekeeping, once a run and when nothing's waiting for the card (main.c's chores): trimmed to 120 MB when it's past 160, oldest first. It was
// done at the first picture asked for: a look at each of a thousand files, three and a half seconds of a Vita's start before the title came up
void gfx_cache_trim(void)
{
    char dir[480], p[600];
    // the cache before 2026-12-04's fixes (written while the Vita's graphics memory leaked, and before the colours
    // a rocker's parts take went into it): emptied once, everything made again
    snprintf(p, sizeof(p), "%stmp/texcache/", plat_data_dir());
    DIR * od = opendir(p);
    struct dirent * oe;
    while (od && (oe = readdir(od))) {
        char f[900];
        if (oe->d_name[0] == '.')
            continue;
        snprintf(f, sizeof(f), "%s%s", p, oe->d_name);
        remove(f);
    }
    if (od) {
        closedir(od);
        rmdir(p);
    }
    texcache_dir(dir, sizeof(dir));
    DIR * d = opendir(dir);
    if (!d)
        return;
    typedef struct { char name[64]; long long size, t; } Ent;
    Ent * e = NULL;
    int n = 0, cap = 0;
    long long total = 0;
    struct dirent * de;
    while ((de = readdir(d))) {
        FolderEntry fe;
        if (!strstr(de->d_name, ".gtc") || strlen(de->d_name) >= 64 || !folder_entry(dir, de, &fe))
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 256;
            Ent * ne = realloc(e, (size_t)cap * sizeof(*e));
            if (!ne)
                break;
            e = ne;
        }
        snprintf(e[n].name, sizeof(e[n].name), "%s", de->d_name);
        e[n].size = fe.size, e[n].t = fe.when;
        total += fe.size;
        n++;
    }
    closedir(d);
    if (total > 160ll << 20) {
        while (total > 120ll << 20) {
            int old = -1;
            for (int i = 0; i < n; i++)
                if (e[i].size >= 0 && (old < 0 || e[i].t < e[old].t))
                    old = i;
            if (old < 0)
                break;
            snprintf(p, sizeof(p), "%s%s", dir, e[old].name);
            remove(p);
            total -= e[old].size;
            e[old].size = -1;
        }
    }
    free(e);
}

// (made when there's something to put in it)
static void texcache_folder(void)
{
    char dir[480];
    snprintf(dir, sizeof(dir), "%stmp/", plat_data_dir());
    mkdir(dir, 0777);
    texcache_dir(dir, sizeof(dir));
    mkdir(dir, 0777);
}

// ---- a picture's rows shared out ----
// Making a picture ready is the same thing done to each of its rows, and a loading has the other cores to itself: two helpers and whoever asks take a few rows at a time till there are none left. The helpers
// are begun by the first picture that has to be made, and sleep till the next
static struct {
    pthread_mutex_t lock;
    pthread_cond_t go, end;
    void (*fn)(void * u, int from, int to);
    void * u;
    int rows, piece, next, left;        // (left: how many aren't done, somebody's or nobody's yet)
    int helpers;
} crew = {.lock = PTHREAD_MUTEX_INITIALIZER, .go = PTHREAD_COND_INITIALIZER, .end = PTHREAD_COND_INITIALIZER};

// (with the lock, and still with it after)
static void crew_work(void)
{
    while (crew.next < crew.rows) {
        const int from = crew.next, to = from + crew.piece < crew.rows ? from + crew.piece : crew.rows;
        void (*fn)(void *, int, int) = crew.fn;
        void * u = crew.u;
        crew.next = to;
        pthread_mutex_unlock(&crew.lock);
        fn(u, from, to);
        pthread_mutex_lock(&crew.lock);
        if (!(crew.left -= to - from))
            pthread_cond_signal(&crew.end);
    }
}

static int crew_helper(void * arg)
{
    (void)arg;
    pthread_mutex_lock(&crew.lock);
    for (;;) {
        crew_work();
        pthread_cond_wait(&crew.go, &crew.lock);
    }
    return 0;
}

// fn over all the rows, back when they're done (many: enough of them, or enough to each, to be worth the asking)
static void crew_rows(int rows, bool many, void (*fn)(void * u, int from, int to), void * u)
{
    pthread_mutex_lock(&crew.lock);
    if (!many || crew.left) {           // (somebody else's are being done)
        pthread_mutex_unlock(&crew.lock);
        fn(u, 0, rows);
        return;
    }
    crew.fn = fn, crew.u = u, crew.next = 0, crew.rows = crew.left = rows, crew.piece = rows / 16 > 0 ? rows / 16 : 1;
    while (crew.helpers < 2 && plat_thread(crew.helpers ? "rows 2" : "rows", crew_helper, NULL, crew.helpers ? PLAT_SIDE : 1))
        crew.helpers++;
    pthread_cond_broadcast(&crew.go);
    crew_work();
    while (crew.left)
        pthread_cond_wait(&crew.end, &crew.lock);
    pthread_mutex_unlock(&crew.lock);
}

// a level's blocks, row by row (edges repeated where a side isn't a multiple of 4)
typedef struct { const uint8_t * px; uint8_t * out; int w, h, bw, bs; bool alpha; } Packing;

static void dxt_rows(void * u, int from, int to)
{
    const Packing * p = u;
    const int w = p->w, h = p->h;
    uint8_t blk[64];
    for (int by = from; by < to; by++)
        for (int bx = 0; bx < p->bw; bx++) {
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    int sx = bx * 4 + x < w ? bx * 4 + x : w - 1, sy = by * 4 + y < h ? by * 4 + y : h - 1;
                    memcpy(blk + (y * 4 + x) * 4, p->px + ((size_t)sy * w + sx) * 4, 4);
                }
            stb_compress_dxt_block(p->out + ((size_t)by * p->bw + bx) * p->bs, blk, p->alpha, STB_DXT_NORMAL);
        }
}

static uint8_t * dxt_level(const uint8_t * px, int w, int h, bool alpha, uint32_t * out_size)
{
    const int bw = (w + 3) / 4, bh = (h + 3) / 4, bs = alpha ? 16 : 8;
    Packing p = {px, malloc((size_t)bw * bh * bs), w, h, bw, bs, alpha};
    if (!p.out)
        return NULL;
    static bool set;
    if (!set) {                         // (its tables are made by the first block there is: before there's more than one of us)
        uint8_t blk[64] = {0}, out[16];
        stb_compress_dxt_block(out, blk, 0, STB_DXT_NORMAL);
        set = true;
    }
    crew_rows(bh, bw * bh >= 256, dxt_rows, &p);
    *out_size = (uint32_t)((size_t)bw * bh * bs);
    return p.out;
}

// ---- what's made, to the card ----
// Written by another core and in one piece, while the loading goes on with the next: it was waited for, and a kilobyte at a time (the C library's way with a file on a Vita). On a slow card that was
// two fifths of a picture's making
typedef struct Keep {
    struct Keep * next;
    const char * name;                  // (after the bytes)
    size_t n;
    uint8_t d[];
} Keep;
static struct {
    pthread_mutex_t lock;
    Keep * first, * last;               // (the first: being written)
    size_t bytes;
    bool on;
} keeping = {.lock = PTHREAD_MUTEX_INITIALIZER};
enum { KEEPING_MOST = 6 << 20 };

static void keep_write(const Keep * k)
{
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.part", k->name);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        texcache_folder(), fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return;
    size_t at = 0;
    for (long w = 1; at < k->n && w > 0; at += w > 0 ? (size_t)w : 0)
        w = (long)write(fd, k->d + at, k->n - at);
    if (close(fd) == 0 && at == k->n)
        rename(tmp, k->name);
    else
        remove(tmp);
}

static int keep_worker(void * arg)
{
    (void)arg;
    pthread_mutex_lock(&keeping.lock);
    while (keeping.first) {
        Keep * k = keeping.first;
        pthread_mutex_unlock(&keeping.lock);
        keep_write(k);
        pthread_mutex_lock(&keeping.lock);
        keeping.first = k->next, keeping.bytes -= k->n;
        free(k);
    }
    keeping.on = false;
    pthread_mutex_unlock(&keeping.lock);
    return 0;
}

static void keep_put(Keep * k)
{
    k->next = NULL;
    pthread_mutex_lock(&keeping.lock);
    while (keeping.on && keeping.bytes > KEEPING_MOST) {        // (a card slower than all of us: not more of the memory than this)
        pthread_mutex_unlock(&keeping.lock);
        plat_sleep_us(1000);
        pthread_mutex_lock(&keeping.lock);
    }
    if (keeping.first)
        keeping.last->next = k;
    else
        keeping.first = k;
    keeping.last = k, keeping.bytes += k->n;
    const bool begin = !keeping.on;
    keeping.on = true;
    pthread_mutex_unlock(&keeping.lock);
    if (begin && !plat_thread("keep", keep_worker, NULL, PLAT_BACKGROUND))
        keep_worker(NULL);
}

// one that hasn't been written yet (to be freed), NULL: it's not among them
static uint8_t * keep_copy(const char * name, long * n)
{
    uint8_t * b = NULL;
    pthread_mutex_lock(&keeping.lock);
    for (const Keep * k = keeping.first; k && !b; k = k->next)
        if (!strcmp(k->name, name) && (b = malloc(k->n)) != NULL)
            memcpy(b, k->d, k->n), *n = (long)k->n;
    pthread_mutex_unlock(&keeping.lock);
    return b;
}

void gfx_cache_wait(void)
{
    for (bool on = true; on;) {
        pthread_mutex_lock(&keeping.lock);
        on = keeping.on;
        pthread_mutex_unlock(&keeping.lock);
        if (on)
            plat_sleep_us(2000);
    }
}

#ifdef __vita__
// every other bit of v, from the lowest, together
static inline uint32_t every_other(uint32_t v)
{
    v &= 0x55555555;
    v = (v | v >> 1) & 0x33333333;
    v = (v | v >> 2) & 0x0F0F0F0F;
    v = (v | v >> 4) & 0x00FF00FF;
    return (v | v >> 8) & 0x0000FFFF;
}

// a level's blocks in the order the GPU reads them (Morton's: a row's bit, a column's bit, and so on; an oblong level is
// squares side by side)
static void dxt_swizzle(uint8_t * to, const uint8_t * from, int bw, int bh, int bs)
{
    const int side = bw < bh ? bw : bh;
    const uint32_t n = (uint32_t)side * side;
    for (int ty = 0; ty < bh; ty += side)
        for (int tx = 0; tx < bw; tx += side)
            for (uint32_t i = 0; i < n; i++, to += bs)
                memcpy(to, from + ((size_t)(ty + every_other(i)) * bw + tx + every_other(i >> 1)) * bs, bs == 16 ? 16 : 8);
}

// The levels put together in one block of the GPU's memory and handed over whole. Sent a level at a time
// (glCompressedTexImage2D), vitaGL has the transfer unit write each in the background, and grows the texture for the next
// one meanwhile: the block moves, the old one is freed and given to somebody else while it's still being written to. Its
// heap came out damaged, and the game went down or froze somewhere else, never twice in the same place: the Vita's
// crashes in songs, from 2026-12-05 to the 22nd (caught on an emulated Vita). It also kept a second copy of every
// picture until four frames had gone by, and none do while a song loads
static bool dxt_send(int w, int h, bool alpha, int first, int upto, uint8_t ** lv, const uint32_t * ls)
{
    size_t total = 0;
    for (int l = first; l < upto; l++)
        total += ls[l];
    uint8_t * mem = vglForceAlloc((uint32_t)total, GL_TRUE);
    if (!mem)
        return false;
    uint8_t * at = mem;
    const int bs = alpha ? 16 : 8;
    for (int l = first; l < upto; l++) {
        const int lw = w >> l > 0 ? w >> l : 1, lh = h >> l > 0 ? h >> l : 1;
        dxt_swizzle(at, lv[l], (lw + 3) / 4, (lh + 3) / 4, bs);
        at += ls[l];
    }
    vglSetupTexture(GL_TEXTURE_2D, mem, alpha ? SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR : SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR,
                    SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY, w >> first, h >> first, upto - first);
    return true;
}
#endif

// a picture's colour, all of it together, from its smallest level's blocks (sixteen texels each, two colours and where between them each is)
static void dxt_mean(const uint8_t * b, uint32_t size, bool alpha, uint8_t mean[3])
{
    const uint32_t bs = alpha ? 16 : 8;
    uint32_t sum[3] = {0, 0, 0}, n = 0;
    for (uint32_t at = 0; at + bs <= size && n < 32; at += bs, n++) {
        const uint8_t * c = b + at + (alpha ? 8 : 0);
        const int c0 = c[0] | c[1] << 8, c1 = c[2] | c[3] << 8;
        int far = 0;                        // how far from the first to the second, in sixths a texel
        for (int i = 0; i < 16; i++) {
            static const uint8_t step[2][4] = {{0, 6, 2, 4}, {0, 6, 3, 0}};
            far += step[!alpha && c0 <= c1][c[4 + i / 4] >> (i % 4 * 2) & 3];
        }
        const int a[3] = {(c0 >> 11) * 255 / 31, (c0 >> 5 & 63) * 255 / 63, (c0 & 31) * 255 / 31}, z[3] = {(c1 >> 11) * 255 / 31, (c1 >> 5 & 63) * 255 / 63, (c1 & 31) * 255 / 31};
        for (int k = 0; k < 3; k++)
            sum[k] += (uint32_t)((a[k] * (96 - far) + z[k] * far) / 96);
    }
    for (int k = 0; k < 3; k++)
        mean[k] = (uint8_t)(n ? sum[k] / n : 128);
}

static Tex * dxt_upload(int w, int h, bool alpha, int levels, uint8_t ** lv, const uint32_t * ls, int flags)
{
    Tex * t = calloc(1, sizeof(Tex));
    if (!t)
        return NULL;
    dxt_mean(lv[levels - 1], ls[levels - 1], alpha, t->mean);
    t->w = w;
    t->h = h;
    int first = 0, upto = levels;      // the levels uploaded: first .. upto-1
#ifdef __vita__
    // Short of GPU memory (a big venue and the band on one song): the largest level(s) left out rather than an
    // allocation past the end of it, which is what brought the Vita down loading 3D songs.
    {
        long long need = 0;
        for (int l = 0; l < levels; l++)
            need += ls[l];
        long long have = (long long)vglMemFree(VGL_MEM_ALL);
        if (need + (12ll << 20) > have) {
            gfx_tidy();
            have = (long long)vglMemFree(VGL_MEM_ALL);
        }
        while (first < levels - 1 && need + (6ll << 20) > have) {
            need -= ls[first];
            first++;
        }
        if (need + (6ll << 20) > have) {
            plat_log("gfx: no GPU memory left for a %dx%d texture", w, h);
            free(t);
            return NULL;
        }
        if (first)
            plat_log("gfx: low GPU memory, %dx%d texture at 1/%d size", w, h, 1 << first);
    }
#endif
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    GLint mag = flags & TEX_NEAREST ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, upto - first > 1 ? GL_LINEAR_MIPMAP_LINEAR : mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
    GLint wrap = flags & TEX_REPEAT ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
#ifndef __vita__
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, upto - first - 1);
#endif
    GLenum fmt = alpha ? GL_COMPRESSED_RGBA_S3TC_DXT5_EXT : GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
    long long bytes = 0;
#ifdef __vita__
    (void)fmt;
    for (int l = first; l < upto; l++)
        bytes += ls[l];
    current_tex = NULL;
    if (!dxt_send(w, h, alpha, first, upto, lv, ls)) {
        plat_log("gfx: no GPU memory for a %dx%d texture (%lld KB)", w, h, bytes >> 10);
        glDeleteTextures(1, &t->id);
        free(t);
        return NULL;
    }
#else
    glGetError();
    for (int l = first; l < upto; l++) {
        int lw = w >> l, lh = h >> l;
        glCompressedTexImage2D(GL_TEXTURE_2D, l - first, fmt, lw > 0 ? lw : 1, lh > 0 ? lh : 1, 0, (GLsizei)ls[l], lv[l]);
        bytes += ls[l];
    }
    current_tex = NULL;
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &t->id);
        free(t);
        return NULL;
    }
#endif
    t->bytes = bytes;
    tex_bytes += bytes;
    return t;
}

// (what the last one named is: its checksum and size, how it's used, how it's coloured)
static uint32_t tex_key[4];
static double tex_began;

// (the loading's stopwatch: what's been done since the last of these was step's)
static double tex_step_at;
static void tex_step(int step)
{
    const double now = gfx_real_us();
    if (step >= 0)
        tex_tally.step_us[step] += now - tex_step_at;
    tex_step_at = now;
}

// the cache's name for a picture's bytes, as they'll be coloured and used
static void texcache_name(char * out, size_t size, uint32_t crc, size_t len, int flags)
{
    char dir[480];
    tex_began = gfx_real_us();
    tex_key[0] = crc, tex_key[1] = (uint32_t)len, tex_key[2] = (uint32_t)(flags & (TEX_MIPMAP | TEX_REPEAT | TEX_NEAREST)), tex_key[3] = (uint32_t)gfx_load_state();
    texcache_dir(dir, sizeof(dir));
    snprintf(out, size, "%s%08x_%x_%x_%x.gtc", dir, (unsigned)crc, (unsigned)len, (unsigned)(flags & (TEX_MIPMAP | TEX_REPEAT | TEX_NEAREST)),
             (unsigned)gfx_load_state());
}

static uint32_t rd32(const uint8_t * p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// a hit: the texture straight from the card, and the alpha mask when it's asked for
static Tex * texcache_read(const char * name, int flags)
{
    // (one of World Tour's as it is came with the game, ready made; what's still to be written; the card's own)
    long len = 0;
    uint8_t * b = bakefs_ready(tex_key, &len);
    if (!b)
        b = keep_copy(name, &len);
    bool ok = b != NULL;
    if (!ok) {
        FILE * f = fopen(name, "rb");
        if (!f)
            return NULL;
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        b = len > 16 ? malloc((size_t)len) : NULL;
        ok = b && fread(b, 1, (size_t)len, f) == (size_t)len;
        fclose(f);
    }
    Tex * t = NULL;
    if (ok && !memcmp(b, "GTC1", 4)) {
        int w = b[4] | b[5] << 8, h = b[6] | b[7] << 8, alpha = b[8], levels = b[9], mw = b[10] | b[11] << 8,
            mh = b[12] | b[13] << 8;
        long at = 16 + (long)mw * mh;
        uint8_t * lv[16];
        uint32_t ls[16];
        ok = levels > 0 && levels <= 16 && at <= len;
        for (int l = 0; ok && l < levels; l++) {
            ok = at + 4 <= len;
            if (ok) {
                ls[l] = rd32(b + at);
                lv[l] = b + at + 4;
                at += 4 + (long)ls[l];
                ok = at <= len;
            }
        }
        if (ok)
            t = dxt_upload(w, h, alpha, levels, lv, ls, flags);
        if (t && amask_out) {
            uint8_t * m = mw && mh ? malloc((size_t)mw * mh) : NULL;
            if (m)
                memcpy(m, b + 16, (size_t)mw * mh);
            *amask_out = m;
            *amask_dims[0] = mw;
            *amask_dims[1] = mh;
            *amask_dims[2] = w;
            *amask_dims[3] = h;
            amask_out = NULL;
        }
    }
    free(b);
    if (t)
        tex_tally.read++, tex_tally.read_us += gfx_real_us() - tex_began;
    return t;
}

// a miss: the decoded (and coloured) pixels compressed, uploaded, and written for next time
static Tex * texcache_make(const char * name, const uint8_t * px, int w, int h, int flags, const uint8_t * mask, int mw,
                          int mh)
{
    tex_step(-1);
    bool alpha = false;
    for (int i = 0, n = w * h; i < n && !alpha; i++)
        alpha = px[i * 4 + 3] < 250;
    bool mip = (flags & TEX_MIPMAP) && power_of_two(w) && power_of_two(h);
    uint8_t * lv[16] = {0};
    uint32_t ls[16];
    int levels = 0;
    float cover = alpha && mip ? coverage(px, w * h, 1, 115) : 0;
    const uint8_t * cur = px;
    uint8_t * owned = NULL;
    int lw = w, lh = h;
    for (;;) {
        lv[levels] = dxt_level(cur, lw, lh, alpha, &ls[levels]);
        if (!lv[levels])
            break;
        levels++;
        if (!mip || lw <= 4 || lh <= 4 || levels == 16)
            break;
        uint8_t * next = half_size(cur, lw, lh);
        if (!next)
            break;
        lw /= 2;
        lh /= 2;
        if (alpha)
            keep_coverage(next, lw, lh, cover);
        free(owned);
        owned = next, cur = next;
    }
    free(owned);
    Tex * t = levels ? dxt_upload(w, h, alpha, levels, lv, ls, flags) : NULL;
    tex_step(2);
    if (t) {
        const size_t masked = mask ? (size_t)mw * mh : 0;
        size_t n = 16 + masked;
        for (int l = 0; l < levels; l++)
            n += 4 + ls[l];
        Keep * k = malloc(sizeof(Keep) + n + strlen(name) + 1);
        if (k) {
            const uint8_t hd[16] = {'G', 'T', 'C', '1', (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8),
                                    (uint8_t)alpha, (uint8_t)levels, (uint8_t)(mask ? mw : 0), (uint8_t)((mask ? mw : 0) >> 8),
                                    (uint8_t)(mask ? mh : 0), (uint8_t)((mask ? mh : 0) >> 8), 0, 0};
            uint8_t * at = k->d;
            memcpy(at, hd, 16), at += 16;
            if (masked)
                memcpy(at, mask, masked), at += masked;
            for (int l = 0; l < levels; l++) {
                const uint8_t le[4] = {(uint8_t)ls[l], (uint8_t)(ls[l] >> 8), (uint8_t)(ls[l] >> 16), (uint8_t)(ls[l] >> 24)};
                memcpy(at, le, 4), memcpy(at + 4, lv[l], ls[l]), at += 4 + ls[l];
            }
            k->n = n, k->name = strcpy((char *)at, name);
            keep_put(k);
        }
    }
    for (int l = 0; l < levels; l++)
        free(lv[l]);
    tex_step(3);
    tex_tally.made++, tex_tally.made_us += gfx_real_us() - tex_began;
    return t;
}

// (all that's done to a picture's colours a dot at a time, for some of its rows)
typedef struct { uint8_t * px, * pm; int w, h; } Colouring;

static void colour_rows(void * u, int from, int to)
{
    const Colouring * c = u;
    const size_t at = (size_t)from * c->w;
    uint8_t * px = c->px + at * 4, * pm = c->pm ? c->pm + at : NULL;
    if (load_hue)
        turn_hue(px, c->w, to - from, pm, PART_REST, load_hue);
    if (inst_hue && pm)
        turn_hue(px, c->w, to - from, pm, PART_INST, inst_hue);
    dye_hair(px, pm, c->w, to - from);
    cover_rows(c->px, c->w, c->h, from, to);
    lift_black(px, c->w, to - from);
}

// the cached way for TEX_COMPRESS pictures: NULL when it can't (the usual way then)
static Tex * texcache_load(const uint8_t * data, size_t len, int flags, bool colour)
{
    if (!texcache_on() || !(flags & TEX_COMPRESS))
        return NULL;
    char name[600];
    texcache_name(name, sizeof(name), (uint32_t)crc32(0L, data, (uInt)len), len, flags);
    Tex * t = texcache_read(name, flags);
    if (t)
        return t;
    int w, h, n;
    tex_step(-1);
    uint8_t * px = stbi_load_from_memory(data, (int)len, &w, &h, &n, 4);
    tex_step(0);
    if (!px)
        return NULL;
    if (!power_of_two(w) || !power_of_two(h) || w < 4 || h < 4 || w > 4096 || h > 4096) {
        stbi_image_free(px);
        return NULL;
    }
    uint8_t ** want = amask_out;        // (the mask: made here, for the caller and the cache)
    uint8_t * mask = NULL;
    int mdims[4] = {0, 0, 0, 0};
    int * keep_dims[4] = {amask_dims[0], amask_dims[1], amask_dims[2], amask_dims[3]};
    if (want) {
        gfx_load_alpha_mask(&mask, &mdims[0], &mdims[1], &mdims[2], &mdims[3]);
        alpha_mask_take(px, w, h);
    }
    const bool change = load_hue || hair_dye || inst_hue || cover_mask || mend_mean || fill_of;
    if (colour && (change || load_lift)) {
        Colouring c = {px, NULL, w, h};
        if (change) {
            gfx_mend(px, w, h);
            fill_skin(px, w, h);
            c.pm = part_mask(w, h);
        }
        crew_rows(h, w * h >= 128 * 128, colour_rows, &c);
        free(c.pm);
    }
    tex_step(1);
    t = texcache_make(name, px, w, h, flags, mask, mdims[0], mdims[1]);
    stbi_image_free(px);
    if (want) {
        *want = mask;               // (the caller frees it)
        *keep_dims[0] = mdims[0];
        *keep_dims[1] = mdims[1];
        *keep_dims[2] = mdims[2];
        *keep_dims[3] = mdims[3];
        if (!t) {
            free(mask);
            *want = NULL;
        }
    }
    amask_out = NULL;
    return t;
}

static uint8_t * read_file_all(const char * path, size_t * len)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t * b = n > 0 ? malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *len = b ? (size_t)n : 0;
    return b;
}
#endif

#ifndef TEXCACHE
void gfx_cache_trim(void) { }          // (none kept)
void gfx_cache_wait(void) { }
#endif

static Tex * tex_load_inner(const char * path, int flags);
#ifndef __vita__
#include <time.h>
#endif
double gfx_real_us(void)                // the wall clock (plat_now_us is the test clock under GHV_FIXED)
{
#ifdef __vita__
    return (double)plat_now_us();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
#endif
}
Tex * tex_load(const char * path, int flags)
{
    double t0 = gfx_real_us();
    Tex * t = tex_load_inner(path, flags);
    double dt = gfx_real_us() - t0;
    gfx_load_us += dt;
#ifndef __vita__
    if (getenv("GHV_SLOWLOG") && dt > 1000)
        fprintf(stderr, "slow tex %.1f ms %s\n", dt / 1000, path);
#endif
    return t;
}

static Tex * tex_load_inner(const char * path, int flags)
{
    int w, h, n;
#ifdef TEXCACHE
    if ((flags & TEX_COMPRESS) && texcache_on()) {
#ifdef __EMSCRIPTEN__
        plat_wait_asset(path);
#endif
        // (one of the bake's: named without reading it. A song read ten megabytes of the band's pictures off the Vita's card for their names)
        uint32_t size, crc;
        if (bakefs_id(path, &size, &crc)) {
            char name[600];
            texcache_name(name, sizeof(name), crc, size, flags);
            Tex * t = texcache_read(name, flags);
            if (t)
                return t;
        }
        size_t len;
        uint8_t * data = read_file_all(path, &len);
        Tex * t = data ? texcache_load(data, len, flags, true) : NULL;
        free(data);
        if (t)
            return t;
    }
#endif
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);              // the browser: the band's textures come down with their models, on demand
#endif
    bool change = load_hue || hair_dye || inst_hue || cover_mask || mend_mean || fill_of;
    tex_from = path;
    Ahead a;
    if (!change && !load_lift && ahead_take(path, &a)) {
        alpha_mask_take(a.px, a.w, a.h);
        mip_ready = a.lv, mip_ready_n = a.n;
        Tex * t = tex_rgba(a.px, a.w, a.h, flags);
        mip_ready = NULL, mip_ready_n = 0;
        ahead_done(&a);
        return t;
    }
    uint8_t * px = change ? NULL : load_raw(path, &w, &h);
    if (px) {
        alpha_mask_take(px, w, h);
        lift_black(px, w, h);
        Tex * t = tex_rgba(px, w, h, flags);
        free(px);
        return t;
    }
    px = stbi_load(path, &w, &h, &n, 4);
    if (!px) {
        plat_log("tex: can't load %s", path);
        amask_out = NULL;
        return NULL;
    }
    alpha_mask_take(px, w, h);
    if (change) {
        gfx_mend(px, w, h);
        fill_skin(px, w, h);
        uint8_t * mask = part_mask(w, h);
        if (load_hue)
            turn_hue(px, w, h, mask, PART_REST, load_hue);
        if (inst_hue && mask)
            turn_hue(px, w, h, mask, PART_INST, inst_hue);
        dye_hair(px, mask, w, h);
        cover_skin(px, w, h);
        free(mask);
    }
    lift_black(px, w, h);
    Tex * t = tex_rgba(px, w, h, flags);
    stbi_image_free(px);
    tex_from = NULL;
    return t;
}

// a picture file's bytes, already in memory (a venue's textures come packed in one file)
// whether a PNG or JPEG's picture is grey all over (no pixel's channels more than a few levels apart): World Tour's
// flicker cards (a flipbook of grey squares that animates a light), not a picture of anything
bool img_grey(const uint8_t * data, int size)
{
    int w, h, n;
    uint8_t * px = stbi_load_from_memory(data, size, &w, &h, &n, 4);
    if (!px)
        return false;
    bool grey = true;
    long step = (long)w * h / 4096 + 1;
    for (long i = 0; grey && i < (long)w * h; i += step) {
        const uint8_t * c = px + i * 4;
        int lo = c[0] < c[1] ? c[0] : c[1], hi = c[0] > c[1] ? c[0] : c[1];
        lo = c[2] < lo ? c[2] : lo, hi = c[2] > hi ? c[2] : hi;
        grey = hi - lo < 12;
    }
    stbi_image_free(px);
    return grey;
}

// the same picture out of the cache by what it is (its bytes' crc32 and how many), NULL not there: what tex_load_mem would have found, without the bytes
Tex * tex_cached(uint32_t crc, int size, int flags)
{
#ifdef TEXCACHE
    if (texcache_on() && (flags & TEX_COMPRESS)) {
        char name[600];
        texcache_name(name, sizeof(name), crc, (size_t)size, flags);
        return texcache_read(name, flags);
    }
#endif
    (void)crc, (void)size, (void)flags;
    return NULL;
}

// where the cache keeps something of ours by that name; false: there's no cache here
bool tex_cache_path(char * out, size_t size, const char * name)
{
#ifdef TEXCACHE
    if (texcache_on()) {
        char dir[480];
        texcache_dir(dir, sizeof(dir));
        snprintf(out, size, "%s%s", dir, name);
        return true;
    }
#endif
    (void)out, (void)size, (void)name;
    return false;
}

Tex * tex_load_mem(const uint8_t * data, int size, int flags)
{
    int w, h, n;
#ifdef TEXCACHE
    {
        Tex * t = texcache_load(data, (size_t)size, flags, false);
        if (t)
            return t;
    }
#endif
    uint8_t * px = stbi_load_from_memory(data, size, &w, &h, &n, 4);
    if (!px)
        return NULL;
    Tex * t = tex_rgba(px, w, h, flags);
    stbi_image_free(px);
    return t;
}

// World Tour's fire is one still sheet - its colour by height, the tongues' shape in its alpha - and its shader's noise climbing through it.
// Without the noise the lower half of every flame is a flat glow, and the castle's bonfire, sheets of it one behind another, a yellow wall. The
// sheet with such a noise in it here, `pages` of them one under the other: each a step further up, the last leading back to the first
// (its values at the crossings made once: four numbers scrambled, with six divisions, for every dot of it were half a second of a Vita's loading of the castle)
typedef struct {
    int px, py;                         // it repeats every px across, py down
    float * at;
} Noise;

static bool noise_make(Noise * n, int px, int py, uint32_t seed)
{
    n->px = px, n->py = py;
    n->at = malloc((size_t)px * (size_t)py * sizeof(float));
    for (int b = 0; n->at && b < py; b++)
        for (int a = 0; a < px; a++) {
            uint32_t h = ((uint32_t)a * 374761393u + (uint32_t)b * 668265263u) ^ seed * 2246822519u;
            h = (h ^ h >> 13) * 1274126177u;
            n->at[b * px + a] = (float)((h ^ h >> 16) & 0xffff) / 65535.0f;
        }
    return n->at != NULL;
}

static float flame_noise(const Noise * n, float x, float y)
{
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - (float)xi, fy = y - (float)yi;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    while (xi < 0)
        xi += n->px;
    while (xi >= n->px)
        xi -= n->px;
    while (yi < 0)
        yi += n->py;
    while (yi >= n->py)
        yi -= n->py;
    const int x1 = xi + 1 < n->px ? xi + 1 : 0;
    const float * r0 = n->at + yi * n->px, * r1 = n->at + (yi + 1 < n->py ? yi + 1 : 0) * n->px;
    return (r0[xi] * (1 - fx) + r0[x1] * fx) * (1 - fy) + (r1[xi] * (1 - fx) + r1[x1] * fx) * fy;
}

static uint8_t * flame_pages(const uint8_t * px, int w, int h, int n, int pages)
{
    Noise lx = {0}, ly = {0}, no[3] = {{0}};
    bool ok = noise_make(&lx, 5, 3, 1) && noise_make(&ly, 5, 3, 2);
    for (int o = 0; o < 3; o++)
        ok = ok && noise_make(&no[o], 6 << o, 2 << o, 5 + (uint32_t)o);
    uint8_t * out = ok ? malloc((size_t)n * (size_t)n * (size_t)pages * 4) : NULL;
    for (int f = 0; out && f < pages; f++)
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                const float u = ((float)x + 0.5f) / (float)n, v = ((float)y + 0.5f) / (float)n, up = (float)f / (float)pages;
                const float wx = flame_noise(&lx, u * 5, v * 3 + up * 3) - 0.5f, wy = flame_noise(&ly, u * 5, v * 3 + up * 3) - 0.5f;
                float heat = 0, amp = 0.55f;
                for (int o = 0; o < 3; o++, amp *= 0.5f) {
                    const int fr = 1 << o;
                    heat += amp * (1 - fabsf(2 * flame_noise(&no[o], (u * 6 + wx * 1.1f) * (float)fr, (v * 2 + up * 2 + wy * 0.5f) * (float)fr) - 1));
                }
                // its shape, licked about; its colour a hotter or a cooler height's
                const float su = u + wx * 0.12f, sv = v + wy * 0.10f - 0.02f;
                const float fx = su * (float)w - 0.5f, mix = fx - floorf(fx);
                const int sx = ((int)floorf(fx) % w + w) % w, sy = (int)(sv * (float)h), cy = (int)((v * 0.80f - (0.60f - heat) * 0.95f) * (float)h);
                const uint8_t * a = px + (sy < 0 ? 0 : sy >= h ? h - 1 : sy) * w * 4, * c = px + ((cy < 1 ? 1 : cy > h * 15 / 16 ? h * 15 / 16 : cy) * w + sx) * 4;
                const float k = (heat - 0.30f) / 0.42f, al = ((float)a[sx * 4 + 3] * (1 - mix) + (float)a[(sx + 1) % w * 4 + 3] * mix) * (0.12f + 0.88f * (k < 0 ? 0 : k > 1 ? 1 : k * k * (3 - 2 * k)));
                // (each sheet over the one behind, not added to it: what's dark in it lets that through, and doesn't darken it)
                const int m = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : c[1] > c[2] ? c[1] : c[2];
                uint8_t * q = out + ((f * n + y) * n + x) * 4;
                for (int i = 0; i < 3; i++)
                    q[i] = (uint8_t)(m ? c[i] * 255 / m : 0);
                q[3] = (uint8_t)(al * (float)m / 255 * 0.92f);
            }
    free(lx.at), free(ly.at), free(no[0].at), free(no[1].at), free(no[2].at);
    return out;
}

Tex * tex_flame(const uint8_t * data, int size, int flags, int * pages)
{
#ifdef __vita__
    enum { N = 64, PAGES = 8 };
#else
    enum { N = 128, PAGES = 16 };
#endif
    int w, h, n;
    uint8_t * px = stbi_load_from_memory(data, size, &w, &h, &n, 4);
    uint8_t * all = px ? flame_pages(px, w, h, N, PAGES) : NULL;
    stbi_image_free(px);
    Tex * t = all ? tex_rgba(all, N, N * PAGES, flags) : NULL;
    free(all);
    *pages = t ? PAGES : 0;
    return t;
}

// A stone floor with nothing on it - castle's: a white tile and hairlines, so whatever colour the lamps were it was one flat block of, a third of some shots - with some years on it: grime,
// darker by the joints and where something's been spilt, paler where it's walked on, scuffed, and no two slabs of quite one tone. The pattern repeats where the picture does
static void wear(uint8_t * px, int w, int h)
{
#ifdef __vita__
    enum { STEP = 4, OCT = 3 };
#else
    enum { STEP = 1, OCT = 5 };
#endif
    // (where this picture's joints are, across and down; and each slab's own tone)
    static const float jx[2] = {0.258f, 0.752f}, jy[2] = {0.277f, 0.795f}, slab[2][2] = {{0.86f, 1.0f}, {0.96f, 0.80f}};
    Noise oct[OCT], pool, s90, s7;
    memset(oct, 0, sizeof(oct)), memset(&pool, 0, sizeof(pool)), memset(&s90, 0, sizeof(s90)), memset(&s7, 0, sizeof(s7));
    bool ok = noise_make(&pool, 3, 3, 71) && noise_make(&s90, 90, 6, 81) && noise_make(&s7, 7, 80, 83);
    for (int o = 0; o < OCT; o++)
        ok = ok && noise_make(&oct[o], 4 << o, 4 << o, 61 + (uint32_t)o);
    for (int y0 = 0; ok && y0 < h; y0 += STEP)
        for (int x0 = 0; x0 < w; x0 += STEP) {
            const float u = ((float)x0 + 0.5f * STEP) / (float)w, v = ((float)y0 + 0.5f * STEP) / (float)h;
            float g = 0, amp = 0.5f;
            for (int o = 0; o < OCT; o++, amp *= 0.55f)
                g += amp * flame_noise(&oct[o], u * (float)(4 << o), v * (float)(4 << o));
            g /= 0.5f * (1 - powf(0.55f, OCT)) / 0.45f;
            float d = 1;
            for (int k = 0; k < 2; k++)
                d = fminf(d, fminf(fabsf(u - jx[k]), fabsf(v - jy[k])));
            const float joint = expf(-d * 34), spill = flame_noise(&pool, u * 3, v * 3), stain = spill > 0.66f ? (spill - 0.66f) * 1.5f : 0;
            float k = 0.50f + 0.62f * g - 0.17f * joint - stain * (0.5f + g);
            k *= slab[v > jy[0] && v < jy[1]][u > jx[0] && u < jx[1]];
#ifndef __vita__
            // (scuffs: long thin ones, most of them one way)
            const float s1 = flame_noise(&s90, u * 90 + v * 30, v * 6), s2 = flame_noise(&s7, u * 7, v * 80 + u * 20);
            k += (s1 > 0.90f ? 0.09f : 0) + (s2 > 0.92f ? 0.08f : 0) - (s1 < 0.05f ? 0.07f : 0);
#endif
            k = k < 0.22f ? 0.22f : k > 1 ? 1 : k;
            const float warm = 1 + 0.05f * (g - 0.5f) * 2, by[3] = {k * warm, k, k * (2 - warm) * 0.97f};
            for (int y = y0; y < y0 + STEP && y < h; y++)
                for (int x = x0; x < x0 + STEP && x < w; x++)
                    for (int c = 0; c < 3; c++) {
                        const float q = (float)px[(y * w + x) * 4 + c] * by[c];
                        px[(y * w + x) * 4 + c] = (uint8_t)(q > 255 ? 255 : q);
                    }
        }
    for (int o = 0; o < OCT; o++)
        free(oct[o].at);
    free(pool.at), free(s90.at), free(s7.at);
}

// a picture gone over by change() (key: which change, for the cache: made once, read back made after that)
Tex * tex_changed(const char * path, int flags, uint32_t key, void (*change)(uint8_t * px, int w, int h))
{
    int w, h;
#ifdef TEXCACHE
    char name[600] = "";
    if (texcache_on() && (flags & TEX_COMPRESS)) {
        size_t len;
        uint8_t * data = read_file_all(path, &len);
        if (data)
            texcache_name(name, sizeof(name), (uint32_t)crc32(0L, data, (uInt)len) ^ key, len, flags);
        free(data);
        Tex * t = name[0] ? texcache_read(name, flags) : NULL;
        if (t)
            return t;
    }
#endif
    uint8_t * px = gfx_load_pixels(path, &w, &h);
    if (!px)
        return NULL;
    change(px, w, h);
    Tex * t = NULL;
#ifdef TEXCACHE
    if (name[0] && power_of_two(w) && power_of_two(h) && w >= 4 && h >= 4)
        t = texcache_make(name, px, w, h, flags, NULL, 0, 0);
#endif
    if (!t)
        t = tex_rgba(px, w, h, flags);
    free(px);
    return t;
}

Tex * tex_worn(const uint8_t * data, int size, int flags)
{
#ifdef TEXCACHE
    char name[600];
    const bool keep = texcache_on() && (flags & TEX_COMPRESS);
    if (keep) {
        texcache_name(name, sizeof(name), (uint32_t)crc32(0L, data, (uInt)size) ^ TEX_WORN, (size_t)size, flags);
        Tex * t = texcache_read(name, flags);
        if (t)
            return t;
    }
#endif
    int w, h, n;
    uint8_t * px = stbi_load_from_memory(data, size, &w, &h, &n, 4);
    if (!px)
        return NULL;
    wear(px, w, h);
    Tex * t = NULL;
#ifdef TEXCACHE
    if (keep && power_of_two(w) && power_of_two(h) && w >= 4 && h >= 4)
        t = texcache_make(name, px, w, h, flags, NULL, 0, 0);
#endif
    if (!t)
        t = tex_rgba(px, w, h, flags);
    stbi_image_free(px);
    return t;
}

// A 256-colour PNG (8-bit indices, PLTE + tRNS, not interlaced) as its palette (RGBA) and indices; NULL when it's
// anything else. The band's sheets are made that way (tools/band.py), and the Vita keeps them as they are: a byte a
// pixel instead of four
static uint32_t be32(const uint8_t * p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint8_t * load_png_p8(const char * path, uint8_t pal[256][4], int * w, int * h)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t * file = size > 8 ? malloc((size_t)size) : NULL;
    if (!file || fread(file, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(file);
        return NULL;
    }
    fclose(f);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t * idat = NULL, * out = NULL;
    size_t idat_n = 0;
    int width = 0, height = 0;
    bool ok = memcmp(file, sig, 8) == 0;
    memset(pal, 0, 256 * 4);
    for (int i = 0; i < 256; i++)
        pal[i][3] = 255;
    for (long at = 8; ok && at + 12 <= size;) {
        uint32_t len = be32(file + at);
        const uint8_t * type = file + at + 4, * d = file + at + 8;
        if (len > (uint32_t)(size - at - 12)) {
            ok = false;
            break;
        }
        if (!memcmp(type, "IHDR", 4)) {
            width = (int)be32(d);
            height = (int)be32(d + 4);
            // 8-bit indexed, no interlace; anything else goes the usual way
            ok = len >= 13 && d[8] == 8 && d[9] == 3 && d[12] == 0 && width > 0 && height > 0 && width <= 4096 &&
                 height <= 4096;
        } else if (!memcmp(type, "PLTE", 4)) {
            for (uint32_t i = 0; i < len / 3 && i < 256; i++) {
                pal[i][0] = d[i * 3];
                pal[i][1] = d[i * 3 + 1];
                pal[i][2] = d[i * 3 + 2];
            }
        } else if (!memcmp(type, "tRNS", 4)) {
            for (uint32_t i = 0; i < len && i < 256; i++)
                pal[i][3] = d[i];
        } else if (!memcmp(type, "IDAT", 4)) {
            uint8_t * more = realloc(idat, idat_n + len);
            if (!more) {
                ok = false;
                break;
            }
            idat = more;
            memcpy(idat + idat_n, d, len);
            idat_n += len;
        } else if (!memcmp(type, "IEND", 4))
            break;
        at += 12 + (long)len;
    }
    free(file);
    int raw_n = 0;
    uint8_t * raw = ok && idat ? (uint8_t *)stbi_zlib_decode_malloc((const char *)idat, (int)idat_n, &raw_n) : NULL;
    free(idat);
    if (raw && raw_n >= (width + 1) * height) {
        // the scanlines' filters undone, one byte a pixel
        out = malloc((size_t)width * height);
        for (int y = 0; out && y < height; y++) {
            const uint8_t * line = raw + (size_t)y * (width + 1);
            uint8_t * row = out + (size_t)y * width, * up = y ? row - width : NULL;
            int ft = line[0];
            for (int x = 0; x < width; x++) {
                int a = x ? row[x - 1] : 0, b = up ? up[x] : 0, c = x && up ? up[x - 1] : 0, v = line[1 + x];
                if (ft == 1)
                    v += a;
                else if (ft == 2)
                    v += b;
                else if (ft == 3)
                    v += (a + b) / 2;
                else if (ft == 4) {
                    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                    v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                }
                row[x] = (uint8_t)v;
            }
        }
        *w = width;
        *h = height;
    }
    free(raw);
    return out;
}

Tex * tex_load_paletted(const char * path, int flags)
{
    static uint8_t pal[256][4];
    int w, h;
    uint8_t * idx = load_png_p8(path, pal, &w, &h);
    if (!idx)
        return tex_load(path, flags);
#ifdef __vita__
    // vitaGL keeps GL_PALETTE8_RGBA8_OES as a real paletted texture: the palette, then an index a pixel
    size_t n = (size_t)w * h;
    uint8_t * buf = malloc(sizeof(pal) + n);
    if (!buf) {
        free(idx);
        return tex_load(path, flags);
    }
    memcpy(buf, pal, sizeof(pal));
    memcpy(buf + sizeof(pal), idx, n);
    free(idx);
    Tex * t = calloc(1, sizeof(Tex));
    if (!t) {
        free(buf);
        return NULL;
    }
    t->w = w;
    t->h = h;
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    GLint mag = flags & TEX_NEAREST ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGetError();
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_PALETTE8_RGBA8_OES, w, h, 0, (GLsizei)(sizeof(pal) + n), buf);
    GLenum err = glGetError();
    free(buf);
    current_tex = NULL;
    t->bytes = (long long)n + (long long)sizeof(pal);
    tex_bytes += t->bytes;
    if (err != GL_NO_ERROR) {
        plat_log("tex: paletted %s refused (0x%x), as RGBA", path, err);
        tex_free(t);
        return tex_load(path, flags);
    }
    return t;
#else
    // the desktop has the memory: as RGBA
    uint8_t * px = malloc((size_t)w * h * 4);
    for (size_t i = 0; px && i < (size_t)w * h; i++)
        memcpy(px + i * 4, pal[idx[i]], 4);
    free(idx);
    if (px && getenv("GHV_P8CHECK")) {
        // tests: the indices and palette against stb_image's own decoding
        int sw, sh, sn;
        uint8_t * ref = stbi_load(path, &sw, &sh, &sn, 4);
        size_t bad = 0;
        for (size_t i = 0; ref && sw == w && sh == h && i < (size_t)w * h * 4; i++)
            bad += px[i] != ref[i];
        plat_log("p8check: %s %dx%d %s, %zu bytes differ", path, w, h, ref ? "decoded" : "no ref", bad);
        stbi_image_free(ref);
    }
    if (!px)
        return tex_load(path, flags);
    Tex * t = tex_rgba(px, w, h, flags);
    free(px);
    return t;
#endif
}

// A phone's and a browser's pictures drawn into have framebuffers of their own too: in the screen's corner and copied out, as before, a phone's graphics (which
// work on the screen a tile at a time) put the whole of it away and fetched it back for each. fb_make 0: not here, the corner then
#ifdef GHV_ES
#define SMALL_FB 1
static struct {
    int have;                   // 1 there, -1 not, 0 not looked yet
    void (GL_APIENTRY * gen)(GLsizei, GLuint *);
    void (GL_APIENTRY * bind)(GLenum, GLuint);
    void (GL_APIENTRY * del)(GLsizei, const GLuint *);
    void (GL_APIENTRY * tex)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (GL_APIENTRY * check)(GLenum);
    void (GL_APIENTRY * rgen)(GLsizei, GLuint *);
    void (GL_APIENTRY * rbind)(GLenum, GLuint);
    void (GL_APIENTRY * rstore)(GLenum, GLenum, GLsizei, GLsizei);
    void (GL_APIENTRY * rput)(GLenum, GLenum, GLenum, GLuint);
    struct { int w, h; GLuint rb; } deep[8];
} oes;

static unsigned fb_make(unsigned tex, int w, int h)
{
    if (!oes.have) {
        const struct { void ** to; const char * name; } want[] = {
            {(void **)&oes.gen, "glGenFramebuffersOES"}, {(void **)&oes.bind, "glBindFramebufferOES"}, {(void **)&oes.del, "glDeleteFramebuffersOES"},
            {(void **)&oes.tex, "glFramebufferTexture2DOES"}, {(void **)&oes.check, "glCheckFramebufferStatusOES"}, {(void **)&oes.rgen, "glGenRenderbuffersOES"},
            {(void **)&oes.rbind, "glBindRenderbufferOES"}, {(void **)&oes.rstore, "glRenderbufferStorageOES"}, {(void **)&oes.rput, "glFramebufferRenderbufferOES"}};
        // (the names may be given out where the driver hasn't got them: what it says it has goes)
        const char * has = (const char *)glGetString(GL_EXTENSIONS);
        bool all = has && strstr(has, "GL_OES_framebuffer_object") && !getenv("GHV_NOFBO");
        for (size_t i = 0; i < sizeof(want) / sizeof(want[0]) && all; i++)
            all = (*want[i].to = plat_gl_proc(want[i].name)) != NULL;
        oes.have = all ? 1 : -1;
        plat_log("gfx: framebuffers of their own %s", all ? "here" : "not here");
    }
    if (oes.have < 0)
        return 0;
    enum { FB = 0x8D40, RB = 0x8D41, COLOUR = 0x8CE0, DEPTH = 0x8D00, WHOLE = 0x8CD5, DEPTH16 = 0x81A5 };
    int at = 0;
    while (at < 8 && oes.deep[at].rb && (oes.deep[at].w != w || oes.deep[at].h != h))
        at++;
    if (at == 8)
        return 0;
    if (!oes.deep[at].rb) {
        oes.rgen(1, &oes.deep[at].rb);
        oes.rbind(RB, oes.deep[at].rb);
        oes.rstore(RB, DEPTH16, w, h);
        oes.rbind(RB, 0);
        oes.deep[at].w = w, oes.deep[at].h = h;
    }
    GLuint fb = 0;
    oes.gen(1, &fb);
    oes.bind(FB, fb);
    oes.tex(FB, COLOUR, GL_TEXTURE_2D, tex, 0);
    oes.rput(FB, DEPTH, RB, oes.deep[at].rb);
    const bool ok = oes.check(FB) == WHOLE;
    oes.bind(FB, 0);
    if (!ok) {
        plat_log("gfx: no framebuffer for a %d x %d picture", w, h);
        oes.del(1, &fb);
        return 0;
    }
    return fb;
}

static void fb_on(unsigned fb) { oes.bind(0x8D40, fb); }
static void fb_free(unsigned fb) { GLuint f = fb; oes.del(1, &f); }
#elif defined(__EMSCRIPTEN__)
#define SMALL_FB 1
#define fb_make wg_target
#define fb_on wg_target_on
#define fb_free wg_target_free
#endif

#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
// A PC's pictures are drawn in a framebuffer of their own size, as anti-aliased as the screen, and put together from there. In the screen's corner and
// copied out, as before (still so where OpenGL has none), each had the card put the whole anti-aliased screen together first: at 2560 x 1600 a twentieth
// of a frame a picture, and a song draws two to four of them
#define TARGET_FB 1
enum { FB = 0x8D40, FB_READ = 0x8CA8, FB_DRAW = 0x8CA9, FB_RB = 0x8D41, FB_COLOUR = 0x8CE0, FB_DEPTH = 0x8D00, FB_WHOLE = 0x8CD5, FB_SIZES = 10 };
static struct {
    int have;                   // 1 there, -1 not, 0 not looked yet
    GLint samples;
    void (APIENTRY * gen)(GLsizei, GLuint *);
    void (APIENTRY * bind)(GLenum, GLuint);
    void (APIENTRY * del)(GLsizei, const GLuint *);
    void (APIENTRY * tex)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (APIENTRY * check)(GLenum);
    void (APIENTRY * rgen)(GLsizei, GLuint *);
    void (APIENTRY * rbind)(GLenum, GLuint);
    void (APIENTRY * rdel)(GLsizei, const GLuint *);
    void (APIENTRY * rstore)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    void (APIENTRY * rput)(GLenum, GLenum, GLenum, GLuint);
    void (APIENTRY * blit)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    struct { int w, h; GLuint fb, rb[2]; } of[FB_SIZES];
    GLuint now;                 // the one being drawn into (0: the screen's corner)
} fbs;

static bool target_fbs(void)
{
    if (!fbs.have) {
        fbs.have = -1;
        const struct { void ** to; const char * name; } want[] = {
            {(void **)&fbs.gen, "glGenFramebuffers"}, {(void **)&fbs.bind, "glBindFramebuffer"}, {(void **)&fbs.del, "glDeleteFramebuffers"},
            {(void **)&fbs.tex, "glFramebufferTexture2D"}, {(void **)&fbs.check, "glCheckFramebufferStatus"}, {(void **)&fbs.rgen, "glGenRenderbuffers"},
            {(void **)&fbs.rbind, "glBindRenderbuffer"}, {(void **)&fbs.rdel, "glDeleteRenderbuffers"}, {(void **)&fbs.rstore, "glRenderbufferStorageMultisample"},
            {(void **)&fbs.rput, "glFramebufferRenderbuffer"}, {(void **)&fbs.blit, "glBlitFramebuffer"}};
        bool all = !getenv("GHV_NOFBO");            // tests: in the corner, as before
        for (size_t i = 0; i < sizeof(want) / sizeof(want[0]) && all; i++)
            all = (*want[i].to = plat_gl_proc(want[i].name)) != NULL;
        if (all) {
            GLint most = 0;
            glGetIntegerv(0x80A9, &fbs.samples);    // (GL_SAMPLES: the screen's own)
            glGetIntegerv(0x8D57, &most);           // (GL_MAX_SAMPLES)
            fbs.samples = fbs.samples > 4 ? 4 : fbs.samples < 0 ? 0 : fbs.samples;
            fbs.samples = fbs.samples > most ? most : fbs.samples;
            fbs.have = 1;
        }
    }
    return fbs.have > 0;
}

static GLuint target_fb(Tex * t)
{
    if (!target_fbs())
        return 0;
    int at = 0;
    while (at < FB_SIZES && fbs.of[at].fb && (fbs.of[at].w != t->w || fbs.of[at].h != t->h))
        at++;
    if (at == FB_SIZES)
        return 0;
    __typeof__(fbs.of[0]) * o = &fbs.of[at];
    bool ok = true;
    if (!o->fb) {
        fbs.gen(1, &o->fb);
        fbs.rgen(2, o->rb);
        fbs.bind(FB, o->fb);
        for (int i = 0; i < 2; i++) {
            fbs.rbind(FB_RB, o->rb[i]);
            fbs.rstore(FB_RB, fbs.samples, i ? 0x81A6 : 0x8058, t->w, t->h);        // (GL_DEPTH_COMPONENT24, GL_RGBA8)
            fbs.rput(FB, i ? FB_DEPTH : FB_COLOUR, FB_RB, o->rb[i]);
        }
        fbs.rbind(FB_RB, 0);
        o->w = t->w, o->h = t->h;
        ok = fbs.check(FB) == FB_WHOLE;
    }
    if (ok && !t->fbo) {
        fbs.gen(1, &t->fbo);
        fbs.bind(FB, t->fbo);
        fbs.tex(FB, FB_COLOUR, GL_TEXTURE_2D, t->id, 0);
        ok = fbs.check(FB) == FB_WHOLE;
    }
    if (!ok) {
        // (a driver that has them and won't make one: the corner for good)
        plat_log("gfx: no framebuffer of its own for a %d x %d picture", t->w, t->h);
        fbs.bind(FB, 0);
        fbs.have = -1;
        return 0;
    }
    return o->fb;
}
#endif

// A picture drawn into has a framebuffer of its own on the Vita, kept for the next time: six at most, the last ones drawn into (each has a
// depth buffer and the GPU's own memory with it). One that won't be drawn into again lets go of its own
#ifdef __vita__
enum { HELD = 8 };                      // (three were enough till four cards took turns: one was thrown away and made again every frame, 8 ms each)
static Tex * held[HELD];                // the last drawn into first
#endif
void gfx_target_done(Tex * t)
{
#ifdef __vita__
    for (int i = 0; i < HELD && t; i++)
        if (held[i] == t) {
            memmove(&held[i], &held[i + 1], (size_t)(HELD - 1 - i) * sizeof(held[0]));
            held[HELD - 1] = NULL;
            glDeleteFramebuffers(1, &t->fbo);
            t->fbo = 0;
            return;
        }
    if (t && t->fbo)                    // (one of its own: the smaller stage's)
        glDeleteFramebuffers(1, &t->fbo), t->fbo = 0;
#elif defined(TARGET_FB)
    if (t && t->fbo)
        fbs.del(1, &t->fbo), t->fbo = 0;
#elif defined(SMALL_FB)
    if (t && t->fbo)
        fb_free(t->fbo), t->fbo = 0;
#else
    (void)t;
#endif
}

void tex_free(Tex * t)
{
    if (!t)
        return;
    gfx_flush();
    if (current_tex == t)
        current_tex = NULL;
    gfx_target_done(t);
    glDeleteTextures(1, &t->id);
    tex_bytes -= t->bytes;
    free(t);
}

Sprite sprite_whole(Tex * t)
{
    Sprite s = {t, 0, 0, 1, 1, t ? t->w : 0, t ? t->h : 0};
    if (t && t->flip_v)
        s.v0 = 1, s.v1 = 0;
    return s;
}

static int quad_a = 256;            // and their alpha, of 256 (gfx_quad's colours times it)
// ------------------------------------------------------------------------------------ drawing into a picture
// A second camera's view drawn into a texture (World Tour's jumbotron). The Vita draws it into the texture itself
// (vitaGL's framebuffer objects; its copy from the screen reads the pixels back and stalls the GPU), a PC into a framebuffer of its own (target_fb); a phone, and a
// PC without them, draw it in the screen's corner first and copy it in (OpenGL 1.1 and ES 1.1 both have the copy), the frame drawn over
static bool tgt_on;
static int tgt_w, tgt_h;
static float tgt_x0 = 0, tgt_x1 = SCREEN_W;
#if defined(SMALL_FB) || defined(__vita__)
#define STAGE_FB 1
static bool no_fb;                      // (this device won't have a picture drawn into: the corner, and copied)
static struct { Tex * t; float k; bool on, laid; } small;     // the stage in a picture of its own, smaller than the screen (gfx_small)
#endif

static void pic_view(int * vx, int * vy, int * vw, int * vh, int * fw, int * fh)
{
    if (tgt_on) {
        // (all 960 across, or only a stretch of them as wide as the target: gfx_target_across)
        const float k = tgt_w / (tgt_x1 - tgt_x0);
        *vx = (int)floorf(-tgt_x0 * k + 0.5f), *vw = (int)(SCREEN_W * k + 0.5f);
        *vy = 0, *fw = tgt_w, *vh = *fh = tgt_h;
        return;
    }
#ifndef __vita__
    plat_view(vx, vy, vw, vh, fw, fh);
    float rs = plat_render_scale();
#ifdef SMALL_FB
    if (small.on)
        rs = small.k;
#endif
    if (rs < 0.99f) {
        // the whole window drawn smaller in its own corner, stretched over it at the swap (plat_sdl's upscale): what's past
        // the picture's edges too, where a song goes on over the strips
        *vx = (int)(*vx * rs), *vy = (int)(*vy * rs);
        *vw = (int)(*vw * rs), *vh = (int)(*vh * rs);
        *fw = (int)(*fw * rs), *fh = (int)(*fh * rs);
    }
#else
    *vx = *vy = 0, *vw = *fw = SCREEN_W, *vh = *fh = SCREEN_H;
    if (small.on)
        *vw = *fw = small.t->w, *vh = *fh = small.t->h;
#endif
}

// how many lines of the screen's own the picture has
int gfx_lines(void)
{
    int x, y, w, h, fw, fh;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    return h;
}

// A song's picture carried on over and under itself, on a screen taller than its 16:9 (2560 x 1600, 4:3): the same
// places on the screen, but what's drawn past the top and bottom edges shows, where there were black strips. Units of the
// picture each way; from game_draw to the next frame's start, so the pause's dimming covers it too
// (and to its sides on a wider one - a phone's 20:9, a 21:9 monitor - when wide says the stage is one that goes on there)
static float over_y, over_x;
static bool over_held;

void gfx_over(bool on, bool wide)
{
    over_y = over_x = 0;
    over_held = false;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOOVER") != NULL;         // tests: the strips black, as before
    if (!on || off || tgt_on)
        return;
    int x, y, w, h, fw, fh;
    plat_view(&x, &y, &w, &h, &fw, &fh);
    if (wide && w > 0 && x >= 2 && fh < h + 4 && abs(fw - w - 2 * x) <= 4) {
        float o = (float)x * SCREEN_W / w;
        over_x = o <= 260 ? o : 0;          // (up to 24:9; two monitors side by side keep their bars)
        return;
    }
    if (h < 1 || y < 2 || fw >= w + 4)
        return;
    float o = (float)y * SCREEN_H / h;
    over_y = o <= 100 && abs(fh - h - 2 * y) <= 4 ? o : 0;      // (an upright phone's is no strip: its pad is there)
#else
    (void)on, (void)wide;
#endif
}

// a target of its own shape (the jumbotron's, a member's portrait): none of it there
void gfx_over_hold(bool hold)
{
    over_held = hold;
}

float gfx_over_y(void)
{
    return over_held ? 0 : over_y;
}

float gfx_over_x(void)
{
    return over_held ? 0 : over_x;
}

Tex * gfx_target_new(int w, int h)
{
    uint8_t * px = calloc((size_t)w * h, 4);
    if (!px)
        return NULL;
    for (int i = 0; i < w * h; i++)
        px[i * 4 + 3] = 255;
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    tex_keep = true;
#endif
    Tex * t = tex_rgba(px, w, h, 0);
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    tex_keep = false;
#endif
    free(px);
#ifdef __EMSCRIPTEN__
    // the browser's screen has no alpha (SDL_GL_ALPHA_SIZE 0) and WebGL won't copy it into an RGBA texture
    // (glCopyTexSubImage2D: "Invalid format", every frame: the soft close-ups came out black): an RGB one
    if (t) {
        glBindTexture(GL_TEXTURE_2D, t->id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
        current_tex = NULL;
    }
#endif
    return t;
}

// a picture to draw into that keeps what's clear clear (a figure cut out: src/cards.c). NULL where a device hasn't got them: what's copied out of the screen's
// corner has no such thing
Tex * gfx_target_new_clear(int w, int h)
{
#if defined(TARGET_FB) || defined(SMALL_FB) || defined(__vita__)
#ifdef TARGET_FB
    if (!target_fbs())
        return NULL;
#endif
    uint8_t * px = calloc((size_t)w * h, 4);
    if (!px)
        return NULL;
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    tex_keep = true;
#endif
    Tex * t = tex_rgba(px, w, h, 0);
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
    tex_keep = false;
#endif
    free(px);
#ifdef SMALL_FB
    if (t && !(t->fbo = fb_make(t->id, w, h))) {
        tex_free(t);
        return NULL;
    }
#endif
    return t;
#else
    (void)w, (void)h;
    return NULL;
#endif
}

// after gfx_target_begin: nothing in it, and from x0 to x1 of the picture's 960 across it (all of them otherwise)
void gfx_target_across(float x0, float x1)
{
    if (!tgt_on || x1 <= x0)
        return;
    gfx_flush();
    tgt_x0 = x0, tgt_x1 = x1;
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
#ifdef __vita__
    {
        int vx, vy, vw, vh, fw, fh;         // (gfx_2d leaves the Vita's alone)
        pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
        glViewport(vx, vy, vw, vh);
    }
#endif
    gfx_2d();
}

// in a target: ox more of the picture's units at each side of it than its 960 (0 again before gfx_target_end)
void gfx_target_wide(float ox)
{
    if (!tgt_on)
        return;
    gfx_flush();
    over_x = ox, over_y = 0;
    gfx_2d();
}

// what's been drawn into one, read back (four bytes a pixel, its first row the bottom); after gfx_target_end. False: this device doesn't
bool gfx_target_read(Tex * t, uint8_t * rgba)
{
#if defined(TARGET_FB) || defined(SMALL_FB)
    if (!t || !t->fbo || tgt_on)
        return false;
    gfx_flush();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
#ifdef TARGET_FB
    fbs.bind(FB, t->fbo);
    glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    fbs.bind(FB, 0);
#else
    fb_on(t->fbo);
    glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    fb_on(small.on ? small.t->fbo : 0);
#endif
    return true;
#else
    (void)t, (void)rgba;
    return false;
#endif
}

// the shape of what's drawn next in one colour: its pictures' clear parts still clear, the colours the corners'
void gfx_shape(bool on, uint32_t c)
{
    gfx_flush();
#ifdef __EMSCRIPTEN__
    wg_shape(on);
#else
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, on ? GL_BLEND : GL_MODULATE);
    if (on) {
        // (the corners' colour where the picture's black, this one where it's white: the same both)
        const float k[4] = {(c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f, 1};
        glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, k);
    }
#endif
    (void)c;
}

bool gfx_target_any_size(void)
{
#ifdef TARGET_FB
    return target_fbs();
#elif defined(__vita__)
    return true;
#else
    return false;
#endif
}

bool gfx_target_begin(Tex * t)
{
    if (!t || tgt_on)
        return false;
    gfx_flush();
#ifdef __vita__
    // (each picture its own. One for them all had its picture changed whenever the big screen and the glow took turns, and vitaGL makes the
    // GPU's side of it, and a depth buffer, afresh each time: seven milliseconds, five times a second, in every venue with a screen)
    const bool made = !t->fbo;
    if (made) {
        gfx_target_done(held[HELD - 1]);
        glGenFramebuffers(1, &t->fbo);
    }
    int at = 0;
    while (at < HELD - 1 && held[at] != t)
        at++;
    memmove(&held[1], &held[0], (size_t)at * sizeof(held[0]));
    held[0] = t;
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    if (made)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
#endif
#ifdef TARGET_FB
    if ((fbs.now = target_fb(t)))
        fbs.bind(FB, fbs.now);
#endif
#ifdef SMALL_FB
    if (!t->fbo && !no_fb)
        no_fb = !(t->fbo = fb_make(t->id, t->w, t->h));
    if (t->fbo)
        fb_on(t->fbo);
    current_tex = NULL;
#endif
    tgt_on = true;
    tgt_w = t->w, tgt_h = t->h;
    tgt_x0 = 0, tgt_x1 = SCREEN_W;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, tgt_w, tgt_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return true;
}

void gfx_target_end(Tex * t)
{
    if (!tgt_on)
        return;
    gfx_flush();
    glDisable(GL_SCISSOR_TEST);
#ifdef TARGET_FB
    if (fbs.now) {
        fbs.bind(FB_READ, fbs.now), fbs.bind(FB_DRAW, t->fbo);
        fbs.blit(0, 0, t->w, t->h, 0, 0, t->w, t->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        fbs.bind(FB, 0);
        fbs.now = 0;
        current_tex = NULL;
        tgt_on = false;
        return;
    }
#endif
#ifdef SMALL_FB
    if (t->fbo) {
        fb_on(small.on ? small.t->fbo : 0);
        current_tex = NULL;
        tgt_on = false;
        return;
    }
#endif
#ifdef __vita__
    glBindFramebuffer(GL_FRAMEBUFFER, small.on ? small.t->fbo : 0);
    glViewport(0, 0, small.on ? small.t->w : SCREEN_W, small.on ? small.t->h : SCREEN_H);
#else
    glBindTexture(GL_TEXTURE_2D, t->id);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, t->w, t->h);
    // the corner it was drawn in, black again: the frame is drawn over it only inside the picture, and a screen of
    // another shape than the game's has its bars there - the bloom's and the close-ups' passes showed in them, a
    // small copy of the stage at the bottom of the user's screen
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, t->w, t->h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
#endif
    current_tex = NULL;
    tgt_on = false;
}

// The screen as it's drawn so far (a song's stage, before the highway goes over it), kept, and put back in a frame that draws only what goes over it.
// A PC's: the Vita, a phone and a browser draw as many frames as their screen shows. False: nothing was kept
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
static GLuint kept_tex;
static int kept_w, kept_h;
static bool kept_no;
#endif
#ifndef __vita__
static GLuint menu_tex[2];             // the screen as it was last, and as it was before the menu changed
static int menu_w[2], menu_h[2], menu_at;
static bool menu_no;
#endif
bool gfx_menu_keep(void)
{
#ifndef __vita__
    int x, y, w, h, fw, fh;
    if (menu_no || tgt_on)
        return false;
    gfx_flush();
    pic_view(&x, &y, &w, &h, &fw, &fh);
    if (fw < 1 || fh < 1)
        return false;
    glGetError();
    if (!menu_tex[menu_at])
        glGenTextures(1, &menu_tex[menu_at]);
    glBindTexture(GL_TEXTURE_2D, menu_tex[menu_at]);
    if (menu_w[menu_at] != fw || menu_h[menu_at] != fh) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, fw, fh, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
        menu_w[menu_at] = fw, menu_h[menu_at] = fh;
    }
    glDisable(GL_SCISSOR_TEST);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, fw, fh);
    current_tex = NULL;
    if (glGetError() != GL_NO_ERROR) {
        plat_log("gfx: the menus' screen can't be kept here (%d x %d)", fw, fh);
        menu_no = true, menu_w[0] = menu_w[1] = 0;
        return false;
    }
    return true;
#else
    return false;
#endif
}

// the menu's changing: what was kept last is what it changes from, as it was, till it changes again
void gfx_menu_cut(void)
{
#ifndef __vita__
    menu_at ^= 1;
#endif
}

void gfx_menu_over(float a)
{
#ifndef __vita__
    const int old = menu_at ^ 1;
    if (!menu_w[old] || a <= 0)
        return;
    if (over_x <= 0 && over_y <= 0)
        gfx_over(true, true);
    gfx_2d();
    gfx_blend(BLEND_ALPHA);
    int x, y, w, h, fw, fh;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    const int my = (int)(gfx_over_y() * h / SCREEN_H + 0.5f), mx = (int)(gfx_over_x() * w / SCREEN_W + 0.5f);
    y -= my, h += 2 * my, x -= mx, w += 2 * mx;
    const float u0 = (float)x / fw, u1 = (float)(x + w) / fw, v0 = (float)(y + h) / fh, v1 = (float)y / fh;
    const float l = -gfx_over_x(), t = -gfx_over_y(), r = SCREEN_W - l, b = SCREEN_H - t;
    const uint32_t c = RGBA(255, 255, 255, (int)(255 * (a > 1 ? 1 : a)));
    gfx_flush();
    static Tex shown;
    if (menu_w[old] != fw || menu_h[old] != fh)
        return;                         // (the window's another size since)
    shown.id = menu_tex[old], shown.w = menu_w[old], shown.h = menu_h[old];
    gfx_tex(&shown);
    const float p[4][3] = {{l, t, 0}, {r, t, 0}, {r, b, 0}, {l, b, 0}}, uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
    const uint32_t cc[4] = {c, c, c, c};
    gfx_quad(p, uv, cc);
    gfx_flush();
    gfx_tex(NULL);
#else
    (void)a;
#endif
}

bool gfx_keep(void)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    int x, y, w, h, fw, fh, ps[4];
    if (kept_no || tgt_on || plat_pass_scissor(ps))
        return false;
    gfx_flush();
    pic_view(&x, &y, &w, &h, &fw, &fh);
    if (fw < 1 || fh < 1)
        return false;
    glGetError();
    if (!kept_tex)
        glGenTextures(1, &kept_tex);
    glBindTexture(GL_TEXTURE_2D, kept_tex);
    if (kept_w != fw || kept_h != fh) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, fw, fh, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
        kept_w = fw, kept_h = fh;
    }
    glDisable(GL_SCISSOR_TEST);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, fw, fh);
    current_tex = NULL;
    if (glGetError() != GL_NO_ERROR) {
        plat_log("gfx: the screen can't be kept here (%d x %d): every frame drawn whole", fw, fh);
        kept_no = true, kept_w = kept_h = 0;
        return false;
    }
    return true;
#elif defined(STAGE_FB)
    return small.t && small.laid;
#else
    return false;
#endif
}

// The window as it's drawn so far, as it is: a picture of its own, made on the graphics card (its first row is its bottom). NULL: not here
Tex * gfx_picture(void)
{
#ifdef __vita__
    return NULL;
#else
    int x, y, vw, vh, fw, fh;
    gfx_flush();
    pic_view(&x, &y, &vw, &vh, &fw, &fh);
    if (fw < 16 || fh < 16 || tgt_on)
        return NULL;
    Tex * t = calloc(1, sizeof(Tex));
    if (!t)
        return NULL;
    glGetError();
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    current_tex = NULL;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, fw, fh, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    glDisable(GL_SCISSOR_TEST);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, fw, fh);
    t->w = fw, t->h = fh, t->flip_v = true, t->bytes = (long long)fw * fh * 4;
    tex_bytes += t->bytes;
    if (glGetError() != GL_NO_ERROR) {
        tex_free(t);
        return NULL;
    }
    return t;
#endif
}

// The graphics card's own clock over the stage and over the rest of a frame: its answers come some frames late and are never waited for
#ifdef TARGET_FB
enum { CLOCK_RING = 8, CLOCK_ELAPSED = 0x88BF, CLOCK_RESULT = 0x8866, CLOCK_READY = 0x8867 };
static struct {
    int have;                   // 1 there, -1 not, 0 not looked yet
    void (APIENTRY * gen)(GLsizei, GLuint *);
    void (APIENTRY * begin)(GLenum, GLuint);
    void (APIENTRY * end)(GLenum);
    void (APIENTRY * get)(GLuint, GLenum, GLuint *);
    GLuint id[2][CLOCK_RING];
    bool out[2][CLOCK_RING];    // (asked, not answered yet)
    int at[2], on;              // (on: what's being timed, 1 more than it; 0 nothing)
    float ms[2];
} clk;
#endif

void gfx_clock(int what)
{
#ifdef TARGET_FB
    if (!clk.have) {
        clk.have = -1, clk.ms[0] = clk.ms[1] = -1;
        const struct { void ** to; const char * name; } want[] = {{(void **)&clk.gen, "glGenQueries"}, {(void **)&clk.begin, "glBeginQuery"},
                                                                  {(void **)&clk.end, "glEndQuery"}, {(void **)&clk.get, "glGetQueryObjectuiv"}};
        bool all = true;
        for (size_t i = 0; i < sizeof(want) / sizeof(want[0]) && all; i++)
            all = (*want[i].to = plat_gl_proc(want[i].name)) != NULL;
        if (all) {
            gfx_flush();
            while (glGetError() != GL_NO_ERROR)
                ;
            clk.gen(2 * CLOCK_RING, clk.id[0]);
            clk.begin(CLOCK_ELAPSED, clk.id[0][0]);
            clk.end(CLOCK_ELAPSED);
            clk.have = glGetError() == GL_NO_ERROR ? 1 : -1;        // (queries of old, that count pixels and tell no time)
        }
    }
    if (clk.have < 0 || clk.on == what + 1)
        return;
    gfx_flush();
    if (clk.on)
        clk.end(CLOCK_ELAPSED);
    clk.on = 0;
    if (what < 0) {
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < CLOCK_RING; i++) {
                GLuint ok = 0, ns = 0;
                if (clk.out[k][i])
                    clk.get(clk.id[k][i], CLOCK_READY, &ok);
                if (!ok)
                    continue;
                clk.get(clk.id[k][i], CLOCK_RESULT, &ns);
                clk.out[k][i] = false;
                // (one frame that took twenty times the rest - a model's pictures sent to the card as a menu opened - is no reason to call it slow: the menus went
                // to half their size for half a minute after each)
                const float one = clk.ms[k] < 0 ? ns * 1e-6f : fminf(ns * 1e-6f, clk.ms[k] * 2 + 0.5f);
                clk.ms[k] = clk.ms[k] < 0 ? one : clk.ms[k] + (one - clk.ms[k]) * 0.12f;
            }
        return;
    }
    const int i = clk.at[what];
    if (clk.out[what][i])
        return;                         // (the card's that many frames behind: this one goes untimed)
    clk.begin(CLOCK_ELAPSED, clk.id[what][i]);
    clk.out[what][i] = true, clk.at[what] = (i + 1) % CLOCK_RING, clk.on = what + 1;
#else
    (void)what;
#endif
}

float gfx_clock_ms(int what)
{
#ifdef TARGET_FB
    return clk.have > 0 ? clk.ms[what] : -1;
#else
    (void)what;
    return -1;
#endif
}

// how many samples a pixel the screen has (1: nothing's smoothed). Everywhere: a phone's HUD asks, and the browser's
int gfx_smoothed(void)
{
    static GLint n = -1;
    if (n < 0) {
        glGetIntegerv(0x80A9, &n);      // (GL_SAMPLES)
        glGetError();
        n = n < 1 ? 1 : n;
    }
    return n;
}

#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
// tests: what's been drawn since the last time it was asked that's near the lens, as parts of the picture: nearer than each of `at` (metres). zn, zf: where the lens' own depth begins and ends
void gfx_near(int layer, float zn, float zf, const float at[3], float out[3], float * nearest, float where[2])
{
    static float * was, * now;
    static int size;
    int x, y, w, h, fw, fh;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    gfx_flush();
    if (w * h > size)
        size = w * h, was = realloc(was, (size_t)size * 4), now = realloc(now, (size_t)size * 4);
    if (layer == 0)
        for (int i = 0; i < w * h; i++)
            was[i] = 1;
    glPixelStorei(0x0D05, 1);           // (GL_PACK_ALIGNMENT)
    glReadPixels(x, y, w, h, 0x1902, GL_FLOAT, now);
    const double za = (zf + zn) / (zf - zn), zb = 2.0 * zf * zn / (zf - zn);
    long n[3] = {0, 0, 0};
    double sx = 0, sy = 0;
    *nearest = 999;
    for (int i = 0; i < w * h; i++) {
        if (now[i] >= was[i] - 1e-7f)
            continue;
        const float d = (float)(zb / (za - (2.0 * now[i] - 1)));
        was[i] = now[i];
        if (d < *nearest)
            *nearest = d;
        for (int k = 0; k < 3; k++)
            n[k] += d < at[k];
        if (d < at[1])
            sx += i % w, sy += i / w;
    }
    for (int k = 0; k < 3; k++)
        out[k] = (float)n[k] / (float)(w * h);
    where[0] = n[1] ? (float)(sx / (double)n[1] / w) : 0, where[1] = n[1] ? (float)(1 - sy / (double)n[1] / h) : 0;
}
#endif

// The stage as a lens has it, done where its picture's laid over the window anyway: its lights brighter and its darks held down (measured beside World Tour's own footage of the same
// room: ours was a fifth darker in its lights, no darker in its darks - a grey picture), the brightest eased in with their colour kept; and at 75% or 50% enlarged by a cubic
// curve instead of a straight line, which is as sharp again. OpenGL 2: without it the picture's laid as it is
enum { S_FRAGMENT = 0x8B30, S_VERTEX = 0x8B31, S_COMPILED = 0x8B81, S_LINKED = 0x8B82 };
static struct {
    int have;                   // 0 not looked, 1 there, -1 not
    GLuint prog;
    GLint u_size, u_k;
    GLuint (APIENTRY * shader)(GLenum);
    void (APIENTRY * source)(GLuint, GLsizei, const char * const *, const GLint *);
    void (APIENTRY * compile)(GLuint);
    void (APIENTRY * shader_is)(GLuint, GLenum, GLint *);
    GLuint (APIENTRY * program)(void);
    void (APIENTRY * attach)(GLuint, GLuint);
    void (APIENTRY * link)(GLuint);
    void (APIENTRY * program_is)(GLuint, GLenum, GLint *);
    void (APIENTRY * use)(GLuint);
    GLint (APIENTRY * where)(GLuint, const char *);
    void (APIENTRY * set4)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
} lens;
static float lens_k[4] = {1.45f, 0.035f, 1.05f, 0.50f};         // the gain, how far up the darks are held, the colour, where the bright ones start to ease
static bool lens_off;

#ifdef GHV_CORE
#define LENS_HEAD GLSL_HEAD "#define TEX texture\nin vec2 uv; out vec4 OUT;\n"
static const char * const lens_vertex = GLSL_HEAD "layout(location=0) in vec3 p; layout(location=1) in vec2 q; out vec2 uv;\nvoid main() { uv = q; gl_Position = vec4(p, 1.0); }\n";
#else
#define LENS_HEAD "#version 120\n#define TEX texture2D\n#define OUT gl_FragColor\nvarying vec2 uv;\n"
static const char * const lens_vertex = "#version 120\nvarying vec2 uv;\nvoid main() { uv = gl_MultiTexCoord0.xy; gl_Position = gl_Vertex; }\n";
#endif
// The eye behind it: a wide shot at night, with the stage a lit patch in the middle, was a black picture (one second in ten at the State Fair). It looks at all of the stage's picture first, at 144 places, and opens for a
// dark one as a camera does: up to 1.8 times for the darkest there are, nothing for one that's as light as most. What's bright stays as it was
#ifdef GHV_CORE
#define EYE_IN GLSL_HEAD "#define LOOK(q) textureLod(t, q, 0.0)\nlayout(location=0) in vec3 p; layout(location=1) in vec2 q; out vec2 uv; flat out float open;\n"
#define EYE_OUT "  uv = q; gl_Position = vec4(p, 1.0);\n"
#define LENS_OPEN "flat in float open;\n"
#else
#define EYE_IN "#version 120\n#define LOOK(q) texture2DLod(t, q, 0.0)\nvarying vec2 uv; varying float open;\n"
#define EYE_OUT "  uv = gl_MultiTexCoord0.xy; gl_Position = gl_Vertex;\n"
#define LENS_OPEN "varying float open;\n"
#endif
static const char * const eye_vertex = EYE_IN
    "uniform sampler2D t; uniform vec4 size;\n"
    "void main() {\n"
    EYE_OUT
    "  float sum = 0.0;\n"
    "  for (int y = 0; y < 9; y++)\n"
    "    for (int x = 0; x < 16; x++)\n"
    "      sum += min(dot(LOOK(vec2((float(x) + 0.5) / 16.0, (float(y) + 0.5) / 9.0)).rgb, vec3(0.299, 0.587, 0.114)), 0.55);\n"
    "  open = size.w > 0.5 ? clamp(pow(0.17 / max(sum / 144.0, 0.02), 0.8), 1.0, 1.8) : 1.0;\n"
    "}\n";

#define LENS_BODY \
    "uniform sampler2D t; uniform vec4 size; uniform vec4 k;\n" \
    "vec3 at(float x, float y) { return TEX(t, vec2(x, y)).rgb; }\n" \
    "void main() {\n" \
    "  vec3 c;\n" \
    "  if (size.z > 0.5) {\n" \
    "    vec2 p = uv * size.xy, q = floor(p - 0.5) + 0.5, f = p - q;\n" \
    "    vec2 a = f * (-0.5 + f * (1.0 - 0.5 * f)), b = 1.0 + f * f * (-2.5 + 1.5 * f), d = f * (0.5 + f * (2.0 - 1.5 * f)), e = f * f * (-0.5 + 0.5 * f);\n" \
    "    vec2 m = b + d, x0 = (q - 1.0) / size.xy, x1 = (q + d / m) / size.xy, x2 = (q + 2.0) / size.xy;\n" \
    "    c = at(x1.x, x0.y) * m.x * a.y + at(x0.x, x1.y) * a.x * m.y + at(x1.x, x1.y) * m.x * m.y + at(x2.x, x1.y) * e.x * m.y + at(x1.x, x2.y) * m.x * e.y;\n" \
    "    c = max(c / (m.x * a.y + a.x * m.y + m.x * m.y + e.x * m.y + m.x * e.y), 0.0);\n" \
    "  } else c = TEX(t, uv).rgb;\n" \
    "  float l = dot(c, vec3(0.299, 0.587, 0.114));\n" \
    "  c = max(l + (c - l) * k.z, 0.0) * k.x;\n" \
    "  c = c * open / (1.0 + c * (open - 1.0));\n" \
    "  c = c * c / (c + k.y / open);\n" \
    "  float top = max(c.r, max(c.g, c.b));\n" \
    "  if (top > k.w) c *= (k.w + (1.0 - k.w) * (1.0 - exp(-(top - k.w) / (1.0 - k.w)))) / top;\n" \
    /* (the darks brought down are few steps apart: broken up, or they'd show as rings) */ \
    "  OUT = vec4(c + (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0, 1.0);\n" \
    "}\n"
static const char * const lens_fragment = LENS_HEAD LENS_OPEN LENS_BODY, * const lens_plain = LENS_HEAD "const float open = 1.0;\n" LENS_BODY;      // (a card that can't look at a picture from there: as it was)

// And its edges, on a screen with nothing smoothed (a PS5's, as its player had set it: the stage at half, each step of an edge two pixels tall on the television). Each pixel an edge goes by looks along it both
// ways for where it steps up or down, and takes as much of its neighbour across the edge as a slope between the two would have there: what a card that smooths draws, near enough, for one more pass over the
// small picture
static const char * const soft_fragment = LENS_HEAD
    "uniform sampler2D t; uniform vec4 size;\n"
    "float Y(vec2 p) { return dot(TEX(t, p).rgb, vec3(0.299, 0.587, 0.114)); }\n"
    "void main() {\n"
    "  vec2 x = vec2(1.0 / size.x, 0.0), y = vec2(0.0, 1.0 / size.y);\n"
    "  float m = Y(uv), n = Y(uv - y), s = Y(uv + y), w = Y(uv - x), e = Y(uv + x);\n"
    "  float hi = max(m, max(max(n, s), max(w, e))), range = hi - min(m, min(min(n, s), min(w, e)));\n"
    "  vec2 at = uv;\n"
    "  if (range > max(0.028, hi * 0.11)) {\n"
    "    float nw = Y(uv - x - y), ne = Y(uv + x - y), sw = Y(uv - x + y), se = Y(uv + x + y);\n"
    "    bool flat_ = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e) >= abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * m) + abs(sw + se - 2.0 * s);\n"
    "    float a = flat_ ? n : w, b = flat_ ? s : e;\n"
    "    bool up = abs(a - m) >= abs(b - m);\n"
    "    vec2 over = (flat_ ? y : x) * (up ? -1.0 : 1.0), on = flat_ ? x : y;\n"
    "    float mean = (m + (up ? a : b)) * 0.5, much = max(abs(a - m), abs(b - m)) * 0.25, la = 1.0, lb = 1.0, ya = 0.0, yb = 0.0;\n"
    "    bool da = false, db = false;\n"
    "    for (int i = 0; i < 10; i++) {\n"
    "      float go = i < 4 ? 1.0 : i < 8 ? 2.0 : 5.0;\n"
    "      if (!da) { ya = Y(uv + over * 0.5 - on * la) - mean; da = abs(ya) >= much; if (!da) la += go; }\n"
    "      if (!db) { yb = Y(uv + over * 0.5 + on * lb) - mean; db = abs(yb) >= much; if (!db) lb += go; }\n"
    "      if (da && db) break;\n"
    "    }\n"
    "    float off = (((la < lb ? ya : yb) < 0.0) != (m < mean)) ? 0.5 - min(la, lb) / (la + lb) : 0.0;\n"
    // (and a lone pixel, a wire or a string a part of one wide: toward what's round it)
    "    float lone = clamp(abs((2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0 - m) / range, 0.0, 1.0);\n"
    "    lone = (3.0 - 2.0 * lone) * lone * lone;\n"
    "    at += over * max(off, lone * lone * 0.55);\n"
    "  }\n"
    "  OUT = vec4(TEX(t, at).rgb, 1.0);\n"
    "}\n";
static GLuint soft_prog;
static GLint soft_size;

static GLuint lens_made(const char * vertex, const char * fragment)
{
    const char * const src[2] = {vertex, fragment};
    const GLuint p = lens.program();
    GLint ok = 0;
    for (int i = 0; i < 2; i++) {
        const GLuint s = lens.shader(i ? S_FRAGMENT : S_VERTEX);
#ifdef GHV_CORE
        gc_shader_said(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER, 1, &src[i]);
#endif
        lens.source(s, 1, &src[i], NULL), lens.compile(s), lens.shader_is(s, S_COMPILED, &ok);
        if (!ok) {
#ifdef GHV_CORE
            char why[300] = "";
            glGetShaderInfoLog(s, sizeof(why), NULL, why);
            plat_log("gfx: a picture's shader: %s", why);
#endif
            return 0;
        }
        lens.attach(p, s);
    }
    lens.link(p), lens.program_is(p, S_LINKED, &ok);
    return ok ? p : 0;
}

static bool lens_ready(void)
{
    if (lens.have)
        return lens.have > 0;
    lens.have = -1;
    if (getenv("GHV_NOLENS"))           // tests: the stage's picture as it's drawn
        return false;
    if (getenv("GHV_LENS"))
        sscanf(getenv("GHV_LENS"), "%f %f %f %f", &lens_k[0], &lens_k[1], &lens_k[2], &lens_k[3]);
    const char * v = (const char *)glGetString(GL_VERSION);
    const struct { void ** to; const char * name; } want[] = {
        {(void **)&lens.shader, "glCreateShader"}, {(void **)&lens.source, "glShaderSource"}, {(void **)&lens.compile, "glCompileShader"}, {(void **)&lens.shader_is, "glGetShaderiv"},
        {(void **)&lens.program, "glCreateProgram"}, {(void **)&lens.attach, "glAttachShader"}, {(void **)&lens.link, "glLinkProgram"}, {(void **)&lens.program_is, "glGetProgramiv"},
        {(void **)&lens.use, "glUseProgram"}, {(void **)&lens.where, "glGetUniformLocation"}, {(void **)&lens.set4, "glUniform4f"}};
    bool all = gl_number(v) >= 2.0;
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]) && all; i++)
        all = (*want[i].to = plat_gl_proc(want[i].name)) != NULL;
    if (!all)
        return false;
    if (!(lens.prog = lens_made(eye_vertex, lens_fragment)) && !(lens.prog = lens_made(lens_vertex, lens_plain)))
        return false;
    if ((soft_prog = getenv("GHV_NOSOFTEDGE") ? 0 : lens_made(lens_vertex, soft_fragment)))         // (GHV_NOSOFTEDGE=1: the steps as they are)
        soft_size = lens.where(soft_prog, "size");
    lens.u_size = lens.where(lens.prog, "size"), lens.u_k = lens.where(lens.prog, "k");
    lens.have = 1;
    return true;
}

// a picture w x h of tw x th over the whole window
static void whole_window(GLuint id, int w, int h, int tw, int th, int fw, int fh, bool edges)
{
    BEFORE_STATE();
    const bool through = edges || (!lens_off && lens_ready());
    if (edges) {
        lens.use(soft_prog);
        lens.set4(soft_size, (float)tw, (float)th, 0, 0);
        glDisable(GL_BLEND);
    } else if (through) {
        lens.use(lens.prog);
        static int eye = -1;
        if (eye < 0)
            eye = getenv("GHV_NOEYE") == NULL;          // (tests: GHV_NOEYE=1: as dark as it comes)
        lens.set4(lens.u_size, (float)tw, (float)th, w < fw * 0.99f ? 1.0f : 0.0f, (float)eye);
        lens.set4(lens.u_k, lens_k[0], lens_k[1], lens_k[2], lens_k[3]);
        glDisable(GL_BLEND);
    }
    glViewport(0, 0, fw, fh);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gfx_blend(BLEND_ALPHA);
    Tex t = {0};
    t.id = id, t.w = tw, t.h = th;
    gfx_tex(&t);
    const float u = (float)w / tw, v = (float)h / th;
    const float q[4][3] = {{-1, 1, 0}, {1, 1, 0}, {1, -1, 0}, {-1, -1, 0}}, uv[4][2] = {{0, v}, {u, v}, {u, 0}, {0, 0}};
    const uint32_t c[4] = {0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};
    gfx_quad(q, uv, c);
    gfx_flush();
    current_tex = NULL;
    if (through) {
        glEnable(GL_BLEND);
        lens.use(0);
    }
}
#endif

static bool stage_over(bool from_kept, bool whole)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    static GLuint tex;
    static int tw, th;
    static bool no;
    int x, y, w, h, fw, fh, ps[4];
    if (no || tgt_on || (whole && plat_render_scale() >= 0.99f) || plat_pass_scissor(ps) || (!whole && (lens_off || !lens_ready())))
        return false;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    if (fw < 1 || fh < 1 || (from_kept && (kept_no || kept_w != fw || kept_h != fh)))
        return false;
    gfx_flush();
    const int sw = fw, sh = fh;
    if (from_kept) {
        glBindTexture(GL_TEXTURE_2D, kept_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    } else {
        glGetError();
        if (!tex)
            glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        if (tw != sw || th != sh) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, sw, sh, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
            tw = sw, th = sh;
        }
        glDisable(GL_SCISSOR_TEST);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, sw, sh);
        if (glGetError() != GL_NO_ERROR) {
            no = true, tw = th = 0;     // (stretched at the end, as ever)
            current_tex = NULL;
            return false;
        }
        if (gfx_smoothed() < 2 && plat_render_scale() < 0.99f && lens_ready() && soft_prog) {
            // (its edges, at its own size where it is, and it's copied over again. Nothing for a card; what a driver makes of the copy is timed, and where it's dear the steps stay)
            static double took;
            static int times;
            const int64_t t0 = plat_now_us();
            current_tex = NULL;
            whole_window(tex, sw, sh, sw, sh, sw, sh, true);
            glBindTexture(GL_TEXTURE_2D, tex);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, sw, sh);
            if (++times > 60 && times <= 360)
                took += (double)(plat_now_us() - t0) / 300000;
            if (times == 360) {
                plat_log("gfx: the small stage's edges smoothed, %.2f ms of a frame%s", took, took > 0.8 ? ": too dear here, left as they are" : "");
                if (took > 0.8)
                    soft_prog = 0;
            }
        }
    }
    current_tex = NULL;
    if (whole)
        plat_render_whole(true);
    pic_view(&x, &y, &w, &h, &fw, &fh);
    whole_window(from_kept ? kept_tex : tex, sw, sh, sw, sh, fw, fh, false);
    gfx_2d();
    return true;
#else
    (void)from_kept, (void)whole;
    return false;
#endif
}

// What's drawn so far - the stage, at Graphics' 75% or 50% - stretched over the window now, and the rest of the frame at the window's own size: the
// highway and the HUD sharp over it. (All of it was drawn small and stretched at the end: with the user's half, "top left hud is still ugly as heel".) from_kept:
// it's the picture gfx_keep has that goes under them. False: nothing to stretch, or it can't be here
bool gfx_sharp(bool from_kept)
{
    return stage_over(from_kept, true);
}

// the same at the stage's own size, for the lens alone
bool gfx_through_lens(bool from_kept)
{
    return stage_over(from_kept, false);
}

bool gfx_sharp_fits(GfxSharp * s, float have, float stage)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    const float rs = plat_render_scale(), rest = gfx_clock_ms(1);
    static int never = -1;
    if (never < 0)
        never = getenv("GHV_NOSHARP") ? 1 : getenv("GHV_SHARP") ? 2 : 0;    // tests: all of it small, as before; whatever the clock says
    if (never == 2)
        return s->on = rs < 0.99f;
    if (never || rs >= 0.99f || rest < 0 || stage < 0)
        return s->on = false;               // (a card without a clock: an old one)
    s->n++;
    const bool was = s->on;
    if (was && s->n > 90 && stage + rest > have * 0.85f)
        s->on = false, s->n = -5000;        // (it was too much after all: not again for a while)
    else if (!was && s->n > 45 && stage + rest / (rs * rs) < have * 0.6f)
        s->on = true, s->n = 0;
    if (was != s->on)
        plat_log("gfx: over the %d%% stage, the rest at %s: %.2f + %.2f ms of the card's, of %.2f", (int)(rs * 100 + 0.5f), s->on ? "the window's own size" : "that too", stage, rest, have);
    return s->on;
#else
    (void)s, (void)have, (void)stage;
    return false;
#endif
}

// A phone's, a browser's or the Vita's stage, on a device behind its time or by its Resolution setting: drawn `lines` high in a picture of its own instead of the screen's height, laid over the screen when
// it's done, and the highway and the HUD sharp over it (gfx_small_done). After gfx_begin and gfx_over. False: as ever, at the screen's own size
#ifdef STAGE_FB
#ifdef __vita__
static unsigned fb_make(unsigned tex, int w, int h)
{
    (void)w, (void)h;
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    if (fb) {
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    return fb;
}

static void fb_on(unsigned fb) { glBindFramebuffer(GL_FRAMEBUFFER, fb); }
#endif

static bool small_start(int sw, int sh, float k)
{
    if (small.t && (small.t->w != sw || small.t->h != sh))
        tex_free(small.t), small.t = NULL;
    if (!small.t && (small.t = gfx_target_new(sw, sh)) && !(small.t->fbo = fb_make(small.t->id, sw, sh))) {
        tex_free(small.t), small.t = NULL;
        no_fb = true;
    }
    if (!small.t)
        return false;
    gfx_flush();
    fb_on(small.t->fbo);
    small.k = k, small.on = true, small.laid = false;
    current_tex = NULL;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, sw, sh);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return true;
}
#endif

// A browser shows what's been drawn whenever the game stops to wait, and a menu stops in the middle of its frame for a rocker or a picture that hasn't come down
// yet: half a menu stood there till it had. On: each frame drawn apart, and laid on the screen when it's whole (gfx_end)
static bool apart;
void gfx_apart(bool on)
{
    apart = on;
}

bool gfx_small(int lines)
{
#ifdef STAGE_FB
    int x, y, w, h, fw, fh;
    if (small.on || tgt_on || no_fb)
        return false;
#ifndef __vita__
    int ps[4];
    if (plat_pass_scissor(ps))
        return false;
#endif
    pic_view(&x, &y, &w, &h, &fw, &fh);
    // (below nothing: as many as there are, in a picture of its own all the same - one that's going to be laid down twice, gfx_keep)
    const bool all = lines < 0;
    lines = all ? h : lines;
    if (lines < 64 || h < 64 || (!all && lines * 20 > h * 19))
        return false;
    // (whole pixels both ways, and a multiple of four: the picture's own edges fall on them. The lines are the picture's: a phone held upright has its buttons under it, in the same window)
    const int sh = (fh == h ? lines : (int)((float)fh * lines / h + 0.5f)) & ~3, sw = (int)((float)fw * sh / fh + 3) & ~3;
    if (!small_start(sw, sh, (float)sh / fh))
        return false;
    gfx_2d();
    return true;
#else
    (void)lines;
    return false;
#endif
}

#ifdef STAGE_FB
static void small_lay(void)
{
    // over all of the window, corner to corner, whatever part of it is the picture's
    int x, y, w, h, fw, fh;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    glViewport(0, 0, fw, fh);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, fw, 0, fh, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_BLEND);
    gfx_tex(small.t);
    const float p[4][3] = {{0, 0, 0}, {(float)fw, 0, 0}, {(float)fw, (float)fh, 0}, {0, (float)fh, 0}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t c[4] = {WHITE, WHITE, WHITE, WHITE};
    const int a = quad_a;
    quad_a = 256;
    gfx_quad(p, uv, c);
    quad_a = a;
    gfx_flush();
    glEnable(GL_BLEND);
    gfx_2d();
}
#endif

void gfx_small_done(void)
{
#ifdef STAGE_FB
    if (!small.on)
        return;
    gfx_flush();
    small.on = false;
    fb_on(0);
    current_tex = NULL;
    small_lay();
    small.laid = true;
#endif
}

// (gfx_begin and gfx_over first, as for a frame drawn whole)
bool gfx_show_kept(void)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    int x, y, w, h, fw, fh, ps[4];
    pic_view(&x, &y, &w, &h, &fw, &fh);
    if (kept_no || !kept_w || kept_w != fw || kept_h != fh || tgt_on || plat_pass_scissor(ps))
        return false;
    gfx_flush();
    whole_window(kept_tex, fw, fh, fw, fh, fw, fh, false);
    gfx_2d();
    return true;
#elif defined(STAGE_FB)
    int x, y, w, h, fw, fh;
    pic_view(&x, &y, &w, &h, &fw, &fh);
    if (!small.t || !small.laid || small.on || tgt_on || (int)((float)fw * small.t->h / fh + 3) / 4 != small.t->w / 4)
        return false;                   // (none, or the window's another shape since)
    gfx_flush();
    small_lay();
    return true;
#else
    return false;
#endif
}

// a target's picture as the screen's picture is read (its first row the bottom): turned the right way up
void gfx_tex_flip(bool on)
{
    BEFORE_STATE();
    gfx_flush();
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    if (on) {
        glTranslatef(0, 1, 0);
        glScalef(1, -1, 1);
    }
    glMatrixMode(GL_MODELVIEW);
}

// whether the stage goes through the lens here (a PC's): where it doesn't, its lights are made as much stronger themselves
void gfx_lens(bool on)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    lens_off = !on;
#else
    (void)on;
#endif
}

bool gfx_lens_on(void)
{
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    return !lens_off && lens_ready();
#else
    return false;
#endif
}

void gfx_begin(float r, float g, float b)
{
    BEFORE_STATE();
    draw_calls = 0;
    over_y = over_x = 0;
#ifdef __EMSCRIPTEN__
    wg_frame();
    if (apart && !small.on && !tgt_on && !no_fb) {
        int x, y, w, h, fw, fh;
        pic_view(&x, &y, &w, &h, &fw, &fh);
        if (fw > 0 && fh > 0)
            small_start(fw, fh, 1);
    }
#endif
    vbo_reap();
#ifdef __vita__
    glViewport(0, 0, SCREEN_W, SCREEN_H);
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
#else
    // a window or a phone's screen of any shape: black all over, then the picture as big as fits, in the middle
    int vx, vy, vw, vh, fw, fh, ps[4];
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    bool pass = plat_pass_scissor(ps);      // a second view of a menu: only its own stretch of the screen
    if (pass) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(ps[0], ps[1], ps[2], ps[3]);
    }
    glViewport(0, 0, fw, fh);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(vx, vy, vw, vh);
    if (r > 0 || g > 0 || b > 0) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(vx, vy, vw, vh);
        if (pass)
            glScissor(ps[0], ps[1], ps[2], ps[3]);
        glClearColor(r, g, b, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (!pass)
            glDisable(GL_SCISSOR_TEST);
    }
#endif
}

#ifndef __vita__
// tests (GHV_FLUSHLOG=N): what ends the batches on the Nth frame - texture changes by (from, to), blend changes, meshes
static int fl_on = -1, fl_frame, fl_blend, fl_mesh, fl_n;
static unsigned fl_from[64], fl_to[64], fl_cnt[64];
static void fl_tex(unsigned from, unsigned to)
{
    for (int i = 0; i < fl_n; i++)
        if (fl_from[i] == from && fl_to[i] == to) {
            fl_cnt[i]++;
            return;
        }
    if (fl_n < 64)
        fl_from[fl_n] = from, fl_to[fl_n] = to, fl_cnt[fl_n++] = 1;
}
#endif

// a dark veil laid over the finished picture (the menus fading up as a screen changes); 0: none
static int end_veil;
void gfx_end_veil(int alpha)
{
    end_veil = alpha < 0 ? 0 : alpha > 255 ? 255 : alpha;
}

void gfx_end(void)
{
    if (end_veil > 0) {
        if (over_x <= 0 && over_y <= 0)
            gfx_over(true, true);       // (to the screen's edges: the ground's there too; gfx_begin takes it off)
        gfx_2d();
        gfx_blend(BLEND_ALPHA);
        gfx_rect(0, 0, SCREEN_W, SCREEN_H, (uint32_t)end_veil << 24);
    }
    gfx_flush();
#ifdef __EMSCRIPTEN__
    if (apart)
        gfx_small_done();
#endif
#ifndef __vita__
    if (fl_on < 0)
        fl_on = getenv("GHV_FLUSHLOG") ? atoi(getenv("GHV_FLUSHLOG")) : 0;
    if (fl_on > 0 && ++fl_frame == fl_on) {
        fprintf(stderr, "flushlog: %d draw calls this frame; blend %d, meshes %d; texture changes:\n", draw_calls, fl_blend, fl_mesh);
        for (int i = 0; i < fl_n; i++)
            fprintf(stderr, "flushlog:   %u -> %u  x%u\n", fl_from[i], fl_to[i], fl_cnt[i]);
    }
    if (fl_on > 0 && fl_frame == fl_on - 1)
        fl_blend = fl_mesh = fl_n = 0;
#endif
}

void gfx_flush(void)
{
    if (quad_count == 0)
        return;
#ifdef GHV_CORE
    {
        GLuint ids[32];
        for (int i = 0; i < q_ntex; i++)
            ids[i] = q_tex[i]->id;
        const bool mixed = q_ntex > 1 || q_modes == 3;
        blend_tell(mixed ? -2 : q_modes == 2 ? BLEND_ADD : q_modes == 1 ? BLEND_ALPHA : current_blend);
        typedef char same[sizeof(Vtx) == sizeof(SoupCorner) ? 1 : -1];
        (void)sizeof(same);
        gc_quads((const SoupCorner *)verts, quad_count, ids, q_ntex, mixed);
        quad_count = q_ntex = q_modes = 0;
        draw_calls++;
        blend_tell(current_blend);
        return;
    }
#endif
    glBindTexture(GL_TEXTURE_2D, (current_tex ? current_tex : white)->id);
#ifdef __vita__
    glVertexPointer(3, GL_FLOAT, 12, q_xyz);
    glTexCoordPointer(2, GL_FLOAT, 8, q_uv);
    glColorPointer(4, GL_UNSIGNED_BYTE, 4, q_col);
    glDrawArrays(GL_QUADS, 0, quad_count * 4);
#elif defined(__EMSCRIPTEN__)
    wg_quads(verts, quad_count);
#elif !defined(GHV_CORE)
    glVertexPointer(3, GL_FLOAT, sizeof(Vtx), &verts[0].x);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vtx), &verts[0].u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vtx), &verts[0].c);
    glDrawElements(GL_TRIANGLES, quad_count * 6, GL_UNSIGNED_SHORT, indices);
    copy_bytes += quad_count * 4 * 24;
#endif
    quad_count = 0;
    draw_calls++;
}

// tests (GHV_PROFILE): what the Vita's GL copies for a frame's draws: every array that isn't in a buffer, from its start
// to the draw's highest corner, each draw again (vitaGL's pool for it is 10.7 MB a frame)
long long gfx_copy_bytes(void)
{
    long long b = copy_bytes;
    copy_bytes = 0;
    return b;
}
#ifndef __vita__
static void copy_count(const uint16_t * idx, int n, int stride, bool idx_too)
{
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_PROFILE") != NULL;
    if (!on)
        return;
    int top = 0;
    for (int i = 0; stride && i < n; i++)
        top = idx[i] > top ? idx[i] : top;
    copy_bytes += (long long)(top + 1) * stride + (idx_too ? n * 2 : 0);
}
#endif

int gfx_draw_calls(void)
{
    return draw_calls;
}

// drawing under the picture (a phone held upright): 960 across, `below` down, y from the picture's bottom edge
void gfx_below_begin(float below)
{
#ifndef __vita__
    gfx_flush();
    int vx, vy, vw, vh, fw, fh;
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    glViewport(vx, 0, vw, vy);         // as wide as the picture (its sides are off the screen too)
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, SCREEN_W, below, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
#else
    (void)below;
#endif
}

// the picture and the strip under it as one: 960 across, SCREEN_H + below down (a phone held upright)
void gfx_2d_tall(float below)
{
#ifndef __vita__
    gfx_flush();
    int vx, vy, vw, vh, fw, fh;
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    glViewport(vx, 0, vw, vy + vh);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, SCREEN_W, SCREEN_H + below, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
#else
    (void)below;
#endif
}

void gfx_below_end(void)
{
#ifndef __vita__
    gfx_flush();
    int vx, vy, vw, vh, fw, fh;
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    glViewport(vx, vy, vw, vh);
#endif
}

// the whole window, 0..1 across and down, whatever shape it is (false: the Vita, whose picture is the window)
bool gfx_window_begin(void)
{
#ifndef __vita__
    gfx_flush();
    int vx, vy, vw, vh, fw, fh;
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    glViewport(0, 0, fw, fh);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 1, 1, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    return true;
#else
    return false;
#endif
}

void gfx_window_end(void)
{
    gfx_flush();
    gfx_2d();
}

void gfx_window_size(int * w, int * h)
{
    *w = SCREEN_W, *h = SCREEN_H;
#ifndef __vita__
    int vx, vy, vw, vh;
    pic_view(&vx, &vy, &vw, &vh, w, h);
#endif
}

static float xf_s = 1, xf_ox, xf_oy;
static float en_dx, en_s = 1;       // gfx_enter: a menu's things coming in (moved and grown about the middle)

void gfx_enter(float dx, float s, float alpha, bool apply)
{
    gfx_flush();
    en_dx = dx;
    en_s = s > 0.5f ? s : 1;
    quad_a = alpha >= 1 ? 256 : alpha <= 0 ? 0 : (int)(alpha * 256);
    if (apply)
        gfx_2d();
}


#ifdef __vita__
static float prj_x[2] = {1, 0}, prj_y[2] = {1, 0};      // gfx_2d's own projection: across and down, by and plus (gfx_skin_on)
#endif

void gfx_2d(void)
{
    gfx_flush();
#ifndef __vita__
    {
        int vx, vy, vw, vh, fw, fh;
        pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
        if (gfx_over_y() > 0 && !tgt_on) {
            int more = (int)(gfx_over_y() * vh / SCREEN_H + 0.5f);
            vy -= more, vh += 2 * more;
        }
        if (gfx_over_x() > 0 && !tgt_on) {
            int more = (int)(gfx_over_x() * vw / SCREEN_W + 0.5f);
            vx -= more, vw += 2 * more;
        }
        glViewport(vx, vy, vw, vh);         // (gfx_2d_tall widens it)
    }
#endif
    const float ov = gfx_over_y(), oh = gfx_over_x();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    // (gfx_2d_xform: what's drawn at x, y lands at ox + s x, oy + s y: two players' scores each in their half)
    // (gfx_enter's on top, about the picture's middle: x lands at cx + en_s (xf_ox + xf_s x - cx) + en_dx)
    float s = xf_s * en_s, ox = SCREEN_W * 0.5f + en_s * (xf_ox - SCREEN_W * 0.5f) + en_dx,
          oy = SCREEN_H * 0.5f + en_s * (xf_oy - SCREEN_H * 0.5f);
    glOrtho((-ox - oh) / s, (SCREEN_W - ox + oh) / s, (SCREEN_H - oy + ov) / s, (-oy - ov) / s, -1, 1);
#ifdef __vita__
    {
        const float l = (-ox - oh) / s, r = (SCREEN_W - ox + oh) / s, b = (SCREEN_H - oy + ov) / s, t = (-oy - ov) / s;
        prj_x[0] = 2 / (r - l), prj_x[1] = -(r + l) / (r - l), prj_y[0] = 2 / (t - b), prj_y[1] = -(t + b) / (t - b);
    }
#endif
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

#ifdef __vita__
// ---------------------------------------------------------------------------------------- the band posed by the GPU
// The Vita's processor posed and lit every corner of the band: 12,600 a member, a hundred and fifty of its cycles each by the book and twice that in their hands (the memory's slow), 27 ms of two cores
// for a frame of 16.7 - both of them full, the sound waiting its turn, and every camera cut posing whoever's in it on the main one. This is the same sum (pose_neon.inc: CHANGE ALL THREE TOGETHER), done
// where the triangles go anyway: what's sent for a pose is its bones, 6 KB, and its light.
//   uL: 0 the key light's way, how much there is everywhere; 1 the show's from the side, how much; 2 the eye's, what the key adds; 3 from behind, 1 - the share of the rim that's there anyway; 4 half way between
//   the light and the eye, that share; 5 how much darker from below (by the normal; and 1 less it), the shine, the alpha; then for their clothes and again for their skin: the light at the floor, what it
//   gains a metre up, the rim's colour, the side's, and what the fill has of the show's
static const char * const SKIN_V =
    "uniform Pose { float4 b[408]; } P : BUFFER[0];\n"
    "uniform Paint { float4 m[144]; } Q : BUFFER[1];\n"
    "void main(float3 aPos, float4 aNor, float4 aBone, float4 aPart, float2 aUv, uniform float4 uM[4], uniform float4 uL[16],\n"
    "          float4 out oPos : POSITION, float4 out oCol : COLOR0, float2 out oUv : TEXCOORD0)\n"
    "{\n"
    "    int a = int(aBone.x) * 3, c = int(aBone.y) * 3, e = int(aBone.z) * 3, k = int(aBone.w) * 6;\n"
    "    float w1 = aPart.y, w2 = aPart.z, w0 = 1.0f - w1 - w2;\n"
    "    float4 r0 = P.b[a], r1 = P.b[a + 1], r2 = P.b[a + 2];\n"
    "    float3 n = float3(dot(r0.xyz, aNor.xyz), dot(r1.xyz, aNor.xyz), dot(r2.xyz, aNor.xyz));\n"
    "    r0 = r0 * w0 + P.b[c] * w1 + P.b[e] * w2;\n"
    "    r1 = r1 * w0 + P.b[c + 1] * w1 + P.b[e + 1] * w2;\n"
    "    r2 = r2 * w0 + P.b[c + 2] * w1 + P.b[e + 2] * w2;\n"
    "    float4 p = float4(aPos, 1.0f);\n"
    "    float4 q = float4(dot(r0, p), dot(r1, p), dot(r2, p), 1.0f);\n"
    "    oPos = float4(dot(uM[0], q), dot(uM[1], q), dot(uM[2], q), dot(uM[3], q));\n"
    "    float nl = 0.5f + dot(n, uL[0].xyz), up = uL[5].y + uL[5].x * n.y, amb = uL[0].w * up, lit = amb + nl * nl * up * uL[2].w;\n"
    "    float side = max(dot(n, uL[1].xyz), 0.0f); side = side * side * uL[1].w;\n"
    "    float sq = abs(dot(n, uL[2].xyz)), ed = 1.0f - sq, e2 = ed * ed;\n"
    "    float rim = e2 * e2 * ed * (uL[4].w + saturate(dot(n, uL[3].xyz)) * uL[3].w);\n"
    "    float h = max(dot(n, uL[4].xyz), 0.0f); h *= h; h *= h; h *= h; h *= h;\n"
    "    float4 m0 = Q.m[k], m1 = Q.m[k + 1], m2 = Q.m[k + 2], m3 = Q.m[k + 3], m4 = Q.m[k + 4], m5 = Q.m[k + 5];\n"
    "    h *= uL[5].z * m0.w;\n"
    "    float t = nl * m2.w + m3.w;\n"
    "    float3 way = t > 0.0f ? m3.xyz : m4.xyz;\n"
    "    t = min(abs(t), 1.0f); t = t * t * (3.0f - 2.0f * t);\n"
    "    float u = min(sq * m4.w, 1.0f), f = 0.149f + u * (m5.x + u * m5.y); f = f * f * (3.0f - 2.0f * f);\n"
    "    float3 ramp = m2.xyz + t * way, alb = m1.xyz + f * m0.xyz;\n"
    "    float3 bot = lerp(uL[6].xyz, uL[11].xyz, m1.w), span = lerp(uL[7].xyz, uL[12].xyz, m1.w), rimc = lerp(uL[8].xyz, uL[13].xyz, m1.w);\n"
    "    float3 sidec = lerp(uL[9].xyz, uL[14].xyz, m1.w), fillc = lerp(uL[10].xyz, uL[15].xyz, m1.w);\n"
    "    float g = clamp(q.y, 0.0f, 2.13f);\n"
    "    float3 col = ((lit + amb * fillc) * ramp * alb + h) * (bot + g * span) + (rim * rimc + side * sidec) * alb;\n"
    "    oCol = float4(saturate(col), uL[5].w * aPart.w);\n"
    "    oUv = aUv;\n"
    "}\n";
static const char * const SKIN_F =
    "float4 main(float2 vUv : TEXCOORD0, float4 vCol : COLOR0, uniform sampler2D tex) { return tex2D(tex, vUv) * vCol; }\n";
static const char * const SKIN_FCUT =
    "float4 main(float2 vUv : TEXCOORD0, float4 vCol : COLOR0, uniform sampler2D tex, uniform float uCut)\n"
    "{ float4 c = tex2D(tex, vUv) * vCol; if (c.a <= uCut) discard; return c; }\n";

// (cards.c: from the bottom up the board's far edge, its near one, the ink, the picture; the lamps' light where none of them is)
static const char * const CARD_V =
    "void main(float2 aPos, float4 aCol, float2 aUv, uniform float4 uP, float4 out oPos : POSITION, float4 out oCol : COLOR0, float2 out oUv : TEXCOORD0)\n"
    "{ oPos = float4(aPos.x * uP.x + uP.y, aPos.y * uP.z + uP.w, 0.0f, 1.0f); oCol = aCol; oUv = aUv; }\n";
static const char * const CARD_F =
    "float4 main(float2 uv : TEXCOORD0, float4 lit : COLOR0, uniform sampler2D tex, uniform float4 uA, uniform float4 uB, uniform float4 uInk, uniform float4 uFar, uniform float4 uNear, uniform float4 uLamp)\n"
    "{\n"
    "    float4 c = tex2D(tex, uv);\n"
    "    float ink = max(max(tex2D(tex, uv + uA.xy).a, tex2D(tex, uv - uA.xy).a), max(tex2D(tex, uv + float2(uA.x, -uA.y)).a, tex2D(tex, uv - float2(uA.x, -uA.y)).a));\n"
    "    float nr = tex2D(tex, uv + uA.zw * 0.5f).a, fr = tex2D(tex, uv + uA.zw).a;\n"
    "    float gl = tex2D(tex, uv + uB.xy).a + tex2D(tex, uv + float2(-uB.x, uB.y)).a;\n"
    "    float3 face = lerp(c.rgb * lit.rgb, lit.rgb, uB.z);\n"
    "    float3 col = lerp(lerp(lerp(uFar.rgb, uNear.rgb, nr), uInk.rgb, ink), face, c.a);\n"
    "    float a = max(max(fr, nr), max(ink, c.a));\n"
    "    return float4(col * a + uLamp.rgb * (gl * (1.0f - a)), a);\n"
    "}\n";

enum { SKIN_PROGS = 3 };                // the band's two and the card's
static struct {
    int state;                          // 0 not looked yet, 1 there, -1 not
    GLuint prog[SKIN_PROGS];            // all of it, and what's cut out by its picture; the card
    GLint card[7];                      // (its numbers: uP, uA, uB, uInk, uFar, uNear, uLamp)
    GLint m[2], l[2], cut;
    bool set[2];                        // (each has its own copy of the numbers: given when it's first used for this member)
    float rows[16], light[SKIN_LIGHT * 4], ref;
    unsigned corners, uv;
    size_t first;
    int now;                            // the one in use, -1 none
} skin;

static GLuint skin_shader(GLenum kind, const char * src)
{
    GLuint s = glCreateShader(kind);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char why[300] = "";
        glGetShaderInfoLog(s, sizeof(why), NULL, why);
        plat_log("skin: a program wouldn't be made: %.260s", why);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// The programs as they came out, kept on the card for this build (made with this build's own vitaGL: another's couldn't read them): making them is a second or two of the Vita's time
#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif
enum { SKIN_KEPT = 96 * 1024 };
static void skin_kept_path(char * p, size_t n)
{
    snprintf(p, n, "%stmp/skin.gxp", plat_data_dir());
}

static uint32_t skin_mark(void)
{
    uint32_t h = 2166136261u ^ (uint32_t)GHV_BUILD;
    const char * const all[5] = {SKIN_V, SKIN_F, SKIN_FCUT, CARD_V, CARD_F};
    for (int i = 0; i < 5; i++)
        for (const char * c = all[i]; *c; c++)
            h = (h ^ (uint8_t)*c) * 16777619u;
    return h;
}

static bool skin_kept_read(void)
{
    char p[600];
    skin_kept_path(p, sizeof(p));
    FILE * f = GHV_BUILD > 0 ? fopen(p, "rb") : NULL;
    uint8_t * b = f ? malloc(SKIN_KEPT) : NULL;
    const size_t n = b ? fread(b, 1, SKIN_KEPT, f) : 0;
    if (f)
        fclose(f);
    // (its mark, a sum of it all, how long each is, and they)
    uint32_t h[2 + SKIN_PROGS] = {0};
    if (n > sizeof(h))
        memcpy(h, b, sizeof(h));
    size_t at = sizeof(h);
    for (int k = 0; k < SKIN_PROGS; k++)
        at += h[2 + k] > 64 && h[2 + k] < SKIN_KEPT ? h[2 + k] : SKIN_KEPT;
    const bool ok = n > sizeof(h) && h[0] == skin_mark() && at == n && (uint32_t)crc32(0, b + sizeof(h), (uInt)(n - sizeof(h))) == h[1];
    at = sizeof(h);
    for (int k = 0; k < SKIN_PROGS && ok; k++) {
        skin.prog[k] = glCreateProgram();
        glProgramBinary(skin.prog[k], 0, b + at, (GLsizei)h[2 + k]);
        at += h[2 + k];
    }
    free(b);
    return ok;
}

static void skin_kept_write(void)
{
    if (GHV_BUILD <= 0)
        return;
    uint8_t * b = calloc(1, SKIN_KEPT * 2);
    uint32_t h[2 + SKIN_PROGS] = {skin_mark()};
    size_t n = sizeof(h);
    for (int k = 0; k < SKIN_PROGS && b; k++) {
        GLsizei l = 0;
        glGetProgramBinary(skin.prog[k], (GLsizei)(SKIN_KEPT - n), &l, NULL, b + n);
        if (l <= 0 || n + (size_t)l > SKIN_KEPT) {
            free(b);
            return;
        }
        h[2 + k] = (uint32_t)l, n += (size_t)l;
    }
    char p[600];
    snprintf(p, sizeof(p), "%stmp", plat_data_dir());
    mkdir(p, 0777);
    skin_kept_path(p, sizeof(p));
    FILE * f = b ? fopen(p, "wb") : NULL;
    if (f) {
        h[1] = (uint32_t)crc32(0, b + sizeof(h), (uInt)(n - sizeof(h)));
        memcpy(b, h, sizeof(h));
        fwrite(b, 1, n, f);
        fclose(f);
    }
    free(b);
}

bool gfx_skin_ready(void)
{
    if (skin.state)
        return skin.state > 0;
    skin.state = -1;
    const int64_t t0 = plat_now_us();
    const bool kept = skin_kept_read();
    if (!kept) {
        const GLuint v[2] = {skin_shader(GL_CG_VERTEX_SHADER_EXT, SKIN_V), skin_shader(GL_CG_VERTEX_SHADER_EXT, CARD_V)};
        const GLuint f[SKIN_PROGS] = {skin_shader(GL_CG_FRAGMENT_SHADER_EXT, SKIN_F), skin_shader(GL_CG_FRAGMENT_SHADER_EXT, SKIN_FCUT), skin_shader(GL_CG_FRAGMENT_SHADER_EXT, CARD_F)};
        if (!v[0] || !v[1] || !f[0] || !f[1] || !f[2])
            return false;
        for (int k = 0; k < SKIN_PROGS; k++) {
            const GLuint p = skin.prog[k] = glCreateProgram();
            glAttachShader(p, v[k == 2]), glAttachShader(p, f[k]);
            static const char * const at[2][5] = {{"aPos", "aNor", "aBone", "aPart", "aUv"}, {"aPos", "aCol", "aUv"}};
            for (int i = 0; i < 5 && at[k == 2][i]; i++)
                glBindAttribLocation(p, (GLuint)i, at[k == 2][i]);
            glLinkProgram(p);
        }
        skin_kept_write();
    }
    for (int k = 0; k < 2; k++) {
        const GLuint p = skin.prog[k];
        skin.m[k] = glGetUniformLocation(p, "uM"), skin.l[k] = glGetUniformLocation(p, "uL");
        const GLuint b0 = glGetUniformBlockIndex(p, "P"), b1 = glGetUniformBlockIndex(p, "Q");
        if (skin.m[k] == -1 || skin.l[k] == -1 || b0 == GL_INVALID_INDEX || b1 == GL_INVALID_INDEX) {
            plat_log("skin: program %d: numbers %d %d, blocks %08x %08x", k, (int)skin.m[k], (int)skin.l[k], (unsigned)b0, (unsigned)b1);
            return false;
        }
        glUniformBlockBinding(p, b0, 0), glUniformBlockBinding(p, b1, 1);
    }
    static const char * const cu[7] = {"uP", "uA", "uB", "uInk", "uFar", "uNear", "uLamp"};
    for (int i = 0; i < 7; i++)
        skin.card[i] = glGetUniformLocation(skin.prog[2], cu[i]);
    skin.cut = glGetUniformLocation(skin.prog[1], "uCut");
    skin.now = -1;
    skin.state = 1;
    plat_log("skin: the GPU's programs for the band %s in %d ms", kept ? "read" : "made", (int)((plat_now_us() - t0) / 1000));
    return true;
}

bool gfx_figure(Tex * pic, const GfxCard * c, const float (*p)[2], const float (*uv)[2], const uint32_t * col, int n)
{
    if (!pic || !gfx_skin_ready())
        return false;
    gfx_flush();
    glUseProgram(skin.prog[2]);
    glUniform4f(skin.card[0], prj_x[0], prj_x[1], prj_y[0], prj_y[1]);
    glUniform4f(skin.card[1], c->pen[0], c->pen[1], c->board[0], c->board[1]);
    glUniform4f(skin.card[2], c->glow[0], c->glow[1], c->back, 0);
    const float * const k[4] = {c->ink, c->far_, c->near_, c->lamp};
    for (int i = 0; i < 4; i++)
        glUniform4f(skin.card[3 + i], k[i][0], k[i][1], k[i][2], 1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (GLuint i = 0; i < 5; i++)
        if (i < 3)
            glEnableVertexAttribArray(i);
        else
            glDisableVertexAttribArray(i);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, p);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, col);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8, uv);
    glBindTexture(GL_TEXTURE_2D, pic->id);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, n);
    draw_calls++;
    glUseProgram(0);
    skin.now = -1, current_tex = NULL;
    gfx_blend(BLEND_ADD), gfx_blend(BLEND_ALPHA);       // (the picture's own mixing back)
    return true;
}

bool gfx_target_look(Tex * t, uint8_t * rgba)
{
    if (!t || !t->fbo || tgt_on)
        return false;
    gfx_flush();
    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

static void skin_at(size_t first)
{
    skin.first = first;
    glBindBuffer(GL_ARRAY_BUFFER, skin.corners);
    const char * o = (const char *)(first * sizeof(SkinCorner));
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SkinCorner), o);
    glVertexAttribPointer(1, 4, GL_SHORT, GL_TRUE, sizeof(SkinCorner), o + offsetof(SkinCorner, n));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(SkinCorner), o + offsetof(SkinCorner, j));
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(SkinCorner), o + offsetof(SkinCorner, w));
    glBindBuffer(GL_ARRAY_BUFFER, skin.uv);
    glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, 8, (const void *)(first * 8));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void gfx_skin_on(const float mv[16], const float light[SKIN_LIGHT * 4], unsigned corners, unsigned uv, unsigned pose, unsigned paint)
{
    gfx_flush();
    for (int c = 0; c < 4; c++) {       // (the model's matrix, then gfx_2d's: rows)
        const float x = mv[c * 4], y = mv[c * 4 + 1], z = mv[c * 4 + 2], w = mv[c * 4 + 3];
        skin.rows[c] = prj_x[0] * x + prj_x[1] * w, skin.rows[4 + c] = prj_y[0] * y + prj_y[1] * w, skin.rows[8 + c] = -z, skin.rows[12 + c] = w;
    }
    memcpy(skin.light, light, sizeof(skin.light));
    skin.set[0] = skin.set[1] = false, skin.ref = -2;
    skin.corners = corners, skin.uv = uv;
    for (GLuint i = 0; i < 5; i++)
        glEnableVertexAttribArray(i);
    skin_at(0);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, pose);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, paint);
    skin.now = -1;
}

void gfx_skin_draw(Tex * t, size_t first, unsigned idx_b, const uint16_t * idx, int n, float cut)
{
    const int k = cut >= 0;
    if (skin.now != k)
        glUseProgram(skin.prog[k]), skin.now = k;
    if (!skin.set[k]) {
        glUniform4fv(skin.m[k], 4, skin.rows);
        glUniform4fv(skin.l[k], SKIN_LIGHT, skin.light);
        skin.set[k] = true;
    }
    if (k && skin.ref != cut)
        glUniform1f(skin.cut, skin.ref = cut);
    if (first != skin.first)
        skin_at(first);
    glBindTexture(GL_TEXTURE_2D, (t ? t : white)->id);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, idx_b);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx_b ? NULL : idx);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    draw_calls++;
}

void gfx_skin_off(void)
{
    glUseProgram(0);
    skin.now = -1;
    current_tex = NULL;
}
#endif

void gfx_2d_xform(float s, float ox, float oy)
{
    gfx_flush();
    xf_s = s > 0.05f ? s : 1;
    xf_ox = ox;
    xf_oy = oy;
}

// only this part of the picture drawn to (x, y, w, h in its 960 x 544); gfx_clip_off ends it
void gfx_clip(float x, float y, float w, float h)
{
    gfx_flush();
    if (en_dx != 0 || en_s != 1) {
        // (a menu coming in: its clipped lists with it)
        x = SCREEN_W * 0.5f + en_s * (x - SCREEN_W * 0.5f) + en_dx, y = SCREEN_H * 0.5f + en_s * (y - SCREEN_H * 0.5f);
        w *= en_s, h *= en_s;
    }
    int vx = 0, vy = 0, vw = SCREEN_W, vh = SCREEN_H, fw, fh;
    pic_view(&vx, &vy, &vw, &vh, &fw, &fh);
    glEnable(GL_SCISSOR_TEST);
    int sx = vx + (int)(x * vw / SCREEN_W), sy = vy + (int)((SCREEN_H - y - h) * vh / SCREEN_H);
    int sw = (int)(w * vw / SCREEN_W + 1), sh = (int)(h * vh / SCREEN_H + 1);
#ifndef __vita__
    int ps[4];
    if (plat_pass_scissor(ps)) {
        // within the view's own stretch as well
        int x1 = sx + sw < ps[0] + ps[2] ? sx + sw : ps[0] + ps[2], y1 = sy + sh < ps[1] + ps[3] ? sy + sh : ps[1] + ps[3];
        sx = sx > ps[0] ? sx : ps[0];
        sy = sy > ps[1] ? sy : ps[1];
        sw = x1 > sx ? x1 - sx : 0;
        sh = y1 > sy ? y1 - sy : 0;
    }
#endif
    glScissor(sx, sy, sw, sh);
}

// what's drawn next, scaled by s about (x, y) (gfx_2d puts it back)
void gfx_2d_scale(float x, float y, float s)
{
    gfx_flush();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(x, y, 0);
    glScalef(s, s, 1);
    glTranslatef(-x, -y, 0);
}

void gfx_2d_matrix(const float m[16])
{
    gfx_flush();
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(m);
}

void gfx_color_write(bool on)
{
    BEFORE_STATE();
    gfx_flush();
    glColorMask(on, on, on, on);
}

void gfx_clip_off(void)
{
    gfx_flush();
#ifndef __vita__
    int ps[4];
    if (plat_pass_scissor(ps)) {
        glScissor(ps[0], ps[1], ps[2], ps[3]);
        return;
    }
#endif
    glDisable(GL_SCISSOR_TEST);
}

void gfx_3d(const float * proj, const float * view)
{
    gfx_flush();
    glMatrixMode(GL_PROJECTION);
    float p[16];
    memcpy(p, proj, sizeof(p));
    if (gfx_over_y() > 0)               // (the viewport's the taller one: the same size on the screen for it)
        for (int c = 0; c < 4; c++)
            p[c * 4 + 1] *= SCREEN_H / (SCREEN_H + 2 * gfx_over_y());
    if (gfx_over_x() > 0)
        for (int c = 0; c < 4; c++)
            p[c * 4] *= SCREEN_W / (SCREEN_W + 2 * gfx_over_x());
    glLoadMatrixf(p);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(view);
}

#ifdef GHV_CORE
// what the card's told (-2: laid over and added on at once, gc_quads)
static void blend_tell(int mode)
{
    static int told = -1;
    if (mode == told || mode == -1)
        return;
    told = mode;
    if (mode == -2)
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    else if (mode == BLEND_ADD)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    else if (mode == BLEND_DOUBLE)
        glBlendFunc(GL_DST_COLOR, GL_ONE);
    else if (mode == BLEND_SHADE)
        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
    else if (mode == BLEND_SCREEN)
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
    else
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static int batch_most(void)
{
    static int one = -1;
    if (one < 0)
        one = getenv("GHV_ONEQUADS") != NULL;           // tests: a picture and a way of mixing a draw, as before
    return one || current_blend > BLEND_ADD ? 1 : gc_quads_most();
}

// how the next piece is drawn, the batch sent off if it can't be in it
static uint32_t quad_how(void)
{
    Tex * const t = current_tex ? current_tex : white;
    int k = 0;
    while (k < q_ntex && q_tex[k] != t)
        k++;
    if (k == q_ntex && k && k >= batch_most())
        gfx_flush(), k = 0;
    if (k == q_ntex)
        q_tex[q_ntex++] = t;
    q_modes |= current_blend == BLEND_ADD ? 2 : current_blend == BLEND_ALPHA ? 1 : 4;
    return (uint32_t)k | (current_blend == BLEND_ADD ? 128 : 0);
}
#endif

void gfx_blend(int mode)
{
    if (mode == current_blend)
        return;
#ifndef __vita__
    if (fl_on > 0 && quad_count)
        fl_blend++;
#endif
#ifdef GHV_CORE
    // (from one of the two to the other, with pieces waiting: they say it themselves)
    if (quad_count && mode <= BLEND_ADD && current_blend <= BLEND_ADD && current_blend >= 0 && batch_most() > 1) {
        current_blend = mode;
        return;
    }
    gfx_flush();
    blend_tell(current_blend = mode);
    return;
#endif
    gfx_flush();
    current_blend = mode;
    if (mode == BLEND_ADD)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    else if (mode == BLEND_DOUBLE)
        glBlendFunc(GL_DST_COLOR, GL_ONE);
    else if (mode == BLEND_SHADE)
        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
    else if (mode == BLEND_SCREEN)
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);        // (added, as much as there's room for: never past white)
    else
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void gfx_tex(Tex * t)
{
    if (!t)
        t = white;
    if (t == current_tex)
        return;
#ifndef __vita__
    if (fl_on > 0 && quad_count)
        fl_tex(current_tex ? current_tex->id : 0, t->id);
#endif
#ifndef GHV_CORE                        // (there, quad_how sees to it)
    gfx_flush();
#endif
    current_tex = t;
}

// a mesh in screen space with depth (src/band3d.c): xyz per vertex (z -1 near .. 1 far, as gfx_2d's ortho), uv with
// its own stride, colours; cut out where the texture's alpha is under half
void gfx_mesh_begin(bool clear_depth)
{
    gfx_flush();
    if (clear_depth) {
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.45f);
}

#ifndef __vita__
// tests: GHV_MESHSKIP="lo-hi" leaves out the meshes drawn as the frame's lo..hi-th draw calls (which mesh is the one
// on the screen); GHV_MESHLOG=N names the Nth (band3d: which model's part)
static bool mesh_skipped(int n)
{
    static int lo = -2, hi = -1, log = 0;
    if (lo == -2) {
        const char * e = getenv("GHV_MESHSKIP");
        lo = -1;
        if (e && sscanf(e, "%d-%d", &lo, &hi) != 2)
            lo = -1;
        log = getenv("GHV_MESHLOG") ? atoi(getenv("GHV_MESHLOG")) : 0;
    }
    if (log > 0 && draw_calls == log)
        fprintf(stderr, "mesh %d tris %d\n", draw_calls, n / 3);
    if (lo >= 0 && draw_calls >= lo && draw_calls <= hi) {
        draw_calls++;
        return true;
    }
    return false;
}
#endif

void gfx_mesh(Tex * t, const float * xyz, const float * uv, int uv_stride, const uint32_t * col, const uint16_t * idx,
              int n)
{
    BEFORE_STATE();
#ifndef __vita__
    static int skip = -1;
    if (skip < 0)
        skip = getenv("GHV_NO_MESH") != NULL;   // tests: the CPU's share of the 3D band, without the drawing
    if (skip)
        return;
    if (mesh_skipped(n))
        return;
#endif
    glBindTexture(GL_TEXTURE_2D, (t ? t : white)->id);
    glVertexPointer(3, GL_FLOAT, 12, xyz);
    glTexCoordPointer(2, GL_FLOAT, uv_stride, uv);
    glColorPointer(4, GL_UNSIGNED_BYTE, 4, col);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx);
#ifndef __vita__
    copy_count(idx, n, 12 + uv_stride + 4, true);
#endif
    draw_calls++;
#ifndef __vita__
    fl_mesh++;
#endif
    current_tex = NULL;
}

// what a mesh drawn next does to the depth buffer, and how much of its alpha it needs to show
void gfx_mesh_state(bool depth_write, float alpha_ref)
{
    BEFORE_STATE();
    glDepthMask(depth_write ? GL_TRUE : GL_FALSE);
    glAlphaFunc(GL_GREATER, alpha_ref);
}

// Nothing seen through them: no cut by the picture's alpha and no blending (a tile renderer's GPU, the Vita's, then draws
// only what's in front; a cut keeps it from knowing). Off again before anything else is drawn
void gfx_mesh_opaque(bool on)
{
    BEFORE_STATE();
    if (on) {
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_BLEND);
    } else {
        glEnable(GL_ALPHA_TEST);
        glEnable(GL_BLEND);
    }
}

// whether the meshes drawn next are tested against the depth buffer
void gfx_mesh_depth(bool test)
{
    BEFORE_STATE();
    if (test)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
}

// which faces the meshes drawn next leave out: 0 none (both sides drawn), 1 the clockwise ones, 2 the anticlockwise
void gfx_mesh_cull(int which)
{
    BEFORE_STATE();
    if (!which) {
        glDisable(GL_CULL_FACE);
        return;
    }
    glEnable(GL_CULL_FACE);
    glFrontFace(which == 1 ? GL_CCW : GL_CW);
    glCullFace(GL_BACK);
}

// the same with a modelview matrix (column-major) taking xyz onto the screen
// a mesh whose arrays are in buffers where it has them (an id, 0: the pointer instead)
void gfx_mesh_vbo(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv,
                  int uv_stride, unsigned col_b, const uint32_t * col, unsigned idx_b, const uint16_t * idx, int n)
{
    gfx_mesh_vbo_at(mv, t, xyz_b, xyz, uv_b, uv, 0, uv_stride, col_b, col, 0, idx_b, idx, n);
}

// the same, the places and colours starting at the first-th vertex of their buffers, the texture's places at the uv_first-th of theirs (the pointers are there already)
// the next one's numbers from this one of them on (gfx_mesh_vbo_run)
static size_t mesh_from;

void gfx_mesh_vbo_at(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, size_t uv_first,
                     int uv_stride, unsigned col_b, const uint32_t * col, size_t first, unsigned idx_b,
                     const uint16_t * idx, int n)
{
    BEFORE_STATE();
    if (!(xyz_b | uv_b | col_b | idx_b) || !vbo_ready()) {
        gfx_mesh_xf(mv, t, xyz, uv, uv_stride, col, idx + mesh_from, n);
        return;
    }
#ifndef __vita__
    static int skip = -1;
    if (skip < 0)
        skip = getenv("GHV_NO_MESH") != NULL;
    if (skip)
        return;
    if (mesh_skipped(n))
        return;
#endif
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    glBindTexture(GL_TEXTURE_2D, (t ? t : white)->id);
    vbo_bind(GL_ARRAY_BUFFER, xyz_b);
    glVertexPointer(3, GL_FLOAT, 12, xyz_b ? (const void *)(first * 12) : (const void *)xyz);
    vbo_bind(GL_ARRAY_BUFFER, uv_b);
    glTexCoordPointer(2, GL_FLOAT, uv_stride, uv_b ? (const void *)(uv_first * (size_t)uv_stride) : (const void *)uv);
    vbo_bind(GL_ARRAY_BUFFER, col_b);
    glColorPointer(4, GL_UNSIGNED_BYTE, 4, col_b ? (const void *)(first * 4) : (const void *)col);
    vbo_bind(GL_ARRAY_BUFFER, 0);
    vbo_bind(GL_ELEMENT_ARRAY_BUFFER, idx_b);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx_b ? (const void *)(mesh_from * 2) : (const void *)(idx + mesh_from));
    vbo_bind(GL_ELEMENT_ARRAY_BUFFER, 0);
#ifndef __vita__
    copy_count(idx, n, (xyz_b ? 0 : 12) + (uv_b ? 0 : uv_stride) + (col_b ? 0 : 4), !idx_b);
#endif
    draw_calls++;
#ifndef __vita__
    fl_mesh++;
#endif
    current_tex = NULL;
    glLoadIdentity();
}

// some of a mesh: n of its numbers from the `at`th
void gfx_mesh_vbo_run(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, int uv_stride, unsigned col_b, const uint32_t * col, unsigned idx_b, const uint16_t * idx,
                      size_t at, int n)
{
    mesh_from = at;
    gfx_mesh_vbo_at(mv, t, xyz_b, xyz, uv_b, uv, 0, uv_stride, col_b, col, 0, idx_b, idx, n);
    mesh_from = 0;
}

#ifdef GHV_CORE
int gfx_many(void)
{
    return gc_many_most();
}

// a stretch of a mesh with up to gfx_many() pictures in it, in one draw (gc_many): all of it in buffers, the at-th number of its list on. False: not here
bool gfx_mesh_many(const float mv[16], Tex * const * tex, int from, int ntex, unsigned xyz_b, unsigned uv_b, unsigned col_b, unsigned which_b, unsigned idx_b, size_t at, int n)
{
    BEFORE_STATE();
    GLuint ids[32];
    if (ntex > 32 || !xyz_b || !uv_b || !col_b || !idx_b || !vbo_ready())
        return false;
    for (int i = 0; i < ntex; i++)
        ids[i] = (tex[i] ? tex[i] : white)->id;
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    vbo_bind(GL_ARRAY_BUFFER, xyz_b);
    glVertexPointer(3, GL_FLOAT, 12, NULL);
    vbo_bind(GL_ARRAY_BUFFER, uv_b);
    glTexCoordPointer(2, GL_FLOAT, 8, NULL);
    vbo_bind(GL_ARRAY_BUFFER, col_b);
    glColorPointer(4, GL_UNSIGNED_BYTE, 4, NULL);
    vbo_bind(GL_ARRAY_BUFFER, 0);
    vbo_bind(GL_ELEMENT_ARRAY_BUFFER, idx_b);
    const bool ok = gc_many(which_b, ids, from, ntex, n, at * 2);
    vbo_bind(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (ok)
        draw_calls++, fl_mesh++, current_tex = NULL;
    glLoadIdentity();
    return ok;
}

bool gfx_soup_ok(void)
{
    return gc_soup_ok();
}

bool gfx_mesh_soup(const float mv[16], const GfxSoup * c, int nv, const uint16_t * idx, int n, Tex * const * tex, int ntex)
{
    BEFORE_STATE();
    typedef char same[sizeof(GfxSoup) == sizeof(SoupCorner) ? 1 : -1];
    (void)sizeof(same);
    GLuint ids[32];
    if (ntex > 32 || ntex > gc_many_most())
        return false;
    for (int i = 0; i < ntex; i++)
        ids[i] = (tex[i] ? tex[i] : white)->id;
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    const bool ok = gc_soup((const SoupCorner *)c, nv, idx, n, ids, ntex);
    if (ok)
        draw_calls++, fl_mesh++, current_tex = NULL;
    glLoadIdentity();
    return ok;
}
#endif

void gfx_mesh_xf(const float mv[16], Tex * t, const float * xyz, const float * uv, int uv_stride, const uint32_t * col,
                 const uint16_t * idx, int n)
{
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    gfx_mesh(t, xyz, uv, uv_stride, col, idx, n);
    glLoadIdentity();
}

// (a mixed edge has what was there before it in it: with the nearest drawn first that was the floor, a bright line round every head in a crowd. On an
// anti-aliased screen an edge covers as many of a pixel's samples as it's opaque)
// (small ones only: a big one's edge is a wide soft band there, and the graphics card fills it with a stipple)
void gfx_mesh_cutout(bool on, bool small)
{
    BEFORE_STATE();
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    static GLint samples = -1;
    if (samples < 0)
        glGetIntegerv(0x80A9, &samples);        // (GL_SAMPLES)
    (void)small;
    if (samples > 1 && (small || !on)) {
        if (on)
            glEnable(0x809E), glAlphaFunc(GL_GREATER, 0.12f);       // (GL_SAMPLE_ALPHA_TO_COVERAGE)
        else
            glDisable(0x809E);
    }
#endif
    if (on)
        glDisable(GL_BLEND);
    else
        glEnable(GL_BLEND);
}

bool gfx_mesh_outline(bool on)
{
    BEFORE_STATE();
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, on ? 0x8570 : GL_MODULATE);     // (GL_COMBINE)
    if (on) {
        glTexEnvi(GL_TEXTURE_ENV, 0x8571, GL_REPLACE);          // (GL_COMBINE_RGB: the colour, GL_SRC0_RGB: the corners')
        glTexEnvi(GL_TEXTURE_ENV, 0x8580, 0x8577);
        glTexEnvi(GL_TEXTURE_ENV, 0x8590, GL_SRC_COLOR);
    }
    return true;
#else
    (void)on;
    return false;
#endif
}

void gfx_mesh_bias(bool on)
{
    BEFORE_STATE();
    if (on) {
        glPolygonOffset(-1, -2);
        glEnable(GL_POLYGON_OFFSET_FILL);
    } else
        glDisable(GL_POLYGON_OFFSET_FILL);
}

// one draw in one colour: its places and its texture's (uv, stride bytes apart), no colour of its own a corner
static void mesh_plain(const float mv[16], Tex * t, uint32_t c, unsigned xyz_b, const void * xyz, unsigned uv_b, const void * uv, int uv_stride, unsigned idx_b,
                       const uint16_t * idx, int n)
{
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(mv);
    glBindTexture(GL_TEXTURE_2D, (t ? t : white)->id);
    glDisableClientState(GL_COLOR_ARRAY);
    glColor4f((c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f, (c >> 24) / 255.0f);
    const bool bufs = vbo_ready();
    if (bufs)
        vbo_bind(GL_ARRAY_BUFFER, xyz_b);
    glVertexPointer(3, GL_FLOAT, 12, xyz);
    if (bufs)
        vbo_bind(GL_ARRAY_BUFFER, uv_b);
    glTexCoordPointer(2, GL_FLOAT, uv_stride, uv);
    if (bufs) {
        vbo_bind(GL_ARRAY_BUFFER, 0);
        vbo_bind(GL_ELEMENT_ARRAY_BUFFER, idx_b);
    }
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx_b ? NULL : idx);
    if (bufs)
        vbo_bind(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableClientState(GL_COLOR_ARRAY);
    draw_calls++;
#ifndef __vita__
    fl_mesh++;
#endif
    current_tex = NULL;
    glLoadIdentity();
}

void gfx_mesh_shape(const float mv[16], Tex * ramp, float lo, float hi, unsigned xyz_b, const float * xyz, size_t first, unsigned idx_b, const uint16_t * idx, int n)
{
    BEFORE_STATE();
    // (the places are the texture's too, from their second number on: across the ramp by the height, up and down its middle)
    const float k = 1 / fmaxf(hi - lo, 0.01f), m[16] = {k, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, -lo * k, 0.5f, 0, 1};
    glMatrixMode(GL_TEXTURE);
    glLoadMatrixf(m);
    const char * at = xyz_b ? (const char *)(first * 12) : (const char *)xyz;
    mesh_plain(mv, ramp, WHITE, xyz_b, at, xyz_b, at + 4, 12, idx_b, idx, n);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
}

void gfx_mesh_flat(const float mv[16], Tex * t, uint32_t col, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, unsigned idx_b, const uint16_t * idx, int n)
{
    BEFORE_STATE();
    mesh_plain(mv, t, col, xyz_b, xyz_b ? NULL : (const void *)xyz, uv_b, uv_b ? NULL : (const void *)uv, 8, idx_b, idx, n);
}

void gfx_mesh_end(void)
{
    BEFORE_STATE();
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    current_tex = NULL;
}

void gfx_quad(const float p[4][3], const float uv[4][2], const uint32_t c[4])
{
    if (quad_count == MAX_QUADS)
        gfx_flush();
#ifdef __vita__
    // (its quads are cut from their second corner to their fourth: a corner on, that's from our first to our third, as before)
    const int at = quad_count * 4;
    for (int i = 0; i < 4; i++) {
        const int k = at + ((i + 3) & 3);
        q_xyz[k][0] = p[i][0], q_xyz[k][1] = p[i][1], q_xyz[k][2] = p[i][2];
        q_uv[k][0] = uv[i][0], q_uv[k][1] = uv[i][1];
        q_col[k] = quad_a == 256 ? c[i] : (c[i] & 0x00ffffffu) | ((((c[i] >> 24) * (unsigned)quad_a) >> 8) << 24);
    }
#else
#ifdef GHV_CORE
    const uint32_t how = quad_how();
#endif
    Vtx * v = &verts[quad_count * 4];
    for (int i = 0; i < 4; i++) {
#ifdef GHV_CORE
        v[i].how = how;
#endif
        v[i].x = p[i][0];
        v[i].y = p[i][1];
        v[i].z = p[i][2];
        v[i].u = uv[i][0];
        v[i].v = uv[i][1];
        v[i].c = quad_a == 256 ? c[i] : (c[i] & 0x00ffffffu) | ((((c[i] >> 24) * (unsigned)quad_a) >> 8) << 24);
    }
#endif
    quad_count++;
}

// what covers the picture from side to side and reaches its top or bottom goes on over the strips there (a picture of
// it whole - the bloom, a close-up's soft copy - has them in it already, and is stretched to match)
static void over_rect(bool pic, float * x, float * y, float * w, float * h)
{
    const float ov = gfx_over_y(), oh = gfx_over_x();
    if ((ov <= 0 && oh <= 0) || *w < SCREEN_W || *x > SCREEN_W * 0.05f || *h < 20)   // (a thin bar's a bar, where it was put)
        return;
    if (pic) {
        if (*h >= SCREEN_H) {
            float m = ov * *h / SCREEN_H, n = oh * *w / SCREEN_W;
            *y -= m, *h += 2 * m;
            *x -= n, *w += 2 * n;
        }
        return;
    }
    if (oh > 0) {
        *x -= oh, *w += 2 * oh;
        return;
    }
    if (*y + *h >= SCREEN_H)
        *h += ov;
    if (*y <= 0)
        *y -= ov, *h += ov;
}

void gfx_sprite_uv(const Sprite * s, float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                   uint32_t color)
{
    over_rect(s != NULL, &x, &y, &w, &h);
    gfx_tex(s ? s->tex : NULL);
    float su0 = s ? s->u0 + (s->u1 - s->u0) * u0 : u0, su1 = s ? s->u0 + (s->u1 - s->u0) * u1 : u1;
    float sv0 = s ? s->v0 + (s->v1 - s->v0) * v0 : v0, sv1 = s ? s->v0 + (s->v1 - s->v0) * v1 : v1;
    const float p[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}};
    const float uv[4][2] = {{su0, sv0}, {su1, sv0}, {su1, sv1}, {su0, sv1}};
    const uint32_t c[4] = {color, color, color, color};
    gfx_quad(p, uv, c);
}

void gfx_sprite(const Sprite * s, float x, float y, float w, float h, uint32_t color)
{
    gfx_sprite_uv(s, x, y, w, h, 0, 0, 1, 1, color);
}

// a picture whose sides thin away to nothing: the mist is a strip that repeats, and its ends are straight cuts
void gfx_sprite_soft(const Sprite * s, float x, float y, float w, float h, uint32_t color)
{
    enum { PARTS = 6 };
    if (!s)
        return;
    over_rect(true, &x, &y, &w, &h);
    gfx_tex(s->tex);
    uint32_t c[PARTS + 1];
    for (int i = 0; i <= PARTS; i++) {
        const float d = 1 - fabsf(i * 2.0f / PARTS - 1);        // 0 at either end, 1 in the middle
        c[i] = (color & 0xffffff) | (uint32_t)((color >> 24) * d * d * (3 - 2 * d) + 0.5f) << 24;
    }
    for (int i = 0; i < PARTS; i++) {
        const float a = (float)i / PARTS, b = (float)(i + 1) / PARTS, us = s->u1 - s->u0;
        const float p[4][3] = {{x + w * a, y, 0}, {x + w * b, y, 0}, {x + w * b, y + h, 0}, {x + w * a, y + h, 0}};
        const float uv[4][2] = {{s->u0 + us * a, s->v0}, {s->u0 + us * b, s->v0}, {s->u0 + us * b, s->v1}, {s->u0 + us * a, s->v1}};
        gfx_quad(p, uv, (const uint32_t[4]){c[i], c[i + 1], c[i + 1], c[i]});
    }
}

void gfx_rect(float x, float y, float w, float h, uint32_t color)
{
    gfx_sprite_uv(NULL, x, y, w, h, 0, 0, 1, 1, color);
}

void gfx_rect_grad(float x, float y, float w, float h, uint32_t top, uint32_t bottom)
{
    over_rect(false, &x, &y, &w, &h);
    gfx_tex(NULL);
    const float p[4][3] = {{x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}};
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t c[4] = {top, top, bottom, bottom};
    gfx_quad(p, uv, c);
}

// a rounded box filled top to bottom from one colour to the other (corner radius r): the menus' and the HUD's cards
static uint32_t lerp_col(uint32_t a, uint32_t b, float t)
{
    uint32_t o = 0;
    for (int k = 0; k < 32; k += 8) {
        float x = (float)((a >> k) & 255) + ((float)((b >> k) & 255) - (float)((a >> k) & 255)) * t;
        o |= (uint32_t)(x < 0 ? 0 : x > 255 ? 255 : x + 0.5f) << k;
    }
    return o;
}

void gfx_round_rect(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom)
{
    if (r * 2 > w)
        r = w / 2;
    if (r * 2 > h)
        r = h / 2;
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    // the middle band, full width, and the two bands at the top and bottom between the corners
    gfx_rect_grad(x, y + r, w, h - 2 * r, lerp_col(top, bottom, r / h), lerp_col(top, bottom, 1 - r / h));
    gfx_rect_grad(x + r, y, w - 2 * r, r, top, lerp_col(top, bottom, r / h));
    gfx_rect_grad(x + r, y + h - r, w - 2 * r, r, lerp_col(top, bottom, 1 - r / h), bottom);
    // the corners: quarter fans, six steps each, two to a quad (the angles are always the same twenty-four: worked out once. They
    // were four hundred sines and cosines a frame in a song's HUD)
    static float ac[24], as[24];
    if (as[6] == 0)
        for (int k = 0; k < 24; k++)
            ac[k] = cosf(k * 0.26179939f), as[k] = sinf(k * 0.26179939f);
    for (int c = 0; c < 4; c++) {
        float cx = c == 0 || c == 3 ? x + r : x + w - r, cy = c < 2 ? y + r : y + h - r;
        const int a0 = c == 0 ? 12 : c == 1 ? 18 : c == 2 ? 0 : 6;
        uint32_t col = lerp_col(top, bottom, (cy - y) / h);
        const uint32_t cc[4] = {col, col, col, col};
        for (int k = 0; k < 6; k += 2) {
            const int i = a0 + k, j = i + 1, l = (i + 2) % 24;
            const float p[4][3] = {{cx, cy, 0}, {cx + ac[i] * r, cy + as[i] * r, 0}, {cx + ac[j] * r, cy + as[j] * r, 0}, {cx + ac[l] * r, cy + as[l] * r, 0}};
            gfx_quad(p, uv, cc);
        }
    }
}

// a rounded card: its soft shadow, a hairline edge (edge's colour), the fill from top to bottom
void gfx_card(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom, uint32_t edge)
{
    for (int k = 3; k >= 1; k--)
        gfx_round_rect(x - k * 2 + 2, y - k * 2 + 5, w + k * 4 - 4, h + k * 4 - 4, r + k * 2, RGBA(0, 0, 0, 22), RGBA(0, 0, 0, 30));
    if (edge >> 24)
        gfx_round_rect(x - 1, y - 1, w + 2, h + 2, r + 1, edge, lerp_col(edge, RGBA(0, 0, 0, edge >> 24), 0.5f));
    gfx_round_rect(x, y, w, h, r, top, bottom);
    // a sheen along its top
    gfx_round_rect(x + 1, y + 1, w - 2, h * 0.45f > 2 * r ? h * 0.45f : 2 * r, r, RGBA(255, 255, 255, 18), RGBA(255, 255, 255, 0));
}

void gfx_nine(const Sprite * s, float x, float y, float w, float h, float c, float scale, uint32_t color)
{
    float cu = c / s->w, cv = c / s->h;
    float cw = c * scale, ch = c * scale;
    if (cw * 2 > w)
        cw = w / 2;
    if (ch * 2 > h)
        ch = h / 2;
    float xs[4] = {x, x + cw, x + w - cw, x + w};
    float ys[4] = {y, y + ch, y + h - ch, y + h};
    float us[4] = {0, cu, 1 - cu, 1};
    float vs[4] = {0, cv, 1 - cv, 1};
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            gfx_sprite_uv(s, xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j], us[i], vs[j], us[i + 1], vs[j + 1],
                          color);
}

void mat_identity(float * m)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1;
}

void mat_perspective(float * m, float fovy_deg, float aspect, float znear, float zfar)
{
    float f = 1.0f / tanf(fovy_deg * (float)M_PI / 360.0f);
    memset(m, 0, 16 * sizeof(float));
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (zfar + znear) / (znear - zfar);
    m[11] = -1;
    m[14] = 2 * zfar * znear / (znear - zfar);
}

static void normalize(float * v)
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

void mat_lookat(float * m, const float eye[3], const float at[3], const float up[3])
{
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    normalize(f);
    float s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    normalize(s);
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    mat_identity(m);
    m[0] = s[0];
    m[4] = s[1];
    m[8] = s[2];
    m[1] = u[0];
    m[5] = u[1];
    m[9] = u[2];
    m[2] = -f[0];
    m[6] = -f[1];
    m[10] = -f[2];
    m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
}
