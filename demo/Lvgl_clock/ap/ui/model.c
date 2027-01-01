// SPDX-License-Identifier: MIT
#include "shore_ui.h"
#include <math.h>

/* Two unequal high tides. Extrema are exactly at offset + n * 360.
 * This keeps the chart, skip buttons and playback on the same time base. */
static const int offset[] = {120, 270, 35};
static const int amplitude[] = {116, 87, 132};
int shore_level_cm(unsigned minute, unsigned bay)
{
    int b = bay % 3;
    float p = ((int)(minute % 1440) - offset[b]) * (6.28318530718f / 1440.f);
    float c = cosf(p);
    return (int)(161.5f + amplitude[b] * (2 * c * c - 1) + 18 * c * c * c);
}
unsigned shore_extreme(unsigned minute, unsigned bay, int direction)
{
    int t = minute % 1440, first = offset[bay % 3];
    int past = (t + 1440 - first) % 360;
    int delta = direction < 0 ? -(past ? past : 360) : 360 - past;
    return (t + delta + 1440) % 1440;
}
