/*
 * WebP source and destination engine, on libwebp (decode, demux, anim_decode, encode, mux).
 *
 * Still images decode straight into the CGImage's buffer. Animations are composited by
 * WebPAnimDecoder, which runs forward only: the per-source decoder is advanced to the requested
 * frame, and rewound when an earlier frame is asked for.
 */
#include "../Common/EngineSupport.h"

#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>

#include <stdlib.h>
#include <string.h>

static CFStringRef const kWebPDictionary = CFSTR("{WebP}");
typedef struct WebPSource {
    WebPDemuxer *demux;
    uint32_t width, height, frames, loops, flags;
    WebPAnimDecoder *animation;     /* animated files only */
    int animationFrame;             /* index of the frame the decoder last produced, -1 before the first */
    CGColorSpaceRef colorSpace;
    int orientation;
    WebPData exif;                  /* points into the source data */
    bool alpha;                     /* the decoded canvas can have transparency */
} WebPSource;

static void releaseWebPSource(void *parsed)
{
    WebPSource *s = parsed;
    if (s->animation)
        WebPAnimDecoderDelete(s->animation);
    if (s->demux)
        WebPDemuxDelete(s->demux);
    if (s->colorSpace)
        CGColorSpaceRelease(s->colorSpace);
    free(s);
}

static void *parseWebP(CFDataRef data, bool final, IIOSourceStatus *status)
{
    WebPData bytes = { CFDataGetBytePtr(data), (size_t)CFDataGetLength(data) };
    WebPDemuxState state;
    WebPDemuxer *demux = WebPDemuxPartial(&bytes, &state);
    if (!demux || state < WEBP_DEMUX_PARSED_HEADER) {
        if (demux)
            WebPDemuxDelete(demux);
        *status = final ? -4 /* kCGImageStatusInvalidData */ : -2 /* kCGImageStatusReadingHeader */;
        return NULL;
    }
    if (state != WEBP_DEMUX_DONE) {
        WebPDemuxDelete(demux);
        *status = final ? -5 /* kCGImageStatusUnexpectedEOF */ : -1 /* kCGImageStatusIncomplete */;
        return NULL;
    }
    WebPSource *s = calloc(1, sizeof *s);
    if (!s) {
        WebPDemuxDelete(demux);
        return NULL;
    }
    s->demux = demux;
    s->width = WebPDemuxGetI(demux, WEBP_FF_CANVAS_WIDTH);
    s->height = WebPDemuxGetI(demux, WEBP_FF_CANVAS_HEIGHT);
    s->frames = WebPDemuxGetI(demux, WEBP_FF_FRAME_COUNT);
    s->loops = WebPDemuxGetI(demux, WEBP_FF_LOOP_COUNT);
    s->flags = WebPDemuxGetI(demux, WEBP_FF_FORMAT_FLAGS);
    s->animationFrame = -1;
    size_t row;
    if (s->frames == 0 || s->frames > IIOPLUS_MAX_FRAMES || !IIOPlusCheckGeometry(s->width, s->height, 4, &row, NULL)) {
        releaseWebPSource(s);
        *status = -4;
        return NULL;
    }

    /* WebPAnimDecoder leaves the canvas transparent where no frame has drawn, so an animation
     * with a frame that does not cover the canvas has transparency even without the ALPHA flag. */
    s->alpha = (s->flags & ALPHA_FLAG) != 0;
    if (!s->alpha && (s->flags & ANIMATION_FLAG)) {
        WebPIterator frame;
        if (WebPDemuxGetFrame(demux, 1, &frame)) {
            do
                s->alpha = frame.x_offset != 0 || frame.y_offset != 0 ||
                           (uint32_t)frame.width != s->width || (uint32_t)frame.height != s->height;
            while (!s->alpha && WebPDemuxNextFrame(&frame));
            WebPDemuxReleaseIterator(&frame);
        }
    }

    WebPChunkIterator chunk;
    if ((s->flags & ICCP_FLAG) && WebPDemuxGetChunk(demux, "ICCP", 1, &chunk)) {
        s->colorSpace = IIOPlusColorSpaceFromICC(chunk.chunk.bytes, chunk.chunk.size, false);
        WebPDemuxReleaseChunkIterator(&chunk);
    }
    if (!s->colorSpace)
        s->colorSpace = CGColorSpaceRetain(IIOPlusSRGBColorSpace());
    if ((s->flags & EXIF_FLAG) && WebPDemuxGetChunk(demux, "EXIF", 1, &chunk)) {
        s->exif = chunk.chunk;
        s->orientation = IIOPlusExifOrientation(s->exif.bytes, s->exif.size);
        WebPDemuxReleaseChunkIterator(&chunk);
    }
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session)
{
    return IIOPlusSourceGet(session, IIOPlusFormatWebP, parseWebP, releaseWebPSource);
}

static size_t webpImageCount(IIOReadSessionRef session, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    if (!source) {
        if (status) *status = -4;
        return 0;
    }
    WebPSource *s = source->parsed;
    size_t count = s ? s->frames : 0;
    if (status) *status = source->status;
    IIOPlusSourceRelease(source);
    return count;
}

static void webpAddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    IIOPlusSource *source = sourceFor(session);
    WebPSource *s = source ? source->parsed : NULL;
    if (s && s->frames > 1)
        IIOPlusAddSourceLoopCount(imageSource, kWebPDictionary, s->loops);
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

static bool decodeStill(WebPSource *s, uint8_t *pixels, size_t bytesPerRow)
{
    WebPIterator frame;
    if (!WebPDemuxGetFrame(s->demux, 1, &frame))
        return false;
    WebPDecoderConfig config;
    bool ok = WebPInitDecoderConfig(&config);
    if (ok) {
        config.output.colorspace = MODE_rgbA; /* premultiplied */
        config.output.is_external_memory = 1;
        config.output.u.RGBA.rgba = pixels;
        config.output.u.RGBA.stride = (int)bytesPerRow;
        config.output.u.RGBA.size = bytesPerRow * s->height;
        ok = (uint32_t)frame.width == s->width && (uint32_t)frame.height == s->height &&
             WebPDecode(frame.fragment.bytes, frame.fragment.size, &config) == VP8_STATUS_OK;
        WebPFreeDecBuffer(&config.output);
    }
    WebPDemuxReleaseIterator(&frame);
    return ok;
}

static bool decodeAnimationFrame(IIOPlusSource *source, WebPSource *s, size_t index, uint8_t *pixels, size_t bytesPerRow)
{
    if (!s->animation || (int)index <= s->animationFrame) {
        if (s->animation)
            WebPAnimDecoderDelete(s->animation);
        WebPAnimDecoderOptions options;
        if (!WebPAnimDecoderOptionsInit(&options))
            return false;
        options.color_mode = MODE_rgbA;
        options.use_threads = 0;
        WebPData bytes = { CFDataGetBytePtr(source->data), (size_t)CFDataGetLength(source->data) };
        s->animation = WebPAnimDecoderNew(&bytes, &options);
        s->animationFrame = -1;
        if (!s->animation)
            return false;
    }
    uint8_t *canvas = NULL;
    int timestamp;
    while (s->animationFrame < (int)index) {
        if (!WebPAnimDecoderHasMoreFrames(s->animation) || !WebPAnimDecoderGetNext(s->animation, &canvas, &timestamp)) {
            WebPAnimDecoderDelete(s->animation);
            s->animation = NULL;
            return false;
        }
        s->animationFrame++;
    }
    for (uint32_t y = 0; y < s->height; y++)
        memcpy(pixels + y * bytesPerRow, canvas + (size_t)y * s->width * 4, (size_t)s->width * 4);
    return true;
}

static bool decodeWebP(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    DecodeContext *c = context;
    WebPSource *s = c->source->parsed;
    pthread_mutex_lock(&c->source->lock);
    /* An animation is composited onto its canvas even when it has one frame: that frame can be
     * smaller than the canvas or offset within it. */
    bool ok = s->frames == 1 && !(s->flags & ANIMATION_FLAG)
                  ? decodeStill(s, pixels, bytesPerRow)
                  : decodeAnimationFrame(c->source, s, c->index, pixels, bytesPerRow);
    pthread_mutex_unlock(&c->source->lock);
    return ok;
}

static void addFrameTiming(CFMutableDictionaryRef properties, WebPSource *s, size_t index)
{
    WebPIterator frame;
    if (!WebPDemuxGetFrame(s->demux, (int)index + 1, &frame))
        return;
    double delay = frame.duration / 1000.0;
    WebPDemuxReleaseIterator(&frame);
    IIOPlusAddFrameTiming(properties, kWebPDictionary, delay, s->loops, s->width, s->height);
}

static bool webpInit(IIOPluginRef plugin, size_t index)
{
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin));
    WebPSource *s = source ? source->parsed : NULL;
    if (!s || index >= s->frames) {
        IIOPlusSourceRelease(source);
        return false;
    }
    bool alpha = s->alpha;
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, s->width, s->height, 8, alpha, false, s->orientation, s->colorSpace);
    if (s->exif.size)
        IIOPlusAddExifProperties(properties, s->exif.bytes, s->exif.size, true);
    if (s->frames > 1 && properties)
        addFrameTiming(properties, s, index);

    DecodeContext *context = calloc(1, sizeof *context);
    if (!context) {
        IIOPlusSourceRelease(source);
        return false;
    }
    context->source = source; /* the context's reference */
    context->index = index;
    IIOPlusImageDescription description = {
        .width = s->width, .height = s->height, .bitsPerComponent = 8, .bitsPerPixel = 32,
        .bitmapInfo = (CGBitmapInfo)(alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast),
        .colorSpace = s->colorSpace, .decode = decodeWebP, .context = context,
        .releaseContext = releaseDecodeContext,
    };
    if (!IIOPlusCheckGeometry(s->width, s->height, 4, &description.bytesPerRow, NULL)) {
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

static int writeToMemory(const uint8_t *data, size_t size, const WebPPicture *picture)
{
    return WebPMemoryWrite(data, size, picture);
}

/* A TIFF-structured EXIF blob holding only the orientation tag. */
static void orientationExif(int orientation, uint8_t out[26])
{
    static const uint8_t header[] = { 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0 };
    memcpy(out, header, sizeof header);
    out[18] = (uint8_t)orientation; out[19] = 0; out[20] = 0; out[21] = 0;
    memset(out + 22, 0, 4); /* next IFD */
}

/* Each grey level of `profile` (NULL: generic grey, gamma 2.2) as sRGB, converted by CoreGraphics. */
static bool grayToSRGB(CFDataRef profile, uint8_t table[256][4])
{
    CGColorSpaceRef gray = profile ? CGColorSpaceCreateWithICCProfile(profile)
                                   : CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    uint8_t ramp[256];
    for (int i = 0; i < 256; i++)
        ramp[i] = (uint8_t)i;
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, ramp, sizeof ramp, NULL);
    CGImageRef image = gray && provider ? CGImageCreate(256, 1, 8, 8, 256, gray, (CGBitmapInfo)kCGImageAlphaNone,
                                                        provider, NULL, false, kCGRenderingIntentDefault) : NULL;
    CGContextRef context = srgb ? CGBitmapContextCreate(table, 256, 1, 8, 256 * 4, srgb,
                                                        (CGBitmapInfo)kCGImageAlphaNoneSkipLast) : NULL;
    bool ok = image && context;
    if (ok) {
        CGContextSetBlendMode(context, kCGBlendModeCopy);
        CGContextSetInterpolationQuality(context, kCGInterpolationNone);
        CGContextDrawImage(context, CGRectMake(0, 0, 256, 1), image);
    }
    if (context) CGContextRelease(context);
    if (image) CGImageRelease(image);
    if (provider) CGDataProviderRelease(provider);
    if (srgb) CGColorSpaceRelease(srgb);
    if (gray) CGColorSpaceRelease(gray);
    return ok;
}

static bool webpWrite(IIOWriteSessionRef session, CFDictionaryRef destinationProperties, CFArrayRef images, CFArrayRef imageProperties)
{
    if (!session || !images || CFArrayGetCount(images) != 1)
        return false;
    CFDictionaryRef properties = imageProperties && CFArrayGetCount(imageProperties) > 0
                                     ? CFArrayGetValueAtIndex(imageProperties, 0) : NULL;
    if (properties && CFGetTypeID(properties) != CFDictionaryGetTypeID())
        properties = NULL;
    IIOPlusRenderedImage rendered;
    if (!IIOPlusRenderDestinationImage((IIOPixelDataProviderRef)CFArrayGetValueAtIndex(images, 0), false, &rendered))
        return false;
    if (rendered.width > WEBP_MAX_DIMENSION || rendered.height > WEBP_MAX_DIMENSION || rendered.gray) {
        if (rendered.gray) {
            /* WebP has no grey mode: expand to sRGB through the grey profile, and write no
             * profile (a grey ICC profile cannot describe RGB data; WebP without one is sRGB). */
            size_t row, bytes;
            uint8_t table[256][4];
            uint8_t *rgba = IIOPlusCheckGeometry(rendered.width, rendered.height, 4, &row, &bytes) ? calloc(1, bytes) : NULL;
            if (rgba && rendered.width <= WEBP_MAX_DIMENSION && rendered.height <= WEBP_MAX_DIMENSION &&
                grayToSRGB(rendered.iccProfile, table)) {
                for (size_t y = 0; y < rendered.height; y++)
                    for (size_t x = 0; x < rendered.width; x++) {
                        const uint8_t *v = table[rendered.pixels[y * rendered.bytesPerRow + x]];
                        uint8_t *p = rgba + y * row + x * 4;
                        p[0] = v[0]; p[1] = v[1]; p[2] = v[2]; p[3] = 255;
                    }
                free(rendered.pixels);
                rendered.pixels = rgba;
                rendered.bytesPerRow = row;
                rendered.gray = false;
                if (rendered.iccProfile) {
                    CFRelease(rendered.iccProfile);
                    rendered.iccProfile = NULL;
                }
            } else {
                free(rgba);
                IIOPlusRenderedImageFree(&rendered);
                return false;
            }
        } else {
            IIOPlusRenderedImageFree(&rendered);
            return false;
        }
    }

    double quality = IIOPlusDestinationQuality(properties, destinationProperties, 0.8);
    WebPConfig config;
    WebPPicture picture;
    WebPMemoryWriter writer;
    bool ok = WebPConfigInit(&config) && WebPPictureInit(&picture);
    if (ok) {
        config.lossless = quality >= 1.0;
        config.quality = (float)(config.lossless ? 75 : quality * 100);
        config.method = 4;
        config.exact = 0;
        ok = WebPValidateConfig(&config);
    }
    WebPMemoryWriterInit(&writer);
    if (ok) {
        picture.use_argb = config.lossless;
        picture.width = (int)rendered.width;
        picture.height = (int)rendered.height;
        picture.writer = writeToMemory;
        picture.custom_ptr = &writer;
        ok = rendered.hasAlpha ? WebPPictureImportRGBA(&picture, rendered.pixels, (int)rendered.bytesPerRow)
                               : WebPPictureImportRGBX(&picture, rendered.pixels, (int)rendered.bytesPerRow);
        ok = ok && WebPEncode(&config, &picture);
        WebPPictureFree(&picture);
    }

    int orientation = IIOPlusDestinationOrientation(properties);
    WebPData output = { writer.mem, writer.size };
    WebPData assembled = { NULL, 0 };
    if (ok && (rendered.iccProfile || orientation != 1)) {
        WebPMux *mux = WebPMuxCreate(&output, 0);
        ok = mux != NULL;
        if (ok && rendered.iccProfile) {
            WebPData icc = { CFDataGetBytePtr(rendered.iccProfile), (size_t)CFDataGetLength(rendered.iccProfile) };
            ok = WebPMuxSetChunk(mux, "ICCP", &icc, 1) == WEBP_MUX_OK;
        }
        uint8_t exif[26];
        if (ok && orientation != 1) {
            orientationExif(orientation, exif);
            WebPData exifData = { exif, sizeof exif };
            ok = WebPMuxSetChunk(mux, "EXIF", &exifData, 1) == WEBP_MUX_OK;
        }
        ok = ok && WebPMuxAssemble(mux, &assembled) == WEBP_MUX_OK;
        if (mux)
            WebPMuxDelete(mux);
        if (ok)
            output = assembled;
    }
    ok = ok && IIOPlusWriteAll(session, output.bytes, output.size);
    WebPDataClear(&assembled);
    WebPMemoryWriterClear(&writer);
    IIOPlusRenderedImageFree(&rendered);
    return ok;
}

static const IIOPlusFormatCallbacks kWebPCallbacks = {
    .imageCount = webpImageCount,
    .addSourceProperties = webpAddSourceProperties,
    .init = webpInit,
    .write = webpWrite,
};

__attribute__((visibility("default"))) const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    if (!host || host->version != IIOPLUS_INTERFACE_VERSION || format != IIOPlusFormatWebP)
        return NULL;
    IIOPlusEngineSetHost(host);
    return &kWebPCallbacks;
}
