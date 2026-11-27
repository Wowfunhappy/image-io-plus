/*
 * libJPEG.dylib: Apple's libjpeg 6b ABI (docs/abi/libJPEG.md) on libjpeg-turbo built for the 6b API
 * (JPEG_LIB_VERSION 62), with deps/patches/libjpeg-turbo.
 *
 * Most exports are linker aliases of the libjpeg-turbo functions of the same name (aliases.txt).
 * The functions here carry Apple's extensions and the limits ImageIO Plus adds:
 *  - Apple's colour spaces 6-9 (XRGB, BGRX, RGBX, XBGR; out of order with libjpeg-turbo's own
 *    6-9), translated where the library interprets them;
 *  - quantisation tables stored transposed between jpeg_read_header and the start of decoding,
 *    where Apple's decoder keeps them and ImageIO reads them;
 *  - Apple's ICC_PROFILE APP2 filter: an out-of-sequence chunk drops it and every later APP2;
 *  - switch_color_deconverter, the 80-byte jpeg_natural_order and the message table export;
 *  - decompression limits: a memory ceiling for whole-image buffers and a cap on scans.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>

#include <jpeglib.h>
#include <jerror.h>
#include <jpegint.h>
#include <jversion.h>

#define EXPORT __attribute__((visibility("default")))

#if __LP64__
_Static_assert(sizeof(struct jpeg_decompress_struct) == 0x278, "libjpeg 6b decompress ABI");
_Static_assert(sizeof(struct jpeg_compress_struct) == 0x208, "libjpeg 6b compress ABI");
_Static_assert(offsetof(struct jpeg_entropy_decoder, insufficient_data) == 0x10, "ImageIO reads entropy+0x10");
#else
_Static_assert(sizeof(struct jpeg_decompress_struct) == 0x1d0, "libjpeg 6b decompress ABI");
_Static_assert(sizeof(struct jpeg_compress_struct) == 0x174, "libjpeg 6b compress ABI");
_Static_assert(offsetof(struct jpeg_entropy_decoder, insufficient_data) == 0x8, "ImageIO reads entropy+0x8");
#endif
_Static_assert(JWRN_HIT_MARKER == 117, "ImageIO special-cases message 117");
_Static_assert(DSTATE_READY == 202 && DSTATE_SCANNING == 205, "ImageIO reads global_state");

/* ---- limits ------------------------------------------------------------------------------------ */

#if __LP64__
#define MAX_MEMORY ((long)2 << 30)
#else
#define MAX_MEMORY ((long)384 << 20)
#endif
#define MAX_SCANS 1000

static void validateDimensions(j_decompress_ptr cinfo, JDIMENSION width, JDIMENSION height,
                               int components)
{
    uint64_t row = (uint64_t)width * (unsigned)(components > 0 ? components : 1);
    uint64_t rgba = (uint64_t)width * height * 4;
    if (row > INT32_MAX || rgba > INT32_MAX)
        ERREXIT(cinfo, JERR_WIDTH_OVERFLOW);
}

/* Per decompress object, allocated in its permanent pool by _cg_jpeg_CreateDecompress and
 * installed as its progress monitor. */
typedef struct ScanLimit {
    struct jpeg_progress_mgr progress;
    bool transposed;            /* the quantisation tables are currently transposed */
} ScanLimit;

static void limitScans(j_common_ptr cinfo)
{
    j_decompress_ptr d = (j_decompress_ptr)cinfo;
    if (d->is_decompressor && d->input_scan_number > MAX_SCANS)
        ERREXIT1(cinfo, JERR_BAD_PROGRESSION, d->input_scan_number);
}

/* ---- Apple colour spaces ------------------------------------------------------------------------ */

enum { APPLE_XRGB = 6, APPLE_BGRX = 7, APPLE_RGBX = 8, APPLE_XBGR = 9 };

/* Decoding fills the pad byte with 0xFF, as Apple's converters do. */
static J_COLOR_SPACE outputSpace(J_COLOR_SPACE space)
{
    switch ((int)space) {
    case APPLE_XRGB: return JCS_EXT_ARGB;
    case APPLE_BGRX: return JCS_EXT_BGRA;
    case APPLE_RGBX: return JCS_EXT_RGBA;
    case APPLE_XBGR: return JCS_EXT_ABGR;
    default: return space;
    }
}

static J_COLOR_SPACE inputSpace(J_COLOR_SPACE space)
{
    switch ((int)space) {
    case APPLE_XRGB: return JCS_EXT_XRGB;
    case APPLE_BGRX: return JCS_EXT_BGRX;
    case APPLE_RGBX: return JCS_EXT_RGBX;
    case APPLE_XBGR: return JCS_EXT_XBGR;
    default: return space;
    }
}

/* ---- transposed quantisation tables ------------------------------------------------------------ */

/* The object's own state, unless its progress monitor has been replaced. */
static ScanLimit *stateOf(j_decompress_ptr cinfo)
{
    return cinfo->progress && cinfo->progress->progress_monitor == limitScans ? (ScanLimit *)cinfo->progress : NULL;
}

/* Fallback for objects without their own state: decompress objects whose tables are currently
 * transposed. */
#define MAX_TRACKED 64
static pthread_mutex_t gTransposedLock = PTHREAD_MUTEX_INITIALIZER;
static j_decompress_ptr gTransposed[MAX_TRACKED];

static void transposeTables(j_decompress_ptr cinfo)
{
    for (int t = 0; t < NUM_QUANT_TBLS; t++) {
        JQUANT_TBL *table = cinfo->quant_tbl_ptrs[t];
        if (!table)
            continue;
        for (int r = 0; r < 8; r++)
            for (int c = r + 1; c < 8; c++) {
                UINT16 v = table->quantval[r * 8 + c];
                table->quantval[r * 8 + c] = table->quantval[c * 8 + r];
                table->quantval[c * 8 + r] = v;
            }
    }
}

static void markTransposed(j_decompress_ptr cinfo)
{
    ScanLimit *state = stateOf(cinfo);
    if (state) {
        if (!state->transposed) {
            transposeTables(cinfo);
            state->transposed = true;
        }
        return;
    }
    pthread_mutex_lock(&gTransposedLock);
    for (int i = 0; i < MAX_TRACKED; i++)
        if (gTransposed[i] == cinfo) {
            pthread_mutex_unlock(&gTransposedLock);
            return;
        }
    for (int i = 0; i < MAX_TRACKED; i++)
        if (!gTransposed[i]) {
            gTransposed[i] = cinfo;
            transposeTables(cinfo);
            break;
        }
    pthread_mutex_unlock(&gTransposedLock);
}

/* Puts the tables back in natural order before libjpeg-turbo latches them for decoding. */
static void restoreTables(j_decompress_ptr cinfo, bool forget)
{
    ScanLimit *state = stateOf(cinfo);
    if (state) {
        if (state->transposed) {
            state->transposed = false;
            if (!forget)
                transposeTables(cinfo);
        }
        return;
    }
    pthread_mutex_lock(&gTransposedLock);
    for (int i = 0; i < MAX_TRACKED; i++)
        if (gTransposed[i] == cinfo) {
            gTransposed[i] = NULL;
            if (!forget)
                transposeTables(cinfo);
        }
    pthread_mutex_unlock(&gTransposedLock);
}

/* ---- ICC_PROFILE APP2 filter -------------------------------------------------------------------- */

static bool isICCChunk(jpeg_saved_marker_ptr m)
{
    return m->marker == JPEG_APP0 + 2 && m->data_length >= 14 && memcmp(m->data, "ICC_PROFILE", 12) == 0;
}

static void filterICCChunks(j_decompress_ptr cinfo)
{
    jpeg_saved_marker_ptr *link = &cinfo->marker_list;
    int previous = -1;
    bool tripped = false;
    while (*link) {
        jpeg_saved_marker_ptr m = *link;
        if (!tripped && isICCChunk(m)) {
            int sequence = m->data[12], count = m->data[13];
            if (sequence > count || (previous >= 0 && sequence <= previous))
                tripped = true;
            else
                previous = sequence;
        }
        if (tripped && m->marker == JPEG_APP0 + 2)
            *link = m->next; /* the marker's memory belongs to the object's pool */
        else
            link = &m->next;
    }
}

/* ---- decompression ------------------------------------------------------------------------------ */

EXPORT void _cg_jpeg_CreateDecompress(j_decompress_ptr cinfo, int version, size_t structsize)
{
    jpeg_CreateDecompress(cinfo, version, structsize);
    cinfo->mem->max_memory_to_use = MAX_MEMORY;
    ScanLimit *limit = (ScanLimit *)(*cinfo->mem->alloc_small)((j_common_ptr)cinfo, JPOOL_PERMANENT, sizeof *limit);
    limit->progress.progress_monitor = limitScans;
    limit->transposed = false;
    cinfo->progress = &limit->progress;
}

EXPORT int _cg_jpeg_read_header(j_decompress_ptr cinfo, boolean requireImage)
{
    restoreTables(cinfo, false);
    int result = jpeg_read_header(cinfo, requireImage);
    /* The library this replaces decoded 8-bit DCT images only; 12-bit and lossless JPEGs are
     * refused here, before ImageIO describes an image it could not decode. */
    if (result == JPEG_HEADER_OK && (cinfo->data_precision != 8 || cinfo->master->lossless))
        ERREXIT1(cinfo, JERR_BAD_PRECISION, cinfo->data_precision);
    if (result == JPEG_HEADER_OK) {
        validateDimensions(cinfo, cinfo->image_width, cinfo->image_height, cinfo->num_components);
        filterICCChunks(cinfo);
        markTransposed(cinfo);
    }
    return result;
}

EXPORT boolean _cg_jpeg_start_decompress(j_decompress_ptr cinfo)
{
    restoreTables(cinfo, false);
    cinfo->out_color_space = outputSpace(cinfo->out_color_space);
    boolean result = jpeg_start_decompress(cinfo);
    if (result)
        validateDimensions(cinfo, cinfo->output_width, cinfo->output_height, cinfo->output_components);
    return result;
}

EXPORT int _cg_jpeg_consume_input(j_decompress_ptr cinfo)
{
    restoreTables(cinfo, false);
    return jpeg_consume_input(cinfo);
}

EXPORT jvirt_barray_ptr *_cg_jpeg_read_coefficients(j_decompress_ptr cinfo)
{
    restoreTables(cinfo, false);
    return jpeg_read_coefficients(cinfo);
}

EXPORT void _cg_jpeg_calc_output_dimensions(j_decompress_ptr cinfo)
{
    J_COLOR_SPACE apple = cinfo->out_color_space;
    cinfo->out_color_space = outputSpace(apple);
    jpeg_calc_output_dimensions(cinfo);
    validateDimensions(cinfo, cinfo->output_width, cinfo->output_height, cinfo->output_components);
    cinfo->out_color_space = apple;
}

EXPORT void _cg_jpeg_destroy_decompress(j_decompress_ptr cinfo)
{
    restoreTables(cinfo, true);
    jpeg_destroy_decompress(cinfo);
}

EXPORT void _cg_jpeg_abort_decompress(j_decompress_ptr cinfo)
{
    restoreTables(cinfo, true);
    jpeg_abort_decompress(cinfo);
}

EXPORT void _cg_jpeg_destroy(j_common_ptr cinfo)
{
    if (cinfo->is_decompressor)
        restoreTables((j_decompress_ptr)cinfo, true);
    jpeg_destroy(cinfo);
}

EXPORT void _cg_jpeg_abort(j_common_ptr cinfo)
{
    if (cinfo->is_decompressor)
        restoreTables((j_decompress_ptr)cinfo, true);
    jpeg_abort(cinfo);
}

/* Returns the previous converter; NULL installs one that converts nothing (ImageIO skips rows this
 * way). */
typedef void (*ColorConvertFunction)(j_decompress_ptr, JSAMPIMAGE, JDIMENSION, JSAMPARRAY, int);

static void nullConvert(j_decompress_ptr cinfo, JSAMPIMAGE input, JDIMENSION row, JSAMPARRAY output, int rows)
{
}

EXPORT ColorConvertFunction _cg_switch_color_deconverter(j_decompress_ptr cinfo, ColorConvertFunction fn)
{
    ColorConvertFunction previous = cinfo->cconvert->color_convert;
    cinfo->cconvert->color_convert = fn ? fn : nullConvert;
    return previous;
}

/* ---- compression -------------------------------------------------------------------------------- */

EXPORT void _cg_jpeg_set_defaults(j_compress_ptr cinfo)
{
    J_COLOR_SPACE apple = cinfo->in_color_space;
    cinfo->in_color_space = inputSpace(apple);
    jpeg_set_defaults(cinfo);
    cinfo->in_color_space = apple;
}

EXPORT void _cg_jpeg_default_colorspace(j_compress_ptr cinfo)
{
    J_COLOR_SPACE apple = cinfo->in_color_space;
    cinfo->in_color_space = inputSpace(apple);
    jpeg_default_colorspace(cinfo);
    cinfo->in_color_space = apple;
}

EXPORT void _cg_jpeg_start_compress(j_compress_ptr cinfo, boolean writeAllTables)
{
    cinfo->in_color_space = inputSpace(cinfo->in_color_space);
    jpeg_start_compress(cinfo, writeAllTables);
}

/* ---- data --------------------------------------------------------------------------------------- */

/* Apple's zigzag-to-natural table: bytes, with 16 extra entries of 63 for corrupt data. */
EXPORT const unsigned char _cg_jpeg_natural_order[80] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63,
};

/* The library's message table (the one jpeg_std_error installs), NULL-terminated. */
#define JMESSAGE(code, string) string,
EXPORT const char *const _cg_jpeg_std_message_table[] = {
#include <jerror.h>
    NULL
};
