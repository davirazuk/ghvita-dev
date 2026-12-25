// The band as figures cut out of card (Options > Band on stage > Cardboard). See cards.c
#pragma once
#include "band3d.h"
#include <stdbool.h>
#include <stdint.h>

// where a card is and how it's held, worked out a frame at a time by cards_move
typedef struct {
    float up;                   // how far up it's come from lying flat on the floor: 0 .. 1
    float lean;                 // leaning to its right about its foot (radians)
    float bend;                 // its top behind its middle (radians more, at the top)
    float turn;                 // turned about its own up: 0 its face, pi its back
    float lift;                 // off the floor (metres)
    float shake;                // (what a miss gives it: 1 .. 0)
} CardHold;

// what the song's doing to it
typedef struct {
    double t;                   // the song's time
    double beat;                // and its beat
    float energy;               // how loud it is, 0 .. 1
    bool playing;               // their part's going
    bool star;                  // Star Power's on
    double star_t, leap_t;      // when it came on; when the band last leapt
    double end_t;               // when the last note's over (0: not known)
    bool failed;
    float hit, miss;            // the player's own: a note just hit, one just missed (1 .. 0)
} CardSong;

bool cards_can(void);           // a figure can be drawn into a picture of its own here
void cards_song(void);          // a song begins: they all lie flat
void cards_free(void);          // their pictures let go
void cards_lite(int step);      // the device is behind its time (game.c's steps): drawn again less often, then with fewer edges
const CardHold * cards_move(int r, const CardSong * s);     // r: 0 the drummer .. 3 the bassist

// r's model as d has it (its pose, its light; not its camera) drawn into the card's picture, if that's due
// (d->fresh: they're doing something else as of this cut: at once)
void cards_draw(int r, Band3D * m, const Band3DDraw * d, double t);
// and the card stood on the stage: its foot at x, y, a metre of it ppm; light: what falls on it; near: the one the camera's on
void cards_put(int r, const CardHold * h, float x, float y, float ppm, const float light[3], const float glow[3], float glow_k);
void cards_shadow(int r, const CardHold * h, float x, float y, float ppm);
