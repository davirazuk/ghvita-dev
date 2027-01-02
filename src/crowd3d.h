// The audience in three dimensions: people, not pictures of people. Each is one of the rockers' own far bodies (they ship with the game) in other colours, in
// a move of ours - nodding, a fist on the beat, clapping over the head, jumping - posed and lit by the graphics card, a few draws for all of them. A PC's
// (OpenGL 3.3): the Vita, phones and browsers keep wtcrowd's pictures, and so does a PC that can't
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct CrowdOne_ {
    float p[3], size;           // where their feet are, and how big (1: as the band)
    float yaw;                  // which way they face (radians round; 0: down -z, the stage's way from the floor)
    uint32_t id;                // who: their body, their colours and their moves (any number, but always theirs)
    bool woman;
    uint8_t ride;               // the boat they're on (venue3d_afloat; 0 none)
    uint8_t body, pose;         // (crowd3d_meet's)
    uint8_t way;                // which of the ways of moving is theirs, and one (crowd3d_deal; 0: by chance)
    uint8_t pit;                // in a pit, or round one: which of CrowdLook's, and one (0: no). Theirs isn't to turn to whoever's singing
    uint32_t guest[12];
} CrowdOne;

enum { CROWD_BEAMS = 6, CROWD_PIT = 96 };

// Somebody in a pit, or stepping back from one (wtcrowd.c works out where they go): what their body's doing, each their own
typedef struct {
    float speed, phase;         // how fast they're going (m/s), and where in their stride: 0..1, two steps of it
    float tip;                  // leaning into a turn, to their right
    float mosh;                 // bouncing on the spot with their elbows out (0..1)
    float shove, fall;          // both hands at somebody: how far through it they are (0 no .. 1 done); thrown back by one: 1 just now .. 0 over it
    float own;                  // as they'd stand in any case: 1 all of it
    float r;                    // a number of theirs, 0..1
    uint8_t as;                 // whose way of standing that is (their own pose)
    bool woman;
} CrowdPit;
// metres in a stride of two steps, at that speed: what their feet are posed by, and how far on they are in it
#define PIT_STRIDE(v) (0.85f + 0.38f * (v))

typedef struct {
    double beat;
    float beat_len;             // seconds
    int mood;                   // 0 bad, 1 normal, 2 good, 3 Star Power
    float go;                   // how loud the band is and how far they're won over (0..1): how much they move
    bool slow;                  // a slow song: arms in the air, lights in their hands
    bool big;                   // a chorus: most of them at the same thing, together
    double groan;               // the beat the player lost a long streak at (-1e9: not yet): hands to their heads
    bool quiet;                 // the band's gone down for a break, and they're won over: clapping it through
    double cheer;               // the beat something happened at that they shout about (a solo's end, Star Power, the last chord ...; -1e9: nothing yet)
    float star[3];              // whom they're looking at (whoever's singing, or soloing)
    float all[3], key[3];       // the light all round them, and the stage's
    float stage[3], half;       // the middle of the stage, and half its width: where that comes from
    float flash[3];             // lightning's and fire's, from the stage too
    // the show's own shafts that come down among them (wtcrowd.c picks them): where from, which way, how wide at the lamp and how much wider with every metre, and the colour
    struct { float at[3], wide[3], way[3], col[3]; } beam[CROWD_BEAMS];        // (wide: at the lamp, and by the metre)
    int beams;
    float fire[3][3];           // a bonfire among them: where, how far its light goes (fire[1][0]; 0: there's none), its colour now
    float fine;                 // the picture's real lines for each of the 544 it's laid out in
    const struct Venue3D * venue;       // what they're standing in
    float guard[3];             // the chest of whoever the shot is on: nobody's head or hands stand before it
    const struct CrowdOne_ * surfer;    // who's being carried over their heads (wtcrowd.c; NULL: nobody), and how far on their back they are (0..1)
    float surf;
    CrowdPit pit[CROWD_PIT];
    int pits;
} CrowdLook;

void crowd3d_deal(CrowdOne * who, int n);       // all of a floor: how each moves and who each is, so that nobody's beside their own double
void crowd3d_prepare(void);     // in the menus: the people begun in the background, if they haven't been made yet (once: kept in a file after)
bool crowd3d_load(void);        // them read and sent to the graphics card; false: not here
bool crowd3d_ready(void);
unsigned crowd3d_moves(unsigned * drawn);       // how many times their poses have been made anew, and how many times any of them has been drawn (the freeze notes)
void crowd3d_free(void);
void crowd3d_surf(CrowdOne * who);      // the same for whoever goes over their heads (p: their hips, lying down)
void crowd3d_meet(CrowdOne * who);      // once, when where they stand is set: who that is
// those n, the nearest first, px how tall each is in the picture (lines of 544); mv: the stage's metres to the screen (band3d_cam_matrix); between band3d_begin and band3d_end
void crowd3d_draw(const float mv[16], const float eye[3], const CrowdOne * const * who, const float * px, int n, const CrowdLook * look);
// where the hand that one of them holds up is now (after a draw); false: they hold none up
bool crowd3d_hand(const CrowdOne * who, float p[3]);
