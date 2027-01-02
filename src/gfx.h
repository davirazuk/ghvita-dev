// Drawing: every quad goes into one batch that's drawn when the texture or blending changes (vitaGL pays per draw)
#pragma once
#include <stdlib.h>
#include <string.h>
// what OpenGL says it is, as a number ("4.6.0 NVIDIA ...", and a phone's "OpenGL ES 3.2 V@...")
static inline double gl_number(const char * v)
{
    return !v ? 0 : atof(!strncmp(v, "OpenGL ES ", 10) ? v + 10 : v);
}
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))
#define WHITE RGBA(255, 255, 255, 255)
#define ALPHA(c, a) (((c) & 0x00FFFFFFu) | ((uint32_t)(a) << 24))

// c with its alpha scaled by a (0..1)
static inline uint32_t fade_alpha(uint32_t c, float a)
{
    int v = (int)((c >> 24) * a + 0.5f);
    return ALPHA(c, v < 0 ? 0 : v > 255 ? 255 : v);
}

enum { TEX_MIPMAP = 1, TEX_REPEAT = 2, TEX_NEAREST = 4, TEX_COMPRESS = 8 };   // COMPRESS: the Vita GPU's DXT (else as RGBA)
enum { BLEND_ALPHA, BLEND_ADD, BLEND_DOUBLE, BLEND_SHADE, BLEND_SCREEN };   // (DOUBLE: what's there times (1 + what's drawn): white doubles it. SHADE: times (1 - what's
                                                               // drawn): white leaves nothing)

typedef struct {
    unsigned int id;
    int w, h;
    long long bytes;            // its share of graphics memory (gfx_tex_bytes)
    bool flip_v;                // its first row is its bottom (a picture drawn into: sprite_whole turns it up)
    unsigned int fbo;           // what it's drawn into through (gfx_target_begin; the Vita, and a PC that has them)
    uint8_t mean[3];            // its colour, all of it together
} Tex;

// a region of a texture (an atlas entry); w and h in pixels
typedef struct {
    Tex * tex;
    float u0, v0, u1, v1;
    int w, h;
} Sprite;

void gfx_init(void);
Tex * tex_load(const char * path, int flags);
// the start's pictures read and unpacked on another core before tex_load asks for them, in this order; go: they're all named. there: it wouldn't be waited for
bool gfx_ahead(const char * path, int flags);
void gfx_ahead_go(void);
void gfx_ahead_drop(const char * path); // nobody's going to ask for it after all
enum { AHEAD_NONE, AHEAD_WAIT, AHEAD_THERE, AHEAD_MISSING };    // nobody's asked for it; it isn't there yet; it is; there's no such picture
int gfx_ahead_look(const char * path);
void gfx_cache_trim(void);              // the made textures' folder kept within its size: a thousand files looked over, when nothing's waiting for the card
void gfx_cache_wait(void);              // till what's been made is on the card (tests, and the release's own step)
Tex * tex_load_mem(const uint8_t * data, int size, int flags);
Tex * tex_cached(uint32_t crc, int size, int flags);        // out of the cache by its bytes' crc32, NULL not there
Tex * tex_worn(const uint8_t * data, int size, int flags);  // a bare stone floor, with some wear on it (in the cache under its crc ^ TEX_WORN)
#define TEX_WORN 0x3057eedu
Tex * tex_changed(const char * path, int flags, uint32_t key, void (*change)(uint8_t * px, int w, int h));     // a picture gone over by change() before it goes up
bool tex_cache_path(char * out, size_t size, const char * name);
Tex * tex_flame(const uint8_t * data, int size, int flags, int * pages);     // World Tour's fire sheet with its shader's noise in it: pages of it, one under the other
bool img_grey(const uint8_t * data, int size);     // a PNG or JPEG all grey (World Tour's flicker cards)     // a PNG or JPEG's bytes
void gfx_load_hue(int degrees);
void gfx_load_lift(bool on);     // the next pictures' blacks brought up a little (cloth, a black guitar): the light multiplies them, and on 0 there's none to see
int gfx_load_state(void);       // the colour changes the next load makes (hue, hair dye, instrument hue) as one key
// the next picture's hair: its places (x y w h in pixels, n of them, or all of it) and a dye (0 none, 1..9 blonde, red,
// ginger, blue, pink, green, purple, platinum, black); the clothes' hue leaves hair alone
// the next tex_load also makes a mask of where its picture isn't opaque, in 8x8 blocks (1: some texel there has
// alpha under 250), for the caller to free; *mask NULL when it couldn't
void gfx_load_alpha_mask(uint8_t ** mask, int * mw, int * mh, int * w, int * h);
void gfx_load_hair(int dye, const int * rects, int n, bool all);     // pictures loaded next: their colours turned this far round the wheel (0: not)
// the next picture's instrument (a guitar, the kit, the mic and its stand): its places, as the hair's, turned this many
// degrees round the wheel (0: its own colour); the clothes' hue leaves it alone
void gfx_load_inst(int degrees, const int * rects, int n, bool all);
// the next picture's covered places: a mask (mw x mh over the whole picture, 1 = covered) whose skin is turned to cloth
// (a rocker whose outfit leaves the body's bare skin showing where it shouldn't); NULL: none
void gfx_load_cover(const uint8_t * mask, int mw, int mh);
void gfx_load_fill(const uint8_t of[3], const uint8_t (*boxes)[4], int n);     // the next one's a skin: the flat colour round its pieces, in those boxes of it, is skin too (NULL: not)
void gfx_load_mend(const uint8_t mean[3], const uint8_t (*regions)[8], int n);     // the next picture is a shine map: brought to its colour's (n 0: no)
uint8_t * gfx_alpha_mask(const uint8_t * px, int w, int h, int * mw, int * mh);     // which 8 x 8 blocks aren't opaque all over (the caller frees it)
void gfx_mend(uint8_t * px, int w, int h);  // that, on pixels already read
void gfx_mesh_begin(bool clear_depth);
void gfx_mesh(Tex * t, const float * xyz, const float * uv, int uv_stride, const uint32_t * col, const uint16_t * idx,
              int n);
void gfx_mesh_xf(const float mv[16], Tex * t, const float * xyz, const float * uv, int uv_stride, const uint32_t * col,
                 const uint16_t * idx, int n);
void gfx_mesh_state(bool depth_write, float alpha_ref);
void gfx_mesh_opaque(bool on);                 // what's drawn next covers what's behind it: no cut, no blending
void gfx_mesh_depth(bool test);
void gfx_mesh_cull(int which);    // 0 both sides, 1 leave out clockwise faces, 2 anticlockwise
void gfx_mesh_cutout(bool on, bool small);     // the meshes drawn next are cut out of their pictures, nothing mixed: the nearest can go first (small: edges
                                               // smoothed by the screen's anti-aliasing, where it has any)
bool gfx_mesh_outline(bool on);     // the meshes drawn next take their shape from their picture and their colour from their corners alone; false: not here
void gfx_mesh_bias(bool on);        // the meshes drawn next win over what's at their very depth (a shadow on a floor)
// a mesh's shape and no more, for a shadow: painted by how high each corner is (its own y, lo to hi) from ramp's first pixel to its last
void gfx_mesh_shape(const float mv[16], Tex * ramp, float lo, float hi, unsigned xyz_b, const float * xyz, size_t first, unsigned idx_b, const uint16_t * idx, int n);
// a mesh in one colour, all of it (its arrays in buffers, or not: as gfx_mesh_vbo)
void gfx_mesh_flat(const float mv[16], Tex * t, uint32_t col, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, unsigned idx_b, const uint16_t * idx, int n);
void gfx_mesh_end(void);
Tex * tex_load_paletted(const char * path, int flags);   // a 256-colour PNG kept paletted on the Vita (else as tex_load)
Tex * tex_rgba(const uint8_t * px, int w, int h, int flags);
// a picture's pixels (RGBA, free with free()), NULL when it can't be read
uint8_t * gfx_load_pixels(const char * path, int * w, int * h);
// Create-a-Rocker's colours, on pixels: 0 clothes (0 their own, 1..8 turned round the wheel, 9 black, 10 white; skin
// left alone), 1 hair (a dye, 0..9 as gfx_load_hair's), 2 skin (0 their own, 1..5 pale to dark: only what's skin)
enum { RECOLOUR_CLOTHES, RECOLOUR_HAIR, RECOLOUR_SKIN };
void gfx_recolour(uint8_t * px, int w, int h, int how, int value);
void tex_free(Tex * t);
long long gfx_tex_bytes(void);
int gfx_heap_used_mb(void);        // (the Vita: main memory in use of its 112 MB, -1 elsewhere)
void gfx_tidy(void);               // what's been let go of, freed now and not some frames on (before a load; between frames)
int gfx_gpu_free_mb(void);         // the GPU memory still free (MB; the Vita, -1 elsewhere)
Sprite sprite_whole(Tex * t);

// a second camera's view drawn into a texture (before the frame: gfx_begin's frame is drawn over the PC's corner)
Tex * gfx_target_new(int w, int h);     // w, h powers of two
bool gfx_target_any_size(void);
Tex * gfx_target_new_clear(int w, int h);      // one that keeps what's clear clear (NULL: not on this device)
bool gfx_target_read(Tex * t, uint8_t * rgba);
void gfx_target_wide(float ox);         // in it: this much more at each side than the 960 (0 before it ends)
void gfx_target_across(float x0, float x1);    // in it: cleared to nothing, and this stretch of the 960 across it
void gfx_shape(bool on, uint32_t c);    // what's drawn next in this one colour (its corners' too), cut out as its picture is         // one can be larger than the window (not when it's drawn in the screen's corner)
bool gfx_target_begin(Tex * t);         // then gfx_2d, the 3D, ... as for the screen
void gfx_target_end(Tex * t);
void gfx_target_done(Tex * t);           // it won't be drawn into again (a picture made once)
bool gfx_menu_keep(void);               // the whole screen as it is, for the next menu to come in over (false: not here, the Vita)
void gfx_menu_cut(void);                // the next one's coming: the last kept is what it comes in over
void gfx_menu_over(float a);            // and laid over this one, a of it
bool gfx_keep(void);                    // the screen as drawn so far, kept (a PC), and put back in a later frame
bool gfx_show_kept(void);
#ifdef __vita__
// A figure posed by the Vita's GPU (band3d.c): its corners as bound stay in its memory, and a pose is its bones' matrices. SKIN_BONES of them, three rows each; SKIN_PARTS parts, six numbers by four each of what
// it's painted with; the light in SKIN_LIGHT by four (what's in them: SKIN_V in gfx.c)
enum { SKIN_BONES = 136, SKIN_PARTS = 24, SKIN_LIGHT = 16 };
typedef struct {
    float p[3];
    int16_t n[4];
    uint8_t j[4], w[4];                 // three bones and the part it's of; -, the second's and the third's share, its own alpha
} SkinCorner;
bool gfx_skin_ready(void);              // (its programs made, the first time: a moment)
// corners: SkinCorner, uv: two floats each, pose and paint: buffers of those (gfx_vbo_stream). Then each picture's triangles (cut: what's no more opaque than this is left out; under 0: nothing is), first: the
// corner their numbers count from; and the fixed drawing back
void gfx_skin_on(const float mv[16], const float light[SKIN_LIGHT * 4], unsigned corners, unsigned uv, unsigned pose, unsigned paint);
void gfx_skin_draw(Tex * t, size_t first, unsigned idx_b, const uint16_t * idx, int n, float cut);
void gfx_skin_off(void);
// a figure cut out of card (cards.c) laid down in one go: the picture, the ink round it, the board's thickness behind it and the lamps' glow round that, each from where in the picture it falls. By the picture's
// own measure (u to the right, v up): how thick the pen is, where the board's far edge is, how far out the glow. back: its other side, plain. False: the programs aren't there
typedef struct {
    float pen[2], board[2], glow[2], back;
    float ink[3], far_[3], near_[3], lamp[3];
} GfxCard;
bool gfx_figure(Tex * pic, const GfxCard * c, const float (*p)[2], const float (*uv)[2], const uint32_t * col, int n);        // n corners of a strip, two by two down it
bool gfx_target_look(Tex * t, uint8_t * rgba);          // what's been drawn into one, read back (waits for the GPU: not in a song)
#endif
typedef struct { int made, read; double made_us, read_us, step_us[4]; } GfxTexTally;      // step_us: of made_us, their unpacking, their colours, packed for the GPU, written to the card
GfxTexTally gfx_tex_tally(void);        // the pictures made ready for the GPU since it was last asked, those read ready off the card, and how long each took (a loading's log)
int gfx_lines(void);                    // how many of the screen's own lines the picture has
bool gfx_small(int lines);              // a phone's or a browser's stage from here on this many lines high, in a picture of its own
void gfx_apart(bool on);                // a browser's menus: each frame drawn apart, shown when it's whole
void gfx_small_done(void);              // laid over the screen; what follows at the screen's own size

// Graphics' 75% or 50%: what's drawn so far stretched over the window, and the rest of the frame at the window's own size (from_kept: gfx_keep's picture
// goes under it). gfx_sharp_fits: whether the card has the time - have, a frame's (ms); stage, what's drawn small either way - by its own clock, where
// gfx_clock's 1 is the part it's about
bool gfx_sharp(bool from_kept);
bool gfx_through_lens(bool from_kept);  // the same at the size it was drawn, for its contrast alone (gfx_lens)
void gfx_near(int layer, float zn, float zf, const float at[3], float out[3], float * nearest, float where[2]);     // tests: how much of the picture is something right by the lens
int gfx_smoothed(void);                // how many samples a pixel the screen has (1: its edges are as sharp as its pixels)
void gfx_lens(bool on);                 // whether the stage goes through the lens when it's laid over the window (gfx_sharp, gfx_show_kept)
bool gfx_lens_on(void);                 // and it can here
typedef struct {
    bool on;
    int n;
} GfxSharp;
bool gfx_sharp_fits(GfxSharp * s, float have, float stage);
Tex * gfx_picture(void);                // the window as drawn so far: a new picture, its first row its bottom (NULL: not here, as on the Vita)
void gfx_clock(int what);               // a PC's graphics card timed: from here on it's the stage (0), the rest of the picture (1), or the frame's done (-1)
float gfx_clock_ms(int what);           // how long it's been taking over either, in milliseconds (-1: it can't say)
void gfx_tex_flip(bool on);             // a target's picture drawn the right way up (texture v turned over)
void gfx_begin(float r, float g, float b);
void gfx_end(void);
// 960x544 pixels, y down
void gfx_2d(void);
void gfx_2d_xform(float s, float ox, float oy);    // gfx_2d's from now on scaled by s and moved (1, 0, 0: as it is)
void gfx_clip(float x, float y, float w, float h);   // drawing kept to this part of the picture
void gfx_clip_off(void);
void gfx_2d_scale(float x, float y, float s);   // what's drawn next scaled about (x, y)
// what's drawn next goes through this 4x4 matrix (column-major, as GL's) before the 2D view: a flat page laid onto
// a slanted one in the picture (its w row makes the perspective); gfx_2d puts it back
void gfx_2d_matrix(const float m[16]);
void gfx_color_write(bool on);     // off: what's drawn writes only its depth (a wall hiding what's behind it)
// column-major 4x4 matrices
void gfx_3d(const float * proj, const float * view);
void gfx_blend(int mode);
void gfx_tex(Tex * t);
void gfx_enter(float dx, float s, float alpha, bool apply);   // 2D from now on moved dx, grown s about the middle, alpha 0..1 (a menu coming in; 0, 1, 1: none); apply: gfx_2d now
void gfx_end_veil(int alpha);         // a dark veil over the picture at gfx_end (a screen fading up); 0 none
// p: four corners in order (x, y, z), uv per corner, colour per corner
void gfx_quad(const float p[4][3], const float uv[4][2], const uint32_t c[4]);
void gfx_flush(void);
int gfx_draw_calls(void);
double gfx_real_us(void);         // the wall clock, microseconds (plat_now_us is the test clock in tests)
long long gfx_copy_bytes(void);
// buffers the GPU keeps (what never changes, handed over once); 0: none could be made (draw from the arrays)
unsigned gfx_vbo(const void * data, size_t bytes, bool index);
unsigned gfx_vbo_stream(size_t bytes);
void * gfx_vbo_at(unsigned id);                          // its memory, where the GPU reads the CPU's own (the Vita); NULL elsewhere
void gfx_vbo_update(unsigned id, const void * data, size_t bytes);
void gfx_vbo_free(unsigned id);         // any thread: deleted at the next frame
void gfx_mesh_vbo_at(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, size_t uv_first,
                     int uv_stride, unsigned col_b, const uint32_t * col, size_t first, unsigned idx_b,
                     const uint16_t * idx, int n);
#ifdef GHV_CORE
int gfx_many(void);             // how many pictures one draw may have on this card (0: one)
bool gfx_mesh_many(const float mv[16], Tex * const * tex, int from, int ntex, unsigned xyz_b, unsigned uv_b, unsigned col_b, unsigned which_b, unsigned idx_b, size_t at, int n);
// corners made for this frame, each with its own of up to gfx_many() pictures, in one draw. False: not here
typedef struct { float p[3], uv[2]; uint32_t col, which; } GfxSoup;
bool gfx_soup_ok(void);
bool gfx_mesh_soup(const float mv[16], const GfxSoup * c, int nv, const uint16_t * idx, int n, Tex * const * tex, int ntex);
#endif
void gfx_mesh_vbo_run(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv, int uv_stride, unsigned col_b, const uint32_t * col, unsigned idx_b, const uint16_t * idx,
                      size_t at, int n);            // (n of its numbers, from the `at`th)
void gfx_mesh_vbo(const float mv[16], Tex * t, unsigned xyz_b, const float * xyz, unsigned uv_b, const float * uv,
                  int uv_stride, unsigned col_b, const uint32_t * col, unsigned idx_b, const uint16_t * idx, int n);

// 2D helpers
void gfx_sprite(const Sprite * s, float x, float y, float w, float h, uint32_t color);
void gfx_sprite_uv(const Sprite * s, float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                   uint32_t color);
void gfx_sprite_soft(const Sprite * s, float x, float y, float w, float h, uint32_t color);        // its sides thin away to nothing
void gfx_rect(float x, float y, float w, float h, uint32_t color);
void gfx_rect_grad(float x, float y, float w, float h, uint32_t top, uint32_t bottom);
void gfx_round_rect(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom);
void gfx_card(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom, uint32_t edge);   // shadow, edge, fill, sheen
// a sprite cut in 9 (corner size c in pixels of the sprite, drawn at scale)
void gfx_nine(const Sprite * s, float x, float y, float w, float h, float c, float scale, uint32_t color);

// matrices
void mat_identity(float * m);
void mat_perspective(float * m, float fovy_deg, float aspect, float znear, float zfar);
void mat_lookat(float * m, const float eye[3], const float at[3], const float up[3]);

void gfx_below_begin(float below);      // draw under the picture (a phone held upright), in its own 960 x below
void gfx_below_end(void);
void gfx_2d_tall(float below);
bool gfx_window_begin(void);
void gfx_over(bool on, bool wide);  // a song's picture carried on over the strips above and below it (till the next frame);
                                // wide: and over the ones at its sides
void gfx_over_hold(bool hold);  // not in a target of its own shape
float gfx_over_y(void);         // how far, in the picture's units
float gfx_over_x(void);         // and to each side
void gfx_window_end(void);
void gfx_window_size(int * w, int * h);         // the picture and the strip under it as one 2D space
