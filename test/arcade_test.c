// Arcade's charter over song folders, checked against what two hands can play. Seconds for a whole library:
//   gcc -O2 -Isrc test/arcade_test.c src/arcade.c src/chart.c -lm -o /tmp/arcade_test && /tmp/arcade_test ~/GHVita/songs/*
// A line per broken rule, then the averages; exit 1 if any broke. -v: a line a song
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arcade.h"

void plat_log(const char * f, ...)
{
    (void)f;
}

static ArcSung * sung_read(const char * dir, int * n)
{
    char path[1024], line[300];
    static int st[20000], ln[20000], pi[20000];
    int c = 0;
    *n = 0;
    snprintf(path, sizeof(path), "%s/vocals.vhv", dir);
    FILE * f = fopen(path, "r");
    if (!f)
        return NULL;
    while (c < 20000 && fgets(line, sizeof(line), f))
        if (line[0] == 'N' && sscanf(line + 1, "%d %d %d", &st[c], &ln[c], &pi[c]) == 3 && pi[c] > 0 && st[c] >= 0 &&
            st[c] < 2100000 && !strpbrk(line, "#^$"))
            c++;
    fclose(f);
    ArcSung * s = calloc((size_t)c + 1, sizeof(*s));
    for (int i = 0; s && i < c; i++) {
        // (its height among the notes near it: the phrases aren't read here)
        int lo = pi[i], hi = pi[i];
        for (int k = i - 6 < 0 ? 0 : i - 6; k < c && k < i + 6; k++)
            lo = pi[k] < lo ? pi[k] : lo, hi = pi[k] > hi ? pi[k] : hi;
        s[i] = (ArcSung){st[i] * 1000, (uint32_t)ln[i] * 1000, hi > lo ? (float)(pi[i] - lo) / (hi - lo) : 0.5f};
    }
    *n = s ? c : 0;
    return s;
}

int main(int argc, char ** argv)
{
    bool verbose = argc > 1 && !strcmp(argv[1], "-v");
    int bad = 0, songs = 0;
    double all_nps = 0, all_rep = 0, all_ch = 0;
    for (int a = verbose ? 2 : 1; a < argc; a++) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/notes.vhc", argv[a]);
        FILE * f = fopen(path, "rb");
        if (!f)
            continue;
        fclose(f);
        Chart * c = chart_load(path);
        if (!c)
            continue;
        int ns;
        ArcSung * s = sung_read(argv[a], &ns);
        for (int v = 0; v < 8; v++) {
            int diff = v & 3, lanes = v & 4 ? 4 : 5;
            ArcChart o;
            if (!arcade_make(c, diff, lanes == 4, true, s, ns, NULL, 0, &o))
                continue;
            int run = 1, reps = 0, chords = 0, worst_run = 1, keys = 0, spam = 0, under = 0, order = 0, lane = 0;
            double busy = 0;
            for (int i = 0; i < o.count; i++) {
                const Note * n = &o.notes[i], * p = n - 1;
                chords += __builtin_popcount(n->frets) > 1;
                lane += !n->frets || n->frets >> lanes;
                for (int k = i - 1; k >= 0 && k > i - 24; k--)      // a held key pressed again
                    under += o.notes[k].len > 0 && (int64_t)o.notes[k].time + o.notes[k].len > n->time - 40000 && (o.notes[k].frets & n->frets);
                if (!i)
                    continue;
                int64_t g = (int64_t)n->time - p->time;
                order += g <= 0;
                busy += g < 1500000 ? g / 1e6 : 0;
                if (n->frets == p->frets && g < 260000)
                    run++, reps++;
                else
                    run = 1;
                worst_run = run > worst_run ? run : worst_run;
                keys += g < 125000 && (n->frets & p->frets);
                spam += g < 225000 && __builtin_popcount(n->frets) > 1 && __builtin_popcount(p->frets) > 1;
            }
            const char * name = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
            double nps = o.count / (busy > 1 ? busy : 1);
            if (worst_run > 4 || keys || spam || under || order || lane) {
                printf("BAD %s (%d lanes, difficulty %d): run %d on a key, %d too fast on a key, %d chord spam, %d under a hold, "
                       "%d out of order, %d off the board\n", name, lanes, diff, worst_run, keys, spam, under, order, lane);
                bad++;
            }
            if (v == 3) {
                songs++, all_nps += nps, all_rep += 100.0 * reps / o.count, all_ch += 100.0 * chords / o.count;
                if (verbose)
                    printf("%-60.60s %5d notes %5.2f/s %4.1f%% repeats %4.1f%% chords\n", name, o.count, nps, 100.0 * reps / o.count,
                           100.0 * chords / o.count);
            }
            free(o.notes), free(o.src), free(o.lead), free(o.sp);
        }
        free(s);
        chart_free(c);
    }
    printf("arcade: %d songs at Expert, %.2f notes a second, %.1f%% repeats, %.1f%% chords; %d broken\n", songs, songs ? all_nps / songs : 0,
           songs ? all_rep / songs : 0, songs ? all_ch / songs : 0, bad);
    return bad != 0;
}
