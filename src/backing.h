// Something to play for whoever in the band the chart has nothing for: made from what it does have, for the stage alone (never to be played or scored)
#pragma once
#include "chart.h"

// part: PART_GUITAR, PART_BASS or PART_DRUMS. NULL: nothing to go by. Given back with backing_free
Part * backing_part(const Chart * c, int part);
void backing_free(Part * p);
