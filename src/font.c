#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "font.h"
#include "lang.h"
#include "plat.h"

typedef struct {
    uint32_t cp;
    uint16_t x, y, w, h;
    int16_t ox, oy;
    uint16_t adv4;      // advance x4
    uint16_t mark;      // (an accented letter put together here: the accent's Glyph in marks, + 1)
} Glyph;

enum { MARKED = 12 };

struct Font {
    Tex * tex;
    int size, line, ascent;
    float squeeze;              // drawn this much narrower (World Tour's wide menu face; 1 for the game's own)
    int count;
    Glyph * glyphs;
    Font * fb;                  // where a letter this face hasn't comes from (World Tour's: the game's own), or NULL
    Glyph marked[MARKED], marks[MARKED];        // (font_marks)
    int nmarked;
    const Glyph * latin[256];   // the first 256 code points looked up once (fallbacks included): text is drawn every
                                // frame, and a search per letter, twice a string, was most of the main thread's time
};

static void font_index(Font * f);
static void font_marks(Font * f);

Font * font_load(const char * png, const char * fnt)
{
    FILE * f = fopen(fnt, "rb");
    if (!f) {
        plat_log("font: can't open %s", fnt);
        return NULL;
    }
    char magic[4];
    uint16_t h[4];
    uint32_t count;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "VFN1", 4) != 0 || fread(h, 2, 4, f) != 4 ||
        fread(&count, 4, 1, f) != 1) {
        fclose(f);
        return NULL;
    }
    Font * font = calloc(1, sizeof(Font));
    if (!font) {
        fclose(f);
        return NULL;
    }
    font->size = h[0];
    font->line = h[1];
    font->ascent = h[2];
    font->squeeze = h[3] ? h[3] / 1000.0f : 1;
    font->count = count;
    font->glyphs = calloc(count, sizeof(Glyph));
    if (!font->glyphs || fread(font->glyphs, sizeof(Glyph), count, f) != count)
        font->count = 0;
    fclose(f);
    for (int i = 0; i < font->count; i++)
        font->glyphs[i].mark = 0;
    font_marks(font);
    font->tex = tex_load(png, TEX_MIPMAP);
    font_index(font);
    return font;
}

static uint32_t next_cp(const char ** s)
{
    const unsigned char * p = (const unsigned char *)*s;
    uint32_t c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) {
        c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
        p += 3;
    } else if (c >= 0xE0 && p[0] && p[1]) {
        c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
        p += 2;
    } else if (c >= 0xC0 && p[0]) {
        c = ((c & 31) << 6) | (p[0] & 63);
        p += 1;
    }
    *s = (const char *)p;
    return c;
}

static const Glyph * find(const Font * f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].cp == cp)
            return &f->glyphs[mid];
        if (f->glyphs[mid].cp < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

// The accented letters a face hasn't, out of ones it has: World Tour's have no ã and no õ, half of Portuguese, and they came out of another face in the middle of a word. The letter as it is, and
// over it what stands over the n in ñ
static void font_marks(Font * f)
{
    static const struct { uint16_t cp, letter, from, bare; } want[MARKED] = {
        {0xE3, 'a', 0xF1, 'n'}, {0xF5, 'o', 0xF1, 'n'}, {0xC3, 'A', 0xD1, 'N'}, {0xD5, 'O', 0xD1, 'N'}, {0xD3, 'O', 0xC9, 'E'}, {0xF3, 'o', 0xE9, 'e'},
        {0xCB, 'E', 0xCF, 'I'}, {0xEB, 'e', 0xEF, 'i'}, {0xD4, 'O', 0xCA, 'E'}, {0xF4, 'o', 0xEA, 'e'}, {0xDA, 'U', 0xC9, 'E'}, {0xFA, 'u', 0xE9, 'e'}};
    for (int i = 0; i < MARKED; i++) {
        const Glyph * l = find(f, want[i].letter), * m = find(f, want[i].from), * b = find(f, want[i].bare);
        if (find(f, want[i].cp) || !l || !m || !b)
            continue;
        const int high = b->oy - m->oy;         // (what's over the bare letter's top)
        if (high < 3 || high >= m->h || want[i].bare == 'i')
            continue;
        Glyph * g = &f->marked[f->nmarked], * k = &f->marks[f->nmarked];
        *g = *l, *k = *m;
        g->cp = want[i].cp, g->mark = (uint16_t)++f->nmarked;
        k->h = (uint16_t)(high - 1);
        k->ox = (int16_t)(l->ox + (l->w - m->w) / 2), k->oy = (int16_t)(l->oy - high);
    }
}

static const Glyph * glyph_own(const Font * f, uint32_t cp)
{
    const Glyph * g = find(f, cp);
    for (int i = 0; !g && i < f->nmarked; i++)
        g = f->marked[i].cp == cp ? &f->marked[i] : NULL;
    if (!g && ((cp >= 'a' && cp <= 'z') || (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7)))
        g = glyph_own(f, cp - 32);      // a capitals-only face
    return g;
}

static const Glyph * glyph_slow(const Font * f, uint32_t cp)
{
    const Glyph * g = glyph_own(f, cp);
    if (!g && !f->fb)
        g = find(f, '?');
    return g;
}

static void font_index(Font * f)
{
    for (uint32_t c = 0; c < 256; c++)
        f->latin[c] = glyph_slow(f, c);
}

// the letter, and the face it's drawn from: this one's, else the fallback's, else this one's '?'
static const Glyph * glyph_in(Font * f, uint32_t cp, Font ** from)
{
    *from = f;
    const Glyph * g = cp < 256 ? f->latin[cp] : glyph_own(f, cp);
    if (g)
        return g;
    if (f->fb) {
        g = cp < 256 ? f->fb->latin[cp] : glyph_own(f->fb, cp);
        if (g) {
            *from = f->fb;
            return g;
        }
    }
    return find(f, '?');
}

void font_fallback(Font * f, Font * fb)
{
    if (!f || fb == f)
        return;
    f->fb = fb;
    font_index(f);
}

// a letter's advance in this face's units (a fallback's scaled to its line)
static float adv_of(const Font * f, const Font * from, const Glyph * g)
{
    if (from == f)
        return g->adv4 * 0.25f * f->squeeze;
    return g->adv4 * 0.25f * from->squeeze * f->line / from->line;
}

static float width_as(Font * f, const char * text, float size)
{
    if (!text)
        return 0;
    if (!f)
        return 0;
    float scale = size / f->line, w = 0;
    while (*text) {
        Font * from;
        const Glyph * g = glyph_in(f, next_cp(&text), &from);
        if (g)
            w += adv_of(f, from, g) * scale;
    }
    return w;
}

// A line in another language where the English one was laid out: up to a third longer and a bit as it is, narrower from there on (to three quarters of its width, no more)
static float narrow(Font * f, const char * en, const char * to, float size)
{
    if (to == en)
        return 1;
    const float room = width_as(f, en, size) * 1.33f + size * 0.6f, w = width_as(f, to, size);
    return w > room ? fmaxf(0.75f, room / w) : 1;
}

float font_width(Font * f, const char * text, float size)
{
    const char * to = tr(text);
    return width_as(f, to, size) * narrow(f, text, to, size);
}

static float draw_as(Font * f, const char * text, float x, float y, float size, uint32_t color, int align, float thin);

float font_draw(Font * f, const char * text, float x, float y, float size, uint32_t color, int align)
{
    const char * to = tr(text);
    return draw_as(f, to, x, y, size, color, align, narrow(f, text, to, size));
}

static void glyph_quad(const Glyph * g, float x, float y, float sx, float scale, float iw, float ih, uint32_t color)
{
    if (!g->w || !g->h)
        return;
    float gx = x + g->ox * sx, gy = y + g->oy * scale, gw = g->w * sx, gh = g->h * scale;
    const float p[4][3] = {{gx, gy, 0}, {gx + gw, gy, 0}, {gx + gw, gy + gh, 0}, {gx, gy + gh, 0}};
    float u0 = g->x * iw, v0 = g->y * ih, u1 = (g->x + g->w) * iw, v1 = (g->y + g->h) * ih;
    const float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
    const uint32_t c[4] = {color, color, color, color};
    gfx_quad(p, uv, c);
}

// (thin: its letters this much narrower)
static float draw_as(Font * f, const char * text, float x, float y, float size, uint32_t color, int align, float thin)
{
    if (!f || !f->tex)
        return 0;
    float w = width_as(f, text, size) * thin;
    if (align == ALIGN_CENTER)
        x -= w / 2;
    else if (align == ALIGN_RIGHT)
        x -= w;
    Font * cur = f;
    float scale = size / f->line, sx = scale * f->squeeze * thin;
    float iw = 1.0f / f->tex->w, ih = 1.0f / f->tex->h;
    gfx_tex(f->tex);
    while (*text) {
        Font * from;
        const Glyph * g = glyph_in(f, next_cp(&text), &from);
        if (!g)
            continue;
        if (from != cur) {
            // a letter of the fallback face: its own picture and scale (the same line height on the screen)
            cur = from;
            if (!cur->tex)
                continue;
            gfx_tex(cur->tex);
            scale = size / cur->line;
            sx = scale * cur->squeeze * thin;
            iw = 1.0f / cur->tex->w;
            ih = 1.0f / cur->tex->h;
        }
        glyph_quad(g, x, y, sx, scale, iw, ih, color);
        if (g->mark)
            glyph_quad(&cur->marks[g->mark - 1], x, y, sx, scale, iw, ih, color);
        x += g->adv4 * 0.25f * sx;
    }
    return w;
}

float font_draw_shadow(Font * f, const char * text, float x, float y, float size, uint32_t color, int align)
{
    float o = size > 30 ? 3 : 2;
    font_draw(f, text, x + o, y + o, size, RGBA(0, 0, 0, (color >> 24) * 3 / 4), align);
    return font_draw(f, text, x, y, size, color, align);
}

static float fit_as(Font * f, const char * text, float x, float y, float size, float max_w, uint32_t color, int align)
{
    const float w = width_as(f, text, size);
    if (w <= max_w)
        return draw_as(f, text, x, y, size, color, align, 1);
    char buf[512];
    size_t n = strlen(text);
    if (n > sizeof(buf) - 4)
        n = sizeof(buf) - 4;
    memcpy(buf, text, n);
    buf[n] = 0;
    while (n > 0) {
        // back off one UTF-8 character
        do
            n--;
        while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80);
        strcpy(buf + n, "...");
        if (width_as(f, buf, size) <= max_w)
            break;
    }
    return draw_as(f, buf, x, y, size, color, align, 1);
}

float font_draw_fit(Font * f, const char * text, float x, float y, float size, float max_w, uint32_t color, int align)
{
    // (one of ours in another language is made narrower and a little smaller first: the English one fits)
    const char * to = tr(text);
    const float w = to == text ? 0 : width_as(f, to, size);
    if (w > max_w) {
        const float k = max_w / w, thin = fmaxf(0.8f, k), small = fmaxf(0.8f, k / thin);
        if (k >= thin * small * 0.999f)
            return draw_as(f, to, x, y + size * (1 - small) * 0.5f, size * small, color, align, thin * 0.998f);
        return fit_as(f, to, x, y + size * 0.1f, size * 0.8f, max_w, color, align);
    }
    return fit_as(f, to, x, y, size, max_w, color, align);
}

float font_draw_shrink(Font * f, const char * text, float x, float y, float size, float least, float max_w, uint32_t color, int align)
{
    const char * to = tr(text);
    float w = width_as(f, to, size), k = w > max_w && w > 0 ? max_w / w * 0.995f : 1;
    if (k < least)
        k = least;
    return fit_as(f, to, x, y + size * (1 - k) * 0.5f, size * k, max_w, color, align);
}
