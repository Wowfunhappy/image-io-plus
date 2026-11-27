/*
 * Bounded composite-image PSD reader, replacing ImageIO's (CVE-2024-40777). Layers are skipped;
 * the merged image and the common image resources are read. Output follows Apple's reader:
 * - 8-bit RGB without alpha is delivered as 32-bit RGBX (kCGImageAlphaNoneSkipLast);
 * - bitmap, duotone and profile-less greyscale images are 8-bit DeviceGray;
 * - an extra channel is alpha. When the layer count is negative it holds the merged
 *   transparency, and Photoshop has matted the composite against white: the white is removed and
 *   the result delivered premultiplied, as Apple's reader did. Otherwise alpha is straight.
 */
#include "../Common/EngineSupport.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct Blob { const uint8_t *p; size_t size; } Blob;
typedef struct PSDSource {
    size_t width, height, channels, depth, rowBytes, imageOffset;
    uint16_t mode, compression;
    bool mergedTransparency; /* negative layer count: the first extra channel is the merged alpha */
    Blob palette, icc, exif, iptc, xmp, thumbnail, layers;
    uint16_t *rleSizes;
    size_t rleCount, rleDataOffset;
    CGColorSpaceRef colorSpace;
} PSDSource;

static uint16_t be16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool takeSection(const uint8_t *file, size_t length, size_t *at, Blob *blob)
{
    if (*at > length || length - *at < 4) return false;
    uint32_t size = be32(file + *at); *at += 4;
    if (size > length - *at) return false;
    if (blob) *blob = (Blob){ file + *at, size };
    *at += size;
    return true;
}

static void resource(PSDSource *s, uint16_t id, const uint8_t *p, size_t size)
{
    Blob value = { p, size };
    switch (id) {

    case 1028: s->iptc = value; break;
    case 1033: case 1036: s->thumbnail = value; break;
    case 1039: s->icc = value; break;
    case 1058: s->exif = value; break;
    case 1060: s->xmp = value; break;
    default: break;
    }
}

static bool parseResources(PSDSource *s, Blob resources)
{
    size_t at = 0;
    while (at < resources.size) {
        if (resources.size - at < 7 || (memcmp(resources.p + at, "8BIM", 4) &&
                                        memcmp(resources.p + at, "MeSa", 4))) return false;
        uint16_t id = be16(resources.p + at + 4);
        size_t nameLength = resources.p[at + 6];
        size_t nameField = (1 + nameLength + 1) & ~(size_t)1;
        if (nameField > resources.size - at - 6) return false;
        size_t sizeAt = at + 6 + nameField;
        if (resources.size - sizeAt < 4) return false;
        uint32_t size = be32(resources.p + sizeAt);
        size_t dataAt = sizeAt + 4;
        if (size > resources.size - dataAt) return false;
        resource(s, id, resources.p + dataAt, size);
        size_t padded = ((size_t)size + 1) & ~(size_t)1;
        if (padded > resources.size - dataAt) return false;
        at = dataAt + padded;
    }
    return true;
}

static size_t baseChannels(uint16_t mode)
{
    switch (mode) {
    case 0: case 1: case 2: case 8: return 1;
    case 3: case 9: return 3;
    case 4: return 4;
    default: return 0;
    }
}

static void releasePSD(void *parsed)
{
    PSDSource *s = parsed;
    if (!s) return;
    free(s->rleSizes);
    if (s->colorSpace) CGColorSpaceRelease(s->colorSpace);
    free(s);
}

static void *parsePSD(CFDataRef data, bool final, IIOSourceStatus *status)
{
    const uint8_t *file = CFDataGetBytePtr(data);
    size_t length = (size_t)CFDataGetLength(data);
    if (length < 26) { *status = final ? -5 : -2; return NULL; }
    if (memcmp(file, "8BPS", 4) || be16(file + 4) != 1 || memcmp(file + 6, "\0\0\0\0\0\0", 6)) {
        *status = -4; return NULL;
    }
    PSDSource *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->channels = be16(file + 12); s->height = be32(file + 14); s->width = be32(file + 18);
    s->depth = be16(file + 22); s->mode = be16(file + 24);
    size_t colors = baseChannels(s->mode), outputRow;
    bool validDepth = s->depth == 8 || s->depth == 16 || s->depth == 32;
    if (s->mode == 0) validDepth = s->depth == 1;
    if (s->mode == 2) validDepth = s->depth == 8;
    if (!colors || !validDepth || s->channels < colors || s->channels > 56 ||
        !IIOPlusCheckGeometry(s->width, s->height, 4, &outputRow, NULL)) {
        releasePSD(s); *status = -4; return NULL;
    }
    if (s->depth == 1)
        s->rowBytes = (s->width + 7) / 8;
    else if (!IIOPlusMul(s->width, s->depth / 8, &s->rowBytes)) {
        releasePSD(s); *status = -4; return NULL;
    }
    size_t at = 26;
    Blob colorData, resources, layers;
    if (!takeSection(file, length, &at, &colorData) || !takeSection(file, length, &at, &resources) ||
        !parseResources(s, resources) || !takeSection(file, length, &at, &layers) || length - at < 2) {
        releasePSD(s); *status = final ? -5 : -1; return NULL;
    }
    if (layers.size >= 6 && be32(layers.p) >= 2)
        s->mergedTransparency = (int16_t)be16(layers.p + 4) < 0;
    s->layers = layers;
    if (s->mode == 2) {
        if (colorData.size < 768) { releasePSD(s); *status = -4; return NULL; }
        s->palette = colorData;
    }
    s->imageOffset = at;
    s->compression = be16(file + at); at += 2;
    size_t rows;
    if (s->compression > 3 || !IIOPlusMul(s->channels, s->height, &rows)) {
        releasePSD(s); *status = -4; return NULL;
    }
    if (s->compression == 0) {
        size_t bytes;
        if (!IIOPlusMul(rows, s->rowBytes, &bytes) || bytes > length - at) {
            releasePSD(s); *status = final ? -5 : -1; return NULL;
        }
    } else if (s->compression == 1) {
        size_t tableBytes;
        if (!IIOPlusMul(rows, 2, &tableBytes) || tableBytes > length - at) {
            releasePSD(s); *status = final ? -5 : -1; return NULL;
        }
        s->rleSizes = calloc(rows, sizeof *s->rleSizes);
        if (!s->rleSizes) { releasePSD(s); return NULL; }
        s->rleCount = rows; s->rleDataOffset = at + tableBytes;
        size_t encoded = 0;
        for (size_t i = 0; i < rows; i++) {
            s->rleSizes[i] = be16(file + at + i * 2);
            if (!IIOPlusAdd(encoded, s->rleSizes[i], &encoded)) {
                releasePSD(s); *status = -4; return NULL;
            }
        }
        if (encoded > length - s->rleDataOffset) {
            releasePSD(s); *status = final ? -5 : -1; return NULL;
        }
    } else if (!final) {
        releasePSD(s); *status = -1; return NULL;
    }
    bool gray = s->mode == 0 || s->mode == 1 || s->mode == 8;
    if (s->icc.p && s->mode != 2 && s->mode != 0 && s->mode != 8) {
        IIOPlusICCColorSpace model = gray ? IIOPlusICCGray :
            s->mode == 4 ? IIOPlusICCCMYK : s->mode == 9 ? IIOPlusICCLab : IIOPlusICCRGB;
        s->colorSpace = IIOPlusColorSpaceFromICCModel(s->icc.p, s->icc.size, model);
    }
    if (!s->colorSpace && gray)
        s->colorSpace = CGColorSpaceCreateDeviceGray();
    if (!s->colorSpace && s->mode == 4)
        s->colorSpace = CGColorSpaceCreateDeviceCMYK();
    if (!s->colorSpace && s->mode == 9) {
        const CGFloat white[] = { 0.9642, 1.0, 0.8249 }, black[] = { 0, 0, 0 }, range[] = { -128, 127, -128, 127 };
        s->colorSpace = CGColorSpaceCreateLab(white, black, range);
    }
    if (!s->colorSpace && s->mode == 2) {
        uint8_t table[768];
        for (size_t i = 0; i < 256; i++) {
            table[i * 3] = s->palette.p[i]; table[i * 3 + 1] = s->palette.p[256 + i];
            table[i * 3 + 2] = s->palette.p[512 + i];
        }
        CGColorSpaceRef base = s->icc.p ?
            IIOPlusColorSpaceFromICCModel(s->icc.p, s->icc.size, IIOPlusICCRGB) : NULL;
        if (!base) base = CGColorSpaceRetain(IIOPlusSRGBColorSpace());
        s->colorSpace = CGColorSpaceCreateIndexed(base, 255, table);
        CGColorSpaceRelease(base);
    }
    if (!s->colorSpace)
        s->colorSpace = CGColorSpaceRetain(IIOPlusSRGBColorSpace());
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatPSD, parsePSD, releasePSD);
}

static bool packBits(const uint8_t *p, size_t length, uint8_t *out, size_t wanted)
{
    size_t at = 0, used = 0;
    while (at < length && used < wanted) {
        int8_t control = (int8_t)p[at++];
        if (control >= 0) {
            size_t count = (size_t)control + 1;
            if (count > length - at || count > wanted - used) return false;
            memcpy(out + used, p + at, count); at += count; used += count;
        } else if (control != -128) {
            size_t count = (size_t)(1 - control);
            if (at >= length || count > wanted - used) return false;
            memset(out + used, p[at++], count); used += count;
        }
    }
    return used == wanted; /* writers may pad a row with no-op (0x80) bytes */
}

static uint8_t *planarPixels(IIOPlusSource *source, PSDSource *s)
{
    size_t rows = s->channels * s->height, bytes;
    if (!IIOPlusMul(rows, s->rowBytes, &bytes) || bytes > IIOPLUS_MAX_DECODED_BYTES) return NULL;
    uint8_t *out = malloc(bytes);
    if (!out) return NULL;
    const uint8_t *file = CFDataGetBytePtr(source->data);
    size_t length = (size_t)CFDataGetLength(source->data), at = s->imageOffset + 2;
    if (s->compression == 0) {
        memcpy(out, file + at, bytes);
        return out;
    }
    if (s->compression == 1) {
        at = s->rleDataOffset;
        for (size_t row = 0; row < rows; row++) {
            size_t encoded = s->rleSizes[row];
            if (at > length || encoded > length - at ||
                !packBits(file + at, encoded, out + row * s->rowBytes, s->rowBytes)) {
                free(out); return NULL;
            }
            at += encoded;
        }
        return out;
    }
    uLongf output = (uLongf)bytes;
    if (at > length || uncompress(out, &output, file + at, (uLong)(length - at)) != Z_OK || output != bytes) {
        free(out); return NULL;
    }
    if (s->compression == 3) {
        uint8_t *scratch = s->depth == 32 ? malloc(s->rowBytes) : NULL;
        if (s->depth == 32 && !scratch) { free(out); return NULL; }
        for (size_t row = 0; row < rows; row++) {
            uint8_t *p = out + row * s->rowBytes;
            if (s->depth == 16) {
                uint16_t previous = be16(p);
                for (size_t x = 1; x < s->width; x++) {
                    uint16_t value = (uint16_t)(be16(p + x * 2) + previous);
                    p[x * 2] = (uint8_t)(value >> 8); p[x * 2 + 1] = (uint8_t)value;
                    previous = value;
                }
            } else {
                for (size_t i = 1; i < s->rowBytes; i++) p[i] = (uint8_t)(p[i] + p[i - 1]);
                if (s->depth == 32) {
                    memcpy(scratch, p, s->rowBytes);
                    for (size_t x = 0; x < s->width; x++)
                        for (size_t byte = 0; byte < 4; byte++)
                            p[x * 4 + byte] = scratch[byte * s->width + x];
                }
            }
        }
        free(scratch);
    }
    return out;
}

typedef struct PSDDecode { IIOPlusSource *source; } PSDDecode;
static void releaseDecode(void *context)
{
    PSDDecode *decode = context; IIOPlusSourceRelease(decode->source); free(decode);
}

/* Output layout, shared by psdInit and decodePSD. */
typedef struct PSDLayout {
    size_t colors, alphaChannel, outputChannels, bitsPerComponent;
    bool alpha, premultiplied, skipLast;
} PSDLayout;

static PSDLayout layoutFor(const PSDSource *s)
{
    PSDLayout l = { baseChannels(s->mode), SIZE_MAX, 0, s->depth == 1 ? 8 : s->depth, false, false, false };
    l.alpha = s->depth != 1 && s->mode != 2 && s->mode != 8 && s->channels > l.colors;
    if (l.alpha)
        l.alphaChannel = l.colors;
    l.premultiplied = l.alpha && s->mergedTransparency && s->mode != 4;
    l.skipLast = !l.alpha && s->mode == 3 && s->depth == 8;
    l.outputChannels = l.colors + (l.alpha || l.skipLast ? 1 : 0);
    return l;
}

/* Photoshop mats a merged composite with transparency against white; the colour that remains
 * after removing the white is the premultiplied colour. */
static inline uint32_t unmatte(uint32_t c, uint32_t a, uint32_t max) { return c > max - a ? c - (max - a) : 0; }

static bool decodePSD(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    PSDDecode *decode = context;
    PSDSource *s = decode->source->parsed;
    uint8_t *planes = planarPixels(decode->source, s);
    if (!planes) return false;
    if (s->depth == 1) { /* 1 is black */
        for (size_t y = 0; y < s->height; y++)
            for (size_t x = 0; x < s->width; x++)
                pixels[y * bytesPerRow + x] = (planes[y * s->rowBytes + x / 8] & (0x80 >> (x & 7))) ? 0 : 255;
        free(planes);
        return true;
    }
    PSDLayout l = layoutFor(s);
    size_t planeSize = s->rowBytes * s->height;
    for (size_t y = 0; y < s->height; y++) for (size_t x = 0; x < s->width; x++) {
        if (s->depth == 8) {
            uint8_t *out = pixels + y * bytesPerRow + x * l.outputChannels;
            uint8_t a = l.alpha ? planes[l.alphaChannel * planeSize + y * s->rowBytes + x] : 255;
            for (size_t c = 0; c < l.colors; c++) {
                uint8_t v = planes[c * planeSize + y * s->rowBytes + x];
                out[c] = s->mode == 4 ? (uint8_t)~v : l.premultiplied ? (uint8_t)unmatte(v, a, 255) : v;
            }
            if (l.alpha || l.skipLast) out[l.colors] = a;
        } else if (s->depth == 16) {
            uint16_t *out = (uint16_t *)(pixels + y * bytesPerRow) + x * l.outputChannels;
            uint16_t a = l.alpha ? be16(planes + l.alphaChannel * planeSize + y * s->rowBytes + x * 2) : 65535;
            for (size_t c = 0; c < l.colors; c++) {
                uint16_t v = be16(planes + c * planeSize + y * s->rowBytes + x * 2);
                out[c] = s->mode == 4 ? (uint16_t)~v : l.premultiplied ? (uint16_t)unmatte(v, a, 65535) : v;
            }
            if (l.alpha) out[l.colors] = a;
        } else {
            float *out = (float *)(pixels + y * bytesPerRow) + x * l.outputChannels;
            float a = 1;
            if (l.alpha) {
                uint32_t bits = be32(planes + l.alphaChannel * planeSize + y * s->rowBytes + x * 4);
                memcpy(&a, &bits, 4); if (!isfinite(a)) a = 0;
            }
            for (size_t c = 0; c < l.colors; c++) {
                uint32_t bits = be32(planes + c * planeSize + y * s->rowBytes + x * 4);
                memcpy(&out[c], &bits, 4); if (!isfinite(out[c])) out[c] = 0;
                if (s->mode == 4) out[c] = 1 - out[c];
                else if (l.premultiplied) out[c] = out[c] > 1 - a ? out[c] - (1 - a) : 0;
            }
            if (l.alpha) out[l.colors] = a;
        }
    }
    free(planes);
    return true;
}

/* Layer names in record order, as Apple's reader reports them in {8BIM}/LayerNames for documents
 * with more than one layer: each record's Unicode name ('luni') or else its Pascal name (MacRoman),
 * leaving out, as Apple's does, the records named "</Layer group>" that close a layer group. */
static CFArrayRef copyLayerNames(const PSDSource *s)
{
    const uint8_t *p = s->layers.p;
    size_t size = s->layers.size;
    if (!p || size < 6)
        return NULL;
    uint32_t infoLength = be32(p);
    if (infoLength < 2 || infoLength > size - 4)
        return NULL;
    int count = (int16_t)be16(p + 4);
    if (count < 0)
        count = -count;
    if (count < 2 || count > 8192)
        return NULL;
    size_t end = 4 + (size_t)infoLength, at = 6;
    CFMutableArrayRef names = CFArrayCreateMutable(kCFAllocatorDefault, count, &kCFTypeArrayCallBacks);
    for (int i = 0; names && i < count; i++) {
        if (end - at < 18)
            break;
        uint16_t channels = be16(p + at + 16);
        /* bounds (16), channel count (2), channel info (6 each), then signature, blend key,
         * opacity, clipping, flags and filler (12) */
        size_t fixed = 18 + (size_t)channels * 6 + 12;
        if (channels > 56 || end - at < fixed + 4)
            break;
        uint32_t extra = be32(p + at + fixed);
        size_t extraAt = at + fixed + 4;
        if (extra > end - extraAt)
            break;
        size_t extraEnd = extraAt + extra, q = extraAt;
        bool bad = false;
        for (int part = 0; part < 2 && !bad; part++) { /* mask data, blending ranges */
            if (extraEnd - q < 4 || be32(p + q) > extraEnd - q - 4)
                bad = true;
            else
                q += 4 + be32(p + q);
        }
        if (bad || q >= extraEnd)
            break;
        size_t pascalAt = q, pascalLength = p[q];
        size_t padded = (pascalLength + 1 + 3) & ~(size_t)3;
        if (padded > extraEnd - q)
            break;
        q += padded;
        CFStringRef unicode = NULL;
        while (extraEnd - q >= 12 && (!memcmp(p + q, "8BIM", 4) || !memcmp(p + q, "8B64", 4))) {
            uint32_t key = be32(p + q + 4), length = be32(p + q + 8);
            if (length > extraEnd - q - 12)
                break;
            const uint8_t *data = p + q + 12;
            if (key == 0x6c756e69 /* luni */ && length >= 4 && !unicode) {
                uint32_t units = be32(data);
                if (units <= (length - 4) / 2) {
                    UniChar text[256];
                    size_t n = units < 256 ? units : 256;
                    for (size_t k = 0; k < n; k++)
                        text[k] = be16(data + 4 + k * 2);
                    while (n && !text[n - 1])
                        n--;
                    unicode = CFStringCreateWithCharacters(kCFAllocatorDefault, text, (CFIndex)n);
                }
            }
            /* Blocks are padded to even lengths; a final odd block may lack its pad byte. The
             * check above covers only the unpadded length, so stop here rather than step past
             * extraEnd, where the unsigned remainder would wrap. */
            size_t padded = ((size_t)length + 1) & ~(size_t)1;
            if (padded > extraEnd - q - 12)
                break;
            q += 12 + padded;
        }
        CFStringRef name = unicode ? CFRetain(unicode) :
            CFStringCreateWithBytes(kCFAllocatorDefault, p + pascalAt + 1, (CFIndex)pascalLength,
                                    kCFStringEncodingMacRoman, false);
        if (name && !CFEqual(name, CFSTR("</Layer group>")))
            CFArrayAppendValue(names, name);
        if (name)
            CFRelease(name);
        if (unicode)
            CFRelease(unicode);
        at = extraEnd;
    }
    if (names && !CFArrayGetCount(names)) {
        CFRelease(names);
        names = NULL;
    }
    return names;
}

/* Exported by ImageIO-1052, though not declared in the 10.9 SDK. */
extern const CFStringRef kCGImageSourceXMPSidecar __attribute__((weak_import));

/* Metadata as Apple's reader builds it: EXIF, IPTC and XMP blocks (or an XMP sidecar given in the
 * options) through ImageIO's own constructors, merged in that order. ImageIO derives the {Exif},
 * {TIFF}, {IPTC}, DPI and orientation properties from it. */
static void addMetadata(IIOPluginRef plugin, const PSDSource *s)
{
    CGMutableImageMetadataRef metadata = gIIOPlusHost->pluginGetMetadata(plugin);
    if (!metadata)
        return;
    CFDictionaryRef options = gIIOPlusHost->pluginGetOptions(plugin);
    CFDataRef sidecar = NULL;
    if (options && CFGetTypeID(options) == CFDictionaryGetTypeID()) {
        CFTypeRef value = &kCGImageSourceXMPSidecar && kCGImageSourceXMPSidecar ?
            CFDictionaryGetValue(options, kCGImageSourceXMPSidecar) : NULL;
        if (value && CFGetTypeID(value) == CFDataGetTypeID())
            sidecar = value;
    }
    CGImageMetadataRef parts[4] = { NULL, NULL, NULL, NULL };
    if (s->exif.p && s->exif.size <= UINT32_MAX)
        parts[0] = gIIOPlusHost->metadataFromExifBuffer(s->exif.p, (uint32_t)s->exif.size,
                                                       gIIOPlusHost->flagsFromImageSourceOptions(options));
    if (s->iptc.p && s->iptc.size <= UINT32_MAX)
        parts[1] = gIIOPlusHost->metadataFromIPTCBuffer(s->iptc.p, (uint32_t)s->iptc.size);
    if (!sidecar && s->xmp.p && s->xmp.size <= UINT32_MAX)
        parts[2] = gIIOPlusHost->metadataFromXMPBuffer(s->xmp.p, (uint32_t)s->xmp.size);
    if (sidecar)
        parts[3] = CGImageMetadataCreateFromXMPData(sidecar);
    for (int i = 0; i < 4; i++) {
        if (parts[i]) {
            gIIOPlusHost->metadataMerge(metadata, parts[i], options);
            CFRelease(parts[i]);
        }
    }
}

static size_t psdCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session); size_t count = source && source->parsed ? 1 : 0;
    if (status) *status = source ? source->status : -4; IIOPlusSourceRelease(source); return count;
}
static void psdAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    (void)imageSource; IIOPlusSource *source = sourceFor(session);
    if (status) *status = source ? source->status : -4; IIOPlusSourceRelease(source);
}

static bool psdInit(IIOPluginRef plugin, size_t index)
{
    if (index) return false;
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    PSDSource *s = source ? source->parsed : NULL;
    if (!s) { IIOPlusSourceRelease(source); return false; }
    bool gray = s->mode == 0 || s->mode == 1 || s->mode == 8;
    PSDLayout l = layoutFor(s);
    size_t bpc = l.bitsPerComponent, outputChannels = l.outputChannels;
    bool alpha = l.alpha;
    CGColorSpaceRef color = s->colorSpace;
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->width, s->height, s->depth, alpha, gray, 0, color);
    if (properties && !alpha)
        CFDictionaryRemoveValue(properties, kCGImagePropertyHasAlpha);
    if (properties && !s->icc.p) /* Apple names only embedded profiles */
        CFDictionaryRemoveValue(properties, kCGImagePropertyProfileName);
    CFArrayRef layerNames = copyLayerNames(s);
    if (properties && layerNames) {
        CFMutableDictionaryRef photoshop = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (photoshop) {
            CFDictionarySetValue(photoshop, kCGImageProperty8BIMLayerNames, layerNames);
            CFDictionarySetValue(properties, kCGImageProperty8BIMDictionary, photoshop);
            CFRelease(photoshop);
        }
    }
    if (layerNames) CFRelease(layerNames);
    addMetadata(plugin, s);
    PSDDecode *decode = calloc(1, sizeof *decode);
    if (!decode) { IIOPlusSourceRelease(source); return false; }
    decode->source = source;
    CGBitmapInfo info = l.premultiplied ? kCGImageAlphaPremultipliedLast : alpha ? kCGImageAlphaLast :
                        l.skipLast ? kCGImageAlphaNoneSkipLast : kCGImageAlphaNone;
    if (bpc == 16) info |= kCGBitmapByteOrder16Host;
    if (bpc == 32) info |= kCGBitmapFloatComponents | kCGBitmapByteOrder32Host;
    IIOPlusImageDescription description = { s->width, s->height, bpc, bpc * outputChannels, 0,
        info, color, decodePSD, decode, releaseDecode };
    if (!IIOPlusCheckGeometry(s->width, s->height, outputChannels * (bpc / 8), &description.bytesPerRow, NULL)) {
        releaseDecode(decode); return false;
    }
    CGImageRef image = IIOPlusCreateLazyImage(&description);
    if (!image) return false;
    /* Apple's reader names a profile only when the file embeds one. */
    bool okay = IIOPlusPluginSetImageWithSpace(plugin, image, s->icc.p ? color : NULL);
    CGImageRelease(image);
    if (properties && s->depth != bpc) /* bitmap: the file's depth, not the delivered one */
        IIOPlusSetInteger(properties, kCGImagePropertyDepth, (long long)s->depth);
    return okay;
}

static bool psdThumbnail(IIOPluginRef plugin, size_t index)
{
    if (index) return false;
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    PSDSource *s = source ? source->parsed : NULL;
    if (!s || s->thumbnail.size <= 28 || be32(s->thumbnail.p) != 1) {
        IIOPlusSourceRelease(source); return false;
    }
    CFDataRef jpeg = CFDataCreate(NULL, s->thumbnail.p + 28, (CFIndex)(s->thumbnail.size - 28));
    CGImageSourceRef nested = jpeg ? CGImageSourceCreateWithData(jpeg, NULL) : NULL;
    CGImageRef image = nested ? CGImageSourceCreateImageAtIndex(nested, 0, NULL) : NULL;
    if (jpeg) CFRelease(jpeg); if (nested) CFRelease(nested);
    bool okay = false;
    if (image) {
        CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
        IIOPlusSetBasicProperties(properties, CGImageGetWidth(image), CGImageGetHeight(image),
                                  CGImageGetBitsPerComponent(image),
                                  CGImageGetAlphaInfo(image) != kCGImageAlphaNone, false, 0,
                                  CGImageGetColorSpace(image));
        okay = IIOPlusPluginSetImage(plugin, image); CGImageRelease(image);
    }
    IIOPlusSourceRelease(source); return okay;
}

static const IIOPlusFormatCallbacks callbacks = {
    .imageCount = psdCount, .addSourceProperties = psdAddSourceProperties,
    .init = psdInit, .initThumbnail = psdThumbnail,
};

__attribute__((visibility("default")))
const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    IIOPlusEngineSetHost(host); return format == IIOPlusFormatPSD ? &callbacks : NULL;
}
