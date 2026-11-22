// downloads made small: a song's audio to Opus, as it lands
#pragma once
#include <stdbool.h>

// song.ogg of a Rock Band package (12+ tracks, song.mix beside it) to a stem per instrument, Opus. False leaves it as it was
bool shrink_mogg(const char * folder);
// every stem of a song folder that isn't Opus yet. What fails stays as it was
void shrink_song(const char * folder);
void shrink_song_wav(const char * folder);  // only its WAV stems (they're ten times the size of the rest)
// the caller's conversions run beside a song being played instead of waiting for it to end (the downloader's queue)
void shrink_defer(bool defer);
void shrink_idle_job(bool on);       // this shrink runs while the game's left alone: it waits whenever shrink_hold says
void shrink_hold(bool hold);         // someone's using the game (the idle job sleeps till they stop)
// a stem of it was converted here by a build before the clean resampler: download it again to fix it
bool shrink_old(const char * folder);
// every stem of a song folder is Opus already
bool shrink_done(const char * folder);
