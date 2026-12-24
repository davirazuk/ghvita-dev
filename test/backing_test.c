// The parts made for whoever a chart has nothing for (src/backing.c): over every chart given, that there is one, in order, no faster than anybody plays, and gone where the song is.
//   gcc -O1 -g -fsanitize=address,undefined -Isrc -o /tmp/bt test/backing_test.c src/backing.c src/chart.c -lm && /tmp/bt <notes.vhc>..
#include "backing.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
void plat_log(const char * f, ...) { (void)f; }
int main(int n, char ** v)
{
    static const int part[3] = {PART_GUITAR, PART_BASS, PART_DRUMS};
    static const char * const name[3] = {"guitar", "bass", "drums"};
    int bad = 0;
    double sum[3] = {0};
    int made[3] = {0};
    for (int i = 1; i < n; i++) {
        Chart * c = chart_load(v[i]);
        if (!c)
            continue;
        for (int k = 0; k < 3; k++) {
            Part * p = backing_part(c, part[k]);
            int others = 0;
            for (int j = 0; j < c->part_count; j++)
                others += c->parts[j].part != part[k] && c->parts[j].part != PART_VOCALS && c->parts[j].note_count > 0;
            if (!p && !others)
                continue;               // (it's the only one there is: its own)
            if (!p) {
                printf("none: %s for %s\n", name[k], v[i]);
                bad++;
                continue;
            }
            int fast = 0, off = 0;
            for (int j = 1; j < p->note_count; j++) {
                off += p->notes[j].time <= p->notes[j - 1].time;
                fast += p->notes[j].time - p->notes[j - 1].time < 55000;
            }
            const double len = (p->notes[p->note_count - 1].time - p->notes[0].time) / 1e6, nps = p->note_count / (len > 1 ? len : 1);
            sum[k] += nps, made[k]++;
            if (off || fast > p->note_count / 4 || nps > 11 || nps < 0.15) {
                printf("odd: %s for %s: %d notes, %.1f a second, %d out of order, %d too quick\n", name[k], v[i], p->note_count, nps, off, fast);
                bad++;
            }
            backing_free(p);
        }
        chart_free(c);
    }
    for (int k = 0; k < 3; k++)
        printf("%s: %d made, %.1f notes a second\n", name[k], made[k], made[k] ? sum[k] / made[k] : 0);
    return bad != 0;
}
