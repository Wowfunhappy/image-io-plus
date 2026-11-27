/*
 * A bounded reader for EXIF blobs embedded in the new formats: IFD0 ({TIFF}), the Exif IFD
 * ({Exif}) and the GPS IFD ({GPS}), limited to the tags below. Every offset is checked against the
 * blob; MakerNotes and thumbnails are not read.
 */
#include "EngineSupport.h"

#include <string.h>

typedef struct Reader {
    const uint8_t *base;
    size_t length;
    bool bigEndian;
} Reader;

static bool read16(const Reader *r, size_t offset, uint32_t *value)
{
    if (offset > r->length || r->length - offset < 2)
        return false;
    const uint8_t *p = r->base + offset;
    *value = r->bigEndian ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0];
    return true;
}

static bool read32(const Reader *r, size_t offset, uint32_t *value)
{
    if (offset > r->length || r->length - offset < 4)
        return false;
    const uint8_t *p = r->base + offset;
    *value = r->bigEndian ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                          : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    return true;
}

enum { kByte = 1, kASCII = 2, kShort = 3, kLong = 4, kRational = 5, kUndefined = 7, kSLong = 9, kSRational = 10 };

static size_t typeSize(uint32_t type)
{
    switch (type) {
    case kByte: case kASCII: case kUndefined: return 1;
    case kShort: return 2;
    case kLong: case kSLong: return 4;
    case kRational: case kSRational: return 8;
    default: return 0;
    }
}

typedef struct Entry {
    uint32_t tag, type, count;
    size_t dataOffset; /* within the blob */
} Entry;

static bool entryAt(const Reader *r, size_t offset, Entry *e)
{
    uint32_t tag, type, count;
    if (!read16(r, offset, &tag) || !read16(r, offset + 2, &type) || !read32(r, offset + 4, &count))
        return false;
    size_t size = typeSize(type), total;
    if (size == 0 || count == 0 || count > 65536 || !IIOPlusMul(size, count, &total))
        return false;
    size_t dataOffset = offset + 8;
    if (total > 4) {
        uint32_t pointer;
        if (!read32(r, offset + 8, &pointer))
            return false;
        dataOffset = pointer;
    }
    if (dataOffset > r->length || r->length - dataOffset < total)
        return false;
    *e = (Entry){ tag, type, count, dataOffset };
    return true;
}

static bool numberAt(const Reader *r, const Entry *e, uint32_t index, double *value)
{
    uint32_t a, b;
    size_t offset = e->dataOffset + index * typeSize(e->type);
    switch (e->type) {
    case kByte: case kUndefined: *value = r->base[offset]; return true;
    case kShort: if (!read16(r, offset, &a)) return false; *value = a; return true;
    case kLong: if (!read32(r, offset, &a)) return false; *value = a; return true;
    case kSLong: if (!read32(r, offset, &a)) return false; *value = (int32_t)a; return true;
    case kRational:
        if (!read32(r, offset, &a) || !read32(r, offset + 4, &b) || b == 0) return false;
        *value = (double)a / b; return true;
    case kSRational:
        if (!read32(r, offset, &a) || !read32(r, offset + 4, &b) || b == 0) return false;
        *value = (double)(int32_t)a / (int32_t)b; return true;
    default: return false;
    }
}

static CFTypeRef copyValue(const Reader *r, const Entry *e, bool forceArray)
{
    if (e->type == kASCII) {
        size_t n = e->count;
        while (n && r->base[e->dataOffset + n - 1] == 0)
            n--;
        if (n == 0)
            return NULL;
        CFStringRef s = CFStringCreateWithBytes(kCFAllocatorDefault, r->base + e->dataOffset, (CFIndex)n,
                                                kCFStringEncodingUTF8, false);
        if (!s)
            s = CFStringCreateWithBytes(kCFAllocatorDefault, r->base + e->dataOffset, (CFIndex)n,
                                        kCFStringEncodingISOLatin1, false);
        return s;
    }
    if (e->count == 1 && !forceArray) {
        double v;
        return numberAt(r, e, 0, &v) ? CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &v) : NULL;
    }
    CFMutableArrayRef array = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    uint32_t count = e->count < 64 ? e->count : 64;
    for (uint32_t i = 0; array && i < count; i++) {
        double v;
        if (!numberAt(r, e, i, &v))
            break;
        CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &v);
        if (number) {
            CFArrayAppendValue(array, number);
            CFRelease(number);
        }
    }
    return array;
}

typedef struct TagKey { uint16_t tag; const CFStringRef *key; bool array; } TagKey;

static const TagKey kTIFFTags[] = {
    { 0x010e, &kCGImagePropertyTIFFImageDescription }, { 0x010f, &kCGImagePropertyTIFFMake },
    { 0x0110, &kCGImagePropertyTIFFModel }, { 0x0112, &kCGImagePropertyTIFFOrientation },
    { 0x011a, &kCGImagePropertyTIFFXResolution }, { 0x011b, &kCGImagePropertyTIFFYResolution },
    { 0x0128, &kCGImagePropertyTIFFResolutionUnit }, { 0x0131, &kCGImagePropertyTIFFSoftware },
    { 0x0132, &kCGImagePropertyTIFFDateTime }, { 0x013b, &kCGImagePropertyTIFFArtist },
    { 0x8298, &kCGImagePropertyTIFFCopyright },
};

static const TagKey kExifTags[] = {
    { 0x829a, &kCGImagePropertyExifExposureTime }, { 0x829d, &kCGImagePropertyExifFNumber },
    { 0x8822, &kCGImagePropertyExifExposureProgram }, { 0x8827, &kCGImagePropertyExifISOSpeedRatings, true },
    { 0x9000, &kCGImagePropertyExifVersion, true }, { 0x9003, &kCGImagePropertyExifDateTimeOriginal },
    { 0x9004, &kCGImagePropertyExifDateTimeDigitized }, { 0x9201, &kCGImagePropertyExifShutterSpeedValue },
    { 0x9202, &kCGImagePropertyExifApertureValue }, { 0x9203, &kCGImagePropertyExifBrightnessValue },
    { 0x9204, &kCGImagePropertyExifExposureBiasValue }, { 0x9205, &kCGImagePropertyExifMaxApertureValue },
    { 0x9206, &kCGImagePropertyExifSubjectDistance },
    { 0x9207, &kCGImagePropertyExifMeteringMode }, { 0x9208, &kCGImagePropertyExifLightSource },
    { 0x9209, &kCGImagePropertyExifFlash }, { 0x920a, &kCGImagePropertyExifFocalLength },
    { 0x9290, &kCGImagePropertyExifSubsecTime }, { 0x9291, &kCGImagePropertyExifSubsecTimeOrginal },
    { 0x9292, &kCGImagePropertyExifSubsecTimeDigitized }, { 0xa001, &kCGImagePropertyExifColorSpace },
    { 0xa002, &kCGImagePropertyExifPixelXDimension }, { 0xa003, &kCGImagePropertyExifPixelYDimension },
    { 0xa217, &kCGImagePropertyExifSensingMethod }, { 0xa301, &kCGImagePropertyExifSceneType },
    { 0xa401, &kCGImagePropertyExifCustomRendered }, { 0xa402, &kCGImagePropertyExifExposureMode },
    { 0xa403, &kCGImagePropertyExifWhiteBalance },
    { 0xa404, &kCGImagePropertyExifDigitalZoomRatio }, { 0xa405, &kCGImagePropertyExifFocalLenIn35mmFilm },
    { 0xa406, &kCGImagePropertyExifSceneCaptureType }, { 0xa408, &kCGImagePropertyExifContrast },
    { 0xa409, &kCGImagePropertyExifSaturation }, { 0xa40a, &kCGImagePropertyExifSharpness },
    { 0xa40c, &kCGImagePropertyExifSubjectDistRange }, { 0xa431, &kCGImagePropertyExifBodySerialNumber },
    { 0xa432, &kCGImagePropertyExifLensSpecification, true }, { 0xa433, &kCGImagePropertyExifLensMake },
    { 0xa434, &kCGImagePropertyExifLensModel },
};

static const TagKey kGPSTags[] = {
    { 0x0001, &kCGImagePropertyGPSLatitudeRef }, { 0x0003, &kCGImagePropertyGPSLongitudeRef },
    { 0x0005, &kCGImagePropertyGPSAltitudeRef }, { 0x0006, &kCGImagePropertyGPSAltitude },
    { 0x000c, &kCGImagePropertyGPSSpeedRef }, { 0x000d, &kCGImagePropertyGPSSpeed },
    { 0x0010, &kCGImagePropertyGPSImgDirectionRef }, { 0x0011, &kCGImagePropertyGPSImgDirection },
    { 0x001d, &kCGImagePropertyGPSDateStamp },
};

#define kMaxEntries 512

/* Reads one IFD into `dictionary`; reports the Exif and GPS IFD offsets found in it. */
static void readIFD(const Reader *r, size_t offset, const TagKey *tags, size_t tagCount,
                    CFMutableDictionaryRef dictionary, uint32_t *exifIFD, uint32_t *gpsIFD, bool gps)
{
    uint32_t count;
    if (!read16(r, offset, &count) || count > kMaxEntries)
        return;
    for (uint32_t i = 0; i < count; i++) {
        Entry e;
        if (!entryAt(r, offset + 2 + i * 12, &e))
            continue;
        if (exifIFD && e.tag == 0x8769 && (e.type == kLong || e.type == kShort)) {
            double v; if (numberAt(r, &e, 0, &v)) *exifIFD = (uint32_t)v;
            continue;
        }
        if (gpsIFD && e.tag == 0x8825 && (e.type == kLong || e.type == kShort)) {
            double v; if (numberAt(r, &e, 0, &v)) *gpsIFD = (uint32_t)v;
            continue;
        }
        if (gps && (e.tag == 0x0002 || e.tag == 0x0004) && e.type == kRational && e.count == 3) {
            /* Degrees, minutes, seconds as one decimal degree value, as ImageIO reports it. */
            double d, m, s;
            if (numberAt(r, &e, 0, &d) && numberAt(r, &e, 1, &m) && numberAt(r, &e, 2, &s))
                IIOPlusSetNumber(dictionary, e.tag == 0x0002 ? kCGImagePropertyGPSLatitude : kCGImagePropertyGPSLongitude,
                                 d + m / 60 + s / 3600);
            continue;
        }
        if (gps && e.tag == 0x0007 && e.type == kRational && e.count == 3) {
            double h, m, s;
            if (numberAt(r, &e, 0, &h) && numberAt(r, &e, 1, &m) && numberAt(r, &e, 2, &s)) {
                CFStringRef t = CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%02d:%02d:%02d"),
                                                         (int)h, (int)m, (int)s);
                if (t) { CFDictionarySetValue(dictionary, kCGImagePropertyGPSTimeStamp, t); CFRelease(t); }
            }
            continue;
        }
        for (size_t t = 0; t < tagCount; t++) {
            if (tags[t].tag != e.tag)
                continue;
            CFTypeRef value = copyValue(r, &e, tags[t].array);
            if (value) {
                CFDictionarySetValue(dictionary, *tags[t].key, value);
                CFRelease(value);
            }
            break;
        }
    }
}

static bool openReader(const uint8_t *exif, size_t length, Reader *r, uint32_t *ifd0)
{
    if (!exif)
        return false;
    if (length >= 6 && memcmp(exif, "Exif\0\0", 6) == 0) {
        exif += 6;
        length -= 6;
    }
    if (length < 8)
        return false;
    if (memcmp(exif, "II*\0", 4) == 0)
        r->bigEndian = false;
    else if (memcmp(exif, "MM\0*", 4) == 0)
        r->bigEndian = true;
    else
        return false;
    r->base = exif;
    r->length = length;
    return read32(r, 4, ifd0);
}

static void addDictionary(CFMutableDictionaryRef properties, CFStringRef key, CFMutableDictionaryRef dictionary)
{
    if (CFDictionaryGetCount(dictionary) > 0)
        CFDictionarySetValue(properties, key, dictionary);
    CFRelease(dictionary);
}

static CFMutableDictionaryRef mutableSubdictionary(CFDictionaryRef properties, CFStringRef key)
{
    CFTypeRef current = CFDictionaryGetValue(properties, key);
    if (current && CFGetTypeID(current) == CFDictionaryGetTypeID())
        return CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, (CFDictionaryRef)current);
    return CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
}

void IIOPlusAddExifProperties(CFMutableDictionaryRef properties, const uint8_t *exif, size_t length,
                              bool includeOrientation)
{
    Reader r;
    uint32_t ifd0, exifIFD = 0, gpsIFD = 0;
    if (!properties || !openReader(exif, length, &r, &ifd0))
        return;
    /* PSD can carry independent Exif 1 (1058) and Exif 3 (1059) resources. Preserve keys already
     * decoded from an earlier resource rather than replacing each legacy subdictionary wholesale. */
    CFMutableDictionaryRef tiff = mutableSubdictionary(properties, kCGImagePropertyTIFFDictionary);
    CFMutableDictionaryRef exifDictionary = mutableSubdictionary(properties, kCGImagePropertyExifDictionary);
    CFMutableDictionaryRef gps = mutableSubdictionary(properties, kCGImagePropertyGPSDictionary);
    if (!tiff || !exifDictionary || !gps) {
        if (tiff) CFRelease(tiff);
        if (exifDictionary) CFRelease(exifDictionary);
        if (gps) CFRelease(gps);
        return;
    }
    readIFD(&r, ifd0, kTIFFTags, sizeof kTIFFTags / sizeof kTIFFTags[0], tiff, &exifIFD, &gpsIFD, false);
    if (exifIFD && exifIFD != ifd0)
        readIFD(&r, exifIFD, kExifTags, sizeof kExifTags / sizeof kExifTags[0], exifDictionary, NULL, NULL, false);
    if (gpsIFD && gpsIFD != ifd0 && gpsIFD != exifIFD)
        readIFD(&r, gpsIFD, kGPSTags, sizeof kGPSTags / sizeof kGPSTags[0], gps, NULL, NULL, true);
    if (!includeOrientation)
        CFDictionaryRemoveValue(tiff, kCGImagePropertyTIFFOrientation);
    addDictionary(properties, kCGImagePropertyTIFFDictionary, tiff);
    addDictionary(properties, kCGImagePropertyExifDictionary, exifDictionary);
    addDictionary(properties, kCGImagePropertyGPSDictionary, gps);
}

int IIOPlusExifOrientation(const uint8_t *exif, size_t length)
{
    Reader r;
    uint32_t ifd0, count;
    if (!openReader(exif, length, &r, &ifd0) || !read16(&r, ifd0, &count) || count > kMaxEntries)
        return 0;
    for (uint32_t i = 0; i < count; i++) {
        Entry e;
        double v;
        if (entryAt(&r, ifd0 + 2 + i * 12, &e) && e.tag == 0x0112 && e.type == kShort && numberAt(&r, &e, 0, &v))
            return v >= 1 && v <= 8 ? (int)v : 0;
    }
    return 0;
}
