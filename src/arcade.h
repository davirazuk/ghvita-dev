// Arcade's charter: the whole band made into one chart for two hands on buttons (no strum). Pure - a chart in, notes
// out - so test/arcade_test.c can run it over a whole library in seconds
#pragma once
#include <stdbool.h>
#include "chart.h"

typedef struct {
    int32_t time;           // microseconds
    uint32_t len;
    float height;           // its pitch in its phrase, 0 lowest .. 1 highest
} ArcSung;

typedef struct {
    Note * notes;           // (malloc'd, the caller's to free)
    uint8_t * src;          // each note's part (PART_*): whose stem a miss mutes
    uint8_t * lead;         // the part that has the chart there
    Range * sp;             // the Star Power phrases that have notes
    int count, sp_count;
    bool solo;              // one charted instrument alone
} ArcChart;

// four: 4-Lane (lanes 0-3), else 5. holds: a held note may go on under the other hand's taps. sp: the phrases to mark.
// false: nothing here to make one of
bool arcade_make(const Chart * c, int diff, bool four, bool holds, const ArcSung * sung, int nsung, const Range * sp, int nsp,
                 ArcChart * out);
