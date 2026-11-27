/*
 * MPO (CIPA DC-007 Multi-Picture Object): a JPEG whose APP2 "MPF" segment indexes further JPEG
 * frames stored after it in the same file.
 *
 * Apple's reader parses that index in ImageIO's ExamineMPOFile (CVE-2023-42888, an out-of-bounds
 * read) and then hands each frame to ImageIO's JPEG reader at the frame's offset
 * (_CGImagePluginInitJPEGAtOffset). This engine replaces only the index parsing: it reads the MP
 * index and attribute IFDs with bounded code and makes the same hand-off with validated offsets,
 * so every frame's pixels, properties and colour space come from Apple's JPEG reader (on the
 * replaced libJPEG) exactly as before. It also adds the same {MPO} dictionaries Apple's reader
 * added. A damaged or absent index degrades to the primary image, read as a plain JPEG.
 */
#include "../Common/EngineSupport.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MPO_MAX_FRAMES 1024u
#define MPO_MAX_IFD_ENTRIES 128u

static CFStringRef const kMPODictionary = CFSTR("{MPO}");

typedef struct MPOFrame {
    size_t offset;
    uint32_t size;
    CFDictionaryRef properties; /* this frame's {MPO} dictionary, or NULL */
} MPOFrame;

typedef struct MPOSource {
    size_t count;
    bool indexed; /* false: no usable MP index; one frame, the whole file */
    MPOFrame *frames;
} MPOSource;

static uint16_t be16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }

/* ---- bounded readers ------------------------------------------------------------------------- */

/* The payload of the first APP2 "MPF\0" segment of the JPEG at p[0..length), before its first scan.
 * `tiff` receives the start of the TIFF structure inside it. */
static bool findMPF(const uint8_t *p, size_t length, const uint8_t **tiff, size_t *tiffSize)
{
    if (length < 4 || p[0] != 0xff || p[1] != 0xd8)
        return false;
    size_t at = 2;
    while (at < length) {
        if (p[at] != 0xff)
            return false;
        while (at < length && p[at] == 0xff)
            at++;
        if (at >= length)
            return false;
        uint8_t marker = p[at++];
        if (marker == 0xda || marker == 0xd9)
            return false;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        if (length - at < 2)
            return false;
        size_t size = be16(p + at);
        if (size < 2 || size > length - at)
            return false;
        if (marker == 0xe2 && size >= 2 + 4 + 8 && !memcmp(p + at + 2, "MPF\0", 4)) {
            *tiff = p + at + 6;
            *tiffSize = size - 6;
            return true;
        }
        at += size;
    }
    return false;
}

typedef struct TIFF {
    const uint8_t *p;
    size_t size;
    bool little;
} TIFF;

static bool tiffOpen(const uint8_t *p, size_t size, TIFF *t)
{
    if (size < 8)
        return false;
    t->p = p;
    t->size = size;
    if (p[0] == 'I' && p[1] == 'I')
        t->little = true;
    else if (p[0] == 'M' && p[1] == 'M')
        t->little = false;
    else
        return false;
    return (t->little ? (p[2] | p[3] << 8) : be16(p + 2)) == 42;
}

static bool t16(const TIFF *t, size_t at, uint16_t *value)
{
    if (at > t->size || t->size - at < 2)
        return false;
    const uint8_t *p = t->p + at;
    *value = t->little ? (uint16_t)(p[0] | p[1] << 8) : be16(p);
    return true;
}

static bool t32(const TIFF *t, size_t at, uint32_t *value)
{
    if (at > t->size || t->size - at < 4)
        return false;
    const uint8_t *p = t->p + at;
    *value = t->little ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                       : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    return true;
}

typedef struct Entry {
    uint16_t tag, type;
    uint32_t count;
    size_t valueAt; /* where the value (or its offset) is stored */
} Entry;

/* The entries of the IFD at `offset` (at most MPO_MAX_IFD_ENTRIES), and the next-IFD offset. */
static size_t readIFD(const TIFF *t, uint32_t offset, Entry *entries, uint32_t *next)
{
    uint16_t count;
    if (!t16(t, offset, &count) || count > MPO_MAX_IFD_ENTRIES)
        return 0;
    size_t table = (size_t)offset + 2;
    if (table > t->size || (t->size - table) / 12 < count)
        return 0;
    for (uint16_t i = 0; i < count; i++) {
        size_t e = table + (size_t)i * 12;
        uint16_t tag, type;
        uint32_t n;
        t16(t, e, &tag);
        t16(t, e + 2, &type);
        t32(t, e + 4, &n);
        entries[i] = (Entry){ tag, type, n, e + 8 };
    }
    if (next && !t32(t, table + (size_t)count * 12, next))
        *next = 0;
    return count;
}

static const Entry *findEntry(const Entry *entries, size_t count, uint16_t tag)
{
    for (size_t i = 0; i < count; i++)
        if (entries[i].tag == tag)
            return &entries[i];
    return NULL;
}

static bool entryLong(const TIFF *t, const Entry *e, uint32_t *value)
{
    if (!e || e->count != 1)
        return false;
    if (e->type == 4 || e->type == 9)
        return t32(t, e->valueAt, value);
    if (e->type == 3) {
        uint16_t v;
        if (!t16(t, e->valueAt, &v))
            return false;
        *value = v;
        return true;
    }
    return false;
}

/* RATIONAL (5) or SRATIONAL (10), stored out of line. */
static bool entryRational(const TIFF *t, const Entry *e, double *value)
{
    uint32_t offset, numerator, denominator;
    if (!e || e->count != 1 || (e->type != 5 && e->type != 10) || !t32(t, e->valueAt, &offset) ||
        !t32(t, offset, &numerator) || !t32(t, (size_t)offset + 4, &denominator) || denominator == 0)
        return false;
    if (e->type == 10)
        *value = (double)(int32_t)numerator / (double)(int32_t)denominator;
    else
        *value = (double)numerator / (double)denominator;
    return true;
}

/* ---- {MPO} dictionaries -------------------------------------------------------------------- */

static CFStringRef typeName(uint32_t type)
{
    switch (type) {
    case 0x030000: return CFSTR("Baseline MP Primary image");
    case 0x010001: return CFSTR("Large Thumbnail: class 1");
    case 0x010002: return CFSTR("Large Thumbnail: class 2");
    case 0x020001: return CFSTR("Multi-Frame Image Panorama");
    case 0x020002: return CFSTR("Multi-Frame Image Disparity");
    case 0x020003: return CFSTR("Multi-Frame Image Multi-Angle");
    default: return NULL;
    }
}

static void setBool(CFMutableDictionaryRef d, CFStringRef key, bool value)
{
    CFDictionarySetValue(d, key, value ? kCFBooleanTrue : kCFBooleanFalse);
}

/* Adds the attribute-IFD values Apple's reader reports. */
static void addAttributes(CFMutableDictionaryRef d, const TIFF *t, uint32_t ifd)
{
    Entry entries[MPO_MAX_IFD_ENTRIES];
    size_t count = readIFD(t, ifd, entries, NULL);
    static const struct { uint16_t tag; CFStringRef key; bool rational; } fields[] = {
        { 0xb101, CFSTR("MPIndividualNum"), false },
        { 0xb201, CFSTR("PanOrientation"), false },
        { 0xb204, CFSTR("BaseViewpointNum"), false },
        { 0xb205, CFSTR("ConvergenceAngle"), true },
        { 0xb206, CFSTR("BaselineLength"), true },
        { 0xb207, CFSTR("VerticalDivergence"), true },
        { 0xb20b, CFSTR("YawAngle"), true },
        { 0xb20c, CFSTR("PitchAngle"), true },
        { 0xb20d, CFSTR("RollAngle"), true },
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        const Entry *e = findEntry(entries, count, fields[i].tag);
        if (fields[i].rational) {
            double value;
            if (entryRational(t, e, &value))
                IIOPlusSetNumber(d, fields[i].key, value);
        } else {
            uint32_t value;
            if (entryLong(t, e, &value))
                IIOPlusSetInteger(d, fields[i].key, value);
        }
    }
}

static CFDictionaryRef frameDictionary(uint32_t attributes, const TIFF *attributeTIFF, uint32_t attributeIFD)
{
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    if (!d)
        return NULL;
    setBool(d, CFSTR("DependentParentImageFlag"), attributes & 0x80000000u);
    setBool(d, CFSTR("DependentChildImageFlag"), attributes & 0x40000000u);
    setBool(d, CFSTR("RepresentativeImageFlag"), attributes & 0x20000000u);
    setBool(d, CFSTR("ImageDataFormatIsJPEG"), ((attributes >> 24) & 7) == 0);
    CFStringRef type = typeName(attributes & 0xffffffu);
    if (type)
        CFDictionarySetValue(d, CFSTR("Type"), type);
    if (attributeTIFF && attributeIFD)
        addAttributes(d, attributeTIFF, attributeIFD);
    return d;
}

/* ---- parsing ---------------------------------------------------------------------------------- */

static void releaseMPO(void *parsed)
{
    MPOSource *s = parsed;
    if (!s)
        return;
    for (size_t i = 0; i < s->count; i++)
        if (s->frames[i].properties)
            CFRelease(s->frames[i].properties);
    free(s->frames);
    free(s);
}

static MPOSource *primaryOnly(size_t length)
{
    MPOSource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->frames = calloc(1, sizeof *s->frames);
    if (!s->frames) {
        free(s);
        return NULL;
    }
    s->count = 1;
    s->frames[0].size = length > UINT32_MAX ? UINT32_MAX : (uint32_t)length;
    return s;
}

/* The MP index; NULL when it is absent or unusable. Frames that lie beyond the data are dropped. */
static MPOSource *parseIndex(const uint8_t *file, size_t length, bool *truncated)
{
    const uint8_t *mpf;
    size_t mpfSize;
    TIFF t;
    if (!findMPF(file, length, &mpf, &mpfSize) || !tiffOpen(mpf, mpfSize, &t))
        return NULL;
    size_t base = (size_t)(mpf - file);
    uint32_t ifd0;
    if (!t32(&t, 4, &ifd0))
        return NULL;
    Entry entries[MPO_MAX_IFD_ENTRIES];
    uint32_t attributeIFD = 0;
    size_t entryCount = readIFD(&t, ifd0, entries, &attributeIFD);
    uint32_t images, mpEntryOffset;
    const Entry *number = findEntry(entries, entryCount, 0xb001), *table = findEntry(entries, entryCount, 0xb002);
    if (!entryLong(&t, number, &images) || images < 1 || images > MPO_MAX_FRAMES || !table ||
        table->type != 7 || table->count != images * 16u || !t32(&t, table->valueAt, &mpEntryOffset) ||
        mpEntryOffset > t.size || (t.size - mpEntryOffset) / 16 < images)
        return NULL;

    MPOSource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->frames = calloc(images, sizeof *s->frames);
    if (!s->frames) {
        free(s);
        return NULL;
    }
    s->indexed = true;
    for (uint32_t i = 0; i < images; i++) {
        size_t e = mpEntryOffset + (size_t)i * 16;
        uint32_t attributes, size, offset;
        t32(&t, e, &attributes);
        t32(&t, e + 4, &size);
        t32(&t, e + 8, &offset);
        /* Offsets are relative to the MPF TIFF header; the first image's is 0 (the file start). */
        if ((i == 0) != (offset == 0) || size < 4 || (offset && offset > SIZE_MAX - base))
            break;
        size_t start = offset ? base + offset : 0;
        if (start > length || size > length - start) {
            *truncated = true; /* this frame and the following ones are not (yet) in the data */
            break;
        }
        if (file[start] != 0xff || file[start + 1] != 0xd8)
            break;
        /* Attribute IFD: after the index IFD for the first image; for the others, the first IFD of
         * the image's own MPF segment. */
        const TIFF *attributeTIFF = NULL;
        TIFF frameTIFF;
        uint32_t frameIFD = 0;
        if (i == 0) {
            attributeTIFF = &t;
            frameIFD = attributeIFD;
        } else {
            const uint8_t *frameMPF;
            size_t frameMPFSize;
            if (findMPF(file + start, size, &frameMPF, &frameMPFSize) && tiffOpen(frameMPF, frameMPFSize, &frameTIFF) &&
                t32(&frameTIFF, 4, &frameIFD))
                attributeTIFF = &frameTIFF;
        }
        s->frames[i] = (MPOFrame){ start, size, frameDictionary(attributes, attributeTIFF, frameIFD) };
        s->count = i + 1;
    }
    if (!s->count) {
        releaseMPO(s);
        return NULL;
    }
    return s;
}

static void *parseMPO(CFDataRef data, bool final, IIOSourceStatus *status)
{
    const uint8_t *file = CFDataGetBytePtr(data);
    size_t length = (size_t)CFDataGetLength(data);
    if (length < 4) {
        *status = final ? -4 : -1;
        return NULL;
    }
    bool truncated = false;
    MPOSource *s = parseIndex(file, length, &truncated);
    if (!s)
        s = primaryOnly(length);
    *status = s ? (truncated && !final ? -1 : 0) : -4;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatMPO, parseMPO, releaseMPO);
}

/* ---- ImageIO callbacks ----------------------------------------------------------------------- */

static size_t mpoCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    MPOSource *s = source ? source->parsed : NULL;
    if (status)
        *status = source ? source->status : -4;
    size_t count = s ? s->count : 0;
    IIOPlusSourceRelease(source);
    return count;
}

static void mpoAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    MPOSource *s = source ? source->parsed : NULL;
    if (status)
        *status = source ? source->status : -4;
    if (s && s->indexed && imageSource) {
        int32_t count = (int32_t)s->count;
        CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &count);
        gIIOPlusHost->sourceAddProperty(imageSource, kMPODictionary, CFSTR("MPFormatVersion"), CFSTR("1"));
        if (number) {
            gIIOPlusHost->sourceAddProperty(imageSource, kMPODictionary, CFSTR("MPNumberOfImages"), number);
            CFRelease(number);
        }
    }
    IIOPlusSourceRelease(source);
}

static bool mpoInit(IIOPluginRef plugin, size_t index, void *options)
{
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    MPOSource *s = source ? source->parsed : NULL;
    bool okay = false;
    if (s && index < s->count && gIIOPlusHost->pluginInitJPEGAtOffset) {
        const MPOFrame *frame = &s->frames[index];
        okay = gIIOPlusHost->pluginInitJPEGAtOffset(plugin, index, frame->offset, frame->size, options != NULL,
                                                    options, 0x4d504f20u /* 'MPO ' */, NULL);
        CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
        if (frame->properties && properties && CFGetTypeID(properties) == CFDictionaryGetTypeID())
            CFDictionarySetValue(properties, kMPODictionary, frame->properties);
    }
    IIOPlusSourceRelease(source);
    return okay;
}

static const IIOPlusFormatCallbacks callbacks = {
    .imageCount = mpoCount,
    .addSourceProperties = mpoAddSourceProperties,
    .initWithOptions = mpoInit,
};

__attribute__((visibility("default")))
const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    IIOPlusEngineSetHost(host);
    return format == IIOPlusFormatMPO ? &callbacks : NULL;
}
