/*
 * JPEG XL source and destination engine, on libjxl (with its lcms2 colour management).
 *
 * Every libjxl allocation for a source goes through a memory manager with a fixed budget. Images
 * are delivered display-oriented (libjxl applies the orientation field). Frames of an animation
 * come from one decoder per source, which continues forward or rewinds and skips to the frame
 * asked for; frame count and durations are read once, without decoding pixels.
 */
#include "../Common/EngineSupport.h"

#include <jxl/cms.h>
#include <jxl/decode.h>
#include <jxl/encode.h>
#include <jxl/parallel_runner.h>

#include <dispatch/dispatch.h>

#include <stdlib.h>
#include <string.h>

static CFStringRef const kJXLDictionary = CFSTR("{JXL}");

/* ---- memory budget ---------------------------------------------------------------------------- */

typedef struct Budget {
    size_t used, limit;
    pthread_mutex_t lock;
} Budget;

/* Each allocation is prefixed with its size so free can return it to the budget. */
#define BUDGET_HEADER 16

static void *budgetAlloc(void *opaque, size_t size)
{
    Budget *b = opaque;
    size_t total;
    if (__builtin_add_overflow(size, (size_t)BUDGET_HEADER, &total))
        return NULL;
    pthread_mutex_lock(&b->lock);
    bool allowed = b->used <= b->limit && total <= b->limit - b->used;
    if (allowed)
        b->used += total;
    pthread_mutex_unlock(&b->lock);
    if (!allowed)
        return NULL;
    uint8_t *p = malloc(total);
    if (!p) {
        pthread_mutex_lock(&b->lock);
        b->used -= total;
        pthread_mutex_unlock(&b->lock);
        return NULL;
    }
    memcpy(p, &total, sizeof total);
    return p + BUDGET_HEADER;
}

static void budgetFree(void *opaque, void *address)
{
    if (!address)
        return;
    Budget *b = opaque;
    uint8_t *p = (uint8_t *)address - BUDGET_HEADER;
    size_t total;
    memcpy(&total, p, sizeof total);
    pthread_mutex_lock(&b->lock);
    b->used -= total;
    pthread_mutex_unlock(&b->lock);
    free(p);
}

/* ---- parallelism ------------------------------------------------------------------------------ */

/* libjxl's parallel-runner interface on GCD's shared thread pool. Each call runs one dispatch_apply
 * iteration per worker, and each worker takes items from a shared counter, so concurrently running
 * items always have distinct thread ids (which libjxl uses to index per-thread scratch). Nothing
 * outlives the call: no threads are kept per image source. */
static JxlParallelRetCode dispatchRunner(void *runner, void *opaque, JxlParallelRunInit init,
                                         JxlParallelRunFunction function, uint32_t start, uint32_t end)
{
    (void)runner;
    if (end < start)
        return -1;
    if (start == end)
        return 0;
    uint32_t workers = IIOPlusProcessorCount();
    if (workers > end - start)
        workers = end - start;
    JxlParallelRetCode status = init(opaque, workers);
    if (status != 0)
        return status;
    uint32_t next = start, *shared = &next;
    dispatch_apply(workers, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^(size_t worker) {
        for (;;) {
            uint32_t item = __atomic_fetch_add(shared, 1, __ATOMIC_RELAXED);
            if (item >= end)
                break;
            function(opaque, item, worker);
        }
    });
    return 0;
}

/* ---- source ----------------------------------------------------------------------------------- */

typedef struct JXLSource {
    Budget budget;
    JxlMemoryManager memory;
    JxlDecoder *decoder;           /* for pixels; next frame it yields is nextFrame */
    size_t nextFrame;
    CFDataRef data;
    JxlBasicInfo info;
    size_t width, height;          /* displayed (oriented) size */
    bool alpha, gray, sixteen, convertToSRGB;
    size_t frames;
    double *durations;             /* seconds per frame */
    CGColorSpaceRef colorSpace;
    CFDataRef exif;
} JXLSource;

static void releaseJXLSource(void *parsed)
{
    JXLSource *s = parsed;
    if (s->decoder)
        JxlDecoderDestroy(s->decoder);
    if (s->colorSpace)
        CGColorSpaceRelease(s->colorSpace);
    if (s->exif)
        CFRelease(s->exif);
    if (s->data)
        CFRelease(s->data);
    free(s->durations);
    pthread_mutex_destroy(&s->budget.lock);
    free(s);
}

static JxlDecoder *newDecoder(JXLSource *s, int events)
{
    JxlDecoder *d = JxlDecoderCreate(&s->memory);
    if (!d)
        return NULL;
    if (JxlDecoderSubscribeEvents(d, events) != JXL_DEC_SUCCESS ||
        JxlDecoderSetParallelRunner(d, dispatchRunner, NULL) != JXL_DEC_SUCCESS ||
        JxlDecoderSetInput(d, CFDataGetBytePtr(s->data), (size_t)CFDataGetLength(s->data)) != JXL_DEC_SUCCESS) {
        JxlDecoderDestroy(d);
        return NULL;
    }
    JxlDecoderCloseInput(d);
    JxlDecoderSetCms(d, *JxlGetDefaultCms());
    return d;
}

/* Lossy (XYB) images are decoded into a colour space chosen here. To keep wide gamuts (Display P3,
 * BT.2020, Adobe RGB...), colour images with a structured colour encoding use it, with the sRGB
 * curve in place of PQ or HLG (HDR is shown as SDR, as before, but no longer clipped to sRGB's
 * gamut). Images whose colour is only an ICC profile stay sRGB: converting XYB into an arbitrary
 * profile goes through the CMS's inverse of it, which for display-calibration profiles in libjxl's
 * own conformance files produced blank images. Grey images keep sRGB. Called at
 * JXL_DEC_COLOR_ENCODING by scan() and decodeJXL(), so both make the same choice. */
static void setXYBOutput(JxlDecoder *d, const JXLSource *s)
{
    if (!s->gray) {
        JxlColorEncoding encoding;
        if (JxlDecoderGetColorAsEncodedProfile(d, JXL_COLOR_PROFILE_TARGET_ORIGINAL, &encoding) == JXL_DEC_SUCCESS) {
            if (encoding.color_space == JXL_COLOR_SPACE_RGB) {
                if (encoding.transfer_function == JXL_TRANSFER_FUNCTION_PQ ||
                    encoding.transfer_function == JXL_TRANSFER_FUNCTION_HLG)
                    encoding.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
                if (JxlDecoderSetPreferredColorProfile(d, &encoding) == JXL_DEC_SUCCESS)
                    return;
            }
        }
    }
    JxlColorEncoding srgb;
    JxlColorEncodingSetToSRGB(&srgb, s->gray);
    JxlDecoderSetPreferredColorProfile(d, &srgb);
}

/* Reads basic information, colour, the Exif box and every frame's duration. */
static bool scan(JXLSource *s)
{
    JxlDecoder *d = newDecoder(s, JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FRAME | JXL_DEC_BOX);
    if (!d)
        return false;
    JxlDecoderSetDecompressBoxes(d, JXL_TRUE);
    bool ok = false, inExif = false;
    size_t capacity = 0;
    uint8_t *exif = NULL;
    for (;;) {
        JxlDecoderStatus status = JxlDecoderProcessInput(d);
        if (status == JXL_DEC_BASIC_INFO) {
            if (JxlDecoderGetBasicInfo(d, &s->info) != JXL_DEC_SUCCESS)
                break;
            bool swap = s->info.orientation > JXL_ORIENT_ROTATE_180;
            s->width = swap ? s->info.ysize : s->info.xsize;
            s->height = swap ? s->info.xsize : s->info.ysize;
            s->alpha = s->info.alpha_bits > 0;
            s->gray = s->info.num_color_channels == 1;
            s->sixteen = s->info.bits_per_sample > 8 || s->info.exponent_bits_per_sample > 0;
            s->convertToSRGB = !s->info.uses_original_profile;
            size_t row;
            if (!IIOPlusCheckGeometry(s->width, s->height, s->sixteen ? 8 : 4, &row, NULL))
                break;
        } else if (status == JXL_DEC_COLOR_ENCODING) {
            if (s->convertToSRGB)
                setXYBOutput(d, s);
            size_t size = 0;
            if (JxlDecoderGetICCProfileSize(d, JXL_COLOR_PROFILE_TARGET_DATA, &size) == JXL_DEC_SUCCESS &&
                size > 0 && size < (4u << 20)) {
                uint8_t *icc = malloc(size);
                if (icc && JxlDecoderGetColorAsICCProfile(d, JXL_COLOR_PROFILE_TARGET_DATA, icc, size) == JXL_DEC_SUCCESS)
                    s->colorSpace = IIOPlusColorSpaceFromICC(icc, size, s->gray);
                free(icc);
            }
        } else if (status == JXL_DEC_FRAME) {
            JxlFrameHeader header;
            if (JxlDecoderGetFrameHeader(d, &header) != JXL_DEC_SUCCESS || s->frames >= IIOPLUS_MAX_FRAMES)
                break;
            double *durations = realloc(s->durations, (s->frames + 1) * sizeof *durations);
            if (!durations)
                break;
            s->durations = durations;
            double tps = s->info.have_animation && s->info.animation.tps_numerator
                             ? (double)s->info.animation.tps_numerator / s->info.animation.tps_denominator : 0;
            s->durations[s->frames++] = tps > 0 ? header.duration / tps : 0;
        } else if (status == JXL_DEC_BOX) {
            if (inExif) {
                size_t unused = JxlDecoderReleaseBoxBuffer(d);
                s->exif = CFDataCreate(kCFAllocatorDefault, exif, (CFIndex)(capacity - unused));
                inExif = false;
            }
            JxlBoxType type;
            if (!s->exif && JxlDecoderGetBoxType(d, type, JXL_TRUE) == JXL_DEC_SUCCESS && memcmp(type, "Exif", 4) == 0) {
                uint64_t size = 0;
                JxlDecoderGetBoxSizeContents(d, &size);
                if (size > 4 && size < (1u << 20)) {
                    capacity = (size_t)size;
                    free(exif);
                    exif = malloc(capacity);
                    inExif = exif && JxlDecoderSetBoxBuffer(d, exif, capacity) == JXL_DEC_SUCCESS;
                }
            }
        } else if (status == JXL_DEC_BOX_NEED_MORE_OUTPUT) {
            /* A compressed (brob) Exif box decompresses past the compressed size the buffer was
             * given. Grow the buffer up to the 1 MB cap; past that the Exif is dropped and libjxl
             * skips the rest of the box, since no new buffer is set. */
            if (inExif) {
                size_t used = capacity - JxlDecoderReleaseBoxBuffer(d);
                size_t next = capacity < (1u << 19) ? capacity * 2 : (1u << 20);
                uint8_t *grown = capacity < (1u << 20) ? realloc(exif, next) : NULL;
                if (grown) {
                    exif = grown;
                    capacity = next;
                }
                inExif = grown && JxlDecoderSetBoxBuffer(d, exif + used, capacity - used) == JXL_DEC_SUCCESS;
            }
        } else if (status == JXL_DEC_SUCCESS) {
            if (inExif) {
                size_t unused = JxlDecoderReleaseBoxBuffer(d);
                s->exif = CFDataCreate(kCFAllocatorDefault, exif, (CFIndex)(capacity - unused));
            }
            ok = s->frames > 0;
            break;
        } else {
            break; /* JXL_DEC_ERROR or JXL_DEC_NEED_MORE_INPUT on closed input */
        }
    }
    free(exif);
    JxlDecoderDestroy(d);
    if (!s->colorSpace)
        s->colorSpace = CGColorSpaceRetain(s->gray ? IIOPlusGrayColorSpace() : IIOPlusSRGBColorSpace());
    return ok;
}

static void *parseJXL(CFDataRef data, bool final, IIOSourceStatus *status)
{
    if (!final) {
        *status = -1;
        return NULL;
    }
    JXLSource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->budget.limit = IIOPLUS_MAX_DECODED_BYTES * 2;
    pthread_mutex_init(&s->budget.lock, NULL);
    s->memory = (JxlMemoryManager){ &s->budget, budgetAlloc, budgetFree };
    s->data = CFRetain(data);
    if (!scan(s)) {
        releaseJXLSource(s);
        *status = -4;
        return NULL;
    }
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatJXL, parseJXL, releaseJXLSource);
}

static size_t jxlImageCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    JXLSource *s = source ? source->parsed : NULL;
    size_t count = s ? s->frames : 0;
    if (status)
        *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
    return count;
}

static void jxlAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    JXLSource *s = source ? source->parsed : NULL;
    if (s && s->frames > 1)
        IIOPlusAddSourceLoopCount(imageSource, kJXLDictionary, s->info.animation.num_loops);
    IIOPlusSourceRelease(source);
}

typedef struct DecodeContext {
    IIOPlusSource *source;
    size_t index;
} DecodeContext;

static void releaseDecodeContext(void *context)
{
    DecodeContext *c = context;
    IIOPlusSourceRelease(c->source);
    free(c);
}

/* Grey images that keep their original profile decode as grey (with alpha when present) in their
 * own grey colour space: libjxl cannot convert them to sRGB, and their samples follow the file's
 * tone curve (linear, gamma 1.8, ...). Others decode as RGBA in sRGB or the file's RGB space. */
static unsigned outputChannels(const JXLSource *s)
{
    if (s->gray && !s->convertToSRGB)
        return s->alpha ? 2 : 1;
    return 4;
}

static bool decodeJXL(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    DecodeContext *c = context;
    JXLSource *s = c->source->parsed;
    bool ok = false;
    pthread_mutex_lock(&c->source->lock);
    if (!s->decoder || c->index < s->nextFrame) {
        if (s->decoder)
            JxlDecoderDestroy(s->decoder);
        s->decoder = newDecoder(s, JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE);
        s->nextFrame = 0;
    }
    JxlDecoder *d = s->decoder;
    if (d && c->index > s->nextFrame) {
        JxlDecoderSkipFrames(d, c->index - s->nextFrame);
        s->nextFrame = c->index;
    }
    unsigned channels = outputChannels(s), colours = channels - (s->alpha ? 1 : 0);
    if (channels == 4)
        colours = 3;
    JxlPixelFormat format = { channels, s->sixteen ? JXL_TYPE_UINT16 : JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, bytesPerRow };
    while (d) {
        JxlDecoderStatus status = JxlDecoderProcessInput(d);
        if (status == JXL_DEC_COLOR_ENCODING) {
            if (s->convertToSRGB)
                setXYBOutput(d, s);
        } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            size_t needed;
            if (JxlDecoderImageOutBufferSize(d, &format, &needed) != JXL_DEC_SUCCESS ||
                needed > bytesPerRow * s->height ||
                JxlDecoderSetImageOutBuffer(d, &format, pixels, bytesPerRow * s->height) != JXL_DEC_SUCCESS)
                break;
        } else if (status == JXL_DEC_FULL_IMAGE) {
            s->nextFrame++;
            ok = true;
            break;
        } else {
            break;
        }
    }
    if (!ok && s->decoder) {
        JxlDecoderDestroy(s->decoder);
        s->decoder = NULL;
    }
    pthread_mutex_unlock(&c->source->lock);
    if (ok && s->alpha && channels == 4) {
        /* libjxl delivers straight alpha; RGBA images are handed over premultiplied. Grey ones
         * keep straight alpha (kCGImageAlphaLast, as ImageIO's PNG reader does): premultiplying
         * samples on a linear or other non-sRGB curve at 8 bits would lose the dark levels. */
        for (size_t y = 0; y < s->height; y++) {
            if (s->sixteen) {
                uint16_t *p = (uint16_t *)(pixels + y * bytesPerRow);
                for (size_t x = 0; x < s->width; x++, p += channels)
                    for (unsigned k = 0; k < colours; k++)
                        p[k] = (uint16_t)(((uint32_t)p[k] * p[channels - 1] + 32767) / 65535);
            } else {
                uint8_t *p = pixels + y * bytesPerRow;
                for (size_t x = 0; x < s->width; x++, p += channels)
                    for (unsigned k = 0; k < colours; k++)
                        p[k] = (uint8_t)(((unsigned)p[k] * p[channels - 1] + 127) / 255);
            }
        }
    }
    return ok;
}

static bool jxlInit(IIOPluginRef plugin, size_t index)
{
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    JXLSource *s = source ? source->parsed : NULL;
    if (!s || index >= s->frames) {
        IIOPlusSourceRelease(source);
        return false;
    }
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->width, s->height, s->sixteen ? 16 : 8, s->alpha, s->gray, 0, s->colorSpace);
    if (s->exif && CFDataGetLength(s->exif) > 4) {
        /* The Exif box starts with a 4-byte offset to the TIFF header. */
        const uint8_t *exif = CFDataGetBytePtr(s->exif);
        size_t length = (size_t)CFDataGetLength(s->exif);
        uint32_t offset = (uint32_t)exif[0] << 24 | (uint32_t)exif[1] << 16 | (uint32_t)exif[2] << 8 | exif[3];
        if (offset < length - 4)
            IIOPlusAddExifProperties(properties, exif + 4 + offset, length - 4 - offset, false);
    }
    if (s->frames > 1)
        IIOPlusAddFrameTiming(properties, kJXLDictionary, s->durations[index], s->info.animation.num_loops,
                              s->width, s->height);

    DecodeContext *context = calloc(1, sizeof *context);
    if (!context) {
        IIOPlusSourceRelease(source);
        return false;
    }
    context->source = source;
    context->index = index;
    unsigned channels = outputChannels(s), bytesPerSample = s->sixteen ? 2 : 1;
    CGImageAlphaInfo alphaInfo = channels < 4 ? (s->alpha ? kCGImageAlphaLast : kCGImageAlphaNone)
                               : s->alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast;
    IIOPlusImageDescription description = {
        .width = s->width, .height = s->height,
        .bitsPerComponent = 8 * bytesPerSample, .bitsPerPixel = 8 * bytesPerSample * channels,
        .bitmapInfo = (CGBitmapInfo)alphaInfo | (s->sixteen ? kCGBitmapByteOrder16Host : 0),
        /* Grey images converted to sRGB decode to RGBA with equal channels. */
        .colorSpace = channels < 4 ? s->colorSpace : s->gray ? IIOPlusSRGBColorSpace() : s->colorSpace,
        .decode = decodeJXL, .context = context, .releaseContext = releaseDecodeContext,
    };
    if (!IIOPlusCheckGeometry(s->width, s->height, channels * bytesPerSample, &description.bytesPerRow, NULL)) {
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

static bool jxlWrite(IIOWriteSessionRef session, CFDictionaryRef destinationProperties, CFArrayRef images, CFArrayRef imageProperties)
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
    JxlEncoder *encoder = JxlEncoderCreate(NULL);
    bool ok = encoder != NULL;
    if (ok)
        ok = JxlEncoderSetParallelRunner(encoder, dispatchRunner, NULL) == JXL_ENC_SUCCESS;
    size_t channels = rendered.gray ? 1 : 4;
    if (ok) {
        JxlBasicInfo info;
        JxlEncoderInitBasicInfo(&info);
        info.xsize = (uint32_t)rendered.width;
        info.ysize = (uint32_t)rendered.height;
        info.bits_per_sample = (uint32_t)rendered.bitsPerComponent;
        info.num_color_channels = rendered.gray ? 1 : 3;
        info.alpha_bits = rendered.hasAlpha ? info.bits_per_sample : 0;
        info.num_extra_channels = rendered.hasAlpha ? 1 : 0;
        info.uses_original_profile = lossless ? JXL_TRUE : JXL_FALSE;
        info.orientation = (JxlOrientation)IIOPlusDestinationOrientation(properties);
        ok = JxlEncoderSetBasicInfo(encoder, &info) == JXL_ENC_SUCCESS;
    }
    if (ok) {
        if (rendered.iccProfile) {
            ok = JxlEncoderSetICCProfile(encoder, CFDataGetBytePtr(rendered.iccProfile),
                                         (size_t)CFDataGetLength(rendered.iccProfile)) == JXL_ENC_SUCCESS;
        } else {
            JxlColorEncoding srgb;
            JxlColorEncodingSetToSRGB(&srgb, rendered.gray);
            ok = JxlEncoderSetColorEncoding(encoder, &srgb) == JXL_ENC_SUCCESS;
        }
    }
    JxlEncoderFrameSettings *settings = ok ? JxlEncoderFrameSettingsCreate(encoder, NULL) : NULL;
    ok = settings != NULL;
    if (ok) {
        if (lossless)
            ok = JxlEncoderSetFrameLossless(settings, JXL_TRUE) == JXL_ENC_SUCCESS;
        else
            ok = JxlEncoderSetFrameDistance(settings, JxlEncoderDistanceFromQuality((float)(quality * 100))) == JXL_ENC_SUCCESS;
    }
    if (ok) {
        JxlPixelFormat format = { (uint32_t)channels, rendered.bitsPerComponent == 16 ? JXL_TYPE_UINT16 : JXL_TYPE_UINT8,
                                  JXL_NATIVE_ENDIAN, rendered.bytesPerRow };
        if (!rendered.hasAlpha && !rendered.gray) {
            /* RGBX: present it to libjxl as RGB. */
            size_t bpc = rendered.bitsPerComponent / 8;
            for (size_t y = 0; y < rendered.height; y++) {
                uint8_t *line = rendered.pixels + y * rendered.bytesPerRow;
                for (size_t x = 0; x < rendered.width; x++)
                    memmove(line + x * 3 * bpc, line + x * 4 * bpc, 3 * bpc);
            }
            format.num_channels = 3;
            format.align = rendered.bytesPerRow;
        }
        ok = JxlEncoderAddImageFrame(settings, &format, rendered.pixels, rendered.bytesPerRow * rendered.height) == JXL_ENC_SUCCESS;
        JxlEncoderCloseInput(encoder);
    }
    size_t capacity = 1 << 16, used = 0;
    uint8_t *output = ok ? malloc(capacity) : NULL;
    ok = output != NULL;
    while (ok) {
        uint8_t *next = output + used;
        size_t available = capacity - used;
        JxlEncoderStatus status = JxlEncoderProcessOutput(encoder, &next, &available);
        used = (size_t)(next - output);
        if (status == JXL_ENC_SUCCESS)
            break;
        if (status != JXL_ENC_NEED_MORE_OUTPUT || capacity > IIOPLUS_MAX_DECODED_BYTES) {
            ok = false;
            break;
        }
        uint8_t *grown = realloc(output, capacity * 2);
        if (!grown) {
            ok = false;
            break;
        }
        output = grown;
        capacity *= 2;
    }
    ok = ok && IIOPlusWriteAll(session, output, used);
    free(output);
    if (encoder)
        JxlEncoderDestroy(encoder);
    IIOPlusRenderedImageFree(&rendered);
    return ok;
}

static const IIOPlusFormatCallbacks kJXLCallbacks = {
    .imageCount = jxlImageCount,
    .addSourceProperties = jxlAddSourceProperties,
    .init = jxlInit,
    .write = jxlWrite,
};

__attribute__((visibility("default"))) const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    if (!host || host->version != IIOPLUS_INTERFACE_VERSION || format != IIOPlusFormatJXL)
        return NULL;
    IIOPlusEngineSetHost(host);
    return &kJXLCallbacks;
}
