/*
 * libTIFF.dylib: Apple's libtiff 4.0.4 ABI (docs/abi/libTIFF.md) on libtiff 4.7.
 *
 * ImageIO reads three fields straight out of the TIFF handle (td_imagelength, td_compression and
 * td_samplesperpixel at libtiff 4.0.4's offsets). The handle this library returns is therefore a
 * façade: a block holding the real libtiff handle, with those fields kept current at the 4.0.4
 * offsets whenever the directory can change. Every export unwraps it.
 *
 * JPEG-compressed YCbCr directories are read as RGB (JPEGCOLORMODE_RGB), which is what ImageIO
 * expects. Other differences from libtiff 4.0.4: TIFFSetDirectory takes 4.0's 16-bit directory number;
 * TIFFLZWFreeDecodeTable (Apple's, which only released the LZW decode table early) does nothing;
 * handles are opened with memory caps on single and cumulative allocations; Apple's private
 * PixarFilm codec (compression 32908) is not supported.
 */
#include <tiffio.h>

#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>

#define EXPORT __attribute__((visibility("default")))

#if __LP64__
#define OFFSET_IMAGELENGTH 0x5c
#define OFFSET_COMPRESSION 0x78
#define OFFSET_SAMPLESPERPIXEL 0x82
#define MAX_SINGLE_ALLOC ((tmsize_t)1 << 30)
#define MAX_TOTAL_ALLOC ((tmsize_t)2 << 30)
#else
#define OFFSET_IMAGELENGTH 0x3c
#define OFFSET_COMPRESSION 0x58
#define OFFSET_SAMPLESPERPIXEL 0x62
#define MAX_SINGLE_ALLOC ((tmsize_t)256 << 20)
#define MAX_TOTAL_ALLOC ((tmsize_t)512 << 20)
#endif

typedef struct Facade {
    TIFF *tiff;                           /* offset 0, which ImageIO never reads */
    unsigned char fields[0xa0 - sizeof(TIFF *)];
} Facade;
_Static_assert(OFFSET_IMAGELENGTH >= sizeof(TIFF *) && OFFSET_SAMPLESPERPIXEL + 2 <= sizeof(Facade), "façade layout");

#define REAL(handle) (((Facade *)(handle))->tiff)

/* JPEG-compressed YCbCr data reaches ImageIO as RGB, as from the library this replaces. */
static void jpegColorMode(TIFF *tiff)
{
    uint16_t compression = 0, photometric = 0;
    if (TIFFGetMode(tiff) == O_RDONLY && TIFFGetField(tiff, TIFFTAG_COMPRESSION, &compression) &&
        compression == COMPRESSION_JPEG && TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &photometric) &&
        photometric == PHOTOMETRIC_YCBCR)
        TIFFSetField(tiff, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);
}

static void refresh(TIFF *handle)
{
    Facade *f = (Facade *)handle;
    unsigned char *base = (unsigned char *)f;
    uint32_t length = 0;
    uint16_t compression = COMPRESSION_NONE, samples = 1;
    TIFFGetField(f->tiff, TIFFTAG_IMAGELENGTH, &length);
    TIFFGetField(f->tiff, TIFFTAG_COMPRESSION, &compression);
    TIFFGetFieldDefaulted(f->tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
    *(uint32_t *)(base + OFFSET_IMAGELENGTH) = length;
    *(uint16_t *)(base + OFFSET_COMPRESSION) = compression;
    *(uint16_t *)(base + OFFSET_SAMPLESPERPIXEL) = samples;
}

EXPORT TIFF *_cg_TIFFClientOpen(const char *name, const char *mode, thandle_t clientdata,
                                TIFFReadWriteProc readProc, TIFFReadWriteProc writeProc, TIFFSeekProc seekProc,
                                TIFFCloseProc closeProc, TIFFSizeProc sizeProc, TIFFMapFileProc mapProc,
                                TIFFUnmapFileProc unmapProc)
{
    Facade *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    TIFFOpenOptions *options = TIFFOpenOptionsAlloc();
    if (options) {
        TIFFOpenOptionsSetMaxSingleMemAlloc(options, MAX_SINGLE_ALLOC);
        TIFFOpenOptionsSetMaxCumulatedMemAlloc(options, MAX_TOTAL_ALLOC);
    }
    f->tiff = TIFFClientOpenExt(name, mode, clientdata, readProc, writeProc, seekProc, closeProc, sizeProc,
                                mapProc, unmapProc, options);
    if (options)
        TIFFOpenOptionsFree(options);
    if (!f->tiff) {
        free(f);
        return NULL;
    }
    jpegColorMode(f->tiff);
    refresh((TIFF *)f);
    return (TIFF *)f;
}

EXPORT void _cg_TIFFClose(TIFF *handle)
{
    if (!handle)
        return;
    TIFFClose(REAL(handle));
    free(handle);
}

EXPORT int _cg_TIFFSetDirectory(TIFF *handle, uint16_t directory)
{
    int ok = TIFFSetDirectory(REAL(handle), directory);
    jpegColorMode(REAL(handle));
    refresh(handle);
    return ok;
}

EXPORT void _cg_TIFFFreeDirectory(TIFF *handle)
{
    TIFFFreeDirectory(REAL(handle));
    refresh(handle);
}

EXPORT int _cg_TIFFWriteDirectory(TIFF *handle)
{
    int ok = TIFFWriteDirectory(REAL(handle));
    refresh(handle);
    return ok;
}

EXPORT int _cg_TIFFGetField(TIFF *handle, uint32_t tag, ...)
{
    va_list ap;
    va_start(ap, tag);
    int ok = TIFFVGetField(REAL(handle), tag, ap);
    va_end(ap);
    return ok;
}

EXPORT int _cg_TIFFGetFieldDefaulted(TIFF *handle, uint32_t tag, ...)
{
    va_list ap;
    va_start(ap, tag);
    int ok = TIFFVGetFieldDefaulted(REAL(handle), tag, ap);
    va_end(ap);
    return ok;
}

EXPORT int _cg_TIFFSetField(TIFF *handle, uint32_t tag, ...)
{
    va_list ap;
    va_start(ap, tag);
    int ok;
    if (tag == TIFFTAG_ROWSPERSTRIP) {
        /* libtiff 4.0.4 recorded at most ImageLength rows per strip. */
        uint32_t rows = va_arg(ap, uint32_t), length = 0;
        if (TIFFGetField(REAL(handle), TIFFTAG_IMAGELENGTH, &length) && length && rows > length)
            rows = length;
        ok = TIFFSetField(REAL(handle), tag, rows);
    } else {
        ok = TIFFVSetField(REAL(handle), tag, ap);
    }
    va_end(ap);
    refresh(handle);
    return ok;
}

EXPORT uint64_t _cg_TIFFCurrentDirOffset(TIFF *handle) { return TIFFCurrentDirOffset(REAL(handle)); }
EXPORT int _cg_TIFFIsByteSwapped(TIFF *handle) { return TIFFIsByteSwapped(REAL(handle)); }
EXPORT int _cg_TIFFIsTiled(TIFF *handle) { return TIFFIsTiled(REAL(handle)); }
EXPORT uint32_t _cg_TIFFNumberOfStrips(TIFF *handle) { return TIFFNumberOfStrips(REAL(handle)); }
EXPORT uint32_t _cg_TIFFNumberOfTiles(TIFF *handle) { return TIFFNumberOfTiles(REAL(handle)); }
EXPORT tmsize_t _cg_TIFFScanlineSize(TIFF *handle) { return TIFFScanlineSize(REAL(handle)); }
EXPORT tmsize_t _cg_TIFFTileRowSize(TIFF *handle) { return TIFFTileRowSize(REAL(handle)); }
EXPORT tmsize_t _cg_TIFFTileSize(TIFF *handle) { return TIFFTileSize(REAL(handle)); }

EXPORT tmsize_t _cg_TIFFReadEncodedStrip(TIFF *handle, uint32_t strip, void *buffer, tmsize_t size)
{
    return TIFFReadEncodedStrip(REAL(handle), strip, buffer, size);
}

EXPORT tmsize_t _cg_TIFFReadTile(TIFF *handle, void *buffer, uint32_t x, uint32_t y, uint32_t z, uint16_t sample)
{
    return TIFFReadTile(REAL(handle), buffer, x, y, z, sample);
}

EXPORT int _cg_TIFFReadScanline(TIFF *handle, void *buffer, uint32_t row, uint16_t sample)
{
    return TIFFReadScanline(REAL(handle), buffer, row, sample);
}

EXPORT int _cg_TIFFWriteScanline(TIFF *handle, void *buffer, uint32_t row, uint16_t sample)
{
    return TIFFWriteScanline(REAL(handle), buffer, row, sample);
}

EXPORT int _cg_TIFFReadRGBAImage(TIFF *handle, uint32_t width, uint32_t height, uint32_t *raster, int stop)
{
    return TIFFReadRGBAImage(REAL(handle), width, height, raster, stop);
}

EXPORT int _cg_TIFFReadRGBAImageOriented(TIFF *handle, uint32_t width, uint32_t height, uint32_t *raster,
                                         int orientation, int stop)
{
    return TIFFReadRGBAImageOriented(REAL(handle), width, height, raster, orientation, stop);
}

EXPORT int _cg_TIFFReadRGBAStrip(TIFF *handle, uint32_t row, uint32_t *raster)
{
    return TIFFReadRGBAStrip(REAL(handle), row, raster);
}

/* Apple's: released the LZW decode table between strips. libtiff frees it on close. */
EXPORT void _cg_TIFFLZWFreeDecodeTable(TIFF *handle)
{
}

EXPORT const TIFFCodec *_cg_TIFFFindCODEC(uint16_t scheme) { return TIFFFindCODEC(scheme); }
EXPORT int _cg_TIFFIsCODECConfigured(uint16_t scheme) { return TIFFIsCODECConfigured(scheme); }
EXPORT TIFFErrorHandler _cg_TIFFSetErrorHandler(TIFFErrorHandler handler) { return TIFFSetErrorHandler(handler); }
EXPORT TIFFErrorHandler _cg_TIFFSetWarningHandler(TIFFErrorHandler handler) { return TIFFSetWarningHandler(handler); }
EXPORT TIFFErrorHandlerExt _cg_TIFFSetErrorHandlerExt(TIFFErrorHandlerExt handler) { return TIFFSetErrorHandlerExt(handler); }
