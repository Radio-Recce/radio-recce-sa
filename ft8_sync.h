#pragma once
/* No dependencies on the handheld or USB stack.
 * d[i] contains the signed change between adjacent 80 ms dwell averages,
 * polarity corrected for alternating filter slopes, in quarter dB.
 * Return the 1-based search offset (index in d) or zero for no match.
 */
#include <stdint.h>

static inline int zs405_ft8_sync(const int8_t d[179])
{
    static const int8_t costas[7] = {0, -2, 1, -3, 3, 2, -1};
    for (int start = 1; start <= 16; ++start) {
        int sign = 0;
        int group;
        for (group = 0; group < 3; ++group) {
            int sum = 0, squares = 0, dot = 0;
            for (int j = 0; j < 7; ++j) {
                int x = d[start + 72 * group + 2 * j];
                sum += x;
                squares += x * x;
                dot += x * costas[j];
            }
            /* r^2 >= .85^2, with nontrivial contrast and consistent polarity.
             * All products fit int32 even for inputs at the int8 limits. */
            if ((dot > -28 && dot < 28) ||
                100 * dot * dot < 289 * (7 * squares - sum * sum))
                break;
            if (group && (dot < 0) != sign)
                break;
            sign = dot < 0;
        }
        if (group == 3)
            return start;
    }
    return 0;
}
