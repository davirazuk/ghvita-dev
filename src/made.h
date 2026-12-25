// What takes a processor long to work out and comes out the same every time, remembered (made.c)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

uint64_t made_key(uint64_t h, const void * data, size_t size);      // a key of all it's worked out from: one piece after another (h: 0 for the first)
uint64_t made_word(uint64_t h, const char * word);
bool made_get(uint64_t key, void * out, size_t size);               // true: it's been worked out before, and here it is
void made_put(uint64_t key, const void * data, size_t size);
void made_save(void);                   // what's new since, onto the card (a thread's work)
void made_forget(void);                 // (an import: none of it holds)
