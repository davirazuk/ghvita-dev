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
int ls_beams(const LsBeam ** out);
// where the venue's lamp housings hang (its lighting rig), up to max; 0: none loaded
int ls_housings(float (*out)[3], int max);
// the ambient light's colour x intensity (World Tour's light on everything that isn't near a lamp)
void ls_ambient(float out[3]);
// a light's colour x intensity and falloff now (index as the file lists them); false: off or none
int ls_light_count(void);
// the rig's light reaching p (the venue's metres): colour x intensity summed, and the unit way toward it
void ls_light_at(const float p[3], float col[3], float dir[3]);
bool ls_light(int i, float pos[3], float col[3], float * a0, float * a1, int * type);
// a World Tour song's own lightshow, when the import found the chart's song on the disc
bool ls_song(const char * title, const char * artist);
// its mood and step at t (false: none, or before its first mood); strobe: its strobe's flash toggled on
bool ls_song_at(double t, int * mood, int * step, bool * strobe);
int ls_song_cams(const uint32_t ** at, const uint8_t ** notes);     // its own camera notes (0: none)
