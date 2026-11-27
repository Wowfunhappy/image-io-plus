/*
 * ICC profiles are attacker-controlled programs for ColorSync's CMM. This file accepts the ICC
 * structures ImageIO needs, validates their nested lengths with 64-bit arithmetic, and emits a
 * new compact profile. Matrix/TRC curves are reconstructed; LUT tags are copied only after their
 * complete internal layout has been checked. The description and copyright are re-emitted as new
 * text tags carrying the original text, so the profile keeps its name; other metadata and
 * unknown/private tags are discarded. Header fields that are plain values (preferred CMM, date,
 * flags, rendering intent, creator and so on) are carried over.
 */
#include "ICCProfile.h"

#include <ApplicationServices/ApplicationServices.h>
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICC_MAX_SIZE (16u << 20)
#define ICC_MAX_TAGS 128u
#define ICC_MAX_CURVE_POINTS 4096u
#define FOURCC(a,b,c,d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

typedef struct Profile {
    const uint8_t *bytes;
    size_t length;
    char *reason;
    size_t reasonSize;
} Profile;

typedef struct InputTag {
    uint32_t signature;
    uint32_t offset;
    uint32_t size;
} InputTag;

typedef struct OutputTag {
    uint32_t signature;
    CFDataRef payload;
    uint32_t sourceOffset, sourceSize; /* where it came from; tags sharing a source stay shared */
} OutputTag;

static bool fail(Profile *p, const char *format, ...)
{
    if (p->reason && p->reasonSize) {
        va_list arguments;
        va_start(arguments, format);
        vsnprintf(p->reason, p->reasonSize, format, arguments);
        va_end(arguments);
    }
    return false;
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int32_t bes32(const uint8_t *p) { return (int32_t)be32(p); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static size_t align4(size_t v) { return (v + 3) & ~(size_t)3; }

static bool add64(uint64_t a, uint64_t b, uint64_t *r) { return !__builtin_add_overflow(a, b, r); }
static bool mul64(uint64_t a, uint64_t b, uint64_t *r) { return !__builtin_mul_overflow(a, b, r); }

static IIOPlusICCColorSpace colorSpaceFor(uint32_t signature)
{
    switch (signature) {
    case FOURCC('G','R','A','Y'): return IIOPlusICCGray;
    case FOURCC('R','G','B',' '): return IIOPlusICCRGB;
    case FOURCC('C','M','Y','K'): return IIOPlusICCCMYK;
    case FOURCC('L','a','b',' '): return IIOPlusICCLab;
    case FOURCC('X','Y','Z',' '): return IIOPlusICCXYZ;
    default: return IIOPlusICCUnknown;
    }
}

static unsigned componentsFor(IIOPlusICCColorSpace space)
{
    switch (space) {
    case IIOPlusICCGray: return 1;
    case IIOPlusICCRGB: return 3;
    case IIOPlusICCCMYK: return 4;
    case IIOPlusICCLab: case IIOPlusICCXYZ: return 3;
    default: return 0;
    }
}

static bool validClass(uint32_t value)
{
    return value == FOURCC('s','c','n','r') || value == FOURCC('m','n','t','r') ||
           value == FOURCC('p','r','t','r') || value == FOURCC('l','i','n','k') ||
           value == FOURCC('s','p','a','c') || value == FOURCC('a','b','s','t') ||
           value == FOURCC('n','m','c','l');
}

static bool curveExtent(Profile *p, const uint8_t *data, size_t available, size_t *extent)
{
    if (available < 12)
        return fail(p, "truncated ICC curve");
    uint32_t type = be32(data);
    uint64_t bytes;
    if (type == FOURCC('c','u','r','v')) {
        uint32_t count = be32(data + 8);
        if (count > ICC_MAX_CURVE_POINTS || !mul64(count, 2, &bytes) || !add64(bytes, 12, &bytes))
            return fail(p, "ICC curve count is too large");
    } else if (type == FOURCC('p','a','r','a')) {
        static const uint8_t parameters[] = { 1, 3, 4, 5, 7 };
        uint16_t function = be16(data + 8);
        if (function > 4)
            return fail(p, "unknown ICC parametric curve function");
        bytes = 12 + 4u * parameters[function];
    } else {
        return fail(p, "ICC curve has an unsupported type");
    }
    if (bytes > available)
        return fail(p, "ICC curve overruns its tag");
    *extent = (size_t)bytes;
    return true;
}

static bool validateCurveSet(Profile *p, const uint8_t *data, size_t size, uint32_t offset,
                             unsigned count, const uint32_t offsets[5])
{
    if (!offset)
        return true;
    size_t bound = size;
    for (unsigned i = 0; i < 5; i++)
        if (offsets[i] > offset && offsets[i] < bound)
            bound = offsets[i];
    size_t position = offset;
    for (unsigned i = 0; i < count; i++) {
        size_t extent;
        if (position >= bound || !curveExtent(p, data + position, bound - position, &extent))
            return false;
        position += align4(extent);
    }
    return position <= bound;
}

static bool validateMAB(Profile *p, const uint8_t *data, size_t size, unsigned expectedIn, unsigned expectedOut)
{
    if (size < 32)
        return fail(p, "truncated mAB/mBA tag");
    bool reverse = be32(data) == FOURCC('m','B','A',' ');
    unsigned input = data[8], output = data[9];
    if (!input || !output || input > 15 || output > 15 ||
        (expectedIn && input != expectedIn) || (expectedOut && output != expectedOut))
        return fail(p, "invalid mAB/mBA channel count");
    uint32_t offsets[5] = { be32(data + 12), be32(data + 16), be32(data + 20),
                            be32(data + 24), be32(data + 28) };
    for (unsigned i = 0; i < 5; i++)
        if (offsets[i] && (offsets[i] < 32 || offsets[i] >= size || (offsets[i] & 3)))
            return fail(p, "mAB/mBA substructure offset is invalid");
    for (unsigned i = 0; i < 5; i++)
        for (unsigned j = i + 1; j < 5; j++)
            if (offsets[i] && offsets[i] == offsets[j])
                return fail(p, "mAB/mBA substructures overlap");

    unsigned bCurves = reverse ? input : output;
    unsigned mCurves = reverse ? input : output;
    unsigned aCurves = reverse ? output : input;
    if (!validateCurveSet(p, data, size, offsets[0], bCurves, offsets) ||
        !validateCurveSet(p, data, size, offsets[2], mCurves, offsets) ||
        !validateCurveSet(p, data, size, offsets[4], aCurves, offsets))
        return false;
    if (offsets[1]) {
        /* The matrix sits on the PCS side (between the M and B curves), which must have three
         * channels; the device side (A curves, CLUT) may have any count, as in CMYK profiles. */
        if ((reverse ? input : output) != 3)
            return fail(p, "mAB/mBA matrix requires three PCS channels");
        size_t bound = size;
        for (unsigned i = 0; i < 5; i++)
            if (offsets[i] > offsets[1] && offsets[i] < bound)
                bound = offsets[i];
        if ((uint64_t)offsets[1] + 48 > bound)
            return fail(p, "mAB/mBA matrix is truncated");
    }
    if (offsets[3]) {
        size_t bound = size;
        for (unsigned i = 0; i < 5; i++)
            if (offsets[i] > offsets[3] && offsets[i] < bound)
                bound = offsets[i];
        if ((uint64_t)offsets[3] + 20 > bound)
            return fail(p, "mAB/mBA CLUT header is truncated");
        const uint8_t *clut = data + offsets[3];
        uint64_t entries = output;
        for (unsigned i = 0; i < input; i++) {
            if (clut[i] < 2 || !mul64(entries, clut[i], &entries))
                return fail(p, "invalid mAB/mBA CLUT grid");
        }
        for (unsigned i = input; i < 16; i++)
            if (clut[i] != 0)
                return fail(p, "nonzero unused mAB/mBA CLUT grid byte");
        unsigned precision = clut[16];
        if ((precision != 1 && precision != 2) || !mul64(entries, precision, &entries) ||
            !add64(entries, (uint64_t)offsets[3] + 20, &entries) || entries > bound)
            return fail(p, "mAB/mBA CLUT data is truncated");
    }
    return true;
}

static bool powerBounded(uint64_t base, unsigned exponent, uint64_t *result)
{
    uint64_t value = 1;
    for (unsigned i = 0; i < exponent; i++)
        if (!mul64(value, base, &value))
            return false;
    *result = value;
    return true;
}

static bool validateMFT(Profile *p, const uint8_t *data, size_t size, unsigned expectedIn, unsigned expectedOut)
{
    uint32_t type = be32(data);
    bool sixteen = type == FOURCC('m','f','t','2');
    size_t header = sixteen ? 52 : 48;
    if (size < header)
        return fail(p, "truncated mft1/mft2 tag");
    unsigned input = data[8], output = data[9], grid = data[10];
    if (!input || !output || input > 15 || output > 15 || grid < 2 ||
        (expectedIn && input != expectedIn) || (expectedOut && output != expectedOut))
        return fail(p, "invalid mft1/mft2 channel or grid count");
    uint64_t gridEntries;
    if (!powerBounded(grid, input, &gridEntries) || !mul64(gridEntries, output, &gridEntries))
        return fail(p, "mft1/mft2 CLUT size overflows");
    uint64_t bytes = header, part;
    if (sixteen) {
        unsigned inputEntries = be16(data + 48), outputEntries = be16(data + 50);
        if (inputEntries < 2 || outputEntries < 2 || inputEntries > ICC_MAX_CURVE_POINTS ||
            outputEntries > ICC_MAX_CURVE_POINTS)
            return fail(p, "invalid mft2 table length");
        if (!mul64(input, inputEntries, &part) || !mul64(part, 2, &part) || !add64(bytes, part, &bytes) ||
            !mul64(gridEntries, 2, &part) || !add64(bytes, part, &bytes) ||
            !mul64(output, outputEntries, &part) || !mul64(part, 2, &part) || !add64(bytes, part, &bytes))
            return fail(p, "mft2 size overflows");
    } else {
        if (!mul64(input, 256, &part) || !add64(bytes, part, &bytes) ||
            !add64(bytes, gridEntries, &bytes) || !mul64(output, 256, &part) || !add64(bytes, part, &bytes))
            return fail(p, "mft1 size overflows");
    }
    return bytes <= size || fail(p, "mft1/mft2 data is truncated");
}

static bool validateNCL2(Profile *p, const uint8_t *data, size_t size)
{
    if (size < 84)
        return fail(p, "truncated ncl2 tag");
    uint32_t count = be32(data + 12), device = be32(data + 16);
    uint64_t record, bytes;
    if (device > 15 || count > 100000 || !mul64(2, 3 + device, &record) ||
        !add64(record, 32, &record) || !mul64(count, record, &bytes) || !add64(bytes, 84, &bytes) || bytes > size)
        return fail(p, "ncl2 records are truncated or excessive");
    return true;
}

static bool validateColorantTable(Profile *p, const uint8_t *data, size_t size)
{
    if (size < 12)
        return fail(p, "truncated colorant table");
    uint64_t bytes;
    uint32_t count = be32(data + 8);
    if (count > 100000 || !mul64(count, 38, &bytes) || !add64(bytes, 12, &bytes) || bytes > size)
        return fail(p, "colorant table is truncated or excessive");
    return true;
}

static bool validatePayload(Profile *p, uint32_t tagSignature, const uint8_t *data, size_t size,
                            unsigned deviceComponents, unsigned pcsComponents)
{
    if (size < 8)
        return fail(p, "ICC tag payload is too short");
    uint32_t type = be32(data);
    bool aToB = tagSignature == FOURCC('A','2','B','0') || tagSignature == FOURCC('A','2','B','1') ||
                tagSignature == FOURCC('A','2','B','2');
    bool bToA = tagSignature == FOURCC('B','2','A','0') || tagSignature == FOURCC('B','2','A','1') ||
                tagSignature == FOURCC('B','2','A','2');
    bool preview = tagSignature == FOURCC('p','r','e','0') || tagSignature == FOURCC('p','r','e','1') ||
                   tagSignature == FOURCC('p','r','e','2');
    bool gamut = tagSignature == FOURCC('g','a','m','t');
    if (aToB || bToA || preview || gamut) {
        unsigned expectedIn = 0, expectedOut = 0;
        if (aToB) { expectedIn = deviceComponents; expectedOut = pcsComponents; }
        if (bToA || preview) { expectedIn = pcsComponents; expectedOut = deviceComponents; }
        if (gamut) { expectedIn = pcsComponents; expectedOut = 1; }
        if (type == FOURCC('m','A','B',' ') || type == FOURCC('m','B','A',' '))
            return validateMAB(p, data, size, expectedIn, expectedOut);
        if (type == FOURCC('m','f','t','1') || type == FOURCC('m','f','t','2'))
            return validateMFT(p, data, size, expectedIn, expectedOut);
        return fail(p, "transform tag has an unsupported type");
    }
    if (tagSignature == FOURCC('n','c','l','2'))
        return type == FOURCC('n','c','l','2') ? validateNCL2(p, data, size) : fail(p, "bad ncl2 type");
    if (tagSignature == FOURCC('c','l','r','t') || tagSignature == FOURCC('c','l','o','t'))
        return type == FOURCC('c','l','r','t') ? validateColorantTable(p, data, size) : fail(p, "bad colorant type");
    return true;
}

static double fixed15(const uint8_t *p) { return (double)bes32(p) / 65536.0; }

static bool evaluatePara(Profile *p, const uint8_t *data, double x, double *y)
{
    uint16_t function = be16(data + 8);
    double q[7] = { 0 };
    static const uint8_t parameters[] = { 1, 3, 4, 5, 7 };
    for (unsigned i = 0; i < parameters[function]; i++)
        q[i] = fixed15(data + 12 + i * 4);
    double g = q[0], a = q[1], b = q[2], c = q[3], d = q[4], e = q[5], f = q[6];
    if (function == 0)
        *y = pow(x, g);
    else if (function == 1)
        *y = a != 0 && x >= -b / a ? pow(a * x + b, g) : 0;
    else if (function == 2)
        *y = a != 0 && x >= -b / a ? pow(a * x + b, g) + c : c;
    else if (function == 3)
        *y = x >= d ? pow(a * x + b, g) : c * x;
    else
        *y = x >= d ? pow(a * x + b, g) + e : c * x + f;
    if (!isfinite(*y))
        return fail(p, "parametric curve produces a non-finite value");
    *y = *y < 0 ? 0 : *y > 1 ? 1 : *y;
    return true;
}

static CFDataRef cleanCurve(Profile *p, const uint8_t *data, size_t size)
{
    size_t extent;
    if (!curveExtent(p, data, size, &extent))
        return NULL;
    uint32_t type = be32(data);
    if (type == FOURCC('c','u','r','v')) {
        uint32_t count = be32(data + 8);
        size_t outputSize = align4(12 + (size_t)count * 2);
        uint8_t *output = calloc(1, outputSize);
        if (!output)
            return NULL;
        memcpy(output, "curv", 4);
        put32(output + 8, count);
        if (count)
            memcpy(output + 12, data + 12, count * 2);
        CFDataRef result = CFDataCreate(kCFAllocatorDefault, output, (CFIndex)outputSize);
        free(output);
        return result;
    }
    /* A parametric curve is re-emitted with the same function and parameters (exactly the same
     * curve), after checking that it evaluates to finite values across its domain. */
    for (unsigned i = 0; i <= 256; i++) {
        double y;
        if (!evaluatePara(p, data, i / 256.0, &y))
            return NULL;
    }
    uint8_t output[12 + 4 * 7] = { 0 };
    memcpy(output, "para", 4);
    put16(output + 8, be16(data + 8));
    memcpy(output + 12, data + 12, extent - 12);
    return CFDataCreate(kCFAllocatorDefault, output, (CFIndex)extent);
}

/* ---- text tags (description, copyright) ------------------------------------------------------- */

#define ICC_MAX_TEXT 255u

/* The text of a 'desc' (textDescriptionType), 'text' or 'mluc' tag as UTF-16, at most
 * ICC_MAX_TEXT units; false when the tag is absent or malformed. */
static bool readText(const uint8_t *data, size_t size, uint16_t *text, size_t *length)
{
    *length = 0;
    if (size < 12)
        return false;
    uint32_t type = be32(data);
    if (type == FOURCC('d','e','s','c') || type == FOURCC('t','e','x','t')) {
        const uint8_t *ascii = data + (type == FOURCC('d','e','s','c') ? 12 : 8);
        size_t available = size - (size_t)(ascii - data);
        size_t count = type == FOURCC('d','e','s','c') ? be32(data + 8) : available;
        if (count > available)
            return false;
        for (size_t i = 0; i < count && ascii[i] && *length < ICC_MAX_TEXT; i++)
            text[(*length)++] = ascii[i] < 0x80 ? ascii[i] : '?';
        if (*length || type != FOURCC('d','e','s','c'))
            return true;
        /* An empty ASCII part: use the Unicode part, which follows it. */
        size_t at = 12 + (size_t)count;
        if (size < at + 8)
            return true;
        uint32_t units = be32(data + at + 4);
        if (units > (size - at - 8) / 2)
            return false;
        for (uint32_t i = 0; i < units && *length < ICC_MAX_TEXT; i++) {
            uint16_t unit = be16(data + at + 8 + i * 2);
            if (!unit)
                break;
            text[(*length)++] = unit;
        }
        return true;
    }
    if (type == FOURCC('m','l','u','c')) {
        if (size < 16)
            return false;
        uint32_t records = be32(data + 8), recordSize = be32(data + 12);
        if (!records || recordSize < 12 || records > (size - 16) / recordSize)
            return false;
        size_t chosen = 0; /* the en-US record if there is one, otherwise the first */
        for (uint32_t i = 0; i < records; i++) {
            const uint8_t *r = data + 16 + (size_t)i * recordSize;
            if (be16(r) == 0x656e && be16(r + 2) == 0x5553) {
                chosen = i;
                break;
            }
        }
        const uint8_t *r = data + 16 + chosen * recordSize;
        uint32_t bytes = be32(r + 4), offset = be32(r + 8);
        if (offset > size || bytes > size - offset || (bytes & 1))
            return false;
        for (uint32_t i = 0; i < bytes / 2 && *length < ICC_MAX_TEXT; i++)
            text[(*length)++] = be16(data + offset + i * 2);
        return true;
    }
    return false;
}

/* A new text tag holding `text`, of the same type as the original: 'mluc', 'desc'
 * (textDescriptionType, ASCII and Unicode parts) or 'text'. */
static CFDataRef textTag(uint32_t type, const uint16_t *text, size_t length)
{
    uint8_t buffer[16 + 12 + 2 * ICC_MAX_TEXT + 12 + 1 + ICC_MAX_TEXT + 8 + 2 * (ICC_MAX_TEXT + 1) + 3 + 67];
    memset(buffer, 0, sizeof buffer);
    size_t size;
    if (type == FOURCC('m','l','u','c')) {
        memcpy(buffer, "mluc", 4);
        put32(buffer + 8, 1);
        put32(buffer + 12, 12);
        put16(buffer + 16, 0x656e);
        put16(buffer + 18, 0x5553);
        put32(buffer + 20, (uint32_t)(length * 2));
        put32(buffer + 24, 28);
        for (size_t i = 0; i < length; i++)
            put16(buffer + 28 + i * 2, text[i]);
        size = 28 + length * 2;
    } else if (type == FOURCC('t','e','x','t')) {
        memcpy(buffer, "text", 4);
        for (size_t i = 0; i < length; i++)
            buffer[8 + i] = text[i] < 0x80 ? (uint8_t)text[i] : '?';
        size = 8 + length + 1;
    } else {
        memcpy(buffer, "desc", 4);
        put32(buffer + 8, (uint32_t)length + 1);
        bool unicode = false;
        for (size_t i = 0; i < length; i++) {
            buffer[12 + i] = text[i] < 0x80 ? (uint8_t)text[i] : '?';
            unicode |= text[i] >= 0x80;
        }
        size_t at = 12 + length + 1;
        if (unicode) { /* language 0, then the text with its terminator */
            put32(buffer + at + 4, (uint32_t)length + 1);
            for (size_t i = 0; i < length; i++)
                put16(buffer + at + 8 + i * 2, text[i]);
            at += 8 + (length + 1) * 2;
        } else {
            at += 8;
        }
        size = at + 3 + 67; /* ScriptCode: code, count, 67 bytes */
    }
    return CFDataCreate(kCFAllocatorDefault, buffer, (CFIndex)size);
}

static bool keepTag(uint32_t sig)
{
    switch (sig) {
    case FOURCC('w','t','p','t'): case FOURCC('b','k','p','t'): case FOURCC('l','u','m','i'):
    case FOURCC('r','X','Y','Z'): case FOURCC('g','X','Y','Z'): case FOURCC('b','X','Y','Z'):
    case FOURCC('r','T','R','C'): case FOURCC('g','T','R','C'): case FOURCC('b','T','R','C'):
    case FOURCC('k','T','R','C'): case FOURCC('c','h','a','d'):
    case FOURCC('A','2','B','0'): case FOURCC('A','2','B','1'): case FOURCC('A','2','B','2'):
    case FOURCC('B','2','A','0'): case FOURCC('B','2','A','1'): case FOURCC('B','2','A','2'):
    case FOURCC('p','r','e','0'): case FOURCC('p','r','e','1'): case FOURCC('p','r','e','2'):
    case FOURCC('g','a','m','t'): case FOURCC('n','c','l','2'):
    case FOURCC('c','l','r','t'): case FOURCC('c','l','o','t'):
        return true;
    default:
        return false;
    }
}

static bool curveTag(uint32_t sig)
{
    return sig == FOURCC('r','T','R','C') || sig == FOURCC('g','T','R','C') ||
           sig == FOURCC('b','T','R','C') || sig == FOURCC('k','T','R','C');
}

static bool xyzTag(uint32_t sig)
{
    return sig == FOURCC('w','t','p','t') || sig == FOURCC('b','k','p','t') ||
           sig == FOURCC('l','u','m','i') || sig == FOURCC('r','X','Y','Z') ||
           sig == FOURCC('g','X','Y','Z') || sig == FOURCC('b','X','Y','Z');
}

static bool hasSignature(const OutputTag *tags, size_t count, uint32_t signature)
{
    for (size_t i = 0; i < count; i++)
        if (tags[i].signature == signature)
            return true;
    return false;
}

static void releaseTags(OutputTag *tags, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (tags[i].payload)
            CFRelease(tags[i].payload);
}

/* The system's own standard profiles (sRGB, Adobe RGB, the Generic ones). An embedded profile
 * byte-identical to one of these is Apple's data, not an attacker's, and passes through unchanged:
 * ColorSync recognises these exact profiles (sRGB to sRGB, for instance, is not converted), so a
 * rebuilt copy would render slightly differently and more slowly. */
static CFDictionaryRef trustedProfiles(void) /* profile data -> colour space name */
{
    static CFMutableDictionaryRef profiles;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        profiles = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                             &kCFTypeDictionaryValueCallBacks);
        const CFStringRef names[] = { kCGColorSpaceSRGB, kCGColorSpaceAdobeRGB1998, kCGColorSpaceGenericRGB,
                                      kCGColorSpaceGenericRGBLinear, kCGColorSpaceGenericGray,
                                      kCGColorSpaceGenericGrayGamma2_2, kCGColorSpaceGenericCMYK };
        for (size_t i = 0; profiles && i < sizeof names / sizeof names[0]; i++) {
            CGColorSpaceRef space = CGColorSpaceCreateWithName(names[i]);
            CFDataRef data = space ? CGColorSpaceCopyICCProfile(space) : NULL;
            if (data && !CFDictionaryContainsKey(profiles, data))
                CFDictionarySetValue(profiles, data, names[i]);
            if (data)
                CFRelease(data);
            if (space)
                CGColorSpaceRelease(space);
        }
    });
    return profiles;
}

CFStringRef IIOPlusICCSystemProfileName(CFDataRef profile)
{
    CFDictionaryRef trusted = trustedProfiles();
    return trusted && profile && CFGetTypeID(profile) == CFDataGetTypeID() ? CFDictionaryGetValue(trusted, profile) : NULL;
}

CFDataRef IIOPlusICCSanitize(CFDataRef profile, IIOPlusICCColorSpace *colorSpace,
                             char *reason, size_t reasonSize)
{
    if (colorSpace)
        *colorSpace = IIOPlusICCUnknown;
    if (reason && reasonSize)
        reason[0] = '\0';
    if (!profile || CFGetTypeID(profile) != CFDataGetTypeID())
        return NULL;
    if (IIOPlusICCSystemProfileName(profile)) {
        if (colorSpace && CFDataGetLength(profile) >= 20)
            *colorSpace = colorSpaceFor(be32(CFDataGetBytePtr(profile) + 16));
        return CFRetain(profile);
    }
    CFIndex cfLength = CFDataGetLength(profile);
    const uint8_t *bytes = CFDataGetBytePtr(profile);
    Profile p = { bytes, cfLength > 0 ? (size_t)cfLength : 0, reason, reasonSize };
    if (!bytes || p.length < 132 || p.length > ICC_MAX_SIZE)
        return fail(&p, "ICC profile size is invalid"), (CFDataRef)NULL;
    uint32_t declared = be32(bytes);
    if (declared < 132 || declared > p.length || declared > ICC_MAX_SIZE || memcmp(bytes + 36, "acsp", 4))
        return fail(&p, "ICC header is invalid"), (CFDataRef)NULL;
    p.length = declared;
    IIOPlusICCColorSpace deviceSpace = colorSpaceFor(be32(bytes + 16));
    IIOPlusICCColorSpace pcsSpace = colorSpaceFor(be32(bytes + 20));
    if (colorSpace)
        *colorSpace = deviceSpace;
    unsigned deviceComponents = componentsFor(deviceSpace), pcsComponents = componentsFor(pcsSpace);
    if (!deviceComponents || (pcsSpace != IIOPlusICCLab && pcsSpace != IIOPlusICCXYZ) ||
        !validClass(be32(bytes + 12)))
        return fail(&p, "unsupported ICC header color space or class"), (CFDataRef)NULL;
    unsigned major = bytes[8];
    if (major != 2 && major != 4)
        return fail(&p, "unsupported ICC version"), (CFDataRef)NULL;
    uint32_t count = be32(bytes + 128);
    uint64_t tableEnd;
    if (!count || count > ICC_MAX_TAGS || !mul64(count, 12, &tableEnd) ||
        !add64(tableEnd, 132, &tableEnd) || tableEnd > p.length)
        return fail(&p, "ICC tag table is invalid"), (CFDataRef)NULL;

    InputTag input[ICC_MAX_TAGS];
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = bytes + 132 + i * 12;
        input[i] = (InputTag){ be32(entry), be32(entry + 4), be32(entry + 8) };
        uint64_t end;
        if (input[i].offset < tableEnd || (input[i].offset & 3) || input[i].size < 8 ||
            !add64(input[i].offset, input[i].size, &end) || end > p.length)
            return fail(&p, "ICC tag lies outside the profile"), (CFDataRef)NULL;
        for (uint32_t j = 0; j < i; j++) {
            if (input[j].signature == input[i].signature)
                return fail(&p, "duplicate ICC tag signature"), (CFDataRef)NULL;
            uint64_t aEnd = (uint64_t)input[j].offset + input[j].size;
            bool exactAlias = input[j].offset == input[i].offset && input[j].size == input[i].size;
            if (!exactAlias && input[i].offset < aEnd && input[j].offset < end)
                return fail(&p, "partially overlapping ICC tags"), (CFDataRef)NULL;
        }
    }

    OutputTag output[ICC_MAX_TAGS + 2] = { 0 };
    size_t outputCount = 0;
    static const uint32_t textSignatures[] = { FOURCC('d','e','s','c'), FOURCC('c','p','r','t') };
    for (unsigned t = 0; t < 2; t++) {
        for (uint32_t i = 0; i < count; i++) {
            if (input[i].signature != textSignatures[t])
                continue;
            uint16_t text[ICC_MAX_TEXT];
            size_t length;
            if (readText(bytes + input[i].offset, input[i].size, text, &length)) {
                output[outputCount].payload = textTag(be32(bytes + input[i].offset), text, length);
                if (!output[outputCount].payload)
                    goto failed;
                output[outputCount++].signature = textSignatures[t];
            }
            break;
        }
    }
    bool hasTransform = false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t sig = input[i].signature;
        if (!keepTag(sig))
            continue;
        const uint8_t *payload = bytes + input[i].offset;
        size_t size = input[i].size;
        if (xyzTag(sig)) {
            if (be32(payload) != FOURCC('X','Y','Z',' ') || size != 20) {
                fail(&p, "invalid XYZ tag");
                goto failed;
            }
        } else if (curveTag(sig)) {
            output[outputCount].payload = cleanCurve(&p, payload, size);
            if (!output[outputCount].payload)
                goto failed;
            output[outputCount].sourceOffset = input[i].offset;
            output[outputCount].sourceSize = input[i].size;
            output[outputCount++].signature = sig;
            continue;
        } else if (sig == FOURCC('c','h','a','d')) {
            if (be32(payload) != FOURCC('s','f','3','2') || size < 44) {
                fail(&p, "invalid chromatic-adaptation tag");
                goto failed;
            }
        }
        if (!validatePayload(&p, sig, payload, size, deviceComponents, pcsComponents))
            goto failed;
        output[outputCount].signature = sig;
        output[outputCount].sourceOffset = input[i].offset;
        output[outputCount].sourceSize = input[i].size;
        output[outputCount].payload = CFDataCreate(kCFAllocatorDefault, payload, (CFIndex)size);
        if (!output[outputCount].payload)
            goto failed;
        outputCount++;
        hasTransform |= sig == FOURCC('A','2','B','0');
    }

    bool matrixRGB = hasSignature(output, outputCount, FOURCC('r','X','Y','Z')) &&
                     hasSignature(output, outputCount, FOURCC('g','X','Y','Z')) &&
                     hasSignature(output, outputCount, FOURCC('b','X','Y','Z')) &&
                     hasSignature(output, outputCount, FOURCC('r','T','R','C')) &&
                     hasSignature(output, outputCount, FOURCC('g','T','R','C')) &&
                     hasSignature(output, outputCount, FOURCC('b','T','R','C'));
    bool matrixGray = hasSignature(output, outputCount, FOURCC('k','T','R','C'));
    bool named = hasSignature(output, outputCount, FOURCC('n','c','l','2'));
    uint32_t profileClass = be32(bytes + 12);
    bool namedClass = profileClass == FOURCC('n','m','c','l');
    bool matrixTransform = (deviceSpace == IIOPlusICCRGB && matrixRGB) ||
                           (deviceSpace == IIOPlusICCGray && matrixGray);
    if ((!namedClass && !matrixTransform && !hasTransform) ||
        ((profileClass == FOURCC('p','r','t','r') || profileClass == FOURCC('s','p','a','c')) &&
         !matrixTransform && !hasSignature(output, outputCount, FOURCC('B','2','A','0'))) ||
        (namedClass && !named)) {
        fail(&p, "ICC profile has no usable transform");
        goto failed;
    }

    size_t headerSize = 132 + outputCount * 12, total = headerSize;
    size_t shares[ICC_MAX_TAGS + 2]; /* index of the earlier tag whose data a tag reuses, or itself */
    for (size_t i = 0; i < outputCount; i++) {
        shares[i] = i;
        for (size_t j = 0; j < i; j++)
            if (output[i].sourceSize && output[j].sourceOffset == output[i].sourceOffset &&
                output[j].sourceSize == output[i].sourceSize && output[j].signature != output[i].signature &&
                CFEqual(output[j].payload, output[i].payload)) {
                shares[i] = j;
                break;
            }
        if (shares[i] != i)
            continue;
        CFIndex length = CFDataGetLength(output[i].payload);
        if (length < 0 || (size_t)length > ICC_MAX_SIZE || total > ICC_MAX_SIZE - align4((size_t)length)) {
            fail(&p, "rebuilt ICC profile is too large");
            goto failed;
        }
        total += align4((size_t)length);
    }
    uint8_t *rebuilt = calloc(1, total);
    if (!rebuilt)
        goto failed;
    /* The header keeps the original's plain values: preferred CMM (4), version (8-11), class and
     * colour spaces (12-23), date (24-35), platform (40), flags (44), device (48-63), rendering
     * intent (64, validated), illuminant (68-79) and creator (80). The profile ID (84-99) is left
     * zero, since the content has changed. */
    memcpy(rebuilt, bytes, 84);
    put32(rebuilt, (uint32_t)total);
    rebuilt[8] = (uint8_t)major;
    memcpy(rebuilt + 36, "acsp", 4);
    uint32_t intent = be32(bytes + 64);
    put32(rebuilt + 64, intent <= 3 ? intent : 0);
    put32(rebuilt + 128, (uint32_t)outputCount);
    size_t position = headerSize, positions[ICC_MAX_TAGS + 2];
    for (size_t i = 0; i < outputCount; i++) {
        uint8_t *entry = rebuilt + 132 + i * 12;
        CFIndex length = CFDataGetLength(output[i].payload);
        put32(entry, output[i].signature);
        put32(entry + 8, (uint32_t)length);
        if (shares[i] != i) {
            put32(entry + 4, (uint32_t)positions[shares[i]]);
            continue;
        }
        positions[i] = position;
        put32(entry + 4, (uint32_t)position);
        memcpy(rebuilt + position, CFDataGetBytePtr(output[i].payload), (size_t)length);
        position += align4((size_t)length);
    }
    CFDataRef result = CFDataCreate(kCFAllocatorDefault, rebuilt, (CFIndex)total);
    free(rebuilt);
    releaseTags(output, outputCount);
    return result;

failed:
    releaseTags(output, outputCount);
    return NULL;
}
