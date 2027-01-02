#include <math.h>
#include <stdint.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lang.h"
#include "audio.h"
#include "font.h"
#include "gfx.h"
#include "plat.h"
#include "res.h"
#include "vocals.h"

#define LYRIC 24.0f             // the size the lyric widths are measured at
#define WINDOW 1024             // 64 ms of 16 kHz: two periods of the lowest voice
#define GRAIN 512
#define RATE 16000
// the pitch is looked for at half that: a voice needs no more, and it's four times less work
#define PITCH_RATE 8000
#define TAU_MIN 7               // 1140 Hz
#define TAU_MAX 160             // 50 Hz

typedef struct {
    int t, len;                 // ms
    int pitch;                  // MIDI, 0: spoken, any voice counts
    bool hyphen;                // the next syllable joins this one
    bool perc;                  // no lyric at all: the line's clap, any noise plays it
    char text[28];              // with the space after it
    float w;                    // its width at LYRIC, measured once
} VNote;

typedef struct {
    int start, end;             // ms
    int first, count;           // notes
    int low, high;              // their pitches
    float w;                    // the lyric line's width at LYRIC
} VPhrase;

static struct {
    VNote * notes;
    VPhrase * phrases;
    int note_count, phrase_count;
    int cur;                    // the phrase being sung
    float sung, total;          // of it, seconds
    double last_t;
    float tolerance;
    float need;                 // how much of a phrase has to be in tune for full marks
    double base;
    float * marks;              // how each note went, 0..1
    float shown;                // the arrow's pitch on screen
    volatile float mic_pitch;   // MIDI, -1 nothing sung
    volatile float mic_level;   // how loud the room is, for the claps
    volatile int target;        // autoplay's: what its voice sings
    volatile bool run, running, mic_ok, autoplay;
    bool sung_now;              // a note is being sung right, this frame (singing starts Star Power with it)
    bool use_fed;               // judged on what the game handed over this frame (vox_feed), not the mic's latest
    float fed_pitch, fed_level;
} V;

// the singing kept for the replay: the mic's grains where the song was when they were heard (outside V: it outlives
// the vocals)
#define REC_LATENCY 0.06        // what the mic hears now was sung this long ago
static struct {
    int16_t * pcm;
    int16_t * ref;              // what the speakers played meanwhile (the mixer writes it): the echo canceller's
    int cap, hi;                // samples allocated, written up to
    int at;                     // where the next grain goes
    double t0;                  // the song's time of pcm[0]
    volatile bool on;
} rec;
static volatile bool feeding;   // a replay: no microphone, the pitch comes from it

float vox_pitch(const short * in, int n)
{
    static float d[TAU_MAX + 2];
    static short half[WINDOW / 2];
    n = n / 2 > WINDOW / 2 ? WINDOW / 2 : n / 2;
    double energy = 0;
    for (int i = 0; i < n; i++) {
        half[i] = (short)((in[i * 2] + in[i * 2 + 1]) / 2);
        energy += (double)half[i] * half[i];
    }
    const short * s = half;
    int w = n - TAU_MAX - 1;
    V.mic_level = sqrtf(energy / n);
    if (w < 64 || V.mic_level < 160)
        return -1;
    // YIN: the difference of the signal with itself, normalised by its running mean
    float sum = 0, best = 0;
    int tau = -1;
    d[0] = 1;
    for (int t = 1; t <= TAU_MAX; t++) {
        int64_t diff = 0;
        for (int i = 0; i < w; i++) {
            int x = (s[i] - s[i + t]) >> 2;
            diff += x * x;
        }
        sum += (float)diff;
        d[t] = sum > 0 ? (float)diff * t / sum : 1;
    }
    for (int t = TAU_MIN; t < TAU_MAX; t++)
        if (d[t] < 0.18f) {
            while (t + 1 < TAU_MAX && d[t + 1] < d[t])
                t++;
            tau = t;
            break;
        }
    if (tau < 0)
        return -1;
    float a = d[tau - 1], b = d[tau], c = d[tau + 1], den = a - 2 * b + c;
    best = tau + (den > 0 ? (a - c) / (2 * den) : 0);
    return 69 + 12 * log2f((float)PITCH_RATE / best / 440);
}

// the mic's state between steps (one run of the loop below: a grain heard and its pitch found)
static struct {
    short win[WINDOW];
    float phase;
    int port, runs, worst_us;
    int64_t total_us;
    bool tried;
} M = {.port = -1};

static void mic_reset(void)
{
    memset(&M, 0, sizeof(M));
    M.port = -1;
}

// one grain: false when there was none to take (the thread waits a little; the browser's frame goes on)
static bool mic_step(void)
{
    short grain[GRAIN];
    int port = M.port;
    {
        if (!V.autoplay && !feeding && !M.tried) {
            M.tried = true;
            port = M.port = plat_mic_open(GRAIN, RATE);
            V.mic_ok = port >= 0;
            if (port < 0)
                plat_log("vocals: no microphone");
        }
        if (V.autoplay) {
            // a voice: the note with its overtones
            float hz = V.target > 0 ? 440 * powf(2, (V.target - 69) / 12.0f) : 0;
            for (int i = 0; i < GRAIN; i++) {
                M.phase += hz / RATE;
                M.phase -= floorf(M.phase);
                float p = M.phase * 6.2831853f;
                grain[i] = hz > 0 ? (short)(9000 * sinf(p) + 3500 * sinf(2 * p) + 1500 * sinf(3 * p)) : 0;
            }
#ifndef __EMSCRIPTEN__
            plat_sleep_us(GRAIN * 1000000 / RATE);
#endif
        } else if (port >= 0 && !feeding) {
            plat_mic_read(port, grain);
            if (rec.on && rec.pcm) {
                // kept where the song was, one grain after the other; back in step if the two drift apart
                double now = audio_song_clock();
                if (now > -1e8) {
                    int want = (int)((now - REC_LATENCY - rec.t0) * RATE) - GRAIN;
                    if (rec.at < 0 || abs(want - rec.at) > RATE / 10)
                        rec.at = want;
                    if (rec.at >= 0 && rec.at + GRAIN <= rec.cap) {
                        memcpy(rec.pcm + rec.at, grain, sizeof(grain));
                        rec.at += GRAIN;
                        if (rec.at > rec.hi)
                            rec.hi = rec.at;
                    }
                }
            }
        } else
            return false;
        memmove(M.win, M.win + GRAIN, (WINDOW - GRAIN) * sizeof(short));
        memcpy(M.win + WINDOW - GRAIN, grain, sizeof(grain));
        int64_t t0 = plat_now_us();
        V.mic_pitch = vox_pitch(M.win, WINDOW);
        int us = (int)(plat_now_us() - t0);
        M.total_us += us;
        M.worst_us = us > M.worst_us ? us : M.worst_us;
        M.runs++;
    }
    return true;
}

static void mic_end(void)
{
    if (M.runs)
        plat_log("vocals: pitch avg %.2f ms, slowest %.2f ms of 32 ms, %d runs", M.total_us / 1000.0 / M.runs,
                 M.worst_us / 1000.0, M.runs);
    if (M.port >= 0)
        plat_mic_close(M.port);
    M.port = -1;
    V.mic_pitch = -1;
    V.running = false;
}

static int mic_thread(void * arg)
{
    (void)arg;
    while (V.run)
        if (!mic_step())
            plat_sleep_us(50000);
    mic_end();
    return 0;
}

#ifdef __EMSCRIPTEN__
// the browser has no threads: each frame takes the grains that have come in (or, for the bot's voice, those due)
static void mic_pump(void)
{
    if (!V.run || !V.running)
        return;
    static int64_t due;
    int64_t now = plat_now_us(), grain_us = (int64_t)GRAIN * 1000000 / RATE;
    if (!due || now - due > 500000)
        due = now;
    for (int k = 0; k < 8; k++) {
        if (V.autoplay || feeding || M.port < 0) {
            if (now < due)
                break;
            due += grain_us;
        } else if (plat_mic_available(M.port) < GRAIN)
            break;
        if (!mic_step())
            break;
    }
}
#endif

static void mic_stop(void)
{
    V.run = false;
#ifdef __EMSCRIPTEN__
    if (V.running)
        mic_end();
#else
    while (V.running)
        plat_sleep_us(2000);
#endif
}

bool vox_exists(const char * folder)
{
    char path[400];
    snprintf(path, sizeof(path), "%s/vocals.vhv", folder);
    FILE * f = fopen(path, "r");
    if (f)
        fclose(f);
    return f != NULL;
}

// a syllable as UTF-8: some charts' letters are single bytes (Latin-1), which showed as nothing
static void lyric_utf8(char * out, size_t size, const char * in)
{
    const unsigned char * r = (const unsigned char *)in;
    size_t k = 0;
    while (*r && k + 4 < size) {
        int n = *r < 0x80 ? 1 : (*r & 0xE0) == 0xC0 ? 2 : (*r & 0xF0) == 0xE0 ? 3 : (*r & 0xF8) == 0xF0 ? 4 : 0, ok = n;
        for (int i = 1; i < n && ok; i++)
            ok = (r[i] & 0xC0) == 0x80 ? ok : 0;
        if (ok)
            while (n--)
                out[k++] = (char)*r++;
        else if (*r >= 0x80 && *r < 0xA0) {     // (Windows' curly quotes; nothing else down there is a letter)
            if (*r == 0x91 || *r == 0x92)
                out[k++] = '\'';
            r++;
        } else {
            out[k++] = (char)(0xC0 | *r >> 6);
            out[k++] = (char)(0x80 | (*r++ & 0x3F));
        }
    }
    out[k] = 0;
}

bool vox_load(const char * folder)
{
    vox_free();
    char path[400], line[160];
    snprintf(path, sizeof(path), "%s/vocals.vhv", folder);
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    int nc = 0, pc = 0;
    while (fgets(line, sizeof(line), f)) {
        nc += line[0] == 'N';
        pc += line[0] == 'P';
    }
    rewind(f);
    V.notes = calloc(nc + 1, sizeof(VNote));
    V.marks = calloc(nc + 1, sizeof(float));
    V.phrases = calloc(pc + nc + 1, sizeof(VPhrase));
    while (V.notes && V.phrases && V.marks && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        int a, b, c, used = 0;
        if (line[0] == 'N' && sscanf(line + 1, "%d %d %d%n", &a, &b, &c, &used) == 3) {
            VNote * n = &V.notes[V.note_count++];
            n->t = a;
            n->len = b;
            n->pitch = c;
            const char * s = line + 1 + used;
            lyric_utf8(n->text, sizeof(n->text), *s == ' ' ? s + 1 : s);
            // the charts' marks: # spoken, ^ spoken shortly, - joins the next, = a hyphen that shows, + slides. The
            // spoken ones taken out wherever they stand ("al#-" showed "al#ways" on the screen)
            {
                char * w = n->text;
                for (char * r = n->text; *r; r++) {
                    if (strchr("#^$", *r)) {
                        n->pitch = 0;
                        continue;
                    }
                    if (*r == '/' || *r == '%')
                        continue;       // (harmony and range marks: shown, a line read "you/ got a fast/ car")
                    if (*r == '<' || *r == '>') {
                        *w++ = *r == '<' ? '(' : ')';   // (<pant>: what they do, not sing)
                        continue;
                    }
                    if (*r == '_') {    // an apostrophe the chart's tool couldn't write (you_ve), else a space
                        static const char * const end[] = {"ve", "re", "ll", "s", "t", "d", "m"};
                        bool ap = false;
                        for (int q = 0; q < 7 && !ap; q++)
                            ap = !strncmp(r + 1, end[q], strlen(end[q])) && !isalpha((unsigned char)r[1 + strlen(end[q])]);
                        *w++ = ap ? '\'' : ' ';
                        continue;
                    }
                    *w++ = *r;
                }
                *w = 0;
            }
            size_t l = strlen(n->text);
            if (l && n->text[l - 1] == '-') {
                n->text[--l] = 0;
                n->hyphen = true;
            } else if (l && n->text[l - 1] == '=') {
                n->text[l - 1] = '-';
                n->hyphen = true;
            }
            if (!strcmp(n->text, "+"))
                n->text[0] = 0;
            n->perc = !n->text[0] && !n->pitch;
            if (n->text[0] && !n->hyphen)
                strncat(n->text, " ", sizeof(n->text) - strlen(n->text) - 1);
            lang_hold(true), n->w = font_width(res.ui, n->text, LYRIC), lang_hold(false);
        } else if (line[0] == 'P' && sscanf(line + 1, "%d %d", &a, &b) == 2) {
            V.phrases[V.phrase_count].start = a;
            V.phrases[V.phrase_count++].end = b;
        }
    }
    fclose(f);
    if (!V.note_count || !V.notes || !V.phrases || !V.marks) {
        vox_free();
        return false;
    }
    // charts without phrases: a rest of over a second ends one
    if (!V.phrase_count)
        for (int i = 0; i < V.note_count; i++)
            if (!i || V.notes[i].t - (V.notes[i - 1].t + V.notes[i - 1].len) > 1000) {
                V.phrases[V.phrase_count].start = V.notes[i].t;
                V.phrases[V.phrase_count].end = V.notes[i].t;
                V.phrase_count++;
            }
    int k = 0, kept = 0;
    V.base = 0;
    for (int p = 0; p < V.phrase_count; p++) {
        VPhrase ph = V.phrases[p];
        int end = p + 1 < V.phrase_count ? V.phrases[p + 1].start : 0x7fffffff;
        if (ph.end <= ph.start)
            ph.end = end;
        ph.first = k;
        ph.count = 0;
        ph.low = 127;
        ph.high = 0;
        while (k < V.note_count && V.notes[k].t < ph.end) {
            const VNote * n = &V.notes[k++];
            ph.count++;
            ph.w += n->w;
            V.base += n->len / 1000.0 * 500;
            if (n->pitch && n->pitch < ph.low)
                ph.low = n->pitch;
            if (n->pitch > ph.high)
                ph.high = n->pitch;
        }
        if (ph.count) {
            ph.end = V.notes[ph.first + ph.count - 1].t + V.notes[ph.first + ph.count - 1].len;
            V.phrases[kept++] = ph;
        }
    }
    V.phrase_count = kept;
    plat_log("vocals: %d notes, %d phrases", V.note_count, kept);
    return kept > 0;
}

#define WAKE 48
static float wake_y[WAKE];
static bool wake_hit[WAKE];
static int wake_ms[WAKE];               // when each point of the wake was sung: it scrolls with the notes, whatever the frame rate

void vox_free(void)
{
    mic_stop();
    free(V.notes);
    free(V.phrases);
    free(V.marks);
    memset(&V, 0, sizeof(V));
}

void vox_start(int diff, bool autoplay)
{
    for (int i = 0; i < WAKE; i++)
        wake_y[i] = -1;
    static const float tolerance[4] = {3.0f, 2.5f, 1.75f, 1.0f};
    // YARG's: low, but a voice always has breaths and consonants the mic can't place
    static const float need[4] = {0.325f, 0.4f, 0.45f, 0.575f};
    mic_stop();
    V.cur = 0;
    V.sung = V.total = 0;
    V.last_t = -100;
    V.tolerance = tolerance[diff];
    V.need = need[diff];
    V.autoplay = autoplay;
    V.mic_pitch = -1;
    V.mic_ok = true;
    V.target = 0;
    memset(V.marks, 0, V.note_count * sizeof(float));
    V.run = V.running = true;
    mic_reset();
#ifndef __EMSCRIPTEN__
    plat_thread("mic", mic_thread, NULL, 2);       // never in the way of the game or the audio
#endif
}

void vox_seek(double t)
{
    int ms = (int)(t * 1000);
    while (V.cur < V.phrase_count && V.phrases[V.cur].end < ms)
        V.cur++;
}

void vox_heard(float * pitch, float * level)
{
    *pitch = V.mic_pitch;
    *level = V.mic_level;
}

void vox_feed(float pitch, float level)
{
    V.use_fed = true;
    V.fed_pitch = pitch;
    V.fed_level = level;
}

void vox_replay(bool on)
{
    feeding = on;
}

void vox_record_start(double t0, double seconds)
{
    rec.on = false;
    audio_capture(NULL, 0, 0);
    int cap = (int)(seconds * RATE);
    if (cap > rec.cap || !rec.pcm) {
        int16_t * more = realloc(rec.pcm, (size_t)cap * sizeof(int16_t));
        if (!more)
            return;
        rec.pcm = more;
        rec.cap = cap;
        free(rec.ref);
        rec.ref = NULL;
    }
    if (!rec.ref)
        rec.ref = malloc((size_t)rec.cap * sizeof(int16_t));        // none: kept without the clean-up
    memset(rec.pcm, 0, (size_t)rec.cap * sizeof(int16_t));
    if (rec.ref)
        memset(rec.ref, 0, (size_t)rec.cap * sizeof(int16_t));
    rec.t0 = t0;
    rec.hi = 0;
    rec.at = -1;
    rec.on = !feeding;
    if (rec.on && rec.ref)
        audio_capture(rec.ref, rec.cap, t0);
}

int vox_target_at(double s, double margin)
{
    if (!V.note_count)
        return -1;
    int ms = (int)(s * 1000), m = (int)(margin * 1000);
    // the last note starting by then (and a margin)
    int lo = 0, hi = V.note_count - 1, at = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (V.notes[mid].t <= ms + m) {
            at = mid;
            lo = mid + 1;
        } else
            hi = mid - 1;
    }
    for (int i = at; i >= 0 && i > at - 4; i--) {
        const VNote * n = &V.notes[i];
        if (ms >= n->t - m && ms < n->t + n->len + m)
            return n->perc ? 0 : n->pitch;
    }
    return -1;
}

void vox_record_clear(void)
{
    rec.on = false;
    audio_capture(NULL, 0, 0);
    rec.hi = 0;
}

void vox_record_stop(void)
{
    rec.on = false;
    audio_capture(NULL, 0, 0);
}

const int16_t * vox_record_get(int * n, float * t0)
{
    vox_record_stop();
    *n = rec.hi;
    *t0 = (float)rec.t0;
    return rec.pcm && rec.hi > RATE ? rec.pcm : NULL;      // under a second: nothing sung
}

bool vox_record_take(int16_t ** pcm, int16_t ** ref, int * n, float * t0)
{
    vox_record_stop();
    if (!rec.pcm || rec.hi <= RATE)
        return false;
    *pcm = rec.pcm;
    *ref = rec.ref;
    *n = rec.hi;
    *t0 = (float)rec.t0;
    rec.pcm = rec.ref = NULL;
    rec.cap = rec.hi = 0;
    return true;
}

void vox_autoplay(bool on)
{
    V.autoplay = on;
}

double vox_end(void)
{
    if (V.note_count <= 0 || !V.notes)
        return 0;               // (no vocal chart: read notes[-1] - the band planner asks on every song)
    const VNote * n = &V.notes[V.note_count - 1];
    return (n->t + n->len) / 1000.0;
}

double vox_base_score(void)
{
    return V.base;
}

bool vox_singing(double t)
{
    if (!V.note_count)
        return t > 0;
    int ms = (int)(t * 1000), lo = 0, hi = V.note_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (V.notes[mid].t > ms)
            hi = mid;
        else
            lo = mid + 1;
    }
    // on through a breath between lines
    if (lo && ms < V.notes[lo - 1].t + V.notes[lo - 1].len + 900)
        return true;
    return lo < V.note_count && V.notes[lo].t - ms < 200;
}

// a note sung anywhere in t0..t1 (no vocals: false)
void vox_gap(double t, double * since, double * till)
{
    *since = *till = 1e9;
    for (int i = 0; i < V.note_count; i++) {
        const double a = V.notes[i].t / 1000.0, b = a + V.notes[i].len / 1000.0;
        if (a > t) {
            *till = a - t;
            break;
        }
        *since = fmin(*since, fmax(0, t - b));
    }
}

bool vox_busy(double t0, double t1)
{
    for (int i = 0; i < V.note_count; i++)
        if (V.notes[i].t < t1 * 1000 && V.notes[i].t + V.notes[i].len > t0 * 1000)
            return true;
    return false;
}

float vox_mouth(double t)
{
    if (!V.note_count)
        return -1;
    int ms = (int)(t * 1000), lo = 0, hi = V.note_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (V.notes[mid].t > ms + 30)
            hi = mid;
        else
            lo = mid + 1;
    }
    // the last note begun (or about to be): a clap isn't sung
    for (int k = lo - 1; k >= 0 && k >= lo - 2; k--) {
        const VNote * n = &V.notes[k];
        if (n->perc)
            continue;
        int in = ms - n->t, len = n->len > 120 ? n->len : 120;
        if (in < -30 || in > len + 30)
            continue;
        if (in < 80)
            return 0.4f + 0.6f * (in < 0 ? 0 : in / 80.0f);    // the syllable's start: opening wide
        // held: a little open, with the vowel's wobble, and closing over its last bit when the next syllable joins on
        float open = 0.55f + 0.2f * sinf((float)t * 9);
        int left = len - in;
        if (left < 60)
            open *= left < 0 ? 0.3f : 0.3f + 0.7f * left / 60.0f;
        return open;
    }
    return 0;
}

int vox_phrases(void)
{
    return V.phrase_count;
}

bool vox_mic_ok(void)
{
    return V.mic_ok;
}

bool vox_sung_now(void)
{
    return V.sung_now;
}

// how far the voice is from the note in semitones: any octave counts
static float off_pitch(float sung, int pitch)
{
    float d = fmodf(sung - pitch, 12);
    if (d > 6)
        d -= 12;
    if (d < -6)
        d += 12;
    return d;
}

bool vox_update(double t, float * grade, float * points)
{
#ifdef __EMSCRIPTEN__
    mic_pump();
#endif
    double dt = V.last_t < -50 ? 0 : t - V.last_t;
    V.last_t = t;
    if (dt < 0 || dt > 0.25)
        dt = 0;
    V.sung_now = false;
    // the voice heard now began a window ago
    int ms = (int)(t * 1000) - 70;
    if (V.cur >= V.phrase_count) {
        V.target = 0;
        return false;
    }
    VPhrase * ph = &V.phrases[V.cur];
    float voice = V.use_fed ? V.fed_pitch : V.mic_pitch, level = V.use_fed ? V.fed_level : V.mic_level;
    int want = 0;
    for (int i = ph->first; i < ph->first + ph->count; i++) {
        const VNote * n = &V.notes[i];
        if (ms < n->t || ms >= n->t + n->len)
            continue;
        want = n->pitch ? n->pitch : 60;
        V.total += (float)dt;
        // a clap is any noise at all, a spoken line any voice, the rest the note in tune
        bool ok;
        if (n->perc)
            ok = voice >= 0 || level > 600;
        else if (!n->pitch)
            ok = voice >= 0;
        else
            ok = voice >= 0 && fabsf(off_pitch(voice, n->pitch)) <= V.tolerance;
        if (ok) {
            V.sung += (float)dt;
            V.marks[i] += (float)dt / (n->len / 1000.0f);
            V.sung_now = true;
        }
    }
    V.target = want;
    if (ms <= ph->end + 40)
        return false;
    float got = V.total > 0 ? V.sung / V.total / V.need : 0;
    *grade = got > 1 ? 1 : got;
    *points = (got >= 1 ? V.total : V.sung) * 500;
    V.sung = V.total = 0;
    V.cur++;
    return true;
}

// ---------------------------------------------------------------------------------------------------------- the lane

// a strip over the highway's far end: the notes, then the lyric lines. From x0 to x1; now: where the note being sung is; pps: pixels a second; k: how much thicker than that strip's what's in it
// is (a phone held upright has it elsewhere, and bigger)
typedef struct { float x0, x1, y, h, now, pps, k; } Lane;
static const Lane lane_top = {0, SCREEN_W, 4, 64, 96, 150, 1};
static Lane lane = {0, SCREEN_W, 4, 64, 96, 150, 1};

static float pitch_y(float pitch, const VPhrase * ph)
{
    float mid = (ph->low + ph->high) / 2.0f, span = ph->high - ph->low + 4.0f;
    if (span < 12)
        span = 12;
    return lane.y + lane.h / 2.0f - (pitch - mid) / span * (lane.h - 18 * lane.k);
}

static void draw_lyrics_in(const VPhrase * ph, int ms, float y, float size, bool live, float cx, float maxw)
{
    float k = size / LYRIC;
    if (ph->w * k > maxw)
        k = maxw / ph->w;
    float x = cx - ph->w * k / 2;
    size = LYRIC * k;
    for (int i = ph->first; i < ph->first + ph->count; i++) {
        const VNote * n = &V.notes[i];
        uint32_t c = RGBA(165, 165, 180, 255);
        if (live) {
            c = RGBA(245, 245, 245, 255);
            if (ms >= n->t)
                c = V.marks[i] > 0.5f ? RGBA(120, 240, 170, 255) : RGBA(255, 200, 80, 255);
        }
        if (n->text[0])
            lang_hold(true), font_draw_shadow(res.ui, n->text, x, y, size, c, ALIGN_LEFT), lang_hold(false);
        x += n->w * k;
    }
}

static void draw_lyrics(const VPhrase * ph, int ms, float y, float size, bool live)
{
    draw_lyrics_in(ph, ms, y, size, live, SCREEN_W / 2.0f, SCREEN_W - 32);
}

static void draw_note(const VNote * n, int i, int ms, const VPhrase * scale)
{
    float x = lane.now + (n->t - ms) / 1000.0f * lane.pps, w = n->len / 1000.0f * lane.pps;
    const float over = lane.x0 > 0 ? 0 : gfx_over_x();              // (a wide screen's own edges)
    if (x > lane.x1 + over || x + w < lane.x0 - over)
        return;
    w = w < 4 ? 4 : w;
    if (n->perc) {
        // a clap: a burst at the lane's centre that swells as it comes, green once any of it landed
        float cx = x + w / 2, cy = lane.y + lane.h / 2.0f;
        float s = (7 + 3 * (0.5f + 0.5f * sinf(ms * 0.02f))) * lane.k;
        uint32_t c = V.marks[i] > 0.02f ? RGBA(120, 240, 170, 255) : RGBA(235, 245, 255, 255);
        gfx_rect(cx - s, cy - 2, s * 2, 4, c);
        gfx_rect(cx - 2, cy - s, 4, s * 2, c);
        return;
    }
    float y = n->pitch ? pitch_y((float)n->pitch, scale) : lane.y + lane.h / 2.0f;
    uint32_t top = n->pitch ? RGBA(150, 240, 245, 245) : RGBA(205, 205, 215, 190);
    uint32_t low = n->pitch ? RGBA(20, 130, 150, 245) : RGBA(110, 110, 125, 190);
    if (lane.k > 1.2f) {
        // (big: a capsule of glass, a dark rim round it, the light along its upper side)
        const float hh = 5 * lane.k, lw = fmaxf(w, hh * 1.3f), r = fminf(hh, lw / 2);
        const bool on = ms >= n->t && ms < n->t + n->len;
        if (on) {
            gfx_blend(BLEND_ADD);
            gfx_round_rect(x - 6, y - hh - 6, lw + 12, hh * 2 + 12, r + 6, RGBA(40, 150, 165, 80), RGBA(40, 150, 165, 80));
            gfx_blend(BLEND_ALPHA);
        }
        gfx_round_rect(x - 1.5f, y - hh - 1.5f, lw + 3, hh * 2 + 3, r + 1.5f, RGBA(2, 14, 20, 230), RGBA(2, 14, 20, 230));
        gfx_round_rect(x, y - hh, lw, hh * 2, r, top, low);
        if (ms > n->t && V.marks[i] > 0.02f) {
            const float f = fminf(1, (ms - n->t) / (float)n->len), fw = fmaxf(lw * f, fminf(lw, r));
            const bool good = V.marks[i] / (f > 0.05f ? f : 1) > 0.55f;
            gfx_round_rect(x, y - hh, fw, hh * 2, fminf(r, fw / 2), good ? RGBA(180, 255, 190, 255) : RGBA(255, 225, 130, 255), good ? RGBA(40, 175, 90, 255) : RGBA(205, 130, 30, 255));
        }
        if (lw > hh * 1.4f)
            gfx_round_rect(x + r * 0.55f, y - hh * 0.72f, lw - r * 1.1f, hh * 0.46f, hh * 0.22f, RGBA(255, 255, 255, 120), RGBA(255, 255, 255, 30));
        return;
    }
    // a tube, its ends rounded; the one you're on burns brighter
    const int h = 5;
    static const float inset[5] = {3, 1.5f, 0.6f, 0, 0};
    for (int k = 0; k < h; k++) {
        float in = inset[k] < w / 2 ? inset[k] : w / 2 - 1;
        uint32_t c = k < 2 ? top : low;
        gfx_rect(x + in, y - h + k, w - in * 2, 1, c);
        gfx_rect(x + in, y + h - 1 - k, w - in * 2, 1, low);
    }
    if (ms >= n->t && ms < n->t + n->len) {
        gfx_blend(BLEND_ADD);
        gfx_rect(x, y - h - 2, w, h * 2 + 4, RGBA(70, 190, 200, 70));
        gfx_blend(BLEND_ALPHA);
    }
    // what's been sung of it lights up
    if (ms > n->t && V.marks[i] > 0.02f) {
        float f = (ms - n->t) / (float)n->len;
        f = f > 1 ? 1 : f;
        bool good = V.marks[i] / (f > 0.05f ? f : 1) > 0.55f;
        gfx_rect_grad(x + 1, y - 5, (w - 2) * f, 10, good ? RGBA(180, 255, 190, 250) : RGBA(255, 225, 130, 245),
                      good ? RGBA(40, 175, 90, 250) : RGBA(205, 130, 30, 245));
    }
}

// the words along the top while you play something else: only around a line, with the next one under it. Nothing to do
// with the mic
bool vox_has_lyrics(void)
{
    return V.phrase_count && V.notes;
}

// the dark behind the words: across the middle, where they are, and gone at both sides (the whole width of it lay over what
// stands in the corners: the clock and stars, a duel's plates)
static void words_shade(float y, float h, int a)
{
    static const float at[4] = {120, 270, SCREEN_W - 270, SCREEN_W - 120}, k[4] = {0, 1, 1, 0};
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}, in = y > 0 && y < lane.y + lane.h ? 12 : 0;
    if (y <= 0)
        h += gfx_over_y() - y, y = -gfx_over_y();           // (from the screen's own top: on one taller than 16:9 it began part of the way down, in a line across the picture)
    gfx_tex(NULL);
    for (int i = 0; i < 3; i++) {
        const uint32_t l = RGBA(0, 0, 0, (int)(a * k[i])), r = RGBA(0, 0, 0, (int)(a * k[i + 1])), n = RGBA(0, 0, 0, 0);
        const float p[4][3] = {{at[i], y, 0}, {at[i + 1], y, 0}, {at[i + 1], y + h, 0}, {at[i], y + h, 0}};
        const uint32_t c[4] = {l, r, n, n};
        gfx_quad(p, uv, c);
        if (in > 0) {
            const float q[4][3] = {{at[i], y - in, 0}, {at[i + 1], y - in, 0}, {at[i + 1], y, 0}, {at[i], y, 0}};
            const uint32_t d[4] = {n, n, r, l};
            gfx_quad(q, uv, d);
        }
    }
}

static float lyrics_down;

void vox_lyrics_down(float px)
{
    lyrics_down = px;
}

void vox_lyrics(double t)
{
    if (!V.phrase_count || !V.notes)
        return;
    int ms = (int)(t * 1000), cur = -1;
    for (int p = 0; p < V.phrase_count; p++)
        if (ms < V.phrases[p].end + 500) {
            cur = p;
            break;
        }
    if (cur < 0 || ms < V.phrases[cur].start - 1500)
        return;
    gfx_blend(BLEND_ALPHA);
    if (plat_below() > 0) {
        // held upright: the HUD group takes the picture's top left, the words sit in the open right of it (the strip
        // under the top is over the stage, clear of the dome and its plates)
        float cx = (PORTRAIT_LYRIC_LEFT + PORTRAIT_LYRIC_RIGHT) / 2, maxw = PORTRAIT_LYRIC_RIGHT - PORTRAIT_LYRIC_LEFT;
        gfx_rect_grad(PORTRAIT_LYRIC_LEFT - 8, PORTRAIT_BAR, maxw + 16, 60, RGBA(0, 0, 0, 150), RGBA(0, 0, 0, 0));
        draw_lyrics_in(&V.phrases[cur], ms, PORTRAIT_BAR + 5, LYRIC, true, cx, maxw);
        if (cur + 1 < V.phrase_count && V.phrases[cur + 1].start - V.phrases[cur].end < 1500)
            draw_lyrics_in(&V.phrases[cur + 1], -1, PORTRAIT_BAR + 31, 15, false, cx, maxw);
        return;
    }
    const float dy = lyrics_down;
    words_shade(dy, 60, 190);
    draw_lyrics(&V.phrases[cur], ms, 6 + dy, LYRIC, true);
    if (cur + 1 < V.phrase_count && V.phrases[cur + 1].start - V.phrases[cur].end < 1500)
        draw_lyrics(&V.phrases[cur + 1], -1, 32 + dy, 15, false);
}

// a line of the words, big: on two lines when it's long, both of one size. Back: how tall it came out
static float draw_lyrics_big(const VPhrase * ph, int ms, float y, float size, bool live, float cx, float maxw)
{
    const float k = size / LYRIC;
    float at = 0, best = 1e9f;
    VPhrase a = *ph, b = *ph;
    if (ph->w * k > maxw * 1.2f)
        for (int i = ph->first; i < ph->first + ph->count - 1; i++) {
            const size_t l = strlen(V.notes[i].text);
            at += V.notes[i].w;
            if (l && V.notes[i].text[l - 1] == ' ' && fabsf(at - ph->w / 2) < best) {
                // (between two words, where the halves come out most alike)
                best = fabsf(at - ph->w / 2);
                a.count = i + 1 - ph->first, a.w = at;
                b.first = i + 1, b.count = ph->count - a.count, b.w = ph->w - at;
            }
        }
    if (best > 1e8f) {
        draw_lyrics_in(ph, ms, y, size, live, cx, maxw);
        return size * 1.25f;
    }
    const float ks = fminf(k, maxw / fmaxf(a.w, b.w)), fs = LYRIC * ks;
    draw_lyrics_in(&a, ms, y, fs, live, cx, maxw + 1);
    draw_lyrics_in(&b, ms, y + fs * 1.16f, fs, live, cx, maxw + 1);
    return fs * 2.4f;
}

// the words big, in the middle of cx, maxw wide, from y down to foot: the line now and the next one (a phone held upright)
void vox_big_lyrics(double t, float cx, float maxw, float y, float foot)
{
    if (!V.phrase_count || !V.notes)
        return;
    int ms = (int)(t * 1000), cur = -1;
    for (int p = 0; p < V.phrase_count; p++)
        if (ms < V.phrases[p].end + 500) {
            cur = p;
            break;
        }
    if (cur < 0)
        return;
    gfx_blend(BLEND_ALPHA);
    const float room = foot - y;
    const bool live = ms >= V.phrases[cur].start - 1500, two = room > 96;
    if (two)
        y += draw_lyrics_big(&V.phrases[cur], ms, y, 33, live, cx, maxw) + 4;
    else {
        draw_lyrics_in(&V.phrases[cur], ms, y, fminf(28, room * 0.58f), live, cx, maxw);
        y += fminf(28, room * 0.58f) * 1.25f;
    }
    if (cur + 1 < V.phrase_count && foot - y > 14)
        draw_lyrics_in(&V.phrases[cur + 1], -1, y, fminf(21, foot - y - 2), false, cx, maxw);
}

static void lane_draw(double t);

void vox_draw(double t)
{
    lane = lane_top;
    lane_draw(t);
}

// the lane alone, from x0 to x1, h tall: what's in it as much bigger as it is taller
void vox_lane(double t, float x0, float x1, float y, float h)
{
    const float k = fmaxf(1, fminf(2, h / 64));
    lane = (Lane){x0, x1, y, h, x0 + (x1 - x0) * 0.24f, fminf(150, (x1 - x0) * 0.32f), k};
    lane_draw(t);
    lane = lane_top;
}

static void lane_draw(double t)
{
    if (!V.phrase_count)
        return;
    const bool top = lane.x0 <= 0;          // (the wide picture's own strip, with its words under it)
    int ms = (int)(t * 1000);
    // the strip stays through the quiet: an instrumental break doesn't take the highway away, the next phrase
    // is always on its way along it
    gfx_blend(BLEND_ALPHA);
    // World Tour's strip: dark glass with a teal hairline, the words on a darker band under it
    if (top) {
        gfx_rect_grad(0, lane.y, SCREEN_W, lane.h, RGBA(6, 16, 24, 190), RGBA(4, 10, 16, 170));
        words_shade(lane.y + lane.h, 56, 200);
        gfx_rect(-gfx_over_x(), lane.y + lane.h - 2, SCREEN_W + 2 * gfx_over_x(), 2, RGBA(70, 200, 210, 170));
    }

    int cur = V.cur < V.phrase_count ? V.cur : V.phrase_count - 1;
    // (each phrase on a scale of its own, held still from when it comes in: on the one being sung's the next line's high notes ran out of the lane's top, and all of them jumped as it became the one)
    const VPhrase * scale = &V.phrases[cur];
    for (int p = cur > 0 ? cur - 1 : 0; p < V.phrase_count && p < cur + 3; p++) {
        const VPhrase * ph = &V.phrases[p];
        for (int i = ph->first; i < ph->first + ph->count; i++)
            draw_note(&V.notes[i], i, ms, ph);
    }
    // where each line begins
    for (int p = cur > 0 ? cur - 1 : 0; p < V.phrase_count && p < cur + 3; p++) {
        float x = lane.now + (V.phrases[p].start - ms) / 1000.0f * lane.pps;
        if (top ? x > -gfx_over_x() && x < SCREEN_W + gfx_over_x() : x > lane.x0 && x < lane.x1)
            gfx_rect(x, lane.y + 1, 1, lane.h - 3, RGBA(120, 210, 220, 55));
    }
    gfx_rect(lane.now - 3, lane.y + 1, 7, lane.h - 2, RGBA(255, 255, 255, 36));
    gfx_rect(lane.now - 1, lane.y + 1, 2, lane.h - 2, RGBA(255, 255, 255, 230));

    // the voice, a point on the now line: folded to the octave of the note being asked for
    float voice = V.use_fed ? V.fed_pitch : V.mic_pitch;
    bool hit = false;
    float voice_y = -1;
    if (voice >= 0) {
        // what the mic just heard was sung a detection window ago: the matching runs 70 ms behind, and so does the
        // arrow, or it would trail the note it's on
        int want = V.target ? V.target : (V.shown > 0 ? (int)(V.shown + 0.5f) : (scale->low + scale->high) / 2);
        float shown = want + off_pitch(voice, want);
        V.shown = V.shown > 0 ? V.shown + (shown - V.shown) * 0.4f : shown;
        voice_y = pitch_y(V.shown, scale);
        hit = V.target && fabsf(off_pitch(voice, V.target)) <= V.tolerance;
    } else
        V.shown = 0;
    float voice_x = lane.now - 70.0f * lane.pps / 1000.0f;
    // the voice leaves a wake running back from the now line, green where it was on the note
    memmove(wake_y + 1, wake_y, sizeof(wake_y) - sizeof(wake_y[0]));
    memmove(wake_hit + 1, wake_hit, sizeof(wake_hit) - sizeof(wake_hit[0]));
    memmove(wake_ms + 1, wake_ms, sizeof(wake_ms) - sizeof(wake_ms[0]));
    wake_y[0] = voice_y;
    wake_hit[0] = hit;
    wake_ms[0] = ms;
    for (int i = 1; i < WAKE; i++) {
        float age = (ms - wake_ms[i]) / 1000.0f, a = 1 - age / 0.75f;
        if (wake_y[i] < 0 || a <= 0 || age < 0)
            continue;
        // from this point to the next newer one, so the wake is a line however far apart the frames are
        float x1 = voice_x - age * lane.pps, x0 = voice_x - (ms - wake_ms[i - 1]) / 1000.0f * lane.pps;
        float w = x0 - x1 > 1 ? x0 - x1 + 1 : 2;
        uint32_t c = wake_hit[i] ? RGBA(140, 255, 160, 255) : RGBA(255, 130, 90, 255);
        if (x1 + w > lane.x0 - (top ? gfx_over_x() : 0))
            gfx_rect(x1, wake_y[i] - (2 * a + 1) * lane.k, w, (4 * a + 2) * lane.k, (c & 0xFFFFFF) | ((uint32_t)(a * 170) << 24));
    }
    if (voice_y >= 0) {
        uint32_t c = hit ? RGBA(140, 255, 160, 255) : RGBA(255, 130, 90, 255);
        // a glow round the point: it swells while you're on the note
        const Sprite * dot = atlas_get(res.stage, "dot");
        if (dot) {
            float g = (hit ? 34 : 22) * lane.k;
            gfx_blend(BLEND_ADD);
            gfx_sprite(dot, voice_x - g / 2 - 4, voice_y - g / 2, g, g, (c & 0xFFFFFF) | (hit ? 150u : 90u) << 24);
            gfx_blend(BLEND_ALPHA);
        }
        for (int i = 0; i < 6; i++)
            gfx_rect(voice_x + (i * 3 - 18) * lane.k, voice_y - (6 - i) * lane.k, 3 * lane.k + 0.2f, (6 - i) * 2 * lane.k, c);
    }

    if (top && V.cur < V.phrase_count) {
        draw_lyrics(&V.phrases[cur], ms, lane.y + lane.h + 1, LYRIC, true);
        if (cur + 1 < V.phrase_count)
            draw_lyrics(&V.phrases[cur + 1], -1, lane.y + lane.h + 27, 15, false);
    }
    if (!V.mic_ok)
        font_draw_shadow(res.ui, "No microphone", lane.x1 - 12, lane.y + 6, 16, RGBA(255, 130, 100, 255), ALIGN_RIGHT);
    else if (!V.autoplay && plat_mic_muted())
        font_draw_shadow(res.ui, "The microphone is muted: the button under PS turns it on", lane.x1 - 12, lane.y + 6, 16, RGBA(255, 130, 100, 255), ALIGN_RIGHT);
}

// the sung notes, for Arcade to weave the melody into its chart: note i's start and length (ms), its pitch (MIDI, 0
// spoken) and its phrase's lowest and highest; false past the last
bool vox_note(int i, int * t, int * len, int * pitch, int * low, int * high)
{
    if (i < 0 || i >= V.note_count || !V.notes)
        return false;
    const VNote * n = &V.notes[i];
    *t = n->t, *len = n->len, *pitch = n->perc ? 0 : n->pitch;
    *low = *high = n->pitch;
    for (int k = 0; k < V.phrase_count; k++)
        if (i >= V.phrases[k].first && i < V.phrases[k].first + V.phrases[k].count) {
            *low = V.phrases[k].low, *high = V.phrases[k].high;
            break;
        }
    return true;
}
