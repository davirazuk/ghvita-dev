// Bitmap fonts baked by tools/mkassets.py (font_*.png + .fnt)
#pragma once
#include <stdint.h>
#include "gfx.h"

enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

typedef struct Font Font;

Font * font_load(const char * png, const char * fnt);
void font_fallback(Font * f, Font * fb);        // letters f hasn't come from fb (same line height)
// y is the top of the line; size is the line's height in pixels on screen. Returns the width drawn.
float font_draw(Font * f, const char * text, float x, float y, float size, uint32_t color, int align);
float font_width(Font * f, const char * text, float size);
// drawn with a dark drop shadow
float font_draw_shadow(Font * f, const char * text, float x, float y, float size, uint32_t color, int align);
// cut to fit max_w, ending in "..."
float font_draw_fit(Font * f, const char * text, float x, float y, float size, float max_w, uint32_t color, int align);
// smaller first when it's too wide (down to least of its size, on the same middle line), and cut short only past that
float font_draw_shrink(Font * f, const char * text, float x, float y, float size, float least, float max_w, uint32_t color, int align);
