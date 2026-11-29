/*
 * QOI ("Quite OK Image") reader and writer on the reference qoi.h (deps: qoi, MIT).
 *
 * Reads 8-bit RGB and RGBA, in sRGB or, when the header says so, linear sRGB. qoi.h's decoder only
 * reads chunk bytes it has checked are there and fills any pixels past truncated data with the last
 * colour; the header is checked here first against ImageIO Plus's limits and qoi.h's own pixel cap,
 * so the decoder's int arithmetic stays in range. QOI carries no colour profile, so images are
 * written as sRGB (converted to it if needed), RGBA when they have alpha and RGB otherwise.
 */
#include "../Common/EngineSupport.h"

#define QOI_NO_STDIO
#define QOI_IMPLEMENTATION
#include <qoi.h>

#include <stdlib.h>
#include <string.h>

typedef struct QOISource {
    size_t width, height;
    bool alpha;
    CGColorSpaceRef colorSpace;
} QOISource;

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void releaseQOI(void *parsed)
{
    QOISource *s = parsed;
    if (s->colorSpace)
        CGColorSpaceRelease(s->colorSpace);
    free(s);
}

static void *parseQOI(CFDataRef data, bool final, IIOSourceStatus *status)
{
    const uint8_t *p = CFDataGetBytePtr(data);
    size_t length = (size_t)CFDataGetLength(data);
    if (length < QOI_HEADER_SIZE + sizeof qoi_padding) {
        *status = final ? -5 /* kCGImageStatusUnexpectedEOF */ : -2 /* kCGImageStatusReadingHeader */;
        return NULL;
    }
    if (!final) {
        /* QOI records no length: the image is complete only when the data is. */
        *status = -1; /* kCGImageStatusIncomplete */
        return NULL;
    }
    uint32_t width = be32(p + 4), height = be32(p + 8);
    uint8_t channels = p[12], colorSpace = p[13];
    size_t row;
    if (memcmp(p, "qoif", 4) != 0 || (channels != 3 && channels != 4) || colorSpace > 1 ||
        length > IIOPLUS_MAX_INPUT_BYTES || width == 0 || height == 0 ||
        height >= QOI_PIXELS_MAX / width || !IIOPlusCheckGeometry(width, height, 4, &row, NULL)) {
        *status = -4; /* kCGImageStatusInvalidData */
        return NULL;
    }
    QOISource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->width = width;
    s->height = height;
    s->alpha = channels == 4;
    /* Colour space 1 is "all channels linear": sRGB primaries with a linear transfer (H.273 1/8). */
    s->colorSpace = colorSpace == 1 ? IIOPlusColorSpaceFromCICP(1, 8, false)
                                    : CGColorSpaceRetain(IIOPlusSRGBColorSpace());
    if (!s->colorSpace) {
        releaseQOI(s);
        return NULL;
    }
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatQOI, parseQOI, releaseQOI);
}

static size_t qoiCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    size_t count = source && source->parsed ? 1 : 0;
    if (status)
        *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
    return count;
}

static void qoiAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource,
                                   IIOSourceStatus *status)
{
    (void)imageSource;
    IIOPlusSource *source = sourceFor(session);
    if (status)
        *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
}

typedef struct QOIDecode {
    IIOPlusSource *source;
} QOIDecode;

static void releaseDecode(void *context)
{
    QOIDecode *decode = context;
    IIOPlusSourceRelease(decode->source);
    free(decode);
}

static bool decodeQOI(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    QOIDecode *decode = context;
    QOISource *s = decode->source->parsed;
    CFDataRef data = decode->source->data;
    qoi_desc desc;
    uint8_t *rgba = qoi_decode(CFDataGetBytePtr(data), (int)CFDataGetLength(data), &desc, 4);
    if (!rgba)
        return false;
    bool ok = desc.width == s->width && desc.height == s->height;
    for (size_t y = 0; ok && y < s->height; y++)
        memcpy(pixels + y * bytesPerRow, rgba + y * s->width * 4, s->width * 4);
    QOI_FREE(rgba);
    return ok;
}

static bool qoiInit(IIOPluginRef plugin, size_t index)
{
    if (index != 0)
        return false;
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    QOISource *s = source ? source->parsed : NULL;
    if (!s) {
        IIOPlusSourceRelease(source);
        return false;
    }
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->width, s->height, 8, s->alpha, false, 0, s->colorSpace);
    QOIDecode *decode = calloc(1, sizeof *decode);
    if (!decode) {
        IIOPlusSourceRelease(source);
        return false;
    }
    decode->source = source; /* the decode context's reference */
    /* Decoded as RGBA; QOI's alpha is straight (not premultiplied), and RGB files have alpha 255. */
    IIOPlusImageDescription description = {
        .width = s->width, .height = s->height, .bitsPerComponent = 8, .bitsPerPixel = 32,
        .bitmapInfo = (CGBitmapInfo)(s->alpha ? kCGImageAlphaLast : kCGImageAlphaNoneSkipLast),
        .colorSpace = s->colorSpace, .decode = decodeQOI, .context = decode, .releaseContext = releaseDecode,
    };
    if (!IIOPlusCheckGeometry(s->width, s->height, 4, &description.bytesPerRow, NULL)) {
        releaseDecode(decode);
        return false;
    }
    CGImageRef image = IIOPlusCreateLazyImage(&description);
    if (!image)
        return false;
    bool ok = IIOPlusPluginSetImage(plugin, image);
    CGImageRelease(image);
    return ok;
}

static bool qoiWrite(IIOWriteSessionRef session, CFDictionaryRef destinationProperties, CFArrayRef images,
                     CFArrayRef imageProperties)
{
    (void)destinationProperties;
    (void)imageProperties;
    if (!session || !images || CFArrayGetCount(images) != 1)
        return false;
    IIOPlusRenderedImage rendered;
    if (!IIOPlusRenderDestinationImageSRGB((IIOPixelDataProviderRef)CFArrayGetValueAtIndex(images, 0), &rendered))
        return false;
    bool ok = rendered.width <= UINT32_MAX && rendered.height <= UINT32_MAX &&
              rendered.height < QOI_PIXELS_MAX / rendered.width;
    unsigned channels = rendered.hasAlpha ? 4 : 3;
    uint8_t *packed = NULL;
    size_t packedRow = 0, packedBytes = 0;
    if (ok)
        ok = IIOPlusMul(rendered.width, channels, &packedRow) && IIOPlusMul(packedRow, rendered.height, &packedBytes) &&
             (packed = malloc(packedBytes)) != NULL;
    for (size_t y = 0; ok && y < rendered.height; y++) {
        const uint8_t *in = rendered.pixels + y * rendered.bytesPerRow;
        uint8_t *out = packed + y * packedRow;
        if (channels == 4) {
            memcpy(out, in, packedRow);
        } else {
            for (size_t x = 0; x < rendered.width; x++, in += 4, out += 3) {
                out[0] = in[0]; out[1] = in[1]; out[2] = in[2];
            }
        }
    }
    void *encoded = NULL;
    int encodedLength = 0;
    if (ok) {
        qoi_desc desc = { (unsigned)rendered.width, (unsigned)rendered.height, (unsigned char)channels, QOI_SRGB };
        encoded = qoi_encode(packed, &desc, &encodedLength);
        ok = encoded && encodedLength > 0 && IIOPlusWriteAll(session, encoded, (size_t)encodedLength);
    }
    if (encoded)
        QOI_FREE(encoded);
    free(packed);
    IIOPlusRenderedImageFree(&rendered);
    return ok;
}

static const IIOPlusFormatCallbacks callbacks = {
    .imageCount = qoiCount,
    .addSourceProperties = qoiAddSourceProperties,
    .init = qoiInit,
    .write = qoiWrite,
};

__attribute__((visibility("default")))
const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    IIOPlusEngineSetHost(host);
    return format == IIOPlusFormatQOI ? &callbacks : NULL;
}
