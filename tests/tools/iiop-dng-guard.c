/*
 * Standalone DNG-guard regression tool.
 *
 * Build from the repository root:
 *   toolchain/build/clang/bin/clang -std=gnu11 -arch x86_64 -mmacosx-version-min=10.9 \
 *     -Isrc/ImageIOPlus tests/tools/iiop-dng-guard.c src/ImageIOPlus/DNGGuard.c -o build/iiop-dng-guard
 *
 * With no arguments it runs synthetic structural/CVE tests. With paths, it validates each DNG.
 */
#include "DNGGuard.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct MemorySource {
    const uint8_t *bytes;
    size_t size;
} MemorySource;

static size_t readMemory(void *context, void *buffer, size_t offset, size_t count)
{
    MemorySource *source = context;
    if (offset > source->size || count > source->size - offset)
        return 0;
    memcpy(buffer, source->bytes + offset, count);
    return count;
}

static size_t readFile(void *context, void *buffer, size_t offset, size_t count)
{
    FILE *file = context;
    if (fseeko(file, (off_t)offset, SEEK_SET) != 0)
        return 0;
    return fread(buffer, 1, count, file);
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void entry(uint8_t *p, uint16_t tag, uint16_t type, uint32_t count, uint32_t value)
{
    put16(p, tag);
    put16(p + 2, type);
    put32(p + 4, count);
    put32(p + 8, value);
}

enum { TEST_ENTRIES = 12, TEST_JPEG_OFFSET = 8 + 2 + TEST_ENTRIES * 12 + 4 };

static size_t makeDNG(uint8_t bytes[512], uint32_t width, uint32_t height, uint16_t bits,
                      uint16_t samples, uint16_t jpegWidth, uint16_t jpegHeight, uint8_t components)
{
    memset(bytes, 0, 512);
    bytes[0] = 'I';
    bytes[1] = 'I';
    put16(bytes + 2, 42);
    put32(bytes + 4, 8);
    put16(bytes + 8, TEST_ENTRIES);
    uint8_t *p = bytes + 10;
    entry(p, 256, 4, 1, width); p += 12;
    entry(p, 257, 4, 1, height); p += 12;
    entry(p, 258, 3, 1, bits); p += 12;
    entry(p, 259, 3, 1, 7); p += 12;
    entry(p, 262, 3, 1, 1); p += 12;
    entry(p, 273, 4, 1, TEST_JPEG_OFFSET); p += 12;
    entry(p, 277, 3, 1, samples); p += 12;
    entry(p, 278, 4, 1, height); p += 12;
    uint16_t jpegLength = (uint16_t)(8 + 3 * components);
    uint32_t jpegBytes = 6 + jpegLength;
    entry(p, 279, 4, 1, jpegBytes); p += 12;
    entry(p, 284, 3, 1, 1); p += 12;
    entry(p, 50706, 1, 4, 1); p += 12;
    entry(p, 65000, 7, 4, 0); p += 12; /* a private tag the guard does not read */
    put32(p, 0);

    p = bytes + TEST_JPEG_OFFSET;
    *p++ = 0xff; *p++ = 0xd8;
    *p++ = 0xff; *p++ = 0xc3;
    *p++ = (uint8_t)(jpegLength >> 8); *p++ = (uint8_t)jpegLength;
    *p++ = (uint8_t)bits;
    *p++ = (uint8_t)(jpegHeight >> 8); *p++ = (uint8_t)jpegHeight;
    *p++ = (uint8_t)(jpegWidth >> 8); *p++ = (uint8_t)jpegWidth;
    *p++ = components;
    for (uint8_t i = 0; i < components; i++) {
        *p++ = (uint8_t)(i + 1);
        *p++ = 0x11;
        *p++ = 0;
    }
    *p++ = 0xff; *p++ = 0xd9;
    return (size_t)(p - bytes);
}

static bool validateMemory(const uint8_t *bytes, size_t size, char reason[192])
{
    MemorySource source = { bytes, size };
    return IIOPlusValidateDNG(size, readMemory, &source, reason, 192);
}

static int check(const char *name, bool expected, uint8_t bytes[512], size_t size)
{
    char reason[192];
    bool actual = validateMemory(bytes, size, reason);
    if (actual == expected) {
        printf("PASS %s%s%s\n", name, actual ? "" : ": ", actual ? "" : reason);
        return 0;
    }
    fprintf(stderr, "FAIL %s: expected %s, got %s%s%s\n", name, expected ? "accept" : "reject",
            actual ? "accept" : "reject", actual ? "" : ": ", actual ? "" : reason);
    return 1;
}

static int selfTest(void)
{
    uint8_t bytes[512];
    int failures = 0;
    size_t size = makeDNG(bytes, 2, 2, 16, 1, 2, 2, 1);
    failures += check("matching lossless JPEG", true, bytes, size);

    size = makeDNG(bytes, 2, 2, 16, 1, 1, 2, 2);
    failures += check("legal component rearrangement", true, bytes, size);

    size = makeDNG(bytes, 2, 2, 16, 2, 4, 2, 1);
    failures += check("CVE-2025-43300 SamplesPerPixel=2/components=1", false, bytes, size);

    size = makeDNG(bytes, 2, 2, 16, 1, 1, 2, 1);
    failures += check("mismatched total sample count", false, bytes, size);

    size = makeDNG(bytes, 2, 2, 16, 1, 2, 2, 1);
    put32(bytes + 10 + 5 * 12 + 8, (uint32_t)size);
    failures += check("out-of-file strip", false, bytes, size);

    size = makeDNG(bytes, 0, 2, 16, 1, 2, 2, 1);
    failures += check("zero width", false, bytes, size);

    size = makeDNG(bytes, 2, 2, 33, 1, 2, 2, 1);
    failures += check("oversized bit depth", false, bytes, size);

    /* Unknown field types and zero counts are skipped in tags the guard does not read. */
    size = makeDNG(bytes, 2, 2, 16, 1, 2, 2, 1);
    put16(bytes + 10 + 11 * 12 + 2, 99);
    failures += check("private tag of unknown type", true, bytes, size);
    put16(bytes + 10 + 11 * 12 + 2, 7);
    put32(bytes + 10 + 11 * 12 + 4, 0);
    failures += check("private tag with zero count", true, bytes, size);

    /* The strip ends inside a run of 0xff fill bytes; the frame header after it is outside the
     * strip and must not be the one validated. */
    size = makeDNG(bytes, 2, 2, 16, 1, 2, 2, 1);
    memmove(bytes + TEST_JPEG_OFFSET + 5, bytes + TEST_JPEG_OFFSET + 2, size - TEST_JPEG_OFFSET - 2);
    memset(bytes + TEST_JPEG_OFFSET + 2, 0xff, 3);
    size += 3;
    put32(bytes + 10 + 8 * 12 + 8, 5);
    failures += check("strip ending in marker fill bytes", false, bytes, size);
    return failures ? 1 : 0;
}

static uint32_t random32(uint32_t *state)
{
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    return *state = value;
}

static int fuzz(unsigned long count)
{
    uint32_t state = 0x43300u;
    for (unsigned long iteration = 0; iteration < count; iteration++) {
        uint8_t bytes[512];
        size_t size = makeDNG(bytes, 2, 2, 16, 1, 2, 2, 1);
        unsigned changes = random32(&state) % 6 + 1;
        for (unsigned change = 0; change < changes && size; change++) {
            uint32_t operation = random32(&state) % 4;
            size_t at = random32(&state) % size;
            if (operation < 2) {
                bytes[at] = (uint8_t)random32(&state);
            } else if (operation == 2 && size < sizeof bytes) {
                size_t amount = random32(&state) % 16 + 1;
                if (amount > sizeof bytes - size)
                    amount = sizeof bytes - size;
                memmove(bytes + at + amount, bytes + at, size - at);
                for (size_t i = 0; i < amount; i++)
                    bytes[at + i] = (uint8_t)random32(&state);
                size += amount;
            } else if (operation == 3) {
                size = at;
            }
        }
        char reason[192];
        (void)validateMemory(bytes, size, reason);
    }
    printf("PASS %lu deterministic mutations\n", count);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return selfTest();
    if (argc == 3 && strcmp(argv[1], "--fuzz") == 0)
        return fuzz(strtoul(argv[2], NULL, 10));
    int failures = 0;
    for (int i = 1; i < argc; i++) {
        struct stat st;
        FILE *file = fopen(argv[i], "rb");
        if (!file || fstat(fileno(file), &st) != 0 || st.st_size < 0) {
            fprintf(stderr, "ERROR %s: cannot open\n", argv[i]);
            if (file)
                fclose(file);
            failures++;
            continue;
        }
        char reason[192];
        bool valid = IIOPlusValidateDNG((size_t)st.st_size, readFile, file, reason, sizeof reason);
        fclose(file);
        printf("%s %s%s%s\n", valid ? "ACCEPT" : "REJECT", argv[i], valid ? "" : ": ",
               valid ? "" : reason);
        failures += !valid;
    }
    return failures ? 1 : 0;
}
