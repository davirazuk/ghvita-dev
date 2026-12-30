// Playing together and sharing songs between two devices (over p2p.h): the lobby (the song the host picks, each one's
// part and difficulty, ready), the start at the same moment on both, each one's score live to the other, and songs
// copied from one to the other (the one a guest is missing, or any picked from the other's list).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "songs.h"
#include "replay.h"
#include "p2p.h"

#define MP_PLAYERS 4            // players together at most (a host and three guests)

typedef struct {
    int score, streak, mult, pct;       // pct: of the notes so far
    float rock;                         // 0..1
    bool sp, done, failed;
    bool out;                           // co-op: out, waiting for Star Power to save them
    double at;                          // when it came (seconds, plat_now_us's)
} MpState;

typedef struct {
    char key[96];                       // the song's folder's own name on the device that has it
    char name[96], artist[96], charter[96];
    int size_kb;
    bool have;                          // this device has the same song, artist and charter
} MpSong;

void mp_poll(void);                     // every frame, whatever screen: the network, what came in, songs going out
bool mp_active(void);                   // connected to another device
// the lobby
void mp_choose(Song * s);               // the host's pick (sent over)
const char * mp_song_name(void);        // what's been picked ("" none yet)
const char * mp_song_artist(void);
Song * mp_song(void);                   // this device's copy of it, NULL while it hasn't one
void mp_pick(int part, int diff);       // this one's part and difficulty
void mp_their_pick(int * part, int * diff);
void mp_ready(bool on);
void mp_load_took(double s);            // how long this device took to load the last song (the next start waits for it)
#ifdef __vita__
#define PLAT_LOAD_GUESS 4.0             // (before a song's been loaded here: a Vita's slow)
#else
#define PLAT_LOAD_GUESS 1.5
#endif
// how the two play: 0 versus (a race of scores), 1 battle (Star Power phrases thrown as attacks), 2 co-op (a band, one
// score; out of the meter plays on while the other has some). The host chooses
void mp_set_mode(int mode);
int mp_mode(void);
bool mp_mode_can(int mode);             // every device here has it (Arcade: build caps 5, Tour 6)
// a Tour together: the show it's at (1.., one past the last: over; 0 none) and everyone's points so far. The host's to say
// Byte fields only. The host publishes the current show before the lobby pick.
typedef struct {
    uint8_t cycle, size, arcade, ndebuff, debuff[3], goal[3], share_lo[3], share_hi[3];
    uint8_t pedal[4], level[4], hype;
} MpTourPlan;
extern MpTourPlan mp_plan;
void mp_tour_set(int show, const int32_t tot[MP_PLAYERS]);
int mp_tour(int32_t tot[MP_PLAYERS]);
// each one's pedal for the show (-1 none), told to everybody; can: whether everybody here can play with them (caps 7)
void mp_pedal(int pd);
int mp_player_pedal(int p);
bool mp_pedals_can(void);
void mp_send_attack(int a);
int mp_attack_in(void);                 // an attack from them (-1 none)
bool mp_am_ready(void);
bool mp_they_ready(void);
bool mp_they_have(void);
// > 0: seconds (this device's plat_now_us clock) when the song starts on both; 0 none set
double mp_start_at(void);
void mp_started(void);                  // the song's begun here (the start time is used up)
bool mp_handshake(void);                // every device here waits for the others to load (all of them build 1080 or later)
void mp_loaded(void);                   // this one has the song loaded: tell the host
double mp_clock_off(void);              // how far the host's clock is ahead of this one's, as known now (0 on the host)
double mp_go_at(void);                  // the host's GO (0: not yet) - the song's run-up starts then, on every device
bool mp_waiting(void);                  // loaded, waiting for the others
void mp_send_chat(const char * text);   // lobby text (UTF-8, fixed 95-byte packet)
#define MP_CHAT_LINES 8
int mp_chat_count(void);                // lines said since the connection opened
const char * mp_chat_line(int back);    // one of the last of them, "Name: words" (0 the newest; "" none)
// the song's own time on both is one schedule: song time 0 this long after the start moment (both load first)
#define MP_LEAD 3.0
// a pause on either pauses both; a resume on either resumes both at one moment (this device's clock), from one place
void mp_send_pause(double song_t);
void mp_send_resume(double song_t, double at);
bool mp_pause_in(double * song_t);
bool mp_resume_in(double * song_t, double * at);
// co-op's Star Power, one between them: 0 a phrase's worth gained (amount), 1 turned on
void mp_send_sp(int kind, float amount);
bool mp_sp_in(int * kind, float * amount);
// each frame of this one's playing, for this one's highway on the other device; and theirs as they come (in order,
// none lost: a few at a time, every 50 ms)
void mp_send_frame(const RFrame * f);
bool mp_fast(void);
void mp_frames_quick(void);             // the newest frames out now (the quick way), not at the next poll                     // the other build takes frames the quick way too (MT_CAPS)
bool mp_frame_in(RFrame * f);
// the song
void mp_send_state(const MpState * s);
const MpState * mp_their_state(void);   // NULL nothing heard this song
void mp_song_over(void);                // back to the lobby: the next pick
// sharing songs
void mp_ask_list(void);
int mp_list(MpSong * out, int max);     // the other one's songs as far as they've come
bool mp_list_done(void);
void mp_get(const char * key);          // a song of theirs, copied here (queued)
// what's being copied, either way: in: the song coming here, out: the one going there; % of its bytes
bool mp_transfer(char * in, int in_size, int * in_pct, char * out, int out_size, int * out_pct, int * queued);
int mp_got(void);                       // songs that have come in since the connection opened
// more than two players (up to MP_PLAYERS: 0 the host, then its guests in the order they came). Two players (or an
// older build on the other side): the host 0 and the guest 1, as the calls above have them
int mp_players(void);                   // 1 alone, 2 the two of you, up to 4
int mp_me(void);                        // this device's player
bool mp_player_on(int p);               // still here (a guest can leave: their place stays empty)
const char * mp_player_name(int p);
void mp_player_pick(int p, int * part, int * diff);
bool mp_player_ready(int p);
const MpState * mp_player_state(int p); // NULL: nothing heard this song (and this device's own)
bool mp_player_frame_in(int p, RFrame * f);
