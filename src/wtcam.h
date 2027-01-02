// World Tour's camera director, as its scripts (guitar_cameras.qb) run it, over a disc venue's own shots
// (<zone>.cam2, disc.c write_cameras2). See wtcam.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "chart.h"

typedef struct {
    int who;                    // -1 placed in the world, else the member it's locked to (already carried into the stage)
    float eye[3], fwd[3], up[3];
    float hfov;
    int look, bone;             // who it keeps framed (-1 none) and where on them: 0 head, 1 chest, 2 neck, 3 pelvis
    float sox, soy;             // where on the screen that lands
} WtCam;

// the camera now: one place, or two eased between (u: how far from a to b), plus World Tour's hand-held drift
typedef struct {
    WtCam a, b;
    float u;
    float fov_scale;            // a scripted zoom's (1: the shot's own)
    float shake[3];             // the hand-held camera's turn now: yaw, pitch, roll (radians)
    float drift[3];             // and its eye's wander (metres, in the camera's axes)
    bool crowdoff;
    int note;                   // the camera note the shot came from (tests' logs)
    int cut;                    // which cut of the song's this is (another number: another shot)
    bool own;                   // one of our own
    float roll;                 // and its tilt (radians)
} WtView;

// a shot of our own beside the venue's (ownshots.c): the lens on a curve through three places
enum { OWN_WIDE, OWN_GUITAR, OWN_BASS, OWN_SINGER, OWN_DRUMS, OWN_CROWD };
typedef struct {
    uint8_t kind;               // what it can stand in for
    int8_t look, bone;          // who it's of and where on them (as WtCam's); -1: the place at[]
    float eye[3][3], at[2][3];  // where it is as it starts, half way and at its end; what it looks at first and last
    float sox[2], soy[2], hfov[2], roll[2];     // first and last (roll: degrees)
} OwnShot;
void own_eye(const OwnShot * s, float t, float out[3]);
void wtcam_own(const OwnShot * s, int n);       // the venue's, before wtcam_song (0: none)

bool wtcam_load(const char * zone);     // false: no World Tour shots for it (not a disc venue)
bool wtcam_shot(int i, WtCam * out);    // tools: every lens it has for the venue, one after another; false: no more
bool wtcam_ready(void);
// the song's camera track, made the way World Tour's songs are cut, from the chart's beats; seed: the song's hash
// (the same song is always filmed the same: replays too). solo: the player's solos (may be NULL)
void wtcam_song(const Chart * c, uint32_t seed, const Range * solos, int nsolos, double intro_end, double last_note, double rings_till,
                int player);   // player: the member the player is (0 drums, 1 vocals, 2 guitar, 3 bass)
// who's busiest every half second of the song (0 drums, 1 singer, 2 guitar, 3 bass, -1 nobody): the next wtcam_song's
// cuts lean on their shots. Before wtcam_song
void wtcam_over(double t, bool lost, double first);     // the song's over at t: the venue's shots for a win or a loss, and the band's, for as long as it goes on
void wtcam_style(bool gh3);             // who cuts a song with no cuts of its own: Guitar Hero 3 (the default) or World Tour
void wtcam_follow(bool on);     // Arcade: wtcam_busy says whose part the chart is on; the shots follow it
void wtcam_busy(const int8_t * who, int n);
// a World Tour song's own camera notes over the cuts wtcam_song made (its intro kept)
void wtcam_song_own(const uint32_t * at, const uint8_t * notes, int n, double last_note, double rings_till);
double wtcam_want(double t0, double t1, int who, int of);   // a cut some time from t0 to t1, on them (-1 nobody in particular, -2 all of them from far off), since `of` changes then (-1: everybody): somebody's about to do something else. When; -1: there's no room
int wtcam_cuts(void);                   // how many the song has
double wtcam_next(double t);            // when the picture cuts next after t, seconds (1e9: not again)
bool wtcam_view(double t, WtView * out);
bool wtcam_feed(double t, WtView * out);     // the jumbotron's shot at t (false: the zone has none)
