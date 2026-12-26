// The World Tour bake (assets/disc_bake.bin) read in place, without unpacking it (see bakefs.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

bool bakefs_active(void);               // this build reads <assets>/disc/ out of the bake, and the bake is there
int bakefs_version(void);               // the bake's import version (its import.txt), 0 none
FILE * bakefs_open(const char * rel);   // a file of the bake by its name under disc/ ("band3d/band.txt"), NULL none
// the bake's files right in a folder of it ("hw/"): fn gets each one's name; how many
int bakefs_list(const char * dir, void (*fn)(const char * name, void * user), void * user);
// what came made ready for a Vita (ready_tex.bin), by the four numbers it's found by: its bytes (free() them), NULL: it isn't there. A picture's are gfx.c's; something with a name of its own: the name's
// crc32 and length, what it is, 0
uint8_t * bakefs_ready(const uint32_t of[4], long * n);
uint8_t * bakefs_ready_named(const char * name, uint32_t what, long * n);
#define READY_LIST 0x5453494cu          // a loading's list, by its key
#define READY_IDS 0x53444950u           // what a venue's pictures are, by the file it's kept in (band3d.c, vpics_open)
long unlz4(const uint8_t * s, size_t n, uint8_t * d, size_t cap);
bool bakefs_there(const char * path);   // a file's there (anywhere): not opened if the bake has it
long bakefs_size(const char * path);    // and how big it is, -1 none
// A thing's loading read ahead of it. What a venue's, a rocker's loading has from the card is noted (bakefs_ahead_note, from one key to the next, NULL: nobody's), and kept
// (<data>/tmp/ahead/); bakefs_ahead then has another core read those lists' things, in that order, into memory ahead of the loading. song: its hash as the posed loops'
// names have it (band3d_song_hash). end: the loading's done, or it isn't going to be. Nothing where the packs aren't read in place
void bakefs_ahead(const char * const * keys, int n, uint32_t song);
void bakefs_ahead_note(const char * key, bool poses);       // poses: only the song's posed loop, of what's read from here on
void bakefs_ahead_end(void);
bool bakefs_ahead_on(void);             // the reader's still there (after an end: its lists are being written)
void bakefs_loading(bool on);            // a song's being loaded
bool bakefs_ahead_busy(void);           // so it is: whoever can wait for the card, does
bool bakefs_id(const char * path, uint32_t * size, uint32_t * crc);  // its size and crc32, if it's in the bake: known without reading it
