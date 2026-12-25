// What a big show throws at the stage in a 3D venue, beside the jets of fire: the lamps' own glare in the lens, paper coming down over the band and the crowd,
// fireworks behind an open-air stage, white gas shot up along its front. Worked out from the clock alone, nothing kept from frame to frame (see stagefx.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "band3d.h"
#include "gfx.h"
#include "lightshow.h"

// the place: found once for a venue and where the band stands in it
typedef struct {
    const Venue3D * of;
    float mark[4][3], mid[3], half;     // where they stand, their middle, how far to either side
    float edge, low;                    // where the stage ends towards the crowd, and the floor below it
    float sky[8][3], out[8][3];         // places up behind the stage with nothing between them and the crowd, and over the crowd as the stage sees them
    int nsky, nout;                     // (none: there's a roof)
} StagePlace;
void stagefx_place(StagePlace * p, const Venue3D * v, const float mark[4][3]);

typedef struct {
    const Band3DDraw * cam;
    const StagePlace * at;
    double t;                           // the song's time
    const Sprite * dot, * paper, * smoke, * fire;   // (fire: four puffs of it, or NULL)
    float air[3];                       // the show's colour now
    bool small, calm;                   // a small device: fewer; flashes turned down
} StageFx;
void stagefx_glare(const StageFx * f, const LsBeam * beam, int n, float k);     // before the band is drawn: they stand in front of it
// each began at that time (long ago: nothing)
void stagefx_paper(const StageFx * f, double since);
void stagefx_rockets(const StageFx * f, double since, uint32_t seed);
void stagefx_gas(const StageFx * f, double since);
