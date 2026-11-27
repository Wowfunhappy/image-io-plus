/*
 * The DNG gate in front of Mavericks' RawCamera.bundle.
 *
 * CVE-2025-43300 is reached when a DNG IFD says SamplesPerPixel=2 while a lossless-JPEG SOF3 says
 * it has one component. RawCamera allocates and advances its output with conflicting assumptions.
 * DNG also permits a JPEG stream to rearrange width, height and component count, so a blanket
 * component-equality rule would reject valid files. This validator rejects the known dangerous
 * 2/1 pair and requires the TIFF and JPEG descriptions to have the same total sample count.
 *
 * The parser deliberately handles only classic TIFF, the form supported by DNG and this RawCamera.
 * It bounds every IFD payload, follows only the primary/SubIFD image graph, and validates all
 * strip/tile extents before RawCamera's Init callback can parse the source.
 */
#include "DNGGuard.h"
#include "IIOPlusInternal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DNG_MAX_IFDS 4096u
#define DNG_MAX_IFD_ENTRIES 4096u

enum {
    TIFF_TAG_IMAGE_WIDTH = 256,
    TIFF_TAG_IMAGE_LENGTH = 257,
    TIFF_TAG_BITS_PER_SAMPLE = 258,
    TIFF_TAG_COMPRESSION = 259,
    TIFF_TAG_PHOTOMETRIC = 262,
    TIFF_TAG_STRIP_OFFSETS = 273,
    TIFF_TAG_SAMPLES_PER_PIXEL = 277,
    TIFF_TAG_ROWS_PER_STRIP = 278,
    TIFF_TAG_STRIP_BYTE_COUNTS = 279,
    TIFF_TAG_PLANAR_CONFIGURATION = 284,
    TIFF_TAG_TILE_WIDTH = 322,
    TIFF_TAG_TILE_LENGTH = 323,
    TIFF_TAG_TILE_OFFSETS = 324,
    TIFF_TAG_TILE_BYTE_COUNTS = 325,
    TIFF_TAG_SUB_IFDS = 330,
    TIFF_TAG_DNG_VERSION = 50706,
};

enum {
    TIFF_TYPE_BYTE = 1,
    TIFF_TYPE_SHORT = 3,
    TIFF_TYPE_LONG = 4,
    TIFF_TYPE_IFD = 13,
};

typedef struct DNGField {
    bool present;
    uint16_t type;
    uint32_t count;
    uint8_t value[4];
} DNGField;

typedef struct DNGParser {
    size_t size;
    IIOPlusDNGReadFunction read;
    void *context;
    bool littleEndian;
    char *reason;
    size_t reasonSize;
    uint32_t firstIFD;
    uint32_t queue[DNG_MAX_IFDS];
    uint32_t visited[DNG_MAX_IFDS];
    size_t queued;
    size_t next;
    size_t visitedCount;
    size_t imageIFDs;
    bool hasDNGVersion;
} DNGParser;

static bool fail(DNGParser *parser, const char *format, ...)
{
    if (parser->reason && parser->reasonSize) {
        va_list arguments;
        va_start(arguments, format);
        vsnprintf(parser->reason, parser->reasonSize, format, arguments);
        va_end(arguments);
    }
    return false;
}

static bool addSize(size_t a, size_t b, size_t *result)
{
    return !__builtin_add_overflow(a, b, result);
}

static bool multiplySize(size_t a, size_t b, size_t *result)
{
    return !__builtin_mul_overflow(a, b, result);
}

static bool multiply64(uint64_t a, uint64_t b, uint64_t *result)
{
    return !__builtin_mul_overflow(a, b, result);
}

static bool rangeInside(const DNGParser *parser, size_t offset, size_t length)
{
    return offset <= parser->size && length <= parser->size - offset;
}

static bool readBytes(DNGParser *parser, size_t offset, void *buffer, size_t length)
{
    return rangeInside(parser, offset, length) && parser->read(parser->context, buffer, offset, length) == length;
}

static uint16_t decode16(const DNGParser *parser, const uint8_t bytes[2])
{
    if (parser->littleEndian)
        return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
    return (uint16_t)bytes[0] << 8 | bytes[1];
}

static uint32_t decode32(const DNGParser *parser, const uint8_t bytes[4])
{
    if (parser->littleEndian)
        return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
               (uint32_t)bytes[3] << 24;
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
}

static uint16_t readBE16(const uint8_t bytes[2])
{
    return (uint16_t)bytes[0] << 8 | bytes[1];
}

static size_t typeSize(uint16_t type)
{
    static const uint8_t sizes[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4 };
    return type < sizeof sizes ? sizes[type] : 0;
}

static bool validateEntryPayload(DNGParser *parser, uint16_t type, uint32_t count, const uint8_t value[4])
{
    size_t unit = typeSize(type), bytes;
    if (!unit || count == 0 || !multiplySize(unit, count, &bytes))
        return fail(parser, "invalid TIFF field type/count");
    if (bytes <= 4)
        return true;
    uint32_t offset = decode32(parser, value);
    if (!rangeInside(parser, offset, bytes))
        return fail(parser, "TIFF field data lies outside the file");
    return true;
}

static bool unsignedFieldType(const DNGField *field)
{
    return field->type == TIFF_TYPE_BYTE || field->type == TIFF_TYPE_SHORT || field->type == TIFF_TYPE_LONG ||
           field->type == TIFF_TYPE_IFD;
}

static bool fieldValue(DNGParser *parser, const DNGField *field, uint32_t index, uint32_t *value)
{
    if (!field->present || !unsignedFieldType(field) || index >= field->count)
        return false;
    size_t unit = typeSize(field->type), bytes, itemOffset;
    if (!multiplySize(unit, field->count, &bytes) || !multiplySize(unit, index, &itemOffset))
        return false;
    uint8_t data[4] = { 0 };
    if (bytes <= 4) {
        memcpy(data, field->value + itemOffset, unit);
    } else {
        uint32_t offset = decode32(parser, field->value);
        size_t position;
        if (!addSize(offset, itemOffset, &position) || !readBytes(parser, position, data, unit))
            return false;
    }
    if (unit == 1)
        *value = data[0];
    else if (unit == 2)
        *value = decode16(parser, data);
    else
        *value = decode32(parser, data);
    return true;
}

static bool scalarValue(DNGParser *parser, const DNGField *field, uint32_t fallback, uint32_t *value)
{
    if (!field->present) {
        *value = fallback;
        return true;
    }
    return field->count == 1 && fieldValue(parser, field, 0, value);
}

static bool rememberField(DNGParser *parser, DNGField *field, uint16_t type, uint32_t count,
                          const uint8_t value[4], uint16_t tag)
{
    if (field->present)
        return fail(parser, "duplicate TIFF tag %u", tag);
    field->present = true;
    field->type = type;
    field->count = count;
    memcpy(field->value, value, 4);
    return true;
}

static DNGField *fieldForTag(uint16_t tag, DNGField *width, DNGField *height, DNGField *bits,
                            DNGField *compression, DNGField *photometric, DNGField *stripOffsets,
                            DNGField *samples, DNGField *rows, DNGField *stripCounts, DNGField *planar,
                            DNGField *tileWidth, DNGField *tileLength, DNGField *tileOffsets,
                            DNGField *tileCounts, DNGField *subIFDs, DNGField *version)
{
    switch (tag) {
    case TIFF_TAG_IMAGE_WIDTH: return width;
    case TIFF_TAG_IMAGE_LENGTH: return height;
    case TIFF_TAG_BITS_PER_SAMPLE: return bits;
    case TIFF_TAG_COMPRESSION: return compression;
    case TIFF_TAG_PHOTOMETRIC: return photometric;
    case TIFF_TAG_STRIP_OFFSETS: return stripOffsets;
    case TIFF_TAG_SAMPLES_PER_PIXEL: return samples;
    case TIFF_TAG_ROWS_PER_STRIP: return rows;
    case TIFF_TAG_STRIP_BYTE_COUNTS: return stripCounts;
    case TIFF_TAG_PLANAR_CONFIGURATION: return planar;
    case TIFF_TAG_TILE_WIDTH: return tileWidth;
    case TIFF_TAG_TILE_LENGTH: return tileLength;
    case TIFF_TAG_TILE_OFFSETS: return tileOffsets;
    case TIFF_TAG_TILE_BYTE_COUNTS: return tileCounts;
    case TIFF_TAG_SUB_IFDS: return subIFDs;
    case TIFF_TAG_DNG_VERSION: return version;
    default: return NULL;
    }
}

static bool queueIFD(DNGParser *parser, uint32_t offset)
{
    if (offset == 0)
        return true;
    if (parser->queued == DNG_MAX_IFDS)
        return fail(parser, "too many DNG image directories");
    parser->queue[parser->queued++] = offset;
    return true;
}

static bool markVisited(DNGParser *parser, uint32_t offset)
{
    for (size_t i = 0; i < parser->visitedCount; i++)
        if (parser->visited[i] == offset)
            return fail(parser, "cyclic or duplicate DNG image directory");
    parser->visited[parser->visitedCount++] = offset;
    return true;
}

typedef enum JPEGKind { JPEG_INVALID, JPEG_OTHER, JPEG_LOSSLESS } JPEGKind;

typedef struct JPEGFrame {
    JPEGKind kind;
    uint8_t precision;
    uint8_t components;
    uint16_t width;
    uint16_t height;
} JPEGFrame;

static bool markerHasLength(uint8_t marker)
{
    return marker != 0x01 && marker != 0xd8 && marker != 0xd9 && !(marker >= 0xd0 && marker <= 0xd7);
}

static bool markerIsSOF(uint8_t marker)
{
    return marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc;
}

static bool parseJPEGFrame(DNGParser *parser, uint32_t offset, uint32_t byteCount, JPEGFrame *frame)
{
    memset(frame, 0, sizeof *frame);
    if (byteCount < 4 || !rangeInside(parser, offset, byteCount))
        return fail(parser, "JPEG tile/strip lies outside the file");
    uint8_t bytes[8];
    if (!readBytes(parser, offset, bytes, 2) || bytes[0] != 0xff || bytes[1] != 0xd8)
        return fail(parser, "compression-7 tile/strip is not a JPEG stream");
    size_t position = (size_t)offset + 2;
    size_t end = (size_t)offset + byteCount;
    while (position < end) {
        uint8_t byte;
        if (!readBytes(parser, position++, &byte, 1) || byte != 0xff)
            return fail(parser, "invalid JPEG marker sequence");
        do {
            if (position >= end || !readBytes(parser, position++, &byte, 1))
                return fail(parser, "truncated JPEG marker");
        } while (byte == 0xff);
        if (byte == 0x00)
            return fail(parser, "stuffed byte before JPEG scan data");
        if (byte == 0xd9)
            return fail(parser, "JPEG ended before a frame header");
        if (!markerHasLength(byte))
            continue;
        if (end - position < 2 || !readBytes(parser, position, bytes, 2))
            return fail(parser, "truncated JPEG segment length");
        uint16_t length = readBE16(bytes);
        if (length < 2 || length > end - position)
            return fail(parser, "JPEG segment lies outside its tile/strip");
        if (markerIsSOF(byte)) {
            if (length < 8 || !readBytes(parser, position + 2, bytes, 6))
                return fail(parser, "truncated JPEG frame header");
            uint8_t components = bytes[5];
            if (components == 0 || components > 4 || length != (uint16_t)(8 + 3 * components))
                return fail(parser, "invalid JPEG component table");
            frame->precision = bytes[0];
            frame->height = readBE16(bytes + 1);
            frame->width = readBE16(bytes + 3);
            frame->components = components;
            if (!frame->width || !frame->height || !frame->precision || frame->precision > 32)
                return fail(parser, "invalid JPEG frame geometry");
            frame->kind = byte == 0xc3 ? JPEG_LOSSLESS : JPEG_OTHER;
            return true;
        }
        if (byte == 0xda)
            return fail(parser, "JPEG scan begins before a frame header");
        position += length;
    }
    return fail(parser, "JPEG tile/strip has no frame header");
}

static bool validateBits(DNGParser *parser, const DNGField *bits, uint32_t samples, uint32_t *maxBits)
{
    if (!bits->present) {
        *maxBits = 1;
        return true;
    }
    if (bits->type != TIFF_TYPE_SHORT || (bits->count != 1 && bits->count != samples))
        return fail(parser, "invalid BitsPerSample field");
    for (uint32_t i = 0; i < bits->count; i++) {
        uint32_t value;
        if (!fieldValue(parser, bits, i, &value) || value == 0 || value > 32)
            return fail(parser, "bits per sample is outside 1...32");
        if (i == 0 || value > *maxBits)
            *maxBits = value;
    }
    return true;
}

static bool validateJPEGDescription(DNGParser *parser, const JPEGFrame *jpeg, uint64_t expectedSamples,
                                    uint32_t samplesPerPixel, bool separatePlanes)
{
    if (jpeg->kind != JPEG_LOSSLESS)
        return true;
    /* This exact pair reaches the unbounded output loop fixed by CVE-2025-43300. */
    if (!separatePlanes && samplesPerPixel == 2 && jpeg->components == 1)
        return fail(parser, "lossless JPEG has one component for SamplesPerPixel=2");
    uint64_t jpegSamples, pixels;
    if (!multiply64(jpeg->width, jpeg->height, &pixels) ||
        !multiply64(pixels, jpeg->components, &jpegSamples) || jpegSamples != expectedSamples)
        return fail(parser, "lossless-JPEG and TIFF sample counts disagree");
    return true;
}

static bool validateStorage(DNGParser *parser, uint32_t width, uint32_t height, uint32_t samples,
                            uint32_t compression, uint32_t planar,
                            const DNGField *offsets, const DNGField *counts, bool tiled,
                            uint32_t tileWidth, uint32_t tileLength, uint32_t rowsPerStrip)
{
    if (!offsets->present || !counts->present || offsets->count != counts->count || offsets->count == 0 ||
        offsets->count > IIOPLUS_MAX_FRAMES)
        return fail(parser, "tile/strip offset and byte-count arrays disagree");
    if ((offsets->type != TIFF_TYPE_SHORT && offsets->type != TIFF_TYPE_LONG) ||
        (counts->type != TIFF_TYPE_SHORT && counts->type != TIFF_TYPE_LONG))
        return fail(parser, "invalid tile/strip offset or byte-count type");

    bool separate = planar == 2;
    uint64_t across, down, segmentsPerPlane, expectedSegments;
    if (tiled) {
        across = ((uint64_t)width + tileWidth - 1) / tileWidth;
        down = ((uint64_t)height + tileLength - 1) / tileLength;
    } else {
        across = 1;
        down = ((uint64_t)height + rowsPerStrip - 1) / rowsPerStrip;
    }
    if (!multiply64(across, down, &segmentsPerPlane) ||
        !multiply64(segmentsPerPlane, separate ? samples : 1, &expectedSegments) ||
        expectedSegments != offsets->count)
        return fail(parser, "unexpected number of DNG tiles/strips");

    for (uint32_t i = 0; i < offsets->count; i++) {
        uint32_t offset, byteCount;
        if (!fieldValue(parser, offsets, i, &offset) || !fieldValue(parser, counts, i, &byteCount) ||
            byteCount == 0 || !rangeInside(parser, offset, byteCount))
            return fail(parser, "tile/strip lies outside the file");
        if (compression != 7)
            continue;

        JPEGFrame jpeg;
        if (!parseJPEGFrame(parser, offset, byteCount, &jpeg))
            return false;
        if (jpeg.kind != JPEG_LOSSLESS)
            continue;
        uint64_t segment = i % segmentsPerPlane;
        uint64_t segmentWidth = tiled ? tileWidth : width;
        uint64_t segmentHeight;
        if (tiled) {
            segmentHeight = tileLength;
        } else {
            uint64_t row = segment * rowsPerStrip;
            segmentHeight = height - row < rowsPerStrip ? height - row : rowsPerStrip;
        }
        uint64_t expectedSamples, pixels;
        if (!multiply64(segmentWidth, segmentHeight, &pixels) ||
            !multiply64(pixels, separate ? 1 : samples, &expectedSamples) ||
            !validateJPEGDescription(parser, &jpeg, expectedSamples, samples, separate))
            return false;
    }
    return true;
}

static bool validateImageIFD(DNGParser *parser, const DNGField *widthField, const DNGField *heightField,
                             const DNGField *bits, const DNGField *compressionField,
                             const DNGField *stripOffsets, const DNGField *samplesField,
                             const DNGField *rowsField, const DNGField *stripCounts,
                             const DNGField *planarField, const DNGField *tileWidthField,
                             const DNGField *tileLengthField, const DNGField *tileOffsets,
                             const DNGField *tileCounts)
{
    bool hasStrips = stripOffsets->present || stripCounts->present;
    bool hasTiles = tileOffsets->present || tileCounts->present;
    if (!hasStrips && !hasTiles)
        return true;
    if (hasStrips && hasTiles)
        return fail(parser, "DNG IFD mixes tiles and strips");

    uint32_t width, height, samples, compression, planar, maxBits;
    if (!widthField->present || !heightField->present ||
        !scalarValue(parser, widthField, 0, &width) || !scalarValue(parser, heightField, 0, &height) ||
        !scalarValue(parser, samplesField, 1, &samples) ||
        !scalarValue(parser, compressionField, 1, &compression) ||
        !scalarValue(parser, planarField, 1, &planar))
        return fail(parser, "invalid DNG image scalar field");
    if (width == 0 || height == 0 || width > IIOPLUS_MAX_DIMENSION || height > IIOPLUS_MAX_DIMENSION)
        return fail(parser, "DNG dimensions are outside the supported range");
    if (samples == 0 || samples > 4 || (planar != 1 && planar != 2))
        return fail(parser, "invalid DNG sample layout");
    if (!validateBits(parser, bits, samples, &maxBits))
        return false;

    uint64_t pixels, decoded, bytesPerSample = (maxBits + 7) / 8;
    if (!multiply64(width, height, &pixels) || !multiply64(pixels, samples, &decoded) ||
        !multiply64(decoded, bytesPerSample, &decoded) || decoded > IIOPLUS_MAX_DECODED_BYTES)
        return fail(parser, "DNG decoded size exceeds the process limit");

    uint32_t tileWidth = 0, tileLength = 0, rows = height;
    if (hasTiles) {
        if (!scalarValue(parser, tileWidthField, 0, &tileWidth) ||
            !scalarValue(parser, tileLengthField, 0, &tileLength) || tileWidth == 0 || tileLength == 0 ||
            tileWidth > IIOPLUS_MAX_DIMENSION || tileLength > IIOPLUS_MAX_DIMENSION)
            return fail(parser, "invalid DNG tile dimensions");
    } else if (rowsField->present && (!scalarValue(parser, rowsField, 0, &rows) || rows == 0)) {
        return fail(parser, "invalid RowsPerStrip");
    }
    if (!validateStorage(parser, width, height, samples, compression, planar,
                         hasTiles ? tileOffsets : stripOffsets, hasTiles ? tileCounts : stripCounts,
                         hasTiles, tileWidth, tileLength, rows))
        return false;
    parser->imageIFDs++;
    return true;
}

static bool parseIFD(DNGParser *parser, uint32_t offset)
{
    if (!markVisited(parser, offset))
        return false;
    uint8_t countBytes[2];
    if (!readBytes(parser, offset, countBytes, sizeof countBytes))
        return fail(parser, "DNG image directory lies outside the file");
    uint16_t count = decode16(parser, countBytes);
    if (count == 0 || count > DNG_MAX_IFD_ENTRIES)
        return fail(parser, "invalid DNG image-directory entry count");
    size_t entriesBytes, entriesOffset, nextOffsetPosition, directoryEnd;
    if (!multiplySize(count, 12, &entriesBytes) || !addSize(offset, 2, &entriesOffset) ||
        !addSize(entriesOffset, entriesBytes, &nextOffsetPosition) ||
        !addSize(nextOffsetPosition, 4, &directoryEnd) || directoryEnd > parser->size)
        return fail(parser, "DNG image directory is truncated");

    DNGField width = { 0 }, height = { 0 }, bits = { 0 }, compression = { 0 }, photometric = { 0 };
    DNGField stripOffsets = { 0 }, samples = { 0 }, rows = { 0 }, stripCounts = { 0 }, planar = { 0 };
    DNGField tileWidth = { 0 }, tileLength = { 0 }, tileOffsets = { 0 }, tileCounts = { 0 };
    DNGField subIFDs = { 0 }, version = { 0 };
    for (uint16_t i = 0; i < count; i++) {
        uint8_t entry[12];
        if (!readBytes(parser, entriesOffset + (size_t)i * 12, entry, sizeof entry))
            return fail(parser, "DNG image-directory entry is truncated");
        uint16_t tag = decode16(parser, entry);
        uint16_t type = decode16(parser, entry + 2);
        uint32_t valueCount = decode32(parser, entry + 4);
        DNGField *field = fieldForTag(tag, &width, &height, &bits, &compression, &photometric,
                                      &stripOffsets, &samples, &rows, &stripCounts, &planar,
                                      &tileWidth, &tileLength, &tileOffsets, &tileCounts, &subIFDs, &version);
        /* Only the tags the guard reads are checked: TIFF readers skip entries of unknown type,
         * and private or maker tags the guard never reads should not make a file unreadable. */
        if (!field)
            continue;
        if (!validateEntryPayload(parser, type, valueCount, entry + 8) ||
            !rememberField(parser, field, type, valueCount, entry + 8, tag))
            return false;
    }

    if (offset == parser->firstIFD) {
        uint32_t major;
        if (version.type != TIFF_TYPE_BYTE || version.count != 4 || !fieldValue(parser, &version, 0, &major) ||
            major != 1)
            return fail(parser, "missing or unsupported DNGVersion");
        parser->hasDNGVersion = true;
    }
    if (!validateImageIFD(parser, &width, &height, &bits, &compression, &stripOffsets, &samples, &rows,
                          &stripCounts, &planar, &tileWidth, &tileLength, &tileOffsets, &tileCounts))
        return false;

    if (subIFDs.present) {
        if ((subIFDs.type != TIFF_TYPE_LONG && subIFDs.type != TIFF_TYPE_IFD) ||
            subIFDs.count > DNG_MAX_IFDS)
            return fail(parser, "invalid SubIFDs field");
        for (uint32_t i = 0; i < subIFDs.count; i++) {
            uint32_t child;
            if (!fieldValue(parser, &subIFDs, i, &child) || !queueIFD(parser, child))
                return false;
        }
    }
    uint8_t nextBytes[4];
    if (!readBytes(parser, nextOffsetPosition, nextBytes, sizeof nextBytes) ||
        !queueIFD(parser, decode32(parser, nextBytes)))
        return false;
    return true;
}

bool IIOPlusValidateDNG(size_t fileSize, IIOPlusDNGReadFunction readFunction, void *context,
                        char *reason, size_t reasonSize)
{
    DNGParser parser = {
        .size = fileSize,
        .read = readFunction,
        .context = context,
        .reason = reason,
        .reasonSize = reasonSize,
    };
    if (reason && reasonSize)
        reason[0] = '\0';
    if (!readFunction || fileSize < 14 || fileSize > IIOPLUS_MAX_INPUT_BYTES)
        return fail(&parser, "DNG file size is outside the process limit");
    uint8_t header[8];
    if (!readBytes(&parser, 0, header, sizeof header))
        return fail(&parser, "cannot read DNG header");
    if (header[0] == 'I' && header[1] == 'I')
        parser.littleEndian = true;
    else if (header[0] != 'M' || header[1] != 'M')
        return fail(&parser, "DNG has no TIFF byte-order marker");
    if (decode16(&parser, header + 2) != 42)
        return fail(&parser, "DNG is not classic TIFF");
    parser.firstIFD = decode32(&parser, header + 4);
    if (!queueIFD(&parser, parser.firstIFD) || parser.firstIFD == 0)
        return fail(&parser, "DNG has no root image directory");
    while (parser.next < parser.queued)
        if (!parseIFD(&parser, parser.queue[parser.next++]))
            return false;
    if (!parser.hasDNGVersion || parser.imageIFDs == 0)
        return fail(&parser, "DNG has no validated image data");
    return true;
}
