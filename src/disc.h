#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
// The player's own Guitar Hero World Tour (Xbox 360) disc image, read on the device itself: its venues are
// converted into the game's own venue files (data/disc/venue3d), then the image is deleted. Nothing from it is
// ever shipped with the game.
#pragma once
#include <stdbool.h>

// a World Tour disc image where a player would leave one (Downloads, the card's root, the data folder); false: none
bool disc_find(char * path, int size);
// convert its venues; progress(0..1, what) as it goes. true: done (the image can go)
bool disc_import(const char * iso, void (*progress)(float done, const char * what));
// the folder the converted venues are in ("<data>disc/venue3d/"), or NULL when there are none
const char * disc_venue_dir(void);
bool disc_ui_import(const char * iso);       // World Tour's menu pieces as disc/ui/*.png (quick; once)
bool disc_import_current(void);         // this build's importer has made what's there (an older one's: import again)
bool disc_unpack_bake(int build);       // unpack the World Tour bake shipped in an update (no ISO needed); build: this one's number
// the folder the converted band is in ("<data>disc/band3d/": band.txt names them), or NULL when there's none
const char * disc_band_dir(void);
// where the bake is read in place (the Vita): an older unpacked copy in data/disc removed. Before anything reads disc/
void disc_drop_unpacked(void);

// a zone's own camera shot on a band member (0 drummer, 1 singer, 2 guitarist, 3 bassist), in the stage's axes
typedef struct {
    int who;
    float eye[3], fwd[3], up[3];
    float hfov;                 // degrees, across the screen
    int lookat, anchor;         // who it keeps framed (-1: none) and their head (0) or chest (1)
    float sox, soy;             // where on the screen that lands (x right, y down, -1..1)
} DiscCam;
int disc_cameras(const char * zone, DiscCam * out, int max);    // 0: none (the venue isn't the disc's)

// World Tour's own songs (charts, and audio from the image's XMA) into songs/, a song at a time on a background
// thread; each finished one comes out of disc_songs_take for the song list
void disc_songs_have(const char * name, const char * folder);         // one that's in the library already ("aggro", its source without ghwt:): told of each before disc_songs_start, they aren't made again
void disc_songs_start(const char * iso);
void disc_songs_stop(void);             // (back when the worker has stopped)
bool disc_songs_take(char * folder, int size);
bool disc_songs_status(char * out, int size);   // what it's doing, while it is
bool disc_songs_any(void);              // songs have come in from the image

// a guitarist's or bassist's frames and fret-hand layers from a song's own loop (World Tour's), posed now
// a drummer's own performance in a song (World Tour's 11 full-song captures), posed at the song's time: his own
// skeleton's bones (disc_drum_bones) into mats, 12 floats each; false before it starts or past its end
typedef struct DiscDrum DiscDrum;
DiscDrum * disc_drum_open(const char * rocker, const char * song);
enum { DRUM_ENDINGS = 6 };
DiscDrum * disc_drum_wait(const char * rocker);          // how one of World Tour's sits a silence out: its time 0 is the last hit before it, 26 s of it
DiscDrum * disc_drum_ending(const char * rocker, int which, double last);       // how one of World Tour's ends a song, from its last hit on
double disc_perf_end(const DiscDrum * dd);
int disc_drum_bones(const DiscDrum * dd);
bool disc_drum_pose(DiscDrum * dd, double t, float * mats);
void disc_drum_close(DiscDrum * dd);
// the same for the singer (role 1), the guitarist (2), the bassist (3): their moments in the song (World Tour's
// band_playclip). disc_perf_pose: how much of the pose is the moment's (0: none now, 1: all; in and out of it)
DiscDrum * disc_perf_open(const char * rocker, const char * song, int role);
float disc_perf_pose(DiscDrum * dd, double t, float * mats);
bool disc_perf_busy(const DiscDrum * dd, double t0, double t1);     // a moment (not a drummer's performance) going in t0..t1
#define PERF_HELD 1.35f          // (standing: 0.9-1.1 m; up on the barrier, jam2crowd: 1.9-2.2)
#define PERF_FEET 0.15f          // both feet this far off the floor for that long: they're up on something
float disc_perf_held_high(DiscDrum * dd, int i, float * low, float * feet);     // its pelvis' height held 0.7 s (and lowest), and how far off the floor both feet are for as long
int disc_perf_count(const DiscDrum * dd);
// every World Tour moment of a member (role 1 singer, 2 guitarist, 3 bassist) in song/band.txt, any song: the pool a
// song not World Tour's draws its moments from. name: the member's clip (g_metalsolo04, gsb_s_jam02, ...); beat_ms and
// phase: the beat it was played on in its own song and where in it it starts (thousandths)
typedef struct {
    uint32_t key;
    char name[40];
    int32_t len_ms, beat_ms, phase;
} DiscMoment;
int disc_moments(int role, DiscMoment * out, int max);
// how World Tour's band wins and loses (moves/ends.txt): kind 'W' won, 'L' lost, 'I' coming on; scene 0: one alone, else which of those made by all four together (a lost one from 10 on: 10 + the role whose fault it was)
typedef struct {
    uint32_t key;
    char name[48], kind;
    int scene;
    int32_t len_ms;
} DiscEnd;
int disc_ends(int role, DiscEnd * out, int max);
bool disc_ends_there(void);                 // this import has them
bool disc_ends_import(const char * iso, void (*progress)(float done, const char * what));      // those alone, from the same disc, into an import made before they were taken
// one of those captures by itself, as joints (the crowd's moves are made of them): see disc_band.inc
enum { MJ_PELVIS, MJ_BACK, MJ_CHEST, MJ_HEAD, MJ_SHOULDER, MJ_ELBOW = MJ_SHOULDER + 2, MJ_WRIST = MJ_ELBOW + 2, MJ_HIP = MJ_WRIST + 2, MJ_KNEE = MJ_HIP + 2, MJ_ANKLE = MJ_KNEE + 2,
       MJ_TOE = MJ_ANKLE + 2, MJ_COUNT = MJ_TOE + 2 };       // (two of the last seven: the left, the right)
typedef struct {
    float at[MJ_COUNT][3], turn[MJ_COUNT][9];
} DiscJoints;
typedef struct DiscMove DiscMove;
DiscMove * disc_move_open(const char * rocker, const char * name, uint32_t key);    // by its name in the songs, or (NULL) a performance's key. NULL: this import hasn't got it
void disc_move_close(DiscMove * m);
float disc_move_long(const DiscMove * m, float * beat, float * first);      // seconds; the beat it was made to, and how long into it the first one falls
void disc_move_at(DiscMove * m, float secs, DiscJoints * o);
void disc_move_rest(DiscMove * m, DiscJoints * o);      // with their arms out, as they're modelled
void disc_moves_dump(const char * path);
// a member's moments placed by the game: each at a time, played at a rate (its own song's tempo over this one's)
typedef struct {
    double at;
    uint32_t key;
    float rate;
    int32_t len_ms;
    bool together;              // with another member: on their marks for it
} DiscPlan;
DiscDrum * disc_perf_plan(const char * rocker, int role, const DiscPlan * plan, int n);
void disc_perf_quick(DiscDrum * dd, float in);          // each of them there in that long
void disc_perf_from(DiscDrum * dd, float s);
void disc_perf_cut(DiscDrum * dd, double t, bool stop);     // none of theirs from t on
DiscDrum * disc_end_open(const char * rocker, uint32_t key, double at);     // a drummer at one of disc_ends'
bool disc_perf_more(DiscDrum * dd, const DiscPlan * p, float in);        // one more after them: a song's ending
void disc_perf_stand(DiscDrum * dd);    // a singer's moments brought to the stand their performance (below) is at
// What a singer (role 1), a guitarist (2) or a bassist (3) does all song long: one of World Tour's captures, 55 seconds round, on the song's beat. The one
// that suits a song: World Tour's own for its songs (song: its name; NULL another's), or made to its tempo, as hard as it wants (heat 0
// easy .. 2 heavy), another for another song (pick), not the one beside them (not_this: its key). NULL: this import has none
typedef struct DiscShow DiscShow;
DiscShow * disc_show_open(const char * rocker, int role, const char * song, uint32_t pick, float bpm, int heat, uint32_t not_this);
void disc_show_close(DiscShow * w);
uint32_t disc_show_key(const DiscShow * w);
float disc_show_bpm(const DiscShow * w);     // the tempo it was made to
float disc_perf_mic(const DiscDrum * dd, int i, double in);         // how far a singer's mic is from their head, so long into a moment (metres)
int disc_show_mic(const DiscShow * w, float * away, int most);      // how far a singer has the mic from their mouth (0..1), beat by beat
// where they are in their two: each at its own beat, or on the way there (in, 0..1) from another place in it (was); and how far from the first to the
// second (to)
// (the third, where there is one, how they wait while their part's silent: rest, how far on the way there)
typedef struct {
    double beat[3], was[3];
    float in[3], to, rest;
    bool hidden;                // out of the picture
    int now;                    // the picture's just cut (1), or they're out of it (2): what's to change changes at once
    double next;                // and in how many seconds it cuts next
} DiscShowAt;
void disc_build_note(const char * who, const float * mats, int nb, int nf);     // a World Tour rocker's model read in: its build, for the poses made as they play
const uint8_t * disc_small(const char * path, size_t * n);      // a small file of the band's, read once and kept (NULL: not there)
bool disc_perf_turn(const DiscDrum * dd, double t);     // one of theirs begins or is over, if the picture cuts now
bool disc_perf_when(const DiscDrum * dd, int i, double * at, double * len);     // a moment of theirs: when, and how long (seconds)
DiscShow * disc_show_calm(const char * rocker, int role, float bpm, uint32_t not_this);
// a pose of a performance, at a beat of it, for how alike two are: where the head, the elbows, the hands, the feet and the instrument or the stand are
// from under the hips (metres). disc_show_apart: how far each is, on average, from the other's
#define SHOW_SHAPE 33
void disc_show_shape(DiscShow * w, double beat, float * shape);
float disc_show_apart(const float * a, const float * b);
// what they're doing at t, whole: their performances (none: NULL), a moment of theirs (dd) over it. How much of the pose is theirs (as disc_perf_pose: 1
// with a performance)
// (anew: in, their performances were changed at a cut; out, that or a moment was: nothing of the last pose is to be seen in this one)
float disc_show_pose(DiscShow * const show[3], const DiscShowAt * at, DiscDrum * dd, double t, float * mats, bool * anew);
// World Tour's jumps for Star Power and the choruses: which 0 the three's together, 1 and 2 each one's own (NULL: none).
// disc_leap_go starts it at a time (disc_perf_pose then poses it)
DiscDrum * disc_leap_open(const char * rocker, int role, int which);
void disc_leap_go(DiscDrum * dd, double t);
bool disc_leap_up(const DiscDrum * dd, double t);               // a leap that has its highest still to come at t, or only just behind it (its landing isn't)
bool disc_song_frames(const char * rocker, const char * song, int role, bool female, int nbones, int nframes,
                      const int32_t * lbone, int nl, float * mats, float * lay);
