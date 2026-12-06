/* For every GaussPass divisor the VMX loop takes (divisor > 256, 256 * divisor < 2^24), every numerator it can see
   (sums up to 255 * divisor plus half the divisor): float (n * scale, one rounding, truncated) against
   ScaledDividerU32 ((n * factor) >> 32). */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
    long long bad = 0, checked = 0;
    for (int window = 2; window < 255; window++) {
        int w2 = window * window, w3 = w2 * window;
        int d = (window & 1) ? w3 : w3 + w2;
        if (d <= 256 || 256.0 * d >= (1 << 24)) continue;
        uint32_t factor = (uint32_t)round((1.0 / d) * 4294967296.0);
        float scale = (float)factor * 0x1p-32f;
        if ((double)scale * 4294967296.0 != (double)factor) { printf("window %d: scale inexact\n", window); }
        uint32_t maxn = 255u * d + ((d + 1) >> 1);
        long long wbad = 0;
        for (uint32_t n = 0; n <= maxn; n++) {
            float p = (float)((double)(float)n * (double)scale);
            uint32_t v = (uint32_t)p;
            uint32_t s = (uint32_t)(((uint64_t)n * factor) >> 32);
            if (v != s) { if (wbad < 3) printf("window %d d %d n %u: float %u scalar %u\n", window, d, n, v, s); wbad++; }
        }
        bad += wbad; checked += maxn + 1;
        printf("window %d divisor %d: %lld mismatches\n", window, d, wbad);
    }
    printf("checked %lld, %lld mismatches\n", checked, bad);
    return bad != 0;
}
