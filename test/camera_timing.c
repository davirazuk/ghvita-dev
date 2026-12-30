// cc -O1 -Isrc -ffunction-sections -fdata-sections -Wl,--gc-sections test/camera_timing.c src/ownshots.c -lm -o /tmp/camera_timing
// Exercise the director with a single synthetic cut and two cameras.
#include <assert.h>
#include "wtcam.c"
int main(void)
{
    Cut one = {.len_ms = 1500};
    cuts = &one;
    ncuts = 1;
    W.shot[0].ncam = 2;
    W.shot[0].cam[0].hfov = 70;
    int kinds[] = {CT_PAN, CT_QUICK, CT_STEP, CT_THREEPOS, CT_FOURPOS, CT_ZOOM2};
    for (int k = 0; k < 6; k++) {
        W.shot[0].ctl = kinds[k];
        for (int ms = 700; ms <= 5000; ms += 100) {
            one.len_ms = ms;
            WtView v;
            float prev = 0;
            for (int n = 0; n <= 100; n++) {
                assert(wtcam_view(ms * n / 100000., &v));
                assert(isfinite(v.fov_scale) && v.fov_scale > 0);
                assert(v.u >= prev && v.u <= 1);
                prev = v.u;
            }
            if (kinds[k] == CT_ZOOM2)
                assert(v.fov_scale < 0.8f);
            else
                assert(v.u > .99f);
        }
    }
    puts("264 camera timing checks passed");
}
