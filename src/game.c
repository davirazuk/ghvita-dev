#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "bakefs.h"
#include "arcade.h"
#include "backing.h"
#include "game.h"
#include "player.h"
#include "achieve.h"
#include "vocals.h"
#include "replay.h"
#include "res.h"
#include "disc.h"
#include "ownshots.h"
#include "alive.h"
#include "ambient.h"
#include "stagefx.h"
#include "cards.h"
#include "wtcam.h"
#include "lightshow.h"
#include "wtcrowd.h"
#ifndef __vita__
#include <SDL2/SDL.h>
#endif
#include "audio.h"
#include "whammybar.h"
#include "cues.h"

// seconds early or late a note can still be hit: Guitar Hero 3's own by default (below); Options can widen or narrow it
// the others, either way: Normal 85 ms, Strict 70, Lenient 110, Pro 55
// a finger on glass is less exact than a button, and the screen reports it a little late: a third wider for touch
// the Tour's pedals and bosses, on the song being played (game_set_mods): neutral everywhere else
GameMods gmods = {1, 1, 1, 1, 1, 0, false, 0, 1, 1, 1};
#define WINDOW_K (gmods.window_k * (game_touch_pads ? 1.35 : 1.0))
#define WINDOW (WINDOW_K * (cfg.hit_window == 1 ? 0.070 : cfg.hit_window == 2 ? 0.110 : cfg.hit_window == 3 ? 0.055 : cfg.hit_window == 4 ? 0.100 : 0.085))
extern bool game_touch_pads;
// strummed this frame: the Strum option, or a guitar controller in the player's hands (its frets want the strum)
static bool strum_now;
// a guitar, or a controller set up as one, is plugged in (not merely played this frame): the keyboard's one-fret
// helpers (a fret playing its own note, a held fret re-pressing) stay off then, as on a real guitar
static bool guitar_plugged(void)
{
    int n = plat_ctrl_count();
    for (int i = 0; i < n; i++) {
        int kind = plat_ctrl_kind(i);
        if (kind == 3)
            continue;                   // the device's own buttons (a Vita's): not a guitar
        if (kind == 1 || plat_ctrl_bound(i))
            return true;
    }
    return false;
}

// Vita: the extras let go one by one when frames run long (2 s over 17.5 ms on average): 1 the jumbotron's live
// picture, 2 World Tour's crowd every other frame, 3 no crowd. Back to 0 each song
static int vita_lite;
#ifndef __vita__
static void lite_keep(void);
#endif

static bool strum_judged;           // this frame's strum (or hammer-on) played its note already: the judge mustn't again
// The show's lamps on the room's own walls and floor (venue3d_lamps)
#define ROOM_LAMPS 64
static LsLamp room_lamp[ROOM_LAMPS];
static int room_lamps_n;
static float room_gain = 1;             // this room's exposure (room_expose)
static float room_look[64];             // and each of its looks' own on top, 1 the middle one's
// What colour each of the room's lamps is now, and how much of the room's painted light the show's own dim one on everything lets through (rig_k: that at none
// of it, for a unit of it, and at the most; the lamps' strength; what's left of the flat wash that stood in for all of this; how much deeper the paint's darks)
static float rig_k[6] = {0.05f, 0.6f, 0.45f, 1.0f, 0.2f, 1.5f};
static float room_want = 0.13f;         // how light a stage looks, in its show's middle look (room_expose)

// The band's shadows, theirs and not an oval: their bodies as posed, seen from the lamps behind them, drawn into a picture of the stage's floor and laid on
// the venue's own floors and steps (venue3d_shade), an arm, a guitar and a mic stand in it (the user: "animations and the guys still dont feel like part of
// the background and their shadows too"). A PC's: the others keep the oval
static struct {
    Tex * shape, * tex;         // their shapes, and those with soft edges
    bool failed, looked, made, on;
    ShadeBox box;
    const Venue3D * of;
    struct { Band3D * m; float at[3], yaw; double t; } who[4];     // where each was last drawn
    float back[4];              // how much of the light on each comes from behind them
    float edge[4];              // how far off each one's mark, the way their shadow falls, the floor goes on
} shade;
// Guitar Hero 3's own (read from GH3.exe): 116 ms early, 100 late, hammer-ons and pull-offs 83 either way. Every window
// ends late at half the way to the next note, as in GH: a late press on a fast run is that run's next note, not this one
// (a pedal's or a finger's share on all three: the early side and the hammer-ons were left as they are, whatever the pedal said)
#define WIN_EARLY (cfg.hit_window == 4 ? 0.116 * WINDOW_K : WINDOW)
#define HOPO_WIN (cfg.hit_window == 4 ? 0.083 * WINDOW_K : WINDOW)
#define CHORD_SPREAD 0.08               // a chord's keys pressed this close together count as one hit
#define RATE_PERFECT 0.025              // a hit this close to its note is Perfect, then Great, then Good
#define RATE_GREAT 0.050
#include "run_icons.h"

static float z_far = 11.0f;
#define Z_FAR z_far                     // the highway's far end (the strikeline is at 0): Options > Highway length
#define Z_NEAR -3.4f
#define HALF_W 2.62f            // half the highway's width (lanes are 1 wide)
#define MAX_SUS 8
#define MAX_ZONES 64
#define MAX_ROLLS 512
#define SP_PER_QUARTER (1.0f / 32)
#define SUS_DROP_GRACE 0.12
#define SUS_SLACK 0.09
#define HIT_LOG 16
#define SPARKS 96
#define FAIL_FRAMES 75

enum { PENDING, HIT, MISSED };

bool game_touch_pads;

static const uint32_t lane_colour[7] = {
    RGBA(40, 230, 50, 255), RGBA(250, 40, 30, 255), RGBA(255, 228, 20, 255), RGBA(40, 110, 255, 255),
    RGBA(255, 140, 20, 255), RGBA(120, 220, 255, 255), RGBA(190, 80, 255, 255),
};

typedef struct {
    int note;
    double end;
    uint8_t frets;
    bool sp;
    double last_q;
    double lost_t;              // when the frets came up, -1 while they're down
} Sustain;

typedef struct {
    const Part * part;                  // none: they just play to the music
    int next;
    double held;
    double hit_t, last_hit;             // the next stroke, the last
    int hit_frets, last_frets, cell;
    float cell_frac;                    // how far on from cell to the next frame (the drummer, blended)
    float mic;                  // the singer's: 0 down, 1 at the mouth
    float pulse;
    bool was;
    bool on;                    // playing right now (the camera goes to whoever is)
    // a guitar's fret hand (the 3D band): the frets of the note it's on, where along the neck it is, two chord shapes
    int fret_now;
    float hand_fret, chord_w, hand_lane, solo_lane, hand_goal;
    int chord_a, chord_b;
    float str_a[4], str_b[4];           // the string each finger's for in those two (Band3DHands)
    float vib;                          // a held note's being shaken, this much
    int chord_at;                       // the lowest colour of the last chord, from 1 (0: it was a note)
    float hand_place;           // the place along the neck the hand's settled at (it shifts between them, not glides)
    double up_until;            // orange: the hand a fret up till then
    float lift;                 // and how far up it is for orange, eased (a run of orange notes pumped it up and down)
    float walk, front;          // metres along the stage they've wandered, 1 out front for a solo
    float turn;                 // walking, a standee shows its edge a little
    // the 3D band's strum hand: 0 above the strings, 2 through them; where it's going; the stroke it last began
    float strum_pos, strum_goal, strum_vel;
    float swing, swing_to;      // how wide the pick hand swings (metres), and what it's on its way to
    double strum_for, strum_last;
    // the 3D drummer: the frame a stroke began from (another drum's stroke ended somewhere else: he snapped there), and
    // the frame shown last
    int drum_from, drum_last;
    int drum_groove;                    // keeping time on the hi-hat (0) or the ride (1), or stroke by stroke (-1)
    // the frame they were last in out of a jump (and whether the wilder loop's): a jump's begun from it
    int rest_f;
    bool rest_alt;
    // what they're playing (a loop, a bar, a groove, a moment): a change is crossfaded, a strike within one isn't
    int anim_src;
    double stem_heard;                  // when their own track was last heard (no chart of theirs: band_playing)
    double ease_until;
    int sing_was;                       // the singer's bar last frame (-1 none): the next one in turn runs on unbroken
    // a guitarist's or a bassist's performances (G.show): where they are in each, in its beats, how many of them a beat of the song is
    // (0: not begun), how far over to the heavier one, and when that was
    double show_k[3], show_t;
    double show_was[3];                 // (a singer on the way from another place in it, show_in of the way: sing_plan)
    float show_in[3];
    float show_s[3], show_to;
    float rest;                         // their part's silent, and will be a while: how far on the way into how they wait (the third performance)
    double rest_t, rest_pos, quiet;     // (when that was last looked at; how far into the drummer's waiting; how long nothing's been heard of one without a chart)
    float show_goal, show_best;         // which of the two they're on or on the way to; how alike the two are at the best beat for it so far,
    int show_look;                      // which that is, and how many have been looked at
    int show_bar[3];                    // (a singer: the bar of the song a step was taken for, before it began)
    double show_due[3], show_late;      // since when a step, or the other performance, has been waiting for the picture to cut (0: neither is)
    double rest_not;                    // back from their waiting for good till then: they come in soon
    double anew_t, fresh_t;             // when they last changed what they do at a cut, or out of the picture; and when they were last posed for it at once
    bool anew_due;                      // (they have, and weren't drawn: that's still to come)
    double show_look_at, show_when;
    int groove_was;                     // a guitarist's groove step last frame
    double wrap_until;                  // their loop just came round: eased till then
    float ease_keep;                    // the ease running (band3d's ease_keep)
} BandPart;

typedef struct {
    double from, to;
    int lane;                   // -1: right across
} Zone;

// the looks of a chart's own light show (Rock Band's lighting cues)
enum { CUE_NONE, CUE_VERSE, CUE_CHORUS, CUE_COOL, CUE_WARM, CUE_DISCHORD, CUE_STOMP, CUE_HARMONY, CUE_FRENZY,
       CUE_SILHOUETTE, CUE_SILHOUETTE_SPOT, CUE_SEARCH, CUE_STROBE_SLOW, CUE_STROBE_FAST, CUE_BLACK_SLOW, CUE_BLACK_FAST,
       CUE_BLACK_SPOT, CUE_BRE, CUE_INTRO };

static struct {
    Song * song;
    Chart * chart;
    const Part * part;
    int part_id, diff;
    uint8_t * state;
    uint8_t * got;              // lanes already pressed for a chord
    float * got_t;              // when the first of them was pressed
    int perfects, greats, goods;        // the hits by how close they were
    int perfect_run;                    // Perfects in a row
    double rate_t;                      // the last hit's rating, shown over the strikeline for a moment
    int rate_kind;                      // 0 perfect 1 great 2 good 3 miss
    float rate_off;
    int16_t * phrase;           // the Star Power phrase a note belongs to (-1)
    bool * phrase_ok;
    double judged_t[6];                 // when a note on each lane was last hit or missed
    uint8_t * roll;                     // gems the hits before them carry: drum rolls, and tremolos
    Zone rolls[MAX_ROLLS], gaps[MAX_ZONES];     // where the highway marks them
    int roll_count, gap_count;
    double pad_t[6];                    // when each pad was last hit
    int8_t * roll_mate;                 // a trade roll's other pad, which keeps it going as well
    double slip_t;                      // the last stray press
    bool run_told;                      // the first tremolo says what to do
    int free_hits;                      // in this gap
    double free_t;
    int16_t * solo;             // the solo a note belongs to (-1)
    int * solo_hit;
    int first;                  // notes before this are all judged
    Sustain sus[MAX_SUS];
    double score;
    int streak, best_streak, hits, misses, overhits, sp_hit;
    double off_sum, off_sq;             // how early or late the hits came, seconds
    int off_n;
    int early, on_time, late;           // hits more than 30 ms early, within 30 ms, more than 30 ms late
    float sp, rock;
    bool sp_active, sp_ready_told;
    double sp_last_q;           // where Star Power's drain has got to, in quarter notes
    double base_score;
    int beat_best;                  // the best score to beat on this chart, 0 when none or already beaten
    double vox_points;              // singing along: what the voice has added
    int vox_good, vox_graded;       // its phrases, strong ones and all
    double t, lead_in;
    double ahead, known;        // another device's player's here: how far this one's song is past theirs as it shows, and up to when what they did is known
    double speed;               // highway units per second
    bool paused, failed, done;
    int my_stem;
    int sp_lost;                // Star Power phrases broken so far
    int sp_notes_hit;           // notes hit inside Star Power phrases
    double score_nosp;          // the score made outside Star Power
    bool arcade;                // Arcade: the notes are arc_notes, each from the band's part arc_src[] says
    bool arc_solo;              // Arcade built from one charted instrument: its two-hand Solo Mix
    Note * arc_notes;
    Range * arc_sp;             // (Arcade: the Star Power phrases that still have notes in them)
    uint8_t * arc_src;
    uint8_t * arc_lead;         // (the part that has the chart there, whoever the note itself is from)
    // looks
    bool drums;                 // every gem struck on its own, 4 or 5 pads and the kick
    int freestyle;                      // hits in the gaps, this song
    int lanes;
    Note * drum_notes;
    Part drum_part;
    float hit_pulse, miss_pulse, cheer;  // what the band shows of how it's going
    float band_loud;            // the song's loudness, smoothed
    int drum_stems[MAX_STEMS], drum_stem_count;
    double flame_t[6];
    double miss_t[6];                   // a lane's last miss: its cup flashes red
    double wave_t;
    double strobe_t;                    // a chorus came in: the stage strobes
    int cue_i, cue_mode, cue_step;      // the chart's light show: the next cue, the look it's in, its keyframe
    int show_step;                      // the look's keyframe (World Tour's lightshow steps its snapshots on it)
    int auto_mode, show_mode;           // the look the section's name calls for (no light show in the chart); this frame's
    double auto_t;
    double cue_t, flare_t, flare_len;   // when the look began; a flare's flash
    float kick;
    double shown_score;                 // what the counter shows, rolling up to the score
    char ach_text[48];                  // an achievement just earned, shown along the bottom
    double ach_t;                         // the camera's jolt: Star Power, a big moment (decays)                      // a streak milestone: a wave of light up the neck
    uint32_t held;              // lanes held (bit per lane, LANE_OPEN = bit 5)
    float miss_flash, sp_flash;
    bool vocal;                         // the Vocals part: no highway, vocals.c has the notes
    bool sing;                          // the mic is on: the Vocals part, or singing along to an instrument
    int vox_stem;
    int vox_run;                        // phrases in a row sung well
    char popup[64];
    double popup_t;
    float whammy, sp_from_bar;
    Bar bar;
    float bend;                         // how far the whammy bends the part's stem
    float tilt_base[3];
    bool tilt_armed, tilt_init;
    int crowd_voice, crowd_mood;
    Tex * highway;
    const float * band_rise[4];         // each member's Star Power jump heights (NULL: their sheet has none)
    bool autoplay;
    float view[16], proj[16];
    float right[3], up[3];
    int touch_lane[MAX_TOUCH];
    int touch_ids[MAX_TOUCH], touch_count;
    double last_note_end;
    int solo_index;
    double fps_t, fps_last;
    int fps_frames, fps;
    // the venue and its light show
    Tex * venue, * venue_lights;
    const char * venue_title;
    char venue_zone[24];                // its zone (the poster on the song's card)
    bool replaying;                     // a replay plays: the frames come from it, not the pad
    int replay_last;                    // what its last frame came to
    bool snapped;                       // the stage at the song's end has been kept (last_stage)
    struct { int m, stars; bool ready, fresh; double t, up, lost, full, star; } ev;     // what the HUD answers to, and when it last did (hud_events)
    int view_mode;                      // 0 all, 1 the stage and the lyrics, 2 the stage alone (a replay's clean view)
    Tex * band[4];                      // drummer, vocalist, guitarist, bassist
    Tex * band_alt[4];                  // their wilder loops, for the big sections (NULL: none)
    Band3D * band3d[4];                 // their 3D models, drawn instead (NULL: the pictures)
    char perf_rocker[4][64];            // the World Tour rocker each member is (moments for a song not World Tour's)
    DiscDrum * perf[4];                 // each member's own performance in this song (World Tour's: the drummer's
                                        // whole-song capture, the others' moments), or NULL
    // World Tour's jumps for its own rockers (Star Power, a chorus): theirs, the one they're in, the leap last seen, how many
    #define LEAPS 3
    DiscDrum * leap[4][LEAPS], * leaping[4];
    double leap_seen[4];
    int leap_n[4];
    DiscShow * show[4][3];              // what a guitarist and a bassist do all song long (World Tour's captures): the usual, the big sections'
    // the 3D band's director: a cut to one of them as Guitar Hero's camera has them (cine_shot >= 0), or the whole
    // stage (-1); who it's on, the beat it cut on and how many beats it holds, which side of the board they're on
    int cine_shot, cine_who, cine_slot;
    int cine_solo0;             // the two-bar slot your solo's close-ups started on
    double cine_t0, cine_len;
    float cine_side, cine_fade, cine_aim[3];
    float cine_vel[3], cine_s;  // how the aim's moving (metres a 60th), and how far along the neck a hand's close-up is (own_aim)
    float cine_face;            // our own close shots stand round to where they face (radians)
    double turned_t;            // (since when they've been facing well away from that, 0 not)
    bool aim_set;               // this frame's aim is worked out already (own_aim)
    double fret_bad_t;          // when the fret close-up's hand last left the neck's work (over the head, flying)
    double cam_key;             // the shot cam_push belongs to (in G: the jumbotron's pass, kept and put back, changed
                                // it every frame when a static, and the main close shot's pull-back was lost each frame)
    // the picture set about its subject (cine_frame): what it's shifted and scaled by, of which shot, and when that was
    struct { double key, t; float dx, dy, s; int8_t on; bool off, go; } fr;     // (on: who it's of, -1 the stage; go: on
                                // its way to a new place, else held)
    float cam_push;             // metres the close shot's lens is pulled back along its line, out of the one it's on
    float live_chest[4][3];     // each member's chest as last drawn (stage space): a moment walks them off their mark
    float live_ends[4][2][3];   // and their head and hips (a cut to them is aimed from these)
    float live_pick[4][3];      // the picking hand's (the drummer's: his toms and ride; and live_palm his snare and hi-hat)
    float live_palm[4][3];      // and the fret hand's (0, 0, 0: none)
    float live_gtr[4][3][3];    // their instrument: by the pickups, at the nut, and which way it faces (live_gtr_ok; band3d_guitar)
    bool live_gtr_ok[4];
    double live_t[4];           // (when: G.t, -1e9 none yet)
    float live_yaw[4];          // and which way they face (band3d_facing)
    float live_face[4][3];      // and look (band3d_looking; 0, 0, 0: not known)
    bool cine_ours;             // a shot of ours in place of World Tour's, whichever of ours it is (shot_doctor)
    // the venue's own camera shots (a venue imported from the player's disc), and the one a close shot is on (-1 none)
    DiscCam real[64];
    int nreal, cine_real;
    // World Tour's own director over the disc venue's own shots (wtcam.c): on, its cut track made for this run, the
    // shot now
    bool wt, wt_built, wtv_ok;
    WtView wtv;
    float wt_aim[3];                    // the framed member's bone now (the stage's axes; 0 0 0: not yet seen)
    bool wt_aimed, wt_guess;            // (guess: aimed from where they were last drawn, a new shot's first frame)
    float wt_pivot[3];                  // a point on the lens's axis at their depth: what the drawing turns round
    float wt_eye[3];
    Tex * venue_blur;                   // the venue out of focus, behind a close shot (when it has no model)
    Venue3D * venue3d;                  // the venue as a model: what's behind a close shot
    float tesla[16][3];                 // the venue's Tesla nodes (World Tour's Star Power lightning strikes them)
    float tesla_flash;                  // a strike's light on the room now, 0..1 (draw_tesla: lights the next frame)
    int ntesla;
    float cine_at[3];                   // what the camera's on, in the stage's axes (from the floor under the drummer)
    const float (*marks)[3];
    // the camera's shots of the venue (tools/venues.py SHOTS): 0 the wide one, then stage left, stage right, low front
    Tex * shot_tex[VENUE_SHOTS], * shot_glow[VENUE_SHOTS];
    const float (*shot_marks[VENUE_SHOTS])[3];
    int shots, shot;
    double shot_t;                      // the beat the camera cut to this shot on
    int focus_solo;                     // the solo (index + 1) the camera last cut for
    int shot_section;                   // the section the director last cut for
    bool shot_sp;                       // Star Power was on at the last look
    float fstep;                        // 60ths of a second this drawn frame stands for (2 at 30 fps, a quarter at 240)
    float ustep;                        // and this update
    float dw_sum, dw_us, dw_last;       // the bar's travel, added up over a 60th of a second
    double fstep_t, ustep_t;            // when the last ones were
    float needle;                       // what the rock needle shows
    BandPart band_part[4];              // each member's own part of the chart
    float stage_col[3], light_col[3];   // what the stage and its lights are tinted now (they glide to the show's)
    double show_t;
    double end_at, ending_at[4];        // the song's last chord, and when each of them starts how they end it (plan_ending; 0 not)
    DiscDrum * drum_end;                // (the drummer's: World Tour's own after the last hit of one of its songs)
    DiscDrum * drum_wait;               // and how he sits a silence out
    struct { float x, y, z, vx, vy, vz, life; uint32_t col; } spark[SPARKS];
    int spark_next;
    int count_done;
    int fail_frames;                    // the power-down after a failed song
    int sus_dropped, camera, mult_seen;
    bool camera_many;                                // three or four highways across: seen from higher up
    bool camera_phone, camera_tall;                  // the highway's camera is the phone's (played on the glass, on its side)
    bool big_section;                   // a chorus or a solo: the band goes harder
    bool unstaged;                      // no venue, crowd or band loaded: a dark stage or the cover art
    float mult_pop;                     // the multiplier jumps as it goes up
    double press_t[6];                  // when each lane last went down
    double act_t;                       // when any finger last moved: held frets anchor only for a while after this
    float hit_log[HIT_LOG];             // the last hits, seconds off the note
    int hit_log_n;
    int section, section_pal;           // the chart's section now, and its colours
    double pyro_t;                      // when the jets along the stage last went off
    double paper_t, rocket_t, gas_t;    // and the paper, the fireworks, the gas (stagefx.c)
    int big_n;                          // how many of the song's big moments there have been (they take turns)
    float cam_x, cam_y, cam_z;          // the camera's drift
    float cam_tx, cam_ty, cam_tz;       // where it's gliding, before the drift
    int focus;                          // the member it's closing in on (-1: the whole stage)
    float key_col[3];                   // the lights' colour at full strength
    Tex * art;                          // the song's cover, for the stage's screens
    double party_t;                     // when the confetti last came down
    bool end_party, end_clap;
    double sp_on_t;                     // when Star Power last went on: the band spins round with it
    double leap_t;                      // when the band last leapt: Star Power going on, or a chorus slamming in
    double intro_end;                   // the camera's on the drummer for the count-in, and pulls back from here
    bool cam_snap;                      // the next frame puts the camera straight where it's going
    float fountain;                     // the Star Power sparklers along the stage front: 0 off .. 1 full
    float laser;                        // the lasers over the crowd: 0 off .. 1 full
    double crash_t;                     // the drummer's last crash cymbal (the chart's): the lights flash with it
    double start_t;                     // the song time the run began at (a practice run starts partway in)
    int metro_next;                     // practice's metronome: the chart's next beat line
    float song_speed;                   // the music's speed: practice's, or the Options' Song speed
    // two playing on this device: this is the second player's (their notes and judging only: the show is the first's)
    bool second;
    int player_index;                   // which local player this state belongs to (0 the first)
    uint8_t keys_was;                   // a keyboard's frets last frame
    uint8_t strum_was;                  // the strum last frame (a strum's its going down)
    double fret_play_t;                  // the last note played on its fret alone (strum mode's leniency)
    double last_hit_t;                   // the last note hit, any way (a strum waiting then isn't a stray one)
    int strum_pend_note;                 // the note that strum was for (the first in the window then): only it
    double strum_pend_t;                 // a strum that played nothing yet, waiting for its frets (Clone Hero's leniency)
    // co-op: out of the song (their meter emptied), their highway dark and nothing they play counting, till another
    // player's Star Power brings them back (coop_save)
    bool out;
    double out_t;
    int saved;                          // times they were brought back
} G;

// Where a song's frames go, for the log a slow device sends: each part's time drawing, summed until the next "frames:" line
// (every 20 s, with the memory's: no more writes to the card than there were). The rest of a frame is the song's own work and
// waiting for the GPU
enum { FT_VENUE, FT_BAND, FT_CROWD, FT_SCREEN, FT_ALL, FT_N };
static double ft_sum[FT_N];
#define FT_TIMED(part, what)                                                                                             \
    do {                                                                                                                 \
        double ft0_ = gfx_real_us();                                                                                     \
        what;                                                                                                            \
        ft_sum[part] += gfx_real_us() - ft0_;                                                                            \
    } while (0)

static void frames_line(char * out, size_t size)
{
    extern volatile double band3d_pose_us, band3d_corner_us;
    extern volatile int band3d_pose_n;
    static double last, span;       // (gaps over a second, a pause or a menu between songs, left out)
    static int frames, draws, posed;
    static double pose_was, corner_was;
    double now = gfx_real_us();
    if (!out) {
        if (now - last < 1000000)
            span += now - last;
        last = now;
        frames++;
        draws += gfx_draw_calls();
        return;
    }
    if (!frames) {
        snprintf(out, size, "no frames yet");
        return;
    }
    double k = 1.0 / frames / 1000;
    int pn = band3d_pose_n - posed;             // (counted on from where the last line left them: the profile's reset them)
    double pu = band3d_pose_us - pose_was;
    if (pn < 0 || pu < 0)
        pn = band3d_pose_n, pu = band3d_pose_us;
    snprintf(out, size, "frames: %.1f ms each, %.1f drawing (venue %.1f, band %.1f, crowd %.1f, its screen %.1f, highway and the rest "
             "%.1f), %d draws; %.1f poses a frame, %.2f ms each (%.2f its corners)", span * k, ft_sum[FT_ALL] * k,
             ft_sum[FT_VENUE] * k, ft_sum[FT_BAND] * k, ft_sum[FT_CROWD] * k, ft_sum[FT_SCREEN] * k,
             (ft_sum[FT_ALL] - ft_sum[FT_VENUE] - ft_sum[FT_BAND] - ft_sum[FT_CROWD] - ft_sum[FT_SCREEN]) * k, draws / frames,
             (double)pn / frames, pn ? pu / pn / 1000 : 0, pn ? (band3d_corner_us - corner_was) / pn / 1000 : 0);
    posed = band3d_pose_n, pose_was = band3d_pose_us, corner_was = band3d_corner_us;
    memset(ft_sum, 0, sizeof(ft_sum));
    span = 0;
    frames = draws = 0;
}

// tests (GHV_FLUSHLOG): the draw calls a frame's venue, crowd and band take
static int dc_sum[3];
static void dc_tally(int k, int n)
{
#ifndef __vita__
    static int on = -1, frame;
    if (on < 0)
        on = getenv("GHV_FLUSHLOG") ? atoi(getenv("GHV_FLUSHLOG")) : 0;
    if (!on)
        return;
    static double last;
    if (G.t != last) {
        if (++frame == on)
            fprintf(stderr, "dc: venue %d crowd %d band %d\n", dc_sum[0], dc_sum[1], dc_sum[2]);
        dc_sum[0] = dc_sum[1] = dc_sum[2] = 0;
        last = G.t;
    }
    dc_sum[k] += n;
#else
    (void)k, (void)n;
#endif
}

// Up to four playing on this device, a controller each: players 2..4 keep their own state in G_extra, swapped into G
// for their frame and their highway (the stage, the band, the sound are the first player's)
static __typeof__(G) G_extra[3];
#define DUO_MAX 4
static struct {
    bool on;
    int players;                        // total local players, 2..4
    int mode;                           // 0 versus (a race of scores, nobody fails), 2 co-op (one meter, one bar)
    Pad pad[DUO_MAX - 1];
    uint32_t pressed[DUO_MAX - 1], was[DUO_MAX - 1];
    float sp_seen[DUO_MAX];
    bool on_seen[DUO_MAX];
} duo;

// Played together with another device: the other one's highway beside yours, as player 2 here. Their frames (the
// song's time, the frets held and pressed, the whammy, their Star Power) come over the network, and each goes through
// the same judging a replay's does, as soon as it's here: what they hit and missed shows on their highway as they played it, their score with it. The highway
// itself goes by this device's song, not by what's come in: level with this one's, always moving (it stood still whenever a frame was late, went back and
// jumped on: "a do outro player trava as vezes"). A note that's got to their line before the word of it waits there for it (note_z)
#define NET_Q 2048                      // (34 s of frames a player: they wait under a second)
static struct {
    bool on;                            // players here are other devices' (their highways)
    RFrame out[256];                    // this one's, going to them
    int out_n;
    bool fast;                          // theirs come every frame (a build that sends them so): less margin
    RFrame sent;                        // the last of this one's sent, its number, and how much the whammy's moved since
    uint8_t seq;
    float dw;
} net;
// each other device's player whose highway is here, by its player slot (duo's 1..3)
typedef struct {
    bool on;
    RFrame q[NET_Q];                    // theirs, come in and not yet played
    int head, n;
    double lag;                         // how far behind this one's song time theirs come, about (seconds): told in the log
    double done_t;                      // the last of theirs played (one older that comes now is too late: dropped)
    uint8_t seq;                        // and its number (0: none yet, or theirs aren't numbered)
    double now_was, show_t;             // this one's song time last frame, and how far theirs had got as it shows
    int lost;                           // how many were let go of
} NetIn;
static NetIn nin[DUO_MAX];
// the other devices' players (0 the first: "them" of two players, also in versus), what their devices say of them
static struct {
    bool on;
    int slot;                           // their highway here (0: none: singing, or a battle)
    char name[32];
    long score;
    int streak, pct;
    float rock;
    bool done, failed, out;
} rem[DUO_MAX];
static int rem_n;

static bool strip_on(void);
static __typeof__(G) * duo_state(int who)
{
    return who <= 0 ? &G : &G_extra[who - 1];
}

static void battle_swap(int who);

static void pedals_swap(int who);

static void duo_swap(int who)
{
    if (who <= 0)
        return;
    pedals_swap(who);
    static __typeof__(G) t;
    memcpy(&t, &G, sizeof(G));
    memcpy(&G, &G_extra[who - 1], sizeof(G));
    memcpy(&G_extra[who - 1], &t, sizeof(G));
    battle_swap(who);
}

// Guitar Flash's own rules, as its HTML5 engine has them (guitarflash.com's mainGame.js, read 2026-11-13). Its clock
// runs in 24ths of a second. A note comes on screen Y seconds early at the top and falls faster every tick: its speed
// grows by Z each 24th (y += speed; speed += Z, y kept to 0.05). Past y 270 it can be taken, past 350 it's missed: for
// Easy/Medium that's 125 ms early to 83 late, Hard 125/125, Expert 167/125. A key press arms its fret for two frames of
// a 24 fps animation (83 ms): a note in the zone meanwhile is taken, and a press that takes nothing is an error (the
// combo goes, the meter drops as for a miss). Each lane of a chord is its own note. A single note takes the frets held
// below it with it (anchoring); none above. The meter: 60 steps from 29, +1 a hit, -2 a miss or error, out at 0. The
// multiplier steps every 10 hits to x4 (x8 in Star Power), and Star Power lasts 7.4 s on half a bar, 11.5 on three
// quarters, 15.6 full, whatever the tempo
#define GF_TICK (1.0 / 24)
#define GF_ZONE 270.0f
#define GF_GONE 350.0f
#define GF_YN 200
static struct {
    bool on;                            // its rules (Engine: Guitar Flash, a fretted part, no battle)
    bool step;                          // drawn in its 24 steps a second
    int diff;
    float Y, Z, y[GF_YN], y_hit;        // seconds on screen, speed added a tick, y after n ticks, y at the note's time
    double arm[6];                      // when each fret was pressed, while it's armed
    bool armed[6];
    float sp_rate;                      // Star Power used a second
    double last_t;
} GF;
static void gf_setup(void);
static void gf_flags(void);

static struct {
    bool on;
    double from, to;
    float speed;
    int notes;                          // in the stretch
    int ramp, target;                   // speed up by ramp % (0 off) after each clear, up to target %
    int runs, best;                     // times through, best % of notes
} practice;

// a battle: a computer rival plays the same chart, each side's own rock meter; Star Power phrases earn attacks
// Guitar Hero III's own set joins them: a broken string (a fret dead till it's tapped back to life), double notes,
// the whammy (the highway reels till you whammy it off) and amp overload (the highway shakes, the gems blink)
enum { ATK_LEFTY, ATK_BLACKOUT, ATK_DRAIN, ATK_SPEED, ATK_BROKEN, ATK_DOUBLE, ATK_WHAMMY, ATK_AMP, ATK_COUNT };
static const char * const atk_names[ATK_COUNT] = {"LEFTY FLIP", "BLACKOUT", "AMP DRAIN", "SPEED UP", "BROKEN STRING",
                                                  "DOUBLE NOTES", "WHAMMY", "AMP OVERLOAD"};
enum { BROKEN_TAPS = 5, DOUBLED_MAX = 160 };
static struct {
    bool armed, on;
    float skill;                        // the rival's chance of hitting an easy note
    float form;                         // its mood: up after a run of hits, down after misses (-0.12 .. +0.04)
    int next;                           // the rival's next note
    float rock;
    long score;
    int streak;
    char name[24];
    int mine[3], mine_n;                // attacks ready to throw
    int theirs[3], theirs_n;            // the rival's, held for the moment they hurt most
    double theirs_ready;                // the rival won't throw before this
    double warn_t;                      // a rival attack lands at warn_t (warned a second before)
    int warn_atk;
    int thrown, taken;                  // attacks the player threw, and took
    int hits, played;                   // the rival's notes hit, of those it played
    double lefty_until, blackout_until, speed_until;
    int broken_lane, broken_left;       // the dead fret (-1 none) and the taps it still needs
    float whammy_left;                  // how much whammying still shakes the Whammy attack off (1 .. 0)
    double whammy_until, amp_until;
    int doubled[DOUBLED_MAX], doubled_was[DOUBLED_MAX], doubled_n;  // notes Double Notes added a fret to, as they were
    double rival_hit_until;             // the player's attack still shaking the rival
    float rival_hit;                    // how much it's shaken (off its hit chance)
    float base_speed;
    int level;                          // the rival's, 0 easy .. 3 brutal
    double sp_until;                    // the rival's own Star Power: its points doubled till then
    int result;                         // 1 won, 2 lost
    unsigned seed;
    bool net;                           // the rival's another device's player (PLAY TOGETHER): nothing simulated
    int out[8], out_n;                  // attacks thrown at them, to send
} battle;

// a battle between players on this device (duo mode 1, the user: "coop isnt working proper like wheres all the modes ...
// and battle"): each player's own battle, swapped in with their state; what one throws lands on the next one along
static __typeof__(battle) battle_extra[3];
static bool duo_battle_on(void);

static void battle_swap(int who)
{
    if (who <= 0 || !duo_battle_on())
        return;
    static __typeof__(battle) t;
    memcpy(&t, &battle, sizeof(battle));
    memcpy(&battle, &battle_extra[who - 1], sizeof(battle));
    memcpy(&battle_extra[who - 1], &t, sizeof(battle));
}
static void battle_fire(void);
static void battle_land(int a);
static void battle_undouble(void);
static int battle_pick(unsigned * seed);
static bool battle_proj(float out[16]);
static bool lefty_now(void);
static void battle_reset(void);
static void battle_update(void);
static void draw_battle(void);
static struct {
    bool on, done, failed;
    bool out;                           // co-op: the other's out, waiting for Star Power to save them
    int mode;                           // 0 versus (the race), 1 battle (attacks), 2 co-op (a band: one score)
    char name[32];
    long score;
    int streak, pct;
    float rock;
} versus;
// one colour over all of the screen, the sides a phone or a wide monitor has past 16:9 too (over the middle alone, the
// darkened stage had bright bars at its sides)
static void fill_all(uint32_t c)
{
    gfx_rect(-gfx_over_x(), -gfx_over_y(), SCREEN_W + 2 * gfx_over_x(), SCREEN_H + 2 * gfx_over_y(), c);
}
static void draw_versus(void);
static bool shot_fits(const float (*mk)[3]);
static void popup_always(const char * text);
static void ghost_start(const Song * song, int part, int diff);
static void ghost_track(void);
static void ghost_finish(bool failed);
static void draw_ghost(float right, float * y);
static bool st_corner(void);
static void draw_flashes(void);

// -------------------------------------------------------------------------------------------------------- helpers

static int frets_count(uint8_t frets)
{
    int n = 0;
    for (int i = 0; i < 6; i++)
        n += (frets >> i) & 1;
    return n;
}

// the colour art of a lane: drums go red, yellow, blue, (orange,) green
static int lane_art(int l)
{
    static const int drums4[5] = {1, 2, 3, 0, 0}, drums5[5] = {1, 2, 3, 4, 0};
    static const int arc4[4] = {0, 1, 3, 4};     // (Arcade 4-Lane: green, red, blue, orange)
    if (!G.drums)
        return G.arcade && G.lanes == 4 && l < 4 ? arc4[l] : l;
    return l > 4 ? l : G.lanes == 4 ? drums4[l] : drums5[l];
}

static int display_lane(int lane)
{
    return lefty_now() && lane < G.lanes ? G.lanes - 1 - lane : lane;
}

// the camera looks down +z, so world +x is on the screen's left: green (lane 0) gets the largest x
static float lane_x(int lane)
{
    if (G.arcade && G.lanes == 4 && lane < 4) {
        // Arcade 4-Lane: the two hands' pairs a little apart
        int d = display_lane(lane);
        return (1.5f - d) * 5.0f / 4.6f + (d < 2 ? 0.18f : -0.18f);
    }
    return ((G.lanes - 1) / 2.0f - display_lane(lane)) * 5.0f / G.lanes;
}

// the top multiplier without Star Power: x4, a bass's x6, and what a Tour pedal adds or takes
static int mult_max(void)
{
    int max = (G.part_id == PART_BASS && !GF.on ? 6 : 4) + gmods.mult_bonus;
    return max < 1 ? 1 : max;
}

// ---- the Tour's pedals at work in a song. (They were numbers on the score and the meter, and some weren't even that: nothing of them reached a held note,
// and a singer had none at all. "revise todos os pedais do tour" - the user)
static struct {
    struct { double due, pts; } echo[24];
    int echo_n;
    double last[16];                    // the last notes' points, for the Looper
    int last_n, keep;                   // (keep: the notes' worth of multiplier a miss left standing, the Reverb's)
    double t0, t1;                      // the part's first and last notes
    struct { double t, pts, pts_t; float on; } fx[PD_COUNT];        // when each last did something, what it made, and whether it's at it all along
} pedals_;

// everybody else's: what their pedals do and where they are in it, there while it's their turn (duo_swap)
static GameMods mods_x[DUO_MAX - 1];
static __typeof__(pedals_) pedals_x[DUO_MAX - 1];
static void pedals_swap(int who)
{
    static __typeof__(pedals_) t;
    const GameMods g = gmods;
    gmods = mods_x[who - 1], mods_x[who - 1] = g;
    memcpy(&t, &pedals_, sizeof(t)), memcpy(&pedals_, &pedals_x[who - 1], sizeof(t)), memcpy(&pedals_x[who - 1], &t, sizeof(t));
}

static void pedal_lit(int pd, double pts)
{
    if (G.t < pedals_.fx[pd].t)
        pedals_.fx[pd].t = -1e9;
    pedals_.fx[pd].t = G.t;
    if (pts > 0) {
        pedals_.fx[pd].pts = G.t - pedals_.fx[pd].pts_t < 0.7 ? pedals_.fx[pd].pts + pts : pts;
        pedals_.fx[pd].pts_t = G.t;
    }
}

static int mult_steps(void)
{
    const int max = mult_max(), m = 1 + (G.streak + pedals_.keep) / 10;
    return m > max ? max : m;
}

static int multiplier(void)
{
    const int m = mult_steps();
    return G.sp_active ? (int)lroundf(m * (2 + gmods.sp_more)) : m;
}

// how far through the part a moment is (0 its first note, 1 its last)
static double board_at(double when)
{
    return pedals_.t1 > pedals_.t0 + 1 ? (when - pedals_.t0) / (pedals_.t1 - pedals_.t0) : 0.5;
}

// what any points are worth just now
static double board_k(void)
{
    double k = gmods.score_k;
    if (gmods.octave > 0 && G.streak >= 50)
        k *= 1 + gmods.octave;
    if (gmods.feedback > 0)
        k *= 1 + gmods.feedback * (G.perfect_run < 50 ? G.perfect_run : 50);
    if (gmods.finale > 0) {
        const double f = board_at(G.t);
        k *= f >= 0.75 ? 1 + gmods.finale : f < 0.25 ? 0.5 : 1;
    }
    return k;
}

// points made, and what the Delay sends back of them
static void board_paid(double pts)
{
    if (gmods.echo > 0 && pedals_.echo_n < 24) {
        const double q = chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t), half = q > 0.05 ? 0.25 / q : 0.25;
        pedals_.echo[pedals_.echo_n].due = G.t + (half > 0.6 ? 0.6 : half);
        pedals_.echo[pedals_.echo_n++].pts = pts * gmods.echo;
    }
}

// a streak lost: the Reverb leaves the multiplier a step down from where it was
static void board_broke(void)
{
    const int m = mult_steps();
    pedals_.keep = gmods.soft_miss && m >= 3 ? (m - 2) * 10 : 0;
    if (pedals_.keep)
        pedal_lit(PD_REVERB, 0);
}

static void board_tick(void)
{
    for (int i = 0; i < pedals_.echo_n;)
        if (pedals_.echo[i].due <= G.t) {
            G.score += pedals_.echo[i].pts;
            pedal_lit(PD_DELAY, pedals_.echo[i].pts);
            pedals_.echo[i] = pedals_.echo[--pedals_.echo_n];
        } else
            i++;
    #define AT_IT(PD, C) pedals_.fx[PD].on += ((C) ? 1 - pedals_.fx[PD].on : -pedals_.fx[PD].on) * 0.2f
    AT_IT(PD_OVERDRIVE, G.sp_active);
    AT_IT(PD_PHASER, G.sp_active);
    AT_IT(PD_OCTAVE, G.streak >= 50);
    AT_IT(PD_BOOSTER, board_at(G.t) >= 0.75 && G.t < pedals_.t1 + 1);
    pedals_.fx[PD_FEEDBACK].on = G.perfect_run < 50 ? G.perfect_run / 50.0f : 1;
    #undef AT_IT
}

// a colour that much of the way to white
static uint32_t mix_white(uint32_t c, float k)
{
    uint32_t o = c & 0xff000000u;
    for (int b = 0; b < 24; b += 8) {
        int v = (int)((c >> b) & 255);
        o |= (uint32_t)(v + (int)((255 - v) * k)) << b;
    }
    return o;
}

// ------------------------------------------------------------------------------------------------------ the venue

// the song's band: one of each role's members, the same ones every time you play the song (YargLook's Member)
static bool old_fx(void);
#define HOLD_AGE 0.15                   // how old a held note's flame is kept (past the flash and the ring)

// a per-frame easing step k (at 60 fps) for this drawn frame, which may stand for more than one
static float ease(float k)
{
    return G.fstep == 1 ? k : 1 - powf(1 - k, G.fstep);
}

// 60ths of a second since last time, by the clock: what moves by the frame moves this much. It was counted in updates, one a
// drawn frame and never under one: past 60 fps everything ran fast (at 240 the sparks flew four times too quick and were
// gone in a tenth of a second, the cheer, the pulses and the band's eases as well). About 1 is 1: at 60 as it always was
static float real_step(double * last)
{
    double now = plat_now_us() / 1e6, d = (now - *last) * 60;
    *last = now;
    if (d > 0.85 && d < 1.2)
        return 1;
    return d > 4 ? 4 : d < 0.02 ? 0.02f : (float)d;
}

// whether a member's picture sheet is there (the browser's packs carry only each role's first): picked from those
static bool band_sheet_there(int i)
{
    static signed char there[64];
    if (i < 0 || i >= 64)
        return true;
    if (!there[i]) {
        char path[400];
        snprintf(path, sizeof(path), "%sband/%s.png", plat_asset_dir(), res.band_names[i]);
        there[i] = bakefs_there(path) ? 1 : -1;
    }
    return there[i] > 0;
}

// the last song's venue, kept for the next song in the same place
static Venue3D * kept_venue;
static char kept_venue_zone[48];

// the last song's venue and band let go (the menus' own 3D needs the memory: on the Vita, coming back from a song to
// the song list with World Tour's menu stage loading on top of the song's venue and band ran it out of memory)
void game_release_stage(void)
{
    if (G.venue3d == kept_venue)
        G.venue3d = NULL;
    venue3d_free(kept_venue);
    kept_venue = NULL;
    kept_venue_zone[0] = 0;
    for (int r = 0; r < 4; r++) {
        G.band3d[r] = NULL;
        res_band3d(r, NULL, 0);
    }
    gfx_tidy();
}

// a World Tour song (its own performance script and loops); GHV_ASCUSTOM: tests, played as any other song would be
static bool song_is_wt(const Song * song)
{
#ifndef __vita__
    if (getenv("GHV_ASCUSTOM"))
        return false;
#endif
    return song && !strncmp(song->source, "ghwt:", 5);
}

static void shows_close(int r)
{
    for (int k = 0; k < 3; k++) {
        disc_show_close(G.show[r][k]);
        G.show[r][k] = NULL;
    }
}

static void leaps_close(int r)
{
    for (int k = 0; k < LEAPS; k++) {
        disc_drum_close(G.leap[r][k]);
        G.leap[r][k] = NULL;
    }
    G.leaping[r] = NULL;
    shows_close(r);
    if (r == 0) {
        disc_drum_close(G.drum_end), disc_drum_close(G.drum_wait);
        G.drum_end = G.drum_wait = NULL;
    }
}

// unseen: nobody's drawn (a dark stage, the cover art): only who the guitarist would be, for their highway, no models
static void pick_band(const Song * song, uint32_t h, bool unseen)
{
    static const char * roles[4] = {"drummer", "vocalist", "guitarist", "bassist"};
    const char * taken[4] = {NULL, NULL, NULL, NULL};   // World Tour's rockers already in the band (one each)
#ifndef __vita__
    if (getenv("GHV_BAND")) {
        // tests: this band, "drummer_x vocalist_y guitarist_z bassist_w" (any left out or "-": as picked)
        char b[4][64] = {{0}};
        if (sscanf(getenv("GHV_BAND"), "%63s %63s %63s %63s", b[0], b[1], b[2], b[3]) >= 1)
            for (int r = 0; r < 4; r++)
                if (b[r][0] && strcmp(b[r], "-"))
                    snprintf(cfg.band_pick[r], sizeof(cfg.band_pick[r]), "%s", b[r]);
    }
#endif
    // (the ones the player chose first: whoever's picked at random isn't one of them over again, two Izzys on a stage)
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < res.band_count && cfg.band_pick[r][0]; i++)
            if (res.band_disc[i] && !strcmp(res.band_names[i], cfg.band_pick[r]))
                taken[r] = strchr(res.band_names[i], '_');
    for (int r = 0; r < 4; r++) {
        int found[BAND_MAX];
        int n = 0;
        size_t len = strlen(roles[r]);
        for (int pass = 0; pass < 2 && !n; pass++)
            for (int i = 0; i < res.band_count && n < BAND_MAX; i++)
                if (strncmp(res.band_names[i], roles[r], len) == 0 &&
                    (pass || !cfg.band_pictures || res.band_disc[i] || band_sheet_there(i)))
                    found[n++] = i;
        G.band[r] = NULL;
        G.band_alt[r] = NULL;
        G.band3d[r] = NULL;
        G.band_rise[r] = NULL;
        if (!n || (unseen && r != 2))
            continue;
        uint32_t k = h;
        for (const char * c = roles[r]; *c; c++)
            k = (k ^ (uint8_t)*c) * 16777619u;
        int pick = found[k % n];
        // a World Tour rocker plays one part: not the guitar and the mic at once
        for (int j = 0; j < n && res.band_disc[pick]; j++) {
            const char * who = strchr(res.band_names[pick], '_');
            bool dup = false;
            for (int q = 0; q < 4 && who; q++)
                dup = dup || (q != r && taken[q] && !strcmp(taken[q], who));
            if (!dup)
                break;
            pick = found[(k + j + 1) % n];
        }
        if (res.band_disc[pick] && !cfg.band_pick[r][0])
            taken[r] = strchr(res.band_names[pick], '_');
        bool own = !strcmp(cfg.band_pick[r], "custom") && cfg.rocker_moves[r][0];
        for (int j = 0; j < n; j++)
            if ((cfg.band_pick[r][0] && strcmp(res.band_names[found[j]], cfg.band_pick[r]) == 0) ||
                (own && strcmp(res.band_names[found[j]], cfg.rocker_moves[r]) == 0))
                pick = found[j];            // chosen in the options (their own rocker: whose moves they have)
        if (unseen) {
            if (!strcmp(cfg.highway, "own")) {
                const char * us = strchr(res.band_names[pick], '_');
                G.highway = res_highway(us ? us + 1 : res.band_names[pick]);
            }
            continue;
        }
        // the game's first look: the drawn band, cut out of card, on a picture of the stage. (With World Tour's rockers there its option stood them up instead, in
        // 3D. "bring back the og picture mode" - the user)
        // (made over 2026-12-24: whoever's in the band, on a card of their own - src/cards.c. The drawn ones where a device can't)
        if (cfg.band_pictures && !cards_can()) {
            int can[24], nc = 0;
            for (int i = 0; i < res.drawn_count; i++) {
                char path[400];
                snprintf(path, sizeof(path), "%sband/%s.png", plat_asset_dir(), res.drawn_names[i]);
                if (!strncmp(res.drawn_names[i], roles[r], len) && bakefs_there(path))
                    can[nc++] = i;
            }
            if (nc) {
                leaps_close(r);
                disc_drum_close(G.perf[r]);
                G.perf[r] = NULL;
                G.perf_rocker[r][0] = 0;
                G.band3d[r] = res_band3d(r, NULL, 0);
                G.band[r] = res_band_sheet(r, res.drawn_names[can[(k >> 7) % (uint32_t)nc]]);
                G.band_alt[r] = res_band_alt(r);
                if (r == 2 && !strcmp(cfg.highway, "own")) {
                    const char * us = strchr(res.band_names[pick], '_');
                    G.highway = res_highway(us ? us + 1 : res.band_names[pick]);
                }
                continue;
            }
        }
        // (World Tour's own rockers from the disc: in 3D, in the colours the player chose for them on ROCKERS - their
        // own when nothing's chosen; they were always World Tour's own, so ROCKERS' colours never reached a song)
        bool wt = res.band_disc[pick] && !own;
        G.band3d[r] = cfg.band_pictures && !wt && !cards_can() ? NULL : res_band3d(r, own ? "custom" : res.band_names[pick], band_look(r));
        {
            leaps_close(r);
            disc_drum_close(G.perf[r]);
            G.perf[r] = NULL;
            G.perf_rocker[r][0] = 0;
            if (G.band3d[r] && wt)
                snprintf(G.perf_rocker[r], sizeof(G.perf_rocker[r]), "%s", res.band_names[pick]);
#ifndef __vita__
            if (!getenv(r ? "GHV_NOMOMENTS" : "GHV_NODRUMPERF"))     // tests: their own moves all song
#endif
                if (G.band3d[r] && wt && song_is_wt(song))
                    G.perf[r] = disc_perf_open(res.band_names[pick], song->source + 5, r);
        }
        if (G.band3d[r] && wt && r >= 1)
            // a World Tour song: the guitarist and the bassist play its own loop, as World Tour has them
        {
            // a World Tour song: its own loop; any other: one of World Tour's songs' loops, the same one every time
            // for the same song ("~" + its name: disc_song_frames picks by it), so it moves at the full 48 steps too
            static char anyk[200];
            if (song && !song_is_wt(song))
                snprintf(anyk, sizeof(anyk), "~%s", song->name);
            band3d_song(G.band3d[r], res.band_names[pick], !song ? "" : song_is_wt(song) ? song->source + 5 : anyk);
        }
        if (r == 2 && !strcmp(cfg.highway, "own")) {
            // World Tour: the guitarist's own highway (guitarist_casey: casey's), else the classic one
            const char * nm = res.band_names[pick], * us = strchr(nm, '_');
            G.highway = res_highway(us ? us + 1 : nm);
        }
#ifndef __vita__
        plat_log("band: %s plays %s", roles[r], res.band_names[pick]);
#endif
        if (G.band3d[r]) {
            // the model stands in for the pictures: their sheets (megabytes each) aren't loaded, only a sheet's
            // measures kept for the code that picks frames
            static Tex stand = {.w = 255 * 8, .h = 384 * 8}, kit = {.w = 266 * 8, .h = 232 * 8};
            res_band_sheet(r, NULL);
            G.band[r] = r ? &stand : &kit;
        } else {
            G.band[r] = res_band_sheet(r, res.band_names[pick]);
            G.band_alt[r] = res_band_alt(r);
        }
        G.band_rise[r] = res.band_has_rise[pick] ? res.band_rise[pick] : NULL;
        // (World Tour's own: its jumps, from the disc)
        for (int k = 0; k < LEAPS; k++)
            if (G.perf_rocker[r][0] && r >= 1)
                G.leap[r][k] = disc_leap_open(res.band_names[pick], r, k);
    }
    (void)song;
}

static const char * forced_venue;

void game_force_venue(const char * zone)
{
    forced_venue = zone;
}

// the song's venue: each song always plays the same one (like YargLook's pick), or as the options say
// ---- the picture band's venue, remastered: World Tour's own venue (the player's disc's 3D model) photographed through
// its own wide camera shots as the song loads, instead of the old flat pictures. Each shot twice: the room as its
// lamps light it, and its lights alone (what lights itself, as the bloom has it), which the stage tints with the show's
// colour as it always tinted the pictures' glow. The band's marks are the model's own, where the shot's lens puts them.
// The model is let go again: the song plays on the pictures
#ifdef __vita__
#define PIC_W 1024
#else
#define PIC_W 2048                      // (512 it was: spread over a screen five times as wide, a blur behind a sharp band)
#endif
static Tex * pic_tex[VENUE_SHOTS], * pic_glow[VENUE_SHOTS];
static float pic_marks[VENUE_SHOTS][4][3];
static char pic_zone[48];
static int pic_n;
// and, for the band on cards, one of each of them close: the lens in front of them, them tall beside the highway, the rest of the stage and the band behind
enum { CLOSE = 10 };                    // (G.shot from here on: whose)
static Tex * pic_close[4], * pic_close_glow[4];
static float pic_close_marks[4][4][3];
static unsigned pic_closes;             // (whose there is, a bit each)
static float pic_ox;                    // (how much further than the picture they go at each side: a phone's wide screen, all of it)

static void pics_free(void)
{
    for (int i = 0; i < VENUE_SHOTS; i++)
        tex_free(pic_tex[i]), tex_free(pic_glow[i]), pic_tex[i] = pic_glow[i] = NULL;
    for (int r = 0; r < 4; r++)
        tex_free(pic_close[r]), tex_free(pic_close_glow[r]), pic_close[r] = pic_close_glow[r] = NULL;
    pic_n = 0, pic_closes = 0, pic_zone[0] = 0;
}

static Band3DDraw disc_cam_draw(const DiscCam * c)
{
    float f[3] = {c->fwd[0], c->fwd[1], c->fwd[2]};
    float yaw = atan2f(-f[0], -f[2]), pitch = asinf(f[1] < -1 ? 1 : f[1] > 1 ? -1 : -f[1]);
    float d = 4, th = tanf(c->hfov * 0.5f * 3.14159265f / 180);
    float cyw = cosf(yaw), syw = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float fa[3] = {-syw * cp, -sp, -cyw * cp};
    Band3DDraw cam = {.cx = SCREEN_W * 0.5f, .cy = SCREEN_H * 0.5f, .ppm = SCREEN_W / (2 * d * th), .cam_yaw = yaw,
                      .cam_pitch = pitch, .cam_dist = d};
    for (int i = 0; i < 3; i++)
        cam.pos[i] = -(c->eye[i] + fa[i] * d);
    return cam;
}

// a camera's picture of the venue, and one of what lights itself in it
static bool pic_take(Venue3D * v, const Band3DDraw * cam, Tex ** pic, Tex ** glow)
{
    for (int k = 0; k < 2; k++) {
        Tex ** t = k ? glow : pic;
        if (!*t && (*t = gfx_target_new(PIC_W >> k, PIC_W >> (k + 1))))
            (*t)->flip_v = true;
        if (!*t || !gfx_target_begin(*t))
            return false;
        gfx_2d();
        if (pic_ox > 0)
            gfx_target_wide(pic_ox);
        gfx_rect(-pic_ox, 0, SCREEN_W + 2 * pic_ox, SCREEN_H, RGBA(0, 0, 0, 255));
        if (!k)
            gfx_rect_grad(-pic_ox, 0, SCREEN_W + 2 * pic_ox, SCREEN_H, RGBA(14, 12, 26, 255), RGBA(4, 3, 8, 255));
        static const float amb[3] = {0.30f, 0.27f, 0.34f}, lit[3] = {1.28f, 1.22f, 1.32f};      // (as bright as it goes: the show's lights only ever take from it)
        venue3d_ambient(amb);
        band3d_begin(true);
        venue3d_time(0);
        venue3d_bloom(k == 1);
        venue3d_draw(v, cam, lit);
        venue3d_bloom(false);
        band3d_end();
        gfx_2d();
        gfx_target_wide(0);
        gfx_target_end(*t);
        gfx_target_done(*t);
    }
    return true;
}

static void pics_close(Venue3D * v, const float * const mkp[4], const float front[3])
{
    static const float across[4] = {756, 214, 752, 208}, metre[4] = {120, 164, 160, 160}, foot[4] = {430, 474, 474, 474};
    static const float turns[7] = {0.22f, -0.22f, 0.5f, -0.5f, 0, 0.8f, -0.8f};
    const float fov = 52, F = SCREEN_W * 0.5f / tanf(fov * 0.5f * 3.14159265f / 180);
    pic_closes = 0;
    for (int r = 0; r < 4; r++) {
        const float d = F / metre[r], up = 1.45f;
        for (int k = 0; k < 7; k++) {
            // (from the side they're not on in the picture first: their guitar's toward the lens then)
            const float a = across[r] > 480 ? -turns[k] : turns[k], cs = cosf(a), sn = sinf(a);
            const float dir[3] = {front[0] * cs - front[2] * sn, 0, front[0] * sn + front[2] * cs};
            DiscCam c = {.hfov = fov};
            for (int i = 0; i < 3; i++)
                c.eye[i] = mkp[r][i] + dir[i] * d + (i == 1 ? up : 0);
            bool clear = venue3d_floor(v, c.eye[0], c.eye[2], c.eye[1] + 0.6f, c.eye[1] - 6) < c.eye[1] - 0.35f;
            static const float parts[3] = {0.35f, 1.2f, 1.8f};
            for (int i = 0; i < 3 && clear; i++) {
                const float to[3] = {mkp[r][0], mkp[r][1] + parts[i], mkp[r][2]};
                clear = !venue3d_blocked(v, c.eye, to);
            }
            if (!clear)
                continue;
            // turned so they stand where they should across the picture, and tipped so their feet are
            const float yaw = atanf((across[r] - SCREEN_W * 0.5f) / F), pitch = atanf(up / d) - atanf((foot[r] - SCREEN_H * 0.5f) / F);
            const float m[2] = {-dir[0], -dir[2]}, rt[2] = {-m[1], m[0]};
            const float f[2] = {m[0] * cosf(yaw) - rt[0] * sinf(yaw), m[1] * cosf(yaw) - rt[1] * sinf(yaw)};
            c.fwd[0] = f[0] * cosf(pitch), c.fwd[1] = -sinf(pitch), c.fwd[2] = f[1] * cosf(pitch);
            const Band3DDraw cam = disc_cam_draw(&c);
            if (!pic_take(v, &cam, &pic_close[r], &pic_close_glow[r]))
                return;
            for (int q = 0; q < 4; q++) {
                float * o = pic_close_marks[r][q];
                if (!band3d_screen(&cam, mkp[q], &o[0], &o[1], &o[2]))
                    o[2] = 0;           // (behind the lens)
                // (or right in front of whoever it's of)
                else if (q != r && o[2] > pic_close_marks[r][r][2] * 1.2f && fabsf(o[0] - across[r]) < 420)
                    o[2] = 0;
            }
            for (int q = 0; q < r; q++)         // (theirs was only worked out after the ones before)
                if (pic_close_marks[r][q][2] > pic_close_marks[r][r][2] * 1.2f && fabsf(pic_close_marks[r][q][0] - across[r]) < 420)
                    pic_close_marks[r][q][2] = 0;
            pic_closes |= 1u << r;
            break;
        }
    }
    plat_log("pictures: close ones of %d of them (%x)", __builtin_popcount(pic_closes), pic_closes);
}

static int venue_pictures(const char * zone)
{
    float ox = 0;
#ifndef __vita__
    {
        int x, y, w, h, fw, fh;
        plat_view(&x, &y, &w, &h, &fw, &fh);
        if (w > 0 && x >= 2 && fh < h + 4)
            ox = (float)x * SCREEN_W / w;
        ox = ox > 260 ? 0 : ox;
    }
#endif
    if (pic_n && !strcmp(pic_zone, zone) && (pic_closes || !cards_can()) && fabsf(ox - pic_ox) < 1)
        return pic_n;
    pic_ox = ox;
    pic_n = 0, pic_closes = 0;
    pic_zone[0] = 0;
    if (!disc_venue_dir())
        return 0;
    char have[600];
    snprintf(have, sizeof(have), "%s%s.v3d", disc_venue_dir(), zone);
    if (!bakefs_there(have))
        return 0;
    int64_t t0 = plat_now_us();
    Venue3D * v = venue3d_load(zone);
    // World Tour has no shot of the whole band (its wide ones leave someone out): the pictures' own four, as the old
    // pictures had them (the wide one, from stage left, from stage right, low in front), aimed from the crowd's side at
    // the band's own marks, backed off until all four stand in it
    float mid[3] = {0, 0, 0}, front[3] = {0, 0, 0};
    const float * mkp[4];
    bool marks = v != NULL;
    for (int r = 0; r < 4 && marks; r++)
        marks = (mkp[r] = venue3d_mark(v, r)) != NULL;
    if (marks) {
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 3; k++)
                mid[k] += mkp[r][k] / 4;
        // the crowd's way: from the drummer (at the back) through the front line's middle
        for (int k = 0; k < 3; k += 2)
            front[k] = (mkp[1][k] + mkp[2][k] + mkp[3][k]) / 3 - mkp[0][k];
        float l = hypotf(front[0], front[2]);
        if (l < 0.1f)
            front[0] = 0, front[2] = 1, l = 1;
        front[0] /= l, front[2] /= l;
    }
    static const float turn[VENUE_SHOTS] = {0, 0.42f, -0.42f, 0}, high[VENUE_SHOTS] = {2.6f, 2.2f, 2.2f, 1.2f},
                       fov[VENUE_SHOTS] = {62, 56, 56, 66};
    for (int pass = 0; pass < 2 && marks && !pic_n; pass++)
        for (int sh = 0; sh < VENUE_SHOTS && pic_n < VENUE_SHOTS; sh++) {
            float cs = cosf(turn[sh]), sn = sinf(turn[sh]);
            float dir[3] = {front[0] * cs - front[2] * sn, 0, front[0] * sn + front[2] * cs};
            Band3DDraw cam;
            float mk[4][3];
            bool ok = false;
            for (float dist = 5; dist < 26 && !ok; dist += 0.5f) {
                DiscCam c = {0};
                c.hfov = fov[sh];
                float at[3] = {mid[0], mid[1] + 1.1f, mid[2]};
                for (int k = 0; k < 3; k++)
                    c.eye[k] = at[k] + dir[k] * dist;
                c.eye[1] = mid[1] + high[sh];
                float fl = 0;
                for (int k = 0; k < 3; k++)
                    c.fwd[k] = at[k] - c.eye[k], fl += c.fwd[k] * c.fwd[k];
                fl = sqrtf(fl);
                for (int k = 0; k < 3; k++)
                    c.fwd[k] /= fl;
                cam = disc_cam_draw(&c);
                bool seen = true;
                for (int r = 0; r < 4 && seen; r++) {
                    float head[3] = {mkp[r][0], mkp[r][1] + 2.0f, mkp[r][2]}, hx, hy, hp;
                    seen = band3d_screen(&cam, mkp[r], &mk[r][0], &mk[r][1], &mk[r][2]) && mk[r][0] > 60 &&
                           mk[r][0] < SCREEN_W - 60 && mk[r][1] < SCREEN_H - 20 && band3d_screen(&cam, head, &hx, &hy, &hp) && hy > 10;
                }
                ok = seen && (pass == 1 || shot_fits((const float (*)[3])mk));
            }
#ifndef __vita__
            if (getenv("GHV_PICLOG"))
                plat_log("pic shot %d pass %d: %s", sh, pass, ok ? "made" : "no fit");
#endif
            if (!ok)
                continue;
            if (!pic_take(v, &cam, &pic_tex[pic_n], &pic_glow[pic_n])) {
                venue3d_free(v);
                return pic_n;
            }
            memcpy(pic_marks[pic_n], mk, sizeof(mk));
            pic_n++;
        }
    if (marks && pic_n && cards_can())
        pics_close(v, mkp, front);
    venue3d_free(v);
    if (pic_n)
        snprintf(pic_zone, sizeof(pic_zone), "%s", zone);
    plat_log("pictures: %s photographed in %d shots%s, %d ms", zone, pic_n, v ? "" : " (no model)",
             (int)((plat_now_us() - t0) / 1000));
    return pic_n;
}

static void room_expose(void);
static void stage_k_test(void);
static void shade_setup(void);
static void pick_venue(const Song * song)
{
    G.venue = G.venue_lights = G.venue_blur = NULL;
    G.venue3d = NULL;
    memset(shade.who, 0, sizeof(shade.who)), shade.of = NULL;
    G.cine_shot = -1;
    G.cine_real = -1;
    G.cine_slot = -1000;
    G.venue_title = NULL;
    G.marks = NULL;
#ifndef __vita__
    if (!forced_venue && getenv("GHV_VENUE"))      // tests: this venue
        forced_venue = getenv("GHV_VENUE");
    if (!forced_venue && getenv("GHV_GIG"))        // tests: this venue as a career gig asks for it
        forced_venue = getenv("GHV_GIG");
#endif
    if (!res.venue_count || (!forced_venue && strcmp(cfg.venue, "classic") == 0))
        return;
    const char * zone = NULL;
    uint32_t h = 2166136261u;
    for (const char * c = song->artist; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    h = (h ^ '|') * 16777619u;
    for (const char * c = song->name; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    // With World Tour's own venues imported, a song's venue is one of them (in 3D): the other games' stages are only
    // pictures, and World Tour never played on them
    const char * wtz[64], * any3d[64];
    int nwt = 0, nany = 0;
    for (int i = 0; i < res.venue_count && nany < 64 && disc_venue_dir(); i++) {   // (pictures too: made from them)
        char have[600];
        snprintf(have, sizeof(have), "%s%s.v3d", disc_venue_dir(), res.venue_zones[i]);
        if (bakefs_there(have)) {
            any3d[nany++] = res.venue_zones[i];
            // a concert venue has World Tour's own cameras; the tutorial's dark rehearsal room (soundcheck) has none -
            // picked for a song it was a black void (the user: "some don't have nothing at all"). Only when chosen by
            // name. (Tool's was the other: it has a stage of ours now, band3d.c's tool_stage)
            snprintf(have, sizeof(have), "%s%s.cam", disc_venue_dir(), res.venue_zones[i]);
            if (bakefs_size(have) > 0 || !strcmp(res.venue_zones[i], "tool"))
                wtz[nwt++] = res.venue_zones[i];
        }
    }
    if (!nwt)
        for (int i = 0; i < nany; i++)
            wtz[nwt++] = any3d[i];      // (an older import without the cameras: every 3D venue, as before)
    if (forced_venue)
        zone = forced_venue;
    else if (strcmp(cfg.venue, "song") == 0) {
        zone = nwt ? wtz[h % nwt] : res.venue_zones[h % res.venue_count];
    } else if (strcmp(cfg.venue, "random") == 0)
        zone = nwt ? wtz[rand() % nwt] : res.venue_zones[rand() % res.venue_count];
    else
        zone = cfg.venue;
    if (nwt && !forced_venue) {
        // every venue in 3D: a stage chosen in Options that only the other games had (a picture, never World Tour's)
        // is one of World Tour's for that song
        bool has3d = false;
        for (int i = 0; i < nany && !has3d; i++)
            has3d = !strcmp(any3d[i], zone);
        if (!has3d)
            zone = wtz[h % nwt];
    }
    // a stage chosen for it (a career gig: half of them the other games' stages, only pictures - the user: "some venues
    // are 2d") played in one of World Tour's rooms like it, under the gig's own name
    const char * gig_title = NULL;
    bool by_test = false;
#ifndef __vita__
    by_test = getenv("GHV_VENUE") != NULL;      // (tests: the venue asked for, as it is)
#endif
    if (forced_venue && nany && !by_test) {
        bool has3d = false;
        for (int i = 0; i < nany && !has3d; i++)
            has3d = !strcmp(any3d[i], zone);
        if (!has3d) {
            static const char * const like[][2] = {
                {"nashville", "fairgrounds"}, {"neworleans", "bayou"}, {"starwood", "hob"}, {"forum", "newyork"},
                {"meadowlands", "ballpark"}, {"dragrace", "fairgrounds"}, {"london", "newyork"}, {"paris", "cathedral"},
                {"dublin", "hob"}, {"norway", "goth"}, {"donnington", "metalfest"}, {"tushino", "military"},
                {"cairo", "harbor"}, {"carhenge", "fairgrounds"}, {"stone", "castle"}, {"s_stage", "studio"},
                {"justice", "metalfest"}, {"mop", "recordstore"}, {"freakshow", "goth"}, {"icecave", "castle"},
                {"lhc", "scifi"}, {"space", "scifi"}};
            const char * to = NULL;
            for (size_t k = 0; k < sizeof(like) / sizeof(like[0]) && !to; k++)
                if (!strcmp(like[k][0], zone))
                    to = like[k][1];
            bool there = false;
            for (int i = 0; to && i < nany && !there; i++)
                there = !strcmp(any3d[i], to);
            gig_title = res_venue_title(zone);
            zone = there ? to : wtz[h % nwt];
        }
    }
    G.shots = 0;
    G.shot = 0;
    G.unstaged = cfg.backdrop != 0;
    if (G.unstaged) {
        // Dark, or the song's cover, behind the highway: no venue, crowd or band is ever drawn, so none is loaded. They all
        // were: 229 parts, 1024 people and 109 MB of textures behind a black screen - on the user's Vita, set just so because
        // it crashed, most of its graphics memory. The gig's name and the guitarist's highway stay
        G.venue_title = gig_title ? gig_title : res_venue_title(zone);
        snprintf(G.venue_zone, sizeof(G.venue_zone), "%s", zone);
        game_release_stage();
        res_venue(NULL, &G.venue, &G.venue_lights);
        G.nreal = G.ntesla = 0;
        G.cine_real = -1;
        G.wt = G.wt_built = false;
        ls_load(NULL);
        wtcrowd_free();
        for (int r = 0; r < 4; r++) {
            leaps_close(r);
            disc_drum_close(G.perf[r]);
            G.perf[r] = NULL;
            G.perf_rocker[r][0] = 0;
        }
        memset(G.band, 0, sizeof(G.band));
        if (!cfg.no_band)
            pick_band(song, h, true);
        plat_log("stage: none (%s): not loaded", cfg.backdrop == 2 ? "dark" : "the cover");
    } else if (res_venue(zone, &G.venue, &G.venue_lights)) {
        G.venue_title = gig_title ? gig_title : res_venue_title(zone);
        snprintf(G.venue_zone, sizeof(G.venue_zone), "%s", zone);
        G.venue_blur = NULL;            // never the picture out of focus: the venue's model, or its picture as it is
        {
            // the venue's model, kept while the songs are in the same place (game_release_stage lets it go)
            Venue3D * kept = kept_venue;
            char * kept_zone = kept_venue_zone;
            if (cfg.band_pictures) {         // (the whole stage too is the venue in 3D: its own wide shots)
                venue3d_free(kept);
                kept = NULL;
                kept_zone[0] = 0;
            } else if (!kept || strcmp(kept_zone, zone) != 0) {
                venue3d_free(kept);
                kept = NULL;
                // only the player's own disc's model: the shipped ones (an old bake, turned and thinned to holes)
                // broke up into shards behind a close shot. Without the disc the venue's picture is behind the band
                char have[600] = "";
                if (disc_venue_dir())
                    snprintf(have, sizeof(have), "%s%s.v3d", disc_venue_dir(), zone);
#ifndef __vita__
                if (getenv("GHV_SHIPPED3D"))
                    kept = venue3d_load(zone);  // tests: the shipped model as it was
#endif
                if (have[0] && bakefs_there(have))
                    kept = venue3d_load(zone);
                snprintf(kept_zone, sizeof(kept_venue_zone), "%s", zone);
            }
            kept_venue = kept;
            G.venue3d = kept;
            G.nreal = G.venue3d ? disc_cameras(zone, G.real, 64) : 0;
#ifndef __vita__
            if (getenv("GHV_NOREAL"))
                G.nreal = 0;            // tests: the game's own close shots on a disc venue
#endif
            G.cine_real = -1;
            G.wt = G.venue3d && wtcam_load(zone);
            G.ntesla = 0;
            if (G.venue3d && disc_venue_dir()) {
                char tp[600], line[128];
                snprintf(tp, sizeof(tp), "%s%s.tsl", disc_venue_dir(), zone);
                FILE * tf = fopen(tp, "r");
                while (tf && G.ntesla < 16 && fgets(line, sizeof(line), tf))
                    if (sscanf(line, "%f %f %f", &G.tesla[G.ntesla][0], &G.tesla[G.ntesla][1], &G.tesla[G.ntesla][2]) == 3)
                        G.ntesla++;
                if (tf)
                    fclose(tf);
            }
            if (!(G.venue3d && ls_load(zone)))
                ls_load(NULL);          // (none: the game's own lighting)
            if (G.venue3d) {
                room_lamps_n = ls_world_lights(room_lamp, ROOM_LAMPS);
                stage_k_test();
                venue3d_lamps(G.venue3d, room_lamp, ls_ready() && venue3d_disc(G.venue3d) ? room_lamps_n : 0, rig_k[5]);
                room_expose();
                if (venue3d_disc(G.venue3d))
                    shade_setup();
            }
            if (!(G.venue3d && wtcrowd_load(zone)))
                wtcrowd_free();         // (none: the game's own crowd)
#ifndef __vita__
            if (getenv("GHV_OLDCAM"))
                G.wt = false;           // tests: the game's own director on a disc venue
#endif
            G.wt_built = false;
        }
        G.marks = res_venue_marks(zone);
        G.shot_tex[0] = G.venue;
        G.shot_glow[0] = G.venue_lights;
        G.shot_marks[0] = G.marks;
        G.shots = 1;
        // the other angles, all loaded now so a cut never waits on the card
        int want = cfg.still_camera ? 1 : res_venue_shot_count(zone);
        int64_t t0 = plat_now_us();
        for (int k = 1; k < want; k++) {
            const float (*mk)[3] = res_venue_shot_marks(zone, k);
            if (!mk)
                break;
            if (!shot_fits(mk))
                continue;               // the band would stand in the air in it: an angle left out
            if (!res_venue_shot(zone, k, &G.shot_tex[G.shots], &G.shot_glow[G.shots]))
                break;
            G.shot_marks[G.shots] = mk;
            G.shots++;
        }
        if (G.shots > 1)
            plat_log("loaded: %d venue shots %d ms", G.shots - 1, (int)((plat_now_us() - t0) / 1000));
        // the picture band on World Tour's venue: its own pictures of it, made now from the disc's model
        int np = cfg.band_pictures && !cfg.backdrop ? venue_pictures(zone) : 0;
        if (!cfg.band_pictures && pic_zone[0])
            pics_free();                // (the 3D stage again: eighty megabytes of them on a PC)
        if (np) {
            for (int k = 0; k < np; k++) {
                G.shot_tex[k] = pic_tex[k];
                G.shot_glow[k] = pic_glow[k];
                G.shot_marks[k] = (const float (*)[3])pic_marks[k];
            }
            G.shots = cfg.still_camera ? 1 : np;
            G.venue = G.shot_tex[0];
            G.venue_lights = G.shot_glow[0];
            G.marks = G.shot_marks[0];
        }
        if (cfg.no_band)
            memset(G.band, 0, sizeof(G.band));
        else
            pick_band(song, h, false);
    }
    for (int i = 0; i < 3; i++)
        G.stage_col[i] = G.light_col[i] = G.key_col[i] = 0.8f;
    G.show_t = -1e9;
}

static void draw_band(double beat);
static void freeze_watch_crowd(void);
static void cine_direct(double beat, bool solo);
static uint32_t with_alpha(uint32_t c, float a);
static uint32_t col3(const float c[3], float a);
static void sprite_rot(const Sprite * s, float x, float y, float w, float h, float px, float py, float angle,
                       uint32_t col);

// A big moment of the song's: the jets of fire by turns with the gas, and every other one fireworks too, where the stage is in the open; paper: over the band and the crowd as well
static void stage_big(bool paper)
{
    const int n = G.big_n++;
#ifdef __vita__
    G.pyro_t = G.t;                 // (the gas is big soft shapes one over another: what its GPU is slowest at)
#else
    if (n % 2 == 1)
        G.gas_t = G.t;
    else
        G.pyro_t = G.t;
#endif
    if (n % 2 == 1 && G.t - G.rocket_t > 14)
        G.rocket_t = G.t;
    if (paper && G.t - G.paper_t > 12)
        G.paper_t = G.t;
}

static void party(void)
{
    if (G.t - G.party_t > 1.5)
        G.party_t = G.t;
}

// where a member really stands, in the venue picture's pixels: x, y of the feet, pixels per metre. The venues' own marks
// can be off the screen or behind the rock meter, so they're brought in to where they're seen. The singer's is behind
// the highway: beside the kit they can be seen
// The 3D band's shots, as Guitar Hero's camera frames them: what the camera looks at (metres up from their feet), how
// many metres of them fill the screen's height at the cut and by its end (it pushes in), the orbit and the pitch at
// both ends (degrees; a negative pitch looks up at them), how far the camera stands (the nearer, the more the lens
// bends), and where on the screen the target lands (sx on the left: mirrored for whoever is on the right)
typedef struct {
    int anchor;                 // what it looks at: 0 the head, 1 the chest, 2 the pelvis, 3 the fret hand, 4 the picking hand (the drummer's: 3 his
                                // snare and hi-hat, 4 his toms and ride)
    float up;                   // and this far above it (metres)
    float vis0, vis1, yaw0, yaw1, pitch0, pitch1, dist, sx, sy;
} CineShot;
enum { CS_MEDIUM, CS_HERO, CS_FACE, CS_NECK, CS_DRUMS, CS_LINE, CS_WAIST, CS_FRET, CS_PICK, CS_PLAY, CS_COUNT };
static CineShot cine_shots[CS_COUNT] = {   // not const: GHV_SHOTDEF (tests) retunes one
    // Framings from the real World Tour camera QBs (z_studio_cameras.txt): FOV and stand-off turned into metres of
    // height at the subject. Only the band's close shots change; the highway keeps its own camera.
    // Angles and stand-off from z_studio_cameras.txt, corrected for the engine's per-player side mirroring; height of
    // frame kept readable (the raw 17-21 degree FOVs were far too tight at these distances).
    // (the close shots keep the head and hands above the highway: the board's far end is at about 42% down, so a
    // chest at 42% or lower is already behind it)
    [CS_MEDIUM] = {1, 0.02f, 1.58f, 1.38f, 30, 20, -3, -2, 2.20f, 0.25f, 0.40f},    // guitarist_closeup
    [CS_HERO] = {2, 0.0f, 2.30f, 2.05f, 38, 24, -20, -16, 2.6f, 0.21f, 0.46f},      // from the floor, legs long
    [CS_FACE] = {0, 0.07f, 1.25f, 1.12f, -28, -18, -20, -16, 1.40f, 0.50f, 0.30f},  // singer_closeup (mirrored side)
    [CS_NECK] = {1, -0.06f, 1.45f, 1.28f, -30, -18, -2, 2, 2.9f, 0.43f, 0.40f},    // from the neck's side
    [CS_DRUMS] = {0, 0.08f, 1.48f, 1.32f, 38, 26, 16, 12, 3.0f, 0.27f, 0.34f},    // drummer_closeup: from a little above the cymbals (at 6-3 degrees the crash sat across her face, 2026-12-11), the sticks and the hands still read
    [CS_LINE] = {2, 0.25f, 5.0f, 4.5f, 10, -6, -8, -6, 8.0f, 0.50f, 0.27f},         // the whole band strung across
    [CS_WAIST] = {1, -0.10f, 1.82f, 1.64f, 61, 40, -15, -11, 1.90f, 0.25f, 0.46f},  // bassist_closeup (a bit wider and lower than the QB: at 1.68 m with the chest 40% down a hunched guitarist's head left the top of the picture)
    [CS_FRET] = {3, 0.0f, 0.66f, 0.56f, 24, 36, 16, 19, 1.55f, 0.70f, 0.40f},       // the fret hand at work (beside the board's gems): from the front and above, down onto the neck (from -48..-34 and below, the lens saw the legs and the guitar's back, the hand behind the highway - swept on solos, 2026-12-13)
    [CS_PICK] = {1, 0.02f, 1.58f, 1.38f, 30, 20, -3, -2, 2.20f, 0.25f, 0.40f},      // (the guitars': cine_axe)
    [CS_PLAY] = {1, 0.02f, 1.58f, 1.38f, 30, 20, -3, -2, 2.20f, 0.25f, 0.40f},
};

// Whoever plays a guitar, by our own shots. They all play right-handed: on the left of the picture the face, the body and
// the strumming hand fill the free side, and the neck crosses over the highway's far end with the fret hand on it, the
// headstock short of the clock. (The guitarist was on the right: the neck ran off the picture's edge, the hand behind
// the clock and stars, and in the tight shot the chest stood in the middle behind the notes, a body with no head.)
// Angles swept on both of them, 2026-12-23; the yaw's the camera's own (cine_side -1), the other side's its mirror
static CineShot cine_axe[CS_COUNT] = {
    [CS_MEDIUM] = {1, 0.02f, 1.46f, 1.32f, -30, -16, -5, -3, 2.40f, 0.33f, 0.40f},
    [CS_HERO] = {2, 0.0f, 2.20f, 2.00f, -34, -20, -19, -16, 2.60f, 0.30f, 0.46f},
    [CS_NECK] = {1, -0.06f, 1.18f, 1.06f, -24, -6, -8, -1, 2.20f, 0.36f, 0.40f},    // the face, the whole guitar and both hands
    [CS_WAIST] = {1, -0.10f, 1.70f, 1.52f, 2, -14, -14, -10, 1.90f, 0.31f, 0.46f},
    // the hands at work, close ("eu quero closes nos instrumentos e nas maos"): the fret hand along the neck, the picking hand over the strings; then
    // both of them and the face, from a little below
    [CS_FRET] = {3, 0.0f, 0.49f, 0.43f, -26, -12, 1, 7, 1.50f, 0.25f, 0.33f},
    [CS_PICK] = {4, 0.0f, 0.60f, 0.53f, -12, 6, 5, 0, 1.50f, 0.25f, 0.33f},
    [CS_PLAY] = {1, -0.04f, 1.28f, 1.14f, -38, -27, -8, -3, 1.80f, 0.30f, 0.42f},
};

// The drummer, six ways by turns, always from the side he's turned to (his hi-hat's: from the other he was a profile against the wall behind the kit, and
// one time in five the picture was that): in front, from above onto his hands and the heads, over the hi-hat; and every other one close on the sticks. Angles swept, 2026-12-23
enum { KIT_SHOTS = 9 };
static CineShot cine_kit[KIT_SHOTS] = {
    {0, 0.06f, 1.75f, 1.58f, 46, 34, 23, 19, 3.2f, 0.27f, 0.34f},
    {4, 0.00f, 1.02f, 0.90f, 54, 42, 35, 31, 2.4f, 0.26f, 0.33f},       // (both sticks over the toms)
    {0, 0.00f, 1.85f, 1.65f, 16, 28, 27, 22, 3.3f, 0.29f, 0.36f},
    {3, 0.00f, 0.98f, 0.86f, 124, 110, 38, 34, 2.4f, 0.26f, 0.33f},     // (over his shoulder, onto the snare)
    {0, 0.05f, 1.66f, 1.50f, 68, 56, 17, 13, 3.0f, 0.27f, 0.34f},
    {4, 0.00f, 1.00f, 0.88f, 102, 90, 25, 21, 2.4f, 0.26f, 0.33f},      // (along the toms from his side)
    // and the whole of him at it in the middle of the picture, over the highway's far end: from the front and above, from the front low past the toms, round his side. (To the
    // left of the board half the picture was the wall behind him)
    {0, -0.02f, 2.55f, 2.30f, 22, 6, 27, 23, 3.8f, 0.50f, 0.17f},
    {0, 0.02f, 2.15f, 1.95f, -14, 10, 13, 11, 3.4f, 0.50f, 0.18f},
    {0, 0.00f, 2.40f, 2.15f, 74, 52, 24, 20, 3.6f, 0.52f, 0.17f},
};

// (the bassist's: across the stage and turned the other way, to the middle of it - from the guitarist's side it was their back)
static CineShot cine_bass_play = {1, -0.04f, 1.28f, 1.14f, 36, 25, 2, 6, 1.80f, 0.30f, 0.42f};

// whoever plays a guitar, close, by turns: the fret hand, both hands and the face, the picking hand, the face and the neck
static int cine_hands(int turn)
{
    static const int8_t by[4] = {CS_FRET, CS_PLAY, CS_PICK, CS_NECK};
    return by[turn & 3];
}

// (the hands another way, every other time: the fret hand from above, the picking hand along the strings from the tail. From the body's side the
// forearm was in the way)
static CineShot cine_axe2[2] = {{3, 0.0f, 0.51f, 0.45f, -30, -16, 28, 23, 1.50f, 0.25f, 0.33f}, {4, 0.0f, 0.62f, 0.54f, -60, -44, 11, 5, 1.50f, 0.25f, 0.33f}};

// Which of the drummer's six it is now: the next in turn with nothing between it and him, from the side he's turned to. (One answer was kept for all of
// them, the first one's: where a chain hung in its way the drummer was always shot from the other side, a mirror of angles made for this one, and half
// of those saw the back of a head, right behind the highway)
static bool kit_clear[KIT_SHOTS] = {true, true, true, true, true, true, true, true, true};
static int kit_pick = -1;               // (one of them chosen: shot_doctor)
static int kit_shot_now(void)
{
    if (kit_pick >= 0)
        return kit_pick;
    // (the ones in the middle twice as often as the six at the side; close on the sticks now and then)
    static const uint8_t by[12] = {6, 0, 7, 1, 8, 2, 6, 3, 7, 4, 8, 5};
    const int i = by[((int)floor(G.cine_t0 / 4) % 12 + 12) % 12];
    if (G.cine_side > 0)
        return i % 4 ? 0 : 2;           // (none is: the ones in front, from the other side)
    for (int k = 0; k < KIT_SHOTS; k++)
        if (kit_clear[(i + k) % KIT_SHOTS])
            return (i + k) % KIT_SHOTS;
    return i;
}

static inline const CineShot * cine_def(int shot, int who)
{
    if (who >= 2 && (shot == CS_FRET || shot == CS_PICK) && ((int)floor(G.cine_t0 / 4) & 1))
        return &cine_axe2[shot == CS_PICK];
    if (shot == CS_PLAY && who == 3)
        return &cine_bass_play;
    if (shot == CS_DRUMS && who == 0)
        return &cine_kit[kit_shot_now()];
    return who >= 2 && cine_axe[shot].dist > 0 ? &cine_axe[shot] : &cine_shots[shot];
}

// where each stands in the band-line shot (metres: x across the stage, y up, z toward the audience)
// the same World Tour line-up the real venue files mark: kit back centre, singer front centre on the mic, guitar and
// bass either side. cine_mark() adds the camera's stand-off to z, so those marks are stored 2.4 m nearer.
static const float cine_line[4][3] = {{0, 0.3f, -2.4f}, {0, 0, 0.6f}, {2.5f, 0, 0.1f}, {-2.5f, 0, 0.1f}};

// a groove's frames a moment can borrow the strum arm from: two frames and their strummed pair, all real ones
static bool pre_fa2_ok(Band3DStrum st)
{
    return st.fa >= 0 && st.fb >= 0 && st.fa2 > 0 && st.fb2 > 0 && st.fa2 < BAND3D_LIVE && st.fb2 < BAND3D_LIVE &&
           st.fb < BAND3D_LIVE;
}

// whether a venue angle's marks leave the guitarists where they stand. member_spot keeps them clear of the board and
// the rock meter; an angle with one of them close to the camera, in front of the highway, had them shoved up and over
// into the air off the stage's edge (a ballpark's guitarist 165 pixels off her mark)
static bool shot_fits(const float (*mk)[3])
{
    for (int r = 2; r < 4; r++) {
        float x = r == 3 ? mk[r][0] + 34 : mk[r][0], y = mk[r][1];
        float cx = r == 3 ? fminf(fmaxf(x, 244), 262) : fminf(fmaxf(fminf(x, 850), 738), 858), cy = fminf(y, 318);
        if (hypotf(cx - x, cy - y) > 70)
            return false;
    }
    return true;
}

static void member_spot(int r, float m[3])
{
    if (!G.marks) {
        // (a venue with no marks for its picture - World Tour's soundcheck: the game crashed reading them)
        m[0] = SCREEN_W * (0.2f + 0.2f * r);
        m[1] = SCREEN_H * 0.55f;
        m[2] = 60;
        return;
    }
    m[0] = G.marks[r][0];
    m[1] = G.marks[r][1];
    m[2] = G.marks[r][2];
    if (G.shot >= CLOSE)
        return;                         // (a close one: just where the lens has them)
    if (r == 1) {
        // the singer stands forward of the kit, clear of the far end of the board
        m[0] = fminf(G.marks[0][0] - G.marks[0][2] * 1.35f, 322);
        m[1] = fmaxf(G.marks[0][1] + 24, 262);
        m[2] = G.marks[0][2] * 1.25f;
    }
    if (r == 0 && cfg.band_pictures)
        m[1] -= 0.7f * m[2], m[2] *= 1.15f;     // (up on a riser: only the drummer's hair showed over the board)
    if (r < 2)
        return;
    m[0] = r == 3 ? fmaxf(m[0] + 34, 244) : fminf(m[0], 850);
    m[1] = fminf(m[1], 318);
    {
        // they keep their spots clear of the board in every shot; a shot only makes them nearer or further
        const float (*wide)[3] = G.shot_marks[0] ? G.shot_marks[0] : G.marks;
        float ratio = wide[r][2] > 1 ? G.marks[r][2] / wide[r][2] : 1;
        ratio = ratio < 0.85f ? 0.85f : ratio > 1.3f ? 1.3f : ratio;
        m[2] = fminf(wide[r][2], 118) * 1.1f * ratio;
    }
    const BandPart * b = &G.band_part[r];
    m[0] += b->walk * m[2];
    m[1] += b->front * 26;
    m[2] *= 1 + b->front * 0.2f;
    // wherever they wander, out of the way of the board and the rock meter. In the venue's other angles never shoved
    // far from where they stand in the picture: one whose mark was well inside those had them standing in the air
    // beyond the stage's edge. (The main angle looks along the stage: a mark below the picture's bottom, as many are,
    // is brought up onto its floor)
    m[0] = r == 3 ? fminf(fmaxf(m[0], 222), 262) : fminf(fmaxf(m[0], 738), 858);
    if (G.shot_marks[0] && G.marks != G.shot_marks[0]) {
        float mx = (r == 3 ? G.marks[r][0] + 34 : G.marks[r][0]) + b->walk * m[2], my = G.marks[r][1] + b->front * 26;
        m[0] = fminf(fmaxf(m[0], mx - 60), mx + 60);
        m[1] = fmaxf(m[1], my - 40);
    }
    if (r == 3 && G.band[1]) {
        // and never into the singer, who stands just right of them: half a body's width apart at least
        float v[3];
        member_spot(1, v);
        m[0] = fminf(m[0], v[0] - (v[2] + m[2]) * 0.42f);
    }
#ifndef __vita__
    static int spotlog = -1;
    if (spotlog < 0)
        spotlog = getenv("GHV_SPOTLOG") != NULL;
    if (spotlog)                        // tests: the venue's mark for them and where they're put
        fprintf(stderr, "spot r%d mark %.0f %.0f %.0f -> %.0f %.0f %.0f\n", r, G.marks[r][0], G.marks[r][1], G.marks[r][2],
                m[0], m[1], m[2]);
#endif
}

// the place along the neck the fret hand settles at: one of three (by the nut, a few frets up, the middle of the neck)
// by where the notes have been lately, with a margin past each edge so the hand doesn't go back and forth over one
static float hand_place_for(float lane, float cur)
{
    static const float place[3] = {0.35f, 0.85f, 1.35f}, edge[2] = {1.3f, 2.5f};
    int now = cur < 0.6f ? 0 : cur < 1.1f ? 1 : 2, want = now;
    if (now < 2 && lane > edge[now] + 0.45f)
        want = now + 1;
    if (now > 0 && lane < edge[now - 1] - 0.45f)
        want = now - 1;
    return place[want];
}

// a guitarist out in a solo of their own part
static bool band_soloing(int r)
{
    const Part * p = G.band_part[r].part;
    for (int k = 0; p && k < p->solo_count; k++)
        if (p->solos[k].start / 1e6 <= G.t && G.t < p->solos[k].end / 1e6)
            return true;
    return false;
}

// they don't stand on one mark: a new spot every four bars, walking there, and out to the front for their solos
static void band_wander(double beat)
{
    (void)beat;
    for (int r = 2; r < 4; r++) {
        BandPart * b = &G.band_part[r];
        // They keep their marks. Any sideways move without a step is a slide, and the user sees it however slow it
        // is ("they still slide"): the old drift to a new spot every four bars (and the step out for a solo) glided
        // the whole body across the stage. Their life comes from the loops' weight shift, the head and the moments,
        // which move them with the clip's own feet.
        b->walk *= 0.86f;
        b->front *= 0.86f;
    }
}

// ---- World Tour's band moments in a song that isn't World Tour's (its own come from its performance script): the
// chart's own structure says where - a chorus's first bar the band together (a jam, singing at one mic), the guitar
// part's solos the guitarist's solo clips, a verse a singer's move, a bridge or a breakdown the guitarist's or the
// bassist's - each one on a beat, at its own place in the beat, played at the speed that puts its own song's tempo
// on this one's (only those within a quarter of it). The same song always gets the same ones (from its name)
typedef struct {
    DiscMoment m;
    char group[40];             // a moment of two or three together: its name without the member's letter; "" alone
    char who[4];                // (together: whose it is - "gsb")
} PlanMoment;

static uint32_t plan_rand_state;
static uint32_t plan_rand(void)
{
    plan_rand_state = plan_rand_state * 1664525u + 1013904223u;
    return plan_rand_state >> 8;
}

static void moment_group(const char * name, char * group, size_t gl, char * who)
{
    group[0] = who[0] = 0;
    const char * us = strchr(name, '_');
    if (!us || us - name < 2 || us - name > 3)
        return;
    for (const char * c = name; c < us; c++)
        if (*c != 'g' && *c != 's' && *c != 'b')
            return;
    memcpy(who, name, (size_t)(us - name));
    who[us - name] = 0;
    // "gsb_g_jam02" -> "gsb_jam02"; "gsb_pretty_jamming01_g" -> "gsb_pretty_jamming01"
    char tmp[40];
    snprintf(tmp, sizeof(tmp), "%s", us + 1);
    size_t tl = strlen(tmp);
    if (tl > 2 && tmp[1] == '_' && strchr("gsb", tmp[0]))
        snprintf(group, gl, "%.*s_%s", (int)(us - name), name, tmp + 2);
    else if (tl > 2 && tmp[tl - 2] == '_' && strchr("gsb", tmp[tl - 1])) {
        tmp[tl - 2] = 0;
        snprintf(group, gl, "%.*s_%s", (int)(us - name), name, tmp);
    }
}

// the beat line at or after t (µs), and the beat's length there (ms); measure: only a bar's first beat
static bool plan_beat(int32_t t, bool measure, int32_t * at, float * beat_ms)
{
    const Chart * c = G.chart;
    for (int i = 0; c && i + 1 < c->beat_count; i++) {
        if (c->beats[i].time < t || (measure && c->beats[i].kind != 0))
            continue;
        int j = i + 1;
        while (j < c->beat_count && c->beats[j].time <= c->beats[i].time)
            j++;
        if (j >= c->beat_count)
            return false;
        *at = c->beats[i].time;
        *beat_ms = (c->beats[j].time - c->beats[i].time) / 1000.0f;
        return *beat_ms > 150 && *beat_ms < 2000;
    }
    return false;
}

// the speed a moment wants on a beat of beat_ms (its own beat's length over this one, halved or doubled to the
// nearest); 0: too far off
static float plan_rate(const DiscMoment * m, float beat_ms)
{
    float r = m->beat_ms / beat_ms;
    while (r > 1.41f)
        r *= 0.5f;
    while (r < 0.71f)
        r *= 2;
    // (a quarter either way: a moment a fifth faster or slower than it was captured still looks played, and only
    // the tightest window left a song of ours a handful of moments)
    return r >= 0.76f && r <= 1.32f ? r : 0;
}

enum { PLAN_POOL = 600, PLAN_MAX = 96 };
static PlanMoment plan_pool[4][PLAN_POOL];
static int plan_n[4];
static DiscPlan plan_out[4][PLAN_MAX];
static int plan_cnt[4];
static double plan_busy[4];

static uint32_t plan_recent[4][6];     // each member's last moments (keys): not the same one again straight away

static bool plan_was_recent(int r, uint32_t key)
{
    for (int i = 0; i < 6; i++)
        if (plan_recent[r][i] == key)
            return true;
    return false;
}

// r free from at for len seconds: none of their moments placed so far within 3 s of it (they're placed out of order:
// the sections' first, then the rest filled in round them)
static bool plan_free(int r, double at, double len)
{
    for (int i = 0; i < plan_cnt[r]; i++) {
        const DiscPlan * o = &plan_out[r][i];
        double ol = o->len_ms / 1000.0 / o->rate;
        if (at < o->at + ol + 3 && at + len + 3 > o->at)
            return false;
    }
    return true;
}

// the first time at or after t that isn't inside one of r's moments (or its 3 s after)
static double plan_next_free(int r, double t)
{
    for (bool moved = true; moved;) {
        moved = false;
        for (int i = 0; i < plan_cnt[r]; i++) {
            const DiscPlan * o = &plan_out[r][i];
            double end = o->at + o->len_ms / 1000.0 / o->rate + 3;
            if (t >= o->at - 0.5 && t < end) {
                t = end;
                moved = true;
            }
        }
    }
    return t;
}

// whether a guitarist's or bassist's part keeps playing through at .. at + len (seconds): a World Tour moment is a
// capture of someone playing all through it, so laid over their part's rests (a break, the bass out for a verse, the
// song's quiet bars) they strummed away at nothing, and the notes coming back mid-moment went unplayed (the user: "the
// guys don't properly play what's actually being played sometimes"). Notes from within a second of its start to
// within a second of its end, none of the silences between (a note's sustain counts as playing) over 1.6 s. No
// chart for them: anything goes (their stem decides their loop)
#define PLAN_GAP 1.6
static bool plan_fits(int r, double at, double len)
{
    if (r < 2)
        return true;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOPLANFIT") != NULL;      // tests: moments wherever, as before
    if (off)
        return true;
#endif
    const Part * p = G.band_part[r].part;
    if (!p || p->note_count <= 0)
        return true;
    double end = at + len, played = at - 1.0;       // (playing up to here so far)
    bool any = false;
    for (int i = 0; i < p->note_count; i++) {
        double t = p->notes[i].time / 1e6, e = (p->notes[i].time + (double)p->notes[i].len) / 1e6;
        if (e < at - 1.0)
            continue;
        if (t > end)
            break;
        if (t - played > (any ? PLAN_GAP : 1.0))
            return false;               // (a silence inside it, or nothing near its start)
        any = true;
        played = fmax(played, fmax(t, e));
    }
    return any && end - played <= 1.0;
}

static bool vox_quiet_only(void)
{
#ifndef __vita__
    return getenv("GHV_VOXQUIET") != NULL;
#else
    return false;
#endif
}

static double part_silence(const Part * p, double t0, double t1);
static bool plan_put(int r, const DiscMoment * m, double at, float rate)
{
    double len = m->len_ms / 1000.0 / rate;
    if (r >= 2 && part_silence(G.band_part[r].part, at, at + len) > fmax(1.6, 0.35 * len))
        return false;                   // (a solo, a kick, a jam: not while they've nothing to play)
    if (plan_cnt[r] >= PLAN_MAX || !plan_free(r, at, len) || at + len > G.last_note_end + 2 || at < 1)
        return false;
    // the singer's moments (another song's, made to its words: mic away, crouching, kicking) only where nobody sings
    // here - placed on the verse's words, he thrashed about with the mic down while the lines went by
    // (No longer: the singer's moments were kept off his lines - he only did anything between them, the user: "why
    // did you make it so the vocalist only does the animations when there's no singing". The mic's brought to his
    // mouth while he sings (band3d's mic_to_mouth), whatever the move. GHV_VOXQUIET: kept off the lines, as before)
    if (r == 1 && vox_quiet_only() && vox_busy(at - 0.3, at + len + 0.3))
        return false;
    if (r == 1 && !vox_quiet_only()) {
        // Most of World Tour's singer moves are sung (to the camera, pointing, at the mic): those where there are
        // words, and the others (a jam, a clap, a jump, the crowd pointed at, the stand swung) where there aren't -
        // an instrumental gets those only, not a man singing to nothing. Unknown (no vocal chart): anything
        bool none = G.song && G.song->instrumental && !G.vocal;
        int sung = none ? 0 : vox_end() > 0 ? vox_busy(at + 0.2, at + len - 0.2) : -1;
        bool sing_move = strstr(m->name, "sing") != NULL;
        if (sung == 0 && sing_move)
            return false;
        if (sung == 1 && !sing_move && ((((uint32_t)(at * 1000) ^ m->key) * 2654435761u) >> 31))
            return false;       // (half of them: a sung move first, the rest for a change)
    }
    if (!plan_fits(r, at, len))
        return false;
    plan_out[r][plan_cnt[r]++] = (DiscPlan){at, m->key, rate, m->len_ms, false};
    memmove(&plan_recent[r][1], &plan_recent[r][0], sizeof(plan_recent[r][0]) * 5);
    plan_recent[r][0] = m->key;
#ifndef __vita__
    if (getenv("GHV_PLANLOG"))
        plat_log("plan: member %d at %.2f s: %s x%.2f (%.1f s)", r, at, m->name, rate, len);
#endif
    plan_busy[r] = at + len + 3;        // (a few seconds of their own moves before the next)
    return true;
}

// one of r's moments alone at a beat at or after t (want: a name part, "solo"; avoid: one it mustn't have); a random
// one of those close enough in tempo
static bool plan_single(int r, int32_t t, const char * want, const char * avoid)
{
    int32_t bt;
    float bms;
    if (!plan_beat(t, true, &bt, &bms))
        return false;
    int pick[PLAN_POOL], np = 0;
    for (int i = 0; i < plan_n[r]; i++) {
        const PlanMoment * pm = &plan_pool[r][i];
        if (pm->group[0] || (want && !strstr(pm->m.name, want)) || (avoid && strstr(pm->m.name, avoid)) || !plan_rate(&pm->m, bms))
            continue;
        pick[np++] = i;
    }
#ifndef __vita__
    if (getenv("GHV_PLANDBG"))
        fprintf(stderr, "plandbg r%d t%.2f beat %.0f ms: %d of %d\n", r, t / 1e6, bms, np, plan_n[r]);
#endif
    if (!np)
        return false;
    {
        // (one not just had, where there are others)
        int fresh[PLAN_POOL], nf = 0;
        for (int i = 0; i < np; i++)
            if (!plan_was_recent(r, plan_pool[r][pick[i]].m.key))
                fresh[nf++] = pick[i];
        if (nf) {
            memcpy(pick, fresh, sizeof(int) * (size_t)nf);
            np = nf;
        }
    }
    const DiscMoment * m = &plan_pool[r][pick[plan_rand() % np]].m;
    float rate = plan_rate(m, bms);
    return plan_put(r, m, bt / 1e6 + m->phase / 1000.0 * bms / 1000.0, rate);
}

// the band together at a bar at or after t: a moment whose members all have their part of it, all free then
static bool plan_together(int32_t t)
{
    int32_t bt;
    float bms;
    if (!plan_beat(t, true, &bt, &bms))
        return false;
    int cand[PLAN_POOL], nc = 0;
    for (int i = 0; i < plan_n[1]; i++) {           // (every together moment has the singer or the guitarist)
        const PlanMoment * pm = &plan_pool[1][i];
        if (pm->group[0] && plan_rate(&pm->m, bms))
            cand[nc++] = i;
    }
    for (int i = 0; i < plan_n[2]; i++) {
        const PlanMoment * pm = &plan_pool[2][i];
        if (pm->group[0] && !strchr(pm->who, 's') && plan_rate(&pm->m, bms))
            cand[nc++] = 1000 + i;
    }
    for (int tries = 0; tries < 12 && nc; tries++) {
        int c = cand[plan_rand() % nc];
        const PlanMoment * lead = c >= 1000 ? &plan_pool[2][c - 1000] : &plan_pool[1][c];
        const DiscMoment * part[4] = {NULL};
        bool all = true;
        for (const char * w = lead->who; *w && all; w++) {
            int r = *w == 's' ? 1 : *w == 'g' ? 2 : 3;
            if (!G.perf_rocker[r][0] || G.perf[r]) {
                all = false;
                break;
            }
            for (int i = 0; i < plan_n[r] && !part[r]; i++)
                if (!strcmp(plan_pool[r][i].group, lead->group) && plan_pool[r][i].m.beat_ms == lead->m.beat_ms)
                    part[r] = &plan_pool[r][i].m;
            all = part[r] != NULL;
        }
        if (!all)
            continue;
        double at = bt / 1e6 + lead->m.phase / 1000.0 * bms / 1000.0;
        float rate = plan_rate(&lead->m, bms);
        bool free_all = true;
        for (int r = 1; r < 4; r++)
            free_all = free_all && (!part[r] || (plan_free(r, at, part[r]->len_ms / 1000.0 / rate) && plan_cnt[r] < PLAN_MAX &&
                                                  plan_fits(r, at, part[r]->len_ms / 1000.0 / rate) &&
                                                  (r != 1 || !vox_quiet_only() || !vox_busy(at - 0.3, at + part[r]->len_ms / 1000.0 / rate + 0.3))));
        if (!free_all)
            continue;           // (another of them: one with the singer, mid-line, failed every together moment)
        for (int r = 1; r < 4; r++)
            if (part[r] && plan_put(r, part[r], at, rate))
                plan_out[r][plan_cnt[r] - 1].together = true;
        return true;
    }
    return false;
}

// A singer's performance was made to another song: they sing into the mic and hold it out to the crowd, or let it hang, where that one's words had it, and in
// ours a quarter of the sung time it was away from their mouth (four tenths in one). Which bar of it they're in at each of the song's, then: on from one to the
// next as it was made, and now and then a step to another place in it (both on the beat, the one mixed into the other), so the mic's at their mouth where
// there are words and the rest falls where there are none. The cheapest way through the whole song: a sung bar without the mic costs a bar, a step about half
#define SING_BARS 1024
static struct {
    int n[2], bars[2];                  // the song's bars planned (0: none), and the performance's own
    int16_t at[2][SING_BARS];           // the performance's bar at each
    float s[2];                         // its beats for each of the song's, as planned
} sing_plan;

// how many of a performance's beats go by for each of the song's
static float show_speed(float made, double bpm, float s, float over, float under)
{
    while (bpm * s > made * over)
        s *= 0.5f;
    while (bpm * s < made * under)
        s *= 2;
    return s;
}

// tests (GHV_ANYSTEP): a step to any other place, as dear as any other; the harder performance at once, wherever they are in it
static bool any_step(void)
{
#ifdef __vita__
    return false;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_ANYSTEP") != NULL;
    return v;
#endif
}

static int member_hidden[4];            // frames each has been out of the picture

static void sing_plan_make(float bpm)
{
    memset(&sing_plan, 0, sizeof(sing_plan));
#ifndef __vita__
    if (getenv("GHV_NOSINGPLAN"))
        return;                         // tests: as it was made, whatever the words
#endif
    const double end = vox_end();
    if (end <= 0 || bpm < 20)
        return;
    for (int k = 0; k < 2; k++) {
        static float away[256];
        const int beats = disc_show_mic(G.show[1][k], away, 256), B = beats / 4;
        if (B < 4)
            continue;
        const float s = show_speed(disc_show_bpm(G.show[1][k]), bpm, 1, 1.42f, 0.71f);
        const int S = (int)fmin(SING_BARS, ceil(chart_quarters(G.chart, end + 4) * s / 4) + 1);
        float * cost = malloc((size_t)B * 2 * sizeof(float));
        int16_t * from = malloc((size_t)S * (size_t)B * sizeof(int16_t));
        // what a step costs, from a bar's end to another's start (they're made half a beat before it): a little, and as much more as the two poses
        // are unlike. (It was the same for any: she went from arms up at one end of the stage to a crouch at the other)
        float * shape = malloc((size_t)B * SHOW_SHAPE * sizeof(float)), * step = malloc((size_t)B * (size_t)B * sizeof(float));
        if (S < 2 || !cost || !from || !shape || !step) {
            free(cost), free(from), free(shape), free(step);
            continue;
        }
        for (int b = 0; b < B; b++)
            disc_show_shape(G.show[1][k], 4 * b - 0.5, shape + b * SHOW_SHAPE);
        for (int b = 0; b < B; b++)
            for (int c = 0; c < B; c++) {
                const int e = (b + 1) % B;
                step[b * B + c] = e == c ? 0 : any_step() ? 0.45f : 0.2f + 1.3f * disc_show_apart(shape + e * SHOW_SHAPE, shape + c * SHOW_SHAPE);
            }
        double t = 0;
        for (int j = 0; j < S; j++) {
            // how much of this bar is sung (its time by the chart's own beats: found going up from the last bar's)
            float sung = 0;
            const double t0 = t, q1 = (j + 1) * 4 / s;
            double lo = t0, hi = t0 + 30;
            for (int i = 0; i < 24; i++) {
                const double mid = (lo + hi) / 2;
                if (chart_quarters(G.chart, mid) < q1)
                    lo = mid;
                else
                    hi = mid;
            }
            t = hi;
            for (int e = 0; e < 8; e++)
                sung += vox_busy(t0 + (t - t0) * e / 8, t0 + (t - t0) * (e + 1) / 8) / 8.0f;
            float * now = cost + (j & 1) * B, * was = cost + (~j & 1) * B;
            for (int c = 0; c < B; c++) {
                float a = 0;
                for (int b = 0; b < 4; b++)
                    a += away[c * 4 + b] / 4;
                int best = (c + B - 1) % B;             // (on from the bar before it)
                for (int b = 0; b < B && j; b++)
                    best = was[b] + step[b * B + c] < was[best] + step[best * B + c] ? b : best;
                from[j * B + c] = (int16_t)best;
                now[c] = sung * a + 0.1f * (1 - sung) * (1 - a) + (j ? was[best] + step[best * B + c] : 0);
            }
        }
        const float * last = cost + ((S - 1) & 1) * B;
        int c = 0, steps = 0;
        for (int i = 1; i < B; i++)
            c = last[i] < last[c] ? i : c;
        const float total = last[c];
        float apart = 0;
        for (int j = S - 1; j >= 0; j--) {
            sing_plan.at[k][j] = (int16_t)c;
            const int b = from[j * B + c];
            if (j && b != (c + B - 1) % B)
                steps++, apart += disc_show_apart(shape + (b + 1) % B * SHOW_SHAPE, shape + c * SHOW_SHAPE);
            c = b;
        }
        sing_plan.n[k] = S, sing_plan.bars[k] = B, sing_plan.s[k] = s;
        plat_log("singer: performance %d planned to the words: %d of its bars over %d, %d steps between poses %.0f cm apart, %.1f bars' worth away", k, B, S, steps,
                 steps ? apart * 100 / steps : 0, total);
        free(cost), free(from), free(shape), free(step);
    }
}

// The singer's, the guitarist's and the bassist's performances for this song: World Tour's own for its songs, else ones made to its tempo and as hard as it's
// played (how many notes a second). A second, harder one for the big sections
static void hard_make(void);
static void shows_open(const Song * song)
{
    const Part * most = NULL;
    for (int p = 0; G.chart && p < PART_VOCALS; p++) {
        const Part * q = p == PART_DRUMS || p == PART_KEYS ? NULL : chart_part(G.chart, p, 3);
        most = q && (!most || q->note_count > most->note_count) ? q : most;
    }
#ifndef __vita__
    if (getenv("GHV_NOSHOW"))
        return;                         // tests: the short loops, as before
#endif
    hard_make();
#ifndef __vita__
    if (getenv("GHV_MOVEDUMP"))
        disc_moves_dump(getenv("GHV_MOVEDUMP"));
#endif
    if (!song || !most || most->note_count < 8)
        return;
    const double t0 = most->notes[0].time / 1e6, t1 = most->notes[most->note_count - 1].time / 1e6;
    if (t1 - t0 < 5)
        return;
    const float bpm = (float)((chart_quarters(G.chart, t1) - chart_quarters(G.chart, t0)) * 60 / (t1 - t0));
    const float nps = (float)(most->note_count / (t1 - t0));
    const int heat = nps < 2.8f ? 0 : nps < 5 ? 1 : 2;
    uint32_t h = 2166136261u;
    for (const char * c = song->name; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    const char * own = song_is_wt(song) ? song->source + 5 : NULL;
    int first = 1;
#ifndef __vita__
    if (getenv("GHV_NOSINGSHOW"))
        first = 2;                      // tests: the singer's short loops, the mic in the hand
#endif
    for (int r = first; r < 4; r++) {
        BandPart * bp = &G.band_part[r];
        bp->show_s[0] = bp->show_s[1] = bp->show_s[2] = bp->show_to = 0;
        bp->show_in[0] = bp->show_in[1] = bp->show_in[2] = 1;
        if (!G.perf_rocker[r][0] || !G.band3d[r])
            continue;
        // (the song again: they have them already. Another song's band is picked afresh, and these let go of)
        if (!G.show[r][0])
            G.show[r][0] = disc_show_open(G.perf_rocker[r], r, own, h + r * 7919u, bpm, heat, r == 3 ? disc_show_key(G.show[2][0]) : 0);
        if (G.show[r][0] && !G.show[r][1])
            G.show[r][1] = disc_show_open(G.perf_rocker[r], r, NULL, h + r * 7919u + 1, bpm, heat < 2 ? heat + 1 : 2, disc_show_key(G.show[r][0]));
#ifndef __vita__
        if (!getenv("GHV_NOREST"))      // tests: at it all through their silences, as before
#endif
        if (G.show[r][0] && !G.show[r][2])
            G.show[r][2] = disc_show_calm(G.perf_rocker[r], r, bpm, r == 3 ? disc_show_key(G.show[2][2]) : 0);
        for (int k = 0; k < 3; k++)
            bp->show_k[k] = 4.0 * ((h >> (r * 4 + k * 3)) % 24);     // (not every song from the same bar of it)
    }
    sing_plan_make(bpm);
#ifndef __vita__
    plat_log("shows: %.0f bpm, %.1f notes a second: heat %d", bpm, nps, heat);
#endif
}

// What somebody's to do otherwise - another place in their performance, the harder one, waiting, a moment of theirs - begins as the picture cuts, or while they're out of it, and nobody sees
// how. In plain view, one body melting into another in the middle of the stage, it was "the singer just teleports to the next animation" (the user). A cut that's about to come is waited for, and
// the camera's asked for cuts where the song has changes in it (cuts_for_them). Where it never cuts - the whole stage from one place - they're mixed as they were, where the two are most alike
static struct {
    double key, t, next;                // the shot that's on, when it came on, and when the next one does (the song's seconds; 1e9: none in sight)
} pic = {0, -1e9, 1e9};
#define CUT_WAIT 2.4                    // (no longer than this)
#define BAND_LEAD 0.035                 // the 3D band's moves are shown this much ahead of the song, to land on it

static double cine_key(void);
static bool hard_at(int r, double t);
static bool wt_track_cam(void);

static void cut_watch(void)
{
    const double k = cine_key();
    if (k != pic.key) {
        pic.key = k, pic.t = G.t;
#ifndef __vita__
        if (getenv("GHV_SINGLOG"))
            fprintf(stderr, "cut %.4f shot %d who %d note %d%s next %.2f\n", G.t, G.cine_shot, G.cine_who, G.wtv_ok ? G.wtv.note : -1, wt_track_cam() ? " its own" : "", pic.next);
#endif
    }
    // (Star Power, everybody at their hardest: known only as it comes. A cut to it, and one as it's over)
    static bool star;
    if (G.sp_active != star) {
        star = G.sp_active;
        if (G.wt && G.wtv_ok && G.t > 0 && (star || !hard_at(1, G.t + 0.5)) && wtcam_want(G.t + 0.15, G.t + 1.4, star ? -2 : -1) >= 0)
            pic.next = fmin(pic.next, wtcam_next(G.t));
    }
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOCUTS") != NULL;         // tests: every change in plain view, as before
    if (off)
        pic.t = -1e9, pic.next = 1e9;
#endif
}

static bool jumbo_on;                   // the big screen's own picture's being drawn (draw_jumbotron)
static void band_first(double beat, bool solo);
static void shot_watch(double beat);

// 1: the picture's just cut; 2: they're out of it; 0: anybody'd see
static bool band_dry;                   // draw_band poses whoever's changed, and draws nothing (band_first)
static int unseen(int r)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOCUTS") != NULL;
    if (off)
        return 0;
#endif
    return pic.t == G.t ? 1 : member_hidden[r] > 2 ? 2 : 0;
}

// a chorus, a solo, the outro: by what a section's called
static bool big_name(const char * name)
{
    char low[60];
    size_t k = 0;
    for (const char * n = name; *n && k + 1 < sizeof(low); n++)
        if (isalpha((unsigned char)*n))
            low[k++] = (char)tolower((unsigned char)*n);
    low[k] = 0;
    return strstr(low, "chorus") || strstr(low, "solo") || strstr(low, "outro");
}

// which look of a chart's own light show a cue of it is (-1: it's something else)
static int cue_look(const char * name)
{
    static const struct { const char * name; int mode; } looks[] = {
        {"verse", CUE_VERSE}, {"chorus", CUE_CHORUS}, {"manual cool", CUE_COOL}, {"loop cool", CUE_COOL},
        {"manual warm", CUE_WARM}, {"loop warm", CUE_WARM}, {"dischord", CUE_DISCHORD}, {"stomp", CUE_STOMP},
        {"harmony", CUE_HARMONY}, {"frenzy", CUE_FRENZY}, {"silhouettes", CUE_SILHOUETTE},
        {"silhouettes spot", CUE_SILHOUETTE_SPOT}, {"searchlights", CUE_SEARCH}, {"sweep", CUE_SEARCH},
        {"strobe slow", CUE_STROBE_SLOW}, {"strobe fast", CUE_STROBE_FAST}, {"blackout slow", CUE_BLACK_SLOW},
        {"blackout fast", CUE_BLACK_FAST}, {"blackout spot", CUE_BLACK_SPOT}, {"bre", CUE_BRE}, {"intro", CUE_INTRO},
        {"default", CUE_NONE}};
    for (size_t k = 0; k < sizeof(looks) / sizeof(looks[0]); k++)
        if (!strcmp(name, looks[k].name))
            return looks[k].mode;
    return -1;
}

// Where the song wants the band at their hardest: its big sections, and where its own light show is a chorus's or a frenzy. Worked out as it loads, so that what they change to can wait for the
// picture to cut. (One for less than three seconds, or a break in one, is none)
enum { HARD_MOST = 256 };
static struct {
    int n;
    float t[HARD_MOST];
    bool on[HARD_MOST];
} hard_;

static void hard_make(void)
{
    const Chart * c = G.chart;
    hard_.n = 0;
    bool big = false, cue = false, was = false;
    for (int s = 0, q = 0; c && (s < c->section_count || q < c->cue_count) && hard_.n < HARD_MOST;) {
        const double ts = s < c->section_count ? c->sections[s].time / 1e6 : 1e12, tq = q < c->cue_count ? c->cues[q].time / 1e6 : 1e12, t = fmin(ts, tq);
        for (; s < c->section_count && c->sections[s].time / 1e6 <= t; s++)
            if (strncasecmp(c->sections[s].name, "ugc", 3)) {
                static const char * const more[4] = {"refrain", "hook", "ending", "coda"};
                big = big_name(c->sections[s].name);
                for (int k = 0; k < 4 && !c->cue_count; k++)
                    for (const char * n = c->sections[s].name; *n && !big; n++)
                        big = !strncasecmp(n, more[k], strlen(more[k]));
            }
        for (; q < c->cue_count && c->cues[q].time / 1e6 <= t; q++) {
            const int look = cue_look(c->cues[q].name);
            if (look >= 0)
                cue = look == CUE_CHORUS || look == CUE_FRENZY;
        }
        const bool on = big || cue;
        if (on == was)
            continue;
        was = on;
        if (hard_.n && t - hard_.t[hard_.n - 1] < 3)
            hard_.n--;                      // (the short one before it's gone, and this with it)
        else
            hard_.t[hard_.n] = (float)t, hard_.on[hard_.n++] = on;
    }
}

// whether a member's to be at their hardest at a time in the song
static bool hard_at(int r, double t)
{
    int lo = 0, hi = hard_.n;
    while (lo < hi) {
        const int m = (lo + hi) / 2;
        if (hard_.t[m] <= t)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo > 0 && hard_.on[lo - 1])
        return true;
    const Part * p = r >= 2 ? G.band_part[r].part : NULL;
    for (int k = 0; p && k < p->solo_count; k++)
        if (p->solos[k].start / 1e6 <= t && t < p->solos[k].end / 1e6)
            return true;
    return false;
}

// Where they are in them now: a beat of it for each of the song's (for every two, a fast song; two, a slow one), a bar's first on a bar's
// first. Taken there smoothly as the tempo changes; heavy: on the way to the harder one (soon: whether they'll be in a second's time). True: they've changed what they do, all at once
static bool show_tick(int r, double beat, double bpm, bool heavy, bool soon)
{
    if (jumbo_on)
        return false;
    BandPart * bp = &G.band_part[r];
    const double dt = G.t - bp->show_t;
    bp->show_t = G.t;
    const bool cut = dt < 0 || dt > 0.3;
    const int now = cut ? 0 : unseen(r);
    const bool wait = !now && pic.next - G.t < CUT_WAIT;
    bool anew = false;
    if (cut)
        bp->show_due[0] = bp->show_due[1] = bp->show_late = 0, bp->show_bar[0] = bp->show_bar[1] = -1;
    for (int k = 0; k < 3; k++) {
        if (!G.show[r][k])
            continue;
        const float made = disc_show_bpm(G.show[r][k]);
        float s = bp->show_s[k];
        const bool fresh = s <= 0 || cut;
        if (fresh)
            s = 1;
        s = show_speed(made, bpm, s, fresh ? 1.42f : 1.7f, fresh ? 0.71f : 0.58f);      // (once begun, not back and forth at an edge)
        bp->show_s[k] = s;
        const double go = cut ? 0 : dt * bpm / 60 * s, most = fresh ? 4 : dt * 0.6;
        double off = remainder(beat * s - (bp->show_k[k] + go), 4);
        if (r == 1 && k < 2 && sing_plan.n[k] && s == sing_plan.s[k]) {
            // (the singer: where the words want them, half a beat before the bar, a phrase begins early. At a cut the next bar's already, if that's less than a second away)
            const double bars = (beat * s + 0.5) / 4;
            int j = (int)floor(bars);
            if (bp->show_bar[k] == j + 1 || (now == 1 && (j + 1 - bars) * 4 * 60 / (bpm * s) < 0.9))
                j++;
            const int at = j < 0 ? 0 : j >= sing_plan.n[k] ? sing_plan.n[k] - 1 : j;
            const double round_ = 4.0 * sing_plan.bars[k], want = 4.0 * (sing_plan.at[k][at] + j - at) + beat * s - 4.0 * j;
            off = remainder(want - (bp->show_k[k] + go), round_);
            const bool seen = bp->rest < 1 && (k ? bp->show_to > 0 : bp->show_to < 1);
            if (fabs(off) <= 1.5)
                bp->show_due[k] = 0;
            else if (!fresh && !now && seen && wait && (bp->show_due[k] == 0 || G.t - bp->show_due[k] < CUT_WAIT)) {
                bp->show_due[k] = bp->show_due[k] == 0 ? G.t : bp->show_due[k];
                off = 0;                        // (on as they are till it cuts)
            } else {
#ifndef __vita__
                if (getenv("GHV_SINGLOG"))
                    fprintf(stderr, "singstep t%.4f clock %.4f performance %d from %.2f to %.2f shown %.2f %s\n", G.t, plat_now_us() / 1e6, k, bp->show_k[k], bp->show_k[k] + off, bp->show_to,
                            fresh ? "afresh" : now == 1 ? "at a cut" : now ? "out of the picture" : seen ? "seen" : "unseen");
#endif
                const bool once = fresh || now || !seen;
                bp->show_was[k] = bp->show_k[k];
                bp->show_in[k] = once ? 1 : 0;
                bp->show_k[k] += off;
                bp->show_bar[k] = j, bp->show_due[k] = 0;
                anew = anew || (now && seen);
                off = 0;
            }
        }
        bp->show_k[k] += go + (off > most ? most : off < -most ? -most : off);
        bp->show_was[k] += go;
        bp->show_in[k] = cut ? 1 : fminf(1, bp->show_in[k] + (float)dt / fmaxf(0.55f, fminf(1.1f, 75 / (float)bpm)));     // (nothing to come from at a song's start)
        if (now && bp->show_in[k] < 1)
            bp->show_in[k] = 1, anew = true;
    }
    // to the harder one and back: at a cut; or over on whichever of the next few beats has the two most alike (one looked at a frame)
    enum { AHEAD = 5 };
    const bool both = G.show[r][0] && G.show[r][1];
    const float goal = heavy && G.show[r][1] ? 1 : 0;
    if (cut || any_step() || !both)
        bp->show_goal = goal, bp->show_look = 0, bp->show_late = 0;
    else if (now) {
        const float to = now == 1 ? soon : heavy == soon ? heavy : bp->show_goal;
        anew = anew || (bp->show_to != to && bp->rest < 1);
#ifndef __vita__
        if (bp->show_to != to && getenv("GHV_SINGLOG"))
            fprintf(stderr, "change r%d t%.3f to the %s performance %s\n", r, G.t, to ? "harder" : "first", now == 1 ? "at a cut" : "out of the picture");
#endif
        bp->show_goal = bp->show_to = to, bp->show_look = 0, bp->show_late = 0;
    } else if (goal == bp->show_goal || heavy != soon)
        bp->show_look = 0, bp->show_late = goal == bp->show_goal ? 0 : bp->show_late;
    else if (wait && (bp->show_late == 0 || G.t - bp->show_late < CUT_WAIT))
        bp->show_late = bp->show_late == 0 ? G.t : bp->show_late;
    else if (bp->show_look < AHEAD) {
        float a[SHOW_SHAPE], b[SHOW_SHAPE];
        const int i = bp->show_look++;
        if (i == 0)
            bp->show_look_at = ceil(beat), bp->show_best = 1e9f;
        disc_show_shape(G.show[r][0], bp->show_k[0] + (bp->show_look_at + i - beat) * bp->show_s[0], a);
        disc_show_shape(G.show[r][1], bp->show_k[1] + (bp->show_look_at + i - beat) * bp->show_s[1], b);
        const float d = disc_show_apart(a, b) + 0.02f * i;
        if (d < bp->show_best)
            bp->show_best = d, bp->show_when = bp->show_look_at + i;
    } else if (beat >= bp->show_when - 0.4 * bpm / 60) {
        bp->show_goal = goal;                   // (half way over on that beat)
#ifndef __vita__
        if (getenv("GHV_SINGLOG"))
            fprintf(stderr, "change r%d t%.3f to the %s performance seen\n", r, G.t, goal ? "harder" : "first");
#endif
    }
    const float step = cut ? 1 : (float)dt / 0.8f, d = bp->show_goal - bp->show_to;
    bp->show_to += d > step ? step : d < -step ? -step : d;
#ifndef __vita__
    if (r == 1 && getenv("GHV_SINGLOG"))
        fprintf(stderr, "singshow t%.4f clock %.4f to %.3f in %.2f %.2f\n", G.t, plat_now_us() / 1e6, bp->show_to, bp->show_in[0], bp->show_in[1]);
    if (getenv("GHV_SHOWLOG"))          // tests: the song's beat, and theirs
        fprintf(stderr, "show r%d t%.4f beat %.4f at %.3f x%.1f, %.3f x%.1f, to %.2f\n", r, G.t, beat, bp->show_k[0], bp->show_s[0], bp->show_k[1], bp->show_s[1], bp->show_to);
#endif
    return anew;
}

// How far on the way into waiting a member is. Their part's silent, and not about to come in: a silence of three and a half seconds or more (two and a
// half for a drummer), known ahead from the chart. They rocked on right through it - jumped, kicked, banged their heads and played nothing; the drummer
// nodded the same two beats over and over ("aniimations when idle ... pretty fuckd" - the user)
// (true: they did, all at once: the picture's just cut)
static bool rest_tick(int r, bool playing)
{
    if (jumbo_on)
        return false;                   // (the stage's own view says what they do; the big screen shows it)
    BandPart * bp = &G.band_part[r];
    const double dt = G.t - bp->rest_t;
    const bool cut = dt < 0 || dt > 0.5;
    const int now = cut ? 0 : unseen(r);
    bp->rest_t = G.t;
    double since = 0, till = 0;
    bool known = true;
    if (r == 1 && G.song && G.song->instrumental && !G.vocal)
        since = till = 1e9;
    else if (r == 1 ? vox_end() > 0 : bp->part != NULL) {
        if (r == 1)
            vox_gap(G.t, &since, &till);
        else {
            since = G.t - bp->held;
            till = bp->next < bp->part->note_count ? bp->part->notes[bp->next].time / 1e6 - G.t : 1e9;
        }
    } else
        known = false;
    if (!known) {
        // (no chart of theirs to look ahead in: by what's heard of them)
        bp->quiet = playing || cut ? 0 : bp->quiet + dt;
        since = bp->quiet, till = bp->quiet > 2.5 ? 10 : 0;
    }
    bool rest = (since > (r ? 0.9 : 0.55) || (bp->rest >= 1 && since > 0.1)) && till > (r ? 0.75 : 0.95) && since + till > (r ? 3.5 : 2.5);
    if (r == 0 && G.t < 0 && till + G.t < 5)
        rest = false;                   // (he counts it in)
    if (now == 1 && !(r == 0 && G.t < 0)) {
        // (at a cut: waiting already, where that's about to be; at it again already, where they're about to come in)
        rest = rest || (since > 0.25 && till > 3 && since + till > 3.5);
        if (rest && till < 2.3)
            rest = false, bp->rest_not = G.t + till;
    }
    if (cut || G.t > bp->rest_not)
        bp->rest_not = 0;
    rest = rest && bp->rest_not == 0;
    const float goal = rest ? 1 : 0, d = goal - bp->rest;
    const double next = pic.next - G.t;
    bool anew = false;
    if (now && d != 0)
        bp->rest = goal, anew = true;
    else if (!cut && (bp->rest == 0 || bp->rest == 1) && d != 0 && (rest ? next < 1.8 : next < till - 0.12))
        ;                               // (it's about to cut: then)
    else {
        const float step = cut ? 1 : (float)dt / (rest ? r ? 1.1f : 0.8f : 0.7f);
#ifndef __vita__
        if (d != 0 && (bp->rest == 0 || bp->rest == 1) && !cut && getenv("GHV_SINGLOG"))
            fprintf(stderr, "change r%d t%.3f %s seen\n", r, G.t, rest ? "to waiting" : "back from waiting");
#endif
        bp->rest += d > step ? step : d < -step ? -step : d;
    }
#ifndef __vita__
    if (anew && getenv("GHV_SINGLOG"))
        fprintf(stderr, "change r%d t%.3f %s %s\n", r, G.t, rest ? "to waiting" : "back from waiting", now == 1 ? "at a cut" : "out of the picture");
#endif
    if (bp->rest > 0 && !cut)
        bp->rest_pos += dt;
    return anew;
}

// the longest a part's silent between two moments of the song
static double part_silence(const Part * p, double t0, double t1)
{
    double most = 0, over = t0;
    for (int i = 0; p && i < p->note_count; i++) {
        const double a = p->notes[i].time / 1e6, b = a + p->notes[i].len / 1e6;
        if (a >= t1)
            break;
        if (a > over)
            most = fmax(most, a - over);
        over = fmax(over, b);
    }
    return p ? fmax(most, t1 - over) : 0;
}

static void plan_moments(const Song * song)
{
    if (!G.chart || song_is_wt(song))
        return;
#ifndef __vita__
    if (getenv("GHV_NOMOMENTS"))
        return;
#endif
    bool any = false;
    for (int r = 1; r < 4; r++) {
        plan_n[r] = plan_cnt[r] = 0;
        plan_busy[r] = 0;
        memset(plan_recent[r], 0, sizeof(plan_recent[r]));
        if (!G.perf_rocker[r][0] || G.perf[r])
            continue;
        DiscMoment * tmp = malloc(sizeof(DiscMoment) * PLAN_POOL);
        int n = tmp ? disc_moments(r, tmp, PLAN_POOL) : 0;
        int kept = 0;
        for (int i = 0; i < n; i++) {
            // not Jimi Hendrix's (he plays left-handed: the guitar the wrong way round on anyone else), nor a long one
            // (a whole verse of somebody's song is that song's, not a moment)
            // (the spin jump is back - the user: "don't remove stuff, just make stuff right": the arms flailed in it
            // because the chart's hands were held on as the guitar swung round; band3d's carry_keep now lets the
            // move's own arms take the guitar round. GHV_NOSPINS leaves it out, as for a while it was)
            bool spin = false;
#ifndef __vita__
            if (getenv("GHV_NOSPINS"))
                spin = strstr(tmp[i].name, "spinjump") != NULL;
#endif
            if (strstr(tmp[i].name, "purplehaze") || strstr(tmp[i].name, "windcries") || strstr(tmp[i].name, "jimi") ||
                tmp[i].len_ms > 12000 || spin)
                continue;
            plan_pool[r][kept].m = tmp[i];
            moment_group(tmp[i].name, plan_pool[r][kept].group, sizeof(plan_pool[r][kept].group), plan_pool[r][kept].who);
            kept++;
        }
        free(tmp);
        n = kept;
        plan_n[r] = n;
        any = any || n;
    }
    if (!any)
        return;
    uint32_t h = 2166136261u;
    for (const char * c = song ? song->folder : ""; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    plan_rand_state = h;
#ifndef __vita__
    if (getenv("GHV_PLANSEED"))         // tests: the same moves every run, to compare two of them
        plan_rand_state = (uint32_t)atoi(getenv("GHV_PLANSEED"));
#endif
    const Chart * c = G.chart;
    const Section * sec = c->own_sections ? c->own_sections : c->sections;
    int ns = c->section_count;
    // the guitar part's solos: the guitarist's solo clips (a long solo, another after the first)
    const Part * gp = G.band_part[2].part;
    for (int k = 0; gp && k < gp->solo_count; k++)
        for (int32_t t = gp->solos[k].start; t < gp->solos[k].end - 4000000;) {
            if (!plan_single(2, t, "solo", NULL))
                break;
            t = (int32_t)(plan_busy[2] * 1e6);
        }
    int verse = 0;
    for (int i = 0; i < ns; i++) {
        char low[60];
        size_t k = 0;
        for (const char * n = sec[i].name; *n && k + 1 < sizeof(low); n++)
            low[k++] = (char)tolower((unsigned char)*n);
        low[k] = 0;
        int32_t t = sec[i].time;
        if (strstr(low, "solo"))
            continue;
        if (strstr(low, "chorus") || strstr(low, "refrain") || strstr(low, "hook") || strstr(low, "outro")) {
            if (!plan_together(t))
                plan_single(1, t, NULL, "solo");
        } else if (strstr(low, "verse")) {
            plan_single(1, t + 2000000, NULL, "solo");
            if (verse++ & 1)
                plan_single(3, t + 4000000, NULL, "solo");
        } else if (strstr(low, "bridge") || strstr(low, "breakdown") || strstr(low, "break") || strstr(low, "pre")) {
            if (!plan_single(2, t, NULL, "solo"))
                plan_single(3, t, NULL, "solo");
        }
    }
    // a chart without sections: now and then, every 20 bars or so, someone
    if (ns <= 1)
        for (double t = 12; t < G.last_note_end - 8; t += 30 + (plan_rand() % 20)) {
            int r = 1 + (int)(plan_rand() % 3);
            if (!(plan_rand() % 3) ? !plan_together((int32_t)(t * 1e6)) : true)
                plan_single(r, (int32_t)(t * 1e6), NULL, r == 2 ? NULL : "solo");
        }
    // and the rest of the song, filled as World Tour's own scripts fill theirs: its guitarist was in a moment two
    // thirds of Overkill, ours a tenth of a song (one every half a minute at most, most tries failing the tempo).
    // Each member in turn, from where their last moment ends: a few seconds of their own moves, then the next one
    // (the singer only between lines: plan_put), now and then the band together; the guitarist's solo clips only in
    // the part's solos
    for (int pass = 0; pass < 2; pass++)
        for (int r = 1; r < 4; r++) {
            double t = 8 + plan_rand() % 6;
            while (t < G.last_note_end - 6 && plan_cnt[r] < PLAN_MAX) {
                double f = plan_next_free(r, t);
                if (f > t) {
                    t = f + (r == 1 ? 0 : plan_rand() % 4);
                    continue;
                }
                bool put = pass == 0 && r == 2 && !(plan_rand() % 5) && plan_together((int32_t)(t * 1e6));
                int was = plan_cnt[r];
                if (!put)
                    put = plan_single(r, (int32_t)(t * 1e6), NULL, "solo");
                if (put && plan_cnt[r] > was) {
                    // their own moves for a while after, longer after a long one (about half the song in moments,
                    // as World Tour's busier scripts: back to back it was nine tenths of a song, never themselves)
                    const DiscPlan * o = &plan_out[r][plan_cnt[r] - 1];
                    double len = o->len_ms / 1000.0 / o->rate;
                    t = o->at + len + 3 + 0.6 * len + plan_rand() % 3;
                    if (G.show[r][0])
                        t += 7 + plan_rand() % 8;       // (their performance is the song's: a moment now and then)
                } else
                    t += 2;
            }
        }
    for (int r = 1; r < 4; r++) {
        if (!plan_cnt[r])
            continue;
        // in time order (the player looks back for the latest started)
        for (int x = 1; x < plan_cnt[r]; x++)
            for (int y = x; y > 0 && plan_out[r][y - 1].at > plan_out[r][y].at; y--) {
                DiscPlan tp = plan_out[r][y];
                plan_out[r][y] = plan_out[r][y - 1];
                plan_out[r][y - 1] = tp;
            }
        G.perf[r] = disc_perf_plan(G.perf_rocker[r], r, plan_out[r], plan_cnt[r]);
        // none that stands them on something this stage hasn't got (a riser, a wedge: in the air here)
        if (G.perf[r] && disc_perf_count(G.perf[r]) == plan_cnt[r]) {
            int keep = 0;
            for (int i = 0; i < plan_cnt[r]; i++) {
                float low, high = disc_perf_held_high(G.perf[r], i, &low);
                bool aloft = high > 1.35f;      // (standing: 0.9-1.1 m; up on the barrier, jam2crowd: 1.9-2.2)
#ifndef __vita__
                if (getenv("GHV_PLANLOG"))
                    plat_log("plan: member %d moment at %.2f: pelvis low %.2f held high %.2f%s", r, plan_out[r][i].at, low,
                             high, aloft ? " - up on something: left out" : "");
                if (getenv("GHV_ALOFT"))
                    aloft = false;      // tests: as planned
#endif
                // (and none of the singer's that has the mic away from their mouth while there are words: their performance is moving all through
                // the song, a moment isn't needed for that any more)
                if (r == 1 && G.show[1][0] && !aloft) {
                    int sung = 0, off = 0;
                    const double len = plan_out[r][i].len_ms / 1000.0 / plan_out[r][i].rate;
                    for (int e = 0; e < 16; e++) {
                        const double in = len * (e + 0.5) / 16, at = plan_out[r][i].at + in;
                        const float d = vox_busy(at - 0.05, at + 0.05) ? disc_perf_mic(G.perf[r], i, in) : -1;
                        sung += d >= 0, off += d > 0.47f;
                    }
                    aloft = sung > 1 && off * 4 > sung;
#ifndef __vita__
                    if (getenv("GHV_PLANLOG"))
                        plat_log("plan: singer's moment at %.2f: %d of 16 sung, %d without the mic%s", plan_out[r][i].at, sung, off, aloft ? ": left out" : "");
#endif
                }
                if (!aloft)
                    plan_out[r][keep++] = plan_out[r][i];
            }
            if (keep < plan_cnt[r]) {
                disc_drum_close(G.perf[r]);
                plan_cnt[r] = keep;
                G.perf[r] = keep ? disc_perf_plan(G.perf_rocker[r], r, plan_out[r], plan_cnt[r]) : NULL;
            }
        }
        plat_log("band: member %d gets %d of World Tour's moments in this song", r, G.perf[r] ? plan_cnt[r] : 0);
    }
}

// How a song ends. World Tour has endings of its own, and its songs say where they go: the guitarist's and the singer's gs_endstrum begins on the last chord
// (Dammit, Band on the Run), the three's gsb_finish two thirds of a second before it (Rebel Yell), the singer's wave goodbye 1.2 s before (On the Road
// Again). They were in nobody else's song: the last chord rang and everybody went on playing the song's loop, strumming nothing and banging their heads, till
// the picture went dark ("aniimations when idle and end of songs pretty fuckd" - the user)
static double last_chord(void)
{
    double at[4] = {-1, -1, -1, -1}, last = -1;
    for (int r = 0; r < 4; r++) {
        const Part * p = r == 1 ? NULL : G.band_part[r].part;
        if (p && p->note_count)
            at[r] = p->notes[p->note_count - 1].time / 1e6, last = fmax(last, at[r]);
    }
    const double g_ = fmax(at[2], at[3]);
    return g_ > 0 && last - g_ < 8 ? g_ : last;         // (the guitars' chord, not the roll of the drums under it)
}

// when the song's over on the stage: the last chord's been struck, however long it rings on (the crowd's applause waits for that)
static double show_over(void)
{
    return G.end_at > 0 && G.end_at + 0.2 < G.last_note_end ? G.end_at + 0.2 : G.last_note_end;
}

static void plan_ending(const Song * song)
{
    static const struct { const char * nm[4]; float before[4]; } ways[3] = {
        {{NULL, "gs_endstrum01_s", "gsb_g_finish01", "gsb_b_finish01"}, {0, 0, 0.67f, 0.67f}},     // (Rebel Yell's singer runs to the drums: into them, here)
        {{NULL, "gs_endstrum01_s", "gs_endstrum01_g", "gsb_b_finish01"}, {0, 0, 0, 0.67f}},
        {{NULL, "s_endwave01", "gs_endstrum01_g", "gsb_b_finish01"}, {0, 1.24f, 0, 0.67f}},
    };
    G.end_at = 0;
    for (int r = 0; r < 4; r++)
        G.ending_at[r] = 0;
    disc_drum_close(G.drum_end);
    G.drum_end = NULL;
    if (!G.drum_wait && G.perf_rocker[0][0] && G.band3d[0] && !G.perf[0]
#ifndef __vita__
        && !getenv("GHV_NOREST")
#endif
    )
        G.drum_wait = disc_drum_wait(G.perf_rocker[0]);
    const double T = G.chart ? last_chord() : -1;
    if (T < 5 || !song)
        return;
    G.end_at = T;
    uint32_t h = 2166136261u;
    for (const char * c = song->folder; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    int way = (int)(h >> 7) % 3;
#ifndef __vita__
    if (getenv("GHV_NOENDING"))
        return;                         // tests: as before
    if (getenv("GHV_ENDING"))
        way = atoi(getenv("GHV_ENDING")) % 3;
#endif
    enum { MOVES = 500 };
    DiscMoment * all = malloc(sizeof(DiscMoment) * MOVES);
    for (int r = 1; r < 4 && all; r++) {
        if (!G.perf_rocker[r][0] || !G.band3d[r])
            continue;
        const Part * mine = r == 1 ? NULL : G.band_part[r].part;
        if (mine && mine->note_count && T - mine->notes[mine->note_count - 1].time / 1e6 > 2.2)
            continue;                   // (their part was over long before: they've been waiting, and wait on)
        // (their own song's script has them doing something already)
        if (G.perf[r] && disc_perf_busy(G.perf[r], T + 0.6, T + 0.8))
            continue;
        double at = T - ways[way].before[r];
        const char * nm = ways[way].nm[r];
        if (r == 1 && vox_busy(at - 0.1, G.last_note_end + 4)) {
            // the singer has words over the last chord: when they're out
            double e = at;
            while (e < G.last_note_end + 6 && vox_busy(e, e + 60))
                e += 0.25;
            at = e + 0.1, nm = "s_endwave01";
        }
        const int n = disc_moments(r, all, MOVES);
        const DiscMoment * m = NULL;
        for (int i = 0; i < n; i++)
            if (!strcmp(all[i].name, nm) && (!m || all[i].len_ms > m->len_ms))
                m = &all[i];            // (the longest cut of it there is)
        if (!m)
            continue;
        const DiscPlan p = {at, m->key, 1, m->len_ms, false};
        const float in = 0.3f;
        const double over = at + m->len_ms / 1000.0;
        bool on = false;
        if (G.perf[r])
            on = disc_perf_more(G.perf[r], &p, in);
        else if ((G.perf[r] = disc_perf_plan(G.perf_rocker[r], r, &p, 1)) != NULL)
            on = true, disc_perf_quick(G.perf[r], in);
        if (on) {
            G.ending_at[r] = at;
            plat_log("band: member %d ends it with %s at %.2f, the last chord at %.2f", r, nm, at, T);
            // (a short one: and then they stand and look at the crowd, as the long one ends - not back into the song's loop)
            const DiscMoment * more = NULL;
            for (int i = 0; i < n && over < G.last_note_end + 4.5; i++)
                if (!strcmp(all[i].name, r == 1 ? "gs_endstrum01_s" : r == 2 ? "gs_endstrum01_g" : "gsb_b_finish01") && (!more || all[i].len_ms > more->len_ms))
                    more = &all[i];
            if (more && more->len_ms > 7000) {
                const DiscPlan q = {over - 0.8, more->key, 1, more->len_ms - 3000, false};
                if (disc_perf_more(G.perf[r], &q, 0.8f))
                    disc_perf_from(G.perf[r], 3);
            }
        }
    }
    free(all);
    const Part * dp = G.band_part[0].part;
    if (G.perf_rocker[0][0] && G.band3d[0] && dp && dp->note_count) {
        const double hit = dp->notes[dp->note_count - 1].time / 1e6, own = disc_perf_end(G.perf[0]);
        int which = (int)((h >> 11) % DRUM_ENDINGS);
#ifndef __vita__
        if (getenv("GHV_DRUMEND"))
            which = atoi(getenv("GHV_DRUMEND")) % DRUM_ENDINGS;
#endif
        // (a World Tour song he was filmed in: his own, if it goes on long enough past the song)
        if (own < G.last_note_end + 3.5 && (G.drum_end = disc_drum_ending(G.perf_rocker[0], which, hit)) != NULL) {
            G.ending_at[0] = fmax(hit + 0.03, own - 0.4);
            plat_log("band: the drummer ends it from %.2f, the last hit at %.2f", G.ending_at[0], hit);
        }
    }
}

// Arcade: whoever most of the notes round now are from (a second behind, half a one ahead), looked at once a beat, and kept while they've their share: the
// chart goes from one to another inside a bar
static int member_arcade(void)
{
    static const int8_t mem[PART_COUNT] = {2, 3, 2, 2, 2, 0, 1};
    static const Part * of;
    static int cur = 2, from;
    static double at = -1e9;
    if (of != G.part || G.t < at)
        of = G.part, cur = 2, from = 0, at = -1e9;
    if (G.t - at < 0.45)
        return cur;
    at = G.t;
    int n[4] = {0}, best = cur;
    while (from < G.part->note_count && G.part->notes[from].time / 1e6 < G.t - 1.2)
        from++;
    for (int i = from; i < G.part->note_count && G.part->notes[i].time / 1e6 < G.t + 0.5; i++)
        n[G.arc_src[i] < PART_COUNT ? mem[G.arc_src[i]] : 2]++;
    for (int r = 0; r < 4; r++)
        if (n[r] > n[best] + (best == cur ? 1 : 0) && G.band[r])
            best = r;
    return cur = best;
}

static int member_me(void)
{
    if (G.arcade && G.arc_src && G.part)
        return member_arcade();
    return G.part_id == PART_DRUMS ? 0 : G.part_id == PART_VOCALS ? 1 : G.part_id == PART_BASS ? 3 : 2;
}

// ---- Star Power's lightning, as World Tour has it (Do_StarPower_TeslaFX): two to four arcs from the player's
// instrument (a guitar's body or fret hand, the drummer's hands, the singer's mic) to the venue's Tesla nodes, each
// struck again after 0.1 to 1 s at a node picked afresh; and gp_starpower_teslalightning01's sparks off the instrument
// (24 a second, 0.2 s each, 4 to 4.5 m/s every way). In the venue's own space, after its light beams
static uint32_t tesla_hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

static void member_now(int r, float out[3]);

static float tesla_rand(uint32_t k)
{
    return (tesla_hash(k) & 0xffffff) / (float)0xffffff;
}

// A bolt's drawing: soft ribbons facing the lens and round glows, gathered and sent together
typedef struct {
    float (*q)[3], (*uv)[2];
    uint32_t * col;
    int n, most;
    float eye[3], up[3];
    float px_m;                 // pixels a metre at a metre's distance, for 720 lines
    const Sprite * glow;
    float wide;                 // how much wider than they'd be (a close shot's: 0 as they are)
} Bolts;

static uint32_t bolt_mix(uint32_t a, uint32_t b, float u)
{
    uint32_t o = 0;
    for (int k = 0; k < 32; k += 8) {
        const float x = (float)(a >> k & 255), y = (float)(b >> k & 255);
        o |= (uint32_t)(x + (y - x) * u + 0.5f) << k;
    }
    return o;
}

// how wide something of w metres is drawn d metres from the lens: no bigger on the screen than from 6 m, nor than 30 pixels a metre, nor (a line)
// under 19: a bolt by the lens whited out half the picture, one across a field was a hair
static float bolt_wide(const Bolts * b, float d, bool line)
{
    const float near = fminf(1, d / 6), k = b->px_m > 0 ? d / b->px_m : 0;
    const float w = b->px_m <= 0 ? near : line ? fmaxf(fminf(near, 30 * k), 19 * k) : fminf(near, 30 * k);
    return b->wide > 0 ? fmaxf(w, fminf(w * b->wide, 62 * k)) : w;       // (by the lens not much of it: a slab with a square end)
}

static void bolt_quad(Bolts * b, const float c[4][3], bool round, uint32_t c0, uint32_t c1)
{
    if (b->n >= b->most)
        return;
    const Sprite * g = b->glow;
    const float vm = (g->v0 + g->v1) * 0.5f;
    memcpy(b->q + b->n * 4, c, sizeof(float) * 12);
    for (int k = 0; k < 4; k++) {
        b->uv[b->n * 4 + k][0] = k == 0 || k == 3 ? g->u0 : g->u1;
        b->uv[b->n * 4 + k][1] = !round ? vm : k < 2 ? g->v0 : g->v1;
        b->col[b->n * 4 + k] = k < 2 ? c0 : c1;
    }
    b->n++;
}

// a line through n points (every step-th of them) as one ribbon, w0 metres wide and coloured c0 at its start, w1 and c1 at its end. Its two sides are
// worked out at each point, not for each stretch: the stretches' own ends didn't meet, and a bolt was a row of chips
static void bolt_line(Bolts * b, const float (*p)[3], int n, int step, float w0, float w1, uint32_t c0, uint32_t c1)
{
    float was[2][3] = {{0}};
    uint32_t wc = 0;
    for (int i = 0; i < n; i += step) {
        const float * a = p[i >= step ? i - step : 0], * z = p[i + step < n ? i + step : n - 1], u = i / (float)(n - 1);
        float d[3], v[3], sd[3];
        for (int c = 0; c < 3; c++)
            d[c] = z[c] - a[c], v[c] = p[i][c] - b->eye[c];
        sd[0] = d[1] * v[2] - d[2] * v[1], sd[1] = d[2] * v[0] - d[0] * v[2], sd[2] = d[0] * v[1] - d[1] * v[0];
        const float l = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]), far = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        const float h = l > 1e-6f ? (w0 + (w1 - w0) * u) * bolt_wide(b, far, true) * 0.5f / l : 0, fade_ = fminf(1, far / 3);
        const uint32_t co = bolt_mix(c0, c1, u), cc = (co & 0xffffffu) | (uint32_t)((co >> 24) * fade_) << 24;
        float now[2][3];
        for (int c = 0; c < 3; c++)
            now[0][c] = p[i][c] - sd[c] * h, now[1][c] = p[i][c] + sd[c] * h;
        if (i > 0) {
            const float q[4][3] = {{was[0][0], was[0][1], was[0][2]}, {was[1][0], was[1][1], was[1][2]}, {now[1][0], now[1][1], now[1][2]}, {now[0][0], now[0][1], now[0][2]}};
            bolt_quad(b, q, false, wc, cc);
        }
        memcpy(was, now, sizeof(was));
        wc = cc;
    }
}

static void bolt_glow(Bolts * b, const float at[3], float size, uint32_t c)
{
    float v[3] = {at[0] - b->eye[0], at[1] - b->eye[1], at[2] - b->eye[2]};
    const float far = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (far < 0.2f)
        return;
    float rt[3] = {b->up[1] * v[2] - b->up[2] * v[1], b->up[2] * v[0] - b->up[0] * v[2], b->up[0] * v[1] - b->up[1] * v[0]};
    const float h = size * bolt_wide(b, far, false) * 0.5f, l = sqrtf(rt[0] * rt[0] + rt[1] * rt[1] + rt[2] * rt[2]);
    if (l < 1e-6f)
        return;
    float q[4][3];
    for (int c = 0; c < 3; c++) {
        const float x = rt[c] / l * h, y = b->up[c] * h;
        q[0][c] = at[c] - x - y, q[1][c] = at[c] + x - y, q[2][c] = at[c] + x + y, q[3][c] = at[c] - x + y;
    }
    const uint32_t cc = (c & 0xffffffu) | (uint32_t)((c >> 24) * fminf(1, far / 3)) << 24;
    bolt_quad(b, q, true, cc, cc);
}

// Lightning's shape from a to z, n points (a power of two, and one): each stretch's middle pushed aside, a little over half as far each time, small
// kinks on bigger ones. seed: the way it struck; live: how it's writhing just now, a third as much. ax, ay: two ways across it
static void bolt_path(float (*p)[3], int n, const float a[3], const float z[3], float amp, uint32_t seed, uint32_t live, const float ax[3], const float ay[3])
{
    memcpy(p[0], a, 12), memcpy(p[n - 1], z, 12);
    for (int step = (n - 1) / 2; step >= 1; step /= 2, amp *= 0.58f)
        for (int j = step; j < n - 1; j += step * 2) {
            const uint32_t h = seed + (uint32_t)j * 2654435761u, g = live + (uint32_t)j * 40503u;
            const float x = (tesla_rand(h) - 0.5f) * 2 + (tesla_rand(g) - 0.5f) * 0.66f, y = (tesla_rand(h ^ 0x9e3779b9u) - 0.5f) * 2 + (tesla_rand(g ^ 0x51edu) - 0.5f) * 0.66f;
            for (int c = 0; c < 3; c++)
                p[j][c] = (p[j - step][c] + p[j + step][c]) * 0.5f + (ax[c] * x + ay[c] * y) * amp;
        }
}

static void bolt_across(const float a[3], const float z[3], float ax[3], float ay[3], float * len)
{
    const float d[3] = {z[0] - a[0], z[1] - a[1], z[2] - a[2]};
    const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float al = sqrtf(d[0] * d[0] + d[2] * d[2]);
    ax[0] = al > 1e-4f ? -d[2] / al : 1, ax[1] = 0, ax[2] = al > 1e-4f ? d[0] / al : 0;
    ay[0] = d[1] * ax[2] - d[2] * ax[1], ay[1] = d[2] * ax[0] - d[0] * ax[2], ay[2] = d[0] * ax[1] - d[1] * ax[0];
    for (int c = 0; c < 3; c++)
        ay[c] /= l > 1e-4f ? l : 1;
    *len = l;
}

// The stage as a strike behind the band needs it: its lamps, the band's middle, the drummer's end of it and which way that is; and the lens
typedef struct {
    const float (*nodes)[3];
    int nn;
    float mid[3], deep, back_way, eye[3], f[3], rt[3];
    bool close;
} TeslaStage;

// A strike down the back of the stage, from up among the lamps to the boards, somewhere the picture shows: in a close shot past whoever it's on, to one
// side of them, as far off as the stage goes that way. Settled once as it hits (the lens moves on meanwhile: it isn't to jump about with it)
static bool tesla_behind(const Band3DDraw * cam, const TeslaStage * g, uint32_t id, float from[3], float to[3])
{
    static struct { uint32_t id; bool ok; float a[3], z[3]; } kept[8];
    const int slot = (int)(tesla_hash(id) & 7);
    if (kept[slot].id == id) {
        memcpy(from, kept[slot].a, 12), memcpy(to, kept[slot].z, 12);
        return kept[slot].ok;
    }
    bool ok = false;
    for (int go = 0; go < 14 && !ok; go++) {
        const uint32_t h = tesla_hash(id * 71u + (uint32_t)go * 9973u);
        float x0, z0;
        if (g->close && go < 6) {
            // (half of the picture's width, as so many metres at a metre off)
            const float half = SCREEN_W * 0.5f / fmaxf(cam->ppm * cam->cam_dist, 1), off = ((h & 1) ? 1 : -1) * (0.34f + 0.5f * tesla_rand(h + 5)) * half;
            const float dx = g->f[0] + g->rt[0] * off, dz = g->f[2] + g->rt[2] * off;
            float t = cam->cam_dist + 6.5f;
            const float wall = g->deep + g->back_way * 1.4f, tz = dz * g->back_way > 0.05f ? (wall - g->eye[2]) / dz : t, tx = fabsf(dx) > 0.05f ? (g->mid[0] + (dx > 0 ? 7.5f : -7.5f) - g->eye[0]) / dx : t;
            t = fminf(t, fminf(tz > 0 ? tz : t, tx > 0 ? tx : t));
            if (t < cam->cam_dist + 1.2f)
                continue;           // (that way the stage ends at their back)
            x0 = g->eye[0] + dx * t, z0 = g->eye[2] + dz * t;
        } else {
            const float * lamp = g->nodes[h % (uint32_t)g->nn];
            x0 = g->mid[0] + (lamp[0] - g->mid[0]) * 0.8f + (tesla_rand(h + 4) - 0.5f) * 2, z0 = g->deep + g->back_way * (0.6f + 1.2f * tesla_rand(h + 1));
        }
        from[0] = x0 + (tesla_rand(h + 2) - 0.5f) * 1.6f, from[1] = g->mid[1] + 5 + tesla_rand(h + 6), from[2] = z0;
        to[0] = x0 + (tesla_rand(h + 7) - 0.5f) * 1.2f, to[1] = g->mid[1] + 0.05f, to[2] = z0 + (tesla_rand(h + 3) - 0.5f);
        // (some of it in the picture: looked at up its length)
        for (int k = 1; k < 8 && !ok; k++) {
            float at[3], x, y, ppm;
            for (int c = 0; c < 3; c++)
                at[c] = from[c] + (to[c] - from[c]) * k / 8.0f;
            ok = band3d_screen(cam, at, &x, &y, &ppm) && x > 40 && x < SCREEN_W - 40 && y > 30 && y < SCREEN_H * 0.6f;
        }
    }
    kept[slot].id = id, kept[slot].ok = ok;
    memcpy(kept[slot].a, from, 12), memcpy(kept[slot].z, to, 12);
    return ok;
}

// What of it is on whoever the picture's of, kept till the band's drawn: over them, not behind their backs. (All of it went down before them: the arcs over a guitar were hidden by
// the guitar.) at: where they were when it was worked out, which is where they stood a frame ago
#ifdef __vita__
enum { OVERQ = 190 };
#else
enum { OVERQ = 1400 };
#endif
static struct {
    float q[OVERQ * 4][3], uv[OVERQ * 4][2], at[3];
    uint32_t col[OVERQ * 4];
    int n, on;
    const Sprite * glow;
} tesla_over;

static void tesla_where(int r, float at[3])
{
    if (r >= 2 && G.live_gtr_ok[r])
        for (int c = 0; c < 3; c++)
            at[c] = (G.live_gtr[r][0][c] + G.live_gtr[r][1][c]) * 0.5f;
    else
        member_now(r, at);
}

#include "tesla.inc"

// the light show's beams, added on
static void cine_beams(const Band3DDraw * cam)
{
    const LsBeam * bm;
    int nb = ls_ready() ? ls_beams(&bm) : 0;
#ifndef __vita__
    if (getenv("GHV_NOBEAMS"))
        nb = 0;             // (a test: the venue without them)
#endif
    if (nb) {
        static float bp[256][3], bd[256][3], br[256][3], bc[256][3];
        for (int i = 0; i < nb && i < 256; i++) {
            memcpy(bp[i], bm[i].pos, 12);
            memcpy(bd[i], bm[i].dir, 12);
            br[i][0] = bm[i].r0, br[i][1] = bm[i].r1, br[i][2] = bm[i].range;
            memcpy(bc[i], bm[i].col, 12);
        }
#ifndef __vita__
        if (getenv("GHV_BEAMLOG") && ((int)(G.t * 60)) % 120 == 0)
            plat_log("beams %d: %.2f %.2f %.2f dir %.2f %.2f %.2f r %.2f %.2f %.2f col %.2f %.2f %.2f", nb, bp[0][0], bp[0][1],
                     bp[0][2], bd[0][0], bd[0][1], bd[0][2], br[0][0], br[0][1], br[0][2], bc[0][0], bc[0][1], bc[0][2]);
#endif
        venue3d_draw_beams(cam, (const float (*)[3])bp, (const float (*)[3])bd, (const float (*)[3])br,
                           (const float (*)[3])bc, nb < 256 ? nb : 256);
    }
}

// the bloom's light spread round what gives it: its thickness (40 of 1280: 30 px here) as two rings of taps round it, added on
static void bloom_spread(Tex * t)
{
    const Sprite bs = {t, 0, 1, 1, 0, t->w, t->h};      // (a target's first row: the bottom)
    float k = 0.6f;
#ifndef __vita__
    if (getenv("GHV_BLOOMK"))
        k = (float)atof(getenv("GHV_BLOOMK"));
#endif
    gfx_blend(BLEND_ADD);
    gfx_sprite(&bs, 0, 0, SCREEN_W, SCREEN_H, RGBA(255, 255, 255, (int)(255 * k * 0.4f)));
    for (int r = 0; r < 2; r++)
        for (int a = 0; a < 6; a++) {
            const float ang = (a + r * 0.5f) * 1.0472f, d = r ? 26 : 12;
            gfx_sprite(&bs, cosf(ang) * d, sinf(ang) * d, SCREEN_W, SCREEN_H, RGBA(255, 255, 255, (int)(255 * k * (r ? 0.07f : 0.11f))));
        }
}

// The air the beams go through. World Tour's stages are full of it: at the same sixteen seconds of the same song in the same castle, a fifth of its picture is
// bright colour with nothing in it but light, and up to half of it on a hit; ours had a cone from each lamp and black between. Banks of haze hang along the
// strongest beams, the near ones together, in the lamps' own colours, turning slowly over themselves; the rest of the room stays as dark as it was
static void cine_air(const Band3DDraw * cam)
{
#ifdef __vita__
    (void)cam;                          // (big soft shapes one over another: what its GPU is slowest at)
#else
    enum { BANKS = 9, PUFFS = 5, Q = BANKS * PUFFS };
    static float air_k = -1;
    if (air_k < 0)
        air_k = getenv("GHV_AIR") ? (float)atof(getenv("GHV_AIR")) : 1;     // tests (0: none, as before)
    const LsBeam * bm;
    const int nb = ls_ready() && !cfg.light_fx && air_k > 0 && !jumbo_on ? ls_beams(&bm) : 0;
    const Sprite * dot = atlas_get(res.stage, "dot");
    if (!nb || !dot)
        return;
    struct { float p[3], c[3], r, w; } bank[BANKS];
    int n = 0;
    for (int i = 0; i < nb; i++) {
        const LsBeam * b = &bm[i];
        const float lum = fmaxf(b->col[0], fmaxf(b->col[1], b->col[2])), low = fminf(b->col[0], fminf(b->col[1], b->col[2])) * 0.85f;
        for (int s = 0; s < 2 && lum > 0.05f; s++) {
            const float t = s ? 0.60f : 0.22f, w = lum * (s ? 0.7f : 1), r = fminf(3.1f, 1.1f + 2.0f * (b->r0 + (b->r1 - b->r0) * t));
            float p[3];
            int at = -1, weak = 0;
            for (int c = 0; c < 3; c++)
                p[c] = b->pos[c] + b->dir[c] * b->range * t;
            for (int k = 0; k < n && at < 0; k++) {
                // (near it and of a colour with it: red, green and blue lamps in one bank made white milk)
                const float dx = p[0] - bank[k].p[0], dy = p[1] - bank[k].p[1], dz = p[2] - bank[k].p[2], * u = bank[k].c, * v = b->col;
                const float uv_ = u[0] * v[0] + u[1] * v[1] + u[2] * v[2], uu = u[0] * u[0] + u[1] * u[1] + u[2] * u[2], vv = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
                if (dx * dx + dy * dy + dz * dz < 2.5f * 2.5f && uv_ * uv_ > 0.80f * uu * vv)
                    at = k;
                weak = bank[k].w < bank[weak].w ? k : weak;
            }
            if (at < 0 && (n < BANKS || bank[weak].w < w)) {
                at = n < BANKS ? n++ : weak;
                memset(&bank[at], 0, sizeof(bank[at]));
                memcpy(bank[at].p, p, sizeof(p));
            }
            if (at < 0)
                continue;
            for (int c = 0; c < 3; c++) {
                bank[at].p[c] += (p[c] - bank[at].p[c]) * w / (bank[at].w + w);
                bank[at].c[c] += (b->col[c] - low) * (s ? 0.7f : 1);        // (a little purer than the lamp: what's white in it is its own glare)
            }
            bank[at].w += w, bank[at].r = fmaxf(bank[at].r, r);
        }
    }
    static float q[Q * 4][3], uv[Q * 4][2];
    static uint32_t col[Q * 4];
    float right[3], up[3], back[3], all = 0;
    band3d_cam_axes(cam, right, up, back);
    const float D = cam->cam_dist > 0.5f ? cam->cam_dist : 0.5f;
    for (int k = 0; k < n; k++) {
        // (a bank the lens stands in, or right before it, is a veil over the whole picture: it's gone by then)
        float d2 = 0;
        for (int c = 0; c < 3; c++) {
            const float e = bank[k].p[c] + cam->pos[c] - back[c] * D;
            d2 += e * e;
        }
        const float in = (sqrtf(d2) / bank[k].r - 1.5f) / 2.2f;
        bank[k].w *= in < 0 ? 0 : in > 1 ? 1 : in;
        all += fminf(1, bank[k].w);
    }
    const float t = (float)G.t, much = (0.75f + 0.45f * G.band_loud) * (all > 4 ? 4 / all : 1) * (G.sp_active ? 0.6f : 1) * air_k;
    int m = 0;
    for (int k = 0; k < n; k++) {
        const float top = fmaxf(0.01f, fmaxf(bank[k].c[0], fmaxf(bank[k].c[1], bank[k].c[2]))), s = fminf(1, bank[k].w * 1.5f) / top;
        for (int j = 0; j < PUFFS; j++, m++) {
            const float a = j * 2.51f + k + t * (0.045f + 0.02f * j) * (k & 1 ? 1 : -1), off = bank[k].r * (j ? 0.55f : 0.1f), r = bank[k].r * (0.72f + 0.22f * sinf(k * 1.7f + j * 2.3f + t * 0.11f) + (j ? 0 : 0.5f));
            const float al = much * 0.20f * (0.72f + 0.28f * sinf(t * (0.21f + 0.05f * j) + k * 2.1f + j * 1.3f));
            const uint32_t c = RGBA((int)(255 * bank[k].c[0] * s), (int)(255 * bank[k].c[1] * s), (int)(255 * bank[k].c[2] * s), (int)(255 * fminf(0.5f, al)));
            for (int v = 0; v < 4; v++) {
                const float x = cosf(a) * off + (v == 0 || v == 3 ? -r : r), y = sinf(a) * off * 0.6f + (v < 2 ? r : -r);
                for (int i = 0; i < 3; i++)
                    q[m * 4 + v][i] = bank[k].p[i] + right[i] * x + up[i] * y;
                uv[m * 4 + v][0] = v == 0 || v == 3 ? dot->u0 : dot->u1, uv[m * 4 + v][1] = v < 2 ? dot->v0 : dot->v1, col[m * 4 + v] = c;
            }
        }
    }
    gfx_blend(BLEND_ADD);
    band3d_quads_glow(true);
    band3d_quads(cam, dot->tex, (const float (*)[3])q, (const float (*)[2])uv, col, m);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
#endif
}

// where the song's structure puts the show: every chorus in the same warm colours, every verse in the same cool ones.
// A new chorus sets the jets off, when the crowd is with you. False: the chart names no sections
static bool update_section(void)
{
    const Chart * c = G.chart;
    bool moved = false;
    while (G.section + 1 < c->section_count && c->sections[G.section + 1].time / 1e6 <= G.t) {
        G.section++;
        moved = true;
    }
    if (G.section < 0 || !strncasecmp(c->sections[G.section].name, "ugc", 3))
        return false;
    if (moved) {
        char low[60];
        uint32_t h = 2166136261u;
        size_t k = 0;
        for (const char * n = c->sections[G.section].name; *n && k + 1 < sizeof(low); n++)
            if (isalpha((unsigned char)*n)) {
                low[k] = (char)tolower((unsigned char)*n);
                h = (h ^ (uint8_t)low[k++]) * 16777619u;
            }
        low[k] = 0;
        const bool big = big_name(c->sections[G.section].name);
        G.big_section = big;
        // a chart without a light show of its own gets one from its sections' names, as GH's venues run theirs
        int mode = CUE_NONE;
        if (strstr(low, "intro"))
            mode = CUE_INTRO;
        else if (strstr(low, "prechorus") || strstr(low, "build") || strstr(low, "rise"))
            mode = CUE_STROBE_SLOW;
        else if (strstr(low, "chorus") || strstr(low, "refrain") || strstr(low, "hook"))
            mode = CUE_CHORUS;
        else if (strstr(low, "breakdown"))
            mode = CUE_STOMP;
        else if (strstr(low, "bridge") || strstr(low, "break") || strstr(low, "interlude") || strstr(low, "quiet"))
            mode = CUE_SILHOUETTE;
        else if (strstr(low, "solo"))
            mode = CUE_SEARCH;
        else if (strstr(low, "outro") || strstr(low, "ending") || strstr(low, "coda"))
            mode = CUE_FRENZY;
        else if (strstr(low, "verse") || strstr(low, "riff") || strstr(low, "main"))
            mode = CUE_VERSE;
        else
            mode = big ? CUE_WARM : CUE_COOL;
        G.auto_mode = mode;
        G.auto_t = G.t;
        static const int cool[] = {1, 3, 4}, warm[] = {0, 2, 5};
        G.section_pal = (big ? warm : cool)[h % 3];
        if (strstr(low, "chorus") && G.rock >= 0.5f) {
            stage_big(false);
            G.strobe_t = G.t;
            G.cheer = 1;            // the band leaps as the chorus hits
            if (G.t - G.leap_t > 20) {     // a chart splitting a chorus in parts: not a leap each
                G.leap_t = G.t;
#ifndef __vita__
                plat_log("band: chorus leap at %.2f", G.t);
#endif
            }
            party();
        }
    }
    return true;
}

// a layer of the stage as the camera sees it
// (the stage is one of the pictures taken of the venue's model, and they go to the screen's own edges)
static bool pic_wide(void)
{
    if (!cfg.band_pictures || G.venue3d || pic_ox <= 0 || !G.venue)
        return false;
    for (int i = 0; i < VENUE_SHOTS; i++)
        if (G.venue == pic_tex[i])
            return true;
    for (int r = 0; r < 4; r++)
        if (G.venue == pic_close[r])
            return true;
    return false;
}

static void stage_layer(Tex * t, uint32_t col)
{
    const Sprite s = sprite_whole(t);
    float w = SCREEN_W * G.cam_z, h = SCREEN_H * G.cam_z;
    if (pic_ox > 0 && pic_wide()) {
        w = (SCREEN_W + 2 * pic_ox) * G.cam_z;
        gfx_over_hold(true);            // (as wide as it was taken: not stretched to the screen)
        gfx_sprite(&s, (SCREEN_W - w) / 2 + G.cam_x, (SCREEN_H - h) / 2 + G.cam_y, w, h, col);
        gfx_over_hold(false);
        return;
    }
    gfx_sprite(&s, (SCREEN_W - w) / 2 + G.cam_x, (SCREEN_H - h) / 2 + G.cam_y, w, h, col);
}

// a point of the stage as the camera sees it
static void stage_point(float * x, float * y)
{
    *x = SCREEN_W / 2 + (*x - SCREEN_W / 2) * G.cam_z + G.cam_x;
    *y = SCREEN_H / 2 + (*y - SCREEN_H / 2) * G.cam_z + G.cam_y;
}

// the jets along the front of the stage, either side of whoever stands there
static Tex * fire_tex;
static void fire_make(void);
static void draw_jet_flat(float x, float y, float ppm, int which, float since);

static void draw_pyro(void)
{
    const float length = 2.2f;
    double since = G.t - G.pyro_t;
    if (since >= 0 && since < 3.5 && G.marks && !cfg.light_fx) {
        // after the jets, smoke rolls out across the front of the stage and thins away
        const Sprite * haze = atlas_get(res.stage, "haze");
        float k = (float)since / 3.5f;
        for (int j = 0; j < 5; j++) {
            float x = -120 + j * 260 + sinf((float)since * 0.6f + j) * 40 + (j & 1 ? 1 : -1) * k * 90;
            float y = 330 - k * 60 - (j % 3) * 18, w = 420 + k * 260, h = 120 + k * 70;
            uint32_t c = col3(G.stage_col, 1);
            gfx_sprite_soft(haze, x - w / 2, y - h / 2, w, h, with_alpha(c, 0.5f * (1 - k) * (k < 0.1f ? k / 0.1f : 1)));
        }
    }
    // Star Power: fountains of sparks either side of the guitarists, as long as it lasts. Each spark is worked out from the
    // time alone (when it left the fountain, how fast, which way), so nothing is kept between frames
    G.fountain += ((G.sp_active ? 1 : 0) - G.fountain) * ease(0.08f);
    if (G.fountain > 0.02f && G.marks && !cfg.light_fx) {
        const Sprite * dot = atlas_get(res.stage, "dot");
        enum { SPARKS_EACH = 40 };
        const float life = 0.9f, g = 9.8f;
        gfx_blend(BLEND_ADD);
        for (int r = 2; r <= 3; r++)
            for (int side = -1; side <= 1; side += 2) {
                if (!G.band[r])
                    continue;
                float m[3];
                member_spot(r, m);
                float bx = m[0] + side * m[2] * 0.95f, by = m[1] + m[2] * 0.06f, ppm = m[2];
                for (int i = 0; i < SPARKS_EACH; i++) {
                    uint32_t h = (uint32_t)(i * 2 + 1) * 2654435761u ^ (uint32_t)(r * 4 + side + 7) * 40503u;
                    float phase = (float)fmod(G.t / life + (h >> 8 & 1023) / 1023.0, 1.0), age = phase * life;
                    // each time round it comes out another way
                    uint32_t k = h ^ (uint32_t)floor(G.t / life + (h >> 8 & 1023) / 1023.0) * 2246822519u;
                    float vy = 4.4f + (k >> 4 & 255) / 255.0f * 1.4f, vx = ((k >> 12 & 255) / 255.0f - 0.5f) * 0.7f;
                    float x = bx + vx * age * ppm, y = by - (vy * age - 0.5f * g * age * age) * ppm;
                    if (y > by)
                        continue;           // back on the stage
                    stage_point(&x, &y);
                    // bright as they leave, dimming as they fall
                    float a = (1 - phase * phase) * G.fountain, sz = (6 + (k >> 20 & 3)) * G.cam_z * ppm / 110;
                    uint32_t c = k & 1 ? RGBA(255, 226, 160, 255) : RGBA(190, 220, 255, 255);
                    gfx_sprite(dot, x - sz, y - sz, sz * 2, sz * 2, with_alpha(c, a));
                    gfx_sprite(dot, x - sz * 0.5f, y - sz * 0.5f, sz, sz, with_alpha(WHITE, a));
                }
                // the mouth of the fountain burns white
                float x = bx, y = by, w = 30 * G.cam_z * ppm / 110;
                stage_point(&x, &y);
                float fl = 0.85f + 0.15f * sinf((float)G.t * 37 + r + side);
                gfx_sprite(dot, x - w, y - w * 0.9f, w * 2, w * 1.4f, with_alpha(RGBA(200, 225, 255, 255), fl * G.fountain));
                gfx_sprite(dot, x - w * 0.4f, y - w * 0.5f, w * 0.8f, w * 0.6f, with_alpha(WHITE, fl * G.fountain));
            }
        gfx_blend(BLEND_ALPHA);
    }
    if (since < 0 || since >= length || !G.marks)
        return;
    if (!fire_tex)
        fire_make();
    if (!fire_tex)
        return;
    gfx_blend(BLEND_ADD);
    for (int r = 2; r <= 3; r++)
        for (int side = -1; side <= 1; side += 2) {
            float m[3];
            member_spot(r, m);
            float x = m[0] + side * m[2] * 0.75f, y = m[1];
            stage_point(&x, &y);
            draw_jet_flat(x, y, m[2] * 0.72f * G.cam_z, r * 2 + side, (float)since);
        }
    gfx_blend(BLEND_ALPHA);
}

// pools of light on the stage floor under each player. World Tour picks the band out of a dark venue with a lamp on
// every mark; the one the camera's on gets a little more. Drawn before the band so the glow sits behind their feet.
// Vita keeps the same World Tour lighting, but the glow quads are smaller so the extra fill rate never costs frames.
#ifdef __vita__
#define BAND_FX_SCALE 0.68f
#else
#define BAND_FX_SCALE 1.0f
#endif
// a soft backlight behind each player, the way World Tour picks the band out of the venue: silhouettes first, the
// models drawn over them. Wider and fainter than the pool on the floor, and it breathes with the kick.
static void draw_band_backlight(float pulse)
{
    if (!G.marks || cfg.light_fx || G.cam_z <= 1.25f)
        return;
    const Sprite * dot = atlas_get(res.stage, "dot");
    gfx_blend(BLEND_ADD);
    for (int r = 0; r < 4; r++) {
        if (!G.band[r])
            continue;
        float m[3];
        member_spot(r, m);
        float x = m[0], y = m[1] - 58 * m[2] / 110;
        stage_point(&x, &y);
        float w = (250 + 85 * pulse) * G.cam_z * m[2] / 110 * BAND_FX_SCALE;
        gfx_sprite(dot, x - w / 2, y - w / 2, w, w, col3(r == 1 ? G.light_col : G.key_col, 0.12f + 0.07f * pulse));
    }
    gfx_blend(BLEND_ALPHA);
}

static void draw_band_spots(float pulse)
{
    if (!G.marks || cfg.light_fx || G.cam_z <= 1.25f)
        return;
    const Sprite * dot = atlas_get(res.stage, "dot");
    gfx_blend(BLEND_ADD);
    for (int r = 0; r < 4; r++) {
        if (!G.band[r])
            continue;
        float m[3];
        member_spot(r, m);
        float x = m[0], y = m[1];
        stage_point(&x, &y);
        float w = (120 + 55 * pulse) * G.cam_z * m[2] / 110 * BAND_FX_SCALE;
        float a = (0.12f + 0.10f * pulse + (G.cine_who == r ? 0.08f : 0)) * (0.5f + 0.5f * G.band_loud);
        gfx_sprite(dot, x - w / 2, y - w * 0.16f, w, w * 0.32f, col3(r == 1 ? G.light_col : G.key_col, a));
    }
    gfx_blend(BLEND_ALPHA);
}

// on the title screen (web only): the four members of the World Tour line-up, drawn by the game's own renderer.
void game_draw_title_band(void)
{
    if (G.marks && (G.band[0] || G.band3d[0]))
        draw_band(0);
}

// the rig over the stage: a truss of moving lamps, whose beams dance through the song's patterns, one always on whoever
// the camera's on
static void draw_rig(double beat, float pulse)
{
    enum { LAMPS = 6 };
    const Sprite * truss = atlas_get(res.stage, "truss"), * lamp = atlas_get(res.stage, "lamp");
    const Sprite * beam = atlas_get(res.stage, "beam");
    float lamp_x[LAMPS], lamp_y[LAMPS];
    const int aside = gfx_over_x() > 0 ? 1 + (int)(gfx_over_x() / 256) : 0;
    for (int i = -1 - aside; i < 5 + aside; i++) {
        float x = i * 256.0f, y = 6;
        stage_point(&x, &y);
        gfx_sprite(truss, x, y, 256 * G.cam_z, 30 * G.cam_z, col3(G.stage_col, 1));
    }
    for (int i = 0; i < LAMPS; i++) {
        lamp_x[i] = 90 + i * 156.0f;
        lamp_y[i] = 24;
        stage_point(&lamp_x[i], &lamp_y[i]);
    }
    float tx = 480, ty = 300;
    if (G.focus >= 0) {
        float m[3];
        member_spot(G.focus, m);
        tx = m[0];
        ty = m[1];
        stage_point(&tx, &ty);
    }
    int spot = (int)((tx - 12) / 156 + 0.5f);
    spot = spot < 0 ? 0 : spot >= LAMPS ? LAMPS - 1 : spot;
    int pattern = (int)floor(beat / 16) & 3;
    float swing = sinf((float)beat * 3.14159265f / 4), level = 0.2f + 0.26f * G.band_loud + 0.26f * pulse * G.band_loud;
    if (G.rock < 0.33f && !G.sp_active)
        level *= 0.6f;
    if (G.sp_active)
        level = 0.42f + 0.3f * pulse;
    // a crash cymbal in the drummer's part hits the lights white for a moment
    float crash = G.t >= G.crash_t && G.band_loud > 0.03f ? expf((float)-(G.t - G.crash_t) * 8) : 0;
    level += 0.3f * crash;
    gfx_blend(BLEND_ADD);
    for (int i = 0; i < LAMPS; i++) {
        float from = (i - 2.5f) * 0.17f, angle;
        if (pattern == 1)
            angle = (i & 1 ? 0.34f : -0.34f) * swing;
        else if (pattern == 2)
            angle = -from * 1.6f + 0.18f * swing;
        else if (pattern == 3)
            angle = atan2f(-(480 - lamp_x[i]), 300) + 0.12f * swing * (i & 1 ? 1 : -1);
        else
            angle = from + 0.3f * swing;
        float a = level;
        if (G.focus >= 0 && i == spot) {
            // the beam hangs straight down at zero, so the angle is from +y, not from +x
            angle = atan2f(-(tx - lamp_x[i]), ty - lamp_y[i]);
            a = 0.5f + 0.3f * pulse;
        }
        sprite_rot(beam, lamp_x[i], lamp_y[i], 200 * G.cam_z, 450 * G.cam_z, beam->w / 2.0f, 0, angle,
                   col3(G.key_col, a));
        // where the beam meets the stage it leaves a pool of its light, wider and fainter the further it's come
        float fx = 480, fy = 305;
        stage_point(&fx, &fy);
        float len = 450 * G.cam_z, c = cosf(angle), along = c > 0.2f ? (fy - lamp_y[i]) / c : -1;
        if (along > 0 && along < len * 0.9f && !cfg.light_fx) {
            float px = lamp_x[i] - sinf(angle) * along, k = along / len, pw = (90 + 90 * k) * G.cam_z / c;
            gfx_sprite(atlas_get(res.stage, "dot"), px - pw / 2, fy - pw * 0.13f, pw, pw * 0.26f,
                       col3(G.key_col, fminf(a * 1.2f * (1 - 0.5f * k), 0.8f)));
        }
    }
    gfx_blend(BLEND_ALPHA);
    for (int i = 0; i < LAMPS; i++)
        gfx_sprite(lamp, lamp_x[i] - 15 * G.cam_z, lamp_y[i] - 18 * G.cam_z, 30 * G.cam_z, 36 * G.cam_z,
                   col3(G.key_col, 1));
    // the lamps flare with the kick
    const Sprite * dot = atlas_get(res.stage, "dot");
    float size = (46 + 54 * pulse * G.band_loud) * G.cam_z;
    gfx_blend(BLEND_ADD);
    for (int i = 0; i < LAMPS; i++)
        gfx_sprite(dot, lamp_x[i] - size / 2, lamp_y[i] - size / 2 + 8, size, size, col3(G.key_col, 0.35f + 0.5f * pulse));
    if (crash > 0.03f) {
        float cs = (70 + 50 * crash) * G.cam_z;
        for (int i = 0; i < LAMPS; i++)
            gfx_sprite(dot, lamp_x[i] - cs / 2, lamp_y[i] - cs / 2 + 8, cs, cs, with_alpha(WHITE, 0.75f * crash));
    }
    gfx_blend(BLEND_ALPHA);
}

// lasers from behind the kit, fanned out over the crowd and sweeping with the beat: a chorus with the crowd behind you,
// and Star Power. They swing in from nothing and fade out the same way
static void draw_lasers(double beat, float pulse)
{
    int sm = G.show_mode;
    bool on = sm != CUE_NONE ? sm == CUE_SEARCH || sm == CUE_FRENZY || sm == CUE_BRE || sm == CUE_CHORUS || G.sp_active
                             : (G.big_section && G.rock >= 0.5f) || G.sp_active;
    G.laser += ((on ? 1 : 0) - G.laser) * ease(0.05f);
    if (G.laser < 0.02f || cfg.light_fx || !G.marks)
        return;
    enum { BEAMS = 5 };
    float sweep = sinf((float)beat * 3.14159265f / 4), spread = 0.26f + 0.06f * sinf((float)beat * 3.14159265f / 8);
    float col[3];
    for (int i = 0; i < 3; i++)                 // a laser's colour is pure: the key colour, its weakest channel taken out
        col[i] = G.key_col[i];
    float lo = fminf(col[0], fminf(col[1], col[2])), hi = fmaxf(col[0], fmaxf(col[1], col[2]));
    for (int i = 0; i < 3; i++)
        col[i] = hi > lo + 0.05f ? (col[i] - lo) / (hi - lo) : 1;
    if (G.sp_active)
        col[0] = 0.45f, col[1] = 0.75f, col[2] = 1;
    const Sprite * dot = atlas_get(res.stage, "dot");
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    gfx_blend(BLEND_ADD);
    // two heads on the truss, either side of the kit, fanned out over the band and swinging against each other so the
    // beams cross
    for (int side = -1; side <= 1; side += 2) {
        float ox = 480 + side * 170, oy = 58;
        stage_point(&ox, &oy);
        gfx_tex(NULL);
        for (int b = 0; b < BEAMS; b++) {
            float ang = (b - (BEAMS - 1) / 2.0f) * spread + side * (0.45f + 0.4f * sweep), len = 900 * G.cam_z;
            float dx = sinf(ang), dy = cosf(ang), nx = dy, ny = -dx;
            float w0 = 1.0f * G.cam_z, w1 = 6 * G.cam_z;
            float ex = ox + dx * len, ey = oy + dy * len;
            float a = G.laser * (0.3f + 0.25f * pulse);
            const float p[4][3] = {{ox - nx * w0, oy - ny * w0, 0}, {ox + nx * w0, oy + ny * w0, 0},
                                   {ex + nx * w1, ey + ny * w1, 0}, {ex - nx * w1, ey - ny * w1, 0}};
            uint32_t c0 = col3(col, a), c1 = col3(col, a * 0.1f);
            const uint32_t c[4] = {c0, c0, c1, c1};
            gfx_quad(p, uv, c);
        }
        // where they come from burns
        float sz = (26 + 16 * pulse) * G.cam_z;
        gfx_sprite(dot, ox - sz / 2, oy - sz / 2, sz, sz, col3(col, 0.7f * G.laser));
    }
    gfx_blend(BLEND_ALPHA);
}

// the air the lights go through
static void draw_haze(void)
{
    const Sprite * haze = atlas_get(res.stage, "haze");
    float t = (float)G.t, a = 0.1f + 0.1f * G.band_loud;
    gfx_blend(BLEND_ADD);
    gfx_sprite(haze, -260 + sinf(t * 0.11f) * 170, 130, 1480, 170, col3(G.key_col, a));
    gfx_sprite(haze, -240 - sinf(t * 0.07f + 2) * 200, 215, 1440, 130, col3(G.key_col, a * 0.8f));
    gfx_blend(BLEND_ALPHA);
}

// two screens hanging from the truss with the song's cover, or the music's bars where it has none
static void draw_screens(float pulse)
{
    const Sprite * dot = atlas_get(res.stage, "dot");
    for (int side = 0; side < 2; side++) {
        // nearer than the stage, so the camera's moves only nudge them and they stay on the screen
        float w = 88, x = (side ? 860 : 12) + G.cam_x * 0.25f, y = 30 + G.cam_y * 0.25f;
        gfx_blend(BLEND_ADD);
        gfx_sprite(dot, x - w * 0.5f, y - w * 0.5f, w * 2, w * 2, col3(G.key_col, 0.14f + 0.14f * pulse));
        gfx_blend(BLEND_ALPHA);
        gfx_rect(x + w * 0.15f, y - 30, 3, 32, RGBA(30, 28, 38, 255));
        gfx_rect(x + w * 0.85f, y - 30, 3, 32, RGBA(30, 28, 38, 255));
        gfx_rect(x - 5, y - 5, w + 10, w + 10, RGBA(14, 9, 24, 255));
        if (G.art) {
            const Sprite art = sprite_whole(G.art);
            int v = 190 + (int)(65 * pulse);
            gfx_sprite(&art, x, y, w, w, RGBA(v, v, v, 255));
            continue;
        }
        for (int i = 0; i < 8; i++) {
            float wob = 0.5f + 0.5f * sinf((float)G.t * (3 + i * 1.3f) + i * 2.1f + side);
            float h = w * (0.12f + 0.84f * wob * (0.25f + 0.75f * G.band_loud));
            gfx_rect(x + w * (i + 0.12f) / 8, y + w - h, w * 0.76f / 8, h, col3(G.key_col, 1));
        }
    }
}

// the crowd down front, seen from behind: everyone keeps their own time, and the better it goes the higher they jump and
// the more hands go up
// the edges of the picture fall away, so the eye stays on the highway and the band, more under Star Power's flood
// The stage's lights all going white for a moment (a strobe, a flare): what's lit goes brighter, up to twice, and a trace of
// haze over it. A white sheet laid over the picture, as it was, turned the dark milky: a grey screen on every beat
static void stage_flash(float r, float g, float b, float k)
{
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    const float x = -gfx_over_x(), y = -gfx_over_y(), w = SCREEN_W - 2 * x, h = SCREEN_H - 2 * y;
    gfx_blend(BLEND_DOUBLE);
    gfx_rect(x, y, w, h, RGBA((int)(255 * r * k), (int)(255 * g * k), (int)(255 * b * k), 255));
    gfx_blend(BLEND_ADD);
    gfx_rect(x, y, w, h, RGBA((int)(255 * r), (int)(255 * g), (int)(255 * b), (int)(14 * k)));
    gfx_blend(BLEND_ALPHA);
}

static void vignette(void)
{
    gfx_tex(NULL);
    gfx_blend(BLEND_ALPHA);
    int a = G.sp_active ? 170 : 125;
    uint32_t edge = RGBA(4, 2, 10, a), none = RGBA(4, 2, 10, 0);
    const float x0 = -gfx_over_x(), w = SCREEN_W - x0, t = -gfx_over_y(), h = SCREEN_H - t, in = SCREEN_W * 0.2f;     // (to the screen's own edges)
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const float l[4][3] = {{x0, t, 0}, {x0 + in, t, 0}, {x0 + in, h, 0}, {x0, h, 0}};
    const uint32_t lc[4] = {edge, none, none, edge};
    gfx_quad(l, uv, lc);
    const float r[4][3] = {{w - in, t, 0}, {w, t, 0}, {w, h, 0}, {w - in, h, 0}};
    const uint32_t rc[4] = {none, edge, edge, none};
    gfx_quad(r, uv, rc);
    const float top[4][3] = {{x0, t, 0}, {w, t, 0}, {w, 100, 0}, {x0, 100, 0}};
    const uint32_t tc[4] = {edge, edge, none, none};
    gfx_quad(top, uv, tc);
}

// World Tour's own sheet of raised hands, four rows of it, three depths across the foot of the picture. Dark against
// the lights, more of them and higher the better it's going; they jump on the beat
// the crowd's mass far back: a strip of raised hands, darker toward the front
static void draw_crowd_mass(double beat, float mood)
{
    Tex * t = res.hands;
    if (!t)
        return;
    float lit[3];
    gfx_tex(t);
    gfx_blend(BLEND_ALPHA);
    for (int row = 0; row < 2; row++) {
        float k = 0.4f + row * 0.3f;
        for (int i = 0; i < 3; i++)
            lit[i] = (0.03f + G.stage_col[i] * 0.05f + G.key_col[i] * 0.14f) * (1.1f - k);
        uint32_t col = col3(lit, 1);
        float bounce = fabsf(sinf(3.14159265f * ((float)beat + row * 0.3f)));
        float h = 100 + row * 18, top = 544 - h * (0.62f + 0.38f * mood) - 26 + 10 * row - bounce * 12 * mood;
        int sheet = ((int)floor(beat * 0.5) + row) & 3;
        float x = -40 + sinf((float)G.t * (0.3f + row * 0.1f) + row) * 16 + row * 90.0f;
        const float wid = 1100;
        float v0 = sheet * 0.25f + 0.01f, v1 = v0 + 0.23f;
        const float uv[4][2] = {{0, v0}, {1, v0}, {1, v1}, {0, v1}};
        const float p[4][3] = {{x, top, 0}, {x + wid, top, 0}, {x + wid, top + h, 0}, {x, top + h, 0}};
        const uint32_t c[4] = {col, col, col, col};
        gfx_quad(p, uv, c);
    }
}

// World Tour's crowd in front of the stage, seen from behind: GHWT's own people (tools/crowd.py), each in the mood the
// song puts them in: bored arms-down when it's going badly, nodding along, cheering when it's going well, wild in Star
// Power. Each loops once a beat (twice as slow when bored), not all on the same frame, lit from the stage in front of
// them so their backs are dark with the show's colour on their heads and shoulders
#define CROWD_CW 52                     // tools/crowd.py's cells
#define CROWD_CH 100
#define CROWD_FRAMES 8
static void draw_crowd(double beat)
{
    if (cfg.no_crowd)
        return;
    float mood = G.rock < 0.33f ? 0.2f : 0.5f + G.rock * 0.5f;
    if (G.sp_active)
        mood = 1;
    mood += G.cheer * 0.35f;            // a streak, a chorus: the crowd surges up
    draw_crowd_mass(beat, mood);
    if (!res.crowd[0])
        return;
    int base = G.sp_active ? 3 : G.rock < 0.33f ? 0 : G.rock > 0.66f || G.cheer > 0.25f ? 2 : 1;
    double bpm = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 120 : 120;
    double speed = 1;
    while (bpm > 1 && bpm * speed > 160)
        speed *= 0.5;
    while (bpm > 1 && bpm * speed < 80)
        speed *= 2;
    const float pi = 3.14159265f;
    gfx_blend(BLEND_ALPHA);
    // back row first; feet below the screen, so the front rows show from the waist up
    static const float scale[3] = {1.6f, 2.1f, 2.7f}, feet[3] = {565, 655, 755};
    static const int count[3] = {14, 11, 9};
    for (int row = 0; row < 3; row++) {
        float sc = scale[row], w = CROWD_CW * sc, h = CROWD_CH * sc;
        // backlit by the stage as in World Tour: near-black shapes, the show's colour along their tops
        float dark = 0.3f - row * 0.07f;            // the nearer, the further from the light
        float lit[3], rim[3];
        for (int i = 0; i < 3; i++) {
            lit[i] = (0.08f + G.stage_col[i] * 0.3f + G.key_col[i] * 0.2f) * dark;
            rim[i] = G.key_col[i] * (0.5f + 0.5f * G.band_loud) * (1 - row * 0.25f);
        }
        // (as many more at each side as a wide screen has room for)
        const int more = (int)ceilf(gfx_over_x() * count[row] / SCREEN_W);
        for (int j = -more; j < count[row] + more; j++) {
            uint32_t hsh = (uint32_t)(row * 97 + j + 1) * 2654435761u;
            float x = (j + 0.5f + ((hsh >> 8 & 255) / 255.0f - 0.5f) * 0.6f) * SCREEN_W / count[row] - w / 2;
            int ped = (int)(hsh >> 20) % 6;
            Tex * t = res.crowd[ped];
            if (!t)
                continue;
            // not everybody's as into it as the rest
            int m = base - ((hsh >> 4 & 3) == 0 && base > 0 && base < 3 ? 1 : 0);
            double loop = m == 0 ? 0.5 : 1;
            float off = (hsh >> 12 & 255) / 255.0f;
            int f = (int)floor((beat * speed * loop + off) * CROWD_FRAMES);
            f = ((f % CROWD_FRAMES) + CROWD_FRAMES) % CROWD_FRAMES;
            // a bounce on the beat when they're into it, a jump in Star Power
            float on = fabsf(sinf((float)(beat * speed + off * 0.3f) * pi));
            float up = (m >= 2 ? on * 0.05f : m == 1 ? on * 0.015f : 0) * h * (0.6f + 0.6f * G.band_loud);
            float sway = sinf((float)G.t * 0.7f + j) * 4 * sc;
            float y = feet[row] - h - up;
            float u0 = (float)(f * CROWD_CW) / t->w, v0 = (float)(m * CROWD_CH) / t->h;
            Sprite s = {t, u0, v0, u0 + (float)CROWD_CW / t->w, v0 + (float)CROWD_CH / t->h, CROWD_CW, CROWD_CH};
            gfx_sprite(&s, x + sway, y, w, h, col3(lit, 1));
            // the stage's light catches their heads and shoulders: the same shape a little up, added faintly
            if (!cfg.light_fx) {
                gfx_blend(BLEND_ADD);
                Sprite top = s;
                top.v1 = s.v0 + (s.v1 - s.v0) * 0.55f;
                gfx_sprite(&top, x + sway, y - 1.5f * sc, w, h * 0.55f, col3(rim, 0.3f));
                gfx_blend(BLEND_ALPHA);
            }
        }
    }
}

static void draw_flashes(void)
{
#ifndef __vita__
    static int old = -1;
    if (old < 0)
        old = getenv("GHV_OLDFLASHES") != NULL;     // tests: on the screen, as they were
#else
    const int old = 0;
#endif
    if (G.venue3d && !old)
        return;                     // (a venue of its own: its crowd's people have them, crowd_lights)
    // a slow song going well: lighters up in the crowd, swaying with the beat
    double bpm = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 120 : 120;
    if (bpm > 1 && bpm < 96 && G.rock > 0.5f && G.t > 2) {
        const Sprite * dot = atlas_get(res.stage, "dot");
        double q = chart_quarters(G.chart, G.t);
        float sway = sinf((float)q * 3.14159265f / 2);
        gfx_blend(BLEND_ADD);
        for (int j = 0; j < 22; j++) {
            uint32_t h = (uint32_t)j * 2654435761u;
            float x = (h >> 12 & 1023) / 1023.0f * 280, y = 440 + (h >> 22 & 63) * 1.4f;
            if (h & 1)
                x = SCREEN_W - x;
            x += sway * (8 + (h >> 4 & 7));
            float fl = 0.75f + 0.25f * sinf((float)G.t * (9 + (h >> 8 & 7)) + j);
            gfx_sprite(dot, x - 9, y - 12, 18, 22, RGBA(255, 190, 90, (int)(200 * fl)));
            gfx_sprite(dot, x - 3, y - 6, 6, 9, RGBA(255, 250, 220, (int)(230 * fl)));
        }
        gfx_blend(BLEND_ALPHA);
    }
    // phones and cameras going off in the crowd: more the better it's going, a storm under Star Power
    {
        const Sprite * dot = atlas_get(res.stage, "dot");
        float rate = G.sp_active ? 1 : G.cheer > 0.25f ? 0.8f : G.rock > 0.66f ? 0.35f : G.rock > 0.33f ? 0.12f : 0;
        rate *= 0.4f + 0.6f * G.band_loud;
        int slot = (int)(G.t * 20);
        gfx_blend(BLEND_ADD);
        for (int k = 0; k < 4; k++) {
            int sl = slot - k;          // a flash lasts four twentieths of a second, fading
            for (int j = 0; j < 6; j++) {
                uint32_t h = (uint32_t)sl * 2654435761u + (uint32_t)j * 40503u;
                if ((h >> 8 & 1023) / 1023.0f > rate * 0.8f)
                    continue;
                // either side of the highway, where the crowd shows
                float x = (h >> 12 & 1023) / 1023.0f * 300, y = 400 + (h >> 22 & 127) * 1.05f, a = 1 - k / 4.0f;
                if (h & 1)
                    x = SCREEN_W - x;
                float sz = 10 + (h >> 4 & 15);
                gfx_sprite(dot, x - sz, y - sz, sz * 2, sz * 2, RGBA(255, 255, 255, (int)(230 * a)));
                gfx_sprite(dot, x - sz * 3, y - sz * 3, sz * 6, sz * 6, RGBA(200, 220, 255, (int)(60 * a)));
            }
        }
        gfx_blend(BLEND_ALPHA);
    }
}

static void draw_party(void)
{
    double since = G.t - G.party_t;
    if (since < 0 || since > 3)
        return;
    static const uint32_t cols[5] = {RGBA(255, 214, 90, 255), RGBA(255, 96, 190, 255), RGBA(100, 225, 255, 255),
                                     RGBA(176, 120, 255, 255), RGBA(255, 255, 255, 255)};
    const Sprite * star = atlas_get(res.stage, "star"), * bit = atlas_get(res.stage, "confetti");
    uint32_t seed = (uint32_t)(G.party_t * 16);
    float fade_out = since > 2.3 ? (float)(3 - since) / 0.7f : 1;
    for (int i = 0; i < 56; i++) {
        uint32_t h = (seed + i) * 2654435761u;
        float tau = (float)since - (float)(h >> 8 & 63) / 100;
        if (tau < 0)
            continue;
        float x = (float)(h >> 14 & 1023) * 0.95f + sinf(tau * 3 + i) * 24;
        float y = -24 + tau * (170 + (h >> 24 & 127));
        float size = i % 3 == 0 ? 22 : 15;
        sprite_rot(i % 3 == 0 ? star : bit, x, y, size, size, (i % 3 == 0 ? star : bit)->w / 2.0f,
                   (i % 3 == 0 ? star : bit)->h / 2.0f, tau * (2.5f + i % 5) + i, with_alpha(cols[i % 5], fade_out));
    }
}

// GHWT's moods: a key colour and a wash colour (StageLights.Palettes in YargLook)
static const float palettes[6][2][3] = {
    {{1, 0.55f, 0.15f}, {0.9f, 0.1f, 0.05f}},   // amber over red
    {{0.35f, 0.5f, 1}, {0.6f, 0.1f, 0.9f}},     // blue over violet
    {{1, 0.85f, 0.6f}, {1, 0.35f, 0.05f}},      // white-hot over orange
    {{0.2f, 1, 0.45f}, {0.05f, 0.35f, 0.9f}},   // green over blue
    {{1, 0.2f, 0.6f}, {0.4f, 0.05f, 1}},        // magenta over purple
    {{1, 0.9f, 0.3f}, {0.9f, 0.4f, 0.05f}},     // gold over amber
};

static uint32_t col3(const float c[3], float a)
{
    int v[3];
    for (int i = 0; i < 3; i++) {
        float x = c[i] * 255;
        v[i] = x < 0 ? 0 : x > 255 ? 255 : (int)x;
    }
    return RGBA(v[0], v[1], v[2], (int)(a * 255));
}

// The venue picture (its lighting baked in, the stage rendered from the audience by tools/venues.py) and its lights
// alone on top, added: the lights pulse on every beat in the show's colours, which are the section's (every two bars
// where the chart names none) and as bright as the song is loud; a solo goes through them on every beat, a streak at
// the top multiplier heats them up, Star Power floods the stage blue-white and a band that's failing plays under a
// guttering red. The stage itself takes a little of the show's colour, and the camera never quite stands still.
static float clamp01(float v);
// the chart's light show up to now: a look, a keyframe step, a flare or the jets
static void run_cues(void)
{
    const Chart * c = G.chart;
    if (!c->cue_count)
        return;
    if (G.cue_i > 0 && c->cues[G.cue_i - 1].time / 1e6 > G.t + 0.05) {
        // back in the song (practice, a restart): from the top
        G.cue_i = G.cue_step = 0;
        G.cue_mode = CUE_NONE;
    }
    while (G.cue_i < c->cue_count && c->cues[G.cue_i].time / 1e6 <= G.t) {
        const char * n = c->cues[G.cue_i++].name;
        bool late = G.t - c->cues[G.cue_i - 1].time / 1e6 > 0.3;    // caught up after a seek: no flashes
        if (!strcmp(n, "next"))
            G.cue_step++;
        else if (!strcmp(n, "prev"))
            G.cue_step--;
        else if (!strcmp(n, "first"))
            G.cue_step = 0;
        else if (!strcmp(n, "bonusfx")) {
            if (!late && G.rock >= 0.4f) {
                stage_big(false);
                party();
            }
        } else if (!strncmp(n, "flare", 5)) {
            if (!late) {
                G.flare_t = G.t;
                G.flare_len = strstr(n, "slow") ? 0.9 : 0.3;
            }
        } else {
            const int look = cue_look(n);
            if (look >= 0) {
                if (look != G.cue_mode)
                    G.cue_t = G.t;
                G.cue_mode = look;
                G.cue_step = 0;
            }
        }
    }
}

// The director of the 3D band: every two bars a new shot, as Guitar Hero cuts. The count-in on the whole band in a
// line; then round the members, more often whoever plays your part, the singer's face while there's a line to sing,
// now and then the whole stage (the venue's own picture); a solo stays on you; Star Power cuts to you from the floor;
// the last chord goes back to the stage for the fireworks
static void cine_mark(int r, float m[3]);
static void cine_target(float at[3]);

// whether a shot's camera, at both ends of its move, sees who it's on past the venue
static bool cine_clear_now(int shot, int who, float side);
static bool cine_view_clear(const CineShot * cs, int shot, int who, float side);

// the answer for each shot, member and side, worked out once for the venue (cine_warm, as the song loads): a cut
// took up to a few milliseconds on a PC, many more on a Vita, and showed as a stutter at the cut
static int8_t cine_memo[CS_COUNT][4][2];
static const void * cine_memo_for;

static bool cine_clear(int shot, int who, float side)
{
    if (cine_memo_for != (const void *)G.venue3d) {
        memset(cine_memo, -1, sizeof(cine_memo));
        cine_memo_for = G.venue3d;
    }
    if (shot == CS_DRUMS && who == 0 && side < 0) {
        bool any = false;
        for (int i = 0; i < KIT_SHOTS; i++)
            any |= kit_clear[i];
        return any;
    }
    int8_t * m = &cine_memo[shot][who & 3][side > 0];
    if (*m < 0)
        *m = cine_clear_now(shot, who, side) ? 1 : 0;
    return *m == 1;
}

// which ways round each of them a close shot's camera could stand, a bit for each 30 degrees from the audience's side
// (nothing of the venue between it and them), found with the rest as the song loads
static uint16_t cine_open[4];

static void cine_open_find(void)
{
    for (int r = 1; r < 4; r++) {
        cine_open[r] = 0;
        float m[3];
        cine_mark(r, m);
        for (int k = 0; k < 12; k++) {
            const float a = k * 3.14159265f / 6, s = sinf(a), c = cosf(a);
            const float eye[3] = {m[0] + 2.4f * s, m[1] + 1.35f, m[2] + 2.4f * c};
            bool clear = true;
            for (int i = 0; i < 3 && clear; i++) {
                const float to[3] = {m[0] + c * (i - 1) * 0.55f, m[1] + 1.25f, m[2] - s * (i - 1) * 0.55f};
                clear = !venue3d_blocked(G.venue3d, eye, to);
            }
            if (clear)
                cine_open[r] |= (uint16_t)(1 << k);
        }
    }
}

// whether a camera could stand at this yaw to look at them
static bool cine_open_at(int r, float yaw)
{
    float k = yaw / (3.14159265f / 6);
    int a = (int)floorf(k), b = a + 1;
    a = ((a % 12) + 12) % 12, b = ((b % 12) + 12) % 12;
    return (cine_open[r] >> a & 1) && (cine_open[r] >> b & 1);
}

static void spill_warm(void);
// our own flown shots of this venue, for this song (ownshots.c)
static void own_shots_find(void)
{
    static OwnShot s[24];
    int n = 0;
    if (G.wt && G.venue3d && G.marks
#ifndef __vita__
        && !getenv("GHV_NOOWNSHOTS")        // tests: World Tour's alone, as before
#endif
    ) {
        OwnStage g = {.v = G.venue3d, .people = crowd3d_ready() && wtcrowd_ready(), .seed = 2166136261u};
        for (const char * k = G.song ? G.song->name : ""; *k; k++)
            g.seed = (g.seed ^ (uint8_t)*k) * 16777619u;
        float mid[3] = {0, 0, 0}, front = -1e9f;
        for (int r = 0; r < 4; r++) {
            cine_mark(r, g.mark[r]), g.on[r] = G.band[r] && G.band3d[r];
            for (int c = 0; c < 3; c++)
                mid[c] += g.mark[r][c] / 4;
            front = fmaxf(front, g.mark[r][2]);
        }
        n = ownshots_make(&g, s, 24);
        // (no looking out at the crowd where it isn't at the stage: Hong Kong's is on boats across the water, and the picture was an empty deck)
        const int by = wtcrowd_ready() ? wtcrowd_near(mid, front, 9) : 0;
        if (by < 30) {
            int k = 0;
            for (int i = 0; i < n; i++)
                if (s[i].kind != OWN_CROWD)
                    s[k++] = s[i];
            n = k;
        }
        plat_log("shots: %d of ours, %d of the crowd at the stage", n, by);
    }
    wtcam_own(s, n);
}

static StagePlace stage_place;          // what stagefx.c wants to know of this venue
static void stage_place_find(void)
{
    float mk[4][3];
    for (int r = 0; r < 4; r++)
        cine_mark(r, mk[r]);
    stagefx_place(&stage_place, G.venue3d, (const float (*)[3])mk);
    if (!strcmp(G.venue_zone, "tool"))
        stage_place.nsky = stage_place.nout = 0;        // (what's over that one is no sky)
}

static void cine_warm(void)
{
    for (int i = 0; i < KIT_SHOTS; i++)
        kit_clear[i] = !G.venue3d || !G.marks || cine_view_clear(&cine_kit[i], CS_DRUMS, 0, -1);
#ifndef __vita__
    plat_log("cine: the drummer's nine from his side: %d %d %d %d %d %d %d %d %d", kit_clear[0], kit_clear[1], kit_clear[2], kit_clear[3], kit_clear[4], kit_clear[5], kit_clear[6],
             kit_clear[7], kit_clear[8]);
#endif
    if (!G.venue3d || !G.marks)
        return;
    spill_warm();
    cine_open_find();
    own_shots_find();
    stage_place_find();
    for (int shot = 0; shot < CS_COUNT; shot++)
        for (int who = 0; who < 4; who++)
            for (int sd = 0; sd < 2; sd++)
                cine_clear(shot, who, sd ? 1 : -1);
}

// a close shot of a guitarist's hand that's gone from it (own_aim)
static bool hand_lost(int shot, int who)
{
    // (as it's cut to, before it's seen; or once it's been on for a while. In between, it was a close-up for a tenth of a second)
    return who >= 2 && shot >= 0 && cine_def(shot, who)->anchor > 2 && G.fret_bad_t > 0 && G.t >= G.fret_bad_t && G.t - G.fret_bad_t < 0.1 && (G.t == pic.t || G.t - pic.t > 0.7);
}

// a close shot about to be cut to, of somebody who's their back to us (a moment turned them to the drummer): the picture was their hair. Whoever of the others
// faces this way instead, in a shot of theirs
static void cine_turned(int * shot, int * who)
{
    static int turn;
    if (*who < 1 || *who > 3 || *shot < 0 || *shot == CS_LINE || *shot == CS_HERO)
        return;
    for (int k = 0; k < 4; k++) {
        const int r = k ? (*who + k) & 3 : *who;
        if (!G.band[r] || !G.band3d[r] || (k && !G.band_part[r].on))
            continue;
        const bool known = G.live_t[r] > G.t - 1 && G.live_t[r] <= G.t + 0.5;
        const float away = r && known ? fabsf(remainderf(G.live_yaw[r], 6.2831853f)) : 0;
        const int s = !k ? *shot : r == 0 ? CS_DRUMS : r == 1 ? CS_FACE : cine_hands(turn);
        // (their hands want them facing us: from the side it's the back of a neck and a thumb)
        if (away > (r >= 2 && cine_def(s, r)->anchor > 2 ? 0.95f : 1.75f))
            continue;
        turn += k > 0;
        *who = r, *shot = s;
        return;
    }
}

static bool cine_clear_now(int shot, int who, float side)
{
    return cine_view_clear(shot == CS_DRUMS && who == 0 ? &cine_kit[0] : cine_def(shot, who), shot, who, side);
}

static bool cine_view_clear(const CineShot * cs, int shot, int who, float side)
{
    float at[3], rad = 3.14159265f / 180;
    if (shot == CS_LINE) {
        float g[3], b[3];
        cine_mark(2, g);
        cine_mark(3, b);
        at[0] = (g[0] + b[0]) / 2;
        at[1] = (g[1] + b[1]) / 2 + 1.2f;
        at[2] = (g[2] + b[2]) / 2;
    } else {
        cine_mark(who, at);
        at[1] += (cs->anchor == 0 ? (who ? 1.62f : 1.25f) : cs->anchor == 1 ? (who ? 1.32f : 1.0f) : (who ? 1.0f : 0.7f)) + cs->up;
    }
    // the move's start, middle and end; at each, a line to them and lines across the picture's middle (a lamp or an
    // amp right by the lens fills half the screen though the line to their chest is clear)
    for (int step = 0; step < 3; step++) {
        float u = step * 0.5f;
        float yaw = -side * (cs->yaw0 + (cs->yaw1 - cs->yaw0) * u) * rad, pitch = (cs->pitch0 + (cs->pitch1 - cs->pitch0) * u) * rad;
        float vis = cs->vis0 + (cs->vis1 - cs->vis0) * u, wide = vis * SCREEN_W / SCREEN_H;
        float eye[3] = {at[0] + cs->dist * sinf(yaw) * cosf(pitch), at[1] + cs->dist * sinf(pitch), at[2] + cs->dist * cosf(yaw) * cosf(pitch)};
        float rx = cosf(yaw), rz = -sinf(yaw);        // the picture's across, on the floor
        static const float spots[5][2] = {{0, 0}, {-0.28f, 0}, {0.28f, 0}, {0, -0.3f}, {0, 0.25f}};
        for (int k = 0; k < 5; k++) {
            float to[3] = {at[0] + rx * spots[k][0] * wide, at[1] + spots[k][1] * vis, at[2] + rz * spots[k][0] * wide};
            if (venue3d_blocked(G.venue3d, eye, to))
                return false;
        }
    }
    return true;
}

// true while the World Tour track's own camera is the show. Its drummer and guitar close-ups are re-framed by our
// own shots (cine_shots) instead: those are the shots where the track's camera stood inside the kit, or framed the
// guitarist's body rather than the hand. Everything about the drawing has to agree on this, or the band is drawn
// round the track's pivot while the lens is ours.
static bool wt_track_cam(void)
{
    return G.wt && G.wtv_ok && !G.cine_ours && G.cine_shot != CS_DRUMS && G.cine_shot != CS_FRET && G.cine_shot != CS_NECK &&
           G.cine_shot != CS_PICK && G.cine_shot != CS_PLAY && G.cine_shot != CS_FACE;     // (the singer's close-up in place of one of its shots: ours, not its lens)
}

// where a member's chest is now: as last drawn (a moment can walk them metres off their mark), else over their mark
static void member_now(int r, float out[3])
{
    if (G.live_t[r] > G.t - 2 && G.live_t[r] <= G.t + 0.5 && (G.live_chest[r][0] != 0 || G.live_chest[r][2] != 0))
        memcpy(out, G.live_chest[r], 12);
    else {
        cine_mark(r, out);
        out[1] += 1.2f;
    }
}

#ifndef __vita__
// tests: the lens of our own shots after the hand itself, and after where their loop has them, as before
static bool old_ride(void)
{
    static int old = -1;
    if (old < 0)
        old = getenv("GHV_OLDRIDE") != NULL;
    return old;
}
#else
#define old_ride() false
#endif

#ifndef __vita__
static bool old_cut_aim(void)
{
    static int old = -1;
    if (old < 0)
        old = getenv("GHV_OLDCUTAIM") != NULL;      // tests: a cut's first frame as it was
    return old;
}
#else
#define old_cut_aim() false
#endif

// one of ours in place of World Tour's shot, till its next cut: which, whose, from which side (0: whichever's clear)
static int held = -1, held_who;
static float held_side;

// A cut to one of World Tour's shots: aimed at once at the bone it's locked to. It's found as they're drawn, which is after
// the camera's set, so every such shot's first frame looked down the line stored with it instead: a wall, a corner of the
// room, for a sixtieth of a second at each cut
static void wt_aim_cut(void)
{
    G.wt_aimed = G.wt_guess = false;
    int r = G.wtv.a.look, b = G.wtv.a.bone;
    if (r < 0 || r > 3 || old_cut_aim())
        return;
    int part = b == 3 ? 2 : b == 1 ? 1 : 0;
    if (G.live_t[r] > G.t - 2 && G.live_t[r] <= G.t + 0.5)
        memcpy(G.wt_aim, part == 1 ? G.live_chest[r] : G.live_ends[r][part / 2], 12);
    else {
        static const float high[2][3] = {{1.2f, 0.95f, 0.65f}, {1.6f, 1.3f, 1.0f}};     // (not seen lately: over their mark)
        cine_mark(r, G.wt_aim);
        G.wt_aim[1] += high[r != 0][part];
    }
    G.wt_aim[1] -= b == 2 ? 0.14f : 0;
    G.wt_aimed = G.wt_guess = true;
}

// a member standing in the close shot's line of sight, nearer the camera than the one it's on: left out of the shot
static bool cine_in_the_way(int r)
{
    if (G.cine_shot < 0 || G.cine_shot == CS_LINE)
        return false;
    if (wt_track_cam()) {
        // World Tour's shot: whoever stands right by its lens (inside them the picture is their insides)
        float mk[3];
        member_now(r, mk);          // (their chest where they are now, not their mark)
        mk[1] -= 1.2f;
        float dx = mk[0] - G.wt_eye[0], dz = mk[2] - G.wt_eye[2];
        if (r == G.cine_who)
            return false;
        if (dx * dx + dz * dz < 0.9f * 0.9f && G.wt_eye[1] < mk[1] + 2.2f)
            return true;
        // and whoever stands across its line of sight on the way to the one it's on (a tight singer shot through the
        // bassist: a striped sleeve filled the picture). Their middle within 0.45 m of the line, nearer than the subject
        float at[3], q[3], d[3], len = 0, t = 0, off = 0;
        cine_mark(G.cine_who, at);
        at[1] += G.cine_who ? 1.4f : 1.1f;
        mk[1] += 1.2f;
        for (int c = 0; c < 3; c++) {
            d[c] = at[c] - G.wt_eye[c];
            q[c] = mk[c] - G.wt_eye[c];
            len += d[c] * d[c];
        }
        len = sqrtf(len);
        if (len < 0.5f)
            return false;
        for (int c = 0; c < 3; c++)
            t += q[c] * d[c] / len;
        if (t < 0.2f || t > len - 0.5f)
            return false;
        for (int c = 0; c < 3; c++) {
            float e = q[c] - d[c] / len * t;
            off += e * e;
        }
        return sqrtf(off) < 0.45f;
    }
    if (G.cine_real >= 0 && G.cine_real < G.nreal) {
        // the venue's own shot: whoever stands right by its lens (a shot past the drummer, from beside his kit)
        const float * e = G.real[G.cine_real].eye;
        float mk[3];
        cine_mark(r, mk);
        float dx = mk[0] - e[0], dz = mk[2] - e[2];
        return dx * dx + dz * dz < 1.5f * 1.5f;
    }
    const CineShot * cs = cine_def(G.cine_shot, G.cine_who);
    float at[3], mk[3], rad = 3.14159265f / 180;
    cine_mark(G.cine_who, at);
    at[1] += G.cine_who ? 1.3f : 1.0f;
    float yaw = -G.cine_side * (cs->yaw0 + cs->yaw1) * 0.5f * rad, pitch = (cs->pitch0 + cs->pitch1) * 0.5f * rad;
    float eye[3] = {at[0] + cs->dist * sinf(yaw) * cosf(pitch), at[1] + cs->dist * sinf(pitch), at[2] + cs->dist * cosf(yaw) * cosf(pitch)};
    cine_mark(r, mk);
    mk[1] += 1.2f;
    float d[3], q[3], len = 0, t = 0;
    for (int c = 0; c < 3; c++) {
        d[c] = at[c] - eye[c];
        q[c] = mk[c] - eye[c];
        len += d[c] * d[c];
    }
    len = sqrtf(len);
    if (len < 0.1f)
        return false;
    for (int c = 0; c < 3; c++)
        t += q[c] * d[c] / len;
    if (t < 0.2f || t > len - 0.4f)
        return false;           // behind the camera, or level with them or beyond: in the background
    float off = 0;
    for (int c = 0; c < 3; c++) {
        float e = q[c] - d[c] / len * t;
        off += e * e;
    }
    return sqrtf(off) < 1.5f;      // near the lens a body fills a wide part of the picture
}

// who the camera wants now: someone's solo (theirs, from their own chart), the drums with nobody else playing (a fill,
// a break), the singer with a line to sing while the guitars rest; -1 nobody in particular
// who has the most going on in the next two seconds: their notes there (the singer: a line being sung counts as a
// busy part); -1 when nobody stands out (the busiest under one and a half times the next)
static int cine_busiest(void)
{
    float sc[4] = {0, 0, 0, 0};
    for (int r = 0; r < 4; r++) {
        if (!G.band[r] || !G.band3d[r])
            continue;
        if (r == 1) {
            sc[r] = G.band_part[1].on && vox_singing(G.t + 0.3) ? 8 : 0;
            continue;
        }
        const Part * p = G.band_part[r].part;
        if (!p)
            continue;
        int n = 0;
        for (int i = G.band_part[r].next; i < p->note_count && p->notes[i].time / 1e6 < G.t + 2 && n < 64; i++)
            n++;
        sc[r] = r == 0 ? n * 0.5f : (float)n;      // (the drums' notes come thick in any case)
    }
    int best = -1;
    for (int r = 0; r < 4; r++)
        if (sc[r] > 0 && (best < 0 || sc[r] > sc[best]))
            best = r;
    for (int r = 0; r < 4 && best >= 0; r++)
        if (r != best && sc[r] * 1.5f > sc[best])
            return -1;
    return best;
}

static int cine_star(void)
{
    for (int r = 2; r >= 0; r -= 2)             // the guitar's solo first, then a drum solo
        if (G.band[r] && G.band3d[r] && band_soloing(r))
            return r;
    if (G.band[3] && G.band3d[3] && band_soloing(3))
        return 3;
    bool g = G.band_part[2].on, b = G.band_part[3].on, d = G.band_part[0].on, v = G.band_part[1].on;
    if (d && !g && !b && !v && G.band[0] && G.band3d[0])
        return 0;
    if (v && !g && !b && G.band[1] && G.band3d[1])
        return 1;
    return -1;
}

// the song's own World Tour lightshow and cuts, found once per song
static void ls_song_for(const Song * song)
{
    static const Song * was;
    static bool any;
    if (song == was && any)
        return;
    was = song, any = true;
    ls_song(song ? song->name : NULL, song ? song->artist : NULL);
}

static void wt_frame(void);

static void v3norm(float v[3]);

// whether a World Tour shot placed in the world (on nobody) has any of the band in its picture
static bool wt_placed_sees_band(void)
{
    const WtCam * c = &G.wtv.a;
    float f[3] = {c->fwd[0], c->fwd[1], c->fwd[2]}, up[3] = {c->up[0], c->up[1], c->up[2]};
    v3norm(f);
    v3norm(up);
    float rt[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    float th = tanf(c->hfov * (float)M_PI / 360), tv = th * 9 / 16;
    for (int r = 0; r < 4; r++) {
        if (!G.band[r] || !G.band3d[r])
            continue;
        float mk[3];
        cine_mark(r, mk);
        for (int k = 0; k < 2; k++) {               // their middle and their head
            float v[3] = {mk[0] - c->eye[0], mk[1] + (k ? 1.6f : 0.9f) - c->eye[1], mk[2] - c->eye[2]};
            float z = v[0] * f[0] + v[1] * f[1] + v[2] * f[2];
            if (z < 0.3f || z > 60)
                continue;
            float x = (v[0] * rt[0] + v[1] * rt[1] + v[2] * rt[2]) / z, y = (v[0] * up[0] + v[1] * up[1] + v[2] * up[2]) / z;
#ifndef __vita__
            if (getenv("GHV_SEELOG"))
                plat_log("sees r%d k%d mark %.2f %.2f %.2f eye %.2f %.2f %.2f z %.2f x %.2f/%.2f y %.2f/%.2f", r, k, mk[0], mk[1],
                         mk[2], c->eye[0], c->eye[1], c->eye[2], z, x, th, y, tv);
#endif
            if (fabsf(x) < th * 0.75f && fabsf(y) < tv * 0.9f)      // (well in: at the edge is a sliver, or behind the set)
                return true;
        }
    }
    return false;
}

// The camera's asked for a cut wherever in the song somebody's going to do something else: in and out of their moments, at a chorus and after it, where a singer's performance goes on from another
// place in it, where a part falls silent and as it comes in again. (Most have one near enough already: it's brought there.) own: a World Tour song by its own cuts, which its moments were made with
typedef struct { float t0, t1; int who; } CutWant;
static int want_order(const void * a, const void * b)
{
    const float x = ((const CutWant *)a)->t1, y = ((const CutWant *)b)->t1;
    return x < y ? -1 : x > y;
}

static void cuts_for_them(bool own)
{
#ifndef __vita__
    if (getenv("GHV_NOCUTS"))
        return;
#endif
    enum { MOST = 700 };
    CutWant * w = malloc(sizeof(CutWant) * MOST);
    int n = 0;
    if (!w || !G.chart)
        goto done;
#define WANT(a_, b_, who_) do { if (n < MOST && (b_) > (a_) && (a_) > G.intro_end) w[n++] = (CutWant){(float)(a_), (float)(b_), who_}; } while (0)
    for (int r = 1; r < 4 && !own; r++)
        for (int i = 0; G.show[r][0] && i < disc_perf_count(G.perf[r]); i++) {
            double at, len;
            if (!disc_perf_when(G.perf[r], i, &at, &len))
                continue;
            at -= BAND_LEAD;
            WANT(at + 0.02, at + fmin(0.6, len / 4 - 0.05), r);
            WANT(at + len - fmin(1.1, len / 3 - 0.02), at + len - 0.08, -1);
        }
    // where they go harder and ease off again
    const double end = G.last_note_end;
    for (int i = 0; i < hard_.n; i++)
        if (G.show[1][1] || G.show[2][1] || G.show[3][1])
            WANT(hard_.t[i] - 0.8, hard_.t[i] + 0.9, -1);
    for (int r = 2; r < 4; r++) {
        const Part * p = G.band_part[r].part;
        for (int k = 0; p && G.show[r][1] && k < p->solo_count; k++)
            for (int e = 0; e < 2; e++) {
                const double t = (e ? p->solos[k].end : p->solos[k].start) / 1e6;
                if (!hard_at(1, t))
                    WANT(t - 0.8, t + 0.9, e ? -1 : r);
            }
    }
    // along the song a tenth of a second at a time: the singer's bars
    int bar[2] = {-2, -2};
    double sung = -1;
    for (double t = 0.05; t < end; t += 0.1) {
        const double beat = chart_quarters(G.chart, t);
        for (int k = 0; k < 2; k++) {
            if (!sing_plan.n[k] || !G.show[1][k])
                continue;
            const int j = (int)floor((beat * sing_plan.s[k] + 0.5) / 4);
            if (j != bar[k] && j > 0 && j < sing_plan.n[k] && (hard_at(1, t) && G.show[1][1] ? 1 : 0) == k && sing_plan.at[k][j] != (sing_plan.at[k][j - 1] + 1) % sing_plan.bars[k])
                WANT(t - 0.75, t + 0.8, 1);
            bar[k] = j;
        }
        // and the singer's silences
        double since = 0, till = 0;
        if (vox_end() > 0 && G.show[1][2]) {
            vox_gap(t, &since, &till);
            if (since > 0 && since + till > 3.5 && till < 1e5 && t - since > sung + 0.5) {
                sung = t - since;
                WANT(sung + 0.3, sung + 2.3, -1);
                WANT(sung + since + till - 2.2, sung + since + till - 0.25, 1);
            }
        }
    }
    // the others' silences
    for (int r = 0; r < 4; r++) {
        const Part * p = r == 1 ? NULL : G.band_part[r].part;
        if (r ? !G.show[r][2] : !G.drum_wait)
            continue;
        double over = 0;
        for (int i = 0; p && i < p->note_count; i++) {
            const double a = p->notes[i].time / 1e6;
            if (over == 0)                  // (they come in for the first time)
                WANT(fmax(G.intro_end + 0.4, a - 2.2), a - 0.25, r);
            else if (a - over > (r ? 3.5 : 2.6)) {
                WANT(over + 0.3, fmin(over + 2.3, a - 1), r == 0 ? -1 : r);
                WANT(fmax(over + 1, a - 2.2), a - 0.25, r);
            }
            over = fmax(over, a + p->notes[i].len / 1e6);
        }
    }
#undef WANT
    qsort(w, (size_t)n, sizeof(w[0]), want_order);
    const int was = wtcam_cuts();
    int got = 0;
    for (int i = 0; i < n; i++) {
        const double at = wtcam_want(w[i].t0, w[i].t1, w[i].who);
        got += at >= 0;
#ifndef __vita__
        if (getenv("GHV_SINGLOG"))
            fprintf(stderr, "want %.2f..%.2f %d: %.2f\n", w[i].t0, w[i].t1, w[i].who, at);
#endif
    }
    plat_log("cine: %d changes in the song, %d of them at a cut: %d cuts, %d before", n, got, wtcam_cuts(), was);
done:
    free(w);
}

static void cine_direct(double beat, bool solo)
{
    const double bps = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 2 : 2;     // (the song's beats a second now)
    pic.next = 1e9;
    if (G.wt) {
        // World Tour's own director over the venue's own shots (wtcam.c)
        if (!G.wt_built) {
            G.wt_built = true;
            uint32_t seed = 2166136261u;
            const char * k = G.song ? G.song->name : "";
            for (; *k; k++)
                seed = (seed ^ (uint8_t)*k) * 16777619u;
            const Part * mp = G.part;
            {
                // who's busiest each half second: their notes in the next two (the singer through her lines)
                int n = G.chart->length_ms > 0 ? G.chart->length_ms / 500 + 2 : (int)(G.last_note_end * 2) + 20;
                int8_t * who = n > 0 && n < 100000 ? malloc((size_t)n) : NULL;
                int at[4] = {0, 0, 0, 0};
                for (int k = 0; who && k < n; k++) {
                    double t0 = k * 0.5, t1 = t0 + 2;
                    float sc[4] = {0, 0, 0, 0};
                    for (int r = 0; r < 4; r++) {
                        if (r == 1) {
                            sc[1] = G.band[1] && vox_mouth(t0) >= 0 && vox_singing(t0 + 0.3) ? 8 : 0;
                            continue;
                        }
                        const Part * pp = G.band_part[r].part;
                        if (!pp)
                            continue;
                        while (at[r] < pp->note_count && pp->notes[at[r]].time / 1e6 < t0)
                            at[r]++;
                        int c = 0;
                        for (int i = at[r]; i < pp->note_count && pp->notes[i].time / 1e6 < t1 && c < 64; i++)
                            c++;
                        sc[r] = r == 0 ? c * 0.5f : (float)c;
                    }
                    int best = -1;
                    for (int r = 0; r < 4; r++)
                        if (sc[r] > 0 && (best < 0 || sc[r] > sc[best]))
                            best = r;
                    for (int r = 0; r < 4 && best >= 0; r++)
                        if (r != best && sc[r] * 1.5f > sc[best])
                            best = -1;
                    who[k] = (int8_t)best;
                }
                if (who && G.arcade && G.arc_src) {
                    // Arcade: whose part the chart is on - the camera goes with it, as Stage Tour's does
                    static const int8_t mem[PART_COUNT] = {2, 3, 2, 2, 2, 0, 1};
                    int i = 0;
                    int8_t cur = -1, pending = -1;
                    int pending_n = 0;
                    for (int k = 0; k < n; k++) {
                        double t0 = k * 0.5;
                        while (i < G.part->note_count && G.part->notes[i].time / 1e6 < t0)
                            i++;
                        int8_t seen = cur;
                        if (i < G.part->note_count && G.part->notes[i].time / 1e6 < t0 + 1.0)
                            seen = mem[G.arc_lead[i] % PART_COUNT];
                        if (seen != cur) {
                            if (seen == pending)
                                pending_n++;
                            else
                                pending = seen, pending_n = 1;
                            if (pending_n >= 3)
                                cur = pending;
                        } else {
                            pending = -1;
                            pending_n = 0;
                        }
                        who[k] = cur;
                        if (who[k] >= 0 && !G.band[who[k]])
                            who[k] = 2;
                    }
                }
                wtcam_follow(G.arcade && G.arc_src);
                wtcam_busy(who, who ? n : 0);
                free(who);
            }
            wtcam_song(G.chart, seed, mp ? mp->solos : NULL, mp ? mp->solo_count : 0, G.intro_end, show_over(), G.last_note_end,
                       member_me());
            // a World Tour song: its own cuts
            ls_song_for(G.song);
            const uint32_t * ct;
            const uint8_t * cn;
            int nc = ls_song_cams(&ct, &cn);
            if (nc && !G.arcade)        // (Arcade's own cuts follow its chart round the band, not the song's)
                wtcam_song_own(ct, cn, nc, show_over(), G.last_note_end);
            cuts_for_them(nc && !G.arcade);
        }
        int was = G.wtv_ok ? G.wtv.cut : -1;
        G.wtv_ok = wtcam_view(G.t, &G.wtv);
        if (G.wtv_ok) {
            pic.next = wtcam_next(G.t);
            int look = G.wtv.a.look, lock = G.wtv.a.who;
            int who = look >= 0 ? look : lock >= 0 ? lock : 1;
            if (!G.band[who] || !G.band3d[who])
                who = member_me();
            int now = G.wtv.cut;
            // your solo: the camera on you, close - down the neck at the fret hand, then World Tour's own shot, two
            // bars each (left to the track alone it let the solo go by in the room's wide shots: the user, "where the
            // fuck are the close-ups? ... the solo, the fret close-ups"). (The fret shot right on the hand was tried
            // here: in a solo, the guitar held high, the hand was behind the highway or the body - the neck shot
            // looks along the board at the fingers)
#ifndef __vita__
            bool solo_cams = getenv("GHV_NOSOLOCAM") == NULL;
#else
            const bool solo_cams = true;
#endif
            static int solo_slot = -1, solo_ours = 0;
            int sp = member_me();
            bool solo_on = solo && solo_cams && sp >= 0 && G.band[sp] && G.band3d[sp] &&
                           (sp < 2 || band3d_has_hands(G.band3d[sp]));
            if (solo_on) {
                int slot = (int)floor(beat / 8);
                if (solo_slot < 0)
                    G.cine_solo0 = slot;
                // all of it on the soloist (the track's shots in between went to the drummer and the crowd in the
                // middle of the solo): the fret hand close, then the neck and the player, by turns
                bool ours = true;
                int sshot = sp == 0 ? CS_DRUMS : sp == 1 ? CS_FACE : cine_hands(slot - G.cine_solo0);
                if (cine_def(sshot, sp)->anchor > 2 && sp >= 2 && !band3d_has_hands(G.band3d[sp]))
                    sshot = CS_NECK;
                static int fallback_slot = -1;
                const bool on_hand = sshot == CS_FRET || sshot == CS_PICK;
                if (on_hand && G.cine_shot == sshot && hand_lost(sshot, sp))
                    fallback_slot = slot;
                if (on_hand && fallback_slot == slot) {
                    const int was_on = sshot;
                    sshot = CS_NECK;
                    if (G.cine_shot == was_on) {
                        G.cine_fade = 1;            // (a cut to it)
                        G.cine_t0 = beat;
#ifndef __vita__
                        plat_log("cine: solo fret hand off the neck at %.2f: the neck shot", G.t);
#endif
                    }
                }
                if (slot != solo_slot) {
                    solo_slot = slot;
                    if (ours) {
                        G.cine_fade = 1;
                        G.cine_t0 = beat;
#ifndef __vita__
                        plat_log("cine: solo close-up %d on %d at %.2f", sshot, sp, G.t);
#endif
                    }
                }
                if (ours) {
                    // (all our own shot: the track's lens would take it back to its own framing)
                    pic.next = G.t + ((slot + 1) * 8 - beat) / fmax(bps, 0.1);
                    solo_ours = 1;
                    G.cine_shot = sshot;
                    G.cine_len = 8;
                    G.cine_who = sp;
                    G.cine_real = -1;
                    G.cine_side = sp != 1 ? -1 : 1;
                    if (sp != 1 && !cine_clear(sshot, sp, -1) && cine_clear(sshot, sp, 1))
                        G.cine_side = 1;        // (an amp in the way: from their other side)
                    return;
                }
            } else
                solo_slot = -1;
            if (solo_ours) {
                solo_ours = 0;
                was = -2;               // (off our solo shot: back to the track's, as a cut)
            }
            if (now != was || G.cine_shot < 0) {
                G.cine_fade = 1;
                wt_aim_cut();
                G.cine_t0 = beat;
#ifndef __vita__
                plat_log("cine: %s shot (note %d) on %d at %.2f, %.0f degrees%s", G.wtv.own ? "our own" : "World Tour", G.wtv.note, who, G.t, G.wtv.a.hfov,
                         look >= 0 ? "" : " (placed)");
#endif
            }
            // The track's drummer and guitar shots are re-framed by our own close shots; everything else keeps the
            // track's own camera. The cutoffs come from the shipped .cam2 files, not from guesswork: its drummer
            // close-ups are 44-59 degrees (the old <=32 rule never matched one, so the drummer's new framing never
            // ran), its guitarist/bassist ones 16-39 (goth's are 27 and 39, so <=24 matched none there either).
            // The 70-80 degree shots are the whole stage from behind the kit: those stay as World Tour filmed them.
            float fov = G.wtv.a.hfov;
            int on = look >= 0 ? look : lock;    // who the shot frames (-1: placed in the world)
            int shot = CS_MEDIUM;
            // (World Tour's own close shots, framed on the member's bones as its footage has them: ours replaced them
            // with a fretboard filling the screen or the kit's back. GHV_OURCLOSE brings ours back)
            bool wt_own = true;
#ifndef __vita__
            wt_own = getenv("GHV_OURCLOSE") == NULL;
#endif
            // (the user, 12-05: "why you remove the close ups on the neck": World Tour's tight guitar shots are of the
            // hands on the neck, so those stay ours; the drummer and the wider guitar shots World Tour's own)
            // a lens inside the one it's on (the drummer's own shots, made for World Tour's drummer where ours leans
            // over his kit: "camera still sometimes go inside the drummer's head" - the user): our close-up of them
            bool inside = false, behind = false;
            if (on >= 0) {
                float mk[3];
                if (on == 0)
                    cine_mark(on, mk);      // (the drummer sits at his kit)
                else {
                    member_now(on, mk);     // (the others where they are now: a moment walked the bassist into a lens)
                    mk[1] -= 1.2f;
                }
                float dx = mk[0] - G.wtv.a.eye[0], dz = mk[2] - G.wtv.a.eye[2], near = on == 0 ? 1.6f : 1.1f;  // (its drummer shots: 0.74-1.10 m off our kit, at the waist; New York's note 33 at 1.46 m filmed from among the drums, the drummer hidden behind them)
                inside = dx * dx + dz * dz < near * near && G.wtv.a.eye[1] < mk[1] + 2.0f;
                // and a close shot that sees a standing member from behind (made for World Tour's own, who faces
                // another way on that stage: the bassist's back and skirt filled the picture). The drummer's from
                // behind the kit are World Tour's own on purpose
                if (on >= 1 && !inside && G.live_t[on] > G.t - 2) {
                    float y = G.live_yaw[on], l = sqrtf(dx * dx + dz * dz);
                    // (close by the lens, or by its zoom: castle's guitarist from behind her shoulder, from 6 m)
                    const float tall = 1.8f * SCREEN_W / (2 * (l > 0.1f ? l : 0.1f) * tanf(fmaxf(G.wtv.a.hfov, 2) * 0.5f * 3.14159265f / 180));
                    // (a singer's profile is a good shot; whoever plays a guitar has it hidden from there)
                    if (l > 1e-3f && (l < 5 || tall > 330) && (-dx * sinf(y) - dz * cosf(y)) / l < (on >= 2 ? 0.2f : -0.05f))
                        behind = true;
                }
#ifndef __vita__
                if (getenv("GHV_CAMLOG") && now != was) {
                    float y = G.live_yaw[on], l = sqrtf(dx * dx + dz * dz) + 1e-6f;
                    plat_log("cine: note %d on %d: lens %.2f m from them, %.2f m up; facing dots %.2f %.2f", G.wtv.note, on,
                             sqrtf(dx * dx + dz * dz), G.wtv.a.eye[1] - mk[1], (-dx * sinf(y) - dz * cosf(y)) / l,
                             (-dx * sinf(y) + dz * cosf(y)) / l);
                }
#endif
            }
            // whichever of ours takes its place stays till the next cut: worked out again every frame, one on the edge of
            // seeing them from behind went to and fro between the two shots
            static int tight;
            static double back_t;           // (since when they've had their back to it: a turn of the head of the beat isn't)
            if (now != was)
                held = -1, G.cine_ours = false, kit_pick = -1, held_side = 0;
            if (!behind)
                back_t = 1e9;
            else if (now == was) {
                back_t = back_t > G.t ? G.t : back_t;
                behind = G.t - back_t > 0.8;
            }
            // (not with its own cut about to come: one of ours before it was there for a thirtieth of a second)
            if (now == was && pic.next - G.t < 0.9)
                behind = inside = false;
            if (held >= 0) {
                if (hand_lost(held, held_who)) {
                    held = CS_PLAY, held_side = 0;      // (both hands and the face: a cut to it)
                    G.cine_fade = 1;
                    G.cine_t0 = beat;
                }
                shot = held;
                who = held_who;
            } else if (behind) {
                // turned away (a moment turned them to the drummer, or to where World Tour's camera stood in its own
                // song): them from in front, if there's room to stand there, else another of the band who faces us
                const float f = remainderf(G.live_yaw[on], 6.2831853f);
                who = on;
                if (fabsf(f) > 1.9f || !cine_open_at(on, f < -1.4f ? -1.4f : f > 1.4f ? 1.4f : f)) {
                    who = on == 1 ? 2 : 1;
                    if (!G.band[who] || !G.band3d[who])
                        who = on == 2 ? 3 : 2;
                }
                shot = who == 1 ? CS_FACE : CS_NECK;
#ifndef __vita__
                if (now != was)
                    plat_log("cine: World Tour's shot (note %d) sees %d from behind: our close-up of %d", G.wtv.note, on, who);
#endif
            } else if (inside) {
                shot = on == 0 ? CS_DRUMS : on == 1 ? CS_FACE : CS_NECK;
#ifndef __vita__
                if (now != was)
                    plat_log("cine: World Tour's shot (note %d) has its lens inside %d: our close-up", G.wtv.note, on);
#endif
            } else if (on >= 2 && fov >= 5 && fov <= 30 && G.band3d[on] && band3d_has_hands(G.band3d[on]))
                // (only where the fret hand is tracked: else it aimed at the chest - the bassist's torso at point blank,
                // her bass off the picture.) By turns, the hands at work and the player with the whole guitar
                shot = cine_hands(tight++);
            else if (wt_own && on >= 0)
                ;
            else if (on == 0 && fov >= 5 && fov <= 60)
                shot = CS_DRUMS;
            else if (on >= 2 && fov >= 5 && fov <= 47)
                shot = tight++ & 1 ? CS_NECK : CS_PLAY;     // the wider ones: the hand and the chest together
            else if (on < 0 && !wt_placed_sees_band()) {
                // a shot placed in the world with none of the band in it (scifi's guitar-solo camera looks across the
                // back of the stage, where World Tour's soloist walks and ours doesn't): a close-up of the player
                // instead of an empty room
                int p = member_me();
                if (p == 1 || !G.band[p] || !G.band3d[p])
                    p = G.band[2] && G.band3d[2] ? 2 : G.band[3] && G.band3d[3] ? 3 : 0;
                who = p;
                shot = p == 0 ? CS_DRUMS : CS_NECK;
#ifndef __vita__
                if (G.cine_shot != shot || G.cine_who != who)
                    plat_log("cine: nobody in World Tour's shot (note %d): a close-up of %d", G.wtv.note, who);
#endif
            }
            if (shot != CS_MEDIUM && held < 0) {
                cine_turned(&shot, &who);
                held = shot, held_who = who;
                if (now == was) {
                    // (in the middle of World Tour's shot: they turned, or walked into its lens. A cut, straight onto them)
                    G.cine_fade = 1;
                    G.cine_t0 = beat;
#ifndef __vita__
                    if (getenv("GHV_CAMLOG"))
                        plat_log("cine: in the middle of note %d at %.2f: to our shot %d of %d", G.wtv.note, G.t, shot, who);
#endif
                }
            }
            G.cine_shot = shot;
            if (shot != CS_MEDIUM)
                G.cine_len = 8;          // (the procedural close-ups ease over a few beats of their own)
            G.cine_who = who;
            G.cine_real = -1;
            G.cine_side = who != 1 ? -1 : 1;
            if (who != 1 && shot != CS_MEDIUM && !cine_clear(shot, who, -1) && cine_clear(shot, who, 1))
                G.cine_side = 1;        // (an amp in the way: from their other side)
            if (held_side != 0)
                G.cine_side = held_side;
            wt_frame();
            (void)solo;
            return;
        }
    }
    bool any = false;
    for (int r = 0; r < 4; r++)
        any = any || (G.band[r] && G.band3d[r]);
    if (!any || cfg.stage_only || cfg.still_camera || !G.marks || cfg.backdrop || cfg.band_pictures) {       // (on cards: the picture's own shots, stage_direct)
        // the whole stage (Venue camera "Wide shot only" too: no cuts at all). A venue in 3D: one of its own wide
        // shots, held all song (World Tour never shows a picture of a venue); else the stage's picture
        int keep = G.cine_real >= 0 && G.cine_real < G.nreal && G.real[G.cine_real].hfov > 45 ? G.cine_real : -1;
        for (int i = 0; keep < 0 && G.venue3d && !cfg.backdrop && i < G.nreal; i++)   // (the cover art or dark: theirs)
            if (G.real[i].hfov > 45 && G.real[i].fwd[2] < 0.35f)
                keep = i;
        if (keep >= 0) {
            if (G.cine_real != keep) {
                G.cine_real = keep;
                G.cine_shot = CS_MEDIUM;
                G.cine_who = G.real[keep].lookat >= 0 && G.real[keep].lookat < 4 ? G.real[keep].lookat : 1;
                G.cine_t0 = beat;
            }
            return;
        }
        G.cine_shot = -1;
        G.cine_real = -1;
        return;
    }
    // a shot holds two bars, or one where two would be longer than about four and a half seconds
    int per = bps > 0.1 && 8 / bps > 4.5 ? 4 : 8;
    int me = member_me(), slot = (int)floor(beat / per);
    bool over = G.t > show_over() + (G.end_at > 0 ? 0.4 : 0) && G.last_note_end > 0;
    if (G.t < G.intro_end || G.t <= 0)
        pic.next = fmax(G.intro_end, 0);
    else if (!over)
        pic.next = G.t + ((slot + 1) * per - beat + ((slot + 1) * per - G.cine_t0 >= per * 0.5 ? 0 : per)) / fmax(bps, 0.1);
    int shot = G.cine_shot, who = G.cine_who;
    bool cut = false;
    static bool was_sp, was_solo;
    static int was_star = -1;
    int star = -1;
    // on a disc venue's own wide shot: that already is the whole stage (the band in a line or the stage's picture
    // asked for again would cut to another one every frame)
    bool on_wide = G.cine_real >= 0 && G.cine_real < G.nreal && G.real[G.cine_real].hfov > 45;
    if (G.t < G.intro_end || G.t <= 0) {
        shot = CS_LINE;
        who = 1;
        cut = G.cine_shot != CS_LINE && !on_wide;
        slot = G.cine_slot;
    } else if (over) {
        shot = -1;
        // (a disc venue's own wide shot already is the whole stage)
        cut = G.cine_shot != -1 && !on_wide;
        slot = G.cine_slot;
    } else if (G.sp_active && !was_sp) {
        shot = CS_HERO;
        who = me;
        cut = true;
    } else if (solo && !was_solo) {
        shot = me == 0 ? CS_DRUMS : me == 1 ? CS_FACE : cine_hands(slot);
        who = me;
        cut = true;
    } else if (!solo && (star = cine_star()) >= 0 && star != was_star && beat - G.cine_t0 >= 2) {
        // someone else's moment: straight to them, the shot that shows what they're doing
        who = star;
        shot = star == 0 ? CS_DRUMS : star == 1 ? CS_FACE : cine_hands(slot);
        cut = true;
    } else if (slot != G.cine_slot && beat - G.cine_t0 >= per * 0.5) {     // not straight after a cut Star Power made
        cut = true;
        int other = me == 2 ? 3 : 2;            // the other guitar
        if (solo) {
            static const int mine[4] = {CS_FRET, CS_PLAY, CS_PICK, CS_HERO};
            shot = mine[slot & 3];
            who = me;
        } else if ((star = cine_star()) >= 0) {
            // their moment goes on: they keep the camera, the shots changing
            static const int theirs[4] = {CS_FRET, CS_PLAY, CS_PICK, CS_HERO};
            who = star;
            shot = star == 0 ? ((slot & 1) ? CS_DRUMS : -1) : star == 1 ? ((slot & 1) ? CS_FACE : CS_MEDIUM) : theirs[slot & 3];
        } else {
            // a round of twelve shots; the big sections lean on the low and the wide ones
            static const int8_t round_shot[12] = {-1, CS_PLAY, CS_FACE, CS_FRET, CS_DRUMS, CS_WAIST, CS_LINE, CS_PICK,
                                                  CS_DRUMS, CS_FRET, CS_FACE, CS_HERO};
            static const int8_t round_who[12] = {0, 4, 1, 5, 0, 4, 1, 4, 0, 4, 1, 5};   // 4: you, 5: the other guitar
            static int turn;
            int k = turn++ % 12;                // the round in order: everybody gets their shot
            shot = round_shot[k];
            who = round_who[k] == 4 ? me : round_who[k] == 5 ? other : round_who[k];
            // every other cut to whoever's busiest now (the singer through a line, the bass through a run while the
            // guitar rests, the drummer through a fill), in the shot that shows what they're doing
            int busy = (k & 1) ? cine_busiest() : -1;
#ifndef __vita__
            if (getenv("GHV_NOCAMBUSY"))
                busy = -1;                      // tests: the round alone
#endif
            if (busy >= 0 && shot != -1 && shot != CS_LINE) {
                who = busy;
                shot = busy == 0 ? CS_DRUMS : busy == 1 ? ((k & 2) ? CS_FACE : CS_MEDIUM) : cine_hands(k / 2);
            }
            if (G.big_section && shot == CS_MEDIUM)
                shot = CS_HERO;
            // the singer's face only while there's something to sing; else whoever's playing
            if (who == 1 && !G.band_part[1].on && shot != CS_LINE) {
                who = G.band_part[other].on ? other : me;
                shot = CS_WAIST;
            }
            // nor a guitar or the drums sitting out a part while others play
            if (who >= 0 && who != 1 && shot >= 0 && shot != CS_LINE && !G.band_part[who].on) {
                int alt[3] = {me, other, 0};
                for (int k = 0; k < 3; k++)
                    if (G.band_part[alt[k]].on && G.band[alt[k]]) {
                        who = alt[k];
                        shot = alt[k] == 0 ? CS_DRUMS : CS_WAIST;
                        break;
                    }
            }
        }
    }
    was_sp = G.sp_active;
    was_solo = solo;
    was_star = cine_star();
    if (!cut && G.cine_shot >= 0 && hand_lost(G.cine_shot, G.cine_who))
        shot = CS_PLAY, who = G.cine_who, cut = true;
    if (!cut)
        return;
#ifndef __vita__
    int64_t chose0 = plat_now_us();
#endif
    if (shot >= 0 && shot != CS_LINE) {
        // nobody there to cut to: you, or the stage
        if (!G.band[who] || !G.band3d[who])
            who = me;
        if (!G.band[who] || !G.band3d[who])
            shot = -1;
        cine_turned(&shot, &who);
        // each to the shots that suit them
        if (who == 0)
            shot = shot < 0 ? -1 : CS_DRUMS;
        else if (shot == CS_DRUMS)
            shot = CS_MEDIUM;
        if (who == 1 && (shot == CS_NECK || shot == CS_WAIST || shot == CS_FRET || shot == CS_PICK || shot == CS_PLAY))
            shot = CS_MEDIUM;
    }
    if (shot == G.cine_shot && who == G.cine_who && shot >= 0 && slot != G.cine_slot && !solo)
        shot = shot == CS_MEDIUM ? CS_WAIST : CS_MEDIUM;        // never the same shot twice running
    G.cine_slot = slot;
    // (the drummer from the side he looks to, his hi-hat's: from the other, some had their hair and horns to the lens)
    // (the singer on the screen's right: on the left the rock meter and the highway's edge covered her from the chest
    // down)
    float side = who == 1 ? 1 : -1;     // (the guitars: cine_axe)
    int real = -1;
    // the venue's own shots of them, when it has them (imported from the disc): a close one for the close shots, a
    // wider one for the low and the waist shots, in turn. The fret hand and the drummer's face are our own shots:
    // the venue's close cameras frame the body, and some of the drum cameras stand inside the kit
    if (real < 0 && shot >= 0 && shot != CS_LINE && shot != CS_FRET && shot != CS_PICK && shot != CS_PLAY && shot != CS_DRUMS && G.nreal) {
        static int turn[4];
        bool wide = shot == CS_HERO || shot == CS_WAIST;
        for (int pass = 0; pass < 2 && real < 0; pass++) {
            int n = 0, pick[64];
            for (int i = 0; i < G.nreal; i++)
                if (G.real[i].who == who && G.real[i].lookat >= 0 &&     // (a shot that frames nobody: World Tour's own moments)
                    (pass || ((wide ? G.real[i].hfov > 28 && G.real[i].hfov <= 60 : G.real[i].hfov <= 28) &&
                              G.real[i].fwd[2] < 0.35f)))   // (from behind them, out at the crowd World Tour has there)
                    pick[n++] = i;
            if (n)
                real = pick[turn[who & 3]++ % n];
        }
        if (real >= 0 && G.real[real].lookat >= 0 && G.band[G.real[real].lookat] && G.band3d[G.real[real].lookat])
            who = G.real[real].lookat;
    }
    if (shot >= 0 && G.venue3d && real < 0) {
        // the venue's really there: a camera with an amp or a wall between it and them tries the other side, then a
        // plainer shot, then gives the cut to the whole stage
        static const int8_t plainer[4] = {CS_MEDIUM, CS_WAIST, CS_FACE, CS_HERO};
        int tries = 0, first = shot;
        while (tries < 10 && !cine_clear(shot, who, side)) {
            tries++;
            if (tries & 1)
                side = -side;
            else if (first == CS_LINE || first == CS_DRUMS || who == 0) {
                shot = -1;
                break;
            } else
                shot = plainer[(tries / 2 - 1) & 3];
            if (who == 1 && (shot == CS_WAIST))
                shot = CS_MEDIUM;
        }
        if (tries >= 10)
            shot = -1;
    }
    // a venue from the disc has no picture of itself worth the name: the whole stage is its own wide shots instead
    // (World Tour never shows a still), round them in turn
    if (shot < 0 && G.nreal && G.venue3d) {
        static int wide_turn;
        int n = 0, pick[64];
        for (int i = 0; i < G.nreal; i++) {
            int l = G.real[i].lookat;
            if (l >= 0 && l < 4 && G.real[i].hfov > 45 && G.real[i].fwd[2] < 0.35f && G.band[l] && G.band3d[l])
                pick[n++] = i;
        }
        if (n) {
            real = pick[wide_turn++ % n];
            who = G.real[real].lookat;
            shot = CS_MEDIUM;
        }
    }
    if (shot < 0 && plat_below() > 0) {
        // held upright the stage's picture shows only its middle: the guitars stood off its sides. The band's own
        // shots instead, the whole band when it would have been the stage
        shot = CS_LINE;
        who = 1;
    }
    if (shot < 0 || shot == CS_LINE)
        real = -1;
    if (shot != G.cine_shot || who != G.cine_who || real != G.cine_real) {
        G.cine_real = real;
        G.cine_shot = shot;
        G.cine_who = who;
        G.cine_t0 = beat;
        G.cine_len = per;
        G.cine_side = side;
        kit_pick = -1, G.cine_ours = false;
        G.cine_fade = 1;
#ifndef __vita__
        plat_log("cine: shot %d on %d at %.2f (%.1f ms choosing)%s", shot, who, G.t, (plat_now_us() - chose0) / 1000.0,
                 real >= 0 ? " (the venue's own)" : "");
        if (real >= 0 && getenv("GHV_CAMLOG"))
            plat_log("cine: real %d: locked to %d, looks at %d (%s) at %.2f %.2f, eye %.2f %.2f %.2f, %.0f degrees", real,
                     G.real[real].who, G.real[real].lookat, G.real[real].anchor ? "chest" : "head", G.real[real].sox,
                     G.real[real].soy, G.real[real].eye[0], G.real[real].eye[1], G.real[real].eye[2], G.real[real].hfov);
#endif
    }
}

// a close shot's camera now: the shot's two ends eased between, a hand-held drift on top
typedef struct {
    float ppm, yaw, pitch, dist, cx, cy, roll;
} CineCam;

// the point a real shot looks through at the one it's on: along its own line of sight, as deep as their chest
static void real_target(float at[3], float * depth)
{
    const DiscCam * rc = &G.real[G.cine_real];
    float m[3];
    cine_mark(G.cine_who, m);
    m[1] += G.cine_who == 0 ? 1.0f : 1.3f;
    float d = 0;
    for (int c = 0; c < 3; c++)
        d += (m[c] - rc->eye[c]) * rc->fwd[c];
    d = d < 0.6f ? 0.6f : d;
    for (int c = 0; c < 3; c++)
        at[c] = rc->eye[c] + rc->fwd[c] * d;
    if (depth)
        *depth = d;
}

static CineCam wt_cam;                 // World Tour's shot this frame (wt_frame)

static CineCam cine_cam_raw(double beat)
{
    // the venue's own camera track is the show, but the drummer and the fret hand are framed by our own shots: the
    // track's drum close-ups can stand inside the kit, and its guitarist shots frame the body, not the hand
    if (wt_track_cam())
        return wt_cam;
    if (G.cine_real >= 0 && G.cine_real < G.nreal) {
        // the venue's own camera, exactly: its eye, its line of sight and its lens (the picture centred on that line)
        const DiscCam * rc = &G.real[G.cine_real];
        float at[3], d, t = (float)G.t, rad = 3.14159265f / 180, f[3], sx = 0, sy = 0;
        if (rc->lookat >= 0) {
            // as World Tour does it: from the shot's own eye, turned so their live head or chest lands where the
            // shot puts it on the screen
            cine_target(at);
            d = 0;
            for (int k = 0; k < 3; k++) {
                f[k] = at[k] - rc->eye[k];
                d += f[k] * f[k];
            }
            d = sqrtf(d);
            float fl = d < 1e-4f ? 1e-4f : d;
            for (int k = 0; k < 3; k++)
                f[k] /= fl;
            d = d < 0.9f ? 0.9f : d;     // (never inside a head: the drummer's shots stood the lens in his face)
            sx = rc->sox, sy = rc->soy;
            // the highway's far end is about 42% down: the venue's camera sometimes puts a chest or waist lower, and
            // the gems cover it. The low full-body and the whole-stage shots are the exceptions (the board is expected)
            if (G.cine_shot >= 0 && G.cine_shot != CS_LINE && G.cine_shot != CS_HERO && sy > -0.25f)
                sy = -0.25f;
        } else {
            real_target(at, &d);
            memcpy(f, rc->fwd, sizeof(f));
        }
        CineCam c = {0};                // (roll 0: left unset it was whatever the stack held - level on the PC, the
                                        // picture turned on its side or upside down in the browser)
        float fl = f[1] < -1 ? -1 : f[1] > 1 ? 1 : f[1];
        c.yaw = atan2f(-f[0], -f[2]) + sinf(t * 0.61f) * 0.006f;
        c.pitch = asinf(-fl) + sinf(t * 0.47f + 1) * 0.004f;
        c.dist = d;
        c.ppm = SCREEN_W / (2 * d * tanf(rc->hfov * 0.5f * rad));
        float kick = cfg.flashes < 2 ? G.kick : 0;
        c.cx = SCREEN_W * 0.5f * (1 + sx) + sinf(t * 61) * 4 * kick;
        c.cy = SCREEN_H * 0.5f * (1 + sy) + sinf(t * 47 + 2) * 3 * kick;
        (void)beat;
        return c;
    }
    const CineShot * cs = cine_def(G.cine_shot, G.cine_who);
    float u = G.cine_len > 0 ? (float)((beat - G.cine_t0) / G.cine_len) : 1;        // (a shot nobody gave a length: 0 / 0, and a lens nowhere)
    u = u < 0 ? 0 : u > 1 ? 1 : u;
    u = u * (2 - u);                    // the move slows into its end
    float side = G.cine_side;
    float t = (float)G.t, rad = 3.14159265f / 180;
    CineCam c = {0};                    // (roll 0, as above)
    // the singer's face shot a little wider: arms up and the head thrown about, the tight one lost the head
    float widen = G.cine_who == 1 && G.cine_shot == CS_FACE ? 1.3f : 1;
    c.ppm = SCREEN_H / ((cs->vis0 + (cs->vis1 - cs->vis0) * u) * widen) * (1 + 0.012f * G.band_loud);
#ifndef __vita__
    if (getenv("GHV_VIS"))             // tests: this many metres fill the screen's height (a look at the hands)
        c.ppm = SCREEN_H / (float)atof(getenv("GHV_VIS"));
#endif
    c.yaw = -side * (cs->yaw0 + (cs->yaw1 - cs->yaw0) * u) * rad + sinf(t * 0.61f) * 0.012f + (G.venue3d && G.cine_shot != CS_LINE ? G.cine_face : 0);
    c.pitch = (cs->pitch0 + (cs->pitch1 - cs->pitch0) * u) * rad + sinf(t * 0.47f + 1) * 0.008f;
    c.dist = cs->dist;
#ifndef __vita__
    if (getenv("GHV_CAMYAW"))          // tests: the camera this far round them (degrees)
        c.yaw = (float)atof(getenv("GHV_CAMYAW")) * rad;
#endif
    float sx = G.cine_shot == CS_LINE || G.cine_shot == CS_FACE || G.cine_who >= 2 ? cs->sx
               : side > 0 ? 1 - cs->sx : cs->sx;
    if (G.cine_shot == CS_FACE)
        sx = side > 0 ? 0.74f : 0.26f;  // beside the board: over its top they were a head behind it, the body hidden

    if (plat_below() > 0) {
        // held upright only the picture's middle is on the screen: everyone framed in it, the whole band pulled back
        // till it fits across
        // (a guitarist a little to the right: the rock meter's over the left corner, on their face)
        sx = G.cine_who >= 2 && G.cine_shot != CS_LINE && cs->anchor < 3 ? 0.58f : 0.5f;
        if (G.cine_shot == CS_LINE || (G.cine_who >= 2 && cs->anchor < 3))
            c.ppm /= 1.35f;             // (a guitarist's face with the guitar, too)
    }
    float kick = cfg.flashes < 2 ? G.kick : 0;
    c.cx = SCREEN_W * sx + sinf(t * 0.83f) * 3 + sinf(t * 61) * 7 * kick;
    float sy = G.cine_who == 1 && cs->anchor == 1 ? 0.36f : G.cine_who == 1 && G.cine_shot == CS_FACE ? 0.36f : cs->sy;      // (the singer's: the head a third down)
    c.cy = SCREEN_H * sy + sinf(t * 0.71f + 2) * 2 + sinf(t * 47 + 2) * 5 * kick;
    return c;
}

// Each shot framed as an operator would through this game's own window: the highway up the middle to two fifths of the
// way down, the clock in the corner. World Tour's shots were made for its own picture: here a guitarist's close shot was
// a chest and two hands with no head, a singer's face sat half off the picture's edge behind the clock, and in the wide
// ones the band stood behind the highway's far end, or the size of ants. The least that puts it right: the picture shifted
// (the lens's own shift: nothing bends), pulled back, or drawn in. Whether it's of one of them or of the stage is settled
// at the cut, and so is the place; within the shot it's held, and only goes after them, slowly, when they've left it.
// (The shot of the hands at work is of the hands: cine_axe has them in the clear)
static void cine_frame(CineCam * c, double key)
{
    const bool upright = plat_below() > 0;
    if (G.fr.off || !G.venue3d || duo.on || (!upright && G.cine_shot >= 0 && cine_def(G.cine_shot, G.cine_who)->anchor > 2))
        return;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOFRAME") != NULL;        // tests: the shots as they come
    if (off)
        return;
#endif
    if (G.fr.key != key || G.fr.t != G.t) {
        const bool cut = G.fr.key != key || G.t < G.fr.t || G.t - G.fr.t > 0.5;
        const float board = G.vocal ? SCREEN_H : 232;           // (where the highway's far end begins; a singer's has none)
        const float top = upright ? PORTRAIT_BAR + (G.vocal ? 26 : 8) : strip_on() ? 96 : 40, right = cfg.hud_style == 1 ? 700 : SCREEN_W - 120;
        float at[3];
        cine_target(at);
        const Band3DDraw cam = {.cx = c->cx, .cy = c->cy, .ppm = c->ppm, .cam_yaw = c->yaw, .cam_pitch = c->pitch, .cam_dist = c->dist, .cam_roll = c->roll};
        // everybody's head, its top, and hips in the picture
        struct { bool on; float x, y, ty, hx, hy, ppm; } p[4];
        const bool ours = !wt_track_cam() && !(G.cine_real >= 0 && G.cine_real < G.nreal);     // (our own close shots are of cine_who)
        const int look = ours ? -1 : G.cine_real >= 0 && G.cine_real < G.nreal ? G.real[G.cine_real].lookat : G.wtv.a.look;
        int big = -1;
        for (int r = 0; r < 4; r++) {
            p[r].on = false;
            if (!G.band[r] || !G.band3d[r] || G.live_t[r] < G.t - 1.5 || G.live_t[r] > G.t + 0.5)
                continue;
            float h[3], t[3], b[3], q;
            for (int k = 0; k < 3; k++)
                h[k] = t[k] = G.live_ends[r][0][k] - at[k], b[k] = G.live_ends[r][1][k] - at[k];
            // (in the air, or about to be: room for the head at the top of it. A jump's best moment was a pair of legs)
            const bool leap = G.leaping[r] && disc_perf_busy(G.leaping[r], G.t - 0.1, G.t + 0.75);
            t[1] += 0.17f + (leap ? 0.42f : 0);
            float tx;
            if (!band3d_screen(&cam, h, &p[r].x, &p[r].y, &p[r].ppm) || !band3d_screen(&cam, t, &tx, &p[r].ty, &q) ||
                !band3d_screen(&cam, b, &p[r].hx, &p[r].hy, &q) || p[r].ppm > 6000)
                continue;
            p[r].on = true;
            // (who it's of: whoever's biggest with their middle in the picture)
            float mx = (p[r].x + p[r].hx) * 0.5f, size = p[r].hy - p[r].ty;
            // (in the middle of a shot it takes more to turn it from the stage to one of them)
            if (size > (cut || G.fr.on >= 0 ? 150 : 270) && mx > -60 && mx < SCREEN_W + 60 && p[r].hy > 0 && p[r].ty < SCREEN_H * 0.8f &&
                (big < 0 || size * (r == G.cine_who ? 1.6f : 1) > (p[big].hy - p[big].ty) * (big == G.cine_who ? 1.6f : 1)))
                big = r;
        }
        if (ours && G.cine_shot != CS_LINE)
            big = G.cine_who >= 0 && G.cine_who < 4 && p[G.cine_who].on ? G.cine_who : -1;
        else if (look >= 0 && look < 4 && p[look].on && p[look].hy - p[look].ty > 105)
            big = look;                 // (whoever the shot's locked on, past the one in front of the lens)
        else if (!cut && G.fr.on >= 0 && p[G.fr.on].on && p[G.fr.on].hy - p[G.fr.on].ty > 105)
            big = G.fr.on;
        if (cut || big >= 0 || G.fr.on < 0 || !p[G.fr.on].on)
            G.fr.on = (int8_t)big;
        float dx = 0, dy = 0, s = 1;
        if (big >= 0) {
            // one of them, close: the head in the picture, clear of the clock and the board
            // (what has to be in it: whoever plays a guitar down to the hips, the hands and the guitar; a singer's face)
            const float face = 0.13f * p[big].ppm, span = big >= 2 ? p[big].hy - p[big].ty : 0.45f * p[big].ppm;
            const float need = top - p[big].ty;
            if (need > (!cut && G.fr.s < 0.97f ? 15 : 60) && span > 1) {
                // a body without its head: far enough back for the head, the hands and the guitar at once above the board
                s = (board + 60 - top) / span;
                s = s > 1 ? 1 : s < 0.5f ? 0.5f : s;
            }
            float ty = c->cy + (p[big].ty - c->cy) * s, fx = c->cx + (p[big].x - c->cx) * s, fy = c->cy + (p[big].y - c->cy) * s;
            if (upright) {
                // held upright only the picture's middle is in sight: whoever it's of goes there, more by the head the closer they are. (World Tour's shots leave them at a side of a wide
                // picture: a singer was half a face at the edge of a wall)
                const float mx = p[big].x * 0.6f + p[big].hx * 0.4f, near = clamp01((span - 200) / 300), hx = mx + (p[big].x - mx) * near;
                dx = SCREEN_W / 2 - (c->cx + (hx - c->cx) * s);
                if (ty < top)
                    dy = top - ty;
                else if (G.vocal && ty > 250)
                    dy = 250 - ty;
            } else if (ty < top)
                dy = top - ty;
            else if (fy + face * s > board + 20 && fx > 330 && fx < 630)
                dy = -fminf(fy + face * s - board - 20, ty - top);      // (a face behind the notes: up, as far as there's room)
            const float side = fminf(face * s, 90) + 12, hi = fy + dy - face * s < 124 ? right : SCREEN_W - 60;
            if (upright)
                ;                       // (done above)
            else if (fy + dy > board + 20 && fx > 330 && fx < 630)
                dx = fx < 480 ? 330 - side * 0.5f - fx : 630 + side * 0.5f - fx;        // (no room left over it: beside the board)
            else if (fx > hi - side)
                dx = hi - side - fx;
            else if (fx < 60 + side)
                dx = 60 + side - fx;
        } else {
            // the stage: whoever stands in the middle above the board's far end, nobody smaller than can be seen
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, low = -1e9f;
            int n = 0;
            for (int r = 0; r < 4; r++) {
                if (!p[r].on || p[r].x < -40 || p[r].x > SCREEN_W + 40 || p[r].y < -200 || p[r].y > SCREEN_H)
                    continue;
                n++;
                x0 = fminf(x0, p[r].x), x1 = fmaxf(x1, p[r].x), y0 = fminf(y0, p[r].ty);
                if (p[r].hx > 350 && p[r].hx < 610)
                    low = fmaxf(low, p[r].hy);
            }
            if (upright && n) {
                // (all of them across what's in sight, or as many as go at half the size)
                const float mx = (x0 + x1) * 0.5f;
                s = fmaxf(0.55f, fminf(1.5f, 330 / fmaxf(x1 - x0, 1)));
                dx = SCREEN_W / 2 - (c->cx + (mx - c->cx) * s);
                const float ty = c->cy + (y0 - c->cy) * s;
                if (ty < top)
                    dy = top - ty;
                else if (low > 0 && c->cy + (low - c->cy) * s > board - 14)
                    dy = -fminf(c->cy + (low - c->cy) * s - (board - 14), ty - top);
            } else if (n >= 2) {
                float mx = (x0 + x1) * 0.5f, wide = x1 - x0;
                if (wide < 300 && wide > 1) {
                    s = fminf(300 / wide, 1.8f);
                    dx = (1 - s) * (mx - c->cx), dy = (1 - s) * (y0 - c->cy);   // (drawn in about themselves)
                    low = y0 + (low - y0) * s;
                }
                if (low > board - 14)
                    dy -= fminf(low - (board - 14), fmaxf(y0 - top, 0));
            }
        }
        const float far_ = upright ? 520 : 330;
        dx = dx < -far_ ? -far_ : dx > far_ ? far_ : dx;
        dy = dy < -170 ? -170 : dy > 260 ? 260 : dy;
        if (cut)
            G.fr.dx = dx, G.fr.dy = dy, G.fr.s = s, G.fr.go = false;
        else {
            // (held: a head thrown about to the beat isn't followed)
            float off_by = fmaxf(fmaxf(fabsf(dx - G.fr.dx), fabsf(dy - G.fr.dy)) / 40, fabsf(s / G.fr.s - 1) / 0.12f);
            G.fr.go = off_by > (G.fr.go ? 0.25f : 1);
            if (G.fr.go) {
                // (a head that's gone out of the picture is gone after quicker)
                float k = 1 - powf(big >= 0 && p[big].ty < -10 ? 0.88f : 0.975f, G.fstep);
                G.fr.dx += (dx - G.fr.dx) * k, G.fr.dy += (dy - G.fr.dy) * k, G.fr.s += (s - G.fr.s) * k;
            }
        }
        // (nobody drawn yet, a song's first frame: the next one is the cut)
        G.fr.key = p[0].on || p[1].on || p[2].on || p[3].on || !cut ? key : -1, G.fr.t = G.t;
#ifndef __vita__
        static int log = -1;
        if (log < 0)
            log = getenv("GHV_FRAMINGLOG") != NULL;
        if (log)
{
            // (where that leaves them: the head of whoever it's of, its size, and how much they face the lens; or how many
            // are in the stage's picture)
            float hx = 0, hy = 0, ty = 0, front = 1;
            int seen = 0;
            for (int r = 0; r < 4; r++) {
                float x = c->cx + G.fr.dx + (p[r].x - c->cx) * G.fr.s, y = c->cy + G.fr.dy + (p[r].y - c->cy) * G.fr.s;
                seen += p[r].on && x > 0 && x < SCREEN_W && y > 0 && y < SCREEN_H && !(y > board && x > 330 && x < 630);
                if (r == big)
                    hx = x, hy = y, ty = c->cy + G.fr.dy + (p[r].ty - c->cy) * G.fr.s, front = cosf(c->yaw - G.live_yaw[r]);
            }
            fprintf(stderr, "framing t%.2f shot %d who %d big %d%s: %.0f %.0f x%.2f, at %.0f %.0f x%.2f; note %d head %.0f %.0f top %.0f front %.2f seen %d\n",
                    G.t, G.cine_shot, G.cine_who, big, cut ? " cut" : G.fr.go ? " go" : "", dx, dy, s, G.fr.dx, G.fr.dy, G.fr.s,
                    G.wtv_ok && ours == false ? G.wtv.note : -1, hx, hy, ty, front, seen);
        }
#endif
    }
    c->cx += G.fr.dx;
    c->cy += G.fr.dy;
    c->ppm *= G.fr.s;
}

#ifndef __vita__
// tests: the lens anywhere (GHV_EYE="x y z, looking at x y z, how many degrees across"), to look at one thing in a venue
static const float * test_eye(void)
{
    static float e[7];
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_EYE") && sscanf(getenv("GHV_EYE"), "%f %f %f %f %f %f %f", &e[0], &e[1], &e[2], &e[3], &e[4], &e[5], &e[6]) == 7;
    return on ? e : NULL;
}
#endif

// the shot's camera, its lens pulled back along its own line of sight out of whoever it's on (G.cam_push, worked out
// where they're drawn - lens_clear): the same framing at them (pixels a metre there kept), the lens just further off.
// A new shot starts from none
// (which shot it is, and which time it's on)
static double cine_key(void)
{
    return G.cine_shot * 1e7 + G.cine_who * 1e6 + (G.cine_real + 1) * 1e4 + G.cine_t0 + (G.wtv_ok ? G.wtv.note * 1e-3 : 0);
}

static CineCam cine_cam(double beat)
{
    CineCam c = cine_cam_raw(beat);
#ifndef __vita__
    const float * e = test_eye();
    if (e) {
        const float d[3] = {e[0] - e[3], e[1] - e[4], e[2] - e[5]}, flat = sqrtf(d[0] * d[0] + d[2] * d[2]);
        c.dist = sqrtf(flat * flat + d[1] * d[1]), c.yaw = atan2f(d[0], d[2]), c.pitch = atan2f(d[1], flat), c.roll = 0;
        c.cx = SCREEN_W / 2, c.cy = SCREEN_H / 2, c.ppm = SCREEN_W / 2 / (c.dist * tanf(e[6] * 0.00872665f));
        return c;
    }
#endif
    const double k = cine_key();
    if (k != G.cam_key) {
        G.cam_key = k;
        G.cam_push = 0;
    }
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOLENSPUSH") != NULL;     // tests: the old lens, wherever the shot put it
    if (off)
        return c;
#endif
    c.dist += G.cam_push;
    cine_frame(&c, k);
    return c;
}

// where a member stands on the stage (its axes: metres from the floor under the drummer): the venue's own marks, or a
// plain stage's
static void cine_mark(int r, float m[3])
{
    if (G.venue3d)
        memcpy(m, venue3d_mark(G.venue3d, r), 12);
    else {
        m[0] = cine_line[r][0];
        m[1] = cine_line[r][1];
        m[2] = cine_line[r][2] + 2.4f;
    }
}

// what the camera's looking at, on the stage: the one it's on (their head, chest or hips, followed loosely), or the
// middle of the band for the shot of them all
static void cine_target(float at[3])
{
#ifndef __vita__
    if (test_eye()) {
        memcpy(at, test_eye() + 3, 12);
        return;
    }
#endif
    if (wt_track_cam()) {
        memcpy(at, G.wt_pivot, sizeof(G.wt_pivot));
        return;
    }
    if (G.cine_real >= 0 && G.cine_real < G.nreal && G.cine_shot != CS_LINE && G.real[G.cine_real].lookat < 0) {
        real_target(at, NULL);
        return;
    }
    if (G.cine_shot == CS_LINE) {
        float g[3], b[3], d[3];
        cine_mark(2, g);
        cine_mark(3, b);
        cine_mark(0, d);
        at[0] = (g[0] + b[0]) / 2;
        at[1] = (g[1] + b[1]) / 2 + 1.2f;
        at[2] = (g[2] + b[2]) / 2 * 0.7f + d[2] * 0.3f;
    } else {
        float m[3];
        cine_mark(G.cine_who, m);
        for (int c = 0; c < 3; c++)
            at[c] = m[c] + G.cine_aim[c];
    }
}

static void v3norm(float v[3])
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; l > 1e-6f && i < 3; i++)
        v[i] /= l;
}

// World Tour's shot now as the drawing's camera: the shot's two cameras eased between (ccam_domorph), the framed
// member's bone put where the shot's screenoffset says (lookat: the lens turned, not the picture shifted; +y down), the
// lens's own roll, the hand-held wander and shake (ccam_sethandcamparams)
static void wt_frame(void)
{
    const WtView * v = &G.wtv;
    float u = v->u < 0 ? 0 : v->u > 1 ? 1 : v->u, eye[3], f[3], up[3];
    for (int i = 0; i < 3; i++) {
        eye[i] = v->a.eye[i] + (v->b.eye[i] - v->a.eye[i]) * u;
        f[i] = v->a.fwd[i] + (v->b.fwd[i] - v->a.fwd[i]) * u;
        up[i] = v->a.up[i] + (v->b.up[i] - v->a.up[i]) * u;
    }
    v3norm(f);
    v3norm(up);
    float hfov = (v->a.hfov + (v->b.hfov - v->a.hfov) * u) * v->fov_scale;
    float sx = v->a.sox + (v->b.sox - v->a.sox) * u, sy = v->a.soy + (v->b.soy - v->a.soy) * u;
    // where they land in the picture, kept in it: a few of World Tour's shots carry offsets of whole screens (scifi's
    // drum shot 19: 2.9 down), the lens then looking at the roof with the drummer under the picture
    sx = sx < -0.75f ? -0.75f : sx > 0.75f ? 0.75f : sx;
    sy = sy < -0.6f ? -0.6f : sy > 0.6f ? 0.6f : sy;
    // the highway's far end is about 42% down: some of World Tour's close shots put the member lower, behind the
    // gems (its drum shots especially). Keep the close-ups above it; the low full-body and the whole-stage shots
    // are the exceptions, where the board is meant to be there
    if (G.cine_shot >= 0 && G.cine_shot != CS_LINE && G.cine_shot != CS_HERO && sy > -0.25f)
        sy = -0.25f;
    hfov = hfov < 5 ? 5 : hfov > 140 ? 140 : hfov;
    float rad = 3.14159265f / 180, th = tanf(hfov * 0.5f * rad), tv = th * SCREEN_H / SCREEN_W;
    // the eye's wander, in the camera's own axes
    float right[3] = {-f[2], 0, f[0]};
    v3norm(right);
    for (int i = 0; i < 3; i++)
        eye[i] += right[i] * v->drift[0] + (i == 1 ? v->drift[1] : 0);
    float yaw, pitch, d;
    int look = v->a.look;
#ifndef __vita__
    if (getenv("GHV_WTNOLOOK"))
        look = -1;                      // tests: the shot's own stored aim
#endif
    if (look >= 0 && G.wt_aimed) {
        float t[3];
        d = 0;
        for (int i = 0; i < 3; i++) {
            t[i] = G.wt_aim[i] - eye[i];
            d += t[i] * t[i];
        }
        d = sqrtf(d);
        float tl = d < 1e-4f ? 1e-4f : d;
        for (int i = 0; i < 3; i++)
            t[i] /= tl;
        d = d < 0.9f ? 0.9f : d;     // (never inside a head: the drummer's shots stood the lens in his face)
        float yt = atan2f(-t[0], -t[2]), pt = asinf(t[1] < -1 ? 1 : t[1] > 1 ? -1 : -t[1]);
        // the lens turned off them so they land at (sx, sy) (x right, y down): right of the middle means the lens looks
        // left of them, below it means the lens looks above them
        yaw = yt + atanf(sx * th);
        pitch = pt - atanf(sy * tv);
        d *= cosf(atanf(sx * th)) * cosf(atanf(sy * tv));
    } else {
        yaw = atan2f(-f[0], -f[2]);
        pitch = asinf(f[1] < -1 ? 1 : f[1] > 1 ? -1 : -f[1]);
        // their depth along the line of sight: whoever it's locked to, else the band's middle
        float m[3] = {0, 0, 0};
        int who = v->a.who >= 0 ? v->a.who : -1;
        if (who >= 0)
            cine_mark(who, m);
        else {
            for (int r = 0; r < 4; r++) {
                float k[3];
                cine_mark(r, k);
                for (int i = 0; i < 3; i++)
                    m[i] += k[i] / 4;
            }
        }
        m[1] += 1.2f;
        d = 0;
        for (int i = 0; i < 3; i++)
            d += (m[i] - eye[i]) * f[i];
        d = d < 1 ? 1 : d;
    }
    yaw += v->shake[0];
    pitch += v->shake[1];
    // the shot's roll: its up against the level up for its line of sight
    float cyw = cosf(yaw), syw = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float lv_up[3] = {-sp * syw, cp, -sp * cyw}, lv_r[3] = {cyw, 0, -syw};
    float roll = atan2f(up[0] * lv_r[0] + up[1] * lv_r[1] + up[2] * lv_r[2], up[0] * lv_up[0] + up[1] * lv_up[1] + up[2] * lv_up[2]);
    roll = (v->own ? v->roll : roll) + v->shake[2];
#ifndef __vita__
    if (getenv("GHV_ROLLLOG") && fabsf(roll) > 0.35f)
        plat_log("wt roll %.2f at %.2f: note %d u %.2f up a %.2f %.2f %.2f b %.2f %.2f %.2f look %d", roll, G.t, v->note, u,
                 v->a.up[0], v->a.up[1], v->a.up[2], v->b.up[0], v->b.up[1], v->b.up[2], v->a.look);
#endif
    CineCam c = {0};
    c.yaw = yaw;
    c.pitch = pitch;
    c.roll = -roll;
    c.dist = d;
    c.ppm = SCREEN_W / (2 * d * th);
    c.cx = SCREEN_W * 0.5f;
    c.cy = SCREEN_H * 0.5f;
    wt_cam = c;
    // the point the drawing turns round: on the lens's axis, d out
    float fa[3] = {-syw * cp, -sp, -cyw * cp};
    for (int i = 0; i < 3; i++) {
        G.wt_pivot[i] = eye[i] + fa[i] * d;
        G.wt_eye[i] = eye[i];
    }
}

// ------------------------------------------------------------------------------- the show's effects in the 3D venue
// World Tour's stage effects on its own venues, placed in the venue and seen through the shot's camera: Star Power's
// sparkler fountains either side of the guitarists, flame jets along the stage front when a chorus hits (World Tour's
// pyro), smoke rolling off after them, and the Star Power screen (a flash as it goes on, the picture's edges blue
// while it burns)
static Band3DDraw fx_cam;
static bool fx_cam_ok;

static void draw_tesla_front(void)
{
    if (!tesla_over.n || !fx_cam_ok || !G.sp_active)
        return;
    float now[3], d = 0;
    tesla_where(tesla_over.on, now);
    for (int c = 0; c < 3; c++)
        now[c] -= tesla_over.at[c], d += now[c] * now[c];
    for (int i = 0; i < tesla_over.n * 4 && d < 0.5f * 0.5f; i++)
        for (int c = 0; c < 3; c++)
            tesla_over.q[i][c] += now[c];
    gfx_flush();
    band3d_begin(false);
    gfx_blend(BLEND_ADD);
    band3d_quads_glow(true);
    for (int at = 0; at < tesla_over.n; at += 120)
        band3d_quads(&fx_cam, tesla_over.glow->tex, (const float (*)[3])tesla_over.q + at * 4, (const float (*)[2])tesla_over.uv + at * 4, tesla_over.col + at * 4,
                     tesla_over.n - at < 120 ? tesla_over.n - at : 120);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
    band3d_end();
    gfx_2d();
    tesla_over.n = 0;
}


static bool fx_at(const float p[3], float * x, float * y, float * ppm)
{
    return fx_cam_ok && band3d_screen(&fx_cam, p, x, y, ppm) && *ppm > 1 && *ppm < 4000;
}

// Four billows of fire, white, for the jets to colour: noise folded over itself in a soft round edge. Made once, at the first
// song's start. (The jets were the hit flames' little cartoon flame, 64 pixels of it, stretched to three metres: a beige smear)
#define FIRE_DOT 6
static float fire_dot;                  // half that spot's side in the picture

static float fire_noise(float x, float y, uint32_t seed)
{
    const int xi = (int)floorf(x), yi = (int)floorf(y);
    float f[2] = {x - xi, y - yi}, v[4];
    for (int k = 0; k < 4; k++) {
        uint32_t h = (uint32_t)(xi + (k & 1)) * 374761393u + (uint32_t)(yi + (k >> 1)) * 668265263u + seed * 2246822519u;
        h = (h ^ h >> 13) * 1274126177u;
        v[k] = ((h ^ h >> 16) & 1023) / 1023.0f;
    }
    f[0] *= f[0] * (3 - 2 * f[0]), f[1] *= f[1] * (3 - 2 * f[1]);
    const float a = v[0] + (v[1] - v[0]) * f[0], b = v[2] + (v[3] - v[2]) * f[0];
    return a + (b - a) * f[1];
}

static void fire_make(void)
{
#ifdef __vita__
    enum { N = 64, OCT = 3 };
#else
    enum { N = 128, OCT = 5 };
#endif
    uint8_t * px = malloc(N * 2 * N * 2 * 4);
    if (!px)
        return;
    for (int y = 0; y < N * 2; y++)
        for (int x = 0; x < N * 2; x++) {
            const uint32_t seed = (uint32_t)(x / N + y / N * 2) + 7;
            const float u = (x % N + 0.5f) / N * 2 - 1, v = (y % N + 0.5f) / N * 2 - 1;
            const float wx = fire_noise(u * 1.7f + 9, v * 1.7f + 3, seed) - 0.5f, wy = fire_noise(u * 1.7f + 4, v * 1.7f + 8, seed + 50) - 0.5f;
            float n = 0, amp = 0.5f, fr = 2.4f;
            for (int o = 0; o < OCT; o++, amp *= 0.55f, fr *= 2)
                n += amp * (1 - fabsf(2 * fire_noise((u + wx * 0.9f) * fr + 20, (v + wy * 0.9f) * fr + 20, seed + (uint32_t)o * 11) - 1));   // (ridges: licks, not blots)
            const float r = sqrtf(u * u + v * v) + wx * 0.35f;
            float a = (1 - r) * 1.7f, edge = (1 - sqrtf(u * u + v * v)) * 5;
            edge = edge < 0 ? 0 : edge > 1 ? 1 : edge;          // (nothing left of it at its square's sides: they showed as straight cuts)
            a = (a < 0 ? 0 : a > 1 ? 1 : a) * (0.15f + 1.25f * n * n * 1.6f) * edge;
            uint8_t * o = px + (y * N * 2 + x) * 4;
            o[0] = o[1] = o[2] = 255;
            o[3] = (uint8_t)(a > 1 ? 255 : a * 255);
        }
    // (an ember's soft spot, where the four's empty corners meet)
    for (int y = -FIRE_DOT; y < FIRE_DOT; y++)
        for (int x = -FIRE_DOT; x < FIRE_DOT; x++) {
            const float a = 1 - sqrtf((x + 0.5f) * (x + 0.5f) + (y + 0.5f) * (y + 0.5f)) / FIRE_DOT;
            px[((N + y) * N * 2 + N + x) * 4 + 3] = (uint8_t)(a > 0 ? 255 * a * (2 - a) : 0);
        }
    fire_dot = (float)FIRE_DOT / (N * 2);
    fire_tex = tex_rgba(px, N * 2, N * 2, TEX_MIPMAP);
    free(px);
}

// how strongly the jets light the stage this moment (0 to 1)
static float pyro_light(void)
{
    const float since = (float)(G.t - G.pyro_t);
    if (since < 0 || since > 1.3f || cfg.light_fx || cfg.flashes >= 2)
        return 0;
    const float k = since < 0.12f ? since / 0.12f : since < 0.55f ? 1 : (1.3f - since) / 0.75f;
    return k * (0.94f + 0.06f * sinf(since * 23) * sinf(since * 14));
}

// One jet, from its nozzle: fuel thrown up for half a second, each billow slowing, swelling and cooling as it goes - white,
// yellow, orange, a dull red - and embers over the top. In metres across and up from the nozzle: where each of a quad's
// corners is, its place in the picture and its colour. How many quads
#ifdef __vita__
enum { BILLOWS = 12, EMBERS = 6 };
#else
enum { BILLOWS = 24, EMBERS = 16 };
#endif
static int jet_quads(int which, float since, float strength, float q[][4][2], float uv[][4][2], uint32_t col[][4])
{
    // (a dozen of them lie on each other at the nozzle, added up: any paler and the middle was a white hole, near the lens a third of the picture)
    static const float heat[6][3] = {{1, 0.70f, 0.24f}, {1, 0.52f, 0.13f}, {1, 0.36f, 0.07f}, {0.84f, 0.22f, 0.04f}, {0.42f, 0.09f, 0.03f}, {0.12f, 0.03f, 0.02f}};
    static const float corner[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};
    int n = 0;
    for (int i = 0; i < BILLOWS + EMBERS; i++) {
        uint32_t h = (uint32_t)(i + 1) * 2654435761u ^ (uint32_t)(which * 7 + 3) * 40503u ^ (uint32_t)(int64_t)(G.pyro_t * 60) * 2246822519u;
        h = (h ^ h >> 15) * 1274126177u;
        const float r1 = (h & 255) / 255.0f, r2 = (h >> 8 & 255) / 255.0f, r3 = (h >> 16 & 255) / 255.0f, r4 = (h >> 24) / 255.0f;
        float at[2], cs, sn, u0, v0, du, dv;
        uint32_t c;
        if (i < BILLOWS) {
            const float born = (float)i / BILLOWS * 0.55f, life = 0.42f + 0.34f * r1, age = since - born;
            if (age < 0 || age > life)
                continue;
            const float k = age / life, rad = (0.16f + 0.62f * powf(k, 0.75f)) * (0.8f + 0.4f * r4), turn = r4 * 6.28f + (r2 - 0.5f) * 5 * age;
            at[0] = (0.10f + 0.75f * age) * (r3 - 0.5f);
            at[1] = 0.12f + (10.5f + 3 * r2) / 3.4f * (1 - expf(-3.4f * age)) + at[0] * 0.2f;
            cs = cosf(turn) * rad, sn = sinf(turn) * rad;
            const float t = k * 5, w = t - floorf(t);
            const int e = t >= 5 ? 4 : (int)t;
            float m[3];
            for (int d = 0; d < 3; d++)
                m[d] = 255 * (heat[e][d] + (heat[e + 1][d] - heat[e][d]) * w);
            c = RGBA((int)m[0], (int)m[1], (int)m[2], (int)(255 * (1 - k) * (k < 0.06f ? k / 0.06f : 1) * 0.56f * strength));
            u0 = (h >> 5 & 1) * 0.5f, v0 = (h >> 13 & 1) * 0.5f, du = dv = 0.5f;
        } else {
            const float age = since - 0.05f - r1 * 0.4f, life = 0.7f + 0.8f * r4, k = age / life;
            at[0] = (0.5f + 1.3f * r2) * age * (2 * r3 - 1), at[1] = 0.15f + (7.5f + 2.5f * r4) * age - 4.9f * age * age;
            if (age < 0 || age > life || at[1] < 0.1f)
                continue;
            cs = 0.022f + 0.016f * r2, sn = 0;
            c = RGBA(255, (int)(220 - 130 * k), (int)(130 - 110 * k), (int)(255 * (1 - k) * strength));
            u0 = v0 = 0.5f - fire_dot, du = dv = 2 * fire_dot;
        }
        for (int j = 0; j < 4; j++) {
            const float x = corner[j][0], y = corner[j][1];
            q[n][j][0] = at[0] + x * cs - y * sn, q[n][j][1] = at[1] + x * sn + y * (i < BILLOWS ? cs : cs * 1.7f);
            uv[n][j][0] = u0 + (x * 0.5f + 0.5f) * du, uv[n][j][1] = v0 + (0.5f - y * 0.5f) * dv;
            col[n][j] = c;
        }
        n++;
    }
    return n;
}

// in the venue, in the stage's own depth: whoever stands in front of it covers it
static void draw_jet(const float at[3], int which, float since)
{
    float x0, y0, ppm0, f[BILLOWS + EMBERS][4][2], uv[BILLOWS + EMBERS][4][2], q[BILLOWS + EMBERS][4][3], right[3], up[3], back[3];
    uint32_t col[BILLOWS + EMBERS][4];
    // (right by the lens it's a wall of orange over the picture: gone by then)
    if (!fx_at(at, &x0, &y0, &ppm0) || ppm0 >= 640)
        return;
    const int n = jet_quads(which, since, ppm0 < 110 ? 1 : ppm0 < 330 ? 1 - (ppm0 - 110) / 440 : 0.5f * (640 - ppm0) / 310, f, uv, col);
    band3d_cam_axes(&fx_cam, right, up, back);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < 4; j++)
            for (int d = 0; d < 3; d++)         // (up is up: seen from above, it still stands)
                q[i][j][d] = at[d] + right[d] * f[i][j][0] + (d == 1 ? f[i][j][1] : 0);
    if (n)
        band3d_quads(&fx_cam, fire_tex, (const float (*)[3])q, (const float (*)[2])uv, (const uint32_t *)col, n);
}

// and on a picture of a stage
static void draw_jet_flat(float x, float y, float ppm, int which, float since)
{
    float f[BILLOWS + EMBERS][4][2], uv[BILLOWS + EMBERS][4][2];
    uint32_t col[BILLOWS + EMBERS][4];
    const int n = jet_quads(which, since, 1, f, uv, col);
    gfx_tex(fire_tex);
    for (int i = 0; i < n; i++) {
        float p[4][3];
        for (int j = 0; j < 4; j++)
            p[j][0] = x + f[i][j][0] * ppm, p[j][1] = y - f[i][j][1] * ppm, p[j][2] = 0;
        gfx_quad(p, uv[i], col[i]);
    }
}

// tests: Star Power's stage as it was, under a pale veil
static bool sp_old_veil(void)
{
#ifndef __vita__
    return getenv("GHV_OLDSPVEIL") != NULL;
#else
    return false;
#endif
}

static bool stage_fx(const Band3DDraw * cam, StageFx * f);
static bool ambient_on(void)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOAMBIENT") != NULL;      // tests: an empty air
    if (off)
        return false;
#endif
    return vita_lite < 2 && !duo.on;                // (a step down for a slow device: this goes among the first; and with several playing there's no room to see it)
}

static void draw_fx3d(void)
{
    if (!G.venue3d || !fx_cam_ok || cfg.light_fx)
        return;
    if (!fire_tex)
        fire_make();
    const float * mk[4];
    for (int r = 0; r < 4; r++)
        mk[r] = venue3d_mark(G.venue3d, r);
    if (!mk[0] || !mk[2] || !mk[3])
        return;
    // the stage's front: from the drummer towards the guitarists
    float fw[3] = {(mk[2][0] + mk[3][0]) / 2 - mk[0][0], 0, (mk[2][2] + mk[3][2]) / 2 - mk[0][2]};
    float fl = sqrtf(fw[0] * fw[0] + fw[2] * fw[2]);
    if (fl < 0.3f)
        fw[0] = 0, fw[2] = -1;
    else
        fw[0] /= fl, fw[2] /= fl;
    const float rt[3] = {fw[2], 0, -fw[0]};
    const Sprite * dot = atlas_get(res.stage, "dot");
    bool sp = G.sp_active;
#ifndef __vita__
    static int show_all = -1;
    if (show_all < 0)
        show_all = getenv("GHV_SHOWFX") ? atoi(getenv("GHV_SHOWFX")) : 0;       // tests: the paper (1), the fireworks (2), the gas (4) over and over
    if (show_all & 1 && G.t - G.paper_t > 13)
        G.paper_t = G.t;
    if (show_all & 2 && G.t - G.rocket_t > 7)
        G.rocket_t = G.t;
    if (show_all & 4 && G.t - G.gas_t > 3)
        G.gas_t = G.t;
#endif
    {
        const double paper = G.t - G.paper_t, rocket = G.t - G.rocket_t, gas = G.t - G.gas_t;
        StageFx fx;
        if (((paper >= 0 && paper < 12) || (rocket >= 0 && rocket < 7) || (gas >= 0 && gas < 2)) && stage_fx(&fx_cam, &fx)) {
            gfx_flush();
            band3d_begin(false);
            stagefx_rockets(&fx, rocket, (uint32_t)(G.rocket_t * 8));
            stagefx_gas(&fx, gas);
            stagefx_paper(&fx, paper);
            band3d_end();
            gfx_2d();
        }
        // and what's in the place's air all along
        if (ambient_on() && stage_fx(&fx_cam, &fx)) {
            gfx_flush();
            band3d_begin(false);
            const double quarters = G.t > 0 ? chart_quarters(G.chart, G.t) : G.t * 2 + 400;
            ambient_draw(&fx, G.venue3d, kept_venue_zone, quarters, G.band_loud);
            // (Star Power: the venue's own show, a third of a second in and a second and a bit out)
            static double on_t = -1e9, off_t = -1e9;
            if (G.sp_active) {
                on_t = G.t - on_t > 0 && G.t - off_t < 0.1 ? on_t : G.t, off_t = G.t;
            }
            const float star = G.t < off_t - 0.5 ? 0 : clamp01((float)(G.t - on_t) / 0.35f) * clamp01(1 - (float)(G.t - off_t) / 1.3f);
            if (star > 0)
                ambient_star(&fx, G.venue3d, kept_venue_zone, quarters, G.band_loud, (float)(G.t - on_t), star);
            band3d_end();
            gfx_2d();
        }
    }
#ifndef __vita__
    if (getenv("GHV_FXTEST")) {     // tests: Star Power on, the jets every 4 s
        sp = true;
        if (G.t - G.pyro_t > 2)
            G.pyro_t = G.t;
    }
#endif
    // Star Power: the fountains
    G.fountain += ((sp ? 1 : 0) - G.fountain) * ease(0.08f);
    if (G.fountain > 0.02f) {
#ifdef __vita__
        enum { EACH = 22 };
#else
        enum { EACH = 44 };
#endif
        const float life = old_fx() ? 1.0f : 0.75f, g = 9.8f;
        gfx_blend(BLEND_ADD);
        for (int r = 2; r <= 3; r++)
            for (int side = -1; side <= 1; side += 2) {
                float base[3];
                for (int c = 0; c < 3; c++)
                    base[c] = mk[r][c] + rt[c] * side * 0.95f + fw[c] * 0.35f;
                for (int i = 0; i < EACH; i++) {
                    uint32_t h = (uint32_t)(i * 2 + 1) * 2654435761u ^ (uint32_t)(r * 4 + side + 7) * 40503u;
                    double cyc = G.t / life + (h >> 8 & 1023) / 1023.0;
                    float phase = (float)fmod(cyc, 1.0), age = phase * life;
                    uint32_t k = h ^ (uint32_t)floor(cyc) * 2246822519u;
                    float vy = 4.6f + (k >> 4 & 255) / 255.0f * (old_fx() ? 1.6f : 2.2f), va = (k >> 12 & 255) / 255.0f * 6.2832f;
                    float vh = 0.25f + (k >> 24 & 255) / 255.0f * 0.45f;
                    float p[3] = {base[0] + cosf(va) * vh * age, base[1] + vy * age - 0.5f * g * age * age,
                                  base[2] + sinf(va) * vh * age};
                    if (p[1] < base[1])
                        continue;
                    float x, y, ppm;
                    if (!fx_at(p, &x, &y, &ppm))
                        continue;
                    // (by the lens they're long streaks across the picture, rain more than sparks: gone by then)
                    float a = (1 - phase * phase) * G.fountain * (ppm < 280 ? 1 : ppm > 620 ? 0 : (620 - ppm) / 340), sz = fminf(fmaxf(1.2f, 0.018f * ppm), 7);
                    if (!old_fx()) {
                        // a sparkler's spark is a streak, white hot as it leaves and gold as it cools (round dots a hand
                        // apart, they read as beads falling, not as fire)
                        float was = fmaxf(0, age - 0.055f), xb, yb, pb;
                        float b[3] = {base[0] + cosf(va) * vh * was, base[1] + vy * was - 0.5f * g * was * was,
                                      base[2] + sinf(va) * vh * was};
                        if (!fx_at(b, &xb, &yb, &pb))
                            continue;
                        float dx = x - xb, dy = y - yb, l = sqrtf(dx * dx + dy * dy) + 1e-3f, w = sz * 1.1f;
                        float ux = dx / l, uy = dy / l;
                        xb -= ux * w, yb -= uy * w, x += ux * w, y += uy * w;       // (the dot's soft ends past both)
                        const float ps[4][3] = {{xb - uy * w, yb + ux * w, 0}, {xb + uy * w, yb - ux * w, 0},
                                                {x + uy * w, y - ux * w, 0}, {x - uy * w, y + ux * w, 0}};
                        const float us[4][2] = {{dot->u0, dot->v0}, {dot->u1, dot->v0}, {dot->u1, dot->v1}, {dot->u0, dot->v1}};
                        uint32_t hot = phase < 0.25f ? RGBA(255, 250, 235, 255) : k & 1 ? RGBA(255, 205, 110, 255) : RGBA(190, 220, 255, 255);
                        const uint32_t ch = with_alpha(hot, a), ct = with_alpha(hot, a * 0.35f), cs[4] = {ct, ct, ch, ch};
                        gfx_tex(dot->tex);
                        gfx_quad(ps, us, cs);
                        continue;
                    }
                    uint32_t col = k & 1 ? RGBA(255, 226, 160, 255) : RGBA(190, 220, 255, 255);
                    gfx_sprite(dot, x - sz * 2, y - sz * 2, sz * 4, sz * 4, with_alpha(col, a * 0.6f));
                    gfx_sprite(dot, x - sz, y - sz, sz * 2, sz * 2, with_alpha(WHITE, a));
                }
                float x, y, ppm;
                if (fx_at(base, &x, &y, &ppm)) {
                    float w = fminf(0.3f * ppm, 90), f = (0.85f + 0.15f * sinf((float)G.t * 37 + r + side)) * G.fountain;
                    gfx_sprite(dot, x - w, y - w * 0.8f, w * 2, w * 1.3f, with_alpha(RGBA(200, 225, 255, 255), f));
                    gfx_sprite(dot, x - w * 0.4f, y - w * 0.4f, w * 0.8f, w * 0.6f, with_alpha(WHITE, f));
                }
            }
        gfx_blend(BLEND_ALPHA);
    }
    // a chorus: the jets along the stage front, then their smoke
    double since = G.t - G.pyro_t;
    if (since >= 0 && since < 4.0) {
        float jet[4][3];
        for (int j = 0; j < 4; j++) {
            int r = j < 2 ? 2 : 3;
            float s = j & 1 ? 1.4f : -1.4f;
            for (int c = 0; c < 3; c++)
                jet[j][c] = mk[r][c] + fw[c] * 1.3f + rt[c] * s;
        }
        const Sprite * haze = atlas_get(res.stage, "haze");
        float k = (float)since / 4.0f;
        for (int j = 0; j < 4 && since > 0.25; j++) {
            float p[3] = {jet[j][0], jet[j][1] + 0.6f + k * 1.4f, jet[j][2]}, x, y, ppm;
            if (!fx_at(p, &x, &y, &ppm))
                continue;
            float w = (3.0f + k * 3.4f) * ppm, h = w * 0.42f;           // (its sides thin away: wider, for as much of it to be seen)
            // (one between the lens and whoever a close shot's on: a breath of it, not a wall)
            float a = 0.5f * (1 - k) * fminf(1, (float)(since - 0.25) / 0.4f) * (1 - 0.6f * fminf(1, fmaxf(0, (w - 700) / 900)));
            gfx_sprite_soft(haze, x - w / 2, y - h / 2, w, h, with_alpha(col3(G.stage_col, 1), a));
        }
        if (since < 2.2) {
            // the heat lights the floor round each jet
            const float glow = pyro_light();
            gfx_blend(BLEND_ADD);
            for (int j = 0; j < 4 && glow > 0; j++) {
                float x, y, ppm;
                if (!fx_at(jet[j], &x, &y, &ppm))
                    continue;
                float w = 1.6f * ppm;
                gfx_sprite(dot, x - w, y - w * 0.28f, w * 2, w * 0.56f, with_alpha(RGBA(255, 150, 60, 255), 0.5f * glow));
            }
            if (fire_tex) {
                gfx_flush();
                band3d_begin(false);
                band3d_quads_glow(true);
                for (int j = 0; j < 4; j++)
                    draw_jet(jet[j], j, (float)since);
                band3d_quads_glow(false);
                band3d_end();
                gfx_2d();
            }
            gfx_blend(BLEND_ALPHA);
        }
    }
    // the Star Power screen: a flash as it goes on, the edges glowing blue while it lasts
    // (the flash as it goes on: sp_flash, over everything)
    if (G.fountain > 0.02f) {
        float a = G.fountain * (0.30f + 0.10f * sinf((float)G.t * 6));
        uint32_t e = with_alpha(RGBA(60, 150, 255, 255), a), n = with_alpha(RGBA(60, 150, 255, 255), 0);
        const float x0 = -gfx_over_x(), w = SCREEN_W - x0, t = -gfx_over_y(), h = SCREEN_H - t, in = SCREEN_W * 0.14f;
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        gfx_tex(NULL);
        gfx_blend(BLEND_ADD);
        const float l[4][3] = {{x0, t, 0}, {x0 + in, t, 0}, {x0 + in, h, 0}, {x0, h, 0}}, rq[4][3] = {{w - in, t, 0}, {w, t, 0}, {w, h, 0}, {w - in, h, 0}};
        const float tq[4][3] = {{x0, t, 0}, {w, t, 0}, {w, in * 0.6f, 0}, {x0, in * 0.6f, 0}};
        const uint32_t lc[4] = {e, n, n, e}, rc[4] = {n, e, e, n}, tc[4] = {e, e, n, n};
        gfx_quad(l, uv, lc);
        gfx_quad(rq, uv, rc);
        gfx_quad(tq, uv, tc);
        gfx_blend(BLEND_ALPHA);
    }
}

// a shot close on someone (the room behind them then out of focus)
static bool cine_is_close(void)
{
    if (G.cine_shot == CS_DRUMS || G.cine_shot == CS_FRET || G.cine_shot == CS_NECK || G.cine_shot == CS_PICK || G.cine_shot == CS_PLAY || G.cine_shot == CS_FACE)
        return true;
    if (G.wt && G.wtv_ok && wt_track_cam()) {
        float u = G.wtv.u < 0 ? 0 : G.wtv.u > 1 ? 1 : G.wtv.u;
        float hfov = (G.wtv.a.hfov + (G.wtv.b.hfov - G.wtv.a.hfov) * u) * G.wtv.fov_scale;
        return (G.wtv.a.look >= 0 || G.wtv.a.who >= 0) && hfov <= 40;
    }
    return false;
}

// tests: the stage's light on the band as it was before 2026-12-22 (GHV_OLDLIT)
static bool old_lit(void)
{
#ifndef __vita__
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_OLDLIT") != NULL;
    return v;
#else
    return false;
#endif
}

// the stage's light: how much reaches the shadow side, the show's colour all over them and in the shadows, the backlight,
// the key, the shine, how far the room goes down behind a close shot and away from the stage in a wide one, and how much
// brighter the band is in that
// the band's light against the place's (theirs over it, their feet's of that; how much of their shadow side's colour is the walls', how much the smoke's)
static float room_k[4] = {1.75f, 0.85f, 0.7f, 0.6f};

static float stage_k[9] = {0.34f, 0.16f, 0.9f, 2.0f, 1.12f, 0.65f, 80, 84, 0.22f};
static void stage_k_test(void)
{
#ifndef __vita__
    static bool got;
    if (!got && getenv("GHV_ROOMK"))        // tests: other values
        sscanf(getenv("GHV_ROOMK"), "%f %f %f %f", &room_k[0], &room_k[1], &room_k[2], &room_k[3]);
    if (!got && getenv("GHV_RIGK"))
        sscanf(getenv("GHV_RIGK"), "%f %f %f %f %f %f", &rig_k[0], &rig_k[1], &rig_k[2], &rig_k[3], &rig_k[4], &rig_k[5]);
    if (!got && getenv("GHV_ROOMWANT"))
        room_want = (float)atof(getenv("GHV_ROOMWANT"));
    if (!got && getenv("GHV_STAGEK"))       // tests: other values
        sscanf(getenv("GHV_STAGEK"), "%f %f %f %f %f %f %f %f %f", &stage_k[0], &stage_k[1], &stage_k[2], &stage_k[3], &stage_k[4], &stage_k[5], &stage_k[6],
               &stage_k[7], &stage_k[8]);
    got = true;
#endif
}

static void room_every(const float a[3], float every[3])
{
    const float mx = fmaxf(a[0], fmaxf(a[1], a[2])) * rig_k[1], hold = mx > rig_k[2] ? rig_k[2] / mx : 1;
    for (int c = 0; c < 3; c++)
        every[c] = rig_k[0] + rig_k[1] * a[c] * hold;
}

// Each room's exposure, once: how light its own show leaves the stage round the band, all its looks one after another, and what brings the middle one of
// them to what World Tour's footage has. New York's stage and Tool's hardly showed, goth's was white, by the same numbers
static void room_expose(void)
{
    enum { MANY = 64 };
    float m[MANY];
    int n = 0, of[MANY];
    room_gain = 1;
    for (int i = 0; i < 64; i++)
        room_look[i] = 1;
    const int amb = ls_ambient_light(LS_ROOM);
    for (int s = 0; venue3d_lamps_on(G.venue3d) && s < ls_snaps() && n < MANY; s++) {
        float col[ROOM_LAMPS][3], a[3], every[3];
        for (int i = 0; i < room_lamps_n; i++) {
            ls_snap_light(s, room_lamp[i].light, col[i]);
            for (int c = 0; c < 3; c++)
                col[i][c] *= rig_k[3];
        }
        if (!ls_snap_light(s, amb, a))
            continue;                   // (one of the crowd's or the cameras' own)
        room_every(a, every);
        const float x = venue3d_lamp_mean(G.venue3d, (const float (*)[3])col, every);
        int at = n++;
        for (; at > 0 && m[at - 1] > x; at--)
            m[at] = m[at - 1], of[at] = of[at - 1];
        m[at] = x, of[at] = s;
    }
    if (!n || m[n / 2] < 0.01f)
        return;
    const float g = powf(room_want / m[n / 2], 0.75f);
    room_gain = g < 0.75f ? 0.75f : g > 2.2f ? 2.2f : g;
    // (a dim look lifted a little and a glaring one held: still the show's own dark and light, and nobody lost in it)
    for (int i = 0; i < n; i++)
        room_look[of[i]] = fmaxf(0.85f, fminf(1.6f, powf(m[n / 2] / fmaxf(m[i], 0.004f), 0.4f)));
    plat_log("lightshow: %.3f of light off the stage in the middle one of its %d looks (%.3f to %.3f): exposed by %.2f", m[n / 2], n, m[0], m[n - 1], room_gain);
}

// Where the stage's picture goes through no lens (gfx.c: the Vita, a phone, a browser), its lights are that much stronger themselves: the lamps on the walls, the light all round,
// the band's key and what they have from below, the crowd's
static const float * plain_k(void)
{
    static float k[5] = {1.75f, 1.0f, 1.32f, 1.0f, 1.4f};
    static const float one[5] = {1, 1, 1, 1, 1};
#ifndef __vita__
    static bool got;
    if (!got && getenv("GHV_PLAINK"))       // tests: other values
        sscanf(getenv("GHV_PLAINK"), "%f %f %f %f %f", &k[0], &k[1], &k[2], &k[3], &k[4]);
    got = true;
#endif
    return gfx_lens_on() ? one : k;
}

static void room_lamp_light(float amb[3], float lit[3])
{
    if (!venue3d_lamps_on(G.venue3d))
        return;
    float col[ROOM_LAMPS][3], a[3], every[3];
    for (int i = 0; i < room_lamps_n; i++) {
        float pos[3], a0, a1;
        int type;
        if (!ls_light(room_lamp[i].light, pos, col[i], &a0, &a1, &type))
            col[i][0] = col[i][1] = col[i][2] = 0;
        for (int c = 0; c < 3; c++)
            col[i][c] *= rig_k[3];
    }
    ls_ambient(a);
    room_every(a, every);
    static float look = 1;
    const int now = ls_snap_now();
    look += ((now >= 0 && now < 64 ? room_look[now] : 1) - look) * ease(0.25f);
    const float gain = room_gain * look;
    for (int c = 0; c < 3; c++) {
        amb[c] *= rig_k[4], lit[c] = 1, every[c] *= gain * plain_k()[1];
        for (int i = 0; i < room_lamps_n; i++)
            col[i][c] *= gain * plain_k()[0];
    }
    venue3d_lamp_light(G.venue3d, (const float (*)[3])col, every);
}

// The colour the room's lit in this moment, for the band in it: World Tour's own light show where there is one. The room had
// the show's (its snapshots) and the band the chart's cues' own colours: a green room with a violet band in it, which is
// most of why they looked pasted on
static void room_light(float out[3])
{
    float a[3] = {0, 0, 0};
    if (ls_ready())
        ls_ambient(a);
    // as strong as the show's light is in the room (a dim green one hardly shows on its walls), and a third of it white at
    // the most (a lamp's own colour, whole, made green faces of them)
    float mx = fmaxf(a[0], fmaxf(a[1], a[2])), k = mx / 0.45f;
    k = 0.65f * (k > 1 ? 1 : k);
    for (int c = 0; c < 3; c++)
        out[c] = ls_ready() ? 1 - k + k * (mx > 0.001f ? a[c] / mx : 1) : G.stage_col[c];
}

// Two ways as one, w of the second; unit long
static void way_mix(const float a[3], const float b[3], float w, float out[3])
{
    float l = 0;
    for (int c = 0; c < 3; c++)
        out[c] = a[c] * (1 - w) + b[c] * w, l += out[c] * out[c];
    l = l > 1e-8f ? 1 / sqrtf(l) : 0;
    for (int c = 0; c < 3; c++)
        out[c] *= l;
}

// The band's light is the stage's: World Tour's own lamps where each of them stands. The ones on the crowd's side are their key, the ones behind them rim
// their edges and light the side the key isn't on, in their own colours, and all of it stays where it hangs whatever the camera does. The key was the
// camera's (up and to one side of the lens): every cut lit them anew, from the front, wherever the lamps were (the user: "the guys still dont feel like
// part of the background")
static void rig_on(int r, Band3DDraw * d, bool stage_lit, float close_up)
{
    // where each kind comes from with no lamp to say (and a share of it with one): the key from over the middle of the crowd, so a guitarist at either end
    // is lit across the body; the second light from behind on the outside
    static const float front[4][3] = {{-0.30f, 0.62f, 0.72f}, {0.32f, 0.60f, 0.73f}, {-0.44f, 0.56f, 0.70f}, {0.44f, 0.56f, 0.70f}}, top[3] = {0, 0.62f, -0.78f};
    static struct { LsOn on; float lvl; double t; } was[4];
    const int out = front[r][0] < 0 ? 2 : 1;            // (which of the two behind them is on the outside)
    const float side[3] = {out == 2 ? 0.78f : -0.78f, 0.35f, -0.52f};
    float mk[3];
    cine_mark(r, mk);
    mk[1] += 1.3f;
    LsOn on, * o = &was[r].on;
    ls_on(r, mk, &on);
    // followed, not snapped: a snapshot's blend is the show's own, a cut or a seek starts afresh
    const bool fresh = G.t - was[r].t > 0.5 || G.t < was[r].t;
    const float k = fresh ? 1 : ease(0.3f);
    for (size_t i = 0; i < sizeof(on) / sizeof(float); i++)
        ((float *)o)[i] += (((const float *)&on)[i] - ((float *)o)[i]) * k;
    was[r].t = G.t;
    // the ways, the stage's
    float key[3], sd[3], bk[3], back[3] = {0, 0, 0}, bd[3] = {0, 0, 0}, lb[2];
    for (int i = 0; i < 2; i++) {
        const float * c = o->from[1 + i].col;
        lb[i] = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
        for (int q = 0; q < 3; q++)
            back[q] += c[q], bd[q] += o->from[1 + i].dir[q] * lb[i];
    }
    for (int q = 0; q < 3; q++)
        bd[q] /= fmaxf(lb[0] + lb[1], 1e-4f);
    way_mix(front[r], o->from[0].dir, 0.55f, key);
    way_mix(side, o->from[out].dir, 0.5f, sd);
    way_mix(top, bd, 0.5f, bk);
    // as the camera sees them. One behind them sees what the back lamps light: those are the key there, and the front ones the rim
    float ax[3][3], v[3][3];
    band3d_cam_axes(d, ax[0], ax[1], ax[2]);
    float s = (key[0] * ax[2][0] + key[1] * ax[2][1] + key[2] * ax[2][2] + 0.35f) / 0.5f;
    s = s < 0 ? 0 : s > 1 ? 1 : s * s * (3 - 2 * s);
    float w[3][3];
    way_mix(bk, key, s, w[0]);
    way_mix(key, sd, s, w[1]);
    way_mix(key, bk, s, w[2]);
    for (int i = 0; i < 3; i++)
        for (int q = 0; q < 3; q++)
            v[i][q] = w[i][0] * ax[q][0] + w[i][1] * ax[q][1] + w[i][2] * ax[q][2];
    memcpy(d->key, v[0], sizeof(d->key)), memcpy(d->side, v[1], sizeof(d->side)), memcpy(d->behind, v[2], sizeof(d->behind));
    // brighter or darker than this spot usually is (a half stop either way at most), and the lamps' colour a share of the light: a face stays a face
    // under a purple show
    float mx = 0, bx = 0, hue[3];
    for (int q = 0; q < 3; q++)
        hue[q] = o->amb[q] + o->from[0].col[q] + 0.3f * back[q], mx = fmaxf(mx, hue[q]), bx = fmaxf(bx, back[q]);
    was[r].lvl = fresh ? mx : was[r].lvl + (mx - was[r].lvl) * ease(0.01f);
    if (mx > 0.02f) {
        float rel = sqrtf(mx / fmaxf(was[r].lvl, 0.05f));
        rel = rel < 0.75f ? 0.75f : rel > 1.25f ? 1.25f : rel;
        // (0.24 of it, and a face half that: at the same second of the same song World Tour's drummer is teal from head to foot under a teal show, and ours sat
        // there in daylight, a sticker on the picture. Not all of it as there: a whole face in one colour was turned down)
        static float hue_k[2] = {0.58f, 0.36f};
#ifndef __vita__
        static bool asked;
        if (!asked && getenv("GHV_HUE"))
            sscanf(getenv("GHV_HUE"), "%f %f", &hue_k[0], &hue_k[1]);           // tests: the lamps' share, and how much less of it on a close-up
        asked = true;
#endif
        const float sat = hue_k[0] * (1 - hue_k[1] * close_up);
        (void)stage_lit;
        for (int q = 0; q < 3; q++)
            d->top[q] *= rel * ((1 - sat) + sat * hue[q] / mx), d->bot[q] *= (0.5f + 0.5f * rel) * (1 + 0.35f * o->low) * ((1 - sat) + sat * hue[q] / mx);
    }
    // the edges in the back lamps' own colour, and as strong as they are against the rest
    const float lf = 0.3f * (hue[0] - 0.3f * back[0]) + 0.59f * (hue[1] - 0.3f * back[1]) + 0.11f * (hue[2] - 0.3f * back[2]), all = lb[0] + lb[1];
    if (bx > 0.02f && !G.sp_active)
        for (int q = 0; q < 3; q++)
            d->rim[q] = 0.25f * d->rim[q] + 0.75f * back[q] / bx;
    d->rim_k *= 0.6f + 0.8f * all / (all + lf + 0.1f);
    shade.back[r] = all / (all + lf + 0.1f);
#ifndef __vita__
    if (getenv("GHV_RIGLOG"))
        fprintf(stderr, "rig r%d t%.2f front %.2f %.2f %.2f back %.2f %.2f %.2f lvl %.2f key %.2f %.2f %.2f seen %.2f %.2f %.2f low %.2f rim %.2f\n", r, G.t, hue[0],
                hue[1], hue[2], back[0], back[1], back[2], was[r].lvl, key[0], key[1], key[2], d->key[0], d->key[1], d->key[2], o->low, d->rim_k);
#endif
}

static void shade_note(int r, Band3D * m, const Band3DDraw * d)
{
    if (!fx_cam_ok)
        return;
    shade.who[r].m = m, shade.who[r].yaw = d->yaw, shade.who[r].t = G.t;
    for (int c = 0; c < 3; c++)
        shade.who[r].at[c] = d->pos[c] - fx_cam.pos[c];
}

// Theirs where there's no picture of them (the Vita, a phone, the browser): made of their limbs
static bool shade_limbs(int r, const Band3D * m, const Band3DDraw * d)
{
#ifndef __vita__
    static int no = -1;
    if (no < 0)
        no = getenv("GHV_NOSHADE") && !getenv("GHV_LIMBS");
    if (no)
        return false;
#endif
    if (shade.of != G.venue3d || !fx_cam_ok)
        return false;
    float mk[3];
    cine_mark(r, mk);
    return band3d_shade_limbs(m, d, shade.box.way, mk[1] + fx_cam.pos[1], shade.edge[r], 0.34f + 0.14f * shade.back[r]);
}

// Which way this room's shadows fall, and on what: once a venue
static void shade_setup(void)
{
    if (shade.of == G.venue3d || !G.venue3d)
        return;
    shade.of = G.venue3d;
    // the lamp: World Tour's own back light of this room, never so low that a shadow's longer than its body, a little to one side always
    ShadeBox * b = &shade.box;
    float u[3];
    if (!ls_behind(u))
        u[0] = 0.3f, u[1] = 0.8f, u[2] = -0.45f;
    float wx = u[0] / fmaxf(u[1], 0.2f), wz = u[2] / fmaxf(u[1], 0.2f);
    if (fabsf(wx) < 0.3f)
        wx = wx < 0 ? -0.3f : 0.3f;
    const float l = sqrtf(wx * wx + wz * wz), want = l < 0.5f ? 0.5f : l > 0.75f ? 0.75f : l;
    b->way[0] = wx * want / l, b->way[1] = wz * want / l;
    // the piece of floor: round their marks, and where the light throws them (2.3 m of them)
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    b->y = 1e9f;
    for (int r = 0; r < 4; r++) {
        float mk[3];
        cine_mark(r, mk);
        x0 = fminf(x0, mk[0]), x1 = fmaxf(x1, mk[0]), z0 = fminf(z0, mk[2]), z1 = fmaxf(z1, mk[2]), b->y = fminf(b->y, mk[1]);
        // (and how far it's the same floor: a shadow without a picture is laid flat, and hung in the air past the stage's edge)
        shade.edge[r] = 0.35f;
        for (int i = 1; i < 9 && r; i++) {
            const float t = i * 0.35f, y = venue3d_floor(G.venue3d, mk[0] - b->way[0] / want * t, mk[2] - b->way[1] / want * t, mk[1] + 0.6f, mk[1] - 0.8f);
            if (fabsf(y - mk[1]) > 0.12f)
                break;
            shade.edge[r] = t + 0.35f;
        }
    }
    const float m = 1.7f, tx = -2.3f * b->way[0], tz = -2.3f * b->way[1];
    b->x0 = x0 - m + fminf(tx, 0), b->z0 = z0 - m + fminf(tz, 0);
    b->w = x1 + m + fmaxf(tx, 0) - b->x0, b->d = z1 + m + fmaxf(tz, 0) - b->z0;
#ifndef __vita__
    if (getenv("GHV_SHADELOG"))
        plat_log("shade: %.1f x %.1f m from %.1f %.1f, thrown %.2f %.2f a metre; floor for %.2f %.2f %.2f m", b->w, b->d, b->x0, b->z0, -b->way[0], -b->way[1],
                 shade.edge[1], shade.edge[2], shade.edge[3]);
#endif
    shade.looked = shade.made = false;
}

static void shade_picture(void)
{
    shade.on = false;
    if (venue3d_disc(G.venue3d))
        shade_setup();
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOSHADE") != NULL;        // tests: the ovals, as before, or (GHV_LIMBS too) the Vita's
    if (!venue3d_disc(G.venue3d) || shade.failed || off || vita_lite > 1) {
        venue3d_shade(G.venue3d, NULL, NULL);
        return;
    }
    if (!shade.looked)
        shade.looked = true, shade.made = venue3d_shade_make(G.venue3d, &shade.box);
    if (!shade.made)
        return;
    if (!shade.tex) {
        int x, y, w, h, fw = 0, fh = 0;
        plat_view(&x, &y, &w, &h, &fw, &fh);
        const bool big = gfx_target_any_size() || (fw >= 1024 && fh >= 512);
        shade.shape = big || (fw >= 512 && fh >= 256) ? gfx_target_new(big ? 1024 : 512, big ? 512 : 256) : NULL;
        shade.tex = shade.shape ? gfx_target_new(512, 256) : NULL;
        if (!shade.tex) {
            tex_free(shade.shape);
            shade.shape = NULL, shade.failed = true;
            return;
        }
    }
    if (gfx_target_begin(shade.shape)) {              // (not while the big screen's own picture is being made: last frame's there)
        gfx_2d();
        gfx_blend(BLEND_ALPHA);
        band3d_begin(true);
        for (int r = 0; r < 4; r++)
            if (shade.who[r].m && shade.who[r].m == G.band3d[r] && fabs(G.t - shade.who[r].t) < 0.5)
                band3d_shade(shade.who[r].m, shade.who[r].at, shade.who[r].yaw, &shade.box);
        band3d_end();
        gfx_target_end(shade.shape);
        // soft at its edges: the mean of it five times, 3 cm aside (what a lamp a hand across, up in the truss, leaves of a chest's edge). Here, small: laid on
        // the floor five times over it was a twentieth of a frame
        if (gfx_target_begin(shade.tex)) {
            static const float off[5][2] = {{0, 0}, {-1, -0.35f}, {0.35f, -1}, {1, 0.35f}, {-0.35f, 1}};
            const Sprite s = {shade.shape, 0, 1, 1, 0, shade.shape->w, shade.shape->h};     // (a target's first row is its bottom)
            gfx_2d();
            gfx_blend(BLEND_ADD);
            for (int i = 0; i < 5; i++)
                gfx_sprite(&s, off[i][0] * 0.03f / shade.box.w * SCREEN_W, off[i][1] * 0.03f / shade.box.d * SCREEN_H, SCREEN_W, SCREEN_H, RGBA(51, 51, 51, 255));
            gfx_blend(BLEND_ALPHA);
            // (its last pixels black: past its edge the floor has them)
            const uint32_t k = RGBA(0, 0, 0, 255);
            gfx_rect(0, 0, SCREEN_W, 6, k), gfx_rect(0, SCREEN_H - 6, SCREEN_W, 6, k), gfx_rect(0, 0, 6, SCREEN_H, k), gfx_rect(SCREEN_W - 6, 0, 6, SCREEN_H, k);
            gfx_target_end(shade.tex);
        }
        gfx_2d();
    }
    // as deep as the light behind them is strong; what's left in it is the light all round, the show's colour
    float back = 0, a[3], mx = 0, k[3];
    for (int r = 0; r < 4; r++)
        back += shade.back[r] / 4;
    ls_ambient(a);
    for (int c = 0; c < 3; c++)
        mx = fmaxf(mx, a[c]);
    for (int c = 0; c < 3; c++)
        k[c] = (0.5f + 0.35f * back) * (1 - (mx > 0.02f ? 0.25f * a[c] / mx : 0));
#ifndef __vita__
    if (getenv("GHV_SHADEK"))
        k[0] = k[1] = k[2] = (float)atof(getenv("GHV_SHADEK"));     // tests
#endif
    venue3d_shade(G.venue3d, shade.tex, k);
    shade.on = true;
#endif
}

// A wide shot: the light's on the stage. The room goes down the further it is from the band on the screen, so they're where
// the eye goes (everything was lit alike, and four small figures were lost in it); the crowd and the band are drawn after
static void stage_focus(const Band3DDraw * cam)
{
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int r = 0; r < 4; r++) {
        float mk[3], x, y, ppm;
        cine_mark(r, mk);
        for (int h = 0; h < 2; h++) {
            float p[3] = {mk[0], mk[1] + (h ? 2.6f : 0), mk[2]};
            if (!band3d_screen(cam, p, &x, &y, &ppm))
                return;                 // (the lens is among them: no stage to point at)
            x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
        }
    }
    const float ox = gfx_over_x(), oy = gfx_over_y();
    if (x1 < 40 || x0 > SCREEN_W - 40 || y1 < 20 || y0 > SCREEN_H - 20 || x1 - x0 > SCREEN_W * 0.8f)
        return;
    // an ellipse left as it is round them, going down to its full dark outside
    const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) * 0.62f + 70, ry = (y1 - y0) * 0.6f + 70;
    const int dark = (int)stage_k[7];
    const uint32_t in = RGBA(3, 3, 9, 0), mid = RGBA(3, 3, 9, dark * 6 / 10), out = RGBA(3, 3, 9, dark);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}, far = SCREEN_W + SCREEN_H + ox + oy;
    gfx_blend(BLEND_ALPHA);
    gfx_tex(NULL);
    enum { N = 24 };
    for (int i = 0; i < N; i++) {
        float a0 = i * 6.2831853f / N, a1 = (i + 1) * 6.2831853f / N, c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        const float k[4] = {1, 1.9f, 3.0f, 3.0f};
        const uint32_t c[4] = {in, mid, out, out};
        for (int b = 0; b < 3; b++) {
            const float e = b == 2 ? far : 0;       // (the last ring on past the screen's edges)
            const float q[4][3] = {{cx + c0 * rx * k[b], cy + s0 * ry * k[b], 0}, {cx + c0 * (rx * k[b + 1] + e), cy + s0 * (ry * k[b + 1] + e), 0},
                                   {cx + c1 * (rx * k[b + 1] + e), cy + s1 * (ry * k[b + 1] + e), 0}, {cx + c1 * rx * k[b], cy + s1 * ry * k[b], 0}};
            const uint32_t cc[4] = {c[b], c[b + 1], c[b + 1], c[b]};
            gfx_quad(q, uv, cc);
        }
    }
}

// behind a close shot: the venue itself round the band through the same camera (or, where there's no model of it, its
// picture out of focus), and the rig's lights as soft discs
// where one of our own shots looks on the member it's on, from where their head, chest, hips and hands are (p; all zero: they
// have none). The stage's axes, from their mark
static void shot_aim(int shot, int r, const float p[5][3], float at[3])
{
    const CineShot * cs = cine_def(shot, r);
    const float * hand = p[cs->anchor > 3 ? 4 : 3];
    const bool palm = hand[0] != 0 || hand[1] != 0 || hand[2] != 0;
    // the singer's chest shots aim at the head: arms up and leaning back, a chest-centred frame cut the top of the head off
    const bool head = r == 1 && cs->anchor == 1;
    memcpy(at, p[head ? 0 : cs->anchor > 2 ? 1 : cs->anchor], 12);
    at[1] += head ? -0.12f : cs->up;
    if (shot == CS_NECK && r >= 2) {
        // the neck shot: between the chest and the fret hand, so the fingers at work are in it (aimed at the chest, the
        // hand was off the edge of the picture)
        for (int c = 0; c < 3 && palm; c++)
            at[c] += (p[3][c] - at[c]) * 0.68f;
        // and the head kept in it: the aim lands 40% down, so a head more than a third of the picture above the aim was
        // cut by its top (solos: the guitar held high, the aim at the hips)
        const float room = (cs->sy - 0.12f) * 0.5f * (cs->vis0 + cs->vis1);
        if (p[0][1] - at[1] > room)
            at[1] = p[0][1] - room;
    }
    if (cs->anchor > 2 && palm) {
        // right on the hand, the way World Tour cuts in on the board, or on the drums
        memcpy(at, hand, 12);
        at[1] += cs->up;
    }
}

// One of our own shots aimed, from where they were last drawn, before anything of the frame is. It was found as they were
// drawn, after the camera was set and the venue drawn: a cut's first frame stood by the last shot's aim (the picture framed
// about somebody who wasn't there), and the room swam a frame behind whoever it was on
static void own_aim(void)
{
    const int r = G.cine_who;
    G.aim_set = false;
    if (!G.venue3d || wt_track_cam() || G.cine_real >= 0 || r < 0 || r > 3 || G.cine_shot < 0 || G.cine_shot == CS_LINE ||
        old_cut_aim() || G.live_t[r] < G.t - 0.5 || G.live_t[r] > G.t + 0.5)
        return;
    float mk[3], p[5][3];
    cine_mark(r, mk);
    for (int c = 0; c < 3; c++) {
        p[0][c] = G.live_ends[r][0][c] - mk[c], p[1][c] = G.live_chest[r][c] - mk[c];
        p[2][c] = G.live_ends[r][1][c] - mk[c];
        p[3][c] = p[4][c] = 0;
    }
    for (int h = 0; h < 2; h++) {
        const float * q = h ? G.live_pick[r] : G.live_palm[r];
        for (int c = 0; c < 3 && (q[0] != 0 || q[1] != 0 || q[2] != 0); c++)
            p[3 + h][c] = q[c] - mk[c];
    }
    float at[3];
    if (r) {
        // The camera's round where they face (a moment turns the guitarist to the drummer: his back, and the guitar behind
        // it), if the room lets it stand there. Settled at the cut; whoever turns away for a while is walked round to
        const CineShot * cs = cine_def(G.cine_shot, r);
        const float mid = -G.cine_side * (cs->yaw0 + cs->yaw1) * 0.5f * 3.14159265f / 180;
        float f = remainderf(G.live_yaw[r], 6.2831853f);
        f = fabsf(f) < 0.12f ? 0 : f < -1.4f ? -1.4f : f > 1.4f ? 1.4f : f;
        while (f != 0 && !cine_open_at(r, mid + f))
            f = fabsf(f) < 0.3f ? 0 : f * 0.6f;
        if (G.cine_fade >= 1)
            G.cine_face = f, G.turned_t = 0;
        else {
            const float off = fabsf(f - G.cine_face);
            if (off < 0.12f)
                G.turned_t = 0;
            else if (off > 0.7f && G.turned_t <= 0)
                G.turned_t = G.t > 0.001 ? G.t : 0.001;
            if (cs->anchor > 2 && r >= 2)
                G.cine_face += (f - G.cine_face) * ease(0.045f);        // (a neck seen from the side it isn't facing is a stick: round with it)
            else if (G.turned_t > 0 && G.t - G.turned_t > 0.5)
                G.cine_face += (f - G.cine_face) * ease(0.02f);
        }
    } else
        G.cine_face = 0;
    shot_aim(G.cine_shot, r, (const float (*)[3])p, at);
    // (close on a hand; and lost even so - the guitar thrown up, or round the back of them - it's time for another shot: hand_lost)
    const CineShot * now = cine_def(G.cine_shot, r);
    static double aim_for = -1;         // (the cut this aim's settled for)
    const bool cut = G.cine_fade >= 1 || aim_for != G.cine_t0 + r * 1e6 + G.cine_shot * 1e4, on_hand = now->anchor > 2 && r >= 2;
    aim_for = G.cine_t0 + r * 1e6 + G.cine_shot * 1e4;
    const float vis = 0.5f * (now->vis0 + now->vis1);
#ifndef __vita__
    if (old_ride()) {
        const float follow = ease(now->anchor > 2 ? 0.26f : 0.06f);
        for (int c = 0; c < 3; c++)
            G.cine_aim[c] = cut ? at[c] : G.cine_aim[c] + (at[c] - G.cine_aim[c]) * follow;
        G.aim_set = true;
        return;
    }
#endif
    if (on_hand && G.live_gtr_ok[r]) {
        // The lens rides on the instrument, turned to where the hand is along it, and glides up and down the neck after that. It was on the hand itself, a
        // few frames behind: whoever swayed or walked slid through the picture by more than its height every second, and the whole of it shook with the
        // strumming ("the hand close ups dont properly follow the guitarist movement")
        const float * h = now->anchor == 4 ? p[4] : p[3], (*g)[3] = G.live_gtr[r];
        float ll = 1e-6f, s = 0, far_ = 0, seen = 0;
        for (int c = 0; c < 3; c++) {
            const float ax = g[1][c] - g[0][c];
            ll += ax * ax, s += (h[c] - (g[0][c] - mk[c])) * ax;
        }
        s /= ll;
        s = s < -0.15f ? -0.15f : s > 1.05f ? 1.05f : s;
        G.cine_s = cut ? s : G.cine_s + (s - G.cine_s) * ease(now->anchor == 4 ? 0.04f : 0.09f);
        for (int c = 0; c < 3; c++) {
            at[c] = g[0][c] - mk[c] + (g[1][c] - g[0][c]) * G.cine_s + (c == 1 ? now->up : 0);
            far_ += (h[c] - at[c]) * (h[c] - at[c]);
        }
        const float yw = -G.cine_side * (now->yaw0 + now->yaw1) * 0.5f * 3.14159265f / 180 + G.cine_face, pt = (now->pitch0 + now->pitch1) * 0.5f * 3.14159265f / 180;
        seen = g[2][0] * sinf(yw) * cosf(pt) + g[2][1] * sinf(pt) + g[2][2] * cosf(yw) * cosf(pt);
        const float reach = (now->anchor == 4 ? 0.62f : 0.46f) * (cut ? 0.7f : 1);         // (a strumming arm swings wide of the strings. As it's cut to: with room to spare)
        if (far_ > reach * reach * vis * vis || seen < -0.05f)
            G.fret_bad_t = G.t;
#ifndef __vita__
        if (getenv("GHV_FOLLOWLOG") && G.fret_bad_t == G.t)
            fprintf(stderr, "handlost t%.3f shot %d who %d: %.2f of the picture off, seen %.2f\n", G.t, G.cine_shot, r, sqrtf(far_) / vis, seen);
#endif
    }
    // Followed as an operator who's learnt how fast they're going does: what the aim is off by corrects where it is, and a little how it's moving. Chasing the
    // place alone, it was always as far behind as they were quick
    static float ra = 0.7f, rb = 0.06f;
#ifndef __vita__
    static bool asked;
    if (!asked && getenv("GHV_RIDE"))
        sscanf(getenv("GHV_RIDE"), "%f %f", &ra, &rb);      // tests: how close a hand's lens keeps to its instrument, a body's to them
    asked = true;
#endif
    const float a_ = ease(on_hand ? ra : rb), b_ = a_ * a_ / (2 - a_), f_ = G.fstep > 0.01f ? G.fstep : 0.01f;
    float off = 0;
    for (int c = 0; c < 3; c++) {
        const float guess = G.cine_aim[c] + G.cine_vel[c] * f_, e = at[c] - guess;
        off += (at[c] - G.cine_aim[c]) * (at[c] - G.cine_aim[c]);
        G.cine_aim[c] = cut ? at[c] : guess + e * a_;
        G.cine_vel[c] = cut ? 0 : G.cine_vel[c] + e * b_ / f_;
    }
    if (on_hand && !cut && off > 0.30f * 0.30f * vis * vis)
        G.fret_bad_t = G.t;
    G.aim_set = true;
}

// At a cut, whoever's to do something else from it on is posed for it before the camera's aimed: at where they were it found nobody - a close-up of a hand that had gone, a shot for one frame - and
// so is the shot that takes that one's place
// ---- Whether a shot's any good. World Tour's were made for its own band on its own stage, ours for people standing on their marks: one of them bent over behind the highway's far end, the drummer
// in a corner under the score and a wall in the middle, four seconds of the back of a singer's head ("rework camera and closeups overall" - the user). So each is looked at as it's cut to, with
// everybody where they are: their head and their hands, if they're in the clear, and whether they look our way; and where it's poor every other way of filming them is tried

// how much of a place in the picture is in the clear: off its edges, or behind the highway and what's written beside it, none
static float pic_clear(float x, float y)
{
    float k = clamp01(fminf(fminf(x - 8, SCREEN_W - 8 - x) / 40, fminf(y - 22, SCREEN_H - 12 - y) / 30));
    if (k > 0 && y > 228 && !G.vocal && !G.view_mode && !duo.on) {
        float half = 34 + (y - 228) * 0.74f;
        if (y > 268 && y < 388)
            half = fmaxf(half, 236);            // (the score and the clock, either side of it)
        k *= clamp01((fabsf(x - SCREEN_W / 2) - half) / 26);
    }
    return k;
}

// what's to be seen of r in a picture, 0 to 1. The lens (cam) is at a place on the stage (at) as cine_target has it; hands: it's a shot of a hand
static float shot_worth(int r, const Band3DDraw * cam, const float at[3], bool hands)
{
    if (r < 0 || r > 3 || !G.band[r] || !G.band3d[r] || G.live_t[r] < G.t - 1 || G.live_t[r] > G.t + 0.5)
        return 0;
    float p[3], x, y, ppm, eye[3], ax[3][3];
    #define SEEN(q, up) (p[0] = (q)[0] - at[0], p[1] = (q)[1] + (up) - at[1], p[2] = (q)[2] - at[2], band3d_screen(cam, p, &x, &y, &ppm))
    const float * head = G.live_ends[r][0], * hand[2] = {G.live_palm[r], G.live_pick[r]};
    if (hands) {
        float best = 0;
        for (int h = 0; h < 2; h++)
            if (SEEN(hand[h], 0) && ppm > 0)
                best = fmaxf(best, pic_clear(x, y) * clamp01(1.35f - fabsf(x - SCREEN_W / 2) / 420));
        return best;
    }
    if (!SEEN(head, 0.05f))
        return 0;
    const float tall = 0.27f * ppm, face = pic_clear(x, y), top = SEEN(head, 0.17f) ? pic_clear(x, y) : 0;
    // (a head lower than a sixteenth of the picture's nobody's portrait, one over half of it is a chin)
    const float size = clamp01((tall - 12) / 18) * clamp01((330 - tall) / 90);
    band3d_cam_axes(cam, ax[0], ax[1], ax[2]);
    float way = 0, l = 0;
    for (int c = 0; c < 3; c++)
        eye[c] = at[c] - cam->pos[c] + ax[2][c] * cam->cam_dist - head[c], l += eye[c] * eye[c];
    l = sqrtf(l) + 1e-4f;
    const float * look = G.live_face[r];
    const bool known = look[0] != 0 || look[1] != 0 || look[2] != 0;
    for (int c = 0; c < 3; c++)
        way += look[c] * eye[c] / l;
    const float toward = known ? clamp01((way + 0.15f) / 0.75f) : 0.6f;
    float work = 0;
    int n = 0;
    for (int h = 0; h < 2; h++) {
        if (hand[h][0] == 0 && hand[h][1] == 0 && hand[h][2] == 0)
            continue;
        work += SEEN(hand[h], 0) ? pic_clear(x, y) : 0, n++;
    }
    work = n ? work / n : 0.7f;
    const float o = r == 1 ? 0.62f * face * (0.5f + 0.5f * top) + 0.38f * toward : r ? 0.46f * face * (0.5f + 0.5f * top) + 0.32f * work + 0.22f * toward
                                                                                  : 0.62f * face * (0.5f + 0.5f * top) + 0.28f * work + 0.10f * toward;     // (he looks at his drums)
    #undef SEEN
    return o * (0.35f + 0.65f * size) * (face < 0.05f ? 0.35f : 1);
}

// the shot that's set, framed as it'll be, and what it's worth
static float shot_try(double beat)
{
    G.cine_fade = 1;
    own_aim();
    const bool hands = !wt_track_cam() && G.cine_real < 0 && cine_def(G.cine_shot, G.cine_who)->anchor > 2;
    if (hands && G.cine_who >= 2 && G.fret_bad_t == G.t)
        return 0;
    float at[3];
    const CineCam c = cine_cam(beat);
    cine_target(at);
    const Band3DDraw cam = {.cx = c.cx, .cy = c.cy, .ppm = c.ppm, .cam_yaw = c.yaw, .cam_pitch = c.pitch, .cam_dist = c.dist, .cam_roll = c.roll};
    return shot_worth(G.cine_who, &cam, at, hands);
}

static bool shot_doctor(double beat)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NODOCTOR") != NULL || getenv("GHV_CINE") != NULL || getenv("GHV_SHOTFILE") != NULL;       // tests: the shots as they come
    if (off)
        return false;
#endif
    const int r = G.wt && G.wtv_ok && wt_track_cam() ? G.wtv.a.look : G.cine_who;
    if (r < 0 || r > 3 || G.cine_shot < 0 || G.cine_shot == CS_LINE || G.cine_real >= 0 || plat_below() > 0 || cfg.still_camera || cfg.stage_only || cfg.band_pictures)
        return false;                           // (of nobody in particular: the stage)
    const bool track = wt_track_cam();
    const int was_who = G.cine_who, was_shot = G.cine_shot;
    const float was_side = G.cine_side;
    G.cine_who = r;
    const float worth = shot_try(beat);
    G.cine_who = was_who;
    // (World Tour's of the stage are that, whoever they turn with: from behind the band onto the crowd, along the front, from the back of the floor)
    if (track && !(G.wtv.note >= 8 && G.wtv.note <= 26) && !(G.wtv.note >= 33 && G.wtv.note <= 38)) {
        cine_cam(beat);
        return false;
    }
    if (track) {
        float x, y, ppm, at[3];
        const CineCam c = cine_cam(beat);
        cine_target(at);
        const Band3DDraw cam = {.cx = c.cx, .cy = c.cy, .ppm = c.ppm, .cam_yaw = c.yaw, .cam_pitch = c.pitch, .cam_dist = c.dist, .cam_roll = c.roll};
        const float p[3] = {G.live_ends[r][0][0] - at[0], G.live_ends[r][0][1] - at[1], G.live_ends[r][0][2] - at[2]};
        if (!band3d_screen(&cam, p, &x, &y, &ppm) || ppm * 0.27f < 21)
            return false;
    }
    static int turn;
#ifndef __vita__
    static int say = -1;
    if (say < 0)
        say = getenv("GHV_SINGLOG") != NULL;
    if (say && worth >= 0.56f)
        fprintf(stderr, "worth %.4f %.2f shot %d who %d%s\n", G.t, worth, was_shot, r, track ? " its own" : "");
#endif
    if (worth >= 0.56f)
        return false;
    // every other way: ours of them from either side
    static const int8_t axe[5] = {CS_PLAY, CS_NECK, CS_MEDIUM, CS_WAIST, CS_HERO}, sing[4] = {CS_FACE, CS_MEDIUM, CS_WAIST, CS_HERO};
    float best = worth + 0.10f, best_side = 0;
    int best_shot = -1, best_kit = -1;
    turn++;
    G.cine_who = r, G.cine_ours = true;
    const double len = G.cine_len;
    G.cine_len = 8;
    for (int i = 0, n = r ? r == 1 ? 8 : 10 : KIT_SHOTS + 2; i < n; i++) {
        const float side = r ? i & 1 ? 1 : -1 : i < KIT_SHOTS ? -1 : 1;
        const int shot = r ? r == 1 ? sing[i / 2] : axe[i / 2] : CS_DRUMS;
        kit_pick = r ? -1 : i < KIT_SHOTS ? i : i == KIT_SHOTS ? 0 : 2;
        G.cine_shot = shot, G.cine_side = side;
        if (r ? !cine_clear(shot, r, side) : side < 0 ? !kit_clear[kit_pick] : !cine_clear(CS_DRUMS, 0, 1))
            continue;
        // (a little for the ones that show most of them, and for another than the last time)
        const float o = shot_try(beat) + (r && i < 4 ? 0.03f : 0) + ((i + turn) % n == 0 ? 0.03f : 0);
        if (o > best)
            best = o, best_shot = shot, best_side = side, best_kit = kit_pick;
    }
#ifndef __vita__
    if (say)
        fprintf(stderr, "worth %.4f %.2f shot %d who %d%s: %s %d side %.0f kit %d, %.2f\n", G.t, worth, was_shot, r, track ? " its own" : "", best_shot < 0 ? "nothing better" : "ours", best_shot, best_side, best_kit, best);
#endif
    if (best_shot < 0) {
        G.cine_ours = false, kit_pick = -1, G.cine_shot = was_shot, G.cine_who = was_who, G.cine_side = was_side, G.cine_len = len;
        G.cine_fade = 1;
        own_aim();
        cine_cam(beat);
        return false;
    }
    G.cine_shot = best_shot, G.cine_side = best_side, kit_pick = best_kit;
    held = best_shot, held_who = r, held_side = best_side;      // (till World Tour's next)
    G.cine_fade = 1;
    own_aim();
    cine_cam(beat);
    return true;
}

// and one that's gone bad while it's on - they've turned away, or walked behind the highway - with a while of it still to come: another way of filming them, as a cut
static void shot_watch(double beat)
{
    static double poor;                 // (since when)
    static unsigned n;
    if (pic.t == G.t || G.t < poor)
        poor = 0;
    if (++n % 6 || !G.venue3d || !G.marks || G.cine_shot < 0 || !fx_cam_ok || G.paused || G.t - pic.t < 1.1 || pic.next - G.t < 1.3)
        return;
    const bool track = wt_track_cam();
    if (track && !(G.wtv.note >= 8 && G.wtv.note <= 26) && !(G.wtv.note >= 33 && G.wtv.note <= 38))
        return;
    const int r = track ? G.wtv.a.look : G.cine_who;
    if (r < 0 || r > 3 || G.cine_shot == CS_LINE || G.cine_real >= 0)
        return;
    static const float here[3] = {0, 0, 0};
    const float worth = shot_worth(r, &fx_cam, here, !track && cine_def(G.cine_shot, G.cine_who)->anchor > 2);
    if (worth > 0.26f)
        poor = 0;
    else if (poor == 0)
        poor = G.t;
    else if (G.t - poor > 0.8) {
        poor = 0;
        const double was = G.cine_t0;
        G.cine_t0 = beat;
        if (shot_doctor(beat))
            cut_watch();
        else
            G.cine_t0 = was;
    }
}

static void band_first(double beat, bool solo)
{
    if (!G.venue3d || !G.marks || G.cine_shot < 0 || G.fr.off)
        return;
    band_dry = true;
    band3d_dry(true);
    draw_band(beat);
    band3d_dry(false);
    band_dry = false;
    if (wt_track_cam()) {
        wt_aim_cut();
        wt_frame();
    } else {
        own_aim();
        if (G.fret_bad_t == G.t) {
            cine_direct(beat, solo);
            cut_watch();
        }
    }
    if (shot_doctor(beat))
        cut_watch();
}

// tests: the band lit and smoked as it was, whatever the place round them
static bool pasted(void)
{
#ifndef __vita__
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_PASTED") != NULL;
    return on;
#else
    return false;
#endif
}

// how much of its light the room keeps under what's laid over it this frame (a close shot's is taken down): the band goes with it
static float room_over = 1;
static double stage_beat = 0.5;          // how long a beat is now (draw_band's)
static float kit_thump(double beat, double beat_len);
static struct { bool on; float yaw, pitch; } smoke_front;

// the smoke's colour, layer i of it (in Star Power the rig's nearly white, and so was this: grey milk over the whole stage, its blacks gone. A deep blue then)
static void smoke_colour(int i, float out[3])
{
    static const float deep[3] = {0.07f, 0.22f, 0.62f};
    const float * lit = i == 1 ? G.light_col : G.key_col, f = sp_old_veil() ? 0 : 0.8f * G.fountain;
    for (int c = 0; c < 3; c++)
        out[c] = lit[c] + (deep[c] - lit[c]) * f;
}

static void smoke_layer(int i, float yaw, float pitch, const Sprite * dot, float k)
{
    const float w = SCREEN_W * (1.1f + 0.25f * i), h = SCREEN_H * (0.8f + 0.2f * i);
    const float x = SCREEN_W * (0.5f + 0.28f * sinf((float)G.t * (0.07f + 0.03f * i) + i * 2.1f)) - yaw * 400;
    const float y = SCREEN_H * (0.42f + 0.1f * i) - pitch * 300;
    const float a = sp_old_veil() ? 0.15f + 0.08f * G.band_loud + (G.sp_active ? 0.05f : 0) : (0.15f + 0.08f * G.band_loud) * (1 - 0.45f * G.fountain);
    float col[3];
    smoke_colour(i, col);
#ifndef __vita__
    if (ls_ready() && !cfg.light_fx)
        k *= 0.45f;                     // (cine_air's banks hang where the lamps are; this lies over all of it, and greys the dark)
#endif
    gfx_sprite(dot, x - w / 2, y - h / 2, w, h, col3(col, a * k));
}

// the smoke's last layer, over the band
static void draw_smoke_front(void)
{
    const Sprite * dot = atlas_get(res.stage, "dot");
    if (!smoke_front.on || !dot)
        return;
    smoke_front.on = false;
    gfx_2d();
    gfx_blend(BLEND_ADD);
    smoke_layer(2, smoke_front.yaw, smoke_front.pitch, dot, 0.5f);
    gfx_blend(BLEND_ALPHA);
}

// (those of stagefx.c, as things are)
static bool stage_fx(const Band3DDraw * cam, StageFx * f)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOSTAGEFX") != NULL;      // tests: none of them
    if (off)
        return false;
#endif
    if (!G.venue3d || cfg.light_fx || stage_place.of != G.venue3d || vita_lite > 2)
        return false;
    memset(f, 0, sizeof(*f));
    f->cam = cam, f->at = &stage_place, f->t = G.t, f->calm = cfg.flashes != 0;
    f->dot = atlas_get(res.stage, "dot"), f->paper = atlas_get(res.stage, "confetti"), f->smoke = f->dot;
    memcpy(f->air, G.stage_col, sizeof(f->air));
    static Sprite puff[4];
    if (fire_tex) {
        for (int i = 0; i < 4; i++)
            puff[i] = (Sprite){fire_tex, (i & 1) * 0.5f, (i >> 1) * 0.5f, (i & 1) * 0.5f + 0.5f, (i >> 1) * 0.5f + 0.5f, 64, 64};
        f->fire = puff;
    }
#if defined(__vita__) || defined(GHV_ES) || defined(__EMSCRIPTEN__)
    f->small = true;
#else
    f->small = vita_lite > 0;
#endif
    return true;
}

static void draw_cine_back(double beat, float pulse)
{
    room_over = 1, smoke_front.on = false;
    own_aim();
    CineCam c = cine_cam(beat);
    stage_k_test();
    if (G.venue3d) {
        float at[3], lit[3];
        cine_target(at);
#ifndef __vita__
        if (getenv("GHV_CUTLOG"))
            plat_log("cam t %.3f key %.4f yaw %.3f pitch %.3f dist %.2f at %.2f %.2f %.2f", G.t, G.cam_key, c.yaw, c.pitch, c.dist, at[0], at[1], at[2]);
#endif
        Band3DDraw cam = {.cx = c.cx, .cy = c.cy, .ppm = c.ppm, .cam_yaw = c.yaw, .cam_pitch = c.pitch, .cam_dist = c.dist, .cam_roll = c.roll,
                          .pos = {-at[0], -at[1], -at[2]}};
        fx_cam = cam;
        fx_cam_ok = true;
        bool night = venue3d_disc(G.venue3d);      // the disc's own venue: World Tour's dark, the show's colour on it
        for (int i = 0; i < 3; i++)
            lit[i] = night ? 0.22f + 0.42f * G.stage_col[i] : fminf(1.25f, 0.55f + 0.6f * G.stage_col[i]);
        if (ls_ready()) {
            // World Tour's own lightshow: the mood the song's look is, its snapshots stepped on its keyframes, the
            // snapshots of how well the band's playing
            static const int mood[] = {[CUE_NONE] = LS_WASH, [CUE_VERSE] = LS_EXPOSITION, [CUE_CHORUS] = LS_CLIMAX,
                                       [CUE_COOL] = LS_PRELUDE, [CUE_WARM] = LS_WASH, [CUE_DISCHORD] = LS_TENSION,
                                       [CUE_STOMP] = LS_FLARE, [CUE_HARMONY] = LS_RESOLUTION, [CUE_FRENZY] = LS_CLIMAX,
                                       [CUE_SILHOUETTE] = LS_SILHOUETTE, [CUE_SILHOUETTE_SPOT] = LS_SILHOUETTE,
                                       [CUE_SEARCH] = LS_RISING, [CUE_STROBE_SLOW] = LS_STROBE, [CUE_STROBE_FAST] = LS_STROBE,
                                       [CUE_BLACK_SLOW] = LS_BLACKOUT, [CUE_BLACK_FAST] = LS_BLACKOUT,
                                       [CUE_BLACK_SPOT] = LS_BLACKOUT, [CUE_BRE] = LS_CLIMAX, [CUE_INTRO] = LS_INTRO};
            ls_song_for(G.song);
            int sm = G.show_mode, m = sm >= 0 && sm < (int)(sizeof(mood) / sizeof(mood[0])) ? mood[sm] : LS_WASH;
            if (sm == CUE_NONE)
                m = G.t < G.intro_end ? LS_INTRO : G.t > G.last_note_end ? LS_RESOLUTION : LS_WASH;
            int q = G.rock < 0.33f ? 0 : G.rock < 0.66f ? 1 : 2;
            int own_m, own_step;
            bool own_strobe;
            ls_pace(stage_beat);
            if (ls_song_at(G.t, &own_m, &own_step, &own_strobe)) {
                // the song is one of World Tour's: its own show, note for note
                ls_update(G.t, own_m, own_step, q);
                ls_strobe(own_m != LS_STROBE || own_strobe);
            } else {
                ls_update(G.t, m, G.show_step, q);
                // a strobe: its snapshot flashing on the sixteenths (eighths for a slow one), dark between
                double div = sm == CUE_STROBE_SLOW ? 2 : 4;
                ls_strobe(m != LS_STROBE || fmod(beat * div, 1) < 0.5);
            }
            // its ambient light added to the venue's own, which stays as the disc lit it (World Tour's night)
            float amb[3] = {0, 0, 0};
            if (night)
                ls_ambient(amb);
            // (the show's coloured light reaching the room, against the room's own: at 0.12/0.85 every venue was one flat
            // grey-brown, the light show hardly on it - World Tour's rooms are dark and lit hard in the show's colours)
            // (0.15 was too little - the user: "on stage lighting is too weak": the show's colour now reaches the
            // stage and the band harder, still under the 0.35 that washed everything one colour)
            float ak = 0.23f, lk = 1.0f;       // (0.35/0.7 washed the whole room in the show's green)
#ifndef __vita__
            if (getenv("GHV_AMBK"))     // tests: "ambient light" weights
                sscanf(getenv("GHV_AMBK"), "%f %f", &ak, &lk);
            {
                static double said;
                if (getenv("GHV_AMBLOG") && G.t - said > 2) {
                    said = G.t;
                    plat_log("amb %.2f %.2f %.2f at %.1f", amb[0], amb[1], amb[2], G.t);
                }
            }
#endif
            // (World Tour's Star Power snapshots are near white and three times the show's usual light: added on as
            // they are, the whole room went white behind them - "the lighting is all fucked". Held to the show's
            // usual brightest, its colour kept)
            {
                float mx = fmaxf(amb[0], fmaxf(amb[1], amb[2])), cap = 0.6f;
#ifndef __vita__
                if (getenv("GHV_AMBCAP"))
                    cap = (float)atof(getenv("GHV_AMBCAP"));      // tests: 99, as before
#endif
                if (mx > cap)
                    for (int i = 0; i < 3; i++)
                        amb[i] *= cap / mx;
            }
            for (int i = 0; night && i < 3; i++)
                amb[i] *= ak, lit[i] = lk;
            room_lamp_light(amb, lit);
            // a Star Power strike's light thrown over the room
            static const float bolt[3] = {0.30f, 0.42f, 0.75f};
            // and the jets', warm, over everything near them
            static const float fire[3] = {0.46f, 0.21f, 0.06f};
            const float burn = pyro_light() * 0.75f;
            for (int i = 0; i < 3; i++)
                amb[i] += bolt[i] * G.tesla_flash * 1.1f + fire[i] * burn;
            venue3d_ambient(amb);
#ifndef __vita__
            if (getenv("GHV_LIGHTLOG")) {       // tests: the room's light, frame by frame (what comes and goes within a few of them is a blink)
                const LsBeam * bm;
                const int nb = ls_beams(&bm);
                float bl = 0, ll = 0;
                for (int i = 0; i < nb; i++)
                    bl += bm[i].col[0] + bm[i].col[1] + bm[i].col[2];
                for (int i = 0; i < ls_light_count(); i++) {
                    float p_[3], c_[3], a0_, a1_;
                    int ty_;
                    if (ls_light(i, p_, c_, &a0_, &a1_, &ty_))
                        ll += c_[0] + c_[1] + c_[2];
                }
                fprintf(stderr, "light %.4f room %.3f beams %.3f lamps %.3f bolt %.3f fire %.3f snap %d mood %d strobe %.3f flare %.3f\n", G.t, amb[0] + amb[1] + amb[2], bl, ll, G.tesla_flash, pyro_light(), ls_snap_now(),
                        G.show_mode, G.t - G.strobe_t < 0.36 ? 1.0 : 0.0, G.t - G.flare_t < 3 ? 1.0 : 0.0);
            }
#endif
        } else {
            static const float none[3] = {0, 0, 0};
            venue3d_ambient(none);
        }
        shade_picture();
        // a close shot: the room behind them out of focus and its lights glowing, as World Tour's lens has it. The
        // venue is drawn at half the screen's size into a picture (fewer pixels than drawing it sharp: cheaper, the
        // Vita too), laid over the screen softened, its bright parts spread a little further
        static Tex * soft_tex;
        static bool soft_failed;
        // (off: the room behind a close-up drawn as it is, sharp - the soft one read as the background disappearing.
        // GHV_SOFT tests it)
        bool soft = false;
#ifndef __vita__
        soft = getenv("GHV_SOFT") && cine_is_close() && !cfg.light_fx && !soft_failed;
#endif
#ifndef __vita__
        if (getenv("GHV_NOSOFT"))
            soft = false;
#endif
        if (soft && !soft_tex && !(soft_tex = gfx_target_new(512, 256)))
            soft_failed = true, soft = false;
        if (soft && !gfx_target_begin(soft_tex))
            soft = false;
        if (soft)
            gfx_2d();
        // World Tour's bloom (Default_tod_manager: bloom2, materialfilter 1, subtract 0.2, colormodulate 5, thickness
        // 40): only what lights itself - the beams, fires, lit signs, screens, the lightning - its light spread round
        // it and added on. Drawn first, small (256 x 128: half its blur is the picture's own softness), its walls
        // only hiding what's behind them; laid over the venue once that's drawn. The Vita lets it go first when
        // frames run long
        static Tex * bloom_tex;
        static bool bloom_failed;
#ifdef __vita__
        bool bloom = !soft && !cfg.light_fx && vita_lite < 1 && !bloom_failed;
#else
        // (elsewhere its four extra blurred passes go first, at level 1, the glow itself only at 2)
        bool bloom = !soft && !cfg.light_fx && vita_lite < 2 && !bloom_failed;
#endif
#ifndef __vita__
        if (getenv("GHV_NOBLOOM"))
            bloom = false;
#endif
        if (bloom && !bloom_tex && !(bloom_tex = gfx_target_new(256, 128)))
            bloom_failed = true, bloom = false;
        if (bloom && gfx_target_begin(bloom_tex)) {
            gfx_2d();
            band3d_begin(true);
            venue3d_time(G.t);
            venue3d_bloom(true);
            { int dc0_ = gfx_draw_calls(); venue3d_draw(G.venue3d, &cam, lit); dc_tally(0, gfx_draw_calls() - dc0_); }
            cine_beams(&cam);
            // (Star Power: the room's already lit up by its own show, and the bolts carry their own glow. Doubled twice
            // with them in, with nothing taken off first as World Tour's is, half the screen went white - the user:
            // "the lightning is all fucked". Then once, and the bolts left out)
            bool spb = G.sp_active;
#ifndef __vita__
            if (getenv("GHV_SPBLOOM"))
                spb = false;        // tests: Star Power's bloom as before
#endif
            if (!spb)
                draw_tesla(&cam);
            venue3d_bloom(false);
            band3d_end();
            gfx_2d();
            // its colour modulated up (World Tour's x5, less its 0.2 taken off first: twice doubled here)
            gfx_blend(BLEND_DOUBLE);
            gfx_rect(0, 0, SCREEN_W, SCREEN_H, WHITE);
            if (!spb)
                gfx_rect(0, 0, SCREEN_W, SCREEN_H, WHITE);
            gfx_blend(BLEND_ALPHA);
            // the haze in the beams, into this small picture: it's soft all through, and over the whole of a big one it was half as much again as
            // everything else on the stage. The walls hide it as they do the light (their depth's still here)
            band3d_begin(false);
            cine_air(&cam);
            band3d_end();
            gfx_2d();
            gfx_target_end(bloom_tex);
            gfx_2d();
        } else
            bloom = false;
        // and its spread worked out small too: thirteen layers of it, each over all of the screen, are one
        static Tex * spread_tex;
        static bool spread_failed;
        bool spread = bloom && !spread_failed;
        if (spread && !spread_tex && !(spread_tex = gfx_target_new(256, 128)))
            spread_failed = true, spread = false;
#ifndef __vita__
        if (getenv("GHV_NOSPREAD"))
            spread = false;             // tests: each over the screen, as before
#endif
        if (spread && gfx_target_begin(spread_tex)) {
            gfx_over_hold(true);
            gfx_2d();
            gfx_blend(BLEND_ALPHA);
            gfx_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 255));
            bloom_spread(bloom_tex);
            gfx_blend(BLEND_ALPHA);
            gfx_target_end(spread_tex);
            gfx_over_hold(false);
            gfx_2d();
        } else
            spread = false;
        // the night behind everything
        gfx_rect_grad(-gfx_over_x(), -gfx_over_y(), SCREEN_W + 2 * gfx_over_x(), SCREEN_H + 2 * gfx_over_y(), RGBA((int)(14 * lit[0]), (int)(12 * lit[1]), (int)(26 * lit[2]), 255), RGBA(4, 3, 8, 255));
#ifndef __vita__
        if (getenv("GHV_NEAR"))
            band3d_near((float)atof(getenv("GHV_NEAR")));       // (a test: the lens' near clip)
#endif
        band3d_begin(true);
        venue3d_time(G.t);
        venue3d_kick(kit_thump(beat, stage_beat));
        { int dc0_ = gfx_draw_calls(); venue3d_draw(G.venue3d, &cam, lit); dc_tally(0, gfx_draw_calls() - dc0_); }
        cine_beams(&cam);
        {
            // (the lamps themselves, in the lens)
            const LsBeam * bm;
            StageFx fx;
            const int nb = ls_ready() && !jumbo_on ? ls_beams(&bm) : 0;
            if (nb && stage_fx(&cam, &fx))
                stagefx_glare(&fx, bm, nb, 0.8f + 0.35f * G.band_loud);
        }
        draw_tesla(&cam);
        band3d_end();
        gfx_2d();
        if (bloom) {
            if (spread) {
                const Sprite bs = {spread_tex, 0, 1, 1, 0, spread_tex->w, spread_tex->h};
                gfx_blend(BLEND_ADD);
                gfx_sprite(&bs, 0, 0, SCREEN_W, SCREEN_H, WHITE);
            } else
                bloom_spread(bloom_tex);
            gfx_blend(BLEND_ALPHA);
        }
        if (night && !old_lit() && cine_is_close()) {
            // a close shot: the room behind them a little down, as the follow spot's exposure has it - at the same
            // brightness as the player, they sank into it
            const float ox = gfx_over_x(), oy = gfx_over_y();
            gfx_blend(BLEND_ALPHA);
            const float dark = (pasted() ? stage_k[6] : 46) + (sp_old_veil() ? 0 : 14 * G.fountain);
            gfx_rect(-ox, -oy, SCREEN_W + 2 * ox, SCREEN_H + 2 * oy, RGBA(4, 4, 10, (int)dark));
            room_over = 1 - dark / 255;
        }
        else if (night && !old_lit() && !cfg.light_fx && vita_lite < 1)
            stage_focus(&cam);
        if (soft) {
            gfx_target_end(soft_tex);
            gfx_2d();
            Sprite sp = {soft_tex, 0, 1, 1, 0, soft_tex->w, soft_tex->h};  // (a target's first row is its bottom)
            gfx_blend(BLEND_ALPHA);
            gfx_sprite(&sp, 0, 0, SCREEN_W, SCREEN_H, RGBA(255, 255, 255, 255));
            // softened: the half-size picture again a few pixels off each way, then its light spread wider
            static const float off[4][2] = {{-3.5f, -2}, {3.5f, 2}, {-2, 3.5f}, {2, -3.5f}};
            // (a Vita behind on its frames: the picture as it is, already soft at half size)
#ifdef __vita__
            // (the Vita: the half-size picture once - it's soft already - without the five more screen-wide blends: its
            // fill rate was the close-ups' whole cost)
            const bool more = false;
#else
            const bool more = vita_lite < 1;
#endif
            for (int i = 0; more && i < 4; i++)
                gfx_sprite(&sp, off[i][0], off[i][1], SCREEN_W, SCREEN_H, RGBA(255, 255, 255, 255 / (i + 2)));
            if (more) {
                gfx_blend(BLEND_ADD);
                float g = 0.22f + 0.1f * G.band_loud, gw = SCREEN_W * 1.04f, gh = SCREEN_H * 1.04f;
                gfx_sprite(&sp, (SCREEN_W - gw) / 2, (SCREEN_H - gh) / 2, gw, gh, RGBA(255, 255, 255, (int)(255 * g)));
                gfx_blend(BLEND_ALPHA);
            }
        }
        if (!cfg.light_fx) {
            // the rig's lamps as a lens sees them: a few soft discs high up, in the show's colours
            const Sprite * dot = atlas_get(res.stage, "dot");
            gfx_blend(BLEND_ADD);
            // (World Tour's own shots on its own venue: its rig's beams are the venue's light volumes, drawn with
            // it; the soft lamps and the swept beams here stood in for them)
            for (int i = 0; i < (G.wt ? 0 : 5); i++) {
                uint32_t k = (uint32_t)(i * 2654435761u + G.cine_slot * 40503u);
                float bx = (float)(k >> 8 & 1023) / 1023 * (SCREEN_W + 300) - 150 - c.yaw * 700;
                float by = 10 + (float)(k >> 18 & 255) / 255 * 120 - c.pitch * 300;
                float size = 60 + (float)(k >> 4 & 63) * 1.4f, tw = 0.5f + 0.5f * sinf((float)G.t * (1.3f + i * 0.37f) + i);
                float a = 0.07f + 0.10f * tw + 0.12f * pulse * G.band_loud;
                gfx_sprite(dot, bx - size / 2, by - size / 2, size, size, col3(i % 3 ? G.key_col : G.light_col, a));
            }
            // the rig's beams through the haze, sweeping on the beat (a fan of them in Star Power and when it's loud),
            // and a low wash of haze lit by them: the stage behind a close shot was standing still
            const float uvq[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            int beams = G.wt ? 0 : G.sp_active ? 7 : 3 + (int)(3 * G.band_loud);
            float sweep = (float)beat * 3.14159265f / 2;
            for (int i = 0; i < beams; i++) {
                float ox = (i + 0.5f) / beams * (SCREEN_W + 240) - 120 - c.yaw * 520, oy = -30 - c.pitch * 260;
                float ang = sinf(sweep + i * 1.7f) * 0.38f + (i & 1 ? 0.12f : -0.12f), len = 640;
                float tx = ox + sinf(ang) * len, ty = oy + cosf(ang) * len, half0 = 7, half1 = 70 + 40 * G.band_loud;
                float nx = cosf(ang), ny = -sinf(ang);
                float a = (0.18f + 0.14f * pulse * G.band_loud) * (G.sp_active ? 1.4f : 1);
                const float * bc = i % 3 == 1 ? G.light_col : G.key_col;
                uint32_t top = col3(bc, fminf(a, 0.5f)), bottom = col3(bc, 0);
                const float pq[4][3] = {{ox - nx * half0, oy - ny * half0, 0}, {ox + nx * half0, oy + ny * half0, 0},
                                        {tx + nx * half1, ty + ny * half1, 0}, {tx - nx * half1, ty - ny * half1, 0}};
                const uint32_t cq[4] = {top, top, bottom, bottom};
                gfx_tex(NULL);
                if (old_fx()) {
                    gfx_quad(pq, uvq, cq);
                    continue;
                }
                // (haze is thickest through the middle of a beam and nothing at its sides: one flat quad was a hard-edged
                // wedge. A wide faint pair and a narrow one, each bright along its middle)
                for (int w = 0; w < 2; w++) {
                    float k = w ? 0.45f : 1.35f;
                    uint32_t mid = with_alpha(top, w ? 0.5f : 0.75f), none = with_alpha(top, 0);
                    for (int side = -1; side <= 1; side += 2) {
                        const float ph[4][3] = {{ox, oy, 0}, {ox + side * nx * half0 * k, oy + side * ny * half0 * k, 0},
                                                {tx + side * nx * half1 * k, ty + side * ny * half1 * k, 0}, {tx, ty, 0}};
                        const uint32_t ch[4] = {mid, none, none, none};
                        gfx_quad(ph, uvq, ch);
                    }
                }
            }
            gfx_rect_grad(0, SCREEN_H * 0.55f, SCREEN_W, SCREEN_H * 0.45f, col3(G.key_col, 0),
                          col3(G.key_col, 0.05f + 0.07f * G.band_loud));
            if (night) {
                // World Tour's smoke: the stage's haze lit by the rig behind them, in the show's colours, drifting. Two of its three layers behind the
                // band, the last in front of them (draw_band's done): they stand in it
                for (int i = 0; i < (pasted() ? 3 : 2); i++)
                    smoke_layer(i, c.yaw, c.pitch, dot, 1);
                smoke_front.on = !pasted(), smoke_front.yaw = c.yaw, smoke_front.pitch = c.pitch;
            }
            gfx_blend(BLEND_ALPHA);
        }
        return;
    }
    Tex * t = G.venue_blur ? G.venue_blur : G.venue;
    if (t) {
        const Sprite s = sprite_whole(t);
        float z = 1.55f, w = SCREEN_W * z, h = SCREEN_H * z;
        // what's behind them slides the other way as the camera goes round, and rises as it looks up
        float x = (SCREEN_W - w) / 2 - c.yaw * 300 + (c.cx - SCREEN_W / 2) * 0.2f, y = (SCREEN_H - h) / 2 - 40 - c.pitch * 360;
        x = x > 0 ? 0 : x < SCREEN_W - w ? SCREEN_W - w : x;
        y = y > 0 ? 0 : y < SCREEN_H - h ? SCREEN_H - h : y;
        float lit[3];
        for (int i = 0; i < 3; i++)
            lit[i] = fminf(1, 0.42f + 0.62f * G.stage_col[i]);
        gfx_sprite(&s, x, y, w, h, col3(lit, 1));
    } else
        fill_all(RGBA(10, 6, 18, 255));
    if (cfg.light_fx)
        return;
    // the rig's lamps, far out of focus: discs of the show's colours up where the trusses are
    const Sprite * dot = atlas_get(res.stage, "dot");
    gfx_blend(BLEND_ADD);
    for (int i = 0; i < 9; i++) {
        uint32_t k = (uint32_t)(i * 2654435761u + G.cine_slot * 40503u);
        float bx = (float)(k >> 8 & 1023) / 1023 * (SCREEN_W + 400) - 200 - c.yaw * 700;
        float by = 20 + (float)(k >> 18 & 255) / 255 * 190 - c.pitch * 300;
        float size = 70 + (float)(k >> 4 & 63) * 1.6f, tw = 0.5f + 0.5f * sinf((float)G.t * (1.3f + i * 0.37f) + i);
        float a = (0.10f + 0.16f * tw + 0.14f * pulse * G.band_loud) * (i & 1 ? 1 : 0.7f);
        gfx_sprite(dot, bx - size / 2, by - size / 2, size, size, col3(i % 3 ? G.key_col : G.light_col, a));
    }
    gfx_blend(BLEND_ALPHA);
}

// World Tour's audience in a venue of the disc's: GHWT's own people (draw_crowd's) stood on the venue's own floor in
// front of the stage, each facing the band (the camera sees their backs and raised hands), in the song's mood. Where
// they stand is found once a venue: a grid before the band, each spot's floor by a line dropped onto the venue's
// geometry, kept where it's below the stage or past its front. One draw a picture (six), cut out and depth-tested
#define CROWD3D_MAX 96
#define CROWD3D_SPOTS 400
static struct {
    const void * venue;
    int n;
    float at[CROWD3D_SPOTS][3];
} crowd_spots;

static float floor_under(float x, float z, float top, float bottom)
{
#ifndef __vita__
    static int chk = -1;
    if (chk < 0)
        chk = getenv("GHV_FLOORCHK") != NULL;       // tests: beside the halving it replaced
    if (!chk)
#endif
        return venue3d_floor(G.venue3d, x, z, top, bottom);
#ifndef __vita__
    float from[3] = {x, top, z}, to[3] = {x, bottom, z};
    if (!venue3d_blocked(G.venue3d, from, to))
        return venue3d_floor(G.venue3d, x, z, top, bottom) > -1e8f ? (plat_log("floorchk: a floor where there was none"), -1e9f) : -1e9f;
    float lo = bottom, hi = top;
    for (int i = 0; i < 9; i++) {
        float mid = (lo + hi) / 2, end[3] = {x, mid, z};
        if (venue3d_blocked(G.venue3d, from, end))
            lo = mid;               // (it's hit above mid: the floor's higher)
        else
            hi = mid;
    }
    static int n, bad;
    float now = venue3d_floor(G.venue3d, x, z, top, bottom);
    n++;
    if (fabsf(now - lo) > (top - bottom) / 500)
        plat_log("floorchk: %d of %d: %.3f, was %.3f", ++bad, n, now, lo);
    return lo;
#endif
}

static void crowd_find(const float lo[3], const float hi[3])
{
    crowd_spots.venue = G.venue3d;
    crowd_spots.n = 0;
    float mid = (lo[0] + hi[0]) / 2, stage_y = lo[1];
    for (int row = 0; row < 16 && crowd_spots.n < CROWD3D_SPOTS; row++)
        for (int col = -12; col <= 12 && crowd_spots.n < CROWD3D_SPOTS; col++) {
            uint32_t h = (uint32_t)(row * 131 + col + 977) * 2654435761u;
            float x = mid + col * 0.8f + ((h >> 8 & 255) / 255.0f - 0.5f) * 0.45f;
            float z = hi[2] + 1.2f + row * 0.85f + ((h >> 16 & 255) / 255.0f - 0.5f) * 0.4f;
            float fy = floor_under(x, z, stage_y + 2.2f, stage_y - 7);
            if (fy < stage_y - 6.5f)
                continue;                               // no floor (or a pit)
            bool below = fy < stage_y - 0.4f, past = z > hi[2] + 2.2f && fy < stage_y + 0.3f;
            if (!below && !past)
                continue;                               // the stage itself
            crowd_spots.at[crowd_spots.n][0] = x;
            crowd_spots.at[crowd_spots.n][1] = fy;
            crowd_spots.at[crowd_spots.n][2] = z;
            crowd_spots.n++;
        }
    plat_log("crowd: %d places in the venue", crowd_spots.n);
}

// The crowd's own lights, held up by its people: cameras going off - more the better it's going, a storm under Star Power -
// and lighters swaying through a slow song. In the venue, so the band and the walls hide them and a close-up of a
// guitarist has none (on the screen they sat over whatever was there, and their places, a weak hash of the time, walked
// along in a line like a string of bulbs). One draw for them all
static uint32_t mix32(uint32_t h)
{
    h = (h ^ h >> 16) * 0x45d9f3bu;
    h = (h ^ h >> 16) * 0x45d9f3bu;
    return h ^ h >> 16;
}

enum { CROWD_LIGHTS = 96 };

static int crowd_light(const Band3DDraw * cam, const float ax[3][3], uint32_t who, float metres, float px_lo, float px_hi,
                       float sway, uint32_t col, float P[][3], float UV[][2], uint32_t * CO, int n, const Sprite * dot)
{
    float p[3], x, y, ppm;
    if (n >= CROWD_LIGHTS || !wtcrowd_hand(who, p) || !band3d_screen(cam, p, &x, &y, &ppm) || ppm < 1 || ppm > 260 ||
        x < -30 - gfx_over_x() || x > SCREEN_W + 30 + gfx_over_x() || y < -30 - gfx_over_y() || y > SCREEN_H + 30 + gfx_over_y())
        return n;
    float r = metres * ppm;
    r = (r < px_lo ? px_lo : r > px_hi ? px_hi : r) / ppm;
    for (int v = 0; v < 4; v++) {
        float a = v == 1 || v == 2 ? r : -r, b = v < 2 ? r : -r;
        for (int c = 0; c < 3; c++)         // (a hand's length nearer the lens than its holder)
            P[n * 4 + v][c] = p[c] + ax[0][c] * (a + sway) + ax[1][c] * b + ax[2][c] * 0.25f;
        UV[n * 4 + v][0] = a > 0 ? dot->u1 : dot->u0;
        UV[n * 4 + v][1] = b > 0 ? dot->v0 : dot->v1;
        CO[n * 4 + v] = col;
    }
    return n + 1;
}

static void crowd_lights(const Band3DDraw * cam)
{
    const Sprite * dot = atlas_get(res.stage, "dot");
    if (!dot || cfg.light_fx)
        return;
    static float P[CROWD_LIGHTS * 4][3], UV[CROWD_LIGHTS * 4][2];
    static uint32_t CO[CROWD_LIGHTS * 4];
    float ax[3][3];
    band3d_cam_axes(cam, ax[0], ax[1], ax[2]);
    int n = 0;
    double bpm = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 120 : 120;
    bool slow = bpm > 1 && bpm < 96 && G.rock > 0.5f && G.t > 2;
#ifndef __vita__
    slow |= getenv("GHV_LIGHTERS") != NULL;     // tests: the lighters in any song
#endif
    if (slow) {
        float sway = 0.12f * sinf((float)chart_quarters(G.chart, G.t) * 3.14159265f / 2);
        for (int j = 0; j < 22; j++) {
            uint32_t h = mix32((uint32_t)j + 77);
            float fl = 0.75f + 0.25f * sinf((float)G.t * (9 + (h >> 8 & 7)) + j);
            n = crowd_light(cam, (const float (*)[3])ax, h, 0.11f, 3, 11, sway, RGBA(255, 180, 80, (int)(190 * fl)), P, UV, CO, n, dot);
            n = crowd_light(cam, (const float (*)[3])ax, h, 0.04f, 1.4f, 4, sway, RGBA(255, 250, 220, (int)(230 * fl)), P, UV, CO, n, dot);
        }
    }
    float rate = G.sp_active ? 1 : G.cheer > 0.25f ? 0.8f : G.rock > 0.66f ? 0.35f : G.rock > 0.33f ? 0.12f : 0;
    rate *= 0.4f + 0.6f * G.band_loud;
    int slot = (int)(G.t * 20);
    for (int k = 0; k < 4 && G.t > 0; k++)
        for (int j = 0; j < 6; j++) {
            uint32_t h = mix32((uint32_t)(slot - k) * 64 + (uint32_t)j);
            if ((h >> 8 & 1023) / 1023.0f > rate * 0.8f)
                continue;
            float a = 1 - k / 4.0f;         // (four twentieths of a second, fading)
            n = crowd_light(cam, (const float (*)[3])ax, h >> 7, 0.5f, 8, 34, 0, RGBA(190, 215, 255, (int)(80 * a)), P, UV, CO, n, dot);
            n = crowd_light(cam, (const float (*)[3])ax, h >> 7, 0.13f, 2.5f, 10, 0, RGBA(255, 255, 255, (int)(240 * a)), P, UV, CO, n, dot);
        }
    if (!n)
        return;
    gfx_blend(BLEND_ADD);
    band3d_quads_glow(true);
    band3d_quads(cam, dot->tex, (const float (*)[3])P, (const float (*)[2])UV, CO, n);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
}

// The stage's light on the ground before it, in the show's colour, swelling with the band: outdoors the field between the
// crowd and the stage was one dark slab. A sheet laid on the venue's own floor (found once a venue), one draw
#ifdef __vita__
enum { SPILL_W = 9, SPILL_D = 8 };          // (half the lines to drop as a song loads)
#else
enum { SPILL_W = 13, SPILL_D = 10 };        // (108 pieces: band3d_quads takes 128)
#endif
static struct {
    const void * venue;
    int quads;
    float at[SPILL_D][SPILL_W][3], k[SPILL_D][SPILL_W];
} spill;

static void spill_find(const float lo[3], const float hi[3])
{
    double t0 = gfx_real_us();
    spill.venue = G.venue3d;
    spill.quads = 0;
    float mid = (lo[0] + hi[0]) / 2, stage_y = lo[1];
    for (int d = 0; d < SPILL_D; d++)
        for (int w = 0; w < SPILL_W; w++) {
            float u = (w - (SPILL_W - 1) / 2.0f) / ((SPILL_W - 1) / 2.0f), v = (float)d / (SPILL_D - 1);
            float x = mid + u * (9 + 7 * v), z = hi[2] + 2 + v * 20;
            float y = floor_under(x, z, stage_y + 0.6f, stage_y - 7);
            float r = u * u + (v < 0.15f ? (0.15f - v) * (0.15f - v) * 44 : (v - 0.15f) * (v - 0.15f) / 0.7225f);
            spill.at[d][w][0] = x, spill.at[d][w][1] = y + 0.4f, spill.at[d][w][2] = z;
            spill.k[d][w] = y < stage_y - 6.5f || y > stage_y + 0.3f || r >= 1 ? 0 : (1 - r) * (1 - r);
        }
    // (0.4 m up: any lower, the depth buffer lost it in the floor from across a field. So nothing beside a step, a gap or a
    // slope: the sheet went into the floor there and ended in a hard corner)
    float k[SPILL_D][SPILL_W];
    memcpy(k, spill.k, sizeof(k));
    for (int d = 0; d < SPILL_D; d++)
        for (int w = 0; w < SPILL_W; w++)
            for (int i = 0; i < 9; i++) {
                int dd = d + i / 3 - 1, ww = w + i % 3 - 1;
                if (dd < 0 || ww < 0 || dd >= SPILL_D || ww >= SPILL_W)
                    continue;
                if (fabsf(spill.at[dd][ww][1] - spill.at[d][w][1]) > 0.25f)
                    k[d][w] = 0;
            }
    // (the sheet's own rim is nothing too)
    for (int d = 0; d < SPILL_D; d++)
        k[d][0] = k[d][SPILL_W - 1] = 0;
    for (int w = 0; w < SPILL_W; w++)
        k[0][w] *= 0.3f, k[SPILL_D - 1][w] = 0;
    memcpy(spill.k, k, sizeof(k));
    for (int d = 0; d + 1 < SPILL_D; d++)
        for (int w = 0; w + 1 < SPILL_W; w++)
            spill.quads += spill.k[d][w] + spill.k[d][w + 1] + spill.k[d + 1][w] + spill.k[d + 1][w + 1] > 0;
    plat_log("stage light on the floor: %d pieces (%.1f ms)", spill.quads, (gfx_real_us() - t0) / 1000);
}

// (as the song loads: a hundred-odd lines dropped through the venue would be a hitch in it on a Vita)
static void spill_warm(void)
{
    if (cfg.light_fx || cfg.no_crowd || !venue3d_disc(G.venue3d))
        return;
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (int r = 0; r < 4; r++) {
        float m[3];
        cine_mark(r, m);
        for (int c = 0; c < 3; c++)
            lo[c] = fminf(lo[c], m[c]), hi[c] = fmaxf(hi[c], m[c]);
    }
    spill_find(lo, hi);
}

static void draw_spill(const Band3DDraw * cam, const float lo[3], const float hi[3])
{
    if (cfg.light_fx || old_fx() || vita_lite >= 1)
        return;
    if (spill.venue != G.venue3d)
        spill_find(lo, hi);
    if (!spill.quads)
        return;
    static float P[(SPILL_D - 1) * (SPILL_W - 1) * 4][3], UV[(SPILL_D - 1) * (SPILL_W - 1) * 4][2];
    static uint32_t CO[(SPILL_D - 1) * (SPILL_W - 1) * 4];
    double q = chart_quarters(G.chart, G.t);
    float a = 0.22f + 0.2f * G.band_loud + 0.16f * G.band_loud * expf(-(float)(q - floor(q)) * 3.5f) + (G.sp_active ? 0.08f : 0);
    // (no more light than a pale floor takes, whatever the colour, and Star Power's stays blue: near white, with the glow pass
    // over it, a tiled floor burned out)
    float tone[3] = {G.key_col[0], G.key_col[1], G.key_col[2]};
    if (G.sp_active)
        tone[0] = 0.22f, tone[1] = 0.45f, tone[2] = 1;
    float lum = 0.3f * tone[0] + 0.6f * tone[1] + 0.1f * tone[2];
    a = fminf(a, 0.15f / fmaxf(lum, 0.1f));
    if (wtcrowd_ready())
        a *= 0.2f;                      // (World Tour's own audience is one black mass before the stage: lit, the floor shone out between their legs)
#ifndef __vita__
    if (getenv("GHV_SPILL"))
        a *= (float)atof(getenv("GHV_SPILL"));      // tests: stronger, or 0
#endif
    int n = 0;
    for (int d = 0; d + 1 < SPILL_D; d++)
        for (int w = 0; w + 1 < SPILL_W; w++) {
            static const int o[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
            float sum = 0, top = -1e9f, low = 1e9f;
            for (int i = 0; i < 4; i++) {
                float y = spill.at[d + o[i][0]][w + o[i][1]][1];
                sum += spill.k[d + o[i][0]][w + o[i][1]];
                top = fmaxf(top, y), low = fminf(low, y);
            }
            if (sum <= 0 || top - low > 1.2f)
                continue;           // (over a step or a pit: it'd hang in the air)
            for (int i = 0; i < 4; i++) {
                int dd = d + o[i][0], ww = w + o[i][1];
                memcpy(P[n * 4 + i], spill.at[dd][ww], 12);
                UV[n * 4 + i][0] = UV[n * 4 + i][1] = 0;
                CO[n * 4 + i] = col3(tone, a * spill.k[dd][ww]);
            }
            n++;
        }
    if (!n)
        return;
    gfx_blend(BLEND_ADD);
    band3d_quads_glow(true);
    band3d_quads(cam, NULL, (const float (*)[3])P, (const float (*)[2])UV, CO, n);
    band3d_quads_glow(false);
    gfx_blend(BLEND_ALPHA);
}

// What they've seen and whom they're looking at: something worth a shout (the first chord, a chorus, a solo beginning and its end, Star Power, whatever brings the paper down, the last
// chord), and whoever's singing or soloing
static void crowd_minds(CrowdLook * look, double beat)
{
    static double cheer = -1e9, at_t = -1e9, party;
    static bool big, star, solo, over;
    if (G.t < at_t || G.t > at_t + 3)
        cheer = -1e9, big = G.big_section, star = G.sp_active, solo = false, over = false, party = G.party_t;
    at_t = G.t;
    bool solo_now = false;
    int who = G.band_part[1].mic > 0.4f && G.band[1] ? 1 : member_me();
    for (int r = 0; r < 4; r++)
        if (G.band[r] && band_soloing(r))
            solo_now = true, who = r;
    const bool over_now = G.last_note_end > 0 && G.t > G.last_note_end;
    if (((G.big_section && !big) || (G.sp_active && !star) || solo_now != solo || (over_now && !over) || G.party_t > party + 0.1) && beat - cheer > 6)
        cheer = beat;
    if (over_now && !over)
        cheer = beat;
    big = G.big_section, star = G.sp_active, solo = solo_now, over = over_now, party = G.party_t;
    look->big = G.big_section && G.rock > 0.5f, look->cheer = cheer;
    const float * mk = venue3d_mark(G.venue3d, who);
    const bool live = G.live_t[who] > G.t - 1 && G.live_t[who] <= G.t + 0.5 && (G.live_chest[who][0] != 0 || G.live_chest[who][2] != 0);
    memcpy(look->star, live ? G.live_chest[who] : mk, 12);
}

static void draw_crowd3d(double beat)
{
    const float pulse_now = expf(-(float)(beat - floor(beat)) * 4) * G.band_loud;
    if (cfg.no_crowd || !G.venue3d || !res.crowd[0])
        return;
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (int r = 0; r < 4; r++) {
        float m[3];
        cine_mark(r, m);
        for (int c = 0; c < 3; c++)
            lo[c] = fminf(lo[c], m[c]), hi[c] = fmaxf(hi[c], m[c]);
    }
    if (wtcrowd_ready()) {
        // World Tour's own crowd: its billboards, its crowd models in the crowd's mood
        CineCam c = cine_cam(beat);
        float at[3];
        cine_target(at);
        Band3DDraw cam = {.cx = c.cx, .cy = c.cy, .ppm = c.ppm, .cam_yaw = c.yaw, .cam_pitch = c.pitch, .cam_dist = c.dist, .cam_roll = c.roll,
                          .pos = {-at[0], -at[1], -at[2]}};
        int mood = G.sp_active ? 3 : G.rock < 0.33f ? 0 : G.rock > 0.66f ? 2 : 1;
        float all[3] = {0.12f, 0.12f, 0.2f}, front[3], mid[3] = {(lo[0] + hi[0]) / 2, lo[1], (lo[2] + hi[2]) / 2};
        memcpy(front, G.stage_col, sizeof(front));
        if (ls_ready())
            ls_ambient_of(LS_CROWD, all), ls_aimed_at(LS_CROWD, front);
        // (World Tour's own numbers, at a half: its pictures of them are lit already)
        static float crowd_k[3] = {0.6f, 0.5f, 0.02f};
#ifndef __vita__
        if (getenv("GHV_CROWDK"))
            sscanf(getenv("GHV_CROWDK"), "%f %f %f", &crowd_k[0], &crowd_k[1], &crowd_k[2]);
#endif
        const float burn = pyro_light() * 0.5f;
        // (and how they are where they're people: crowd3d.h. Their light as the show has it, not a picture's share of it)
        CrowdLook look = {.beat = beat, .beat_len = stage_beat, .mood = mood, .stage = {mid[0], mid[1], mid[2]}, .half = fmaxf(2, (hi[0] - lo[0]) / 2 + 1)};
        static float crowd_l[3] = {0.80f, 0.85f, 0.05f};
#ifndef __vita__
        if (getenv("GHV_CROWDL"))
            sscanf(getenv("GHV_CROWDL"), "%f %f %f", &crowd_l[0], &crowd_l[1], &crowd_l[2]);
#endif
        static const float bolt[3] = {0.30f, 0.42f, 0.75f}, fire[3] = {0.8f, 0.36f, 0.1f};
        for (int i = 0; i < 3; i++) {
            look.all[i] = crowd_l[2] + crowd_l[0] * fminf(0.7f, all[i]), look.key[i] = crowd_l[1] * fminf(1.6f, front[i]) * (0.75f + 0.25f * pulse_now);
            look.flash[i] = bolt[i] * G.tesla_flash * 1.3f + fire[i] * burn * 1.4f;
            all[i] = crowd_k[2] + plain_k()[4] * crowd_k[0] * fminf(0.6f, all[i]) + bolt[i] * G.tesla_flash * 0.5f;
            front[i] = plain_k()[4] * crowd_k[1] * fminf(1.4f, front[i]) * (0.7f + 0.3f * pulse_now) + bolt[i] * G.tesla_flash * 0.8f + fire[i] * burn;
        }
        static unsigned crowd_n;
#ifdef __vita__
        const bool crowd_now = vita_lite < 3 && (vita_lite < 2 || (++crowd_n & 1));
#else
        // (elsewhere the crowd stays, every frame: drawn every other one it flickered, and gone it left an empty room)
        const bool crowd_now = true;
        (void)crowd_n;
#endif
        if (crowd_now) {
            band3d_begin(false);
            // how many: all there are, or what the device draws in its time (each costs a small GPU its box twice over); the big screen's picture fewer
#ifdef __vita__
            const int most = jumbo_on ? 60 : vita_lite >= 1 ? 160 : 280;
#elif defined(GHV_ES) || defined(__EMSCRIPTEN__)
            const int most = jumbo_on ? 100 : vita_lite >= 3 ? 120 : vita_lite >= 1 ? 250 : 600;
#else
            const int most = jumbo_on ? 250 : vita_lite >= 3 ? 150 : vita_lite >= 2 ? 300 : vita_lite >= 1 ? 600 : BAND3D_CROWD;      // (a small PC short of time: fewer, spread out)
#endif
            // (and they jump on the beat as the song gets loud and the crowd's won over: they only played their clips)
            float bounce = (0.35f + 0.65f * G.band_loud) * (mood == 3 ? 1.0f : mood == 2 ? 0.75f : mood == 1 ? 0.4f : 0.1f);
            look.go = bounce, look.slow = stage_beat > 0.63f && G.t > 2;
            crowd_minds(&look, beat);
            look.venue = G.venue3d;
            {
                int ww, wh;
                gfx_window_size(&ww, &wh);
                look.fine = (jumbo_on ? 0.4f : 1) * (float)wh / SCREEN_H * (cfg.render_scale < 100 && cfg.render_scale > 0 ? cfg.render_scale / 100.0f : 1);
            }
            { int dc0_ = gfx_draw_calls(); draw_spill(&cam, lo, hi); wtcrowd_draw(&cam, beat, stage_beat, mood, all, front, mid, bounce, most, jumbo_on, &look); crowd_lights(&cam); dc_tally(1, gfx_draw_calls() - dc0_); }
            if (!jumbo_on && crowd3d_ready())
                freeze_watch_crowd();
            band3d_end();
        }
        gfx_2d();
        return;
    }
    if (venue3d_disc(G.venue3d))
        return;                 // (World Tour's own venue without a crowd: the studio's, Tool's)
    if (crowd_spots.venue != G.venue3d)
        crowd_find(lo, hi);
    if (!crowd_spots.n)
        return;
    CineCam c = cine_cam(beat);
    float at[3];
    cine_target(at);
    Band3DDraw cam = {.cx = c.cx, .cy = c.cy, .ppm = c.ppm, .cam_yaw = c.yaw, .cam_pitch = c.pitch, .cam_dist = c.dist, .cam_roll = c.roll,
                      .pos = {-at[0], -at[1], -at[2]}};
    float right[3], up[3], back[3];
    band3d_cam_axes(&cam, right, up, back);
    if (-back[2] > 0.35f)
        return;                 // (looking out over them from the stage: their backs are all there's a picture of)
    float rl = sqrtf(right[0] * right[0] + right[2] * right[2]) + 1e-6f;
    float rx = right[0] / rl, rz = right[2] / rl;
    float eye[3] = {at[0] + back[0] * c.dist, at[1] + back[1] * c.dist, at[2] + back[2] * c.dist};
    float mood = G.rock < 0.33f ? 0.2f : 0.5f + G.rock * 0.5f;
    if (G.sp_active)
        mood = 1;
    int base = G.sp_active ? 3 : G.rock < 0.33f ? 0 : G.rock > 0.66f || G.cheer > 0.25f ? 2 : 1;
    double bpm = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 120 : 120, speed = 1;
    while (bpm > 1 && bpm * speed > 160)
        speed *= 0.5;
    while (bpm > 1 && bpm * speed < 80)
        speed *= 2;
    float lit[3];
    for (int i = 0; i < 3; i++)
        lit[i] = fminf(1, 0.10f + G.stage_col[i] * 0.35f + G.key_col[i] * 0.25f * (0.6f + 0.4f * G.band_loud));
    static float P[6][CROWD3D_MAX * 4][3], UV[6][CROWD3D_MAX * 4][2];
    static uint32_t CO[6][CROWD3D_MAX * 4];
    int n[6] = {0};
    const float pw = 0.92f, ph = 1.78f;
    for (int j = 0; j < crowd_spots.n; j++) {
        const float * sp = crowd_spots.at[j];
        float ex = sp[0] - eye[0], ez = sp[2] - eye[2];
        float ahead = ex * -back[0] + ez * -back[2];
        if (ahead < 3.5f)
            continue;                   // (behind the lens, or close enough to fill it)
        // nobody stood between the lens and who it's on (a head in the way blacked shots out)
        float tx = at[0] - eye[0], tz = at[2] - eye[2], tl = sqrtf(tx * tx + tz * tz) + 1e-6f;
        float along = (ex * tx + ez * tz) / tl, side = fabsf(ex * tz - ez * tx) / tl;
        if (along < tl && side < 1.0f + along * 0.15f)
            continue;
        uint32_t hsh = (uint32_t)(j + 7) * 2654435761u;
        int ped = (int)(hsh >> 20) % 6;
        Tex * t = res.crowd[ped];
        if (!t || n[ped] >= CROWD3D_MAX)
            continue;
        float hgt = ph * (0.92f + 0.16f * ((hsh >> 3 & 255) / 255.0f));
        int m = base - ((hsh >> 4 & 3) == 0 && base > 0 && base < 3 ? 1 : 0);
        double loop = m == 0 ? 0.5 : 1;
        float off = (hsh >> 12 & 255) / 255.0f;
        int f = (int)floor((beat * speed * loop + off) * CROWD_FRAMES);
        f = ((f % CROWD_FRAMES) + CROWD_FRAMES) % CROWD_FRAMES;
        float on = fabsf(sinf((float)(beat * speed + off * 0.3f) * 3.14159265f));
        float y = sp[1] + (m >= 2 ? on * 0.09f : m == 1 ? on * 0.03f : 0) * (0.6f + 0.6f * G.band_loud) * mood;
        float u0 = (float)(f * CROWD_CW) / t->w, v0 = (float)(m * CROWD_CH) / t->h;
        float u1 = u0 + (float)CROWD_CW / t->w, v1 = v0 + (float)CROWD_CH / t->h;
        float hw = pw * hgt / ph / 2;
        float dark = 0.8f - fminf(0.4f, (sp[2] - hi[2]) * 0.03f);
        uint32_t col = col3((float[3]){lit[0] * dark, lit[1] * dark, lit[2] * dark}, 1);
        int k = n[ped]++ * 4;
        const float q[4][3] = {{sp[0] - rx * hw, y + hgt, sp[2] - rz * hw}, {sp[0] + rx * hw, y + hgt, sp[2] + rz * hw},
                               {sp[0] + rx * hw, y, sp[2] + rz * hw}, {sp[0] - rx * hw, y, sp[2] - rz * hw}};
        const float uq[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        for (int v = 0; v < 4; v++) {
            memcpy(P[ped][k + v], q[v], 12);
            memcpy(UV[ped][k + v], uq[v], 8);
            CO[ped][k + v] = col;
        }
    }
    band3d_begin(false);
    for (int i = 0; i < 6; i++)
        if (n[i] && res.crowd[i])
            band3d_quads(&cam, res.crowd[i], (const float (*)[3])P[i], (const float (*)[2])UV[i], CO[i], n[i]);
    band3d_end();
    gfx_2d();
}

static void draw_stage(void)
{
    // (the Vita's last step down: the dark stage whatever the setting - the show's lights, no venue, band or crowd)
    bool dark = cfg.backdrop == 2 || vita_lite >= 6;
    if (!G.venue && !G.unstaged && cfg.backdrop == 1 && G.art) {
        const Sprite cs = sprite_whole(G.art);
        gfx_sprite(&cs, 0, (SCREEN_H - SCREEN_W) / 2.0f - 60, SCREEN_W, SCREEN_W, RGBA(150, 150, 150, 255));
        return;
    }
    if (!G.venue && !dark && !(G.unstaged && cfg.backdrop == 1)) {      // (the stage asked for mid-song: it comes with the next)
        draw_background(res.bg_stage, WHITE);
        return;
    }
    double dt = G.t - G.show_t;
    G.show_t = G.t;
    if (dt < 0 || dt > 0.25)
        dt = 0.25;
    double beat = G.t > 0 ? chart_quarters(G.chart, G.t) : G.t * 2;
    float frac = (float)(beat - floor(beat));
    float pulse = expf(-frac * 5);
    float energy = G.rock < 0.2f ? 0 : G.rock > 0.8f ? 1 : (G.rock - 0.2f) / 0.6f;
    // (solo_index is the last solo that ENDED: the one playing is the next one - looking at solo_index
    // itself the stage never knew a solo was on, and its lights and close-ups never came)
    int cur_solo = -1;
    for (int k = G.solo_index + 1 > 0 ? G.solo_index + 1 : 0; k < G.part->solo_count; k++)
        if (G.t >= G.part->solos[k].start / 1e6 && G.t < G.part->solos[k].end / 1e6) {
            cur_solo = k;
            break;
        }
    bool solo = cur_solo >= 0;
    bool hot = solo || multiplier() >= (G.part_id == PART_BASS ? 6 : 4);
    static const int cool[] = {1, 3, 4}, warm[] = {0, 2, 5};
    bool named = update_section();
    int step = solo ? (int)floor(beat) : (int)floor(beat / 8);
    int pal = solo ? warm[((step % 3) + 3) % 3] : named ? G.section_pal : (hot ? warm : cool)[((step % 3) + 3) % 3];
    float inten = hot ? 1.25f : 0.85f;
    float key[3], wash[3], stage[3], lights[3];
    memcpy(key, palettes[pal][0], sizeof(key));
    memcpy(wash, palettes[pal][1], sizeof(wash));
    float gl = (0.3f + 0.55f * G.band_loud) + 0.4f * pulse * (0.4f + 0.6f * inten);
    float lvl = (hot ? 0.64f : 0.5f) + 0.07f * pulse * (0.3f + energy);
    float t = (float)G.t;
    run_cues();
    // the look: the chart's own light show's, or the one its section's name calls for
    bool cued = G.chart->cue_count > 0;
    int mode = cued ? G.cue_mode : named && G.t > 0 && G.t < G.last_note_end ? G.auto_mode : CUE_NONE;
    double mode_t = cued ? G.cue_t : G.auto_t;
    int mstep = cued ? G.cue_step : (int)floor((beat - chart_quarters(G.chart, G.auto_t)) / 8);
    // a chorus slams in: its first bar stomps
    if (!cued && mode == CUE_CHORUS && beat - chart_quarters(G.chart, G.auto_t) < 4)
        mode = CUE_STOMP;
    if (!cued && mode == CUE_STROBE_SLOW) {
        // a build: the verse's look till its last bar, then the strobes into what comes next
        const Chart * c = G.chart;
        double next = G.section + 1 < c->section_count ? chart_quarters(c, c->sections[G.section + 1].time / 1e6) : 1e9;
        if (beat < next - 4)
            mode = CUE_VERSE;
    }
    G.show_mode = mode;
    G.show_step = mstep;
    if (mode != CUE_NONE) {
        // the chart's own show: the look its lighting cue asks for, stepped on by its keyframes
        int st = ((mstep % 3) + 3) % 3;
        float since = (float)(G.t - mode_t);
        switch (mode) {
        case CUE_VERSE: case CUE_INTRO:
            pal = cool[st];
            inten = 0.8f;
            gl = 0.3f + 0.4f * G.band_loud + 0.25f * pulse;
            lvl = mode == CUE_INTRO ? 0.38f : 0.5f;
            break;
        case CUE_CHORUS:
            pal = warm[st];
            gl = 0.55f + 0.4f * G.band_loud + 0.5f * pulse;
            lvl = 0.64f + 0.08f * pulse;
            break;
        case CUE_COOL: case CUE_WARM:
            pal = (mode == CUE_COOL ? cool : warm)[st];
            break;
        case CUE_HARMONY:
            pal = cool[st];
            for (int i = 0; i < 3; i++) {
                key[i] = palettes[pal][0][i] * 0.6f + 0.4f;
                wash[i] = palettes[pal][1][i] * 0.6f + 0.35f;
            }
            gl = 0.4f + 0.15f * sinf(t * 1.3f);
            lvl = 0.52f;
            break;
        case CUE_DISCHORD:
            pal = ((int)floor(beat * 2) & 1) ? 0 : 3;      // red against green, clashing on the off-beats
            gl = 0.45f + 0.4f * (0.5f + 0.5f * sinf(t * 23));
            break;
        case CUE_STOMP:
            gl = 0.12f + 1.0f * pulse * pulse;
            lvl = 0.4f + 0.25f * pulse * pulse;
            break;
        case CUE_FRENZY: case CUE_BRE:
            pal = ((int)floor(beat * 2) % 6 + 6) % 6;
            gl = 0.7f + 0.4f * pulse;
            lvl = 0.62f + 0.08f * pulse;
            break;
        case CUE_SILHOUETTE: case CUE_SILHOUETTE_SPOT:
            // the stage in the dark, the lights blazing behind: the band in black against them
            pal = mode == CUE_SILHOUETTE_SPOT ? warm[st] : cool[st];
            gl = 1.1f;
            lvl = 0.24f;
            break;
        case CUE_SEARCH:
            pal = 2;
            gl = 0.5f + 0.3f * pulse;
            lvl = 0.38f;
            break;
        case CUE_STROBE_SLOW: case CUE_STROBE_FAST:
            gl = 0.3f;
            lvl = 0.3f;
            break;
        case CUE_BLACK_SLOW: case CUE_BLACK_FAST: case CUE_BLACK_SPOT: {
            float d = clamp01(since / (mode == CUE_BLACK_SLOW ? 1.2f : 0.08f));
            gl *= 1 - 0.9f * d;
            lvl *= 1 - (mode == CUE_BLACK_SPOT ? 0.5f : 0.62f) * d;
            break;
        }
        default:
            break;
        }
        if (mode != CUE_HARMONY) {
            memcpy(key, palettes[pal][0], sizeof(key));
            memcpy(wash, palettes[pal][1], sizeof(wash));
        }
    }
    if (G.sp_active) {
        float sb = 0.35f + 0.65f * (1 - frac) * (1 - frac) * (1 - frac);
        const float spk[3] = {0.6f + 0.4f * sb, 0.85f + 0.15f * sb, 1};
        memcpy(key, spk, sizeof(key));
        const float spw[3] = {0.62f, 0.8f, 1.25f};
        memcpy(wash, spw, sizeof(wash));
        gl = 0.45f + 0.35f * sb;
        lvl = 0.52f + 0.08f * pulse;     // bright skies burn out above this
    } else if (G.rock < 0.33f) {
        float flick = 0.6f + 0.4f * (0.5f + 0.25f * sinf(t * 6.1f) + 0.25f * sinf(t * 13.7f + 1.3f));
        const float fk[3] = {1, 0.25f, 0.15f}, fw[3] = {1, 0.5f, 0.42f};
        memcpy(key, fk, sizeof(key));
        memcpy(wash, fw, sizeof(wash));
        gl = 0.35f * flick;
        lvl = 0.42f * (0.85f + 0.15f * flick);
    }
    if (G.paused) {
        gl *= 0.5f;
        lvl *= 0.7f;
    }
    // the stage: tinted a little toward the wash; the lights: toward the key
    float wmax = fmaxf(0.01f, fmaxf(wash[0], fmaxf(wash[1], wash[2])));
    for (int i = 0; i < 3; i++) {
        stage[i] = (0.6f + 0.4f * wash[i] / wmax) * lvl / 0.6f;
        lights[i] = (0.5f + 0.5f * key[i]) * (gl > 1 ? 1 : gl);
    }
    float k = 1 - expf((float)-dt * 9);
    for (int i = 0; i < 3; i++) {
        G.stage_col[i] += (stage[i] - G.stage_col[i]) * k;
        G.light_col[i] += (lights[i] - G.light_col[i]) * k;
    }
    for (int i = 0; i < 3; i++)
        G.key_col[i] += (key[i] - G.key_col[i]) * k;
    // the director's cuts between the venue's shots (wide, stage left, stage right, low front): the count-in and the
    // last chord wide; Star Power from low down; a solo from the soloist's side; each new section its own angle, the big
    // ones low. A shot holds two bars at least, and between cuts the camera creeps in on it
    const bool carded = cfg.band_pictures && pic_closes && G.shots > 1 && cards_can();
    if (G.shots > 1) {
        int want = G.shot;
        bool force = false;
        int me = member_me();
        if (G.t < G.intro_end || G.t > G.last_note_end) {
            want = 0;
            force = G.t < G.intro_end;
        } else if (G.sp_active && !G.shot_sp) {
            want = 3;
            force = true;
        } else if (solo && G.focus_solo != cur_solo + 1) {
            G.focus_solo = cur_solo + 1;
            want = me == 2 ? 2 : me == 3 ? 1 : me == 0 ? 3 : 0;
            force = true;
        } else if (named && G.section != G.shot_section) {
            G.shot_section = G.section;
            if (G.big_section)
                want = 3;
            else {
                static const int pick[] = {1, 2, 0, 2, 1, 0};
                want = pick[(G.section * 7 + 3) % 6];
                if (want == G.shot)
                    want = (want + 1) % 3;
            }
        } else if (!named && G.t > 0) {
            static const int cycle[] = {0, 1, 0, 2, 0, 3};
            want = cycle[((int)floor(beat / 16) % 6 + 6) % 6];
        }
        if (carded && G.t >= G.intro_end && G.t <= G.last_note_end && !(G.sp_active && beat - G.shot_t < 8 && G.shot == 3)) {
            // the band on cards: from the whole stage to one of them close and back, every two bars; whoever has a solo while they have it, the singer only while
            // there's something to sing
            static const signed char plan[16] = {0, CLOSE + 2, 1, CLOSE + 1, CLOSE + 3, 2, CLOSE, CLOSE + 2, 3, CLOSE + 1, 0, CLOSE + 3, CLOSE + 2, 2, CLOSE, 1};
            const int turn = ((int)floor(beat / 8) % 16 + 16) % 16;
            if (!force || solo)
                want = solo && turn % 4 != 3 ? CLOSE + me : plan[turn];
            if (want == CLOSE + 1 && !vox_busy(G.t, G.t + 4))
                want = CLOSE + (turn & 1 ? 2 : 3);
            if (want >= CLOSE && (!(pic_closes >> (want - CLOSE) & 1) || !G.band[want - CLOSE]))
                want = turn / 2 % G.shots;
        }
        G.shot_sp = G.sp_active;
        if (want >= G.shots && want < CLOSE)
            want = 0;
#ifndef __vita__
        if (getenv("GHV_CARDSHOT"))     // tests: this one, held (10 on: close on 0 the drummer .. 3)
            want = atoi(getenv("GHV_CARDSHOT")), force = true;
#endif
        if (want != G.shot && (force || beat - G.shot_t >= 8)) {
            G.shot = want;
            G.shot_t = beat;
            G.venue = want >= CLOSE ? pic_close[want - CLOSE] : G.shot_tex[want];
            G.venue_lights = want >= CLOSE ? pic_close_glow[want - CLOSE] : G.shot_glow[want];
            G.marks = want >= CLOSE ? (const float (*)[3])pic_close_marks[want - CLOSE] : G.shot_marks[want];
            G.cam_snap = true;
        }
    }
    // the camera: the whole stage, and every other four bars closing in on one of the band as a director would, whoever
    // has the solo first. They stay where they are on the screen and grow, so nobody slides behind the highway
    static const int turns[4] = {2, 1, 3, 0};
    int slot = (int)floor(beat / 16);
    G.focus = -1;
    bool intro = G.t < G.intro_end;
    if (intro)
        ;                               // the whole band, close: the camera pulls back from it as the song comes in
    else if (solo)
        G.focus = member_me();
    else if (!G.sp_active && G.t > 0 && (slot & 1))
        G.focus = turns[(slot / 2) & 3];
    if (carded)
        G.focus = G.shot >= CLOSE ? G.shot - CLOSE : -1;
    if (G.focus >= 0 && !G.band[G.focus])
        G.focus = -1;
    cine_direct(beat, solo);
    cut_watch();
    if (pic.t == G.t)
        band_first(beat, solo);
    shot_watch(beat);
#ifndef __vita__
    static bool shotdef_done;
    if (!shotdef_done) {                // tests: "shot up yaw0 yaw1 pitch0 pitch1 dist" retunes one close shot
        shotdef_done = true;
        int k;
        CineShot c;
        if (getenv("GHV_SHOTDEF") && sscanf(getenv("GHV_SHOTDEF"), "%d %f %f %f %f %f %f", &k, &c.up, &c.yaw0, &c.yaw1,
                                            &c.pitch0, &c.pitch1, &c.dist) == 7 && k >= 0 && k < CS_COUNT) {
            CineShot * t = (CineShot *)cine_def(k, getenv("GHV_CINE") ? atoi(strchr(getenv("GHV_CINE"), ' ') ? strchr(getenv("GHV_CINE"), ' ') : "0") : 0);
            float vis, sx;              // (and two more if they're there: how many metres of them, where across)
            if (sscanf(getenv("GHV_SHOTDEF"), "%*d %*f %*f %*f %*f %*f %*f %f %f", &vis, &sx) == 2)
                t->vis0 = t->vis1 = vis, t->sx = sx;
            t->up = c.up, t->yaw0 = c.yaw0, t->yaw1 = c.yaw1, t->pitch0 = c.pitch0, t->pitch1 = c.pitch1, t->dist = c.dist;
        }
    }
    // tests: a file of shots, a line each: from which second of the song, the shot, on whom, then as GHV_SHOTDEF (up yaw pitch dist vis sx, and if they're there the anchor and sy). A score of angles
    // looked at in one go (each used to be a game of its own)
    static struct { float t, up, yaw, pitch, dist, vis, sx, sy; int shot, who, anchor; } sweep[128];
    static int nsweep = -1, at_sweep = -1;
    if (nsweep < 0) {
        nsweep = 0;
        FILE * f = getenv("GHV_SHOTFILE") ? fopen(getenv("GHV_SHOTFILE"), "r") : NULL;
        char ln[200];
        while (f && nsweep < 128 && fgets(ln, sizeof(ln), f)) {
            const int n = sscanf(ln, "%f %d %d %f %f %f %f %f %f %d %f", &sweep[nsweep].t, &sweep[nsweep].shot, &sweep[nsweep].who, &sweep[nsweep].up, &sweep[nsweep].yaw, &sweep[nsweep].pitch,
                                 &sweep[nsweep].dist, &sweep[nsweep].vis, &sweep[nsweep].sx, &sweep[nsweep].anchor, &sweep[nsweep].sy);
            sweep[nsweep].anchor = n < 10 ? -1 : sweep[nsweep].anchor, sweep[nsweep].sy = n < 11 ? 0 : sweep[nsweep].sy;
            nsweep += n >= 9;
        }
        if (f)
            fclose(f);
    }
    int now_sweep = -1;
    while (now_sweep + 1 < nsweep && sweep[now_sweep + 1].t <= G.t)
        now_sweep++;
    if (now_sweep >= 0 && now_sweep != at_sweep) {
        at_sweep = now_sweep;
        CineShot * t = (CineShot *)cine_def(sweep[now_sweep].shot, sweep[now_sweep].who);
        t->up = sweep[now_sweep].up, t->yaw0 = t->yaw1 = sweep[now_sweep].yaw, t->pitch0 = t->pitch1 = sweep[now_sweep].pitch, t->dist = sweep[now_sweep].dist;
        t->vis0 = t->vis1 = sweep[now_sweep].vis, t->sx = sweep[now_sweep].sx;
        t->anchor = sweep[now_sweep].anchor < 0 ? t->anchor : sweep[now_sweep].anchor, t->sy = sweep[now_sweep].sy > 0 ? sweep[now_sweep].sy : t->sy;
        const CineShot one = *t;                // (whichever of its turns it's on)
        for (int i = 0; i < KIT_SHOTS && sweep[now_sweep].who == 0; i++)
            cine_kit[i] = one;
        if (sweep[now_sweep].who >= 2 && (sweep[now_sweep].shot == CS_FRET || sweep[now_sweep].shot == CS_PICK))
            cine_axe2[sweep[now_sweep].shot == CS_PICK] = cine_axe[sweep[now_sweep].shot] = one;
    }
    if (getenv("GHV_CINE") || now_sweep >= 0) {         // tests: this shot on this member, held ("shot who"), -1: the stage
        int cs = -1, cw = 2;
        if (now_sweep >= 0)
            cs = sweep[now_sweep].shot, cw = sweep[now_sweep].who;
        else
            sscanf(getenv("GHV_CINE"), "%d %d", &cs, &cw);
        if (cs != G.cine_shot || cw != G.cine_who) {
            G.cine_t0 = beat;
            G.cine_len = 8;
        }
        G.cine_shot = cs >= CS_COUNT ? -1 : cs;
        G.cine_who = cw & 3;
        G.cine_side = cw == 1 ? 1 : -1;
        if (!getenv("GHV_CINEWT"))
            G.wt = false;               // the venue's own cameras would take over: the shot asked for, not theirs
        G.cine_real = -1;
        if (getenv("GHV_SIDE"))         // tests: the camera on this side of them (1 or -1)
            G.cine_side = (float)atof(getenv("GHV_SIDE"));
    }
#endif
    if (G.cine_shot >= 0)
        G.focus = -1;
#ifndef __vita__
    if (getenv("GHV_FOCUS")) {          // tests: the camera held on one member (-1: the whole stage), GHV_VIEW the view
        G.focus = atoi(getenv("GHV_FOCUS"));
        intro = false;
    }
    if (getenv("GHV_VIEW"))
        G.view_mode = atoi(getenv("GHV_VIEW"));
    static int was_focus = -2;
    if (G.focus != was_focus)
        plat_log("cam: focus %d at %.2f", G.focus, G.t);
    was_focus = G.focus;
#endif
    float zoom = 1.04f + 0.012f * G.band_loud, aim_x = 0, aim_y = 0;
    if (intro) {
        // held about the middle of the band, at chest height, so nobody slides off the edges as it widens
        zoom = 1.22f;
        aim_y = (272 - 205) * (zoom - 1);
    } else if (G.focus >= 0 && !carded) {
        float m[3];
        member_spot(G.focus, m);
        // a close-up as World Tour cuts to: from the head down, tighter for whoever has the solo. They stay where they
        // are across the screen (nobody behind the highway); the head stays in the picture, the feet may go out of it
        zoom = G.focus < 2 ? 1.2f : solo ? 1.55f : 1.42f;     // the singer and drummer are behind the board: not them
        aim_x = (480 - m[0]) * (zoom - 1);
        float head = m[1] - 2.25f * m[2];
        aim_y = G.focus < 2 ? (272 - (m[1] - m[2])) * (zoom - 1) : 34 - 272 - (head - 272) * zoom;
        float rx = 480 * (zoom - 1) - 14, ry = 272 * (zoom - 1) - 8;
        aim_x = aim_x > rx ? rx : aim_x < -rx ? -rx : aim_x;
        aim_y = aim_y > ry ? ry : aim_y < -ry ? -ry : aim_y;
#ifndef __vita__
        if (getenv("GHV_ZOOM")) {       // tests: this close, the member in the middle of the screen
            zoom = (float)atof(getenv("GHV_ZOOM"));
            aim_x = 480 - 480 - (m[0] - 480) * zoom;
            aim_y = 272 - 272 - ((m[1] - 1.1f * m[2]) - 272) * zoom;
        }
#endif
    }
    if (G.shots > 1 && G.t >= G.intro_end) {
        // the slow push in on whatever shot it is (8 bars to its closest)
        float in = (float)((beat - G.shot_t) / 32);
        zoom *= 1 + 0.045f * (in < 0 ? 0 : in > 1 ? 1 : in);
    }
    // pulling back from the count-in is slower: the stage is revealed rather than cut to
    float glide = 1 - expf((float)-dt * (G.t < G.intro_end + 2.5 ? 0.9f : 1.4f));
    if (G.cam_snap) {
        glide = 1;
        G.cam_snap = false;
    }
    G.cam_tz += (zoom - G.cam_tz) * glide;
    G.cam_tx += (aim_x - G.cam_tx) * glide;
    G.cam_ty += (aim_y - G.cam_ty) * glide;
    // a jolt punches the camera in and shakes it, settling in half a second
    float kick = cfg.flashes < 2 ? G.kick : 0;
    G.cam_z = G.cam_tz * (1 + 0.05f * kick);
    G.cam_x = G.cam_tx + sinf((float)G.t * 0.23f) * 13 + sinf((float)G.t * 61) * 9 * kick;
    G.cam_y = G.cam_ty + sinf((float)G.t * 0.17f + 1) * 6 + sinf((float)G.t * 47 + 2) * 6 * kick;
    G.kick *= powf(0.9f, G.fstep);
    if (G.t > (G.end_at > 0 ? fmin(G.end_at, G.last_note_end) : G.last_note_end) && G.t > 0 && !G.end_party) {
        // (on the last chord, as they finish on it: when it had stopped ringing, up to seven seconds after)
        G.end_party = true;
        party();
        if (G.rock >= 0.5f && !G.failed) {
            // a song played well goes out with everything there is, and the lights hit white
            G.pyro_t = G.paper_t = G.rocket_t = G.t;
            G.strobe_t = G.t;
            G.flare_t = G.t;
            G.flare_len = 0.8;
            G.kick = 0.6f;
            G.cheer = 1;
        }
    }
    if (G.t > G.last_note_end && G.t > 0 && !G.end_clap) {
        G.end_clap = true;
        sound_play(res.snd[SND_APPLAUSE], cfg.crowd_vol * 0.1f, false);
    }
    if (dark || (cfg.backdrop == 1 && !G.art)) {
        // dark: a black stage, the show's key colour glowing faintly from above on the beat
        fill_all(RGBA(8, 8, 12, 255));
        gfx_tex(NULL);
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        float g = 0.18f + 0.12f * pulse * (0.5f + 0.5f * energy);
        uint32_t top = col3(G.key_col, g), clear = col3(G.key_col, 0);
        const float t0 = -gfx_over_y(), x0 = -gfx_over_x(), x1 = SCREEN_W - x0;
        const float p[4][3] = {{x0, t0, 0}, {x1, t0, 0}, {x1, SCREEN_H * 0.6f, 0}, {x0, SCREEN_H * 0.6f, 0}};
        const uint32_t c[4] = {top, top, clear, clear};
        gfx_quad(p, uv, c);
        return;
    }
    if (cfg.backdrop == 1) {
        // the song's cover filling the screen behind a dark highway, the way Flash shows the band's photo: drifting
        // slowly, a touch brighter on each beat, lit by the show's wash
        const Sprite cs = sprite_whole(G.art);
        float z = 1.08f + 0.03f * sinf(t * 0.11f) + 0.012f * pulse, w = (SCREEN_W + 2 * gfx_over_x()) * z;
        float x = (SCREEN_W - w) / 2 + sinf(t * 0.07f) * 18, y = (SCREEN_H - w) / 2 - 60 + cosf(t * 0.05f) * 14;
        float lit = (G.sp_active ? 0.78f : 0.55f) + 0.1f * pulse * energy;
        float c[3];
        for (int i = 0; i < 3; i++)
            c[i] = fminf(1, lit * (0.75f + 0.25f * G.stage_col[i]));
        gfx_over_hold(true);            // (as wide as the screen and square, so tall enough for any: never stretched to it)
        gfx_sprite(&cs, x, y, w, w, col3(c, 1));
        gfx_over_hold(false);
        if (!cfg.no_vignette)
            vignette();
        return;
    }
    if (G.cine_shot >= 0) {
        // a cut to the band: only them, over the venue out of focus
        fx_cam_ok = false;
        FT_TIMED(FT_VENUE, draw_cine_back(beat, pulse));
        FT_TIMED(FT_BAND, draw_band(beat));
        draw_tesla_front();
        draw_smoke_front();
        FT_TIMED(FT_CROWD, draw_crowd3d(beat));
        draw_fx3d();
        if (!cfg.no_vignette)
            vignette();
        if (!cfg.no_crowd && !cfg.light_fx)
            draw_flashes();
        return;
    }
    if (cfg.band_pictures) {
        // (the drawn band's stage never falls to the dark the lights leave a real one in: it's a picture, to be seen)
        float c[3];
        for (int i = 0; i < 3; i++)
            c[i] = fminf(1, 0.30f + 0.85f * G.stage_col[i]);
        stage_layer(G.venue, col3(c, 1));
    } else
        stage_layer(G.venue, col3(G.stage_col, 1));
    // a whole screen of blending: not when it would add nothing
    if (G.venue_lights && fmaxf(G.light_col[0], fmaxf(G.light_col[1], G.light_col[2])) > 0.02f) {
        gfx_blend(BLEND_ADD);
        float crash = G.t >= G.crash_t && G.band_loud > 0.03f && !cfg.light_fx ? expf((float)-(G.t - G.crash_t) * 8) : 0;
        stage_layer(G.venue_lights, col3(G.light_col, fminf(0.72f + 0.28f * crash, 1)));
        gfx_blend(BLEND_ALPHA);
    }
    if (cfg.stage_screens)
        draw_screens(pulse);
    draw_haze();
    draw_lasers(beat, pulse);
    if (G.cam_z > 1.25f) {
        // a close-up: the stage behind falls back into the dark, the one the camera's on stands out of it
        float k = fminf((G.cam_z - 1.25f) / 0.25f, 1);
        fill_all(RGBA(4, 2, 10, (int)(110 * k)));
    }
    draw_band_backlight(pulse);
    draw_band_spots(pulse);
    draw_band(beat);
    draw_rig(beat, pulse);
    draw_pyro();
    draw_crowd(beat);
    draw_party();
    if (!cfg.no_vignette)
        vignette();
    if (!cfg.no_crowd && !cfg.light_fx)
        draw_flashes();
}

// The band on its marks: 48 frames over 4 beats (tools/band.py), locked to the song's beat; a tempo outside the 70-150
// the loops suit plays at half or double, as GHWT folds it. Lit by what lights the stage.
// The band follows the song a loop at a time: half time while the part rests or the song is going badly, full out when
// the notes come. Only at a loop's end, so a change never jumps and the loop stays on the bars.
// a note the member's arm plays: the drummer's pads (a kick is the foot), a guitarist's strums (hammer-ons need none)

static bool band_strikes(int r, const Note * n, double last_hit)
{
    if (r == 0)
        return n->frets & 0x1f;
    return !(n->flags & (NOTE_HOPO | NOTE_TAP)) || n->time / 1e6 - last_hit > 0.3;
}

// the hand shape of a note in a guitarist's sheet: green to orange, then three chords (tools/band.py SHAPES)
static int band_shape(int frets)
{
    frets &= 0x1f;
    if (frets & (frets - 1))
        return 5 + (frets * 40503u >> 4) % 3;
    for (int i = 0; i < 5; i++)
        if (frets >> i & 1)
            return i;
    return 0;
}

// the strike of a note in the drummer's sheet: snare, hi-hat, tom, crash, floor tom, or hi-hat and snare together
static int band_strike(int frets)
{
    if ((frets & 3) == 3)
        return 5;
    for (int i = 0; i < 5; i++)
        if (frets >> i & 1)
            return i;
    return 0;
}

// what the chart's pads are on the kit, as band_strike's bits: yellow's the hi-hat, blue a ride and green a crash,
// unless the chart says they're toms
static int kit_pads(const Note * n)
{
    int f = n->frets & 1;
    if (n->frets & 2)
        f |= n->flags & NOTE_TOM_Y ? 4 : 2;
    if (n->frets & 4)
        f |= n->flags & NOTE_TOM_B ? 4 : 8;
    if (n->frets & 8)
        f |= n->flags & NOTE_TOM_G ? 16 : 8;
    return f | (n->frets & 16);
}

// The drummer's hands, a stroke for every note of the song's drums (its hardest part, which is what's heard, whatever the player plays): dealt out to
// the two of them once, as the song starts. The hi-hat's his left hand's and the ride his right's, so his arms never cross; the snare is the free
// one's; a run quicker than a hand plays goes hand to hand
typedef struct {
    float t;
    uint8_t hand, piece, hard;      // (hard: 100 a full stroke)
} KitHit;
static struct {
    KitHit * hit;
    int n, at[2];                   // each hand's next, looked for from here on
    double t;                       // when they were last asked for
    float w;                        // how much of his arms is these strokes
    float * kick;                   // when the bass drum's struck
    int nkick, kick_at;
} kit;

static uint8_t drum_frets(const Note * n);

static bool kit_off(void)
{
#ifdef __vita__
    return false;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_OLDDRUM") != NULL;      // tests: the loops' own hands, as before
    return v;
#endif
}

// how many notes of a lane there are within a second of the i-th, and the quickest two of them follow each other in
static int kit_run(const Part * p, int i, int lane, double * quick)
{
    int n = 0, a = i;
    double was = -1e9;
    while (a > 0 && p->notes[i].time - p->notes[a - 1].time < 1000000)
        a--;
    *quick = 1e9;
    for (; a < p->note_count && p->notes[a].time - p->notes[i].time < 1000000; a++)
        if (p->notes[a].frets & lane) {
            const double t = p->notes[a].time / 1e6;
            *quick = fmin(*quick, t - was), was = t, n++;
        }
    return n;
}

// a way of playing the part as far as some note: what it's cost, and where and when each hand last landed
typedef struct {
    float cost, t[2];
    uint8_t on[2];
} KitWay;

// what it costs a hand to land on a piece then: how fast it has to cross to it, a stroke too soon after its last, a piece that's the other hand's,
// an arm across the other's
static float kit_cost(const KitWay * w, int h, int piece, float t)
{
    // where each piece is (metres: across, up, away from him: band3d.c's kit_piece), and whose it is
    static const float at[KIT_PIECES][3] = {[KIT_SNARE] = {-0.33f, 0.71f, 0.40f}, [KIT_HAT] = {-0.62f, 1.0f, 0.42f}, [KIT_TOM1] = {-0.25f, 0.89f, 0.69f},
                                            [KIT_TOM2] = {0.16f, 0.89f, 0.67f}, [KIT_FLOOR] = {0.26f, 0.68f, 0.41f}, [KIT_RIDE] = {0.42f, 0.99f, 0.47f},
                                            [KIT_CRASH_R] = {0.21f, 1.21f, 0.73f}, [KIT_CRASH_L] = {-0.46f, 1.18f, 0.72f}, [KIT_READY] = {-0.30f, 0.8f, 0.32f}};
    static const float own[2][KIT_PIECES] = {{[KIT_TOM2] = 0.35f, [KIT_FLOOR] = 0.8f, [KIT_CRASH_R] = 1.5f, [KIT_RIDE] = 3},
                                             {[KIT_SNARE] = 0.1f, [KIT_TOM1] = 0.25f, [KIT_HAT] = 0.9f, [KIT_CRASH_L] = 1.5f}};
    const float * a = at[w->on[h]], * b = at[piece], dt = t - w->t[h];
    const float d2 = (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]), s = fmaxf(dt, 0.05f);
    float c = own[h][piece] + fminf(8, 0.10f * d2 / (s * s)) + (dt < 0.09f ? 6 : dt < 0.13f ? 1.6f : dt < 0.18f ? 0.5f : 0);
    const float across = b[0] - at[w->on[!h]][0];
    if (t - w->t[!h] < 0.5f && (h ? across < -0.04f : across > 0.04f))
        c += 1.6f;
    return c;
}

static void kit_deal(void)
{
    enum { WAYS = 10, CHOICES = 4 };            // (the best few ways kept from note to note)
    static const uint8_t hard[KIT_PIECES] = {[KIT_HAT] = 55, [KIT_CRASH_L] = 100, [KIT_SNARE] = 95, [KIT_TOM1] = 88,
                                             [KIT_TOM2] = 88, [KIT_CRASH_R] = 100, [KIT_FLOOR] = 90, [KIT_RIDE] = 50};
    typedef struct {
        int8_t to[CHOICES][2];                  // what each hand lands on (-1: neither)
        uint8_t n, from[WAYS], how[WAYS];
        float t;
    } Step;
    free(kit.hit);
    free(kit.kick);
    memset(&kit, 0, sizeof(kit));
    const Part * p = NULL;
    for (int d = 3; d >= 0 && !p; d--)
        p = chart_part(G.chart, PART_DRUMS, d);
    if (!p)
        p = G.band_part[0].part;        // (made for him: backing.h)
    if (!p || !p->note_count)
        return;
    Step * step = malloc((size_t)p->note_count * sizeof(Step));
    if (!step || !(kit.hit = malloc((size_t)p->note_count * 2 * sizeof(KitHit)))) {
        free(step);
        return;
    }
    bool plain = true, five = false;            // (no note says tom or cymbal; World Tour's five pads)
    kit.kick = malloc((size_t)p->note_count * sizeof(float));
    for (int i = 0; i < p->note_count; i++) {
        plain &= (p->notes[i].flags & (NOTE_TOM_Y | NOTE_TOM_B | NOTE_TOM_G)) == 0;
        five |= (drum_frets(&p->notes[i]) & 0x10) != 0;
        if (kit.kick && (drum_frets(&p->notes[i]) & FRET_OPEN))
            kit.kick[kit.nkick++] = (float)(p->notes[i].time / 1e6);
    }
    KitWay way[WAYS] = {{0, {-9, -9}, {KIT_READY, KIT_READY}}};
    int ways = 1, steps = 0;
    for (int i = 0; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        const int f = drum_frets(n) & 0x1f;
        double quick;
        int on[5], k = 0;
        bool rack = false, crash = false;       // (a rack tom or a crash of the two there are)
        if (f & 1)
            on[k++] = KIT_SNARE;
        if (f & 2)
            on[k++] = n->flags & NOTE_TOM_Y ? KIT_TOM1 : KIT_HAT;
        if (f & 4) {
            const bool tom = (n->flags & NOTE_TOM_B) || five || (plain && !(kit_run(p, i, 4, &quick) >= 4 && quick > 0.16));
            rack = tom && plain;
            on[k++] = tom ? KIT_TOM2 : KIT_RIDE;
        }
        if (f & 8) {
            const int run = kit_run(p, i, 8, &quick);
            on[k++] = n->flags & NOTE_TOM_G ? KIT_FLOOR : plain && !five && run >= 3 && quick < 0.22 ? KIT_FLOOR
                      : five && run >= 4 && quick > 0.16 ? KIT_RIDE : KIT_CRASH_R;
            crash = on[k - 1] == KIT_CRASH_R;
        }
        if (f & 16)
            on[k++] = KIT_FLOOR;
        if (!k)
            continue;
        // the ways this one can be played
        Step * st = &step[steps];
        int choices = 0;
        st->t = (float)(n->time / 1e6);
        if (k == 1) {
            const int q = on[0];
#define CHOICE(l, r) (st->to[choices][0] = (int8_t)(l), st->to[choices][1] = (int8_t)(r), choices++)
            CHOICE(crash ? KIT_CRASH_L : rack ? KIT_TOM1 : q, -1);
            CHOICE(-1, q);
            if (rack)
                CHOICE(-1, KIT_TOM1), CHOICE(KIT_TOM2, -1);
        } else {
            // two at once: the one further to his left is his left hand's (across: the hi-hat, the snare, a rack tom, a crash, the floor tom, the ride)
            static const uint8_t place[KIT_PIECES] = {[KIT_HAT] = 0, [KIT_CRASH_L] = 1, [KIT_SNARE] = 2, [KIT_TOM1] = 3, [KIT_TOM2] = 4,
                                                      [KIT_CRASH_R] = 5, [KIT_FLOOR] = 6, [KIT_RIDE] = 7};
            int lo = on[0], hi = on[0];
            for (int q = 1; q < k; q++) {
                lo = place[on[q]] < place[lo] ? on[q] : lo;
                hi = place[on[q]] > place[hi] ? on[q] : hi;
            }
            CHOICE(lo, hi);
            if (crash && hi == KIT_CRASH_R && lo != KIT_HAT)
                CHOICE(KIT_CRASH_L, lo);        // the crash on the other side
            else if (crash && hi != KIT_CRASH_R)
                CHOICE(KIT_CRASH_L, hi);
#undef CHOICE
        }
        // each kept way with each of those; the best few go on
        KitWay out[WAYS];
        int kept = 0;
        for (int w = 0; w < ways; w++)
            for (int c = 0; c < choices; c++) {
                KitWay x = way[w];
                for (int h = 0; h < 2; h++)
                    if (st->to[c][h] >= 0)
                        x.cost += kit_cost(&way[w], h, st->to[c][h], st->t);
                for (int h = 0; h < 2; h++)
                    if (st->to[c][h] >= 0)
                        x.on[h] = (uint8_t)st->to[c][h], x.t[h] = st->t;
                int at = kept;
                bool worse = false;
                for (int o = 0; o < kept && !worse; o++)
                    worse = out[o].on[0] == x.on[0] && out[o].on[1] == x.on[1] && out[o].t[0] == x.t[0] && out[o].t[1] == x.t[1] && out[o].cost <= x.cost;
                if (worse || (kept == WAYS && x.cost >= out[WAYS - 1].cost))
                    continue;
                if (kept == WAYS)
                    at = WAYS - 1;
                else
                    kept++;
                for (; at > 0 && out[at - 1].cost > x.cost; at--)
                    out[at] = out[at - 1], st->from[at] = st->from[at - 1], st->how[at] = st->how[at - 1];
                out[at] = x, st->from[at] = (uint8_t)w, st->how[at] = (uint8_t)c;
            }
        memcpy(way, out, (size_t)kept * sizeof(way[0]));
        ways = kept;
        for (int w = ways - 1; w >= 0; w--)
            way[w].cost -= way[0].cost;         // (a long song's sum would lose its small change)
        steps++;
    }
    // back from the end along the best of them, then the strokes in order
    for (int i = steps - 1, w = 0; i >= 0; i--) {
        const int how = step[i].how[w];
        w = step[i].from[w];
        step[i].n = (uint8_t)how;
    }
    float was = -9;
    for (int i = 0; i < steps; i++) {
        const int8_t * to = step[i].to[step[i].n];
        for (int h = 0; h < 2; h++)
            if (to[h] >= 0)
                kit.hit[kit.n++] = (KitHit){step[i].t, (uint8_t)h, (uint8_t)to[h], (uint8_t)(hard[to[h]] * (step[i].t - was < 0.13f ? 0.7f : 1))};     // (lighter in a roll)
        was = step[i].t;
    }
    free(step);
#ifndef __vita__
    if (getenv("GHV_KITLOG"))
        for (int i = 0; i < kit.n; i++)
            plat_log("kithit %.3f %c %d %d", kit.hit[i].t, kit.hit[i].hand ? 'R' : 'L', kit.hit[i].piece, kit.hit[i].hard);
#endif
}

// the bass drum: 1 as it's struck, a sixteenth of a second later a third of that. With none charted, on one and three
static float kit_thump(double beat, double beat_len)
{
    double s;
    if (kit.nkick) {
        if (kit.kick_at > 0 && kit.kick[kit.kick_at - 1] > G.t)
            kit.kick_at = 0;                    // (the song gone back)
        while (kit.kick_at < kit.nkick && kit.kick[kit.kick_at] <= G.t)
            kit.kick_at++;
        s = kit.kick_at ? G.t - kit.kick[kit.kick_at - 1] : 9;
    } else
        s = G.t > 0 ? (beat - floor(beat / 2) * 2) * beat_len : 9;
    return s < 0 ? 0 : s < 0.012 ? (float)(s / 0.012) : expf(-(float)(s - 0.012) / 0.06f);
}

// his foot over the bass drum's pedal: down on it as it's struck, at rest on the plate, drawn up for the next as far as there's time for (band3d.h's kick)
static float kit_foot(double beat, double beat_len)
{
    const double now = G.t + BAND_LEAD;
    double last = -1e6, next = 1e6;
    if (kit.nkick) {
        int lo = 0, hi = kit.nkick;
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (kit.kick[mid] <= now)
                lo = mid + 1;
            else
                hi = mid;
        }
        last = lo ? kit.kick[lo - 1] : last, next = lo < kit.nkick ? kit.kick[lo] : next;
    } else if (G.t > 0) {
        const double b = beat + BAND_LEAD / beat_len, l = floor(b / 2) * 2;        // (none charted: on one and three, as kit_thump)
        last = now - (b - l) * beat_len, next = last + 2 * beat_len;
    }
    const double since = now - last, left = next - now, gap = next - last, down = fmin(0.07, fmax(0.03, 0.3 * gap));
    const float rest = 0.35f, top = (float)fmin(1, 0.3 + 2.2 * gap);
    if (left < down) {
        const float x = (float)(left / down);
        return x < 0 ? 0 : top * (1 - (1 - x) * (1 - x));
    }
    const double x = fmin(1, since / fmin(0.09, 0.4 * gap)), r = fmin(1, fmax(0, 1 - (left - down) / fmin(0.22, 0.5 * gap)));
    return (float)(rest * (1 - (1 - x) * (1 - x)) + (top - rest) * r * r * (3 - 2 * r));
}

static float kit_ease(double x)
{
    const float v = x < 0 ? 0 : x > 1 ? 1 : (float)x;
    return v * v * (3 - 2 * v);
}

// one hand between the stroke it made (t0, on p0) and the one it's to make (t1, on p1): off the head as the stick bounces, across to the next piece,
// wound up as far as there's time for, and down onto it, fastest as it lands
static void kit_stroke(Band3DStick * s, double now, double t0, int p0, float h0, double t1, int p1, float h1)
{
    const double since = now - t0, left = t1 - now, gap = t1 - t0;
    const double down = fmin(0.08, fmax(0.04, 0.32 * gap));
    s->from = p0, s->to = p1;
    if (gap > 1.5) {
        // nothing for a while: back over the snare meanwhile
        const double back = fmin(0.7, gap * 0.4);
        if (left > back + 0.1) {
            s->to = KIT_READY;
            s->go = kit_ease((since - 0.2) / 0.6);
        } else {
            s->from = KIT_READY;
            s->go = kit_ease((back - left) / (back - down));
        }
    } else {
        // (a quick one across the kit has all the time there is, down to the stroke's own end)
        const double from = fmax(gap < 0.3 ? 0.015 : 0.04, gap - 0.5), to = gap - down * (gap < 0.3 ? 0.35 : 1);
        s->go = p0 == p1 ? 1 : kit_ease((since - from) / fmax(to - from, 0.02));
    }
    const float top = h1 * fminf(1, 0.22f + 1.7f * (float)fmin(gap, 9)), rest = fminf(top, 0.3f * h0 + 0.05f);
    if (left < down) {
        const float x = (float)(left / down);
        s->lift = x < 0 ? 0 : top * (1 - (1 - x) * (1 - x));
    } else {
        // (the bounce: up at once, slowing)
        const float x = (float)fmin(1, since / fmin(0.12, 0.4 * gap)), up = kit_ease(1 - (left - down) / fmin(0.24, 0.5 * gap));
        s->lift = since < 0.008 ? 0 : rest * (1 - (1 - x) * (1 - x)) + (top - rest) * up;
    }
}

// his cymbals swinging from the strokes of the last few seconds (band3d.h's cymbal: the hi-hat, the ride, the right crash, the left): a crash goes
// over and back a few times, a ride a little, the hi-hat shivers
static void kit_ring(double now, float out[4])
{
    static const struct { int8_t of; float far_, fades, hz; } ring[KIT_PIECES] = {
        [KIT_SNARE] = {-1, 0, 1, 0}, [KIT_HAT] = {0, 0.03f, 0.10f, 6}, [KIT_TOM1] = {-1, 0, 1, 0}, [KIT_TOM2] = {-1, 0, 1, 0}, [KIT_FLOOR] = {-1, 0, 1, 0},
        [KIT_RIDE] = {1, 0.075f, 0.45f, 2.2f}, [KIT_CRASH_R] = {2, 0.27f, 0.75f, 1.5f}, [KIT_CRASH_L] = {3, 0.27f, 0.75f, 1.6f}, [KIT_READY] = {-1, 0, 1, 0}};
    memset(out, 0, 4 * sizeof(float));
    int i = kit.n ? (kit.at[0] < kit.at[1] ? kit.at[0] : kit.at[1]) : 0;
    while (i < kit.n && kit.hit[i].t <= now)
        i++;
    for (i--; i >= 0 && now - kit.hit[i].t < 3; i--) {
        const int p = kit.hit[i].piece, c = ring[p].of;
        const float s = (float)(now - kit.hit[i].t);
        if (c >= 0 && s < ring[p].fades * 4)
            out[c] += ring[p].far_ * kit.hit[i].hard * 0.01f * expf(-s / ring[p].fades) * sinf(6.2831853f * ring[p].hz * s);
    }
    for (int c = 0; c < 4; c++)
        out[c] = out[c] < -0.35f ? -0.35f : out[c] > 0.35f ? 0.35f : out[c];
}

// both his sticks now, and whether he's playing: by the song's notes, or with no drums charted keeping time on the hi-hat, the snare on two and four
static bool kit_sticks(double beat, double beat_len, Band3DStick st[2])
{
    const double now = G.t + BAND_LEAD, never = 1e6;
    if (!kit.n) {
        const double b = beat + BAND_LEAD / beat_len, l = floor(b * 2) / 2, r = floor((b - 1) / 2) * 2 + 1;
        kit_stroke(&st[0], b * beat_len, l * beat_len, KIT_HAT, 0.55f, (l + 0.5) * beat_len, KIT_HAT, fmod(l, 1) != 0 ? 0.65f : 0.45f);
        kit_stroke(&st[1], b * beat_len, r * beat_len, KIT_SNARE, 0.95f, (r + 2) * beat_len, KIT_SNARE, 0.95f);
        return true;
    }
    bool busy = false;
    if (now < kit.t)
        kit.at[0] = kit.at[1] = 0;              // (the song gone back)
    kit.t = now;
    for (int h = 0; h < 2; h++) {
        int a = kit.at[h], b;
        while (a < kit.n && (kit.hit[a].hand != h || kit.hit[a].t <= now))
            a++;
        kit.at[h] = a;
        for (b = a - 1; b >= 0 && kit.hit[b].hand != h; b--)
            ;
        const KitHit * was = b >= 0 ? &kit.hit[b] : NULL, * next = a < kit.n ? &kit.hit[a] : NULL;
        const double t0 = was ? was->t : now - never, t1 = next ? next->t : now + never;
        kit_stroke(&st[h], now, t0, was ? was->piece : KIT_READY, was ? was->hard / 100.0f : 0.3f, t1, next ? next->piece : KIT_READY, next ? next->hard / 100.0f : 0.3f);
        busy |= now - t0 < 1.5 * beat_len || t1 - now < 1.2 * beat_len;
    }
    return busy;
}

// the cell a member's on: the arm comes down to land on the next stroke, rebounds, and holds until the one after
// guitars and bass (tools/band.py GROOVE, STRUMS): the body grooves through its 4-beat loop in 16 steps, locked to
// the song's beat; each step has 3 frames of a strum (ready, struck, through) the chart drives. Between their parts
// they keep grooving, hand ready, as GH's band does
static int band_groove_cell(const BandPart * b, double phase, bool playing, bool mine)
{
    int step = (int)(phase * 16) & 15, strum = 0;
    if (b->part && playing) {
        double since = G.t - b->last_hit;
        if (since >= 0 && since < 0.07)
            strum = 1;
        else if (since >= 0 && (since < 0.2 || G.t < b->held - 0.05) && !(G.t > b->hit_t - 0.05))
            strum = 2;                  // through, and held there while the note rings
        if (mine && G.miss_pulse > 0.5f)
            strum = 0;                  // you missed it: so did they

    } else if (!b->part && playing) {
        // no chart for them: strumming eighths
        double e = fmod(phase * 8, 1);
        strum = e < 0.25 ? 1 : e < 0.6 ? 2 : 0;
    }
    return step * 3 + strum;
}

// the drummer's place in a stroke, as band_cell has it but in between its frames: the row's frame and how far on to
// the next one (the 3D drummer blends the two: stepping 8 frames a stroke looked choppy)
static float band_cell_frac;

static int getenv_strokeold(void);

static int band_cell(int r, const BandPart * b, double beat)
{
    band_cell_frac = 0;
    bool drums = r == 0;
    int cols = drums ? 8 : 6, land = drums ? 3 : 2;
    double hit = beat - floor(beat);
    if (!b->part) {
        // no chart for them: a stroke on every beat (snare and kick in turn), wound up a moment before it, landing on
        // it, back up after, between its frames as far as it's got. (It went straight to each stroke's landing frame
        // and stepped through the rest: a jolt every beat in every song with no drums charted)
        const double up = 0.2;                  // the wind-up: a fifth of a beat before the stroke
        double b0 = floor(beat), at;
        long bi = hit > 1 - up ? (long)b0 + 1 : (long)b0;
        int row = drums ? (bi > 0 && (bi & 1) ? 5 : 1) : (int)(labs(bi) % 4);
        if (hit > 1 - up)
            at = land * (hit - (1 - up)) / up;
        else
            at = land + (cols - 1 - land) * fmin(hit * 2.5, 1);
        band_cell_frac = (float)(at - floor(at));
        return row * cols + (int)at;
    }
    // seen a frame or two late (the 3D pose is made on a worker thread and eased): the stick lands that much early so
    // it's on the drum when the note's heard
    double now = G.t + BAND_LEAD;
    double lead = fmin(b->hit_t - b->last_hit, drums ? 0.12 : 0.09);
    if (now > b->hit_t - lead) {
        int row = drums ? band_strike(b->hit_frets) : band_shape(b->hit_frets);
        double k = 1 - (b->hit_t - now) / lead, at = land * (k > 1 ? 1 : k);
        band_cell_frac = (float)(at - floor(at));
        return row * cols + (int)at;
    }
    int row = drums ? band_strike(b->last_frets) : band_shape(b->last_frets);
    // (the drummer's stick rebounds part of the way and waits low over the kit: followed all the way through, it held
    // both sticks up by his head till the next hit - 0.44 s frozen there in a Hangar 18 fill, "not hitting")
    double reach = drums && !getenv_strokeold() ? 0.42 : 1;
    double since = fmin((G.t - b->last_hit) / (drums ? 0.16 : 0.15), 1), at = (cols - 1 - land) * since * reach;
    band_cell_frac = (float)(at - floor(at));
    return row * cols + land + (int)at;
}

static int getenv_strokeold(void)
{
#ifdef __vita__
    return 0;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_STROKEOLD") != NULL;    // tests: the stroke followed all the way through, as before
    return v;
#endif
}

// what the drummer's doing about now (a beat back, half a beat on): keeping time on a cymbal, the hi-hat (0) or the
// ride (1), with only the snare and the kick besides, so he plays World Tour's groove on the beat; or hitting toms and
// crashes, a fill, stroke by stroke on the notes (-1). Snare and kick alone keep what he was doing. No chart: the hi-hat
static int drum_groove(BandPart * b, double beat_len, bool whole)
{
    const Part * p = b->part;
    if (!p)
        return 0;
    double from = G.t + BAND_LEAD - beat_len, to = G.t + BAND_LEAD + beat_len * 0.5;
    int hh = 0, ride = 0, other = 0, crash = 0, tom = 0, floor_tom = 0;
    int i0 = b->next;
    while (i0 > 0 && p->notes[i0 - 1].time / 1e6 >= from)
        i0--;
    for (int i = i0; i < p->note_count && p->notes[i].time / 1e6 <= to; i++) {
        const Note * n = &p->notes[i];
        int fr = n->frets;
        hh += (fr & 2) && !(n->flags & NOTE_TOM_Y);
        ride += (fr & 4) && !(n->flags & NOTE_TOM_B);
        tom += ((fr & 2) && (n->flags & NOTE_TOM_Y)) || ((fr & 4) && (n->flags & NOTE_TOM_B));
        floor_tom += (fr & 8) && (n->flags & NOTE_TOM_G);
        crash += ((fr & 8) && !(n->flags & NOTE_TOM_G)) || (fr & 16);
        other += ((fr & 2) && (n->flags & NOTE_TOM_Y)) || ((fr & 4) && (n->flags & NOTE_TOM_B)) || (fr & 8) || (fr & 16);
    }
#ifndef __vita__
    const int was = b->drum_groove;
#endif
    if (whole) {
        // World Tour's whole loops for all of it (a bake with the crash's and the toms'): the cymbal or drum the
        // part's on most, a crash counted twice (one a bar is that bar's); only the snare and kick: as it was
        int c[5] = {hh, ride, crash * 2, tom, floor_tom}, best = -1, most = 0;
        for (int k = 0; k < 5; k++)
            if (c[k] > most)
                most = c[k], best = k;
        if (best >= 0)
            b->drum_groove = best;
        else if (b->drum_groove < 0)
            b->drum_groove = 0;
        // a fill - toms and crashes with the hi-hat and ride quiet - is played stroke by stroke on its notes: a loop
        // there swung at its own drums and held the sticks up over the bar's end (Hangar 18's fills: "not hitting")
        // (with his hands on the notes themselves, kit_sticks, the loop's only his body)
        if (tom + floor_tom + crash >= 2 && hh + ride <= 1 && !getenv_strokeold() && kit_off())
            b->drum_groove = -1;
    } else if (other)
        b->drum_groove = -1;
    else if (hh || ride)
        b->drum_groove = ride > hh ? 1 : 0;
#ifndef __vita__
    if (whole && getenv("GHV_DRUMGROOVE"))
        b->drum_groove = atoi(getenv("GHV_DRUMGROOVE")) % 5;     // tests: that loop throughout
    static const char * const gname[5] = {"hi-hat", "ride", "crash", "tom", "floor tom"};
    if (was != b->drum_groove)
        plat_log("band: drummer %s%s at %.2f", b->drum_groove < 0 ? "strokes" : gname[b->drum_groove], b->drum_groove < 0 ? "" : " groove", G.t);
#endif
    return b->drum_groove;
}

// The singer with no part charted for her: the recording's own singing, from its vocals stem (read a third of a second
// ahead, so the mic's up for the first word), held through a breath between lines. A song with no vocals stem (or a
// silent one): its sections, the verses and choruses sung, the intros, solos and instrumental breaks not.
static struct {
    float peak;                         // the loudest the stem's been (slowly forgotten): "a voice" is relative to it
    double heard;                       // when a voice was last heard in it (ahead)
} ear;

static bool section_sung(void)
{
    const Chart * c = G.chart;
    if (!c || G.section < 0 || G.section >= c->section_count)
        return true;
    char n[64];
    int k = 0;
    for (const char * p = c->sections[G.section].name; *p && k < 63; p++)
        n[k++] = (char)tolower((unsigned char)*p);
    n[k] = 0;
    static const char * const sung[] = {"verse", "chorus", "bridge", "hook", "refrain", "pre-", "vocal", "sing"};
    static const char * const not_sung[] = {"intro", "solo", "instrumental", "interlude", "break", "outro", "riff",
                                            "ending", "jam", "guitar", "drum", "bass", "build", "lead", "fill",
                                            "noise", "silence", "count", "end", "fade"};
    for (int i = 0; i < 8; i++)
        if (strstr(n, sung[i]))
            return true;
    for (int i = 0; i < 20; i++)
        if (strstr(n, not_sung[i]))
            return false;
    return true;
}

static bool singer_hears(void)
{
    if (G.song && G.song->instrumental)
        return false;
    if (G.vox_stem >= 0) {
        float lv = audio_stem_level(G.vox_stem, true);
        ear.peak = fmaxf(lv, ear.peak * powf(0.9995f, G.fstep));
        if (lv > 0.012f && lv > ear.peak * 0.15f)
            ear.heard = G.t;
        if (ear.peak > 0.02f || G.t < 20)      // (a stem that's stayed silent: the sections instead)
            return G.t - ear.heard < 0.9;
    }
    return section_sung();
}

// what a member of the band is playing right now, from their own part of the chart. Plays on through a short rest
static bool band_playing(int r, double beat_len)
{
    if (r == 1) {
        if (G.song && G.song->instrumental && !G.vocal)
            return false;
        return vox_mouth(G.t) >= 0 ? vox_singing(G.t) : G.t > 0 && singer_hears();
    }
    BandPart * b = &G.band_part[r];
    const Part * p = b->part;
    if (!p) {
        // No chart for them at all: their instrument's own track, where the song has one, says when they play - at
        // rest through its silences, in again as it sounds (a moment's quiet held through: they don't flicker)
        static const int part_of[4] = {PART_DRUMS, PART_VOCALS, PART_GUITAR, PART_BASS};
        int stem = G.song && G.song->stem_count > 1 ? G.song->part_stem[part_of[r]] : -1;
        if (stem < 0 || G.t <= 0)
            return G.t > 0;
        float lv = audio_stem_level(stem, true);
        if (lv > 0.035f)
            b->stem_heard = G.t;
        return G.t - b->stem_heard < 1.5;
    }
    bool passed = b->hit_t == 0;
    while (b->next < p->note_count && p->notes[b->next].time / 1e6 <= G.t) {
        const Note * n = &p->notes[b->next++];
        double end = (n->time + (double)n->len) / 1e6;
        if (end > b->held)
            b->held = end;
        b->pulse = 1;
        if (r >= 2)
            b->fret_now = n->frets;
        if (r == 0 && (n->frets & 8) && !(n->flags & NOTE_TOM_G))
            G.crash_t = n->time / 1e6;          // the green cymbal: a crash
        if (n->time / 1e6 >= b->hit_t && n->time / 1e6 > b->last_hit && band_strikes(r, n, b->last_hit)) {
            b->last_hit = n->time / 1e6;
            b->last_frets = r ? n->frets : kit_pads(n);
            passed = true;
#ifndef __vita__
            if (r == 0 && getenv("GHV_DRUMLOG"))
                plat_log("drumhit %.3f pads %02x at %.3f", b->last_hit, b->last_frets, G.t);
#endif
        }
    }
    // the next stroke, known ahead: the arm comes down to land on it
    if (passed) {
        b->hit_t = 1e9;
        for (int i = b->next; i < p->note_count; i++)
            if (p->notes[i].time / 1e6 > b->last_hit && band_strikes(r, &p->notes[i], b->last_hit)) {
                b->hit_t = p->notes[i].time / 1e6;
                b->hit_frets = r ? p->notes[i].frets : kit_pads(&p->notes[i]);
                break;
            }
    }
    double next = b->next < p->note_count ? p->notes[b->next].time / 1e6 : 1e9;
    return G.t > 0 && (G.t < b->held + beat_len || next - G.t < beat_len * 0.5);
}

// A member's cell as a stiff card: the feet stay on their mark (and the kit under the drummer), and from there up
// the body leans by `lean` and dips by `dip` (pixels, at the top of the cell), more the higher up: a spine and a pair of
// knees, for four more quads than a flat picture.
// the light on a member from top to toe: World Tour's spots come from the rig above, so heads and shoulders catch the
// show's colour and the legs fall off into the stage's shade. Per channel, times the tint; 1 = flat
static float strip_top[3] = {1, 1, 1}, strip_bot[3] = {1, 1, 1};

static uint32_t tint_by(uint32_t c, const float k[3])
{
    int ch[3];
    for (int i = 0; i < 3; i++) {
        int v = (int)(((c >> (8 * i)) & 255) * k[i]);
        ch[i] = v > 255 ? 255 : v;
    }
    return (c & 0xff000000u) | (uint32_t)ch[2] << 16 | (uint32_t)ch[1] << 8 | (uint32_t)ch[0];
}

static void band_strip(Tex * t, float x, float bottom, float w, float h, const float uv[4], float lean, float dip,
                       uint32_t tint)
{
    // a stiff card turns about its feet: a true rotation, nothing sheared
    uint32_t top_c = tint_by(tint, strip_top), bot_c = tint_by(tint, strip_bot);
    const uint32_t c[4] = {top_c, top_c, bot_c, bot_c};
    float a = h != 0 ? atan2f(lean, fabsf(h)) : 0, cs = cosf(a), sn = sinf(a);
    float top = h - dip, sign = h < 0 ? -1.0f : 1.0f;
    float bl[2] = {-w / 2, 0}, br[2] = {w / 2, 0}, tr[2] = {w / 2, -top}, tl[2] = {-w / 2, -top};
    const float * q[4] = {tl, tr, br, bl};
    float p[4][3];
    for (int i = 0; i < 4; i++) {
        p[i][0] = x + q[i][0] * cs - q[i][1] * sn * sign;
        p[i][1] = bottom + q[i][0] * sn * sign + q[i][1] * cs;
        p[i][2] = 0;
    }
    const float tc[4][2] = {{uv[0], uv[1]}, {uv[2], uv[1]}, {uv[2], uv[3]}, {uv[0], uv[3]}};
    gfx_tex(t);
    gfx_quad(p, tc, c);
}

static void band_frame(Tex * t, int f, float cw, float ch, float x, float bottom, float w, float h, float lean,
                       float dip, uint32_t tint)
{
    if (t->w != (int)(cw * 8 + 0.5f)) {
        // a sheet of the other size (an alt loop baked apart): its own cells, the same body in them
        ch *= t->w / (cw * 8);
        cw = t->w / 8.0f;
    }
    float u0 = (f % 8) * cw / t->w, v0 = (f / 8) * ch / t->h;
    const float uv[4] = {u0, v0, u0 + cw / t->w, v0 + ch / t->h};
    band_strip(t, x, bottom, w, h, uv, lean, dip, tint);
}

// the Star Power jump's height off the floor in metres, frame by frame (tools/band.py prints it as SINGER_RISE)
#define SINGER_JUMP_S 0.86f   // a shorter lift: the old 1.07 s held the jump past its last frame and snapped back
static const float singer_rise[16] = {0.000f, 0.005f, 0.000f, 0.000f, 0.000f, 0.000f, 0.092f, 0.197f,
                                      0.231f, 0.196f, 0.180f, 0.145f, 0.063f, 0.000f, 0.000f, 0.000f};

// keeps a close shot's lens out of the one it's on (their pose as last drawn: a frame behind, nothing anyone sees): the
// lens drawn back along its line of sight till it's LENS_ROOM clear of their head and trunk, straight away for this
// drawing (and the rest of the frame's from the next), and let back in slowly once they've moved off. The user: the
// drummer's close-up seen from inside her head, looking down her front under her clothes
#define LENS_ROOM 0.30f
static void lens_clear(const Band3D * m3, Band3DDraw * d3)
{
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOLENSPUSH") != NULL;
    if (off)
        return;
#endif
    float gap = band3d_lens_gap(m3, d3);
    if (gap > 1e8f)
        return;
    float more = 0;
    for (int i = 0; i < 8 && gap < LENS_ROOM; i++) {
        float step = LENS_ROOM - gap + 0.05f;
        more += step;
        d3->cam_dist += step;
        gap = band3d_lens_gap(m3, d3);
    }
    if (more > 0) {
        G.cam_push += more;
#ifndef __vita__
        if (getenv("GHV_CAMLOG"))
            plat_log("cine: lens %.2f m into %d's body room at %.2f: pulled back to +%.2f m", more, G.cine_who, G.t, G.cam_push);
#endif
        return;
    }
    if (G.cam_push > 0) {
        // back in towards the shot's own place, as long as that stays clear
        float back = fminf(G.cam_push, 0.01f * G.fstep);
        Band3DDraw t = *d3;
        t.cam_dist -= back;
        if (band3d_lens_gap(m3, &t) >= LENS_ROOM + 0.02f)
            G.cam_push -= back;
    }
}

// where a member's chest, head and hips are on the stage now, for whoever asks before they're next drawn
static void live_note(int r, const Band3D * m3, const Band3DDraw * d3, bool cine)
{
    // where their chest is on the stage. (It was kept in their own axes, as the model has it - half a metre from
    // nothing - and read as a place on the stage: Star Power's bolts left from an empty spot by the stage's
    // middle, and the shots' looks for someone standing in the lens looked for them there)
    float own[3];
    band3d_anchor(m3, d3, 1, own);
#ifndef __vita__
    static int own_chest = -1;
    if (own_chest < 0)
        own_chest = getenv("GHV_OWNCHEST") != NULL;     // tests: as it was
#else
    const int own_chest = 0;
#endif
    if (own_chest) {
        memcpy(G.live_chest[r], own, sizeof(own));
        G.live_t[r] = G.t;
    } else if (cine && G.venue3d && (own[0] != 0 || own[1] != 0 || own[2] != 0)) {
        float at[3], cyw = cosf(d3->yaw), syw = sinf(d3->yaw);
        cine_target(at);
        for (int k = 0; k < 3; k++) {
            float * to = k == 0 ? G.live_chest[r] : G.live_ends[r][k - 1];
            if (k)
                band3d_anchor(m3, d3, k == 1 ? 0 : 2, own);
            to[0] = cyw * own[0] - syw * own[2] + d3->pos[0] + at[0];
            to[1] = own[1] + d3->pos[1] + at[1];
            to[2] = syw * own[0] + cyw * own[2] + d3->pos[2] + at[2];
        }
        for (int h = 0; h < 2; h++) {
            float * to = h ? G.live_pick[r] : G.live_palm[r];
            band3d_anchor(m3, d3, 3 + h, own);
            if (r != 1 && (own[0] != 0 || own[1] != 0 || own[2] != 0)) {
                to[0] = cyw * own[0] - syw * own[2] + d3->pos[0] + at[0];
                to[1] = own[1] + d3->pos[1] + at[1];
                to[2] = syw * own[0] + cyw * own[2] + d3->pos[2] + at[2];
            } else
                to[0] = to[1] = to[2] = 0;
        }
        float gt[3][3];
        G.live_gtr_ok[r] = r >= 2 && band3d_guitar(m3, d3, gt[0], gt[1], gt[2]);
        for (int k = 0; k < 3 && G.live_gtr_ok[r]; k++) {
            float * to = G.live_gtr[r][k];
            to[0] = cyw * gt[k][0] - syw * gt[k][2], to[1] = gt[k][1], to[2] = syw * gt[k][0] + cyw * gt[k][2];
            for (int c = 0; c < 3 && k < 2; c++)
                to[c] += d3->pos[c] + at[c];
        }
        G.live_t[r] = G.t;
#ifndef __vita__
        static int follow_log = -1;     // tests: where the hand (and the chest) of a hand's close-up lands from where it's meant to, in heights of the picture
        if (follow_log < 0)
            follow_log = getenv("GHV_FOLLOWLOG") != NULL;
        if (follow_log && r == G.cine_who && r >= 1 && G.cine_shot >= 0 && G.cine_shot != CS_LINE && !wt_track_cam() && G.cine_real < 0) {
            const CineShot * cs = cine_def(G.cine_shot, r);
            const float * h = cs->anchor == 4 ? G.live_pick[r] : G.live_palm[r], * b = G.live_chest[r];
            const float cy_ = cosf(d3->cam_yaw), sy_ = sinf(d3->cam_yaw), cp_ = cosf(d3->cam_pitch), sp_ = sinf(d3->cam_pitch), k = 1 / cs->vis1;
            const float v[2][3] = {{h[0] - at[0], h[1] - at[1], h[2] - at[2]}, {b[0] - at[0], b[1] - at[1], b[2] - at[2]}};
            fprintf(stderr, "follow t%.4f shot %d who %d t0 %.3f hand %.4f %.4f chest %.4f %.4f face %.3f yaw %.3f\n", G.t, G.cine_shot, r, G.cine_t0,
                    (v[0][0] * cy_ - v[0][2] * sy_) * k, (v[0][1] * cp_ - (v[0][0] * sy_ + v[0][2] * cy_) * sp_) * k,
                    (v[1][0] * cy_ - v[1][2] * sy_) * k, (v[1][1] * cp_ - (v[1][0] * sy_ + v[1][2] * cy_) * sp_) * k, G.cine_face, G.live_yaw[r]);
            // (the instrument's two points in the picture, and where the lens looks, on the stage)
            for (int e = 0; e < 2 && G.live_gtr_ok[r]; e++) {
                const float w[3] = {G.live_gtr[r][e][0] - at[0], G.live_gtr[r][e][1] - at[1], G.live_gtr[r][e][2] - at[2]};
                fprintf(stderr, "%s %.4f %.4f", e ? "" : "gtr", (w[0] * cy_ - w[2] * sy_) * k, (w[1] * cp_ - (w[0] * sy_ + w[2] * cy_) * sp_) * k);
            }
            fprintf(stderr, " lens %.4f %.4f %.4f\n", at[0] * k, at[1] * k, at[2] * k);
        }
        if (getenv("GHV_CHESTLOG")) {
            float mk[3];
            cine_mark(r, mk);
            plat_log("chest %d t %.2f shot %d: %.2f %.2f %.2f, %.2f across and %.2f up from their mark", r, G.t, G.cine_shot,
                     G.live_chest[r][0], G.live_chest[r][1], G.live_chest[r][2],
                     hypotf(G.live_chest[r][0] - mk[0], G.live_chest[r][2] - mk[2]), G.live_chest[r][1] - mk[1]);
        }
#endif
    }
    if (!band3d_looking(m3, d3, G.live_face[r]))
        memset(G.live_face[r], 0, sizeof(G.live_face[r]));
    if (!band3d_facing(m3, d3, &G.live_yaw[r]))
        G.live_yaw[r] = -d3->yaw;
#ifndef __vita__
    static int log = -1;
    if (log < 0)
        log = getenv("GHV_FACELOG") != NULL;
    if (log && r >= 2 && cine) {
        // (the guitar's in front of them: from the chest to the hands, the way they face)
        float a[3], b[3], h[3];
        band3d_anchor(m3, d3, 1, a), band3d_anchor(m3, d3, 3, b), band3d_anchor(m3, d3, 4, h);
        float x = (b[0] + h[0]) * 0.5f - a[0], z = (b[2] + h[2]) * 0.5f - a[2], cy = cosf(d3->yaw), sy = sinf(d3->yaw);
        fprintf(stderr, "face r%d t%.2f %.0f, the hands say %.0f (drawn at %.0f)\n", r, G.t, G.live_yaw[r] * 57.3f,
                atan2f(cy * x - sy * z, sy * x + cy * z) * 57.3f, d3->yaw * 57.3f);
    }
#endif
}

// Somebody on the stage who stops moving is noted down, on a PC: who, when, in what, in <data>/tmp/freezes.txt ("animations freeze sometimes still" - the user, and nobody did in ten
// whole songs of tests). A few numbers looked at ten times a second; nothing of it is sent anywhere
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
#include <time.h>
#include "update.h"
static void freeze_write(const char * who, double from, double secs, const char * how)
{
    static int notes;
    if (++notes > 300)
        return;
    char p[700], when[32] = "";
    snprintf(p, sizeof(p), "%stmp/freezes.txt", plat_data_dir());
    FILE * f = fopen(p, "a");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    if (ftell(f) > 200000) {            // (an old one: begun again)
        fclose(f);
        if (!(f = fopen(p, "w")))
            return;
    }
    const time_t now = time(NULL);
    strftime(when, sizeof(when), "%d/%m %H:%M:%S", localtime(&now));
    fprintf(f, "%s build %d | %s, %s, %.2f to %.2f s of it (%.2f s) | %s\n", when, update_this(), G.song ? G.song->name : "?", G.venue_zone, from, from + secs, secs, who);
    fprintf(f, "      %s; shot %d of %d, note %d; %d fps, extras %d, stage at %d%%\n", how, G.cine_shot, G.cine_who, G.wtv_ok ? G.wtv.note : -1, G.fps, vita_lite, cfg.render_scale);
    fclose(f);
}

static void freeze_watch(int r, const Band3D * m)
{
    // (the stage's view and the big screen's each by itself: one kept putting the other's count back to nothing)
    static struct { const Band3D * m; float p[5][3]; double at, since; unsigned poses, poses0; bool still; } views[2][4], * w = views[0];
    float x, y, ppm;
    w = views[jumbo_on];
    if (G.paused || G.view_mode || !fx_cam_ok || !band3d_screen(&fx_cam, G.live_chest[r], &x, &y, &ppm) || ppm < 22 || x < 20 || x > SCREEN_W - 20 || y < 0 || y > SCREEN_H) {
        w[r].m = NULL;
        return;
    }
    unsigned poses;
    const int job = band3d_pose_state(m, &poses);
    if (w[r].m != m || G.t < w[r].at || G.t - w[r].at > 0.5) {
        w[r].still = false, w[r].since = -1e9;
    } else if (G.t - w[r].at < 0.1)
        return;
    const float * now[5] = {G.live_chest[r], G.live_ends[r][0], G.live_ends[r][1], G.live_palm[r], G.live_pick[r]};
    float most = 0;
    for (int i = 0; i < 5; i++)
        for (int c = 0; c < 3; c++)
            most = fmaxf(most, fabsf(now[i][c] - w[r].p[i][c]));
    // (no pose of theirs drawn since the last look, or the ones drawn all alike)
    const bool still = w[r].m == m && (most < 0.004f || (job >= 0 && poses == w[r].poses));
    if (still && !w[r].still)
        w[r].since = w[r].at, w[r].poses0 = w[r].poses;
    if (!still && w[r].still && w[r].at - w[r].since > (w[r].poses - w[r].poses0 < 3 ? 0.25 : 0.75)) {
        static const char * const role[4] = {"the drummer", "the singer", "the guitarist", "the bassist"};
        char how[160];
        snprintf(how, sizeof(how), "%s%u poses drawn meanwhile (job %d), part %s, waiting %.2f, performance %s", jumbo_on ? "on the big screen, " : "", w[r].poses - w[r].poses0, job, G.band_part[r].on ? "playing" : "silent", G.band_part[r].rest,
                 G.show[r][0] ? "whole" : G.perf[r] ? "moments" : "none");
        freeze_write(role[r], w[r].since, w[r].at - w[r].since, how);
    }
    w[r].still = still, w[r].m = m, w[r].at = G.t, w[r].poses = poses;
    for (int i = 0; i < 5; i++)
        memcpy(w[r].p[i], now[i], 12);
}

// (and the crowd as a whole, while it's in the picture; and the game itself)
static void freeze_watch_crowd(void)
{
    static unsigned was, drawn_was;
    static double at = -1e9, seen = -1e9;
    unsigned drawn;
    const unsigned now = crowd3d_moves(&drawn);
    if (drawn == drawn_was)
        return;                         // (none of them in the picture)
    drawn_was = drawn;
    if (now != was || G.paused || G.t < at || G.t - seen > 0.3) {
        if (now != was && !G.paused && seen - at > 0.5 && G.t - seen < 0.3)
            freeze_write("the crowd", at, seen - at, "no new pose of any of them");
        was = now, at = G.t;
    }
    seen = G.t;
}

static void freeze_watch_frame(void)
{
    static int64_t was;
    static double t;
    const int64_t now = plat_now_us();
    if (was && G.t > 1 && G.t > t && G.t - t < 3 && !G.paused && now - was > 250000 && now - was < 5000000)
        freeze_write("the whole game", t, (now - was) / 1e6, "one frame took that long");
    was = now, t = G.t;
}
#else
static void freeze_watch(int r, const Band3D * m) { (void)r, (void)m; }
static void freeze_watch_crowd(void) { }
static void freeze_watch_frame(void) { }
#endif

// one of the band on a card, on the picture's stage (Options > Band on stage > Cardboard)
static void card_member(int r, Band3D * m3, const Band3DDraw * d3, const float m[3], double beat, bool playing, float on_beat)
{
    const bool mine = r == member_me();
    CardSong s = {.t = G.t, .beat = beat, .energy = fminf(1, G.band_loud * 1.25f), .playing = playing, .star = G.sp_active, .star_t = G.sp_on_t, .leap_t = G.leap_t,
                        .end_t = G.last_note_end, .failed = G.failed, .hit = mine ? G.hit_pulse : 0, .miss = mine ? G.miss_pulse : 0};
#ifndef __vita__
    static const char * see;
    static bool looked;
    if (!looked)
        looked = true, see = getenv("GHV_CARDSEE");     // tests: "spin", "leap" or "fall", every three seconds
    if (see && !strcmp(see, "spin"))
        s.star_t = floor(G.t / 3) * 3;
    else if (see && !strcmp(see, "leap"))
        s.leap_t = floor(G.t / 3) * 3;
    else if (see)
        s.failed = fmod(G.t, 3) > 1;
#endif
    const CardHold * h = cards_move(r, &s);
    cards_draw(r, m3, d3, G.t);
    // as bright as a print on that stage: the room's light, the show's colour in it, more on whoever the camera's on
    float light[3], glow[3];
    const bool near = G.focus == r || G.sp_active;
    for (int c = 0; c < 3; c++) {
        light[c] = fminf(1, 0.62f + 0.34f * G.stage_col[c] + 0.10f * G.key_col[c] + (near ? 0.08f : 0));
        glow[c] = G.sp_active ? (c == 2 ? 1 : c ? 0.65f : 0.35f) : G.key_col[c];
        if (mine && G.miss_pulse > 0.15f)
            light[c] *= c ? 0.55f : 1;
    }
    cards_shadow(r, h, m[0], m[1], m[2]);
    cards_put(r, h, m[0], m[1], m[2], light, glow, cfg.light_fx ? 0 : (near ? 0.42f : 0.20f) * (0.5f + 0.8f * on_beat * G.band_loud));
}

// What each of them is looking at, and their faces (alive.c), as things are this frame
static AliveNow alive_now[4];
static bool alive_on;
static void band_alive(double beat, double beat_len, int me)
{
    alive_on = false;
#ifndef __vita__
    static int off = -1;
    if (off < 0)
        off = getenv("GHV_NOALIVE") != NULL;        // tests: each alone, as their captures are
    if (off)
        return;
#endif
    if (!G.venue3d || G.cine_shot < 0)
        return;
    static double miss_t = -100;
    static int streak_was;
    if (jumbo_on) {
        alive_on = true;                // (the big screen's picture of the same moment)
        return;
    }
    if (streak_was >= 8 && G.streak == 0 && G.t > 0)
        miss_t = G.t;
    streak_was = G.streak;
    if (miss_t > G.t)
        miss_t = -100;
    AliveScene s = {.t = G.t, .shot = G.cine_shot != CS_LINE ? G.cine_who : -1, .beats = beat, .beat = (float)beat_len, .big = G.big_section, .rock = G.rock, .star = G.sp_active, .me = me, .miss_t = miss_t,
                    .up_t = G.ev.up, .last = G.last_note_end, .to_section = 1e9, .sung = -1};
    s.song = 2166136261u;
    for (const char * c = G.song ? G.song->name : ""; *c; c++)
        s.song = (s.song ^ (uint8_t)*c) * 16777619u;
    if (G.chart && G.section + 1 < G.chart->section_count)
        s.to_section = G.chart->sections[G.section + 1].time / 1e6 - G.t;
    if (G.band_part[1].mic > 0.4f) {
        s.sung = vox_mouth(G.t);
        s.sung = s.sung < 0 ? 0.3f : s.sung;
    }
    float x0 = 1e9f, x1 = -1e9f, z1 = -1e9f;
    for (int r = 0; r < 4; r++) {
        AliveWho * w = &s.who[r];
        const float * mk = venue3d_mark(G.venue3d, r);
        const bool fresh = G.live_t[r] > G.t - 0.6 && G.live_t[r] <= G.t + 0.1 && G.live_ends[r][0][1] != 0;
        w->here = G.band[r] && G.band3d[r];
        for (int c = 0; c < 3; c++) {
            w->head[c] = fresh ? G.live_ends[r][0][c] : mk[c] + (c == 1 ? r ? 1.62f : 1.25f : 0);
            const float * h = r == 0 || G.live_palm[r][1] != 0 ? G.live_palm[r] : NULL;
            w->work[c] = r == 1 ? mk[c] + (c == 1 ? 0.9f : c == 2 ? 3 : 0) : fresh && h && h[1] != 0 ? h[c] : mk[c] + (c == 1 ? 0.95f : c == 2 ? 0.35f : 0);
        }
        w->playing = G.band_part[r].on, w->solo = band_soloing(r);
        const Part * p = r == 1 ? NULL : G.band_part[r].part;
        int n = 0;
        for (int i = G.band_part[r].next; p && i < p->note_count && n < 40 && p->notes[i].time / 1e6 < G.t + 1.5; i++)
            n += p->notes[i].time / 1e6 >= G.t;
        w->busy = n / 1.5f;
        x0 = fminf(x0, mk[0]), x1 = fmaxf(x1, mk[0]), z1 = fmaxf(z1, mk[2]), s.mid[0] += mk[0] / 4, s.mid[1] += mk[1] / 4;
        s.struck[r] = tesla_struck[r];
    }
    s.half = fmaxf(1, (x1 - x0) / 2), s.mid[2] = z1;
    float ax[3][3];
    band3d_cam_axes(&fx_cam, ax[0], ax[1], ax[2]);
    for (int c = 0; c < 3; c++)
        s.eye[c] = -fx_cam.pos[c] + ax[2][c] * fx_cam.cam_dist;
    alive_tick(&s, alive_now);
    alive_on = true;
#ifndef __vita__
    if (getenv("GHV_ALIVELOG"))
        for (int r = 0; r < 4; r++)
            fprintf(stderr, "alive %.3f r%d at %.2f %.2f %.2f k %.2f smile %.2f strain %.2f brow %.2f mouth %.2f nod %.2f busy %.1f\n", G.t, r, alive_now[r].at[0], alive_now[r].at[1], alive_now[r].at[2], alive_now[r].k,
                    alive_now[r].smile, alive_now[r].strain, alive_now[r].brow, alive_now[r].mouth, alive_now[r].nod, s.who[r].busy);
#endif
}

static void draw_band(double beat)
{
    if (!G.marks)
        return;
    bool cine = G.cine_shot >= 0;
    CineCam cc = {0};
    if (cine)
        cc = cine_cam(beat);
    static const int order_stage[4] = {0, 1, 3, 2}, order_line[4] = {0, 3, 2, 1};
    const int * order = cine ? order_line : order_stage;
    double bpm = G.t > 0 ? (chart_quarters(G.chart, G.t + 0.5) - chart_quarters(G.chart, G.t)) * 120 : 120;
    // the loop's speed against the song's: halved or doubled only once the tempo is well past either end (chosen afresh
    // each frame, a song at 150 flipped it every frame - the band's loops jumped between two places in them, the
    // singer teleporting from pose to pose)
    static double speed = 1;
    if (G.t <= 0)
        speed = 1;                      // (a new song starts afresh)
    else if (bpm > 1) {
        while (bpm * speed > 165)
            speed *= 0.5;
        while (bpm * speed < 62)
            speed *= 2;
    }
    double phase = beat > 0 ? fmod(beat * speed, 4) / 4 : 0, beat_len = 60 / (bpm > 1 ? bpm : 120);
    stage_beat = beat_len;
    // they move to the song: how loud it is now, on the beat, more as the crowd comes round; Star Power and streaks
    // make everybody jump, and whoever plays your part answers each hit and flinches at each miss
    float pi = 3.14159265f, on_beat = fabsf(sinf((float)(beat * speed) * pi));
    float loud = audio_level() * 1.6f;
    loud = loud > 1 ? 1 : loud;
    G.band_loud += (loud - G.band_loud) * ease(0.12f);
    float mood = (G.rock < 0.33f ? 0.3f : 0.6f + G.rock * 0.9f) * (G.big_section ? 1.35f : 1);
    float bob = (1 - on_beat) * (1 - on_beat) * (0.04f + 0.14f * G.band_loud) * mood;   // down on the beat
    float sway = sinf((float)(beat * speed) * pi * 0.5f) * (0.05f + 0.13f * G.band_loud) * mood;
    float slump = G.rock < 0.33f ? (0.33f - G.rock) * 0.5f : 0;   // losing the crowd, they sag
    // and the last chord rings with everybody in the air
    float hop = G.sp_active || G.cheer > 0.25f || (G.t > G.last_note_end && G.band_loud > 0.03f) ? on_beat * 0.3f : 0;
    band_wander(beat);
    int me = member_me();
    band_alive(beat, beat_len, me);
    float lit[3];
    for (int i = 0; i < 3; i++)
        lit[i] = G.band3d[0] || G.band3d[2] ? 0.2f + G.stage_col[i] * 1.05f : 0.58f + G.stage_col[i] * 0.72f;       // (the drawn ones are inked dark: in the room's light alone they were shapes)
    uint32_t col = col3(lit, 1);
    // their shadows on the floor, and a pool of light under whoever the camera's on
    const Sprite * dot = atlas_get(res.stage, "dot");
    for (int r = 0; r < 4 && !cine && !band_dry; r++) {
        if (!G.band[r])
            continue;
        float m[3];
        member_spot(r, m);
        stage_point(&m[0], &m[1]);
        float w = m[2] * G.cam_z * (r ? 1.25f : 2.6f), h = w * 0.26f;
        if (r == G.focus) {
            gfx_blend(BLEND_ADD);
            gfx_sprite(dot, m[0] - w * 0.9f, m[1] - h * 0.9f, w * 1.8f, h * 1.8f, col3(G.key_col, 0.6f));
            gfx_blend(BLEND_ALPHA);
        }
        gfx_sprite(dot, m[0] - w / 2, m[1] - h / 2, w, h, RGBA(6, 3, 12, 190));
    }
    if (cine && !band_dry) {
        // the stage under them: the venue's own floor out of focus, running off into the dark, and each one's shadow
        Band3DDraw cam = {.cx = cc.cx, .cy = cc.cy, .ppm = cc.ppm, .cam_yaw = cc.yaw, .cam_pitch = cc.pitch, .cam_dist = cc.dist, .cam_roll = cc.roll};
        bool line = G.cine_shot == CS_LINE;
        float at[3];
        cine_target(at);
        float fy = line ? -1.2f : -G.cine_aim[1], near_z = fminf(cc.dist * 0.85f, 5), far_z = -9;
        float fl[3];
        for (int c = 0; c < 3; c++)
            fl[c] = fminf(1, 0.22f + 0.5f * G.stage_col[c]);
        uint32_t near_c = col3(fl, 0.96f), far_c = col3(fl, 0);
        const float fp[4][3] = {{-12, fy, far_z}, {12, fy, far_z}, {12, fy, near_z}, {-12, fy, near_z}};
        const float fuv[4][2] = {{0.15f, 0.66f}, {0.85f, 0.66f}, {1, 0.99f}, {0, 0.99f}};
        const uint32_t fc[4] = {far_c, far_c, near_c, near_c};
        band3d_begin(false);
        if (!G.venue3d)
            band3d_quad(&cam, fp, G.venue_blur ? G.venue_blur : G.venue, fuv, fc);
        for (int r = 0; r < 4; r++) {
            if (!G.band[r] || !G.band3d[r] || (!line && r != G.cine_who) || G.venue3d)
                continue;       // (in a World Tour venue each one's shadow follows their hips: drawn with them)
            float mk[3];
            cine_mark(r, mk);
            float sx = mk[0] - at[0], sz = mk[2] - at[2];
            float sy = mk[1] - at[1] + 0.02f, rad = r ? 0.55f : 1.5f, deep = r ? 0.42f : 1.1f;
            const float sp[4][3] = {{sx - rad, sy, sz - deep}, {sx + rad, sy, sz - deep}, {sx + rad, sy, sz + deep}, {sx - rad, sy, sz + deep}};
            const float suv[4][2] = {{dot->u0, dot->v0}, {dot->u1, dot->v0}, {dot->u1, dot->v1}, {dot->u0, dot->v1}};
            uint32_t sc = RGBA(4, 2, 10, 170);
            const uint32_t scol[4] = {sc, sc, sc, sc};
            band3d_quad(&cam, sp, dot->tex, suv, scol);
        }
        band3d_end();
    }
    // lit from the rig above: heads in the show's colour, legs in shade (band_strip)
    for (int i = 0; i < 3; i++) {
        strip_top[i] = 1.12f + G.key_col[i] * 0.4f * (0.6f + 0.4f * G.band_loud);
        strip_bot[i] = 0.6f + G.stage_col[i] * 0.15f;
    }
    int nearer[4];
    if (!cine && G.shot >= CLOSE) {
        for (int i = 0; i < 4; i++) {
            int at = i;
            for (; at > 0 && G.marks[nearer[at - 1]][2] > G.marks[i][2]; at--)
                nearer[at] = nearer[at - 1];
            nearer[at] = i;
        }
        order = nearer;
    }
    for (int i = 0; i < 4; i++) {
        int r = order[i & 3];
        Tex * t = G.band[r];
        if (!t || (!cine && G.shot >= CLOSE && G.marks[r][2] < 12))
            continue;
        float m[3];
        member_spot(r, m);
        // cell size, pixels per metre and the cell's bottom edge in metres, as in tools/band.py
        // (the standing members' sheets come in more than one size: cells 170 x 256 at 120 px/m, or 1.5 times that)
        float cw = r == 0 ? 266 : t->w / 8.0f, ch = r == 0 ? 232 : cw * (256.0f / 170), ppm = r == 0 ? 88 : 120 * cw / 170;
        float y0 = r == 0 ? -0.62f : -0.08f;
        // each plays when their part does (no music, no playing), and between parts holds still
        BandPart * bp = &G.band_part[r & 3];
        // (a member with a chart plays it whatever the music's level: with the music turned down, or a quiet part, the
        // drummer sat idle through the notes)
        bool playing = band_playing(r, beat_len) && (G.band_loud > 0.03f || (r != 1 && G.band_part[r].part));
        bool anew = rest_tick(r, playing);
        bp->on = playing;
#ifndef __vita__
        if (playing != bp->was)
            plat_log("band: member %d %s at %.2f", r, playing ? "plays" : "stops", G.t);
        bp->was = playing;
#endif
        if (r >= 2)
            bp->cell = band_groove_cell(bp, phase, playing, r == me);
        else if (playing && r != 1) {
            bp->cell = band_cell(r, bp, beat);
            bp->cell_frac = band_cell_frac;
        }
        int f = bp->cell;
        stage_point(&m[0], &m[1]);
        m[2] *= G.cam_z;
        {
            // a near shot mustn't take their heads off the top of the screen, jumping included: they shrink to fit,
            // feet where they stand
            float tall = r == 0 ? 2.0f : 2.35f, room = m[1] - 8;
            if (m[2] * tall > room && room > 40)
                m[2] = room / tall;
        }
        float s = m[2] / ppm, w = cw * s, h = ch * s;
        // the kit stays where it stands; what's on their feet moves from the knees up, and a jump leaves the stage
        float bottom = m[1] - y0 * m[2] - (r ? hop : 0) * m[2];
        // Star Power goes on and the front line spins round in the air, one after the other: a card turning about its
        // middle, edge-on halfway, its back (the picture mirrored) at the half turn
        float spun = (float)(G.t - G.sp_on_t) - (r == 1 ? 0.12f : r == 3 ? 0.24f : 0);
        // the sheets have World Tour's own Star Power jump (tools/band.py rows 6-7): that instead of the spin
        bool rows8 = t->h >= (int)ch * 8;
        // (World Tour's models from the disc have no jump of their own: the frames there are their singing, and lifted by
        // this table the singer floated up and down stiff as a board - the user: "their weird ass jump, they just get moved
        // up and down". They play on through it instead; GHV_DISCJUMP=1 the old lift)
        bool lift_ok = !G.band3d[r] || G.band_rise[r];
#ifndef __vita__
        if (getenv("GHV_DISCJUMP"))
            lift_ok = true;
#endif
        const float * rise = G.band_rise[r] ? G.band_rise[r] : r == 1 && lift_ok ? singer_rise : NULL;
        bool jumps = r && rows8 && rise && G.sp_on_t > 0;
        float jump_up = 0;                 // the jump's height now (metres, World Tour's table)
        int jump_f = -1, next_f = -1;      // next_f: the frame after f, f_frac of the way to it (the 3D band's in-between)
        int sing_bar = 0;                   // which bar of her singing loops the singer's on
        float f_frac = 0;
        float leapt = (float)(G.t - G.leap_t) - (r == 1 ? 0.12f : r == 3 ? 0.24f : 0);
        // (not out of a moment of theirs: the jump took the pose over in one frame, the moment back in one frame after -
        // a crouching singer popped up 26 cm at Star Power. They go on with their own move)
        bool in_moment = r >= 1 && G.perf[r] && G.band3d[r] && G.leap_t > 0 && disc_perf_busy(G.perf[r], G.leap_t + BAND_LEAD - 0.1,
                                                                                                    G.leap_t + BAND_LEAD + 1.85 + 0.5);
        in_moment = in_moment || (r >= 2 && bp->rest > 0.3f);       // (nor one who's waiting for their part: it's the players who jump)
#ifndef __vita__
        if (getenv("GHV_JUMPOVERMOMENT"))
            in_moment = false;      // tests: the jump over the moment, as before
#endif
        // World Tour's own rockers jump as World Tour's do (disc_leap_open): the three of them together, then each their own way,
        // turn about. Not a singer with words to sing before they'd land
        const bool from_disc = G.perf_rocker[r][0] != 0;
        if (from_disc && G.leap_t > 0 && G.leap_seen[r] != G.leap_t) {
            G.leap_seen[r] = G.leap_t;
            int n = G.leap_n[r]++, have = 0;
            while (have < LEAPS && G.leap[r][have])
                have++;
            G.leaping[r] = NULL;
            if (r && have && !in_moment && G.t - G.leap_t < 0.3 && !(r == 1 && vox_busy(G.leap_t - 0.1, G.leap_t + 1.4))) {
                G.leaping[r] = G.leap[r][n % 2 && have > 1 ? 1 + n / 2 % (have - 1) : 0];
                disc_leap_go(G.leaping[r], G.t + BAND_LEAD);
            }
        }
        if (r && rows8 && rise && !from_disc && G.leap_t > 0 && leapt > 0 && leapt < SINGER_JUMP_S && !in_moment) {
            float kf = leapt / SINGER_JUMP_S * 16;
            int k = (int)kf;
            k = k > 15 ? 15 : k;
            jump_f = 48 + k;
            next_f = 48 + (k < 15 ? k + 1 : 15);
            f_frac = k < 15 ? kf - (float)k : 0;
            jump_up = rise[k] + (k < 15 ? (rise[k + 1] - rise[k]) * f_frac : 0);
            // as high as the shot has room for above their heads (a third of it always shows)
            float lift = rise[k] * m[2], room = bottom - 2.0f * m[2] - 6;
            bottom -= fminf(lift, fmaxf(room, 0) + lift * 0.33f);
            if (r >= 2)
                f = jump_f;
        }
        if (r == 0 && rows8) {
            // the drummer: clicking the sticks over the kit through the count-in and once the last chord rings (GHWT's
            // armsup), its idle while their part rests
            bool ends = G.t < 0 || (G.t > G.last_note_end && G.last_note_end > 0);
            if (ends || !playing) {
                double fi = fmod(fmod(ends ? beat : beat * speed, 2) + 2, 2) / 2 * 8;
                int base = ends ? 56 : 48, i = (int)fi % 8;
                f = base + i;
                next_f = base + (i + 1) % 8;    // (a loop: its last frame runs into its first)
                f_frac = (float)(fi - floor(fi));
            }
        }
        // the big sections (choruses, solos, the outro, the chart's chorus and frenzy looks, Star Power) in each one's
        // wilder GHWT loop: the same cells on its other sheet
        const bool wild_now = G.sp_active || hard_at(r, G.t);
        bool wild = G.band_alt[r] && wild_now;
        Tex * ts = wild ? G.band_alt[r] : t;                // the singer's singing frames
        if (wild && r >= 2 && jump_f < 0 && f < 48)
            t = G.band_alt[r];
        if (r && !jumps && spun > 0 && spun < 0.6f) {
            float k = spun / 0.6f;
            k = k * k * (3 - 2 * k);
            w *= cosf(k * 2 * pi);
            bottom -= sinf(k * pi) * 0.22f * m[2];
        }
        float dip = (r ? bob * (playing ? 1 : 0.5f) + bp->pulse * 0.05f : bob * 0.3f + bp->pulse * 0.035f) * m[2] +
                    slump * m[2];
        // the guitars' bodies move in their pictures now: the card's own sway only adds a little
        float lean = (r ? (i & 1 ? sway : -sway) * (playing ? 1 : 0.4f) * (r >= 2 ? 0.45f : 1) : 0) * m[2];
        if (r >= 2) {
            // They stand on their marks (band_wander keeps them there), so no foot-to-foot walking bob: it read as
            // shuffling in place. Their side-to-side life comes from the clips themselves.
            lean += bp->front * (i & 1 ? 0.14f : -0.14f) * m[2];
            // your whammy on a ringing note: they shake the neck with it
            if (r == me && G.whammy > 0.15f && G.t < bp->held) {
                lean += sinf((float)G.t * 34) * G.whammy * 0.045f * m[2];
                dip += fabsf(sinf((float)G.t * 17)) * G.whammy * 0.03f * m[2];
            }
        }
        uint32_t tint = col;
        if (r == me) {
            // the kit's in the drummer's picture, and it stays where it stands
            dip += G.hit_pulse * (r ? 0.08f : 0.015f) * m[2];
            lean += sinf((float)G.t * 70) * G.miss_pulse * (r ? 0.12f : 0.02f) * m[2];
            if (G.miss_pulse > 0.15f)
                tint = RGBA(255, 110, 90, 255);
        }
        bp->pulse *= powf(0.82f, G.fstep);
        if (r == 1) {
            // the mic comes up for a line and goes down after it: raised over a third of a second, starting half a
            // second before the words (it snapped up in a tenth, just before them)
            bool words = !(G.song && G.song->instrumental && !G.vocal);     // an instrumental: the mic stays down
            bool charted = vox_mouth(G.t) >= 0;
            // (held up through the gaps between lines - a next line within 2 s, the last one under 1.5 s gone - and down
            // only for a real break: dropped and raised for every breath it bobbed all song - the user: "the singer ...
            // the animation feels random")
            bool line_near = vox_singing(G.t + 0.45) || vox_singing(G.t + 2.0) || vox_singing(G.t - 1.5);
            float want = playing || (words && charted && line_near) ? 1 : 0, step = want - bp->mic;
            // Singer: raise naturally over one or two beats for a real line, but lower sooner only after a real break.
            // This keeps the mic at the mouth during short breaths instead of pumping to the loop on every syllable.
            float mic_speed = step > 0 ? 0.038f : 0.055f;
            bp->mic += (step > mic_speed ? mic_speed : step < -mic_speed ? -mic_speed : step) * fminf(G.fstep, 2);
        }
        Band3D * m3 = G.band3d[r];
        // a close shot is of one of them, and the rest are still on the stage behind (their far bodies): it was empty
        bool behind = cine && G.cine_shot != CS_LINE && r != G.cine_who;
        if (cine && !m3)
            continue;
        if (behind) {
            // standing between the camera and the one it's on (the singer before the kit): decided at the shot's start
            static double way_shot[4] = {-1e9, -1e9, -1e9, -1e9};
            static bool way[4];
            if (way_shot[r] != G.cine_t0) {
                way_shot[r] = G.cine_t0;
                way[r] = cine_in_the_way(r);
            }
            if (way[r])
                continue;
        }
        if (m3) {
            // World Tour's model, posed by the same frames the sheet has, two of them blended so it moves smoothly
            Band3DDraw d3 = {0};
            // (when it's asked for: band3d_draw stamps it too, but where they were last drawn is asked before that (band3d_anchor), and without it the
            // answer was where their loop has them - somewhere else all through a blend from one move to the next, and the lens went there)
            d3.stamp = old_ride() ? 0 : band3d_clock(m3);
            int spline_fa = -1, spline_fb = -1;     // (the curve only for the pair it was set for)
            d3.footlock = r >= 1;                   // (the drummer sits: his feet are on the pedals)
#ifndef __vita__
            if (getenv("GHV_NOFOOTLOCK"))
                d3.footlock = false;
#endif
            d3.hands.ga = -1;
            {
                // a blink every 2 to 6 seconds, each member on their own clock, shut and open in a sixth of a second
                static double blink_at[4];
                static uint32_t blink_seed = 0x9e3779b9u;
                if (G.t < blink_at[r] - 10 || blink_at[r] == 0) {
                    blink_seed = blink_seed * 1664525u + 1013904223u;
                    blink_at[r] = G.t + 0.5 + (blink_seed >> 8) % 4000 / 1000.0;
                }
                float in = (float)(G.t - blink_at[r]);
                if (in >= 0 && in < 0.16f)
                    d3.blink = sinf(in / 0.16f * pi);
#ifndef __vita__
                if (getenv("GHV_BLINK"))        // tests: the eyes held this far shut
                    d3.blink = (float)atof(getenv("GHV_BLINK"));
#endif
                else if (in >= 0.16f) {
                    blink_seed = blink_seed * 1664525u + 1013904223u;
                    blink_at[r] = G.t + 2 + (blink_seed >> 8) % 4000 / 1000.0;
                }
            }
            if (jump_f < 0) {
                // the head nods to the music: down on every beat, up through the off-beat, harder as the song gets
                // loud and the crowd comes round; the guitars most, the drummer a little less, the singer a touch
                // (the mic stays at the mouth), half as much while their part rests
                double bt = beat * speed;
                // (each beat's dip a little different: the same curve every beat is a metronome, not a player)
                float wob = 0.035f * sinf((float)(bt * 0.7 + r * 1.9f));
                float k = powf(0.5f + 0.5f * cosf((float)(bt - floor(bt) + wob) * 2 * pi), 1.5f);
                float deg = r >= 2 ? 13 : r == 0 ? 9 : bp->mic > 0.5f ? 2.5f : 5;
                float e = (0.45f + 0.55f * G.band_loud) * fminf(mood, 1.3f) * (playing ? 1 : 0.5f);
                deg *= e * (0.82f + 0.18f * sinf((float)(bt * pi * 0.5f) + r * 2.1f));
                d3.nod = k * deg * pi / 180;
                // and the head living through it: a slow turn and tilt, two periods that never line up (not a new loop),
                // wider while their part rests (looking about), held front while she sings into the mic
                float ph = r * 1.7f, tt = (float)G.t;
                float live = (playing ? 1 : 1.6f) * (0.35f + 0.65f * fminf(mood, 1.2f)) * (0.55f + 0.45f * G.band_loud);
                float yaw = sinf(tt * 0.23f + ph) + 0.55f * sinf(tt * 0.117f + ph * 2.3f);
                float rol = sinf(tt * 0.19f + ph + 2.1f) + 0.45f * sinf(tt * 0.31f + ph * 1.4f);
                if (r == 1 && bp->mic > 0.5f) {
                    // The singing performer looks with the phrase, not with an independent idle animation.
                    yaw *= 0.22f;
                    rol *= 0.55f;
                }
                d3.headyaw = yaw * 2.4f * live * pi / 180;
                d3.headroll = rol * 1.7f * live * pi / 180;
                // the body's own weight, slower than the head and on periods that never line up with a bar: a lean,
                // a shift from one leg to the other, and the knees giving on the beat. It is what the four-bar loop
                // cannot be (the user: "i just hate the loop, its so lifeless")
                float byw = sinf(tt * 0.173f + ph * 1.7f) + 0.55f * sinf(tt * 0.071f + ph * 2.9f);
                float brl = sinf(tt * 0.149f + ph + 0.7f) + 0.45f * sinf(tt * 0.097f + ph * 2.3f);
                if (r == 1 && bp->mic > 0.5f) {
                    byw *= 0.5f;        // (into the mic she holds still)
                    brl *= 0.6f;
                }
                d3.body_yaw = byw * 3.0f * live * pi / 180;
                d3.body_roll = brl * 2.0f * live * pi / 180;
                d3.body_bob = -k * (r >= 2 ? 0.024f : r == 0 ? 0.014f : 0.010f) * e;
#ifndef __vita__
                if (getenv("GHV_NOBODY"))       // tests: without the layer, to see what it adds
                    d3.body_yaw = d3.body_roll = d3.body_bob = 0;
                if (getenv("GHV_BODYLOG"))
                    fprintf(stderr, "body r%d t%.2f yaw%.2f roll%.2f bob%.1f\n", r, G.t, d3.body_yaw * 180 / pi,
                            d3.body_roll * 180 / pi, d3.body_bob * 1000);
#endif
            }
            if (r == 1 && bp->mic > 0.3f && jump_f < 0) {
                // the singer's mouth: open on the sung notes (a syllable's start wide, then held a little open),
                // shut between them; with no chart for them, in time with the beat while the mic's up
                float open = vox_mouth(G.t);
                if (open < 0 && G.vox_stem >= 0 && ear.peak > 0.02f) {
                    // no chart: her mouth with the recorded voice, as loud as it is
                    float lv = audio_stem_level(G.vox_stem, false);
                    open = lv > 0.012f ? fminf(1, 0.25f + lv / (ear.peak * 0.6f)) : 0;
                } else if (open < 0)
                    open = 0.3f + 0.4f * fabsf(sinf((float)(phase * 3.14159265 * 4)));
                d3.mouth = open * bp->mic;
                d3.mic_up = bp->mic * bp->mic * (3 - 2 * bp->mic);
#ifndef __vita__
                if (getenv("GHV_NOMOUTH"))
                    d3.mouth = 0;           // tests: the capture's own jaw only
#endif
            }
            bool alt3 = wild_now && band3d_frames(m3, true) > 0;
            // where the jump's frames are: after the groove's steps x 3 (48 in a 16-step loop)
            int jo = r >= 2 && !alt3 ? 3 * band3d_steps(m3) - 48 : 0;
            d3.fa = d3.fb = f;
            // the drummer's own performance in this song (World Tour's motion capture of the whole song): him as World
            // Tour has him, the song's time, every frame (the grooves and strokes are for the songs without one)
            bool perf = false;
            float waiting = 0;
#ifndef __vita__
            static int noperf = -1;                 // tests: the generated grooves, to see the hands they author
            if (noperf < 0)
                noperf = getenv("GHV_NOPERF") != NULL;
            if (r == 0 && G.perf[0] && !noperf && jump_f < 0 && disc_drum_bones(G.perf[0]) <= band3d_bones(m3)) {
#else
            if (r == 0 && G.perf[0] && jump_f < 0 && disc_drum_bones(G.perf[0]) <= band3d_bones(m3)) {
#endif
                float * live = band3d_live(m3);
                if (live && disc_drum_pose(G.perf[0], G.t + BAND_LEAD, live)) {
                    band3d_live_done(m3, live, disc_drum_bones(G.perf[0]));
                    d3.live = live;
                    d3.fa = d3.fb = BAND3D_LIVE;
                    d3.wb = 0;
                    perf = true;
                }
            }
            // the song's last hit struck: what World Tour's drummer does then, out of whatever this one was at
            float ending = r == 0 && G.drum_end && G.ending_at[0] > 0 && jump_f < 0 && disc_drum_bones(G.drum_end) <= band3d_bones(m3)
                               ? clamp01((float)(G.t + BAND_LEAD - G.ending_at[0]) / 0.45f) : 0;
            // or a silence long enough to wait in: what one of World Tour's does then, there and back again
            if (r == 0 && ending <= 0 && !perf && G.drum_wait && bp->rest > 0 && jump_f < 0 && disc_drum_bones(G.drum_wait) <= band3d_bones(m3)) {
                const double L = 24.5, u = fmod(bp->rest_pos + 0.5, 2 * L);
                float * live = band3d_live(m3);
                if (live && disc_drum_pose(G.drum_wait, 1.0 + (u < L ? u : 2 * L - u), live)) {
                    band3d_live_done(m3, live, disc_drum_bones(G.drum_wait));
                    d3.live = live;
                    waiting = bp->rest * bp->rest * (3 - 2 * bp->rest);
                }
            }
            if (ending > 0) {
                static float then[128 * 12];
                float * live = band3d_live(m3);
                const int nb = disc_drum_bones(G.drum_end);
                ending = ending * ending * (3 - 2 * ending);
                if (live && nb <= 128 && disc_drum_pose(G.drum_end, G.t + BAND_LEAD, then)) {
                    const bool from_own = perf && ending < 1;           // (his own capture's still in there: from that)
                    for (int i = 0; i < nb * 12; i++)
                        live[i] = from_own ? live[i] + (then[i] - live[i]) * ending : then[i];
                    band3d_live_done(m3, live, nb);
                    d3.live = live;
                    if (from_own)
                        ending = 1;
                } else
                    ending = 0;
            }
            int groove = !perf && r == 0 && jump_f < 0 && f < 48 && f == bp->cell && band3d_frames(m3, false) >= 128
                             ? drum_groove(bp, beat_len, band3d_frames(m3, false) >= 224) : -1;
            if (groove >= 0) {
                // keeping time: World Tour's groove on that cymbal, a bar in 32 steps on the song's beat, on a curve
                // from step to step as the guitarists' are (64-95 the hi-hat's, 96-127 the ride's)
                int base = 64 + groove * 32;
                double p32 = phase * 32;
                int st = (int)floor(p32) % 32;
                if (st < 0)
                    st += 32;
                d3.fa = base + st;
                d3.fb = base + (st + 1) % 32;
                d3.wb = (float)(p32 - floor(p32));
                d3.spline = true;
                d3.fp = base + (st + 31) % 32;
                d3.fn = base + (st + 2) % 32;
                spline_fa = d3.fa, spline_fb = d3.fb;
                bp->drum_from = -1;
            } else if (!perf && r == 0 && f < 48 && f == bp->cell) {
                // a stroke: between its frames as far as it's got. A new one (another drum's, or the same again) comes
                // from where the last left him, mixed into its own frames as the stick winds up, all its own by the time
                // it lands: each began at its own first frame, and he snapped from one drum's pose to the next's (a
                // tenth of a metre at the head, every beat)
                int last = bp->drum_last;
                if (last >= 0 && last < 48 && (f / 8 != last / 8 || f % 8 < last % 8))
                    bp->drum_from = last;
                int nf = f % 8 < 7 ? f + 1 : f;
                float pos = (float)(f % 8) + bp->cell_frac, w = pos >= 3 ? 1 : pos / 3;
                w = w * w * (3 - 2 * w);
                if (w < 1 && bp->drum_from != f && bp->drum_from >= 0 && bp->drum_from < 48) {
                    d3.fa = d3.fa2 = bp->drum_from;
                    d3.fb = f;
                    d3.fb2 = nf;
                    d3.wb = w;
                    d3.w2 = bp->cell_frac > 0.001f ? bp->cell_frac : 0.001f;
                } else {
                    d3.fb = nf;                 // the stroke between its frames
                    d3.wb = bp->cell_frac;
                }
            }
            if (r == 0)
                bp->drum_last = f;
            if (r == 0 && !kit_off()) {
                // his arms: on every note, over whatever the loop has them do
                static double was;
                // (World Tour's captures of him too: the body's theirs, but their sticks went by the snare 17 cm off, the ride 32, the floor
                // tom 63. Where the part's silent the capture has its arms: a stick twirled, a hand in the air)
                const bool on = kit_sticks(beat, beat_len, d3.stick) && jump_f < 0 && (playing || perf) && G.t > -beat_len;
                const float step = (float)fmin(fmax(G.t - was, 0), 0.1) / 0.35f;
                was = G.t;
                kit.w += on ? step : -step;
                kit.w = kit.w < 0 ? 0 : kit.w > 1 ? 1 : kit.w;
                d3.sticks = kit_ease(kit.w);
                kit_ring(G.t + BAND_LEAD, d3.cymbal);
                d3.thump = kit_thump(beat, beat_len);
                d3.kick = kit_foot(beat, beat_len);
#ifndef __vita__
                if (getenv("GHV_KITLOG"))
                    plat_log("kit t %.3f clock %.4f on %d (perf %d jump %d playing %d) w %.2f | L %d>%d %.2f lift %.2f | R %d>%d %.2f lift %.2f | loop %d", G.t, plat_now_us() / 1e6, on, perf, jump_f, playing, kit.w, d3.stick[0].from, d3.stick[0].to,
                             d3.stick[0].go, d3.stick[0].lift, d3.stick[1].from, d3.stick[1].to, d3.stick[1].go, d3.stick[1].lift, groove);
#endif
            }
#ifndef __vita__
            if (r == 0 && getenv("GHV_DRUMFLOG"))
                plat_log("drumf %.3f f %d cell %d fa %d fb %d wb %.2f groove %d perf %d jump %d", G.t, f, bp->cell, d3.fa,
                         d3.fb, d3.wb, groove, perf, jump_f);
#endif
            if (next_f >= 0 && (jump_f >= 0 || (r == 0 && f >= 48 && !perf))) {
                // between the sheet's frames, as far as the time is: a jump, the drummer's idle and his last chord ran
                // at the sheet's 8 or 16 frames (a step every few frames: it moved, stopped, moved)
                d3.fa = jump_f >= 0 ? jump_f + jo : f;
                d3.fb = next_f + (jump_f >= 0 ? jo : 0);
                d3.wb = f_frac;
            }
            if (ending > 0 || waiting > 0) {
                const float w_ = ending > 0 ? ending : waiting;
                if (w_ >= 1)
                    d3.fa = BAND3D_LIVE;
                d3.fb = BAND3D_LIVE;
                d3.wb = w_ >= 1 ? 0 : w_;
                d3.w2 = 0;
                d3.spline = d3.alt_b = false;
            }
            if (r >= 2 && jump_f < 0 && f < 48) {
                // the strum hand: a stroke for every note, begun a moment early so it crosses the strings on it. Notes
                // close together are picked down, up, down; a lone one is a down stroke that rings there and comes back.
                // The hand stays over the strings (the strum clip's middle to its bottom pose): the clip's whole
                // wind-up swung the arm from the neck joint down to the body at every note, and a fast part threw the
                // whole figure about
                // (the stroke a strum's size: the two poses are 21 cm apart at the hand, and 1.2 -> 2.0 crossed 17 cm
                // of it in a frame or two on every note - the arm twitched at each one, "the guitarist arm wiggles".
                // Now ~10 cm in about 70 ms, as a hand strums)
                float STRUM_UP = 1.3f, STRUM_DOWN = 2.0f, STRUM_REST = 1.6f;
                bool missed = r == me && G.miss_pulse > 0.5f;
                float goal = bp->strum_goal, fast = 0.5f / 0.07f, slow = 2 / 0.25f, rate = fast;
#ifndef __vita__
                if (getenv("GHV_BIGSTRUM")) {           // tests: the old stroke
                    STRUM_UP = 1.2f, STRUM_DOWN = 2.0f, STRUM_REST = 1.5f;
                    fast = 2 / 0.055f;
                }
#endif
                if (bp->part && playing) {
                    if (bp->hit_t < 1e8 && G.t > bp->hit_t - 0.03 - BAND_LEAD && bp->strum_for != bp->hit_t && !missed) {
                        bool quick = bp->hit_t - bp->strum_last < 0.28;
                        const double was_last = bp->strum_last;
                        goal = quick && goal > STRUM_UP ? STRUM_UP : STRUM_DOWN;
                        bp->swing_to = frets_count(bp->hit_frets) > 1 ? 0.092f : 0.036f;       // (chords swung through, notes picked: all of them were the one small twitch)
                        if (quick && bp->hit_t - was_last < 0.13)
                            bp->swing_to = fminf(bp->swing_to, 0.045f);     // (nobody swings that wide that fast)
                        bp->strum_for = bp->strum_last = bp->hit_t;
                    } else if (G.t - bp->strum_last > 0.24 && !(G.t < bp->held - 0.05 && bp->hit_t - G.t > 0.3)) {
                        goal = bp->swing > 0.06f ? STRUM_UP : STRUM_REST;       // back over the strings, ready for the next (a strummer's hand up, a picker's at them)
                        rate = slow;
                    }
                } else if (!bp->part && playing) {
                    goal = fmod(phase * 8, 1) < 0.5 ? STRUM_DOWN : STRUM_UP;   // no chart for them: eighths, down and up
                } else {
                    goal = STRUM_REST;
                    rate = slow;
                }
                bp->strum_goal = goal;
                static int linstrum = -1;
#ifndef __vita__
                if (linstrum < 0)
                    linstrum = getenv("GHV_LINSTRUM") != NULL || getenv("GHV_BIGSTRUM") != NULL;
#else
                linstrum = 0;
#endif
                if (linstrum) {
                    float step = rate * G.fstep / 60, gap = goal - bp->strum_pos;
                    bp->strum_pos += gap > step ? step : gap < -step ? -step : gap;
                } else {
                    // a hand's stroke: on a critically damped spring to the goal, speeding up and easing out, never past
                    // it. At a fixed speed it set off and stopped dead, reversed in a frame: the arm ticked at every
                    // note (the user's "the strum arm is wiggling"). Stiff enough to cross in ~60 ms for a strum, softer
                    // back to rest
                    const float wide = (bp->swing - 0.036f) / 0.056f;
                    float om = rate == slow ? 14.0f - 4 * wide : 38.0f - 8 * wide, h = G.fstep / 60 / 4;
                    for (int it = 0; it < 4; it++) {
                        float acc = om * om * (goal - bp->strum_pos) - 2 * om * bp->strum_vel;
                        bp->strum_vel += acc * h;
                        bp->strum_pos += bp->strum_vel * h;
                    }
                }
                if (bp->strum_pos < STRUM_UP)
                    bp->strum_pos = STRUM_UP, bp->strum_vel = fmaxf(bp->strum_vel, 0);   // (never the wind-up pose)
                if (bp->strum_pos > 2)
                    bp->strum_pos = 2, bp->strum_vel = fminf(bp->strum_vel, 0);          // (nor below the strings)
                int s0 = 1;
                d3.alt_a = d3.alt_b = alt3;
                // the groove's steps (16 a bar; a song's own loop 48, every third of World Tour's frames)
                int ns = alt3 ? 16 : band3d_steps(m3), st = (int)(phase * ns) % ns;
                // the loop coming round: World Tour's bar doesn't end where it begins, and the bass and guitar jumped
                // there (most of their sharp turns, measured, at that one step): followed over a fifth of a second
                // there, not snapped (the strums elsewhere stay exact)
                if (st < bp->groove_was && bp->groove_was >= ns - 2 && st <= 1) {
#ifndef __vita__
                    if (!getenv("GHV_NOLOOPCLOSE"))
#endif
                    {
                        bp->wrap_until = G.t + 0.20;
                    }
                }
                bp->groove_was = st;
                if (st < 0)
                    st += ns;
                d3.fa = st * 3 + s0;
                d3.fb = ((st + 1) % ns) * 3 + s0;             // the groove's next step
                d3.wb = (float)fmod(phase * ns, 1);
                if (d3.wb < 0)
                    d3.wb += 1;
                d3.fa2 = d3.fa + 1;
                d3.fb2 = d3.fb + 1;
                d3.w2 = bp->strum_pos - (float)s0;
                d3.stroke = (bp->strum_pos - 1.65f) / 0.35f;
                bp->swing_to = bp->swing_to > 0 ? bp->swing_to : 0.036f;
                bp->swing += (bp->swing_to - bp->swing) * (1 - expf(-(bp->swing_to > bp->swing ? 22 : 9) * G.fstep / 60));
                d3.swing = bp->swing;
                // the groove's steps on a curve (straight from step to step, it moved like a robot)
                d3.spline = true;
                d3.fp = ((st + ns - 1) % ns) * 3 + s0;
                d3.fn = ((st + 2) % ns) * 3 + s0;
                d3.fp2 = d3.fp + 1;
                d3.fn2 = d3.fn + 1;
                spline_fa = d3.fa, spline_fb = d3.fb;
            } else if (r == 1) {
                if (jump_f < 0) {
                    // the two loops (the mic down, 16 frames a bar; singing, 32) mixed by where the mic is, each between
                    // its frames as far as the time is: frame by frame, she moved six to thirteen times a second and
                    // stood still between
                    // (World Tour's singers at the speed they were captured at: a loop's 2.4 seconds of one, whatever the song's bar
                    // is. At a bar a loop they went half as fast again in a quick song)
                    double bars = beat > 0 ? beat * speed / 4 : 0, ph = phase;
                    if (from_disc && G.t > 0)
                        bars = G.t / 2.4, ph = bars - floor(bars);
#ifndef __vita__
                    if (getenv("GHV_SINGBARS"))
                        bars = beat > 0 ? beat * speed / 4 : 0, ph = phase;     // tests: as before
#endif
                    double p16 = ph * 16, p32 = ph * 32;
                    int i16 = (int)p16 % 16, i32 = (int)p32 % 32;
                    // the bar she's on, of the song's own few (else the one bar over and over)
                    int nb = alt3 ? 1 : band3d_sing_bars(m3), bar = (int)fmod(floor(bars), nb);
                    sing_bar = bar;
                    // the mic-down loop coming round: its last frame isn't its first (an elbow 73 degrees off: every
                    // singer's arm snapped there each bar) - followed over a third of a second, as the guitars' wraps
                    if (i16 < bp->groove_was && bp->groove_was >= 14 && i16 <= 1 && bp->mic < 0.5f) {
#ifndef __vita__
                        if (!getenv("GHV_NOLOOPCLOSE"))
#endif
                            bp->wrap_until = G.t + 0.35;
                    }
                    bp->groove_was = i16;
                    int base = bar ? 64 + (bar - 1) * 32 : 0, nbar = (bar + 1) % nb, nbase = nbar ? 64 + (nbar - 1) * 32 : 0;
                    d3.fa = 32 + i16;                             // mic down
                    d3.fb = base + i32;                           // singing
                    d3.fa2 = 32 + (i16 + 1) % 16;
                    d3.fb2 = i32 < 31 ? base + i32 + 1 : nbase;
                    d3.alt_b = alt3;
                    d3.wb = bp->mic * bp->mic * (3 - 2 * bp->mic);     // eased in and out
                    // (one share for both pairs: each loop's own, mixed as the loops are)
                    d3.w2 = (float)(p16 - floor(p16)) * (1 - d3.wb) + (float)(p32 - floor(p32)) * d3.wb;
                    if (d3.w2 < 0.001f)
                        d3.w2 = 0.001f;         // (0 is "no second pair")
                    bool settled = bp->mic >= 0.999f || bp->mic <= 0.001f;
#ifndef __vita__
                    settled = settled && !getenv("GHV_SINGLINEAR");     // tests: the straight-line way, to compare
#endif
                    if (settled) {
                        // On one loop (the mic up singing, or down), its frames on a curve through each, as the
                        // guitarists' groove is: World Tour's own poses still, every one, but moved through smoothly.
                        // In straight lines from one to the next (16 a bar with the mic down, 32 singing: one every
                        // 0.07-0.15 s) she cornered at each, a dozen times a second - the robot the user saw ("unnatural
                        // vocalist animations"). The singing bars run on into each other, so the curve runs across them
                        int a, b, pv, nx;
                        if (bp->mic > 0.5f) {
                            int pbar = (bar + nb - 1) % nb, pbase = pbar ? 64 + (pbar - 1) * 32 : 0;
                            a = base + i32;
                            b = i32 < 31 ? base + i32 + 1 : nbase;
                            pv = i32 > 0 ? base + i32 - 1 : pbase + 31;
                            nx = i32 < 30 ? base + i32 + 2 : i32 == 30 ? nbase : nbase + 1;
                            d3.alt_a = d3.alt_b = alt3;
                            d3.wb = (float)(p32 - floor(p32));
                        } else {
                            a = 32 + i16;
                            b = 32 + (i16 + 1) % 16;
                            pv = 32 + (i16 + 15) % 16;
                            nx = 32 + (i16 + 2) % 16;
                            d3.alt_a = d3.alt_b = false;
                            d3.wb = (float)(p16 - floor(p16));
                        }
                        d3.fa = a, d3.fb = b, d3.fp = pv, d3.fn = nx;
                        d3.fa2 = a, d3.fb2 = b, d3.fp2 = pv, d3.fn2 = nx;
                        d3.w2 = 0;
                        d3.spline = true;
                        // Each loop closed on itself: World Tour's bars don't end where they begin, so the wrap was a
                        // jump - the mic-down loop's every 2.4 s, the singing's every eight bars (measured: the biggest
                        // turns in her motion outside the moments were those). The last quarter now eases into the
                        // first pose, and the loop comes round exactly where it starts
                        float close = -1;
                        int first = 32;
                        if (bp->mic > 0.5f && bar == nb - 1 && i32 >= 24)
                            close = (float)((p32 - floor(p32 / 32) * 32 - 24) / 8), first = 0;
                        else if (bp->mic <= 0.5f && i16 >= 12)
                            close = (float)((p16 - floor(p16 / 16) * 16 - 12) / 4), first = 32;
#ifndef __vita__
                        if (getenv("GHV_NOLOOPCLOSE"))
                            close = -1;     // tests: the loops as they were
#endif
                        if (close >= 0) {
                            close = close < 0 ? 0 : close > 1 ? 1 : close;
                            // (the loop's own frame to its next on the one pair, its first pose held on the other)
                            d3.fa = a, d3.fa2 = b;
                            d3.fb = d3.fb2 = first;
                            d3.alt_b = d3.alt_a;
                            d3.w2 = d3.wb < 0.001f ? 0.001f : d3.wb;
                            d3.wb = close * close * (3 - 2 * close);
                            d3.spline = false;
                        }
                    }
                }
            }
            // their moment in the song (World Tour's band_playclip: a jam together, a kick, the singer at the camera):
            // its pose mixed over their own moves, in and out of it over a half second
            bool moment = false, moment_fading = false;
            int pre_fa = d3.fa, pre_fb = d3.fb;        // (the groove's frames, before a moment takes them over)
            Band3DStrum pre_strum = {d3.fa, d3.fb, d3.fa2, d3.fb2, d3.wb, d3.w2, 0, d3.alt_a, d3.alt_b,
                                     d3.spline, d3.fp, d3.fn, d3.fp2, d3.fn2};
#ifndef __vita__
            if (getenv("GHV_STRUMLINEAR"))
                pre_strum.spline = false;       // tests: the moment's strum arm between steps in straight lines
#endif
            DiscDrum * pf = G.leaping[r] && disc_perf_busy(G.leaping[r], G.t + BAND_LEAD, G.t + BAND_LEAD) ? G.leaping[r] : G.perf[r];
            const bool shown = r >= 1 && G.show[r][0];
            if (shown) {
                // (and in a second)
                anew = show_tick(r, beat + BAND_LEAD * bpm / 60, bpm > 1 ? bpm : 120, wild_now, G.sp_active || hard_at(r, G.t + 0.9)) || anew;
            }
            if (r >= 1 && (pf || shown) && jump_f < 0 && (G.t > 0 || shown) && (!pf || disc_drum_bones(pf) <= band3d_bones(m3))) {
                float * live = band3d_live(m3), to = bp->show_to;
                const float rs = bp->rest * bp->rest * (3 - 2 * bp->rest);
                const DiscShowAt sat = {{bp->show_k[0], bp->show_k[1], bp->show_k[2]}, {bp->show_was[0], bp->show_was[1], bp->show_was[2]},
                                        {bp->show_in[0], bp->show_in[1], bp->show_in[2]}, to * to * (3 - 2 * to), rs, member_hidden[r] > 2, unseen(r), pic.next - G.t};
                float w = !live ? 0 : shown ? disc_show_pose(G.show[r], &sat, G.t > 0 ? pf : NULL, G.t + BAND_LEAD, live, &anew)
                                            : disc_perf_pose(pf, G.t + BAND_LEAD, live);
                if (w > 0) {
#ifndef __vita__
                    if (getenv("GHV_PERFLOG"))      // tests: a moment in and out (its weight over the own loop)
                        fprintf(stderr, "moment r%d t%.3f w%.2f\n", r, G.t, w);
#endif
                    if (r == 1 && shown)
                        d3.mic_own = true;      // (the capture whole: singer, mic and stand together where they are)
                    else
                        band3d_live_done(m3, live, pf ? disc_drum_bones(pf) : 128);
                    d3.live = live;
                    if (w >= 0.999f)
                        d3.fa = BAND3D_LIVE;
                    d3.fb = BAND3D_LIVE;
                    d3.wb = w;
                    d3.w2 = 0;
                    d3.spline = false;
                    d3.alt_b = false;
                    d3.nod *= 1 - w;
                    // the strum arm the chart's, not the capture's: a guitarist's or bassist's groove frames (strummed by
                    // the chart, set above) carried into the moment, as much as the moment's in
                    if (r >= 2 && f < 48 && pre_fa >= 0 && pre_fa < BAND3D_LIVE && pre_fa2_ok(pre_strum)) {
                        pre_strum.w = w;
                        d3.strum = pre_strum;
                    }
                    moment = true;
                    moment_fading = w < 0.999f;
                }
            }
            bp->anew_due = bp->anew_due || anew;
            if (r >= 2 && jump_f < 0 && f < 48 && band3d_has_hands(m3)) {
                // the fret hand goes where the notes are: green by the nut, orange up by the body, a finger for a
                // single note and a barre for a chord, the hand open while the part rests. It starts for the next
                // note a moment before it lands
                int frets = bp->fret_now & 31;
                if (bp->part && bp->next < bp->part->note_count && bp->part->notes[bp->next].time / 1e6 - G.t < 0.07 + BAND_LEAD)
                    frets = bp->part->notes[bp->next].frets & 31;
                int low = -1, count = 0;
                for (int l = 0; l < 5; l++)
                    if (frets & (1 << l)) {
                        low = low < 0 ? l : low;
                        count++;
                    }
                // As GH3's hand: a finger a colour (green the index, red the middle, yellow the ring, blue the little
                // one), a chord its colours' fingers down together; orange is the little finger with the hand a place
                // up the neck. The hand itself only drifts along the neck with where the notes have been lately
                int shape = (frets & 15) | (frets & 16 ? 8 : 0);
                if (low < 0)
                    shape = G.t < bp->held ? bp->chord_b : 0;       // ringing: held; resting: the hand open
                (void)count;
                if (low >= 0) {
                    // Where the hand sits along the neck: a place that covers the notes (green to blue under its four
                    // fingers, orange the little finger a fret up), held while they stay there. It moves when the part
                    // has gone somewhere else for a while (a solo up the neck), and then quickly, as a hand shifts:
                    // before, it slid after every note, green by the nut and orange up by the body
                    // where the notes are going: the next two seconds' (a player's hand gets there for them, it
                    // doesn't trail after them)
                    float ahead = (float)low;
                    if (bp->part) {
                        float sum = 0;
                        int cnt = 0;
                        const Part * pp = bp->part;
                        for (int k = bp->next; k < pp->note_count && pp->notes[k].time / 1e6 < G.t + 2.0; k++) {
                            int nf = pp->notes[k].frets & 31;
                            if (!nf)
                                continue;
                            sum += (float)__builtin_ctz((unsigned)nf);
                            cnt++;
                        }
                        if (cnt)
                            ahead = sum / cnt;
                    }
                    // Phrase-linked smoothing: the hand settles toward a position for the next phrase, while avoiding
                    // a hard snap when a few scattered notes change one fret lane.
                    bp->hand_lane += (ahead - bp->hand_lane) * ease(0.055f);
                    // (a solo too: it was pinned up by the body for every solo, whatever the notes - the user: "it's still on
                    // solos at the bottom")
                    bp->hand_place = hand_place_for(bp->hand_lane, bp->hand_place);
                    if (frets & 16)
                        bp->up_until = G.t + 1.4;                   // orange: a fret up while orange keeps coming
                    // the lift eased in and out: a run of orange notes every second or so had the hand stepping up
                    // the neck and back down twice a second, the whole figure swaying with it
                    float lift = bp->lift + ((G.t < bp->up_until ? 1 : 0) - bp->lift) * ease(0.05f);
                    bp->lift = lift;
                    float aim = bp->hand_place + 0.25f * lift;
                    // (a chord takes the whole hand with it, two frets a colour, and it stays there till the next is somewhere else: a power chord's one shape moved along the neck. Single notes
                    // are the fingers' to play)
                    if (count >= 2)
                        bp->chord_at = low + 1;
                    else if (bp->hit_t - bp->last_hit < 0.6)
                        bp->chord_at = 0;
                    if (bp->chord_at)
                        aim = fmaxf(0, fminf(1.7f, aim + 0.26f * (bp->chord_at - 2)));
                    if (band_soloing(r)) {
                        // a solo: the hand up and down the neck with the phrase, green low, orange high (it sat
                        // jammed at the body end the whole solo: the user, "it's still on solos at the bottom"). By
                        // the phrase - the next 0.6 s of notes - not note by note: the lanes aren't frets, and a hand
                        // moving with every note slid about the neck at random ("their fret hands ... just slide
                        // randomly"). The fingers play the notes
                        float near_ = (float)low;
                        if (bp->part) {
                            float sum = 0;
                            int cnt = 0;
                            const Part * pp = bp->part;
                            for (int k = bp->next; k < pp->note_count && pp->notes[k].time / 1e6 < G.t + 0.6; k++) {
                                int nf = pp->notes[k].frets & 31;
                                if (nf) {
                                    sum += (float)__builtin_ctz((unsigned)nf);
                                    cnt++;
                                }
                            }
                            if (cnt)
                                near_ = sum / cnt;
                        }
#ifndef __vita__
                        if (getenv("GHV_SOLONOTEHAND"))
                            near_ = (float)low;     // tests: note by note, as before
#endif
                        bp->solo_lane += (near_ - bp->solo_lane) * ease(0.12f);
                        aim = 0.5f + 0.27f * bp->solo_lane + 0.1f * lift;
                    } else
                        bp->solo_lane = bp->hand_lane;
                    // a slide only where the music slides: a held note running straight into the next one elsewhere
                    // on the neck; everything else is a shift, over in about 60 ms
                    bool sliding = G.t < bp->held + 0.03 && bp->part && bp->next < bp->part->note_count &&
                                   bp->part->notes[bp->next].time / 1e6 - G.t < 0.15;
                    // held where it is till the place it wants is a third of a step off, then a shift there: eased
                    // all the time it never stopped, a couple of centimetres a second along the neck, every second
                    // of the song ("their fret hands ... just slide randomly")
#ifndef __vita__
                    static int drift = -1;
                    if (drift < 0)
                        drift = getenv("GHV_HANDDRIFT") != NULL;      // tests: the hand following its aim always
                    if (drift)
                        bp->hand_goal = aim;
                    else
#endif
                    if (fabsf(aim - bp->hand_goal) > (bp->chord_at ? 0.20f : 0.33f))
                        bp->hand_goal = aim;
                    float rate = (sliding ? 2.2f : bp->chord_at ? 5.0f : 8.2f) * G.fstep / 60, gap = bp->hand_goal - bp->hand_fret;
                    if (fabsf(gap) < 0.035f)
                        bp->hand_fret += gap * ease(0.46f);
                    else
                        bp->hand_fret += gap > rate ? rate : gap < -rate ? -rate : gap;
                }
                if (shape != bp->chord_b) {
                    // from the shape the hand mostly has now: a note before the last had settled went most of the way
                    // to its shape in one frame (the fingers flicked)
                    if (bp->chord_w > 0.5f)
                        bp->chord_a = bp->chord_b, memcpy(bp->str_a, bp->str_b, sizeof(bp->str_a));
                    bp->chord_b = shape;
                    bp->chord_w = 0;
                    // the strings: a chord's fingers one string after another, from the low ones up, always the same for the same chord in the same section; a run of notes goes over
                    // to the higher strings with its colours, and starts on others in the next section
                    const int k = (int)(((unsigned)G.section + 3u) * 2654435761u >> 28), at = count >= 2 ? (low + k) % 3 : (low + k) % 4 + (low > 2);
                    for (int f = 0, n = 0; f < 4 && shape; f++) {
                        const bool in = shape >> f & 1;
                        const int str = count >= 2 ? at + n : at;
                        bp->str_b[f] = -1 + 2 * fminf(5, (float)str) / 5;
                        n += in;
                    }
                }
                // (held, a note's shaken after a moment, harder with the whammy bar)
                {
                    const bool rings = bp->part && G.t < bp->held - 0.1 && bp->held - bp->last_hit > 0.45 && G.t - bp->last_hit > 0.22 && count < 3;
                    const float want = rings ? r == me && G.whammy > 0.1f ? 1.7f : 0.9f : 0;
                    bp->vib += (want - bp->vib) * ease(rings ? 0.09f : 0.3f);
                }
                // Fingers settle in roughly one frame, but overlap between adjacent shapes keeps the curl continuous.
                bp->chord_w = fminf(1, bp->chord_w + 0.42f * G.fstep);
                if (getenv("GHV_HANDLOG"))     // tests: what the fret hand's doing
                    fprintf(stderr, "hand r%d t%.3f frets%02x shape%x/%x w%.2f fret%.2f strum%.2f\n", r, G.t, frets, bp->chord_a, bp->chord_b, bp->chord_w, bp->hand_fret, bp->strum_pos);
                d3.hands.ga = pre_fa / 3;
                d3.hands.gb = pre_fb / 3;
#ifndef __vita__
                static int stephands = -1;
                if (stephands < 0)
                    stephands = getenv("GHV_MOMENTSTEPS") != NULL;     // tests: the old step-to-step fret arm
#else
                const int stephands = 0;
#endif
                if ((moment || moment_fading) && !stephands) {
                    d3.hands.own_w = true;
                    d3.hands.wg = pre_strum.wb;
                }
                // the hand's travel squeezed into the stretch by the nut where its baked poses hold (the user: "why do
                // they randomly go to the bottom of the fretboard, also when at the bottom their hands break" - past
                // about 0.3 the hand sits in front of the fretboard with its wrist and wristband behind the neck, cut
                // through it; the aim ran to 1.7 with the high lanes, orange's lift and solos)
                d3.hands.fret = 1.5f * (bp->hand_fret < 0 ? 0 : bp->hand_fret > 1.7f ? 1 : bp->hand_fret / 1.7f);   // (the neck's 0..3: up
                // to its middle and past. 0.25 had it stuck by the nut - "the guitarist is way too stuck on the top of the
                // fretboard"; the hands broke down the neck only while a guitarist's arm fixes were off - Pandora's were)
#ifndef __vita__
                if (getenv("GHV_FRET"))         // tests: the fret hand held at this place along the neck (0..3)
                    d3.hands.fret = (float)atof(getenv("GHV_FRET"));
#endif
                d3.hands.ca = bp->chord_a;
                d3.hands.cb = bp->chord_b;
                d3.hands.wc = bp->chord_w;
                memcpy(d3.hands.sa, bp->str_a, sizeof(d3.hands.sa)), memcpy(d3.hands.sb, bp->str_b, sizeof(d3.hands.sb));
                d3.hands.vib = bp->vib, d3.hands.strings = true;
                static int moment_arm = -1;
                if (moment_arm < 0) {
#ifndef __vita__
                    moment_arm = getenv("GHV_MOMENTARM") != NULL;     // tests: the capture's own fret arm
#else
                    moment_arm = 0;
#endif
                }
                if (moment && moment_arm) {
                    // a moment's arm is its own (the layers would drag it back to the chart's place on the neck); the
                    // fingers still curl round the neck as the notes ask
                    d3.hands.ga = d3.hands.gb = -1;
#ifndef __vita__
                    d3.hands.fingers = getenv("GHV_NOMOMENTFING") == NULL;     // tests: the old straight fingers
#else
                    d3.hands.fingers = true;
#endif
                }
            }
            {
                // into a jump from the pose they were in, and out of it into the loop where it's got to, each over a
                // fraction of a second: both were cuts, and by the jump's end the loop's step could have them half a
                // metre on (they lurched there)
                // (and not out of one they never made: a moment of theirs kept them out of the jump, and the way out
                // of it still pulled them from its last frame back to their pose - thrown a metre across the stage
                // and back, the user's "getting thrown off up and thrown off")
                bool can = r && rows8 && rise && !from_disc && G.leap_t > 0 && !in_moment;
                float into = can && jump_f >= 0 ? leapt / 0.16f : 2, outof = can && jump_f < 0 ? (leapt - SINGER_JUMP_S) / 0.3f : 2;
                if (band3d_eases())         // (the body takes itself from one to the other: band3d.c's inertia())
                    into = outof = 2;
                if (into >= 0 && into < 1) {
                    d3.fa = bp->rest_f;
                    d3.alt_a = bp->rest_alt;
                    d3.alt_b = false;
                    d3.wb = into * into * (3 - 2 * into);
                    d3.fb = jump_f + jo;
                    d3.w2 = 0;
                } else if (outof >= 0 && outof < 1) {
                    bool second = d3.wb >= 0.5f;
                    int keep = second ? d3.fb : d3.fa;
                    bool keep_alt = second ? d3.alt_b : d3.alt_a;
                    d3.fa = 48 + 15 + jo;       // the jump's last frame
                    d3.alt_a = false;
                    d3.fb = keep;
                    d3.alt_b = keep_alt;
                    d3.wb = outof * outof * (3 - 2 * outof);
                    d3.w2 = 0;
                    d3.hands.ga = -1;           // (the fret hand back on the chart once they're in the loop)
                } else if (jump_f < 0) {
                    bool second = d3.wb >= 0.5f;
                    int rf = second ? d3.fb : d3.fa;
                    if (rf != BAND3D_LIVE) {    // (a moment's pose is this frame's only: their own loop's instead)
                        bp->rest_f = rf;
                        bp->rest_alt = second ? d3.alt_b : d3.alt_a;
                    }
                }
            }
#ifndef __vita__
            static int frames_log = -1;
            if (frames_log < 0)
                frames_log = getenv("GHV_FRAMELOG") != NULL;
            if (frames_log)                 // tests: each one's frames, as drawn
                fprintf(stderr, "frames r%d t%.3f f%d fa%d fb%d wb%.2f fa2%d fb2%d w2%.2f alt%d%d jump%d mic%.2f mouth%.2f sing%d live%d\n", r, G.t, f, d3.fa, d3.fb, d3.wb, d3.fa2, d3.fb2, d3.w2, d3.alt_a, d3.alt_b, jump_f, bp->mic, d3.mouth, (int)vox_singing(G.t), d3.fb == BAND3D_LIVE);
#endif
            // (World Tour's band neither spins round for Star Power nor hops on the beat: their own loops move them,
            // and the spin and the hop of the old picture band lifted them off the floor and turned the guitars through
            // their own bodies)
            const bool wt_band = cine && G.venue3d;
            // (not a 3D model at all: a whole turn in 0.6 s through their own guitar, out of nothing - "sometimes they just spin
            // weirdly". GHV_SPIN3D=1 the old spin)
            static int spin3d = -1;
            if (spin3d < 0) {
#ifdef __vita__
                spin3d = 0;
#else
                spin3d = getenv("GHV_SPIN3D") != NULL;
#endif
            }
            if (r && !jumps && spun > 0 && spun < 0.6f && !wt_band && spin3d) {
                // the Star Power spin, really round this time
                float k = spun / 0.6f;
                d3.yaw = k * k * (3 - 2 * k) * 2 * pi;
            } else if (!cine) {
                // a player's weight shifting with the phrase: a slow turn, two periods that never line up, so no
                // bar looks like the last (the loops are otherwise the same moves, exactly, every four bars)
                float swy = sinf((float)(G.t * 0.31f) + r * 1.9f) + 0.5f * sinf((float)(G.t * 0.127f) + r * 0.7f);
                d3.yaw += swy * 0.016f * (0.6f + 0.4f * G.band_loud);
            }
            // off the floor: the hop on the beat, a jump (pixels of the stage's picture, here in metres)
            // (World Tour's models: the jump's own heights, from the floor. Worked from the stage picture's pixels as the flat
            // band's are, the jump started 26 cm up in its first frame - the singer popping up at Star Power)
            float up = wt_band ? (jump_f < 0 ? 0 : jump_up) : ((m[1] - y0 * m[2]) - bottom) / (m[2] > 1 ? m[2] : 1);
#ifndef __vita__
            if (getenv("GHV_OLDJUMPUP") && wt_band && jump_f >= 0)
                up = ((m[1] - y0 * m[2]) - bottom) / (m[2] > 1 ? m[2] : 1);     // tests: as before
#endif
            float show = 0.6f + 0.4f * G.band_loud;
            if (cine) {
                d3.cx = cc.cx;
                d3.cy = cc.cy;
                d3.ppm = cc.ppm;
                d3.cam_yaw = cc.yaw;
                d3.cam_pitch = cc.pitch;
                d3.cam_dist = cc.dist;
                d3.cam_roll = cc.roll;
                d3.far = G.cine_shot == CS_LINE || behind;
                if (behind) {
                    // where they stand from the one the camera's on (whose aim is the camera's target)
                    float mk[3], mw[3];
                    cine_mark(r, mk);
                    cine_mark(G.cine_who, mw);
                    d3.pos[0] = mk[0] - mw[0] - G.cine_aim[0];
                    d3.pos[1] = mk[1] - mw[1] + up - G.cine_aim[1];
                    d3.pos[2] = mk[2] - mw[2] - G.cine_aim[2];
                    // World Tour's shots have a fixed point of their own. By the aim, which the one it's on brings up to
                    // date when they're drawn, whoever was drawn before them stood by the last shot's for the first
                    // frame of a cut: up to 9 m off, a blink of the band somewhere else
                    bool fixed = wt_track_cam() || (G.cine_real >= 0 && G.cine_real < G.nreal && G.real[G.cine_real].lookat < 0);
#ifndef __vita__
                    if (old_cut_aim())
                        fixed = false;
#endif
                    if (fixed) {
                        float at[3];
                        cine_target(at);
                        for (int c = 0; c < 3; c++)
                            d3.pos[c] = mk[c] - at[c];
                        d3.pos[1] += up;
                    }
                } else if (G.cine_shot == CS_LINE) {
                    float mk[3], at[3];
                    cine_mark(r, mk);
                    cine_target(at);
                    for (int c = 0; c < 3; c++)
                        d3.pos[c] = mk[c] - at[c];
                    d3.pos[1] += up;
                    // the guitars turned a little in toward the middle
                    d3.yaw += r == 2 ? -0.3f : r == 3 ? 0.3f : 0;
                } else {
                    // the camera's on their head (or chest, or hips), following it loosely as an operator would
                    const float cyw = cosf(d3.yaw), syw = sinf(d3.yaw);
                    float at[3], p[5][3];
                    for (int k = 0; k < 5; k++) {
                        float o[3];
                        band3d_anchor(m3, &d3, k, o);
                        p[k][0] = cyw * o[0] - syw * o[2], p[k][1] = o[1], p[k][2] = syw * o[0] + cyw * o[2];
                    }
                    const bool palm = r >= 2 && (p[3][0] != 0 || p[3][1] != 0 || p[3][2] != 0);
                    shot_aim(G.cine_shot, r, (const float (*)[3])p, at);
                    if (G.cine_shot == CS_PICK && r >= 2 && p[4][1] > p[1][1] + 0.05f)
                        G.fret_bad_t = G.t;             // (the picking hand up in the air)
                    if (G.cine_shot == CS_FRET && palm) {
                        // the hand off the neck's work: up over the head (the guitar raised) - the lens eases after it, and
                        // the picture was legs and a skirt. Told to the solo's director, which goes to the neck shot for
                        // the rest of its two bars (speed told nothing: a run along the neck is as quick as a kick)
#ifndef __vita__
                        if (getenv("GHV_FRETLOG"))
                            fprintf(stderr, "fret t%.2f above %.2f\n", G.t, p[3][1] - p[0][1]);
#endif
                        if (p[3][1] > p[0][1] - 0.05f)
                            G.fret_bad_t = G.t;
                    }
#ifndef __vita__
                    if (getenv("GHV_HANDCAM") && r >= 1) {     // tests: the camera on the fret hand (2: the other)
                        float o[3];
                        band3d_anchor(m3, &d3, atoi(getenv("GHV_HANDCAM")) == 2 ? 4 : 3, o);
                        at[0] = cyw * o[0] - syw * o[2], at[1] = o[1], at[2] = syw * o[0] + cyw * o[2];
                    }
#endif
#ifndef __vita__
                    float off[3];
                    if (getenv("GHV_AIM") && sscanf(getenv("GHV_AIM"), "%f %f %f", &off[0], &off[1], &off[2]) == 3)
                        for (int c = 0; c < 3; c++)     // tests: the aim moved this far on them (metres)
                            at[c] += off[c];
                    if (getenv("GHV_AIMLOG"))
                        fprintf(stderr, "aim r%d shot %d at %.4f %.4f %.4f cy %.0f t%.4f\n", r, G.cine_shot, at[0], at[1], at[2], cc.cy, G.t);
#endif
                    if (wt_track_cam() && G.wtv.a.look == r) {
                        // World Tour's lookat: the shot's bone of them, live, in the stage's axes
                        int b = G.wtv.a.bone;
                        float w[3], mk2[3];
                        memcpy(w, p[b == 3 ? 2 : b == 1 ? 1 : 0], 12);
                        w[1] -= b == 2 ? 0.14f : 0;
                        cine_mark(r, mk2);
                        // followed as an operator would, a fifth of a second behind: at a quarter of the way a frame
                        // the lens went with every nod of the head on the beat, the whole picture shaking with it
                        float wt_follow = ease(0.08f);
#ifndef __vita__
                        if (getenv("GHV_WTQUICK"))
                            wt_follow = 0.25f;      // tests: as before
#endif
                        for (int c = 0; c < 3; c++) {
                            float want = mk2[c] + w[c];
                            G.wt_aim[c] = G.wt_aimed && !G.wt_guess ? G.wt_aim[c] + (want - G.wt_aim[c]) * wt_follow : want;
                        }
                        G.wt_aimed = true;
                        G.wt_guess = false;
#ifndef __vita__
                        if (getenv("GHV_AIMLOG"))
                            fprintf(stderr, "aim r%d bone%d anchor %.4f %.4f %.4f mark %.2f %.2f %.2f aim %.4f %.4f %.4f\n", r, b, w[0], w[1], w[2], mk2[0], mk2[1], mk2[2], G.wt_aim[0], G.wt_aim[1], G.wt_aim[2]);
#endif
                    }
                    bool real_shot = (G.cine_real >= 0 && G.cine_real < G.nreal && G.real[G.cine_real].lookat < 0) || wt_track_cam();
                    if (G.cine_real >= 0 && G.cine_real < G.nreal && G.real[G.cine_real].lookat >= 0) {
                        // the venue's shot keeps their head or chest framed
                        const int a = G.real[G.cine_real].anchor;
                        memcpy(at, p[a < 0 ? 0 : a > 2 ? 2 : a], 12);
                        at[1] += a == 0 ? -0.05f : 0;
                    }
                    if (real_shot) {
                        // the venue's own shot: the camera's fixed point, from their spot
                        float rt[3], mk[3];
                        if (wt_track_cam())
                            cine_target(rt);
                        else
                            real_target(rt, NULL);
                        cine_mark(r, mk);
                        for (int c = 0; c < 3; c++)
                            at[c] = rt[c] - mk[c];
                    }
                    if (real_shot || (G.cine_fade >= 1 && !G.aim_set))
                        memcpy(G.cine_aim, at, sizeof(at));     // a cut: straight onto them
                    for (int c = 0; c < 3 && !G.aim_set; c++)
                        G.cine_aim[c] += (at[c] - G.cine_aim[c]) * ease(0.06f);
                    // (the aim's in the stage's axes, as the camera's target has it: in theirs, whoever turned slid across
                    // the floor round it)
                    d3.pos[0] = -G.cine_aim[0];
                    d3.pos[1] = up * 0.3f - G.cine_aim[1];       // the camera goes up with a leap: they stay in the picture
                    d3.pos[2] = -G.cine_aim[2];
                    G.cine_fade = 0;
                }
                if (!cine && G.venue3d) {
                    // Wide stage view: they stand on their marks, still. The old sideways/depth "patch of floor" drift
                    // (the singer a metre each way, the guitars a body width either side) moved the whole figure without
                    // a step: over the venue's own picture it read as sliding, and as if they weren't in the room at
                    // all (the user: "they just slide ... they are separate to the venues"). Their life is the loops',
                    // which already shift their weight and feet.
                }
                // lit as a stage is: a hard key from the side the camera isn't on, the show's colour on the edges
                // (from in front of them, a little to the side: from the far side their faces, turned to the lens, were
                // black - Hayley a dark shape with no eyes)
                d3.key[0] = cc.yaw > 0 ? 0.4f : -0.4f;
                d3.key[1] = 0.5f;
                d3.key[2] = 0.77f;
                d3.fill = 0.46f;
                // a follow spot's white on them, the wash only a tinge: faces stay faces under a green or a red show
                const bool stage_lit = venue3d_disc(G.venue3d) && !old_lit();
                float room[3], edge[3];
                memcpy(room, G.stage_col, sizeof(room));
                memcpy(edge, G.key_col, sizeof(edge));
                if (stage_lit) {
                    room_light(room);
                    for (int c = 0; c < 3; c++)
                        edge[c] = 0.25f * G.key_col[c] + 0.75f * room[c];     // (the cues' accent still in it)
                }
                float wash = fmaxf(room[0], fmaxf(room[1], room[2])), lum = 0.55f + 0.45f * fminf(wash, 1);
                bool night = venue3d_disc(G.venue3d);      // World Tour's: half in the dark, the backlight on the edges
                // in World Tour's own rooms they take the show's colour as the room does (at 0.2 they stood out white
                // against a green or purple stage: "edited in"); half of it, so a face still reads as a face
                // (the show's colour is on their shadow side and their edges now, the front light near white: at 0.45 it was
                // over all of them alike, blond hair green and skin grey)
                float tw = stage_lit ? stage_k[1] : night ? 0.45f : 0.2f;     // (0.5: skin went lavender under a purple show; 0.25 far less than WT's footage)
#ifndef __vita__
                if (getenv("GHV_BANDTW") && night)
                    tw = (float)atof(getenv("GHV_BANDTW"));
#endif
                // the nearer the shot, the more of the follow spot's own white: a face filling the screen under a green show
                // was a green face. Their size on the screen says how near (a wide shot: the room's light, as it was)
                float close_up = old_fx() ? 0 : fmaxf(0, fminf(1, (m[2] * 1.8f - 380) / 600));
                tw *= 1 - 0.45f * close_up;
                float spot[3];
                for (int c = 0; c < 3; c++)
                    spot[c] = lum * ((1 - tw) + tw * room[c] / fmaxf(wash, 0.05f));
                if (G.miss_pulse <= 0.15f || r != me)
                    tint = col3(spot, 1);
#ifndef __vita__
                float flat_off = getenv("GHV_FLATLIT") ? 0 : 1;
#else
                const float flat_off = 1;
#endif
                const float burn = pyro_light();       // (the jets' fire, from the stage's front: up from below)
                for (int c = 0; c < 3; c++) {
                    // (World Tour: the band bright against its dark room; the show's colour on them 0.16 -> 0.26, the
                    // light from below 0.6 -> 0.68: "on stage lighting too weak")
                    // (a touch warm, as a stage's tungsten key is: under the show's colour faces read grey, not skin)
                    static const float warm[3] = {0.04f, 0.01f, -0.04f};
                    d3.top[c] = (night ? 1.04f : 1.14f) + warm[c] * flat_off + edge[c] * (stage_lit ? 0.12f : 0.26f) * show + burn * (c == 0 ? 0.30f : c == 1 ? 0.13f : 0.03f);
                    d3.bot[c] = (night ? 0.68f : 0.94f) + burn * (c == 0 ? 0.62f : c == 1 ? 0.27f : 0.07f);
                    d3.rim[c] = G.sp_active ? 0.35f + 0.65f * edge[c] * 0.3f : edge[c];
                }
                // World Tour's stage: the side away from the key well down (a face half in shadow) and a shine on
                // the lit side; at 0.36 and no shine they were evenly lit cut-outs against the room
                d3.fill = night ? 0.45f : 0.4f;      // (0.2: half of every face black)
                d3.spec = night ? 0.55f : 0.35f;
#ifndef __vita__
                if (getenv("GHV_ROOMLOG") && ((int)(G.t * 60)) % 30 == 0) {
                    float li[3], ba[3], mk[3];
                    LsOn on;
                    cine_mark(r, mk), mk[1] += 1.3f;
                    ls_on(r, mk, &on);
                    const float * rc = on.from[0].col;
                    venue3d_around(G.venue3d, r, li, ba);
                    fprintf(stderr, "room t%.2f r%d light %.2f %.2f %.2f back %.2f %.2f %.2f lamps %.2f %.2f %.2f top %.2f %.2f %.2f wash %.2f close %.2f\n", G.t, r, li[0], li[1], li[2], ba[0], ba[1], ba[2], rc[0], rc[1], rc[2], d3.top[0], d3.top[1], d3.top[2], wash, close_up);
                }
#endif
                if (stage_lit) {
                    // the side away from the light takes the show's colour, as strong as it was all over them
                    float mean = (room[0] + room[1] + room[2]) / 3;
                    d3.fill = stage_k[0];
                    d3.spec = stage_k[5];
                    for (int c = 0; c < 3; c++)
                        d3.top[c] *= stage_k[4] * (1 + stage_k[8] * (1 - close_up)), d3.bot[c] *= 1 + stage_k[8] * (1 - close_up);
                    for (int c = 0; c < 3 && mean > 0.02f; c++) {
                        float h = stage_k[2] * (room[c] / mean - 1);
                        d3.fillc[c] = h < -0.6f ? -0.6f : h > 1.1f ? 1.1f : h;
                    }
                }
                d3.rim_k = cfg.light_fx ? 0 : (stage_lit ? stage_k[3] : night ? 1.55f : 0.9f) * (0.65f + 0.6f * on_beat * G.band_loud);
                // lit by the venue's own rig where they stand
                if (night)
                    rig_on(r, &d3, stage_lit, close_up);
                // And no brighter than the place they're in. All that above was worked out from the show alone, the same white in a dark red corner as under
                // the rig: they stood out of a close shot twice as bright as the curtain behind them (the user: "they look like they are rendered separately
                // as they are bright"). What's round them says how much light there is (venue3d_around), and a spot on them is a quarter over it; their shadow
                // side takes what comes back off the boards and the walls, and the smoke's colour, not the room's average
                float light[3], back[3], smoke[2][3];
                if (stage_lit && !pasted() && venue3d_around(G.venue3d, r, light, back)) {
                    static const float grey[3] = {0.3f, 0.59f, 0.11f};
                    static float down[4] = {1, 1, 1, 1};
                    static double down_t[4] = {-1e9, -1e9, -1e9, -1e9};
                    float lum_r = 0, mine = 0;
                    for (int c = 0; c < 3; c++)
                        lum_r += grey[c] * light[c], mine += grey[c] * d3.top[c];
                    // (small in a wide shot, a little more of it: the eye's to find them)
                    float want = room_k[0] * (1 + 0.3f * (1 - close_up)) * lum_r * room_over / fmaxf(mine, 0.2f);
                    const float least = 0.5f + 0.12f * (1 - close_up);
                    want = want < least ? least : want > 1 ? 1 : want;
                    down[r] += (want - down[r]) * (fabs(G.t - down_t[r]) > 0.3 ? 1 : ease(0.2f));
                    down_t[r] = G.t;
                    smoke_colour(0, smoke[0]), smoke_colour(1, smoke[1]);
                    const float bm = (back[0] + back[1] + back[2]) / 3;
                    float sm = 0, sk[3];
                    for (int c = 0; c < 3; c++)
                        sk[c] = 0.65f * smoke[0][c] + 0.35f * smoke[1][c], sm += sk[c] / 3;
                    for (int c = 0; c < 3; c++) {
                        d3.top[c] *= down[r], d3.bot[c] *= down[r] * room_k[1];
                        const float h = room_k[2] * (bm > 0.01f ? back[c] / bm - 1 : 0) + room_k[3] * (sm > 0.02f ? sk[c] / sm - 1 : 0);
                        d3.fillc[c] = h < -0.6f ? -0.6f : h > 1.1f ? 1.1f : h;
                    }
                    d3.rim_k *= 0.45f + 0.55f * down[r], d3.spec *= 0.4f + 0.6f * down[r];
                }
                for (int c = 0; c < 3; c++)
                    d3.top[c] *= plain_k()[2], d3.bot[c] *= plain_k()[3];
                flash_on(r, &d3);
#ifndef __vita__
                if (getenv("GHV_LIGHTLOG"))
                    fprintf(stderr, "on %.4f r%d %.3f %.3f rim %.3f zap %.3f\n", G.t, r, d3.top[0] + d3.top[1] + d3.top[2], d3.bot[0] + d3.bot[1] + d3.bot[2], d3.rim_k, d3.zapc[0] + d3.zapc[1] + d3.zapc[2]);
#endif
            } else {
                // on their mark in the venue's picture, seen as the picture was taken: from far off, 15 degrees down
                d3.cx = m[0];
                d3.cy = m[1] - up * m[2];
                d3.ppm = m[2];
                d3.cam_pitch = 0.2618f;
                d3.cam_dist = 16;
                d3.key[0] = r == 2 ? -0.35f : 0.35f;
                d3.key[1] = 0.6f;
                d3.key[2] = 0.72f;
                d3.fill = 0.34f;
                d3.spec = 0.3f;
                memcpy(d3.top, strip_top, sizeof(d3.top));
                memcpy(d3.bot, strip_bot, sizeof(d3.bot));
                bool strong = G.focus == r || G.sp_active;
                if (!cfg.light_fx) {
                    for (int c = 0; c < 3; c++)
                        d3.rim[c] = G.sp_active ? 0.35f + 0.65f * G.key_col[c] * 0.3f : G.key_col[c];
                    d3.rim_k = (strong ? 0.6f : 0.3f) * (0.6f + 0.6f * on_beat * G.band_loud);
                }
                // the far body (a quarter of the triangles) only where it's small: a member a good part of the screen tall
                // showed its corners (the Vita's CPU poses every vertex: there it takes a bigger figure)
#ifdef __vita__
                const float far_at = 230;
#else
                const float far_at = 120;
#endif
                // (with a margin each way: on the line, a zooming shot swapped their bodies every frame - a flicker)
                static bool was_far[4];
                d3.far = was_far[r] ? m[2] * 1.8f < far_at * 1.15f : m[2] * 1.8f < far_at;
                was_far[r] = d3.far;
                if (r != 1) {
                    const Sprite * pool = atlas_get(res.stage, "dot");
                    float pw = cw * (m[2] / ppm) * 1.5f, ph = pw * 0.26f;
                    gfx_blend(BLEND_ADD);
                    gfx_sprite(pool, m[0] - pw / 2, m[1] - ph / 2, pw, ph, col3(G.key_col, G.focus == r ? 0.75f : 0.3f + 0.2f * G.band_loud));
                    gfx_blend(BLEND_ALPHA);
                }
            }
            d3.tint = tint;
            (void)lean;
            (void)dip;
            if (d3.spline && (d3.fa != spline_fa || d3.fb != spline_fb))
                d3.spline = false;                     // a jump, a rest: other frames, straight between
            if (cine && r != G.cine_who && G.cine_who >= 0 && G.cine_shot != CS_LINE) {
                // someone else between the lens and who the shot's on, near the lens: not drawn. Our marks aren't World
                // Tour's to the centimetre, and its drum shots from behind the front line looked into the back of the
                // guitarist's head, the whole picture his hair
                float rt[3], upv[3], bk[3];
                band3d_cam_axes(&d3, rt, upv, bk);
                float eye[3] = {bk[0] * d3.cam_dist, bk[1] * d3.cam_dist, bk[2] * d3.cam_dist};
                float v[3] = {d3.pos[0] - eye[0], d3.pos[1] + 1.2f - eye[1], d3.pos[2] - eye[2]};
                float along = -(v[0] * bk[0] + v[1] * bk[1] + v[2] * bk[2]);
                float px = v[0] + bk[0] * along, py = v[1] + bk[1] * along, pz = v[2] + bk[2] * along;
                float off = sqrtf(px * px + py * py + pz * pz);
                // decided once a shot, at its start, and kept: tested every frame, a bassist by the line flicked in and
                // out as the lens swayed (the user: "the bassist kept blinking")
                static double hid_shot[4] = {-1e9, -1e9, -1e9, -1e9};
                static bool hid[4];
                if (hid_shot[r] != G.cine_t0) {
                    hid_shot[r] = G.cine_t0;
                    hid[r] = along > -0.3f && (along < 1.0f || (along < d3.cam_dist * 0.85f && off < 0.6f + along * 0.08f));
                }
                if (hid[r]) {
                    live_note(r, m3, &d3, cine);        // (the next shot may be theirs)
                    continue;
                }
            }
            // a change of what they're playing (a loop, a bar of singing, another cymbal, a moment): crossfade into it
            // over a tenth of a second. A strike within one is NOT a change - the pose eased fast drum strokes and
            // strums too, and they landed late (the user: "drumming seems inaccurate")
            int src;
            if (r == 0)
                src = perf ? 1 : jump_f >= 0 ? 2 : (G.t < 0 || !playing || (G.t > G.last_note_end && G.last_note_end > 0)) ? 3
                      : groove >= 0 ? 4 + groove : 8;
            else if (r == 1) {
                // Her bars are World Tour's one singing clip cut in order: one runs straight on into the next, so the
                // next in turn is no change (easing it each bar made her lag and catch up every two seconds). Only the
                // last bar coming round to the first (or a jump: a seek) is a change, and that one over a quarter second
                src = jump_f >= 0 ? 1 : moment ? 2 : alt3 ? 3 : 4;
                if (src == 4 && bp->anim_src == 4 && sing_bar != bp->sing_was && bp->sing_was >= 0) {
                    int nb = band3d_sing_bars(m3);
                    if (nb > 1 && sing_bar != (bp->sing_was + 1) % nb) {
                        bp->ease_until = G.t + 0.30;        // (a jump: a seek. The wrap's closed in the loop itself)
                        bp->ease_keep = 0.86f;
                    }
                }
                bp->sing_was = src == 4 ? sing_bar : -1;
            } else
                src = jump_f >= 0 ? 1 : moment ? 2 : alt3 ? 3 : 4;
            if (src != bp->anim_src) {
                bp->anim_src = src;
                bp->ease_until = G.t + 0.10;
                bp->ease_keep = 0;
                if (r == 0 && d3.sticks > 0.5f)         // (his strokes land whatever the body does: it can take its time)
                    bp->ease_until = G.t + 0.35, bp->ease_keep = 0.86f;
            }
            d3.ease = G.t < bp->ease_until;
            d3.ease_keep = bp->ease_keep;
#ifndef __vita__
            if (getenv("GHV_NOFADEEASE"))
                moment_fading = false;          // tests: the fades as they were
#endif
            if (r >= 1 && G.t < bp->wrap_until && !moment) {
                d3.ease = true;
                d3.ease_keep = 0.80f;
            }
            if (moment_fading) {
                // a moment coming in or going out: two moving poses mixed in a straight line jolt where they move apart
                // (most of the sharp turns left in the singer's motion were in those fades): followed, not snapped to
                d3.ease = true;
                d3.ease_keep = 0.72f;
            }
            // another of the band with the lens inside them (a moment walked them into the shot's camera): left out
            // of this frame, not drawn from within
            if (behind && band3d_lens_gap(m3, &d3) < 0.12f) {
                live_note(r, m3, &d3, cine);
                continue;
            }
            if (!cine && cfg.band_pictures && cards_can()) {
                live_note(r, m3, &d3, cine);
                card_member(r, m3, &d3, m, beat * speed, playing, on_beat);
                continue;
            }
            band3d_begin(!(cine && G.venue3d));        // in the venue's model they share its depth
#ifndef __vita__
            if (getenv("GHV_POSLOG"))
                fprintf(stderr, "pos r%d who%d t%.2f pos %.2f %.2f %.2f yaw %.2f far %d tint %08x\n", r, G.cine_who, G.t, d3.pos[0], d3.pos[1], d3.pos[2], d3.yaw, d3.far, d3.tint);
#endif
#ifndef __vita__
            if (getenv("GHV_POSLOG")) {
                float hp[3], mk[3];
                band3d_anchor(m3, &d3, 2, hp);
                cine_mark(r, mk);
                fprintf(stderr, "pos r%d mark %.2f %.2f %.2f hips %.2f %.2f %.2f yaw %.2f\n", r, mk[0], mk[1], mk[2], hp[0], hp[1], hp[2], d3.yaw);
            }
#endif
            if (cine && G.cine_shot != CS_LINE && r == G.cine_who)
                lens_clear(m3, &d3);
            if (alive_on && cine && jump_f < 0) {
                // (a place on the stage, in their own axes: live_note's sums the other way)
                const AliveNow * n = &alive_now[r];
                float at[3], cyw = cosf(d3.yaw), syw = sinf(d3.yaw);
                cine_target(at);
                const float dx = n->at[0] - d3.pos[0] - at[0], dz = n->at[2] - d3.pos[2] - at[2];
                d3.look[0] = cyw * dx + syw * dz, d3.look[1] = n->at[1] - d3.pos[1] - at[1], d3.look[2] = -syw * dx + cyw * dz;
                d3.look_k = n->k, d3.smile = n->smile, d3.strain = n->strain, d3.brow = n->brow;
                d3.nod += n->nod;
                if (r != 1)
                    d3.mouth = fmaxf(d3.mouth, n->mouth);
            }
            live_note(r, m3, &d3, cine);
            if (cine)
                freeze_watch(r, m3);
            {
                // (out of the picture a few frames: what a change of performance kept them from their own place by is given back then)
                const float * mk = G.venue3d ? venue3d_mark(G.venue3d, r) : NULL;
                float at[3], x, y, ppm;
                for (int c = 0; mk && c < 3; c++)
                    at[c] = mk[c] + (c == 1 ? 1.1f : 0);
                const bool in = !mk || (fx_at(at, &x, &y, &ppm) && x > -160 - 1.3f * ppm && x < SCREEN_W + 160 + 1.3f * ppm);
                if (!band_dry)
                    member_hidden[r] = in ? 0 : member_hidden[r] + 1;
            }
            // (something else than they were doing, as of this cut: posed for it now. Changed out of the picture just before one, and that's not drawn yet: so too)
            if (bp->anew_due)
                bp->anew_t = G.t;
            if (bp->anew_due || (unseen(r) == 1 && bp->anew_t > 0 && G.t - bp->anew_t < 0.15 && bp->fresh_t != G.t)) {
                d3.fresh = unseen(r) == 1 ? 1 : 2;
                d3.ease = false, bp->ease_until = bp->wrap_until = 0;
                bp->anew_due = false, bp->fresh_t = G.t;
            }
            if (band_dry) {
                if (d3.fresh) {
                    band3d_draw(m3, &d3);
                    d3.stamp = band3d_clock(m3);
                    live_note(r, m3, &d3, cine);
                }
                band3d_end();
                continue;
            }
            { int dc0_ = gfx_draw_calls(); band3d_cull = true; band3d_draw(m3, &d3); band3d_cull = false; dc_tally(2, gfx_draw_calls() - dc0_); }
#ifndef __vita__
            if (getenv("GHV_PLACELOG")) {       // tests: each member's hips and head where drawn (stage axes from the target)
                float hp[3], hd[3];
                if (band3d_placed(m3, &d3, 2, hp) && band3d_placed(m3, &d3, 0, hd))
                    fprintf(stderr, "place r%d t%.3f shot%d who%d moment%d hips %.3f %.3f %.3f head %.3f %.3f %.3f\n", r, G.t,
                            G.cine_shot, G.cine_who, moment, hp[0], hp[1], hp[2], hd[0], hd[1], hd[2]);
            }
#endif
            if (cine && G.venue3d) {
                // their shadow on the venue's floor under their feet: World Tour's players stand in a soft dark pool,
                // not pasted over the room (the kit's own is wider)
                // (with their real one on the floor, only what the floor under them loses of the light all round)
                shade_note(r, m3, &d3);
                if (shade.on)
                    band3d_shadow(m3, &d3, RGBA(3, 2, 8, 105), r ? 0.42f : 1.2f, r ? 0.32f : 0.85f);
                else if (!r || !shade_limbs(r, m3, &d3))
                    band3d_shadow(m3, &d3, RGBA(3, 2, 8, 190), r ? 0.55f : 1.35f, r ? 0.42f : 0.95f);
            }
            band3d_end();
            continue;
        }
        if (r == 1) {
            // the singer keeps moving: 32 frames with the mic at the mouth for a line, 16 with it down for the rests,
            // one over the other for the moment it comes up
            int sing = (int)(phase * 32) % 32, down = 32 + (int)(phase * 16) % 16;
            if (jump_f >= 0)
                band_frame(t, jump_f, cw, ch, m[0], bottom, w, h, lean, dip, tint);
            else {
            if (bp->mic < 1)
                band_frame(t, down, cw, ch, m[0], bottom, w, h, lean, dip,
                           with_alpha(tint, bp->mic < 0.5f ? 1 : 2 * (1 - bp->mic)));
            if (bp->mic > 0)
                band_frame(ts, sing, cw, ch, m[0], bottom, w, h, lean, dip,
                           with_alpha(tint, bp->mic > 0.5f ? 1 : 2 * bp->mic));
            }
        } else {
            // a pool of the stage's light at their feet, the one the camera's on brighter, and the cut-out's own shape
            // lying on the floor in front of it
            const Sprite * pool = atlas_get(res.stage, "dot");
            float pw = w * 1.5f, ph = pw * 0.26f;
            gfx_blend(BLEND_ADD);
            gfx_sprite(pool, m[0] - pw / 2, bottom - ph / 2, pw, ph, col3(G.key_col, G.focus == r ? 0.75f : 0.3f + 0.2f * G.band_loud));
            gfx_blend(BLEND_ALPHA);
            band_frame(t, f, cw, ch, m[0], bottom, w, -h * 0.18f, -lean * 0.18f, 0, RGBA(6, 3, 12, 120));
            // backlit: their own shape a little larger, added in the stage's key colour, swelling on the beat (whoever the
            // camera's on, or everyone under Star Power: a second draw of a member costs the Vita's fill rate)
            // everyone gets a thin rim of it; the one the camera's on a strong one
            if (!cfg.light_fx) {
            bool strong = G.focus == r || G.sp_active;
            gfx_blend(BLEND_ADD);
            band_frame(t, f, cw, ch, m[0], bottom + h * 0.01f, w * (strong ? 1.07f : 1.04f), h * (strong ? 1.035f : 1.02f),
                       lean, dip, col3(G.key_col, (0.3f + 0.45f * on_beat * G.band_loud) * (G.focus == r ? 1.4f : strong ? 1 : 0.6f)));
            gfx_blend(BLEND_ALPHA);
            }
            band_frame(t, f, cw, ch, m[0], bottom, w, h, lean, dip, tint);
        }
        // Star Power: they burn with it
        if (G.sp_active) {
            gfx_blend(BLEND_ADD);
            band_frame(r == 1 && jump_f < 0 ? ts : t, r == 1 ? (jump_f >= 0 ? jump_f : (int)(phase * 32) % 32) : f, cw, ch, m[0], bottom, w, h, lean, dip,
                       RGBA(90, 150, 255, 70 + (int)(90 * on_beat)));
            gfx_blend(BLEND_ALPHA);
        }
    }
    for (int i = 0; i < 3; i++)
        strip_top[i] = strip_bot[i] = 1;
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static void popup_always(const char * text)
{
    snprintf(G.popup, sizeof(G.popup), "%s", text);
    G.popup_t = G.t;
}

static void popup(const char * text)
{
    if (cfg.no_popups)
        return;
    snprintf(G.popup, sizeof(G.popup), "%s", text);
    G.popup_t = G.t;
}

static float fade(float z)
{
    if (z < Z_FAR * 0.6f)
        return 1;
    float a = 1 - (z - Z_FAR * 0.6f) / (Z_FAR * 0.4f);
    return a < 0 ? 0 : a * a * (3 - 2 * a);
}

static uint32_t with_alpha(uint32_t c, float a)
{
    float base = (c >> 24) / 255.0f;
    int v = (int)(base * a * 255 + 0.5f);
    return ALPHA(c, v < 0 ? 0 : v > 255 ? 255 : v);
}

// a quad lying on the highway, x0..x1 across, z0..z1 along (colours near and far)
static void flat(float x0, float x1, float z0, float z1, float y, const Sprite * s, float v0, float v1,
                 uint32_t near_c, uint32_t far_c)
{
    gfx_tex(s ? s->tex : NULL);
    float su0 = s ? s->u0 : 0, su1 = s ? s->u1 : 1;
    float sv0 = s ? s->v0 + (s->v1 - s->v0) * v0 : v0, sv1 = s ? s->v0 + (s->v1 - s->v0) * v1 : v1;
    const float p[4][3] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
    const float uv[4][2] = {{su0, sv0}, {su1, sv0}, {su1, sv1}, {su0, sv1}};
    const uint32_t c[4] = {near_c, near_c, far_c, far_c};
    gfx_quad(p, uv, c);
}

// a strip the length of the highway, fading out at the far end like the board
static void strip(float x0, float x1, float y, const Sprite * s, uint32_t c)
{
    flat(x0, x1, Z_NEAR, Z_FAR * 0.6f, y, s, 0, 1, c, c);
    for (int i = 0; i < 4; i++) {
        float z0 = Z_FAR * (0.6f + 0.1f * i), z1 = z0 + Z_FAR * 0.1f;
        flat(x0, x1, z0, z1, y, s, 0, 1, with_alpha(c, fade(z0)), with_alpha(c, fade(z1)));
    }
}

// a quad facing the camera standing on (x, y, z), w wide and h tall; uv inside the sprite
static void board(float x, float y, float z, float w, float h, const Sprite * s, float u0, float v0, float u1,
                  float v1, uint32_t c)
{
    gfx_tex(s ? s->tex : NULL);
    float su0 = s->u0 + (s->u1 - s->u0) * u0, su1 = s->u0 + (s->u1 - s->u0) * u1;
    float sv0 = s->v0 + (s->v1 - s->v0) * v0, sv1 = s->v0 + (s->v1 - s->v0) * v1;
    float rx = G.right[0] * w / 2, ry = G.right[1] * w / 2, rz = G.right[2] * w / 2;
    float ux = G.up[0] * h, uy = G.up[1] * h, uz = G.up[2] * h;
    const float p[4][3] = {
        {x - rx + ux, y - ry + uy, z - rz + uz}, {x + rx + ux, y + ry + uy, z + rz + uz},
        {x + rx, y + ry, z + rz}, {x - rx, y - ry, z - rz},
    };
    const float uv[4][2] = {{su0, sv0}, {su1, sv0}, {su1, sv1}, {su0, sv1}};
    const uint32_t cc[4] = {c, c, c, c};
    gfx_quad(p, uv, cc);
}

// where a point of the highway lands on the screen
static const float * proj_now;          // the projection the highway is drawn with this frame (a battle may shake it)

static void project(float x, float y, float z, float * sx, float * sy)
{
    const float * v = G.view, * p = proj_now ? proj_now : G.proj;
    float ex = v[0] * x + v[4] * y + v[8] * z + v[12];
    float ey = v[1] * x + v[5] * y + v[9] * z + v[13];
    float ez = v[2] * x + v[6] * y + v[10] * z + v[14];
    float cx = p[0] * ex + p[8] * ez, cy = p[5] * ey + p[9] * ez, cw = -ez;
    *sx = (cx / cw * 0.5f + 0.5f) * SCREEN_W;
    *sy = (0.5f - cy / cw * 0.5f) * SCREEN_H;
}

// where the HUD being drawn sits on the screen: several playing on one device each have theirs scaled into their own
// corner (gfx_2d_xform). What's found on the screen (a projected point) is put back into the HUD's own coordinates
static float hud_s = 1, hud_ox, hud_oy;

static void hud_local(float * x, float * y)
{
    *x = (*x - hud_ox) / hud_s;
    *y = (*y - hud_oy) / hud_s;
}

// the middle of this player's highway across, in the HUD's coordinates
static float hud_mid_x(void)
{
    float x, y;
    project(0, 0, 3.0f, &x, &y);
    hud_local(&x, &y);
    return x;
}

// three or four on one device: each one's meter stands over the far end of their own highway, in the middle of their strip.
// Its score plate's top, in the HUD's coordinates

static float cam_eye[3];     // where the camera stands, for the HUD's lit 3D pieces

static void setup_camera(void)
{
    // World Tour's, then lower and nearer for bigger gems, then high up to read further ahead
    // World Tour's fitted to World Tour itself (rendered from the player's disc: the fret buttons 87.8% down the
    // screen, the highway 40% of its width across there; its far end 42.4% down and 12.5% across, as its
    // highway_guitar1 has it, 160 wide and 3.2 times that at the play line): a wide lens close behind, so the
    // highway narrows hard toward its far end
    static const float eyes[4][3] = {{0, 4.299f, -3.132f}, {0, 4.0f, -5.5f}, {0, 5.7f, -6.9f}, {0, 5.4f, -9.5f}};
    static const float ats[4] = {6.684f, 3.9f, 5.4f, 8.75f}, fovs[4] = {75.38f, 40, 40, 34};
    G.camera = cfg.camera;
    float eye_v[3], at[3] = {0, 0, ats[cfg.camera]}, up[3] = {0, 1, 0};
    memcpy(eye_v, eyes[cfg.camera], sizeof(eye_v));
    const float * eye = eye_v;
    float fov = fovs[cfg.camera];
    G.camera_many = duo.on && duo.players > 2;
    if (G.camera_many && cfg.camera == 0) {
        // three or four across: small, so from higher up, which is longer on the screen for its width (0.74 of it, against 0.62) with nothing pulled out
        // of shape - and the buttons where they were, as wide
        eye_v[1] = 4.8f, eye_v[2] = -2.25f, at[2] = 4.75f, fov = 75;
    }
    G.camera_phone = false;         // (the phone's own nearer camera: back to World Tour's, as it played best)
    G.camera_tall = plat_below() > 0;
    if (G.camera_tall) {
        // a phone held upright: only the picture's middle shows, tall: further back and higher, all five lanes across
        // it and the highway running up most of it
        eye_v[1] = 8.5f;
        eye_v[2] = -9.0f;
        at[2] = 8.0f;
        fov = 42;
#ifndef __vita__
        if (getenv("GHV_TALLCAM"))      // tests: "height back ahead fov"
            sscanf(getenv("GHV_TALLCAM"), "%f %f %f %f", &eye_v[1], &eye_v[2], &at[2], &fov);
#endif
    } else if (G.camera_phone) {
        // a phone on its side, played on the glass: nearer and lower, the highway wide across the screen so its
        // gems are a finger's size and each lane stands over its own column
        eye_v[1] = 4.8f;
        eye_v[2] = -4.4f;
        at[2] = 4.4f;
        fov = 46;
#ifndef __vita__
        if (getenv("GHV_PHONECAM"))     // tests: "height back ahead fov"
            sscanf(getenv("GHV_PHONECAM"), "%f %f %f %f", &eye_v[1], &eye_v[2], &at[2], &fov);
#endif
    }
    mat_perspective(G.proj, fov, (float)SCREEN_W / SCREEN_H, 0.5f, 60);
    mat_lookat(G.view, eye, at, up);
    memcpy(cam_eye, eye, sizeof(cam_eye));
    // the highway sits a little low on the screen, as in the games
    G.right[0] = G.view[0];
    G.right[1] = G.view[4];
    G.right[2] = G.view[8];
    G.up[0] = G.view[1];
    G.up[1] = G.view[5];
    G.up[2] = G.view[9];
}

// ------------------------------------------------------------------------------------------------------- the song

// a drum chart's chords are hits at the same moment: each gem is its own note, so a missed kick costs the kick only
#define GAP_MIN 2.0                     // seconds between gems for freestyle
#define GAP_AFTER 0.3
#define PRESS_GRACE 0.13                // a press this soon after its lane's note was judged belongs to that note
#define NEXT_LATE 0.05                  // a drum hit this late on a gem may be meant for the next on that pad
#define ROLL_GAP 0.11                   // gems this close on a pad are a roll: no thumb keeps up with them
#define ROLL_RUN 4                      // that many in a row
#define ROLL_HOLD 0.18                  // a roll goes on while its pad was hit this recently
#define ROLL_TRADE 6                    // gems trading between two pads this fast are a roll as well
#define SPAM_GAP 0.12                   // the same frets again this soon: no thumb keeps up, it's a tremolo
#define SPAM_RUN 4                      // that many in a row
#define SPAM_HOLD 0.2                   // a tremolo goes on while its frets were hit this recently
#define SPAM_AFTER 0.3                  // hits this soon after a tremolo are still the tremolo
#define EARLY_GRACE 0.18                // a press this soon before its lane's note is that note, mistimed
#define SLIP_RUN 1.0
#define STRUM_EARLY 0.05                   // a strum this far ahead of the frets landing still plays the note (Clone Hero's)
#define STRUM_LENIENCY 0.08                // strum mode: a strum this soon after a note played on its fret isn't an overstrum                    // one stray press is a finger slipping, a second this soon is mashing

// songs converted before the kick had the open bit keep it in bit 7, and their charts are gone
static uint8_t drum_frets(const Note * n)
{
    return n->frets & 0x80 ? (n->frets & 0x1f) | FRET_OPEN : n->frets;
}

// as YARG lays four pads on five: cymbals on yellow and orange, the toms on blue and green. A chart that says
// nothing of toms and cymbals (plain) keeps its pads on their own colours, green up to the fifth lane
static uint8_t five_pads(uint8_t frets, uint8_t flags, bool plain)
{
    if (plain)
        return (uint8_t)((frets & ~0x08u) | (frets & 0x08 ? 0x10 : 0));
    uint8_t out = frets & (1 | FRET_OPEN);
    bool yt = (frets & 2) && (flags & NOTE_TOM_Y), bt = (frets & 4) && (flags & NOTE_TOM_B);
    bool gt = (frets & 8) && (flags & NOTE_TOM_G), yc = (frets & 2) && !yt, bc = (frets & 4) && !bt, gc = (frets & 8) && !gt;
    if (yc)
        out |= 2;                       // the yellow cymbal on the yellow
    if (yt)
        out |= out & 4 ? 16 : 4;        // the yellow tom moves to blue's lane, or green's when blue's taken
    if (bc)
        out |= 8;                       // the blue cymbal lives on the orange
    if (bt)
        out |= out & 4 ? 16 : 4;        // the blue tom on blue, or green's lane
    if (gt)
        out |= out & 16 ? 4 : 16;       // the green tom on green, or blue's lane
    if (gc)
        out |= out & 8 ? 16 : 8;        // the green cymbal on the orange, or green's own lane
    return out;
}

static void split_drums(void)
{
    const Part * p = G.part;
    int total = 0, used = 0;
    bool five = false, plain = true;        // plain: no note in the chart says tom or cymbal
    for (int i = 0; i < p->note_count; i++) {
        total += frets_count(drum_frets(&p->notes[i]));
        five |= (drum_frets(&p->notes[i]) & 0x10) != 0;
        plain &= (p->notes[i].flags & (NOTE_TOM_Y | NOTE_TOM_B | NOTE_TOM_G)) == 0;
    }
    // World Tour's kit from a 4-pad chart
    bool to_five = cfg.five_pads && !five;
    G.drum_notes = calloc(total + 1, sizeof(Note));
    if (!G.drum_notes)
        return;
    for (int i = 0; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        uint8_t frets = drum_frets(n), flags = n->flags;
        if ((flags & NOTE_KICK2) && !cfg.double_kick)
            frets &= ~FRET_OPEN;
        if (to_five) {
            frets = five_pads(frets, flags, plain);
            flags = (flags & ~(NOTE_TOM_Y | NOTE_TOM_G)) | NOTE_TOM_B;
        }
        // a phrase's last gem gone with its kick: the one before ends it
        if (!frets) {
            if ((flags & NOTE_SP_END) && used)
                G.drum_notes[used - 1].flags |= NOTE_SP_END;
            continue;
        }
        int left = frets_count(frets);
        for (int b = 0; b < 6; b++) {
            if (!(frets & (1 << b)))
                continue;
            Note * o = &G.drum_notes[used++];
            *o = *n;
            o->flags = flags;
            o->frets = (uint8_t)(1 << b);
            // the phrase ends once, on its last gem
            if (--left)
                o->flags &= ~NOTE_SP_END;
        }
    }
    G.drums = true;
    G.lanes = to_five ? 5 : 4;
    for (int i = 0; i < used; i++)
        if (G.drum_notes[i].frets & 0x10)
            G.lanes = 5;
    G.drum_part = *p;
    G.drum_part.notes = G.drum_notes;
    G.drum_part.note_count = used;
    G.part = &G.drum_part;
    G.freestyle = 0;
    G.gap_count = 0;
    for (int i = 0; i < used && G.gap_count < MAX_ZONES; i++) {
        double a = i ? G.drum_notes[i - 1].time / 1e6 : 0, b = G.drum_notes[i].time / 1e6;
        if (b - a >= GAP_MIN) {
            G.gaps[G.gap_count++] = (Zone){i ? a + GAP_AFTER : 0, b - WINDOW, -1};
            if (G.gap_count <= 4)
                plat_log("drums: gap %.2f to %.2f", a, b);
        }
    }
    plat_log("drums: %d gaps for freestyle", G.gap_count);
    // rolls: as YARG's lanes, the first gem is played and the rest come while the pad keeps going. Worked out from the
    // gems, not the chart's markers: a downloaded song's chart is gone once it's converted
    G.roll = calloc(used + 1, 1);
    for (int b = 0; G.roll && b < 6; b++) {
        int first = -1, prev = -1, run = 0;
        for (int i = 0; i <= used; i++) {
            if (i < used && !(G.drum_notes[i].frets & (1 << b)))
                continue;
            if (i < used && prev >= 0 && (G.drum_notes[i].time - G.drum_notes[prev].time) / 1e6 <= ROLL_GAP)
                run++;
            else {
                if (run >= ROLL_RUN) {
                    for (int k = first + 1; k <= prev; k++)
                        if (G.drum_notes[k].frets & (1 << b))
                            G.roll[k] = 1;
                    if (G.roll_count < MAX_ROLLS)
                        G.rolls[G.roll_count++] = (Zone){G.drum_notes[first].time / 1e6,
                                                         G.drum_notes[prev].time / 1e6, b};
                }
                first = i;
                run = 1;
            }
            prev = i;
        }
    }
    plat_log("drums: %d rolls", G.roll_count);
    // two pads traded faster than thumbs trade them: the same roll, kept going by either pad (the highway marks
    // both of its lanes)
    G.roll_mate = calloc(used + 1, 1);
    if (G.roll_mate)
        memset(G.roll_mate, -1, used + 1);
    for (int i = 0; G.roll && G.roll_mate && i < used;) {
        uint8_t fa = G.drum_notes[i].frets;
        if ((fa & FRET_OPEN) || G.roll[i]) {
            i++;
            continue;
        }
        int la = __builtin_ctz(fa), pb = -1, j = i + 1;
        while (j < used) {
            uint8_t fj = G.drum_notes[j].frets;
            if ((fj & FRET_OPEN) || (G.drum_notes[j].time - G.drum_notes[j - 1].time) / 1e6 > ROLL_GAP)
                break;
            int l = __builtin_ctz(fj);
            if (l == la) {
                if (pb < 0)
                    break;              // back on the first pad: a run on one pad, the lane pass already had it
            } else if (pb < 0)
                pb = l;
            else if (l != pb)
                break;                  // a third pad joins: not a trade
            j++;
        }
        if (j - i >= ROLL_TRADE && pb >= 0) {
            double t0 = G.drum_notes[i].time / 1e6, t1 = G.drum_notes[j - 1].time / 1e6;
            for (int k = i + 1; k < j; k++) {
                G.roll[k] = 1;
                G.roll_mate[k] = (int8_t)(__builtin_ctz(G.drum_notes[k].frets) == la ? pb : la);
            }
            if (G.roll_count + 2 <= MAX_ROLLS) {
                G.rolls[G.roll_count++] = (Zone){t0, t1, la};
                G.rolls[G.roll_count++] = (Zone){t0, t1, pb};
            }
            i = j;
        } else
            i++;
    }
}

// What no thumb can play: the same frets over and over, faster than a button goes. As Rock Band's tremolo lanes, the first
// gem is played and the rest pass while the frets keep being hit at a pace a thumb can keep. It goes by what the chart
// asks of the fingers, so nothing else in a song changes, and every gem here can still be played one by one
static void find_tremolos(void)
{
    const Part * p = G.part;
    G.roll = calloc(p->note_count + 1, 1);
    for (int i = 0, last; G.roll && i < p->note_count; i = last + 1) {
        const Note * n = p->notes;
        last = i;
        while (last + 1 < p->note_count && n[last + 1].frets == n[i].frets &&
               (n[last + 1].time - n[last].time) / 1e6 <= SPAM_GAP)
            last++;
        if (last - i + 1 < SPAM_RUN)
            continue;
        memset(G.roll + i + 1, 1, last - i);
        for (int l = 0; l < 6 && G.roll_count < MAX_ROLLS; l++)
            if (n[i].frets & (1 << l))
                G.rolls[G.roll_count++] = (Zone){n[i].time / 1e6, n[last].time / 1e6, l};
    }
    plat_log("tremolos: %d lanes", G.roll_count);
}

static void battle_undouble(void);

static void free_song(void)
{
    battle_undouble();          // the doubled notes back as charted, while the chart they're in is still there
    free(G.roll);
    G.roll = NULL;
    free(G.roll_mate);
    G.roll_mate = NULL;
    G.roll_count = G.gap_count = 0;
    audio_song_unload();
    vox_free();
    G.vocal = G.sing = false;
    free(G.drum_notes);
    G.drum_notes = NULL;
    G.drums = false;
    free(G.arc_notes);
    free(G.arc_src);
    free(G.arc_lead);
    G.arc_lead = NULL;
    free(G.arc_sp);
    G.arc_sp = NULL;
    G.arc_notes = NULL;
    G.arc_src = NULL;
    G.arcade = false;
    G.arc_solo = false;
    G.lanes = LANES;
    if (G.crowd_voice >= 0)
        sound_stop(G.crowd_voice);
    G.crowd_voice = -1;
    chart_free(G.chart);
    free(G.state);
    free(G.got);
    free(G.got_t);
    G.got_t = NULL;
    free(G.phrase);
    free(G.phrase_ok);
    free(G.solo);
    free(G.solo_hit);
    G.chart = NULL;
    G.part = NULL;              // (it pointed into the chart: a later song start read the freed one)
    G.state = G.got = NULL;
    G.phrase = NULL;
    G.phrase_ok = NULL;
    G.solo = NULL;
    G.solo_hit = NULL;
}

static void set_my_stem(float volume);
static bool stem_is_the_song(void);

// a player's own run from the top: their notes, score, meters (reset_play's first half; the second player on this
// device has only this)
static void reset_judging(void)
{
    const Part * p = G.part;
    G.out = false;
    G.saved = 0;
    G.ahead = G.known = 0;
    if (!G.second) {
        memset(&pedals_, 0, sizeof(pedals_));
        for (int k = 0; k < PD_COUNT; k++)
            pedals_.fx[k].t = pedals_.fx[k].pts_t = -1e9;
        if (p && p->note_count)
            pedals_.t0 = p->notes[0].time / 1e6, pedals_.t1 = p->notes[p->note_count - 1].time / 1e6;
        else
            pedals_.t1 = vox_end();
    }
    memset(G.state, PENDING, p->note_count + 1);
    memset(G.got, 0, p->note_count + 1);
    if (G.got_t)
        memset(G.got_t, 0, (p->note_count + 1) * sizeof(float));
    G.perfects = G.greats = G.goods = G.perfect_run = 0;
    G.rate_t = -100;    for (int i = 0; i < p->sp_count; i++)
        G.phrase_ok[i] = true;
    for (int i = 0; i < p->solo_count; i++)
        G.solo_hit[i] = 0;
    memset(G.sus, 0, sizeof(G.sus));
    for (int i = 0; i < MAX_SUS; i++)
        G.sus[i].note = -1;
    G.first = 0;
    G.score = 0;
    G.vox_points = 0;
    G.vox_good = G.vox_graded = 0;
    G.streak = G.best_streak = G.hits = G.misses = G.overhits = G.sp_hit = G.sp_lost = G.sp_notes_hit = 0;
    G.score_nosp = 0;
    G.off_sum = G.off_sq = 0;
    G.off_n = 0;
    G.early = G.on_time = G.late = 0;
    G.hit_log_n = 0;
    for (int i = 0; i < 6; i++)
        G.press_t[i] = -100;
    G.act_t = -100;
    G.sp = gmods.sp_start;              // (a Tour pedal can start the song with some)
    gf_setup();
    gf_flags();
    G.rock = G.needle = GF.on ? 29 / 60.0f : 0.5f;     // Flash's meter starts at 29 of its 60
    G.sp_active = G.sp_ready_told = false;
    G.sp_last_q = -1;
    G.failed = G.done = G.paused = G.snapped = false;
    G.fail_frames = 0;
    G.count_done = 0;
    for (int i = 0; i < SPARKS; i++)
        G.spark[i].life = 0;
    G.popup[0] = 0;
    G.miss_flash = G.sp_flash = 0;
    G.hit_pulse = G.miss_pulse = G.cheer = 0;
    G.solo_index = -1;
    G.section = -1;
    G.fret_play_t = -100;
    G.strum_pend_t = -100;
}

static double sync_zero;                // song time 0 on this device's clock (0: not playing to a schedule)
static int lead_hold;                   // frames still to draw before a song's count-in begins (game_draw)
static double lead_from;                // where in the song it leads to

static void reset_play(void)
{
    reset_judging();
    const Part * p = G.part;
    // back to the wide shot
    if (G.shots > 0) {
        G.shot = 0;
        G.venue = G.shot_tex[0];
        G.venue_lights = G.shot_glow[0];
        G.marks = G.shot_marks[0];
    }
    G.shot_t = -1e9;
    G.shot_section = -1;
    G.shot_sp = false;
    G.focus_solo = 0;
    for (int l = 0; l < 6; l++)
        G.pad_t[l] = G.judged_t[l] = -100;
    G.slip_t = -100;
    G.run_told = false;
    G.free_hits = 0;
    G.free_t = -100;
    G.pyro_t = G.paper_t = G.rocket_t = G.gas_t = -100;
    G.big_n = 0;
    G.party_t = -100;
    G.end_party = G.end_clap = false;
    G.cam_z = G.cam_tz = 1.04f;
    G.cam_tx = G.cam_ty = 0;
    G.focus = -1;
    G.wt_built = false;
    G.sp_on_t = -100;
    G.leap_t = -100;
    cards_song();
    for (int r = 0; r < 4; r++)
        G.leaping[r] = NULL, G.leap_seen[r] = -100, G.leap_n[r] = 0;
    G.cam_snap = true;
    G.fountain = G.laser = 0;
    G.crash_t = -100;
    for (int i = 0; i < 6; i++) {
        G.flame_t[i] = -100;
        G.miss_t[i] = -100;
    }
    G.wave_t = -100;
    G.kick = 0;
    G.shown_score = 0;
    G.ach_t = -100;
    G.strobe_t = -100;
    G.cue_i = 0;
    G.cue_mode = CUE_NONE;
    G.cue_step = 0;
    G.cue_t = G.flare_t = G.auto_t = -100;
    G.auto_mode = G.show_mode = CUE_NONE;
    G.held = 0;
    G.touch_count = 0;
    double first = p->note_count ? p->notes[0].time / 1e6 : 0;
    G.lead_in = Z_FAR / G.speed + 0.6 - first;
    if (G.lead_in < 1.2)
        G.lead_in = 1.2;
    G.t = -G.lead_in;
    // the count-in is on the drummer, and as the song comes in the camera pulls back to the whole stage
    G.intro_end = first - 1.2 < G.t + 2.6 ? first - 1.2 : G.t + 2.6;
    double from = 0;
    if (practice.on) {
        // only the stretch's notes, after a run-up of the highway's length
        practice.notes = 0;
        for (int i = 0; i < p->note_count; i++) {
            double nt = p->notes[i].time / 1e6;
            if (nt < practice.from || nt >= practice.to)
                G.state[i] = HIT;
            else
                practice.notes++;
            if (nt < practice.from)
                G.first = i + 1;
        }
        G.t = practice.from - Z_FAR / G.speed - 0.6;
        from = G.t > 0 ? G.t : 0;
        G.lead_in = from - G.t;
        G.intro_end = -100;             // straight to the notes: no camera show
    }
    G.start_t = G.t;
    G.metro_next = 0;
    while (G.metro_next < G.chart->beat_count && G.chart->beats[G.metro_next].time / 1e6 < G.t)
        G.metro_next++;
    // each plays their own part of the chart, or the nearest it has: a bass line charted as "rhythm" (as older charts
    // have it), a guitar only as co-op. Whoever you are on the stage plays what you play
    // (no part of their own: the nearest that's there - a bassist with no bass line follows the rhythm or lead
    // guitar's, as a bass most often does, rather than miming eighths through the silences)
    // (and where there's nothing nearer than somebody else's: one made for them out of what there is - backing.h. The bassist played the lead's solo beside him, note for
    // note; a drummer and a guitarist with no chart had nothing)
    static const int band_parts[4][5] = {{PART_DRUMS, -1}, {-1}, {PART_GUITAR, PART_COOP, PART_RHYTHM, PART_KEYS, -1}, {PART_BASS, PART_RHYTHM, -1}},
                     band_own[4] = {PART_DRUMS, -1, PART_GUITAR, PART_BASS};
    static Part * made[4];
    int me = member_me();
    for (int r = 0; r < 4; r++) {
        memset(&G.band_part[r], 0, sizeof(G.band_part[r]));
        G.band_part[r].held = -1e9;     // (nothing's rung yet: 0 had them playing the song's first beat, before any note)
        // (not in Arcade: the chart there is a bit of everybody's, and the guitarist strummed the drummer's strokes and the singer's words)
        if (r == me && r != 1 && !G.vocal && G.part && !G.arcade)
            G.band_part[r].part = G.part;
        for (int k = 0; r != 1 && !G.band_part[r].part && band_parts[r][k] >= 0; k++)
            for (int d = 3; d >= 0 && !G.band_part[r].part; d--)
                G.band_part[r].part = chart_part(G.chart, band_parts[r][k], d);
        backing_free(made[r]);
        made[r] = NULL;
        if (r == 3 && G.band_part[3].part && G.band_part[3].part == G.band_part[2].part)
            G.band_part[3].part = NULL;         // (a rhythm part the guitarist has: not the two of them on one)
        if (r != 1 && !G.band_part[r].part)
            G.band_part[r].part = made[r] = backing_part(G.chart, band_own[r]);
#ifndef __vita__
        if (made[r])
            plat_log("band: nothing charted for member %d: %d notes made for them", r, made[r]->note_count);
#endif
    }
    kit_deal();
    shows_open(G.song);
    plan_moments(G.song);
    plan_ending(G.song);
    if (G.show[1][0]) {
        disc_perf_stand(G.perf[1]);
        for (int k = 0; k < LEAPS; k++)
            disc_perf_stand(G.leap[1][k]);
    }
    set_my_stem(1);
    audio_song_fade(1, 0);
    G.song_speed = practice.on ? practice.speed : (cfg.song_speed >= 50 && cfg.song_speed <= 150 ? cfg.song_speed : 100) / 100.0f;
    audio_song_speed(G.song_speed);
    battle_reset();
    audio_song_play(from, G.lead_in);
    lead_hold = 3, lead_from = from;
    if (G.sing) {
        // singing the part: the recorded singer stays as a guide. Over an instrument, they're heard as they are
        if (G.vox_stem >= 0 && G.vocal)
            audio_stem_volume(G.vox_stem, 0.5f);
        G.vox_run = 0;
        // singing over an instrument is judged at the voice's own difficulty, the instrument's would be
        // Expert just because the hands chose Expert
        vox_start(G.vocal ? G.diff : cfg.sing_diff, G.autoplay);
        if (practice.on)
            vox_seek(G.t);
        // the singing's kept for the replay, from the count-in to the end and a bit
        if (!G.replaying && !practice.on && cfg.keep_singing)
            vox_record_start(G.t - 0.5, G.song->length_ms / 1000.0 - G.t + 15);
    }
    G.replay_last = GAME_PLAYING;
    if (!G.sing || G.replaying || practice.on || !cfg.keep_singing)
        vox_record_clear();
    if (G.replaying)
        replay_rewind();
    else
        replay_rec_begin();
    if (G.crowd_voice >= 0)
        sound_stop(G.crowd_voice);
    G.crowd_mood = SND_CROWD_NEUTRAL;
    G.crowd_voice = sound_play(res.snd[G.crowd_mood], cfg.crowd_vol * 0.03f, true);
}

bool game_vocal_part(void)
{
    return G.vocal;
}

// playing together (game_sync, co-op's Star Power): reset by each song
static float sync_k = 1;                // the audio's speed as nudged to catch up (1: as it is)
static struct { int kind[16]; float amt[16]; int n; } coop_in, coop_out;

// Arcade (the modifier): the whole band in one chart, played on buttons with no strum. arcade.c makes it; here it's given
// the song's singing and takes the part's place
static bool arc_together;              // every device's player in Arcade (game_arcade_together)

static bool arcade_build(int diff, int four)
{
    ArcSung * sung = NULL;
    int n = 0, cap = 0, t, len, pitch, lo, hi;
    for (int i = 0; vox_note(i, &t, &len, &pitch, &lo, &hi); i++) {
        if (pitch <= 0 || t < 0 || t > 2100000)
            continue;                           // (spoken, or a clap: no pitch to place it by)
        if (n >= cap) {
            cap = cap ? cap * 2 : 512;
            ArcSung * m = realloc(sung, sizeof(*sung) * (size_t)cap);
            if (!m)
                break;
            sung = m;
        }
        sung[n].time = t * 1000;
        sung[n].len = (uint32_t)len * 1000;
        sung[n++].height = hi > lo ? (float)(pitch - lo) / (float)(hi - lo) : 0.5f;
    }
    // (one hand plays it all on the one-hand keys: nothing's free to tap under a held note)
    bool holds = true;
#ifndef __vita__
    holds = cfg.touch_frets != 0 || (!game_touch_pads && plat_pad_last());
    if (getenv("GHV_ARCNOHOLD"))
        holds = false;                          // tests: every sustain let go for the next note
#endif
    holds = holds || arc_together;              // (each device makes everyone's: the same one, whatever it's played on)
    ArcChart a;
    bool ok = arcade_make(G.chart, diff, four != 0, holds, sung, n, G.part->sp, G.part->sp_count, &a);
    free(sung);
    if (!ok)
        return false;
    G.arc_notes = a.notes;
    G.arc_src = a.src;
    G.arc_lead = a.lead;
    G.arc_sp = a.sp;
    static Part aps[DUO_MAX];
    Part * ap = &aps[G.player_index >= 0 && G.player_index < DUO_MAX ? G.player_index : 0];
    *ap = *G.part;
    ap->notes = a.notes;
    ap->note_count = a.count;
    ap->sp = a.sp;
    ap->sp_count = a.sp_count;
    G.part = ap;
    G.arcade = true;
    G.arc_solo = a.solo;
    int per[PART_COUNT] = {0}, chords = 0;
    for (int i = 0; i < a.count; i++) {
        per[a.src[i]]++;
        chords += frets_count(a.notes[i].frets) > 1;
#ifndef __vita__
        if (getenv("GHV_ARCDUMP"))              // tests: every note of the chart (time, frets, its part)
            plat_log("arcnote %.3f %02x %d", a.notes[i].time / 1e6, a.notes[i].frets, a.src[i]);
#endif
    }
    plat_log("arcade: %s%d-lane, %d notes: guitar %d keys %d rhythm %d bass %d drums %d sung %d; %d chords", a.solo ? "solo mix, " : "",
             four ? 4 : 5, a.count, per[PART_GUITAR], per[PART_KEYS], per[PART_RHYTHM], per[PART_BASS], per[PART_DRUMS],
             per[PART_VOCALS], chords);
    return true;
}

// a Tour run's song: its three Crowd Goals live on the right (Stage Tour's way), its debuffs on a card as it starts
// (main.c's run sets them). A goal: its kind and its share of the song (turned into a count once the chart's known)
enum { RG_STREAK, RG_NOTES, RG_PHRASES, RG_SPNOTES, RG_NOSP, RG_MISSES, RG_KINDS };
static struct {
    int n;                      // goals (0: none)
    int kind[3];
    float share[3];             // of the notes, the phrases, the base score; RG_MISSES: the count itself
    int need[3];                // the count, worked out on the song
    char card[120];
    char where[48];
} rgoal;

void game_set_goals(int n, const int * kind, const float * share, const char * card, const char * where)
{
    rgoal.n = n < 0 ? 0 : n > 3 ? 3 : n;
    for (int k = 0; k < rgoal.n; k++)
        rgoal.kind[k] = kind[k], rgoal.share[k] = share[k], rgoal.need[k] = 0;
    snprintf(rgoal.card, sizeof(rgoal.card), "%s", card ? card : "");
    snprintf(rgoal.where, sizeof(rgoal.where), "%s", where ? where : "");
}

static int rgoal_need(int k)
{
    if (rgoal.need[k] > 0 || !G.part)
        return rgoal.need[k];
    int notes = G.part->note_count, ph = G.part->sp_count, spn = 0;
    for (int i = 0; G.phrase && i < notes; i++)
        spn += G.phrase[i] >= 0;
    float sh = rgoal.share[k];
    int v = 1;
    switch (rgoal.kind[k]) {
    case RG_STREAK: v = (int)(notes * sh); break;
    case RG_NOTES: v = (int)(notes * sh); break;
    case RG_PHRASES: v = (int)(ph * sh + 0.5f); break;
    case RG_SPNOTES: v = (int)(spn * sh); break;
    case RG_NOSP: v = (int)(G.base_score * sh / 100) * 100; break;
    default: v = (int)sh; break;
    }
    rgoal.need[k] = v < 1 ? 1 : v;
    if (rgoal.kind[k] == RG_MISSES)
        rgoal.need[k] = (int)sh;
    if (rgoal.kind[k] == RG_PHRASES && ph == 0)
        rgoal.kind[k] = RG_NOTES, rgoal.need[k] = (int)(notes * 0.8f);      // (no phrases in the chart: notes instead)
    if (rgoal.kind[k] == RG_SPNOTES && spn == 0)
        rgoal.kind[k] = RG_STREAK, rgoal.need[k] = (int)(notes * 0.25f);
    return rgoal.need[k];
}

// how far goal k has got (have / need), met for good, or gone for good
static void rgoal_state(int k, int * have, int * need, bool * met, bool * lost)
{
    *need = rgoal_need(k);
    *lost = false;
    switch (rgoal.kind[k]) {
    case RG_STREAK: *have = G.best_streak > G.streak ? G.best_streak : G.streak; break;
    case RG_NOTES: *have = G.hits; break;
    case RG_PHRASES: *have = G.sp_hit; break;
    case RG_SPNOTES: *have = G.sp_notes_hit; break;
    case RG_NOSP: *have = (int)G.score_nosp; break;
    default:
        *have = G.misses;
        *lost = G.misses > *need;
        *met = !*lost && G.t > G.last_note_end;
        return;
    }
    *met = *have >= *need;
    if (!*met && G.part) {
        // can't be got any more: the notes left can't make it
        int left = 0;
        for (int i = G.first; i < G.part->note_count; i++)
            left += G.state[i] == PENDING;
        if ((rgoal.kind[k] == RG_NOTES && *have + left < *need) || (rgoal.kind[k] == RG_STREAK && G.streak + left < *need &&
                                                                     G.best_streak < *need))
            *lost = true;
    }
}

int game_goals_met(void)
{
    int m = 0;
    for (int k = 0; k < rgoal.n; k++) {
        int have, need;
        bool met, lost;
        rgoal_state(k, &have, &need, &met, &lost);
        if (rgoal.kind[k] == RG_MISSES)
            met = G.misses <= need;
        m |= met ? 1 << k : 0;
    }
    return m;
}

const char * game_goal_text(int k, char * t, int size)
{
    int have, need;
    bool met, lost;
    rgoal_state(k, &have, &need, &met, &lost);
    switch (rgoal.kind[k]) {
    case RG_STREAK: snprintf(t, size, "A %d note streak", need); break;
    case RG_NOTES: snprintf(t, size, "Hit %d notes", need); break;
    case RG_PHRASES: snprintf(t, size, "Finish %d Star Power phrase%s", need, need == 1 ? "" : "s"); break;
    case RG_SPNOTES: snprintf(t, size, "Hit %d Star Power notes", need); break;
    case RG_NOSP: snprintf(t, size, "Score %d without Star Power", need); break;
    default: snprintf(t, size, "No more than %d misses", need); break;
    }
    return t;
}

static int stars_for(double score);

// the run's goals down the right, live: a bar each, DONE! once met, red once it can't be
static bool gh_hung(void);
static void draw_run_goal(void)
{
    if (!rgoal.n || G.sing || duo.on || plat_below() > 0)
        return;
    // (Stage Tour's: rounded dark cards on the right, the goal in the middle, a gold bar and how far along; done, a blue
    // strip across its foot reading DONE!)
    // (clear of what hangs on the highway's right rail)
    const float w = 212, x = SCREEN_W - w - 10;
    float y = (gh_hung() ? 282 : 330) - rgoal.n * 36;
    if (rgoal.where[0])
        font_draw_shadow(res.ui, rgoal.where, x + w, y - 22, 15, RGBA(220, 215, 205, 255), ALIGN_RIGHT);
    for (int k = 0; k < rgoal.n; k++) {
        int have, need;
        bool met, lost;
        rgoal_state(k, &have, &need, &met, &lost);
        char t[80];
        game_goal_text(k, t, sizeof(t));
        float h = 64;
        gfx_card(x, y, w, h, 8, RGBA(20, 22, 28, 215), RGBA(10, 11, 14, 215), met ? RGBA(90, 170, 255, 200) : lost ? RGBA(230, 80, 60, 160)
                                                                                                                  : RGBA(255, 255, 255, 26));
        font_draw_fit(res.ui, t, x + w / 2, y + 7, 16, w - 20, met ? RGBA(230, 236, 245, 255) : WHITE, ALIGN_CENTER);
        if (met) {
            gfx_round_rect(x, y + 30, w, h - 30, 8, RGBA(40, 130, 240, 245), RGBA(24, 96, 210, 245));
            gfx_rect(x, y + 30, w, 8, RGBA(40, 130, 240, 245));
            font_draw_shadow(res.title, "DONE!", x + w - 12, y + 34, 26, WHITE, ALIGN_RIGHT);
        } else {
            float f = need > 0 ? (float)have / need : 0;
            if (rgoal.kind[k] == RG_MISSES)
                f = 1 - (float)have / (need + 1);
            f = f < 0 ? 0 : f > 1 ? 1 : f;     // (20 misses of 4 ran the bar off the screen's left)
            gfx_round_rect(x + 12, y + 32, w - 24, 10, 3, RGBA(0, 0, 0, 200), RGBA(20, 20, 24, 220));
            if (f > 0)
                gfx_round_rect(x + 13, y + 33, (w - 26) * f, 8, 3, lost ? RGBA(230, 80, 60, 255) : RGBA(255, 200, 60, 255),
                               lost ? RGBA(170, 40, 30, 255) : RGBA(225, 140, 30, 255));
            snprintf(t, sizeof(t), "%d/%d", have > need && rgoal.kind[k] != RG_MISSES ? need : have, need);
            font_draw(res.ui, t, x + w - 12, y + 45, 14, lost ? RGBA(255, 130, 110, 255) : RGBA(225, 225, 230, 255), ALIGN_RIGHT);
        }
        y += h + 8;
    }
    // the boss's card as the song starts
    if (rgoal.card[0] && G.t < 4) {
        float a = G.t < 3 ? 1 : (float)(4 - G.t);
        a = a < 0 ? 0 : a;
        float cw = font_width(res.title, rgoal.card, 30) + 60;
        gfx_rect(SCREEN_W / 2 - cw / 2, 200, cw, 56, with_alpha(RGBA(60, 0, 0, 220), a));
        gfx_rect(SCREEN_W / 2 - cw / 2, 200, cw, 3, with_alpha(RGBA(255, 80, 60, 255), a));
        font_draw_shadow(res.title, rgoal.card, SCREEN_W / 2, 210, 30, with_alpha(RGBA(255, 200, 180, 255), a), ALIGN_CENTER);
    }
}

void run_icon(int idx, float x, float y, float size, uint32_t color)
{
    static Tex * t;
    static bool tried;
    if (!tried) {
        tried = true;
        t = tex_load_mem(run_icons_png, (int)sizeof(run_icons_png), TEX_MIPMAP);
    }
    if (!t || idx < 0 || idx >= RUN_ICON_COUNT)
        return;
    float cw = (float)RUN_ICON_CELL / t->w, chh = (float)RUN_ICON_CELL / t->h;
    float u = (idx % RUN_ICON_COLS) * cw, v = (idx / RUN_ICON_COLS) * chh;
    gfx_sprite(&(Sprite){t, u, v, u + cw, v + chh, RUN_ICON_CELL, RUN_ICON_CELL}, x, y, size, size, color);
}

static struct {
    int np, nc;
    int pedal[8], cons[4], cons_n[4];
} ritems;

void game_set_run_items(const int * pedals, int np, const int * cons, const int * cons_n, int nc)
{
    ritems.np = ritems.nc = 0;
    for (int k = 0; pedals && k < np && ritems.np < 8; k++)
        if (pedals[k] >= 0)
            ritems.pedal[ritems.np++] = pedals[k];
    for (int k = 0; cons && k < nc && ritems.nc < 4; k++)
        if (cons_n[k] > 0)
            ritems.cons[ritems.nc] = cons[k], ritems.cons_n[ritems.nc++] = cons_n[k];
}

// Stage Tour's in a Tour song: the pedals as big white icons on dark tiles across the top, the consumables as tiles
// down the left with how many
// the lyrics are along the screen's top this song: what else goes there moves under them (the user: "tour mode hud
// conflicts with lyrics")
static bool lyrics_on_top(void)
{
    return (!cfg.no_lyrics || G.sing) && G.view_mode < 2 && vox_has_lyrics();
}

// the pitch strip's across the top: somebody on this device is singing, whichever of them. (With several, only the first
// player's was shown: a second one had nothing to sing to but the words)
static int rem_at(int w);
static bool strip_on(void)
{
    if (G.sing)
        return true;
    for (int w = 1; duo.on && w < duo.players; w++)
        if (duo_state(w)->sing && rem_at(w) < 0)
            return true;
    return false;
}

// several on this device with Stage Tour's HUD: each one's highway carries its own, as one player's does
static bool duo_st(void)
{
    return duo.on && cfg.hud_style == 1 && plat_below() <= 0;
}

// how much bigger their plates are for their highway's size than one player's (or their numbers are too small to read), and
// where a singer's cluster of them starts down their HUD (it ends 26 off its bottom)
#define ST_VOX_PH 25.0f
#define ST_VOX_MH 11.0f
#define ST_VOX_GAP 6.0f
static float st_size(void)
{
    return !duo.on ? 1 : duo.players > 2 ? 1.32f : 1.2f;
}

static float st_vox_top(void)
{
    return SCREEN_H - 26 - (2 * (ST_VOX_PH + ST_VOX_MH) * st_size() + 3 * ST_VOX_GAP);
}

// what stands in the top right corner starts lower: under the lyrics, or a phone's pause button when it's on its side
// how much of the picture's top a duel's bar takes (a battle, another device's player): the words and the corner go under it
static float duel_top(void)
{
    if (plat_below() > 0 || G.view_mode)
        return 0;
    if (duo.on)                         // (several here: the bar's for two against each other)
        return duo_battle_on() && duo.players == 2 ? 40 : 0;
    return battle.on ? 40 : !versus.on ? 0 : versus.mode == 2 ? 66 : 40;
}

// and on a phone held upright, how far down the right of the picture it reaches (it's under the words there)
static float duel_low(void)
{
    if (plat_below() <= 0 || G.view_mode || duo.on || (!battle.on && !versus.on))
        return 0;
    return battle.on || versus.mode != 2 ? 126 : 94 + 17 * (rem_n > 1 ? rem_n + 1 : 2);
}

static bool corner_low(void)
{
    return lyrics_on_top() || (game_touch_pads && plat_below() <= 0);
}

static void st_flat_plate(float l, float top, float w, float ph);
static void st_halo(float x, float y, float r, uint32_t c);
static void draw_run_items(void)
{
    if ((!ritems.np && !ritems.nc) || G.sing || (duo.on && !net.on) || plat_below() > 0)
        return;
    float a = G.t < 0.5 ? (float)(G.t / 0.5) : 1;
    a = a < 0 ? 0 : a;
    const float all = a;
    a = clamp01((float)(G.t - 4.1) / 0.5f);     // (the pedals once the song's card has gone: they were under it)
    const float ts = 50, gap = 10;
    float x0 = SCREEN_W / 2.0f - (ritems.np * ts + (ritems.np - 1) * gap) / 2;
    for (int k = 0; k < ritems.np; k++) {
        const float x = x0 + k * (ts + gap), y = lyrics_on_top() ? 62 : 10;
        const int pd = ritems.pedal[k];
        // its light: on while it's at work all along, flaring as it does something
        const float age = pd >= 0 && pd < PD_COUNT ? (float)(G.t - pedals_.fx[pd].t) : 1e9f, hit = age >= 0 && age < 0.45f ? 1 - age / 0.45f : 0;
        const float lit = pd >= 0 && pd < PD_COUNT ? fmaxf(hit, 0.55f * pedals_.fx[pd].on) : 0, grow = 3.5f * hit * hit;
        if (lit > 0.02f && a > 0) {
            gfx_blend(BLEND_ADD);
            st_halo(x + ts / 2, y + ts / 2, ts * (0.95f + 0.25f * hit), RGBA(90, 205, 255, (int)(150 * lit * a)));
            gfx_blend(BLEND_ALPHA);
        }
        st_flat_plate(x - grow, y - grow, ts + 2 * grow, ts + 2 * grow);
        run_icon(pd, x + 6 - grow * 0.6f, y + 6 - grow * 0.6f, ts - 12 + grow * 1.2f, with_alpha(pd < 0 ? RGBA(120, 124, 132, 120) : WHITE, a * (0.72f + 0.28f * (lit > 0.4f ? 1 : lit / 0.4f))));
        if (pd >= 0)            // (its lamp, as a pedal has)
            gfx_round_rect(x + ts - 10, y + 5, 5, 5, 2.5f, lit > 0.05f ? RGBA(120, 235, 255, (int)(255 * a)) : RGBA(44, 50, 58, (int)(255 * a)), lit > 0.05f ? RGBA(60, 190, 240, (int)(255 * a)) : RGBA(26, 30, 36, (int)(255 * a)));
        // what it has just made
        const float since = pd >= 0 && pd < PD_COUNT ? (float)(G.t - pedals_.fx[pd].pts_t) : 1e9f;
        if (since >= 0 && since < 1.1f && pedals_.fx[pd].pts >= 1) {
            char t[24];
            snprintf(t, sizeof(t), "+%ld", (long)(pedals_.fx[pd].pts + 0.5));
            font_draw_shadow(res.ui, t, x + ts / 2, y + ts + 4 + grow, 14, with_alpha(RGBA(150, 235, 255, 255), a * (since > 0.8f ? (1.1f - since) / 0.3f : 1)), ALIGN_CENTER);
        }
    }
    a = all;
    const float cs = 46;
    for (int k = 0; k < ritems.nc; k++) {
        const float x = 14, y = SCREEN_H * 0.34f + k * (cs + 10);
        if (a > 0.5f)
            st_flat_plate(x, y, cs, cs);
        run_icon(PD_COUNT + ritems.cons[k], x + 5, y + 5, cs - 10, with_alpha(WHITE, a));
        if (ritems.cons_n[k] > 1) {
            char t[8];
            snprintf(t, sizeof(t), "x%d", ritems.cons_n[k]);
            font_draw_shadow(res.ui, t, x + cs - 3, y + cs - 18, 15, with_alpha(WHITE, a), ALIGN_RIGHT);
        }
    }
}

void game_crowd_refill(void)
{
    G.rock = G.needle = 1;
}

void game_net_mods(int r, const GameMods * m)
{
    if (r >= 0 && r < DUO_MAX && rem[r].slot > 0 && m)
        mods_x[rem[r].slot - 1] = *m;
}

void game_set_mods(const GameMods * m)
{
    static const GameMods none = {1, 1, 1, 1, 1, 0, false, 0, 1, 1, 1};
    gmods = m ? *m : none;
}

bool game_arcade(void)
{
    return G.arcade;
}

bool game_arcade_solo(void)
{
    return G.arcade && G.arc_solo;
}

// the main menu's ARCADE: the songs from it start as Arcade, 1: 4-Lane, 2: 5-Lane (0: as charted)
static int arc_want;

void game_arcade_together(bool on)
{
    arc_together = on;
}

// which part Arcade starts from (its Star Power phrases): the first there of these, on every device alike
static int arcade_from(const Chart * c, int diff)
{
    static const int order[] = {PART_GUITAR, PART_RHYTHM, PART_KEYS, PART_BASS, PART_COOP, PART_DRUMS};
    for (int k = 0; k < 6; k++) {
        const Part * p = chart_part(c, order[k], diff);
        if (p && p->note_count)
            return order[k];
    }
    return PART_GUITAR;
}
void game_set_arcade(int lanes)
{
    arc_want = lanes < 0 ? 0 : lanes > 2 ? 2 : lanes;
}

int game_arcade_lanes(void)
{
    return G.arcade ? G.lanes : 0;
}

// in Arcade a miss mutes the stem of the part the note came from
static void arcade_stem(int i)
{
    if (!G.arcade || !G.arc_src || !G.song || G.song->stem_count < 2 || G.second)
        return;                         // (another's Arcade beside this one's: the sound is this one's to mute)
    int st = G.song->part_stem[G.arc_src[i]];
    if (st == G.my_stem)
        return;
    if (G.my_stem >= 0)
        audio_stem_volume(G.my_stem, 1);
    G.my_stem = st;
}

// a player's part's tables: each note's state, the phrases and solos each note is in, the score with no multiplier (for
// the stars), the song's end
static bool part_tables(int part)      // false: no memory for them
{
    const Part * p = G.part;
    G.state = malloc(p->note_count + 1);
    G.got = malloc(p->note_count + 1);
    G.got_t = calloc(p->note_count + 1, sizeof(float));
    G.phrase = malloc((p->note_count + 1) * sizeof(int16_t));
    G.phrase_ok = calloc(p->sp_count + 1, sizeof(bool));
    G.solo = malloc((p->note_count + 1) * sizeof(int16_t));
    G.solo_hit = calloc(p->solo_count + 1, sizeof(int));
    if (!G.state || !G.got || !G.got_t || !G.phrase || !G.phrase_ok || !G.solo || !G.solo_hit) {
        plat_log("game: no memory for the part's notes");
        return false;
    }
    G.base_score = 0;
    G.last_note_end = 0;
    for (int i = 0; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        G.phrase[i] = -1;
        G.solo[i] = -1;
        for (int k = 0; k < p->sp_count; k++)
            if (n->time >= p->sp[k].start && n->time < p->sp[k].end)
                G.phrase[i] = k;
        for (int k = 0; k < p->solo_count; k++)
            if (n->time >= p->solos[k].start && n->time < p->solos[k].end)
                G.solo[i] = k;
        // what a perfect run scores without Star Power, the multiplier building up as it goes (YARG's base score)
        int mult = 1 + i / 10, max = part == PART_BASS ? 6 : 4;
        if (mult > max)
            mult = max;
        G.base_score += (50 * frets_count(n->frets) + 25 * n->sustain_beats / 100.0) * mult;
        double end = (n->time + (double)n->len) / 1e6;
        if (end > G.last_note_end)
            G.last_note_end = end;
    }
    return true;
}

void game_duo_stop(void)
{
    net.on = false;
    net.out_n = 0;
    memset(rem, 0, sizeof(rem));
    rem_n = 0;
    for (int w = 0; w < DUO_MAX; w++)
        nin[w].on = false, nin[w].n = 0;
    if (!duo.on)
        return;
    for (int w = 1; w < duo.players; w++) {
        duo_swap(w);
        free(G.roll);
        free(G.roll_mate);
        free(G.drum_notes);
        free(G.state);
        free(G.got);
        free(G.got_t);
        free(G.phrase);
        free(G.phrase_ok);
        free(G.solo);
        free(G.solo_hit);
        free(G.arc_notes);
        free(G.arc_src);
        free(G.arc_lead);
        free(G.arc_sp);
        duo_swap(w);
        memset(&G_extra[w - 1], 0, sizeof(G_extra[w - 1]));
    }
    duo.on = false;
    duo.players = 0;
}

void (*game_before_load)(void);         // main.c: the menus' own 3D let go before a song's venue and band load

bool game_start(Song * song, int part, int diff)
{
    const double load0 = gfx_real_us();     // (how long each part of a song's loading takes: the log's)
    if (game_before_load)
        game_before_load();
    gfx_tidy();                         // (the menus' stage gone for good before the song's comes)
    game_duo_stop();
#ifndef __vita__
    if (getenv("GHV_SLOWLOAD"))         // tests: a device that takes this long to load a song (ms), as a Vita does
        plat_sleep_us(atoi(getenv("GHV_SLOWLOAD")) * 1000);
#endif
    sync_zero = 0;
    sync_k = 1;
    coop_in.n = coop_out.n = 0;
    free_song();               // (the last song's doubled notes go back as charted in there)
    char path[400];
    res_wait_sounds();
    snprintf(path, sizeof(path), "%s/notes.vhc", song->folder);
    G.chart = chart_load(path);
    if (!G.chart)
        return false;
    if (!G.chart->cue_count)            // converted before the charts kept their light shows: from the song's own chart
        G.chart->cue_count = cues_load(song->folder, G.chart, &G.chart->cues);
#ifndef __vita__
    plat_log("lighting: %d cues", G.chart->cue_count);
    for (int i = 0; getenv("GHV_CUELOG") && i < G.chart->cue_count; i++)
        plat_log("cue %.3f %s", G.chart->cues[i].time / 1e6, G.chart->cues[i].name);
#endif
    if (arc_together && arc_want)
        part = arcade_from(G.chart, diff);
    static Part vox_part;
    G.vocal = part == PART_VOCALS && vox_load(song->folder);
    G.sing = G.vocal || (cfg.sing_along && vox_load(song->folder));
    if (!G.sing)
        vox_load(song->folder);         // when the singer sings
    if (G.vocal) {
        vox_part.part = part;
        vox_part.diff = diff;
        G.part = &vox_part;
    } else
        G.part = chart_part(G.chart, part, diff);
    if (!G.part || (G.part->note_count == 0 && !G.vocal)) {
        chart_free(G.chart);
        G.chart = NULL;
        G.part = NULL;
        return false;
    }
    G.lanes = LANES;
    if (part != PART_DRUMS && !G.vocal && cfg.taps) {
        // the modifiers: HOPOs to taps, or every note a tap
        Note * nn = (Note *)G.part->notes;
        for (int i = 0; i < G.part->note_count; i++)
            if (cfg.taps == 2 || (nn[i].flags & NOTE_HOPO))
                nn[i].flags = (uint8_t)((nn[i].flags & ~NOTE_HOPO) | NOTE_TAP);
    }
    // Arcade: built from the whole band (a song with drums alone too: its chart from them, on the frets)
    bool arc_done = arc_want && !G.vocal && !duo.on && !battle.armed && arcade_build(diff, arc_want == 1);
    if (arc_want && !arc_done && !G.vocal)
        plat_log("arcade: no band chart here, the part as charted");
    if (part == PART_DRUMS && !arc_done)
        split_drums();
    else if (!G.vocal) {
        if (!G.arcade)
            find_tremolos();
        else if (arc_want == 1)
            G.lanes = 4;
    }
    G.song = song;
    G.part_id = part;
    G.diff = diff;
    G.beat_best = song->best[part][diff].score;
    battle.on = battle.armed && !practice.on;
    battle.armed = false;
    battle.base_speed = 0;      // the highway speed is read afresh
    ghost_start(song, part, diff);
    const Part * p = G.part;
    if (!part_tables(part)) {
        free_song();
        return false;
    }
    if (G.sing) {
        G.base_score += vox_base_score();
        G.last_note_end = fmax(G.last_note_end, vox_end());
    }
    // the backing and every part's stem play; a miss mutes this part's
    const char * stems[MAX_STEMS];
    for (int i = 0; i < song->stem_count; i++)
        stems[i] = song->stems[i];
    if (!audio_song_load(song->folder, stems, song->stem_count)) {
        free_song();
        return false;
    }
    const double load1 = gfx_real_us();
    // a lone stem is the whole song, whatever it's called: a miss or the whammy would take all of it
    G.my_stem = song->stem_count > 1 ? song->part_stem[part] : -1;
    // drums often come as a few stems: a miss quiets all of them
    G.drum_stem_count = 0;
    for (int i = 0; G.drums && i < song->stem_count; i++)
        if (!strncmp(song->stems[i], "drums", 5))
            G.drum_stems[G.drum_stem_count++] = i;
    if (G.drum_stem_count == song->stem_count)
        G.drum_stem_count = 0;
    G.vox_stem = song->stem_count > 1 ? song->part_stem[PART_VOCALS] : -1;
    for (int i = 0; G.vox_stem < 0 && song->stem_count > 1 && i < song->stem_count; i++)
        if (!strncasecmp(song->stems[i], "vocals", 6))
            G.vox_stem = i;             // a singer recorded apart, with no part charted for it
    ear.peak = 0;                       // the singer listens afresh
    ear.heard = -100;
    G.speed = (4.0 + cfg.speed * 0.8) * (gmods.speed_k > 0.2f ? gmods.speed_k : 1);   // (the Tour's Hyperspeed)
    G.highway = res_highway(strcmp(cfg.highway, "own") ? cfg.highway : "judy");   // ("own": the guitarist's, once picked)
    pick_venue(song);
    const double load2 = gfx_real_us();
    tex_free(G.art);
    G.art = NULL;
    if (G.venue || G.unstaged) {
        char art[320];
        snprintf(art, sizeof(art), "%s/album.jpg", song->folder);
        FILE * f = fopen(art, "rb");
        if (f) {
            fclose(f);
            G.art = tex_load(art, TEX_MIPMAP);
        }
    }
    G.crowd_voice = -1;
    setup_camera();
    cine_warm();                // the close shots' views of the venue, now and not at each cut
    plat_set_perf(1);
    reset_play();
    plat_log("game: %s - %s, %s %s, %d notes, %d phrases, lead-in %.2f s; loaded in %.1f s (chart and sound %.1f, stage and band %.1f)", song->artist, song->name,
             part_name(part), diff_name(diff), p->note_count, p->sp_count, G.lead_in, (gfx_real_us() - load0) / 1e6, (load1 - load0) / 1e6, (load2 - load1) / 1e6);
    return true;
}

void game_practice(double from, double to, float speed)
{
    practice.on = true;
    practice.from = from;
    practice.to = to;
    practice.speed = speed;
    practice.ramp = 0;
    practice.target = 100;
    practice.runs = practice.best = 0;
}

static int battle_level = -1;          // the next battle's rival, -1 the Options' choice

void game_battle(int level)
{
    battle.armed = true;
    battle_level = level;
}

void game_practice_ramp(int step_pct, int target_pct)
{
    practice.ramp = step_pct;
    practice.target = target_pct;
}

bool game_practice_info(int * speed_pct, int * runs, int * best_pct)
{
    if (speed_pct)
        *speed_pct = (int)(practice.speed * 100 + 0.5f);
    if (runs)
        *runs = practice.runs;
    if (best_pct)
        *best_pct = practice.best;
    return practice.on;
}

void game_restart(void)
{
    reset_play();
    if (duo.on) {
        // every local player from the top too, on the first's new start
        double t = G.t, lead = G.lead_in;
        for (int w = 1; w < duo.players; w++) {
            duo_swap(w);
            reset_judging();
            G.t = t;
            G.lead_in = lead;
            G.paused = false;
            duo_swap(w);
        }
        memset(duo.sp_seen, 0, sizeof(duo.sp_seen));
        memset(duo.on_seen, 0, sizeof(duo.on_seen));
        memset(duo.was, 0, sizeof(duo.was));      // a button held over Retry isn't a fresh press
        memset(duo.pressed, 0, sizeof(duo.pressed));
    }
}

void game_stop(void)
{
#ifndef __vita__
    lite_keep();
#endif
    game_duo_stop();
    if (battle.on && battle.base_speed > 0)
        G.speed = battle.base_speed;
    battle.on = false;
    battle.base_speed = 0;
    if (G.drums)
        plat_log("drums: %d freestyle hits", G.freestyle);
    practice.on = false;
    G.view_mode = 0;
    if (G.replaying) {
        G.replaying = false;
        vox_replay(false);
        audio_voice(NULL, 0, 1, 0, 0, 0);
    }
    audio_song_speed(1);
    memset(G.band, 0, sizeof(G.band));
    res_band_free();
    cards_free();
    battle_undouble();
    // the venue's other shots go with the song (the wide one stays cached for the next)
    if (G.shots > 1) {
        Tex * a, * b;
        res_venue_shot(NULL, 1, &a, &b);
        G.venue = G.shot_tex[0];
        G.venue_lights = G.shot_glow[0];
        G.marks = G.shot_marks[0];
    }
    G.shots = 0;
    free_song();
    tex_free(G.art);
    G.art = NULL;
    plat_set_perf(0);
    game_log_whammy();
}

int game_battle_state(void)
{
    return battle.on ? (battle.result ? battle.result : 3) : 0;
}

void game_playing(int * part, int * diff)
{
    *part = G.part_id;
    *diff = G.diff;
}

// the section the song is in now (the chart's name for it), "" when the chart names none
void game_section_now(char * out, int size)
{
    const Chart * c = G.chart;
    out[0] = 0;
    if (!c || !c->section_count)
        return;
    int k = -1;
    for (int i = 0; i < c->section_count && c->sections[i].time / 1e6 <= G.t; i++)
        k = i;
    if (k >= 0)
        snprintf(out, size, "%s", c->sections[k].name);
}

void game_status(int * song_pct, int * notes_pct)
{
    double start = 0, end = G.last_note_end > 0 ? G.last_note_end : 1;
    if (practice.on)
        start = practice.from, end = practice.to;   // how far through the stretch, not the song
    double t = G.t - start, len = end - start > 0.01 ? end - start : 0.01;
    *song_pct = t <= 0 ? 0 : t >= len ? 100 : (int)(t * 100 / len);
    int judged = G.hits + G.misses;
    *notes_pct = judged ? G.hits * 100 / judged : -1;
}

void game_log_whammy(void)
{
    if (G.sp_from_bar > 0)
        plat_log("whammy: %.1f%% of the Star Power meter earned on sustains", G.sp_from_bar * 100);
    G.sp_from_bar = 0;
    plat_log("sustains: %d let go early", G.sus_dropped);
    G.sus_dropped = 0;
    audio_log_cost();
}

void game_pause(bool pause)
{
    G.paused = pause;
    audio_song_pause(pause);
    plat_set_perf(!pause);              // paused: the menu clocks, and the screen may dim
    if (G.crowd_voice >= 0)
        sound_volume(G.crowd_voice, pause ? 0 : cfg.crowd_vol * 0.03f);
}

// a replay (replay_load'ed) from the top: its part and difficulty, its singing over the song
bool game_start_replay(Song * song)
{
    const ReplayInfo * in = replay_info();
    if (!in)
        return false;
    G.replaying = true;
    G.autoplay = false;
    replay_rec_void();
    vox_replay(true);
    if (!game_start(song, in->part, in->diff)) {
        G.replaying = false;
        vox_replay(false);
        return false;
    }
    G.autoplay = false;
    vox_autoplay(false);
    // the singing mixed into the song (once; the chart's notes are loaded now)
    if (G.sing)
        replay_mix_voice(cfg.voice_style);
    int n, ch;
    float t0;
    const int16_t * v = replay_voice(&n, &t0, &ch);
    audio_voice(v, n, ch, VOICE_RATE, t0, v ? game_my_voice_volume() : 0);
    return true;
}

// the song's own singing in a replay: 2 as it is, 1 low under yours, 0 muted; false when the song has no singing of
// its own apart from the rest
bool game_replay_song_vocals(int level)
{
    if (G.vox_stem < 0)
        return false;
    audio_stem_volume(G.vox_stem, level == 2 ? 1 : level == 1 ? 0.25f : 0);
    return true;
}

float game_my_voice_volume(void)
{
    static const float levels[6] = {0, 0.5f, 0.75f, 1, 1.5f, 2};
    return levels[cfg.voice_level < 0 || cfg.voice_level > 5 ? 3 : cfg.voice_level];
}

void game_replay_my_voice(float volume)
{
    audio_voice_volume(volume);
}

void game_replay_voice_style(int style, float volume)
{
    audio_voice(NULL, 0, 1, 0, 0, 0);
    replay_mix_voice(style);
    int n, ch;
    float t0;
    const int16_t * v = replay_voice(&n, &t0, &ch);
    audio_voice(v, n, ch, VOICE_RATE, t0, v ? volume : 0);
}

void game_set_view(int view)
{
    G.view_mode = view;
}

void game_set_autoplay(bool on)
{
    if (on)
        replay_rec_void();      // the bot's run is nobody's
    vox_autoplay(on);
    G.autoplay = on;
}

// YARG's stars: shares of the base score (gold takes Star Power)
static int stars_for(double score)
{
    static const double guitar[6] = {0.06, 0.12, 0.2, 0.47, 0.78, 1.15}, bass[6] = {0.05, 0.1, 0.19, 0.47, 0.78, 1.15};
    const double * cut = G.part_id == PART_BASS ? bass : guitar;
    int s = 0;
    for (int i = 0; i < 6; i++)
        if (G.base_score > 0 && score >= cut[i] * G.base_score)
            s = i + 1;
    return s;
}

void game_versus(const char * name)
{
    memset(&versus, 0, sizeof(versus));
    if (name) {
        versus.on = true;
        snprintf(versus.name, sizeof(versus.name), "%s", name);
        versus.rock = 0.5f;
    }
}

void game_versus_mode(int mode)
{
    versus.mode = mode;
}

#ifndef __vita__
// tests (GHV_VERSUS=mode): another device's player, made up, for how the HUD tells it
void game_versus_test(int mode)
{
    game_versus("Somebody Else");
    versus.mode = mode;
    versus.score = 18250;
    versus.streak = 34;
    versus.rock = 0.7f;
}
#endif

int game_battle_fired(void)
{
    if (!battle.out_n)
        return -1;
    int a = battle.out[0];
    memmove(battle.out, battle.out + 1, sizeof(int) * --battle.out_n);
    return a;
}

void game_battle_attack(int a)
{
    if (battle.on && battle.net && a >= 0 && a < ATK_COUNT && battle.theirs_n < 3)
        battle.theirs[battle.theirs_n++] = a;
}

bool game_out_now(void)
{
    return G.out;
}

void game_versus_out(bool out)
{
    versus.out = out;
}

bool game_failed_now(void)
{
    return G.failed;
}

void game_versus_failed(bool failed)
{
    versus.failed = failed;
}

void game_versus_update(int score, int streak, float rock, int pct, bool done)
{
    versus.score = score;
    versus.streak = streak;
    versus.rock = rock;
    versus.pct = pct;
    versus.done = done;
}

// ------------------------------------------------------------------------------------------- playing together

// the song at `want` (song time) now: the audio there, the notes before it out of the reckoning (a late start skips
// them unjudged, as the other one heard the song begin)
static void sync_seek(double want)
{
    if (want < 0)
        audio_song_play(0, -want);
    else
        audio_song_play(want, 0);
    if (want > G.t + 0.05 && G.part && !G.vocal) {
        const Part * p = G.part;
        for (int i = G.first; i < p->note_count && p->notes[i].time / 1e6 < want - 0.05; i++)
            if (G.state[i] == PENDING)
                G.state[i] = HIT;           // (not a hit: never counted, nor missed)
    }
    G.t = want;
}

// the moment of song time 0 known better: moved by so much (seconds), a little at a time
void game_sync_shift(double by)
{
    if (sync_zero > 0)
        sync_zero += by;
}

void game_sync(double zero)
{
    sync_zero = zero;
    sync_k = 1;
    if (zero <= 0 || !G.part)
        return;
    double want = (plat_now_us() / 1e6 - zero) * G.song_speed;
    if (want < G.t) {
        // early: a longer run-up than the song's own (the count-in and the camera's show keep to the song's)
        G.lead_in = -want;
        G.start_t = want;
    }
    sync_seek(want);
    plat_log("sync: song time %.3f now (the schedule's)", want);
}

// each frame of a song played to a schedule: drifting (a stall, the two devices' sound clocks a little apart), nudged
// back by running a touch fast or slow; far off (over 0.15 s), straight there
static void sync_keep(void)
{
    if (sync_zero <= 0 || G.paused || G.replaying || practice.on)
        return;
    double want = (plat_now_us() / 1e6 - sync_zero) * G.song_speed, at = audio_song_time(), off = at - want;
#ifndef __vita__
    static double logged;
    if (getenv("GHV_SYNCLOG") && fabs(at - logged) >= 1) {
        struct timespec rt;
        clock_gettime(CLOCK_REALTIME, &rt);     // (the real time: a test's fixed clocks run apart)
        plat_log("sync: song %.3f schedule %.3f off %.1f ms speed %.3f wall %.3f real %.3f", at, want, off * 1000, sync_k,
                 plat_now_us() / 1e6, (double)(rt.tv_sec % 100000) + rt.tv_nsec / 1e9);
        logged = at;
    }
#endif
    if (fabs(off) > 0.15) {
        plat_log("sync: %.0f ms off at %.2f: back on time", off * 1000, at);
        sync_seek(want);
        G.t = want - game_audio_offset_ms() / 1000.0;
        off = 0;
    }
    // (from 8 ms off till it's within 1.5: it was let be up to 12, each device's own way, and stopped there)
    static bool closing;
    closing = fabs(off) > (closing ? 0.0015 : 0.008);
    float k = !closing ? 1 : 1 - copysignf(fmaxf(0.005f, fminf(0.06f, fabsf((float)off) * 0.5f)), (float)off);
    k = roundf(k * 200) / 200;          // (in half-percent steps: each change resets the speed's resampling)
    if (k != sync_k) {
        sync_k = k;
        audio_song_speed(G.song_speed * k);
    }
}

void game_coop_sp_in(int kind, float amount)
{
#ifndef __vita__
    if (getenv("GHV_MPLOG"))
        plat_log("co-op: their Star Power %s %.3f at %.2f", kind ? "on" : "gained", amount, G.t);
#endif
    if (coop_in.n < 16) {
        coop_in.kind[coop_in.n] = kind;
        coop_in.amt[coop_in.n++] = amount;
    }
}

bool game_coop_sp_out(int * kind, float * amount)
{
    if (!coop_out.n)
        return false;
    *kind = coop_out.kind[0];
    *amount = coop_out.amt[0];
    coop_out.n--;
    memmove(coop_out.kind, coop_out.kind + 1, sizeof(int) * (size_t)coop_out.n);
    memmove(coop_out.amt, coop_out.amt + 1, sizeof(float) * (size_t)coop_out.n);
    return true;
}

static void coop_send(int kind, float amount)
{
    if (coop_out.n < 16) {
        coop_out.kind[coop_out.n] = kind;
        coop_out.amt[coop_out.n++] = amount;
    }
}

// the band's score in co-op: each player's own word for theirs (a singer has no highway but still has one)
long game_band_score(void)
{
    long total = (long)G.score;
    bool counted = false;
    if (duo.on && duo.mode == 2 && !net.on) {
        for (int w = 1; w < duo.players; w++) {
            total += (long)duo_state(w)->score;
            counted = true;
        }
    } else if ((net.on || (versus.on && versus.mode == 2)) && rem_n > 0) {
        for (int r = 0; r < rem_n; r++)
            if (rem[r].on) {
                total += rem[r].score;
                counted = true;
            }
    }
    if (!counted && versus.on && versus.mode == 2)
        total += versus.score;
    return total;
}

// co-op's meter: the band's, the players' between them
static float band_rock(void)
{
    if (versus.on && versus.mode == 2) {
        // the band: this one and each other device's player by their own device's word
        float sum = G.rock;
        int k = 1;
        for (int r = 0; r < rem_n; r++)
            if (rem[r].on) {
                sum += rem[r].failed ? 0 : rem[r].rock;
                k++;
            }
        if (k > 1)
            return sum / k;
        return (G.rock + (versus.failed ? 0 : versus.rock)) / 2;    // (before their state's come)
    }
    if (duo.on && duo.mode == 2) {
        float sum = G.rock;
        for (int w = 1; w < duo.players; w++)
            sum += duo_state(w)->failed ? 0 : duo_state(w)->rock;
        return sum / duo.players;
    }
    return G.rock;
}

void game_live(int * score, int * streak, int * mult, float * rock, int * pct, bool * sp)
{
    *score = (int)G.score;
    *streak = G.streak;
    int m = 1 + G.streak / 10;
    *mult = (m > 4 ? 4 : m) * (G.sp_active ? 2 : 1);
    *rock = G.rock;
    int judged = G.hits + G.misses;
    *pct = judged ? G.hits * 100 / judged : 100;
    *sp = G.sp_active;
}

double game_time(void)
{
    return G.t;
}

float game_song_speed(void)
{
    return G.song_speed > 0 ? G.song_speed : 1;
}

static void activate_sp(void);
static void coop_save(void);

// the second player on this device: their part and difficulty, after game_start (the first's). A copy of the first's
// state with their own notes in it, never drawn but for their highway and score
// the second (or third, or fourth) local player's own part: a fretted one, the drums, or the mic (a band's singer
// sings in co-op as anyone else; one mic, so only one of them)
static bool duo_add_player(int who, int part, int diff)
{
    static Part vox_part;
    if (who < 1 || who >= DUO_MAX || !G.part || !G.chart || G.replaying || practice.on)
        return false;
    if (part == PART_VOCALS) {
        bool used = G.vocal;
        for (int w = 1; w < duo.players; w++)
            used = used || duo_state(w)->vocal;
        if (used)
            return false;
    }
    const int arc_l = arc_together && G.arcade ? (part == 1 ? 5 : 4) : 0;      // (Arcade together: the "part" says how many lanes)
    if (arc_l)
        part = arcade_from(G.chart, diff);
    const Part * p = part == PART_VOCALS ? NULL : chart_part(G.chart, part, diff);
    if (part != PART_VOCALS && (!p || !p->note_count))
        return false;
    memcpy(&G_extra[who - 1], &G, sizeof(G));
    mods_x[who - 1] = (GameMods){1, 1, 1, 1, 1, 0, false, 0, 1, 1, 1};
    memset(&pedals_x[who - 1], 0, sizeof(pedals_x[0]));
    duo_swap(who);
    G.second = true;
    G.player_index = who;
    G.keys_was = 0;
    G.part = p;
    G.part_id = part;
    G.diff = diff;
    G.lanes = LANES;
    G.drums = false;
    G.drum_notes = NULL;
    G.roll = NULL;
    G.roll_mate = NULL;
    G.roll_count = G.gap_count = 0;
    G.arcade = G.arc_solo = false;
    G.arc_notes = NULL;
    G.arc_src = G.arc_lead = NULL;
    G.arc_sp = NULL;
    G.vocal = G.sing = part == PART_VOCALS;
    G.crowd_voice = -1;
    if (part == PART_VOCALS) {
        if (!G.song || !vox_load(G.song->folder)) {
            duo_swap(who);
            return false;
        }
        vox_part.part = part;
        vox_part.diff = diff;
        G.part = &vox_part;
        G.beat_best = G.song->best[part][diff].score;
        if (!part_tables(part)) {
            duo_swap(who);
            return false;
        }
        G.my_stem = G.song->stem_count > 1 ? G.song->part_stem[PART_VOCALS] : -1;
        G.drum_stem_count = 0;
        G.vox_stem = G.song->stem_count > 1 ? G.song->part_stem[PART_VOCALS] : -1;
        for (int i = 0; G.vox_stem < 0 && G.song->stem_count > 1 && i < G.song->stem_count; i++)
            if (!strncasecmp(G.song->stems[i], "vocals", 6))
                G.vox_stem = i;
        G.base_score += vox_base_score();
        G.last_note_end = fmax(G.last_note_end, vox_end());
        // the mic is this slot's: started here when the first player wasn't singing (its own part's is)
        vox_start(diff, G.autoplay);
        G.vox_run = 0;
        if (G.t > 0)
            vox_seek(G.t);
        reset_judging();
        duo_swap(who);
        plat_log("duo: player %d sings", who + 1);
        return true;
    }
    if (arc_l) {
        if (!arcade_build(diff, arc_l == 4)) {
            duo_swap(who);
            return false;
        }
        G.lanes = arc_l;
    } else if (part == PART_DRUMS)
        split_drums();
    else
        find_tremolos();
    G.beat_best = G.song ? G.song->best[part][diff].score : 0;
    if (!part_tables(part)) {
        duo_swap(who);
        return false;
    }
    G.my_stem = !arc_l && G.song && G.song->stem_count > 1 ? G.song->part_stem[part] : -1;
    G.drum_stem_count = 0;
    for (int i = 0; G.drums && G.song && i < G.song->stem_count; i++)
        if (!strncmp(G.song->stems[i], "drums", 5))
            G.drum_stems[G.drum_stem_count++] = i;
    if (G.song && G.drum_stem_count == G.song->stem_count)
        G.drum_stem_count = 0;
    reset_judging();
    duo_swap(who);
    return true;
}

bool game_duo_start(int part, int diff, int mode)
{
    game_duo_stop();
    if (!duo_add_player(1, part, diff))
        return false;
    duo.on = true;
    duo.players = 2;
    duo.mode = mode == 2 ? 2 : mode == 1 ? 1 : 0;
    memset(duo.was, 0, sizeof(duo.was));
    memset(duo.pressed, 0, sizeof(duo.pressed));
    memset(duo.sp_seen, 0, sizeof(duo.sp_seen));
    memset(duo.on_seen, 0, sizeof(duo.on_seen));
    plat_log("duo: player 2 on %s %s, %s", part_name(part), diff_name(diff), duo.mode == 2 ? "co-op" : duo.mode == 1 ? "battle" : "versus");
    if (duo.mode == 1) {
        // each player's battle: no computer rival (net: the rival's another player), Star Power phrases earn attacks
        memset(&battle, 0, sizeof(battle));
        memset(battle_extra, 0, sizeof(battle_extra));
        battle.on = battle.net = true;
        battle.broken_lane = -1;
        battle.base_speed = (float)G.speed;
        battle.theirs_ready = 8;
        battle.rock = 0.5f;
        for (int k = 0; k < 3; k++)
            battle_extra[k] = battle;
        snprintf(battle.name, sizeof(battle.name), "Player 2");
        snprintf(battle_extra[0].name, sizeof(battle_extra[0].name), "Player 1");
    }
    return true;
}

bool game_duo_add(int part, int diff)
{
    if (!duo.on || duo.players >= DUO_MAX)
        return false;
    if (!duo_add_player(duo.players, part, diff))
        return false;
    int w = duo.players++;
    plat_log("duo: player %d on %s %s", w + 1, part_name(part), diff_name(diff));
    return true;
}

bool game_duo_on(void)
{
    return duo.on && !net.on;           // (players on this device: the other device's isn't one)
}

static void activate_sp(void);

// another device's player (r: 0 the first, "them" of two players), their highway here beside this one's, on their part
// and difficulty (game_start's done for this one). Not with a battle (its attacks change what each one plays), nor
// when they or this one sing (no highway: they still count in co-op's band meter, by their device's word)
int game_net_join(int r, const char * name, int part, int diff, int mode)
{
    if (r < 0 || r >= DUO_MAX)
        return 0;
    if (r == 0) {
        net.on = false;
        memset(rem, 0, sizeof(rem));
        rem_n = 0;
        for (int w = 0; w < DUO_MAX; w++)
            nin[w].on = false, nin[w].n = 0;
    }
    rem[r].on = true;
    rem[r].slot = 0;
    rem[r].rock = 0.5f;
    snprintf(rem[r].name, sizeof(rem[r].name), "%s", name && name[0] ? name : "Player");
    rem_n = r + 1 > rem_n ? r + 1 : rem_n;
    bool first = !duo.on;
    // (game_duo_start stops what was on first: its net and rem with it - kept round it)
    __typeof__(rem) keep_rem;
    memcpy(keep_rem, rem, sizeof(rem));
    int keep_n = rem_n;
    bool made = versus.on && mode != 1 && part != PART_VOCALS && !G.vocal &&
                (first ? game_duo_start(part, diff, mode) : game_duo_add(part, diff));
    memcpy(rem, keep_rem, sizeof(rem));
    rem_n = keep_n;
    if (!made) {
        if (versus.on && mode == 2 && (part == PART_VOCALS || G.vocal)) {
            // a singer's screen has no highway, but the band's other players still count here (their scores and
            // meters, the band's total): their state comes as anyone's
            net.on = true;
            plat_log("net: %s in the band by their device's word (part %d %d)", rem[r].name, part, diff);
            return 0;
        }
        plat_log("net: no highway of %s's here (part %d %d, mode %d, %s)", rem[r].name, part, diff, mode,
                 !versus.on ? "not together" : mode == 1 ? "a battle" : "no room for one");
        return 0;
    }
    int w = duo.players - 1;
    rem[r].slot = w;
    NetIn * ni = &nin[w];
    ni->on = true;
    ni->head = ni->n = 0;
    ni->lag = 0.05;
    ni->done_t = ni->now_was = -1e9;
    ni->seq = 0;
    ni->lost = 0;
    if (!net.on) {
        net.out_n = 0;
        memset(&net.sent, 0, sizeof(net.sent));
        net.sent.t = 1e9;               // (the first goes whatever it is)
        net.dw = 0;
    }
    net.on = true;
    __typeof__(G) * t = duo_state(w);
    t->autoplay = false;
    // their part's sound is theirs to mute with their misses, unless it's the same as this one's
    if (t->my_stem == G.my_stem)
        t->my_stem = -1;
    if (G.drums || G.drum_stem_count)
        t->drum_stem_count = 0;
    plat_log("net: %s's highway beside this one's (%s %s, player %d here)", rem[r].name, part_name(part), diff_name(diff), w + 1);
    return w;
}

bool game_net_highway(int part, int diff, int mode)
{
    return game_net_join(0, versus.name, part, diff, mode) > 0;
}

// what another device's player's own device says of them (their live score, meter, out or failed)
void game_net_state(int r, long score, int streak, float rock, int pct, bool done, bool failed, bool out)
{
    if (r < 0 || r >= DUO_MAX || !rem[r].on)
        return;
    rem[r].score = score;
    rem[r].streak = streak;
    rem[r].rock = rock;
    rem[r].pct = pct;
    rem[r].done = done;
    rem[r].failed = failed;
    rem[r].out = out;
}

bool game_net_on(void)
{
    return net.on;
}

void game_net_fast(bool on)
{
    net.fast = on;
}

void game_net_frame_in_from(int r, const RFrame * f)
{
    if (r < 0 || r >= DUO_MAX || !rem[r].slot)
        return;
    NetIn * ni = &nin[rem[r].slot];
    if (!ni->on || ni->n >= NET_Q || f->t <= ni->done_t)
        return;                         // (played already: a copy, or the safe way's late one)
    // in their order, each once: a frame can come twice (every frame quickly, and all of them again the safe way) and the
    // quick way's can pass the safe way's
    int at = ni->n;
    while (at > 0) {
        const RFrame * p = &ni->q[(ni->head + at - 1) % NET_Q];
        if (p->t == f->t)
            return;
        if (p->t < f->t)
            break;
        at--;
    }
    for (int i = ni->n; i > at; i--)
        ni->q[(ni->head + i) % NET_Q] = ni->q[(ni->head + i - 1) % NET_Q];
    ni->q[(ni->head + at) % NET_Q] = *f;
    ni->n++;
    const double late = G.t - f->t;
    ni->lag += (late - ni->lag) * 0.05;
}

void game_net_frame_in(const RFrame * f)
{
    game_net_frame_in_from(0, f);
}

bool game_net_frame_out(RFrame * f)
{
    if (!net.out_n)
        return false;
    *f = net.out[0];
    memmove(net.out, net.out + 1, sizeof(RFrame) * (size_t)--net.out_n);
    return true;
}

static int game_tick(const Pad * pad, uint32_t pressed, const RFrame * rf);

// whose highway player slot w is (-1 none: a player of this device)
static int rem_at(int w)
{
    for (int r = 0; r < rem_n; r++)
        if (rem[r].on && rem[r].slot == w && w > 0)
            return r;
    return -1;
}

// now playing one on this device, not another device's highway (their meter and failing are their device's)
static bool slot_mine(void)
{
    return rem_at(G.player_index) < 0;
}

// their frames up to a moment behind this one's song time, through their judging (in their player slot's state)
static bool duo_battle_on(void)
{
    return duo.on && duo.mode == 1 && !net.on;
}

// what each threw this frame lands on the next one along (two: each other), and each one's rival meter is that one's
// rock: theirs emptied, this one's won
static void duo_battle_pass(void)
{
    int n = duo.players;
    for (int w = 0; w < n; w++) {
        __typeof__(battle) * b = w ? &battle_extra[w - 1] : &battle;
        int to = (w + 1) % n;
        __typeof__(battle) * tb = to ? &battle_extra[to - 1] : &battle;
        for (int k = 0; k < b->out_n; k++)
            if (tb->theirs_n < 3) {
                tb->theirs[tb->theirs_n++] = b->out[k];
                plat_log("battle: player %d throws %s at player %d", w + 1, atk_names[b->out[k] % ATK_COUNT], to + 1);
            }
        b->out_n = 0;
        __typeof__(G) * og = to ? &G_extra[to - 1] : &G;
        b->rock = og->rock;
        b->score = og->score;
        b->streak = og->streak;
    }
}

static double draw_now(void);
static void net_tick(int w)
{
    NetIn * ni = &nin[w];
    int r = rem_at(w);
    const double now = G.t;             // (this one's song)
    const bool out = r == 0 ? versus.out : r > 0 && rem[r].out;
    duo_swap(w);
    G.out = out;                        // (out or saved as their device has it)
    static const Pad none;
    for (int steps = 0; ni->n && steps < 240; steps++) {
        RFrame f = ni->q[ni->head];
        if (f.t > now)
            break;                      // (their song's a little ahead of this one's: when it gets there)
        if (f.seq && ni->seq && f.seq != ni->seq % 255 + 1) {
            // one before it hasn't come: it's in the next message, or the safe way has it. (They were played round it, and what was missing dropped when it
            // came: a note they'd hit showed as missed.) Not waited for longer than anybody'd notice
            if (now - f.t < 0.3)
                break;
            ni->lost++;
        } else if (!f.seq && now - f.t < 0.07)
            break;                      // (an older build's, not numbered: a moment for the ones on the safe way)
        ni->head = (ni->head + 1) % NET_Q;
        ni->n--;
        ni->done_t = f.t;
        ni->seq = f.seq;
        // their Star Power as it is there (in co-op the bar's one between the players, and any sets it off)
        G.sp = f.level;
        if ((f.flags & RF_SPON) && !G.sp_active) {
            G.sp = fmaxf(G.sp, 0.5f);
            activate_sp();
        }
        f.flags &= ~(RF_SP | RF_SPON);
        f.level = 0;
        f.seq = 0;
        game_tick(&none, 0, &f);
    }
    // what shows of their playing - the flames, the flash of a miss - goes by the last of theirs, and on from it till the next comes; the highway by this one's song
    const bool begun = ni->now_was > -1e8 && fabs(now - ni->now_was) < 1;
    ni->show_t = fmin(now, fmax(ni->done_t, begun ? fmin(ni->show_t + (now - ni->now_was), ni->done_t + 0.12) : now - 0.1));
    if (ni->done_t < -1e8)
        ni->show_t = now;               // (nothing of theirs yet)
    ni->now_was = now;
    G.t = ni->show_t;
    G.ahead = now - G.t;
    G.known = fmax(ni->done_t, now - 0.5);          // (nothing for half a second: the notes go on by)
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    {
        // tests (GHV_MPLOG): this device's song time against the machine's wall clock, to compare copies' sync
        static double wall_told;
        if (getenv("GHV_MPLOG") && w == 1 && G.t - wall_told > 5) {
            wall_told = G.t;
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            duo_swap(w);
            double mine = G.t;
            duo_swap(w);
            plat_log("sync: wall %.4f song %.4f", ts.tv_sec + ts.tv_nsec / 1e9, mine);
        }
    }
#endif
#ifndef __vita__
    if (getenv("GHV_NETLOG")) {         // tests: each frame, this one's song and where their highway is; what's known of theirs, their hits and misses here
        duo_swap(w);
        const double mine = G.t;
        duo_swap(w);
        fprintf(stderr, "netlog %.4f %.4f %.4f %.4f %d %d\n", plat_now_us() / 1e6, mine, draw_now() - cfg.video_ms / 1000.0, ni->done_t, G.hits, G.misses);
    }
#endif
    static double told_t[DUO_MAX];
    if (G.t - told_t[w] > 10 || G.t < told_t[w]) {
        told_t[w] = G.t;
        plat_log("net: theirs come %.0f ms late, %d waiting, %d lost, score here %ld, theirs %ld (player %d)", ni->lag * 1000, ni->n, ni->lost, (long)G.score,
                 r == 0 ? versus.score : r > 0 ? rem[r].score : 0, w + 1);
    }
    duo_swap(w);
}

void game_duo_autoplay(bool on)
{
    if (duo.on)
        for (int w = 1; w < duo.players; w++)
            duo_state(w)->autoplay = on;
}

void game_duo_pad(const Pad * pad)
{
    game_duo_set_pad(1, pad);
}

void game_duo_set_pad(int who, const Pad * pad)
{
    if (!duo.on || who < 1 || who >= duo.players)
        return;
#ifndef __vita__
    if (getenv("GHV_DUOLOG") && (pad->key_frets || pad->key_strum || pad->buttons))
        fprintf(stderr, "duo pad %d t%.3f frets %02x strum %02x buttons %x guitar %d\n",
                who + 1, G.t, pad->key_frets, pad->key_strum, pad->buttons, pad->guitar);
#endif
    duo.pad[who - 1] = *pad;
    duo.pressed[who - 1] = pad->buttons & ~duo.was[who - 1];
    duo.was[who - 1] = pad->buttons;
}

// co-op on one device: one Star Power bar (what either gains, both have; either sets it off for both)
static void duo_share(void)
{
    if (!duo.on || duo.mode != 2 || net.on)
        return;
    for (int w = 0; w < duo.players; w++) {
        __typeof__(G) * s = duo_state(w);
        float gain = s->sp - duo.sp_seen[w];
        if (gain > 0.001f)
            for (int k = 0; k < duo.players; k++)
                if (k != w)
                    duo_state(k)->sp = fminf(1, duo_state(k)->sp + gain);
        bool just_on = s->sp_active && !duo.on_seen[w];
        if (just_on) {
            // Star Power set off by one still in: everybody out is saved
            for (int k = 0; k < duo.players; k++)
                if (k != w && duo_state(k)->out) {
                    duo_swap(k);
                    coop_save();
                    duo_swap(k);
                }
            bool any = false;
            for (int k = 0; k < duo.players; k++)
                if (duo_state(k)->sp_active)
                    any = true;
            if (!any) {
                // the show is the first player's: put the shared bar on them and light it
                G.sp = fmaxf(G.sp, 0.5f);
                activate_sp();
            }
        }
    }
    for (int w = 0; w < duo.players; w++) {
        duo.sp_seen[w] = duo_state(w)->sp;
        duo.on_seen[w] = duo_state(w)->sp_active;
    }
}

Result game_duo_result(void)
{
    Result r;
    memset(&r, 0, sizeof(r));
    if (!duo.on)
        return r;
    duo_swap(1);
    r = game_result();
    duo_swap(1);
    return r;
}

Result game_result(void)
{
    Result r;
    memset(&r, 0, sizeof(r));
    ghost_finish(G.failed);
    if (G.sing && !G.vocal) {
        r.vox_points = (int)G.vox_points;
        r.vox_good = G.vox_good;
        r.vox_graded = G.vox_graded;
    }
    if (battle.on) {
        if (!battle.result)
            battle.result = (long)G.score >= battle.score ? 1 : 2;
        r.battle = battle.result;
        r.rival_score = (int)battle.score;
        r.attacks_thrown = battle.thrown;
        r.attacks_taken = battle.taken;
        r.rival_pct = battle.played ? battle.hits * 100 / battle.played : 0;
        r.rival_level = battle.level;
        snprintf(r.rival_name, sizeof(r.rival_name), "%s", battle.name);
    }
    if (versus.on) {
        // (a battle's knockout decides it: one out of the song lost; to the end, the scores do, a tie a draw)
        bool knockout = versus.mode == 1 && battle.result && (G.failed || battle.rock <= 0);
        r.knockout = knockout;
        r.versus = versus.mode == 2 ? 4 : knockout ? battle.result
                   : (long)G.score > versus.score ? 1 : (long)G.score < versus.score ? 2 : 3;
        r.rival_score = (int)versus.score;
        r.rival_pct = versus.pct;
        snprintf(r.rival_name, sizeof(r.rival_name), "%.23s", versus.name);
    }
    r.part = G.part_id;
    r.diff = G.diff;
    r.score = (int)G.score;
    r.stars = stars_for(G.score);
    r.notes_hit = G.hits;
    r.notes_total = G.vocal ? vox_phrases() : G.part ? G.part->note_count : 0;
    r.best_streak = G.best_streak;
    r.overhits = G.overhits;
    r.misses = G.misses;
    r.worth = G.base_score > 0 ? (float)(G.score / G.base_score) : 0;
    r.perfects = G.perfects;
    r.greats = G.greats;
    r.goods = G.goods;
    if (!G.vocal && r.notes_total > 0) {
        double pts = G.perfects + 0.7 * G.greats + 0.4 * G.goods;
        r.accuracy_x10 = (int)(pts * 1000 / r.notes_total + 0.5);
        int a = r.accuracy_x10;
        const char * rk = G.failed ? "F" : a >= 980 && G.hits == r.notes_total ? "S+" : a >= 950 ? "S" : a >= 900 ? "A" :
                          a >= 800 ? "B" : a >= 700 ? "C" : "D";
        snprintf(r.rank, sizeof(r.rank), "%s", rk);
    }
    // the pad that let you down
    if (G.drums) {
        static const char * names[6] = {"Red pad", "Yellow pad", "Blue pad", "Orange pad", "Green pad", "Kick"};
        int hit[6] = {0}, all[6] = {0}, worst = 101;
        for (int i = 0; i < G.part->note_count; i++)
            for (int l = 0; l < 6; l++)
                if (G.part->notes[i].frets & (1 << l)) {
                    all[l]++;
                    hit[l] += G.state[i] == HIT;
                }
        for (int l = 0; l < 6; l++) {
            int pct = all[l] >= 10 ? hit[l] * 100 / all[l] : 101, art = l == LANE_OPEN ? 5 : G.lanes == 4 ? (l == 3 ? 4 : l) : l;
            if (pct < worst) {
                worst = pct;
                r.weak_pad = names[art];
            }
        }
        r.weak_pct = worst;
    }
    r.played_s = G.t > 0 ? (int)G.t : 0;
    if (G.off_n >= 20) {
        double mean = G.off_sum / G.off_n, var = G.off_sq / G.off_n - mean * mean;
        r.timed = true;
        r.off_ms = (int)floor(mean * 1000 + 0.5);
        r.spread_ms = (int)(sqrt(var > 0 ? var : 0) * 1000 + 0.5);
    }
    r.early = G.early;
    r.on_time = G.on_time;
    r.late = G.late;
    r.sp_hit = G.sp_hit;
    r.sp_total = G.part ? G.part->sp_count : 0;
    r.failed = G.failed;
    r.fc = !G.failed && r.notes_total > 0 && G.best_streak == r.notes_total;     // no miss and no overhit
    memset(r.strip, 255, sizeof(r.strip));
    const Part * p = G.part;
    if (!p || G.vocal || p->note_count < 2 || !G.state)
        return r;
    // where the notes went, start to end (notes the song never reached aren't counted)
    int got[RESULT_STRIP] = {0}, all[RESULT_STRIP] = {0};
    double first = p->notes[0].time, span = p->notes[p->note_count - 1].time - first;
    for (int i = 0; span > 0 && i < p->note_count; i++) {
        if (G.state[i] == PENDING)
            continue;
        int b = (int)((p->notes[i].time - first) / span * (RESULT_STRIP - 1));
        all[b]++;
        got[b] += G.state[i] == HIT;
    }
    for (int b = 0; b < RESULT_STRIP; b++)
        if (all[b])
            r.strip[b] = (uint8_t)(got[b] * 100 / all[b]);
    // and the song's own sections: a tool's "ugc_section_20" says nothing, so those don't count
    const Chart * c = G.chart;
    r.worst_pct = 101;
    for (int k = 0, i = 0; k < c->section_count; k++) {
        double end = k + 1 < c->section_count ? c->sections[k + 1].time : 1e15;
        int n = 0, hit = 0;
        for (; i < p->note_count && p->notes[i].time < end; i++)
            if (G.state[i] != PENDING && p->notes[i].time >= c->sections[k].time) {
                n++;
                hit += G.state[i] == HIT;
            }
        if (n >= 8 && strncasecmp(c->sections[k].name, "ugc", 3) && hit * 100 / n < r.worst_pct) {
            r.worst_pct = hit * 100 / n;
            snprintf(r.worst, sizeof(r.worst), "%s", c->sections[k].name);
        }
    }
    return r;
}

// --------------------------------------------------------------------------------------------------------- judging

static void set_crowd(void)
{
    int mood = G.rock > 0.66f ? SND_CROWD_GOOD : G.rock < 0.33f ? SND_CROWD_BAD : SND_CROWD_NEUTRAL;
    if (mood == G.crowd_mood)
        return;
    G.crowd_mood = mood;
    if (G.crowd_voice >= 0)
        sound_stop(G.crowd_voice);
    G.crowd_voice = sound_play(res.snd[mood], cfg.crowd_vol * 0.04f, true);
}

// Flash's numbers for a difficulty (its levels d c b a are Easy to Expert)
static void gf_setup(void)
{
    static const float Ys[4] = {1.666667f, 1.666667f, 1.9583f, 2.25f}, Zs[4] = {0.36f, 0.36f, 0.26f, 0.2f};
    int d = G.diff < 0 ? 0 : G.diff > 3 ? 3 : G.diff;
    GF.diff = d;
    GF.Y = Ys[d];
    GF.Z = Zs[d];
    float speed = GF.Z, y = 0;
    for (int n = 0; n < GF_YN; n++) {
        speed += GF.Z;
        y += speed;
        float j = floorf(y * 10) / 10;  // its fixFlash: y kept to 0.05
        y = y - j > 0.05f ? j + 0.05f : j;
        GF.y[n] = y;
    }
    GF.y_hit = GF.y[(int)lrintf(GF.Y * 24)];
    for (int l = 0; l < 6; l++)
        GF.armed[l] = false;
    GF.sp_rate = 0;
    GF.last_t = G.t;
}

static int getenv_gfengine(void)
{
#ifdef __vita__
    return 0;
#else
    static int v = -1;
    if (v < 0)
        v = getenv("GHV_GFENGINE") != NULL;
    return v;
#endif
}

// the Press engine (Options > Engine; Arcade always): every note its own press, as Flash and Stage Tour's Arcade play -
// no frets held carrying a note, no lifts playing one, a button down on the other hand never stopping a note, a
// chord's notes landing a moment apart, every stray press an error; the game's own windows, score, Star Power, meter
static bool press_engine(void)
{
    return G.arcade || (cfg.engine == 1 && !G.drums && !G.vocal && !cfg.strum);
}

static void gf_flags(void)
{
    bool frets = !G.drums && !G.vocal;
    // (Guitar Flash's own rules, its 24 fps zone and all, retired from the options: the Press engine plays like it
    // without copying it. GHV_GFENGINE keeps the old one for tests)
    GF.on = cfg.engine == 1 && frets && !battle.on && getenv_gfengine();
    GF.step = cfg.note_steps && !G.vocal;
}

// ticks since a note at time nt came on screen, at time t: on its clock (24ths, rounded) or smooth
static double gf_ticks(double nt, double t, bool step)
{
    double start = nt - GF.Y;
    if (step)
        return floor((floor(t * 24 + 0.5) / 24 - start) * 24 + 0.5);
    return (t - start) * 24;
}

static float gf_y(double n)
{
    if (n < 0)
        return -1;
    int i = (int)n;
    if (i >= GF_YN - 1)
        return GF.y[GF_YN - 1];
    return GF.y[i] + (GF.y[i + 1] - GF.y[i]) * (float)(n - i);
}

// where on the highway something due at time `when` is drawn now. With 24 fps notes the highway moves on Guitar
// Flash's clock, in 24ths of a second, whatever the frame rate
// the audio offset as the song's clock uses it: the player's, and the device's own latency when that's applied
int game_audio_offset_ms(void)
{
    int hw = cfg.hw_latency ? plat_audio_latency_ms(NULL) : 0;
    return cfg.offset_ms + (hw > 0 ? hw : 0);
}

static double draw_now(void)
{
    // (the video offset: a screen that shows each frame late has the highway drawn that much ahead of the judging)
    double t = G.t + G.ahead + cfg.video_ms / 1000.0;
    return GF.step ? floor(t * 24 + 0.5) / 24 : t;
}

static float time_z(double when)
{
    return (float)((when - draw_now()) * G.speed);
}

// where a note is. Another device's player's that has got to their line before the word of what they did with it: on its button till that's here, a few
// hundredths of a second, and on down from there if they missed it
static float note_z(double when)
{
    const float z = time_z(when);
    if (G.ahead <= 0 || z >= 0)
        return z;
    const float k = (float)((when - G.known) * G.speed);
    return k > 0 ? 0 : fmaxf(z, k);
}

// Options > SCREEN > Show hit windows: the notes that can be played right now, as a band on the highway, with the
// milliseconds at the side. It's placed by the notes' own clock (draw_now, so the video offset is in it): on a slow
// screen the band sits where the hittable notes actually are, not on the line the gems happen to cross
static void draw_hit_window(void)
{
    if (!cfg.hit_windows || G.vocal)
        return;
    float z0 = time_z(G.t - WINDOW), z1 = time_z(G.t + WIN_EARLY), zc = time_z(G.t);
    const Sprite * bar = atlas_get(res.game, "bar_med");
    const uint32_t fill = RGBA(80, 190, 255, 40), edge = RGBA(120, 215, 255, 190);
    flat(-HALF_W + 0.05f, HALF_W - 0.05f, z0, z1, 0.004f, bar, 0, 1, fill, fill);
    flat(-HALF_W + 0.05f, HALF_W - 0.05f, z1 - 0.012f, z1 + 0.012f, 0.006f, bar, 0, 1, edge, edge);
    flat(-HALF_W + 0.05f, HALF_W - 0.05f, z0 - 0.012f, z0 + 0.012f, 0.006f, bar, 0, 1, edge, edge);
    flat(-HALF_W + 0.05f, HALF_W - 0.05f, zc - 0.008f, zc + 0.008f, 0.007f, bar, 0, 1,
         RGBA(255, 255, 255, 220), RGBA(255, 255, 255, 220));
    char s[64];
    snprintf(s, sizeof(s), "%d early / %d late ms", (int)(WIN_EARLY * 1000), (int)(WINDOW * 1000));
    float x, y;
    project(HALF_W + 0.25f, 0, zc, &x, &y);
    font_draw_shadow(res.ui, s, x + 6, y - 8, 16, RGBA(150, 215, 255, 220), ALIGN_LEFT);
}

static bool coop_on(void)
{
    return (versus.on && versus.mode == 2) || (duo.on && duo.mode == 2);
}

// a player who can be put out of a song (not the bot, not practice, not No Fail)
static bool can_fail(void)
{
    return !cfg.nofail && !G.autoplay && !practice.on;
}

// co-op: this player's meter has emptied. They're out, not the band: their highway goes dark and nothing they play
// counts, and the band's meter has a hole in it where theirs was, till someone else's Star Power saves them
static void coop_drop_out(void)
{
    if (G.out)
        return;
    G.out = true;
    G.out_t = G.t;
    G.streak = 0;
    set_my_stem(0);
    G.miss_flash = 1;
    popup_always("YOU'RE OUT! STAR POWER SAVES YOU");
    sound_play(res.snd[SND_BOO1 + rand() % 3], cfg.crowd_vol * 0.06f, false);
    plat_log("co-op: player %d is out at %.1f s", G.player_index + 1, G.t);
}

// co-op: back in, on another player's Star Power (the state in G)
static void coop_save(void)
{
    if (!G.out || G.failed)
        return;
    G.out = false;
    G.saved++;
    G.rock = 0.45f;
    popup_always("SAVED!");
    sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.08f, false);
    plat_log("co-op: player %d saved at %.1f s", G.player_index + 1, G.t);
}

// co-op: the band fails together, when the band's meter (the players' between them, an out one's at nothing) has
// emptied, or the band failed on another player's frame or device. Each frame: an out player plays nothing that
// would bring it here
static void coop_check(void)
{
    if (!coop_on() || G.failed || !can_fail() || !slot_mine())
        return;
    bool band_out = false, any_rem = false;
    for (int r = 0; r < rem_n; r++)
        if (rem[r].on) {
            any_rem = true;
            band_out |= rem[r].failed;
        }
    if (!any_rem)
        band_out = versus.on && versus.failed;
    if (duo.on)
        for (int w = 0; w < duo.players; w++)
            if (w != G.player_index && duo_state(w)->failed)
                band_out = true;
    if (band_out || band_rock() <= 0.01f) {
        G.failed = true;
        plat_log("co-op: the band's out%s", band_out ? " (failed with the others)" : "");
    }
}

static void rock_change(float d)
{
    if (G.out)
        return;                         // out of a co-op: nothing counts till they're saved
    if (d < 0 && cfg.hard_rock)
        d *= 2;                         // Hard Rock: the crowd turns twice as fast
    d *= d < 0 ? gmods.rock_loss_k : gmods.rock_gain_k;     // (the Tour's pedals)
    if (d < 0 && gmods.rock_loss_k < 0.95f)
        pedal_lit(PD_COMPRESSOR, 0);
    G.rock += d;
    if (G.rock > 1)
        G.rock = 1;
    if (coop_on() && !slot_mine()) {
        G.rock = G.rock < 0 ? 0 : G.rock;
        return;                         // (the other device's: out or failed as theirs says)
    }
    if (coop_on()) {
        // co-op: one meter for the band, the players' between them. One whose own empties is out (coop_drop_out)
        // and can be saved; the band fails when its meter does (coop_check)
        if (G.rock <= 0) {
            G.rock = 0;
            if (can_fail())
                coop_drop_out();
        }
        coop_check();
        set_crowd();
        return;
    }
    if (G.rock <= 0) {
        G.rock = 0;
        // (two on one device racing: nobody fails, as Guitar Hero's face-off)
        if ((!cfg.nofail || battle.on) && !G.autoplay && !practice.on && !(duo.on && duo.mode == 0)) {
            G.failed = true;
            if (battle.on)
                battle.result = 2;
        }
    }
    set_crowd();
}

// Customs often leave the backing near silent and put the band in the part's stem: past the first seconds, a stem with
// nearly everything in it stays up and unbent. Only the player's part is ever muted, so a guitar solo isn't caught
static bool stem_is_the_song(void)
{
    int mine[MAX_STEMS + 1], n = 0;
    if (G.my_stem >= 0)
        mine[n++] = G.my_stem;
    for (int i = 0; i < G.drum_stem_count; i++)
        mine[n++] = G.drum_stems[i];
    return n && G.t > 3 && audio_stems_share(mine, n) > 0.85f;
}

static void set_my_stem(float volume)
{
    if (volume < 1 && stem_is_the_song())
        volume = 1;
    if (G.my_stem >= 0)
        audio_stem_volume(G.my_stem, volume);
    for (int i = 0; i < G.drum_stem_count; i++)
        audio_stem_volume(G.drum_stems[i], volume);
}

static void break_streak(void)
{
    board_broke();
    G.streak = 0;
    set_my_stem(0);
}

static void mark_judged(uint8_t frets)
{
    for (int l = 0; l < 6; l++)
        if (frets & (1 << l))
            G.judged_t[l] = G.t;
}

static void miss_note(int i)
{
    arcade_stem(i);
#ifndef __vita__
    if (G.arcade && getenv("GHV_ARCLOG"))
        fprintf(stderr, "arcmiss %d t%.3f frets %02x prev %02x dt %.3f src %d\n", i, G.part->notes[i].time / 1e6, G.part->notes[i].frets,
                i ? G.part->notes[i - 1].frets : 0, i ? (G.part->notes[i].time - G.part->notes[i - 1].time) / 1e6 : 0, G.arc_src ? G.arc_src[i] : -1);
#endif
    G.state[i] = MISSED;
    if (G.out)
        return;                         // (out of a co-op: their notes go by, nothing counts)
    G.rate_kind = 3;
    G.rate_t = G.t;
    G.perfect_run = 0;
    if (cfg.sudden_death && !G.autoplay && !practice.on && !G.vocal)
        rock_change(-2);                // Sudden Death: one note missed and the song's over
#ifndef __vita__
    {
        const Note * n = &G.part->notes[i];
        if (getenv("GHV_MISSLOG"))
            plat_log("MISS t=%.3f frets=%02x flags=%02x prev=%.3f prevf=%02x prevstate=%d held=%02x", n->time / 1e6, n->frets, n->flags,
                     i ? G.part->notes[i - 1].time / 1e6 : 0, i ? G.part->notes[i - 1].frets : 0, i ? G.state[i - 1] : -1, G.held);
    }
#endif
    mark_judged(G.part->notes[i].frets);
    for (int l = 0; l < 6; l++)
        if (G.part->notes[i].frets & (1 << l))
            G.miss_t[l] = G.t;
    G.misses++;
    break_streak();
    G.miss_flash = 1;
    G.miss_pulse = 1;
    static const float loss[4] = {0.025f, 0.03f, 0.04f, 0.05f};
    // drums have many more gems to the bar, and a tremolo a dozen to the second
    if (GF.on)
        rock_change(-2 / 60.0f);
    else
        // in Star Power the crowd's with you: a miss costs half, as in GH
        rock_change(-loss[G.diff] * (G.roll && G.roll[i] ? 0.25f : G.drums ? 0.5f : 1) * (G.sp_active ? 0.5f : 1));
    if (G.phrase[i] >= 0 && G.phrase_ok[G.phrase[i]]) {
        if (gmods.phrase_pay > 0 && G.phrase_ok[G.phrase[i]])
            rock_change(-0.05f);        // (the Talk Box's other side)
        G.sp_lost += G.phrase_ok[G.phrase[i]] ? 1 : 0;      // (a Tour goal's "every phrase": lost as it goes)
        G.phrase_ok[G.phrase[i]] = false;
    }
}

static void hit_note(int i)
{
    arcade_stem(i);
    G.last_hit_t = G.t;
    const Note * n = &G.part->notes[i];
    G.state[i] = HIT;
    if (G.out) {
        mark_judged(n->frets);
        return;
    }
    {
        // how close it was: Perfect, Great or Good (a run's gems going by on their own are on time)
        // buttons are read once a frame: a press was made half a frame, on average, before it's seen
        float off = (float)(G.t - n->time / 1e6) - 1 / 120.0f, a = fabsf(off);
        int kind = a <= RATE_PERFECT ? 0 : a <= RATE_GREAT ? 1 : 2;
        G.perfect_run = kind == 0 ? G.perfect_run + 1 : 0;
        if (kind == 0)
            G.perfects++;
        else if (kind == 1)
            G.greats++;
        else
            G.goods++;
        G.rate_kind = kind;
        G.rate_off = off;
        G.rate_t = G.t;
    }
    mark_judged(n->frets);
    G.hits++;
    G.streak++;
    if (G.streak > G.best_streak)
        G.best_streak = G.streak;
    G.hit_pulse = 1;
    set_my_stem(1);
    // a burst off each cup that was struck. A tremolo's gems that pass by themselves weren't, and a kick has no cup
    bool struck = !(G.roll && G.roll[i]);
    for (int l = 0; l < G.lanes && struck; l++) {
        if (!(n->frets & (1 << l)))
            continue;
        for (int k = 0; k < 7; k++) {
            typeof(&G.spark[0]) sp = &G.spark[G.spark_next++ % SPARKS];
            // (a fan of them, some quick and some slow, out of the cup: all alike they went up as one clump)
            float a = (rand() % 314) / 100.0f, q = 0.35f + (rand() % 100) * (rand() % 100) * 0.00011f;
            sp->x = lane_x(l) + cosf(a) * 0.12f * q;
            sp->y = 0.06f + (rand() % 100) * 0.001f;
            sp->z = ((rand() % 100) / 100.0f - 0.5f) * 0.2f;
            sp->vx = cosf(a) * 0.065f * q;
            sp->vz = ((rand() % 100) / 100.0f - 0.4f) * 0.03f;
            sp->vy = (0.05f + sinf(a) * 0.06f) * q;
            sp->life = 0.55f + (rand() % 100) * 0.0045f;
            sp->col = G.sp_active ? lane_colour[5] : lane_colour[lane_art(l)];
        }
    }
    {
        double add = 50 * frets_count(n->frets) * multiplier() * board_k();
        if (gmods.chord > 0) {
            // (on drums each gem is a note of its own: two at once)
            const bool two = frets_count(n->frets) > 1 || (i > 0 && n->time - G.part->notes[i - 1].time < 3000) ||
                             (i + 1 < G.part->note_count && G.part->notes[i + 1].time - n->time < 3000);
            const double more = add * (two ? gmods.chord : -gmods.lone);
            add += more;
            if (two)
                pedal_lit(PD_CHORUS, more);
        }
        G.score += add;
        if (!G.sp_active)
            G.score_nosp += add;            // (a Tour goal: score without Star Power)
        board_paid(add);
        if (gmods.loop > 0) {
            pedals_.last[pedals_.last_n++ % 16] = add;
            if (G.streak % 25 == 0) {
                double again = 0;
                for (int k = 1; k <= gmods.loop && k <= pedals_.last_n && k <= 16; k++)
                    again += pedals_.last[(pedals_.last_n - k) % 16];
                G.score += again;
                pedal_lit(PD_LOOPER, again);
            }
        }
        if (gmods.window_k > 1.01f) {
            // (one that only the wider window let through)
            const double off_ = fabs(G.t - n->time / 1e6);
            if (off_ > WINDOW / gmods.window_k)
                pedal_lit(PD_TUNER, 0), pedal_lit(PD_METRONOME, 0);
        }
        if (G.phrase && G.phrase[i] >= 0)
            G.sp_notes_hit++;               // (and notes hit in Star Power phrases)
    }
    if (G.beat_best && G.score > G.beat_best && !G.autoplay) {
        // past your best on this chart, mid-song
        G.beat_best = 0;
        popup("NEW HIGH SCORE!");
        G.cheer = 1;
        sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.08f, false);
    }
    rock_change(GF.on ? 1 / 60.0f : G.sp_active ? 0.036f : 0.018f);     // Star Power fills it twice as fast
    for (int l = 0; l < 6 && struck; l++)
        if (n->frets & (1 << l))
            G.flame_t[l] = G.t;
    if (G.streak > 0 && G.streak % 50 == 0) {
        char t[32];
        snprintf(t, sizeof(t), "%d NOTE STREAK!", G.streak);
        popup(t);
        G.wave_t = G.t;
        if (G.streak % 100 == 0 && G.rock >= 0.5f && G.t - G.pyro_t > 6)
            stage_big(true);    // and the jets go up along the stage (songs without World Tour's cues hardly saw them), with paper over all of it
        // a streak achievement earned right now: said now, not only at the results
        const char * id = G.streak == 100 ? "streak100" : G.streak == 500 ? "streak500" : G.streak == 1000 ? "streak1000" : NULL;
        if (id && !G.autoplay && !practice.on && !achieve_has_id(id)) {
            snprintf(G.ach_text, sizeof(G.ach_text), "ACHIEVEMENT: %s", achieve_name(id));
            G.ach_t = G.t;
        }
        if (G.streak % 100 == 0)
            G.kick = 0.6f;
        G.cheer = 1;
        sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.05f, false);
        if (G.streak % 100 == 0)
            party();
    }
    if (G.solo[i] >= 0)
        G.solo_hit[G.solo[i]]++;
    // a whole Star Power phrase: a quarter of the meter
    int ph = G.phrase[i];
    if (battle.on && ph >= 0 && (n->flags & NOTE_SP_END) && G.phrase_ok[ph]) {
        // a battle: the phrase is an attack, not Star Power
        if (battle.mine_n < 3)
            battle.mine[battle.mine_n++] = battle_pick(&battle.seed);
        G.sp_hit++;
        popup("ATTACK READY!");
        sound_play(res.snd[SND_SP_READY], 0.7f, false);
    } else if (ph >= 0 && (n->flags & NOTE_SP_END) && G.phrase_ok[ph]) {
        bool was_ready = G.sp >= 0.5f;
        G.sp += 0.25f * gmods.sp_gain_k;
        if (G.sp > 1)
            G.sp = 1;
        if (gmods.sp_gain_k > 1.01f)
            pedal_lit(PD_FUZZ, 0);
        if (gmods.phrase_pay > 0) {
            const double pay = gmods.phrase_pay * multiplier();
            G.score += pay;
            pedal_lit(PD_TALKBOX, pay);
            rock_change(0.06f);
        }
        G.sp_hit++;
        G.sp_flash = 1;
        sound_play(res.snd[SND_SP_AWARD], 0.8f, false);
        if (!was_ready && G.sp >= 0.5f && !G.sp_active) {
            popup("STAR POWER READY!");
            sound_play(res.snd[SND_SP_READY], 0.7f, false);
        }
    }
    if (n->len > 0) {
        for (int k = 0; k < MAX_SUS; k++) {
            if (G.sus[k].note < 0) {
                G.sus[k].note = i;
                G.sus[k].lost_t = -1;
                G.sus[k].end = (n->time + (double)n->len) / 1e6;
                G.sus[k].frets = n->frets;
                G.sus[k].sp = ph >= 0 && G.phrase_ok[ph];
                G.sus[k].last_q = chart_quarters(G.chart, fmax(G.t, n->time / 1e6));
                break;
            }
        }
    }
}

static void overhit(void)
{
    if (gmods.overhit_safe && !game_touch_pads)
        pedal_lit(PD_GATE, 0);
    if (game_touch_pads || gmods.overhit_safe)
        return;                 // on a touch screen a stray tap costs nothing: fingers rest on glass, slide, brush
    // presses in a long gap don't count against the player
    const Part * p = G.part;
    bool near = false;
    for (int i = G.first; i < p->note_count; i++) {
        double nt = p->notes[i].time / 1e6;
        if (nt > G.t + 0.6)
            break;
        if (nt > G.t - 0.6) {
            near = true;
            break;
        }
    }
    if (!near)
        return;
    // pressing a fret is the strum here, so a finger on its way to the next fret can land on the wrong one. One slip costs
    // a little and the streak goes on; a second soon after is mashing, and that's an overhit
    bool again = G.t - G.slip_t < SLIP_RUN;
    G.slip_t = G.t;
    if (!cfg.no_miss_sound)
        sound_play(res.snd[SND_OVERSTRUM1 + rand() % 4], again ? 0.5f : 0.25f, false);
    if (!again) {
        rock_change(-0.01f);
        G.miss_flash = 0.3f;
        return;
    }
    G.overhits++;
    board_broke();
    G.streak = 0;           // the song keeps your part: only a missed note takes it away, as YARG has it
    rock_change(-0.02f);
    G.miss_flash = 0.7f;
}

// Thumbs: the snare and the hats split the D-pad, the toms the buttons, the kick under the fingers.
// Shoulders: the snare on L or D-pad down, the kick on R, and the other pads in pairs — the hats on the
// D-pad's top and left (right too on four pads), the low pad on the right, blue up-left on the buttons
// and green down-right. Every pad has two buttons but the low one.
// Guitar: each pad where that colour sits on the guitar, so the fingers already know the way: the snare
// on Left, the hats on Up or Triangle, blue on Circle, green on L, orange on R — and the kick wherever
// it fits, R too when there's no orange
static uint32_t drum_buttons(int lane)
{
    static const uint32_t four[4] = {BTN_LEFT | BTN_DOWN, BTN_UP | BTN_TRIANGLE, BTN_SQUARE | BTN_CIRCLE, BTN_L};
    static const uint32_t five[5] = {BTN_LEFT | BTN_DOWN, BTN_UP | BTN_TRIANGLE, BTN_SQUARE | BTN_CIRCLE, BTN_RIGHT,
                                     BTN_L};
    const uint32_t four_s[4] = {BTN_L | BTN_DOWN, BTN_UP | BTN_LEFT | BTN_RIGHT, BTN_TRIANGLE | BTN_SQUARE,
                                BTN_CIRCLE | BTN_CROSS};
    const uint32_t five_s[5] = {BTN_L | BTN_DOWN, BTN_UP | BTN_LEFT, BTN_TRIANGLE | BTN_SQUARE, BTN_RIGHT,
                                BTN_CIRCLE | BTN_CROSS};
    static const uint32_t four_g[4] = {BTN_LEFT, BTN_UP | BTN_TRIANGLE, BTN_CIRCLE, BTN_L};
    static const uint32_t five_g[5] = {BTN_LEFT, BTN_UP | BTN_TRIANGLE, BTN_CIRCLE, BTN_R, BTN_L};
    if (lane == LANE_OPEN)
        return cfg.drum_layout == 1 ? BTN_R
                                    : cfg.drum_layout == 2 ? (G.lanes == 4 ? BTN_R | BTN_CROSS | BTN_DOWN
                                                                           : BTN_CROSS | BTN_DOWN)
                                                           : BTN_R | BTN_CROSS;
    if (lane >= G.lanes)
        return 0;
    if (cfg.drum_layout == 1)
        return G.lanes == 4 ? four_s[lane] : five_s[lane];
    if (cfg.drum_layout == 2)
        return G.lanes == 4 ? four_g[lane] : five_g[lane];
    return G.lanes == 4 ? four[lane] : five[lane];
}

// a real gap for freestyle: GAP_MIN seconds at least between gems (the rest in a beat isn't one), once the last gem
// has rung and before the next can be hit. Up to the first gem and after the last too
static double gap_left(void)
{
    const Part * p = G.part;
    int lo = 0, hi = p->note_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (p->notes[mid].time / 1e6 > G.t)
            hi = mid;
        else
            lo = mid + 1;
    }
    double prev = lo ? p->notes[lo - 1].time / 1e6 : -1e9;
    double next = lo < p->note_count ? p->notes[lo].time / 1e6 : 1e9;
    return next - prev >= GAP_MIN && G.t > prev + GAP_AFTER && G.t < next - WINDOW ? next - WINDOW - G.t : 0;
}

// a pad's piece of the kit, from what the gem says it is (a chart from before they were told apart, or a hit with no gem:
// yellow's the hi-hat, blue a tom, green the crash)
static bool lane_cymbal(int lane, int flags)
{
    if (G.lanes == 5)
        return lane == 1 || lane == 3;
    return lane >= 1 && lane <= 3 && !(flags & (NOTE_TOM_Y << (lane - 1)));
}

static void pad_sound(int lane, const Note * n, float volume)
{
    static const int four[4] = {SND_DRUM_SNARE, SND_DRUM_HAT, SND_DRUM_TOM_HI, SND_DRUM_CRASH};
    static const int five[5] = {SND_DRUM_SNARE, SND_DRUM_HAT, SND_DRUM_TOM_HI, SND_DRUM_CRASH, SND_DRUM_TOM_LO};
    static const int toms[4] = {SND_DRUM_SNARE, SND_DRUM_TOM_HI, SND_DRUM_TOM_MID, SND_DRUM_TOM_LO};
    static int turn;
    int snd = lane == LANE_OPEN ? SND_DRUM_KICK : G.lanes == 4 ? four[lane & 3] : five[lane % 5];
    if (n && G.lanes == 4 && lane != LANE_OPEN && G.chart->version >= 2) {
        snd = toms[lane & 3];
        if (lane_cymbal(lane, n->flags))
            snd = lane == 1 ? SND_DRUM_HAT : lane == 2 ? SND_DRUM_RIDE : SND_DRUM_CRASH;
    }
    // the takes in turn, so a run isn't one sample over and over
    int takes = snd == SND_DRUM_KICK || snd == SND_DRUM_SNARE || snd == SND_DRUM_HAT ? 3 : 2;
    sound_play(res.snd[snd + turn++ % takes], volume, false);
}

// how late note i can still be hit: the window, but no further than halfway to the next note (a chord's notes are one;
// a tremolo's and drums' gems keep the whole window, their own rules see to them)
static double win_late(int i)
{
    const Part * p = G.part;
    double w = WINDOW, nt = p->notes[i].time;
    if (G.drums || (G.roll && G.roll[i]))
        return w;
    // Strummed, a late strum could be meant for the next note whatever its frets, so the window ends half way to it.
    // Played on the frets (no strum: a Vita's buttons, a phone's pads), a press or a lift is only ever its own fret's:
    // the window ends half way to the next note on one of the same frets. A run's notes 50 ms apart left each 35 ms
    // late, and the hand still leaving orange as blue came (a pull-off) missed blue: GH3 gives a hammer-on its 83 ms
    // however close the next note on another fret is
    bool by_fret = !strum_now && !GF.on;
    uint8_t mine = p->notes[i].frets;
    for (int k = i + 1; k < p->note_count; k++) {
        if (p->notes[k].time - nt > 2e6 * w)
            break;                          // past twice the window: the whole window's this note's
        if (p->notes[k].time > nt && (!by_fret || (p->notes[k].frets & mine))) {
            double half = (p->notes[k].time - nt) / 2e6;
            return half < 0.035 ? (w < 0.035 ? w : 0.035) : half < w ? half : w;
        }
    }
    return w;
}

// the note a press plays, if there's one in reach
static int pad_lane(int k);

// a chord on a touch screen's thumbs: two thumbs can't hold three frets, nor two on one side. Each thumb's part of the
// chord played (any one of its frets on that side) is the chord
static bool thumbs_touch(void)
{
    return game_touch_pads && cfg.touch_frets == 2 && !G.drums && plat_below() <= 0;
}

static bool chord_done(uint8_t got, uint8_t frets)
{
    if (got == frets)
        return true;
    // a phone's pads: two fingers can't hold three pads, so a chord of three or more is any two of its notes (and none
    // that isn't in it) - "3 chords are fucked on phone ... sometimes i like playing with only two fingers"
    if (game_touch_pads && !G.drums && !(frets & FRET_OPEN) && frets_count(frets & 0x1f) >= 3 &&
        frets_count(got & frets & 0x1f) >= 2 && !(got & ~frets))
        return true;
    if (!thumbs_touch() || (frets & FRET_OPEN))
        return false;
    int n = G.lanes > 0 ? G.lanes : 5, left = n == 5 ? 3 : n / 2;
    uint8_t lm = 0;
    for (int k = 0; k < left; k++)
        lm |= (uint8_t)(1u << pad_lane(k));
    uint8_t rm = (uint8_t)(0x1f & ~lm);
    bool l_ok = !(frets & lm) || (got & frets & lm), r_ok = !(frets & rm) || (got & frets & rm);
    return l_ok && r_ok && !(got & ~frets);
}

static bool press_note(int lane)
{
    const Part * p = G.part;
    uint8_t bit = lane == LANE_OPEN ? FRET_OPEN : 1 << lane;
    for (int i = G.first; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        double nt = n->time / 1e6;
        if (nt > G.t + WIN_EARLY)
            break;
        if (G.state[i] != PENDING || nt < G.t - win_late(i) || !(n->frets & bit) || (G.got[i] & bit))
            continue;
        // no mashing, as Guitar Hero has it: a fret down above the note's highest one (a chord's too) and it isn't
        // played; frets below may rest where they are. All five held at once plays only orange
        // (Arcade plays as Flash and Stage Tour's: buttons pressed, two hands - a button held on the other hand never
        // stops a note, each of a chord's notes is its own press, whenever in the window)
        if (!G.drums && !press_engine() && !(n->frets & FRET_OPEN)) {
            uint32_t ringing = 0;           // (a sustain still ringing above isn't a mash)
            for (int k = 0; k < MAX_SUS; k++)
                if (G.sus[k].note >= 0)
                    ringing |= G.sus[k].frets & 0x1f;
            uint32_t nf = n->frets & 0x1f, down = (G.held | (1u << lane)) & 0x1f & ~(ringing & ~nf);
            int top = 31 - __builtin_clz(nf);
            if (down >> (top + 1))
                return false;
        }
        // on a fast run a hit nearer the next gem on this pad is that gem: the one skipped goes as the miss it was, not
        // one further down the run, and the flame and the sound land on what was played
        if (!G.got[i] && G.t - nt > NEXT_LATE) {
            int k = i + 1;
            while (k < p->note_count && !(p->notes[k].frets & bit))
                k++;
            if (k < p->note_count && p->notes[k].time / 1e6 - G.t < G.t - nt)
                continue;
        }
        // a chord's keys come down together: a key pressed long after the others starts it again from the frets
        // still held (a slow roll across the keys isn't a chord)
        if (G.got[i] && G.got_t && G.t - G.got_t[i] > CHORD_SPREAD && !press_engine())
            G.got[i] = G.drums ? 0 : (uint8_t)(G.held & n->frets & ~bit);
        if (!G.got[i] && G.got_t)
            G.got_t[i] = (float)G.t;
        // the fingers already down count: a repeated chord needs just one key pressed again
        G.got[i] |= bit | (G.drums || press_engine() ? 0 : G.held & n->frets);
        if (G.drums && cfg.drum_hits)
            pad_sound(lane, n, 0.5f);
        if (chord_done(G.got[i], n->frets)) {
            hit_note(i);
            double off = G.t - nt;
            G.hit_log[G.hit_log_n++ % HIT_LOG] = (float)off;
            G.off_sum += off;
            G.off_sq += off * off;
            if (off < -0.03) G.early++; else if (off > 0.03) G.late++; else G.on_time++;
            G.off_n++;
        }
        return true;
    }
    return false;
}

// a press just before its note is that note mistimed, and missing it is the cost: not a stray one as well
static bool press_early(int lane)
{
    const Part * p = G.part;
    uint8_t bit = lane == LANE_OPEN ? FRET_OPEN : 1 << lane;
    for (int i = G.first; i < p->note_count && p->notes[i].time / 1e6 <= G.t + EARLY_GRACE; i++)
        if (G.state[i] == PENDING && (p->notes[i].frets & bit))
            return true;
    return false;
}

// still hammering at a tremolo that's just changed to other frets
static bool after_tremolo(int lane)
{
    if (!G.roll)
        return false;
    const Part * p = G.part;
    uint8_t bit = lane == LANE_OPEN ? FRET_OPEN : 1 << lane;
    for (int i = G.first - 1; i >= 0 && G.t - p->notes[i].time / 1e6 < SPAM_AFTER; i--)
        if (G.roll && G.roll[i] && (p->notes[i].frets & bit))
            return true;
    return false;
}

static void press_lane(int lane)
{
    if (press_note(lane))
        return;
    bool gap = G.drums && gap_left() > 0;
    if (G.drums && (gap || cfg.drum_hits))
        pad_sound(lane, NULL, gap ? 0.9f : 0.5f);
    // a finger coming down just after its chord counted, or a press just late for a note that's already cost the miss,
    // isn't a stray one
    if (G.t - G.judged_t[lane] < PRESS_GRACE)
        return;
    // a stray drum hit is just a fill, and heard in a gap of the chart
    if (!G.drums) {
        if (!press_early(lane) && !after_tremolo(lane))
            overhit();
    } else if (gap) {
        G.freestyle++;
        // a fill, and the crowd's with it. Hits as a drummer could play them: mashing adds nothing
        if (G.t > 0 && G.t - G.free_t >= 0.08) {
            G.free_hits++;
            G.free_t = G.t;
        }
#ifndef __vita__
        plat_log("drums: freestyle lane %d at %.2f", lane, G.t);
#endif
    }
}

// Strum (the Strum option): the frets are held, a strum plays them, as on a guitar controller. The frame's presses
// become what the judge is given: on a strum, the frets of the note in the window if the held ones play it (a single
// note may have lower frets held under it, a chord needs its own exactly; nothing held is the open note), else a
// stray strum; between strums a fret pressed plays only a hammer-on (the streak alive) or a tapped note. Strums: a
// keyboard's arrow up and down, Down or Cross (the open note's buttons, so it's a strum with nothing held), a finger
// landing above the touch pads

static void overstrum(void);

// in a tremolo or a trill (a lane's notes played by keeping going): strumming along there is never a stray strum
static bool in_tremolo(void)
{
    if (!G.roll)
        return false;
    const Part * p = G.part;
    for (int i = G.first - 1; i >= 0 && i >= G.first - 3; i--)
        if (G.roll[i] && G.t - p->notes[i].time / 1e6 < 0.25)
            return true;
    return G.first < p->note_count && G.roll[G.first] && p->notes[G.first].time / 1e6 - G.t < 0.25;
}

// a strum (or a hammer-on's fret) played note i: that note and no other, as a guitar game has it. The lanes still go
// to the judge for the flames and the replay, where they find the note judged already (no stray press)
static void strum_hit(int i)
{
    const Note * n = &G.part->notes[i];
    double nt = n->time / 1e6;
    G.got[i] = n->frets;
    hit_note(i);
    strum_judged = true;
    double off = G.t - nt;
    G.hit_log[G.hit_log_n++ % HIT_LOG] = (float)off;
    G.off_sum += off;
    G.off_sq += off * off;
    if (off < -0.03) G.early++; else if (off > 0.03) G.late++; else G.on_time++;
    G.off_n++;
}

// the frets that play a note, as Guitar Hero has it: all of its own held and none above its highest (a finger below
// them may rest where it is, anchoring green under a red-yellow chord). The keyboard path's no-mashing rule, in one
static bool frets_play(uint32_t frets, uint32_t nf)
{
    int top = 31 - __builtin_clz(nf);
    return (frets & nf) == nf && !(frets >> (top + 1));
}

// a lane's buttons as played: the kit's, or the guitar's frets (Arcade 4-Lane: its lanes on Green, Red, Blue, Orange)
static uint32_t play_buttons(int lane)
{
    static const int arc4[4] = {0, 1, 3, 4};
    if (G.drums)
        return drum_buttons(lane);
    return lane_buttons(G.arcade && G.lanes == 4 && lane < 4 ? arc4[lane] : lane);
}

static uint32_t strum_presses(const Pad * pad, uint32_t pressed, uint32_t lanes, uint32_t * held, bool tap)
{
    bool fresh = (pad->key_strum & ~G.strum_was) != 0 || tap || (pressed & (BTN_DOWN | BTN_CROSS));
    G.strum_was = pad->key_strum;
    // a strum ahead of its frets: it waits STRUM_EARLY for them before it counts as an overstrum (a hand strums a
    // hair before the fingers land; Clone Hero plays the note). A fresh strum settles the old one first
    bool pending = G.t - G.strum_pend_t < STRUM_EARLY;
    if (G.strum_pend_t > -50 && (fresh || !pending)) {
        G.strum_pend_t = -100;
        if (G.t - G.fret_play_t >= STRUM_LENIENCY && !in_tremolo() && G.last_hit_t < G.strum_pend_t - STRUM_LENIENCY)
            overstrum();
        pending = false;
    }
    bool strum = fresh || pending;
    if (fresh)
        G.strum_pend_note = -1;
    uint32_t frets = *held & 0x1f, want_pressed = 0;
#ifndef __vita__
    static int jl = -1;
    if (jl < 0)
        jl = getenv("GHV_JUDGELOG") != NULL;
    if (jl && (fresh || lanes)) {
        const Note * nx = G.first < G.part->note_count ? &G.part->notes[G.first] : NULL;
        plat_log("judge t %.3f strum %d frets %02x pressed %02x | first %d at %.3f frets %02x flags %02x state %d\n", G.t,
                fresh, frets, lanes, G.first, nx ? nx->time / 1e6 : 0, nx ? nx->frets : 0, nx ? nx->flags : 0, nx ? G.state[G.first] : -1);
    }
#endif
    *held &= ~(1u << LANE_OPEN);            // the open lane's buttons are the strum here
    const Part * p = G.part;
    for (int i = G.first; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        double nt = n->time / 1e6;
        if (nt > G.t + WIN_EARLY)
            break;
        if (G.state[i] != PENDING || nt < G.t - win_late(i))
            continue;
        uint32_t nf = n->frets & 0x1f;
        bool open = n->frets & FRET_OPEN;
        // a tapped note plays on the fret; a hammer-on too, as long as the note before it was hit (missed, it wants
        // its strum like any other)
        bool fret_only = (n->flags & NOTE_TAP) != 0 || ((n->flags & NOTE_HOPO) && i > 0 && G.state[i - 1] == HIT && G.streak > 0);
        if (strum) {
            // a strum waiting for its frets plays only the note it came for, never the next one along
            if (!fresh && i != G.strum_pend_note)
                break;
            bool plays;
            if (open)
                plays = frets == 0;
            else
                plays = frets_play(frets, nf);
            if (plays) {
                G.strum_pend_t = -100;
                strum_hit(i);           // this note, played: the frets below are only the flames and the replay
                if (open) {
                    *held |= 1u << LANE_OPEN;
                    return 1u << LANE_OPEN;
                }
                return nf;
            }
            if (fresh)
                G.strum_pend_note = i;
            break;                  // the strum doesn't play the next note: a stray one (or ahead of its frets)
        }
        // a hammer-on or a tap: the note's frets held (lower ones may be), one of them just pressed
        if (fret_only && !open && (lanes & 0x1f) && frets_play(frets, nf)) {
            strum_hit(i);
            want_pressed = nf;
        }
        break;
    }
    if (want_pressed)
        G.fret_play_t = G.t;
    if (strum) {
        // nothing played: a fresh strum waits for its frets (STRUM_EARLY); one already waiting keeps waiting. An
        // overstrum (overstrum()) only when the wait's over
        if (fresh)
            G.strum_pend_t = G.t;
        return 0;
    }
    return want_pressed;
}

// an overstrum, as Clone Hero has it: the streak's gone and the meter drops, every time. Except a strum just after a
// note played on its fret (a hammer-on, a pull-off, a tap: the hand strums along anyway), which CH forgives too
static void overstrum(void)
{
#ifndef __vita__
    if (getenv("GHV_JUDGELOG"))
        plat_log("OVERSTRUM at %.3f (first %d at %.3f)", G.t, G.first, G.first < G.part->note_count ? G.part->notes[G.first].time / 1e6 : 0);
#endif
    if (!cfg.no_miss_sound)
        sound_play(res.snd[SND_OVERSTRUM1 + rand() % 4], 0.5f, false);
    G.overhits++;
    G.streak = 0;
    rock_change(-0.02f);
    G.miss_flash = 0.7f;
    G.rate_kind = 3;                    // shown as a miss
    G.rate_t = G.t;
}

// Letting go onto a lower fret plays a pull-off, as on a guitar: hold green, tap red, and the greens play themselves.
// Only hammer-ons and tapped notes, and a hammer-on only while the streak's alive, as in the games
static void pull_off(void)
{
    const Part * p = G.part;
    uint32_t down = G.held & 0x1f;
    if (!down)
        return;
    // a sustain ringing above is no finger on the way to this note
    uint32_t ringing = 0;
    for (int k = 0; k < MAX_SUS; k++)
        if (G.sus[k].note >= 0)
            ringing |= G.sus[k].frets & 0x1f;
    for (int i = G.first; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        double nt = n->time / 1e6;
        if (nt > G.t + HOPO_WIN)
            return;
        if (G.state[i] != PENDING || nt < G.t - fmin(HOPO_WIN, win_late(i)))
            continue;
        if (n->frets & FRET_OPEN)
            return;
        if (strum_now && !((n->flags & NOTE_TAP) || ((n->flags & NOTE_HOPO) && i > 0 && G.state[i - 1] == HIT)))
            return;                     // strumming: a pull-off only onto a hammer-on (after a hit) or a tap
        // Pressing a fret is the strum here, so a note on a fret already down has nothing to press: holding green and
        // tapping red, lifting red plays the next green, hammer-on or not. Frets below the note's may stay down, none
        // above it
        uint32_t free = down & ~(ringing & ~(uint32_t)n->frets);
        if ((free & n->frets) != n->frets || __builtin_clz(free) != __builtin_clz((uint32_t)n->frets))
            return;
        G.fret_play_t = G.t;
    hit_note(i);
        double off = G.t - nt;
        G.hit_log[G.hit_log_n++ % HIT_LOG] = (float)off;
        G.off_sum += off;
        G.off_sq += off * off;
        if (off < -0.03) G.early++; else if (off > 0.03) G.late++; else G.on_time++;
        G.off_n++;
        return;
    }
}

// is a roll or a tremolo still being kept going, for this gem? Every fret of it down or just hit, and one just hit
static bool run_going(int i)
{
    int frets = G.part->notes[i].frets;
    if (G.drums) {
        int l = __builtin_ctz(frets);
        if (G.t - G.pad_t[l] < ROLL_HOLD)
            return true;
        int m = G.roll_mate ? G.roll_mate[i] : -1;      // a trade roll: either pad keeps it going
        return m >= 0 && m < 6 && G.t - G.pad_t[m] < ROLL_HOLD;
    }
    // (on buttons a tremolo is kept going by keeping up: a press in the last 0.14 s - about seven a second - not one in
    // 0.2; the user: the spam sections were "too forgiving". A touch screen keeps its 0.2: a finger on glass is slower)
    double hold = game_touch_pads ? SPAM_HOLD : 0.14;
    bool struck = false;
    double newest = -1;
    for (int l = 0; l < 6; l++) {
        if (!(frets & (1 << l)))
            continue;
        double since = G.t - G.pad_t[l];
        if (since >= hold && !(G.held & (1 << l)))
            return false;
        struck |= since < hold;
        newest = G.pad_t[l] > newest ? G.pad_t[l] : newest;
    }
    if (!struck)
        return false;
    // and a press carries two of its gems at most: tapping at half the pace lets every third go
    static double carried_t = -1;
    static int carried;
    if (newest != carried_t)
        carried_t = newest, carried = 0;
    if (!game_touch_pads && ++carried > 2)
        return false;
    return true;
}

static void activate_sp(void)
{
    if (battle.on) {
        battle_fire();
        return;
    }
    if (G.sp_active || G.sp < 0.5f || G.out)
        return;
    G.sp_active = true;
    if (GF.on) {
        // Flash's Star Power lasts by the clock: 7.4 s on half a bar, 11.5 on three quarters, 15.6 on a full one
        float s = G.sp, secs = s <= 0.75f ? 7.375f + (s - 0.5f) / 0.25f * 4.0833f : 11.4583f + (s - 0.75f) / 0.25f * 4.125f;
        GF.sp_rate = s / secs;
    }
    if (!GF.on)
        rock_change(0.1f);              // GH: Star Power lifts the meter, the way to save a song from the red
    G.kick = 1;
    G.sp_on_t = G.leap_t = G.t;
    G.sp_last_q = chart_quarters(G.chart, G.t);
    G.sp_flash = 1;
    G.pyro_t = G.t;
    if (G.t - G.rocket_t > 14)
        G.rocket_t = G.t;       // (where there's a sky for them)
    party();
    popup("STAR POWER!");
    if (cfg.haptics && game_touch_pads)
        plat_haptic(1.0f, 45);              // a heavy click: it's on
    sound_play(res.snd[SND_SP_DEPLOY], 0.9f, false);
    sound_play(res.snd[SND_SP_CROWD], cfg.crowd_vol * 0.06f, false);
#ifndef __vita__
    plat_log("sp: on at %.2f", G.t);
#endif
}

// Held green, tapped red, and the next note's green: nothing's left to press, and fingers don't arrive on the frame. The
// green may have stayed down all along, or been lifted and put back a moment early, red up or still coming up. Whichever:
// when the note reaches the line with its frets down and nothing above them, and the last note was hit, it plays. On a
// repeat of the last note's own frets the finger must have come back down since it, so a held fret never plays a run
static void anchored_note(void)
{
    const Part * p = G.part;
    int i = G.first;
    while (i < p->note_count && G.state[i] != PENDING)
        i++;
    if (i == 0 || i >= p->note_count)
        return;
    const Note * n = &p->notes[i], * prev = &p->notes[i - 1];
    double nt = n->time / 1e6;
    if (G.t < nt || G.t > nt + fmin(HOPO_WIN, win_late(i)) || (n->frets & FRET_OPEN) || G.state[i - 1] != HIT)
        return;
    if (strum_now && !(n->flags & (NOTE_HOPO | NOTE_TAP)))
        return;                         // strumming: only a hammer-on or a tap plays on the frets held
    // a finger must have moved since the note before (pressed for it, or lifted after it): frets held through
    // the song never chain a run on their own, however early the hand let go of the last chord
    if (G.act_t < prev->time / 1e6 - WINDOW)
        return;
    uint32_t ringing = 0;
    for (int k = 0; k < MAX_SUS; k++)
        if (G.sus[k].note >= 0)
            ringing |= G.sus[k].frets & 0x1f;
    uint32_t free = G.held & 0x1f & ~(ringing & ~(uint32_t)n->frets);
    if ((free & n->frets) != n->frets)
        return;
    // Auto re-press: the green plays even with the red still down on its way up. A keyboard's one-fret help: with a
    // guitar plugged in, or Strum on, the frets and the strum play it as on the real thing
    if (__builtin_clz(free) != __builtin_clz((uint32_t)n->frets) && !(cfg.auto_repress && !strum_now))
        return;
    for (int l = 0; l < 5; l++)
        if ((n->frets & (1 << l)) && prev->frets == n->frets && G.press_t[l] <= prev->time / 1e6 + WINDOW * 0.5)
            return;
    G.fret_play_t = G.t;
    hit_note(i);
}

static void solo_ends(void)
{
    const Part * p = G.part;
    for (int k = 0; k < p->solo_count; k++) {
        double end = p->solos[k].end / 1e6;
        if (G.solo_index < k && G.t >= end) {
            G.solo_index = k;
            int total = 0;
            for (int i = 0; i < p->note_count; i++)
                total += G.solo[i] == k;
            if (total > 0 && !G.out) {
                int pct = G.solo_hit[k] * 100 / total;
                char t[48];
                if (pct >= 90)
                    sound_play(res.snd[SND_CHEER1 + rand() % 3], cfg.crowd_vol * 0.08f, false);
                if (pct == 100)
                    snprintf(t, sizeof(t), "PERFECT SOLO! +%d", G.solo_hit[k] * 100);
                else
                    snprintf(t, sizeof(t), "%d%% SOLO  +%d", pct, pct >= 50 ? G.solo_hit[k] * 50 : 0);
                G.score += pct == 100 ? G.solo_hit[k] * 100 : pct >= 50 ? G.solo_hit[k] * 50 : 0;
                popup(t);
            }
        }
    }
}

// a press that took nothing: Flash's error, a miss of its own
static void gf_error(void)
{
    G.overhits++;
    break_streak();
    rock_change(-2 / 60.0f);
    G.miss_flash = 0.7f;
    if (!cfg.no_miss_sound)
        sound_play(res.snd[SND_OVERSTRUM1 + rand() % 4], 0.5f, false);
}

// Guitar Flash's judging (see GF): presses arm frets, notes in the zone take them, each tick of its clock
static void gf_judge(uint32_t pressed_lanes)
{
    const Part * p = G.part;
    if (pressed_lanes)
        G.act_t = G.t;
    for (int l = 0; l < 6; l++)
        if (pressed_lanes & (1 << l)) {
            G.press_t[l] = G.t;
            GF.arm[l] = G.t;
            GF.armed[l] = true;
        }
    for (int i = G.first; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        double nt = n->time / 1e6;
        float y = gf_y(gf_ticks(nt, G.t, true));
        if (y <= GF_ZONE)
            break;                      // this one and all after it are still above the zone
        if (G.state[i] != PENDING)
            continue;
        bool single = __builtin_popcount(n->frets) == 1;
        for (int l = 0; l < 6; l++) {
            uint8_t bit = l == LANE_OPEN ? FRET_OPEN : 1 << l;
            if (!(n->frets & bit) || (G.got[i] & bit) || !GF.armed[l])
                continue;
            G.got[i] |= bit;
            GF.armed[l] = false;
            // a single note takes the frets held below it along (anchoring), without an error
            for (int k = 0; single && l != LANE_OPEN && k < l; k++)
                GF.armed[k] = false;
        }
        if (G.got[i] == n->frets) {
            hit_note(i);
            double off = G.t - nt;
            G.hit_log[G.hit_log_n++ % HIT_LOG] = (float)off;
            G.off_sum += off;
            G.off_sq += off * off;
            if (off < -0.03) G.early++; else if (off > 0.03) G.late++; else G.on_time++;
            G.off_n++;
        }
    }
    // a press whose two frames ran out with nothing taken
    for (int l = 0; l < 6; l++)
        if (GF.armed[l] && G.t - GF.arm[l] >= 2 * GF_TICK - 1e-6) {
            GF.armed[l] = false;
#ifndef __vita__
            if (getenv("GHV_MISSLOG"))
                plat_log("GFERR t=%.3f lane=%d armed_at=%.3f held=%02x", G.t, l, GF.arm[l], G.held);
#endif
            if (!G.autoplay)
                gf_error();
        }
    // past the zone: missed
    while (G.first < p->note_count) {
        int i = G.first;
        if (G.state[i] == PENDING) {
            if (gf_y(gf_ticks(p->notes[i].time / 1e6, G.t, true)) <= GF_GONE)
                break;
            miss_note(i);
        }
        G.first++;
    }
    solo_ends();
}

static void judge(uint32_t pressed_lanes, uint32_t let_go)
{
    const Part * p = G.part;
    if (pressed_lanes || let_go)
        G.act_t = G.t;
    // a fret let go in the same frame as another comes down: the lift first, judged on what was held before the new
    // press, as a hand on a fast run makes them (red lifted onto green as yellow lands for the note after). Taken the
    // other way round, yellow was the top fret held, green's pull-off never came, and it was a miss at any timing
    // (Arcade: a lift plays nothing, held buttons play nothing - every note is pressed, as in Flash and Stage Tour)
    if (let_go && pressed_lanes && !G.drums && !G.autoplay && !press_engine()) {
        uint32_t keep = G.held;
        G.held &= ~pressed_lanes;
        pull_off();
        G.held = keep;
    }
    for (int lane = 0; lane < 6; lane++)
        if (pressed_lanes & (1 << lane)) {
            G.press_t[lane] = G.t;
            press_lane(lane);
        }
    if (let_go && !G.drums && !G.autoplay && !press_engine())
        pull_off();
    if (!G.drums && !G.autoplay && !G.vocal && !press_engine())
        anchored_note();
    // rolls and tremolos go by as they're kept going, each gem on the line
    for (int i = G.first; G.roll && i < p->note_count && p->notes[i].time / 1e6 <= G.t; i++) {
        if (G.state[i] != PENDING || !G.roll[i] || (!G.drums && G.state[i - 1] == PENDING))
            continue;
        if (run_going(i)) {
            hit_note(i);
            G.fret_play_t = G.t;        // (played by keeping going: a strum along with it is no stray one)
        }
        if (!G.drums && !G.run_told) {
            G.run_told = true;
            popup("KEEP HITTING IT!");
        }
    }
    // notes whose window has passed
    while (G.first < p->note_count) {
        int i = G.first;
        double nt = p->notes[i].time / 1e6;
        if (G.state[i] == PENDING) {
            if (G.t <= nt + win_late(i))
                break;
            if (G.roll && G.roll[i] && run_going(i))
                hit_note(i);
            else
                miss_note(i);
        }
        G.first++;
    }
    // a gap's over
    if (G.free_hits && G.out)
        G.free_hits = 0;
    if (G.free_hits && gap_left() <= 0) {
        int bonus = G.free_hits * 20 * multiplier();
        char t[32];
        snprintf(t, sizeof(t), "FREESTYLE +%d", bonus);
        popup(t);
        G.score += bonus;
        if (G.free_hits >= 8)
            G.cheer = 1;
        G.free_hits = 0;
    }
    solo_ends();
}

// World Tour's crowd clapping along through Star Power: one of its six claps (the player's disc's, disc/ui/clap_*.wav)
// on every beat, a twentieth of a second early for the clap's own start; once it's over they keep on for five seconds,
// dying away (World Tour's guitarevent_prefretbar and Clap_Fading)
static void crowd_clap(void)
{
    static Sound * clap[6];
    static bool tried;
    static double last_beat = -1, sp_end = -1;
    static bool was_on;
    static uint32_t pick = 12345;
    // Off: "I hate, with all my heart, the loud as hell claps" - the user (twice turned down, still hated).
    // GHV_CLAPS=1 brings them back (tests)
    static int want = -1;
    if (want < 0) {
#ifdef __vita__
        want = 0;
#else
        want = getenv("GHV_CLAPS") && atoi(getenv("GHV_CLAPS")) > 0;
#endif
    }
    if (!want)
        return;
    if (!tried) {
        tried = true;
        for (int i = 0; i < 6; i++) {
            char p[600];
            snprintf(p, sizeof(p), "%sdisc/ui/clap_%d.wav", plat_data_dir(), i + 1);
            FILE * f = fopen(p, "rb");
            if (f) {
                fclose(f);
                clap[i] = sound_load(p);
            }
        }
        plat_log("crowd: World Tour's Star Power claps %s", clap[0] ? "loaded" : "not there (disc not imported)");
    }
    if (!clap[0] || !G.chart || G.t <= 0 || cfg.crowd_vol <= 0) {
        last_beat = -1;
        return;
    }
    if (was_on && !G.sp_active)
        sp_end = G.t;
    was_on = G.sp_active;
    float fade = G.sp_active ? 1 : sp_end >= 0 && G.t - sp_end < 5 ? 1 - (float)(G.t - sp_end) / 5 : 0;
    double beat = floor(chart_quarters(G.chart, G.t + 0.05));
#ifndef __vita__
    if (getenv("GHV_CLAPLOG"))
        plat_log("clap t %.2f sp %d fade %.2f beat %.0f last %.0f end %.1f", G.t, G.sp_active, fade, beat, last_beat, G.last_note_end);
#endif
    if (fade > 0 && last_beat >= 0 && beat > last_beat && G.t < G.last_note_end + 1) {
        pick = pick * 1664525u + 1013904223u;
        int k = (int)((pick >> 16) % 6);
        // (a third of what it was: "the claps are loud and bad" - the user; World Tour's sit under the music)
        sound_play(clap[k] ? clap[k] : clap[0], cfg.crowd_vol * 0.03f * fade, false);
#ifndef __vita__
        static int said;
        if (!said++)
            plat_log("crowd: clapping along from %.2f", G.t);
#endif
    }
    last_beat = beat;
}

static void update_sustains(void)
{
    double q = chart_quarters(G.chart, G.t);
    for (int k = 0; k < MAX_SUS; k++) {
        Sustain * s = &G.sus[k];
        if (s->note < 0)
            continue;
        uint32_t need = s->frets & 0x1F;
        bool held = (G.held & need) == need && (!(s->frets & FRET_OPEN) || (G.held & (1 << LANE_OPEN)));
        // a chord on two thumbs: one of its frets keeps it ringing
        if ((cfg.easy_sustains || thumbs_touch()) && (G.held & need))
            held = true;
        // a finger shifting on the button isn't letting go
        if (held)
            s->lost_t = -1;
        else if (s->lost_t < 0)
            s->lost_t = G.t;
        if (!held && G.t - s->lost_t < SUS_SLACK)
            held = true;
        if (!held && gmods.ring_on)
            held = true, pedals_.fx[PD_SUSTAINER].t = G.t;        // (the Sustainer: it goes on by itself)
        double until = G.t < s->end ? q : chart_quarters(G.chart, s->end);
        double dq = until - s->last_q;
        if (dq > 0 && held && !G.out) {
            double pay = 25 * dq * multiplier() * gmods.sus_k * board_k();
            if (gmods.wah > 0) {
                const bool wah_ = G.whammy > 0.2f;
                if (wah_)
                    pedal_lit(PD_WAH, pay * (gmods.wah - 1));
                pay *= wah_ ? gmods.wah : 0.5f;
            }
            G.score += pay;
            if (s->sp && G.whammy > 0.2f) {
                bool was_ready = G.sp >= 0.5f;
                G.sp += (float)dq * SP_PER_QUARTER * gmods.sp_gain_k;
                G.sp_from_bar += (float)dq * SP_PER_QUARTER * gmods.sp_gain_k;
                if (G.sp > 1)
                    G.sp = 1;
                if (!was_ready && G.sp >= 0.5f && !G.sp_active) {
                    popup("STAR POWER READY!");
                    sound_play(res.snd[SND_SP_READY], 0.7f, false);
                }
            }
            for (int l = 0; l < 6; l++)
                if ((s->frets & (1 << l)) && (G.held & (1 << l))) {
                    // keep the flame going, on the frets really down: the hit plays out first (flash, ring), then it burns
                    // (draw_flames). Put back to the hit's own moment every step, all of it hung there as if frozen
                    if (old_fx())
                        G.flame_t[l] = G.t - 0.06;
                    else if (G.t - G.flame_t[l] > HOLD_AGE)
                        G.flame_t[l] = G.t - HOLD_AGE;
                }
        }
        s->last_q = until;
        // let go with the note still ringing: as in YARG the part goes quiet until the next hit, but it's no miss.
        // The last moments don't count, nobody times a release to the frame
        if (!held && G.t < s->end - SUS_DROP_GRACE) {
            G.sus_dropped++;
            s->note = -1;
            bool others = false;
            for (int j = 0; j < MAX_SUS; j++)
                others |= G.sus[j].note >= 0;
            if (!others)
                set_my_stem(0);
        }
        if (!held || G.t >= s->end)
            s->note = -1;
    }
}

// the lanes the touch screen holds: the bottom of the screen, under each lane's cup
// which lane a pad is (left to right on the screen, as the lanes lie: lefty turns them)
static int pad_lane(int k)
{
    int order[6];
    float sx[6], sy;
    for (int l = 0; l < G.lanes; l++) {
        order[l] = l;
        project(lane_x(l), 0, 0, &sx[l], &sy);
    }
    for (int a = 0; a < G.lanes; a++)
        for (int b = a + 1; b < G.lanes; b++)
            if (sx[order[b]] < sx[order[a]]) {
                int t = order[a];
                order[a] = order[b];
                order[b] = t;
            }
    return order[k < 0 ? 0 : k >= G.lanes ? G.lanes - 1 : k];
}

// the k-th pad from the left, by the Touch frets setting: where it's drawn (x0..x1, from top to the screen's bottom)
// and how high up the screen a finger still counts for it (reach)
// held upright, the strip under the picture: a row of chips at its top (pause, Star Power), the song's name under them
// when there's room for it, then the pads' band to the bottom
#define PORTRAIT_CHIPS 84
#define PORTRAIT_NAME (plat_below() > 330 ? 52.0f : 0.0f)
#define PORTRAIT_BAND (plat_below() - PORTRAIT_CHIPS - PORTRAIT_NAME)   // a phone held upright: the pads' band at the bottom, in game units (what the strip under the picture leaves)
#define PAD_H 52.0f            // the pads drawn: a strip under the cups (the columns over them take taps too)
#define OPEN_H 22.0f            // the open bar: the top of the pads' strip, the pads under it
static void pad_rect(int k, float * x0, float * x1, float * top, float * reach)
{
    int n = G.lanes > 0 ? G.lanes : 5;
    const float vis = plat_below() > 0 ? SCREEN_W - 2 * PORTRAIT_CROP : SCREEN_W;
    if (cfg.touch_frets == 2 && plat_below() <= 0) {
        // thumbs: the two sides of the screen beyond the highway, cut into tall columns a thumb sweeps across: green,
        // red, yellow on the left (100 each), blue and orange on the right (150 each); four lanes two and two. The
        // highway between is left alone
        int left = n == 5 ? 3 : n / 2, right = n - left;
        const float side = 272;
        if (k < left) {
            *x0 = k * side / left;
            *x1 = (k + 1) * side / left;
        } else {
            *x0 = SCREEN_W - side + (k - left) * side / right;
            *x1 = SCREEN_W - side + (k - left + 1) * side / right;
        }
        *top = SCREEN_H - 14;
        *reach = SCREEN_H * 0.4f;
        return;
    }
    // as the keyboard is played: one hand on A S D F G (five side by side), or two hands on A S and J K L (green and red
    // for the left, yellow, blue, orange for the right, a hand's gap between). Four lanes (drums): two and two
    // (held upright, thumbs play on the strip under the picture as one hand would)
    // (held upright: the pads fill the screen's width, a hand's gap kept small)
    const bool up = plat_below() > 0;
    const float w = up ? (cfg.touch_frets == 1 ? (vis - 8) / (n + 0.5f) : (vis - 8) / n)
                       : cfg.touch_frets == 1 ? fminf(150, (vis - 30) / (n + 0.7f)) : fminf(150, (vis - 30) / n);
    const float gap = up ? (cfg.touch_frets == 1 ? w * 0.5f : 0)
                         : cfg.touch_frets == 1 ? fminf(150, w * (vis >= 900 ? 1 : 0.7f)) : 0;
    float x;
    if (cfg.touch_frets == 1) {
        int left = n == 5 ? 2 : n / 2;
        float span = n * w + gap, xs = (SCREEN_W - span) / 2;
        x = k < left ? xs + k * w : xs + left * w + gap + (k - left) * w;
    } else
        x = (SCREEN_W - n * w) / 2 + k * w;
    *x0 = x;
    *x1 = x + w;
    *top = SCREEN_H - 14;               // drawn: a strip at the very bottom (touch_lane_at takes the whole column)
    *reach = SCREEN_H * 0.4f;
}

// an open note's (the drums' kick's) bar over the pads: there when the chart has any
static bool open_bar(void)
{
    static const Part * seen;
    static bool has;
    if (G.drums)
        return true;            // the kick
    if (G.part != seen) {
        seen = G.part;
        has = false;
        for (int i = 0; G.part && i < G.part->note_count && !has; i++)
            has = G.part->notes[i].frets & FRET_OPEN;
    }
    return has;
}

// The song's own touch buttons (the frets aside): pause and Star Power. One place says where they are, for the drawing
// and for the fingers both (held upright the fingers were tested where the chips used to be: on a 16:9 phone over the
// picture, nowhere near the chips). Game pixels, y past SCREEN_H in the strip under the picture. false: no such button
enum { TB_PAUSE, TB_STAR };
static bool touch_button(int which, float * x0, float * y0, float * x1, float * y1)
{
    if (!game_touch_pads || (!G.vocal && G.lanes <= 0))
        return false;
    float below = plat_below();
    if (below > 0) {
        // held upright: chips at the top of the strip, the pause on the right, Star Power on the left
        float h = 56, y = SCREEN_H + (PORTRAIT_CHIPS - h) / 2;
        if (which == TB_PAUSE) {
            *x0 = SCREEN_W - PORTRAIT_CROP - 160;
            *x1 = SCREEN_W - PORTRAIT_CROP - 4;
        } else {
            *x0 = PORTRAIT_CROP + 4;
            *x1 = PORTRAIT_CROP + 230;
        }
        *y0 = y;
        *y1 = y + h;
        return true;
    }
    if (G.vocal) {
        // on its side, singing: the notes have the top and the score the left, so both are at the foot, on the right
        *x1 = which == TB_PAUSE ? SCREEN_W - 6 : SCREEN_W - 104;
        *x0 = which == TB_PAUSE ? SCREEN_W - 96 : SCREEN_W - 324;
        *y0 = SCREEN_H - 68, *y1 = SCREEN_H - 6;
        return true;
    }
    // on its side: the pause in the top right corner; Star Power in the top left when strumming (a tap above the
    // pads is the strum then)
    if (which == TB_PAUSE) {
        *x0 = SCREEN_W - 150;
        *x1 = SCREEN_W;
        *y0 = 0;
        *y1 = 84;
        return true;
    }
    if (!strum_now || G.drums)
        return false;
    *x0 = 0;
    *x1 = 170;
    *y0 = 0;
    *y1 = 96;
    return true;
}

static bool on_touch_button(int which, float x, float y)
{
    float x0, y0, x1, y1;
    if (!touch_button(which, &x0, &y0, &x1, &y1))
        return false;
    if (plat_below() <= 0) {
        // on its side the corners reach into the bars beside the picture (a phone wider than it: a thumb going for the
        // corner lands there) and over its top edge
        if (x0 <= 0)
            x0 = -1e9f;
        if (x1 >= SCREEN_W)
            x1 = 1e9f;
        if (y0 <= 0)
            y0 = -1e9f;
    }
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

bool game_touch_button_at(float x, float y)
{
    return on_touch_button(TB_PAUSE, x, y) || on_touch_button(TB_STAR, x, y);
}

static int touch_lane_at(float x, float y)
{
    if (game_touch_pads) {
        if (G.lanes <= 0)
            return -1;
        float below = plat_below();
        if (below > 0) {
            // held upright: the band at the bottom, the pads as on its side (anywhere above them under the picture counts)
            float top = SCREEN_H + below - PORTRAIT_BAND;
            if (y < SCREEN_H + below - PORTRAIT_BAND - 10)
                return -1;
            if (open_bar() && y >= top && y < top + 60)
                return LANE_OPEN;
            // the pad under the finger, else the nearest (a finger just off one's edge, in the gap between hands)
            int best = -1;
            float bd = 1e9f;
            for (int k = 0; k < G.lanes; k++) {
                float x0, x1, t0, r0;
                pad_rect(k, &x0, &x1, &t0, &r0);
                if (x >= x0 && x < x1)
                    return pad_lane(k);
                float d = x < x0 ? x0 - x : x - x1;
                if (d < bd) {
                    bd = d;
                    best = k;
                }
            }
            return best >= 0 && bd < 40 ? pad_lane(best) : -1;
        }
        // fingers: a column each, from the bottom up to 40% of the screen; the open note / the kick the highway's own
        // bottom edge under the cups is no place for: it's the left and right of the columns' line at the top
        if (y < SCREEN_H * 0.4f - 40)
            return -1;
        float ox0, ox1, ot, orr, lx0, lx1;
        pad_rect(0, &ox0, &ox1, &ot, &orr);
        pad_rect(G.lanes - 1, &lx0, &lx1, &ot, &orr);
        if (open_bar() && cfg.touch_frets == 2 && x > SCREEN_W - 300 && y < SCREEN_H * 0.4f && y > SCREEN_H * 0.4f - 40)
            return LANE_OPEN;
        if (open_bar() && cfg.touch_frets != 2 && (x < ox0 - 10 || x > lx1 + 10))
            return LANE_OPEN;
        for (int k = 0; k < G.lanes; k++) {
            float x0, x1, top, reach;
            pad_rect(k, &x0, &x1, &top, &reach);
            if (x >= x0 && x < x1)
                return pad_lane(k);
        }
        // the two hands' gap: whichever pad is nearer (thumbs: the highway between is no pad's)
        if (cfg.touch_frets == 2)
            return -1;
        int best = -1;
        float bd = 1e9f;
        for (int k = 0; k < G.lanes; k++) {
            float x0, x1, top, reach;
            pad_rect(k, &x0, &x1, &top, &reach);
            float d = fabsf((x0 + x1) / 2 - x);
            if (d < bd) {
                bd = d;
                best = k;
            }
        }
        return best < 0 ? -1 : pad_lane(best);
    }
    if (y < SCREEN_H * 0.55f)
        return -1;
    float best = 1e9f;
    int lane = -1;
    for (int l = 0; l < G.lanes; l++) {
        float sx, sy;
        project(lane_x(l), 0, 0, &sx, &sy);
        float d = fabsf(sx - x);
        if (d < best) {
            best = d;
            lane = l;
        }
    }
    float x0, y0, x1, y1;
    project(-1, 0, 0, &x0, &y0);
    project(0, 0, 0, &x1, &y1);
    return best < (x1 - x0) * 0.6f ? lane : -1;
}

// Star Power by tilting: a quick turn of the Vita (about 25 degrees, any way) away from how it's been held. How it's
// been held follows the accelerometer slowly, so drifting into a new grip doesn't count
static bool tilt(const float accel[3])
{
    bool fire = false;
    float a[3] = {accel[0], accel[1], accel[2]};
    float n = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    if (n < 0.6f || n > 1.4f)
        return false;           // shaking: no steady reading of which way is down
    for (int k = 0; k < 3; k++)
        a[k] /= n;
    if (!G.tilt_init) {
        memcpy(G.tilt_base, a, sizeof(a));
        G.tilt_init = true;
    }
    float dot = a[0] * G.tilt_base[0] + a[1] * G.tilt_base[1] + a[2] * G.tilt_base[2];
    float angle = acosf(dot > 1 ? 1 : dot < -1 ? -1 : dot);
    if (G.tilt_armed && angle > 0.42f) {
        fire = true;
        G.tilt_armed = false;
    } else if (angle < 0.2f)
        G.tilt_armed = true;
    float m = 0;
    for (int k = 0; k < 3; k++) {
        G.tilt_base[k] += (a[k] - G.tilt_base[k]) * (1 - powf(1 - 0.015f, G.ustep));
        m += G.tilt_base[k] * G.tilt_base[k];
    }
    m = sqrtf(m);
    for (int k = 0; k < 3; k++)
        G.tilt_base[k] /= m;
    return fire;
}

// both cymbals together: the hi-hat and the crash, unless the chart asks for the two just there
static bool both_cymbals(uint32_t lanes_pressed)
{
    const uint32_t both = 1 << 1 | 1 << 3;
    // together: the second a moment after the first is just two gems played one after the other
    if (!(lanes_pressed & both) || fabs(G.pad_t[1] - G.pad_t[3]) > 0.05)
        return false;
    const Part * p = G.part;
    uint32_t due = 0;
    for (int i = G.first > 8 ? G.first - 8 : 0; i < p->note_count && p->notes[i].time / 1e6 <= G.t + WINDOW; i++)
        if (p->notes[i].time / 1e6 >= G.t - WINDOW)
            due |= p->notes[i].frets;
    return (due & both) != both;
}

// a phrase's grade moves the meter and the run; a run of good ones is the multiplier (x4 at six)
static void update_vocals(void)
{
    float grade, points;
    bool phrase = vox_update(G.t, &grade, &points);
    // YARG's voice-activated Star Power: with the meter half full, a note sung in tune is enough
    if (cfg.sing_sp && !G.sp_active && G.sp >= 0.5f && vox_sung_now())
        activate_sp();
    if (!phrase || G.out)
        return;
    static const char * const words[5] = {"AWFUL", "MESSY", "OK", "STRONG", "AWESOME!"};
    int w = grade >= 1 ? 4 : grade >= 0.8f ? 3 : grade >= 0.6f ? 2 : grade >= 0.1f ? 1 : 0;
    int mult = (1 + G.vox_run / 2 > 4 ? 4 : 1 + G.vox_run / 2) * (G.vocal && G.sp_active ? 2 + (int)gmods.sp_more : 1);
    if (G.vocal)
        points *= (float)board_k();     // (the Tour's pedals: a singer had them on the board and nothing of them in the song)
    G.score += points * mult;
    G.vox_points += points * mult;
    G.vox_graded++;
    G.vox_good += grade >= 0.8f;
    if (G.vocal && points > 0)
        board_paid(points * mult);
    if (grade < 0.8f && G.vocal && gmods.soft_miss && G.vox_run >= 4)
        pedal_lit(PD_REVERB, 0);
    G.vox_run = grade >= 0.8f ? G.vox_run + 1 : G.vocal && gmods.soft_miss ? (G.vox_run > 8 ? 8 : G.vox_run) / 2 * 2 - 2 > 0 ? (G.vox_run > 8 ? 8 : G.vox_run) / 2 * 2 - 2 : 0 : 0;
    if (!G.vocal) {
        // singing along: the instrument keeps the meter and the streak, the voice only adds its points
        // the singer's word shows even with popups off: with two playing, it's the singer's only feedback
        char t[32];
        snprintf(t, sizeof(t), "VOCALS %s", words[w]);
        popup_always(t);
        return;
    }
    if (grade >= 0.6f)
        G.hits++;
    // the mic has no Star Power notes: strong phrases fill the meter
    if (grade >= 0.8f) {
        bool was_ready = G.sp >= 0.5f;
        G.sp = fminf(1, G.sp + 0.125f * gmods.sp_gain_k);
        if (gmods.phrase_pay > 0) {
            const double pay = gmods.phrase_pay * 0.5f * mult;      // (a singer has twice as many phrases to finish)
            G.score += pay;
            pedal_lit(PD_TALKBOX, pay);
            rock_change(0.03f);
        }
        if (!was_ready && G.sp >= 0.5f && !G.sp_active)
            sound_play(res.snd[SND_SP_READY], 0.7f, false);
    }
    G.streak = G.vox_run;
    if (G.streak > G.best_streak)
        G.best_streak = G.streak;
    char t[32];
    if (mult > 1)
        snprintf(t, sizeof(t), "%s  x%d", words[w], mult);
    else
        snprintf(t, sizeof(t), "%s", words[w]);
    popup(t);
    rock_change((grade - 0.6f) * 0.2f);
}

// the drummer's sticks: four clicks up to the first note, when the lead-in has room
static void count_in(void)
{
    const Part * p = G.part;
    if (cfg.no_count_in || G.first >= p->note_count || G.count_done >= 4 || G.second)
        return;
    // the first note of the run: a practice run starts at its stretch, not the song's first note
    double first = p->notes[G.first].time / 1e6;
    double beat = 60.0 / ((chart_quarters(G.chart, first + 0.5) - chart_quarters(G.chart, first)) * 120 + 1e-6);
    double at = first - (4 - G.count_done) * beat;
    if (first - G.start_t > 60 || (G.count_done == 0 && at < G.start_t)) {
        G.count_done = 4;
        return;
    }
    if (G.t >= at) {
        G.count_done++;
        sound_play(res.snd[SND_DRUM_HAT], 0.55f, false);
    }
}

// practice's metronome: a tick on every beat the chart marks, the bar's first louder
static void metronome(void)
{
    if (!practice.on || !cfg.metronome || G.failed)
        return;
    const Chart * c = G.chart;
    bool ticked = false;
    while (G.metro_next < c->beat_count && c->beats[G.metro_next].time / 1e6 <= G.t) {
        const BeatLine * b = &c->beats[G.metro_next++];
        // a frame late is fine; a hitch that skipped several isn't worth a burst of them
        if (!ticked && G.t - b->time / 1e6 < 0.1) {
            sound_play(res.snd[SND_DRUM_HAT], b->kind == 0 ? 0.7f : 0.38f, false);
            ticked = true;
        }
    }
}

static int game_tick(const Pad * pad, uint32_t pressed, const RFrame * rf);
static void activate_sp(void);

// co-op's Star Power each frame: what this one gained or turned on since last frame goes to the other, what the other
// did comes here (one bar between them, as Guitar Hero's band has)
static void coop_sp_tick(void)
{
    static float seen;
    static bool seen_on;
    if (G.t < G.start_t + 0.05) {
        seen = G.sp;
        seen_on = G.sp_active;
    }
    float gained = G.sp - seen;
    if (gained > 0.001f && !(G.sp_active && seen_on && gained < 0.01f))
        coop_send(0, gained);
    if (G.sp_active && !seen_on)
        coop_send(1, 0);
    for (int i = 0; i < coop_in.n; i++) {
        if (coop_in.kind[i] == 0)
            G.sp = fminf(1, G.sp + coop_in.amt[i]);
        else {
            coop_save();                // out: their Star Power brings this one back
            if (!G.sp_active) {
                if (G.sp < 0.5f)
                    G.sp = 0.5f;        // (theirs was enough: the bar's one between them)
                activate_sp();
            }
        }
    }
    coop_in.n = 0;
    seen = G.sp;
    seen_on = G.sp_active;
}

#ifndef __vita__
// tests (GHV_HUMAN=offset_ms,jitter_ms[,seed]): a player on a keyboard, not the bot: the frets go down ahead of each
// note, the strum lands at the note's time plus the offset and a random spread (hammer-ons and taps on the fret
// alone), through the same judging as hands. What a real player's timing does to the engine, measured
static Pad human_pad(const Pad * pad)
{
    Pad h = *pad;
    static int on = -1, off_ms, jit_ms;
    static float * jit;
    static const Part * jp;
    if (on < 0) {
        const char * e = getenv("GHV_HUMAN");
        on = e != NULL;
        unsigned seed = 1;
        if (e)
            sscanf(e, "%d,%d,%u", &off_ms, &jit_ms, &seed);
        srand(seed);
    }
    if (!on || G.drums || G.vocal || !G.part)
        return h;
    const Part * p = G.part;
    if (jp != p) {
        free(jit);
        jit = malloc(sizeof(float) * (size_t)(p->note_count + 1));
        for (int i = 0; i < p->note_count; i++) {
            // a normal-ish spread: the sum of three uniforms
            float r = ((rand() % 1000) + (rand() % 1000) + (rand() % 1000)) / 1500.0f - 1;
            jit[i] = (off_ms + r * jit_ms) / 1000.0f;
        }
        jp = p;
    }
    h.key_frets = 0;
    h.key_strum = 0;
    double now = audio_song_time() - game_audio_offset_ms() / 1000.0;     // (this frame's time, as the judge will have it)
    // the note the hand's on: the last one whose frets have gone down (40 ms ahead, or half way from the one before)
    int cur = -1;
    for (int i = 0; i < p->note_count; i++) {
        double nt = p->notes[i].time / 1e6 + jit[i];
        bool fret_only = p->notes[i].flags & (NOTE_HOPO | NOTE_TAP);
        double prev = i > 0 ? p->notes[i - 1].time / 1e6 + jit[i - 1] : -10;
        double down = fret_only || !cfg.strum ? nt : fmax(nt - 0.04, (prev + nt) / 2);
        if (i > 0 && p->notes[i].time == p->notes[i - 1].time)
            continue;
        if (down > now)
            break;
        cur = i;
        static int strummed = -1;
        if (!fret_only && now >= nt && i > strummed) {
            strummed = i;
            static int alt;
            h.key_strum = (alt++ & 1) ? 1 : 2;
            if (getenv("GHV_JUDGELOG"))
                plat_log("human strum at %.3f for note %d at %.3f", now, i, nt);
        }
    }
    if (!cfg.strum && cur >= 0) {
        // frets alone play: each note pressed at its time (plus the spread), let go before the next
        double nt = p->notes[cur].time / 1e6 + jit[cur];
        int nx = cur + 1;
        while (nx < p->note_count && p->notes[nx].time == p->notes[cur].time)
            nx++;
        double gap = nx < p->note_count ? p->notes[nx].time / 1e6 + jit[nx] - nt : 1;
        double sus = p->notes[cur].len / 1e6;
        if (now < nt || now > nt + fmax(fmin(0.06, gap * 0.5), fmin(sus, gap - 0.02)))
            cur = -1;
    }
    if (cur >= 0) {
        uint32_t fr = 0;
        for (int i = cur; i < p->note_count && p->notes[i].time == p->notes[cur].time; i++)
            fr |= p->notes[i].frets;
        fr = fr & FRET_OPEN ? 0 : (fr & 0x1f);
        if (G.arcade && G.lanes == 4 && !G.drums)
            fr = (fr & 0x03) | ((fr & 0x0c) << 1);     // (4-Lane: chart lanes packed 0..3, keys use fret bits 0,1,3,4)
        h.key_frets = (uint8_t)fr;
    }
    // (Arcade: a note held on under the others' taps stays down)
    for (int k = 0; G.arcade && k < MAX_SUS; k++)
        if (G.sus[k].note >= 0 && G.sus[k].lost_t < 0 && now < G.sus[k].end) {
            uint32_t fr = G.sus[k].frets & 0x1f;
            h.key_frets |= (uint8_t)(G.lanes == 4 ? (fr & 0x03) | ((fr & 0x0c) << 1) : fr);
        }
    return h;
}
#endif

int game_update(const Pad * pad_in, uint32_t pressed)
{
#ifndef __vita__
    Pad hp = human_pad(pad_in);
    const Pad * pad = &hp;
#else
    const Pad * pad = pad_in;
#endif
    if (G.paused || !G.part)
        return GAME_PAUSE;
#ifndef __vita__
    {
        static int tlog = -1;
        if (tlog < 0)
            tlog = getenv("GHV_TLOG") != NULL;
        if (tlog)
            plat_log("tlog %.4f", G.t);     // tests: the song's time each frame, to line shots up with notes
    }
#endif
    if (!G.replaying && duo.on) {
        // the first player's frame (the song, the show), then each other player's notes only
        int r = game_tick(pad, pressed, NULL);
        if (r == GAME_PAUSE)
            return r;
        for (int w = 1; w < duo.players; w++) {
            if (net.on && nin[w].on) {
                net_tick(w);            // (another device's player: their frames, not a pad here)
                continue;
            }
            duo_swap(w);
            int rw = game_tick(&duo.pad[w - 1], duo.pressed[w - 1], NULL);
            duo_swap(w);
            duo.pressed[w - 1] = 0;
            if (rw == GAME_PAUSE)
                return GAME_PAUSE;      // anybody's Start pauses the song
        }
        if (duo_battle_on())
            duo_battle_pass();
        duo_share();
        return r;
    }
    if (!G.replaying)
        return game_tick(pad, pressed, NULL);
    // a replay: every frame it has up to where the song is now, through the same judging (a few at most at once)
    if (pressed & BTN_START)
        return GAME_PAUSE;
    if (G.failed)
        return game_tick(pad, 0, NULL);         // the run failed there: the song winds down as it did
    double now = audio_song_time() - game_audio_offset_ms() / 1000.0;
    const RFrame * f;
    int steps = 0, r = G.replay_last;
    static const Pad none;
    while (steps < 8 && (f = replay_next(now + 0.0005))) {
        r = game_tick(&none, 0, f);
        steps++;
        if (r == GAME_PAUSE)
            r = GAME_PLAYING;
        if (r != GAME_PLAYING)
            break;
    }
    G.replay_last = r;
    return r;
}

// one frame of the song: the pad's, or a replay's frame (rf: its time and what was held, struck, whammied and sung)
// tests (GHV_BOTSLIP="2 10 25 40"): how many notes in a hundred each player's bot lets go by, always the same ones
static bool bot_slips(int i)
{
#ifndef __vita__
    static int pc[DUO_MAX] = {-1};
    if (pc[0] < 0) {
        memset(pc, 0, sizeof(pc));
        if (getenv("GHV_BOTSLIP"))
            sscanf(getenv("GHV_BOTSLIP"), "%d %d %d %d", &pc[0], &pc[1], &pc[2], &pc[3]);
    }
    return pc[G.player_index] && (((uint32_t)i * 2654435761u + (uint32_t)G.player_index * 7919u) >> 9) % 100 < (uint32_t)pc[G.player_index];
#else
    (void)i;
    return false;
#endif
}

static int game_tick(const Pad * pad, uint32_t pressed, const RFrame * rf)
{
    G.t = rf ? rf->t : audio_song_time() - game_audio_offset_ms() / 1000.0;
#ifndef __vita__
    if (getenv("GHV_CLOCKLOG")) {
        static double lt, lw;
        double w = plat_now_us() / 1e6;
        if (lw > 0 && G.t > 0)
            plat_log("CLK %.6f %.6f", G.t - lt, w - lw);
        lt = G.t;
        lw = w;
    }
#endif
    ghost_track();
    if (!G.second)
        sync_keep();                    // (the song's own clock: the first player's)
    if (versus.on && versus.mode == 2 && !rf)
        coop_sp_tick();
#ifndef __vita__
    {
        // tests: GHV_ATTACK=n lands attack n on the player four seconds in (a battle; GHV_BATTLE=1)
        static const Part * tested;
        const char * want = getenv("GHV_ATTACK");
        if (want && battle.on && tested != G.part && G.t > 4) {
            tested = G.part;
            bool bot = G.autoplay;
            G.autoplay = false;             // the broken string sticks even under the bot
            battle_land(atoi(want) % ATK_COUNT);
            G.autoplay = bot;
        }
    }
#endif
    if (battle.on && !G.failed && !battle.result) {
        battle_update();
        if (battle.rock <= 0) {
            // the rival's out: the song's won
            battle.result = 1;
            popup_always("YOU WIN!");
            G.done = true;
            return GAME_DONE;
        }
    }
    if (!rf)
        coop_check();                   // (co-op: the band's meter empty, or the band failed elsewhere)
    // failed: the song winds down like a tape, the board goes red, then the results
    if (G.failed) {
        if (G.fail_frames == 0) {
            sound_play(res.snd[SND_BOO1 + rand() % 3], cfg.crowd_vol * 0.1f, false);
            audio_song_fade(0, FAIL_FRAMES / 60.0f);
        }
        if (++G.fail_frames >= FAIL_FRAMES)
            return GAME_FAILED;
        audio_song_speed(G.song_speed * (1 - 0.7f * G.fail_frames / FAIL_FRAMES));
        return GAME_PLAYING;
    }
    if (pressed & BTN_START)
        return GAME_PAUSE;
    count_in();
    metronome();
    strum_now = cfg.strum || pad->guitar || guitar_plugged();

    // lanes held and newly pressed: buttons, then the touch screen
    uint32_t held = 0, lanes_pressed = 0;
    for (int lane = 0; lane < 6; lane++) {
        int src = lane < G.lanes && lefty_now() ? G.lanes - 1 - lane : lane;
        uint32_t b = play_buttons(src);
        if (pad->buttons & b)
            held |= 1 << lane;
        if (pressed & b)
            lanes_pressed |= 1 << lane;
    }
    {
        // a PC keyboard's frets (lefty turns them as it does the lanes); the open note on Space, the kick on drums
        uint8_t keys_was = G.keys_was;
        uint8_t kf = pad->key_frets;
        if (G.arcade && G.lanes == 4 && !G.drums)        // (Arcade 4-Lane: the keys of green, red, blue, orange)
            kf = (uint8_t)((kf & 0x23) | ((kf >> 1) & 0x0c));
        for (int k = 0; k < 6; k++) {
            if (!(kf & (1u << k)))
                continue;
            int lane = k == 5 ? LANE_OPEN : k < G.lanes && lefty_now() ? G.lanes - 1 - k : k;
            if (k < 5 && k >= G.lanes)
                continue;
            held |= 1u << lane;
            if (!(keys_was & (1u << k)))
                lanes_pressed |= 1u << lane;
        }
        G.keys_was = kf;
    }
    int new_ids[MAX_TOUCH], new_count = 0;
    // a finger landing on the screen above the pads (the highway, the stage; not the pause corner) sets Star Power off:
    // a big place a hand reaches without leaving the frets for a corner
    static int seen_ids[MAX_TOUCH], seen_n;
    bool sp_tap = false, sp_button = false, pause_button = false;
    for (int i = 0; i < pad->ntouch; i++) {
        bool seen = false;
        for (int k = 0; k < seen_n; k++)
            seen |= seen_ids[k] == pad->touch_id[i];
        float tx = pad->touch_x[i], ty = pad->touch_y[i];
        if (seen || !game_touch_pads)
            continue;
        // the buttons as a finger lands on them, whatever the other fingers are holding
        if (on_touch_button(TB_STAR, tx, ty))
            sp_button = true;
        else if (on_touch_button(TB_PAUSE, tx, ty))
            pause_button = true;
#ifndef __vita__
        if (getenv("GHV_TOUCHLOG") && (sp_button || pause_button))
            fprintf(stderr, "touch button %s at %.0f %.0f\n", sp_button ? "star" : "pause", tx, ty);
#endif
        else if (touch_lane_at(tx, ty) < 0 && (plat_below() > 0 ? ty < SCREEN_H : ty < SCREEN_H * 0.4f - 40))
            sp_tap = true;
    }
    if (!G.second) {                    // (the screen's the first player's)
        seen_n = pad->ntouch;
        for (int i = 0; i < pad->ntouch; i++)
            seen_ids[i] = pad->touch_id[i];
    }
    if (pause_button)
        return GAME_PAUSE;
    for (int i = 0; i < pad->ntouch; i++) {
        int lane = touch_lane_at(pad->touch_x[i], pad->touch_y[i]);
#ifndef __vita__
        if (getenv("GHV_TOUCHLOG"))
            fprintf(stderr, "touch %.0f %.0f below %.0f pads %d -> lane %d\n", pad->touch_x[i], pad->touch_y[i], plat_below(), game_touch_pads, lane);
#endif
        if (lane < 0)
            continue;
        held |= 1 << lane;
        bool known = false;
        for (int k = 0; k < G.touch_count; k++)
            if (G.touch_ids[k] == pad->touch_id[i] && G.touch_lane[k] == lane)
                known = true;
        if (!known) {
            lanes_pressed |= 1 << lane;
            if (cfg.haptics && !G.autoplay)
                plat_haptic(cfg.haptics == 2 ? 0.8f : 0.4f, cfg.haptics == 2 ? 22 : 14);  // something to feel
        }
        G.touch_lane[new_count] = lane;
        new_ids[new_count++] = pad->touch_id[i];
    }
    memcpy(G.touch_ids, new_ids, sizeof(new_ids));
    G.touch_count = new_count;

    if (G.autoplay) {
        held = lanes_pressed = 0;
        const Part * p = G.part;
        for (int i = G.first; i < p->note_count && p->notes[i].time / 1e6 <= G.t; i++)
            if (G.state[i] == PENDING && !bot_slips(i))
                lanes_pressed |= p->notes[i].frets & FRET_OPEN ? 1 << LANE_OPEN : p->notes[i].frets;
        held = lanes_pressed;
        for (int k = 0; k < MAX_SUS; k++)
            if (G.sus[k].note >= 0)
                held |= (G.sus[k].frets & 0x1F) | (G.sus[k].frets & FRET_OPEN ? 1 << LANE_OPEN : 0);
        if (G.sp >= 0.5f && !G.sp_active)
            activate_sp();
        if (battle.on && battle.mine_n)
            battle_fire();
    }
    if (battle.on && battle.broken_lane >= 0) {
        // the broken string: its fret does nothing till it's tapped back to life
        uint32_t bit = 1u << battle.broken_lane;
        if ((lanes_pressed & bit) && --battle.broken_left <= 0) {
            battle.broken_lane = -1;
            popup_always("STRING FIXED!");
            sound_play(res.snd[SND_SP_READY], 0.5f, false);
        } else {
            held &= ~bit;
            lanes_pressed &= ~bit;
        }
    }
#ifndef __vita__
    if (getenv("GHV_JUDGELOG") && (pad->key_strum || pad->key_frets)) {
        static int said;
        if (said++ < 5)
            plat_log("tick: strum_now %d drums %d vocal %d auto %d rf %d gf %d keys %02x/%02x", strum_now, G.drums, G.vocal, G.autoplay, rf != NULL, GF.on, pad->key_strum, pad->key_frets);
    }
#endif
    if (GF.on && strum_now && !G.drums && !G.vocal && !G.autoplay && !rf) {
        // Guitar Flash arms frets as they're pressed, and strum_presses doesn't run in this engine: a guitar's strum
        // re-arms the frets held at that moment (nothing held: the open note), or a strum plays nothing at all
        bool fresh = (pad->key_strum & ~G.strum_was) != 0 || (pressed & (BTN_DOWN | BTN_CROSS)) != 0;
        G.strum_was = pad->key_strum;
        if (fresh)
            lanes_pressed |= (held & 0x1f) ? (held & 0x1f) : (1u << LANE_OPEN);
    }
    if (strum_now && !G.drums && !G.vocal && !G.autoplay && !rf && !GF.on)
        lanes_pressed = strum_presses(pad, pressed, lanes_pressed, &held, sp_tap);
    if (rf) {
        held = rf->held;
        lanes_pressed = rf->pressed;
    }
    uint32_t let_go = G.held & ~held;
    G.held = held;
    for (int lane = 0; lane < 6; lane++)
        if (lanes_pressed & (1 << lane))
            G.pad_t[lane] = G.t;

    bool ringing = false;
    for (int k = 0; k < MAX_SUS; k++)
        ringing |= G.sus[k].note >= 0;
    // whammy: the right stick, or a finger rubbing the rear touchpad (a thumb on the frets can't reach the stick). On a
    // phone, the finger holding a ringing note rubbed up and down its pad: there's no bar to push, and no other finger
    // free for one
    float dw;
    int wn = 0, wid[4];
    float wx[4], wy[4];
    if (game_touch_pads && ringing && pad->back_n == 0) {
        uint32_t ring_lanes = 0;
        for (int k = 0; k < MAX_SUS; k++)
            if (G.sus[k].note >= 0)
                ring_lanes |= (G.sus[k].frets & 0x1fu) | (G.sus[k].frets & FRET_OPEN ? 1u << LANE_OPEN : 0);
        for (int i = 0; i < pad->ntouch && wn < 4; i++) {
            int lane = touch_lane_at(pad->touch_x[i], pad->touch_y[i]);
            if (lane >= 0 && (ring_lanes & (1u << lane))) {
                wid[wn] = 1000 + pad->touch_id[i];
                wx[wn] = pad->touch_x[i] / 300.0f;          // (a third of the rear pad's scale: a finger's wiggle
                wy[wn] = pad->touch_y[i] / 300.0f;          // on a pad, half a centimetre, is a rub)
                wn++;
            }
        }
    }
    float bar = wn ? bar_read(&G.bar, pad->rx, pad->ry, wn, wid, wx, wy, ringing, &dw)
                   : bar_read(&G.bar, pad->rx, pad->ry, cfg.no_rear_whammy ? 0 : pad->back_n, pad->back_id, pad->back_xs, pad->back_ys, ringing, &dw);
    {
        // the first long note held on a phone: say how the whammy's done (once a run of the game)
        static bool told;
        if (wn && !told && !G.autoplay && G.t > 2) {
            told = true;
            popup("RUB A HELD NOTE TO WHAMMY");
        }
    }
#ifndef __vita__
    {
        static int wlog = -1;
        if (wlog < 0)
            wlog = getenv("GHV_WHAMMYLOG") != NULL;
        if (wlog && ringing)                // tests: the bar as it's read
            fprintf(stderr, "whammy t%.2f bar %.2f moved %.3f fingers %d\n", G.t, bar, dw, wn);
    }
#endif
    // (its travel is judged over a 60th of a second: a frame's worth at 240 fps is a quarter as far, and the bar had to be
    // shaken four times as hard to count - and to earn Star Power)
    G.dw_sum += dw;
    G.dw_us += G.ustep;
    if (G.dw_us > 0.98f) {
        G.dw_last = G.dw_sum;
        G.dw_sum = G.dw_us = 0;
    }
    dw = G.dw_last;
    if (G.autoplay) {
        bar = 0.5f + 0.5f * sinf((float)G.t * 30);
        dw = 1;
    }
    if (rf) {
        bar = rf->bar;
        dw = rf->dw;
    }
    G.whammy = G.whammy * powf(0.9f, G.ustep) + (dw > 0.02f ? 0.35f * G.ustep : 0);
    if (G.whammy > 1)
        G.whammy = 1;
    // the part's own stem bends while a sustain rings
    G.bend += ((ringing ? (bar > 1 ? 1 : bar) : 0) - G.bend) * (1 - powf(0.5f, G.ustep));
    if (!G.drums)
        audio_stem_bend(G.my_stem, G.bend > 0.003f && !cfg.no_bend && !stem_is_the_song() ? G.bend : 0);

    // Star Power: Select, a quick tilt, or on drums both cymbals at once, as in World Tour
    bool sp_req = (pressed & BTN_SELECT) || sp_button || (G.drums && both_cymbals(lanes_pressed)) ||
                  (sp_tap && !G.autoplay && !(strum_now && !G.drums));
    if (cfg.tilt && pad->has_motion && !rf)
        sp_req |= tilt(pad->accel);
    if (rf)
        sp_req = rf->flags & RF_SP;
    if (sp_req)
        activate_sp();
    // what the mic heard, once for the frame: judged on, and kept
    float heard = -1, loud = 0;
    if (G.sing) {
        if (rf) {
            heard = rf->pitch;
            loud = rf->level;
        } else
            vox_heard(&heard, &loud);
        vox_feed(heard, loud);
    }
    if (!rf) {
        // the replay's frame: everything the judging below goes on
        if (practice.on || battle.on || G.autoplay || (duo.on && !net.on))
            replay_rec_void();          // (two on one device: no replay of one of them)
        RFrame fr = {G.t, (uint8_t)held, (uint8_t)lanes_pressed, (uint8_t)((sp_req ? RF_SP : 0) | (G.sing ? RF_SING : 0)), 0,
                     bar, dw, heard, loud};
        replay_rec_frame(&fr);
        if (versus.on && versus.mode != 1 && !G.second && net.out_n < 256) {
            // played together: this frame to the other device, for this one's highway there. Every one something changes in, and 60 a second of the rest (at
            // 240 frames a second all of them went, four times the messages, and the "last 0.2 s" each carries for a lost one was the last 0.05)
            RFrame o = fr;
            o.flags = (uint8_t)((sp_req ? RF_SP : 0) | (G.sp_active ? RF_SPON : 0));
            o.pitch = -1;
            o.level = G.sp;
            const RFrame * was = &net.sent;
            net.dw += dw;
            if (o.pressed || o.held != was->held || o.flags != was->flags || fabsf(o.bar - was->bar) > 0.06f || o.t < was->t || o.t - was->t > 0.0155) {
                o.dw = net.dw > 1 ? 1 : net.dw;
                o.seq = net.seq = (uint8_t)(net.seq % 255 + 1);
                net.dw = 0;
                net.sent = net.out[net.out_n++] = o;
            }
        }
    }

    if (G.sing)
        update_vocals();
    gf_flags();
    if (!G.vocal) {
        if (GF.on)
            gf_judge(lanes_pressed);
        else
            judge(strum_judged ? 0 : lanes_pressed, let_go);    // (strummed: the note's played, the frets are only flames)
        strum_judged = false;
        update_sustains();
    }
    if (!G.second)
        board_tick();

    // Star Power drains a meter in 32 quarter notes (Flash's by the clock)
    if (G.sp_active && GF.on) {
        G.sp -= GF.sp_rate * (float)fmax(0, G.t - GF.last_t) * gmods.sp_drain;
        G.sp_last_q = chart_quarters(G.chart, G.t);
        if (G.sp <= 0) {
            G.sp = 0;
            G.sp_active = false;
            sound_play(res.snd[SND_SP_RELEASE], 0.7f, false);
        }
    } else if (G.sp_active) {
        double q = chart_quarters(G.chart, G.t);
        if (q > G.sp_last_q)
            G.sp -= (float)(q - G.sp_last_q) * SP_PER_QUARTER * gmods.sp_drain;
        G.sp_last_q = q;
        if (G.sp <= 0) {
            G.sp = 0;
            G.sp_active = false;
            sound_play(res.snd[SND_SP_RELEASE], 0.7f, false);
        }
    }
    crowd_clap();
    GF.last_t = G.t;
    const float us = G.ustep = real_step(&G.ustep_t);
    G.miss_flash *= powf(0.9f, us);
    for (int i = 0; i < SPARKS; i++)
        if (G.spark[i].life > 0) {
            G.spark[i].x += G.spark[i].vx * us;
            G.spark[i].y += (G.spark[i].vy - 0.0045f * us) * us;    // (thrown up, and falling back)
            G.spark[i].z += G.spark[i].vz * us;
            G.spark[i].vy -= 0.009f * us;
            G.spark[i].life -= 0.055f * us;
        }
    if (multiplier() > G.mult_seen) {
        G.mult_pop = 1;
        if (G.t > 0)
            sound_play(res.snd[SND_STAR], 0.3f, false);
    }
    G.mult_seen = multiplier();
    G.mult_pop *= powf(0.88f, us);
    G.sp_flash *= powf(0.93f, us);
    G.hit_pulse *= powf(0.8f, us);
    G.miss_pulse *= powf(0.9f, us);
    G.cheer *= powf(0.985f, us);

    if (practice.on) {
        // the end of the stretch: how it went, and again
        if (G.t > practice.to + 0.6 || audio_song_finished()) {
            // a clear (90% of the notes) speeds the next time through up, when that's asked for
            char t[64] = "";
            int pct = practice.notes ? G.hits * 100 / practice.notes : 100;
            practice.runs++;
            if (pct > practice.best)
                practice.best = pct;
            int speed = (int)(practice.speed * 100 + 0.5f);
            if (practice.ramp && pct >= 90 && speed < practice.target) {
                speed = speed + practice.ramp > practice.target ? practice.target : speed + practice.ramp;
                practice.speed = speed / 100.0f;
                snprintf(t, sizeof(t), "%d%%  SPEED UP %d%%", pct, speed);
            } else if (practice.notes)
                snprintf(t, sizeof(t), "%d%%  (%d / %d)", pct, G.hits, practice.notes);
            plat_log("practice: run %d, %d%% of %d notes, next at %d%%, %.1f s of song", practice.runs, pct, practice.notes,
                     speed, practice.to - practice.from);
            reset_play();
            // the result of a run is the point of practice: it shows even with popups off
            popup_always(t);
        }
        return GAME_PLAYING;
    }
    double end = G.last_note_end + 1.5;
    if ((G.t > end && (audio_song_finished() || G.t > G.song->length_ms / 1000.0 + 0.5)) ||
        (audio_song_finished() && G.t > G.last_note_end)) {
        G.done = true;
        return GAME_DONE;
    }
    return GAME_PLAYING;
}

// ---------------------------------------------------------------------------------------------------------- drawing

static uint32_t board_col(float z, float lift)
{
    // measured off World Tour's neck: its art at about 80%, 60% at the far end
    float d = z < 0 ? 0 : z / Z_FAR, v = 205 - 60 * d + lift * 0.6f;
    v = v > 255 ? 255 : v;
    if (G.sp_active)
        return RGBA((int)(v * 0.64f), (int)(v * 0.85f), (int)(v * 1.15f > 255 ? 255 : v * 1.15f), 255);
    return RGBA((int)v, (int)v, (int)v, 255);
}

// the rails: silver, glowing blue with Star Power ready or on, red on a miss. Drawn after the board (so they are whole,
// not half covered by its edge) and after the multiplier's lamps (game_draw draws those first: the rope lies over them,
// "on top of the lamps and the lamps under" - the user). Moved a little inwards ("moved like half an inch to the left")
static double bar_seen = -1e9;          // when Stage Tour's bar was last drawn along the board's edges, and how far up it goes (st_bar)
static float bar_top;
static void draw_rails(void)
{
    const Sprite * rail = atlas_get(res.game, "rail");
    uint32_t rc = RGBA(225, 225, 235, 255);
    if (G.sp_active)
        rc = RGBA(120, 210, 255, 255);
    else if (G.sp >= 0.5f)
        rc = RGBA(170, 220, 255, 255);
    if (G.miss_flash > 0.05f && cfg.flashes < 2) {
        int k = (int)(G.miss_flash * (cfg.flashes ? 80 : 200));
        rc = RGBA(225, 225 - k, 235 - k, 255);
    }
    // (where Stage Tour's bar is - from the screen's foot to its meters' tops - that's the board's edge: the old line under it showed through as a white
    // stripe. Its colours go on the bar's bevel: st_bar)
    const float from = plat_now_us() / 1e6 - bar_seen < 0.2 && !G.vocal ? bar_top : Z_NEAR;        // (by the clock: several players' songs aren't at one moment)
    for (int side = -1; side <= 1; side += 2) {
        float x = side * (HALF_W - 0.03f);
        if (from <= Z_NEAR)
            strip(x - 0.07f, x + 0.07f, 0.01f, rail, rc);
        else
            for (int i = 0; i < 5; i++) {
                const float z0 = i ? Z_FAR * (0.5f + 0.1f * i) : from, z1 = Z_FAR * (0.6f + 0.1f * i);
                if (z1 > from)
                    flat(x - 0.07f, x + 0.07f, fmaxf(z0, from), z1, 0.01f, rail, 0, 1, with_alpha(rc, i ? fade(fmaxf(z0, from)) : 1), with_alpha(rc, i ? fade(z1) : 1));
            }
    }
}

// Star Power: lightning running along both rails, as World Tour's highway crackles with it - jagged bolts over
// stretches of each rail, struck again fourteen times a second, a blue glow round a white core, dying into the distance.
// On the rails only (never over the notes); gentler with Flashes reduced, none with them off
// a bolt through n points as one soft ribbon turned to the lens, w wide (0 at its end when it tapers), each point's own strength in f. Its sides are worked
// out at the points: drawn stretch by stretch, every bend had a dark wedge out of its glow on one side and a bright one on the other
static void rail_ribbon(const Sprite * glow, const float eye[3], const float (*p)[3], const float * f, int n, int step, float w, bool taper, uint32_t rgb, float a)
{
    const float vm = (glow->v0 + glow->v1) * 0.5f;
    const float uv[4][2] = {{glow->u0, vm}, {glow->u1, vm}, {glow->u1, vm}, {glow->u0, vm}};
    float was[2][3] = {{0}};
    uint32_t wc = 0;
    for (int i = 0; i < n; i += step) {
        const float * b = p[i >= step ? i - step : 0], * z = p[i + step < n ? i + step : n - 1];
        const float d[3] = {z[0] - b[0], z[1] - b[1], z[2] - b[2]}, v[3] = {p[i][0] - eye[0], p[i][1] - eye[1], p[i][2] - eye[2]};
        float sd[3] = {d[1] * v[2] - d[2] * v[1], d[2] * v[0] - d[0] * v[2], d[0] * v[1] - d[1] * v[0]};
        const float l = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]), h = l > 1e-6f ? w * (taper ? 1 - 0.8f * i / (n - 1) : 1) * 0.5f / l : 0;
        const float k = f[i] * a;
        const uint32_t c = (rgb & 0xffffffu) | (uint32_t)(255 * (k < 0 ? 0 : k > 1 ? 1 : k)) << 24;
        float now[2][3];
        for (int q = 0; q < 3; q++)
            now[0][q] = p[i][q] - sd[q] * h, now[1][q] = p[i][q] + sd[q] * h;
        if (i) {
            const float q[4][3] = {{was[0][0], was[0][1], was[0][2]}, {was[1][0], was[1][1], was[1][2]}, {now[1][0], now[1][1], now[1][2]}, {now[0][0], now[0][1], now[0][2]}};
            const uint32_t cc[4] = {wc, wc, c, c};
            gfx_quad(q, uv, cc);
        }
        memcpy(was, now, sizeof(was));
        wc = c;
    }
}

// a round light on the rail, turned to the lens
static void rail_flare(const Sprite * glow, const float eye[3], const float at[3], float r, uint32_t c)
{
    const float v[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]}, l = sqrtf(v[0] * v[0] + v[2] * v[2]);
    if (l < 1e-3f)
        return;
    const float x = v[2] / l * r, z = -v[0] / l * r;
    const float q[4][3] = {{at[0] - x, at[1] + r, at[2] - z}, {at[0] + x, at[1] + r, at[2] + z}, {at[0] + x, at[1] - r, at[2] + z}, {at[0] - x, at[1] - r, at[2] - z}};
    const float uv[4][2] = {{glow->u0, glow->v0}, {glow->u1, glow->v0}, {glow->u1, glow->v1}, {glow->u0, glow->v1}};
    const uint32_t cc[4] = {c, c, c, c};
    gfx_quad(q, uv, cc);
}

static void draw_rail_lightning(void)
{
    if (!G.sp_active || cfg.flashes >= 2)
        return;
#ifndef __vita__
    if (getenv("GHV_NORAILBOLTS"))
        return;                         // (tests)
#endif
    const Sprite * glow = atlas_get(res.game, "glow");
    if (!glow)
        return;
    const float k_all = cfg.flashes ? 0.55f : 1;
    uint32_t frame = (uint32_t)(G.t * 60);
    // On the beat (reworked with the stage's: eight bolts struck fourteen times a second and the rails lit end to
    // end all the time were a white blur over the board): one strike a side each beat, two on the bar's first, gone in
    // about a fifth of a second; the rails' glow swelling with it and settling between
    double bq = G.t > 0 ? chart_quarters(G.chart, G.t) : G.t * 2, bb = floor(bq);
    float spb = 0.5f;
    {
        double b2 = G.t > 0 ? chart_quarters(G.chart, G.t + 0.1) : (G.t + 0.1) * 2;
        if (b2 - bq > 1e-3)
            spb = (float)(0.1 / (b2 - bq));
    }
    float beat_age = (float)((bq - bb) * spb), beat_env = beat_age < 0.035f ? 1 : expf(-(beat_age - 0.035f) / 0.07f);
    bool downbeat = (((int)bb % 4) + 4) % 4 == 0;
    uint32_t tick = (uint32_t)(int)bb;
    gfx_blend(BLEND_ADD);
    gfx_tex(glow->tex);
    enum { NP = 17 };
    // (the lens, in the highway's own axes)
    float eye[3];
    for (int c = 0; c < 3; c++)
        eye[c] = -(G.view[c * 4] * G.view[12] + G.view[c * 4 + 1] * G.view[13] + G.view[c * 4 + 2] * G.view[14]);
    float span = Z_FAR - Z_NEAR;
    for (int side = -1; side <= 1; side += 2) {
        // the rail itself charged: a blue glow all along it, breathing with the crackle
        {
            float x0 = side * (HALF_W - 0.03f), pulse = (0.3f + 0.7f * beat_env) * (0.85f + 0.15f * tesla_rand(tesla_hash(frame * 7u + (uint32_t)side + 9u)));
            float r[9][3], f[9];
            for (int i = 0; i < 9; i++)
                r[i][0] = x0, r[i][1] = 0.03f, r[i][2] = Z_NEAR + span * i / 8, f[i] = fade(r[i][2]) * pulse * k_all;
            rail_ribbon(glow, eye, (const float (*)[3])r, f, 9, 1, 0.6f, false, RGBA(50, 110, 255, 0), 0.47f);
            rail_ribbon(glow, eye, (const float (*)[3])r, f, 9, 1, 0.12f, false, RGBA(180, 220, 255, 0), 0.78f);
        }
        for (int b = 0; b < (downbeat ? 2 : 1) && beat_env > 0.05f; b++) {
            // (the shape of a strike holds, wriggling, and it strikes again another way seventy thousandths of a second later: a new one every
            // frame was a white fizz)
            uint32_t seed = tesla_hash(tick * 131u + (uint32_t)(side + 2) * 977u + (uint32_t)b * 7919u);
            const uint32_t again = (uint32_t)(beat_age / 0.07f);
            float za = Z_NEAR + span * 0.6f * tesla_rand(seed), zb = za + span * (0.2f + 0.4f * tesla_rand(seed ^ 0x51u));
            if (zb > Z_NEAR + span * 0.97f)
                zb = Z_NEAR + span * 0.97f;
            float x0 = side * (HALF_W - 0.03f), pts[NP][3];
            for (int i = 0; i < NP; i++)
                pts[i][0] = x0, pts[i][1] = 0.03f, pts[i][2] = za + (zb - za) * i / (NP - 1);
            // the bolt's kinks: each middle pushed out and up, half as far each time; an arc that leaps off the rail, high in its middle
            float amp = 0.5f;
            const uint32_t ks = seed ^ (again * 2654435761u), live = tesla_hash(frame * 40503u + seed);
            for (int step = (NP - 1) / 2; step >= 1; step /= 2, amp *= 0.55f)
                for (int i = step; i < NP - 1; i += step * 2) {
                    uint32_t h = ks + (uint32_t)i * 40503u;
                    // (outward and up only: never in over the notes)
                    float mid = (pts[i - step][0] + pts[(i + step) < NP ? i + step : NP - 1][0]) * 0.5f;
                    pts[i][0] = mid + (tesla_rand(h) - 0.25f + 0.16f * (tesla_rand(h ^ live) - 0.5f)) * 2 * amp * (float)side;
                    if ((pts[i][0] - x0) * side < -0.04f)
                        pts[i][0] = x0 - 0.04f * side;
                    float midy = (pts[i - step][1] + pts[(i + step) < NP ? i + step : NP - 1][1]) * 0.5f;
                    pts[i][1] = midy + fabsf(tesla_rand(h ^ 0x9e37u) - 0.3f + 0.12f * (tesla_rand(h ^ live ^ 0x77u) - 0.5f)) * 2 * amp;
                }
            // struck: the first frames after it lands brightest and widest, then it crackles down until the next
            float strike = 1 + 0.5f * beat_env;
            float fl = (0.75f + 0.25f * tesla_rand(live ^ 0xabcu)) * k_all * beat_env;
            float f[NP];
            for (int i = 0; i < NP; i++)
                f[i] = fade(pts[i][2]) * fl;
            rail_ribbon(glow, eye, (const float (*)[3])pts, f, NP, 4, 1.15f * strike, false, RGBA(50, 100, 255, 0), 0.42f);
            rail_ribbon(glow, eye, (const float (*)[3])pts, f, NP, 1, 0.24f * strike, false, RGBA(140, 196, 255, 0), 0.85f);
            rail_ribbon(glow, eye, (const float (*)[3])pts, f, NP, 1, 0.075f, false, RGBA(255, 255, 255, 0), 1);
            // where it leaves the rail and where it's back on it
            for (int e = 0; e < NP; e += NP - 1) {
                rail_flare(glow, eye, pts[e], 0.55f * strike, RGBA(90, 150, 255, (int)(190 * fminf(1, f[e]))));
                rail_flare(glow, eye, pts[e], 0.17f, RGBA(255, 255, 255, (int)(230 * fminf(1, f[e]))));
            }
            // a fork off it: from a kink, a few jagged steps further out and up
            for (int fk = 0; fk < 2; fk++) {
                uint32_t h = ks ^ (0x7f4a7c15u * (uint32_t)(fk + 1));
                int at = 3 + (int)(tesla_rand(h) * (NP - 6));
                float p[6][3], g[6];
                memcpy(p[0], pts[at], sizeof(p[0]));
                g[0] = f[at] * 0.9f;
                const float along = (tesla_rand(h ^ 0x31u) - 0.5f) * 0.5f;      // (on its own way, not to and fro)
                for (int st = 0; st < 5; st++) {
                    uint32_t hh = h + (uint32_t)st * 2246822519u;
                    p[st + 1][0] = p[st][0] + side * (0.07f + 0.2f * tesla_rand(hh)), p[st + 1][1] = p[st][1] + 0.03f + 0.2f * tesla_rand(hh ^ 0x55u);
                    p[st + 1][2] = p[st][2] + along + (tesla_rand(hh ^ 0x99u) - 0.5f) * 0.36f;
                    g[st + 1] = g[0] * (1 - (st + 1) / 5.0f);
                }
                rail_ribbon(glow, eye, (const float (*)[3])p, g, 6, 1, 0.3f, true, RGBA(80, 140, 255, 0), 0.5f);
                rail_ribbon(glow, eye, (const float (*)[3])p, g, 6, 1, 0.055f, true, RGBA(235, 245, 255, 0), 1);
            }
        }
    }
    gfx_blend(BLEND_ALPHA);
}

static void draw_highway(void)
{
    const Sprite hw = sprite_whole(G.highway);
    float t = (float)draw_now();     // on Flash's 24 fps clock when Note motion asks for it
    // the board, scrolling; 10.6 units per repeat keeps the picture's shape on a 5.24-wide board
    float rep = 10.6f, off = t * (float)G.speed / rep;
    // the art sits back so the notes read: brighter near the strikeline, deeper in the distance, a soft lift on each beat
    double beat = G.t > 0 ? chart_quarters(G.chart, G.t) : 0;
    float lift = 22 * expf(-(float)(beat - floor(beat)) * 5);
    gfx_blend(BLEND_ALPHA);
    const float solid = cfg.highway_alpha / 10.0f;
    const int seg = 6;
    for (int i = 0; i < seg; i++) {
        float z0 = Z_NEAR + (Z_FAR - Z_NEAR) * i / seg, z1 = Z_NEAR + (Z_FAR - Z_NEAR) * (i + 1) / seg;
        float v0 = -(z0 / rep + off), v1 = -(z1 / rep + off);
        gfx_tex(G.highway);
        const float p[4][3] = {{-HALF_W, 0, z0}, {HALF_W, 0, z0}, {HALF_W, 0, z1}, {-HALF_W, 0, z1}};
        const float uv[4][2] = {{1, v0}, {0, v0}, {0, v1}, {1, v1}};
        uint32_t b0 = board_col(z0, lift), b1 = board_col(z1, lift);
        const uint32_t c[4] = {with_alpha(b0, fade(z0) * solid), with_alpha(b0, fade(z0) * solid),
                               with_alpha(b1, fade(z1) * solid), with_alpha(b1, fade(z1) * solid)};
        gfx_quad(p, uv, c);
    }
    (void)hw;
    // beat lines
    const Sprite * bar_l = atlas_get(res.game, "bar_large"), * bar_m = atlas_get(res.game, "bar_med");
    const Chart * c = G.chart;
    int lo = 0, hi = c->beat_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (c->beats[mid].time / 1e6 < t - 0.3)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (int i = lo; i < c->beat_count; i++) {
        float z = time_z(c->beats[i].time / 1e6);
        if (z > Z_FAR)
            break;
        bool measure = c->beats[i].kind == 0;
        // World Tour's footage: thin pale grey lines rail to rail, the measure's the brighter (the purple bars in the
        // footage are the bass's open notes, not beat lines); the classic look's are wider silver ones
        bool classic = cfg.camera == 3;
        float d = classic ? (measure ? 0.26f : 0.13f) : measure ? 0.07f : 0.045f;
        uint32_t col = with_alpha(classic ? (measure ? RGBA(235, 235, 245, 255) : RGBA(190, 185, 200, 170))
                                          : measure ? RGBA(215, 210, 225, 230) : RGBA(170, 165, 185, 140), fade(z));
        flat(-HALF_W + 0.05f, HALF_W - 0.05f, z - d / 2, z + d / 2, 0.005f, measure ? bar_l : bar_m, 0, 1, col, col);
    }
    draw_hit_window();
    // the strings: coiled wire hooked on the back of each cup, fading off up the neck; a struck one rings in its colour
    const Sprite * wire = atlas_get(res.game, "string");
    for (int l = 0; l < G.lanes; l++) {
        float x = lane_x(l);
        double since = G.t - G.flame_t[l];
        float ring = since >= 0 && since < 0.25 ? 1 - (float)since / 0.25f : 0;
        uint32_t c0 = ring > 0 ? lane_colour[lane_art(l)] : RGBA(235, 232, 240, 255);
        // thin wound steel as in the footage, the coil tight, gone by the far end of the neck
        const float seg = 0.24f, start = 0.3f, end = 8.4f, half = 0.034f + ring * 0.016f;
        for (float z = start; z < end; z += seg) {
            float a0 = 1 - (z - start) / (end - start), a1 = 1 - (z + seg - start) / (end - start);
            flat(x - half, x + half, z, z + seg, 0.008f, wire, 0, 1, with_alpha(c0, a0), with_alpha(c0, a1));
        }
    }
    // (the rails are drawn after the board, over the lamps: see draw_rails)
    draw_rails();
    draw_rail_lightning();
    // (no bar in front of the cups: World Tour's highway ends at them; the classic look keeps its silver bar)
    if (cfg.camera == 3) {
        uint32_t bar_c = G.sp_active ? RGBA(150, 220, 255, 255) : RGBA(235, 235, 245, 255);
        flat(-HALF_W + 0.1f, HALF_W - 0.1f, -0.5f, -0.34f, 0.012f, bar_l, 0, 1, bar_c, bar_c);
    }
}

// tests (GHV_OLDFX): the hit flames and held sustains as they were
static bool old_fx(void)
{
#ifndef __vita__
    static int on = -1;
    if (on < 0)
        on = getenv("GHV_OLDFX") != NULL;
    return on;
#else
    return false;
#endif
}

static void draw_sustains(void)
{
    const Part * p = G.part;
    float t = (float)G.t;
    for (int i = G.first > 8 ? G.first - 8 : 0; i < p->note_count; i++) {
        const Note * n = &p->notes[i];
        float z_start = note_z(n->time / 1e6);
        if (z_start > Z_FAR)
            break;
        if (!n->len)
            continue;
        float z_end = note_z((n->time + (double)n->len) / 1e6);
        if (z_end < 0)
            continue;
        bool active = false;
        for (int k = 0; k < MAX_SUS; k++)
            if (G.sus[k].note == i)
                active = true;
        if (G.state[i] == HIT && !active)
            continue;           // let go: the rest of it is gone
        float z0 = z_start < 0 && active ? 0 : z_start;
        if (z_end > Z_FAR)
            z_end = Z_FAR;
        bool dead = G.state[i] == MISSED;
        // the last of it fades out (it was cut off square)
        const float z_true = note_z((n->time + (double)n->len) / 1e6), tip = old_fx() ? 0.0001f : fminf(0.3f, (z_true - z_start) * 0.4f);
        for (int l = 0; l < 6; l++) {
            if (!(n->frets & (1 << l)))
                continue;
            bool open = l == LANE_OPEN;
            float x = open ? 0 : lane_x(l), w = open ? 1.6f : 0.13f;
            uint32_t col = open ? lane_colour[6] : lane_colour[lane_art(l)];
            if (G.sp_active || (G.phrase[i] >= 0 && G.phrase_ok[G.phrase[i]]))
                col = lane_colour[5];
            if (dead)
                col = RGBA(100, 100, 110, 200);
            uint32_t glow_c = col;
            bool core = !dead && active && !old_fx();
            if (core) {
                // held: its own colour, a little lifted, with a thin white-hot line down it (half white all over, an
                // orange one was beige)
                int cr = col & 0xFF, cg = col >> 8 & 0xFF, cb = col >> 16 & 0xFF;
                col = RGBA(cr + (255 - cr) / 7, cg + (255 - cg) / 7, cb + (255 - cb) / 7, 255);
            } else if (!dead && active)
                col = RGBA(((col & 0xFF) + 255) / 2, (((col >> 8) & 0xFF) + 255) / 2, (((col >> 16) & 0xFF) + 255) / 2, 255);
            // whammy shakes it
            if (active) {
                // a held note burns: a wide glow round the beam, breathing with the song's beat, in the note's own colour
                float breath = 0.32f + 0.1f * sinf(t * 14);
                float gw = 3.2f;
                gfx_blend(BLEND_ADD);
                flat(x - w * gw, x + w * gw, z0, z_end, 0.011f, atlas_get(res.game, "glow"), 0, 1,
                     with_alpha(glow_c, breath), with_alpha(glow_c, breath));
                gfx_blend(BLEND_ALPHA);
                w *= 1.3f;
            }
            int pieces = active ? 48 : !old_fx() && z_end > z_true - tip ? 2 : 1;     // (a smooth wave: each piece's two ends on it, many pieces)
            float amp = active && !cfg.no_wobble ? 0.03f + G.whammy * 0.12f : 0;
            const Sprite * beam = atlas_get(res.game, "sustain");
            for (int s = 0; s < pieces; s++) {
                float za = z0 + (z_end - z0) * s / pieces, zb = z0 + (z_end - z0) * (s + 1) / pieces;
                if (pieces == 2) {
                    const float zm = fmaxf(z0, z_true - tip);
                    za = s ? zm : z0, zb = s ? z_end : zm;
                }
                const float fa = fade(za) * fminf(1, fmaxf(0, (z_true - za) / tip)), fb = fade(zb) * fminf(1, fmaxf(0, (z_true - zb) / tip));
                // (each end on the wave: a piece shifted whole made the held line a stepped zigzag of dashes)
                float wa = amp * sinf(za * 2.6f + t * 25), wb = amp * sinf(zb * 2.6f + t * 25);
                gfx_tex(beam ? beam->tex : NULL);
                {
                    float su0 = beam ? beam->u0 : 0, su1 = beam ? beam->u1 : 1, sv0 = beam ? beam->v0 : 0, sv1 = beam ? beam->v1 : 1;
                    const float pq[4][3] = {{x - w + wa, 0.012f, za}, {x + w + wa, 0.012f, za}, {x + w + wb, 0.012f, zb}, {x - w + wb, 0.012f, zb}};
                    const float uv[4][2] = {{su0, sv0}, {su1, sv0}, {su1, sv1}, {su0, sv1}};
                    const uint32_t cq[4] = {with_alpha(col, fa), with_alpha(col, fa), with_alpha(col, fb), with_alpha(col, fb)};
                    gfx_quad(pq, uv, cq);
                    if (core) {
                        const float h = w * 0.42f;
                        const float pc[4][3] = {{x - h + wa, 0.0125f, za}, {x + h + wa, 0.0125f, za}, {x + h + wb, 0.0125f, zb}, {x - h + wb, 0.0125f, zb}};
                        const uint32_t ca = with_alpha(WHITE, 0.8f * fa), cb = with_alpha(WHITE, 0.8f * fb);
                        const uint32_t cc[4] = {ca, ca, cb, cb};
                        gfx_quad(pc, uv, cc);
                    }
                }
            }
        }
    }
}

static void draw_zones(void)
{
    float half = fabsf(lane_x(1) - lane_x(0)) * 0.46f;
    for (int i = 0; i < G.gap_count + G.roll_count; i++) {
        const Zone * s = i < G.gap_count ? &G.gaps[i] : &G.rolls[i - G.gap_count];
        float z0 = time_z(s->from), z1 = time_z(s->to);
        z0 = z0 < 0 ? 0 : z0;
        z1 = z1 > Z_FAR ? Z_FAR : z1;
        if (z1 <= z0)
            continue;
        bool wide = s->lane < 0 || s->lane == LANE_OPEN;
        float x = wide ? 0 : lane_x(s->lane), w = wide ? HALF_W : half;
        uint32_t c = s->lane < 0 ? RGBA(70, 255, 150, 54) : ALPHA(lane_colour[wide ? 6 : lane_art(s->lane)], 84);
        flat(x - w, x + w, z0, z1, 0.008f, NULL, 0, 1, with_alpha(c, fade(z0)), with_alpha(c, fade(z1)));
    }
}

static void lay(float x, float y, float z, float w, float d, const Sprite * s, uint32_t c);
static void lay_cup(float x, float y, float z, float w, float d, const Sprite * s, uint32_t c);

static void draw_cups(bool caps)
{
    const float cw = 1.02f, cup_d = 0.84f;        // 128x64 art lying on the neck: 2.9 to 1 on the screen, as World Tour's
    for (int l = 0; l < G.lanes; l++) {
        char name[16];
        float x = lane_x(l);
        if (!caps) {
            snprintf(name, sizeof(name), "%s_%d", cfg.cup_skin ? "cupdeep" : "cup", lane_art(l));
            lay_cup(x, 0.015f, 0, cw, cup_d, atlas_get(res.game, name), WHITE);
        } else if (G.held & (1 << l)) {
            // held, the cap stands in the cup, centred on it, raised a little
            snprintf(name, sizeof(name), "cap_%d", lane_art(l));
            lay(x, 0.09f, 0, cw * 0.9f, cup_d * 0.9f, atlas_get(res.game, name), WHITE);
        }
    }
    // the open note's bar lights across the cups
    if (caps && (G.held & (1 << LANE_OPEN))) {
        gfx_blend(BLEND_ADD);
        board(0, 0.05f, -0.02f, 5.2f, 0.4f, atlas_get(res.game, "glow"), 0, 0, 1, 1, with_alpha(lane_colour[6], 0.5f));
        gfx_blend(BLEND_ALPHA);
    }
}

// a note or cup lying on the neck: the art's foot nearest you, so the perspective turns it as it does the lanes. Off in
// Options, they stand facing you
static void lay(float x, float y, float z, float w, float d, const Sprite * s, uint32_t c)
{
    if (!cfg.flat_notes) {
        board(x, y, z - d * 0.25f, w, d * 0.5f, s, 0, 0, 1, 1, c);
        return;
    }
    flat(x + w / 2, x - w / 2, z - d / 2, z + d / 2, y, s, 1, 0, c, c);
}

// a strikeline cup without the arch (World Tour's string hook) its art has across the top: lying on the neck or
// standing, that arch never sat square over the cup. The art's top 27% goes and the cup keeps its own size
static void lay_cup(float x, float y, float z, float w, float d, const Sprite * s, uint32_t c)
{
    const float cut = 0.27f;
    if (!cfg.flat_notes) {
        board(x, y, z - d * 0.25f, w, d * 0.5f * (1 - cut), s, 0, cut, 1, 1, c);
        return;
    }
    flat(x + w / 2, x - w / 2, z - d / 2, z - d / 2 + d * (1 - cut), y, s, 1, cut, c, c);
}

static void lay_gem(float x, float y, float z, float w, float d, const Sprite * s, uint32_t c)
{
    // square in its lane, like the cups: the old depth spread pulled each gem's far edge (the button's white cap)
    // towards the middle of the screen, so only the middle lane's cap sat centered on its gem
    lay(x, y, z, w, d, s, c);
}

static void draw_gems(void)
{
    const Part * p = G.part;
    double t = draw_now();          // the notes step on Flash's 24 fps clock when Note motion asks for it
    static const char * kinds[3] = {"normal", "hopo", "tap"};
    // the furthest visible note, then back towards the strikeline (far ones first)
    int last = G.first;
    while (last < p->note_count && (p->notes[last].time / 1e6 - t) * G.speed <= Z_FAR)
        last++;
    int start = G.first > 16 ? G.first - 16 : 0;
    int star_frame = (int)(G.t * 10) & 7;
    for (int i = last - 1; i >= start; i--) {
        const Note * n = &p->notes[i];
        if (G.state[i] == HIT)
            continue;
        const float z = note_z(n->time / 1e6);
        if (z < Z_NEAR + 0.3f)
            continue;
        float a = fade(z);
        if (G.state[i] == MISSED)
            a *= 0.55f;
        else if (cfg.vanish || (battle.on && G.t < battle.blackout_until))
            a *= clamp01((z - 2.2f) / 1.6f);    // gone before the strikeline: play it from memory
        else if (battle.on && G.t < battle.amp_until && fmod(G.t + z * 0.05, 0.22) < 0.08)
            a *= 0.15f;                         // the amp's overloaded: the gems flicker
        int kind = G.drums || G.arcade ? 0 : n->flags & NOTE_TAP ? 2 : n->flags & NOTE_HOPO ? 1 : 0;   // (Arcade: every note a button's, drawn whole)
        bool star = G.phrase[i] >= 0 && G.phrase_ok[G.phrase[i]];
        uint32_t col_all = with_alpha(WHITE, a), col = col_all;
        char name[32];
        if (n->frets & FRET_OPEN) {
            snprintf(name, sizeof(name), "%s_%s", G.sp_active || star ? "opensp" : "open", kinds[kind]);
            board(0, 0, z, 4.9f, 0.62f, atlas_get(res.game, name), 0, 0, 1, 1, col);
            if (n->frets == FRET_OPEN)
                continue;       // on drums the kick comes with pads
        }
        // a phone's pads: in a chord of three or more any two play it, so the notes between its ends are drawn see-through
        // (nobody needs three fingers, and the picture says so)
        int lo_l = -1, hi_l = -1;
        bool two_do = game_touch_pads && !G.drums && frets_count(n->frets & 0x1f) >= 3;
        for (int l = 0; two_do && l < G.lanes; l++)
            if (n->frets & (1 << l)) {
                if (lo_l < 0)
                    lo_l = l;
                hi_l = l;
            }
        for (int l = 0; l < G.lanes; l++) {
            if (!(n->frets & (1 << l)))
                continue;
            // Star Power's own cyan, for a phrase still in earn and while it burns: the beams below already are
            int c = G.sp_active || star ? 5 : lane_art(l);
            uint32_t col = col_all;
            if (two_do && l != lo_l && l != hi_l)
                col = with_alpha(col_all, a * 0.4f);
            // a cymbal lies wide and flat, its dome lit, so it can be told from a drum at a glance
            bool cym = G.drums && G.chart->version >= 2 && lane_cymbal(l, n->flags);
            const char * look = cym ? kinds[1] : kinds[kind];
            float gw = cym ? 1.2f : 1.04f, gh = cym ? 0.4f : 0.48f;
            // drums: an accent stands out big and lit, a ghost note's small and faint. Any hit plays them: buttons have
            // no velocity
            bool accent = G.drums && (n->flags & NOTE_HOPO), ghost = G.drums && (n->flags & NOTE_TAP);
            if (accent || ghost) {
                gw *= accent ? 1.24f : 0.76f;
                gh *= accent ? 1.24f : 0.76f;
            }
            if (star)
                snprintf(name, sizeof(name), "star_%s_%d_%d", look, c, star_frame);
            else
                snprintf(name, sizeof(name), "gem_%s_%d", look, c);
            // a soft shadow lifts the gem off the board art; a touch larger than before
            const Sprite * gem = atlas_get(res.game, name);
            static const float sizes[3] = {0.9f, 1, 1.14f};
            float k = sizes[cfg.note_size];
            gw *= k;
            gh *= k;
            lay_gem(lane_x(l), 0.012f, z - 0.05f, gw * 1.08f, gh * 2.2f, gem, with_alpha(RGBA(0, 0, 0, 255), a * 0.45f));
            lay_gem(lane_x(l), 0.02f, z, gw, gh * 2.1f, gem, ghost ? with_alpha(WHITE, a * 0.7f) : col);
            if (accent) {
                gfx_blend(BLEND_ADD);
                board(lane_x(l), 0, z, gw * 1.3f, gh * 1.5f, atlas_get(res.game, "glow"), 0, 0, 1, 1, with_alpha(WHITE, a * 0.55f));
                gfx_blend(BLEND_ALPHA);
            }
            if (star && !G.drums && z < 7 && !cfg.light_fx) {
                // a Star Power note glitters: a halo and a few twinkles trailing behind it up the neck
                const Sprite * dot = atlas_get(res.game, "glow");
                gfx_blend(BLEND_ADD);
                board(lane_x(l), 0.01f, z, gw * 1.6f, gh * 2.2f, dot, 0, 0, 1, 1,
                      with_alpha(RGBA(120, 210, 255, 255), a * (0.35f + 0.15f * sinf((float)G.t * 9 + i))));
                for (int k2 = 0; k2 < 3; k2++) {
                    uint32_t h = (uint32_t)(i * 7 + l) * 2654435761u + (uint32_t)k2 * 40503u;
                    float ph = fmodf((float)G.t * 2.5f + (h >> 8 & 255) / 255.0f, 1.0f);
                    float tx = lane_x(l) + ((h >> 16 & 255) / 255.0f - 0.5f) * 0.6f, tz = z + 0.2f + ph * 0.9f;
                    board(tx, 0.15f + ph * 0.25f, tz, 0.16f, 0.16f, dot, 0, 0, 1, 1, with_alpha(WHITE, a * (1 - ph) * 0.9f));
                }
                gfx_blend(BLEND_ALPHA);
            }
        }
    }
}

static void draw_held_lanes(void)
{
    gfx_blend(BLEND_ADD);
    // a fret held: its lane lights faintly up the neck, under the notes, so the fingers show without tinting them. It
    // comes out of the cup, from halfway up it (the cup's drawn over the start), not from the board's edge below
    for (int l = 0; l < G.lanes && !G.autoplay; l++)
        if (G.held & (1 << l)) {
            uint32_t lc = G.sp_active ? RGBA(150, 220, 255, 255) : lane_colour[lane_art(l)];
            flat(lane_x(l) - 0.45f, lane_x(l) + 0.45f, 0.0f, 4.5f, 0.014f, NULL, 0, 1, with_alpha(lc, 0.24f),
                 with_alpha(lc, 0));
        }
    gfx_blend(BLEND_ALPHA);
}

// Star Power earned or let go: blue light from the sides of the picture, and a blink over all of it. It was the blink alone,
// slow: every phrase laid a blue haze over the stage and the band for a second
static void sp_flash_draw(float f, float k)
{
    if (old_fx()) {
        fill_all(RGBA(80, 160, 255, (int)(f * 70 * k)));
        return;
    }
    int mid = (int)(f * f * f * f * 60 * k);
    if (mid > 0)
        fill_all(RGBA(80, 160, 255, mid));
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const float x0 = -gfx_over_x(), w = SCREEN_W - x0, t = -gfx_over_y(), h = SCREEN_H - t, in = 160;
    const uint32_t e = RGBA(70, 160, 255, (int)(f * 95 * k)), n = RGBA(70, 160, 255, 0);
    const float l[4][3] = {{x0, t, 0}, {x0 + in, t, 0}, {x0 + in, h, 0}, {x0, h, 0}};
    const uint32_t lc[4] = {e, n, n, e};
    gfx_quad(l, uv, lc);
    const float r[4][3] = {{w - in, t, 0}, {w, t, 0}, {w, h, 0}, {w - in, h, 0}};
    const uint32_t rc[4] = {n, e, e, n};
    gfx_quad(r, uv, rc);
}

// a flat ring on the neck, lit at its middle and fading to both edges
static void hit_ring(float x, float y, float r0, float r1, uint32_t c)
{
#ifdef __vita__
    enum { N = 12 };
#else
    enum { N = 20 };
#endif
    static float cs[N + 1], sn[N + 1];
    if (!cs[0])
        for (int i = 0; i <= N; i++)
            cs[i] = cosf(i * 6.2831853f / N), sn[i] = sinf(i * 6.2831853f / N);
    gfx_tex(NULL);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t n = with_alpha(c, 0);
    float rm = (r0 + r1) / 2;
    for (int half = 0; half < 2; half++) {
        float a = half ? rm : r0, b = half ? r1 : rm;
        const uint32_t cc[4] = {half ? c : n, half ? n : c, half ? n : c, half ? c : n};
        for (int i = 0; i < N; i++) {
            const float p[4][3] = {{x + cs[i] * a, y, sn[i] * a * 0.75f}, {x + cs[i] * b, y, sn[i] * b * 0.75f},
                                   {x + cs[i + 1] * b, y, sn[i + 1] * b * 0.75f}, {x + cs[i + 1] * a, y, sn[i + 1] * a * 0.75f}};
            gfx_quad(p, uv, cc);
        }
    }
}

// (tests, GHV_OLDFX: the flash, ring and gem of a hit as they were)
static void hit_old(int l, float x, float k, uint32_t lc, const Sprite * flare, const Sprite * dot)
{
    // the hit: a white-hot flash over the cup for a tenth of a second
    if (k < 0.12f) {
        float a = 1 - k / 0.12f, sz = 1.3f + k * 4;
        lay(x, 0.08f, 0, sz, sz * 0.8f, flare, with_alpha(WHITE, 0.85f * a));
        lay(x, 0.07f, 0, sz * 1.5f, sz * 1.2f, dot, with_alpha(lc, 0.9f * a));
    }
    // the gem itself, caught at the strikeline: it swells and fades for a moment as it's taken
    if (k < 0.1f) {
        char gname[24];
        snprintf(gname, sizeof(gname), "gem_normal_%d", G.sp_active ? 5 : lane_art(l));
        float g = 1 + k * 5, ga = 1 - k / 0.1f;
        lay(x, 0.09f, 0, 1.04f * g, 0.48f * 2.1f * g, atlas_get(res.game, gname), with_alpha(WHITE, 0.8f * ga));
    }
    // and a ring of light running out across the neck
    float r = 0.35f + k * 3.2f, ra = 1 - k / 0.3f;
    for (int j = 0; j < (cfg.light_fx ? 0 : 10); j++) {
        float ang = j * 6.2831853f / 10;
        float px = x + cosf(ang) * r * 0.9f, pz = sinf(ang) * r * 0.55f;
        board(px, 0.04f, pz, 0.2f, 0.2f, dot, 0, 0, 1, 1, with_alpha(lc, 0.7f * ra * ra));
    }
}

static void draw_flames(void)
{
    gfx_blend(BLEND_ADD);
    const Sprite * flame = atlas_get(res.game, "flame");
    const Sprite * glow = atlas_get(res.game, "cup_glow");
    uint32_t fc = G.sp_active ? RGBA(120, 210, 255, 255) : RGBA(255, 190, 90, 255);
    uint32_t holding = 0;
    for (int k = 0; k < MAX_SUS; k++)
        if (G.sus[k].note >= 0 && G.sus[k].lost_t < 0)
            holding |= G.sus[k].frets;
    for (int l = 0; l < 6; l++) {
        double since = G.t - G.flame_t[l];
        if (since < 0 || since > 0.32 || cfg.fire == 2)
            continue;
        // (the art takes six of its sixteen pictures to light: played from the first, the fire stood up a tenth of a second
        // after the note and was tallest when it had long gone by. From where it's burning, up at once)
        int frame = old_fx() ? (int)(since / 0.32 * 16) : 6 + (int)(since / 0.32 * 7);
        if (frame > 15)
            frame = 15;
        bool burning = !old_fx() && (holding & (1u << l)) && since > HOLD_AGE - 0.01 && since < HOLD_AGE + 0.05;
        if (burning) {
            // held: the sheet's full flames over and over, each lane at its own point
            static const uint8_t loop[6] = {8, 9, 10, 9, 8, 7};
            frame = loop[(int)((G.t + l * 0.11) * 16 + 6000) % 6];
        }
        float u0 = (frame % 4) * 0.25f, v0 = (frame / 4) * 0.25f;
        if (l == LANE_OPEN) {
            // the kick lights its line across: fire on every cup read as notes hit that weren't
            board(0, 0, -0.1f, 5.0f, 0.5f, glow, 0, 0, 1, 1, with_alpha(lane_colour[6], 0.8f * (1 - (float)since / 0.32f)));
            continue;
        }
        float x = lane_x(l);
        float big = cfg.fire ? 0.6f : 1;
        uint32_t ffc = fc;
        if (!old_fx()) {
            // fire, not one tan all through (by the end a brown ghost over the neck): a hot tongue inside a deep orange
            // one, both orange to the last - reddened it was pink over a purple neck - and gone quickly rather than dimly
            float q = (float)since / 0.32f, a = q < 0.35f ? 1 : fmaxf(0, 1 - (q - 0.35f) / 0.45f);
            if (burning)
                a = 0.8f;
            // it leaps: past its height in three frames, back to it, then thinning upwards as it goes
            float up = q < 0.15f ? 0.55f + 0.65f * q / 0.15f : 1.2f - 0.2f * fminf(1, (q - 0.15f) / 0.3f), thin = 1.1f - 0.4f * q;
            if (burning)
                up *= 0.85f + 0.07f * sinf((float)G.t * 23 + l * 2.1f);
            // (its foot is under the neck, nearer the lens than the cup: off the middle lane it stood outside its cup)
            x *= 0.96f;
            ffc = with_alpha(G.sp_active ? RGBA(60, 170, 255, 255) : RGBA(255, 128, 12, 255), a);
            board(x, 0.03f, -0.42f * big * up, 1.1f * big * thin, 2.1f * big * up, flame, u0, v0, u0 + 0.25f, v0 + 0.25f, ffc);
            board(x, 0.032f, -0.33f * big * up, 0.8f * big * thin, 1.6f * big * up, flame, u0, v0, u0 + 0.25f, v0 + 0.25f,
                  with_alpha(G.sp_active ? RGBA(150, 225, 255, 255) : RGBA(255, (int)(225 - 80 * q), (int)(130 - 115 * q), 255), a * a));
        } else
            board(x, 0.03f, -0.42f * big, 1.1f * big, 2.1f * big, flame, u0, v0, u0 + 0.25f, v0 + 0.25f, ffc);
        x = lane_x(l);
        lay(x, 0.05f, 0, 1.2f, 1.0f, glow, with_alpha(lane_colour[lane_art(l)], 1 - (float)since / 0.32f));
    }
    const Sprite * dot = atlas_get(res.game, "glow");
    const Sprite * flare = atlas_get(res.game, "flare");
    for (int l = 0; l < G.lanes && cfg.fire != 2; l++) {
        double since = G.t - G.flame_t[l];
        if (since < 0 || since > 0.3)
            continue;
        float x = lane_x(l), k = (float)since;
        uint32_t lc = G.sp_active ? RGBA(150, 220, 255, 255) : lane_colour[lane_art(l)];
        if (old_fx()) {
            hit_old(l, x, k, lc, flare, dot);
            continue;
        }
        // the hit: a white-hot flash in the cup, brightest on the frame it's played and gone in five
        if (k < 0.085f) {
            float a = 1 - k / 0.085f;
            lay(x, 0.08f, 0, 1.15f + k * 5, 0.9f + k * 4, flare, with_alpha(WHITE, 0.8f * a * a));
            lay(x, 0.07f, 0, 1.7f, 1.35f, dot, with_alpha(lc, a));
        }
        // and a ring of light running out of it across the neck (one band round, not ten loose dots)
        if (!cfg.light_fx && k < 0.15f) {
            float q = k / 0.15f, r1 = 0.52f + 0.3f * (1 - (1 - q) * (1 - q)), r0 = r1 - 0.3f;
            hit_ring(x, 0.04f, r0, r1, with_alpha(lc, 0.6f * (1 - q)));
        }
    }
    // a miss: the cup flashes red
    for (int l = 0; l < G.lanes; l++) {
        double since = G.t - G.miss_t[l];
        if (since >= 0 && since < 0.25)
            lay(lane_x(l), 0.07f, 0, 1.6f, 1.3f, dot, with_alpha(RGBA(255, 40, 30, 255), 0.9f * (1 - (float)since / 0.25f)));
    }
    // a streak milestone: a band of light sweeps from the strikeline to the far end
    {
        double since = G.t - G.wave_t;
        if (since >= 0 && since < 0.7) {
            float z = (float)since / 0.7f * Z_FAR, a = 1 - (float)since / 0.7f;
            uint32_t c = G.sp_active ? RGBA(120, 200, 255, 255) : RGBA(255, 210, 120, 255);
            if (old_fx())
                flat(-HALF_W, HALF_W, z - 1.4f, z + 0.3f, 0.025f, NULL, 0, 1, with_alpha(c, 0), with_alpha(c, 0.55f * a));
            else {
                // (a crest, soft before and behind: its front was a hard edge right across the neck, a slab over the notes)
                a *= fminf(1, (float)since / 0.08f) * 0.38f;
                flat(-HALF_W, HALF_W, z - 1.3f, z, 0.025f, NULL, 0, 1, with_alpha(c, 0), with_alpha(c, a));
                flat(-HALF_W, HALF_W, z, z + 0.6f, 0.025f, NULL, 0, 1, with_alpha(c, a), with_alpha(c, 0));
            }
        }
    }
    // a held sustain: its cup burns steady, a flicker on top
    for (int k = 0; k < MAX_SUS; k++) {
        if (G.sus[k].note < 0 || G.sus[k].lost_t >= 0)
            continue;
        for (int l = 0; l < G.lanes; l++)
            if (G.sus[k].frets & (1 << l)) {
                float fl = 0.75f + 0.25f * sinf((float)G.t * 40 + l * 1.7f);
                uint32_t lc = G.sp_active ? RGBA(150, 220, 255, 255) : lane_colour[lane_art(l)];
                lay(lane_x(l), 0.06f, 0, 1.9f, 1.5f, dot, with_alpha(lc, 0.55f * fl));
            }
    }
    for (int i = 0; i < SPARKS && 1; i++)
        if (G.spark[i].life > 0)
            {
                // (small and hot, drawn out the way they fly, cooling to the lane's colour)
                float lf = fminf(1, G.spark[i].life), sz = 0.05f + 0.07f * lf, tall = 1 + fminf(0.7f, fabsf(G.spark[i].vy) * 8);
                board(G.spark[i].x, G.spark[i].y - sz * tall / 2, G.spark[i].z, sz * 1.6f, sz * 1.6f * tall, dot, 0, 0, 1, 1,
                      with_alpha(G.spark[i].col, fminf(1, lf * 1.8f)));
                if (lf > 0.45f)
                    board(G.spark[i].x, G.spark[i].y - sz * tall / 4, G.spark[i].z, sz * 0.8f, sz * 0.8f * tall, dot, 0, 0, 1, 1,
                          with_alpha(WHITE, (lf - 0.45f) * 1.8f));
            }
    // Star Power: the neck glows blue, energy runs up the rails and embers lift off them
    if (G.sp_active) {
        // the whole neck washes blue, swelling on each beat
        double q = chart_quarters(G.chart, G.t);
        float beat = expf(-(float)(q - floor(q)) * 4);
        int wa = (int)(28 + 40 * beat);
        flat(-HALF_W, HALF_W, Z_NEAR, Z_FAR * 0.85f, 0.017f, NULL, 0, 1, RGBA(60, 140, 255, wa), RGBA(60, 140, 255, 0));
        for (int side = -1; side <= 1; side += 2)
            flat(side * HALF_W - side * 0.2f, side * HALF_W + side * 0.6f, Z_NEAR, Z_FAR * 0.5f, 0.018f, dot, 0, 1,
                 RGBA(90, 170, 255, 70), RGBA(90, 170, 255, 0));
        // energy running up both rails: bright pulses travelling away from the player, and blue embers lifting off
        for (int side = -1; side <= 1; side += 2) {
            float x = side * HALF_W;
            // four comets a rail, one glow each (six with the glow drawn twice were 36 big see-through quads over the
            // neck every frame: the Vita's frame rate fell while Star Power was on)
            for (int k = 0; k < 4; k++) {
                float z = fmodf((float)G.t * 9 + k * 3.3f, Z_FAR * 0.8f);
                float a = fade(z) * (0.55f + 0.45f * beat);
                // a comet: a soft glow, a bright core, a tail fading behind it
                {
                    float a2 = fminf(1, a * 1.6f);
                    flat(x - 0.5f, x + 0.5f, z - 1.0f, z + 1.0f, 0.03f, dot, 0, 1, with_alpha(RGBA(70, 160, 255, 255), a2),
                         with_alpha(RGBA(70, 160, 255, 255), a2));
                }
                flat(x - 0.09f, x + 0.09f, z - 1.6f, z + 0.25f, 0.034f, NULL, 0, 1, with_alpha(RGBA(150, 220, 255, 255), 0),
                     with_alpha(WHITE, a));
            }
            for (int k = 0; k < 5; k++) {
                uint32_t h = (uint32_t)(k * 2654435761u + (side + 2) * 97u);
                float life = fmodf((float)G.t * 0.9f + (h >> 8 & 255) / 255.0f, 1.0f);
                float z = 0.5f + (h >> 16 & 255) / 255.0f * Z_FAR * 0.6f;
                float y = 0.05f + life * 0.9f, xo = side * (0.1f + life * 0.35f);
                board(x + xo, y, z, 0.16f, 0.16f, dot, 0, 0, 1, 1, with_alpha(RGBA(140, 210, 255, 255), (1 - life) * fade(z)));
            }
        }
    }
    gfx_blend(BLEND_ALPHA);
}

// a sprite turned about its own point (px, py) in its pixels, drawn with that point at (x, y)
static void sprite_rot(const Sprite * s, float x, float y, float w, float h, float px, float py, float angle,
                       uint32_t col)
{
    float c = cosf(angle), sn = sinf(angle);
    float ox = -px * w / s->w, oy = -py * h / s->h;
    float cx[4] = {ox, ox + w, ox + w, ox}, cy[4] = {oy, oy, oy + h, oy + h};
    float p[4][3];
    for (int i = 0; i < 4; i++) {
        p[i][0] = x + cx[i] * c - cy[i] * sn;
        p[i][1] = y + cx[i] * sn + cy[i] * c;
        p[i][2] = 0;
    }
    const float uv[4][2] = {{s->u0, s->v0}, {s->u1, s->v0}, {s->u1, s->v1}, {s->u0, s->v1}};
    const uint32_t cc[4] = {col, col, col, col};
    gfx_tex(s->tex);
    gfx_quad(p, uv, cc);
}

// part of a HUD texture laid out at scale (kx, ky) with its top-left at (x0, y0); x, y, w, h in the texture's pixels
static void hud_at(const char * name, float x0, float y0, float kx, float ky, float x, float y, float w, float h,
                   uint32_t c)
{
    gfx_sprite(atlas_get(res.hud, name), x0 + x * kx, y0 + y * ky, w * kx, h * ky, c);
}

// GHWT's solo HUD: left of the highway the ROCK dome, the Star Power tubes round its top and the score and streak
// counters under it; on the right rail the multiplier over its seat of streak lamps
// the buttons under the lanes, as a song starts
// a keyboard key as a little keycap with its name on it (the PC build names keys, not the Vita's buttons); its width
bool game_pc_keys;

float ui_keycap(const char * label, float x, float y, float h, float alpha)
{
    float tw = font_width(res.ui, label, h * 0.62f), w = fmaxf(h, tw + h * 0.5f);
    gfx_rect(x, y + h * 0.08f, w, h * 0.92f, with_alpha(RGBA(20, 20, 24, 255), alpha * 0.85f));
    gfx_rect(x, y, w, h * 0.86f, with_alpha(RGBA(232, 230, 224, 255), alpha));
    gfx_rect(x + 2, y + 2, w - 4, h * 0.86f - 4, with_alpha(RGBA(250, 249, 245, 255), alpha));
    font_draw(res.ui, label, x + w / 2, y + h * 0.1f, h * 0.62f, with_alpha(RGBA(30, 30, 34, 255), alpha), ALIGN_CENTER);
    return w;
}

#ifndef __vita__
// a PC pad's trigger/shoulder prompt under a lane (L2, L1, R1, R2): a dark pill, since the Vita art only has L/R
static void pad_tag_glyph(const char * label, float cx, float y, float size, float alpha)
{
    float tw = font_width(res.ui, label, size * 0.46f), w = fmaxf(size, tw + size * 0.36f), h = size * 0.86f;
    float x = cx - w / 2, yy = y + (size - h) * 0.5f;
    gfx_round_rect(x, yy, w, h, h * 0.42f, with_alpha(RGBA(232, 232, 238, 255), alpha * 0.95f),
                   with_alpha(RGBA(170, 172, 184, 255), alpha * 0.95f));
    gfx_round_rect(x + 2, yy + 2, w - 4, h - 4, (h - 4) * 0.42f, with_alpha(RGBA(28, 30, 42, 255), alpha),
                   with_alpha(RGBA(14, 15, 24, 255), alpha));
    font_draw(res.ui, label, cx, yy + h * 0.17f, size * 0.46f, with_alpha(WHITE, alpha), ALIGN_CENTER);
}
#endif

static void draw_keys(void)
{
    if (game_touch_pads)
        return;                         // a phone: no buttons to name, the pads are the keys
    if (guitar_plugged()) {
        // a guitar: the lanes are its frets, so no buttons to name under them (and no pad's glyphs, no keyboard)
        float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t);
        if (a > 0 && !G.drums) {
            float x, y;
            project(0, 0, 0, &x, &y);
            hud_local(&x, &y);
            font_draw_shadow(res.ui, G.arcade ? "Frets only, no strum   Select: Star Power" : "Frets + strum   Select: Star Power",
                             SCREEN_W / 2, y + 30, 22,
                             with_alpha(WHITE, a), ALIGN_CENTER);
        }
        return;
    }
    // (several on this device: the keyboard's the first one's, the others each have a controller)
    if (game_pc_keys && !plat_pad_last() && !G.second) {
        // a PC: the keyboard's fret keys under the lanes (played on it last: a controller plugged in but not in use
        // showed its buttons over the keys being pressed) (a plugged-in controller: the buttons, below)
        static const int fk1[5] = {KM_GREEN, KM_RED, KM_YELLOW, KM_BLUE, KM_ORANGE};
        static const int fk2[5] = {KM_GREEN, KM_RED, KM_YELLOW2, KM_BLUE2, KM_ORANGE2};
        const int * fk = !cfg.strum && cfg.touch_frets == 1 ? fk2 : fk1;
        static const int arc4[4] = {0, 1, 3, 4};
        float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t);
        for (int lane = 0; lane < G.lanes && lane < 5 && a > 0; lane++) {
            int src = lefty_now() ? G.lanes - 1 - lane : lane;
            if (G.arcade && G.lanes == 4)
                src = arc4[src];        // (4-Lane: A S | K L)
            float x, y;
            project(lane_x(lane), 0, 0, &x, &y);
            hud_local(&x, &y);          // (their own highway's: they stood somewhere else on the screen, or off it)
            if (G.arcade && src == 2 && !cfg.strum && cfg.touch_frets == 1) {
                // 5-Lane's Yellow with two hands: either hand's inside key (one hand alone keeps A S D F G)
                char two[24];
                snprintf(two, sizeof(two), "%s/%s", keymap_key_name(KM_YELLOW), keymap_key_name(KM_YELLOW2));
                ui_keycap(two, x - 30, y + 28, 34, a);
            } else
                ui_keycap(keymap_key_name(fk[src]), x - 17, y + 28, 34, a);
        }
        if (a > 0 && G.arcade) {
            // Arcade: no strum, no open notes, no whammy; Star Power is all there is to say
            const float rowh = 26;
            const char * k = keymap_key_name(KM_STAR), * l1 = "No strum: just press the frets", * l2 = "Star Power";
            float wsum = font_width(res.ui, l1, 18) + 22 + fmaxf(rowh, font_width(res.ui, k, rowh * 0.62f) + rowh * 0.5f) + 6 +
                         font_width(res.ui, l2, 18);
            float kx = SCREEN_W / 2 - wsum / 2, ky = SCREEN_H * (duo.on && duo.players > 2 ? 0.56f : 0.4f);     // (over the plates at 0.52; three or four players' stand over their highways)
            gfx_rect(kx - 12, ky - 8, wsum + 24, rowh + 16, with_alpha(RGBA(0, 0, 0, 170), a));
            font_draw_shadow(res.ui, l1, kx, ky + 3, 18, with_alpha(RGBA(255, 220, 140, 255), a), ALIGN_LEFT);
            kx += font_width(res.ui, l1, 18) + 22;
            kx += ui_keycap(k, kx, ky, rowh, a) + 6;
            font_draw_shadow(res.ui, l2, kx, ky + 3, 18, with_alpha(WHITE, a), ALIGN_LEFT);
        } else if (a > 0) {
            // the rest of the keys: the open note, the whammy, Star Power (nobody found the open note on Space), across
            // the middle of the highway while it's still empty
            const float rowh = 26;
            const int nk = G.drums ? 2 : 3;         // (a kit: the kick, no whammy)
            const char * k3[3] = {keymap_key_name(KM_OPEN), G.drums ? keymap_key_name(KM_STAR) : keymap_key_name(KM_WHAMMY), keymap_key_name(KM_STAR)};
            const char * l3[3] = {G.drums ? "kick" : cfg.strum ? "open / strum" : "open", G.drums ? "Star Power" : "whammy", "Star Power"};
            float wsum = 0;
            for (int q = 0; q < nk; q++)
                wsum += fmaxf(rowh, font_width(res.ui, k3[q], rowh * 0.62f) + rowh * 0.5f) + 6 + font_width(res.ui, l3[q], 18) + (q < nk - 1 ? 18 : 0);
            float kx = SCREEN_W / 2 - wsum / 2, ky = SCREEN_H * (duo.on && duo.players > 2 ? 0.56f : 0.4f);     // (over the plates at 0.52; three or four players' stand over their highways)
            gfx_rect(kx - 12, ky - 8, wsum + 24, rowh + 16, with_alpha(RGBA(0, 0, 0, 170), a));
            for (int q = 0; q < nk; q++) {
                kx += ui_keycap(k3[q], kx, ky, rowh, a) + 6;
                font_draw_shadow(res.ui, l3[q], kx, ky + 3, 18, with_alpha(WHITE, a), ALIGN_LEFT);
                kx += font_width(res.ui, l3[q], 18) + (q < nk - 1 ? 18 : 0);
            }
        }
        return;
    }
    static const struct {
        uint32_t button;
        const char * name;
    } keys[] = {{BTN_L, "btn_l"}, {BTN_R, "btn_r"}, {BTN_LEFT, "btn_left"}, {BTN_UP, "btn_up"},
                {BTN_RIGHT, "btn_right"}, {BTN_DOWN, "btn_down"}, {BTN_TRIANGLE, "btn_triangle"},
                {BTN_SQUARE, "btn_square"}, {BTN_CIRCLE, "btn_circle"}, {BTN_CROSS, "btn_cross"}};
    float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t), size = 34;
    for (int lane = 0; lane < G.lanes; lane++) {
        int src = lefty_now() ? G.lanes - 1 - lane : lane;
        float x, y;
        project(lane_x(lane), 0, 0, &x, &y);
        hud_local(&x, &y);
        uint32_t b = play_buttons(src);
#ifndef __vita__
        if (game_pc_keys && !G.drums) {
            // a PC pad's default lanes: L2 L1 R1 R2 (Green Red Blue Orange on Arcade 4-Lane; all five include
            // Triangle for Yellow on 5-Lane, its shoulder-only four dropping Yellow)
            static const char * const tags[4] = {"L2", "L1", "R1", "R2"};
            if (src >= 4) {
                gfx_sprite(atlas_get(res.hud, "btn_triangle"), x - size / 2, y + 28, size, size, with_alpha(WHITE, a));
                continue;
            }
            if (src >= 0) {
                pad_tag_glyph(tags[src], x, y + 28, size, a);
                continue;
            }
        }
#endif
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
            if (b & keys[k].button) {
                gfx_sprite(atlas_get(res.hud, keys[k].name), x - size / 2, y + 28, size, size, with_alpha(WHITE, a));
                break;
            }
    }
}

// percent of the notes so far, and a mark while nothing's gone wrong

// ------------------------------------------------------------------------------------------------------------ ghost
// The best run on a chart, its score every half second: the HUD races it ("GHOST +1200"). A new best replaces it.
// ghosts/<song folder>.<part>.<diff> in the player's folder.
#define GHOST_MAX 2400                  // 20 minutes
static struct {
    int ref[GHOST_MAX], ref_n;          // the best run's
    int rec[GHOST_MAX], rec_n;          // this run's
    char path[600];
} ghost;

static void ghost_start(const Song * song, int part, int diff)
{
    ghost.ref_n = ghost.rec_n = 0;
    ghost.path[0] = 0;
    if (practice.on)
        return;
    const char * base = strrchr(song->folder, '/');
    base = base ? base + 1 : song->folder;
    char dir[420];
    snprintf(dir, sizeof(dir), "%sghosts", player_dir());
    mkdir(dir, 0777);
    snprintf(ghost.path, sizeof(ghost.path), "%s/%s.%d.%d", dir, base, part, diff);
    FILE * f = fopen(ghost.path, "r");
    if (!f)
        return;
    while (ghost.ref_n < GHOST_MAX && fscanf(f, "%d", &ghost.ref[ghost.ref_n]) == 1)
        ghost.ref_n++;
    fclose(f);
}

static void ghost_track(void)
{
    if (G.second)
        return;                         // (the best run's ghost is the first player's chart's)
    if (!ghost.path[0] || G.t < 0)
        return;
    int k = (int)(G.t * 2);
    while (ghost.rec_n <= k && ghost.rec_n < GHOST_MAX)
        ghost.rec[ghost.rec_n++] = (int)G.score;
}

// the run's over: kept when it beat the one there was
static void ghost_finish(bool failed)
{
    if (!ghost.path[0] || failed || G.autoplay || practice.on || G.song_speed < 0.995f || !ghost.rec_n)
        return;
    int had = ghost.ref_n ? ghost.ref[ghost.ref_n - 1] : 0;
    ghost.rec[ghost.rec_n - 1] = (int)G.score;
    if ((int)G.score <= had)
        return;
    FILE * f = fopen(ghost.path, "w");
    if (!f)
        return;
    for (int i = 0; i < ghost.rec_n; i++)
        fprintf(f, "%d\n", ghost.rec[i]);
    fclose(f);
}

// (y: the corner's next free line, moved on past its own with Stage Tour's clock above it)
static void draw_ghost(float right, float * y)
{
    if (!ghost.ref_n || G.t < 0 || cfg.no_ghost)
        return;
    int k = (int)(G.t * 2);
    int then = ghost.ref[k < ghost.ref_n ? k : ghost.ref_n - 1], d = (int)G.score - then;
    char t[40];
    snprintf(t, sizeof(t), "GHOST %+d", d);
    if ((cfg.hud_style == 1) && !G.sing && !duo.on) {
        // (with the corner's stars box: one line under it in its own style, not a second panel down the side)
        gfx_rect(right - 172, *y, 162, 24, RGBA(0, 0, 0, 90));
        font_draw(res.ui, t, right - 16, *y + 2, 18, d >= 0 ? RGBA(130, 230, 150, 255) : RGBA(255, 140, 120, 255), ALIGN_RIGHT);
        *y += 32;
        return;
    }
    font_draw_shadow(res.ui, t, right - 16, 214, 22, d >= 0 ? RGBA(130, 230, 150, 255) : RGBA(255, 140, 120, 255),
                     ALIGN_RIGHT);
    // the race: how far through the song each run has scored, out of the best run's final score
    int best = ghost.ref[ghost.ref_n - 1] > 0 ? ghost.ref[ghost.ref_n - 1] : 1;
    const float w = 120, x = right - 16 - w, by = 240;
    float me = (float)G.score / best, them = (float)then / best;
    me = me > 1 ? 1 : me;
    them = them > 1 ? 1 : them;
    gfx_rect(x - 2, by - 2, w + 4, 14, RGBA(0, 0, 0, 170));
    gfx_rect(x, by, w * them, 4, RGBA(200, 200, 210, 200));
    gfx_rect(x, by + 5, w * me, 5, d >= 0 ? RGBA(130, 230, 150, 255) : RGBA(255, 140, 120, 255));
}

// ----------------------------------------------------------------------------------------------------------- battle

static bool lefty_now(void)
{
    return cfg.lefty != (battle.on && G.t < battle.lefty_until);
}

static float battle_rand(void)
{
    battle.seed = battle.seed * 1103515245u + 12345u;
    return (battle.seed >> 8 & 0xffff) / 65536.0f;
}

// the notes Double Notes changed, back as charted
static void battle_undouble(void)
{
    Note * notes = G.part ? (Note *)G.part->notes : NULL;
    for (int k = 0; k < battle.doubled_n && notes; k++)
        if (battle.doubled[k] < G.part->note_count)
            notes[battle.doubled[k]].frets = (uint8_t)battle.doubled_was[k];
    battle.doubled_n = 0;
}

// an attack that suits the part: drums get a dead pad for a broken string but no whammy or doubles; the mic gets only
// the attacks on the eyes
static int battle_pick(unsigned * seed)
{
    for (;;) {
        *seed = *seed * 1103515245u + 12345u;
        int a = (int)(*seed >> 8) % ATK_COUNT;
        if (G.vocal && (a == ATK_BROKEN || a == ATK_DOUBLE || a == ATK_WHAMMY || a == ATK_LEFTY))
            continue;
        if (G.drums && (a == ATK_DOUBLE || a == ATK_WHAMMY))
            continue;
        return a;
    }
}

// the GH3 attacks on the highway itself: the Whammy reels it, Amp Overload shakes it. False: it's as it is
static bool battle_proj(float out[16])
{
    if (!battle.on)
        return false;
    float roll = 0, dx = 0, dy = 0;
    if (battle.whammy_left > 0) {
        float k = battle.whammy_left;
        roll = sinf((float)G.t * 5.5f) * 0.15f * (0.4f + 0.6f * k);
        dx = sinf((float)G.t * 3.1f) * 0.05f * k;
    }
    if (G.t < battle.amp_until) {
        float left = (float)(battle.amp_until - G.t), k = left > 1 ? 1 : left;
        dx += (sinf((float)G.t * 71) * 0.018f + sinf((float)G.t * 23) * 0.012f) * k;
        dy += sinf((float)G.t * 57 + 1) * 0.02f * k;
    }
    if (roll == 0 && dx == 0 && dy == 0)
        return false;
    memcpy(out, G.proj, sizeof(float) * 16);
    float c = cosf(roll), sn = sinf(roll);
    for (int col = 0; col < 4; col++) {
        float x = out[col * 4], y = out[col * 4 + 1], w = out[col * 4 + 3];
        out[col * 4] = c * x - sn * y + dx * w;
        out[col * 4 + 1] = sn * x + c * y + dy * w;
    }
    return true;
}

static void battle_reset(void)
{
    battle_undouble();
    static const float skill[DIFF_COUNT] = {0.9f, 0.93f, 0.95f, 0.97f};
    // the rival's own level on top of the difficulty's: easy, normal, hard, brutal
    static const float level[4] = {-0.1f, 0, 0.02f, 0.035f};
    static const char * const names[] = {"Lou", "Grim Ripper", "Lars Umlaut", "The Vandals", "Casey Lynch", "Izzy Sparks",
                                         "Midori", "Johnny Napalm", "Axel Steel", "Judy Nails", "Pandora", "Clive Winston"};
    unsigned seed = battle.seed ? battle.seed : 7;
    bool on = battle.on;
    float base = battle.base_speed > 0 ? battle.base_speed : (float)G.speed;
    memset(&battle, 0, sizeof(battle));
    battle.on = on;
    battle.seed = seed ^ (unsigned)(G.part ? G.part->note_count * 2654435761u : 0);
    battle.level = battle_level >= 0 ? battle_level & 3 : cfg.rival & 3;
    battle.skill = skill[G.diff >= 0 && G.diff < DIFF_COUNT ? G.diff : 3] + level[battle.level];
    battle.rock = 0.5f;
    battle.next = G.first;
    battle.base_speed = base;
    G.speed = base;
    battle.theirs_ready = 8;            // nothing thrown in the first seconds
    battle.broken_lane = -1;
    snprintf(battle.name, sizeof(battle.name), "%s", names[(int)(battle_rand() * 12) % 12]);
    battle.net = versus.on && versus.mode == 1;
    if (battle.net)
        snprintf(battle.name, sizeof(battle.name), "%.23s", versus.name);
}

// how hard a note is for the rival's fingers: chords, fast runs, long streams and taps cost it
static float note_cost(int i)
{
    const Part * p = G.part;
    const Note * n = &p->notes[i];
    float cost = 0;
    int frets = frets_count(n->frets);
    if (frets >= 2)
        cost += 0.012f * (frets - 1);
    double gap = i > 0 ? (n->time - p->notes[i - 1].time) / 1e6 : 1;
    if (gap < 0.09)
        cost += 0.03f;
    else if (gap < 0.14)
        cost += 0.015f;
    if (n->flags & NOTE_TAP)
        cost += 0.01f;
    // a stream: many notes in the next second
    int dense = 0;
    for (int k = i + 1; k < p->note_count && p->notes[k].time - n->time < 1000000; k++)
        dense++;
    if (dense > 10)
        cost += 0.004f * (dense - 10);
    return cost > 0.15f ? 0.15f : cost;
}

// how much is coming at the player in the next few seconds: notes a second
static float notes_ahead(double secs)
{
    const Part * p = G.part;
    int n = 0;
    for (int k = G.first; k < p->note_count && p->notes[k].time / 1e6 < G.t + secs; k++)
        if (p->notes[k].time / 1e6 >= G.t)
            n++;
    return n / (float)secs;
}

// an attack from the player, the oldest first: each shakes the rival its own way
static void battle_fire(void)
{
    if (!battle.mine_n || G.t < 0)
        return;
    int a = battle.mine[0];
    memmove(battle.mine, battle.mine + 1, sizeof(int) * --battle.mine_n);
    if (battle.net) {
        // at the other device's player: sent, and it lands there
        if (battle.out_n < 8)
            battle.out[battle.out_n++] = a;
        battle.thrown++;
        char t[48];
        snprintf(t, sizeof(t), "%s!", atk_names[a]);
        popup_always(t);
        sound_play(res.snd[SND_SP_DEPLOY], 0.9f, false);
        return;
    }
    static const float shake[ATK_COUNT] = {0.12f, 0.16f, 0.06f, 0.1f, 0.14f, 0.12f, 0.1f, 0.1f};
    static const float secs[ATK_COUNT] = {6, 5, 3, 7, 6, 7, 5, 6};
    battle.rival_hit = shake[a];
    battle.rival_hit_until = G.t + secs[a];
    if (a == ATK_DRAIN)
        battle.rock -= 0.15f;
    battle.form -= 0.02f;
    battle.thrown++;
    char t[48];
    snprintf(t, sizeof(t), "%s!", atk_names[a]);
    popup_always(t);
    sound_play(res.snd[SND_SP_DEPLOY], 0.9f, false);
}

static void battle_land(int a)
{
    if (a == ATK_LEFTY)
        battle.lefty_until = G.t + 7;
    else if (a == ATK_BLACKOUT)
        battle.blackout_until = G.t + 6;
    else if (a == ATK_SPEED)
        battle.speed_until = G.t + 7;
    else if (a == ATK_BROKEN) {
        // the fret the next six seconds lean on most
        const Part * p = G.part;
        int uses[LANES] = {0}, best = 0;
        for (int k = G.first; k < p->note_count && p->notes[k].time / 1e6 < G.t + 6; k++)
            for (int l = 0; l < LANES; l++)
                uses[l] += (p->notes[k].frets >> l) & 1;
        for (int l = 1; l < LANES && l < G.lanes; l++)
            if (uses[l] > uses[best])
                best = l;
        battle.broken_lane = best;
        battle.broken_left = G.autoplay ? 0 : BROKEN_TAPS;
        if (G.autoplay)
            battle.broken_lane = -1;
    } else if (a == ATK_DOUBLE) {
        // eight seconds of single notes become two-fret chords: the fret beside each joins it
        Note * notes = (Note *)G.part->notes;
        for (int k = G.first; k < G.part->note_count && notes[k].time / 1e6 < G.t + 8 && battle.doubled_n < DOUBLED_MAX; k++) {
            uint8_t f = notes[k].frets;
            if (G.state[k] != PENDING || notes[k].time / 1e6 < G.t + 0.4 || (f & FRET_OPEN) || frets_count(f) != 1 ||
                G.lanes < 5)
                continue;
            int l = __builtin_ctz(f & 0x1f);
            battle.doubled[battle.doubled_n] = k;
            battle.doubled_was[battle.doubled_n++] = f;
            notes[k].frets = (uint8_t)(f | (1 << (l == 4 ? 3 : l + 1)));
        }
    } else if (a == ATK_WHAMMY) {
        battle.whammy_left = 1;
        battle.whammy_until = G.t + 10;
    } else if (a == ATK_AMP)
        battle.amp_until = G.t + 6;
    else
        rock_change(-0.15f);
    battle.taken++;
    char t[48];
    snprintf(t, sizeof(t), "%s!", atk_names[a]);
    popup_always(t);
    sound_play(res.snd[SND_BOO1], cfg.crowd_vol * 0.06f, false);
}

// the rival plays up to now, and throws what it earned when it hurts most
static void battle_update(void)
{
    const Part * p = G.part;
    if (battle.net) {
        // the other device's player: their meter and score as they come (out of the song: beaten); what they throw
        // lands here a second after its warning, one at a time. Three or four: the field - the meters' average and
        // the leader's score (every one of them throws at every one)
        if (duo_battle_on())
            ;                           // (players on this device: duo_battle_pass gives each their rival's meter)
        else if (rem_n > 1) {
            float sum = 0;
            int n = 0;
            long best = 0;
            for (int r = 0; r < rem_n; r++)
                if (rem[r].on) {
                    sum += rem[r].failed ? 0 : rem[r].rock;
                    if (rem[r].score > best)
                        best = rem[r].score;
                    n++;
                }
            battle.rock = n ? sum / n : 0;
            battle.score = best;
            battle.streak = 0;
        } else {
            battle.rock = versus.failed ? 0 : versus.rock;
            battle.score = versus.score;
            battle.streak = versus.streak;
        }
        if (battle.theirs_n && !battle.warn_t && G.t >= battle.theirs_ready) {
            battle.warn_atk = battle.theirs[0];
            memmove(battle.theirs, battle.theirs + 1, sizeof(int) * --battle.theirs_n);
            battle.warn_t = G.t + 1.0;
            battle.theirs_ready = G.t + 2;
        }
    }
    while (!battle.net && battle.next < p->note_count && p->notes[battle.next].time / 1e6 <= G.t) {
        int i = battle.next++;
        const Note * n = &p->notes[i];
        float chance = battle.skill - note_cost(i) + battle.form;
        if (G.t < battle.rival_hit_until)
            chance -= battle.rival_hit;
        // with its back to the wall it tightens up
        if (battle.rock < 0.25f)
            chance += 0.04f;
        battle.played++;
        if (battle_rand() < chance) {
            battle.hits++;
            battle.streak++;
            int mult = (1 + (battle.streak / 10 < 3 ? battle.streak / 10 : 3)) * (G.t < battle.sp_until ? 2 : 1);
            // a note's points, and its sustain's as the player gets them (25 a beat, about)
            battle.score += (50 * frets_count(n->frets) + (long)(n->len / 1e6 * 50)) * mult;
            battle.rock = battle.rock + 0.015f > 1 ? 1 : battle.rock + 0.015f;
            battle.form = battle.form + 0.002f > 0.04f ? 0.04f : battle.form + 0.002f;
            if (n->flags & NOTE_SP_END) {
                // a phrase: an attack if it has room for one, else its own Star Power
                if (battle.theirs_n < 2)
                    battle.theirs[battle.theirs_n++] = battle_pick(&battle.seed);
                else
                    battle.sp_until = G.t + 8;
            }
        } else {
            // a miss shakes it: the next ones are more likely to go too
            battle.streak = 0;
            battle.rock -= 0.035f;
            battle.form = battle.form - 0.015f < -0.08f ? -0.08f : battle.form - 0.015f;
        }
    }
    battle.form *= powf(0.9995f, G.ustep);             // it settles back towards its level
    if (battle.whammy_left > 0) {
        battle.whammy_left -= G.whammy * 0.012f * G.ustep;
        if (battle.whammy_left <= 0 || G.t > battle.whammy_until) {
            battle.whammy_left = 0;
            popup_always("SHOOK IT OFF!");
        }
    }
    // an attack on its way lands
    if (battle.warn_t > 0 && G.t >= battle.warn_t) {
        battle.warn_t = 0;
        battle_land(battle.warn_atk);
    }
    // the rival's throw: when the player is low, when a run is coming, or when it's sat on one too long
    if (!battle.net && battle.theirs_n && !battle.warn_t && G.t >= battle.theirs_ready) {
        bool finish = G.rock < 0.4f, run = notes_ahead(4) >= 6, bored = G.t >= battle.theirs_ready + 12;
        int pick = -1;
        for (int k = 0; k < battle.theirs_n && pick < 0; k++) {
            int a = battle.theirs[k];
            if ((a == ATK_DRAIN && finish) || (a != ATK_DRAIN && run))
                pick = k;
        }
        if (pick < 0 && (bored || finish))
            pick = 0;
        if (pick >= 0) {
            battle.warn_atk = battle.theirs[pick];
            memmove(battle.theirs + pick, battle.theirs + pick + 1, sizeof(int) * (--battle.theirs_n - pick));
            battle.warn_t = G.t + 1.0;
            battle.theirs_ready = G.t + 6;
        }
    }
    // Speed Up: the notes rush down the highway while it lasts
    float want = G.t < battle.speed_until ? battle.base_speed * 1.6f : battle.base_speed;
    G.speed += (want - G.speed) * (1 - powf(0.9f, G.ustep));
}

static void st_flat_plate(float l, float top, float w, float ph);
static void st_number(float right, float y, float dw, float dh, long v, int places, uint32_t on);

// What the HUD answers to: the multiplier up or lost, Star Power come to the half it takes, a star. Song time, so a pause holds it
static void hud_events(void)
{
#ifndef __vita__
    if (getenv("GHV_METERS")) {         // tests: "crowd star-power" held there, to see them
        float a = 0, b = 0;
        int on = 1;
        if (sscanf(getenv("GHV_METERS"), "%f %f %d", &a, &b, &on) >= 2)
            G.rock = a, G.sp = b, G.sp_active = G.sp_active && on;     // (a third, 0: kept from being used)
    }
#endif
    const int all = multiplier(), m = G.sp_active ? all / 2 : all;
    const bool ready = !G.sp_active && G.sp >= 0.5f;
    if (!G.ev.fresh || G.t < G.ev.t || G.t > G.ev.t + 1) {     // (the song's start, a jump in it)
        G.ev.m = m, G.ev.ready = ready, G.ev.up = G.ev.lost = G.ev.full = -9, G.ev.fresh = true;
        if (G.t < 1)
            G.ev.stars = 0, G.ev.star = -9;
    }
    G.ev.t = G.t;
    if (m > G.ev.m)
        G.ev.up = G.t;
    else if (m < G.ev.m && G.ev.m > 1)
        G.ev.lost = G.t;
    if (ready && !G.ev.ready)
        G.ev.full = G.t;
    G.ev.m = m, G.ev.ready = ready;
}

// how far through something that began at t and takes `takes` seconds: 0 at its start .. 1 done
static float ev_at(double t, float takes)
{
    const float k = (float)(G.t - t) / takes;
    return k < 0 || k > 1 ? 1 : k;
}

// the song's beat, 1 on it and falling away
static float hud_beat(float fall)
{
    if (cfg.flashes >= 2)
        return 0.6f;                    // (Screen flashes off: lit, and still)
    const double q = G.t > 0 ? chart_quarters(G.chart, G.t) : 0;
    return expf(-(float)(q - floor(q)) * fall);
}

// Stage Tour's clock and stars in the top right corner
// What a meter's lit lamps do. The crowd turning: what's left of them beats with the song. Star Power there to be used: a shine runs up them, over
// and over; burning down to its last, they blink. (kind: 0 the crowd's, 1 Star Power's, 2 Star Power's while it's on)
typedef struct {
    float beat, run;                    // (0 and under: nothing doing)
} Lamps;

static bool lamps_bad(float level)
{
    return level < 0.22f && G.t > 1;
}

static Lamps lamps_now(int kind, float level)
{
    Lamps l = {0, -9};
    if (kind == 0 ? lamps_bad(level) : kind == 2 && level < 0.14f)
        l.beat = hud_beat(3.2f) + 0.001f;
    else if (kind == 1 && level >= 0.5f)
        l.run = fmodf((float)fmax(G.t, 0), 1.3f) / 1.3f * 1.5f - 0.2f;
    return l;
}

static uint32_t lamp_lit(Lamps l, uint32_t c, float at)
{
    if (l.beat <= 0 && l.run < -1)
        return c;
    const float d = (at - l.run) * 9, white = l.beat > 0 ? 0.45f * l.beat : 0.75f * expf(-d * d), dim = l.beat > 0 ? 0.5f + 0.5f * l.beat : 1;
    uint32_t o = 0xff000000u;
    for (int b = 0; b < 24; b += 8) {
        const float v = (float)(c >> b & 255);
        o |= (uint32_t)((v + (255 - v) * white) * dim) << b;
    }
    return o;
}

// Stage Tour's lamps laid along (its highway's two meters, for whoever has no highway): the crowd's (kind 0) red, yellow and
// green, Star Power's (1) blue, (2) while it's on
static void lamp_meter(float l, float t, float w, float h, float level, int kind, int n)
{
    const Lamps ls = lamps_now(kind, level);
    gfx_round_rect(l - 1, t - 2, w + 2, h + 4, 4, RGBA(62, 65, 74, 252), RGBA(46, 48, 56, 252));
    gfx_rect(l + 1, t, w - 2, h, RGBA(8, 9, 12, 255));
    for (int i = 0; i < n; i++) {
        const float k = (i + 0.5f) / n, x = l + 2 + (w - 4) * i / n, sw = (w - 4) / n - 1.2f;
        uint32_t c = kind ? (kind > 1 ? RGBA(205, 246, 255, 255) : RGBA(72, 208, 232, 255)) :
                           k < 0.4f ? RGBA(236, 44, 66, 255) : k < 0.6f ? RGBA(248, 186, 40, 255) : RGBA(74, 204, 86, 255);
        if (level * n > i + 0.5f)
            c = lamp_lit(ls, c, k);
        const int cr = c & 255, cg = c >> 8 & 255, cb = c >> 16 & 255;
        if (level * n > i + 0.5f)
            gfx_rect_grad(x, t + 1, sw, h - 2, RGBA(cr + (255 - cr) / 5, cg + (255 - cg) / 5, cb + (255 - cb) / 5, 255), RGBA(cr * 84 / 100, cg * 84 / 100, cb * 84 / 100, 255));
        else
            gfx_rect(x, t + 1, sw, h - 2, RGBA(cr * 12 / 100 + 7, cg * 12 / 100 + 7, cb * 12 / 100 + 9, 255));
    }
    if (kind == 1 && w > 90)            // (the half it takes)
        gfx_rect(l + w / 2 - 0.75f, t - 1, 1.5f, h + 2, level >= 0.5f ? RGBA(235, 252, 255, 235) : RGBA(150, 214, 236, 170));
}

// Two sides across the top: each one's name and score on a plate, the bar pushed between them. (The names were loose words at
// the bar's ends, the rival's score and streak in small print under theirs, and the song's words lay over the bar.) note: a
// word about them; hot: the split glows (a battle: it's a fight, not a race)
static void duel_bar(float x, float y, float w, float h, float split, bool hot)
{
    static const uint32_t col[2][2] = {{RGBA(96, 206, 255, 255), RGBA(34, 120, 205, 255)}, {RGBA(255, 104, 82, 255), RGBA(190, 38, 34, 255)}};
    split = split < 0.03f ? 0.03f : split > 0.97f ? 0.97f : split;
    // (in a dark well, lit from above, quarters marked)
    gfx_round_rect(x - 4, y - 4, w + 8, h + 8, 5, RGBA(12, 13, 17, 235), RGBA(24, 26, 32, 235));
    gfx_rect_grad(x, y, w * split, h, col[0][0], col[0][1]);
    gfx_rect_grad(x + w * split, y, w * (1 - split), h, col[1][0], col[1][1]);
    gfx_rect(x, y, w, 2, RGBA(255, 255, 255, 60));
    for (int k = 1; k < 4; k++)
        gfx_rect(x + w * k / 4 - 0.5f, y, 1, h, RGBA(0, 0, 0, 90));
    if (hot) {
        const Sprite * dot = atlas_get(res.stage, "dot");
        const float g = (20 + 4 * sinf((float)G.t * 11)) * h / 12;
        gfx_blend(BLEND_ADD);
        gfx_sprite(dot, x + w * split - g, y + h / 2 - g, g * 2, g * 2, RGBA(255, 226, 170, 200));
        gfx_blend(BLEND_ALPHA);
    }
    gfx_round_rect(x + w * split - 2, y - 5, 4, h + 10, 2, WHITE, RGBA(210, 214, 222, 255));
}

static void duel_plate(float l, float y, float w, float h, const char * name, long score, bool them)
{
    const float dh = h * 0.56f;
    st_flat_plate(l, y, w, h);
    st_number(l + w - 10, y + (h - dh) / 2, dh * 0.5f, dh, score, 6, RGBA(242, 246, 252, 255));
    font_draw_fit(res.ui, name, l + 10, y + (h - 18) / 2, h * 0.6f, w - 34 - dh * 0.5f * 7, them ? RGBA(255, 172, 154, 255) : RGBA(160, 222, 255, 255),
                  ALIGN_LEFT);
}

static void draw_duel(float split, const char * me, long mine, const char * name, long score, const char * note, bool hot)
{
    const uint32_t nc = hot ? RGBA(255, 214, 96, 255) : RGBA(205, 208, 216, 255);
    if (plat_below() > 0) {
        // (a phone held upright: the picture's sides are off the screen, and its top left is the rock meter's with this one's
        // score. The rival's plate and the bar go right of it, under the words)
        const float l = PORTRAIT_LYRIC_LEFT, w = PORTRAIT_LYRIC_RIGHT - l, y = PORTRAIT_BAR + 60;
        duel_plate(l, y, w, 26, name, score, true);
        duel_bar(l + 4, y + 35, w - 8, 9, split, hot);
        if (note[0])
            font_draw_shadow(res.ui, note, l + w - 2, y + 48, 14, nc, ALIGN_RIGHT);
        return;
    }
    const float y = strip_on() ? 112 : 6, ph = 28, pw = 190, w = 330, x = (SCREEN_W - w) / 2, h = 12;
    duel_bar(x, y + (ph - h) / 2, w, h, split, hot);
    duel_plate(x - 10 - pw, y, pw, ph, me, mine, false);
    duel_plate(x + w + 10, y, pw, ph, name, score, true);
    if (note[0])
        font_draw_shadow(res.ui, note, x + w + 20, y + ph + 3, 15, nc, ALIGN_LEFT);      // (its left end: the clock's right of it)
}

// against another device: the tug of war across the top (as a battle's), their name and score beside it
#define MP4_HUD 4               // the band HUD's players at most (the same as the game's)
static void draw_versus(void)
{
    if (!versus.on || battle.on || G.view_mode)
        return;
    if (versus.mode == 2) {
        // a band: one score, and each player's meter under it (a singer's screen has no highways, but the band's
        // other players - and their own words for their scores - are still everyone's)
        const char * nm[MP4_HUD] = {"YOU"};
        float rk[MP4_HUD] = {G.rock};
        int n = 1;
        if (net.on || rem_n > 0) {
            for (int r = 0; r < rem_n && n < MP4_HUD; r++)
                if (rem[r].on) {
                    nm[n] = rem[r].name;
                    rk[n] = rem[r].failed ? 0 : rem[r].rock;
                    n++;
                }
        }
        if (n == 1 && versus.name[0]) {
            nm[1] = versus.name;
            rk[1] = versus.failed ? 0 : versus.rock;
            n = 2;
        }
        static const uint32_t nc[MP4_HUD] = {RGBA(160, 222, 255, 255), RGBA(255, 200, 160, 255), RGBA(170, 255, 160, 255),
                                             RGBA(255, 225, 130, 255)};
        if (plat_below() > 0) {
            // (a phone held upright: right of the rock meter, under the words, a line each)
            const float l = PORTRAIT_LYRIC_LEFT, w = PORTRAIT_LYRIC_RIGHT - l;
            duel_plate(l, PORTRAIT_BAR + 58, w, 24, "BAND", game_band_score(), false);
            for (int k = 0; k < n; k++) {
                const float y = PORTRAIT_BAR + 88 + 17 * k;
                font_draw_fit(res.ui, nm[k], l + 2, y - 4, 14, w * 0.42f, nc[k], ALIGN_LEFT);
                lamp_meter(l + w * 0.46f, y + 1, w * 0.54f, 8, rk[k], 0, 20);
            }
            return;
        }
        // the band's score, and under it each one's name and meter on a plate. (Singing: under the pitch strip and its words.
        // They were behind it, not to be seen)
        const float y = G.sing || G.vocal ? 114 : 5, gap = 8, w = n > 2 ? 172 : 200, x0 = (SCREEN_W - (w * n + gap * (n - 1))) / 2;
        duel_plate(SCREEN_W / 2 - 110, y, 220, 27, "BAND", game_band_score(), false);
        for (int k = 0; k < n; k++) {
            const float x = x0 + k * (w + gap);
            st_flat_plate(x, y + 31, w, 22);
            font_draw_fit(res.ui, nm[k], x + 9, y + 34, 14, w * 0.4f, nc[k], ALIGN_LEFT);
            lamp_meter(x + w * 0.46f, y + 38, w * 0.54f - 9, 8, rk[k], 0, 20);
        }
        return;
    }
    long mine = (long)G.score;
    char t[32] = "";
    if (versus.streak >= 10 && !versus.done)
        snprintf(t, sizeof(t), "%d streak", versus.streak);
    draw_duel(mine + versus.score > 0 ? (float)mine / (float)(mine + versus.score) : 0.5f, "YOU", (long)G.shown_score, versus.name,
              versus.score, versus.done ? "done" : t, false);
}

static float duo_name_y(int who);
static float duo_far_y(int who);
static void duo_slot(int who, float * s, float * ox);
static void duo_hud_xf(int who, float * s, float * x, float * y);

// A battle on the highway of whoever it's happening to: the attack on its way to them, the dead fret, the whammy to shake off,
// what they hold. In the screen's coordinates, proj_now theirs. (Several on this device saw none of it: attacks came out of
// nowhere, a fret went dead with nothing to say which, and what they held was nowhere)
static void draw_battle_me(void)
{
    if (!battle.on || G.view_mode)
        return;
    const int n = duo.on ? duo.players : 1;
    const bool up = plat_below() > 0;       // (a phone held upright: the picture's sides are off the screen, its top is full)
    float k = 1, mid = SCREEN_W / 2, held_y = 0, warn_y = up ? 146 : G.sing ? 150 : 96, shake_y = up ? 186 : warn_y + 36,
          maxw = up ? SCREEN_W - 2 * PORTRAIT_CROP - 30 : 640;
    if (n > 1) {
        float ox;
        const float far = duo_far_y(G.player_index);
        duo_slot(G.player_index, &k, &ox);
        mid = SCREEN_W * (ox + 1) / 2;
        held_y = duo_name_y(G.player_index) - 32;
        warn_y = held_y - 32;
        shake_y = far + 50;
        maxw = SCREEN_W / (float)n - 20;
    }
    char t[64];
    int held[3] = {battle.mine[0], battle.mine[1], battle.mine[2]}, held_n = battle.mine_n, coming = battle.warn_t > 0 ? battle.warn_atk : -1;
#ifndef __vita__
    if (getenv("GHV_BATTLESHOW"))       // tests: three in hand and one on its way, all the time
        held[0] = ATK_BROKEN, held[1] = ATK_WHAMMY, held[2] = ATK_LEFTY, held_n = 3, coming = ATK_DOUBLE;
#endif
    if (coming >= 0) {
        // the rival's attack on its way: a second's warning
        snprintf(t, sizeof(t), "INCOMING: %s", atk_names[coming]);
        const float sz = n > 1 ? 21 : up ? 22 : 28;
        float w = font_width(res.title, t, sz) + 28;
        w = w > maxw + 12 ? maxw + 12 : w;
        gfx_round_rect(mid - w / 2, warn_y, w, sz + 5, 6, RGBA(206, 52, 40, 235), RGBA(146, 22, 20, 235));
        gfx_round_rect(mid - w / 2 + 1.5f, warn_y + 1.5f, w - 3, sz + 2, 5, RGBA(58, 8, 9, 240), RGBA(34, 5, 6, 240));
        font_draw_fit(res.title, t, mid, warn_y + 2, sz, w - 20, RGBA(255, 128, 104, 255), ALIGN_CENTER);
    }
    // the GH3 attacks on you: the dead fret marked on its cup, the whammy to shake off
    if (battle.broken_lane >= 0 && !G.vocal) {
        float sx, sy, kk = 0.75f + 0.25f * sinf((float)G.t * 12);
        project(lane_x(battle.broken_lane), 0, 0, &sx, &sy);
        gfx_rect(sx - 30 * k, sy - 40 * k, 60 * k, 46 * k, RGBA(0, 0, 0, 150));
        font_draw_shadow(res.title, "X", sx, sy - 44 * k, 64 * k, RGBA(255, 60, 40, (int)(255 * kk)), ALIGN_CENTER);
        snprintf(t, sizeof(t), "TAP IT x%d", battle.broken_left);
        font_draw_shadow(res.ui, t, sx, sy - 44 * k - (n > 1 ? 14 : 20), n > 1 ? 15 : 18, RGBA(255, 206, 196, 255), ALIGN_CENTER);
    }
    if (battle.whammy_left > 0)
        font_draw_fit(res.title, n > 1 ? "WHAMMY IT OFF!" : "WHAMMY TO SHAKE IT OFF!", mid, shake_y, n > 1 ? 22 : 26, maxw * (n > 1 ? 0.7f : 1),
                      RGBA(255, 210, 90, (int)(170 + 85 * sinf((float)G.t * 10))), ALIGN_CENTER);
    if (!held_n)
        return;
    // the attacks in hand, the next one lit
    const uint32_t lit = RGBA(255, 214, 96, 255), dim = RGBA(196, 199, 208, 255);
    if (n > 1) {
        if (held_n > 1)
            snprintf(t, sizeof(t), "%s  +%d", atk_names[held[0]], held_n - 1);
        else
            snprintf(t, sizeof(t), "%s", atk_names[held[0]]);
        float w = font_width(res.ui, t, 17) + 24;
        w = w > maxw ? maxw : w;
        st_flat_plate(mid - w / 2, held_y, w, 26);
        font_draw_fit(res.ui, t, mid, held_y + 4, 17, w - 16, lit, ALIGN_CENTER);
        return;
    }
    const float x = up ? PORTRAIT_CROP + 10 : 12, y = up ? 196 : !G.sing ? 150 : G.vocal ? 206 : 240, w = up ? 128 : 204, h = up ? 23 : 28;
    for (int i = held_n - 1; i >= 0; i--) {
        st_flat_plate(x, y + i * (h + 4), w, h);
        font_draw_fit(res.ui, atk_names[held[i]], x + 12, y + i * (h + 4) + (h - 18) / 2, up ? 14 : 18, w - 24, i ? dim : lit, ALIGN_LEFT);
    }
    font_draw_shadow(res.ui, up ? "Star Power: attack" : "Star Power button: attack", x + 2, y - 20, up ? 13 : 15, RGBA(214, 217, 226, 255), ALIGN_LEFT);
}

static void draw_battle(void)
{
    if (!battle.on)
        return;
    // the tug of war across the top: your meter against the rival's, the split where they meet
    float me = G.rock < 0 ? 0 : G.rock, them = battle.rock < 0 ? 0 : battle.rock;
    draw_duel(me + them > 0.001f ? me / (me + them) : 0.5f, "YOU", (long)G.shown_score, rem_n > 1 ? "THE FIELD" : battle.name,
              battle.score, G.t < battle.rival_hit_until ? "HIT!" : "", true);
    draw_battle_me();
}

// (right: the edge they stand against; y: the first line's, below what's in that corner already)
static void draw_live_stats(float right, float y)
{
    int judged = G.hits + G.misses;
    if (!cfg.live_stats || !judged)
        return;
    char t[32];
    snprintf(t, sizeof(t), "%.1f%%", G.hits * 100.0 / judged);
    font_draw_shadow(res.ui, t, right - 16, y, 26, WHITE, ALIGN_RIGHT);
    const Sprite * star = atlas_get(res.hud, "hud_star_on");
    for (int i = 0, n = st_corner() ? 0 : stars_for(G.score); i < n; i++)      // (Stage Tour's corner has them)
        gfx_sprite(star, right - 34 - i * 20, y + 56, 18, 18, n >= 6 ? RGBA(255, 215, 90, 255) : WHITE);
    if (!G.misses && !G.overhits)
        font_draw_shadow(res.ui, "FC", right - 16, y + 28, 26, RGBA(255, 210, 60, 255), ALIGN_RIGHT);
}

// the hit window under the highway: each hit a tick, left early, right late, the old ones fading out
static void draw_timing_bar(void)
{
    if (!cfg.timing_bar)
        return;
    const float cx = SCREEN_W / 2, y = SCREEN_H - 16, half = 120;
    gfx_rect(cx - half, y, half * 2, 4, RGBA(0, 0, 0, 170));
    const float ok = 0.030f / (float)fmax(WINDOW, WIN_EARLY) * half;
    gfx_rect(cx - ok, y, ok * 2, 4, RGBA(70, 200, 90, 200));    // within 30 ms
    gfx_rect(cx - 1, y - 6, 2, 16, WHITE);
    int n = G.hit_log_n < HIT_LOG ? G.hit_log_n : HIT_LOG;
    for (int k = 1; k <= n; k++) {
        float off = G.hit_log[(G.hit_log_n - k) % HIT_LOG], d = fabsf(off);
        uint32_t c = d < 0.03f ? RGBA(120, 240, 140, 255) : d < 0.06f ? RGBA(250, 215, 90, 255) : RGBA(250, 130, 60, 255);
        gfx_rect(cx + off / (float)fmax(WINDOW, WIN_EARLY) * half - 1.5f, y - 5, 3, 14, fade_alpha(c, k == 1 ? 1 : 0.75f * (1 - (float)k / HIT_LOG)));
    }
}

enum { ST_PATH = 48 };
static int st_path(const float (*v)[2], const float * r, int n, float (*o)[2]);
static void st_fill(const float (*p)[2], int n, uint32_t top, uint32_t foot);
static void st_edge(const float (*p)[2], int n, float dx, float dy, float d0, float d1, uint32_t up, uint32_t side, uint32_t down, bool fade);
static void st_steel_edge(const float (*p)[2], int n);
static uint32_t st_mix(uint32_t a, uint32_t b, float t);
static void st_star2d(float cx, float cy, float R, uint32_t c_in, uint32_t c_out);

static int box_path(float x0, float y0, float x1, float y1, float r, float (*p)[2])
{
    const float v[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, rr[4] = {r, r, r, r};
    return st_path(v, rr, 4, p);
}

// A button to put a finger on: a steel frame, and in it a cap of coloured glass that goes in and lights up as it's pressed. (They were flat strips of colour on black, and see-through
// columns over the stage on its side: "phone mode too needs work" - the user)
static void glass_button(float x0, float y0, float x1, float y1, uint32_t c, float down)
{
    float p[ST_PATH][2];
    const float h = y1 - y0, r = fminf(15, h * 0.24f), in = fminf(6, h * 0.11f), sink = 2.5f * down;
    const uint32_t black = RGBA(0, 0, 0, 255), none = c & 0xffffffu;
    int n = box_path(x0, y0, x1, y1, r, p);
    st_edge((const float (*)[2])p, n, 0, 2, -3, 9, RGBA(0, 0, 0, 150), RGBA(0, 0, 0, 150), RGBA(0, 0, 0, 170), true);
    if (down > 0.01f) {
        gfx_blend(BLEND_ADD);
        const uint32_t g = none | (uint32_t)(150 * down) << 24;
        st_edge((const float (*)[2])p, n, 0, 0, -1, 20, g, g, g, true);
        gfx_blend(BLEND_ALPHA);
    }
    st_fill((const float (*)[2])p, n, RGBA(66, 68, 76, 255), RGBA(30, 31, 37, 255));
    st_steel_edge((const float (*)[2])p, n);
    n = box_path(x0 + in, y0 + in + sink, x1 - in, y1 - in + sink * 0.4f, r - in * 0.6f, p);
    st_edge((const float (*)[2])p, n, 0, 0, -0.5f, 2.6f, RGBA(6, 6, 8, 255), RGBA(6, 6, 8, 255), RGBA(6, 6, 8, 255), false);
    st_fill((const float (*)[2])p, n, st_mix(c, black, 0.42f - 0.42f * down), st_mix(c, black, 0.76f - 0.50f * down));
    // (the light in its upper edge, and the shine across the glass)
    st_edge((const float (*)[2])p, n, 0, 0, -2.6f, 0, st_mix(c, WHITE, 0.45f + 0.35f * down), st_mix(c, black, 0.25f - 0.25f * down), st_mix(c, black, 0.55f - 0.30f * down), false);
    const float gh = fminf((h - 2 * in) * 0.42f, 40);
    n = box_path(x0 + in + 4, y0 + in + 4 + sink, x1 - in - 4, y0 + in + 4 + gh + sink, fmaxf(2, r - in - 3), p);
    st_fill((const float (*)[2])p, n, RGBA(255, 255, 255, (int)(62 - 18 * down)), RGBA(255, 255, 255, 6));
}

// pause: two bars on a steel button. Star Power: a star, its name, and what's banked in ten lamps along its foot; all of it lit and beating when it's there to be used
static void pause_button(float x0, float y0, float x1, float y1)
{
    glass_button(x0, y0, x1, y1, RGBA(70, 76, 92, 255), 0);
    const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, h = (y1 - y0) * 0.40f, w = h * 0.32f;
    gfx_rect(cx - w * 1.6f, cy - h / 2, w, h, RGBA(236, 240, 246, 255));
    gfx_rect(cx + w * 0.6f, cy - h / 2, w, h, RGBA(236, 240, 246, 255));
}

static void star_button(float x0, float y0, float x1, float y1)
{
    const bool ready = G.sp >= 0.5f && !G.sp_active;
    const float beat = ready ? 0.45f + 0.35f * hud_beat(3) : G.sp_active ? 0.8f : 0, m = clamp01((float)G.sp), h = y1 - y0, cy = y0 + h * 0.42f, R = h * 0.25f;
    const uint32_t blue = RGBA(44, 150, 255, 255), ink = ready || G.sp_active ? RGBA(240, 250, 255, 255) : RGBA(150, 172, 200, 255);
    glass_button(x0, y0, x1, y1, st_mix(RGBA(38, 66, 104, 255), blue, beat), beat);
    st_star2d(x0 + h * 0.52f, cy, R, ink, ready || G.sp_active ? RGBA(120, 215, 255, 255) : RGBA(96, 118, 150, 255));
    font_draw_fit(res.display ? res.display : res.ui, "STAR POWER", x0 + h * 0.52f + R + 8, cy - h * 0.20f, h * 0.38f, x1 - x0 - h * 0.52f - R - 20, ink, ALIGN_LEFT);
    const float l = x0 + h * 0.24f, w = (x1 - x0 - h * 0.48f) / 10;
    for (int k = 0; k < 10; k++)
        gfx_rect(l + k * w + 1, y1 - h * 0.24f, w - 2, h * 0.09f, m * 10 > k + 0.5f ? G.sp_active ? WHITE : RGBA(110, 220, 255, 255) : RGBA(10, 18, 30, 200));
}

// how far each of a phone's buttons is down now (they go in at once and come out in a tenth of a second)
static float pad_down(int l)
{
    static float d[32];
    static double at[32];
    const bool on = G.held & (1u << l);
    const float dt = (float)(G.t - at[l & 31]);
    at[l & 31] = G.t;
    return d[l & 31] = on ? 1 : fmaxf(0, d[l & 31] - (dt < 0 || dt > 0.3f ? 1 : dt * 10));
}

// held upright, the top of the strip under the picture: pause and Star Power, the song's name
static void portrait_chips(void)
{
    // drawn where touch_button says the fingers find them (the picture's corners are small up there). Star Power's always there, lit when it's ready
    float bx0, by0, bx1, by1;
    if (touch_button(TB_PAUSE, &bx0, &by0, &bx1, &by1))
        pause_button(bx0 + 40, by0 - SCREEN_H, bx1, by1 - SCREEN_H);
    if (touch_button(TB_STAR, &bx0, &by0, &bx1, &by1))
        star_button(bx0, by0 - SCREEN_H, bx1, by1 - SCREEN_H);
    if (G.song && PORTRAIT_NAME > 0) {
        // the song's name under the chips, when the strip has room for it
        const float ny = PORTRAIT_CHIPS - 2, w = SCREEN_W - 2 * PORTRAIT_CROP - 28;
        font_draw_fit(res.display ? res.display : res.ui, G.song->name, PORTRAIT_CROP + 14, ny, 27, w * 0.64f, RGBA(240, 243, 248, 255), ALIGN_LEFT);
        font_draw_fit(res.ui, G.song->artist, SCREEN_W - PORTRAIT_CROP - 14, ny + 6, 18, w * 0.34f, RGBA(255, 200, 96, 255), ALIGN_RIGHT);
    }
}

// a singer's, held upright: the same buttons and name, and where the others have their pads the notes to sing, big, in a pane of dark glass, and the words under them. (It was the whole wide
// picture in miniature at the top, its strip a finger's width tall, a grey PAUSE in the old lettering and most of the screen black)
static void draw_portrait_vox(float below)
{
    gfx_below_begin(below);
    portrait_chips();
    const float top = below - PORTRAIT_BAND, band = PORTRAIT_BAND - 14, h = fmaxf(58, fminf(136, band * 0.52f)), x0 = PORTRAIT_CROP + 6, x1 = SCREEN_W - PORTRAIT_CROP - 6;
    float p[ST_PATH][2];
    int n = box_path(x0, top, x1, top + h, 10, p);
    st_edge((const float (*)[2])p, n, 0, 2, -3, 8, RGBA(0, 0, 0, 150), RGBA(0, 0, 0, 150), RGBA(0, 0, 0, 170), true);
    st_fill((const float (*)[2])p, n, RGBA(66, 68, 76, 255), RGBA(30, 31, 37, 255));
    st_steel_edge((const float (*)[2])p, n);
    n = box_path(x0 + 5, top + 5, x1 - 5, top + h - 5, 6, p);
    st_fill((const float (*)[2])p, n, RGBA(5, 17, 24, 255), RGBA(3, 9, 14, 255));
    st_edge((const float (*)[2])p, n, 0, 0, -1.4f, 0, RGBA(2, 4, 6, 255), RGBA(20, 52, 62, 255), RGBA(44, 118, 130, 255), false);
    gfx_clip(x0 + 6, SCREEN_H + top + 5, x1 - x0 - 12, h - 10);
    vox_lane(G.t + cfg.video_ms / 1000.0, PORTRAIT_CROP, SCREEN_W - PORTRAIT_CROP, top + 6, h - 12);
    gfx_clip_off();
    vox_big_lyrics(G.t, SCREEN_W / 2, x1 - x0 - 12, top + h + 12, below - 12);
    gfx_below_end();
    gfx_2d();
}

// held upright: the frets under the picture, tall buttons in the lanes' colours; the open note or the kick a bar across the top of them
static void draw_portrait_pads(float below)
{
    // under the picture: the pads as on its side (one hand or two), a band at the bottom where the thumbs and fingers
    // are; over them the song's name, and pause and Star Power in reach
    gfx_below_begin(below);             // (its background went down before the HUD: draw_hud)
    const float band = PORTRAIT_BAND, top = below - band;
    portrait_chips();
    const float pt = top + (open_bar() ? 60 : 0);
    for (int k = 0; k < G.lanes; k++) {
        const int l = pad_lane(k);
        float x0, x1, t0, r0;
        pad_rect(k, &x0, &x1, &t0, &r0);
        glass_button(x0 + 4, pt, x1 - 4, below - 16, lane_colour[lane_art(l)], pad_down(l));
    }
    if (open_bar()) {
        float ax0, ax1, at0, ar0, b0, b1;
        pad_rect(0, &ax0, &ax1, &at0, &ar0);
        pad_rect(G.lanes - 1, &b0, &b1, &at0, &ar0);
        glass_button(ax0 + 4, top, b1 - 4, top + 52, lane_colour[6], pad_down(LANE_OPEN));
        font_draw(res.display ? res.display : res.ui, G.drums ? "KICK" : "OPEN", SCREEN_W / 2, top + 13, 24, WHITE, ALIGN_CENTER);
    }
    gfx_below_end();
    gfx_2d();
}

static void draw_touch_pads(void)
{
    float t = (float)G.t;
    float below = plat_below();
    if (below > 0 && game_touch_pads && !G.vocal && !G.view_mode && G.lanes > 0) {
        draw_portrait_pads(below);
        return;
    }
    if (G.vocal && !G.view_mode && !G.paused) {
        if (below > 0)
            draw_portrait_vox(below);
        else if (game_touch_pads) {
            float x0, y0, x1, y1;
            if (touch_button(TB_PAUSE, &x0, &y0, &x1, &y1))
                pause_button(x0, y0, x1, y1);
            if (touch_button(TB_STAR, &x0, &y0, &x1, &y1))
                star_button(x0, y0, x1, y1);
        }
        return;
    }
    if (game_touch_pads && !G.vocal && !G.view_mode && G.lanes > 0) {
        // the frets as pads to play on: each lane's colour along the bottom, lit while a finger's on it; the two top
        // corners pause and set Star Power off
        // nothing over the highway or the HUD: a fingertip-thick strip of each pad's colour along the bottom edge and
        // its column lit softly while it's held (the cups on the highway light up as well); thumbs: rings in the corners
        bool thumbs = cfg.touch_frets == 2;     // big round buttons where the thumbs rest, the columns over them faint
        for (int k = 0; k < G.lanes; k++) {
            int l = pad_lane(k);
            float x0, x1, top, reach;
            pad_rect(k, &x0, &x1, &top, &reach);
            uint32_t c = lane_colour[lane_art(l)];
            bool down = G.held & (1u << l);
            if (thumbs) {
                // the column a thumb sweeps (faint), and at its foot a big button in the lane's colour
                gfx_rect_grad(x0 + 3, reach, x1 - x0 - 6, SCREEN_H - reach, ALPHA(c, 0), ALPHA(c, down ? 90 : 26));
                float d = fminf(x1 - x0 - 8, 118), cxp = (x0 + x1) / 2, cyp = SCREEN_H - d / 2 - 12;
                char nm[16];
                snprintf(nm, sizeof(nm), "cup_%d", lane_art(l));
                if (down) {
                    gfx_blend(BLEND_ADD);
                    gfx_sprite(atlas_get(res.game, "cup_glow"), cxp - d, cyp - d, d * 2, d * 2, ALPHA(c, 220));
                    gfx_blend(BLEND_ALPHA);
                }
                gfx_sprite(atlas_get(res.game, nm), cxp - d / 2, cyp - d * 0.45f, d, d * 0.9f, down ? WHITE : RGBA(255, 255, 255, 200));
                continue;
            }
            // a button along the bottom edge under each finger, and over it, where a finger counts too, a breath of its colour rising off it; held, a column of light. (The stage is seen
            // through it: five tinted panes with their edges drawn stood over it)
            const float d = pad_down(l), y0 = SCREEN_H - PAD_H;
            gfx_rect_grad(x0 + 6, y0 - 150 - 60 * d, x1 - x0 - 12, 150 + 60 * d, ALPHA(c, 0), ALPHA(c, (int)(26 + 90 * d)));
            glass_button(x0 + 5, y0, x1 - 5, SCREEN_H - 5, c, d);
        }
        if (open_bar() && cfg.touch_frets != 2) {
            // the open note / the kick: the screen either side of the pads, marked by a strip of its own colour
            float ox0, ox1, ot, orr, lx0, lx1;
            pad_rect(0, &ox0, &ox1, &ot, &orr);
            pad_rect(G.lanes - 1, &lx0, &lx1, &ot, &orr);
            const uint32_t c = lane_colour[6];
            const float d = pad_down(LANE_OPEN), l_ = -gfx_over_x() + 6, r_ = SCREEN_W + gfx_over_x() - 6;
            if (ox0 - 6 - l_ > 24)
                glass_button(l_, SCREEN_H - PAD_H * 0.7f, ox0 - 6, SCREEN_H - 5, c, d);
            if (r_ - lx1 - 6 > 24)
                glass_button(lx1 + 6, SCREEN_H - PAD_H * 0.7f, r_, SCREEN_H - 5, c, d);
        } else if (open_bar()) {
            bool down = G.held & (1u << LANE_OPEN);
            // thumbs: the strip over the right thumb's columns
            gfx_rect(SCREEN_W - 300, SCREEN_H * 0.4f - 34, 300, 30, ALPHA(lane_colour[6], down ? 200 : 70));
            font_draw(res.ui, G.drums ? "KICK" : "OPEN", SCREEN_W - 150, SCREEN_H * 0.4f - 31, 18, WHITE, ALIGN_CENTER);
        }
        if (plat_below() <= 0) {
            // on its side: the pause chip in its corner, Star Power's in the other when strumming (both where the
            // fingers find them: touch_button)
            float bx0, by0, bx1, by1;
            if (touch_button(TB_PAUSE, &bx0, &by0, &bx1, &by1)) {
                pause_button(bx1 - 74, 8, bx1 - 8, 52);
            }
            bool ready = G.sp >= 0.5f && !G.sp_active;
            if (touch_button(TB_STAR, &bx0, &by0, &bx1, &by1)) {
                star_button(bx0 + 8, by0 + 8, bx1 - 4, by0 + 60);
            } else if (ready) {
                // ready: the upper screen says where to tap
                float b = 0.6f + 0.4f * sinf(t * 7);
                float cx = SCREEN_W / 2;
                gfx_rect_grad(cx - 230, 96, 460, 46, RGBA(40, 150, 255, (int)(150 * b)), RGBA(40, 150, 255, (int)(60 * b)));
                font_draw_shadow(res.ui, "TAP UP HERE: STAR POWER", cx, 106, 24,
                                 RGBA(235, 248, 255, (int)(255 * (0.7f + 0.3f * b))), ALIGN_CENTER);
            }
        }
    }
}

// the song across the top (how far in) and its card at the start: one for the screen, even with several playing
static void st_quad(const float q[4][2], uint32_t c0, uint32_t c1);
static void st_star2d(float cx, float cy, float R, uint32_t c_in, uint32_t c_out);
static void st_arc(float cx, float cy, float r0, float r1, float a0, float sweep, uint32_t c);
static void st_digit(float x, float y, float w, float h, int d, uint32_t on);

// the clock and the stars are on the right rail, as the score and the streak are on the left one (a singer has no rail, and several players' are too small: theirs are at the screen's edge)
static bool st_corner(void);
static bool st_on_rail(void)
{
    return st_corner() && !G.vocal;
}

static bool st_corner(void)
{
    return cfg.hud_style == 1 && G.song && G.song->length_ms > 0 && plat_below() <= 0 && !duo.on;
}

// where its first plate goes: under the singer's strip, the song's words, a duel's bar
static float st_corner_top(void)
{
    return strip_on() ? 80 + (duel_top() > 40 ? 94 : duel_top() > 0 ? 66 : 0) : (corner_low() ? 70 : 22) + (duel_top() > 0 ? (corner_low() ? duel_top() : 34) : 0);
}

static void draw_fps(float right)
{
    if (!cfg.show_fps || !G.fps)        // (the song's first second isn't counted yet: not a "0 fps")
        return;
    // the rate drawn, and (Rate and time) the time a frame took and the cap it's meant to keep to
    char t[64];
    if (cfg.show_fps == 1)
        snprintf(t, sizeof(t), "%d fps", G.fps);
    else if (G.fps > 0 && cfg.fps_cap > 0)
        snprintf(t, sizeof(t), "%d/%d fps  %.1f ms", G.fps, cfg.fps_cap, 1000.0 / G.fps);
    else if (G.fps > 0)
        snprintf(t, sizeof(t), "%d fps  %.1f ms", G.fps, 1000.0 / G.fps);
    else
        snprintf(t, sizeof(t), "- fps");
    if (plat_below() <= 0)      // (small, out of the way: it's not part of the show)
        font_draw(res.ui, t, right - 10, SCREEN_H - 22 - (game_touch_pads ? G.vocal ? 66 : PAD_H : 0), 13, RGBA(255, 255, 255, 150), ALIGN_RIGHT);
    else
        font_draw_shadow(res.ui, t, right - 10, SCREEN_H - 30, 20, WHITE, ALIGN_RIGHT);
}

static bool poster_up;                  // the gig's poster is in the top right corner this frame

// what the clock and the stars are made of, wherever they hang: the clock's face; mm:ss in the LCD's digits (its width back); five stars in a row, each gold as it's earned, the next one
// filling as the score climbs
static void st_clock(float cx, float cy, float r)
{
    const uint32_t c = RGBA(80, 200, 235, 255);
    st_arc(cx, cy, r * 0.74f, r, 0, 6.2832f, c);
    const float h1[4][2] = {{cx - 0.7f, cy}, {cx + 0.7f, cy}, {cx + 0.7f, cy - r * 0.62f}, {cx - 0.7f, cy - r * 0.62f}};
    const float h2[4][2] = {{cx, cy - 0.7f}, {cx + r * 0.5f, cy - 0.7f}, {cx + r * 0.5f, cy + 0.7f}, {cx, cy + 0.7f}};
    st_quad(h1, c, c);
    st_quad(h2, c, c);
}

static float st_time(float x, float y, float dw, float dh, int left)
{
    const float step = dw * 1.42f, x0 = x;
    left = left < 0 ? 0 : left > 5999 ? 5999 : left;
    const int dg[4] = {left / 600, left / 60 % 10, left % 60 / 10, left % 10};
    for (int k = 0; k < 4; k++, x += step) {
        if (k == 2) {
            gfx_rect(x + dw * 0.08f, y + dh * 0.27f, dw * 0.2f, dw * 0.2f, RGBA(242, 246, 252, 255));
            gfx_rect(x + dw * 0.03f, y + dh * 0.65f, dw * 0.2f, dw * 0.2f, RGBA(242, 246, 252, 255));
            x += dw * 0.55f;
        }
        st_digit(x, y, dw, dh, dg[k], RGBA(246, 247, 248, 255));
    }
    return x - step + dw - x0;
}

static int st_stars(float * part)
{
    static const double cutg[6] = {0.06, 0.12, 0.2, 0.47, 0.78, 1.15}, cutb[6] = {0.05, 0.1, 0.19, 0.47, 0.78, 1.15};
    const double * cut = G.part_id == PART_BASS ? cutb : cutg;
    const int st = stars_for(G.score);
    *part = 0;
    if (st < 5 && G.base_score > 0) {
        const double lo = st ? cut[st - 1] * G.base_score : 0, hi = cut[st] * G.base_score;
        *part = hi > lo ? clamp01((float)((G.score - lo) / (hi - lo))) : 0;
    }
    return st;
}

static void st_stars_row(float x0, float stepx, float cy, float R0)
{
    float part;
    const int st = st_stars(&part);
    if (st > G.ev.stars)
        G.ev.star = G.t;
    G.ev.stars = st;
    const float pop = ev_at(G.ev.star, 0.7f);
    if (pop < 1) {
        // (a new one's light first, thrown out behind it; all of them for the sixth, the gold)
        gfx_blend(BLEND_ADD);
        for (int k = st >= 6 ? 0 : st - 1; k < (st >= 6 ? 5 : st) && k >= 0; k++)
            st_star2d(x0 + k * stepx, cy, R0 * (1 + 2.4f * pop * (2 - pop)), RGBA(255, 226, 130, (int)(170 * (1 - pop) * (1 - pop))), RGBA(255, 170, 40, 0));
        gfx_blend(BLEND_ALPHA);
    }
    for (int k = 0; k < 5; k++) {
        const float cx = x0 + k * stepx;
        const bool gold = st >= 6;
        const float R = R0 * (pop < 1 && (gold || k == st - 1) ? 1 + 0.55f * sinf(3.14159f * fminf(1, pop * 1.6f)) * (1 - pop) : 1);
        if (k < st || gold) {
            st_star2d(cx, cy, R, gold ? RGBA(255, 255, 235, 255) : RGBA(255, 236, 160, 255), gold ? RGBA(255, 210, 90, 255) : RGBA(240, 168, 40, 255));
            continue;
        }
        // (pressed into the plate, as the digits' unlit strokes, and its edge catching the light: dark on dark they weren't there)
        st_star2d(cx, cy + 0.7f, R * 1.10f, RGBA(92, 94, 99, 255), RGBA(84, 86, 91, 255));
        st_star2d(cx, cy, R * 1.02f, RGBA(24, 24, 26, 255), RGBA(17, 17, 19, 255));
        if (k == st && part > 0.02f)        // (the one being earned: its light coming up with the score)
            st_star2d(cx, cy, R, RGBA(255, 236, 160, (int)(255 * part)), RGBA(240, 168, 40, (int)(255 * part)));
    }
}

static void draw_song_top(void)
{
    poster_up = false;
    const bool upright_view = plat_below() > 0;
    // song progress
    double len = G.song->length_ms / 1000.0;
    if (len > 0) {
        float f = (float)(G.t / len);
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        if (!cfg.no_progress && (upright_view ? G.vocal || !strip_on() : !strip_on() && cfg.hud_style != 1)) {   // (the corner box has the time)
            // across the top: how far in, the chart's sections as ticks, a bright head; the section you're in named
            // under its start for a moment as it begins
            const float y0 = -gfx_over_y();         // (the screen's own top)
            // from one edge of the screen to the other: past 16:9 on a wide one; held upright, of what's in sight - the bar's
            // start was off the screen, so it stood empty for the song's first quarter
            const float bx = upright_view ? PORTRAIT_CROP : -gfx_over_x(), bw = SCREEN_W - 2 * bx;
            gfx_rect(bx, y0, bw, 5, RGBA(0, 0, 0, 120));
            gfx_rect_grad(bx, y0, bw * f, 5, RGBA(255, 200, 80, 210), RGBA(220, 120, 30, 210));
            const Chart * ch = G.chart;
            int ns = ch ? (ch->own_sections ? ch->section_count : ch->section_count) : 0;
            const Section * secs = ch ? (ch->own_sections ? ch->own_sections : ch->sections) : NULL;
            for (int i = 0; secs && i < ns; i++) {
                float sx = (float)(secs[i].time / 1e6 / len) * bw;
                if (sx > 2 && sx < bw - 2)
                    gfx_rect(bx + sx, y0, 1, 7, RGBA(255, 255, 255, 110));
            }
            gfx_rect(bx + bw * f - 2, y0, 4, 7, RGBA(255, 250, 230, 240));
        }
    }
    if ((st_corner() && !st_on_rail()) || (duo_st() && len > 0)) {
        // (no rail to hang on - a singer, several players here: the two plates come in from the screen's own edge, their far end past it. Set down in the open they hung in the air)
        const float ph = SCREEN_H * 0.042f, pw = SCREEN_W * 0.195f, edge_ = SCREEN_W + (gfx_over_x() > 0 ? gfx_over_x() : 0), gap = 6, top = st_corner_top(), l = edge_ - pw, in = ph * 0.5f;
        st_flat_plate(l, top, pw + 8, ph);
        st_clock(l + ph * 0.62f, top + ph / 2, ph * 0.3f);
        const float dh = ph * 0.56f, dw = dh * 0.5f, tw = dw * (3 * 1.42f + 1.55f);
        st_time(edge_ - in - tw, top + ph / 2 - dh / 2, dw, dh, (int)(len - (G.t > 0 ? G.t : 0) + 0.5));
        {
            // the song's run: a fine line along the plate's foot
            const float x0 = l + ph * 1.15f, x1 = edge_ - in, y = top + ph - 3.5f;
            gfx_rect(x0, y, x1 - x0, 2, RGBA(255, 255, 255, 22));
            gfx_rect(x0, y, (x1 - x0) * clamp01((float)(G.t / len)), 2, RGBA(96, 214, 248, 255));
        }
        if (!duo.on) {
            const float t2 = top + ph + gap;
            st_flat_plate(l, t2, pw + 8, ph);
            st_stars_row(l + ph * 0.72f, (pw - in - ph * 1.1f) / 4, t2 + ph / 2, ph * 0.36f);
        }
    }
    draw_run_goal();
    draw_run_items();
    // held upright only the picture's middle shows: what goes by its sides goes by the screen's
    // the song's card at the start
    if (G.t < 4.5 && (G.vocal || !strip_on()) && upright_view) {
        // held upright the song's name is under the picture already: the card is the part and the venue, small
        float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t);
        a = a > 1 ? 1 : a;
        char t[128];
        const char * al = G.arcade ? (G.arc_solo ? (G.lanes == 4 ? "Arcade 4-Lane Solo Mix" : "Arcade 5-Lane Solo Mix")
                                                    : (G.lanes == 4 ? "Arcade 4-Lane" : "Arcade 5-Lane"))
                                   : part_name(G.part_id);
        if (G.venue_title)
            snprintf(t, sizeof(t), "%s  %s   at %s", al, diff_name(G.diff), G.venue_title);
        else
            snprintf(t, sizeof(t), "%s  %s", al, diff_name(G.diff));
        float w = SCREEN_W - 2 * PORTRAIT_CROP;
        gfx_rect(PORTRAIT_CROP, 232, w, 34, RGBA(0, 0, 0, (int)(170 * a)));
        font_draw_fit(res.ui, t, SCREEN_W / 2, 238, 20, w - 16, with_alpha(RGBA(230, 230, 230, 255), a), ALIGN_CENTER);
    } else if (G.t < 4.5 && !strip_on()) {
        // the song's card slides in from the left, the cover beside the name, and fades out as the notes arrive
        float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t);
        if (a > 1)
            a = 1;
        float in = (float)(G.t + G.lead_in) / 0.45f;
        in = in < 0 ? 0 : in > 1 ? 1 : in;
        float dx = -560 * (1 - in) * (1 - in) * (1 - in);
        {
            // the venue's own gig poster (World Tour's), on the right, as its loading screen shows where you're playing
            static Tex * poster;
            static char poster_zone[24];
            if (G.venue_zone[0] && strcmp(poster_zone, G.venue_zone)) {
                snprintf(poster_zone, sizeof(poster_zone), "%s", G.venue_zone);
                tex_free(poster);
                poster = NULL;
                const char * dirs[2] = {plat_data_dir(), plat_asset_dir()};
                for (int i = 0; i < 2 && !poster; i++) {
                    char p[600];
                    snprintf(p, sizeof(p), "%sdisc/ui/poster_%s.png", dirs[i], G.venue_zone);
                    FILE * pf = fopen(p, "rb");
                    if (pf) {
                        fclose(pf);
                        poster = tex_load(p, TEX_MIPMAP);
                    }
                }
            }
            // (a Tour song's goals are there too. Stage Tour's HUD has its bars in that corner; practising isn't a gig, and it'd be back at every run)
            if (poster && cfg.hud_style != 1 && !practice.on && !rgoal.n) {
                poster_up = true;
                float px = SCREEN_W - 196 + 560 * (1 - in) * (1 - in) * (1 - in);
                gfx_rect(px - 5, 52 - 5, 180 + 10, 180 + 10, RGBA(0, 0, 0, (int)(170 * a)));
                const Sprite ps = sprite_whole(poster);
                gfx_sprite(&ps, px, 52, 180, 180, with_alpha(WHITE, a));
                // World Tour's posters are frames with the bill left blank (its loading screen prints it in): the
                // night's bill on it, as a gig poster has, rather than an empty middle
                float cx = px + 90;
                gfx_rect(px + 30, 100, 120, 92, RGBA(0, 0, 0, (int)(120 * a)));
                font_draw_shadow(res.ui, "TONIGHT", cx, 104, 14, with_alpha(RGBA(255, 215, 120, 255), a), ALIGN_CENTER);
                char up[96];
                snprintf(up, sizeof(up), "%s", G.song->artist);
                for (char * c = up; *c; c++)
                    *c = (char)toupper((unsigned char)*c);
                float fs = 22, uw = font_width(res.title, up, fs);
                if (uw > 112)
                    fs = fmaxf(12, fs * 112 / uw);      // (smaller to fit, not cut short)
                font_draw_fit(res.title, up, cx, 122 + (22 - fs) * 0.5f, fs, 112, with_alpha(WHITE, a), ALIGN_CENTER);
                font_draw_shrink(res.ui, G.song->name, cx, 150, 16, 0.7f, 112, with_alpha(RGBA(235, 230, 220, 255), a), ALIGN_CENTER);
                if (G.venue_title)
                    font_draw_fit(res.ui, G.venue_title, cx, 172, 12, 112, with_alpha(RGBA(200, 195, 185, 255), a), ALIGN_CENTER);
            }
        }
        float tx = G.art ? 128 : 24;
        gfx_rect_grad(dx, 40, 560, 110, RGBA(0, 0, 0, (int)(200 * a)), RGBA(0, 0, 0, (int)(120 * a)));
        gfx_rect(dx, 148, 560 * in, 3, with_alpha(RGBA(255, 200, 90, 255), a));
        if (G.art) {
            const Sprite art = sprite_whole(G.art);
            gfx_sprite(&art, dx + 16, 48, 96, 96, with_alpha(WHITE, a));
        }
        font_draw_shrink(res.title, G.song->name, dx + tx, 44, 52, 0.55f, 540 - tx, with_alpha(RGBA(255, 210, 90, 255), a), ALIGN_LEFT);
        font_draw_fit(res.ui, G.song->artist, dx + tx + 2, 100, 28, 540 - tx, with_alpha(WHITE, a), ALIGN_LEFT);
        char t[128];
        const char * al = G.arcade ? (G.arc_solo ? (G.lanes == 4 ? "Arcade 4-Lane Solo Mix" : "Arcade 5-Lane Solo Mix")
                                                    : (G.lanes == 4 ? "Arcade 4-Lane" : "Arcade 5-Lane"))
                                   : part_name(G.part_id);
        if (G.venue_title)
            snprintf(t, sizeof(t), "%s  %s   at %s", al, diff_name(G.diff), G.venue_title);
        else
            snprintf(t, sizeof(t), "%s  %s", al, diff_name(G.diff));
        font_draw_fit(res.ui, t, dx + tx + 2, 126, 20, 540 - tx, with_alpha(RGBA(200, 200, 200, 255), a), ALIGN_LEFT);
    }
}

// Stage Tour's Arcade HUD (its footage): the score and the streak on two dark plates, a trophy and a note before them,
// against the highway's left rail a third of the way up; the multiplier in a ring under them; the rock meter as a
// column of lamps up the left rail, red to green; Star Power as a bar up the right one
// a seven-segment digit as Stage Tour's (its recording, four times its size): upright, thin strokes cut to fit each other at the corners, the unlit ones
// pressed into the face (darker than it: they were lighter, a row of grey 8s in front of every number); d < 0: none of them lit
static void st_digit(float x, float y, float w, float h, int d, uint32_t on)
{
    static const uint8_t seg[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    const uint8_t m = d >= 0 && d <= 9 ? seg[d] : 0;
    const float t = w * 0.17f, g = w * 0.055f, H = h / 2, G_ = g / 2, u = t / 2;
    // a, b, c, d, e, f: top, top right, bottom right, bottom, bottom left, top left
    const float q[6][4][2] = {
        {{g, 0}, {w - g, 0}, {w - g - t, t}, {g + t, t}},
        {{w, g}, {w, H - G_}, {w - t, H - u - G_}, {w - t, g + t}},
        {{w, H + G_}, {w, h - g}, {w - t, h - g - t}, {w - t, H + u + G_}},
        {{g + t, h - t}, {w - g - t, h - t}, {w - g, h}, {g, h}},
        {{0, H + G_}, {t, H + u + G_}, {t, h - g - t}, {0, h - g}},
        {{0, g}, {t, g + t}, {t, H - u - G_}, {0, H - G_}},
    };
    const uint32_t off = RGBA(0, 0, 0, 74);
    gfx_tex(NULL);
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int k = 0; k < 6; k++) {
        const uint32_t c = (m >> k) & 1 ? on : off, cc[4] = {c, c, c, c};
        const float p[4][3] = {{x + q[k][0][0], y + q[k][0][1], 0}, {x + q[k][1][0], y + q[k][1][1], 0}, {x + q[k][2][0], y + q[k][2][1], 0}, {x + q[k][3][0], y + q[k][3][1], 0}};
        gfx_quad(p, uv, cc);
    }
    const uint32_t c = m & 0x40 ? on : off, cc[4] = {c, c, c, c};
    const float l = x + g, r = x + w - g, mid = y + H;
    const float hi[4][3] = {{l, mid, 0}, {l + u, mid - u, 0}, {r - u, mid - u, 0}, {r, mid, 0}}, lo[4][3] = {{l, mid, 0}, {r, mid, 0}, {r - u, mid + u, 0}, {l + u, mid + u, 0}};
    gfx_quad(hi, uv, cc);
    gfx_quad(lo, uv, cc);
}

static void st_quad(const float q[4][2], uint32_t c0, uint32_t c1)
{
    const float p[4][3] = {{q[0][0], q[0][1], 0}, {q[1][0], q[1][1], 0}, {q[2][0], q[2][1], 0}, {q[3][0], q[3][1], 0}};
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t c[4] = {c0, c0, c1, c1};
    gfx_tex(NULL);
    gfx_quad(p, uv, c);
}

// an LCD number right-aligned at x: every place there, the ones it doesn't use unlit, a point at the thousands
static void st_number(float right, float y, float dw, float dh, long v, int places, uint32_t on)
{
    char num[24];
    snprintf(num, sizeof(num), "%*ld", places, v);
    const float gap = dw * 0.42f;
    for (int c = 0; c < places; c++) {
        const float x = right - (places - c) * dw - (places - c - 1) * gap;
        st_digit(x, y, dw, dh, num[c] == ' ' ? -1 : num[c] - '0', on);
        if (num[c] != ' ' && c + 1 < places && (places - c - 1) % 3 == 0) {
            const float px = x + dw + gap * 0.5f, w = dw * 0.085f, h = dh * 0.17f, t = y + dh * 1.02f - h;
            const float q[4][2] = {{px - w, t}, {px + w, t}, {px + w * 0.8f, t + h}, {px - w * 1.4f, t + h}};
            st_quad(q, on, on);
        }
    }
}

static uint32_t st_mix(uint32_t a, uint32_t b, float t)
{
    uint32_t o = 0;
    for (int k = 0; k < 32; k += 8) {
        const float x = (float)((a >> k) & 255), y = (float)((b >> k) & 255);
        o |= (uint32_t)(x + (y - x) * t + 0.5f) << k;
    }
    return o;
}

// a ring from radius r0 to r1 round (cx, cy), from angle a0 sweeping `sweep` (radians), smooth: a colour at its top shading to another at its foot, as a rounded
// part is lit. (Eight sines and cosines a slice of it, a thousand and more a frame for the dial: one pair a slice now, none for a whole ring)
static void st_arc_lit(float cx, float cy, float r0, float r1, float a0, float sweep, uint32_t c_top, uint32_t c_bot)
{
    enum { ROUND = 64 };
    static float rc[ROUND + 1], rs[ROUND + 1];
    if (rc[0] == 0)
        for (int k = 0; k <= ROUND; k++)
            rc[k] = cosf(k * 6.2831853f / ROUND), rs[k] = sinf(k * 6.2831853f / ROUND);
    const bool whole = a0 == 0 && sweep > 6.283f;
    const int seg = whole ? ROUND : (int)(fabsf(sweep) / 6.2831853f * ROUND) + 1;
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    gfx_tex(NULL);
    float c0 = whole ? 1 : cosf(a0), s0 = whole ? 0 : sinf(a0);
    for (int k = 0; k < seg; k++) {
        const float t = a0 + sweep * (k + 1) / seg, c1 = whole ? rc[k + 1] : cosf(t), s1 = whole ? rs[k + 1] : sinf(t);
        const uint32_t c = c_top == c_bot ? c_top : st_mix(c_top, c_bot, ((s0 + s1) / 2 + 1) / 2);        // 0 at the top (screen y up), 1 at the foot
        const float q[4][3] = {{cx + c0 * r1, cy + s0 * r1, 0}, {cx + c1 * r1, cy + s1 * r1, 0}, {cx + c1 * r0, cy + s1 * r0, 0}, {cx + c0 * r0, cy + s0 * r0, 0}};
        const uint32_t cc[4] = {c, c, c, c};
        gfx_quad(q, uv, cc);
        c0 = c1, s0 = s1;
    }
}

static void st_arc(float cx, float cy, float r0, float r1, float a0, float sweep, uint32_t c)
{
    st_arc_lit(cx, cy, r0, r1, a0, sweep, c, c);
}

// a ring that's gone by its outside: a round thing's shadow
static void st_arc_fade(float cx, float cy, float r0, float r1, uint32_t c)
{
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t cc[4] = {c & 0xffffffu, c & 0xffffffu, c, c};
    gfx_tex(NULL);
    for (int k = 0; k < 32; k++) {
        const float a = k * 6.2831853f / 32, b = (k + 1) * 6.2831853f / 32, ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
        const float q[4][3] = {{cx + ca * r1, cy + sa * r1, 0}, {cx + cb * r1, cy + sb * r1, 0}, {cx + cb * r0, cy + sb * r0, 0}, {cx + ca * r0, cy + sa * r0, 0}};
        gfx_quad(q, uv, cc);
    }
}

// a point on the board (x across, z up the highway) on the HUD's page
static void st_pt(float x, float z, float * sx, float * sy)
{
    project(x, 0, z, sx, sy);
    hud_local(sx, sy);
}

static void st_wquad(float x0, float x1, float z0, float z1, uint32_t c_near, uint32_t c_far)
{
    float a[2], b[2], c[2], d[2];
    st_pt(x0, z0, &a[0], &a[1]), st_pt(x1, z0, &b[0], &b[1]), st_pt(x1, z1, &c[0], &c[1]), st_pt(x0, z1, &d[0], &d[1]);
    const float q[4][2] = {{d[0], d[1]}, {c[0], c[1]}, {b[0], b[1]}, {a[0], a[1]}};
    st_quad(q, c_far, c_near);
}

// Stage Tour's rail on one side of the board (side -1 left, 1 right), laid in the highway's own space so it follows any
// camera: a gunmetal frame from under the keys up to `ztop` (it holds the meter, nothing more: above it the board runs
// on bare), a light lip outside, the meter set in it as thin bars lit to `level` (the crowd's colours, or Stage Power's
// teal), an empty dark slot at its foot
#define ST_RAIL_W 0.37f
// a corner of the meters' housing, y over the board (under it: its thickness)
static void st_pt3(float x, float y, float z, float p[3])
{
    project(x, y, z, &p[0], &p[1]);
    hud_local(&p[0], &p[1]);
    p[2] = 0;
}

// a pixel of the screen, on the HUD's page
static float st_px(void)
{
#ifdef __vita__
    return 1 / hud_s;
#else
    static int w, h;
    static double at = -1;
    if (at != G.t || !h)
        gfx_window_size(&w, &h), at = G.t;
    const float a = w > 0 ? (float)SCREEN_W / w : 1, b = h > 0 ? (float)SCREEN_H / h : 1;
    return fmaxf(a, b) / hud_s;
#endif
}

// A flat piece of the rail, each of its sides ending in a pixel that thins out: cut hard they were stairs all the way up the board on a big screen (twice sampled, no more than that),
// a dotted line where Stage Tour's is drawn with a ruler
static void st_face(const float q[4][3], uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3)
{
    float p[4][3];
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t c[4] = {c0, c1, c2, c3};
    for (int i = 0; i < 4; i++)
        st_pt3(q[i][0], q[i][1], q[i][2], p[i]);
    gfx_tex(NULL);
#ifndef __vita__
    const float w = st_px() * 1.1f, turn = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]) + (p[2][0] - p[0][0]) * (p[3][1] - p[0][1]) - (p[2][1] - p[0][1]) * (p[3][0] - p[0][0]) > 0 ? 1 : -1;
    for (int i = 0; i < 4; i++) {
        const int j = (i + 1) % 4;
        const float dx = p[j][0] - p[i][0], dy = p[j][1] - p[i][1], l = sqrtf(dx * dx + dy * dy);
        if (l < 2 * w)
            continue;
        const float nx = turn * dy / l * w, ny = -turn * dx / l * w;
        const float f[4][3] = {{p[i][0], p[i][1], 0}, {p[j][0], p[j][1], 0}, {p[j][0] + nx, p[j][1] + ny, 0}, {p[i][0] + nx, p[i][1] + ny, 0}};
        const uint32_t cf[4] = {c[i], c[j], c[j] & 0xffffffu, c[i] & 0xffffffu};
        gfx_quad(f, uv, cf);
    }
#endif
    gfx_quad((const float (*)[3])p, uv, c);
}

// how many of the board's metres up it look as long as one across it, there
static float st_up(float x, float z)
{
    float a[2], b[2], c[2], d[2];
    st_pt(x - 0.05f, z, &a[0], &a[1]), st_pt(x + 0.05f, z, &b[0], &b[1]), st_pt(x, z - 0.05f, &c[0], &c[1]), st_pt(x, z + 0.05f, &d[0], &d[1]);
    return fabsf(b[0] - a[0]) / fmaxf(fabsf(c[1] - d[1]), 1e-3f);
}

// A line round the well, its corners round: from m0 to m1 out from its sides (metres across the board; as thick to look at along its two ends). Its colour goes by which way each stretch
// of it faces: up the board, across it, down it
static void st_ring(float w0, float w1, float z0, float z1, float m0, float m1, float round_, uint32_t up, uint32_t side, uint32_t down)
{
#ifdef __vita__
    enum { STEPS = 2 };
#else
    enum { STEPS = 5 };
#endif
    const float lo = fminf(w0, w1), hi = fmaxf(w0, w1), k0 = st_up((w0 + w1) / 2, z0), k1 = st_up((w0 + w1) / 2, z1);
    float in[4 * (STEPS + 1)][2], out[4 * (STEPS + 1)][2];
    uint32_t c[4 * (STEPS + 1)];
    int n = 0;
    // from the near left corner round: near left, far left, far right, near right
    for (int k = 0; k < 4; k++) {
        const bool right = k == 2 || k == 3, far_ = k == 1 || k == 2;
        const float x = right ? hi : lo, z = far_ ? z1 : z0, kz = far_ ? k1 : k0, sx = right ? 1 : -1, sz = far_ ? 1 : -1;
        for (int i = 0; i <= STEPS; i++, n++) {
            // (each corner's arc from the side it comes by to the one it leaves by)
            const float t = (float)i / STEPS * 1.5707963f, a = k == 0 || k == 2 ? t : t, ca = k == 0 || k == 2 ? sinf(a) : cosf(a), sa = k == 0 || k == 2 ? cosf(a) : sinf(a);
            for (int e = 0; e < 2; e++) {
                const float m = e ? m1 : m0, r = round_ + m;
                float * o = e ? out[n] : in[n];
                o[0] = x + sx * (m - r + r * ca), o[1] = z + sz * (m - r + r * sa) * kz;
            }
            c[n] = st_mix(side, far_ ? up : down, sa * sa);
        }
    }
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        const float q[4][3] = {{in[i][0], 0, in[i][1]}, {in[j][0], 0, in[j][1]}, {out[j][0], 0, out[j][1]}, {out[i][0], 0, out[i][1]}};
        st_face(q, c[i], c[j], c[j], c[i]);
    }
}

// The meters' housing, as Stage Tour's is made (its own recording, at three times its size): a solid piece on the board's edge - a light outer edge, a groove,
// a grey face, a raised ridge round the well, the same again thinner on the board's side - cut off on the slant at both ends into that edge, its thickness
// seen under the near one. (It was a thin flat outline, sliced off at the foot and fading out at the top.) out, in: its outer and inner sides; w0, w1: the
// well's, outer and inner; z0, z1: along it; far_: how far the far end's slant runs
// The rail under the meters: a bar of the housing's own metal along the board's edge, from its foot down off the screen - a light outer edge, the face, a dark
// seam and a slate bevel onto the board, the last two on up beside the meter (Stage Tour's, four times its size). It stopped dead at the meters' feet, a thin white line
// from there on ("o hud de baixo ... o rail claude" - the user). Not up the board past the meters: that they had, and threw out
#define ST_BAR 0.118f                    // how far out from the board's edge
#define ST_HANG 0.225f                   // ... and above the meter, where the plates clip on to it (measured on Stage Tour's own)
#define ST_LIP 0.007f                    // the light line along a piece's outer edge
static void st_hang(float e, float side, float from, float to)
{
    // one flat bar of steel: a light outer edge, a groove, the face; past the upper plate it runs out into the board's edge
    static const struct { float a, b; uint8_t c0[3], c1[3]; } o_[4] = {{ST_HANG, ST_HANG + 0.012f, {14, 15, 17}, {14, 15, 17}}, {0.012f, ST_HANG - 0.022f, {50, 51, 57}, {61, 62, 68}},
                                                                       {ST_HANG - 0.022f, ST_HANG - ST_LIP, {36, 37, 41}, {42, 43, 48}}, {ST_HANG - ST_LIP, ST_HANG, {112, 114, 120}, {100, 102, 108}}};
    for (int k = 0; k < 4; k++) {
        const float xa = e + side * o_[k].a, xb = e + side * o_[k].b;
        const uint32_t ca = RGBA(o_[k].c0[0], o_[k].c0[1], o_[k].c0[2], k ? 255 : 170), cb = RGBA(o_[k].c1[0], o_[k].c1[1], o_[k].c1[2], k ? 255 : 0);
        const float q[4][3] = {{xa, 0, from}, {xb, 0, from}, {xb, 0, to}, {xa, 0, to}}, f[4][3] = {{xa, 0, to}, {xb, 0, to}, {xb, 0, to + 0.7f}, {xa, 0, to + 0.7f}};
        st_face(q, ca, cb, cb, ca);
        st_face(f, ca, cb, cb & 0xffffffu, ca & 0xffffffu);
    }
}

static void st_bar(float e, float side, float foot, float top)
{
    static const struct { float a, b; uint8_t c0[3], c1[3]; } o_[3] = {{ST_BAR, ST_BAR + 0.012f, {14, 15, 17}, {14, 15, 17}}, {0.012f, ST_BAR - 0.006f, {62, 63, 67}, {84, 86, 90}},
                                                                       {ST_BAR - 0.006f, ST_BAR, {112, 114, 119}, {104, 106, 111}}};
    const float z0 = Z_NEAR;
    for (int k = 0; k < 3; k++) {
        const float xa = e + side * o_[k].a, xb = e + side * o_[k].b;
        const uint32_t ca = RGBA(o_[k].c0[0], o_[k].c0[1], o_[k].c0[2], k ? 255 : 170), cb = RGBA(o_[k].c1[0], o_[k].c1[1], o_[k].c1[2], k ? 255 : 0);
        const float q[4][3] = {{xa, 0, z0}, {xb, 0, z0}, {xb, 0, foot}, {xa, 0, foot}};
        st_face(q, ca, cb, cb, ca);
    }
    bar_seen = plat_now_us() / 1e6, bar_top = top;
    // the seam and the bevel: beside the meter too, gone a little past its top. The bevel's lit blue with Star Power to use or on, red for a miss, as the
    // board's old edge was
    static const struct { float a, b; uint8_t c0[3], c1[3]; } i_[2] = {{0.012f, -0.004f, {12, 13, 16}, {12, 13, 16}}, {-0.004f, -0.060f, {66, 73, 95}, {38, 42, 55}}};
    const float blue = G.sp_active ? 1 : G.sp >= 0.5f ? 0.45f + 0.25f * hud_beat(3) : 0, red = cfg.flashes < 2 && G.miss_flash > 0.05f ? G.miss_flash * (cfg.flashes ? 0.4f : 1) : 0;
    for (int k = 0; k < 2; k++) {
        const float xa = e + side * i_[k].a, xb = e + side * i_[k].b;
        uint32_t ca = RGBA(i_[k].c0[0], i_[k].c0[1], i_[k].c0[2], 255), cb = RGBA(i_[k].c1[0], i_[k].c1[1], i_[k].c1[2], 255);
        if (k) {
            ca = st_mix(st_mix(ca, RGBA(110, 210, 255, 255), blue), RGBA(240, 60, 50, 255), red);
            cb = st_mix(st_mix(cb, RGBA(40, 120, 190, 255), blue), RGBA(130, 24, 24, 255), red);
        }
        const float q[4][3] = {{xa, 0, z0}, {xb, 0, z0}, {xb, 0, top}, {xa, 0, top}}, f[4][3] = {{xa, 0, top}, {xb, 0, top}, {xb, 0, top + 0.5f}, {xa, 0, top + 0.5f}};
        st_face(q, ca, cb, cb, ca);
        st_face(f, ca, cb, cb & 0xffffffu, ca & 0xffffffu);
    }
}

// The meter's housing on that rail: the rail widened to hold it, with one short shoulder at its head and, past the well, cut back into the rail on the slant with the thick front of the
// block under the cut. out: its outer side; bar, hang: the rail's below it and above. (Its head was a long slant of three colours that met the rail in a crease, its foot a light grey wedge:
// "the hud is better but still kinda weird")
static void st_housing(float out, float in, float bar, float hang, float z0, float z1)
{
    const float d = in > out ? 1 : -1, kf = st_up(out, z0), kh = st_up(out, z1), step = z0 - 0.050f * kf, cut = step - fabsf(out - bar) * 0.72f * kf, deep = -0.21f, sh = z1 + 0.030f * kh, lip = ST_LIP * d;
    const uint32_t f0 = RGBA(74, 75, 80, 255), f1 = RGBA(62, 63, 68, 255), h0 = RGBA(61, 62, 68, 255), h1 = RGBA(50, 51, 57, 255), li = RGBA(118, 120, 126, 255), lh = RGBA(104, 106, 112, 255);
    // the front of the block, slate, in its own shade
    const float under[2][4][3] = {{{out, 0, z0 + 0.45f}, {out, 0, step}, {out, deep, step}, {out, deep, z0 + 0.45f}}, {{out, 0, step}, {bar, 0, cut}, {bar, deep * 0.80f, cut}, {out, deep, step}}};
    st_face(under[0], RGBA(33, 34, 46, 255), RGBA(38, 39, 52, 255), RGBA(23, 24, 33, 255), RGBA(20, 21, 29, 255));
    st_face(under[1], RGBA(24, 25, 34, 255), RGBA(20, 21, 29, 255), RGBA(29, 30, 41, 255), RGBA(37, 38, 51, 255));
    // its face, from the shoulder down to the cut
    const float face[4][4][3] = {{{out, 0, z0}, {in, 0, z0}, {in, 0, z1}, {out, 0, z1}}, {{out, 0, z1}, {in, 0, z1}, {in, 0, sh}, {hang, 0, sh}},
                                 {{out, 0, step}, {in, 0, step}, {in, 0, z0}, {out, 0, z0}}, {{bar, 0, cut}, {in, 0, cut}, {in, 0, step}, {out, 0, step}}};
    st_face(face[0], f0, f1, h1, h0), st_face(face[1], h0, h1, h1, h0), st_face(face[2], f0, f1, f1, f0), st_face(face[3], RGBA(84, 86, 90, 255), RGBA(66, 67, 71, 255), f1, f0);
    // a light line all along its outer edge: down the rail's into the shoulder, down the side, along the cut
    const float line[3][4][3] = {{{hang, 0, sh}, {hang + lip, 0, sh}, {out + lip, 0, z1 - 0.004f * kh}, {out, 0, z1}}, {{out, 0, step}, {out + lip, 0, step + 0.004f * kf}, {out + lip, 0, z1 - 0.004f * kh}, {out, 0, z1}},
                                 {{out, 0, step}, {out + lip, 0, step + 0.010f * kf}, {bar + lip, 0, cut + 0.010f * kf}, {bar, 0, cut}}};
    st_face(line[0], lh, lh, lh, lh), st_face(line[1], li, li, lh, lh), st_face(line[2], RGBA(134, 136, 142, 255), RGBA(112, 114, 119, 255), RGBA(104, 106, 111, 255), RGBA(124, 126, 131, 255));
}

// What the meter's set in: a dark gap round its lamps, a bevel, a groove and a light line, all of them round at the corners. After the lamps: their ends are under it
static void st_well(float w0, float w1, float z0, float z1)
{
    st_ring(w0, w1, z0, z1, -0.012f, 0.004f, 0.016f, RGBA(9, 10, 12, 255), RGBA(9, 10, 12, 255), RGBA(9, 10, 12, 255));
    st_ring(w0, w1, z0, z1, 0.004f, 0.024f, 0.012f, RGBA(70, 71, 75, 255), RGBA(84, 85, 89, 255), RGBA(112, 113, 117, 255));
    st_ring(w0, w1, z0, z1, 0.024f, 0.031f, 0.012f, RGBA(24, 25, 28, 255), RGBA(27, 28, 31, 255), RGBA(27, 28, 31, 255));
    st_ring(w0, w1, z0, z1, 0.031f, 0.040f, 0.012f, RGBA(142, 144, 150, 255), RGBA(120, 122, 128, 255), RGBA(146, 148, 153, 255));
}

// an oval on the board (x across, z up it), in its perspective: rx, rz its radii; q0..q1 the part of it from below its
// middle (-1) to above (1) - 0..1 its far half (a pair of shoulders); cin at the middle, cout at the edge
static void st_bdisc(float cx, float cz, float rx, float rz, float q0, float q1, uint32_t cin, uint32_t cout)
{
    const int segs = 28;
    float a0 = q0 >= 0 ? 0 : -3.14159f, a1 = q1 <= 0 ? 0 : 3.14159f;
    if (q0 < 0 && q1 > 0)
        a0 = 0, a1 = 6.28318f;
    float mx, my;
    st_pt(cx, cz, &mx, &my);
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    gfx_tex(NULL);
    for (int k = 0; k < segs; k++) {
        float t0 = a0 + (a1 - a0) * k / segs, t1 = a0 + (a1 - a0) * (k + 1) / segs, x0, y0, x1, y1;
        st_pt(cx + cosf(t0) * rx, cz + sinf(t0) * rz, &x0, &y0);
        st_pt(cx + cosf(t1) * rx, cz + sinf(t1) * rz, &x1, &y1);
        const float q[4][3] = {{mx, my, 0}, {x0, y0, 0}, {x1, y1, 0}, {mx, my, 0}};
        const uint32_t cc[4] = {cin, cout, cout, cin};
        gfx_quad(q, uv, cc);
    }
}
// where the left meter's frame carries on up to, holding the plates (the score plate's top; < 0: no spine)
static float st_spine_z = -1;
static float st_plates_z = -1;         // (the left rail: up behind the plates that hang on it, to the upper one's top; -1: to its meter's)

static void st_rail(float side, float ztop, float zmeter, float level, bool rock, bool sp_on)
{
    // Stage Tour's rail (its footage, side by side): a raised gunmetal frame the board's whole length - light along its
    // outer edge, a dark seam against the board - and set into it, about half its width, the meter's well with a thin
    // light rim; the meter starts just past the keys; beside the key a small slot of its own (the crowd's paw in the left
    // one, the flame in the right once Stage Power's ready)
    float e = side * HALF_W, o = side * (HALF_W + ST_RAIL_W);
    float lo = side < 0 ? o : e, hi = side < 0 ? e : o;
    // (from the board's near end, off the screen's foot as the board's own edges go - stopped under the keys it ended in
    // a stub hanging in the air - to the far end, fading over its last quarter as the board does)
    float z0 = Z_NEAR, z1 = ztop, zf = z1 >= Z_FAR - 0.01f ? z1 - (z1 - 0.5f) * 0.28f : z1;
    #define RAIL_STRIP(X0, X1, C) do { uint32_t c_ = (C); st_wquad((X0), (X1), z0, zf, c_, c_); \
        if (zf < z1) st_wquad((X0), (X1), zf, z1, c_, c_ & 0x00FFFFFFu); } while (0)
    // (the rail's look, tried side by side - tests GHV_RAILMODE: 0 the frame, 1 none - the meter alone with a thin dark
    // outline, 2 a slim black border hugging the meter)
    static int railmode = -1;
    if (railmode < 0) {
        railmode = 1;               // (no rail: the user picked it from renders - "i like no rail more", then A1's stripes)
#ifndef __vita__
        if (getenv("GHV_RAILMODE"))
            railmode = atoi(getenv("GHV_RAILMODE"));
#endif
    }
    // the face shaded across its width: lit toward its outer edge, darker into the board, as a raised edge is
    for (int k = 0; railmode == 0 && k < 4; k++) {
        float xa = o - side * ST_RAIL_W * k / 4.0f, xb = o - side * ST_RAIL_W * (k + 1) / 4.0f;
        int g = 78 - k * 8;
        RAIL_STRIP(fminf(xa, xb), fmaxf(xa, xb), RGBA(g, g + 3, g + 12, 252));
    }
    float lip = 0.024f;
    if (railmode == 0) {
        RAIL_STRIP(side < 0 ? o : o - lip, side < 0 ? o + lip : o, RGBA(176, 182, 194, 252));
        RAIL_STRIP(side < 0 ? e - 0.022f : e, side < 0 ? e : e + 0.022f, RGBA(16, 17, 20, 252));
    }
    #undef RAIL_STRIP
    // the well: across the middle of the frame
    float w0 = lo + ST_RAIL_W * (side < 0 ? 0.24f : 0.13f), w1 = hi - ST_RAIL_W * (side < 0 ? 0.13f : 0.24f), rim = 0.016f;   // (nearer the board)
    // (the mark's cell short, as Stage Tour's: half a metre of black under the lamps, a quarter now, and the lamps come down to it)
    const float mz0 = 0.275f, mz1 = zmeter, sz0 = 0.0f, sz1 = 0.245f, zmeter_max = ztop;
    bool solid = false;                 // (in its housing)
    if (railmode == 1)
        w0 = e + side * (side < 0 ? 0.286f : 0.067f), w1 = e + side * (side < 0 ? 0.067f : 0.286f);     // (as much metal between it and the board as outside it: it sat on the board's very edge)
    if (railmode == 1) {
        // Stage Tour's way (its footage, close up): no rail up the board, but a slim dark frame round each meter and the
        // recess at its foot, flush with the board; on the left the frame's outer side carries on up as a spine to the
        // score plate's top - the plates' slanted ends tuck under it, the dial's arm runs into the frame. Nothing floats
        float fb = 0.06f, fz0 = sz0 - 0.08f, fz1 = mz1 + 0.07f;
        float fx0 = w0 - fb, fx1 = w1 + fb, ox = side < 0 ? fx0 : fx1;          // (ox: the frame's outer edge)
        if (st_spine_z > fz1) {
            float sx0 = side < 0 ? ox - 0.07f : ox - 0.05f, sx1 = side < 0 ? ox + 0.05f : ox + 0.07f;
            st_wquad(sx0, sx1, fz1 - 0.2f, st_spine_z, RGBA(46, 48, 56, 252), RGBA(40, 42, 49, 252));
            float lx0 = side < 0 ? sx0 : sx1 - 0.018f, lx1 = side < 0 ? sx0 + 0.018f : sx1;
            st_wquad(lx0, lx1, fz1 - 0.2f, st_spine_z, RGBA(120, 125, 136, 252), RGBA(110, 115, 126, 252));
        }
        // (a proper bevelled metal border: a bright outer chamfer, the face, a dark inner lip against the meter)
        // (past the meter's top the frame runs on a little up the board's edge and fades into it - Stage Tour's rail
        // carries on there; a bright cap across its end made it a box set down on the board)
        static int run = -1;        // tests GHV_RAILRUN: 0 a short way past the meter, 1 the board's whole length
        if (run < 0) {
            run = 0;            // (not the whole length: the user, "you brought back the shit rails i disliked" - the
                                // short frame fading into the board, and the shadows, against the floating)
#ifndef __vita__
            if (getenv("GHV_RAILRUN"))
                run = atoi(getenv("GHV_RAILRUN"));
#endif
        }
        static int flat_ = -1;      // tests GHV_FLATMETER: the thin frame, as before
        if (flat_ < 0) {
            flat_ = 0;
#ifndef __vita__
            flat_ = getenv("GHV_FLATMETER") != NULL || run;
#endif
        }
        if (!flat_) {
            const bool hung = st_plates_z > mz1;
            const float a = side < 0 ? w0 : w1, foot_ = sz0 - 0.045f * st_up(a, sz0), head = mz1 + 0.045f * st_up(a, mz1);
            if (hung)
                st_hang(e, side, mz1 - 0.1f, st_plates_z);
            st_bar(e, side, foot_, fmaxf(head, st_plates_z));              // (the housing over its top: its light line stops where the cut comes into it)
            st_housing(e + side * 0.353f, e + side * 0.012f, e + side * ST_BAR, e + side * (hung ? ST_HANG : 0.02f), foot_, head);
            st_wquad(w0, w1, sz0 - 0.02f, mz1 + 0.02f, RGBA(11, 12, 15, 255), RGBA(11, 12, 15, 255));
            {
                // (the cell's own light: the crowd's teal, red when they're against you; Star Power's once there's enough of it)
                const bool lit_ = rock || sp_on || level >= 0.5f;
                const uint32_t dk = !lit_ ? RGBA(14, 15, 19, 255) : rock && lamps_bad(level) ? RGBA(34, 10, 13, 255) : RGBA(12, 30, 38, 255);
                const uint32_t br = !lit_ ? RGBA(22, 24, 30, 255) : rock && lamps_bad(level) ? RGBA(66, 16, 20, 255) : RGBA(22, 58, 70, 255);
                st_wquad(w0, w1, sz0 - 0.02f, (sz0 + sz1) / 2, dk, br);
                st_wquad(w0, w1, (sz0 + sz1) / 2, sz1, br, dk);
                st_wquad(w0, w1, sz1 + 0.004f, mz0 - 0.004f, RGBA(92, 95, 104, 255), RGBA(66, 69, 77, 255));       // (the bar of the frame between it and the lamps)
            }
        } else {
            float ft = fz1, fz2 = run ? zmeter_max : fz1 + 0.9f > zmeter_max ? zmeter_max : fz1 + 0.9f;
            if (run) {
                // (the whole length: solid to three quarters of the way, fading over the rest as the board does; from the
                // board's near end, off the screen's foot)
                float fzm = fz1 + (fz2 - fz1) * 0.6f;
                st_wquad(fx0, fx1, Z_NEAR, fz0, RGBA(62, 65, 74, 252), RGBA(62, 65, 74, 252));
                float lx0 = side < 0 ? fx0 : fx1 - 0.022f, lx1 = side < 0 ? fx0 + 0.022f : fx1;
                st_wquad(lx0, lx1, Z_NEAR, fz0, RGBA(168, 174, 186, 252), RGBA(168, 174, 186, 252));
                ft = fzm;
            }
            st_wquad(fx0, fx1, fz0, ft, RGBA(62, 65, 74, 252), RGBA(54, 57, 65, 252));
            st_wquad(fx0, fx1, ft, fz2, RGBA(54, 57, 65, 252), RGBA(54, 57, 65, 0));
            float lx0 = side < 0 ? fx0 : fx1 - 0.022f, lx1 = side < 0 ? fx0 + 0.022f : fx1;
            st_wquad(lx0, lx1, fz0, ft, RGBA(168, 174, 186, 252), RGBA(146, 151, 162, 252));
            st_wquad(lx0, lx1, ft, fz2, RGBA(146, 151, 162, 252), RGBA(146, 151, 162, 0));
            float ix0_ = side < 0 ? fx1 - 0.016f : fx0, ix1_ = side < 0 ? fx1 : fx0 + 0.016f;
            st_wquad(ix0_, ix1_, fz0, ft, RGBA(96, 100, 110, 252), RGBA(88, 92, 102, 252));
            st_wquad(ix0_, ix1_, ft, fz2, RGBA(88, 92, 102, 252), RGBA(88, 92, 102, 0));
        st_wquad(w0 - 0.012f, w1 + 0.012f, sz0 - 0.03f, fz1 - 0.045f, RGBA(18, 19, 23, 255), RGBA(18, 19, 23, 255));
        st_wquad(w0, w1, sz0, sz1, RGBA(20, 22, 28, 255), RGBA(30, 33, 40, 255));      // (the recess at its foot)
        }
        solid = !flat_;
    }
    for (int part = 0; part < 2; part++) {
        float a0 = part ? mz0 : sz0, a1 = part ? mz1 : sz1;
        if (railmode == 1) {        // (no rail: the meter's track a dark glass strip, no box round the icon)
            if (part && !solid)
                st_wquad(w0, w1, a0, a1, RGBA(8, 9, 12, 205), RGBA(8, 9, 12, 205));
            continue;
        }
        else if (railmode == 2) {   // (a slim black border with a faint light edge)
            st_wquad(w0 - 0.05f, w1 + 0.05f, a0 - 0.07f, a1 + 0.07f, RGBA(96, 100, 110, 255), RGBA(96, 100, 110, 255));
            st_wquad(w0 - 0.04f, w1 + 0.04f, a0 - 0.06f, a1 + 0.06f, RGBA(14, 15, 18, 255), RGBA(14, 15, 18, 255));
        } else
            st_wquad(w0 - rim, w1 + rim, a0 - rim * 2, a1 + rim * 2, RGBA(108, 113, 124, 255), RGBA(108, 113, 124, 255));
        if (part)
            st_wquad(w0, w1, a0, a1, RGBA(12, 13, 16, 255), RGBA(12, 13, 16, 255));
        else            // (the slot: a soft dark recess, not a black hole)
            st_wquad(w0, w1, a0, a1, RGBA(22, 25, 31, 255), RGBA(34, 37, 45, 255));
    }
    static int mstyle = -1;
    if (mstyle < 0) {
        mstyle = 0;
#ifndef __vita__
        if (getenv("GHV_METERSTYLE"))
            mstyle = atoi(getenv("GHV_METERSTYLE"));     // tests: 0 fine stripes, 1 one smooth bar, 2 chunky blocks
#endif
    }
    float lvc = level < 0 ? 0 : level > 1 ? 1 : level;
    // (no glow round the lit part: Stage Tour's lamps are crisp in their well)
    if (railmode == 1 && mstyle == 1) {
        // one smooth bar: each colour over its own stretch, a gloss down its outer third, a white cap at its end
        static const float band[4] = {0, 0.4f, 0.6f, 1};
        static const uint32_t rc[3] = {RGBA(232, 40, 62, 255), RGBA(246, 182, 38, 255), RGBA(70, 196, 82, 255)};
        for (int k = 0; k < (rock ? 3 : 1); k++) {
            float a0 = rock ? band[k] : 0, a1 = rock ? band[k + 1] : 1;
            if (lvc <= a0)
                break;
            uint32_t c = rock ? rc[k] : sp_on ? RGBA(205, 246, 255, 255) : RGBA(72, 208, 232, 255);
            st_wquad(w0 + 0.006f, w1 - 0.006f, mz0 + (mz1 - mz0) * a0, mz0 + (mz1 - mz0) * fminf(a1, lvc), c, c);
        }
        if (lvc > 0.005f) {
            float zf = mz0 + (mz1 - mz0) * lvc, g0 = side < 0 ? w0 : w1 - (w1 - w0) * 0.3f, g1 = side < 0 ? w0 + (w1 - w0) * 0.3f : w1;
            st_wquad(g0, g1, mz0, zf, RGBA(255, 255, 255, 50), RGBA(255, 255, 255, 26));
            st_wquad(w0, w1, zf - 0.03f, zf, RGBA(255, 255, 255, 230), RGBA(255, 255, 255, 230));
        }
    }
    // the lamps (Stage Tour's, close up): about thirty, filling the well edge to edge with only a fine dark line
    // between them (thick gaps and a border read as a barcode in a box), each flat and bright with a soft lighter top;
    // an unlit one its own colour, very dim, as a real LED off
    const int n = railmode == 1 && mstyle == 2 ? 12 : 42;       // (as fine as Stage Tour's: thirty read as blocks)
    const bool bad = rock && lamps_bad(level);
    const Lamps ls = lamps_now(rock ? 0 : 1 + sp_on, level);
    for (int i = 0; !(railmode == 1 && mstyle == 1) && i < n; i++) {
        float gapk = 0.12f;
        float f0 = (i + gapk) / n, f1 = (i + 1 - gapk) / n, k = (i + 0.5f) / n;
        uint32_t c;
        if (rock)       // (red, yellow, green: the teal over them in the footage is the Tour's energy-tank boost)
            c = k < 0.4f ? RGBA(222, 26, 74, 255) : k < 0.6f ? RGBA(236, 184, 72, 255) : RGBA(38, 172, 78, 255);
        else
            c = sp_on ? RGBA(205, 246, 255, 255) : RGBA(72, 208, 232, 255);     // (Star Power's own blue-white while on, not orange)
        bool on = level * n > i + 0.5f;
        if (on)
            c = lamp_lit(ls, c, k);
        int cr = c & 255, cg = (c >> 8) & 255, cb = (c >> 16) & 255;
        float za = mz0 + (mz1 - mz0) * f0, zb = mz0 + (mz1 - mz0) * f1;
        float x0 = w0 + 0.004f, x1 = w1 - 0.004f;
        if (!on) {
            uint32_t d = RGBA(cr * 12 / 100 + 7, cg * 12 / 100 + 7, cb * 12 / 100 + 9, 255), d1 = d;
            if (solid)                  // (a rib lit from above, a breath of its colour in it)
                d = RGBA(34 + cr * 7 / 100, 36 + cg * 7 / 100, 41 + cb * 7 / 100, 255), d1 = RGBA(54 + cr * 7 / 100, 56 + cg * 7 / 100, 62 + cb * 7 / 100, 255);
            st_wquad(x0, x1, za, zb, d, d1);
            continue;
        }
        // (flat, a breath lighter at its far edge: a gloss on each made them toys)
        st_wquad(x0, x1, za, zb, c, RGBA(cr + (255 - cr) * 12 / 100, cg + (255 - cg) * 12 / 100, cb + (255 - cb) * 12 / 100, 255));
    }
    if (lvc > 0.01f && !(railmode == 1 && mstyle == 1)) {
        // the lit lamps' own faint light on the frame round them (lamps, not paint): soft, a few percent
        uint32_t gc = rock ? (lvc < 0.4f ? RGBA(240, 50, 60, 34) : lvc < 0.6f ? RGBA(250, 190, 50, 30) : RGBA(80, 220, 100, 30))
                           : sp_on ? RGBA(200, 245, 255, 46) : RGBA(60, 200, 245, 32);
        uint32_t g0 = gc & 0x00ffffffu;
        float zt = mz0 + (mz1 - mz0) * lvc;
        gfx_blend(BLEND_ADD);
        st_wquad(w0 - 0.05f, w0, mz0, zt, g0, g0);
        st_wquad(w1, w1 + 0.05f, mz0, zt, g0, g0);
        st_wquad(w0, w1, mz0, zt, gc, gc);
        gfx_blend(BLEND_ALPHA);
    }
    if (!rock && !sp_on) {
        // the half it takes: a fine line across, and a notch in the frame on the board's side
        const float zh = mz0 + (mz1 - mz0) * 0.5f, t_ = (mz1 - mz0) * 0.006f;
        const uint32_t c = level >= 0.5f ? RGBA(235, 252, 255, 235) : RGBA(150, 214, 236, 170);
        st_wquad(w0, w1, zh - t_, zh + t_, c, c);
        st_wquad(side < 0 ? w1 : w0 - 0.045f, side < 0 ? w1 + 0.045f : w0, zh - t_ * 2.2f, zh + t_ * 2.2f, c, c);
    }
    if (solid) {
        const float r_ = (w1 - w0) * 0.17f;
        const uint32_t k0 = RGBA(0, 0, 0, 120), k1 = RGBA(0, 0, 0, 0);
        const float l_[4][3] = {{w0, 0, mz0}, {w0 + r_, 0, mz0}, {w0 + r_, 0, mz1}, {w0, 0, mz1}}, r2[4][3] = {{w1, 0, mz0}, {w1 - r_, 0, mz0}, {w1 - r_, 0, mz1}, {w1, 0, mz1}};
        st_face(l_, k0, k1, k1, k0), st_face(r2, k0, k1, k1, k0);
        st_well(w0, w1, sz0 - 0.012f, mz1 + 0.012f);
    }
    // the slot: a shadow under its far lip, a light line along its near one (sunk into the frame, not painted on it)
    st_wquad(w0, w1, sz1 - (sz1 - sz0) * 0.14f, sz1, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 120));
    if (!solid)
        st_wquad(w0, w1, sz0, sz0 + 0.012f, RGBA(140, 146, 160, 120), RGBA(140, 146, 160, 120));
    // the slot's mark (Stage Tour's, close up): drawn on the board itself, in its perspective, as theirs lies in the
    // frame (screen-flat it looked stuck on) - the crowd, one figure in front and two behind, in glowing teal under
    // the crowd meter; a star under Star Power's (not a flame: "the flame doesnt represent star power"), dim till
    // it's ready, then lit
    {
        float ax, ay, bx, by;
        st_pt(w0, sz0, &ax, &ay), st_pt(w1, sz0, &bx, &by);
        if (fabsf(bx - ax) < 6)
            return;
    }
    float xc = (w0 + w1) / 2, zc = (sz0 + sz1) / 2, U = fminf((w1 - w0) * 0.80f, (sz1 - sz0) * 1.02f), Z = rock ? 1.55f : 1.15f;   // (Z: drawn longer up the board, as their decal is, against its foreshortening)
    if (rock) {
        uint32_t ic = RGBA(92, 218, 240, 255), back = RGBA(52, 158, 184, 255), dark = RGBA(8, 18, 24, 255), glow = RGBA(60, 190, 230, 80);
        if (bad) {                      // (against you: red, and on the beat)
            const int v = (int)(145 + 110 * ls.beat);
            ic = RGBA(v, v / 5, v / 4, 255), back = RGBA(v * 2 / 3, v / 8, v / 7, 255), glow = RGBA(255, 50, 50, (int)(50 + 130 * ls.beat));
        }
        gfx_blend(BLEND_ADD);
        st_bdisc(xc, zc, U * (bad ? 0.62f + 0.3f * ls.beat : 0.62f), U * Z * (bad ? 0.62f + 0.3f * ls.beat : 0.62f), -1, 1, glow, glow & 0xffffffu);
        gfx_blend(BLEND_ALPHA);
        // the two behind: shoulders (a half-oval) and a head each
        for (int k = -1; k <= 1; k += 2) {
            float px = xc + k * U * 0.3f;
            st_bdisc(px, zc - U * Z * 0.2f, U * 0.19f, U * Z * 0.17f, 0, 1, back, back);
            st_bdisc(px, zc + U * Z * 0.07f, U * 0.1f, U * Z * 0.1f, -1, 1, back, back);
        }
        // the one in front, edged dark to part it from them
        st_bdisc(xc, zc - U * Z * 0.3f, U * 0.29f, U * Z * 0.25f, 0, 1, dark, dark);
        st_bdisc(xc, zc + U * Z * 0.05f, U * 0.165f, U * Z * 0.165f, -1, 1, dark, dark);
        st_bdisc(xc, zc - U * Z * 0.3f, U * 0.25f, U * Z * 0.21f, 0, 1, ic, ic);
        st_bdisc(xc, zc + U * Z * 0.05f, U * 0.13f, U * Z * 0.13f, -1, 1, ic, ic);
    } else {
        bool ready = sp_on || level >= 0.5f;
        // a five-pointed star on the board, a glowing decal as Stage Tour's slot icons are (cut faces and a dark edge
        // read as clip art - the user: "the led star is still ugly"): one smooth face, bright in its middle and its
        // colour out at the points; dim till Star Power's half full, filling toward lit as it charges, glowing ready
        float fill = ready ? 1 : level / 0.5f;
        fill = fill < 0 ? 0 : fill > 1 ? 1 : fill;
        #define MIXC(A, B, F) RGBA((int)(((A) & 255) + ((int)((B) & 255) - (int)((A) & 255)) * (F)), \
                                   (int)((((A) >> 8) & 255) + ((int)(((B) >> 8) & 255) - (int)(((A) >> 8) & 255)) * (F)), \
                                   (int)((((A) >> 16) & 255) + ((int)(((B) >> 16) & 255) - (int)(((A) >> 16) & 255)) * (F)), 255)
        uint32_t lit_in = sp_on ? RGBA(255, 255, 255, 255) : RGBA(220, 250, 255, 255), lit_out = sp_on ? RGBA(150, 230, 255, 255) : RGBA(64, 196, 236, 255);
        uint32_t c_in = MIXC(RGBA(58, 72, 88, 255), lit_in, fill), c_out = MIXC(RGBA(34, 44, 56, 255), lit_out, fill);
        #undef MIXC
        // (there to be used, it beats with the song; and as it comes to its half, a burst)
        const float pulse_ = ready ? hud_beat(3) : 0, burst = ev_at(G.ev.full, 0.6f);
        float R = U * (0.5f + (sp_on ? 0.03f : 0.06f) * pulse_), r_ = R * 0.44f;
        if (ready) {
            gfx_blend(BLEND_ADD);
            const float g_ = 0.75f + 0.2f * pulse_;
            st_bdisc(xc, zc, U * g_, U * Z * g_, -1, 1, RGBA(70, 190, 255, (int)((sp_on ? 150 : 90) + 80 * pulse_)), RGBA(70, 190, 255, 0));
            if (burst < 1) {
                const float b_ = 0.6f + 1.9f * burst * (2 - burst);
                st_bdisc(xc, zc, U * b_, U * Z * b_, -1, 1, RGBA(190, 240, 255, (int)(230 * (1 - burst))), RGBA(80, 200, 255, 0));
            }
            gfx_blend(BLEND_ALPHA);
        }
        float cxs, cys;
        st_pt(xc, zc, &cxs, &cys);
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        float across, up_[2], q0[2], q1[2];
        st_pt(xc - 0.05f, zc, &q0[0], &q0[1]), st_pt(xc + 0.05f, zc, &q1[0], &q1[1]);
        across = (q1[0] - q0[0]) / 0.1f;
        st_pt(xc, zc - 0.05f, &q0[0], &q0[1]), st_pt(xc, zc + 0.05f, &q1[0], &q1[1]);
        up_[0] = (q1[0] - q0[0]) / 0.1f * Z, up_[1] = (q1[1] - q0[1]) / 0.1f * Z;
        gfx_tex(NULL);
        for (int k = 0; k < 5; k++) {
            float at = 1.5708f + k * 1.2566f, al = at - 0.6283f, ar = at + 0.6283f;
            float tip[2], il[2], ir[2];
            // (foreshortened with the board, but standing up on it: leaned over with the rail's slope it was a bent star)
            #define STAR(A, L, O) do { O[0] = cxs + cosf(A) * (L) * across + sinf(A) * (L) * up_[0] * 0.25f; O[1] = cys + sinf(A) * (L) * up_[1]; } while (0)
            STAR(at, R, tip);
            STAR(al, r_, il);
            STAR(ar, r_, ir);
            #undef STAR
            uint32_t mid = RGBA(((c_in & 255) + (c_out & 255)) / 2, (((c_in >> 8) & 255) + ((c_out >> 8) & 255)) / 2,
                                (((c_in >> 16) & 255) + ((c_out >> 16) & 255)) / 2, 255);
            const float q[4][3] = {{cxs, cys, 0}, {il[0], il[1], 0}, {tip[0], tip[1], 0}, {ir[0], ir[1], 0}};
            const uint32_t cc[4] = {c_in, mid, c_out, mid};
            gfx_quad(q, uv, cc);
        }
        if (ready) {
            // and a soft white heart to it, as a lamp's
            gfx_blend(BLEND_ADD);
            st_bdisc(xc, zc, U * 0.16f, U * Z * 0.16f, -1, 1, RGBA(255, 255, 255, 120), RGBA(255, 255, 255, 0));
            gfx_blend(BLEND_ALPHA);
        }
    }
}

// the z where the board's line at x crosses the screen's height y (the HUD's page), searched up to zmax
static float st_z_at(float x, float y, float zmax)
{
    float lo = 0, hi = zmax;
    for (int it = 0; it < 24; it++) {
        float mid = (lo + hi) / 2, sx_, sy_;
        st_pt(x, mid, &sx_, &sy_);
        if (sy_ > y)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

// the HUD's soft shadow (Stage Tour's pieces each cast one: solid things in front of the stage, not stickers): tests
// GHV_HUDSHADOW 0 none
static int st_shadow_on(void)
{
    static int on = -1;
    if (on < 0) {
        on = 1;
#ifndef __vita__
        if (getenv("GHV_HUDSHADOW"))
            on = atoi(getenv("GHV_HUDSHADOW"));
#endif
    }
    return on;
}

// a plate's shadow: its shape, down and right a little, soft at its edges (a few widening layers, faint each)
// a closed outline (clockwise on the page) with its corners rounded, corner k by r[k]: its points
static int st_path(const float (*v)[2], const float * r, int n, float (*o)[2])
{
    int m = 0;
    for (int k = 0; k < n; k++) {
        const float * a = v[(k + n - 1) % n], * b = v[k], * c = v[(k + 1) % n];
        const float ax = a[0] - b[0], ay = a[1] - b[1], cx = c[0] - b[0], cy = c[1] - b[1], la = fmaxf(hypotf(ax, ay), 1e-3f), lc = fmaxf(hypotf(cx, cy), 1e-3f);
        const float cut = fminf(r[k], fminf(la, lc) * 0.5f);
        const float p0[2] = {b[0] + ax / la * cut, b[1] + ay / la * cut}, p1[2] = {b[0] + cx / lc * cut, b[1] + cy / lc * cut};
        const int steps = cut < 0.4f ? 0 : cut < 2.5f ? 3 : 5;
        for (int i = 0; i <= steps && m < ST_PATH; i++, m++) {
            const float t = steps ? (float)i / steps : 0, u = 1 - t;
            for (int e = 0; e < 2; e++)
                o[m][e] = steps ? u * u * p0[e] + 2 * u * t * b[e] + t * t * p1[e] : b[e];
        }
    }
    return m;
}

// an outline (convex) filled, from one colour at its top to another at its foot
static void st_fill(const float (*p)[2], int n, uint32_t top, uint32_t foot)
{
    float cx = 0, cy = 0, y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++)
        cx += p[i][0] / n, cy += p[i][1] / n, y0 = fminf(y0, p[i][1]), y1 = fmaxf(y1, p[i][1]);
    #define AT(Y) st_mix(top, foot, ((Y) - y0) / fmaxf(y1 - y0, 0.01f))
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t cm = AT(cy);
    gfx_tex(NULL);
    for (int i = 0; i < n; i += 2) {
        const float * a = p[i], * b = p[(i + 1) % n], * c = p[i + 1 < n ? (i + 2) % n : (i + 1) % n];
        const float q[4][3] = {{cx, cy, 0}, {a[0], a[1], 0}, {b[0], b[1], 0}, {c[0], c[1], 0}};
        const uint32_t cc[4] = {cm, AT(a[1]), AT(b[1]), AT(c[1])};
        gfx_quad(q, uv, cc);
    }
    #undef AT
}

// a band along an outline, d0 to d1 out from it (in: less than 0); lit from above: up, side and down are its colours where it faces each way. fade: gone by d1
static void st_edge(const float (*p)[2], int n, float dx, float dy, float d0, float d1, uint32_t up, uint32_t side, uint32_t down, bool fade)
{
    float nx[ST_PATH], ny[ST_PATH];
    uint32_t col[ST_PATH];
    for (int i = 0; i < n; i++) {
        const float * a = p[(i + n - 1) % n], * b = p[i], * c = p[(i + 1) % n];
        const float la = fmaxf(hypotf(b[0] - a[0], b[1] - a[1]), 1e-3f), lc = fmaxf(hypotf(c[0] - b[0], c[1] - b[1]), 1e-3f);
        const float ax = (b[1] - a[1]) / la, ay = -(b[0] - a[0]) / la, bx = (c[1] - b[1]) / lc, by = -(c[0] - b[0]) / lc;
        const float mx = ax + bx, my = ay + by, k = 2 / fmaxf(mx * mx + my * my, 1.0f);      // (a corner's: as far out as its sides')
        nx[i] = mx * k, ny[i] = my * k;
        const float l = my / fmaxf(hypotf(mx, my), 1e-3f);
        col[i] = l < 0 ? st_mix(side, up, -l) : st_mix(side, down, l);
    }
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    gfx_tex(NULL);
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        const float ox = p[i][0] + dx, oy = p[i][1] + dy, ex = p[j][0] + dx, ey = p[j][1] + dy;
        const float q[4][3] = {{ox + nx[i] * d1, oy + ny[i] * d1, 0}, {ex + nx[j] * d1, ey + ny[j] * d1, 0}, {ex + nx[j] * d0, ey + ny[j] * d0, 0}, {ox + nx[i] * d0, oy + ny[i] * d0, 0}};
        const uint32_t a = col[i], b = col[j], cc[4] = {fade ? a & 0xffffffu : a, fade ? b & 0xffffffu : b, b, a};
        gfx_quad(q, uv, cc);
    }
}

// Stage Tour's plate (its recording, four times its size): matte steel, near black, in a thin edge lit from above, a dark line and its shadow round it.
// (Ours was glossy and blue-grey in a thick pale line)
static void st_steel(const float (*p)[2], int n, float ph)
{
    if (st_shadow_on())
        st_edge(p, n, ph * 0.05f, ph * 0.11f, -ph * 0.1f, ph * 0.24f, RGBA(0, 0, 0, 120), RGBA(0, 0, 0, 120), RGBA(0, 0, 0, 120), true);
    const uint32_t d = RGBA(12, 12, 15, 240);
    st_edge(p, n, 0, 0, -0.3f, 1.7f, d, d, d, true);
}

static void st_steel_edge(const float (*p)[2], int n)
{
    st_edge(p, n, 0, 0, -1.1f, 0.1f, RGBA(158, 160, 164, 255), RGBA(98, 100, 105, 255), RGBA(74, 76, 81, 255), false);
    st_edge(p, n, 0, 0, -1.1f, -2.6f, RGBA(20, 20, 21, 130), RGBA(20, 20, 21, 60), RGBA(20, 20, 21, 0), true);       // (what the edge shades of the face)
}
#define ST_FACE_TOP RGBA(49, 48, 47, 252)
#define ST_FACE_FOOT RGBA(37, 36, 36, 252)

// a plate rounded at both ends (the top right's, a duel's, a singer's)
static void st_flat_plate(float l, float top, float w, float ph)
{
    const float r = fminf(ph * 0.2f, 5), v[4][2] = {{l, top}, {l + w, top}, {l + w, top + ph}, {l, top + ph}}, rr[4] = {r, r, r, r};
    float p[ST_PATH][2];
    const int n = st_path(v, rr, 4, p);
    st_steel(p, n, ph);
    st_fill(p, n, ST_FACE_TOP, ST_FACE_FOOT);
    st_steel_edge(p, n);
}

// a small five-pointed star on the page: bright in its middle, c_out at its points
static void st_star2d(float cx, float cy, float R, uint32_t c_in, uint32_t c_out)
{
    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    float r_ = R * 0.44f;
    gfx_tex(NULL);
    for (int k = 0; k < 5; k++) {
        float at = -1.5708f + k * 1.2566f, al = at - 0.6283f, ar = at + 0.6283f;
        const float q[4][3] = {{cx, cy, 0}, {cx + cosf(al) * r_, cy + sinf(al) * r_, 0}, {cx + cosf(at) * R, cy + sinf(at) * R, 0},
                               {cx + cosf(ar) * r_, cy + sinf(ar) * r_, 0}};
        const uint32_t cc[4] = {c_in, c_in, c_out, c_in};
        gfx_quad(q, uv, cc);
    }
}

// a soft light round a spot
static void st_halo(float x, float y, float r, uint32_t c)
{
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    static float ac[9], as[9];
    if (ac[0] == 0)
        for (int k = 0; k < 9; k++)
            ac[k] = cosf(k * 0.7853982f), as[k] = sinf(k * 0.7853982f);
    gfx_tex(NULL);
    for (int k = 0; k < 8; k += 2) {
        const float q[4][3] = {{x, y, 0}, {x + ac[k] * r, y + as[k] * r, 0}, {x + ac[k + 1] * r, y + as[k + 1] * r, 0}, {x + ac[k + 2] * r, y + as[k + 2] * r, 0}};
        const uint32_t cc[4] = {c, c & 0xffffffu, c & 0xffffffu, c & 0xffffffu};
        gfx_quad(q, uv, cc);
    }
}

// a line from a to b, w wide
static void st_line(float ax, float ay, float bx, float by, float w, uint32_t c)
{
    const float l = fmaxf(hypotf(bx - ax, by - ay), 1e-3f), px = -(by - ay) / l * w / 2, py = (bx - ax) / l * w / 2;
    const float q[4][2] = {{ax + px, ay + py}, {bx + px, by + py}, {bx - px, by - py}, {ax - px, ay - py}};
    st_quad(q, c, c);
}

// a plate's icon: a gold cup (the score) or a teal note that runs out into a heartbeat (the streak), each in its own light. u: a twentieth of how tall it is
static void st_icon(float ix, float iy, float u, int icon)
{
    if (!icon) {
        const uint32_t g = RGBA(246, 214, 92, 255), lo = RGBA(226, 180, 52, 255);
        st_halo(ix, iy, 17 * u, RGBA(250, 200, 60, 70));
        // the bowl, its lip; the handles; the stem and the foot
        const float bowl[6][2] = {{ix - 5.4f * u, iy - 9.5f * u}, {ix + 5.4f * u, iy - 9.5f * u}, {ix + 5.0f * u, iy - 2.2f * u}, {ix + 1.2f * u, iy + 2.6f * u}, {ix - 1.2f * u, iy + 2.6f * u}, {ix - 5.0f * u, iy - 2.2f * u}};
        const float br[6] = {0, 0, 3 * u, u, u, 3 * u};
        float p[ST_PATH][2];
        int n = st_path(bowl, br, 6, p);
        for (int s = -1; s < 2; s += 2) {
            st_line(ix + s * 5.2f * u, iy - 7.6f * u, ix + s * 8.4f * u, iy - 7.6f * u, 1.5f * u, g);
            st_line(ix + s * 8.4f * u, iy - 8.3f * u, ix + s * 7.8f * u, iy - 3.6f * u, 1.5f * u, g);
            st_line(ix + s * 8.0f * u, iy - 4.2f * u, ix + s * 4.0f * u, iy - 0.6f * u, 1.5f * u, lo);
        }
        st_fill(p, n, g, lo);
        const float foot[6][2] = {{ix - 1.1f * u, iy + 2 * u}, {ix + 1.1f * u, iy + 2 * u}, {ix + 1.4f * u, iy + 6 * u}, {ix + 5 * u, iy + 9.5f * u}, {ix - 5 * u, iy + 9.5f * u}, {ix - 1.4f * u, iy + 6 * u}};
        const float up[4][2] = {{foot[0][0], foot[0][1]}, {foot[1][0], foot[1][1]}, {foot[2][0], foot[2][1]}, {foot[5][0], foot[5][1]}};
        const float dn[4][2] = {{foot[5][0], foot[5][1]}, {foot[2][0], foot[2][1]}, {foot[3][0], foot[3][1]}, {foot[4][0], foot[4][1]}};
        st_quad(up, lo, lo);
        st_quad(dn, lo, g);
    } else {
        const uint32_t c = RGBA(74, 208, 236, 255);
        const float x = ix - 4.6f * u;
        st_halo(ix - 1.5f * u, iy, 17 * u, RGBA(60, 200, 240, 62));
        // the head, the stem, the flag; and off the flag's end the heartbeat
        const float hd[4][2] = {{x - 4.6f * u, iy + 3.6f * u}, {x + 1.6f * u, iy + 2.4f * u}, {x + 1.6f * u, iy + 8.4f * u}, {x - 4.6f * u, iy + 9.6f * u}}, hr[4] = {3 * u, 3 * u, 3 * u, 3 * u};
        float p[ST_PATH][2];
        const int n = st_path(hd, hr, 4, p);
        st_fill(p, n, c, c);
        st_line(x + 0.9f * u, iy + 5.6f * u, x + 0.9f * u, iy - 9.5f * u, 1.5f * u, c);
        const float fl[4][2] = {{x + 0.3f * u, iy - 9.5f * u}, {x + 2.4f * u, iy - 8.2f * u}, {x + 6.2f * u, iy - 1.2f * u}, {x + 0.9f * u, iy - 5.2f * u}};
        st_quad(fl, c, c);
        static const float w[8][2] = {{5.4f, -2.4f}, {6.6f, 1.6f}, {7.6f, -1.8f}, {8.8f, 2.6f}, {9.8f, -1.4f}, {10.6f, 0.4f}, {12, 0}, {15.4f, 0}};
        for (int k = 0; k + 1 < 8; k++)
            st_line(x + w[k][0] * u, iy + w[k][1] * u, x + w[k + 1][0] * u, iy + w[k + 1][1] * u, 1.05f * u, c);
    }
}

// A plate that hangs on a rail, as Stage Tour's do: its end cut along the rail's outer side, and a hook of the same steel from its top over the rail to the board's edge.
// s: which rail (-1 the left's, 1 the right's: the same, the other way round). w: how wide; top, ph: down the page; ex: the board's edge at its top; ct, cb: the rail's outer side at
// the plate's top and at its foot. (The hook and the cut were one outline with a corner turned inwards: its edge came out as a lump of melted metal, and on the right there was
// nothing at all to hang on, two boxes in the air. "The two shits on the right are hanging not properly" - the user)
typedef struct { float s, l, ex, ct, cb, top, ph; } StHung;
static int st_hung_face(const StHung * h, float (*p)[2])
{
    const float bot = h->top + h->ph, r = h->ph * 0.17f, sl = h->ph * 0.03f, cut = h->s * 1.1f;       // (a line of the dark between it and the rail)
    const float v[4][2] = {{h->l, h->top}, {h->ct + cut, h->top}, {h->cb + cut, bot}, {h->l - h->s * sl, bot}}, rr[4] = {r, 0, r * 0.7f, r};
    if (h->s < 0)
        return st_path(v, rr, 4, p);
    const float m[4][2] = {{v[1][0], v[1][1]}, {v[0][0], v[0][1]}, {v[3][0], v[3][1]}, {v[2][0], v[2][1]}}, mr[4] = {rr[1], rr[0], rr[3], rr[2]};      // (still clockwise)
    return st_path(m, mr, 4, p);
}

static void st_hung_shadow(const StHung * h)        // (before the rails: they aren't in it)
{
    float p[ST_PATH][2];
    const int n = st_hung_face(h, p);
    st_steel(p, n, h->ph);
}

static void st_hung(const StHung * h)
{
    float p[ST_PATH][2];
    // the hook first: a tongue off the plate's top, as thick as a quarter of it, its end rounded; then the plate over its root, and the two made one
    const float th = h->ph * 0.27f, r = h->ph * 0.15f, end = h->ex - h->s * 0.3f, root = h->ct + h->s * h->ph * 0.35f, lean = (h->cb - h->ct) / h->ph;
    const float a[4][2] = {{root, h->top}, {end, h->top}, {end + lean * th, h->top + th}, {root, h->top + th}}, ar[4] = {0, r, r * 0.6f, 0};
    const float b[4][2] = {{a[1][0], a[1][1]}, {a[0][0], a[0][1]}, {a[3][0], a[3][1]}, {a[2][0], a[2][1]}}, br[4] = {ar[1], 0, 0, ar[2]};
    int n = h->s < 0 ? st_path(a, ar, 4, p) : st_path(b, br, 4, p);
    const uint32_t d = RGBA(12, 12, 15, 230);
    st_edge(p, n, 0, 0, -0.2f, 1.2f, d, d, d, true);
    st_fill(p, n, RGBA(57, 58, 68, 255), RGBA(46, 47, 56, 255));
    st_edge(p, n, 0, 0, -1.1f, 0.1f, RGBA(158, 160, 164, 255), RGBA(112, 114, 119, 255), RGBA(92, 94, 99, 255), false);
    n = st_hung_face(h, p);
    st_edge(p, n, 0, 0, -0.2f, 1.1f, d, d, d, true);
    st_fill(p, n, ST_FACE_TOP, ST_FACE_FOOT);
    st_steel_edge(p, n);
    // (over the cut's own edge where the hook leaves it: its steel, between the light lines above and below)
    const float c0 = h->ct + h->s * 4.2f, k0 = h->top + 1.15f, k1 = h->top + th - 1.0f, x0 = h->ct - h->s * 2.4f;
    const float q[4][2] = {{c0, k0}, {x0, k0}, {x0 + lean * (k1 - k0), k1}, {c0 + lean * (k1 - k0), k1}};
    st_quad(q, RGBA(54, 55, 63, 255), RGBA(45, 46, 54, 255));
}

// The dial, drawn once and kept as a picture: its body (a short black cylinder, its slate side seen on the left), its face (a silver line, the bed of the ring, a bevel, the glass) and the
// ring's ten segments in white, to be coloured. Sixteen looks at each pixel of it: every circle of it was a polygon of sixty-four sides cut hard, a dotted line on a big screen
enum { DIAL_BODY, DIAL_FACE, DIAL_RING };
#ifdef __vita__
enum { DIAL_N = 128, DIAL_SUB = 3 };
#else
enum { DIAL_N = 256, DIAL_SUB = 4 };
#endif
#define DIAL_R 1.28f                    // (half of each picture's side, in the face's radii)
#define DIAL_BEZ 1.185f
static Tex * dial_tex;

static bool dial_at(int what, float x, float y, float c[3])
{
    const float r = sqrtf(x * x + y * y), t = clamp01((y / fmaxf(r, 1e-4f) + 1) / 2);       // (0 at the top of a circle, 1 at its foot)
    #define LIT(R0, G0, B0, R1, G1, B1) (c[0] = (R0) + ((R1) - (R0)) * t, c[1] = (G0) + ((G1) - (G0)) * t, c[2] = (B0) + ((B1) - (B0)) * t, true)
    if (what == DIAL_BODY) {
        if (r < DIAL_BEZ) {
            // (nearly black, a breath of light on its upper edge)
            const float k = clamp01((r - 1.10f) / 0.085f) * (1 - t);
            c[0] = 29 - 14 * t + 34 * k, c[1] = 29 - 14 * t + 35 * k, c[2] = 32 - 15 * t + 38 * k;
            return true;
        }
        const float sx = x + 0.060f, sy = y - 0.042f;
        return sx * sx + sy * sy < DIAL_BEZ * DIAL_BEZ && LIT(52, 55, 68, 26, 28, 37);
    }
    if (what == DIAL_RING) {
        if (r < 0.735f || r > 0.980f)
            return false;
        const float a = atan2f(x, -y) / 6.2831853f * 10, u = a - floorf(a), gap = 0.017f / r * 10 / 6.2831853f;     // (a line as thick at its inside as at its outside)
        const float v = 1 - 0.13f * t;
        c[0] = c[1] = c[2] = 255 * v;
        return u > gap && u < 1 - gap;
    }
    if (r > 1.045f)
        return false;
    if (r > 0.995f)
        return LIT(196, 199, 204, 96, 99, 106);
    if (r > 0.672f)
        return LIT(18, 18, 20, 15, 15, 17);
    if (r > 0.590f) {
        const float k = 1 - fabsf(r - 0.631f) / 0.041f;
        return LIT(120 + 66 * k, 122 + 67 * k, 127 + 67 * k, 46 + 26 * k, 48 + 26 * k, 53 + 26 * k);
    }
    c[0] = c[1] = c[2] = 28 + 20 * clamp01((y / 0.59f + 1) / 2);
    return true;
    #undef LIT
}

static void dial_make(void)
{
    uint8_t * px = malloc((size_t)DIAL_N * 4 * DIAL_N * 4);
    if (!px)
        return;
    for (int what = 0; what < 4; what++)
        for (int y = 0; y < DIAL_N; y++)
            for (int x = 0; x < DIAL_N; x++) {
                float sum[3] = {0, 0, 0};
                int in = 0;
                for (int k = 0; k < DIAL_SUB * DIAL_SUB && what < 3; k++) {
                    float c[3];
                    const float u = (x + (k % DIAL_SUB + 0.5f) / DIAL_SUB) / DIAL_N * 2 - 1, v = (y + (k / DIAL_SUB + 0.5f) / DIAL_SUB) / DIAL_N * 2 - 1;
                    if (dial_at(what, u * DIAL_R, v * DIAL_R, c))
                        in++, sum[0] += c[0], sum[1] += c[1], sum[2] += c[2];
                }
                uint8_t * o = px + ((size_t)y * DIAL_N * 4 + what * DIAL_N + x) * 4;
                for (int c = 0; c < 3; c++)
                    o[c] = in ? (uint8_t)(sum[c] / in + 0.5f) : what == DIAL_RING ? 255 : 60;
                o[3] = (uint8_t)(255 * in / (DIAL_SUB * DIAL_SUB));
            }
    dial_tex = tex_rgba(px, DIAL_N * 4, DIAL_N, TEX_MIPMAP);
    free(px);
}

static void dial_put(int what, float cx, float cy, float r)
{
    if (!dial_tex)
        dial_make();
    if (!dial_tex)
        return;
    const Sprite s = {dial_tex, what * 0.25f, 0, (what + 1) * 0.25f, 1, DIAL_N, DIAL_N};
    gfx_sprite(&s, cx - r * DIAL_R, cy - r * DIAL_R, 2 * r * DIAL_R, 2 * r * DIAL_R, WHITE);
}

// one of the ring's ten, in a colour: the slice of the picture it's in
static void dial_segment(float cx, float cy, float r, int k, uint32_t c)
{
    if (!dial_tex)
        return;
    const float a0 = k * 0.62831853f, a1 = (k + 1) * 0.62831853f, in = 0.70f, out = 1.045f;
    const float d[4][2] = {{sinf(a0) * in, -cosf(a0) * in}, {sinf(a0) * out, -cosf(a0) * out}, {sinf(a1) * out, -cosf(a1) * out}, {sinf(a1) * in, -cosf(a1) * in}};
    float p[4][3], uv[4][2];
    for (int i = 0; i < 4; i++) {
        p[i][0] = cx + d[i][0] * r, p[i][1] = cy + d[i][1] * r, p[i][2] = 0;
        uv[i][0] = (DIAL_RING + 0.5f + d[i][0] / DIAL_R * 0.5f) * 0.25f, uv[i][1] = 0.5f + d[i][1] / DIAL_R * 0.5f;
    }
    const uint32_t cc[4] = {c, c, c, c};
    gfx_tex(dial_tex);
    gfx_quad((const float (*)[3])p, (const float (*)[2])uv, cc);
}

static void st_dial_bezel(float cx, float cy, float bez)
{
    if (st_shadow_on())
        st_arc_fade(cx + bez * 0.03f, cy + bez * 0.08f, bez * 0.88f, bez * 1.16f, RGBA(0, 0, 0, 150));
    dial_put(DIAL_BODY, cx, cy, bez / DIAL_BEZ);
}

// the dial, and what it answers to: it kicks as the multiplier goes up, and shakes when it's lost
static void st_dial_face(float cx, float cy, float r, int m);
static void st_dial(float cx, float cy, float r, int m)
{
    const float up = ev_at(G.ev.up, 0.32f), lost = ev_at(G.ev.lost, 0.4f);
    st_dial_face(cx + (lost < 1 ? sinf(lost * 38) * r * 0.09f * (1 - lost) : 0), cy, up < 1 ? r * (1 + 0.15f * sinf(up * 3.14159f) * (1 - up * 0.5f)) : r, m);
}

// the dial's face: a ring of segments filling toward the next multiplier in that one's colour, the LCD in the
// current one's (its footage: 1x white, 2x lime, 3x pink, 4x blue; Star Power its own blue-white - not orange, the user: "why star power shi orange")
static void st_dial_face(float cx, float cy, float r, int m)
{
    static const uint32_t mc[5] = {RGBA(230, 234, 240, 255), RGBA(205, 236, 60, 255), RGBA(238, 52, 140, 255),
                                   RGBA(104, 178, 232, 255), RGBA(150, 232, 255, 255)};   // (Star Power: its blue-white; 4x Stage Tour's powder blue)
    int base = G.sp_active ? m / 2 : m;
    base = base < 1 ? 1 : base > 4 ? 4 : base;
    const float up = ev_at(G.ev.up, 0.45f), lost = ev_at(G.ev.lost, 0.5f);
    const uint32_t ring_c = G.sp_active ? mc[4] : mc[base < 4 ? base : 3], digit_c = G.streak == 0 && !G.sp_active ? RGBA(196, 200, 208, 255) : st_mix(G.sp_active ? mc[4] : mc[base - 1], WHITE, 0.14f);
    // (its ring, four times its size: one flat colour, fine dark lines between ten segments - a note each - in a silver line that's brightest on top)
    const float R0 = r * 0.735f, R1 = r * 0.980f;
    dial_put(DIAL_FACE, cx, cy, r);
    enum { SEGS = 10 };
    const int into = base >= 4 ? SEGS : G.streak % SEGS;
    for (int k = 0; k < SEGS; k++) {
        // (the one this note lit: brighter for a moment)
        const float hot = k == into - 1 && base < 4 ? 1 - clamp01((float)(G.t - G.rate_t) / 0.22f) : 0;
        dial_segment(cx, cy, r, k, k < into ? st_mix(ring_c, WHITE, 0.06f + 0.5f * hot) : RGBA(44, 45, 48, 255));
    }
    if (up < 1 || lost < 1) {
        // (up: its new colour thrown out as a ring of light; lost: the ring red, dying down)
        const float k = up < 1 ? up : lost, a = (1 - k) * (1 - k);
        const uint32_t c = up < 1 ? (G.sp_active ? mc[4] : mc[base - 1]) & 0xffffffu : 0x2838e8u;      // (red, as the crowd's meter)
        gfx_blend(BLEND_ADD);
        if (up < 1) {
            const float r1 = r * (1.05f + 0.75f * k * (2 - k));
            st_arc(cx, cy, r1 - r * 0.16f * (1 - k), r1, 0, 6.2832f, c | (uint32_t)(230 * a) << 24);
        }
        st_arc(cx, cy, R0, R1, 0, 6.2832f, c | (uint32_t)((up < 1 ? 150 : 215) * a) << 24);
        gfx_blend(BLEND_ALPHA);
    }
    char t[8];
    snprintf(t, sizeof(t), "%d", m);
    const float k_ = m >= 10 ? 0.74f : 1, dh = r * 0.80f * k_, dw = r * 0.40f * k_, xw = r * 0.12f * k_, gap = r * 0.085f * k_, tot = (float)strlen(t) * (dw + gap) + 2 * xw;
    float x0 = cx - tot / 2;
    for (int c = 0; t[c]; c++, x0 += dw + gap)
        st_digit(x0, cy - dh / 2, dw, dh, t[c] - '0', digit_c);
    // the x: four strokes, wide at the corners and thin in the middle
    const float mx = x0 + xw, yh = r * 0.19f * k_, g = r * 0.014f;
    for (int k = 0; k < 4; k++) {
        const float sx_ = k & 1 ? 1 : -1, sy_ = k & 2 ? 1 : -1;
        const float q[4][2] = {{mx + sx_ * xw, cy + sy_ * yh}, {mx + sx_ * g, cy + sy_ * yh * 0.34f}, {mx + sx_ * g, cy + sy_ * g}, {mx + sx_ * xw * 0.96f, cy + sy_ * yh * 0.4f}};
        st_quad(q, digit_c, digit_c);
    }
}

// Stage Tour's HUD, laid out from its own footage (measured against the highway: the plates' right ends just off the
// left rail at 81% and 69% of the highway seen, the dial at 48% a highway-sixth out from the rail, the meters in the
// rails from the strikeline to 60%), everything sized by the highway's width at the strikeline
static void draw_hud_st(void)
{
    float lx, ly, lx2, ly2, rx, ry, rx2, ry2;
    project(-HALF_W, 0, 0.0f, &lx, &ly);
    project(-HALF_W, 0, Z_FAR, &lx2, &ly2);
    project(HALF_W, 0, 0.0f, &rx, &ry);
    project(HALF_W, 0, Z_FAR, &rx2, &ry2);
    hud_local(&lx, &ly), hud_local(&lx2, &ly2), hud_local(&rx, &ry), hud_local(&rx2, &ry2);
    bool flipped = lx > rx;
    if (flipped) {
        // (the camera has the world's x turned round: whichever rail is on the screen's left)
        float a = lx, b2 = ly, c = lx2, d = ly2;
        lx = rx, ly = ry, lx2 = rx2, ly2 = ry2;
        rx = a, ry = b2, rx2 = c, ry2 = d;
    }
    // how far up the highway is seen: its far end, or where it leaves the screen's top
    float zvis = Z_FAR;
    if (ly2 < 0) {
        float k = ly / (ly - ly2);
        // (the z where the rail meets the screen's top: found along it, perspective isn't a straight line in z)
        float lo = 0, hi = Z_FAR;
        for (int it = 0; it < 24; it++) {
            float mid = (lo + hi) / 2, sx_, sy_;
            project(-HALF_W, 0, mid, &sx_, &sy_);
            hud_local(&sx_, &sy_);
            if (sy_ > 0)
                lo = mid;
            else
                hi = mid;
        }
        zvis = lo;
        lx2 = lx + (lx2 - lx) * k, ly2 = 0;
        float k2 = ry / (ry - ry2);
        rx2 = rx + (rx2 - rx) * k2, ry2 = 0;
    }
    float hw = rx - lx;
    if (hw < 60)
        return;
    // Stage Tour's cluster (its footage): the meter climbs the rail from the keys and runs straight into the streak
    // plate, which caps the rail; the score plate sits right on top of that; the dial nests beside the meter's top,
    // against the rail. One piece, joined, nothing hanging off on its own. Its top kept low (the meter's top at 67%
    // of the screen's height) so the meters stay short
    float ox0, oy0, ox1, oy1, outer = flipped ? HALF_W + ST_RAIL_W : -HALF_W - ST_RAIL_W, inner = flipped ? HALF_W : -HALF_W;
    st_pt(outer, 0, &ox0, &oy0);
    st_pt(outer, zvis, &ox1, &oy1);
    float ix0, iy0, ix1, iy1;
    st_pt(inner, 0, &ix0, &iy0);
    st_pt(inner, zvis, &ix1, &iy1);
    #define EDGE_X(Y) (oy1 < oy0 - 1 ? ox0 + (ox1 - ox0) * (oy0 - (Y)) / (oy0 - oy1) : ox0)
    float bx0, by0, bx1, by1;
    st_pt(inner + (flipped ? ST_HANG : -ST_HANG), 0, &bx0, &by0);
    st_pt(inner + (flipped ? ST_HANG : -ST_HANG), zvis, &bx1, &by1);
    #define BAR_X(Y) (by1 < by0 - 1 ? bx0 + (bx1 - bx0) * (by0 - (Y)) / (by0 - by1) : bx0)
    #define IN_X(Y) (iy1 < iy0 - 1 ? ix0 + (ix1 - ix0) * (iy0 - (Y)) / (iy0 - iy1) : ix0)
    // (several: a size up for their highway's, or the numbers are too small to read)
    const float pk = st_size();
    // (their heights as the board's perspective has them: the nearer one's the taller)
    const float ph[2] = {SCREEN_H * 0.0425f * pk, SCREEN_H * 0.0480f * pk}, pw0[2] = {SCREEN_W * 0.150f * pk, SCREEN_W * 0.130f * pk}, pgap = SCREEN_H * 0.0042f * pk;
    float ymt = SCREEN_H * (duo.on && duo.players > 2 ? 0.58f : 0.639f);       // (three or four: seen from higher up, longer)
    if (ymt > oy0 - ph[0] * 3)
        ymt = oy0 - ph[0] * 3;              // (a strikeline set high: the meter keeps some length)
    // the meters' top: just under the streak plate, as the footage has Stage Power's
    float zm = st_z_at(outer, ymt, zvis);
    // (the crowd meter: the whole length, red to yellow to green, the yellow at its half - the teal the footage has over
    // them is the Tour's energy-tank bonus, the user: "the yellow is supposed to be half, blue is bonus added on tour")
    float zrock = zm;
    // the rails first: the meters set low in the frame, their far ends' slant running in behind the streak's plate
    // (clear of the meter's top, the rail seen between: Stage Tour's, four times its size)
    float py[2];
    py[1] = ymt - SCREEN_H * 0.0115f * pk - ph[1];
    py[0] = py[1] - pgap - ph[0];
    const float plates_z = st_z_at(inner, py[0] + 1.5f, zvis);
    // (the right rail's edges: the left's across the board's middle)
    float cx0, cy0, dx0, dy0;
    st_pt(-inner, 0, &cx0, &cy0), st_pt(-inner, zvis, &dx0, &dy0);
    float ex0, ey0, fx0, fy0;
    st_pt(-inner + (flipped ? -ST_HANG : ST_HANG), 0, &ex0, &ey0), st_pt(-inner + (flipped ? -ST_HANG : ST_HANG), zvis, &fx0, &fy0);
    #define RIN_X(Y) (dy0 < cy0 - 1 ? cx0 + (dx0 - cx0) * (cy0 - (Y)) / (cy0 - dy0) : cx0)
    #define RBAR_X(Y) (fy0 < ey0 - 1 ? ex0 + (fx0 - ex0) * (ey0 - (Y)) / (ey0 - fy0) : ex0)
    const bool right = st_on_rail();
    // (as wide as the screen leaves them: the first of four stands at its left edge)
    float edge = 5, edge_y = 0;
    hud_local(&edge, &edge_y);
    StHung hung[2][2];
    for (int row = 0; row < 2; row++) {
        const float ex = IN_X(py[row]), rx_ = RIN_X(py[row]), w = pw0[row], l = duo.on && ex - w < edge ? edge : ex - w;
        hung[0][row] = (StHung){-1, l, ex, BAR_X(py[row]), BAR_X(py[row] + ph[row]), py[row], ph[row]};
        hung[1][row] = (StHung){1, rx_ + w, rx_, RBAR_X(py[row]), RBAR_X(py[row] + ph[row]), py[row], ph[row]};
    }
    for (int k = 0; k < (right ? 4 : 2); k++)
        st_hung_shadow(&hung[k >> 1][k & 1]);
    st_spine_z = -1;     // (no spine: the plates sit on the board's edge, as the user has it: "weird")
    st_plates_z = plates_z;
    st_rail(flipped ? 1 : -1, zvis, zrock, G.rock, true, false);
    st_plates_z = right ? plates_z : -1;
    st_rail(flipped ? -1 : 1, zvis, zm, G.sp < 0 ? 0 : G.sp > 1 ? 1 : G.sp, false, G.sp_active);
    st_spine_z = st_plates_z = -1;
    double gap = G.score - G.shown_score;
    G.shown_score = gap < 1 ? G.score : G.shown_score + gap * 0.25 + 1;
    // the plates, clipped on to the rails: the score over the streak on the left, the time over the stars on the right
    for (int row = 1; row >= 0; row--) {
        const StHung * h = &hung[0][row];
        st_hung(h);
        const float mid = h->top + h->ph * 0.5f, cut = (h->ct + h->cb) / 2, dh = h->ph * 0.53f, dw = h->ph * 0.285f;
        const int most = row ? 8 : 10, fit = (int)((cut - h->l - h->ph * 1.47f) / (h->ph * 0.405f));
        st_icon(h->l + h->ph * (row ? 0.64f : 0.6f), mid, h->ph * 0.0275f, row);
        st_number(cut - h->ph * 0.42f, mid - dh / 2, dw, dh, row ? (long)G.streak : (long)G.shown_score, fit < most ? (fit < 5 ? 5 : fit) : most, RGBA(246, 247, 248, 255));
    }
    for (int row = 1; row >= 0 && right; row--) {
        const StHung * h = &hung[1][row];
        st_hung(h);
        const float mid = h->top + h->ph * 0.5f, cut = (h->ct + h->cb) / 2 + h->ph * 0.42f, end = h->l - h->ph * 0.6f;
        if (!row) {
            // the time left, how far in, and the clock at the plate's outer end
            const double len = G.song->length_ms / 1000.0;
            const float dh = h->ph * 0.53f, dw = h->ph * 0.285f, x0 = cut + st_time(cut, mid - dh / 2, dw, dh, (int)(len - (G.t > 0 ? G.t : 0) + 0.5)) + h->ph * 0.42f, x1 = end - h->ph * 0.62f;
            if (x1 > x0 + 8) {
                const float f = clamp01((float)(G.t / len));
                gfx_rect(x0, mid - 1.6f, x1 - x0, 3.2f, RGBA(18, 19, 21, 255));
                gfx_rect(x0, mid - 1.6f, (x1 - x0) * f, 3.2f, RGBA(96, 214, 248, 255));
                gfx_rect(x0 + (x1 - x0) * f - 0.8f, mid - 3.4f, 1.6f, 6.8f, RGBA(214, 244, 255, 255));
            }
            st_clock(end, mid, h->ph * 0.30f);
        } else
            st_stars_row(cut + h->ph * 0.10f, (h->l - h->ph * 0.55f - cut - h->ph * 0.10f) / 4, mid, h->ph * 0.33f);
    }
    #undef RIN_X
    #undef RBAR_X
    hud_events();
    // the dial: clear under the plates, beside the meter, on a stub off its frame
    const int m = multiplier();
    float r = SCREEN_W * 0.0247f * pk, bez = r * 1.185f, cy = ymt + bez * 1.03f;
    if (cy > oy0 - r)
        cy = oy0 - r * 1.2f;
    // (tucked in against the meter, its left inside the plates' - measured on Stage Tour's: it stood off on its own, out past them)
    float cx = EDGE_X(cy) - bez - 12.0f * pk;
    if (duo.on && cx - bez < edge) {
        const float room = cx + bez - edge;     // (the first of four, at the screen's edge: as big as fits)
        bez = room / 2;
        r = bez / 1.185f;
        cx = edge + bez;
    }
    {
        // (an arm of the same black steel, down out of its right side on to the meter's housing: what holds it)
        const float a = 0.62f, ca = cosf(a), sa = sinf(a), t = bez * 0.15f, x0 = cx + ca * bez * 0.80f, y0 = cy + sa * bez * 0.80f;
        float len = bez * 0.2f;
        for (int k = 0; k < 24 && x0 + ca * len < EDGE_X(y0 + sa * len) + 2.0f * pk; k++)
            len += bez * 0.03f;
        const float br[4][2] = {{x0 + sa * t, y0 - ca * t}, {x0 + ca * len + sa * t, y0 + sa * len - ca * t}, {x0 + ca * len - sa * t, y0 + sa * len + ca * t}, {x0 - sa * t, y0 + ca * t}}, rr[4] = {0, 0, 0, 0};
        float p[ST_PATH][2];
        const int n = st_path(br, rr, 4, p);
        st_edge(p, n, 0, 0, -0.2f, 1.1f, RGBA(9, 9, 12, 220), RGBA(9, 9, 12, 220), RGBA(9, 9, 12, 220), true);
        st_quad(br, RGBA(44, 46, 56, 255), RGBA(24, 25, 32, 255));
        st_line(br[0][0], br[0][1] + 0.6f, br[1][0], br[1][1] + 0.6f, 0.9f, RGBA(96, 98, 108, 255));
        st_dial_bezel(cx, cy, bez);
    }
    st_dial(cx, cy, r, m);
    #undef EDGE_X
    #undef IN_X
    #undef BAR_X
}

// On a phone held upright: the meters in their rails down both sides of the board, and a steel bar across the top of the picture with the dial in the middle of it, the score on its left and
// the streak and the stars on its right. (It was a dome and three plates in the corner over the stage, a tenth of the screen, and two thin white lines for rails)
static void draw_hud_up(void)
{
    if (!G.vocal) {
        float lx, ly, lx2, ly2, rx, ry;
        st_pt(-HALF_W, 0, &lx, &ly), st_pt(-HALF_W, Z_FAR, &lx2, &ly2), st_pt(HALF_W, 0, &rx, &ry);
        const float left = lx > rx ? 1 : -1;        // (this camera has the board the other way round: whichever side's on the screen's left)
        const float zm = st_z_at(-HALF_W - ST_RAIL_W, ly - (ly - fmaxf(ly2, 0)) * 0.70f, Z_FAR);
        st_spine_z = st_plates_z = -1;
        st_rail(left, Z_FAR, zm, G.rock, true, false);
        st_rail(-left, Z_FAR, zm, G.sp < 0 ? 0 : G.sp > 1 ? 1 : G.sp, false, G.sp_active);
    } else {
        // (a singer has no rails: the crowd's meter under the bar, Star Power's is on its button)
        const float mx = PORTRAIT_CROP + 12, my = PORTRAIT_BAR + 3;
        st_flat_plate(mx - 5, my - 5, SCREEN_W - 2 * mx + 10, 20);
        lamp_meter(mx, my + 1, SCREEN_W - 2 * mx, 8, G.rock, 0, 34);
    }
    const double gap = G.score - G.shown_score;
    G.shown_score = gap < 1 ? G.score : G.shown_score + gap * 0.25 + 1;
    const float x0 = PORTRAIT_CROP + 5, x1 = SCREEN_W - PORTRAIT_CROP - 5, mid = SCREEN_W / 2, y = 9, ph = PORTRAIT_BAR - 17, cy = y + ph / 2, dh = ph * 0.50f, dw = ph * 0.265f;
    st_flat_plate(x0, y, x1 - x0, ph);
    st_icon(x0 + ph * 0.55f, cy, ph * 0.0275f, 0);
    st_number(mid - ph * 1.05f, cy - dh / 2, dw, dh, (long)G.shown_score, 8, RGBA(246, 247, 248, 255));
    st_icon(mid + ph * 1.30f, cy, ph * 0.0275f, 1);
    st_number(mid + ph * 3.10f, cy - dh / 2, dw, dh, (long)G.streak, 4, RGBA(246, 247, 248, 255));
    const float s0 = mid + ph * 3.10f + ph * 0.42f, R = fminf(ph * 0.21f, (x1 - ph * 0.35f - s0) / 10);
    st_stars_row(s0 + R, (x1 - ph * 0.30f - s0 - 2 * R) / 4, cy, R);
    hud_events();
    const float r = ph * 0.66f, bez = r * DIAL_BEZ;
    st_dial_bezel(mid, cy + 3, bez);
    st_dial(mid, cy + 3, r, multiplier());
}

// two posts of steel from the screen's foot up to there, for what a singer's strip has on it
static void hud_posts(float x0, float x1, float from)
{
    float ex = 0, foot = SCREEN_H + gfx_over_y();
    hud_local(&ex, &foot);
    for (int k = 0; k < 2; k++) {
        const float x = k ? x1 : x0;
        gfx_rect(x - 5.5f, from, 11, foot - from + 2, RGBA(12, 12, 15, 230));
        gfx_rect(x - 4.5f, from, 9, foot - from + 2, RGBA(62, 64, 72, 255));
        gfx_rect(x - 4.5f, from, 1.2f, foot - from + 2, RGBA(128, 130, 136, 255));
    }
}

// Stage Tour's for a singer, who has no highway to build it on: the same pieces in the corner - the dial, the score and the
// phrases on their plates beside it, the crowd's meter and Star Power's along their foot. (They had the classic dome and its
// tubes whichever HUD was picked)
static void draw_hud_st_vox(void)
{
    const float pk = st_size(), r = SCREEN_W * 0.034f * pk, bez = r * 1.2f, ph = ST_VOX_PH * pk, pw = SCREEN_W * 0.17f * pk, gap = ST_VOX_GAP, mh = ST_VOX_MH * pk;
    // (several on this device: in the middle of their strip, where the others have their highways)
    const float cx = (duo.on ? hud_mid_x() - (2 * bez + 8 + pw) / 2 : 24) + bez, l = cx + bez + 8;
    float y = st_vox_top();
    if (game_touch_pads)
        y -= 70;                        // (the thumbs' corner)
    const float cy = y + ph + gap / 2 + (gap + mh) * 0.5f;
    double d = G.score - G.shown_score;
    G.shown_score = d < 1 ? G.score : G.shown_score + d * 0.25 + 1;
    for (int k = 4; st_shadow_on() && k >= 0; k--) {
        const uint32_t c = RGBA(0, 0, 0, 34);
        st_arc(cx + r * 0.1f, cy + r * 0.16f, 0, bez + 1.5f + k * r * 0.05f, 0, 6.2832f, c);
        gfx_round_rect(l - k * 1.4f + 3, y - k * 1.4f + 4, pw + k * 2.8f, 2 * ph + 3 * gap + 2 * mh + k * 2.8f, 8, c, c);
    }
    // (held by something: a steel arm from the screen's edge, or on two posts up from its foot)
    if (duo.on)
        hud_posts(cx, l + pw * 0.72f, cy);
    else
        st_flat_plate(-gfx_over_x() - 8, cy - bez * 0.22f, cx + gfx_over_x() + 8, bez * 0.44f);
    for (int row = 0; row < 2; row++) {
        const float t = y + row * (ph + gap), dh = ph * 0.62f;
        st_flat_plate(l, t, pw, ph);
        st_icon(l + ph * 0.62f, t + ph / 2, ph * 0.0262f, row);
        st_number(l + pw - ph * 0.45f, t + (ph - dh) / 2, dh * 0.5f, dh, row ? (long)G.streak : (long)G.shown_score, 8, RGBA(242, 246, 252, 255));
    }
    // the meters: the highway's lamps, laid along
    for (int row = 0; row < 2; row++)
        lamp_meter(l, y + 2 * (ph + gap) + row * (mh + gap), pw, mh, row ? (float)G.sp : G.rock, row ? 1 + G.sp_active : 0, 30);
    st_dial_bezel(cx, cy, bez);
    hud_events();
    st_dial(cx, cy, r, multiplier());
}

// ---- the original HUD, on the same steel as the other: World Tour's dome and its colours, but every piece of it held by something. The score and the streak hang on the left rail with
// the dome standing on them; the multiplier and the lamps that count to the next on the right one. (World Tour's own had the multiplier and its bulbs beside the board, on nothing:
// "the og hud is horrible too", "the two shits on the right are hanging not properly". It isn't to be put back)
static bool gh_hung(void)
{
    return cfg.hud_style != 1 && plat_below() <= 0 && !G.vocal && (duo.on || !(game_touch_pads && cfg.touch_frets == 2));
}

// The plates, the upper ones first: l the left's (the score, the streak and, where there's nothing on the right, the multiplier with its lamps), r the right's. x0: how far left they
// can be seen. top_z: how far up the board they reach. rail: they hang on it; else they're one block, for a singer or a phone's corner
enum { GH_MOST = 3 };
typedef struct { StHung l[GH_MOST], r[2]; int nl, nr, left; bool rail; float x0, top_z; } GhHud;
static const float gh_ph[GH_MOST] = {0.058f, 0.046f, 0.046f}, gh_pw[GH_MOST] = {0.166f, 0.142f, 0.142f};
#define GH_GAP 0.0045f

// where they hang. False: no highway to speak of
static bool gh_places(GhHud * g)
{
    float ix[2], iy[2], fx[2], fy[2], bx[2], by[2], gx[2], gy[2], lx, ly;
    project(-HALF_W, 0, 0, &lx, &ly);
    float rx, ry;
    project(HALF_W, 0, 0, &rx, &ry);
    g->left = lx > rx ? 1 : -1;
    const float zf = 12;
    if (fabsf(rx - lx) < 60)
        return false;
    for (int k = 0; k < 2; k++) {
        const float side = k ? -g->left : g->left;
        st_pt(side * HALF_W, 0, &ix[k], &iy[k]), st_pt(side * HALF_W, zf, &fx[k], &fy[k]);
        st_pt(side * (HALF_W + ST_HANG), 0, &bx[k], &by[k]), st_pt(side * (HALF_W + ST_HANG), zf, &gx[k], &gy[k]);
    }
    if (fy[0] > iy[0] - 40)
        return false;
    #define AT(X0, Y0, X1, Y1, Y) ((X0) + ((X1) - (X0)) * ((Y0) - (Y)) / ((Y0) - (Y1)))
    const float pk = st_size(), gap = SCREEN_H * GH_GAP * pk;
    float ph[GH_MOST], w[GH_MOST], py[GH_MOST], foot = fminf(SCREEN_H * 0.835f, iy[0] - SCREEN_H * 0.02f), short_of = 0, ey = 0;
    for (int k = 0; k < GH_MOST; k++)
        ph[k] = SCREEN_H * gh_ph[k] * pk, w[k] = SCREEN_W * gh_pw[k] * pk * (duo.on && duo.players > 2 ? 0.80f : 1);        // (three or four: closer in, or they'd be up over the names)
    g->nl = duo.on ? 3 : 2, g->nr = duo.on ? 0 : 2, g->rail = true;
    g->x0 = duo.on ? 5 : -1e9f;
    if (duo.on)
        hud_local(&g->x0, &ey);
    // several: all of it on the left, and up the board to where it fits between two highways and the first's between the screen's edge and it: the same height for all of them
    float apart = 0, first = 0;
    if (duo.on) {
        float s0, o0, s1, o1, o;
        duo_slot(0, &s0, &o0), duo_slot(1, &s1, &o1), duo_slot(G.player_index, &s1, &o);
        apart = SCREEN_W * (o1 - o0) / 2 / fmaxf(hud_s, 0.1f), first = SCREEN_W * (o - o0) / 2 / fmaxf(hud_s, 0.1f);
    }
    for (;; foot -= 4) {
        float y = foot;
        short_of = 0;
        for (int row = g->nl - 1; row >= 0; row--) {
            py[row] = y - ph[row];
            const float edge = fmaxf(g->x0 + first, AT(bx[1], by[1], gx[1], gy[1], y) - apart + 8);
            short_of = fmaxf(short_of, edge + w[row] - AT(ix[0], iy[0], fx[0], fy[0], py[row]));
            y = py[row] - gap;
        }
        if (!duo.on || short_of <= 0 || foot < SCREEN_H * 0.5f)
            break;
    }
    for (int row = 0; duo.on && row < g->nl; row++)
        w[row] = fmaxf(w[row] - short_of, 70);
    for (int k = 0; k < 2; k++)
        for (int row = 0; row < (k ? g->nr : g->nl); row++) {
            const float ex = AT(ix[k], iy[k], fx[k], fy[k], py[row]), s_ = k ? 1 : -1;
            const StHung h = {s_, ex + s_ * w[row], ex, AT(bx[k], by[k], gx[k], gy[k], py[row]), AT(bx[k], by[k], gx[k], gy[k], py[row] + ph[row]), py[row], ph[row]};
            *(k ? &g->r[row] : &g->l[row]) = h;
        }
    #undef AT
    g->top_z = st_z_at(g->left * HALF_W, py[0] + 1.5f, Z_FAR);
    return true;
}

// One block of them where there's no rail: from l (off the screen's edge, for them to come out of it), w wide, its foot there
static float gh_block_high(float pk)
{
    return SCREEN_H * (gh_ph[0] + gh_ph[1] + gh_ph[2] + 2 * GH_GAP) * pk;
}

static void gh_block(GhHud * g, float l, float w, float foot, float pk)
{
    g->nl = 3, g->nr = 0, g->rail = false, g->x0 = -gfx_over_x();
    for (int row = 2; row >= 0; row--) {
        const float ph = SCREEN_H * gh_ph[row] * pk, top = foot - ph;
        g->l[row] = (StHung){-1, l, l + w, l + w, l + w, top, ph};
        foot = top - SCREEN_H * GH_GAP * pk;
    }
}

// (a singer's, several on this device: in the middle of their strip, on two posts that come up from the screen's foot. How far down it ends, how wide; and the top of its dome's tubes)
#define GH_VOX_FOOT (SCREEN_H - 20.0f)
#define GH_VOX_W (SCREEN_W * 0.20f)
static float gh_vox_top(void)
{
    return GH_VOX_FOOT - gh_block_high(st_size()) - 129 * GH_VOX_W * st_size() * 0.86f / 188;
}

static void gh_rails(const GhHud * g)
{
    for (int k = 0; k < g->nl; k++)
        st_hung_shadow(&g->l[k]);
    for (int k = 0; k < g->nr; k++)
        st_hung_shadow(&g->r[k]);
    for (int side = -1; side < 2; side += 2) {
        if (side == g->left || g->nr)
            st_hang(side * HALF_W, side, Z_NEAR, g->top_z);
        st_bar(side * HALF_W, side, Z_NEAR + 0.01f, g->top_z);
    }
}

// the dark glass in a plate, for its light to be on: from its outer end to its cut
static void gh_glass(const StHung * h, uint32_t top, uint32_t foot)
{
    const float in = h->ph * 0.15f, y0 = h->top + in, y1 = h->top + h->ph - in, lean = (h->cb - h->ct) / h->ph, a = h->l - h->s * h->ph * 0.17f, c = h->ct + h->s * h->ph * 0.40f, r = h->ph * 0.12f;
    const float v[4][2] = {{a, y0}, {c + lean * in, y0}, {c + lean * (h->ph - in), y1}, {a, y1}}, m[4][2] = {{v[1][0], y0}, {a, y0}, {a, y1}, {v[2][0], y1}}, rr[4] = {r, r, r, r};
    float p[ST_PATH][2];
    const int n = st_path(h->s < 0 ? v : m, rr, 4, p);
    st_fill(p, n, top, foot);
    st_edge(p, n, 0, 0, -0.2f, 0.9f, RGBA(8, 8, 9, 255), RGBA(20, 20, 22, 255), RGBA(92, 94, 99, 255), false);
}

// the multiplier, dh tall, its middle at x: in its own colour, popping as it goes up
static void gh_mult(float x, float mid, float dh, int m, uint32_t c)
{
    dh *= 1 + G.mult_pop * 0.22f;
    const float dw = dh * 0.54f, st = dw * 1.36f;
    if (m > 1 || G.mult_pop > 0.02f) {
        gfx_blend(BLEND_ADD);
        st_halo(x, mid, dh * 2.3f, with_alpha(c, 0.16f + 0.40f * G.mult_pop));
        gfx_blend(BLEND_ALPHA);
    }
    char t[8];
    snprintf(t, sizeof(t), "%d", m);
    const int n = (int)strlen(t);
    const float xw = dw * 0.42f, all = n * st + 2 * xw;
    float at = x - all / 2;
    for (int k = 0; k < n; k++, at += st)
        st_digit(at, mid - dh / 2, dw, dh, t[k] - '0', c);
    // (the x: two strokes)
    const float mx = at + xw, my = mid + dh * 0.14f, hx = xw * 0.9f, hy = dh * 0.26f;
    st_line(mx - hx, my - hy, mx + hx, my + hy, dh * 0.105f, c);
    st_line(mx - hx, my + hy, mx + hx, my - hy, dh * 0.105f, c);
}

// ten lamps from x0 to x1, a note each, to the next multiplier: in the colour it'll be
static void gh_lamps(float x0, float x1, float mid, float most, uint32_t now, int base)
{
    const int max_m = mult_max(), lit = base >= max_m ? 10 : G.streak % 10;
    const uint32_t next = G.sp_active || base >= max_m ? now : base == 1 ? RGBA(255, 178, 66, 255) : base == 2 ? RGBA(112, 240, 120, 255) : RGBA(214, 122, 255, 255);
    // (where they'd be too small to see, five of them, two notes each: the last one half lit for the odd one)
    const int each = fabsf(x1 - x0) < 80 ? 2 : 1, many = 10 / each;
    const float step = (x1 - x0) / (many - 1), r = fminf(fabsf(step) * 0.36f, most);
    for (int k = 0; k < many; k++) {
        const float x = x0 + k * step;
        st_arc_lit(x, mid, 0, r * 1.28f, 0, 6.2832f, RGBA(118, 120, 126, 255), RGBA(48, 49, 53, 255));
        const float on = lit >= (k + 1) * each ? 1 : lit > k * each ? 0.5f : 0;
        if (on < 1)
            st_arc_lit(x, mid, 0, r, 0, 6.2832f, RGBA(34, 34, 38, 255), RGBA(18, 18, 21, 255));
        if (on > 0) {
            st_arc_lit(x, mid, 0, r, 0, 6.2832f, with_alpha(mix_white(next, 0.55f), on), with_alpha(next, on));
            gfx_blend(BLEND_ADD);
            st_halo(x, mid, r * 3.0f, with_alpha(next, (k == (lit - 1) / each && base < max_m ? 0.75f : 0.38f) * on));
            gfx_blend(BLEND_ALPHA);
        }
    }
}

static void gh_plates(const GhHud * g)
{
    const int m = multiplier(), base = G.sp_active ? m / 2 : m;
    const double gap = G.score - G.shown_score;
    G.shown_score = gap < 1 ? G.score : G.shown_score + gap * 0.25 + 1;
    for (int k = g->nl - 1; k >= 0; k--)
        if (g->rail)
            st_hung(&g->l[k]);
        else
            st_flat_plate(g->l[k].l, g->l[k].top, g->l[k].ct - g->l[k].l, g->l[k].ph);
    for (int k = 0; k < g->nr; k++)
        st_hung(&g->r[k]);
    // the score in World Tour's green, the streak in its orange
    for (int row = 0; row < 2; row++) {
        const StHung * p = &g->l[row];
        gh_glass(p, row ? RGBA(20, 11, 5, 255) : RGBA(7, 17, 8, 255), row ? RGBA(9, 5, 3, 255) : RGBA(3, 8, 4, 255));
        const float dh = p->ph * 0.50f, dw = dh * 0.54f, mid = p->top + p->ph * 0.5f, right = (p->ct + p->cb) / 2 - p->ph * 0.62f;
        const int fit = (int)((right - fmaxf(p->l, g->x0) - p->ph * 0.35f) / (dw * 1.42f));
        st_number(right, mid - dh / 2, dw, dh, row ? (long)G.streak : (long)G.shown_score, fit > 9 ? 9 : fit < 5 ? 5 : fit, row ? RGBA(255, 176, 70, 255) : RGBA(196, 255, 122, 255));
    }
    if (G.mult_pop > 0.02f) {
        const StHung * p = &g->l[0];
        gfx_blend(BLEND_ADD);
        st_halo((p->l + p->ct) / 2, p->top + p->ph / 2, (p->ct - p->l) * 0.55f, with_alpha(G.sp_active ? RGBA(120, 210, 255, 255) : RGBA(150, 255, 120, 255), 0.30f * G.mult_pop));
        gfx_blend(BLEND_ALPHA);
    }
    // the multiplier: amber, green, purple, Star Power's blue; and its lamps, on the right rail a plate each, else the two in one
    const uint32_t c = G.sp_active ? RGBA(120, 215, 255, 255) : base >= 4 ? RGBA(214, 122, 255, 255) : base == 3 ? RGBA(112, 240, 120, 255) : base == 2 ? RGBA(255, 178, 66, 255) : RGBA(150, 152, 158, 255);
    if (g->nr) {
        const StHung * p = &g->r[0], * q = &g->r[1];
        gh_glass(p, RGBA(15, 14, 19, 255), RGBA(7, 7, 10, 255));
        gh_mult(((p->ct + p->cb) / 2 + p->ph * 0.40f + p->l - p->ph * 0.17f) / 2, p->top + p->ph * 0.5f, p->ph * 0.64f, m, c);
        gh_glass(q, RGBA(13, 13, 16, 255), RGBA(7, 7, 9, 255));
        gh_lamps((q->ct + q->cb) / 2 + q->ph * 0.72f, q->l - q->ph * 0.50f, q->top + q->ph * 0.5f, q->ph * 0.20f, c, base);
    } else {
        const StHung * p = &g->l[2];
        const float l = fmaxf(p->l, g->x0), mid = p->top + p->ph * 0.5f;
        gh_glass(p, RGBA(14, 14, 18, 255), RGBA(7, 7, 10, 255));
        gh_mult(l + p->ph * (m > 9 ? 1.28f : 1.02f), mid, p->ph * 0.58f, m, c);
        gh_lamps(l + p->ph * (m > 9 ? 2.4f : 2.05f), (p->ct + p->cb) / 2 - p->ph * 0.72f, mid, p->ph * 0.20f, c, base);
    }
}

static void draw_hud(void)
{
    if (plat_below() > 0 && !G.view_mode && (G.vocal || (game_touch_pads && G.lanes > 0))) {
        // held upright: the strip under the picture, dark, first; the score and the pads go on it
        gfx_below_begin(plat_below());
        gfx_rect_grad(0, 0, SCREEN_W, plat_below(), RGBA(14, 12, 22, 255), RGBA(4, 4, 8, 255));
        gfx_below_end();
    }
    gfx_2d();
    gfx_blend(BLEND_ALPHA);
    float t = (float)G.t;
    // where this player's words go across: the screen's middle, or with several on one device their highway's
    const float mid_x = duo.on && !G.vocal ? hud_mid_x() : SCREEN_W / 2.0f;
    if (cfg.hit_ratings && !G.vocal && !G.paused && G.t - G.rate_t < 0.5 && G.t - G.rate_t >= 0) {
        // the last hit's rating just below the strikeline, where it never covers a note on its way in
        static const char * const rn[4] = {"PERFECT", "GREAT", "GOOD", "MISS"};
        float age = (float)(G.t - G.rate_t), sx, sy;
        project(0, 0, -0.75f, &sx, &sy);
        hud_local(&sx, &sy);
        char t2[32];
        if (cfg.hit_ratings == 2 && G.rate_kind < 3)
            snprintf(t2, sizeof(t2), "%s %+d", rn[G.rate_kind], (int)lroundf(G.rate_off * 1000));
        else
            snprintf(t2, sizeof(t2), "%s", rn[G.rate_kind]);
        {
            // (a small word in its own face, spaced out, under the buttons - no box, no count: the streak's on its plate. It was a fat
            // pill with "PERFECT x171" in yellow, the biggest thing by the buttons)
            static const uint32_t soft[4] = {RGBA(255, 232, 150, 255), RGBA(150, 238, 172, 255), RGBA(206, 210, 218, 255), RGBA(255, 104, 88, 255)};
            const float al = clamp01((0.42f - age) / 0.2f), fs = (duo.on ? 11.0f / hud_s : 14.5f) * (age < 0.05f ? 1.12f - age * 2.4f : 1), gap = fs * 0.16f;
            Font * const face = res.display ? res.display : res.ui;
            char word[32], one[2] = "";
            snprintf(word, sizeof(word), "%s", rn[G.rate_kind]);
            if (cfg.hit_ratings == 2)
                snprintf(word, sizeof(word), "%s", t2);
            float w = -gap;
            for (const char * c = word; *c; c++)
                one[0] = *c, w += font_width(face, one, fs) + gap;
            float x = sx - w / 2, y = (sy < 500 ? sy : 500) + ((G.t < 4.5 && !game_touch_pads) || (game_touch_pads && plat_below() <= 0) ? -58 : cfg.timing_bar ? -14 : 2);
            for (const char * c = word; *c; c++) {
                one[0] = *c;
                font_draw(face, one, x + fs * 0.05f, y + fs * 0.09f, fs, with_alpha(RGBA(0, 0, 0, 230), al), ALIGN_LEFT);
                font_draw(face, one, x, y, fs, with_alpha(soft[G.rate_kind], al), ALIGN_LEFT);
                x += font_width(face, one, fs) + gap;
            }
        }
    }
    if (plat_below() > 0)
        draw_hud_up();                  // (a phone held upright: one HUD, whichever's picked)
    else if (cfg.hud_style == 1 && plat_below() <= 0 && !G.vocal)
        draw_hud_st();                  // (Arcade, or Options > Highway > HUD: Stage Tour's)
    else if (cfg.hud_style == 1 && plat_below() <= 0)
        draw_hud_st_vox();
    else {
        // hung on the highway's rails; a singer's comes out of the screen's edge (several on this device: up from its foot); a phone's thumbs have the bottom corners, theirs is at the top;
        GhHud g;
        if (gh_hung() && gh_places(&g))
            gh_rails(&g);
        else if (G.vocal && duo.on) {
            const float w = GH_VOX_W * st_size(), l = hud_mid_x() - w / 2;
            hud_posts(l + w * 0.2f, l + w * 0.8f, GH_VOX_FOOT - 6);
            gh_block(&g, l, w, GH_VOX_FOOT, st_size());
            g.x0 = l;
        } else {
            const float l = -gfx_over_x() - 8, top = G.vocal ? GH_VOX_FOOT - 6 - (game_touch_pads ? 70 : 0) - gh_block_high(1) : 122;
            gh_block(&g, l, GH_VOX_W + 8, top + gh_block_high(1), 1);
        }
        // the dome stands on the upper plate, a little narrower than it
        const float x0_ = fmaxf(g.l[0].l, g.x0), wide = g.l[0].ct - x0_, q = wide * 0.86f / 188, bar_x = x0_ + wide * 0.07f, bar_w = 188 * q, bar_y = g.l[0].top;
        const float k = 0.78f * q, ks = k / 0.6f;                            // the dome's 256x256 texture (World Tour's: about 0.7 of the plate's width)
        // World Tour's plate covers the dome's lower part, the cut through its ROCK: art rows 0..150 of 256 show
        const float CUT = 150;
        const float dx = bar_x + bar_w / 2 - 128 * k, dy = bar_y + 6 * q - CUT * k;
        const float cx = dx + 129 * k, cy = dy + 124 * k;   // the centre of the dome's arc
        const float pi = 3.14159265f;
        // six tubes stand round the dome, lit as the meter fills: orange, blue once Star Power can be used
        bool blue = G.sp_active || G.sp >= 0.5f;
        float pulse = G.sp_active ? 0.85f + 0.15f * sinf(t * 6) : 1;
        if (blue) {
            float a = G.sp_active ? 0.6f * pulse : 0.3f + 0.15f * sinf(t * 4);
            gfx_blend(BLEND_ADD);
            gfx_sprite(atlas_get(res.hud, "hud_star_power_ready_glow"), cx - 125 * ks, cy - 135 * ks, 250 * ks, 210 * ks,
                       fade_alpha(RGBA(128, 204, 255, 255), a));
            gfx_blend(BLEND_ALPHA);
        }
        const Sprite * tube = atlas_get(res.hud, "hud_rock_tube");
        const Sprite * glow = atlas_get(res.hud, blue ? "hud_rock_tube_glow_full_b" : "hud_rock_tube_glow_full");
        for (int i = 0; i < 6; i++) {
            float th = (129 - i * 15.6f) * pi / 180, r = 52 * ks;
            float x = cx + r * cosf(th), y = cy - r * sinf(th), rot = pi / 2 - th;
            const float tw = 21 / 0.83f * q, tl = 40 / 0.83f * q;    // World Tour's footage: tall glass tubes standing off the rim
            sprite_rot(tube, x, y, tw, tl, tube->w / 2.0f, (float)tube->h, rot, WHITE);
            float fill = clamp01(G.sp * 6 - i) * pulse;
            if (fill > 0) {
                gfx_blend(BLEND_ADD);
                sprite_rot(glow, x, y, tw, tl, glow->w / 2.0f, (float)glow->h, rot, fade_alpha(WHITE, fill));
                gfx_blend(BLEND_ALPHA);
            }
        }
        // (no stars and no Star Power bar under the plates: World Tour has neither, and the user didn't want them)
        // the dome: the metal first, its bright window set inside it with ROCK in black, the three sectors pale, the one
        // the needle's in lit up. The art's plinth under the rim is cropped: the dome sits on the score plate
        float h = band_rock();              // (co-op: the band's, the two players' between them)
        float w0 = clamp01((0.40f - h) / 0.1f), w2 = clamp01((h - 0.60f) / 0.1f), w1 = clamp01(1 - w0 - w2);
        if (h < 0.25f)
            w0 *= 0.65f + 0.35f * fabsf(sinf(t * 6));        // failing: the red throbs
        gfx_sprite_uv(atlas_get(res.hud, "hud_rock_body"), dx, dy, 256 * k, CUT * k, 0, 0, 1, CUT / 256, RGBA(245, 230, 195, 255));
        // World Tour's rim reads as bright chrome; the art's is dark gunmetal: lifted with a warm silver pass
        gfx_blend(BLEND_ADD);
        gfx_sprite_uv(atlas_get(res.hud, "hud_rock_body"), dx, dy, 256 * k, CUT * k, 0, 0, 1, CUT / 256, RGBA(150, 140, 115, 255));
        gfx_blend(BLEND_ALPHA);
        const float wk = k * 0.9f, wx = cx - 129 * wk, wy = cy - 124 * wk;
        float fh = (dy + CUT * k - wy) / wk;    // the window's rows down to the plate
        fh = fh < 0 ? 0 : fh > 256 ? 256 : fh;
        if (w0 > 0)
            gfx_sprite_uv(atlas_get(res.hud, "hud_rock_bg_red"), wx, wy, 256 * wk, fh * wk, 0, 0, 1, fh / 256, fade_alpha(RGBA(176, 170, 150, 255), w0));
        if (w1 > 0)
            gfx_sprite_uv(atlas_get(res.hud, "hud_rock_bg_yellow"), wx, wy, 256 * wk, fh * wk, 0, 0, 1, fh / 256, fade_alpha(RGBA(176, 170, 150, 255), w1));
        if (w2 > 0)
            gfx_sprite_uv(atlas_get(res.hud, "hud_rock_bg_green"), wx, wy, 256 * wk, fh * wk, 0, 0, 1, fh / 256, fade_alpha(RGBA(176, 170, 150, 255), w2));
        {
            // World Tour's window reads pale (a cream face, the colour a tint over it), the art's is saturated: washed
            gfx_blend(BLEND_ADD);
            gfx_sprite_uv(atlas_get(res.hud, "hud_rock_bg_yellow"), wx, wy, 256 * wk, fh * wk, 0, 0, 1, fh / 256,
                          RGBA(38, 36, 28, 255));
            gfx_blend(BLEND_ALPHA);
        }
        hud_at("hud_rock_lights_all", wx, wy, wk, wk, 0, 0, 256, 128, RGBA(235, 225, 210, 235));
        gfx_blend(BLEND_ADD);
        if (w0 > 0)
            hud_at("hud_rock_lights_red", wx, wy, wk, wk, 0, 0, 128, 128, fade_alpha(WHITE, w0));
        if (w1 > 0)
            hud_at("hud_rock_lights_yellow", wx + 64 * wk, wy, wk, wk, 0, 0, 128, 128, fade_alpha(WHITE, w1));
        if (w2 > 0)
            hud_at("hud_rock_lights_green", wx + 128 * wk, wy, wk, wk, 0, 0, 128, 128, fade_alpha(WHITE, w2));
        gfx_blend(BLEND_ALPHA);
        const Sprite * needle = atlas_get(res.hud, "hud_rock_needle");
        // shorter than the sprite's own length and a narrower swing, so it stays inside the dome, and weighted: it eases to the
        // value instead of snapping with every note
        G.needle += (h - G.needle) * ease(0.1f);
        float swing = (G.needle - 0.5f) * 2 * 0.85f;
        if (h < 0.25f && !G.failed)
            swing += sinf(t * 47) * 0.04f * (0.25f - h) / 0.25f;   // in the red, the needle trembles
        if (h < 0.25f && !G.failed) {
            // and a red glow swells around the dome
            gfx_blend(BLEND_ADD);
            float gw = 230 * k, ga = (0.25f - h) / 0.25f * (0.4f + 0.3f * fabsf(sinf(t * 6)));
            gfx_sprite(atlas_get(res.game, "glow"), cx - gw / 2, cy - gw / 2, gw, gw, with_alpha(RGBA(255, 40, 20, 255), ga));
            gfx_blend(BLEND_ALPHA);
        } else if (h > 0.95f) {
            // full: a soft green glow (co-op: the band's meter, not just this player's)
            gfx_blend(BLEND_ADD);
            float gw = 210 * k;
            gfx_sprite(atlas_get(res.game, "glow"), cx - gw / 2, cy - gw / 2, gw, gw,
                       with_alpha(RGBA(80, 255, 120, 255), 0.06f + 0.05f * fabsf(sinf(t * 3))));
            gfx_blend(BLEND_ALPHA);
        }
        sprite_rot(needle, dx + 128 * k, dy + 172 * k, 13 * k, 84 * k, needle->w / 2.0f, (float)needle->h, swing, WHITE);
        // the plates over the dome's foot and the needle's pivot
        gh_plates(&g);
    }
    if (G.drums && G.t < 4.5) {
        // which thumb goes where
        // (under the song's card, over the highway; a keyboard's own keys are draw_keys': it said the Vita's to a PC)
        char hint[96];
        float a = G.t < 3.5 ? 1 : (float)(4.5 - G.t);
        if (game_touch_pads)
            snprintf(hint, sizeof(hint), "Kick: the bar above the pads");
        else
            snprintf(hint, sizeof(hint), "Kick: %s   Star Power: both cymbals together, or Select",
                     cfg.drum_layout == 1 ? "R"
                                          : cfg.drum_layout == 2 ? (G.lanes == 4 ? "R, X or Down" : "X or Down") : "R or X");
        if (game_touch_pads || !game_pc_keys || plat_pad_last()) {
            float w = font_width(res.ui, hint, 18), y = SCREEN_H * (duo.on && duo.players > 2 ? 0.56f : 0.4f);
            gfx_rect(SCREEN_W / 2 - w / 2 - 12, y - 6, w + 24, 34, with_alpha(RGBA(0, 0, 0, 170), a));
            font_draw_shadow(res.ui, hint, SCREEN_W / 2, y, 18, with_alpha(WHITE, a), ALIGN_CENTER);
        }
    }
    if (G.t < 4.5 && !G.vocal && !(G.second && net.on))
        draw_keys();                    // (not under the other device's highway: they're this keyboard's)
    if (G.drums && G.t >= 4.5) {
        double left = gap_left();
        if (left > 0.4 && left < 1e6)
            font_draw_shadow(res.ui, "FREESTYLE", SCREEN_W / 2, 124, 30,
                             with_alpha(RGBA(120, 255, 170, 255), left < 0.8 ? (float)(left - 0.4) / 0.4f : 1), ALIGN_CENTER);
    }
    if (!duo.on)
        draw_song_top();       // (several on one device: drawn once, over them all: draw_band_top)
    // held upright only the picture's middle shows: what goes by its sides goes by the screen's
    const bool upright_view = plat_below() > 0;
    const float right_edge = upright_view ? SCREEN_W - PORTRAIT_CROP : SCREEN_W;
    if (G.t - G.ach_t < 3) {
        // a gold banner rising from the bottom
        float k = (float)(G.t - G.ach_t), in = k < 0.3f ? k / 0.3f : k > 2.6f ? (3 - k) / 0.4f : 1;
        float y = SCREEN_H - 30 - 50 * in;
        float w = font_width(res.ui, G.ach_text, 22) + 40;
        gfx_rect(SCREEN_W / 2 - w / 2, y, w, 34, RGBA(40, 25, 0, (int)(220 * in)));
        gfx_rect(SCREEN_W / 2 - w / 2, y, w, 2, RGBA(255, 210, 90, (int)(255 * in)));
        font_draw_shadow(res.ui, G.ach_text, SCREEN_W / 2, y + 6, 22, with_alpha(RGBA(255, 220, 120, 255), in), ALIGN_CENTER);
    }
    if (coop_on() && !G.failed && !G.view_mode) {
        if (G.out) {
            // out: what brings them back
            float k = 0.7f + 0.3f * fabsf(sinf((float)(G.t - G.out_t) * 4));
            const float oy = duo.on && duo.players > 2 ? 34 : 0;     // (three or four: under their name tag)
            font_draw_shadow(res.title, "OUT", mid_x, 236 + oy, 70, with_alpha(RGBA(255, 80, 60, 255), k), ALIGN_CENTER);
            font_draw_fit(res.ui, "A bandmate's Star Power saves you", mid_x, 312 + oy, 24, duo.on ? 520 : 700,
                          RGBA(235, 225, 215, 255), ALIGN_CENTER);
        } else {
            // somebody else is out: Star Power saves them
            char who[48] = "";
            bool any_rem = false;
            for (int r = 0; r < rem_n && !who[0]; r++)
                if (rem[r].on) {
                    any_rem = true;
                    if (rem[r].out)
                        snprintf(who, sizeof(who), "%.23s", rem[r].name);
                }
            if (!who[0] && !any_rem && versus.on && versus.out)
                snprintf(who, sizeof(who), "%.23s", versus.name);
            for (int w = 0; duo.on && !net.on && w < duo.players && !who[0]; w++)
                if (w != G.player_index && duo_state(w)->out)
                    snprintf(who, sizeof(who), "PLAYER %d", w + 1);
            if (who[0]) {
                char t[96];
                bool ready = G.sp >= 0.5f;
                snprintf(t, sizeof(t), ready ? "STAR POWER NOW: SAVE %s!" : "%s IS OUT: FILL STAR POWER TO SAVE THEM", who);
                float k = ready ? 0.75f + 0.25f * fabsf(sinf((float)G.t * 6)) : 1;
                font_draw_fit(res.ui, t, mid_x, duo.on ? 170 : 120, ready ? 30 : 24, duo.on ? 560 : 900,
                              with_alpha(ready ? RGBA(120, 210, 255, 255) : RGBA(255, 160, 140, 255), k), ALIGN_CENTER);
            }
        }
    }
    // messages
    if (G.popup[0] && G.t - G.popup_t < 2.0 && !(cfg.hud_style == 1)) {      // (Stage Tour's HUD has none)
        float a = (float)(G.t - G.popup_t);
        float alpha = a < 1.5f ? 1 : (2.0f - a) / 0.5f;
        // (small and orange over the board's far end, World Tour's: it was a headline across the band)
        float sz = (24 + (a < 0.15f ? (0.15f - a) * 50 : 0)) * (upright_view ? 1.1f : 1);
        font_draw_shadow(res.title, G.popup, mid_x, upright_view ? 200 : 186, sz, with_alpha(RGBA(255, 178, 74, 255), alpha),
                         ALIGN_CENTER);
    }
    // a solo in progress
    const Part * p = G.part;
    for (int k = 0; k < p->solo_count; k++) {
        if (G.t >= p->solos[k].start / 1e6 && G.t < p->solos[k].end / 1e6) {
            // of the solo's notes judged so far (hit, early ones too, or missed): never past 100%
            int judged = 0;
            for (int i = G.first > 0 ? G.first - 1 : 0; i >= 0 && i < p->note_count; i--)
                if (G.solo[i] == k && G.state[i] != PENDING)
                    judged++;
                else if (p->notes[i].time / 1e6 < p->solos[k].start / 1e6)
                    break;
            for (int i = G.first; i < p->note_count && p->notes[i].time / 1e6 < G.t + WINDOW; i++)
                if (G.solo[i] == k && G.state[i] != PENDING)
                    judged++;
            int pct = judged ? G.solo_hit[k] * 100 / judged : 100;
            char t[32];
            snprintf(t, sizeof(t), "SOLO! %d%%", pct > 100 ? 100 : pct);
            // (beside the highway, on the side the close-up's player isn't: on the right it sat across the
            // guitarist's body in every solo close-up)
            int sx_ = G.cine_shot >= 0 && G.cine_shot != CS_LINE && G.cine_side > 0 ? SCREEN_W / 2 - 230 : SCREEN_W / 2 + 230;
            if (cfg.hud_style == 1 && !upright_view && !duo.on) {
                // (with Stage Tour's HUD: its clean face on a dark pill, as the hit rating)
                float fs = 20, w = font_width(res.ui, t, fs) + 30;
                gfx_round_rect(sx_ - w / 2, 206, w, fs + 12, (fs + 12) / 2, RGBA(8, 9, 12, 170), RGBA(8, 9, 12, 170));
                font_draw(res.ui, t, sx_, 211, fs, RGBA(255, 150, 70, 255), ALIGN_CENTER);
            } else
                font_draw_shadow(res.title, t, upright_view ? SCREEN_W / 2 : duo.on ? mid_x : sx_,
                                 upright_view ? 250 : duo.on && duo.players > 2 ? 200 : 210,
                                 upright_view ? 30 : 40, RGBA(255, 120, 60, 255), ALIGN_CENTER);
        }
    }
    // the top right corner, a line under another: each had a height of its own, and with the lyrics or Stage Tour's clock up
    // there they ran over them and each other
    float cy = corner_low() ? 62 : 12;
    if (duel_low() > cy)
        cy = duel_low();
    if (G.sing && cy < 78)
        cy = 78;                        // (under the pitch strip, which lay over them)
    if (upright_view)
        cy = fmaxf(cy, PORTRAIT_BAR + (G.vocal ? 24 : G.sing ? 112 : 66));      // (under the bar and the words: BOT was written across them)
    if (st_corner() && !st_on_rail())
        cy = st_corner_top() + SCREEN_H * 0.084f + 7 + 10;
    // (while the gig's poster is there, the first seconds: none of them, they were written across it)
    const bool corner = duo.on || !poster_up;
    if (G.autoplay && !duo.on && corner) {
#ifndef __vita__
        if (!getenv("GHV_NOBOTTAG"))    // (footage: autoplay without its tag)
#endif
            font_draw_shadow(res.ui, "BOT", right_edge - 70, cy, 24, RGBA(255, 255, 255, 200), ALIGN_LEFT);
        cy += 32;
    }
    if (G.replaying && !G.autoplay && corner) {
        font_draw_shadow(res.ui, "REPLAY", right_edge - 16, cy, 24, RGBA(255, 120, 110, 230), ALIGN_RIGHT);
        cy += 32;
    }
    if (cy < 44)
        cy = 44;
    if (practice.on) {
        char t[32];
        if (practice.ramp && (int)(practice.speed * 100 + 0.5f) < practice.target)
            snprintf(t, sizeof(t), "PRACTICE  %d%% > %d%%", (int)(practice.speed * 100 + 0.5f), practice.target);
        else
            snprintf(t, sizeof(t), "PRACTICE  %d%%", (int)(practice.speed * 100 + 0.5f));
        font_draw_shadow(res.ui, t, right_edge - 16, cy, 22, RGBA(255, 225, 150, 255), ALIGN_RIGHT);
        cy += 26;
        // and where in the song you are, by the chart's section ("verse_1" reads "Verse 1")
        char sec[48];
        game_section_now(sec, sizeof(sec));
        if (sec[0] && strncasecmp(sec, "ugc", 3)) {
            for (char * c = sec; *c; c++)
                if (*c == '_')
                    *c = ' ';
            if (sec[0] >= 'a' && sec[0] <= 'z')
                sec[0] -= 32;
            font_draw_shadow(res.ui, sec, right_edge - 16, cy, 18, RGBA(220, 215, 205, 230), ALIGN_RIGHT);
            cy += 24;
        }
    } else if ((G.song_speed < 0.995f || G.song_speed > 1.005f) && !duo.on && corner) {
        char t[32];
        snprintf(t, sizeof(t), "SPEED  %d%%", (int)(G.song_speed * 100 + 0.5f));
        font_draw_shadow(res.ui, t, right_edge - 16, cy, 22, RGBA(255, 225, 150, 255), ALIGN_RIGHT);
        cy += 26;
    }
    if (!duo.on) {
        if (corner)
            draw_ghost(right_edge, &cy);
        draw_battle();
        draw_versus();
    }
    if (G.sing && !G.vocal && G.vox_graded) {
        // the singer's own tally, over the lyrics' side
        char t[48];
        snprintf(t, sizeof(t), "VOCALS %d   %d/%d", (int)G.vox_points, G.vox_good, G.vox_graded);
        gfx_rect(8, 182, font_width(res.ui, t, 20) + 16, 28, RGBA(0, 0, 0, 150));
        font_draw_shadow(res.ui, t, 16, 186, 20, RGBA(150, 210, 255, 255), ALIGN_LEFT);
    }
    if (!G.vocal) {
        if (corner)
            draw_live_stats(right_edge, (st_corner() && !st_on_rail()) || cy > 134 ? cy : 134);
        draw_timing_bar();
    }
    if (!duo.on)
        draw_fps(right_edge);           // (several: once, by draw_band_top - each player had one, the others' at 0)
    draw_touch_pads();          // last: over the HUD, so a thumb's buttons are never under it
}

// two on one device: a highway's projection made smaller and put in its player's half of the screen (its strikeline
// still at the bottom)
#define DUO_SCALE 0.76f
// several on one device, as World Tour's band has them: the highways side by side in one row along the bottom, each
// one's own meter and score round its own (two by two, the top row's highway ran into the bottom one's and the meters
// sat over the band)
static void duo_slot(int who, float * s, float * ox)
{
    int n = duo.players < 2 ? 2 : duo.players;
    if (n <= 2) {
        *s = DUO_SCALE;
        *ox = who ? 0.49f : -0.455f;                // (each one's meters stand at its left: a little to the right of the middle of its half)
    } else {
        *s = n == 3 ? 0.58f : 0.47f;
        *ox = -1 + (2 * who + 1) / (float)n + (n == 3 ? 0.045f : 0.040f);      // (a little to the right, as two are: their plates are at its left)
    }
}

static void duo_proj_to(const float * P, int who, float * out)
{
    float s, ox;
    duo_slot(who, &s, &ox);
    // smaller alike both ways, from its foot. (They were pulled a third taller, notes and all, to be longer: "arruma as highway que fica esticadaca no
    // online" - the user. Two are bigger now instead, and three or four are seen from a little higher up: setup_camera)
    const float sy = s, oy = -(1 - s);
    for (int c = 0; c < 4; c++) {
        out[c * 4 + 0] = s * P[c * 4 + 0] + ox * P[c * 4 + 3];
        out[c * 4 + 1] = sy * P[c * 4 + 1] + oy * P[c * 4 + 3];
        out[c * 4 + 2] = P[c * 4 + 2];
        out[c * 4 + 3] = P[c * 4 + 3];
    }
}

static const float * duo_proj(const float * P, int who)
{
    static float out[DUO_MAX][16];
    duo_proj_to(P, who, out[who]);
    return out[who];
}

// where a player's HUD goes with several on one device: its scale and its top left corner on the screen
static void duo_hud_xf(int who, float * s, float * x, float * y)
{
    float hs, ox;
    duo_slot(who, &hs, &ox);
    *s = hs;
    *y = SCREEN_H * (1 - *s);
    *x = SCREEN_W * (ox + 1) / 2 - SCREEN_W * *s / 2;
    if (duo.players <= 2)
        *x = who ? SCREEN_W * (1 - *s) : 0;
}

// where a player's highway ends at its far end, down the screen
static float duo_far_y(int who)
{
    float x, y, m[16];
    const float * was = proj_now;
    duo_proj_to(G.proj, who, m);        // (its own: what's being drawn may be reeling under an attack)
    proj_now = m;
    project(0, 0, Z_FAR, &x, &y);
    proj_now = was;
    return y;
}

// where a player's name goes, its top on the screen: over their highway's far end, over a singer's cluster at the bottom
static float duo_name_y(int who)
{
    float s, ox, oy;
    duo_hud_xf(who, &s, &ox, &oy);
    if (!(who == G.player_index ? G.vocal : duo_state(who)->vocal))
        return duo_far_y(who) - 24;
    return cfg.hud_style == 1 ? oy + s * st_vox_top() - 26 : oy + s * gh_vox_top() - 24;
}

// several playing on one device: what's the screen's, not one player's. The song's progress and card once; in co-op
// the band's one score, in a race who's ahead; over each one's plates who they are and what they play
// a player's score as the screen tells it: the other device's own word for theirs (its live score), the rest as here
static double player_score(int w)
{
    int r = net.on ? rem_at(w) : -1;
    return r == 0 ? (double)versus.score : r > 0 ? (double)rem[r].score : duo_state(w)->score;
}

#include "party.inc"

static void draw_band_top(void)
{
    gfx_2d();
    gfx_blend(BLEND_ALPHA);
    draw_song_top();
    char t[96];
    // (under a singer's strip)
    const float ty0 = strip_on() ? 80 : 9;
    // (the song's card is there as it starts: the score comes in as the card goes, not through it)
    const float ca = G.t >= 4.5 || strip_on() ? 1 : G.t < 3.5 ? 0 : (float)(G.t - 3.5);
    if (ca <= 0)
        ;
    else if (duel_top() > 0) {
        const float a = fmaxf(duo_state(0)->rock, 0), b = fmaxf(duo_state(1)->rock, 0);
        draw_duel(a + b > 0.001f ? a / (a + b) : 0.5f, "PLAYER 1", (long)duo_state(0)->shown_score, "PLAYER 2", (long)duo_state(1)->shown_score, "",
                  true);
    } else if (duo.mode == 2) {
        double band = 0;
        for (int w = 0; w < duo.players; w++)
            band += player_score(w);
        // (top left: the middle's the lyrics' - they ran over it)
        if (ca >= 1)
            duel_plate(14, ty0, 220, 28, "BAND", (long)band, false);
    } else {
        int lead = 0;
        for (int w = 1; w < duo.players; w++)
            if (player_score(w) > player_score(lead))
                lead = w;
        double next = -1;
        for (int w = 0; w < duo.players; w++)
            if (w != lead && player_score(w) > next)
                next = player_score(w);
        if (player_score(lead) > 0 && player_score(lead) > next) {
            long by = (long)(player_score(lead) - next);
            if (net.on && lead)
                snprintf(t, sizeof(t), "%.23s LEADS BY %ld", rem_at(lead) > 0 ? rem[rem_at(lead)].name : versus.name, by);
            else if (net.on)
                snprintf(t, sizeof(t), "YOU LEAD BY %ld", by);
            else
                snprintf(t, sizeof(t), "PLAYER %d LEADS BY %ld", lead + 1, by);
            float tw = font_width(res.ui, t, 18);
            tw = tw > 300 ? 300 : tw;
            if (ca >= 1) {
                st_flat_plate(14, ty0, tw + 24, 28);
                font_draw_fit(res.ui, t, 26, ty0 + 5, 18, 300, RGBA(255, 225, 150, 255), ALIGN_LEFT);
            }
        }
    }
    draw_fps(SCREEN_W);
    if (G.song_speed < 0.995f || G.song_speed > 1.005f) {
        snprintf(t, sizeof(t), "SPEED  %d%%", (int)(G.song_speed * 100 + 0.5f));
        font_draw_shadow(res.ui, t, SCREEN_W - 16, duo_st() ? st_corner_top() + 32 : corner_low() ? 62 : 12, 20, RGBA(255, 225, 150, 255), ALIGN_RIGHT);
    }
    // each player's name tag over their own plates: who, what part, and the bot when it's playing it
    static const uint32_t tag_col[4] = {RGBA(150, 215, 255, 255), RGBA(255, 170, 150, 255), RGBA(170, 255, 160, 255),
                                        RGBA(255, 225, 130, 255)};
    for (int w = 0; w < duo.players; w++) {
        const __typeof__(G) * st = duo_state(w);
        if (net.on)
            snprintf(t, sizeof(t), "%.23s  %s %s", !w ? "YOU" : rem_at(w) > 0 ? rem[rem_at(w)].name : versus.name,
                     st->arcade ? st->lanes == 4 ? "4-Lane" : "5-Lane" : part_name(st->part_id), diff_name(st->diff));
        else
            snprintf(t, sizeof(t), "P%d  %s %s%s", w + 1, st->arcade ? st->lanes == 4 ? "4-Lane" : "5-Lane" : part_name(st->part_id), diff_name(st->diff), st->autoplay ? "  BOT" : "");
        // over their highway, in the middle of their strip (from the plates' outer edges the middle two ran into each other, and the outer two were cut off at the
        // screen's edges)
        float ss, sx;
        duo_slot(w, &ss, &sx);
        font_draw_fit(res.ui, t, SCREEN_W * (sx + 1) / 2, duo_name_y(w), 18, SCREEN_W / (float)duo.players - 16, tag_col[w], ALIGN_CENTER);
    }
}

// World Tour's jumbotron (guitar_movies.qb's create_jumbotron): the zone's closeups, a still camera each for five
// seconds, filmed live into the venue's screen. The same cut to the band drawn again from it, the game's own state put
// back after. The Vita films it every fourth frame (its CPU poses the band: a second pose each frame cost too much)
static Tex * jumbo_tex;

static void draw_jumbotron(void)
{
    bool has = G.wt && G.venue3d && G.cine_shot >= 0 && venue3d_has_feed(G.venue3d) && !cfg.light_fx && vita_lite < 1;
#ifndef __vita__
    if (getenv("GHV_JTLOG") && ((int)(G.t * 60)) % 120 == 0)
        plat_log("jumbotron: wt %d venue %d shot %d feed %d (state %u bytes)", G.wt, G.venue3d != NULL, G.cine_shot,
                 G.venue3d ? venue3d_has_feed(G.venue3d) : 0, (unsigned)sizeof(G));
#endif
    WtView v;
#ifndef __vita__
    if (getenv("GHV_NOJTFEED"))         // tests: no live picture on the venue's screen
        has = false;
#endif
    if (!has || !wtcam_feed(G.t, &v)) {
        venue3d_feed(NULL);
        return;
    }
#ifdef __vita__
    // the screen holds each live picture for a few frames: the venue's screen is far away and the band's pose is
    // the same on all of them (the CPU posing it is what the second pass costs)
    static unsigned every;
    if (jumbo_tex && ++every % 12) {        // (5 a second: it's far away and small; every 6th was a spike a tenth of a second)
        venue3d_feed(jumbo_tex);
        return;
    }
#endif
    if (!jumbo_tex)
        jumbo_tex = gfx_target_new(512, 256);
    venue3d_feed(NULL);                 // (the screen in its own picture: its own texture, not itself)
    if (!jumbo_tex || !gfx_target_begin(jumbo_tex))
        return;
    gfx_over_hold(true);                // (the screen's picture is its own shape)
    static __typeof__(G) keep;
    memcpy(&keep, &G, sizeof(G));
    // (the main shot's camera lives outside G: kept too, or the main picture was drawn through the screen's camera,
    // turned and rolled for another member - in the browser, members upside down or lying on their side)
    CineCam keep_cam = wt_cam;
    int look = v.a.look, lock = v.a.who, who = look >= 0 ? look : lock >= 0 ? lock : 1;
    if (who < 0 || who > 3 || !G.band[who] || !G.band3d[who])
        who = member_me();
    // its lookat as the main camera's: the bone found while they're drawn, the frame after (kept for the next frame
    // of the same shot)
    static float jt_aim[3];
    static int jt_shot = -1;
    int shot = (int)(G.t > 0 ? G.t / 5 : 0);
    G.wtv = v;
    G.wtv_ok = true;
    G.wt_aimed = shot == jt_shot;
    memcpy(G.wt_aim, jt_aim, sizeof(jt_aim));
    G.cine_shot = CS_MEDIUM;
    G.cine_who = who;
    G.cine_real = -1;
    G.cine_fade = 1;
    G.fr.off = true;                    // (the screen's picture is World Tour's own: no highway in it)
    jumbo_on = true;                    // (all of it: the bolts' places and what's watched for freezing are the stage's own view's to say)
    wt_frame();
    double beat = G.t > 0 ? chart_quarters(G.chart, G.t) : G.t * 2;
    float pulse = expf(-(float)(beat - floor(beat)) * 5);
    gfx_2d();
    draw_cine_back(beat, pulse);
    band3d_reuse(true);
    draw_band(beat);
    band3d_reuse(false);
    draw_crowd3d(beat);
    jumbo_on = false;
    gfx_flush();
    if (G.wt_aimed) {
        memcpy(jt_aim, G.wt_aim, sizeof(jt_aim));
        jt_shot = shot;
    }
    memcpy(&G, &keep, sizeof(G));
    wt_cam = keep_cam;
    gfx_over_hold(false);
    gfx_target_end(jumbo_tex);
    venue3d_feed(jumbo_tex);
}

// The extras shed, a step at a time, on every device. 1: the bloom's spread, the jumbotron's live picture, half the crowd; 2: the bloom; 3: the Vita's crowd (elsewhere it
// thins out), the paper and the fire; 4: the band posed every other frame; 5: their far bodies; 6: the dark stage, the highway alone ("i want you to be SURE it will run
// 60"). It stopped at 2 everywhere but on the Vita, so an old phone or a slow laptop's browser played on at 25 with all of it. And where it's the graphics that are
// short, the stage is drawn smaller from the second step on, the highway and the HUD as sharp as ever over it
#define LITE_MAX 6
static bool lite_fill;          // (it's the graphics, not the processor, that can't keep up)

#ifndef __vita__
// Where a device settled in the last song is where the next one begins: each began with everything on, and stuttered its way down again
static int lite_frames[LITE_MAX + 1];
static int lite_kept(int set)
{
    static int kept = -1;
    char p[600];
    snprintf(p, sizeof(p), "%stmp/pace.txt", plat_data_dir());
    if (kept < 0) {
        kept = 0;
        FILE * f = getenv("GHV_FIXED") ? NULL : fopen(p, "r");
        int v = 0, g = 0;
        if (f && fscanf(f, "%d %d", &v, &g) >= 1)
            kept = v < 0 ? 0 : v > LITE_MAX - 1 ? LITE_MAX - 1 : v, lite_fill = g != 0;
        if (f)
            fclose(f);
    }
    if (set >= 0 && set != kept) {
        kept = set > LITE_MAX - 1 ? LITE_MAX - 1 : set;
        snprintf(p, sizeof(p), "%stmp", plat_data_dir());
        mkdir(p, 0777);
        snprintf(p, sizeof(p), "%stmp/pace.txt", plat_data_dir());
        FILE * f = fopen(p, "w");
        if (f)
            fprintf(f, "%d %d\n", kept, lite_fill), fclose(f);
        plat_log("perf: the next song starts at extras level %d", kept);
    }
    return kept;
}

// a song's over, or left: the level most of it was played at
static void lite_keep(void)
{
    int most = 0, all = 0;
    for (int k = 0; k <= LITE_MAX; k++) {
        all += lite_frames[k];
        if (lite_frames[k] > lite_frames[most])
            most = k;
    }
    if (all > 1200)
        lite_kept(most);
    memset(lite_frames, 0, sizeof(lite_frames));
}
#endif

static void draw_frame(void);

void game_draw(void)
{
    FT_TIMED(FT_ALL, draw_frame());
    frames_line(NULL, 0);
    // A song's first frame makes the venue's and the band's buffers and everybody's first pose: a quarter of a second on the emulated Vita, more
    // on one with a card to read, and the count-in ran meanwhile - the picture came with the first notes nearly there. It begins once the
    // picture has. (Playing to a schedule, with another device: the schedule's)
    if (lead_hold > 0 && !G.paused) {
        if (lead_hold-- == 3)
            plat_log("count-in: from the top again at %.2f, the picture's there now", audio_song_time());
        if (sync_zero <= 0 && !audio_song_lead_again(G.lead_in))
            audio_song_play(lead_from, G.lead_in);
    }
}

// The extras' level, asked every half second of frames, or as soon as five of them came late (a scene too heavy is let go in a third of a second:
// a stutter in a song is worse than a jumbotron gone dark). avg of them in us, late the ones over a quarter longer than tgt. One or two
// long ones alone, a card's read, aren't it. Back up a step after six seconds that kept to the screen's rate, and on after two more each; a
// level that had to be left again is waited for longer, and after the third time not gone back to in that song (and in the next one at the same
// venue it's tried once): it was tried over and over, a second's stutter each time
typedef struct {
    int level, good, wait;          // half seconds kept to; how many it takes
    int left[LITE_MAX + 1];         // how many times each had to be left
    bool eased;                     // just let go of something: half a second to see what it did, before more
    int was;                        // how many came late in the half second before (one every twelfth frame is five a second, two or three in each)
    int slow;                       // half seconds in a row with every frame a little long (a browser's, or a PC's with no refresh to wait for: 52 a second, none of them "late")
} Extras;

static bool extras_quick(const Extras * e, long long sum, int n, int late, long long tgt)
{
    return !e->eased && late >= 5 && sum > n * tgt * 117 / 100;
}

static void extras_judge(Extras * e, long long avg, int n, int late, long long tgt, int most)
{
    const int both = late + e->was;
    e->eased = false;
    e->was = late;
    e->slow = avg > tgt * 107 / 100 ? e->slow + 1 : 0;
    if (avg > tgt * 105 / 100 && (both >= 5 || (late >= 3 && avg > tgt * 138 / 100) || e->slow >= 2)) {
        e->good = e->was = e->slow = 0;
        if (e->level < most) {
            const int times = ++e->left[e->level];
            e->wait = times >= 3 ? 48 : times == 2 ? 24 : 12;
            e->level += n < 30 ? 1 : avg > tgt * 2 ? 3 : avg > tgt * 3 / 2 ? 2 : 1;
            e->level = e->level > most ? most : e->level;
            e->eased = true;
        }
        return;
    }
    if (avg < tgt * 102 / 100)
        e->good += avg < tgt * 93 / 100 ? 6 : 1;    // (with time to spare: sooner)
    if (e->level > 0 && e->good >= (e->wait ? e->wait : 12) && e->left[e->level - 1] < 3) {
        e->level--;
        e->good = 0;
        e->wait = e->level > 0 && e->left[e->level - 1] > 1 ? 24 : 4;
    }
}

// On a screen of 144, 165 or 240 pictures a second the stage, most of a frame's drawing, isn't always drawn again for each: its last picture is put
// behind the highway in between, and the notes, the highway and the scores have all the quick frames (the user, at 240 on a laptop that slows itself
// down as it warms: "cade meus frames"). It's in every one of them where the graphics card and the processor both have a quarter of their time to
// spare; as soon as a heavier picture would cost a frame, back to 120 a second, and where the frames asked for don't come, fewer, down to 60. (There
// was a setting for it that nobody understood: "just get rid of it and make it the best one".) Back: a stage every so many frames; 1 all of them
static bool stage_timed;                // the two are being timed
static float stage_work;                // the processor's time over a frame with the stage in it (ms)
static int stage_every(void)
{
#if defined(__vita__) || defined(__EMSCRIPTEN__)
    return 1;
#else
    static int every = 1, short_of, room;
    static double judged, not_before;
    static const Chart * song;
    const int goal = plat_frame_goal() > 0 ? plat_frame_goal() : G.fps;
    if (getenv("GHV_STAGEEVERY"))
        return atoi(getenv("GHV_STAGEEVERY"));      // tests
    const bool quick = goal >= 140 && !G.view_mode;
    stage_timed = quick || plat_render_scale() < 0.99f;     // (that: gfx_sharp_fits asks)
    if (!quick)
        return 1;
    const int least = goal / 120 > 1 ? goal / 120 : 2, most = goal / 60, was = every;
    if (song != G.chart || (every < least && every != 1))
        song = G.chart, every = least, short_of = room = 0, judged = G.fps_t, not_before = 0;
    const float have = 1000.0f / goal, stage = gfx_clock_ms(0), rest = gfx_clock_ms(1), card = stage < 0 || rest < 0 ? 1000 : stage + rest;
    const float need = card > stage_work ? card : stage_work;
    if (every == 1 && need > have * 0.93f)
        every = least, room = 0, not_before = G.fps_t + 12;
    // (once a second, on the second's frames as counted: two in a row short of what's asked for, and the stage gives up some more of its own)
    if (G.fps_t != judged) {
        judged = G.fps_t;
        const bool all = G.fps >= goal * 97 / 100;
        room = every == least && all && need < have * 0.75f && G.fps_t >= not_before ? room + 1 : 0;
        short_of = G.fps > 0 && G.fps < goal * 93 / 100 ? short_of + 1 : 0;
        if (every == 1) {
            if (G.fps > 0 && !all)
                every = least, short_of = 0, not_before = G.fps_t + 30;
        } else if (room >= 2)
            every = 1, room = 0;
        else if (short_of >= 2 && every < most && G.fps / (every + 1) >= 58)
            every++, short_of = 0;
        else if (every > least && G.fps > 0 && G.fps / every < 50)
            every--;                    // (never a slide show: under 50 it's drawn oftener again)
        static int tell = -1;
        if (tell < 0)
            tell = getenv("GHV_STAGELOG") != NULL;
        if (tell || was != every)
            plat_log("stage: %.0f s, one every %d frames of %d (%d a second): the card %.2f + %.2f ms, the processor %.2f, of %.2f", G.t, every, goal, G.fps, stage, rest, stage_work, have);
    }
    return every;
#endif
}

static Tex * last_stage;
Tex * game_last_stage(void)
{
    return last_stage;
}

static void draw_frame(void)
{
    freeze_watch_frame();
#ifndef GHV_NO_ADAPT
    {
        // Every device, not only the Vita: a phone, a slow PC or the browser at 20 fps kept every extra. Judged
        // against the frame rate chosen (the 30 fps setting is no reason to shed anything)
        const long long tgt = cfg.frame_rate == 30 ? 33333 : 16667;
        static int64_t last_us, sum_us;
        static int n, late;
        static Extras ex;
        static bool fresh;              // the song's start: already begun anew
#ifndef __vita__
        static double work;             // the processor's part of these frames
#endif
        int64_t now = plat_now_us();
        static int crawl;               // frames over 120 ms in a row
        static int64_t mem_us;          // (what a crash's log is read for: the memory as the song goes, and the time)
#ifdef __vita__
        const bool tell = true;
#else
        static int tell = -1;
        if (tell < 0)
            tell = getenv("GHV_FRAMESLOG") != NULL;
#endif
        if (tell && now - mem_us > 20000000) {
            mem_us = now;
            char ft[260];
            frames_line(ft, sizeof(ft));
#ifdef __vita__
            plat_log("memory: %.0f s, heap %d of 112 MB used, GPU %d MB free, extras level %d; %s", G.t, gfx_heap_used_mb(),
                     gfx_gpu_free_mb(), vita_lite, ft);
#else
            plat_log("memory: %.0f s, extras level %d; %s", G.t, vita_lite, ft);
#endif
        }
        if (G.t < 0.5)
        {
            // (what this venue couldn't have in the last song gets one more try, not three)
            static char was[24];
            for (int k = 0; k <= LITE_MAX && !fresh; k++)
                ex.left[k] = ex.left[k] >= 3 && !strcmp(was, G.venue_zone) ? 2 : 0;
            snprintf(was, sizeof(was), "%s", G.venue_zone);
            fresh = true;
#ifdef __vita__
            vita_lite = 0;
#else
            vita_lite = lite_kept(-1), work = 0;
#endif
            sum_us = 0, n = 0, late = 0, crawl = 0, ex.level = vita_lite, ex.good = ex.wait = ex.was = ex.slow = 0, ex.eased = false;
        }
        else if (last_us && now - last_us < 1000000 && !G.paused) {
            // Frames up to a second count (a gap over one pauses the song: main.c). They counted only under 200 ms, so
            // a song that sank into 0.2-0.9 s frames never shed anything and played on unseen until it failed (the
            // user: "the vita crashes mid song and only comes back when the song fails")
            int64_t dt = now - last_us;
            crawl = dt > 120000 ? crawl + 1 : 0;
            if (crawl == 4 && vita_lite < LITE_MAX) {
                while (plat_web_res(-1))
                    ;
                vita_lite = LITE_MAX;
                sum_us = 0;
                n = late = 0;
                ex.good = 0;
                plat_log("perf: frames crawling (%lld ms), extras down to level %d; GPU memory free %d MB", (long long)(dt / 1000),
                         vita_lite, gfx_gpu_free_mb());
            }
            sum_us += dt;
            late += dt > tgt * 5 / 4;
            fresh = false;
            int most = LITE_MAX;
#ifndef __vita__
            work += plat_frame_busy() * 1000;
            lite_frames[vita_lite]++;
#endif
            if (++n >= 30 || extras_quick(&ex, sum_us, n, late, tgt)) {
                long long avg = sum_us / n;
#ifndef __vita__
                // (which of the two is short: a browser's and a phone's graphics work on their own, and the processor waits for them only at the frame's end)
                if (avg > tgt * 105 / 100)
                    lite_fill = work / n < avg * 0.7;
                work = 0;
                if (avg < tgt * 118 / 100)
                    most = LITE_MAX - 1;                    // (50 a second with the band there, rather than 60 without)
#endif
                static int spare;           // seconds in a row with time to spare (the browser's picture back up)
                spare = avg < tgt * 80 / 100 && vita_lite == 0 ? spare + 1 : 0;
                // (the jumbotron out first, then the crowd)
                if (avg > tgt * 110 / 100 && lite_fill && plat_web_res(-1)) {
                    // the browser: fewer pixels first (its picture 1280 -> 960 wide), the look kept; the extras only
                    // once it's at the game's own size
                    sum_us = 0;
                    n = 0;
                } else if (spare >= 8 && plat_web_res(1)) {
                    spare = 0;
                } else {
                    ex.level = vita_lite;
                    extras_judge(&ex, avg, n, late, tgt, vita_lite > most ? vita_lite : most);
                    if (ex.level != vita_lite)
                        plat_log("perf: frames %lld us on average, %d late, extras %s to level %d; GPU memory free %d MB", avg, late,
                                 ex.level > vita_lite ? "down" : "back up", ex.level, gfx_gpu_free_mb());
                    vita_lite = ex.level;
                }
                sum_us = 0;
                n = late = 0;
            }
        }
        last_us = now;
#ifndef __vita__
        if (getenv("GHV_LITE"))         // tests: held at a step ("3"; "3f": it's the graphics that are short)
            vita_lite = atoi(getenv("GHV_LITE")), lite_fill = strchr(getenv("GHV_LITE"), 'f') != NULL;
#endif
#if !defined(__vita__) && !defined(GHV_ES) && !defined(__EMSCRIPTEN__)
        plat_render_auto(!lite_fill || vita_lite < 3 ? 100 : vita_lite == 3 ? 75 : 50);
#endif
        band3d_quality(vita_lite >= 4 ? 2 : 1, vita_lite >= 5);
        cards_lite(vita_lite);
        band3d_soft(vita_lite < 1);
    }
#endif
#ifndef __vita__
    if (getenv("GHV_SPFX"))
        G.sp_active = true;             // to look at Star Power without playing up to it
    if (getenv("GHV_LEAP") && G.t > 2 && G.leap_t < -99)
        G.leap_t = G.t;                 // to look at the band's leap (a chorus slamming in) without playing up to it
#endif
    if (G.camera != cfg.camera || G.camera_tall != (plat_below() > 0) || G.camera_many != (duo.on && duo.players > 2))
        setup_camera();         // changed from the pause menu, or the phone turned
    // the frame rate (the frames drawn), and how many updates this frame covers: what moves by the frame moves this much
    double now = plat_now_us() / 1e6;
    if (now - G.fps_last > 0.5)         // (the song's loading, a pause: counted in, a song came up saying "1 fps")
        G.fps_frames = 0, G.fps_t = now;
    else
        G.fps_frames++;
    G.fps_last = now;
    if (now - G.fps_t >= 1) {
        G.fps = (int)(G.fps_frames / (now - G.fps_t) + 0.5);
        G.fps_frames = 0;
        G.fps_t = now;
    }
    z_far = cfg.hw_length == 0 ? 8.5f : cfg.hw_length == 2 ? 14.5f : 11.0f;
    G.fstep = real_step(&G.fstep_t);
    static bool had_stage;
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    if (had_stage)
        stage_work += (plat_frame_busy() - stage_work) * (stage_work > 0 ? 0.12f : 1);
#endif
    const int every = stage_every();
    static int since_stage;
    static double stage_step_t;
    bool stage_now = every <= 1 || ++since_stage >= every || G.paused;
    const float step_now = G.fstep;
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    static GfxSharp sharpness;
    const bool sharp = gfx_sharp_fits(&sharpness, 1000.0f / (plat_frame_goal() > 0 ? plat_frame_goal() : G.fps > 60 ? G.fps : 60), gfx_clock_ms(0));
#else
    const bool sharp = false;
#endif
    if (stage_timed)
        gfx_clock(stage_now ? 0 : 1);
    if (stage_now) {
        const float st = real_step(&stage_step_t);
        G.fstep = every > 1 ? st : step_now;        // (what's on it moves by its own frames)
        FT_TIMED(FT_SCREEN, draw_jumbotron());
    }
    gfx_begin(0, 0, 0);
    // (on a 16:10 or 4:3 screen the stage goes on where the black strips were; at the sides of a wider one too, where it's a
    // venue seen through a camera: a flat backdrop's picture would be pulled a quarter wider)
    // (the dark stage and the cover have no camera to fit: they fill any of them)
    gfx_over(true, G.unstaged ? cfg.backdrop != 0 : (G.venue3d && G.cine_shot >= 0) || pic_wide());
    gfx_2d();
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    // (a venue in 3D through a lens: gfx.c. Not a backdrop's picture, and not where a slow PC would have to lay one more picture for it)
    gfx_lens(G.venue3d && !G.unstaged && (sharp || vita_lite < 2));
#endif
    if (!stage_now && !(sharp && gfx_sharp(true)) && !gfx_show_kept())
        stage_now = true;               // (the window's another size, the first of them: whole)
    had_stage = stage_now;
    bool kept = false;
    if (stage_now) {
        if (stage_timed)
            gfx_clock(0);
#if defined(GHV_ES) || defined(__EMSCRIPTEN__)
        // (as many lines as the Vita has, or fewer, whatever the screen: a phone's 1080 are four times the filling)
        static const short lines[LITE_MAX + 1] = {0, 0, 640, 480, 432, 400, 0};
        const bool small = lite_fill && lines[vita_lite] && gfx_small(lines[vita_lite]);
        draw_stage();
        if (small)
            gfx_small_done();
#else
        draw_stage();
#endif
        since_stage = 0;
        kept = every > 1 && gfx_keep();
        if (every > 1 && !kept)
            since_stage = every;
        gfx_2d();
    }
    if (stage_timed)
        gfx_clock(1);
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
    if (stage_now && !(sharp && gfx_sharp(kept)))       // (sharp: the highway and all over it at the screen's own size)
        gfx_through_lens(kept);
#endif
    if ((G.done || G.failed) && stage_now && !G.snapped && G.venue3d && !G.unstaged && plat_below() <= 0) {
        // the last chord's stage, for the results to stand on and the menus after them
        G.snapped = true;
        Tex * t = gfx_picture();
        if (t)
            tex_free(last_stage), last_stage = t;
        gfx_2d();
    }
    G.fstep = step_now;
    if (cfg.venue_light < 10)
        fill_all(RGBA(0, 0, 0, (10 - cfg.venue_light) * 24));
    {
        // the chorus comes in: three white strobes over the stage (behind the highway, so the notes stay clear)
        double since = G.t - G.strobe_t;
        // (one swell of light, up in a thirtieth and gone in a third of a second: three white pictures in a third of a second were a blink, not a stage's light)
        if (since >= 0 && since < 0.6 && cfg.flashes < 2)
            stage_flash(1, 0.96f, 0.88f, (cfg.flashes ? 0.12f : 0.26f) * fminf(1, (float)since / 0.035f) * expf(-(float)since / 0.13f));
        // the chart's strobes: on the quarters, or the sixteenths; gentler with Flashes reduced, none with them off
        int m = G.show_mode;
        if ((m == CUE_STROBE_SLOW || m == CUE_STROBE_FAST || m == CUE_BRE) && cfg.flashes < 2 &&
            G.t > 0 && !G.sp_active) {
            // (on the quarters whichever it is, and dying away: on the sixteenths the whole picture went white eight times a second)
            const double q = chart_quarters(G.chart, G.t);
            const float in = (float)((q - floor(q)) * stage_beat);
            stage_flash(1, 0.99f, 0.96f, (cfg.flashes ? 0.12f : 0.28f) * fminf(1, in / 0.03f) * expf(-in / 0.10f));
        }
        double fl = G.t - G.flare_t;
        if (fl >= 0 && fl < G.flare_len * 3 && cfg.flashes < 2) {
            // (a long one - the last chord's, a slow cue's - bursts as bright and clears at once to a faint glow: fading
            // evenly it hung over the stage as milk for two seconds, across the finale's own fire)
            double k = exp(-fl / G.flare_len);
            if (G.flare_len > 0.5)
                k = 0.82 * exp(-fl / 0.13) + 0.18 * k;
            stage_flash(1, 0.95f, 0.85f, (float)((cfg.flashes ? 0.25f : 0.8f) * k));
        }
    }
    if (G.rock < 0.2f && !G.failed && !G.autoplay && G.t > 0 && cfg.flashes < 2 && !G.view_mode) {
        // about to fail: the edges of the picture pulse red, faster the closer it gets
        float danger = (0.2f - G.rock) / 0.2f, beat = 0.5f + 0.5f * sinf((float)G.t * (6 + 6 * danger));
        int a = (int)((40 + 90 * danger) * beat);
        gfx_tex(NULL);
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const float x0 = -gfx_over_x(), w = SCREEN_W - x0, t = -gfx_over_y(), h = SCREEN_H - t, in = 140;
        uint32_t e = RGBA(200, 20, 10, a), n = RGBA(200, 20, 10, 0);
        const float l[4][3] = {{x0, t, 0}, {x0 + in, t, 0}, {x0 + in, h, 0}, {x0, h, 0}};
        const uint32_t lc[4] = {e, n, n, e};
        gfx_quad(l, uv, lc);
        const float r[4][3] = {{w - in, t, 0}, {w, t, 0}, {w, h, 0}, {w - in, h, 0}};
        const uint32_t rc[4] = {n, e, e, n};
        gfx_quad(r, uv, rc);
    }
    if (G.sp_flash > 0.02f && cfg.flashes < 2)
        sp_flash_draw(G.sp_flash, cfg.flashes ? 0.36f : 1);
    // every local player gets their own smaller highway and score
    for (int who = 0; who < (duo.on ? duo.players : 1); who++) {
        if (who)
            duo_swap(who);
        if (G.camera != cfg.camera || G.camera_tall != (plat_below() > 0) || G.camera_many != (duo.on && duo.players > 2))
            setup_camera();             // (each one's own)
        if (!G.vocal && !G.view_mode) {
            static float shook[16];
            proj_now = battle_proj(shook) ? shook : G.proj;
            if (duo.on)
                proj_now = duo_proj(proj_now, who);
            gfx_3d(proj_now, G.view);
            gf_flags();
            // the lamps on the rail beside the board, before the board and the rope are drawn: the highway's edge
            // covers them, then the rope lies over them ("the rope ... on top of the lamps and the lamps under";
            // "on top of the highway, camera-wise and layer-wise" - the user)
            // (Stage Tour's: its dial, several players' too)
            draw_highway();
            if (G.roll_count || G.gap_count)
                draw_zones();
            draw_held_lanes();
            draw_sustains();
            draw_cups(false);
            draw_gems();
            draw_cups(true);
            draw_flames();
            if (G.out && !G.failed) {
                // out of a co-op: the board dark red over everything on it, till they're saved
                uint32_t c0 = RGBA(40, 0, 0, 170), c1 = RGBA(40, 0, 0, 110);
                flat(-HALF_W - 0.1f, HALF_W + 0.1f, Z_NEAR, Z_FAR, 0.3f, NULL, 0, 1, c0, c1);
            }
        }
        if (!G.view_mode) {
            if (duo.on) {
                if (G.vocal)        // (a singer has no highway: their strip's, all the same)
                    proj_now = duo_proj(G.proj, who);
                duo_hud_xf(who, &hud_s, &hud_ox, &hud_oy);
                gfx_2d_xform(hud_s, hud_ox, hud_oy);
                gfx_2d();
            }
            draw_hud();
            if (duo.on) {
                hud_s = 1;
                hud_ox = hud_oy = 0;
                gfx_2d_xform(1, 0, 0);
                gfx_2d();
                if (duo_battle_on())
                    draw_battle_me();
            }
        }
        if (who)
            duo_swap(who);
    }
    if (duo.on && !G.view_mode)
        draw_band_top();
    if (G.fail_frames) {
        float f = (float)G.fail_frames / FAIL_FRAMES;
        gfx_2d();
        fill_all(RGBA(120, 10, 10, (int)(f * 170)));
        font_draw_shadow(res.title, "SONG FAILED", SCREEN_W / 2, 210, 72, with_alpha(RGBA(255, 90, 70, 255), f > 0.3f ? 1 : f / 0.3f),
                         ALIGN_CENTER);
    }
    if (strip_on() && !G.view_mode && plat_below() > 0) {
        if (!G.vocal) {
            gfx_rect_grad(PORTRAIT_CROP, PORTRAIT_BAR, SCREEN_W - 2 * PORTRAIT_CROP, 58, RGBA(6, 16, 24, 200), RGBA(4, 10, 16, 180));
            gfx_rect(PORTRAIT_CROP, PORTRAIT_BAR + 57, SCREEN_W - 2 * PORTRAIT_CROP, 1.5f, RGBA(70, 200, 210, 170));
            vox_lane(G.t + cfg.video_ms / 1000.0, PORTRAIT_CROP, SCREEN_W - PORTRAIT_CROP, PORTRAIT_BAR + 1, 56);
            vox_big_lyrics(G.t, SCREEN_W / 2, SCREEN_W - 2 * PORTRAIT_CROP - 20, PORTRAIT_BAR + 62, PORTRAIT_BAR + 108);
        }
    } else if (strip_on() && !G.view_mode)
        vox_draw(G.t + cfg.video_ms / 1000.0);
    else if ((!cfg.no_lyrics || G.sing) && G.view_mode < 2) {
        vox_lyrics_down(duel_top());
        vox_lyrics(G.t);
    }
#ifndef __vita__
    if (getenv("GHV_JTSHOW") && jumbo_tex) {
        const Sprite js = sprite_whole(jumbo_tex);    // tests: the jumbotron's picture in the corner
        gfx_2d();
        gfx_sprite_uv(&js, 0, 0, 480, 272, 0, 1, 1, 0, WHITE);
    }
#endif
    gfx_end();
    if (stage_timed)
        gfx_clock(-1);
}
