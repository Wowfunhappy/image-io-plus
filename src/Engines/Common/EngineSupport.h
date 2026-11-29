/* Services shared by the format engines: source data, lazily decoded CGImages, properties, colour
 * spaces, and rendering a destination's images. */
#ifndef IIOPLUS_ENGINE_SUPPORT_H
#define IIOPLUS_ENGINE_SUPPORT_H

#include "../../ImageIOPlus/IIOPlusInternal.h"
#include "../../Common/ICCProfile.h"

#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const IIOPlusHost *gIIOPlusHost;
void IIOPlusEngineSetHost(const IIOPlusHost *host);

#define IIOPlusEngineLog(...) (gIIOPlusHost ? gIIOPlusHost->log(__VA_ARGS__) : (void)0)

/* ---- checked arithmetic ---------------------------------------------------------------------- */

static inline bool IIOPlusMul(size_t a, size_t b, size_t *result) { return !__builtin_mul_overflow(a, b, result); }
static inline bool IIOPlusAdd(size_t a, size_t b, size_t *result) { return !__builtin_add_overflow(a, b, result); }

/* Validates geometry against the global limits and computes the 16-byte aligned row size and the
 * buffer size for an image of `bytesPerPixel`. */
/* Active processors, between 1 and 8: the thread budget of one decode or encode. */
unsigned IIOPlusProcessorCount(void);

bool IIOPlusCheckGeometry(size_t width, size_t height, size_t bytesPerPixel, size_t *bytesPerRow, size_t *bytes);

/* ---- per-source state ------------------------------------------------------------------------ */

/* A format's parsed container, cached on ImageIO's read object for the life of the source and
 * rebuilt when more data arrives (incremental sources). `data` holds the complete file. */
typedef struct IIOPlusSource IIOPlusSource;
typedef void *(*IIOPlusParseFunction)(CFDataRef data, bool final, IIOSourceStatus *status);
typedef void (*IIOPlusReleaseFunction)(void *parsed);

struct IIOPlusSource {
    uint32_t magic;
    IIOPlusFormat format;
    CFDataRef data;
    bool final;
    void *parsed;                 /* the format's own object; NULL if parsing failed */
    IIOSourceStatus status;
    IIOPlusReleaseFunction release;
    pthread_mutex_t lock;         /* serializes the format's use of `parsed` */
    volatile int32_t references;
};

/* Returns the source's state (retained; call IIOPlusSourceRelease), parsing it on first use. NULL
 * when the data cannot be read or exceeds the input limit. */
IIOPlusSource *IIOPlusSourceGet(IIOReadSessionRef session, IIOPlusFormat format,
                                IIOPlusParseFunction parse, IIOPlusReleaseFunction release);
void IIOPlusSourceRetain(IIOPlusSource *source);
void IIOPlusSourceRelease(IIOPlusSource *source);

/* ---- lazily decoded images ------------------------------------------------------------------- */

/* Fills `pixels` (bytesPerRow * height bytes, zeroed) with the image; returns false on failure. */
typedef bool (*IIOPlusDecodeFunction)(void *context, uint8_t *pixels, size_t bytesPerRow);

typedef struct IIOPlusImageDescription {
    size_t width, height;
    size_t bitsPerComponent, bitsPerPixel, bytesPerRow;
    CGBitmapInfo bitmapInfo;
    CGColorSpaceRef colorSpace;   /* retained by the image */
    IIOPlusDecodeFunction decode; /* runs at most once, when pixels are first needed */
    void *context;
    void (*releaseContext)(void *context);
} IIOPlusImageDescription;

/* Creates a CGImage whose pixels are decoded on first access. On failure the context is released. */
CGImageRef IIOPlusCreateLazyImage(const IIOPlusImageDescription *description);

/* Hands `image` to ImageIO as plug-in image `plugin`: records its geometry (which ImageIO requires
 * before it returns any image) and the image itself. */
bool IIOPlusPluginSetImage(IIOPluginRef plugin, CGImageRef image);
/* As IIOPlusPluginSetImage, reporting `reported` (which may be NULL) to ImageIO as the image's colour
 * space: ImageIO derives kCGImagePropertyProfileName from it. */
bool IIOPlusPluginSetImageWithSpace(IIOPluginRef plugin, CGImageRef image, CGColorSpaceRef reported);

/* ---- properties ------------------------------------------------------------------------------ */

void IIOPlusSetNumber(CFMutableDictionaryRef dictionary, CFStringRef key, double value);
void IIOPlusSetInteger(CFMutableDictionaryRef dictionary, CFStringRef key, long long value);
/* The standard per-image keys: pixel size, depth, alpha, colour model, orientation (1-8), profile. */
void IIOPlusSetBasicProperties(CFMutableDictionaryRef properties, size_t width, size_t height,
                               size_t depth, bool hasAlpha, bool gray, int orientation,
                               CGColorSpaceRef colorSpace);
/* Adds {Exif}, {TIFF} and {GPS} dictionaries parsed from a TIFF-structured EXIF blob (with or
 * without the "Exif\0\0" prefix). Formats whose pixels are already display-oriented pass
 * includeOrientation false: ImageIO derives the image's orientation from {TIFF}Orientation. */
void IIOPlusAddExifProperties(CFMutableDictionaryRef properties, const uint8_t *exif, size_t length,
                              bool includeOrientation);
/* The orientation tag (1-8) of an EXIF blob, or 0. */
int IIOPlusExifOrientation(const uint8_t *exif, size_t length);

/* Per-frame timing of an animation, as a {GIF} dictionary (the key 10.9-era clients such as WebKit
 * and Preview read frame delays from) and, when `formatDictionary` is given, the same keys under it. */
void IIOPlusAddFrameTiming(CFMutableDictionaryRef properties, CFStringRef formatDictionary, double delay,
                           long long loopCount, size_t canvasWidth, size_t canvasHeight);
/* Loop count on the container: {GIF}LoopCount, and under `formatDictionary` when given. */
void IIOPlusAddSourceLoopCount(IIOImageSourceRef source, CFStringRef formatDictionary, long long loopCount);

/* ---- geometry transforms --------------------------------------------------------------------- */

/* HEIF/AVIF transformative properties, applied in their normative order: crop to the clean
 * aperture, rotate `quarterTurnsCCW` x 90 degrees anticlockwise, then mirror (`mirrorAxis` -1 none,
 * 0 about a vertical axis (left-right), 1 about a horizontal axis (top-bottom)). */
typedef struct IIOPlusTransform {
    size_t cropX, cropY, cropWidth, cropHeight;
    int quarterTurnsCCW;
    int mirrorAxis;
} IIOPlusTransform;

void IIOPlusTransformedSize(const IIOPlusTransform *t, size_t *width, size_t *height);
bool IIOPlusTransformIsIdentity(const IIOPlusTransform *t, size_t sourceWidth, size_t sourceHeight);
/* Copies `src` (sourceWidth x sourceHeight pixels of `bytesPerPixel`) into `dst` through `t`. */
void IIOPlusApplyTransform(const IIOPlusTransform *t, const uint8_t *src, size_t srcBytesPerRow,
                           uint8_t *dst, size_t dstBytesPerRow, size_t bytesPerPixel);

/* ---- colour ---------------------------------------------------------------------------------- */

/* A colour space from an embedded ICC profile, or NULL when the profile is unusable. */
CGColorSpaceRef IIOPlusColorSpaceFromICC(const uint8_t *profile, size_t length, bool gray);
/* Model-specific form used by formats such as PSD that can embed CMYK or Lab profiles. */
CGColorSpaceRef IIOPlusColorSpaceFromICCModel(const uint8_t *profile, size_t length,
                                              IIOPlusICCColorSpace model);
/* A colour space from ITU-T H.273 code points (primaries, transfer characteristics); sRGB or
 * generic gray when the combination is unspecified or unsupported. */
CGColorSpaceRef IIOPlusColorSpaceFromCICP(int primaries, int transfer, bool gray);
CGColorSpaceRef IIOPlusSRGBColorSpace(void);
CGColorSpaceRef IIOPlusGrayColorSpace(void);

/* ---- destinations ---------------------------------------------------------------------------- */

typedef struct IIOPlusRenderedImage {
    size_t width, height, bytesPerRow;
    uint8_t *pixels;          /* RGBA or GA, unpremultiplied, 8 or 16 bits (native endian) */
    size_t bitsPerComponent;
    bool gray, hasAlpha;
    CFDataRef iccProfile;     /* of the colour space the pixels are in; may be NULL (sRGB) */
} IIOPlusRenderedImage;

/* Renders a destination image (CGImagePixelDataProvider) into unpremultiplied pixels in its own
 * RGB or gray colour space; 16 bits per component when `allowSixteen` and the source is deeper. */
bool IIOPlusRenderDestinationImage(IIOPixelDataProviderRef provider, bool allowSixteen, IIOPlusRenderedImage *out);
/* The same, always as 8-bit RGBA converted to sRGB (iccProfile is sRGB's), for formats that cannot
 * carry a colour profile. */
bool IIOPlusRenderDestinationImageSRGB(IIOPixelDataProviderRef provider, IIOPlusRenderedImage *out);
void IIOPlusRenderedImageFree(IIOPlusRenderedImage *image);

/* kCGImageDestinationLossyCompressionQuality from the image's or destination's properties
 * (0...1), or `fallback`. */
double IIOPlusDestinationQuality(CFDictionaryRef imageProperties, CFDictionaryRef destinationProperties, double fallback);
/* kCGImagePropertyOrientation (1-8) from the image properties, or 1. */
int IIOPlusDestinationOrientation(CFDictionaryRef imageProperties);

bool IIOPlusWriteAll(IIOWriteSessionRef session, const void *bytes, size_t length);

#ifdef __cplusplus
}
#endif

#endif
