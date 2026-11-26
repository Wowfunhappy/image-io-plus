/*
 * libPng.dylib: the __cg_png ABI of Apple's libpng 1.5.12 (docs/abi/libPng.md), on libpng 1.6
 * with deps/patches/libpng (Apple's apple_flags word and accessors).
 *
 * Differences from plain forwarding:
 *  - the create functions accept the "1.5.12" version string ImageIO passes;
 *  - the write function's flush callback is never called (ImageIO's releases the write session);
 *  - png_set_iCCP drops profiles libpng 1.6 would reject with a fatal error on write;
 *  - png_get_flags/png_set_flags translate between the 1.5.12 and 1.6 private flag bits.
 * libpng 1.6's default limits (1,000,000 pixels per side, 8 MB ancillary chunks, 1000 cached
 * chunks) stay in force.
 */
#include <png.h>
#include <zlib.h>

#define EXPORT __attribute__((visibility("default")))

/* deps/patches/libpng */
png_uint_32 png_get_appleflags(png_const_structrp);
void png_set_appleflags(png_structrp, png_uint_32);
z_streamp png_get_zstream(png_structrp);
png_uint_32 png_get_private_flags(png_const_structrp);
void png_set_private_flags(png_structrp, png_uint_32);

/* ---- creation and destruction ----------------------------------------------------------------- */

EXPORT png_structp _cg_png_create_read_struct(png_const_charp userVersion, png_voidp errorPtr,
                                              png_error_ptr errorFn, png_error_ptr warnFn)
{
    return png_create_read_struct(PNG_LIBPNG_VER_STRING, errorPtr, errorFn, warnFn);
}

EXPORT png_structp _cg_png_create_write_struct(png_const_charp userVersion, png_voidp errorPtr,
                                               png_error_ptr errorFn, png_error_ptr warnFn)
{
    return png_create_write_struct(PNG_LIBPNG_VER_STRING, errorPtr, errorFn, warnFn);
}

EXPORT png_infop _cg_png_create_info_struct(png_const_structrp png) { return png_create_info_struct(png); }
EXPORT void _cg_png_destroy_info_struct(png_const_structrp png, png_infopp info) { png_destroy_info_struct(png, info); }
EXPORT void _cg_png_destroy_read_struct(png_structpp png, png_infopp info, png_infopp end) { png_destroy_read_struct(png, info, end); }
EXPORT void _cg_png_destroy_write_struct(png_structpp png, png_infopp info) { png_destroy_write_struct(png, info); }

EXPORT jmp_buf *_cg_png_set_longjmp_fn(png_structrp png, png_longjmp_ptr fn, size_t size)
{
    return png_set_longjmp_fn(png, fn, size);
}

EXPORT void _cg_png_error(png_const_structrp png, png_const_charp message) { png_error(png, message); }

/* ---- I/O ---------------------------------------------------------------------------------------- */

static void noFlush(png_structp png)
{
}

EXPORT void _cg_png_set_read_fn(png_structrp png, png_voidp io, png_rw_ptr readFn) { png_set_read_fn(png, io, readFn); }

EXPORT void _cg_png_set_write_fn(png_structrp png, png_voidp io, png_rw_ptr writeFn, png_flush_ptr flushFn)
{
    png_set_write_fn(png, io, writeFn, noFlush);
}

EXPORT png_voidp _cg_png_get_io_ptr(png_const_structrp png) { return png_get_io_ptr(png); }

/* ---- reading ------------------------------------------------------------------------------------ */

EXPORT void _cg_png_read_info(png_structrp png, png_inforp info) { png_read_info(png, info); }
EXPORT void _cg_png_read_update_info(png_structrp png, png_inforp info) { png_read_update_info(png, info); }
EXPORT void _cg_png_read_row(png_structrp png, png_bytep row, png_bytep display) { png_read_row(png, row, display); }
EXPORT void _cg_png_read_end(png_structrp png, png_inforp info) { png_read_end(png, info); }

EXPORT void _cg_png_set_read_user_chunk_fn(png_structrp png, png_voidp ptr, png_user_chunk_ptr fn)
{
    png_set_read_user_chunk_fn(png, ptr, fn);
}

EXPORT png_voidp _cg_png_get_user_chunk_ptr(png_const_structrp png) { return png_get_user_chunk_ptr(png); }

EXPORT void _cg_png_set_read_user_transform_fn(png_structrp png, png_user_transform_ptr fn)
{
    png_set_read_user_transform_fn(png, fn);
}

EXPORT void _cg_png_set_keep_unknown_chunks(png_structrp png, int keep, png_const_bytep chunks, int count)
{
    png_set_keep_unknown_chunks(png, keep, chunks, count);
}

EXPORT void _cg_png_set_crc_action(png_structrp png, int critical, int ancillary) { png_set_crc_action(png, critical, ancillary); }

/* ---- transformations ---------------------------------------------------------------------------- */

EXPORT void _cg_png_set_bgr(png_structrp png) { png_set_bgr(png); }
EXPORT void _cg_png_set_expand_gray_1_2_4_to_8(png_structrp png) { png_set_expand_gray_1_2_4_to_8(png); }
EXPORT void _cg_png_set_filler(png_structrp png, png_uint_32 filler, int flags) { png_set_filler(png, filler, flags); }
EXPORT void _cg_png_set_palette_to_rgb(png_structrp png) { png_set_palette_to_rgb(png); }
EXPORT void _cg_png_set_tRNS_to_alpha(png_structrp png) { png_set_tRNS_to_alpha(png); }
EXPORT int _cg_png_set_interlace_handling(png_structrp png) { return png_set_interlace_handling(png); }
EXPORT void _cg_png_set_filter(png_structrp png, int method, int filters) { png_set_filter(png, method, filters); }

/* ---- getters ------------------------------------------------------------------------------------ */

EXPORT png_uint_32 _cg_png_get_valid(png_const_structrp png, png_const_inforp info, png_uint_32 flag) { return png_get_valid(png, info, flag); }
EXPORT png_byte _cg_png_get_bit_depth(png_const_structrp png, png_const_inforp info) { return png_get_bit_depth(png, info); }
EXPORT png_byte _cg_png_get_channels(png_const_structrp png, png_const_inforp info) { return png_get_channels(png, info); }
EXPORT png_byte _cg_png_get_color_type(png_const_structrp png, png_const_inforp info) { return png_get_color_type(png, info); }
EXPORT png_byte _cg_png_get_interlace_type(png_const_structrp png, png_const_inforp info) { return png_get_interlace_type(png, info); }
EXPORT png_uint_32 _cg_png_get_image_width(png_const_structrp png, png_const_inforp info) { return png_get_image_width(png, info); }
EXPORT png_uint_32 _cg_png_get_image_height(png_const_structrp png, png_const_inforp info) { return png_get_image_height(png, info); }
EXPORT size_t _cg_png_get_rowbytes(png_const_structrp png, png_const_inforp info) { return png_get_rowbytes(png, info); }
EXPORT png_uint_32 _cg_png_get_x_pixels_per_meter(png_const_structrp png, png_const_inforp info) { return png_get_x_pixels_per_meter(png, info); }
EXPORT png_uint_32 _cg_png_get_y_pixels_per_meter(png_const_structrp png, png_const_inforp info) { return png_get_y_pixels_per_meter(png, info); }

EXPORT png_uint_32 _cg_png_get_PLTE(png_const_structrp png, png_inforp info, png_colorp *palette, int *count)
{
    return png_get_PLTE(png, info, palette, count);
}

EXPORT png_uint_32 _cg_png_get_cHRM(png_const_structrp png, png_const_inforp info, double *wx, double *wy, double *rx,
                                    double *ry, double *gx, double *gy, double *bx, double *by)
{
    return png_get_cHRM(png, info, wx, wy, rx, ry, gx, gy, bx, by);
}

EXPORT png_uint_32 _cg_png_get_gAMA(png_const_structrp png, png_const_inforp info, double *gamma)
{
    return png_get_gAMA(png, info, gamma);
}

EXPORT png_uint_32 _cg_png_get_iCCP(png_const_structrp png, png_inforp info, png_charpp name, int *compression,
                                    png_bytepp profile, png_uint_32 *length)
{
    return png_get_iCCP(png, info, name, compression, profile, length);
}

EXPORT png_uint_32 _cg_png_get_sRGB(png_const_structrp png, png_const_inforp info, int *intent)
{
    return png_get_sRGB(png, info, intent);
}

EXPORT int _cg_png_get_text(png_const_structrp png, png_inforp info, png_textp *text, int *count)
{
    return png_get_text(png, info, text, count);
}

/* ---- setters ------------------------------------------------------------------------------------ */

EXPORT void _cg_png_set_IHDR(png_const_structrp png, png_inforp info, png_uint_32 width, png_uint_32 height, int depth,
                             int colorType, int interlace, int compression, int filter)
{
    png_set_IHDR(png, info, width, height, depth, colorType, interlace, compression, filter);
}

EXPORT void _cg_png_set_PLTE(png_structrp png, png_inforp info, png_const_colorp palette, int count)
{
    png_set_PLTE(png, info, palette, count);
}

EXPORT void _cg_png_set_cHRM(png_const_structrp png, png_inforp info, double wx, double wy, double rx, double ry,
                             double gx, double gy, double bx, double by)
{
    png_set_cHRM(png, info, wx, wy, rx, ry, gx, gy, bx, by);
}

EXPORT void _cg_png_set_gAMA(png_const_structrp png, png_inforp info, double gamma) { png_set_gAMA(png, info, gamma); }

EXPORT void _cg_png_set_pHYs(png_const_structrp png, png_inforp info, png_uint_32 x, png_uint_32 y, int unit)
{
    png_set_pHYs(png, info, x, y, unit);
}

EXPORT void _cg_png_set_text(png_const_structrp png, png_inforp info, png_const_textp text, int count)
{
    png_set_text(png, info, text, count);
}

/* libpng 1.6 fails the whole write on a profile it considers malformed; 1.5.12 skipped the chunk. */
EXPORT void _cg_png_set_iCCP(png_const_structrp png, png_inforp info, png_const_charp name, int compression,
                             png_const_bytep profile, png_uint_32 length)
{
    if (!profile || length < 132)
        return;
    png_uint_32 declared = (png_uint_32)profile[0] << 24 | (png_uint_32)profile[1] << 16 |
                           (png_uint_32)profile[2] << 8 | profile[3];
    if (declared != length || (profile[8] >= 4 && (length & 3) != 0))
        return;
    png_set_iCCP(png, info, name, compression, profile, length);
}

/* ---- writing ------------------------------------------------------------------------------------ */

EXPORT void _cg_png_write_info(png_structrp png, png_const_inforp info) { png_write_info(png, info); }
EXPORT void _cg_png_write_row(png_structrp png, png_const_bytep row) { png_write_row(png, row); }
EXPORT void _cg_png_write_end(png_structrp png, png_inforp info) { png_write_end(png, info); }

/* ---- Apple additions ---------------------------------------------------------------------------- */

EXPORT png_uint_32 _cg_png_get_appleflags(png_structp png) { return png_get_appleflags(png); }
EXPORT void _cg_png_set_appleflags(png_structp png, png_uint_32 flags) { png_set_appleflags(png, flags); }
EXPORT z_streamp _cg_png_get_zstream(png_structp png) { return png_get_zstream(png); }

/* The private flag bits libpng 1.5.12 and 1.6 share, and the ones that moved. */
#define SHARED_FLAGS 0x000a6fc1U  /* ZLIB_CUSTOM_STRATEGY, ROW_INIT .. CRC_*, OPTIMIZE_ALPHA, DETECT_UNINITIALIZED, LIBRARY_MISMATCH, STRIP_ERROR_TEXT */
#define FLAG15_ZLIB_FINISHED 0x00000020U
#define FLAG16_ZSTREAM_ENDED 0x00000008U
#define FLAG15_BENIGN_ERRORS_WARN 0x00800000U
#define FLAG16_BENIGN_ERRORS_WARN 0x00100000U

EXPORT png_uint_32 _cg_png_get_flags(png_structp png)
{
    png_uint_32 f16 = png_get_private_flags(png), f15 = f16 & SHARED_FLAGS;
    if (f16 & FLAG16_ZSTREAM_ENDED)
        f15 |= FLAG15_ZLIB_FINISHED;
    if (f16 & FLAG16_BENIGN_ERRORS_WARN)
        f15 |= FLAG15_BENIGN_ERRORS_WARN;
    return f15;
}

EXPORT void _cg_png_set_flags(png_structp png, png_uint_32 f15)
{
    png_uint_32 f16 = png_get_private_flags(png);
    f16 = (f16 & ~(SHARED_FLAGS | FLAG16_ZSTREAM_ENDED | FLAG16_BENIGN_ERRORS_WARN)) | (f15 & SHARED_FLAGS);
    if (f15 & FLAG15_ZLIB_FINISHED)
        f16 |= FLAG16_ZSTREAM_ENDED;
    if (f15 & FLAG15_BENIGN_ERRORS_WARN)
        f16 |= FLAG16_BENIGN_ERRORS_WARN;
    png_set_private_flags(png, f16);
}
