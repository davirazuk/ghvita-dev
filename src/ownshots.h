// Shots of our own for a venue, beside World Tour's: the lens really moving - past the front row, up out of the crowd, round one of the band, low over the
// stage's boards. Made once a venue is up, each tried against its walls and lamps (see ownshots.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "band3d.h"
#include "wtcam.h"

typedef struct {
    const Venue3D * v;
    float mark[4][3];           // where the four of them stand
    bool on[4];                 // who's there
    bool people;                // the crowd's people and not pictures of them: it can be flown through
    uint32_t seed;              // the song's: another song, other shots
} OwnStage;

int ownshots_make(const OwnStage * s, OwnShot * out, int most);
