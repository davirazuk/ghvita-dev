// The band as World Tour's own 3D models (tools/band.py --3d): each member's mesh, skinned on the CPU by the same posed
// frames the picture sheets have, so game.c's band logic picks frames the same way for either.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lightshow.h"
#include "gfx.h"

typedef struct Band3D Band3D;
// the fret hand, from the chart: the frame's two groove steps (ga < 0: as the frames have it), where along the neck
// (0 by the nut .. the last place, by the body; between two: blended), and two chord shapes, cb by wc
typedef struct Band3DHands {
    int ga, gb;
    float fret;
    int ca, cb;
    float wc;
    bool fingers;               // ga < 0 (the arm the pose's own: a World Tour moment), the fingers still the chart's
    bool own_w;                 // gb's share is wg, not the frame's wb (a moment: the frames aren't the groove's)
    float wg;
    bool strings;               // sa and sb are said (else each finger's wherever it falls)
    float sa[4], sb[4];         // which string each finger's for in the one shape and in the other: -1 the neck's low edge .. 1 its high one
    float vib;                  // a held note shaken: how far, 0..1
} Band3DHands;

Band3D * band3d_load(const char * name, int hue);
void band3d_song(Band3D * m, const char * rocker, const char * song);     // that song's own loop (World Tour's), "" the model's      // assets/band3d/<name>.b3d (+ far/, alt/); hue: their clothes' colour turned (degrees); NULL: none
void band3d_free(Band3D * m);
void band3d_release(Band3D * m);        // the posing thread done with it
void band3d_fresh(Band3D * m);          // begun again somewhere else: nothing carried over from its last pose
void band3d_anew(Band3D * m);           // they've changed what they do all at once and aren't being drawn: their next pose, whenever it's wanted, owes nothing to the last
void band3d_quality(int stride, bool far_body);  // posed every stride frames, every member's far body (frames running long)
bool band3d_eases(void);            // a change of what they're playing is eased by the model itself: just change it
void band3d_soft(bool on);          // the band's hair edges blended (off: a device behind its frame rate)
int band3d_frames(const Band3D * m, bool alt);  // 0: no such frames
int band3d_sing_bars(const Band3D * m);         // a singer's bars of singing (1; a song's own: 4): frames 0..31, then 64 + 32 each
int band3d_steps(const Band3D * m);             // a guitar loop's groove steps a bar (16; a song's own: 48)
bool band3d_has_hands(const Band3D * m);        // the fret hand can be driven (a guitar, a bass)
// Create-a-Rocker: a rocker of parts. moves: the model whose body, loops and hands they have; part: each kind's model
// ("" the moves' own); col: each kind's colour (head: skin tone 0..5, for all their skin; hair: a dye 0..9; the rest
// clothes, 0 own, 1..8 turned round the wheel, 9 black, 10 white). Parts come from any model of either body: a part
// from the other is fitted to this one's bones
enum { ROCK_HEAD, ROCK_HAIR, ROCK_TOP, ROCK_HANDS, ROCK_LEGS, ROCK_FEET, ROCK_INST, ROCK_KINDS };
Band3D * band3d_load_look(const char * moves, const char part[ROCK_KINDS][16], const int col[ROCK_KINDS]);
bool band3d_has_kinds(const char * name);       // the bake knows its parts (assets/band3d/<name>.b3k)

// the strum arm in a moment: the groove's frames as the chart drives them (fa/fb by wb, each strummed fa2/fb2 by w2),
// carried with the moment's guitar onto its shoulder, this much (0: the moment's own arm)
typedef struct Band3DStrum {
    int fa, fb, fa2, fb2;
    float wb, w2, w;
    bool alt_a, alt_b;
    bool spline;                // on the groove's curve: fp, fn (fp2, fn2) the frames either side
    int fp, fn, fp2, fn2;
} Band3DStrum;

// The drummer's sticks, a stroke for every note of his part (band3d.c's kit_piece: where each piece is): the captured
// loops play a bar of their own, whatever the song's, and their sticks never came nearer to the hi-hat than 16 cm
enum { KIT_SNARE, KIT_HAT, KIT_TOM1, KIT_TOM2, KIT_FLOOR, KIT_RIDE, KIT_CRASH_R, KIT_CRASH_L, KIT_READY, KIT_PIECES };
typedef struct Band3DStick {
    int from, to;               // the piece it left, the one it's on its way to
    float go;                   // how far along (0..1)
    float lift;                 // off the head: 0 on it, 1 a whole wind-up
    float spin, high;           // twirled in the hand this far round (radians), the hand up for it this much (0..1)
    int ahead;                  // the next piece it's to go to, and how soon that is (soon: 0 half a second off and more, 1 now): the body leans before the stick's there
    float soon;
} Band3DStick;

typedef struct {
    bool alt_a, alt_b;          // which frames: the main loop's or the wilder one's
    int fa, fb;                 // two frames, blended: fb by wb
    float wb;
    int fa2, fb2;               // and the same pair in another state (a guitar's strum further through), by w2 (0: none)
    float w2;
    bool spline;                // fa and fb on a curve through fp (before fa) and fn (after fb), and fp2/fn2 for fa2/fb2:
    int fp, fn, fp2, fn2;       // a loop sampled sparsely moves in arcs, not straight from pose to pose
    // where they stand: metres from what the camera looks at (x to the right of the stage as the audience sees it, y up,
    // z toward the audience), turned about their own up (0 facing the audience)
    float pos[3], yaw;
    // the camera: round the target by cam_yaw (to the audience's right), above it by cam_pitch (radians), cam_dist
    // metres away; the target lands on the screen at (cx, cy), a metre there ppm pixels
    float cam_yaw, cam_pitch, cam_dist, cx, cy, ppm;
    float cam_roll;             // the picture turned about the line of sight (radians: World Tour's tilted shots)
    float top[3], bot[3];       // the light from head to toe, per channel
    float key[3];               // where the key light comes from, as the camera sees it (x right, y up, z to the camera)
    float side[3], behind[3];   // and the second light's, and the backlight's that rims their edges (as the camera sees them; all 0: opposite the key, and
                                // from straight behind)
    float fill;                 // how much of the light reaches the unlit side (0 hard .. 1 flat)
    float fillc[3];             // the unlit side's colour, per channel over or under the key's (0 the same)
    float spec;                 // the key light's shine on them, in its own colour (0 none): World Tour's sheen on skin
                                // and leather, without which they read as flat paint ("edited in")
    uint32_t tint;
    float rim[3], rim_k;        // the backlight's colour and how strong
    float lamp[2][3], across[3];    // and each side's own, for the edges there and what mirrors: the lamps behind them at the crowd's left and at its right, and the way from the first to the
                                    // second as the camera sees it (all 0: none, the one colour all round)
    float zap[3], zapc[3];      // a flash close by them, lightning: where it comes from as the camera sees it, and its colour times how strong it is (0: none)
    bool far;                   // small on the screen: the far body will do
    float mouth;                // the mouth this open, 0..1 (the singer singing)
    bool cut;                   // the picture's just cut, whether or not they do anything else for it: what stands about may be elsewhere (a mic stand)
    uint8_t fresh;              // the picture has just cut, and they're doing something else: posed at once, nothing of it eased out of what they did before (2: they're not in
                                // the picture, so it needn't be this very frame)
    bool mic_own;               // the singer's whole performance: the hands, the mic and its stand as the capture has them, none of it moved
    float mic_up;               // the singer's mic brought to the mouth this much, 0..1 (singing)
    float nod;                  // the head nodded this far down (radians: the music's beat)
    float headyaw;              // and turned this far about the world's up (radians: looking about, alive)
    float headroll;             // and tilted this far (radians: a player's head cocked to the music)
    // the body's own life, on top of the loop: a weight shift and a lean that don't repeat with any bar (radians,
    // about the world's up and their own forward, pivoted on the pelvis). The loops are 4-bar cycles; without this the
    // same four bars played for three minutes read as a dead loop (the user: "i just hate the loop, its so lifeless")
    float body_yaw, body_roll;
    float body_bob;             // and lifted this far on the beat (metres: the knees give, the feet stay down)
    float blink;                // the eyes this far shut, 0..1
    float look[3], look_k;      // what they look at (in their own axes, as band3d_anchor has them), and how much of the way the head goes to it (0: where the clip has it)
    float smile, strain, brow;  // and what their face does about it, 0..1 each: a smile; gritted teeth, the brows down over it; the brows up (surprise)
    Band3DHands hands;          // the guitar's fret hand, driven by the chart (ga < 0: as the frames have it)
    float stroke;               // where the pick is in its stroke: -1 above the strings .. 1 under them
    float swing;                // and how far that is from their middle (metres): a chord's strummed from the elbow, a note's picked
    float lift;                 // and how far off the strings the hand is: 0 at them, 1 going back over them for the next
    float ring;                 // the strings just struck, still ringing (0..1), and the frets it was for (bits 0-4): which strings those are
    uint8_t ring_frets;
    Band3DStrum strum;          // a moment's strum arm, driven by the chart (w 0: the moment's own)
    Band3DStick stick[2];       // the drummer's: his left, his right
    float sticks;               // how much of his arms is those (0: the pose's own)
    float cymbal[4];            // his cymbals still swinging from a stroke, their edge on his side down this far (radians): the hi-hat, the ride, the right crash, the left
    float kick;                 // his foot over the bass drum's pedal: 0 down on it, 0.35 at rest, 1 drawn up for the next
    float thump;                // and his bass drum's front skin, just struck (0..1)
    double stamp;               // band3d_draw's own: when this was asked for (seconds)
    const float * live;         // a pose made this frame (band3d_live): the frame BAND3D_LIVE
    bool footlock;              // a planted foot held where it stands (the loops' pull back to the mark slid them)
    bool ease;                  // a change of what they're playing (a loop, a bar, a moment): crossfade into it. Never
                                // set for a strike within one (those land on the note, not eased late)
    float ease_keep;            // with ease: how much of the last pose each 60th of a second keeps (0: 0.55, a tenth of a
                                // second; the singer's loop wrapping round to its first bar: slower)
} Band3DDraw;

#define BAND3D_LIVE 0x40000000
// a frame's room for a pose the game makes itself (a drummer's own performance, from World Tour's capture): filled with
// the model's first frame (what the game doesn't pose, the kit, stays as it stands), never the one the worker's posing
// from. The game poses the bones it has, band3d_live_done puts it on the model's mark, d.live = it, fa = fb = BAND3D_LIVE
int band3d_bones(const Band3D * m);
float * band3d_live(Band3D * m);
void band3d_live_done(Band3D * m, float * mats, int posed_bones);

// their guitar or bass as last posed, in the anchors' axes: a point on it by the pickups, another at the nut, and which way its strings face (a unit). False: none
bool band3d_guitar(const Band3D * m, const Band3DDraw * d, float body[3], float nut[3], float front[3]);
void band3d_anchor(const Band3D * m, const Band3DDraw * d, int which, float out[3]);    // 0 head, 1 chest, 2 pelvis
bool band3d_placed(const Band3D * m, const Band3DDraw * d, int which, float out[3]);   // last pose's anchor, stage axes from the target
// which way they face on the stage, by the hips as last posed (radians, 0 the audience, + to the stage's x): the clip's
// own turns with the drawing's. False: not posed yet
bool band3d_facing(const Band3D * m, const Band3DDraw * d, float * yaw);
bool band3d_looking(const Band3D * m, const Band3DDraw * d, float way[3]);      // which way their head looks
void band3d_take(Band3D * m);      // the pose they'll be shown in next, before the lens is aimed by it
float band3d_lens_gap(const Band3D * m, const Band3DDraw * d);   // metres from the lens to the body as last posed (<0 inside)
bool band3d_extent(const Band3D * m, const Band3DDraw * d, float out[4]);       // where they are in the picture as last drawn (x and y, the least and the most of each), a little over
void band3d_between(void);              // before a frame's begun, every frame (the Vita: whether its GPU poses a figure as the processor does is looked at there, once)
void band3d_begin(bool clear);
// a flat thing on the stage through a camera (the stage's axes, metres from the camera's target): the floor, a shadow
void band3d_quad(const Band3DDraw * cam, const float p[4][3], Tex * tex, const float uv[4][2], const uint32_t col[4]);
void band3d_quads(const Band3DDraw * cam, Tex * tex, const float (*p)[3], const float (*uv)[2], const uint32_t * col, int n);
#define BAND3D_CROWD 1400
void band3d_crowd(const Band3DDraw * cam, Tex * tex, const float (*p)[3], const float (*uv)[2], const uint32_t * col, int n, bool small);    // the same for a floor of people (that many)
void band3d_quads_glow(bool on);  // the quads drawn next are light added on: soft edges kept, no depth written
void band3d_cam_matrix(const Band3DDraw * cam, float mv[16]);
int band3d_part_paint(const char * name, int part, float f[3]);
void band3d_cam_axes(const Band3DDraw * cam, float right[3], float up[3], float back[3]);  // before a member (clear: the depth buffer cleared)
extern bool band3d_cull;        // set round a song's band3d_draw: a member out of the picture is skipped
void band3d_draw(Band3D * m, const Band3DDraw * d);
// The band's own shadows. A picture of a piece of the stage's floor as the lamp behind them sees it: from (x0, z0), w x d metres of it at height y; way:
// how far aside of itself (x, z) the lamp has whatever's a metre up
typedef struct {
    float x0, z0, w, d, y, way[2];
} ShadeBox;
// a member's shape as last posed drawn into it (between gfx_target_begin, gfx_2d, band3d_begin and their ends): at, yaw: where they stand on the stage
void band3d_shade(Band3D * m, const float at[3], float yaw, const ShadeBox * b);
// The same without a picture, for who can't draw the band twice: their legs, trunk, arms and guitar laid on the floor as soft strips, in one draw (after
// band3d_draw, through the same d). floor: its height, from the camera's target as d->pos; edge: how far off their mark the way it falls it ends. false: a
// model with no such bones
bool band3d_shade_limbs(const Band3D * m, const Band3DDraw * d, const float way[2], float floor, float edge, float deep);
// their shadow on the floor under their feet as last posed (after band3d_draw; rad x deep metres)
void band3d_shadow(const Band3D * m, const Band3DDraw * d, uint32_t col, float rad, float deep);
// a second look at the band in the same frame (the jumbotron's): the pose and its light as the main view asked for them,
// no new one asked (one asked for the screen's camera lit the stage's view from the wrong side)
double band3d_clock(const Band3D * m);
uint32_t band3d_song_hash(const char * song);          // a song's loop's name as its posed copy on the card has it
void band3d_restart(Band3D * m);        // tests: their own clock from nothing (a song's start)  // the time as a member's poses have it (Band3DDraw's stamp, for what's asked of them before they're drawn)
void band3d_dry(bool on);               // on: band3d_draw poses whoever's to start over (fresh) and draws nothing
void band3d_reuse(bool on);
// how many poses of theirs have been drawn, and where the next one is: 0 not asked for, 1 asked, 2 made, 3 being made (-1: no worker's)
int band3d_pose_state(const Band3D * m, unsigned * poses);
void band3d_end(void);
void band3d_quit(void);             // stops the posing workers (before the platform shuts down)

// World Tour's venue as a model (assets/venue3d/<zone>.v3d), in the stage's axes: drawn through the band's camera
typedef struct Venue3D Venue3D;
Venue3D * venue3d_load(const char * zone);      // NULL: none
void venue3d_free(Venue3D * v);
void venue_shade_check(void);                   // tests: whether every venue's shading still fits it
const char * venue3d_lends(const char * zone, float off[3]);     // whose cameras and lights it has: its own, or another's moved so far
bool band3d_screen(const Band3DDraw * cam, const float p[3], float * x, float * y, float * ppm);   // a stage point on screen
// whoever stands on something of the venue's that's afloat: which of them (from 1; 0 dry land), and where that has the place now (after venue3d_time)
int venue3d_afloat(const Venue3D * v, const float p[3]);
void venue3d_aboard(const Venue3D * v, int which, const float p[3], float out[3]);
const float * venue3d_mark(const Venue3D * v, int role);        // where a member stands: 0 drummer, 1 singer, 2 guitarist, 3 bassist
void venue3d_draw(Venue3D * v, const Band3DDraw * cam, const float tint[3]);    // cam->pos: the stage's origin from the camera's target
// Its fires after everybody: they leave the depth alone, so whoever's behind one and drawn later stood in front of it. venue3d_draw leaves them out while they're held; venue3d_fires draws those it left, the
// same lens and light as it had, this much of their brightness (the room's own, in a close shot)
void venue3d_hold_fires(bool on);
void venue3d_fires(Venue3D * v, const Band3DDraw * cam, const float tint[3], float k);
// the place's bonfire, if it has one: the middle of it, a man's height over its foot, and how wide it is. False: none
bool venue3d_bonfire(const Venue3D * v, float at[3], float * wide);
bool venue3d_disc(const Venue3D * v);           // from the player's own World Tour disc (graded as World Tour's night)
bool venue3d_shade_make(Venue3D * v, const ShadeBox * b);        // its floors and steps there, to lay that picture on (once a venue; false: none)
void venue3d_shade(Venue3D * v, Tex * t, const float k[3]);      // the next venue3d_draw lays t on them, taking this much of the light (NULL: nothing laid)
// What the stage's floor mirrors. Where the lens is over this venue (false: nowhere); one of the band seen in a floor at b's height from there, drawn into that same picture of it; and the picture added to
// the floors that are at that height, this much of it, by the next venue3d_draw (NULL: nothing)
bool venue3d_eye(const Band3DDraw * cam, float eye[3]);
void venue3d_aside(Venue3D * v, const float eye[3], bool cut);      // the small things right by the lens sit this shot out
void band3d_mirror(Band3D * m, const float at[3], float yaw, const ShadeBox * b, const float eye[3]);
void venue3d_mirror(Venue3D * v, Tex * t, const float k[3]);
bool venue3d_seen(const Band3DDraw * cam, const float p[3], float by);          // whether a place in the venue's in the picture, or no more than this far outside it
bool venue3d_around(const Venue3D * v, int role, float light[3], float back[3]);     // the light on what's round a member's mark, and off it
bool venue3d_blocked(const Venue3D * v, const float from[3], const float to[3]);   // the venue's in the way between two places
// the show's lamps on the venue's own walls and floor: where they hang, once it's loaded (n 0: none, its own light as it is); then each frame their
// colours (x intensity) and the show's light on everything (every: 1 the venue's own light whole)
void venue3d_lamps(Venue3D * v, const LsLamp * lamps, int n, float deep);       // deep: how much deeper the painted light's darks are under them, 1 as they are
bool venue3d_lamps_on(const Venue3D * v);
float venue3d_lamp_mean(const Venue3D * v, const float (*col)[3], const float every[3]);   // how light what's round the band would look, 1 a white wall in full light
void venue3d_lamp_light(Venue3D * v, const float (*col)[3], const float every[3]);
float venue3d_floor(const Venue3D * v, float x, float z, float top, float bottom);   // the first thing under a place, -1e9 none
float venue3d_ground(const Venue3D * v, float x, float z, float top, float bottom);  // the same to the millimetre (that one's a little low, and what uses it was set up on that)
void venue3d_draw_beams(const Band3DDraw * cam, const float (*pos)[3], const float (*dir)[3], const float (*rad)[3],
                        const float (*col)[3], int n);
void venue3d_ambient(const float amb[3]);     // an ambient light added to the venue's own (0: none)
// World Tour's bloom (Default_tod_manager's bloom2, materialfilter 1: only what lights itself spreads its light):
// on, venue3d_draw draws the solid venue as depth alone and only its lights (beams, fires, flipbook signs, screens)
void venue3d_bloom(bool on);
void venue3d_time(double t);                 // the song's time (the venue's flipbooks and fires)
void venue3d_kick(float k);                  // the bass drum: 1 as it's struck, and dying away (the loudspeakers' cones)
void band3d_near(float metres);                // the lens' near clip (0.6 m)
void venue3d_feed(Tex * t);                     // the jumbotron's live picture (NULL: the screen's own)
bool venue3d_has_feed(const Venue3D * v);       // a World Tour jumbotron in it
bool venue3d_feed_seen(const Venue3D * v, const Band3DDraw * cam);      // and it's in this picture (its box is: a wall before it doesn't count)
