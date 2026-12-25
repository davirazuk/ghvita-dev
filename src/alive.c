// see alive.h
#include <math.h>
#include <string.h>
#include "alive.h"

enum { DRUMS, SINGER, GUITAR, BASS };
enum { AT_OWN, AT_WORK, AT_CROWD, AT_ONE, AT_LENS, AT_UP };     // nothing much (their head as the capture has it), their hands, the crowd, one of the others, the lens, up at the lights

typedef struct {
    int at, one;                // what they're looking at; which of the others
    double since, till;
    float spot[3], k;
    unsigned turn;              // how many looks so far (what their choices are drawn from)
    // something that has happened, to be looked at in a moment: nobody turns the instant a thing happens
    double then, then_for;      // when (0: nothing), for how long
    int then_at, then_one;
    float then_smile, then_nod;
    double nod_t;               // when they nod at whoever it is
    float nod_k;
    float smile, strain, brow, mouth;                           // as they are now
    float grin, grim, wide;     // what an event adds, dying away
    bool solo, sings;           // was soloing; sings along to this section
} Mind;

static Mind mind[4];
static double last_t = -1e9, miss_seen, up_seen, sect_at;
static bool star_was, cued, over;
static uint32_t song_was;

static uint32_t mix(uint32_t h)
{
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu;
    return h ^ h >> 16;
}

// a number of this member's, for this look of theirs: 0..1
static float draw(uint32_t song, int r, unsigned turn, int k)
{
    return (mix(song + (uint32_t)r * 7919u + turn * 104729u + (uint32_t)k * 31337u) >> 8) / 16777216.0f;
}

static float clamp(float v, float a, float b)
{
    return v < a ? a : v > b ? b : v;
}

static void crowd_spot(const AliveScene * s, int r, unsigned turn, float out[3])
{
    // (more often on their own side of the stage; heads a little under the stage's edge, some of them well back)
    const float side = r == GUITAR ? 0.35f : r == BASS ? -0.35f : 0, x = clamp((draw(s->song, r, turn, 11) * 2 - 1) + side, -1, 1);
    out[0] = s->mid[0] + x * (s->half + 2.5f);
    out[1] = s->mid[1] + 0.4f + 0.9f * draw(s->song, r, turn, 12);
    out[2] = s->mid[2] + 4.5f + 6 * draw(s->song, r, turn, 13);
}

static void look(const AliveScene * s, int r, int at, int one, double secs)
{
    Mind * m = &mind[r];
    m->turn++;
    m->at = at, m->one = one, m->since = s->t, m->till = s->t + secs;
    if (at == AT_CROWD)
        crowd_spot(s, r, m->turn, m->spot);
    else if (at == AT_UP) {
        crowd_spot(s, r, m->turn, m->spot);
        m->spot[1] = s->mid[1] + 5.5f;
    }
}

// in a moment they'll look at that (what they were going to look at next can wait)
static void soon(const AliveScene * s, int r, double wait, int at, int one, double secs, float smile, float nod)
{
    Mind * m = &mind[r];
    if (!s->who[r].here || (at == AT_ONE && (one < 0 || one == r || !s->who[one].here)))
        return;
    m->then = s->t + wait, m->then_for = secs, m->then_at = at, m->then_one = one, m->then_smile = smile, m->then_nod = nod;
}

// what's next, with nothing special happening: by who they are and what they've got to do
static void next_look(const AliveScene * s, int r)
{
    Mind * m = &mind[r];
    const AliveWho * w = &s->who[r];
    //                     own    work   crowd  drums  singer guitar bass   lens
    float p[8];
    static const float usual[4][8] = {{0.16f, 0.34f, 0.18f, 0, 0.10f, 0.12f, 0.10f, 0.10f}, {0.10f, 0, 0.62f, 0.05f, 0, 0.09f, 0.06f, 0.18f}, {0.15f, 0.30f, 0.26f, 0.09f, 0.08f, 0, 0.10f, 0.14f},
                                      {0.15f, 0.24f, 0.26f, 0.13f, 0.08f, 0.12f, 0, 0.14f}};
    memcpy(p, usual[r], sizeof(p));
    if (r != SINGER) {
        // (a hard part wants watching)
        const float hard = clamp((w->busy - 4) / 6, 0, 1);
        p[1] *= 1 + 1.6f * hard, p[2] *= 1 - 0.4f * hard, p[7] *= 1 - 0.5f * hard;
        if (!w->playing)
            p[1] *= 0.1f, p[2] *= 1.2f, p[0] *= 1.5f;
    } else if (s->sung < 0)
        p[2] *= 0.65f, p[3] *= 2, p[5] *= 2.4f, p[6] *= 1.8f;           // (no words to sing: at the players)
    for (int o = 0; o < 4; o++) {
        const int slot = 3 + o;
        if (o == r || !s->who[o].here)
            p[slot] = 0;
        else if (s->who[o].solo)
            p[slot] = p[slot] * 4 + 0.35f;
    }
    if (w->solo)
        p[1] = p[1] * 2 + 0.3f;
    if (s->rock < 0.33f)
        p[2] *= 0.4f, p[7] = 0, p[0] *= 1.6f, p[1] *= 1.3f;
    if (s->big)
        p[2] *= 1.5f;
    if (s->shot != r)
        p[7] = 0;
    if (m->at == AT_LENS)
        p[7] = 0;
    if (m->at == AT_ONE)
        p[3] *= 0.4f, p[4] *= 0.4f, p[5] *= 0.4f, p[6] *= 0.4f;
    float sum = 0, x;
    for (int i = 0; i < 8; i++)
        sum += p[i];
    x = draw(s->song, r, m->turn, 1) * sum;
    int k = 0;
    while (k < 7 && (x -= p[k]) >= 0)
        k++;
    const float d = draw(s->song, r, m->turn, 2);
    if (k == 0)
        look(s, r, AT_OWN, -1, 0.8 + 1.4 * d);
    else if (k == 1)
        look(s, r, AT_WORK, -1, 1.1 + 2.0 * d);
    else if (k == 2)
        look(s, r, AT_CROWD, -1, 1.2 + 2.2 * d);
    else if (k == 7)
        look(s, r, AT_LENS, -1, 0.9 + 0.9 * d);
    else {
        look(s, r, AT_ONE, k - 3, 0.9 + 1.0 * d);
        // (and they notice: half the time they look back, a nod between them on the beat)
        if (draw(s->song, r, m->turn, 3) < 0.5f && mind[k - 3].at != AT_ONE) {
            soon(s, k - 3, 0.35, AT_ONE, r, 1.0, 0.35f, draw(s->song, r, m->turn, 4) < 0.5f ? 0.15f : 0);
            m->grin = fmaxf(m->grin, 0.35f);
        }
    }
}

static void events(const AliveScene * s)
{
    for (int r = 0; r < 4; r++) {
        Mind * m = &mind[r];
        if (s->who[r].solo && !m->solo) {
            // a solo: the others turn to whoever it is, one after another; them to their own hands
            for (int o = 0; o < 4; o++)
                if (o != r)
                    soon(s, o, 0.15 + 0.6 * draw(s->song, o, m->turn, 21), AT_ONE, r, 1.6 + 1.4 * draw(s->song, o, m->turn, 22), 0.3f, 0);
            soon(s, r, 0, AT_WORK, -1, 2.6, 0, 0);
        } else if (!s->who[r].solo && m->solo) {
            // and over: they come up out of it to the crowd; one of the others says so
            soon(s, r, 0.2, AT_CROWD, -1, 2.2, 0.8f, 0);
            for (int o = 0; o < 4; o++)
                if (o != r && draw(s->song, o, m->turn, 23) < 0.6f)
                    soon(s, o, 0.3 + 0.4 * draw(s->song, o, m->turn, 24), AT_ONE, r, 1.2, 0.5f, 0.17f);
        }
        m->solo = s->who[r].solo;
    }
    // a section about to begin: a beat before, the front line look round at the drummer, and he at one of them; on its first beat they all go to the crowd. (Not every time)
    const bool near = s->to_section < s->beat * 1.35 && s->to_section > s->beat * 0.5;
    if (near && !cued) {
        cued = true;
        sect_at = s->t + s->to_section;
        const uint32_t n = (uint32_t)(sect_at * 8);
        if (draw(s->song, 0, n, 31) < 0.72f) {
            const double till = s->to_section + s->beat * 0.35;
            for (int r = GUITAR; r <= BASS; r++)
                if (draw(s->song, r, n, 32) < 0.8f)
                    soon(s, r, 0.05 + 0.15 * draw(s->song, r, n, 33), AT_ONE, DRUMS, till, 0.2f, 0);
            soon(s, DRUMS, 0.1, AT_ONE, draw(s->song, 0, n, 34) < 0.5f ? GUITAR : BASS, till, 0.3f, 0);
        }
    }
    if (cued && s->t >= sect_at) {
        cued = false;
        const uint32_t n = (uint32_t)(sect_at * 8);
        for (int r = 0; r < 4; r++) {
            Mind * m = &mind[r];
            if (m->at == AT_ONE)
                m->nod_t = s->t, m->nod_k = 0.20f;          // (on the one)
            m->sings = draw(s->song, r, n, 35) < (s->big ? r == DRUMS ? 0.45f : 0.8f : 0.2f);
            if (s->big)
                soon(s, r, 0.35 + 0.3 * draw(s->song, r, n, 36), AT_CROWD, -1, 1.8 + 1.2 * draw(s->song, r, n, 37), 0.55f, 0);
        }
    }
    if (s->to_section > s->beat * 3)
        cued = cued && s->t < sect_at;
    // the streak gone: down at their hands, their teeth together; somebody looks over
    if (s->miss_t > miss_seen + 0.5 && s->t - s->miss_t < 0.3 && s->me >= 0) {
        miss_seen = s->miss_t;
        soon(s, s->me, 0.08, AT_WORK, -1, 1.3, 0, 0);
        mind[s->me].grim = 1, mind[s->me].grin = 0;
        const int o = s->me == BASS ? (draw(s->song, 1, mind[1].turn, 41) < 0.5f ? DRUMS : GUITAR) : s->me == DRUMS ? BASS : draw(s->song, 1, mind[1].turn, 41) < 0.5f ? DRUMS : BASS;
        soon(s, o, 0.3, AT_ONE, s->me, 0.9, 0, 0);
        mind[o].wide = fmaxf(mind[o].wide, 0.5f);
    }
    if (s->up_t > up_seen + 0.5 && s->t - s->up_t < 0.3 && s->me >= 0) {
        up_seen = s->up_t;
        mind[s->me].grin = fmaxf(mind[s->me].grin, 0.7f);
    }
    // Star Power: heads up, all of them
    if (s->star && !star_was)
        for (int r = 0; r < 4; r++)
            soon(s, r, 0.08 * draw(s->song, r, mind[r].turn, 51), r == SINGER || draw(s->song, r, mind[r].turn, 52) < 0.5f ? AT_CROWD : AT_UP, -1, 1.5 + draw(s->song, r, mind[r].turn, 53), 0.9f, 0), mind[r].wide = 1;
    star_was = s->star;
    for (int r = 0; r < 4; r++)
        if (s->struck[r] < 0.05f)
            mind[r].wide = 1, mind[r].grim = fmaxf(mind[r].grim, 0.35f);
    // the last chord: eyes on the drummer till he ends it, then out to the crowd
    const bool now_over = s->t > s->last + 0.15 && s->last > 0;
    if (now_over && !over)
        for (int r = 0; r < 4; r++) {
            if (r != DRUMS)
                soon(s, r, 0.1 * r, AT_ONE, DRUMS, 1.6, 0.4f, 0);
            mind[r].grin = s->rock > 0.4f ? 1 : 0;
        }
    over = now_over;
}

void alive_tick(const AliveScene * s, AliveNow out[4])
{
    const double dt = s->t - last_t;
    if (dt < -0.001 || dt > 1.5 || s->song != song_was) {
        // (another song, or another place in it)
        memset(mind, 0, sizeof(mind));
        for (int r = 0; r < 4; r++)
            mind[r].turn = (unsigned)(int)(s->t * 3) + 100, mind[r].till = s->t + 0.4 * r, mind[r].then = 0, mind[r].nod_t = -1e9;
        miss_seen = s->miss_t, up_seen = s->up_t, star_was = s->star, cued = false, over = s->t > s->last && s->last > 0, song_was = s->song;
    }
    const float step = dt > 0 && dt < 0.2 ? (float)dt : 0;
    last_t = s->t;
    if (step > 0)
        events(s);
    for (int r = 0; r < 4; r++) {
        Mind * m = &mind[r];
        const AliveWho * w = &s->who[r];
        AliveNow * o = &out[r];
        memset(o, 0, sizeof(*o));
        if (!w->here)
            continue;
        if (m->then > 0 && s->t >= m->then) {
            look(s, r, m->then_at, m->then_one, m->then_for);
            m->then = 0;
            m->grin = fmaxf(m->grin, m->then_smile);
            if (m->then_nod > 0)
                m->nod_t = s->t + 0.35, m->nod_k = m->then_nod;
        } else if (s->t >= m->till)
            next_look(s, r);
        // (over and in the ring of the last chord, or after it: the crowd)
        if (over && s->t > s->last + 2 && m->at != AT_CROWD && s->t >= m->till - 0.2)
            look(s, r, AT_CROWD, -1, 2);
        float k = 0;
        switch (m->at) {
        case AT_WORK: memcpy(o->at, w->work, 12), k = 0.60f; break;
        case AT_CROWD: memcpy(o->at, m->spot, 12), k = 0.78f; break;
        case AT_UP: memcpy(o->at, m->spot, 12), k = 0.7f; break;
        case AT_LENS: memcpy(o->at, s->eye, 12), k = 0.85f; break;
        case AT_ONE:
            memcpy(o->at, s->who[m->one].head, 12), k = 0.85f;
            if (s->who[m->one].solo && ((int)(s->t * 0.7) & 1))         // (at their hands as much as at them)
                memcpy(o->at, s->who[m->one].work, 12);
            break;
        }
        // (whoever has a microphone at their mouth turns their eyes more than their head)
        if (r == SINGER && s->sung >= 0)
            k *= 0.34f;
        o->k = k;
        // the face: how it's going, what they're doing, what's just happened
        const float die = expf(-step / 0.9f);
        m->grin *= die, m->grim *= expf(-step / 0.6f), m->wide *= expf(-step / 0.35f);
        const float slow = 0.5f + 0.5f * sinf((float)fmod(s->t * 0.37 + r * 1.7, 6.2831853)) * sinf((float)fmod(s->t * 0.23 + r * 2.9, 6.2831853));
        float smile = s->rock < 0.33f ? 0 : 0.10f + 0.45f * clamp((s->rock - 0.5f) / 0.5f, 0, 1) * slow + (s->big ? 0.12f : 0), strain = 0, brow = s->rock < 0.33f ? -0.25f : 0.10f * slow;
        smile += m->at == AT_LENS ? 0.35f : m->at == AT_ONE ? 0.22f : m->at == AT_CROWD ? 0.10f : m->at == AT_WORK ? -0.15f : 0;
        if (w->playing && r != SINGER) {
            const float hard = clamp((w->busy - (r == DRUMS ? 6 : 4)) / 6, 0, 1);
            strain = (w->solo ? 0.45f + 0.45f * slow : 0) + 0.45f * hard * (0.4f + 0.6f * slow);
            brow += w->solo ? 0.35f * (slow - 0.4f) : 0;
        } else if (r == SINGER && s->sung > 0.55f)
            strain = 0.5f * (s->sung - 0.55f) / 0.45f, brow += 0.45f * (s->sung - 0.55f) / 0.45f, smile *= 0.4f;
        smile += m->grin, strain += m->grim, brow += 0.8f * m->wide - 0.3f * m->grim;
        smile *= 1 - 0.7f * clamp(strain, 0, 1);
        const float e = 1 - expf(-step / 0.14f);
        m->smile += (clamp(smile, 0, 1) - m->smile) * e, m->strain += (clamp(strain, 0, 1) - m->strain) * e, m->brow += (clamp(brow, -0.5f, 1) - m->brow) * e;
        // the words, with the singer: when they know them, and aren't looking down at their hands
        const float along = r != SINGER && m->sings && s->sung > 0 && m->at != AT_WORK && !w->solo ? 0.62f * s->sung : 0;
        m->mouth += (along - m->mouth) * (1 - expf(-step / 0.05f));
        o->smile = m->smile, o->strain = m->strain, o->brow = m->brow, o->mouth = m->mouth;
        const float since = (float)(s->t - m->nod_t) / 0.36f;
        o->nod = since > 0 && since < 1 ? m->nod_k * sinf(since * 3.1415927f) : 0;
    }
}
