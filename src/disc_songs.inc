// ------------------------------------------------------------------------------------------- World Tour's songs
// The disc's own songs, made into ordinary song folders (songs/<Artist - Title>/) from the player's own image, in the
// background: a song at a time, on the device, never shipped.
//
// - chart: <song>.mid.qb in DATA/COMPRESSED/SONGS/<song>_song.pak.xen. Beats are `_fretbars` (ms); each part's notes
//   are pairs (ms, packed): length ms in the low 16 bits, then a bit per lane (guitar: green..orange, bit 5 open,
//   bit 6 a hammer-on; drums: green floor tom, red, yellow, blue, orange, bit 5 the kick). Star Power is
//   [ms len count]; vocals are triples (ms, len, pitch: 2 a slide's join, 26 spoken), their lyrics structs (time,
//   text: "=x" joins the syllable before), phrases pairs (ms, singer). Sections are markers named <song>_guitar_
//   markers_text_<key of the section's text>. Written as a Clone Hero notes.mid, which songconv.c converts as any other
// - audio: DATA/MUSIC/<Song>_1/_2/_3.fsb.xen, FMOD FSB4 encrypted as FMOD does (bits reversed, XOR with a repeating
//   key, a file's own, solved from the header's known bytes), XMA inside (xma.c). _1 is the kit (kick, snare, toms,
//   cymbals: stereo each), _2 guitar, bass, vocals, _3 the crowd and the rest of the band. Coded to Opus stems here
#include "xma.h"
#include "shrink.h"
#include "songconv.h"

#define DISC_SONGS_VER 1        // bump when what's made changes: every song is made again
#define MRES 480                // the chart's ticks per quarter note

static volatile bool songs_running, songs_stop;
static char songs_iso[600];
static char songs_status[160];
static volatile int songs_done_n, songs_all_n;
// finished songs for the main thread (songs_add)
static char songs_queue[16][400];
static volatile int songs_qhead, songs_qtail;

// --------------------------------------------------------------------------------------------- the disc's strings
typedef struct {
    uint32_t key;               // its own key (what title = <key> means)
    uint32_t tkey;              // the key of its text (what a section marker's name ends in)
    char text[64];
} QStr;

typedef struct {
    QStr * s;
    int n, cap;
} QStrs;

static void qs_add(QStrs * t, uint32_t key, const char * text)
{
    if (t->n == t->cap) {
        int cap = t->cap ? t->cap * 2 : 4096;
        QStr * ns = realloc(t->s, (size_t)cap * sizeof(QStr));
        if (!ns)
            return;
        t->s = ns;
        t->cap = cap;
    }
    QStr * q = &t->s[t->n++];
    q->key = key;
    snprintf(q->text, sizeof(q->text), "%s", text);
    q->tkey = qb(q->text);
}

// a .qs file (or a pak of them): UTF-16 lines <key hex> "\L<text>", each file after its byte order mark
static void qs_read(QStrs * t, const uint8_t * q, uint32_t n)
{
    for (uint32_t o = 0; o + 24 < n; o += 2) {
        bool line = o == 0 || (q[o - 2] == '\n' && q[o - 1] == 0) || (q[o - 2] == 0xFF && q[o - 1] == 0xFE);
        if (!line)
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
        uint32_t p = o + 16;
        while (p + 1 < n && !(q[p] == '"' && !q[p + 1]) && !(q[p] == '\n' && !q[p + 1]))
            p += 2;
        if (p + 1 >= n || q[p] != '"')
            continue;
        p += 2;
        if (p + 3 < n && q[p] == '\\' && !q[p + 1] && q[p + 2] == 'L' && !q[p + 3])
            p += 4;
        char text[64];
        int len = 0;
        while (p + 1 < n && !(q[p] == '"' && !q[p + 1]) && !(q[p] == '\n' && !q[p + 1]) && len < 62) {
            unsigned c = q[p] | q[p + 1] << 8;
            if (c < 0x80)
                text[len++] = (char)c;
            else if (c < 0x800 && len < 61)
                text[len++] = (char)(0xC0 | c >> 6), text[len++] = (char)(0x80 | (c & 63));
            p += 2;
        }
        text[len] = 0;
        qs_add(t, key, text);
    }
}

static const char * qs_by_key(const QStrs * t, uint32_t key)
{
    for (int i = t->n - 1; i >= 0; i--)
        if (t->s[i].key == key)
            return t->s[i].text;
    return NULL;
}

// the song list's titles are capitals ("DAMMIT"): the same words as the disc writes them elsewhere ("''Dammit''")
static const char * qs_cased(const QStrs * t, const char * caps)
{
    if (!caps)
        return NULL;
    size_t n = strlen(caps);
    for (int i = 0; i < t->n; i++) {
        const char * x = t->s[i].text;
        size_t xl = strlen(x);
        if (xl == n + 4 && !strncmp(x, "''", 2) && !strcmp(x + xl - 2, "''"))
            x += 2, xl -= 4;
        if (xl != n || strncasecmp(x, caps, n))
            continue;
        bool lower = false;
        for (size_t k = 0; k < n; k++)
            lower |= x[k] >= 'a' && x[k] <= 'z';
        if (lower) {
            static char out[64];
            snprintf(out, sizeof(out), "%.*s", (int)n, x);
            return out;
        }
    }
    // none: words with a capital first ("GO YOUR OWN WAY": "Go Your Own Way"), what's spelt in capitals kept
    // (R.E.M., BLINK-182, AC/DC, NOFX), small words small
    static char tc[64];
    snprintf(tc, sizeof(tc), "%s", caps);
    bool lower = false;
    for (char * c = tc; *c; c++)
        lower |= *c >= 'a' && *c <= 'z';
    if (lower)
        return tc;
    static const char * const keep[] = {"NOFX", "INXS", "AFI", "ZZ", "UFO", "AC", "DC", "TV", "USA", "UK", "DJ", "MC"};
    static const char * const small[] = {"of", "the", "a", "an", "and", "on", "in", "to", "for", "or", "at", "by", "e"};
    for (char * w = tc; *w;) {
        while (*w == ' ' || *w == '(' || *w == '-')
            w++;
        char * e = w;
        while (*e && *e != ' ' && *e != '(')
            e++;
        int len = (int)(e - w);
        bool caps_word = false;
        for (char * c = w; c < e; c++)
            caps_word |= (*c >= '0' && *c <= '9') || *c == '.' || *c == '/';
        for (size_t k = 0; k < sizeof(keep) / sizeof(keep[0]) && !caps_word; k++)
            caps_word = (int)strlen(keep[k]) == len && !strncmp(w, keep[k], (size_t)len);
        if (caps_word) {
            // MC5'S: MC5's
            if (len > 2 && e[-2] == '\'' && e[-1] == 'S')
                e[-1] = 's';
        } else if (len) {
            for (char * c = w + 1; c < e; c++) {
                *c = (char)tolower((unsigned char)*c);
                // a Latin-1 capital in UTF-8 (MOTÖRHEAD: Motörhead)
                if ((unsigned char)c[0] == 0xC3 && c + 1 < e && (unsigned char)c[1] >= 0x80 && (unsigned char)c[1] <= 0x9E &&
                    (unsigned char)c[1] != 0x97)
                    c[1] = (char)((unsigned char)c[1] + 0x20), c++;
            }
            bool sm = false;
            for (size_t k = 0; k < sizeof(small) / sizeof(small[0]) && w != tc; k++)
                sm |= (int)strlen(small[k]) == len && !strncasecmp(w, small[k], (size_t)len) && w[-1] == ' ';
            if (sm)
                *w = (char)tolower((unsigned char)*w);
        }
        w = e;
    }
    return tc;
}

// ------------------------------------------------------------------------------------------------- the chart
typedef struct {
    int32_t tick;
    uint8_t kind;               // 0 note off, 1 note on, 2 meta (type in a)
    uint8_t a, b;
    char * text;
} MEv;

typedef struct {
    MEv * e;
    int n, cap;
} MTrack;

static void mt_push(MTrack * t, int32_t tick, uint8_t kind, uint8_t a, uint8_t b, const char * text)
{
    if (t->n == t->cap) {
        int cap = t->cap ? t->cap * 2 : 1024;
        MEv * ne = realloc(t->e, (size_t)cap * sizeof(MEv));
        if (!ne)
            return;
        t->e = ne;
        t->cap = cap;
    }
    MEv * e = &t->e[t->n++];
    e->tick = tick < 0 ? 0 : tick;
    e->kind = kind;
    e->a = a;
    e->b = b;
    e->text = text ? strdup(text) : NULL;
}

static void mt_note(MTrack * t, int32_t a, int32_t b, int pitch)
{
    if (b <= a)
        b = a + 1;
    mt_push(t, a, 1, (uint8_t)pitch, 100, NULL);
    mt_push(t, b, 0, (uint8_t)pitch, 0, NULL);
}

static void mt_meta(MTrack * t, int32_t tick, uint8_t type, const char * text)
{
    mt_push(t, tick, 2, type, 0, text);
}

static int mev_cmp(const void * x, const void * y)
{
    const MEv * a = x, * b = y;
    if (a->tick != b->tick)
        return a->tick < b->tick ? -1 : 1;
    // at one tick: texts first (a lyric before its note), then offs, then ons
    int ra = a->kind == 2 ? 0 : a->kind == 0 ? 1 : 2, rb = b->kind == 2 ? 0 : b->kind == 0 ? 1 : 2;
    if (ra != rb)
        return ra - rb;
    return a < b ? -1 : a > b;
}

typedef struct {
    uint8_t * b;
    size_t n, cap;
} MBuf;

static void mb_put(MBuf * m, const void * p, size_t n)
{
    if (m->n + n > m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 65536;
        while (cap < m->n + n)
            cap *= 2;
        uint8_t * nb = realloc(m->b, cap);
        if (!nb)
            return;
        m->b = nb;
        m->cap = cap;
    }
    memcpy(m->b + m->n, p, n);
    m->n += n;
}

static void mb_byte(MBuf * m, uint8_t v)
{
    mb_put(m, &v, 1);
}

static void mb_vlq(MBuf * m, uint32_t v)
{
    uint8_t t[5];
    int n = 0;
    t[n++] = v & 0x7F;
    while (v >>= 7)
        t[n++] = (uint8_t)(0x80 | (v & 0x7F));
    while (n)
        mb_byte(m, t[--n]);
}

static void mb_track(MBuf * m, const char * name, MTrack * t, const uint8_t * pre, size_t npre)
{
    qsort(t->e, (size_t)t->n, sizeof(MEv), mev_cmp);
    MBuf body = {0};
    if (name) {
        mb_vlq(&body, 0);
        mb_byte(&body, 0xFF);
        mb_byte(&body, 0x03);
        mb_vlq(&body, (uint32_t)strlen(name));
        mb_put(&body, name, strlen(name));
    }
    if (pre)
        mb_put(&body, pre, npre);
    int32_t last = 0;
    for (int i = 0; i < t->n; i++) {
        MEv * e = &t->e[i];
        mb_vlq(&body, (uint32_t)(e->tick - last));
        last = e->tick;
        if (e->kind == 2) {
            mb_byte(&body, 0xFF);
            mb_byte(&body, e->a);
            if (e->a == 0x51 || e->a == 0x58) {     // (tempo, time signature: bytes in text)
                int len = e->a == 0x51 ? 3 : 4;
                mb_vlq(&body, (uint32_t)len);
                mb_put(&body, e->text, (size_t)len);
            } else {
                size_t l = e->text ? strlen(e->text) : 0;
                mb_vlq(&body, (uint32_t)l);
                mb_put(&body, e->text, l);
            }
        } else {
            mb_byte(&body, e->kind ? 0x90 : 0x80);
            mb_byte(&body, e->a & 0x7F);
            mb_byte(&body, e->b & 0x7F);
        }
        free(e->text);
    }
    mb_vlq(&body, 0);
    mb_byte(&body, 0xFF);
    mb_byte(&body, 0x2F);
    mb_byte(&body, 0);
    uint8_t h[8] = {'M', 'T', 'r', 'k', (uint8_t)(body.n >> 24), (uint8_t)(body.n >> 16), (uint8_t)(body.n >> 8), (uint8_t)body.n};
    mb_put(m, h, 8);
    mb_put(m, body.b, body.n);
    free(body.b);
    free(t->e);
    memset(t, 0, sizeof(*t));
}

// the beats: fretbar i at fb[i] ms, tick tk[i]
typedef struct {
    int32_t * fb, * tk;
    int n;
} Beats;

static int32_t ms_tick(const Beats * B, double ms)
{
    if (B->n < 2)
        return (int32_t)(ms * MRES / 500.0);
    int i;
    if (ms <= B->fb[0])
        i = 0;
    else if (ms >= B->fb[B->n - 1])
        i = B->n - 2;
    else {
        int lo = 0, hi = B->n - 2;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (B->fb[mid] <= ms)
                lo = mid;
            else
                hi = mid - 1;
        }
        i = lo;
    }
    double span = B->fb[i + 1] - B->fb[i];
    if (span <= 0)
        span = 1;
    double t = B->tk[i] + (ms - B->fb[i]) / span * (B->tk[i + 1] - B->tk[i]);
    return (int32_t)floor(t + 0.5);
}

// an int array of the song's qb: its values (n), malloc'd
static int32_t * song_ints(const DEntry * e, int ne, const char * low, const char * what, int * n)
{
    char key[160];
    snprintf(key, sizeof(key), "%s_%s", low, what);
    QV a = zone_section(e, ne, qb(key));
    *n = 0;
    int c = qv_count(a);
    if (c <= 0)
        return NULL;
    int32_t * v = malloc(sizeof(int32_t) * (size_t)c);
    if (!v)
        return NULL;
    for (int i = 0; i < c; i++) {
        QV x = qv_at(a, i);
        if (x.t != 0x01)
            break;
        v[(*n)++] = (int32_t)x.v;
    }
    return v;
}

// an array of int arrays ([ms len count]...): the first two of each, as pairs
static int32_t * song_ranges(const DEntry * e, int ne, const char * low, const char * what, int * n)
{
    char key[160];
    snprintf(key, sizeof(key), "%s_%s", low, what);
    QV a = zone_section(e, ne, qb(key));
    *n = 0;
    int c = qv_count(a);
    if (c <= 0)
        return NULL;
    int32_t * v = malloc(sizeof(int32_t) * 2 * (size_t)c);
    if (!v)
        return NULL;
    for (int i = 0; i < c; i++) {
        QV s = qv_at(a, i);
        if (s.t != 0x0C || qv_count(s) < 2)
            continue;
        QV t = qv_at(s, 0), l = qv_at(s, 1);
        v[2 * *n] = (int32_t)t.v;
        v[2 * *n + 1] = (int32_t)l.v;
        (*n)++;
    }
    return v;
}

static const char * const diffs[4] = {"Easy", "Medium", "Hard", "Expert"};

// a guitar or bass part: <low>_song[<inst>]_<Diff>, its Star Power and taps
static bool part_track(MTrack * t, const DEntry * e, int ne, const char * low, const char * inst, const Beats * B)
{
    bool any = false;
    bool opens = false;
    for (int di = 0; di < 4; di++) {
        char w[64];
        snprintf(w, sizeof(w), "song%s_%s", inst, diffs[di]);
        int n;
        int32_t * v = song_ints(e, ne, low, w, &n);
        int base = 60 + 12 * di;
        for (int i = 0; i + 1 < n; i += 2) {
            uint32_t p = (uint32_t)v[i + 1];
            int32_t a = ms_tick(B, v[i]), b = ms_tick(B, v[i] + (int32_t)(p & 0xFFFF));
            unsigned lanes = (p >> 16) & 0x3F;
            if (lanes & 0x20) {
                mt_note(t, a, b, base - 1);
                opens = true;
            }
            for (int f = 0; f < 5; f++)
                if (lanes & (1u << f))
                    mt_note(t, a, b, base + f);
            // hammer-ons as the disc has them (on or off, not the threshold's guess)
            if (lanes & 0x3F)
                mt_note(t, a, a + 1, (p >> 22) & 1 ? base + 5 : base + 6);
            any = true;
        }
        free(v);
    }
    char w[64];
    snprintf(w, sizeof(w), "%s%sExpert_Star", inst[0] ? inst + 1 : "", inst[0] ? "_" : "");
    int n;
    int32_t * r = song_ranges(e, ne, low, w, &n);
    for (int i = 0; i < n; i++)
        mt_note(t, ms_tick(B, r[2 * i]), ms_tick(B, r[2 * i] + r[2 * i + 1]), 116);
    free(r);
    snprintf(w, sizeof(w), "%s%sExpert_Tapping", inst[0] ? inst + 1 : "", inst[0] ? "_" : "");
    r = song_ranges(e, ne, low, w, &n);
    for (int i = 0; i < n; i++)
        mt_note(t, ms_tick(B, r[2 * i]), ms_tick(B, r[2 * i] + r[2 * i + 1]), 104);
    free(r);
    if (opens)
        mt_meta(t, 0, 0x01, "[ENHANCED_OPENS]");
    return any;
}

static bool drum_track(MTrack * t, const DEntry * e, int ne, const char * low, const Beats * B)
{
    // World Tour's lanes (green floor tom, red, yellow, blue, orange, kick) to a 5-lane chart's notes (kick, red,
    // yellow, blue, orange, green)
    static const int to[6] = {5, 1, 2, 3, 4, 0};
    bool any = false;
    for (int di = 0; di < 4; di++) {
        char w[64];
        snprintf(w, sizeof(w), "song_drum_%s", diffs[di]);
        int n;
        int32_t * v = song_ints(e, ne, low, w, &n);
        int base = 60 + 12 * di;
        for (int i = 0; i + 1 < n; i += 2) {
            uint32_t p = (uint32_t)v[i + 1];
            int32_t a = ms_tick(B, v[i]);
            for (int f = 0; f < 6; f++)
                if ((p >> 16) & (1u << f))
                    mt_note(t, a, a + MRES / 16, base + to[f]);
            any = true;
        }
        free(v);
    }
    int n;
    int32_t * r = song_ranges(e, ne, low, "drum_Expert_Star", &n);
    for (int i = 0; i < n; i++)
        mt_note(t, ms_tick(B, r[2 * i]), ms_tick(B, r[2 * i] + r[2 * i + 1]), 116);
    free(r);
    return any;
}

// a spoken note's place on the staff: the sung notes' around it
static int last_pitch_at(const int32_t * v, int i, int nn)
{
    for (int k = i - 1; k >= 0; k--)
        if (v[3 * k + 2] > 26)
            return v[3 * k + 2];
    for (int k = i + 1; k < nn; k++)
        if (v[3 * k + 2] > 26)
            return v[3 * k + 2];
    return 60;
}

static bool vocal_track(MTrack * t, const DEntry * e, int ne, const char * low, const QStrs * songqs, const Beats * B)
{
    int n;
    int32_t * v = song_ints(e, ne, low, "song_vocals", &n);
    if (n < 3) {
        free(v);
        return false;
    }
    int nn = n / 3;
    // the lyrics by time
    char key[160];
    snprintf(key, sizeof(key), "%s_lyrics", low);
    QV ly = zone_section(e, ne, qb(key));
    int nl = qv_count(ly);
    int32_t * lt = malloc(sizeof(int32_t) * (size_t)(nl + 1));
    const char ** ls = malloc(sizeof(char *) * (size_t)(nl + 1));
    int got = 0;
    for (int i = 0; lt && ls && i < nl; i++) {
        QV s = qv_at(ly, i);
        QV tm = qv_get(s, "time"), tx = qv_get(s, "text");
        const char * str = qv_str(tx);
        if (!str)
            str = qs_by_key(songqs, qv_key(tx));
        if (!tm.t || !str)
            continue;
        lt[got] = (int32_t)tm.v;
        ls[got++] = str;
    }
    // whose word is whose: the one on its millisecond; and what's left over to the nearest note near it that has none (the disc has them up to a tenth of a second apart here and there:
    // 281 of its 25,000 words were left out, "Hello, I've -ed here for you" and two in three of Do It Again's)
    int * word = malloc(sizeof(int) * (size_t)nn), * of = malloc(sizeof(int) * (size_t)(got + 1));
    for (int k = 0; of && k < got; k++)
        of[k] = -1;
    for (int i = 0; word && of && i < nn; i++) {
        word[i] = -1;
        for (int k = 0; k < got && word[i] < 0 && v[3 * i + 2] != 2; k++)
            if (lt[k] == v[3 * i])
                word[i] = k, of[k] = i;
    }
    for (int k = 0; word && of && k < got; k++) {
        int best = -1;
        for (int i = 0; i < nn && of[k] < 0; i++)
            if (word[i] < 0 && v[3 * i + 2] != 2 && abs(v[3 * i] - lt[k]) <= 130 && (best < 0 || abs(v[3 * i] - lt[k]) < abs(v[3 * best] - lt[k])))
                best = i;
        if (best >= 0)
            word[best] = k, of[k] = best;
    }
    // each note's text: its lyric ("=x" joins the one before: that one gets "-"), "+" a note held on, "#" spoken
    char (*text)[72] = calloc((size_t)nn, sizeof(*text));
    int last_sung = -1;
    for (int i = 0; text && i < nn; i++) {
        int pitch = v[3 * i + 2];
        if (pitch == 2)
            continue;                   // (the join of a slide: the next note is where it goes)
        const char * l = word && of && word[i] >= 0 ? ls[word[i]] : NULL;
        if (l) {
            if (l[0] == '=') {
                if (last_sung >= 0 && strlen(text[last_sung]) < 70)
                    strcat(text[last_sung], "-");
                l++;
            }
            snprintf(text[i], sizeof(text[i]), "%s%s", l, pitch == 26 ? "#" : "");
            last_sung = i;
        } else
            snprintf(text[i], sizeof(text[i]), "+");
    }
    for (int i = 0; text && i < nn; i++) {
        int pitch = v[3 * i + 2];
        if (pitch == 2)
            continue;
        if (pitch == 26)
            pitch = last_pitch_at(v, i, nn);
        if (pitch < 36)
            pitch = 36;
        if (pitch > 84)
            pitch = 84;
        int32_t a = ms_tick(B, v[3 * i]), b = ms_tick(B, v[3 * i] + v[3 * i + 1]);
        mt_meta(t, a, 0x05, text[i]);
        mt_note(t, a, b, pitch);
    }
    // phrases: from each start to the next (the last to its last note), those with notes in them
    int np;
    int32_t * ph = song_ints(e, ne, low, "vocals_phrases", &np);
    int32_t end_ms = v[3 * (nn - 1)] + v[3 * (nn - 1) + 1];
    for (int i = 0; i + 1 < np; i += 2) {
        int32_t a = ph[i], b = i + 3 < np ? ph[i + 2] : end_ms + 1;
        bool has = false;
        for (int k = 0; k < nn && !has; k++)
            has = v[3 * k + 2] != 2 && v[3 * k] >= a && v[3 * k] < b;
        if (has)
            mt_note(t, ms_tick(B, a), ms_tick(B, b) - 1, 105);
    }
    free(ph);
    free(text);
    free(word);
    free(of);
    free(lt);
    free(ls);
    free(v);
    return true;
}

static void mt_raw(MTrack * t, int32_t tick, uint8_t type, const uint8_t * bytes, int n)
{
    mt_push(t, tick, 2, type, 0, NULL);
    MEv * e = &t->e[t->n - 1];
    e->text = calloc(1, 8);
    if (e->text)
        memcpy(e->text, bytes, (size_t)n);
}

// notes.mid for the song; parts: what it has (bits: 1 guitar, 2 bass, 4 drums, 8 vocals). preview: its first chorus
static bool write_song_mid(const char * path, const DEntry * e, int ne, const char * low, const QStrs * all,
                           const QStrs * songqs, int * parts, int32_t * preview, int32_t * last_ms)
{
    int nfb;
    int32_t * fb = song_ints(e, ne, low, "fretbars", &nfb);
    if (nfb < 2) {
        free(fb);
        return false;
    }
    // time signatures: [ms num den]
    char key[160];
    snprintf(key, sizeof(key), "%s_timesig", low);
    QV ts = zone_section(e, ne, qb(key));
    int nts = qv_count(ts);
    int32_t (*sig)[3] = calloc((size_t)(nts + 1), sizeof(*sig));
    int ns = 0;
    for (int i = 0; sig && i < nts; i++) {
        QV s = qv_at(ts, i);
        if (s.t != 0x0C || qv_count(s) < 3)
            continue;
        sig[ns][0] = (int32_t)qv_at(s, 0).v;
        sig[ns][1] = (int32_t)qv_at(s, 1).v;
        sig[ns][2] = (int32_t)qv_at(s, 2).v;
        if (sig[ns][1] > 0 && sig[ns][2] > 0)
            ns++;
    }
    Beats B = {fb, malloc(sizeof(int32_t) * (size_t)nfb), nfb};
    if (!B.tk) {
        free(fb);
        free(sig);
        return false;
    }
    B.tk[0] = 0;
    for (int i = 0; i + 1 < nfb; i++) {
        int den = 4;
        for (int k = 0; k < ns; k++)
            if (sig[k][0] <= fb[i] + 1)
                den = sig[k][2];
        int per = MRES * 4 / (den > 0 ? den : 4);
        B.tk[i + 1] = B.tk[i] + (per > 0 ? per : MRES);
    }
    // the tempo track: a tempo at each beat that moves, the signatures
    MTrack tt = {0};
    uint32_t last_us = 0;
    for (int i = 0; i + 1 < nfb; i++) {
        double ticks = B.tk[i + 1] - B.tk[i];
        uint32_t us = (uint32_t)((fb[i + 1] - fb[i]) * 1000.0 * MRES / ticks + 0.5);
        if (us < 60000)
            us = 60000;
        if (us != last_us) {
            uint8_t b[3] = {(uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us};
            mt_raw(&tt, B.tk[i], 0x51, b, 3);
            last_us = us;
        }
    }
    for (int k = 0; k < ns; k++) {
        int den = sig[k][2], lg = 0;
        while ((1 << lg) < den && lg < 6)
            lg++;
        uint8_t b[4] = {(uint8_t)sig[k][1], (uint8_t)lg, 24, 8};
        mt_raw(&tt, ms_tick(&B, sig[k][0]), 0x58, b, 4);
    }
    if (!ns) {
        uint8_t b[4] = {4, 2, 24, 8};
        mt_raw(&tt, 0, 0x58, b, 4);
    }
    // the sections: each marker's name ends in its text's key
    MTrack ev = {0};
    *preview = -1;
    snprintf(key, sizeof(key), "%s_guitar_markers", low);
    QV mk = zone_section(e, ne, qb(key));
    int nm = qv_count(mk);
    if (nm > 0) {
        uint32_t * want = calloc((size_t)nm, 4);
        int32_t * when = calloc((size_t)nm, 4);
        const char ** text = calloc((size_t)nm, sizeof(char *));
        for (int i = 0; want && when && text && i < nm; i++) {
            QV s = qv_at(mk, i);
            when[i] = (int32_t)qv_get(s, "time").v;
            QV m = qv_get(s, "marker");
            text[i] = qv_str(m);
            want[i] = qv_key(m);
        }
        const QStrs * tabs[2] = {songqs, all};
        for (int tb = 0; tb < 2 && want && when && text; tb++)
            for (int i = 0; i < tabs[tb]->n; i++) {
                char full[200];
                snprintf(full, sizeof(full), "%s_guitar_markers_text_%08x", low, tabs[tb]->s[i].tkey);
                uint32_t k = qb(full);
                for (int j = 0; j < nm; j++)
                    if (!text[j] && want[j] == k)
                        text[j] = tabs[tb]->s[i].text;
            }
        for (int i = 0; want && when && text && i < nm; i++) {
            if (!text[i] || !text[i][0] || text[i][0] == '_')
                continue;
            char t[120];
            snprintf(t, sizeof(t), "[section %s]", text[i]);
            mt_meta(&ev, ms_tick(&B, when[i]), 0x01, t);
            if (*preview < 0 && strncasecmp(text[i], "chorus", 6) == 0)
                *preview = when[i];
        }
        free(want);
        free(when);
        free(text);
    }
    MTrack gt = {0}, bt = {0}, dt = {0}, vt = {0};
    *parts = 0;
    *parts |= part_track(&gt, e, ne, low, "", &B) ? 1 : 0;
    *parts |= part_track(&bt, e, ne, low, "_rhythm", &B) ? 2 : 0;
    *parts |= drum_track(&dt, e, ne, low, &B) ? 4 : 0;
    *parts |= vocal_track(&vt, e, ne, low, songqs, &B) ? 8 : 0;
    // where it ends: the last note anywhere
    int32_t end = 0;
    MTrack * all_t[4] = {&gt, &bt, &dt, &vt};
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < all_t[k]->n; i++)
            end = all_t[k]->e[i].tick > end ? all_t[k]->e[i].tick : end;
    mt_meta(&ev, end + MRES * 4, 0x01, "[end]");
    *last_ms = fb[nfb - 1];
    MBuf m = {0};
    uint8_t hdr[14] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 6, MRES >> 8, MRES & 255};
    mb_put(&m, hdr, 14);
    mb_track(&m, NULL, &tt, NULL, 0);
    mb_track(&m, "EVENTS", &ev, NULL, 0);
    mb_track(&m, "PART GUITAR", &gt, NULL, 0);
    mb_track(&m, "PART BASS", &bt, NULL, 0);
    mb_track(&m, "PART DRUMS", &dt, NULL, 0);
    mb_track(&m, "PART VOCALS", &vt, NULL, 0);
    FILE * f = fopen(path, "wb");
    bool ok = f && m.b && fwrite(m.b, 1, m.n, f) == m.n;
    if (f && fclose(f))
        ok = false;
    free(m.b);
    free(fb);
    free(B.tk);
    free(sig);
    return ok && *parts;
}

// ------------------------------------------------------------------------------------------------- the audio
static uint8_t bitrev[256];

static void bitrev_init(void)
{
    for (int b = 0; b < 256; b++) {
        int r = 0;
        for (int k = 0; k < 8; k++)
            r |= ((b >> k) & 1) << (7 - k);
        bitrev[b] = (uint8_t)r;
    }
}

// the file's key: the shortest the header's known bytes agree on ("FSB4", one sample, version 4, zeros, its name)
static int fsb_key(const uint8_t * h, uint8_t key[32])
{
    static const char name[] = "multichannel sound";
    int pos[64], val[64], nk = 0;
    for (int i = 0; i < 4; i++)
        pos[nk] = i, val[nk++] = "FSB4"[i];
    static const uint8_t one[4] = {1, 0, 0, 0}, ver[4] = {0, 0, 4, 0};
    for (int i = 0; i < 4; i++)
        pos[nk] = 4 + i, val[nk++] = one[i];
    for (int i = 0; i < 4; i++)
        pos[nk] = 16 + i, val[nk++] = ver[i];
    for (int i = 0; i < 8; i++)
        pos[nk] = 24 + i, val[nk++] = 0;
    for (int i = 0; i < 30; i++)
        pos[nk] = 50 + i, val[nk++] = i < (int)sizeof(name) - 1 ? name[i] : 0;
    for (int L = 1; L <= 32; L++) {
        bool set[32] = {0}, ok = true;
        for (int i = 0; i < nk && ok; i++) {
            uint8_t k = (uint8_t)(bitrev[h[pos[i]]] ^ val[i]);
            int r = pos[i] % L;
            if (set[r] && key[r] != k)
                ok = false;
            key[r] = k;
            set[r] = true;
        }
        for (int r = 0; r < L && ok; r++)
            ok = set[r];
        if (ok)
            return L;
    }
    return 0;
}

typedef struct {
    float env;
} Lim;

enum { ST_DRUMS, ST_GUITAR, ST_BASS, ST_VOCALS, ST_CROWD, ST_SONG, ST_COUNT };
static const char * const stem_file[ST_COUNT] = {"drums", "guitar", "bass", "vocals", "crowd", "song"};

typedef struct {
    void * out[ST_COUNT];
    Lim lim[ST_COUNT];
    float peak[ST_COUNT];
    float gain;
    int8_t pair_stem[8];        // the file being decoded: each stereo pair's stem (-1 none)
} SongAudio;

static void song_sink(void * ctx, const float * const * ch, int nch, int n)
{
    SongAudio * A = ctx;
    for (int s = 0; s < ST_COUNT; s++) {
        bool any = false;
        for (int p = 0; p * 2 < nch; p++)
            any |= A->pair_stem[p] == s;
        if (!any || !A->out[s])
            continue;
        Lim * m = &A->lim[s];
        for (int i = 0; i < n; i++) {
            float l = 0, r = 0;
            for (int p = 0; p * 2 < nch; p++)
                if (A->pair_stem[p] == s) {
                    l += ch[2 * p][i];
                    r += ch[2 * p + 1 < nch ? 2 * p + 1 : 2 * p][i];
                }
            l *= A->gain;
            r *= A->gain;
            // the kit's four pairs together can pass full scale: pulled under, back over a few tenths of a second
            float pk = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
            m->env = pk > m->env ? pk : m->env * 0.99995f;
            float g = m->env > 32000.f ? 32000.f / m->env : 1.f;
            A->peak[s] = pk > A->peak[s] ? pk : A->peak[s];
            shrink_out_push(A->out[s], (int)(l * g), (int)(r * g));
        }
    }
}

// one .fsb.xen through the decoder into its stems. false: not there or not an FSB
static bool fsb_decode(Disc * d, const char * path, SongAudio * A, int64_t * samples)
{
    uint32_t sec, size;
    if (!disc_locate(d, path, &sec, &size) || size < 4096)
        return false;
    int64_t base = d->base + (int64_t)sec * 2048;
    enum { CH = 256 * 1024 };
    uint8_t * buf = malloc(CH);
    if (!buf)
        return false;
    uint8_t key[32];
    int L = rd(d, base, buf, 4096) ? fsb_key(buf, key) : 0;
    if (!L) {
        free(buf);
        return false;
    }
    for (int i = 0; i < 4096; i++)
        buf[i] = bitrev[buf[i]] ^ key[i % L];
    if (memcmp(buf, "FSB4", 4)) {
        free(buf);
        return false;
    }
    uint32_t shdr = le32(buf + 8), dsize = le32(buf + 12);
    uint32_t nsamp = le32(buf + 80), rate = le32(buf + 100);
    int nch = buf[110] | buf[111] << 8;
    uint32_t at = 48 + shdr;
    if (nch < 1 || nch > 16 || (uint64_t)at + dsize > size) {
        free(buf);
        return false;
    }
    Xma * x = xma_open(nch, (int)rate, song_sink, A);
    if (!x) {
        free(buf);
        return false;
    }
    bool ok = true;
    for (uint32_t p = 0; p < dsize && ok && !songs_stop; p += CH) {
        uint32_t n = dsize - p < CH ? dsize - p : CH;
        n &= ~2047u;
        if (!n)
            break;
        uint32_t off = at + p;
        ok = rd(d, base + off, buf, n);
        for (uint32_t i = 0; ok && i < n; i++)
            buf[i] = bitrev[buf[i]] ^ key[(off + i) % (uint32_t)L];
        if (ok)
            xma_feed(x, buf, (int)n);
        shrink_wait();          // (a song being played comes first)
    }
    xma_finish(x, nsamp);
    xma_close(x);
    free(buf);
    if (nsamp > *samples)
        *samples = nsamp;
    return ok && !songs_stop;
}

// ------------------------------------------------------------------------------------------------- a whole song
static const char * genre_name(uint32_t k)
{
    static const char * const g[] = {"Rock", "Punk", "Classic Rock", "Metal", "Heavy Metal", "Alternative", "Pop Rock",
                                     "Pop", "Glam Rock", "Grunge", "Hard Rock", "Indie Rock", "Modern Rock", "Progressive Rock",
                                     "Prog Rock", "Southern Rock", "Speed Metal", "Black Metal", "New Wave", "Blues Rock",
                                     "Country Rock", "Funk", "R&B", "Hip Hop", "Ska Punk", "Goth", "Industrial", "Jazz",
                                     "Blues", "Emo", "Nu Metal", "Death Metal", "Pop Punk", "Other"};
    for (size_t i = 0; i < sizeof(g) / sizeof(g[0]); i++)
        if (qb(g[i]) == k)
            return g[i];
    return "Rock";
}

#ifndef __vita__
// tests (GHV_ANIMDUMP): a song's band animation structs, as World Tour has them, printed
static const char * anim_name(uint32_t k)
{
    static const char * const w[] = {"guitar", "bass", "drum", "vocals", "pak", "anim_set", "finger_anims", "fret_anims",
        "strum_anims", "facial_anims", "stance_a", "stance_b", "idle", "good", "normal", "bad", "slow", "med", "fast",
        "drum_anims", "anims", "car_male_anim_struct", "car_female_anim_struct", "singer", "vocalist", "guitarist",
        "bassist", "drummer", "intro", "win", "lose", "loops", "tempo", NULL};
    for (int i = 0; w[i]; i++)
        if (qb(w[i]) == k)
            return w[i];
    return NULL;
}
static void anim_dump(QV v, int depth, const QStrs * qs1, const QStrs * qs2)
{
    if (depth > 8)
        return;
    if (v.t == 0x0A) {
        uint32_t it = 0, k;
        QV m;
        while (qv_member(v, &it, &k, &m)) {
            const char * n = anim_name(k);
            fprintf(stderr, "%*s%s%s%08x:", depth * 2, "", n ? n : "", n ? "/" : "", k);
            if (m.t == 0x0A || m.t == 0x0C) {
                fprintf(stderr, "\n");
                anim_dump(m, depth + 1, qs1, qs2);
            } else
                anim_dump(m, -100, qs1, qs2);
        }
    } else if (v.t == 0x0C) {
        int n = qv_count(v);
        for (int i = 0; i < n; i++) {
            fprintf(stderr, "%*s[%d]", (depth < 0 ? 0 : depth) * 2, "", i);
            QV x = qv_at(v, i);
            if (x.t == 0x0A || x.t == 0x0C) {
                fprintf(stderr, "\n");
                anim_dump(x, depth + 1, qs1, qs2);
            } else
                anim_dump(x, -100, qs1, qs2);
        }
    } else {
        const char * str = qv_str(v);
        const char * nm = anim_name(v.v);
        const char * q = qs_by_key(qs1, v.v);
        if (!q)
            q = qs_by_key(qs2, v.v);
        fprintf(stderr, " t%02x %08x %s%s\n", v.t, v.v, str ? str : nm ? nm : "", q ? q : "");
    }
}
#endif

// a song's words again: from its chart on the disc, into the folder it's in. (Not its audio: that's minutes for them all, this a few seconds)
static bool song_words(Disc * d, const char * low, const QStrs * all, const char * folder)
{
    char path[700], stage[600];
    struct stat st;
    snprintf(path, sizeof(path), "%s/vocals.vhv", folder);
    if (stat(path, &st) != 0)
        return false;                   // (nobody sings in it)
    snprintf(path, sizeof(path), "DATA/COMPRESSED/SONGS/%s_song.pak.xen", low);
    uint32_t size = 0;
    uint8_t * pak = disc_unpacked(d, path, &size);
    if (!pak)
        return false;
    snprintf(stage, sizeof(stage), "%sdisc/songsrc/%s", plat_data_dir(), low);
    dl_remove_tree(stage);
    dl_mkdirs(stage);
    enum { MAXE = 512 };
    DEntry * e = malloc(MAXE * sizeof(DEntry));
    int ne = e ? pak_entries(pak, size, e, MAXE) : 0, parts = 0;
    int32_t preview = -1, last_ms = 0;
    QStrs songqs = {0};
    for (int i = 0; i < ne; i++)
        if (e[i].type == qb(".qs"))
            qs_read(&songqs, e[i].data, e[i].size);
    snprintf(path, sizeof(path), "%s/notes.mid", stage);
    const bool ok = write_song_mid(path, e, ne, low, all, &songqs, &parts, &preview, &last_ms) && songconv_words(stage, folder);
    free(songqs.s);
    free(e);
    free(pak);
    dl_remove_tree(stage);
    return ok;
}

static bool make_song(Disc * d, const char * low, const char * name, const char * title, const char * artist,
                      const char * year, const char * genre, float vol, const QStrs * all, char * out, size_t out_size)
{
    char path[700], stage[600];
    snprintf(stage, sizeof(stage), "%sdisc/songsrc/%s", plat_data_dir(), low);
    dl_remove_tree(stage);
    dl_mkdirs(stage);
    snprintf(path, sizeof(path), "DATA/COMPRESSED/SONGS/%s_song.pak.xen", low);
    uint32_t size = 0;
    uint8_t * pak = disc_unpacked(d, path, &size);
    if (!pak)
        return false;
    enum { MAXE = 512 };
    DEntry * e = malloc(MAXE * sizeof(DEntry));
    int ne = e ? pak_entries(pak, size, e, MAXE) : 0;
    QStrs songqs = {0};
    uint32_t tqs = qb(".qs");
    for (int i = 0; i < ne; i++)
        if (e[i].type == tqs)
            qs_read(&songqs, e[i].data, e[i].size);
    int parts = 0;
    int32_t preview = -1, last_ms = 0;
#ifndef __vita__
    if (getenv("GHV_ANIMDUMP")) {
        static const char * const sx[] = {"car_male_anim_struct_%s", "car_female_anim_struct_%s"};
        for (int k = 0; k < 2; k++) {
            char key[128];
            snprintf(key, sizeof(key), sx[k], low);
            QV st = zone_section(e, ne, qb(key));
            fprintf(stderr, "== %s (t%02x)\n", key, st.t);
            anim_dump(st, 1, &songqs, all);
        }
        free(songqs.s);
        free(e);
        free(pak);
        dl_remove_tree(stage);
        return false;
    }
#endif
    snprintf(path, sizeof(path), "%s/notes.mid", stage);
    bool ok = write_song_mid(path, e, ne, low, all, &songqs, &parts, &preview, &last_ms);
    free(songqs.s);
    free(e);
    free(pak);
    if (!ok) {
        plat_log("disc songs: %s: no chart", low);
        dl_remove_tree(stage);
        return false;
    }
    // the audio, a file at a time
    SongAudio A;
    memset(&A, 0, sizeof(A));
    A.gain = 32768.f * powf(10.f, vol / 20.f);
    for (int s = 0; s < ST_COUNT; s++) {
        snprintf(path, sizeof(path), "%s/%s.opus", stage, stem_file[s]);
        A.out[s] = shrink_out_open(path, s == ST_SONG ? 96000 : 64000);
        ok &= A.out[s] != NULL;
    }
    static const int8_t map[3][8] = {{ST_DRUMS, ST_DRUMS, ST_DRUMS, ST_DRUMS, ST_DRUMS, ST_DRUMS, ST_DRUMS, ST_DRUMS},
                                     {ST_GUITAR, ST_BASS, ST_VOCALS, -1, -1, -1, -1, -1},
                                     {ST_CROWD, ST_SONG, -1, -1, -1, -1, -1, -1}};
    int64_t samples = 0;
    int files = 0;
    for (int f = 0; f < 3 && ok; f++) {
        memcpy(A.pair_stem, map[f], 8);
        snprintf(path, sizeof(path), "DATA/MUSIC/%s_%d.fsb.xen", name, f + 1);
        files += fsb_decode(d, path, &A, &samples);
        if (songs_stop)
            ok = false;
    }
    for (int s = 0; s < ST_COUNT; s++) {
        bool good = A.out[s] && shrink_out_close(A.out[s]);
        snprintf(path, sizeof(path), "%s/%s.opus", stage, stem_file[s]);
        // a stem with nothing in it (no singer, no crowd) isn't kept
        if (!good || A.peak[s] < 40.f)
            remove(path);
    }
    if (!ok || !files) {
        plat_log("disc songs: %s: no audio", low);
        dl_remove_tree(stage);
        return false;
    }
    int64_t ms = samples * 1000 / 48000;
    snprintf(path, sizeof(path), "%s/song.ini", stage);
    FILE * f = fopen(path, "w");
    if (!f) {
        dl_remove_tree(stage);
        return false;
    }
    fprintf(f, "[song]\nname = %s\nartist = %s\n", title, artist);
    if (year[0])
        fprintf(f, "year = %s\n", year);
    fprintf(f, "genre = %s\ncharter = Neversoft\nfive_lane_drums = True\nsong_length = %lld\n", genre, (long long)ms);
    fprintf(f, "preview_start_time = %d\n", preview >= 0 ? preview : (int)(ms / 3));
    if (!(parts & 8))
        fprintf(f, "instrumental = 1\n");
    fclose(f);
    char src_id[96], err[200];
    snprintf(src_id, sizeof(src_id), "ghwt:%s", low);
#ifndef __vita__
    if (getenv("GHV_KEEPMID")) {
        char keep[700];
        snprintf(keep, sizeof(keep), "%s/notes.mid", stage);
        snprintf(path, sizeof(path), "%s.%s.mid", getenv("GHV_KEEPMID"), low);
        FILE * a = fopen(keep, "rb"), * b = fopen(path, "wb");
        int ch;
        while (a && b && (ch = fgetc(a)) != EOF)
            fputc(ch, b);
        if (a) fclose(a);
        if (b) fclose(b);
    }
#endif
    ConvOptions opt = {src_id, false, true};
    snprintf(path, sizeof(path), "%ssongs", plat_data_dir());
    dl_mkdirs(path);
    ok = songconv_install(stage, path, &opt, out, out_size, err, sizeof(err));
    if (!ok)
        plat_log("disc songs: %s: %s", low, err);
    dl_remove_tree(stage);
    return ok;
}

// ---------------------------------------------------------------------------------------- the worker, the list
static void done_path(char * p, size_t n)
{
    snprintf(p, n, "%sdisc/songs.txt", plat_data_dir());
}

// those in the library when it began (the list of what's made can be lost; the songs are there)
enum { HAVE_MOST = 1024 };
static struct { char name[48]; char * folder; } have_[HAVE_MOST];
static int have_n_;

void disc_songs_have(const char * name, const char * folder)
{
    if (songs_running || !name || !*name)
        return;
    for (int i = 0; i < have_n_; i++)
        if (!strcmp(have_[i].name, name) && have_[i].folder && !strcmp(have_[i].folder, folder))
            return;                     // (told of twice: an import begun again)
    if (have_n_ < HAVE_MOST) {
        snprintf(have_[have_n_].name, sizeof(have_[0].name), "%s", name);
        have_[have_n_++].folder = strdup(folder);
    }
}

static bool song_there(const char * low)
{
    for (int i = 0; i < have_n_; i++)
        if (!strcmp(have_[i].name, low))
            return true;
    return false;
}

static bool song_done(const char * low)
{
    char p[600], line[200];
    done_path(p, sizeof(p));
    FILE * f = fopen(p, "r");
    bool done = false;
    while (f && !done && fgets(line, sizeof(line), f)) {
        char * t = strchr(line, '\t');
        if (!t)
            continue;
        *t = 0;
        done = !strcmp(line, low) && atoi(t + 1) == DISC_SONGS_VER;
    }
    if (f)
        fclose(f);
    return done;
}

// every one of an image's songs made: which image (its size and its date), so nothing of it has to be read again at the next start
static void whole_path(char * p, size_t n)
{
    snprintf(p, n, "%sdisc/songs_whole.txt", plat_data_dir());
}

static bool whole_is(const char * iso, bool set)
{
    char p[600];
    struct stat st;
    long long size = 0, when = 0;
    int ver = 0;
    whole_path(p, sizeof(p));
    if (stat(iso, &st) != 0)
        return false;
    FILE * f = fopen(p, set ? "w" : "r");
    if (!f)
        return false;
    bool ok = true;
    if (set)
        fprintf(f, "%lld %lld %d\n", (long long)st.st_size, (long long)st.st_mtime, DISC_SONGS_VER);
    else
        ok = fscanf(f, "%lld %lld %d", &size, &when, &ver) == 3 && size == (long long)st.st_size && when == (long long)st.st_mtime && ver == DISC_SONGS_VER;
    fclose(f);
    return ok;
}

// The words of the songs made by an older build have been gone over (2: each with its own note, a few milliseconds off or not)
enum { DISC_WORDS_VER = 2 };
static bool words_are(bool set)
{
    char p[600];
    int ver = 0;
    snprintf(p, sizeof(p), "%sdisc/words.txt", plat_data_dir());
    FILE * f = fopen(p, set ? "w" : "r");
    if (!f)
        return false;
    if (set)
        fprintf(f, "%d\n", DISC_WORDS_VER);
    else if (fscanf(f, "%d", &ver) != 1)
        ver = 0;
    fclose(f);
    return set || ver == DISC_WORDS_VER;
}

static void song_mark(const char * low)
{
    char p[600];
    done_path(p, sizeof(p));
    FILE * f = fopen(p, "a");
    if (f) {
        fprintf(f, "%s\t%d\n", low, DISC_SONGS_VER);
        fclose(f);
    }
}

// An unpacked PC install's extra song paks: mods put the downloaded songs in DATA/ as a<Name>_song.pak.xen, with
// their audio in DATA/MUSIC. The songlist does not mention them, so find them by name and keep the ones with a full
// three-file stem set. (Chart-only paks are left alone: there is nothing to play.)
static bool disc_dir_has(const Disc * d, const char * sub, const char * want)
{
    char dir[1200];
    snprintf(dir, sizeof(dir), "%s/%s", d->dir, sub);
    DIR * dp = opendir(dir);
    if (!dp)
        return false;
    bool found = false;
    struct dirent * de;
    while (!found && (de = readdir(dp))) {
        if (strcasecmp(de->d_name, want) == 0)
            found = true;
    }
    closedir(dp);
    return found;
}

static bool disc_dlc_audio(const Disc * d, const char * name)
{
    char f[300];
    for (int i = 1; i <= 3; i++) {
        snprintf(f, sizeof(f), "%s_%d.fsb.xen", name, i);
        if (!disc_dir_has(d, "DATA/MUSIC", f))
            return false;
    }
    return true;
}

static int songs_worker(void * arg)
{
    (void)arg;
    bitrev_init();
    Disc d;
    if (!disc_open(&d, songs_iso) || !qbank_load(&d)) {
        disc_close(&d);
        songs_running = false;
        return 0;
    }
    QStrs all = {0};
    uint32_t n = 0;
    uint8_t * q = disc_unpacked(&d, "DATA/COMPRESSED/PAK/qs.pak.xen", &n);
    if (q)
        qs_read(&all, q, n);
    free(q);
    // The disc's songs and the downloaded ones (the PC all-in-one's DLC paks): one key each, the second list's
    // duplicates skipped. The props live under permanent_songlist_props on a plain disc, and under the download
    // list's own on a mod, so every table is tried
    static const char * const list_names[2] = {"gh_songlist", "download_songlist"};
    static const char * const prop_names[4] = {"permanent_songlist_props", "download_songlist_props",
                                               "gh_songlist_props", "songlist_props"};
    uint32_t keys[1024];
    int ns = 0;
    for (int l = 0; l < 2; l++) {
        QV list = qv_section(qb(list_names[l]));
        int n = qv_count(list);
        for (int i = 0; i < n && ns < (int)(sizeof(keys) / sizeof(keys[0])); i++) {
            uint32_t k = qv_key(qv_at(list, i));
            bool dup = false;
            for (int j = 0; j < ns && !dup; j++)
                dup = keys[j] == k;
            if (!dup)
                keys[ns++] = k;
        }
    }
    #define SONG_PROPS(k, s) do { \
        (s) = (QV){0}; \
        for (int pn_ = 0; pn_ < 4 && !(s).t; pn_++) { \
            QV props_ = qv_section(qb(prop_names[pn_])); \
            uint32_t it_ = 0, mk_; QV v_; \
            while (qv_member(props_, &it_, &mk_, &v_)) \
                if (mk_ == (k)) { (s) = v_; break; } \
        } \
    } while (0)
    // (an image all of whose songs were made once: only here for the words. One deleted since stays deleted)
    const bool whole = whole_is(songs_iso, false);
    if (!words_are(false)) {
        int others = 0;
        const int64_t from = plat_now_us();
        for (int i = 0; i < have_n_ && !songs_stop; i++) {
            shrink_wait();
            others += have_[i].folder && song_words(&d, have_[i].name, &all, have_[i].folder);
        }
        plat_log("disc songs: the words of %d of %d put right, %d ms", others, have_n_, (int)((plat_now_us() - from) / 1000));
        if (!songs_stop)
            words_are(true);
    }
    int left = 0;
    for (int i = 0; i < ns; i++) {
        char low[64];
        QV s;
        SONG_PROPS(keys[i], s);
        const char * nm = qv_str(qv_get(s, "name"));
        if (!nm)
            continue;
        int j = 0;
        for (; nm[j] && j < 63; j++)
            low[j] = (char)tolower((unsigned char)nm[j]);
        low[j] = 0;
        if (song_done(low))
            continue;
        if (song_there(low))
            song_mark(low);                         // (it's in the library: made, whatever the list says)
        else
            left += strncmp(low, "tut_", 4) && !strstr(low, "debug") && !strstr(low, "test");
    }
    songs_all_n = whole ? 0 : left;
    songs_done_n = 0;
    int made = 0;
    for (int i = 0; i < ns && !songs_stop && !whole; i++) {
        uint32_t k = keys[i];
        QV s;
        SONG_PROPS(k, s);
        const char * nm = qv_str(qv_get(s, "name"));
        if (!nm)
            continue;
        char low[64];
        int j = 0;
        for (; nm[j] && j < 63; j++)
            low[j] = (char)tolower((unsigned char)nm[j]);
        low[j] = 0;
        if (song_done(low))
            continue;
        // the tutorials' lessons and the studio's test songs aren't songs
        if (!strncmp(low, "tut_", 4) || strstr(low, "debug") || strstr(low, "test"))
            continue;
#ifndef __vita__
        if (getenv("GHV_SONGS_ONLY") && !strstr(getenv("GHV_SONGS_ONLY"), low))
            continue;                   // tests: only these
#endif
        char title_b[64] = "", artist_b[64] = "";
        const char * tc = qs_cased(&all, qs_by_key(&all, qv_key(qv_get(s, "title"))));
        if (tc)
            snprintf(title_b, sizeof(title_b), "%s", tc);
        const char * ac = qs_cased(&all, qs_by_key(&all, qv_key(qv_get(s, "artist"))));
        if (ac)
            snprintf(artist_b, sizeof(artist_b), "%s", ac);
        const char * title = title_b[0] ? title_b : NULL, * artist = artist_b[0] ? artist_b : NULL;
        const char * yr = qs_by_key(&all, qv_key(qv_get(s, "year")));
        char year[8] = "";
        for (int c = 0, y = 0; yr && yr[c] && y < 4; c++)
            if (yr[c] >= '0' && yr[c] <= '9')
                year[y++] = yr[c], year[y] = 0;
        snprintf(songs_status, sizeof(songs_status), "%s", title ? title : nm);
        shrink_wait();
        char out[400];
        if (make_song(&d, low, nm, title ? title : nm, artist ? artist : "Unknown Artist", year,
                      genre_name(qv_key(qv_get(s, "genre"))), qv_num(qv_get(s, "overall_song_volume"), 0), &all, out,
                      sizeof(out))) {
            song_mark(low);
            made++;
            int nx = (songs_qtail + 1) % 16;
            while (nx == songs_qhead && !songs_stop)
                plat_sleep_us(200000);              // (the main thread takes them)
            snprintf(songs_queue[songs_qtail], sizeof(songs_queue[0]), "%s", out);
            songs_qtail = nx;
        } else if (!songs_stop)
            song_mark(low);                         // (one that can't be made isn't tried at every start)
        songs_done_n++;
    }
    // the downloaded paks an unpacked PC mod brought (not in any songlist)
    if (d.dir[0] && !songs_stop && !whole) {
        static const char * const sub[2] = {"DATA", "DATA/COMPRESSED/SONGS"};
        static const struct { const char * low, * title, * artist; } known[] = {
            {"dlc1123", "Gives You Hell", "The All-American Rejects"},
            {"dlc1212", "Afterlife", "Avenged Sevenfold"},
            {"lettereberockl", "Letterbomb", "Green Day"},
            {"llama", "Llama", "Phish"},
            {"oyemiamor", "Oye Mi Amor", "Mana"},
            {"rehab", "Rehab", "Amy Winehouse"},
            {"roundabout", "Roundabout", "Yes"},
        };
        for (int s = 0; s < 2 && !songs_stop; s++) {
            char dd[1200];
            snprintf(dd, sizeof(dd), "%s/%s", d.dir, sub[s]);
            DIR * dp = opendir(dd);
            if (!dp)
                continue;
            struct dirent * de;
            while (!songs_stop && (de = readdir(dp))) {
                size_t ln = strlen(de->d_name);
                if (ln < 15 || strcasecmp(de->d_name + ln - 13, "_song.pak.xen"))
                    continue;
                char name[128];
                size_t nn = ln - 13;
                if (nn >= sizeof(name))
                    nn = sizeof(name) - 1;
                memcpy(name, de->d_name, nn);
                name[nn] = 0;
                // the mod's a<Name>_song.pak.xen prefix
                if (s == 0 && name[0] == 'a' && name[1] >= 'A' && name[1] <= 'Z')
                    memmove(name, name + 1, strlen(name));
                char low[128];
                size_t j = 0;
                for (; name[j] && j < sizeof(low) - 1; j++)
                    low[j] = (char)tolower((unsigned char)name[j]);
                low[j] = 0;
                if (song_there(low) && !song_done(low))
                    song_mark(low);
                if (!strncmp(low, "tut_", 4) || strstr(low, "debug") || strstr(low, "test") || song_done(low))
                    continue;
                if (!disc_dlc_audio(&d, name))
                    continue;
                const char * title = name, * artist = "Unknown Artist";
                for (int k = 0; k < (int)(sizeof(known) / sizeof(known[0])); k++)
                    if (!strcmp(low, known[k].low)) {
                        title = known[k].title;
                        artist = known[k].artist;
                        break;
                    }
                songs_all_n++;
                snprintf(songs_status, sizeof(songs_status), "%s", title);
                shrink_wait();
                char out[400];
                if (make_song(&d, low, name, title, artist, "", "Downloaded", 0, &all, out, sizeof(out))) {
                    song_mark(low);
                    made++;
                    int nx = (songs_qtail + 1) % 16;
                    while (nx == songs_qhead && !songs_stop)
                        plat_sleep_us(200000);
                    snprintf(songs_queue[songs_qtail], sizeof(songs_queue[0]), "%s", out);
                    songs_qtail = nx;
                } else if (!songs_stop)
                    song_mark(low);
                songs_done_n++;
            }
            closedir(dp);
        }
    }
    plat_log("disc songs: %d made, %d were here", made, have_n_);
    if (!songs_stop)
        whole_is(songs_iso, true);
    free(all.s);
    qbank_free();
    disc_close(&d);
    songs_status[0] = 0;
    songs_running = false;
    return 0;
}

void disc_songs_start(const char * iso)
{
    if (songs_running || (whole_is(iso, false) && words_are(false)))
        return;
    snprintf(songs_iso, sizeof(songs_iso), "%s", iso);
    songs_stop = false;
    songs_running = true;
    plat_thread("disc_songs", songs_worker, NULL, PLAT_BACKGROUND);
}

void disc_songs_stop(void)
{
    songs_stop = true;
    // its pause while a song plays let go of (else a quit mid-song waited on it for ever), and never more than 5 s
    shrink_release(true);
    for (int i = 0; i < 100 && songs_running; i++)
        plat_sleep_us(50000);
    shrink_release(false);
}

bool disc_songs_take(char * folder, int size)
{
    if (songs_qhead == songs_qtail)
        return false;
    snprintf(folder, (size_t)size, "%s", songs_queue[songs_qhead]);
    songs_qhead = (songs_qhead + 1) % 16;
    return true;
}

bool disc_songs_status(char * out, int size)
{
    if (!songs_running || !songs_all_n)
        return false;
    snprintf(out, (size_t)size, "World Tour songs %d / %d: %s", songs_done_n + 1, songs_all_n, songs_status);
    return true;
}

bool disc_songs_any(void)
{
    char p[600];
    done_path(p, sizeof(p));
    struct stat st;
    return stat(p, &st) == 0 && st.st_size > 0;
}
