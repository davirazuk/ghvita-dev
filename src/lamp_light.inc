// The show's lamps on a venue's corners, eight corners at a time (band3d.c's venue3d_lamps). A corner's colour is its painted light by what light there is:
// the show's own on everything, and each lamp's, as much of it as reaches the corner; past full light only a quarter of the rest counts (lamps over lamps,
// or a stage is one white floor); and the room's ambient on the surface's own colour. The same to the bit whichever way it's worked out (GHV_LAMPCHK).
//   out   n corners' colours, room for n rounded up to 8
//   l     the painted light: three planes of `stride` bytes, red, green, blue
//   w     which plane each lamp's reach is (0..255), k of them
//   am    how much of the ambient each corner takes, 128 all of it
//   col   each lamp's light, 64 full (to 255: four times that)
//   every the light on everything, 64 * 255 full
//   amb   the ambient light, 255 full
enum { LAMP_FULL = 64 * 255 };

static void lamp_corners_plain(uint32_t * out, int n, const uint8_t * l, int stride, const uint8_t * const * w, int k, const uint8_t * am, const uint8_t (*col)[3],
                               const uint16_t every[3], const uint8_t amb[3], uint32_t alpha)
{
    for (int i = 0; i < n; i++) {
        uint32_t c4 = alpha << 24;
        for (int c = 0; c < 3; c++) {
            uint32_t by = every[c];
            for (int j = 0; j < k; j++) {
                by += (uint32_t)col[j][c] * w[j][i];
                by = by > 65535 ? 65535 : by;
            }
            by = by > LAMP_FULL ? LAMP_FULL + ((by - LAMP_FULL) >> 2) : by;
            const uint32_t x = (l[c * stride + i] * (by >> 1) >> 8 >> 5) + ((uint32_t)amb[c] * am[i] >> 7);
            c4 |= (x > 255 ? 255 : x) << (8 * c);
        }
        out[i] = c4;
    }
}

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
static void lamp_corners(uint32_t * out, int n, const uint8_t * l, int stride, const uint8_t * const * w, int k, const uint8_t * am, const uint8_t (*col)[3],
                         const uint16_t every[3], const uint8_t amb[3], uint32_t alpha)
{
    const uint16x8_t full = vdupq_n_u16(LAMP_FULL);
    uint8x8x4_t o;
    o.val[3] = vdup_n_u8((uint8_t)alpha);
    for (int i = 0; i < n; i += 8) {
        const uint8x8_t a = vld1_u8(am + i);
        for (int c = 0; c < 3; c++) {
            uint16x8_t by = vdupq_n_u16(every[c]);
            for (int j = 0; j < k; j++)
                by = vqaddq_u16(by, vmull_u8(vld1_u8(w[j] + i), vdup_n_u8(col[j][c])));
            by = vaddq_u16(vminq_u16(by, full), vshrq_n_u16(vqsubq_u16(by, full), 2));
            const int16x8_t p = vreinterpretq_s16_u16(vshll_n_u8(vld1_u8(l + c * stride + i), 7));
            const uint16x8_t x = vshrq_n_u16(vreinterpretq_u16_s16(vqdmulhq_s16(p, vreinterpretq_s16_u16(vshrq_n_u16(by, 1)))), 5);
            o.val[c] = vqmovn_u16(vaddq_u16(x, vshrq_n_u16(vmull_u8(a, vdup_n_u8(amb[c])), 7)));
        }
        vst4_u8((uint8_t *)(out + i), o);
    }
}
#elif defined(__SSE2__)
#include <emmintrin.h>
static void lamp_corners(uint32_t * out, int n, const uint8_t * l, int stride, const uint8_t * const * w, int k, const uint8_t * am, const uint8_t (*col)[3],
                         const uint16_t every[3], const uint8_t amb[3], uint32_t alpha)
{
    const __m128i zero = _mm_setzero_si128(), full = _mm_set1_epi16(LAMP_FULL), al = _mm_set1_epi8((char)alpha);
#define LOAD8(p) _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(p)), zero)
    for (int i = 0; i < n; i += 8) {
        const __m128i a = LOAD8(am + i);
        __m128i o[3];
        for (int c = 0; c < 3; c++) {
            __m128i by = _mm_set1_epi16((short)every[c]);
            for (int j = 0; j < k; j++)
                by = _mm_adds_epu16(by, _mm_mullo_epi16(LOAD8(w[j] + i), _mm_set1_epi16(col[j][c])));
            const __m128i over = _mm_subs_epu16(by, full);
            by = _mm_add_epi16(_mm_sub_epi16(by, over), _mm_srli_epi16(over, 2));
            const __m128i x = _mm_srli_epi16(_mm_mulhi_epu16(_mm_slli_epi16(LOAD8(l + c * stride + i), 8), _mm_srli_epi16(by, 1)), 5);
            o[c] = _mm_add_epi16(x, _mm_srli_epi16(_mm_mullo_epi16(a, _mm_set1_epi16(amb[c])), 7));
        }
        const __m128i rg = _mm_unpacklo_epi8(_mm_packus_epi16(o[0], o[0]), _mm_packus_epi16(o[1], o[1])), ba = _mm_unpacklo_epi8(_mm_packus_epi16(o[2], o[2]), al);
        _mm_storeu_si128((__m128i *)(out + i), _mm_unpacklo_epi16(rg, ba));
        _mm_storeu_si128((__m128i *)(out + i + 4), _mm_unpackhi_epi16(rg, ba));
    }
#undef LOAD8
}
#else
#define lamp_corners lamp_corners_plain
#endif
