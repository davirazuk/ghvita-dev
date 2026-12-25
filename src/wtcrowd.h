// World Tour's crowd on its own venues (see wtcrowd.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "band3d.h"
#include "crowd3d.h"
#include "gfx.h"

bool wtcrowd_load(const char * zone);       // false: the venue has none (the game's own crowd then)
void wtcrowd_ground(const struct Venue3D * v);      // after it, once: them on the ground of the venue they're in
bool wtcrowd_ready(void);
void wtcrowd_free(void);
// mood: 0 bad, 1 normal, 2 good, 3 Star Power; all, from_stage: the light all round them and the stage's; stage: where they face; most: no more of them than
// this; view_n: whose view it is (0 the picture's, 1 the big screen's)
void wtcrowd_draw(const Band3DDraw * cam, double beat, double beat_len, int mood, const float all[3], const float from_stage[3], const float stage[3], float bounce, int most,
                  int view_n, const CrowdLook * look);        // look: how they are where they're people and not pictures (crowd3d.h)
// where one of them holds a camera up (any n: taken round the crowd); false: no crowd
bool wtcrowd_hand(uint32_t n, float p[3]);
int wtcrowd_near(const float mid[3], float front, float deep);    // how many stand that near the front of the stage
void wtcrowd_fill_find(const struct Venue3D * v, const float (*mark)[3], const char * out);     // tools: where more of them could stand, added to that file
