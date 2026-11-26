/*
 * AVIF source and destination engine, on libavif (AV1 decoding by dav1d, encoding by libaom).
 *
 * Images are delivered display-oriented: the clean aperture, rotation and mirror properties are
 * applied to the pixels, as libheif does for HEIF, so the orientation property is never reported.
 */
#include "../Common/EngineSupport.h"

#include <avif/avif.h>

#include <stdlib.h>
#include <string.h>

static CFStringRef const kAVIFDictionary = CFSTR("{AVIS}");

typedef struct AVIFSource {
    avifDecoder *decoder;
    uint32_t count;
    int nextFrame;               /* the frame decoder->image holds, or -1 */
    size_t width, height;        /* coded size */
    uint32_t depth;
    bool alpha, gray;
    IIOPlusTransform transform;
    size_t outWidth, outHeight;  /* displayed size */
    CGColorSpaceRef colorSpace;
    CFDataRef exif;
} AVIFSource;

static void releaseAVIFSource(void *parsed)
{
    AVIFSource *s = parsed;
    if (s->decoder)
        avifDecoderDestroy(s->decoder);
    if (s->colorSpace)
        CGColorSpaceRelease(s->colorSpace);
    if (s->exif)
        CFRelease(s->exif);
    free(s);
}

static void transformFor(const avifImage *image, IIOPlusTransform *t)
{
    *t = (IIOPlusTransform){ 0, 0, image->width, image->height, 0, -1 };
    if (image->transformFlags & AVIF_TRANSFORM_CLAP) {
        avifCropRect rect;
        avifDiagnostics diagnostics;
        if (avifCropRectFromCleanApertureBox(&rect, &image->clap, image->width, image->height, &diagnostics) &&
            rect.width > 0 && rect.height > 0) {
            t->cropX = rect.x;
            t->cropY = rect.y;
            t->cropWidth = rect.width;
            t->cropHeight = rect.height;
        }
    }
    if (image->transformFlags & AVIF_TRANSFORM_IROT)
        t->quarterTurnsCCW = image->irot.angle & 3;
    /* imir axis 0 exchanges top and bottom, 1 exchanges left and right (ISO/IEC 23008-12:2022). */
    if (image->transformFlags & AVIF_TRANSFORM_IMIR)
        t->mirrorAxis = image->imir.axis ? 0 : 1;
}

static void *parseAVIF(CFDataRef data, bool final, IIOSourceStatus *status)
{
    if (!final) {
        *status = -1; /* kCGImageStatusIncomplete */
        return NULL;
    }
    AVIFSource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->decoder = avifDecoderCreate();
    if (!s->decoder) {
        free(s);
        return NULL;
    }
    avifDecoder *d = s->decoder;
    d->imageSizeLimit = (uint32_t)(IIOPLUS_MAX_DECODED_BYTES / 8 > AVIF_DEFAULT_IMAGE_SIZE_LIMIT
                                       ? AVIF_DEFAULT_IMAGE_SIZE_LIMIT : IIOPLUS_MAX_DECODED_BYTES / 8);
    d->imageDimensionLimit = AVIF_DEFAULT_IMAGE_DIMENSION_LIMIT;
    d->imageCountLimit = IIOPLUS_MAX_FRAMES;
    d->strictFlags = AVIF_STRICT_DISABLED; /* accept files other decoders accept; limits still apply */
    if (avifDecoderSetIOMemory(d, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data)) != AVIF_RESULT_OK ||
        avifDecoderParse(d) != AVIF_RESULT_OK || d->imageCount <= 0) {
        releaseAVIFSource(s);
        *status = -4; /* kCGImageStatusInvalidData */
        return NULL;
    }
    const avifImage *image = d->image;
    s->count = (uint32_t)d->imageCount;
    /* dav1d keeps its worker threads for the life of its context. A still image is decoded with a
     * thread per processor and the codec released afterwards (decodeAVIF); a sequence keeps its
     * codec between frames, so it decodes on the calling thread rather than parking workers for as
     * long as the source is open. */
    d->maxThreads = s->count > 1 ? 1 : (int)IIOPlusProcessorCount();
    s->nextFrame = -1;
    s->width = image->width;
    s->height = image->height;
    s->depth = image->depth;
    s->alpha = d->alphaPresent;
    s->gray = image->yuvFormat == AVIF_PIXEL_FORMAT_YUV400;
    transformFor(image, &s->transform);
    IIOPlusTransformedSize(&s->transform, &s->outWidth, &s->outHeight);
    size_t row;
    if (!IIOPlusCheckGeometry(s->width, s->height, 8, &row, NULL)) {
        releaseAVIFSource(s);
        *status = -4;
        return NULL;
    }
    if (image->icc.size)
        s->colorSpace = IIOPlusColorSpaceFromICC(image->icc.data, image->icc.size, false);
    if (!s->colorSpace)
        s->colorSpace = IIOPlusColorSpaceFromCICP(image->colorPrimaries, image->transferCharacteristics, false);
    if (image->exif.size)
        s->exif = CFDataCreate(kCFAllocatorDefault, image->exif.data, (CFIndex)image->exif.size);
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatAVIF, parseAVIF, releaseAVIFSource);
}

static size_t avifImageCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    AVIFSource *s = source ? source->parsed : NULL;
    size_t count = s ? s->count : 0;
    if (status)
        *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
    return count;
}

static void avifAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    AVIFSource *s = source ? source->parsed : NULL;
    if (s && s->count > 1) {
        int repetitions = s->decoder->repetitionCount;
        IIOPlusAddSourceLoopCount(imageSource, kAVIFDictionary, repetitions < 0 ? 0 : repetitions + 1);
    }
    IIOPlusSourceRelease(source);
}

typedef struct DecodeContext {
    IIOPlusSource *source;
    uint32_t index;
} DecodeContext;

static void releaseDecodeContext(void *context)
{
    DecodeContext *c = context;
    IIOPlusSourceRelease(c->source);
    free(c);
}

static bool decodeAVIF(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    DecodeContext *c = context;
    AVIFSource *s = c->source->parsed;
    bool ok = false;
    pthread_mutex_lock(&c->source->lock);
    if ((int)c->index == s->nextFrame || avifDecoderNthImage(s->decoder, c->index) == AVIF_RESULT_OK) {
        s->nextFrame = (int)c->index;
        avifImage *image = s->decoder->image;
        if (image->width == s->width && image->height == s->height) {
            avifRGBImage rgb;
            avifRGBImageSetDefaults(&rgb, image);
            rgb.format = AVIF_RGB_FORMAT_RGBA;
            rgb.depth = s->depth > 8 ? 16 : 8;
            rgb.alphaPremultiplied = AVIF_TRUE;
            size_t bpp = rgb.depth == 16 ? 8 : 4;
            bool identity = IIOPlusTransformIsIdentity(&s->transform, s->width, s->height);
            size_t stagingRow = bytesPerRow;
            uint8_t *staging = pixels;
            if (!identity) {
                size_t bytes;
                staging = IIOPlusCheckGeometry(s->width, s->height, bpp, &stagingRow, &bytes) ? calloc(1, bytes) : NULL;
            }
            if (staging) {
                rgb.pixels = staging;
                rgb.rowBytes = (uint32_t)stagingRow;
                ok = avifImageYUVToRGB(image, &rgb) == AVIF_RESULT_OK;
                if (ok && !identity)
                    IIOPlusApplyTransform(&s->transform, staging, stagingRow, pixels, bytesPerRow, bpp);
                if (staging != pixels)
                    free(staging);
            }
        }
    }
    if (s->count == 1 && avifDecoderReset(s->decoder) == AVIF_RESULT_OK)
        s->nextFrame = -1; /* the codec and its threads are gone until the next decode */
    pthread_mutex_unlock(&c->source->lock);
    return ok;
}

static bool avifInit(IIOPluginRef plugin, size_t index)
{
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    AVIFSource *s = source ? source->parsed : NULL;
    if (!s || index >= s->count) {
        IIOPlusSourceRelease(source);
        return false;
    }
    bool sixteen = s->depth > 8;
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->outWidth, s->outHeight, s->depth, s->alpha, false, 0, s->colorSpace);
    if (s->exif)
        IIOPlusAddExifProperties(properties, CFDataGetBytePtr(s->exif), (size_t)CFDataGetLength(s->exif), false);
    if (s->count > 1) {
        avifImageTiming timing;
        pthread_mutex_lock(&source->lock);
        bool haveTiming = avifDecoderNthImageTiming(s->decoder, (uint32_t)index, &timing) == AVIF_RESULT_OK;
        pthread_mutex_unlock(&source->lock);
        int repetitions = s->decoder->repetitionCount;
        if (haveTiming)
            IIOPlusAddFrameTiming(properties, kAVIFDictionary, timing.duration, repetitions < 0 ? 0 : repetitions + 1,
                                  s->outWidth, s->outHeight);
    }

    DecodeContext *context = calloc(1, sizeof *context);
    if (!context) {
        IIOPlusSourceRelease(source);
        return false;
    }
    context->source = source;
    context->index = (uint32_t)index;
    IIOPlusImageDescription description = {
        .width = s->outWidth, .height = s->outHeight,
        .bitsPerComponent = sixteen ? 16 : 8, .bitsPerPixel = sixteen ? 64 : 32,
        .bitmapInfo = (CGBitmapInfo)(s->alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast) |
                      (sixteen ? kCGBitmapByteOrder16Host : 0),
        .colorSpace = s->colorSpace, .decode = decodeAVIF, .context = context,
        .releaseContext = releaseDecodeContext,
    };
    if (!IIOPlusCheckGeometry(s->outWidth, s->outHeight, sixteen ? 8 : 4, &description.bytesPerRow, NULL)) {
        releaseDecodeContext(context);
        return false;
    }
    CGImageRef image = IIOPlusCreateLazyImage(&description);
    if (!image)
        return false;
    bool ok = IIOPlusPluginSetImage(plugin, image);
    CGImageRelease(image);
    return ok;
}

/* ---- destination ------------------------------------------------------------------------------ */

/* irot/imir for an EXIF orientation: the transform (rotation, then mirror) that displays the
 * stored image upright. Mirror is in IIOPlusTransform terms (0 left-right, 1 top-bottom). */
static void setOrientation(avifImage *image, int orientation)
{
    static const struct { int8_t quarterTurnsCCW, mirror; } map[9] = {
        [1] = { 0, -1 }, [2] = { 0, 0 }, [3] = { 2, -1 }, [4] = { 0, 1 },
        [5] = { 1, 1 }, [6] = { 3, -1 }, [7] = { 3, 1 }, [8] = { 1, -1 },
    };
    if (orientation < 2 || orientation > 8)
        return;
    if (map[orientation].quarterTurnsCCW) {
        image->transformFlags |= AVIF_TRANSFORM_IROT;
        image->irot.angle = (uint8_t)map[orientation].quarterTurnsCCW;
    }
    if (map[orientation].mirror >= 0) {
        image->transformFlags |= AVIF_TRANSFORM_IMIR;
        image->imir.axis = map[orientation].mirror == 0 ? 1 : 0;
    }
}

static bool avifWrite(IIOWriteSessionRef session, CFDictionaryRef destinationProperties, CFArrayRef images, CFArrayRef imageProperties)
{
    if (!session || !images || CFArrayGetCount(images) != 1)
        return false;
    CFDictionaryRef properties = imageProperties && CFArrayGetCount(imageProperties) > 0
                                     ? CFArrayGetValueAtIndex(imageProperties, 0) : NULL;
    if (properties && CFGetTypeID(properties) != CFDictionaryGetTypeID())
        properties = NULL;
    IIOPlusRenderedImage rendered;
    if (!IIOPlusRenderDestinationImage((IIOPixelDataProviderRef)CFArrayGetValueAtIndex(images, 0), true, &rendered))
        return false;
    double quality = IIOPlusDestinationQuality(properties, destinationProperties, 0.8);
    bool lossless = quality >= 1.0;
    uint32_t depth = rendered.bitsPerComponent == 16 ? 10 : 8;
    avifPixelFormat format = rendered.gray ? AVIF_PIXEL_FORMAT_YUV400 : lossless ? AVIF_PIXEL_FORMAT_YUV444
                                                                                  : AVIF_PIXEL_FORMAT_YUV420;
    avifImage *image = avifImageCreate((uint32_t)rendered.width, (uint32_t)rendered.height, depth, format);
    avifEncoder *encoder = avifEncoderCreate();
    avifRWData output = AVIF_DATA_EMPTY;
    bool ok = image && encoder;
    if (ok) {
        image->colorPrimaries = AVIF_COLOR_PRIMARIES_BT709;
        image->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
        image->matrixCoefficients = lossless && !rendered.gray ? AVIF_MATRIX_COEFFICIENTS_IDENTITY
                                                               : AVIF_MATRIX_COEFFICIENTS_BT601;
        image->yuvRange = AVIF_RANGE_FULL;
        if (rendered.iccProfile)
            ok = avifImageSetProfileICC(image, CFDataGetBytePtr(rendered.iccProfile),
                                        (size_t)CFDataGetLength(rendered.iccProfile)) == AVIF_RESULT_OK;
        setOrientation(image, IIOPlusDestinationOrientation(properties));
    }
    if (ok) {
        if (rendered.gray) {
            /* Gray renders are one channel; libavif converts from RGB(A), so widen them. */
            size_t bpc = rendered.bitsPerComponent / 8, row, bytes;
            uint8_t *rgb = IIOPlusCheckGeometry(rendered.width, rendered.height, 3 * bpc, &row, &bytes) ? malloc(bytes) : NULL;
            ok = rgb != NULL;
            for (size_t y = 0; ok && y < rendered.height; y++)
                for (size_t x = 0; x < rendered.width; x++)
                    for (int c = 0; c < 3; c++)
                        memcpy(rgb + y * row + (x * 3 + c) * bpc, rendered.pixels + y * rendered.bytesPerRow + x * bpc, bpc);
            if (ok) {
                free(rendered.pixels);
                rendered.pixels = rgb;
                rendered.bytesPerRow = row;
            }
        }
        avifRGBImage rgb;
        avifRGBImageSetDefaults(&rgb, image);
        rgb.format = rendered.gray ? AVIF_RGB_FORMAT_RGB : AVIF_RGB_FORMAT_RGBA;
        rgb.depth = (uint32_t)rendered.bitsPerComponent;
        rgb.pixels = rendered.pixels;
        rgb.rowBytes = (uint32_t)rendered.bytesPerRow;
        rgb.ignoreAlpha = !rendered.hasAlpha;
        ok = ok && avifImageRGBToYUV(image, &rgb) == AVIF_RESULT_OK;
    }
    if (ok) {
        encoder->maxThreads = 2;
        encoder->speed = 6;
        encoder->quality = lossless ? AVIF_QUALITY_LOSSLESS : (int)(quality * 100 + 0.5);
        encoder->qualityAlpha = lossless ? AVIF_QUALITY_LOSSLESS : encoder->quality;
        ok = avifEncoderAddImage(encoder, image, 1, AVIF_ADD_IMAGE_FLAG_SINGLE) == AVIF_RESULT_OK &&
             avifEncoderFinish(encoder, &output) == AVIF_RESULT_OK &&
             IIOPlusWriteAll(session, output.data, output.size);
    }
    avifRWDataFree(&output);
    if (encoder)
        avifEncoderDestroy(encoder);
    if (image)
        avifImageDestroy(image);
    IIOPlusRenderedImageFree(&rendered);
    return ok;
}

static const IIOPlusFormatCallbacks kAVIFCallbacks = {
    .imageCount = avifImageCount,
    .addSourceProperties = avifAddSourceProperties,
    .init = avifInit,
    .write = avifWrite,
};

__attribute__((visibility("default"))) const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    if (!host || host->version != IIOPLUS_INTERFACE_VERSION || format != IIOPlusFormatAVIF)
        return NULL;
    IIOPlusEngineSetHost(host);
    return &kAVIFCallbacks;
}
