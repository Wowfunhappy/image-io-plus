/*
 * HEIF/HEIC source and destination engine, on libheif (HEVC decoding by libde265, encoding by
 * kvazaar).
 *
 * Images are the top-level items, the primary one first. libheif applies the clean aperture,
 * rotation and mirror properties, so pixels are display-oriented and no orientation property is
 * reported. Every context carries security limits derived from the ImageIOPlus limits.
 */
#include "../Common/EngineSupport.h"

#include <libheif/heif.h>
#include <libheif/heif_sequences.h>

#include <dispatch/dispatch.h>

#include <stdlib.h>
#include <string.h>

typedef struct HEIFSource {
    heif_context *context;
    size_t count;
    heif_item_id *ids;           /* still images, primary first */

    /* An image sequence (msf1), when the file has no still images. Its track only decodes
     * forward, so frames come from a context of their own, recreated to go back. */
    bool sequence;
    CFDataRef data;
    double frameDuration;        /* seconds; the sequence's average */
    long long loops;
    uint16_t sequenceWidth, sequenceHeight;
    bool sequenceAlpha;
    heif_context *sequenceContext;
    heif_track *sequenceTrack;
    size_t sequenceNext;         /* the frame the track decodes next */
} HEIFSource;

static void closeSequence(HEIFSource *s)
{
    if (s->sequenceTrack)
        heif_track_release(s->sequenceTrack);
    if (s->sequenceContext)
        heif_context_free(s->sequenceContext);
    s->sequenceTrack = NULL;
    s->sequenceContext = NULL;
    s->sequenceNext = 0;
}

static void releaseHEIFSource(void *parsed)
{
    HEIFSource *s = parsed;
    closeSequence(s);
    if (s->context)
        heif_context_free(s->context);
    if (s->data)
        CFRelease(s->data);
    free(s->ids);
    free(s);
}

static void applyLimits(heif_context *context)
{
    heif_security_limits *limits = heif_context_get_security_limits(context);
    if (!limits)
        return;
    uint64_t pixels = IIOPLUS_MAX_DECODED_BYTES / 8;
    if (limits->max_image_size_pixels == 0 || limits->max_image_size_pixels > pixels)
        limits->max_image_size_pixels = pixels;
    if (limits->version >= 2 && (limits->max_total_memory == 0 || limits->max_total_memory > IIOPLUS_MAX_DECODED_BYTES * 2))
        limits->max_total_memory = IIOPLUS_MAX_DECODED_BYTES * 2;
    if (limits->max_color_profile_size == 0 || limits->max_color_profile_size > (4u << 20))
        limits->max_color_profile_size = 4u << 20;
}

static heif_context *openContext(CFDataRef data)
{
    heif_context *context = heif_context_alloc();
    if (!context)
        return NULL;
    applyLimits(context);
    if (heif_context_read_from_memory_without_copy(context, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data),
                                                   NULL).code != heif_error_Ok) {
        heif_context_free(context);
        return NULL;
    }
    return context;
}

/* Counts the first visual track's frames without decoding them. */
static bool scanSequence(HEIFSource *s)
{
    heif_context *context = openContext(s->data);
    heif_track *track = context ? heif_context_get_track(context, 0) : NULL;
    bool ok = track != NULL;
    if (ok) {
        ok = heif_track_get_image_resolution(track, &s->sequenceWidth, &s->sequenceHeight).code == heif_error_Ok;
        s->sequenceAlpha = heif_track_has_alpha_channel(track) != 0;
        s->loops = heif_track_get_number_of_repetitions(track);
        heif_raw_sequence_sample *sample;
        while (ok && s->count < IIOPLUS_MAX_FRAMES &&
               heif_track_get_next_raw_sequence_sample(track, &sample).code == heif_error_Ok) {
            heif_raw_sequence_sample_release(sample);
            s->count++;
        }
        uint32_t timescale = heif_context_get_sequence_timescale(context);
        if (s->count && timescale)
            s->frameDuration = (double)heif_context_get_sequence_duration(context) / timescale / s->count;
    }
    if (track)
        heif_track_release(track);
    if (context)
        heif_context_free(context);
    return ok && s->count > 0;
}

static void *parseHEIF(CFDataRef data, bool final, IIOSourceStatus *status)
{
    if (!final) {
        *status = -1;
        return NULL;
    }
    HEIFSource *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->context = heif_context_alloc();
    if (!s->context) {
        free(s);
        return NULL;
    }
    applyLimits(s->context);
    heif_error error = heif_context_read_from_memory_without_copy(s->context, CFDataGetBytePtr(data),
                                                                  (size_t)CFDataGetLength(data), NULL);
    int top = error.code == heif_error_Ok ? heif_context_get_number_of_top_level_images(s->context) : 0;
    if (top <= 0 && error.code == heif_error_Ok && heif_context_has_sequence(s->context)) {
        s->sequence = true;
        s->data = CFRetain(data);
        if (!scanSequence(s)) {
            releaseHEIFSource(s);
            *status = -4;
            return NULL;
        }
        *status = 0;
        return s;
    }
    heif_item_id primary = 0;
    if (top <= 0 || top > (int)IIOPLUS_MAX_FRAMES ||
        heif_context_get_primary_image_ID(s->context, &primary).code != heif_error_Ok) {
        releaseHEIFSource(s);
        *status = -4;
        return NULL;
    }
    /* The primary image comes first. libheif can name a primary that is not among the top-level
     * images (one that is also another item's thumbnail or auxiliary image), so room is kept for
     * it besides the listed ones. */
    heif_item_id *all = calloc((size_t)top, sizeof *all);
    s->ids = calloc((size_t)top + 1, sizeof *s->ids);
    if (!all || !s->ids) {
        free(all);
        releaseHEIFSource(s);
        return NULL;
    }
    int listed = heif_context_get_list_of_top_level_image_IDs(s->context, all, top);
    if (listed > top)
        listed = top;
    s->ids[s->count++] = primary;
    for (int i = 0; i < listed; i++)
        if (all[i] != primary)
            s->ids[s->count++] = all[i];
    free(all);
    *status = 0;
    return s;
}

static IIOPlusSource *sourceFor(IIOReadSessionRef session, IIOPlusFormat format)
{
    return IIOPlusSourceGet(session, format, parseHEIF, releaseHEIFSource);
}

static size_t heifImageCount(IIOReadSessionRef session, IIOSourceStatus *status, IIOPlusFormat format)
{
    IIOPlusSource *source = sourceFor(session, format);
    HEIFSource *s = source ? source->parsed : NULL;
    size_t count = s ? s->count : 0;
    if (status)
        *status = source ? source->status : -4;
    IIOPlusSourceRelease(source);
    return count;
}

static size_t heifCount(IIOReadSessionRef session, IIOSourceStatus *status) { return heifImageCount(session, status, IIOPlusFormatHEIF); }
static size_t heicCount(IIOReadSessionRef session, IIOSourceStatus *status) { return heifImageCount(session, status, IIOPlusFormatHEIC); }

typedef struct DecodeContext {
    IIOPlusSource *source;
    heif_image_handle *handle;   /* still images */
    size_t frame;                /* sequences */
    size_t width, height;
    int bits;
    bool alpha;
} DecodeContext;

static void releaseDecodeContext(void *context)
{
    DecodeContext *c = context;
    if (c->handle)
        heif_image_handle_release(c->handle);
    IIOPlusSourceRelease(c->source);
    free(c);
}

static bool decodeHEIF(void *context, uint8_t *pixels, size_t bytesPerRow)
{
    DecodeContext *c = context;
    bool sixteen = c->bits > 8;
    heif_chroma chroma = sixteen ? (c->alpha ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RRGGBB_LE)
                                 : (c->alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB);
    heif_decoding_options *options = heif_decoding_options_alloc();
    heif_image *image = NULL;
    heif_error error = { heif_error_Decoder_plugin_error, heif_suberror_Unspecified, "" };
    pthread_mutex_lock(&c->source->lock);
    if (c->handle) {
        error = heif_decode_image(c->handle, &image, heif_colorspace_RGB, chroma, options);
    } else {
        HEIFSource *s = c->source->parsed;
        if (s->sequenceTrack && c->frame < s->sequenceNext)
            closeSequence(s);
        if (!s->sequenceTrack) {
            s->sequenceContext = openContext(s->data);
            s->sequenceTrack = s->sequenceContext ? heif_context_get_track(s->sequenceContext, 0) : NULL;
        }
        while (s->sequenceTrack) {
            error = heif_track_decode_next_image(s->sequenceTrack, &image, heif_colorspace_RGB, chroma, options);
            if (error.code != heif_error_Ok) {
                closeSequence(s);
                break;
            }
            if (s->sequenceNext++ == c->frame)
                break;
            heif_image_release(image);
            image = NULL;
        }
    }
    pthread_mutex_unlock(&c->source->lock);
    heif_decoding_options_free(options);
    if (error.code != heif_error_Ok || !image)
        return false;
    size_t stride = 0;
    const uint8_t *plane = heif_image_get_plane_readonly2(image, heif_channel_interleaved, &stride);
    bool ok = plane && (size_t)heif_image_get_width(image, heif_channel_interleaved) == c->width &&
              (size_t)heif_image_get_height(image, heif_channel_interleaved) == c->height;
    int depth = sixteen ? heif_image_get_bits_per_pixel_range(image, heif_channel_interleaved) : 8;
    int channels = c->alpha ? 4 : 3;
    for (size_t y = 0; ok && y < c->height; y++) {
        const uint8_t *in = plane + y * stride;
        uint8_t *out = pixels + y * bytesPerRow;
        for (size_t x = 0; x < c->width; x++) {
            if (sixteen) {
                uint16_t v[4] = { 0, 0, 0, 65535 };
                for (int k = 0; k < channels; k++) {
                    uint32_t raw = (uint32_t)in[(x * channels + k) * 2] | (uint32_t)in[(x * channels + k) * 2 + 1] << 8;
                    /* Scale [0, 2^depth - 1] to [0, 65535]. */
                    v[k] = depth >= 16 ? (uint16_t)raw : (uint16_t)(raw << (16 - depth) | raw >> (2 * depth - 16));
                }
                if (c->alpha)
                    for (int k = 0; k < 3; k++)
                        v[k] = (uint16_t)(((uint32_t)v[k] * v[3] + 32767) / 65535);
                memcpy(out + x * 8, v, 8);
            } else {
                uint8_t v[4] = { 0, 0, 0, 255 };
                memcpy(v, in + x * channels, (size_t)channels);
                if (c->alpha)
                    for (int k = 0; k < 3; k++)
                        v[k] = (uint8_t)(((unsigned)v[k] * v[3] + 127) / 255);
                memcpy(out + x * 4, v, 4);
            }
        }
    }
    heif_image_release(image);
    return ok;
}

static CGColorSpaceRef colorSpaceFor(const heif_image_handle *handle)
{
    CGColorSpaceRef space = NULL;
    size_t size = heif_image_handle_get_raw_color_profile_size(handle);
    if (size > 0 && size < (4u << 20)) {
        uint8_t *icc = malloc(size);
        if (icc && heif_image_handle_get_raw_color_profile(handle, icc).code == heif_error_Ok)
            space = IIOPlusColorSpaceFromICC(icc, size, false);
        free(icc);
    }
    if (!space) {
        heif_color_profile_nclx *nclx = NULL;
        if (heif_image_handle_get_nclx_color_profile(handle, &nclx).code == heif_error_Ok && nclx) {
            space = IIOPlusColorSpaceFromCICP(nclx->color_primaries, nclx->transfer_characteristics, false);
            heif_nclx_color_profile_free(nclx);
        }
    }
    return space ? space : CGColorSpaceRetain(IIOPlusSRGBColorSpace());
}

static void addExif(CFMutableDictionaryRef properties, const heif_image_handle *handle)
{
    heif_item_id id;
    if (!properties || heif_image_handle_get_list_of_metadata_block_IDs(handle, "Exif", &id, 1) != 1)
        return;
    size_t size = heif_image_handle_get_metadata_size(handle, id);
    if (size <= 4 || size > (1u << 20))
        return;
    uint8_t *exif = malloc(size);
    if (exif && heif_image_handle_get_metadata(handle, id, exif).code == heif_error_Ok) {
        /* The Exif item starts with a 4-byte offset to the TIFF header. */
        uint32_t offset = (uint32_t)exif[0] << 24 | (uint32_t)exif[1] << 16 | (uint32_t)exif[2] << 8 | exif[3];
        if (offset < size - 4)
            IIOPlusAddExifProperties(properties, exif + 4 + offset, size - 4 - offset, false);
    }
    free(exif);
}

static CFStringRef const kHEICSDictionary = CFSTR("{HEICS}");

/* Takes over the caller's reference to `source`. */
static bool sequenceInit(IIOPluginRef plugin, IIOPlusSource *source, HEIFSource *s, size_t index)
{
    DecodeContext *context = calloc(1, sizeof *context);
    if (!context) {
        IIOPlusSourceRelease(source);
        return false;
    }
    context->source = source;
    context->frame = index;
    context->width = s->sequenceWidth;
    context->height = s->sequenceHeight;
    context->bits = 8;
    context->alpha = s->sequenceAlpha;
    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, context->width, context->height, 8, context->alpha, false, 0, IIOPlusSRGBColorSpace());
    IIOPlusAddFrameTiming(properties, kHEICSDictionary, s->frameDuration, s->loops, context->width, context->height);
    IIOPlusImageDescription description = {
        .width = context->width, .height = context->height, .bitsPerComponent = 8, .bitsPerPixel = 32,
        .bitmapInfo = (CGBitmapInfo)(context->alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast),
        .colorSpace = IIOPlusSRGBColorSpace(), .decode = decodeHEIF, .context = context,
        .releaseContext = releaseDecodeContext,
    };
    if (!IIOPlusCheckGeometry(context->width, context->height, 4, &description.bytesPerRow, NULL)) {
        releaseDecodeContext(context);
        return false;
    }
    CGImageRef image = IIOPlusCreateLazyImage(&description);
    bool ok = image && IIOPlusPluginSetImage(plugin, image);
    if (image)
        CGImageRelease(image);
    return ok;
}

static bool heifInit(IIOPluginRef plugin, size_t index, IIOPlusFormat format)
{
    IIOPlusSource *source = sourceFor(gIIOPlusHost->pluginGetSession(plugin), format);
    HEIFSource *s = source ? source->parsed : NULL;
    if (s && s->sequence) {
        if (index < s->count)
            return sequenceInit(plugin, source, s, index);
        IIOPlusSourceRelease(source);
        return false;
    }
    heif_image_handle *handle = NULL;
    if (s && index < s->count) {
        pthread_mutex_lock(&source->lock);
        if (heif_context_get_image_handle(s->context, s->ids[index], &handle).code != heif_error_Ok)
            handle = NULL;
        pthread_mutex_unlock(&source->lock);
    }
    if (!handle) {
        IIOPlusSourceRelease(source);
        return false;
    }
    DecodeContext *context = calloc(1, sizeof *context);
    if (!context) {
        heif_image_handle_release(handle);
        IIOPlusSourceRelease(source);
        return false;
    }
    context->source = source;
    context->handle = handle;
    context->width = (size_t)heif_image_handle_get_width(handle);
    context->height = (size_t)heif_image_handle_get_height(handle);
    context->bits = heif_image_handle_get_luma_bits_per_pixel(handle);
    context->alpha = heif_image_handle_has_alpha_channel(handle) != 0;
    bool sixteen = context->bits > 8;
    CGColorSpaceRef space = colorSpaceFor(handle);

    CFMutableDictionaryRef properties = gIIOPlusHost->pluginGetProperties(plugin);
    IIOPlusSetBasicProperties(properties, context->width, context->height, sixteen ? 16 : 8, context->alpha, false, 0, space);
    addExif(properties, handle);

    IIOPlusImageDescription description = {
        .width = context->width, .height = context->height,
        .bitsPerComponent = sixteen ? 16 : 8, .bitsPerPixel = sixteen ? 64 : 32,
        .bitmapInfo = (CGBitmapInfo)(context->alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast) |
                      (sixteen ? kCGBitmapByteOrder16Host : 0),
        .colorSpace = space, .decode = decodeHEIF, .context = context, .releaseContext = releaseDecodeContext,
    };
    bool ok = IIOPlusCheckGeometry(context->width, context->height, sixteen ? 8 : 4, &description.bytesPerRow, NULL);
    CGImageRef image = NULL;
    if (ok)
        image = IIOPlusCreateLazyImage(&description); /* releases the context on failure */
    else
        releaseDecodeContext(context);
    CGColorSpaceRelease(space);
    ok = image && IIOPlusPluginSetImage(plugin, image);
    if (image)
        CGImageRelease(image);
    return ok;
}

static bool heifInitHEIF(IIOPluginRef plugin, size_t index) { return heifInit(plugin, index, IIOPlusFormatHEIF); }
static bool heifInitHEIC(IIOPluginRef plugin, size_t index) { return heifInit(plugin, index, IIOPlusFormatHEIC); }

/* ---- destination ------------------------------------------------------------------------------ */

typedef struct Output {
    IIOWriteSessionRef session;
    bool ok;
} Output;

static heif_error writeOutput(heif_context *context, const void *data, size_t size, void *userdata)
{
    Output *output = userdata;
    output->ok = output->ok && IIOPlusWriteAll(output->session, data, size);
    heif_error error = { output->ok ? heif_error_Ok : heif_error_Encoding_error, heif_suberror_Unspecified,
                         output->ok ? "" : "write failed" };
    return error;
}

static bool heifWrite(IIOWriteSessionRef session, CFDictionaryRef destinationProperties, CFArrayRef images, CFArrayRef imageProperties)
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
    double quality = IIOPlusDestinationQuality(properties, destinationProperties, 0.8);

    heif_context *context = heif_context_alloc();
    heif_encoder *encoder = NULL;
    heif_image *image = NULL;
    heif_encoding_options *options = heif_encoding_options_alloc();
    bool ok = context && options &&
              heif_context_get_encoder_for_format(context, heif_compression_HEVC, &encoder).code == heif_error_Ok;
    if (ok)
        ok = heif_encoder_set_lossy_quality(encoder, (int)(quality * 100 + 0.5)).code == heif_error_Ok;
    if (ok) {
        if (rendered.gray) {
            ok = heif_image_create((int)rendered.width, (int)rendered.height, heif_colorspace_monochrome,
                                   heif_chroma_monochrome, &image).code == heif_error_Ok &&
                 heif_image_add_plane(image, heif_channel_Y, (int)rendered.width, (int)rendered.height, 8).code == heif_error_Ok;
        } else {
            ok = heif_image_create((int)rendered.width, (int)rendered.height, heif_colorspace_RGB,
                                   rendered.hasAlpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB,
                                   &image).code == heif_error_Ok &&
                 heif_image_add_plane(image, heif_channel_interleaved, (int)rendered.width, (int)rendered.height, 8).code == heif_error_Ok;
        }
    }
    if (ok) {
        size_t stride = 0;
        uint8_t *plane = heif_image_get_plane2(image, rendered.gray ? heif_channel_Y : heif_channel_interleaved, &stride);
        size_t channels = rendered.gray ? 1 : rendered.hasAlpha ? 4 : 3;
        ok = plane != NULL;
        for (size_t y = 0; ok && y < rendered.height; y++) {
            const uint8_t *in = rendered.pixels + y * rendered.bytesPerRow;
            uint8_t *out = plane + y * stride;
            if (channels == 3)
                for (size_t x = 0; x < rendered.width; x++)
                    memcpy(out + x * 3, in + x * 4, 3);
            else
                memcpy(out, in, rendered.width * channels);
        }
    }
    if (ok && rendered.iccProfile)
        ok = heif_image_set_raw_color_profile(image, "prof", CFDataGetBytePtr(rendered.iccProfile),
                                              (size_t)CFDataGetLength(rendered.iccProfile)).code == heif_error_Ok;
    if (ok) {
        options->image_orientation = (enum heif_orientation)IIOPlusDestinationOrientation(properties);
        ok = heif_context_encode_image(context, image, encoder, options, NULL).code == heif_error_Ok;
    }
    if (ok) {
        Output output = { session, true };
        heif_writer writer = { 1, writeOutput };
        ok = heif_context_write(context, &writer, &output).code == heif_error_Ok && output.ok;
    }
    if (image)
        heif_image_release(image);
    if (encoder)
        heif_encoder_release(encoder);
    if (options)
        heif_encoding_options_free(options);
    if (context)
        heif_context_free(context);
    IIOPlusRenderedImageFree(&rendered);
    return ok;
}

static void addSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOPlusFormat format)
{
    IIOPlusSource *source = sourceFor(session, format);
    HEIFSource *s = source ? source->parsed : NULL;
    if (s && s->sequence && s->count > 1)
        IIOPlusAddSourceLoopCount(imageSource, kHEICSDictionary, s->loops);
    IIOPlusSourceRelease(source);
}

static void heifSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    addSourceProperties(session, imageSource, IIOPlusFormatHEIF);
}

static void heicSourceProperties(IIOReadSessionRef session, IIOImageSourceRef imageSource, IIOSourceStatus *status)
{
    addSourceProperties(session, imageSource, IIOPlusFormatHEIC);
}

static const IIOPlusFormatCallbacks kHEIFCallbacks = {
    .imageCount = heifCount, .addSourceProperties = heifSourceProperties, .init = heifInitHEIF, .write = heifWrite,
};
static const IIOPlusFormatCallbacks kHEICCallbacks = {
    .imageCount = heicCount, .addSourceProperties = heicSourceProperties, .init = heifInitHEIC, .write = heifWrite,
};

__attribute__((visibility("default"))) const IIOPlusFormatCallbacks *IIOPlusEngineGetCallbacks(const IIOPlusHost *host, IIOPlusFormat format)
{
    if (!host || host->version != IIOPLUS_INTERFACE_VERSION)
        return NULL;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ heif_init(NULL); });
    IIOPlusEngineSetHost(host);
    return format == IIOPlusFormatHEIF ? &kHEIFCallbacks : format == IIOPlusFormatHEIC ? &kHEICCallbacks : NULL;
}
