// World Tour's crowd on its own venues (see wtcrowd.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "band3d.h"
#include "gfx.h"

bool wtcrowd_load(const char * zone);       // false: the venue has none (the game's own crowd then)
bool wtcrowd_ready(void);
void wtcrowd_free(void);
// mood: 0 bad, 1 normal, 2 good, 3 Star Power; tint: the light on them; stage: where they face
void wtcrowd_draw(const Band3DDraw * cam, double t, double beat, double beat_len, int mood, const float tint[3], const float stage[3], float bounce);
// where one of them holds a camera up (any n: taken round the crowd); false: no crowd
bool wtcrowd_hand(uint32_t n, float p[3]);
