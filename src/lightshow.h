// World Tour's lightshow on its own venues: the zone's lights and beam housings, its snapshots (what every light and
// beam does), the moods' snapshots by how well the band plays, played as World Tour's lightshow plays them
// (lightshow.qb: a mood enters on its first snapshot, its events step it on, blending over the lightshow's time)
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { LS_INTRO, LS_BLACKOUT, LS_FLARE, LS_STROBE, LS_WASH, LS_PRELUDE, LS_EXPOSITION, LS_RISING, LS_TENSION, LS_CLIMAX,
       LS_FALLING, LS_RESOLUTION, LS_PYRO, LS_SILHOUETTE, LS_MOODS };

typedef struct {
    float pos[3], dir[3];       // where it hangs and where its beam goes
    float r0, r1, range;        // the cone's radius at the lamp and at its end, and how far
    float col[3];               // the beam's colour x density (0..1)
    int kind;                   // 1 a flat beam, 2 soft edged, 3 a solid one
} LsBeam;

bool ls_load(const char * zone);            // <venue dir>/<zone>.lsh; false: the venue has none
bool ls_ready(void);
// the song's look now: mood (LS_*), step (each new one moves to the mood's next snapshot), quality (0 poor, 1 medium,
// 2 good); t in seconds
void ls_update(double t, int mood, int step, int quality);
void ls_snapshot(double t, int index);    // the file's snapshot index, played (a set with no moods)
void ls_strobe(bool on);                    // a strobe's flash (the snapshot's own), off between
void ls_pace(double beat_len);          // (seconds a beat: how soon one look may follow another)
void ls_sweep(double beat, float energy, bool star);
int ls_beams(const LsBeam ** out);
// where the venue's lamp housings hang (its lighting rig), up to max; 0: none loaded
int ls_housings(float (*out)[3], int max);
// the ambient light's colour x intensity (World Tour's light on everything that isn't near a lamp): the room's, or what's asked for
enum { LS_ROOM, LS_BAND, LS_DRUMMER, LS_VOCALIST, LS_GUITARIST, LS_BASSIST, LS_CROWD, LS_THING };
void ls_ambient(float out[3]);
void ls_ambient_of(int what, float out[3]);
void ls_aimed_at(int what, float out[3]);      // the lamps with no place of their own that light it from one side (the crowd's: the stage's)
int ls_ambient_light(int what);                 // which of its lights that is (-1: none)
// a light's colour x intensity and falloff now (index as the file lists them); false: off or none
int ls_light_count(void);
int ls_snap_now(void);                          // which look it's in, or on its way to (-1: no show)
int ls_snaps(void);                             // how many looks its show has, and what a light is in one: its colour x intensity (false: off in it)
bool ls_snap_light(int s, int light, float col[3]);
typedef struct {
    int light, type;            // ls_light's index; 0 a point, 1 a spot, 3 from one side everywhere
    float pos[3], dir[3], a0, a1, power, hot, field;
} LsLamp;
float ls_cone(float cs, float hot, float field);
int ls_world_lights(LsLamp * out, int max);     // the lamps that light the venue's own walls and floor
// World Tour's light on one of the band standing at p (the venue's metres; who: 0 the drummer, 1 the singer, 2 the guitarist, 3 the bassist): the
// band's own lamps, theirs and the room's. All floats: eased as one
typedef struct {
    float amb[3];               // the light all round them, colour x intensity
    struct {
        float col[3], dir[3];   // its colour x intensity summed; the way toward it, the shorter the more ways it comes from
    } from[3];                  // 0 the crowd's side of them, 1 behind them on the left (as the crowd sees it), 2 behind them on the right
    float low;                  // how much of it all comes from below (footlights), 0..1
} LsOn;
void ls_on(int who, const float p[3], LsOn * out);
bool ls_behind(float out[3]);                   // where the light behind them comes from, over the whole show (unit; false: no lamp there)
bool ls_light(int i, float pos[3], float col[3], float * a0, float * a1, int * type);
// a World Tour song's own lightshow, when the import found the chart's song on the disc
bool ls_song(const char * title, const char * artist, const char * own);
// its mood and step at t (false: none, or before its first mood); strobe: its strobe's flash toggled on
bool ls_song_at(double t, int * mood, int * step, bool * strobe);
int ls_song_cams(const uint32_t ** at, const uint8_t ** notes);     // its own camera notes (0: none)
int ls_song_spots(const float ** col);          // who it has in a follow spot, a bit each (-1: it doesn't say)
unsigned ls_song_pyro(void);                    // the jets it's asked for since the last call
// the follow spots, and a colour over the whole show: what World Tour's scripts ask of them, and our own director
void ls_follow(const float want[4], const float at[4][3], const float from[4][3], const float * col);
float ls_followed(int r, float col[3]);         // how much of one is on a member, and its colour
void ls_colour(int which);
