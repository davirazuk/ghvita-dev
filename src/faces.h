// The rockers' portraits, taken of their own models on the player's machine and kept there (nobody's picture is shipped). See faces.c
#pragma once
#include "gfx.h"
#include <stdbool.h>

bool faces_can(void);                   // taken here (not a Vita, whose card would take a minute over them, nor a browser, which would fetch every model)
Tex * face_of(const char * who);        // NULL: not taken
bool face_known(const char * who);      // taken, or it can't be
bool face_take(const char * who, const char * model);   // now: a tenth of a second on a PC (their model loaded, and let go of again)
