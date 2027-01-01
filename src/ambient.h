// What lives in a venue's air all song long, whatever the show does: dust in the light, fireflies over a swamp, bats round a tower, lanterns on the boats, steam off a street
// (see ambient.c). Worked out from the clock alone, nothing kept from frame to frame
#pragma once
#include "stagefx.h"

// zone: the venue's own name; beat: the song's quarter notes so far; loud: how much of the band is playing, 0 to 1
void ambient_draw(const StageFx * f, const Venue3D * v, const char * zone, double beat, float loud);
// and what it does for Star Power (starshow.inc), over that: since when (seconds), and how much of it (0 to 1: up as it's let go, away after it's over)
void ambient_star(const StageFx * f, const Venue3D * v, const char * zone, double beat, float loud, float since, float k);
// whether the crowd's turned on the band, once a frame (steps: 60ths of a second): nobody plays ball then
void ambient_mood(bool turned, float steps);
// lasers off the truss over the crowd, k of them (0 to 1), in this colour: fans that sweep with the beat and cross (a chorus that's going well, Star Power)
void ambient_lasers(const StageFx * f, double beat, float k, const float colour[3], const float other[3]);
void ambient_free(void);
