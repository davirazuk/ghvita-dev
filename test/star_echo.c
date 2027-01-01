// Star Power's echo through the mixer itself: one click on the part's stem comes back every delay, each time quieter, nothing
// with it off, nothing from another stem, and it's gone after a seek.
//   gcc -Isrc -Isrc/ext/include test/star_echo.c -o /tmp/star_echo -lm -lpthread && /tmp/star_echo
#include "../src/audio.c"
#include <assert.h>
#include <stdio.h>

// (the mixer alone: no files, no device)
void dec_whole(bool on) {}
Decoder * dec_open(const char * path) { return NULL; }
void dec_close(Decoder * d) {}
int dec_read(Decoder * d, int16_t * to, int frames) { return 0; }
bool dec_seek(Decoder * d, int64_t frame) { return false; }
int64_t dec_length(const Decoder * d) { return 0; }
int64_t plat_now_us(void) { return 0; }
void plat_audio_start(void (*m)(int16_t *, int), void (*started)(int64_t, int64_t)) {}
bool plat_thread(const char * name, int (*fn)(void *), void * arg, int core) { return false; }
void plat_sleep_us(int us) {}
void plat_log(const char * fmt, ...) {}

static int16_t out[512 * 2];
static float heard_at[AUDIO_RATE];

static void play(int click, int stem)
{
    memset(heard_at, 0, sizeof(heard_at));
    for (int s = 0; s < 2; s++) {
        memset(streams[s].ring, 0, RING_FRAMES * 4);
        streams[s].rpos = 0, streams[s].wpos = RING_FRAMES, streams[s].open = streams[s].eof = true;
        streams[s].vol = streams[s].vol_target = 1;
    }
    streams[stem].ring[click * 2] = streams[stem].ring[click * 2 + 1] = 12000;
    ring_start = song_frame = 0;
    song_active = song_playing = true;
    for (int f = 0; f + 512 <= AUDIO_RATE; f += 512) {
        mix(out, 512);
        for (int i = 0; i < 512; i++)
            heard_at[f + i] = out[i * 2];
    }
}

int main(void)
{
    stream_count = 2;
    for (int s = 0; s < 2; s++)
        streams[s].ring = calloc(RING_FRAMES, 4);
    music_vol = fade_vol = fade_target = duck_vol = 1;
    song_speed = 1;
    const int at = 12000, d = 9600;
    play(at, 0);
    const float dry = heard_at[at];
    assert(dry > 1000 && fabsf(heard_at[at + d]) < 1);           // off: the click alone
    audio_stem_echo(0, 1, 0.2f);
    play(at, 0);
    const float a = heard_at[at + d], b = heard_at[at + 2 * d], c = heard_at[at + 3 * d];
    printf("click %.0f, then %.0f %.0f %.0f\n", heard_at[at], a, b, c);
    assert(fabsf(heard_at[at] - dry) < 2);                       // the part itself untouched
    assert(a > 0.3f * dry && a < 0.5f * dry && b < a * 0.5f && b > 0 && c < b);
    play(at, 1);
    assert(fabsf(heard_at[at + d]) < dry * 0.02f);               // another stem's has none
    audio_stem_echo(0, 0, 0);
    play(at, 0);
    play(at, 0);
    assert(fabsf(heard_at[at + d]) < 2);                         // off again
    puts("ok");
    return 0;
}
