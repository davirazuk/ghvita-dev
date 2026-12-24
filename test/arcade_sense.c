// How much sense Arcade's charts make, over song folders: does what sounds the same come on the same lane, does up go up, does a riff come back as it was.
//   sense [-v] DIFF LANES DIR..
//   gcc -O2 -w -Isrc test/arcade_sense.c src/arcade.c src/chart.c -lm -o /tmp/sense && /tmp/sense 3 5 ~/GHVita/songs/*
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "arcade.h"
#define main arcade_test_main
#include "arcade_test.c"
#undef main
#define BIT(x) __builtin_popcount(x)
static const Note * src_at(const Part * p, int64_t t)
{
    if (!p) return NULL;
    int lo = 0, hi = p->note_count;
    while (lo < hi) { int m = (lo + hi) / 2; if (p->notes[m].time < t - 3000) lo = m + 1; else hi = m; }
    return lo < p->note_count && p->notes[lo].time <= t + 3000 ? &p->notes[lo] : NULL;
}
typedef struct { int64_t t; int lane, sound, part; bool fill, chord; float len; } N;    // sound: what it is there (a fret, a piece of the kit)
static int piece(const Note * n)
{
    uint8_t d = n->frets;
    if (d & 0x18 && !(n->flags & NOTE_TOM_G)) return 5;      // crash
    if (d & 1 && !(d & 0x80)) return 1;                       // snare
    if (n->flags & (NOTE_TOM_Y | NOTE_TOM_B | NOTE_TOM_G)) return d & 2 ? 2 : d & 4 ? 3 : 4;
    if (d & 2) return 6;                                      // hat
    if (d & 4) return 7;                                      // ride
    return 0;                                                 // kick
}
typedef struct { double drum_same, drum_n, slow_move, slow_n, chug_lanes, chug_n, up, down, flat, jump, jn, riff, riff_n, near, near_n, home, home_n, sides, sides_n, place, place_n, place_l, place_ln, ch4, ch2, ch1, chsec, ch, bars, stre, shortst, lanes8, lanes8n, own, own_n, wrong, wown, wown_n, wwrong; } M;
static void measure(const Chart * c, const ArcChart * o, int diff, M * m)
{
    N * a = calloc((size_t)o->count + 1, sizeof(N));
    int n = 0;
    for (int i = 0; i < o->count; i++) {
        const Note * x = &o->notes[i];
        N y = {x->time, __builtin_ctz(x->frets), -1, o->src[i], o->src[i] != o->lead[i], BIT(x->frets) > 1, x->len / 1e6f};
        const Part * p = chart_part(c, o->src[i], diff);
        const Note * s = src_at(p, x->time);
        if (s) y.sound = o->src[i] == PART_DRUMS ? piece(s) : (s->frets & 0x80 || !s->frets) ? 0 : 1 + __builtin_ctz(s->frets & 0x1f);
        a[n++] = y;
    }
    // stretches: one lead's
    for (int s = 0; s < n;) {
        int e = s + 1;
        while (e < n && o->lead[e] == o->lead[s]) e++;
        // each piece of the kit under it (or leading): the share of its hits on its commonest lane
        for (int fill = 0; fill < 2; fill++)
            for (int pc = 1; pc < 8; pc++) {
                int cnt[5] = {0}, tot = 0, top = 0;
                for (int i = s; i < e; i++)
                    if (a[i].part == PART_DRUMS && a[i].sound == pc && a[i].fill == fill && !a[i].chord) cnt[a[i].lane]++, tot++;
                for (int l = 0; l < 5; l++) top = cnt[l] > top ? cnt[l] : top;
                if (tot >= 4 && fill) m->drum_same += top, m->drum_n += tot;
            }
        s = e;
    }
    // the same sound at the same place in the beat (on it, off it, between), four bars at a time: on its commonest lane
    {
        int beat = 0, nbar = 0; int64_t from = -1; int cnt[2][16][8][6][5]; memset(cnt, 0, sizeof(cnt));
        for (int i = 0; i <= n; i++) {
            while (i < n && beat + 1 < c->beat_count && c->beats[beat + 1].time <= a[i].t + 6000) { beat++; if (c->beats[beat].kind == 0) nbar++; }
            const bool flush = i == n || nbar / 4 != from || (i && o->lead[i] != o->lead[i - 1]);
            if (flush) {
                for (int f = 0; f < 2; f++) for (int k = 0; k < 16; k++) for (int q = 0; q < 8; q++) for (int pl = 0; pl < 6; pl++) {
                    int tot = 0, top = 0; for (int l = 0; l < 5; l++) { int v = cnt[f][k][q][pl][l]; tot += v; top = v > top ? v : top; }
                    if (tot >= 3) { if (f) m->place += top, m->place_n += tot; else m->place_l += top, m->place_ln += tot; }
                }
                memset(cnt, 0, sizeof(cnt)); from = nbar / 4;
            }
            if (i == n) break;
            double len = beat + 1 < c->beat_count ? c->beats[beat + 1].time - c->beats[beat].time : 500000, fr = len > 0 ? (a[i].t - c->beats[beat].time) / len : 0;
            int pl = fr < 0.06 || fr > 0.94 ? 0 : fabs(fr - 0.5) < 0.06 ? 1 : fabs(fr - 0.25) < 0.05 ? 2 : fabs(fr - 0.75) < 0.05 ? 3 : fr < 0.5 ? 4 : 5;
            if (a[i].sound >= 0 && !a[i].chord) cnt[a[i].fill][a[i].part & 15][a[i].sound & 7][pl][a[i].lane]++;
        }
    }
    // each sound's own key over four bars (its commonest), whoever plays it; how many are on it, and how many on a key that's another sound's own
    {
        int beat = 0, nbar = 0, from = 0; int64_t win = 0;
        for (int i = 0; i <= n; i++) {
            while (i < n && beat + 1 < c->beat_count && c->beats[beat + 1].time <= a[i].t + 6000) { beat++; if (c->beats[beat].kind == 0) nbar++; }
            if (i < n && nbar / 4 == win && !(i && o->lead[i] != o->lead[i - 1])) continue;
            static int cnt[16 * 8][5]; memset(cnt, 0, sizeof(cnt)); int ownl[16 * 8], tot[16 * 8];
            for (int q = from; q < i; q++) if (a[q].sound >= 0 && !a[q].chord) cnt[(a[q].part & 15) * 8 + (a[q].sound & 7)][a[q].lane]++;
            for (int k = 0; k < 128; k++) { ownl[k] = -1, tot[k] = 0; int top = 0; for (int l = 0; l < 5; l++) { tot[k] += cnt[k][l]; if (cnt[k][l] > top) top = cnt[k][l], ownl[k] = l; } }
            for (int q = from; q < i; q++) {
                if (a[q].sound < 0 || a[q].chord) continue;
                const int k = (a[q].part & 15) * 8 + (a[q].sound & 7); if (tot[k] < 3) continue;
                bool other = false; for (int z = (a[q].part & 15) * 8; z < (a[q].part & 15) * 8 + 8; z++) other |= z != k && tot[z] >= 3 && ownl[z] == a[q].lane && ownl[z] != ownl[k];
                if (a[q].fill) m->wown += a[q].lane == ownl[k], m->wwrong += other, m->wown_n++; else m->own += a[q].lane == ownl[k], m->wrong += other, m->own_n++;
            }
            from = i, win = nbar / 4;
        }
    }
    // where the lead changes hands
    {
        int nb = 0; for (int b = 0; b < c->beat_count; b++) nb += c->beats[b].kind == 0;
        int64_t * bt = malloc(sizeof(int64_t) * (size_t)(nb + 2)); nb = 0;
        for (int b = 0; b < c->beat_count; b++) if (c->beats[b].kind == 0) bt[nb++] = c->beats[b].time - 25000;
        int prev = -1, since = 0, len = 0;
        for (int b = 0, i = 0; b < nb; b++) {
            bool sec = false; for (int q = 0; q < c->section_count && !sec; q++) sec = c->sections[q].time >= bt[b] - 30000 && (b + 1 >= nb || c->sections[q].time < bt[b + 1] - 30000);
            since = sec ? 0 : since + 1; m->bars++, len++;
            while (i < n && a[i].t < bt[b]) i++;
            if (i >= n) break;
            if (b + 1 < nb && a[i].t >= bt[b + 1]) continue;
            int l = o->lead[i];
            if (prev >= 0 && l != prev) { m->ch++; if (sec) m->chsec++; else if (since % 4 == 0) m->ch4++; else if (since % 2 == 0) m->ch2++; else m->ch1++; m->stre++; if (len <= 2) m->shortst++; len = 0; }
            prev = l;
        }
        free(bt);
    }
    // how many lanes any eight notes in a row go over (it must not get dull)
    for (int i = 0; i + 8 <= n; i += 4) { int l = 0; for (int k = 0; k < 8; k++) l |= o->notes[i + k].frets; m->lanes8 += BIT(l), m->lanes8n++; }
    // one part's notes in turn (whoever's between)
    int last[16]; for (int i = 0; i < 16; i++) last[i] = -1;
    for (int i = 0; i < n; i++) {
        int k = a[i].part & 15, p = last[k];
        last[k] = i;
        if (p < 0 || a[i].sound < 0 || a[p].sound < 0 || a[i].part == PART_DRUMS || a[i].fill || a[p].fill) continue;
        int64_t g = a[i].t - a[p].t;
        if (g > 700000 || a[i].chord || a[p].chord) continue;
        int ds = a[i].sound - a[p].sound, dl = a[i].lane - a[p].lane;
        if (!ds) { if (g > 215000) m->slow_n++, m->slow_move += dl != 0; }
        else { if (dl * ds > 0) m->up++; else if (dl * ds < 0) m->down++; else m->flat++; m->jn++; m->jump += abs(dl) - abs(ds) > 1; }
    }
    // chugs: four and more of one sound from one part, its notes less than 215 ms apart: how many lanes they go over
    for (int i = 0; i < n; i++) {
        if (a[i].fill || a[i].part == PART_DRUMS || a[i].sound < 0) continue;
        int cnt = 1, j = i, lanes = 1 << a[i].lane;
        for (int q = i + 1; q < n && a[q].t - a[j].t < 215000; q++) {
            if (a[q].part != a[i].part) continue;
            if (a[q].sound != a[i].sound) break;
            j = q, cnt++, lanes |= 1 << a[q].lane;
        }
        if (cnt >= 4) m->chug_lanes += BIT(lanes) * cnt, m->chug_n += cnt;
        if (j > i) i = j;
    }
    // bars that come back: the whole of it, and with up to a quarter of it changed
    int nb = 0; for (int b = 0; b < c->beat_count; b++) nb += c->beats[b].kind == 0;
    int * st = malloc(sizeof(int) * (size_t)(nb + 2)); int64_t * bt = malloc(sizeof(int64_t) * (size_t)(nb + 2)); nb = 0;
    for (int b = 0, at = 0; b < c->beat_count; b++) if (c->beats[b].kind == 0) { int64_t t = c->beats[b].time - 25000; while (at < n && a[at].t < t) at++; st[nb] = at, bt[nb++] = t; }
    st[nb] = n, bt[nb] = nb ? bt[nb - 1] + 4000000 : 0;
    for (int b = 1; b < nb; b++) {
        int nn = st[b + 1] - st[b]; if (nn < 4) continue;
        int best = -1, bm = 0, bs = 0;
        for (int d = b - 1; d >= 0; d--) {
            int dn = st[d + 1] - st[d]; if (dn < 4) continue;
            int hit = 0, same = 0;
            for (int i = st[b], j = st[d]; i < st[b + 1] && j < st[d + 1];) {
                int64_t df = (a[i].t - bt[b]) - (a[j].t - bt[d]);
                if (df > 14000) j++; else if (df < -14000) i++;
                else { if (a[i].part == a[j].part && a[i].sound == a[j].sound) hit++, same += a[i].lane == a[j].lane && a[i].chord == a[j].chord; i++, j++; }
            }
            int big = nn > dn ? nn : dn;
            if (hit * 4 >= big * 3 && hit > bm) bm = hit, best = d, bs = same;
            if (hit == big) break;
        }
        if (best < 0) continue;
        int big = nn > st[best + 1] - st[best] ? nn : st[best + 1] - st[best];
        if (bm == big) m->riff += bs, m->riff_n += bm; else m->near += bs, m->near_n += bm;
    }
    free(st), free(bt), free(a);
}
int main(int argc, char ** argv)
{
    int k = 1; bool v = !strcmp(argv[k], "-v"); k += v;
    int diff = atoi(argv[k++]), lanes = atoi(argv[k++]), songs = 0; M all = {0}; double nps = 0, rep = 0, cho = 0;
    for (; k < argc; k++) {
        char path[1024]; snprintf(path, sizeof(path), "%s/notes.vhc", argv[k]);
        FILE * f = fopen(path, "rb"); if (!f) continue; fclose(f);
        Chart * c = chart_load(path); if (!c) continue;
        int ns; ArcSung * s = sung_read(argv[k], &ns); ArcChart o;
        if (arcade_make(c, diff, lanes == 4, true, s, ns, NULL, 0, &o)) {
            M m = {0}; measure(c, &o, diff, &m); songs++;
            double busy = 0; int r = 0, ch = 0;
            for (int i = 0; i < o.count; i++) { ch += BIT(o.notes[i].frets) > 1; if (i) { int64_t g = (int64_t)o.notes[i].time - o.notes[i-1].time; busy += g < 1500000 ? g / 1e6 : 0; r += o.notes[i].frets == o.notes[i-1].frets && g < 260000; } }
            nps += o.count / (busy > 1 ? busy : 1), rep += 100.0 * r / o.count, cho += 100.0 * ch / o.count;
            for (size_t q = 0; q < sizeof(M) / sizeof(double); q++) ((double *)&all)[q] += ((double *)&m)[q];
            if (v) printf("%-46.46s drum %3.0f%% | up-is-up %3.0f%% against %2.0f%% | chug %.1f lanes | riffs %3.0f%%, near ones %3.0f%%\n", strrchr(argv[k], '/') + 1, 100 * m.drum_same / fmax(1, m.drum_n), 100 * m.up / fmax(1, m.jn), 100 * m.down / fmax(1, m.jn), m.chug_lanes / fmax(1, m.chug_n), 100 * m.riff / fmax(1, m.riff_n), 100 * m.near / fmax(1, m.near_n));
            free(o.notes), free(o.src), free(o.lead), free(o.sp);
        }
        free(s); chart_free(c);
    }
    printf("%d songs, difficulty %d, %d lanes: %.2f notes a second, %.1f%% repeats, %.1f%% chords\n", songs, diff, lanes, nps / songs, rep / songs, cho / songs);
    printf("  ON ITS OWN KEY: the lead %.1f%%, under it %.1f%%   ON ANOTHER SOUND'S KEY: the lead %.1f%%, under it %.1f%%\n", 100 * all.own / all.own_n, 100 * all.wown / all.wown_n, 100 * all.wrong / all.own_n, 100 * all.wwrong / all.wown_n);
    printf("  the same sound at the same place in the beat on one lane: the lead's %.1f%%, what's under it %.1f%%\n  any eight notes go over %.2f lanes\n", 100 * all.place_l / all.place_ln, 100 * all.place / all.place_n, all.lanes8 / all.lanes8n);
    printf("  the lead changes hands every %.1f bars: %.0f%% as a section starts, %.0f%% on its fours, %.0f%% on its twos, %.0f%% on an odd bar; %.0f%% of the turns are two bars or less\n", all.bars / all.ch, 100 * all.chsec / all.ch, 100 * all.ch4 / all.ch, 100 * all.ch2 / all.ch, 100 * all.ch1 / all.ch, 100 * all.shortst / all.stre);
    printf("  a companion's drum on its own lane through a stretch %.1f%%\n  the lead: up is up %.1f%%, the wrong way %.1f%%, stays %.1f%% | jumps further than the sound does %.1f%%\n  a chug goes over %.2f lanes\n  a bar that comes back, note for note: %.1f%% of its lanes the same; with some of it changed: %.1f%% of what's the same (%.0f notes of those, %.0f of the whole ones)\n",
        100 * all.drum_same / all.drum_n, 100 * all.up / all.jn, 100 * all.down / all.jn, 100 * all.flat / all.jn, 100 * all.jump / all.jn, all.chug_lanes / all.chug_n, 100 * all.riff / all.riff_n, 100 * all.near / all.near_n, all.near_n, all.riff_n);
}
