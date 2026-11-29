#include "EngineSupport.h"

#include <libkern/OSAtomic.h>
#include <pthread.h>
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <string.h>

const IIOPlusHost *gIIOPlusHost;

void IIOPlusEngineSetHost(const IIOPlusHost *host)
{
    gIIOPlusHost = host;
}

unsigned IIOPlusProcessorCount(void)
{
    static unsigned count;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        int n = 1;
        size_t size = sizeof n;
        sysctlbyname("hw.activecpu", &n, &size, NULL, 0);
        count = n < 1 ? 1 : n > 8 ? 8 : (unsigned)n;
    });
    return count;
}

bool IIOPlusCheckGeometry(size_t width, size_t height, size_t bytesPerPixel, size_t *bytesPerRow, size_t *bytes)
{
    size_t row, total;
    if (width == 0 || height == 0 || width > IIOPLUS_MAX_DIMENSION || height > IIOPLUS_MAX_DIMENSION)
        return false;
    if (!IIOPlusMul(width, bytesPerPixel, &row) || !IIOPlusAdd(row, 15, &row))
        return false;
    row &= ~(size_t)15;
    if (row > 80000000 || !IIOPlusMul(row, height, &total) || total > IIOPLUS_MAX_DECODED_BYTES)
        return false;
    *bytesPerRow = row;
    if (bytes)
        *bytes = total;
    return true;
}

/* ---- per-source state ------------------------------------------------------------------------ */

#define IIOPLUS_SOURCE_MAGIC 0x494f2b53u /* 'IO+S' */

static pthread_mutex_t gSourcesLock = PTHREAD_MUTEX_INITIALIZER;

void IIOPlusSourceRetain(IIOPlusSource *source)
{
    OSAtomicIncrement32Barrier(&source->references);
}

void IIOPlusSourceRelease(IIOPlusSource *source)
{
    if (!source || OSAtomicDecrement32Barrier(&source->references) != 0)
        return;
    if (source->parsed && source->release)
        source->release(source->parsed);
    if (source->data)
        CFRelease(source->data);
    pthread_mutex_destroy(&source->lock);
    source->magic = 0;
    free(source);
}

static void releaseCachedSource(void *info)
{
    IIOPlusSourceRelease(info);
}

static CFDataRef copySessionData(IIOReadSessionRef session)
{
    size_t size = gIIOPlusHost->readSessionGetSize(session);
    if (size == 0 || size > IIOPLUS_MAX_INPUT_BYTES)
        return NULL;
    CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, (CFIndex)size);
    if (!data)
        return NULL;
    CFDataSetLength(data, (CFIndex)size);
    size_t got = gIIOPlusHost->readSessionGetBytesAtOffset(session, CFDataGetMutableBytePtr(data), 0, size);
    if (got != size) {
        CFRelease(data);
        return NULL;
    }
    return data;
}

IIOPlusSource *IIOPlusSourceGet(IIOReadSessionRef session, IIOPlusFormat format,
                                IIOPlusParseFunction parse, IIOPlusReleaseFunction release)
{
    if (!session || !gIIOPlusHost)
        return NULL;
    void *read = gIIOPlusHost->readSessionGetReadRef(session);
    size_t size = gIIOPlusHost->readSessionGetSize(session);
    bool final = gIIOPlusHost->readSessionIsFinal(session);

    pthread_mutex_lock(&gSourcesLock);
    IIOPlusSource *cached = read ? gIIOPlusHost->readGetInfo(read) : NULL;
    bool cacheable = read && (!cached || cached->magic == IIOPLUS_SOURCE_MAGIC);
    if (cacheable && cached && cached->format == format &&
        (cached->final || (!final && (size_t)CFDataGetLength(cached->data) == size))) {
        IIOPlusSourceRetain(cached);
        pthread_mutex_unlock(&gSourcesLock);
        return cached;
    }

    IIOPlusSource *source = calloc(1, sizeof *source);
    CFDataRef data = source ? copySessionData(session) : NULL;
    if (!data) {
        free(source);
        pthread_mutex_unlock(&gSourcesLock);
        return NULL;
    }
    source->magic = IIOPLUS_SOURCE_MAGIC;
    source->format = format;
    source->data = data;
    source->final = final;
    source->release = release;
    source->references = 1;
    source->status = 0;
    pthread_mutex_init(&source->lock, NULL);
    source->parsed = parse(data, final, &source->status);
    if (cacheable) {
        IIOPlusSourceRetain(source); /* the read object's reference */
        gIIOPlusHost->readSetInfo(read, source, releaseCachedSource);
    }
    pthread_mutex_unlock(&gSourcesLock);
    return source;
}

/* ---- lazily decoded images ------------------------------------------------------------------- */

typedef struct LazyImage {
    IIOPlusImageDescription description;
    pthread_mutex_t lock;
    uint8_t *pixels;
    bool attempted;
} LazyImage;

static const void *lazyGetBytePointer(void *info)
{
    LazyImage *image = info;
    pthread_mutex_lock(&image->lock);
    if (!image->attempted) {
        image->attempted = true;
        size_t bytes = image->description.bytesPerRow * image->description.height;
        image->pixels = calloc(1, bytes);
        /* A failed decode leaves zeros (transparent, or black). The buffer is never withdrawn:
         * when a direct provider returns NULL, CoreGraphics hands the caller whatever memory it
         * allocated, i.e. uninitialised heap. */
        if (image->pixels && !image->description.decode(image->description.context, image->pixels,
                                                        image->description.bytesPerRow))
            memset(image->pixels, 0, bytes);
        if (image->description.releaseContext)
            image->description.releaseContext(image->description.context);
        image->description.context = NULL;
    }
    const void *pixels = image->pixels;
    pthread_mutex_unlock(&image->lock);
    return pixels;
}

static void lazyReleaseBytePointer(void *info, const void *pointer)
{
}

static void lazyReleaseInfo(void *info)
{
    LazyImage *image = info;
    if (image->description.context && image->description.releaseContext)
        image->description.releaseContext(image->description.context);
    free(image->pixels);
    pthread_mutex_destroy(&image->lock);
    free(image);
}

/* As ImageIO's own readers: the rendering intent in the colour space's ICC profile header, and
 * perceptual when there is no profile. */
static CGColorRenderingIntent renderingIntentFor(CGColorSpaceRef space)
{
    CFDataRef profile = space ? CGColorSpaceCopyICCProfile(space) : NULL;
    CGColorRenderingIntent intent = kCGRenderingIntentPerceptual;
    if (profile && CFDataGetLength(profile) >= 68) {
        const uint8_t *p = CFDataGetBytePtr(profile);
        switch ((uint32_t)p[64] << 24 | (uint32_t)p[65] << 16 | (uint32_t)p[66] << 8 | p[67]) {
        case 1: intent = kCGRenderingIntentRelativeColorimetric; break;
        case 2: intent = kCGRenderingIntentSaturation; break;
        case 3: intent = kCGRenderingIntentAbsoluteColorimetric; break;
        default: break;
        }
    }
    if (profile)
        CFRelease(profile);
    return intent;
}

CGImageRef IIOPlusCreateLazyImage(const IIOPlusImageDescription *description)
{
    size_t bytes;
    LazyImage *image = NULL;
    CGDataProviderRef provider = NULL;
    CGImageRef result = NULL;
    if (!IIOPlusMul(description->bytesPerRow, description->height, &bytes) || bytes > IIOPLUS_MAX_DECODED_BYTES)
        goto fail;
    image = calloc(1, sizeof *image);
    if (!image)
        goto fail;
    image->description = *description;
    pthread_mutex_init(&image->lock, NULL);
    static const CGDataProviderDirectCallbacks callbacks = {
        .version = 0,
        .getBytePointer = lazyGetBytePointer,
        .releaseBytePointer = lazyReleaseBytePointer,
        .getBytesAtPosition = NULL,
        .releaseInfo = lazyReleaseInfo,
    };
    provider = CGDataProviderCreateDirect(image, (off_t)bytes, &callbacks);
    if (!provider) {
        pthread_mutex_destroy(&image->lock);
        free(image);
        goto fail;
    }
    result = CGImageCreate(description->width, description->height, description->bitsPerComponent,
                           description->bitsPerPixel, description->bytesPerRow, description->colorSpace,
                           description->bitmapInfo, provider, NULL, true, renderingIntentFor(description->colorSpace));
    CGDataProviderRelease(provider); /* the image owns it; releaseInfo runs when it goes */
    return result;
fail:
    if (description->releaseContext)
        description->releaseContext(description->context);
    return NULL;
}

/* ---- properties ------------------------------------------------------------------------------ */

void IIOPlusSetNumber(CFMutableDictionaryRef dictionary, CFStringRef key, double value)
{
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
    if (number) {
        CFDictionarySetValue(dictionary, key, number);
        CFRelease(number);
    }
}

void IIOPlusSetInteger(CFMutableDictionaryRef dictionary, CFStringRef key, long long value)
{
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberLongLongType, &value);
    if (number) {
        CFDictionarySetValue(dictionary, key, number);
        CFRelease(number);
    }
}

void IIOPlusSetBasicProperties(CFMutableDictionaryRef properties, size_t width, size_t height,
                               size_t depth, bool hasAlpha, bool gray, int orientation,
                               CGColorSpaceRef colorSpace)
{
    if (!properties)
        return;
    IIOPlusSetInteger(properties, kCGImagePropertyPixelWidth, (long long)width);
    IIOPlusSetInteger(properties, kCGImagePropertyPixelHeight, (long long)height);
    IIOPlusSetInteger(properties, kCGImagePropertyDepth, (long long)depth);
    CFDictionarySetValue(properties, kCGImagePropertyHasAlpha, hasAlpha ? kCFBooleanTrue : kCFBooleanFalse);
    CFDictionarySetValue(properties, kCGImagePropertyColorModel,
                         gray ? kCGImagePropertyColorModelGray : kCGImagePropertyColorModelRGB);
    if (orientation >= 1 && orientation <= 8)
        IIOPlusSetInteger(properties, kCGImagePropertyOrientation, orientation);
    if (colorSpace) {
        CFStringRef name = CGColorSpaceCopyName(colorSpace);
        if (name) {
            CFDictionarySetValue(properties, kCGImagePropertyProfileName, name);
            CFRelease(name);
        }
    }
}

/* ---- destinations ---------------------------------------------------------------------------- */

static void unpremultiply8(uint8_t *pixels, size_t width, size_t height, size_t bytesPerRow)
{
    for (size_t y = 0; y < height; y++) {
        uint8_t *p = pixels + y * bytesPerRow;
        for (size_t x = 0; x < width; x++, p += 4) {
            unsigned a = p[3];
            if (a != 0 && a != 255) {
                p[0] = (uint8_t)((p[0] * 255u + a / 2) / a);
                p[1] = (uint8_t)((p[1] * 255u + a / 2) / a);
                p[2] = (uint8_t)((p[2] * 255u + a / 2) / a);
            }
        }
    }
}

static void unpremultiply16(uint8_t *pixels, size_t width, size_t height, size_t bytesPerRow)
{
    for (size_t y = 0; y < height; y++) {
        uint16_t *p = (uint16_t *)(pixels + y * bytesPerRow);
        for (size_t x = 0; x < width; x++, p += 4) {
            uint32_t a = p[3];
            if (a != 0 && a != 65535) {
                for (int c = 0; c < 3; c++) {
                    uint32_t v = (p[c] * 65535u + a / 2) / a;
                    p[c] = (uint16_t)(v > 65535 ? 65535 : v);
                }
            }
        }
    }
}

static bool renderDestinationImage(IIOPixelDataProviderRef provider, bool allowSixteen, bool forceSRGB,
                                   IIOPlusRenderedImage *out)
{
    memset(out, 0, sizeof *out);
    CGImageRef image = provider ? gIIOPlusHost->pixelDataProviderGetSourceImage(provider) : NULL;
    if (!image)
        return false;
    size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    CGImageAlphaInfo alpha = CGImageGetAlphaInfo(image);
    bool hasAlpha = alpha != kCGImageAlphaNone && alpha != kCGImageAlphaNoneSkipFirst &&
                    alpha != kCGImageAlphaNoneSkipLast;
    CGColorSpaceRef source = CGImageGetColorSpace(image);
    CGColorSpaceModel model = source ? CGColorSpaceGetModel(source) : kCGColorSpaceModelUnknown;
    bool gray = !forceSRGB && model == kCGColorSpaceModelMonochrome && !hasAlpha && !CGImageIsMask(image);
    bool sixteen = allowSixteen && CGImageGetBitsPerComponent(image) > 8;
    size_t components = gray ? 1 : 4;
    size_t bpc = sixteen ? 16 : 8;

    CGColorSpaceRef space;
    if (!forceSRGB && (gray || model == kCGColorSpaceModelRGB))
        space = CGColorSpaceRetain(source);
    else
        space = CGColorSpaceRetain(IIOPlusSRGBColorSpace());
    if (!space)
        return false;

    size_t bytesPerRow, bytes;
    if (!IIOPlusCheckGeometry(width, height, components * bpc / 8, &bytesPerRow, &bytes)) {
        CGColorSpaceRelease(space);
        return false;
    }
    uint8_t *pixels = calloc(1, bytes);
    if (!pixels) {
        CGColorSpaceRelease(space);
        return false;
    }
    CGBitmapInfo info;
    if (gray)
        info = (CGBitmapInfo)kCGImageAlphaNone | (sixteen ? kCGBitmapByteOrder16Host : 0);
    else
        info = (CGBitmapInfo)(hasAlpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast) |
               (sixteen ? kCGBitmapByteOrder16Host : 0);
    CGContextRef context = CGBitmapContextCreate(pixels, width, height, bpc, bytesPerRow, space, info);
    if (!context) {
        free(pixels);
        CGColorSpaceRelease(space);
        return false;
    }
    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextSetInterpolationQuality(context, kCGInterpolationNone);
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGContextRelease(context);
    if (hasAlpha)
        (sixteen ? unpremultiply16 : unpremultiply8)(pixels, width, height, bytesPerRow);

    out->width = width;
    out->height = height;
    out->bytesPerRow = bytesPerRow;
    out->pixels = pixels;
    out->bitsPerComponent = bpc;
    out->gray = gray;
    out->hasAlpha = hasAlpha;
    out->iccProfile = CGColorSpaceCopyICCProfile(space);
    CGColorSpaceRelease(space);
    return true;
}

bool IIOPlusRenderDestinationImage(IIOPixelDataProviderRef provider, bool allowSixteen, IIOPlusRenderedImage *out)
{
    return renderDestinationImage(provider, allowSixteen, false, out);
}

bool IIOPlusRenderDestinationImageSRGB(IIOPixelDataProviderRef provider, IIOPlusRenderedImage *out)
{
    return renderDestinationImage(provider, false, true, out);
}

void IIOPlusRenderedImageFree(IIOPlusRenderedImage *image)
{
    free(image->pixels);
    if (image->iccProfile)
        CFRelease(image->iccProfile);
    memset(image, 0, sizeof *image);
}

static bool numberFrom(CFDictionaryRef dictionary, CFStringRef key, double *value)
{
    CFTypeRef number = dictionary ? CFDictionaryGetValue(dictionary, key) : NULL;
    return number && CFGetTypeID(number) == CFNumberGetTypeID() &&
           CFNumberGetValue(number, kCFNumberDoubleType, value);
}

double IIOPlusDestinationQuality(CFDictionaryRef imageProperties, CFDictionaryRef destinationProperties, double fallback)
{
    double quality;
    if (numberFrom(imageProperties, kCGImageDestinationLossyCompressionQuality, &quality) ||
        numberFrom(destinationProperties, kCGImageDestinationLossyCompressionQuality, &quality))
        return quality < 0 ? 0 : quality > 1 ? 1 : quality;
    return fallback;
}

int IIOPlusDestinationOrientation(CFDictionaryRef imageProperties)
{
    double orientation;
    if (numberFrom(imageProperties, kCGImagePropertyOrientation, &orientation) && orientation >= 1 && orientation <= 8)
        return (int)orientation;
    return 1;
}

bool IIOPlusWriteAll(IIOWriteSessionRef session, const void *bytes, size_t length)
{
    const uint8_t *p = bytes;
    while (length) {
        size_t written = gIIOPlusHost->writeSessionPutBytes(session, p, length);
        if (written == 0 || written > length)
            return false;
        p += written;
        length -= written;
    }
    return true;
}

/* ---- animation timing ------------------------------------------------------------------------ */

static CFStringRef const kDelayTimeKey = CFSTR("DelayTime");
static CFStringRef const kUnclampedDelayTimeKey = CFSTR("UnclampedDelayTime");
static CFStringRef const kLoopCountKey = CFSTR("LoopCount");
static CFStringRef const kCanvasWidthKey = CFSTR("CanvasPixelWidth");
static CFStringRef const kCanvasHeightKey = CFSTR("CanvasPixelHeight");

void IIOPlusAddFrameTiming(CFMutableDictionaryRef properties, CFStringRef formatDictionary, double delay,
                           long long loopCount, size_t canvasWidth, size_t canvasHeight)
{
    if (!properties)
        return;
    /* Clients clamp tiny delays to 0.1 s, as ImageIO does for GIF. */
    double clamped = delay < 0.011 ? 0.1 : delay;
    CFMutableDictionaryRef gif = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                           &kCFTypeDictionaryValueCallBacks);
    if (gif) {
        /* As 32-bit floats, as ImageIO's GIF reader stores them: AppKit reads the delay with
         * CFNumberGetValue(kCFNumberFloatType), which refuses a double it cannot convert exactly. */
        float values[2] = { (float)delay, (float)clamped };
        CFNumberRef unclampedNumber = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &values[0]);
        CFNumberRef delayNumber = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &values[1]);
        if (unclampedNumber) {
            CFDictionarySetValue(gif, kCGImagePropertyGIFUnclampedDelayTime, unclampedNumber);
            CFRelease(unclampedNumber);
        }
        if (delayNumber) {
            CFDictionarySetValue(gif, kCGImagePropertyGIFDelayTime, delayNumber);
            CFRelease(delayNumber);
        }
        IIOPlusSetInteger(gif, kCGImagePropertyGIFLoopCount, loopCount);
        CFDictionarySetValue(properties, kCGImagePropertyGIFDictionary, gif);
        CFRelease(gif);
    }
    if (!formatDictionary)
        return;
    CFMutableDictionaryRef format = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                              &kCFTypeDictionaryValueCallBacks);
    if (format) {
        IIOPlusSetNumber(format, kUnclampedDelayTimeKey, delay);
        IIOPlusSetNumber(format, kDelayTimeKey, clamped);
        IIOPlusSetInteger(format, kLoopCountKey, loopCount);
        IIOPlusSetInteger(format, kCanvasWidthKey, (long long)canvasWidth);
        IIOPlusSetInteger(format, kCanvasHeightKey, (long long)canvasHeight);
        CFDictionarySetValue(properties, formatDictionary, format);
        CFRelease(format);
    }
}

void IIOPlusAddSourceLoopCount(IIOImageSourceRef source, CFStringRef formatDictionary, long long loopCount)
{
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberLongLongType, &loopCount);
    if (!number)
        return;
    gIIOPlusHost->sourceAddProperty(source, kCGImagePropertyGIFDictionary, kCGImagePropertyGIFLoopCount, number);
    if (formatDictionary)
        gIIOPlusHost->sourceAddProperty(source, formatDictionary, kLoopCountKey, number);
    CFRelease(number);
}

/* ---- geometry transforms --------------------------------------------------------------------- */

void IIOPlusTransformedSize(const IIOPlusTransform *t, size_t *width, size_t *height)
{
    bool swap = (t->quarterTurnsCCW & 1) != 0;
    *width = swap ? t->cropHeight : t->cropWidth;
    *height = swap ? t->cropWidth : t->cropHeight;
}

bool IIOPlusTransformIsIdentity(const IIOPlusTransform *t, size_t sourceWidth, size_t sourceHeight)
{
    return t->cropX == 0 && t->cropY == 0 && t->cropWidth == sourceWidth && t->cropHeight == sourceHeight &&
           (t->quarterTurnsCCW & 3) == 0 && t->mirrorAxis < 0;
}

void IIOPlusApplyTransform(const IIOPlusTransform *t, const uint8_t *src, size_t srcBytesPerRow,
                           uint8_t *dst, size_t dstBytesPerRow, size_t bytesPerPixel)
{
    size_t cw = t->cropWidth, ch = t->cropHeight, ow, oh;
    IIOPlusTransformedSize(t, &ow, &oh);
    int turns = t->quarterTurnsCCW & 3;
    for (size_t y = 0; y < oh; y++) {
        uint8_t *out = dst + y * dstBytesPerRow;
        for (size_t x = 0; x < ow; x++, out += bytesPerPixel) {
            /* Undo the mirror, then the rotation, to find the cropped-source pixel. */
            size_t rx = t->mirrorAxis == 0 ? ow - 1 - x : x;
            size_t ry = t->mirrorAxis == 1 ? oh - 1 - y : y;
            size_t sx, sy;
            switch (turns) {
            case 0: sx = rx; sy = ry; break;
            case 1: sx = cw - 1 - ry; sy = rx; break;
            case 2: sx = cw - 1 - rx; sy = ch - 1 - ry; break;
            default: sx = ry; sy = ch - 1 - rx; break;
            }
            memcpy(out, src + (t->cropY + sy) * srcBytesPerRow + (t->cropX + sx) * bytesPerPixel, bytesPerPixel);
        }
    }
}

/* ---- handing images to ImageIO ---------------------------------------------------------------- */

/* ImageIO's colour-model code for the geometry (it becomes kCGImagePropertyColorModel). */
static uint32_t geometryColorModel(CGColorSpaceRef space)
{
    CGColorSpaceModel model = space ? CGColorSpaceGetModel(space) : kCGColorSpaceModelRGB;
    if (model == kCGColorSpaceModelIndexed && CGColorSpaceGetBaseColorSpace(space))
        model = CGColorSpaceGetModel(CGColorSpaceGetBaseColorSpace(space));
    switch (model) {
    case kCGColorSpaceModelMonochrome: return 0x47524159u; /* 'GRAY' */
    case kCGColorSpaceModelCMYK: return 0x434d594bu;       /* 'CMYK' */
    case kCGColorSpaceModelLab: return 0x4c616220u;        /* 'Lab ' */
    default: return 0x52474220u;                           /* 'RGB ' */
    }
}

bool IIOPlusPluginSetImage(IIOPluginRef plugin, CGImageRef image)
{
    return IIOPlusPluginSetImageWithSpace(plugin, image, image ? CGImageGetColorSpace(image) : NULL);
}

bool IIOPlusPluginSetImageWithSpace(IIOPluginRef plugin, CGImageRef image, CGColorSpaceRef reported)
{
    if (!plugin || !image)
        return false;
    CGColorSpaceRef space = CGImageGetColorSpace(image);
    CGBitmapInfo info = CGImageGetBitmapInfo(image);
    IIOGeometry geometry = {
        .width = CGImageGetWidth(image),
        .height = CGImageGetHeight(image),
        .bitsPerComponent = CGImageGetBitsPerComponent(image),
        .bitsPerPixel = CGImageGetBitsPerPixel(image),
        .bytesPerRow = CGImageGetBytesPerRow(image),
        .colorModel = geometryColorModel(space),
        .colorSpace = reported,
        .alphaInfo = CGImageGetAlphaInfo(image),
        .isFloat = (info & kCGBitmapFloatComponents) != 0,
        .isLittleEndian = (info & kCGBitmapByteOrderMask) == kCGBitmapByteOrder16Little ||
                          (info & kCGBitmapByteOrderMask) == kCGBitmapByteOrder32Little,
    };
    /* ImageIO requires the info argument to begin with a CFDictionary; it reads, not keeps, it. */
    struct { CFMutableDictionaryRef header; } header = {
        CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)
    };
    if (!header.header)
        return false;
    gIIOPlusHost->pluginSetGeometry(plugin, &header, geometry);
    CFRelease(header.header);
    gIIOPlusHost->pluginSetImage(plugin, image);
    return true;
}
