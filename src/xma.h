// XMA (the Xbox 360's audio: World Tour's songs) to PCM. A port of FFmpeg's WMA Pro / XMA2 decoder (LGPL-2.1+, see
// xma.c), streaming: memory stays a few hundred KB however long the song
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Xma Xma;

// what comes out: n samples of each of the file's channels (planar, about -1..1), in order
typedef void (*XmaSink)(void * ctx, const float * const * ch, int nch, int n);

// channels: the file's (its streams are stereo, the last one mono when odd); rate: its sample rate
Xma * xma_open(int channels, int rate, XmaSink sink, void * ctx);
// the stream's data: whole 2048-byte packets, as many as at once (the last partial one is ignored)
void xma_feed(Xma * x, const uint8_t * data, int bytes);
// the end: what's still held comes out, cut to total samples (0: not cut)
void xma_finish(Xma * x, int64_t total);
void xma_close(Xma * x);
