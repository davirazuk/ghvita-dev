// tests: an XMA stream (raw packets) to a 16-bit WAV: xmatest IN.raw CHANNELS RATE SAMPLES OUT.wav
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "xma.h"

static FILE * out;
static long frames;

static void sink(void * ctx, const float * const * ch, int nch, int n)
{
    (void)ctx;
    for (int i = 0; i < n; i++)
        for (int c = 0; c < nch; c++) {
            float v = ch[c][i] * 32768.0f;
            int16_t s = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            fwrite(&s, 2, 1, out);
        }
    frames += n;
}

int main(int argc, char ** argv)
{
    if (argc < 6)
        return 2;
    FILE * f = fopen(argv[1], "rb");
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t * d = malloc(sz);
    fread(d, 1, sz, f);
    fclose(f);
    int ch = atoi(argv[2]), rate = atoi(argv[3]);
    long total = atol(argv[4]);
    out = fopen(argv[5], "wb");
    uint8_t hdr[44] = {0};
    fwrite(hdr, 44, 1, out);
    Xma * x = xma_open(ch, rate, sink, NULL);
    for (long at = 0; at < sz; at += 2048 * 16)
        xma_feed(x, d + at, (int)(sz - at < 2048 * 16 ? sz - at : 2048 * 16));
    xma_finish(x, total);
    xma_close(x);
    uint32_t data = (uint32_t)(frames * ch * 2);
    fseek(out, 0, SEEK_SET);
    fwrite("RIFF", 4, 1, out); uint32_t v = 36 + data; fwrite(&v, 4, 1, out);
    fwrite("WAVEfmt ", 8, 1, out); v = 16; fwrite(&v, 4, 1, out);
    uint16_t w = 1; fwrite(&w, 2, 1, out); w = (uint16_t)ch; fwrite(&w, 2, 1, out);
    v = (uint32_t)rate; fwrite(&v, 4, 1, out); v = (uint32_t)(rate * ch * 2); fwrite(&v, 4, 1, out);
    w = (uint16_t)(ch * 2); fwrite(&w, 2, 1, out); w = 16; fwrite(&w, 2, 1, out);
    fwrite("data", 4, 1, out); fwrite(&data, 4, 1, out);
    fclose(out);
    fprintf(stderr, "%ld frames\n", frames);
    return 0;
}
