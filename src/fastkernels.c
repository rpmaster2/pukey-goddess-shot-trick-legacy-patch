// Hand-optimized replacements for hot functions that use POPCNT.
// SSSE3 is enabled per-function via target attribute (Core 2 Q9400 supports SSSE3/SSE4.1).
#include <stdint.h>
#include <tmmintrin.h>

static const uint8_t POPLUT[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};

// NOTE: pshufb zeroes output bytes whose index byte has bit7 set, so each byte
// must be split into low/high nibbles before the table lookup.
__attribute__((target("ssse3")))
static inline uint32_t pc32(uint32_t x, const __m128i lut, const __m128i m0f, const __m128i zero) {
    __m128i v = _mm_cvtsi32_si128((int)x);
    __m128i lo = _mm_and_si128(v, m0f);
    __m128i hi = _mm_and_si128(_mm_srli_epi16(v, 4), m0f);
    __m128i c = _mm_add_epi8(_mm_shuffle_epi8(lut, lo), _mm_shuffle_epi8(lut, hi));
    c = _mm_sad_epu8(c, zero);
    return (uint32_t)_mm_cvtsi128_si32(c);
}

// Replacement for exe RVA 0x3E75B80:
//   uint32_t f(struct { uint8_t *ptr; int32_t count; } *a);
// Counts set bits in up to 32 uint16 words per 32-byte block; the number of
// valid words is popcount(dword at block+0x10).
__attribute__((visibility("hidden"), target("ssse3")))
uint32_t fast_count_3e75b80(const void *arr) {
    const uint8_t *p = *(const uint8_t *const *)arr;
    int32_t n = *(const int32_t *)((const uint8_t *)arr + 8);
    const uint8_t *end = p + (int64_t)n * 32;
    const __m128i lut = _mm_loadu_si128((const __m128i *)POPLUT);
    const __m128i m0f = _mm_set1_epi8(0x0F);
    const __m128i zero = _mm_setzero_si128();
    uint32_t sum = 0;
    while (p != end) {
        uint32_t mask = *(const uint32_t *)(p + 0x10);
        int k = (int)pc32(mask, lut, m0f, zero);
        const uint16_t *w = *(const uint16_t *const *)p;
        for (int i = 0; i < k; i++) sum += pc32((uint32_t)w[i], lut, m0f, zero);
        p += 32;
    }
    return sum;
}
