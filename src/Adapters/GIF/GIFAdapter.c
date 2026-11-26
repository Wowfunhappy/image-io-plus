/*
 * libGIF.dylib: the __cg_ giflib ABI ImageIO links (giflib 5.0.4's, see docs/abi/libGIF.md), on
 * giflib 6.1.3. The public structs are byte-identical between the two; the adapter supplies the
 * 5.0 prototypes of the close and spew functions and 5.0's encoder error numbers (1-10, which 6.x
 * renumbered 201-210), in both the *Error out-parameters and GifFileType.Error.
 */
#include <gif_lib.h>

#include <stdbool.h>

#define EXPORT __attribute__((visibility("default")))

/* giflib 6 builds quantize.c into the library but declares it only in its utilities' getarg.h. */
int GifQuantizeBuffer(unsigned int width, unsigned int height, int *colorMapSize, const GifByteType *red,
                      const GifByteType *green, const GifByteType *blue, GifByteType *output,
                      GifColorType *outputColorMap);

static int encoderError(int error)
{
    return error >= 201 && error <= 210 ? error - 200 : error;
}

static GifFileType *encoderHandle(GifFileType *gif, int *error)
{
    if (error)
        *error = encoderError(*error);
    if (gif)
        gif->Error = encoderError(gif->Error);
    return gif;
}

static int encoderResult(GifFileType *gif, int result)
{
    if (gif)
        gif->Error = encoderError(gif->Error);
    return result;
}

/* ---- decoder ---------------------------------------------------------------------------------- */

EXPORT GifFileType *_cg_DGifOpen(void *userData, InputFunc readFunc, int *error)
{
    return DGifOpen(userData, readFunc, error);
}

EXPORT GifFileType *_cg_DGifOpenFileName(const char *name, int *error)
{
    return DGifOpenFileName(name, error);
}

EXPORT GifFileType *_cg_DGifOpenFileHandle(int fd, int *error)
{
    return DGifOpenFileHandle(fd, error);
}

EXPORT int _cg_DGifCloseFile(GifFileType *gif)
{
    int error = 0;
    return DGifCloseFile(gif, &error);
}

EXPORT int _cg_DGifSlurp(GifFileType *gif) { return DGifSlurp(gif); }
EXPORT int _cg_DGifGetScreenDesc(GifFileType *gif) { return DGifGetScreenDesc(gif); }
EXPORT int _cg_DGifGetRecordType(GifFileType *gif, GifRecordType *type) { return DGifGetRecordType(gif, type); }
EXPORT int _cg_DGifGetImageDesc(GifFileType *gif) { return DGifGetImageDesc(gif); }
EXPORT int _cg_DGifGetLine(GifFileType *gif, GifPixelType *line, int length) { return DGifGetLine(gif, line, length); }
EXPORT int _cg_DGifGetPixel(GifFileType *gif, GifPixelType pixel) { return DGifGetPixel(gif, pixel); }
EXPORT int _cg_DGifGetCode(GifFileType *gif, int *codeSize, GifByteType **block) { return DGifGetCode(gif, codeSize, block); }
EXPORT int _cg_DGifGetCodeNext(GifFileType *gif, GifByteType **block) { return DGifGetCodeNext(gif, block); }
EXPORT int _cg_DGifGetLZCodes(GifFileType *gif, int *code) { return DGifGetLZCodes(gif, code); }
EXPORT int _cg_DGifGetExtension(GifFileType *gif, int *code, GifByteType **extension) { return DGifGetExtension(gif, code, extension); }
EXPORT int _cg_DGifGetExtensionNext(GifFileType *gif, GifByteType **extension) { return DGifGetExtensionNext(gif, extension); }

/* ---- encoder ---------------------------------------------------------------------------------- */

EXPORT GifFileType *_cg_EGifOpen(void *userData, OutputFunc writeFunc, int *error)
{
    return encoderHandle(EGifOpen(userData, writeFunc, error), error);
}

EXPORT GifFileType *_cg_EGifOpenFileName(const char *name, bool testExistence, int *error)
{
    return encoderHandle(EGifOpenFileName(name, testExistence, error), error);
}

EXPORT GifFileType *_cg_EGifOpenFileHandle(int fd, int *error)
{
    return encoderHandle(EGifOpenFileHandle(fd, error), error);
}

EXPORT int _cg_EGifCloseFile(GifFileType *gif)
{
    int error = 0;
    return EGifCloseFile(gif, &error);
}

EXPORT int _cg_EGifSpew(GifFileType *gif)
{
    int error = 0;
    return EGifSpew(gif, &error);
}

EXPORT int _cg_EGifPutScreenDesc(GifFileType *gif, int width, int height, int colorResolution, int backgroundColor,
                                 const ColorMapObject *colorMap)
{
    return encoderResult(gif, EGifPutScreenDesc(gif, width, height, colorResolution, backgroundColor, colorMap));
}

EXPORT int _cg_EGifPutImageDesc(GifFileType *gif, int left, int top, int width, int height, bool interlace,
                                const ColorMapObject *colorMap)
{
    return encoderResult(gif, EGifPutImageDesc(gif, left, top, width, height, interlace, colorMap));
}

EXPORT int _cg_EGifPutLine(GifFileType *gif, GifPixelType *line, int length)
{
    return encoderResult(gif, EGifPutLine(gif, line, length));
}

EXPORT int _cg_EGifPutPixel(GifFileType *gif, GifPixelType pixel)
{
    return encoderResult(gif, EGifPutPixel(gif, pixel));
}

EXPORT int _cg_EGifPutComment(GifFileType *gif, const char *comment)
{
    return encoderResult(gif, EGifPutComment(gif, comment));
}

EXPORT int _cg_EGifPutExtensionLeader(GifFileType *gif, int code)
{
    return encoderResult(gif, EGifPutExtensionLeader(gif, code));
}

EXPORT int _cg_EGifPutExtensionBlock(GifFileType *gif, int length, const void *extension)
{
    return encoderResult(gif, EGifPutExtensionBlock(gif, length, extension));
}

EXPORT int _cg_EGifPutExtensionTrailer(GifFileType *gif)
{
    return encoderResult(gif, EGifPutExtensionTrailer(gif));
}

EXPORT int _cg_EGifPutExtension(GifFileType *gif, int code, int length, const void *extension)
{
    return encoderResult(gif, EGifPutExtension(gif, code, length, extension));
}

EXPORT int _cg_EGifPutCode(GifFileType *gif, int codeSize, const GifByteType *block)
{
    return encoderResult(gif, EGifPutCode(gif, codeSize, block));
}

EXPORT int _cg_EGifPutCodeNext(GifFileType *gif, const GifByteType *block)
{
    return encoderResult(gif, EGifPutCodeNext(gif, block));
}

/* ---- shared ----------------------------------------------------------------------------------- */

EXPORT ColorMapObject *_cg_GifMakeMapObject(int colorCount, const GifColorType *colorMap)
{
    return GifMakeMapObject(colorCount, colorMap);
}

EXPORT void _cg_GifFreeMapObject(ColorMapObject *object)
{
    GifFreeMapObject(object);
}

EXPORT int _cg_GifQuantizeBuffer(unsigned int width, unsigned int height, int *colorMapSize, GifByteType *red,
                                 GifByteType *green, GifByteType *blue, GifByteType *output, GifColorType *outputColorMap)
{
    return GifQuantizeBuffer(width, height, colorMapSize, red, green, blue, output, outputColorMap);
}

/* Errors are per handle (GifFileType.Error); there is no global error state. */
EXPORT int _cg_GifLastError(void)
{
    return 0;
}
