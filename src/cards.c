// The band as figures cut out of card, on a picture of the stage: the game's first look, made over (the user: "remaster cardboard mode to have better animation
// and all the rockers"). It was four of the game's own drawn figures on sheets of 48 pictures, going round. Now whoever's in the band is on a card - World Tour's
// rockers, a player's own - with everything they do in 3D: the song's own performance, each note's fret and stroke, the drummer's sticks, the singer's mouth. Their
// model's drawn flat into a picture of its own, thirty times a second, two of the four a frame; the card is that picture with an inked edge, the board's thickness
// behind it and bare board on its back, and it's moved as a card is: it springs up off the floor, rocks and hops on the beat, spins in Star Power, falls flat when
// the song's lost.
#include "cards.h"
#include "gfx.h"
#include "plat.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define PI 3.14159265f

// how much of the world a card has on it (metres): half its width, and from under its foot to over its head
static const float HALF[4] = {1.62f, 1.05f, 1.12f, 1.22f};
#define UNDER 0.16f
#define TALL 2.46f

static struct {
    Tex * pic;
    bool there;                 // something's been drawn into it
    double t;
    CardHold h;
    float lean_v, bend_v;       // how fast it's going over, and how fast it's bending
    double at;                  // when it was last moved
    double begun;
    bool fell;
    float in[4];                // the part of the picture they're in (metres: left, low, right, high): the rest of it's clear, and isn't laid down
} card[4];

static bool none;
static int lite;

void cards_lite(int step)
{
    lite = step;
}

bool cards_can(void)
{
    if (none)
        return false;
    for (int r = 0; r < 4; r++)
        if (!card[r].pic) {
#ifdef __vita__
            const int k = 512;
#else
            int x, y, w, h, fw, fh;
            plat_view(&x, &y, &w, &h, &fw, &fh);
            const int k = fh > 1200 ? 1536 : fh > 800 ? 1024 : 512;       // (the camera goes in on them)
#endif
            if (!(card[r].pic = gfx_target_new_clear(r ? k : 2 * k, k))) {
                plat_log("cards: no pictures that stay clear on this device: the drawn band as before");
                none = true;
                return false;
            }
        }
    return true;
}

void cards_free(void)
{
    for (int r = 0; r < 4; r++) {
        tex_free(card[r].pic);
        card[r].pic = NULL, card[r].there = false;
    }
}

void cards_song(void)
{
    for (int r = 0; r < 4; r++) {
        memset(&card[r].h, 0, sizeof(card[r].h));
        card[r].lean_v = card[r].bend_v = 0;
        card[r].at = card[r].begun = -1e9;
        card[r].there = card[r].fell = false;
        card[r].t = -1e9;
    }
}

void cards_draw(int r, Band3D * m, const Band3DDraw * d, double t)
{
    if (!card[r].pic)
        return;
    // (a thirtieth of a second each, a member on from the next so two of them never come in one frame at 60)
    const double since = t - card[r].t;
    double rate = lite >= 3 ? 12 : lite >= 1 ? 20 : 30;
#ifndef __vita__
    if (getenv("GHV_CARDRATE"))
        rate = atof(getenv("GHV_CARDRATE"));        // tests: this many times a second, whatever the device's pace
#endif
    if (card[r].there && !d->fresh && since >= 0 && since < 1.0 / rate - 0.004)
        return;
    if (!gfx_target_begin(card[r].pic))
        return;
    const float ppm = SCREEN_H / TALL, half = HALF[r] * ppm, middle = SCREEN_W / 2.0f;
    gfx_target_across(middle - half, middle + half);
    Band3DDraw q = *d;
    // from straight in front and far off, as a photograph for a cut-out is taken: a print's light, even, a little from above
    q.pos[0] = q.pos[1] = q.pos[2] = 0;
    q.cx = middle, q.cy = SCREEN_H - UNDER * ppm;
    q.ppm = ppm;
    q.cam_yaw = q.cam_roll = 0, q.cam_pitch = 0.06f, q.cam_dist = 14;
    q.key[0] = r == 2 ? -0.45f : 0.45f, q.key[1] = 0.5f, q.key[2] = 0.75f;
    memset(q.side, 0, sizeof(q.side)), memset(q.behind, 0, sizeof(q.behind)), memset(q.fillc, 0, sizeof(q.fillc));
    q.fill = 0.55f, q.spec = 0.18f, q.rim_k = 0;
    for (int c = 0; c < 3; c++)
        q.top[c] = 1.34f, q.bot[c] = 1.08f;
    q.tint = 0xffffffffu;
#ifdef __vita__
    q.far = true;
#else
    q.far = false;
#endif
    band3d_begin(true);
    band3d_draw(m, &q);
    band3d_end();
    gfx_target_end(card[r].pic);
    gfx_2d();
    {
        // (half of a card is nobody: arms and a neck go to its edges a moment in ten. Each of its layers was laid down whole)
        const float all[4] = {-HALF[r], -UNDER, HALF[r], TALL - UNDER};
        float e[4];
        memcpy(card[r].in, all, sizeof(all));
        if (band3d_extent(m, &q, e)) {
            const float is[4] = {(e[0] - middle) / ppm - 0.03f, (q.cy - e[3]) / ppm - 0.03f, (e[2] - middle) / ppm + 0.03f, (q.cy - e[1]) / ppm + 0.03f};
            for (int i = 0; i < 2; i++)
                card[r].in[i] = fminf(fmaxf(is[i], all[i]), all[2 + i] - 0.1f), card[r].in[2 + i] = fmaxf(fminf(is[2 + i], all[2 + i]), card[r].in[i] + 0.1f);
        }
    }
    card[r].there = true;
    card[r].t = card[r].t < -1e8 || since > 0.2 ? t - r * (1.0 / 120) : t;
}

// a spring let go: k how stiff, c how soon it's still
static void spring(float * at, float * v, float to, float k, float c, float dt)
{
    for (int i = 0; i < 4; i++) {
        const float h = dt / 4;
        *v += (k * (to - *at) - c * *v) * h;
        *at += *v * h;
    }
}

static float clamp1(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

const CardHold * cards_move(int r, const CardSong * s)
{
    CardHold * h = &card[r].h;
    float dt = (float)(s->t - card[r].at);
    if (dt < 0 || dt > 0.25f) {
        dt = 0;
        if (card[r].at < -1e8)
            card[r].begun = s->t;
    }
    card[r].at = s->t;
    static const float after[4] = {0, 0.5f, 0.25f, 0.75f};      // who's up first
    const float flat = 0.15f;                       // (lying down, seen from a little above)
    if (s->failed) {
        // the song's lost: over they go, on their backs
        card[r].fell = true;
        spring(&h->up, &card[r].bend_v, flat, 26, 5.5f, dt);
        h->up = h->up < flat ? flat : h->up;
        h->lean += (0.05f * (r & 1 ? 1 : -1) - h->lean) * clamp1(dt * 6);
        h->lift = 0, h->bend = 0, h->turn = 0;
        return h;
    }
    // up off the floor in the count-in, past upright and back
    {
        const float in = (float)(s->t - card[r].begun) - 0.35f - after[r];
        const float k = clamp1(in / 0.42f), over = in > 0.42f ? expf(-(in - 0.42f) * 7) * sinf((in - 0.42f) * 17) * 0.16f : 0;
        h->up = in <= 0 ? flat : flat + (1 - flat) * (1 - (1 - k) * (1 - k)) + over;
        if (s->t > 1 && card[r].begun > 0.5)
            h->up = 1;                  // (into the middle of a song: they're up)
    }
    const float e = s->energy * (s->playing ? 1 : 0.35f), rock = s->star ? 1.35f : 1;
    // from one side to the other on every beat, quick over and a moment there, as a card on a stick is jigged
    const double b = floor(s->beat);
    const float f = (float)(s->beat - b), side = ((long long)b & 1) ? 1.0f : -1.0f, dir = r & 1 ? 1.0f : -1.0f;
    const float to = side * dir * (r ? 0.075f : 0.018f) * (0.25f + 0.95f * e) * rock;
    spring(&h->lean, &card[r].lean_v, to, 210, 15, dt);
    // the top comes after the foot: the board bends
    spring(&h->bend, &card[r].bend_v, -card[r].lean_v * 0.055f, 320, 13, dt);
    h->bend = h->bend > 0.22f ? 0.22f : h->bend < -0.22f ? -0.22f : h->bend;
    // and off the floor between the beats, the louder the higher
    const float hop = r ? (0.05f + 0.10f * e) * e * rock : 0;
    h->lift = hop * 4 * f * (1 - f);
    if (s->star && r)
        h->lift += 0.05f * 4 * f * (1 - f);
    // a chorus: all of them in the air at once
    const float up = (float)(s->t - s->leap_t) - after[r] * 0.12f;
    if (r && s->leap_t > 0 && up > 0 && up < 0.62f)
        h->lift = fmaxf(h->lift, 0.42f * 4 * (up / 0.62f) * (1 - up / 0.62f));
    // Star Power: round once in the air, the board's bare back at the half turn
    const float sp = (float)(s->t - s->star_t) - after[r] * 0.2f;
    h->turn = 0;
    if (r && s->star_t > 0 && sp > 0 && sp < 0.62f) {
        const float k = sp / 0.62f;
        h->turn = 2 * PI * k * k * (3 - 2 * k);
        h->lift = fmaxf(h->lift, 0.3f * sinf(k * PI));
    }
    // the last chord's rung: a bow, all together
    const float over = s->end_t > 0 ? (float)(s->t - s->end_t) - 1.2f : -1;
    if (over > 0 && over < 1.6f)
        h->up *= 1 - 0.30f * sinf(over / 1.6f * PI);
    h->shake = s->miss;
    if (s->miss > 0.02f)
        h->lean += sinf((float)s->t * 74) * 0.07f * s->miss;
    if (s->hit > 0.02f)
        h->lift += 0.03f * s->hit * (r ? 1 : 0);
    return h;
}

// ------------------------------------------------------------------------------------ on the stage

// a card's own places (metres: across from its middle, up from its foot) to the screen's
typedef struct { float x, y, ppm, cs, sn, wide, up, bend, lift; } Stand;

static Stand stand(const CardHold * h, float x, float y, float ppm)
{
    Stand s = {x, y, ppm, cosf(h->lean), sinf(h->lean), cosf(h->turn), h->up, h->bend, h->lift};
    return s;
}

static void at(const Stand * s, float mx, float my, float out[3])
{
    // (tipped back on to the floor it's shorter, and its top further off: narrower)
    const float up = s->up < 1 ? s->up : 1 + (s->up - 1) * 0.35f, far = 1 - 0.20f * (1 - (s->up > 1 ? 1 : s->up)) * my / TALL;
    float px = mx * s->wide * far + s->bend * my * my * 0.42f, py = my * up;
    out[0] = s->x + (px * s->cs + py * s->sn) * s->ppm;
    out[1] = s->y - (py * s->cs - px * s->sn + s->lift) * s->ppm;
    out[2] = 0;
}

// the whole of it, in six strips so it can bend, moved dx, dy on the screen
static void sheet(int r, const Stand * s, float dx, float dy, uint32_t top, uint32_t bot)
{
    enum { STRIPS = 6 };
    gfx_tex(card[r].pic);
    const float * in = card[r].in, u0 = (in[0] + HALF[r]) / (2 * HALF[r]), u1 = (in[2] + HALF[r]) / (2 * HALF[r]);
    for (int i = 0; i < STRIPS; i++) {
        const float ya = in[3] + (in[1] - in[3]) * i / STRIPS, yb = in[3] + (in[1] - in[3]) * (i + 1) / STRIPS, a = 1 - (ya + UNDER) / TALL, b = 1 - (yb + UNDER) / TALL;
        float p[4][3];
        at(s, in[0], ya, p[0]), at(s, in[2], ya, p[1]), at(s, in[2], yb, p[2]), at(s, in[0], yb, p[3]);
        for (int k = 0; k < 4; k++)
            p[k][0] += dx, p[k][1] += dy;
        // (a picture drawn into has its first row at the bottom)
        const float uv[4][2] = {{u0, 1 - a}, {u1, 1 - a}, {u1, 1 - b}, {u0, 1 - b}};
        uint32_t c[4];
        for (int k = 0; k < 4; k++) {
            const float m = k < 2 ? a : b;
            uint32_t v = 0;
            for (int q = 0; q < 4; q++)
                v |= (uint32_t)((top >> (q * 8) & 255) * (1 - m) + (bot >> (q * 8) & 255) * m + 0.5f) << (q * 8);
            c[k] = v;
        }
        gfx_quad(p, uv, c);
    }
}

static uint32_t col(const float c[3], float k, float a)
{
    uint32_t v = (uint32_t)(clamp1(a) * 255) << 24;
    for (int i = 0; i < 3; i++)
        v |= (uint32_t)(clamp1(c[i] * k) * 255) << (i * 8);
    return v;
}

#ifdef __vita__
// All of a card at once, by a program of its own (gfx_figure): the glow, the board, the ink and the picture were ten layers, each mixed over the last by a GPU that had time for three: 30 frames a second, and
// everything let go of till nothing was left
static bool whole_card(int r, const Stand * s, float turn, const float lit[3], const float bc[3], const float ink[3], const float glow[3], float glow_k)
{
    enum { ROWS = 7 };
    const float ppm = s->ppm, up = s->up < 1 ? s->up : 1 + (s->up - 1) * 0.35f, wide = fabsf(s->wide) < 0.04f ? s->wide < 0 ? -0.04f : 0.04f : s->wide;
    const float w = 2 * HALF[r] * ppm * wide, h = TALL * ppm * (up > 0.08f ? up : 0.08f);
    const float thick = fmaxf(0.032f * ppm, 2.0f), pen = fmaxf(0.011f * ppm, 1.0f) * 0.75f, d = glow_k > 0.01f && lite < 2 ? 0.030f * ppm : 0;
    const bool back = cosf(turn) < 0;
    GfxCard c = {.pen = {pen / fabsf(w), pen / h}, .board = {-thick / w, 0.45f * thick / h}, .glow = {d / w, -0.6f * d / h}, .back = back};
    for (int i = 0; i < 3; i++)
        c.ink[i] = ink[i], c.far_[i] = clamp1(bc[i] * 0.62f), c.near_[i] = clamp1(bc[i] * 0.92f), c.lamp[i] = d > 0 ? glow[i] * glow_k : 0;
    // (what's behind it shows past its edges by as much as the board's thick)
    const float mx = (thick * 1.1f + 1.5f) / (ppm * fabsf(wide)), my = (thick * 0.6f + 1.5f) / (ppm * (up > 0.08f ? up : 0.08f)), * in = card[r].in;
    const float x0 = in[0] - mx, x1 = in[2] + mx, y0 = in[1] - my, y1 = in[3] + my;
    float p[ROWS * 2][2], uv[ROWS * 2][2];
    uint32_t col_[ROWS * 2];
    for (int i = 0; i < ROWS; i++) {
        const float y = y1 + (y0 - y1) * i / (ROWS - 1), v = (y + UNDER) / TALL, m = clamp1(1 - v);
        const uint32_t k = back ? col(bc, 1.05f - 0.20f * m, 1) : col(lit, 1 - 0.14f * m, 1);
        for (int e = 0; e < 2; e++) {
            const float x = e ? x1 : x0;
            float q[3];
            at(s, x, y, q);
            p[i * 2 + e][0] = q[0], p[i * 2 + e][1] = q[1];
            uv[i * 2 + e][0] = (x + HALF[r]) / (2 * HALF[r]), uv[i * 2 + e][1] = v;
            col_[i * 2 + e] = k;
        }
    }
    return gfx_figure(card[r].pic, &c, (const float (*)[2])p, (const float (*)[2])uv, col_, ROWS * 2);
}
#endif

void cards_shadow(int r, const CardHold * h, float x, float y, float ppm)
{
    if (!card[r].pic || !card[r].there || lite >= 3)
        return;
    // its own shape laid on the floor behind it, thrown a little aside; it draws away and thins as the card leaves the floor
    CardHold f = *h;
    f.up = 0.17f, f.lean = 0, f.lift = 0;
    Stand s = stand(&f, x + h->lift * ppm * 0.35f + 0.05f * ppm, y - h->lift * ppm * 0.10f, ppm);
    s.bend = -0.28f;
    const float a = 0.62f / (1 + 3 * h->lift);
    gfx_shape(true, RGBA(5, 3, 10, 255));
    sheet(r, &s, 0, 0, RGBA(5, 3, 10, (int)(255 * a * 0.35f)), RGBA(5, 3, 10, (int)(255 * a)));
    gfx_shape(false, 0);
}

void cards_put(int r, const CardHold * h, float x, float y, float ppm, const float light[3], const float glow[3], float glow_k)
{
    if (!card[r].pic || !card[r].there)
        return;
    const Stand s = stand(h, x, y, ppm);
    static const float board[3] = {0.72f, 0.50f, 0.29f}, ink[3] = {0.055f, 0.035f, 0.07f};
    float lit[3], bc[3];
    for (int c = 0; c < 3; c++)
        lit[c] = light[c], bc[c] = board[c] * (0.25f + 0.75f * light[c]);
#ifdef __vita__
    if (whole_card(r, &s, h->turn, lit, bc, ink, glow, glow_k))
        return;
#endif
    // the lamps behind it, round its edge
    if (glow_k > 0.01f && lite < 2) {
        gfx_blend(BLEND_ADD);
        const uint32_t g = col(glow, 1, glow_k);
        const float d = 0.030f * ppm;
        gfx_shape(true, g);
        sheet(r, &s, -d, -d * 0.6f, g, g), sheet(r, &s, d, -d * 0.6f, g, g);
        gfx_shape(false, 0);
        gfx_blend(BLEND_ALPHA);
    }
    // the board's thickness, seen past its right and lower edges: dark in the middle of it, where the corrugations are
    const float thick = fmaxf(0.032f * ppm, 2.0f);
#ifdef __vita__
    const int LAYERS = lite >= 2 ? 1 : 2, ROUND = 4;
#else
    const int LAYERS = lite >= 2 ? 1 : 4, ROUND = lite >= 2 ? 4 : 8;
#endif
    for (int i = LAYERS; i > 0; i--) {
        const float k = (float)i / LAYERS, shade = i == LAYERS ? 0.62f : i & 1 ? 0.92f : 0.70f;
        const uint32_t c = col(bc, shade, 1);
        gfx_shape(true, c);
        sheet(r, &s, thick * k, thick * k * 0.45f, c, c);
    }
    // the ink round the figure
    const float pen = fmaxf(0.011f * ppm, 1.0f);
    const uint32_t ic = col(ink, 1, 1);
    gfx_shape(true, ic);
    for (int i = 0; i < ROUND; i++) {
        const float a = 2 * PI * (i + 0.5f) / ROUND;
        sheet(r, &s, cosf(a) * pen, sinf(a) * pen, ic, ic);
    }
    if (cosf(h->turn) < 0) {
        // its back: bare board
        const uint32_t c = col(bc, 1.05f, 1);
        gfx_shape(true, c);
        sheet(r, &s, 0, 0, c, col(bc, 0.85f, 1));
        gfx_shape(false, 0);
        return;
    }
    gfx_shape(false, 0);
    sheet(r, &s, 0, 0, col(lit, 1.0f, 1), col(lit, 0.86f, 1));
}
