#ifndef FOURIER_VOICE_LEVEL_H
#define FOURIER_VOICE_LEVEL_H

#include <math.h>

/* Eight octaves below full scale to full scale, fixed independently
 * of the spectral window. Silence never lights a pixel. */
static unsigned int voice_peak_width(float peak)
{
    if (!(peak > 0x1p-8f)) return 0U;
    if (peak >= 1.0f) return 92U;
    return (unsigned int)(92.5f + 11.5f * log2f(peak));
}

#endif
