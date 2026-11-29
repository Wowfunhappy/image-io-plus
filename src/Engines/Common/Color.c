/*
 * Colour spaces for decoded images.
 *
 * Embedded ICC profiles are structurally validated (header, tag table, tag extents) before
 * ColorSync sees them. ITU-T H.273 code points (AVIF, HEIF, JPEG XL enums) become ICC v2 matrix/TRC
 * profiles built here: primaries are adapted to D50 with the Bradford transform and the transfer
 * function is a 4096-entry curve. PQ and HLG are mapped to SDR at a 203 cd/m2 reference white with
 * highlights clipped, which is how a 10.9 display can show them.
 */
#include "EngineSupport.h"
#include "../../Common/ICCProfile.h"

#include <dispatch/dispatch.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

CGColorSpaceRef IIOPlusSRGBColorSpace(void)
{
    static CGColorSpaceRef space;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); });
    return space;
}

CGColorSpaceRef IIOPlusGrayColorSpace(void)
{
    static CGColorSpaceRef space;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ space = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2); });
    return space;
}

CGColorSpaceRef IIOPlusColorSpaceFromICCModel(const uint8_t *profile, size_t length,
                                              IIOPlusICCColorSpace expected)
{
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, profile, (CFIndex)length);
    CFStringRef system = data ? IIOPlusICCSystemProfileName(data) : NULL;
    if (system) { /* the system's own space, as ImageIO uses for these exact profiles */
        CGColorSpaceRef space = CGColorSpaceCreateWithName(system);
        CFRelease(data);
        if (space && CGColorSpaceGetNumberOfComponents(space) ==
                     (expected == IIOPlusICCGray ? 1u : expected == IIOPlusICCCMYK ? 4u : 3u))
            return space;
        if (space)
            CGColorSpaceRelease(space);
        return NULL;
    }
    IIOPlusICCColorSpace color = IIOPlusICCUnknown;
    CFDataRef clean = data ? IIOPlusICCSanitize(data, &color, NULL, 0) : NULL;
    if (data)
        CFRelease(data);
    if (!clean || color != expected) {
        if (clean)
            CFRelease(clean);
        return NULL;
    }
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(clean);
    CFRelease(clean);
    if (!provider)
        return NULL;
    size_t components = expected == IIOPlusICCGray ? 1 : expected == IIOPlusICCCMYK ? 4 : 3;
    CGColorSpaceRef alternate = NULL;
    bool releaseAlternate = false;
    if (expected == IIOPlusICCGray)
        alternate = IIOPlusGrayColorSpace();
    else if (expected == IIOPlusICCCMYK) {
        alternate = CGColorSpaceCreateDeviceCMYK();
        releaseAlternate = true;
    } else if (expected == IIOPlusICCLab) {
        const CGFloat white[] = { 0.9642, 1.0, 0.8249 };
        const CGFloat black[] = { 0, 0, 0 };
        const CGFloat range[] = { -128, 127, -128, 127 };
        alternate = CGColorSpaceCreateLab(white, black, range);
        releaseAlternate = true;
    } else
        alternate = IIOPlusSRGBColorSpace();
    CGColorSpaceRef space = CGColorSpaceCreateICCBased(components, NULL, provider, alternate);
    if (releaseAlternate && alternate)
        CGColorSpaceRelease(alternate);
    CGDataProviderRelease(provider);
    return space;
}

CGColorSpaceRef IIOPlusColorSpaceFromICC(const uint8_t *profile, size_t length, bool gray)
{
    return IIOPlusColorSpaceFromICCModel(profile, length,
                                         gray ? IIOPlusICCGray : IIOPlusICCRGB);
}

/* ---- H.273 ------------------------------------------------------------------------------------ */

typedef struct Primaries { double rx, ry, gx, gy, bx, by, wx, wy; } Primaries;

static bool primariesFor(int code, Primaries *p)
{
    switch (code) {
    case 1: *p = (Primaries){ 0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290 }; return true; /* BT.709 */
    case 9: *p = (Primaries){ 0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290 }; return true; /* BT.2020 */
    case 11: *p = (Primaries){ 0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3140, 0.3510 }; return true; /* DCI-P3 */
    case 12: *p = (Primaries){ 0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290 }; return true; /* Display P3 */
    case 5: *p = (Primaries){ 0.640, 0.330, 0.290, 0.600, 0.150, 0.060, 0.3127, 0.3290 }; return true; /* BT.601 625 */
    case 6: *p = (Primaries){ 0.630, 0.340, 0.310, 0.595, 0.155, 0.070, 0.3127, 0.3290 }; return true; /* BT.601 525 */
    default: return false;
    }
}

static double srgbToLinear(double v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }

static double bt709ToLinear(double v) { return v < 0.081 ? v / 4.5 : pow((v + 0.099) / 1.099, 1.0 / 0.45); }

static double pqToSDR(double v)
{
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32,
                 c3 = 2392.0 / 4096 * 32;
    double p = pow(v, 1 / m2);
    double nits = 10000 * pow(fmax(p - c1, 0) / (c2 - c3 * p), 1 / m1);
    return fmin(nits / 203.0, 1.0);
}

static double hlgToSDR(double v)
{
    const double a = 0.17883277, b = 0.28466892, c = 0.55991073;
    double scene = v <= 0.5 ? v * v / 3 : (exp((v - c) / a) + b) / 12;
    double display = 1000 * pow(scene, 1.2); /* OOTF, 1000 cd/m2 display, system gamma 1.2 */
    return fmin(display / 203.0, 1.0);
}

/* Linear light for H.273 transfer `code`, or NULL when unsupported. */
static double (*transferFor(int code))(double)
{
    switch (code) {
    case 13: return srgbToLinear;
    case 1: case 6: case 14: case 15: return bt709ToLinear;
    case 16: return pqToSDR;
    case 18: return hlgToSDR;
    default: return NULL;
    }
}

static double linearTransfer(double v) { return v; }
static double gamma22(double v) { return pow(v, 2.2); }
static double gamma28(double v) { return pow(v, 2.8); }

static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void putS15(uint8_t *p, double v) { put32(p, (uint32_t)(int32_t)lround(v * 65536.0)); }

static void mat3Invert(const double m[9], double r[9])
{
    double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
                 m[2] * (m[3] * m[7] - m[4] * m[6]);
    r[0] = (m[4] * m[8] - m[5] * m[7]) / det; r[1] = (m[2] * m[7] - m[1] * m[8]) / det; r[2] = (m[1] * m[5] - m[2] * m[4]) / det;
    r[3] = (m[5] * m[6] - m[3] * m[8]) / det; r[4] = (m[0] * m[8] - m[2] * m[6]) / det; r[5] = (m[2] * m[3] - m[0] * m[5]) / det;
    r[6] = (m[3] * m[7] - m[4] * m[6]) / det; r[7] = (m[1] * m[6] - m[0] * m[7]) / det; r[8] = (m[0] * m[4] - m[1] * m[3]) / det;
}

static void mat3Mul(const double a[9], const double b[9], double r[9])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
}

/* RGB -> XYZ(D50) columns for the primaries, via the Bradford adaptation from the white point. */
static void colorantsD50(const Primaries *p, double out[9])
{
    double xyz[9] = { p->rx / p->ry, p->gx / p->gy, p->bx / p->by,
                      1, 1, 1,
                      (1 - p->rx - p->ry) / p->ry, (1 - p->gx - p->gy) / p->gy, (1 - p->bx - p->by) / p->by };
    double inv[9];
    mat3Invert(xyz, inv);
    double W[3] = { p->wx / p->wy, 1, (1 - p->wx - p->wy) / p->wy };
    double S[3];
    for (int i = 0; i < 3; i++)
        S[i] = inv[i * 3] * W[0] + inv[i * 3 + 1] * W[1] + inv[i * 3 + 2] * W[2];
    double M[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            M[i * 3 + j] = xyz[i * 3 + j] * S[j];

    static const double bradford[9] = { 0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296 };
    double bradfordInv[9];
    mat3Invert(bradford, bradfordInv);
    const double D50[3] = { 0.9642, 1.0, 0.8249 };
    double srcCone[3], dstCone[3];
    for (int i = 0; i < 3; i++) {
        srcCone[i] = bradford[i * 3] * W[0] + bradford[i * 3 + 1] * W[1] + bradford[i * 3 + 2] * W[2];
        dstCone[i] = bradford[i * 3] * D50[0] + bradford[i * 3 + 1] * D50[1] + bradford[i * 3 + 2] * D50[2];
    }
    double scale[9] = { dstCone[0] / srcCone[0], 0, 0, 0, dstCone[1] / srcCone[1], 0, 0, 0, dstCone[2] / srcCone[2] };
    double t[9], adapt[9];
    mat3Mul(scale, bradford, t);
    mat3Mul(bradfordInv, t, adapt);
    mat3Mul(adapt, M, out);
}

#define CURVE_POINTS 4096

/* An ICC v2 display profile: matrix/TRC for RGB, TRC only for gray. */
static CFDataRef buildProfile(const Primaries *primaries, double (*transfer)(double), bool gray, const char *description)
{
    size_t descLength = strlen(description) + 1;
    size_t descSize = 12 + descLength + 4 + 4 + 2 + 1 + 67; /* textDescriptionType with empty Unicode and ScriptCode parts */
    size_t curvSize = 12 + CURVE_POINTS * 2;
    size_t tagCount = gray ? 3 : 8; /* desc, wtpt and kTRC; or desc, wtpt, r/g/bXYZ and r/g/bTRC */
    size_t offset = 128 + 4 + tagCount * 12;
    size_t descOffset = offset; offset += (descSize + 3) & ~3u;
    size_t wtptOffset = offset; offset += 20;
    size_t curvOffset = offset; offset += (curvSize + 3) & ~3u;
    size_t xyzOffset = offset; if (!gray) offset += 3 * 20;
    size_t length = offset;

    uint8_t *p = calloc(1, length);
    if (!p)
        return NULL;
    put32(p, (uint32_t)length);
    memcpy(p + 4, "appl", 4);
    put32(p + 8, 0x02100000);
    memcpy(p + 12, "mntr", 4);
    memcpy(p + 16, gray ? "GRAY" : "RGB ", 4);
    memcpy(p + 20, "XYZ ", 4);
    put16(p + 24, 2026); put16(p + 26, 1); put16(p + 28, 1);
    memcpy(p + 36, "acsp", 4);
    memcpy(p + 40, "APPL", 4);
    putS15(p + 68, 0.9642); putS15(p + 72, 1.0); putS15(p + 76, 0.8249);

    uint8_t *tag = p + 132;
    put32(p + 128, (uint32_t)tagCount);
#define TAG(sig, off, size) do { memcpy(tag, sig, 4); put32(tag + 4, (uint32_t)(off)); put32(tag + 8, (uint32_t)(size)); tag += 12; } while (0)
    TAG("desc", descOffset, descSize);
    TAG("wtpt", wtptOffset, 20);
    if (gray) {
        TAG("kTRC", curvOffset, curvSize);
    } else {
        TAG("rXYZ", xyzOffset, 20);
        TAG("gXYZ", xyzOffset + 20, 20);
        TAG("bXYZ", xyzOffset + 40, 20);
        TAG("rTRC", curvOffset, curvSize);
        TAG("gTRC", curvOffset, curvSize);
        TAG("bTRC", curvOffset, curvSize);
    }
#undef TAG
    memcpy(p + descOffset, "desc", 4);
    put32(p + descOffset + 8, (uint32_t)descLength);
    memcpy(p + descOffset + 12, description, descLength);

    memcpy(p + wtptOffset, "XYZ ", 4);
    putS15(p + wtptOffset + 8, 0.9642); putS15(p + wtptOffset + 12, 1.0); putS15(p + wtptOffset + 16, 0.8249);

    memcpy(p + curvOffset, "curv", 4);
    put32(p + curvOffset + 8, CURVE_POINTS);
    for (int i = 0; i < CURVE_POINTS; i++) {
        double v = transfer((double)i / (CURVE_POINTS - 1));
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        put16(p + curvOffset + 12 + i * 2, (uint32_t)lround(v * 65535));
    }

    if (!gray) {
        double m[9];
        colorantsD50(primaries, m);
        for (int c = 0; c < 3; c++) {
            uint8_t *x = p + xyzOffset + c * 20;
            memcpy(x, "XYZ ", 4);
            putS15(x + 8, m[c]); putS15(x + 12, m[3 + c]); putS15(x + 16, m[6 + c]);
        }
    }
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, p, (CFIndex)length);
    free(p);
    return data;
}

CGColorSpaceRef IIOPlusColorSpaceFromCICP(int primariesCode, int transferCode, bool gray)
{
    Primaries primaries;
    bool knownPrimaries = primariesFor(primariesCode, &primaries);
    double (*transfer)(double) = transferFor(transferCode);
    if (transferCode == 8) transfer = linearTransfer;
    if (transferCode == 4) transfer = gamma22;
    if (transferCode == 5) transfer = gamma28;

    /* Unspecified (2) or sRGB-equivalent signalling. */
    if (gray && (!transfer || transfer == srgbToLinear || transfer == bt709ToLinear || transfer == gamma22))
        return CGColorSpaceRetain(IIOPlusGrayColorSpace());
    if (!gray && (!knownPrimaries || primariesCode == 1) &&
        (!transfer || transfer == srgbToLinear || transfer == bt709ToLinear))
        return CGColorSpaceRetain(IIOPlusSRGBColorSpace());
    if (!knownPrimaries)
        primariesFor(1, &primaries);
    if (!transfer)
        transfer = srgbToLinear;

    char description[64];
    snprintf(description, sizeof description, "ImageIOPlus CICP %d/%d", primariesCode, transferCode);
    CFDataRef profile = buildProfile(&primaries, transfer, gray, description);
    if (!profile)
        return CGColorSpaceRetain(gray ? IIOPlusGrayColorSpace() : IIOPlusSRGBColorSpace());
    CGColorSpaceRef space = IIOPlusColorSpaceFromICC(CFDataGetBytePtr(profile), (size_t)CFDataGetLength(profile), gray);
    CFRelease(profile);
    return space ? space : CGColorSpaceRetain(gray ? IIOPlusGrayColorSpace() : IIOPlusSRGBColorSpace());
}
