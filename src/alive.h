// What the band pay attention to while they play, and what their faces do about it (alive.c). World Tour's captures are whole performances, but nobody in them looks at anybody: each was
// recorded alone. Here each of the four has something they're looking at - their own hands, the crowd, one of the others, whoever's soloing, now and then the lens - and changes it as
// people do, for a reason when there is one: a section about to begin (they look at the drummer), a solo, a wrong note, Star Power, the last chord. Numbers only, no drawing: game.c
// says how things are (AliveScene), band3d.c turns the heads and the eyes (Band3DDraw.look, .smile ...)
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool here;                  // on the stage
    float head[3];              // where their head is (the stage's space, metres)
    float work[3];              // what their hands are at: a guitar's neck, the snare; the singer's: straight ahead
    bool playing, solo;         // their part's sounding; a solo of theirs
    float busy;                 // notes a second, just now
} AliveWho;

typedef struct {
    double t;                   // the song's time
    uint32_t song;              // which song (the same looks each time it's played)
    AliveWho who[4];            // the drummer, the singer, the guitarist, the bassist
    float mid[3], half;         // the stage's middle at their feet, half its width; the crowd's toward z
    float eye[3];               // the lens
    int shot;                   // who a close shot of it's on (-1: none)
    double to_section;          // seconds till the song's next section (1e9: none)
    double beats;               // the song's beats so far
    float beat;                 // how long one is
    bool big;                   // a chorus
    float rock;                 // how the crowd's taking it, 0..1
    bool star;                  // Star Power's on
    int me;                     // whose part is being played by a person (-1: nobody's)
    double miss_t, up_t;        // when they last lost a streak worth having, when the multiplier last went up
    float sung;                 // how open the singer's mouth is, 0..1 (less than nothing: no words now)
    double last;                // when the last note ends
    float struck[4];            // seconds since lightning hit each (9: long ago)
} AliveScene;

typedef struct {
    float at[3], k;             // what they look at (the stage's space), how much of the way the head goes to it
    float smile, strain, brow;  // their face, 0..1 each
    float mouth;                // singing along (not the singer's: theirs is the words' own)
    float nod;                  // a nod at somebody, on top of the music's (radians)
} AliveNow;

void alive_tick(const AliveScene * s, AliveNow out[4]);     // once a frame
