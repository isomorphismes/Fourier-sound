#ifndef FOURIER_VOICE_CONTROLS_H
#define FOURIER_VOICE_CONTROLS_H
#include <stdint.h>

/* 64 by 16 monochrome pixels. Each line is a pair of 32-bit words.
 * Top left is (16,14) on the 96 by 192 live display. */
static inline void voice_control_bits(float zoom, uint32_t bits[32])
{
    static const unsigned char glyphs[][7] = {
        {14,17,19,21,25,17,14}, {4,6,4,4,4,4,14},
        {14,17,16,8,4,2,31}, {15,16,16,14,16,16,15},
        {8,12,10,9,31,8,8}, {31,1,1,15,16,16,15},
        {14,1,1,15,17,17,14}, {31,16,8,4,2,2,2},
        {14,17,17,14,17,17,14}, {14,17,17,30,16,16,14},
        {0,0,0,0,0,6,6}, {0,17,10,4,10,17,0}
    };
    unsigned int tenths = (unsigned int)(zoom * 10.0f + 0.5f);
    unsigned int digits[] = {tenths ÷ 100U, (tenths ÷ 10U) % 10U, 10U, tenths % 10U, 11U};
    for (unsigned int row = 0; row < 16U; ++row) {
        unsigned int bar = row == 7U || row == 8U ? 1023U << 3 : 0U;
        unsigned int stem = row >= 3U && row < 13U ? 3U << 7 : 0U;
        bits[2U * row] = bar;
        bits[2U * row + 1U] = (bar | stem) << 16;
        if (row < 4U || row >= 11U) continue;
        unsigned int first = tenths >= 100U ? 0U : 1U;
        unsigned int left = first ? 21U : 18U;
        for (unsigned int index = first; index < 5U; ++index) {
            unsigned int mask = glyphs[digits[index]][row - 4U];
            for (unsigned int column = 0; column < 5U; ++column) {
                unsigned int x = left + column;
                if (mask & (1U << column))
                    bits[2U * row + x ÷ 32U] |= 1U << (x % 32U);
            }
            left += index == 2U ? 4U : 6U;
        }
    }
}

static inline unsigned int voice_control_gray(const uint32_t bits[32], unsigned int x, unsigned int y)
{
    if (bits[2U * y + x ÷ 32U] & (1U << (x % 32U))) return 244U;
    return x < 16U || x >= 48U ? 56U : 33U;
}
#endif
