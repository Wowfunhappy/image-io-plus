#include "Identify.h"

#include <string.h>

static uint32_t readBE32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

bool IIOPlusIdentifyWebP(const uint8_t *header, size_t length)
{
    return header && length >= 12 && memcmp(header, "RIFF", 4) == 0 && memcmp(header + 8, "WEBP", 4) == 0;
}

/* "qoif", then a 14-byte header's channel count (3 or 4) and colour space (0 or 1) when present. */
bool IIOPlusIdentifyQOI(const uint8_t *header, size_t length)
{
    if (!header || length < 4 || memcmp(header, "qoif", 4) != 0)
        return false;
    return length < 14 || ((header[12] == 3 || header[12] == 4) && header[13] <= 1);
}

bool IIOPlusIdentifyJXL(const uint8_t *header, size_t length)
{
    static const uint8_t container[12] = { 0, 0, 0, 0x0c, 'J', 'X', 'L', ' ', 0x0d, 0x0a, 0x87, 0x0a };
    if (!header)
        return false;
    if (length >= 2 && header[0] == 0xff && header[1] == 0x0a)
        return true;
    return length >= sizeof container && memcmp(header, container, sizeof container) == 0;
}

static IIOPlusISOBMFFKind classifyBrand(uint32_t brand)
{
    switch (brand) {
    case FOURCC('a', 'v', 'i', 'f'):
    case FOURCC('a', 'v', 'i', 's'):
        return IIOPlusISOBMFFAVIF;
    case FOURCC('h', 'e', 'i', 'c'):
    case FOURCC('h', 'e', 'i', 'x'):
    case FOURCC('h', 'e', 'i', 'm'):
    case FOURCC('h', 'e', 'i', 's'):
    case FOURCC('h', 'e', 'v', 'c'):
    case FOURCC('h', 'e', 'v', 'x'):
    case FOURCC('h', 'e', 'v', 'm'):
    case FOURCC('h', 'e', 'v', 's'):
        return IIOPlusISOBMFFHEIC;
    case FOURCC('m', 'i', 'f', '1'):
    case FOURCC('m', 's', 'f', '1'):
    case FOURCC('m', 'i', 'a', 'f'):
        return IIOPlusISOBMFFHEIF;
    default:
        return IIOPlusISOBMFFNone;
    }
}

IIOPlusISOBMFFKind IIOPlusClassifyISOBMFF(const uint8_t *header, size_t length)
{
    if (!header || length < 12)
        return IIOPlusISOBMFFNone;
    uint32_t boxSize = readBE32(header);
    if (readBE32(header + 4) != FOURCC('f', 't', 'y', 'p') || boxSize < 16 || boxSize % 4 != 0)
        return IIOPlusISOBMFFNone;
    IIOPlusISOBMFFKind kind = classifyBrand(readBE32(header + 8));
    if (kind == IIOPlusISOBMFFAVIF || kind == IIOPlusISOBMFFHEIC)
        return kind;
    size_t end = boxSize < length ? boxSize : length;
    bool heif = kind == IIOPlusISOBMFFHEIF;
    for (size_t offset = 16; offset + 4 <= end; offset += 4) {
        IIOPlusISOBMFFKind compatible = classifyBrand(readBE32(header + offset));
        if (compatible == IIOPlusISOBMFFAVIF || compatible == IIOPlusISOBMFFHEIC)
            return compatible;
        heif |= compatible == IIOPlusISOBMFFHEIF;
    }
    return heif ? IIOPlusISOBMFFHEIF : IIOPlusISOBMFFNone;
}

bool IIOPlusIdentifyAVIF(const uint8_t *header, size_t length)
{
    return IIOPlusClassifyISOBMFF(header, length) == IIOPlusISOBMFFAVIF;
}

bool IIOPlusIdentifyHEIC(const uint8_t *header, size_t length)
{
    return IIOPlusClassifyISOBMFF(header, length) == IIOPlusISOBMFFHEIC;
}

bool IIOPlusIdentifySGI(const uint8_t *header, size_t length)
{
    return length >= 6 && header[0] == 1 && header[1] == 0xda && header[2] <= 1 &&
           (header[3] == 1 || header[3] == 2) && header[4] == 0 &&
           header[5] >= 1 && header[5] <= 3;
}

bool IIOPlusIdentifyPSD(const uint8_t *header, size_t length)
{
    return length >= 6 && memcmp(header, "8BPS", 4) == 0 && header[4] == 0 && header[5] == 1;
}

/* As Apple's MPO identify: a JPEG starting with an APPn segment. */
bool IIOPlusIdentifyMPO(const uint8_t *header, size_t length)
{
    return length >= 4 && header[0] == 0xff && header[1] == 0xd8 && header[2] == 0xff && (header[3] & 0xf0) == 0xe0;
}

bool IIOPlusIdentifyHEIF(const uint8_t *header, size_t length)
{
    return IIOPlusClassifyISOBMFF(header, length) == IIOPlusISOBMFFHEIF;
}
