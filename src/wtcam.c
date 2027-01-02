// World Tour's camera director. Its scripts (DATA/COMPRESSED/PAK/qb: guitar_cameras.qb, read off the player's own
// disc by tools/disc/qbscript.py) cut on a song's camera track: each note names a shot array of the venue
// (z_<zone>_cameras_guitarist ...) and a shot in it by name or by type (CameraCuts_NoteMapping); a shot runs its motion
// script (CameraCuts_TwoCam: the first camera eased to the second over the shot, CameraCuts_HandCam: one camera with
// hand-held drift, CameraCuts_Pan, CameraCuts_QuickZoom, CameraCuts_HandCamZoom2 ...) and holds until the next note.
// A song with no track of its own (every song here) gets one cut World Tour's way: which shot follows which and how
// long each holds as counted over the 60 camera tracks of its disc (wtcam_table.inc), each cut on a beat; the venue's
// intro shots over the count-in, its win shots after the last note.
#include "wtcam.h"
#include "band3d.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "disc.h"
#include "plat.h"
#include "wtcam_table.inc"
#include "g3cam_table.inc"

enum { CT_STATIC, CT_TWO, CT_HAND, CT_ORBIT, CT_PAN, CT_ZOOM2, CT_QUICK, CT_ORBITMORPH, CT_THREEPOS,
       CT_FOURPOS, CT_STEP, CT_SPLINE, CT_ENCORE };

typedef struct {
    uint32_t name, type, dof;
    int ctl, flags, ncam;
    float orbit;
    WtCam cam[2];
} Shot;

#define MAXARR 24
#define MAXSHOT 400
static struct {
    char sfx[MAXARR][16];
    int first[MAXARR], count[MAXARR], narr;
    Shot shot[MAXSHOT];
    int nshot;
    char zone[32];
} W;

typedef struct {
    int32_t start_ms, len_ms;
    int16_t shot;
    uint8_t note, held;             // (held: somebody's change of what they're doing is under it: it stays where it is)
} Cut;

static Cut * cuts;
static int ncuts, cuts_cap;
static int32_t seen_ms;                 // how far the song's been shown: what's begun by then isn't moved

// ours, after the venue's: a cut's shot from OWN_BASE on is one of them
enum { OWN_BASE = 1000, OWN_MOST = 24 };
static OwnShot own[OWN_MOST];
static int nown, own_last[OWN_MOST];    // (the cut each was last in: none comes back before the others have had their turn)

void wtcam_own(const OwnShot * s, int n)
{
    nown = n < OWN_MOST ? n : OWN_MOST;
    memcpy(own, s, (size_t)nown * sizeof(OwnShot));
}

static uint32_t qbk(const char * s)
{
    char low[96];
    size_t n = 0;
    for (; s[n] && n < sizeof(low) - 1; n++)
        low[n] = (char)(s[n] >= 'A' && s[n] <= 'Z' ? s[n] + 32 : s[n]);
    return (uint32_t)crc32(0L, (const Bytef *)low, (uInt)n) ^ 0xFFFFFFFFu;
}

bool wtcam_ready(void)
{
    return W.nshot > 0;
}

bool wtcam_load(const char * zone)
{
    memset(&W, 0, sizeof(W));
    nown = 0;
    free(cuts);
    cuts = NULL;
    ncuts = 0;
    if (!zone || !zone[0])
        return false;
    char path[600];
    float off[3];
    snprintf(path, sizeof(path), "%s%s.cam2", disc_venue_dir(), venue3d_lends(zone, off));
    plat_wait_asset(path);      // the page's venue pack: the director's own shots come down on demand
    FILE * f = fopen(path, "r");
    if (!f)
        return false;
    snprintf(W.zone, sizeof(W.zone), "%s", zone);
    static const char * const ctls[] = {"CameraCuts_StaticCamControl", "CameraCuts_TwoCam", "CameraCuts_HandCam",
                                        "CameraCuts_Orbit", "CameraCuts_Pan", "CameraCuts_HandCamZoom2",
                                        "CameraCuts_QuickZoom", "CameraCuts_OrbitAndMorphTwoCam",
                                        "CameraCuts_ThreePos", "CameraCuts_FourPos", "CameraCuts_SpecialStepMove",
                                        "CameraCuts_SplineMorph", "CameraCuts_Encore"};
    char line[512];
    Shot * s = NULL;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == 'A' && W.narr < MAXARR) {
            sscanf(line + 2, "%15s", W.sfx[W.narr]);
            W.first[W.narr] = W.nshot;
            W.narr++;
        } else if (line[0] == 'S' && W.narr && W.nshot < MAXSHOT) {
            char ctl[64] = "-";
            s = &W.shot[W.nshot];
            memset(s, 0, sizeof(*s));
            if (sscanf(line + 2, "%x %x %63s %x %d %f %d", &s->name, &s->type, ctl, &s->dof, &s->flags, &s->orbit,
                       &s->ncam) != 7) {
                s = NULL;
                continue;
            }
            s->ctl = CT_TWO;                // (the others move as it does: two ends)
            for (int i = 0; i < (int)(sizeof(ctls) / sizeof(ctls[0])); i++)
                if (!strcmp(ctl, ctls[i]))
                    s->ctl = i;
            s->ncam = 0;
            W.nshot++;
            W.count[W.narr - 1]++;
        } else if (line[0] == 'C' && s && s->ncam < 2) {
            WtCam * c = &s->cam[s->ncam];
            if (sscanf(line + 2, "%d %f %f %f %f %f %f %f %f %f %f %d %d %f %f", &c->who, &c->eye[0], &c->eye[1], &c->eye[2],
                       &c->fwd[0], &c->fwd[1], &c->fwd[2], &c->up[0], &c->up[1], &c->up[2], &c->hfov, &c->look, &c->bone,
                       &c->sox, &c->soy) == 15) {
                for (int k = 0; k < 3; k++)
                    c->eye[k] += off[k];
                s->ncam++;
            }
        }
    }
    fclose(f);
    // a shot whose cameras didn't all read: left out
    for (int i = 0; i < W.nshot; i++)
        if (!W.shot[i].ncam)
            W.shot[i].ctl = -1;
    plat_log("wtcam: %s: %d shots in %d arrays", zone, W.nshot, W.narr);
    // a venue with only a couple (Tool's: two, both looking past the band) can't carry a song: the game's own director
    // there (with them the whole song was one close-up of the guitarist)
    return W.nshot >= 4;
}

static int find_arr(const char * sfx)
{
    for (int i = 0; i < W.narr; i++)
        if (!strcmp(W.sfx[i], sfx))
            return i;
    return -1;
}

// CameraCuts_NoteMapping: the array a camera note names, and the shot by name or by type
static void note_target(int note, const char ** sfx, uint32_t * name, uint32_t * type)
{
    *name = *type = 0;
    *sfx = "-";
    switch (note) {
    case 3: case 4: case 5: case 6: {
        static const char * const m[4] = {"moment01", "moment02", "moment03", "moment04"};
        *sfx = "moments", *name = qbk(m[note - 3]);
        break;
    }
    case 10: case 11: *sfx = "guitarist", *name = qbk(note == 10 ? "guitarist_mocap01" : "guitarist_mocap02"); break;
    case 15: case 16: *sfx = "singer", *name = qbk(note == 15 ? "singer_mocap01" : "singer_mocap02"); break;
    case 20: case 21: *sfx = "bassist", *name = qbk(note == 20 ? "bassist_mocap01" : "bassist_mocap02"); break;
    case 25: case 26: *sfx = "drummer", *name = qbk(note == 25 ? "drummer_mocap01" : "drummer_mocap02"); break;
    case 8: *sfx = "guitarist", *type = qbk("guitarist_closeup"); break;
    case 9: *sfx = "guitarist", *name = qbk("guitarist_stage"); break;
    case 13: *sfx = "singer", *type = qbk("singer_closeup"); break;
    case 14: *sfx = "singer", *name = qbk("singer_stage"); break;
    case 18: *sfx = "bassist", *name = qbk("bassist_closeup"); break;
    case 19: *sfx = "bassist", *name = qbk("bassist_stage"); break;
    case 23: *sfx = "drummer", *type = qbk("drummer_closeup"); break;
    case 24: *sfx = "drummer", *name = qbk("drummer_stage"); break;
    case 28: *type = qbk("longshot"); break;
    case 29: *type = qbk("midshot"); break;
    case 30: *type = qbk("venue_midshot"); break;
    case 31: *type = qbk("generic_stage_shot"); break;
    case 33: *sfx = "solo", *type = qbk("solo_guitar"); break;
    case 34: *sfx = "solo", *name = qbk("solo_vocal"); break;
    case 35: *sfx = "solo", *type = qbk("solo_drum"); break;
    case 36: *sfx = "solo", *name = qbk("solo_bass"); break;
    case 38: *sfx = "single", *type = qbk("single"); break;
    case 40: *sfx = "special", *name = qbk("special01"); break;
    case 41: *sfx = "special", *name = qbk("special02"); break;
    case 43: *sfx = "audience", *type = qbk("audience"); break;
    case 45: *sfx = "zoom", *name = qbk("zoom_in"); break;
    case 46: *sfx = "zoom", *name = qbk("zoom_out"); break;
    case 48: *sfx = "spotlight", *name = qbk("spotlight"); break;
    }
}

static uint32_t rng;
static uint32_t rnd(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
}
static float rndf(void)
{
    return (rnd() & 0xFFFF) / 65536.0f;
}

// CameraCuts_StartCallback's pick: the shots of the array by that name or type (else, not the type last shown), one at
// random; an array the venue lacks, or one with none of them: the main array
static int me;                   // the player's member (a "single" shot is of them)

// One of ours for that camera note, or none: half of the wide ones, a good third of the close, and nearly all of the crowd's (World Tour's look at a crowd that isn't there)
static int pick_own(int note)
{
    int kind = -1;
    float share = 0;
    switch (note) {
    case 8: case 9: case 10: case 11: kind = OWN_GUITAR, share = 0.42f; break;
    case 13: case 14: case 15: case 16: kind = OWN_SINGER, share = 0.34f; break;
    case 18: case 19: case 20: case 21: kind = OWN_BASS, share = 0.42f; break;
    case 23: case 24: case 25: case 26: kind = OWN_DRUMS, share = 0.34f; break;
    case 28: case 29: case 30: case 31: case 45: case 46: kind = OWN_WIDE, share = 0.5f; break;
    case 43: kind = OWN_CROWD, share = 0.85f; break;
    }
    // (one of the wide ones in five looks out at the crowd over somebody's shoulder)
    const float r = rndf();
    if (kind < 0 || r >= share)
        return -1;
    if (kind == OWN_WIDE && r < 0.10f)
        kind = OWN_CROWD;
    for (int pass = 0; pass < 2; pass++) {
        int best = -1;
        for (int i = 0; i < nown; i++)
            if (own[i].kind == kind && (best < 0 || own_last[i] < own_last[best] || (own_last[i] == own_last[best] && (rnd() & 1))))
                best = i;
        if (best >= 0) {
            own_last[best] = ncuts + 1;
            return OWN_BASE + best;
        }
        if (kind != OWN_CROWD)
            break;
        kind = OWN_WIDE;
    }
    return -1;
}

static uint32_t type_of(int s)
{
    return s >= OWN_BASE ? 0 : W.shot[s].type;
}

static uint32_t name_of(int s)
{
    return s >= OWN_BASE ? 0 : W.shot[s].name;
}

static int pick_shot(int note, uint32_t last_type, uint32_t last_name)
{
#ifndef __vita__
    if (nown && getenv("GHV_OWNALL")) {     // tests: ours alone, one after another
        static int turn;
        return OWN_BASE + turn++ % nown;
    }
#endif
    if (nown) {
        const int o = pick_own(note);
        if (o >= 0)
            return o;
    }
    const char * sfx;
    uint32_t name, type;
    note_target(note, &sfx, &name, &type);
    // (a member's shot the venue hasn't by that name: another of that member's shots before the main array's)
    for (int pass = 0; pass < 3; pass++) {
        int a = find_arr(pass == 1 && strcmp(sfx, "-") ? sfx : pass ? "-" : sfx);
        if (a < 0)
            continue;
        int pick[MAXSHOT], n = 0;
        for (int i = W.first[a]; i < W.first[a] + W.count[a]; i++) {
            const Shot * s = &W.shot[i];
            if (s->ctl < 0)
                continue;
            int single = (s->flags >> 4) & 15;
            if (single && pass < 2 && !(single & (1 << me)))
                continue;               // (a single shot of another instrument's player)
            bool own_arr = pass == 1 && strcmp(sfx, "-");
            bool ok = pass == 2 ? s->name != last_name
                      : own_arr ? s->name != last_name
                      : name && !pass ? s->name == name
                      : type && !pass ? s->type == type
                      : s->type != last_type;
            if (ok)
                pick[n++] = i;
        }
        if (n)
            return pick[rnd() % (unsigned)n];
    }
    return W.nshot ? 0 : -1;
}

static int pick_from(const char * sfx)
{
    int a = find_arr(sfx);
    if (a < 0 || !W.count[a])
        return -1;
    return W.first[a] + (int)(rnd() % (unsigned)W.count[a]);
}

static int note_index(int note)
{
    for (int i = 0; i < WT_NOTES; i++)
        if (wt_note[i] == note)
            return i;
    return -1;
}

// the next note after this one, as often as World Tour's own songs follow it so
// who's busiest through the song (game.c's wtcam_busy: a member every half second, -1 nobody standing out)
static int8_t * busy_at;
static int busy_n;
static bool follow;             // Arcade: busy_at is whose part the chart is on - the shots go to them, cut as it moves

void wtcam_follow(bool on)
{
    follow = on;
}

void wtcam_busy(const int8_t * who, int n)
{
    free(busy_at);
    busy_at = n > 0 ? malloc((size_t)n) : NULL;
    busy_n = busy_at ? n : 0;
    if (busy_at)
        memcpy(busy_at, who, (size_t)n);
}

// a camera note's member (0 drums, 1 singer, 2 guitar, 3 bass; -1 none)
static int note_member(int note)
{
    return note >= 8 && note <= 11 ? 2 : note >= 13 && note <= 16 ? 1 : note >= 18 && note <= 21 ? 3
           : note >= 23 && note <= 26 ? 0 : -1;
}

static int next_note(int prev, bool in_solo, int busy)
{
#ifndef __vita__
    if (getenv("GHV_WTNOTE"))           // tests: every cut this camera note
        return atoi(getenv("GHV_WTNOTE"));
#endif
    int pi = prev >= 0 ? note_index(prev) : -1;
    if (in_solo && rndf() < 0.45f)
        return 33;                      // (the player's solo: World Tour's tracks lean on the solo shot through one)
    // World Tour's own way from one camera note to the next, leaning three to one on the busiest member's shots
    // (Arcade: its member's shots forty to one over anyone else's, the wide ones between kept a little)
    uint32_t on = follow ? 40 : 3, off = follow ? 0 : 1;
    uint32_t sum = 0;
    for (int j = 0; j < WT_NOTES; j++) {
        int m = note_member(wt_note[j]);
        sum += (pi >= 0 ? wt_next[pi][j] + (follow ? 1 : 0) : 1) * (busy >= 0 && m == busy ? on : busy >= 0 && m >= 0 ? off : 1);
    }
    uint32_t r = sum ? rnd() % sum : 0;
    for (int j = 0; j < WT_NOTES; j++) {
        int m = note_member(wt_note[j]);
        uint32_t w = (pi >= 0 ? wt_next[pi][j] + (follow ? 1 : 0) : 1) * (busy >= 0 && m == busy ? on : busy >= 0 && m >= 0 ? off : 1);
        if (r < w)
            return wt_note[j];
        r -= w;
    }
    return 28;
}

// ---- Guitar Hero 3's way, over the same venue's shots: its kinds of shot, one after another as its songs have them (g3cam_table.inc), each as the camera note of World Tour's that shows the same. Its guitarist is the
// player here, whatever they play, and now and then whoever's busiest
static bool g3;
static int g3_kind;

void wtcam_style(bool gh3)
{
    g3 = gh3;
}

static int g3_pick(const uint8_t * w)
{
    unsigned sum = 0;
    for (int i = 0; i < G3_KINDS; i++)
        sum += w[i];
    unsigned r = sum ? rnd() % sum : 0;
    for (int i = 0; i < G3_KINDS; i++) {
        if (r < w[i])
            return i;
        r -= w[i];
    }
    return G3_MID;
}

static int g3_note(bool in_solo, int busy)
{
    static const uint8_t close_[4] = {23, 13, 8, 18}, mid[4] = {24, 14, 9, 19}, solo[4] = {35, 34, 33, 36};
    g3_kind = in_solo && rndf() < 0.5f ? G3_SOLO : g3_pick(g3_kind < 0 ? g3_first : g3_next[g3_kind]);
    const int who = busy >= 0 && busy != me && rndf() < 0.38f ? busy : me;
    const float r = rndf();
    switch (g3_kind) {
    case G3_CLOSE: return r < 0.07f ? 3 : r < 0.12f ? 4 : close_[who];          // (and now and then one of World Tour's moments: two of them together, or the whole band)
    case G3_MID: return r < 0.62f ? mid[who] : 29;
    case G3_STAGE: return 31;
    case G3_LONG: return r < 0.55f ? 28 : 30;
    case G3_ORBIT: return r < 0.6f ? 38 : mid[who];
    case G3_SOLO: return solo[in_solo ? me : who];
    case G3_SINGER: return me == 1 ? mid[2] : 14;
    case G3_SINGCLOSE: return me == 1 ? close_[2] : 13;
    case G3_DRUMS: return me == 0 ? mid[2] : r < 0.5f ? 24 : 23;
    case G3_BASS: return me == 3 ? mid[2] : r < 0.5f ? 19 : 18;
    case G3_ZOOMIN: return 45;
    case G3_ZOOMOUT: return 46;
    case G3_DOLLY: return r < 0.5f ? 31 : 29;
    case G3_SPECIAL: return r < 0.4f ? 40 : r < 0.7f ? 41 : 3;
    }
    return 43;
}

static int32_t g3_length(void)
{
    const float u = (rndf() + rndf()) * 0.5f, lo = g3_len[g3_kind][0], mid = g3_len[g3_kind][1], hi = g3_len[g3_kind][2];
    return (int32_t)(u < 0.5f ? lo + (mid - lo) * u * 2 : mid + (hi - mid) * (u - 0.5f) * 2);
}

static int32_t len_for(int note)
{
    int i = note_index(note);
    if (i < 0)
        return 2000;
    // between the 10th and 90th centiles, most often near the middle (two uniforms: a triangle)
    float u = (rndf() + rndf()) * 0.5f;
    float lo = wt_len[i][0], mid = wt_len[i][1], hi = wt_len[i][2];
    return (int32_t)(u < 0.5f ? lo + (mid - lo) * u * 2 : mid + (hi - mid) * (u - 0.5f) * 2);
}

// the beat nearest a time (ms), from the chart's beat lines
static int32_t on_beat(const Chart * c, int32_t ms)
{
    if (!c || !c->beat_count)
        return ms;
    int lo = 0, hi = c->beat_count - 1;
    int64_t us = (int64_t)ms * 1000;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (c->beats[m].time < us)
            lo = m + 1;
        else
            hi = m;
    }
    int best = lo;
    if (lo > 0 && llabs(c->beats[lo - 1].time - us) < llabs(c->beats[lo].time - us))
        best = lo - 1;
    return (int32_t)(c->beats[best].time / 1000);
}

static bool in_ranges(const Range * r, int n, int32_t ms)
{
    for (int i = 0; r && i < n; i++)
        if ((int64_t)ms * 1000 >= r[i].start && (int64_t)ms * 1000 < r[i].end)
            return true;
    return false;
}

// The song's end from the last chord on (t, ms): the venue's win shots, World Tour's own for it; under a chord that rings on for long, someone close in between.
// How many cuts it put in
static int ending_cuts(Cut * to, int32_t t, int32_t rings_till, int32_t end)
{
    int sw = pick_from("win"), n = 0;
    if (sw < 0)
        sw = pick_shot(28, 0, 0);
    if (rings_till - t > 5500) {
        const int near_ = pick_shot(rnd() & 1 ? 13 : 8, 0, 0);
        if (near_ >= 0) {
            to[n++] = (Cut){t, 4600, (int16_t)sw, 0};
            to[n++] = (Cut){t + 4600, 3400, (int16_t)near_, 0};
            t += 8000;
            sw = pick_from("win") >= 0 ? pick_from("win") : sw;
        }
    }
    to[n++] = (Cut){t, end - t, (int16_t)sw, 0};
    return n;
}

// The song's over at t (seconds), won or lost, and the stage goes on for as long as the results are looked at: nothing that was still to come, but the venue's own shots for it, and then one of the band after another.
// first: how long the one that's on stays
void wtcam_over(double t, bool lost, double first)
{
    if (!W.nshot || !cuts)
        return;
    int32_t at = (int32_t)((t + first) * 1000);
    while (ncuts > 1 && cuts[ncuts - 1].start_ms >= at)
        ncuts--;
    enum { MANY = 60 };
    if (ncuts + MANY > cuts_cap) {
        Cut * c = realloc(cuts, (size_t)(ncuts + MANY) * sizeof(Cut));
        if (!c)
            return;
        cuts = c, cuts_cap = ncuts + MANY;
    }
    if (ncuts)
        cuts[ncuts - 1].len_ms = at - cuts[ncuts - 1].start_ms;
    // (whoever it's about first, from the front; then the others and the whole of it)
    static const uint8_t whose[4][2] = {{24, 23}, {14, 13}, {9, 8}, {19, 18}};
    uint32_t type = 0, name = 0;
    for (int i = 0; i < MANY; i++) {
        int s = -1, note = 0;
        // (World Tour's shots for a win are from behind them, out over its crowd: one of those, and then the band's faces)
        if (i == 0)
            s = pick_from(lost ? "lose" : "win");
        if (s < 0) {
            note = i % 5 == 1 ? whose[me][0] : i % 5 == 3 ? 29 : i % 5 == 0 ? 31 : whose[rnd() & 3][rnd() & 1];
            s = pick_shot(note, type, name);
        }
        if (s < 0)
            s = pick_shot(note = 29, 0, 0);
        if (s < 0)
            break;
        const int32_t len = i == 0 ? 3000 : 4200 + (int32_t)(rndf() * 2600);
        type = type_of(s), name = name_of(s);
#ifndef __vita__
        if (getenv("GHV_CAMLOG")) {
            int arr = -1;
            for (int q = 0; q < W.narr; q++)
                if (s < OWN_BASE && s >= W.first[q] && s < W.first[q] + W.count[q])
                    arr = q;
            plat_log("wtover %6d note %2d shot %2d in %s", at, note, s, arr >= 0 ? W.sfx[arr] : s >= OWN_BASE ? "ours" : "?");
        }
#endif
        cuts[ncuts++] = (Cut){at, i == MANY - 1 ? 1 << 28 : len, (int16_t)s, (uint8_t)note, 1};
        at += len;
    }
}

void wtcam_song(const Chart * c, uint32_t seed, const Range * solos, int nsolos, double intro_end, double last_note, double rings_till,
                int player)
{
    me = player & 3;
    free(cuts);
    cuts = NULL;
    ncuts = 0, seen_ms = -1000000;
    if (!W.nshot || !c)
        return;
    rng = seed ? seed : 1;
    memset(own_last, 0, sizeof(own_last));
    int32_t end = c->length_ms > 0 ? c->length_ms : (int32_t)(last_note * 1000) + 10000;
    int cap = end / 700 + 20;
    cuts = calloc((size_t)cap, sizeof(Cut));
    cuts_cap = cuts ? cap : 0;
    if (!cuts)
        return;
    int32_t t = -10000;
    int32_t intro = (int32_t)(intro_end * 1000), last = (int32_t)(last_note * 1000);
    // the count-in: the venue's intro shots (World Tour's band walking on: the fast one when there's no time)
    int s0 = pick_from(intro > 4000 ? "intro" : "fastintro");
    if (s0 < 0)
        s0 = pick_from("intro");
    if (s0 >= 0 && intro > 0) {
        cuts[ncuts++] = (Cut){t, intro - t, (int16_t)s0, 0};
        t = intro;
    }
    int note = -1;
    uint32_t last_type = 0, last_name = 0;
    g3_kind = -1;
    while (t < end && ncuts < cap) {
        if (last > 0 && t >= last + 500) {
            // the song's over: the venue's win shots, held to the end
            ncuts += ending_cuts(cuts + ncuts, t, (int32_t)(rings_till * 1000), end + 60000);
            break;
        }
        int bz = busy_at && t >= 0 && t / 500 < busy_n ? busy_at[t / 500] : -1;
#ifndef __vita__
        if (getenv("GHV_NOCAMBUSY"))
            bz = -1;                    // tests: World Tour's chain alone
#endif
#ifndef __vita__
        static int forced = -1;
        if (forced < 0)
            forced = getenv("GHV_WTNOTE") != NULL;
#else
        enum { forced = 0 };
#endif
        const bool as_g3 = g3 && !follow && !forced;
        note = as_g3 ? g3_note(in_ranges(solos, nsolos, t), bz) : next_note(note, in_ranges(solos, nsolos, t), bz);
        int32_t len = as_g3 ? g3_length() : len_for(note), stop = on_beat(c, t + len);
        if (stop - t < 700)
            stop = on_beat(c, t + len + 500);
        if (stop - t < 700)
            stop = t + len;
        if (follow && busy_at && t >= 0) {
            // Arcade: a cut where the chart moves on to someone else (not before the shot's had 0.7 s)
            for (int k = (t + 700) / 500; k < busy_n && k * 500 < stop; k++)
                if (busy_at[k] >= 0 && busy_at[k] != bz) {
                    stop = on_beat(c, k * 500);
                    if (stop - t < 700)
                        stop = k * 500;
                    break;
                }
        }
        if (last > 0 && t < last + 500 && stop > last + 500)
            stop = last + 500;
        int s = pick_shot(note, last_type, last_name);
        if (s < 0)
            break;
        last_type = type_of(s), last_name = name_of(s);
        cuts[ncuts++] = (Cut){t, stop - t, (int16_t)s, (uint8_t)note};
        t = stop;
    }
    plat_log("wtcam: %d cuts for the song", ncuts);
}

void wtcam_song_own(const uint32_t * at, const uint8_t * notes, int n, double last_note, double rings_till)
{
    // a World Tour song's own cuts (its <song>_cameras_notes): each camera note picks its kind of shot from the
    // venue's, held till the next; the venue's intro before the first, its win shots once the song's over
    if (!W.nshot || n <= 0 || !cuts)
        return;
    int32_t last = (int32_t)(last_note * 1000), intro_len = ncuts && cuts[0].start_ms < 0 ? cuts[0].len_ms : 0;
    Cut first = cuts[0];
    Cut * cut = calloc((size_t)n + 8, sizeof(Cut));
    if (!cut)
        return;
    int k = 0;
    uint32_t last_type = 0, last_name = 0;
    memset(own_last, 0, sizeof(own_last));
    if (intro_len)
        cut[k++] = first;
    for (int i = 0; i < n; i++) {
        int note = notes[i];
        if (note < 3)
            continue;               // (CameraCuts_EnableChangeCam: not a shot)
#ifndef __vita__
        if (getenv("GHV_WTNOTE"))
            note = atoi(getenv("GHV_WTNOTE"));
#endif
        int32_t t = (int32_t)at[i];
        if (last > 0 && t >= last + 500)
            break;
        int s = pick_shot(note, last_type, last_name);
        if (s < 0)
            continue;
        if (k && cut[k - 1].start_ms + cut[k - 1].len_ms > t)
            cut[k - 1].len_ms = t - cut[k - 1].start_ms;
        if (k && cut[k - 1].len_ms <= 0)
            k--;
        last_type = type_of(s), last_name = name_of(s);
#ifndef __vita__
        if (getenv("GHV_CAMLOG")) {
            int arr = -1;
            for (int q = 0; q < W.narr; q++)
                if (s < OWN_BASE && s >= W.first[q] && s < W.first[q] + W.count[q])
                    arr = q;
            plat_log("wtcut %6d note %2d shot %2d in %s", t, note, s, arr >= 0 ? W.sfx[arr] : s >= OWN_BASE ? "ours" : "?");
        }
#endif
        cut[k++] = (Cut){t, 1 << 30, (int16_t)s, (uint8_t)note};
    }
    if (last > 0 && k && pick_from("win") >= 0) {
        int32_t t = last + 500;
        if (cut[k - 1].start_ms < t)
            cut[k - 1].len_ms = t - cut[k - 1].start_ms;
        k += ending_cuts(cut + k, t, (int32_t)(rings_till * 1000), 1 << 30);
    }
    if (k < 2) {
        free(cut);
        return;
    }
    free(cuts);
    cuts = cut;
    ncuts = k, cuts_cap = n + 8;
    plat_log("wtcam: the song's own %d cuts", ncuts);
}

// who's alone in a camera note's shot, near enough to fill it (-1: there are several, or it's far off)
static int shot_member(int note)
{
    return note == 33 || note == 38 ? me : note == 34 ? 1 : note == 35 ? 0 : note == 36 ? 3 : note_member(note);
}

// a wide shot for a cut (Star Power's: the whole place is doing something), another than the one before it
static void go_wide(int k)
{
    for (int tries = 0; tries < 6; tries++) {
        static const uint8_t wide[3] = {28, 28, 29};
        const int note = wide[rnd() % 3], s = pick_shot(note, k ? type_of(cuts[k - 1].shot) : 0, k ? name_of(cuts[k - 1].shot) : 0);
        if (s < 0 || (k && s == cuts[k - 1].shot))
            continue;
        cuts[k].shot = (int16_t)s, cuts[k].note = (uint8_t)note;
        return;
    }
}

// Somebody (who: a member; -1 nobody in particular; -2: everybody, to be seen from far off) is about to do something else, some time from t0 to t1: the picture cuts then. In one shot they're seen to melt from the one thing into
// the other ("the singer just teleports to the next animation" - the user); across a cut nobody sees it. A cut that's there already does, else the nearest is brought to it, or the shot that's
// on is cut in two, its second half somebody's who shows it. (Not in the song's opening shot, nor its last.) When it cuts, seconds; -1: it doesn't
double wtcam_want(double t0, double t1, int who, int of)
{
    enum { NEAR = 1300, SHORT = 1000 };
    const int32_t a = (int32_t)(t0 * 1000), b = (int32_t)(t1 * 1000);
    if (ncuts < 3 || b < 500 || b < a)
        return -1;
    int i = 0;                              // (the shot that's on at a)
    while (i + 1 < ncuts && cuts[i + 1].start_ms < a)
        i++;
    if (i + 2 >= ncuts)
        return -1;
    int n = i + 1;
    if (cuts[n].start_ms <= b) {
        cuts[n].held = 1;
        if (who == -2)
            go_wide(n);
        return cuts[n].start_ms / 1000.0;
    }
    const int32_t before = a - cuts[i].start_ms, after = cuts[n].start_ms - b;
    // (Guitar Hero 3's way, in a shot of one of them alone: what somebody else does isn't in it. Cut for that too, its long shots were halved: 99 cuts in a song that has 56)
    if (g3 && of >= 0) {
        const int shown = shot_member(cuts[i].note);
        if (shown >= 0 && shown != of)
            return -1;
    }
    int k = -1;
    int32_t at = 0;
    if (i > 0 && !cuts[i].held && cuts[i].start_ms > seen_ms && before <= NEAR && before <= after && a - cuts[i - 1].start_ms >= SHORT && cuts[n].start_ms - a >= SHORT)
        k = i, at = a;
    else if (!cuts[n].held && after <= NEAR && cuts[n + 1].start_ms - b >= SHORT && b - cuts[i].start_ms >= SHORT)
        k = n, at = b;
    if (k > 0) {
        const int32_t end = cuts[k].start_ms + cuts[k].len_ms;
        cuts[k].start_ms = at, cuts[k].len_ms = end - at, cuts[k].held = 1;
        cuts[k - 1].len_ms = at - cuts[k - 1].start_ms;
        if (who == -2)
            go_wide(k);
        return at / 1000.0;
    }
    // (in two: as near its middle as the stretch lets it be)
    at = cuts[i].start_ms / 2 + cuts[n].start_ms / 2;
    at = at < a ? a : at > b ? b : at;
    if (i < 1 || at - cuts[i].start_ms < SHORT || cuts[n].start_ms - at < SHORT)
        return -1;
    if (ncuts + 1 > cuts_cap) {
        Cut * c = realloc(cuts, (size_t)(cuts_cap + 64) * sizeof(Cut));
        if (!c)
            return -1;
        cuts = c, cuts_cap += 64;
    }
    // (their whole self more often than their face: they're about to do something)
    static const uint8_t theirs[4][4] = {{24, 23, 24, 29}, {14, 13, 14, 29}, {9, 8, 9, 29}, {19, 18, 19, 29}}, all[4] = {29, 28, 31, 30};
    int note = who >= 0 ? theirs[who & 3][rnd() & 3] : all[rnd() & 3], s = pick_shot(note, type_of(cuts[i].shot), name_of(cuts[i].shot));
    if (s < 0 || s == cuts[i].shot)
        note = 28, s = pick_shot(note, type_of(cuts[i].shot), name_of(cuts[i].shot));
    if (s < 0 || s == cuts[i].shot)
        return -1;
    memmove(cuts + n + 1, cuts + n, (size_t)(ncuts - n) * sizeof(Cut));
    ncuts++;
    cuts[n] = (Cut){at, cuts[i].start_ms + cuts[i].len_ms - at, (int16_t)s, (uint8_t)note, 1};
    cuts[i].len_ms = at - cuts[i].start_ms;
    if (who == -2)
        go_wide(n);
    return at / 1000.0;
}

int wtcam_cuts(void)
{
    return ncuts;
}

// when the picture cuts next after t (seconds; 1e9: not again)
double wtcam_next(double t)
{
    const int32_t ms = (int32_t)(t * 1000);
    int lo = 0, hi = ncuts;
    while (lo < hi) {
        const int m = (lo + hi) / 2;
        if (cuts[m].start_ms > ms)
            hi = m;
        else
            lo = m + 1;
    }
    return lo < ncuts ? cuts[lo].start_ms / 1000.0 : 1e9;
}

static float smooth(float u)
{
    u = u < 0 ? 0 : u > 1 ? 1 : u;
    return u * u * (3 - 2 * u);
}

// ccam_sethandcamparams' noise: a few sines of World Tour's periods (per frame at 60: x 60 a second)
static float wave(double t, float base, const float * mult, int n, float phase)
{
    float s = 0;
    for (int i = 0; i < n; i++)
        s += sinf((float)(t * base * mult[i] * 60 * 6.2831853) + phase * (i + 1));
    return s / (float)n;
}

// one of ours now: along its way as fast as the shot is long (a long one doesn't crawl: it's there after six seconds and drifts), its tilt in its up
static void own_view(const OwnShot * s, double t, float secs, float len, WtView * out)
{
    const float over = len > 6 || len <= 0 ? 6 : len < 1.2f ? 1.2f : len;
    float u = secs / over;
    u = u < 0 ? 0 : u > 1 ? 1 : u;
    u = u * (1.25f - 0.25f * u * u) / 1.0f;                     // (slowing a little into its end)
    u = u > 1 ? 1 : u;
    WtCam * c = &out->a;
    own_eye(s, u, c->eye);
    c->who = c->look = s->look, c->bone = s->bone;
    c->hfov = s->hfov[0] + (s->hfov[1] - s->hfov[0]) * u;
    c->sox = s->sox[0] + (s->sox[1] - s->sox[0]) * u, c->soy = s->soy[0] + (s->soy[1] - s->soy[0]) * u;
    // (its line of sight: at the place, or about where they are - wt_frame turns it to where they really are)
    float f[3], l = 0;
    for (int i = 0; i < 3; i++)
        f[i] = s->at[0][i] + (s->at[1][i] - s->at[0][i]) * u - c->eye[i], l += f[i] * f[i];
    l = 1 / sqrtf(l > 1e-8f ? l : 1e-8f);
    for (int i = 0; i < 3; i++)
        c->fwd[i] = f[i] * l;
    out->roll = (s->roll[0] + (s->roll[1] - s->roll[0]) * u) * 0.0174533f;
    c->up[1] = 1;
    out->b = *c;
    out->u = 0, out->fov_scale = 1, out->own = true;
    static const float m134[3] = {1, 3, 4}, m116[2] = {1, 16};
    out->shake[0] = 0.0040f * wave(t, 0.013f, m134, 3, 0.7f);
    out->shake[1] = 0.0045f * wave(t, 0.017f, m134, 3, 1.9f);
    out->drift[0] = 0.03f * wave(t, 0.0023f, m116, 2, 2.3f);
    out->drift[1] = 0.02f * wave(t, 0.0023f, m116, 2, 4.1f);
}

// Keep the original timing on long cuts. On a short cut, leave a lead-in
// and finish the move before the next cut. Never whip across a very short shot.
static float cut_clock(float secs, float len, float hold, float move)
{
    if (len <= 0 || len >= hold + move) return secs;
    float duration = fminf(move, fmaxf(0.55f, len * 0.65f));
    float start = fmaxf(0, len - duration);
    return hold + (secs - start) * move / duration;
}

bool wtcam_view(double t, WtView * out)
{
    if (!ncuts)
        return false;
    int32_t ms = (int32_t)(t * 1000);
    seen_ms = ms;
    int lo = 0, hi = ncuts - 1;
    while (lo < hi) {
        int m = (lo + hi + 1) / 2;
        if (cuts[m].start_ms <= ms)
            lo = m;
        else
            hi = m - 1;
    }
    const Cut * c = &cuts[lo];
    float secs = (float)(ms - c->start_ms) / 1000.0f, len = c->len_ms / 1000.0f;
    memset(out, 0, sizeof(*out));
    out->cut = lo + 1;
    if (c->shot >= OWN_BASE) {
        own_view(&own[c->shot - OWN_BASE], t, secs, len, out);
        out->note = c->note;
        return true;
    }
    const Shot * s = &W.shot[c->shot];
    out->a = s->cam[0];
    out->b = s->ncam > 1 ? s->cam[1] : s->cam[0];
    out->fov_scale = 1;
    out->crowdoff = s->flags & 1;
    out->note = c->note;
    bool hand = false;
    float apos = 0.05f, arot = -0.08f;
    switch (s->ctl) {
    case CT_TWO:
        out->u = len > 0 ? secs / len : 0;          // (ccam_domorph's own pace: even)
        hand = (s->flags & (2 | 8)) != 0;
        break;
    case CT_PAN:
        out->u = smooth(cut_clock(secs, len, 2, 1) - 2);
        hand = true;
        break;
    case CT_QUICK:
        out->u = smooth((cut_clock(secs, len, 2, 0.75f) - 2) / 0.75f);
        hand = true;
        break;
    case CT_ZOOM2: {
        // two seconds, then the lens to 50 degrees, back to 53, settling on 51
        float f0 = s->cam[0].hfov, f = f0, z = cut_clock(secs, len, 2, 1.28f) - 2;
        if (z > 0)
            f = z < 0.6f ? f0 + (50 - f0) * smooth(z / 0.6f)
                : z < 0.7f ? 50
                : z < 0.95f ? 50 + 3 * smooth((z - 0.7f) / 0.25f)
                : z < 0.98f ? 53 : 53 - 2 * smooth((z - 0.98f) / 0.3f);
        out->fov_scale = f / (f0 > 1 ? f0 : 1);
        hand = true;
        break;
    }
    case CT_ORBIT:
        out->u = 0;
        hand = true;
        apos = 0.01f, arot = -0.01f;                 // (SetHandCamDriftOnly: the drift without the shake)
        break;
    case CT_ORBITMORPH:
        out->u = len > 0 ? secs / len : 0;
        hand = true;
        apos = 0.01f, arot = -0.01f;
        break;
    case CT_THREEPOS:
    case CT_FOURPOS:
        // (the extra positions aren't in the shot: the stored pair is eased as a step move)
        out->u = smooth(cut_clock(secs, len, 1, 1) - 1);
        hand = true;
        break;
    case CT_STEP:
        out->u = smooth(cut_clock(secs, len, 1, 1) - 1);
        hand = true;
        break;
    case CT_SPLINE:
        out->u = len > 0 ? smooth(secs / len) : 0;
        hand = true;
        break;
    case CT_ENCORE:
        out->u = 0;
        hand = true;
        apos = 0.01f, arot = -0.01f;
        break;
    default:                                         // CT_HAND, CT_STATIC
        out->u = 0;
        hand = s->ctl == CT_HAND;
        break;
    }
    if ((s->ctl == CT_ORBIT || s->ctl == CT_ORBITMORPH) && len > 0) {
        // ccam_orbit about the up axis through what it's on: orbit degrees over the shot
        float ang = s->orbit * 3.14159265f / 180 * secs / len, ca = cosf(ang), sa = sinf(ang);
        WtCam * w = &out->b;
        *w = out->a;
        float px = w->eye[0], pz = w->eye[2], fx = w->fwd[0], fz = w->fwd[2];
        // round the point 6 m ahead (the stage)
        float cx = px + fx * 6, cz = pz + fz * 6;
        w->eye[0] = cx + (px - cx) * ca - (pz - cz) * sa;
        w->eye[2] = cz + (px - cx) * sa + (pz - cz) * ca;
        w->fwd[0] = fx * ca - fz * sa;
        w->fwd[2] = fx * sa + fz * ca;
        out->u = 1;
    }
    if (hand) {
        // CameraCuts_SetHandCamParams: motionx/y the lens's shake, amplitudeposition/rotation its slow wander
        static const float m134[3] = {1, 3, 4}, m116[2] = {1, 16}, m1[1] = {1};
        float close = (s->flags & 4) ? 0.6f : 1;
        out->shake[0] = 0.034f * 0.1f * close * wave(t, 0.013f, m134, 3, 0.7f);
        out->shake[1] = 0.04f * 0.1f * close * wave(t, 0.017f, m134, 3, 1.9f);
        out->shake[2] = arot * 0.1f * wave(t, 0.0023f, m1, 1, 0.3f);
        out->drift[0] = apos * wave(t, 0.0023f, m116, 2, 2.3f);
        out->drift[1] = apos * 0.6f * wave(t, 0.0023f, m116, 2, 4.1f);
    }
    return true;
}

// World Tour's jumbotron camera (guitar_movies.qb: the zone's closeups, else its singer shots, each its first
// camera, still, five seconds before the next)
bool wtcam_feed(double t, WtView * out)
{
    int a = find_arr("closeups");
    if (a < 0)
        a = find_arr("singer");
    if (a < 0 || !W.count[a])
        return false;
    int n = W.count[a], k = (int)(t > 0 ? t / 5 : 0) % n;
    for (int tries = 0; tries < n; tries++, k = (k + 1) % n) {
        const Shot * s = &W.shot[W.first[a] + k];
        if (s->ctl < 0 || !s->ncam)
            continue;
        memset(out, 0, sizeof(*out));
        out->a = out->b = s->cam[0];
        out->fov_scale = 1;
        out->note = -1;
        return true;
    }
    return false;
}

#ifndef __vita__
bool wtcam_shot(int i, WtCam * out)
{
    for (int s = 0; s < W.nshot; s++)
        for (int c = 0; c < W.shot[s].ncam; c++)
            if (i-- == 0) {
                *out = W.shot[s].cam[c];
                return true;
            }
    return false;
}
#endif
