// cc -O1 -Isrc -ffunction-sections -fdata-sections -Wl,--gc-sections test/venue_sweep.c -lm -o /tmp/venue_sweep
#include <assert.h>
#include "lightshow.c"
int main(void)
{
    ls.nbeams = 1;
    LsBeam base = {.pos = {-3, 5, 1}, .dir = {0, -1, 0}, .r1 = 2, .col = {.7, .8, .9}};
    for (int mood = 0; mood < LS_MOODS; mood++) {
        ls.mood_now = mood;
        float min = 1, max = -1;
        for (int i = 0; i < 960; i++) {
            ls.beams[0] = base;
            ls_sweep(i / 60., 1, i > 480);
            LsBeam b = ls.beams[0];
            if (mood == LS_BLACKOUT || mood == LS_STROBE || mood == LS_SILHOUETTE) {
                assert(!memcmp(&b, &base, sizeof(b)));
                continue;
            }
            assert(fabsf(b.dir[0] * b.dir[0] + b.dir[1] * b.dir[1] - 1) < .00001);
            min = fminf(min, b.dir[0]);
            max = fmaxf(max, b.dir[0]);
            for (int j = 0; j < 3; j++)
                assert(b.col[j] >= 0 && b.col[j] <= 1);
            assert(b.r1 >= 1.87 && b.r1 <= 2.25);
        }
        if (mood != LS_BLACKOUT && mood != LS_STROBE && mood != LS_SILHOUETTE)
            assert(max - min > .3);
    }
    puts("14 lighting modes x 960 frames passed");
}
