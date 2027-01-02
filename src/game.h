// Playing a song: judging the buttons against the chart, GH scoring, Star Power, the rock meter, and drawing the
// highway and the HUD
#pragma once
#include "gfx.h"
#include <stdbool.h>
#include "songs.h"
#include "plat.h"

#define RESULT_STRIP 64

typedef struct {
    int part, diff;
    int score, stars;
    int notes_hit, notes_total, best_streak, overhits;
    int sp_hit, sp_total;
    bool failed, fc;
    bool timed;                 // enough hits to tell: on average off_ms late (early if negative), spread_ms either way
    int off_ms, spread_ms;
    int early, on_time, late;   // hits more than 30 ms early, within 30 ms, more than 30 ms late
    uint8_t strip[RESULT_STRIP];    // start to end, the percent hit in each slice (255: nothing played there)
    char worst[44];                 // the named section that went worst, and how it went
    int worst_pct;
    int played_s;               // how long the song ran
    int misses;
    float worth;                // the score against the chart's own (five stars are 0.78 of it, the gold one 1.15)
    const char * weak_pad;      // drums: the pad hit least, NULL if none
    int weak_pct;
    int vox_points;             // singing along: the voice's share of the score
    int vox_good, vox_graded;   // phrases sung strong (80%+) of those graded, 0 when not singing along
    int battle;                 // 0 not a battle, 1 won, 2 lost
    int rival_score;
    int attacks_thrown, attacks_taken, rival_pct, rival_level;
    char rival_name[24];
    int versus;                 // with another device: 0 no, 1 won, 2 lost, 3 level, 4 co-op (a band)
    bool knockout;              // a battle decided by one going out of the song (not by the scores)
    int perfects, greats, goods;    // the hits by timing: within 25 ms, 50 ms, the rest of the window
    int accuracy_x10;               // Perfect 100%, Great 70%, Good 40%, a miss 0, over every note: in tenths of a percent
    char rank[3];                   // S+ S A B C D, F when failed
    // several players: the way they played against each other (PM_*), and who came where, the winner first (places_n 0: alone)
    int party, places_n;
    struct {
        char name[24];
        bool me;                    // this device's first player
        int player, place;          // whose it is (0 the first), 1 for the winner (level ones share it)
        long score;
        int part, diff, pct, streak;
        int lanes;                  // (Arcade: 4 or 5; 0 not)
    } places[4];
    int just_out;                   // of the notes missed, those whose own fret came within Guitar Hero 3's window and outside this (smaller) one
} Result;

// the ways of playing with others, online and on one device
enum { PM_VERSUS, PM_BATTLE, PM_COOP, PM_ARCADE, PM_TOUR, PM_COUNT, PM_LOCAL = PM_ARCADE };     // (PM_LOCAL: how many there are on one device: Arcade also works with local players)
const char * party_name(int mode);
const char * party_how(int mode);       // its rules, a line or two
void game_places(Result * r);           // who came where, into the result (it can be asked again as the last scores come in)

enum { GAME_PLAYING, GAME_DONE, GAME_FAILED, GAME_PAUSE };

bool game_start(Song * song, int part, int diff);
void game_rocker_ahead(int r, const char * who);    // a rocker the menus will show next: what their model reads begun (NULL: no longer)
void game_band_fresh(void);              // a song's first picture: the band as if just loaded
void game_ready(const Song * song);     // getting ready for it: what its stage reads begun (NULL: no longer)
void game_release_stage(void);           // the last song's venue and band let go (the menus' 3D needs the room)
extern void (*game_before_load)(void);         // called first by game_start (main.c lets the menus' stage go)
bool game_vocal_part(void);                     // the part being played is the vocals
// the Tour's pedals and bosses on the next songs (NULL: none). score_k etc. multiply; mult_bonus raises the multiplier's top
typedef struct {
    float score_k, rock_gain_k, rock_loss_k, sp_gain_k, window_k;
    int mult_bonus;
    bool overhit_safe;
    float sp_start;             // Star Power the song starts with (0..1)
    float sus_k;                // sustains' score
    float speed_k;              // the highway's speed (Hyperspeed: past the setting's own top)
    // what a pedal does of its own (0, false: it's not on the board)
    float sp_drain;             // how fast Star Power runs out (1)
    float sp_more;              // Overdrive: Star Power's multiplier over the usual two
    float wah;                  // held notes pay so many times as much whammied, half left alone
    float echo;                 // Delay: this much of a hit's points again, half a beat on
    float chord, lone;          // Chorus: chords pay so much more, single notes so much less
    float octave;               // so much more from the fiftieth note in a row on
    float feedback;             // so much more for each Perfect in a row, up to fifty
    float finale;               // Booster: the song's last quarter pays so much more, its first half as much
    float phrase_pay;           // Talk Box: a finished Star Power phrase's points, times the multiplier
    int loop;                   // Looper: every 25 in a row this many of the last notes pay again
    bool soft_miss, ring_on;    // Reverb: a miss takes the multiplier down a step; Sustainer: held notes go on when let go of
} GameMods;
// the Tour's pedals by number (rogue.inc's table; the song lights each as it does something)
enum { PD_OVERDRIVE, PD_COMPRESSOR, PD_FUZZ, PD_WAH, PD_DELAY, PD_CHORUS, PD_TUNER, PD_GATE, PD_PHASER, PD_OCTAVE, PD_REVERB, PD_MUFF, PD_TALKBOX,
       PD_LOOPER, PD_METRONOME, PD_SUSTAINER, PD_BOOSTER, PD_FEEDBACK, PD_COUNT };
void game_net_mods(int r, const GameMods * m);  // another device's player's (after game_net_join)
void game_set_mods(const GameMods * m);
void game_crowd_refill(void);                   // the crowd meter back at full (a Tour run's Second Wind)
// a Tour run's Crowd Goals on the next song (n 0: none): kind 0 streak, 1 notes, 2 phrases, 3 Star Power notes,
// 4 score without Star Power, 5 misses at most; share of the song's notes / phrases / base score (misses: the count)
void game_set_goals(int n, const int * kind, const float * share, const char * card, const char * where);
// the Tour's icons (tools/mkicons.py: the 18 pedals, then Encore Shield, Reroll, Hype, Second Wind): one drawn white
void run_icon(int idx, float x, float y, float size, uint32_t color);
// a Tour song's pedals across the HUD's top and its consumables down its left (-1 ends a list; NULL: none)
void game_set_run_items(const int * pedals, int np, const int * cons, const int * cons_n, int nc);
int game_goals_met(void);                       // which were met, a bit each
const char * game_goal_text(int k, char * t, int size);
bool game_arcade(void);                         // this song is played as Arcade (the whole band's chart)
void game_arcade_together(bool on);             // the next song: Arcade for every device's player, their "part" 0 four lanes, 1 five
bool game_arcade_solo(void);                    // ... and it is a one-instrument Solo Mix chart
void game_set_arcade(int lanes);                // songs started from now on: 0 as charted, 1 Arcade 4-Lane, 2 5-Lane
int game_player_lanes(int who);                 // what a player here has to press: 4 or 5 lanes, 10 more on drums
int game_arcade_lanes(void);                    // the song playing: 0 not Arcade, else its lanes (4 or 5)
bool game_touch_button_at(float x, float y);    // a song's own touch button (pause, Star Power) is there
int game_learn_timing(void);                     // after a run that counts: how many milliseconds the judging has moved toward where this player presses (0: it stays)
int game_audio_offset_ms(void);                 // the audio offset as the clock uses it (with the hardware's latency)
int game_picture_lead_ms(void);                  // how far ahead of the song the highway's drawn: the player's video offset, or with none set what's known of the screen's own
double game_time(void);                         // where the song is, seconds
// against another device (main.c, mp.h): the next game_start shows them across the top (NULL: nobody); their latest
void game_versus(const char * name);
void game_versus_update(int score, int streak, float rock, int pct, bool done);
void game_versus_mode(int mode);        // 0 versus (a race of scores), 1 battle (Star Power phrases are attacks), 2 co-op
void game_versus_test(int mode);         // tests (not the Vita): a made-up one
void game_versus_failed(bool failed);   // the other one's out of the song
int game_battle_fired(void);            // an attack thrown at the other device's player, to send (-1 none)
void game_battle_attack(int a);         // an attack from them: it lands here a second after its warning
bool game_failed_now(void);
bool game_out_now(void);
// played together with another device: their highway beside this one's (after game_start; not in a battle, not
// singing). Their frames come in (game_net_frame_in), this one's go out (game_net_frame_out), as replay.h's RFrame
#include "replay.h"
bool game_net_highway(int part, int diff, int mode);
bool game_net_on(void);
void game_net_frame_in(const RFrame * f);
void game_net_fast(bool on);
int game_net_join(int r, const char * name, int part, int diff, int mode);   // another device's player r (0 the first): their highway's slot (0 none)
void game_net_state(int r, long score, int streak, float rock, int pct, bool done, bool failed, bool out);
void game_net_frame_in_from(int r, const RFrame * f);               // theirs come every frame (a build with mp_fast): less margin kept
bool game_net_frame_out(RFrame * f);                // co-op: out, waiting for another's Star Power
void game_versus_out(bool out);         // co-op with another device: the other one's out
// playing together: song time 0 at this moment (this device's clock, plat_now_us's seconds): the song's put there now,
// and kept there (a device that loaded slower, or stalled, catches up). 0: off
void game_sync(double zero);
void game_sync_shift(double by);        // that moment, moved a little (the other device's clock is known better as they play)
// Two playing on this device, a controller each: after game_start (the first player's), the second's part and
// difficulty; mode 0 versus (a race of scores), 2 co-op (a band: one Rock meter, one Star Power bar). false: it can't
// (vocals are the first player's: the mic's one). Their highway's beside the first's; game_duo_pad each frame
bool game_duo_start(int part, int diff, int mode);
void game_duo_stop(void);
bool game_duo_on(void);
void game_duo_pad(const Pad * pad);
bool game_duo_add(int part, int diff);          // a third or fourth local player
void game_duo_set_pad(int who, const Pad * pad); // who: 1..3 for players 2..4
Result game_duo_result(void);
long game_band_score(void);             // co-op: every player's own score added up (a singer's too)
void game_duo_autoplay(bool on);        // the bot plays the second player's part (or not)
// co-op's one Star Power between two devices: what the other gained (kind 0, a bar's share) or turned on (kind 1), and
// what this one did, to send
void game_coop_sp_in(int kind, float amount);
bool game_coop_sp_out(int * kind, float * amount);
// how it's going now: for the other device
void game_live(int * score, int * streak, int * mult, float * rock, int * pct, bool * sp);
// the venue the next songs play in (the tour's), NULL to leave it to the options
void game_force_venue(const char * zone);
// the frets are played on the screen: five wide pads along its bottom, drawn and taken as lanes (main.c sets it once
// the screen's been touched, or always on a phone)
extern bool game_touch_pads;
extern bool game_pc_keys;        // a PC's keyboard: keys are named, not the Vita's buttons
float ui_keycap(const char * label, float x, float y, float h, float alpha);
uint32_t game_try_frets(const Pad * pad);           // the frets held on whatever's played, as a song reads them (the first setup's try of them); plat_song_keys on
void game_fret_hint(int lane, float x, float y, float size);        // and what plays that one: its key's or its button's picture, its top at y
// the next game_start is practice: from..to seconds over and over at speed (0.5..1), and nothing counts
void game_practice(double from, double to, float speed);
float game_song_speed(void);    // the music's speed this run: 1 normal
// the next game_start is a battle against a computer rival: Star Power phrases earn attacks to throw at them.
// level: the rival's, 0 easy .. 3 brutal, or -1 for the Options' choice
void game_battle(int level);
// after game_practice: each run through with 90% of the notes speeds the next up by step_pct, up to target_pct
void game_practice_ramp(int step_pct, int target_pct);
// while practising: the speed now, runs through so far, the best run's % of notes
bool game_practice_info(int * speed_pct, int * runs, int * best_pct);
// one frame; pressed = buttons that went down this frame
int game_update(const Pad * pad, uint32_t pressed);
void game_draw(void);
void game_draw_live(void);
void game_draw_title_band(void);
void game_pause(bool pause);
void game_log_whammy(void);
// how far through the song, and the percent hit so far (-1: nothing yet), for the pause screen
void game_status(int * song_pct, int * notes_pct);
// the chart's name for the section the song is in now, "" when it names none
void game_section_now(char * out, int size);
// the part and difficulty being played
void game_playing(int * part, int * diff);
// 0 no battle, 1 won, 2 lost, 3 still on
int game_battle_state(void);
void game_restart(void);
void game_stop(void);
bool game_after(bool lost);             // the song's over: whether its stage goes on behind the results (game_after_draw, in place of a menu's ground, till game_stop)
bool game_after_on(void);
bool game_after_soon(void);            // it's over, and there's that to come
void game_after_draw(void);
Result game_result(void);
// test builds: the bot plays every note on time
void game_set_autoplay(bool on);
Tex * game_last_stage(void);                // the stage as the last song ended on it, small and out of focus (NULL: none yet, or the Vita)
bool game_start_replay(Song * song);            // the loaded replay (replay_load) from the top
bool game_replay_song_vocals(int level);        // 2 full, 1 low, 0 off; false: not a track of its own
float game_my_voice_volume(void);        // cfg.voice_level as a volume
void game_replay_my_voice(float volume);
void game_replay_voice_style(int style, float volume);   // mixed again (a moment) in voicefx's style
void game_set_view(int view);                   // 0 all, 1 stage + lyrics, 2 stage only
