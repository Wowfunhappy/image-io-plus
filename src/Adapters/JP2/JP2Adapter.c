/*
 * libJP2.dylib: Apple's JPEG 2000 wrapper ABI (docs/abi/libJP2.md), on OpenJPEG.
 *
 * Decoding. SetupDecompressor reads the stream through the caller's callbacks (bounded by the
 * input limit), parses the JP2 header boxes itself, and describes the image as Apple's Kakadu
 * wrapper did: colour space (the last ICC colr wins), colour and output channel counts, alpha from
 * cdef, palettes of at most 256 entries with 8-bit LUTs delivered as indices, and a dyadic
 * reduction chosen from maxDimension/subsample. The first block decodes the whole reduced image
 * with OpenJPEG into a cache of packed 8-bit pixels; blocks are copied from it. Enumerated YCC,
 * CMY and CIELab spaces are converted to RGB; ICC and CMYK data pass through.
 *
 * Encoding. One tile, one quality layer, five decomposition levels, 64x64 code-blocks, LRCP, 5/3
 * when lossless and 9/7 under Apple's byte budget otherwise; the JP2 boxes (ihdr, colr, cdef,
 * res) are written here around OpenJPEG's codestream.
 *
 * Nothing here throws or aborts: bad arguments return -1.
 *
 * Deliberate differences from Apple's library: enumerated YCbCr(1-3), PhotoYCC, YPbPr, esYCC,
 * CIELab and ROMM data are converted with the standard formulas rather than Kakadu 5.2's (sRGB,
 * sYCC, sLUM, ICC, CMYK, CMY, esRGB and bilevel match); a codestream cut short decodes as far as
 * it goes instead of failing (unless incremental loading asked for an abort); the encoder's
 * resolution box records dots per inch converted to pixels per metre, where Apple's wrote the dpi
 * numbers unconverted (and the horizontal value as x*x/y); invalid block coordinates return -1
 * where Apple's asserted.
 */
#include <openjpeg.h>

#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

#define EXPORT __attribute__((visibility("default")))

#if __LP64__
#define JP2_MAX_INPUT ((size_t)1 << 30)
#define JP2_MAX_OUTPUT ((size_t)2 << 30)
#else
#define JP2_MAX_INPUT ((size_t)256 << 20)
#define JP2_MAX_OUTPUT ((size_t)512 << 20)
#endif

typedef size_t (*JP2ReadProc)(CFTypeRef ctx, void *buf, size_t count);
typedef long (*JP2SeekProc)(CFTypeRef ctx, long offset);
typedef size_t (*JP2WriteProc)(CFTypeRef ctx, const void *buf, size_t count);

/* The caller's state block (0xB8 bytes on x86_64, 0x64 on i386). */
typedef struct JP2Info {
    CFTypeRef ctx;
    long baseOffset;
    JP2ReadProc read;
    JP2SeekProc seek;
    JP2WriteProc write;
    void *storage;
    size_t width, height;
    int32_t colorSpace;
    size_t numColors;
    CFDataRef icc;
    int32_t iccLength;
    int32_t alphaInfo;
    size_t bitsPerComponent, numComponents, bitsPerPixel, bytesPerRow;
    CFMutableDataRef outData;
    void *outBuffer;
    size_t maxDimension, subsample;
    bool premultiplied, preferRGB32, abortOnReadError;
    int32_t readStatus;
    long reserved;
    bool palette;
} JP2Info;
#if __LP64__
_Static_assert(sizeof(JP2Info) == 0xb8 && offsetof(JP2Info, palette) == 0xb0, "JP2Info ABI");
#else
_Static_assert(sizeof(JP2Info) == 0x64 && offsetof(JP2Info, palette) == 0x60, "JP2Info ABI");
#endif

typedef struct JP2CompressionSettings {
    uint16_t lossy, reserved0, quality1024, reserved4;
    uint32_t maxBytes;
} JP2CompressionSettings;
_Static_assert(sizeof(JP2CompressionSettings) == 12, "JP2CompressionSettings ABI");

enum { CS_YCBCR1 = 1, CS_YCBCR2 = 3, CS_YCBCR3 = 4, CS_PHOTOYCC = 9, CS_CMY = 11, CS_CMYK = 12, CS_YCCK = 13,
       CS_CIELAB = 14, CS_SRGB = 16, CS_SLUM = 17, CS_SYCC = 18, CS_CIEJAB = 19, CS_ESRGB = 20, CS_ROMM = 21,
       CS_YPBPR60 = 22, CS_YPBPR50 = 23, CS_ESYCC = 24, CS_ICCLUM = 100, CS_ICCRGB = 101, CS_ICCANY = 102 };

enum { ALPHA_NONE = 0, ALPHA_PREMULTIPLIED_LAST = 1, ALPHA_LAST = 3, ALPHA_NONE_SKIP_LAST = 5 };

/* ---- the JP2 header ---------------------------------------------------------------------------- */

typedef struct Header {
    bool jp2;
    int enumCS;                 /* -1 when the last usable colr is ICC */
    const uint8_t *icc;         /* within the stream data */
    uint32_t iccLength;
    bool colr;
    int paletteEntries, paletteColumns;
    uint8_t paletteDepth[256];
    const uint8_t *paletteData; /* entries x columns, bytes per value from depth */
    size_t paletteLength;       /* validated bytes at paletteData */
    bool alpha, premultiplied;
    bool labCustom;             /* CIELab colr with explicit parameters */
    uint32_t lab[7];            /* rl, ol, ra, oa, rb, ob, il */
    unsigned labPrecision;      /* bits of the parameters' offsets (the first component's precision) */
    int channelCount;           /* cdef entries kept (up to 8) */
    struct { uint16_t component, type, association; } channels[8];
} Header;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* The next box in [p, end): returns its payload and type; NULL when malformed or at the end. */
static const uint8_t *nextBox(const uint8_t **p, const uint8_t *end, uint32_t *type, size_t *length)
{
    if (end - *p < 8)
        return NULL;
    uint64_t size = be32(*p);
    *type = be32(*p + 4);
    size_t header = 8;
    if (size == 1) {
        if (end - *p < 16)
            return NULL;
        size = (uint64_t)be32(*p + 8) << 32 | be32(*p + 12);
        header = 16;
    } else if (size == 0) {
        size = (uint64_t)(end - *p);
    }
    if (size < header || size > (uint64_t)(end - *p))
        return NULL;
    const uint8_t *payload = *p + header;
    *length = (size_t)size - header;
    *p += size;
    return payload;
}

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

static void parseJP2Header(const uint8_t *box, size_t length, Header *h)
{
    const uint8_t *p = box, *end = box + length;
    uint32_t type;
    size_t size;
    const uint8_t *payload;
    while ((payload = nextBox(&p, end, &type, &size))) {
        if (type == FOURCC('c', 'o', 'l', 'r') && size >= 3) {
            uint8_t method = payload[0];
            /* Kakadu takes the first colr, and any later ICC one. */
            if (method == 1 && size >= 7 && !h->colr) {
                h->enumCS = (int)be32(payload + 3);
                h->colr = true;
                if (h->enumCS == CS_CIELAB && size >= 7 + 28) {
                    for (int i = 0; i < 7; i++)
                        h->lab[i] = be32(payload + 7 + 4 * i);
                    h->labCustom = h->lab[0] && h->lab[2] && h->lab[4];
                }
            } else if ((method == 2 || method == 3) && size > 3) {
                h->enumCS = -1;
                h->icc = payload + 3;
                h->iccLength = (uint32_t)(size - 3);
                h->colr = true;
            }
        } else if (type == FOURCC('p', 'c', 'l', 'r') && size >= 3) {
            int entries = be16(payload), columns = payload[2];
            if (entries < 1 || entries > 1024 || columns < 1 || (size_t)columns + 3 > size)
                continue;
            /* The whole box is validated before any of it replaces an earlier pclr: depths left
             * from a rejected box would no longer describe paletteData. Depths are at most 38
             * bits (ISO/IEC 15444-1 I.5.3.4). */
            size_t perEntry = 0;
            bool valid = true;
            for (int c = 0; c < columns && valid; c++) {
                int bits = (payload[3 + c] & 0x7f) + 1;
                valid = bits <= 38;
                perEntry += (size_t)(bits + 7) / 8;
            }
            if (!valid || 3 + (size_t)columns + perEntry * entries > size)
                continue;
            memcpy(h->paletteDepth, payload + 3, (size_t)columns);
            h->paletteEntries = entries;
            h->paletteColumns = columns;
            h->paletteData = payload + 3 + columns;
            h->paletteLength = perEntry * entries;
        } else if (type == FOURCC('c', 'd', 'e', 'f') && size >= 2) {
            int n = be16(payload);
            h->channelCount = 0;
            for (int i = 0; i < n && 2 + (size_t)(i + 1) * 6 <= size; i++) {
                const uint8_t *entry = payload + 2 + i * 6;
                int typ = be16(entry + 2);
                if (typ == 1)
                    h->alpha = true;
                else if (typ == 2)
                    h->alpha = h->premultiplied = true;
                if (h->channelCount < 8) {
                    h->channels[h->channelCount].component = be16(entry);
                    h->channels[h->channelCount].type = (uint16_t)typ;
                    h->channels[h->channelCount].association = be16(entry + 4);
                    h->channelCount++;
                }
            }
        }
    }
}

/* Parses the top-level boxes; returns the codestream (jp2c) or the data itself for a raw codestream. */
static bool parseStream(const uint8_t *data, size_t length, Header *h, const uint8_t **codestream, size_t *codestreamLength)
{
    memset(h, 0, sizeof *h);
    h->enumCS = -2;
    if (length >= 4 && data[0] == 0xff && data[1] == 0x4f && data[2] == 0xff && data[3] == 0x51) {
        *codestream = data;
        *codestreamLength = length;
        return true;
    }
    static const uint8_t signature[12] = { 0, 0, 0, 0x0c, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a };
    if (length < 12 || memcmp(data, signature, 12) != 0)
        return false;
    h->jp2 = true;
    const uint8_t *p = data, *end = data + length;
    uint32_t type;
    size_t size;
    const uint8_t *payload;
    *codestream = NULL;
    while ((payload = nextBox(&p, end, &type, &size))) {
        if (type == FOURCC('j', 'p', '2', 'h'))
            parseJP2Header(payload, size, h);
        else if (type == FOURCC('j', 'p', '2', 'c') && !*codestream) {
            *codestream = payload;
            *codestreamLength = size;
        }
    }
    return *codestream != NULL;
}

/* ---- storage ----------------------------------------------------------------------------------- */

typedef struct Storage {
    uint8_t *data;              /* the whole stream */
    size_t length;
    Header header;
    const uint8_t *codestream;
    size_t codestreamLength;
    unsigned reduce;
    bool paletteMode;
    int maxLayers;              /* 0 = all */
    uint8_t *pixels;            /* decoded reduced image, packed at bitsPerPixel; NULL until needed */
    int pixelsLayers;
    unsigned tileWidth, tileHeight, layers;
    size_t fullWidth, fullHeight;
    unsigned refDx, refDy;      /* sampling of the first component, which sets the image size */
    size_t outColours;          /* colour bytes per output pixel */
    bool decoded;               /* the layer count is reported once something has been decoded */
    bool truncated;             /* the codestream has no EOC marker */
    bool rawRGB;                /* raw codestream shown as RGB */
} Storage;

static void freePixels(Storage *s)
{
    free(s->pixels);
    s->pixels = NULL;
}

static bool readAll(JP2Info *info, Storage *s)
{
    free(s->data);
    s->data = NULL;
    s->length = 0;
    if (!info->read || !info->seek)
        return false;
    info->seek(info->ctx, info->baseOffset);
    size_t capacity = 1 << 16;
    uint8_t *data = malloc(capacity);
    if (!data)
        return false;
    for (;;) {
        if (s->length == capacity) {
            if (capacity >= JP2_MAX_INPUT) {
                free(data);
                return false;
            }
            uint8_t *grown = realloc(data, capacity * 2);
            if (!grown) {
                free(data);
                return false;
            }
            data = grown;
            capacity *= 2;
        }
        size_t want = capacity - s->length;
        size_t got = info->read(info->ctx, data + s->length, want);
        if (got > want)
            got = 0;
        s->length += got;
        if (got < want)
            break;
    }
    s->data = data;
    return true;
}

/* ---- OpenJPEG plumbing --------------------------------------------------------------------------- */

typedef struct Memory {
    const uint8_t *data;
    size_t length, position;
} Memory;

static OPJ_SIZE_T memoryRead(void *buffer, OPJ_SIZE_T count, void *user)
{
    Memory *m = user;
    if (m->position >= m->length)
        return (OPJ_SIZE_T)-1;
    size_t n = m->length - m->position < count ? m->length - m->position : count;
    memcpy(buffer, m->data + m->position, n);
    m->position += n;
    return n;
}

static OPJ_OFF_T memorySkip(OPJ_OFF_T count, void *user)
{
    Memory *m = user;
    if (count < 0 || (uint64_t)count > m->length - m->position)
        count = (OPJ_OFF_T)(m->length - m->position);
    m->position += (size_t)count;
    return count;
}

static OPJ_BOOL memorySeek(OPJ_OFF_T position, void *user)
{
    Memory *m = user;
    if (position < 0 || (uint64_t)position > m->length)
        return OPJ_FALSE;
    m->position = (size_t)position;
    return OPJ_TRUE;
}

static void quiet(const char *message, void *client)
{
}

static unsigned processorCount(void)
{
    int n = 1;
    size_t size = sizeof n;
    sysctlbyname("hw.activecpu", &n, &size, NULL, 0);
    return n > 1 ? (unsigned)n : 1;
}

/* Opens the codestream and reads its header. `memory` must outlive the codec. */
static opj_codec_t *openCodestream(Storage *s, Memory *memory, opj_stream_t **stream, opj_image_t **image,
                                   unsigned reduce, int layers)
{
    *memory = (Memory){ s->codestream, s->codestreamLength, 0 };
    *stream = opj_stream_create(1 << 16, OPJ_TRUE);
    opj_codec_t *codec = opj_create_decompress(OPJ_CODEC_J2K);
    *image = NULL;
    if (!*stream || !codec)
        goto fail;
    opj_stream_set_user_data(*stream, memory, NULL);
    opj_stream_set_user_data_length(*stream, memory->length);
    opj_stream_set_read_function(*stream, memoryRead);
    opj_stream_set_skip_function(*stream, memorySkip);
    opj_stream_set_seek_function(*stream, memorySeek);
    opj_set_error_handler(codec, quiet, NULL);
    opj_set_warning_handler(codec, quiet, NULL);
    opj_set_info_handler(codec, quiet, NULL);
    opj_dparameters_t parameters;
    opj_set_default_decoder_parameters(&parameters);
    parameters.cp_reduce = reduce;
    parameters.cp_layer = layers > 0 ? (OPJ_UINT32)layers : 0;
    /* OpenJPEG sees the bare codestream; the JP2 boxes are interpreted here. */
    if (!opj_setup_decoder(codec, &parameters) || !opj_decoder_set_strict_mode(codec, OPJ_FALSE))
        goto fail;
    opj_codec_set_threads(codec, (int)processorCount());
    if (!opj_read_header(*stream, codec, image))
        goto fail;
    return codec;
fail:
    if (*image)
        opj_image_destroy(*image);
    *image = NULL;
    if (codec)
        opj_destroy_codec(codec);
    if (*stream)
        opj_stream_destroy(*stream);
    *stream = NULL;
    return NULL;
}

/* ---- description ------------------------------------------------------------------------------- */

static bool paletteUsable(const Header *h)
{
    if (h->paletteEntries < 1 || h->paletteEntries > 256)
        return false;
    for (int c = 0; c < h->paletteColumns; c++)
        if ((h->paletteDepth[c] & 0x7f) + 1 != 8)
            return false;
    return true;
}

static bool converted(int cs)
{
    switch (cs) {
    case CS_YCBCR1: case CS_YCBCR2: case CS_YCBCR3: case CS_PHOTOYCC: case CS_CMY: case CS_CIELAB:
    case CS_SYCC: case CS_ESRGB: case CS_ROMM: case CS_YPBPR60: case CS_YPBPR50: case CS_ESYCC:
        return true;
    default:
        return false;
    }
}

static unsigned chooseReduce(const JP2Info *info, size_t width, size_t height, unsigned maxReduce)
{
    double s = 1.0;
    if (info->subsample >= 2)
        s = pow(0.5, floor(log2((double)info->subsample)));
    if (info->maxDimension >= 16)
        while (width * s * 0.5 >= info->maxDimension || height * s * 0.5 >= info->maxDimension)
            s *= 0.5;
    if (s < 1.0 / 64)
        s = 1.0 / 64;
    unsigned reduce = (unsigned)lround(-log2(s));
    return reduce > maxReduce ? maxReduce : reduce;
}

/* Colour channels of an enumerated colour space; 0 for spaces Kakadu reported as CMYK. */
static size_t enumColours(int cs)
{
    switch (cs) {
    case 0: case 15: case CS_SLUM:
        return 1;
    case CS_CMYK: case CS_YCCK:
        return 4;
    case CS_YCBCR1: case CS_YCBCR2: case CS_YCBCR3: case CS_PHOTOYCC: case CS_CMY: case CS_CIELAB: case CS_SRGB:
    case CS_SYCC: case CS_CIEJAB: case CS_ESRGB: case CS_ROMM: case CS_YPBPR60: case CS_YPBPR50: case CS_ESYCC:
        return 3;
    default:
        return 0;
    }
}

static size_t ceilDiv(size_t a, size_t b) { return (a + b - 1) / b; }
static size_t ceilShift(size_t a, unsigned r) { return (a + ((size_t)1 << r) - 1) >> r; }

static bool describe(JP2Info *info, Storage *s)
{
    Memory memory;
    opj_stream_t *stream;
    opj_image_t *image;
    opj_codec_t *codec = openCodestream(s, &memory, &stream, &image, 0, 0);
    if (!codec)
        return false;
    bool ok = false;
    opj_codestream_info_v2_t *cstr = opj_get_cstr_info(codec);
    unsigned maxReduce = 0;
    if (cstr) {
        s->tileWidth = cstr->tdx;
        s->tileHeight = cstr->tdy;
        s->layers = cstr->m_default_tile_info.numlayers;
        unsigned resolutions = 33;
        for (OPJ_UINT32 c = 0; c < cstr->nbcomps && cstr->m_default_tile_info.tccp_info; c++)
            if (cstr->m_default_tile_info.tccp_info[c].numresolutions < resolutions)
                resolutions = cstr->m_default_tile_info.tccp_info[c].numresolutions;
        maxReduce = resolutions > 0 && resolutions <= 33 ? resolutions - 1 : 0;
        opj_destroy_cstr_info(&cstr);
    }
    size_t components = image->numcomps;
    if (components == 0 || components > 16384 || image->x1 <= image->x0 || image->y1 <= image->y0)
        goto done;
    for (OPJ_UINT32 c = 0; c < image->numcomps; c++)
        if (image->comps[c].prec < 1 || image->comps[c].prec > 24 || !image->comps[c].dx || !image->comps[c].dy)
            goto done;
    s->header.labPrecision = image->comps[0].prec;
    /* Kakadu sizes the image by its first component. */
    s->refDx = image->comps[0].dx;
    s->refDy = image->comps[0].dy;
    size_t x0 = ceilDiv(image->x0, s->refDx), x1 = ceilDiv(image->x1, s->refDx);
    size_t y0 = ceilDiv(image->y0, s->refDy), y1 = ceilDiv(image->y1, s->refDy);
    size_t width = x1 - x0, height = y1 - y0;
    if (width == 0 || height == 0 || width > 100000 || height > 100000)
        goto done;
    s->fullWidth = image->x1 - image->x0;
    s->fullHeight = image->y1 - image->y0;

    const Header *h = &s->header;
    info->palette = false;
    info->premultiplied = false;
    if (!h->jp2) {
        info->numColors = info->numComponents = components;
        info->colorSpace = components == 3 ? CS_SRGB : CS_SLUM;
        info->alphaInfo = info->preferRGB32 && components == 3 ? ALPHA_NONE_SKIP_LAST : ALPHA_NONE;
        /* Kakadu shows a raw codestream as RGB when its first three components share their sampling,
         * otherwise as the first component's luminance. */
        s->rawRGB = components >= 3 && image->comps[1].dx == s->refDx && image->comps[2].dx == s->refDx &&
                    image->comps[1].dy == s->refDy && image->comps[2].dy == s->refDy;
        s->outColours = components >= 3 ? 3 : 1;
    } else {
        int cs;
        size_t colours;
        if (h->enumCS >= 0) {
            cs = h->enumCS;
            colours = enumColours(cs);
            if (!colours) {
                cs = CS_CMYK;
                colours = 4;
            }
        } else if (h->enumCS == -1) {
            /* Kakadu classifies ICC colour by the profile's data colour space. */
            uint32_t space = h->iccLength >= 20 ? be32(h->icc + 16) : 0;
            cs = space == FOURCC('G', 'R', 'A', 'Y') ? CS_ICCLUM : space == FOURCC('R', 'G', 'B', ' ') ? CS_ICCRGB : CS_ICCANY;
            colours = cs == CS_ICCLUM ? 1 : space == FOURCC('C', 'M', 'Y', 'K') ? 4 : 3;
        } else {
            cs = components >= 3 ? CS_SRGB : CS_SLUM;
            colours = components >= 3 ? 3 : 1;
        }
        if (cs == CS_CIEJAB || cs == CS_YCCK)
            goto done;
        info->colorSpace = cs;
        if (h->icc && h->enumCS == -1) {
            info->icc = CFDataCreate(kCFAllocatorDefault, h->icc, (CFIndex)h->iccLength);
            info->iccLength = (int32_t)h->iccLength;
        }
        if (cs == CS_SLUM || cs == CS_ICCLUM)
            info->preferRGB32 = false;
        bool palette = h->paletteEntries > 0, indexed = palette && paletteUsable(h);
        bool alpha = h->alpha && !indexed;
        size_t available = palette ? (size_t)h->paletteColumns : components - (alpha && components > 1 ? 1 : 0);
        if (h->channelCount && !palette && colours > available)
            goto done; /* Kakadu rejected channel definitions that leave colours unmapped */
        size_t channelColours = colours < available ? colours : available;
        info->numColors = palette ? (size_t)h->paletteColumns : colours;
        info->premultiplied = alpha && h->premultiplied;
        info->alphaInfo = info->premultiplied ? ALPHA_PREMULTIPLIED_LAST : alpha ? ALPHA_LAST
                        : info->preferRGB32 ? ALPHA_NONE_SKIP_LAST : ALPHA_NONE;
        info->numComponents = channelColours + (alpha ? 1 : 0);
        s->outColours = channelColours;
        if (converted(cs) && channelColours >= 3)
            s->outColours = 3;
        if (indexed) {
            info->numComponents = 1;
            info->palette = true;
            s->outColours = 1;
        }
    }
    if (info->numComponents > 4 && !info->palette && h->jp2)
        goto done;
    s->paletteMode = info->palette;
    s->reduce = chooseReduce(info, width, height, maxReduce);
    info->width = ceilShift(x1, s->reduce) - ceilShift(x0, s->reduce);
    info->height = ceilShift(y1, s->reduce) - ceilShift(y0, s->reduce);
    info->bitsPerComponent = 8;
    info->bitsPerPixel = info->preferRGB32 ? 32 : info->numComponents * 8;
    size_t row, total;
    if (!info->width || !info->height || __builtin_mul_overflow(info->width, info->bitsPerPixel / 8, &row) ||
        __builtin_mul_overflow(row, info->height, &total) || total > JP2_MAX_OUTPUT)
        goto done;
    /* OpenJPEG holds every reduced component as int32 while decoding. */
    size_t planes = 0;
    for (OPJ_UINT32 c = 0; c < image->numcomps; c++) {
        size_t w = ceilShift(ceilDiv(image->x1, image->comps[c].dx), s->reduce) - ceilShift(ceilDiv(image->x0, image->comps[c].dx), s->reduce);
        size_t hh = ceilShift(ceilDiv(image->y1, image->comps[c].dy), s->reduce) - ceilShift(ceilDiv(image->y0, image->comps[c].dy), s->reduce);
        if (w && hh > (JP2_MAX_OUTPUT - planes) / 4 / w)
            goto done;
        planes += w * hh * 4;
    }
    info->bytesPerRow = row;
    ok = true;
done:
    opj_image_destroy(image);
    opj_destroy_codec(codec);
    opj_stream_destroy(stream);
    return ok;
}

/* ---- pixel conversion ---------------------------------------------------------------------------- */

/* Component c at (x, y) of the first component's grid, scaled to 8 bits. */
static int sample8(const opj_image_comp_t *c, size_t x, size_t y, const Storage *s)
{
    size_t cx = c->dx == s->refDx ? x : x * s->refDx / c->dx, cy = c->dy == s->refDy ? y : y * s->refDy / c->dy;
    if (cx >= c->w)
        cx = c->w - 1;
    if (cy >= c->h)
        cy = c->h - 1;
    int64_t v = c->data[cy * c->w + cx];
    int p = (int)c->prec;
    if (c->sgnd)
        v += (int64_t)1 << (p - 1);
    if (p > 8)
        v = (v + ((int64_t)1 << (p - 9))) >> (p - 8);
    else if (p < 8)
        v = v * 255 / (((int64_t)1 << p) - 1);
    return v < 0 ? 0 : v > 255 ? 255 : (int)v;
}

static uint8_t clamp8(double v)
{
    return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)(v + 0.5);
}

/* Full-range BT.601 (sYCC, esYCC, PhotoYCC). */
static void yccToRGB(int y, int cb, int cr, uint8_t *rgb)
{
    double Cb = cb - 128.0, Cr = cr - 128.0;
    rgb[0] = clamp8(y + 1.402 * Cr);
    rgb[1] = clamp8(y - 0.344136 * Cb - 0.714136 * Cr);
    rgb[2] = clamp8(y + 1.772 * Cb);
}

/* Video range (Y 16-235, C 16-240) with BT.601 (kr 0.299, kb 0.114) or BT.709 (0.2126, 0.0722) weights. */
static void videoToRGB(int y, int cb, int cr, double kr, double kb, uint8_t *rgb)
{
    double Y = (y - 16) * 255.0 / 219, Cb = (cb - 128) * 255.0 / 224, Cr = (cr - 128) * 255.0 / 224, kg = 1 - kr - kb;
    rgb[0] = clamp8(Y + 2 * (1 - kr) * Cr);
    rgb[1] = clamp8(Y - 2 * kb * (1 - kb) / kg * Cb - 2 * kr * (1 - kr) / kg * Cr);
    rgb[2] = clamp8(Y + 2 * (1 - kb) * Cb);
}

static double linearToSRGB(double v)
{
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    return 255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055);
}

/* XYZ relative to D50 to sRGB (Bradford-adapted). */
static void xyzToRGB(double X, double Y, double Z, uint8_t *rgb)
{
    rgb[0] = clamp8(linearToSRGB(3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z));
    rgb[1] = clamp8(linearToSRGB(-0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z));
    rgb[2] = clamp8(linearToSRGB(0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z));
}

static double labToLinear(double t)
{
    return t > 6.0 / 29 ? t * t * t : 3 * (6.0 / 29) * (6.0 / 29) * (t - 4.0 / 29);
}

/* CIELab with the JPX range and offset parameters (defaults: L 0-100, a over 170 offset 128,
 * b over 200 offset 96), D50. */
static void labToRGB(int L8, int a8, int b8, const Header *h, uint8_t *rgb)
{
    double rl = 100, ol = 0, ra = 170, oa = 128, rb = 200, ob = 96;
    if (h->labCustom) {
        double scale = 255.0 / ((1u << h->labPrecision) - 1);
        rl = h->lab[0], ol = h->lab[1] * scale, ra = h->lab[2], oa = h->lab[3] * scale, rb = h->lab[4], ob = h->lab[5] * scale;
    }
    double L = (L8 - ol) * rl / 255, a = (a8 - oa) * ra / 255, b = (b8 - ob) * rb / 255;
    double fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
    xyzToRGB(0.9642 * labToLinear(fx), labToLinear(fy), 0.8249 * labToLinear(fz), rgb);
}

static double rommLinear(int v)
{
    double e = v / 255.0;
    return e < 16.0 / 512 ? e / 16 : pow(e, 1.8);
}

/* ROMM RGB (ProPhoto primaries, D50) to sRGB. */
static void rommToRGB(int r, int g, int b, uint8_t *rgb)
{
    double R = rommLinear(r), G = rommLinear(g), B = rommLinear(b);
    xyzToRGB(0.7976749 * R + 0.1351917 * G + 0.0313534 * B, 0.2880402 * R + 0.7118741 * G + 0.0000857 * B,
             0.8252100 * B, rgb);
}

/* The colour channels (in cdef association order) and the alpha channel among the components. */
static void channelMap(const opj_image_t *image, const Storage *s, int colors[4], int *alpha)
{
    const Header *h = &s->header;
    for (int i = 0; i < 4; i++)
        colors[i] = i < (int)image->numcomps ? i : -1;
    *alpha = -1;
    if (!h->jp2 || !h->channelCount)
        return;
    for (int i = 0; i < 4; i++)
        colors[i] = -1;
    int next = 0;
    for (int i = 0; i < h->channelCount; i++) {
        unsigned component = h->channels[i].component, association = h->channels[i].association;
        if (component >= image->numcomps)
            continue;
        if (h->channels[i].type == 0 && association >= 1 && association <= 4)
            colors[association - 1] = (int)component;
        else if (h->channels[i].type == 0 && association == 0 && next < 4)
            colors[next++] = (int)component; /* associated with the whole image */
        else if ((h->channels[i].type == 1 || h->channels[i].type == 2) && *alpha < 0)
            *alpha = (int)component;
    }
}

/* An entry of a palette Apple's library expanded itself (more than 256 entries, or LUTs that are
 * not 8-bit), scaled to 8 bits. */
static int paletteValue(const Header *h, int entry, int column)
{
    if (entry < 0)
        entry = 0;
    if (entry >= h->paletteEntries)
        entry = h->paletteEntries - 1;
    size_t offset = 0, perEntry = 0;
    for (int c = 0; c < h->paletteColumns; c++)
        perEntry += ((h->paletteDepth[c] & 0x7f) + 1 + 7) / 8;
    for (int c = 0; c < column; c++)
        offset += ((h->paletteDepth[c] & 0x7f) + 1 + 7) / 8;
    int bits = (h->paletteDepth[column] & 0x7f) + 1, bytes = (bits + 7) / 8;
    size_t at = (size_t)entry * perEntry + offset;
    if (column >= h->paletteColumns || bits > 38 || at > h->paletteLength || (size_t)bytes > h->paletteLength - at)
        return 0;
    const uint8_t *p = h->paletteData + at;
    int64_t v = 0;
    for (int i = 0; i < bytes; i++)
        v = v << 8 | p[i];
    if (h->paletteDepth[column] & 0x80)
        v += (int64_t)1 << (bits - 1);
    v &= ((int64_t)1 << bits) - 1;
    if (bits > 8)
        v = (v + ((int64_t)1 << (bits - 9))) >> (bits - 8);
    else if (bits < 8)
        v = v * 255 / (((int64_t)1 << bits) - 1);
    return (int)v;
}

/* Packs the decoded image into info->bitsPerPixel/8-byte pixels: the colour channels (converted to
 * RGB for enumerated YCC, CMY, Lab and ROMM spaces), alpha, then 255 for any remaining bytes; a
 * single colour channel is replicated when 32-bit RGB was asked for. */
static bool pack(const opj_image_t *image, const JP2Info *info, const Storage *s, uint8_t *out)
{
    size_t width = info->width, height = info->height, bytes = info->bitsPerPixel / 8;
    for (OPJ_UINT32 c = 0; c < image->numcomps; c++)
        if (!image->comps[c].data || !image->comps[c].w || !image->comps[c].h)
            return false;
    int colors[4], alpha;
    channelMap(image, s, colors, &alpha);
    const Header *h = &s->header;
    if (!h->jp2 && !s->rawRGB)
        colors[0] = colors[1] = colors[2] = 0;
    bool expand = h->jp2 && h->paletteEntries && !s->paletteMode;
    size_t outColours = s->outColours > 4 ? 4 : s->outColours;
    int cs = h->jp2 ? info->colorSpace : CS_SRGB;
    bool replicate = outColours == 1 && info->preferRGB32 && alpha < 0;
    for (size_t y = 0; y < height; y++) {
        uint8_t *line = out + y * width * bytes;
        for (size_t x = 0; x < width; x++, line += bytes) {
            uint8_t px[4];
            int v[4] = { 0, 0, 0, 0 };
            if (expand || s->paletteMode) {
                const opj_image_comp_t *index = &image->comps[0];
                size_t cx = x < index->w ? x : index->w - 1, cy = y < index->h ? y : index->h - 1;
                int entry = index->data[cy * index->w + cx];
                if (s->paletteMode) {
                    /* The pixel is an index into the colour table ImageIO builds from
                     * _cg_JP2GetPalette, which has paletteEntries entries. */
                    v[0] = entry < 0 ? 0 : entry >= h->paletteEntries ? h->paletteEntries - 1 : entry;
                } else {
                    for (int i = 0; i < 4 && i < h->paletteColumns; i++)
                        v[i] = paletteValue(h, entry, i);
                }
            } else {
                for (size_t i = 0; i < 4; i++)
                    if (colors[i] >= 0)
                        v[i] = sample8(&image->comps[colors[i]], x, y, s);
            }
            if (outColours >= 3 && !s->paletteMode) {
                switch (cs) {
                case CS_YCBCR1: case CS_YCBCR2: case CS_YCBCR3:
                    videoToRGB(v[0], v[1], v[2], 0.299, 0.114, px);
                    break;
                case CS_YPBPR60: case CS_YPBPR50:
                    videoToRGB(v[0], v[1], v[2], 0.2126, 0.0722, px);
                    break;
                case CS_SYCC: case CS_ESYCC: case CS_PHOTOYCC:
                    yccToRGB(v[0], v[1], v[2], px);
                    break;
                case CS_CMY:
                    for (int i = 0; i < 3; i++)
                        px[i] = (uint8_t)(255 - v[i]);
                    break;
                case CS_CIELAB:
                    labToRGB(v[0], v[1], v[2], h, px);
                    break;
                case CS_ROMM:
                    rommToRGB(v[0], v[1], v[2], px);
                    break;
                case CS_ESRGB:
                    for (int i = 0; i < 3; i++)
                        px[i] = clamp8(2.0 * v[i] - 191.25);
                    break;
                default:
                    for (int i = 0; i < 3; i++)
                        px[i] = (uint8_t)v[i];
                }
                px[3] = (uint8_t)v[3];
            } else if (h->jp2 && (cs == 0 || cs == 15) && !s->paletteMode) {
                px[0] = v[0] >= 128 ? 255 : 0; /* bilevel */
            } else {
                for (int i = 0; i < 4; i++)
                    px[i] = (uint8_t)v[i];
            }
            size_t k = 0;
            for (size_t i = 0; i < outColours && k < bytes; i++)
                line[k++] = px[i];
            if (replicate)
                while (k < 3 && k < bytes)
                    line[k++] = px[0];
            if (alpha >= 0 && k < bytes && !s->paletteMode)
                line[k++] = (uint8_t)sample8(&image->comps[alpha], x, y, s);
            while (k < bytes)
                line[k++] = 255;
        }
    }
    return true;
}

static bool decodeAll(JP2Info *info, Storage *s)
{
    if (s->pixels && s->pixelsLayers == s->maxLayers)
        return true;
    freePixels(s);
    Memory memory;
    opj_stream_t *stream;
    opj_image_t *image;
    opj_codec_t *codec = openCodestream(s, &memory, &stream, &image, s->reduce, s->maxLayers);
    if (!codec)
        return false;
    /* A truncated codestream decodes as far as it goes, as with Kakadu. */
    bool ok = opj_decode(codec, stream, image);
    if (ok)
        opj_end_decompress(codec, stream);
    if (ok) {
        size_t bytes = info->bytesPerRow * info->height;
        s->pixels = malloc(bytes ? bytes : 1);
        ok = s->pixels && pack(image, info, s, s->pixels);
        if (!ok)
            freePixels(s);
        s->pixelsLayers = s->maxLayers;
        s->decoded = true;
    }
    opj_image_destroy(image);
    opj_destroy_codec(codec);
    opj_stream_destroy(stream);
    return ok;
}

/* ---- decoder exports ----------------------------------------------------------------------------- */

static bool openStorage(JP2Info *info, Storage *s)
{
    if (!readAll(info, s))
        return false;
    if (!parseStream(s->data, s->length, &s->header, &s->codestream, &s->codestreamLength))
        return false;
    s->truncated = s->codestreamLength < 2 || s->codestream[s->codestreamLength - 2] != 0xff ||
                   s->codestream[s->codestreamLength - 1] != 0xd9;
    return true;
}

EXPORT int _cg_JP2SetupDecompressor(JP2Info *callbacks, JP2Info *info)
{
    if (!callbacks || !info)
        return -1;
    if (callbacks != info) {
        info->ctx = callbacks->ctx;
        info->baseOffset = callbacks->baseOffset;
        info->read = callbacks->read;
        info->seek = callbacks->seek;
        info->write = callbacks->write;
    }
    Storage *s = calloc(1, sizeof *s);
    info->storage = s;
    if (!s)
        return -1;
    if (!openStorage(info, s) || !describe(info, s))
        return -1;
    return 0;
}

EXPORT int _cg_JP2ResetSource(JP2Info *info)
{
    Storage *s = info ? info->storage : NULL;
    if (!s)
        return -1;
    freePixels(s);
    return openStorage(info, s) ? 0 : -1;
}

EXPORT int _cg_JP2DecompressBlock(JP2Info *info, int x, int y, int w, int h)
{
    Storage *s = info ? info->storage : NULL;
    uint8_t *out = info ? info->outBuffer : NULL;
    if (info && !out && info->outData)
        out = CFDataGetMutableBytePtr(info->outData);
    if (!s || !out)
        return s ? 0 : -1;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || (size_t)x + (size_t)w > info->width || (size_t)y + (size_t)h > info->height)
        return -1;
    info->readStatus = 0;
    info->reserved = 0;
    /* Kakadu stopped at the first short read when asked to (ImageIO's incremental loading). */
    if (info->abortOnReadError && s->truncated)
        return -1;
    if (!decodeAll(info, s))
        return -1;
    size_t bytes = info->bitsPerPixel / 8, row = (size_t)w * bytes;
    for (int r = 0; r < h; r++)
        memcpy(out + (size_t)r * row, s->pixels + ((size_t)(y + r) * info->width + (size_t)x) * bytes, row);
    return 0;
}

EXPORT int _cg_JP2DecompressLayer(JP2Info *info, int maxLayers, int x, int y, int w, int h)
{
    Storage *s = info ? info->storage : NULL;
    if (!s)
        return -1;
    s->maxLayers = maxLayers > 0 && (unsigned)maxLayers < s->layers ? maxLayers : 0;
    return _cg_JP2DecompressBlock(info, x, y, w, h);
}

EXPORT int _cg_JP2DecompressBand(JP2Info *info, int y, int h)
{
    return info ? _cg_JP2DecompressBlock(info, 0, y, (int)info->width, h) : -1;
}

EXPORT int _cg_JP2GetMaxQualityLayers(JP2Info *info)
{
    Storage *s = info ? info->storage : NULL;
    return s && s->decoded && s->layers ? (int)s->layers : 1;
}

EXPORT int _cg_JP2GetTileSize(JP2Info *info, int *tileWidth, int *tileHeight)
{
    Storage *s = info ? info->storage : NULL;
    if (tileWidth)
        *tileWidth = s ? (int)(s->tileWidth ? s->tileWidth : s->fullWidth) : 0;
    if (tileHeight)
        *tileHeight = s ? (int)(s->tileHeight ? s->tileHeight : s->fullHeight) : 0;
    return s ? 0 : -1;
}

/* Apple's always reported 72 dpi. */
EXPORT void _cg_JP2GetDisplayResolution(JP2Info *info, float *xdpi, float *ydpi)
{
    if (xdpi)
        *xdpi = 72.0f;
    if (ydpi)
        *ydpi = 72.0f;
}

/* The palette as interleaved 8-bit entries of `maxComponents` bytes each (caller frees).
 * ImageIO passes the component count of the colour space it builds, ignores *numComponents and
 * has CGColorSpaceCreateIndexed read numEntries x maxComponents bytes, so the table always has that
 * size: columns the palette lacks repeat its last column (a one-column palette in an RGB space is
 * grey), and columns beyond maxComponents are left out. */
EXPORT uint8_t *_cg_JP2GetPalette(JP2Info *info, int maxComponents, int *numEntries, int *numComponents)
{
    if (numEntries)
        *numEntries = 0;
    if (numComponents)
        *numComponents = 0;
    Storage *s = info ? info->storage : NULL;
    if (!s || !info->palette || !paletteUsable(&s->header) || maxComponents <= 0 || maxComponents > 32)
        return NULL;
    const Header *h = &s->header;
    int columns = maxComponents;
    uint8_t *out = malloc((size_t)h->paletteEntries * (size_t)columns);
    if (!out)
        return NULL;
    for (int e = 0; e < h->paletteEntries; e++)
        for (int c = 0; c < columns; c++) {
            int from = c < h->paletteColumns ? c : h->paletteColumns - 1;
            out[(size_t)e * columns + c] = h->paletteData[(size_t)e * h->paletteColumns + from];
        }
    if (numEntries)
        *numEntries = h->paletteEntries;
    if (numComponents)
        *numComponents = columns;
    return out;
}

EXPORT void _cg_JP2TearDownJP2Storage(JP2Info *info)
{
    Storage *s = info ? info->storage : NULL;
    if (!s)
        return;
    freePixels(s);
    free(s->data);
    s->data = NULL;
    s->length = 0;
    s->codestream = NULL;
}

/* Releases the caller's reference to ctx and outData; the caller still owns icc and info. */
EXPORT void _cg_JP2TearDownDecompressor(JP2Info *info)
{
    if (!info)
        return;
    if (info->storage) {
        _cg_JP2TearDownJP2Storage(info);
        free(info->storage);
        info->storage = NULL;
    }
    if (info->ctx)
        CFRelease(info->ctx);
    info->ctx = NULL;
    if (info->outData)
        CFRelease(info->outData);
    info->outData = NULL;
}

/* ---- encoder ------------------------------------------------------------------------------------- */

typedef size_t (*JP2GetBytesProc)(void *srcInfo, void *buf, size_t count);

typedef struct Compressor {
    JP2GetBytesProc getBytes;
    void *srcInfo;
    CFTypeRef ctx;
    JP2WriteProc write;
    JP2Info image;
    JP2CompressionSettings settings;
    float xdpi, ydpi;
} Compressor;

EXPORT void _cg_JP2InitCompressionSettings(JP2CompressionSettings *s, int quality)
{
    if (!s)
        return;
    s->lossy = quality != 100;
    s->reserved0 = 0;
    s->quality1024 = (uint16_t)((quality << 10) / 100);
    s->reserved4 = 4;
    s->maxBytes = 0;
}

/* Takes over the caller's references to callbacks->ctx and imageInfo->icc. */
EXPORT int _cg_JP2CompressorSetup(JP2GetBytesProc getBytes, void *srcInfo, const JP2Info *callbacks,
                                  const JP2Info *imageInfo, const JP2CompressionSettings *settings, void **outHandle)
{
    if (!outHandle)
        return -1;
    *outHandle = NULL;
    Compressor *c = calloc(1, sizeof *c);
    if (!c)
        return -108;
    c->getBytes = getBytes;
    c->srcInfo = srcInfo;
    if (callbacks) {
        c->ctx = callbacks->ctx;
        c->write = callbacks->write;
    }
    if (imageInfo)
        c->image = *imageInfo;
    if (settings)
        c->settings = *settings;
    *outHandle = c;
    return 0;
}

EXPORT void _cg_JP2CompressorSetDisplayResolution(void *handle, float xdpi, float ydpi)
{
    Compressor *c = handle;
    if (c) {
        c->xdpi = xdpi;
        c->ydpi = ydpi;
    }
}

typedef struct Output {
    uint8_t *data;
    size_t length, capacity;
    bool failed;
} Output;

static bool append(Output *o, const void *bytes, size_t length)
{
    if (o->failed)
        return false;
    if (length > o->capacity - o->length) {
        size_t capacity = o->capacity ? o->capacity : 1 << 16;
        while (length > capacity - o->length) {
            if (capacity > JP2_MAX_OUTPUT) {
                o->failed = true;
                return false;
            }
            capacity *= 2;
        }
        uint8_t *grown = realloc(o->data, capacity);
        if (!grown) {
            o->failed = true;
            return false;
        }
        o->data = grown;
        o->capacity = capacity;
    }
    memcpy(o->data + o->length, bytes, length);
    o->length += length;
    return true;
}

static OPJ_SIZE_T outputWrite(void *buffer, OPJ_SIZE_T count, void *user)
{
    return append(user, buffer, count) ? count : (OPJ_SIZE_T)-1;
}

static OPJ_OFF_T outputSkip(OPJ_OFF_T count, void *user)
{
    Output *o = user;
    static const uint8_t zeros[256];
    OPJ_OFF_T left = count;
    while (left > 0) {
        size_t n = left > 256 ? 256 : (size_t)left;
        if (!append(o, zeros, n))
            return -1;
        left -= (OPJ_OFF_T)n;
    }
    return count;
}

static OPJ_BOOL outputSeek(OPJ_OFF_T position, void *user)
{
    Output *o = user;
    if (position < 0 || (uint64_t)position > o->length)
        return OPJ_FALSE;
    o->length = (size_t)position;
    return OPJ_TRUE;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static bool box(Output *o, uint32_t type, const void *payload, size_t length)
{
    uint8_t header[8];
    if (length > 0xfffffff0u)
        return false;
    put32(header, (uint32_t)(length + 8));
    put32(header + 4, type);
    return append(o, header, 8) && (!length || append(o, payload, length));
}

/* A resolution box (display resolution) for dots per inch, as pixels per metre. */
static size_t resolutionBox(float xdpi, float ydpi, uint8_t *out)
{
    uint8_t resd[10];
    double vr = ydpi / 0.0254, hr = xdpi / 0.0254;
    int e = 0;
    while ((vr > 65535 || hr > 65535) && e < 5) {
        vr /= 10;
        hr /= 10;
        e++;
    }
    put16(resd, (uint16_t)lround(vr));
    put16(resd + 2, 1);
    put16(resd + 4, (uint16_t)lround(hr));
    put16(resd + 6, 1);
    resd[8] = (uint8_t)e;
    resd[9] = (uint8_t)e;
    put32(out, 18);
    put32(out + 4, FOURCC('r', 'e', 's', 'd'));
    memcpy(out + 8, resd, 10);
    return 18;
}

static bool writeJP2(Compressor *c, const Output *codestream, size_t width, size_t height, size_t components, bool alpha,
                     bool premultiplied, Output *file)
{
    static const uint8_t signature[4] = { 0x0d, 0x0a, 0x87, 0x0a };
    uint8_t ftyp[12];
    put32(ftyp, FOURCC('j', 'p', '2', ' '));
    put32(ftyp + 4, 0);
    put32(ftyp + 8, FOURCC('j', 'p', '2', ' '));
    Output h = { 0 };
    uint8_t ihdr[14];
    put32(ihdr, (uint32_t)height);
    put32(ihdr + 4, (uint32_t)width);
    put16(ihdr + 8, (uint16_t)components);
    ihdr[10] = 7; /* 8 bits, unsigned */
    ihdr[11] = 7;
    ihdr[12] = 0;
    ihdr[13] = 0;
    bool ok = box(&h, FOURCC('i', 'h', 'd', 'r'), ihdr, sizeof ihdr);
    size_t colors = c->image.numColors == 1 ? 1 : 3;
    if (ok && c->image.icc && CFDataGetLength(c->image.icc) > 0) {
        size_t n = (size_t)CFDataGetLength(c->image.icc);
        uint8_t *colr = malloc(3 + n);
        ok = colr != NULL;
        if (ok) {
            colr[0] = 2;
            colr[1] = 0;
            colr[2] = 0;
            memcpy(colr + 3, CFDataGetBytePtr(c->image.icc), n);
            ok = box(&h, FOURCC('c', 'o', 'l', 'r'), colr, 3 + n);
        }
        free(colr);
    } else if (ok) {
        uint8_t colr[7] = { 1, 0, 0 };
        put32(colr + 3, colors == 1 ? CS_SLUM : CS_SRGB);
        ok = box(&h, FOURCC('c', 'o', 'l', 'r'), colr, sizeof colr);
    }
    if (ok && alpha) {
        uint8_t cdef[2 + 6 * 5];
        size_t n = 0;
        for (size_t i = 0; i < colors; i++, n++) {
            put16(cdef + 2 + n * 6, (uint16_t)i);
            put16(cdef + 4 + n * 6, 0);
            put16(cdef + 6 + n * 6, (uint16_t)(i + 1));
        }
        put16(cdef + 2 + n * 6, (uint16_t)colors);
        put16(cdef + 4 + n * 6, premultiplied ? 2 : 1);
        put16(cdef + 6 + n * 6, 0);
        n++;
        put16(cdef, (uint16_t)n);
        ok = box(&h, FOURCC('c', 'd', 'e', 'f'), cdef, 2 + n * 6);
    }
    if (ok && c->xdpi > 0 && c->ydpi > 0) {
        uint8_t res[18];
        size_t n = resolutionBox(c->xdpi, c->ydpi, res);
        ok = box(&h, FOURCC('r', 'e', 's', ' '), res, n);
    }
    ok = ok && box(file, FOURCC('j', 'P', ' ', ' '), signature, 4) && box(file, FOURCC('f', 't', 'y', 'p'), ftyp, 12) &&
         box(file, FOURCC('j', 'p', '2', 'h'), h.data, h.length) &&
         box(file, FOURCC('j', 'p', '2', 'c'), codestream->data, codestream->length);
    free(h.data);
    return ok && !h.failed;
}

EXPORT int _cg_JP2CompressorProcessImage(void *handle)
{
    Compressor *c = handle;
    if (!c || !c->getBytes || !c->write)
        return -1;
    JP2Info *info = &c->image;
    size_t width = info->width, height = info->height, colors = info->numColors;
    int alphaInfo = info->alphaInfo;
    bool alpha = alphaInfo >= 1 && alphaInfo <= 4, premultiplied = alphaInfo == 1 || alphaInfo == 2;
    size_t components = colors + (alpha ? 1 : 0), bpp = info->bitsPerPixel / 8, rowBytes = info->bytesPerRow;
    if (!width || !height || width > 100000 || height > 100000 || (colors != 1 && colors != 3) ||
        components > bpp || !bpp || rowBytes < width * bpp)
        return -1;
    /* Byte offsets of the colour channels and alpha within a pixel (Apple's SetChannelOffsets). */
    size_t offsets[4] = { 0, 1, 2, 3 };
    if (alphaInfo == 2 || alphaInfo == 4 || alphaInfo == 6) {
        offsets[0] = 1; offsets[1] = 2; offsets[2] = 3; offsets[3] = 0;
    }
    if (colors == 1 && alpha && offsets[3] != 0)
        offsets[3] = 1; /* grey with alpha last: alpha is the byte after the grey one */

    opj_image_cmptparm_t parameters[4];
    memset(parameters, 0, sizeof parameters);
    for (size_t i = 0; i < components; i++) {
        parameters[i].dx = parameters[i].dy = 1;
        parameters[i].w = (OPJ_UINT32)width;
        parameters[i].h = (OPJ_UINT32)height;
        parameters[i].prec = 8;
        parameters[i].sgnd = 0;
    }
    opj_image_t *image = opj_image_create((OPJ_UINT32)components, parameters, colors == 1 ? OPJ_CLRSPC_GRAY : OPJ_CLRSPC_SRGB);
    uint8_t *row = malloc(rowBytes);
    int result = -1;
    Output codestream = { 0 }, file = { 0 };
    opj_codec_t *codec = NULL;
    opj_stream_t *stream = NULL;
    if (!image || !row)
        goto done;
    image->x0 = image->y0 = 0;
    image->x1 = (OPJ_UINT32)width;
    image->y1 = (OPJ_UINT32)height;
    if (alpha)
        image->comps[components - 1].alpha = premultiplied ? 2 : 1;
    for (size_t y = 0; y < height; y++) {
        if (c->getBytes(c->srcInfo, row, rowBytes) < rowBytes)
            goto done;
        for (size_t x = 0; x < width; x++) {
            const uint8_t *px = row + x * bpp;
            for (size_t i = 0; i < components; i++) {
                size_t offset = (alpha && i == components - 1) ? offsets[3] : offsets[i];
                image->comps[i].data[y * width + x] = offset < bpp ? px[offset] : 255;
            }
        }
    }

    opj_cparameters_t cp;
    opj_set_default_encoder_parameters(&cp);
    cp.tcp_numlayers = 1;
    cp.cp_disto_alloc = 1;
    cp.prog_order = OPJ_LRCP;
    cp.cblockw_init = cp.cblockh_init = 64;
    cp.numresolution = 6;
    while (cp.numresolution > 1 && ((size_t)1 << (cp.numresolution - 1)) > (width < height ? width : height))
        cp.numresolution--;
    cp.irreversible = c->settings.lossy ? 1 : 0;
    cp.tcp_mct = components >= 3 ? 1 : 0;
    size_t pixels = width * height, budget = 0;
    if (c->settings.lossy && pixels > 1024) {
        unsigned q = c->settings.quality1024;
        if (pixels <= 4096 && q < 256)
            q = 256;
        else if (pixels <= 16384 && q < 64)
            q = 64;
        if (q <= 1023)
            budget = (size_t)floor((q / 128.0 + 0.01) * (pixels / 8.0));
    }
    if (c->settings.maxBytes)
        budget = c->settings.maxBytes;
    cp.tcp_rates[0] = budget ? (float)((double)pixels * components / budget) : 0;
    if (cp.tcp_rates[0] < 1 && budget)
        cp.tcp_rates[0] = 1;

    codec = opj_create_compress(OPJ_CODEC_J2K);
    stream = opj_stream_create(1 << 16, OPJ_FALSE);
    if (!codec || !stream)
        goto done;
    opj_set_error_handler(codec, quiet, NULL);
    opj_set_warning_handler(codec, quiet, NULL);
    opj_set_info_handler(codec, quiet, NULL);
    opj_stream_set_user_data(stream, &codestream, NULL);
    opj_stream_set_write_function(stream, outputWrite);
    opj_stream_set_skip_function(stream, outputSkip);
    opj_stream_set_seek_function(stream, outputSeek);
    if (!opj_setup_encoder(codec, &cp, image) || !opj_start_compress(codec, image, stream) ||
        !opj_encode(codec, stream) || !opj_end_compress(codec, stream) || codestream.failed)
        goto done;
    opj_stream_destroy(stream);
    stream = NULL;
    if (!writeJP2(c, &codestream, width, height, components, alpha, premultiplied, &file))
        goto done;
    result = c->write(c->ctx, file.data, file.length) == file.length ? 0 : -1;
done:
    if (stream)
        opj_stream_destroy(stream);
    if (codec)
        opj_destroy_codec(codec);
    if (image)
        opj_image_destroy(image);
    free(row);
    free(codestream.data);
    free(file.data);
    return result;
}

EXPORT void _cg_JP2CompressorTearDown(void *handle)
{
    Compressor *c = handle;
    if (!c)
        return;
    if (c->image.icc)
        CFRelease(c->image.icc);
    if (c->ctx)
        CFRelease(c->ctx);
    free(c);
}
