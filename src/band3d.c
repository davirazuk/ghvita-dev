// The band as World Tour's models: see band3d.h. The files are tools/band.py --3d's:
//   <name>.b3d  "B3D2", parts, bones, frames, layer bones, layer grooves, frets, chords; then each part: texture
//               name[32], vertex and triangle counts, wraps; vertices (B3Vert), u16 indices; then frames x bones skin
//               matrices (3 x 4 floats, rows); the layer's bone numbers; grooves x frets x chords x layer bones
//               matrices; the camera's anchors
//   far/<name>.b3d  "B3F1", parts, then the parts: the same body in a quarter of the triangles with a small texture,
//               for when they're small on the screen (the whole stage, the band in a line)
//   alt/<name>.b3a  "B3A2", bones, frames, the four layer counts, the matrices, the layer's bones and matrices
// Model space: metres, y up from the feet, the loop's centre at x = z = 0, facing -z (the audience).
// The layers are the fret hand apart from the body (the arm, the hand, the fingers): at each step of the groove, the
// hand at each of a few places along the neck in each of a few chord shapes. pose_model blends the ones the chart asks
// for over the frame's own arm.
// The CPU skins in the model's own space (a worker thread, a frame or so behind: only the animation is late); the
// camera is all in the matrix the GPU is given at the draw, so a cut or a camera move is never a frame behind the
// picture it's drawn over.
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "band3d.h"
#include "bakefs.h"
#include "made.h"
#include "disc.h"
#include "gfx.h"
#include "plat.h"
#include "dl.h"
#include <dirent.h>
#include <sys/stat.h>
#include <zlib.h>
#undef FAR                      // (zlib's, for the 16-bit compilers)

#define CELL_H 2.13f            // the light's fall from head to toe is over this many metres
#ifdef __vita__
#define GPU_SKIN 1              // (posed and lit by the GPU where it can be: gfx_skin_on)
#include <arm_neon.h>
#endif

typedef struct {
    float p[3], n[3], uv[2];
    uint8_t j[4], w[4];         // two bones and their weights; w[3] the vertex's own alpha
} B3Vert;

// World Tour's own material for a part (tools/wt_mats.py): its pictures are half of what it's painted with - a white
// blouse is purple by its material's colour, skin goes warm in the shade by its material's ramp. As the disc's
// SkinShader has it: the picture times f, the light times a ramp (white on the lit side, tr where it turns, dk past
// it), and towards the outline the picture times eg instead
#include "band_mats.inc"
typedef struct {
    float f[3], tr[3], dk[3], eg[3];
    float pos, iw;              // where the light turns (N.L) and one over how softly
    float n1, ea, eb;           // the outline: how square on it's still the picture's own colour, and the curve to it
    float sp;                   // its shine
    bool face;                  // teeth and eyes: lit as the skin round them is, not as clothes
    float wet;                  // and how much of a mirror it is (0..1): patent leather, vinyl, polished boots (cloth_gloss)
    uint8_t kind;               // 0 none (as its picture is), 1 cloth, 2 skin, 3 hair, 4 an instrument
} PartMat;

typedef struct {
    Tex * tex;
    int vc, tc;
    int added;                  // of those corners, the last ones ours (strings_join): not the guitar's own shape
    int round;                  // and the last of a body's, put in to round it off (round_parts): what's measured of it - where a bone is, a joint, a grip - goes by its own alone, or the hands come down elsewhere
    B3Vert * v;
    float * uv;                 // the texture places packed tight (vitaGL copies what it's given every draw)
    uint16_t * idx;
    unsigned vb_uv, vb_idx;     // the two in buffers the GPU keeps (0: not yet, or none to be had)
    bool vb_tried;
    uint16_t * sidx;            // the triangles the soft second pass needs (hair, lashes: not opaque everywhere)
    int stc;
    uint8_t soft;               // SOFT_ALL (as before, and parts made elsewhere), SOFT_SOME (sidx), SOFT_NONE
    bool svb_tried;
    unsigned vb_sidx;
    bool plain_pic;             // (its picture's opaque from edge to edge)
    bool skin_edge;             // (its triangles go only where covered to their corners)
    bool skin;                  // a World Tour body's bare skin (its picture "wt_?<rocker>_00"), under the clothes
    PartMat mat;                // what World Tour paints it with, put on as it's lit
    signed char own_a;          // 1: some corner has an alpha of its own, -1 none; 0 not looked yet
#ifndef __vita__
    uint8_t * metal;            // an instrument's hardware: each corner's metal, its colour and how much of the paint under it that hides (0: none there; NULL: none of it is. metal_find)
#endif
} B3Part;
#define OWN_VC(P) ((P)->vc - (P)->added - (P)->round)
#define ROUND_IN(P, I) ((I) >= (P)->vc - (P)->round)             // (one of those: the very last)
#define ADDED_IN(P, I) ((I) >= OWN_VC(P) && !ROUND_IN(P, I))     // (one of ours)


// a model's parts that share a picture, drawn as one (their triangles' corners into the whole posed mesh)
typedef struct {
    Tex * tex;
    uint16_t * idx;             // the solid ones, and those cut or let through by their picture (hair, lashes, a torn edge)
    uint16_t * cut;
    int n, nc;
    unsigned vb_idx, vb_cut;
} B3Group;

typedef struct {
    B3Part * parts;
    int nparts, total_v;
    float str_nut[3], str_br[3], str_half;      // the strings' middle at the nut and at the bridge, and how far from it the outer ones are
    int pick_part, pick_v;      // the pick: its part and one (0: none), its first corner (strings_join)
#ifndef __vita__
    struct { int part, v0, n; float * y; bool moved; } str;      // the strings over the board: whose part, their first corner, how many; each corner's place across, at rest (strings_ring)
#endif
    // the parts drawn a picture at a time (band_groups): every part's texture places in one array, a group a picture
    float * uv_all;
    unsigned vb_uv_all;
    B3Group * grp;
    int ngrp;
    uint8_t * pgrp;
    bool grp_tried;
    uint8_t big[5];             // the largest of them (by how much of the body each is), for what's seen soft and small: band3d_mirror. 0xff: no more
    bool big_ok;
#ifdef GHV_CORE
    // the same groups up to gfx_many() at a time: which one each corner's of, their lists end to end, and the stretches of it to be drawn (0 what's solid, 1 what's cut out, 2 the soft edges)
    struct { unsigned vb_which, vb_idx; int n; struct { uint8_t pass, from, ntex; int at, n; } run[24]; } many;
#endif
#ifndef __vita__
    // the guitar by itself (a drummer's kit, a singer's mic), for what it mirrors (band_gloss): where its corners are in the whole mesh, which way each faces, its triangles
    struct {
        bool tried;
        int nv, nt, nb, chrome;                 // (chrome: the last so many of its triangles are the kit's hardware)
        int bronze, ncy;                        // (and after those, its cymbals: bronze triangles, ncy corners. cy of each: where on the disc, across and along it, and which way each of those two goes in the model)
        uint16_t * cy_at;
        float (* cy)[9];                        // (and the last: which cymbal)
        uint16_t * at, * idx;
        float * nor, * xyz, * uv, * k;          // (k: how much of it mirrors)
        uint8_t * ink;                          // (and in what colour; the fourth: how much of what's under it that hides, where it's metal)
        uint32_t * col;
        uint8_t * of;                           // whose each corner is of these: a bone, three of its corners (in the whole mesh), and what turns their way in the model into axes
        struct { uint8_t bone; uint16_t v[3]; float inv[9]; } b[8];
    } gloss;
    // and what of their clothes does: its corners in the whole mesh, which of them are one point (split where a picture's seam runs), its triangles and which way each is wound
    struct { bool tried; int nv, nt, np; uint16_t * at, * idx, * pt; int8_t * way; float * k, * n, * nor, * xyz, * uv; uint32_t * col; } wet;
#endif
    unsigned vb_all;            // every triangle of theirs in one list (band3d_shade), all of them
    uint16_t * all;
    int nall;
#ifdef GPU_SKIN
    unsigned sk_vb, sk_paint;   // its corners as bound and what its parts are painted with, in the GPU's memory
    int sk_stale;               // (one of its corners moved since: the pick, put between the fingers it's found in) __atomic
    B3Vert * few;               // the corners that stand out the furthest on each bone, and how many each stands for: enough to know how big a pose is and where its feet are
    float * few_n;
    int nfew;
#endif
} B3Mesh;

#ifdef GPU_SKIN
// a pose as the GPU is told it
typedef struct {
    float bone[SKIN_BONES][12];
    float light[SKIN_LIGHT * 4];
    int nbones;
} GpuPose;
#endif

// how much of an arm's correction is on (a share of the whole way) and when it was last worked out: what a pose asks of
// an arm changes from one frame to the next (the mic just near enough to a hand, an elbow just past its bend), the arm
// never does
typedef struct {
    float s;
    double t;
} ArmEase;

// which way an elbow bends, in the chest's own axes, and when that was
typedef struct {
    float v[3];
    double t;
} ArmPole;

// an arm as it was drawn last: how far round from its natural way its elbow was, and past that to be clear of the body, and how fast each was
// changing; the upper arm's roll (radians); when
typedef struct {
    float own, own_v, clear, clear_v, roll;
    float push[3], way[3];      // the hand's push out of the body, and the elbow's way off the line from the shoulder to the hand (the chest's axes)
    double t;
    bool set;
    float at[2][3];             // which way the upper arm and the forearm went (the chest's axes)
} ElbowWas;
#define TRUNK_N 18
#define TRUNK_Y 0.96f

// a foot on the floor (feet_plant): held where it came down while the body goes on above it
typedef struct {
    bool on;
    int by;                     // the point of its sole it stands on
    float at[3];                // where that is held (the member's own place, the body's shift counted in)
    float off[3], vel[3];       // how far the foot is from where the pose has it, and how that's changing
    float was[3];               // where the pose had the point last
    float air;                  // how long it's been let go (60ths of a second)
} FootHold;

struct Band3D {
    char name[24];              // (tests' logs)
    int nbones, nframes, alt_frames;
    B3Mesh lod[2];              // the whole body, and the far one (none: the whole one always)
    // two posings (pose_model): positions (3 floats a vertex) and colours, of the mesh in posed_lod. The worker
    // thread fills the back one while the front one's drawn
    float * pose[2];
    uint32_t * col[2];
    int posed_lod[2];
    double pose_t, fl_t, pick_t;    // the time of this pose; when the foot lock and the pick hand last eased (pose_step)
    bool outside;               // wholly out of the picture as last drawn (posed half as often)
    // the pose shown, in buffers the GPU reads: written once a posing, whatever number of draws use it (vitaGL copied
    // the whole body again for every picture on it, 9 MB a frame for the four and past its pool). Five by turns:
    // vitaGL makes a new one if the one written was drawn from within four frames
    unsigned st_xyz[5], st_col[5];
    int st_cap, st_at;          // vertices each holds (-1: none to be had); the one shown
    bool st_dirty;
    float * st_px[5];           // the same buffers' own memory, where the worker poses straight into it (gfx_vbo_at: the Vita)
    uint32_t * st_pc[5];
#ifdef GPU_SKIN
    int sk_at;                  // the one of sk_ub shown
    int gs;                     // posed by the GPU: 1, -1 not (too many bones, no memory, no programs), 0 not looked yet
    GpuPose * pal[2];           // its two posings then (as pose and col are)
    unsigned sk_ub[5];          // and the bones where the GPU reads them, five by turns
    void * sk_px[5];
#endif
    // foot lock: each foot's place last pose (planted or not), and the whole body's shift that keeps a planted one still
    float lean_was[3];          // how far a drummer was leaning to what he was hitting, and when (drum_sticks)
    double lean_t;
    float fl_prev[2][3], fl_off[3], fl_lo;     // (fl_lo: the last pose's lowest point, 1e9 none yet)
    float fl_dy;                // down onto the floor: a capture standing up on something (fl_up: since when, 0 down)
    double fl_up;
    bool fl_have[2];
    float box[2][6];            // each posing's bounds (lowest and highest x y z, a hand's width over)
    float joint[2][20][3];      // and its joints (pose_joints: J_*), those of them it has
    uint8_t joint_ok[2];
    // what a lens is aimed by, as each of the two poses has it: the bones of KEPT, how far the feet had them moved, and when it was of. (Read from where the poser had last got to, a
    // close-up was aimed by one pose and showed another, now one behind and now two: at 240 pictures a second the instrument trembled in it)
    float kept[2][7][12], kept_ls[2][3];
    double kept_t[2];
    bool kept_ok[2];
    unsigned taken;             // (the picture whose pose of theirs band3d_take has seen to: `picture`)
    float foot[2][3];           // each posing's feet: the middle of its lowest vertices, and how low (the shadow's place)
    float shadow[3];            // smoothed shadow centre (the raw foot point can pop between buffers/frames)
    double shadow_t;
    bool shadow_have;
    int front;
    bool posed;                 // the front one has something in it
    int job;                    // the worker's slot posing it, -1 none
    float * mats, * alt;        // frames x bones x 12
    float * mats_own, * layer_own;  // the model's own loop while a song's own plays (band3d_song), else NULL
    float * live_buf[2];        // band3d_live's two frames (one the worker may be posing from)
    int live_i;
    int nframes_own;            // its frame count (a song's own guitar loop has more: 48 steps a bar)
    int lg_own;                 // the fret-hand layers' steps of its own loop (a song's own has as many as its steps)
    char song[48];              // the song whose loop is in (empty: the model's own)
    bool female;                // a woman's (her songs' loops are World Tour's female ones)
    // the fret hand's layers: [0] the main loop's, [1] the wilder one's
    int lbones, lg, lp, lc;
    int gtr_ok;                 // the guitar's neck found (gtr_geom): 1, -1 none
    float gtr_c[3], gtr_n[3], gtr_w[3], board_n, board_wlo, board_whi;
    // the neck itself (neck_measure), straight lines along it: its middle across, half its width, its face, its back, each a + b * x
    float neck[4][2];
    int neck_ok;                // 1 found, -1 not, 0 not looked yet
    // the fret hand's fingers as bound (fret_joints): each one's root, its two joints and the middle of its tip's pad, and how thick it is there
    float dig_j[5][4][3], dig_r[5];
    int dig_ok;                 // 1 found, -1 not, 0 not looked yet
    float gtr_u[3], gtr_t0, gtr_t1;     // the long axis (to the headstock) and the mesh's ends along it
    float gtr_nut, pick_sh;     // where the headstock starts along it (0: not found); the pick hand's shift up toward the neck, eased  // bound axes: the fretboard's face and width
    float fret_at[2][16][3];    // where the fret hand's wrist sits on the guitar for each place along the neck (guitar's
    int fret_at_lg[2], fret_at_lp[2];   //  bound axes; the mean over the layers' steps), for the alt loop's too
    // the fret hand put on the neck (fret_palm): where the chart has its wrist in this pose, along the neck, and how much that counts (0: a hand of the captures' own); how far up the
    // neck their arm goes, eased; how much it's held to the neck; when
    float fret_want, fret_keep, palm_lim, palm_on;
    double palm_t;
    int32_t * lbone;
    float * layer[2];
    float turn_was[2];          // the last way round between two poses being mixed (facing_turn): a moment's, the ease's
    int settle;                 // frames left easing out of a teleport (pose_model_inner)
    float last_jump;            // the last frame's biggest bone move, squared (a teleport is many times it)
    float last_core;            // the same of the hips and the head
    // which of the fret arm's three (bicep, forearm, palm) each layered bone hangs from, worked out from the layers
    // (lgrp_of: the layers it was worked out for)
    int8_t lgrp[64];
    const float * lgrp_of;
    // the fret arm's joints in the bind's space (shoulder, elbow, wrist), found from the frames: where the bicep meets
    // its parent, the forearm the bicep, the palm the forearm (arm_ok: 1 found, -1 not, 0 not looked yet)
    float arm_j[3][3];
    int arm_ok;
    // the strum arm's the same (bicep_r 12, forearm_r 13, palm_r 14: rarm_ok as arm_ok) and the right hand's fingers
    float rarm_j[3][3];
    int rarm_ok;
    // the drummer's hands (kit_hands): each hand's own axes as bound - the way its knuckles are from the wrist, the thumb's side, the back of it -
    // and the tip of the stick in it from the wrist, along those (kit_ok: 1 found, -1 not, 0 not looked yet)
    float kit_ax[2][3][3], kit_tip[2][3];
    int kit_ok;
    bool cymbals;               // his cymbals are bones of their own, 129 to 132, the bass drum's front skin 133, its pedal's plate 134 and beater 135 (kit_cymbals)
    int kick_ok;                // his right leg's joints found (kick_foot): 1, -1 none
    float kick_j[3][3], kick_ball[3], kick_ref[12];     // hip, knee, ankle; the ball of the foot; the foot as it rests on the pedal
    // the spine's joints, each bone's on the one below (2-4), the neck's (5) and the head's (6), the same way (unsquash)
    float head_j[5][3];
    int head_ok;
    uint8_t rfing[32];
    int nrfing;
    bool rfing_done;
    int grip_ok, grip_pose;     // the pick hand's grip in a moment: 1 found, -1 none (grip_init)
    uint8_t grip_bone[32];      // the pick hand's bone mirroring each fret-hand finger
    int grip_thumb;             // the thumb's chain (of the fingers' threes): not gripped
    unsigned turn;              // how many times it's been drawn (band3d_draw: whose turn it is to be posed)
    unsigned fz_front, fz_n;    // tests: GHV_FREEZELOG (how many poses of them have come to the front, and that at the last look)
    double fz_t, fz_said;
    int hold_ok;                // the pick held (pick_hold): 1 worked out, -1 can't be
    struct Hug * hug;           // the instrument against them (hold_close)
    struct Strap * strap;       // and what it hangs by (strap.inc)
    float hold_n[3], hold_e[3];
    float hold_j[5][4][3], hold_to[5][4][3], hold_tip[3];       // the pick hand's joints as bound, and holding it; the pick's point
    float pick_on;              // how much it's on the strings (eased), and when that was worked out
    double pick_on_t;
    struct { int8_t ok; float top[3], tip[3]; float x[3], v[3], was[3]; double t; bool on; } hang[8];      // 104-111, what hangs off them (cloth_swing): where from and its far end, as bound
    struct { float x[3], v[3], was[3]; double t; bool on; } hair;       // their hair's weight: where it is, how fast, where it was wanted (hair_swing)
    float grip[32][12];         // its pose on the palm (the fret hand's, mirrored)
    int anchor_bone[3];         // the head, the chest, the pelvis: the bone and its joint's place in the mesh
    float anchor_at[3][3];
    // the fret hand's fingers: the palm's bone, the fingers' bones, and 16 poses of them (a bit a finger: index, middle,
    // ring, little) as matrices that follow the palm's
    // the pose as it last was, for the next to ease from: frames only come eight or sixteen a beat and a change of loop
    // is a jump, which showed as snapping arms and a singer skipping across the stage
    float prev[256][12], root_s[3];
    bool have_prev, walking;
    // a change of what they're playing, eased by its inertia (inertia()): the pose before the last, what the frames
    // themselves were last, and what each bone still has of the pose left behind - how far off, and how fast it was going
    struct Inertia {
        float prev2[256][12], raw[2][256][3], src[256][12], off[256][12], vel[256][12];
        float steps, w, turn, turn_v;   // the last pose's length (60ths of a second), how quick it's let go, the turn left
        bool on, pend, have_src, have2, have_raw2, fading, was_ease;
    } * ine;
    float centre[2];            // where the loops' hips stand on average (x, z), each frame brought back over it
    float steady[3];            // the hips' stillest point in the model's space (steady_point): what's centred
    bool centred;
    float bcen[128][3];         // each bone's own vertices' middle as bound (where it is: its matrix times this)
    float mic_head[3], mic_tail[3];     // the mic's two ends as bound: its head (the grille, the fat end) and its tail
    int mic_ends;                       // 1 found
    float mic_grip[2][12];      // the mic on each hand (10, 14) as the loop holds it; mic_grip_ok bit per hand
    int mic_grip_ok, mic_grip_done;
    int bcen_ok;
    int stand_ok;               // a singer's stand (bones 122-125) found: 1, none -1, not yet looked 0
    signed char copy_of[33];    // a helper (15-32) that is a copy of another bone in all the model's own frames: that one
    int copy_ok;                // (found: 1, not yet looked 0)
    FootHold hold[2];
    signed char legs_ok;        // 1: its legs can be bent to hold its feet (feet_init), -1 no
    float leg_j[2][3][3];       // the hip, the knee and the ankle of each, in the bind
    float sole[2][5][3];        // a few points of each sole, heel to toe, and the bone each is on
    uint8_t sole_b[2][5], sole_n[2];
    float stands;               // how far under the floor its own loops stand (a heeled shoe: up to 9 cm)
    double feet_t;
    ArmPole pole_was[2];        // which way each elbow bent last (the fret arm's, the strum arm's)
    ElbowWas elbow[2];          // each arm as it was drawn last (arms_set)
    // the trunk an arm must keep out of: a stack of ellipses in the bind, one each 3 cm from TRUNK_Y up (its middle, x and z, and its half
    // widths), and the heights between which each of its bones (hips 1, belly 2 and 3, chest 4) has it (trunk_ok: 1 found, -1 not)
    float trunk[TRUNK_N][4], trunk_y[4][2];
    int trunk_ok;
    uint8_t arm_rides[8];       // the forearm each of the bones 104-111 rides on (a cuff, a band of spikes; 0: neither)
    float mic_was[3], mic_v[3], mic_off[3];     // the mic as it was last, how it moved and what it's still off by (the chest's axes: mic_pass)
    double mic_t;
    int mic_rest;               // frames till another hop can be one
    ArmEase mic_ease[2], grab_ease[2];  // the singer's arms: the mic brought to the mouth, a hand onto the stand
    float tw_prev[2];           // the forearms' last roll (radians): the next taken the same way round
    double tw_t[2];
    bool mic_in_stand;          // (this pose: the mic in its clip, staying with the stand)
    float stand_pin[3];         // where its base stands
    int stand_held;             // frames on end it's been held by the pole
    struct {                    // who has the mic (mic_hold): a hand or the stand's clip, how it lies there, and who had it just before
        int of, was;
        float rel[12], rel_was[12], ease, wait;
        bool any;
        double t;
    } mh;
    struct {                    // and where it stands by itself (stand_rest)
        bool foot_ok, any;
        float foot[3], tall;    // the middle of its foot as it's modelled, at the floor; how tall it is to its clip
        float off;              // how much of it's by itself: 0 as the move has it, 1 standing where it was left
        float at[4][12];        // so: the foot, the pole, the clip and a mic left in it
        bool with_mic;
        double t;
    } sr;
    bool still[256];            // bones that never move in the main loop's frames (the mic stand): kept out of that
    double prev_t;
    int jaw, njaw;              // the jaw (the singer's mouth): its bone, the bones it carries, its joint and axis at rest
    int32_t jaw_bones[64];
    float jaw_at[6];
    int head, nhead;            // the head, for its nod: its bone, the bones it carries (hair and hats too), joint and axis
    int32_t head_bones[160];
    float head_at[6];
    int nlid;                   // the upper eyelids, for a blink: each one's bone, how far it shuts, the eye's centre and axis
    int32_t lid_bone[2];
    float lid_shut[2], lid_at[2][6];
    bool face_ok, eyes_ok;      // World Tour's face bones, with skin on them (a robot has none)
    float (*face_own)[12];      // their own face: each of the bones 63 to 92 from the head's own place (own_face_find); none: a face as it's modelled
    float gz[2], ez[2];         // where the head and the eyes have got to on their way to what they look at (radians round, and up)
    double gz_t;
    double asked_t;             // when the stage's own view last asked for them (the big screen's goes by it)
    double skip;                // their own time's ahead of the clock by this: a second more at each cut they change what they're doing in, so everything eased since the last pose
                                // starts over by itself, as after any gap
    bool anew;                  // that's asked for, and no pose since
    int palm, nfing;
    int32_t * fing;
    float * fing_pose;          // 16 x nfing x 12
    signed char palm_has;       // 1: a corner of it moves with the palm's bone, -1 none; 0 not looked yet
    float strum_now[3];         // and the other hand's (bone 14), for tests' cameras
    float palm_now[3];          // where the fret hand's palm was last posed (its skin's middle): the neck shot's aim
};

void band3d_release(Band3D * m);

// a file of the band's or the venue's: in the browser they come down on demand (the page's packs), first asked for here
static FILE * open_asset(const char * path, const char * mode)
{
#ifdef __EMSCRIPTEN__
    plat_wait_asset(path);
#endif
    return fopen(path, mode);
}

// where the model being loaded keeps its files: the game's (assets/band3d/, its pictures in tex/), or World Tour's own
// rocker converted from the player's disc (data/disc/band3d/, its pictures beside it)
static char model_dir[600] = "", model_tex[600] = "";

static void model_dirs(const char * name)
{
    const char * dd = disc_band_dir();
    char p[700];
    bool there = false;
    if (dd) {
        snprintf(p, sizeof(p), "%s%s.b3d", dd, name);
#ifdef __EMSCRIPTEN__
        plat_wait_asset(p);     // the model's pack: it comes down before the file is looked for
#endif
        there = bakefs_there(p);
    }
    if (there) {
        snprintf(model_dir, sizeof(model_dir), "%s", dd);
        snprintf(model_tex, sizeof(model_tex), "%s", dd);
    } else {
        snprintf(model_dir, sizeof(model_dir), "%sband3d/", plat_asset_dir());
        snprintf(model_tex, sizeof(model_tex), "%sband3d/tex/", plat_asset_dir());
    }
}

static void * read_all(const char * path, long * size)
{
    FILE * f = open_asset(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void * d = *size > 0 ? malloc((size_t)*size) : NULL;
    if (d && fread(d, 1, (size_t)*size, f) != (size_t)*size) {
        free(d);
        d = NULL;
    }
    fclose(f);
    return d;
}

// the hair dye and the instrument's colour (degrees) for the model being loaded, and the textures of its own that are
// all hair, or all instrument (from the atlas's .hair and .inst "all" lines, read by band3d_load)
static int load_dye, load_inst, load_hue;
static char load_name[24];      // tests (GHV_BAND_HIDE): the model being read
static char alone_hair[8][40], alone_inst[8][40];
static int alone_n, alone_in;

static bool hair_alone(const char * tex)
{
    for (int i = 0; i < alone_n; i++)
        if (strcmp(alone_hair[i], tex) == 0)
            return true;
    return false;
}

static bool inst_alone(const char * tex)
{
    for (int i = 0; i < alone_in; i++)
        if (strcmp(alone_inst[i], tex) == 0)
            return true;
    return false;
}

static void read_alone_ext(const char * name, const char * tag, const char * ext, char (*list)[40], int * n)
{
    char path[512], line[96];
    snprintf(path, sizeof(path), "%sband3d/tex/%s%s%s", plat_asset_dir(), name, tag, ext);
    FILE * f = open_asset(path, "r");
    while (f && fgets(line, sizeof(line), f))
        if (strncmp(line, "all ", 4) == 0 && *n < 8) {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(list[(*n)++], 40, "%s", line + 4);
        }
    if (f)
        fclose(f);
}

static void read_alone(const char * name, const char * tag)
{
    read_alone_ext(name, tag, ".hair", alone_hair, &alone_n);
    read_alone_ext(name, tag, ".inst", alone_inst, &alone_in);
}

// a texture's places of one kind, from its .hair or .inst file (x y w h a line), up to 32
// (each answer kept: every part of a rocker asked again for the same texture's - an open each on the Vita's SD card,
// hundreds a song's load, most of them for files that aren't there)
typedef struct { char key[200]; int n, rects[32 * 4]; } PlacesMemo;
static PlacesMemo * places_memo;
static int places_n, places_cap;

static int read_places(const char * tex, const char * ext, int * rects)
{
    char path[512], line[96];
    int n = 0;
    snprintf(path, sizeof(path), "%sband3d/tex/%s%s", plat_asset_dir(), tex, ext);
    for (int i = 0; i < places_n; i++)
        if (!strcmp(places_memo[i].key, path)) {
            memcpy(rects, places_memo[i].rects, sizeof(int) * 4 * (size_t)places_memo[i].n);
            return places_memo[i].n;
        }
    FILE * f = open_asset(path, "r");
    while (f && fgets(line, sizeof(line), f))
        if (n < 32 && sscanf(line, "%d %d %d %d", &rects[n * 4], &rects[n * 4 + 1], &rects[n * 4 + 2], &rects[n * 4 + 3]) == 4)
            n++;
    if (f)
        fclose(f);
    if (strlen(path) < sizeof(places_memo[0].key)) {
        if (places_n == places_cap) {
            int cap = places_cap ? places_cap * 2 : 128;
            PlacesMemo * nm = realloc(places_memo, sizeof(PlacesMemo) * (size_t)cap);
            if (nm)
                places_memo = nm, places_cap = cap;
        }
        if (places_n < places_cap) {
            PlacesMemo * e = &places_memo[places_n++];
            snprintf(e->key, sizeof(e->key), "%s", path);
            e->n = n;
            memcpy(e->rects, rects, sizeof(int) * 4 * (size_t)n);
        }
    }
    return n;
}

// a file's parts from `at` on into a mesh; where they end, or -1: damaged
// The soft second pass (band3d_draw) only changes what's cut out by the alpha: the triangles whose texture has
// some texel that isn't opaque under them, or whose own vertex alpha isn't (hair cards' ends). The rest drew the same
// pixels twice, the whole band over again in each close shot: on the Vita, a frame's GPU time near its limit.
enum { SOFT_ALL, SOFT_SOME, SOFT_NONE };

// One texture for every part that uses the same picture with the same colours: each part loaded its own copy, and the
// far bodies all of them again (wt_gaxel_01 eight times): 96 MB of the band's textures for a song, the Vita's graphics
// memory ran out (2026-12-03). Counted, freed with the last part that uses it.
typedef struct {
    char path[300];
    int flags, state, refs;
    Tex * t;
    uint8_t * amask;
    int amw, amh, aw, ah;
} SharedTex;
static SharedTex * shared;
static int nshared, capshared;

// Pandora's outfit is an open jacket over a low corset on World Tour's bare female body (skin and underwear, a
// texture shared with the other women): her chest showed. The body's torso skin under her clothes - the triangles on
// the spine and collarbones below the neck - is made a dark grey top (gfx_load_cover). GHV_NOCOVER: as she was (tests)
enum { COVER_N = 256 };
static uint8_t * cover_mask(const B3Part * p, const char * tex)
{
    if (!load_name[0] || !strstr(load_name, "pandora") || strstr(tex, "pandora"))
        return NULL;
#ifndef __vita__
    if (getenv("GHV_NOCOVER"))
        return NULL;
#endif
    float top = -1e9f;
    for (int k = 0; k < p->vc; k++)
        top = fmaxf(top, p->v[k].p[1]);
    uint8_t * m = NULL;
    int n = 0;
    for (int t = 0; t < p->tc; t++) {
        // (the spine 1-4, the collarbones 7 and 11, the breasts 21 and 22; two of its three corners are enough)
        const B3Vert * v[3];
        int on = 0;
        for (int c = 0; c < 3; c++) {
            v[c] = &p->v[p->idx[t * 3 + c]];
            int b = v[c]->j[0];
            on += ((b >= 1 && b <= 4) || b == 7 || b == 11 || b == 21 || b == 22) && v[c]->p[1] < top - 0.05f;
        }
        if (on < 2)
            continue;
        n++;
        if (!m && !(m = calloc(COVER_N, COVER_N)))
            return NULL;
        // the triangle's place in the picture, filled (a pixel's centre inside it, edges grown by one)
        float x[3], y[3];
        for (int c = 0; c < 3; c++) {
            x[c] = (v[c]->uv[0] - floorf(v[c]->uv[0])) * COVER_N;
            y[c] = (v[c]->uv[1] - floorf(v[c]->uv[1])) * COVER_N;
        }
        int x0 = (int)fmaxf(0, floorf(fminf(x[0], fminf(x[1], x[2]))) - 1), x1 = (int)fminf(COVER_N - 1, ceilf(fmaxf(x[0], fmaxf(x[1], x[2]))) + 1);
        int y0 = (int)fmaxf(0, floorf(fminf(y[0], fminf(y[1], y[2]))) - 1), y1 = (int)fminf(COVER_N - 1, ceilf(fmaxf(y[0], fmaxf(y[1], y[2]))) + 1);
        float d = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (fabsf(d) < 1e-6f)
            continue;
        for (int py = y0; py <= y1; py++)
            for (int px = x0; px <= x1; px++) {
                float cx = px + 0.5f, cy = py + 0.5f;
                float a = ((x[1] - cx) * (y[2] - cy) - (x[2] - cx) * (y[1] - cy)) / d;
                float b = ((x[2] - cx) * (y[0] - cy) - (x[0] - cx) * (y[2] - cy)) / d;
                float g = 1 - a - b, e = -1.5f / COVER_N * 8;     // (grown a little: no skin seams at the edges)
                if (a >= e && b >= e && g >= e)
                    m[py * COVER_N + px] = 1;
            }
    }
    if (m && n < p->tc / 4) {       // (a few on a part that's mostly elsewhere: the hips under her skirt - left be)
        free(m);
        m = NULL;
    }
    return m;
}

static SharedTex * shared_tex(const char * path, int flags)
{
    int state = gfx_load_state();
    for (int i = 0; i < nshared; i++)
        // (a far body's no-mipmap ask takes the near one's mipmapped copy: far away is what the chain is for)
        if (shared[i].t && (shared[i].flags == flags || shared[i].flags == (flags | TEX_MIPMAP)) &&
            shared[i].state == state && !strcmp(shared[i].path, path)) {
            shared[i].refs++;
            gfx_load_hair(0, NULL, 0, false);       // (the load these were set for doesn't happen)
            return &shared[i];
        }
    int slot = -1;
    for (int i = 0; i < nshared && slot < 0; i++)
        if (!shared[i].t)
            slot = i;
    if (slot < 0) {
        if (nshared == capshared) {
            int cap = capshared ? capshared * 2 : 64;
            SharedTex * n = realloc(shared, (size_t)cap * sizeof(*n));
            if (!n)
                return NULL;
            shared = n;
            capshared = cap;
        }
        slot = nshared++;
    }
    SharedTex * e = &shared[slot];
#ifndef __vita__
    if (getenv("GHV_SHAREDLOG"))
        fprintf(stderr, "sharedtex load %s flags %d state %d\n", path, flags, state);
#endif
    memset(e, 0, sizeof(*e));
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->flags = flags;
    e->state = state;
    gfx_load_alpha_mask(&e->amask, &e->amw, &e->amh, &e->aw, &e->ah);
    e->t = tex_load(path, flags);
    gfx_load_alpha_mask(NULL, NULL, NULL, NULL, NULL);
    if (!e->t) {
        free(e->amask);
        e->amask = NULL;
        return NULL;
    }
    e->refs = 1;
    return e;
}

static void shared_tex_drop(Tex * t)
{
    if (!t)
        return;
    for (int i = 0; i < nshared; i++)
        if (shared[i].t == t) {
            if (--shared[i].refs <= 0) {
                tex_free(t);
                free(shared[i].amask);
                memset(&shared[i], 0, sizeof(shared[i]));
            }
            return;
        }
    tex_free(t);                // (not one of the shared ones)
}

static void soft_triangles(B3Part * p, const uint8_t * mask, int mw, int mh, int w, int h)
{
    p->soft = SOFT_ALL;
    if (!mask || mw <= 0 || mh <= 0 || w <= 0 || h <= 0)
        return;
    // summed area of the mask: any non-opaque block under a triangle's box in O(1)
    int sw = mw + 1;
    uint32_t * sat = calloc((size_t)sw * (mh + 1), 4);
    uint16_t * out = malloc((size_t)p->tc * 6);
    if (!sat || !out) {
        free(sat);
        free(out);
        return;
    }
    for (int y = 0; y < mh; y++)
        for (int x = 0; x < mw; x++)
            sat[(y + 1) * sw + x + 1] = mask[y * mw + x] + sat[y * sw + x + 1] + sat[(y + 1) * sw + x] - sat[y * sw + x];
    p->plain_pic = !sat[(size_t)sw * (mh + 1) - 1];
    int n = 0;
    for (int t = 0; t < p->tc; t++) {
        const uint16_t * tri = p->idx + t * 3;
        bool soft = false;
        float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (int k = 0; k < 3; k++) {
            const B3Vert * v = &p->v[tri[k]];
            soft |= v->w[3] != 255;
            u0 = fminf(u0, v->uv[0]);
            u1 = fmaxf(u1, v->uv[0]);
            v0 = fminf(v0, v->uv[1]);
            v1 = fmaxf(v1, v->uv[1]);
        }
        if (!soft) {
            // a box that wraps (a repeating texture) or leaves the picture: kept, to be safe
            float fu = floorf(u0), fv = floorf(v0);
            if (u1 - fu > 1 || v1 - fv > 1)
                soft = true;
            else {
                // a texel's worth wider each way: the filter reads its neighbours
                int x0 = (int)((u0 - fu) * w) - 1, x1 = (int)((u1 - fu) * w) + 1;
                int y0 = (int)((v0 - fv) * h) - 1, y1 = (int)((v1 - fv) * h) + 1;
                x0 = x0 < 0 ? 0 : x0 / 8;
                y0 = y0 < 0 ? 0 : y0 / 8;
                x1 = x1 >= w ? mw - 1 : x1 / 8;
                y1 = y1 >= h ? mh - 1 : y1 / 8;
                uint32_t sum = sat[(y1 + 1) * sw + x1 + 1] - sat[y0 * sw + x1 + 1] - sat[(y1 + 1) * sw + x0] + sat[y0 * sw + x0];
                soft = sum > 0;
            }
        }
        if (soft) {
            memcpy(out + n * 3, tri, 6);
            n++;
        }
    }
    free(sat);
    if (n == p->tc || n == 0) {
        free(out);
        p->soft = n ? SOFT_ALL : SOFT_NONE;     // all of it (the part's own list does), or none
        return;
    }
    p->sidx = out;
    p->stc = n;
    p->soft = SOFT_SOME;
}

// What's called soft in a picture that's opaque from edge to edge isn't: a triangle whose picture repeats over it was taken for soft "to be safe", and a shirt, a belt and the boots were each drawn two or
// three times over, as what's solid of them, what's cut out and what's soft at its edges, for nothing to be seen: 25 of the 56 draws of a rocker in a close shot. (After cover_skin, which goes by what was
// said before: its answers are kept on every device, and take a Vita a while)
static void soft_settle(B3Mesh * mesh)
{
#ifndef __vita__
    if (getenv("GHV_SOFTALL"))
        return;                         // tests: as before
#endif
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        if (!p->plain_pic || p->soft == SOFT_NONE || !p->tex)
            continue;
        bool own = false;
        for (int k = 0; k < p->vc && !own; k++)
            own = p->v[k].w[3] != 255;
        if (own)
            continue;
        free(p->sidx);
        p->sidx = NULL, p->stc = 0, p->soft = SOFT_NONE;
    }
}

// World Tour dresses a rocker over a whole bare body (Casey's for the women, Axel's for the men: the "_00" pictures)
// and leaves out the skin each outfit covers by data the bake doesn't carry: here the body's skin stood through
// tighter tops (Rina's bare chest through her shirt - the user: "why her tits out"). So, as the model loads: a skin
// triangle with an opaque piece of clothing facing the same way just under it (skin pushed out through the cloth,
// SKIN_IN) or just over it (covered anyway: it only fought the cloth's depth, SKIN_OUT) is left out
enum { SKIN_CELLS = 4096 };
#define SKIN_IN 0.06f
#define SKIN_OUT 0.025f
#define SKIN_CELL 0.08f
#define SKIN_TUCK 0.018f

static void tri_normal(const B3Part * p, int t, float n[3])
{
    const uint16_t * tri = p->idx + t * 3;
    n[0] = n[1] = n[2] = 0;
    for (int k = 0; k < 3; k++)
        for (int c = 0; c < 3; c++)
            n[c] += p->v[tri[k]].n[c];
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (int c = 0; c < 3; c++)
        n[c] = l > 1e-6f ? n[c] / l : 0;
}

static unsigned skin_cell(int x, int y, int z)
{
    return ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) % SKIN_CELLS;
}

// the segment o + d*t, t in [t0, t1], through the triangle a b c (Moller-Trumbore, either side)
static bool seg_tri(const float o[3], const float d[3], float t0, float t1, const float * a, const float * b, const float * c)
{
    float e1[3], e2[3], pv[3], tv[3], qv[3];
    for (int i = 0; i < 3; i++) {
        e1[i] = b[i] - a[i];
        e2[i] = c[i] - a[i];
        tv[i] = o[i] - a[i];
    }
    pv[0] = d[1] * e2[2] - d[2] * e2[1];
    pv[1] = d[2] * e2[0] - d[0] * e2[2];
    pv[2] = d[0] * e2[1] - d[1] * e2[0];
    float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
    if (fabsf(det) < 1e-12f)
        return false;
    float inv = 1 / det, u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
    if (u < 0 || u > 1)
        return false;
    qv[0] = tv[1] * e1[2] - tv[2] * e1[1];
    qv[1] = tv[2] * e1[0] - tv[0] * e1[2];
    qv[2] = tv[0] * e1[1] - tv[1] * e1[0];
    float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
    if (v < 0 || u + v > 1)
        return false;
    float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
    return t >= t0 && t <= t1;
}

// The clothes' opaque triangles in a hashed grid of 8 cm cells (a triangle in each cell its box touches): which it is, the way it faces and which cell, for each time it's in
// one. (Its facing was worked out anew for every one of the skin's corners that asked: most of a rocker's loading)
typedef struct {
    uint32_t ref;
    int next;
    int16_t cell[3];
    float n[3], mid[3], r;              // (r: a ball round its middle with all of it in)
} SkinRef;

// whether clothes lie over a place on the skin (nn: the way it faces)
static bool skin_under(const B3Mesh * mesh, const int * head, const SkinRef * refs, const float o[3], const float nn[3])
{
    int a[3], b[3];
    for (int c = 0; c < 3; c++) {
        float e0 = o[c] - nn[c] * SKIN_IN, e1 = o[c] + nn[c] * SKIN_OUT;
        a[c] = (int)floorf(fminf(e0, e1) / SKIN_CELL);
        b[c] = (int)floorf(fmaxf(e0, e1) / SKIN_CELL);
    }
    const float long2 = nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2], inv = long2 > 1e-6f ? 1 / long2 : 0;
    for (int x = a[0]; x <= b[0]; x++)
        for (int y = a[1]; y <= b[1]; y++)
            for (int z = a[2]; z <= b[2]; z++)
                for (int e = head[skin_cell(x, y, z)]; e >= 0; e = refs[e].next) {
                    const SkinRef * r = &refs[e];
                    if (r->cell[0] != x || r->cell[1] != y || r->cell[2] != z)
                        continue;       // (another cell's, in the same drawer)
                    if (r->n[0] * nn[0] + r->n[1] * nn[1] + r->n[2] * nn[2] < 0.3f)
                        continue;       // (the far side of a sleeve, the inside of a collar: not over it)
                    // (the line from there doesn't come near it: most of what's in a cell)
                    const float v[3] = {r->mid[0] - o[0], r->mid[1] - o[1], r->mid[2] - o[2]}, on = v[0] * nn[0] + v[1] * nn[1] + v[2] * nn[2];
                    if (inv > 0 && v[0] * v[0] + v[1] * v[1] + v[2] * v[2] - on * on * inv > r->r * r->r)
                        continue;
                    const B3Part * q = &mesh->parts[r->ref >> 16];
                    const uint16_t * qi = q->idx + (r->ref & 0xffff) * 3;
                    if (seg_tri(o, nn, -SKIN_IN, SKIN_OUT, q->v[qi[0]].p, q->v[qi[1]].p, q->v[qi[2]].p))
                        return true;
                }
    return false;
}

static bool skin_no_tuck(void)
{
#ifdef __vita__
    return false;
#else
    return getenv("GHV_NOTUCK") != NULL;    // tests: as before
#endif
}

static void cover_skin(B3Mesh * mesh)
{
#ifndef __vita__
    if (getenv("GHV_SKINALL"))
        return;     // tests: the whole bare body, as before
#endif
    int nskin = 0, nocc = 0;
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        if (p->skin)
            nskin += p->tc;
        else if (p->soft != SOFT_ALL)
            nocc += p->tc;
    }
    if (!nskin || !nocc)
        return;
    // (remembered by everything it comes of: a bit for each of the skin's triangles, then one for each of its corners)
    int corners = 0;
    uint64_t key = made_word(0, "skin");
    for (int i = 0; i < mesh->nparts; i++) {
        const B3Part * p = &mesh->parts[i];
        const int32_t what[6] = {p->skin, p->skin_edge, p->soft, p->tc, p->stc, p->vc};
        key = made_key(key, what, sizeof(what));
        key = made_key(key, p->idx, (size_t)p->tc * 6);
        if (p->soft == SOFT_SOME)
            key = made_key(key, p->sidx, (size_t)p->stc * 6);
        key = made_key(key, p->v, (size_t)p->vc * sizeof(p->v[0]));
        corners += p->skin ? p->vc : 0;
    }
    const size_t nbits = (size_t)((nskin + corners + 7) / 8);
    uint8_t * bits = calloc(1, nbits + 1);
    const bool known = bits && made_get(key, bits, nbits);
    int bit = 0;
    int * head = malloc(SKIN_CELLS * sizeof(int));
    int cap = nocc * 4, n = 0;
    SkinRef * refs = malloc((size_t)cap * sizeof(*refs));
    if (!head || !refs || !bits) {
        free(head);
        free(refs);
        free(bits);
        return;
    }
    for (int i = 0; i < SKIN_CELLS; i++)
        head[i] = -1;
    for (int i = 0; i < mesh->nparts && !known; i++) {
        B3Part * p = &mesh->parts[i];
        if (p->skin || p->soft == SOFT_ALL)
            continue;
        int si = 0;     // (the soft list is the part's own triangles in the same order: walked alongside)
        for (int t = 0; t < p->tc; t++) {
            const uint16_t * tri = p->idx + t * 3;
            if (p->soft == SOFT_SOME && si < p->stc && !memcmp(p->sidx + si * 3, tri, 6)) {
                si++;
                continue;   // not opaque all over: a hole in it would show the missing skin
            }
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (int k = 0; k < 3; k++)
                for (int c = 0; c < 3; c++) {
                    lo[c] = fminf(lo[c], p->v[tri[k]].p[c]);
                    hi[c] = fmaxf(hi[c], p->v[tri[k]].p[c]);
                }
            int a[3], b[3];
            for (int c = 0; c < 3; c++) {
                a[c] = (int)floorf(lo[c] / SKIN_CELL);
                b[c] = (int)floorf(hi[c] / SKIN_CELL);
            }
            if ((b[0] - a[0] + 1) * (b[1] - a[1] + 1) * (b[2] - a[2] + 1) > 27)
                continue;   // (a big sheet: a cape, a stage prop - not cloth worn tight)
            float faces[3], mid[3], far = 0;
            tri_normal(p, t, faces);
            for (int c = 0; c < 3; c++)
                mid[c] = (lo[c] + hi[c]) / 2;
            for (int k = 0; k < 3; k++) {
                const float * q = p->v[tri[k]].p, d2 = (q[0] - mid[0]) * (q[0] - mid[0]) + (q[1] - mid[1]) * (q[1] - mid[1]) + (q[2] - mid[2]) * (q[2] - mid[2]);
                far = d2 > far ? d2 : far;
            }
            far = sqrtf(far) * 1.01f + 0.0005f;
            for (int x = a[0]; x <= b[0]; x++)
                for (int y = a[1]; y <= b[1]; y++)
                    for (int z = a[2]; z <= b[2]; z++) {
                        if (n == cap) {
                            SkinRef * r2 = realloc(refs, (size_t)cap * 2 * sizeof(*refs));
                            if (!r2)
                                goto built;
                            refs = r2, cap *= 2;
                        }
                        unsigned h = skin_cell(x, y, z);
                        refs[n] = (SkinRef){(uint32_t)i << 16 | (uint32_t)t, head[h], {(int16_t)x, (int16_t)y, (int16_t)z}, {faces[0], faces[1], faces[2]}, {mid[0], mid[1], mid[2]}, far};
                        head[h] = n++;
                    }
        }
    }
built:;
    int dropped = 0, total = 0;
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        if (!p->skin)
            continue;
        int keep = 0, si = 0, skeep = 0;
        total += p->tc;
        for (int t = 0; t < p->tc; t++) {
            const uint16_t * tri = p->idx + t * 3;
            bool in_soft = p->soft == SOFT_SOME && si < p->stc && !memcmp(p->sidx + si * 3, tri, 6);
            si += in_soft;
            float o[3] = {0, 0, 0}, nn[3] = {0, 0, 0};
            for (int k = 0; k < 3 && !known; k++)
                for (int c = 0; c < 3; c++)
                    o[c] += p->v[tri[k]].p[c] / 3;
            if (!known)
                tri_normal(p, t, nn);
            // (its middle; and for the trunk and arms each corner, a little in: an open shirt's edge crosses triangles
            // half under it, and those gone left notches in the chest)
            bool covered = nn[0] || nn[1] || nn[2];
            for (int at = 0; covered && at < (p->skin_edge ? 4 : 1); at++) {
                float q[3];
                for (int c = 0; c < 3; c++)
                    q[c] = at ? p->v[tri[at - 1]].p[c] * 0.95f + o[c] * 0.05f : o[c];
                covered = skin_under(mesh, head, refs, q, nn);
            }
            if (known)
                covered = bits[bit >> 3] >> (bit & 7) & 1;
            else if (covered)
                bits[bit >> 3] |= (uint8_t)(1 << (bit & 7));
            bit++;
            if (covered)
                dropped++;
            else {
                if (in_soft)
                    memmove(p->sidx + skeep++ * 3, tri, 6);
                memmove(p->idx + keep * 3, tri, 6);
                keep++;
            }
        }
        p->tc = keep;
        if (p->soft == SOFT_SOME) {
            p->stc = skeep;
            if (!skeep)
                p->soft = SOFT_NONE;
        }
    }
    // What stays but has corners under cloth: those tucked in a little. At the shoulders and round a collar a triangle half
    // out of the shirt can't go, and bent over its covered half came through the jacket in pale shards
    int tucked = 0;
    for (int i = 0; i < mesh->nparts && !skin_no_tuck(); i++) {
        B3Part * p = &mesh->parts[i];
        uint8_t * used = p->skin && p->tc ? calloc(1, (size_t)p->vc) : NULL;
        if (!used) {
            bit += p->skin ? p->vc : 0;
            continue;
        }
        // (1: a corner of what stays; 2: of a triangle in plain sight, its middle bare - that one keeps its place, or the
        // chest drew back from an open shirt's edge)
        for (int t = 0; t < p->tc && !known; t++) {
            const uint16_t * tri = p->idx + t * 3;
            float o[3] = {0, 0, 0}, nn[3];
            for (int k = 0; k < 3; k++)
                for (int c = 0; c < 3; c++)
                    o[c] += p->v[tri[k]].p[c] / 3;
            tri_normal(p, t, nn);
            int u = skin_under(mesh, head, refs, o, nn) ? 1 : 2;
            for (int k = 0; k < 3; k++)
                if (used[tri[k]] < u)
                    used[tri[k]] = (uint8_t)u;
        }
        for (int k = 0; k < p->vc; k++) {
            B3Vert * v = &p->v[k];
            // (never the hands or the head: the wrists set the hands, and a face must stay the face)
            bool own = false;
            for (int j = 0; j < 2; j++)
                own |= v->w[j] >= 24 && (v->j[j] == 10 || v->j[j] == 14 || v->j[j] == 6);
            const int b = bit++;
            const bool tuck = known ? bits[b >> 3] >> (b & 7) & 1 : used[k] == 1 && !own && skin_under(mesh, head, refs, v->p, v->n);
            if (!tuck)
                continue;
            bits[b >> 3] |= (uint8_t)(1 << (b & 7));
            for (int c = 0; c < 3; c++)
                v->p[c] -= v->n[c] * SKIN_TUCK;
            tucked++;
        }
        free(used);
    }
    // the corners only those had go too: they'd be posed every frame for nothing (up to a seventh of a member's). The
    // wrists' stay, drawn or not: the hands are set by them (mesh_wrist)
    int gone = 0;
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        uint16_t * to = p->skin && p->tc ? malloc((size_t)p->vc * 2) : NULL;
        if (!to)
            continue;
        memset(to, 0, (size_t)p->vc * 2);
        for (int k = 0; k < p->tc * 3; k++)
            to[p->idx[k]] = 1;
        int nv = 0;
        for (int k = 0; k < p->vc; k++) {
            const B3Vert * v = &p->v[k];
            bool wrist = v->w[0] >= 24 && v->w[1] >= 24 && (v->j[0] == 10 || v->j[1] == 10 || v->j[0] == 14 || v->j[1] == 14);
            if (!to[k] && !wrist)
                continue;
            to[k] = (uint16_t)nv;
            p->uv[nv * 2] = p->uv[k * 2], p->uv[nv * 2 + 1] = p->uv[k * 2 + 1];
            p->v[nv++] = *v;
        }
        for (int k = 0; k < p->tc * 3; k++)
            p->idx[k] = to[p->idx[k]];
        for (int k = 0; p->soft == SOFT_SOME && k < p->stc * 3; k++)
            p->sidx[k] = to[p->sidx[k]];
        free(to);
        gone += p->vc - nv;
        p->vc = nv;
    }
    mesh->total_v -= gone;
#ifndef __vita__
    if (getenv("GHV_SKINLOG"))
        plat_log("skin %s: %d of %d bare-body triangles under clothes left out, %d corners of %d, %d tucked in", load_name, dropped,
                 total, gone, mesh->total_v + gone, tucked);
#endif
    if (!known)
        made_put(key, bits, nbits);
    free(bits);
    free(head);
    free(refs);
}

static int wt_bone_kind(int b);
static int wt_tri_kind(const B3Vert * v, const uint16_t * t);
static void wt_part_kinds(const B3Vert * v, int vc, const uint16_t * idx, int tc, uint8_t * out);

// a PNG's size from its header
static bool png_size(const char * path, int * w, int * h)
{
    // (kept: every part of a World Tour rocker asked for its texture's size, twice - an SD card read each on the Vita)
    enum { PS_N = 256 };
    static struct { char path[300]; int w, h; bool ok; } memo[PS_N];
    static int memo_n;
    for (int i = 0; i < memo_n; i++)
        if (!strcmp(memo[i].path, path)) {
            *w = memo[i].w, *h = memo[i].h;
            return memo[i].ok;
        }
    bool ok_ = false;
    {
    FILE * f = open_asset(path, "rb");
    uint8_t b[24];
    if (f)
        setvbuf(f, NULL, _IOFBF, 256);      // (the bake's files read 64 KB at a time: four megabytes off the card for a band's sizes)
    bool ok = f && fread(b, 1, 24, f) == 24 && !memcmp(b + 1, "PNG", 3);
    if (f)
        fclose(f);
    if (ok) {
        *w = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19];
        *h = b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23];
    }
    ok_ = ok && *w > 0 && *h > 0;
    }
    if (strlen(path) < sizeof(memo[0].path)) {
        int k = memo_n < PS_N ? memo_n++ : (int)(plat_now_us() % PS_N);
        snprintf(memo[k].path, sizeof(memo[k].path), "%s", path);
        memo[k].w = ok_ ? *w : 0, memo[k].h = ok_ ? *h : 0, memo[k].ok = ok_;
    }
    return ok_;
}

// a World Tour part's hair (or instrument) in its texture (the disc's import writes no .hair or .inst): the boxes round
// its triangles that follow those bones, run together where they touch, up to 32 (x y w h in pixels); all: the part is
// nothing but that
static int wt_places(const B3Part * p, const char * tex, int kind, int * rects, bool * all)
{
    char path[700];
    int W = 0, H = 0, n = 0, hair = 0;
    snprintf(path, sizeof(path), "%s%s.png", model_tex, tex);
    uint8_t * kinds = malloc((size_t)p->tc + 1);
    if (!kinds || !png_size(path, &W, &H)) {
        free(kinds);
        return 0;
    }
    wt_part_kinds(p->v, p->vc, p->idx, p->tc, kinds);
    for (int t = 0; t < p->tc; t++) {
        const uint16_t * tri = p->idx + t * 3;
        if (kinds[t] != kind)
            continue;
        hair++;
        float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (int k = 0; k < 3; k++) {
            float u = p->v[tri[k]].uv[0], v = p->v[tri[k]].uv[1];
            u -= floorf(u);
            v -= floorf(v);
            u0 = fminf(u0, u), u1 = fmaxf(u1, u), v0 = fminf(v0, v), v1 = fmaxf(v1, v);
        }
        int x0 = (int)(u0 * W) - 2, y0 = (int)(v0 * H) - 2, x1 = (int)(u1 * W) + 3, y1 = (int)(v1 * H) + 3;
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > W ? W : x1, y1 = y1 > H ? H : y1;
        // into a box it touches (8 px), else a new one; at 32, into the nearest
        int best = -1;
        long bestd = -1;
        for (int r = 0; r < n; r++) {
            int *q = rects + r * 4, gx = 0, gy = 0;
            if (x0 > q[0] + q[2]) gx = x0 - (q[0] + q[2]);
            else if (q[0] > x1) gx = q[0] - x1;
            if (y0 > q[1] + q[3]) gy = y0 - (q[1] + q[3]);
            else if (q[1] > y1) gy = q[1] - y1;
            long d = (long)gx * gx + (long)gy * gy;
            if (best < 0 || d < bestd)
                best = r, bestd = d;
        }
        if (best < 0 || (bestd > 64 && n < 32)) {
            int * q = rects + n * 4;
            q[0] = x0, q[1] = y0, q[2] = x1 - x0, q[3] = y1 - y0;
            n++;
        } else {
            int * q = rects + best * 4, ex = q[0] + q[2], ey = q[1] + q[3];
            q[0] = q[0] < x0 ? q[0] : x0;
            q[1] = q[1] < y0 ? q[1] : y0;
            q[2] = (ex > x1 ? ex : x1) - q[0];
            q[3] = (ey > y1 ? ey : y1) - q[1];
        }
    }
    free(kinds);
    *all = hair > 0 && hair == p->tc;
    return n;
}

// the material's numbers as pose_part4 wants them
static void mat_set(PartMat * m, const uint8_t * r)
{
    memset(m, 0, sizeof(*m));
    bool own = true;            // (nothing in it but the picture as it is: lit as before)
    for (int k = 0; k < 3; k++) {
        m->f[k] = r[k] / 127.5f, m->tr[k] = r[3 + k] / 255.0f, m->dk[k] = r[6 + k] / 255.0f, m->eg[k] = r[9 + k] / 127.5f;
        own &= r[k] >= 126 && r[k] <= 129 && r[3 + k] > 252 && r[6 + k] > 252;
    }
    if (r[17] == 4 && own)
        return;
    // (the disc's own artists' skin is painted with a cloth's shader: known by its ramp, white to a warm brown, on a picture left about as it is)
    const bool skin = r[17] == 2 || (r[17] == 1 && r[3] >= 235 && r[4] >= 190 && r[3] - r[5] >= 14 && r[3] - r[5] <= 60 && r[6] >= 184 && r[7] >= 150 &&
                                     r[6] - r[8] >= 30 && r[6] - r[8] <= 75 && abs(r[0] - r[2]) <= 8);
    const int kind = skin ? 2 : r[17];
    if (r[17] != 4) {
        // (World Tour's lamps go past white and its shine maps add to it: the same colours under this light alone came
        // out a stop down, and a dark-clothed band went into a dark stage)
        float gain = 1.24f;
#ifndef __vita__
        if (getenv("GHV_MATGAIN"))
            gain = (float)atof(getenv("GHV_MATGAIN"));
#endif
        for (int k = 0; k < 3; k++)
            m->f[k] *= gain, m->eg[k] *= gain;
    }
    // (World Tour's own numbers: boots and buckles shine at a power of 20, a leather jacket and trousers at about 10, denim at 5; 15 and 100 are teeth and eyes)
    // (in the clothes' share of the show's colour a singer's teeth were green under a green one)
    m->face = kind == 1 && r[15] == 200 && ((r[16] == 100 && r[13] == 54) || (r[16] == 15 && r[3] >= 230 && r[6] >= r[7] + 40));
    if (kind == 1 && r[15] >= 150)
        m->wet = r[16] >= 18 && r[16] <= 40 ? 1 : r[16] >= 8 && r[16] <= 12 ? 0.38f : 0;
    m->pos = r[12] / 100.0f;
    m->iw = 100.0f / (r[13] ? r[13] : 1);
    // the outline, as the shader has it: smoothstep(1.797 (0.592 (n.v)^p + 0.083)), its power by a curve through three
    // of its places (no pow per corner)
    float p = r[14] > 2 ? r[14] / 50.0f : 0.04f, h = powf(0.5f, p);
    m->n1 = 1 / powf(0.7998f, 1 / p);
    m->eb = 0.851f * (2 - 4 * h);
    m->ea = 0.851f - m->eb;
    // (no shine map here to say where: about what one lets through)
    m->sp = r[15] / 200.0f * (kind == 2 ? 0.45f : kind == 3 ? 0.8f : 0.7f);
    m->kind = (uint8_t)kind;
}

// the part's material by the model's name and its place in it, when it has as many corners as the disc's (vc 0: the far
// body, fewer). None: a model of another make. Back: the number of its picture's mending (wt_pic, from 1; 0 none), and
// above it (<< 8) what of a rocker it is (a ROCK_ kind from 1; 0 not known: by its bones)
static int mat_find(const char * name, int part, int vc, PartMat * m)
{
    memset(m, 0, sizeof(*m));
#ifndef __vita__
    if (getenv("GHV_NOMAT"))
        return 0;               // tests: the pictures alone, as before
#endif
    size_t n = strcspn(name, "~");
    for (size_t i = 0; i < sizeof(wt_mat_model) / sizeof(wt_mat_model[0]); i++) {
        if (strncmp(wt_mat_model[i].name, name, n) || wt_mat_model[i].name[n] || part >= wt_mat_model[i].n)
            continue;
        const uint16_t * p = wt_mat_part[wt_mat_model[i].first + part];
        if (vc && vc != p[1])
            return 0;
        if (p[0])
            mat_set(m, wt_mat_rec[p[0] - 1]);
        return p[2];
    }
    return 0;
}

// what World Tour paints a part of a rocker with, for whoever draws them another way (crowd3d.c): the colour its picture is multiplied by, and what it is
// (1 cloth, 2 skin, 3 hair, 4 metal; 0: as its picture is)
int band3d_part_paint(const char * name, int part, float f[3])
{
    PartMat m;
    mat_find(name, part, 0, &m);
    for (int c = 0; c < 3; c++)
        f[c] = m.kind ? m.f[c] : 1;
    return m.kind;
}

static void mat_mend(int pic)
{
    pic &= 255;
    if (pic > 0)
        gfx_load_mend(wt_pic[pic - 1].mean, wt_pic_region + wt_pic[pic - 1].first, wt_pic[pic - 1].n);
    else
        gfx_load_mend(NULL, NULL, 0);
}

// and in the colours a player chose: the clothes turned round the wheel (degrees), a dyed hair's own dye instead
static void mat_colour(PartMat * m, int degrees, bool dyed)
{
    if (m->kind == 3 && dyed) {
        for (int k = 0; k < 3; k++)
            m->f[k] = m->eg[k] = 1;
        return;
    }
    if (m->kind != 1 || !degrees)
        return;
    // (gfx.c's turn_hue: a rotation about the grey axis)
    float a = (float)degrees * 3.14159265f / 180, c = cosf(a), s = sinf(a);
    const float M[9] = {0.299f + 0.701f * c + 0.168f * s, 0.587f - 0.587f * c + 0.330f * s, 0.114f - 0.114f * c - 0.497f * s,
                        0.299f - 0.299f * c - 0.328f * s, 0.587f + 0.413f * c + 0.035f * s, 0.114f - 0.114f * c + 0.292f * s,
                        0.299f - 0.300f * c + 1.250f * s, 0.587f - 0.588f * c - 1.050f * s, 0.114f + 0.886f * c - 0.203f * s};
    float * v[4] = {m->f, m->tr, m->dk, m->eg};
    for (int i = 0; i < 4; i++) {
        float o[3];
        for (int k = 0; k < 3; k++)
            o[k] = fmaxf(0, M[k * 3] * v[i][0] + M[k * 3 + 1] * v[i][1] + M[k * 3 + 2] * v[i][2]);
        memcpy(v[i], o, sizeof(o));
    }
}

// a created rocker's part, in the colours they were given (look_texture has put them on the picture)
static void mat_look(PartMat * m, int kind, const int col[ROCK_KINDS])
{
    if (m->kind == 2) {
        if (col[ROCK_HEAD] > 0)     // (a skin tone: the picture's in it already)
            for (int k = 0; k < 3; k++)
                m->f[k] = 1, m->eg[k] = fminf(m->eg[k], 1.2f);
    } else if (m->kind == 3 || kind == ROCK_HAIR)
        mat_colour(m, 0, col[ROCK_HAIR] > 0);
    else if (kind != ROCK_HEAD && col[kind] >= 1 && col[kind] <= 8)
        mat_colour(m, col[kind] * 40, false);
    else if (kind != ROCK_HEAD && col[kind] >= 9 && m->kind == 1)
        for (int k = 0; k < 2; k++) {
            // (black, white: the cloth's own colour gone as the picture's is)
            float * v = k ? m->eg : m->f, l = v[0] * 0.3f + v[1] * 0.59f + v[2] * 0.11f;
            for (int c = 0; c < 3; c++) {
                float q = v[c] * 0.15f + l * 0.85f;
                v[c] = col[kind] == 9 ? fminf(q, 1) : 1 - (1 - fminf(q, 1)) * 0.28f;
            }
        }
}

static bool getenv_hairswing(void)
{
#ifndef __vita__
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_HAIRSWING") != NULL;      // tests: the hair on its own bones, as before
    return on;
#else
    return false;
#endif
}

// Travis's tattoos are drawn for his own body, by a second set of places World Tour has for that picture and the importer never took: by the first, any man's body's, his chest was on his
// back, each side of him the mirror of the other, and his arms and neck wore his belly's. Each corner's place is put by where on him it is: the picture's trunk on his front as it is ("Can I
// Say" across his collar, the crest, the boombox), its plain strip on his back, a sleeve on each arm (they stand at its right: the outside of the arm down their middle), and round his neck
// the strip beside them. A corner that's on two of them becomes two; how many more there are goes over the wraps' eight bits
enum { TRV_AS_IT_IS, TRV_FRONT, TRV_BACK, TRV_LEFT, TRV_RIGHT, TRV_NECK_L, TRV_NECK_R, TRV_N };

static int travis_place(const B3Vert * const v[3])
{
    float x = 0, y = 0, nz = 0, u = 0, t = 0, side = 0;
    for (int k = 0; k < 3; k++) {
        const float a = v[k]->uv[0] - floorf(v[k]->uv[0]), b = v[k]->uv[1] - floorf(v[k]->uv[1]);
        x += v[k]->p[0] / 3, y += v[k]->p[1] / 3, nz += v[k]->n[2], u += a / 3, t += b / 3, side += a - 0.705f;
    }
    if (u > 0.42f && t < 0.28f && y > 1.5f)
        return side > 0 ? TRV_NECK_L : TRV_NECK_R;      // (any man's neck goes round from its front to its front, the nape at 0.705)
    if (t > 0.63f && u < 0.68f && (y > 1.40f ? fabsf(x) > 0.05f : fabsf(x) > 0.15f))
        return x > 0 ? TRV_LEFT : TRV_RIGHT;
    if (u < 0.47f && t < 0.63f && y > 0.86f && y < 1.64f)
        return nz < 0.06f ? TRV_FRONT : TRV_BACK;
    return TRV_AS_IT_IS;
}

static void travis_uv(B3Vert * v, int place)
{
    const float a = v->uv[0] - floorf(v->uv[0]), b = v->uv[1] - floorf(v->uv[1]), x = v->p[0], y = v->p[1];
    switch (place) {
    case TRV_FRONT:
        v->uv[0] = 0.30f - 0.80f * x, v->uv[1] = fmaxf(0.03f + (1.53f - y) * 1.5f, 0.006f);
        break;
    case TRV_BACK:
        v->uv[0] = 0.012f + 0.95f * fabsf(x), v->uv[1] = 0.165f + (1.48f - y) * 1.04f;
        break;
    case TRV_LEFT:
    case TRV_RIGHT: {
        // (any man's arm lies along the picture's foot, shoulder to wrist, its outside up the middle of that, narrower to the wrist)
        const float mid = a < 0.2f ? 0.828f : 0.828f + (a - 0.2f) * 0.11f, half = a < 0.36f ? 0.138f : 0.138f - (a - 0.36f) * 0.205f;
        const float t = fmaxf(-1, fminf(1, (b - mid) / half)), along = fmaxf(0, fminf(1, (a - 0.012f) / 0.656f));
        if (place == TRV_LEFT)
            v->uv[0] = 0.912f + t * 0.078f, v->uv[1] = 0.034f + along * 0.930f;
        else
            v->uv[0] = 0.739f - t * 0.077f, v->uv[1] = 0.008f + along * 0.875f;
        break;
    }
    case TRV_NECK_L:
    case TRV_NECK_R: {
        const float round_ = (a - 0.705f) / 0.272f, r = place == TRV_NECK_L ? fmaxf(round_, 0) : fminf(round_, 0);       // (0 the nape, 1 and -1 the throat)
        v->uv[1] = 0.300f + (r > 0 ? r - 1 : r + 1) * 0.286f;
        v->uv[0] = 0.500f + fmaxf(-0.2f, fminf(1, (y - 1.55f) / 0.135f)) * 0.145f;
        break;
    }
    default:
        break;
    }
}

static uint8_t * travis_mend(uint8_t * d, long * size)
{
    const bool whole = *size >= 32 && !memcmp(d, "B3D2", 4);
    if (!whole && !(*size >= 8 && !memcmp(d, "B3F1", 4)))
        return d;
    int32_t np;
    memcpy(&np, d + 4, 4);
    long at = whole ? 32 : 8;
    for (int i = 0; i < np && at + 44 <= *size; i++) {
        int32_t c[3];
        memcpy(c, d + at + 32, 12);
        const long vb = (long)c[0] * (long)sizeof(B3Vert), ib = (long)c[1] * 6;
        if (c[0] <= 0 || c[0] > 9000 || c[1] <= 0 || at + 44 + vb + ib > *size)
            return d;
        if (strncmp((const char *)d + at, "wt_dtravis_01", 14)) {
            at += 44 + vb + ib;
            continue;
        }
        const int vc = c[0], tc = c[1];
        B3Vert * v = malloc((size_t)vc * TRV_N * sizeof(B3Vert));
        uint16_t * ix = malloc((size_t)ib);
        int8_t * side = calloc((size_t)tc, 1);          // (what of him each triangle's on)
        int * to = malloc((size_t)vc * (TRV_N + 1) * sizeof(int)), n = vc;       // (each corner's own on each of them; and whether it's taken as it is)
        uint8_t * out = NULL;
        if (v && ix && side && to) {
            memcpy(v, d + at + 44, (size_t)vb), memcpy(ix, d + at + 44 + vb, (size_t)ib);
            for (int k = 0; k < vc * (TRV_N + 1); k++)
                to[k] = k < vc * TRV_N ? -1 : 0;
            int * taken = to + vc * TRV_N;
            for (int t = 0; t < tc; t++) {
                uint16_t * q = ix + t * 3;
                for (int k = 0; k < 3; k++)
                    q[k] = q[k] < vc ? q[k] : 0;
                const B3Vert * const w[3] = {&v[q[0]], &v[q[1]], &v[q[2]]};
                side[t] = (int8_t)travis_place(w);
                for (int k = 0; k < 3 && !side[t]; k++)
                    taken[q[k]] = 1;
            }
            // (from the places as they were: a corner's own copy is made of its first)
            memcpy(v + vc * (TRV_N - 1), v, (size_t)vb);
            const B3Vert * first = v + vc * (TRV_N - 1);
            for (int t = 0; t < tc; t++)
                for (int k = 0; k < 3 && side[t]; k++) {
                    const int was = ix[t * 3 + k];
                    int * own = &to[side[t] * vc + was];
                    if (*own < 0) {
                        if (taken[was])
                            *own = n++;
                        else
                            *own = was, taken[was] = 1;
                        v[*own] = first[was];
                        travis_uv(&v[*own], side[t]);
                    }
                    ix[t * 3 + k] = (uint16_t)*own;
                }
            const long more = (long)(n - vc) * (long)sizeof(B3Vert), head = at + 44;
            out = n < vc * (TRV_N - 1) ? malloc((size_t)(*size + more)) : NULL;
            if (out) {
                c[0] = n, c[2] |= (n - vc) << 8;
                memcpy(out, d, (size_t)at + 32), memcpy(out + at + 32, c, 12);
                memcpy(out + head, v, (size_t)(vb + more)), memcpy(out + head + vb + more, ix, (size_t)ib);
                memcpy(out + head + vb + more + ib, d + head + vb + ib, (size_t)(*size - head - vb - ib));
                *size += more;
            }
        }
        free(v), free(ix), free(side), free(to);
        if (!out)
            return d;
        free(d);
        return out;
    }
    return d;
}

// a rocker's file, whole
static uint8_t * read_body(const char * path, const char * name, long * size)
{
    uint8_t * d = read_all(path, size);
    return d && !strcmp(name, "drummer_travis") ? travis_mend(d, size) : d;
}

#ifndef __vita__
// What of a guitar is metal. Each of World Tour's is made of a dozen small pieces with a picture each - tuners, bridge, saddles, switch, plates - and those are tinted as what they're of: chrome, gold,
// copper, black nickel, a purple to go with the paint. Here every corner of one's told its metal (B3Part.metal), for band_gloss to show the hall in that colour. Not the strings; not what's plastic: a
// pickup, a knob with its numbers round it, the guard
static void metal_find(B3Part * p, const char * tex, const char * path)
{
    enum { BONE = 112, TABLE = 2048 };          // (GUITAR_BODY: below)
    static const char * const plastic[] = {"gjimi_22", "gaaron_27", "gnick_23", "gjudy_41", "bmidori_30", "gpandora_33", "gshirley_27", "gaxel_30", "gcasey_30", "gted_20", "baxel_31", "geddie_34",
                                           "bpandora_31", "brina_31", "bclive_32", "gaxel_32", "gzakk_27", "bsting_16", "beddie_32"};
    if (p->metal || p->vc <= 24 || p->vc > 4000 || strncmp(tex, "wt_", 3))
        return;
    int on = 0, w = 0, h = 0;
    for (int i = 0; i < p->vc; i++)
        on += p->v[i].j[0] == BONE;
    if (on * 10 < p->vc * 9 || !png_size(path, &w, &h) || w * h > 65536 || w < 4 || h < 4)
        return;
    for (size_t i = 0; i < sizeof(plastic) / sizeof(plastic[0]); i++)
        if (!strcmp(tex + 3, plastic[i]))
            return;
    uint8_t * px = gfx_load_pixels(path, &w, &h), * out = calloc((size_t)p->vc, 4);
    int * up = malloc((size_t)p->vc * 2 * sizeof(int)), * next = up ? up + p->vc : NULL, * head = malloc(TABLE * sizeof(int)), any = 0;
    if (px && out && up && head) {
        // (one piece: what's joined by its triangles, corners in one place being one corner)
        memset(head, -1, TABLE * sizeof(int));
        for (int i = 0; i < p->vc; i++) {
            const float * a = p->v[i].p;
            const unsigned k = ((unsigned)(int)lrintf(a[0] * 5000) * 73856093u ^ (unsigned)(int)lrintf(a[1] * 5000) * 19349663u ^ (unsigned)(int)lrintf(a[2] * 5000) * 83492791u) % TABLE;
            int q = head[k];
            while (q >= 0 && (fabsf(p->v[q].p[0] - a[0]) > 2e-4f || fabsf(p->v[q].p[1] - a[1]) > 2e-4f || fabsf(p->v[q].p[2] - a[2]) > 2e-4f))
                q = next[q];
            up[i] = q >= 0 ? q : i, next[i] = head[k], head[k] = i;
        }
        #define ROOT(x) ({ int r_ = (x); while (up[r_] != r_) up[r_] = up[up[r_]], r_ = up[r_]; r_; })
        for (int t = 0; t < p->tc; t++) {
            const int a = ROOT(p->idx[t * 3]), b = ROOT(p->idx[t * 3 + 1]), c = ROOT(p->idx[t * 3 + 2]);
            up[b] = a, up[ROOT(c)] = a;
        }
        for (int i = 0; i < p->vc; i++) {
            if (ROOT(i) != i)
                continue;
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, sum[3] = {0, 0, 0}, l1 = 0, l2 = 0;
            int n = 0, tris = 0;
            for (int t = 0; t < p->tc; t++) {
                if (ROOT(p->idx[t * 3]) != i)
                    continue;
                tris++;
                const B3Vert * v[3] = {&p->v[p->idx[t * 3]], &p->v[p->idx[t * 3 + 1]], &p->v[p->idx[t * 3 + 2]]};
                for (int c = 0; c < 3; c++)
                    for (int q = 0; q < 3; q++)
                        lo[q] = fminf(lo[q], v[c]->p[q]), hi[q] = fmaxf(hi[q], v[c]->p[q]);
                // (its middle, and half way from there to each corner)
                for (int c = 0; c < 4; c++) {
                    float u = (v[0]->uv[0] + v[1]->uv[0] + v[2]->uv[0]) / 3, y = (v[0]->uv[1] + v[1]->uv[1] + v[2]->uv[1]) / 3;
                    if (c)
                        u = (u + v[c - 1]->uv[0]) / 2, y = (y + v[c - 1]->uv[1]) / 2;
                    const int X = (int)((u - floorf(u)) * w), Y = (int)((y - floorf(y)) * h);
                    const uint8_t * o = px + ((Y < h ? Y : h - 1) * w + (X < w ? X : w - 1)) * 4;
                    const float l = 0.30f * o[0] + 0.59f * o[1] + 0.11f * o[2];
                    sum[0] += o[0], sum[1] += o[1], sum[2] += o[2], l1 += l, l2 += l * l, n++;
                }
            }
            if (tris < 4)
                continue;
            const float size = fmaxf(hi[0] - lo[0], fmaxf(hi[1] - lo[1], hi[2] - lo[2])), lum = l1 / n, spread = sqrtf(fmaxf(0, l2 / n - lum * lum));
            const float r = sum[0] / n, g = sum[1] / n, b = sum[2] / n, mx = fmaxf(1, fmaxf(r, fmaxf(g, b))), sat = (mx - fminf(r, fminf(g, b))) / mx;
            if (size > 0.15f || spread > 90 || lum < 4 || (lum < 75 && size > 0.08f) || (sat > 0.18f && size > 0.07f && tris < 150))
                continue;
            const float k = 0.30f + 0.70f * fminf(1, lum / 150);
            const uint8_t m[4] = {(uint8_t)(255 * k * r / mx), (uint8_t)(255 * k * g / mx), (uint8_t)(255 * k * b / mx), spread < 6 ? 225 : 150};
            for (int q = 0; q < p->vc; q++)
                if (ROOT(q) == i)
                    memcpy(out + q * 4, m, 4);
            any++;
        }
        #undef ROOT
    }
    if (getenv("GHV_METALLOG"))
        plat_log("metal %s %s: %d pieces", load_name, tex, any);
    if (any && !getenv("GHV_OLDKIT"))
        p->metal = out, out = NULL;
    free(px), free(out), free(up), free(head);
}
#endif

#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
static double real_us(void);
#include "round.inc"
#endif

static long read_parts(B3Mesh * mesh, int nparts, int nbones, const uint8_t * d, long size, long at, bool mipmaps)
{
    char path[512];
    if (nparts <= 0 || nparts >= 256)
        return -1;
    mesh->parts = calloc((size_t)nparts, sizeof(B3Part));
    if (!mesh->parts)
        return -1;
    mesh->nparts = nparts;
    for (int i = 0; i < nparts; i++) {
        B3Part * p = &mesh->parts[i];
        if (at + 44 > size)
            return -1;
        char tex[33] = {0};
        memcpy(tex, d + at, 32);
        int32_t c[3];
        memcpy(c, d + at + 32, 12);
        const int more = c[2] >> 8;     // (corners put in since: travis_mend)
        c[2] &= 255;
        at += 44;
        p->vc = c[0];
        p->tc = c[1];
        size_t tl = strlen(tex);
        // (only World Tour's shared bare bodies, casey's and axel's, that the created rockers are dressed over: the
        // talents' own "_00" - Ozzy, Zakk, Sting, Hayley... - is their face and body, and covered by their beard or
        // collar it was cut away: Ozzy's chin a hole onto the inside of his mouth)
        // (axel's is in two pictures: "_01" is his bare arms and trunk, which came out through sleeves at the elbows)
        p->skin = !strncmp(tex, "wt_", 3) && tl > 6 && (strstr(tex, "casey_00") || strstr(tex, "axel_00") || strstr(tex, "axel_01"));
#ifndef __vita__
        if (getenv("GHV_SKIN00") && strstr(tex, "axel_01"))
            p->skin = false;    // tests: as before
#endif
        p->skin_edge = p->skin && strstr(tex, "axel_01");
        int mend = 0;
        if (!strncmp(tex, "wt_", 3)) {
            mend = mat_find(load_name, i, strchr(load_name, '~') ? 0 : p->vc - more, &p->mat);
            mat_colour(&p->mat, load_hue, load_dye > 0);
        }
        size_t vb = (size_t)p->vc * sizeof(B3Vert), ib = (size_t)p->tc * 6;
        if (p->vc <= 0 || p->vc > 65535 || p->tc <= 0 || at + (long)(vb + ib) > size)
            return -1;
        p->v = malloc(vb);
        p->idx = malloc(ib);
        p->uv = malloc((size_t)p->vc * 8);
        if (!p->v || !p->idx || !p->uv)
            return -1;
        memcpy(p->v, d + at, vb);
        for (int k = 0; k < p->vc; k++) {
            p->uv[k * 2] = p->v[k].uv[0];
            p->uv[k * 2 + 1] = p->v[k].uv[1];
        }
        memcpy(p->idx, d + at + vb, ib);
        at += (long)(vb + ib);
        for (int k = 0; k < p->vc; k++)
            for (int j = 0; j < 2; j++)
                if (p->v[k].j[j] >= nbones) {
                    p->v[k].j[j] = 0;
                    p->v[k].w[j] = j ? 0 : p->v[k].w[j];
                }
        for (int k = 0; k < p->tc * 3; k++)
            if (p->idx[k] >= p->vc)
                p->idx[k] = 0;
        if (tex[0]) {
            // the hair in it, from the bake's .hair beside it (the atlas's places, or a hair texture of its own), read
            // even undyed: the clothes' colour leaves hair alone; and the instrument's, from its .inst (the clothes'
            // colour leaves that alone too: it has its own)
            int rects[32 * 4], irects[32 * 4];
            int nr = read_places(tex, ".hair", rects), ni = read_places(tex, ".inst", irects);
            bool all = hair_alone(tex);
            bool wt_tex = disc_band_dir() && !strncmp(model_tex, disc_band_dir(), strlen(disc_band_dir()));
            bool inst_all = inst_alone(tex);
            // (always: the hair's own fading ends need its places, dyed or not - without them every strand was made
            // solid and the tips stood out as dark blades across the face)
            if (!nr && wt_tex)
                nr = wt_places(p, tex, ROCK_HAIR, rects, &all);
            if (!ni && wt_tex && (load_inst || gfx_load_state()))
                ni = wt_places(p, tex, ROCK_INST, irects, &inst_all);
            gfx_load_hair(load_dye, rects, nr, all);
            gfx_load_inst(load_inst, irects, ni, inst_all);
            snprintf(path, sizeof(path), "%s%s.png", model_tex, tex);
            uint8_t * cover = cover_mask(p, tex);
            gfx_load_cover(cover, COVER_N, COVER_N);
            if (mend & 255)
                mat_mend(mend);
            if (!strcmp(tex, "wt_dtravis_01")) {
                // (Travis's collar, the sides of his back, his nape and his shoulders' tops lie past the ends of his picture's pieces)
                static const uint8_t brown[3] = {179, 121, 90}, where[3][4] = {{0, 0, 134, 102}, {120, 0, 167, 156}, {168, 0, 254, 40}};
#ifndef __vita__
                if (!getenv("GHV_NOFILL"))
#endif
                    gfx_load_fill(brown, where, 3);
            }
#ifndef __vita__
            if (getenv("GHV_COVERLOG") && load_name[0]) {
                int nc = 0;
                for (int q = 0; cover && q < COVER_N * COVER_N; q++)
                    nc += cover[q];
                plat_log("cover %s:%d %s %d texels", load_name, i, tex, nc);
            }
#endif
            {
                // (cloth and instruments; not the eyes, whose pupils are black)
                int face = 0;
                for (int k = 0; k < p->vc; k++)
                    face += p->v[k].j[0] >= 63 && p->v[k].j[0] <= 92;
                gfx_load_lift((p->mat.kind == 1 || p->mat.kind == 4 || mend >> 8 == ROCK_INST + 1) && face * 2 < p->vc);
            }
            SharedTex * st = shared_tex(path, (mipmaps ? TEX_MIPMAP : 0) | (c[2] ? TEX_REPEAT : 0) | TEX_COMPRESS);
            if (!st) {
                // short of graphics memory (the Vita), or a picture the cache got wrong: once more, plainly
                plat_log("band3d: %s's picture %s didn't load: again without mipmaps", load_name, tex);
                gfx_load_hair(load_dye, rects, nr, all);
                gfx_load_inst(load_inst, irects, ni, inst_all);
                st = shared_tex(path, (c[2] ? TEX_REPEAT : 0) | TEX_COMPRESS);
                if (!st)
                    plat_log("band3d: %s's picture %s didn't load", load_name, tex);
            }
            p->tex = st ? st->t : NULL;
#ifndef __vita__
            if (mipmaps)                // (the near body's only: nobody sees a tuner on the far one)
                metal_find(p, tex, path);
#endif
            gfx_load_lift(false);
            gfx_load_cover(NULL, 0, 0);
            gfx_load_fill(NULL, NULL, 0);
            mat_mend(0);
            free(cover);
            if (st)
                soft_triangles(p, st->amask, st->amw, st->amh, st->aw, st->ah);
            gfx_load_hair(0, NULL, 0, false);
            gfx_load_inst(0, NULL, 0, false);
            // a vertex's own alpha is World Tour's for its hair cards' ends; on clothes and skin it means something else
            // there, and here it made them vanish (a singer's trousers, so her legs were gone): opaque off the hair
            // (with or without its picture: the alpha test drops what's under 0.45, and a part whose picture didn't
            // load kept World Tour's low vertex alpha - the Vita's rockers lost their clothes when its graphics memory
            // ran short. Drawn plain now, but there)
            int tw = p->tex ? p->tex->w : 0, th = p->tex ? p->tex->h : 0;
            if (!p->tex && nr && !png_size(path, &tw, &th))
                tw = th = 0;
            if (!all)
                for (int k = 0; k < p->vc; k++) {
                    if (p->v[k].w[3] == 255)
                        continue;
                    float u = p->v[k].uv[0] - floorf(p->v[k].uv[0]), v = p->v[k].uv[1] - floorf(p->v[k].uv[1]);
                    float x = u * tw, y = v * th;
                    bool hair = false;
                    for (int r = 0; r < nr && !hair; r++)
                        hair = x >= rects[r * 4] && x < rects[r * 4] + rects[r * 4 + 2] && y >= rects[r * 4 + 1] &&
                               y < rects[r * 4 + 1] + rects[r * 4 + 3];
                    if (!hair)
                        p->v[k].w[3] = 255;
                }
        }
#ifndef __vita__
        // tests: GHV_BAND_HIDE="<model>:<part> ..." leaves those parts out (which piece is which on the screen)
        if (getenv("GHV_PARTLOG"))
            plat_log("part %s:%d tex %s (%s) verts %d tris %d", load_name, i, p->tex ? "ok" : "none", tex, p->vc, p->tc);
        const char * hide = getenv("GHV_BAND_HIDE");
        if (hide && load_name[0]) {
            char key[48];
            snprintf(key, sizeof(key), "%s:%d", load_name, i);
            for (const char * s = strstr(hide, key); s; s = strstr(s + 1, key))
                if ((s == hide || s[-1] == ' ') && (s[strlen(key)] == 0 || s[strlen(key)] == ' '))
                    p->tc = 0;
        }
#endif
        mesh->total_v += p->vc;
    }
    // World Tour's drum kits come with a pair of sticks of their own, left as they were made - on end on the floor behind
    // every drummer (theirs are in their hands): the small part on the kit's bone that stands there goes
    for (int i = 0; i < nparts && nbones == 129; i++) {
        B3Part * p = &mesh->parts[i];
        bool there = p->vc <= 400;
        for (int k = 0; k < p->vc && there; k++) {
            const B3Vert * v = &p->v[k];
            there = v->j[0] == 128 && fabsf(v->p[0]) < 0.14f && v->p[1] > -0.02f && v->p[1] < 0.42f && v->p[2] > 0.46f && v->p[2] < 0.54f;
        }
        if (there)
            p->tc = p->stc = 0;
    }
    cover_skin(mesh);
    soft_settle(mesh);
    return at;
}

// The drummer's cymbals, World Tour's kit's: the hi-hat (its upper one), the ride, the right crash, the left. Where each hangs, the way it faces, how
// wide. Every drummer's kit is one shape in one place, a single bone's; these are given one each, to swing from a stroke
static const struct {
    float at[3], up[3], r;
} kit_cymbal[4] = {{{-0.736f, 0.987f, -0.466f}, {0, 1, 0}, 0.185f},
                   {{0.541f, 0.997f, -0.534f}, {-0.237f, 0.970f, 0.052f}, 0.268f},
                   {{0.250f, 1.229f, -0.886f}, {-0.138f, 0.980f, 0.142f}, 0.236f},
                   {{-0.561f, 1.240f, -0.856f}, {0.177f, 0.921f, 0.347f}, 0.236f}};

static int kit_cymbals(B3Mesh * mesh)
{
    int found = 0;
    for (int i = 0; i < mesh->nparts; i++)
        for (int k = 0; k < mesh->parts[i].vc; k++) {
            B3Vert * v = &mesh->parts[i].v[k];
            // (the bass drum's front skin: flat, five centimetres in from its hoop)
            // (the pedal under his right foot, and what it swings at the drum)
            if (v->j[0] == 128 && v->p[0] > -0.10f && v->p[0] < 0.04f && v->p[1] > 0.008f && v->p[1] < 0.085f && v->p[2] > -0.68f && v->p[2] < -0.47f)
                v->j[0] = 134;
            else if (v->j[0] == 128 && fabsf(v->p[0] + 0.036f) < 0.016f && v->p[1] > 0.1685f && v->p[1] < 0.26f && v->p[2] > -0.702f && v->p[2] < -0.60f)
                v->j[0] = 135;
            if (v->j[0] == 128 && fabsf(v->p[2] + 1.11f) < 0.012f && (v->p[0] + 0.035f) * (v->p[0] + 0.035f) + (v->p[1] - 0.325f) * (v->p[1] - 0.325f) < 0.33f * 0.33f)
                v->j[0] = 133;
            for (int c = 0; c < 4 && v->j[0] == 128; c++) {
                const float d[3] = {v->p[0] - kit_cymbal[c].at[0], v->p[1] - kit_cymbal[c].at[1], v->p[2] - kit_cymbal[c].at[2]}, * n = kit_cymbal[c].up;
                const float h = d[0] * n[0] + d[1] * n[1] + d[2] * n[2], r2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - h * h;
                if (h > -0.006f && h < 0.05f && r2 < kit_cymbal[c].r * kit_cymbal[c].r)
                    v->j[0] = (uint8_t)(129 + c), found++;
            }
        }
    return found;
}

enum { GUITAR_BODY = 112 };

// A guitar's or bass's strings. World Tour's models have them only past the nut (a ribbon each, on to its peg) and at the
// bridge (a short one each): between the two, over the board and the pickups, there were none, and close up the neck was
// bare. Each string's two ends are joined by a ribbon of its own, put in the nut ribbons' part (its picture, so no draw
// more). Every instrument on the disc is made in one place: along x, its nut at -1.154 (a bass) or about -1.06, the
// bridge near -0.2 or -0.3, across it y, its front to -z. Seven hide the bridge's ribbons: there, where the others' are.
typedef struct {
    int part, v[2];             // the ribbon's end: its two corners, by their place across the picture
    float x, y, z;
} StringEnd;

static int string_ends(const B3Mesh * mesh, bool nut, StringEnd * out)
{
    int n = 0;
    for (int pi = 0; pi < mesh->nparts; pi++) {
        const B3Part * p = &mesh->parts[pi];
        if (p->vc > 24 || p->tc > 12)
            continue;
        for (int a = 0; a < p->vc; a++)
            for (int b = 0; b < p->vc; b++) {
                const B3Vert * v = &p->v[a], * w = &p->v[b];
                float dy = fabsf(v->p[1] - w->p[1]);
                if (v->j[0] != GUITAR_BODY || w->j[0] != GUITAR_BODY || w->uv[1] - v->uv[1] < 0.9f || dy < 0.0015f || dy > 0.0035f ||
                    fabsf(v->p[0] - w->p[0]) > 0.0015f || fabsf(v->p[2] - w->p[2]) > 0.0015f || fabsf(v->uv[0] - w->uv[0]) > 0.3f ||
                    (nut ? v->p[0] > -0.9f : v->p[0] < -0.6f))
                    continue;
                StringEnd e = {pi, {a, b}, (v->p[0] + w->p[0]) / 2, (v->p[1] + w->p[1]) / 2, (v->p[2] + w->p[2]) / 2};
                // one a string (some are there twice, back to back): the end nearer the other
                int k = 0;
                while (k < n && fabsf(out[k].y - e.y) > 0.004f)
                    k++;
                if (k == n) {
                    if (n == 12)
                        return 0;
                    out[n++] = e;
                } else if (nut ? e.x > out[k].x : e.x < out[k].x)
                    out[k] = e;
            }
    }
    if (nut) {                  // (at the nut all of them end in line: a peg's end further on isn't one)
        float x = -9;
        int m = 0;
        for (int k = 0; k < n; k++)
            x = fmaxf(x, out[k].x);
        for (int k = 0; k < n; k++)
            if (out[k].x > x - 0.006f)
                out[m++] = out[k];
        n = m;
    }
    for (int i = 1; i < n; i++)
        for (int k = i; k > 0 && out[k].y > out[k - 1].y; k--) {
            StringEnd t = out[k];
            out[k] = out[k - 1], out[k - 1] = t;
        }
    return n;
}

#ifdef __vita__
enum { STRING_SEG = 1 };
#else
enum { STRING_SEG = 10 };       // (so many lengths of each: a struck one bows, strings_ring)
#endif
static void strings_join(B3Mesh * mesh)
{
#ifndef __vita__
    if (getenv("GHV_NOSTRINGS"))
        return;
#endif
    StringEnd nut[12], br[12];
    int n = string_ends(mesh, true, nut), nb = string_ends(mesh, false, br);
    if (n != 4 && n != 6)
        return;
    if (nb != n) {
        static const float bass[4] = {0.4541f, 0.4340f, 0.4143f, 0.3944f};
        static const float gtr[6] = {0.4531f, 0.4409f, 0.4306f, 0.4202f, 0.4086f, 0.3972f};
        for (int k = 0; k < n; k++) {
            br[k].x = n == 4 ? -0.202f : -0.311f;
            br[k].y = n == 4 ? bass[k] : gtr[k];
            br[k].z = n == 4 ? -0.0206f : -0.021f;
        }
    }
    for (int k = 0; k < n; k++)
        if (nut[k].part != nut[0].part || fabsf(br[k].y - nut[k].y) > 0.03f || br[k].x - nut[k].x < 0.5f)
            return;             // (not where an instrument of the disc's is)
    for (int k = 0; k < n; k++) {
        mesh->str_nut[0] += nut[k].x / n, mesh->str_nut[1] += nut[k].y / n, mesh->str_nut[2] += nut[k].z / n;
        mesh->str_br[0] += br[k].x / n, mesh->str_br[1] += br[k].y / n, mesh->str_br[2] += br[k].z / n;
    }
    mesh->str_half = fabsf(br[0].y - br[n - 1].y) / 2;
#ifndef __vita__
    if (getenv("GHV_GTRLOG"))
        fprintf(stderr, "strings %s: nut %.3f %.3f %.3f, bridge %.3f %.3f %.3f, half %.3f\n", load_name, mesh->str_nut[0], mesh->str_nut[1], mesh->str_nut[2], mesh->str_br[0], mesh->str_br[1], mesh->str_br[2],
                mesh->str_half);
#endif
    B3Part * p = &mesh->parts[nut[0].part];
    const int pk = n == 6 ? 4 : 0;      // (and a guitarist's pick, put in the hand by pick_hold)
    int add = n * (STRING_SEG + 1) * 2 + pk, vc = p->vc, tc = p->tc;
    B3Vert * v = realloc(p->v, (size_t)(vc + add) * sizeof(B3Vert));
    if (v)
        p->v = v;
    float * uv = realloc(p->uv, (size_t)(vc + add) * 8);
    if (uv)
        p->uv = uv;
    uint16_t * idx = realloc(p->idx, (size_t)(tc + n * 2 * STRING_SEG + pk) * 6);
    if (idx)
        p->idx = idx;
    if (!v || !uv || !idx)
        return;                 // (as they were, in bigger room)
    for (int s = 0; s < n; s++) {
        int o = vc + s * (STRING_SEG + 1) * 2;
        B3Vert * w = v + o;
        for (int q = 0; q <= STRING_SEG; q++)
            for (int k = 0; k < 2; k++) {
                const float t = (float)q / STRING_SEG;
                B3Vert * c = &w[q * 2 + k];
                *c = v[nut[s].v[k]];
                c->n[0] = c->n[1] = 0, c->n[2] = -1;
                if (!q)
                    continue;
                c->p[0] += (br[s].x - c->p[0]) * t;
                c->p[1] += (br[s].y - nut[s].y) * t;
                c->p[2] += (br[s].z - c->p[2]) * t;
                c->uv[0] += 72 * t;         // (its winding, as close as the stubs')
            }
        // facing the front (-z)
        bool turn = (w[1].p[0] - w[0].p[0]) * (w[2].p[1] - w[0].p[1]) - (w[1].p[1] - w[0].p[1]) * (w[2].p[0] - w[0].p[0]) > 0;
        const uint16_t t[2][6] = {{0, 1, 2, 2, 1, 3}, {0, 2, 1, 1, 2, 3}};
        for (int q = 0; q < STRING_SEG; q++)
            for (int k = 0; k < 6; k++)
                idx[(tc + (s * STRING_SEG + q) * 2) * 3 + k] = (uint16_t)(o + q * 2 + t[turn][k]);
    }
    if (pk) {
        const int o = vc + n * (STRING_SEG + 1) * 2;
        for (int k = 0; k < 4; k++) {
            v[o + k] = v[nut[0].v[0]];
            v[o + k].j[0] = v[o + k].j[1] = 14;            // (his right palm: RARM_PALM)
        }
        static const uint16_t two[12] = {0, 1, 2, 0, 2, 1, 1, 3, 2, 1, 2, 3};       // (seen from both sides)
        for (int k = 0; k < 12; k++)
            idx[(tc + n * 2 * STRING_SEG) * 3 + k] = (uint16_t)(o + two[k]);
        mesh->pick_part = nut[0].part + 1, mesh->pick_v = o;
    }
    for (int i = vc; i < vc + add; i++)
        uv[i * 2] = v[i].uv[0], uv[i * 2 + 1] = v[i].uv[1];
    p->vc += add, p->tc += n * 2 * STRING_SEG + pk, p->added = add;
    mesh->total_v += add;
#ifndef __vita__
    const int many = n * (STRING_SEG + 1) * 2;
    if ((mesh->str.y = malloc((size_t)many * 4)) != NULL) {
        mesh->str.part = nut[0].part, mesh->str.v0 = vc, mesh->str.n = n;
        for (int i = 0; i < many; i++)
            mesh->str.y[i] = v[vc + i].p[1];
    }
#endif
#ifndef __vita__
    if (getenv("GHV_GTRLOG"))
        fprintf(stderr, "strings %s: %d, bridge %s\n", load_name, n, nb == n ? "its own" : "the others'");
#endif
}

static void shared_tex_drop(Tex * t);

static bool band_groups(B3Mesh * mesh);
#ifdef GHV_CORE
static bool many_draw(const B3Mesh * mesh, const float mv[16], unsigned xyz, unsigned col, int pass);
#endif

static void free_groups(B3Mesh * mesh)
{
    for (int g = 0; g < mesh->ngrp; g++) {
        gfx_vbo_free(mesh->grp[g].vb_idx);
        gfx_vbo_free(mesh->grp[g].vb_cut);
        free(mesh->grp[g].idx);
        free(mesh->grp[g].cut);
    }
    free(mesh->grp);
    free(mesh->pgrp);
    free(mesh->uv_all);
    gfx_vbo_free(mesh->vb_uv_all);
    gfx_vbo_free(mesh->vb_all);
#ifdef GHV_CORE
    gfx_vbo_free(mesh->many.vb_which), gfx_vbo_free(mesh->many.vb_idx);
    memset(&mesh->many, 0, sizeof(mesh->many));
#endif
    free(mesh->all);
#ifndef __vita__
    free(mesh->gloss.cy), free(mesh->gloss.cy_at), free(mesh->gloss.at), free(mesh->gloss.idx), free(mesh->gloss.nor), free(mesh->gloss.xyz), free(mesh->gloss.uv), free(mesh->gloss.col), free(mesh->gloss.k), free(mesh->gloss.of), free(mesh->gloss.ink);
    free(mesh->wet.at), free(mesh->wet.idx), free(mesh->wet.pt), free(mesh->wet.way), free(mesh->wet.k), free(mesh->wet.n), free(mesh->wet.nor), free(mesh->wet.xyz), free(mesh->wet.uv), free(mesh->wet.col);
    memset(&mesh->wet, 0, sizeof(mesh->wet));
    memset(&mesh->gloss, 0, sizeof(mesh->gloss));
#endif
    mesh->vb_all = 0, mesh->all = NULL, mesh->nall = 0;
    mesh->grp = NULL, mesh->pgrp = NULL, mesh->uv_all = NULL;
    mesh->ngrp = 0, mesh->vb_uv_all = 0, mesh->big_ok = false;
}

#ifdef GPU_SKIN
static int gpu_ok;                      // whether the GPU's posing comes out as the processor's does, looked at with a figure on this very device: 0 not yet, 1, -1 (band3d_between)
static Band3D * gpu_first;              // the figure, whoever's drawn first, and how it was
static Band3DDraw gpu_first_d;
static bool gpu_both;                   // both of them worked out for the same pose
#ifdef GHV_VITATEST
static int gpu_alt = -1;                // test builds: GHV_CPUSKIN=1 the processor's own, as before; GHV_SKINALT=n both, and drawn from by turns, n frames each: two pictures of one pose, to compare
#endif

static void gpu_mesh_free(B3Mesh * mesh)
{
    gfx_vbo_free(mesh->sk_vb), gfx_vbo_free(mesh->sk_paint);
    free(mesh->few), free(mesh->few_n);
    mesh->sk_vb = mesh->sk_paint = 0, mesh->few = NULL, mesh->few_n = NULL, mesh->nfew = 0;
}

static void gpu_free(Band3D * m)
{
    for (int i = 0; i < 5; i++)
        gfx_vbo_free(m->sk_ub[i]), m->sk_ub[i] = 0, m->sk_px[i] = NULL;
    for (int i = 0; i < 2; i++)
        free(m->pal[i]), m->pal[i] = NULL;
    gpu_mesh_free(&m->lod[0]), gpu_mesh_free(&m->lod[1]);
}
#endif

static void pose_stream_free(Band3D * m)
{
    for (int i = 0; i < 5; i++) {
        gfx_vbo_free(m->st_xyz[i]);
        gfx_vbo_free(m->st_col[i]);
        m->st_xyz[i] = m->st_col[i] = 0;
        m->st_px[i] = NULL, m->st_pc[i] = NULL;
    }
}

static void free_mesh(B3Mesh * mesh)
{
    free_groups(mesh);
#ifdef GPU_SKIN
    gpu_mesh_free(mesh);
#endif
    for (int i = 0; mesh->parts && i < mesh->nparts; i++) {
        shared_tex_drop(mesh->parts[i].tex);
        gfx_vbo_free(mesh->parts[i].vb_uv);
        gfx_vbo_free(mesh->parts[i].vb_idx);
        gfx_vbo_free(mesh->parts[i].vb_sidx);
        free(mesh->parts[i].sidx);
        free(mesh->parts[i].v);
        free(mesh->parts[i].uv);
        free(mesh->parts[i].idx);
#ifndef __vita__
        free(mesh->parts[i].metal);
#endif
    }
#ifndef __vita__
    free(mesh->str.y);
#endif
    free(mesh->parts);
    memset(mesh, 0, sizeof(*mesh));
}

// a file's layer block: the bone numbers (the main file's only) and the matrices; false: damaged
static bool read_layers(Band3D * m, const uint8_t * d, long size, long at, const int32_t n[4], int which)
{
    if (n[0] <= 0 || n[1] <= 0 || n[2] <= 0 || n[3] <= 0)
        return true;            // none: a drummer, a singer
    if (n[0] > 256 || n[1] > 64 || n[2] > 16 || n[3] > 16)
        return false;
    size_t lb = (size_t)n[0] * 4, mb = (size_t)n[0] * n[1] * n[2] * n[3] * 12 * sizeof(float);
    if (at + (long)(lb + mb) > size)
        return false;
    if (which == 0) {
        m->lbones = n[0];
        m->lg = n[1];
        m->lp = n[2];
        m->lc = n[3];
        m->lbone = malloc(lb);
        if (!m->lbone) {
            m->lbones = 0;
            return false;
        }
        memcpy(m->lbone, d + at, lb);
        for (int i = 0; i < m->lbones; i++)
            if (m->lbone[i] < 0 || m->lbone[i] >= m->nbones)
                return false;
    } else if (n[0] != m->lbones || n[1] != m->lg || n[2] != m->lp || n[3] != m->lc || memcmp(m->lbone, d + at, lb) != 0)
        return true;            // not the main loop's layout: the wilder loop goes without
    m->layer[which] = malloc(mb);
    if (!m->layer[which])
        return which != 0;              // (the wilder loop goes without; the main one can't)
    memcpy(m->layer[which], d + at + lb, mb);
    return true;
}

// how far each frame of a loop that wanders (the singer's, the drummer's) is brought back over the loops' middle: as
// tools/band.py's CENTRE (its stand placement counts on it). At 0.8 a singer's planted feet slid along the floor
#define CENTRE 0.5f

// The point of the hips that keeps stillest through the loops, in the model's own space: what each frame is brought
// back by. Bone 1's matrix's own translation isn't where the hips are: the hips turning about their joint, a metre up,
// swing it 24 cm in a frame while the joint moves 3, and the whole singer was thrown side to side with every sway of
// her hips, her feet skating. Least squares for the point p with R_f p + t_f the same in every frame, held near a
// metre up the middle where the frames don't settle it (tools/band.py steady_point: the same sum)
static void steady_point(const float * mats, int nframes, int nbones, int hb, float out[3])
{
    double Rb[9] = {0}, tb[3] = {0};
    for (int f = 0; f < nframes; f++) {
        const float * F = mats + ((size_t)f * nbones + hb) * 12;
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++)
                Rb[r * 3 + c] += F[r * 4 + c] / nframes;
            tb[r] += F[r * 4 + 3] / nframes;
        }
    }
    double lam = 0.01 * nframes, A[9] = {lam, 0, 0, 0, lam, 0, 0, 0, lam}, b[3] = {0, lam * 1.0, 0};
    for (int f = 0; f < nframes; f++) {
        const float * F = mats + ((size_t)f * nbones + hb) * 12;
        double D[9], e[3];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++)
                D[r * 3 + c] = F[r * 4 + c] - Rb[r * 3 + c];
            e[r] = F[r * 4 + 3] - tb[r];
        }
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++)
                for (int r = 0; r < 3; r++)
                    A[i * 3 + j] += D[r * 3 + i] * D[r * 3 + j];
            for (int r = 0; r < 3; r++)
                b[i] -= D[r * 3 + i] * e[r];
        }
    }
    // Cramer's rule (A is symmetric, positive definite: lam on its diagonal)
    double det = A[0] * (A[4] * A[8] - A[5] * A[7]) - A[1] * (A[3] * A[8] - A[5] * A[6]) + A[2] * (A[3] * A[7] - A[4] * A[6]);
    for (int k = 0; k < 3; k++) {
        double M[9];
        memcpy(M, A, sizeof(M));
        for (int r = 0; r < 3; r++)
            M[r * 3 + k] = b[r];
        double dk = M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]);
        out[k] = fabs(det) > 1e-12 ? (float)(dk / det) : (k == 1 ? 1.0f : 0.0f);
    }
}

// where a frame's hips are: bone hb's matrix applied to the steady point (x and z)
static void hips_at(const float * F, const float p[3], float * x, float * z)
{
    *x = F[0] * p[0] + F[1] * p[1] + F[2] * p[2] + F[3];
    *z = F[8] * p[0] + F[9] * p[1] + F[10] * p[2] + F[11];
}

// a guitar's or a bass's loops (left uncentred: the fret-hand layers are posed from their frames) moved together, by
// one amount, so their hips' middle is on the mark: World Tour's bass loops stand a metre in from it, toward the
// singer, and the singer walked through the bassist
static void mark_loop(Band3D * m, float * mats, int nframes, float * lay, float * lay2, float * alt, int alt_frames)
{
    int hb = 1 < m->nbones ? 1 : 0;
    if (nframes < 1)
        return;
    float st[3];
    steady_point(mats, nframes, m->nbones, hb, st);
    double sx = 0, sz = 0;
    for (int f = 0; f < nframes; f++) {
        float x, z;
        hips_at(mats + ((size_t)f * m->nbones + hb) * 12, st, &x, &z);
        sx += x;
        sz += z;
    }
    float ox = (float)(sx / nframes), oz = (float)(sz / nframes);
#ifndef __vita__
    if (getenv("GHV_NOMARK"))
        return;
#endif
    size_t nl = (size_t)m->lbones * m->lg * m->lp * m->lc;
    for (size_t i = 0; i < (size_t)nframes * m->nbones; i++)
        mats[i * 12 + 3] -= ox, mats[i * 12 + 11] -= oz;
    for (size_t i = 0; alt && i < (size_t)alt_frames * m->nbones; i++)
        alt[i * 12 + 3] -= ox, alt[i * 12 + 11] -= oz;
    for (size_t i = 0; lay && i < nl; i++)
        lay[i * 12 + 3] -= ox, lay[i * 12 + 11] -= oz;
    for (size_t i = 0; lay2 && i < nl; i++)
        lay2[i * 12 + 3] -= ox, lay2[i * 12 + 11] -= oz;
}

static void face_find(Band3D * m), own_face_find(Band3D * m), mouth_dark(Band3D * m), teeth_back(Band3D * m), bcen_init(Band3D * m);

// Whoever has World Tour's face: its bones are where everybody's are (63 to 92). A drummer has a bone more than the others, the 129th, his kit; asked for exactly 128, none of them had a face of their own,
// eyes that look, or lips that go with the jaw: the teeth came out of the mouth ("the guy with the broken jaw... even when he's playing" - the user)
static inline bool faced(const Band3D * m)
{
    return m->nbones == 128 || m->nbones == 129;
}
static float unit3(float v[3]), smooth01(float x, float a, float b);
#ifndef __vita__
static void strap_make(Band3D * m, const char * look), ao_make(Band3D * m);
#endif
static float dot3(const float a[3], const float b[3]);

Band3D * band3d_load(const char * name, int hue)
{
    // hue: the clothes' turn in degrees, plus 1000 times the hair's dye, plus 10000 times the instrument's colour (40
    // degree steps round the wheel, as the clothes')
    load_inst = hue / 10000 % 9 * 40;
    load_dye = hue / 1000 % 10;
    hue %= 1000;
    load_hue = hue;
    alone_n = alone_in = 0;
    read_alone(name, "_atlas");
    read_alone(name, "_far");
    gfx_load_hue(hue);
    char path[512];
    long size = 0;
    model_dirs(name);
    snprintf(path, sizeof(path), "%s%s.b3d", model_dir, name);
    uint8_t * d = read_body(path, name, &size);
    if (!d) {
        gfx_load_hue(0);
        return NULL;
    }
    Band3D * m = calloc(1, sizeof(Band3D));
    if (!m) {
        free(d);
        gfx_load_hue(0);
        return NULL;
    }
    m->job = -1;
    snprintf(m->name, sizeof(m->name), "%s", name);
    int32_t head[7] = {0};
    bool ok = size >= 32 && memcmp(d, "B3D2", 4) == 0;
    long at = 32;
    if (ok) {
        memcpy(head, d + 4, 28);
        m->nbones = head[1];
        m->nframes = head[2];
        ok = m->nbones > 0 && m->nbones <= 256 && m->nframes > 0;
    }
    if (ok) {
        snprintf(load_name, sizeof(load_name), "%s", name);
        at = read_parts(&m->lod[0], head[0], m->nbones, d, size, at, true);
        load_name[0] = 0;
        ok = at > 0;
        if (ok) {
            snprintf(load_name, sizeof(load_name), "%s", name);
            strings_join(&m->lod[0]);
            load_name[0] = 0;
        }
    }
    size_t mb = (size_t)m->nframes * m->nbones * 12 * sizeof(float);
    if (ok && at + (long)mb <= size && (m->mats = malloc(mb)) != NULL) {
        memcpy(m->mats, d + at, mb);
        ok = read_layers(m, d, size, at + (long)mb, head + 3, 0);
        // the camera's anchors come last
        long aa = at + (long)mb;
        if (m->lbones)
            aa += (long)m->lbones * 4 + (long)((size_t)m->lbones * m->lg * m->lp * m->lc * 12 * sizeof(float));
        int32_t na = 0;
        if (ok && aa + 4 <= size)
            memcpy(&na, d + aa, 4);
        for (int i = 0; i < 3; i++) {
            m->anchor_at[i][1] = i == 0 ? 1.62f : i == 1 ? 1.3f : 1.0f;
            if (i < na && aa + 4 + (i + 1) * 16 <= size) {
                memcpy(&m->anchor_bone[i], d + aa + 4 + i * 16, 4);
                memcpy(m->anchor_at[i], d + aa + 8 + i * 16, 12);
                if (m->anchor_bone[i] < 0 || m->anchor_bone[i] >= m->nbones)
                    m->anchor_bone[i] = 0;
            }
        }
        long fa = aa + 4 + (long)na * 16;
        if (ok && na >= 0 && na <= 8 && fa + 12 <= size && memcmp(d + fa, "FNG1", 4) == 0) {
            int32_t fh[2];
            memcpy(fh, d + fa + 4, 8);
            size_t ib = (size_t)fh[1] * 4, pb = (size_t)fh[1] * 16 * 12 * sizeof(float);
            if (fh[0] >= 0 && fh[0] < m->nbones && fh[1] > 0 && fh[1] <= 32 && fa + 12 + (long)(ib + pb) <= size) {
                m->palm = fh[0];
                m->nfing = fh[1];
                m->fing = malloc(ib);
                m->fing_pose = malloc(pb);
                if (m->fing && m->fing_pose) {
                    memcpy(m->fing, d + fa + 12, ib);
                    memcpy(m->fing_pose, d + fa + 12 + ib, pb);
                } else
                    m->nfing = 0;
                for (int i = 0; i < m->nfing; i++)
                    if (m->fing[i] < 0 || m->fing[i] >= m->nbones)
                        m->nfing = 0;
            }
            // the jaw block after the fingers'
            long ja = fa + 12 + (fh[1] > 0 ? (long)(ib + pb) : 0);
            if (ja + 12 <= size && memcmp(d + ja, "JAW1", 4) == 0) {
                int32_t jh[2];
                memcpy(jh, d + ja + 4, 8);
                if (jh[0] >= 0 && jh[0] < m->nbones && jh[1] > 0 && jh[1] <= 64 && ja + 12 + jh[1] * 4 + 24 <= size) {
                    m->jaw = jh[0];
                    m->njaw = jh[1];
                    memcpy(m->jaw_bones, d + ja + 12, (size_t)jh[1] * 4);
                    memcpy(m->jaw_at, d + ja + 12 + jh[1] * 4, 24);
                    for (int i = 0; i < m->njaw; i++)
                        if (m->jaw_bones[i] < 0 || m->jaw_bones[i] >= m->nbones)
                            m->njaw = 0;
                    // the head's block after the jaw's
                    long ha = ja + 12 + jh[1] * 4 + 24;
                    int32_t hh[2];
                    if (ha + 12 <= size && memcmp(d + ha, "HED1", 4) == 0) {
                        memcpy(hh, d + ha + 4, 8);
                        if (hh[0] >= 0 && hh[0] < m->nbones && hh[1] > 0 && hh[1] <= 160 && ha + 12 + hh[1] * 4 + 24 <= size) {
                            m->head = hh[0];
                            m->nhead = hh[1];
                            memcpy(m->head_bones, d + ha + 12, (size_t)hh[1] * 4);
                            memcpy(m->head_at, d + ha + 12 + hh[1] * 4, 24);
                            for (int i = 0; i < m->nhead; i++)
                                if (m->head_bones[i] < 0 || m->head_bones[i] >= m->nbones)
                                    m->nhead = 0;
                            // the eyelids' block after the head's
                            long la = ha + 12 + hh[1] * 4 + 24;
                            int32_t ln;
                            if (la + 8 <= size && memcmp(d + la, "LID1", 4) == 0) {
                                memcpy(&ln, d + la + 4, 4);
                                if (ln >= 0 && ln <= 2 && la + 8 + ln * 32 <= size) {
                                    for (int i = 0; i < ln; i++) {
                                        memcpy(&m->lid_bone[i], d + la + 8 + i * 32, 4);
                                        memcpy(&m->lid_shut[i], d + la + 12 + i * 32, 4);
                                        memcpy(m->lid_at[i], d + la + 16 + i * 32, 24);
                                        if (m->lid_bone[i] < 0 || m->lid_bone[i] >= m->nbones)
                                            ln = 0;
                                    }
                                    m->nlid = ln;
                                }
                            }
                        }
                    }
                }
            }
        }
    } else
        ok = false;
    free(d);
    if (!ok) {
        plat_log("band3d: %s is damaged", name);
        band3d_free(m);
        gfx_load_hue(0);
        return NULL;
    }
    face_find(m);
    own_face_find(m);
    if (!m->bcen_ok)
        bcen_init(m);
    mouth_dark(m);
    teeth_back(m);
    disc_build_note(m->name, m->mats, m->nbones, m->nframes);
#ifndef __vita__
    if (getenv("GHV_FACEBONES") && faced(m)) {      // tests: where the skin on each bone of the face is, from the head's joint
        for (int b = 63; b < 104; b++) {
            double c[3] = {0, 0, 0}, w = 0;
            int n = 0;
            for (int i = 0; i < m->lod[0].nparts; i++)
                for (int v = 0; v < m->lod[0].parts[i].vc; v++) {
                    const B3Vert * q = &m->lod[0].parts[i].v[v];
                    const float k = q->j[0] == b ? 1 - (q->w[1] + q->w[2]) / 255.0f : q->j[1] == b ? q->w[1] / 255.0f : q->j[2] == b ? q->w[2] / 255.0f : 0;
                    if (k > 0.02f)
                        for (int e = 0; e < 3; e++)
                            c[e] += q->p[e] * k;
                    w += k > 0.02f ? k : 0, n += k > 0.02f;
                }
            fprintf(stderr, "facebone %s %d n %d w %.1f at %.4f %.4f %.4f%s%s\n", m->name, b, n, w, w > 0 ? c[0] / w - m->head_at[0] : 0, w > 0 ? c[1] / w - m->head_at[1] : 0, w > 0 ? c[2] / w - m->head_at[2] : 0,
                    b == m->jaw ? " jaw" : "", b == m->lid_bone[0] || b == m->lid_bone[1] ? " lid" : "");
        }
    }
#endif
    // On their mark: some of World Tour's singing loops wander 85 cm across the stage and back, 26 cm in a single frame,
    // and the mic-down loop stands somewhere else again: the singer flicked left and right. Every frame is brought back
    // over the loops' middle, keeping half the sway (the guitars' fret-hand layers are made from their frames, so
    // a model with them is left as it is)
    if (!m->lbones && m->nframes > 1) {
        int hb = 1 < m->nbones ? 1 : 0;
        steady_point(m->mats, m->nframes, m->nbones, hb, m->steady);
        double mx = 0, mz = 0;
        for (int f = 0; f < m->nframes; f++) {
            float x, z;
            hips_at(m->mats + ((size_t)f * m->nbones + hb) * 12, m->steady, &x, &z);
            mx += x;
            mz += z;
        }
        mx /= m->nframes;
        mz /= m->nframes;
        // what never moves through the loops (the mic stand, put on the singer's mark by the bake) stays where it is
        int still_n = m->nframes > 48 ? 48 : m->nframes;
        for (int bn = 0; bn < m->nbones && bn < 256; bn++) {
            bool still = bn != hb && still_n > 4;
            for (int f = 1; f < still_n && still; f++)
                for (int k = 0; k < 12 && still; k++)
                    still = fabsf(m->mats[((size_t)f * m->nbones + bn) * 12 + k] - m->mats[(size_t)bn * 12 + k]) < 1e-4f;
            m->still[bn] = still;
        }
        for (int f = 0; f < m->nframes; f++) {
            float * F = m->mats + (size_t)f * m->nbones * 12;
            float x, z;
            hips_at(F + hb * 12, m->steady, &x, &z);
            float ox = (float)(x - mx) * CENTRE, oz = (float)(z - mz) * CENTRE;
            for (int bn = 0; bn < m->nbones; bn++) {
                // a bone that never moves (the mic stand) stays put for the whole loop, not just the first 48 frames
                if (m->still[bn])
                    continue;
                F[bn * 12 + 3] -= ox;
                F[bn * 12 + 11] -= oz;
            }
        }
        m->centre[0] = (float)mx;
        m->centre[1] = (float)mz;
        m->centred = true;
    }
    // the far body, when there is one
    snprintf(path, sizeof(path), "%sfar/%s.b3d", model_dir, name);     // (beside the model: the art's, or the disc's)
    d = read_body(path, name, &size);
    if (d && size >= 8 && memcmp(d, "B3F1", 4) == 0) {
        int32_t np = 0;
        memcpy(&np, d + 4, 4);
        snprintf(load_name, sizeof(load_name), "%.18s~far", m->name);     // (tests: GHV_BAND_HIDE "<name>~far:<part>")
        if (read_parts(&m->lod[1], np, m->nbones, d, size, 8, false) < 0)
            free_mesh(&m->lod[1]);
        load_name[0] = 0;
    }
    free(d);
    if (m->nbones == 129) {
        m->cymbals = kit_cymbals(&m->lod[0]) > 0;
        kit_cymbals(&m->lod[1]);
    }
    gfx_load_hue(0);
    // the wilder loop, when there is one
    snprintf(path, sizeof(path), "%sband3d/alt/%s.b3a", plat_asset_dir(), name);
    d = read_all(path, &size);
    if (d && size >= 28 && memcmp(d, "B3A2", 4) == 0) {
        memcpy(head, d + 4, 24);
        size_t ab = (size_t)head[1] * head[0] * 12 * sizeof(float);
        if (head[0] == m->nbones && head[1] > 0 && 28 + (long)ab <= size && (m->alt = malloc(ab)) != NULL) {
            memcpy(m->alt, d + 28, ab);
            m->alt_frames = head[1];
            if (m->centred) {
                // the wilder loop on the same mark
                int hb = 1 < m->nbones ? 1 : 0;
                for (int f = 0; f < m->alt_frames; f++) {
                    float * F = m->alt + (size_t)f * m->nbones * 12;
                    float x, z;
                    hips_at(F + hb * 12, m->steady, &x, &z);
                    float ox = (x - m->centre[0]) * CENTRE, oz = (z - m->centre[1]) * CENTRE;
                    for (int bn = 0; bn < m->nbones; bn++) {
                        if (m->still[bn]) {
                            memcpy(F + bn * 12, m->mats + (size_t)bn * 12, 12 * sizeof(float));    // the main loop's stand
                            continue;
                        }
                        F[bn * 12 + 3] -= ox;
                        F[bn * 12 + 11] -= oz;
                    }
                }
            }
            if (m->lbones)
                read_layers(m, d, size, 28 + (long)ab, head + 2, 1);
        }
    }
    free(d);
    if (m->lbones && m->nframes > 1)
        mark_loop(m, m->mats, m->nframes, m->layer[0], m->layer[1], m->alt, m->alt_frames);
#ifndef __vita__
    strap_make(m, name);
#if !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    round_parts(&m->lod[0], m->name);       // (after the strap: what's under that stays as it is)
#endif
    ao_make(m);
#endif
    return m;
}

// ------------------------------------------------------------------------------------------- Create-a-Rocker
// World Tour's rockers have up to 45 parts (the game's own band 16): read up to this many. At 16 the rest were
// dropped - a rocker of your own lost its instrument, and could lose its clothes
enum { RAW_MAX = 64 };

// a model's parts as they're stored (no textures): the whole body's (lod 0) or the far one's
typedef struct {
    char tex[33];
    char dir[600];              // the folder its texture is in
    int vc, tc;
    bool wraps;
    int mend;                   // its picture's mending, and what of a rocker it is (mat_find)
    PartMat mat;
    B3Vert * v;
    uint16_t * idx;
} RawPart;

// a model's .b3k (tools/band.py write_kinds): its bones' names and inverse binds, each part's triangles' kinds
typedef struct {
    int nbones;
    char (*names)[32];
    float (*ib)[12];
    int nparts[2];
    int tc[2][RAW_MAX];
    uint8_t * kinds[2][RAW_MAX];
    bool binds;                 // ib is the model's own (a .b3k's, or its rig's); false: not known, taken as the same
} Kinds;

// World Tour's skeleton (128 bones; a drummer's kit stands on a 129th): which kind each bone's skin is, read off its
// tree - the pelvis and spine to the head (5 neck, 6 head; 63-92 the face), the arms (7-9, 11-13 and their twists) to the
// hands (10, 14) and fingers (33-62), the legs (15-16, 18-19 and helpers) to the feet (17, 20; toes 25-26; their IK
// 93-94), the hair's chains on the head (95-103), the skirt and coat tails on the pelvis and thighs (106-111), the
// instrument and the mic (112-127)
static int wt_bone_kind(int b)
{
    if (b >= 95 && b <= 103)
        return ROCK_HAIR;
    if (b == 5 || b == 6 || (b >= 63 && b <= 92))
        return ROCK_HEAD;
    if (b == 10 || b == 14 || (b >= 33 && b <= 62))
        return ROCK_HANDS;
    if (b == 17 || b == 20 || b == 25 || b == 26 || b == 93 || b == 94)
        return ROCK_FEET;
    if (b == 1 || b == 15 || b == 16 || b == 18 || b == 19 || (b >= 29 && b <= 32) || (b >= 106 && b <= 111))
        return ROCK_LEGS;
    if (b >= 112)
        return ROCK_INST;
    return ROCK_TOP;
}

static int wt_vert_kind(const B3Vert * v)
{
    return wt_bone_kind(v->w[1] > v->w[0] ? v->j[1] : v->j[0]);
}

// a triangle's kind: what most of its corners are (all three different: the first's)
static int wt_tri_kind(const B3Vert * v, const uint16_t * t)
{
    int a = wt_vert_kind(&v[t[0]]), b = wt_vert_kind(&v[t[1]]), c = wt_vert_kind(&v[t[2]]);
    return b == c ? b : a;
}

// a part's triangles' kinds. A part with any of the hair's bones in it is the hair: most of a World Tour hairdo hangs
// off the head bone itself, the chains only at its ends - those triangles are hair, not the head (else a dye coloured
// only the tips, and another rocker's hair came without most of it)
static void wt_part_kinds(const B3Vert * v, int vc, const uint16_t * idx, int tc, uint8_t * out)
{
    bool hair = false;
    for (int i = 0; i < vc && !hair; i++)
        hair = wt_vert_kind(&v[i]) == ROCK_HAIR;
    for (int t = 0; t < tc; t++) {
        int k = wt_tri_kind(v, idx + t * 3);
        out[t] = (uint8_t)(hair && k == ROCK_HEAD ? ROCK_HAIR : k);
    }
}

// a World Tour rocker's skeleton binds, from its rig (disc/band3d/song/<name>.rig, the import's): the same character's
// other roles share the body (a drummer has no rig of its own). Rows, turned to face -z as the models are
static bool wt_rig_binds(const char * name, float (*ib)[12], int n)
{
    const char * dd = disc_band_dir(), * us = strchr(name, '_');
    if (!dd || !us)
        return false;
    static const char * const roles[4] = {"", "guitarist", "bassist", "vocalist"};
    for (int r = 0; r < 4; r++) {
        char path[800];
        if (r == 0)
            snprintf(path, sizeof(path), "%ssong/%s.rig", dd, name);
        else
            snprintf(path, sizeof(path), "%ssong/%s%s.rig", dd, roles[r], us);
        size_t size = 0;
        const uint8_t * d = disc_small(path, &size);
        // RIG1, three ints, then the skeleton: n, 128 names, 128 parents, 128 x 3 bind places, 128 x 4 turns, 128 x 12
        // inverse binds (3 x 4, columns)
        const size_t at = 16 + 4 + 128 * 4 * 2 + 128 * 12 + 128 * 16;
        bool ok = d && size >= at + 128 * 48 && !memcmp(d, "RIG1", 4);
        if (ok) {
            static const float sg[3] = {-1, 1, -1};
            for (int b = 0; b < n; b++) {
                float c[12];
                memcpy(c, d + at + (b < 128 ? b : 0) * 48, 48);
                for (int i = 0; i < 3; i++) {
                    for (int j = 0; j < 3; j++)
                        ib[b][i * 4 + j] = sg[i] * c[j * 3 + i] * sg[j];
                    ib[b][i * 4 + 3] = sg[i] * c[9 + i];
                }
                if (b >= 128)       // (the kit's bone: where it stands, unmoved)
                    for (int k = 0; k < 12; k++)
                        ib[b][k] = k == 0 || k == 5 || k == 10 ? 1.0f : 0.0f;
            }
        }
        if (ok)
            return true;
    }
    return false;
}

static int read_raw(const char * name, int lod, RawPart * out, int max);

static void free_kinds(Kinds * k)
{
    free(k->names);
    free(k->ib);
    for (int l = 0; l < 2; l++)
        for (int i = 0; i < RAW_MAX; i++)
            free(k->kinds[l][i]);
    memset(k, 0, sizeof(*k));
}

// a World Tour rocker's kinds, from its own parts (no .b3k: the disc's import writes none): each triangle by the bones
// its corners follow
static bool wt_kinds(const char * name, Kinds * k)
{
    const char * dd = disc_band_dir();
    char path[800];
    if (!dd)
        return false;
    snprintf(path, sizeof(path), "%s%s.b3d", dd, name);
    FILE * f = fopen(path, "rb");
    int32_t h[3] = {0, 0, 0};
    char magic[4];
    bool ok = f && fread(magic, 1, 4, f) == 4 && !memcmp(magic, "B3D2", 4) && fread(h, 4, 3, f) == 3;
    if (f)
        fclose(f);
    if (!ok || h[1] < 128 || h[1] > 256)
        return false;
    memset(k, 0, sizeof(*k));
    k->nbones = h[1];
    k->names = calloc((size_t)k->nbones, 32);
    k->ib = calloc((size_t)k->nbones, 48);
    if (!k->names || !k->ib) {
        free_kinds(k);
        return false;
    }
    for (int b = 0; b < k->nbones; b++) {
        snprintf(k->names[b], 32, "wt%d", b);
        for (int q = 0; q < 12; q++)
            k->ib[b][q] = q == 0 || q == 5 || q == 10 ? 1.0f : 0.0f;
    }
    k->binds = wt_rig_binds(name, k->ib, k->nbones);
    for (int l = 0; l < 2; l++) {
        RawPart * rp = calloc(RAW_MAX, sizeof(RawPart));
        int n = rp ? read_raw(name, l, rp, RAW_MAX) : 0;
        k->nparts[l] = n;
        for (int i = 0; i < n; i++) {
            k->tc[l][i] = rp[i].tc;
            k->kinds[l][i] = malloc((size_t)rp[i].tc + 1);
            if (k->kinds[l][i]) {
                // what World Tour says it is: by the bones alone a jacket's hem was the trousers', and a mane's ends the
                // shirt's they hang over (another's hair came along with his vest)
                int is = rp[i].mend >> 8;
                wt_part_kinds(rp[i].v, rp[i].vc, rp[i].idx, rp[i].tc, k->kinds[l][i]);
                if (is >= 1 && is <= ROCK_KINDS)
                    memset(k->kinds[l][i], is - 1, (size_t)rp[i].tc);
                else if (rp[i].mat.kind == 3)       // (a talent's own hair, all one with them)
                    for (int t = 0; t < rp[i].tc; t++)
                        if (k->kinds[l][i][t] != ROCK_HEAD)
                            k->kinds[l][i][t] = ROCK_HAIR;
            }
            free(rp[i].v);
            free(rp[i].idx);
        }
        free(rp);
    }
    return k->nparts[0] > 0;
}

static bool read_kinds(const char * name, Kinds * k)
{
    memset(k, 0, sizeof(*k));
    char path[512];
    long size = 0;
    snprintf(path, sizeof(path), "%sband3d/%s.b3k", plat_asset_dir(), name);
    uint8_t * d = read_all(path, &size);
    if (!d)
        return wt_kinds(name, k);
    k->binds = true;
    bool ok = size >= 8 && memcmp(d, "B3K1", 4) == 0;
    long at = 8;
    if (ok) {
        memcpy(&k->nbones, d + 4, 4);
        ok = k->nbones > 0 && k->nbones <= 256 && at + (long)k->nbones * 80 <= size;
    }
    if (ok) {
        k->names = malloc((size_t)k->nbones * 32);
        k->ib = malloc((size_t)k->nbones * 48);
        ok = k->names && k->ib;
        for (int b = 0; ok && b < k->nbones; b++) {
            memcpy(k->names[b], d + at, 32);
            k->names[b][31] = 0;
            memcpy(k->ib[b], d + at + 32, 48);
            at += 80;
        }
    }
    for (int l = 0; l < 2 && ok; l++) {
        int32_t n = 0;
        ok = at + 4 <= size;
        if (ok)
            memcpy(&n, d + at, 4);
        at += 4;
        ok = ok && n >= 0 && n <= RAW_MAX;
        k->nparts[l] = ok ? n : 0;
        for (int i = 0; ok && i < n; i++) {
            int32_t tc = 0;
            ok = at + 4 <= size;
            if (ok)
                memcpy(&tc, d + at, 4);
            at += 4;
            ok = ok && tc >= 0 && at + tc <= size;
            if (ok) {
                k->tc[l][i] = tc;
                k->kinds[l][i] = malloc((size_t)tc + 1);
                ok = k->kinds[l][i] != NULL;
                if (ok)
                    memcpy(k->kinds[l][i], d + at, (size_t)tc);
                at += tc;
            }
        }
    }
    free(d);
    if (!ok)
        free_kinds(k);
    return ok;
}

bool band3d_has_kinds(const char * name)
{
    char path[800];
    snprintf(path, sizeof(path), "%sband3d/%s.b3k", plat_asset_dir(), name);
    FILE * f = open_asset(path, "rb");
    if (f) {
        fclose(f);
        return true;
    }
    if (!disc_band_dir())
        return false;
    // World Tour's rockers: their kinds come from their own parts (wt_kinds)
    snprintf(path, sizeof(path), "%s%s.b3d", disc_band_dir(), name);
    return bakefs_there(path);
}


static int read_raw(const char * name, int lod, RawPart * out, int max)
{
    char path[512];
    long size = 0;
    model_dirs(name);                   // (World Tour's rockers: the disc's folder)
    snprintf(path, sizeof(path), lod ? "%sfar/%s.b3d" : "%s%s.b3d", model_dir, name);
    uint8_t * d = read_body(path, name, &size);
    if (!d)
        return 0;
    int32_t np = 0;
    long at;
    if (!lod && size >= 32 && memcmp(d, "B3D2", 4) == 0) {
        memcpy(&np, d + 4, 4);
        at = 32;
    } else if (lod && size >= 8 && memcmp(d, "B3F1", 4) == 0) {
        memcpy(&np, d + 4, 4);
        at = 8;
    } else
        np = 0, at = 0;
    int n = 0;
    for (int i = 0; i < np && n < max; i++) {
        if (at + 44 > size)
            break;
        RawPart * p = &out[n];
        memset(p, 0, sizeof(*p));
        memcpy(p->tex, d + at, 32);
        snprintf(p->dir, sizeof(p->dir), "%s", model_tex);
        int32_t c[3];
        memcpy(c, d + at + 32, 12);
        at += 44;
        if (!strncmp(p->tex, "wt_", 3))
            p->mend = mat_find(name, i, lod ? 0 : c[0] - (c[2] >> 8), &p->mat);
        size_t vb = (size_t)c[0] * sizeof(B3Vert), ib = (size_t)c[1] * 6;
        if (c[0] <= 0 || c[0] > 65535 || c[1] <= 0 || at + (long)(vb + ib) > size)
            break;
        p->vc = c[0];
        p->tc = c[1];
        p->wraps = (c[2] & 255) != 0;
        p->v = malloc(vb);
        p->idx = malloc(ib);
        if (!p->v || !p->idx) {
            free(p->v);
            free(p->idx);
            break;
        }
        memcpy(p->v, d + at, vb);
        memcpy(p->idx, d + at + vb, ib);
        at += (long)(vb + ib);
        for (int k = 0; k < p->tc * 3; k++)
            if (p->idx[k] >= p->vc)
                p->idx[k] = 0;
        n++;
    }
    free(d);
    return n;
}

// 3 x 4 affine matrices (rows): a's inverse, a times b
static void aff_inv(const float a[12], float o[12])
{
    float d = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]);
    float id = fabsf(d) > 1e-12f ? 1 / d : 0;
    o[0] = (a[5] * a[10] - a[6] * a[9]) * id;
    o[1] = (a[2] * a[9] - a[1] * a[10]) * id;
    o[2] = (a[1] * a[6] - a[2] * a[5]) * id;
    o[4] = (a[6] * a[8] - a[4] * a[10]) * id;
    o[5] = (a[0] * a[10] - a[2] * a[8]) * id;
    o[6] = (a[2] * a[4] - a[0] * a[6]) * id;
    o[8] = (a[4] * a[9] - a[5] * a[8]) * id;
    o[9] = (a[1] * a[8] - a[0] * a[9]) * id;
    o[10] = (a[0] * a[5] - a[1] * a[4]) * id;
    for (int r = 0; r < 3; r++)
        o[r * 4 + 3] = -(o[r * 4] * a[3] + o[r * 4 + 1] * a[7] + o[r * 4 + 2] * a[11]);
}

static void aff_mul(const float a[12], const float b[12], float o[12])
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0);
}

// a part's picture: the stretch of its texture its triangles use, on a canvas a power of two each way (for mipmaps),
// in the kind's colours; its texture places moved onto it. Its texture whole when it wraps
// (part: which of its triangles are opaque all over, once its texture places are the canvas's)
static Tex * look_texture(const RawPart * rp, B3Part * part, int kind, const int col[ROCK_KINDS], bool mip,
                          uint8_t ** px_cache, int * cw, int * ch)
{
    B3Vert * v = part->v;
    const int vc = part->vc;
    char path[512];
    if (!*px_cache) {
        snprintf(path, sizeof(path), "%s%s.png", rp->dir[0] ? rp->dir : model_tex, rp->tex);
        *px_cache = gfx_load_pixels(path, cw, ch);
        if (!*px_cache)
            return NULL;
        if (rp->mend & 255) {
            mat_mend(rp->mend);
            gfx_mend(*px_cache, *cw, *ch);
            mat_mend(0);
        }
    }
    int W = *cw, H = *ch, x0 = 0, y0 = 0, x1 = W, y1 = H;
    if (!rp->wraps) {
        float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (int k = 0; k < vc; k++) {
            u0 = fminf(u0, v[k].uv[0]);
            u1 = fmaxf(u1, v[k].uv[0]);
            v0 = fminf(v0, v[k].uv[1]);
            v1 = fmaxf(v1, v[k].uv[1]);
        }
        x0 = (int)floorf(u0 * W) - 4;
        y0 = (int)floorf(v0 * H) - 4;
        x1 = (int)ceilf(u1 * W) + 4;
        y1 = (int)ceilf(v1 * H) + 4;
        x0 = x0 < 0 ? 0 : x0;
        y0 = y0 < 0 ? 0 : y0;
        x1 = x1 > W ? W : x1;
        y1 = y1 > H ? H : y1;
        if (x1 <= x0 || y1 <= y0)
            x0 = y0 = 0, x1 = W, y1 = H;
    }
    int w = x1 - x0, h = y1 - y0, pw = 4, ph = 4;
    while (pw < w)
        pw *= 2;
    while (ph < h)
        ph *= 2;
    if (rp->wraps)
        pw = w, ph = h;
    uint8_t * out = calloc((size_t)pw * ph, 4);
    if (!out)
        return NULL;
    for (int y = 0; y < h; y++)
        memcpy(out + ((size_t)y * pw) * 4, *px_cache + ((size_t)(y0 + y) * W + x0) * 4, (size_t)w * 4);
    if (!rp->wraps)
        for (int y = 0; y < ph; y++)        // the canvas past the stretch: its edge carried on (a mipmap blends into it)
            for (int x = 0; x < pw; x++)
                if (x >= w || y >= h)
                    memcpy(out + ((size_t)y * pw + x) * 4, out + ((size_t)(y < h ? y : h - 1) * pw + (x < w ? x : w - 1)) * 4, 4);
    // the colours: the clothes' (or the gloves', the instrument's), the hair's dye, and the skin's tone (everyone's
    // skin, the bare arms in a top's texture too: not the hair's nor the instrument's)
    if (kind == ROCK_HAIR)
        gfx_recolour(out, pw, ph, RECOLOUR_HAIR, col[ROCK_HAIR]);
    else if (kind != ROCK_HEAD)
        gfx_recolour(out, pw, ph, RECOLOUR_CLOTHES, col[kind]);
    if (kind != ROCK_HAIR && kind != ROCK_INST)
        gfx_recolour(out, pw, ph, RECOLOUR_SKIN, col[ROCK_HEAD]);
    Tex * t = tex_rgba(out, pw, ph, (mip ? TEX_MIPMAP : 0) | (rp->wraps ? TEX_REPEAT : 0));
    if (!rp->wraps)
        for (int k = 0; k < vc; k++) {
            v[k].uv[0] = (v[k].uv[0] * W - x0) / pw;
            v[k].uv[1] = (v[k].uv[1] * H - y0) / ph;
        }
    int mw = 0, mh = 0;
    uint8_t * mask = gfx_alpha_mask(out, pw, ph, &mw, &mh);
    soft_triangles(part, mask, mw, mh, pw, ph);
    free(mask);
    free(out);
    return t;
}

Band3D * band3d_load_look(const char * moves, const char part[ROCK_KINDS][16], const int col[ROCK_KINDS])
{
    Band3D * m = band3d_load(moves, 0);
    Kinds base;
    if (!m || !read_kinds(moves, &base))
        return m;                       // (art from before the parts were known: their own look)
    // each kind's source, checked before anything's made: one that can't be read, or is another kind of skeleton (the
    // game's own band's under World Tour's), gives way to the moves' own part. Left out, that kind had no triangles
    // at all - a rocker with no top or no trousers
    char use[ROCK_KINDS][16];
    for (int k = 0; k < ROCK_KINDS; k++) {
        snprintf(use[k], sizeof(use[k]), "%s", part[k]);
        if (!use[k][0] || !strcmp(use[k], moves))
            continue;
        Kinds t;
        bool ok = band3d_has_kinds(use[k]) && read_kinds(use[k], &t);
        if (ok) {
            int same = 0;
            for (int b = 0; b < t.nbones; b++)
                for (int c = 0; c < base.nbones; c++)
                    if (!strcmp(t.names[b], base.names[c])) {
                        same++;
                        break;
                    }
            ok = same >= t.nbones / 2 && t.nparts[0] > 0;
            free_kinds(&t);
        }
        if (!ok) {
            plat_log("rocker: %s's parts don't fit %s: its own %d instead", use[k], moves, k);
            use[k][0] = 0;
        }
    }
    part = (const char (*)[16])use;
    for (int lod = 0; lod < 2; lod++) {
        B3Mesh out = {0};
        out.parts = calloc(ROCK_KINDS * RAW_MAX, sizeof(B3Part));
        bool any = false;
        // each source once, for all the kinds it gives
        for (int k0 = 0; k0 < ROCK_KINDS && out.parts; k0++) {
            const char * src = part[k0][0] && band3d_has_kinds(part[k0]) ? part[k0] : moves;
            bool done_before = false;
            for (int j = 0; j < k0 && !done_before; j++)
                done_before = !strcmp(part[j][0] && band3d_has_kinds(part[j]) ? part[j] : moves, src);
            if (done_before)
                continue;
            Kinds sk;
            if (!read_kinds(src, &sk))
                continue;
            RawPart * rp = calloc(RAW_MAX, sizeof(RawPart));
            int n = rp ? read_raw(src, lod, rp, RAW_MAX) : 0;
            // its bones as this body's (by name), and what moves a part of its onto this body's bones (the identity
            // between two of the same build)
            int map[256];
            static float R[256][12];
            bool fit[256];
            int named = 0;
            // (both binds known, or neither part moved: a World Tour rocker without a rig is taken as the same build)
            bool binds = sk.binds && base.binds;
            for (int b = 0; b < sk.nbones; b++) {
                map[b] = b < base.nbones && !strcmp(sk.names[b], base.names[b]) ? b : -1;
                for (int c = 0; c < base.nbones && map[b] < 0; c++)
                    if (!strcmp(sk.names[b], base.names[c]))
                        map[b] = c;
                named += map[b] >= 0;
                if (map[b] < 0 || map[b] >= m->nbones)
                    map[b] = 0;
                float bind[12];
                aff_inv(base.ib[map[b]], bind);
                aff_mul(bind, sk.ib[b], R[b]);
                if (!binds)
                    for (int q = 0; q < 12; q++)
                        R[b][q] = q == 0 || q == 5 || q == 10 ? 1.0f : 0.0f;
                fit[b] = false;
                for (int q = 0; q < 12; q++)
                    fit[b] |= fabsf(R[b][q] - (q == 0 || q == 5 || q == 10 ? 1.0f : 0.0f)) > 1e-4f;
            }
            (void)named;
            bool foreign = strcmp(src, moves) != 0, wt_skel = !strncmp(base.names[0], "wt", 2);
            for (int pi = 0; pi < n && pi < sk.nparts[lod]; pi++) {
                RawPart * p = &rp[pi];
                uint8_t * px = NULL;
                int pw = 0, ph = 0;
                if (sk.tc[lod][pi] != p->tc)
                    continue;           // (a part file and its kinds from different bakes)
                for (int kind = k0; kind < ROCK_KINDS; kind++) {
                    const char * ks = part[kind][0] && band3d_has_kinds(part[kind]) ? part[kind] : moves;
                    if (strcmp(ks, src))
                        continue;
                    // this kind's triangles, their vertices gathered
                    int tc = 0;
                    for (int t = 0; t < p->tc; t++)
                        tc += sk.kinds[lod][pi][t] == kind;
                    if (!tc)
                        continue;
                    int * remap = malloc(sizeof(int) * (size_t)p->vc);
                    B3Part * q = &out.parts[out.nparts];
                    q->idx = malloc((size_t)tc * 6);
                    q->v = malloc(sizeof(B3Vert) * (size_t)p->vc);
                    if (!remap || !q->idx || !q->v) {
                        free(remap);
                        free(q->idx);
                        free(q->v);
                        memset(q, 0, sizeof(*q));
                        continue;
                    }
                    for (int i = 0; i < p->vc; i++)
                        remap[i] = -1;
                    int vc = 0, ti = 0;
                    for (int t = 0; t < p->tc; t++) {
                        if (sk.kinds[lod][pi][t] != kind)
                            continue;
                        for (int c = 0; c < 3; c++) {
                            int i = p->idx[t * 3 + c];
                            if (remap[i] < 0) {
                                B3Vert vv = p->v[i];
                                float pos[3] = {0, 0, 0}, nrm[3] = {0, 0, 0}, wt = 0;
                                bool moved = false;
                                for (int jj = 0; jj < 3; jj++) {      // (World Tour's third weight too)
                                    int b = vv.j[jj] < sk.nbones ? vv.j[jj] : 0;
                                    // another rocker's hair on World Tour's skeleton: held by the head. Each one's
                                    // hair chains (95-103) are their own, and swung by this body's they stretched
                                    // off over the stage
                                    if (wt_skel && foreign && b >= 95 && b <= 111) {
                                        // (and the chest's and the skirt's and coat's tails, 104-111: on their parents)
                                        static const uint8_t tail_parent[8] = {4, 4, 1, 1, 18, 15, 18, 15};
                                        b = b <= 103 ? 6 : tail_parent[b - 104];
                                    }
                                    float w = vv.w[jj] / 255.0f;
                                    moved |= fit[b] && w > 0;
                                    const float * A = R[b];
                                    for (int r = 0; r < 3; r++) {
                                        pos[r] += w * (A[r * 4] * vv.p[0] + A[r * 4 + 1] * vv.p[1] + A[r * 4 + 2] * vv.p[2] + A[r * 4 + 3]);
                                        nrm[r] += w * (A[r * 4] * vv.n[0] + A[r * 4 + 1] * vv.n[1] + A[r * 4 + 2] * vv.n[2]);
                                    }
                                    wt += w;
                                    vv.j[jj] = (uint8_t)map[b];
                                }
                                if (moved && wt > 0.01f) {
                                    float nl = sqrtf(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                                    for (int r = 0; r < 3; r++) {
                                        vv.p[r] = pos[r] / wt;
                                        vv.n[r] = nl > 1e-6f ? nrm[r] / nl : vv.n[r];
                                    }
                                }
                                if (kind != ROCK_HAIR)
                                    vv.w[3] = 255;      // (a vertex's own alpha: the hair cards' ends only)
                                remap[i] = vc;
                                q->v[vc++] = vv;
                            }
                            q->idx[ti++] = (uint16_t)remap[i];
                        }
                    }
                    free(remap);
                    q->vc = vc;
                    q->tc = tc;
#ifndef __vita__
                    if (lod == 0 && kind == ROCK_INST && p->tex[0]) {       // (by its picture as it comes: the places in it move)
                        char pic[700];
                        snprintf(pic, sizeof(pic), "%s%s.png", p->dir[0] ? p->dir : model_tex, p->tex);
                        metal_find(q, p->tex, pic);
                    }
#endif
                    q->tex = p->tex[0] ? look_texture(p, q, kind, col, lod == 0, &px, &pw, &ph) : NULL;
                    q->mat = p->mat;
                    mat_look(&q->mat, kind, col);
                    // World Tour's bare bodies under the clothes, as read_parts knows them (cover_skin, below)
                    size_t tl = strlen(p->tex);
                    q->skin = !strncmp(p->tex, "wt_", 3) && tl > 6 && (strstr(p->tex, "casey_00") || strstr(p->tex, "axel_00") || strstr(p->tex, "axel_01"));
                    q->skin_edge = q->skin && strstr(p->tex, "axel_01");
                    q->uv = malloc((size_t)vc * 8);
                    if (q->uv)
                        for (int i = 0; i < vc; i++) {
                            q->uv[i * 2] = q->v[i].uv[0];
                            q->uv[i * 2 + 1] = q->v[i].uv[1];
                        }
#ifndef __vita__
                    if (getenv("GHV_LOOKLOG"))
                        plat_log("look: lod %d kind %d from %s part %d (%s) %d tris, texture %s", lod, kind, src, pi, p->tex, tc,
                                 q->tex ? "ok" : "none");
#endif
                    out.total_v += vc;
                    out.nparts++;
                    any = true;
                }
                free(px);
            }
            for (int pi = 0; pi < n; pi++) {
                free(rp[pi].v);
                free(rp[pi].idx);
            }
            free(rp);
            free_kinds(&sk);
        }
        if (any) {
            free_mesh(&m->lod[lod]);
            m->lod[lod] = out;
            // (the skin under somebody else's trousers came through them)
            cover_skin(&m->lod[lod]), soft_settle(&m->lod[lod]);
            if (lod == 0)
                strings_join(&m->lod[0]);
        } else {
            free(out.parts);
            if (lod == 1)
                free_mesh(&m->lod[1]);  // (no far body of these parts: the whole one always)
        }
    }
    // (one skin on all of them: the arms that come with a top were in its owner's)
    {
        PartMat skin = {0};
        const char * hs = part[ROCK_HEAD][0] && band3d_has_kinds(part[ROCK_HEAD]) ? part[ROCK_HEAD] : moves;
        for (int i = 0; i < 24 && skin.kind != 2; i++)
            mat_find(hs, i, 0, &skin);
        mat_look(&skin, ROCK_HEAD, col);
        for (int l = 0; l < 2 && skin.kind == 2; l++)
            for (int i = 0; i < m->lod[l].nparts; i++)
                if (m->lod[l].parts[i].mat.kind == 2)
                    m->lod[l].parts[i].mat = skin;
    }
    free_kinds(&base);
    snprintf(m->name, sizeof(m->name), "rocker");
#ifndef __vita__
    char own[40];
    snprintf(own, sizeof(own), "%s %s", part[ROCK_INST], part[ROCK_TOP]);
    strap_make(m, own);
#if !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    round_parts(&m->lod[0], m->name);       // (after the strap: what's under that stays as it is)
#endif
    ao_make(m);
#endif
    return m;
}

bool band3d_has_hands(const Band3D * m)
{
    return m && m->lbones > 0 && m->layer[0];
}

void band3d_free(Band3D * m)
{
    if (!m)
        return;
    band3d_release(m);
#ifdef GPU_SKIN
    if (gpu_first == m)
        gpu_first = NULL;
#endif
    free(m->live_buf[0]);
    free(m->live_buf[1]);
    free(m->ine);
    free(m->hug);
    free(m->strap);
    free_mesh(&m->lod[0]);
    free_mesh(&m->lod[1]);
    if (m->mats_own) {
        free(m->mats);
        m->mats = m->mats_own;
    }
    if (m->layer_own) {
        free(m->layer[0]);
        m->layer[0] = m->layer_own;
        m->lg = m->lg_own;
    }
    free(m->mats);
    free(m->alt);
    free(m->lbone);
    free(m->layer[0]);
    free(m->layer[1]);
    free(m->fing);
    free(m->fing_pose);
    free(m->face_own);
    for (int i = 0; i < 2; i++) {
        free(m->pose[i]);
        free(m->col[i]);
    }
    pose_stream_free(m);
#ifdef GPU_SKIN
    gpu_free(m);
#endif
    free(m);
}

int band3d_frames(const Band3D * m, bool alt)
{
    // (the wilder loop is in 16 steps: never with a song's own loop, whatever its length - its steps aren't shared)
    return !m ? 0 : alt ? (m->mats_own ? 0 : m->alt_frames) : m->nframes;
}

int band3d_sing_bars(const Band3D * m)
{
    return m && m->nframes > 64 && (m->nframes - 64) % 32 == 0 ? 1 + (m->nframes - 64) / 32 : 1;
}

int band3d_steps(const Band3D * m)
{
    return m && m->nframes >= 64 && (m->nframes - 16) % 3 == 0 ? (m->nframes - 16) / 3 : 16;
}

static const float * frame_mats(const Band3D * m, const Band3DDraw * d, bool alt, int f)
{
    if (f == BAND3D_LIVE && d->live)
        return d->live;
    if (alt && m->alt && m->alt_frames > 0) {
        f = f < 0 ? 0 : f >= m->alt_frames ? m->alt_frames - 1 : f;
        return m->alt + (size_t)f * m->nbones * 12;
    }
    if (!m->mats || m->nframes <= 0)
        return d->live;                 // (none: whatever the live pose is, or NULL)
    f = f < 0 ? 0 : f >= m->nframes ? m->nframes - 1 : f;
    return m->mats + (size_t)f * m->nbones * 12;
}

// where the head (0), the chest (1) or the pelvis (2) is in the pose asked for: the model's own space (metres, y up
// from the feet, x to the audience's right when it faces them, z toward the audience)
static bool band_flip(void);

// What the floor's lock has shifted the whole body by, as it's drawn (the stage's axes, unturned). The cameras aimed at,
// and the lens kept clear of, where the frames had them, and a planted foot has them up to half a metre from there: a
// close shot of a hand without the hand, a singer's face on the picture's edge
static const float * kept_bone(const Band3D * m, const Band3DDraw * d, int b);
static void lock_shift(const Band3D * m, const Band3DDraw * d, float o[3])
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOAIMLOCK") != NULL;      // tests: as it was
#else
    const int off = 0;
#endif
    const bool on = d->footlock && !off;
    if (on && kept_bone(m, d, 1)) {
        const float * k = m->kept_ls[m->front];
        o[0] = band_flip() ? -k[0] : k[0], o[1] = k[1], o[2] = -k[2];
        return;
    }
    o[0] = !on ? 0 : band_flip() ? -m->fl_off[0] : m->fl_off[0];
    o[1] = on ? m->fl_dy : 0;
    o[2] = on ? -m->fl_off[2] : 0;
}

static void gtr_geom(Band3D * m);
static void bcen_init(Band3D * m);

static const int8_t KEPT[4] = {112, 10, 14, 1};         // (the guitar's body, both palms, the hips; then the lens's three anchors)
static const float * kept_bone(const Band3D * m, const Band3DDraw * d, int b)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOKEPT") != NULL;     // tests: from wherever the poser's got to, as before
    if (off)
        return NULL;
#endif
    if (!m->kept_ok[m->front] || fabs(d->stamp - m->kept_t[m->front]) > 0.1)
        return NULL;
    for (int i = 0; i < 7; i++)
        if (b == (i < 4 ? KEPT[i] : m->anchor_bone[i - 4]))
            return m->kept[m->front][i];
    return NULL;
}

// a bone where it is now: as they were drawn a frame ago, or for whoever's been out of the picture a while, as what they're doing has it. (Their hands and their
// guitar were left where they were last seen, seconds ago: a cut to them looked there for a frame, a metre off)
static bool bone_now(const Band3D * m, const Band3DDraw * d, int b, float o[12])
{
    if (b < 0 || b >= m->nbones)
        return false;
    const float * k_ = kept_bone(m, d, b);
    if (k_) {
        memcpy(o, k_, 12 * sizeof(float));
        return true;
    }
    if (m->have_prev && fabs(d->stamp - m->prev_t) < 0.1) {
        memcpy(o, m->prev[b], 12 * sizeof(float));
        return true;
    }
    if ((!m->mats || m->nframes <= 0) && !(d->live && (d->fa == BAND3D_LIVE || d->fb == BAND3D_LIVE)))
        return false;
    const float * A = frame_mats(m, d, d->alt_a, d->fa), * B = frame_mats(m, d, d->alt_b, d->fb);
    if (!A || !B)
        return false;
    const float wb = d->wb < 0 ? 0 : d->wb > 1 ? 1 : d->wb;
    for (int k = 0; k < 12; k++)
        o[k] = A[b * 12 + k] * (1 - wb) + B[b * 12 + k] * wb;
    return true;
}

bool band3d_guitar(const Band3D * model, const Band3DDraw * d, float body[3], float nut[3], float front[3])
{
    Band3D * m = (Band3D *)model;           // (its instrument's measured the first time it's asked for)
    float P[12];
    if (!m || !d || m->nbones != 128 || !bone_now(m, d, GUITAR_BODY, P))
        return false;
    if (!m->gtr_ok)
        gtr_geom(m);
    if (m->gtr_ok <= 0)
        return false;
    float ls[3];
    lock_shift(m, d, ls);
    const float fx = band_flip() ? -1 : 1, len = m->gtr_t1 - m->gtr_t0;
    const float t[2] = {m->gtr_t0 + 0.24f * len, m->gtr_nut > 0 ? m->gtr_nut : m->gtr_t0 + 0.8f * len};
    for (int k = 0; k < 2; k++) {
        float q[3], o[3];
        for (int c = 0; c < 3; c++)
            q[c] = m->gtr_c[c] + m->gtr_u[c] * t[k];
        for (int r = 0; r < 3; r++)
            o[r] = P[r * 4] * q[0] + P[r * 4 + 1] * q[1] + P[r * 4 + 2] * q[2] + P[r * 4 + 3];
        float * to = k ? nut : body;
        to[0] = fx * o[0] + ls[0], to[1] = o[1] + ls[1], to[2] = -o[2] + ls[2];
    }
    for (int r = 0; r < 3; r++)
        front[r] = P[r * 4] * m->gtr_n[0] + P[r * 4 + 1] * m->gtr_n[1] + P[r * 4 + 2] * m->gtr_n[2];
    front[0] *= fx, front[2] = -front[2];
    return true;
}

void band3d_anchor(const Band3D * m, const Band3DDraw * d, int which, float out[3])
{
    float ls[3] = {0, 0, 0};
    if (m && d)
        lock_shift(m, d, ls);
    if ((which == 3 || which == 4) && m && m->nbones > 128) {
        // the drummer's: between his snare and his hi-hat, and between his toms and his ride (the kit stands where it stands)
        static const float at[2][3] = {{-0.47f, 0.86f, -0.42f}, {0.12f, 0.90f, -0.58f}};
        out[0] = band_flip() ? -at[which - 3][0] : at[which - 3][0], out[1] = at[which - 3][1], out[2] = -at[which - 3][2];
        return;
    }
    if (which == 3 || which == 4) {     // the fret hand's palm, as last posed (0, 0, 0: not yet, or no guitar), or the other
        const float * h = which == 3 ? m->palm_now : m->strum_now;
        const bool has = h[0] != 0 || h[1] != 0 || h[2] != 0;
        float P[12];
        if (has && d && m->bcen_ok && (kept_bone(m, d, which == 3 ? 10 : 14) || !(m->have_prev && fabs(d->stamp - m->prev_t) < 0.1)) && bone_now(m, d, which == 3 ? 10 : 14, P)) {
            const float * q = m->bcen[which == 3 ? 10 : 14];
            for (int r = 0; r < 3; r++)
                out[r] = P[r * 4] * q[0] + P[r * 4 + 1] * q[1] + P[r * 4 + 2] * q[2] + P[r * 4 + 3];
            out[0] = (band_flip() ? -out[0] : out[0]) + ls[0], out[1] += ls[1], out[2] = -out[2] + ls[2];
            return;
        }
        for (int c = 0; c < 3; c++)
            out[c] = has ? h[c] + ls[c] : 0;
        return;
    }
    which = which < 0 ? 0 : which > 2 ? 2 : which;
    // (a model with no frames, or its matrices not there: no place to give - it crashed the game in a song)
    if (!m || !d || m->nbones <= 0 || ((!m->mats || m->nframes <= 0) && !(d->live && (d->fa == BAND3D_LIVE || d->fb == BAND3D_LIVE)))) {
        out[0] = out[1] = out[2] = 0;
        return;
    }
    int b = m->anchor_bone[which];
    b = b < 0 || b >= m->nbones ? 0 : b;
    if ((kept_bone(m, d, b) || (m->have_prev && fabs(d->stamp - m->prev_t) < 0.1)) && !(m->nbones > 256)) {
        // as they were drawn a frame ago: on the way from one loop to the next the frames are already somewhere else
        const float * P = kept_bone(m, d, b), * a = m->anchor_at[which];
        P = P ? P : m->prev[b];
        for (int r = 0; r < 3; r++)
            out[r] = P[r * 4] * a[0] + P[r * 4 + 1] * a[1] + P[r * 4 + 2] * a[2] + P[r * 4 + 3];
        out[0] = (band_flip() ? -out[0] : out[0]) + ls[0];
        out[1] += ls[1];
        out[2] = -out[2] + ls[2];
        return;
    }
    const float * A = frame_mats(m, d, d->alt_a, d->fa), * B = frame_mats(m, d, d->alt_b, d->fb);
    if (!A || !B) {
        out[0] = out[1] = out[2] = 0;
        return;
    }
    A += b * 12, B += b * 12;
    float wb = d->wb < 0 ? 0 : d->wb > 1 ? 1 : d->wb, wa = 1 - wb;
    const float * p = m->anchor_at[which];
    float v[3];
    for (int r = 0; r < 3; r++)
        v[r] = (A[r * 4] * wa + B[r * 4] * wb) * p[0] + (A[r * 4 + 1] * wa + B[r * 4 + 1] * wb) * p[1] +
               (A[r * 4 + 2] * wa + B[r * 4 + 2] * wb) * p[2] + A[r * 4 + 3] * wa + B[r * 4 + 3] * wb;
    // (the stage's frame from the model's: x turned too, as camera() draws it)
    out[0] = (band_flip() ? -v[0] : v[0]) + ls[0];
    out[1] = v[1] + ls[1];
    out[2] = -v[2] + ls[2];
}

// The camera. The model (facing -z) on the stage (x to the audience's right, y up, z toward the audience), turned by
// yaw and stood at pos; the camera's orbit and pitch about the target; then the lens: w = 1 - z / dist, so what's
// nearer is bigger, the target landing on (cx, cy) at ppm pixels a metre; the depth as gfx_2d's ortho has it (the
// nearer, the smaller). CW: model to the camera's axes (x right, y up, z toward it); model: false for things given in
// the stage's own axes (the floor)
#define FAR_PPM 160.0f     // pixels a metre (960-wide screen) past which the near body is drawn
static float near_clip = 0.6f;     // (a lens inside the drum kit sees past the shells, as World Tour's does)

void band3d_near(float m)
{
    near_clip = m > 0.05f ? m : 0.05f;
}

float band3d_near_now(void)
{
    return near_clip;
}

static bool band_flip(void)
{
#ifdef __vita__
    return true;                // (it was left mirrored here alone: left-handed guitarists on the Vita)
#else
    // World Tour's models drawn as they are, right-handed: the model's frame to the stage's was a mirror (z alone
    // turned), so every guitarist played left-handed and the kick drum's EVANS read backwards. x turned as well now
    // (GHV_BANDOLD: as before, tests)
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_BANDOLD") == NULL;
    return v;
#endif
}

// an angle's sine and cosine, the last few kept: everything drawn through a camera worked the same three or four out again, 350 times a
// frame. (Several threads: an entry half written by another isn't taken, its check is wrong)
static void turn_sc(float a, float * s, float * c)
{
    static struct {
        uint32_t a, s, c, x;
    } kept[16];
    uint32_t ba, bs, bc;
    memcpy(&ba, &a, 4);
    const unsigned i = (ba ^ ba >> 7 ^ ba >> 14 ^ ba >> 21) & 15;
    bs = __atomic_load_n(&kept[i].s, __ATOMIC_RELAXED), bc = __atomic_load_n(&kept[i].c, __ATOMIC_RELAXED);
    if (__atomic_load_n(&kept[i].a, __ATOMIC_RELAXED) == ba && __atomic_load_n(&kept[i].x, __ATOMIC_RELAXED) == (ba ^ bs * 3 ^ bc * 5 ^ 0x9e3779b9u)) {
        memcpy(s, &bs, 4), memcpy(c, &bc, 4);
        return;
    }
    *s = sinf(a), *c = cosf(a);
    memcpy(&bs, s, 4), memcpy(&bc, c, 4);
    __atomic_store_n(&kept[i].a, ba, __ATOMIC_RELAXED), __atomic_store_n(&kept[i].s, bs, __ATOMIC_RELAXED);
    __atomic_store_n(&kept[i].c, bc, __ATOMIC_RELAXED), __atomic_store_n(&kept[i].x, ba ^ bs * 3 ^ bc * 5 ^ 0x9e3779b9u, __ATOMIC_RELAXED);
}

static void camera(const Band3DDraw * d, bool model, float mv[16], float CW[3][3])
{
    float cy = 1, sy = 0, cp, sp, cc, sc;
    if (model)
        turn_sc(d->yaw, &sy, &cy);
    turn_sc(d->cam_pitch, &sp, &cp);
    turn_sc(d->cam_yaw, &sc, &cc);
    float fx = band_flip() ? -1 : 1;   // (the model across its own x too: drawn right-handed)
    const float W[3][3] = {{cy * fx, 0, sy}, {0, 1, 0}, {sy * fx, 0, -cy}}, I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    float C[3][3] = {{cc, 0, -sc}, {-sp * sc, cp, -sp * cc}, {cp * sc, sp, cp * cc}};
    if (d->cam_roll != 0) {
        // the picture's across and up turned about the line of sight
        float cr, sr;
        turn_sc(d->cam_roll, &sr, &cr);
        for (int c = 0; c < 3; c++) {
            float x = C[0][c], y = C[1][c];
            C[0][c] = cr * x + sr * y;
            C[1][c] = -sr * x + cr * y;
        }
    }
    const float (*M)[3] = model ? W : I;
    float T[3];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++)
            CW[r][c] = C[r][0] * M[0][c] + C[r][1] * M[1][c] + C[r][2] * M[2][c];
        T[r] = C[r][0] * d->pos[0] + C[r][1] * d->pos[1] + C[r][2] * d->pos[2];
    }
    // the depth: what's between 0.25 m and 400 m from the lens, as a perspective projection lays it out (the venue's far
    // walls and a guitar's head by the lens in the same buffer); gfx_2d's ortho turns the sign
    float k = d->ppm, D = d->cam_dist > 0.5f ? d->cam_dist : 0.5f, w0 = 1 - T[2] / D;
    const float zn = near_clip, zf = 400, za = (zf + zn) / (zf - zn), zb = 2 * zf * zn / (zf - zn);
    for (int c = 0; c < 3; c++) {
        mv[c * 4 + 0] = k * CW[0][c] - d->cx / D * CW[2][c];
        mv[c * 4 + 1] = -k * CW[1][c] - d->cy / D * CW[2][c];
        mv[c * 4 + 2] = za / D * CW[2][c];
        mv[c * 4 + 3] = -CW[2][c] / D;
    }
    mv[12] = k * T[0] + d->cx * w0;
    mv[13] = -k * T[1] + d->cy * w0;
    mv[14] = -za + zb / D + za / D * T[2];
    mv[15] = w0;
}

// the camera as a matrix: the stage's metres to the screen's pixels (times how far they are)
void band3d_cam_matrix(const Band3DDraw * cam, float mv[16])
{
    float CW[3][3];
    camera(cam, false, mv, CW);
}

// where a point of the stage lands on screen through the camera (cam->pos: the stage's origin from the target), and
// how many pixels a metre is there; false: behind the lens
bool band3d_screen(const Band3DDraw * cam, const float p[3], float * x, float * y, float * ppm)
{
    float mv[16], CW[3][3], o[4];
    camera(cam, false, mv, CW);
    for (int r = 0; r < 4; r++)
        o[r] = mv[12 + r] + mv[r] * p[0] + mv[4 + r] * p[1] + mv[8 + r] * p[2];
    if (o[3] < 0.02f)
        return false;
    *x = o[0] / o[3];
    *y = o[1] / o[3];
    *ppm = cam->ppm / o[3];
    return true;
}

// where a member's head (0), chest (1) or pelvis (2) was last posed, in the stage's axes from the camera's target (the
// drawing's d->pos and turn): every member drawn in one frame shares the target, so these can be compared. False: not
// posed yet
bool band3d_placed(const Band3D * m, const Band3DDraw * d, int which, float out[3])
{
    if (!m || !m->have_prev || which < 0 || which > 2)
        return false;
    int b = m->anchor_bone[which];
    if (b < 0 || b >= m->nbones)
        return false;
    const float * B = m->prev[b], * a = m->anchor_at[which];
    float p[3];
    for (int r = 0; r < 3; r++)
        p[r] = B[r * 4] * a[0] + B[r * 4 + 1] * a[1] + B[r * 4 + 2] * a[2] + B[r * 4 + 3];
    if (band_flip())
        p[0] = -p[0];           // (the stage's frame from the model's, as camera() draws it)
    float ls[3], cy = cosf(d->yaw), sy = sinf(d->yaw);
    lock_shift(m, d, ls);
    p[0] += ls[0], p[1] += ls[1], p[2] -= ls[2];
    out[0] = cy * p[0] + sy * p[2] + d->pos[0];
    out[1] = p[1] + d->pos[1];
    out[2] = sy * p[0] - cy * p[2] + d->pos[2];
    return true;
}

bool band3d_facing(const Band3D * m, const Band3DDraw * d, float * yaw)
{
    if (!m || !d || !m->have_prev || m->nbones < 2)
        return false;
    const float * H = kept_bone(m, d, 1);       // (the hips: forward is their -z)
    H = H ? H : m->prev[1];
    float x = band_flip() ? H[2] : -H[2], z = H[10];
    if (x * x + z * z < 1e-4f)
        return false;                           // (flat on their back)
    float cy = cosf(d->yaw), sy = sinf(d->yaw);
    *yaw = atan2f(cy * x - sy * z, sy * x + cy * z);
    return true;
}

// and which way they look: ahead of the head, on the stage
bool band3d_looking(const Band3D * m, const Band3DDraw * d, float way[3])
{
    if (!m || !d || !m->have_prev || m->anchor_bone[0] < 0 || m->anchor_bone[0] >= m->nbones)
        return false;
    const float * H = kept_bone(m, d, m->anchor_bone[0]);
    H = H ? H : m->prev[m->anchor_bone[0]];
    const float x = band_flip() ? H[2] : -H[2], y = -H[6], z = H[10], l = sqrtf(x * x + y * y + z * z), cy = cosf(d->yaw), sy = sinf(d->yaw);
    if (l < 1e-3f)
        return false;
    way[0] = (cy * x - sy * z) / l, way[1] = y / l, way[2] = (sy * x + cy * z) / l;
    return true;
}

// how far the lens is from the body as last posed (metres; 1e9: not posed yet): the head, neck and trunk taken as a
// capsule (head 0.16 m round, the trunk 0.22 m) along head -> chest -> pelvis. Below zero the lens is inside them (a
// close shot from where a moment, a lean or another band's camera put it: the picture was their insides - the head
// cut open and the skin under the clothes seen from within)
float band3d_lens_gap(const Band3D * m, const Band3DDraw * d)
{
    if (!m || !m->have_prev || m->nbones <= 0)
        return 1e9f;
    float mv[16], CW[3][3], q[3][3];
    camera(d, true, mv, CW);
    float T[3], D = d->cam_dist > 0.5f ? d->cam_dist : 0.5f;
    // the stage's origin from the camera, as camera() puts it: C pos (C's rows are CW's for the unturned model)
    {
        float cc = cosf(d->cam_yaw), sc = sinf(d->cam_yaw), cp = cosf(d->cam_pitch), sp = sinf(d->cam_pitch);
        const float C[3][3] = {{cc, 0, -sc}, {-sp * sc, cp, -sp * cc}, {cp * sc, sp, cp * cc}};
        for (int r = 0; r < 3; r++)
            T[r] = C[r][0] * d->pos[0] + C[r][1] * d->pos[1] + C[r][2] * d->pos[2];
        // (the roll turns x and y about the line of sight: no change to any distance from the lens)
    }
    const float ls[3] = {d->footlock ? m->fl_off[0] : 0, d->footlock ? m->fl_dy : 0, d->footlock ? m->fl_off[2] : 0};
    for (int w = 0; w < 3; w++) {
        int b = m->anchor_bone[w];
        if (b < 0 || b >= m->nbones)
            return 1e9f;
        const float * B = m->prev[b], * a = m->anchor_at[w];
        float p[3];
        for (int r = 0; r < 3; r++)
            p[r] = B[r * 4] * a[0] + B[r * 4 + 1] * a[1] + B[r * 4 + 2] * a[2] + B[r * 4 + 3] + ls[r];
        for (int r = 0; r < 3; r++)       // into the camera's axes, the lens at (0, 0, D)
            q[w][r] = CW[r][0] * p[0] + CW[r][1] * p[1] + CW[r][2] * p[2] + T[r] - (r == 2 ? D : 0);
    }
    float best = 1e9f;
    static const float rad[2] = {0.16f, 0.22f};
    for (int s = 0; s < 2; s++) {
        const float * A = q[s], * B = q[s + 1];
        float ab[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
        float t = l2 > 1e-8f ? -(A[0] * ab[0] + A[1] * ab[1] + A[2] * ab[2]) / l2 : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float c[3] = {A[0] + ab[0] * t, A[1] + ab[1] * t, A[2] + ab[2] * t};
        float g = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]) - rad[s];
        best = g < best ? g : best;
    }
    // and the head itself, a little round its anchor (the anchor's at the skull's middle; the face is in front of it)
    float h = sqrtf(q[0][0] * q[0][0] + q[0][1] * q[0][1] + q[0][2] * q[0][2]) - 0.17f;
    return h < best ? h : best;
}

// bones turned by ang about a joint and axis given at rest, carried to where the frame has the bone they're on (the
// jaw opening, the head nodding)
static void turn_bones(float (*M)[12], int on, const float at[6], const int32_t * bones, int n, float ang)
{
    const float * J = M[on];
    float p[3], a[3], al = 0;
    for (int r = 0; r < 3; r++) {
        p[r] = J[r * 4] * at[0] + J[r * 4 + 1] * at[1] + J[r * 4 + 2] * at[2] + J[r * 4 + 3];
        a[r] = J[r * 4] * at[3] + J[r * 4 + 1] * at[4] + J[r * 4 + 2] * at[5];
        al += a[r] * a[r];
    }
    al = sqrtf(al);
    if (al < 1e-6f)
        return;
    for (int r = 0; r < 3; r++)
        a[r] /= al;
    float c = cosf(ang), sn = sinf(ang), t = 1 - c;
    float R[3][3] = {{c + a[0] * a[0] * t, a[0] * a[1] * t - a[2] * sn, a[0] * a[2] * t + a[1] * sn},
                     {a[1] * a[0] * t + a[2] * sn, c + a[1] * a[1] * t, a[1] * a[2] * t - a[0] * sn},
                     {a[2] * a[0] * t - a[1] * sn, a[2] * a[1] * t + a[0] * sn, c + a[2] * a[2] * t}};
    for (int k = 0; k < n; k++) {
        float * o = M[bones[k]], q[12];
        for (int r = 0; r < 3; r++) {
            for (int cc = 0; cc < 4; cc++)
                q[r * 4 + cc] = R[r][0] * o[cc] + R[r][1] * o[4 + cc] + R[r][2] * o[8 + cc];
            q[r * 4 + 3] += p[r] - (R[r][0] * p[0] + R[r][1] * p[1] + R[r][2] * p[2]);
        }
        memcpy(o, q, sizeof(q));
    }
}

// ---- what they look at, and their face. World Tour's rig has two eyes that turn, brows, cheeks, lids and a mouth of twelve bones; its clips' face is a default
// one's (below: thrown away), and with none of it moving they played like masks, their heads drifting two degrees about nothing ("the band members seem kinda dead
// and lifeless they just move around and do their animations" - the user). The bones by number, as every one of them has them (GHV_FACEBONES prints them)
enum { FB_EYE = 64, FB_LID = 66, FB_CORNER = 68, FB_LOW_MID = 70, FB_UP_MID = 71, FB_BROW = 72, FB_BROW_MID = 74, FB_BROW_IN = 75, FB_CHEEK = 77, FB_CHEEK_UP = 79, FB_LID_LOW = 81,
       FB_LOW_CORNER = 83, FB_LOW = 85, FB_UP_CORNER = 87, FB_UP = 89, FB_NOSE = 91 };

// Their own face. World Tour makes each of its people of the same few heads: the bones of the face moved, turned and stretched by the sliders of its Create-a-Rocker, a different
// way for each. The models' own frames have that in them, the same in every one (the loops leave the face alone): what each bone is to the head's is the face
#define FACE_LO 63
#define FACE_N 30
static bool mat_inv(const float m[12], float o[12])
{
    const float c0 = m[5] * m[10] - m[6] * m[9], c1 = m[6] * m[8] - m[4] * m[10], c2 = m[4] * m[9] - m[5] * m[8], det = m[0] * c0 + m[1] * c1 + m[2] * c2;
    if (!(fabsf(det) > 1e-6f))
        return false;
    const float k = 1 / det;
    o[0] = c0 * k, o[1] = (m[2] * m[9] - m[1] * m[10]) * k, o[2] = (m[1] * m[6] - m[2] * m[5]) * k;
    o[4] = c1 * k, o[5] = (m[0] * m[10] - m[2] * m[8]) * k, o[6] = (m[2] * m[4] - m[0] * m[6]) * k;
    o[8] = c2 * k, o[9] = (m[1] * m[8] - m[0] * m[9]) * k, o[10] = (m[0] * m[5] - m[1] * m[4]) * k;
    for (int r = 0; r < 3; r++)
        o[r * 4 + 3] = -(o[r * 4] * m[3] + o[r * 4 + 1] * m[7] + o[r * 4 + 2] * m[11]);
    return true;
}

static void mat_mul34(const float D[12], const float t[12], float o[12])
{
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = D[r * 4] * t[c] + D[r * 4 + 1] * t[4 + c] + D[r * 4 + 2] * t[8 + c];
        o[r * 4 + 3] += D[r * 4 + 3];
    }
}

static void own_face_find(Band3D * m)
{
    float inv[12];
    if (!faced(m) || !m->nhead || !m->mats || m->nframes < 1 || !mat_inv(m->mats + m->head * 12, inv))
        return;
    float most = 0, F[FACE_N][12];
    for (int i = 0; i < FACE_N; i++) {
        mat_mul34(inv, m->mats + (FACE_LO + i) * 12, F[i]);
        for (int k = 0; k < 12; k++) {
            const float off = fabsf(F[i][k] - (k % 5 == 0));
            most = !(off <= most) ? off : most;
        }
    }
    if (!(most > 0.002f && most < 4))           // (a face as it's modelled: the head's own place does)
        return;
    if ((m->face_own = malloc(sizeof(F))) != NULL)
        memcpy(m->face_own, F, sizeof(F));
}

static void face_find(Band3D * m)
{
    int n[2] = {0, 0}, lips = 0;
    for (int i = 0; faced(m) && m->nhead && i < m->lod[0].nparts; i++)
        for (int v = 0; v < m->lod[0].parts[i].vc; v++) {
            if (ROUND_IN(&m->lod[0].parts[i], v))
                continue;
            const int b = m->lod[0].parts[i].v[v].j[0];
            n[0] += b == FB_EYE, n[1] += b == FB_EYE + 1, lips += b >= FB_LOW_CORNER && b < FB_NOSE;
        }
    m->face_ok = lips > 20, m->eyes_ok = n[0] > 10 && n[1] > 10 && m->nlid == 2;
}

// The inside of a mouth has little light in it, the less the further back. The back teeth took the key light like a nose does, and one side of them shone beside the dark of the
// throat: a fang in every singer's open mouth. What's behind the lips has its corners look down and back into the head instead, more so the deeper in it is: none of the lights
// is there, and no edge of it has a rim
static void mouth_dark(Band3D * m)
{
    if (!m->face_ok || !m->bcen_ok || !m->njaw)
        return;
    const float * cl = m->bcen[FB_CORNER], * cr = m->bcen[FB_CORNER + 1], * up = m->bcen[FB_UP_MID], * lo = m->bcen[FB_LOW_MID];
    const float cx = (cl[0] + cr[0]) / 2, half = fabsf(cl[0] - cr[0]) / 2, y0 = lo[1] - 0.025f, y1 = up[1] + 0.025f;
    if (half < 0.012f || half > 0.05f || y1 - y0 < 0.03f || y1 - y0 > 0.12f)
        return;
    enum { G = 20 };
    const float wide = half * 1.5f, sx = G / (2 * wide), sy = G / (y1 - y0);
    for (int l = 0; l < (int)(sizeof(m->lod) / sizeof(m->lod[0])); l++) {
        float front[G][G], lips = 1e9f;
        for (int i = 0; i < G * G; i++)
            front[i / G][i % G] = 1e9f;
        // (the first of the face there is at each place in front of it, and the lips' own front)
        for (int pass = 0; pass < 2; pass++)
            for (int pi = 0; pi < m->lod[l].nparts; pi++)
                for (int i = 0; i < m->lod[l].parts[pi].vc; i++) {
                    B3Vert * v = &m->lod[l].parts[pi].v[i];
                    const int b = v->j[0];
                    if (!(b == m->head || b == m->jaw || (b >= FACE_LO && b < FACE_LO + FACE_N)))
                        continue;
                    const float gx = (v->p[0] - cx + wide) * sx, gy = (v->p[1] - y0) * sy;
                    if (gx < 0 || gx >= G || gy < 0 || gy >= G)
                        continue;
                    const int x = (int)gx, y = (int)gy;
                    if (!pass) {
                        for (int r = y ? y - 1 : 0; r <= y + 1 && r < G; r++)
                            for (int c = x ? x - 1 : 0; c <= x + 1 && c < G; c++)
                                front[r][c] = fminf(front[r][c], v->p[2]);
                        if (fabsf(v->p[0] - cx) < half * 0.4f && b >= FACE_LO)
                            lips = fminf(lips, v->p[2]);
                        continue;
                    }
                    // (between the corners of the mouth only: past them the cheek itself goes back like that)
                    const float t = smooth01(v->p[2] - lips, 0.012f, 0.032f) * smooth01(v->p[2] - front[y][x], 0.005f, 0.010f) *
                                    (1 - smooth01(fabsf(v->p[0] - cx), half * 0.92f, half * 1.04f));
                    if (t <= 0 || lips > 1e8f)
                        continue;
                    static const float in[3] = {0, -0.6f, 0.8f};
                    float n[3];
                    for (int c = 0; c < 3; c++)
                        n[c] = v->n[c] * (1 - t) + in[c] * t;
                    if (unit3(n) > 1e-3f)
                        memcpy(v->n, n, sizeof(n));
                }
    }
}

// The back teeth. A row of World Tour's goes 55 mm into the head, and from the side the far one stood across the open mouth like a bar, or shone in the corner of it like a fang. Shut away with the mouth
// closed and in the dark of it open, nobody has any use for them: what's further in than the fourth tooth isn't drawn. A row is known by its shape: a piece of the mouth's own that starts behind the lips and
// goes back down both sides with nothing in the middle (the tongue and the palate have something there). The triangles stay in the list, of no size: whatever counts them counts the same
static void teeth_back(Band3D * m)
{
    static float deep = 0.018f, lipped = 0.5f;
#ifndef __vita__
    if (getenv("GHV_TEETH"))                    // tests: how far in the rows are drawn (1: all of them), how much under the lips
        sscanf(getenv("GHV_TEETH"), "%f %f", &deep, &lipped);
#endif
    if (!m->face_ok || !m->bcen_ok || !m->njaw)
        return;
    const float * cl = m->bcen[FB_CORNER], * cr = m->bcen[FB_CORNER + 1], * up = m->bcen[FB_UP_MID], * lo = m->bcen[FB_LOW_MID];
    const float cx = (cl[0] + cr[0]) / 2, half = fabsf(cl[0] - cr[0]) / 2, y0 = lo[1] - 0.03f, y1 = up[1] + 0.03f, lips = fminf(up[2], lo[2]);
    for (int pi = 0; pi < m->lod[0].nparts; pi++) {
        B3Part * p = &m->lod[0].parts[pi];
        int face = 0;
        for (int i = 0; i < p->vc; i++)
            face += p->v[i].j[0] == m->head || (p->v[i].j[0] >= FACE_LO && p->v[i].j[0] < FACE_LO + FACE_N);
        if (p->vc < 60 || p->vc > 1200 || face < p->vc * 9 / 10)
            continue;
        // (the pieces it's made of: corners joined by its triangles)
        uint16_t * of = malloc(sizeof(uint16_t) * p->vc);
        if (!of)
            return;
        for (int i = 0; i < p->vc; i++)
            of[i] = i;
        #define TOP(a) while (of[a] != a) a = of[a] = of[of[a]]
        for (int t = 0; t < p->tc; t++)
            for (int k = 1; k < 3; k++) {
                uint16_t a = p->idx[t * 3], b = p->idx[t * 3 + k];
                TOP(a);
                TOP(b);
                of[a > b ? a : b] = a > b ? b : a;
            }
        for (int i = 0; i < p->vc; i++) {
            uint16_t a = i;
            TOP(a);
            of[i] = a;
        }
        #undef TOP
        for (int r = 0; r < p->vc; r++) {
            if (of[r] != r)
                continue;
            float z0 = 1e9f, z1 = -1e9f, mid = -1e9f;
            int n = 0;
            bool in = true;
            for (int i = r; i < p->vc && in; i++) {
                if (of[i] != r)
                    continue;
                const float * q = p->v[i].p;
                in = q[1] >= y0 && q[1] <= y1 && fabsf(q[0] - cx) <= half * 1.7f && q[2] >= lips - 0.004f;
                n++, z0 = fminf(z0, q[2]), z1 = fmaxf(z1, q[2]);
                if (fabsf(q[0] - cx) < 0.006f)
                    mid = fmaxf(mid, q[2]);
            }
            if (!in || n < 30 || mid < z0 || mid > z0 + 0.018f || z1 < z0 + 0.03f)
                continue;
            // (and the front ones are under the lips: lit like a nose they were brighter than the face round them)
            for (int i = r; i < p->vc; i++) {
                static const float in[3] = {0, -0.6f, 0.8f};
                if (of[i] != r)
                    continue;
                float n_[3];
                for (int c = 0; c < 3; c++)
                    n_[c] = p->v[i].n[c] * (1 - lipped) + in[c] * lipped;
                if (unit3(n_) > 1e-3f)
                    memcpy(p->v[i].n, n_, sizeof(n_));
            }
            for (int t = 0; t < p->tc; t++) {
                uint16_t * x = p->idx + t * 3;
                if (of[x[0]] == r && p->v[x[0]].p[2] > z0 + deep && p->v[x[1]].p[2] > z0 + deep && p->v[x[2]].p[2] > z0 + deep)
                    x[1] = x[2] = x[0];
            }
        }
        free(of);
    }
}

static float ang_wrap(float a)
{
    while (a > 3.14159265f)
        a -= 6.2831853f;
    while (a < -3.14159265f)
        a += 6.2831853f;
    return a;
}

// a bone moved a little, in the face's own axes (its front is -z): out from its middle, up, back
static void face_by(const Band3D * m, float (*M)[12], int b, float side, float out, float up, float back)
{
    const float * R = M[m->head], d[3] = {side * out, up, back};
    for (int r = 0; r < 3; r++)
        M[b][r * 4 + 3] += R[r * 4] * d[0] + R[r * 4 + 1] * d[1] + R[r * 4 + 2] * d[2];
}

static void face_set(const Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    const float a = fmaxf(0, fminf(1, d->smile)), g = fmaxf(0, fminf(1, d->strain)), w = fmaxf(-0.6f, fminf(1, d->brow)), o = m->njaw ? fmaxf(0, fminf(1, (d->mouth - 0.25f) / 0.6f)) : 0;
    if (!m->face_ok || a + g + fabsf(w) + o < 0.02f)
        return;
    if (o > 0.02f) {
        // (a mouth sung wide open: the lip up off the teeth, its corners drawn in. The jaw alone dropped and the teeth stayed behind the lip)
        face_by(m, M, FB_UP_MID, 0, 0, 0.0042f * o, -0.0006f * o);
        for (int k = 0; k < 2; k++) {
            const float s = k ? 1 : -1;
            face_by(m, M, FB_UP + k, s, -0.0004f * o, 0.0040f * o, -0.0004f * o);
            face_by(m, M, FB_UP_CORNER + k, s, -0.0012f * o, 0.0022f * o, 0);
            face_by(m, M, FB_CORNER + k, s, -0.0020f * o, 0.0004f * o, -0.0004f * o);
        }
    }
    for (int k = 0; k < 2; k++) {
        const float s = k ? 1 : -1;
        face_by(m, M, FB_CORNER + k, s, 0.0040f * a + 0.0028f * g, 0.0050f * a - 0.0006f * g, 0.0032f * a + 0.0015f * g);
        face_by(m, M, FB_LOW_CORNER + k, s, 0.0032f * a + 0.0020f * g, 0.0032f * a - 0.0016f * g, 0.0016f * a);
        face_by(m, M, FB_UP_CORNER + k, s, 0.0032f * a + 0.0018f * g, 0.0042f * a + 0.0012f * g, 0.0016f * a);
        face_by(m, M, FB_LOW + k, s, 0.0010f * a, 0.0002f * a - 0.0018f * g, 0.0004f * a);
        face_by(m, M, FB_UP + k, s, 0.0010f * a, 0.0012f * a + 0.0026f * g, 0.0004f * a);
        face_by(m, M, FB_CHEEK_UP + k, s, 0, 0.0032f * a + 0.0012f * g, -0.0008f * a);
        face_by(m, M, FB_CHEEK + k, s, 0.0010f * a, 0.0020f * a, 0);
        face_by(m, M, FB_LID_LOW + k, s, 0, 0.0010f * a + 0.0013f * g, 0);
        face_by(m, M, FB_BROW + k, s, 0, 0.0056f * w + 0.0006f * g, 0);
        face_by(m, M, FB_BROW_IN + k, s, -0.0014f * g, 0.0056f * w - 0.0036f * g, 0);
    }
    face_by(m, M, FB_BROW_MID, 0, 0, 0.0050f * w - 0.0042f * g, -0.0005f * g);
    face_by(m, M, FB_UP_MID, 0, 0, 0.0008f * a + 0.0024f * g, 0);
    face_by(m, M, FB_LOW_MID, 0, 0, -0.0018f * g, 0);
    face_by(m, M, FB_NOSE, 0, 0, 0.0008f * g, 0);
}

// The head and the eyes to what they look at: the neck a third of the way and the head the rest, no further round than a neck goes from where the chest faces, over whatever the clip's
// head is doing (its nods and bangs stay in it); the eyes there first and the last of the way. Never still: they jump a degree or two, two or three times a second
static void look_to(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    if (!m->nhead || m->nbones < 128)
        return;
    const double now = d->stamp;
    const float dt = (float)(now - m->gz_t);
    const bool cut = dt < 0 || dt > 0.4f;
    m->gz_t = now;
    float f[3], g[3], H[3], t[3] = {0, 0, 1}, fl = 0, gl = 0, tl = 0;
    const float * R = M[m->head], * C = M[4], k = fmaxf(0, fminf(1, d->look_k));
    for (int r = 0; r < 3; r++) {
        H[r] = R[r * 4] * m->head_at[0] + R[r * 4 + 1] * m->head_at[1] + R[r * 4 + 2] * m->head_at[2] + R[r * 4 + 3];
        f[r] = -R[r * 4 + 2], g[r] = -C[r * 4 + 2], fl += f[r] * f[r], gl += g[r] * g[r];
    }
    fl = 1 / (sqrtf(fl) + 1e-9f), gl = 1 / (sqrtf(gl) + 1e-9f);
    for (int r = 0; r < 3; r++)
        f[r] *= fl, g[r] *= gl, t[r] = d->look[r] - H[r], tl += t[r] * t[r];
    tl = sqrtf(tl);
    float want[2] = {0, 0};
    const bool on = k > 0.01f && tl > 0.12f;
    if (on) {
        for (int r = 0; r < 3; r++)
            t[r] /= tl;
        const float round_ = atan2f(g[0], g[2]), rel = ang_wrap(atan2f(t[0], t[2]) - round_), to = round_ + fmaxf(-1.12f, fminf(1.12f, rel));
        // (somebody bent double, or looking straight up or down: which way round they face means nothing)
        const float flat = fminf(1, fmaxf(0, (1 - fabsf(f[1]) - 0.12f) / 0.25f));
        want[0] = ang_wrap(to - atan2f(f[0], f[2])) * k * flat;
        want[1] = fmaxf(-0.62f, fminf(0.50f, asinf(fmaxf(-1, fminf(1, t[1]))) - asinf(fmaxf(-1, fminf(1, f[1]))))) * k * 0.75f;
        want[0] = fmaxf(-1.5f, fminf(1.5f, want[0]));
    }
    for (int i = 0; i < 2; i++) {
        const float ease = cut ? 1 : 1 - expf(-dt / (on ? 0.13f : 0.28f)), most = cut ? 9 : 6.0f * dt, go = (want[i] - m->gz[i]) * ease;
        m->gz[i] += go > most ? most : go < -most ? -most : go;
    }
    static int no = -1;
#ifndef __vita__
    if (no < 0)
        no = getenv("GHV_NOLOOK") != NULL;      // tests: heads as the clips have them, as before
#else
    no = 0;
#endif
    if (no)
        return;
    if (fabsf(m->gz[0]) > 0.004f || fabsf(m->gz[1]) > 0.004f) {
        int32_t up_[161];
        int n = 0;
        if (!m->bcen_ok)
            bcen_init(m);
        up_[n++] = 5;
        for (int i = 0; i < m->nhead && n < 161; i++)
            up_[n++] = m->head_bones[i];
        // (axes in the bone's own space: the world's up; and across the way they face)
        for (int part = 0; part < 2; part++) {
            const int b = part ? m->head : 5;
            const float * Q = M[b], share = part ? 0.66f : 0.34f, * at = part ? m->head_at : m->bcen[5];
            float ax[6] = {at[0], at[1], at[2], Q[4], Q[5], Q[6]};
            turn_bones(M, b, ax, part ? m->head_bones : up_, part ? m->nhead : n, m->gz[0] * share);
            // (up and down about the head's own line from ear to ear. It was the level line across the way they face, and a face that looks straight at the floor in a headbang faces no way
            // round: the line was turned about from one frame to the next, and the head jerked eight centimetres)
            const float * O = M[m->head];
            Q = M[b];
            for (int c = 0; c < 3; c++)
                ax[3 + c] = Q[c] * O[0] + Q[4 + c] * O[4] + Q[8 + c] * O[8];
            turn_bones(M, b, ax, part ? m->head_bones : up_, part ? m->nhead : n, m->gz[1] * share);
        }
        // (and all told no further round than a neck goes: a capture that already looks over a shoulder, and the look still on its way somewhere else as the body turned, came to 107 degrees)
        for (int r = 0; r < 3; r++)
            f[r] = -M[m->head][r * 4 + 2];
        const float hl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]) + 1e-9f, level = fminf(1, fmaxf(0, (1 - fabsf(f[1]) / hl - 0.10f) / 0.2f)) * fminf(1, fmaxf(0, (1 - fabsf(g[1]) - 0.10f) / 0.2f));
        const float rel = ang_wrap(atan2f(f[0], f[2]) - atan2f(g[0], g[2])), over = fabsf(rel) - 1.15f;
        if (over > 0 && level > 0)
            for (int part = 0; part < 2; part++) {
                const int b = part ? m->head : 5;
                const float * Q = M[b], * at = part ? m->head_at : m->bcen[5];
                const float ax[6] = {at[0], at[1], at[2], Q[4], Q[5], Q[6]};
                turn_bones(M, b, ax, part ? m->head_bones : up_, part ? m->nhead : n, (rel > 0 ? -over : over) * level * (part ? 0.66f : 0.34f));
            }
    }
    if (!m->eyes_ok)
        return;
    // the eyes, from where the head is now
    R = M[m->head];
    float e[2] = {0, 0}, up[3], rt[3], fw[3];
    for (int r = 0; r < 3; r++)
        up[r] = R[r * 4 + 1], rt[r] = R[r * 4], fw[r] = -R[r * 4 + 2];
    if (on) {
        const float x = t[0] * rt[0] + t[1] * rt[1] + t[2] * rt[2], y = t[0] * up[0] + t[1] * up[1] + t[2] * up[2], z = t[0] * fw[0] + t[1] * fw[1] + t[2] * fw[2];
        e[0] = atan2f(x, fmaxf(z, 0.05f)), e[1] = atan2f(y, sqrtf(x * x + z * z) + 1e-6f);
        // (what the head can't get round to isn't looked at out of the corner of an eye for a verse on end: past 40 degrees they go back to looking ahead)
        const float off = acosf(fmaxf(-1, fminf(1, z))), keep = fmaxf(0, fminf(1, (1.25f - off) / 0.55f));
        e[0] *= keep, e[1] *= keep;
    }
    const uint32_t h = (uint32_t)(int64_t)floor(now * 2.6 + m->job * 0.37 + 0.4 * sin(now * 1.3 + m->job)) * 2654435761u + (uint32_t)m->job * 977u;
    e[0] += (((h >> 9) & 255) / 255.0f - 0.5f) * 0.07f, e[1] += (((h >> 17) & 255) / 255.0f - 0.5f) * 0.045f;
    // (no further than the iris stays between the lids, across and up at once too: at 24 degrees aside and 17 up there was nothing but white)
    const float far_ = sqrtf(e[0] * e[0] / (0.32f * 0.32f) + e[1] * e[1] / (e[1] > 0 ? 0.16f * 0.16f : 0.21f * 0.21f));
    for (int i = 0; i < 2; i++) {
        e[i] /= fmaxf(1, far_);
        m->ez[i] += (e[i] - m->ez[i]) * (cut ? 1 : 1 - expf(-dt / 0.022f));
    }
    for (int k2 = 0; k2 < 2; k2++) {
        // (turned about its own middle, as the lid over it is; to its right: about its up, backwards. The lid goes down with it)
        const float * c = m->lid_at[k2];
        const float yaw[6] = {c[0], c[1], c[2], 0, 1, 0}, pit[6] = {c[0], c[1], c[2], 1, 0, 0};
        const int32_t eye = m->lid_bone[k2] == FB_LID ? FB_EYE : FB_EYE + 1;
        turn_bones(M, m->head, yaw, &eye, 1, -m->ez[0]);
        turn_bones(M, m->head, pit, &eye, 1, m->ez[1]);
        const float shut = (m->ez[1] < 0 ? -m->ez[1] / 0.30f * 0.42f : -m->ez[1] / 0.30f * 0.10f) + 0.20f * fminf(1, d->strain) + 0.08f * fminf(1, d->smile) - 0.12f * fmaxf(0, fminf(1, d->brow));
        turn_bones(M, m->head, m->lid_at[k2], &m->lid_bone[k2], 1, fminf(shut, 1 - d->blink) * m->lid_shut[k2]);
    }
}

// The performance's own weight, laid over whatever the clip is doing: the upper body (with the arms and the
// instrument) turned and leaned about the pelvis and lifted a little. The legs and the stage's props stay where the
// clip has them, so the feet stay planted: a weight shift, not a slide (the user: "they just slide and tp").
static void upper_life(float (*M)[12], int nbones, const bool * still, const float p[3], float yaw, float roll,
                       float bob)
{
    if (fabsf(yaw) < 1e-5f && fabsf(roll) < 1e-5f && fabsf(bob) < 1e-4f)
        return;
    float cy = cosf(yaw), sy = sinf(yaw), cr = cosf(roll), sr = sinf(roll);
    // the world's up first, then their own forward (both through the pelvis)
    float R[3][3] = {{cy * cr, -cy * sr, sy}, {sr, cr, 0}, {-sy * cr, sy * sr, cy}};
    float t[3];
    for (int r = 0; r < 3; r++)
        t[r] = p[r] - (R[r][0] * p[0] + R[r][1] * p[1] + R[r][2] * p[2]);
    for (int b = 0; b < nbones; b++) {
        if (b >= 128 || (still && still[b]))
            continue;               // (the stage props do not lean with them)
#ifndef __vita__
        static int loose = -1;
        if (loose < 0)
            loose = getenv("GHV_LOOSELEGS") != NULL;    // tests: the drummer's legs with the rest of him, as before
#else
        const int loose = 0;
#endif
        if (nbones == 128 || (nbones > 128 && !loose)) {        // (a drummer has a bone more, his kit, and his feet slid on the pedals as he swayed)
            int k = wt_bone_kind(b);
            if (k == ROCK_LEGS || k == ROCK_FEET)
                continue;           // the legs hold the floor: only what is above the hips sways
        }
        float * o = M[b], q[12];
        for (int r = 0; r < 3; r++) {
            for (int cc = 0; cc < 4; cc++)
                q[r * 4 + cc] = R[r][0] * o[cc] + R[r][1] * o[4 + cc] + R[r][2] * o[8 + cc];
            q[r * 4 + 3] += t[r];
        }
        q[7] += bob;
        memcpy(o, q, sizeof(q));
    }
}

// Posing four vertices at a time (NEON on the Vita, where one at a time was the band's whole cost): GCC's and clang's own
// vectors, so the PC runs and tests the same code (GHV_NOSIMD: one at a time, as before)
#if (defined(__GNUC__) || defined(__clang__)) && (!defined(__EMSCRIPTEN__) || defined(__wasm_simd128__))
#define POSE_SIMD 1
#ifdef __SSE__
#include <xmmintrin.h>
#endif
typedef float V4 __attribute__((vector_size(16)));
typedef float V4u __attribute__((vector_size(16), aligned(4), may_alias));
typedef int32_t I4 __attribute__((vector_size(16)));
#if defined(__clang__)
#define V4SH(a, b, i, j, k, l) __builtin_shufflevector(a, b, i, j, k, l)
#else
#define V4SH(a, b, i, j, k, l) __builtin_shuffle(a, b, (I4){i, j, k, l})
#endif
static inline V4 v4s(float f) { return (V4){f, f, f, f}; }
static inline V4 v4max(V4 a, V4 b) { I4 m = (I4)(a > b); return (V4)((m & (I4)a) | (~m & (I4)b)); }
static inline V4 v4min(V4 a, V4 b) { I4 m = (I4)(a < b); return (V4)((m & (I4)a) | (~m & (I4)b)); }
static inline V4 v4sel(I4 m, V4 a, V4 b) { return (V4)((m & (I4)a) | (~m & (I4)b)); }

#endif

typedef struct {
    float M[256][12], LS[256][12];
    float turned[256][12];      // (a moment's pose turned to face as their own does: pose_model_inner)
#ifdef POSE_SIMD
    V4 T[256][4];               // M by columns, for pose_part4
#endif
    uint8_t layered[256];
    int to;                     // (Job.to)
    float box[6], feet[4];      // posed straight into the GPU's memory, it isn't read again: its bounds, and the sum of x, y, z near the floor and
                                // how many, gathered on the way
} Scratch;
static Scratch scratch_main, scratch_worker[2];    // pose_model runs on three threads: each its own

// tests (GHV_PROFILE): how long posing takes, summed
volatile double band3d_pose_us, band3d_corner_us;       // (the second: its corners' share, the rest being the bones')
volatile int band3d_pose_n, band3d_pose_verts;

// the fret arm's bones (World Tour's skeleton): bone_bicep_l, bone_forearm_l, bone_palm_l
enum { ARM_BICEP = 8, ARM_FOREARM = 9, ARM_PALM = 10 };

// the point (in the bind's space) bones a and b agree on in every frame: their joint. Least squares over the frames;
// the mean miss (metres) back, or 1e9 when the frames never turn one against the other enough to pin it
static float joint_between(const Band3D * m, int a, int b, float out[3], const float * prior)
{
    double A[9] = {0}, y[3] = {0};
    int n = m->nframes, step = n > 64 ? n / 64 : 1;
    for (int f = 0; f < n; f += step) {
        const float * F = m->mats + (size_t)f * m->nbones * 12, * Ma = F + a * 12, * Mb = F + b * 12;
        for (int r = 0; r < 3; r++) {
            double row[3] = {Ma[r * 4] - Mb[r * 4], Ma[r * 4 + 1] - Mb[r * 4 + 1], Ma[r * 4 + 2] - Mb[r * 4 + 2]};
            double rhs = Mb[r * 4 + 3] - Ma[r * 4 + 3];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++)
                    A[i * 3 + j] += row[i] * row[j];
                y[i] += row[i] * rhs;
            }
        }
    }
    double tr = A[0] + A[4] + A[8];
    if (prior && tr > 1e-9) {
        // a hinge (the elbow, the wrist) agrees along a whole line, its axis: the point on it nearest the guess
        double lam = 1e-3 * tr;
        for (int i = 0; i < 3; i++) {
            A[i * 4] += lam;
            y[i] += lam * prior[i];
        }
    }
    double det = A[0] * (A[4] * A[8] - A[5] * A[7]) - A[1] * (A[3] * A[8] - A[5] * A[6]) + A[2] * (A[3] * A[7] - A[4] * A[6]);
    if (tr < 1e-9 || det < 1e-7 * tr * tr * tr)
        return 1e9f;
    double I[9] = {A[4] * A[8] - A[5] * A[7], A[2] * A[7] - A[1] * A[8], A[1] * A[5] - A[2] * A[4],
                   A[5] * A[6] - A[3] * A[8], A[0] * A[8] - A[2] * A[6], A[2] * A[3] - A[0] * A[5],
                   A[3] * A[7] - A[4] * A[6], A[1] * A[6] - A[0] * A[7], A[0] * A[4] - A[1] * A[3]};
    for (int i = 0; i < 3; i++)
        out[i] = (float)((I[i * 3] * y[0] + I[i * 3 + 1] * y[1] + I[i * 3 + 2] * y[2]) / det);
    double miss = 0;
    int cnt = 0;
    for (int f = 0; f < n; f += step) {
        const float * F = m->mats + (size_t)f * m->nbones * 12, * Ma = F + a * 12, * Mb = F + b * 12;
        double e = 0;
        for (int r = 0; r < 3; r++) {
            double d = (Ma[r * 4] - Mb[r * 4]) * out[0] + (Ma[r * 4 + 1] - Mb[r * 4 + 1]) * out[1] +
                       (Ma[r * 4 + 2] - Mb[r * 4 + 2]) * out[2] + Ma[r * 4 + 3] - Mb[r * 4 + 3];
            e += d * d;
        }
        miss += sqrt(e);
        cnt++;
    }
    return (float)(miss / (cnt ? cnt : 1));
}

// the wrist as the skin has it: the middle of the points the forearm (or its twist helper) and the hand share. False:
// too few of them (a glove or a cuff cut there)
static bool mesh_wrist(const Band3D * m, int fore, int hand, float out[3])
{
    int help = fore == ARM_FOREARM ? 27 : 28, n = 0;
    double c[3] = {0}, sum = 0;
    const B3Mesh * me = &m->lod[0];
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc; i++) {
            if (ROUND_IN(&me->parts[pi], i))
                continue;
            const B3Vert * v = &me->parts[pi].v[i];
            int o = v->j[0] == hand ? v->j[1] : v->j[1] == hand ? v->j[0] : -1;
            int w = v->w[0] < v->w[1] ? v->w[0] : v->w[1];
            if ((o != fore && o != help) || w < 24)
                continue;
            for (int k = 0; k < 3; k++)
                c[k] += (double)v->p[k] * w;
            sum += w;
            n++;
        }
    if (n < 6)
        return false;
    for (int k = 0; k < 3; k++)
        out[k] = (float)(c[k] / sum);
    return true;
}

// an arm's shoulder, elbow and wrist (bicep, forearm, palm: bones a, a+1, a+2) into j; skip: bones that aren't the
// shoulder's (the arm's own, the fingers 33-62). 1 found, -1 not
static int arm_joints3(const Band3D * m, int a, float j[3][3], const char * tag)
{
    if (m->nbones < 128 || m->nbones > 129 || !m->mats || m->nframes < 8)      // (129: a drummer, with his kit)
        return -1;
    // the shoulder: the bicep's parent isn't known here; the bone it agrees with best that isn't the arm's own
    float best = 1e9f;
    for (int b = 0; b < m->nbones; b++) {
        // (nor World Tour's arm and hip helpers: a copy of the upper arm moves with it exactly, "fits" anywhere,
        // and put Lars's shoulder at his elbow - an upper arm a millimetre long, his arm flung about by the mic's
        // reach and his shoulder torn from his chest)
        bool arm = b == a || b == a + 1 || b == a + 2 || (a != ARM_BICEP && b >= 33 && b <= 62) || (b >= 21 && b <= 24) ||
                   (b >= 27 && b <= 30);
        for (int l = 0; l < m->lbones && !arm; l++)
            arm = m->lbone[l] == b && a == ARM_BICEP;
        if (arm)
            continue;
        float jj[3], sc = joint_between(m, a, b, jj, NULL);
        if (sc < best) {
            best = sc;
            memcpy(j[0], jj, sizeof(jj));
        }
    }
    // the wrist (it bends both ways: pinned by the frames), then the elbow: a hinge, agreeing along its whole axis,
    // pinned there by a guess: halfway from the shoulder to the wrist (the bind has the arm out straight)
    float w = joint_between(m, a + 1, a + 2, j[2], NULL);
    float mid[3] = {(j[0][0] + j[2][0]) / 2, (j[0][1] + j[2][1]) / 2, (j[0][2] + j[2][2]) / 2};
    float e = joint_between(m, a, a + 1, j[1], mid);
    // (the wrist to 2.5 cm: World Tour's women's frames pivot the hand 1.2-1.4 cm off a single point, and at 1 cm every
    // one of their guitarists failed here - every arm fix (the arm on its shoulder, the elbow's way, the strum, the
    // forearm's twist) passed them by: the user, "fixing one guitarist does not mean fixing all guitarists")
    // (and the shoulder to 2 cm, the wrist to 5: with the helpers no longer passing for the shoulder, the real one
    // fits 1.1-1.3 cm on some singers; and a song's own clip can pivot the women's hands 4.8 cm off one point. Still
    // the best point the frames give - turning every arm fix off for them was the worse)
    // (and to 8: Pandora's fret wrist came out 6.7 cm off, every fix on her fret arm off with it - her hand slid down to
    // the body in each of her song's moments and broke there, the user's "the fretting hand keeps suddenly getting slid
    // to the bottom")
    // (a drummer's shoulders to 5: they slide as they play, 2 to 3.5 cm of it, and drum_sticks reads the shoulder's place anew in every pose)
    int ok = e < 0.01f && w < 0.08f && best < (m->nbones > 128 ? 0.05f : 0.02f) ? 1 : -1;
    // The frames' best point is not the wrist where they don't agree on one: on the women's models it came out up to
    // 4-5 cm beside the arm's end, and the hand was joined to the forearm THERE - the hand off the side of its wrist,
    // the wristband floating past it. The skin knows where the wrist is
    float mw[3];
    bool has = mesh_wrist(m, a + 1, a + 2, mw);
    float md = has ? sqrtf((mw[0] - j[2][0]) * (mw[0] - j[2][0]) + (mw[1] - j[2][1]) * (mw[1] - j[2][1]) + (mw[2] - j[2][2]) * (mw[2] - j[2][2])) : 0;
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "%s %s meshwrist %d off %.4f fit %.3f %.3f %.3f mesh %.3f %.3f %.3f\n", tag, m->name, has, md, j[2][0], j[2][1], j[2][2], has ? mw[0] : 0, has ? mw[1] : 0, has ? mw[2] : 0);
    if (getenv("GHV_FITWRIST"))
        has = false;            // tests: the frames' point, as before
#endif
    if (ok > 0 && has && md < 0.12f && (w > 0.02f || md > 0.03f))      // (a fit that agrees is left alone)
        memcpy(j[2], mw, sizeof(mw));
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "%s %s ok%d miss %.4f %.4f %.4f upper %.3f fore %.3f\n", tag, m->name, ok, best, e, w,
                sqrtf((j[1][0] - j[0][0]) * (j[1][0] - j[0][0]) + (j[1][1] - j[0][1]) * (j[1][1] - j[0][1]) + (j[1][2] - j[0][2]) * (j[1][2] - j[0][2])),
                sqrtf((j[2][0] - j[1][0]) * (j[2][0] - j[1][0]) + (j[2][1] - j[1][1]) * (j[2][1] - j[1][1]) + (j[2][2] - j[1][2]) * (j[2][2] - j[1][2])));
#endif
    return ok;
}

// the fret arm kept on the chart's place through a World Tour moment, even as the moment turns the guitar: it went to
// the capture's own arm there, and the capture's hand sat down by the pickups for seconds at a time - the user: "the
// fretting hand keeps suddenly getting slid to the bottom and it looks really weird". GHV_NOKEEPFRET: as before
static bool getenv_keepfret(void)
{
#ifndef __vita__
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_NOKEEPFRET") == NULL;
    return v;
#else
    return true;
#endif
}

static void neck_measure(Band3D * m);
static void fret_joints(Band3D * m);
static float neck_at(const Band3D * m, int what, float x);
enum { NECK_MID = 0, NECK_HALF, NECK_FACE, NECK_BACK };

static void arm_joints(Band3D * m)
{
    m->arm_ok = arm_joints3(m, ARM_BICEP, m->arm_j, "armjoints");
}

static void xf(const float * M, const float p[3], float o[3])
{
    for (int r = 0; r < 3; r++)
        o[r] = M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
}

// which of bicep/forearm/palm each layered bone moves with: the one it keeps the same place and turn against in two
// different layer poses (-1: none of them, left alone)
static void arm_groups(Band3D * m)
{
    m->lgrp_of = m->layer[0];
    int at[3] = {-1, -1, -1};
    for (int l = 0; l < m->lbones && l < 64; l++)
        for (int g = 0; g < 3; g++)
            if (m->lbone[l] == ARM_BICEP + g)
                at[g] = l;
    for (int l = 0; l < 64; l++)
        m->lgrp[l] = -1;
    if (at[0] < 0 || at[1] < 0 || at[2] < 0 || m->lbones > 64)
        return;
    size_t stride = (size_t)m->lbones * 12;
    size_t n = (size_t)m->lg * m->lp * m->lc;
    const float * P[2] = {m->layer[0], m->layer[0] + (n / 2 + 1 < n ? n / 2 + 1 : 0) * stride};
    for (int l = 0; l < m->lbones; l++) {
        float best = 1e30f;
        for (int g = 0; g < 3; g++) {
            if (l == at[g]) {
                m->lgrp[l] = (int8_t)g;
                best = -1;
                break;
            }
            // X in the group bone's frame, in both poses: the same if X hangs from it
            float rel[2][12];
            for (int q = 0; q < 2; q++) {
                const float * G = P[q] + at[g] * 12, * X = P[q] + l * 12;
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 4; c++) {
                        float v = 0;
                        for (int k = 0; k < 3; k++)
                            v += G[k * 4 + r] * (X[k * 4 + c] - (c == 3 ? G[k * 4 + 3] : 0));
                        rel[q][r * 4 + c] = v;
                    }
            }
            float e = 0;
            for (int k = 0; k < 12; k++)
                e += fabsf(rel[0][k] - rel[1][k]);
            if (e < best) {
                best = e;
                m->lgrp[l] = (int8_t)g;
            }
        }
#ifndef __vita__
        if (getenv("GHV_ARMLOG"))
            fprintf(stderr, "armgrp %s bone%d grp%d err%.4f\n", m->name, m->lbone[l], m->lgrp[l], best);
#endif
    }
}

// the 3x3 turn taking direction a onto direction b, the shortest way (Rodrigues)
static void turn_between(const float a_[3], const float b_[3], float R[9])
{
    float la = sqrtf(a_[0] * a_[0] + a_[1] * a_[1] + a_[2] * a_[2]), lb = sqrtf(b_[0] * b_[0] + b_[1] * b_[1] + b_[2] * b_[2]);
    for (int k = 0; k < 9; k++)
        R[k] = k % 4 == 0 ? 1.0f : 0.0f;
    if (la < 1e-6f || lb < 1e-6f)
        return;
    float a[3] = {a_[0] / la, a_[1] / la, a_[2] / la}, b[3] = {b_[0] / lb, b_[1] / lb, b_[2] / lb};
    float v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    float c = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (c < -0.9999f)
        return;         // (opposite: never from the small corrections asked here)
    float k = 1 / (1 + c);
    float V[9] = {0, -v[2], v[1], v[2], 0, -v[0], -v[1], v[0], 0};
    for (int r = 0; r < 3; r++)
        for (int q = 0; q < 3; q++) {
            float vv = 0;
            for (int j = 0; j < 3; j++)
                vv += V[r * 3 + j] * V[j * 3 + q];
            R[r * 3 + q] += V[r * 3 + q] + vv * k;
        }
}

// a group of model-space matrices turned by R about the point 'from' and set down at 'to'
static void arm_move(float * o, const float R[9], const float from[3], const float to[3])
{
    float t[12];
    memcpy(t, o, sizeof(t));
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++)
            o[r * 4 + c] = R[r * 3] * t[c] + R[r * 3 + 1] * t[4 + c] + R[r * 3 + 2] * t[8 + c];
        float p[3] = {t[3] - from[0], t[7] - from[1], t[11] - from[2]};
        o[r * 4 + 3] = R[r * 3] * p[0] + R[r * 3 + 1] * p[1] + R[r * 3 + 2] * p[2] + to[r];
    }
}

// The fret arm the layers posed, put back on the shoulder the body has now. The layers carry the arm with the guitar,
// and where the body's own pose (a moment's capture, a song's loop) has the shoulder somewhere the layers' groove didn't,
// the arm came away from it ("the guitarist's arm gets ripped off": a whole upper arm's length in solos). Two bones'
// reach from the shoulder to where the layers want the hand, the elbow bent the way theirs is; the hand keeps its turn
static float arm_short;     // (tests: how far the last attach left the hand short of where the layers had it)
typedef struct {
    float Ra[9], Rb[9];         // the upper arm's turn, about b0 set down at the shoulder; the forearm's, f0 to e1
    float b0[3], shoulder[3], f0[3], e1[3], h0[3], h1[3];       // and the hand from h0 to h1
} ArmIK;

// the way an elbow bends, kept steady: near the line from the shoulder to the hand (an arm nearly straight, a pose from
// another body) a centimetre more or less threw it from one side to the other between two frames, 8 to 16 cm. The nearer
// that line, the more it hangs as an arm does - down, out and a little back - and it never swings round faster than an
// arm does. off: how far off the line pe (its way, square to u) was; chest: the body's chest; was: the last way
static void pole_steady(float pe[3], float off, const float u[3], const float * chest, float side, ArmPole * was, double stamp)
{
    float R[3][3], n[3], l = 0;
    for (int c = 0; c < 3; c++) {           // the chest's axes in the pose (columns: its right-left, up, back)
        float q = sqrtf(chest[c] * chest[c] + chest[4 + c] * chest[4 + c] + chest[8 + c] * chest[8 + c]) + 1e-9f;
        for (int r = 0; r < 3; r++)
            R[r][c] = chest[r * 4 + c] / q;
    }
    const float hang[3] = {side < 0 ? -0.45f : 0.45f, -0.8f, 0.4f};
    for (int r = 0; r < 3; r++)
        n[r] = R[r][0] * hang[0] + R[r][1] * hang[1] + R[r][2] * hang[2];
    float d = n[0] * u[0] + n[1] * u[1] + n[2] * u[2];
    for (int r = 0; r < 3; r++)
        n[r] -= u[r] * d, l += n[r] * n[r];
    float w = (0.09f - off) / 0.07f;
    w = w < 0 ? 0 : w > 1 ? 1 : w * w * (3 - 2 * w);
    if (l > 1e-4f && w > 0) {
        float q = 0, k = w / sqrtf(l);
        for (int r = 0; r < 3; r++)
            pe[r] = pe[r] * (1 - w) + n[r] * k, q += pe[r] * pe[r];
        q = sqrtf(q);
        for (int r = 0; r < 3; r++)
            pe[r] = q > 1e-4f ? pe[r] / q : n[r] / sqrtf(l);
    }
    if (was->t > 0 && stamp >= was->t && stamp - was->t < 0.2) {
        float p[3], q = 0;
        for (int r = 0; r < 3; r++)
            p[r] = R[r][0] * was->v[0] + R[r][1] * was->v[1] + R[r][2] * was->v[2];
        d = p[0] * u[0] + p[1] * u[1] + p[2] * u[2];
        for (int r = 0; r < 3; r++)
            p[r] -= u[r] * d, q += p[r] * p[r];
        if (q > 0.01f) {
            q = sqrtf(q);
            for (int r = 0; r < 3; r++)
                p[r] /= q;
            float cs = p[0] * pe[0] + p[1] * pe[1] + p[2] * pe[2];
            float sn = (p[1] * pe[2] - p[2] * pe[1]) * u[0] + (p[2] * pe[0] - p[0] * pe[2]) * u[1] + (p[0] * pe[1] - p[1] * pe[0]) * u[2];
            float a = atan2f(sn, cs), most = 7.5f * (float)(stamp - was->t) + 1e-4f;     // (430 degrees a second)
            if (fabsf(a) > most) {
                a = a > 0 ? most : -most;
                float ca = cosf(a), sa = sinf(a), x[3] = {u[1] * p[2] - u[2] * p[1], u[2] * p[0] - u[0] * p[2], u[0] * p[1] - u[1] * p[0]};
                for (int r = 0; r < 3; r++)
                    pe[r] = p[r] * ca + x[r] * sa;
            }
        }
    }
    for (int c = 0; c < 3; c++)
        was->v[c] = R[0][c] * pe[0] + R[1][c] * pe[1] + R[2][c] * pe[2];
    was->t = stamp > 0 ? stamp : 1e-6;
}

// what keeps an elbow steady (pole_steady); NULL where one isn't kept
typedef struct {
    const float * chest;
    float side;                 // which side of the body the shoulder's on (its x in the bind)
    ArmPole * was;
    double stamp;
} PoleKeep;

// two bones' reach from the body's shoulder (bicep: the body's upper arm, j: the arm's joints in the bind) to where the
// arm B F H has its wrist, the elbow bent the way B F H's is
// (pole: the elbow out toward this point, not the layers' elbow; NULL: theirs)
static bool arm_ik_kept(const float j[3][3], const float * B, const float * F, const float * H, const float bicep[12], ArmIK * k_,
                        const float * arm_pole, const PoleKeep * keep)
{
    float * b0 = k_->b0, * f0 = k_->f0, * h0 = k_->h0, * shoulder = k_->shoulder;
    xf(B, j[0], b0);
    xf(F, j[1], f0);
    xf(H, j[2], h0);
    xf(bicep, j[0], shoulder);
    // (the forearm as it is - its elbow to its own wrist - not to the hand's: where the hand was moved first (the mic
    // to the mouth) the forearm was sized to the hand's new place and its end missed the hand by up to a third of a
    // metre - "the singer's arm" broken at the wrist. Where they're one pose the two are the same point)
    float fw[3];
    xf(F, j[2], fw);
    float ua[3], ub[3], d[3];
    for (int k = 0; k < 3; k++) {
        ua[k] = f0[k] - b0[k];
        ub[k] = fw[k] - f0[k];
        d[k] = h0[k] - shoulder[k];
    }
    float a = sqrtf(ua[0] * ua[0] + ua[1] * ua[1] + ua[2] * ua[2]), b = sqrtf(ub[0] * ub[0] + ub[1] * ub[1] + ub[2] * ub[2]);
    float L = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (a < 1e-4f || b < 1e-4f || L < 1e-4f)
        return false;
    // out of reach: the hand as near as the arm goes (straight but for a hair), short of the neck
    float lo = fabsf(a - b) * 1.001f + 1e-4f, hi = (a + b) * 0.999f;
    float Lc = L < lo ? lo : L > hi ? hi : L;
    // the last stretch to a straight arm eased in (a "soft" reach): near straight, a millimetre more or less of the
    // hand's way swung the elbow centimetres (the triangle's height goes as a square root there), and an arm reaching
    // for the strings in a moment flicked its elbow about every frame (the user's "strum arm is wiggling")
    static int hardreach = -1;
#ifndef __vita__
    if (hardreach < 0)
        hardreach = getenv("GHV_HARDREACH") != NULL;
#else
    hardreach = 0;
#endif
    if (!hardreach) {
        float soft = (a + b) * 0.1f, knee = (a + b) - soft;
        if (L > knee)
            Lc = knee + soft * (1 - expf(-(L - knee) / soft)) * 0.97f;
    }
    float u[3] = {d[0] / L, d[1] / L, d[2] / L};
    for (int k = 0; k < 3; k++)
        k_->h1[k] = shoulder[k] + u[k] * Lc;
    arm_short = fabsf(L - Lc);
#ifndef __vita__
    if (getenv("GHV_IKLOG"))
        fprintf(stderr, "armik a %.3f b %.3f L %.3f Lc %.3f\n", a, b, L, Lc);
#endif
    // the elbow: as far along as the triangle puts it, out to the side the layers' elbow is
    float x = (a * a + Lc * Lc - b * b) / (2 * Lc), hh = a * a - x * x;
    hh = hh > 0 ? sqrtf(hh) : 0;
    const float * pole = arm_pole ? arm_pole : f0;
    float pe[3] = {pole[0] - shoulder[0], pole[1] - shoulder[1], pole[2] - shoulder[2]};
    float pd = pe[0] * u[0] + pe[1] * u[1] + pe[2] * u[2];
    for (int k = 0; k < 3; k++)
        pe[k] -= u[k] * pd;
    float pl = sqrtf(pe[0] * pe[0] + pe[1] * pe[1] + pe[2] * pe[2]);
#ifndef __vita__
    if (getenv("GHV_IKLOG"))
        fprintf(stderr, "armpole L %.3f Lc %.3f off the line %.3f, bends %.3f, way %.2f %.2f %.2f\n", L, Lc, pl, hh, pe[0] / pl, pe[1] / pl, pe[2] / pl);
#endif
    if (pl < 1e-5f) {
        // (the layers' elbow on the line: bend it the way the old bicep did)
        float q = ua[0] * u[0] + ua[1] * u[1] + ua[2] * u[2];
        for (int k = 0; k < 3; k++)
            pe[k] = ua[k] - u[k] * q;
        pl = sqrtf(pe[0] * pe[0] + pe[1] * pe[1] + pe[2] * pe[2]);
        if (pl < 1e-5f)
            return false;
    }
    for (int k = 0; k < 3; k++)
        pe[k] /= pl;
    if (keep)
        pole_steady(pe, pl, u, keep->chest, keep->side, keep->was, keep->stamp);
    for (int k = 0; k < 3; k++)
        k_->e1[k] = shoulder[k] + u[k] * x + pe[k] * hh;
    float va[3] = {k_->e1[0] - shoulder[0], k_->e1[1] - shoulder[1], k_->e1[2] - shoulder[2]};
    float vb[3] = {k_->h1[0] - k_->e1[0], k_->h1[1] - k_->e1[1], k_->h1[2] - k_->e1[2]};
    turn_between(ua, va, k_->Ra);
    turn_between(ub, vb, k_->Rb);
    return true;
}

static bool no_keep(void)
{
#ifdef __vita__
    return false;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_FREEELBOW") != NULL;    // tests: an elbow wherever the pose's own lies, as before
    return v;
#endif
}

static bool arm_ik(const float j[3][3], const float * B, const float * F, const float * H, const float bicep[12], ArmIK * k_,
                   const float * arm_pole)
{
    return arm_ik_kept(j, B, F, H, bicep, k_, arm_pole, NULL);
}

// a bone of the arm's group g (0 upper arm, 1 forearm, 2 the hand) moved as the IK has it
static void arm_ik_move(float * o, const ArmIK * k, int g)
{
    static const float I3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    if (g == 0)
        arm_move(o, k->Ra, k->b0, k->shoulder);
    else if (g == 1)
        arm_move(o, k->Rb, k->f0, k->e1);
    else
        arm_move(o, I3, k->h0, k->h1);
}

// The fret arm the layers posed, put back on the shoulder the body has now. The layers carry the arm with the guitar,
// and where the body's own pose (a moment's capture, a song's loop) has the shoulder somewhere the layers' groove didn't,
// the arm came away from it ("the guitarist's arm gets ripped off": a whole upper arm's length in solos). Two bones'
// reach from the shoulder to where the layers want the hand, the elbow bent the way theirs is; the hand keeps its turn
static void arm_attach(Band3D * m, float (*LS)[12], const float bicep[12], const float * fore, const float chest[12], double stamp)
{
    if (m->lgrp_of != m->layer[0])
        arm_groups(m);
    if (!m->arm_ok)
        arm_joints(m);
    if (m->arm_ok < 0 || (m->lgrp[0] < 0 && m->lgrp[1] < 0))
        return;
    ArmIK k;
    float pole[3];
    if (fore)
        xf(fore, m->arm_j[1], pole);
    const PoleKeep keep = {chest, m->arm_j[0][0], &m->pole_was[0], stamp};
    if (!arm_ik_kept((const float (*)[3])m->arm_j, LS[ARM_BICEP], LS[ARM_FOREARM], LS[ARM_PALM], bicep, &k, fore ? pole : NULL,
                     no_keep() ? NULL : &keep))
        return;
    for (int l = 0; l < m->lbones; l++)
        if (m->lgrp[l] >= 0)
            arm_ik_move(LS[m->lbone[l]], &k, m->lgrp[l]);
}

// D = C R^-1: what takes R (a bone's place in one pose) to C (in another); false when R won't invert
static bool mat_carry(const float C[12], const float R[12], float D[12])
{
    float a0 = R[0], a1 = R[1], a2 = R[2], b0 = R[4], b1 = R[5], b2 = R[6], c0 = R[8], c1 = R[9], c2 = R[10];
    float det = a0 * (b1 * c2 - b2 * c1) - a1 * (b0 * c2 - b2 * c0) + a2 * (b0 * c1 - b1 * c0);
    if (fabsf(det) < 1e-6f)
        return false;
    float id = 1 / det, I[9] = {(b1 * c2 - b2 * c1) * id, (a2 * c1 - a1 * c2) * id, (a1 * b2 - a2 * b1) * id,
                                 (b2 * c0 - b0 * c2) * id, (a0 * c2 - a2 * c0) * id, (a2 * b0 - a0 * b2) * id,
                                 (b0 * c1 - b1 * c0) * id, (a1 * c0 - a0 * c1) * id, (a0 * b1 - a1 * b0) * id};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++)
            D[r * 4 + c] = C[r * 4] * I[c] + C[r * 4 + 1] * I[3 + c] + C[r * 4 + 2] * I[6 + c];
        D[r * 4 + 3] = C[r * 4 + 3] - (D[r * 4] * R[3] + D[r * 4 + 1] * R[7] + D[r * 4 + 2] * R[11]);
    }
    return true;
}


// how much of the chart's hands to keep against a move that turns the guitar away from the groove's (D: from the
// groove's guitar to the move's): all of it to 30 degrees, none past 60. A spin jump swung the guitar round the body
// while the hands were held to where the chart plays it - arms flailing (the user: "arms just start swinging"). With
// the move's own arms there, World Tour's capture holds the guitar as it turns
static float carry_keep(const float D[12])
{
    static int spinarms = -1;
#ifndef __vita__
    if (spinarms < 0)
        spinarms = getenv("GHV_SPINARMS") != NULL;     // tests: the chart's hands whatever the move
#else
    spinarms = 0;
#endif
    if (spinarms)
        return 1;
    float n0 = sqrtf(D[0] * D[0] + D[4] * D[4] + D[8] * D[8]), n1 = sqrtf(D[1] * D[1] + D[5] * D[5] + D[9] * D[9]),
          n2 = sqrtf(D[2] * D[2] + D[6] * D[6] + D[10] * D[10]);
    if (n0 < 1e-4f || n1 < 1e-4f || n2 < 1e-4f)
        return 1;
    float c = (D[0] / n0 + D[5] / n1 + D[10] / n2 - 1) * 0.5f;
    c = c < -1 ? -1 : c > 1 ? 1 : c;
    float deg = acosf(c) * 57.29578f, k = (60 - deg) / 30;
    return k < 0 ? 0 : k > 1 ? 1 : k * k * (3 - 2 * k);
}

enum { RARM_BICEP = 12, RARM_PALM = 14 };       // (GUITAR_BODY: above strings_join)

// the right hand's fingers (of 33-62, both hands'): the bones that carry a point at the right wrist along with the right
// palm better than the left palm does
static void rarm_fingers(Band3D * m)
{
    m->nrfing = 0;
    int n = m->nframes, step = n > 32 ? n / 32 : 1;
    for (int b = 33; b <= 62 && m->nrfing < 32; b++) {
        double dr = 0, dl = 0;
        for (int f = 0; f < n; f += step) {
            const float * F = m->mats + (size_t)f * m->nbones * 12;
            float pb[3], pr[3], qb[3], ql[3];
            xf(F + b * 12, m->rarm_j[2], pb);
            xf(F + RARM_PALM * 12, m->rarm_j[2], pr);
            xf(F + b * 12, m->arm_j[2], qb);
            xf(F + ARM_PALM * 12, m->arm_j[2], ql);
            dr += sqrtf((pb[0] - pr[0]) * (pb[0] - pr[0]) + (pb[1] - pr[1]) * (pb[1] - pr[1]) + (pb[2] - pr[2]) * (pb[2] - pr[2]));
            dl += sqrtf((qb[0] - ql[0]) * (qb[0] - ql[0]) + (qb[1] - ql[1]) * (qb[1] - ql[1]) + (qb[2] - ql[2]) * (qb[2] - ql[2]));
        }
        if (dr < dl)
            m->rfing[m->nrfing++] = (uint8_t)b;
    }
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "rfing %s %d\n", m->name, m->nrfing);
#endif
}

// The strum arm in a moment: the capture's own strumming isn't the chart's ("the guys don't properly play what's
// actually being played"). The groove's strum frames, as the chart drives them outside moments, posed for the right
// arm and hand; carried with the moment's guitar (so the pick lands on the strings where the capture holds them); the
// arm put back on the moment's shoulder by two bones' reach, the elbow bent as the groove's (never torn off it: the
// user hated "arm ripped off"). Faded in and out with the moment (d->strum.w)
static void strum_arm(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    const Band3DStrum * s = &d->strum;
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (m->rarm_ok < 0 || m->arm_ok < 0)
        return;
    if (!m->rfing_done) {
        m->rfing_done = true;
        rarm_fingers(m);
    }
    const float * A = frame_mats(m, d, s->alt_a, s->fa), * B = frame_mats(m, d, s->alt_b, s->fb);
    const float * A2 = frame_mats(m, d, s->alt_a, s->fa2), * B2 = frame_mats(m, d, s->alt_b, s->fb2);
    float wb = s->wb < 0 ? 0 : s->wb > 1 ? 1 : s->wb, w2 = s->w2 < 0 ? 0 : s->w2 > 1 ? 1 : s->w2;
    float c[4] = {(1 - wb) * (1 - w2), (1 - wb) * w2, wb * (1 - w2), wb * w2};
    // on the groove's own curve (Catmull-Rom, as the body's frames are), not straight from step to step: a corner at
    // every one of the 48 steps a bar, the arm's way turning 24 times a second
    const float * P = A, * N = B, * P2 = A2, * N2 = B2;
    float q[4] = {0, 1 - wb, wb, 0};
    if (s->spline) {
        float t = wb, t2 = t * t, t3 = t2 * t;
        q[0] = (-t3 + 2 * t2 - t) * 0.5f;
        q[1] = (3 * t3 - 5 * t2 + 2) * 0.5f;
        q[2] = (-3 * t3 + 4 * t2 + t) * 0.5f;
        q[3] = (t3 - t2) * 0.5f;
        P = frame_mats(m, d, s->alt_a, s->fp), N = frame_mats(m, d, s->alt_b, s->fn);
        P2 = frame_mats(m, d, s->alt_a, s->fp2), N2 = frame_mats(m, d, s->alt_b, s->fn2);
    }
    (void)c;
#define GROOVE(b_, k_)                                                                                                 \
    (((P[(b_) * 12 + (k_)] * q[0] + A[(b_) * 12 + (k_)] * q[1] + B[(b_) * 12 + (k_)] * q[2] + N[(b_) * 12 + (k_)] * q[3]) * (1 - w2)) + \
     ((P2[(b_) * 12 + (k_)] * q[0] + A2[(b_) * 12 + (k_)] * q[1] + B2[(b_) * 12 + (k_)] * q[2] + N2[(b_) * 12 + (k_)] * q[3]) * w2))
    float G[12], D[12];
    for (int k = 0; k < 12; k++)
        G[k] = GROOVE(GUITAR_BODY, k);
    if (!mat_carry(M[GUITAR_BODY], G, D))
        return;
    float keep = carry_keep(D);
    if (keep <= 0)
        return;
    // the groove's arm and hand, carried with the guitar
    int bones[3 + 32], grp[3 + 32], n = 0;
    for (int g = 0; g < 3; g++)
        bones[n] = RARM_BICEP + g, grp[n++] = g;
    for (int i = 0; i < m->nrfing; i++)
        bones[n] = m->rfing[i], grp[n++] = 2;
    float S[3 + 32][12];
    for (int i = 0; i < n; i++) {
        float t[12];
        for (int k = 0; k < 12; k++)
            t[k] = GROOVE(bones[i], k);
        mat_mul34(D, t, S[i]);
    }
#undef GROOVE
    ArmIK ik;
    // the elbow out the way the moment's own is (its capture's arm moves smoothly): the groove's elbow, carried onto a
    // shoulder somewhere else, lay near the line from the shoulder to the hand, and which side it bent flicked about
    // frame to frame (the user's "the strum arm is wiggling")
    float own_elbow[3];
    xf(M[RARM_BICEP + 1], m->rarm_j[1], own_elbow);
    static int groovepole = -1;
#ifndef __vita__
    if (groovepole < 0)
        groovepole = getenv("GHV_GROOVEPOLE") != NULL;
#else
    groovepole = 0;
#endif
    const PoleKeep keep_ = {M[4], m->rarm_j[0][0], &m->pole_was[1], d->stamp};
    if (!arm_ik_kept((const float (*)[3])m->rarm_j, S[0], S[1], S[2], M[RARM_BICEP], &ik, groovepole ? NULL : own_elbow,
                     no_keep() ? NULL : &keep_))
        return;
    float w = (s->w > 1 ? 1 : s->w) * keep;
    for (int i = 0; i < n; i++) {
        arm_ik_move(S[i], &ik, grp[i]);
        float * o = M[bones[i]];
        for (int k = 0; k < 12; k++)
            o[k] += (S[i][k] - o[k]) * w;
    }
}

// The pick hand's fingers in a moment: World Tour's captures don't move the fingers (it lays them on as it plays), so
// a moment's strum hand was open and flat across the end of the neck - the user's "the hand during solos on the end
// of the fretboard is just flat" (the groove's own pick hand is as loose: no grip to borrow there). The fret hand's
// most closed finger pose, mirrored across the body onto the pick hand's own bones (each found by its bind middle
// mirrored), on the palm where the hand is now, as much as the moment's in
static void bcen_init(Band3D * m);
static bool acc_ok(const Band3D * m, int b);
static bool rel34(const float S[12], const float H[12], float o[12]);

// The guitar's neck from its mesh (all of it on bone 112): its long way (the spread's main axis, the headstock the end
// further from the middle - the body's the heavy end), the face (the thinnest way, the front the side the picking
// hand plays on), the fretboard's face along it over the neck's stretch, and the neck's width there
static int getenv_neckold(void)
{
#ifndef __vita__
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_NECKOLD") != NULL;     // tests: the neck read over 0.42..0.8 only
    return v;
#else
    return 0;
#endif
}

// The neck by the instrument's shape and not by its corners: cut across every couple of centimetres, triangle by triangle, it's the long stretch a hand's breadth wide or less
// between the body and the pegs. (Many a neck is one long box, with no corner between its two ends: seventeen of the fifty-one had none that could be found, fourteen of the basses
// among them, and with no neck known no finger was ever put on it.) out: how high its face is, its two edges, where the pegs begin
static bool neck_cuts(const Band3D * m, const double c[3], const double u[3], const double nn[3], const double ww[3], double tmin, double tmax, double out[4])
{
    enum { CUTS = 80 };
    const B3Mesh * me = &m->lod[0];
    const double step = (tmax - tmin) / CUTS;
    float wl[CUTS], wh[CUTS], nh[CUTS];
    for (int k = 0; k < CUTS; k++)
        wl[k] = 1e9f, wh[k] = nh[k] = -1e9f;
    for (int pi = 0; pi < me->nparts; pi++) {
        const B3Part * p = &me->parts[pi];
        for (int i = 0; i < p->tc; i++) {
            double t[3], w[3], n[3];
            bool his = true;
            for (int k = 0; k < 3 && his; k++) {
                const B3Vert * v = &p->v[p->idx[i * 3 + k]];
                his = v->j[0] == GUITAR_BODY;
                const double d[3] = {v->p[0] - c[0], v->p[1] - c[1], v->p[2] - c[2]};
                t[k] = d[0] * u[0] + d[1] * u[1] + d[2] * u[2], w[k] = d[0] * ww[0] + d[1] * ww[1] + d[2] * ww[2], n[k] = d[0] * nn[0] + d[1] * nn[1] + d[2] * nn[2];
            }
            for (int k = 0; k < 3 && his; k++) {
                const int b = (k + 1) % 3;
                const double lo = fmin(t[k], t[b]), hi = fmax(t[k], t[b]);
                int at = (int)ceil((lo - tmin) / step - 0.5);
                for (at = at < 0 ? 0 : at; at < CUTS && tmin + (at + 0.5) * step <= hi && hi - lo > 1e-6; at++) {
                    const double x = (tmin + (at + 0.5) * step - t[k]) / (t[b] - t[k]), q = w[k] + (w[b] - w[k]) * x, h = n[k] + (n[b] - n[k]) * x;
                    wl[at] = fminf(wl[at], (float)q), wh[at] = fmaxf(wh[at], (float)q), nh[at] = fmaxf(nh[at], (float)h);
                }
            }
        }
    }
    // the longest stretch of it as narrow as a neck, on the pegs' side of the middle
    int best = 0, from = 0;
    for (int k = 0, run = 0; k < CUTS; k++) {
        const bool thin = wh[k] > wl[k] && wh[k] - wl[k] > 0.025f && wh[k] - wl[k] < 0.105f;
        run = thin ? run + 1 : 0;
        if (run > best && tmin + (k + 0.5) * step > 0)
            best = run, from = k - run + 1;
    }
    if (best * step < 0.22)
        return false;
    // its middle's edges and face: the middle one of each, over its inner three quarters
    float a[CUTS], b[CUTS], h[CUTS];
    int cnt = 0;
    for (int k = from + best / 8; k < from + best * 3 / 4 || !cnt; k++) {
        int i = cnt++;
        for (; i > 0 && a[i - 1] > wl[k]; i--)
            a[i] = a[i - 1];
        a[i] = wl[k];
        for (i = cnt - 1; i > 0 && b[i - 1] > wh[k]; i--)
            b[i] = b[i - 1];
        b[i] = wh[k];
        for (i = cnt - 1; i > 0 && h[i - 1] > nh[k]; i--)
            h[i] = h[i - 1];
        h[i] = nh[k];
    }
    out[0] = h[cnt / 2], out[1] = a[cnt / 2], out[2] = b[cnt / 2];
    // where the pegs begin: where it widens again past two thirds of the way, or as far out as most have it
    out[3] = tmin + 0.80 * (tmax - tmin);
    for (int k = (int)(CUTS * 0.72); k < (int)(CUTS * 0.90); k++)
        if (wh[k] - wl[k] > 1.22f * (out[2] - out[1])) {
            out[3] = tmin + k * step;
            break;
        }
    return true;
}

static void gtr_geom(Band3D * m)
{
    m->gtr_ok = -1;
    if (m->nbones != 128 || !m->mats || m->nframes < 1)
        return;
    if (!m->bcen_ok)
        bcen_init(m);
    const B3Mesh * me = &m->lod[0];
    double c[3] = {0, 0, 0}, C[3][3] = {{0}};
    int n = 0;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            if (v->j[0] != GUITAR_BODY)
                continue;
            for (int a = 0; a < 3; a++)
                c[a] += v->p[a];
            n++;
        }
    if (n < 50) {
#ifndef __vita__
        if (getenv("GHV_GTRLOG"))
            fprintf(stderr, "gtrgeom %s no guitar: %d points on its bone\n", m->name, n);
#endif
        return;
    }
    for (int a = 0; a < 3; a++)
        c[a] /= n;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            if (v->j[0] != GUITAR_BODY)
                continue;
            for (int a = 0; a < 3; a++)
                for (int b = 0; b < 3; b++)
                    C[a][b] += (v->p[a] - c[a]) * (v->p[b] - c[b]);
        }
    // the main axis, and the least: powers of the spread, and of its inverse's stand-in (the spread minus the most)
    double u[3] = {1, 0.3, 0.2}, w3[3] = {0.2, 1, 0.3};
    for (int it = 0; it < 60; it++) {
        double t[3] = {0, 0, 0}, l = 0;
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++)
                t[a] += C[a][b] * u[b];
        for (int a = 0; a < 3; a++)
            l += t[a] * t[a];
        l = sqrt(l) + 1e-12;
        for (int a = 0; a < 3; a++)
            u[a] = t[a] / l;
    }
    double tr = C[0][0] + C[1][1] + C[2][2], D[3][3];
    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 3; b++)
            D[a][b] = (a == b ? tr : 0) - C[a][b];          // (its largest axis is C's smallest)
    for (int it = 0; it < 60; it++) {
        double t[3] = {0, 0, 0}, l = 0, du = 0;
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++)
                t[a] += D[a][b] * w3[b];
        for (int a = 0; a < 3; a++)
            du += t[a] * u[a];
        for (int a = 0; a < 3; a++)
            t[a] -= du * u[a], l += t[a] * t[a];
        l = sqrt(l) + 1e-12;
        for (int a = 0; a < 3; a++)
            w3[a] = t[a] / l;
    }
    double nn[3] = {w3[0], w3[1], w3[2]};
    // the headstock's end: the further from the middle
    double tmin = 1e9, tmax = -1e9;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            if (v->j[0] != GUITAR_BODY)
                continue;
            double t = (v->p[0] - c[0]) * u[0] + (v->p[1] - c[1]) * u[1] + (v->p[2] - c[2]) * u[2];
            tmin = t < tmin ? t : tmin, tmax = t > tmax ? t : tmax;
        }
    if (-tmin > tmax) {
        for (int a = 0; a < 3; a++)
            u[a] = -u[a];
        double x = tmin;
        tmin = -tmax, tmax = -x;
    }
    // the front: the picking hand's side, in the first frame
    const float * F = m->mats;
    float sp[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
    xf(F + 14 * 12, m->bcen[14], sp);
    P[3] = sp[0], P[7] = sp[1], P[11] = sp[2];
    if (!rel34(F + GUITAR_BODY * 12, P, q))
        return;
    if ((q[3] - c[0]) * nn[0] + (q[7] - c[1]) * nn[1] + (q[11] - c[2]) * nn[2] < 0)
        for (int a = 0; a < 3; a++)
            nn[a] = -nn[a];
    double ww[3] = {nn[1] * u[2] - nn[2] * u[1], nn[2] * u[0] - nn[0] * u[2], nn[0] * u[1] - nn[1] * u[0]};
    // the neck's stretch: from 0.42 to 0.8 of the way out to the headstock (from a quarter it took in the body's edge)
    // (narrower if that takes in something wide - the women's guitars' horns or headstock: Casey's, Shirley's, Nick's
    // read 13 cm wide and had no neck, so no fingers on the board and no pick place)
    static const double lo_[4] = {0.42, 0.5, 0.55, 0.6}, hi_[4] = {0.8, 0.75, 0.72, 0.7};
    double bn = -1e9, wlo = 1e9, whi = -1e9;
    int cnt = 0;
    for (int tryn = 0; tryn < 4; tryn++) {
    if (tryn && getenv_neckold())
        break;
    bn = -1e9, wlo = 1e9, whi = -1e9, cnt = 0;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            if (v->j[0] != GUITAR_BODY)
                continue;
            double d[3] = {v->p[0] - c[0], v->p[1] - c[1], v->p[2] - c[2]};
            double t = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
            if (t < tmax * lo_[tryn] || t > tmax * hi_[tryn])
                continue;
            double vn = d[0] * nn[0] + d[1] * nn[1] + d[2] * nn[2], vw = d[0] * ww[0] + d[1] * ww[1] + d[2] * ww[2];
            bn = vn > bn ? vn : bn;
            wlo = vw < wlo ? vw : wlo, whi = vw > whi ? vw : whi;
            cnt++;
        }
    if (!(cnt < 8 || whi - wlo > 0.12 || whi - wlo < 0.02) &&
        (!tryn || (whi - wlo < 0.09 && fabs(whi + wlo) < 0.03)))       // (a narrower try: a neck's width, about the middle)
        break;
    cnt = 0;
    }
    // by its shape; by its corners only if that finds none
    double cut[4] = {0, 0, 0, 0};
    bool cuts = neck_cuts(m, c, u, nn, ww, tmin, tmax, cut);
#ifndef __vita__
    if (getenv("GHV_GTRLOG") && cuts)
        fprintf(stderr, "gtrcuts %s board %.3f width %.3f..%.3f pegs %.3f of %.3f..%.3f\n", m->name, cut[0], cut[1], cut[2], cut[3], tmin, tmax);
    if (getenv("GHV_NOCUTS"))
        cuts = false;                   // tests: by its corners alone, as before
#endif
    if (cuts)
        bn = cut[0], wlo = cut[1], whi = cut[2];
    else if (cnt < 8 || whi - wlo > 0.12 || whi - wlo < 0.02) {
#ifndef __vita__
        if (getenv("GHV_GTRLOG"))
            fprintf(stderr, "gtrgeom %s no neck: %d points, width %.3f, length %.3f..%.3f\n", m->name, cnt, whi - wlo, tmin, tmax);
#endif
        return;
    }
    for (int a = 0; a < 3; a++)
        m->gtr_c[a] = (float)c[a], m->gtr_n[a] = (float)nn[a], m->gtr_w[a] = (float)ww[a];
    m->board_n = (float)bn, m->board_wlo = (float)wlo, m->board_whi = (float)whi;
    for (int a = 0; a < 3; a++)
        m->gtr_u[a] = (float)u[a];
    m->gtr_t0 = (float)tmin, m->gtr_t1 = (float)tmax;
    {
        // the nut: the headstock's start, past the bare stretch of the neck (a neck is a long box: its vertices only at
        // its ends - 2 cm slices with none, 16 cm or more of them, from a third of the way out)
        unsigned char cnt2[96] = {0};
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] != GUITAR_BODY)
                    continue;
                double t = (v->p[0] - c[0]) * u[0] + (v->p[1] - c[1]) * u[1] + (v->p[2] - c[2]) * u[2];
                int k = (int)((t - tmin) / 0.02);
                if (k >= 0 && k < 96 && cnt2[k] < 255)
                    cnt2[k]++;
            }
        int nk = (int)((tmax - tmin) / 0.02) + 1, best = 0, bend = -1;
        nk = nk > 96 ? 96 : nk;
        for (int k = nk / 3, run = 0; k < nk; k++) {
            run = cnt2[k] ? 0 : run + 1;
            if (run > best)
                best = run, bend = k;
        }
        m->gtr_nut = best >= 8 && bend + 1 < nk ? (float)(tmin + (bend + 1) * 0.02) : 0;
        // (a headstock starts 0.72-0.9 of the way out: anything else is the shape misread - Nick's at 0.54)
        if (m->gtr_nut && ((m->gtr_nut - tmin) / (tmax - tmin) < 0.72 || (m->gtr_nut - tmin) / (tmax - tmin) > 0.9))
            m->gtr_nut = 0;
        if (cuts && !m->gtr_nut)
            m->gtr_nut = (float)cut[3];
    }
#ifndef __vita__
    if (getenv("GHV_GTRPROF")) {
        // tests: the guitar's width (across) and depth (front) in 2 cm slices along it, tail to headstock
        float wl[80], wh[80], nl[80], nh[80];
        for (int k = 0; k < 80; k++)
            wl[k] = nl[k] = 1e9f, wh[k] = nh[k] = -1e9f;
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] != GUITAR_BODY)
                    continue;
                double dd[3] = {v->p[0] - c[0], v->p[1] - c[1], v->p[2] - c[2]};
                double t = dd[0] * u[0] + dd[1] * u[1] + dd[2] * u[2];
                int k = (int)((t - tmin) / 0.02);
                if (k < 0 || k >= 80)
                    continue;
                float vw = (float)(dd[0] * ww[0] + dd[1] * ww[1] + dd[2] * ww[2]), vn = (float)(dd[0] * nn[0] + dd[1] * nn[1] + dd[2] * nn[2]);
                wl[k] = fminf(wl[k], vw), wh[k] = fmaxf(wh[k], vw), nl[k] = fminf(nl[k], vn), nh[k] = fmaxf(nh[k], vn);
            }
        fprintf(stderr, "gtrprof %s tmin %.3f nut %.3f", m->name, tmin, m->gtr_nut);
        for (int k = 0; k < 80 && tmin + k * 0.02 < tmax; k++)
            fprintf(stderr, " %.0f/%.0f", wh[k] > wl[k] ? (wh[k] - wl[k]) * 100 : 0, nh[k] > nl[k] ? nh[k] * 100 : -99);
        fprintf(stderr, "\n");
    }
#endif
    m->gtr_ok = 1;
#ifndef __vita__
    if (getenv("GHV_GTRLOG"))
        fprintf(stderr, "gtrgeom %s neck %.3f..%.3f board %.3f width %.3f..%.3f (%d) nut %.2f\n", m->name, tmax * 0.42, tmax * 0.8, bn, wlo,
                whi, cnt, (m->gtr_nut - tmin) / (tmax - tmin));
#endif
}

static void grip_init(Band3D * m)
{
    m->grip_ok = -1;
    if (!m->nfing || m->nfing > 32 || !m->fing_pose)
        return;
    if (!m->bcen_ok)
        bcen_init(m);
    if (!m->rfing_done) {
        m->rfing_done = true;
        rarm_fingers(m);
    }
    if (!acc_ok(m, m->palm) || !acc_ok(m, RARM_PALM))
        return;
    if (m->nrfing < m->nfing)           // (the robot's were taken for bits of its arm: World Tour's own bones for them)
        for (m->nrfing = 0; m->nrfing < m->nfing; m->nrfing++)
            m->rfing[m->nrfing] = m->fing[m->nrfing] + 3;
    float a = 0.5f * (m->bcen[m->palm][0] + m->bcen[RARM_PALM][0]);     // the body's middle, across
    unsigned used = 0;
    for (int i = 0; i < m->nfing; i++) {
        const float * l = m->bcen[m->fing[i]];
        float best = 1e9f;
        int bj = -1;
        for (int j = 0; j < m->nrfing; j++) {
            const float * r = m->bcen[m->rfing[j]];
            float dx = r[0] - (2 * a - l[0]), dy = r[1] - l[1], dz = r[2] - l[2], e = dx * dx + dy * dy + dz * dz;
            if (!(used & (1u << j)) && e < best)
                best = e, bj = j;
        }
        // (a hand that isn't its other one's mirror - the robot's: World Tour's own bone for that finger, three after the fret hand's)
        const int own = m->fing[i] + 3;
        if (bj < 0 || best > 0.02f * 0.02f) {
            if (own < 36 || own > 62 || !acc_ok(m, own))
                return;
            m->grip_bone[i] = (uint8_t)own;
            continue;
        }
        used |= 1u << bj;
        m->grip_bone[i] = m->rfing[bj];
    }
    // the most closed of the 16: the fingers' middles nearest the palm's
    float lo = 1e9f;
    for (int p = 0; p < 16; p++) {
        float sum = 0;
        for (int i = 0; i < m->nfing; i++) {
            float q[3];
            xf(m->fing_pose + ((size_t)p * m->nfing + i) * 12, m->bcen[m->fing[i]], q);
            const float * c = m->bcen[m->palm];
            sum += sqrtf((q[0] - c[0]) * (q[0] - c[0]) + (q[1] - c[1]) * (q[1] - c[1]) + (q[2] - c[2]) * (q[2] - c[2]));
        }
        if (sum < lo)
            lo = sum, m->grip_pose = p;
    }
    // each finger's pose mirrored: F' = X F X, X the mirror across x = a (its own inverse)
    for (int i = 0; i < m->nfing; i++) {
        const float * F = m->fing_pose + ((size_t)m->grip_pose * m->nfing + i) * 12;
        float * o = m->grip[i];
        static const float sg[3] = {-1, 1, 1};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++)
                o[r * 4 + c] = sg[r] * sg[c] * F[r * 4 + c];
            // X(F(X p)): t' = X_R F_t + X_t + X_R F_R X_t
            float t = F[r * 4 + 3] + F[r * 4] * 2 * a;
            o[r * 4 + 3] = sg[r] * t + (r == 0 ? 2 * a : 0);
        }
    }
    // the thumb: the chain whose first bone sits nearest the palm (on the fret hand it's straight behind the neck: on
    // the pick hand it stuck up - "a thumbs up")
    m->grip_thumb = -1;
    if (m->nfing % 3 == 0) {
        float best = 1e9f;
        for (int ch = 0; ch < m->nfing / 3; ch++) {
            const float * b0 = m->bcen[m->fing[ch * 3]], * pc = m->bcen[m->palm];
            float dd = (b0[0] - pc[0]) * (b0[0] - pc[0]) + (b0[1] - pc[1]) * (b0[1] - pc[1]) + (b0[2] - pc[2]) * (b0[2] - pc[2]);
            if (dd < best)
                best = dd, m->grip_thumb = ch;
        }
    }
    m->grip_ok = 1;
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "grip %s pose %d fingers %d thumb chain %d\n", m->name, m->grip_pose, m->nfing, m->grip_thumb);
#endif
}

// The pick hand over the strings. World Tour's captures strum at one place on the guitar's bone, wherever that
// guitar's bridge is: on the longer guitars (Izzy's and Jonny's V, Eddie's, Ted's) it put the hand behind the bridge,
// round the whammy bar (measured from the nut 0.66-0.70 m, a bridge sits ~0.63). A hand further than 0.58 m from the
// nut is slid up the strings toward the neck (at most 14 cm, eased), the arm following by two bones' reach. Only while
// the hand is at the guitar's face (GHV_PICKWHAMMY = as before)
static float rot_between(const float A[12], const float B[12]);
static float pose_step(const Band3D * m, double * last);

#ifndef __vita__
// tests (GHV_PICKTIP): the pick's point in the guitar's own space: across the strings (0 their middle, 0.028 the outer ones) and out from them
static void pick_log(const Band3D * m, const Band3DDraw * d, float (*M)[12], const char * when)
{
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_PICKTIP") != NULL;
    if (!on || m->hold_ok <= 0)
        return;
    float tip[3], T[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, g[12];
    xf(M[RARM_PALM], m->hold_tip, tip);
    T[3] = tip[0], T[7] = tip[1], T[11] = tip[2];
    if (rel34(M[GUITAR_BODY], T, g))
        fprintf(stderr, "picktip %s %s t%.3f stroke %.2f across %.3f out %.3f along %.3f on %.2f\n", when, m->name, d->stamp, d->stroke, g[7] - 0.425f, -0.022f - g[11], g[3], m->pick_on);
}
#define PICKTIP(w_) pick_log(m, d, M, w_)
#else
#define PICKTIP(w_) do { } while (0)
#endif

static void pick_spot(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_PICKWHAMMY") != NULL;
#else
    off = 0;
#endif
    const bool bass = strstr(m->name, "bassist") != NULL;
    if (off || m->nbones != 128 || !(bass || strstr(m->name, "guitarist")))
        return;
    if (!m->gtr_ok)
        gtr_geom(m);
    if (m->gtr_ok <= 0 || m->gtr_nut <= 0)
        return;
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (!m->rfing_done) {
        m->rfing_done = true;
        rarm_fingers(m);
    }
#ifndef __vita__
    static int pdbg = -1;
    if (pdbg < 0)
        pdbg = getenv("GHV_PICKDBG") != NULL;
    if (pdbg)
        fprintf(stderr, "pickspot %s rarm %d bcen %d sh %.3f\n", m->name, m->rarm_ok, m->bcen_ok, m->pick_sh);
#endif
    if (m->rarm_ok <= 0 || !m->bcen_ok)
        return;
    float sp[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
    xf(M[RARM_PALM], m->bcen[RARM_PALM], sp);
    P[3] = sp[0], P[7] = sp[1], P[11] = sp[2];
    float want = 0, on = 0, to[3] = {0};
    if (rel34(M[GUITAR_BODY], P, q)) {
        float dd[3] = {q[3] - m->gtr_c[0], q[7] - m->gtr_c[1], q[11] - m->gtr_c[2]};
        float tu = dd[0] * m->gtr_u[0] + dd[1] * m->gtr_u[1] + dd[2] * m->gtr_u[2];
        float fr = dd[0] * m->gtr_n[0] + dd[1] * m->gtr_n[1] + dd[2] * m->gtr_n[2];
        float ac = dd[0] * m->gtr_w[0] + dd[1] * m->gtr_w[1] + dd[2] * m->gtr_w[2];
        float far_ = m->gtr_nut - tu - 0.58f;
        if (far_ > 0 && fabsf(fr) < 0.16f && fabsf(ac) < 0.2f)
            want = far_ > 0.14f ? 0.14f : far_;
        // The pick's point on the strings: across them as far as the stroke is, just into them on the way down and clear of them on the way back. (The
        // captures' hand is ten centimetres out in front of them: they strummed the air)
        if (m->hold_ok > 0 && d->stroke != 0 && fabsf(fr) < 0.24f && fabsf(ac) < 0.24f) {
            float tip[3], T[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, g[12];
            xf(M[RARM_PALM], m->hold_tip, tip);
            T[3] = tip[0], T[7] = tip[1], T[11] = tip[2];
            if (rel34(M[GUITAR_BODY], T, g)) {
                const float st = d->stroke > 1 ? 1 : d->stroke < -1 ? -1 : d->stroke;
                // (where this one's strings are, there along them)
                const B3Mesh * me = &m->lod[0];
                const float run = me->str_br[0] - me->str_nut[0], al = run > 0.2f ? (g[3] - me->str_nut[0]) / run : 1;
                const float sy = me->str_nut[1] + (me->str_br[1] - me->str_nut[1]) * al, sz = me->str_nut[2] + (me->str_br[2] - me->str_nut[2]) * al;
                const float half = me->str_half > 0 ? me->str_half : 0.028f, across = bass ? half * 0.45f - 0.006f * st : -0.004f - fmaxf(d->swing, 0.034f) * st;
                // (past the outer strings it comes up off them, in an arc)
                const float past = fmaxf(0, fabsf(across) - half - 0.004f), up = fminf(0.04f, past * 0.42f);
                to[1] = sy + across - g[7], to[2] = sz - 0.002f - up - (bass ? 0 : 0.012f * d->lift) - g[11];
                on = to[1] * to[1] + to[2] * to[2] < 0.28f * 0.28f;
                // (and along them: a hand's breadth from the bridge for single notes, between the pickups for a strum. The captures' is up at the neck's end)
                if (run > 0.2f) {
                    const float off_ = bass ? 0.20f : 0.105f + 0.75f * fmaxf(0, d->swing - 0.036f), x = me->str_br[0] - off_ - g[3];
                    to[0] = x < -0.16f ? -0.16f : x > 0.16f ? 0.16f : x;
                }
            }
        }
    }
    m->pick_sh += (want - m->pick_sh) * (1 - powf(1 - 0.15f, pose_step(m, &m->pick_t)));
    if (on > 0)
        to[0] -= m->gtr_u[0] * m->pick_sh;
    to[1] -= m->gtr_u[1] * m->pick_sh, to[2] -= m->gtr_u[2] * m->pick_sh;       // (that way's 16 degrees off the strings: it took the hand up from them)
    m->pick_on += (on - m->pick_on) * (1 - powf(1 - 0.12f, pose_step(m, &m->pick_on_t)));
    if (m->pick_sh < 0.002f && (on == 0 || m->pick_on < 0.004f))
        return;
    // the shift along the guitar, in the stage's axes
    float v[3];
    for (int r = 0; r < 3; r++)
        v[r] = (M[GUITAR_BODY][r * 4] * m->gtr_u[0] + M[GUITAR_BODY][r * 4 + 1] * m->gtr_u[1] + M[GUITAR_BODY][r * 4 + 2] * m->gtr_u[2]) * m->pick_sh +
               (M[GUITAR_BODY][r * 4] * to[0] + M[GUITAR_BODY][r * 4 + 1] * to[1] + M[GUITAR_BODY][r * 4 + 2] * to[2]) * m->pick_on;
    float H1[12], own_elbow[3];
    memcpy(H1, M[RARM_PALM], sizeof(H1));
    H1[3] += v[0], H1[7] += v[1], H1[11] += v[2];
    xf(M[RARM_BICEP + 1], m->rarm_j[1], own_elbow);
    ArmIK ik;
    if (!arm_ik((const float (*)[3])m->rarm_j, M[RARM_BICEP], M[RARM_BICEP + 1], H1, M[RARM_BICEP], &ik, own_elbow))
        return;
    float Bn[12], Fn[12];
    memcpy(Bn, M[RARM_BICEP], sizeof(Bn));
    memcpy(Fn, M[RARM_BICEP + 1], sizeof(Fn));
    arm_ik_move(Bn, &ik, 0);
    arm_ik_move(Fn, &ik, 1);
    if (rot_between(Bn, Fn) > 150) {
#ifndef __vita__
        if (pdbg)
            fprintf(stderr, "pickspot %s elbow %.0f\n", m->name, rot_between(Bn, Fn));
#endif
        return;                 // (not past a straight arm's fold)
    }
    memcpy(M[RARM_BICEP], Bn, sizeof(Bn));
    memcpy(M[RARM_BICEP + 1], Fn, sizeof(Fn));
    // the hand and its fingers slid up the strings, then on to where the arm reaches
    memcpy(M[RARM_PALM], H1, sizeof(H1));
    arm_ik_move(M[RARM_PALM], &ik, 2);
    for (int i = 0; i < m->nrfing; i++) {
        float * o = M[m->rfing[i]];
        o[3] += v[0], o[7] += v[1], o[11] += v[2];
        arm_ik_move(o, &ik, 2);
    }
    PICKTIP("spot");
}

// Their instrument against them. World Tour's captures hang it where it was on whoever they're of, and its people come in all sizes: it was a hand's breadth out in front of the women's bellies and of
// half the bassists', both hands with it ("some characters, especially female, don't hold the stuff right" - the user). As they're posed: how far its back is from what's behind it, and it and the two
// hands on it brought in by that (or out, where it's in somebody's belly), the arms after them. Not one held up in the air, or swung round: that's no further than it's meant to be
enum { HUG_K = 24, HUG_AT = 176 };
struct Hug {
    int ok, n;
    struct { float p[3], w[3]; uint8_t j[3]; } at[HUG_AT];      // the front of them, a place every few centimetres
    float t0, step, lo[HUG_K], hi[HUG_K], back[HUG_K];          // the instrument's outline and its back, slice by slice from its tail end
    float in;
    double t;
    float did;                  // how far it was moved last
};

static void hug_init(Band3D * m, struct Hug * h)
{
    enum { NX = 12, NY = 18 };          // (from half way down their thighs: a bass hangs over those, and a knee brought up came through it)
    const B3Vert * best[NX * NY] = {0};
    h->ok = -1;
    // (every one of them lies the same way as it's made: along x, its tail end the far one, its strings to -z)
    const B3Mesh * me = &m->lod[0];
    float x0 = 1e9f, x1 = -1e9f;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++)
            if (me->parts[pi].v[i].j[0] == GUITAR_BODY)
                x0 = fminf(x0, me->parts[pi].v[i].p[0]), x1 = fmaxf(x1, me->parts[pi].v[i].p[0]);
    if (x1 - x0 < 0.5f)
        return;
    h->t0 = x1 - 0.40f * (x1 - x0), h->step = (x1 - h->t0) / HUG_K;         // (its body, not its neck)
    for (int k = 0; k < HUG_K; k++)
        h->lo[k] = h->back[k] = 1e9f, h->hi[k] = -1e9f;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < OWN_VC(&me->parts[pi]); i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            const int b = v->j[0];
            if (b == GUITAR_BODY) {
                const int k = v->p[0] < h->t0 ? -1 : (int)((v->p[0] - h->t0) / h->step);
                if (k >= 0 && k < HUG_K)
                    h->lo[k] = fminf(h->lo[k], v->p[1]), h->hi[k] = fmaxf(h->hi[k], v->p[1]), h->back[k] = fminf(h->back[k], -v->p[2]);
            } else if (((b >= 1 && b <= 4) || b == 15 || b == 18 || (b >= 29 && b <= 32)) && v->n[2] < -0.25f) {
                const int x = (int)((v->p[0] + 0.24f) / 0.04f), y = (int)((v->p[1] - 0.45f) / 0.05f);
                if (v->p[0] > -0.24f && x < NX && v->p[1] > 0.45f && y < NY && (!best[y * NX + x] || v->p[2] < best[y * NX + x]->p[2]))
                    best[y * NX + x] = v;
            }
        }
    // (a slice with no corner in it, and a back that's a corner or two: as those beside them)
    float lo[HUG_K], hi[HUG_K], bk[HUG_K];
    for (int k = 0; k < HUG_K; k++) {
        lo[k] = bk[k] = 1e9f, hi[k] = -1e9f;
        for (int j = k - 2; j <= k + 2; j++)
            if (j >= 0 && j < HUG_K && h->lo[j] < 1e8f)
                lo[k] = fminf(lo[k], h->lo[j]), hi[k] = fmaxf(hi[k], h->hi[j]), bk[k] = fminf(bk[k], h->back[j]);
        if (lo[k] > 1e8f)
            return;
    }
    memcpy(h->lo, lo, sizeof(lo)), memcpy(h->hi, hi, sizeof(hi)), memcpy(h->back, bk, sizeof(bk));
    for (int i = 0; i < NX * NY && h->n < HUG_AT; i++)
        if (best[i]) {
            const B3Vert * v = best[i];
            memcpy(h->at[h->n].p, v->p, 12);
            for (int k = 0; k < 3; k++)
                h->at[h->n].j[k] = v->j[k] < m->nbones ? v->j[k] : 0;
            h->at[h->n].w[1] = v->w[1] / 255.0f, h->at[h->n].w[2] = v->w[2] / 255.0f, h->at[h->n].w[0] = 1 - h->at[h->n].w[1] - h->at[h->n].w[2];
            h->n++;
        }
    h->ok = h->n >= 12 ? 1 : -1;
}

// both arms after the instrument, moved by v: where that has them (N: each one's upper arm, forearm and palm). False: an arm that can't reach, or an elbow folded further than `fold` degrees
static bool hug_arms(const Band3D * m, float (*M)[12], const float v[3], float fold, float N[2][3][12], ArmIK ik[2])
{
    for (int s = 0; s < 2; s++) {
        const int B = s ? RARM_BICEP : ARM_BICEP;
        const float (*j)[3] = s ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
        float elbow[3];
        for (int k = 0; k < 3; k++)
            memcpy(N[s][k], M[B + k], sizeof(N[s][k]));
        N[s][2][3] += v[0], N[s][2][7] += v[1], N[s][2][11] += v[2];
        xf(M[B + 1], j[1], elbow);
        if (!arm_ik(j, M[B], M[B + 1], N[s][2], M[B], &ik[s], elbow))
            return false;
        for (int k = 0; k < 3; k++)
            arm_ik_move(N[s][k], &ik[s], k);
        if (rot_between(N[s][0], N[s][1]) > fold)
            return false;
    }
    return true;
}

static void hold_close(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_NOHUG") != NULL;              // tests: the instrument where the captures hang it
#else
    off = 0;
#endif
    if (off || m->nbones != 128 || !(strstr(m->name, "guitarist") || strstr(m->name, "bassist")))
        return;
    if (!m->bcen_ok)
        bcen_init(m);
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (!m->rfing_done) {
        m->rfing_done = true;
        rarm_fingers(m);
    }
    if (m->arm_ok <= 0 || m->rarm_ok <= 0)
        return;
    struct Hug * h = m->hug;
    if (!h) {
        if (!(h = m->hug = calloc(1, sizeof(*h))))
            return;
        hug_init(m, h);
    }
    static const float I3[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float inv[12];
    if (h->ok <= 0 || !rel34(M[GUITAR_BODY], I3, inv))
        return;
#ifndef __vita__
    static int all_ = -1;
    if (all_ < 0)
        all_ = getenv("GHV_HUGALL") != NULL;            // tests: every place's own
#endif
    float gap = 1e9f;
    for (int i = 0; i < h->n; i++) {
        float p[3] = {0, 0, 0}, g[3];
        for (int k = 0; k < 3; k++)
            if (h->at[i].w[k] > 0.01f) {
                float q[3];
                xf(M[h->at[i].j[k]], h->at[i].p, q);
                for (int c = 0; c < 3; c++)
                    p[c] += q[c] * h->at[i].w[k];
            }
        xf(inv, p, g);
        const float w = g[1];
        const int k = g[0] < h->t0 ? -1 : (int)((g[0] - h->t0) / h->step);
        if (k >= 0 && k < HUG_K && w > h->lo[k] - 0.005f && w < h->hi[k] + 0.005f) {
#ifndef __vita__
            if (all_)
                fprintf(stderr, "hugat %s t%.3f bone %d at %.2f %.2f %.2f slice %d across %.3f gap %.3f\n", m->name, d->stamp, h->at[i].j[0], h->at[i].p[0], h->at[i].p[1], h->at[i].p[2], k, w,
                        h->back[k] + g[2]);
#endif
            gap = fminf(gap, h->back[k] + g[2]);
        }
    }
    const float want = gap > 1e8f ? 0 : gap > 0.006f ? fminf(0.15f, (gap - 0.006f) * (1 - smooth01(gap, 0.17f, 0.26f))) : gap < 0 ? fmaxf(-0.11f, gap) : 0;
    const double dt = d->stamp - h->t;
    h->t = d->stamp;
    h->in += (want - h->in) * (dt < 0 || dt > 0.4 ? 1 : 1 - expf(-(float)dt * (want < h->in - 0.004f && gap < 0.004f ? 22 : 6)));      // (out of a knee's way at once)
#ifndef __vita__
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_HUGLOG") != NULL;
    if (say)
        fprintf(stderr, "hug %s t%.3f gap %.3f want %.3f in %.3f\n", m->name, d->stamp, gap > 1e8f ? -9.0f : gap, want, h->in);
#endif
    if (fabsf(h->in) < 0.002f && fabsf(h->did) < 0.002f) {
        h->did = 0;
        return;
    }
    const float * G = M[GUITAR_BODY];
    float n[3] = {-G[2], -G[6], -G[10]};
    if (unit3(n) < 0.05f)
        return;
    // as far as both arms can follow, and there from where it was. (An arm a hair too folded for it gave it all up, and had it all back the moment it wasn't: the instrument and both arms went nine
    // centimetres from one frame to the next)
    ArmIK ik[2];
    float N[2][3][12], can = 0, v[3];
    for (int go = 0; go < 3 && can == 0; go++) {
        const float by = h->in * (1 - go * 0.35f);
        for (int c = 0; c < 3; c++)
            v[c] = -n[c] * by;
        if (hug_arms(m, M, v, 150, N, ik))
            can = by;
    }
    const bool fresh = dt < 0 || dt > 0.4;
    const float most = fresh ? 9 : (float)(dt * 60) * (can < 0 && can < h->did ? 0.035f : fabsf(can) < fabsf(h->did) ? 0.016f : 0.009f), go = can - h->did;
    h->did += go > most ? most : go < -most ? -most : go;
    if (fabsf(h->did) < 0.002f)
        return;
    for (int c = 0; c < 3; c++)
        v[c] = -n[c] * h->did;
    if (!hug_arms(m, M, v, 176, N, ik)) {
        h->did = 0;
        return;
    }
    for (int b = GUITAR_BODY; b < GUITAR_BODY + 10; b++)
        M[b][3] += v[0], M[b][7] += v[1], M[b][11] += v[2];
    for (int s = 0; s < 2; s++) {
        for (int k = 0; k < 3; k++)
            memcpy(M[(s ? RARM_BICEP : ARM_BICEP) + k], N[s][k], sizeof(N[s][k]));
        for (int i = 0; i < (s ? m->nrfing : m->nfing); i++) {
            float * o = M[s ? m->rfing[i] : m->fing[i]];
            o[3] += v[0], o[7] += v[1], o[11] += v[2];
            arm_ik_move(o, &ik[s], 2);
        }
    }
}

static void strum_grip(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    // (every frame, not only in a moment: the playing loop's own pick hand is as loose - flat over the pickups, a
    // thumb up, a finger pointing: "the hands are still fucked")
    bool moment = d->live && (d->fb == BAND3D_LIVE || d->fa == BAND3D_LIVE);
    static int moment_only = -1;
#ifndef __vita__
    if (moment_only < 0)
        moment_only = getenv("GHV_GRIPMOMENT") != NULL;      // tests: in moments only, as before
#else
    moment_only = 0;
#endif
    if ((moment_only && !moment) || m->nbones != 128 || !m->mats || !(strstr(m->name, "guitarist") || strstr(m->name, "bassist")))
        return;
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (m->rarm_ok < 0 || m->arm_ok < 0)
        return;
    if (!m->grip_ok)
        grip_init(m);
    if (m->grip_ok < 0)
        return;
    float w = (moment_only ? (d->fa == BAND3D_LIVE ? 1 : d->wb) : 1) * 0.85f;   // (not a fist: a pick held, the rest easy)
#ifndef __vita__
    if (getenv("GHV_GRIPLOG"))
        fprintf(stderr, "grip %s t%.3f fa%d w %.2f bones", m->name, d->stamp, d->fa, w);
    if (getenv("GHV_GRIPLOG")) {
        for (int i = 0; i < m->nfing; i++)
            fprintf(stderr, " %d", m->grip_bone[i]);
        fputc('\n', stderr);
    }
#endif
    w = w < 0 ? 0 : w > 1 ? 1 : w;
    for (int i = 0; i < m->nfing; i++) {
        if (m->grip_thumb >= 0 && i / 3 == m->grip_thumb && m->nfing % 3 == 0)
            continue;
        float S[12], * o = M[m->grip_bone[i]];
        mat_mul34(M[RARM_PALM], m->grip[i], S);
        for (int k = 0; k < 12; k++)
            o[k] += (S[k] - o[k]) * w;
    }
    // the thumb onto the pick: its tip swung (about its base) to the side of the nearest finger's middle joint, as a
    // pick is held between them (left as the clip had it, it pointed down the strings)
    if (m->grip_thumb >= 0 && m->nfing % 3 == 0) {
        int t0 = m->grip_bone[m->grip_thumb * 3], t2 = m->grip_bone[m->grip_thumb * 3 + 2], near_ch = -1;
        float best = 1e9f;
        for (int ch = 0; ch < m->nfing / 3; ch++) {
            if (ch == m->grip_thumb)
                continue;
            const float * a = m->bcen[m->grip_bone[ch * 3]], * b = m->bcen[t0];
            float dd = (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
            if (dd < best)
                best = dd, near_ch = ch;
        }
        if (near_ch >= 0) {
            float piv[3], tip[3], tg[3];
            xf(M[t0], m->bcen[t0], piv);
            xf(M[t2], m->bcen[t2], tip);
            xf(M[m->grip_bone[near_ch * 3 + 1]], m->bcen[m->grip_bone[near_ch * 3 + 1]], tg);
            float u[3] = {tip[0] - piv[0], tip[1] - piv[1], tip[2] - piv[2]}, v[3] = {tg[0] - piv[0], tg[1] - piv[1], tg[2] - piv[2]};
            float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (ul > 0.01f && vl > 0.01f) {
                for (int c = 0; c < 3; c++)
                    u[c] /= ul, v[c] /= vl;
                float ax[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
                float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
                if (sn > 1e-4f) {
                    float a = fminf(atan2f(sn, cs), 1.2f) * w;    // (70 degrees at most)
                    for (int c = 0; c < 3; c++)
                        ax[c] /= sn;
                    float ca = cosf(a), sa = sinf(a), tc = 1 - ca;
                    float R[9] = {tc * ax[0] * ax[0] + ca, tc * ax[0] * ax[1] - sa * ax[2], tc * ax[0] * ax[2] + sa * ax[1],
                                  tc * ax[0] * ax[1] + sa * ax[2], tc * ax[1] * ax[1] + ca, tc * ax[1] * ax[2] - sa * ax[0],
                                  tc * ax[0] * ax[2] - sa * ax[1], tc * ax[1] * ax[2] + sa * ax[0], tc * ax[2] * ax[2] + ca};
                    for (int k = 0; k < 3; k++) {
                        float * o = M[m->grip_bone[m->grip_thumb * 3 + k]], n_[12];
                        for (int r = 0; r < 3; r++) {
                            for (int c = 0; c < 3; c++)
                                n_[r * 4 + c] = R[r * 3] * o[c] + R[r * 3 + 1] * o[4 + c] + R[r * 3 + 2] * o[8 + c];
                            n_[r * 4 + 3] = R[r * 3] * (o[3] - piv[0]) + R[r * 3 + 1] * (o[7] - piv[1]) + R[r * 3 + 2] * (o[11] - piv[2]) + piv[r];
                        }
                        memcpy(o, n_, sizeof(n_));
                    }
                }
            }
        }
    }
}

// two lamps' edges: how much an edge on a lamp's own side takes of it (over what the light from behind gives it), how much wider than one colour's the line is, and how much stronger that and the light
// from their outside are
#define EDGE_SIDE 0.8f
#define EDGE_WIDE 0.6f
#define EDGE_K 1.6f
#define SIDE_K 1.25f
#ifdef POSE_SIMD
typedef struct {
    V4 L[3], L2[3], E[3], Bk[3], H[3], bot[3], span[3], rimc[3], sidec[3];
    V4 fill, lift, hemi, hemi1, side_k, spec, rim_any, rim_any1, fillc[3], Z[3], zc[3], A[3], rimd[3];
    bool back, shine, zap, two;
    uint32_t ta;
} PoseLight;

// one part; T: each bone's matrix by columns. *lo the lowest point so far, fby the feet's (NULL: not wanted); mat what
// it's painted with (kind 0: its picture as it is)
static void pose_part4(const B3Vert * v, int vc, const V4 (*T)[4], float nscale, const PoseLight * q, const PartMat * mat,
                       float * o, uint32_t * col, float * lo, float * fby)
{
    const bool paint = mat->kind != 0;
    const V4 two = v4s(2), three = v4s(3), mpos = v4s(1 + mat->pos), miw = v4s(mat->iw), mn1 = v4s(mat->n1), mea = v4s(mat->ea),
             meb = v4s(mat->eb), mx0 = v4s(0.149f), msp = v4s(mat->sp);
    V4 mtr[3], mup[3], mdn[3], meg[3], mfe[3];
    for (int k = 0; k < 3; k++) {
        mtr[k] = v4s(mat->tr[k]), mup[k] = v4s(1 - mat->tr[k]), mdn[k] = v4s(mat->dk[k] - mat->tr[k]);
        meg[k] = v4s(mat->eg[k]), mfe[k] = v4s(mat->f[k] - mat->eg[k]);
    }
    const V4 zero = v4s(0), one = v4s(1), top = v4s(255), cell = v4s(CELL_H), half = v4s(0.5f), ns = v4s(nscale);
    V4 low = v4s(*lo);
    for (int i = 0; i < vc; i += 4, v += 4, o += 12, col += 4) {
        const int n = vc - i < 4 ? vc - i : 4;
        V4 P[4], N[4];
#ifdef __arm__
        __builtin_prefetch(v + 8);
        __builtin_prefetch((const char *)(v + 8) + 64);
#endif
        for (int k = 0; k < 4; k++) {
            if (k >= n) {
                P[k] = P[n - 1], N[k] = N[n - 1];
                continue;
            }
            const B3Vert * w = v + k;
            const V4 p = *(const V4u *)w->p, m = *(const V4u *)w->n;    // (n's fourth: the texture place, unused)
            const V4 * R = T[w->j[0]];
            V4 a = R[0] * V4SH(p, p, 0, 0, 0, 0) + R[1] * V4SH(p, p, 1, 1, 1, 1) + R[2] * V4SH(p, p, 2, 2, 2, 2) + R[3];
            if (w->w[1]) {
                const V4 * Q = T[w->j[1]];
                float w1 = w->w[1] * (1 / 255.0f), w2 = w->w[2] * (1 / 255.0f);
                a = a * v4s(1 - w1 - w2) + v4s(w1) * (Q[0] * V4SH(p, p, 0, 0, 0, 0) + Q[1] * V4SH(p, p, 1, 1, 1, 1) + Q[2] * V4SH(p, p, 2, 2, 2, 2) + Q[3]);
                if (w->w[2]) {
                    const V4 * U = T[w->j[2]];
                    a += v4s(w2) * (U[0] * V4SH(p, p, 0, 0, 0, 0) + U[1] * V4SH(p, p, 1, 1, 1, 1) + U[2] * V4SH(p, p, 2, 2, 2, 2) + U[3]);
                }
            }
            P[k] = a;
            N[k] = R[0] * V4SH(m, m, 0, 0, 0, 0) + R[1] * V4SH(m, m, 1, 1, 1, 1) + R[2] * V4SH(m, m, 2, 2, 2, 2);
        }
        for (int k = 0; k < n; k++)
            *(V4u *)(o + k * 3) = P[k];
        // by component: x of the four, y of the four, z of the four
        V4 a = V4SH(N[0], N[1], 0, 4, 1, 5), b = V4SH(N[2], N[3], 0, 4, 1, 5);
        V4 nx = V4SH(a, b, 0, 1, 4, 5) * ns, ny = V4SH(a, b, 2, 3, 6, 7) * ns;
        V4 nz = V4SH(V4SH(N[0], N[1], 2, 6, 2, 6), V4SH(N[2], N[3], 2, 6, 2, 6), 0, 1, 4, 5) * ns;
        V4 y = V4SH(V4SH(P[0], P[1], 1, 5, 1, 5), V4SH(P[2], P[3], 1, 5, 1, 5), 0, 1, 4, 5);
        low = v4min(low, y);
        if (fby)
            for (int k = 0; k < n; k++) {
                int jb = v[k].j[0], sd = jb == 17 || jb == 25 ? 0 : jb == 20 || jb == 26 ? 1 : -1;
                if (sd >= 0 && o[k * 3 + 1] < fby[sd])
                    fby[sd] = o[k * 3 + 1];
            }
        V4 nl = half + nx * q->L[0] + ny * q->L[1] + nz * q->L[2];
        V4 up = q->hemi1 + q->hemi * ny, amb = q->fill * up;
        V4 lit = (q->fill + q->lift * nl * nl) * up;
        V4 n2 = v4max(nx * q->L2[0] + ny * q->L2[1] + nz * q->L2[2], zero);
        V4 side = n2 * n2 * q->side_k;
        V4 ed = nx * q->E[0] + ny * q->E[1] + nz * q->E[2];
        ed = one - v4max(ed, -ed);
        V4 e2 = ed * ed, rim = e2 * e2 * ed, far_ = zero;
        if (q->two) {
            // (each side's edges in its own lamp's colour, and lit from that side as well as from behind)
            const V4 rs = nx * q->A[0] + ny * q->A[1] + nz * q->A[2];
            far_ = v4min(v4max(half + v4s(0.9f) * rs, zero), one);
            rim += (e2 * e2 - rim) * v4s(EDGE_WIDE);
            rim *= q->rim_any + q->rim_any1 * v4min(v4max(nx * q->Bk[0] + ny * q->Bk[1] + nz * q->Bk[2], zero) + v4s(EDGE_SIDE) * v4max(rs, -rs), one);
        } else if (q->back)
            rim *= q->rim_any + q->rim_any1 * v4min(v4max(nx * q->Bk[0] + ny * q->Bk[1] + nz * q->Bk[2], zero), one);
        V4 sh = zero;
        if (q->shine) {
            V4 h = v4max(nx * q->H[0] + ny * q->H[1] + nz * q->H[2], zero);
            h *= h, h *= h, h *= h, h *= h;
            sh = q->spec * h;
        }
        // (a flash close by: on what's turned its way, hardest along the edges there)
        V4 zp = zero;
        if (q->zap) {
            zp = v4min(v4max(nx * q->Z[0] + ny * q->Z[1] + nz * q->Z[2] + v4s(0.18f), zero), one);
            zp = zp * (v4s(0.62f) * zp + v4s(1.1f) * e2);
        }
        V4 g = v4min(v4max(y, zero), cell);
        I4 c[3];
#ifndef __vita__
        // (and what of it gets in there: ao_make)
        const int o3 = n > 3 ? 3 : n - 1;
        const V4 open = one - (V4){v[0].j[3], v[n > 1 ? 1 : 0].j[3], v[n > 2 ? 2 : n - 1].j[3], v[o3].j[3]} * v4s(1 / 255.0f);
#else
        const V4 open = one;
#endif
        if (paint) {
            // World Tour's SkinShader (mat_set): the light's ramp from where the key turns, the outline's colour
            V4 t = nl + nl - mpos;
            const I4 day = (I4)(t > zero);
            t = v4min(v4max(t, -t) * miw, one);
            t = t * t * (three - two * t);
            V4 u = v4min((one - ed) * mn1, one), f = mx0 + u * (mea + meb * u);
            f = f * f * (three - two * f);
            const V4 shine = sh * msp;
            for (int k = 0; k < 3; k++) {
                const V4 ramp = mtr[k] + t * v4sel(day, mup[k], mdn[k]), alb = meg[k] + f * mfe[k];
                V4 e = ((lit + amb * q->fillc[k]) * ramp * alb + shine) * (q->bot[k] + q->span[k] * g) +
                       (rim * (q->rimc[k] + far_ * q->rimd[k]) + side * q->sidec[k] + zp * q->zc[k]) * alb;
                c[k] = __builtin_convertvector(v4min(v4max(e * open, zero), top), I4);
            }
        } else
            for (int k = 0; k < 3; k++) {
                V4 e = (lit + sh + amb * q->fillc[k]) * (q->bot[k] + q->span[k] * g) + rim * (q->rimc[k] + far_ * q->rimd[k]) + side * q->sidec[k] + zp * q->zc[k];
                c[k] = __builtin_convertvector(v4min(v4max(e * open, zero), top), I4);
            }
        I4 rgb = c[0] | c[1] << 8 | c[2] << 16;
        for (int k = 0; k < n; k++) {
            uint32_t wa = v[k].w[3];
            col[k] = (uint32_t)rgb[k] | (wa == 255 ? q->ta : q->ta * wa / 255) << 24;
        }
    }
    for (int k = 0; k < 4; k++)
        if (low[k] < *lo)
            *lo = low[k];
}
#endif

#if defined(POSE_SIMD) && defined(__arm__) && defined(__ARM_NEON) && !defined(__clang__)
#define POSE_NEON 1
#include "pose_neon.inc"
#endif

static void pose_model_inner(Band3D * m, const Band3DDraw * d, int buf, Scratch * sc);
static bool acc_ok(const Band3D * m, int b);

#ifndef __vita__
#include "strap.inc"
#include "ao.inc"

// A struck string rings: bowed from nut to bridge, one way and the other quicker than the picture can show, and wider for it, dying away. They were drawn lines: in a close shot of the picking hand
// nothing it crossed moved. Which ones: the frets' (a lane a string; a chord's all from its lowest up)
static void strings_ring(Band3D * m, const Band3DDraw * d)
{
    B3Mesh * me = &m->lod[0];
    if (!me->str.y || me->str.part >= me->nparts || (d->ring < 0.02f && !me->str.moved))
        return;
    static const uint8_t six[5] = {0, 1, 2, 4, 5}, four[5] = {0, 1, 1, 2, 3};
    int low = 0, many = 0;
    for (int l = 4; l >= 0; l--)
        if (d->ring_frets & (1 << l))
            low = l, many++;
    const int n = me->str.n, from = n == 4 ? four[low] : six[low], to = many < 2 ? from : n == 4 ? from + 1 : from + (many == 2 ? 2 : 4);
    B3Vert * v = me->parts[me->str.part].v + me->str.v0;
    const float * y = me->str.y;
    for (int s = 0; s < n; s++) {
        const float a = s >= from && s <= to && d->ring >= 0.02f ? d->ring : 0, thick = 1 - 0.45f * s / (n - 1);          // (the low ones swing wider)
        const float by = a * (n == 4 ? 0.0036f : 0.0025f) * thick * sinf((float)fmod(d->stamp * (37.0 + 5.3 * s), 1.0) * 6.2832f);
        for (int q = 1; q < STRING_SEG; q++) {
            const int i = (s * (STRING_SEG + 1) + q) * 2;
            const float bow = sinf(3.14159265f * q / STRING_SEG), mid = (y[i] + y[i + 1]) / 2, half = (y[i + 1] - y[i]) / 2 * (1 + 1.1f * a * bow);
            v[i].p[1] = mid - half + by * bow, v[i + 1].p[1] = mid + half + by * bow;
        }
    }
    me->str.moved = d->ring >= 0.02f;
}
#endif

// Hair with a weight to it. World Tour's hair bones (95-103) are another performer's in most of the captures and broke the strands, so they've ridden on the head, and a headbanger's mane was
// a helmet. Each corner of it's on both the head and one of them, so a turn of those about the top of the skull bends it with no seam: how far is a pendulum's, hung there, a hand long:
// left behind as the head goes, past it as it stops, and straight down from a head that's bowed. The lower a strand hangs, the more of it it has
static void hair_swing(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    enum { HEAD = 6, LEN = 24 };
    static int off = -1;
    if (off < 0)
#ifndef __vita__
        off = getenv("GHV_STIFFHAIR") != NULL;          // tests: as before
#else
        off = 0;
#endif
    if (off || m->nbones < 128 || !m->bcen_ok)
        return;
    bool any = false;
    for (int b = 95; b <= 103; b++)
        any |= acc_ok(m, b);
    if (!any)
        return;
    const float * H = M[HEAD], len = LEN / 100.0f, c[3] = {m->bcen[HEAD][0], m->bcen[HEAD][1] + 0.05f, m->bcen[HEAD][2]}, r[3] = {0, -0.985f, 0.17f};
    float C[3], dir[3], want[3];
    for (int i = 0; i < 3; i++) {
        C[i] = H[i * 4] * c[0] + H[i * 4 + 1] * c[1] + H[i * 4 + 2] * c[2] + H[i * 4 + 3];
        dir[i] = H[i * 4] * r[0] + H[i * 4 + 1] * r[1] + H[i * 4 + 2] * r[2];
    }
    dir[1] -= 0.55f;            // (its own weight against how it's combed)
    const float dl = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]) + 1e-6f;
    for (int i = 0; i < 3; i++)
        want[i] = C[i] + dir[i] / dl * len;
    float * x = m->hair.x, * v = m->hair.v, * was = m->hair.was;
    const double gap = d->stamp - m->hair.t;
    const float jump = fabsf(want[0] - was[0]) + fabsf(want[1] - was[1]) + fabsf(want[2] - was[2]);
    if (!m->hair.on || d->fresh || gap < 0 || gap > 0.25 || jump > 0.7f) {
        memcpy(x, want, sizeof(want)), memcpy(was, want, sizeof(want));
        v[0] = v[1] = v[2] = 0;
        m->hair.on = true;
    } else if (gap > 1e-5) {
        const int n = 1 + (int)(gap * 150);
        const float h = (float)gap / n, w = 12.5f, loss = 2 * 0.24f * w;
        for (int k = 1; k <= n; k++) {
            const float u = (float)k / n;
            for (int i = 0; i < 3; i++) {
                v[i] += (w * w * (was[i] + (want[i] - was[i]) * u - x[i]) - loss * v[i]) * h;
                x[i] += v[i] * h;
            }
        }
        memcpy(was, want, sizeof(want));
    }
    m->hair.t = d->stamp;
    // which way it hangs, in the head's own axes, against how it was combed
    float q[3], l[3];
    for (int i = 0; i < 3; i++)
        q[i] = x[i] - C[i];
    for (int i = 0; i < 3; i++)
        l[i] = H[i] * q[0] + H[4 + i] * q[1] + H[8 + i] * q[2];
    float ax[3] = {r[1] * l[2] - r[2] * l[1], r[2] * l[0] - r[0] * l[2], r[0] * l[1] - r[1] * l[0]};
    const float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = r[0] * l[0] + r[1] * l[1] + r[2] * l[2];
    if (sn < 1e-6f)
        return;
    for (int i = 0; i < 3; i++)
        ax[i] /= sn;
    const float most = 0.52f, a = most * tanhf(atan2f(sn, cs) / most);
#ifndef __vita__
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_HAIRLOG") != NULL;
    if (say)
        fprintf(stderr, "hair %s t%.3f %.1f deg\n", m->name, d->stamp, a * 57.3f);
#endif
    for (int b = 95; b <= 103; b++) {
        if (!acc_ok(m, b))
            continue;
        float k = (c[1] + 0.03f - m->bcen[b][1]) / 0.15f;
        k = k < 0.15f ? 0.15f : k > 1.2f ? 1.2f : k;
        if (m->bcen[b][2] < -0.07f)
            k *= 0.6f;          // (a fringe: not into their eyes)
        const float co = cosf(a * k), si = sinf(a * k), t = 1 - co;
        float S[12] = {t * ax[0] * ax[0] + co, t * ax[0] * ax[1] - si * ax[2], t * ax[0] * ax[2] + si * ax[1], 0,
                       t * ax[0] * ax[1] + si * ax[2], t * ax[1] * ax[1] + co, t * ax[1] * ax[2] - si * ax[0], 0,
                       t * ax[0] * ax[2] - si * ax[1], t * ax[1] * ax[2] + si * ax[0], t * ax[2] * ax[2] + co, 0};
        for (int i = 0; i < 3; i++)
            S[i * 4 + 3] = c[i] - S[i * 4] * c[0] - S[i * 4 + 1] * c[1] - S[i * 4 + 2] * c[2];
        float o[12];
        mat_mul34(H, S, o);
        memcpy(M[b], o, sizeof(o));
    }
}

static void cross3(const float a[3], const float b[3], float o[3]);
static bool mesh_joint(const Band3D * m, int a, int b, float out[3]);
static void arm_move(float * o, const float R[9], const float from[3], const float to[3]);

// What they wear that hangs: a wrap, a kilt and its chain, the tails of a coat. Its bones went with the body and the thighs to the degree; each has a weight now as the hair has, hung from
// where it's sewn on: left behind, past, and still. Not into the legs: what would take it in towards them is a quarter of what takes it out
static void cloth_swing(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static int off = -1;
    if (off < 0)
#ifndef __vita__
        off = getenv("GHV_STIFFCLOTH") != NULL;         // tests: as before
#else
        off = 0;
#endif
    if (off || m->nbones < 128 || !m->bcen_ok)
        return;
    float hips[3];
    xf(M[1], m->bcen[1], hips);
    for (int i = 0; i < 8; i++) {
        const int b = 104 + i;
        __typeof__(m->hang[0]) * h = &m->hang[i];
        if (!h->ok) {
            h->ok = -1;
            if (!acc_ok(m, b) || m->arm_rides[i])
                continue;
            // what it's sewn to: the one of the body's bones it shares the most skin with
            static const int8_t body[] = {1, 2, 3, 4, 15, 18};
            float most[20] = {0}, arms = 0, low = 9;
            const B3Mesh * me = &m->lod[0];
            for (int p = 0; p < me->nparts; p++)
                for (int k = 0; k < me->parts[p].vc; k++) {
                    const B3Vert * v = &me->parts[p].v[k];
                    int w = 0;
                    for (int q = 0; q < 3; q++)
                        w += v->j[q] == b ? v->w[q] : 0;
                    if (w < 20)
                        continue;
                    if (v->p[1] < low)
                        low = v->p[1];
                    for (int q = 0; q < 3; q++)
                        if (v->j[q] != b && v->w[q]) {
                            if (v->j[q] < 20)
                                most[v->j[q]] += v->w[q];
                            if ((v->j[q] >= 7 && v->j[q] <= 14) || (v->j[q] >= 21 && v->j[q] <= 28))
                                arms += v->w[q];
                        }
                }
            int of = -1;
            for (size_t k = 0; k < sizeof(body); k++)
                if (most[body[k]] > (of < 0 ? 0 : most[of]))
                    of = body[k];
            if (of < 0 || arms > most[of] || !mesh_joint(m, of, b, h->top) || h->top[1] - low < 0.07f)
                continue;               // (on an arm; or nothing that hangs)
            for (int c = 0; c < 3; c++)
                h->tip[c] = m->bcen[b][c];
            h->tip[1] = low;
            h->ok = 1;
#ifndef __vita__
            if (getenv("GHV_HAIRLOG"))
                fprintf(stderr, "hangs %s %d from %d, %.0f cm\n", m->name, b, of, (h->top[1] - low) * 100);
#endif
        }
        if (h->ok < 0)
            continue;
        float top[3], want[3];
        xf(M[b], h->top, top);
        xf(M[b], h->tip, want);
        const double gap = d->stamp - h->t;
        const float jump = fabsf(want[0] - h->was[0]) + fabsf(want[1] - h->was[1]) + fabsf(want[2] - h->was[2]);
        if (!h->on || d->fresh || gap < 0 || gap > 0.25 || jump > 0.8f) {
            memcpy(h->x, want, sizeof(want)), memcpy(h->was, want, sizeof(want));
            h->v[0] = h->v[1] = h->v[2] = 0, h->on = true;
        } else if (gap > 1e-5) {
            const int n = 1 + (int)(gap * 150);
            const float dt = (float)gap / n, w = 10.0f, loss = 2 * 0.22f * w;
            for (int k = 1; k <= n; k++)
                for (int c = 0; c < 3; c++) {
                    h->v[c] += (w * w * (h->was[c] + (want[c] - h->was[c]) * k / n - h->x[c]) - loss * h->v[c]) * dt;
                    h->x[c] += h->v[c] * dt;
                }
            memcpy(h->was, want, sizeof(want));
        }
        h->t = d->stamp;
        float off_[3], out[3] = {want[0] - hips[0], 0, want[2] - hips[2]}, a[3], e[3];
        const float ol = sqrtf(out[0] * out[0] + out[2] * out[2]);
        for (int c = 0; c < 3; c++)
            off_[c] = h->x[c] - want[c];
        if (ol > 0.03f) {
            const float in = (off_[0] * out[0] + off_[2] * out[2]) / ol;
            if (in < 0)
                off_[0] -= 0.75f * in * out[0] / ol, off_[2] -= 0.75f * in * out[2] / ol;
        }
        for (int c = 0; c < 3; c++)
            a[c] = want[c] - top[c], e[c] = a[c] + off_[c];
        float ax[3];
        cross3(a, e, ax);
        const float sn = unit3(ax), cs = dot3(a, e);
        if (sn < 1e-7f)
            continue;
        const float most = 0.34f, an = most * tanhf(atan2f(sn, cs) / most), co = cosf(an), si = sinf(an), t = 1 - co;
        const float R[9] = {t * ax[0] * ax[0] + co, t * ax[0] * ax[1] - si * ax[2], t * ax[0] * ax[2] + si * ax[1], t * ax[0] * ax[1] + si * ax[2], t * ax[1] * ax[1] + co,
                            t * ax[1] * ax[2] - si * ax[0], t * ax[0] * ax[2] - si * ax[1], t * ax[1] * ax[2] + si * ax[0], t * ax[2] * ax[2] + co};
        arm_move(M[b], R, top, top);
    }
}

#include <time.h>
static double real_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

// 60ths of a second since this was last eased: past 60 fps a step a pose ran fast (game.c's real_step)
static float pose_step(const Band3D * m, double * last)
{
    double d = (m->pose_t - *last) * 60;
    *last = m->pose_t;
    if (d > 0.85 && d < 1.2)
        return 1;
    return d > 4 ? 4 : d < 0.02 ? 0.02f : (float)d;
}

// ------------------------------------------------------------------------------------------- feet on the floor
// World Tour's clips don't pose the feet: the foot's bones ride the shin, stiff, and where the foot is to be - and how it's
// turned, up to 44 degrees from that - is in two bones of their own (93 and 94), the leg bent to reach them as the clip
// plays. Never read here: every shoe was stuck to its shin, slid 10 to 40 metres a minute, and heels went 9 cm into the
// floor. The feet are where their targets are now, and each that comes down stays where it came down (another body's
// capture, two clips mixed: a centimetre or two of slide is left in them), its leg bending while the body goes on moving
// over it, till the clip lifts it or it's been left too far behind: then it steps
static const int LEG[2] = {15, 18}, FOOT[2] = {17, 20}, TOE[2] = {25, 26}, FOOT_AT[2] = {93, 94};

// the feet put where their targets are (the toes as they are on the foot)
static void feet_on_targets(float (*M)[12])
{
    for (int k = 0; k < 2; k++) {
        float D[12], t[12];
        if (!mat_carry(M[FOOT_AT[k]], M[FOOT[k]], D))
            continue;
        mat_mul34(D, M[TOE[k]], t);
        memcpy(M[TOE[k]], t, sizeof(t));
        memcpy(M[FOOT[k]], M[FOOT_AT[k]], sizeof(t));
    }
}

// The leg's reach: from its hip to where the ankle's wanted. Short of straight by a hair, and only there eased
static bool leg_ik(const float j[3][3], const float * B, const float * F, const float want[3], const float fwd[3], ArmIK * k_)
{
    float ank[3], ua[3], ub[3], d[3], u[3], pe[3];
    xf(B, j[0], k_->b0);
    xf(F, j[1], k_->f0);
    xf(F, j[2], ank);
    memcpy(k_->shoulder, k_->b0, sizeof(k_->shoulder));
    memcpy(k_->h0, ank, sizeof(k_->h0));
    for (int c = 0; c < 3; c++)
        ua[c] = k_->f0[c] - k_->b0[c], ub[c] = ank[c] - k_->f0[c], d[c] = want[c] - k_->b0[c];
    const float a = sqrtf(ua[0] * ua[0] + ua[1] * ua[1] + ua[2] * ua[2]), b = sqrtf(ub[0] * ub[0] + ub[1] * ub[1] + ub[2] * ub[2]);
    const float L = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (a < 0.1f || b < 0.1f || L < 0.1f)
        return false;
    const float soft = (a + b) * 0.015f, knee = (a + b) * 0.998f - soft;
    float Lc = L > knee ? knee + soft * (1 - expf(-(L - knee) / soft)) : L;
    const float lo = fabsf(a - b) + 0.05f;
    Lc = Lc < lo ? lo : Lc;
    float pl = 0, fd = 0, fl = 0;
    for (int c = 0; c < 3; c++)
        u[c] = d[c] / L;
    // which way it's bent: off the line from hip to ankle the pose itself has, and that turned with the line (it was measured off the new line: a foot held a hand's breadth from
    // where the pose has it, and the knee was over on the other side of it from one frame to the next - 13 to 26 cm, on a leg nearly straight)
    float own[3], ol = 0, pd = 0, po[3], T[9];
    for (int c = 0; c < 3; c++)
        own[c] = ank[c] - k_->b0[c], ol += own[c] * own[c], fd += fwd[c] * u[c];
    ol = sqrtf(ol);
    for (int c = 0; c < 3; c++)
        own[c] = ol > 0.05f ? own[c] / ol : u[c], pd += ua[c] * own[c];
    for (int c = 0; c < 3; c++)
        po[c] = ua[c] - own[c] * pd;
    turn_between(own, u, T);
    float f[3];
    for (int c = 0; c < 3; c++) {
        pe[c] = T[c * 3] * po[0] + T[c * 3 + 1] * po[1] + T[c * 3 + 2] * po[2], f[c] = fwd[c] - u[c] * fd;
        pl += pe[c] * pe[c], fl += f[c] * f[c];
    }
    pl = sqrtf(pl), fl = sqrtf(fl);
    // (a leg nearly straight: its knee goes forward, whichever side of the line the clip's own millimetres lie)
    float w = (0.03f - pl) / 0.025f, q = 0;
    w = fl < 0.1f ? 0 : w < 0 ? 0 : w > 1 ? 1 : w;
    for (int c = 0; c < 3; c++)
        pe[c] = (pl > 1e-5f ? pe[c] / pl * (1 - w) : 0) + (fl >= 0.1f ? f[c] / fl * w : 0), q += pe[c] * pe[c];
    if (q < 1e-6f)
        return false;
    q = sqrtf(q);
    const float x = (a * a + Lc * Lc - b * b) / (2 * Lc);
    float hh = a * a - x * x;
    hh = hh > 0 ? sqrtf(hh) : 0;
    float va[3], vb[3];
    for (int c = 0; c < 3; c++) {
        k_->e1[c] = k_->b0[c] + u[c] * x + pe[c] / q * hh;
        k_->h1[c] = k_->b0[c] + u[c] * Lc;
        va[c] = k_->e1[c] - k_->b0[c], vb[c] = k_->h1[c] - k_->e1[c];
    }
    turn_between(ua, va, k_->Ra);
    turn_between(ub, vb, k_->Rb);
    return true;
}

// a pose's sole: its lowest point and which that is (raw: a clip's frame, its feet not on their targets yet)
static float sole_low(const Band3D * m, const float (*M)[12], int k, int * by, bool raw)
{
    float lo = 1e9f, p[3];
    for (int i = 0; i < m->sole_n[k]; i++) {
        xf(M[raw ? FOOT_AT[k] : m->sole_b[k][i]], m->sole[k][i], p);
        if (p[1] < lo)
            lo = p[1], *by = i;
    }
    return lo;
}

static int by_float(const void * a, const void * b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

static void feet_init(Band3D * m)
{
    m->legs_ok = -1;
    if (m->nbones < 128 || !m->mats || m->nframes < 8 || !m->lod[0].nparts)
        return;
    static const int leg[2] = {15, 18}, foot[2] = {17, 20}, toe[2] = {25, 26};
    for (int k = 0; k < 2; k++) {
        // its joints, as the frames agree on them (the knee's a hinge: pinned along its axis half way down; the ankle where
        // the shin and the foot's target meet)
        float (*j)[3] = m->leg_j[k];
        float eh = joint_between(m, 1, leg[k], j[0], NULL), ea = joint_between(m, leg[k] + 1, FOOT_AT[k], j[2], NULL);
        float mid[3] = {(j[0][0] + j[2][0]) / 2, (j[0][1] + j[2][1]) / 2, (j[0][2] + j[2][2]) / 2};
        float ek = joint_between(m, leg[k], leg[k] + 1, j[1], mid);
#ifndef __vita__
        if (getenv("GHV_FEETLOG"))
            fprintf(stderr, "legs %s side %d fits %.3f %.3f %.3f hip %.2f %.2f %.2f knee %.2f %.2f %.2f ankle %.2f %.2f %.2f\n", m->name, k, eh, ek, ea, j[0][0],
                    j[0][1], j[0][2], j[1][0], j[1][1], j[1][2], j[2][0], j[2][1], j[2][2]);
#endif
        if (eh > 0.05f || ek > 0.03f || ea > 0.05f || j[0][1] < j[1][1] + 0.2f || j[1][1] < j[2][1] + 0.2f)
            return;
        // its sole: the lowest corner in each fifth of its length, heel to toe
        float z0 = 1e9f, z1 = -1e9f;
        for (int pass = 0; pass < 2; pass++) {
            float lo[5] = {1e9f, 1e9f, 1e9f, 1e9f, 1e9f};
            for (int pi = 0; pi < m->lod[0].nparts; pi++) {
                const B3Part * p = &m->lod[0].parts[pi];
                for (int i = 0; i < p->vc; i++) {
                    if (ROUND_IN(p, i))
                        continue;
                    const B3Vert * v = &p->v[i];
                    if ((v->j[0] != foot[k] && v->j[0] != toe[k]) || v->p[1] > 0.2f)
                        continue;
                    if (!pass) {
                        z0 = fminf(z0, v->p[2]), z1 = fmaxf(z1, v->p[2]);
                        continue;
                    }
                    int f = (int)((v->p[2] - z0) / (z1 - z0 + 1e-4f) * 5);
                    f = f < 0 ? 0 : f > 4 ? 4 : f;
                    if (v->p[1] < lo[f])
                        lo[f] = v->p[1], memcpy(m->sole[k][f], v->p, 12), m->sole_b[k][f] = v->j[0];
                }
            }
            if (z1 < z0 + 0.1f)
                return;                 // (no foot of the usual kind)
            if (pass) {
                m->sole_n[k] = 0;
                for (int f = 0; f < 5; f++)
                    if (lo[f] < 1e8f) {
                        int n = m->sole_n[k]++;
                        memmove(m->sole[k][n], m->sole[k][f], 12);
                        m->sole_b[k][n] = m->sole_b[k][f];
                    }
            }
        }
        if (m->sole_n[k] < 2)
            return;
    }
    // the floor its own loops stand on (their lower foot, most of the time)
    static float low[512];
    int n = 0;
    for (int f = 0; f < m->nframes && n < 512; f += 1 + m->nframes / 512) {
        const float (*F)[12] = (const float (*)[12])(m->mats + (size_t)f * m->nbones * 12);
        int by;
        low[n++] = fminf(sole_low(m, F, 0, &by, true), sole_low(m, F, 1, &by, true));
    }
    qsort(low, (size_t)n, sizeof(float), by_float);
    m->stands = low[n / 5];
    m->stands = m->stands < -0.15f ? -0.15f : m->stands > 0.05f ? 0.05f : m->stands;
#ifndef __vita__
    if (getenv("GHV_FEETLOG"))
        fprintf(stderr, "feet of %s: stands at %.3f, soles of %d and %d\n", m->name, m->stands, m->sole_n[0], m->sole_n[1]);
#endif
    m->legs_ok = 1;
}

// a bone that stays where it is as the body's shifted about its feet: the drums, the mic's stand
static bool foot_prop(const Band3D * m, int b)
{
    return b >= 128 || m->still[b] || (m->stand_ok > 0 && b >= 122 && b <= (m->mic_in_stand ? 125 : 124));
}

static bool no_step(void)
{
#ifdef __vita__
    return false;
#else
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOSTEP") != NULL;     // tests: dragged along, as they were
    return off;
#endif
}

// stand: they're on their feet (a drummer sits, his on the pedals: only put where they're to be)
static void feet_plant(Band3D * m, float (*M)[12], double stamp, bool stand)
{
    const double gap = stamp - m->feet_t;
    const bool fresh = m->feet_t <= 0 || gap < 0 || gap > 0.2;
    const float st = fresh ? 1 : (float)(gap * 60);
    if (!fresh && st < 1e-3f)
        return;                         // (the same instant again)
    m->feet_t = stamp > 0 ? stamp : 1e-6;
    feet_on_targets(M);
    float err[2] = {0, 0};
    int held = 0;
    for (int k = 0; k < 2; k++) {
        FootHold * h = &m->hold[k];
        int by = 0;
        const float low = sole_low(m, (const float (*)[12])M, k, &by, false) - m->stands;     // (over its own floor)
        float p[3];
        if (h->on && !fresh) {
            // still on the same point of it, unless another's clearly lower (heel to toe: held from there on)
            xf(M[m->sole_b[k][h->by]], m->sole[k][h->by], p);
            if (by != h->by && p[1] - m->stands > low + 0.012f) {
                float q[3];
                xf(M[m->sole_b[k][by]], m->sole[k][by], q);
                // (where that one is with the foot still held by the one before. By how far off it had been a frame ago, the foot went as far as the pose had gone since: three to five centimetres in a
                // sixtieth of a second as the heel came up, a twitch before every step)
                const float keep[3] = {h->at[0] - p[0] - m->fl_off[0], h->off[1], h->at[2] - p[2] - m->fl_off[2]};
                for (int c = 0; c < 3; c++)
                    h->at[c] = q[c] + m->fl_off[c] + keep[c], h->was[c] = q[c] + m->fl_off[c];
                h->by = by;
            }
        } else
            h->by = by;
        xf(M[m->sole_b[k][h->by]], m->sole[k][h->by], p);
        float now[3] = {p[0] + m->fl_off[0], p[1] - m->stands, p[2] + m->fl_off[2]};
        float dx = now[0] - h->was[0], dz = now[2] - h->was[2], pace = sqrtf(dx * dx + dz * dz) / st;
        if (fresh) {
            memset(h->off, 0, sizeof(h->off));
            memset(h->vel, 0, sizeof(h->vel));
            h->on = false;
            pace = 0;
        }
        h->was[0] = now[0], h->was[2] = now[2];
        float ex = h->at[0] - now[0], ez = h->at[2] - now[2], e2 = ex * ex + ez * ez;
        if (!stand)
            h->on = false;
        else if (h->on && (low > 0.05f || e2 > 0.16f * 0.16f))
            h->on = false;              // (lifted, or left too far behind: it steps)
        else if (!h->on && low < 0.025f && pace < 0.022f && h->off[0] * h->off[0] + h->off[2] * h->off[2] < 0.03f * 0.03f) {
            h->on = true;               // (down, and not on its way: held here)
            h->at[0] = now[0] + h->off[0], h->at[2] = now[2] + h->off[2];
            ex = h->off[0], ez = h->off[2];
        }
        if (h->on) {
            h->air = 0;
            const float to[3] = {ex, low < 0.05f ? -low : 0, ez};
            for (int c = 0; c < 3; c++) {
                float v = (c == 1 ? (to[1] - h->off[1]) * (1 - powf(0.75f, st)) : to[c] - h->off[c]);
                h->vel[c] = v / st, h->off[c] += v;
            }
            err[0] += ex, err[1] += ez, held++;
        } else {
            // let go: back to where the pose has it as a spring would, off the floor while it travels (a small step)
            const float w = 0.24f, e = expf(-w * st);
            for (int c = 0; c < 3; c++) {
                float j = h->vel[c] + h->off[c] * w;
                h->off[c] = (h->off[c] + j * st) * e;
                h->vel[c] = (h->vel[c] - j * w * st) * e;
            }
        }
        float o[3] = {h->off[0], h->off[1], h->off[2]};
        if (!h->on && stand) {
            // (up over a tenth of a second, from wherever it was held: it was 5 cm off the floor from one frame to the next, and the knee jerked)
            h->air += st;
            const float rise = h->air >= 6 ? 1 : h->air / 6;
            float l = sqrtf(o[0] * o[0] + o[2] * o[2]), up = fminf(0.05f, l * 0.45f) - (low > 0 ? low : 0);
            o[1] += (up > o[1] ? up - o[1] : 0) * rise * rise * (3 - 2 * rise);
        }
        // the leg to it
        float ank[3], at[3], fwd[3] = {-M[1][2], -M[1][6], -M[1][10]};
        xf(M[FOOT[k]], m->leg_j[k][2], at);
        for (int c = 0; c < 3; c++)
            ank[c] = at[c] + o[c];
        ArmIK ik;
        if (!leg_ik((const float (*)[3])m->leg_j[k], M[LEG[k]], M[LEG[k] + 1], ank, fwd, &ik))
            continue;
        // (as far as the leg goes: past that the foot came along over the floor, up to six centimetres in a fifth of a second, till it had been left sixteen behind. Somebody leaning that far takes a step. From where
        // it's got to, not from where it was to be)
        const float sx = ank[0] - ik.h1[0], sz = ank[2] - ik.h1[2];
        if (h->on && stand && !no_step() && sx * sx + sz * sz > 0.010f * 0.010f) {
            h->on = false, h->air = 0;
            h->off[0] -= sx, h->off[2] -= sz;
            h->vel[0] = h->vel[1] = h->vel[2] = 0;
        }
        arm_ik_move(M[LEG[k]], &ik, 0);
        arm_ik_move(M[LEG[k] + 1], &ik, 1);
        for (int c = 0; c < 3; c++) {
            const float d = ik.h1[c] - at[c];       // (as near as the leg goes)
            M[FOOT[k]][c * 4 + 3] += d, M[TOE[k]][c * 4 + 3] += d, M[FOOT_AT[k]][c * 4 + 3] += d;
        }
        // the skirt's and the coat's tails that hang on that thigh
        for (int b = 108; b <= 111; b++)
            if ((b & 1 ? 15 : 18) == LEG[k] && acc_ok(m, b))
                arm_ik_move(M[b], &ik, 0);
    }
#ifndef __vita__
    static int hl = -1;                 // tests: what each foot's held by (GHV_HOLDLOG)
    if (hl < 0)
        hl = getenv("GHV_HOLDLOG") != NULL;
    if (hl)
        fprintf(stderr, "hold %s t%.3f st %.1f fresh %d | %d off %.3f %.3f %.3f vel %.3f %.3f %.3f | %d off %.3f %.3f %.3f vel %.3f %.3f %.3f | body %.3f %.3f dy %.3f\n", m->name, stamp, st, fresh, m->hold[0].on,
                m->hold[0].off[0], m->hold[0].off[1], m->hold[0].off[2], m->hold[0].vel[0], m->hold[0].vel[1], m->hold[0].vel[2], m->hold[1].on, m->hold[1].off[0], m->hold[1].off[1], m->hold[1].off[2],
                m->hold[1].vel[0], m->hold[1].vel[1], m->hold[1].vel[2], m->fl_off[0], m->fl_off[2], m->fl_dy);
#endif
    if (!stand)
        return;
    // what both feet are left behind by is the body's own drift: it goes with them (legs for the sway, this for the
    // slide), and home to its mark a little at a time - its feet follow in steps of their own
    if (held)
        for (int c = 0; c < 2; c++)
            m->fl_off[c * 2] += err[c] / (float)held * (1 - powf(0.9f, st));
    const float home = powf(held ? 0.996f : 0.96f, st);
    m->fl_off[0] *= home, m->fl_off[2] *= home;
    float r2 = m->fl_off[0] * m->fl_off[0] + m->fl_off[2] * m->fl_off[2];
    if (r2 > 0.55f * 0.55f) {
        float q = 0.55f / sqrtf(r2);
        m->fl_off[0] *= q, m->fl_off[2] *= q;
    }
#ifndef __vita__
    for (int k = 0; hl && k < 2; k++) {
        // (and where the lowest of each sole really is once all that's done: does it stay where it stands?)
        int by;
        const float low = sole_low(m, (const float (*)[12])M, k, &by, false) - m->stands;
        float q[3];
        xf(M[m->sole_b[k][m->hold[k].by]], m->sole[k][m->hold[k].by], q);
        fprintf(stderr, "sole %s %d t%.4f on %d by %d low %.4f at %.4f %.4f %.4f\n", m->name, k, stamp, m->hold[k].on, m->hold[k].by, low, q[0] + m->fl_off[0], q[1] - m->stands, q[2] + m->fl_off[2]);
    }
#endif
}

static bool far_only;                   // every member drawn as their far body (the Vita running long: band3d_quality)

// Where a pose has their joints, for the shadow made of them (band3d_shade_limbs): each leg's hip, knee, ankle and toe; pelvis, chest, head; each arm's
// shoulder, elbow and wrist; the guitar's end, the middle of it and its head
enum { J_LEG = 0, J_TRUNK = 8, J_ARM = 11, J_GUITAR = 17, JO_LEGS = 1, JO_TRUNK = 2, JO_ARMS = 4, JO_GUITAR = 8 };
static void pose_joints(Band3D * m, const float (*M)[12], int buf, bool legs)
{
    m->kept_ok[buf] = m->nbones >= 128;
    for (int i = 0; i < 7 && m->kept_ok[buf]; i++) {
        const int b = i < 4 ? KEPT[i] : m->anchor_bone[i - 4];
        memcpy(m->kept[buf][i], M[b < 0 || b >= m->nbones ? 0 : b], sizeof(m->kept[buf][i]));
    }
    m->kept_ls[buf][0] = m->fl_off[0], m->kept_ls[buf][1] = m->fl_dy, m->kept_ls[buf][2] = m->fl_off[2];
    m->kept_t[buf] = m->pose_t;
    float (*J)[3] = m->joint[buf];
    uint8_t ok = 0;
    if (m->nbones >= 128 && m->legs_ok > 0) {
        ok |= JO_LEGS;
        for (int k = 0; k < 2; k++) {
            xf(M[LEG[k]], m->leg_j[k][0], J[J_LEG + k * 4]), xf(M[LEG[k]], m->leg_j[k][1], J[J_LEG + k * 4 + 1]), xf(M[FOOT[k]], m->leg_j[k][2], J[J_LEG + k * 4 + 2]);
            const int toe = m->sole_n[k] - 1;
            xf(M[m->sole_b[k][toe]], m->sole[k][toe], J[J_LEG + k * 4 + 3]);
        }
    }
    if (m->anchor_bone[0] >= 0 && m->anchor_bone[1] >= 0 && m->anchor_bone[2] >= 0) {
        ok |= JO_TRUNK;
        for (int k = 0; k < 3; k++)
            xf(M[m->anchor_bone[2 - k]], m->anchor_at[2 - k], J[J_TRUNK + k]);
    }
    if (m->arm_ok > 0 && m->rarm_ok > 0) {
        ok |= JO_ARMS;
        for (int k = 0; k < 2; k++) {
            const int b = k ? RARM_BICEP : ARM_BICEP;
            const float (*j)[3] = k ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
            xf(M[b], j[0], J[J_ARM + k * 3]), xf(M[b + 1], j[1], J[J_ARM + k * 3 + 1]), xf(M[b + 1], j[2], J[J_ARM + k * 3 + 2]);
        }
    }
    if (m->nbones == 128 && m->bcen_ok && m->gtr_t1 > m->gtr_t0 + 0.3f) {
        ok |= JO_GUITAR;
        const float * c = m->bcen[GUITAR_BODY], at = c[0] * m->gtr_u[0] + c[1] * m->gtr_u[1] + c[2] * m->gtr_u[2];
        const float t[3] = {m->gtr_t0 + 0.12f, m->gtr_t0 + 0.32f, m->gtr_t1};
        for (int k = 0; k < 3; k++) {
            float q[3];
            for (int a = 0; a < 3; a++)
                q[a] = c[a] + m->gtr_u[a] * (t[k] - at);
            xf(M[GUITAR_BODY], q, J[J_GUITAR + k]);
        }
    }
#ifndef __vita__
    static int leglog = -1;             // tests: each leg's hip, knee and ankle, how high
    if (leglog < 0)
        leglog = getenv("GHV_LEGLOG") != NULL;
    if (leglog && ok & JO_LEGS)
        fprintf(stderr, "legs %s t%.4f hip %.3f %.3f knee %.3f %.3f ankle %.3f %.3f\n", m->name, m->pose_t, J[J_LEG][1], J[J_LEG + 4][1], J[J_LEG + 1][1], J[J_LEG + 5][1], J[J_LEG + 2][1], J[J_LEG + 6][1]);
#endif
    // (where the feet have them: feet_plant)
    for (int i = 0; i < 20 && legs; i++)
        J[i][0] += m->fl_off[0], J[i][1] += m->fl_dy, J[i][2] += m->fl_off[2];
    m->joint_ok[buf] = ok;
}

#ifdef GPU_SKIN
// the light, as the GPU's program has it (gfx.c, SKIN_V). 0 to 1 there, 0 to 255 here
static void gpu_light(float * o, const float * L, const float * L2, const float * E, const float * Bk, const float * H, float ns, float fill, float lift, float hemi, float side_k, float spec, float rim_any,
                      uint32_t ta, const float * const own[5], const float * const skin_[5])
{
    const float * const dir[5] = {L, L2, E, Bk, H}, last[5] = {fill, side_k, lift, 1 - rim_any, rim_any};
    for (int i = 0; i < 5; i++) {
        for (int k = 0; k < 3; k++)
            o[i * 4 + k] = dir[i][k] * ns;
        o[i * 4 + 3] = last[i];
    }
    o[20] = hemi * ns, o[21] = 1 - hemi, o[22] = spec, o[23] = ta / 255.0f;
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 5; i++) {
            const float * c = (s ? skin_ : own)[i];
            float * q = o + (6 + s * 5 + i) * 4;
            for (int k = 0; k < 3; k++)
                q[k] = i < 4 ? c[k] / 255.0f : c[k];
            q[3] = 0;
        }
}

static inline float32x4_t gpu_point(const float R[12], float32x4_t p)
{
    const float32x4_t a = vmulq_f32(vld1q_f32(R), p), b = vmulq_f32(vld1q_f32(R + 4), p), c = vmulq_f32(vld1q_f32(R + 8), p);
    const float32x2_t ab = vpadd_f32(vpadd_f32(vget_low_f32(a), vget_high_f32(a)), vpadd_f32(vget_low_f32(b), vget_high_f32(b))), cc = vpadd_f32(vget_low_f32(c), vget_high_f32(c));
    return vcombine_f32(ab, vpadd_f32(cc, cc));
}

// how big it is as posed, its lowest point, and the middle of what's near the floor: from the corners that stand out on each bone
static void gpu_few(const B3Mesh * me, const float (*M)[12], float cut, Scratch * sc, float * low, float * fby)
{
    float32x4_t lo = vdupq_n_f32(1e9f), hi = vdupq_n_f32(-1e9f);
    float sx = 0, sy = 0, sz = 0, sn = 0;
    for (int i = 0; i < me->nfew; i++) {
        const B3Vert * v = &me->few[i];
        const float32x4_t p = vsetq_lane_f32(1, vld1q_f32(v->p), 3);
        float32x4_t q = gpu_point(M[v->j[0]], p);
        if (v->w[1]) {
            const float32x4_t q0 = q;
            q = vmlaq_n_f32(q, vsubq_f32(gpu_point(M[v->j[1]], p), q0), v->w[1] * (1 / 255.0f));
            if (v->w[2])
                q = vmlaq_n_f32(q, vsubq_f32(gpu_point(M[v->j[2]], p), q0), v->w[2] * (1 / 255.0f));
        }
        lo = vminq_f32(lo, q), hi = vmaxq_f32(hi, q);
        const float y = vgetq_lane_f32(q, 1);
        if (y < cut) {
            const float n = me->few_n[i];
            sx += vgetq_lane_f32(q, 0) * n, sy += y * n, sz += vgetq_lane_f32(q, 2) * n, sn += n;
        }
        const int jb = v->j[0], sd = jb == 17 || jb == 25 ? 0 : jb == 20 || jb == 26 ? 1 : -1;
        if (sd >= 0 && y < fby[sd])
            fby[sd] = y;
    }
    vst1_f32(sc->box, vget_low_f32(lo)), vst1q_lane_f32(sc->box + 2, lo, 2);
    vst1_f32(sc->box + 3, vget_low_f32(hi)), vst1q_lane_f32(sc->box + 5, hi, 2);
    sc->feet[0] = sx, sc->feet[1] = sy, sc->feet[2] = sz, sc->feet[3] = sn;
    *low = fminf(*low, sc->box[1]);
}
#endif

static void pose_model(Band3D * m, const Band3DDraw * d, int buf, Scratch * sc)
{
    double t0 = real_us();
    pose_model_inner(m, d, buf, sc);
#ifdef GPU_SKIN
    const bool told = sc->to || m->gs > 0;
#else
    const bool told = sc->to;
#endif
    if (told) {
        for (int a = 0; a < 3; a++)
            m->box[buf][a] = sc->box[a] - 0.25f, m->box[buf][3 + a] = sc->box[3 + a] + 0.25f;
        memcpy(m->foot[buf], m->foot[buf ^ 1], sizeof(m->foot[buf]));
        if (sc->feet[3] > 0)
            m->foot[buf][0] = sc->feet[0] / sc->feet[3], m->foot[buf][2] = sc->feet[2] / sc->feet[3];
        m->foot[buf][1] = sc->box[1];
    } else {
        // where the feet are as posed (every 4th vertex is plenty): the lowest, and the middle of what's near it
        const float * P = m->pose[buf];
        int n = m->lod[m->posed_lod[buf]].total_v;
        float lo = 1e9f, sx = 0, sz = 0;
        int c = 0;
        float bl[3] = {1e9f, 1e9f, 1e9f}, bh[3] = {-1e9f, -1e9f, -1e9f};
        for (int i = 0; i < n; i += 4)
            for (int a = 0; a < 3; a++) {
                float x = P[i * 3 + a];
                bl[a] = x < bl[a] ? x : bl[a];
                bh[a] = x > bh[a] ? x : bh[a];
            }
        lo = bl[1] < lo ? bl[1] : lo;
        for (int a = 0; a < 3; a++)
            m->box[buf][a] = bl[a] - 0.25f, m->box[buf][3 + a] = bh[a] + 0.25f;
        for (int i = 0; i < n; i += 4)
            if (P[i * 3 + 1] < lo + 0.12f) {
                sx += P[i * 3];
                sz += P[i * 3 + 2];
                c++;
            }
        if (c) {
            m->foot[buf][0] = sx / c;
            m->foot[buf][1] = lo;
            m->foot[buf][2] = sz / c;
        }
    }
    __atomic_add_fetch(&band3d_pose_n, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&band3d_pose_verts, m->lod[m->posed_lod[buf]].total_v, __ATOMIC_RELAXED);
    band3d_pose_us += real_us() - t0;        // (a rough sum: two threads may add at once)
}


// The singer singing into the mic: the hand that holds it (World Tour's mic, bone 125) brought up by the arm (two
// bones from the shoulder, the elbow out the way the pose's own is) until the mic is a hand's width in front of the
// mouth, as much as d->mic_up. World Tour's loops and moves hold it anywhere from the chin to the belt - measured,
// a third of a metre from the mouth half the time and within 20 cm one frame in a hundred: they sang to nothing (the
// user: "the biggest issue is the vocalist", "I want it to feel like they're actually playing the song")
// degrees between two bones' turns (scale taken out): 0 the same, 180 half a turn apart
static float rot_between(const float A[12], const float B[12])
{
    float na[3], nb[3], tr = 0;
    for (int c = 0; c < 3; c++) {
        na[c] = sqrtf(A[c] * A[c] + A[4 + c] * A[4 + c] + A[8 + c] * A[8 + c]) + 1e-9f;
        nb[c] = sqrtf(B[c] * B[c] + B[4 + c] * B[4 + c] + B[8 + c] * B[8 + c]) + 1e-9f;
    }
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++)
            tr += A[r * 4 + c] / na[c] * B[r * 4 + c] / nb[c];
    float x = (tr - 1) * 0.5f;
    return acosf(x < -1 ? -1 : x > 1 ? 1 : x) * 57.29578f;
}

// the hand's move at a share k of the whole way (R its turn about mic, t what's added after), and the arm's bones for it.
// 0: the arm can't get there; 1 it can, folded or wrung past what an arm does; 2 as an arm would
static int arm_try(const float (*j)[3], const float B0[12], const float F0[12], const float H0[12], const float mic[3],
                   const float dv[3], const float mic_axis[3], float mic_ang, float share, const float own_elbow[3], float R[9],
                   float t[3], ArmIK * ik)
{
    const float * k = mic_axis;
    float H1[12], a = mic_ang * share, ca = cosf(a), sa = sinf(a), tc = 1 - ca;
    const float Q[9] = {tc * k[0] * k[0] + ca, tc * k[0] * k[1] - sa * k[2], tc * k[0] * k[2] + sa * k[1],
                        tc * k[0] * k[1] + sa * k[2], tc * k[1] * k[1] + ca, tc * k[1] * k[2] - sa * k[0],
                        tc * k[0] * k[2] - sa * k[1], tc * k[1] * k[2] + sa * k[0], tc * k[2] * k[2] + ca};
    memcpy(R, Q, sizeof(Q));
    for (int r = 0; r < 3; r++)
        t[r] = mic[r] + dv[r] * share - (R[r * 3] * mic[0] + R[r * 3 + 1] * mic[1] + R[r * 3 + 2] * mic[2]);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 4; c++)
            H1[r * 4 + c] = R[r * 3] * H0[c] + R[r * 3 + 1] * H0[4 + c] + R[r * 3 + 2] * H0[8 + c];
        H1[r * 4 + 3] += t[r];
    }
    if (!arm_ik(j, B0, F0, H1, B0, ik, own_elbow))
        return 0;
    float Bn[12], Fn[12], Hn[12];
    memcpy(Bn, B0, sizeof(Bn));
    memcpy(Fn, F0, sizeof(Fn));
    memcpy(Hn, H1, sizeof(Hn));
    arm_ik_move(Bn, ik, 0);
    arm_ik_move(Fn, ik, 1);
    arm_ik_move(Hn, ik, 2);
    // the elbow within 20 degrees of the clip's own and short of 145: the full reach folded a singer's elbow through
    // itself (Riki: the upper arm and forearm 180 degrees apart, the skin torn at the elbow - "singer's arm is still
    // broken"). And the wrist no more bent than the clip's own and 15 degrees (or 100): the hand turned to aim the mic
    // took singers' wrists from 66-70 degrees to 93-180
    float ang = rot_between(Bn, Fn), wr = rot_between(Fn, Hn);
    return ang < 145 && ang < rot_between(B0, F0) + 20 && wr < fmaxf(rot_between(F0, H0) + 15, 100) ? 2 : 1;
}

// an arm brought along: its hand turned about mic by mic_ang and moved by dv, the elbow and shoulder following - as far
// as the arm goes, and let in and out over a sixth of a second (ease; want false: on its way out). False: nothing moved
static bool arm_carry(Band3D * m, float (*M)[12], int side, const float mic[3], const float dv[3], const float mic_axis[3],
                      float mic_ang, bool with_mic, double stamp, ArmEase * ease, bool want)
{
    float hand[2][3];
    xf(M[10], m->bcen[10], hand[0]);
    xf(M[14], m->bcen[14], hand[1]);
    int a = side ? RARM_BICEP : ARM_BICEP;
    float (*j)[3];
    if (side) {
        if (!m->rarm_ok)
            m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
        if (m->rarm_ok < 0) {
            return false;
        }
        j = m->rarm_j;
    } else {
        if (!m->arm_ok)
            arm_joints(m);
        if (m->arm_ok < 0) {
            return false;
        }
        j = m->arm_j;
    }
    // the bones that go with each part of the arm: its own, its twists (World Tour's helpers share its turn exactly),
    // the hand's fingers (nearer this hand than the other) and the mic
    float B0[12], F0[12], H0[12];
    memcpy(B0, M[a], sizeof(B0));
    memcpy(F0, M[a + 1], sizeof(F0));
    memcpy(H0, M[a + 2], sizeof(H0));
    int grp[128];
    for (int b = 0; b < 128; b++) {
        grp[b] = -1;
        for (int g = 0; g < 3 && grp[b] < 0; g++) {
            const float * R = g == 0 ? B0 : g == 1 ? F0 : H0;
            if (b == a + g)
                grp[b] = g;
            else if (b >= 15 && b <= 32) {
                float e = 0;
                for (int k = 0; k < 12; k++)
                    e += fabsf(M[b][k] - R[k]);
                if (e < 1e-4f)
                    grp[b] = g;
            }
        }
        if (grp[b] < 0 && ((b >= 33 && b <= 62) || (b == 125 && with_mic)) && acc_ok(m, b)) {
            float p[3], e0 = 0, e1 = 0;
            xf(M[b], m->bcen[b], p);
            for (int c = 0; c < 3; c++)
                e0 += (p[c] - hand[side][c]) * (p[c] - hand[side][c]), e1 += (p[c] - hand[1 - side][c]) * (p[c] - hand[1 - side][c]);
            if (e0 < e1 && e0 < 0.2f * 0.2f)
                grp[b] = 2;
        }
    }
    float own_elbow[3];
    xf(F0, j[1], own_elbow);
    ArmIK ik;
    float TR[9], Tt[3];         // the hand's move: turned about the mic by TR, then on by Tt
    // the whole way if the arm takes it, else as much of it as it does
    float to = 0;
    if (want) {
        static const float tries[4] = {1, 0.7f, 0.45f, 0.25f};
        int ti = 0;
        while (ti < 4 && arm_try((const float (*)[3])j, B0, F0, H0, mic, dv, mic_axis, mic_ang, tries[ti], own_elbow, TR, Tt, &ik) < 2)
            ti++;
        to = ti < 4 ? tries[ti] : 0;
        if (ti > 0) {           // (between that and the one before it, where it is: in steps of a quarter the arm hopped)
            float lo = to, hi = tries[ti - 1];
            for (int i = 0; i < 4; i++) {
                float mid = (lo + hi) * 0.5f;
                if (arm_try((const float (*)[3])j, B0, F0, H0, mic, dv, mic_axis, mic_ang, mid, own_elbow, TR, Tt, &ik) == 2)
                    lo = mid;
                else
                    hi = mid;
            }
            to = lo;
        }
    }
    const double dt = stamp - ease->t;
    if (ease->t <= 0 || dt < 0 || dt > 0.25)
        ease->s = to;           // (not worked out for a while: a cut, the song started over)
    else {
        const float step = (float)dt * 6;
        ease->s += to - ease->s > step ? step : to - ease->s < -step ? -step : to - ease->s;
    }
    ease->t = stamp > 0 ? stamp : 1e-6;
#ifndef __vita__
    if (getenv("GHV_MICLOG"))
        fprintf(stderr, "micik %s t%.3f side %d mic %d reach %.2f wants %.2f has %.2f\n", m->name, stamp, side, with_mic,
                sqrtf(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]), to, ease->s);
#endif
    if (ease->s < 0.004f ||
        !arm_try((const float (*)[3])j, B0, F0, H0, mic, dv, mic_axis, mic_ang, ease->s, own_elbow, TR, Tt, &ik))
        return false;
    for (int b = 0; b < 128; b++)
        if (grp[b] >= 0) {
            if (grp[b] == 2) {
                float o[12];
                for (int r = 0; r < 3; r++) {
                    for (int c = 0; c < 4; c++)
                        o[r * 4 + c] = TR[r * 3] * M[b][c] + TR[r * 3 + 1] * M[b][4 + c] + TR[r * 3 + 2] * M[b][8 + c];
                    o[r * 4 + 3] += Tt[r];
                }
                memcpy(M[b], o, sizeof(o));
            }
            arm_ik_move(M[b], &ik, grp[b]);
        }
    return true;
}

static void mic_to_mouth(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    float w = d->mic_up > 1 ? 1 : d->mic_up;
#ifndef __vita__
    static int miclog = -1;
    if (miclog < 0)
        miclog = getenv("GHV_MICLOG") != NULL;
#define MICWHY(s_) do { if (miclog) fprintf(stderr, "micup %s t%.3f %s\n", m->name, d->stamp, s_); } while (0)
#else
#define MICWHY(s_) do { } while (0)
#endif
    if (w <= 0.01f || m->nbones != 128 || !m->bcen_ok || !acc_ok(m, 125) || !acc_ok(m, 10) || !acc_ok(m, 14)) {
        MICWHY("no mic");
        return;
    }
    int jb = m->njaw && m->jaw >= 0 && m->jaw < 128 && acc_ok(m, m->jaw) ? m->jaw : 6;
    float mouth[3], mic[3], hand[2][3];
    xf(M[jb], m->bcen[jb], mouth);
    xf(M[125], m->bcen[125], mic);
    xf(M[10], m->bcen[10], hand[0]);
    xf(M[14], m->bcen[14], hand[1]);
    float dl = 0, dr = 0;
    for (int c = 0; c < 3; c++)
        dl += (mic[c] - hand[0][c]) * (mic[c] - hand[0][c]), dr += (mic[c] - hand[1][c]) * (mic[c] - hand[1][c]);
    const int nearer = dr < dl ? 1 : 0;
    bool in_hand = (nearer ? dr : dl) < 0.15f * 0.15f;    // (else on the stand, or thrown)
    if (d->mic_own && acc_ok(m, 124)) {
        // (a hand on a mic that's in its stand: the stand would be left without it)
        float clip[3];
        xf(M[124], m->bcen[124], clip);
        in_hand = in_hand && (mic[0] - clip[0]) * (mic[0] - clip[0]) + (mic[1] - clip[1]) * (mic[1] - clip[1]) + (mic[2] - clip[2]) * (mic[2] - clip[2]) > 0.12f * 0.12f;
    }
    if (!in_hand)
        MICWHY("not in hand");
    // the face's way, and its up: the head's own (from its middle to the mouth, level, it was: with the head bowed the mouth's under it or behind, that way was backwards,
    // and the mic and the hand with it went into the chest)
    float f[3] = {-M[6][2], -M[6][6], -M[6][10]}, up_[3] = {M[6][1], M[6][5], M[6][9]};
    if (unit3(f) < 1e-3f || unit3(up_) < 1e-3f)
        return;
    // the mic just in front of the mouth and a little under it, pointing up at it as a singer holds one (moved there
    // straight, it kept the clip's angle: out sideways from the hand, its head in the air beside the face)
    // (level in front of them while they look ahead; by the face itself as they bow past thirty degrees)
    float tgt[3], lv[3] = {f[0], 0, f[2]};
    const float bowed = unit3(lv) > 0.05f ? smooth01(-f[1], 0.45f, 0.80f) : 1;
    for (int c = 0; c < 3; c++) {
        const float a = lv[c] * 0.07f - (c == 1 ? 0.06f : 0), b = f[c] * 0.07f - up_[c] * 0.06f;
        tgt[c] = mouth[c] + a + (b - a) * bowed;
    }
    if (d->mic_own) {
        // a whole performance, made to another song's words: its mic is where it was for those. As it is while it's near the mouth, and only what's
        // over that brought back (Hayley sang The Kill with it 30 cm from her face)
        const float far_ = sqrtf((tgt[0] - mic[0]) * (tgt[0] - mic[0]) + (tgt[1] - mic[1]) * (tgt[1] - mic[1]) + (tgt[2] - mic[2]) * (tgt[2] - mic[2]));
        w *= far_ > 0.05f ? 1 - 0.05f / far_ : 0;
    }
    float dv[3] = {(tgt[0] - mic[0]) * w, (tgt[1] - mic[1]) * w, (tgt[2] - mic[2]) * w};
    float dd = dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2];
    float reach = d->mic_own ? 0.45f : 0.35f;    // (further, the arm dragged the shoulder and forearm skin out - 30-40 cm stretched)
#ifndef __vita__
    if (getenv("GHV_MICMAX"))
        reach = (float)atof(getenv("GHV_MICMAX"));
#endif
    if (dd < 0.005f * 0.005f)
        return;                                 // (there already)
    static int noaim = -1;
#ifndef __vita__
    if (noaim < 0)
        noaim = getenv("GHV_MICNOAIM") != NULL;     // tests: the mic moved, not turned
#else
    noaim = 0;
#endif
    // the hand that has it brings it; one that just let go of it is let back to its own place (arm_carry's ease)
    for (int i = 0; i < 2; i++) {
        const int side = i ? 1 - nearer : nearer;
        const bool want = side == nearer && in_hand && dd < reach * reach;     // (further, the move flings it: left as it is)
        if (!want && (m->mic_ease[side].s < 0.004f || fabs(d->stamp - m->mic_ease[side].t) > 0.25)) {
            m->mic_ease[side].s = 0, m->mic_ease[side].t = d->stamp;    // (from nothing, when it's wanted next)
            continue;
        }
        float mic_axis[3] = {0, 0, 0}, mic_ang = 0;
        float u[3] = {mic[0] - hand[side][0], mic[1] - hand[side][1], mic[2] - hand[side][2]};
        float v[3] = {mouth[0] - tgt[0], mouth[1] - tgt[1], mouth[2] - tgt[2]};
        float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!noaim && ul > 0.02f && vl > 1e-3f) {
            for (int c = 0; c < 3; c++)
                u[c] /= ul, v[c] /= vl;
            float ax[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
            if (sn > 1e-4f) {
                for (int c = 0; c < 3; c++)
                    mic_axis[c] = ax[c] / sn;
                mic_ang = atan2f(sn, cs) * w;
                mic_ang = mic_ang > 0.8f ? 0.8f : mic_ang;     // (45 degrees at most: more bent the wrist double)
            }
        }
        bool moved = arm_carry(m, M, side, mic, dv, mic_axis, mic_ang, side == nearer, d->stamp, &m->mic_ease[side], want);
        MICWHY(moved ? "up" : "elbow");
        (void)moved;
    }
}

// The helpers that follow a bone (World Tour's twist and shoulder helpers: a copy of the bicep, of the forearm, in all
// the model's own frames) put back on it after everything that moves bones has: the strum arm's reach, the fret arm put
// on its shoulder, the mic brought to the mouth turned the arm's own bones and left their helpers where the frame had
// them - the skin they hold torn between (the upper arm's helper 140 degrees off the bicep on the strum arm, the user:
// "you somehow managed to break the guitarist's arm"). GHV_NOHELPERS: as before
// World Tour's arm helpers and the bone each rides on: the upper arms' (21, 23 on 8; 22, 24 on 12), the forearms'
// twists (27 on 9, 28 on 13), the hips' (29, 30 on 1)
static const uint8_t helper_pair[8][2] = {{21, 8}, {23, 8}, {22, 12}, {24, 12}, {27, 9}, {28, 13}, {29, 1}, {30, 1}};

// o = inverse(S) * H (3x4 affine): H's place on S
static bool rel34(const float S[12], const float H[12], float o[12])
{
    float a = S[0], b = S[1], c = S[2], d = S[4], e = S[5], f = S[6], g = S[8], h = S[9], i = S[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-12f)
        return false;
    float id = 1 / det;
    float R[9] = {(e * i - f * h) * id, (c * h - b * i) * id, (b * f - c * e) * id,
                  (f * g - d * i) * id, (a * i - c * g) * id, (c * d - a * f) * id,
                  (d * h - e * g) * id, (b * g - a * h) * id, (a * e - b * d) * id};
    float t[3] = {H[3] - S[3], H[7] - S[7], H[11] - S[11]};
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++)
            o[r * 4 + k] = R[r * 3] * H[k] + R[r * 3 + 1] * H[4 + k] + R[r * 3 + 2] * H[8 + k];
        o[r * 4 + 3] = R[r * 3] * t[0] + R[r * 3 + 1] * t[1] + R[r * 3 + 2] * t[2];
    }
    return true;
}

static void helpers_follow(Band3D * m, float (*M)[12], const float (*rel)[12])
{
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_NOHELPERS") != NULL;
#else
    off = 0;
#endif
    if (off || m->nbones < 33 || !m->mats || m->nframes < 2)
        return;
    if (!m->copy_ok) {
        m->copy_ok = 1;
        int fs[4] = {0, m->nframes / 3, 2 * m->nframes / 3, m->nframes - 1};
        for (int b = 0; b < 33; b++) {
            m->copy_of[b] = -1;
            if (b < 15)
                continue;
            for (int p = 0; p < 15 && m->copy_of[b] < 0; p++) {
                bool same = true;
                for (int i = 0; i < 4 && same; i++) {
                    const float * F = m->mats + (size_t)fs[i] * m->nbones * 12;
                    for (int k = 0; k < 12 && same; k++)
                        same = fabsf(F[b * 12 + k] - F[p * 12 + k]) < 1e-4f;
                }
                if (same)
                    m->copy_of[b] = (signed char)p;
            }
#ifndef __vita__
            if (getenv("GHV_TWISTDBG") && m->copy_of[b] >= 0)
                fprintf(stderr, "helper %s %d copies %d\n", m->name, b, m->copy_of[b]);
#endif
        }
    }
    for (int b = 15; b < 33; b++)
        if (m->copy_of[b] >= 0)
            memcpy(M[b], M[m->copy_of[b]], sizeof(M[b]));
    // World Tour's skeleton: every arm helper carried on its bone as the clip had it - not only the exact copies
    // (a singer's are a few degrees off theirs: none were learned, and the mic reach turned his upper arm 170
    // degrees off its helper - the torn shoulder, "singer's arm is still broken")
    if (rel)
        for (int i = 0; i < 8; i++) {
            int h = helper_pair[i][0], sb = helper_pair[i][1];
            if (m->copy_of[h] >= 0)
                continue;
            mat_mul34(M[sb], rel[i], M[h]);
        }
}

// The forearm's twist shared out. World Tour's skeleton has a helper on each forearm (27 the left's, 28 the right's)
// that its runtime turns with part of the hand's roll about the forearm; the frames we have carry it as a copy of the
// forearm, so the whole roll fell on the wrist - a hand turned 90 to 180 degrees on the fret wrist and the skin there
// wrung thin, worst on the women's slimmer wrists (the user: "look at female wrists"). Each frame: the hand's roll
// about the forearm's line (its swing left to the wrist), the helper turned with half of it about that line. Only
// where the helper is still a copy (a frame with its own is left alone). GHV_NOTWIST: as before
static void forearm_twist(Band3D * m, float (*M)[12], double stamp)
{
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_NOTWIST") != NULL;
#else
    off = 0;
#endif
    if (off || m->nbones < 128)
        return;
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    for (int side = 0; side < 2; side++) {
        int fo = side ? RARM_BICEP + 1 : ARM_FOREARM, pa = fo + 1, h = side ? 28 : 27;
        if ((side ? m->rarm_ok : m->arm_ok) <= 0)
            continue;
        const float (*j)[3] = side ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
        float e = 0;
        for (int k = 0; k < 12; k++)
            e += fabsf(M[h][k] - M[fo][k]);
#ifndef __vita__
        static int dbg = 0;
        if (getenv("GHV_TWISTDBG") && strstr(m->name, "guitarist") && dbg++ < 8)
            fprintf(stderr, "twistdbg %s side %d e %.6f ok %d %d\n", m->name, side, e, m->arm_ok, m->rarm_ok);
#endif
        if (e > 1e-4f)
            continue;                       // (its own turn already)
        // the forearm's and the hand's turns, scale taken out (columns), and the hand's against the forearm's
        float F[9], P[9], R[9];
        for (int c = 0; c < 3; c++) {
            float nf = sqrtf(M[fo][c] * M[fo][c] + M[fo][4 + c] * M[fo][4 + c] + M[fo][8 + c] * M[fo][8 + c]) + 1e-9f;
            float np = sqrtf(M[pa][c] * M[pa][c] + M[pa][4 + c] * M[pa][4 + c] + M[pa][8 + c] * M[pa][8 + c]) + 1e-9f;
            for (int r = 0; r < 3; r++)
                F[r * 3 + c] = M[fo][r * 4 + c] / nf, P[r * 3 + c] = M[pa][r * 4 + c] / np;
        }
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                R[r * 3 + c] = F[r] * P[c] + F[3 + r] * P[3 + c] + F[6 + r] * P[6 + c];     // F^T P
        // its roll about the forearm's line (elbow to wrist, bind space): the twist of a swing-twist split
        float a[3] = {j[2][0] - j[1][0], j[2][1] - j[1][1], j[2][2] - j[1][2]}, al = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (al < 1e-4f)
            continue;
        for (int c = 0; c < 3; c++)
            a[c] /= al;
        // the turn as a quaternion, from whichever of its four parts is largest (Shepperd): from w alone, half a
        // turn (w near 0) was skipped and the helper fell back to no twist for that frame - the fret wrist's
        // 90-degree snap whenever the hand's roll passed 180
        float qw, qv[3], tr = R[0] + R[4] + R[8];
        if (tr > R[0] && tr > R[4] && tr > R[8]) {
            float sq = sqrtf(fmaxf(1e-12f, 1 + tr)) * 2;
            qw = 0.25f * sq, qv[0] = (R[7] - R[5]) / sq, qv[1] = (R[2] - R[6]) / sq, qv[2] = (R[3] - R[1]) / sq;
        } else if (R[0] > R[4] && R[0] > R[8]) {
            float sq = sqrtf(fmaxf(1e-12f, 1 + R[0] - R[4] - R[8])) * 2;
            qw = (R[7] - R[5]) / sq, qv[0] = 0.25f * sq, qv[1] = (R[1] + R[3]) / sq, qv[2] = (R[2] + R[6]) / sq;
        } else if (R[4] > R[8]) {
            float sq = sqrtf(fmaxf(1e-12f, 1 + R[4] - R[0] - R[8])) * 2;
            qw = (R[2] - R[6]) / sq, qv[0] = (R[1] + R[3]) / sq, qv[1] = 0.25f * sq, qv[2] = (R[5] + R[7]) / sq;
        } else {
            float sq = sqrtf(fmaxf(1e-12f, 1 + R[8] - R[0] - R[4])) * 2;
            qw = (R[3] - R[1]) / sq, qv[0] = (R[2] + R[6]) / sq, qv[1] = (R[5] + R[7]) / sq, qv[2] = 0.25f * sq;
        }
        float along = qv[0] * a[0] + qv[1] * a[1] + qv[2] * a[2];
        bool fresh0 = m->tw_t[side] <= 0 || fabs(stamp - m->tw_t[side]) > 0.25;
        // (no roll to read: a half turn sideways, the axis anywhere - the last frame's roll kept)
        float th = fabsf(along) < 1e-4f && fabsf(qw) < 1e-4f ? (fresh0 ? 0 : m->tw_prev[side]) : 2 * atan2f(along, qw);
        if (th > 3.14159265f)
            th -= 6.2831853f;
        if (th < -3.14159265f)
            th += 6.2831853f;
        // the same way round as the last frame's: a roll through half a turn flipped from +180 to -180 and the
        // helper with it (95 degrees in a frame). A cut or a gap starts afresh
        {
            bool fresh = m->tw_t[side] <= 0 || fabs(stamp - m->tw_t[side]) > 0.25;
            if (!fresh) {
                while (th - m->tw_prev[side] > 3.14159265f)
                    th -= 6.2831853f;
                while (th - m->tw_prev[side] < -3.14159265f)
                    th += 6.2831853f;
            }
            // Near a half turn in all (the hand flipped over against the forearm) the split into a twist about the
            // forearm and the rest has no good answer: a hair's change of pose swung it 0 to 180 and the helper half
            // that in two or three frames (the fret wrist's snap). There the last frame's twist is held; elsewhere it
            // moves at most 7 degrees a frame (400 a second - quicker than a wrist)
            if (!fresh) {
                float total = acosf(fminf(1, fmaxf(-1, (R[0] + R[4] + R[8] - 1) * 0.5f)));
                float step = th - m->tw_prev[side];
                if (total > 2.8f)
                    th = m->tw_prev[side];
                else if (step > 0.12f)
                    th = m->tw_prev[side] + 0.12f;
                else if (step < -0.12f)
                    th = m->tw_prev[side] - 0.12f;
            }
            th = th > 4.2f ? 4.2f : th < -4.2f ? -4.2f : th;     // (240 degrees at most: half of it on the helper)
            m->tw_prev[side] = th;
            m->tw_t[side] = stamp;
        }
#ifndef __vita__
        static int dbg2 = 0;
        if (getenv("GHV_TWISTDBG") && dbg2++ < 4000 && strstr(m->name, "guitarist"))
            fprintf(stderr, "twistth %s side %d th %.1f total %.1f\n", m->name, side, th * 57.3f,
                    acosf(fminf(1, fmaxf(-1, (R[0] + R[4] + R[8] - 1) * 0.5f))) * 57.3f);
#endif
        float ang = th * 0.5f, ca = cosf(ang), sa = sinf(ang), t = 1 - ca;
        // the helper: the forearm, turned by ang about the forearm's line through the elbow (bind space)
        float T[9] = {t * a[0] * a[0] + ca, t * a[0] * a[1] - sa * a[2], t * a[0] * a[2] + sa * a[1],
                      t * a[0] * a[1] + sa * a[2], t * a[1] * a[1] + ca, t * a[1] * a[2] - sa * a[0],
                      t * a[0] * a[2] - sa * a[1], t * a[1] * a[2] + sa * a[0], t * a[2] * a[2] + ca};
        const float * el = j[1];
        float te[3];
        for (int r = 0; r < 3; r++)
            te[r] = el[r] - (T[r * 3] * el[0] + T[r * 3 + 1] * el[1] + T[r * 3 + 2] * el[2]);
        float O[12];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++)
                O[r * 4 + c] = M[fo][r * 4] * T[c] + M[fo][r * 4 + 1] * T[3 + c] + M[fo][r * 4 + 2] * T[6 + c];
            O[r * 4 + 3] = M[fo][r * 4] * te[0] + M[fo][r * 4 + 1] * te[1] + M[fo][r * 4 + 2] * te[2] + M[fo][r * 4 + 3];
        }
        memcpy(M[h], O, sizeof(O));
    }
}

static float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void cross3(const float a[3], const float b[3], float o[3])
{
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

static float unit3(float v[3])
{
    const float l = sqrtf(dot3(v, v));
    for (int k = 0; k < 3 && l > 1e-9f; k++)
        v[k] /= l;
    return l;
}

static void grab_ways(Band3D * m, float (*M)[12], float out[2][2]);

// ---- the arms' last word ----
// A pose is a mix of a performer's capture, the chart's hands on the neck and on the strings, sticks, a mic: each step moves an arm its own
// way, by the shortest turn that gets the hand there. The hands ended up right and the arms between them and the body didn't: elbows bent
// off their crease (46 degrees on a fret arm as a rule, 110 at worst), upper arms off their shoulders by up to a third of a metre (the women
// guitarists'), and elbows inside the body half the time - "the arms are a bit broken and go insiide the body sometimes" (the user).
// So last of all, whatever came before, each arm is made again between its shoulder and its hand: on the body's own shoulder, the elbow a
// hinge with its crease where it bends, bent the way the pose had it if that was an elbow's way at all, otherwise the way World Tour's
// players bend theirs (out, down and back: the good clips' fret elbows are all within 9 degrees of it), swung clear of the body if it's in it.
// The hand isn't moved, unless the arm is too short for it. GHV_OLDARMS=1: as before
static void bind_trunk(Band3D * m)
{
    // (from the skin that hangs on the trunk: the middle 94 in 100 of each slice's width and depth, a coat's tails and a dress held in)
    static uint16_t hx[TRUNK_N][100], hz[TRUNK_N][100];
    uint16_t hy[4][80];
    int n[TRUNK_N] = {0}, nb[4] = {0};
    memset(hx, 0, sizeof(hx)), memset(hz, 0, sizeof(hz)), memset(hy, 0, sizeof(hy));
    const B3Mesh * me = &m->lod[0];
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc; i++) {
            if (ROUND_IN(&me->parts[pi], i))
                continue;
            const B3Vert * v = &me->parts[pi].v[i];
            const int b = v->j[0];
            if (!((b >= 1 && b <= 4) || (b >= 29 && b <= 32)))
                continue;
            if (b <= 4) {
                const int y = (int)((v->p[1] - 0.9f) * 100);
                if (y >= 0 && y < 80)
                    hy[b - 1][y]++, nb[b - 1]++;
            }
            const int x = (int)((v->p[0] + 0.5f) * 100), z = (int)((v->p[2] + 0.5f) * 100);
            if (x < 0 || x > 99 || z < 0 || z > 99)
                continue;
            const float at = (v->p[1] - TRUNK_Y) / 0.03f;
            for (int k = (int)ceilf(at - 1); k <= (int)floorf(at + 1); k++)
                if (k >= 0 && k < TRUNK_N)
                    hx[k][x]++, hz[k][z]++, n[k]++;
        }
    int first = -1;
    for (int k = 0; k < TRUNK_N; k++) {
        if (n[k] < 8) {
            if (first >= 0)
                memcpy(m->trunk[k], m->trunk[k - 1], sizeof(m->trunk[k]));
            continue;
        }
        float lo[2] = {0}, hi[2] = {0};
        for (int a = 0; a < 2; a++) {
            const uint16_t * h = a ? hz[k] : hx[k];
            int c = 0;
            for (int i = 0; i < 100; i++) {
                if (c <= n[k] * 0.03f)
                    lo[a] = i / 100.0f - 0.5f;
                c += h[i];
                if (c <= n[k] * 0.97f)
                    hi[a] = (i + 1) / 100.0f - 0.5f;
            }
        }
        const bool low = TRUNK_Y + k * 0.03f < 1.12f;
        m->trunk[k][0] = (lo[0] + hi[0]) / 2, m->trunk[k][1] = (lo[1] + hi[1]) / 2;
        m->trunk[k][2] = fminf(low ? 0.18f : 0.19f, fmaxf(0.06f, (hi[0] - lo[0]) / 2));
        m->trunk[k][3] = fminf(low ? 0.145f : 0.15f, fmaxf(0.05f, (hi[1] - lo[1]) / 2));
        if (first < 0) {
            first = k;
            for (int q = 0; q < k; q++)
                memcpy(m->trunk[q], m->trunk[k], sizeof(m->trunk[q]));
        }
    }
    float mid[4];
    int was = -1;
    for (int b = 0; b < 4; b++) {
        m->trunk_y[b][0] = 1, m->trunk_y[b][1] = -1;        // (none of it)
        if (!nb[b])
            continue;
        int c = 0, y = 0;
        while (y < 79 && (c += hy[b][y]) * 2 < nb[b])
            y++;
        mid[b] = 0.9f + (y + 0.5f) / 100;
        m->trunk_y[b][0] = was < 0 ? 0 : (mid[was] + mid[b]) / 2 - 0.02f, m->trunk_y[b][1] = 9;
        if (was >= 0)
            m->trunk_y[was][1] = (mid[was] + mid[b]) / 2 + 0.02f;
        was = b;
    }
    m->trunk_ok = first >= 0 && was >= 0 ? 1 : -1;
    // what they wear on a forearm that isn't its skin: as far from it in one frame as in another
    memset(m->arm_rides, 0, sizeof(m->arm_rides));
    for (int b = 104; b <= 111 && m->nframes > 2; b++)
        for (int side = 0; side < 2 && acc_ok(m, b) && !m->arm_rides[b - 104]; side++) {
            const int fo = side ? RARM_BICEP + 1 : ARM_FOREARM;
            float r0[12], r1[12], e = 0;
            for (int f = 0; f < 3 && e < 0.02f; f++) {
                const float * F = m->mats + (size_t)(f * (m->nframes - 1) / 2) * (size_t)m->nbones * 12;
                if (!rel34(F + fo * 12, F + b * 12, f ? r1 : r0))
                    e = 1;
                for (int k = 0; k < 12 && f; k++)
                    e += fabsf(r1[k] - r0[k]);
            }
            if (e < 0.02f)
                m->arm_rides[b - 104] = (uint8_t)fo;
        }
}

// how deep in the trunk a ball of radius r at p is, metres (0: clear of it), and the way out of it (or NULL)
static float in_trunk(const Band3D * m, float (*M)[12], const float p[3], float r, float out[3])
{
    float most = 0;
    for (int b = 1; b <= 4; b++) {
        const float * A = M[b], d[3] = {p[0] - A[3], p[1] - A[7], p[2] - A[11]}, * y = m->trunk_y[b - 1];
        const float s2 = A[1] * A[1] + A[5] * A[5] + A[9] * A[9], qy = (A[1] * d[0] + A[5] * d[1] + A[9] * d[2]) / s2;
        if (qy < y[0] || qy > y[1] || qy < TRUNK_Y - 0.02f || qy > 1.5f)
            continue;
        const float at = fmaxf(0, fminf(TRUNK_N - 1.001f, (qy - TRUNK_Y) / 0.03f)), w = at - floorf(at);
        const float * e0 = m->trunk[(int)at], * e1 = m->trunk[(int)at + 1];
        const float rx = e0[2] + (e1[2] - e0[2]) * w + r, rz = e0[3] + (e1[3] - e0[3]) * w + r;
        const float ex = ((A[0] * d[0] + A[4] * d[1] + A[8] * d[2]) / s2 - e0[0] - (e1[0] - e0[0]) * w) / rx;
        const float ez = ((A[2] * d[0] + A[6] * d[1] + A[10] * d[2]) / s2 - e0[1] - (e1[1] - e0[1]) * w) / rz;
        const float rho = sqrtf(ex * ex + ez * ez);
        if (rho >= 1)
            continue;
        const float g = sqrtf(ex * ex / (rx * rx) + ez * ez / (rz * rz)), deep = g > 1e-4f ? (1 - rho) * rho / g : fminf(rx, rz);
        if (deep <= most)
            continue;
        most = deep;
        if (out) {
            const float gx = ex / rx, gz = ez / rz;
            for (int k = 0; k < 3; k++)
                out[k] = A[k * 4] * gx + A[k * 4 + 2] * gz;
            unit3(out);
        }
    }
    return most;
}

// what's wrong with an elbow at E between a shoulder S and a wrist W: how much of the arm is in the body (square centimetres, five times over:
// a swing of the elbow is cheaper than being in it at all)
static float elbow_cost(const Band3D * m, float (*M)[12], const float S[3], const float E[3], const float W[3])
{
    static const float at[4][3] = {{1, 0, 0.052f}, {0.8f, 0.35f, 0.047f}, {0.5f, 0.7f, 0.04f}, {0.6f, -0.35f, 0.055f}};    // its weight, how far on toward the wrist (- the shoulder), the arm's radius there
    float c = 0;
    for (int i = 0; i < 4; i++) {
        const float k = fabsf(at[i][1]), * to = at[i][1] < 0 ? S : W;
        const float p[3] = {E[0] + (to[0] - E[0]) * k, E[1] + (to[1] - E[1]) * k, E[2] + (to[2] - E[2]) * k};
        const float deep = (in_trunk(m, M, p, at[i][2], NULL) - 0.004f) * 100;
        c += deep > 0 ? 5 * at[i][0] * deep * deep : 0;
    }
    return c;
}

static float smooth01(float x, float a, float b)
{
    x = (x - a) / (b - a);
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return x * x * (3 - 2 * x);
}

// a, b, a x b as the columns of R (a and b square to each other, a unit long each)
static void frame3(const float a[3], const float b[3], float R[9])
{
    float c[3];
    cross3(a, b, c);
    for (int r = 0; r < 3; r++)
        R[r * 3] = a[r], R[r * 3 + 1] = b[r], R[r * 3 + 2] = c[r];
}

// a limb bone set: the bind's way d and crease h onto d1 and h1, k as long along it, kc across; the bind's point j at the point to
static void limb_set(float * o, const float d[3], const float h[3], const float d1[3], const float h1[3], float k, const float kc[2], const float j[3], const float to[3])
{
    float A[9], B[9];
    frame3(d, h, A), frame3(d1, h1, B);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++)
            o[r * 4 + c] = B[r * 3] * A[c * 3] * k + B[r * 3 + 1] * A[c * 3 + 1] * kc[0] + B[r * 3 + 2] * A[c * 3 + 2] * kc[1];
        o[r * 4 + 3] = to[r] - o[r * 4] * j[0] - o[r * 4 + 1] * j[1] - o[r * 4 + 2] * j[2];
    }
}

// the turn of X against B about the axis a of B's own space, radians (the twist of a swing and a twist)
static float roll_about(const float * B, const float * X, const float a[3])
{
    float R[9];         // B^T X, their sizes out of it
    for (int c = 0; c < 3; c++) {
        const float n = 1 / (sqrtf(X[c] * X[c] + X[4 + c] * X[4 + c] + X[8 + c] * X[8 + c]) + 1e-9f);
        for (int r = 0; r < 3; r++) {
            const float nb = sqrtf(B[r] * B[r] + B[4 + r] * B[4 + r] + B[8 + r] * B[8 + r]) + 1e-9f;
            R[r * 3 + c] = (B[r] * X[c] + B[4 + r] * X[4 + c] + B[8 + r] * X[8 + c]) * n / nb;
        }
    }
    const float v = (R[7] - R[5]) * a[0] + (R[2] - R[6]) * a[1] + (R[3] - R[1]) * a[2], w = 1 + R[0] + R[4] + R[8];
    return fabsf(v) < 1e-6f && fabsf(w) < 1e-6f ? 0 : 2 * atan2f(v, w);
}

// a hand moved by g, with its fingers and the mic it has
static void hand_shift(const Band3D * m, float (*M)[12], int side, const float g[3])
{
    const int pa = side ? RARM_PALM : ARM_PALM, f0 = side ? 48 : 33;
    bool mic = false;
    if (m->nbones == 128 && acc_ok(m, 125) && strstr(m->name, "vocal")) {
        float mc[3], hc[2][3], e[2];
        xf(M[125], m->bcen[125], mc);
        for (int h = 0; h < 2; h++) {
            const int b = h ? RARM_PALM : ARM_PALM;
            xf(M[b], m->bcen[b], hc[h]);
            e[h] = (mc[0] - hc[h][0]) * (mc[0] - hc[h][0]) + (mc[1] - hc[h][1]) * (mc[1] - hc[h][1]) + (mc[2] - hc[h][2]) * (mc[2] - hc[h][2]);
        }
        mic = !m->mic_in_stand && e[side] < 0.12f * 0.12f && e[side] <= e[!side];
    }
    for (int b = f0 - 1; b < f0 + 15; b++) {
        float * o = M[b < f0 ? pa : b];
        o[3] += g[0], o[7] += g[1], o[11] += g[2];
    }
    if (mic)
        M[125][3] += g[0], M[125][7] += g[1], M[125][11] += g[2];
}

static bool old_arms(void)
{
#ifndef __vita__
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_OLDARMS") != NULL;
    return v;
#else
    return false;
#endif
}

// x brought to 'to' as a weight on a damped spring is, w a second its pace: it starts and stops softly, whatever the frame's length
static float spring_to(float * x, float * v, float to, float w, float dt)
{
    const float y = *x - to, k = (*v + w * y) * dt, e = expf(-w * dt);
    *x = to + (y + k) * e;
    *v = (*v - w * k) * e;
    return *x;
}

// the way World Tour's players bend an elbow (out, down and back in the chest's axes C) across the line u from the shoulder to the hand
static void elbow_natural(const float C[3][3], float sg, const float u[3], float n[3])
{
    for (int k = 0; k < 3; k++)
        n[k] = C[0][k] * 0.45f * sg - C[1][k] * 0.75f + C[2][k] * 0.45f;
    const float nu = dot3(n, u);
    for (int k = 0; k < 3; k++)
        n[k] -= u[k] * nu;
    if (unit3(n) < 0.05f) {
        cross3(u, C[0], n);
        unit3(n);
    }
}

// a hand that holds nothing, brought out of the body till it and the forearm to it are clear (S the shoulder, a and b the arm's two lengths,
// palm the palm's middle from the wrist W): 15 cm of it at most
static void hand_clear(const Band3D * m, float (*M)[12], const float C[3][3], float sg, const float S[3], float a, float b, const float palm[3], float W[3])
{
    const float W0[3] = {W[0], W[1], W[2]};
    for (int round = 0; round < 3; round++) {
        float u[3] = {W[0] - S[0], W[1] - S[1], W[2] - S[2]}, n[3], E[3], out[3] = {0, 0, 0}, by = 0;
        const float L = fminf(fmaxf(unit3(u), fabsf(a - b) + 0.02f), (a + b) * 0.998f), x = (a * a + L * L - b * b) / (2 * L), hh = sqrtf(fmaxf(1e-8f, a * a - x * x));
        elbow_natural(C, sg, u, n);
        for (int k = 0; k < 3; k++)
            E[k] = S[k] + u[k] * x + n[k] * hh;
        static const float at[4][3] = {{1, 0.035f, 1}, {1, 0.04f, 1}, {0.7f, 0.035f, 0.7f}, {0.4f, 0.04f, 0.6f}};      // how far down the forearm, its radius, how much of the hand's move it gets
        for (int i = 0; i < 4; i++) {
            float p[3], o[3];
            for (int k = 0; k < 3; k++)
                p[k] = E[k] + (W[k] - E[k]) * at[i][0] + (i == 1 ? palm[k] : 0);
            const float deep = in_trunk(m, M, p, at[i][1], o) / at[i][2];
            if (deep > by)
                by = deep, memcpy(out, o, sizeof(out));
        }
        if (by < 0.002f)
            break;
        for (int k = 0; k < 3; k++)
            W[k] += out[k] * by;
    }
    float d[3] = {W[0] - W0[0], W[1] - W0[1], W[2] - W0[2]};
    const float l = unit3(d);
    for (int k = 0; k < 3; k++)
        W[k] = W0[k] + d[k] * fminf(l, 0.15f);
}

// charted: the chart has the fret hand (the layers' arm); sticks: a drummer's arms (drum_sticks)
// A singer's mic goes from hand to hand, it isn't in the one and then in the other: which hand has it is whichever is nearer, frame by frame, and it hopped
// 13 cm. What a frame has it off from where it was going is kept, and let go of over a tenth of a second
static void mic_pass(Band3D * m, float (*M)[12], double stamp)
{
    if (m->nbones != 128 || !m->bcen_ok || !acc_ok(m, 125) || !acc_ok(m, 4) || !strstr(m->name, "vocal"))
        return;
    float C[3][3], p[3], w[3], at[3];
    for (int c = 0; c < 3; c++) {
        C[c][0] = M[4][c], C[c][1] = M[4][4 + c], C[c][2] = M[4][8 + c];
        unit3(C[c]);
    }
    xf(M[125], m->bcen[125], p);
    xf(M[4], m->bcen[4], w);
    for (int k = 0; k < 3; k++)
        w[k] = p[k] - w[k];
    for (int c = 0; c < 3; c++)
        at[c] = dot3(w, C[c]);
    const float dt = (float)(stamp - m->mic_t);
    if (m->mic_t && dt > 0 && dt < 0.1f) {
        float off[3], n = 0;
        for (int c = 0; c < 3; c++)
            off[c] = m->mic_was[c] + m->mic_v[c] * dt - at[c], n += off[c] * off[c];
        const float keep = expf(-dt * 22);
        // (further: thrown, or another move. And one alone: its speed's learnt again after it)
        const bool hop = m->mic_rest <= 0 && n > 0.05f * 0.05f && n < 0.4f * 0.4f;
        m->mic_rest = hop ? 6 : m->mic_rest - (m->mic_rest > 0);
        for (int c = 0; c < 3; c++) {
            m->mic_off[c] = hop ? m->mic_off[c] + off[c] : m->mic_off[c] * keep;
            m->mic_v[c] = hop ? 0 : (at[c] - m->mic_was[c]) / dt;
        }
        n = dot3(m->mic_off, m->mic_off);
        if (n > 0.4f * 0.4f)
            memset(m->mic_off, 0, sizeof(m->mic_off));
        else if (n > 1e-6f)
            for (int k = 0; k < 3; k++)
                M[125][k * 4 + 3] += m->mic_off[0] * C[0][k] + m->mic_off[1] * C[1][k] + m->mic_off[2] * C[2][k];
    } else
        memset(m->mic_off, 0, sizeof(m->mic_off)), memset(m->mic_v, 0, sizeof(m->mic_v));
    memcpy(m->mic_was, at, sizeof(at));
    m->mic_t = stamp;
}

// a way (unit) no more than so many radians round from what it was, that kept in the chest's axes; true: it was held back
static bool turn_most(float v[3], const float was[3], const float C[3][3], float most)
{
    float w[3], cr[3];
    for (int k = 0; k < 3; k++)
        w[k] = was[0] * C[0][k] + was[1] * C[1][k] + was[2] * C[2][k];
    cross3(w, v, cr);
    const float an = atan2f(sqrtf(dot3(cr, cr)), dot3(w, v));
    if (an <= most || an > 3.1f)
        return false;
    const float s0 = sinf(an - most) / sinf(an), s1 = sinf(most) / sinf(an);
    for (int k = 0; k < 3; k++)
        v[k] = w[k] * s0 + v[k] * s1;
    unit3(v);
    return true;
}

static void arms_set(Band3D * m, float (*M)[12], double stamp, bool charted, bool sticks)
{
    if (old_arms() || m->nbones < 128 || !m->mats)
        return;
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (!m->bcen_ok)
        bcen_init(m);
    if (!m->trunk_ok)
        bind_trunk(m);
    if (m->trunk_ok < 0)
        return;
    // a singer's hands that hold nothing (how far each is from the stand and from the mic)
    float hold[2][2] = {{0, 0}, {0, 0}};
    if (m->nbones == 128 && strstr(m->name, "vocal") && acc_ok(m, 122) && acc_ok(m, 124) && acc_ok(m, 125))
        grab_ways(m, M, hold);
    float C[3][3];                      // the chest's axes in the pose (rows here: its right-left, up, back)
    for (int c = 0; c < 3; c++) {
        C[c][0] = M[4][c], C[c][1] = M[4][4 + c], C[c][2] = M[4][8 + c];
        unit3(C[c]);
    }
    for (int side = 0; side < 2; side++) {
        if ((side ? m->rarm_ok : m->arm_ok) <= 0)
            continue;
        const float (*j)[3] = side ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j, sg = side ? 1 : -1;
        const int bi = side ? RARM_BICEP : ARM_BICEP, fo = bi + 1, pa = bi + 2, cl = bi - 1;
        ElbowWas * was = &m->elbow[side];
        // the arm as it's modelled: the upper arm's way, the forearm's, how long each is, and the crease (across the arm, in the body's own plane)
        float d[3], f[3], h[3] = {0.7071f, -0.7071f * -sg, 0}, hf[3];
        for (int k = 0; k < 3; k++)
            d[k] = j[1][k] - j[0][k], f[k] = j[2][k] - j[1][k];
        float a = unit3(d), b = unit3(f);
        if (a < 0.1f || b < 0.1f)
            continue;
        const float hd = dot3(h, d);
        for (int k = 0; k < 3; k++)
            h[k] -= d[k] * hd;
        unit3(h);
        const float hq = dot3(h, f);
        for (int k = 0; k < 3; k++)
            hf[k] = h[k] - f[k] * hq;
        unit3(hf);
        // the sizes their model's own frames have them at: how long each is, and how thick the two ways across (a rocker's own build: Lars's are twice Riki's. Taken from
        // the pose, held to a sixth more or less for the mixes that press an arm flat, every arm past that was the plain one)
        float ka[2], kc[2][2];
        for (int g = 0; g < 2; g++) {
            const float * B = m->mats ? m->mats + (bi + g) * 12 : M[bi + g];
            float A[9], k_[3];
            frame3(g ? f : d, g ? hf : h, A);
            for (int w = 0; w < 3; w++) {
                float l = 0;
                for (int r = 0; r < 3; r++) {
                    const float v = B[r * 4] * A[w] + B[r * 4 + 1] * A[3 + w] + B[r * 4 + 2] * A[6 + w];
                    l += v * v;
                }
                l = sqrtf(l), k_[w] = l > (w ? 0.35f : 0.8f) && l < (w ? 2.4f : 1.25f) ? l : 1;
            }
            ka[g] = k_[0], kc[g][0] = k_[1], kc[g][1] = k_[2];
        }
        a *= ka[0], b *= ka[1];
        // the shoulder: the body's, a little off it as some of their clips slide it (past 6 cm it was torn off)
        float S0[3], S[3], sd[3], W[3], was_w[3], E0[3], u[3];
        xf(M[cl], j[0], S0);
        xf(M[bi], j[0], sd);
        for (int k = 0; k < 3; k++)
            sd[k] -= S0[k];
        const float keep = 1 - smooth01(sqrtf(dot3(sd, sd)), 0.025f, 0.06f);
        for (int k = 0; k < 3; k++)
            S[k] = S0[k] + sd[k] * keep;
        xf(M[pa], j[2], W);
        memcpy(was_w, W, sizeof(W));
        // a hand that holds nothing isn't in the body either
        const double since = stamp - was->t;
        const bool lately = was->set && since >= 0 && since < 0.25;
        float push[3] = {0, 0, 0}, W1[3];
        memcpy(W1, W, sizeof(W1));
        if (hold[side][0] > 0.10f && hold[side][1] > 0.14f) {
            float palm[3];
            xf(M[pa], m->bcen[pa], palm);
            for (int k = 0; k < 3; k++)
                palm[k] -= W[k];
            hand_clear(m, M, (const float (*)[3])C, sg, S, a, b, palm, W);
        }
        // (in and out of it over a few frames: from one to the next the hand was up to 15 cm somewhere else)
        for (int c = 0; c < 3; c++)
            push[c] = (W[0] - W1[0]) * C[c][0] + (W[1] - W1[1]) * C[c][1] + (W[2] - W1[2]) * C[c][2];
        for (int c = 0; c < 3; c++)
            was->push[c] = lately ? was->push[c] + (push[c] - was->push[c]) * (1 - expf(-(float)since * 16)) : push[c];
        for (int k = 0; k < 3; k++)
            W[k] = W1[k] + was->push[0] * C[0][k] + was->push[1] * C[1][k] + was->push[2] * C[2][k];
        // out of reach: the shoulder goes with it 3 cm, the arm gives 8 parts in 100, the rest the hand gives
        for (int k = 0; k < 3; k++)
            u[k] = W[k] - S[k];
        float L = unit3(u), full = (a + b) * 0.998f, give = 1;
        if (L < 1e-3f)
            continue;
        if (L > full) {
            const float s = fminf(L - full, 0.03f);
            for (int k = 0; k < 3; k++)
                S[k] += u[k] * s;
            L -= s;
            give = fminf(1.08f, fmaxf(1, L / full));
            L = fminf(L, full * give);
            a *= give, b *= give;
        }
        L = fmaxf(L, fabsf(a - b) * 1.02f + 0.02f);
        const float x = (a * a + L * L - b * b) / (2 * L), hh = sqrtf(fmaxf(1e-8f, a * a - x * x));
        // the natural way for this elbow (across the line from the shoulder to the wrist), and round from it
        float n[3], q[3];
        for (int k = 0; k < 3; k++)
            W[k] = S[k] + u[k] * L;
        elbow_natural((const float (*)[3])C, sg, u, n);
        cross3(u, n, q);
        // the pose's own: as far as its forearm did swing in the elbow's plane, off the line at all, and not backwards
        float p[3], pu = 0, own = 0;
        xf(M[fo], j[1], E0);
        for (int k = 0; k < 3; k++)
            p[k] = E0[k] - S[k], pu += p[k] * u[k];
        for (int k = 0; k < 3; k++)
            p[k] -= u[k] * pu;
        const float off = unit3(p);
        if (off > 1e-4f) {
            const float * B = M[bi], * F = M[fo];
            float g[3], hw[3], sidew = 0;
            for (int r = 0; r < 3; r++)
                g[r] = F[r * 4] * f[0] + F[r * 4 + 1] * f[1] + F[r * 4 + 2] * f[2], hw[r] = B[r * 4] * h[0] + B[r * 4 + 1] * h[1] + B[r * 4 + 2] * h[2];
            unit3(g), unit3(hw);
            sidew = fabsf(dot3(g, hw));        // (the sine of how far sideways the forearm goes: 0 on a hinge)
            own = atan2f(dot3(p, q), dot3(p, n));
            // (the chart's fret arm: never, its elbow is the layers' and an attach's; the sticks' arms were solved with theirs in mind)
            const float w = (charted && !side ? 0 : sticks ? 1 : 1 - smooth01(sidew, 0.2f, 0.57f)) * smooth01(off, 0.02f, 0.07f) * (1 - smooth01(fabsf(own), 1.22f, 2.27f));
            const float ab = fabsf(own), lim = 0.785f, soft = 0.436f;         // (45 degrees round as it is, 70 at most)
            own = (own < 0 ? -1 : 1) * (ab < lim ? ab : lim + soft * tanhf((ab - lim) / soft)) * w;
        }
        // clear of the body: the least swing that does it
        float E[3], way[3], clear = 0;
        const double dt = stamp - was->t;
        const bool on = was->set && dt >= 0 && dt < 0.25;
        #define ELBOW_AT(z) do { const float c_ = cosf(z), s_ = sinf(z); for (int k = 0; k < 3; k++) way[k] = n[k] * c_ + q[k] * s_, E[k] = S[k] + u[k] * x + way[k] * hh; } while (0)
        if (on && !sticks)          // (what's trusted of it comes and goes with the moves)
            own = spring_to(&was->own, &was->own_v, own, 18, (float)dt);
        else
            was->own = own, was->own_v = 0;
        ELBOW_AT(own);
        if (elbow_cost(m, M, S, E, W) > 0.05f) {
            enum { TRY = 13, MIDDLE = TRY / 2 };
            const float step = 0.2618f;             // (15 degrees)
            float cost[TRY];
            int best = -1;
            for (int i = 0; i < TRY; i++) {
                const float z = (i - MIDDLE) * step, t = z * 5.73f, t2 = on ? (z - was->clear) * 5.73f : 0;
                cost[i] = 1e9f;
                if (fabsf(own + z) > 2.0f)
                    continue;
                ELBOW_AT(own + z);
                cost[i] = elbow_cost(m, M, S, E, W) + 0.12f * t * t + 0.1f * t2 * t2;
                best = best < 0 || cost[i] < cost[best] ? i : best;
            }
            if (best >= 0) {
                clear = (best - MIDDLE) * step;
                if (best > 0 && best < TRY - 1 && cost[best - 1] < 1e8f && cost[best + 1] < 1e8f) {
                    const float e = cost[best - 1] - 2 * cost[best] + cost[best + 1];
                    clear += e > 1e-6f ? step / 2 * (cost[best - 1] - cost[best + 1]) / e : 0;
                }
            }
        }
#ifndef __vita__
        if (getenv("GHV_ELBOWLOG") && strstr(m->name, getenv("GHV_ELBOWLOG")))     // tests: an elbow's own way, what clears the body, and what it was
            fprintf(stderr, "elbow %s %c t%.3f own %.0f clear %.0f was %.0f on %d cost %.1f\n", m->name, side ? 'R' : 'L', stamp, own * 57.3f, clear * 57.3f, was->clear * 57.3f, on, elbow_cost(m, M, S, E, W));
#endif
        if (on)
            clear = spring_to(&was->clear, &was->clear_v, clear, fabsf(clear) > fabsf(was->clear) ? 26 : 14, (float)dt);     // (out of it quicker than back)
        else
            was->clear = clear, was->clear_v = 0;
        ELBOW_AT(own + clear);
        {
            // and never round faster than an arm goes: the natural way itself turns over where the hand crosses in front of the shoulder
            float w0[3] = {0, 0, 0};
            for (int k = 0; on && k < 3; k++)
                w0[k] = was->way[0] * C[0][k] + was->way[1] * C[1][k] + was->way[2] * C[2][k];
            const float al = dot3(w0, u);
            for (int k = 0; k < 3; k++)
                w0[k] -= al * u[k];
            if (on && unit3(w0) > 0.2f) {
                float cr[3];
                cross3(w0, way, cr);
                const float an = atan2f(dot3(cr, u), dot3(w0, way)), most = (sticks ? 16 : 9) * (float)dt;
                if (fabsf(an) > most) {
                    const float z = an < 0 ? -most : most, c_ = cosf(z), s_ = sinf(z);
                    float side_[3];
                    cross3(u, w0, side_);
                    for (int k = 0; k < 3; k++)
                        way[k] = w0[k] * c_ + side_[k] * s_, E[k] = S[k] + u[k] * x + way[k] * hh;
                }
            }
            // ... nor the upper arm itself: a hand passing its own shoulder turns the line from the one to the other right over, and the arm was on the
            // other side the next frame, 37 cm away. The two bones go as fast as an arm can, the hand after them
            float e1[2][3];
            for (int k = 0; k < 3; k++)
                e1[0][k] = E[k] - S[k], e1[1][k] = W[k] - E[k];
            const float el = unit3(e1[0]);
            if (unit3(e1[1]) > 0.05f && el > 0.05f && on && !sticks && !(charted && !side)) {
                bool held = turn_most(e1[0], was->at[0], (const float (*)[3])C, 14 * (float)dt);
                if (held)
                    for (int k = 0; k < 3; k++)
                        E[k] = S[k] + e1[0][k] * el, e1[1][k] = W[k] - E[k];
                unit3(e1[1]);
                held |= turn_most(e1[1], was->at[1], (const float (*)[3])C, 20 * (float)dt);
                if (held) {
                    for (int k = 0; k < 3; k++)
                        W[k] = E[k] + e1[1][k] * b, u[k] = W[k] - S[k];
                    if (unit3(u) > 1e-3f) {
                        const float ew = dot3(e1[0], u);
                        float w2[3];
                        for (int k = 0; k < 3; k++)
                            w2[k] = e1[0][k] - u[k] * ew;
                        if (unit3(w2) > 1e-2f)
                            memcpy(way, w2, sizeof(way));
                    }
                }
            }
            for (int c = 0; c < 3; c++)
                was->way[c] = dot3(way, C[c]), was->at[0][c] = dot3(e1[0], C[c]), was->at[1][c] = dot3(e1[1], C[c]);
        }
        #undef ELBOW_AT
        // the two bones, creased where they bend
        float d1[3], f1[3], h1[3], rides[8][12];
        cross3(way, u, h1);
        int nr = 0, rb[8];
        for (int k = 0; k < 3; k++)
            d1[k] = E[k] - S[k], f1[k] = W[k] - E[k];
        unit3(d1), unit3(f1), unit3(h1);
        for (int bn = 104; bn <= 111 && nr < 8; bn++)            // (what else they wear on the forearm goes with it)
            if (m->arm_rides[bn - 104] == fo && rel34(M[fo], M[bn], rides[nr]))
                rb[nr++] = bn;
        limb_set(M[bi], d, h, d1, h1, ka[0] * give, kc[0], j[0], S);
        limb_set(M[fo], f, hf, f1, h1, ka[1] * give, kc[1], j[1], E);
        for (int i = 0; i < nr; i++)
            mat_mul34(M[fo], rides[i], M[rb[i]]);
        const float g[3] = {W[0] - was_w[0], W[1] - was_w[1], W[2] - was_w[2]};
        if (dot3(g, g) > 1e-10f)
            hand_shift(m, M, side, g);
        float roll = roll_about(M[cl], M[bi], d);
        if (on)
            roll += 6.2831853f * roundf((was->roll - roll) / 6.2831853f);
        was->roll = roll, was->t = stamp, was->set = true;
    }
}

// The upper arm's roll shared out as the forearm's is (forearm_twist): World Tour's skeleton has two helpers up each upper arm (21 and 23 on the
// left, 22 and 24) that its runtime turns back by part of the roll; the frames carry them as copies, and all of it, up to 115 degrees, fell on
// the shoulder's skin, wrung like a towel. The top one keeps a fifth of the roll, the middle one a little over half
static void shoulder_twist(Band3D * m, float (*M)[12], double stamp)
{
    if (old_arms() || m->nbones < 128 || m->trunk_ok <= 0)
        return;
    for (int side = 0; side < 2; side++) {
        const ElbowWas * was = &m->elbow[side];
        if ((side ? m->rarm_ok : m->arm_ok) <= 0 || !was->set || was->t != stamp)
            continue;
        const float (*j)[3] = side ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
        const int bi = side ? RARM_BICEP : ARM_BICEP;
        float a[3] = {j[1][0] - j[0][0], j[1][1] - j[0][1], j[1][2] - j[0][2]};
        unit3(a);
        const float roll = was->roll > 2.4f ? 2.4f : was->roll < -2.4f ? -2.4f : was->roll;
        for (int g = 0; g < 2; g++) {
            const int hb = (side ? 22 : 21) + g * 2;
            float rel[12], T[12], X[12];
            if (!rel34(M[bi], M[hb], rel))
                continue;
            const float t = -roll * (g ? 0.45f : 0.8f), c = cosf(t), s = sinf(t), v = 1 - c;
            const float R[9] = {v * a[0] * a[0] + c, v * a[0] * a[1] - s * a[2], v * a[0] * a[2] + s * a[1], v * a[0] * a[1] + s * a[2], v * a[1] * a[1] + c,
                                v * a[1] * a[2] - s * a[0], v * a[0] * a[2] - s * a[1], v * a[1] * a[2] + s * a[0], v * a[2] * a[2] + c};
            for (int r = 0; r < 3; r++) {
                for (int k = 0; k < 3; k++)
                    T[r * 4 + k] = R[r * 3 + k];
                T[r * 4 + 3] = j[0][r] - R[r * 3] * j[0][0] - R[r * 3 + 1] * j[0][1] - R[r * 3 + 2] * j[0][2];
            }
            mat_mul34(T, rel, X);
            mat_mul34(M[bi], X, M[hb]);
        }
    }
}

static bool foot_prop(const Band3D * m, int b);
static void mul34(const float A[12], const float B[12], float o[12])
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = A[r * 4] * B[c] + A[r * 4 + 1] * B[4 + c] + A[r * 4 + 2] * B[8 + c] + (c == 3 ? A[r * 4 + 3] : 0);
}

// The mic is somebody's: a hand's, or the stand's. One pose mixed into another had it in the hand here and in its clip there, and on the way it flew across in between, over a metre of air in a second and a half; from hand
// to hand too. It stays with who has it till the next one's right by it, or the picture cuts; a hand that's to sing with it has it at once
static void mic_hold(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_MICFLIES") != NULL;           // tests: as the mixed pose has it
    if (off)
        return;
#endif
    if (m->nbones < 126 || !m->bcen_ok || !strstr(m->name, "vocal") || !acc_ok(m, 124) || !acc_ok(m, 125) || !acc_ok(m, 10) || !acc_ok(m, 14))
        return;
    static const int bone[3] = {10, 14, 124};
    static const float there[3] = {0.118f, 0.118f, 0.13f};          // (how far its middle is from a palm's, or the clip's, when it's in it)
    float mic[3], far_[3];
    xf(M[125], m->bcen[125], mic);
    if (!isfinite(mic[0] + mic[1] + mic[2]))
        return;
    int near_ = 0;
    for (int i = 0; i < 3; i++) {
        float p[3];
        xf(M[bone[i]], m->bcen[bone[i]], p);
        far_[i] = sqrtf((p[0] - mic[0]) * (p[0] - mic[0]) + (p[1] - mic[1]) * (p[1] - mic[1]) + (p[2] - mic[2]) * (p[2] - mic[2])) / there[i];
        near_ = far_[i] < far_[near_] ? i : near_;
    }
    const double dt = d->stamp - m->mh.t;
    m->mh.t = d->stamp;
    float rel[12];
    if (!m->mh.any || dt < 0 || dt > 0.5) {
        m->mh.any = far_[near_] < 1.6f && rel34(M[bone[near_]], M[125], m->mh.rel);
        m->mh.of = near_, m->mh.ease = m->mh.wait = 0;
        return;
    }
    const int of = m->mh.of;
#ifndef __vita__
    if (getenv("GHV_FLOATLOG"))
        fprintf(stderr, "owner %.3f of %d far %.2f %.2f %.2f wait %.2f ease %.2f off %.2f\n", d->stamp, of, far_[0], far_[1], far_[2], m->mh.wait, m->mh.ease, m->sr.off);
#endif
    if (far_[of] < 1 && (near_ == of || far_[near_] > 0.55f * far_[of])) {
        if (far_[of] < 0.72f && rel34(M[bone[of]], M[125], rel))
            memcpy(m->mh.rel, rel, sizeof(rel));        // (it's theirs, as the pose has it; not as it's on its way out of there)
        m->mh.wait = 0;
    } else {
        float stay[12], c[3];
        mul34(M[bone[of]], m->mh.rel, stay);
        xf(stay, m->bcen[125], c);
        const float gap = sqrtf((c[0] - mic[0]) * (c[0] - mic[0]) + (c[1] - mic[1]) * (c[1] - mic[1]) + (c[2] - mic[2]) * (c[2] - mic[2]));
        m->mh.wait = far_[near_] < 1 && near_ != of ? m->mh.wait + (float)dt : 0;
        if (m->mh.wait > 0 && (gap < 0.30f || d->fresh || d->cut || m->mh.wait > (near_ == 2 ? 2.5f : 0.10f)) && rel34(M[bone[near_]], M[125], rel)) {
            m->mh.was = of, memcpy(m->mh.rel_was, m->mh.rel, sizeof(rel)), m->mh.ease = gap < 0.30f && !d->fresh ? 1 : 0;
            m->mh.of = near_, memcpy(m->mh.rel, rel, sizeof(rel)), m->mh.wait = 0;
        } else
            memcpy(M[125], stay, sizeof(stay));
    }
    if (m->mh.ease > 0) {
        // (handed over: a seventh of a second)
        float had[12];
        m->mh.ease = fmaxf(0, m->mh.ease - (float)dt / 0.14f);
        const float k = m->mh.ease * m->mh.ease * (3 - 2 * m->mh.ease);
        mul34(M[bone[m->mh.was]], m->mh.rel_was, had);
        for (int i = 0; i < 12; i++)
            M[125][i] += (had[i] - M[125][i]) * k;
    }
}

// The mic stand by itself. A singer's performance has the stand as the one it was filmed with had it, swayed and leaned and carried with a hand on it - and it went on so when another move had taken them across the stage with
// the mic: an empty stand rocking 31 degrees over and sliding about with nobody near ("singer floating mic and stand issue" - Davi). With no hand on it and nobody singing at it, it stands: upright, its foot on the
// boards, where it was let go of. A hand coming back to it has it again
static void stand_rest(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_STANDGHOST") != NULL;         // tests: as the move has it, whoever's there
    if (off)
        return;
#endif
    if (m->nbones < 126 || !m->bcen_ok || !strstr(m->name, "vocal") || !acc_ok(m, 122) || !acc_ok(m, 124) || !acc_ok(m, 125))
        return;
    if (!m->sr.foot_ok) {
        // its foot: the lowest of it, as it's modelled (upright)
        const B3Mesh * me = &m->lod[0];
        float low = 1e9f, sum[3] = {0, 0, 0};
        for (int pass = 0; pass < 2; pass++)
            for (int pi = 0; pi < me->nparts; pi++)
                for (int i = 0; i < me->parts[pi].vc; i++) {
                    const B3Vert * v = &me->parts[pi].v[i];
                    if (ROUND_IN(&me->parts[pi], i) || v->j[0] != 122)
                        continue;
                    if (!pass)
                        low = fminf(low, v->p[1]);
                    else if (v->p[1] < low + 0.06f)
                        sum[0] += v->p[0], sum[1] += 1, sum[2] += v->p[2];
                }
        if (low > 1e8f || sum[1] < 1)
            return;
        m->sr.foot[0] = sum[0] / sum[1], m->sr.foot[1] = low, m->sr.foot[2] = sum[2] / sum[1];
        m->sr.tall = m->bcen[124][1] - low;
        m->sr.foot_ok = true;
    }
    float foot[3], clip[3], mic[3], hand[2][3];
    xf(M[122], m->sr.foot, foot), xf(M[124], m->bcen[124], clip), xf(M[125], m->bcen[125], mic);
    xf(M[10], m->bcen[10], hand[0]), xf(M[14], m->bcen[14], hand[1]);
    float ax[3] = {clip[0] - foot[0], clip[1] - foot[1], clip[2] - foot[2]}, e = 0, near_ = 9;
    const float l2 = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
    if (!isfinite(l2) || l2 < 0.2f * 0.2f)
        return;
    for (int c = 0; c < 3; c++)
        e += (mic[c] - clip[c]) * (mic[c] - clip[c]);
    const bool in_it = e < 0.13f * 0.13f;
    for (int h = 0; h < 2; h++) {
        float v[3] = {hand[h][0] - foot[0], hand[h][1] - foot[1], hand[h][2] - foot[2]}, k = (v[0] * ax[0] + v[1] * ax[1] + v[2] * ax[2]) / l2, q = 0;
        k = k < 0 ? 0 : k > 1.2f ? 1.2f : k;            // (a hand on the mic in its clip is over the pole's end)
        for (int c = 0; c < 3; c++)
            q += (v[c] - ax[c] * k) * (v[c] - ax[c] * k);
        near_ = fminf(near_, sqrtf(q));
    }
    // somebody's: a hand on the pole, or a mouth at the mic that's in it
    float want = smooth01(near_, 0.15f, 0.36f);
    if (in_it) {
        float q = 0;
        const float h[3] = {M[6][0] * m->bcen[6][0] + M[6][1] * m->bcen[6][1] + M[6][2] * m->bcen[6][2] + M[6][3], M[6][4] * m->bcen[6][0] + M[6][5] * m->bcen[6][1] + M[6][6] * m->bcen[6][2] + M[6][7],
                            M[6][8] * m->bcen[6][0] + M[6][9] * m->bcen[6][1] + M[6][10] * m->bcen[6][2] + M[6][11]};
        for (int c = 0; c < 3; c++)
            q += (mic[c] - h[c]) * (mic[c] - h[c]);
        want = fminf(want, smooth01(sqrtf(q), 0.34f, 0.60f));
    }
    const double dt = d->stamp - m->sr.t;
    const bool anew = !m->sr.any || dt < 0 || dt > 0.5;
    m->sr.t = d->stamp;
    // While it's theirs: how it would stand if it were let go of now, its pole straight up over its foot
    // (and at a cut, with nobody at it: as the move has it by now, so that they come back to it where they'll take it)
    if (!anew && m->sr.with_mic != in_it && m->sr.off >= 0.02f) {
        // (the mic back in it, or out of it: it stands where it stood)
        float rel[12];
        if (in_it && rel34(M[124], M[125], rel))
            mul34(m->sr.at[2], rel, m->sr.at[3]);
        m->sr.with_mic = in_it;
    }
    if (anew || (m->sr.off < 0.02f && want < 0.98f) || (d->cut && want > 0.98f && m->sr.off > 0.98f)) {
        static const float up[3] = {0, 1, 0};
        float R[9];
        turn_between(ax, up, R);
        for (int b = 0; b < 4; b++) {
            const float * a = M[122 + b];
            float * o = m->sr.at[b];
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 4; c++)
                    o[r * 4 + c] = R[r * 3] * (a[c] - (c == 3 ? foot[0] : 0)) + R[r * 3 + 1] * (a[4 + c] - (c == 3 ? foot[1] : 0)) + R[r * 3 + 2] * (a[8 + c] - (c == 3 ? foot[2] : 0));
                o[r * 4 + 3] += r == 1 ? 0 : foot[r];       // (and its foot on the floor)
            }
        }
        m->sr.any = true, m->sr.with_mic = in_it;
    }
    if (anew)
        m->sr.off = want;
    else {
        // (a third of a second to settle, or to be taken up again)
        const float step = (float)dt / (want > m->sr.off ? 0.32f : 0.22f);
        m->sr.off += want - m->sr.off > step ? step : want - m->sr.off < -step ? -step : want - m->sr.off;
    }
    const float k = m->sr.off * m->sr.off * (3 - 2 * m->sr.off);
    if (k < 0.002f)
        return;
    for (int b = 0; b < (in_it ? 4 : 3); b++)
        for (int i = 0; i < 12; i++)
            M[122 + b][i] += (m->sr.at[b][i] - M[122 + b][i]) * k;
}

#ifndef __vita__
// tests (GHV_POSEDUMP=file): every pose as it's drawn, for the kit's own eyes (arms.py: which arm's inside which body). A record:
// the model's name (32 bytes), its time (double), bones, what it is (1 a move of its own, 2 the kit's hands), the matrices
// tests (GHV_FLOATLOG): a singer's mic and stand as they're drawn: how far the mic is from the nearer hand and from its clip, where the stand's foot is and how far it leans, how far the nearer hand is from the pole
static void float_log(const Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_FLOATLOG") != NULL;
    if (!on || !strstr(m->name, "vocal") || m->nbones < 126 || !m->bcen_ok)
        return;
    float p[5][3];
    static const int b[5] = {125, 124, 122, 10, 14};
    for (int i = 0; i < 5; i++)
        xf(M[b[i]], m->bcen[b[i]], p[i]);
    #define FAR(a, c) sqrtf((p[a][0] - p[c][0]) * (p[a][0] - p[c][0]) + (p[a][1] - p[c][1]) * (p[a][1] - p[c][1]) + (p[a][2] - p[c][2]) * (p[a][2] - p[c][2]))
    const float hand = fminf(FAR(0, 3), FAR(0, 4)), clip = FAR(0, 1);
    float ax[3] = {p[1][0] - p[2][0], p[1][1] - p[2][1], p[1][2] - p[2][2]}, l = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), pole = 9;
    for (int h = 3; h < 5; h++) {
        float v[3] = {p[h][0] - p[2][0], p[h][1] - p[2][1], p[h][2] - p[2][2]}, k = (v[0] * ax[0] + v[1] * ax[1] + v[2] * ax[2]) / (l * l > 1e-6f ? l * l : 1), e = 0;
        k = k < 0 ? 0 : k > 1.15f ? 1.15f : k;
        for (int c = 0; c < 3; c++)
            e += (v[c] - ax[c] * k) * (v[c] - ax[c] * k);
        pole = fminf(pole, sqrtf(e));
    }
    fprintf(stderr, "float %.3f %s mic-hand %.3f mic-clip %.3f pole-hand %.3f foot %.3f %.3f %.3f lean %.0f long %.2f acc %d%d%d at %.2f %.2f %.2f\n", d->stamp, m->name, hand, clip, pole, p[2][0], p[2][1], p[2][2],
            l > 1e-4f ? acosf(fmaxf(-1, fminf(1, ax[1] / l))) * 57.3f : -1, l, acc_ok(m, 125), acc_ok(m, 124), acc_ok(m, 122), p[0][0], p[0][1], p[0][2]);
    #undef FAR
}

static void pose_dump(const Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static FILE * f;
    static int on = -1;
    if (on < 0) {
        const char * p = getenv("GHV_POSEDUMP");
        f = p ? fopen(p, "wb") : NULL;
        on = f != NULL;
    }
    if (!on || m->nbones < 128 || m->nbones > 134)
        return;
    static float every = -1;            // (GHV_POSEEVERY: one each so many seconds, not all of them)
    if (every < 0)
        every = getenv("GHV_POSEEVERY") ? (float)atof(getenv("GHV_POSEEVERY")) : 0;
    static float only[2] = {-1, -1};    // (GHV_POSEDUMP_AT="from to": those seconds of the song's own clock only, plat_test_song's)
    if (only[0] < 0) {
        only[0] = 0;
        if (getenv("GHV_POSEDUMP_AT"))
            sscanf(getenv("GHV_POSEDUMP_AT"), "%f %f", &only[0], &only[1]);
    }
    if (only[1] > 0 && (d->stamp - 5000 < only[0] || d->stamp - 5000 > only[1]))
        return;
    static struct { const Band3D * m; double t; } was[8];
    int w = 0;
    while (w < 7 && was[w].m && was[w].m != m)
        w++;
    if (every > 0 && was[w].m == m && d->stamp >= was[w].t && d->stamp - was[w].t < every)
        return;
    was[w].m = m, was[w].t = d->stamp;
    struct { char name[32]; double t; int32_t n, what; float M[134][12]; } r;
    memset(r.name, 0, sizeof(r.name));
    snprintf(r.name, sizeof(r.name), "%s", m->name);
    r.t = d->stamp, r.n = m->nbones, r.what = (d->live != NULL && d->fb == BAND3D_LIVE) | (d->sticks > 0) << 1;
    memcpy(r.M, M, sizeof(float) * 12 * (size_t)m->nbones);
    for (int b = 0; b < m->nbones && d->footlock; b++)          // (where they're put for their feet's sake is on top of the pose: what's seen is both)
        if (!foot_prop(m, b))
            r.M[b][3] += m->fl_off[0], r.M[b][7] += m->fl_dy, r.M[b][11] += m->fl_off[2];
    fwrite(&r, 48 + sizeof(float) * 12 * (size_t)m->nbones, 1, f);      // (one write a record: three threads pose)
}
#endif

// how far each hand (0 left, 1 right) is from the stand's pole (base to clip) and from the mic, metres
static void grab_ways(Band3D * m, float (*M)[12], float out[2][2])
{
    if (!m->bcen_ok)
        bcen_init(m);
    float base[3], clip[3], mic[3];
    xf(M[122], m->bcen[122], base);
    xf(M[124], m->bcen[124], clip);
    xf(M[125], m->bcen[125], mic);
    for (int h = 0; h < 2; h++) {
        float q[3], v[3], w[3], vv = 0, vw = 0, e = 0, f = 0;
        xf(M[h ? 14 : 10], m->bcen[h ? 14 : 10], q);
        for (int c = 0; c < 3; c++)
            v[c] = clip[c] - base[c], w[c] = q[c] - base[c], vv += v[c] * v[c], vw += v[c] * w[c];
        float t = vv > 1e-6f ? vw / vv : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        for (int c = 0; c < 3; c++)
            e += (w[c] - v[c] * t) * (w[c] - v[c] * t), f += (q[c] - mic[c]) * (q[c] - mic[c]);
        out[h][0] = sqrtf(e), out[h][1] = sqrtf(f);
    }
}

// Two poses facing different ways can't be mixed bone by bone: half way between front and back every bone is flat, and the
// guitarist shrank to a sheet of paper and opened out again facing the other way (Crazy Train, a moment that starts with
// their back to the crowd). The one is turned to face as the other, the two mixed, and the mix turned the share of the
// way: they turn round, whole. How far about the upright pose B's hips are turned from A's, the same way round as last time
// when it's nearly all the way about (which way flips there)
static float facing_turn(const Band3D * m, const float * A, const float * B, float * was)
{
    int h = m->anchor_bone[2];
    if (h < 0 || h >= m->nbones)
        return 0;
    const float * a = A + h * 12, * b = B + h * 12;
    float xx = b[0] * a[0] + b[1] * a[1] + b[2] * a[2], zz = b[8] * a[8] + b[9] * a[9] + b[10] * a[10];
    float xz = b[0] * a[8] + b[1] * a[9] + b[2] * a[10], zx = b[8] * a[0] + b[9] * a[1] + b[10] * a[2];
    float t = atan2f(xz - zx, xx + zz);
    // (on from where it was: past the back, taken the other way about only while still well behind them, it flipped as
    // they came round - and the mix with it, most of a turn in a frame)
    if (*was != 0)
        t += 6.2831853f * roundf((*was - t) / 6.2831853f);
    *was = t != 0 ? t : 1e-6f;
    return t;
}

// a pose turned by ang about the upright through its hips (not the singer's stand: it's the stage's)
static void turn_pose(const Band3D * m, float (*M)[12], float ang)
{
    float p[3], c = cosf(ang), s = sinf(ang);
    xf(M[m->anchor_bone[2]], m->anchor_at[2], p);
    for (int b = 0; b < m->nbones; b++) {
        if (m->stand_ok > 0 && b >= 122 && b <= 124)
            continue;
        float * o = M[b];
        o[3] -= p[0], o[11] -= p[2];
        for (int k = 0; k < 4; k++) {
            float x = o[k], z = o[8 + k];
            o[k] = c * x + s * z, o[8 + k] = c * z - s * x;
        }
        o[3] += p[0], o[11] += p[2];
    }
}

bool band3d_eases(void)
{
#ifdef __vita__
    return true;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_OLDEASE") == NULL;      // tests: drawn toward the new pose, as before
    return v;
#endif
}

// A change of what they're playing - another loop, a bar, a leap, a moment - without a seam. Drawn toward the new pose by a
// share a frame, half of the way was gone in the first sixtieth of a second: a flick at every change, and where the new
// one stands somewhere else (a leap's clip starts 60 cm off) the whole body dragged over the floor in a few frames. Now
// the body goes on as it was moving and settles into the new pose: what's left of the old one (how far off each bone was,
// and how fast it was going against the new one's own motion) dies away as a spring at rest would have it. Where they
// stand goes to the foot lock, which takes them home as their feet lift. The frames themselves are followed exactly, as
// ever: a strike lands on its note
static void inertia(Band3D * m, const Band3DDraw * d, float (*M)[12], bool noturn)
{
    struct Inertia * I = m->ine;
    const int nb = m->nbones < 256 ? m->nbones : 256, pb = m->anchor_bone[2];
    const double gap = d->stamp - m->prev_t;
    const bool drums = strstr(m->name, "drummer") != NULL;
    if (!m->bcen_ok)
        bcen_init(m);
    // where each bone's own flesh is (its matrix's last column isn't: that's where the floor under the bind pose goes to,
    // thrown about by every lean of the hips - the band was walked back to marks they had never left)
    float raw[256][3];
    for (int b = 0; b < nb; b++)
        xf(M[b], m->bcen[b], raw[b]);
    if (!m->have_prev || gap < 0 || gap >= 0.2 || !I->have_src) {
        // (the first pose, a cut, a seek: straight there)
        memcpy(I->raw[0], raw, sizeof(float) * 3 * (size_t)nb);
        I->have_raw2 = false;
        memcpy(I->src, M, sizeof(float) * 12 * (size_t)nb);
        memcpy(m->prev, M, sizeof(float) * 12 * (size_t)nb);
        I->have_src = m->have_prev = true;
        I->on = I->pend = I->have2 = I->fading = false;
        I->was_ease = d->ease;
        I->turn = I->turn_v = 0;
        m->prev_t = d->stamp;
        return;
    }
    float st = (float)(gap * 60);
    if (st < 1e-3f)                         // (the same instant again: another look at it)
        st = 0;
    // Posed seldom (a device far behind: cards at six a second, everybody at fifteen): nothing's carried on from the last pose then. How far a body gets from the straight line it was going in grows faster than
    // the time between two looks at it: past a tenth of a second every pose looked like a seam, each was the last one thrown on by its own speed, and legs and arms went out into spikes a third of a metre
    // longer every time (Cardboard on a Vita: "it's all broken ... it's weird")
    const bool seldom = st > 3.2f;
    const float often = st > 1 ? st * sqrtf(st) : 1;
    // two moving poses mixed (a moment coming in or going out) turn corners where they part: followed a little behind
    const bool fading = d->ease && d->ease_keep > 0.7f && d->ease_keep < 0.75f;
    // a seam: the frames themselves broke off - a bone not where its last two places were taking it. The hips, the chest or
    // the head by 4.5 cm in a frame, or most of the body (the hands strike, and strum, that hard on their own). Or a thigh by 3.5: a drummer who starts again after a bar's rest had another seat under him, his
    // head three centimetres off and the foot on his hi-hat nine, and nobody was looking at his legs
    float worst = 0, hands = 0, legs = 0;
    int jumped = 0;
    if (st > 0.4f && I->have_raw2 && I->steps > 0.4f)
        for (int b = 0; b < nb && b < 128; b++) {
            float q = 0;
            for (int c = 0; c < 3; c++) {
                float e = raw[b][c] - I->raw[0][b][c] - (I->raw[0][b][c] - I->raw[1][b][c]) / I->steps * st;
                q += e * e;
            }
            jumped += q > 0.05f * 0.05f * often * often;
            if (b == 1 || b == 4 || b == 6)
                worst = q > worst ? q : worst;
            if (b == 9 || b == 10 || b == 13 || b == 14)
                hands = q > hands ? q : hands;
            if (drums && (b == 15 || b == 18))      // (whoever's standing kicks and leaps)
                legs = q > legs ? q : legs;
        }
#ifndef __vita__
    static int old_legs = -1;
    if (old_legs < 0)
        old_legs = getenv("GHV_OLDLEGS") != NULL;   // tests: nobody looking at them
    if (old_legs)
        legs = 0;
#endif
    if (fading) {
        // (its own easing: a third of the way a frame, from where the last frame had it)
        float k = 1 - powf(d->ease_keep, st);
        for (int b = 0; b < nb; b++)
            for (int q = 0; q < 12; q++)
                M[b][q] = I->src[b][q] + (M[b][q] - I->src[b][q]) * k;
    }
    // (and an arm that breaks off by itself: a singer's strikes nothing, a guitarist's strum is quick)
    const float arm = (drums ? 9 : m->stand_ok > 0 ? 0.055f : 0.085f) * often;
    const bool seam = !seldom && (worst > 0.045f * 0.045f * often * often || legs > 0.035f * 0.035f * often * often || jumped * 2 > (nb < 128 ? nb : 128) || hands > arm * arm);
    // (a leap, a moment, another loop: known before it shows)
    const bool change = seam || (d->ease && !I->was_ease) || (I->fading && !fading);
    I->was_ease = d->ease, I->fading = fading;
    float hip[3], was[3];
    xf(M[pb], m->bcen[pb], hip);
    xf(m->prev[pb], m->bcen[pb], was);
    const float hx = hip[0] - was[0], hz = hip[2] - was[2];
    if (seldom) {
        I->on = I->pend = false;
        I->turn = I->turn_v = 0;
    } else if (change && st > 0 && hx * hx + hz * hz < 1.5f * 1.5f) {          // (further: a cut)
        float anew = 0, turn = noturn ? 0 : facing_turn(m, m->prev[0], M[0], &anew);
        if (fabsf(turn) > 0.35f) {          // (faced another way: turned round, whole)
            I->turn = turn, I->turn_v = 0;
            turn_pose(m, M, -turn);
        } else
            I->turn = I->turn_v = 0;
        // where they stand: left where they are, and taken home by the feet (not off a mic in its stand)
        float rx = 0, rz = 0;
        if (d->footlock && m->nbones == 128 && !d->mic_own && !(m->stand_ok > 0 && m->mic_in_stand)) {
            xf(M[pb], m->bcen[pb], hip);        // (turned, maybe)
            rx = was[0] - hip[0], rz = was[2] - hip[2];
            float nx = m->fl_off[0] + rx, nz = m->fl_off[2] + rz, l = sqrtf(nx * nx + nz * nz), most = 0.55f;
            if (l > most)
                nx *= most / l, nz *= most / l;
            rx = nx - m->fl_off[0], rz = nz - m->fl_off[2];
            m->fl_off[0] = nx, m->fl_off[2] = nz;
            m->fl_have[0] = m->fl_have[1] = false;
        }
        const bool sung = m->stand_ok > 0;
        float far = 0, fast = 0;
        // (3 m a second: a flung hand isn't thrown further. One limit for the whole body, by whatever goes quickest: with one each, a leg leaping off was held back from the hip it hangs on, and
        // they came 17 cm apart)
        float quick = 0;
        for (int b = 0; b < nb && b < 128 && I->have2 && I->steps > 0.3f; b++) {
            if (m->still[b] || (sung && b >= 122))
                continue;
            float p1[3], p2[3], s2 = 0;
            xf(m->prev[b], m->bcen[b], p1), xf(I->prev2[b], m->bcen[b], p2);
            for (int c = 0; c < 3; c++)
                s2 += (p1[c] - p2[c]) * (p1[c] - p2[c]) / (I->steps * I->steps);
            quick = s2 > quick ? s2 : quick;
        }
        const float all = quick > 0.05f * 0.05f ? 0.05f / sqrtf(quick) : 1;
        for (int b = 0; b < nb; b++) {
            float v[12], s2 = 0, p1[3], p2[3];
            for (int q = 0; q < 12; q++)
                v[q] = I->have2 && I->steps > 0.3f ? (m->prev[b][q] - I->prev2[b][q]) / I->steps : 0;
            xf(m->prev[b], m->bcen[b], p1);
            xf(I->prev2[b], m->bcen[b], p2);
            for (int c = 0; c < 3 && I->have2 && I->steps > 0.3f; c++)
                s2 += (p1[c] - p2[c]) * (p1[c] - p2[c]) / (I->steps * I->steps);
            const float cap = m->still[b] || b >= 128 || (sung && b >= 122) ? s2 > 0.05f * 0.05f ? 0.05f / sqrtf(s2) : 1 : all;
            const bool prop = m->still[b] || b >= 128 || (sung && b >= 122 && b <= 124);
            for (int q = 0; q < 12; q++) {
                v[q] *= cap;
                float to = m->prev[b][q] + v[q] * st - (prop ? 0 : q == 3 ? rx : q == 11 ? rz : 0);
                I->off[b][q] = to - M[b][q];
                I->vel[b][q] = v[q];
            }
            if (!prop && b < 33) {          // (how far the body and its limbs have to go)
                xf(I->off[b], m->bcen[b], p1);
                float q = p1[0] * p1[0] + p1[1] * p1[1] + p1[2] * p1[2];
                far = q > far ? q : far;
                fast = s2 * cap * cap > fast ? s2 * cap * cap : fast;
            }
        }
        // the further, the longer it takes: as hard a push as a body gives itself (a drum stroke is on its way, quicker)
        const float push = drums ? 0.05f : 0.011f, most = drums ? 0.6f : 0.26f;
        float w = fminf(sqrtf(push / fmaxf(sqrtf(far), 0.02f)), push / fmaxf(sqrtf(fast), 0.01f));
#ifndef __vita__
        if (getenv("GHV_EASEK"))
            w *= (float)atof(getenv("GHV_EASEK"));
#endif
        I->w = w > most ? most : w < 0.13f ? 0.13f : w;
        I->on = I->pend = true;
    } else if (change) {
        I->on = I->pend = false;
        I->turn = I->turn_v = 0;
    } else {
        if (I->turn != 0) {
            float j = I->turn_v + I->turn * 0.16f, e = expf(-0.16f * st);
            I->turn = (I->turn + j * st) * e, I->turn_v = (I->turn_v - j * 0.16f * st) * e;
            if (fabsf(I->turn) < 0.01f)
                I->turn = 0;
            else
                turn_pose(m, M, -I->turn);
        }
        if (I->on && st > 0) {
            float most = 0;
            const float w = I->w, e = expf(-w * st);
            for (int b = 0; b < nb; b++)
                for (int q = 0; q < 12; q++) {
                    if (I->pend)            // (how the new one moves, known now: only the difference is left over)
                        I->vel[b][q] -= (M[b][q] - I->src[b][q]) / st;
                    float j = I->vel[b][q] + I->off[b][q] * w;
                    I->off[b][q] = (I->off[b][q] + j * st) * e;
                    I->vel[b][q] = (I->vel[b][q] - j * w * st) * e;
                    float a = fabsf(I->off[b][q]) + fabsf(I->vel[b][q]) * 4;
                    most = a > most ? a : most;
                }
            I->pend = false;
            if (most < 0.0015f)
                I->on = false;
        }
    }
    memcpy(I->src, M, sizeof(float) * 12 * (size_t)nb);
    if (st > 0) {
        memcpy(I->raw[1], I->raw[0], sizeof(I->raw[0]));
        memcpy(I->raw[0], raw, sizeof(float) * 3 * (size_t)nb);
        I->have_raw2 = !(change && st > 1.5f);      // (the way from the old move to the new one is no way it was going: the next pose, further off then, was a seam for certain)
    }
    if (I->on)
        for (int b = 0; b < nb; b++)
            for (int q = 0; q < 12; q++)
                M[b][q] += I->off[b][q];
    if (st > 0) {
        memcpy(I->prev2, m->prev, sizeof(float) * 12 * (size_t)nb);
        I->steps = st, I->have2 = true;
        m->prev_t = d->stamp;
    }
    memcpy(m->prev, M, sizeof(float) * 12 * (size_t)nb);
#ifndef __vita__
    static int log = -1;
    if (log < 0)
        log = getenv("GHV_EASELOG") != NULL;
    if (log && change)
        fprintf(stderr, "ease %s t%.3f fa%d seam %d core %.3f hands %.3f of %d, turn %.2f, off %.2f %.2f\n", m->name, d->stamp, d->fa, seam, sqrtf(worst), sqrtf(hands), jumped,
                I->turn, m->fl_off[0], m->fl_off[2]);
#endif
}

// the turn a 3 x 3 is nearest (its polar part, by Newton's halving). False: flat past telling
static bool nearest_turn(const float X[9], float Q[9])
{
    memcpy(Q, X, 9 * sizeof(float));
    for (int it = 0; it < 14; it++) {
        const float C[9] = {Q[4] * Q[8] - Q[5] * Q[7], Q[5] * Q[6] - Q[3] * Q[8], Q[3] * Q[7] - Q[4] * Q[6],
                            Q[2] * Q[7] - Q[1] * Q[8], Q[0] * Q[8] - Q[2] * Q[6], Q[1] * Q[6] - Q[0] * Q[7],
                            Q[1] * Q[5] - Q[2] * Q[4], Q[2] * Q[3] - Q[0] * Q[5], Q[0] * Q[4] - Q[1] * Q[3]};
        const float det = Q[0] * C[0] + Q[1] * C[1] + Q[2] * C[2];
        if (det < 1e-3f)
            return false;
        float moved = 0;
        for (int k = 0; k < 9; k++) {
            const float q = 0.5f * (Q[k] + C[k] / det);
            moved += fabsf(q - Q[k]);
            Q[k] = q;
        }
        if (moved < 1e-3f)
            break;
    }
    return true;
}

static float vol3(const float * q)
{
    return q[0] * (q[5] * q[10] - q[6] * q[9]) - q[1] * (q[4] * q[10] - q[6] * q[8]) + q[2] * (q[4] * q[9] - q[5] * q[8]);
}

// How far bone b, as mixed, is from a turn of the same bone in a pose as it was captured (S), and that bone turned the way the
// mix has it (N, its 3 x 3), as much of it as it's needed: 0, near enough a turn already; 1, all of it. (It was all or nothing, from a twentieth off: a chest and a head
// jumped ten centimetres the frame a change of move had settled that far)
static float bone_turned(const float * mixed, const float * S, float N[12])
{
    const float R[12] = {S[0], S[1], S[2], 0, S[4], S[5], S[6], 0, S[8], S[9], S[10], 0};
    static const float I[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float inv[12], X[9], Q[9];
    if (!rel34(R, I, inv))
        return 0;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            X[r * 3 + c] = mixed[r * 4] * inv[c] + mixed[r * 4 + 1] * inv[4 + c] + mixed[r * 4 + 2] * inv[8 + c];
    float off = 0;
    for (int i = 0; i < 3; i++)
        for (int j = i; j < 3; j++) {
            const float d = X[i] * X[j] + X[3 + i] * X[3 + j] + X[6 + i] * X[6 + j] - (i == j);
            off = fmaxf(off, fabsf(d));
        }
    const float w = off < 0.015f ? 0 : smooth01(off, 0.015f, 0.07f);
    if (w <= 0)
        return 0;
    if (!nearest_turn(X, Q))
        for (int k = 0; k < 9; k++)
            Q[k] = k % 4 == 0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            const float t = Q[r * 3] * S[c] + Q[r * 3 + 1] * S[4 + c] + Q[r * 3 + 2] * S[8 + c];
            N[r * 4 + c] = mixed[r * 4 + c] + (t - mixed[r * 4 + c]) * w;
        }
        N[r * 4 + 3] = 0;
    }
    return w;
}

// o's point j set down at the point at
static void put_at(float * o, const float j[3], const float at[3])
{
    for (int r = 0; r < 3; r++)
        o[r * 4 + 3] = at[r] - (o[r * 4] * j[0] + o[r * 4 + 1] * j[1] + o[r * 4 + 2] * j[2]);
}

// Bones between two poses turned far apart. Mixed a number at a time a bone isn't turned halfway: it's pressed flat between them
// (120 degrees apart, half its size one way and whole the other), and carried on past the first at the speed it was turning
// (inertia) it swells, a head to five times its size. Every change of move in a headbanging song went through both: long
// narrow faces, thick necks, arms like ribbons. Each is turned instead, as far as the mix has it: the spine, the neck and the
// head on their own joints, the face and the hair with the head, any other about its own flesh's middle.
// clean: a pose as it was captured, no mix (the one the mix is nearest)
static void unsquash(Band3D * m, float (*M)[12], const float * clean)
{
    enum { PELVIS = 1, CHEST = 4, NECK = 5, HEAD = 6 };
    if (m->nbones < 128 || !clean || !m->mats)
        return;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOUNSQUASH") != NULL;     // tests: as mixed
    if (off)
        return;
#endif
    if (!m->bcen_ok)
        bcen_init(m);
    if (!m->head_ok) {
        // (their joints: the spine's three on the bone below, the neck's on the chest, the head's on the neck)
        m->head_ok = 1;
        for (int b = PELVIS + 1; b <= HEAD; b++) {
            float * j = m->head_j[b - PELVIS - 1];
            const float miss = joint_between(m, b - 1, b, j, NULL);
            if (!(miss < 0.03f))
                m->head_ok = b > CHEST ? -1 : m->head_ok, j[0] = j[1] = j[2] = 0;
        }
    }
    float N[12], was[12];
    memcpy(was, M[HEAD], sizeof(was));
    // (the legs as mixed: their joints meet, whatever shape the bones are in)
    const bool legs = m->legs_ok > 0;
    float hips[12], leg[2][3][12], under[12], bent[2] = {0, 0}, moved = 0;     // (bent: how much of them is made again; under: the bone below as mixed)
    memcpy(hips, M[PELVIS], sizeof(hips));
    memcpy(under, hips, sizeof(under));
    for (int k = 0; k < 6 && legs; k++)
        memcpy(leg[k / 3][k % 3], M[LEG[k / 3] + k % 3], sizeof(N));
    bool below = false;                 // (one under it moved: it goes with it, by as much)
    for (int b = 0; b < 128; b++) {
        if ((b >= 63 && b <= 92) || (b >= 95 && b <= 103))
            continue;                   // (the face, the hair)
        const float * S = clean + b * 12, * j = NULL;
        const bool spine = b > PELVIS && b <= HEAD;
        const float turned = bone_turned(M[b], S, N);
        if (legs && b >= LEG[0] && b <= FOOT[1]) {      // (turned here, and put together below)
            if (turned > 0)
                N[3] = M[b][3], N[7] = M[b][7], N[11] = M[b][11], memcpy(M[b], N, sizeof(N)), bent[b >= LEG[1]] = fmaxf(bent[b >= LEG[1]], turned);
            continue;
        }
        if (spine) {
            j = m->head_j[b - PELVIS - 1];
            if ((j[0] == 0 && j[1] == 0 && j[2] == 0) || (b > CHEST && m->head_ok < 0))
                j = NULL;
        }
        float mix[12];
        memcpy(mix, M[b], sizeof(mix));
        if (b == PELVIS)
            moved = turned;
        if (!(turned > 0) && !(j && below)) {
            if (spine)
                memcpy(under, mix, sizeof(under));
            continue;
        }
        if (!(turned > 0))
            memcpy(N, M[b], sizeof(N));
        float at[3];
        if (j) {
            // (where the mix has its joint, and that gone as far as the bone it's on has it gone)
            float a[3], c[3];
            xf(mix, j, at), xf(M[b - 1], j, a), xf(under, j, c);
            for (int k = 0; k < 3; k++)
                at[k] += a[k] - c[k];
        } else {
            j = m->bcen[b];
            if (j[0] == 0 && j[1] == 0 && j[2] == 0)
                continue;               // (no flesh of its own: nothing to see, a mark others are placed by)
            xf(M[b], j, at);
        }
        for (int r = 0; r < 3; r++)
            N[r * 4 + 3] = at[r] - (N[r * 4] * j[0] + N[r * 4 + 1] * j[1] + N[r * 4 + 2] * j[2]);
        memcpy(M[b], N, sizeof(N));
        if (spine)
            memcpy(under, mix, sizeof(under));
        below = spine || b == PELVIS;
    }
    // the legs from the hips down to where the mix has their feet. Each bone turned about its own middle came off the next: a thigh 9 cm from its hip, a shin 11 cm from its knee, for a tenth
    // of a second in a change of move
    for (int k = 0; k < 2 && legs; k++) {
        const float much = fmaxf(bent[k], moved);
        if (!(much > 0))
            continue;
        float toe[2][12];
        memcpy(toe[0], M[TOE[k]], sizeof(toe[0])), memcpy(toe[1], M[FOOT_AT[k]], sizeof(toe[1]));
        const float (*j)[3] = (const float (*)[3])m->leg_j[k];
        float * thigh = M[LEG[k]], * shin = thigh + 12, a[3], c[3], hip[3], want[3], fwd[3] = {-M[PELVIS][2], -M[PELVIS][6], -M[PELVIS][10]};
        xf(leg[k][0], j[0], hip), xf(M[PELVIS], j[0], a), xf(hips, j[0], c), xf(leg[k][2], j[2], want);
        for (int i = 0; i < 3; i++)
            hip[i] += a[i] - c[i];
        put_at(thigh, j[0], hip);
        xf(thigh, j[1], a), put_at(shin, j[1], a);
        ArmIK ik;
        if (leg_ik(j, thigh, shin, want, fwd, &ik)) {
            arm_ik_move(thigh, &ik, 0), arm_ik_move(shin, &ik, 1);
            for (int i = 0; i < 3; i++)
                M[TOE[k]][i * 4 + 3] += ik.h1[i] - want[i], M[FOOT_AT[k]][i * 4 + 3] += ik.h1[i] - want[i];
            memcpy(want, ik.h1, sizeof(want));      // (as near as the leg goes)
        }
        put_at(M[FOOT[k]], j[2], want);
        // (as much of all that as there's need of it)
        for (int g = 0; g < 5 && much < 1; g++) {
            float * o = g < 3 ? M[LEG[k] + g] : M[g == 3 ? TOE[k] : FOOT_AT[k]];
            const float * was_ = g < 3 ? leg[k][g] : toe[g - 3];
            for (int q = 0; q < 12; q++)
                o[q] = was_[q] + (o[q] - was_[q]) * much;
        }
        // (the skirt's and the coat's tails on that thigh)
        for (int b = 108; b <= 111; b++)
            if ((b & 1 ? 15 : 18) == LEG[k] && acc_ok(m, b)) {
                xf(thigh, m->bcen[b], a), xf(leg[k][0], m->bcen[b], c);
                for (int i = 0; i < 3; i++)
                    M[b][i * 4 + 3] += a[i] - c[i];
            }
    }
    const bool same = !memcmp(was, M[HEAD], sizeof(was));
    // the face with the head: as the mix has it on the mixed one, or (that one far from a head) as the clean pose does
    const float v = vol3(was) / fmaxf(1e-6f, vol3(clean + HEAD * 12)), k = fmaxf(0, fminf(1, (0.35f - fabsf(v - 1)) / 0.2f));
    for (int b = 63; b <= 92; b++) {
        float q[12], qc[12], o[12];
        if (same && fabsf(vol3(M[b]) - vol3(clean + b * 12)) < 0.1f * fabsf(vol3(clean + b * 12)))
            continue;                   // (the head was no worse for it: an eye that swung round, maybe)
        if (!rel34(clean + HEAD * 12, clean + b * 12, qc))
            continue;
        if (!same && k > 0 && rel34(was, M[b], q))
            for (int i = 0; i < 12; i++)
                qc[i] += (q[i] - qc[i]) * k;
        mat_mul34(M[HEAD], qc, o);
        memcpy(M[b], o, sizeof(o));
    }
    if (!same && !getenv_hairswing())
        for (int b = 95; b <= 103; b++)
            memcpy(M[b], M[HEAD], sizeof(M[b]));        // (the hair, as pose_model_inner has it on the head)
}

// No head further round from its chest than a neck takes it. Some captures whip one round a quarter turn more for two tenths of a second, a mix of two moves ends past either, and a look
// still on its way down from a head thrown back came to 108 degrees: a Judy's stood 131 from her chest, over her own back. From 62 on each degree counts for less, 82 being all there is;
// the neck has a third of what's taken off
static void neck_most(Band3D * m, float (*M)[12])
{
    const float from = 1.08f, room = 0.35f, * C = M[4], * H = M[m->head];
    if (!m->nhead || m->nbones < 128)
        return;
    float R[3][3], c[3] = {0, 0, 0}, h[3] = {0, 0, 0}, u[3], w[3] = {0, 0, 0};
    for (int k = 0; k < 3; k++) {
        for (int r = 0; r < 3; r++)
            c[k] += C[r * 4 + k] * C[r * 4 + k], h[k] += H[r * 4 + k] * H[r * 4 + k];
        c[k] = 1 / (sqrtf(c[k]) + 1e-9f), h[k] = 1 / (sqrtf(h[k]) + 1e-9f);
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            R[i][j] = (C[i] * H[j] + C[4 + i] * H[4 + j] + C[8 + i] * H[8 + j]) * c[i] * h[j];
    const float turned = acosf(fmaxf(-1, fminf(1, (R[0][0] + R[1][1] + R[2][2] - 1) / 2)));
    if (!(turned > from) || turned > 3.05f)
        return;
    u[0] = R[2][1] - R[1][2], u[1] = R[0][2] - R[2][0], u[2] = R[1][0] - R[0][1];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++)
            w[r] += C[r * 4 + k] * c[k] * u[k];
    const float off = turned - from - room * (1 - expf(-(turned - from) / room));
    if (!m->bcen_ok)
        bcen_init(m);
    int32_t up_[161];
    int n = 0;
    up_[n++] = 5;
    for (int i = 0; i < m->nhead && n < 161; i++)
        up_[n++] = m->head_bones[i];
    for (int part = 0; part < 2; part++) {
        const int b = part ? m->head : 5;
        const float * Q = M[b], * at = part ? m->head_at : m->bcen[5];
        const float ax[6] = {at[0], at[1], at[2], Q[0] * w[0] + Q[4] * w[1] + Q[8] * w[2], Q[1] * w[0] + Q[5] * w[1] + Q[9] * w[2], Q[2] * w[0] + Q[6] * w[1] + Q[10] * w[2]};
        turn_bones(M, b, ax, part ? m->head_bones : up_, part ? m->nhead : n, -off * (part ? 0.66f : 0.34f));
    }
}

// The drummer's kit, World Tour's, the same for all 22 of them: where a stick lands on each piece, his left one's and his right one's (metres, as
// he sits: x to his right, z behind him), measured on its mesh: a drum's head well in from the rim, a cymbal's edge on his side. Then how the
// arm comes to it: the hand turned to its little finger's side, bent back at the wrist, the thumb's side up (degrees), and the elbow out to the
// side and down from the shoulder
typedef struct {
    float at[2][3], dev, ext, roll, out, down;
} KitPiece;
static const KitPiece kit_piece[KIT_PIECES] = {
    [KIT_SNARE] = {{{-0.365f, 0.714f, -0.40f}, {-0.285f, 0.714f, -0.41f}}, 26, 2, 22, 0.55f, 1.0f},
    [KIT_HAT] = {{{-0.63f, 0.997f, -0.40f}, {-0.595f, 0.997f, -0.46f}}, 26, -6, 38, 1.0f, 0.55f},
    [KIT_TOM1] = {{{-0.29f, 0.89f, -0.69f}, {-0.21f, 0.89f, -0.69f}}, 28, -8, 20, 1.0f, 0.5f},
    [KIT_TOM2] = {{{0.12f, 0.89f, -0.67f}, {0.20f, 0.89f, -0.67f}}, 28, -8, 20, 1.0f, 0.5f},
    [KIT_FLOOR] = {{{0.22f, 0.681f, -0.42f}, {0.29f, 0.681f, -0.40f}}, 26, 2, 22, 0.55f, 1.0f},
    [KIT_RIDE] = {{{0.39f, 0.986f, -0.49f}, {0.43f, 0.986f, -0.46f}}, 26, -6, 38, 1.0f, 0.55f},
    [KIT_CRASH_R] = {{{0.18f, 1.215f, -0.73f}, {0.23f, 1.215f, -0.73f}}, 34, -8, 30, 1.0f, 0.5f},
    [KIT_CRASH_L] = {{{-0.47f, 1.181f, -0.72f}, {-0.43f, 1.181f, -0.73f}}, 34, -8, 30, 1.0f, 0.5f},
    [KIT_READY] = {{{-0.44f, 0.80f, -0.31f}, {-0.16f, 0.80f, -0.33f}}, 24, 4, 22, 0.5f, 1.0f},
};

static void arm_move(float * o, const float R[9], const float from[3], const float to[3]);

// each cymbal's bone: hung from its middle, tipped at him as far as the stroke has it swinging
static void cymbals_swing(const Band3DDraw * d, float (*M)[12])
{
    for (int c = 0; c < 4; c++) {
        // (about the level line across his way to it: the edge on his side, where the stick lands, goes down)
        const float * at = kit_cymbal[c].at, his[2] = {-0.13f - at[0], 0.1f - at[2]}, l = sqrtf(his[0] * his[0] + his[1] * his[1]);
        const float x = his[1] / l, z = -his[0] / l, cs = cosf(d->cymbal[c]), sn = sinf(d->cymbal[c]), o = 1 - cs;
        const float R[9] = {cs + x * x * o, -z * sn, x * z * o, z * sn, cs, -x * sn, x * z * o, x * sn, cs + z * z * o};
        memcpy(M[129 + c], M[128], sizeof(M[0]));
        if (d->cymbal[c] != 0)
            arm_move(M[129 + c], R, at, at);
    }
    memcpy(M[133], M[128], sizeof(M[0]));
    M[133][11] -= 0.014f * d->thump;
    // the pedal goes down under the foot, and the beater over onto the drum with it
    const float press = d->sticks * (1 - fminf(1, d->kick / 0.35f));
    static const float hinge[2][3] = {{0, 0.024f, -0.475f}, {0, 0.160f, -0.700f}}, far_[2] = {-0.20f, -0.83f};
    for (int k = 0; k < 2; k++) {
        const float cs = cosf(far_[k] * press), sn = sinf(far_[k] * press), R[9] = {1, 0, 0, 0, cs, -sn, 0, sn, cs};
        memcpy(M[134 + k], M[128], sizeof(M[0]));
        arm_move(M[134 + k], R, hinge[k], hinge[k]);
    }
}

// a drummer's hands and the sticks in them, from the model: the fingers' roots, the thumb, and the stick, which every frame holds the same way
static void kit_hands(Band3D * m)
{
    enum { STICK = 112, FRAME = 3 };            // (his left's, then his right's; a frame with both sticks in hand)
    m->kit_ok = -1;
    if (m->nbones < 129 || !m->mats || m->nframes <= FRAME)
        return;
    if (!m->arm_ok)
        arm_joints(m);
    if (!m->rarm_ok)
        m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
    if (m->arm_ok < 0 || m->rarm_ok < 0)
        return;
    if (!m->bcen_ok)
        bcen_init(m);
    for (int h = 0; h < 2; h++) {
        const int root = h ? 36 : 33, palm = h ? RARM_PALM : ARM_PALM;
        const float * w = h ? m->rarm_j[2] : m->arm_j[2], * thumb = m->bcen[root + 24];
        float kn[3] = {0}, (*ax)[3] = m->kit_ax[h];
        for (int i = 0; i < 4; i++)
            for (int k = 0; k < 3; k++)
                kn[k] += m->bcen[root + 6 * i][k] / 4;
        for (int k = 0; k < 3; k++)
            ax[0][k] = kn[k] - w[k], ax[1][k] = m->bcen[root][k] - m->bcen[root + 18][k];
        if (unit3(ax[0]) < 0.02f)
            return;
        const float along = dot3(ax[1], ax[0]);
        for (int k = 0; k < 3; k++)
            ax[1][k] -= along * ax[0][k];
        if (unit3(ax[1]) < 0.01f)
            return;
        const float out[3] = {thumb[0] - kn[0], thumb[1] - kn[1], thumb[2] - kn[2]};
        if (dot3(out, ax[1]) < 0)
            for (int k = 0; k < 3; k++)
                ax[1][k] = -ax[1][k];
        cross3(ax[0], ax[1], ax[2]);
        // the stick's two ends as bound, brought into the hand's space by a frame that holds it
        float lo[3] = {0, 1e9f, 0}, hi[3] = {0, -1e9f, 0}, in_hand[12];
        const B3Mesh * me = &m->lod[0];
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < me->parts[pi].vc; i++) {
                if (ROUND_IN(&me->parts[pi], i))
                    continue;
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] != STICK + h)
                    continue;
                if (v->p[1] < lo[1])
                    memcpy(lo, v->p, sizeof(lo));
                if (v->p[1] > hi[1])
                    memcpy(hi, v->p, sizeof(hi));
            }
        const float * F = m->mats + (size_t)FRAME * m->nbones * 12;
        if (hi[1] < lo[1] + 0.05f || !rel34(F + palm * 12, F + (STICK + h) * 12, in_hand))
            return;
        float a[3], b[3];
        xf(in_hand, lo, a);
        xf(in_hand, hi, b);
        for (int k = 0; k < 3; k++)
            a[k] -= w[k], b[k] -= w[k];
        const float * tip = dot3(a, a) > dot3(b, b) ? a : b, * butt = tip == a ? b : a;
        // the back of the hand's away from the stick, where it passes under the knuckles
        const float s[3] = {tip[0] - butt[0], tip[1] - butt[1], tip[2] - butt[2]}, kw[3] = {kn[0] - w[0], kn[1] - w[1], kn[2] - w[2]};
        const float to[3] = {kw[0] - butt[0], kw[1] - butt[1], kw[2] - butt[2]};
        float f = dot3(to, s) / fmaxf(dot3(s, s), 1e-9f), un[3];
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        for (int k = 0; k < 3; k++)
            un[k] = butt[k] + s[k] * f - kw[k];
        if (dot3(un, ax[2]) > 0)
            for (int k = 0; k < 3; k++)
                ax[2][k] = -ax[2][k];
        for (int k = 0; k < 3; k++)
            m->kit_tip[h][k] = dot3(tip, ax[k]);
#ifndef __vita__
        if (getenv("GHV_STICKLOG"))
            fprintf(stderr, "kithand %s %c tip %.3f ahead %.3f to the thumb %.3f to the back\n", m->name, h ? 'R' : 'L', m->kit_tip[h][0], m->kit_tip[h][1], m->kit_tip[h][2]);
#endif
    }
    m->kit_ok = 1;
}

// A hand of the drummer's at a point of the kit. The forearm, the hand and the stick are one long bone from the elbow to the stick's tip, and two
// bones' reach puts that tip where it lands: the wrist keeps a drummer's bend whatever he plays (put there by itself, with the stick as the loops
// have it, it bent 45 to 113 degrees). The wind-up's then the wrist bent back and the forearm lifted from the elbow
typedef struct {
    float t[3], dev, ext, roll, out, down, lift;        // where the tip lands and how the arm comes to it (KitPiece); the wind-up
    float S[3], a, b, sc;                               // the shoulder; the upper arm's length, the forearm's; the hand's size
} StickArm;

// what's ahead, inward and up of the forearm, for a hand set on it like this: the hand's axes, and the stick's tip from the wrist
static void stick_grip(const Band3D * m, int h, const StickArm * A, float wrist, float ax[3][3], float tip[3])
{
    const float rad = 0.01745329f, cd = cosf(A->dev * rad), sd = sinf(A->dev * rad), ce = cosf((A->ext + wrist) * rad), se = sinf((A->ext + wrist) * rad),
                cr = cosf(A->roll * rad), sr = sinf(A->roll * rad);
    const float own[3][3] = {{cd, -sd, 0}, {sd, cd, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; i++) {
        const float v[3] = {own[i][0] * ce - own[i][2] * se, own[i][1], own[i][0] * se + own[i][2] * ce};
        // (rolled about the forearm: the thumb's side, which is inward, up)
        ax[i][0] = v[0], ax[i][1] = v[1] * cr - v[2] * sr, ax[i][2] = v[1] * sr + v[2] * cr;
    }
    for (int k = 0; k < 3; k++)
        tip[k] = (m->kit_tip[h][0] * ax[0][k] + m->kit_tip[h][1] * ax[1][k] + m->kit_tip[h][2] * ax[2][k]) * A->sc;
}

static float stick_reach(const Band3D * m, int h, const StickArm * A)
{
    float ax[3][3], c[3];
    stick_grip(m, h, A, 0, ax, c);
    return A->a + sqrtf((A->b + c[0]) * (A->b + c[0]) + c[1] * c[1] + c[2] * c[2]);
}

// the elbow E, and the hand's matrix H
static void stick_solve(const Band3D * m, int h, const StickArm * A, float E[3], float H[12])
{
    const float sg = h ? 1.0f : -1.0f;
    float ax[3][3], c[3];
    stick_grip(m, h, A, 0, ax, c);
    const float v[3] = {A->b + c[0], c[1], c[2]}, L = sqrtf(dot3(v, v));
    float u[3] = {A->t[0] - A->S[0], A->t[1] - A->S[1], A->t[2] - A->S[2]}, D = unit3(u);
    const float most = (A->a + L) * 0.995f, least = fabsf(L - A->a) * 1.02f;
    D = D > most ? most : D < least ? least : D;
    const float x = (A->a * A->a - L * L + D * D) / (2 * D), hh = sqrtf(fmaxf(0, A->a * A->a - x * x));
    float pole[3] = {sg * A->out, -A->down, 0.3f};
    const float along = dot3(pole, u);
    for (int k = 0; k < 3; k++)
        pole[k] -= along * u[k];
    unit3(pole);
    for (int k = 0; k < 3; k++)
        E[k] = A->S[k] + u[k] * x + pole[k] * hh;
    // the forearm's height and heading that put the tip there, its sideways axis level
    const float to[3] = {A->S[0] + u[0] * D - E[0], A->S[1] + u[1] * D - E[1], A->S[2] + u[2] * D - E[2]};
    const float k_ = sqrtf(v[0] * v[0] + v[2] * v[2]);
    float s = to[1] / fmaxf(k_, 1e-6f);
    s = s < -1 ? -1 : s > 1 ? 1 : s;
    const float high = asinf(s) - atan2f(v[2], v[0]), ahead = v[0] * cosf(high) - v[2] * sinf(high);
    const float az = atan2f(to[0], -to[2]) - atan2f(-sg * v[1], ahead);
    // (the wind-up: the forearm up to 14 degrees from the elbow, the wrist back 50)
    const float up = high + 14 * 0.01745329f * A->lift, cu = cosf(up), su = sinf(up), ca = cosf(az), sa = sinf(az);
    const float fa[3] = {sa * cu, su, -ca * cu}, in[3] = {-sg * ca, 0, -sg * sa}, n[3] = {-sa * su, cu, ca * su};
    stick_grip(m, h, A, 50 * A->lift, ax, c);
    // the hand: its own axes onto those, from the wrist
    const float * w = h ? m->rarm_j[2] : m->arm_j[2];
    memset(H, 0, 12 * sizeof(float));
    for (int i = 0; i < 3; i++) {
        float d[3];
        for (int k = 0; k < 3; k++)
            d[k] = (fa[k] * ax[i][0] + in[k] * ax[i][1] + n[k] * ax[i][2]) * A->sc;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++)
                H[r * 4 + k] += d[r] * m->kit_ax[h][i][k];
    }
    for (int r = 0; r < 3; r++)
        H[r * 4 + 3] = E[r] + fa[r] * A->b - (H[r * 4] * w[0] + H[r * 4 + 1] * w[1] + H[r * 4 + 2] * w[2]);
}

// The neck as it is. World Tour makes every guitar and bass in one place: along x with the headstock at -x, across it y, its front to -z, the neck
// the same on all of them. Cut across every two centimetres from the nut to the body, and lines drawn through the cuts. (gtr_geom's axes come from
// the whole instrument's spread, 16 degrees round from the neck's on most, its width and depth those of whatever lies along it, a horn of the body
// too: 12 cm by 8, where a neck is 5 by 2. A hand fitted to that had its fingers 4 cm over the strings and its thumb through the fretboard)
static float neck_at(const Band3D * m, int what, float x) { return m->neck[what][0] + m->neck[what][1] * x; }

static void neck_measure(Band3D * m)
{
    enum { CUTS = 24 };
    m->neck_ok = -1;
    const B3Mesh * me = &m->lod[0];
    float lo[CUTS][2], hi[CUTS][2];             // each cut's ends: across (y), and out of the front (-z)
    for (int k = 0; k < CUTS; k++)
        lo[k][0] = lo[k][1] = 1e9f, hi[k][0] = hi[k][1] = -1e9f;
    for (int pi = 0; pi < me->nparts; pi++) {
        const B3Part * p = &me->parts[pi];
        for (int i = 0; i + 2 < p->tc * 3; i += 3) {
            const B3Vert * v[3] = {&p->v[p->idx[i]], &p->v[p->idx[i + 1]], &p->v[p->idx[i + 2]]};
            if (v[0]->j[0] != GUITAR_BODY || v[1]->j[0] != GUITAR_BODY || v[2]->j[0] != GUITAR_BODY)
                continue;
            for (int k = 0; k < CUTS; k++) {
                const float x = -1.05f + 0.02f * k;
                for (int c = 0; c < 3; c++) {
                    const float * a = v[c]->p, * b = v[(c + 1) % 3]->p;
                    if ((a[0] - x) * (b[0] - x) >= 0)
                        continue;
                    const float f = (x - a[0]) / (b[0] - a[0]), y = a[1] + (b[1] - a[1]) * f, z = -(a[2] + (b[2] - a[2]) * f);
                    lo[k][0] = fminf(lo[k][0], y), hi[k][0] = fmaxf(hi[k][0], y);
                    lo[k][1] = fminf(lo[k][1], z), hi[k][1] = fmaxf(hi[k][1], z);
                }
            }
        }
    }
    double S = 0, Sx = 0, Sxx = 0, Y[4] = {0}, Yx[4] = {0};
    for (int k = 0; k < CUTS; k++) {
        const float wide = hi[k][0] - lo[k][0], thick = hi[k][1] - lo[k][1];
        if (wide < 0.035f || wide > 0.075f || thick < 0.008f || thick > 0.035f)
            continue;                           // (the body, from somewhere on)
        const double x = -1.05 + 0.02 * k, y[4] = {(hi[k][0] + lo[k][0]) / 2, wide / 2, hi[k][1], lo[k][1]};
        S += 1, Sx += x, Sxx += x * x;
        for (int i = 0; i < 4; i++)
            Y[i] += y[i], Yx[i] += y[i] * x;
    }
    const double det = S * Sxx - Sx * Sx;
    if (S >= 6 && fabs(det) > 1e-9) {
        for (int i = 0; i < 4; i++) {
            m->neck[i][1] = (float)((S * Yx[i] - Sx * Y[i]) / det);
            m->neck[i][0] = (float)((Y[i] - m->neck[i][1] * Sx) / S);
        }
        m->neck_ok = 1;
    }
#ifndef __vita__
    if (getenv("GHV_GTRLOG")) {
        fprintf(stderr, "neck %s: %.0f cuts%s", m->name, S, m->neck_ok < 0 ? ": none" : "");
        for (int k = 0; k < 2 && m->neck_ok > 0; k++) {
            const float x = k ? -0.7f : -1.0f;
            fprintf(stderr, "; at %.1f %.1f cm wide about %.3f, face %.1f back %.1f mm", x, neck_at(m, NECK_HALF, x) * 200, neck_at(m, NECK_MID, x), neck_at(m, NECK_FACE, x) * 1000, neck_at(m, NECK_BACK, x) * 1000);
        }
        fprintf(stderr, "\n");
    }
#endif
}

// where two bones meet, by the skin they share (weighted by how evenly): false when they share too little to tell
static bool mesh_joint(const Band3D * m, int a, int b, float out[3])
{
    double c[3] = {0}, sum = 0;
    int n = 0;
    const B3Mesh * me = &m->lod[0];
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc; i++) {
            if (ROUND_IN(&me->parts[pi], i))
                continue;
            const B3Vert * v = &me->parts[pi].v[i];
            const int w = v->w[0] < v->w[1] ? v->w[0] : v->w[1];
            if (w < 16 || !((v->j[0] == a && v->j[1] == b) || (v->j[0] == b && v->j[1] == a)))
                continue;
            for (int k = 0; k < 3; k++)
                c[k] += (double)v->p[k] * w;
            sum += w, n++;
        }
    for (int k = 0; k < 3 && n; k++)
        out[k] = (float)(c[k] / sum);
    return n >= 4;
}

// and of two rigid pieces (Zakk's cut-off gloves, the skeleton's bones, the robot's metal: no skin bends over both, so none of the three had hands that hold anything): where they meet, half way
// between the end of each that's nearest the other
static bool rigid_joint(const Band3D * m, int a, int b, float out[3])
{
    if (!acc_ok(m, a) || !acc_ok(m, b))
        return false;
    const B3Mesh * me = &m->lod[0];
    float d[3] = {m->bcen[a][0] - m->bcen[b][0], m->bcen[a][1] - m->bcen[b][1], m->bcen[a][2] - m->bcen[b][2]};
    if (unit3(d) < 0.004f)
        return false;
    float end[2][3];
    for (int side = 0; side < 2; side++) {
        const int of = side ? a : b;
        float top = -1e9f;
        // (the palm's end there is the one by this finger, not all along the knuckles)
        #define TOWARD(v) (side ? -hypotf(hypotf((v)->p[0] - end[0][0], (v)->p[1] - end[0][1]), (v)->p[2] - end[0][2]) : dot3((v)->p, d))
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < me->parts[pi].vc; i++) {
                if (ROUND_IN(&me->parts[pi], i))
                    continue;
                if (me->parts[pi].v[i].j[0] == of)
                    top = fmaxf(top, TOWARD(&me->parts[pi].v[i]));
            }
        double c[3] = {0};
        int n = 0;
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < me->parts[pi].vc; i++) {
                if (ROUND_IN(&me->parts[pi], i))
                    continue;
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] == of && TOWARD(v) > top - 0.004f) {
                    for (int k = 0; k < 3; k++)
                        c[k] += v->p[k];
                    n++;
                }
            }
        #undef TOWARD
        if (!n)
            return false;
        for (int k = 0; k < 3; k++)
            end[side][k] = (float)(c[k] / n);
    }
    for (int k = 0; k < 3; k++)
        out[k] = (end[0][k] + end[1][k]) / 2;
    return true;
}

// the fret hand's fingers, from its skin
static void fret_joints(Band3D * m)
{
    m->dig_ok = -1;
    if (m->nbones != 128)
        return;
    if (!m->bcen_ok)
        bcen_init(m);
    const B3Mesh * me = &m->lod[0];
    unsigned lost = 0;
    for (int f = 0; f < 5; f++) {
        const int b = 33 + 6 * f;
        float (*j)[3] = m->dig_j[f];
        bool has = true;
        for (int i = 0; i < 3; i++) {
            const int from = i ? b + i - 1 : ARM_PALM;
            has = (mesh_joint(m, from, b + i, j[i]) || rigid_joint(m, from, b + i, j[i])) && has;
        }
        // its tip: how far its last bone's skin goes on from the last joint, and how far out from that line
        float d[3] = {m->bcen[b + 2][0] - j[2][0], m->bcen[b + 2][1] - j[2][1], m->bcen[b + 2][2] - j[2][2]}, far_ = 0;
        const float l = sqrtf(dot3(d, d));
        double out = 0;
        int n = 0;
        for (int k = 0; k < 3 && l > 1e-6f; k++)
            d[k] /= l;
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < me->parts[pi].vc; i++) {
                if (ROUND_IN(&me->parts[pi], i))
                    continue;
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] != b + 2)
                    continue;
                const float e[3] = {v->p[0] - j[2][0], v->p[1] - j[2][1], v->p[2] - j[2][2]}, a = dot3(e, d);
                far_ = fmaxf(far_, a);
                out += sqrtf(fmaxf(0, dot3(e, e) - a * a)), n++;
            }
        if (!has || n < 4 || l < 1e-3f || far_ < 0.006f) {
#ifndef __vita__
            if (getenv("GHV_GTRLOG"))
                fprintf(stderr, "digit %s %d: not found (joints %d, %d points, %.3f long)\n", m->name, f, has, n, far_);
#endif
            lost |= 1u << f;
            continue;
        }
        m->dig_r[f] = fminf((float)(out / n), far_ * 0.6f);
        for (int k = 0; k < 3; k++)
            j[3][k] = j[2][k] + d[k] * (far_ - m->dig_r[f]);
#ifndef __vita__
        if (getenv("GHV_GTRLOG")) {
            float s[3];
            for (int i = 0; i < 3; i++)
                s[i] = sqrtf((j[i + 1][0] - j[i][0]) * (j[i + 1][0] - j[i][0]) + (j[i + 1][1] - j[i][1]) * (j[i + 1][1] - j[i][1]) + (j[i + 1][2] - j[i][2]) * (j[i + 1][2] - j[i][2]));
            fprintf(stderr, "digit %s %d: %.1f + %.1f + %.1f cm, %.1f mm thick\n", m->name, f, s[0] * 100, s[1] * 100, s[2] * 100, m->dig_r[f] * 2000);
        }
#endif
    }
    // (one of the two middle ones that lacks a piece, as the skeleton's: between those beside it)
    if (lost & (1 | 8 | 16) || (lost & 6) == 6)
        return;
    for (int f = 1; f < 3; f++)
        if (lost >> f & 1) {
            m->dig_r[f] = (m->dig_r[f - 1] + m->dig_r[f + 1]) / 2;
            for (int i = 0; i < 4; i++)
                for (int k = 0; k < 3; k++)
                    m->dig_j[f][i][k] = (m->dig_j[f - 1][i][k] + m->dig_j[f + 1][i][k]) / 2;
        }
    m->dig_ok = 1;
}

// A finger from its root to a point, bent as fingers are (its last joint half as far as the middle one), its knuckles out over the neck: where its two
// joints go. All in the guitar's own space
static void finger_reach(const float j[4][3], const float to[3], float n1[3], float n2[3])
{
    float l[3], e1[3], e2[3] = {0, 0, -1};
    for (int i = 0; i < 3; i++) {
        const float v[3] = {j[i + 1][0] - j[i][0], j[i + 1][1] - j[i][1], j[i + 1][2] - j[i][2]};
        l[i] = sqrtf(dot3(v, v));
    }
    for (int k = 0; k < 3; k++)
        e1[k] = to[k] - j[0][k];
    const float want = unit3(e1);
    // how far it bends for its tip to be that far off (nearer the more it's bent)
    float lo = 0, hi = 2.1f, x = 0, y = 0;
    for (int it = 0; it < 12; it++) {
        const float a = (lo + hi) / 2;
        x = l[0] + l[1] * cosf(a) + l[2] * cosf(1.5f * a), y = l[1] * sinf(a) + l[2] * sinf(1.5f * a);
        if (x * x + y * y > want * want)
            lo = a;
        else
            hi = a;
    }
    const float bend = (lo + hi) / 2, tilt = atan2f(y, x), ct = cosf(tilt), st = sinf(tilt), d = dot3(e2, e1);
    for (int k = 0; k < 3; k++)
        e2[k] -= d * e1[k];
    unit3(e2);
    // (curled towards the neck, the first bone tilted out by as much as the rest comes back in)
    const float x2 = l[0] + l[1] * cosf(bend), y2 = -l[1] * sinf(bend);
    for (int k = 0; k < 3; k++) {
        n1[k] = j[0][k] + l[0] * (ct * e1[k] + st * e2[k]);
        n2[k] = j[0][k] + (x2 * ct - y2 * st) * e1[k] + (x2 * st + y2 * ct) * e2[k];
    }
}

// a bone turned so that a point of it goes from a to a2 with the one b going to b2
static void bone_to(float * o, const float a[3], const float b[3], const float a2[3], const float b2[3])
{
    float R[9];
    const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {b2[0] - a2[0], b2[1] - a2[1], b2[2] - a2[2]};
    turn_between(u, v, R);
    arm_move(o, R, a, a2);
}

static float step_in(float x, float a, float b)         // 0 at a, 1 at b, eased
{
    const float v = (x - a) / (b - a), c = v < 0 ? 0 : v > 1 ? 1 : v;
    return c * c * (3 - 2 * c);
}

static bool fret_fits(Band3D * m)
{
    static int off = -1;
#ifndef __vita__
    if (off < 0)
        off = getenv("GHV_OLDFRET") != NULL;            // tests: the hand as it was fitted to gtr_geom's neck
#else
    off = 0;
#endif
    if (off || m->nbones != 128 || m->nfing != 15)
        return false;
    if (!m->neck_ok)
        neck_measure(m);
    if (!m->dig_ok)
        fret_joints(m);
    return m->neck_ok > 0 && m->dig_ok > 0;
}

// The fret hand's palm on the neck, the pose made: its knuckles along the edge the fingers come round, as far out from it and as high as goes with fingers as long as theirs, and along the neck where the
// chart has it - or, when their arm doesn't go that far, as far as it does. (One wrist's place did for everyone, and an arm too short for it left the hand short of the neck, on the way to the shoulder:
// the women's knuckles were over the strings and their fingers in the air a third of the time on a bass, two men's in a hundred; Shirley's, whose palm is a centimetre longer, stood
// off the board always. The user: "the fret hand on those female characters is all fucked")
static void fret_palm(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static const float I3[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_OLDPALM") != NULL;            // tests: the palm where the arm left it, as before
    if (off)
        return;
#endif
    const float * G = M[GUITAR_BODY];
    float inv[12], t[3], w[3], s[3], el[3], end[3], r[3] = {0, 0, 0}, len = 0;
    if (m->arm_ok <= 0 || !rel34(G, I3, inv))
        return;
    xf(M[ARM_PALM], m->arm_j[2], t);
    xf(inv, t, w);                                      // the wrist and the shoulder, in the guitar's space
    xf(M[ARM_BICEP], m->arm_j[0], t);
    xf(inv, t, s);
    xf(M[ARM_FOREARM], m->arm_j[1], el);
    xf(M[ARM_FOREARM], m->arm_j[2], end);
    const float arm = sqrtf((el[0] - t[0]) * (el[0] - t[0]) + (el[1] - t[1]) * (el[1] - t[1]) + (el[2] - t[2]) * (el[2] - t[2])) +
                      sqrtf((el[0] - end[0]) * (el[0] - end[0]) + (el[1] - end[1]) * (el[1] - end[1]) + (el[2] - end[2]) * (el[2] - end[2]));
    for (int f = 0; f < 4; f++) {
        const float (*j)[3] = (const float (*)[3])m->dig_j[f];
        float q[3];
        xf(M[ARM_PALM], j[0], t);
        xf(inv, t, q);
        for (int k = 0; k < 3; k++)
            r[k] += q[k] / 4;
        for (int i = 0; i < 3; i++)
            len += sqrtf((j[i + 1][0] - j[i][0]) * (j[i + 1][0] - j[i][0]) + (j[i + 1][1] - j[i][1]) * (j[i + 1][1] - j[i][1]) + (j[i + 1][2] - j[i][2]) * (j[i + 1][2] - j[i][2])) / 4;
    }
    // how far it is, across and out, from where hands their size go (the longer the fingers the further round the neck: 6 cm of them and 9)
    float to[2];
    #define PALM_TO(x) (to[0] = neck_at(m, NECK_MID, x) - neck_at(m, NECK_HALF, x) - (0.0004f + 0.28f * len) - r[1], to[1] = -(neck_at(m, NECK_FACE, x) + 0.0272f - 0.53f * len) - r[2])
    PALM_TO(r[0]);
    const double dt = d->stamp - m->palm_t;
    const bool fresh = m->palm_t == 0 || dt < 0 || dt > 0.3;
    m->palm_t = d->stamp;
    // held to the neck: the chart's hand always, one of the captures' own when it's by it (thrown in the air, slapping the body: left as it is)
    const float by = sqrtf(to[0] * to[0] + to[1] * to[1]), near_ = (1 - smooth01(by, 0.05f, 0.11f)) * (1 - smooth01(r[0], -0.56f, -0.48f)) * smooth01(r[0], -1.30f, -1.20f);
    const float on = m->fret_keep + (1 - m->fret_keep) * near_;
    m->palm_on += (on - m->palm_on) * (fresh ? 1 : 1 - expf(-(float)dt * 14));
    if (m->palm_on < 0.01f)
        return;
    // as far up the neck as the arm goes, a bend left in it: soon when it has to, and staying about there (back up at under a centimetre a second: it isn't to run up and down the neck as they sway)
    float x = w[0] + (m->fret_want - w[0]) * m->fret_keep;
    {
        const float dy = s[1] - (w[1] + to[0]), dz = s[2] - (w[2] + to[1]), off2 = dy * dy + dz * dz;
        #define UP_TO(k) (s[0] - sqrtf(fmaxf(0.0025f, arm * arm * (k) * (k) - off2)))
        const float easy = UP_TO(0.94f), most = UP_TO(0.985f);
        if (fresh)
            m->palm_lim = easy;
        else
            m->palm_lim += (easy - m->palm_lim) * (1 - expf(-(float)dt * (easy > m->palm_lim ? 7 : 0.05f)));
        m->palm_lim = fmaxf(m->palm_lim, most);
        #undef UP_TO
#ifndef __vita__
        static int say = -1;
        if (say < 0)
            say = getenv("GHV_PALMLOG") != NULL;
        if (say)
            fprintf(stderr, "palm %s t%.3f keep %.2f on %.2f by %.3f | wrist %.3f wants %.3f easy %.3f most %.3f lim %.3f | shoulder %.3f %.3f %.3f arm %.3f off the line %.3f | moved %.3f %.3f fingers %.3f\n", m->name,
                    d->stamp, m->fret_keep, m->palm_on, by, w[0], x, easy, most, m->palm_lim, s[0], s[1], s[2], arm, sqrtf(off2), to[0], to[1], len);
#endif
        const float soft = 0.03f, over = m->palm_lim - x;       // (into it over a few centimetres, not against a wall)
        x += over > soft ? over : over < -soft ? 0 : (over + soft) * (over + soft) / (4 * soft);
        x = fminf(x, fmaxf(w[0], -0.56f));                      // (and not down onto the body)
    }
    PALM_TO(r[0] + x - w[0]);
    #undef PALM_TO
    const float g[3] = {w[0] + (x - w[0]) * m->palm_on, w[1] + to[0] * m->palm_on, w[2] + to[1] * m->palm_on};
    const float (*const aj)[3] = (const float (*)[3])m->arm_j;
    float H[12], v[3], B[2][12], at[3];
    ArmIK ik;
    xf(G, g, at);
    xf(M[ARM_PALM], m->arm_j[2], t);
    memcpy(H, M[ARM_PALM], sizeof(H));
    for (int k = 0; k < 3; k++)
        v[k] = at[k] - t[k], H[k * 4 + 3] += v[k];
    memcpy(B[0], M[ARM_BICEP], sizeof(B[0])), memcpy(B[1], M[ARM_FOREARM], sizeof(B[1]));
    if (!arm_ik(aj, B[0], B[1], H, B[0], &ik, el))
        return;
    arm_ik_move(M[ARM_BICEP], &ik, 0);
    arm_ik_move(M[ARM_FOREARM], &ik, 1);
    memcpy(M[ARM_PALM], H, sizeof(H));                  // (on the neck to the millimetre: what a straight arm lacks to it, arms_set finds in the shoulder)
    for (int i = 0; i < m->nfing; i++)
        for (int k = 0; k < 3; k++)
            M[m->fing[i]][k * 4 + 3] += v[k];
}

// The fret hand on the neck itself, finger by finger, the pose made: the finger the notes ask for down on the strings, the others just over them, none
// past the board's edge or in the wood, the thumb along the back. (The palm's where the arm brings it: a finger's shape made for a palm two
// centimetres from there hung in the air, or the thumb came out through the fretboard: the user, "broken hands")
static void fret_fit(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    static const float I3[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const float * G = M[GUITAR_BODY];
    float inv[12], J[5][4][3], W[5][4][3];              // the joints in the guitar's space, and the world's
    if (!rel34(G, I3, inv))
        return;
    float across = 0, out = 0, along = 0;
    for (int f = 0; f < 5; f++)
        for (int i = 0; i < 4; i++) {
            xf(M[33 + 6 * f + (i > 2 ? 2 : i)], m->dig_j[f][i], W[f][i]);
            xf(inv, W[f][i], J[f][i]);
        }
    for (int f = 0; f < 4; f++) {
        const float x = J[f][0][0];
        across += (J[f][0][1] - neck_at(m, NECK_MID, x)) / neck_at(m, NECK_HALF, x) / 4, out += (-J[f][0][2] - neck_at(m, NECK_FACE, x)) / 4, along += x / 4;
    }
    // (a hand that's off the neck, thrown in the air or slapping the body, is left as it is)
    const float on = step_in(across, -4.6f, -3.4f) * (1 - step_in(across, -1.0f, -0.3f)) * step_in(out, -0.085f, -0.06f) * (1 - step_in(out, 0.03f, 0.055f)) *
                     step_in(along, -1.30f, -1.22f) * (1 - step_in(along, -0.48f, -0.40f));
    if (on < 0.01f)
        return;
    float low = 1e9f;
    for (int f = 0; f < 4; f++)
        low = fminf(low, -J[f][3][2] - neck_at(m, NECK_FACE, J[f][3][0]));
    // (a held note shaken from the wrist, five and a half times a second: three millimetres of string)
    const float shake = d->hands.vib * 0.0032f * sinf((float)fmod(d->stamp * 5.6, 1) * 6.2831853f);
    for (int f = 0; f < 4; f++) {
        const float * tip = J[f][3];
        // (the notes' own fingers down, the others up off the strings: all four lay at one height, a fist round the neck whatever was played)
        const float wc = d->hands.wc < 0 ? 0 : d->hands.wc > 1 ? 1 : d->hands.wc;
        const float down = (d->hands.ca >> f & 1) * (1 - wc) + (d->hands.cb >> f & 1) * wc;
        const float over = -tip[2] - neck_at(m, NECK_FACE, tip[0]) - low, l = 0.88f * (sqrtf((J[f][1][0] - J[f][0][0]) * (J[f][1][0] - J[f][0][0]) + (J[f][1][1] - J[f][0][1]) * (J[f][1][1] - J[f][0][1]) + (J[f][1][2] - J[f][0][2]) * (J[f][1][2] - J[f][0][2])) +
                              sqrtf((J[f][2][0] - J[f][1][0]) * (J[f][2][0] - J[f][1][0]) + (J[f][2][1] - J[f][1][1]) * (J[f][2][1] - J[f][1][1]) + (J[f][2][2] - J[f][1][2]) * (J[f][2][2] - J[f][1][2])) +
                              sqrtf((tip[0] - J[f][2][0]) * (tip[0] - J[f][2][0]) + (tip[1] - J[f][2][1]) * (tip[1] - J[f][2][1]) + (tip[2] - J[f][2][2]) * (tip[2] - J[f][2][2])));
        // (how far off the strings one that's up is: two centimetres on a man's, by how long it is on others - a third of a woman's finger, her hand stood open - and half that with nothing to play,
        // the hand at rest on the neck)
        const float rest = (d->hands.ca & 15 ? 0 : 1 - wc) + (d->hands.cb & 15 ? 0 : wc), up = 0.021f * fmaxf(0.6f, fminf(1, l / 0.082f)) * (1 - 0.5f * rest) * (1 - down);
        const float edge = neck_at(m, NECK_HALF, tip[0]) - 0.004f, mid = neck_at(m, NECK_MID, tip[0]);
        // (on the string the note's on, as near as this finger goes to it from here; one that's up waits over it. Each always came down in the one place, whatever was played)
        const float own = fminf(fmaxf(tip[1], mid - edge), mid + edge), a_ = d->hands.strings ? mid + d->hands.sa[f] * edge * 0.92f : own, b_ = d->hands.strings ? mid + d->hands.sb[f] * edge * 0.92f : own;
        const float str = own + ((a_ * (1 - wc) + b_ * wc) - own) * (0.35f + 0.5f * down);
        float to[3] = {tip[0], fminf(fmaxf(str + shake * down, mid - edge), mid + edge), 0};
        for (int it = 0; it < 8; it++) {                // (further across than it reaches with a bend in it - straight, its middle joint's in the wood: nearer)
            to[2] = -(neck_at(m, NECK_FACE, to[0]) + m->dig_r[f] - 0.002f + fminf(0.016f, 0.3f * over) + up);
            const float e[3] = {to[0] - J[f][0][0], to[1] - J[f][0][1], to[2] - J[f][0][2]};
            if (dot3(e, e) <= l * l)
                break;
            to[0] += (J[f][0][0] - to[0]) * 0.15f, to[1] += (J[f][0][1] - to[1]) * 0.15f;
        }
        for (int k = 0; k < 3; k++)
            to[k] = tip[k] + (to[k] - tip[k]) * on;
        float n1[3], n2[3], w1[3], w2[3], w3[3];
        finger_reach((const float (*)[3])J[f], to, n1, n2);
        for (int k = 0; k < 3; k++)
            n1[k] = J[f][1][k] + (n1[k] - J[f][1][k]) * on, n2[k] = J[f][2][k] + (n2[k] - J[f][2][k]) * on;
        xf(G, n1, w1);
        xf(G, n2, w2);
        xf(G, to, w3);
        const int b = 33 + 6 * f;
        bone_to(M[b], W[f][0], W[f][1], W[f][0], w1);
        bone_to(M[b + 1], W[f][1], W[f][2], w1, w2);
        bone_to(M[b + 2], W[f][2], W[f][3], w2, w3);
    }
    // the thumb, whole, turned about its root till its pad's on the back (and the joint before it no deeper)
    {
        const float * r = J[4][0], * tip = J[4][3], pad = 0.85f * m->dig_r[4];
        float d[3] = {tip[0] - r[0], tip[1] - r[1], tip[2] - r[2]}, more = 0;
        const float D = sqrtf(dot3(d, d)), flat = sqrtf(d[0] * d[0] + d[1] * d[1]);
        for (int it = 0; it < 2 && flat > 1e-4f; it++) {
            float dn = neck_at(m, NECK_BACK, tip[0]) - pad + r[2] - more;            // (out of the front from its root)
            dn = dn > 0.8f * D ? 0.8f * D : dn < -0.8f * D ? -0.8f * D : dn;
            const float k = sqrtf(D * D - dn * dn) / flat, whole = flat * k, top = neck_at(m, NECK_MID, r[0]) + 0.95f * neck_at(m, NECK_HALF, r[0]) - r[1];
            float to[3] = {r[0] + d[0] * k, r[1] + d[1] * k, r[2] - dn};
            // (its end no further over than the neck's far edge, the rest of its length along the neck to the headstock: straight across, it stood up past the neck like somebody asking for a lift)
            if (d[1] * k > top && top > -0.9f * whole)
                to[1] = r[1] + top, to[0] = r[0] - sqrtf(whole * whole - top * top);
            float mid[3], R[9], wt[3];
            const float want[3] = {tip[0] + (to[0] - tip[0]) * on, tip[1] + (to[1] - tip[1]) * on, tip[2] + (to[2] - tip[2]) * on};
            xf(G, want, wt);
            const float u[3] = {W[4][3][0] - W[4][0][0], W[4][3][1] - W[4][0][1], W[4][3][2] - W[4][0][2]}, v[3] = {wt[0] - W[4][0][0], wt[1] - W[4][0][1], wt[2] - W[4][0][2]};
            turn_between(u, v, R);
            for (int c = 0; c < 3; c++) {
                const float * a = W[4][2], * o = W[4][0];
                mid[c] = o[c] + R[c * 3] * (a[0] - o[0]) + R[c * 3 + 1] * (a[1] - o[1]) + R[c * 3 + 2] * (a[2] - o[2]);
            }
            float g[3];
            xf(inv, mid, g);
            const float deep = -g[2] - (neck_at(m, NECK_BACK, g[0]) - pad);
            if (it == 0 && deep > 0.001f) {
                more = deep * 1.6f;
                continue;
            }
            for (int b = 57; b < 60; b++)
                arm_move(M[b], R, W[4][0], W[4][0]);
            break;
        }
    }
}

// A guitarist's pick hand holding a pick: the first finger bent, the thumb's end against its side, the other three folded into the palm, the pick between the
// two; and the hand turned with the forearm through each stroke, as a wrist strums. (It was the fret hand's most closed pose mirrored: four fingers hanging
// over the strings like a comb - the user, "os dedo e a paletada".) The hold is one shape on the palm, worked out once
static void pick_hold(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    // (a bassist's: no pick. The hand hangs over the strings half open, the thumb along the body, and the first two fingers take the notes by turns. It was the clips' closed fist)
    const bool bass = strstr(m->name, "bassist") != NULL;
    if (m->nbones != 128 || !(bass || strstr(m->name, "guitarist")) || m->grip_ok <= 0 || m->rarm_ok <= 0)
        return;
    if (!m->dig_ok)
        fret_joints(m);
    if (m->dig_ok <= 0 || m->hold_ok < 0)
        return;
    if (!m->hold_ok) {
        m->hold_ok = -1;
        const float mid = m->bcen[m->palm][0] + m->bcen[RARM_PALM][0];
        float (*J)[4][3] = m->hold_j, (*H)[4][3] = m->hold_to;
        for (int f = 0; f < 5; f++)
            for (int i = 0; i < 4; i++)
                J[f][i][0] = mid - m->dig_j[f][i][0], J[f][i][1] = m->dig_j[f][i][1], J[f][i][2] = m->dig_j[f][i][2];
        float e[3] = {0}, side[3], n[3];
        for (int f = 0; f < 4; f++)
            for (int k = 0; k < 3; k++)
                e[k] += (J[f][2][k] - J[f][0][k]) / 4;
        for (int k = 0; k < 3; k++)
            side[k] = J[0][0][k] - J[3][0][k];
        if (unit3(e) < 0.01f)
            return;
        const float al = dot3(side, e);
        for (int k = 0; k < 3; k++)
            side[k] -= al * e[k];
        if (unit3(side) < 0.01f)
            return;
        cross3(e, side, n);
        // (the way the fingers close: as the closed pose has the first one's end)
        for (int i = 0; i < m->nfing; i++)
            if (m->grip_bone[i] == 38) {
                float q[3];
                xf(m->grip[i], J[0][3], q);
                if ((q[0] - J[0][3][0]) * n[0] + (q[1] - J[0][3][1]) * n[1] + (q[2] - J[0][3][2]) * n[2] < 0)
                    n[0] = -n[0], n[1] = -n[1], n[2] = -n[2];
            }
        // (the first finger curled under the thumb, the other three easy, each a little more closed than the one before: clenched, they were four stubs)
        // (and, a pick in them, the fingers together: from the band's own distance they were a rake lying on the strings)
        static const float bends[2][4][3] = {{{36, 96, 132}, {48, 118, 164}, {54, 128, 178}, {52, 120, 168}}, {{26, 62, 86}, {28, 66, 92}, {38, 88, 124}, {44, 98, 138}}};
        static const float shut[4][3] = {{56, 128, 170}, {68, 146, 192}, {72, 152, 198}, {68, 146, 190}};
        const float (*bend)[3] = bends[bass];
        float tight = bass ? 0 : 0.9f, among = 0;
#ifndef __vita__
        if (getenv("GHV_TIGHT"))
            tight = (float)atof(getenv("GHV_TIGHT"));
#endif
        for (int f = 0; f < 4; f++)
            among += dot3(J[f][0], side) / 4;
        for (int f = 0; f < 4; f++) {
            memcpy(H[f][0], J[f][0], sizeof(H[f][0]));
            for (int i = 0; i < 3; i++) {
                const float v[3] = {J[f][i + 1][0] - J[f][i][0], J[f][i + 1][1] - J[f][i][1], J[f][i + 1][2] - J[f][i][2]};
                const float l = sqrtf(dot3(v, v)), a = (bend[f][i] + (shut[f][i] - bend[f][i]) * tight) * 0.0174533f, in = (among - dot3(J[f][0], side)) * (bass ? 0.04f : 0.13f) * (tight > 0 || bass);
                for (int k = 0; k < 3; k++)
                    H[f][i + 1][k] = H[f][i][k] + l * (cosf(a) * e[k] + sinf(a) * n[k]) + in * side[k];
            }
        }
        // the thumb turned whole about its root, its end to the first finger's side
        float at[3], u[3], v[3], R[9];
        const float gap = m->dig_r[0] + m->dig_r[4];
        for (int k = 0; k < 3; k++) {
            at[k] = bass ? H[0][1][k] + 1.6f * gap * side[k] + 0.020f * e[k] : 0.45f * H[0][2][k] + 0.55f * H[0][3][k] + gap * side[k];
            u[k] = J[4][3][k] - J[4][0][k], v[k] = at[k] - J[4][0][k];
        }
        turn_between(u, v, R);
        for (int i = 0; i < 4; i++)
            for (int r = 0; r < 3; r++)
                H[4][i][r] = J[4][0][r] + R[r * 3] * (J[4][i][0] - J[4][0][0]) + R[r * 3 + 1] * (J[4][i][1] - J[4][0][1]) + R[r * 3 + 2] * (J[4][i][2] - J[4][0][2]);
        B3Mesh * me = &m->lod[0];
        if (me->pick_part && !bass) {
            // the pick: flat between them, its point out past the finger's bend at the strings
            float out[3], w[3];
            for (int k = 0; k < 3; k++)
                out[k] = 0.62f * e[k] + 0.78f * n[k];
            unit3(out);
            cross3(side, out, w);
            B3Vert * q = me->parts[me->pick_part - 1].v + me->pick_v;
            static const float shape[4][2] = {{-0.004f, -0.009f}, {-0.004f, 0.009f}, {0.013f, -0.006f}, {0.013f, 0.006f}};
            const float * a = H[0][2], * b = H[0][3];
            for (int c = 0; c < 4; c++)
                for (int k = 0; k < 3; k++) {
                    q[c].p[k] = 0.7f * a[k] + 0.3f * b[k] + m->dig_r[0] * side[k] + shape[c][0] * out[k] * 1.5f + shape[c][1] * w[k];
                    q[c].n[k] = side[k];
                }
#ifdef GPU_SKIN
            __atomic_store_n(&me->sk_stale, 1, __ATOMIC_RELEASE);
#endif
        }
        for (int k = 0; k < 3; k++)         // (the pick's point)
            m->hold_tip[k] = bass ? (H[0][3][k] + H[1][3][k]) / 2 : 0.7f * H[0][2][k] + 0.3f * H[0][3][k] + m->dig_r[0] * side[k] + 0.0195f * (0.62f * e[k] + 0.78f * n[k]);
        for (int k = 0; k < 3; k++)         // (the way the fingers close)
            m->hold_n[k] = n[k], m->hold_e[k] = e[k];
        m->hold_ok = 1;
    }
    for (int f = 0; f < 5; f++) {
        const int b = 36 + 6 * f;
        float W[4][3], T[4][3];
        for (int i = 0; i < 4; i++) {
            xf(M[b + (i > 2 ? 2 : i)], m->hold_j[f][i], W[i]);
            float h_[3];
            memcpy(h_, m->hold_to[f][i], sizeof(h_));
            if (bass && f < 2 && i) {
                // (a pluck: the finger whose note it is closed through the string to the next one, the other reaching out for its own)
                const float go_ = (f ? -d->stroke : d->stroke) * 0.5f + 0.5f, by = (go_ < 0 ? 0 : go_ > 1 ? 1 : go_) * 0.0085f * i - 0.006f * i;
                for (int k = 0; k < 3; k++)
                    h_[k] += by * (m->hold_n[k] * 0.55f - m->hold_e[k] * 0.85f);
            }
            xf(M[RARM_PALM], h_, T[i]);
        }
        for (int i = 0; i < 3; i++)
            bone_to(M[b + i], W[i], W[i + 1], T[i], T[i + 1]);
    }
    if (d->stroke == 0)
        return;
    // the turn: about the forearm, the pick going the way the stroke does (down for a down stroke)
    float el[3], wr[3], tip[3], ax[3], go[3], R[9];
    xf(M[RARM_BICEP + 1], m->rarm_j[1], el);
    xf(M[RARM_BICEP + 1], m->rarm_j[2], wr);
    xf(M[RARM_PALM], m->hold_to[0][2], tip);
    for (int k = 0; k < 3; k++)
        ax[k] = wr[k] - el[k], tip[k] -= wr[k];
    if (unit3(ax) < 0.05f)
        return;
    cross3(ax, tip, go);
    // (most of a stroke's in the wrist: with a tenth of a turn in it the hand went down and up as one flat block, a paw at the strings)
    const float st = d->stroke > 1 ? 1 : d->stroke < -1 ? -1 : d->stroke, an = (bass ? 0.05f : 0.36f + 2.4f * fmaxf(0, d->swing - 0.036f)) * st * (go[1] < 0 ? 1 : -1), c = cosf(an), s = sinf(an), t = 1 - c;
    const float Q[9] = {t * ax[0] * ax[0] + c, t * ax[0] * ax[1] - s * ax[2], t * ax[0] * ax[2] + s * ax[1],
                        t * ax[0] * ax[1] + s * ax[2], t * ax[1] * ax[1] + c, t * ax[1] * ax[2] - s * ax[0],
                        t * ax[0] * ax[2] - s * ax[1], t * ax[1] * ax[2] + s * ax[0], t * ax[2] * ax[2] + c};
    memcpy(R, Q, sizeof(R));
    arm_move(M[RARM_PALM], R, wr, wr);
    for (int i = 0; i < m->nrfing; i++)
        arm_move(M[m->rfing[i]], R, wr, wr);
    // And how it lies over the strings: the wrist on the bridge's side, the knuckles toward the neck, aslant to them. The captures' comes straight down on them from above. As far as a wrist
    // bends that way, and a little of the stroke in it too: the hand swings from it
    if (m->gtr_ok <= 0 || m->pick_on < 0.01f)
        return;
    const float * B = M[GUITAR_BODY];
    float n[3], u[3], h[3], kn[3] = {0, 0, 0};
    for (int r = 0; r < 3; r++) {
        n[r] = B[r * 4] * m->gtr_n[0] + B[r * 4 + 1] * m->gtr_n[1] + B[r * 4 + 2] * m->gtr_n[2];
        u[r] = B[r * 4] * m->gtr_u[0] + B[r * 4 + 1] * m->gtr_u[1] + B[r * 4 + 2] * m->gtr_u[2];
    }
    for (int f = 0; f < 4; f++) {
        float q[3];
        xf(M[RARM_PALM], m->hold_to[f][0], q);
        for (int k = 0; k < 3; k++)
            kn[k] += q[k] / 4;
    }
    if (unit3(n) < 0.05f || unit3(u) < 0.05f)
        return;
    float hn = 0;
    for (int k = 0; k < 3; k++)
        h[k] = kn[k] - wr[k], hn += h[k] * n[k];
    for (int k = 0; k < 3; k++)
        h[k] -= hn * n[k];
    if (unit3(h) < 0.02f)
        return;
    const float cs = fmaxf(-1, fminf(1, dot3(h, u))), now = acosf(cs), over = now - (bass ? 1.15f : 0.86f);      // (forty-nine degrees; a bassist's straighter)
    const float by = ((over < 0 ? 0 : over > 0.56f ? 0.56f : over) + (bass ? 0 : 0.11f) * st) * m->pick_on;
    cross3(h, u, go);
    const float way = dot3(go, n) < 0 ? -1 : 1, a2 = by * way, c2 = cosf(a2), s2 = sinf(a2), t2 = 1 - c2;
    const float R2[9] = {t2 * n[0] * n[0] + c2, t2 * n[0] * n[1] - s2 * n[2], t2 * n[0] * n[2] + s2 * n[1],
                         t2 * n[0] * n[1] + s2 * n[2], t2 * n[1] * n[1] + c2, t2 * n[1] * n[2] - s2 * n[0],
                         t2 * n[0] * n[2] - s2 * n[1], t2 * n[1] * n[2] + s2 * n[0], t2 * n[2] * n[2] + c2};
    arm_move(M[RARM_PALM], R2, wr, wr);
    for (int i = 0; i < m->nrfing; i++)
        arm_move(M[m->rfing[i]], R2, wr, wr);
}

// tests: the fret hand's joints and tips against the neck, pose by pose (cm: across it, 0 to its width, and out from its face, below 0 inside it)
static void fret_log(Band3D * m, const Band3DDraw * d, float (*M)[12], const char * when)
{
    if (!m->neck_ok)
        neck_measure(m);
    if (!m->dig_ok)
        fret_joints(m);
    if (m->neck_ok < 0 || m->dig_ok < 0)
        return;
    char ln[900];
    int o = snprintf(ln, sizeof(ln), "%s %s t%.3f |", when, m->name, d->stamp);
    for (int f = 0; f < 5; f++)
        for (int i = 0; i < 4; i++) {
            float p[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
            xf(M[33 + 6 * f + (i > 2 ? 2 : i)], m->dig_j[f][i], p);
            P[3] = p[0], P[7] = p[1], P[11] = p[2];
            if (!rel34(M[GUITAR_BODY], P, q))
                return;
            // (across: -1 one edge, 1 the other; out: above the face, and past the back)
            const float x = q[3], n = -q[11];
            o += snprintf(ln + o, sizeof(ln) - (size_t)o, " %.2f,%.1f,%.1f%s", (q[7] - neck_at(m, NECK_MID, x)) / neck_at(m, NECK_HALF, x), (n - neck_at(m, NECK_FACE, x)) * 100, (n - neck_at(m, NECK_BACK, x)) * 100, i == 3 ? " /" : "");
        }
    fprintf(stderr, "%s\n", ln);
}

static float mat_size(const float * M)
{
    return cbrtf(fabsf(M[0] * (M[5] * M[10] - M[6] * M[9]) - M[1] * (M[4] * M[10] - M[6] * M[8]) + M[2] * (M[4] * M[9] - M[5] * M[8])));
}

// a hand on the way from one place to another: between the two, its axes made square again
static void hand_between(const float P[12], const float Q[12], const float w[3], float k, float o[12])
{
    float a[3], b[3], c[3][3];
    xf(P, w, a);
    xf(Q, w, b);
    const float sp = mat_size(P), sq = mat_size(Q), sc = sp + (sq - sp) * k;
    for (int i = 0; i < 3; i++)
        for (int r = 0; r < 3; r++)
            c[i][r] = P[r * 4 + i] / fmaxf(sp, 1e-6f) * (1 - k) + Q[r * 4 + i] / fmaxf(sq, 1e-6f) * k;
    unit3(c[0]);
    const float d = dot3(c[1], c[0]);
    for (int r = 0; r < 3; r++)
        c[1][r] -= d * c[0][r];
    unit3(c[1]);
    cross3(c[0], c[1], c[2]);
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < 3; i++)
            o[r * 4 + i] = c[i][r] * sc;
        o[r * 4 + 3] = a[r] + (b[r] - a[r]) * k - (o[r * 4] * w[0] + o[r * 4 + 1] * w[1] + o[r * 4 + 2] * w[2]);
    }
}

static void drum_sticks(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    if (!m->kit_ok)
        kit_hands(m);
    if (m->kit_ok < 0)
        return;
    StickArm A[2];
    float lean[3] = {0}, soon[3] = {0};
    for (int h = 0; h < 2; h++) {
        const Band3DStick * s = &d->stick[h];
        const KitPiece * p = &kit_piece[s->from], * q = &kit_piece[s->to];
        const float k = s->go;
        static const int8_t cymbal[KIT_PIECES] = {[KIT_SNARE] = -1, [KIT_HAT] = 0, [KIT_TOM1] = -1, [KIT_TOM2] = -1, [KIT_FLOOR] = -1,
                                                  [KIT_RIDE] = 1, [KIT_CRASH_R] = 2, [KIT_CRASH_L] = 3, [KIT_READY] = -1};
        const int c0 = cymbal[s->from], c1 = cymbal[s->to];
        const float (*j)[3] = h ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
        const int bi = h ? RARM_BICEP : ARM_BICEP;
        float far_ = 0, e[3], w[3], e2[3];
        for (int c = 0; c < 3; c++) {
            const float g = q->at[h][c] - p->at[h][c];
            A[h].t[c] = p->at[h][c] + g * k;
            far_ += g * g;
        }
        A[h].t[1] += 4 * k * (1 - k) * 0.22f * sqrtf(far_);         // (over whatever's between)
        A[h].t[1] -= 0.17f * ((c0 >= 0 ? sinf(d->cymbal[c0]) * (1 - k) : 0) + (c1 >= 0 ? sinf(d->cymbal[c1]) * k : 0));     // (a cymbal still swinging)
        A[h].dev = p->dev + (q->dev - p->dev) * k, A[h].ext = p->ext + (q->ext - p->ext) * k, A[h].roll = p->roll + (q->roll - p->roll) * k;
        A[h].out = p->out + (q->out - p->out) * k, A[h].down = p->down + (q->down - p->down) * k, A[h].lift = s->lift + (0.55f - s->lift) * s->high;
        A[h].t[1] += 0.36f * s->high, A[h].t[0] += (h ? 0.07f : -0.07f) * s->high, A[h].t[2] += 0.08f * s->high;         // (up clear of the drums and the cymbals to twirl it)
        xf(M[bi], j[0], A[h].S);
        xf(M[bi], j[1], e);
        xf(M[bi + 1], j[1], e2);
        xf(M[bi + 1], j[2], w);
        A[h].a = sqrtf((e[0] - A[h].S[0]) * (e[0] - A[h].S[0]) + (e[1] - A[h].S[1]) * (e[1] - A[h].S[1]) + (e[2] - A[h].S[2]) * (e[2] - A[h].S[2]));
        A[h].b = sqrtf((w[0] - e2[0]) * (w[0] - e2[0]) + (w[1] - e2[1]) * (w[1] - e2[1]) + (w[2] - e2[2]) * (w[2] - e2[2]));
        A[h].sc = mat_size(M[bi + 2]);
        // out of an easy reach: the body goes with it
        float u[3] = {A[h].t[0] - A[h].S[0], A[h].t[1] - A[h].S[1], A[h].t[2] - A[h].S[2]};
        const float D = unit3(u), over = D - 0.93f * stick_reach(m, h, &A[h]);
        for (int c = 0; c < 3 && over > 0; c++)
            lean[c] += u[c] * over;
        // (and the piece it goes to next, if that's out of reach: he sees it coming)
        if (s->soon > 0) {
            const KitPiece * n = &kit_piece[s->ahead];
            StickArm N = A[h];
            N.dev = n->dev, N.ext = n->ext, N.roll = n->roll, N.out = n->out, N.down = n->down, N.lift = 0.3f;
            float v[3] = {n->at[h][0] - A[h].S[0], n->at[h][1] - A[h].S[1], n->at[h][2] - A[h].S[2]};
            const float far2 = unit3(v) - 0.93f * stick_reach(m, h, &N);
            for (int c = 0; c < 3 && far2 > 0; c++)
                soon[c] += v[c] * far2 * s->soon;
        }
    }
    // He leans as far as the stick asks for, never less; but into it half a second ahead, and out of it a tenth of what's left a frame. It was there only while the stick was: seven centimetres of the whole of him in
    // three pictures, out to a crash and back
    {
        const double gap = d->stamp - m->lean_t;
        const bool fresh = d->fresh || gap < 0 || gap > 0.2;
        const float keep = fresh ? 0 : powf(0.90f, (float)(gap * 60));
        float was[3] = {m->lean_was[0] * keep, m->lean_was[1] * keep, m->lean_was[2] * keep};
        for (int k = 0; k < 2; k++) {
            float * w = k ? was : soon, way[3] = {w[0], w[1], w[2]};
            const float much = unit3(way), more = much - dot3(lean, way);
            for (int c = 0; c < 3 && much > 1e-5f && more > 0; c++)
                lean[c] += way[c] * more;
        }
        memcpy(m->lean_was, lean, sizeof(lean));
        m->lean_t = d->stamp;
    }
    const float ll = sqrtf(dot3(lean, lean));
    if (ll > 1e-4f) {
        // a turn about the hips that takes the shoulders that way, 18 cm at most
        float hip[3], r[3], ax[3], R[9];
        xf(M[1], m->bcen[1], hip);
        const float go = fminf(ll, 0.18f) / ll * d->sticks;
        for (int c = 0; c < 3; c++)
            r[c] = (A[0].S[c] + A[1].S[c]) / 2 - hip[c], lean[c] *= go;
        cross3(r, lean, ax);
        const float an = unit3(ax) / fmaxf(dot3(r, r), 1e-3f), cs = cosf(an), sn = sinf(an), o = 1 - cs;
        const float T[9] = {cs + ax[0] * ax[0] * o, ax[0] * ax[1] * o - ax[2] * sn, ax[0] * ax[2] * o + ax[1] * sn,
                            ax[1] * ax[0] * o + ax[2] * sn, cs + ax[1] * ax[1] * o, ax[1] * ax[2] * o - ax[0] * sn,
                            ax[2] * ax[0] * o - ax[1] * sn, ax[2] * ax[1] * o + ax[0] * sn, cs + ax[2] * ax[2] * o};
        memcpy(R, T, sizeof(R));
        for (int b = 2; b < 128; b++) {
            const int k = wt_bone_kind(b);
            if (k != ROCK_LEGS && k != ROCK_FEET)
                arm_move(M[b], R, hip, hip);
        }
        for (int h = 0; h < 2; h++)
            xf(M[h ? RARM_BICEP : ARM_BICEP], h ? m->rarm_j[0] : m->arm_j[0], A[h].S);
    }
    for (int h = 0; h < 2; h++) {
        const float (*j)[3] = h ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
        const int bi = h ? RARM_BICEP : ARM_BICEP, pa = bi + 2;
        float E[3], H[12], D[12], up[12];
        stick_solve(m, h, &A[h], E, H);
        if (d->sticks < 1) {
            float own[3], mix[12];
            xf(M[bi + 1], j[1], own);
            hand_between(M[pa], H, j[2], d->sticks, mix);
            memcpy(H, mix, sizeof(H));
            for (int c = 0; c < 3; c++)
                E[c] = own[c] + (E[c] - own[c]) * d->sticks;
        }
        ArmIK ik;
        memcpy(up, M[bi], sizeof(up));
        if (!mat_carry(H, M[pa], D) || !arm_ik(j, M[bi], M[bi + 1], H, up, &ik, E))
            continue;
        arm_ik_move(M[bi], &ik, 0);
        arm_ik_move(M[bi + 1], &ik, 1);
        // the hand, its fingers and its stick, held as they are
        for (int i = -2; i < 15; i++) {
            const int b = i == -2 ? pa : i == -1 ? 112 + h : (h ? 36 : 33) + i / 3 * 6 + i % 3;
            float was[12];
            memcpy(was, M[b], sizeof(was));
            mat_mul34(D, was, M[b]);
            arm_ik_move(M[b], &ik, 2);
        }
        const float round = d->stick[h].spin;
        if (round != 0 && d->stick[h].high > 0.01f) {
            // the stick round its place in the fist, past the thumb and under the wrist
            const float * w = j[2], (*ax)[3] = m->kit_ax[h], * P = M[pa];
            float at[3], hold[3], r[3], R[9];
            const float tl = sqrtf(dot3(m->kit_tip[h], m->kit_tip[h])), s_ = 0.085f / fmaxf(tl, 0.1f);
            for (int c = 0; c < 3; c++)
                at[c] = w[c] + (ax[0][c] * m->kit_tip[h][0] + ax[1][c] * m->kit_tip[h][1] + ax[2][c] * m->kit_tip[h][2]) * s_;
            xf(P, at, hold);
            for (int c = 0; c < 3; c++)
                r[c] = P[c * 4] * ax[2][0] + P[c * 4 + 1] * ax[2][1] + P[c * 4 + 2] * ax[2][2];
            unit3(r);
            const float cs = cosf(round), sn = sinf(round) * (h ? -1 : 1), o = 1 - cs;
            const float T[9] = {cs + r[0] * r[0] * o, r[0] * r[1] * o - r[2] * sn, r[0] * r[2] * o + r[1] * sn, r[1] * r[0] * o + r[2] * sn, cs + r[1] * r[1] * o, r[1] * r[2] * o - r[0] * sn,
                                r[2] * r[0] * o - r[1] * sn, r[2] * r[1] * o + r[0] * sn, cs + r[2] * r[2] * o};
            memcpy(R, T, sizeof(R));
            arm_move(M[112 + h], R, hold, hold);
        }
#ifndef __vita__
        static int log = -1;
        if (log < 0)
            log = getenv("GHV_STICKLOG") != NULL;
        if (log) {
            const float * w = j[2];
            float tip[3], q[3], tw[3];
            for (int c = 0; c < 3; c++)
                q[c] = w[c] + m->kit_ax[h][0][c] * m->kit_tip[h][0] + m->kit_ax[h][1][c] * m->kit_tip[h][1] + m->kit_ax[h][2][c] * m->kit_tip[h][2];
            xf(M[pa], q, tip);
            xf(M[pa], w, tw);
            fprintf(stderr, "stick %s %c t%.4f %d>%d go %.2f lift %.2f tip %.3f %.3f %.3f of %.3f %.3f %.3f wrist %.3f %.3f %.3f elbow %.3f %.3f %.3f shoulder %.3f %.3f %.3f lean %.3f w %.2f\n", m->name, h ? 'R' : 'L',
                    d->stamp, d->stick[h].from, d->stick[h].to, d->stick[h].go, d->stick[h].lift, tip[0], tip[1], tip[2], A[h].t[0], A[h].t[1], A[h].t[2], tw[0], tw[1], tw[2],
                    ik.e1[0], ik.e1[1], ik.e1[2], ik.shoulder[0], ik.shoulder[1], ik.shoulder[2], ll, d->sticks);
        }
#endif
    }
}

// His right leg, from the model: the hip, the knee, the ankle and the ball of the foot, and the foot as it rests on the pedal - of all his loops' frames, the one
// with the ball of it nearest the plate and the rest of it where it usually is
static void kick_foot(Band3D * m)
{
    enum { THIGH = 18, FOOT = 20, TOES = 26 };
    m->kick_ok = -1;
    if (m->nbones != 129 || !m->mats || m->nframes < 8)
        return;
    float (*j)[3] = m->kick_j;
    // (hinges, the ankle and the toes: anywhere along their axis fits, so there where the skin has them - the points one side and the other share, or with none
    // shared, a boot's, by the middle of the foot. One that never bends in any loop is wherever it's put)
    if (!m->bcen_ok)
        bcen_init(m);
    float skin[2][3];
    static const float by[2][3] = {{0, 0.04f, 0.045f}, {0, -0.012f, 0.03f}};
    for (int k = 0; k < 2; k++)
        if (!mesh_wrist(m, k ? FOOT : THIGH + 1, k ? TOES : FOOT, skin[k]))
            for (int c = 0; c < 3; c++)
                skin[k][c] = m->bcen[k ? TOES : FOOT][c] + by[k][c];
    float e0 = joint_between(m, THIGH, 1, j[0], NULL), e2 = joint_between(m, THIGH + 1, FOOT, j[2], skin[0]), e3 = joint_between(m, FOOT, TOES, m->kick_ball, skin[1]);
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "legmiss %s hip %.4f ankle %.4f ball %.4f, by the skin %.3f %.3f %.3f and %.3f %.3f %.3f\n", m->name, e0, e2, e3, skin[0][0], skin[0][1], skin[0][2], skin[1][0],
                skin[1][1], skin[1][2]);
#endif
    if (e2 > 1e8f)
        memcpy(j[2], skin[0], sizeof(skin[0])), e2 = 0;
    if (e3 > 1e8f)
        memcpy(m->kick_ball, skin[1], sizeof(skin[1])), e3 = 0;
    if (e0 > 0.02f || e2 > 0.02f || e3 > 0.02f)
        return;
    const float mid[3] = {(j[0][0] + j[2][0]) / 2, (j[0][1] + j[2][1]) / 2, (j[0][2] + j[2][2]) / 2};
    if (joint_between(m, THIGH, THIGH + 1, j[1], mid) > 0.02f)
        return;
    float a[3], b[3], ma[3] = {0}, mb[3] = {0}, best = 1e9f;
    for (int pass = 0; pass < 2; pass++)
        for (int f = 0; f < m->nframes; f++) {
            const float * F = m->mats + ((size_t)f * m->nbones + FOOT) * 12;
            xf(F, j[2], a), xf(F, m->kick_ball, b);
            if (!pass) {
                for (int c = 0; c < 3; c++)
                    ma[c] += a[c] / m->nframes, mb[c] += b[c] / m->nframes;
                continue;
            }
            const float off = 2 * fabsf(b[1] - 0.074f) + fabsf(a[1] - ma[1]) + fabsf(b[0] - mb[0]) + fabsf(b[2] - mb[2]) + fabsf(a[0] - ma[0]) + fabsf(a[2] - ma[2]);
            if (off < best)
                best = off, memcpy(m->kick_ref, F, sizeof(m->kick_ref));
        }
    m->kick_ok = best < 0.4f ? 1 : -1;
#ifndef __vita__
    if (getenv("GHV_ARMLOG"))
        fprintf(stderr, "legjoints %s ok%d hip %.3f %.3f %.3f knee %.3f %.3f %.3f ankle %.3f %.3f %.3f ball %.3f %.3f %.3f best %.3f\n", m->name, m->kick_ok, j[0][0], j[0][1], j[0][2], j[1][0],
                j[1][1], j[1][2], j[2][0], j[2][1], j[2][2], m->kick_ball[0], m->kick_ball[1], m->kick_ball[2], best);
#endif
}

// his foot on the bass drum's pedal, by the song's kicks (d->kick): World Tour's loops have it there, going up and down to a time of their own
static void drum_kick(Band3D * m, const Band3DDraw * d, float (*M)[12])
{
    enum { THIGH = 18, FOOT = 20, TOES = 26, HELPER = 32 };          // (the helper: the thigh's own, moves with it)
    if (!m->kick_ok)
        kick_foot(m);
    if (m->kick_ok < 0)
        return;
    const float L = d->kick < 0 ? 0 : d->kick > 1 ? 1 : d->kick, up = (L - 0.35f) / 0.65f, down = 1 - L / 0.35f;
    const float ball = L < 0.35f ? -0.022f * down : 0.028f * up, heel = L < 0.35f ? -0.026f * down : 0.075f * up;
    float A[3], B[3], to[3], v0[3], v1[3], ax[3], H[12], mix[12], knee[3], D[12], was[12];
    xf(m->kick_ref, m->kick_j[2], A), xf(m->kick_ref, m->kick_ball, B);
    for (int c = 0; c < 3; c++)
        v0[c] = B[c] - A[c], to[c] = A[c] + (c == 1 ? heel : 0);
    const float ll = dot3(v0, v0), flat = sqrtf(v0[0] * v0[0] + v0[2] * v0[2]) + 1e-6f, y = v0[1] + ball - heel, k = sqrtf(fmaxf(ll - y * y, 1e-6f)) / flat;
    v1[0] = v0[0] * k, v1[1] = y, v1[2] = v0[2] * k;
    cross3(v0, v1, ax);
    const float sn = unit3(ax) / fmaxf(ll, 1e-6f), cs = dot3(v0, v1) / fmaxf(ll, 1e-6f), o = 1 - cs;
    const float T[9] = {cs + ax[0] * ax[0] * o, ax[0] * ax[1] * o - ax[2] * sn, ax[0] * ax[2] * o + ax[1] * sn, ax[1] * ax[0] * o + ax[2] * sn, cs + ax[1] * ax[1] * o,
                        ax[1] * ax[2] * o - ax[0] * sn, ax[2] * ax[0] * o - ax[1] * sn, ax[2] * ax[1] * o + ax[0] * sn, cs + ax[2] * ax[2] * o};
    memcpy(H, m->kick_ref, sizeof(H));
    arm_move(H, T, A, to);
    if (d->sticks < 1) {
        hand_between(M[FOOT], H, m->kick_j[2], d->sticks, mix);
        memcpy(H, mix, sizeof(H));
    }
    ArmIK ik;
    float thigh[12];
    memcpy(thigh, M[THIGH], sizeof(thigh));
    xf(M[THIGH + 1], m->kick_j[1], knee);
    if (!mat_carry(H, M[FOOT], D) || !arm_ik((const float (*)[3])m->kick_j, M[THIGH], M[THIGH + 1], H, thigh, &ik, knee))
        return;
    arm_ik_move(M[THIGH], &ik, 0);
    arm_ik_move(M[HELPER], &ik, 0);
    arm_ik_move(M[THIGH + 1], &ik, 1);
    for (int i = 0; i < 2; i++) {
        const int b = i ? TOES : FOOT;
        memcpy(was, M[b], sizeof(was));
        mat_mul34(D, was, M[b]);
        arm_ik_move(M[b], &ik, 2);
    }
#ifndef __vita__
    static int log = -1;
    if (log < 0)
        log = getenv("GHV_KICKLOG") != NULL;
    if (log) {
        xf(M[FOOT], m->kick_j[2], A), xf(M[FOOT], m->kick_ball, B), xf(M[THIGH], m->kick_j[1], knee), xf(M[THIGH + 1], m->kick_j[1], v0), xf(M[THIGH + 1], m->kick_j[2], v1);
        fprintf(stderr, "kick %s t%.4f lift %.2f w %.2f ankle %.3f %.3f %.3f ball %.3f %.3f %.3f knee %.3f %.3f %.3f apart %.4f %.4f\n", m->name, d->stamp, L, d->sticks, A[0], A[1], A[2], B[0], B[1], B[2],
                knee[0], knee[1], knee[2], sqrtf((knee[0] - v0[0]) * (knee[0] - v0[0]) + (knee[1] - v0[1]) * (knee[1] - v0[1]) + (knee[2] - v0[2]) * (knee[2] - v0[2])),
                sqrtf((A[0] - v1[0]) * (A[0] - v1[0]) + (A[1] - v1[1]) * (A[1] - v1[1]) + (A[2] - v1[2]) * (A[2] - v1[2])));
    }
#endif
}

static void pose_model_inner(Band3D * m, const Band3DDraw * d, int buf, Scratch * sc)
{
    m->pose_t = d->stamp;
    if (d->fresh)                       // (at a cut: where their feet had them is of what they did before)
        m->fl_off[0] = m->fl_off[1] = m->fl_off[2] = m->fl_dy = 0, m->fl_have[0] = m->fl_have[1] = false, m->fl_lo = 1e9f, m->fl_up = 0,
        m->elbow[0].set = m->elbow[1].set = false;      // (a hand was brought out of the body over the first tenths of a second of a new shot)
    float (*M)[12] = sc->M, (*LS)[12] = sc->LS;
    uint8_t * layered = sc->layered;
    const float * A = frame_mats(m, d, d->alt_a, d->fa), * B = frame_mats(m, d, d->alt_b, d->fb);
    float wb = d->wb < 0 ? 0 : d->wb > 1 ? 1 : d->wb, wa = 1 - wb;
    float w2 = d->w2 < 0 ? 0 : d->w2 > 1 ? 1 : d->w2;
    const float * A2 = frame_mats(m, d, d->alt_a, d->fa2), * B2 = frame_mats(m, d, d->alt_b, d->fb2);
    // a moment coming in or going out: its pose faced as theirs, the mix turned after (facing_turn)
    float turn = 0;
    static int noturn = -1;
#ifndef __vita__
    if (noturn < 0)
        noturn = getenv("GHV_NOTURN") != NULL;      // tests: mixed as they face, as before
#else
    noturn = 0;
#endif
    if (d->live && d->fb == BAND3D_LIVE && d->fa != BAND3D_LIVE && A && B == d->live && !noturn && m->nbones <= 256) {
        turn = facing_turn(m, A, B, &m->turn_was[0]);
        if (fabsf(turn) > 0.02f) {
            memcpy(sc->turned, B, (size_t)m->nbones * sizeof(sc->turned[0]));
            turn_pose(m, sc->turned, -turn);
            if (B2 == B)
                B2 = sc->turned[0];
            B = sc->turned[0];
        } else
            turn = 0;
    } else
        m->turn_was[0] = 0;
    // Catmull-Rom through the frames either side (weights summing to 1): wa, wb as the pair's own, P0 and P3's beside
    const float * P0 = A, * P3 = B, * P02 = A2, * P32 = B2;
    float c0 = 0, c3 = 0, ca = wa, cb = wb;
    static int nospline = -1;
#ifndef __vita__
    if (nospline < 0)
        nospline = getenv("GHV_NOSPLINE") != NULL;
#else
    nospline = 0;
#endif
    if (d->spline && !nospline) {
        float t = wb, t2 = t * t, t3 = t2 * t;
        c0 = (-t3 + 2 * t2 - t) * 0.5f;
        ca = (3 * t3 - 5 * t2 + 2) * 0.5f;
        cb = (-3 * t3 + 4 * t2 + t) * 0.5f;
        c3 = (t3 - t2) * 0.5f;
        P0 = frame_mats(m, d, d->alt_a, d->fp), P3 = frame_mats(m, d, d->alt_b, d->fn);
        P02 = frame_mats(m, d, d->alt_a, d->fp2), P32 = frame_mats(m, d, d->alt_b, d->fn2);
    }
#define BODY(b_, k_) (P0[(b_) * 12 + (k_)] * c0 + A[(b_) * 12 + (k_)] * ca + B[(b_) * 12 + (k_)] * cb + P3[(b_) * 12 + (k_)] * c3)
#define BODY2(b_, k_) (P02[(b_) * 12 + (k_)] * c0 + A2[(b_) * 12 + (k_)] * ca + B2[(b_) * 12 + (k_)] * cb + P32[(b_) * 12 + (k_)] * c3)
    memset(layered, 0, (size_t)m->nbones);
    const Band3DHands * hd = &d->hands;
    static int nolayer = -1;
#ifndef __vita__
    if (nolayer < 0)
        nolayer = getenv("GHV_NOLAYER") != NULL;
#else
    nolayer = 0;
#endif
    float layer_keep = 1;
    m->fret_keep = 0;
    if (m->lbones > 0 && hd->ga >= 0 && !nolayer) {
        // the fret hand where the chart has it: two places along the neck and two chord shapes, at the frame's two
        // groove steps
        // (the wilder loop's layers are 16 steps: not under a song's own loop, whatever its length)
        bool alt_ok = m->layer[1] && !m->mats_own;
        const float * LA = m->layer[d->alt_a && alt_ok ? 1 : 0], * LB = m->layer[d->alt_b && alt_ok ? 1 : 0];
        float fp = hd->fret < 0 ? 0 : hd->fret > m->lp - 1 ? (float)(m->lp - 1) : hd->fret;
        int p0 = (int)fp, p1 = p0 + 1 < m->lp ? p0 + 1 : p0;
        float wp = fp - (float)p0, wc = hd->wc < 0 ? 0 : hd->wc > 1 ? 1 : hd->wc;
        // with the fingers' own poses the layers carry the arm only: their one hand shape
        int ch0 = m->nfing ? 0 : hd->ca % m->lc, ch1 = m->nfing ? 0 : hd->cb % m->lc, ga = hd->ga % m->lg, gb = hd->gb % m->lg;
        {
            int steps = band3d_steps(m);
            if (steps != m->lg && hd->ga >= 0) {      // the layers' 16 steps under a loop of more
                ga = hd->ga * m->lg / steps % m->lg;
                gb = hd->gb * m->lg / steps % m->lg;
            }
        }
        // in a World Tour moment the frame is the capture's (its wb the moment's weight, or 0): the groove's own share
        // of gb, or the fret arm hopped from step to step, 48 a bar (the user's "the guitarist arm wiggles weird")
        float lwa = wa, lwb = wb;
        if (hd->own_w) {
            lwb = hd->wg < 0 ? 0 : hd->wg > 1 ? 1 : hd->wg;
            lwa = 1 - lwb;
        }
        size_t stride = (size_t)m->lbones * 12;
        const float * src[8];
        float w8[8];
        for (int i = 0; i < 8; i++) {
            int g = i & 4 ? gb : ga, p = i & 2 ? p1 : p0, c = i & 1 ? ch1 : ch0;
            src[i] = (i & 4 ? LB : LA) + (((size_t)g * m->lp + p) * m->lc + c) * stride;
            w8[i] = (i & 4 ? lwb : lwa) * (i & 2 ? wp : 1 - wp) * (i & 1 ? wc : 1 - wc);
        }
        for (int l = 0; l < m->lbones; l++) {
            float * o = LS[m->lbone[l]];
            for (int k = 0; k < 12; k++) {
                float v = 0;
                for (int i = 0; i < 8; i++)
                    v += src[i][l * 12 + k] * w8[i];
                o[k] = v;
            }
            layered[m->lbone[l]] = 1;
        }
        // the layers were posed with the guitar where the groove step's middle strum has it; the frame shown (another
        // strum, a blend, the song's own loop) has it elsewhere: the arm carried with the guitar, so the hand stays on
        // the neck (it hung beside it, the fingers off the board)
        int gbn = m->nbones == 128 ? 112 : -1;      // (World Tour's skeleton: bone_guitar_body)
        if (gbn >= 0 && !layered[gbn]) {
            const float * RA = frame_mats(m, d, d->alt_a, ga * 3 + 1) + gbn * 12, * RB = frame_mats(m, d, d->alt_b, gb * 3 + 1) + gbn * 12;
            // R must be interpolated exactly as C is: with the groove on a Catmull-Rom curve but R left linear, D was
            // the difference between two interpolations of the same bone, not the strum's own offset. It swung the
            // fret hand about at every groove step (the "hands masturbating the neck"), and it was never the chart
            const float * RP = RA, * RN = RB;
            if (d->fa == ga * 3 + 1 && d->fb == gb * 3 + 1) {
                RP = frame_mats(m, d, d->alt_a, d->fp) + gbn * 12;
                RN = frame_mats(m, d, d->alt_b, d->fn) + gbn * 12;
            }
            float R[12], C[12];
            for (int k = 0; k < 12; k++) {
                R[k] = hd->own_w ? RA[k] * lwa + RB[k] * lwb : RP[k] * c0 + RA[k] * ca + RB[k] * cb + RN[k] * c3;
                C[k] = BODY(gbn, k);
            }
            if (w2 > 0) {
                for (int k = 0; k < 12; k++)
                    C[k] = C[k] * (1 - w2) + BODY2(gbn, k) * w2;
            }
            // D = C R^-1 (R's 3x3 inverted in full: a blend isn't quite a rotation)
            float a0 = R[0], a1 = R[1], a2 = R[2], b0 = R[4], b1 = R[5], b2 = R[6], c0 = R[8], c1 = R[9], c2 = R[10];
            float det = a0 * (b1 * c2 - b2 * c1) - a1 * (b0 * c2 - b2 * c0) + a2 * (b0 * c1 - b1 * c0);
            if (fabsf(det) > 1e-6f) {
                float id = 1 / det, I[9] = {(b1 * c2 - b2 * c1) * id, (a2 * c1 - a1 * c2) * id, (a1 * b2 - a2 * b1) * id,
                                             (b2 * c0 - b0 * c2) * id, (a0 * c2 - a2 * c0) * id, (a2 * b0 - a0 * b2) * id,
                                             (b0 * c1 - b1 * c0) * id, (a1 * c0 - a0 * c1) * id, (a0 * b1 - a1 * b0) * id};
                float D[12];
                for (int r = 0; r < 3; r++) {
                    for (int c = 0; c < 3; c++)
                        D[r * 4 + c] = C[r * 4] * I[c] + C[r * 4 + 1] * I[3 + c] + C[r * 4 + 2] * I[6 + c];
                    D[r * 4 + 3] = C[r * 4 + 3] - (D[r * 4] * R[3] + D[r * 4 + 1] * R[7] + D[r * 4 + 2] * R[11]);
                }
                if (hd->own_w && !getenv_keepfret())
                    layer_keep = carry_keep(D);     // (in a move: its own arms when it turns the guitar right away)
                for (int l = 0; l < m->lbones; l++) {
                    float * o = LS[m->lbone[l]], t[12];
                    memcpy(t, o, sizeof(t));
                    for (int r = 0; r < 3; r++) {
                        for (int c = 0; c < 4; c++)
                            o[r * 4 + c] = D[r * 4] * t[c] + D[r * 4 + 1] * t[4 + c] + D[r * 4 + 2] * t[8 + c];
                        o[r * 4 + 3] += D[r * 4 + 3];
                    }
                }
            }
        }
        // The hand to its place on the neck for the fret it's at. The layers were baked a groove step at a time and
        // put the hand up to 9 cm apart along the neck for the same fret from step to step: carried with the guitar,
        // the hand jumped there and back on every strum ("their fret hands ... just slide randomly"). Its place is
        // the mean over the steps, the arm reaching for it (arm_attach, below)
        static int noslide = -1;
#ifndef __vita__
        if (noslide < 0)
            noslide = getenv("GHV_FRETSLIDE") != NULL;     // tests: the hand where each step's layer puts it
#else
        noslide = 0;
#endif
        if (!m->arm_ok && m->nbones == 128)
            arm_joints(m);
        if (!noslide && gbn >= 0 && !layered[gbn] && layered[ARM_PALM] && m->arm_ok > 0 && m->lp <= 16) {
            int al = d->alt_a && alt_ok ? 1 : 0, lpalm = -1;
            for (int l = 0; l < m->lbones; l++)
                if (m->lbone[l] == ARM_PALM)
                    lpalm = l;
            if (lpalm >= 0 && (m->fret_at_lg[al] != m->lg || m->fret_at_lp[al] != m->lp)) {
                const float * L = m->layer[al];
                for (int p = 0; p < m->lp; p++) {
                    double acc[3] = {0, 0, 0};
                    int cnt = 0;
                    for (int g = 0; g < m->lg; g++) {
                        const float * Pm = L + (((size_t)g * m->lp + p) * m->lc) * stride + (size_t)lpalm * 12;
                        float wpt[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                        xf(Pm, m->arm_j[2], wpt);
                        P[3] = wpt[0], P[7] = wpt[1], P[11] = wpt[2];
                        if (rel34(frame_mats(m, d, al, g * 3 + 1) + gbn * 12, P, q)) {
                            acc[0] += q[3], acc[1] += q[7], acc[2] += q[11];
                            cnt++;
                        }
                    }
                    for (int c = 0; c < 3; c++)
                        m->fret_at[al][p][c] = cnt ? (float)(acc[c] / cnt) : 0;
                }
                m->fret_at_lg[al] = m->lg;
                m->fret_at_lp[al] = m->lp;
#ifndef __vita__
                if (getenv("GHV_FRETHAND"))         // tests: where the layers have the hand on the neck, and how it lies there, place by place
                    for (int p = 0; p < m->lp; p++) {
                        float q[12], r_[4][3];
                        if (!m->dig_ok)
                            fret_joints(m);
                        if (!m->neck_ok)
                            neck_measure(m);
                        if (!rel34(frame_mats(m, d, al, 1) + gbn * 12, L + ((size_t)p * m->lc) * stride + (size_t)lpalm * 12, q))
                            continue;
                        for (int f = 0; f < 4; f++)
                            xf(q, m->dig_j[f][0], r_[f]);
                        fprintf(stderr, "fretat %s alt%d place %d: wrist %.1f %.1f %.1f cm;", m->name, al, p, m->fret_at[al][p][0] * 100, m->fret_at[al][p][1] * 100, -m->fret_at[al][p][2] * 100);
                        for (int f = 0; f < 4; f++)
                            fprintf(stderr, " %.1f/%.1f/%.1f", r_[f][0] * 100, (r_[f][1] - neck_at(m, NECK_MID, r_[f][0])) * 100, (-r_[f][2] - neck_at(m, NECK_FACE, r_[f][0])) * 100);
                        fprintf(stderr, "\n");
                    }
#endif
            }
            if (lpalm >= 0 && m->fret_at_lg[al] == m->lg) {
                float fp2 = hd->fret < 0 ? 0 : hd->fret > m->lp - 1 ? (float)(m->lp - 1) : hd->fret;
                int q0 = (int)fp2, q1 = q0 + 1 < m->lp ? q0 + 1 : q0;
                float wq = fp2 - (float)q0, tgt[3], Cg[12], now[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                for (int c = 0; c < 3; c++)
                    tgt[c] = m->fret_at[al][q0][c] * (1 - wq) + m->fret_at[al][q1][c] * wq;
                m->fret_want = tgt[0], m->fret_keep = layer_keep;
                for (int k = 0; k < 12; k++)
                    Cg[k] = w2 > 0 ? BODY(gbn, k) * (1 - w2) + BODY2(gbn, k) * w2 : BODY(gbn, k);
                xf(LS[ARM_PALM], m->arm_j[2], now);
                P[3] = now[0], P[7] = now[1], P[11] = now[2];
                if (rel34(Cg, P, q)) {
                    float dl[3] = {tgt[0] - q[3], tgt[1] - q[7], tgt[2] - q[11]};
                    float len = sqrtf(dl[0] * dl[0] + dl[1] * dl[1] + dl[2] * dl[2]);
#ifndef __vita__
                    if (getenv("GHV_FRETHAND"))
                        fprintf(stderr, "fslide %s t%.3f fret %.2f ga %d gb %d fix %.3f\n", m->name, d->stamp, hd->fret, hd->ga, hd->gb, len);
#endif
                    if (len > 0.15f)
                        for (int c = 0; c < 3; c++)
                            dl[c] *= 0.15f / len;
                    float dw[3];
                    for (int r = 0; r < 3; r++)
                        dw[r] = Cg[r * 4] * dl[0] + Cg[r * 4 + 1] * dl[1] + Cg[r * 4 + 2] * dl[2];
                    for (int l = 0; l < m->lbones; l++) {
                        int b = m->lbone[l];
                        if (b == ARM_PALM || (b >= 33 && b <= 62)) {
                            LS[b][3] += dw[0], LS[b][7] += dw[1], LS[b][11] += dw[2];
                        }
                    }
                }
            }
        }
        // The fingers on the board. The bake pressed them onto it where it put the palm; the palm as it ends up here
        // (the arm's reach, a move turning the guitar) left them in front of the neck, behind it or under it - hovering
        // ("the hands are still fucked"). The fingers the chord asks for, hung on the palm as they will be (below), are
        // measured against the fretboard's face and width, and the hand moved so the deepest finger is on the strings
        // and the fingers over the board
        static int nofingfit = -1;
#ifndef __vita__
        if (nofingfit < 0)
            nofingfit = getenv("GHV_NOFINGFIT") != NULL;     // tests: the hand where the layers put it
#else
        nofingfit = 0;
#endif
        if (!nofingfit && gbn >= 0 && !layered[gbn] && layered[m->palm] && m->nfing == 15 && m->fing_pose && !fret_fits(m)) {
            if (!m->gtr_ok)
                gtr_geom(m);
            if (m->gtr_ok > 0) {
                float Cg[12];
                for (int k = 0; k < 12; k++)
                    Cg[k] = w2 > 0 ? BODY(gbn, k) * (1 - w2) + BODY2(gbn, k) * w2 : BODY(gbn, k);
                const float * Ca = m->fing_pose + (size_t)(hd->ca & 15) * m->nfing * 12, * Cb = m->fing_pose + (size_t)(hd->cb & 15) * m->nfing * 12;
                float wcf = hd->wc < 0 ? 0 : hd->wc > 1 ? 1 : hd->wc, tn[5], tw[5];
                int ok5 = 1;
                for (int f = 0; f < 5 && ok5; f++) {
                    int i = f * 3 + 2;
                    float Cf[12], T[12], tip[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                    for (int k = 0; k < 12; k++)
                        Cf[k] = Ca[i * 12 + k] * (1 - wcf) + Cb[i * 12 + k] * wcf;
                    mat_mul34(LS[m->palm], Cf, T);
                    xf(T, m->bcen[m->fing[i]], tip);
                    P[3] = tip[0], P[7] = tip[1], P[11] = tip[2];
                    if (!rel34(Cg, P, q)) {
                        ok5 = 0;
                        break;
                    }
                    float d3_[3] = {q[3] - m->gtr_c[0], q[7] - m->gtr_c[1], q[11] - m->gtr_c[2]};
                    tn[f] = d3_[0] * m->gtr_n[0] + d3_[1] * m->gtr_n[1] + d3_[2] * m->gtr_n[2];
                    tw[f] = d3_[0] * m->gtr_w[0] + d3_[1] * m->gtr_w[1] + d3_[2] * m->gtr_w[2];
                }
                if (ok5) {
                    // the thumb: the tip furthest behind; of the other four the deepest presses
                    int th = 0;
                    for (int f = 1; f < 5; f++)
                        if (tn[f] < tn[th])
                            th = f;
                    float deep = 1e9f, wsum = 0;
                    for (int f = 0; f < 5; f++)
                        if (f != th) {
                            deep = fminf(deep, tn[f]);
                            wsum += tw[f];
                        }
                    float wmean = wsum / 4, dn = (m->board_n + 0.008f) - deep, dw = 0;
                    if (wmean < m->board_wlo + 0.006f)
                        dw = m->board_wlo + 0.006f - wmean;
                    else if (wmean > m->board_whi - 0.006f)
                        dw = m->board_whi - 0.006f - wmean;
                    // (more than 3 cm off the board is the neck misread - a bass's, a shape the axes don't fit -
                    // not a hand to move: left as it is)
                    if (fabsf(dn) > 0.03f || fabsf(dw) > 0.03f)
                        dn = dw = 0;
#ifndef __vita__
                    if (getenv("GHV_FINGLOG"))
                        fprintf(stderr, "fingfit %s t%.3f deep %.4f board %.4f dn %.4f wmean %.4f (%.4f..%.4f) dw %.4f thumb %d\n", m->name,
                                d->stamp, deep, m->board_n, dn, wmean, m->board_wlo, m->board_whi, dw, th);
#endif
                    float dl[3], dwld[3];
                    for (int c = 0; c < 3; c++)
                        dl[c] = m->gtr_n[c] * dn + m->gtr_w[c] * dw;
                    for (int r = 0; r < 3; r++)
                        dwld[r] = Cg[r * 4] * dl[0] + Cg[r * 4 + 1] * dl[1] + Cg[r * 4 + 2] * dl[2];
                    for (int l = 0; l < m->lbones; l++) {
                        int b = m->lbone[l];
                        if (b == m->palm || (b >= 33 && b <= 62))
                            LS[b][3] += dwld[0], LS[b][7] += dwld[1], LS[b][11] += dwld[2];
                    }
                }
            }
        }
        static int noattach = -1;
#ifndef __vita__
        if (noattach < 0)
            noattach = getenv("GHV_NOARMATTACH") != NULL;     // tests: the arm where the layers put it, off the shoulder
#else
        noattach = 0;
#endif
        if (m->nbones == 128 && !noattach && layered[ARM_BICEP] && layered[ARM_FOREARM] && layered[ARM_PALM]) {
            float bi[12];
            for (int k = 0; k < 12; k++) {
                bi[k] = BODY(ARM_BICEP, k);
                if (w2 > 0)
                    bi[k] = bi[k] * (1 - w2) + BODY2(ARM_BICEP, k) * w2;
            }
            // in a moment, the elbow out the way the capture's own is (as the strum arm's): the layers' elbow, carried
            // onto the capture's shoulder, could lie near the shoulder-to-hand line and flick side to side
            float fo[12], ch[12];
            for (int k = 0; k < 12; k++) {
                fo[k] = BODY(ARM_FOREARM, k);
                ch[k] = BODY(4, k);
                if (w2 > 0) {
                    fo[k] = fo[k] * (1 - w2) + BODY2(ARM_FOREARM, k) * w2;
                    ch[k] = ch[k] * (1 - w2) + BODY2(4, k) * w2;
                }
            }
            static int fretpole = -1;
#ifndef __vita__
            if (fretpole < 0)
                fretpole = getenv("GHV_LAYERPOLE") == NULL;
#else
            fretpole = 1;
#endif
#ifndef __vita__
            if (getenv("GHV_FRETSTAGE") && gbn >= 0) {
                float Cg[12], w0[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                for (int k = 0; k < 12; k++)
                    Cg[k] = w2 > 0 ? BODY(gbn, k) * (1 - w2) + BODY2(gbn, k) * w2 : BODY(gbn, k);
                if (!m->bcen_ok)
                    bcen_init(m);
                xf(LS[ARM_PALM], m->bcen[ARM_PALM], w0);
                P[3] = w0[0], P[7] = w0[1], P[11] = w0[2];
                if (rel34(Cg, P, q))
                    fprintf(stderr, "stage1 %s t%.3f %.3f %.3f %.3f\n", m->name, d->stamp, q[3], q[7], q[11]);
            }
#endif
            arm_attach(m, LS, bi, hd->own_w && fretpole ? fo : NULL, ch, d->stamp);
#ifndef __vita__
            if (getenv("GHV_FRETSTAGE") && gbn >= 0) {
                float Cg[12], w0[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                for (int k = 0; k < 12; k++)
                    Cg[k] = w2 > 0 ? BODY(gbn, k) * (1 - w2) + BODY2(gbn, k) * w2 : BODY(gbn, k);
                if (!m->bcen_ok)
                    bcen_init(m);
                xf(LS[ARM_PALM], m->bcen[ARM_PALM], w0);
                P[3] = w0[0], P[7] = w0[1], P[11] = w0[2];
                if (rel34(Cg, P, q))
                    fprintf(stderr, "stage2 %s t%.3f %.3f %.3f %.3f\n", m->name, d->stamp, q[3], q[7], q[11]);
            }
#endif
#ifndef __vita__
            if (getenv("GHV_ARMDBG") && m->arm_ok > 0) {
                float a_[3], b_[3];
                xf(LS[ARM_BICEP], m->arm_j[0], a_);
                xf(bi, m->arm_j[0], b_);
                fprintf(stderr, "armdbg %s %.4f %.4f %.4f | %.4f %.4f %.4f w2 %.2f\n", m->name, a_[0], a_[1], a_[2], b_[0], b_[1], b_[2], w2);
            }
#endif
        }
    }
#ifndef __vita__
    if (getenv("GHV_ARMLOG") && m->lbones > 0 && hd->ga >= 0) {     // tests: how far each layered bone sits from the body's own
        fprintf(stderr, "arm %s t%.3f", m->name, d->stamp);
        if (!m->arm_ok)
            arm_joints(m);
        if (m->arm_ok > 0) {
            float a_[3], b_[3], bb[12];
            for (int k = 0; k < 12; k++)
                bb[k] = w2 > 0 ? BODY(ARM_BICEP, k) * (1 - w2) + BODY2(ARM_BICEP, k) * w2 : BODY(ARM_BICEP, k);
            xf(LS[ARM_BICEP], m->arm_j[0], a_);
            xf(bb, m->arm_j[0], b_);
            fprintf(stderr, " gap%.3f", sqrtf((a_[0] - b_[0]) * (a_[0] - b_[0]) + (a_[1] - b_[1]) * (a_[1] - b_[1]) + (a_[2] - b_[2]) * (a_[2] - b_[2])));
        }
        fprintf(stderr, " short%.3f live%d\n", arm_short, d->fb == BAND3D_LIVE);
        arm_short = 0;
    }
#endif
    for (int b = 0; b < m->nbones; b++) {
        if (layered[b] && layer_keep >= 1)
            memcpy(M[b], LS[b], sizeof(M[b]));
        else if (layered[b]) {
            for (int k = 0; k < 12; k++) {
                float own = w2 > 0 ? BODY(b, k) * (1 - w2) + BODY2(b, k) * w2 : BODY(b, k);
                M[b][k] = own + (LS[b][k] - own) * layer_keep;
            }
        }
        else if (w2 > 0)
            for (int k = 0; k < 12; k++)
                M[b][k] = BODY(b, k) * (1 - w2) + BODY2(b, k) * w2;
        else
            for (int k = 0; k < 12; k++)
                M[b][k] = BODY(b, k);
    }
    if (turn != 0)
        turn_pose(m, M, turn * wb);
    // (the pose the mix is nearest: one as it was captured, no mix itself)
    const float * most = w2 >= 0.5f ? (cb >= 0.5f ? B2 : A2) : cb >= 0.5f ? B : A;
    unsquash(m, M, most);
#ifndef __vita__
    static int turnlog = -1;
    if (turnlog < 0)
        turnlog = getenv("GHV_TURNLOG") != NULL;
    if (turnlog && d->live)                 // tests: how far about the moment faces from the loop, and its share
        fprintf(stderr, "turn %s t%.3f turn %.3f wb %.2f w2 %.2f\n", m->name, d->stamp, turn, wb, w2);
#endif
    // the arm helpers' place on their arm bones as the clip has them (before any reach, lift or IK moves the arm):
    // put back on the moved arm after all posing (helpers_follow)
    float hrel[8][12];
    bool hrel_ok = false;
    if (m->nbones == 128 || d->sticks > 0) {
        hrel_ok = true;
        for (int i = 0; i < 8; i++) {
            int h = helper_pair[i][0], sb = helper_pair[i][1];
            if (!rel34(M[sb], M[h], hrel[i]))     // (the pose as built: its curves, its moment)
                hrel_ok = false;
        }
    }
    if (d->strum.w > 0 && m->nbones == 128 && m->mats) {
        static int nostrum = -1;
#ifndef __vita__
        if (nostrum < 0)
            nostrum = getenv("GHV_NOSTRUMARM") != NULL;     // tests: the moment's own strumming
#else
        nostrum = 0;
#endif
        if (!nostrum)
            strum_arm(m, d, M);
    }
    {
        static int nogrip = -1;
#ifndef __vita__
        if (nogrip < 0)
            nogrip = getenv("GHV_NOGRIP") != NULL;      // tests: a moment's pick hand as its capture has it (flat)
#else
        nogrip = 0;
#endif
        if (!nogrip)
            strum_grip(m, d, M);
        static int nohold = -1;
#ifndef __vita__
        if (nohold < 0)
            nohold = getenv("GHV_NOHOLD") != NULL;      // tests: the pick hand as it was
#else
        nohold = 0;
#endif
        if (!nogrip && !nohold)
            pick_hold(m, d, M);
        pick_spot(m, d, M);
    }
#ifndef __vita__
    {
        // tests: where the pick hand is on the guitar (GHV_PICKLOG: along its length, 0 the tail end, 1 the headstock;
        // out in front of the face; across)
        static int pl = -1;
        if (pl < 0)
            pl = getenv("GHV_PICKLOG") != NULL;
        if (pl && m->nbones == 128 && strstr(m->name, "guitarist")) {
            if (!m->gtr_ok)
                gtr_geom(m);
            if (m->gtr_ok > 0) {
                float sp[3], P[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, q[12];
                xf(M[14], m->bcen[14], sp);
                P[3] = sp[0], P[7] = sp[1], P[11] = sp[2];
                if (rel34(M[GUITAR_BODY], P, q)) {
                    float dd[3] = {q[3] - m->gtr_c[0], q[7] - m->gtr_c[1], q[11] - m->gtr_c[2]};
                    float tu = dd[0] * m->gtr_u[0] + dd[1] * m->gtr_u[1] + dd[2] * m->gtr_u[2];
                    fprintf(stderr, "pick %s t%.3f along %.3f (%.3f..%.3f) frac %.3f front %.3f across %.3f\n", m->name, d->stamp, tu,
                            m->gtr_t0, m->gtr_t1, (tu - m->gtr_t0) / (m->gtr_t1 - m->gtr_t0),
                            dd[0] * m->gtr_n[0] + dd[1] * m->gtr_n[1] + dd[2] * m->gtr_n[2],
                            dd[0] * m->gtr_w[0] + dd[1] * m->gtr_w[1] + dd[2] * m->gtr_w[2]);
                }
            }
        }
    }
#endif
    if (m->nbones >= 128 && !getenv_hairswing()) {
        // World Tour's hair (95-103) carried by the head as it was modelled: the animations pose those chains wrong
        // (another performer's, or none at all), and the strands' tips broke off into red shards round the jaw
        for (int b = 95; b <= 103; b++)
            memcpy(M[b], M[6], sizeof(M[b]));
    }
#undef BODY
#undef BODY2

    // what the singer's hands hold as the move has them: how far each is from the stand and the mic, and where
    float grab0[2][2] = {{9, 9}, {9, 9}}, grab_h[2][3], grab_s[3], grab_m[3];
    bool grabs = m->nbones == 128 && m->stand_ok >= 0 && strstr(m->name, "vocal") && acc_ok(m, 122) && acc_ok(m, 124) && acc_ok(m, 125);
    if (grabs) {
        grab_ways(m, M, grab0);
        xf(M[10], m->bcen[10], grab_h[0]);
        xf(M[14], m->bcen[14], grab_h[1]);
        xf(M[124], m->bcen[124], grab_s);
        xf(M[125], m->bcen[125], grab_m);
    }
#ifndef __vita__
    static int grablog = -1, nograb = -1;
    if (grablog < 0)
        grablog = getenv("GHV_GRABLOG") != NULL, nograb = getenv("GHV_NOGRAB") != NULL;  // tests: grab_ways before and
    if (nograb)                                                                          // after; the hands left as before
        grabs = false;
#endif
    // The singer's mic stand (World Tour's bones 122 base, 123 pole, 124 clip; 125 the mic): its base held on one spot
    // and the singer placed against it as the capture has them. Each frame's body was pulled back over the mark by
    // its hips and the stand went with it - 25 m of sliding over the floor a song, the singer a third of a metre
    // from a mic left in the stand (the user: "the microphone stands still slides", "the biggest issue is the vocalist")
    if (d->mic_own)
        grabs = false;
    if (m->nbones >= 128 && m->mats && m->stand_ok >= 0 && !d->mic_own) {
        if (!m->stand_ok) {
            if (!m->bcen_ok)
                bcen_init(m);
            // (the singer's only: another's 122-125 are its own things, a guitar's or a costume's)
            m->stand_ok = strstr(m->name, "vocal") && acc_ok(m, 122) && acc_ok(m, 124) && acc_ok(m, 125) ? 1 : -1;
            if (m->stand_ok > 0)
                xf(m->mats + 122 * 12, m->bcen[122], m->stand_pin);
#ifndef __vita__
            if (getenv("GHV_STANDLOG"))
                fprintf(stderr, "standok %s %d\n", m->name, m->stand_ok);
#endif
        }
        static int standfree = -1;
#ifndef __vita__
        if (standfree < 0)
            standfree = getenv("GHV_STANDFREE") != NULL;      // tests: the stand carried with the hips, as before
#else
        standfree = 0;
#endif
        if (m->stand_ok > 0) {
            float mic[3], clip[3];
            xf(M[125], m->bcen[125], mic);
            xf(M[124], m->bcen[124], clip);
            float e = 0;
            for (int c = 0; c < 3; c++)
                e += (mic[c] - clip[c]) * (mic[c] - clip[c]);
            m->mic_in_stand = e < 0.12f * 0.12f;
        }
        static int standbody = -1;
#ifndef __vita__
        if (standbody < 0)
            standbody = getenv("GHV_STANDBODY") != NULL;      // tests: v957's whole body moved with the stand's pin
#else
        standbody = 0;
#endif
        if (m->stand_ok > 0 && !standfree && standbody) {
            float base[3];
            xf(M[122], m->bcen[122], base);
            float dx = m->stand_pin[0] - base[0], dz = m->stand_pin[2] - base[2];
            if (dx * dx + dz * dz < 4.0f * 4.0f)
                for (int b = 0; b < m->nbones; b++) {
                    M[b][3] += dx;
                    M[b][11] += dz;
                }
        } else if (m->stand_ok > 0 && !standfree) {
            // The stand stays where it stands; the singer is never pushed about to keep it there. v957 moved the whole
            // body by up to 4 m to hold the stand on its spot, and when a move carried the stand or walked away from
            // it, the singer slid across the stage (the user: "he just started sliding across the whole place").
            // Now: a stand lifted or held by the pole goes with them (and is set down where they leave it); otherwise
            // the stand alone is held on its spot, and the body moves toward it a step at most (35 cm, eased), so a
            // mic in the clip stays at the mouth without anyone gliding
            float base[3], clip[3], hnd[2][3];
            xf(M[122], m->bcen[122], base);
            xf(M[124], m->bcen[124], clip);
            xf(M[10], m->bcen[10], hnd[0]);
            xf(M[14], m->bcen[14], hnd[1]);
            bool held = base[1] - m->stand_pin[1] > 0.08f;          // (off the floor: lifted, swung)
            for (int h = 0; h < 2 && !held; h++) {
                // a hand on the pole (base to clip)
                float v[3] = {clip[0] - base[0], clip[1] - base[1], clip[2] - base[2]};
                float w[3] = {hnd[h][0] - base[0], hnd[h][1] - base[1], hnd[h][2] - base[2]};
                float vv = v[0] * v[0] + v[1] * v[1] + v[2] * v[2], t = vv > 1e-6f ? (w[0] * v[0] + w[1] * v[1] + w[2] * v[2]) / vv : 0;
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                float e[3] = {w[0] - v[0] * t, w[1] - v[1] * t, w[2] - v[2] * t};
                // (on the pole's middle, not by the clip: a hand at the mic in its clip is singing, not carrying -
                // counted, the stand went with him again, 16 m a song)
                held = t > 0.15f && t < 0.7f && e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < 0.08f * 0.08f;
            }
            // held a while, not brushed in passing: a third of a second on end
            m->stand_held = held ? m->stand_held + 1 : 0;
#ifndef __vita__
            if (getenv("GHV_STANDLOG"))
                fprintf(stderr, "standpin t%.3f held %d n %d lift %.3f base %.3f %.3f pin %.3f %.3f\n", d->stamp, held,
                        m->stand_held, base[1] - m->stand_pin[1], base[0], base[2], m->stand_pin[0], m->stand_pin[2]);
#endif
            if (held) {
                // carried: it goes with them (taken up over a third of a second, not snapped to the hand once sure),
                // and where it is when let go is its spot
                float k = base[1] - m->stand_pin[1] > 0.08f ? 1 : fminf(1, m->stand_held / 20.0f);
                k *= k;
                m->stand_pin[0] += (base[0] - m->stand_pin[0]) * k;
                m->stand_pin[2] += (base[2] - m->stand_pin[2]) * k;
            }
            else if (grabs && fminf(fminf(grab0[0][0], grab0[1][0]), m->mic_in_stand ? fminf(grab0[0][1], grab0[1][1]) : 9) < 0.08f) {
                // a hand on it higher up: it stays, but past an arm's stretch it is drawn along with them, slowly
                float dx = base[0] - m->stand_pin[0], dz = base[2] - m->stand_pin[2], l = sqrtf(dx * dx + dz * dz);
                if (l > 0.42f) {
                    float k = (l - 0.42f) / l * 0.12f;
                    m->stand_pin[0] += dx * k, m->stand_pin[2] += dz * k;
                }
            }
            {
                float dx = m->stand_pin[0] - base[0], dz = m->stand_pin[2] - base[2], l = sqrtf(dx * dx + dz * dz);
                float bk = l > 1e-4f ? 0.35f * tanhf(l / 0.35f) / l : 1;     // (the body's share: a step at most)
                bool mic_held = !m->mic_in_stand;
                for (int b = 0; b < m->nbones; b++) {
                    bool stand = b >= 122 && b <= 124 + (mic_held ? 0 : 1);
                    float k = stand ? 1 : bk;
                    M[b][3] += dx * k;
                    M[b][11] += dz * k;
                }
            }
        }
    }

    {
        static int nomic = -1;
#ifndef __vita__
        if (nomic < 0)
            nomic = getenv("GHV_NOMICUP") != NULL;     // tests: the mic where the capture holds it
#else
        nomic = 0;
#endif
#ifndef __vita__
        if (getenv("GHV_MICLOG") && m->nbones >= 128 && strstr(m->name, "vocal"))
            fprintf(stderr, "micw %s t%.3f w %.2f mouth %.2f\n", m->name, d->stamp, d->mic_up, d->mouth);
#endif
        // The mic in the hand as the loop holds it. World Tour's moves were captured with the mic held their own way:
        // in them it slid out of the hand (8-12 cm off it) and turned its head off the mouth (half the time 46 degrees,
        // up to 96: held upside down or out sideways). Their hands are kept; the mic goes back into the hand's grip
        static int nogrip = -1;
#ifndef __vita__
        if (nogrip < 0)
            nogrip = getenv("GHV_MICOWN") != NULL;      // tests: the mic where each move has it
#else
        nogrip = 0;
#endif
        if (!nogrip && !d->mic_own && m->nbones >= 128 && strstr(m->name, "vocal") && m->mats && m->nframes > 0) {
            if (!m->bcen_ok)
                bcen_init(m);
            if (!m->mic_grip_done) {
                m->mic_grip_done = 1;
                // from the loop's frames with the mic in that hand: the grip of the frame nearest the others (a median)
                for (int h = 0; h < 2; h++) {
                    int hb = h ? 14 : 10, cnt = 0;
                    static float rels[256][12];
                    for (int f = 0; f < m->nframes && cnt < 256; f++) {
                        const float * F = m->mats + (size_t)f * m->nbones * 12;
                        float mc[3], hc[3];
                        xf(F + 125 * 12, m->bcen[125], mc);
                        xf(F + hb * 12, m->bcen[hb], hc);
                        float dd2 = (mc[0] - hc[0]) * (mc[0] - hc[0]) + (mc[1] - hc[1]) * (mc[1] - hc[1]) + (mc[2] - hc[2]) * (mc[2] - hc[2]);
                        if (dd2 < 0.07f * 0.07f && rel34(F + hb * 12, F + 125 * 12, rels[cnt]))
                            cnt++;
                    }
                    if (cnt >= 4) {
                        int best = 0;
                        float bs = 1e9f;
                        for (int i = 0; i < cnt; i++) {
                            float sum = 0;
                            for (int k2 = 0; k2 < cnt; k2++)
                                for (int e = 0; e < 12; e++)
                                    sum += fabsf(rels[i][e] - rels[k2][e]);
                            if (sum < bs)
                                bs = sum, best = i;
                        }
                        memcpy(m->mic_grip[h], rels[best], sizeof(m->mic_grip[h]));
                        m->mic_grip_ok |= 1 << h;
                    }
                }
#ifndef __vita__
                if (getenv("GHV_MICLOG"))
                    fprintf(stderr, "micgrip %s hands %d\n", m->name, m->mic_grip_ok);
#endif
            }
            if (m->mic_grip_ok) {
                float mc[3], hc[2][3], dh[2] = {1e9f, 1e9f};
                xf(M[125], m->bcen[125], mc);
                for (int h = 0; h < 2; h++) {
                    int hb = h ? 14 : 10;
                    xf(M[hb], m->bcen[hb], hc[h]);
                    dh[h] = sqrtf((mc[0] - hc[h][0]) * (mc[0] - hc[h][0]) + (mc[1] - hc[h][1]) * (mc[1] - hc[h][1]) +
                                  (mc[2] - hc[h][2]) * (mc[2] - hc[h][2]));
                }
                int h = dh[1] < dh[0] ? 1 : 0;
                float k = (0.16f - dh[h]) / 0.06f;      // (held at 10 cm or nearer; let go by 16)
                k = k < 0 ? 0 : k > 1 ? 1 : k;
                if ((m->mic_grip_ok & (1 << h)) && k > 0) {
                    float G[12];
                    mat_mul34(M[h ? 14 : 10], m->mic_grip[h], G);
                    for (int e = 0; e < 12; e++)
                        M[125][e] += (G[e] - M[125][e]) * k;
                }
            }
        }
        if (!nomic && d->mic_up > 0.01f) {
            if (!m->bcen_ok)
                bcen_init(m);
            mic_to_mouth(m, d, M);
            // and never out of the hand for it: lifted to the mouth where the hand didn't come along, it hung in the
            // air 13 to 30 cm off it (Ozzy in Aggro, Are You Gonna Go My Way - the user: "singer mic floating out of
            // his hands"). Past 7 cm from the hand that has it, back into that hand's grip (on the stand - far from
            // both hands - it's left alone)
            if (!nomic && d->mic_up <= 0.01f && m->mic_grip_ok && strstr(m->name, "vocal")) {
                float mc[3], hc[2][3], dh[2];
                xf(M[125], m->bcen[125], mc);
                for (int h = 0; h < 2; h++) {
                    xf(M[h ? 14 : 10], m->bcen[h ? 14 : 10], hc[h]);
                    dh[h] = sqrtf((mc[0] - hc[h][0]) * (mc[0] - hc[h][0]) + (mc[1] - hc[h][1]) * (mc[1] - hc[h][1]) +
                                  (mc[2] - hc[h][2]) * (mc[2] - hc[h][2]));
                }
                int h = dh[1] < dh[0] ? 1 : 0;
                float k = (dh[h] - 0.07f) / 0.04f;
                k = k < 0 ? 0 : k > 1 ? 1 : k;
                if ((m->mic_grip_ok & (1 << h)) && k > 0) {
                    float G[12];
                    mat_mul34(M[h ? 14 : 10], m->mic_grip[h], G);
                    for (int e = 0; e < 12; e++)
                        M[125][e] += (G[e] - M[125][e]) * k;
                }
            }
        }
        // A hand the move has on the stand or the mic, on it: the stand is held on its spot and the body comes only a
        // step its way, and the mic goes to the mouth, so the hand closed on the air beside them (505: five seconds of
        // it - the user: "the singer sometimes holds the air trying to hold the mic and stand"). The arm reaches for it
        if (grabs) {
            float st[3], mc[3];
            xf(M[124], m->bcen[124], st);
            xf(M[125], m->bcen[125], mc);
            for (int h = 0; h < 2; h++) {
                bool on_mic = !m->mic_in_stand && grab0[h][1] < grab0[h][0];
                float near = on_mic ? grab0[h][1] : fminf(grab0[h][0], m->mic_in_stand ? grab0[h][1] : 9);
                float w = (0.12f - near) / 0.05f, q[3], g[3], gl = 0;   // (on it at 7 cm from the palm's middle, off by 12)
                if (w <= 0)
                    continue;
                w = w > 1 ? 1 : w * w * (3 - 2 * w);
                xf(M[h ? 14 : 10], m->bcen[h ? 14 : 10], q);
                for (int c = 0; c < 3; c++)
                    g[c] = grab_h[h][c] + (on_mic ? mc[c] - grab_m[c] : st[c] - grab_s[c]) - q[c], gl += g[c] * g[c];
                gl = sqrtf(gl);
                // (the mic turned to the mouth moves the hand on it a little: that's no gap)
                float k = on_mic ? (gl - 0.05f) / 0.04f : gl / 0.02f;
                w *= k < 0 ? 0 : k > 1 ? 1 : k;
                if (gl < 0.004f || w <= 0)
                    continue;
                float dv[3] = {g[0] * w, g[1] * w, g[2] * w};
                static const float none[3] = {0, 1, 0};
                arm_carry(m, M, h, q, dv, none, 0, false, d->stamp, &m->grab_ease[h], true);
            }
        }
#ifndef __vita__
        if (grablog && m->nbones >= 128 && strstr(m->name, "vocal")) {
            float g1[2][2];
            grab_ways(m, M, g1);
            fprintf(stderr, "grab %s t%.3f stand %d mic_up %.2f L %.3f %.3f > %.3f %.3f R %.3f %.3f > %.3f %.3f\n", m->name, d->stamp,
                    m->mic_in_stand, d->mic_up, grab0[0][0], grab0[0][1], g1[0][0], g1[0][1], grab0[1][0], grab0[1][1], g1[1][0], g1[1][1]);
        }
        if (getenv("GHV_MICREL") && m->nbones >= 128 && strstr(m->name, "vocal")) {
            // tests: the mic against each hand - its turn off the hand's and its distance (held: both steady)
            if (!m->bcen_ok)
                bcen_init(m);
            float mc[3], h0[3], h1[3];
            xf(M[125], m->bcen[125], mc);
            xf(M[10], m->bcen[10], h0);
            xf(M[14], m->bcen[14], h1);
            float d0 = sqrtf((mc[0] - h0[0]) * (mc[0] - h0[0]) + (mc[1] - h0[1]) * (mc[1] - h0[1]) + (mc[2] - h0[2]) * (mc[2] - h0[2]));
            float d1 = sqrtf((mc[0] - h1[0]) * (mc[0] - h1[0]) + (mc[1] - h1[1]) * (mc[1] - h1[1]) + (mc[2] - h1[2]) * (mc[2] - h1[2]));
            float pointing = -1;
            if (m->mic_ends) {
                int jb = m->njaw && m->jaw >= 0 && m->jaw < 128 ? m->jaw : 6;
                float hd[3], tl[3], mo[3];
                xf(M[125], m->mic_head, hd);
                xf(M[125], m->mic_tail, tl);
                xf(M[jb], m->bcen[jb], mo);
                float a[3] = {hd[0] - tl[0], hd[1] - tl[1], hd[2] - tl[2]}, b[3] = {mo[0] - mc[0], mo[1] - mc[1], mo[2] - mc[2]};
                float al = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) + 1e-9f, bl = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]) + 1e-9f;
                pointing = acosf(fmaxf(-1, fminf(1, (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (al * bl)))) * 57.3f;
            }
            fprintf(stderr, "micrel %s t%.3f fa%d L %.3f %.0f R %.3f %.0f head_to_mouth %.0f\n", m->name, d->stamp, d->fa, d0,
                    rot_between(M[10], M[125]), d1, rot_between(M[14], M[125]), pointing);
        }
#endif
    }
#ifndef __vita__
    if (getenv("GHV_TRACK") && m->lbones && m->nbones == 128)
    {
        int hb_ = m->anchor_bone[0];
        const float * q = m->anchor_at[0], * R = M[hb_];
        fprintf(stderr, "track %s %.4f %.4f %.4f\n", m->name, R[0] * q[0] + R[1] * q[1] + R[2] * q[2] + R[3],
                R[4] * q[0] + R[5] * q[1] + R[6] * q[2] + R[7], R[8] * q[0] + R[9] * q[1] + R[10] * q[2] + R[11]);
    }
#endif
    if (m->nfing && m->lbones > 0 && (hd->ga >= 0 || hd->fingers) && !nolayer) {
        // the fingers the notes ask for, hung on the palm where the layers put it: two sets of them, blended. In a
        // World Tour moment (a solo) too, on the palm where the moment has it: its captures don't move the fingers
        // (World Tour lays them on as it plays), and left straight the fret hand lay flat on the neck (the user: "on
        // solos when the hand is at the bottom of the fret board it goes flat")
        const float * P = M[m->palm];
        const float * Ca = m->fing_pose + (size_t)(hd->ca & 15) * m->nfing * 12, * Cb = m->fing_pose + (size_t)(hd->cb & 15) * m->nfing * 12;
        float wc = hd->wc < 0 ? 0 : hd->wc > 1 ? 1 : hd->wc;
        for (int i = 0; i < m->nfing; i++) {
            float C[12], * o = M[m->fing[i]];
            for (int k = 0; k < 12; k++)
                C[k] = Ca[i * 12 + k] * (1 - wc) + Cb[i * 12 + k] * wc;
            for (int r = 0; r < 3; r++) {
                for (int k = 0; k < 4; k++)
                    o[r * 4 + k] = P[r * 4] * C[k] + P[r * 4 + 1] * C[4 + k] + P[r * 4 + 2] * C[8 + k];
                o[r * 4 + 3] += P[r * 4 + 3];
            }
        }
    }
    // The face as the model's own, on the head. The clips' face bones (63-92) were posed for World Tour's default face,
    // which its runtime reshapes per character from sliders the import doesn't read: on a face made otherwise they put
    // the skin 8-10 cm off where the head carries it - Aaron's cheek pulled out toward his ear, the chin dented. Our own
    // face movement (the jaw singing, the blinks) goes on after, from this rest
    if (m->nbones >= 128 && m->nhead) {
        static int faceown = -1;
#ifndef __vita__
        if (faceown < 0)
            faceown = getenv("GHV_FACEOWN") != NULL;     // tests: the clips' face bones, as before
#else
        faceown = 0;
#endif
        static int plain = -1;
#ifndef __vita__
        if (plain < 0)
            plain = getenv("GHV_FACEPLAIN") != NULL;     // tests: every face as its head was modelled, as before
#else
        plain = 0;
#endif
        if (!faceown && m->face_own && !plain)
            for (int b = 0; b < FACE_N; b++)
                mat_mul34(M[m->head], m->face_own[b], M[FACE_LO + b]);
        else if (!faceown)
            for (int b = 63; b <= 92; b++)
                memcpy(M[b], M[m->head], sizeof(M[b]));
    }
#ifndef __vita__
    static float held[4] = {-2};            // tests: GHV_MOUTH="open smile strain brow", every face held like that
    if (held[0] < -1) {
        held[0] = -1;
        if (getenv("GHV_MOUTH"))
            sscanf(getenv("GHV_MOUTH"), "%f %f %f %f", &held[0], &held[1], &held[2], &held[3]);
    }
    Band3DDraw held_d;
    if (held[0] >= 0)
        held_d = *d, held_d.mouth = held[0], held_d.smile = held[1], held_d.strain = held[2], held_d.brow = held[3], d = &held_d;
#endif
    if (m->njaw && d->mouth > 0.01f)       // the mouth open by d->mouth: the jaw turned about its joint
        turn_bones(M, m->jaw, m->jaw_at, m->jaw_bones, m->njaw, d->mouth * 0.32f);
    for (int i = 0; i < m->nlid && d->blink > 0.01f && m->nhead; i++)   // a blink: each upper lid down over its eye
        turn_bones(M, m->head, m->lid_at[i], &m->lid_bone[i], 1, d->blink * m->lid_shut[i]);
    face_set(m, d, M);
    if (m->nhead && fabsf(d->nod) > 1e-4f)  // the head nodding to the music (the jaw, the hair and hats with it)
        turn_bones(M, m->head, m->head_at, m->head_bones, m->nhead, d->nod);
    if (m->nhead && (fabsf(d->headyaw) > 1e-4f || fabsf(d->headroll) > 1e-4f)) {
        // the head turning and tilting as it would through a performance, about the world's up and the audience's way,
        // taken into the head's own axes (turn_bones works there). The whole head goes (face, hair, hats: head_bones)
        const float * R = M[m->head];
        static const float wup[3] = {0, 1, 0}, wfw[3] = {0, 0, 1};
        float at[6];
        memcpy(at, m->head_at, sizeof(at));
        for (int k = 0; k < 3; k++)
            at[3 + k] = R[k] * wup[0] + R[4 + k] * wup[1] + R[8 + k] * wup[2];
        turn_bones(M, m->head, at, m->head_bones, m->nhead, d->headyaw);
        if (fabsf(d->headroll) > 1e-4f) {
            const float * R2 = M[m->head];
            for (int k = 0; k < 3; k++)
                at[3 + k] = R2[k] * wfw[0] + R2[4 + k] * wfw[1] + R2[8 + k] * wfw[2];
            turn_bones(M, m->head, at, m->head_bones, m->nhead, d->headroll);
        }
    }
    look_to(m, d, M);
    if (m->anchor_bone[2] >= 0 && (fabsf(d->body_yaw) > 1e-4f || fabsf(d->body_roll) > 1e-4f || fabsf(d->body_bob) > 1e-4f)) {
        // their weight coming off one leg and onto the other, and the knees giving on the beat: the clip is a four-bar
        // loop, and this is the part of the performance that is never the same twice
        const float * R = M[m->anchor_bone[2]], * a = m->anchor_at[2];
        float p[3];
        for (int r = 0; r < 3; r++)
            p[r] = R[r * 4] * a[0] + R[r * 4 + 1] * a[1] + R[r * 4 + 2] * a[2] + R[r * 4 + 3];
        upper_life(M, m->nbones, m->still, p, d->body_yaw, d->body_roll, d->body_bob);
    }
    if (band3d_eases() && (m->ine || (m->ine = calloc(1, sizeof(*m->ine))) != NULL)) {
        inertia(m, d, M, noturn != 0);
        unsquash(m, M, most);      // (what it eases with is a mix too)
        neck_most(m, M);
    } else {
        // eased: every bone half way to its new place each frame (about 30 ms behind: a strike still lands), and where
        // they stand on the floor much more slowly, so a loop that starts somewhere else is walked to, not jumped to
        double gap = d->stamp - m->prev_t;
        static int headsnap = -1;
        static float HEAD_KEEP = 0.75f;
#ifndef __vita__
        if (getenv("GHV_HEADKEEP"))
            HEAD_KEEP = (float)atof(getenv("GHV_HEADKEEP"));
#endif
#ifndef __vita__
        if (headsnap < 0)
            headsnap = getenv("GHV_HEADEASE") == NULL;      // off: the head turned apart from the neck twisted it
                                                            // (the user: "the neck is fucked"); GHV_HEADEASE tests it
#else
        headsnap = 1;
#endif
        int pb = m->anchor_bone[2];
        float pt[3] = {M[pb][3], M[pb][7], M[pb][11]};
        if (m->have_prev && gap >= 0 && gap < 0.2) {
            float steps = (float)(gap * 60);
            steps = steps < 0.5f ? 0.5f : steps > 4 ? 4 : steps;
            // where they stand, first: a step across the floor (over 12 cm, under a cut's 1.5 m) is walked, not
            // jumped: the whole pose carried to where they've got to
            float fx = pt[0] - m->root_s[0], fz = pt[2] - m->root_s[2], fd = fx * fx + fz * fz;
            if (fd > 1.5f * 1.5f)
                m->walking = false;                     // a cut: straight there
            else if (fd > 0.12f * 0.12f)
                m->walking = true;
            else if (fd < 0.01f * 0.01f)
                m->walking = false;                     // arrived
            if (m->walking) {
                float kr = 1 - powf(0.82f, steps);
                m->root_s[0] += fx * kr;
                m->root_s[2] += fz * kr;
                for (int bn = 0; bn < m->nbones; bn++) {
                    // props that belong to the stage (the singer's mic stand, the drummer's kit) must not be walked
                    // along with the hips: they stay where the bake put them
                    if (m->still[bn] || bn >= 128 || (m->stand_ok > 0 && bn >= 122 && bn <= (m->mic_in_stand ? 125 : 124)))
                        continue;
                    M[bn][3] += m->root_s[0] - pt[0];
                    M[bn][11] += m->root_s[2] - pt[2];
                }
            } else
                memcpy(m->root_s, pt, sizeof(pt));
            // then only a jump in the pose itself is eased: a loop changing, the mic coming up from another loop's pose.
            // Ordinary motion is followed exactly (eased every frame it went soft and late: the singer worse than
            // before). (Eased before the walk, as it was, the two fought: a loop that started a metre away threw them
            // half a metre the wrong way, then slid them back)
            float jump = 0;
            int jumped = 0;
            float allow = 0.06f * steps;                // a bone moves up to 6 cm a frame on its own
            for (int bn = 0; bn < m->nbones; bn++) {
                float dx = M[bn][3] - m->prev[bn][3], dy = M[bn][7] - m->prev[bn][7], dz = M[bn][11] - m->prev[bn][11];
                float dd = dx * dx + dy * dy + dz * dz;
                jump = dd > jump ? dd : jump;
                if (dd > allow * allow)
                    jumped++;
            }
            // a cut or a change of loop moves the whole figure; a fast strum or a drum stroke only its arm's dozen
            // bones. Easing everything for those dragged the body about at every note
            // a change of what they're playing (game.c's d->ease: another loop, a bar, another cymbal, a moment) is
            // eased even when only part of the body moves. A fast strike within one is NOT eased: it lands on the note
            // A teleport (the whole figure over 25 cm in a frame: a moment handing over to the next, a borrowed loop's
            // seam) eased over about a quarter second: at 0.55 it still snapped nearly half way in the first frame
            // (a metre's jump: 45 cm in a sixtieth of a second, the user's "cut in the middle and teleport")
            // (a jump: much more than the frame before moved; a spin or a run keeps moving as fast every frame, and
            // isn't eased - it would go soft)
            bool teleport = jump > 0.15f * 0.15f * steps * steps && jumped * 4 > m->nbones && jump > 9 * m->last_jump;
            m->last_jump = jump;
            {
                // and the body's core alone (the hips and the head - World Tour's bones 1 and 6): a seam in a
                // capture that throws the upper body 15-20 cm in a frame (a singer mid-moment, every band at the same
                // spot) moved too few of the skeleton's ~130 bones (the fingers, the hair, the face) to count above:
                // "the arms just start swinging", "the guys get thrown off"
                // (the hips and the head: the hands strike and strum that fast on their own, the drummer's all song)
                static const int core[2] = {1, 6};
                float cj = 0;
                for (int c = 0; c < 2 && d->footlock; c++) {
                    int bn = core[c];
                    if (bn >= m->nbones)
                        continue;
                    float dx = M[bn][3] - m->prev[bn][3], dy = M[bn][7] - m->prev[bn][7], dz = M[bn][11] - m->prev[bn][11];
                    float dd = dx * dx + dy * dy + dz * dz;
                    cj = dd > cj ? dd : cj;
                }
                float lim = 0.12f * steps;
                if (cj > lim * lim && cj > 4 * m->last_core && !d->ease)
                    teleport = true;
                m->last_core = cj;
            }
            static int noteleport = -1;
#ifndef __vita__
            if (noteleport < 0)
                noteleport = getenv("GHV_NOTELEPORTEASE") != NULL;
#else
            noteleport = 0;
#endif
            if (teleport && !noteleport)
                m->settle = 14;
            if ((jump > allow * allow && jumped * 3 > m->nbones) || d->ease || m->settle > 0) {
                float keep = d->ease && d->ease_keep > 0 ? d->ease_keep : 0.55f;
                if (m->settle > 0) {
                    keep = keep > 0.8f ? keep : 0.8f;
                    m->settle--;
                }
                float k = 1 - powf(keep, steps);
                // (and turned round, not flattened, when they face another way: facing_turn)
                float et = noturn ? 0 : facing_turn(m, m->prev[0], M[0], &m->turn_was[1]);
                bool turns = fabsf(et) > 0.35f;
                if (turns)
                    turn_pose(m, M, -et);
                for (int bn = 0; bn < m->nbones; bn++)
                    for (int q = 0; q < 12; q++)
                        M[bn][q] = m->prev[bn][q] + (M[bn][q] - m->prev[bn][q]) * k;
                if (turns)
                    turn_pose(m, M, et * k);
            }
#ifndef __vita__
            if (getenv("GHV_FLATLOG") && m->anchor_bone[2] >= 0) {      // tests: how flat the hips are (1 whole, 0 a sheet)
                const float * h = M[m->anchor_bone[2]];
                float vol = h[0] * (h[5] * h[10] - h[6] * h[9]) - h[1] * (h[4] * h[10] - h[6] * h[8]) + h[2] * (h[4] * h[9] - h[5] * h[8]);
                fprintf(stderr, "flat %s t%.3f %.3f turn %.2f wb %.2f\n", m->name, d->stamp, vol, turn, wb);
            }
            {
                // tests (GHV_POSEJERK=<name part>): how sharply that model's bones turn this frame - the mean of each bone's
                // second difference of place over the last three poses (metres); corners in the motion show as spikes
                static int jerk = -1;
                static const char * want;
                if (jerk < 0) {
                    want = getenv("GHV_POSEJERK");
                    jerk = want != NULL;
                }
                if (jerk && strstr(m->name, want) && m->nbones <= 256) {
                    static float h[2][256][3];
                    static int have;
                    double sum = 0;
                    for (int b = 0; b < m->nbones; b++) {
                        float x = M[b][3], y = M[b][7], z = M[b][11];
                        if (have >= 2)
                            sum += sqrt((x - 2 * h[1][b][0] + h[0][b][0]) * (x - 2 * h[1][b][0] + h[0][b][0]) +
                                        (y - 2 * h[1][b][1] + h[0][b][1]) * (y - 2 * h[1][b][1] + h[0][b][1]) +
                                        (z - 2 * h[1][b][2] + h[0][b][2]) * (z - 2 * h[1][b][2] + h[0][b][2]));
                        h[0][b][0] = h[1][b][0], h[0][b][1] = h[1][b][1], h[0][b][2] = h[1][b][2];
                        h[1][b][0] = x, h[1][b][1] = y, h[1][b][2] = z;
                    }
                    if (have >= 2) {
                        fprintf(stderr, "jerk %s %.3f %.5f jump%.3f n%d", m->name, d->stamp, sum / m->nbones, sqrtf(jump), jumped);
                        if (sum / m->nbones > 0.2) {        // (the bones that moved most)
                            for (int bn = 0; bn < m->nbones; bn++) {
                                float dx = M[bn][3] - h[0][bn][0], dy = M[bn][7] - h[0][bn][1], dz = M[bn][11] - h[0][bn][2];
                                if (dx * dx + dy * dy + dz * dz > 0.25f)
                                    fprintf(stderr, " b%d", bn);
                            }
                        }
                        fprintf(stderr, "\n");
                    }
                    have++;
                }
            }
        #endif
            if (m->nbones == 128 && !headsnap) {
                // the head eased on its own (World Tour's skeleton: the head 6, its face 63-92, the hair and hats
                // 95-103): each drum's stroke, each strum's frames hold the head their own way, and a fast part
                // threw it up and down from one note to the next (the drummer's flicked back and forth every tenth of
                // a second). The arms and sticks stay exact: the strikes land
                float k = 1 - powf(HEAD_KEEP, steps), E[12], D[12];
                const float * N = M[6];
                for (int q = 0; q < 12; q++)
                    E[q] = m->prev[6][q] + (N[q] - m->prev[6][q]) * k;
                // only its turn eased: it stays on the neck (eased in place too, it came off it, the neck stretched)
                E[3] = N[3], E[7] = N[7], E[11] = N[11];
                for (int r = 0; r < 3; r++) {          // and a rotation still (a blend of two shrinks it)
                    float l = sqrtf(E[r * 4] * E[r * 4] + E[r * 4 + 1] * E[r * 4 + 1] + E[r * 4 + 2] * E[r * 4 + 2]),
                          ln = sqrtf(N[r * 4] * N[r * 4] + N[r * 4 + 1] * N[r * 4 + 1] + N[r * 4 + 2] * N[r * 4 + 2]);
                    if (l > 1e-6f)
                        for (int c = 0; c < 3; c++)
                            E[r * 4 + c] *= ln / l;
                }
                float a0 = N[0], a1 = N[1], a2 = N[2], b0 = N[4], b1 = N[5], b2 = N[6], c0 = N[8], c1 = N[9], c2 = N[10];
                float det = a0 * (b1 * c2 - b2 * c1) - a1 * (b0 * c2 - b2 * c0) + a2 * (b0 * c1 - b1 * c0);
                if (fabsf(det) > 1e-6f) {
                    float id = 1 / det, I[9] = {(b1 * c2 - b2 * c1) * id, (a2 * c1 - a1 * c2) * id, (a1 * b2 - a2 * b1) * id,
                                                 (b2 * c0 - b0 * c2) * id, (a0 * c2 - a2 * c0) * id, (a2 * b0 - a0 * b2) * id,
                                                 (b0 * c1 - b1 * c0) * id, (a1 * c0 - a0 * c1) * id, (a0 * b1 - a1 * b0) * id};
                    for (int r = 0; r < 3; r++) {
                        for (int c = 0; c < 3; c++)
                            D[r * 4 + c] = E[r * 4] * I[c] + E[r * 4 + 1] * I[3 + c] + E[r * 4 + 2] * I[6 + c];
                        D[r * 4 + 3] = E[r * 4 + 3] - (D[r * 4] * N[3] + D[r * 4 + 1] * N[7] + D[r * 4 + 2] * N[11]);
                    }
                    for (int bn = 0; bn < 128; bn++) {
                        if (!(bn == 6 || (bn >= 63 && bn <= 92) || (bn >= 95 && bn <= 103)))
                            continue;
                        float t[12];
                        memcpy(t, M[bn], sizeof(t));
                        for (int r = 0; r < 3; r++) {
                            for (int c = 0; c < 4; c++)
                                M[bn][r * 4 + c] = D[r * 4] * t[c] + D[r * 4 + 1] * t[4 + c] + D[r * 4 + 2] * t[8 + c];
                            M[bn][r * 4 + 3] += D[r * 4 + 3];
                        }
                    }
                }
            }
        } else
            memcpy(m->root_s, pt, sizeof(pt));
        memcpy(m->prev, M, sizeof(float) * 12 * (size_t)m->nbones);
        m->prev_t = d->stamp;
        m->have_prev = true;
#ifndef __vita__
        static int handpos = -1;
        if (handpos < 0)
            handpos = getenv("GHV_HANDPOS") != NULL;
        if (handpos) {          // tests: the fret hand's and the strum hand's world place, to find what oscillates
            const float * L = M[m->palm];
            const float * R = m->nbones > 62 ? M[62] : L;
            fprintf(stderr, "hpos %s %.4f fret%.2f w%.2f L %.4f %.4f %.4f R %.4f %.4f %.4f", m->name, d->stamp,
                    d->hands.fret, d->hands.wc, L[3], L[7], L[11], R[3], R[7], R[11]);
            if (m->nbones == 128) {
                // and the strum hand (palm_r's wrist) in the guitar's own frame, the moment's weight, the chart's strum
                if (!m->rarm_ok)
                    m->rarm_ok = arm_joints3(m, RARM_BICEP, m->rarm_j, "rarmjoints");
                const float * Gb = M[GUITAR_BODY], * P = M[RARM_PALM];
                float q[3], r[3] = {0, 0, 0};
                xf(P, m->rarm_ok > 0 ? m->rarm_j[2] : (const float[3]){0, 0, 0}, q);
                for (int k = 0; k < 3; k++)
                    q[k] -= Gb[k * 4 + 3];
                for (int c = 0; c < 3; c++)
                    r[c] = Gb[c] * q[0] + Gb[4 + c] * q[1] + Gb[8 + c] * q[2];
                fprintf(stderr, " G %.4f %.4f %.4f mw%.2f cs%.3f", r[0], r[1], r[2], d->strum.w,
                        d->strum.w > 0 ? d->strum.w2 : d->w2);
            }
            fputc('\n', stderr);
        }
        if (getenv("GHV_BONELOG") && strstr(m->name, getenv("GHV_BONELOG")) && m->nbones > 14)
            // tests: a model's two hands (bones 10, 14: World Tour's) and the frames it's between
            fprintf(stderr, "bones %s %.3f fa%d fb%d wb%.2f L %.3f %.3f %.3f R %.3f %.3f %.3f\n", m->name, d->stamp, d->fa, d->fb,
                    d->wb, M[10][3], M[10][7], M[10][11], M[14][3], M[14][7], M[14][11]);
        static int poselog = -1;
        if (poselog < 0)
            poselog = getenv("GHV_POSELOG") != NULL;
        if (poselog) {          // tests: where the head and the right hand are as posed (to find a pose that steps)
            float o[2][3];
            for (int w = 0; w < 2; w++) {
                const float * B = M[m->anchor_bone[w]], * a = m->anchor_at[w];
                for (int r = 0; r < 3; r++)
                    o[w][r] = B[r * 4] * a[0] + B[r * 4 + 1] * a[1] + B[r * 4 + 2] * a[2] + B[r * 4 + 3];
            }
            fprintf(stderr, "pose %s %.4f head %.4f %.4f %.4f chest %.4f %.4f %.4f\n", m->name, d->stamp, o[0][0], o[0][1],
                    o[0][2], o[1][0], o[1][1], o[1][2]);
        }
#endif
    }
    // the feet on the floor, where they came down (not the drummer's: he sits, his feet on the pedals)
    static int nolegs = -1;
#ifndef __vita__
    if (nolegs < 0)
        nolegs = getenv("GHV_NOLEGS") != NULL;          // tests: the body shifted against its feet's slide, as before
#else
    nolegs = 0;
#endif
    if (!nolegs && m->nbones >= 128) {
        if (!m->legs_ok) {
            if (!m->bcen_ok)
                bcen_init(m);
            feet_init(m);
            if (m->legs_ok > 0 && d->footlock)
                m->fl_dy = -m->stands;
        }
        if (m->legs_ok > 0)
            feet_plant(m, M, d->stamp, d->footlock);
    }
    const bool legs = d->footlock && !nolegs && m->legs_ok > 0;
#ifndef __vita__
    {
        // tests: how far the point of each sole that's on the floor moved since the last pose (GHV_SOLELOG)
        static int sl = -1;
        if (sl < 0)
            sl = getenv("GHV_SOLELOG") != NULL;
        if (sl && faced(m)) {
            static struct { const Band3D * m; double t; float p[2][5][3]; } was[8];
            int w = 0;
            while (w < 7 && was[w].m && was[w].m != m)
                w++;
            if (!m->legs_ok)
                feet_init(m);
            if (m->legs_ok > 0) {
                float now[2][5][3];
                const double gap = was[w].m == m ? d->stamp - was[w].t : -1;
                char ln[200];
                int n = snprintf(ln, sizeof(ln), "sole %s t%.4f gap %.4f", m->name, d->stamp, gap);
                for (int k = 0; k < 2; k++) {
                    int by = 0;
                    for (int i = 0; i < m->sole_n[k]; i++) {
                        xf(M[m->sole_b[k][i]], m->sole[k][i], now[k][i]);
                        now[k][i][0] += m->fl_off[0], now[k][i][1] += m->fl_dy, now[k][i][2] += m->fl_off[2];
                        by = now[k][i][1] < now[k][by][1] ? i : by;
                    }
                    n += snprintf(ln + n, sizeof(ln) - (size_t)n, " %.4f %.4f %.4f", now[k][by][1], was[w].p[k][by][1],
                                  hypotf(now[k][by][0] - was[w].p[k][by][0], now[k][by][2] - was[w].p[k][by][2]));
                }
                fprintf(stderr, "%s\n", ln);
                was[w].m = m, was[w].t = d->stamp;
                memcpy(was[w].p, now, sizeof(now));
            }
        }
    }
#endif
    // the light and the camera's line of sight, brought into the model's space (the light's a frame late with the
    // rest of the pose: nothing anyone sees)
    float mv[16], CW[3][3];
    camera(d, true, mv, CW);
    float Lv[3] = {d->key[0], d->key[1], d->key[2]}, ll = sqrtf(Lv[0] * Lv[0] + Lv[1] * Lv[1] + Lv[2] * Lv[2]);
    if (ll < 1e-3f) {
        Lv[0] = 0.25f;
        Lv[1] = 0.45f;
        Lv[2] = 0.85f;
        ll = sqrtf(Lv[0] * Lv[0] + Lv[1] * Lv[1] + Lv[2] * Lv[2]);
    }
    float L[3], E[3];
    for (int j = 0; j < 3; j++) {
        L[j] = (Lv[0] * CW[0][j] + Lv[1] * CW[1][j] + Lv[2] * CW[2][j]) / ll * 0.5f;
        E[j] = CW[2][j];
    }
    // a second light: the show's own colour from the side the key isn't on, a little behind - a body lit from one
    // side only read as a flat cut-out against the stage's coloured lamps
    float L2[3];
    {
        float l2v[3] = {-Lv[0] / ll, 0.35f, -0.35f}, l2 = sqrtf(l2v[0] * l2v[0] + l2v[1] * l2v[1] + l2v[2] * l2v[2]);
        if (fabsf(l2v[0]) < 0.3f)
            l2v[0] = 0.8f, l2 = sqrtf(0.64f + 0.35f * 0.35f * 2);
        const float own = sqrtf(d->side[0] * d->side[0] + d->side[1] * d->side[1] + d->side[2] * d->side[2]);
        if (own > 0.1f)
            memcpy(l2v, d->side, sizeof(l2v)), l2 = own;
        for (int j = 0; j < 3; j++)
            L2[j] = (l2v[0] * CW[0][j] + l2v[1] * CW[1][j] + l2v[2] * CW[2][j]) / l2;
    }
    // the backlight's way: from behind them and above, as a stage's back truss is. The rim only where an edge faces it
    // (an arm pointed at the lens is edge-on all round: the whole limb glowed the show's colour, white-lavender)
    float Bk[3];
    {
        float bv[3] = {0, 0.62f, -0.78f}, own = sqrtf(d->behind[0] * d->behind[0] + d->behind[1] * d->behind[1] + d->behind[2] * d->behind[2]);
        for (int j = 0; j < 3 && own > 0.1f; j++)
            bv[j] = d->behind[j] / own;
        for (int j = 0; j < 3; j++)
            Bk[j] = bv[0] * CW[0][j] + bv[1] * CW[1][j] + bv[2] * CW[2][j];
    }
    // (and the way across them, from the one side's lamp to the other's: each edge its own colour)
    const bool two = d->across[0] * d->across[0] + d->across[1] * d->across[1] + d->across[2] * d->across[2] > 0.1f;
    float Ax[3] = {0, 0, 0};
    if (two) {
        // (by which side of the picture an edge is on, mostly: what turns away from a lens that's round to one side faces the other lamp, and had a line of its colour down it)
        const float a[3] = {d->across[0], d->across[1], 0.35f * d->across[2]}, l = 1 / sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        for (int j = 0; j < 3; j++)
            Ax[j] = l * (a[0] * CW[0][j] + a[1] * CW[1][j] + a[2] * CW[2][j]);
    }
    float rim_any = 0.25f;
#ifndef __vita__
    if (getenv("GHV_RIMALL"))
        rim_any = 1;        // tests: the rim on every edge, as before
#endif
    float side_k = 0.60f, hemi_k = 0.16f, side_sat = 0.5f, rim_sat = 0.35f;
#ifndef __vita__
    if (getenv("GHV_FLATLIT"))
        side_k = hemi_k = side_sat = rim_sat = 0;    // tests: lit as before
#endif
    float fill = d->fill < 0 ? 0 : d->fill > 1 ? 1 : d->fill, lift = 1 - fill;
    // the shine: half way between the light and the eye (Blinn), the light's colour at the vertex's height
    float H[3] = {L[0] * 2 + E[0], L[1] * 2 + E[1], L[2] * 2 + E[2]};
    {
        float hl = sqrtf(H[0] * H[0] + H[1] * H[1] + H[2] * H[2]);
        for (int j = 0; j < 3; j++)
            H[j] = hl > 1e-4f ? H[j] / hl : 0;
    }
    float spec = d->spec < 0 ? 0 : d->spec;
    float tint[3] = {(d->tint & 255) / 255.0f, ((d->tint >> 8) & 255) / 255.0f, ((d->tint >> 16) & 255) / 255.0f};
    float bot[3], span[3], rimc[3], sidec[3], rimd[3] = {0, 0, 0}, rimd2[3] = {0, 0, 0};       // (rimd: how the far side's edge differs from the near one's, rimc)
    const float sw = d->side[0] * d->across[0] + d->side[1] * d->across[1] + d->side[2] * d->across[2], side_w = sw < -0.55f ? 0 : sw > 0.55f ? 1 : 0.5f + 0.9f * sw;
    for (int ch = 0; ch < 3; ch++) {
        // (half of it white: the show's full colour on the shadow side turned skin lavender under a purple show)
        float rl = (d->rim[0] + d->rim[1] + d->rim[2]) / 3;
        sidec[ch] = (d->rim[ch] * (1 - side_sat) + rl * side_sat) * (d->rim_k < 1 ? d->rim_k : 1) * tint[ch] * 255;
        bot[ch] = d->bot[ch] * tint[ch] * 255;
        span[ch] = (d->top[ch] - d->bot[ch]) * tint[ch] * 255 / CELL_H;
        rimc[ch] = (d->rim[ch] * (1 - rim_sat) + rl * rim_sat) * d->rim_k * 255;
        if (two) {
            const float l0 = (d->lamp[0][0] + d->lamp[0][1] + d->lamp[0][2]) / 3, l1 = (d->lamp[1][0] + d->lamp[1][1] + d->lamp[1][2]) / 3, k = d->rim_k < 1 ? d->rim_k : 1;
            const float c0 = d->lamp[0][ch] * (1 - side_sat * 0.6f) + l0 * side_sat * 0.6f, c1 = d->lamp[1][ch] * (1 - side_sat * 0.6f) + l1 * side_sat * 0.6f;
            sidec[ch] = (c0 + (c1 - c0) * side_w) * k * tint[ch] * 255 * SIDE_K;
#ifndef GPU_SKIN
            const float e0 = d->lamp[0][ch] * 0.85f + l0 * 0.15f, e1 = d->lamp[1][ch] * 0.85f + l1 * 0.15f;
            rimc[ch] = e0 * d->rim_k * 255 * EDGE_K, rimd[ch] = (e1 - e0) * d->rim_k * 255 * EDGE_K;
#endif
        }
#ifndef __vita__
    if (getenv("GHV_NORIM"))
        rimc[0] = rimc[1] = rimc[2] = rimd[0] = rimd[1] = rimd[2] = 0;
#endif
    }
    // their skin's own share of the show's colour, under half of what their clothes and hair take: under a magenta rig a singer's face was magenta,
    // under a green one a drummer's was green, whatever else was done to the light on all of them
    float skin_k = 0.4f, bot2[3], span2[3], rimc2[3], sidec2[3], fillc2[3];
#ifndef __vita__
    if (getenv("GHV_SKINLIT"))
        skin_k = (float)atof(getenv("GHV_SKINLIT"));        // tests (1: as the rest)
#endif
    {
        float hi[3], lo = 0, up = 0, ri = 0, si = 0;
        for (int ch = 0; ch < 3; ch++)
            hi[ch] = bot[ch] + span[ch] * CELL_H, lo += bot[ch] / 3, up += hi[ch] / 3, ri += rimc[ch] / 3, si += sidec[ch] / 3;
        for (int ch = 0; ch < 3; ch++) {
            bot2[ch] = lo + (bot[ch] - lo) * skin_k;
            span2[ch] = (up + (hi[ch] - up) * skin_k - bot2[ch]) / CELL_H;
            rimc2[ch] = ri + (rimc[ch] - ri) * (0.3f + 0.7f * skin_k), sidec2[ch] = si + (sidec[ch] - si) * skin_k;
            fillc2[ch] = d->fillc[ch] * skin_k;
        }
        const float rd = (rimd[0] + rimd[1] + rimd[2]) / 3;
        for (int ch = 0; ch < 3; ch++)
            rimd2[ch] = rd + (rimd[ch] - rd) * (0.3f + 0.7f * skin_k);
    }
    // a flash's way, in the model's space (none: its colour is nothing)
    // (their skin's half as deep in its colour, as the rest of the light on it is)
    float Z[3] = {0, 0, 0}, zapc[3] = {d->zapc[0] * 255, d->zapc[1] * 255, d->zapc[2] * 255}, zapc2[3];
    for (int k = 0; k < 3; k++)
        zapc2[k] = 0.5f * zapc[k] + (zapc[0] + zapc[1] + zapc[2]) / 6;
    const float zl = sqrtf(d->zap[0] * d->zap[0] + d->zap[1] * d->zap[1] + d->zap[2] * d->zap[2]);
    const bool zapped = zl > 1e-3f && zapc[0] + zapc[1] + zapc[2] > 3;
    for (int j = 0; j < 3 && zapped; j++)
        Z[j] = (d->zap[0] * CW[0][j] + d->zap[1] * CW[1][j] + d->zap[2] * CW[2][j]) / zl;
    uint32_t ta = d->tint >> 24;
    int lod = (d->far || far_only) && m->lod[1].nparts ? 1 : 0;
    if (lod) {
        // the far body only where it's small on the screen: one behind whoever the camera's on can be a metre from
        // the lens, and the far body there showed its cut corners (the bassist's shirt in shards, the skin through it)
        float mv[16], C3[3][3];
        camera(d, true, mv, C3);
        float w = mv[15] + mv[7] * 1.0f;            // (their chest: a metre up)
        static int nofar = -1;
#ifndef __vita__
        if (nofar < 0)
            nofar = getenv("GHV_FARLOG") ? 2 : 0;
#else
        nofar = 0;
#endif
        if (w < 0.05f || d->ppm / w > FAR_PPM)
            lod = 0;
#ifndef __vita__
        if (getenv("GHV_FORCEFAR"))     // tests: the far body however near (to see what it lacks)
            lod = 1;
#endif
        if (nofar == 2)
            fprintf(stderr, "far? ppm %.0f w %.2f -> lod %d\n", d->ppm, w, lod);
    }
    // Each hand onto its forearm's end. The clips place the hand at their own forearm's length: on a model with
    // shorter forearms (the women's) the hand sat 2-4 cm off the wrist and the skin between was pulled thin and kinked
    // ("fix female wrists"). The hand, its fingers and a mic in it moved by that gap (GHV_WRISTGAP: as before)
    {
        static int keepgap = -1;
#ifndef __vita__
        if (keepgap < 0)
            keepgap = getenv("GHV_WRISTGAP") != NULL;
#else
        keepgap = 0;
#endif
        if (!keepgap && m->nbones == 128)
            for (int side = 0; side < 2; side++) {
                if ((side ? m->rarm_ok : m->arm_ok) <= 0)
                    continue;
                int fo = side ? RARM_BICEP + 1 : ARM_FOREARM, ha = fo + 1;
                const float * jw = side ? m->rarm_j[2] : m->arm_j[2];
                float a_[3], b_[3];
                xf(M[fo], jw, a_);
                xf(M[ha], jw, b_);
                float g[3] = {a_[0] - b_[0], a_[1] - b_[1], a_[2] - b_[2]}, gl = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
                // The hand is where it plays, on the neck or the strings: past a couple of centimetres it's the arm that goes to it.
                // (Some songs' own clips end the forearm 10-15 cm short of the hand: up to 8 the hand was pulled off
                // the neck to the arm, past 8 it was left floating - "when at the bottom their hands break")
                float reach = 0;
                static int noreach = -1;
#ifndef __vita__
                if (noreach < 0)
                    noreach = getenv("GHV_NOARMREACH") != NULL;     // tests: as before
#else
                noreach = 0;
#endif
                if (!noreach && gl < 0.25f) {
                    // (the strum's own few cm stay the hand's: the elbow twitched with them. Not with a pick on the strings: that stays there, the arm comes to it. Pulled back to
                    // the forearm, the shorter armed - Casey, Judy - strummed the air three centimetres out: "the strumming on mine is still fucked" - the user)
                    const float on_ = side ? m->pick_on : 0;
                    reach = (gl - (side ? 0.06f - 0.059f * on_ : 0.015f)) / (0.03f - 0.024f * on_);
                    reach = reach < 0 ? 0 : reach > 1 ? 1 : reach;
                    reach = reach * reach * (3 - 2 * reach);
                }
                if (gl < 1e-4f || (gl > 0.08f && reach <= 0))
                    continue;               // (none, or not a gap to close: a pose torn some other way)
                if (reach > 0) {
                    float hp[12], bi[12];
                    memcpy(hp, M[ha], sizeof(hp));
                    memcpy(bi, M[fo - 1], sizeof(bi));
                    for (int k = 0; k < 3; k++)
                        hp[k * 4 + 3] += g[k] * (1 - reach);
                    ArmIK ik;
                    if (arm_ik(side ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j, M[fo - 1], M[fo], hp, bi, &ik, NULL)) {
                        arm_ik_move(M[fo - 1], &ik, 0);
                        arm_ik_move(M[fo], &ik, 1);
                        for (int k = 0; k < 3; k++)
                            g[k] = ik.h1[k] - b_[k];        // (what the arm falls short by is the hand's to give)
                    } else if (gl > 0.08f)
                        continue;
                }
                if (!m->bcen_ok)
                    bcen_init(m);
                float hc[3];
                xf(M[ha], m->bcen[ha], hc);
                for (int b = 0; b < 128; b++) {
                    bool mine = b == ha;
                    if (!mine && ((b >= 33 && b <= 62) || b == 125) && acc_ok(m, b)) {
                        // a finger or the mic: this hand's when it's nearer this hand than the other
                        int oh = side ? ARM_PALM : RARM_PALM;
                        float p_[3], oc[3];
                        xf(M[b], m->bcen[b], p_);
                        xf(M[oh], m->bcen[oh], oc);
                        float e0 = (p_[0] - hc[0]) * (p_[0] - hc[0]) + (p_[1] - hc[1]) * (p_[1] - hc[1]) + (p_[2] - hc[2]) * (p_[2] - hc[2]);
                        float e1 = (p_[0] - oc[0]) * (p_[0] - oc[0]) + (p_[1] - oc[1]) * (p_[1] - oc[1]) + (p_[2] - oc[2]) * (p_[2] - oc[2]);
                        mine = e0 < e1 && e0 < (b == 125 ? 0.12f * 0.12f : 0.2f * 0.2f);
                    }
                    if (mine)
                        M[b][3] += g[0], M[b][7] += g[1], M[b][11] += g[2];
                }
            }
    }
    if (d->sticks > 0) {
        drum_sticks(m, d, M);
        drum_kick(m, d, M);
    }
    if (m->cymbals)
        cymbals_swing(d, M);
    hold_close(m, d, M);
    if (m->nfing == 15 && m->lbones > 0 && (hd->ga >= 0 || hd->fingers) && !nolayer && fret_fits(m)) {
        fret_palm(m, d, M);
        fret_fit(m, d, M);
    }
#ifndef __vita__
    {
        static int sl = -1;             // tests (GHV_SINGLOG): the singer's joints, pose by pose
        if (sl < 0)
            sl = getenv("GHV_SINGLOG") != NULL;
        if (sl && m->nbones == 128 && strstr(m->name, "vocalist")) {
            static const uint8_t b[12] = {1, 4, 6, 9, 10, 13, 14, 16, 17, 19, 20, 125};
            char ln[700];
            int o = snprintf(ln, sizeof(ln), "sing %s t%.4f live %d wb %.2f w2 %.2f", m->name, d->stamp, d->live != NULL && d->fb == BAND3D_LIVE, d->wb, d->w2);
            if (!m->bcen_ok)
                bcen_init(m);
            for (int i = 0; i < 12; i++) {
                float p[3];
                xf(M[b[i]], m->bcen[b[i]], p);
                o += snprintf(ln + o, sizeof(ln) - (size_t)o, " %.4f %.4f %.4f", p[0], p[1], p[2]);
            }
            fprintf(stderr, "%s\n", ln);
        }
    }
    if (m->nbones == 128 && m->nfing == 15 && getenv("GHV_FRETLOG"))
        fret_log(m, d, M, "fret");
#endif
#ifndef __vita__
    if (m->nbones > 128 && getenv("GHV_TIPLOG")) {      // tests: where the drummer's sticks are, whoever moves them
        if (!m->kit_ok)
            kit_hands(m);
        for (int h = 0; h < 2 && m->kit_ok > 0; h++) {
            const float * w = h ? m->rarm_j[2] : m->arm_j[2];
            float q[3], tip[3];
            for (int c = 0; c < 3; c++)
                q[c] = w[c] + m->kit_ax[h][0][c] * m->kit_tip[h][0] + m->kit_ax[h][1][c] * m->kit_tip[h][1] + m->kit_ax[h][2][c] * m->kit_tip[h][2];
            xf(M[h ? RARM_PALM : ARM_PALM], q, tip);
            fprintf(stderr, "tip %s %c t%.4f %.3f %.3f %.3f live %d w %.2f\n", m->name, h ? 'R' : 'L', d->stamp, tip[0], tip[1], tip[2], d->live != NULL && d->fb == BAND3D_LIVE, d->sticks);
        }
    }
#endif
    arms_set(m, M, d->stamp, m->lbones > 0 && hd->ga >= 0 && !nolayer, d->sticks > 0);
    mic_pass(m, M, d->stamp);
    helpers_follow(m, M, hrel_ok ? (const float (*)[12])hrel : NULL);
    PICKTIP("end");
    shoulder_twist(m, M, d->stamp);
    forearm_twist(m, M, d->stamp);
    hair_swing(m, d, M);
    cloth_swing(m, d, M);
#ifndef __vita__
    strap_hang(m, (const float (*)[12])M, d->stamp);
    strings_ring(m, d);
#endif
    mic_hold(m, d, M);
    stand_rest(m, d, M);
#ifndef __vita__
    float_log(m, d, M);
#endif
#ifndef __vita__
    pose_dump(m, d, M);
    static int squash = -1;
    if (squash < 0)
        squash = getenv("GHV_SQUASHLOG") != NULL;
    if (squash && m->mats) {
        // tests: the bones a mix of two poses has pressed flat (a matrix halfway between two turned far apart isn't a turn: its
        // volume over the bone's own, 1 for a real one); the head against the chest, down and aside; what's mixed
        char ln[2600];                  // (one write a line: three threads pose)
        int o_ = snprintf(ln, sizeof(ln), "squash %s t%.3f wb%.2f w2%.2f live%d:", m->name, d->stamp, wb, w2, d->live != NULL && d->fb == BAND3D_LIVE);
        if (m->nbones >= 128) {
            float q[12];
            if (rel34(M[4], M[6], q))
                o_ += snprintf(ln + o_, sizeof(ln) - (size_t)o_, " [fa%d/%d fb%d/%d head %.0f %.0f]", d->fa, d->alt_a, d->fb, d->alt_b,
                               asinf(fmaxf(-1, fminf(1, q[6]))) * 57.3f, atan2f(q[2], q[10]) * 57.3f);
        }
        for (int b = 0; b < m->nbones && b < 128 && o_ < (int)sizeof(ln) - 20; b++) {
            const float v = vol3(M[b]) / fmaxf(1e-6f, vol3(most + b * 12));
            if (v < 0.85f || v > 1.18f)
                o_ += snprintf(ln + o_, sizeof(ln) - (size_t)o_, " %d:%.2f", b, v);
        }
        fprintf(stderr, "%s\n", ln);
    }
    {
        // tests: each arm's joints as the bones either side put them (apart: a broken arm), and the elbow's real bend
        // (GHV_ARMGAP: "armgap <model> t L elbow_gap wrist_gap bend R elbow_gap wrist_gap bend", metres and degrees)
        static int ag = -1;
        if (ag < 0)
            ag = getenv("GHV_ARMGAP") != NULL;
        if (ag && m->nbones == 128 && m->arm_ok > 0 && m->rarm_ok > 0) {
            fprintf(stderr, "armgap %s t%.3f fa%d", m->name, d->stamp, d->fa);
            for (int side = 0; side < 2; side++) {
                int a = side ? RARM_BICEP : ARM_BICEP;
                const float (*j)[3] = side ? (const float (*)[3])m->rarm_j : (const float (*)[3])m->arm_j;
                float s0[3], e0[3], e1[3], w1[3], w2[3];
                xf(M[a], j[0], s0);
                xf(M[a], j[1], e0);
                xf(M[a + 1], j[1], e1);
                xf(M[a + 1], j[2], w1);
                xf(M[a + 2], j[2], w2);
                float ge = sqrtf((e0[0] - e1[0]) * (e0[0] - e1[0]) + (e0[1] - e1[1]) * (e0[1] - e1[1]) + (e0[2] - e1[2]) * (e0[2] - e1[2]));
                float gw = sqrtf((w1[0] - w2[0]) * (w1[0] - w2[0]) + (w1[1] - w2[1]) * (w1[1] - w2[1]) + (w1[2] - w2[2]) * (w1[2] - w2[2]));
                float u[3] = {e0[0] - s0[0], e0[1] - s0[1], e0[2] - s0[2]}, v[3] = {w1[0] - e1[0], w1[1] - e1[1], w1[2] - e1[2]};
                float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]) + 1e-9f, vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) + 1e-9f;
                float bend = acosf(fmaxf(-1, fminf(1, (u[0] * v[0] + u[1] * v[1] + u[2] * v[2]) / (ul * vl)))) * 57.3f;
                fprintf(stderr, " %.3f %.3f %.0f", ge, gw, bend);
            }
            fputc('\n', stderr);
        }
    }
    {
        // tests: the body's key points every frame (hips, head, the arms' joints, the guitar), model space - shakes
        // and flicks show in their second differences (GHV_JITLOG)
        static int jl = -1;
        if (jl < 0)
            jl = getenv("GHV_JITLOG") != NULL;
        if (jl && m->nbones >= 128) {
            if (!m->bcen_ok)
                bcen_init(m);
            static const int jb2[2][10] = {{1, 6, 8, 9, 10, 12, 13, 14, 112, 4}, {1, 6, 8, 9, 10, 12, 13, 14, 125, 122}};     // (a singer's: the mic and the stand's foot)
            const int * jb = jb2[strstr(m->name, "vocal") != NULL];
            char jb_[400];              // (one write a line: three threads pose)
            int jn = snprintf(jb_, sizeof(jb_), "jit %s t%.4f fa%d", m->name, d->stamp, d->fa);
            for (int i = 0; i < 10; i++) {
                float q[3];
                xf(M[jb[i]], m->bcen[jb[i]], q);
                jn += snprintf(jb_ + jn, sizeof(jb_) - (size_t)jn, " %.4f %.4f %.4f", q[0] + m->fl_off[0], q[1] + m->fl_dy, q[2] + m->fl_off[2]);    // (as it's shown)
            }
            fprintf(stderr, "%s\n", jb_);
        }
    }
#endif
    const double corners_t = real_us();
    const B3Mesh * mesh = &m->lod[lod];
#ifdef POSE_NEON
    // (straight into the GPU's memory only what's never read back: a member without legs of its own to stand on is shifted after)
    if (sc->to && ((d->footlock && !legs) || !m->st_px[sc->to - 1]))
        sc->to = 0;
#else
    sc->to = 0;
#endif
    float * o = sc->to ? m->st_px[sc->to - 1] : m->pose[buf];
    uint32_t * col = sc->to ? m->st_pc[sc->to - 1] : m->col[buf];
    // a scaled member (the venue's bigger band) scales its normals too, the same for every bone: undone once here, not
    // with a square root per vertex (the Vita's CPU poses every vertex)
    float nscale = 1;
    {
        float s2 = M[0][0] * M[0][0] + M[0][4] * M[0][4] + M[0][8] * M[0][8];
        if (s2 > 1e-12f && (s2 < 0.98f || s2 > 1.02f))
            nscale = 1 / sqrtf(s2);
    }
    // foot lock, gathered as the vertices are posed (three more passes over them cost a fifth of the posing): the
    // lowest point, each foot's (the lowest 8 cm by the last pose's floor) unshifted, and the shift put on as written
    const bool fl = d->footlock;
    const float fl_cut = m->fl_lo + 0.08f;
    // the feet by their bones (World Tour's 17/20, toes 25/26): the mesh's lowest 8 cm split at the body's middle took in
    // the coat, the guitar and a foot crossing the middle - a planted foot "moved" 10-30 cm a frame, was taken for a
    // cut and let go: the band slid (GHV_FOOTHALVES = old)
    static int fl_halves = -1;
    if (fl_halves < 0) {
#ifndef __vita__
        fl_halves = getenv("GHV_FOOTHALVES") != NULL;
#else
        fl_halves = 0;
#endif
    }
    const bool fl_bones = fl && !fl_halves && m->nbones >= 128;
    float fby[2] = {1e9f, 1e9f};
    float fl_lo = 1e9f, fsy[2] = {1e9f, 1e9f};
    float fsx[2] = {0, 0}, fsz[2] = {0, 0};
    int fsn[2] = {0, 0};
    int from = 0;
    float put[3] = {0, 0, 0};           // of the shift, what went in with the bones
    const float pole = legs && m->stand_ok > 0 ? -m->stands : 0;        // (a singer in heels: the stand set that much higher)
    pose_joints(m, (const float (*)[12])M, buf, legs);
#ifdef GPU_SKIN
    if (m->gs > 0) {
        // the GPU's: its bones as they are, with where the feet have them in; the light; and the few corners that say how big it is and where its feet are
        GpuPose * g = m->pal[buf];
        const int nb = m->nbones + (m->cymbals ? 7 : 0) < SKIN_BONES ? m->nbones + (m->cymbals ? 7 : 0) : SKIN_BONES;
        if (legs)
            put[0] = m->fl_off[0], put[1] = m->fl_dy, put[2] = m->fl_off[2];
        memcpy(g->bone, M, (size_t)nb * sizeof(g->bone[0]));
        for (int b = 0; legs && b < m->nbones && b < SKIN_BONES; b++) {
            if (!foot_prop(m, b))
                g->bone[b][3] += put[0], g->bone[b][7] += put[1], g->bone[b][11] += put[2];
            else if (b >= 123 && b <= 125)
                g->bone[b][7] += pole;
        }
        g->nbones = nb;
        if (zapped) {
            // (no light more than it has: the flash takes the second one's place while it's the stronger. As the Vita's own loop has it)
            const float zk = (zapc[0] + zapc[1] + zapc[2]) / 3, sk_ = (sidec[0] + sidec[1] + sidec[2]) / 3 * side_k, w = zk / (zk + sk_ + 1e-3f);
            float l = 0;
            for (int k = 0; k < 3; k++)
                L2[k] += (Z[k] - L2[k]) * w, l += L2[k] * L2[k];
            l = l > 1e-6f ? 1 / sqrtf(l) : 0;
            for (int k = 0; k < 3; k++)
                L2[k] *= l, sidec[k] += zapc[k] / side_k * 0.8f, sidec2[k] += zapc2[k] / side_k * 0.8f;
        }
        gpu_light(g->light, L, L2, E, Bk, H, nscale, fill, lift, hemi_k, side_k, spec, rim_any, ta, (const float * const [5]){bot, span, rimc, sidec, d->fillc},
                  (const float * const [5]){bot2, span2, rimc2, sidec2, fillc2});
        gpu_few(mesh, (const float (*)[12])g->bone, m->foot[buf ^ 1][1] + 0.12f, sc, &fl_lo, fby);
        fl_lo -= put[1], fby[0] -= put[1], fby[1] -= put[1];
        from = mesh->nparts;
        if (gpu_both)
            from = 0, fl_lo = fby[0] = fby[1] = 1e9f;
    }
    if (m->gs <= 0 || gpu_both) {
#endif
#ifdef POSE_SIMD
    static int chk = -1;
#ifndef __vita__
    float * chk_p = NULL, chk_lo[3] = {0, 0, 0};
    uint32_t * chk_c = NULL;
    if (chk < 0)
        chk = getenv("GHV_SIMDCHK") != NULL;
#else
    chk = 0;
#endif
    static int nosimd = -1;
    if (nosimd < 0) {
#ifndef __vita__
        nosimd = getenv("GHV_NOSIMD") != NULL;
#else
        nosimd = 0;
#endif
    }
    if (!nosimd && !(fl && !fl_bones)) {
        V4 (*T)[4] = sc->T;
        for (int b = 0; b < m->nbones + (m->cymbals ? 7 : 0) && b < 256; b++)
            for (int k = 0; k < 4; k++)
                T[b][k] = (V4){M[b][k], M[b][4 + k], M[b][8 + k], 0};
        if (legs && !chk) {
            // where the feet have them (feet_plant, just above) goes in with the bones: put on after, it was one more pass over every
            // corner. How far down they're to be is only known once they're posed: the last pose's here, any change of it below
            put[0] = m->fl_off[0], put[1] = m->fl_dy, put[2] = m->fl_off[2];
            for (int b = 0; b < m->nbones && b < 256; b++) {
                if (!foot_prop(m, b))
                    T[b][3] += (V4){put[0], put[1], put[2], 0};
                else if (b >= 123 && b <= 125)
                    T[b][3] += (V4){0, pole, 0, 0};
            }
        }
        PoseLight q;
        for (int k = 0; k < 3; k++) {
            q.L[k] = v4s(L[k]), q.L2[k] = v4s(L2[k]), q.E[k] = v4s(E[k]), q.Bk[k] = v4s(Bk[k]), q.H[k] = v4s(H[k]);
            q.bot[k] = v4s(bot[k]), q.span[k] = v4s(span[k]), q.rimc[k] = v4s(rimc[k]), q.sidec[k] = v4s(sidec[k]);
            q.fillc[k] = v4s(d->fillc[k]), q.Z[k] = v4s(Z[k]), q.zc[k] = v4s(zapc[k]), q.A[k] = v4s(Ax[k]), q.rimd[k] = v4s(rimd[k]);
        }
        q.zap = zapped, q.two = two;
        q.fill = v4s(fill), q.lift = v4s(lift), q.hemi = v4s(hemi_k), q.hemi1 = v4s(1 - hemi_k), q.side_k = v4s(side_k);
        q.spec = v4s(spec), q.rim_any = v4s(rim_any), q.rim_any1 = v4s(1 - rim_any);
        q.back = rim_any < 1, q.shine = spec > 0, q.ta = ta;
        PoseLight qs = q;               // (their skin's)
        for (int k = 0; k < 3; k++)
            qs.bot[k] = v4s(bot2[k]), qs.span[k] = v4s(span2[k]), qs.rimc[k] = v4s(rimc2[k]), qs.sidec[k] = v4s(sidec2[k]), qs.fillc[k] = v4s(fillc2[k]), qs.zc[k] = v4s(zapc2[k]), qs.rimd[k] = v4s(rimd2[k]);
#ifdef POSE_NEON
        if (!fl || legs) {              // (without legs the feet's own lowest points are wanted: below)
            NeonLight nl_[2];           // (the second their skin's)
            const float a4[4] = {fill, lift, hemi_k, 1 - hemi_k};
            if (zapped) {
                // (no light more than it has: the flash takes the second one's place while it's the stronger)
                const float zk = (zapc[0] + zapc[1] + zapc[2]) / 3, sk_ = (sidec[0] + sidec[1] + sidec[2]) / 3 * side_k, w = zk / (zk + sk_ + 1e-3f);
                float l = 0;
                for (int k = 0; k < 3; k++)
                    L2[k] += (Z[k] - L2[k]) * w, l += L2[k] * L2[k];
                l = l > 1e-6f ? 1 / sqrtf(l) : 0;
                for (int k = 0; k < 3; k++)
                    L2[k] *= l, sidec[k] += zapc[k] / side_k * 0.8f, sidec2[k] += zapc2[k] / side_k * 0.8f;
            }
            neon_light(&nl_[0], L, L2, E, Bk, H, nscale, a4, side_k, spec, rim_any, bot, span, rimc, sidec, d->fillc, ta);
            neon_light(&nl_[1], L, L2, E, Bk, H, nscale, a4, side_k, spec, rim_any, bot2, span2, rimc2, sidec2, fillc2, ta);
            NeonBox nb;
            neon_box(&nb, m->foot[buf ^ 1][1] + 0.12f);
            for (; from < mesh->nparts; from++) {
                B3Part * p = &mesh->parts[from];
                if (!p->own_a) {
                    p->own_a = -1;
                    for (int i = 0; i < p->vc && p->own_a < 0; i++)
                        p->own_a = p->v[i].w[3] != 255 ? 1 : -1;
                }
                NeonLight * nq = &nl_[p->mat.kind == 2 || p->mat.face];
                neon_mat(nq, &p->mat);
                pose_part_neon(p->v, p->vc, (const float32x4_t (*)[4])T, nq, p->own_a > 0, o, col, &fl_lo, &nb);
                o += (size_t)p->vc * 3, col += p->vc;
            }
            neon_box_out(&nb, sc->box, sc->feet);
        }
#endif
        for (; from < mesh->nparts; from++) {
            const B3Part * p = &mesh->parts[from];
            pose_part4(p->v, p->vc, (const V4 (*)[4])T, nscale, p->mat.kind == 2 || p->mat.face ? &qs : &q, &p->mat, o, col, &fl_lo, fl_bones ? fby : NULL);
            o += (size_t)p->vc * 3, col += p->vc;
        }
        fl_lo -= put[1], fby[0] -= put[1], fby[1] -= put[1];
#ifndef __vita__
        // tests: posed again one at a time, the two set side by side (GHV_SIMDCHK)
        if (chk) {
            chk_p = malloc((size_t)mesh->total_v * 12), chk_c = malloc((size_t)mesh->total_v * 4);
            memcpy(chk_p, m->pose[buf], (size_t)mesh->total_v * 12);
            memcpy(chk_c, m->col[buf], (size_t)mesh->total_v * 4);
            chk_lo[0] = fl_lo, chk_lo[1] = fby[0], chk_lo[2] = fby[1];
            fl_lo = fby[0] = fby[1] = 1e9f;
            from = 0, o = m->pose[buf], col = m->col[buf];
        }
#endif
    }
#endif
    for (int pi = from; pi < mesh->nparts; pi++) {
        const B3Part * p = &mesh->parts[pi];
        const B3Vert * v = p->v;
        const bool sk = p->mat.kind == 2 || p->mat.face;
        const float * bt = sk ? bot2 : bot, * sp_ = sk ? span2 : span, * rc = sk ? rimc2 : rimc, * rd_ = sk ? rimd2 : rimd, * sc_ = sk ? sidec2 : sidec, * fc = sk ? fillc2 : d->fillc, * zc_ = sk ? zapc2 : zapc;
        for (int i = 0; i < p->vc; i++, v++, o += 3, col++) {
            const float * R = M[v->j[0]];
            float px = v->p[0], py = v->p[1], pz = v->p[2];
            float x = R[0] * px + R[1] * py + R[2] * pz + R[3];
            float y = R[4] * px + R[5] * py + R[6] * pz + R[7];
            float z = R[8] * px + R[9] * py + R[10] * pz + R[11];
            if (v->w[1]) {
                const float * Q = M[v->j[1]];
                float w1 = v->w[1] * (1 / 255.0f), w2 = v->w[2] * (1 / 255.0f), w0 = 1 - w1 - w2;
                x = x * w0 + w1 * (Q[0] * px + Q[1] * py + Q[2] * pz + Q[3]);
                y = y * w0 + w1 * (Q[4] * px + Q[5] * py + Q[6] * pz + Q[7]);
                z = z * w0 + w1 * (Q[8] * px + Q[9] * py + Q[10] * pz + Q[11]);
                if (v->w[2]) {          // (World Tour's third bone: the disc's import from 15 on)
                    const float * U = M[v->j[2]];
                    x += w2 * (U[0] * px + U[1] * py + U[2] * pz + U[3]);
                    y += w2 * (U[4] * px + U[5] * py + U[6] * pz + U[7]);
                    z += w2 * (U[8] * px + U[9] * py + U[10] * pz + U[11]);
                }
            }
            float nx = R[0] * v->n[0] + R[1] * v->n[1] + R[2] * v->n[2];
            float ny = R[4] * v->n[0] + R[5] * v->n[1] + R[6] * v->n[2];
            float nz = R[8] * v->n[0] + R[9] * v->n[1] + R[10] * v->n[2];
            if (nscale != 1)
                nx *= nscale, ny *= nscale, nz *= nscale;   // (a scaled member's normals, unit long again)
            if (fl) {
                if (y < fl_lo)
                    fl_lo = y;
                if (fl_bones) {
                    int jb = v->j[0], sd = jb == 17 || jb == 25 ? 0 : jb == 20 || jb == 26 ? 1 : -1;
                    if (sd >= 0 && y < fby[sd])
                        fby[sd] = y;
                }
                else if (y < fl_cut) {
                    int sd = x < 0;
                    fsx[sd] += x, fsz[sd] += z, fsn[sd]++;
                    if (y < fsy[sd])
                        fsy[sd] = y;
                }
            }
            o[0] = x;
            o[1] = y;
            o[2] = z;
            // half-lambert: the lit side full, the far side down to the fill
            float nl = 0.5f + nx * L[0] + ny * L[1] + nz * L[2];
            float up = 1 - hemi_k + hemi_k * ny, amb = fill * up;
            float lit = (fill + lift * nl * nl) * up;   // (under the chin, the arms: darker)
            float n2 = nx * L2[0] + ny * L2[1] + nz * L2[2];
            float side = n2 > 0 ? n2 * n2 * side_k : 0;
            float g = y < 0 ? 0 : y > CELL_H ? CELL_H : y;
            float edge = 1 - fabsf(nx * E[0] + ny * E[1] + nz * E[2]), e2 = edge * edge, rim = e2 * e2 * edge, far_ = 0;
            if (rim_any < 1 || two) {
                float nb = nx * Bk[0] + ny * Bk[1] + nz * Bk[2];
                if (two) {
                    const float rs = nx * Ax[0] + ny * Ax[1] + nz * Ax[2];
                    far_ = 0.5f + 0.9f * rs, far_ = far_ < 0 ? 0 : far_ > 1 ? 1 : far_;
                    nb = (nb > 0 ? nb : 0) + EDGE_SIDE * fabsf(rs);
                    rim += (e2 * e2 - rim) * EDGE_WIDE;
                }
                rim *= rim_any + (1 - rim_any) * (nb > 0 ? (nb > 1 ? 1 : nb) : 0);
            }
            // (a backlight only rims the outline, as World Tour's does: broader, it lit wrinkled cloth facing the
            // lens in blotches of the show's colour)
            float sh = 0, zp = 0;
            if (zapped) {
                zp = nx * Z[0] + ny * Z[1] + nz * Z[2] + 0.18f;
                zp = zp < 0 ? 0 : zp > 1 ? 1 : zp;
                zp = zp * (0.62f * zp + 1.1f * e2);
            }
            if (spec > 0) {
                float nh = nx * H[0] + ny * H[1] + nz * H[2];
                if (nh > 0) {
                    nh *= nh;   // (n.h to the 16th: four squarings, no pow on the Vita's CPU)
                    nh *= nh;
                    nh *= nh;
                    nh *= nh;
                    sh = spec * nh;
                }
            }
            float e0[3];
            if (p->mat.kind) {
                // (as pose_part4 has it)
                const PartMat * mt = &p->mat;
                float t = 2 * nl - 1 - mt->pos, u = (1 - edge) * mt->n1;
                const bool day = t > 0;
                t = fabsf(t) * mt->iw;
                t = t > 1 ? 1 : t;
                t = t * t * (3 - 2 * t);
                u = u > 1 ? 1 : u;
                float f = 0.149f + u * (mt->ea + mt->eb * u);
                f = f * f * (3 - 2 * f);
                for (int k = 0; k < 3; k++) {
                    float ramp = mt->tr[k] + t * (day ? 1 - mt->tr[k] : mt->dk[k] - mt->tr[k]), alb = mt->eg[k] + f * (mt->f[k] - mt->eg[k]);
                    e0[k] = ((lit + amb * fc[k]) * ramp * alb + sh * mt->sp) * (bt[k] + sp_[k] * g) +
                            (rim * (rc[k] + far_ * rd_[k]) + side * sc_[k] + zp * zc_[k]) * alb;
                }
            } else
                for (int k = 0; k < 3; k++)
                    e0[k] = (lit + amb * fc[k] + sh) * (bt[k] + sp_[k] * g) + rim * (rc[k] + far_ * rd_[k]) + side * sc_[k] + zp * zc_[k];
#ifndef __vita__
            for (int k = 0; k < 3; k++)
                e0[k] *= 1 - v->j[3] / 255.0f;
#endif
            uint32_t ri = e0[0] > 255 ? 255u : (uint32_t)e0[0], gi = e0[1] > 255 ? 255u : (uint32_t)e0[1], bi = e0[2] > 255 ? 255u : (uint32_t)e0[2];
            *col = ri | gi << 8 | bi << 16 | (v->w[3] == 255 ? ta : ta * v->w[3] / 255) << 24;
        }
    }
#ifdef GPU_SKIN
    }
#endif
#if defined(POSE_SIMD) && !defined(__vita__)
    if (chk_p) {
        float dp = 0;
        int dc = 0;
        for (int i = 0; i < mesh->total_v * 3; i++)
            dp = fmaxf(dp, fabsf(chk_p[i] - m->pose[buf][i]));
        for (int i = 0; i < mesh->total_v * 4; i++) {
            int e = abs((int)((uint8_t *)chk_c)[i] - (int)((uint8_t *)m->col[buf])[i]);
            dc = e > dc ? e : dc;
        }
        fprintf(stderr, "simdchk %s verts %d place %.7f colour %d lowest %.7f %.7f %.7f\n", m->name, mesh->total_v, dp, dc,
                fl ? fabsf(chk_lo[0] - fl_lo) : 0, fabsf(chk_lo[1] - fby[0]), fabsf(chk_lo[2] - fby[1]));
        free(chk_p);
        free(chk_c);
    }
#endif
    m->posed_lod[buf] = lod;
    band3d_corner_us += real_us() - corners_t;
    if (fl) {
        const float fl_step = pose_step(m, &m->fl_t);
        // Foot lock. World Tour's loops wander and each frame is brought back over the member's mark: a planted foot
        // slid along the floor with it (measured: 2-7 mm a frame typical, 3 cm one frame in ten, up to 33 cm - the user:
        // "the guys slide sometimes and seem not to belong to the background"). The foot touching the floor (within
        // 1.2 cm of the lowest point) is held: the whole body shifts against its slide (from the next pose on), up to
        // 25 cm, and drifts home while both feet are up (a step) and slowly always
        float dsum[2] = {0, 0};
        int planted = 0;
        if (fl_bones) {
            // each foot where its bone puts it (rigid: rolling onto the toes is not a slide), down when its lowest
            // point is within 1.2 cm of the lower foot's
            if (!m->bcen_ok)
                bcen_init(m);
            float flo = fby[0] < fby[1] ? fby[0] : fby[1];
            for (int k = 0; k < 2; k++) {
                float now[3];
                xf(M[k ? 20 : 17], m->bcen[k ? 20 : 17], now);
                bool down = fby[k] < 1e8f && fby[k] < flo + 0.012f;
                if (down && m->fl_have[k] && m->fl_lo < 1e8f) {
                    // both down: the one that moves less holds (the other drags or turns on its toes - averaged,
                    // both slid half)
                    float dx = now[0] - m->fl_prev[k][0], dz = now[2] - m->fl_prev[k][2], q = dx * dx + dz * dz;
                    if (q < 0.08f * 0.08f && (!planted || q < dsum[0] * dsum[0] + dsum[1] * dsum[1]))
                        dsum[0] = dx, dsum[1] = dz, planted = 1;
                }
                memcpy(m->fl_prev[k], now, 12);
                m->fl_have[k] = down;
            }
        }
        for (int k = 0; k < 2 && !fl_bones; k++) {
            if (!fsn[k] || m->fl_lo > 1e8f) {
                m->fl_have[k] = false;
                continue;
            }
            float now[3] = {fsx[k] / fsn[k], fsy[k], fsz[k] / fsn[k]};
            bool down = fsy[k] < fl_lo + 0.012f;
            if (down && m->fl_have[k]) {
                float dx = now[0] - m->fl_prev[k][0], dz = now[2] - m->fl_prev[k][2];
                if (dx * dx + dz * dz < 0.08f * 0.08f)        // (more: a new loop or a cut, not a slide)
                    dsum[0] += dx, dsum[1] += dz, planted++;
            }
            memcpy(m->fl_prev[k], now, 12);
            m->fl_have[k] = down;
        }
        m->fl_lo = fl_lo;
        {
            // Off the floor longer than any jump: a World Tour capture made standing on a riser or a wedge that isn't
            // in this venue (the bassist 1.4 m up in the air for six seconds - the user: "the guy started floating").
            // The body eased down till the feet touch, and back as the capture comes down itself
            const float level = legs ? -m->stands : 0;      // (a heel's height: its loops stand that far in the floor)
            float want = level;
            if (fl_lo < 1e8f && fl_lo + level > 0.05f) {
                if (m->fl_up == 0)
                    m->fl_up = d->stamp;
                if (d->stamp - m->fl_up > 0.7 || fl_lo + level > 1.1f)     // (higher than any jump: at once. World Tour's own go to 0.9 m;
                                                                            // at 0.6 they were pulled down a hand's width at the top, in a frame)
                    want = -fl_lo;
            } else
                m->fl_up = 0;
#ifndef __vita__
            static int nofloat = -1;
            if (nofloat < 0)
                nofloat = getenv("GHV_FLOAT") != NULL;      // tests: as the capture has it
            if (nofloat)
                want = 0;
#endif
            m->fl_dy += (want - m->fl_dy) * (1 - powf(1 - 0.2f, fl_step));
            if (fabsf(m->fl_dy) < 0.001f && want == 0)
                m->fl_dy = 0;
        }
        // a planted foot no longer creeps home (0.5% a frame was a 1 mm glide every frame at 20 cm) unless the shift is
        // past 25 cm; the way home is taken while a foot is lifted; 40 cm at most (the bassist sat at the old 25 cm
        // limit a third of the song, his feet sliding with the capture)
        const float fl_max = legs ? 1 : fl_halves ? 0.25f : 0.40f;
        if (legs)
            ;                               // (feet_plant has it)
        else if (planted) {
            m->fl_off[0] -= dsum[0] / planted;
            m->fl_off[2] -= dsum[1] / planted;
            float q = m->fl_off[0] * m->fl_off[0] + m->fl_off[2] * m->fl_off[2];
            if (fl_halves || q > 0.25f * 0.25f)
                m->fl_off[0] *= powf(0.995f, fl_step), m->fl_off[2] *= powf(0.995f, fl_step);
        } else
            m->fl_off[0] *= powf(0.92f, fl_step), m->fl_off[2] *= powf(0.92f, fl_step);
        float r2 = m->fl_off[0] * m->fl_off[0] + m->fl_off[2] * m->fl_off[2];
        if (r2 > fl_max * fl_max) {
            float k = fl_max / sqrtf(r2);
            m->fl_off[0] *= k, m->fl_off[2] *= k;
        }
        // this pose's shift on, what of it didn't go in with the bones (a pose late the feet slid)
        const float ox = m->fl_off[0] - put[0], oz = m->fl_off[2] - put[2], oy = m->fl_dy - put[1];
        const bool in = put[0] != 0 || put[1] != 0 || put[2] != 0;
        memcpy(m->kept_ls[buf], put, sizeof(put));
#ifdef GPU_SKIN
        if (m->gs > 0) {
            // (all of it, whatever's changed: it's only the bones)
            float (*g)[12] = m->pal[buf]->bone;
            for (int b = 0; b < m->nbones && b < SKIN_BONES; b++) {
                if (!foot_prop(m, b))
                    g[b][3] += ox, g[b][7] += oy, g[b][11] += oz;       // (a stand's own height went in above)
            }
            m->kept_ls[buf][0] += ox, m->kept_ls[buf][1] += oy, m->kept_ls[buf][2] += oz;
            for (int k = 0; k < 2; k++)
                sc->box[k * 3] += ox, sc->box[k * 3 + 1] += oy, sc->box[k * 3 + 2] += oz;
            sc->feet[0] += ox * sc->feet[3], sc->feet[2] += oz * sc->feet[3];
        } else
#endif
        if (!sc->to && (in ? fabsf(ox) > 3e-4f || fabsf(oz) > 3e-4f || fabsf(oy) > 3e-4f : ox != 0 || oz != 0 || oy != 0)) {     // (or it goes in
                                                                                                            // with the next pose's bones)
            m->kept_ls[buf][0] += ox, m->kept_ls[buf][1] += oy, m->kept_ls[buf][2] += oz;
            float * pv = m->pose[buf];
            for (int pi = 0; pi < mesh->nparts; pi++) {
                const B3Part * p = &mesh->parts[pi];
                for (int i = 0; i < p->vc; i++, pv += 3) {
                    // don't drag the stage props (mic stand, drum kit) with the foot-lock shift
                    int b = p->v[i].j[0];
                    if (foot_prop(m, b)) {
                        if (b >= 123 && b <= 125 && !in)
                            pv[1] += pole;
                        continue;
                    }
                    pv[0] += ox;
                    pv[1] += oy;
                    pv[2] += oz;
                }
            }
        }
    }
#ifndef __vita__
    {
        // tests (GHV_JOINTLOG=1): where each joint is in every pose made, as it's drawn (the body's own axes: the walk over the stage isn't in it), to be looked through for what jumps
        static int joints = -1;
        if (joints < 0)
            joints = getenv("GHV_JOINTLOG") != NULL;
        if (joints && m->nbones >= 128) {
            static const uint8_t b[14] = {1, 3, 6, 8, 9, 10, 12, 13, 14, 15, 16, 17, 19, 20};
            char o[400];
            int n = snprintf(o, sizeof(o), "joint %s %.4f", m->name, d->stamp);
            if (!m->bcen_ok)
                bcen_init(m);
            for (int k = 0; k < 14; k++) {
                float q[3];
                xf(M[b[k]], m->bcen[b[k]], q);
                n += snprintf(o + n, sizeof(o) - (size_t)n, " %.4f,%.4f,%.4f", q[0], q[1], q[2]);
            }
            fprintf(stderr, "%s\n", o);
        }
    }
    if (getenv("GHV_FEETLOG")) {
        float lo = 1e9f;
        const float * po = m->pose[buf];
        for (int pi = 0; pi < mesh->nparts; pi++)
            for (int i = 0; i < mesh->parts[pi].vc; i++, po += 3)
                lo = po[1] < lo ? po[1] : lo;
        // each foot (the model's lowest 8 cm, its left and right halves): where it stands and how high, to see a
        // planted foot slide
        double fx[2] = {0, 0}, fz[2] = {0, 0}, fy[2] = {1e9, 1e9};
        int fn[2] = {0, 0};
        po = m->pose[buf];
        for (int pi = 0; pi < mesh->nparts; pi++)
            for (int i = 0; i < mesh->parts[pi].vc; i++, po += 3)
                if (po[1] < lo + 0.08f) {
                    int side = po[0] < 0;
                    fx[side] += po[0], fz[side] += po[2], fn[side]++;
                    fy[side] = po[1] < fy[side] ? po[1] : fy[side];
                }
        fprintf(stderr, "feet %s t%.3f lowest %.3f nb %d lock %d off %.3f %.3f", m->name, d->stamp, lo, m->nbones, d->footlock, m->fl_off[0], m->fl_off[2]);
        for (int k = 0; k < 2; k++)
            if (fn[k])
                fprintf(stderr, " f%d %.3f %.3f %.3f", k, fx[k] / fn[k], fy[k], fz[k] / fn[k]);
        if (m->nbones >= 128) {
            // each foot by its bones (17/20 + toes 25/26) as drawn: where it is and its lowest point
            if (!m->bcen_ok)
                bcen_init(m);
            float by[2] = {1e9f, 1e9f};
            po = m->pose[buf];
            for (int pi = 0; pi < mesh->nparts; pi++)
                for (int i = 0; i < mesh->parts[pi].vc; i++, po += 3) {
                    int jb = mesh->parts[pi].v[i].j[0], sd = jb == 17 || jb == 25 ? 0 : jb == 20 || jb == 26 ? 1 : -1;
                    if (sd >= 0 && po[1] < by[sd])
                        by[sd] = po[1];
                }
            for (int k = 0; k < 2; k++) {
                float q[3];
                xf(M[k ? 20 : 17], m->bcen[k ? 20 : 17], q);
                fprintf(stderr, " b%d %.3f %.3f %.3f", k, q[0] + m->fl_off[0], by[k], q[2] + m->fl_off[2]);
            }
        }
        fprintf(stderr, "\n");
    }
    // tests: a member pulled out of shape (a triangle's edge a quarter metre longer than bound: an arm flung off) or
    // off the floor (the lowest point well up, not in a jump) - "arms getting flinged", "the guy started floating"
    static int sane = -1;
    if (sane < 0)
        sane = getenv("GHV_SANELOG") != NULL;
    if (sane && m->nbones > 14 && (strstr(m->name, "guitarist") || strstr(m->name, "bassist")))
        fprintf(stderr, "hands %s t%.3f L %.3f %.3f %.3f R %.3f %.3f %.3f G %.3f %.3f %.3f fa %d fb %d wb %.2f E %.3f %.3f %.3f\n", m->name, d->stamp,
                M[10][3] - M[1][3], M[10][7] - M[1][7], M[10][11] - M[1][11], M[14][3] - M[112][3], M[14][7] - M[112][7],
                M[14][11] - M[112][11], M[112][3] - M[1][3], M[112][7] - M[1][7], M[112][11] - M[1][11], d->fa, d->fb, d->wb,
                M[13][3] - M[1][3], M[13][7] - M[1][7], M[13][11] - M[1][11]);
    {
        // tests: every bone of one member, every frame (GHV_BONEDUMP=<name part>): which one twitches
        static const char * bd = (const char *)1;
        if (bd == (const char *)1)
            bd = getenv("GHV_BONEDUMP");
        if (bd && strstr(m->name, bd)) {
            fprintf(stderr, "bones %s t%.3f", m->name, d->stamp);
            for (int bn = 0; bn < m->nbones; bn++)
                for (int k = 0; k < 12; k++)
                    fprintf(stderr, " %.4f", M[bn][k]);
            fprintf(stderr, "\n");
        }
    }
    {
        // tests: the arms' joints as turned (degrees between a bone and the next: elbows, wrists, the forearm's twist
        // helpers), every frame - a wrist turned inside out shows as a big number (GHV_WRISTLOG)
        static int wl = -1;
        if (wl < 0)
            wl = getenv("GHV_WRISTLOG") != NULL;
        if (wl && m->nbones >= 128 && (strstr(m->name, "guitarist") || strstr(m->name, "bassist") || strstr(m->name, "vocal"))) {
            static const int pr[8][2] = {{8, 9}, {9, 10}, {12, 13}, {13, 14}, {9, 27}, {13, 28}, {8, 21}, {12, 22}};
            fprintf(stderr, "wrist %s t%.3f fa%d", m->name, d->stamp, d->fa);
            for (int k = 0; k < 8; k++) {
                const float * A = M[pr[k][0]], * B = M[pr[k][1]];
                float na[3], nb[3], tr = 0;
                for (int c = 0; c < 3; c++) {
                    na[c] = sqrtf(A[c] * A[c] + A[4 + c] * A[4 + c] + A[8 + c] * A[8 + c]) + 1e-9f;
                    nb[c] = sqrtf(B[c] * B[c] + B[4 + c] * B[4 + c] + B[8 + c] * B[8 + c]) + 1e-9f;
                }
                for (int c = 0; c < 3; c++)
                    tr += (A[c] * B[c] + A[4 + c] * B[4 + c] + A[8 + c] * B[8 + c]) / (na[c] * nb[c]);
                float cc = (tr - 1) * 0.5f;
                cc = cc < -1 ? -1 : cc > 1 ? 1 : cc;
                fprintf(stderr, " %.0f", acosf(cc) * 57.2958f);
            }
            fprintf(stderr, "\n");
        }
    }
    if (sane && m->nbones >= 128 && strstr(m->name, "vocalist")) {
        if (!m->bcen_ok)
            bcen_init(m);
        float P[6][3];
        static const int vb[6] = {122, 124, 125, 10, 14, 6};
        for (int i = 0; i < 6; i++)
            xf(M[vb[i]], m->bcen[vb[i]], P[i]);
        fprintf(stderr, "vox %s t%.3f base %.3f %.3f %.3f clip %.3f %.3f %.3f mic %.3f %.3f %.3f lh %.3f %.3f %.3f rh %.3f %.3f %.3f head %.3f %.3f %.3f fa %d\n",
                m->name, d->stamp, P[0][0], P[0][1], P[0][2], P[1][0], P[1][1], P[1][2], P[2][0], P[2][1], P[2][2], P[3][0], P[3][1], P[3][2],
                P[4][0], P[4][1], P[4][2], P[5][0], P[5][1], P[5][2], d->fa);
    }
    if (sane && m->nbones > 100) {
        // the mic stand (bones that never move in the main loop): where it stands, every frame
        for (int bn = 100; bn < m->nbones && bn < 128; bn++)
            if (m->still[bn]) {
                fprintf(stderr, "stand %s t%.3f bone %d at %.3f %.3f %.3f\n", m->name, d->stamp, bn, M[bn][3], M[bn][7], M[bn][11]);
                break;
            }
    }
#ifndef __vita__
    {
        // tests: the face's vertices that sit furthest from where the head alone would put them (GHV_FACELOG: once a
        // second, the worst ten with their bones and weights)
        static int fl = -1;
        static double flt[8];
        if (fl < 0)
            fl = getenv("GHV_FACELOG") != NULL;
        int slot_ = (int)(((uintptr_t)m >> 6) & 7);
        if (fl && m->nbones >= 128 && lod == 0 && d->stamp - flt[slot_] > 1 && m->nhead) {
            flt[slot_] = d->stamp;
            const float * base = m->pose[buf];
            float best[10] = {0};
            int bp_[10] = {0}, bi_[10] = {0};
            for (int pi = 0; pi < mesh->nparts; pi++) {
                const B3Part * p = &mesh->parts[pi];
                for (int i = 0; i < p->vc; i++) {
                    const B3Vert * v = &p->v[i];
                    if (v->j[0] != 6 && !(v->j[0] >= 63 && v->j[0] <= 92))
                        continue;
                    float r[3];
                    xf(M[6], v->p, r);
                    float dx = base[i * 3] - r[0], dy = base[i * 3 + 1] - r[1], dz = base[i * 3 + 2] - r[2];
                    float e = sqrtf(dx * dx + dy * dy + dz * dz);
                    for (int k = 0; k < 10; k++)
                        if (e > best[k]) {
                            for (int q = 9; q > k; q--)
                                best[q] = best[q - 1], bp_[q] = bp_[q - 1], bi_[q] = bi_[q - 1];
                            best[k] = e, bp_[k] = pi, bi_[k] = i;
                            break;
                        }
                }
                base += p->vc * 3;
            }
            for (int k = 0; k < 10 && best[k] > 0.005f; k++) {
                const B3Vert * v = &mesh->parts[bp_[k]].v[bi_[k]];
                fprintf(stderr, "face %s t%.2f off %.3f part %d v %d at %.3f %.3f %.3f bones %d %d %d w %d %d %d\n", m->name, d->stamp,
                        best[k], bp_[k], bi_[k], v->p[0], v->p[1], v->p[2], v->j[0], v->j[1], v->j[2], v->w[0], v->w[1], v->w[2]);
            }
        }
    }
#endif
    if (sane) {
        float lo = 1e9f, worst = 0;
        int wpart = -1, wbone = -1, wbone2 = -1;
        const float * base = m->pose[buf];
        for (int pi = 0; pi < mesh->nparts; pi++) {
            const B3Part * p = &mesh->parts[pi];
            for (int i = 0; i < p->vc; i++)
                lo = fminf(lo, base[i * 3 + 1]);
            for (int t = 0; t < p->tc; t++) {
                const uint16_t * tri = p->idx + t * 3;
                for (int e = 0; e < 3; e++) {
                    int a = tri[e], b = tri[(e + 1) % 3];
                    float bl = 0, pl = 0;
                    for (int c = 0; c < 3; c++) {
                        float x = p->v[a].p[c] - p->v[b].p[c], y = base[a * 3 + c] - base[b * 3 + c];
                        bl += x * x;
                        pl += y * y;
                    }
                    float grow = sqrtf(pl) - sqrtf(bl);
                    if (grow > worst) {
                        worst = grow;
                        wpart = pi;
                        wbone = p->v[a].j[0];
                        wbone2 = p->v[b].j[0];
                    }
                }
            }
            base += p->vc * 3;
        }
        if (worst > 0.25f || lo > 0.12f)
            fprintf(stderr, "sane %s t%.2f lod %d stretch %.2f m (part %d bone %d) lowest %.3f to %d\n", m->name, d->stamp, lod,
                    worst, wpart, wbone, lo, wbone2);
        // and thrown: the left hand, the right, the head, the hips (bones 10 14 6 1) moved further in a frame than a
        // body can (15 cm at 60 a second: 9 m/s) - "the arms just start swinging", "thrown off up"
        static const int track[4] = {10, 14, 6, 1};
        static const Band3D * who[8];
        static float was[8][4][3];
        static double was_t[8];
        int slot = -1;
        for (int k = 0; k < 8 && slot < 0; k++)
            if (who[k] == m)
                slot = k;
        for (int k = 0; k < 8 && slot < 0; k++)
            if (!who[k]) {
                who[k] = m;
                slot = k;
                was_t[k] = -1;
            }
        if (slot >= 0) {
            double sum[4][3] = {{0}};
            int cnt[4] = {0};
            base = m->pose[buf];
            for (int pi = 0; pi < mesh->nparts; pi++) {
                const B3Part * p = &mesh->parts[pi];
                for (int i = 0; i < p->vc; i++)
                    for (int k = 0; k < 4; k++)
                        if (p->v[i].j[0] == track[k] && p->v[i].w[0] > 200) {
                            for (int c = 0; c < 3; c++)
                                sum[k][c] += base[i * 3 + c];
                            cnt[k]++;
                        }
                base += p->vc * 3;
            }
            double dt = d->stamp - was_t[slot];
            for (int k = 0; k < 4; k++) {
                if (!cnt[k])
                    continue;
                float now[3];
                for (int c = 0; c < 3; c++)
                    now[c] = (float)(sum[k][c] / cnt[k]);
                if (was_t[slot] >= 0 && dt > 0.001 && dt < 0.05) {
                    float dx = now[0] - was[slot][k][0], dy = now[1] - was[slot][k][1], dz = now[2] - was[slot][k][2];
                    float dd = sqrtf(dx * dx + dy * dy + dz * dz);
                    if (dd > 0.15f)
                        fprintf(stderr, "thrown %s t%.2f lod %d bone %d moved %.2f m in %.3f s (%.2f %.2f %.2f)\n", m->name,
                                d->stamp, lod, track[k], dd, dt, dx, dy, dz);
                }
                memcpy(was[slot][k], now, 12);
            }
            {
                // swinging: each hand's path about the hips (its travel with the body taken out), told as metres a
                // second over each quarter second
                static float rel_was[8][2][3], path[8][2];
                static double win_t[8];
                static int have_rel[8];
                for (int h = 0; h < 2 && cnt[h] && cnt[3]; h++) {
                    float rel[3];
                    for (int c = 0; c < 3; c++)
                        rel[c] = (float)(sum[h][c] / cnt[h] - sum[3][c] / cnt[3]);
                    if (have_rel[slot] & (1 << h)) {
                        float dx = rel[0] - rel_was[slot][h][0], dy = rel[1] - rel_was[slot][h][1], dz = rel[2] - rel_was[slot][h][2];
                        path[slot][h] += sqrtf(dx * dx + dy * dy + dz * dz);
                    }
                    memcpy(rel_was[slot][h], rel, 12);
                    have_rel[slot] |= 1 << h;
                }
                if (d->stamp - win_t[slot] >= 0.25) {
                    if (win_t[slot] > 0)
                        fprintf(stderr, "swing %s t%.2f L %.2f R %.2f\n", m->name, d->stamp, path[slot][0] / (d->stamp - win_t[slot]),
                                path[slot][1] / (d->stamp - win_t[slot]));
                    path[slot][0] = path[slot][1] = 0;
                    win_t[slot] = d->stamp;
                }
            }
            was_t[slot] = d->stamp;
        }
    }
#endif
    {
        // the fret hand's palm, as posed (the middle of what its bone carries): the neck shot looks at it
        // (every model with World Tour's skeleton, not only those with finger poses: without, the fret shot aimed a
        // hand's height over the chest and the hand sat at the picture's edge - Judy's half off it)
        int pb = m->nfing ? m->palm : m->nbones == 128 && (strstr(m->name, "guitarist") || strstr(m->name, "bassist") || strstr(m->name, "vocal")) ? 10 : -1;
        // (x turned as well as z, as the model's drawn now: band_flip)
        int palm_mirror = band_flip() ? 1 : 0;
        if (pb >= 0 && lod == 0) {
            // (its bone's own middle, not its skin's: the skin's middle took the fingers' weights with it and jumped 6-9 cm at every
            // chord - the close shots aim here, and the guitarist shook in the picture, "the guitarist is fucking vibrating".
            // GHV_PALMSKIN: as before. Not summed for nothing: that was a pass over every corner a pose)
            double sum[3] = {0, 0, 0};
            int n = 0;
            static int skin = -1, fhlog = -1;
#ifndef __vita__
            if (skin < 0)
                skin = getenv("GHV_PALMSKIN") != NULL, fhlog = getenv("GHV_FRETHAND") != NULL;
#else
            skin = fhlog = 0;
#endif
            if (!m->palm_has || skin || fhlog) {
                const float * po = m->pose[buf];
                for (int pi = 0; pi < mesh->nparts; pi++) {
                    const B3Part * p = &mesh->parts[pi];
                    for (int i = 0; i < p->vc; i++, po += 3)
                        if (p->v[i].j[0] == pb) {
#ifdef GPU_SKIN
                            if (!sc->to && m->gs <= 0)
#else
                            if (!sc->to)
#endif
                                sum[0] += po[0], sum[1] += po[1], sum[2] += po[2];
                            n++;
                        }
                }
                m->palm_has = n ? 1 : -1;
            }
            if (m->palm_has > 0) {
                // (z alone flipped, as band3d_anchor does: the model's frame to the stage's is a mirror in z)
                if (skin && n) {
                    m->palm_now[0] = (float)((palm_mirror ? -1 : 1) * sum[0] / n);
                    m->palm_now[1] = (float)(sum[1] / n);
                    m->palm_now[2] = (float)(-sum[2] / n);
                }
                if (!skin) {
                    if (!m->bcen_ok)
                        bcen_init(m);
                    float q[3];
                    xf(M[pb], m->bcen[pb], q);
                    m->palm_now[0] = (palm_mirror ? -1 : 1) * q[0];
                    m->palm_now[1] = q[1];
                    m->palm_now[2] = -q[2];
                    xf(M[14], m->bcen[14], q);
                    m->strum_now[0] = band_flip() ? -q[0] : q[0], m->strum_now[1] = q[1], m->strum_now[2] = -q[2];
                }
#ifndef __vita__
                if (fhlog && n && m->nbones >= 128) {
                    // tests: the fret hand on the guitar (its middle in the guitar's own bound axes)
                    float P[12] = {1, 0, 0, (float)(sum[0] / n), 0, 1, 0, (float)(sum[1] / n), 0, 0, 1, (float)(sum[2] / n)}, q[12];
                    if (rel34(M[GUITAR_BODY], P, q))
                        fprintf(stderr, "fh %s t%.3f fa%d %.3f %.3f %.3f\n", m->name, d->stamp, d->fa, q[3], q[7], q[11]);
                    if (m->arm_ok > 0) {
                        float w0[3];
                        if (!m->bcen_ok)
                            bcen_init(m);
                        xf(M[ARM_PALM], m->bcen[ARM_PALM], w0);
                        P[3] = w0[0], P[7] = w0[1], P[11] = w0[2];
                        if (rel34(M[GUITAR_BODY], P, q))
                            fprintf(stderr, "stage3 %s t%.3f %.3f %.3f %.3f\n", m->name, d->stamp, q[3], q[7], q[11]);
                    }
                }
#endif
            }
        }
    }
}

// The worker: a slot a member, the song's four and the menus' four (sharing four, whoever got none was posed once and stood like a statue). The main thread puts a model and how it's to be posed in a free slot (1),
// the worker poses it into its back buffer (2), the main thread swaps it to the front when it next draws it (0)
typedef struct {
    Band3D * m;
    Band3DDraw d;
    int state;                  // 0 free, 1 asked, 2 done; __atomic
    int64_t asked;              // when (plat_now_us)
    int to;                     // which of its stream's buffers it goes straight into, from 1 (0: its back one in main memory, sent after)
} Job;

enum { JOBS = 10 };
static Job jobs[JOBS];
static bool worker_on;
static int worker_stop, workers_live;   // __atomic: the game quitting (the workers ran on into SDL shut down and crashed)
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_there = PTHREAD_COND_INITIALIZER;

// the workers told there's one for them (they looked a thousand times a second each, whether there was or not, and a pose waited up to a thousandth for one that slept)
static void work_call(void)
{
    pthread_mutex_lock(&work_lock);
    pthread_cond_broadcast(&work_there);
    pthread_mutex_unlock(&work_lock);
}

static bool work_waits(void)
{
    for (int i = 0; i < JOBS; i++)
        if (__atomic_load_n(&jobs[i].state, __ATOMIC_ACQUIRE) == 1)
            return true;
    return false;
}

// a moment of waiting for a pose that's under way: a third of a millisecond's work on a PC. First on the spot, then asleep for as little as there is
static void pose_breath(int i)
{
#if defined(__x86_64__) || defined(__i386__)
    if (i < 2000) {
        __builtin_ia32_pause();
        return;
    }
#elif defined(__aarch64__)
    if (i < 2000) {
        __asm__ volatile("yield");
        return;
    }
#endif
    (void)i;
    plat_sleep_us(100);
}

// nobody else at m's pose from here on: one that isn't begun is taken back, one that is is seen through. (Only the first was waited for at a cut, and what was under way called nobody's: a worker and the
// main thread put two poses into one body at once, and whichever was done last was shown)
static void pose_mine(Band3D * m)
{
    if (m->job < 0)
        return;
    int asked = 1;
    __atomic_compare_exchange_n(&jobs[m->job].state, &asked, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    for (int i = 0; __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) == 3; i++)
        pose_breath(i);
    __atomic_store_n(&jobs[m->job].state, 0, __ATOMIC_RELEASE);
}

// two workers share the band (a member each at a time, claimed: 1 asked -> 3 being posed -> 2 done): one posing all
// four fell behind on the Vita, and the band moved in jerks
static int worker(void * arg)
{
    int me = (int)(intptr_t)arg;
    uint64_t spent = 0;
    int posed = 0, verts = 0;
    __atomic_add_fetch(&workers_live, 1, __ATOMIC_ACQ_REL);
    while (!__atomic_load_n(&worker_stop, __ATOMIC_ACQUIRE)) {
        bool did = false;
        for (int i = 0; i < JOBS; i++) {
            int expect = 1;
            if (__atomic_compare_exchange_n(&jobs[i].state, &expect, 3, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                Band3D * m = jobs[i].m;
                uint64_t t0 = (uint64_t)plat_now_us();
                scratch_worker[me].to = jobs[i].to;
                pose_model(m, &jobs[i].d, m->front ^ 1, &scratch_worker[me]);
                jobs[i].to = scratch_worker[me].to;
                spent += (uint64_t)plat_now_us() - t0;
                verts += m->lod[m->posed_lod[m->front ^ 1]].total_v;
                if (++posed == 3000) {
                    // in the log (the Vita's too): what the band costs
                    plat_log("band3d: %d us a pose, %d vertices each", (int)(spent / 3000), verts / 3000);
                    spent = 0;
                    posed = verts = 0;
                }
                __atomic_store_n(&jobs[i].state, 2, __ATOMIC_RELEASE);
                did = true;
            }
        }
        if (!did) {
            pthread_mutex_lock(&work_lock);
            while (!work_waits() && !__atomic_load_n(&worker_stop, __ATOMIC_ACQUIRE))
                pthread_cond_wait(&work_there, &work_lock);
            pthread_mutex_unlock(&work_lock);
        }
    }
    __atomic_sub_fetch(&workers_live, 1, __ATOMIC_ACQ_REL);
    return 0;
}

void band3d_quit(void)
{
    if (!worker_on)
        return;
    __atomic_store_n(&worker_stop, 1, __ATOMIC_RELEASE);
    work_call();
    for (int i = 0; i < 500 && __atomic_load_n(&workers_live, __ATOMIC_ACQUIRE) > 0; i++)
        plat_sleep_us(2000);            // (a pose takes a few ms; at most a second)
}

// a model about to go: off the worker's hands first
void band3d_release(Band3D * m)
{
    if (!m || m->job < 0)
        return;
    // (asked for and not begun: taken back. Waited for, a worker that never came - no memory for its thread - was
    // waited for for ever)
    pose_mine(m);
    jobs[m->job].m = NULL;
    m->job = -1;
}

int band3d_bones(const Band3D * m)
{
    return m ? m->nbones : 0;
}

float * band3d_live(Band3D * m)
{
    if (!m || !m->mats)
        return NULL;
    size_t fb = (size_t)m->nbones * 12 * sizeof(float);
    for (int i = 0; i < 2; i++)
        if (!m->live_buf[i] && !(m->live_buf[i] = malloc(fb)))
            return NULL;
    const float * busy = NULL;
#if !defined(__EMSCRIPTEN__) && !defined(GHV_POSE_MAIN)
    if (m->job >= 0) {
        int st = __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE);
        if (st == 1 || st == 3)
            busy = jobs[m->job].d.live;
    }
#endif
    float * b = m->live_buf[0] == busy ? m->live_buf[1] : m->live_buf[1] == busy ? m->live_buf[0] : m->live_buf[m->live_i ^= 1];
    memcpy(b, m->mats, fb);
    return b;
}

static void bcen_init(Band3D * m)
{
        // (once: each bone's vertices' middle)
        double acc[128][4];
        memset(acc, 0, sizeof(acc));
        const B3Mesh * me = &m->lod[0];
        for (int pi = 0; pi < me->nparts; pi++)
            for (int i = 0; i < me->parts[pi].vc; i++) {
                if (ROUND_IN(&me->parts[pi], i))
                    continue;
                const B3Vert * v = &me->parts[pi].v[i];
                if (v->j[0] == RARM_PALM && ADDED_IN(&me->parts[pi], i))
                    continue;           // (the pick isn't the palm: four points of it moved the palm's middle, and no hand could be made of that)
                if (v->j[0] < 128)
                    for (int c = 0; c < 3; c++)
                        acc[v->j[0]][c] += v->p[c];
                if (v->j[0] < 128)
                    acc[v->j[0]][3] += 1;
            }
        for (int b = 0; b < 128; b++)
            for (int c = 0; c < 3; c++)
                m->bcen[b][c] = acc[b][3] > 0 ? (float)(acc[b][c] / acc[b][3]) : 0;
        m->bcen_ok = 1;
#ifndef __vita__
        if (getenv("GHV_GTRLOG") && m->nfing)
            for (int i = 0; i < m->nfing; i++) {
                int b = m->fing[i];
                const float * c = m->bcen[b], * p = m->bcen[m->palm];
                fprintf(stderr, "fing %s %d bone %d dist %.3f\n", m->name, i, b,
                        sqrtf((c[0] - p[0]) * (c[0] - p[0]) + (c[1] - p[1]) * (c[1] - p[1]) + (c[2] - p[2]) * (c[2] - p[2])));
            }
        if (getenv("GHV_GTRLOG"))
            for (int b = 104; b < 128; b++)
                if (acc[b][3] > 0)
                    fprintf(stderr, "gtrmesh %s bone %d verts %.0f at %.3f %.3f %.3f\n", m->name, b, acc[b][3], m->bcen[b][0], m->bcen[b][1], m->bcen[b][2]);
#endif
        // the mic's long way and which end is its head: its vertices' spread, the end whose slice is the wider
        if (m->nbones >= 128 && acc[125][3] > 8) {
            const float * c = m->bcen[125];
            double C[3][3] = {{0}};
            for (int pi = 0; pi < me->nparts; pi++)
                for (int i = 0; i < me->parts[pi].vc; i++) {
                    if (ROUND_IN(&me->parts[pi], i))
                        continue;
                    const B3Vert * v = &me->parts[pi].v[i];
                    if (v->j[0] != 125)
                        continue;
                    for (int a = 0; a < 3; a++)
                        for (int b = 0; b < 3; b++)
                            C[a][b] += (v->p[a] - c[a]) * (v->p[b] - c[b]);
                }
            double ax[3] = {1, 1, 1};
            for (int it = 0; it < 40; it++) {       // (the spread's main axis: powers of it)
                double n[3] = {0, 0, 0}, l = 0;
                for (int a = 0; a < 3; a++)
                    for (int b = 0; b < 3; b++)
                        n[a] += C[a][b] * ax[b];
                for (int a = 0; a < 3; a++)
                    l += n[a] * n[a];
                l = sqrt(l) + 1e-12;
                for (int a = 0; a < 3; a++)
                    ax[a] = n[a] / l;
            }
            double lo = 1e9, hi = -1e9, rad_lo = 0, rad_hi = 0;
            int n_lo = 0, n_hi = 0;
            for (int pass = 0; pass < 2; pass++)
                for (int pi = 0; pi < me->nparts; pi++)
                    for (int i = 0; i < me->parts[pi].vc; i++) {
                        if (ROUND_IN(&me->parts[pi], i))
                            continue;
                        const B3Vert * v = &me->parts[pi].v[i];
                        if (v->j[0] != 125)
                            continue;
                        double d[3] = {v->p[0] - c[0], v->p[1] - c[1], v->p[2] - c[2]}, t = d[0] * ax[0] + d[1] * ax[1] + d[2] * ax[2];
                        if (pass == 0) {
                            lo = t < lo ? t : lo;
                            hi = t > hi ? t : hi;
                        } else {
                            double r2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - t * t, r = sqrt(r2 > 0 ? r2 : 0), len = hi - lo;
                            if (t < lo + len * 0.25)
                                rad_lo += r, n_lo++;
                            else if (t > hi - len * 0.25)
                                rad_hi += r, n_hi++;
                        }
                    }
#ifndef __vita__
            if (getenv("GHV_MICLOG")) {
                fprintf(stderr, "micmesh %s len %.3f rad_lo %.4f (%d) rad_hi %.4f (%d) axis %.2f %.2f %.2f\n", m->name, hi - lo,
                        n_lo ? rad_lo / n_lo : 0, n_lo, n_hi ? rad_hi / n_hi : 0, n_hi, ax[0], ax[1], ax[2]);
                for (int b = 115; b < 128; b++)
                    if (acc[b][3] > 0)
                        fprintf(stderr, "micmesh %s bone %d verts %.0f at %.3f %.3f %.3f\n", m->name, b, acc[b][3], m->bcen[b][0], m->bcen[b][1], m->bcen[b][2]);
            }
#endif
            if (n_lo && n_hi && hi - lo > 0.05) {
                bool head_hi = rad_hi / n_hi > rad_lo / n_lo;
                for (int a = 0; a < 3; a++) {
                    m->mic_head[a] = (float)(c[a] + ax[a] * (head_hi ? hi : lo));
                    m->mic_tail[a] = (float)(c[a] + ax[a] * (head_hi ? lo : hi));
                }
                m->mic_ends = 1;
            }
        }
#ifndef __vita__
        if (getenv("GHV_STANDLOG"))
            for (int b = 100; b < 128; b++)
                fprintf(stderr, "bcen %s bone %d verts %.0f still %d at %.2f %.2f %.2f\n", m->name, b, acc[b][3], m->still[b], m->bcen[b][0], m->bcen[b][1], m->bcen[b][2]);
#endif
}

static bool acc_ok(const Band3D * m, int b)
{
    return m->bcen_ok && (m->bcen[b][0] != 0 || m->bcen[b][1] != 0 || m->bcen[b][2] != 0);
}

void band3d_live_done(Band3D * m, float * mats, int posed_bones)
{
    if (!m || !mats || m->nbones < 2)
        return;
    // on his mark as the model's own frames were put (half the hips' wander from their middle taken back)
    float ox = 0, oz = 0;
    if (m->centred) {
        float x, z;
        hips_at(mats + 12, m->steady, &x, &z);
        ox = (x - m->centre[0]) * CENTRE, oz = (z - m->centre[1]) * CENTRE;
    }
    static int slide = -1, hips = -1;
    if (slide < 0) {
#ifndef __vita__
        slide = getenv("GHV_STANDSLIDE") != NULL;      // tests: the stand as the capture moves it
        hips = getenv("GHV_STANDHIPS") != NULL;        // tests: the body pulled to the mark, away from its stand
#else
        slide = 0, hips = 0;
#endif
    }
    // A capture with the stand in it (the singer working the mic on it): the whole capture moved so its stand stands
    // where the own loop's does - the stand still never slides, and the singer stays at it. Pulling the body to the
    // mark instead left them singing a metre from the mic, hands empty (the user: "the biggest issue is the vocalist").
    // A capture whose stand is far off (put by, a handheld move) keeps to the mark as before
    if (!slide && !hips) {
        int sb = -1;
        for (int bn = 100; bn < posed_bones && bn < m->nbones && bn < 256; bn++)
            if (m->still[bn]) {
                sb = bn;
                break;
            }
        if (sb >= 0 && sb < 128 && m->mats && !m->bcen_ok)
            bcen_init(m);
        if (sb >= 0 && sb < 128 && m->mats && acc_ok(m, sb)) {
            float cap[3], own[3], hip[3];
            xf(mats + sb * 12, m->bcen[sb], cap);
            xf(m->mats + sb * 12, m->bcen[sb], own);
            xf(mats + 1 * 12, m->bcen[1], hip);
            float dx = cap[0] - own[0], dz = cap[2] - own[2];
            float sx = cap[0] - hip[0], sz = cap[2] - hip[2];
#ifndef __vita__
            if (getenv("GHV_STANDLOG"))
                fprintf(stderr, "standfit %s d %.2f %.2f stand-hips %.2f\n", m->name, dx, dz, sqrtf(sx * sx + sz * sz));
#endif
            if (dx * dx + dz * dz < 3.0f * 3.0f && sx * sx + sz * sz < 1.2f * 1.2f) {
                for (int bn = 0; bn < posed_bones && bn < m->nbones && bn < 256; bn++) {
                    mats[bn * 12 + 3] -= dx;
                    mats[bn * 12 + 11] -= dz;
                }
                return;
            }
        }
    }
    for (int bn = 0; bn < posed_bones && bn < m->nbones && bn < 256; bn++) {
        if (m->still[bn]) {
            // the mic stand stays on the mark, where the own loop has it: a capture carries it about with the
            // singer's travel (and that travel is then pulled back to the mark), and it slid metres over the floor
            // in every moment (the user: "the microphone stands still slides"). The singer's mic is in the hand
            if (!slide)
                memcpy(mats + bn * 12, m->mats + bn * 12, 12 * sizeof(float));
            continue;
        }
        mats[bn * 12 + 3] -= ox;
        mats[bn * 12 + 11] -= oz;
    }
}

void band3d_begin(bool clear)
{
    gfx_mesh_begin(clear);
}

void band3d_end(void)
{
    gfx_mesh_end();
}

static bool reuse_pose;
static int pose_stride = 1;             // a member posed every this many frames (the Vita running long: 2)

int band3d_pose_state(const Band3D * m, unsigned * poses)
{
    *poses = m ? m->fz_n : 0;
    return m && m->job >= 0 ? __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) : -1;
}

void band3d_reuse(bool on)
{
    reuse_pose = on;
}

static bool dry_run;
void band3d_dry(bool on)
{
    dry_run = on;
}

// somewhere else now, in another light, doing something else: nothing of where they were, how they stood or were moving is carried over into the next pose
void band3d_fresh(Band3D * m)
{
    if (!m)
        return;
    band3d_release(m);
    m->have_prev = false, m->prev_t = -1e9;
    if (m->ine)
        m->ine->have_src = m->ine->have_raw2 = m->ine->have2 = m->ine->on = m->ine->pend = m->ine->fading = false;
    m->kept_ok[0] = m->kept_ok[1] = false;
    m->fl_off[0] = m->fl_off[1] = m->fl_off[2] = m->fl_dy = 0;
    m->fl_have[0] = m->fl_have[1] = false;
}

void band3d_anew(Band3D * m)
{
    if (!m || !m->posed)
        return;
    m->skip++, m->anew = true;
#ifndef __vita__
    m->fz_t++, m->fz_said++;
#endif
}

void band3d_restart(Band3D * m)
{
    if (m)
        m->skip = 0, m->anew = false, m->turn = 0;
}

double band3d_clock(const Band3D * m)
{
    return plat_now_us() / 1e6 + (m ? m->skip : 0);
}

// a device behind its frame rate: hair's edges cut, not blended (10-odd draws of 200; a member fading in or out keeps them,
// being drawn by them alone)
static bool no_soft;
void band3d_soft(bool on)
{
    no_soft = !on;
}

void band3d_quality(int stride, bool far_body)
{
#ifndef __vita__
    if (getenv("GHV_BANDQ"))            // tests: "stride far" as the Vita's last levels would have it
        sscanf(getenv("GHV_BANDQ"), "%d %d", &stride, (int *)&(int){0}), far_body = strchr(getenv("GHV_BANDQ"), ' ') && atoi(strchr(getenv("GHV_BANDQ"), ' ') + 1);
#endif
    pose_stride = stride < 1 ? 1 : stride > 3 ? 3 : stride;
    far_only = far_body;
}

#ifdef GHV_VITATEST
// test builds: a seal after each of a member's buffers. Whatever breaks one says so in the log, instead of a crash somewhere else ten seconds on
enum { SEAL = 64 };
static void pose_seals(Band3D * m, bool set)
{
    static int told;
    for (int i = 0; i < 5; i++) {
        if (!m->st_px[i])
            continue;
        uint8_t * e[2] = {(uint8_t *)m->st_px[i] + (size_t)m->st_cap * 12, (uint8_t *)m->st_pc[i] + (size_t)m->st_cap * 4};
        for (int k = 0; k < 2; k++)
            for (int b = 0; b < SEAL; b++) {
                if (!set && e[k][b] != 0xA5 && told++ < 20)
                    plat_log("test: SEAL BROKEN: %s's buffer %d, its %s, byte %d", m->name, i, k ? "colours" : "corners", b);
                e[k][b] = 0xA5;
            }
    }
}
#else
enum { SEAL = 0 };
#endif

static void pose_stream(Band3D * m, int nv)
{
    if (!m->st_cap) {
        int cap = m->lod[0].total_v > m->lod[1].total_v ? m->lod[0].total_v : m->lod[1].total_v;
        bool ok = cap > 0;
        for (int i = 0; i < 5 && ok; i++) {
            m->st_xyz[i] = gfx_vbo_stream((size_t)cap * 12 + SEAL);
            m->st_col[i] = gfx_vbo_stream((size_t)cap * 4 + SEAL);
            ok = m->st_xyz[i] && m->st_col[i];
            m->st_px[i] = gfx_vbo_at(m->st_xyz[i]), m->st_pc[i] = gfx_vbo_at(m->st_col[i]);
            if (!m->st_px[i] || !m->st_pc[i])
                m->st_px[i] = NULL;
        }
        if (!ok)
            pose_stream_free(m);
        m->st_cap = ok ? cap : -1;
        m->st_dirty = true;
#ifdef GHV_VITATEST
        if (ok)
            pose_seals(m, true);
#endif
    }
#ifdef GHV_VITATEST
    if (m->st_cap > 0)
        pose_seals(m, false);
#endif
    if (m->st_cap <= 0 || !m->st_dirty)
        return;
    if (nv > m->st_cap) {       // (a model given more vertices since: from main memory, as before)
        if (m->job >= 0)
            for (int i = 0; __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) == 3; i++)
                pose_breath(i);
        pose_stream_free(m);
        m->st_cap = -1;
        return;
    }
    m->st_dirty = false;
    m->st_at = (m->st_at + 1) % 5;
    if (m->st_px[m->st_at]) {
        // (never through GL where the worker writes straight into them: an update of a buffer drawn in the last four frames gives it other
        // memory, and the worker went on writing at the old place, by then somebody else's: the Vita crashed in vitaGL's free, some songs in)
        memcpy(m->st_px[m->st_at], m->pose[m->front], (size_t)nv * 12);
        memcpy(m->st_pc[m->st_at], m->col[m->front], (size_t)nv * 4);
        return;
    }
    gfx_vbo_update(m->st_xyz[m->st_at], m->pose[m->front], (size_t)nv * 12);
    gfx_vbo_update(m->st_col[m->st_at], m->col[m->front], (size_t)nv * 4);
}

#ifdef GPU_SKIN
// what the parts are painted with, each kind of it once (a rocker's thirty-odd parts are of a dozen): of[] which one each part's is. How many there are; 0: more than the GPU's told of
static int gpu_paints(const B3Mesh * me, const PartMat * all[SKIN_PARTS], uint8_t of[256])
{
    int n = 0;
    for (int i = 0; i < me->nparts; i++) {
        int k = 0;
        while (k < n && memcmp(all[k], &me->parts[i].mat, sizeof(PartMat)))
            k++;
        if (k == SKIN_PARTS)
            return 0;
        if (k == n)
            all[n++] = &me->parts[i].mat;
        of[i] = (uint8_t)k;
    }
    return n;
}

static bool gpu_corners(B3Mesh * me)
{
    const PartMat * all[SKIN_PARTS];
    uint8_t of[256];
    SkinCorner * c = me->nparts <= 256 && gpu_paints(me, all, of) ? malloc((size_t)me->total_v * sizeof(SkinCorner)) : NULL;
    if (!c)
        return false;
    int k = 0;
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc; i++, k++) {
            const B3Vert * v = &me->parts[pi].v[i];
            const bool two = v->w[1] != 0, three = two && v->w[2] != 0;
            for (int a = 0; a < 3; a++) {
                const float n = v->n[a] < -1 ? -1 : v->n[a] > 1 ? 1 : v->n[a];
                c[k].p[a] = v->p[a], c[k].n[a] = (int16_t)(n * 32767);
            }
            c[k].n[3] = 0;
            c[k].j[0] = v->j[0], c[k].j[1] = two ? v->j[1] : v->j[0], c[k].j[2] = three ? v->j[2] : v->j[0], c[k].j[3] = of[pi];
            c[k].w[0] = 0, c[k].w[1] = two ? v->w[1] : 0, c[k].w[2] = three ? v->w[2] : 0, c[k].w[3] = v->w[3];
        }
    if (me->sk_vb)
        gfx_vbo_update(me->sk_vb, c, (size_t)me->total_v * sizeof(SkinCorner));
    else
        me->sk_vb = gfx_vbo(c, (size_t)me->total_v * sizeof(SkinCorner), false);
    free(c);
    return me->sk_vb != 0;
}

// the furthest out on each bone, fourteen ways: how a pose's size and its feet are known without going through every corner
static bool gpu_few_find(B3Mesh * me)
{
    enum { WAYS = 14 };
    static const float way[WAYS][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0.577f, 0.577f, 0.577f}, {-0.577f, 0.577f, 0.577f}, {0.577f, -0.577f, 0.577f},
                                       {-0.577f, -0.577f, 0.577f}, {0.577f, 0.577f, -0.577f}, {-0.577f, 0.577f, -0.577f}, {0.577f, -0.577f, -0.577f}, {-0.577f, -0.577f, -0.577f}};
    typedef struct { const B3Vert * v[WAYS]; float far_[WAYS]; int n; } Out;
    Out * out = calloc(256, sizeof(Out));
    me->few = malloc(256 * WAYS * sizeof(B3Vert)), me->few_n = malloc(256 * WAYS * sizeof(float));
    if (!out || !me->few || !me->few_n) {
        free(out);
        return false;
    }
    for (int pi = 0; pi < me->nparts; pi++)
        for (int i = 0; i < me->parts[pi].vc; i++) {
            const B3Vert * v = &me->parts[pi].v[i];
            Out * o = &out[v->j[0]];
            for (int w = 0; w < WAYS; w++) {
                const float f = v->p[0] * way[w][0] + v->p[1] * way[w][1] + v->p[2] * way[w][2];
                if (!o->v[w] || f > o->far_[w])
                    o->v[w] = v, o->far_[w] = f;
            }
            o->n++;
        }
    me->nfew = 0;
    for (int b = 0; b < 256; b++) {
        const int from = me->nfew;
        for (int w = 0; w < WAYS && out[b].n; w++) {
            bool had = false;
            for (int q = 0; q < w && !had; q++)
                had = out[b].v[q] == out[b].v[w];
            if (!had)
                me->few[me->nfew++] = *out[b].v[w];
        }
        for (int k = from; k < me->nfew; k++)
            me->few_n[k] = (float)out[b].n / (me->nfew - from);
    }
    free(out);
    B3Vert * less = realloc(me->few, (size_t)(me->nfew + 1) * sizeof(B3Vert));
    me->few = less ? less : me->few;
    return me->nfew > 0;
}

static bool gpu_mesh(B3Mesh * me)
{
    const PartMat * all[SKIN_PARTS];
    uint8_t of[256];
    const int np = me->nparts > 0 && me->nparts <= 256 && me->total_v > 0 && me->total_v <= 65535 ? gpu_paints(me, all, of) : 0;
    if (!np)
        return false;
    if (!me->grp_tried)
        band_groups(me);
    if (me->ngrp <= 0 || !me->vb_uv_all)
        return false;
    float paint[SKIN_PARTS][6][4];
    memset(paint, 0, sizeof(paint));
    for (int i = 0; i < np; i++) {
        const PartMat * t = all[i];
        float (*o)[4] = paint[i];
        o[0][3] = 1;
        for (int k = 0; k < 3; k++) {
            o[1][k] = o[2][k] = 1;
            if (t->kind)
                o[0][k] = t->f[k] - t->eg[k], o[1][k] = t->eg[k], o[2][k] = t->tr[k], o[3][k] = 1 - t->tr[k], o[4][k] = t->dk[k] - t->tr[k];
        }
        if (t->kind)
            o[0][3] = t->sp, o[1][3] = t->kind == 2 || t->face, o[2][3] = 2 * t->iw, o[3][3] = -(1 + t->pos) * t->iw, o[4][3] = t->n1, o[5][0] = t->ea, o[5][1] = t->eb;
    }
    me->sk_paint = gfx_vbo(paint, sizeof(paint), false);
    return me->sk_paint && gpu_corners(me) && gpu_few_find(me);
}

// whether the GPU poses this one, and what it needs for it (the drawing thread's, before the first pose's asked for)
static void gpu_member(Band3D * m)
{
    m->gs = -1;
    const int nb = m->nbones + (m->cymbals ? 7 : 0);
    if (nb > SKIN_BONES || !gfx_skin_ready())
        return;
    bool ok = m->lod[0].nparts > 0;
    for (int l = 0; l < 2 && ok; l++)
        ok = !m->lod[l].nparts || gpu_mesh(&m->lod[l]);
    for (int i = 0; i < 5 && ok; i++) {
        m->sk_ub[i] = gfx_vbo_stream(SKIN_BONES * 48);      // (the whole of the block, though its program reads the bones there are)
        ok = m->sk_ub[i] && (m->sk_px[i] = gfx_vbo_at(m->sk_ub[i]));
        if (ok)
            memset(m->sk_px[i], 0, SKIN_BONES * 48);
    }
    for (int i = 0; i < 2 && ok; i++)
        ok = (m->pal[i] = calloc(1, sizeof(GpuPose))) != NULL;
    if (!ok) {
        plat_log("skin: %s posed by the processor: %d bones, %d parts, %d MB free", m->name, nb, m->lod[0].nparts, gfx_gpu_free_mb());
        gpu_free(m);
        return;
    }
    m->st_dirty = true;
    m->gs = 1;
}

static bool gpu_draw(Band3D * m, const Band3DDraw * d, B3Mesh * me, const float mv[16])
{
#ifdef GHV_VITATEST
    if (gpu_alt > 0) {
        static int by = -1;
        const int now = (int)(plat_now_us() / (gpu_alt * 16667LL) % 2);
        if (now != by)
            plat_log("test: from here the band's drawn as the %s has it", now ? "processor" : "GPU");
        by = now;
        if (now)
            return false;
    }
#endif
    // (a picture changed under a part - a rocker re-dressed - its groups made again)
    bool stale = !me->grp_tried;
    for (int pi = 0; !stale && me->ngrp && pi < me->nparts; pi++)
        stale = me->grp[me->pgrp[pi]].tex != me->parts[pi].tex;
    if (stale)
        band_groups(me);
    if (me->ngrp <= 0 || !me->vb_uv_all)
        return true;                    // (no memory for them just now: not this frame)
    const GpuPose * g = m->pal[m->front];
    if (m->st_dirty || gpu_both) {
        // (the next of the five: the GPU may be reading the others still)
        if (!gpu_both)
            m->st_dirty = false;
        m->sk_at = (m->sk_at + 1) % 5;
        memcpy(m->sk_px[m->sk_at], g->bone, (size_t)g->nbones * sizeof(g->bone[0]));
    }
    if (__atomic_exchange_n(&me->sk_stale, 0, __ATOMIC_ACQ_REL))
        gpu_corners(me);
    gfx_skin_on(mv, g->light, me->sk_vb, me->vb_uv_all, m->sk_ub[m->sk_at], me->sk_paint);
    // (what's solid first and as solid, then what's cut out by its picture, then the soft edges of that: as band3d_draw has it for the others)
    const bool whole = (d->tint >> 24) != 255;
    if (!whole)
        gfx_mesh_opaque(true);
    for (int i = 0; i < me->ngrp; i++)
        if (me->grp[i].n)
            gfx_skin_draw(me->grp[i].tex, 0, me->grp[i].vb_idx, me->grp[i].idx, me->grp[i].n, whole ? 0.45f : -1);
    if (!whole)
        gfx_mesh_opaque(false);
    for (int i = 0; i < me->ngrp; i++)
        if (me->grp[i].nc)
            gfx_skin_draw(me->grp[i].tex, 0, me->grp[i].vb_cut, me->grp[i].cut, me->grp[i].nc, 0.45f);
    if (!d->far && (!no_soft || whole)) {
        gfx_mesh_state(false, 0.06f);
        size_t at = 0;
        for (int pi = 0; pi < me->nparts; pi++) {
            B3Part * p = &me->parts[pi];
            if (whole || p->soft == SOFT_ALL)
                gfx_skin_draw(p->tex, at, p->vb_idx, p->idx, p->tc * 3, 0.06f);
            else if (p->soft == SOFT_SOME) {
                if (!p->svb_tried) {
                    p->svb_tried = true;
                    p->vb_sidx = gfx_vbo(p->sidx, (size_t)p->stc * 6, true);
                }
                gfx_skin_draw(p->tex, at, p->vb_sidx, p->sidx, p->stc * 3, 0.06f);
            }
            at += (size_t)p->vc;
        }
        gfx_mesh_state(true, 0.45f);
    }
    gfx_skin_off();
    return true;
}
#endif

#ifdef GPU_SKIN
// The first figure there is, posed once both ways in a light with everything in it, drawn small from each and the two pictures held against each other. If they aren't the same (another device's compiler, a
// driver of its own mind) the processor goes on posing them all, as it always has. A tenth of a second, once a start, with the first menu
static void gpu_look(void)
{
    Band3D * m = gpu_first;
    gpu_first = NULL, gpu_ok = -1;
#ifdef GHV_VITATEST
    gpu_alt = getenv("GHV_SKINALT") ? atoi(getenv("GHV_SKINALT")) : 0;
    if (getenv("GHV_CPUSKIN"))
        return;
#endif
    if (!m || !m->pose[0] || !gfx_skin_ready())
        return;
    const int64_t t0 = plat_now_us();
    band3d_release(m);
    gpu_member(m);
    if (m->gs <= 0) {
        m->gs = 0, gpu_ok = 0;          // (this one has too much of something, or there's no memory: with another)
        static int tries;
        if (++tries >= 4)
            gpu_ok = -1;
        return;
    }
    Band3DDraw q = gpu_first_d;
    const float ppm = SCREEN_H / 2.46f;
    q.pos[0] = q.pos[1] = q.pos[2] = 0, q.yaw = 0.5f, q.cx = SCREEN_W / 2.0f, q.cy = SCREEN_H - 0.16f * ppm, q.ppm = ppm;
    q.cam_yaw = q.cam_roll = 0, q.cam_pitch = 0.06f, q.cam_dist = 14, q.far = false, q.tint = 0xffffffffu, q.fresh = 1;
    const float set[9][3] = {{-0.45f, 0.5f, 0.75f}, {0.8f, 0.2f, -0.4f}, {0.1f, 0.6f, -0.8f}, {0.05f, 0.10f, 0.20f}, {1.1f, 1.0f, 0.9f}, {0.6f, 0.7f, 0.8f}, {0.9f, 0.5f, 0.3f}, {0, 0, 0}, {0, 0, 0}};
    memcpy(q.key, set[0], 12), memcpy(q.side, set[1], 12), memcpy(q.behind, set[2], 12), memcpy(q.fillc, set[3], 12), memcpy(q.top, set[4], 12), memcpy(q.bot, set[5], 12), memcpy(q.rim, set[6], 12);
    memcpy(q.zap, set[7], 12), memcpy(q.zapc, set[8], 12);
    q.fill = 0.4f, q.spec = 0.5f, q.rim_k = 0.7f;
    enum { SIDE = 256 };
    Tex * t = gfx_target_new(SIDE, SIDE);
    uint8_t * px[2] = {malloc(SIDE * SIDE * 4), malloc(SIDE * SIDE * 4)};
    bool ok = t && px[0] && px[1];
    const int was = m->front;
    if (ok) {
        gpu_both = true;
        m->front ^= 1;
        pose_model(m, &q, m->front, &scratch_main);
        B3Mesh * me = &m->lod[m->posed_lod[m->front]];
        float mv[16], CW[3][3];
        camera(&q, true, mv, CW);
        for (int k = 0; k < 2 && ok; k++) {
            if (!(ok = gfx_target_begin(t)))
                break;
            gfx_2d();
            gfx_mesh_begin(true);
            if (k == 0) {
                const bool soft_was = no_soft;
                no_soft = true;         // (the same passes in both)
                gpu_draw(m, &q, me, mv);
                no_soft = soft_was;
            } else {
                gfx_mesh_opaque(true);
                for (int g = 0; g < me->ngrp; g++)
                    if (me->grp[g].n)
                        gfx_mesh_vbo_at(mv, me->grp[g].tex, 0, m->pose[m->front], me->vb_uv_all, me->uv_all, 0, 8, 0, m->col[m->front], 0, me->grp[g].vb_idx, me->grp[g].idx, me->grp[g].n);
                gfx_mesh_opaque(false);
                for (int g = 0; g < me->ngrp; g++)
                    if (me->grp[g].nc)
                        gfx_mesh_vbo_at(mv, me->grp[g].tex, 0, m->pose[m->front], me->vb_uv_all, me->uv_all, 0, 8, 0, m->col[m->front], 0, me->grp[g].vb_cut, me->grp[g].cut, me->grp[g].nc);
            }
            gfx_mesh_end();
            gfx_target_end(t);
            gfx_2d();
            ok = gfx_target_look(t, px[k]);
        }
        gpu_both = false;
    }
    long long sum = 0;
    int n = 0, off = 0;
    for (int i = 0; ok && i < SIDE * SIDE; i++) {
        const uint8_t * a = px[0] + i * 4, * b = px[1] + i * 4;
        if (!(a[0] | a[1] | a[2] | b[0] | b[1] | b[2]))
            continue;
        const int e = abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]);
        sum += e, n++, off += e > 60;
    }
    ok = ok && n > SIDE * SIDE / 40 && sum < n * 12LL && off * 20 < n;
#ifdef GHV_VITATEST
    ok = ok || getenv("GHV_SKINTRUST");     // (the emulator's quick way of drawing leaves nothing to read back)
#endif
    plat_log("skin: %s as the GPU poses them and as the processor does: %.2f of 255 apart, %d of %d points far off%s (%d ms)", m->name, n ? sum / 3.0 / n : 0, off, n,
             ok ? "" : ": the processor goes on posing the band", (int)((plat_now_us() - t0) / 1000));
    free(px[0]), free(px[1]);
    tex_free(t);
    m->front = was;
    gpu_ok = ok ? 1 : -1;
    if (ok) {
        pose_stream_free(m);
        for (int i = 0; i < 2; i++)
            free(m->pose[i]), free(m->col[i]), m->pose[i] = NULL, m->col[i] = NULL;
        m->st_cap = 0;
    } else
        gpu_free(m), m->gs = -1;
    m->posed = false, m->st_dirty = true;
#ifdef GHV_VITATEST
    if (gpu_alt > 0)
        gpu_both = true, m->gs = 0;     // (they have both from here on)
#endif
}
#endif

bool band3d_extent(const Band3D * m, const Band3DDraw * d, float out[4])
{
    if (!m || !m->posed)
        return false;
    float mv[16], CW[3][3];
    camera(d, true, mv, CW);
    const float * b = m->box[m->front];
    out[0] = out[1] = 1e9f, out[2] = out[3] = -1e9f;
    for (int i = 0; i < 8; i++) {
        float p[3];
        for (int c = 0; c < 3; c++)
            p[c] = i >> c & 1 ? b[3 + c] - 0.17f : b[c] + 0.17f;        // (the box is a quarter of a metre over)
        const float w = mv[3] * p[0] + mv[7] * p[1] + mv[11] * p[2] + mv[15];
        if (w < 0.01f)
            return false;
        const float x = (mv[0] * p[0] + mv[4] * p[1] + mv[8] * p[2] + mv[12]) / w, y = (mv[1] * p[0] + mv[5] * p[1] + mv[9] * p[2] + mv[13]) / w;
        out[0] = fminf(out[0], x), out[1] = fminf(out[1], y), out[2] = fmaxf(out[2], x), out[3] = fmaxf(out[3], y);
    }
    return true;
}

static unsigned picture = 1;    // which one is being drawn

void band3d_between(void)
{
    picture++;
#ifdef GPU_SKIN
    if (!gpu_ok && gpu_first)
        gpu_look();
#endif
}

static bool no_solid(void)
{
#ifndef __vita__
    return getenv("GHV_NOSOLID") != NULL;       // tests: all of a member tested and mixed, as before
#else
    return false;
#endif
}

bool band3d_cull;       // (a song's stage: a member wholly out of the picture isn't sent to be drawn)
static bool off_screen(const float mv[16], const float lo[3], const float hi[3]);

// what a worker has ready of theirs, to the front: before anything of a picture's aimed by where they are. The one it's of only just done is waited for (a millisecond at most): one pose is always
// as old as the next then
// theirs, asked for and not begun, made here and now
static void pose_here(Band3D * m)
{
    int asked = 1;
    if (!__atomic_compare_exchange_n(&jobs[m->job].state, &asked, 3, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;
    jobs[m->job].to = 0;
    pose_model(m, &jobs[m->job].d, m->front ^ 1, &scratch_main);
    __atomic_store_n(&jobs[m->job].state, 2, __ATOMIC_RELEASE);
}

static bool pose_take(Band3D * m)
{
    // (asked for and not begun in sixty thousandths of a second: the workers aren't getting the processor. Posed here then, or whoever it is stands still for as long as that lasts)
    if (m->job >= 0 && m->posed && __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) == 1 && plat_now_us() - jobs[m->job].asked > 60000)
        pose_here(m);
    if (m->job < 0 || __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) != 2)
        return false;
    m->front ^= 1, m->fz_n++;
    m->posed = true;
    m->st_dirty = !jobs[m->job].to;
    if (jobs[m->job].to)
        m->st_at = jobs[m->job].to - 1;     // (it's there already)
    __atomic_store_n(&jobs[m->job].state, 0, __ATOMIC_RELEASE);
    return true;
}

void band3d_take(Band3D * m)
{
#if !defined(__EMSCRIPTEN__) && !defined(GHV_POSE_MAIN)
    if (!m || m->job < 0 || !m->posed)
        return;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOKEPT") != NULL;
    if (off)
        return;
#endif
#ifndef __vita__                        // (there the picture's never ahead of the poser by enough to wait for)
    // (both workers at somebody else's: this one's made here, sooner than either would come to it. One that's under way is waited for)
    pose_here(m);
    const int64_t t0 = plat_now_us();
    for (int i = 0; __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) == 3 && (i & 63 || plat_now_us() - t0 < 2000); i++)
        pose_breath(i);
#endif
    pose_take(m);
    m->taken = picture;
#else
    (void)m;
#endif
}

#ifndef __vita__
// What a guitar mirrors. Guitar Hero 3's shine: lacquer and chrome with the hall's lamps sliding over them as it moves. Here the
// light was worked out a corner at a time and multiplied by the picture, one way for a shirt and a guitar, and nothing can look
// like glass that way. So its triangles go a second time, added on: a picture of a dark hall with its lamps, each corner
// taking the place in it that the eye would see off it (a sphere map), more of it the flatter it's looked along (Fresnel)
#define GLOSS_N 256
static Tex * gloss_hall(bool chrome)
{
    static Tex * pic[2];
    static bool had[2];
    if (had[chrome])
        return pic[chrome];
    had[chrome] = true;
    Tex * t;
    uint8_t * px = malloc(GLOSS_N * GLOSS_N * 4);
    if (!px)
        return NULL;
    // (the lamps: which way each hangs, how wide, how bright: a rig in front and over the stage, one to each side)
    static const struct { float x, y, z, w, k; } lamp[] = {
        {-0.70f, 0.42f, 0.58f, 0.006f, 1.0f}, {-0.36f, 0.50f, 0.78f, 0.005f, 1.0f}, {0.34f, 0.50f, 0.78f, 0.005f, 1.0f}, {0.70f, 0.42f, 0.58f, 0.006f, 1.0f},
        {-0.97f, 0.05f, 0.22f, 0.020f, 0.8f}, {0.97f, 0.05f, 0.22f, 0.020f, 0.8f}, {0.10f, 0.94f, -0.33f, 0.050f, 0.6f},
    };
    for (int y = 0; y < GLOSS_N; y++)
        for (int x = 0; x < GLOSS_N; x++) {
            // the way a mirror ball's point at x, y sends the eye (x right, y up, z to the camera)
            float nx = (x + 0.5f) / GLOSS_N * 2 - 1, ny = 1 - (y + 0.5f) / GLOSS_N * 2, r2 = nx * nx + ny * ny;
            if (r2 > 0.998f) {
                const float l = sqrtf(0.998f / r2);
                nx *= l, ny *= l, r2 = 0.998f;
            }
            const float nz = sqrtf(1 - r2), rx = 2 * nz * nx, ry = 2 * nz * ny, rz = 2 * nz * nz - 1;
            // strip lights over the stage, leaning, one above another, and the dark between them. They're narrow: a guitar's top is flat, and looks at one spot of the hall all over. Two broad ones came
            // over the whole of it at once as it turned, and a brown bass was grey fog for a quarter of a second (the user: "sometimes the gloss on instruments looks a bit weird")
            const float lean = ry + 0.28f * rx;
            static const float strip[][2] = {{-0.66f, 0.45f}, {-0.36f, 0.75f}, {-0.07f, 0.50f}, {0.21f, 1.0f}, {0.49f, 0.60f}, {0.78f, 0.85f}};
            float v = 0.012f;
            for (size_t i = 0; i < sizeof(strip) / sizeof(strip[0]); i++) {
                const float off = fabsf(lean - strip[i][0]), at_ = 1 - fminf(1, fmaxf(0, (off - 0.010f) / 0.050f));
                v += strip[i][1] * at_ * at_ * (3 - 2 * at_) * (1 - 0.75f * fminf(1, fmaxf(0, (fabsf(rx) - 0.55f) / 0.45f)));         // (and not without end: fading off to either side)
            }
            if (chrome) {               // (metal takes in the whole of it, broad lights and all)
                #define BAND(AT, HALF, SOFT) (1 - fminf(1, fmaxf(0, (fabsf(lean - (AT)) - (HALF)) / (SOFT))))
                const float one = BAND(0.34f, 0.15f, 0.07f), two = BAND(0.68f, 0.05f, 0.05f), foot = BAND(-0.30f, 0.10f, 0.09f), low = BAND(-0.60f, 0.03f, 0.05f);
                #undef BAND
                v = 0.02f + 0.80f * one * one + 0.55f * two * two + 0.50f * foot * foot + 0.30f * low * low;         // (the last two the footlights')
            }
            float warm = 0;
            for (size_t i = 0; i < sizeof(lamp) / sizeof(lamp[0]); i++) {
                const float l = sqrtf(lamp[i].x * lamp[i].x + lamp[i].y * lamp[i].y + lamp[i].z * lamp[i].z);
                const float off = 1 - (rx * lamp[i].x + ry * lamp[i].y + rz * lamp[i].z) / l;
                const float g = lamp[i].k * (expf(-off / lamp[i].w) + 0.25f * expf(-off / (lamp[i].w * 6)));
                v += g, warm += g;
            }
            if (chrome) {
                // (and all that a drum stand is, its own paint under none of it: the hall's far wall bright at the eye's height, a black line where the floor starts, the floor going dark.
                // That line's what says metal: painted white with the shine added on, the stands were white plastic)
                const float wall = ry > 0.02f ? 0.27f + 0.45f * expf(-(ry - 0.02f) * 3.4f) : 0, floor_ = ry < -0.10f ? 0.17f + 0.32f * expf((ry + 0.10f) * 3.0f) : 0,
                            line = ry <= 0.02f && ry >= -0.10f ? 0.11f : 0;
                v = wall + floor_ + line + 0.85f * v;
            }
            v = v > 1 ? 1 : v;
            uint8_t * o = px + (y * GLOSS_N + x) * 4;
            o[0] = (uint8_t)(255 * v), o[1] = (uint8_t)(255 * v * (0.97f - 0.03f * (warm > 1 ? 1 : warm))), o[2] = (uint8_t)(255 * v * 0.94f), o[3] = 255;
        }
    // (its smaller sizes too: a drum stand's a few pixels wide and has the whole hall in them, and by its full size alone it was white specks that came and went)
    t = tex_rgba(px, GLOSS_N, GLOSS_N, TEX_MIPMAP);
    free(px);
    return pic[chrome] = t;
}

// A cymbal. Coloured by the lamps like a shirt is and mirroring the hall like a guitar, it was a plastic disc: bright green on one stage, pink on the next. What makes one a cymbal is how it's made: turned on a
// lathe, all of it fine rings round its middle, and rings throw a lamp back along one line through the middle and nowhere else - a bright wedge either side of the bell, that swings round as it's struck or
// the camera goes by. So here's a bronze disc with its rings and that wedge in it, lying along x: each one is laid with it turned to where its lamp is (cymbal_corners)
static Tex * cymbal_pic(void)
{
    static Tex * t;
    static bool had;
    enum { N = 256 };
    if (had)
        return t;
    had = true;
    uint8_t * px = malloc(N * N * 4);
    if (!px)
        return NULL;
    static float ring[512], tone[40];
    uint32_t seed = 77;
    for (int i = 0; i < 512; i++)
        seed = seed * 1664525u + 1013904223u, ring[i] = (seed >> 16 & 255) / 255.0f;
    for (int i = 0; i < 40; i++)
        seed = seed * 1664525u + 1013904223u, tone[i] = (seed >> 16 & 255) / 255.0f;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            const float u = (x + 0.5f) / N * 2 - 1, v = (y + 0.5f) / N * 2 - 1, r = fminf(1, sqrtf(u * u + v * v)), ca = fabsf(u) / fmaxf(sqrtf(u * u + v * v), 1e-4f);
            const float a = atan2f(v, u);
            const float ri = r * 190, ti = r * 17, rf = ri - floorf(ri), tf = ti - floorf(ti);
            const float fine = ring[(int)ri] * (1 - rf) + ring[(int)ri + 1] * rf, tonal = tone[(int)ti] * (1 - tf) + tone[(int)ti + 1] * tf;
            const float groove = 0.5f + 0.5f * sinf(r * 6.2831853f * 24 + 2.2f * tonal);
            const bool bell = r < 0.185f;
            // what it is with no lamp on it: brown gold, in rings, its bell a smooth dome, a dark line round that, its edge worn bright
            float b = 0.40f + 0.060f * (groove - 0.5f) + 0.110f * (fine - 0.5f) + 0.090f * (tonal - 0.5f);
            b = bell ? 0.42f + 0.20f * (1 - r / 0.185f) : b;
            b *= r > 0.180f && r < 0.205f ? 0.66f : 1;
            b *= r > 0.972f ? 1.35f : 1;
            // the lamp: a narrow wedge, a wide faint one under it, and two weaker lamps' off to the sides; rings in all of it
            const float off1 = fabsf(cosf(a - 1.12f)), off2 = fabsf(cosf(a + 0.78f));
            float w = 1.15f * powf(ca, 44) + 0.34f * powf(ca, 7) + 0.55f * powf(off1, 70) + 0.34f * powf(off2, 90);
            w *= (0.55f + 0.45f * fine) * (0.70f + 0.30f * groove);
            w *= bell ? 0.25f : r < 0.26f ? 0.25f + 0.75f * (r - 0.185f) / 0.075f : 1;
            if (bell) {
                const float dx = u + 0.055f, dy = v + 0.03f;
                w += 0.80f * expf(-(dx * dx + dy * dy) / 0.0022f);
            }
            static const float bronze[3] = {1.00f, 0.735f, 0.375f}, lamp[3] = {1.00f, 0.905f, 0.690f};
            uint8_t * o = px + (y * N + x) * 4;
            for (int c = 0; c < 3; c++)
                o[c] = (uint8_t)(255 * fminf(1, b * bronze[c] + 0.66f * w * lamp[c]));
            o[3] = 255;
        }
    t = tex_rgba(px, N, N, TEX_MIPMAP);
    free(px);
    return t;
}

// whether a corner's a cymbal's, by where it is in the kit's picture, which has one from above and one from below
static bool cymbal_uv(const float * uv)
{
    static const float disc[2][3] = {{0.254f, 0.251f, 0.256f}, {0.878f, 0.142f, 0.166f}};
    const float u = uv[0] - floorf(uv[0]), v = uv[1] - floorf(uv[1]);
    return (u - disc[0][0]) * (u - disc[0][0]) + (v - disc[0][1]) * (v - disc[0][1]) < disc[0][2] * disc[0][2] || (u - disc[1][0]) * (u - disc[1][0]) + (v - disc[1][1]) * (v - disc[1][1]) < disc[1][2] * disc[1][2];
}

static float gloss_far(const float * a, const float * b)
{
    return (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
}

static void gloss_cross(const float * a, const float * b, float * o)
{
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

// Each cymbal by itself, out of the mesh: whose each of the part's triangles is (-1: no cymbal's), its middle, two ways across it at right angles, and how wide. (Not out of its picture: that's laid on by the
// slice, each the last one's mirror image, and the wedge of light came out in slices too)
enum { CYMBALS = 24 };
typedef struct { float at[3], x[3], y[3], r; } Cymbal;
static int cymbals_find(const B3Part * p, int8_t * whose, Cymbal * out)
{
    int * of = malloc((size_t)(p->tc + 1) * sizeof(int)), nc = 0;
    for (int k = 0; k < p->tc; k++) {
        bool is = true;
        for (int c = 0; c < 3; c++)
            is = is && cymbal_uv(p->v[p->idx[k * 3 + c]].uv) && p->v[p->idx[k * 3 + c]].j[0] >= 128;
        whose[k] = -1;
        if (of)
            of[k] = is ? k : -1;
    }
    for (int a = 0; of && a < p->tc; a++)
        for (int b = a + 1; b < p->tc && of[a] >= 0; b++) {
            bool touch = false;
            for (int c = 0; of[b] >= 0 && of[b] != of[a] && c < 9 && !touch; c++)
                touch = gloss_far(p->v[p->idx[a * 3 + c / 3]].p, p->v[p->idx[b * 3 + c % 3]].p) < 1e-7f;
            if (touch) {
                const int was = of[b], is = of[a];
                for (int k = 0; k < p->tc; k++)
                    of[k] = of[k] == was ? is : of[k];
            }
        }
    for (int a = 0; of && a < p->tc; a++) {
        if (of[a] != a || nc >= CYMBALS)
            continue;
        Cymbal * o = &out[nc];
        float n[3] = {0, 0, 0}, all = 0;
        memset(o, 0, sizeof(*o));
        for (int k = a; k < p->tc; k++) {
            if (of[k] != a)
                continue;
            const B3Vert * q[3] = {&p->v[p->idx[k * 3]], &p->v[p->idx[k * 3 + 1]], &p->v[p->idx[k * 3 + 2]]};
            float e[3], f[3], g[3];
            for (int c = 0; c < 3; c++)
                e[c] = q[1]->p[c] - q[0]->p[c], f[c] = q[2]->p[c] - q[0]->p[c];
            gloss_cross(e, f, g);
            const float area = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]), way = g[0] * n[0] + g[1] * n[1] + g[2] * n[2] < 0 ? -1 : 1;
            for (int c = 0; c < 3; c++)
                n[c] += way * g[c], o->at[c] += area * (q[0]->p[c] + q[1]->p[c] + q[2]->p[c]) / 3;
            all += area;
        }
        const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (all < 1e-5f || l < 1e-6f)
            continue;
        for (int c = 0; c < 3; c++)
            o->at[c] /= all, n[c] /= l;
        const float up[3] = {fabsf(n[0]) < 0.7f, fabsf(n[0]) >= 0.7f, 0};
        gloss_cross(up, n, o->x);
        const float xl = sqrtf(o->x[0] * o->x[0] + o->x[1] * o->x[1] + o->x[2] * o->x[2]);
        for (int c = 0; c < 3; c++)
            o->x[c] /= xl;
        gloss_cross(n, o->x, o->y);
        for (int k = a; k < p->tc; k++)
            for (int c = 0; of[k] == a && c < 3; c++) {
                float u = 0, v = 0;
                for (int e = 0; e < 3; e++)
                    u += (p->v[p->idx[k * 3 + c]].p[e] - o->at[e]) * o->x[e], v += (p->v[p->idx[k * 3 + c]].p[e] - o->at[e]) * o->y[e];
                o->r = fmaxf(o->r, sqrtf(u * u + v * v)), whose[k] = (int8_t)nc;
            }
        nc++;
    }
    free(of);
    return nc;
}

// The kit's stands, hoops and lugs: one picture's on every kit there is, all of it bare metal but for the cymbals, the skins, and the felt and rubber
static bool kit_metal(const float * uv)
{
    static const float round_[6][3] = {{0.254f, 0.251f, 0.256f}, {0.878f, 0.142f, 0.166f}, {0.507f, 0.442f, 0.064f}, {0.194f, 0.797f, 0.198f}, {0.578f, 0.829f, 0.167f}, {0.042f, 0.042f, 0.046f}};
    const float u = uv[0] - floorf(uv[0]), v = uv[1] - floorf(uv[1]);
    for (int i = 0; i < 6; i++)
        if ((u - round_[i][0]) * (u - round_[i][0]) + (v - round_[i][1]) * (v - round_[i][1]) < round_[i][2] * round_[i][2])
            return false;
    return !(u > 0.455f && u < 0.542f && v < 0.088f) && !(u > 0.745f && v > 0.645f);
}

// whether a bone's something that shines: the guitar; the kit, its cymbals and the bass drum's pedal; the singer's mic and its stand
static bool gloss_bone(const Band3D * m, int b)
{
    if (m->nbones > 128)
        return b >= 128 && b <= 135;
    return m->nbones == 128 && (b == GUITAR_BODY || (b >= 122 && b <= 125 && strstr(m->name, "vocal")));
}

// The fingerboard's bare wood, and the neck behind it's satin: no lacquer on either (all of it mirrored, and the neck was a gold bar with no frets on it).
// 0: a corner of the board's face; else how much of the shine the rest of it there has
static float gloss_neck(const Band3D * m, const B3Mesh * me, const B3Vert * v)
{
    const float run = me->str_br[0] - me->str_nut[0];
    if (m->neck_ok <= 0 || run < 0.3f || v->p[0] < me->str_nut[0] - 0.006f || v->p[0] > me->str_nut[0] + 0.80f * run)
        return 1;
    const float x = v->p[0], off = fabsf(v->p[1] - neck_at(m, NECK_MID, x)), half = neck_at(m, NECK_HALF, x);
    if (off > half + 0.005f)
        return 1;
    if (-v->p[2] > neck_at(m, NECK_FACE, x) - 0.005f && v->n[2] < -0.3f)
        return 0;
    return x < me->str_nut[0] + 0.55f * run ? 0.3f : 1;
}

static void gloss_make(Band3D * m, B3Mesh * mesh)
{
    mesh->gloss.tried = true;
    int nv = 0, nt = 0, total = 0;
    for (int i = 0; i < mesh->nparts; i++)
        total += mesh->parts[i].vc;
    int32_t * to = total > 0 && total <= 65535 ? malloc((size_t)total * sizeof(int32_t)) : NULL;
    const B3Vert ** all = to ? malloc((size_t)total * sizeof(*all)) : NULL;
    if (!all) {
        free(to);
        return;
    }
    memset(to, -1, (size_t)total * sizeof(int32_t));
    for (int i = 0, at = 0; i < mesh->nparts; at += mesh->parts[i++].vc)
        for (int k = 0; k < mesh->parts[i].vc; k++)
            all[at + k] = &mesh->parts[i].v[k];
    // the bones of it that are here, each by three of its corners far from each other: where those are in a pose says how it's turned, whoever posed it
    mesh->gloss.nb = 0;
    float mid[8][3];
    for (int b = 0; b < 256 && mesh->gloss.nb < 8; b++) {
        if (!gloss_bone(m, b))
            continue;
        float c[3] = {0, 0, 0};
        int n = 0;
        for (int i = 0; i < total; i++)
            if (all[i]->j[0] == b && all[i]->w[0] > 250)
                n++, c[0] += all[i]->p[0], c[1] += all[i]->p[1], c[2] += all[i]->p[2];
        if (n < 3)
            continue;
        int v[3] = {-1, -1, -1};
        float best = -1;
        for (int k = 0; k < 3; k++)
            c[k] /= (float)n;
        for (int pass = 0; pass < 3; pass++) {
            best = -1;
            for (int i = 0; i < total; i++) {
                if (all[i]->j[0] != b || all[i]->w[0] <= 250)
                    continue;
                float far_;
                if (pass < 2)
                    far_ = gloss_far(all[i]->p, pass ? all[v[0]]->p : c);
                else {
                    float e[3], f[3], x[3];
                    for (int k = 0; k < 3; k++)
                        e[k] = all[v[1]]->p[k] - all[v[0]]->p[k], f[k] = all[i]->p[k] - all[v[0]]->p[k];
                    gloss_cross(e, f, x);
                    far_ = x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
                }
                if (far_ > best)
                    best = far_, v[pass] = i;
            }
        }
        if (best < 1e-9f)
            continue;                   // (all of it on a line)
        float e[3], f[3], g[3];
        for (int k = 0; k < 3; k++)
            e[k] = all[v[1]]->p[k] - all[v[0]]->p[k], f[k] = all[v[2]]->p[k] - all[v[0]]->p[k];
        gloss_cross(e, f, g);
        // (the inverse of the three as columns: their crosses over the volume)
        const float vol = g[0] * g[0] + g[1] * g[1] + g[2] * g[2];
        float * o = mesh->gloss.b[mesh->gloss.nb].inv;
        gloss_cross(f, g, o), gloss_cross(g, e, o + 3), gloss_cross(e, f, o + 6);
        for (int k = 0; k < 9; k++)
            o[k] /= vol;
        mesh->gloss.b[mesh->gloss.nb].bone = (uint8_t)b;
        for (int k = 0; k < 3; k++)
            mesh->gloss.b[mesh->gloss.nb].v[k] = (uint16_t)v[k], mid[mesh->gloss.nb][k] = c[k];
        mesh->gloss.nb++;
    }
    // (a guitar's top's made flat, all of it facing one way, and mirrors one spot of the hall: a shade and no shine. A guitar's is carved,
    // or its lacquer is, a little: each corner faces as much further out as it's away from the body's middle. A cymbal's its bow)
    if (m->nbones == 128 && !m->gtr_ok)
        gtr_geom(m);
    if (m->nbones == 128 && !m->neck_ok)
        neck_measure(m);
    for (int b = 0; b < mesh->gloss.nb; b++)
        for (int c = 0; c < 3 && mesh->gloss.b[b].bone == GUITAR_BODY && m->gtr_ok > 0; c++)
            mid[b][c] = m->gtr_c[c] + m->gtr_u[c] * (m->gtr_t0 + 0.24f * (m->gtr_t1 - m->gtr_t0));
    // the kit's hardware's the biggest part on its bones
    int metal = -1;
    for (int i = 0; i < mesh->nparts && m->nbones > 128 && !getenv("GHV_OLDKIT"); i++)
        if (mesh->parts[i].vc > 0 && mesh->parts[i].v[0].j[0] >= 128 && (metal < 0 || mesh->parts[i].tc > mesh->parts[metal].tc))
            metal = i;
    int plain = 0, upto = 0;
    Cymbal cymbal[CYMBALS];
    int8_t * whose = metal >= 0 && !getenv("GHV_OLDCYMBALS") ? malloc((size_t)mesh->parts[metal].tc + 1) : NULL;        // (tests: as they were)
    const bool lathe = whose && cymbals_find(&mesh->parts[metal], whose, cymbal) > 0;
    // (counted, then what's painted put down, then what's metal, then the cymbals)
    for (int pass = 0; pass < 4; pass++) {
        int at = 0;
        if (pass < 2)
            nt = 0;
        else if (pass == 2)
            plain = nt;
        else
            upto = nt;
        for (int i = 0; i < mesh->nparts; i++) {
            const B3Part * p = &mesh->parts[i];
            for (int k = 0; k < p->tc; k++) {
                const bool own = p->metal && p->metal[p->idx[k * 3] * 4 + 3];           // (a guitar's hardware: metal_find's)
                const bool bare = own || (i == metal && kit_metal(p->v[p->idx[k * 3]].uv) && kit_metal(p->v[p->idx[k * 3 + 1]].uv) && kit_metal(p->v[p->idx[k * 3 + 2]].uv));
                const Cymbal * cy = lathe && i == metal && whose[k] >= 0 ? &cymbal[whose[k]] : NULL;
                if (pass && (cy ? 3 : bare ? 2 : 1) != pass)
                    continue;
                int of[3] = {-1, -1, -1};
                for (int c = 0; c < 3; c++) {
                    const B3Vert * v = &p->v[p->idx[k * 3 + c]];
                    for (int b = 0; b < mesh->gloss.nb && v->w[0] > 250 && !ADDED_IN(p, p->idx[k * 3 + c]); b++)
                        if (v->j[0] == mesh->gloss.b[b].bone)
                            of[c] = b;
                }
                if (of[0] < 0 || of[1] < 0 || of[2] < 0)
                    continue;
                if (mesh->gloss.b[of[0]].bone == GUITAR_BODY && gloss_neck(m, mesh, &p->v[p->idx[k * 3]]) + gloss_neck(m, mesh, &p->v[p->idx[k * 3 + 1]]) +
                                                                    gloss_neck(m, mesh, &p->v[p->idx[k * 3 + 2]]) <= 0)
                    continue;
                for (int c = 0; c < 3; c++) {
                    const int w = at + p->idx[k * 3 + c];
                    if (to[w] < 0)
                        to[w] = nv++;
                    if (!pass)
                        continue;
                    const B3Vert * v = all[w];
                    const int bone = mesh->gloss.b[of[c]].bone;
                    const bool cym = bone >= 129 && bone <= 132;
                    float off[3], along = 0, far_ = 0;
                    for (int q = 0; q < 3; q++)
                        off[q] = v->p[q] - mid[of[c]][q], along += off[q] * v->n[q];
                    for (int q = 0; q < 3; q++)
                        off[q] -= along * v->n[q], far_ += off[q] * off[q];
                    far_ = sqrtf(far_);
                    const float bend = (bare ? 0 : bone == GUITAR_BODY ? 2.2f : cym ? 2.2f : 0) * (far_ > 0.30f ? 0.30f / far_ : 1);
                    for (int q = 0; q < 3; q++)
                        mesh->gloss.nor[to[w] * 3 + q] = v->n[q] + bend * off[q];
                    mesh->gloss.at[to[w]] = (uint16_t)w;
                    mesh->gloss.of[to[w]] = (uint8_t)of[c];
                    // (a drum's skin is no mirror: what's flat and looks up, or out of the front of the bass drum)
                    mesh->gloss.k[to[w]] = bare ? 1.45f : bone == GUITAR_BODY ? gloss_neck(m, mesh, v) : cym ? 0.80f : bone == 133 ? 0.06f : bone == 128 && v->n[1] > 0.93f ? 0.06f : bone >= 128 ? 0.40f : 0.45f;
                    static const uint8_t white[4] = {255, 255, 255, 255}, gold[4] = {255, 209, 107, 255};       // (a cymbal's bronze, and so is what it mirrors)
                    memcpy(mesh->gloss.ink + to[w] * 4, own ? p->metal + p->idx[k * 3 + c] * 4 : cym ? gold : white, 4);
                    mesh->gloss.idx[nt * 3 + c] = (uint16_t)to[w];
                }
                for (int c = 0; pass == 3 && mesh->gloss.cy && c < 3; c++) {
                    const B3Vert * v = &p->v[p->idx[k * 3 + c]];
                    const int w = to[at + p->idx[k * 3 + c]];
                    int n = 0;
                    while (n < mesh->gloss.ncy && mesh->gloss.cy_at[n] != w)
                        n++;
                    if (n < mesh->gloss.ncy)
                        continue;
                    float * o = mesh->gloss.cy[mesh->gloss.ncy];
                    mesh->gloss.cy_at[mesh->gloss.ncy++] = (uint16_t)w;
                    o[0] = o[1] = 0;
                    for (int e = 0; e < 3; e++)
                        o[0] += (v->p[e] - cy->at[e]) * cy->x[e] / cy->r, o[1] += (v->p[e] - cy->at[e]) * cy->y[e] / cy->r, o[2 + e] = cy->x[e], o[5 + e] = cy->y[e];
                    o[8] = (float)(cy - cymbal);
                }
                nt++;
            }
            at += p->vc;
        }
        if (!pass) {
            if (!nt)
                break;
            mesh->gloss.at = malloc((size_t)nv * 2), mesh->gloss.idx = malloc((size_t)nt * 6), mesh->gloss.nor = malloc((size_t)nv * 12);
            mesh->gloss.xyz = malloc((size_t)nv * 12), mesh->gloss.uv = malloc((size_t)nv * 8), mesh->gloss.col = malloc((size_t)nv * 4);
            mesh->gloss.k = malloc((size_t)nv * 4), mesh->gloss.of = malloc((size_t)nv), mesh->gloss.ink = malloc((size_t)nv * 4);
            if (lathe)
                mesh->gloss.cy = malloc((size_t)nv * sizeof(*mesh->gloss.cy)), mesh->gloss.cy_at = malloc((size_t)nv * 2);
            if (!mesh->gloss.cy_at)
                free(mesh->gloss.cy), mesh->gloss.cy = NULL;
            if (!mesh->gloss.ink || !mesh->gloss.at || !mesh->gloss.idx || !mesh->gloss.nor || !mesh->gloss.xyz || !mesh->gloss.uv || !mesh->gloss.col || !mesh->gloss.k || !mesh->gloss.of) {
                nt = 0;
                break;
            }
        }
    }
    mesh->gloss.nv = nv, mesh->gloss.nt = nt, mesh->gloss.chrome = nt ? upto - plain : 0, mesh->gloss.bronze = nt ? nt - upto : 0;
    free(to), free(all), free(whose);
}

// the camera out of the matrix that puts a pose on the screen: its right, its up, the way it looks, and where it is (x = y = w = 0 there)
typedef struct {
    float r[3], u[3], f[3], eye[3];
    bool two;                   // and each side's lamp, as what's mirrored from there is lit: the way across (right, up, to the camera), the colour at either end
    float across[3], lamp[2][3];
} GlossCam;
static bool gloss_cam(const float mv[16], GlossCam * g)
{
    const float R[3][4] = {{mv[0], mv[4], mv[8], mv[12]}, {mv[1], mv[5], mv[9], mv[13]}, {mv[3], mv[7], mv[11], mv[15]}};
    const float fl = sqrtf(R[2][0] * R[2][0] + R[2][1] * R[2][1] + R[2][2] * R[2][2]);
    const float det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) + R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
    if (fl < 1e-6f || fabsf(det) < 1e-9f)
        return false;
    for (int c = 0; c < 3; c++) {
        float A[3][3];
        for (int i = 0; i < 3; i++)
            for (int k = 0; k < 3; k++)
                A[i][k] = k == c ? -R[i][3] : R[i][k];
        g->eye[c] = (A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0])) / det;
    }
    float rl = 0, ul = 0, a = 0, b = 0;
    for (int c = 0; c < 3; c++)
        g->f[c] = R[2][c] / fl, a += R[0][c] * g->f[c], b += R[1][c] * g->f[c];
    for (int c = 0; c < 3; c++)
        g->r[c] = R[0][c] - a * g->f[c], g->u[c] = -(R[1][c] - b * g->f[c]), rl += g->r[c] * g->r[c], ul += g->u[c] * g->u[c];     // (the screen's y goes down)
    rl = 1 / sqrtf(rl), ul = 1 / sqrtf(ul);
    for (int c = 0; c < 3; c++)
        g->r[c] *= rl, g->u[c] *= ul;
    return true;
}

// what a corner at p facing n shows of the hall (uv), and how much of it: k, as bright as the light on it there (lit), in its colour half and half with white, more along the edges
static inline uint32_t gloss_corner(const GlossCam * g, const float * p, float n[3], uint32_t lit, float k, const uint8_t ink[4], float uv[2])
{
    float v[3] = {p[0] - g->eye[0], p[1] - g->eye[1], p[2] - g->eye[2]}, vn = 0;
    const float nl = 1 / sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] + 1e-12f), vl = 1 / sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2] + 1e-12f);
    for (int c = 0; c < 3; c++)
        n[c] *= nl, v[c] *= vl, vn += v[c] * n[c];
    float x = 0, y = 0, z = 0;
    for (int c = 0; c < 3; c++) {
        const float q = v[c] - 2 * vn * n[c];
        x += q * g->r[c], y += q * g->u[c], z -= q * g->f[c];
    }
    const float w = 0.5f / sqrtf(x * x + y * y + (z + 1) * (z + 1) + 1e-6f);
    uv[0] = 0.5f + x * w, uv[1] = 0.5f - y * w;
    const float cr = (lit & 255) / 255.0f, cg = (lit >> 8 & 255) / 255.0f, cb = (lit >> 16 & 255) / 255.0f, top = fmaxf(cr, fmaxf(cg, cb)), e = 1 - (vn < 0 ? -vn : vn);
    const float face = ink[3] != 255 || k > 1.2f ? 0.50f : 0.30f, s = k * (face + (1 - face) * e * e * e) * (0.35f + 0.65f * top) * 0.92f;       // (straight on, lacquer mirrors little: metal as ever)
    // (what comes from either side's in that side's lamp's colour)
    const float t = g->two ? x * g->across[0] + y * g->across[1] + z * g->across[2] : 0, side = fminf(0.60f, fmaxf(0, fabsf(t) * 1.3f - 0.18f));
    const float * of = g->lamp[t > 0];
    #define GL8(C, K) ((uint32_t)(255 * fminf(1, s * (ink[K] / 255.0f) * (1 + side * (1.25f * (0.2f + 0.8f * of[K]) - 1)) * (top + (C)))))
    return GL8(cr, 0) | GL8(cg, 1) << 8 | GL8(cb, 2) << 16 | (uint32_t)ink[3] << 24;
    #undef GL8
}

// n of them: each corner's place and way in, its light's colour there (lit, by at), how much it shows (k times much), and its ink (NULL: white)
static void gloss_corners(const GlossCam * g, int n, const float * xyz, float * nor, const uint16_t * at, const uint32_t * lit, const float * k, float much, const uint8_t * ink,
                          float * uv, uint32_t * col)
{
    static const uint8_t white[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    int i = 0;
#ifdef POSE_SIMD
    // four at a time: one by one it was a third of a frame's work
    #if defined(__SSE__)
    #define RSQ(x) ((V4)_mm_rsqrt_ps((__m128)(x)))
    #else
    #define RSQ(x) ((V4){1 / sqrtf((x)[0]), 1 / sqrtf((x)[1]), 1 / sqrtf((x)[2]), 1 / sqrtf((x)[3])})
    #endif
    #define IN3(p, c) ((V4){(p)[c], (p)[3 + (c)], (p)[6 + (c)], (p)[9 + (c)]})
    const V4 zero = v4s(0), one = v4s(1), half = v4s(0.5f), tiny = v4s(1e-12f), full = v4s(255);
    V4 R[3], U[3], F[3], E[3];
    for (int c = 0; c < 3; c++)
        R[c] = v4s(g->r[c]), U[c] = v4s(g->u[c]), F[c] = v4s(g->f[c]), E[c] = v4s(g->eye[c]);
    for (; i + 4 <= n; i += 4) {
        const float * p = xyz + i * 3, * q = nor + i * 3;
        V4 v0 = IN3(p, 0) - E[0], v1 = IN3(p, 1) - E[1], v2 = IN3(p, 2) - E[2], n0 = IN3(q, 0), n1 = IN3(q, 1), n2 = IN3(q, 2);
        const V4 vl = RSQ(v0 * v0 + v1 * v1 + v2 * v2 + tiny), nl = RSQ(n0 * n0 + n1 * n1 + n2 * n2 + tiny);
        v0 *= vl, v1 *= vl, v2 *= vl, n0 *= nl, n1 *= nl, n2 *= nl;
        const V4 vn = v0 * n0 + v1 * n1 + v2 * n2, two = vn + vn;
        const V4 q0 = v0 - two * n0, q1 = v1 - two * n1, q2 = v2 - two * n2;
        const V4 x = q0 * R[0] + q1 * R[1] + q2 * R[2], y = q0 * U[0] + q1 * U[1] + q2 * U[2], z = one - (q0 * F[0] + q1 * F[1] + q2 * F[2]);
        const V4 w = half * RSQ(x * x + y * y + z * z + v4s(1e-6f)), tu = half + x * w, tv = half - y * w;
        const I4 L = {(int32_t)lit[at[i]], (int32_t)lit[at[i + 1]], (int32_t)lit[at[i + 2]], (int32_t)lit[at[i + 3]]}, byte = {255, 255, 255, 255};
        const V4 cr = __builtin_convertvector(L & byte, V4) / full, cg = __builtin_convertvector(L >> 8 & byte, V4) / full, cb = __builtin_convertvector(L >> 16 & byte, V4) / full;
        const V4 top = v4max(cr, v4max(cg, cb)), e = v4max(one - v4max(vn, -vn), zero);
        V4 face = *(const V4u *)(k + i) * v4s(much);
        face = v4sel((I4)(face > v4s(1.2f)), half, v4s(0.30f));
        V4 i0 = one, i1 = one, i2 = one;
        uint32_t over[4] = {255, 255, 255, 255};
        if (ink && memcmp(ink + i * 4, white, 16))
            for (int c = 0; c < 4; c++) {
                const uint8_t * I = ink + (i + c) * 4;
                i0[c] = I[0] / 255.0f, i1[c] = I[1] / 255.0f, i2[c] = I[2] / 255.0f, over[c] = I[3];
                if (I[3] != 255)
                    face[c] = 0.5f;
            }
        const V4 s = *(const V4u *)(k + i) * v4s(much * 0.92f) * (face + (one - face) * e * e * e) * (v4s(0.35f) + v4s(0.65f) * top);
        if (g->two) {
            // (what comes from either side's in that side's lamp's colour)
            const V4 t = x * v4s(g->across[0]) + y * v4s(g->across[1]) + (z - one) * v4s(g->across[2]), side = v4min(v4s(0.60f), v4max(zero, v4max(t, -t) * v4s(1.3f) - v4s(0.18f)));
            const I4 far_ = (I4)(t > zero);
            i0 *= one + side * (v4sel(far_, v4s(0.25f + g->lamp[1][0]), v4s(0.25f + g->lamp[0][0])) - one);
            i1 *= one + side * (v4sel(far_, v4s(0.25f + g->lamp[1][1]), v4s(0.25f + g->lamp[0][1])) - one);
            i2 *= one + side * (v4sel(far_, v4s(0.25f + g->lamp[1][2]), v4s(0.25f + g->lamp[0][2])) - one);
        }
        const I4 o = __builtin_convertvector(full * v4min(one, s * i0 * (top + cr)), I4) | __builtin_convertvector(full * v4min(one, s * i1 * (top + cg)), I4) << 8 |
                     __builtin_convertvector(full * v4min(one, s * i2 * (top + cb)), I4) << 16;
        for (int c = 0; c < 4; c++)
            uv[(i + c) * 2] = tu[c], uv[(i + c) * 2 + 1] = tv[c], col[i + c] = (uint32_t)o[c] | over[c] << 24;
    }
    #undef RSQ
    #undef IN3
#endif
    for (; i < n; i++)
        col[i] = gloss_corner(g, xyz + i * 3, nor + i * 3, lit[at[i]], much * k[i], ink ? ink + i * 4 : white, uv + i * 2);
}

static void gloss_send(const float mv[16], Tex * hall, bool over, const float * xyz, const float * uv, const uint32_t * col, const uint16_t * idx, int n)
{
    gfx_mesh_state(false, 0);
    gfx_mesh_bias(true);
    gfx_blend(over ? BLEND_ALPHA : BLEND_SCREEN);        // (added on, a white guitar was one white shape: its paint's rings gone)
    gfx_mesh_xf(mv, hall, xyz, uv, 8, col, idx, n);
    gfx_blend(BLEND_ALPHA);
    gfx_mesh_bias(false);
    gfx_mesh_state(true, 0.45f);
}

// Each cymbal's corners: where on the picture, for its wedge to lie along the line its lamp comes back on, and how bright. The lamp hangs over them and a little to the front; half way between it and the eye
// is what a ring has to face to throw one into the other, and only those along that line do. In the lamps' colour, but bronze still: a cymbal under a green lamp is a green glint on brown gold
static void cymbal_corners(const GlossCam * g, B3Mesh * mesh, float (*T)[9], const uint32_t * lit)
{
    // (one light for all of a cymbal, the middle of what its corners have: they're lit by the slice, each facing its own way, and it came out as a cake)
    float sum[CYMBALS][3] = {{0}}, top_of[CYMBALS] = {0};
    int many[CYMBALS] = {0};
    for (int i = 0; i < mesh->gloss.ncy; i++) {
        const int n = (int)mesh->gloss.cy[i][8];
        const uint32_t c = lit[mesh->gloss.at[mesh->gloss.cy_at[i]]];
        float top = 0;
        for (int e = 0; e < 3; e++)
            sum[n][e] += (c >> (8 * e) & 255) / 255.0f, top = fmaxf(top, (c >> (8 * e) & 255) / 255.0f);
        top_of[n] = fmaxf(top_of[n], top), many[n]++;
    }
    for (int i = 0; i < mesh->gloss.ncy; i++) {
        const int w = mesh->gloss.cy_at[i], n = (int)mesh->gloss.cy[i][8];
        const float * q = mesh->gloss.cy[i], * P = T[mesh->gloss.of[w]], * at = &mesh->gloss.xyz[w * 3];
        float v[3], l = 1e-6f, hx = 0, hy = 0;
        for (int c = 0; c < 3; c++)
            v[c] = g->eye[c] - at[c], l += v[c] * v[c];
        l = 1 / sqrtf(l);
        for (int c = 0; c < 3; c++) {
            const float h = v[c] * l + 0.80f * (c == 1) + 0.62f * g->r[c] - 0.15f * g->f[c];
            const float ex = P[c * 3] * q[2] + P[c * 3 + 1] * q[3] + P[c * 3 + 2] * q[4], ey = P[c * 3] * q[5] + P[c * 3 + 1] * q[6] + P[c * 3 + 2] * q[7];
            hx += h * ex, hy += h * ey;
        }
        const float hl = 1 / sqrtf(hx * hx + hy * hy + 1e-9f), cs = hx * hl, sn = hy * hl;
        mesh->gloss.uv[w * 2] = 0.5f + 0.492f * (cs * q[0] + sn * q[1]), mesh->gloss.uv[w * 2 + 1] = 0.5f + 0.492f * (cs * q[1] - sn * q[0]);
        const float k[3] = {sum[n][0] / many[n], sum[n][1] / many[n], sum[n][2] / many[n]}, top = fmaxf(k[0], fmaxf(k[1], k[2]));
        // (a little lighter on the side the lamp's on)
        const float bright = fminf(1, (0.05f + 0.75f * top + 0.45f * top_of[n]) * (1 + 0.14f * (cs * q[0] + sn * q[1])));
        uint32_t o = 0xff000000u;
        for (int e = 0; e < 3; e++)
            o |= (uint32_t)(255 * fminf(1, bright * (0.62f + 0.38f * k[e] / fmaxf(top, 0.02f)))) << (8 * e);
        mesh->gloss.col[w] = o;
    }
}

static void wet_make(B3Mesh * mesh)
{
    mesh->wet.tried = true;
    int nt = 0, nv = 0, at = 0;
    for (int i = 0; i < mesh->nparts; at += mesh->parts[i++].vc)
        if (mesh->parts[i].mat.wet > 0)
            nt += mesh->parts[i].tc, nv += mesh->parts[i].vc;
    if (!nt || at > 65535)
        return;
    mesh->wet.at = malloc((size_t)nv * 2), mesh->wet.pt = malloc((size_t)nv * 2), mesh->wet.idx = malloc((size_t)nt * 6), mesh->wet.way = malloc((size_t)nt);
    mesh->wet.k = malloc((size_t)nv * 4), mesh->wet.n = malloc((size_t)nv * 12), mesh->wet.nor = malloc((size_t)nv * 12), mesh->wet.xyz = malloc((size_t)nv * 12), mesh->wet.uv = malloc((size_t)nv * 8), mesh->wet.col = malloc((size_t)nv * 4);
    const B3Vert ** who = malloc((size_t)nv * sizeof(*who));
    int * head = malloc(4096 * sizeof(int)), * next = malloc((size_t)nv * sizeof(int));
    if (mesh->wet.at && mesh->wet.pt && mesh->wet.idx && mesh->wet.way && mesh->wet.k && mesh->wet.n && mesh->wet.nor && mesh->wet.xyz && mesh->wet.uv && mesh->wet.col && who && head && next) {
        for (int i = 0; i < 4096; i++)
            head[i] = -1;
        int v = 0, t = 0, np = 0;
        at = 0;
        for (int i = 0; i < mesh->nparts; at += mesh->parts[i++].vc) {
            const B3Part * p = &mesh->parts[i];
            if (p->mat.wet <= 0)
                continue;
            for (int k = 0; k < p->tc; k++, t++) {
                float e[3], f[3], n[3], d = 0;
                const B3Vert * a = &p->v[p->idx[k * 3]], * b = &p->v[p->idx[k * 3 + 1]], * c = &p->v[p->idx[k * 3 + 2]];
                for (int q = 0; q < 3; q++)
                    e[q] = b->p[q] - a->p[q], f[q] = c->p[q] - a->p[q], mesh->wet.idx[t * 3 + q] = (uint16_t)(v + p->idx[k * 3 + q]);
                gloss_cross(e, f, n);
                for (int q = 0; q < 3; q++)
                    d += n[q] * (a->n[q] + b->n[q] + c->n[q]);
                mesh->wet.way[t] = d < 0 ? -1 : 1;
            }
            for (int k = 0; k < p->vc; k++, v++) {
                const B3Vert * a = who[v] = &p->v[k];
                const unsigned h = ((unsigned)(int)(a->p[0] * 2000) * 73856093u ^ (unsigned)(int)(a->p[1] * 2000) * 19349663u ^ (unsigned)(int)(a->p[2] * 2000) * 83492791u) & 4095;
                int q = head[h];
                // (one point if they're in one place and face about one way: a coat's two sides are two)
                while (q >= 0 && (gloss_far(who[q]->p, a->p) > 1e-9f || who[q]->n[0] * a->n[0] + who[q]->n[1] * a->n[1] + who[q]->n[2] * a->n[2] < 0.3f))
                    q = next[q];
                mesh->wet.pt[v] = q >= 0 ? mesh->wet.pt[q] : (uint16_t)np++;
                next[v] = head[h], head[h] = v;
                mesh->wet.at[v] = (uint16_t)(at + k);
                mesh->wet.k[v] = p->mat.wet;
            }
        }
        mesh->wet.nv = v, mesh->wet.nt = t, mesh->wet.np = np;
    }
    free(who), free(head), free(next);
}

// Leather, vinyl, polished boots. They bend, so which way each corner faces is made from the pose itself, its triangles' ways summed
static void cloth_gloss(Band3D * m, B3Mesh * mesh, const float mv[16], const GlossCam * g, Tex * hall, float much)
{
    if (!mesh->wet.tried)
        wet_make(mesh);
    if (!mesh->wet.nt)
        return;
    const float * pose = m->pose[m->front], hand = band_flip() ? 1 : -1;
    const uint32_t * lit = m->col[m->front];
    float * N = mesh->wet.n;
    memset(N, 0, (size_t)mesh->wet.np * 12);
    for (int i = 0; i < mesh->wet.nv; i++)
        memcpy(&mesh->wet.xyz[i * 3], pose + mesh->wet.at[i] * 3, 12);
    for (int t = 0; t < mesh->wet.nt; t++) {
        const uint16_t * q = &mesh->wet.idx[t * 3];
        const float * a = &mesh->wet.xyz[q[0] * 3], * b = &mesh->wet.xyz[q[1] * 3], * c = &mesh->wet.xyz[q[2] * 3], w = hand * mesh->wet.way[t];
        float e[3], f[3], n[3];
        for (int k = 0; k < 3; k++)
            e[k] = b[k] - a[k], f[k] = c[k] - a[k];
        gloss_cross(e, f, n);
        for (int k = 0; k < 3; k++) {
            float * o = &N[mesh->wet.pt[q[k]] * 3];
            o[0] += w * n[0], o[1] += w * n[1], o[2] += w * n[2];
        }
    }
    for (int i = 0; i < mesh->wet.nv; i++)
        memcpy(&mesh->wet.nor[i * 3], &N[mesh->wet.pt[i] * 3], 12);
    gloss_corners(g, mesh->wet.nv, mesh->wet.xyz, mesh->wet.nor, mesh->wet.at, lit, mesh->wet.k, much * 0.34f, NULL, mesh->wet.uv, mesh->wet.col);
    gloss_send(mv, hall, false, mesh->wet.xyz, mesh->wet.uv, mesh->wet.col, mesh->wet.idx, mesh->wet.nt * 3);
}

static void band_gloss(Band3D * m, const Band3DDraw * d, B3Mesh * mesh, const float mv[16])
{
    static float much = -1, clothes = 1;
    if (much < 0) {
        clothes = getenv("GHV_WET") ? (float)atof(getenv("GHV_WET")) : 1;      // tests: this much of it (0: as before), and of the clothes'
        much = getenv("GHV_GLOSS") ? (float)atof(getenv("GHV_GLOSS")) : 1;
    }
    GlossCam g;
    Tex * hall = much > 0 && (d->tint >> 24) == 255 && m->nbones >= 128 && gloss_cam(mv, &g) ? gloss_hall(false) : NULL;
    if (!hall)
        return;
    g.two = d->across[0] * d->across[0] + d->across[1] * d->across[1] + d->across[2] * d->across[2] > 0.1f;
    memcpy(g.across, d->across, sizeof(g.across)), memcpy(g.lamp, d->lamp, sizeof(g.lamp));
    // (their clothes' only where it can be seen: from somebody a quarter of the picture tall, all of it at two fifths)
    float sx, sy, tall = 1;
    if (!d->far && clothes > 0 && band3d_screen(d, d->pos, &sx, &sy, &tall))       // (not in front of the lens, where they stand: a close shot)
        tall = (tall * 1.8f / SCREEN_H - 0.25f) / 0.15f;
    if (!d->far && clothes > 0 && tall > 0)
        cloth_gloss(m, mesh, mv, &g, hall, much * clothes * fminf(1, tall));
    if (!mesh->gloss.tried)
        gloss_make(m, mesh);
    if (!mesh->gloss.nt)
        return;
    const float * pose = m->pose[m->front];
    const uint32_t * lit = m->col[m->front];
    // how each bone's turned in this pose (and mirrored: the stage's x may be, its z is)
    const float hand = band_flip() ? 1 : -1;
    float T[8][9];
    for (int b = 0; b < mesh->gloss.nb; b++) {
        const float * a = pose + mesh->gloss.b[b].v[0] * 3, * p1 = pose + mesh->gloss.b[b].v[1] * 3, * p2 = pose + mesh->gloss.b[b].v[2] * 3, * v = mesh->gloss.b[b].inv;
        float e[3], f[3], h[3];
        for (int c = 0; c < 3; c++)
            e[c] = p1[c] - a[c], f[c] = p2[c] - a[c];
        gloss_cross(e, f, h);
        for (int i = 0; i < 3; i++)
            for (int c = 0; c < 3; c++)
                T[b][i * 3 + c] = e[i] * v[c] + f[i] * v[3 + c] + hand * h[i] * v[6 + c];
    }
    // (a few at a time: which way each faces now, then what it shows)
    for (int from = 0; from < mesh->gloss.nv; from += 256) {
        float n[256 * 3];
        const int many = mesh->gloss.nv - from < 256 ? mesh->gloss.nv - from : 256;
        for (int i = 0; i < many; i++) {
            const int w = from + i;
            const float * bn = &mesh->gloss.nor[w * 3], * P = T[mesh->gloss.of[w]];
            for (int c = 0; c < 3; c++)
                n[i * 3 + c] = P[c * 3] * bn[0] + P[c * 3 + 1] * bn[1] + P[c * 3 + 2] * bn[2];
            memcpy(&mesh->gloss.xyz[w * 3], pose + mesh->gloss.at[w] * 3, 12);
        }
        gloss_corners(&g, many, &mesh->gloss.xyz[from * 3], n, &mesh->gloss.at[from], lit, &mesh->gloss.k[from], much, &mesh->gloss.ink[from * 4], &mesh->gloss.uv[from * 2], &mesh->gloss.col[from]);
    }
    const int plain = mesh->gloss.nt - mesh->gloss.chrome - mesh->gloss.bronze;
    Tex * bare = mesh->gloss.chrome ? gloss_hall(true) : NULL;
    gloss_send(mv, hall, false, mesh->gloss.xyz, mesh->gloss.uv, mesh->gloss.col, mesh->gloss.idx, plain * 3);
    if (bare)
        gloss_send(mv, bare, true, mesh->gloss.xyz, mesh->gloss.uv, mesh->gloss.col, mesh->gloss.idx + plain * 3, mesh->gloss.chrome * 3);
    Tex * lathe = mesh->gloss.bronze ? cymbal_pic() : NULL;
    if (lathe) {
        cymbal_corners(&g, mesh, T, lit);
        gloss_send(mv, lathe, true, mesh->gloss.xyz, mesh->gloss.uv, mesh->gloss.col, mesh->gloss.idx + (plain + mesh->gloss.chrome) * 3, mesh->gloss.bronze * 3);
    }
}
#endif

void band3d_draw(Band3D * m, const Band3DDraw * d)
{
    if (!m || (dry_run && !d->fresh))
        return;
#ifdef GPU_SKIN
    if (!m->gs && gpu_ok) {
        // (posed by the processor till it was known: what that took is let go of, and they're posed anew, now)
        band3d_release(m);
        if (gpu_ok > 0)
            gpu_member(m);
        else
            m->gs = -1;
        if (m->gs > 0 && !gpu_both) {
            pose_stream_free(m);
            for (int i = 0; i < 2; i++)
                free(m->pose[i]), free(m->col[i]), m->pose[i] = NULL, m->col[i] = NULL;
            m->st_cap = 0, m->posed = false;
        }
    } else if (!m->gs && !gpu_first && m->nbones >= 128 && m->lod[0].nparts > 4 && !dry_run)
        gpu_first = m, gpu_first_d = *d;
    const bool gpu = m->gs > 0 && !gpu_both;
#else
    const bool gpu = false;
#endif
    if (!gpu && !m->pose[0]) {
        int cap = m->lod[0].total_v > m->lod[1].total_v ? m->lod[0].total_v : m->lod[1].total_v;
        for (int i = 0; i < 2; i++) {
            m->pose[i] = malloc((size_t)cap * 12 + 16);    // (the last vertex is written four floats wide)
            m->col[i] = malloc((size_t)cap * 4);
        }
    }
    for (int i = 0; i < 2 && !gpu; i++)
        if (!m->pose[i] || !m->col[i])
            return;
    if (!worker_on) {
        worker_on = true;
        plat_thread("band3d", worker, (void *)(intptr_t)0, 1);
        plat_thread("band3d2", worker, (void *)(intptr_t)1, PLAT_SIDE);
    }
    // (the big screen shows them as the stage's view has them this frame. Whom that one leaves out altogether - somebody by the lens, hidden for the length of a shot - the screen asks for
    // itself. Freezing on the screen is what the user's own game wrote down, tmp/freezes.txt, six of six: see m->turn below)
    const double now_t = plat_now_us() / 1e6;
    if (!reuse_pose)
        m->asked_t = now_t;
    const bool reuse_was = reuse_pose;
    if (reuse_pose && now_t - m->asked_t > 0.05)
        reuse_pose = false;
    // the worker's last posing to the front, and this frame's asked for (drawn next frame: a frame late, unseen)
    // (this very picture's, that is: said of whoever was then left out of it, it stood till the venue's big screen next drew them, and that let a pose go by that was ready)
    if (!reuse_pose && m->taken != picture)
        pose_take(m);
    if (!reuse_pose)
        m->taken = 0;
    const bool anew = d->fresh && m->posed && !reuse_pose;
    m->skip += anew, m->anew |= anew;
#ifndef __vita__
    m->fz_t += anew, m->fz_said += anew;
#endif
    ((Band3DDraw *)d)->stamp = plat_now_us() / 1e6 + m->skip, ((Band3DDraw *)d)->fresh = m->anew ? d->fresh ? d->fresh : 2 : 0;
#ifdef __EMSCRIPTEN__
    // the browser has no worker threads: posed here. In turns where frames run long (pose_stride), one out of the picture every fourth frame, and in the big
    // screen's own view of them as they are already (all four, every frame, twice with a big screen, was most of what a frame cost there)
    {
        static unsigned nth;
        if (!m->posed)
            m->turn = nth++;
        const unsigned every = (unsigned)pose_stride * (m->outside && band3d_cull ? 4 : 1);
        if (!m->posed || (anew && d->fresh == 1) || (!reuse_pose && ++m->turn % every == 0)) {
            pose_model(m, d, m->front, &scratch_main);
            m->anew = false;
            m->posed = true;
            m->st_dirty = true;
        }
    }
#elif defined(GHV_POSE_MAIN)
    // (a PC test build: here, each frame)
    pose_model(m, d, m->front, &scratch_main);
    m->anew = false;
    m->posed = true;
    m->st_dirty = true;
#endif
    if (!m->posed) {
        pose_model(m, d, m->front, &scratch_main);      // the first time: now, here
        m->posed = true;
        m->st_dirty = true;
    }
#if !defined(__EMSCRIPTEN__) && !defined(GHV_POSE_MAIN)
    if (anew && d->fresh == 1) {
        // (what the worker's on is of before the cut: left. This one here, now: a frame late, the new shot's first picture had them in the old one's pose)
        pose_mine(m);
        pose_model(m, d, m->front ^ 1, &scratch_main);
        m->front ^= 1, m->fz_n++;
        m->st_dirty = true, m->anew = false;
        ((Band3DDraw *)d)->fresh = 0;
    }
    if (m->job < 0)
        for (int i = 0; i < JOBS; i++)
            if (!jobs[i].m) {
                jobs[i].m = m;
                m->job = i;
                break;
            }
    // (every pose_stride-th frame each, the members staggered: half the posing when frames run long, a member's
    // moves at 30 a second - World Tour's own capture rate)
    // (each counts its own: by one member's, everybody waited for one who might not be drawn. And by the views that can ask: the big screen's counted too, two a frame, so whoever was off
    // the stage's picture - every other turn theirs - had theirs always fall to the screen's, which asks for nothing: they stood on it frozen till the next cut)
    m->turn += !reuse_pose;
    if (m->job < 0 && !reuse_pose && m->turn % (unsigned)pose_stride == 0) {
        pose_model(m, d, m->front ^ 1, &scratch_main);      // (no slot at all: here, now, rather than never)
        m->anew = false;
        m->front ^= 1, m->fz_n++;
        m->st_dirty = true;
    }
    // (and out of the picture half as often again: nobody sees them, and a cut back to them is a frame behind at most)
    int every = pose_stride;
    if (m->outside && band3d_cull)
        every *= 2;
#ifndef __vita__
    static int full = -1;
    if (full < 0)
        full = getenv("GHV_POSEALL") != NULL;       // tests: everybody, as before
    if (full)
        every = pose_stride;
#endif
    bool my_turn = every <= 1 || (m->turn + (unsigned)m->job) % (unsigned)every == 0;
#ifndef __vita__
    static int stop = -1;
    if (stop < 0)
        stop = getenv("GHV_STOPPOSE") ? atoi(getenv("GHV_STOPPOSE")) : 0;      // tests: whoever has this slot, stopped (1 on) for two seconds of every ten
    if (stop == m->job + 1 && fmod(d->stamp, 10) < 2)
        my_turn = false;
#endif
    if (!reuse_pose && my_turn && m->job >= 0 && __atomic_load_n(&jobs[m->job].state, __ATOMIC_ACQUIRE) == 0) {
        jobs[m->job].d = *d;
        m->anew = false;
        // (the next of its five buffers, not drawn from for four frames)
        const int next = (m->st_at + 1) % 5;
        jobs[m->job].to = m->st_cap > 0 && !m->st_dirty && m->st_px[next] && m->lod[0].total_v <= m->st_cap && m->lod[1].total_v <= m->st_cap ? next + 1 : 0;
        jobs[m->job].asked = plat_now_us();
        __atomic_store_n(&jobs[m->job].state, 1, __ATOMIC_RELEASE);
        work_call();
    }
#endif
    reuse_pose = reuse_was;
    if (dry_run)
        return;
    // the pose as the worker last left it, through this frame's camera
    float mv[16], CW[3][3];
    camera(d, true, mv, CW);
    if (band3d_cull) {
        // out of the shot (a close-up of another): posed on, as they may be back next cut, but neither copied nor drawn -
        // the four were a hundred draws a frame whatever the camera had in it
        static int nocull = -1;
#ifndef __vita__
        if (nocull < 0)
            nocull = getenv("GHV_NOBANDCULL") != NULL;
        static int clog = -1;
        if (clog < 0)
            clog = getenv("GHV_CULLLOG") != NULL;
        if (clog) {
            // tests: and how many of a skipped member's vertices would have been in the picture (none should)
            bool off = off_screen(mv, m->box[m->front], m->box[m->front] + 3);
            int in = 0;
            const float * P = m->pose[m->front];
            for (int i = 0; off && i < m->lod[m->posed_lod[m->front]].total_v; i++, P += 3) {
                float X = mv[0] * P[0] + mv[4] * P[1] + mv[8] * P[2] + mv[12], Y = mv[1] * P[0] + mv[5] * P[1] + mv[9] * P[2] + mv[13];
                float W = mv[3] * P[0] + mv[7] * P[1] + mv[11] * P[2] + mv[15];
                in += W > 0.001f && X >= 0 && X <= SCREEN_W * W && Y >= 0 && Y <= SCREEN_H * W;
            }
            fprintf(stderr, "bandcull %s in %d off %d\n", m->name, in, off);
        }
#else
        nocull = 0;
#endif
        m->outside = !nocull && off_screen(mv, m->box[m->front], m->box[m->front] + 3);
        if (m->outside)
            return;
    }
#ifndef __vita__
    {
        // tests (GHV_FREEZELOG): somebody in the picture whose pose is old: they stand frozen
        static int fz = -1;
        if (fz < 0)
            fz = getenv("GHV_FREEZELOG") != NULL;
        if (fz) {
            if (m->fz_n != m->fz_front || !m->fz_t)
                m->fz_front = m->fz_n, m->fz_t = d->stamp;
            else if (d->stamp - m->fz_t > 0.1 && d->stamp > m->fz_said + 0.25) {
                fprintf(stderr, "frozen %s for %.2f s at %.2f: job %d state %d, outside %d\n", m->name, d->stamp - m->fz_t, d->stamp, m->job, m->job >= 0 ? jobs[m->job].state : -1, m->outside);
                m->fz_said = d->stamp;
            }
        }
    }
#endif
    B3Mesh * mesh = &m->lod[m->posed_lod[m->front]];
    size_t at = 0;
#ifdef GPU_SKIN
    if (m->gs > 0 && gpu_draw(m, d, mesh, mv))
        return;
#endif
    pose_stream(m, mesh->total_v);
#ifndef __vita__
    static int hidden = -1;
    if (hidden < 0)
        hidden = getenv("GHV_HIDEBAND") != NULL;        // tests: posed and lit, not drawn (the room behind them, to compare)
    if (hidden)
        return;
#endif
    const unsigned sx = m->st_cap > 0 ? m->st_xyz[m->st_at] : 0, sc = m->st_cap > 0 ? m->st_col[m->st_at] : 0;
    static int nogroup = -1;
#ifndef __vita__
    if (nogroup < 0)
        nogroup = getenv("GHV_NOPARTJOIN") != NULL || getenv("GHV_MESHLOG") != NULL;     // tests: part by part, as before
#else
    nogroup = 0;
#endif
    bool grouped = false, many = false;
    if (!nogroup) {
        // (a picture changed under a part - a rocker re-dressed - its groups made again)
        bool stale = !mesh->grp_tried;
        for (int pi = 0; !stale && mesh->ngrp && pi < mesh->nparts; pi++)
            stale = mesh->grp[mesh->pgrp[pi]].tex != mesh->parts[pi].tex;
        if (stale)
            band_groups(mesh);
        grouped = mesh->ngrp > 0;
    }
    if (grouped) {
        // What's solid first and as solid: a tile renderer's GPU (the Vita's, most phones') then paints only what's in front, once; tested
        // against its picture's alpha, every layer of a body and of the room behind it was painted, a close-up's most of all. Then what's cut
        // out. (Fading in or out as a whole: all of it mixed, as ever)
        const bool solid = (d->tint >> 24) == 255 && !no_solid();
        if (solid)
            gfx_mesh_opaque(true);
#ifdef GHV_CORE
        many = many_draw(mesh, mv, sx, sc, 0);
#endif
        for (int g = 0; g < mesh->ngrp && !many; g++) {
            const B3Group * G = &mesh->grp[g];
            if (G->n)
                gfx_mesh_vbo_at(mv, G->tex, sx, m->pose[m->front], mesh->vb_uv_all, mesh->uv_all, 0, 8, sc, m->col[m->front], 0, G->vb_idx, G->idx, G->n);
        }
        if (solid)
            gfx_mesh_opaque(false);
#ifdef GHV_CORE
        many = many && many_draw(mesh, mv, sx, sc, 1);
#endif
        for (int g = 0; g < mesh->ngrp && !many; g++) {
            const B3Group * G = &mesh->grp[g];
            if (G->nc)
                gfx_mesh_vbo_at(mv, G->tex, sx, m->pose[m->front], mesh->vb_uv_all, mesh->uv_all, 0, 8, sc, m->col[m->front], 0, G->vb_cut, G->cut, G->nc);
        }
    }
    for (int pi = 0; !grouped && pi < mesh->nparts; pi++) {
        B3Part * p = &mesh->parts[pi];
        if (!p->vb_tried) {
            p->vb_tried = true;
            p->vb_uv = gfx_vbo(p->uv, (size_t)p->vc * 8, false);
            p->vb_idx = gfx_vbo(p->idx, (size_t)p->tc * 6, true);
        }
#ifndef __vita__
        static int mlog = -1;
        if (mlog < 0)
            mlog = getenv("GHV_MESHLOG") ? atoi(getenv("GHV_MESHLOG")) : 0;
        if (mlog > 0 && gfx_draw_calls() == mlog) {
            const float * v = m->pose[m->front] + at * 3;
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (int i = 0; i < p->vc; i++)
                for (int c = 0; c < 3; c++) {
                    lo[c] = fminf(lo[c], v[i * 3 + c]);
                    hi[c] = fmaxf(hi[c], v[i * 3 + c]);
                }
            fprintf(stderr, "b3 %d: %s lod %d part %d verts %d tris %d box %.2f %.2f %.2f .. %.2f %.2f %.2f\n", mlog, m->name,
                    m->posed_lod[m->front], pi, p->vc, p->tc, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
        }
#endif
        gfx_mesh_vbo_at(mv, p->tex, sx, m->pose[m->front] + at * 3, p->vb_uv, p->uv, 0, 8, sc, m->col[m->front] + at, at, p->vb_idx, p->idx, p->tc * 3);
        at += (size_t)p->vc;
    }
#ifndef __vita__
    band_gloss(m, d, mesh, mv);
#endif
    if (!d->far && (!no_soft || (d->tint >> 24) != 255)) {
        // close up, the cut-out's edges again, soft: what the alpha test threw away of hair and lashes is blended in
        // over what's already there, so a strand's edge fades instead of stepping (it writes no depth: nothing behind it
        // is hidden by it)
        // (a model fading as a whole is cut out everywhere: then all of it, as the first pass)
        bool whole = (d->tint >> 24) != 255;
        const bool uv_all = mesh->vb_uv_all && nogroup <= 0;
        gfx_mesh_state(false, 0.06f);
        at = 0;
#ifdef GHV_CORE
        many = many && !whole && many_draw(mesh, mv, sx, sc, 2);
#else
        many = false;
#endif
        for (int pi = 0; pi < mesh->nparts && !many; pi++) {
            B3Part * p = &mesh->parts[pi];
#ifndef __vita__
            if (getenv("GHV_MESHLOG") && gfx_draw_calls() == atoi(getenv("GHV_MESHLOG")) && (whole || p->soft))
                fprintf(stderr, "b3 %d: %s soft pass, lod %d part %d verts %d\n", gfx_draw_calls(), m->name,
                        m->posed_lod[m->front], pi, p->vc);
#endif
            // (all of it in buffers: with the texture's places or the corners' numbers out of main memory, a PC's driver took the pose's own buffers out of the graphics card's memory to read them itself - 7 ms
            // each, five for everybody, in the middle of the song, at the cut that first showed them close - and a PS5's, a phone's and a Vita's copied them again at every draw)
            if (!p->vb_tried && (whole || p->soft == SOFT_ALL)) {
                p->vb_tried = true;
                p->vb_uv = uv_all ? 0 : gfx_vbo(p->uv, (size_t)p->vc * 8, false);
                p->vb_idx = gfx_vbo(p->idx, (size_t)p->tc * 6, true);
            }
            if (whole || p->soft == SOFT_ALL)
                gfx_mesh_vbo_at(mv, p->tex, sx, m->pose[m->front] + at * 3, uv_all ? mesh->vb_uv_all : p->vb_uv, p->uv, uv_all ? at : 0, 8, sc, m->col[m->front] + at, at, p->vb_idx, p->idx, p->tc * 3);
            else if (p->soft == SOFT_SOME) {
                if (!p->svb_tried) {
                    p->svb_tried = true;
                    p->vb_sidx = gfx_vbo(p->sidx, (size_t)p->stc * 6, true);
                }
                gfx_mesh_vbo_at(mv, p->tex, sx, m->pose[m->front] + at * 3, uv_all ? mesh->vb_uv_all : p->vb_uv, p->uv, uv_all ? at : 0, 8, sc, m->col[m->front] + at, at, p->vb_sidx, p->sidx, p->stc * 3);
            }
            at += (size_t)p->vc;
        }
        gfx_mesh_state(true, 0.45f);
    }
}

// The band drew a draw call a part - 30-odd a member, 125 a frame for the four - where the parts sharing a picture can
// go as one: the posed mesh is one array, so a group's triangles index into the whole of it (each part's own shifted by
// where it starts) with every part's texture places in one array alongside. Opaque and depth-tested, the order of the
// parts never showed. A model over 65535 corners, or no memory: drawn part by part as before (the user: "optimizing
// ... runs well on a vita and lower end devices")
#ifdef GHV_CORE
// A rocker's groups in a few draws instead of one a picture, twenty to forty of them (gc_many: a PS5's driver takes as long for one as for all). In the groups' own order, and the soft edges in their parts'
static void many_make(B3Mesh * mesh, int total)
{
    const int most = gfx_many();
    enum { RUNS = sizeof(mesh->many.run) / sizeof(mesh->many.run[0]) };
    if (most <= 0 || total <= 0 || total > 65535 || mesh->ngrp <= 0)
        return;
    int all = 0, k = 0, runs = 0, at = 0;
    for (int g = 0; g < mesh->ngrp; g++)
        all += mesh->grp[g].n + mesh->grp[g].nc;
    for (int i = 0; i < mesh->nparts; i++)
        all += mesh->parts[i].soft == SOFT_ALL ? mesh->parts[i].tc * 3 : mesh->parts[i].soft == SOFT_SOME ? mesh->parts[i].stc * 3 : 0;
    uint8_t * which = malloc((size_t)total);
    uint16_t * idx = malloc((size_t)(all ? all : 1) * 2);
    bool ok = which && idx;
    for (int i = 0; i < mesh->nparts && ok; at += mesh->parts[i++].vc)
        memset(which + at, mesh->pgrp[i], (size_t)mesh->parts[i].vc);
    for (int pass = 0; pass < 2 && ok; pass++)
        for (int from = 0; from < mesh->ngrp && ok; from += most) {
            const int to = from + most < mesh->ngrp ? from + most : mesh->ngrp, was = k;
            for (int g = from; g < to; g++) {
                const B3Group * G = &mesh->grp[g];
                const int n = pass ? G->nc : G->n;
                memcpy(idx + k, pass ? G->cut : G->idx, (size_t)n * 2), k += n;
            }
            if (k > was && (ok = runs < RUNS))
                mesh->many.run[runs].pass = (uint8_t)pass, mesh->many.run[runs].from = (uint8_t)from, mesh->many.run[runs].ntex = (uint8_t)(to - from), mesh->many.run[runs].at = was, mesh->many.run[runs++].n = k - was;
        }
    at = 0;
    for (int i = 0; i < mesh->nparts && ok; at += mesh->parts[i++].vc) {
        const B3Part * p = &mesh->parts[i];
        const int n = p->soft == SOFT_ALL ? p->tc * 3 : p->soft == SOFT_SOME ? p->stc * 3 : 0, from = mesh->pgrp[i] / most * most;
        const uint16_t * list = p->soft == SOFT_ALL ? p->idx : p->sidx;
        if (!n)
            continue;
        if (!runs || mesh->many.run[runs - 1].pass != 2 || mesh->many.run[runs - 1].from != from) {
            if (!(ok = runs < RUNS))
                break;
            mesh->many.run[runs].pass = 2, mesh->many.run[runs].from = (uint8_t)from, mesh->many.run[runs].ntex = (uint8_t)(mesh->ngrp - from < most ? mesh->ngrp - from : most), mesh->many.run[runs].at = k,
            mesh->many.run[runs++].n = 0;
        }
        for (int c = 0; c < n; c++)
            idx[k++] = (uint16_t)(list[c] + at);
        mesh->many.run[runs - 1].n += n;
    }
    if (ok && k) {
        mesh->many.vb_which = gfx_vbo(which, (size_t)total, false), mesh->many.vb_idx = gfx_vbo(idx, (size_t)k * 2, true);
        mesh->many.n = mesh->many.vb_which && mesh->many.vb_idx ? runs : 0;
    }
    free(which), free(idx);
}

// the stretches of one kind; false: none of it was drawn, it's to be done a picture at a time
static bool many_draw(const B3Mesh * mesh, const float mv[16], unsigned xyz, unsigned col, int pass)
{
    Tex * tex[256];
    if (!mesh->many.n || !xyz || !col || !mesh->vb_uv_all)
        return false;
    for (int g = 0; g < mesh->ngrp; g++)
        tex[g] = mesh->grp[g].tex;
    bool any = false;
    for (int i = 0; i < mesh->many.n; i++)
        if (mesh->many.run[i].pass == pass) {
            if (!gfx_mesh_many(mv, tex + mesh->many.run[i].from, mesh->many.run[i].from, mesh->many.run[i].ntex, xyz, mesh->vb_uv_all, col, mesh->many.vb_which, mesh->many.vb_idx, (size_t)mesh->many.run[i].at,
                               mesh->many.run[i].n) && !any)
                return false;
            any = true;
        }
    return true;
}
#endif

static bool band_groups(B3Mesh * mesh)
{
    mesh->grp_tried = true;
    free_groups(mesh);
    int total = 0;
    for (int i = 0; i < mesh->nparts; i++)
        total += mesh->parts[i].vc;
    if (total <= 0 || total > 65535 || mesh->nparts > 255)
        return false;
    mesh->uv_all = malloc((size_t)total * 8);
    mesh->pgrp = malloc((size_t)mesh->nparts);
    mesh->grp = calloc((size_t)mesh->nparts, sizeof(B3Group));
    int * cnt = calloc((size_t)mesh->nparts, sizeof(int));
    if (!mesh->uv_all || !mesh->pgrp || !mesh->grp || !cnt) {
        free(cnt);
        free_groups(mesh);
        return false;
    }
    int at = 0;
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        memcpy(mesh->uv_all + (size_t)at * 2, p->uv, (size_t)p->vc * 8);
        int g = 0;
        while (g < mesh->ngrp && mesh->grp[g].tex != p->tex)
            g++;
        if (g == mesh->ngrp)
            mesh->grp[mesh->ngrp++].tex = p->tex;
        mesh->pgrp[i] = (uint8_t)g;
        cnt[g] += p->tc * 3;
        at += p->vc;
    }
    bool ok = true;
    for (int g = 0; g < mesh->ngrp && ok; g++)
        ok = (mesh->grp[g].idx = malloc((size_t)cnt[g] * 2)) != NULL && (mesh->grp[g].cut = malloc((size_t)cnt[g] * 2)) != NULL;
    if (!ok) {
        free(cnt);
        free_groups(mesh);
        return false;
    }
    at = 0;
    for (int i = 0; i < mesh->nparts; i++) {
        B3Part * p = &mesh->parts[i];
        B3Group * G = &mesh->grp[mesh->pgrp[i]];
        int si = 0;                     // (the soft list is the part's own triangles in the same order: walked alongside)
        for (int t = 0; t < p->tc; t++) {
            const uint16_t * tri = p->idx + t * 3;
            const bool some = p->soft == SOFT_SOME && si < p->stc && !memcmp(p->sidx + si * 3, tri, 6), cut = some || p->soft == SOFT_ALL || !p->tex;
            si += some;
            for (int k = 0; k < 3; k++)
                *(cut ? &G->cut[G->nc++] : &G->idx[G->n++]) = (uint16_t)(tri[k] + at);
        }
        at += p->vc;
    }
    for (int g = 0; g < mesh->ngrp; g++) {      // (what each half didn't need given back)
        B3Group * G = &mesh->grp[g];
        uint16_t * a = realloc(G->idx, (size_t)(G->n ? G->n : 1) * 2), * b = realloc(G->cut, (size_t)(G->nc ? G->nc : 1) * 2);
        G->idx = a ? a : G->idx, G->cut = b ? b : G->cut;
    }
    free(cnt);
    mesh->vb_uv_all = gfx_vbo(mesh->uv_all, (size_t)total * 8, false);
    for (int g = 0; g < mesh->ngrp; g++) {
        B3Group * G = &mesh->grp[g];
        G->vb_idx = G->n ? gfx_vbo(G->idx, (size_t)G->n * 2, true) : 0;
        G->vb_cut = G->nc ? gfx_vbo(G->cut, (size_t)G->nc * 2, true) : 0;
    }
#ifdef GHV_CORE
    many_make(mesh, total);
#endif
    return true;
}

void band3d_shade(Band3D * m, const float at[3], float yaw, const ShadeBox * b)
{
    if (!m || !m->posed)
        return;
    B3Mesh * mesh = &m->lod[m->posed_lod[m->front]];
    if (!mesh->ngrp)
        return;                         // (not drawn yet)
    if (!mesh->all) {
        int n = 0;
        for (int g = 0; g < mesh->ngrp; g++)
            n += mesh->grp[g].n + mesh->grp[g].nc;
        if (!n || !(mesh->all = malloc((size_t)n * 2)))
            return;
        for (int g = 0; g < mesh->ngrp; g++) {
            memcpy(mesh->all + mesh->nall, mesh->grp[g].idx, (size_t)mesh->grp[g].n * 2), mesh->nall += mesh->grp[g].n;
            memcpy(mesh->all + mesh->nall, mesh->grp[g].cut, (size_t)mesh->grp[g].nc * 2), mesh->nall += mesh->grp[g].nc;
        }
        mesh->vb_all = gfx_vbo(mesh->all, (size_t)n * 2, true);
    }
    // from the floor up: what's lowest is nearest, and darkest (a shadow's sharp and deep at the feet, and thins away toward the head)
    static Tex * ramp;
    if (!ramp) {
        uint8_t px[32][4];
        for (int i = 0; i < 32; i++) {
            const float h = i / 31.0f;
            px[i][0] = px[i][1] = px[i][2] = (uint8_t)(255 * (1 - 0.5f * h)), px[i][3] = 255;
        }
        if (!(ramp = tex_rgba(&px[0][0], 32, 1, 0)))
            return;
    }
    pose_stream(m, mesh->total_v);
    float cy, sy;
    turn_sc(yaw, &sy, &cy);
    const float fx = band_flip() ? -1 : 1;
    const float W[3][3] = {{cy * fx, 0, sy}, {0, 1, 0}, {sy * fx, 0, -cy}};     // (camera()'s own)
    const float sx = SCREEN_W / b->w, sz = SCREEN_H / b->d;
    float mv[16];
    for (int c = 0; c < 4; c++) {
        const float x = c < 3 ? W[0][c] : at[0] - b->x0, y = c < 3 ? W[1][c] : at[1] - b->y, z = c < 3 ? W[2][c] : at[2] - b->z0;
        mv[c * 4] = (x - b->way[0] * y) * sx, mv[c * 4 + 1] = (z - b->way[1] * y) * sz;
        mv[c * 4 + 2] = y * 0.25f - (c < 3 ? 0 : 0.5f), mv[c * 4 + 3] = c == 3;
    }
    const bool vb = m->st_cap > 0;
    gfx_mesh_shape(mv, ramp, 0, 2.0f, vb ? m->st_xyz[m->st_at] : 0, m->pose[m->front], 0, mesh->vb_all, mesh->all, mesh->nall);
}

// Somebody seen in the floor. Under it there's another of them, upside down, and the lens sees that one through the boards: each of its corners goes to where the line from the lens to it comes through
// them, so the picture's one of the floor (the shadows' own, and laid as that is), and no corner of the floor has to be told where on the screen it is
void band3d_mirror(Band3D * m, const float at[3], float yaw, const ShadeBox * b, const float eye[3])
{
    if (!m || !m->posed)
        return;
    B3Mesh * mesh = &m->lod[m->posed_lod[m->front]];
    const float up = eye[1] - b->y;
    if (!mesh->ngrp || up < 0.05f)
        return;                         // (not drawn yet; or seen from under the floor)
    pose_stream(m, mesh->total_v);
    float cy, sy;
    turn_sc(yaw, &sy, &cy);
    const float fx = band_flip() ? -1 : 1;
    const float W[3][3] = {{cy * fx, 0, sy}, {0, 1, 0}, {sy * fx, 0, -cy}};     // (camera()'s own)
    const float sx = SCREEN_W / b->w, sz = SCREEN_H / b->d;
    float mv[16];
    for (int c = 0; c < 4; c++) {
        // (w: how far under the lens the other one's corner is; the nearer of two on one line is the one nearer the boards)
        const float w = c < 3 ? W[1][c] : up + at[1] - b->y, x = c < 3 ? W[0][c] : at[0] - eye[0], z = c < 3 ? W[2][c] : at[2] - eye[2];
        mv[c * 4] = ((eye[0] - b->x0) * w + up * x) * sx, mv[c * 4 + 1] = ((eye[2] - b->z0) * w + up * z) * sz;
        mv[c * 4 + 2] = -0.05f * w - (c < 3 ? 0 : 0.45f * up), mv[c * 4 + 3] = w;
    }
    const unsigned vx = m->st_cap > 0 ? m->st_xyz[m->st_at] : 0, vc = m->st_cap > 0 ? m->st_col[m->st_at] : 0;
    gfx_mesh_cull(0);
    gfx_mesh_state(true, 0.45f);
    if (!mesh->big_ok) {
        // (a dozen pictures on a body, and every one's a draw: five of them are nine tenths of it, and in a lacquered floor nobody misses a buckle)
        float area[256] = {0}, most = 0;
        const float * P = m->pose[m->front];
        for (int g = 0; g < mesh->ngrp && g < 256; g++) {
            const B3Group * G = &mesh->grp[g];
            for (int pass = 0; pass < 2; pass++)
                for (int t = 0; t + 2 < (pass ? G->nc : G->n); t += 3) {
                    const uint16_t * q = (pass ? G->cut : G->idx) + t;
                    const float * a = P + q[0] * 3, * b_ = P + q[1] * 3, * c_ = P + q[2] * 3, e[3] = {b_[0] - a[0], b_[1] - a[1], b_[2] - a[2]}, f[3] = {c_[0] - a[0], c_[1] - a[1], c_[2] - a[2]};
                    const float n[3] = {e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
                    area[g] += sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                }
        }
        for (int k = 0; k < 5; k++) {
            int best = -1;
            for (int g = 0; g < mesh->ngrp && g < 256; g++)
                if (area[g] > 0 && (best < 0 || area[g] > area[best]))
                    best = g;
            most = k ? most : best >= 0 ? area[best] : 0;
            mesh->big[k] = best >= 0 && area[best] > 0.06f * most ? (uint8_t)best : 0xff;
            if (best >= 0)
                area[best] = 0;
        }
        mesh->big_ok = true;
    }
    for (int k = 0; k < 5 && mesh->big[k] != 0xff; k++) {
        const B3Group * G = &mesh->grp[mesh->big[k]];
        if (G->n)
            gfx_mesh_vbo_at(mv, G->tex, vx, m->pose[m->front], mesh->vb_uv_all, mesh->uv_all, 0, 8, vc, m->col[m->front], 0, G->vb_idx, G->idx, G->n);
        if (G->nc)
            gfx_mesh_vbo_at(mv, G->tex, vx, m->pose[m->front], mesh->vb_uv_all, mesh->uv_all, 0, 8, vc, m->col[m->front], 0, G->vb_cut, G->cut, G->nc);
    }
}

// one limb of it: n joints (already on the floor: x, z, and how high they were), soft along both sides and at its ends
static void shade_strip(const float (*p)[3], const float * r, int n, float y, float deep, const float dir[2], const float from[2], float edge, float ** xyz, uint32_t ** col,
                        int * nv, uint16_t ** idx, int * ni)
{
    float d[2] = {0, 1};
    const int v0 = *nv;
    uint16_t * t = *idx;
    for (int i = 0; i < n; i++) {
        const float * a = p[i ? i - 1 : 0], * b = p[i < n - 1 ? i + 1 : n - 1];
        const float x = b[0] - a[0], z = b[2] - a[2], l = sqrtf(x * x + z * z);
        if (l > 0.02f)
            d[0] = x / l, d[1] = z / l;
        // (further off the floor: wider and fainter; past the stage's edge: none)
        const float w = r[i] + 0.03f + 0.05f * p[i][1], past = (p[i][0] - from[0]) * dir[0] + (p[i][2] - from[1]) * dir[1] - edge;
        float k = deep * (1 - 0.2f * p[i][1]) * (past < 0 ? 1 : past > 0.5f ? 0 : 1 - past * 2);
        const uint32_t none = RGBA(3, 2, 8, 0), c = RGBA(3, 2, 8, (int)(255 * (k < 0 ? 0 : k)));
        if (!i || i == n - 1) {         // (its end: a point past it, faded to nothing)
            const float e = i ? w : -w;
            float * o = *xyz;
            o[0] = p[i][0] + d[0] * e, o[1] = y, o[2] = p[i][2] + d[1] * e, *xyz += 3, *(*col)++ = none, ++*nv;
        }
        static const float across[4] = {-1, -0.4f, 0.4f, 1};
        for (int k_ = 0; k_ < 4; k_++) {
            float * o = *xyz;
            o[0] = p[i][0] - d[1] * w * across[k_], o[1] = y, o[2] = p[i][2] + d[0] * w * across[k_], *xyz += 3;
            *(*col)++ = k_ == 1 || k_ == 2 ? c : none, ++*nv;
        }
    }
    // (their numbers: the first end, its four across, the next four ..., the last four after the last end)
    const int last = v0 + 1 + (n - 1) * 4;          // the far end's point
#define ROW(i) (v0 + 1 + (i) * 4 + ((i) == n - 1))
    for (int k = 0; k < 3; k++) {
        *t++ = (uint16_t)v0, *t++ = (uint16_t)(ROW(0) + k), *t++ = (uint16_t)(ROW(0) + k + 1);
        *t++ = (uint16_t)last, *t++ = (uint16_t)(ROW(n - 1) + k + 1), *t++ = (uint16_t)(ROW(n - 1) + k);
        for (int i = 0; i < n - 1; i++) {
            const int a = ROW(i) + k, b = ROW(i + 1) + k;
            *t++ = (uint16_t)a, *t++ = (uint16_t)b, *t++ = (uint16_t)(b + 1), *t++ = (uint16_t)a, *t++ = (uint16_t)(b + 1), *t++ = (uint16_t)(a + 1);
        }
    }
#undef ROW
    *ni += (int)(t - *idx), *idx = t;
}

bool band3d_shade_limbs(const Band3D * m, const Band3DDraw * d, const float way[2], float floor, float edge, float deep)
{
    if (!m || !m->posed || (m->joint_ok[m->front] & (JO_LEGS | JO_TRUNK)) != (JO_LEGS | JO_TRUNK))
        return false;
    const uint8_t ok = m->joint_ok[m->front];
    // each joint on the floor where the lamp behind them throws it
    float cy, sy, P[20][3];
    turn_sc(d->yaw, &sy, &cy);
    const float fx = band_flip() ? -1 : 1;
    for (int i = 0; i < 20; i++) {
        const float * q = m->joint[m->front][i];
        const float h = fmaxf(0, d->pos[1] + q[1] - floor);
        P[i][0] = d->pos[0] + cy * fx * q[0] + sy * q[2] - way[0] * h, P[i][1] = h, P[i][2] = d->pos[2] + sy * fx * q[0] - cy * q[2] - way[1] * h;
    }
    static const struct { uint8_t at, n, need; float r[4]; } limb[6] = {
        {J_LEG, 4, JO_LEGS, {0.08f, 0.06f, 0.05f, 0.045f}}, {J_LEG + 4, 4, JO_LEGS, {0.08f, 0.06f, 0.05f, 0.045f}}, {J_TRUNK, 3, JO_TRUNK, {0.14f, 0.16f, 0.10f}},
        {J_ARM, 3, JO_ARMS, {0.055f, 0.045f, 0.045f}}, {J_ARM + 3, 3, JO_ARMS, {0.055f, 0.045f, 0.045f}}, {J_GUITAR, 3, JO_GUITAR, {0.12f, 0.15f, 0.03f}}};
    float xyz[96 * 3], * x = xyz;
    uint32_t col[96], * c = col;
    uint16_t idx[400], * t = idx;
    int nv = 0, ni = 0;
    const float l = sqrtf(way[0] * way[0] + way[1] * way[1]), dir[2] = {l > 0 ? -way[0] / l : 0, l > 0 ? -way[1] / l : 1}, from[2] = {d->pos[0], d->pos[2]};
    for (int i = 0; i < 6; i++)
        if ((ok & limb[i].need) == limb[i].need)
            shade_strip((const float (*)[3])(P + limb[i].at), limb[i].r, limb[i].n, floor + 0.025f, deep, dir, from, edge, &x, &c, &nv, &t, &ni);
    Band3DDraw cam = *d;
    cam.pos[0] = cam.pos[1] = cam.pos[2] = 0;       // (they're from the camera's target already)
    float mv[16], CW[3][3];
    camera(&cam, false, mv, CW);
    static const float uv[96 * 2];
    gfx_mesh_cull(0);
    gfx_mesh_state(false, 0.004f);
    gfx_mesh_depth(true);
    gfx_mesh_bias(true);
    gfx_mesh_xf(mv, NULL, xyz, uv, 8, col, idx, ni);
    gfx_mesh_bias(false);
    gfx_mesh_state(true, 0.45f);
    return true;
}

// a soft shadow on the floor under their feet as last posed (rad across, deep front to back, metres), through the
// model's own camera; behind anything nearer, writing no depth. After band3d_draw
void band3d_shadow(const Band3D * m, const Band3DDraw * d, uint32_t col, float rad, float deep)
{
    if (!m || !m->posed)
        return;
    // a fan: dark in the middle (col) and most of the way out (an inner ring at 60%), clear at the rim, 24 steps round
    // (no texture: the vertex colours are the blob)
    enum { N = 24 };
    Band3D * mw = (Band3D *)m;          // the smoothed shadow is cached on the model
    const float * raw = m->foot[m->front];
    // ease the blob toward the feet instead of letting it pop when the front pose buffer or the lowest vertex changes
    float dt = mw->shadow_t > 0 && d->stamp > mw->shadow_t ? (float)(d->stamp - mw->shadow_t) : 1 / 60.0f;
    if (dt > 0.1f)
        dt = 0.1f;
    float k = 1 - powf(0.0005f, dt);     // ~half the distance in a frame or two
    if (!mw->shadow_have) {
        memcpy(mw->shadow, raw, sizeof(mw->shadow));
        mw->shadow_have = true;
    } else {
        float dx = raw[0] - mw->shadow[0], dy = raw[1] - mw->shadow[1], dz = raw[2] - mw->shadow[2];
        if (dx * dx + dz * dz > 0.5f * 0.5f || fabsf(dy) > 0.5f)
            memcpy(mw->shadow, raw, sizeof(mw->shadow));   // a cut/jump: don't drag the shadow across the stage
        else
            for (int i = 0; i < 3; i++)
                mw->shadow[i] += (raw[i] - mw->shadow[i]) * k;
    }
    mw->shadow_t = d->stamp;
    const float * f = mw->shadow;
    float p[(2 * N + 1) * 3], uv[(2 * N + 1) * 2] = {0};
    uint32_t c[2 * N + 1];
    uint16_t idx[N * 18];
    p[0] = f[0];
    p[1] = f[1] + 0.06f;       // (feet sink a little into a venue floor: lower, the floor hid it)
    p[2] = f[2];
    c[0] = col;
    uint32_t mid = (col & 0x00ffffffu) | (uint32_t)((col >> 24) * 0.8f) << 24;
    static float rc[N], rs[N];
    if (rc[0] == 0)
        for (int i = N; i-- > 0;)
            rs[i] = sinf((float)i / N * 6.2831853f), rc[i] = cosf((float)i / N * 6.2831853f);
    for (int i = 0; i < N; i++) {
        const float ca = rc[i], sa = rs[i];
        for (int k = 0; k < 2; k++) {
            float * q = p + (1 + i + k * N) * 3, sc = k ? 1.0f : 0.6f;
            q[0] = f[0] + ca * rad * sc;
            q[1] = p[1];
            q[2] = f[2] + sa * deep * sc;
            c[1 + i + k * N] = k ? col & 0x00ffffffu : mid;
        }
        uint16_t i0 = (uint16_t)(1 + i), i1 = (uint16_t)(1 + (i + 1) % N), o0 = (uint16_t)(i0 + N), o1 = (uint16_t)(i1 + N);
        uint16_t * t = idx + i * 18;    // (both sides: lying flat, either can face the lens)
        const uint16_t tri[18] = {0, i0, i1, 0, i1, i0, i0, o0, o1, i0, o1, o0, i0, o1, i1, i0, i1, o1};
        memcpy(t, tri, sizeof(tri));
    }
    float mv[16], CW[3][3];
    camera(d, true, mv, CW);
    gfx_mesh_state(false, 0.004f);
    gfx_mesh_depth(true);
    gfx_mesh_xf(mv, NULL, p, uv, 8, c, idx, N * 18);
    gfx_mesh_state(true, 0.45f);
}

// a flat four-cornered thing on the stage (its own axes: x right, y up, z toward the audience, metres from what the
// camera looks at) through a camera: the floor, a shadow on it. Between band3d_begin and band3d_end; it neither reads
// nor writes the depth
void band3d_quad(const Band3DDraw * cam, const float p[4][3], Tex * tex, const float uv[4][2], const uint32_t col[4])
{
    static const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    gfx_mesh_state(false, 0.004f);
    gfx_mesh_depth(false);
    gfx_mesh_xf(mv, tex, &p[0][0], &uv[0][0], 8, col, idx, 6);
    gfx_mesh_depth(true);
    gfx_mesh_state(true, 0.45f);
}

// many quads on one texture in one draw, depth-tested and cut out where the picture's clear (the crowd: one draw a
// person was too many for a Vita); n at most 128
static bool quads_glow;
void band3d_quads(const Band3DDraw * cam, Tex * tex, const float (*p)[3], const float (*uv)[2], const uint32_t * col, int n)
{
    static uint16_t idx[128 * 12];
    if (n <= 0)
        return;
    n = n > 128 ? 128 : n;
    for (int q = 0; q < n; q++) {
        static const uint16_t k[12] = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};     // (both sides: cut-outs have no back)
        for (int i = 0; i < 12; i++)
            idx[q * 12 + i] = (uint16_t)(q * 4 + k[i]);
    }
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    // (light added on - the lightning's glows - keeps all its soft edge and leaves the depth alone: cut at half its alpha
    // and written to the depth, the bolts were thin white threads with their blue glow thrown away)
    gfx_mesh_state(!quads_glow, quads_glow ? 0.004f : 0.45f);
    gfx_mesh_depth(true);
    gfx_mesh_xf(mv, tex, &p[0][0], &uv[0][0], 8, col, idx, n * 12);
    gfx_mesh_depth(true);
    if (quads_glow)
        gfx_mesh_state(true, 0.45f);
}

void band3d_crowd(const Band3DDraw * cam, Tex * tex, const float (*p)[3], const float (*uv)[2], const uint32_t * col, int n, bool small)
{
    static uint16_t idx[BAND3D_CROWD * 6];
    if (!idx[1])
        for (int q = 0; q < BAND3D_CROWD; q++) {
            static const uint8_t k[6] = {0, 1, 2, 0, 2, 3};
            for (int i = 0; i < 6; i++)
                idx[q * 6 + i] = (uint16_t)(q * 4 + k[i]);
        }
    n = n > BAND3D_CROWD ? BAND3D_CROWD : n;
    if (n <= 0)
        return;
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    gfx_mesh_cull(0);                   // (turned to the lens, whichever way round)
    gfx_mesh_state(true, 0.5f);
    gfx_mesh_depth(true);
    gfx_mesh_cutout(true, small);
    gfx_mesh_xf(mv, tex, &p[0][0], &uv[0][0], 8, col, idx, n * 6);
    gfx_mesh_cutout(false, small);
    gfx_mesh_state(true, 0.45f);
}

void band3d_quads_glow(bool on)
{
    quads_glow = on;
}

// the camera's right and up in the world (a sprite stood in the scene faces it)
void band3d_cam_axes(const Band3DDraw * cam, float right[3], float up[3], float back[3])
{
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    for (int i = 0; i < 3; i++)
        right[i] = CW[0][i], up[i] = CW[1][i], back[i] = CW[2][i];
}

// ---------------------------------------------------------------------------------------------------- the venue
// World Tour's venue as a model (tools/venue3d.py, assets/venue3d/<zone>.v3d): in the stage's own axes, drawn through
// the same camera as the band, behind it. Unlit as the game has it (its light is in its textures); the show's colour and
// the dark away from the stage are a colour a vertex, made here from the light the tool left on each.
typedef struct {
    float p[3], uv[2];
    uint8_t l[4];
} V3Vert;

// World Tour's own materials for them, by the order of their parts (tools/venue_mats.py)
typedef struct {
    uint8_t r, g, b, a;         // the colour its picture is multiplied by (its square root, 128 is 1) and its opacity (255)
    uint8_t ref, mode, order;   // the alpha it's cut at (0 not cut); 0 solid, 1 its light added, 2 blended, + 4 lit by the
                                // room; when it's drawn
    uint8_t white;              // how light its picture is, all together
} VMat;
typedef struct {
    const char * zone;
    int n;
    float mean;                 // how bright its lit surfaces are, all together
    const VMat * of;            // each part's material
} VMZone;
typedef struct {
    uint8_t zone;
    uint16_t part;
    uint8_t kind;               // 1 its picture runs or turns, 2 it sways, 3 a banner in the wind, 4 a card facing the lens
    float k[23];
} VMove;
#include "venue_mats.inc"

typedef struct {
    Tex * tex;
    int vc, tc;
    float * xyz, * uv;
    const VMat * mat;           // World Tour's material (NULL: a venue the table doesn't know)
    uint8_t * amb;              // how much of the room's ambient light each vertex takes (its surface's colour; 128 all of it)
    const VMove * move;
    float * xyz0;               // (what sways: where it hangs at rest)
    uint8_t live;               // it turns, hangs or floats: which of the venue's live[], and one (0: it stands still)
    uint8_t * piece;            // several of them in one part: each corner's (NULL: all of it is `live`)
    uint8_t * light;            // its own light, red green blue (grey where the file has one level)
    uint8_t * lamp;             // lit by the show's lamps: planes of lstride bytes, its painted light in red, green and blue, how much of the ambient it
    int lstride;                // takes, then how much of each of its lamps (lamp_of, nlamp of them) reaches each corner. NULL: not by them
    uint8_t nlamp, lamp_of[8];
    unsigned lit_as;            // which of the venue's lights its colours were last made for (Venue3D's lit_now; 0 none yet)
    uint32_t * col;
    uint16_t * idx;
    float lo[3], hi[3];         // its box: a line that misses it misses its triangles
    unsigned vb_xyz, vb_uv, vb_col, vb_idx;     // in buffers the GPU keeps (its colours renewed with the show's)
    bool vb_tried, vb_col_old;
    bool one_sided;             // World Tour draws only its front (its walls: a shot from behind one sees through it)
    bool glow;                  // a light volume (a spot's beam): added onto what's behind, never in front of it
    bool flicker;               // a flipbook of grey squares: a light flickering on what's behind it, added on
    uint8_t acols, arows, afps, fx;
    uint8_t alpha;                      // see-through (a screen's overlay): its opacity x 255, 0 solid     // a flipbook (fx 1: cols x rows frames at fps) or fire (fx 2)
    float * runs;               // a box (lo, hi) for each RUN_TRIS triangles, for venue3d_hit: made when first asked
    float * uv0;                // (a flipbook's or fire's own UVs, which its frame or flicker moves)
    uint8_t * fade;             // (a wall of fire: how much of each corner there is, none where the sheet ends at its sides. NULL: all of all of them)
    int frame;
    int bit, nbit;              // the small things in it, each a stretch of its triangles (venue_bits): the first, and how many
    bool some_out;              // some of them are out of this shot (venue3d_aside)
#ifdef GHV_CORE
    int16_t join;               // which of the venue's lists it's in, and one (0: it's drawn by itself), where its corners begin there, and its numbers
    int jv, jat;
#endif
} V3Part;

#ifdef GHV_CORE
// The venue's still parts, up to 32 pictures in a draw (gfx_mesh_many). A PS5's driver wants 33 millionths of a second for each draw, whatever's in it, and a venue was ninety of them a
// frame, every wall, rail and amp its own; and each that the lamps had moved on was written over in a buffer the card might be reading, which waits for the card
typedef struct {
    int vc, tc, ntex, n;
    int * of;                   // its parts, in the order of their numbers
    int tex[32];                // (a part that has each of its pictures)
    uint32_t * col;
    bool old;                   // colours that haven't been sent
    uint8_t pass, ref;
    bool one_sided;
    unsigned vb_xyz, vb_uv, vb_col, vb_which, vb_idx;
} V3Join;
#endif

// the glow pass's occluders as a few big meshes (see venue_occluders)
typedef struct {
    int vc, tc;
    float * xyz, * uv;
    uint32_t * col;
    uint16_t * idx;
    unsigned vb_xyz, vb_uv, vb_col, vb_idx;
    bool one_sided;
} V3Occ;

// The venue's floors the band's shadows fall on (venue3d_shade_make), and the picture of them to lay there
enum { SHADE_TRIS = 6000 };
typedef struct {
    int n;                      // corners, three a triangle
    float * xyz, * uv;
    uint16_t * idx;
    unsigned vb_xyz, vb_uv, vb_idx;
    Tex * tex;
    float k[3];
    Tex * mir;                  // and what they mirror (venue3d_mirror): the flat ones at the band's own height, in a list of their own
    float mk[3];
    uint16_t * mir_idx;
    int nm;
    unsigned vb_mir;
} ShadeSet;

enum { NEAR_N = 96 };
// A piece of a part: a stretch of its numbers, in order. And what it's a piece of: a floor monitor's box, its grille and the name on it are three parts', and five of them one part
typedef struct {
    int at, n;
    int thing;
    bool glass;
    float lo[3], hi[3];
} V3Bit;
typedef struct {
    float lo[3], hi[3];
    bool out;                   // not in this shot
    bool glass;                 // seen through, all of it: a globe, a pane
} V3Thing;

struct Venue3D {
    V3Bit * bit;
    V3Thing * thing;
    int nbits, nthings;
    ShadeSet * shade;
    int nparts;
    V3Part * parts;
    V3Occ * occ;
    int nocc;
    bool occ_built;
#ifdef GHV_CORE
    V3Join * join;
    int njoin;
    bool join_tried;
#endif
    struct LampSet * rig;       // the show's lamps on its walls and floor (venue3d_lamps; NULL: none)
    unsigned lit_now;           // one more each time the lamps have moved
    struct { unsigned as; float light[3], back[3]; } round[4];  // venue3d_around's, and the lights they're of
    float marks[4][3];
    float tint[3];              // what col was last made for
    bool disc;                  // the player's own disc's (its own colours a vertex): World Tour's night grade
    struct { uint16_t part, corner; } near[4][NEAR_N];      // what's round each member's mark (venue3d_around), nnear of them
    int nnear[4];
    // what moves of its scenery (venue_enliven): how, about where, and where that has it now
    struct {
        uint8_t kind;
        float at[3], axis[3], c[3], hz, far, phase, M[12];
    } live[56];
    int nlive;
    VMove own[16];              // (and the cloths World Tour left still: LIVE_CLOTH)
    int nown;
};

#ifdef GHV_CORE
static void venue_unjoin(Venue3D * v)
{
    for (int i = 0; i < v->njoin; i++) {
        V3Join * j = &v->join[i];
        gfx_vbo_free(j->vb_xyz), gfx_vbo_free(j->vb_uv), gfx_vbo_free(j->vb_col), gfx_vbo_free(j->vb_which), gfx_vbo_free(j->vb_idx);
        free(j->of), free(j->col);
    }
    free(v->join);
    v->join = NULL, v->njoin = 0;
    for (int i = 0; v->parts && i < v->nparts; i++)
        v->parts[i].join = 0;
}
#endif

void venue3d_free(Venue3D * v)
{
    if (!v)
        return;
    for (int i = 0; v->parts && i < v->nparts; i++) {
        bool again = false;         // (parts share their pack's pictures: each freed once)
        for (int j = 0; j < i && !again; j++)
            again = v->parts[j].tex == v->parts[i].tex;
        if (!again)
            tex_free(v->parts[i].tex);
        gfx_vbo_free(v->parts[i].vb_xyz);
        gfx_vbo_free(v->parts[i].vb_uv);
        gfx_vbo_free(v->parts[i].vb_col);
        gfx_vbo_free(v->parts[i].vb_idx);
        free(v->parts[i].xyz);
        free(v->parts[i].uv);
        free(v->parts[i].uv0);
        free(v->parts[i].fade);
        free(v->parts[i].xyz0);
        free(v->parts[i].piece);
        free(v->parts[i].amb);
        free(v->parts[i].runs);
        free(v->parts[i].light);
        free(v->parts[i].lamp);
        free(v->parts[i].col);
        free(v->parts[i].idx);
    }
    free(v->rig);
    free(v->bit), free(v->thing);
    if (v->shade) {
        gfx_vbo_free(v->shade->vb_xyz);
        gfx_vbo_free(v->shade->vb_uv);
        gfx_vbo_free(v->shade->vb_idx);
        gfx_vbo_free(v->shade->vb_mir);
        free(v->shade->mir_idx);
        free(v->shade->xyz);
        free(v->shade->uv);
        free(v->shade->idx);
        free(v->shade);
    }
    for (int i = 0; i < v->nocc; i++) {
        gfx_vbo_free(v->occ[i].vb_xyz);
        gfx_vbo_free(v->occ[i].vb_uv);
        gfx_vbo_free(v->occ[i].vb_col);
        gfx_vbo_free(v->occ[i].vb_idx);
        free(v->occ[i].xyz);
        free(v->occ[i].uv);
        free(v->occ[i].col);
        free(v->occ[i].idx);
    }
    free(v->occ);
#ifdef GHV_CORE
    venue_unjoin(v);
#endif
    free(v->parts);
    free(v);
}

// ---------------------------------------------------------------------------------------------- a venue's own life
// World Tour's venues came off the disc as scenery: the big wheel stood still over the fair, the fans hung dead over the swamp's bar, the boats sat
// in the harbour as if it were concrete. Here's what turns, hangs or floats, by its parts; where, from the middle of the band's marks (none: its own
// middle, or its top for what hangs)
enum { LIVE_AS_ABOVE, LIVE_SPIN, LIVE_HANG, LIVE_FLOAT, LIVE_CAR, LIVE_CONE, LIVE_EACH,       // (each: every separate shape in its parts spins about its own middle)
       LIVE_CUP,                // carried round a ride's middle (at), spinning about its own as it goes: far times for each time round
       LIVE_SWIM,               // each part a fish: up and down a tank along the axis, far to each side of its middle, turning at the ends
       LIVE_SIGN,               // each part a sign somebody in the crowd holds up: pumped to the kick, tipped one way and the other (hz, far metres up)
       LIVE_CLOTH };            // each part a cloth held at its top, its foot swaying (hz, far metres); axis x 1: a line held at its ends, all of it
typedef struct {
    const char * zone;
    uint16_t of, from, to;      // how many parts the venue has (made otherwise, it's left alone), and which these are
    uint8_t kind;
    float axis[3], hz, far;     // the line it turns about; how often; how far (radians; a cone, metres)
    bool placed;
    float at[3];
} VLive;
static const VLive venue_life[] = {
    // the swamp's bar and the hotel: the fans
    {"bayou", 375, 134, 134, LIVE_SPIN, {0, 1, 0}, 0.62f, 0, false, {0}},
    {"bayou", 375, 187, 187, LIVE_SPIN, {0, 1, 0}, 0.71f, 0, false, {0}},
    {"hotel", 266, 160, 160, LIVE_SPIN, {0, 1, 0}, 0.65f, 0, false, {0}},
    // the fair's wheel, and its cars, upright all the way round (two parts each)
    {"fairgrounds", 271, 93, 96, LIVE_SPIN, {0, 0, 1}, 0.022f, 0, true, {-15.02f, 7.53f, -5.96f}},
    {"fairgrounds", 271, 198, 221, LIVE_CAR, {0, 0, 1}, 0.022f, 0.05f, true, {-15.02f, 7.53f, -5.96f}},
    // and its teacups, that stood with their riders in them: the ride goes round, and each cup about itself
    {"fairgrounds", 271, 109, 110, LIVE_SPIN, {0, 1, 0}, 0.050f, 0, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 103, 105, LIVE_CUP, {0, 1, 0}, 0.050f, 2.6f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 106, 107, LIVE_CUP, {0, 1, 0}, 0.050f, -3.4f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 108, 108, LIVE_CUP, {0, 1, 0}, 0.050f, 1.7f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 229, 231, LIVE_CUP, {0, 1, 0}, 0.050f, -2.9f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 232, 232, LIVE_CUP, {0, 1, 0}, 0.050f, 2.2f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 233, 234, LIVE_CUP, {0, 1, 0}, 0.050f, 3.7f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 235, 235, LIVE_CUP, {0, 1, 0}, 0.050f, -1.9f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 236, 236, LIVE_CUP, {0, 1, 0}, 0.050f, 2.4f, true, {-20.56f, 0, 13.90f}},
    {"fairgrounds", 271, 237, 237, LIVE_CUP, {0, 1, 0}, 0.050f, -2.1f, true, {-20.56f, 0, 13.90f}},
    // the hotel's fish, in their tank, and one in a bowl
    {"hotel", 266, 142, 152, LIVE_SWIM, {0.743f, 0, -0.669f}, 0.045f, 1.40f, true, {3.77f, 1.55f, 7.60f}},
    {"hotel", 266, 80, 80, LIVE_SWIM, {0, 0, 1}, 0.070f, 0.07f, true, {-4.06f, 1.16f, -4.60f}},
    // the harbour's paper lanterns, on their strings
    {"harbor", 314, 118, 120, LIVE_HANG, {0, 0, 0}, 0.31f, 0.055f, true, {-5.24f, 4.9f, 1.66f}},
    {"harbor", 314, 121, 123, LIVE_HANG, {0, 0, 0}, 0.28f, 0.050f, true, {5.05f, 6.5f, 1.66f}},
    {"harbor", 314, 126, 126, LIVE_HANG, {0, 0, 0}, 0.36f, 0.090f, true, {0.32f, 4.15f, 0.91f}},
    {"harbor", 314, 127, 127, LIVE_HANG, {0, 0, 0}, 0.33f, 0.090f, true, {2.46f, 4.7f, 0.91f}},
    // cloth: curtains, drapes, banners, tents and tarpaulins; pennants and cables along their lines
    {"castle", 214, 23, 23, LIVE_CLOTH, {0, 0, 0}, 0.19f, 0.090f, false, {0}},
    {"castle", 214, 75, 75, LIVE_CLOTH, {0, 0, 0}, 0.24f, 0.070f, false, {0}},
    {"castle", 214, 77, 77, LIVE_CLOTH, {0, 0, 0}, 0.21f, 0.060f, false, {0}},
    {"castle", 214, 83, 83, LIVE_CLOTH, {0, 0, 0}, 0.26f, 0.070f, false, {0}},
    {"castle", 214, 208, 208, LIVE_CLOTH, {0, 0, 0}, 0.21f, 0.060f, false, {0}},
    {"goth", 178, 86, 88, LIVE_CLOTH, {0, 0, 0}, 0.16f, 0.055f, false, {0}},
    {"cathedral", 243, 232, 232, LIVE_CLOTH, {0, 0, 0}, 0.20f, 0.090f, false, {0}},
    {"metalfest", 201, 132, 138, LIVE_SIGN, {0, 0, 1}, 0.9f, 0.13f, false, {0}},
    {"metalfest", 201, 179, 179, LIVE_CLOTH, {0, 0, 0}, 0.23f, 0.220f, false, {0}},
    {"metalfest", 201, 182, 182, LIVE_CLOTH, {0, 0, 0}, 0.23f, 0.220f, false, {0}},
    {"metalfest", 201, 79, 79, LIVE_CLOTH, {0, 0, 0}, 0.27f, 0.080f, false, {0}},
    {"metalfest", 201, 5, 5, LIVE_CLOTH, {1, 0, 0}, 0.30f, 0.050f, false, {0}},
    {"metalfest", 201, 98, 98, LIVE_CLOTH, {1, 0, 0}, 0.30f, 0.050f, false, {0}},
    {"fairgrounds", 271, 141, 142, LIVE_CLOTH, {1, 0, 0}, 0.55f, 0.090f, false, {0}},
    {"fairgrounds", 271, 157, 157, LIVE_CLOTH, {1, 0, 0}, 0.55f, 0.090f, false, {0}},
    {"fairgrounds", 271, 160, 160, LIVE_CLOTH, {1, 0, 0}, 0.55f, 0.090f, false, {0}},
    {"military", 251, 214, 214, LIVE_CLOTH, {1, 0, 0}, 0.60f, 0.080f, false, {0}},
    {"military", 251, 216, 216, LIVE_CLOTH, {1, 0, 0}, 0.60f, 0.080f, false, {0}},
    {"hob", 300, 53, 54, LIVE_CLOTH, {0, 0, 0}, 0.17f, 0.050f, false, {0}},
    {"hob", 300, 84, 85, LIVE_CLOTH, {0, 0, 0}, 0.17f, 0.050f, false, {0}},
    {"hob", 300, 128, 129, LIVE_CLOTH, {0, 0, 0}, 0.17f, 0.050f, false, {0}},
    {"hob", 300, 134, 134, LIVE_CLOTH, {0, 0, 0}, 0.17f, 0.050f, false, {0}},
    {"bayou", 375, 5, 5, LIVE_CLOTH, {0, 0, 0}, 0.20f, 0.060f, false, {0}},
    {"bayou", 375, 68, 68, LIVE_CLOTH, {0, 0, 0}, 0.20f, 0.060f, false, {0}},
    {"harbor", 314, 112, 112, LIVE_CLOTH, {0, 0, 0}, 0.26f, 0.050f, false, {0}},
    {"harbor", 314, 116, 116, LIVE_CLOTH, {0, 0, 0}, 0.26f, 0.050f, false, {0}},
    {"ballpark", 229, 187, 187, LIVE_CLOTH, {0, 0, 0}, 0.24f, 0.080f, false, {0}},
    {"ballpark", 229, 191, 191, LIVE_CLOTH, {0, 0, 0}, 0.24f, 0.080f, false, {0}},
    // the harbour's boats
    {"harbor", 314, 250, 254, LIVE_FLOAT, {0, 0, 0}, 0.21f, 0.060f, false, {0}},
    {"harbor", 314, 297, 301, LIVE_FLOAT, {0, 0, 0}, 0.18f, 0.055f, false, {0}},
    {"harbor", 314, 137, 140, LIVE_FLOAT, {0, 0, 0}, 0.24f, 0.065f, false, {0}},
    {"harbor", 314, 255, 263, LIVE_FLOAT, {0, 0, 0}, 0.13f, 0.022f, false, {0}},
    {"harbor", 314, 294, 294, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"harbor", 314, 310, 311, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    // chandeliers: goth's three with their candles, the cathedral's with all its bones
    {"goth", 178, 65, 65, LIVE_HANG, {0, 0, 0}, 0.27f, 0.020f, true, {-3.7f, 6.2f, 7.6f}},
    {"goth", 178, 67, 67, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"goth", 178, 108, 108, LIVE_HANG, {0, 0, 0}, 0.25f, 0.022f, true, {3.4f, 6.2f, 7.6f}},
    {"goth", 178, 110, 110, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"goth", 178, 111, 111, LIVE_HANG, {0, 0, 0}, 0.29f, 0.018f, true, {0, 6.2f, 14.8f}},
    {"goth", 178, 113, 113, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"cathedral", 243, 35, 42, LIVE_HANG, {0, 0, 0}, 0.19f, 0.020f, true, {-1.97f, 9.8f, 2.79f}},
    {"cathedral", 243, 184, 207, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    // the carrier's two jet engines at the front of the stage; the laboratory's globes; the new year's ball
    {"military", 251, 112, 112, LIVE_SPIN, {-0.005f, 0.429f, 0.903f}, 0.9f, 0, false, {0}},
    {"military", 251, 113, 113, LIVE_SPIN, {-0.005f, 0.429f, 0.903f}, -0.9f, 0, false, {0}},
    {"scifi", 224, 190, 190, LIVE_SPIN, {0, 1, 0}, 0.05f, 0, false, {0}},
    {"scifi", 224, 189, 189, LIVE_SPIN, {0, 1, 0}, -0.05f, 0, false, {0}},
    {"scifi", 224, 117, 117, LIVE_SPIN, {0, 1, 0}, 0.12f, 0, false, {0}},
    {"scifi", 224, 6, 6, LIVE_SPIN, {0, 1, 0}, -0.12f, 0, false, {0}},
    {"newyork", 202, 189, 189, LIVE_SPIN, {0, 1, 0}, 0.08f, 0, false, {0}},
    // the ballpark's four great flowers, two pictures' worth in two parts
    {"ballpark", 229, 47, 48, LIVE_EACH, {-0.215f, -0.022f, 0.976f}, 0.055f, 0, false, {0}},
    // loudspeakers: their cones out with the bass drum
    {"ballpark", 229, 12, 15, LIVE_CONE, {-0.21f, 0.13f, 0.97f}, 0, 0.030f, false, {0}},
    {"hob", 300, 210, 210, LIVE_CONE, {0, 0, 1}, 0, 0.022f, false, {0}},
    {"hob", 300, 212, 212, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"hob", 300, 214, 214, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"hob", 300, 216, 216, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"hob", 300, 221, 222, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"fairgrounds", 271, 172, 174, LIVE_CONE, {0, 0, 1}, 0, 0.025f, false, {0}},
    {"fairgrounds", 271, 176, 176, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"fairgrounds", 271, 190, 193, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"recordstore", 165, 13, 15, LIVE_CONE, {0, 0, 1}, 0, 0.022f, false, {0}},
    {"recordstore", 165, 26, 29, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"metalfest", 201, 20, 69, LIVE_CONE, {0, -0.07f, 1}, 0, 0.035f, false, {0}},
    {"newyork", 202, 30, 32, LIVE_CONE, {0, 0, 1}, 0, 0.030f, false, {0}},
    {"newyork", 202, 34, 54, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"castle", 214, 54, 54, LIVE_CONE, {0, 0, 1}, 0, 0.025f, false, {0}},
    {"castle", 214, 56, 57, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"castle", 214, 79, 79, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"cathedral", 243, 48, 48, LIVE_CONE, {0, 0, 1}, 0, 0.025f, false, {0}},
    {"cathedral", 243, 52, 53, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"cathedral", 243, 55, 55, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"cathedral", 243, 61, 64, LIVE_AS_ABOVE, {0}, 0, 0, false, {0}},
    {"bayou", 375, 80, 87, LIVE_CONE, {0, 0, 1}, 0, 0.022f, false, {0}},
};

static float venue_kick;                // the bass drum just struck: 1, and dying away

void venue3d_kick(float k)
{
    venue_kick = k;
}

static bool venue_still(void)
{
#ifdef __vita__
    return false;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_STILLVENUE") != NULL;   // tests: the scenery as it was, nothing of it moving
    return v;
#endif
}

// which shape a corner's of, by the lowest one it's been joined to
static int shape_of(int * of, int x)
{
    while (of[x] != x) {
        of[x] = of[of[x]];
        x = of[x];
    }
    return x;
}

// the separate shapes of a few parts (corners in the one place are one), each a thing that moves by itself: a corner of each says whose it is
static void live_each(Venue3D * v, const VLive * l)
{
    int n = 0, k = 0;
    for (int i = l->from; i <= l->to; i++)
        n += v->parts[i].vc;
    int * of = malloc((size_t)n * sizeof(int));
    const float ** at = malloc((size_t)n * sizeof(float *));
    for (int i = l->from; i <= l->to && of && at; i++)
        for (int q = 0; q < v->parts[i].vc; q++, k++)
            of[k] = k, at[k] = v->parts[i].xyz + q * 3;
    for (int a = 0; a < n && of && at; a++)
        for (int b = a + 1; b < n; b++)
            if (fabsf(at[a][0] - at[b][0]) < 0.003f && fabsf(at[a][1] - at[b][1]) < 0.003f && fabsf(at[a][2] - at[b][2]) < 0.003f)
                of[shape_of(of, b)] = shape_of(of, a);
    k = 0;
    for (int i = l->from; i <= l->to && of && at; k += v->parts[i].vc, i++)
        for (int t = 0; t < v->parts[i].tc; t++) {
            const uint16_t * q = v->parts[i].idx + t * 3;
            of[shape_of(of, k + q[1])] = shape_of(of, k + q[0]), of[shape_of(of, k + q[2])] = shape_of(of, k + q[0]);
        }
    // (their middles, then each part's corners told whose they are)
    const int first = v->nlive;
    int root[16], shapes = 0;
    for (int a = 0; a < n && of && at; a++) {
        const int r = shape_of(of, a);
        int s = 0;
        while (s < shapes && root[s] != r)
            s++;
        if (s == shapes) {
            if (shapes == 16 || v->nlive >= (int)(sizeof(v->live) / sizeof(v->live[0])))
                continue;
            root[shapes++] = r;
            memset(&v->live[v->nlive], 0, sizeof(v->live[0]));
            v->live[v->nlive].kind = LIVE_SPIN, v->live[v->nlive].hz = (s & 1 ? -1 : 1) * l->hz * (1 + 0.17f * (float)s);
            memcpy(v->live[v->nlive].axis, l->axis, sizeof(l->axis));
            v->nlive++;
        }
    }
    for (int s = 0; s < shapes; s++) {
        double sum[3] = {0};
        int m = 0;
        for (int a = 0; a < n; a++)
            if (shape_of(of, a) == root[s]) {
                for (int c = 0; c < 3; c++)
                    sum[c] += at[a][c];
                m++;
            }
        for (int c = 0; c < 3; c++)
            v->live[first + s].at[c] = v->live[first + s].c[c] = (float)(sum[c] / m);
    }
    k = 0;
    for (int i = l->from; i <= l->to && shapes; k += v->parts[i].vc, i++) {
        V3Part * p = &v->parts[i];
        p->piece = p->xyz0 ? NULL : malloc((size_t)p->vc);
        p->xyz0 = p->xyz0 ? p->xyz0 : malloc((size_t)p->vc * 12);
        if (!p->piece || !p->xyz0) {
            free(p->piece);
            p->piece = NULL;
            continue;
        }
        memcpy(p->xyz0, p->xyz, (size_t)p->vc * 12);
        p->live = (uint8_t)(first + 1);
        for (int q = 0; q < p->vc; q++) {
            p->piece[q] = (uint8_t)(first + 1);
            for (int s = 0; s < shapes; s++)
                if (shape_of(of, k + q) == root[s])
                    p->piece[q] = (uint8_t)(first + s + 1);
        }
        for (int c = 0; c < 3; c++)
            p->lo[c] -= 0.4f, p->hi[c] += 0.4f;
    }
    free(of);
    free(at);
}

// the parts that move marked (before the still ones that share a picture are joined: those of a kind that move are joined with each other)
static void venue_enliven(Venue3D * v, const char * zone, int parts)
{
    if (!v->disc || venue_still())
        return;
    float mid[3];
    for (int c = 0; c < 3; c++)
        mid[c] = (v->marks[0][c] + v->marks[1][c] + v->marks[2][c] + v->marks[3][c]) / 4;
    int kind = LIVE_AS_ABOVE, cloths = 0;       // (kind: the last entry's that says one)
    for (size_t e = 0; e < sizeof(venue_life) / sizeof(venue_life[0]); e++) {
        const VLive * l = &venue_life[e];
        if (strcmp(l->zone, zone) || (l->of && l->of != parts) || l->to >= parts)
            continue;
        kind = l->kind == LIVE_AS_ABOVE ? kind : l->kind;
#ifdef __vita__
        if (kind == LIVE_CONE || kind >= LIVE_CUP)
            continue;                   // (three more draws, for a finger's breadth; a dozen or two for a ride at the back, and corners sent again each frame)
#endif
        if (l->kind == LIVE_CLOTH) {
            for (int i = l->from; i <= l->to; i++) {
                V3Part * p = &v->parts[i];
                if (p->move || p->live || p->xyz0 || p->fx || p->glow || v->nown >= (int)(sizeof(v->own) / sizeof(v->own[0])))
                    continue;
                if (!(p->xyz0 = malloc((size_t)p->vc * 12)))
                    continue;
                memcpy(p->xyz0, p->xyz, (size_t)p->vc * 12);
                VMove * m = &v->own[v->nown++];
                memset(m, 0, sizeof(*m));
                m->kind = 2;            // (World Tour's own way with a cloth's free end: venue_sway)
                const float w = 6.2831853f * l->hz * (1 + 0.06f * (float)(i % 5));
                m->k[0] = w, m->k[1] = w * 0.83f, m->k[2] = l->far;
                m->k[3] = p->hi[1] + (l->axis[0] > 0 ? 1 : 0), m->k[4] = l->axis[0] > 0 ? p->hi[1] + 0.01f : p->lo[1];
                p->move = m;
                for (int c = 0; c < 3; c++)
                    p->lo[c] -= l->far, p->hi[c] += l->far;
                cloths++;
            }
            continue;
        }
        if (l->kind == LIVE_EACH) {
            live_each(v, l);
            continue;
        }
        const int each = l->kind == LIVE_CAR ? 2 : l->kind == LIVE_SWIM || l->kind == LIVE_SIGN ? 1 : l->to - l->from + 1;
        for (int at = l->from; at + each - 1 <= l->to; at += each) {
            if (l->kind != LIVE_AS_ABOVE) {
                if (v->nlive >= (int)(sizeof(v->live) / sizeof(v->live[0])))
                    return;
                memset(&v->live[v->nlive], 0, sizeof(v->live[0]));
                v->live[v->nlive].kind = l->kind;
                v->live[v->nlive].hz = l->hz, v->live[v->nlive].far = l->far, v->live[v->nlive].phase = (float)(v->nlive * 137 % 360) * 0.0174533f;
                memcpy(v->live[v->nlive].axis, l->axis, sizeof(l->axis));
                // their middle: what they turn about, unless it's said
                double sum[3] = {0};
                float hi = -1e9f;
                int n = 0;
                for (int i = at; i < at + each; i++)
                    for (int k = 0; k < v->parts[i].vc; k++, n++) {
                        for (int c = 0; c < 3; c++)
                            sum[c] += v->parts[i].xyz[k * 3 + c];
                        hi = fmaxf(hi, v->parts[i].xyz[k * 3 + 1]);
                    }
                for (int c = 0; c < 3; c++) {
                    v->live[v->nlive].c[c] = (float)(sum[c] / (n ? n : 1));
                    v->live[v->nlive].at[c] = l->placed ? mid[c] + l->at[c] : v->live[v->nlive].c[c];
                }
                if (l->kind == LIVE_CAR)
                    v->live[v->nlive].c[1] = hi;        // (it hangs from its top)
                if (l->kind == LIVE_CUP || l->kind == LIVE_SWIM)        // (the cup's own middle, not its riders')
                    for (int c = 0; c < 3; c++)
                        v->live[v->nlive].c[c] = (v->parts[at].lo[c] + v->parts[at].hi[c]) / 2;
                if (l->kind == LIVE_SWIM)               // (no two as quick)
                    v->live[v->nlive].hz *= 0.65f + 0.75f * (float)((at * 37) % 11) / 10;
                v->nlive++;
            }
            if (!v->nlive)
                break;
            const int k = v->nlive - 1;
            for (int i = at; i < at + each; i++) {
                V3Part * p = &v->parts[i];
                if (p->xyz0 || p->fx == 3 || p->fx == 4)
                    continue;
                p->live = (uint8_t)(k + 1);
                if (v->live[k].kind == LIVE_SWIM)
                    p->one_sided = false;               // (seen going both ways)
                // the box it can be in: turned about its place, all the way round; else a little past where it is
                if (v->live[k].kind == LIVE_SPIN || v->live[k].kind == LIVE_CAR || v->live[k].kind == LIVE_CUP) {
                    float r = 0;
                    for (int q = 0; q < p->vc; q++)
                        r = fmaxf(r, sqrtf((p->xyz[q * 3] - v->live[k].at[0]) * (p->xyz[q * 3] - v->live[k].at[0]) + (p->xyz[q * 3 + 1] - v->live[k].at[1]) * (p->xyz[q * 3 + 1] - v->live[k].at[1]) +
                                           (p->xyz[q * 3 + 2] - v->live[k].at[2]) * (p->xyz[q * 3 + 2] - v->live[k].at[2])));
                    for (int c = 0; c < 3; c++)
                        p->lo[c] = v->live[k].at[c] - r, p->hi[c] = v->live[k].at[c] + r;
                } else {
                    const float r = v->live[k].kind == LIVE_SWIM ? 2 * l->far + 0.3f : 0.4f;
                    for (int c = 0; c < 3; c++)
                        p->lo[c] -= r, p->hi[c] += r;
                }
            }
        }
    }
    if (v->nlive || cloths)
        plat_log("venue3d: %d things of %s's move, %d cloths sway", v->nlive, zone, cloths);
}

// a turn by an angle about a line through a point, then a shift
static void live_turn(float M[12], const float at[3], const float ax[3], float a, const float by[3])
{
    const float c = cosf(a), s = sinf(a), o = 1 - c, x = ax[0], y = ax[1], z = ax[2];
    const float R[9] = {c + x * x * o, x * y * o - z * s, x * z * o + y * s, y * x * o + z * s, c + y * y * o, y * z * o - x * s, z * x * o - y * s, z * y * o + x * s, c + z * z * o};
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++)
            M[r * 4 + k] = R[r * 3 + k];
        M[r * 4 + 3] = at[r] + by[r] - (R[r * 3] * at[0] + R[r * 3 + 1] * at[1] + R[r * 3 + 2] * at[2]);
    }
}

// where each of them is now
static void venue_live(Venue3D * v, double now)
{
    static const float none[3] = {0, 0, 0};
    const float two = 6.2831853f;
    for (int k = 0; k < v->nlive; k++) {
        const float * at = v->live[k].at, * ax = v->live[k].axis, hz = v->live[k].hz, far = v->live[k].far, ph = v->live[k].phase;
        const float turn = (float)fmod(now * hz, 1) * two;
        float * M = v->live[k].M;
        if (v->live[k].kind == LIVE_SPIN)
            live_turn(M, at, ax, turn, none);
        else if (v->live[k].kind == LIVE_CAR) {
            // (its hook round the axle, itself upright but for a swing)
            const float * c = v->live[k].c, dx = c[0] - at[0], dy = c[1] - at[1], cs = cosf(turn), sn = sinf(turn);
            const float by[3] = {dx * cs - dy * sn - dx, dx * sn + dy * cs - dy, 0};
            live_turn(M, c, ax, far * sinf((float)fmod(now * 0.31, 1) * two + ph), by);
        } else if (v->live[k].kind == LIVE_CUP) {
            // round the ride's middle on the floor, and about its own, a little quicker and slower as it's pulled round
            const float * c = v->live[k].c, dx = c[0] - at[0], dz = c[2] - at[2], cs = cosf(turn), sn = sinf(turn);
            const float by[3] = {dx * cs + dz * sn - dx, 0, dz * cs - dx * sn - dz};
            const float own = turn * 1 + (float)fmod(now * hz * far, 1) * two + 0.9f * sinf((float)fmod(now * hz * 2, 1) * two + ph);
            live_turn(M, c, ax, own, by);
        } else if (v->live[k].kind == LIVE_SWIM) {
            // along the tank and back, slowing to turn at each end; it noses up and down on the way
            const float * c = v->live[k].c, w = (float)fmod(now * hz, 1) * two + ph, s = sinf(w), go = cosf(w);
            const float along = (c[0] - at[0]) * ax[0] + (c[2] - at[2]) * ax[2];
            const float bob = 0.045f * sinf((float)fmod(now * hz * 3.7, 1) * two + ph * 3) * (far > 0.3f ? 1 : 0.2f);
            const float by[3] = {ax[0] * (far * s - along), bob, ax[2] * (far * s - along)}, up[3] = {0, 1, 0};
            // (they're modelled facing along z: turned to the tank's own line, and right round in a fifth of the way when they turn back)
            const float line = atan2f(ax[0], ax[2]), k2 = go * 5 < -1 ? -1 : go * 5 > 1 ? 1 : go * 5;
            live_turn(M, c, up, line + (1 - k2) * 1.5707963f, by);
        } else if (v->live[k].kind == LIVE_SIGN) {
            // (about the hands that have it, under it)
            const float hands[3] = {at[0], at[1] - 0.75f, at[2]}, by[3] = {0, far * (0.45f * fabsf(sinf(turn * 0.5f + ph)) + 0.55f * venue_kick), 0};
            live_turn(M, hands, ax, 0.085f * sinf(turn * 0.5f + ph * 2.3f) + 0.03f * sinf((float)fmod(now * hz * 0.37, 1) * two + ph), by);
        } else if (v->live[k].kind == LIVE_CONE) {
            const float by[3] = {ax[0] * far * venue_kick, ax[1] * far * venue_kick, ax[2] * far * venue_kick};
            live_turn(M, at, ax, 0, by);
        } else {
            // hanging or afloat: two slow swings across each other, never quite in step; a boat's keel goes up and down with them
            const float a = far * sinf(turn + ph), b = far * 0.7f * sinf((float)fmod(now * hz * 0.83, 1) * two + ph * 2.3f), l = sqrtf(a * a + b * b);
            const float line[3] = {l > 1e-6f ? a / l : 1, 0, l > 1e-6f ? b / l : 0};
            const float by[3] = {0, v->live[k].kind == LIVE_FLOAT ? 0.045f * sinf((float)fmod(now * hz * 1.27, 1) * two + ph) : 0, 0};
            live_turn(M, at, line, l, by);
        }
    }
}

int venue3d_afloat(const Venue3D * v, const float p[3])
{
    // (each thing's box, off its corners: worked out once a venue. The smallest that has the place in it: a sampan beside a ship is inside the ship's)
    static const Venue3D * of;
    static float box[56][6];
    if (!v || v->nlive <= 0)
        return 0;
    if (of != v) {
        of = v;
        for (int k = 0; k < 56; k++)
            for (int c = 0; c < 3; c++)
                box[k][c] = 1e9f, box[k][3 + c] = -1e9f;
        for (int i = 0; i < v->nparts; i++) {
            const V3Part * q = &v->parts[i];
            for (int n = 0; (q->live || q->piece) && n < q->vc; n++) {
                const int k = (q->piece ? q->piece[n] : q->live) - 1;
                if (k < 0 || k >= v->nlive)
                    continue;
                for (int c = 0; c < 3; c++)
                    box[k][c] = fminf(box[k][c], q->xyz[n * 3 + c]), box[k][3 + c] = fmaxf(box[k][3 + c], q->xyz[n * 3 + c]);
            }
        }
    }
    int best = 0;
    float size = 1e9f;
    for (int k = 0; k < v->nlive; k++) {
        const float * b = box[k], a = (b[3] - b[0]) * (b[5] - b[2]);
        if (v->live[k].kind == LIVE_FLOAT && a > 0 && a < size && p[0] > b[0] - 0.2f && p[0] < b[3] + 0.2f && p[2] > b[2] - 0.2f && p[2] < b[5] + 0.2f && p[1] > b[1] - 0.3f && p[1] < b[4] + 0.5f)
            size = a, best = k + 1;
    }
    return best;
}

void venue3d_aboard(const Venue3D * v, int which, const float p[3], float out[3])
{
    if (which < 1 || which > v->nlive) {
        memcpy(out, p, 12);
        return;
    }
    const float * M = v->live[which - 1].M;
    for (int r = 0; r < 3; r++)
        out[r] = M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
}

static void venue_merge(Venue3D * v);

// ---------------------------------------------------------------------------------------------- a stage for Tool's venue
// World Tour's Tool venue is a work of art and no stage: a tunnel of carved faces eighty metres long with an eye in a clock at its end. Its band
// stands 38 metres under that, out of its two cameras' sight, and here it was a band in a void. The set's brought down round the band, the clock hanging
// behind the drums, and they're given something to stand on: a round stage with the clock's own works for a floor, its metal for
// the rest. Its marks are metalfest's to the centimetre, so metalfest's cameras and its light show do for it (venue3d_lends)
static bool venue_tool(const char * zone)
{
#ifndef __vita__
    if (getenv("GHV_OLDTOOL"))
        return false;                   // tests: the band in the void
#endif
    return !strcmp(zone, "tool");
}

// whose cameras and lights a venue has: its own, or another's (and how far those are to be moved)
const char * venue3d_lends(const char * zone, float off[3])
{
    static const char lender[] = "metalfest";
    off[0] = off[1] = off[2] = 0;
    if (!zone || !venue_tool(zone) || !disc_venue_dir())
        return zone;
    float at[2][3] = {{0}};
    for (int i = 0; i < 2; i++) {
        char path[600];
        uint8_t h[56];
        snprintf(path, sizeof(path), "%s%s.v3d", disc_venue_dir(), i ? lender : zone);
        FILE * f = open_asset(path, "rb");
        const bool ok = f && fread(h, sizeof(h), 1, f) == 1 && !memcmp(h, "V3D", 3);
        if (f)
            fclose(f);
        if (!ok)
            return zone;
        memcpy(at[i], h + 8 + 12, 12);  // (the singer's mark)
    }
    for (int c = 0; c < 3; c++)
        off[c] = at[0][c] - at[1][c];
    return lender;
}

// its eye looks about, the faces go slowly by, the clock turns
static const VMove * tool_move(int part)
{
    static const VMove eye = {0, 0, 1, {0, 0.045f, 0.37f, 0, 0, 0.035f, 0.23f, 1, 0, 0.5f, 0.5f}};
    static const VMove clock = {0, 0, 1, {0, 0, 0, 0, 0, 0, 0, 0, 0.06f, 0.5f, 0.5f}};
    static const VMove faces = {0, 0, 1, {0, 0, 0, 0, -0.012f, 0, 0, 0, 0, 0, 0}};
    return part == 1 ? &eye : part == 4 ? &clock : part == 6 || part == 7 ? &faces : NULL;
}

// a part turned on a lathe: rings of (radius, height, light) about a place. tex: whose picture; round: laid flat on it, else round it `round` times
static bool lathe_part(V3Part * p, const float at[3], const float (*ring)[3], int rings, const V3Part * like, float wraps)
{
    enum { SEG = 64 };
    memset(p, 0, sizeof(*p));
    p->vc = rings * (SEG + 1), p->tc = (rings - 1) * SEG * 2;
    p->frame = -1;
    p->tex = like->tex;
    p->xyz = malloc((size_t)p->vc * 12), p->uv = malloc((size_t)p->vc * 8), p->light = malloc((size_t)p->vc * 3);
    p->col = malloc((size_t)p->vc * 4), p->idx = malloc((size_t)p->tc * 6);
    if (!p->xyz || !p->uv || !p->light || !p->col || !p->idx)
        return false;
    float widest = 0, along = 0;
    for (int r = 0; r < rings; r++)
        widest = fmaxf(widest, ring[r][0]);
    for (int r = 0, k = 0; r < rings; r++) {
        if (r)
            along += hypotf(ring[r][0] - ring[r - 1][0], ring[r][1] - ring[r - 1][1]);
        for (int s = 0; s <= SEG; s++, k++) {
            const float a = (float)s / SEG * 6.2831853f, c = cosf(a), n = sinf(a);
            float * v = p->xyz + k * 3;
            v[0] = at[0] + c * ring[r][0], v[1] = at[1] + ring[r][1], v[2] = at[2] + n * ring[r][0];
            p->uv[k * 2] = wraps > 0 ? (float)s / SEG * wraps : 0.5f + 0.47f * c * ring[r][0] / widest;
            p->uv[k * 2 + 1] = wraps > 0 ? along * 0.35f : 0.5f + 0.47f * n * ring[r][0] / widest;
            memset(p->light + k * 3, (int)ring[r][2], 3);
            for (int x = 0; x < 3; x++)
                p->lo[x] = k ? fminf(p->lo[x], v[x]) : v[x], p->hi[x] = k ? fmaxf(p->hi[x], v[x]) : v[x];
        }
    }
    for (int r = 0, t = 0; r + 1 < rings; r++)
        for (int s = 0; s < SEG; s++) {
            const uint16_t a = (uint16_t)(r * (SEG + 1) + s), b = (uint16_t)(a + SEG + 1);
            const uint16_t six[6] = {a, b, (uint16_t)(b + 1), a, (uint16_t)(b + 1), (uint16_t)(a + 1)};
            memcpy(p->idx + t, six, sizeof(six));
            t += 6;
        }
    return true;
}

static void tool_stage(Venue3D * v)
{
    if (v->nparts < 8)
        return;
    // the set brought down: the clock's middle over the stage's back, six and a half metres up
    const float * drum = v->marks[0], * sing = v->marks[1];
    const float by[3] = {drum[0] - 0.5f, sing[1] + 6.55f - 20.55f, drum[2] - 14 + 30};
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        for (int k = 0; k < p->vc; k++)
            for (int c = 0; c < 3; c++)
                p->xyz[k * 3 + c] += by[c];
        for (int c = 0; c < 3; c++)
            p->lo[c] += by[c], p->hi[c] += by[c];
        // (its light was World Tour's lamps down in it, the same green on all of it: by itself it's as good as black)
        static const float up[8] = {1, 1.7f, 1, 2.6f, 2.8f, 1.6f, 3.4f, 3.0f};
        for (int k = 0; k < p->vc; k++) {
            const uint8_t * q = p->light + k * 3;
            const float l = (float)(q[0] + q[1] + q[2]) / 3 * up[i & 7];
            for (int c = 0; i < 8 && c < 3; c++)
                p->light[k * 3 + c] = (uint8_t)fminf(255, l * 0.7f + (float)p->light[k * 3 + c] * up[i] * 0.3f);
        }
    }
    V3Part * more = realloc(v->parts, (size_t)(v->nparts + 4) * sizeof(V3Part));
    if (!more)
        return;
    v->parts = more;
    static const float top[5][3] = {{0, 0, 150}, {2.5f, 0, 145}, {5, 0, 128}, {7.2f, 0, 100}, {8.6f, 0, 72}};
    static const float body[7][3] = {{8.6f, 0, 150}, {8.8f, -0.1f, 170}, {8.8f, -0.55f, 90}, {8.1f, -0.85f, 60}, {5.5f, -1.5f, 45}, {2, -2.2f, 35}, {0.01f, -2.4f, 30}};
    static const float riser[4][3] = {{0.01f, 0, 170}, {1.75f, 0, 150}, {1.8f, -0.05f, 185}, {1.8f, -0.62f, 80}};
    const float mid[3] = {drum[0], sing[1] - 0.004f, drum[2] + 2.2f}, seat[3] = {drum[0], drum[1] - 0.004f, drum[2]};
    const V3Part clock = v->parts[4], metal = v->parts[3];
    const struct {
        const float * at;
        const float (*ring)[3];
        int rings;
        const V3Part * like;
        float wraps;
    } made[3] = {{mid, top, 5, &clock, 0}, {mid, body, 7, &metal, 14}, {seat, riser, 4, &metal, 5}};
    for (int i = 0; i < 3; i++) {
        V3Part * p = &v->parts[v->nparts];
        const bool ok = lathe_part(p, made[i].at, made[i].ring, made[i].rings, made[i].like, made[i].wraps);
        v->nparts++;                    // (made in part, it's let go with the rest)
        if (!ok) {
            p->vc = p->tc = 0;
            return;
        }
    }
}

// paper falling: coloured scraps, few and scattered, on black (added on); it repeats both ways
static Tex * confetti_tex(void)
{
    enum { N = 256, SCRAPS = 330 };
    static const uint8_t c[7][3] = {{255, 214, 90}, {255, 90, 80}, {90, 170, 255}, {255, 255, 255}, {255, 120, 200}, {110, 230, 130}, {255, 170, 70}};
    uint8_t * px = calloc(N * N, 4);
    if (!px)
        return NULL;
    for (int i = 0; i < N * N; i++)
        px[i * 4 + 3] = 255;
    uint32_t r = 20090101;
    for (int k = 0; k < SCRAPS; k++) {
        r = r * 1664525u + 1013904223u;
        int x = r >> 8 & (N - 1), y = r >> 17 & (N - 1);
        r = r * 1664525u + 1013904223u;
        // (each turned its own way as it falls: some broad, some edge-on and dimmer)
        int w = 1 + (r >> 10 & 1), h = 2 + (r >> 12 & 1), shade = 120 + (int)(r >> 16 & 127);
        const uint8_t * q = c[(r >> 24) % 7];
        for (int dy = 0; dy < h; dy++)
            for (int dx = 0; dx < w; dx++) {
                uint8_t * o = px + (((y + dy) & (N - 1)) * N + ((x + dx) & (N - 1))) * 4;
                for (int a = 0; a < 3; a++)
                    o[a] = (uint8_t)(q[a] * shade / 255);
            }
    }
    Tex * t = tex_rgba(px, N, N, TEX_MIPMAP | TEX_REPEAT);
    free(px);
    return t;
}

#ifndef __vita__
static void venue_shade(Venue3D * v, const char * zone);
#endif

static void venue_near(Venue3D * v);

// A venue's pictures, packed in one file of seven to seventeen megabytes ("V3T1", how many, then each one's name, 32, and length, 4; then their
// bytes): the table read, and a picture itself only if the cache hasn't got it ready made. The cache knows one by its bytes' crc32, and all of the
// file was read off the Vita's card each song to work them out: they're kept beside the cache (<zone>.ids) once known
typedef struct {
    FILE * f;
    uint8_t * table;
    int n;
    long * at;                  // where each one's bytes are, and one past the last
    struct { uint32_t crc; uint8_t known, grey; } * id;     // known: 1 its crc, 2 whether it's grey all over
    bool news;
    char ids[600];
    uint32_t key[3];            // the file's: how long it is, its crc32 (its time where it isn't the bake's), how many pictures
    uint8_t * bytes;            // the last one read
    int have;
} VPics;

static void vpics_open(VPics * v, const char * path, const char * zone)
{
    memset(v, 0, sizeof(*v));
    v->have = -1;
    uint8_t h[8];
    if (!(v->f = open_asset(path, "rb")))
        return;
    int32_t n = 0;
    if (fread(h, 1, 8, v->f) == 8 && !memcmp(h, "V3T1", 4))
        memcpy(&n, h + 4, 4);
    if (n <= 0 || n > 4096 || !(v->table = malloc((size_t)n * 36)) || !(v->at = malloc((size_t)(n + 1) * sizeof(long))) ||
        !(v->id = calloc((size_t)n, sizeof(*v->id))) || fread(v->table, 36, (size_t)n, v->f) != (size_t)n)
        return;
    fseek(v->f, 0, SEEK_END);
    const long size = ftell(v->f);
    v->at[0] = 8 + (long)n * 36;
    for (int k = 0; k < n; k++) {
        uint32_t len;
        memcpy(&len, v->table + k * 36 + 32, 4);
        if (len > (uint32_t)size || v->at[k] + (long)len > size)
            break;              // (cut short: the ones before it)
        v->at[k + 1] = v->at[k] + (long)len;
        v->n = k + 1;
    }
    v->key[0] = (uint32_t)size, v->key[2] = (uint32_t)n;
    uint32_t bs;
    if (!bakefs_id(path, &bs, &v->key[1])) {
        struct stat st;
        v->key[1] = stat(path, &st) == 0 ? (uint32_t)st.st_mtime : 0;
    }
    char name[80];
    snprintf(name, sizeof(name), "%s.ids", zone);
    if (!tex_cache_path(v->ids, sizeof(v->ids), name))
        v->ids[0] = 0;
    // ("PIDS", the file's three numbers, each picture's crc and what's known, and a crc of all that. Kept here from the last time, or come with the game: bakefs.c)
    const size_t whole_ = 16 + (size_t)n * 5 + 4;
    for (int from = 0; from < 2; from++) {
        long len = 0;
        uint8_t * r = NULL;
        FILE * f = !from && v->ids[0] ? fopen(v->ids, "rb") : NULL;
        if (f) {
            r = malloc(whole_);
            len = r ? (long)fread(r, 1, whole_, f) : 0;
            fclose(f);
        } else if (from)
            r = bakefs_ready_named(name, READY_IDS, &len);
        uint32_t k[4], sum;
        const bool ok = r && len == (long)whole_ && (memcpy(k, r, 16), k[0] == 0x53444950u) && !memcmp(k + 1, v->key, 12) && (memcpy(&sum, r + 16 + n * 5, 4), sum == (uint32_t)crc32(0, r + 16, (uInt)(n * 5)));
        for (int i = 0; ok && i < n; i++) {
            const uint8_t * p = r + 16 + i * 5;
            memcpy(&v->id[i].crc, p, 4);
            v->id[i].known = p[4] & 3, v->id[i].grey = p[4] >> 2 & 1;
        }
        free(r);
        if (ok)
            break;
    }
}

static int vpics_find(const VPics * v, const char * tex)
{
    for (int k = 0; k < v->n; k++)
        if (strncmp((const char *)v->table + k * 36, tex, 32) == 0)
            return k;
    return -1;
}

static int vpics_len(const VPics * v, int k)
{
    return (int)(v->at[k + 1] - v->at[k]);
}

static const uint8_t * vpics_bytes(VPics * v, int k)
{
    if (v->have == k)
        return v->bytes;
    const size_t len = (size_t)vpics_len(v, k);
    free(v->bytes);
    v->have = -1;
    v->bytes = malloc(len ? len : 1);
    if (!v->bytes || fseek(v->f, v->at[k], SEEK_SET) != 0 || fread(v->bytes, 1, len, v->f) != len)
        return NULL;
    v->have = k;
    if (!(v->id[k].known & 1)) {
        v->id[k].crc = (uint32_t)crc32(0, v->bytes, (uInt)len);
        v->id[k].known |= 1;
        v->news = true;
    }
    return v->bytes;
}

static bool vpics_grey(VPics * v, int k)
{
    if (!(v->id[k].known & 2)) {
        const uint8_t * b = vpics_bytes(v, k);
        v->id[k].grey = b && img_grey(b, vpics_len(v, k));
        v->id[k].known |= 2;
        v->news = true;
    }
    return v->id[k].grey;
}

static Tex * vpics_tex(VPics * v, int k, int flags)
{
    Tex * t = v->id[k].known & 1 ? tex_cached(v->id[k].crc, vpics_len(v, k), flags) : NULL;
    const uint8_t * b = t ? NULL : vpics_bytes(v, k);
    return t ? t : b ? tex_load_mem(b, vpics_len(v, k), flags) : NULL;
}

static Tex * vpics_worn(VPics * v, int k, int flags)
{
    Tex * t = v->id[k].known & 1 ? tex_cached(v->id[k].crc ^ TEX_WORN, vpics_len(v, k), flags) : NULL;
    const uint8_t * b = t ? NULL : vpics_bytes(v, k);
    return t ? t : b ? tex_worn(b, vpics_len(v, k), flags) : NULL;
}

static void vpics_close(VPics * v)
{
    const uint32_t n = v->key[2];
    uint8_t * r = v->news && v->ids[0] ? malloc((size_t)n * 5 + 4) : NULL;
    if (r) {
        for (uint32_t i = 0; i < n; i++) {
            memcpy(r + i * 5, &v->id[i].crc, 4);
            r[i * 5 + 4] = (uint8_t)(v->id[i].known | v->id[i].grey << 2);
        }
        const uint32_t sum = (uint32_t)crc32(0, r, (uInt)(n * 5)), k[4] = {0x53444950u, v->key[0], v->key[1], v->key[2]};
        memcpy(r + n * 5, &sum, 4);
        FILE * f = fopen(v->ids, "wb");
        bool ok = f && fwrite(k, 4, 4, f) == 4 && fwrite(r, 1, (size_t)n * 5 + 4, f) == (size_t)n * 5 + 4;
        if (f && (fclose(f) != 0 || !ok))
            remove(v->ids);
    }
    free(r);
    if (v->f)
        fclose(v->f);
    free(v->table);
    free(v->at);
    free(v->id);
    free(v->bytes);
}

// A wall of fire ends somewhere: castle's bonfire is five sheets round its stack, and two of them don't close. World Tour's flame repeats across them, so there it was cut in a straight line, top to bottom, in the
// middle of a tongue, with the crowd behind it. Out at those sides. (A torch's card is a third of the picture wide, one tongue of it with nothing either side: as it is)
static void flame_ends(V3Part * p)
{
    enum { MOST = 1024 };
    if (p->vc < 4 || p->vc > MOST || p->tc > MOST * 2)
        return;
#ifndef __vita__
    if (getenv("GHV_OLDFLAMES"))
        return;     // tests: as it was
#endif
    int * const same = malloc((size_t)p->vc * 2 * sizeof(int)), * const sheet = same ? same + p->vc : NULL;
    uint8_t * const fade = malloc((size_t)p->vc);
    if (!same || !fade) {
        free(same), free(fade);
        return;
    }
    memset(fade, 255, (size_t)p->vc);
    // (which corners are one place: where a sheet closes on itself the picture's two ends meet)
    for (int i = 0; i < p->vc; i++) {
        same[i] = i, sheet[i] = i;
        for (int j = 0; j < i; j++) {
            const float * a = p->xyz + i * 3, * b = p->xyz + j * 3;
            if (fabsf(a[0] - b[0]) < 0.002f && fabsf(a[1] - b[1]) < 0.002f && fabsf(a[2] - b[2]) < 0.002f) {
                same[i] = same[j];
                break;
            }
        }
    }
    // (and which sheet each is of)
    for (bool more = true; more;) {
        more = false;
        for (int t = 0; t < p->tc; t++) {
            int least = MOST;
            for (int k = 0; k < 3; k++)
                least = sheet[same[p->idx[t * 3 + k]]] < least ? sheet[same[p->idx[t * 3 + k]]] : least;
            for (int k = 0; k < 3; k++) {
                int * const w = &sheet[same[p->idx[t * 3 + k]]];
                more |= *w != least, *w = least;
            }
        }
    }
    int ends = 0;
    for (int t = 0; t < p->tc; t++)
        for (int k = 0; k < 3; k++) {
            const int a = p->idx[t * 3 + k], b = p->idx[t * 3 + (k + 1) % 3], sa = same[a], sb = same[b];
            const float du = fabsf(p->uv[a * 2] - p->uv[b * 2]), dv = fabsf(p->uv[a * 2 + 1] - p->uv[b * 2 + 1]);
            if (dv < 0.03f || dv < du)
                continue;               // (along it, not up it)
            int of = 0;
            for (int q = 0; q < p->tc && of < 2; q++)
                for (int e = 0; e < 3; e++) {
                    const int c = same[p->idx[q * 3 + e]], d = same[p->idx[q * 3 + (e + 1) % 3]];
                    of += (c == sa && d == sb) || (c == sb && d == sa);
                }
            if (of > 1)
                continue;
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < p->vc; i++)
                if (sheet[same[i]] == sheet[sa])
                    lo = fminf(lo, p->uv[i * 2]), hi = fmaxf(hi, p->uv[i * 2]);
            if (hi - lo < 0.5f)
                continue;
            fade[a] = fade[b] = 0, ends++;
        }
    free(same);
    if (ends)
        p->fade = fade;
    else
        free(fade);
#ifndef __vita__
    if (ends && getenv("GHV_V3LOG"))
        plat_log("venue3d: a fire of %d triangles has %d open sides", p->tc, ends);
#endif
}

// The floor the band's on. The frat house's comes painted at 12 of 255, where every other stage's is at 30 to 155: whatever lamp was on they stood on a black hole, their own reflections in it. One that dark is brought
// up to what a dark floor has, all of it alike: its boards stay what they are
static void venue_floor(Venue3D * v, const char * zone)
{
    float mid[2] = {0, 0};
    for (int r = 0; r < 4; r++)
        mid[0] += v->marks[r][0] / 4, mid[1] += v->marks[r][2] / 4;
    const float y = v->marks[1][1];
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        if (p->glow || p->live || p->piece || p->fx || p->alpha || p->flicker || p->lo[1] > y + 0.15f || p->hi[1] < y - 0.15f)
            continue;
        double area = 0, sum = 0;
        for (int t = 0; t < p->tc; t++) {
            const int c[3] = {p->idx[t * 3], p->idx[t * 3 + 1], p->idx[t * 3 + 2]};
            const float * a = p->xyz + c[0] * 3, * b = p->xyz + c[1] * 3, * d = p->xyz + c[2] * 3;
            if (fabsf(a[1] - y) > 0.15f || fabsf(b[1] - y) > 0.15f || fabsf(d[1] - y) > 0.15f)
                continue;
            // (as much of it as is near them: a big one's corners are all far off)
            const float x0 = fminf(a[0], fminf(b[0], d[0])), x1 = fmaxf(a[0], fmaxf(b[0], d[0])), z0 = fminf(a[2], fminf(b[2], d[2])), z1 = fmaxf(a[2], fmaxf(b[2], d[2]));
            if (x0 > mid[0] + 4 || x1 < mid[0] - 4 || z0 > mid[1] + 4 || z1 < mid[1] - 4)
                continue;
            const double ar = fabs((double)(b[0] - a[0]) * (d[2] - a[2]) - (double)(b[2] - a[2]) * (d[0] - a[0])) * 0.5;
            double l = 0;
            for (int k = 0; k < 3; k++)
                l += (p->light[c[k] * 3] * 0.30 + p->light[c[k] * 3 + 1] * 0.59 + p->light[c[k] * 3 + 2] * 0.11) / 3;
            area += ar, sum += ar * l;
        }
        if (area < 8 || sum / area >= 26)
            continue;
        const float was = (float)(sum / area), up = fminf(7, 62 / fmaxf(was, 1));
        for (int k = 0; k < p->vc * 3; k++)
            p->light[k] = (uint8_t)fminf(255, p->light[k] * up + 0.5f);
        plat_log("venue3d: %s: the floor they're on was painted at %.0f of 255: %.0f now", zone, was, was * up);
    }
}

bool venue3d_bonfire(const Venue3D * v, float at[3], float * wide)
{
    for (int i = 0; v && i < v->nparts; i++) {
        const V3Part * p = &v->parts[i];
        if (p->fx != 2 || p->hi[1] - p->lo[1] < 8)
            continue;                   // (a torch, a brazier)
        at[0] = (p->lo[0] + p->hi[0]) * 0.5f, at[1] = p->lo[1] + 2.2f, at[2] = (p->lo[2] + p->hi[2]) * 0.5f;
        *wide = fminf(p->hi[0] - p->lo[0], p->hi[2] - p->lo[2]);
        return true;
    }
    return false;
}

// What a bonfire lights. What's far from the band is painted as night, and a lamp can't light what's black: the walls and the ground beside castle's, eighteen metres high, showed nothing of it. Up to
// a middling glow there, in its colour, less the further off; what flares and sinks on it is a lamp like the show's own (game.c)
static void venue_fireside(Venue3D * v)
{
    float at[3], wide;
    if (!venue3d_bonfire(v, at, &wide))
        return;
#ifndef __vita__
    if (getenv("GHV_COLDFIRE"))
        return;     // tests: as it was
#endif
    static const float warm[3] = {150, 90, 38};     // (not grey: then whatever the show had on it came up too, and orange with violet over it is a grey wall)
    const float in = wide * 0.5f, out = in + 20;
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        if (p->glow || p->fx || p->flicker || p->live || p->piece || p->lo[0] > at[0] + out || p->hi[0] < at[0] - out || p->lo[2] > at[2] + out || p->hi[2] < at[2] - out)
            continue;
        for (int k = 0; k < p->vc; k++) {
            const float * q = p->xyz + k * 3, x = q[0] - at[0], y = q[1] - at[1], z = q[2] - at[2], d = sqrtf(x * x + y * y + z * z);
            const float much = d >= out ? 0 : d <= in ? 1 : (out - d) / (out - in);
            for (int c = 0; c < 3; c++)
                if (p->light[k * 3 + c] < warm[c] * much)
                    p->light[k * 3 + c] = (uint8_t)(warm[c] * much);
        }
    }
}

static void venue_bits(Venue3D * v);

Venue3D * venue3d_load(const char * zone)
{
    char path[512], vdir[512];
    long size = 0;
    // the player's own World Tour venue, converted from their disc (disc.c), before the game's own
    const char * own = disc_venue_dir();
    uint8_t * d = NULL;
    if (own) {
        snprintf(vdir, sizeof(vdir), "%s", own);
        snprintf(path, sizeof(path), "%s%s.v3d", vdir, zone);
        d = read_all(path, &size);
    }
    if (!d) {
        // the bake shipped with the game (a device that unpacked an older one has its venues in data without this)
        snprintf(vdir, sizeof(vdir), "%sdisc/venue3d/", plat_asset_dir());
        snprintf(path, sizeof(path), "%s%s.v3d", vdir, zone);
        d = read_all(path, &size);
    }
    if (!d) {
        snprintf(vdir, sizeof(vdir), "%svenue3d/", plat_asset_dir());
        snprintf(path, sizeof(path), "%s%s.v3d", vdir, zone);
        d = read_all(path, &size);
    }
    if (!d)
        return NULL;
    Venue3D * v = calloc(1, sizeof(Venue3D));
    // V3D1, or V3D2 (the disc's import with World Tour's own light in it: nothing more done to it here)
    bool ok = size >= 56 && (memcmp(d, "V3D1", 4) == 0 || memcmp(d, "V3D2", 4) == 0);
    bool final_light = size >= 4 && memcmp(d, "V3D2", 4) == 0;
    // its textures, packed beside it (<zone>.v3t); without the pack, loose in venue3d/tex as they first were
    snprintf(path, sizeof(path), "%s%s.v3t", vdir, zone);
    VPics pics;
    vpics_open(&pics, path, zone);
    const int tn = pics.n;
    // a picture of the pack loaded once, whatever number of parts use it (each loaded its own: 104 MB of a venue's
    // textures for a song, and the Vita's graphics memory ran out, 2026-12-03); venue3d_free frees each once
    // (once each way it's used, that is: over and over a wall, or once and to its edge. Kept only the first way it came, the other parts of a
    // picture used both ways loaded it again each)
    Tex ** packed = tn ? calloc((size_t)tn * 2, sizeof(Tex *)) : NULL;
    int fire_pages = 0;
    long at = 56;
    int32_t np = 0;
    const bool tool = venue_tool(zone);
    if (ok) {
        memcpy(&np, d + 4, 4);
        memcpy(v->marks, d + 8, 48);
        ok = np > 0 && np < 1024;
    }
    if (ok) {
        v->parts = calloc((size_t)np, sizeof(V3Part));
        ok = v->parts != NULL;
        v->nparts = ok ? np : 0;
    }
    const VMZone * vz = NULL;
    for (size_t z = 0; z < sizeof(vmat_zones) / sizeof(vmat_zones[0]); z++)
        if (strcmp(vmat_zones[z].zone, zone) == 0 && vmat_zones[z].n == np)
            vz = &vmat_zones[z];
#ifndef __vita__
    if (getenv("GHV_NOVMAT"))
        vz = NULL;                      // tests: every surface solid, in its picture's bare colours, as before
#endif
    // World Tour's surfaces differ thirty times in how light they are, under lights as strong: here a venue is as light as it
    // was, all together, and they stand apart by this power of that
    float mat_pow = 0.55f;
#ifndef __vita__
    if (getenv("GHV_VPOW"))
        mat_pow = (float)atof(getenv("GHV_VPOW"));
#endif
    for (int i = 0; ok && i < np; i++) {
        V3Part * p = &v->parts[i];
        if (at + 44 > size) {
            ok = false;
            break;
        }
        char tex[33] = {0};
        memcpy(tex, d + at, 32);
        p->one_sided = tex[16] == 1;
        p->glow = tex[17] == 0x0b;
        p->acols = (uint8_t)tex[18], p->arows = (uint8_t)tex[19], p->afps = (uint8_t)tex[20], p->fx = (uint8_t)tex[21];
        p->alpha = (uint8_t)tex[22];
        if (p->fx > 3 || (p->fx == 1 && (!p->acols || !p->arows || !p->afps)))
            p->fx = 0;
        p->glow |= p->fx == 2;          // (fire: added on, like the beams)
        // New York's New Year confetti: four cards of white specks on black, its own light an eighth. It has nothing to
        // say it moves, so it stood still at a neon tube's brightness: a wall of television snow over the city
        if (!p->fx && p->glow && strncmp(tex, "7ecf043b", 8) == 0)
            p->fx = 4;
        if (p->fx == 3)
            plat_log("venue3d: part %d is the jumbotron (%d triangles)", i, p->tc);
        p->frame = -1;
        if (vz && p->fx != 3 && p->fx != 4) {
            p->mat = &vz->of[i];
            // (fire stays added on: its flames' noise is its shader's, and blended they're brown cards)
            const int mode = p->mat->mode & 3;
            p->glow = mode == 1 || p->fx == 2;
            p->alpha = p->glow || mode != 2 ? 0 : p->mat->a ? p->mat->a : 1;
            // (glass, black and lit by the room: World Tour's has its surroundings mirrored in it, and without them a globe of it was a grey disc in the air. A breath of it, then)
            if (p->alpha > 40 && p->alpha < 240 && p->mat->white < 8 && (p->mat->mode & 4) && abs(p->mat->r - p->mat->b) < 20 && abs(p->mat->r - p->mat->g) < 20)
                p->alpha = (uint8_t)(p->alpha * 0.3f);
            for (size_t m = 0; m < sizeof(vmat_moves) / sizeof(vmat_moves[0]); m++)
                if (&vmat_zones[vmat_moves[m].zone] == vz && vmat_moves[m].part == i)
                    p->move = &vmat_moves[m];
            if (tool && !p->move)
                p->move = tool_move(i);
        }
        tex[16] = tex[17] = tex[18] = tex[19] = tex[20] = tex[21] = tex[22] = 0;
        int32_t c[3];
        memcpy(c, d + at + 32, 12);
        at += 44;
        p->vc = c[0];
        p->tc = c[1];
        size_t vb = (size_t)p->vc * sizeof(V3Vert), ib = (size_t)p->tc * 6;
        if (p->vc <= 0 || p->vc > 65535 || p->tc <= 0 || at + (long)(vb + ib) > size) {
            ok = false;
            break;
        }
        p->xyz = malloc((size_t)p->vc * 12);
        p->uv = malloc((size_t)p->vc * 8);
        p->light = malloc((size_t)p->vc * 3);
        p->col = malloc((size_t)p->vc * 4);
        p->idx = malloc(ib);
        if (!p->xyz || !p->uv || !p->light || !p->col || !p->idx) {
            ok = false;
            break;
        }
        // its material's colour: what's lit by the room set against the venue's own middle, what isn't as it says
        float mc[3] = {1, 1, 1};
        if (p->mat) {
            float lum = 0;
            for (int c = 0; c < 3; c++) {
                float x = (&p->mat->r)[c] / 128.0f;
                mc[c] = x * x;
                lum += mc[c] / 3;
            }
            if (p->mat->mode & 4) {
                // (nor so light that a pale picture's a blank white shape: castle's floor, a third of some shots)
                const float n = fmaxf(lum, 0.02f) / fmaxf(vz->mean, 0.02f), most = fminf(2.0f, 0.6f * 255 / fmaxf(p->mat->white, 25));
                const float to = fminf(fmaxf(powf(n, mat_pow), 0.5f), most);     // (nor left in the dark)
                for (int c = 0; c < 3; c++)
                    mc[c] *= to / fmaxf(lum, 0.02f);
            }
            p->amb = malloc((size_t)p->vc);
            if (p->amb)
                memset(p->amb, (int)fminf(255, (mc[0] + mc[1] + mc[2]) / 3 * 128), (size_t)p->vc);
        }
        const V3Vert * src = (const V3Vert *)(d + at);
        for (int k = 0; k < p->vc; k++) {
            V3Vert one;
            memcpy(&one, &src[k], sizeof(one));
            memcpy(p->xyz + k * 3, one.p, 12);
            for (int a = 0; a < 3; a++) {
                if (!k || one.p[a] < p->lo[a])
                    p->lo[a] = one.p[a];
                if (!k || one.p[a] > p->hi[a])
                    p->hi[a] = one.p[a];
            }
            memcpy(p->uv + k * 2, one.uv, 8);
            // one level (the game's own venues), or the disc's own colour after it (World Tour's baked light)
            bool rgb = one.l[1] | one.l[2] | one.l[3];
            v->disc = v->disc || rgb;
            float dim = 1;
            if (p->mat && !(p->mat->mode & 4)) {
                // (what lights itself: its own colour, without the dark the importer put over the room with the distance
                // from the band - src/disc.c, DIM_BASE and DIM_BAND)
                float d2 = 0;
                for (int a = 0; a < 3; a++) {
                    const float x = one.p[a] - (v->marks[0][a] + v->marks[1][a] + v->marks[2][a] + v->marks[3][a]) / 4;
                    d2 += x * x;
                }
                d2 /= 13.0f * 13.0f;
                dim = 0.12f + 0.22f / (1 + d2 * d2);
            }
            for (int c = 0; c < 3; c++) {
                float l = fminf((rgb ? one.l[1 + c] : one.l[0]) / dim, dim < 1 ? 255 : 1e9f) * mc[c];
                p->light[k * 3 + c] = l > 255 ? 255 : (uint8_t)l;
            }
        }
        if (p->move && p->move->kind > 1) {
            // (the box it sways in)
            const float * k = p->move->k;
            const float far = p->move->kind == 2 ? fabsf(k[2]) + fabsf(k[5]) + fabsf(k[6]) :
                              p->move->kind == 3 ? fabsf(k[7]) + fabsf(k[16]) + 0.1f :
                              fmaxf(p->hi[0] - p->lo[0], fmaxf(p->hi[1] - p->lo[1], p->hi[2] - p->lo[2]));
            for (int a = 0; a < 3; a++)
                p->lo[a] -= far, p->hi[a] += far;
            p->xyz0 = malloc((size_t)p->vc * 12);
            if (p->xyz0)
                memcpy(p->xyz0, p->xyz, (size_t)p->vc * 12);
        }
        memcpy(p->idx, d + at + vb, ib);
        for (int k = 0; k < p->tc * 3; k++)
            if (p->idx[k] >= p->vc)
                p->idx[k] = 0;
        at += (long)(vb + ib);
#ifndef __vita__
        if (getenv("GHV_V3HIDE")) {         // tests: parts lo-hi not drawn (their triangles collapsed): which part is what
            int lo = -1, hi = -1;
            if (sscanf(getenv("GHV_V3HIDE"), "%d-%d", &lo, &hi) == 2 && i >= lo && i <= hi)
                memset(p->idx, 0, ib);
        }
#endif
        // castle's stage floor: its picture is all but white (245 of 255; no other venue has a big one like it), and under the
        // doubled light the whole stage was one blank white shape, a third of the picture in some shots. Lit less, its
        // stones and the lamps' colours show
        float pale = !p->mat && strncmp(tex, "91badf69", 8) == 0 ? 0.55f : 1;     // (its material's own colour says so)
#ifndef __vita__
        if (getenv("GHV_PALE") && pale < 1)
            pale = (float)atof(getenv("GHV_PALE"));         // tests (1: as before)
#endif
        // the ballpark's lava lamps: the wax is a picture of a round blob going up them, and under the doubled light it was a flat blue (or red) with no
        // roundness left. Lit by the lamp's foot, brightest there
        const bool wax = strncmp(tex, "51bdf9c4", 8) == 0 || strncmp(tex, "51c180e4", 8) == 0;
        for (int k = 0; k < p->vc && wax; k++) {
            const float up = (p->xyz[k * 3 + 1] - p->lo[1]) / fmaxf(p->hi[1] - p->lo[1], 0.01f), l = 118 - 52 * up;
            for (int c = 0; c < 3; c++)
                p->light[k * 3 + c] = (uint8_t)l;
        }
        if (wax && p->amb)
            memset(p->amb, 40, (size_t)p->vc);
        // the fairground's cups, their floor and the pot in the middle: a black shape in the dark. Lit by the bulbs round its edge (ambient.c), warm, less the higher up
        if (vz && !strcmp(zone, "fairgrounds") && ((i >= 103 && i <= 110) || (i >= 229 && i <= 237)))
            for (int k = 0; k < p->vc; k++) {
                const float up = (p->xyz[k * 3 + 1] + 1.3f) / 5.5f, l = 118 - 62 * (up < 0 ? 0 : up > 1 ? 1 : up), warm[3] = {1.12f, 0.88f, 0.62f};
                for (int c = 0; c < 3; c++)
                    p->light[k * 3 + c] = (uint8_t)fmaxf(p->light[k * 3 + c], l * warm[c]);
            }
        // (and their glass: a black picture added on, World Tour's shine on it its shader's. A glow of the wax's colour, and a streak of light down it)
        const bool glass = strncmp(tex, "dec273cb", 8) == 0 && p->glow;
        if (glass) {
            const float mx = (p->lo[0] + p->hi[0]) / 2, mz = (p->lo[2] + p->hi[2]) / 2;
            const bool red = p->mat && p->mat->r > p->mat->b;
            for (int k = 0; k < p->vc; k++) {
                const float a = atan2f(p->xyz[k * 3] - mx, p->xyz[k * 3 + 2] - mz), s = expf(-(a + 0.7f) * (a + 0.7f) / 0.09f) + 0.5f * expf(-(a - 1.1f) * (a - 1.1f) / 0.04f);
                const float own[3] = {red ? 40 : 8, 14, red ? 12 : 46};
                for (int c = 0; c < 3; c++)
                    p->light[k * 3 + c] = (uint8_t)fminf(255, own[c] + 58 * s);
            }
            static const uint8_t white[4] = {255, 255, 255, 255};
            p->tex = tex_rgba(white, 1, 1, 0);
        }
        for (int k = 0; k < p->vc * 3 && pale < 1; k++)
            p->light[k] = (uint8_t)(p->light[k] * pale);
        if (p->fx == 4) {
            for (int j = 0; j < i && !p->tex; j++)
                if (v->parts[j].fx == 4)
                    p->tex = v->parts[j].tex;       // (one picture for the four cards; venue3d_free frees it once)
            if (!p->tex)
                p->tex = confetti_tex();
            memset(p->light, 105, (size_t)p->vc * 3);
        } else if (tex[0] && !glass) {
            int flags = TEX_MIPMAP | (c[2] || (p->move && p->move->kind == 1) ? TEX_REPEAT : 0) | TEX_COMPRESS;
            const int k = vpics_find(&pics, tex);
            if (k >= 0) {
                // World Tour's flicker cards (fx 1, its blend 4, a picture of grey squares in turn): a light
                // going on what's behind - over New York's windows, goth's and harbor's lamps. Drawn as a solid
                // self-lit card they were flat white walls (the user's New York: "panels flat white")
                if (p->fx == 1 && vpics_grey(&pics, k)) {
#ifndef __vita__
                    if (!getenv("GHV_NOFLICKERADD"))
#endif
                        p->flicker = p->glow = true;
                }
                Tex ** kept = packed ? &packed[k * 2 + (flags & TEX_REPEAT ? 1 : 0)] : NULL;
                if (kept && *kept) {
                    p->tex = *kept;
                    p->arows = p->fx == 2 ? (uint8_t)fire_pages : p->arows;
                } else {
#ifndef __vita__
                    const bool fire = p->fx == 2 && !getenv("GHV_OLDFIRE");     // (tests: the sheet alone, added on, as before)
#else
                    const bool fire = p->fx == 2;
#endif
                    const uint8_t * sheet = fire ? vpics_bytes(&pics, k) : NULL;
                    if (sheet)
                        p->tex = tex_flame(sheet, vpics_len(&pics, k), flags, &fire_pages);
                    if (p->tex)     // (a fire's pages)
                        p->arows = (uint8_t)fire_pages;
                    else
                        p->tex = !strncmp(tex, "91badf69", 8) ? vpics_worn(&pics, k, flags) : vpics_tex(&pics, k, flags);        // (castle's floor)
                    if (kept)
                        *kept = p->tex;
                }
            }
            if (!p->tex && !tn) {
                snprintf(path, sizeof(path), "%svenue3d/tex/%s.png", plat_asset_dir(), tex);
                p->tex = tex_load(path, flags);
            }
        }
        if (!strncmp(tex, "1649639f", 8))
            // (the signs in the crowd, YOU ROCK on the side the band sees: half the light their bearers have on that one, and next to none on the other, black boards over a crowd that's lit. And the
            // other one's bare cardboard, a corner of it, not the writing again from behind)
            for (int k = 0; k < p->vc; k++) {
                uint8_t * l = p->light + k * 3;
                const bool back = l[0] + l[1] + l[2] < 60;
                for (int c = 0; c < 3; c++) {
                    const int x = back ? 96 : l[c] * 17 / 10;
                    l[c] = (uint8_t)(x > 170 ? 170 : x);
                }
                if (back)
                    p->uv[k * 2] = (p->uv[k * 2] > 0.5f ? 0.5f : 0) + 0.012f, p->uv[k * 2 + 1] = (p->uv[k * 2 + 1] > 0.5f ? 0.5f : 0) + 0.012f;
            }
        if (!p->tex)
            plat_log("venue3d: %s part %d has no texture (%.32s)", zone, (int)(p - v->parts), tex);
#ifndef __vita__
        else if (getenv("GHV_V3LOG"))
        {
            long ls[3] = {0, 0, 0};
            for (int k = 0; k < p->vc; k++)
                for (int c = 0; c < 3; c++)
                    ls[c] += p->light[k * 3 + c];
            int nv = p->vc ? p->vc : 1;
            plat_log("venue3d: %s part %d %.32s, %d tris, glow %d alpha %d fx %d move %d, light %ld %ld %ld, %.1f %.1f %.1f to %.1f %.1f %.1f", zone, (int)(p - v->parts), tex,
                     p->tc, p->glow, p->alpha, p->fx, p->move ? p->move->kind : 0, ls[0] / nv, ls[1] / nv, ls[2] / nv, p->lo[0], p->lo[1], p->lo[2], p->hi[0], p->hi[1], p->hi[2]);
        }
#endif
    }
    free(d);
    vpics_close(&pics);
    free(packed);
    if (!ok) {
        plat_log("venue3d: %s is damaged", zone);
        venue3d_free(v);
        return NULL;
    }
    if (tool)
        tool_stage(v);
    v->tint[0] = -1;
    if (final_light)
        v->disc = true;
    else if (v->disc) {
        // World Tour's stages are lit and the rest of the place is night: what's further from the band takes less of the
        // rig (the disc's baked light is the place as if every lamp were on)
        float mid[3] = {0, 1.4f, 0};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c += 2)
                mid[c] += v->marks[r][c] / 4;
        for (int i = 0; i < v->nparts; i++) {
            V3Part * p = &v->parts[i];
            for (int k = 0; k < p->vc; k++) {
                const float * q = p->xyz + k * 3;
                float dx = q[0] - mid[0], dy = q[1] - mid[1], dz = q[2] - mid[2], d2 = (dx * dx + dy * dy + dz * dz) / (13.0f * 13.0f);
                float f = 0.28f + 0.72f / (1 + d2 * d2);
                for (int c = 0; c < 3; c++)
                    p->light[k * 3 + c] = (uint8_t)(p->light[k * 3 + c] * f + 0.5f);
            }
        }
    }
    venue_floor(v, zone);
    venue_fireside(v);
    // World Tour's flipbook pieces (fx 1: screens, neon signs, the menu set's Guitar Hero World Tour logo) light
    // themselves: lit by the room's baked light they came out dark and tinted (the logo over the main menu a faded
    // blue-grey: the user)
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        if (p->fx == 1 && !p->flicker)
            for (int k = 0; k < p->vc * 3; k++)
                p->light[k] = p->light[k] < 176 ? 176 : p->light[k];
    }
    venue_enliven(v, zone, np);
#ifndef __vita__
    venue_shade(v, zone);
#endif
    for (int i = 0; i < v->nparts; i++)
        if (v->parts[i].fx == 2)
            flame_ends(&v->parts[i]);
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        // (cut at an alpha it's told to have none of: World Tour never draws it, and here it was solid. Once it's been matched with its shading, which is for all of it)
        if (p->mat && !p->mat->a && p->mat->ref && !(p->mat->mode & 3))
            p->tc = 0;
#ifndef __vita__
        if (getenv("GHV_V3DROP") && atoi(getenv("GHV_V3DROP")) == i)
            p->tc = 0;                  // tests: without this one (by its place in the file, as GHV_V3LOG has them)
#endif
    }
#ifndef __vita__
    if (!getenv("GHV_NOMERGE"))
#endif
        venue_merge(v);
    {
        const double t0 = gfx_real_us();
        venue_bits(v);
        plat_log("venue3d: %d small things standing by themselves, of %d pieces (%.1f ms)", v->nthings, v->nbits, (gfx_real_us() - t0) / 1000);
    }
    venue_near(v);                  // (the parts as they'll be drawn)
    return v;
}

#ifndef __vita__
// ---- how open each place is to the room's light (tools/venue_shade.sh). Not on the Vita: a fifth more vertices
// World Tour's own light maps are its art and aren't here. This is worked out from the venue's shape alone, by casting rays from
// each vertex: how much of what's over it is near something else. The dark under the amps and in the corners, where a stage
// stands on its floor. Kept a nibble a vertex in assets/venue_shade/<zone>.vsh

// The cut's decisions have to come out the same everywhere: the kept .vsh records how many vertices the cut made, and
// venue_shade only takes the file if the count is the same one. This file is built -O3 -ffast-math (the band's CPU skinning
// wants it), and fast-math's reassociation turns an edge at the split limit one way on one compiler and the other on another:
// the release's smoke test failed 17 venues out of 17 on CI that passed here. So the deciding functions say so themselves.
#if defined(__GNUC__)
#pragma GCC push_options
#pragma GCC optimize ("O2", "-fno-fast-math", "-ffp-contract=off")
#define GHV_SHADE_STABLE 1
#endif

// A floor or a wall made of two triangles can't be darker anywhere than at its corners: near the stage no edge is left longer
// than this, and about the band's own feet than half of it (an amp's shadow is that wide). An edge is cut in two by its ends
// alone, so whatever shares it is cut the same and nothing opens between them
#define SPLIT_EDGE 1.5f
#define SPLIT_NEAR 0.7f

static bool split_long(const float * a, const float * b, const float mid[3])
{
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float x = (a[0] + b[0]) * 0.5f - mid[0], y = (a[1] + b[1]) * 0.5f - mid[1], z = (a[2] + b[2]) * 0.5f - mid[2];
    const bool near = x > -5.5f && x < 5.5f && y > -1.2f && y < 1.2f && z > -5 && z < 5;
    const float most = near ? SPLIT_NEAR : SPLIT_EDGE;
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > most * most && x > -9 && x < 9 && y > -2.5f && y < 5 && z > -9 && z < 10;
}

static void part_split(V3Part * p, const float mid[3])
{
    for (int round = 0; round < 7; round++) {
        int cuts = 0;
        for (int t = 0; t < p->tc; t++)
            for (int e = 0; e < 3; e++)
                cuts += split_long(p->xyz + p->idx[t * 3 + e] * 3, p->xyz + p->idx[t * 3 + (e + 1) % 3] * 3, mid);
        if (!cuts || p->vc + cuts > 60000)
            return;
        // (every cut makes a triangle more; an edge two of the part's triangles share is cut once)
        int size = 64;
        while (size < cuts * 3)
            size *= 2;
        uint32_t * key = calloc((size_t)size, 4);
        uint16_t * val = malloc((size_t)size * 2), * idx = malloc((size_t)(p->tc + cuts) * 6);
        float * xyz = realloc(p->xyz, (size_t)(p->vc + cuts) * 12);
        p->xyz = xyz ? xyz : p->xyz;
        float * uv = realloc(p->uv, (size_t)(p->vc + cuts) * 8);
        p->uv = uv ? uv : p->uv;
        uint8_t * light = realloc(p->light, (size_t)(p->vc + cuts) * 3), * amb = p->amb ? realloc(p->amb, (size_t)(p->vc + cuts)) : NULL;
        p->light = light ? light : p->light;
        p->amb = amb ? amb : p->amb;
        uint32_t * col = realloc(p->col, (size_t)(p->vc + cuts) * 4);
        p->col = col ? col : p->col;
        if (!key || !val || !idx || !xyz || !uv || !light || !col || (p->amb && !amb)) {
            free(key);
            free(val);
            free(idx);
            return;
        }
        int nt = 0;
        for (int t = 0; t < p->tc; t++) {
            const uint16_t v[3] = {p->idx[t * 3], p->idx[t * 3 + 1], p->idx[t * 3 + 2]};
            int m[3], n = 0;
            for (int e = 0; e < 3; e++) {
                const int a = v[e], b = v[(e + 1) % 3];
                m[e] = -1;
                if (a == b || !split_long(xyz + a * 3, xyz + b * 3, mid))
                    continue;
                const uint32_t k = ((uint32_t)(a < b ? a : b) << 16 | (uint32_t)(a < b ? b : a)) + 1;
                uint32_t h = (k * 2654435761u) & (uint32_t)(size - 1);
                while (key[h] && key[h] != k)
                    h = (h + 1) & (uint32_t)(size - 1);
                if (!key[h]) {
                    const int c = p->vc++;
                    key[h] = k, val[h] = (uint16_t)c;
                    for (int q = 0; q < 3; q++) {
                        xyz[c * 3 + q] = (xyz[a * 3 + q] + xyz[b * 3 + q]) * 0.5f;
                        light[c * 3 + q] = (uint8_t)((light[a * 3 + q] + light[b * 3 + q] + 1) / 2);
                    }
                    uv[c * 2] = (uv[a * 2] + uv[b * 2]) * 0.5f, uv[c * 2 + 1] = (uv[a * 2 + 1] + uv[b * 2 + 1]) * 0.5f;
                    col[c] = col[a];
                    if (amb)
                        amb[c] = (uint8_t)((amb[a] + amb[b] + 1) / 2);
                }
                m[e] = val[h];
                n++;
            }
#define TRI(x, y, z) (idx[nt * 3] = (uint16_t)(x), idx[nt * 3 + 1] = (uint16_t)(y), idx[nt * 3 + 2] = (uint16_t)(z), nt++)
            if (n == 0)
                TRI(v[0], v[1], v[2]);
            else if (n == 3) {
                TRI(v[0], m[0], m[2]);
                TRI(m[0], v[1], m[1]);
                TRI(m[2], m[1], v[2]);
                TRI(m[0], m[1], m[2]);
            } else {
                // turned so that the first edge is cut and, with two, the second too
                int e = n == 1 ? (m[0] >= 0 ? 0 : m[1] >= 0 ? 1 : 2) : (m[0] < 0 ? 1 : m[1] < 0 ? 2 : 0);
                const int a = v[e], b = v[(e + 1) % 3], c = v[(e + 2) % 3], ab = m[e], bc = m[(e + 1) % 3];
                TRI(ab, b, n == 1 ? c : bc);
                if (n == 1)
                    TRI(a, ab, c);
                else {
                    TRI(a, ab, bc);
                    TRI(a, bc, c);
                }
            }
#undef TRI
        }
        free(key);
        free(val);
        free(p->idx);
        p->idx = idx;
        p->tc = nt;
    }
}

static bool part_shaded(const V3Part * p)
{
    return p->mat && !p->glow && !p->alpha && !p->fx && !p->move && !p->live;
}

static float venue3d_hit(const Venue3D * v, const float from[3], const float to[3], float near, bool any);

// tools/venue_shade.sh: the shading worked out and written down (a minute a venue)
static void venue_shade_bake(Venue3D * v, const char * zone, const char * dir, const float mid[3])
{
    enum { RAYS = 64 };
    const float FAR = 2.4f;
    long total = 0;
    for (int i = 0; i < v->nparts; i++)
        total += v->parts[i].vc;
    uint8_t * out = malloc((size_t)total);
    float dirs[RAYS][3];
    for (int r = 0; r < RAYS; r++) {        // (over the pole, as many as the light that comes from there)
        const float u = (r + 0.5f) / RAYS, a = r * 2.3999632f, s = sqrtf(u);
        dirs[r][0] = s * cosf(a), dirs[r][1] = s * sinf(a), dirs[r][2] = sqrtf(1 - u);
    }
    // which way a one-sided face looks by its winding: the floor about the band looks up
    double up = 0;
    for (int i = 0; i < v->nparts; i++)
        for (int t = 0; t < v->parts[i].tc && v->parts[i].one_sided; t++) {
            const V3Part * p = &v->parts[i];
            const float * a = p->xyz + p->idx[t * 3] * 3, * b = p->xyz + p->idx[t * 3 + 1] * 3, * c = p->xyz + p->idx[t * 3 + 2] * 3;
            const float ny = (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]);
            if (fabsf(a[1] - mid[1]) < 0.4f && fabsf(a[0] - mid[0]) < 8 && fabsf(a[2] - mid[2]) < 6)
                up += ny;
        }
    const float face = up < 0 ? -1 : 1;
    long at = 0, done = 0;
    for (int i = 0; i < v->nparts; i++) {
        const V3Part * p = &v->parts[i];
        float (*nrm)[3] = calloc((size_t)p->vc, 12);
        for (int t = 0; t < p->tc; t++) {
            const float * a = p->xyz + p->idx[t * 3] * 3, * b = p->xyz + p->idx[t * 3 + 1] * 3, * c = p->xyz + p->idx[t * 3 + 2] * 3;
            const float e[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, f[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float n[3] = {e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
            for (int k = 0; k < 3; k++)
                for (int q = 0; q < 3; q++)
                    nrm[p->idx[t * 3 + k]][q] += n[q] * face;
        }
        for (int k = 0; k < p->vc; k++, at++) {
            const float * P = p->xyz + k * 3;
            float * n = nrm[k], l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            out[at] = 15;
            if (!part_shaded(p) || l < 1e-9f || fabsf(P[0] - mid[0]) > 14 || P[2] - mid[2] < -14 || P[2] - mid[2] > 16 || P[1] - mid[1] > 8)
                continue;
            for (int q = 0; q < 3; q++)
                n[q] /= l;
            const float h[3] = {fabsf(n[1]) < 0.9f ? 0 : 1, fabsf(n[1]) < 0.9f ? 1 : 0, 0};
            float t1[3] = {h[1] * n[2] - h[2] * n[1], h[2] * n[0] - h[0] * n[2], h[0] * n[1] - h[1] * n[0]};
            l = sqrtf(t1[0] * t1[0] + t1[1] * t1[1] + t1[2] * t1[2]);
            for (int q = 0; q < 3; q++)
                t1[q] /= l;
            const float t2[3] = {n[1] * t1[2] - n[2] * t1[1], n[2] * t1[0] - n[0] * t1[2], n[0] * t1[1] - n[1] * t1[0]};
            float best = 0;
            for (int side = 0; side < (p->one_sided ? 1 : 2); side++) {
                const float sg = side ? -1 : 1;
                float open = 0;
                for (int r = 0; r < RAYS; r++) {
                    float from[3], to[3];
                    for (int q = 0; q < 3; q++) {
                        const float w = t1[q] * dirs[r][0] + t2[q] * dirs[r][1] + n[q] * sg * dirs[r][2];
                        from[q] = P[q] + n[q] * sg * 0.03f;
                        to[q] = from[q] + w * FAR / 0.9f;       // (it looks along nine tenths of the way)
                    }
                    const float k1 = venue3d_hit(v, from, to, 0.004f, false);
                    open += k1 >= 0.9f ? 1 : k1 / 0.9f;
                }
                best = fmaxf(best, open / RAYS);
            }
            out[at] = (uint8_t)(best * 15 + 0.5f);
            done++;
        }
        free(nrm);
    }
    char path[600];
    snprintf(path, sizeof(path), "%s/%s.vsh", dir, zone);
    FILE * f = fopen(path, "wb");
    if (f) {
        const int32_t n = (int32_t)total;
        fwrite("VSH1", 4, 1, f);
        fwrite(&n, 4, 1, f);
        for (long k = 0; k < total; k += 2) {
            const uint8_t b = (uint8_t)(out[k] | (k + 1 < total ? out[k + 1] : 15) << 4);
            fwrite(&b, 1, 1, f);
        }
        fclose(f);
    }
    fprintf(stderr, "shade: %s, %ld vertices, %ld worked out, one-sided faces look %s\n", zone, total, done, face < 0 ? "back" : "forward");
    free(out);
}

static int shade_fits = -1;     // the last venue's: 1 on, 0 its file isn't for these pieces of it, -1 it has none

static void venue_shade(Venue3D * v, const char * zone)
{
    shade_fits = -1;
    float mid[3] = {0, 0, 0};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++)
            mid[c] += v->marks[r][c] / 4;
    if (getenv("GHV_NOSHADE"))
        return;                         // tests: as it was
    char path[600];
    long size = 0;
    snprintf(path, sizeof(path), "%svenue_shade/%s.vsh", plat_asset_dir(), zone);
    if (getenv("GHV_SHADEDIR"))
        snprintf(path, sizeof(path), "%s/%s.vsh", getenv("GHV_SHADEDIR"), zone);
    plat_wait_asset(path);              // (the browser: it comes with the venue; a page from before doesn't know it, and doesn't wait)
    uint8_t * d = read_all(path, &size);
    if (!d && !getenv("GHV_SHADEBAKE"))
        return;                         // (a venue of another game: as it is, not cut up for nothing)
    long was = 0, now = 0, verts = 0;
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        was += p->tc;
        if (part_shaded(p))
            part_split(p, mid);
        now += p->tc, verts += p->vc;
    }
    if (getenv("GHV_SHADEBAKE"))
        venue_shade_bake(v, zone, getenv("GHV_SHADEBAKE"), mid);
    int32_t n = 0;
    if (d && size >= 8)
        memcpy(&n, d + 4, 4);
    const bool ok = d && size >= 8 + (n + 1) / 2 && memcmp(d, "VSH1", 4) == 0 && n == verts;
    plat_log("venue3d: %ld triangles cut into %ld, shading %s", was, now, ok ? "on" : "none");
    shade_fits = ok;
    long at = 0;
    for (int i = 0; ok && i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        for (int k = 0; k < p->vc; k++, at++) {
            const int o = d[8 + at / 2] >> (at & 1 ? 4 : 0) & 15;
            if (o == 15)
                continue;
            // (open: as it was. A corner takes a third of it, under an amp two thirds)
            const float x = o / 15.0f, to = 0.1f + 0.9f * x * (1.5f - 0.5f * x);
            for (int c = 0; c < 3; c++)
                p->light[k * 3 + c] = (uint8_t)(p->light[k * 3 + c] * to);
            if (p->amb)
                p->amb[k] = (uint8_t)(p->amb[k] * to);
        }
    }
    free(d);
}

// tests (GHV_SHADECHECK, test/smoke.sh): every venue there's a shading for, loaded one after another: does it still fit? It has to be worked out again whenever a venue's
// pieces change (tools/venue_shade.sh); on 24 December they did, and eight of the seventeen went without it till the next day, the log the only one to know
void venue_shade_check(void)
{
    char dir[600];
    snprintf(dir, sizeof(dir), "%svenue_shade", plat_asset_dir());
    DIR * d = opendir(dir);
    int n = 0, fit = 0;
    for (struct dirent * e; d && (e = readdir(d));) {
        const size_t len = strlen(e->d_name);
        if (len < 5 || len > 40 || strcmp(e->d_name + len - 4, ".vsh"))
            continue;
        char zone[48];
        snprintf(zone, sizeof(zone), "%.*s", (int)(len - 4), e->d_name);
        Venue3D * v = venue3d_load(zone);
        if (!v)
            continue;                   // (a copy without the venues)
        venue3d_free(v);
        n++, fit += shade_fits == 1;
        if (shade_fits != 1)
            printf("venues: %s's shading isn't for the venue as it is now: tools/venue_shade.sh\n", zone);
    }
    if (d)
        closedir(d);
    printf("venues: shading fits %d of %d\n", fit, n);
}
#if defined(__GNUC__)
#pragma GCC pop_options
#endif
#endif

// The solid parts that share a picture and its sides, near one another, joined into one: World Tour's venues come in a
// hundred or more pieces, each its own draw, and on the Vita each draw is its own setup. What's seen through, what
// glows and what moves (flipbooks, fire, the jumbotron) stays apart, in its own order. Kept to a 12-unit box, so a
// close shot still leaves out what's off the screen.
static void venue_merge(Venue3D * v)
{
    // (small pieces, up to 400 triangles joined, over a 60-unit box: next to nothing to draw off the screen, and each was a
    // whole draw. A wider box for all of them drew up to a third more triangles for the same)
    float side = 12.0f, wide = 60.0f;
    int few = 400;
#ifndef __vita__
    if (getenv("GHV_MERGEBOX"))         // tests: the box's side, and the wider one for joined parts of few triangles
        sscanf(getenv("GHV_MERGEBOX"), "%f,%f,%d", &side, &wide, &few);
#endif
    int before = v->nparts, out = 0;
    bool * used = calloc((size_t)v->nparts, sizeof(bool));
    V3Part * np = calloc((size_t)v->nparts, sizeof(V3Part));
    if (!used || !np) {
        free(used);
        free(np);
        return;
    }
    for (int i = 0; i < v->nparts; i++) {
        if (used[i])
            continue;
        used[i] = true;
        V3Part * a = &v->parts[i];
        bool solo = a->fx || a->glow || a->alpha || a->move || a->piece;
        int grp[1024], ng = 0, vc = a->vc, tc = a->tc;
        bool cars = false;
        float lo[3], hi[3];
        memcpy(lo, a->lo, 12);
        memcpy(hi, a->hi, 12);
        grp[ng++] = i;
        for (int j = i + 1; !solo && j < v->nparts; j++) {
            V3Part * b = &v->parts[j];
            if (used[j] || b->fx || b->glow || b->alpha || b->move || b->piece || b->tex != a->tex || b->one_sided != a->one_sided || vc + b->vc > 65535 ||
                !a->mat != !b->mat || (a->mat && a->mat->ref != b->mat->ref) || !a->amb != !b->amb)
                continue;
            // (what moves only with what moves as it does, or the wheel's cars one with another)
            if (a->live != b->live && !(a->live && b->live && v->live[a->live - 1].kind == LIVE_CAR && v->live[b->live - 1].kind == LIVE_CAR))
                continue;
            cars |= a->live != b->live;
            float l2[3], h2[3];
            bool near = true;
            float box = tc + b->tc <= few || a->live ? wide : side;
            for (int c = 0; c < 3; c++) {
                l2[c] = fminf(lo[c], b->lo[c]), h2[c] = fmaxf(hi[c], b->hi[c]);
                near = near && h2[c] - l2[c] <= fmaxf(box, fmaxf(hi[c] - lo[c], b->hi[c] - b->lo[c]));
            }
            if (!near)
                continue;
            used[j] = true;
            grp[ng++] = j;
            vc += b->vc;
            tc += b->tc;
            memcpy(lo, l2, 12);
            memcpy(hi, h2, 12);
        }
        if (ng == 1) {
            np[out++] = *a;
            continue;
        }
        V3Part m = *a;
        m.vc = vc;
        m.tc = tc;
        m.xyz = malloc((size_t)vc * 12);
        m.uv = malloc((size_t)vc * 8);
        m.light = malloc((size_t)vc * 3);
        m.col = malloc((size_t)vc * 4);
        m.idx = malloc((size_t)tc * 6);
        m.amb = a->amb ? malloc((size_t)vc) : NULL;
        m.piece = cars ? malloc((size_t)vc) : NULL;
        m.xyz0 = cars ? malloc((size_t)vc * 12) : NULL;
        if (!m.xyz || !m.uv || !m.light || !m.col || !m.idx || (cars && (!m.piece || !m.xyz0))) {
            free(m.piece);
            free(m.xyz0);
            free(m.amb);
            free(m.xyz);
            free(m.uv);
            free(m.light);
            free(m.col);
            free(m.idx);
            for (int g = 0; g < ng; g++)        // (no memory to join them: as they were)
                np[out++] = v->parts[grp[g]];
            continue;
        }
        memcpy(m.lo, lo, 12);
        memcpy(m.hi, hi, 12);
        int vo = 0, to = 0;
        for (int g = 0; g < ng; g++) {
            V3Part * b = &v->parts[grp[g]];
            memcpy(m.xyz + vo * 3, b->xyz, (size_t)b->vc * 12);
            if (cars) {
                memcpy(m.xyz0 + vo * 3, b->xyz, (size_t)b->vc * 12);
                memset(m.piece + vo, b->live, (size_t)b->vc);
            }
            memcpy(m.uv + vo * 2, b->uv, (size_t)b->vc * 8);
            memcpy(m.light + vo * 3, b->light, (size_t)b->vc * 3);
            memcpy(m.col + vo, b->col, (size_t)b->vc * 4);
            if (m.amb && b->amb)
                memcpy(m.amb + vo, b->amb, (size_t)b->vc);
            else if (m.amb)
                memset(m.amb + vo, 128, (size_t)b->vc);
            free(b->amb);
            for (int k = 0; k < b->tc * 3; k++)
                m.idx[to * 3 + k] = (uint16_t)(b->idx[k] + vo);
            vo += b->vc;
            to += b->tc;
            free(b->xyz);
            free(b->uv);
            free(b->light);
            free(b->col);
            free(b->idx);
        }
        np[out++] = m;
    }
    free(v->parts);
    free(used);
    v->parts = np;
    v->nparts = out;
    plat_log("venue3d: %d parts drawn as %d", before, out);
}

bool venue3d_disc(const Venue3D * v)
{
    return v && v->disc;
}

const float * venue3d_mark(const Venue3D * v, int role)
{
    return v->marks[role & 3];
}

// What's round a member's mark: corners of the walls, the boards and the amps, taken by how much of what they see each is (its size, how near, how
// square on). Chosen once, as the venue's loaded; their colours then say how much light there is where the member stands, and of what colour
static void venue_near(Venue3D * v)
{
    float all[4] = {0, 0, 0, 0}, step[4], at[4], run[4] = {0, 0, 0, 0};
    uint32_t rs = 77;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < v->nparts; i++) {
            const V3Part * p = &v->parts[i];
            if (p->glow || p->fx || p->alpha || !p->tex || p->vc > 65535)
                continue;
            for (int t = i & 1; t < p->tc; t += 2) {        // (every other triangle)
                const uint16_t * id = p->idx + t * 3;
                const float * a = p->xyz + id[0] * 3, * b = p->xyz + id[1] * 3, * c = p->xyz + id[2] * 3;
                const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};      // (as long as twice its size)
                for (int r = 0; r < 4; r++) {
                    const float d[3] = {v->marks[r][0] - a[0], v->marks[r][1] + 1.2f - a[1], v->marks[r][2] - a[2]}, dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                    if (dd > 81 || dd < 0.04f)
                        continue;
                    // (no one triangle more than a tenth of a metre from them is: the boards at their feet would be all there was)
                    const float see = fabsf(n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) / sqrtf(dd) / (dd + 2);
                    if (!pass)
                        all[r] += see;
                    else
                        for (run[r] += see; run[r] > at[r] && v->nnear[r] < NEAR_N; at[r] += step[r])
                            v->near[r][v->nnear[r]].part = (uint16_t)i, v->near[r][v->nnear[r]++].corner = id[(rs = rs * 1103515245u + 12345u) >> 16 & 1 ? 1 : 0];
                }
            }
        }
        for (int r = 0; r < 4; r++)
            step[r] = all[r] / NEAR_N, at[r] = step[r] * 0.5f;
    }
}

// the venue through a camera: cam->pos is where the stage's origin (the floor under the drummer) is from what the
// camera looks at. Writes the depth: the band drawn after it stands in it
// whether a box (the part's own axes) is wholly outside the picture through mv: every corner past the same edge, or
// every one behind the lens. Any doubt: it's drawn
static bool off_screen(const float mv[16], const float lo[3], const float hi[3])
{
    // (from the box's middle, the corner nearest each edge is its half sizes' shares away: no need of the eight of them. Three hundred
    // of these a frame)
    const float c[3] = {(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
    const float e[3] = {fabsf(hi[0] - lo[0]) * 0.5f, fabsf(hi[1] - lo[1]) * 0.5f, fabsf(hi[2] - lo[2]) * 0.5f};
    const float W = mv[3] * c[0] + mv[7] * c[1] + mv[11] * c[2] + mv[15], w = fabsf(mv[3]) * e[0] + fabsf(mv[7]) * e[1] + fabsf(mv[11]) * e[2];
    if (W + w <= 0.001f)
        return true;                    // (all of it behind the lens)
    if (W - w <= 0.001f)
        return false;                   // (some of it: drawn)
    const float ox = 40 + gfx_over_x(), oy = 40 + gfx_over_y();
    const float edge[4] = {ox, SCREEN_W + ox, oy, SCREEN_H + oy};
    for (int k = 0; k < 4; k++) {
        // past the left: x + 40 w < 0 at every corner; past the right: (960 + 40) w - x < 0; up and down the same
        const int r = k >> 1;
        const float s = k & 1 ? -1 : 1, a0 = s * mv[r] + edge[k] * mv[3], a1 = s * mv[4 + r] + edge[k] * mv[7], a2 = s * mv[8 + r] + edge[k] * mv[11];
        if (a0 * c[0] + a1 * c[1] + a2 * c[2] + s * mv[12 + r] + edge[k] * mv[15] + fabsf(a0) * e[0] + fabsf(a1) * e[1] + fabsf(a2) * e[2] < 0)
            return true;
    }
    return false;
}

// World Tour's ambient light on the venue (its lightshow's), added to every vertex's own light
static float venue_amb[3];
static int venue_glow_full = 1;
static int flicker_k = 90;           // a flicker card's light, of 256 (GHV_FLICKERK)
static float beam_k = 0.31f;   // the light beams' strength (GHV_BEAMK; 0.16 hardly showed WT's coloured cones, 0.35 slabs
                               // again; 0.26 "too weak and not enough" - the user)
static double venue_t;          // the song's time, for the venue's flipbooks and fires

void venue3d_time(double t)
{
    venue_t = t;
}

// the jumbotron's live picture (NULL: the screen's own)
static Tex * venue_feed;

void venue3d_feed(Tex * t)
{
    venue_feed = t;
}

bool venue3d_has_feed(const Venue3D * v)
{
    for (int i = 0; v && i < v->nparts; i++)
        if (v->parts[i].fx == 3)
            return true;
    return false;
}

bool venue3d_feed_seen(const Venue3D * v, const Band3DDraw * cam)
{
    float right[3], up[3], back[3], eye[3];
    band3d_cam_axes(cam, right, up, back);
    const float D = cam->cam_dist > 0.5f ? cam->cam_dist : 0.5f, k = cam->ppm * D;
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] + back[c] * D;
    // (a tenth of the picture to spare all round: it leans, and it drifts between this and the drawing)
    const float mx = SCREEN_W * 1.1f + gfx_over_x(), my = SCREEN_H * 1.1f + gfx_over_y(), lx = -SCREEN_W * 0.1f - gfx_over_x(), ly = -SCREEN_H * 0.1f - gfx_over_y();
    for (int i = 0; v && i < v->nparts; i++) {
        const V3Part * p = &v->parts[i];
        if (p->fx != 3)
            continue;
        int out[4] = {0, 0, 0, 0}, behind = 0;
        for (int c = 0; c < 8; c++) {
            const float d[3] = {(c & 1 ? p->hi[0] : p->lo[0]) - eye[0], (c & 2 ? p->hi[1] : p->lo[1]) - eye[1], (c & 4 ? p->hi[2] : p->lo[2]) - eye[2]};
            const float far_ = -(d[0] * back[0] + d[1] * back[1] + d[2] * back[2]);
            if (far_ < 0.05f) {
                behind++;
                continue;
            }
            const float px = k / far_, X = cam->cx + (d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) * px, Y = cam->cy - (d[0] * up[0] + d[1] * up[1] + d[2] * up[2]) * px;
            out[0] += X < lx, out[1] += X > mx, out[2] += Y < ly, out[3] += Y > my;
        }
        if (behind == 8)
            continue;
        if (behind || (out[0] < 8 && out[1] < 8 && out[2] < 8 && out[3] < 8))
            return true;
    }
    return false;
}

// World Tour's own movements, as its vertex programs work them out (Wibble: a picture running, swinging or turning; Wibble_Pos:
// a cloth's free end swaying; Wibble_Pos_Advanced: a banner, two waves along it from where it's held). True: its places moved
static bool venue_sway(const Venue3D * v, V3Part * p, const float right[3], const float up[3])
{
    if (p->piece && p->xyz0) {
        // the wheel's cars: each corner with its own
        for (int i = 0; i < p->vc; i++) {
            const float * M = v->live[p->piece[i] - 1].M, * a = p->xyz0 + i * 3;
            for (int r = 0; r < 3; r++)
                p->xyz[i * 3 + r] = M[r * 4] * a[0] + M[r * 4 + 1] * a[1] + M[r * 4 + 2] * a[2] + M[r * 4 + 3];
        }
        return true;
    }
    if (!p->move || p->move->kind < 2 || !p->xyz0)
        return false;
    if (p->move->kind == 4) {
        // cards (a lamp's flare, a sign): each turned about its middle to face the lens, its own up the picture's
        for (int q = 0; q + 3 < p->vc; q += 4) {
            const float * a = p->xyz0 + q * 3;
            float m[3], w[3], lo = 1e9f;
            int low = 0, high = 0;
            for (int c = 0; c < 3; c++)
                m[c] = (a[c] + a[3 + c] + a[6 + c] + a[9 + c]) * 0.25f;
            for (int i = 0; i < 4; i++) {
                low = a[i * 3 + 1] < a[low * 3 + 1] ? i : low, high = a[i * 3 + 1] > a[high * 3 + 1] ? i : high;
                lo = fminf(lo, a[i * 3 + 1]);
            }
            // (across it on the floor: from its first corner to the one farthest off along the ground)
            float best = 0;
            w[0] = 1, w[1] = 0, w[2] = 0;
            for (int i = 0; i < 4; i++)
                for (int j = i + 1; j < 4; j++) {
                    const float x = a[j * 3] - a[i * 3], z = a[j * 3 + 2] - a[i * 3 + 2], l = x * x + z * z;
                    if (l > best && fabsf(a[j * 3 + 1] - a[i * 3 + 1]) < 0.3f * (a[high * 3 + 1] - lo) + 0.01f)
                        best = l, w[0] = x, w[2] = z;
                }
            const float l = sqrtf(w[0] * w[0] + w[2] * w[2]);
            if (l < 1e-5f)
                continue;
            w[0] /= l, w[2] /= l;
            // (which way round its picture is stays as the card has it: across goes to the side it was on)
            const float s = w[0] * right[0] + w[2] * right[2] < 0 ? -1 : 1;
            for (int i = 0; i < 4; i++) {
                const float * b = a + i * 3;
                const float x = ((b[0] - m[0]) * w[0] + (b[2] - m[2]) * w[2]) * s, y = b[1] - m[1];
                for (int c = 0; c < 3; c++)
                    p->xyz[(q + i) * 3 + c] = m[c] + right[c] * x + up[c] * y;
            }
        }
        return true;
    }
    const float * k = p->move->k, t = (float)fmod(venue_t, 3600);
    for (int i = 0; i < p->vc; i++) {
        const float * a = p->xyz0 + i * 3;
        float * o = p->xyz + i * 3;
        if (p->move->kind == 2) {
            // (x and z frequency, how far, the heights it's held and free at, x and z bias)
            float w = k[4] != k[3] ? (a[1] - k[3]) / (k[4] - k[3]) : 0;
            w = w < 0 ? 0 : w > 1 ? 1 : w;
            w *= w * (3 - 2 * w);
            o[0] = a[0] + w * (sinf(k[0] * t + a[0]) * k[2] + k[5]);
            o[1] = a[1];
            o[2] = a[2] + w * (sinf(k[1] * t - a[2]) * k[2] + k[6]);
        } else {
            // (direction, phase, frequency, how far, bias; the same again; and from where to where it's let go)
            float w = (a[0] * k[18] + a[1] * k[19] + a[2] * k[20] - k[21]) / (k[22] != k[21] ? k[22] - k[21] : 1);
            w = w < 0 ? 0 : w > 1 ? 1 : w;
            w *= w * (3 - 2 * w);
            const float s1 = w * (sinf(k[6] * t + a[0] * k[3] + a[1] * k[4] + a[2] * k[5]) * k[7] + k[8]);
            const float s2 = w * (sinf(k[15] * t + a[0] * k[12] + a[1] * k[13] + a[2] * k[14]) * k[16] + k[17]);
            for (int c = 0; c < 3; c++)
                o[c] = a[c] + k[c] * s1 + k[9 + c] * s2;
        }
    }
    return true;
}

// a flipbook's frame, or a fire's flicker: its UVs moved (on the CPU: these are a few small meshes)
static bool venue_fx_uv(V3Part * p)
{
    const bool runs = p->move && p->move->kind == 1;
    if ((!p->fx || p->fx == 3) && !runs)
        return false;
    if (!p->uv0) {
        p->uv0 = malloc((size_t)p->vc * 8);
        if (!p->uv0)
            return false;
        memcpy(p->uv0, p->uv, (size_t)p->vc * 8);
    }
    if (runs) {
        // (velocity, how far it swings, how often, from where, for u and then v; then its turning, and about what)
        const float * k = p->move->k;
        const double t = venue_t;
        const float du = (float)fmod(k[0] * t, 1) + k[1] * sinf((float)fmod(k[2] * t, 6.2831853) + k[3]);
        const float dv = (float)fmod(k[4] * t, 1) + k[5] * sinf((float)fmod(k[6] * t, 6.2831853) + k[7]);
        const float a = (float)fmod(k[8] * t, 6.2831853), c = cosf(a), n = sinf(a);
        for (int i = 0; i < p->vc; i++) {
            const float u = p->uv0[i * 2] - k[9], v = p->uv0[i * 2 + 1] - k[10];
            p->uv[i * 2] = u * c + v * n + k[9] + du;
            p->uv[i * 2 + 1] = v * c - u * n + k[10] + dv;
        }
        return true;
    }
    if (p->fx == 1) {
        int n = p->acols * p->arows, f = (int)(venue_t * p->afps) % n;
        f = f < 0 ? f + n : f;
        if (f == p->frame)
            return false;
        p->frame = f;
        float su = 1.0f / p->acols, sv = 1.0f / p->arows, ou = (f % p->acols) * su, ov = (f / p->acols) * sv;
        for (int k = 0; k < p->vc; k++)
            p->uv[k * 2] = ou + p->uv0[k * 2] * su, p->uv[k * 2 + 1] = ov + p->uv0[k * 2 + 1] * sv;
        return true;
    }
    if (p->fx == 4) {
        // falling, and drifting a little one way and the other (the picture wraps)
        // (down, whichever way up the card has its picture)
        float up = 0;
        for (int k = 1; k < p->vc; k++)
            up += (p->uv0[k * 2 + 1] - p->uv0[1]) * (p->xyz[k * 3 + 1] - p->xyz[1]);
        float dv = (up > 0 ? 1 : -1) * (float)fmod(venue_t * 0.11, 1), du = 0.03f * sinf((float)venue_t * 0.7f);
        for (int k = 0; k < p->vc; k++)
            p->uv[k * 2] = p->uv0[k * 2] + du, p->uv[k * 2 + 1] = p->uv0[k * 2 + 1] + dv;
        return true;
    }
    // fire: the flame sheet's pages one after another (tex_flame), wavering a little as a whole too, 30 times a second
    const int pages = p->arows > 1 ? p->arows : 1, page = pages > 1 ? (int)((int64_t)(venue_t * 20 + (double)(p->vc % 13) * 1.7 + 1000) % pages) : 0;
    int f = (int)(venue_t * 30);
    if (f == p->frame)
        return false;
    p->frame = f;
    float t = (float)venue_t;
    for (int k = 0; k < p->vc; k++) {
        float u = p->uv0[k * 2], v = p->uv0[k * 2 + 1];
        float w = sinf(t * 7.1f + v * 9 + u * 3) * 0.035f + sinf(t * 12.7f + u * 17) * 0.02f;
        // (across it wraps; up and down it stays on the sheet, whose white root would wrap onto the tips)
        float nv = v + sinf(t * 5.3f + u * 11) * 0.03f;
        p->uv[k * 2] = u + w;
        nv = pages > 1 ? (nv < 0.03f ? 0.03f : nv > 0.97f ? 0.97f : nv) : nv < 0.01f ? 0.01f : nv > 0.99f ? 0.99f : nv;
        p->uv[k * 2 + 1] = ((float)page + nv) / (float)pages;
    }
    return true;
}

// a part no lamp of the room's lights: World Tour's material has it light itself (a sign, a screen, a stained glass window, the sky, a city's skyline)
static bool venue_self_lit(const V3Part * p)
{
    return p->fx == 3 || (p->mat ? !(p->mat->mode & 4) : p->fx == 1);
}

// ---- the show's lamps on the venue itself ----
// World Tour's rooms are dark but where a lamp reaches: its engine lights a venue's corners by the show's lamps that say so (their "vertexlight"), ten
// to twenty of them, each a few metres' reach, and what the artists painted into the corners only shows by that light and by the show's dim one on
// everything. Here the painted light was on in full all the time: every room lit alike from wall to wall, twice to four times as bright as in the
// footage, with nothing dark for the band to stand out of ("the guys still dont feel like part of the background" - the user).
// Each corner's three strongest lamps are found once; their colours are all that changes. GHV_NOLAMPS=1: as before
#include "lamp_light.inc"
#define LAMPS 64
struct LampSet {
    int n, col[LAMPS][3], every[3], was[LAMPS][3], ewas[3];
    // as the corners were last lit (lamp_light.inc's numbers)
    uint8_t col8[LAMPS][3], amb8[3];
    uint16_t every16[3];
    bool on;
};

void venue3d_lamps(Venue3D * v, const LsLamp * lamps, int n, float deep)
{
    if (!v)
        return;
    if (!v->rig && !(v->rig = calloc(1, sizeof(*v->rig))))
        return;
#ifndef __vita__
    if (getenv("GHV_NOLAMPS"))
        n = 0;
#endif
    v->rig->n = n = n > LAMPS ? LAMPS : n;
    v->rig->on = n > 0;
    // the painted light: Neversoft's colours, 128 = full, so doubled; its darks deeper under the lamps, as in World Tour's picture
    uint8_t curve[256];
    for (int x = 0; x < 256; x++)
        curve[x] = (uint8_t)fminf(255, powf(x / 255.0f, deep) * 2 * 255);
    long lit = 0, all = 0, planes = 0;
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        free(p->lamp);
        p->lamp = NULL, p->nlamp = 0, p->lit_as = 0;
        all += p->vc;
        if (!n || p->glow || p->flicker || !p->vc || venue_self_lit(p))
            continue;
        const int st = (p->vc + 7) & ~7;
        float * nm = calloc((size_t)p->vc * 3, sizeof(float));
        uint8_t * w = calloc((size_t)st, (size_t)n);
        if (!nm || !w) {
            free(nm), free(w);
            continue;
        }
        for (int t = 0; t < p->tc; t++) {
            const uint16_t * q = p->idx + t * 3;
            const float * a = p->xyz + q[0] * 3, * b = p->xyz + q[1] * 3, * c = p->xyz + q[2] * 3;
            const float e[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, f[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float x[3];
            cross3(e, f, x);
            for (int k = 0; k < 3; k++)
                for (int d = 0; d < 3; d++)
                    nm[q[k] * 3 + d] += x[d];
        }
        float much[LAMPS] = {0};
        // (the lamps none of it is in reach of, by its box, left out for all of it; and a corner's by its distance squared before the root's taken)
        int near[LAMPS], nn = 0;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (int k = 0; k < p->vc; k++)
            for (int c = 0; c < 3; c++)
                lo[c] = fminf(lo[c], p->xyz[k * 3 + c]), hi[c] = fmaxf(hi[c], p->xyz[k * 3 + c]);
        for (int q = 0; q < n; q++) {
            const LsLamp * L = &lamps[q];
            float d2 = 0;
            for (int c = 0; c < 3 && L->type != 3; c++) {
                const float o = L->pos[c] < lo[c] ? lo[c] - L->pos[c] : L->pos[c] > hi[c] ? L->pos[c] - hi[c] : 0;
                d2 += o * o;
            }
            if (L->type == 3 || d2 < L->a1 * L->a1 * 1.0001f || L->a0 >= L->a1)
                near[nn++] = q;
        }
        for (int k = 0; k < p->vc && nn; k++) {
            const float * P = p->xyz + k * 3;
            float N[3] = {nm[k * 3], nm[k * 3 + 1], nm[k * 3 + 2]};
            unit3(N);
            for (int qi = 0; qi < nn; qi++) {
                const int q = near[qi];
                const LsLamp * L = &lamps[q];
                if (L->type != 3 && L->a0 < L->a1) {
                    const float x = L->pos[0] - P[0], y = L->pos[1] - P[1], z = L->pos[2] - P[2];
                    if (x * x + y * y + z * z > L->a1 * L->a1 * 1.0001f)
                        continue;
                }
                float u[3], g = 1;
                if (L->type == 3)
                    for (int c = 0; c < 3; c++)
                        u[c] = -L->dir[c];
                else {
                    for (int c = 0; c < 3; c++)
                        u[c] = L->pos[c] - P[c];
                    const float d = unit3(u);
                    g = d <= L->a0 ? 1 : d >= L->a1 ? 0 : (L->a1 - d) / (L->a1 - L->a0);
                    if (g > 0 && L->type == 1)          // (a spot: inside its cone, softly out of it)
                        g *= ls_cone(-dot3(u, L->dir), L->hot, L->field);
                }
                if (g <= 0)
                    continue;
                g *= 0.3f + 0.7f * fabsf(dot3(u, N));   // (a wall's either side: which way its corners go round isn't told)
                w[(size_t)q * st + k] = (uint8_t)(g * 255);
                much[q] += g * (0.2f + L->power);
            }
        }
        free(nm);
        // the ones that matter to it, eight at the most, the strongest first
        for (int j = 0; j < 8; j++) {
            int best = -1;
            for (int q = 0; q < n; q++)
                if (much[q] > 0.01f * p->vc && (best < 0 || much[q] > much[best]))
                    best = q;
            if (best < 0)
                break;
            p->lamp_of[p->nlamp++] = (uint8_t)best, much[best] = 0;
        }
        if ((p->lamp = malloc((size_t)st * (4 + p->nlamp)))) {
            p->lstride = st;
            for (int k = 0; k < st; k++) {
                const int q = k < p->vc ? k : p->vc - 1;
                for (int c = 0; c < 3; c++)
                    p->lamp[c * st + k] = curve[p->light[q * 3 + c]];
                p->lamp[3 * st + k] = p->amb ? p->amb[q] : 128;
            }
            for (int j = 0; j < p->nlamp; j++)
                memcpy(p->lamp + (size_t)(4 + j) * st, w + (size_t)p->lamp_of[j] * st, (size_t)st);
            // (eight at a time: room for the last of them)
            uint32_t * more = realloc(p->col, (size_t)st * 4);
            if (more)
                p->col = more;
            else
                free(p->lamp), p->lamp = NULL;
            lit += p->nlamp ? p->vc : 0, planes += p->nlamp * (long)p->vc;
        }
        free(w);
    }
    memset(v->rig->was, -1, sizeof(v->rig->was));
    v->tint[0] = -9;                    // (every corner's colour again)
    v->lit_now = 1;
    if (n)
        plat_log("venue3d: %d lamps on its walls and floor: %ld of %ld corners in their reach, %.1f lamps each", n, lit, all, lit ? (float)planes / lit : 0);
}

// a part's corners in the light there is now
static void lamp_part(const Venue3D * v, V3Part * p)
{
    const struct LampSet * r = v->rig;
    const uint8_t * w[8];
    uint8_t col[8][3];
    int k = 0;
    for (int j = 0; j < p->nlamp; j++) {
        const uint8_t * c = r->col8[p->lamp_of[j]];
        if (c[0] | c[1] | c[2])         // (off now)
            w[k] = p->lamp + (size_t)(4 + j) * p->lstride, memcpy(col[k++], c, 3);
    }
    const uint32_t alpha = p->alpha ? p->alpha : 255;
    lamp_corners(p->col, p->vc, p->lamp, p->lstride, w, k, p->lamp + (size_t)3 * p->lstride, (const uint8_t (*)[3])col, r->every16, r->amb8, alpha);
#ifndef __vita__
    static int chk = -1;
    if (chk < 0)
        chk = getenv("GHV_LAMPCHK") != NULL;            // tests: against the plain way
    if (chk) {
        uint32_t * o = malloc((size_t)p->lstride * 4);
        if (o) {
            lamp_corners_plain(o, p->vc, p->lamp, p->lstride, w, k, p->lamp + (size_t)3 * p->lstride, (const uint8_t (*)[3])col, r->every16, r->amb8, alpha);
            static long parts, bad;
            parts++, bad += memcmp(o, p->col, (size_t)p->vc * 4) != 0;
            if (parts % 2000 == 0)
                plat_log("lampchk: %ld parts lit, %ld not as the plain way has them", parts, bad);
            free(o);
        }
    }
#endif
    p->lit_as = v->lit_now, p->vb_col_old = true;
}

// how light one corner is in it, 0..1
static void lamp_corner(const Venue3D * v, const V3Part * p, int i, float out[3])
{
    const struct LampSet * r = v->rig;
    for (int c = 0; c < 3; c++) {
        float by = r->every16[c] / (float)LAMP_FULL;
        for (int j = 0; j < p->nlamp; j++)
            by += r->col8[p->lamp_of[j]][c] / 64.0f * p->lamp[(size_t)(4 + j) * p->lstride + i] / 255.0f;
        by = by > 1 ? 1 + (by - 1) * 0.25f : by;
        out[c] = fminf(1, p->lamp[(size_t)c * p->lstride + i] / 255.0f * by + r->amb8[c] / 255.0f * p->lamp[(size_t)3 * p->lstride + i] / 128.0f);
    }
}

// the light on what's round a member's mark now (light: 1 is a white picture shown white), and what comes back off it, in its own colours (back)
bool venue3d_around(const Venue3D * v, int role, float light[3], float back[3])
{
    const int n = v ? v->nnear[role & 3] : 0;
    const bool rig = v && v->rig && v->rig->on;
    if (rig && n && v->round[role & 3].as == v->lit_now) {
        memcpy(light, v->round[role & 3].light, 12), memcpy(back, v->round[role & 3].back, 12);
        return n >= 16;                 // (the lamps haven't moved since)
    }
    for (int k = 0; k < 3; k++)
        light[k] = back[k] = 0;
    for (int i = 0; i < n; i++) {
        const V3Part * p = &v->parts[v->near[role & 3][i].part];
        const uint32_t c = p->col[v->near[role & 3][i].corner];
        float now[3];
        if (rig && p->lamp)             // (its colours are only made when it's in the picture)
            lamp_corner(v, p, v->near[role & 3][i].corner, now);
        for (int k = 0; k < 3; k++) {
            const float x = rig && p->lamp ? now[k] : (float)(c >> (k * 8) & 255) / 255;
            light[k] += x, back[k] += x * (p->tex ? p->tex->mean[k] / 255.0f : 0.4f);
        }
    }
    for (int k = 0; k < 3 && n; k++)
        light[k] /= (float)n, back[k] /= (float)n;
    if (rig && n) {
        Venue3D * k = (Venue3D *)v;
        memcpy(k->round[role & 3].light, light, 12), memcpy(k->round[role & 3].back, back, 12);
        k->round[role & 3].as = v->lit_now;
    }
    return n >= 16;
}

bool venue3d_lamps_on(const Venue3D * v)
{
    return v && v->rig && v->rig->on;
}

void venue3d_lamp_light(Venue3D * v, const float (*col)[3], const float every[3])
{
    if (!v || !v->rig || !v->rig->on)
        return;
    for (int i = 0; i < v->rig->n; i++)
        for (int c = 0; c < 3; c++)
            v->rig->col[i][c] = (int)(fminf(3.98f, col[i][c]) * 256);
    for (int c = 0; c < 3; c++)
        v->rig->every[c] = (int)(every[c] * 256);
}

float venue3d_lamp_mean(const Venue3D * v, const float (*col)[3], const float every[3])
{
    if (!v || !v->rig)
        return 0;
    static const float grey[3] = {0.3f, 0.59f, 0.11f};
    double sum = 0;
    int n = 0;
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < v->nnear[r]; i++, n++) {
            const V3Part * p = &v->parts[v->near[r][i].part];
            const int at = v->near[r][i].corner;
            for (int c = 0; c < 3; c++) {
                float by = every[c];
                for (int j = 0; j < p->nlamp && p->lamp; j++)
                    by += col[p->lamp_of[j]][c] * p->lamp[(size_t)(4 + j) * p->lstride + at] / 255.0f;
                by = by > 1 ? 1 + (by - 1) * 0.25f : by;
                sum += grey[c] * fminf(1, (p->lamp ? p->lamp[(size_t)c * p->lstride + at] / 255.0f : p->light[at * 3 + c] / 128.0f) * by) * (p->tex ? p->tex->mean[c] / 255.0f : 0.4f);
            }
        }
    return n ? (float)(sum / n) : 0;
}

// how far the lamps' light has gone from what the corners were last coloured by, 1 as all the light there is
static float lamps_moved(const struct LampSet * r)
{
    int most = 0;
    for (int c = 0; c < 3; c++) {
        const int e = abs(r->every[c] - r->ewas[c]) * 2;
        most = e > most ? e : most;
        for (int i = 0; i < r->n; i++) {
            const int d = abs(r->col[i][c] - r->was[i][c]);
            most = d > most ? d : most;
        }
    }
    return most / 256.0f;
}

void venue3d_ambient(const float amb[3])
{
    memcpy(venue_amb, amb, sizeof(venue_amb));
}

static bool venue_bloom;

void venue3d_bloom(bool on)
{
    venue_bloom = on;
}

// a part the glow pass draws only to hide the glow behind it (colour off): opaque, not a light, not a flipbook, not a
// flicker
static bool venue_occluder(const V3Part * p)
{
    return !p->glow && !p->alpha && !p->fx && !p->flicker && !p->live && p->vc > 0;
}

// The glow pass (bloom: the venue into a 256 x 128 picture, blurred) drew every part of the room - a hundred and more
// draw calls a frame - only to hide the lights behind walls, its colour off. With the colour off their pictures don't
// matter: they're joined into a few big meshes (one-sided and two-sided, 65535 vertices each), a handful of draw calls
// for the Vita and phones instead (the user: "optimizing ... runs well on a vita and lower end devices"). The picture
// itself isn't touched: the lit pass draws every part as before
static void venue_occluders(Venue3D * v)
{
    v->occ_built = true;
    for (int sided = 0; sided < 2; sided++) {
        int i = 0;
        while (i < v->nparts) {
            V3Occ o = {0};
            o.one_sided = sided;
            int first = i, vc = 0, tc = 0, j = i;
            for (; j < v->nparts; j++) {
                const V3Part * p = &v->parts[j];
                if (!venue_occluder(p) || p->one_sided != (bool)sided)
                    continue;
                if (vc + p->vc > 65535)
                    break;
                vc += p->vc, tc += p->tc;
            }
            if (!vc)
                break;
            o.vc = vc, o.tc = tc;
            o.xyz = malloc((size_t)vc * 12);
            o.uv = calloc((size_t)vc, 8);
            o.col = malloc((size_t)vc * 4);
            o.idx = malloc((size_t)tc * 6);
            V3Occ * grown = realloc(v->occ, (size_t)(v->nocc + 1) * sizeof(V3Occ));
            if (!o.xyz || !o.uv || !o.col || !o.idx || !grown) {
                free(o.xyz), free(o.uv), free(o.col), free(o.idx);
                if (grown)
                    v->occ = grown;
                // (no memory: none - the parts are drawn one by one, as before)
                for (int k = 0; k < v->nocc; k++)
                    free(v->occ[k].xyz), free(v->occ[k].uv), free(v->occ[k].col), free(v->occ[k].idx);
                v->nocc = 0;
                return;
            }
            v->occ = grown;
            int vo = 0, to = 0;
            for (int k = first; k < j; k++) {
                const V3Part * p = &v->parts[k];
                if (!venue_occluder(p) || p->one_sided != (bool)sided)
                    continue;
                memcpy(o.xyz + vo * 3, p->xyz, (size_t)p->vc * 12);
                for (int c = 0; c < p->tc * 3; c++)
                    o.idx[to * 3 + c] = (uint16_t)(p->idx[c] + vo);
                vo += p->vc, to += p->tc;
            }
            for (int c = 0; c < vc; c++)
                o.col[c] = 0xFFFFFFFFu;
            o.vb_xyz = gfx_vbo(o.xyz, (size_t)vc * 12, false);
            o.vb_uv = gfx_vbo(o.uv, (size_t)vc * 8, false);
            o.vb_col = gfx_vbo(o.col, (size_t)vc * 4, false);
            o.vb_idx = gfx_vbo(o.idx, (size_t)tc * 6, true);
            if (o.vb_xyz && o.vb_uv && o.vb_col && o.vb_idx) {
                // (all in the GPU's own memory: the copies here aren't needed)
                free(o.xyz), free(o.uv), free(o.col), free(o.idx);
                o.xyz = o.uv = NULL, o.col = NULL, o.idx = NULL;
            }
            v->occ[v->nocc++] = o;
            i = j;
        }
    }
    plat_log("venue3d: the glow pass's occluders in %d meshes", v->nocc);
}

bool venue3d_shade_make(Venue3D * v, const ShadeBox * b)
{
    if (!v || v->shade)
        return v && v->shade->n > 0;
    ShadeSet * s = v->shade = calloc(1, sizeof(*s));
    if (!s)
        return false;
    float lo = 1e9f, hi = -1e9f;
    for (int r = 0; r < 4; r++)
        lo = fminf(lo, v->marks[r][1]), hi = fmaxf(hi, v->marks[r][1]);
    const float un = 1 / sqrtf(1 + b->way[0] * b->way[0] + b->way[1] * b->way[1]), u[3] = {b->way[0] * un, un, b->way[1] * un};
    for (int pass = 0; pass < 2; pass++) {
        int n = 0;
        for (int i = 0; i < v->nparts; i++) {
            const V3Part * p = &v->parts[i];
            if (p->live || p->piece || p->glow || p->alpha || p->fx || p->flicker || (p->move && p->xyz0) || p->lo[1] > hi + 0.35f || p->hi[1] < lo - 1.8f)
                continue;
            for (int t = 0; t < p->tc && n < SHADE_TRIS; t++) {
                const float * q[3];
                float y0 = 1e9f, y1 = -1e9f, x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f, st[3][2];
                for (int k = 0; k < 3; k++) {
                    q[k] = p->xyz + p->idx[t * 3 + k] * 3;
                    st[k][0] = (q[k][0] - b->way[0] * (q[k][1] - b->y) - b->x0) / b->w, st[k][1] = (q[k][2] - b->way[1] * (q[k][1] - b->y) - b->z0) / b->d;
                    y0 = fminf(y0, q[k][1]), y1 = fmaxf(y1, q[k][1]);
                    x0 = fminf(x0, st[k][0]), x1 = fmaxf(x1, st[k][0]), z0 = fminf(z0, st[k][1]), z1 = fmaxf(z1, st[k][1]);
                }
                if (y1 > hi + 0.35f || y0 < lo - 1.8f || x1 < 0 || x0 > 1 || z1 < 0 || z0 > 1)
                    continue;
                // (a floor, a step: up, and toward the lamp)
                const float e[3] = {q[1][0] - q[0][0], q[1][1] - q[0][1], q[1][2] - q[0][2]}, f[3] = {q[2][0] - q[0][0], q[2][1] - q[0][1], q[2][2] - q[0][2]};
                float m[3] = {e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
                const float l = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) * (m[1] < 0 ? -1 : 1);
                if (fabsf(l) < 1e-7f || m[1] / l < 0.5f || (m[0] * u[0] + m[1] * u[1] + m[2] * u[2]) / l < 0.25f)
                    continue;
                for (int k = 0; k < 3 && pass; k++) {
                    const int at = n * 3 + k;
                    memcpy(s->xyz + at * 3, q[k], 12);
                    s->uv[at * 2] = st[k][0], s->uv[at * 2 + 1] = 1 - st[k][1];
                    s->idx[at] = (uint16_t)at;
                }
                n++;
            }
        }
        if (!n)
            return false;
        if (!pass) {
            s->n = n * 3;
            s->xyz = malloc((size_t)s->n * 12), s->uv = malloc((size_t)s->n * 8), s->idx = malloc((size_t)s->n * 2);
            if (!s->xyz || !s->uv || !s->idx) {
                s->n = 0;
                return false;
            }
        }
    }
    s->vb_xyz = gfx_vbo(s->xyz, (size_t)s->n * 12, false), s->vb_uv = gfx_vbo(s->uv, (size_t)s->n * 8, false), s->vb_idx = gfx_vbo(s->idx, (size_t)s->n * 2, true);
    // the boards they stand on, flat and at their height: those mirror (not a step, nor what's down in front of the stage)
    if ((s->mir_idx = malloc((size_t)s->n * 2)) != NULL) {
        for (int t = 0; t < s->n; t += 3) {
            const float * q = s->xyz + t * 3;
            if (fabsf(q[1] - b->y) < 0.06f && fabsf(q[4] - b->y) < 0.06f && fabsf(q[7] - b->y) < 0.06f)
                for (int k = 0; k < 3; k++)
                    s->mir_idx[s->nm++] = (uint16_t)(t + k);
        }
        s->vb_mir = s->nm ? gfx_vbo(s->mir_idx, (size_t)s->nm * 2, true) : 0;
    }
    plat_log("venue3d: the band's shadows fall on %d of its triangles, and %d mirror them", s->n / 3, s->nm / 3);
    return true;
}

bool venue3d_eye(const Band3DDraw * cam, float eye[3])
{
#ifndef __vita__
    float mv[16], CW[3][3];
    GlossCam g;
    camera(cam, false, mv, CW);
    if (!gloss_cam(mv, &g))
        return false;
    memcpy(eye, g.eye, 12);
    return true;
#else
    (void)cam, (void)eye;
    return false;
#endif
}

bool venue3d_seen(const Band3DDraw * cam, const float p[3], float by)
{
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    const float w = mv[3] * p[0] + mv[7] * p[1] + mv[11] * p[2] + mv[15], x = mv[0] * p[0] + mv[4] * p[1] + mv[8] * p[2] + mv[12], y = mv[1] * p[0] + mv[5] * p[1] + mv[9] * p[2] + mv[13];
    return w > 0.02f && x > -by * w && x < (SCREEN_W + by) * w && y > -by * w && y < (SCREEN_H + by) * w;
}

void venue3d_mirror(Venue3D * v, Tex * t, const float k[3])
{
    if (!v || !v->shade)
        return;
    v->shade->mir = v->shade->nm ? t : NULL;
    for (int c = 0; c < 3 && t; c++)
        v->shade->mk[c] = fminf(1, k[c]);
}

void venue3d_shade(Venue3D * v, Tex * t, const float k[3])
{
    if (!v || !v->shade)
        return;
    v->shade->tex = v->shade->n ? t : NULL;
    for (int c = 0; c < 3 && t; c++)
        v->shade->k[c] = fminf(0.95f, k[c]);
}

enum { PART_RUNS = 12 };
// what of a part is to be drawn, as stretches of its numbers: all of it, but for what's out of the shot
static int part_shown(const Venue3D * v, const V3Part * p, int run[PART_RUNS][2])
{
    int n = 0, at = 0;
    for (int k = 0; p->some_out && k < p->nbit && n < PART_RUNS - 1; k++) {
        const V3Bit * b = &v->bit[p->bit + k];
        if (!v->thing[b->thing].out)
            continue;
        if (b->at > at)
            run[n][0] = at, run[n++][1] = b->at;
        at = b->at + b->n;
    }
    if (at < p->tc * 3)
        run[n][0] = at, run[n++][1] = p->tc * 3;
    return n;
}

#define THING_WIDE 1.9f
#define THING_HIGH 1.7f
#define THING_THIN 0.75f        // (no thicker than this, a thing's one however tall it is: a chain, a pole, a cable)
static bool thing_size(const float lo[3], const float hi[3], float more)
{
    const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
    return (x < THING_WIDE * more && z < THING_WIDE * more && y < THING_HIGH * more) || (x < THING_THIN * more && z < THING_THIN * more);
}

static int bit_of(int * up, int i)
{
    while (up[i] != i)
        i = up[i] = up[up[i]];
    return i;
}

static bool boxes_touch(const float al[3], const float ah[3], const float bl[3], const float bh[3], float by)
{
    for (int c = 0; c < 3; c++)
        if (al[c] > bh[c] + by || bl[c] > ah[c] + by)
            return false;
    return true;
}

// The small things on a stage that stand by themselves: a floor monitor, a case, a stool. A part's whatever has the same picture, all five monitors of a stage's edge in one: so each part's taken to pieces (what
// shares a corner, and what touches), its numbers put in the order of them, and the pieces of different parts that touch are one thing. At the end of loading, before anything has its numbers
static void venue_bits(Venue3D * v)
{
    int room = 0;
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        if (p->glow || p->live || p->piece || p->fx || p->move || p->flicker || p->tc < 1 || p->vc < 3 || p->vc > 60000)
            continue;
        int * up = malloc((size_t)p->vc * sizeof(int)), * next = NULL, * head = NULL, * name = NULL;
        enum { MOST = 400, BUCKETS = 4096 };
        float (*box)[6] = malloc(sizeof(float[6]) * MOST);
        int * in = malloc(sizeof(int) * MOST), n = 0;
        uint16_t * idx = malloc((size_t)p->tc * 6);
        next = malloc((size_t)p->vc * sizeof(int)), head = malloc(BUCKETS * sizeof(int)), name = malloc((size_t)p->vc * sizeof(int));
        bool ok = up && next && head && name && box && in && idx;
        for (int k = 0; ok && k < p->vc; k++)
            up[k] = k, name[k] = -1;
        for (int k = 0; ok && k < BUCKETS; k++)
            head[k] = -1;
        // (corners in the same place are one corner)
        for (int k = 0; ok && k < p->vc; k++) {
            const float * a = p->xyz + k * 3;
            const unsigned h = ((unsigned)(int)lrintf(a[0] * 500) * 73856093u ^ (unsigned)(int)lrintf(a[1] * 500) * 19349663u ^ (unsigned)(int)lrintf(a[2] * 500) * 83492791u) % BUCKETS;
            int o = head[h];
            for (; o >= 0; o = next[o]) {
                const float * b = p->xyz + o * 3;
                if (fabsf(a[0] - b[0]) < 0.002f && fabsf(a[1] - b[1]) < 0.002f && fabsf(a[2] - b[2]) < 0.002f)
                    break;
            }
            if (o >= 0)
                up[bit_of(up, k)] = bit_of(up, o);
            next[k] = head[h], head[h] = k;
        }
        for (int t = 0; ok && t < p->tc; t++)
            for (int c = 1; c < 3; c++)
                up[bit_of(up, p->idx[t * 3 + c])] = bit_of(up, p->idx[t * 3]);
        for (int t = 0; ok && t < p->tc; t++)
            for (int c = 0; c < 3 && ok; c++) {
                const int k = p->idx[t * 3 + c], r = bit_of(up, k);
                const float * a = p->xyz + k * 3;
                if (name[r] < 0) {
                    if (n == MOST) {
                        ok = false;     // (leaves, rubble: not a thing among them to be told from the next)
                        break;
                    }
                    memcpy(box[n], a, 12), memcpy(box[n] + 3, a, 12), name[r] = n, in[n] = n, n++;
                }
                float * b = box[name[r]];
                for (int x = 0; x < 3; x++)
                    b[x] = fminf(b[x], a[x]), b[x + 3] = fmaxf(b[x + 3], a[x]);
            }
        // (what touches is one piece, however big it gets that way)
        for (bool more = ok; more;) {
            more = false;
            for (int a = 0; a < n; a++)
                for (int b = a + 1; b < n && in[a] == a; b++)
                    if (in[b] == b && boxes_touch(box[a], box[a] + 3, box[b], box[b] + 3, 0.02f)) {
                        in[b] = a, more = true;
                        for (int x = 0; x < 3; x++)
                            box[a][x] = fminf(box[a][x], box[b][x]), box[a][x + 3] = fmaxf(box[a][x + 3], box[b][x + 3]);
                    }
        }
        int small = 0, at = 0;
        const bool glass = p->alpha > 0 && p->alpha < 200;
        const float most = glass ? 1.45f : 1;
        for (int a = 0; ok && a < n; a++)
            small += in[a] == a && thing_size(box[a], box[a] + 3, most);
        if (ok && small) {
            if (v->nbits + small > room) {
                V3Bit * b = realloc(v->bit, (size_t)(room = v->nbits + small + 256) * sizeof(V3Bit));
                ok = b != NULL, v->bit = b ? b : v->bit;
            }
            p->bit = v->nbits;
            for (int a = -1; ok && a < n; a++) {        // (first all that isn't small, then thing by thing)
                const bool is = a >= 0 && in[a] == a && thing_size(box[a], box[a] + 3, most);
                if (a >= 0 && !is)
                    continue;
                const int from = at;
                for (int t = 0; t < p->tc; t++) {
                    const int g = bit_of(in, name[bit_of(up, p->idx[t * 3])]);
                    const bool sm = thing_size(box[g], box[g] + 3, most);
                    if (a < 0 ? !sm : g == a)
                        memcpy(idx + at, p->idx + t * 3, 6), at += 3;
                }
                if (a >= 0) {
                    V3Bit * b = &v->bit[v->nbits++];
                    b->at = from, b->n = at - from, b->thing = -1, b->glass = glass, memcpy(b->lo, box[a], 12), memcpy(b->hi, box[a] + 3, 12), p->nbit++;
                }
            }
            if (ok && at == p->tc * 3) {
                memcpy(p->idx, idx, (size_t)p->tc * 6);
                free(p->runs), p->runs = NULL;
            } else
                v->nbits = p->bit, p->nbit = 0;
        }
        free(up), free(next), free(head), free(name), free(box), free(in), free(idx);
    }
    // the pieces that touch, of whichever parts, are one thing (not past the size of one: the next case of a row of them is another)
    v->thing = calloc((size_t)v->nbits + 1, sizeof(V3Thing));
    for (int i = 0; v->thing && i < v->nbits; i++) {
        if (v->bit[i].thing >= 0)
            continue;
        V3Thing * t = &v->thing[v->nthings];
        memcpy(t->lo, v->bit[i].lo, 12), memcpy(t->hi, v->bit[i].hi, 12), v->bit[i].thing = v->nthings, t->glass = v->bit[i].glass;
        for (bool more = true; more;) {
            more = false;
            for (int k = i + 1; k < v->nbits; k++) {
                V3Bit * b = &v->bit[k];
                if (b->thing >= 0 || !boxes_touch(t->lo, t->hi, b->lo, b->hi, 0.03f))
                    continue;
                float lo[3], hi[3];
                for (int c = 0; c < 3; c++)
                    lo[c] = fminf(t->lo[c], b->lo[c]), hi[c] = fmaxf(t->hi[c], b->hi[c]);
                if (!thing_size(lo, hi, 1.2f))
                    continue;
                b->thing = v->nthings, more = true, t->glass = t->glass && b->glass;
                for (int c = 0; c < 3; c++)
                    t->lo[c] = fminf(t->lo[c], b->lo[c]), t->hi[c] = fmaxf(t->hi[c], b->hi[c]);
            }
        }
        v->nthings++;
    }
    if (!v->thing)
        for (int i = 0; i < v->nparts; i++)
            v->parts[i].nbit = 0;
}

// A shot from the stage's edge had a floor monitor right before it: cut open by the lens, or a quarter of the picture with MACKIE on it ("camera isssues when close to stuff"). Something small that's right by
// the lens as a shot begins isn't in that shot, nor one the lens comes up against in the middle of it. cut: a new one's begun
void venue3d_aside(Venue3D * v, const float eye[3], bool cut)
{
    bool any = false;
#ifndef __vita__
    if (v && cut && getenv("GHV_ASIDELOG") && atoi(getenv("GHV_ASIDELOG")) > 1)
        for (int i = 0; i < v->nparts; i++) {       // (tests: every part of the venue within a metre and a half as a shot begins)
            const V3Part * p = &v->parts[i];
            float m = 1e9f;
            for (int k = 0; k < p->vc; k++) {
                float q[3] = {p->xyz[k * 3], p->xyz[k * 3 + 1], p->xyz[k * 3 + 2]};
                if (p->live && !p->piece) {
                    const float * M = v->live[p->live - 1].M, a[3] = {q[0], q[1], q[2]};
                    for (int r = 0; r < 3; r++)
                        q[r] = M[r * 4] * a[0] + M[r * 4 + 1] * a[1] + M[r * 4 + 2] * a[2] + M[r * 4 + 3];
                }
                m = fminf(m, sqrtf((q[0] - eye[0]) * (q[0] - eye[0]) + (q[1] - eye[1]) * (q[1] - eye[1]) + (q[2] - eye[2]) * (q[2] - eye[2])));
            }
            if (m < 1.5f && !p->glow)
                plat_log("by part %d: %.2f m, box %.2f %.2f %.2f, live %d piece %d fx %d alpha %d move %d vc %d small things %d", i, m, p->hi[0] - p->lo[0], p->hi[1] - p->lo[1], p->hi[2] - p->lo[2], p->live, p->piece != NULL,
                         p->fx, p->alpha, p->move ? p->move->kind : 0, p->vc, p->nbit);
        }
#endif
    for (int i = 0; v && i < v->nthings; i++) {
        V3Thing * t = &v->thing[i];
        const bool was = t->out;
        if (was && !cut)
            continue;
        float d2 = 0, s2 = 0;
        for (int c = 0; c < 3; c++) {
            const float o = eye[c] < t->lo[c] ? t->lo[c] - eye[c] : eye[c] > t->hi[c] ? eye[c] - t->hi[c] : 0, l = t->hi[c] - t->lo[c];
            d2 += o * o, s2 += l * l;
        }
        // (a thin one counts by how thick it is: a chain by the lens was links as wide as the picture)
        const float d = sqrtf(d2), thick = fmaxf(t->hi[0] - t->lo[0], t->hi[2] - t->lo[2]);
        const bool thin = thick < THING_THIN * 1.2f && t->hi[1] - t->lo[1] > THING_HIGH;
        const float size = thin ? thick : sqrtf(s2);
        // (a globe of dark glass by the lens is a black disc over half the picture: from further off already)
        t->out = (t->glass && cut && d < 2.6f && s2 > 0.5f) || d < (size < 2.2f ? 0.45f : 0.3f) || (cut && size < 2.2f && d < (thin ? 1.4f : 1.15f) && size > (thin ? 0.1f : 0.7f) * d && size > (thin ? 0.03f : 0.35f));
#ifndef __vita__
        if (t->out && getenv("GHV_ASIDELOG"))
            plat_log("aside: thing %d, %.2f m from the lens, %.1f m big%s", i, d, size, cut ? "" : ", in the middle of a shot");
#endif
        any |= t->out != was;
    }
    for (int i = 0; any && i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        p->some_out = false;
        for (int k = 0; k < p->nbit; k++)
            p->some_out |= v->thing[v->bit[p->bit + k].thing].out;
    }
}

enum { P_SOLID, P_CUT, P_SEEN, P_GLOW, P_N };

#ifdef GHV_CORE
// which pass a part that can share a draw is of; -1: it moves, flickers, is seen through or is a picture of its own
static int join_pass(const V3Part * p)
{
    if (p->live || p->piece || p->move || p->fx || p->flicker || p->alpha || p->vc <= 0 || p->tc <= 0)
        return -1;
    return p->glow ? P_GLOW : p->mat && p->mat->ref == 0 ? P_SOLID : P_CUT;
}

static int join_ref(const V3Part * p)
{
    return p->mat ? p->mat->ref : 115;
}

static void venue_join(Venue3D * v)
{
    const int most = gfx_many() < 32 ? gfx_many() : 32, before = v->nparts;
    v->join_tried = true;
    if (most < 8 || getenv("GHV_NOVJOIN"))      // (GHV_NOVJOIN=1: each part its own draw, to compare)
        return;
    bool * done = calloc((size_t)v->nparts, 1);
    int * in = malloc((size_t)v->nparts * sizeof(int)), * pic = malloc((size_t)v->nparts * sizeof(int)), gone = 0;
    v->join = calloc(64, sizeof(V3Join));
    bool ok = done && in && pic && v->join;
    for (int i = 0; i < v->nparts && ok && v->njoin < 64; i++) {
        const V3Part * a = &v->parts[i];
        const int pass = join_pass(a);
        if (done[i] || pass < 0)
            continue;
        V3Join j = {.pass = (uint8_t)pass, .ref = (uint8_t)join_ref(a), .one_sided = a->one_sided};
        // (this one, and every one after it that's drawn the same way, while there's room for its corners and its picture. Each begins at a multiple of eight: the lamps' light is made eight corners
        // at a time)
        for (int k = i; k < v->nparts; k++) {
            const V3Part * p = &v->parts[k];
            if (done[k] || join_pass(p) != pass || p->one_sided != a->one_sided || (pass == P_CUT && join_ref(p) != j.ref) || j.vc + p->vc + 8 > 65535)
                continue;
            int t = 0;
            while (t < j.ntex && v->parts[j.tex[t]].tex != p->tex)
                t++;
            if (t == j.ntex && t == most)
                continue;
            if (t == j.ntex)
                j.tex[j.ntex++] = k;
            done[k] = true, in[j.n] = k, pic[j.n++] = t;
            j.vc += (p->vc + 7) & ~7, j.tc += p->tc;
        }
        if (j.n < 2)
            continue;
        float * xyz = calloc((size_t)j.vc, 12), * uv = calloc((size_t)j.vc, 8);
        uint8_t * which = calloc((size_t)j.vc, 1);
        uint16_t * idx = malloc((size_t)j.tc * 6);
        j.of = malloc((size_t)j.n * sizeof(int)), j.col = calloc((size_t)j.vc, 4);
        if ((ok = xyz && uv && which && idx && j.of && j.col)) {
            int at = 0, n = 0;
            for (int k = 0; k < j.n; k++) {
                V3Part * p = &v->parts[j.of[k] = in[k]];
                memcpy(xyz + at * 3, p->xyz, (size_t)p->vc * 12), memcpy(uv + at * 2, p->uv, (size_t)p->vc * 8), memset(which + at, pic[k], (size_t)p->vc), memcpy(j.col + at, p->col, (size_t)p->vc * 4);
                for (int c = 0; c < p->tc * 3; c++)
                    idx[n + c] = (uint16_t)(p->idx[c] + at);
                p->join = (int16_t)(v->njoin + 1), p->jv = at, p->jat = n;
                at += (p->vc + 7) & ~7, n += p->tc * 3;
            }
            j.old = true;
            j.vb_xyz = gfx_vbo(xyz, (size_t)j.vc * 12, false), j.vb_uv = gfx_vbo(uv, (size_t)j.vc * 8, false), j.vb_which = gfx_vbo(which, (size_t)j.vc, false), j.vb_idx = gfx_vbo(idx, (size_t)j.tc * 6, true);
            j.vb_col = gfx_vbo_stream((size_t)j.vc * 4);
            ok = j.vb_xyz && j.vb_uv && j.vb_which && j.vb_idx && j.vb_col;
            v->join[v->njoin++] = j, gone += j.n;
        } else
            free(j.of), free(j.col);
        free(xyz), free(uv), free(which), free(idx);
    }
    free(done), free(in), free(pic);
    if (!ok)
        venue_unjoin(v);
    int why[8] = {0};
    for (int i = 0; i < v->nparts; i++) {
        const V3Part * p = &v->parts[i];
        why[p->join ? 0 : p->live || p->piece ? 1 : p->move ? 2 : p->fx ? 3 : p->flicker ? 4 : p->alpha ? 5 : 6]++;
    }
    plat_log("venue3d: %d of its %d parts in %d lists; by themselves: %d move, %d sway or run, %d pictures that change, %d flicker, %d seen through, %d others", ok ? gone : 0, before, v->njoin, why[1], why[2], why[3],
             why[4], why[5], why[6]);
}

// what of a list is in the picture, as stretches of its numbers, its colours as the light is now and sent. The card throws away what's off the screen as fast as it reads it: a gap is only worth a draw
// of its own when it's a long one
static int join_look(Venue3D * v, V3Join * j, const float mv[16], bool lamps, int run[][2], int most)
{
    enum { GAP = 36000 };
    int n = 0;
    bool broke = false;         // (one between that isn't to be seen: its numbers aren't to go along)
    for (int k = 0; k < j->n; k++) {
        V3Part * p = &v->parts[j->of[k]];
        if (off_screen(mv, p->lo, p->hi))
            continue;
        if (lamps && p->lamp && p->lit_as != v->lit_now)
            lamp_part(v, p);
        if (p->vb_col_old)
            memcpy(j->col + p->jv, p->col, (size_t)p->vc * 4), p->vb_col_old = false, j->old = true;
        const int to = p->jat + p->tc * 3;
        if (p->some_out) {
            int r[PART_RUNS][2];
            const int m = part_shown(v, p, r);
            for (int i = 0; i < m; i++) {
                if (n == most)
                    run[n - 1][1] = p->jat + r[i][1];
                else
                    run[n][0] = p->jat + r[i][0], run[n++][1] = p->jat + r[i][1];
            }
            broke = true;       // (what comes next isn't to take what's out along with it)
            continue;
        }
        if (n && ((!broke && p->jat - run[n - 1][1] <= GAP) || n == most))
            run[n - 1][1] = to;
        else
            run[n][0] = p->jat, run[n++][1] = to;
        broke = false;
    }
    if (n && j->old)
        gfx_vbo_update(j->vb_col, j->col, (size_t)j->vc * 4), j->old = false;
    return n;
}
#endif

#ifdef GHV_CORE
// And the rest of it - what moves, sways, flickers, burns or is seen through - by its corners as they are this frame, in the order it's drawn in, until something's drawn another way. A cathedral's
// candles were eighty draws, of four corners each
enum { SOUP_V = 12288, SOUP_I = 36864, SOUP_PART = 3000 };      // (a part of more than that's worth a draw)
static struct {
    GfxSoup v[SOUP_V];
    uint16_t idx[SOUP_I];
    Tex * tex[32];
    int nv, n, nt;
    uint32_t how;
    bool dark;
} * soup;

static void soup_out(const float mv[16])
{
    if (!soup || !soup->n)
        return;
    if (soup->dark)
        gfx_color_write(false);
    gfx_mesh_soup(mv, soup->v, soup->nv, soup->idx, soup->n, soup->tex, soup->nt);
    if (soup->dark)
        gfx_color_write(true);
    soup->nv = soup->n = soup->nt = 0;
}

static bool soup_takes(const V3Part * p)
{
    static int most = -1;
    if (most < 0)
        most = getenv("GHV_NOVSOUP") || !gfx_soup_ok() ? 0 : gfx_many();          // (GHV_NOVSOUP=1: each its own draw, to compare)
    if (most >= 8 && !soup)
        soup = calloc(1, sizeof(*soup));
    return most >= 8 && soup && p->vc <= SOUP_PART && p->tc * 3 <= SOUP_I && p->fx != 3;
}

// M: where it has moved to (NULL: it's where it was made)
static void soup_in(const Venue3D * v, const V3Part * p, const uint32_t * col, Tex * t, const float * M, const float mv[16])
{
    const int most = gfx_many() < 32 ? gfx_many() : 32;
    int k = 0;
    while (k < soup->nt && soup->tex[k] != t)
        k++;
    if (k == most || soup->nv + p->vc > SOUP_V || soup->n + p->tc * 3 > SOUP_I)
        soup_out(mv), k = 0;
    if (k == soup->nt)
        soup->tex[soup->nt++] = t;
    GfxSoup * o = soup->v + soup->nv;
    for (int i = 0; i < p->vc; i++, o++) {
        const float * a = p->xyz + i * 3;
        if (M)
            for (int r = 0; r < 3; r++)
                o->p[r] = M[r * 4] * a[0] + M[r * 4 + 1] * a[1] + M[r * 4 + 2] * a[2] + M[r * 4 + 3];
        else
            memcpy(o->p, a, 12);
        memcpy(o->uv, p->uv + i * 2, 8);
        o->col = col[i], o->which = (uint32_t)k;
    }
    int part[PART_RUNS][2];
    const int nrun = part_shown(v, p, part);
    for (int r = 0; r < nrun; r++) {
        uint16_t * q = soup->idx + soup->n;
        for (int i = part[r][0]; i < part[r][1]; i++)
            *q++ = (uint16_t)(p->idx[i] + soup->nv);
        soup->n += part[r][1] - part[r][0];
    }
    soup->nv += p->vc;
}
#endif

static enum { FIRES_IN, FIRES_HELD, FIRES_ONLY } fires_now;
static float fires_k = 1;
static int fires_left;              // how many were held back of the last picture

void venue3d_hold_fires(bool on)
{
    fires_now = on ? FIRES_HELD : FIRES_IN;
    if (on)
        fires_left = 0;
}

void venue3d_fires(Venue3D * v, const Band3DDraw * cam, const float tint[3], float k)
{
    if (!v || !fires_left)
        return;
    fires_now = FIRES_ONLY, fires_k = k, fires_left = 0;
    venue3d_draw(v, cam, tint);
    fires_now = FIRES_IN, fires_k = 1;
}

void venue3d_draw(Venue3D * v, const Band3DDraw * cam, const float tint[3])
{
    if (!v)
        return;
    if (!venue_bloom)
        venue_live(v, venue_t);
#ifndef __vita__
    if (getenv("GHV_GLOWLIT"))
        venue_glow_full = 0;            // tests: glowing parts lit as the room is, as they were
    if (getenv("GHV_BEAMK"))
        beam_k = (float)atof(getenv("GHV_BEAMK"));
    if (getenv("GHV_FLICKERK"))
        flicker_k = atoi(getenv("GHV_FLICKERK"));
#endif
    static float amb_was[3] = {-1, -1, -1};
    static double amb_t = -1e9;
    float da = fabsf(venue_amb[0] - amb_was[0]) + fabsf(venue_amb[1] - amb_was[1]) + fabsf(venue_amb[2] - amb_was[2]);
    // (the ambient light: at most ten times a second, every vertex's colour being renewed for it)
    bool amb_due = da > 0.03f && (fabs(venue_t - amb_t) > 0.1 || da > 0.3f);
    struct LampSet * const rig = v->rig && v->rig->on ? v->rig : NULL;
    if (rig) {
        const float moved = lamps_moved(rig);
        // (only what's in the picture is relit, eight corners at a time: a PC does it on every other frame of its 60)
#ifdef __vita__
        const double often = 0.08;
#else
        const double often = 0.03;
#endif
        amb_due |= moved > 0.02f && (fabs(venue_t - amb_t) > often || moved > 0.6f);
    }
    if (fabsf(tint[0] - v->tint[0]) + fabsf(tint[1] - v->tint[1]) + fabsf(tint[2] - v->tint[2]) > 0.05f || amb_due) {
        amb_t = venue_t;
#ifndef __vita__
        if (getenv("GHV_RECOLLOG")) {
            static int nre;
            long vs = 0;
            for (int i = 0; i < v->nparts; i++)
                vs += v->parts[i].vc;
            if (++nre % 60 == 0)
                plat_log("venue recolour #%d at %.2f s, %ld vertices", nre, venue_t, vs);
        }
#endif
        // the show's colour moved: every vertex's colour again (its own light times it, the ambient added)
        memcpy(v->tint, tint, sizeof(v->tint));
        memcpy(amb_was, venue_amb, sizeof(amb_was));
        int t[3], am[3];
        for (int c = 0; c < 3; c++)
            t[c] = (int)(tint[c] * 256), am[c] = (int)(venue_amb[c] * 255);
        if (rig) {
            for (int c = 0; c < 3; c++) {
                t[c] = t[c] * rig->every[c] >> 8;
                rig->every16[c] = (uint16_t)(t[c] * LAMP_FULL / 256 > 65535 ? 65535 : t[c] * LAMP_FULL / 256);
                rig->amb8[c] = (uint8_t)(am[c] < 0 ? 0 : am[c] > 255 ? 255 : am[c]);
                for (int i = 0; i < rig->n; i++)
                    rig->col8[i][c] = (uint8_t)(rig->col[i][c] < 0 ? 0 : rig->col[i][c] / 4 > 255 ? 255 : rig->col[i][c] / 4);
            }
            memcpy(rig->was, rig->col, sizeof(rig->was)), memcpy(rig->ewas, rig->every, sizeof(rig->ewas));
            v->lit_now++;
        }
        // the baked light as World Tour's engine takes it: its vertex colours are Neversoft's, 128 = full light and
        // above it brighter (a fifth of every venue's parts go past 128), so the light is doubled. The old curve
        // (x^1.7 * 1.5) left a 128 at 46%: every venue half as bright as World Tour's footage, murky and grey
        static uint8_t curve[256];
        static float cg = -1, ck;
        float g = 1.0f, kk = 2.0f;
#ifndef __vita__
        if (getenv("GHV_VCURVE"))
            sscanf(getenv("GHV_VCURVE"), "%f %f", &g, &kk);
#endif
        if (g != cg || kk != ck) {
            cg = g, ck = kk;
            for (int x = 0; x < 256; x++) {
                float y = powf(x / 255.0f, g) * kk * 255;
                curve[x] = (uint8_t)(y > 255 ? 255 : y);
            }
        }
        // a vertex's colour channel depends on its own light byte and nothing else of the vertex: worked out once for each
        // of the 256 (and again for the flicker cards), then looked up (worked out per vertex, the whole venue's every
        // time the lights moved, it was the Vita's to do up to ten times a second)
        static uint32_t lut[3][3][256];         // (the last without the ambient light, unshifted)
        for (int c = 0; c < 3; c++)
            for (int x = 0; x < 256; x++) {
                int y = (curve[x] * t[c] >> 8) + am[c], fy = y * flicker_k >> 8;
                lut[2][c][x] = (uint32_t)(y - am[c]);
                lut[0][c][x] = (uint32_t)(y > 255 ? 255 : y) << (8 * c);
                lut[1][c][x] = (uint32_t)(fy > 255 ? 255 : fy) << (8 * c);
            }
#ifndef __vita__
        static int lutchk = -1;
        if (lutchk < 0)
            lutchk = getenv("GHV_LUTCHK") != NULL;      // tests: the tables against each vertex worked out, and timed
        struct timespec lt0, lt1;
        clock_gettime(CLOCK_MONOTONIC, &lt0);
#endif
        static float own_k[3] = {0.5f, 0.8f, 1};        // what lights itself: painted, a moving picture, the big screen
#ifndef __vita__
        if (getenv("GHV_OWNK"))
            sscanf(getenv("GHV_OWNK"), "%f %f %f", &own_k[0], &own_k[1], &own_k[2]);
#endif
        for (int i = 0; i < v->nparts; i++) {
            V3Part * p = &v->parts[i];
            uint32_t al = (uint32_t)(p->alpha ? p->alpha : 255) << 24;
            const uint8_t * l = p->light;
            uint32_t * o = p->col;
            if (rig && p->lamp)
                continue;               // (as it's drawn: lamp_part)
            if (rig && p->lit_as && ((p->glow && !p->fx && venue_glow_full) || (!p->flicker && venue_self_lit(p))))
                continue;               // (its own light: it's what it was)
            p->lit_as = 1;
            if (p->glow && !p->fx && venue_glow_full) {
                // (what lights itself - the neon tubes - at its own brightness, not the room's; a flicker card's light is
                // a haze on what's behind: added at the room's full light it piled up to a white wall right behind the
                // singer in New York's close-ups - the user: "flat backgrounds")
                uint32_t full = p->flicker ? (uint32_t)(255 * flicker_k >> 8) : 255;
                full = full > 255 ? 255 : full;
                if (p->mat) {
                    // in its material's colour and its vertices', at two thirds of the strength: World Tour's picture holds
                    // more light than this one
                    for (int k = 0; k < p->vc; k++, l += 3) {
                        uint32_t c4 = al;
                        for (int c = 0; c < 3; c++) {
                            const uint32_t x = l[c] * full / 255 * p->mat->a / 255 * 2 / 3;
                            c4 |= (x > 255 ? 255 : x) << (8 * c);
                        }
                        o[k] = c4;
                    }
                } else {
                    full = full | full << 8 | full << 16 | al;
                    for (int k = 0; k < p->vc; k++)
                        o[k] = full;
                }
            } else if (rig && !p->flicker && venue_self_lit(p)) {
                // (its own light, whatever the show's doing: a moving picture's a screen, a little brighter than what's painted)
                const int own = (int)(256 * (p->fx == 3 ? own_k[2] : p->fx ? own_k[1] : own_k[0]));
                for (int k = 0; k < p->vc; k++, l += 3) {
                    uint32_t c4 = al;
                    for (int c = 0; c < 3; c++) {
                        const uint32_t x = (uint32_t)((l[c] > 127 ? 255 : l[c] * 2) * own >> 8);
                        c4 |= (x > 255 ? 255 : x) << (8 * c);
                    }
                    o[k] = c4;
                }
            } else {
                const uint32_t (*q)[256] = (const uint32_t (*)[256])lut[p->flicker ? 1 : 0];
                if (p->amb && !p->flicker && (am[0] | am[1] | am[2])) {
                    // (the ambient light in the surface's own colour, as World Tour's: the same on everything, it greyed
                    // the dark wood and the black amps)
                    const uint32_t (*b)[256] = (const uint32_t (*)[256])lut[2];
                    for (int k = 0; k < p->vc; k++, l += 3) {
                        const int m = p->amb[k];
                        uint32_t c0 = b[0][l[0]] + (uint32_t)(am[0] * m >> 7), c1 = b[1][l[1]] + (uint32_t)(am[1] * m >> 7), c2 = b[2][l[2]] + (uint32_t)(am[2] * m >> 7);
                        o[k] = (c0 > 255 ? 255 : c0) | (c1 > 255 ? 255 : c1) << 8 | (c2 > 255 ? 255 : c2) << 16 | al;
                    }
                } else
                    for (int k = 0; k < p->vc; k++, l += 3)
                        o[k] = q[0][l[0]] | q[1][l[1]] | q[2][l[2]] | al;
                for (int k = 0; p->fade && k < p->vc; k++)
                    o[k] = (o[k] & 0xffffffu) | (uint32_t)p->fade[k] << 24;
            }
            p->vb_col_old = true;
        }
#ifndef __vita__
        if (lutchk) {
            clock_gettime(CLOCK_MONOTONIC, &lt1);
            double tnew = (lt1.tv_sec - lt0.tv_sec) * 1e6 + (lt1.tv_nsec - lt0.tv_nsec) * 1e-3;
            long bad = 0, vs = 0;
            uint32_t sink = 0;
            static uint32_t tmp[65536];
            double told = 0;
            for (int i = 0; i < v->nparts; i++) {
                const V3Part * p = &v->parts[i];
                clock_gettime(CLOCK_MONOTONIC, &lt0);
                for (int k = 0; k < p->vc; k++) {
                    const uint8_t * l0 = p->light + k * 3, l[3] = {curve[l0[0]], curve[l0[1]], curve[l0[2]]};
                    int r = (l[0] * t[0] >> 8) + am[0], g = (l[1] * t[1] >> 8) + am[1], b = (l[2] * t[2] >> 8) + am[2];
                    if (p->glow && !p->fx && venue_glow_full)
                        r = g = b = 255;
                    if (p->flicker)
                        r = r * flicker_k >> 8, g = g * flicker_k >> 8, b = b * flicker_k >> 8;
                    tmp[k] = (uint32_t)(r > 255 ? 255 : r) | (uint32_t)(g > 255 ? 255 : g) << 8 | (uint32_t)(b > 255 ? 255 : b) << 16 |
                             (uint32_t)(p->alpha ? p->alpha : 255) << 24;
                }
                clock_gettime(CLOCK_MONOTONIC, &lt1);
                told += (lt1.tv_sec - lt0.tv_sec) * 1e6 + (lt1.tv_nsec - lt0.tv_nsec) * 1e-3;
                for (int k = 0; k < p->vc; k++)
                    bad += tmp[k] != p->col[k], sink ^= tmp[k];
                vs += p->vc;
            }
            fprintf(stderr, "lutchk t%.2f verts %ld wrong %ld new %.0f us old %.0f us %u\n", venue_t, vs, bad, tnew, told, sink & 1);
        }
#endif
    }
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
#ifdef GHV_CORE
    if (!v->join_tried)
        venue_join(v);
#endif
    int lo = 0, hi = 1 << 30;
#ifndef __vita__
    if (getenv("GHV_V3ONLY"))           // tests: only these parts ("a b"), to find one
        sscanf(getenv("GHV_V3ONLY"), "%d %d", &lo, &hi);
#endif
    bool culling = false;
    int in_pass = -1;
    // the glow pass: the room's occluders as their few big meshes (colour off), the parts left drawn one by one below
    static int occ_off = -1;
#ifndef __vita__
    if (occ_off < 0)
        occ_off = getenv("GHV_NOOCCJOIN") != NULL;       // tests: every part one by one, as before
#else
    occ_off = 0;
#endif
    bool occ_joined = venue_bloom && !occ_off && lo == 0;
    if (occ_joined && !v->occ_built)
        venue_occluders(v);
    occ_joined = occ_joined && v->nocc > 0;
    if (occ_joined) {
        gfx_color_write(false);
        for (int k = 0; k < v->nocc; k++) {
            const V3Occ * o = &v->occ[k];
            if (o->one_sided != culling)
                gfx_mesh_cull((culling = o->one_sided) ? 1 : 0);
            gfx_mesh_vbo(mv, NULL, o->vb_xyz, o->xyz, o->vb_uv, o->uv, 8, o->vb_col, o->col, o->vb_idx, o->idx, o->tc * 3);
        }
        gfx_color_write(true);
    }
    // the solid venue, then what's seen through (a window, a screen's overlay), then the beams of light over it (added on, drawn
    // last); the last two leave the depth alone
    // (what World Tour's material says is solid first, nothing of it cut or mixed; then what's cut out of its picture, each at
    // its own alpha; what's seen through from the farthest to the nearest, in the materials' own order)
    static struct { int i; float key; } seen[512];
    int nseen = 0, ref_now = -1;
    bool opaque = false, flames_over = false;
    for (int i = 0; i < v->nparts && !venue_bloom; i++) {
        const V3Part * p = &v->parts[i];
        if (p->glow || !p->alpha || nseen >= 512)
            continue;
        const float c[3] = {(p->lo[0] + p->hi[0]) * 0.5f, (p->lo[1] + p->hi[1]) * 0.5f, (p->lo[2] + p->hi[2]) * 0.5f};
        const float far = mv[3] * c[0] + mv[7] * c[1] + mv[11] * c[2] + mv[15];
        const float key = (p->mat ? p->mat->order : 0) * 1e4f - far;
        int at = nseen++;
        for (; at > 0 && seen[at - 1].key > key; at--)
            seen[at] = seen[at - 1];
        seen[at].i = i, seen[at].key = key;
    }
    for (int pass = fires_now == FIRES_ONLY ? P_GLOW : 0; pass < P_N; pass++) {
    if (pass == P_SEEN && v->shade && v->shade->tex && !venue_bloom) {
        // the band's shadows, over what's solid and under what's seen through
        const ShadeSet * s = v->shade;
        if (opaque)
            gfx_mesh_opaque((opaque = false));
        if (culling)
            gfx_mesh_cull((culling = false));
        gfx_blend(BLEND_SHADE);
        gfx_mesh_state(false, 0);
        gfx_mesh_bias(true);
        gfx_mesh_flat(mv, s->tex, RGBA((int)(s->k[0] * 255), (int)(s->k[1] * 255), (int)(s->k[2] * 255), 255), s->vb_xyz, s->xyz, s->vb_uv, s->uv, s->vb_idx, s->idx, s->n);
        gfx_mesh_bias(false);
        gfx_blend(BLEND_ALPHA);
        in_pass = -1;
    }
    if (pass == P_SEEN && v->shade && v->shade->mir && !venue_bloom) {
        // and the band and the lamps in the boards' lacquer
        const ShadeSet * s = v->shade;
        if (opaque)
            gfx_mesh_opaque((opaque = false));
        if (culling)
            gfx_mesh_cull((culling = false));
        gfx_blend(BLEND_ADD);
        gfx_mesh_state(false, 0);
        gfx_mesh_bias(true);
        gfx_mesh_flat(mv, s->mir, RGBA((int)(s->mk[0] * 255), (int)(s->mk[1] * 255), (int)(s->mk[2] * 255), 255), s->vb_xyz, s->xyz, s->vb_uv, s->uv, s->vb_mir, s->mir_idx, s->nm);
        gfx_mesh_bias(false);
        gfx_blend(BLEND_ALPHA);
        in_pass = -1;
    }
#ifdef GHV_CORE
    const bool joined = v->njoin && pass != P_SEEN && lo == 0 && hi == 1 << 30 && (!venue_bloom || pass == P_GLOW);
    for (int k = 0; k < v->njoin && joined && fires_now != FIRES_ONLY; k++) {
        V3Join * j = &v->join[k];
        int run[16][2];
        const int runs = j->pass == pass ? join_look(v, j, mv, rig && !venue_bloom, run, 16) : 0;
        if (!runs)
            continue;
        if (pass != in_pass) {
            in_pass = pass;
            if (opaque)
                gfx_mesh_opaque((opaque = false));
            if (pass == P_GLOW)
                gfx_blend(BLEND_ADD), gfx_mesh_state(false, 0.004f);
        }
        if (pass == P_SOLID && !opaque)
            gfx_mesh_opaque((opaque = true));
        if (pass == P_CUT && j->ref != ref_now)
            gfx_mesh_state(true, (ref_now = j->ref) / 255.0f);
        if (j->one_sided != culling)
            gfx_mesh_cull((culling = j->one_sided) ? 1 : 0);
        Tex * tex[32];
        for (int t = 0; t < j->ntex; t++)
            tex[t] = v->parts[j->tex[t]].tex;
        for (int r = 0; r < runs; r++)
            gfx_mesh_many(mv, tex, 0, j->ntex, j->vb_xyz, j->vb_uv, j->vb_col, j->vb_which, j->vb_idx, (size_t)run[r][0], run[r][1] - run[r][0]);
    }
#endif
    for (int at = 0; at < (pass == P_SEEN ? nseen : v->nparts); at++) {
        const int i = pass == P_SEEN ? seen[at].i : at;
        const V3Part * p = &v->parts[i];
#ifdef GHV_CORE
        if (joined && p->join)
            continue;
#endif
        const bool own_cut = p->mat && !p->fx;     // (flipbooks, the jumbotron, a venue without the table: cut as ever)
        const int its = p->glow ? P_GLOW : p->alpha ? P_SEEN : own_cut && p->mat->ref == 0 ? P_SOLID : P_CUT;
        if (i < lo || i > hi || its != pass || (occ_joined && venue_occluder(p)))
            continue;
        const bool flame = p->fx == 2 && p->arows > 1;
        if (fires_now && !venue_bloom && flame != (fires_now == FIRES_ONLY)) {
            fires_left += flame && !off_screen(mv, p->lo, p->hi);
            continue;
        }
#ifdef GHV_CORE
        V3Part * const s_ = &v->parts[i];
        if (off_screen(mv, s_->lo, s_->hi) || (venue_bloom && ((s_->live && !s_->glow && !s_->fx) || s_->fx == 4)))
            continue;
        const bool souped = soup_takes(p), s_dark = venue_bloom && ((!p->glow && !p->fx) || p->flicker || (p->fx == 1 && !p->glow));
        const uint32_t how = (uint32_t)pass << 24 | (uint32_t)p->one_sided << 16 | (uint32_t)(p->fx == 2 && p->arows > 1) << 17 | (uint32_t)s_dark << 18 | (uint32_t)(pass == P_CUT && own_cut ? p->mat->ref : 255);
        if (soup && soup->n && (!souped || soup->how != how))
            soup_out(mv);
#endif
        if (pass != in_pass) {
            in_pass = pass;
            if (opaque)
                gfx_mesh_opaque((opaque = false));
            if (pass >= P_SEEN) {
                gfx_blend(pass == P_GLOW ? BLEND_ADD : BLEND_ALPHA);
                gfx_mesh_state(false, 0.004f);
            }
        }
        if (pass == P_SOLID && !opaque)
            gfx_mesh_opaque((opaque = true));
        if (pass == P_CUT) {
            const int ref = own_cut ? p->mat->ref : 115;
            if (ref != ref_now)
                gfx_mesh_state(true, (ref_now = ref) / 255.0f);
        }
        V3Part * w = &v->parts[i];
        if (off_screen(mv, w->lo, w->hi))
            continue;                   // nothing of it in the picture (a close shot sees a corner of the venue)
        if (venue_bloom && w->live && !p->glow && !p->fx)
            continue;                   // (nor does what moves hide the glow behind it: a draw more each)
#ifndef __vita__
        if (lo > 0 || hi < (1 << 30)) {
            static int said[512];
            if (i < 512 && !said[i]++)
                plat_log("v3part %d: glow %d flicker %d fx %d alpha %d vc %d col0 %08x light0 %d %d %d", i, p->glow, p->flicker, p->fx, p->alpha,
                         p->vc, p->vc ? p->col[0] : 0, p->vc ? p->light[0] : 0, p->vc ? p->light[1] : 0, p->vc ? p->light[2] : 0);
        }
#endif
        if (rig && w->lamp && w->lit_as != v->lit_now && !venue_bloom)
            lamp_part(v, w);
#ifdef GHV_CORE
        if (souped)
            ;                           // (never in a buffer of its own)
        else
#endif
        if (!w->vb_tried) {
            w->vb_tried = true;
            w->vb_xyz = gfx_vbo(w->xyz, (size_t)w->vc * 12, false);
            w->vb_uv = gfx_vbo(w->uv, (size_t)w->vc * 8, false);
            w->vb_col = gfx_vbo(w->col, (size_t)w->vc * 4, false);
            w->vb_idx = gfx_vbo(w->idx, (size_t)w->tc * 6, true);
            w->vb_col_old = false;
        } else if (w->vb_col_old) {
            gfx_vbo_update(w->vb_col, w->col, (size_t)w->vc * 4);
            w->vb_col_old = false;
        }
        if (!venue_bloom && venue_sway(v, w, CW[0], CW[1]) && w->vb_xyz)
            gfx_vbo_update(w->vb_xyz, w->xyz, (size_t)w->vc * 12);
        if (venue_fx_uv(w) && w->vb_uv)
            gfx_vbo_update(w->vb_uv, w->uv, (size_t)w->vc * 8);
        // the disc's front faces wind anticlockwise on the screen here
        if (p->one_sided != culling)
            gfx_mesh_cull((culling = p->one_sided) ? 1 : 0);
        bool feed = p->fx == 3 && venue_feed;
        // (no live picture - the Vita's lighter modes, the screen in its own picture: switched off, not World Tour's
        // test card, which was the colour bars behind the drummer at Tesla's Coil)
        static Tex * off;
        if (p->fx == 3 && !venue_feed && !off) {
            static const uint8_t dark[4] = {14, 16, 22, 255};
            off = tex_rgba(dark, 1, 1, 0);
        }
        Tex * own = p->fx == 3 && !venue_feed && off ? off : p->tex;
        // (blooming: what doesn't light itself only hides what's behind it)
        // (a flipbook - goth's stained glass, a poster's frames - is a picture, lit as the room is: blooming, doubled
        // twice with nothing taken off, the window behind the drummer was a white sheet over half the screen)
        static int fxbloom = -1;
#ifndef __vita__
        if (fxbloom < 0)
            fxbloom = getenv("GHV_FXBLOOM") != NULL;    // tests: flipbooks bloom as before
#else
        fxbloom = 0;
#endif
        if (venue_bloom && p->fx == 4)
            continue;                   // (paper: it doesn't light itself)
        // (nor the big screen: a picture too - four times over, scifi's was a white hole behind the drummer)
        bool dark = venue_bloom && ((!p->glow && !p->fx) || p->flicker || ((p->fx == 1 || p->fx == 3) && !p->glow && !fxbloom));
#ifdef GHV_CORE
        if (dark && !souped)
#else
        if (dark)
#endif
            gfx_color_write(false);
        if (feed)
            gfx_tex_flip(true);
        const bool over = flame;
        if (over != flames_over)        // (fire: each of its sheets over the one behind, not added to it: added, a few were flat yellow)
            gfx_blend((flames_over = over) ? BLEND_ALPHA : BLEND_ADD);
        const uint32_t * cols = p->col;
        static uint32_t dim[1024];
        if (over && venue_bloom && p->vc <= 1024) {
            // (and little of it into the glow: four times over and laid on again, a flame that fills the picture was yellow whatever was in it)
            for (int k = 0; k < p->vc; k++)
                dim[k] = (p->col[k] >> 3 & 0x1f1f1f) | (p->col[k] & 0xff000000u);
            cols = dim;
        } else if (over && fires_k < 0.995f && p->vc <= 1024) {
            const uint32_t m = (uint32_t)(256 * fires_k);
            for (int k = 0; k < p->vc; k++) {
                const uint32_t c = p->col[k];
                dim[k] = ((c & 0xff00ffu) * m >> 8 & 0xff00ffu) | ((c & 0xff00u) * m >> 8 & 0xff00u) | (c & 0xff000000u);
            }
            cols = dim;
        }
#ifdef GHV_CORE
        if (souped) {
            soup_in(v, p, cols, own, w->live && !w->piece ? v->live[w->live - 1].M : NULL, mv);
            soup->how = how, soup->dark = dark;
            continue;
        }
#endif
        // (what moves whole: where it is now)
        float own_mv[16];
        const float * at_mv = mv;
        if (w->live && !w->piece) {
            const float * L = v->live[w->live - 1].M;
            for (int r = 0; r < 4; r++) {
                for (int k = 0; k < 3; k++)
                    own_mv[k * 4 + r] = mv[r] * L[k] + mv[4 + r] * L[4 + k] + mv[8 + r] * L[8 + k];
                own_mv[12 + r] = mv[r] * L[3] + mv[4 + r] * L[7] + mv[8 + r] * L[11] + mv[12 + r];
            }
            at_mv = own_mv;
        }
        int part[PART_RUNS][2];
        const int nrun = part_shown(v, p, part);
        for (int k = 0; k < nrun; k++)
            gfx_mesh_vbo_run(at_mv, feed ? venue_feed : own, w->vb_xyz, p->xyz, w->vb_uv, p->uv, 8, cols == p->col ? w->vb_col : 0, cols, w->vb_idx, p->idx, (size_t)part[k][0],
                             part[k][1] - part[k][0]);
        if (feed)
            gfx_tex_flip(false);
        if (dark)
            gfx_color_write(true);
    }
#ifdef GHV_CORE
    soup_out(mv);
#endif
    }
    if (opaque)
        gfx_mesh_opaque(false);
    gfx_mesh_cull(0);
    gfx_blend(BLEND_ALPHA);
    gfx_mesh_state(true, 0.45f);
#ifndef __vita__
    static int vlog = -1;
    if (vlog < 0)
        vlog = getenv("GHV_VENUELOG") != NULL;          // tests: the venue's parts and triangles in the picture
    if (vlog && !venue_bloom) {
        int nd = 0, nt = 0, nv = 0;
        for (int i = 0; i < v->nparts; i++)
            if (!off_screen(mv, v->parts[i].lo, v->parts[i].hi))
                nd++, nt += v->parts[i].tc, nv += v->parts[i].vc;
        fprintf(stderr, "venuelog %d of %d tris %d verts %d\n", nd, v->nparts, nt, nv);
    }
#endif
}

// World Tour's beams (its lightshow's housings, lightshow.c): a cone each from the lamp along its beam, added on, its
// edges soft (brighter where it faces the lens, as the volume's 2D soft edge does) and fading at both ends (the
// falloff_topandbottom texture); the depth tested, not written
void venue3d_draw_beams(const Band3DDraw * cam, const float (*pos)[3], const float (*dir)[3], const float (*rad)[3],
                        const float (*col)[3], int n)
{
    // every beam in one draw (they were a draw each: on the Vita each draw is its own setup), the ring's angles worked
    // out once
    enum { SEG = 14, RINGS = 4, VB = SEG * RINGS, IB = SEG * (RINGS - 1) * 6, MAXB = 256 };
    static const float along[RINGS] = {0, 0.1f, 0.55f, 1}, fade[RINGS] = {0.25f, 1, 0.5f, 0};
    static float xyz[MAXB * VB * 3];
    static float uv[MAXB * VB * 2];
    static uint32_t c4[MAXB * VB];
    static uint16_t idx[MAXB * IB];
    static float ring_c[SEG], ring_s[SEG];
    static int idx_beams;               // beams whose indices are already written
    if (!ring_c[0]) {
        for (int k = 0; k < SEG; k++)
            ring_c[k] = cosf((float)k / SEG * 6.2831853f), ring_s[k] = sinf((float)k / SEG * 6.2831853f);
        for (int i = 0; i < MAXB * VB; i++)
            uv[i * 2] = uv[i * 2 + 1] = 0.5f;
    }
    if (n > MAXB)
        n = MAXB;
    // (the glow's pass and the picture's have the same beams through the same lens: worked out in the first, only its strength
    // different in the second)
    static float was[MAXB][12], was_mv[16], full[MAXB * VB], was_deep;
    static int was_n = -1, was_m;
    for (; idx_beams < n; idx_beams++) {
        uint16_t * o = idx + idx_beams * IB, base = (uint16_t)(idx_beams * VB);
        for (int r = 0; r + 1 < RINGS; r++)
            for (int k = 0; k < SEG; k++) {
                uint16_t a = (uint16_t)(base + r * SEG + k), b = (uint16_t)(base + r * SEG + (k + 1) % SEG);
                uint16_t t6[6] = {a, b, (uint16_t)(b + SEG), a, (uint16_t)(b + SEG), (uint16_t)(a + SEG)};
                memcpy(o, t6, sizeof(t6));
                o += 6;
            }
    }
    float mv[16], CW[3][3];
    camera(cam, false, mv, CW);
    for (int k = 0; k < 16; k++)
        if (!isfinite(mv[k]))
            return;                     // (a lens nowhere: nothing to work out, and the grid below is found by it)
    bool same = n == was_n && !memcmp(mv, was_mv, sizeof(mv));
    for (int b = 0; b < n; b++) {
        float in[12];
        memcpy(in, pos[b], 12), memcpy(in + 3, dir[b], 12), memcpy(in + 6, rad[b], 12), memcpy(in + 9, col[b], 12);
        if (same && memcmp(in, was[b], sizeof(in)))
            same = false;
        if (!same)
            memcpy(was[b], in, sizeof(in));
    }
    memcpy(was_mv, mv, sizeof(mv));
    was_n = n;
    // the lens in the stage's axes
    float cp, sp, cy, sy;
    turn_sc(cam->cam_pitch, &sp, &cp), turn_sc(cam->cam_yaw, &sy, &cy);
    float f[3] = {-sy * cp, -sp, -cy * cp}, eye[3];
    for (int c = 0; c < 3; c++)
        eye[c] = -cam->pos[c] - f[c] * cam->cam_dist;
    // How deep they lie over each other in the picture, on a coarse grid of it, and all of them turned down together where
    // that's past what a picture holds: a chorus' whole rig on the beat, seen from the back of the room, was thirty
    // shafts on one spot - with the bloom on top, a white hole where the band stands
    float deep = 0, turn = 1;
    {
        enum { GW = 16, GH = 9 };
        static float sum[GW * GH];
        memset(sum, 0, sizeof(sum));
        for (int b = 0; b < n && !same; b++) {
            float lum = fmaxf(col[b][0], fmaxf(col[b][1], col[b][2])), len = rad[b][2];
            int last = -1;
            for (int k = 1; k <= 12 && lum > 0.02f; k++) {
                float t = k / 13.0f, p[3], q[4];
                for (int c = 0; c < 3; c++)
                    p[c] = pos[b][c] + dir[b][c] * len * t;
                for (int c = 0; c < 4; c++)
                    q[c] = mv[c] * p[0] + mv[4 + c] * p[1] + mv[8 + c] * p[2] + mv[12 + c];
                if (q[3] < 0.05f)
                    continue;
                float x = q[0] / q[3], y = q[1] / q[3];
                if (x < 0 || y < 0 || x >= SCREEN_W || y >= SCREEN_H)
                    continue;
                int g = (int)(y * GH / SCREEN_H) * GW + (int)(x * GW / SCREEN_W);
                if (g == last)
                    continue;
                last = g;
                float wide = 2 * (rad[b][0] + (rad[b][1] - rad[b][0]) * t) * cam->ppm / q[3] / (SCREEN_W / (float)GW);
                sum[g] += lum * 2 * beam_k * (wide < 1 ? wide : 1) * (1 - 0.6f * t);
                deep = fmaxf(deep, sum[g]);
            }
        }
        deep = was_deep = same ? was_deep : deep;
        static float most = -1;
        if (most < 0) {
            most = 0.65f;
#ifndef __vita__
            if (getenv("GHV_BEAMSUM"))
                most = (float)atof(getenv("GHV_BEAMSUM"));      // tests (99: no limit, as before)
#endif
        }
        if (deep > most)
            turn = most / deep;
        // the glow pass: World Tour's takes 0.2 off before it turns what's left up five times, so that a beam's haze glows
        // little and only its heart much. Ours has no taking off, and four times a haze of a quarter was solid white
        // (goth's stage from the side: a white hole where the soft shafts are). Fainter there does the same
        if (venue_bloom) {
            static float faint = -1;
            if (faint < 0) {
                faint = 0.35f;
#ifndef __vita__
                if (getenv("GHV_BEAMGLOW"))
                    faint = (float)atof(getenv("GHV_BEAMGLOW"));    // tests (1: as before)
#endif
            }
            turn *= faint;
        }
#ifndef __vita__
        static int said;
        if (getenv("GHV_BEAMLOG") && said++ % 10 == 0)
            plat_log("beams: %d, %.2f deep, x%.2f", n, deep, turn);
#endif
    }
    int m = same ? was_m : 0;           // the ones worth drawing: lit, and in the picture
    for (int b = 0; b < n && !same; b++) {
        const float * P = pos[b], * D = dir[b];
        // (a dark lamp adds nothing, nor does a cone out of the picture: 56 corners each worked out, three times a frame)
        bool skip = (int)(col[b][0] * 255) <= 0 && (int)(col[b][1] * 255) <= 0 && (int)(col[b][2] * 255) <= 0;
        if (!skip) {
            float lo[3], hi[3], r = fmaxf(fmaxf(rad[b][0], 0.04f), rad[b][1]);
            for (int c = 0; c < 3; c++) {
                float e = P[c] + D[c] * rad[b][2];
                lo[c] = fminf(P[c], e) - r;
                hi[c] = fmaxf(P[c], e) + r;
            }
            skip = off_screen(mv, lo, hi);
        }
#ifndef __vita__
        static int all = -1;
        if (all < 0)
            all = getenv("GHV_BEAMALL") != NULL;        // tests: every one, as before
        const bool would = skip;
        if (all)
            skip = false;
        static long seen, cut, wrong;
        seen++, cut += would;
#endif
        if (skip)
            continue;
        // two axes across the beam
        float u[3] = {D[1], -D[0], 0};
        if (fabsf(D[2]) > 0.9f)
            u[0] = 0, u[1] = D[2], u[2] = -D[1];
        float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        for (int c = 0; c < 3; c++)
            u[c] /= ul;
        float w[3] = {D[1] * u[2] - D[2] * u[1], D[2] * u[0] - D[0] * u[2], D[0] * u[1] - D[1] * u[0]};
        float r0 = fmaxf(rad[b][0], 0.04f), r1 = fmaxf(rad[b][1], r0), len = rad[b][2];
        uint32_t rgb = 0;
        for (int c = 0; c < 3; c++) {
            int x = (int)(col[b][c] * 255);
            rgb |= (uint32_t)(x > 255 ? 255 : x) << (8 * c);
        }
        for (int r = 0; r < RINGS; r++) {
            float t = along[r], radius = r0 + (r1 - r0) * t;
            for (int k = 0; k < SEG; k++) {
                int vi = m * VB + r * SEG + k;
                float nrm[3], * v = xyz + vi * 3;
                for (int c = 0; c < 3; c++) {
                    nrm[c] = u[c] * ring_c[k] + w[c] * ring_s[k];
                    v[c] = P[c] + D[c] * len * t + nrm[c] * radius;
                }
                float e[3] = {eye[0] - v[0], eye[1] - v[1], eye[2] - v[2]};
                float el2 = e[0] * e[0] + e[1] * e[1] + e[2] * e[2] + 1e-10f;
                float dn = nrm[0] * e[0] + nrm[1] * e[1] + nrm[2] * e[2];
                // (fainter, and gone where it passes the lens: thirty of them at 0.55 a face, near and far side added,
                // came out as solid yellow and green slabs across the band - the user: "lightning still fucked")
                float el = sqrtf(el2), near = (el - 1.5f) / 3.5f;
                near = near < 0 ? 0 : near > 1 ? 1 : near;
                float face = dn * dn / el2;     // (squared again: a shaft with soft edges, not a cloud the cone's width)
                full[vi] = fade[r] * face * face * beam_k * near * near * 255;
                c4[vi] = rgb;
            }
        }
#ifndef __vita__
        if (would && rgb) {
            // tests (GHV_BEAMALL): one left out for being out of the picture must have every corner past one same edge of it
            int out[5] = {0};
            for (int k = 0; k < VB; k++) {
                const float * q = xyz + (m * VB + k) * 3;
                float W = mv[3] * q[0] + mv[7] * q[1] + mv[11] * q[2] + mv[15];
                float X = mv[0] * q[0] + mv[4] * q[1] + mv[8] * q[2] + mv[12], Y = mv[1] * q[0] + mv[5] * q[1] + mv[9] * q[2] + mv[13];
                out[0] += W <= 0;
                out[1] += X < 0, out[2] += X > SCREEN_W * W, out[3] += Y < 0, out[4] += Y > SCREEN_H * W;
            }
            if (out[0] < VB && out[1] < VB && out[2] < VB && out[3] < VB && out[4] < VB)
                wrong++;
        }
        if (seen % 20000 == 0 && all)
            plat_log("beams: %ld of %ld could be left out, %ld wrongly", cut, seen, wrong);
#endif
        m++;
    }
    was_m = m;
    for (int i = 0; i < m * VB; i++) {
        const int A = (int)(full[i] * turn);
        c4[i] = (c4[i] & 0xffffffu) | (uint32_t)(A > 255 ? 255 : A) << 24;
    }
    if (n > 0) {                        // (none left to draw: what's drawn next still finds the states it did)
        gfx_blend(BLEND_ADD);
        gfx_mesh_state(false, 0.0f);
        if (m > 0)
            gfx_mesh_xf(mv, NULL, xyz, uv, 8, c4, idx, m * IB);
        gfx_blend(BLEND_ALPHA);
        gfx_mesh_state(true, 0.45f);
    }
}

// Whether the line from + d t meets a box between t0 and t1, 1 / d (inv, 0: it doesn't go that way) worked out once for all the boxes it's tried on: a hair generous, the
// triangles in it have the last word
static inline bool ray_box(const float from[3], const float inv[3], const float lo[3], const float hi[3], float t0, float t1)
{
    for (int a = 0; a < 3; a++) {
        if (inv[a] == 0) {
            if (from[a] < lo[a] || from[a] > hi[a])
                return false;
            continue;
        }
        const float ta = (lo[a] - from[a]) * inv[a], tb = (hi[a] - from[a]) * inv[a], n = ta < tb ? ta : tb, x = ta < tb ? tb : ta;
        t0 = n > t0 ? n : t0;
        t1 = x < t1 ? x : t1;
    }
    return t0 <= t1 + 1e-5f;
}

// How far along the way between two places on the stage (its axes) the venue first stands, near..0.9; 1: nowhere. any:
// the first found will do. A song asks this two thousand times as it loads, of parts of thousands of triangles: a box
// for each few of them first, and one for each few of those boxes
#define RUN_TRIS 16
#define RUN_RUNS 16

// a stretch of a part's triangles, from t0 up to t1: whichever the line meets first (any: whichever's come to first), when it's before best
static float tris_hit(const V3Part * p, int t0, int t1, const float from[3], const float d[3], float near, float best, bool any)
{
    for (int t = t0; t < t1; t++) {
        const float * a = p->xyz + p->idx[t * 3] * 3, * b = p->xyz + p->idx[t * 3 + 1] * 3, * c = p->xyz + p->idx[t * 3 + 2] * 3;
        float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float h[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
        if (det > -1e-7f && det < 1e-7f)
            continue;
        float f = 1 / det, s[3] = {from[0] - a[0], from[1] - a[1], from[2] - a[2]};
        float u = f * (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]);
        if (u < 0 || u > 1)
            continue;
        float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        float w = f * (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]);
        if (w < 0 || u + w > 1)
            continue;
        float k = f * (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]);
        if (k > near && k < 0.9f && k < best) {
            best = k;               // short of them: the last tenth is their own stand, their monitor
            if (any)
                return best;
        }
    }
    return best;
}

// each few triangles' box, then each few boxes' (after them)
static void part_runs(V3Part * p)
{
    const int nr = (p->tc + RUN_TRIS - 1) / RUN_TRIS, nb = (nr + RUN_RUNS - 1) / RUN_RUNS;
    p->runs = malloc((size_t)(nr + nb) * 24);
    if (!p->runs)
        return;
    for (int t = 0; t < p->tc; t++) {
        float * r = p->runs + t / RUN_TRIS * 6;
        for (int k = 0; k < 3; k++)
            for (int c = 0; c < 3; c++) {
                // (a hair over: a flat floor's box has no height, and rounding would miss it)
                float x = p->xyz[p->idx[t * 3 + k] * 3 + c], e = 0.001f + fabsf(x) * 1e-5f;
                bool first = t % RUN_TRIS == 0 && k == 0;
                r[c] = first || x - e < r[c] ? x - e : r[c];
                r[c + 3] = first || x + e > r[c + 3] ? x + e : r[c + 3];
            }
    }
    for (int i = 0; i < nr; i++) {
        const float * r = p->runs + i * 6;
        float * b = p->runs + (nr + i / RUN_RUNS) * 6;
        for (int c = 0; c < 3; c++) {
            b[c] = i % RUN_RUNS == 0 || r[c] < b[c] ? r[c] : b[c];
            b[c + 3] = i % RUN_RUNS == 0 || r[c + 3] > b[c + 3] ? r[c + 3] : b[c + 3];
        }
    }
}

static float venue3d_hit(const Venue3D * v, const float from[3], const float to[3], float near, bool any)
{
    float best = 1;
    if (!v)
        return best;
    float d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]}, inv[3];
    for (int a = 0; a < 3; a++)
        inv[a] = fabsf(d[a]) < 1e-9f ? 0 : 1 / d[a];
    // (what stood in the last one's way first, when any will do: most of these are asked side by side)
    static const V3Part * last;
    static const Venue3D * last_of;
    static int last_run;
    if (any && last && last_of == v && !last->live && !(last->mat && (last->glow || last->alpha))) {
        const int t0 = last_run * RUN_TRIS, t1 = t0 + RUN_TRIS < last->tc ? t0 + RUN_TRIS : last->tc;
        const float k = tris_hit(last, t0, t1, from, d, near, best, true);
        if (k < 1)
            return k;
    }
    for (int i = 0; i < v->nparts; i++) {
        V3Part * p = &v->parts[i];
        if (p->live || (p->mat && (p->glow || (any && p->alpha))))
            continue;                   // (a beam of light stops nothing, nor what's never in the one place, nor does a window what looks through it)
        // the box first (the part of the line the triangles are judged on)
        if (!ray_box(from, inv, p->lo, p->hi, near, 0.9f))
            continue;
        if (!p->runs && p->tc > RUN_TRIS)
            part_runs(p);
        const int nr = (p->tc + RUN_TRIS - 1) / RUN_TRIS;
        for (int r = 0; r < nr; r++) {
            if (p->runs) {
                if (r % RUN_RUNS == 0 && nr > RUN_RUNS && !ray_box(from, inv, p->runs + (nr + r / RUN_RUNS) * 6, p->runs + (nr + r / RUN_RUNS) * 6 + 3, near, 0.9f)) {
                    r += RUN_RUNS - 1;
                    continue;
                }
                if (!ray_box(from, inv, p->runs + r * 6, p->runs + r * 6 + 3, near, 0.9f))
                    continue;
            }
            const int t0 = r * RUN_TRIS, t1 = t0 + RUN_TRIS < p->tc ? t0 + RUN_TRIS : p->tc;
            const float was = best;
            best = tris_hit(p, t0, t1, from, d, near, best, any);
            if (any && best < was) {
                last = p, last_of = v, last_run = r;
                return best;
            }
        }
    }
    return best;
}

// whether the venue stands between two places on the stage (its axes): a camera there wouldn't see who it's on
bool venue3d_blocked(const Venue3D * v, const float from[3], const float to[3])
{
    return venue3d_hit(v, from, to, 0.02f, true) < 0.9f;
}

// the first thing under a place on the stage, down to bottom: its height, -1e9 when there's none
float venue3d_floor(const Venue3D * v, float x, float z, float top, float bottom)
{
    const float from[3] = {x, top, z}, to[3] = {x, bottom, z};
    float k = venue3d_hit(v, from, to, 0.0005f, false);
    if (k <= 0.02f && venue3d_hit(v, from, to, 0.02f, true) >= 0.9f)
        return -1e9f;               // (only something right at the start: no floor)
    // (k / 0.9, in steps of a 512th: where halving the way nine times with venue3d_blocked found it, ten times the work;
    // the crowd and the light on the floor were set up on that)
    return k < 0.9f ? bottom + floorf((1 - k / 0.9f) * 512) / 512 * (top - bottom) : -1e9f;
}

// and exactly (venue3d_floor's is up to a ninth of the way too low): what somebody's feet are put on
float venue3d_ground(const Venue3D * v, float x, float z, float top, float bottom)
{
    const float from[3] = {x, top, z}, to[3] = {x, bottom - (top - bottom) * 0.112f, z}, k = venue3d_hit(v, from, to, 0.0005f, false);
    return k < 0.9f ? top - k * (top - to[1]) : -1e9f;
}

// ------------------------------------------------------------------------------- a song's posed loop, kept
// Posing a song's own loop takes a Vita seconds at the song's start (the singer's search for the mouth's stretch, 48
// steps x 3 strums and the fret hand at each): kept on the card once posed (<data>/tmp/songpose/), for this build only,
// the newest 30
#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif
uint32_t band3d_song_hash(const char * song)
{
    uint32_t h = 2166136261u;
    for (const char * k = song; *k; k++)
        h = (h ^ (uint8_t)*k) * 16777619u;
    return h;
}

static void songpose_path(char * out, size_t n, const char * rocker, const char * song, int nf, int nbones, size_t lb)
{
    snprintf(out, n, "%stmp/songpose/%s_%08x_%d_%d_%u.pose", plat_data_dir(), rocker, (unsigned)band3d_song_hash(song), nf, nbones, (unsigned)lb);
}

static bool songpose_read(const char * path, float * mats, size_t ab, float * lay, size_t lb)
{
    FILE * f = fopen(path, "rb");
    if (!f)
        return false;
    uint32_t h[2] = {0, 0};
    bool ok = fread(h, 4, 2, f) == 2 && h[0] == 0x31504753u && h[1] == (uint32_t)GHV_BUILD && fread(mats, 1, ab, f) == ab &&
              (!lb || fread(lay, 1, lb, f) == lb);
    fclose(f);
    return ok;
}

static void songpose_write(const char * path, const float * mats, size_t ab, const float * lay, size_t lb)
{
    char dir[600];
    snprintf(dir, sizeof(dir), "%stmp/songpose/", plat_data_dir());
    dl_mkdirs(dir);
    // the newest 30: the oldest out (and any from another build)
    DIR * d = opendir(dir);
    if (d) {
        char oldest[700] = "";
        time_t ot = 0;
        int n = 0;
        struct dirent * e;
        while ((e = readdir(d))) {
            if (!strstr(e->d_name, ".pose"))
                continue;
            char p[700];
            snprintf(p, sizeof(p), "%s%s", dir, e->d_name);
            struct stat st;
            if (stat(p, &st) != 0)
                continue;
            n++;
            if (!oldest[0] || st.st_mtime < ot)
                snprintf(oldest, sizeof(oldest), "%s", p), ot = st.st_mtime;
        }
        closedir(d);
        if (n >= 30 && oldest[0])
            remove(oldest);
    }
    char tmp[700];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    FILE * f = fopen(tmp, "wb");
    if (!f)
        return;
    uint32_t h[2] = {0x31504753u, (uint32_t)GHV_BUILD};
    bool ok = fwrite(h, 4, 2, f) == 2 && fwrite(mats, 1, ab, f) == ab && (!lb || fwrite(lay, 1, lb, f) == lb);
    if (fclose(f) != 0 || !ok)
        remove(tmp);
    else {
        remove(path);
        rename(tmp, path);
    }
}

// World Tour's own loop for this song (the import keeps each rocker's rig and the songs' clips, disc/band3d/song): the
// guitarist and the bassist posed again from it at the song's start, at its tempo, as World Tour has each song. No
// loop for it, or another song: the model's own loop back
void band3d_song(Band3D * m, const char * rocker, const char * song)
{
    if (!m || !rocker)
        return;
    if (!song)
        song = "";
#ifndef __vita__
    if (getenv("GHV_NOSONGLOOP"))
        song = "";                      // tests: the model's own loop in every song
#endif
    if (!strcmp(m->song, song))
        return;
    band3d_release(m);                  // (the worker done with its frames first)
    if (m->mats_own) {
        free(m->mats);
        m->mats = m->mats_own;
        m->mats_own = NULL;
        m->nframes = m->nframes_own;
    }
    if (m->layer_own) {
        free(m->layer[0]);
        m->layer[0] = m->layer_own;
        m->layer_own = NULL;
        m->lg = m->lg_own;
    }
    snprintf(m->song, sizeof(m->song), "%s", song);
    int role = !strncmp(rocker, "guitarist_", 10) ? 2 : !strncmp(rocker, "bassist_", 8) ? 3 : !strncmp(rocker, "vocalist_", 9) ? 1 : -1;
    if (role >= 2 && song[0] && disc_band_dir()) {
        char rp[800];
        snprintf(rp, sizeof(rp), "%ssong/%s.rig", disc_band_dir(), rocker);
        size_t rn = 0;
        const uint8_t * rig = disc_small(rp, &rn);
        int32_t h[4];
        if (rig && rn >= sizeof(h) && !memcmp(rig, "RIG1", 4))
            memcpy(h, rig, sizeof(h)), m->female = h[3] != 0;
    }
    // (and Ozzy keeps his own: World Tour gives him his own moves, a handheld mic and no stand - the songs' singing
    // loops are stand singers', and put a stand through him with the mic away from his mouth)
    // (every singer: their own moves with a handheld mic, as Ozzy - side by side, the songs' stand-singing loops threw
    // their arms out with the mic away from their mouths, for all six compared)
    if (!song[0] || role < 0 || role == 1)
        return;
    // a guitarist's or bassist's loop at 48 steps a bar (every third of World Tour's frames), when the model's own is
    // the usual 16-step one; a singer's as the model has it
    // (its fret-hand layers as many as its steps: the import's layout, 4 places along the neck x one hand shape)
    int nf = role >= 2 && m->nframes == 64 && (!m->lbones || (m->lg == 16 && m->lp == 4 && m->lc == 1)) ? 48 * 3 + 16
             : role == 1 && m->nframes == 64 ? 64 + 7 * 32      // the singer: eight bars of the song's singing, not one
                                             : m->nframes;
#ifndef __vita__
    if (getenv("GHV_STEPS16") && role >= 2 && nf == 48 * 3 + 16)
        nf = 16 * 3 + 16;               // tests: the old 16 steps
#endif
    int lg = role >= 2 && nf >= 64 && (nf - 16) % 3 == 0 ? (nf - 16) / 3 : m->lg;
    size_t ab = (size_t)nf * m->nbones * 12 * sizeof(float);
    size_t lb = m->lbones ? (size_t)m->lbones * lg * m->lp * m->lc * 12 * sizeof(float) : 0;
    float * mats = malloc(ab), * lay = lb ? malloc(lb) : NULL;
    bool ok = mats && (!lb || lay);
    int64_t t0 = plat_now_us();
    // (a woman's loops are the female struct's: the rig knows its own skeleton, the model whether it's a woman's)
    char cache[800];
    songpose_path(cache, sizeof(cache), rocker, song, nf, m->nbones, lb);
    bool cached = ok && GHV_BUILD > 0 && songpose_read(cache, mats, ab, lay, lb);
    ok = ok && (cached || disc_song_frames(rocker, song, role, m->female, m->nbones, nf, m->lbone, m->lbones, mats, lay));
    if (ok && !cached && GHV_BUILD > 0)
        songpose_write(cache, mats, ab, lay, lb);
    if (!ok) {
        free(mats);
        free(lay);
        return;
    }
    m->nframes_own = m->nframes;
    m->nframes = nf;
    if (lay) {
        m->lg_own = m->lg;
        m->lg = lg;                     // (before mark_loop, which walks the layers by it)
    }
    if (m->centred) {
        // on the singer's mark as the model's own loop is (the alt loop's way): the hips brought back over the
        // loops' middle, what never moves (the mic stand) where the own loop has it
        int hb = 1 < m->nbones ? 1 : 0;
        int still_n = m->nframes > 48 ? 48 : m->nframes;
        // the whole loop moved together, by one amount (its hips' middle over the own loop's): the body, the hands and
        // the mic and its stand as World Tour's clip has them. Pulling each frame's body back while the stand stayed
        // put took the singer away from the mic their hands held, and the mic out of their hands
        double sx = 0, sz = 0;
        for (int f = 0; f < m->nframes; f++) {
            float x, z;
            hips_at(mats + ((size_t)f * m->nbones + hb) * 12, m->steady, &x, &z);
            sx += x;
            sz += z;
        }
        float ox = (float)(sx / m->nframes) - m->centre[0], oz = (float)(sz / m->nframes) - m->centre[1];
        (void)still_n;
        for (int f = 0; f < m->nframes; f++) {
            float * F = mats + (size_t)f * m->nbones * 12;
            for (int bn = 0; bn < m->nbones; bn++) {
                F[bn * 12 + 3] -= ox;
                F[bn * 12 + 11] -= oz;
            }
        }
    }
    if (!m->centred && m->lbones)
        mark_loop(m, mats, m->nframes, lay, NULL, NULL, 0);
    m->mats_own = m->mats;
    m->mats = mats;
    if (lay) {
        m->layer_own = m->layer[0];
        m->layer[0] = lay;
    }
    m->have_prev = false;
    m->legs_ok = 0;                 // (where these frames stand)
#ifndef __vita__
    if (getenv("GHV_LOOPDUMP") && strstr(rocker, getenv("GHV_LOOPDUMP")) && m->nbones > 112)
        for (int f = 0; f < m->nframes; f++) {
            const float * F = m->mats + (size_t)f * m->nbones * 12;
            fprintf(stderr, "loop %s f%d hips %.3f %.3f %.3f guitar %.3f %.3f %.3f rhand %.3f %.3f %.3f\n", rocker, f, F[12 + 3], F[12 + 7],
                    F[12 + 11], F[112 * 12 + 3] - F[12 + 3], F[112 * 12 + 7] - F[12 + 7], F[112 * 12 + 11] - F[12 + 11],
                    F[14 * 12 + 3] - F[112 * 12 + 3], F[14 * 12 + 7] - F[112 * 12 + 7], F[14 * 12 + 11] - F[112 * 12 + 11]);
        }
#endif
    plat_log("band3d: %s plays %s's own loop (%d ms)", rocker, song, (int)((plat_now_us() - t0) / 1000));
}
