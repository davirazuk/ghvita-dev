// A phone as a controller: the game serves a page on the home network, the phone opens it (a QR code on the screen has its address) and is a player's pad. Nothing's installed on it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { PHONES = 3 };
enum { PH_FRETS = 0x1f, PH_UP = 1 << 5, PH_DOWN = 1 << 6, PH_LEFT = 1 << 7, PH_RIGHT = 1 << 8, PH_CROSS = 1 << 9, PH_CIRCLE = 1 << 10, PH_START = 1 << 11, PH_STAR = 1 << 12, PH_SQUARE = 1 << 13, PH_TRIANGLE = 1 << 14, PH_KICK = 1 << 15 };

bool phone_can(void);                       // this device can have them
bool phone_open(void);                      // begin to listen (once; nothing listens before somebody asks for it)
const char * phone_url(void);               // the page's address, "" before phone_open
bool phone_here(int i);                     // is phone i there
uint32_t phone_bits(int i);                 // what's held on it (and what was pressed and let go since the last time it was asked)
int phone_count(void);
void phone_mode(bool song);                 // which of its two faces they show: a song's, or a menu's buttons
void phone_lanes(int i, int lanes);         // phone i's in a song: game_player_lanes
int phone_qr(uint8_t out[29 * 29]);         // the address as a QR code, 1: dark; its side, 0: there's none
