// The PC keyboard's keys as things the game asks for. The scancodes themselves live in the settings (cfg.key_sc, one
// set per player), so Options > Controls > Keyboard keys can change any of them; they are not compiled into the game.
#pragma once

enum {
    KM_UP, KM_DOWN, KM_LEFT, KM_RIGHT,                  // the menus' D-pad
    KM_CROSS, KM_CIRCLE, KM_SQUARE, KM_TRIANGLE,        // the Vita's face buttons
    KM_L, KM_R, KM_START, KM_SELECT,
    KM_GREEN, KM_RED, KM_YELLOW, KM_BLUE, KM_ORANGE,    // one hand's frets
    KM_YELLOW2, KM_BLUE2, KM_ORANGE2,                   // two hands: the right hand's frets
    KM_OPEN, KM_STRUM_UP, KM_STRUM_DOWN, KM_STAR, KM_WHAMMY,
    KM_COUNT
};

// SDL's ESCAPE scancode. Named here so the menus can drop a capture without including SDL; nothing else uses it.
#define KM_ESCAPE_SC 41
