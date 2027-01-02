// The extras' ladder (extras_judge in src/game.c) on made-up devices: what each level costs there (ms), scenes that come and go, a card's read now and then, a screen of 60 a second. What it's for: a
// steady 60 wherever it can be had, nothing let go of where that isn't what's wrong, no going up and down all song.
//   sed -n '/^\/\/ The extras. level, asked/,/^\/\/ On a screen of 144/p' src/game.c > /tmp/pace.inc
//   gcc -O2 -w -DPACE_INC='"/tmp/pace.inc"' test/pace_judge.c -o /tmp/pace -lm && /tmp/pace
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LITE_MAX 6
#include PACE_INC
static double rnd(void) { return rand() / (double)RAND_MAX; }
typedef struct { const char * name; double cost[7], swing, spike, hitch; bool cpu; double late, level, steps; } Dev;      // (late, level, steps: the most there may be, on average)
static const Dev dev[] = {
    {"a strong phone", {7, 6, 5.5, 5, 4.5, 4, 3}, 0.15, 0.3, 0.0005, false, 3, 0.2, 1},
    {"a Vita, just over", {16.2, 15.2, 14.2, 13.2, 12, 10.5, 8}, 0.10, 0.25, 0.0012, true, 25, 4, 14},
    {"a Vita, well over", {19, 17.5, 16.3, 15, 13.5, 12, 8}, 0.10, 0.25, 0.0012, true, 20, 5, 10},
    {"a middling phone", {21, 18, 14.5, 11, 9, 8, 6}, 0.15, 0.3, 0.0008, false, 14, 3.5, 10},
    {"a weak phone", {38, 33, 26, 19, 16, 9.5, 9}, 0.12, 0.25, 0.001, false, 30, 5.9, 12},
    {"a slow card only", {9, 8, 7, 6, 6, 5, 5}, 0.1, 0.2, 0.02, true, 80, 1.2, 11}};
int main(void)
{
    int bad = 0;
    for (size_t d = 0; d < sizeof(dev) / sizeof(dev[0]); d++) {
        double lates = 0, lvl = 0, steps = 0;
        int kept = 0;
        const int songs = 20;
        const long long tgt = 16667;
        for (int s = 0; s < songs; s++) {
            srand(77 + s);
            Extras e;
            memset(&e, 0, sizeof(e));
            int level = kept, n = 0, late = 0, hist[7] = {0};
            long long sum = 0;
            double work = 0, scene = 1, until = 0, hot = 0;
            for (int f = 0; f < 60 * 200; f++) {
                const double t = f / 60.0;
                if (t > until)
                    scene = 1 + dev[d].swing * (2 * rnd() - 1), until = t + 2 + 4 * rnd(), hot = rnd() < 0.15 ? dev[d].spike : 0;
                double c = dev[d].cost[level] * (scene + hot) * (1 + 0.05 * (rnd() + rnd() - 1));
                const double w = dev[d].cpu ? c : c * 0.5;
                if (rnd() < dev[d].hitch)
                    c += 10 + 20 * rnd();
                const long long dt = (long long)(ceil(c / 16.667 - 1e-9) * 16667);
                const bool l = dt > tgt * 5 / 4;
                sum += dt, late += l, n++, work += w, hist[level]++, lates += l && f > 120, lvl += level;
                if (n >= 30 || extras_quick(&e, sum, n, late, tgt)) {
                    const long long avg = sum / n;
                    const int most = avg < tgt * 125 / 100 ? LITE_MAX - 1 : LITE_MAX;
                    e.level = level;
                    extras_judge(&e, avg, n, late, tgt, level > most ? level : most, (long long)(work / n * 1000));
                    steps += e.level != level, level = e.level, sum = n = late = 0, work = 0;
                }
            }
            int top = 0;
            for (int k = 0; k < 7; k++)
                top = hist[k] > hist[top] ? k : top;
            kept = top > 5 ? 5 : top;
        }
        lates /= songs * (198 / 60.0), lvl /= songs * 12000.0, steps /= songs;
        const bool ok = lates <= dev[d].late && lvl <= dev[d].level && steps <= dev[d].steps;
        bad += !ok;
        printf("%-4s %-20s %5.2f late a minute, level %.1f on average, %.1f steps a song\n", ok ? "ok" : "NOT", dev[d].name, lates, lvl, steps);
    }
    return bad != 0;
}
