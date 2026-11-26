/*
 * The 16-bit transfer curve of Apple's libOpenEXR.dylib (its openEXRGamma16 lookup table): the
 * OpenEXR exrdisplay tone curve with exposure 0, defog 0, knee from 2^0 to 2^5 and gamma 0.4545,
 * scaled to 16 bits, evaluated in double precision in the original's order of operations.
 */
#include <math.h>
#include <stdint.h>

static double knee(double x, double f)
{
    return log(x * f + 1.0) / f;
}

/* The knee curvature that maps kneeHigh - kneeLow onto 2^3.5 - kneeLow. */
static double kneeFactor(double x, double y)
{
    double f0 = 0.0, f1 = 1.0;
    while (knee(x, f1) > y) {
        f0 = f1;
        f1 = f1 + f1;
    }
    for (int i = 0; i < 30; i++) {
        double f2 = (f0 + f1) * 0.5;
        if (knee(x, f2) < y)
            f1 = f2;
        else
            f0 = f2;
    }
    return (f0 + f1) * 0.5;
}

static uint16_t gammaOf(double h)
{
    const double defog = 0.0, exposure = 0.0, kneeLow = 0.0, kneeHigh = 5.0;
    double x = h - defog;
    x = 0.0 > x ? 0.0 : x;
    x *= exp2(exposure + 2.47393);
    double kl = exp2(kneeLow);
    if (x > kl) {
        double y = 11.313708498984761 - kl; /* 2^3.5 */
        double f = kneeFactor(exp2(kneeHigh) - kl, y);
        x = kl + log((x - kl) * f + 1.0) / f;
    }
    double v = pow(x, (double)0.4545f) * 256.0 * (double)84.66f;
    v = 65535.0 < v ? 65535.0 : v;
    return 0.0 <= v ? (uint16_t)(int)v : 0;
}

static float halfToFloat(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000) << 16, exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff, bits;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;
        } else {
            exponent = 127 - 15 + 1;
            while (!(mantissa & 0x400)) {
                mantissa <<= 1;
                exponent--;
            }
            bits = sign | exponent << 23 | (mantissa & 0x3ff) << 13;
        }
    } else if (exponent == 31) {
        bits = sign | 0x7f800000 | mantissa << 13;
    } else {
        bits = sign | (exponent + 127 - 15) << 23 | mantissa << 13;
    }
    union { uint32_t u; float f; } v = { bits };
    return v.f;
}

/* Negative values map to 0 and infinities and NaNs to 65535, as in the original table. */
uint16_t IIOPlusOpenEXRGamma16(uint16_t half)
{
    if (half & 0x8000)
        return 0;
    if (half >= 0x7c00)
        return 0xffff;
    return gammaOf((double)halfToFloat(half));
}
