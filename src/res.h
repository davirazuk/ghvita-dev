// The app's own art and sounds (assets/), loaded once
#pragma once
#include "band3d.h"

enum { VENUE_SHOTS = 4 };   // a venue's camera shots: the wide one and three more
#include <stdbool.h>
#include "gfx.h"
#include "font.h"
#include "audio.h"

typedef struct Atlas Atlas;
Atlas * atlas_load(const char * png, const char * txt, int flags);
// a missing sprite comes back as a plain white one (and is logged)
const Sprite * atlas_get(Atlas * a, const char * name);
void res_crisp(bool now);      // the notes and cups made sharp for a big screen: put in once they're ready (a frame in the menus, or a song's start; now: waited for)
const Sprite * atlas_find(Atlas * a, const char * name);      // (NULL: not in it)

enum {
    SND_MISS, SND_OVERSTRUM1, SND_OVERSTRUM2, SND_OVERSTRUM3, SND_OVERSTRUM4, SND_SP_AWARD, SND_SP_DEPLOY,
    SND_SP_READY, SND_SP_RELEASE, SND_STAR, SND_STAR_GOLD, SND_SP_CROWD, SND_CROWD_GOOD, SND_CROWD_NEUTRAL,
    SND_CROWD_BAD, SND_CHEER1, SND_CHEER2, SND_CHEER3, SND_BOO1, SND_BOO2, SND_BOO3, SND_APPLAUSE, SND_UI_MOVE,
    SND_UI_SELECT, SND_UI_BACK,
    // the kit: three takes of what's hit most, two of the rest, one after another here
    SND_DRUM_KICK, SND_DRUM_SNARE = SND_DRUM_KICK + 3, SND_DRUM_HAT = SND_DRUM_SNARE + 3,
    SND_DRUM_TOM_HI = SND_DRUM_HAT + 3, SND_DRUM_TOM_MID = SND_DRUM_TOM_HI + 2, SND_DRUM_TOM_LO = SND_DRUM_TOM_MID + 2,
    SND_DRUM_RIDE = SND_DRUM_TOM_LO + 2, SND_DRUM_CRASH = SND_DRUM_RIDE + 2, SND_COUNT = SND_DRUM_CRASH + 2
};

// the band on offer: World Tour's rockers in every role they may play (82 pairs) and the game's own
enum { BAND_MAX = 128, BAND_NAME = 24 };

typedef struct {
    Atlas * game;
    Atlas * hud;
    Atlas * stage;                      // what the venue adds to its picture (tools/mkstage.py)
    Atlas * fx, * fx_sp;                // a hit's fire and light on the highway (tools/hwfx.py), and the fire of Star Power: the same burning blue
    Font * ui;
    Font * display;                     // Stage Tour's style's condensed capitals (font_display: Bebas Neue, OFL)
    Font * title;
    Font * fire;                        // World Tour's chosen-item face (its fire), NULL without the player's disc
    Tex * bg_title, * bg_menu, * bg_results, * bg_stage, * logo, * hands;
    Tex * crowd[6];                     // GHWT's crowd from behind, a row per mood (tools/crowd.py)
    Sound * snd[SND_COUNT];
    int highway_count;
    char highway_names[48][32];
    // the GHWT venues (assets/venues: <zone>.jpg, <zone>_glow.jpg and venues.txt, made by tools/venues.py)
    int venue_count;
    char venue_zones[48][16];
    char venue_titles[48][32];
    float venue_marks[48][4][3];        // drummer, vocalist, guitarist, bassist: x, y of the feet, pixels per metre
    // the camera's other shots (<zone>_s1.jpg ..): how many each venue has, and where the band's marks land in them
    int venue_shots[48];
    float venue_shot_marks[48][VENUE_SHOTS - 1][4][3];
    // the band's sprite sheets (assets/band, made by tools/band.py)
    int band_count;
    char band_names[BAND_MAX][BAND_NAME];
    float band_rise[BAND_MAX][16];            // a sheet's Star Power jump: height off the floor per frame (band/rise.txt)
    bool band_has_rise[BAND_MAX];
    char drawn_names[24][BAND_NAME];          // the drawn band's (assets/band), whoever's on offer in 3D
    int drawn_count;
    bool band_disc[BAND_MAX];                 // World Tour's own rocker, from the player's disc (always 3D)
} Res;

extern Res res;

void res_load(void);
void res_ahead(void);                   // its pictures begun on another core, before it's called
void res_later(bool all);               // the ones only a song needs: one if it's ready (a menu's frame), or all that are left (a song's start)
void res_band_list(void);
const char * res_band_title(const char * name);   // World Tour's name for a disc rocker (NULL: none)            // the band on offer again (after a disc import)
// the loading screen (the title picture, text and a bar 0..1); res_load draws it as it goes
void res_title_art(void);
void res_title_new(void);                               // a loading screen's ground: the title's
void res_title_ground(void);                            // the title in its parts: the stage behind, the neon sign (live: it stutters now and then), the frame along the foot and what to press (NULL: nothing)
void res_title_sign(float x, float y, float w, bool live);
void res_title_foot(float pulse, const char * prompt);
// a hint to show while something loads; next: move on to another
const char * res_tip(bool next);
void res_loading(float done, const char * text);
// the sound effects load on a thread after res_load: a song waits for them
void res_wait_sounds(void);
// the highway picture by name ("classic"...): loaded on demand, one at a time
Tex * res_highway(const char * name);
Tex * res_highway_preview(const char * name);
Tex * res_venue_preview(const char * zone);
// a venue's two pictures, the stage and its lights alone (loaded on demand, one venue at a time); false: no such venue
void res_song_ahead(const char * zone, const char * highway);     // a song's loading's pictures begun on another core (zone NULL: the venue's are up already)
void res_song_ahead_over(void);
bool res_venue(const char * zone, Tex ** stage, Tex ** lights);
Tex * res_venue_blur(const char * zone);
// shot 1.. of a venue (0 is res_venue's); kept loaded with the venue
bool res_venue_shot(const char * zone, int shot, Tex ** stage, Tex ** lights);
int res_venue_shot_count(const char * zone);
const float (*res_venue_shot_marks(const char * zone, int shot))[3];
// "House of Blues" for "hob" (the zone itself when unknown)
const char * res_venue_title(const char * zone);
bool res_venue_there(const char * zone);       // is there a stage of that name (not another that stands in for it)?
// where the band stands in this venue (NULL when unknown)
const float (*res_venue_marks(const char * zone))[3];
// a band member's sheet by name ("guitarist_3"), one kept per role (0 drummer, 1 vocalist, 2 guitarist, 3 bassist)
Tex * res_band_sheet(int role, const char * name);
Tex * res_band_thumb(const char * name);        // their picture for the options (NULL: none)
Tex * res_band_alt(int role);
Band3D * res_menu_band3d(int role, const char * name, int hue);   // the menus' own set (never the song's band)
bool res_fx_ready(void);        // the fire of a hit made ready for a Vita (the release's own step)
Band3D * res_band3d(int role, const char * name, int hue);    // that member's 3D model (NULL: none; name NULL frees it)                   // that member's wilder loop (NULL: none), loaded with the sheet
bool res_band3d_there(int role, const char * name, int hue);   // loaded already, just so
bool res_band3d_waits(int role, const char * name, int hue, bool take);     // they're in the menus, just so (take: and go on stage)
void res_band_lend(bool on);            // no song's being played: the menus may show the stage's own rockers
void res_band_free(void);
void ui_sound(int which);
// a background picture that fills the screen (they sit in the top-left 960x544 of a 1024x1024 texture)
void draw_background(Tex * t, uint32_t color);

// World Tour's own fonts in place of the game's, where the player's disc gave them (disc_ui_import: disc/ui/wt_*)
void res_wt_fonts(void);
