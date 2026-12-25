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
#include "crowd_boxes.inc"
#include "crowd_moves.inc"

enum { MAXQ = BAND3D_CROWD, MAXM = 8, MOODS = 4 };

typedef struct {
    float p[3], hw, y0, y1, uv[4];
    float iu, iv;               // one over how much of its cell it shows, across and down
    uint8_t top[3], bot[3];     // baked colour
    uint8_t model, rank;        // rank: who's left out first when there's room for fewer (any order that isn't theirs)
    float phase;
} Q;

static CrowdOne one_[MAXQ];             // the same, as people (crowd3d.c)
static struct {
    bool ok;
    int n;
    Q q[MAXQ];
    int cols, rows, cw, ch, frames, views, moods;
    float per[MAXM][MOODS];
    Tex * tex;
    char zone[32];
    const uint8_t (*box)[4];    // the part of its cell each clip's in (crowd_boxes.inc)
    const int8_t (*way)[8][2];  // and how it moves from one of its pictures to the next (crowd_moves.inc)
    int mood, mood_was;         // what they're feeling, what they were, and since which beat
    double mood_at;
    bool had_mood, ones;
    float ones_at[3];           // (the stage they were turned to)
    bool riders;                // (some of them are on boats)
    struct { float eye[3], back[3]; int keep; } shot[2];        // the shot each view had last, and how many of them it draws, of 256
} C;

static int by_z(const void * a, const void * b)
{
    const float x = ((const Q *)a)->p[2], y = ((const Q *)b)->p[2];
    return x < y ? -1 : x > y;
}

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
        for (int c = 0; c < 3; c++)
            q->top[c] = (uint8_t)(fminf(1, t[c]) * 255), q->bot[c] = (uint8_t)(fminf(1, b[c]) * 255);
        q->iu = 1 / fmaxf(0.01f, q->uv[2] - q->uv[0]), q->iv = 1 / fmaxf(0.01f, q->uv[3] - q->uv[1]);
        uint32_t h = (uint32_t)(C.n + 13) * 2654435761u;
        q->phase = (h >> 8 & 1023) / 1024.0f;
        q->rank = (uint8_t)(h >> 20);
        C.n++;
    }
    fclose(f);
    qsort(C.q, (size_t)C.n, sizeof(Q), by_z);           // (from the stage out: drawn from the lens out, whichever side it's on)
    for (size_t i = 0; i < sizeof(crowd_boxes) / sizeof(crowd_boxes[0]); i++)
        if (!strcmp(zone, crowd_boxes[i].zone) && C.cw == 48 && C.ch == 96 && C.views == 2 && C.moods == 4)
            C.box = crowd_boxes[i].box;
    for (size_t i = 0; i < sizeof(crowd_ways) / sizeof(crowd_ways[0]) && C.box && C.frames == 8; i++)
        if (!strcmp(zone, crowd_ways[i].zone))
            C.way = crowd_way[crowd_ways[i].way];
    snprintf(path, sizeof(path), "%s%s_crowd.png", vd, zone);
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    const int flags = 0;
#else
    const int flags = TEX_MIPMAP;       // (a thousand of them twenty pixels high: their arms came and went)
#endif
    C.tex = C.n && C.cols > 0 && C.frames > 0 ? tex_load(path, flags) : NULL;
    C.ok = C.tex != NULL;
    if (C.ok)
        crowd3d_load();
    plat_log("wtcrowd: %s: %d in the crowd%s", zone, C.n, C.ok ? "" : " (no pictures)");
    return C.ok;
}

// Each of them as somebody who stands there: their feet where the picture's were, as tall, turned to the stage (nobody quite the same way)
static void ones_make(const float stage[3], const struct Venue3D * venue)
{
    if (C.ones && !memcmp(C.ones_at, stage, sizeof(C.ones_at)))
        return;
    for (int i = 0; i < C.n; i++) {
        const Q * q = &C.q[i];
        CrowdOne * o = &one_[i];
        const float tall = q->y1 - q->y0, dx = stage[0] - q->p[0], dz = stage[2] - q->p[2];
        const uint32_t h = (uint32_t)(i + 7) * 2654435761u ^ (uint32_t)(int)(q->p[0] * 97) * 40503u ^ (uint32_t)(int)(q->p[2] * 89) * 30011u;
        // (the cell's a camera's picture of them, 2.594 m of it, their feet .8855 of the way down)
        o->p[0] = q->p[0], o->p[1] = q->y1 - tall * (0.8855f - q->uv[1]) * q->iv, o->p[2] = q->p[2];
        o->size = tall * q->iv / 2.594f;
        o->yaw = atan2f(-dx, -dz) + ((h >> 7 & 255) / 255.0f - 0.5f) * 0.7f;
        o->id = h, o->woman = q->model % 6 >= 4 || (h >> 16) % 5 == 0;
        o->ride = venue ? (uint8_t)venue3d_afloat(venue, o->p) : 0;
        C.riders |= o->ride != 0;
        crowd3d_meet(o);
    }
    memcpy(C.ones_at, stage, sizeof(C.ones_at)), C.ones = true;
}

static void ones_draw(const Band3DDraw * cam, const CrowdLook * look, const float right[3], const float up[3], const float back[3], const float eye[3], float k, int most)
{
    static const CrowdOne * see[MAXQ];
    static float tall[MAXQ];
    float mv[16];
    int n = 0;
    ones_make(look->stage, look->venue);
    // (whoever's on a boat goes up and down with it: it rocked under them, and they stood where they were, in the air by turns and in the deck)
    for (int i = 0; C.riders && look->venue && i < C.n; i++)
        if (one_[i].ride) {
            float now[3];
            venue3d_aboard(look->venue, one_[i].ride, one_[i].p, now);
            memcpy(one_[i].guest, now, sizeof(now));
        }
    // (nobody between the lens and who the shot is on)
    const float to[3] = {-cam->pos[0] - eye[0], -cam->pos[1] - eye[1], -cam->pos[2] - eye[2]}, tl = sqrtf(to[0] * to[0] + to[2] * to[2]) + 1e-6f, tx = to[0] / tl, tz = to[2] / tl;
    const float mx = SCREEN_W + gfx_over_x(), my = SCREEN_H + gfx_over_y(), lx = -gfx_over_x(), ly = -gfx_over_y();
    const int step = back[2] > 0 ? -1 : 1;
    for (int i = step > 0 ? 0 : C.n - 1; i >= 0 && i < C.n && n < most; i += step) {
        const CrowdOne * o = &one_[i];
        const float dx = o->p[0] - eye[0], dz = o->p[2] - eye[2], dy = o->p[1] + o->size - eye[1], far = -(dx * back[0] + dy * back[1] + dz * back[2]);
        if (far < 1.5f)
            continue;
        const float px = k / far, X = cam->cx + (dx * right[0] + dy * right[1] + dz * right[2]) * px, Y = cam->cy - (dx * up[0] + dy * up[1] + dz * up[2]) * px, r = 1.45f * o->size * px;
        if (X + r < lx || X - r > mx || Y + r < ly || Y - r > my)
            continue;
        // (whoever's bigger than the picture stands to one side of it: an arm of theirs went across the whole of it)
        if (px * o->size > 330 && fabsf(X - (lx + mx) / 2) < (mx - lx) * (px * o->size > 620 ? 0.36f : 0.25f))
            continue;
        const float along = dx * tx + dz * tz, off = fabsf(dx * tz - dz * tx);
        if (along > 0 && along < tl - 0.4f && off < 0.42f * o->size + 0.05f * along && eye[1] + to[1] * along / tl < o->p[1] + 2.0f * o->size)
            continue;
        see[n] = o, tall[n++] = 1.8f * o->size * px;
    }
    band3d_cam_matrix(cam, mv);
    crowd3d_draw(mv, eye, see, tall, n, look);
}

bool wtcrowd_ready(void)
{
    return C.ok;
}

// World Tour's audience is a floor of people. Its files have up to a thousand of them a venue (840 in the castle), and 128 were drawn, the first in the file
// the lens could see: the rest of every hall stood empty (the user: "crowd andn screen take a look at real world tour gameplay"). All of them now, or a
// device's share of them spread over the whole floor, in one draw, no more of each than the box they're in.
// Their light is World Tour's too: a dim one all round, and a strong one from the stage, onto the fronts they turn to it. So from the stage they're faces
// and hands, and from among them the dark shapes between the lens and the light
void wtcrowd_draw(const Band3DDraw * cam, double beat, double beat_len, int mood, const float all[3], const float from_stage[3], const float stage[3], float bounce, int most,
                  int view_n, const CrowdLook * look)
{
    if (!C.ok)
        return;
    // Their clips go round in the song's beats, a whole number of them each, so arms go up and come down with it. (Each ran at its own second or two from
    // its own start: a floor of people none of whom heard the music.) Won over, they start on the beat, give or take a tenth; else anywhere in it
    float per_beat[2][MAXM];            // (their mood's, and the one before)
    float right[3], up[3], back[3], eye[3];
    band3d_cam_axes(cam, right, up, back);
    const float rl = sqrtf(right[0] * right[0] + right[2] * right[2]) + 1e-6f, rx = right[0] / rl, rz = right[2] / rl;
    const float D = cam->cam_dist > 0.5f ? cam->cam_dist : 0.5f, k = cam->ppm * D;
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] + back[c] * D;
    if (look && crowd3d_ready()) {
        ones_draw(cam, look, right, up, back, eye, k, most);
        return;
    }
    static float P[MAXQ * 4][3], UV[MAXQ * 4][2];
    static uint32_t CO[MAXQ * 4];
    // whoever's between the lens and the stage has its light round their edges: the same shape again a line behind them, a little up, in the show's colour (a front
    // row was one flat black cut-out)
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    enum { RIMS = 1 };
    const bool rims = false;
#else
    enum { RIMS = 320 };
    const bool rims = true;
#endif
    static float RP[RIMS * 4][3], RUV[RIMS * 4][2];
    static uint32_t RC[RIMS * 4];
    int nr = 0;
    float rim[3], rl_ = fmaxf(0.05f, fmaxf(from_stage[0], fmaxf(from_stage[1], from_stage[2])));
    for (int c = 0; c < 3; c++)                         // (its hue, and a trace of its strength: in World Tour's own recordings they're shapes with no line round them)
        rim[c] = fminf(0.34f, 0.03f + 0.42f * rl_) * (0.12f + 0.88f * from_stage[c] / rl_);
    most = most > MAXQ ? MAXQ : most;
    mood = mood < 0 ? 0 : mood >= C.moods ? C.moods - 1 : mood;
    // a change of heart goes round them in a couple of beats, each in their own moment (a thousand people changed what they were doing in one frame)
    if (mood != C.mood && beat >= 0) {
        C.mood_was = C.had_mood ? C.mood : mood, C.mood = mood, C.mood_at = beat, C.had_mood = true;
    }
    const float gone = beat < C.mood_at ? 99 : (float)fmin(beat - C.mood_at, 99);
    for (int m = 0; m < 2 * MAXM; m++) {
        const float has = C.per[m % MAXM][m < MAXM ? mood : C.mood_was], per = has > 0 ? has : 1;
        per_beat[m / MAXM][m % MAXM] = 1 / fmaxf(1, floorf(per / (float)fmax(beat_len, 0.2) + 0.5f));
    }
    // (and lean with it from side to side, over two beats, each a little after the last)
    const float lean = 0.012f + 0.05f * bounce;
    double two = beat * 0.25;
    two -= (double)(int)two;
    const float ls = sinf((float)two * 6.2831853f), lc = cosf((float)two * 6.2831853f);
    const float aw = 1.0f / (float)(C.cols * C.cw), iw = 1.0f / (float)C.cw, ih = 1.0f / (float)C.ch;
    float ah = 64;
    while (ah < C.rows * C.ch)
        ah *= 2;
    ah = 1 / ah;
    // the light on them by which side of them is seen and how big they are in the picture (eight sizes: the nearest go dark. They're pictures a hundred
    // pixels high, and lit, at the lens, they were shop dummies), of 256
    int lit[2][8][3];
    for (int s = 0; s < 8; s++)
        for (int c = 0; c < 3; c++) {
            const float near = s / 7.0f;
            lit[0][s][c] = (int)(256 * fminf(1.6f, (all[c] + 0.85f * from_stage[c]) * (1 - 0.6f * near)));
            lit[1][s][c] = (int)(256 * fminf(1.6f, (0.62f * all[c] + 0.75f * from_stage[c]) * (1 - 0.60f * near)));
        }
    // nobody stood across the line to who the shot is on: the band's own shots from the floor (the whole band in a line, House of Blues) looked at the backs
    // of the front rows. Measured in 3D, so World Tour's shots over the crowd, heads low in the picture, keep their heads
    const float tx = -cam->pos[0] - eye[0], ty = -cam->pos[1] - eye[1], tz = -cam->pos[2] - eye[2], tl = sqrtf(tx * tx + ty * ty + tz * tz) + 1e-6f;
    const float ux = tx / tl, uy = ty / tl, uz = tz / tl;
    const float mx = SCREEN_W + gfx_over_x() + 20, my = SCREEN_H + gfx_over_y() + 20, lx = -gfx_over_x() - 20, ly = -gfx_over_y() - 20;
    __typeof__(C.shot[0]) * shot = &C.shot[view_n & 1];
    // (a shot's own share of them, kept while it lasts: worked out anew as it moved, people came and went)
    const float mv = fabsf(eye[0] - shot->eye[0]) + fabsf(eye[1] - shot->eye[1]) + fabsf(eye[2] - shot->eye[2]),
                tn = back[0] * shot->back[0] + back[1] * shot->back[1] + back[2] * shot->back[2];
    const bool cut = !shot->keep || mv > 1.2f || tn < 0.97f;
    memcpy(shot->eye, eye, sizeof(eye)), memcpy(shot->back, back, sizeof(back));
    const int step = back[2] > 0 ? -1 : 1;              // (looking at the stage: the last row's the nearest)
    // (the big ones from the front of the arrays, the small ones from the back: a draw each, their edges are made another way)
    int n = 0, big = 0;
    for (int pass = cut ? 0 : 1; pass < 2; pass++) {
        const int keep = pass ? shot->keep : 256;
        int seen = 0;
        for (int i = step > 0 ? 0 : C.n - 1; i >= 0 && i < C.n; i += step) {
            const Q * q = &C.q[i];
            if (q->rank >= keep)
                continue;
            const float dx = q->p[0] - eye[0], dz = q->p[2] - eye[2], tall = q->y1 - q->y0, dy = q->y0 + tall * 0.5f - eye[1];
            const float far = -(dx * back[0] + dy * back[1] + dz * back[2]);
            if (far < 1.3f)
                continue;               // (behind the lens, or at it: one filled the picture)
            const float px = k / far, X = cam->cx + (dx * right[0] + dy * right[1] + dz * right[2]) * px, Y = cam->cy - (dx * up[0] + dy * up[1] + dz * up[2]) * px;
            const float half = tall * 0.5f * px;
            if (X + half < lx || X - half > mx || Y + half < ly || Y - half > my)
                continue;
            const float along = dx * ux + dy * uy + dz * uz;
            if (along > 0 && along < tl - 0.5f) {
                const float ox = dx - ux * along, oy = dy - uy * along, oz = dz - uz * along, r = tall * 0.5f + 0.25f;
                if (ox * ox + oy * oy + oz * oz < r * r)
                    continue;
            }
            seen++;
            if (!pass)
                continue;
            if (n >= most)
                break;
            // seen from the front (they face the stage) or from behind
            const int view = C.views > 1 && dx * (stage[0] - q->p[0]) + dz * (stage[2] - q->p[2]) > 0 ? 1 : 0;
            // its clip's bounce, each member its own way into it
            const bool yet = gone < 0.2f + 1.8f * q->phase;             // (not come round to it yet)
            const int md = yet ? C.mood_was : mood;
            const float pb = per_beat[yet][q->model], ph = q->phase / pb, whole = (float)(int)ph;        // (which of its beats they're on, and how far into it)
            double u = beat * pb + (md >= 2 ? whole + (ph - whole) * 0.14f : ph) * pb;
            u -= (double)(int)u;        // (fmod's a loop over the bits of a double on the Vita)
            u += u < 0 ? 1 : 0;
            const int clip = (q->model * C.views + view) * C.moods + md, at_f = (int)((float)u * C.frames) % C.frames, cell = clip * C.frames + at_f;
            const float cu = (float)((cell % C.cols) * C.cw), cv = (float)((cell / C.cols) * C.ch);
            // the box they're in, of the part of the cell this one shows
            static const uint8_t any[4] = {4, 11, 44, 87};
            const uint8_t * b = C.box && clip < 48 ? C.box[clip] : any;
            const float a0 = fmaxf(q->uv[0], b[0] * iw), a1 = fminf(q->uv[2], b[2] * iw), b0 = fmaxf(q->uv[1], b[1] * ih), b1 = fminf(q->uv[3], b[3] * ih);
            const float w0 = q->hw * (2 * (a0 - q->uv[0]) * q->iu - 1), w1 = q->hw * (2 * (a1 - q->uv[0]) * q->iu - 1);
            // a hop on the beat, each one a little before or after the next (a whole floor jumping at once is a machine)
            float hop = 0;
            if (bounce > 0) {
                // (|sin(pi b)| by Bhaskara's fraction: within two thousandths of it)
                double t = beat + q->phase * 0.3;
                t -= (double)(int)t;
                const float h = (float)(t < 0 ? t + 1 : t), hh = h * (1 - h);
                hop = bounce * 0.09f * 16 * hh / (5 - 4 * hh);
            }
            // Between one picture of them and the next (eight, over a second or two: the front rows ticked like a clock beside a stage at 240) the one that's up
            // slides and stretches along the way the whole of them goes there, their feet where they are: half of it before the change, the next one's the
            // other half after, so the change itself is only their arms'
            float go_x = 0, go_y = 0;
            if (C.way && clip < 48) {
                const float w_ = (float)u * C.frames - (float)(int)((float)u * C.frames) - 0.5f;
                const int8_t * d_ = C.way[clip][w_ > 0 ? at_f : (at_f + 7) & 7];
                const float high_ = w_ * (b1 - b0) * (float)C.ch / 68;          // (measured at the head, sixty-eight texels off the floor: hands go further)
                go_x = high_ * d_[0] * 2 * q->hw * q->iu * iw, go_y = high_ * d_[1] * tall * q->iv * ih;        // (a cell's texels in metres)
            }
            const float y1 = q->y1 + hop - tall * (b0 - q->uv[1]) * q->iv + go_y, y0 = q->y1 + hop - tall * (b1 - q->uv[1]) * q->iv;
            const float over = lean * (ls + (0.6f * q->phase - 0.3f) * lc) + go_x, tx_ = rx * over, tz_ = rz * over;       // (sin(a + d) for a small d)
            const int at = 2 * half >= 95 ? big++ : MAXQ - 1 - (n - big);
            float (*o)[3] = P + at * 4, (*uv)[2] = UV + at * 4;
            o[0][0] = q->p[0] + rx * w0 + tx_, o[0][1] = y1, o[0][2] = q->p[2] + rz * w0 + tz_;
            o[1][0] = q->p[0] + rx * w1 + tx_, o[1][1] = y1, o[1][2] = q->p[2] + rz * w1 + tz_;
            o[2][0] = q->p[0] + rx * w1, o[2][1] = y0, o[2][2] = q->p[2] + rz * w1;
            o[3][0] = q->p[0] + rx * w0, o[3][1] = y0, o[3][2] = q->p[2] + rz * w0;
            const float u0 = (cu + a0 * C.cw) * aw, u1 = (cu + a1 * C.cw) * aw, v0 = (cv + b0 * C.ch) * ah, v1 = (cv + b1 * C.ch) * ah;
            uv[0][0] = uv[3][0] = u0, uv[1][0] = uv[2][0] = u1, uv[0][1] = uv[1][1] = v0, uv[2][1] = uv[3][1] = v1;
            const float size = (2 * half - 70) * (7 / 200.0f);
            const int * L = lit[view][size <= 0 ? 0 : size >= 7 ? 7 : (int)size];
            uint32_t ct = 0xff000000u, cb = 0xff000000u;
            for (int c = 0; c < 3; c++) {
                // (seen from behind the stage's light is on their heads and shoulders, and gone by their legs)
                const int t = (q->top[c] + 10) * L[c] >> 8, m = (q->bot[c] + 10) * L[c] >> (view ? 11 : 8);
                ct |= (uint32_t)(t > 255 ? 255 : t) << (8 * c), cb |= (uint32_t)(m > 255 ? 255 : m) << (8 * c);
            }
            CO[at * 4] = CO[at * 4 + 1] = ct, CO[at * 4 + 2] = CO[at * 4 + 3] = cb;
            if (rims && view && nr < RIMS && 2 * half >= 44) {
                const float up_ = 1.5f / px, by = 0.7f / px * (q->rank & 1 ? 1 : -1);     // (a pixel and a half of it, whatever their size)
                const float ax_ = q->p[0] - stage[0], az_ = q->p[2] - stage[2], off_ = sqrtf(ax_ * ax_ + az_ * az_);
                const float lit_ = off_ < 5 ? 1.15f : off_ > 24 ? 0.3f : 1.15f - 0.85f * (off_ - 5) / 19;    // (less of it the further back they stand)
                float (*r)[3] = RP + nr * 4;
                // (heads, shoulders and raised hands: it's gone by the chest. All the way down it was a line drawn round their legs)
                const float far_ = 0.4f / fmaxf(b1 - b0, 0.01f), f_ = far_ < 1 ? far_ : 1, end_ = far_ > 1 ? 1 - 1 / far_ : 0;
                for (int v = 0; v < 4; v++) {
                    const int up__ = 3 - v;         // (the corner over a lower one: 1 over 2, 0 over 3)
                    const float t_ = v < 2 ? 0 : 1 - f_;
                    r[v][0] = o[v][0] + (o[up__][0] - o[v][0]) * t_ - back[0] * 0.02f + rx * by;
                    r[v][1] = o[v][1] + (o[up__][1] - o[v][1]) * t_ + up_;
                    r[v][2] = o[v][2] + (o[up__][2] - o[v][2]) * t_ - back[2] * 0.02f + rz * by;
                    RUV[nr * 4 + v][0] = uv[v][0], RUV[nr * 4 + v][1] = uv[v][1] + (uv[up__][1] - uv[v][1]) * t_;
                    const float k_ = lit_ * 255 * (v < 2 ? 1 : end_);
                    RC[nr * 4 + v] = 0xff000000u | (uint32_t)(rim[0] * k_) | (uint32_t)(rim[1] * k_) << 8 | (uint32_t)(rim[2] * k_) << 16;
                }
                nr++;
            }
            n++;
        }
        if (!pass)
            shot->keep = seen <= most ? 256 : 256 * most / seen < 1 ? 1 : 256 * most / seen;
    }
#ifndef __vita__
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_CROWDLOG") != NULL;
    if (say && cut)
        fprintf(stderr, "crowd %d: %d of %d drawn, keeping %d of 256\n", view_n, n, C.n, shot->keep);
#endif
    if (big)
        band3d_crowd(cam, C.tex, (const float (*)[3])P, (const float (*)[2])UV, CO, big, false);
    if (nr && gfx_mesh_outline(true)) {
        band3d_crowd(cam, C.tex, (const float (*)[3])RP, (const float (*)[2])RUV, RC, nr, false);
        gfx_mesh_outline(false);
    }
    if (n > big) {
        const int at = (MAXQ - (n - big)) * 4;
        band3d_crowd(cam, C.tex, (const float (*)[3])(P + at), (const float (*)[2])(UV + at), CO + at, n - big, true);
    }
}

bool wtcrowd_hand(uint32_t n, float p[3])
{
    if (!C.ok || C.n < 1)
        return false;
    if (C.ones && crowd3d_ready()) {
        // (somebody who has a hand up)
        for (uint32_t j = 0; j < 8; j++)
            if (crowd3d_hand(&one_[(n + j * 7919u) % (uint32_t)C.n], p))
                return true;
        return false;
    }
    const Q * q = &C.q[n % (uint32_t)C.n];
    p[0] = q->p[0], p[1] = q->y0 + (q->y1 - q->y0) * 0.86f, p[2] = q->p[2];
    return true;
}

// how many of them stand within so far of the front of the stage (its middle at their feet; the crowd's toward z)
int wtcrowd_near(const float mid[3], float front, float deep)
{
    int n = 0;
    for (int i = 0; C.ok && i < C.n; i++) {
        const float x = C.q[i].p[0] - mid[0], z = C.q[i].p[2] - front;
        n += z > -1 && z < deep && fabsf(x) < 7;
    }
    return n;
}
