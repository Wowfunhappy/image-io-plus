/* Bounded SGI RGB reader: planar raw or RLE, one to four channels, 8 or 16 bits. */
#include "../Common/EngineSupport.h"

#include <dispatch/dispatch.h>

#include <stdlib.h>
#include <string.h>

typedef struct SGISource {
    size_t width, height, channels, bytesPerSample;
    bool rle;
    uint32_t *rowOffsets;
    uint32_t *rowSizes;
} SGISource;

static uint16_t be16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void releaseSGI(void *parsed)
{
    SGISource *s = parsed;
    free(s->rowOffsets);
    free(s->rowSizes);
    free(s);
}

static void *parseSGI(CFDataRef data, bool final, IIOSourceStatus *status)
{
    const uint8_t *p = CFDataGetBytePtr(data);
    size_t length = (size_t)CFDataGetLength(data);
    if (length < 512) {
        *status = final ? -5 : -2;
        return NULL;
    }
    if (be16(p) != 474 || p[2] > 1 || (p[3] != 1 && p[3] != 2) ||
        be16(p + 4) < 1 || be16(p + 4) > 3 || be32(p + 104) != 0) {
        *status = -4;
        return NULL;
    }
    SGISource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->rle = p[2] == 1;
    s->bytesPerSample = p[3];
    s->width = be16(p + 6);
    s->height = be16(p + 8);
    s->channels = be16(p + 10);
    /* DIMENSION 1 is a single row and 1 or 2 a single channel; the SGI format says YSIZE and
     * ZSIZE are then ignored, and writers leave them 0 or stale. */
    if (be16(p + 4) == 1)
        s->height = 1;
    if (be16(p + 4) <= 2)
        s->channels = 1;
    if (!s->width || !s->height || !s->channels || s->channels > 4 ||
        s->width > IIOPLUS_MAX_DIMENSION || s->height > IIOPLUS_MAX_DIMENSION) {
        releaseSGI(s); *status = -4; return NULL;
    }
    size_t rows, samples, bytes;
    if (!IIOPlusMul(s->height, s->channels, &rows) ||
        !IIOPlusMul(rows, s->width, &samples) ||
        !IIOPlusMul(samples, s->bytesPerSample, &bytes)) {
        releaseSGI(s); *status = -4; return NULL;
    }
    if (!s->rle) {
        if (bytes > length - 512) {
            releaseSGI(s); *status = final ? -5 : -1; return NULL;
        }
    } else {
        size_t tableBytes;
        if (!IIOPlusMul(rows, 8, &tableBytes) || tableBytes > length - 512) {
            releaseSGI(s); *status = final ? -5 : -1; return NULL;
        }
        s->rowOffsets = calloc(rows, sizeof *s->rowOffsets);
        s->rowSizes = calloc(rows, sizeof *s->rowSizes);
        if (!s->rowOffsets || !s->rowSizes) {
            releaseSGI(s); return NULL;
        }
        const uint8_t *sizes = p + 512 + rows * 4;
        size_t dataStart = 512 + tableBytes;
        for (size_t i = 0; i < rows; i++) {
            uint32_t offset = be32(p + 512 + i * 4), size = be32(sizes + i * 4);
            if (offset < dataStart || size < s->bytesPerSample || offset > length || size > length - offset) {
                releaseSGI(s); *status = final ? -4 : -1; return NULL;
            }
            s->rowOffsets[i] = offset;
            s->rowSizes[i] = size;
        }
    }
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatSGI, parseSGI, releaseSGI);
}

static size_t sgiCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    size_t count = source && source->parsed ? 1 : 0;
    if (status) *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
    return count;
}

static void sgiAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource,
                                   IIOSourceStatus *status)
{
    (void)imageSource;
    IIOPlusSource *source = sourceFor(session);
    if (status) *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
}

typedef struct SGIDecode { IIOPlusSource *source; } SGIDecode;

static void releaseDecode(void *context)
{
    SGIDecode *decode = context;
    IIOPlusSourceRelease(decode->source);
    free(decode);
}

static bool decodeRLE8(const uint8_t *p, size_t length, uint8_t *out, size_t width)
{
    size_t at = 0, x = 0;
    while (at < length) {
        uint8_t control = p[at++];
        size_t count = control & 0x7f;
        if (!count)
            return x == width;
        if (count > width - x)
            return false;
        if (control & 0x80) {
            if (count > length - at) return false;
            memcpy(out + x, p + at, count); at += count;
        } else {
            if (at >= length) return false;
            memset(out + x, p[at++], count);
        }
        x += count;
    }
    return false;
}

static bool decodeRLE16(const uint8_t *p, size_t length, uint8_t *out, size_t width)
{
    size_t at = 0, x = 0;
    while (at + 2 <= length) {
        uint16_t control = be16(p + at); at += 2;
        size_t count = control & 0x7f;
        if (!count)
            return x == width;
        if (count > width - x)
            return false;
        if (control & 0x80) {
            size_t bytes;
            if (!IIOPlusMul(count, 2, &bytes) || bytes > length - at) return false;
            memcpy(out + x * 2, p + at, bytes); at += bytes;
        } else {
            if (at + 2 > length) return false;
            for (size_t i = 0; i < count; i++) {
                out[(x + i) * 2] = p[at]; out[(x + i) * 2 + 1] = p[at + 1];
            }
            at += 2;
        }
        x += count;
    }
    return false;
}

static bool decodeSGI(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    SGIDecode *decode = context;
    SGISource *s = decode->source->parsed;
    const uint8_t *file = CFDataGetBytePtr(decode->source->data);
    size_t length = (size_t)CFDataGetLength(decode->source->data);
    size_t planeBytes;
    if (!IIOPlusMul(s->width, s->bytesPerSample, &planeBytes)) return false;
    uint8_t *plane = malloc(planeBytes);
    if (!plane) return false;
    size_t outputChannels = s->channels;
    bool okay = true;
    for (size_t c = 0; c < s->channels && okay; c++) {
        for (size_t y = 0; y < s->height && okay; y++) {
            size_t row = c * s->height + y;
            if (s->rle) {
                const uint8_t *encoded = file + s->rowOffsets[row];
                okay = s->bytesPerSample == 1 ?
                    decodeRLE8(encoded, s->rowSizes[row], plane, s->width) :
                    decodeRLE16(encoded, s->rowSizes[row], plane, s->width);
            } else {
                size_t offset = 512 + row * planeBytes;
                if (offset > length || planeBytes > length - offset) { okay = false; break; }
                memcpy(plane, file + offset, planeBytes);
            }
            uint8_t *out = pixels + (s->height - 1 - y) * bytesPerRow;
            for (size_t x = 0; x < s->width; x++) {
                if (s->bytesPerSample == 1)
                    out[x * outputChannels + c] = plane[x];
                else
                    ((uint16_t *)out)[x * outputChannels + c] = be16(plane + x * 2);
            }
        }
    }
    free(plane);
    return okay;
}

static bool sgiInit(IIOPluginRef plugin, size_t index)
{
    if (index != 0) return false;
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    SGISource *s = source ? source->parsed : NULL;
    if (!s) { IIOPlusSourceRelease(source); return false; }
    bool gray = s->channels <= 2, alpha = s->channels == 2 || s->channels == 4;
    /* As Apple's reader: DeviceGray for one or two channels, sRGB otherwise. */
    static CGColorSpaceRef deviceGray;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ deviceGray = CGColorSpaceCreateDeviceGray(); });
    CGColorSpaceRef color = gray ? deviceGray : IIOPlusSRGBColorSpace();
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->width, s->height, s->bytesPerSample * 8,
                              alpha, gray, 0, color);
    if (properties && !alpha) /* as Apple's reader: HasAlpha only when true, and no profile name */
        CFDictionaryRemoveValue(properties, kCGImagePropertyHasAlpha);
    if (properties)
        CFDictionaryRemoveValue(properties, kCGImagePropertyProfileName);
    SGIDecode *decode = calloc(1, sizeof *decode);
    if (!decode) { IIOPlusSourceRelease(source); return false; }
    decode->source = source;
    size_t outputChannels = s->channels;
    IIOPlusImageDescription description = {
        .width = s->width, .height = s->height,
        .bitsPerComponent = s->bytesPerSample * 8,
        .bitsPerPixel = outputChannels * s->bytesPerSample * 8,
        .bitmapInfo = (CGBitmapInfo)(alpha ? kCGImageAlphaLast : kCGImageAlphaNone),
        .colorSpace = color, .decode = decodeSGI, .context = decode, .releaseContext = releaseDecode,
    };
    if (s->bytesPerSample == 2)
        description.bitmapInfo |= kCGBitmapByteOrder16Host;
    if (!IIOPlusCheckGeometry(s->width, s->height, outputChannels * s->bytesPerSample,
                              &description.bytesPerRow, NULL)) {
        releaseDecode(decode); return false;
    }
    CGImageRef image = IIOPlusCreateLazyImage(&description);
    if (!image) return false;
    bool okay = IIOPlusPluginSetImageWithSpace(plugin, image, NULL); /* SGI embeds no profile */
    CGImageRelease(image);
    return okay;
}

static const IIOPlusFormatCallbacks callbacks = {
    .imageCount = sgiCount,
    .addSourceProperties = sgiAddSourceProperties,
    .init = sgiInit,
};

__attribute__((visibility("default")))
const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    IIOPlusEngineSetHost(host);
    return format == IIOPlusFormatSGI ? &callbacks : NULL;
}
