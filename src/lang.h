// The game in other languages. Every line of text is written in English where it's drawn; font.c asks here for each as it draws it, and gets it in the player's language.
// The lines are in lang_<code>.inc, the English one beside each: tools/lang.py makes them and says what's missing
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { LANG_EN, LANG_PT, LANG_ES, LANG_FR, LANG_DE, LANG_IT, LANG_COUNT };

void lang_set(const char * code);       // "pt", "es" ...; "auto": the device's own (English where it's one that isn't here)
int lang_now(void);
const char * lang_code(int lang);       // "pt"
const char * lang_name(int lang);       // in itself: "Português (Brasil)"
int lang_of(const char * code);         // -1: none of them ("auto")
int lang_device(void);                  // the one the device is set to

// a line in the player's language: itself when it's English, when there's none, or when it isn't ours to put into another (lang_names, lang_hold)
const char * tr(const char * s);
enum { NAMES_SONGS, NAMES_FOUND, NAMES_PLAYERS, NAMES_ONLINE, NAMES_CHAT, NAMES_COUNT };
void lang_names(int which, const void * p, size_t size);        // text that lies in there is somebody's or something's name: songs', players'
bool lang_is_name(const char * s);      // it does (or it begins with AS_IS)
#define AS_IS "\001"                    // before a line made of names: "Song - Artist"
void lang_hold(bool on);                // between these two text is drawn as it is: lyrics, what people write to each other
