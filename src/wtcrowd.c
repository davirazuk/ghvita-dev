// World Tour's crowd on its own venues: the zone's impostor billboards (<zone>.crq), each showing one of the zone's
// crowd models (<zone>_crowd.png, <zone>.crp: rendered by the import from the zone's crowd peds and their clips) in the
// crowd's mood, facing the lens about the upright as Billboard_Fast does, seen from the front or behind.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "disc.h"
#include "plat.h"
#include "wtcrowd.h"

enum { MAXQ = 1200, MAXM = 8, MOODS = 4 };

typedef struct {
    float p[3], hw, y0, y1, uv[4];
    uint32_t top, bot;          // baked colour (rgb, 0..255 each)
    uint8_t model;
    float phase;
} Q;

static struct {
    bool ok;
    int n;
    Q q[MAXQ];
    int cols, rows, cw, ch, frames, views, moods;
    float per[MAXM][MOODS];
    Tex * tex;
    char zone[32];
} C;

void wtcrowd_free(void)
{
    if (C.tex)
        tex_free(C.tex);
    memset(&C, 0, sizeof(C));
}

bool wtcrowd_load(const char * zone)
{
    if (zone && C.ok && !strcmp(zone, C.zone))
        return true;
    wtcrowd_free();
    const char * vd = disc_venue_dir();
    if (!zone || !vd)
        return false;
    snprintf(C.zone, sizeof(C.zone), "%s", zone);
    char path[700], line[300];
    snprintf(path, sizeof(path), "%s%s.crp", vd, zone);
    plat_wait_asset(path);      // the page's venue pack
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    while (fgets(line, sizeof(line), f)) {
        int m, md;
        float per;
        if (line[0] == 'G')
            sscanf(line + 2, "%d %d %d %d %d %d %d", &C.cols, &C.rows, &C.cw, &C.ch, &C.frames, &C.views, &C.moods);
        else if (line[0] == 'M' && sscanf(line + 2, "%d %d %f", &m, &md, &per) == 3 && m >= 0 && m < MAXM && md >= 0 && md < MOODS)
            C.per[m][md] = per > 0.1f ? per : 1;
    }
    fclose(f);
    snprintf(path, sizeof(path), "%s%s.crq", vd, zone);
    plat_wait_asset(path);
    f = fopen(path, "r");
    if (!f)
        return false;
    while (C.n < MAXQ && fgets(line, sizeof(line), f)) {
        Q * q = &C.q[C.n];
        float t[3], b[3];
        int slot;
        if (sscanf(line, "%f %f %f %f %f %f %d %f %f %f %f %f %f %f %f %f %f", &q->p[0], &q->p[1], &q->p[2], &q->hw, &q->y0, &q->y1,
                   &slot, &q->uv[0], &q->uv[1], &q->uv[2], &q->uv[3], &t[0], &t[1], &t[2], &b[0], &b[1], &b[2]) != 17)
            continue;
        // the atlas' slots: three across, two down (crowd1..3 above, 4..6 below)
        int m = (slot / 4) * 3 + slot % 4;
        q->model = (uint8_t)(m < MAXM ? m : 0);
        q->top = q->bot = 0;
        for (int c = 0; c < 3; c++) {
            q->top |= (uint32_t)(t[c] * 255) << (8 * c);
            q->bot |= (uint32_t)(b[c] * 255) << (8 * c);
        }
        uint32_t h = (uint32_t)(C.n + 13) * 2654435761u;
        q->phase = (h >> 8 & 1023) / 1024.0f;
        C.n++;
    }
    fclose(f);
    snprintf(path, sizeof(path), "%s%s_crowd.png", vd, zone);
    C.tex = C.n && C.cols > 0 && C.frames > 0 ? tex_load(path, 0) : NULL;
    C.ok = C.tex != NULL;
    plat_log("wtcrowd: %s: %d in the crowd%s", zone, C.n, C.ok ? "" : " (no pictures)");
    return C.ok;
}

bool wtcrowd_ready(void)
{
    return C.ok;
}

static uint32_t shade(uint32_t base, const float tint[3], float lift)
{
    uint32_t o = 0xFF000000u;
    for (int c = 0; c < 3; c++) {
        float v = ((base >> (8 * c)) & 255) / 255.0f * tint[c] + lift * tint[c];
        int x = (int)(v * 255);
        o |= (uint32_t)(x > 255 ? 255 : x < 0 ? 0 : x) << (8 * c);
    }
    return o;
}

void wtcrowd_draw(const Band3DDraw * cam, double t, double beat, double beat_len, int mood, const float tint[3], const float stage[3], float bounce)
{
    if (!C.ok)
        return;
    // Their clips go round in the song's beats, a whole number of them each, so arms go up and come down with it. (Each ran at its own second or two from
    // its own start: a floor of people none of whom heard the music.) Won over, they start on the beat, give or take a tenth; else anywhere in it
    float per_beat[MAXM];
    bool in_time = true;
#ifndef __vita__
    static int own = -1;
    if (own < 0)
        own = getenv("GHV_CROWDFREE") != NULL;          // tests: as they were
    in_time = !own;
#endif
    float right[3], up[3], back[3];
    band3d_cam_axes(cam, right, up, back);
    float rl = sqrtf(right[0] * right[0] + right[2] * right[2]) + 1e-6f, rx = right[0] / rl, rz = right[2] / rl;
    float eye[3];
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] + back[c] * cam->cam_dist;
    static float P[MAXQ * 4][3], UV[MAXQ * 4][2];
    static uint32_t CO[MAXQ * 4];
    int n = 0;
    mood = mood < 0 ? 0 : mood >= C.moods ? C.moods - 1 : mood;
    for (int m = 0; m < MAXM; m++) {
        const float per = C.per[m][mood] > 0 ? C.per[m][mood] : 1;
        per_beat[m] = 1 / fmaxf(1, floorf(per / (float)fmax(beat_len, 0.2) + 0.5f));
    }
    // (and lean with it from side to side, over two beats, each a little after the last)
    const float lean = in_time ? 0.012f + 0.05f * bounce : 0;
    double two = beat * 0.25;
    two -= (double)(int)two;
    const float ls = sinf((float)two * 6.2831853f), lc = cosf((float)two * 6.2831853f);
    float aw = (float)(C.cols * C.cw), ah = 64;
    while (ah < C.rows * C.ch)
        ah *= 2;
    for (int i = 0; i < C.n; i++) {
        const Q * q = &C.q[i];
        // ahead of the lens only
        float dx = q->p[0] - eye[0], dz = q->p[2] - eye[2];
        if (dx * -back[0] + dz * -back[2] < 1.2f)
            continue;                   // (at the lens: one billboard filled the picture)
        {
            // nobody stood across the line to who the shot is on: the band's own shots from the floor (the whole band
            // in a line, House of Blues) looked at the backs of the front rows. Measured in 3D, so World Tour's shots
            // over the crowd, heads low in the picture, keep their heads
            float tx = -cam->pos[0] - eye[0], ty = -cam->pos[1] - eye[1], tz = -cam->pos[2] - eye[2];
            float tl = sqrtf(tx * tx + ty * ty + tz * tz) + 1e-6f;
            float cy = (q->y0 + q->y1) * 0.5f - eye[1];
            float along = (dx * tx + cy * ty + dz * tz) / tl;
            float px = dx - tx / tl * along, py = cy - ty / tl * along, pz = dz - tz / tl * along;
            float off = sqrtf(px * px + py * py + pz * pz), half = (q->y1 - q->y0) * 0.5f;
            if (along > 0 && along < tl - 0.5f && off < half + 0.25f)
                continue;
        }
        // seen from the front (they face the stage) or from behind
        float sx = stage[0] - q->p[0], sz = stage[2] - q->p[2];
        int view = C.views > 1 && (-dx * sx + -dz * sz) < 0 ? 1 : 0;
        // its clip's bounce, each member its own way into it
        float per = C.per[q->model][mood] > 0 ? C.per[q->model][mood] : 1;
        double u = t / per + q->phase;
        if (in_time) {
            const float pb = per_beat[q->model], ph = q->phase / pb, whole = (float)(int)ph;     // (which of its beats they're on, and how far into it)
            u = beat * pb + (mood >= 2 ? whole + (ph - whole) * 0.14f : ph) * pb;
        }
        u -= (double)(int)u;            // (fmod's a loop over the bits of a double on the Vita, 130 of them a frame)
        u += u < 0 ? 1 : 0;
        int fr = (int)((float)u * C.frames) % C.frames;
        int cell = ((q->model * C.views + view) * C.moods + mood) * C.frames + fr;
        float cu = (float)((cell % C.cols) * C.cw), cv = (float)((cell / C.cols) * C.ch);
        float u0 = (cu + q->uv[0] * C.cw) / aw, u1 = (cu + q->uv[2] * C.cw) / aw;
        float v0 = (cv + q->uv[1] * C.ch) / ah, v1 = (cv + q->uv[3] * C.ch) / ah;
        uint32_t ct = shade(q->top, tint, 0.25f), cb = shade(q->bot, tint, 0.2f);
        // a hop on the beat, each one a little before or after the next (a whole floor jumping at once is a machine)
        float hop = 0;
        if (bounce > 0) {
            // (|sin(pi b)| by Bhaskara's fraction: within two thousandths of it)
            double b = beat + q->phase * 0.3;
            b -= (double)(int)b;
            const float h = (float)(b < 0 ? b + 1 : b), hh = h * (1 - h);
            hop = bounce * 0.09f * 16 * hh / (5 - 4 * hh);
        }
        float y0 = q->y0 + hop, y1 = q->y1 + hop;
        const float over = lean * (ls + (0.6f * q->phase - 0.3f) * lc), tx_ = rx * over, tz_ = rz * over;       // (sin(a + d) for a small d)
        const float c4[4][3] = {{q->p[0] - rx * q->hw + tx_, y1, q->p[2] - rz * q->hw + tz_}, {q->p[0] + rx * q->hw + tx_, y1, q->p[2] + rz * q->hw + tz_},
                                {q->p[0] + rx * q->hw, y0, q->p[2] + rz * q->hw}, {q->p[0] - rx * q->hw, y0, q->p[2] - rz * q->hw}};
        const float uq[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        for (int v = 0; v < 4; v++) {
            memcpy(P[n * 4 + v], c4[v], 12);
            memcpy(UV[n * 4 + v], uq[v], 8);
            CO[n * 4 + v] = v < 2 ? ct : cb;
        }
        n++;
    }
    if (n)
        band3d_quads(cam, C.tex, (const float (*)[3])P, (const float (*)[2])UV, CO, n);
}

bool wtcrowd_hand(uint32_t n, float p[3])
{
    if (!C.ok || C.n < 1)
        return false;
    const Q * q = &C.q[n % (uint32_t)C.n];
    p[0] = q->p[0], p[1] = q->y0 + (q->y1 - q->y0) * 0.86f, p[2] = q->p[2];
    return true;
}
