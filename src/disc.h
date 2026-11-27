// The player's own Guitar Hero World Tour (Xbox 360) disc image, read on the device itself: its venues are
// converted into the game's own venue files (data/disc/venue3d), then the image is deleted. Nothing from it is
// ever shipped with the game.
#pragma once
#include <stdbool.h>

// a World Tour disc image where a player would leave one (Downloads, the card's root, the data folder); false: none
bool disc_find(char * path, int size);
// convert its venues; progress(0..1, what) as it goes. true: done (the image can go)
bool disc_import(const char * iso, void (*progress)(float done, const char * what));
// the folder the converted venues are in ("<data>disc/venue3d/"), or NULL when there are none
const char * disc_venue_dir(void);
