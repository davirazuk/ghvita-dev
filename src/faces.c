// A face for each rocker in the Rockers screen's row, where World Tour's cast had their names in small letters. Each is their own model's head, photographed
// straight on in the pose it was built in, the first time their row comes up; kept in tmp/faces_1.bin, small and squeezed, and never taken again.
// The file: "GHVFACE1", then a face after another: a name of 32, the squeezed length, the bytes (SIDE x SIDE, four a pixel)
#include "faces.h"
#include "band3d.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>
#ifdef _WIN32
#include "wincompat.h"
#endif

enum { SIDE = 128, MOST = 128 };
static struct { char name[32]; Tex * t; } face[MOST];
static int faces = -1;

static void path_of(char * p, size_t n)
{
    snprintf(p, n, "%stmp", plat_data_dir());
    mkdir(p, 0777);
    snprintf(p, n, "%stmp/faces_1.bin", plat_data_dir());
}

static void add(const char * name, const uint8_t * px)
{
    if (faces >= MOST)
        return;
    snprintf(face[faces].name, sizeof(face[faces].name), "%s", name);
    face[faces].t = px ? tex_rgba(px, SIDE, SIDE, 0) : NULL;
    faces++;
}

static void read_all(void)
{
    faces = 0;
    char p[600], head[8];
    path_of(p, sizeof(p));
    FILE * f = fopen(p, "rb");
    if (!f)
        return;
    uint8_t * px = malloc(SIDE * SIDE * 4);
    bool ok = px && fread(head, 1, 8, f) == 8 && !memcmp(head, "GHVFACE1", 8);
    while (ok && faces < MOST) {
        char name[33] = "";
        uint32_t n = 0;
        if (fread(name, 1, 32, f) != 32 || fread(&n, 4, 1, f) != 1 || !n || n > SIDE * SIDE * 5)
            break;
        uint8_t * z = malloc(n);
        uLongf out = SIDE * SIDE * 4;
        const bool good = z && fread(z, 1, n, f) == n && uncompress(px, &out, z, n) == Z_OK && out == SIDE * SIDE * 4;
        free(z);
        if (!good)
            break;                      // (cut short: the rest are taken again)
        add(name, px);
    }
    free(px);
    fclose(f);
}

bool faces_can(void)
{
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    return false;
#else
    static int can = -1;
    if (can < 0) {
        Tex * t = gfx_target_new_clear(SIDE * 2, SIDE * 2);
        can = t != NULL;
        tex_free(t);
    }
    return can > 0;
#endif
}

static int find(const char * who)
{
    if (faces < 0)
        read_all();
    for (int i = 0; i < faces; i++)
        if (!strcmp(face[i].name, who))
            return i;
    return -1;
}

Tex * face_of(const char * who)
{
    const int i = find(who);
    return i < 0 ? NULL : face[i].t;
}

bool face_known(const char * who)
{
    return find(who) >= 0 || faces >= MOST;
}

bool face_take(const char * who, const char * model)
{
    if (face_known(who))
        return face_of(who) != NULL;
    Band3D * m = band3d_load(model, 0);
    Tex * t = m ? gfx_target_new_clear(SIDE * 2, SIDE * 2) : NULL;
    uint8_t * big = malloc(SIDE * SIDE * 16), * px = malloc(SIDE * SIDE * 4);
    bool ok = m && t && big && px;
    if (ok) {
        Band3DDraw d = {0};
        d.stamp = plat_now_us() / 1e6;
        d.hands.ga = -1;
        d.cx = SCREEN_W / 2.0f, d.cy = SCREEN_H / 2.0f, d.ppm = 200, d.cam_dist = 6;
        d.key[0] = -0.5f, d.key[1] = 0.45f, d.key[2] = 0.75f;
        for (int c = 0; c < 3; c++)
            d.top[c] = d.bot[c] = 1.32f;
        d.fill = 0.5f, d.spec = 0.35f, d.tint = 0xffffffffu;
        float * live = band3d_live(m);
        const int n = band3d_bones(m);
        for (int b = 0; live && b < n; b++) {
            static const float as_built[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            memcpy(live + b * 12, as_built, sizeof(as_built));
        }
        if (live) {
            band3d_live_done(m, live, n);
            d.live = live, d.fa = d.fb = BAND3D_LIVE;
        }
        // (once to have them posed, to see where the head came)
        for (int pass = 0; pass < 2 && ok; pass++) {
            ok = gfx_target_begin(t);
            if (!ok)
                break;
            gfx_target_across(SCREEN_W / 2.0f - SCREEN_H / 2.0f, SCREEN_W / 2.0f + SCREEN_H / 2.0f);
            band3d_begin(true);
            band3d_draw(m, &d);
            band3d_end();
            gfx_target_end(t);
            float at[3];
            if (!pass) {
                // (turned a little first: they turn about where they stand, and the head goes with it)
                d.yaw = 0.30f;
                ok = band3d_placed(m, &d, 0, at);
                for (int c = 0; c < 3 && ok; c++)
                    d.pos[c] -= at[c];
                d.pos[1] -= 0.045f;
                d.ppm = SCREEN_H / 0.43f;
                d.cam_dist = 3.5f;
            }
        }
        gfx_2d();
        ok = ok && gfx_target_read(t, big);
        // (halved: its edges soft where the card gave none)
        for (int y = 0; y < SIDE && ok; y++)
            for (int x = 0; x < SIDE; x++) {
                int s[4] = {0, 0, 0, 0};
                for (int k = 0; k < 4; k++) {
                    const uint8_t * q = big + (((size_t)(SIDE - 1 - y) * 2 + (size_t)(k >> 1)) * SIDE * 2 + (size_t)x * 2 + (size_t)(k & 1)) * 4;
                    for (int c = 0; c < 3; c++)
                        s[c] += q[c] * q[3];
                    s[3] += q[3];
                }
                uint8_t * o = px + ((size_t)y * SIDE + (size_t)x) * 4;
                for (int c = 0; c < 3; c++)
                    o[c] = (uint8_t)(s[3] ? s[c] / s[3] : 0);
                o[3] = (uint8_t)(s[3] / 4);
            }
    }
    tex_free(t);
    band3d_free(m);
    add(who, ok ? px : NULL);
    if (ok) {
        uLongf n = compressBound(SIDE * SIDE * 4);
        uint8_t * z = malloc(n);
        char p[600], name[32] = "";
        path_of(p, sizeof(p));
        snprintf(name, sizeof(name), "%s", who);
        FILE * f = z && compress2(z, &n, px, SIDE * SIDE * 4, 6) == Z_OK ? fopen(p, "ab") : NULL;
        if (f) {
            const uint32_t len = (uint32_t)n;
            fseek(f, 0, SEEK_END);
            if (ftell(f) == 0)
                fwrite("GHVFACE1", 1, 8, f);
            fwrite(name, 1, 32, f);
            fwrite(&len, 4, 1, f);
            fwrite(z, 1, n, f);
            fclose(f);
        }
        free(z);
    }
    free(big);
    free(px);
    return ok;
}
