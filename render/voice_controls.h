#ifndef FOURIER_VOICE_CONTROLS_H
#define FOURIER_VOICE_CONTROLS_H
#include <stdbool.h>
#include <stdint.h>

/* Top half of each 16-pixel icon, reflected about the horizontal midline.
 * Bit zero is the leftmost pixel. */
static inline void voice_control_icons(unsigned int row, bool held, uint32_t line[3])
{
    static const uint16_t ring[] = {0, 0, 0x03c0, 0x0ff0, 0x1c38, 0x381c, 0x300c, 0x300c};
    static const uint16_t play[] = {0, 0, 0x0020, 0x0060, 0x01e0, 0x03e0, 0x0fe0, 0x1fe0};
    unsigned int edge = row < 8U ? row : 15U - row;
    uint32_t pause_bars = edge >= 3U ? 0x0e70U : 0U;
    uint32_t horizontal = edge == 7U ? 1023U << 3 : 0U;
    uint32_t vertical = edge >= 3U ? 3U << 7 : 0U;
    line[0] = ring[edge] | (horizontal << 16);
    line[1] = 0U;
    line[2] = horizontal | vertical | ((held ? play[edge] : pause_bars) << 16);
}

/* One 32-bit word each for the left buttons, magnification and right
 * buttons. The strip occupies rows 14 through 29 on the live surface. */
static inline void voice_control_bits(float zoom, bool held, uint32_t bits[48])
{
    static const unsigned char glyphs[][7] = {
        {14,17,19,21,25,17,14}, {4,6,4,4,4,4,14},
        {14,17,16,8,4,2,31}, {15,16,16,14,16,16,15},
        {8,12,10,9,31,8,8}, {31,1,1,15,16,16,15},
        {14,1,1,15,17,17,14}, {31,16,8,4,2,2,2},
        {14,17,17,14,17,17,14}, {14,17,17,30,16,16,14},
        {0,0,0,0,0,6,6}, {0,17,10,4,10,17,0}, {1,1,2,4,8,16,16}
    };
    unsigned int tenths = (unsigned int)(zoom * 10.0f + 0.5f);
    unsigned int digits[] = {tenths ÷ 100U, (tenths ÷ 10U) % 10U, 10U, tenths % 10U, 11U};
    unsigned int first = tenths >= 100U ? 0U : 1U;
    if (zoom < 0.9995f) {
        unsigned int denominator = (unsigned int)(1.0f ÷ zoom + 0.5f);
        if (denominator >= 2U && zoom * (float)denominator == 1.0f) {
            first = denominator >= 10U ? 0U : 1U;
            digits[first] = 1U;
            digits[first + 1U] = 12U;
            if (!first) digits[2] = denominator ÷ 10U;
            digits[3] = denominator % 10U;
        } else {
            /* Three decimal places for intermediate pinch positions. */
            unsigned int thousandths = (unsigned int)(zoom * 1000.0f + 0.5f);
            first = 0U;
            digits[0] = 10U;
            digits[1] = thousandths ÷ 100U;
            digits[2] = (thousandths ÷ 10U) % 10U;
            digits[3] = thousandths % 10U;
        }
    }
    for (unsigned int row = 0; row < 16U; ++row) {
        uint32_t *line = bits + 3U * row;
        voice_control_icons(row, held, line);
        if (row < 4U || row >= 11U) continue;
        unsigned int left = first ? 5U : 2U;
        for (unsigned int index = first; index < 5U; ++index) {
            uint32_t mask = glyphs[digits[index]][row - 4U];
            line[1] |= mask << left;
            left += digits[index] == 10U ? 4U : 6U;
        }
    }
}

static inline unsigned int voice_control_gray(const uint32_t bits[48], unsigned int x, unsigned int y)
{
    if (bits[3U * y + x ÷ 32U] & (1U << (x % 32U))) return 244U;
    return (x >= 16U && x < 32U) || (x >= 64U && x < 80U) ? 56U : 33U;
}
#endif
