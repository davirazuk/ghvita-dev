/*
 * XMA (WMA Pro in the Xbox 360's packets) decoder: FFmpeg's libavcodec/wmaprodec.c (its XMA2 path), with its bit
 * reader, VLC tables, sine windows and MDCT redone here in plain C so it runs on the Vita and the phones.
 *
 * Copyright (c) 2007 Baptiste Coudurier, Benjamin Larsson, Ulion
 * Copyright (c) 2008 - 2011 Sascha Sommer, Benjamin Larsson
 *
 * This file is derived from FFmpeg. FFmpeg is free software; you can redistribute it and/or modify it under the terms
 * of the GNU Lesser General Public License as published by the Free Software Foundation; either version 2.1 of the
 * License, or (at your option) any later version. It is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "xma.h"
#include "xma_tables.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define WMAPRO_MAX_CHANNELS 2           // (XMA: a stream is one or two channels)
#define MAX_SUBFRAMES 32
#define MAX_BANDS 29
#define MAX_FRAMESIZE 32768
#define XMA_MAX_STREAMS 8
#define BLOCK_MIN_BITS 6
#define BLOCK_MAX_BITS 13
#define BLOCK_MAX_SIZE (1 << BLOCK_MAX_BITS)
#define BLOCK_SIZES (BLOCK_MAX_BITS - BLOCK_MIN_BITS + 1)
#define PACKET 2048
#define FIFO (64 * 512)

static int ilog2(unsigned v)
{
    int n = 0;
    while (v >>= 1)
        n++;
    return n;
}

// ------------------------------------------------------------------------------------------------ bits (MSB first)
typedef struct {
    const uint8_t * buf;
    int size;                   // in bits
    int idx;
} GB;

static void gb_init(GB * g, const uint8_t * buf, int bits)
{
    g->buf = buf;
    g->size = bits;
    g->idx = 0;
}

static inline uint32_t gb_peek32(const GB * g)
{
    int byte = g->idx >> 3, nbytes = (g->size + 7) >> 3;
    uint64_t v = 0;
    for (int i = 0; i < 5; i++)
        v = v << 8 | (byte + i < nbytes ? g->buf[byte + i] : 0);
    return (uint32_t)(v >> (8 - (g->idx & 7)));
}

static inline unsigned show_bits(const GB * g, int n)
{
    return n ? gb_peek32(g) >> (32 - n) : 0;
}

static inline void skip_bits(GB * g, int n)
{
    g->idx += n;
}

static inline unsigned get_bits(GB * g, int n)
{
    unsigned v = show_bits(g, n);
    g->idx += n;
    return v;
}

static inline unsigned get_bits1(GB * g)
{
    return get_bits(g, 1);
}

static inline int get_sbits(GB * g, int n)
{
    int v = (int)get_bits(g, n);
    return (int)((unsigned)v << (32 - n)) >> (32 - n);
}

static inline int bits_count(const GB * g)
{
    return g->idx;
}

static inline int bits_left(const GB * g)
{
    return g->size - g->idx;
}

typedef struct {
    uint8_t * buf;
    int bits, cap;              // bits written, capacity in bytes
} PB;

static void pb_init(PB * p, uint8_t * buf, int cap)
{
    p->buf = buf;
    p->bits = 0;
    p->cap = cap;
}

static void put_bits(PB * p, int n, unsigned v)
{
    for (int i = n - 1; i >= 0; i--, p->bits++) {
        int byte = p->bits >> 3, sh = 7 - (p->bits & 7);
        if (byte >= p->cap)
            return;
        if (!sh || !(p->bits & 7))
            p->buf[byte] = (uint8_t)(p->bits & 7 ? p->buf[byte] : 0);
        if ((v >> i) & 1)
            p->buf[byte] |= (uint8_t)(1 << sh);
        else
            p->buf[byte] &= (uint8_t)~(1 << sh);
    }
}

// bits from a byte-aligned source
static void copy_bits(PB * p, const uint8_t * src, int n)
{
    if (!(p->bits & 7)) {
        int bytes = n >> 3, at = p->bits >> 3;
        if (at + bytes > p->cap)
            bytes = p->cap - at;
        if (bytes > 0) {
            memcpy(p->buf + at, src, (size_t)bytes);
            p->bits += bytes * 8;
            src += bytes;
            n -= bytes * 8;
        }
    } else {
        while (n >= 8) {
            put_bits(p, 8, *src++);
            n -= 8;
        }
    }
    if (n > 0)
        put_bits(p, n, (unsigned)(*src >> (8 - n)));
}

// ---------------------------------------------------------------------------------------- Huffman codes (by length)
#define VLC_TB 10
typedef struct {
    int n;
    uint32_t * code;            // left-justified, rising
    uint8_t * len;
    int16_t * sym;
    int16_t look[1 << VLC_TB];  // the entry for a short code (-1: a long one, binary searched)
} VLC;

static void vlc_init(VLC * v, int nb, const uint8_t * lens, int lens_wrap, const void * syms, int syms_wrap, int syms_size,
                     int offset)
{
    v->code = calloc((size_t)nb, 4);
    v->len = calloc((size_t)nb, 1);
    v->sym = calloc((size_t)nb, 2);
    uint64_t code = 0;
    int j = 0;
    for (int i = 0; i < nb; i++, lens += lens_wrap) {
        int len = *lens;
        if (len <= 0)
            continue;
        int s = syms ? (syms_size == 2 ? ((const uint16_t *)((const uint8_t *)syms + i * syms_wrap))[0]
                                       : ((const uint8_t *)syms)[i * syms_wrap])
                     : i;
        v->code[j] = (uint32_t)code;
        v->len[j] = (uint8_t)len;
        v->sym[j] = (int16_t)(s + offset);
        j++;
        code += 1ull << (32 - len);
    }
    v->n = j;
    for (int i = 0; i < (1 << VLC_TB); i++)
        v->look[i] = -1;
    for (int k = 0; k < j; k++)
        if (v->len[k] <= VLC_TB) {
            uint32_t first = v->code[k] >> (32 - VLC_TB), count = 1u << (VLC_TB - v->len[k]);
            for (uint32_t q = 0; q < count; q++)
                v->look[first + q] = (int16_t)k;
        }
}

static inline int get_vlc(GB * g, const VLC * v)
{
    uint32_t peek = gb_peek32(g);
    int k = v->look[peek >> (32 - VLC_TB)];
    if (k < 0) {
        // the last code at or below what's next (they rise, and none is a prefix of another)
        int lo = 0, hi = v->n - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) >> 1;
            if (v->code[mid] <= peek)
                lo = mid;
            else
                hi = mid - 1;
        }
        k = lo;
        if (v->len[k] < 32 && (peek - v->code[k]) >> (32 - v->len[k])) {
            skip_bits(g, VLC_TB);
            return -1;
        }
    }
    skip_bits(g, v->len[k]);
    return v->sym[k];
}

static VLC sf_vlc, sf_rl_vlc, vec4_vlc, vec2_vlc, vec1_vlc, coef_vlc[2];
static float sin64[33];
static float * sine_win[BLOCK_SIZES];       // [i]: 2^(6 + i) long
static bool statics_ready;

// -------------------------------------------------------------------------------------- the inverse MDCT (half)
typedef struct {
    int n;                      // the MDCT's whole size (2 x its coefficients)
    float * tcos, * tsin;
    float * zr, * zi;           // n/4 complex
    float * twr, * twi;         // the FFT's
    int * rev;
} Mdct;

static void mdct_init(Mdct * m, int nbits, float scale)
{
    int n = 1 << nbits, n4 = n >> 2;
    m->n = n;
    m->tcos = malloc(sizeof(float) * n4);
    m->tsin = malloc(sizeof(float) * n4);
    m->zr = malloc(sizeof(float) * n4);
    m->zi = malloc(sizeof(float) * n4);
    m->twr = malloc(sizeof(float) * n4);
    m->twi = malloc(sizeof(float) * n4);
    m->rev = malloc(sizeof(int) * n4);
    double sc = sqrt(fabs((double)scale)), theta = 1.0 / 8 + (scale < 0 ? n4 : 0);
    for (int i = 0; i < n4; i++) {
        double a = 2 * M_PI * (i + theta) / n;
        m->tcos[i] = (float)(-cos(a) * sc);
        m->tsin[i] = (float)(-sin(a) * sc);
    }
    int b = ilog2((unsigned)n4);
    for (int i = 0; i < n4; i++) {
        int r = 0;
        for (int k = 0; k < b; k++)
            r |= ((i >> k) & 1) << (b - 1 - k);
        m->rev[i] = r;
        // e^(+2 pi i k / N): the inverse FFT's turns
        m->twr[i] = (float)cos(2 * M_PI * i / n4);
        m->twi[i] = (float)sin(2 * M_PI * i / n4);
    }
}

static void mdct_free(Mdct * m)
{
    free(m->tcos);
    free(m->tsin);
    free(m->zr);
    free(m->zi);
    free(m->twr);
    free(m->twi);
    free(m->rev);
}

// in place, input in bit-reversed order already
static void fft_inv(Mdct * m)
{
    int N = m->n >> 2;
    float * re = m->zr, * im = m->zi;
    for (int len = 2; len <= N; len <<= 1) {
        int half = len >> 1, step = N / len;
        for (int i = 0; i < N; i += len)
            for (int k = 0; k < half; k++) {
                float wr = m->twr[k * step], wi = m->twi[k * step];
                int a = i + k, b = a + half;
                float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
            }
    }
}

// FFmpeg's ff_imdct_half_c: n/2 samples out of n/2 coefficients
static void imdct_half(Mdct * m, float * out, const float * in)
{
    int n = m->n, n2 = n >> 1, n4 = n >> 2, n8 = n >> 3;
    const float * in1 = in, * in2 = in + n2 - 1;
    for (int k = 0; k < n4; k++) {
        int j = m->rev[k];
        float a = *in2, b = *in1;
        m->zr[j] = a * m->tcos[k] - b * m->tsin[k];
        m->zi[j] = a * m->tsin[k] + b * m->tcos[k];
        in1 += 2;
        in2 -= 2;
    }
    fft_inv(m);
    float * zr = m->zr, * zi = m->zi;
    for (int k = 0; k < n8; k++) {
        int p = n8 - k - 1, q = n8 + k;
        float r0 = zi[p] * m->tsin[p] - zr[p] * m->tcos[p];
        float i1 = zi[p] * m->tcos[p] + zr[p] * m->tsin[p];
        float r1 = zi[q] * m->tsin[q] - zr[q] * m->tcos[q];
        float i0 = zi[q] * m->tcos[q] + zr[q] * m->tsin[q];
        zr[p] = r0, zi[p] = i0;
        zr[q] = r1, zi[q] = i1;
    }
    for (int k = 0; k < n4; k++)
        out[2 * k] = zr[k], out[2 * k + 1] = zi[k];
}

static void statics_init(void)
{
    if (statics_ready)
        return;
    vlc_init(&sf_vlc, HUFF_SCALE_SIZE, &scale_table[0][1], 2, &scale_table[0][0], 2, 1, -60);
    vlc_init(&sf_rl_vlc, HUFF_SCALE_RL_SIZE, &scale_rl_table[0][1], 2, &scale_rl_table[0][0], 2, 1, 0);
    vlc_init(&coef_vlc[0], HUFF_COEF0_SIZE, coef0_lens, 1, coef0_syms, 2, 2, 0);
    vlc_init(&coef_vlc[1], HUFF_COEF1_SIZE, &coef1_table[0][1], 2, &coef1_table[0][0], 2, 1, 0);
    vlc_init(&vec4_vlc, HUFF_VEC4_SIZE, vec4_lens, 1, vec4_syms, 2, 2, -1);
    vlc_init(&vec2_vlc, HUFF_VEC2_SIZE, &vec2_table[0][1], 2, &vec2_table[0][0], 2, 1, -1);
    vlc_init(&vec1_vlc, HUFF_VEC1_SIZE, &vec1_table[0][1], 2, &vec1_table[0][0], 2, 1, 0);
    for (int i = 0; i < 33; i++)
        sin64[i] = (float)sin(i * M_PI / 64.0);
    for (int i = 0; i < BLOCK_SIZES; i++) {
        int n = 1 << (BLOCK_MIN_BITS + i);
        sine_win[i] = malloc(sizeof(float) * n);
        for (int k = 0; k < n; k++)
            sine_win[i][k] = sinf((float)((k + 0.5) * (M_PI / (2.0 * n))));
    }
    statics_ready = true;
}

// ----------------------------------------------------------------------------------------------- one XMA stream
typedef struct {
    int16_t prev_block_len;
    uint8_t transmit_coefs, num_subframes;
    uint16_t subframe_len[MAX_SUBFRAMES], subframe_offset[MAX_SUBFRAMES];
    uint8_t cur_subframe;
    uint16_t decoded_samples;
    uint8_t grouped;
    int quant_step;
    int8_t reuse_sf, scale_factor_step;
    int max_scale_factor;
    int saved_scale_factors[2][MAX_BANDS];
    int8_t scale_factor_idx;
    int * scale_factors;
    uint8_t table_idx;
    float * coeffs;
    uint16_t num_vec_coeffs;
    float out[BLOCK_MAX_SIZE + BLOCK_MAX_SIZE / 2];
} Chan;

typedef struct {
    uint8_t num_channels;
    int8_t transform;
    int8_t transform_band[MAX_BANDS];
    float decorrelation_matrix[WMAPRO_MAX_CHANNELS * WMAPRO_MAX_CHANNELS];
    float * channel_data[WMAPRO_MAX_CHANNELS];
} ChGrp;

typedef struct {
    uint8_t frame_data[MAX_FRAMESIZE + 64];
    PB pb;
    Mdct mdct[BLOCK_SIZES];
    float tmp[BLOCK_MAX_SIZE];
    uint32_t decode_flags;
    uint8_t len_prefix, dynamic_range_compression, bits_per_sample;
    uint16_t samples_per_frame, trim_start, trim_end, log2_frame_size;
    int8_t lfe_channel;
    uint8_t max_num_subframes, subframe_len_bits, max_subframe_len_bit;
    uint16_t min_samples_per_subframe;
    int8_t num_sfb[BLOCK_SIZES];
    int16_t sfb_offsets[BLOCK_SIZES][MAX_BANDS];
    int8_t sf_offsets[BLOCK_SIZES][BLOCK_SIZES][MAX_BANDS];
    int16_t subwoofer_cutoffs[BLOCK_SIZES];
    GB pgb;
    int next_packet_start;
    uint8_t packet_offset;
    int num_saved_bits, frame_offset, subframe_offset;
    uint8_t packet_loss, packet_done, eof_done;
    GB gb;
    int buf_bit_size;
    uint8_t drc_gain;
    int8_t skip_frame, parsed_all_subframes;
    int skip_packets;
    int16_t subframe_len;
    int8_t nb_channels, channels_for_cur_subframe;
    int8_t channel_indexes_for_cur_subframe[WMAPRO_MAX_CHANNELS];
    int8_t num_bands, transmit_num_vec_coeffs;
    int16_t * cur_sfb_offsets;
    uint8_t table_idx;
    int8_t esc_len;
    uint8_t num_chgroups;
    ChGrp chgroup[WMAPRO_MAX_CHANNELS];
    Chan channel[WMAPRO_MAX_CHANNELS];
    float frame_out[WMAPRO_MAX_CHANNELS][512];  // the frame just decoded
    bool got;
} WS;

static int get_rate(int rate)
{
    return rate > 44100 ? 48000 : rate > 32000 ? 44100 : rate > 24000 ? 32000 : 24000;
}

static bool ws_init(WS * s, int nb_channels, int rate)
{
    s->decode_flags = 0x10d6;
    s->bits_per_sample = 16;
    s->nb_channels = (int8_t)nb_channels;
    s->log2_frame_size = (uint16_t)(ilog2(PACKET) + 4);
    s->skip_frame = 1;
    s->packet_loss = 1;
    s->len_prefix = (s->decode_flags & 0x40) != 0;
    s->samples_per_frame = 512;
    int log2_max_num_subframes = (s->decode_flags & 0x38) >> 3;
    s->max_num_subframes = (uint8_t)(1 << log2_max_num_subframes);
    if (s->max_num_subframes == 16 || s->max_num_subframes == 4)
        s->max_subframe_len_bit = 1;
    s->subframe_len_bits = (uint8_t)(ilog2((unsigned)log2_max_num_subframes) + 1);
    int num_possible_block_sizes = log2_max_num_subframes + 1;
    s->min_samples_per_subframe = s->samples_per_frame / s->max_num_subframes;
    s->dynamic_range_compression = (s->decode_flags & 0x80) != 0;
    for (int i = 0; i < s->nb_channels; i++)
        s->channel[i].prev_block_len = (int16_t)s->samples_per_frame;
    s->lfe_channel = -1;
    int r = get_rate(rate);
    for (int i = 0; i < num_possible_block_sizes; i++) {
        int subframe_len = s->samples_per_frame >> i, band = 1;
        s->sfb_offsets[i][0] = 0;
        for (int x = 0; x < MAX_BANDS - 1 && s->sfb_offsets[i][band - 1] < subframe_len; x++) {
            int offset = (subframe_len * 2 * critical_freq[x]) / r + 2;
            offset &= ~3;
            if (offset > s->sfb_offsets[i][band - 1])
                s->sfb_offsets[i][band++] = (int16_t)offset;
            if (offset >= subframe_len)
                break;
        }
        s->sfb_offsets[i][band - 1] = (int16_t)subframe_len;
        s->num_sfb[i] = (int8_t)(band - 1);
        if (s->num_sfb[i] <= 0)
            return false;
    }
    for (int i = 0; i < num_possible_block_sizes; i++)
        for (int b = 0; b < s->num_sfb[i]; b++) {
            int offset = ((s->sfb_offsets[i][b] + s->sfb_offsets[i][b + 1] - 1) << i) >> 1;
            for (int x = 0; x < num_possible_block_sizes; x++) {
                int v = 0;
                while (v < MAX_BANDS - 1 && s->sfb_offsets[x][v + 1] << x < offset)
                    v++;
                s->sf_offsets[i][x][b] = (int8_t)v;
            }
        }
    for (int i = 0; i < BLOCK_SIZES; i++) {
        float scale = (float)(1.0 / (1 << (BLOCK_MIN_BITS + i - 1)) / (1ll << (s->bits_per_sample - 1)));
        mdct_init(&s->mdct[i], BLOCK_MIN_BITS + i + 1, scale);
    }
    for (int i = 0; i < num_possible_block_sizes; i++) {
        int block_size = s->samples_per_frame >> i;
        int cutoff = (int)((440 * block_size + 3LL * (rate >> 1) - 1) / rate);
        s->subwoofer_cutoffs[i] = (int16_t)(cutoff < 4 ? 4 : cutoff > block_size ? block_size : cutoff);
    }
    pb_init(&s->pb, s->frame_data, MAX_FRAMESIZE);
    return true;
}

static void ws_free(WS * s)
{
    for (int i = 0; i < BLOCK_SIZES; i++)
        mdct_free(&s->mdct[i]);
}

static int decode_subframe_length(WS * s, int offset)
{
    int frame_len_shift = 0;
    if (offset == s->samples_per_frame - s->min_samples_per_subframe)
        return s->min_samples_per_subframe;
    if (bits_left(&s->gb) < 1)
        return -1;
    if (s->max_subframe_len_bit) {
        if (get_bits1(&s->gb))
            frame_len_shift = 1 + (int)get_bits(&s->gb, s->subframe_len_bits - 1);
    } else
        frame_len_shift = (int)get_bits(&s->gb, s->subframe_len_bits);
    int subframe_len = s->samples_per_frame >> frame_len_shift;
    if (subframe_len < s->min_samples_per_subframe || subframe_len > s->samples_per_frame)
        return -1;
    return subframe_len;
}

static int decode_tilehdr(WS * s)
{
    uint16_t num_samples[WMAPRO_MAX_CHANNELS] = {0};
    uint8_t contains_subframe[WMAPRO_MAX_CHANNELS];
    int channels_for_cur_subframe = s->nb_channels, fixed_channel_layout = 0, min_channel_len = 0;
    for (int c = 0; c < s->nb_channels; c++)
        s->channel[c].num_subframes = 0;
    if (s->max_num_subframes == 1 || get_bits1(&s->gb))
        fixed_channel_layout = 1;
    do {
        int subframe_len;
        for (int c = 0; c < s->nb_channels; c++) {
            if (num_samples[c] == min_channel_len) {
                if (fixed_channel_layout || channels_for_cur_subframe == 1 ||
                    (min_channel_len == s->samples_per_frame - s->min_samples_per_subframe))
                    contains_subframe[c] = 1;
                else
                    contains_subframe[c] = (uint8_t)get_bits1(&s->gb);
            } else
                contains_subframe[c] = 0;
        }
        if ((subframe_len = decode_subframe_length(s, min_channel_len)) <= 0)
            return -1;
        min_channel_len += subframe_len;
        for (int c = 0; c < s->nb_channels; c++) {
            Chan * chan = &s->channel[c];
            if (contains_subframe[c]) {
                if (chan->num_subframes >= MAX_SUBFRAMES)
                    return -1;
                chan->subframe_len[chan->num_subframes] = (uint16_t)subframe_len;
                num_samples[c] = (uint16_t)(num_samples[c] + subframe_len);
                ++chan->num_subframes;
                if (num_samples[c] > s->samples_per_frame)
                    return -1;
            } else if (num_samples[c] <= min_channel_len) {
                if (num_samples[c] < min_channel_len) {
                    channels_for_cur_subframe = 0;
                    min_channel_len = num_samples[c];
                }
                ++channels_for_cur_subframe;
            }
        }
    } while (min_channel_len < s->samples_per_frame);
    for (int c = 0; c < s->nb_channels; c++) {
        int offset = 0;
        for (int i = 0; i < s->channel[c].num_subframes; i++) {
            s->channel[c].subframe_offset[i] = (uint16_t)offset;
            offset += s->channel[c].subframe_len[i];
        }
    }
    return 0;
}

static void decode_decorrelation_matrix(WS * s, ChGrp * chgroup)
{
    int offset = 0;
    int8_t rotation_offset[WMAPRO_MAX_CHANNELS * WMAPRO_MAX_CHANNELS];
    memset(chgroup->decorrelation_matrix, 0, sizeof(chgroup->decorrelation_matrix));
    for (int i = 0; i < chgroup->num_channels * (chgroup->num_channels - 1) >> 1; i++)
        rotation_offset[i] = (int8_t)get_bits(&s->gb, 6);
    for (int i = 0; i < chgroup->num_channels; i++)
        chgroup->decorrelation_matrix[chgroup->num_channels * i + i] = get_bits1(&s->gb) ? 1.0f : -1.0f;
    for (int i = 1; i < chgroup->num_channels; i++) {
        for (int x = 0; x < i; x++)
            for (int y = 0; y < i + 1; y++) {
                float v1 = chgroup->decorrelation_matrix[x * chgroup->num_channels + y];
                float v2 = chgroup->decorrelation_matrix[i * chgroup->num_channels + y];
                int n = rotation_offset[offset + x];
                float sinv, cosv;
                if (n < 32)
                    sinv = sin64[n], cosv = sin64[32 - n];
                else
                    sinv = sin64[64 - n], cosv = -sin64[n - 32];
                chgroup->decorrelation_matrix[y + x * chgroup->num_channels] = (v1 * sinv) - (v2 * cosv);
                chgroup->decorrelation_matrix[y + i * chgroup->num_channels] = (v1 * cosv) + (v2 * sinv);
            }
        offset += i;
    }
}

static int decode_channel_transform(WS * s)
{
    s->num_chgroups = 0;
    if (s->nb_channels > 1) {
        int remaining_channels = s->channels_for_cur_subframe;
        if (get_bits1(&s->gb))
            return -1;
        for (s->num_chgroups = 0; remaining_channels && s->num_chgroups < s->channels_for_cur_subframe; s->num_chgroups++) {
            ChGrp * chgroup = &s->chgroup[s->num_chgroups];
            float ** channel_data = chgroup->channel_data;
            chgroup->num_channels = 0;
            chgroup->transform = 0;
            if (remaining_channels > 2) {
                for (int i = 0; i < s->channels_for_cur_subframe; i++) {
                    int idx = s->channel_indexes_for_cur_subframe[i];
                    if (!s->channel[idx].grouped && get_bits1(&s->gb)) {
                        ++chgroup->num_channels;
                        s->channel[idx].grouped = 1;
                        *channel_data++ = s->channel[idx].coeffs;
                    }
                }
            } else {
                chgroup->num_channels = (uint8_t)remaining_channels;
                for (int i = 0; i < s->channels_for_cur_subframe; i++) {
                    int idx = s->channel_indexes_for_cur_subframe[i];
                    if (!s->channel[idx].grouped)
                        *channel_data++ = s->channel[idx].coeffs;
                    s->channel[idx].grouped = 1;
                }
            }
            if (chgroup->num_channels == 2) {
                if (get_bits1(&s->gb)) {
                    if (get_bits1(&s->gb))
                        return -1;
                } else {
                    chgroup->transform = 1;
                    if (s->nb_channels == 2) {
                        chgroup->decorrelation_matrix[0] = 1.0f;
                        chgroup->decorrelation_matrix[1] = -1.0f;
                        chgroup->decorrelation_matrix[2] = 1.0f;
                        chgroup->decorrelation_matrix[3] = 1.0f;
                    } else {
                        chgroup->decorrelation_matrix[0] = 0.70703125f;
                        chgroup->decorrelation_matrix[1] = -0.70703125f;
                        chgroup->decorrelation_matrix[2] = 0.70703125f;
                        chgroup->decorrelation_matrix[3] = 0.70703125f;
                    }
                }
            } else if (chgroup->num_channels > 2) {
                if (get_bits1(&s->gb)) {
                    chgroup->transform = 1;
                    if (get_bits1(&s->gb))
                        decode_decorrelation_matrix(s, chgroup);
                }
            }
            if (chgroup->transform) {
                if (!get_bits1(&s->gb)) {
                    for (int i = 0; i < s->num_bands; i++)
                        chgroup->transform_band[i] = (int8_t)get_bits1(&s->gb);
                } else
                    memset(chgroup->transform_band, 1, (size_t)s->num_bands);
            }
            remaining_channels -= chgroup->num_channels;
        }
    }
    return 0;
}

static unsigned get_large_val(GB * gb)
{
    int n_bits = 8;
    if (get_bits1(gb)) {
        n_bits += 8;
        if (get_bits1(gb)) {
            n_bits += 8;
            if (get_bits1(gb))
                n_bits += 7;
        }
    }
    return get_bits(gb, n_bits);
}

static inline float fsign(float v, unsigned neg)
{
    return neg ? -v : v;
}

static int run_level_decode(GB * gb, const VLC * vlc, const float * level_table, const uint16_t * run_table, float * ptr,
                            int offset, int num_coefs, int block_len, int frame_len_bits)
{
    const unsigned coef_mask = (unsigned)block_len - 1;
    for (; offset < num_coefs; offset++) {
        int code = get_vlc(gb, vlc);
        if (code > 1) {
            offset += run_table[code];
            unsigned neg = !get_bits1(gb);
            ptr[offset & coef_mask] = fsign(level_table[code], neg);
        } else if (code == 1) {
            break;
        } else {
            int level = (int)get_large_val(gb);
            if (get_bits1(gb)) {
                if (get_bits1(gb)) {
                    if (get_bits1(gb))
                        return -1;
                    else
                        offset += (int)get_bits(gb, frame_len_bits) + 4;
                } else
                    offset += (int)get_bits(gb, 2) + 1;
            }
            int sign = (int)get_bits1(gb) - 1;
            ptr[offset & coef_mask] = (float)((level ^ sign) - sign);
        }
    }
    return offset > num_coefs ? -1 : 0;
}

static int decode_coeffs(WS * s, int c)
{
    Chan * ci = &s->channel[c];
    int rl_mode = 0, cur_coeff = 0, num_zeros = 0;
    int vlctable = (int)get_bits1(&s->gb);
    const VLC * vlc = &coef_vlc[vlctable];
    const uint16_t * run = vlctable ? coef1_run : coef0_run;
    const float * level = vlctable ? coef1_level : coef0_level;
    while ((s->transmit_num_vec_coeffs || !rl_mode) && (cur_coeff + 3 < ci->num_vec_coeffs)) {
        float vals[4];
        int idx = get_vlc(&s->gb, &vec4_vlc);
        if (idx < 0) {
            for (int i = 0; i < 4; i += 2) {
                idx = get_vlc(&s->gb, &vec2_vlc);
                if (idx < 0) {
                    unsigned v0 = (unsigned)get_vlc(&s->gb, &vec1_vlc);
                    if (v0 == HUFF_VEC1_SIZE - 1)
                        v0 += get_large_val(&s->gb);
                    unsigned v1 = (unsigned)get_vlc(&s->gb, &vec1_vlc);
                    if (v1 == HUFF_VEC1_SIZE - 1)
                        v1 += get_large_val(&s->gb);
                    vals[i] = (float)v0;
                    vals[i + 1] = (float)v1;
                } else {
                    vals[i] = (float)(idx >> 4);
                    vals[i + 1] = (float)(idx & 0xF);
                }
            }
        } else {
            vals[0] = (float)(idx >> 12);
            vals[1] = (float)((idx >> 8) & 0xF);
            vals[2] = (float)((idx >> 4) & 0xF);
            vals[3] = (float)(idx & 0xF);
        }
        for (int i = 0; i < 4; i++) {
            if (vals[i] != 0) {
                unsigned neg = !get_bits1(&s->gb);
                ci->coeffs[cur_coeff] = fsign(vals[i], neg);
                num_zeros = 0;
            } else {
                ci->coeffs[cur_coeff] = 0;
                rl_mode |= (++num_zeros > s->subframe_len >> 8);
            }
            ++cur_coeff;
        }
    }
    if (cur_coeff < s->subframe_len) {
        memset(&ci->coeffs[cur_coeff], 0, sizeof(float) * (size_t)(s->subframe_len - cur_coeff));
        if (run_level_decode(&s->gb, vlc, level, run, ci->coeffs, cur_coeff, s->subframe_len, s->subframe_len, s->esc_len) < 0)
            return -1;
    }
    return 0;
}

static int decode_scale_factors(WS * s)
{
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        Chan * ch = &s->channel[c];
        ch->scale_factors = ch->saved_scale_factors[!ch->scale_factor_idx];
        int * sf_end = ch->scale_factors + s->num_bands;
        if (ch->reuse_sf) {
            const int8_t * sf_offsets = s->sf_offsets[s->table_idx][ch->table_idx];
            for (int b = 0; b < s->num_bands; b++)
                ch->scale_factors[b] = ch->saved_scale_factors[ch->scale_factor_idx][*sf_offsets++];
        }
        if (!ch->cur_subframe || get_bits1(&s->gb)) {
            if (!ch->reuse_sf) {
                ch->scale_factor_step = (int8_t)(get_bits(&s->gb, 2) + 1);
                int val = 45 / ch->scale_factor_step;
                for (int * sf = ch->scale_factors; sf < sf_end; sf++) {
                    val += get_vlc(&s->gb, &sf_vlc);
                    *sf = val;
                }
            } else {
                for (int k = 0; k < s->num_bands; k++) {
                    int idx = get_vlc(&s->gb, &sf_rl_vlc), skip, val, sign;
                    if (!idx) {
                        uint32_t code = get_bits(&s->gb, 14);
                        val = (int)(code >> 6);
                        sign = (int)(code & 1) - 1;
                        skip = (int)(code & 0x3f) >> 1;
                    } else if (idx == 1) {
                        break;
                    } else {
                        if (idx < 0)
                            return -1;
                        skip = scale_rl_run[idx];
                        val = scale_rl_level[idx];
                        sign = (int)get_bits1(&s->gb) - 1;
                    }
                    k += skip;
                    if (k >= s->num_bands)
                        return -1;
                    ch->scale_factors[k] += (val ^ sign) - sign;
                }
            }
            ch->scale_factor_idx = (int8_t)!ch->scale_factor_idx;
            ch->table_idx = s->table_idx;
            ch->reuse_sf = 1;
        }
        ch->max_scale_factor = ch->scale_factors[0];
        for (int * sf = ch->scale_factors + 1; sf < sf_end; sf++)
            if (*sf > ch->max_scale_factor)
                ch->max_scale_factor = *sf;
    }
    return 0;
}

static void inverse_channel_transform(WS * s)
{
    for (int i = 0; i < s->num_chgroups; i++) {
        if (!s->chgroup[i].transform)
            continue;
        float data[WMAPRO_MAX_CHANNELS];
        const int num_channels = s->chgroup[i].num_channels;
        float ** ch_data = s->chgroup[i].channel_data;
        const int8_t * tb = s->chgroup[i].transform_band;
        for (int16_t * sfb = s->cur_sfb_offsets; sfb < s->cur_sfb_offsets + s->num_bands; sfb++) {
            int end = sfb[1] < s->subframe_len ? sfb[1] : s->subframe_len;
            if (*tb++ == 1) {
                for (int y = sfb[0]; y < end; y++) {
                    const float * mat = s->chgroup[i].decorrelation_matrix;
                    for (int c = 0; c < num_channels; c++)
                        data[c] = ch_data[c][y];
                    for (int c = 0; c < num_channels; c++) {
                        float sum = 0;
                        for (int k = 0; k < num_channels; k++)
                            sum += data[k] * *mat++;
                        ch_data[c][y] = sum;
                    }
                }
            } else if (s->nb_channels == 2) {
                for (int y = sfb[0]; y < end; y++) {
                    ch_data[0][y] *= 181.0f / 128;
                    ch_data[1][y] *= 181.0f / 128;
                }
            }
        }
    }
}

static void wmapro_window(WS * s)
{
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        int winlen = s->channel[c].prev_block_len;
        float * start = s->channel[c].coeffs - (winlen >> 1);
        if (s->subframe_len < winlen) {
            start += (winlen - s->subframe_len) >> 1;
            winlen = s->subframe_len;
        }
        const float * win = sine_win[ilog2((unsigned)winlen) - BLOCK_MIN_BITS];
        int len = winlen >> 1;
        // FFmpeg's vector_fmul_window(start, start, start + len, win, len)
        float * dst = start + len;
        const float * src0 = start + len, * src1 = start + len, * w = win + len;
        for (int a = -len, b = len - 1; a < 0; a++, b--) {
            float s0 = src0[a], s1 = src1[b], wi = w[a], wj = w[b];
            dst[a] = s0 * wj - s1 * wi;
            dst[b] = s0 * wi + s1 * wj;
        }
        s->channel[c].prev_block_len = s->subframe_len;
    }
}

static int decode_subframe(WS * s)
{
    int offset = s->samples_per_frame, subframe_len = s->samples_per_frame;
    int total_samples = s->samples_per_frame * s->nb_channels, transmit_coeffs = 0;
    s->subframe_offset = bits_count(&s->gb);
    for (int i = 0; i < s->nb_channels; i++) {
        s->channel[i].grouped = 0;
        if (offset > s->channel[i].decoded_samples) {
            offset = s->channel[i].decoded_samples;
            subframe_len = s->channel[i].subframe_len[s->channel[i].cur_subframe];
        }
    }
    s->channels_for_cur_subframe = 0;
    for (int i = 0; i < s->nb_channels; i++) {
        const int cur_subframe = s->channel[i].cur_subframe;
        total_samples -= s->channel[i].decoded_samples;
        if (offset == s->channel[i].decoded_samples && subframe_len == s->channel[i].subframe_len[cur_subframe]) {
            total_samples -= s->channel[i].subframe_len[cur_subframe];
            s->channel[i].decoded_samples = (uint16_t)(s->channel[i].decoded_samples + s->channel[i].subframe_len[cur_subframe]);
            s->channel_indexes_for_cur_subframe[s->channels_for_cur_subframe] = (int8_t)i;
            ++s->channels_for_cur_subframe;
        }
    }
    if (!total_samples)
        s->parsed_all_subframes = 1;
    s->table_idx = (uint8_t)ilog2((unsigned)(s->samples_per_frame / subframe_len));
    s->num_bands = s->num_sfb[s->table_idx];
    s->cur_sfb_offsets = s->sfb_offsets[s->table_idx];
    int cur_subwoofer_cutoff = s->subwoofer_cutoffs[s->table_idx];
    offset += s->samples_per_frame >> 1;
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        s->channel[c].coeffs = &s->channel[c].out[offset];
    }
    s->subframe_len = (int16_t)subframe_len;
    s->esc_len = (int8_t)(ilog2((unsigned)(s->subframe_len - 1)) + 1);
    if (get_bits1(&s->gb)) {
        int num_fill_bits;
        if (!(num_fill_bits = (int)get_bits(&s->gb, 2))) {
            int len = (int)get_bits(&s->gb, 4);
            num_fill_bits = (int)get_bits(&s->gb, len) + 1;
        }
        if (num_fill_bits >= 0) {
            if (bits_count(&s->gb) + num_fill_bits > s->num_saved_bits)
                return -1;
            skip_bits(&s->gb, num_fill_bits);
        }
    }
    if (get_bits1(&s->gb))
        return -1;
    if (decode_channel_transform(s) < 0)
        return -1;
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if ((s->channel[c].transmit_coefs = (uint8_t)get_bits1(&s->gb)))
            transmit_coeffs = 1;
    }
    if (transmit_coeffs) {
        int quant_step = 90 * s->bits_per_sample >> 4;
        if ((s->transmit_num_vec_coeffs = (int8_t)get_bits1(&s->gb))) {
            int num_bits = ilog2((unsigned)((s->subframe_len + 3) / 4)) + 1;
            for (int i = 0; i < s->channels_for_cur_subframe; i++) {
                int c = s->channel_indexes_for_cur_subframe[i];
                int num_vec_coeffs = (int)get_bits(&s->gb, num_bits) << 2;
                if (num_vec_coeffs > s->subframe_len)
                    return -1;
                s->channel[c].num_vec_coeffs = (uint16_t)num_vec_coeffs;
            }
        } else
            for (int i = 0; i < s->channels_for_cur_subframe; i++)
                s->channel[s->channel_indexes_for_cur_subframe[i]].num_vec_coeffs = (uint16_t)s->subframe_len;
        int step = get_sbits(&s->gb, 6);
        quant_step += step;
        if (step == -32 || step == 31) {
            const int sign = (step == 31) - 1;
            int quant = 0;
            while (bits_count(&s->gb) + 5 < s->num_saved_bits && (step = (int)get_bits(&s->gb, 5)) == 31)
                quant += 31;
            quant_step += ((quant + step) ^ sign) - sign;
        }
        if (s->channels_for_cur_subframe == 1)
            s->channel[s->channel_indexes_for_cur_subframe[0]].quant_step = quant_step;
        else {
            int modifier_len = (int)get_bits(&s->gb, 3);
            for (int i = 0; i < s->channels_for_cur_subframe; i++) {
                int c = s->channel_indexes_for_cur_subframe[i];
                s->channel[c].quant_step = quant_step;
                if (get_bits1(&s->gb)) {
                    if (modifier_len)
                        s->channel[c].quant_step += (int)get_bits(&s->gb, modifier_len) + 1;
                    else
                        ++s->channel[c].quant_step;
                }
            }
        }
        if (decode_scale_factors(s) < 0)
            return -1;
    }
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if (s->channel[c].transmit_coefs && bits_count(&s->gb) < s->num_saved_bits) {
            if (decode_coeffs(s, c) < 0)
                return -1;
        } else
            memset(s->channel[c].coeffs, 0, sizeof(float) * (size_t)subframe_len);
    }
    if (transmit_coeffs) {
        Mdct * m = &s->mdct[ilog2((unsigned)subframe_len) - BLOCK_MIN_BITS];
        inverse_channel_transform(s);
        for (int i = 0; i < s->channels_for_cur_subframe; i++) {
            int c = s->channel_indexes_for_cur_subframe[i];
            const int * sf = s->channel[c].scale_factors;
            if (c == s->lfe_channel)
                memset(&s->tmp[cur_subwoofer_cutoff], 0, sizeof(float) * (size_t)(subframe_len - cur_subwoofer_cutoff));
            for (int b = 0; b < s->num_bands; b++) {
                const int end = s->cur_sfb_offsets[b + 1] < s->subframe_len ? s->cur_sfb_offsets[b + 1] : s->subframe_len;
                const int e = s->channel[c].quant_step - (s->channel[c].max_scale_factor - *sf++) * s->channel[c].scale_factor_step;
                const float quant = (float)pow(10.0, e / 20.0);
                for (int k = s->cur_sfb_offsets[b]; k < end; k++)
                    s->tmp[k] = s->channel[c].coeffs[k] * quant;
            }
            imdct_half(m, s->channel[c].coeffs, s->tmp);
        }
    }
    wmapro_window(s);
    for (int i = 0; i < s->channels_for_cur_subframe; i++) {
        int c = s->channel_indexes_for_cur_subframe[i];
        if (s->channel[c].cur_subframe >= s->channel[c].num_subframes)
            return -1;
        ++s->channel[c].cur_subframe;
    }
    return 0;
}

static int decode_frame(WS * s)
{
    GB * gb = &s->gb;
    int len = 0;
    if (s->len_prefix)
        len = (int)get_bits(gb, s->log2_frame_size);
    if (decode_tilehdr(s)) {
        s->packet_loss = 1;
        return 0;
    }
    if (s->nb_channels > 1 && get_bits1(gb)) {
        if (get_bits1(gb))
            for (int i = 0; i < s->nb_channels * s->nb_channels; i++)
                skip_bits(gb, 4);
    }
    if (s->dynamic_range_compression)
        s->drc_gain = (uint8_t)get_bits(gb, 8);
    if (get_bits1(gb)) {
        if (get_bits1(gb))
            s->trim_start = (uint16_t)get_bits(gb, ilog2((unsigned)s->samples_per_frame * 2));
        if (get_bits1(gb))
            s->trim_end = (uint16_t)get_bits(gb, ilog2((unsigned)s->samples_per_frame * 2));
    } else
        s->trim_start = s->trim_end = 0;
    s->parsed_all_subframes = 0;
    for (int i = 0; i < s->nb_channels; i++) {
        s->channel[i].decoded_samples = 0;
        s->channel[i].cur_subframe = 0;
        s->channel[i].reuse_sf = 0;
    }
    while (!s->parsed_all_subframes)
        if (decode_subframe(s) < 0) {
            s->packet_loss = 1;
            return 0;
        }
    for (int i = 0; i < s->nb_channels; i++)
        memcpy(s->frame_out[i], s->channel[i].out, sizeof(float) * s->samples_per_frame);
    for (int i = 0; i < s->nb_channels; i++)
        memcpy(&s->channel[i].out[0], &s->channel[i].out[s->samples_per_frame], sizeof(float) * s->samples_per_frame >> 1);
    if (s->skip_frame)
        s->skip_frame = 0;
    else
        s->got = true;
    if (s->len_prefix) {
        if (len != (bits_count(gb) - s->frame_offset) + 2) {
            s->packet_loss = 1;
            return 0;
        }
        skip_bits(gb, len - (bits_count(gb) - s->frame_offset) - 1);
    } else
        while (bits_count(gb) < s->num_saved_bits && get_bits1(gb) == 0) {
        }
    return (int)get_bits1(gb);
}

static int remaining_bits(WS * s, GB * gb)
{
    return s->buf_bit_size - bits_count(gb);
}

static void save_bits(WS * s, GB * gb, int len, int append)
{
    int buflen;
    if (!append) {
        s->frame_offset = bits_count(gb) & 7;
        s->num_saved_bits = s->frame_offset;
        pb_init(&s->pb, s->frame_data, MAX_FRAMESIZE);
        buflen = (s->num_saved_bits + len + 7) >> 3;
    } else
        buflen = (s->pb.bits + len + 7) >> 3;
    if (len <= 0 || buflen > MAX_FRAMESIZE) {
        s->packet_loss = 1;
        return;
    }
    s->num_saved_bits += len;
    if (!append) {
        copy_bits(&s->pb, gb->buf + (bits_count(gb) >> 3), s->num_saved_bits);
    } else {
        int align = 8 - (bits_count(gb) & 7);
        align = align < len ? align : len;
        put_bits(&s->pb, align, get_bits(gb, align));
        len -= align;
        copy_bits(&s->pb, gb->buf + (bits_count(gb) >> 3), len);
    }
    skip_bits(gb, len);
    gb_init(&s->gb, s->frame_data, s->num_saved_bits);
    skip_bits(&s->gb, s->frame_offset);
}

// one call: a packet's start (or the rest of one): the bytes it took
static int decode_packet(WS * s, const uint8_t * buf, int buf_size)
{
    GB * gb = &s->pgb;
    s->got = false;
    if (s->packet_done || s->packet_loss) {
        s->packet_done = 0;
        s->next_packet_start = buf_size - (buf_size < PACKET ? buf_size : PACKET);
        buf_size = buf_size < PACKET ? buf_size : PACKET;
        s->buf_bit_size = buf_size << 3;
        gb_init(gb, buf, buf_size * 8);
        get_bits(gb, 6);                // (XMA2: the frames in it)
        int num_bits_prev_frame = (int)get_bits(gb, s->log2_frame_size);
        skip_bits(gb, 3);
        s->skip_packets = (int)get_bits(gb, 8);
        if (num_bits_prev_frame > 0) {
            int remaining_packet_bits = s->buf_bit_size - bits_count(gb);
            if (num_bits_prev_frame >= remaining_packet_bits) {
                num_bits_prev_frame = remaining_packet_bits;
                s->packet_done = 1;
            }
            save_bits(s, gb, num_bits_prev_frame, 1);
            if (!s->packet_loss)
                decode_frame(s);
        }
        if (s->packet_loss) {
            s->num_saved_bits = 0;
            s->packet_loss = 0;
        }
    } else {
        int frame_size;
        if (buf_size < s->next_packet_start) {
            s->packet_loss = 1;
            return -1;
        }
        s->buf_bit_size = (buf_size - s->next_packet_start) << 3;
        gb_init(gb, buf, (buf_size - s->next_packet_start) * 8);
        skip_bits(gb, s->packet_offset);
        if (s->len_prefix && remaining_bits(s, gb) > s->log2_frame_size &&
            (frame_size = (int)show_bits(gb, s->log2_frame_size)) && frame_size <= remaining_bits(s, gb)) {
            save_bits(s, gb, frame_size, 0);
            if (!s->packet_loss)
                s->packet_done = (uint8_t)!decode_frame(s);
        } else if (!s->len_prefix && s->num_saved_bits > bits_count(&s->gb)) {
            s->packet_done = (uint8_t)!decode_frame(s);
        } else
            s->packet_done = 1;
    }
    if (remaining_bits(s, gb) < 0)
        s->packet_loss = 1;
    if (s->packet_done && !s->packet_loss && remaining_bits(s, gb) > 0)
        save_bits(s, gb, remaining_bits(s, gb), 0);
    s->packet_offset = (uint8_t)(bits_count(gb) & 7);
    if (s->packet_loss)
        return -1;
    return bits_count(gb) >> 3;
}

// ------------------------------------------------------------------------------------------ the streams together
struct Xma {
    WS * ws[XMA_MAX_STREAMS];
    int nstreams, channels, start[XMA_MAX_STREAMS];
    int cur;
    float * fifo[16];           // per channel (grown as one stream runs ahead of the others)
    int cap;
    int fill[XMA_MAX_STREAMS];  // samples each stream has in its channels' fifos
    int64_t out_done;
    int skip;                   // the first samples, dropped (FFmpeg's 64)
    XmaSink sink;
    void * ctx;
    int64_t total;
};

Xma * xma_open(int channels, int rate, XmaSink sink, void * ctx)
{
    if (channels < 1 || channels > 16)
        return NULL;
    statics_init();
    Xma * x = calloc(1, sizeof(Xma));
    if (!x)
        return NULL;
    x->channels = channels;
    x->nstreams = (channels + 1) / 2;
    x->sink = sink;
    x->ctx = ctx;
    x->skip = 64;
    for (int i = 0; i < x->nstreams; i++) {
        x->ws[i] = calloc(1, sizeof(WS));
        int nch = (i + 1) * 2 > channels ? 1 : 2;
        if (!x->ws[i] || !ws_init(x->ws[i], nch, rate)) {
            xma_close(x);
            return NULL;
        }
        x->start[i] = i * 2;
    }
    x->cap = FIFO;
    for (int c = 0; c < channels; c++)
        if (!(x->fifo[c] = malloc(sizeof(float) * FIFO))) {
            xma_close(x);
            return NULL;
        }
    return x;
}

void xma_close(Xma * x)
{
    if (!x)
        return;
    for (int i = 0; i < x->nstreams; i++)
        if (x->ws[i]) {
            ws_free(x->ws[i]);
            free(x->ws[i]);
        }
    for (int c = 0; c < 16; c++)
        free(x->fifo[c]);
    free(x);
}

static void push_frame(Xma * x, int st, const float * const * src, int n)
{
    WS * s = x->ws[st];
    if (x->fill[st] + n > x->cap) {
        int cap = x->cap * 2;
        for (int c = 0; c < x->channels; c++) {
            float * f = realloc(x->fifo[c], sizeof(float) * (size_t)cap);
            if (!f)
                return;
            x->fifo[c] = f;
        }
        x->cap = cap;
    }
    for (int c = 0; c < s->nb_channels; c++)
        memcpy(x->fifo[x->start[st] + c] + x->fill[st], src[c], sizeof(float) * (size_t)n);
    x->fill[st] += n;
}

// what every stream has: out to the sink (holding back keep samples)
static void drain(Xma * x, int keep)
{
    int n = x->cap;
    for (int i = 0; i < x->nstreams; i++)
        n = x->fill[i] < n ? x->fill[i] : n;
    n -= keep < n ? keep : n;
    if (n <= 0)
        return;
    int off = 0;
    if (x->skip) {
        off = x->skip < n ? x->skip : n;
        x->skip -= off;
    }
    int out = n - off;
    if (x->total > 0 && x->out_done + out > x->total)
        out = (int)(x->total - x->out_done);
    if (out > 0) {
        const float * ch[16];
        for (int c = 0; c < x->channels; c++)
            ch[c] = x->fifo[c] + off;
        x->sink(x->ctx, ch, x->channels, out);
        x->out_done += out;
    }
    for (int i = 0; i < x->nstreams; i++) {
        WS * s = x->ws[i];
        for (int c = 0; c < s->nb_channels; c++)
            memmove(x->fifo[x->start[i] + c], x->fifo[x->start[i] + c] + n, sizeof(float) * (size_t)(x->fill[i] - n));
        x->fill[i] -= n;
    }
}

static void one_packet(Xma * x, const uint8_t * p)
{
    int st = x->cur;
    WS * s = x->ws[st];
    int pos = 0;
    if (!s->eof_done)
        for (int guard = 0; guard < 16384 && pos < PACKET; guard++) {
            int r = decode_packet(s, p + pos, PACKET - pos);
            bool got = s->got;
            if (got) {
                const float * src[2] = {s->frame_out[0], s->frame_out[1]};
                push_frame(x, st, src, s->samples_per_frame);
            }
            if (r < 0 || s->packet_done || s->packet_loss || (r == 0 && !got))
                break;
            pos += r;
        }
    // the next packet's owner (FFmpeg's xma_decode_packet: the streams find theirs by their skips)
    if (s->skip_packets != 0) {
        int min = x->ws[0]->skip_packets, who = 0;
        for (int i = 1; i < x->nstreams; i++)
            if (x->ws[i]->skip_packets < min)
                min = x->ws[i]->skip_packets, who = i;
        x->cur = who;
    }
    for (int i = 0; i < x->nstreams; i++)
        x->ws[i]->skip_packets = x->ws[i]->skip_packets > 0 ? x->ws[i]->skip_packets - 1 : 0;
    drain(x, 4096);
}

void xma_feed(Xma * x, const uint8_t * data, int bytes)
{
    for (int at = 0; at + PACKET <= bytes; at += PACKET)
        one_packet(x, data + at);
}

void xma_finish(Xma * x, int64_t total)
{
    x->total = total;
    // each stream's last half frame
    for (int i = 0; i < x->nstreams; i++) {
        WS * s = x->ws[i];
        if (s->eof_done)
            continue;
        static float tail[2][512];
        memset(tail, 0, sizeof(tail));
        for (int c = 0; c < s->nb_channels; c++)
            memcpy(tail[c], s->channel[c].out, sizeof(float) * (s->samples_per_frame >> 1));
        const float * src[2] = {tail[0], tail[1]};
        push_frame(x, i, src, s->samples_per_frame);
        s->eof_done = 1;
    }
    drain(x, 0);
}
