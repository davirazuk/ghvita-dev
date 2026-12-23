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
bool bakefs_there(const char * path);   // a file's there (anywhere): not opened if the bake has it
long bakefs_size(const char * path);    // and how big it is, -1 none
bool bakefs_id(const char * path, uint32_t * size, uint32_t * crc);  // its size and crc32, if it's in the bake: known without reading it
