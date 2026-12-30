// cc -Isrc test/song_clip.c -lm -o /tmp/song-clip-test && /tmp/song-clip-test
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "gfx.h"
#include "audio.h"
#define CLIP_SCREAM_VOL 1.3f
#define CLIP_STATIC_VOL 2.0f
#define CLIP_GAP 0.10
#define CLIP_STATIC_DUR 2.5
#define SCREEN_W 960
#define SCREEN_H 544
struct Sound { int index; };
static Sound effects[2] = {{0},{1}};
static Tex sheets[2] = {{.w=600,.h=200},{.w=200,.h=600}};
static int calls[2], stops[2], draws[2], freed;
static double usec;
static float fade;
static int ducks;
static float tall;                      // what plat_below() says this frame (0: a landscape screen)
static const char *plat_asset_dir(void) {return "./";}
static double clock_us(void) {return usec;}
#define gfx_real_us clock_us
float plat_below(void) { return tall; }
void gfx_2d_tall(float below) { assert(below == tall && below > 0); }
void gfx_below_end(void) { tall = 0; }
Tex *tex_load(const char *path, int flags) {return sheets + (strstr(path, "-1.png")!=NULL);}
void tex_free(Tex *tex) {freed++;}
Sound *sound_load(const char *path) {return effects + (strstr(path, "-1.ogg")!=NULL);}
void audio_song_duck(float volume) { assert(volume >= 0 && volume <= 1); ducks++; }
int sound_play(Sound *s, float volume, bool loop)
{
    assert(fabs(volume - (s->index ? CLIP_STATIC_VOL : CLIP_SCREAM_VOL)) < 1e-5 && loop == (s->index == 1));
    calls[s->index]++;
    return s->index;
}
void sound_adjust_owned(int voice, Sound *s, float volume)
{
    assert(voice == s->index);
    if (volume < 0) stops[voice]++;
    else fade = volume;
}
void gfx_2d(void) { assert(tall == 0); }
void gfx_sprite(const Sprite *s,float x,float y,float w,float h,uint32_t color)
{
    assert(s->u0 >= 0 && s->u1 <= 1 && s->v0 >= 0 && s->v1 <= 1);
    // the cover fit: the frame's own shape, over the edges (never stretched)
    float sh = SCREEN_H + tall;
    float dw = SCREEN_W, dh = SCREEN_W * s->h / s->w, ox = 0, oy = (sh - dh) / 2;
    if (dh < sh) { dh = sh; dw = sh * s->w / s->h; ox = (SCREEN_W - dw) / 2; oy = 0; }
    assert(fabs(x - ox) < 0.5 && fabs(y - oy) < 0.5 && fabs(w - dw) < 0.5 && fabs(h - dh) < 0.5);
    int i = s->tex == &sheets[1];
    assert(calls[i] == 1);
    if (i) assert(fabs((color>>24)/255.0 - fade/CLIP_STATIC_VOL) < 0.01);
    draws[i]++;
}
#include "song_clip.inc"
int main(void)
{
    char dir[]="/tmp/song-clip-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    usec = 1000000;
    while (clip_roll((uint32_t)usec, 2, 90, 10000) < 0) usec++;
    clip_prepare(2,90);
    assert(clip.at < 0);
    FILE *f = fopen("song-clip.txt","w");
    assert(f);
    fputs("3 1 3 10\n1 3 3 20\n", f);
    fclose(f);
    for (int hz=30; hz<=120; hz*=2) {
        clip_prepare(2,90);
        assert(clip.at >= 3 && clip.at < 90);
        double t=clip.at, initial=usec;
        clip_draw(false,t,90);
        clip_draw(true,-1,90);
        clip_draw(true,t-0.1,90);
        assert(!calls[0] && !calls[1]);
        for (int k=0;k<3*hz;k++) {
            usec = initial + k * 1000000.0 / hz;
            clip_draw(true,t+k/(double)hz,90);
        }
        assert(calls[0]==1 && calls[1]==1 && stops[0]==1 && stops[1]==1);
        assert(abs(draws[0]-(int)((3.0/10 + CLIP_GAP)*hz)) <= 1 && abs(draws[1]-(int)(CLIP_STATIC_DUR*hz)) <= 1);
        clip_clear();
        memset(calls,0,sizeof(calls));
        memset(draws,0,sizeof(draws));
        memset(stops,0,sizeof(stops));
        usec = initial;
    }
    // a phone held upright: the whole screen, the pads' strip under the picture included
    clip_prepare(2,90);
    double t=clip.at, initial=usec;
    tall = 890;
    clip_draw(true,t,90);
    assert(draws[0] == 1);
    for (int k=1;k<50;k++) clip_draw(true,t+k/60.0,90);
    assert(draws[0] + draws[1] == 50);
    clip_clear();
    assert(tall == 0);
    memset(calls,0,sizeof(calls)); memset(draws,0,sizeof(draws)); memset(stops,0,sizeof(stops));
    usec = initial;
    clip_prepare(2,90);
    clip_draw(true,clip.at,90);
    clip_draw(false,clip.at,90);
    assert(clip.at < 0 && stops[0]==1 && !calls[1]);
    clip_clear();
    assert(freed == 10);
    // the fifth number (how often): 1 is every second, the old four-number file still works
    f = fopen("song-clip.txt","w");
    assert(f);
    fputs("3 1 3 10 1\n1 3 3 20\n", f);
    fclose(f);
    usec = 1000000;
    clip_prepare(2,90);
    assert(clip.at == 3);
    clip_clear();
    clip_prepare(2,90);
    assert(clip.at >= 3 && clip.at < 90);
    clip_clear();
    assert(freed == 14);
    unlink("song-clip.txt");
    assert(!chdir("/") && !rmdir(dir));
    puts("Pass: live song gate, cue order, cover fit on landscape and portrait, fade and cut-off at 30/60/120 fps, the chance");
}
