// see lang.h
#include "lang.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"

typedef struct { const char * en, * to; } LangLine;
#include "lang_pt.inc"
#include "lang_es.inc"
#include "lang_fr.inc"
#include "lang_de.inc"
#include "lang_it.inc"

#define LINES(a) a, (int)(sizeof(a) / sizeof(a[0]))
static const struct { const char * code, * name; const LangLine * l; int n; } langs[LANG_COUNT] = {
    [LANG_EN] = {"en", "English", NULL, 0},
    [LANG_PT] = {"pt", "Português (Brasil)", LINES(lang_pt)},
    [LANG_ES] = {"es", "Español", LINES(lang_es)},
    [LANG_FR] = {"fr", "Français", LINES(lang_fr)},
    [LANG_DE] = {"de", "Deutsch", LINES(lang_de)},
    [LANG_IT] = {"it", "Italiano", LINES(lang_it)},
};

static int now;                         // LANG_*
enum { SLOTS = 8192, PATS = 1500, KEPT = 2048, GONE = 128 };
static uint16_t slot[SLOTS], slot_up[SLOTS];     // the whole lines by what they say (index + 1), and by that in capitals
// the ones with something put in them ("%d of %d"), those that say the most first; and what each asks of a line before anything's tried: how it begins and ends (pre and post letters of it), how long it is
typedef struct { uint16_t i, least; uint8_t pre, post; } Pat;
static Pat pat[PATS];
static int npat;
static struct { uint64_t h; const char * to; bool own; } kept[KEPT];   // what's been asked for lately (to NULL: nothing for it)
static char * gone[GONE];               // (let go of, for a while yet: somebody may be drawing it)
static int gone_at;
static struct { uintptr_t p; size_t n; } range[NAMES_COUNT];
static int held;

const char * lang_code(int lang) { return lang >= 0 && lang < LANG_COUNT ? langs[lang].code : "en"; }
const char * lang_name(int lang) { return lang >= 0 && lang < LANG_COUNT ? langs[lang].name : ""; }
int lang_now(void) { return now; }

int lang_of(const char * code)
{
    for (int i = 0; i < LANG_COUNT && code; i++)
        if (!strncmp(code, langs[i].code, 2))
            return i;
    return -1;
}

int lang_device(void)
{
    static int is = -2;
    if (is == -2) {
        is = lang_of(plat_language());
        is = is < 0 ? LANG_EN : is;
    }
    return is;
}

static uint64_t hash_n(const char * s, size_t n, bool up)
{
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++)
        h = (h ^ (uint8_t)(up ? toupper((unsigned char)s[i]) : s[i])) * 1099511628211ull;
    return h;
}

// where a "%d" that f is at ends; NULL: it isn't one ("15% faster", "%%")
static const char * put_end(const char * f)
{
    if (*f != '%')
        return NULL;
    for (f++; *f && strchr("-+0#.*123456789", *f); f++)
        ;
    while (*f == 'l' || *f == 'z' || *f == 'h')
        f++;
    return isalpha((unsigned char)*f) ? f + 1 : NULL;
}

// how much of a line is its own, not what's put in it: letters
static int says(const char * s)
{
    int n = 0;
    while (*s) {
        const char * e = put_end(s);
        n += !e && isalpha((unsigned char)*s);
        s = e ? e : s + 1;
    }
    return n;
}

static bool has_put(const char * s)
{
    for (; (s = strchr(s, '%')) != NULL; s++)
        if (s[1] == '%')
            s++;
        else if (put_end(s))
            return true;
    return false;
}

static int by_says(const void * a, const void * b)
{
    const LangLine * l = langs[now].l;
    const int i = ((const Pat *)a)->i, k = ((const Pat *)b)->i, x = says(l[i].en), y = says(l[k].en);
    return y != x ? y - x : i - k;
}

static Pat pat_of(int i)
{
    const char * en = langs[now].l[i].en, * s = en, * tail = en;
    Pat p = {.i = (uint16_t)i};
    bool first = true;
    unsigned own = 0;
    while (*s) {
        const char * e = put_end(s);
        if (e || (s[0] == '%' && s[1] == '%')) {
            if (first)
                p.pre = (uint8_t)(s - en > 255 ? 255 : s - en);
            first = false, own += !e, s = tail = e ? e : s + 2;
        } else
            own++, s++;
    }
    p.post = (uint8_t)(s - tail > 255 ? 255 : s - tail), p.least = (uint16_t)own;
    return p;
}

// whether a line could be this pattern's at all: begun and ended as it is, and with its words in it, in their order. What it's made of is only worked out for those that could: tried on every one of them, a
// sentence there's no line for was cut up at every space of it for each of three things put in, and a page of those took a Vita minutes ("the Vita seems stuck at loading, like forever")
static bool could_be(const Pat * p, const char * en, const char * s, size_t n)
{
    if (n < p->least || memcmp(s, en, p->pre))
        return false;
    const size_t l = strlen(en);
    if (memcmp(s + n - p->post, en + l - p->post, p->post))
        return false;
    const char * f = en + p->pre, * end = en + l - p->post, * at = s + p->pre;
    while (f < end) {
        const char * e = put_end(f);
        if (e) {
            f = e;
            continue;
        }
        if (f[0] == '%' && f[1] == '%') {
            f += 2;
            continue;
        }
        char word[128];
        size_t k = 0;
        while (f < end && *f != '%' && k < sizeof(word) - 1)
            word[k++] = *f++;
        word[k] = 0;
        at = strstr(at, word);
        if (!at)
            return false;
        at += k;
    }
    return true;
}

void lang_set(const char * code)
{
    int to = lang_of(code);
    to = to < 0 ? lang_device() : to;
    if (to == now)
        return;
    now = to;
    for (int i = 0; i < KEPT; i++) {
        if (kept[i].own) {
            free(gone[gone_at]);
            gone[gone_at] = (char *)kept[i].to, gone_at = (gone_at + 1) % GONE;
        }
        kept[i].h = 0, kept[i].to = NULL, kept[i].own = false;
    }
    memset(slot, 0, sizeof(slot)), memset(slot_up, 0, sizeof(slot_up)), npat = 0;
    const LangLine * l = langs[now].l;
    for (int i = 0; i < langs[now].n; i++) {
        if (!l[i].to[0])
            continue;
        if (has_put(l[i].en)) {
            if (npat < PATS && says(l[i].en) > 1)
                pat[npat++] = pat_of(i);
            continue;
        }
        const size_t n = strlen(l[i].en);
        for (int k = 0; k < 2; k++) {
            uint16_t * t = k ? slot_up : slot;
            for (unsigned h = (unsigned)hash_n(l[i].en, n, k) % SLOTS;; h = (h + 1) % SLOTS)
                if (!t[h]) {
                    t[h] = (uint16_t)(i + 1);
                    break;
                }
        }
    }
    qsort(pat, (size_t)npat, sizeof(pat[0]), by_says);
    plat_log("language: %s, %d lines", langs[now].name, langs[now].n);
}

static const char * whole(const char * s, size_t n, bool up)
{
    const LangLine * l = langs[now].l;
    const uint16_t * t = up ? slot_up : slot;
    for (unsigned h = (unsigned)hash_n(s, n, up) % SLOTS; t[h]; h = (h + 1) % SLOTS) {
        const char * en = l[t[h] - 1].en;
        if (strlen(en) != n)
            continue;
        size_t i = 0;
        while (i < n && (up ? toupper((unsigned char)en[i]) == toupper((unsigned char)s[i]) : en[i] == s[i]))
            i++;
        if (i == n)
            return l[t[h] - 1].to;
    }
    return NULL;
}

enum { PUT = 12 };
typedef struct { const char * p; int n; } Put;
static int nput;

// whether s is what printf made of f, and what it put in it
static bool made_of(const char * f, const char * s, Put * put, int k)
{
    while (*f) {
        const char * e = put_end(f);
        if (!e) {
            if (*f != *s)
                return false;
            f += *f == '%' && f[1] == '%' ? 2 : 1, s++;
            continue;
        }
        if (k >= PUT)
            return false;
        const char kind = e[-1];
        if (kind == 's' || kind == 'c') {
            // (as little as lets the rest be what it should)
            for (const char * p = s;; p++) {
                if (!*e)
                    p += strlen(p);
                if (!*e || *e == '%' || *p == *e) {
                    put[k].p = s, put[k].n = (int)(p - s);
                    if (made_of(e, p, put, k + 1))
                        return true;
                }
                if (!*p)
                    return false;
            }
        }
        const char * p = s + (*s == '+' || *s == '-');
        if (!isdigit((unsigned char)*p))
            return false;
        while (isdigit((unsigned char)*p) || ((*p == '.' || *p == ',') && isdigit((unsigned char)p[1])))
            p++;
        put[k].p = s, put[k].n = (int)(p - s);
        k++, s = p, f = e;
    }
    nput = k;
    return !*s;
}

static const char * find(const char * s, size_t n, bool * own);

// the line in the other language, with those in it: in their order, or where it says which ({2}); {2?more:one}: one or the other, by whether that's more than one (a
// number) or anything at all. What's put in it is a line of the game's own as often as not (%S: a name, never; %T: always, or this isn't the line)
static bool put_in(const char * to, const Put * put, int n, char * o, size_t most)
{
    size_t k = 0;
    int at = 0;
    #define OUT(c) do { if (k + 1 < most) o[k++] = (c); } while (0)
    while (*to) {
        int which = -1;
        const char * a = NULL, * b = NULL, * e = NULL;
        if (*to == '%' && to[1] == '%') {
            OUT('%');
            to += 2;
            continue;
        }
        const char * past = put_end(to);
        bool name = false, must = false;
        if (past)
            which = at++, name = past[-1] == 'S', must = past[-1] == 'T', to = past;
        else if (*to == '{' && isdigit((unsigned char)to[1])) {
            which = atoi(to + 1) - 1;
            const char * q = to + 1;
            while (isdigit((unsigned char)*q))
                q++;
            if (*q == '?') {
                a = q + 1;
                b = strchr(a, ':'), e = strchr(a, '}');
            }
            q = strchr(q, '}');
            to = q ? q + 1 : to + strlen(to);
        } else {
            OUT(*to);
            to++;
            continue;
        }
        if (which < 0 || which >= n)
            continue;
        if (a) {
            if (!b || !e)
                continue;
            bool more = put[which].n > 0;
            if (more && isdigit((unsigned char)put[which].p[0]))
                more = !(put[which].n == 1 && put[which].p[0] == '1');
            for (const char * q = more ? a : b + 1, * z = more ? b : e; q < z; q++)
                OUT(*q);
            continue;
        }
        bool own = false;
        const char * in = name ? NULL : find(put[which].p, (size_t)put[which].n, &own);
        if (must && !in && put[which].n)
            return false;               // (what's left of the line isn't one of ours: nor is the line)
#ifndef __vita__
        static int say = -1;
        if (say < 0)
            say = getenv("GHV_LANGLOG") != NULL;
        if (say && !in && !name && memchr(put[which].p, ' ', (size_t)put[which].n))
            fprintf(stderr, "nolang in a line: %.*s\n", put[which].n, put[which].p);     // tests: "Aperte Z on every click you hear"
#endif
        if (in)
            for (const char * q = in; *q; q++)
                OUT(*q);
        else
            for (int i = 0; i < put[which].n; i++)
                OUT(put[which].p[i]);
        if (own)
            free((char *)in);
    }
    o[k] = 0;
    #undef OUT
    return true;
}

// in capitals (the accented letters too: two bytes, the second 32 lower)
static void capitals(char * s)
{
    for (; *s; s++)
        if ((unsigned char)*s == 0xC3 && (unsigned char)s[1] >= 0xA0 && (unsigned char)s[1] != 0xB7 && (unsigned char)s[1] != 0xBF)
            s++, *s = (char)((unsigned char)*s - 32);
        else
            *s = (char)toupper((unsigned char)*s);
}

// several things on a line ("Guitar - Expert", "3 GB free   songs: 900 MB"): each by itself, where there's a line for any
static const char * pieces(const char * s, size_t n, bool * own)
{
    static int deep;
    char o[900];
    size_t k = 0, from = 0;
    bool any = false;
    if (deep || n >= sizeof(o) / 2)
        return NULL;
    deep++;
    for (size_t i = 0; i <= n; i++) {
        size_t gap = 0;                 // (what's between two of them)
        if (i < n && s[i] == ' ' && i + 1 < n && s[i + 1] == ' ')
            while (i + gap < n && s[i + gap] == ' ')
                gap++;
        if (i + gap + 1 < n && (s[i + gap] == '-' || s[i + gap] == '/') && s[i + gap + 1] == ' ' && (gap || (i > 0 && s[i - 1] == ' ')))
            for (gap++; i + gap < n && s[i + gap] == ' '; gap++)
                ;
        if (!gap && i + 3 < n && !memcmp(s + i, " \xC2\xB7 ", 4))
            gap = 4;                    // (a dot in the middle)
        if (!gap && n < 40 && i + 1 < n && s[i] == ',' && s[i + 1] == ' ')
            gap = 2;                    // (a sentence isn't a list)
        if (i < n && !gap)
            continue;
        bool mine = false;
        const char * to = i > from ? find(s + from, i - from, &mine) : NULL;
        const size_t l = to ? strlen(to) : i - from;
        any |= to != NULL;
        if (k + l + gap < sizeof(o)) {
            memcpy(o + k, to ? to : s + from, l), k += l;
            memcpy(o + k, s + i, gap), k += gap;
        }
        if (mine)
            free((char *)to);
        i += gap ? gap - 1 : 0, from = i + 1;
    }
    deep--;
    if (!any)
        return NULL;
    char * r = malloc(k + 1);
    if (r)
        memcpy(r, o, k), r[k] = 0, *own = true;
    return r;
}

// own: it's been made for this, the caller's to free
static const char * find(const char * s, size_t n, bool * own)
{
    size_t a = 0, z = n;
    bool letters = false, small = false;
    *own = false;
    for (size_t i = 0; i < n; i++)
        letters |= i + 1 < n && isalpha((unsigned char)s[i]) && isalpha((unsigned char)s[i + 1]), small |= islower((unsigned char)s[i]) != 0;
    if (!letters)
        return NULL;                    // (a number, a key)
    while (a < z && s[a] == ' ')
        a++;
    while (z > a && s[z - 1] == ' ')
        z--;
    const char * to = whole(s, n, false);
    if (to)
        return to;
    char buf[1400], in[900], up[1400];
    bool made = false;
    to = whole(s + a, z - a, false);
    if (!to && !small && (to = whole(s + a, z - a, true)) != NULL) {
        snprintf(up, sizeof(up), "%s", to);
        capitals(up), to = up;
    }
    if (!to && n < sizeof(in)) {
        memcpy(in, s, n), in[n] = 0;
        const LangLine * l = langs[now].l;
        Put put[PUT];
        for (int i = 0; i < npat && !to; i++) {
            const char * en = l[pat[i].i].en;
            if (could_be(&pat[i], en, in, n) && made_of(en, in, put, 0) && put_in(l[pat[i].i].to, put, nput, buf, sizeof(buf)))
                    to = buf, made = true;
        }
    }
    if (!to && z - a > 4 && s[a] == '<' && s[a + 1] == ' ' && s[z - 1] == '>' && s[z - 2] == ' ') {
        // ("< On >": what's between the arrows)
        bool mine;
        const char * in_ = find(s + a + 2, z - a - 4, &mine);
        if (in_)
            snprintf(buf, sizeof(buf), "< %s >", in_), to = buf;
        if (in_ && mine)
            free((char *)in_);
    }
    if (!to && z - a > 4 && (s[a] == '+' || s[a] == '-') && s[a + 1] == ' ') {
        // ("+ what's good about it")
        bool mine;
        const char * in_ = find(s + a + 2, z - a - 2, &mine);
        if (in_)
            snprintf(buf, sizeof(buf), "%c %s", s[a], in_), to = buf;
        if (in_ && mine)
            free((char *)in_);
    }
    if (!to)
        return pieces(s, n, own);
    // (the spaces round it, as they were)
    const size_t k = strlen(to), pre = made ? 0 : a, post = made ? 0 : n - z;
    char * o = malloc(pre + k + post + 1);
    if (!o)
        return NULL;
    memset(o, ' ', pre), memcpy(o + pre, to, k), memset(o + pre + k, ' ', post), o[pre + k + post] = 0;
    *own = true;
    return o;
}

bool lang_is_name(const char * s)
{
    for (int i = 0; i < NAMES_COUNT; i++)
        if ((uintptr_t)s - range[i].p < range[i].n)
            return true;
    return s && *s == *AS_IS;
}

const char * tr(const char * s)
{
    if (s && *s == *AS_IS)
        return s + 1;
    if (now == LANG_EN || !s || !s[0] || held || lang_is_name(s))
        return s;
    const size_t n = strlen(s);
    const uint64_t h = hash_n(s, n, false) | 1;
    unsigned at = (unsigned)(h >> 20) % KEPT;
    if (kept[at].h != h && kept[at ^ 1].h == h)
        at ^= 1;
    if (kept[at].h != h) {
        bool own;
        const char * to = find(s, n, &own);
        static unsigned turn;
        at = kept[at].h == 0 ? at : at ^ (turn++ & 1);
        if (kept[at].own) {
            free(gone[gone_at]);
            gone[gone_at] = (char *)kept[at].to, gone_at = (gone_at + 1) % GONE;
        }
        kept[at].h = h, kept[at].to = to, kept[at].own = own;
#ifndef __vita__
        static int say = -1;
        if (say < 0)
            say = getenv("GHV_LANGLOG") != NULL;
        if (say && !to)                 // tests: what's drawn that there's no line for
            fprintf(stderr, "nolang: %s\n", s);
#endif
    }
    return kept[at].to ? kept[at].to : s;
}

void lang_names(int which, const void * p, size_t size)
{
    range[which].p = (uintptr_t)p, range[which].n = size;
}

void lang_hold(bool on)
{
    held += on ? 1 : held > 0 ? -1 : 0;
}
