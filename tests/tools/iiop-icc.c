/*
 * Generated ICC rebuilder regression and compatibility test.
 * Build (once per architecture):
 *   clang -std=gnu11 -arch ARCH -mmacosx-version-min=10.9 -Isrc/Common \
 *     tests/tools/iiop-icc.c src/Common/ICCProfile.c -framework ApplicationServices \
 *     -framework CoreFoundation -o build/iiop-icc-ARCH
 */
#include "ICCProfile.h"

#include <ApplicationServices/ApplicationServices.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static CFDataRef readFile(const char *path)
{
    int fd = open(path, O_RDONLY);
    struct stat status;
    if (fd < 0 || fstat(fd, &status) || status.st_size <= 0 || status.st_size > (32 << 20)) {
        if (fd >= 0) close(fd);
        return NULL;
    }
    uint8_t *bytes = malloc((size_t)status.st_size);
    size_t done = 0;
    while (bytes && done < (size_t)status.st_size) {
        ssize_t n = read(fd, bytes + done, (size_t)status.st_size - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    close(fd);
    CFDataRef data = done == (size_t)status.st_size ?
        CFDataCreate(kCFAllocatorDefault, bytes, (CFIndex)done) : NULL;
    free(bytes);
    return data;
}

static bool constructorsAccept(CFDataRef data)
{
    CFErrorRef error = NULL;
    ColorSyncProfileRef profile = ColorSyncProfileCreate(data, &error);
    CGColorSpaceRef space = CGColorSpaceCreateWithICCProfile(data);
    if (error) CFRelease(error);
    if (profile) CFRelease(profile);
    if (space) CGColorSpaceRelease(space);
    return profile && space;
}

static bool rejectMutation(CFDataRef original, void (*mutate)(uint8_t *, size_t), const char *name)
{
    size_t length = (size_t)CFDataGetLength(original);
    uint8_t *bytes = malloc(length);
    memcpy(bytes, CFDataGetBytePtr(original), length);
    mutate(bytes, length);
    CFDataRef bad = CFDataCreate(kCFAllocatorDefault, bytes, (CFIndex)length);
    free(bytes);
    char reason[192];
    CFDataRef clean = IIOPlusICCSanitize(bad, NULL, reason, sizeof reason);
    CFRelease(bad);
    if (clean) {
        fprintf(stderr, "selftest %s unexpectedly accepted\n", name);
        CFRelease(clean);
        return false;
    }
    return true;
}

static void badLength(uint8_t *p, size_t n) { (void)n; put32(p, 0xffffffffu); }
static void badTagCount(uint8_t *p, size_t n) { (void)n; put32(p + 128, 0xffffffffu); }
static void badTagOffset(uint8_t *p, size_t n) { (void)n; put32(p + 136, 0xfffffffcu); }
static void badTagSize(uint8_t *p, size_t n) { (void)n; put32(p + 140, 0xffffffffu); }
static void duplicateSignature(uint8_t *p, size_t n)
{
    (void)n;
    if (be32(p + 128) > 1)
        memcpy(p + 144, p + 132, 4);
    else
        put32(p + 128, 0xffffffffu);
}

static bool selftest(CFDataRef seed)
{
    return rejectMutation(seed, badLength, "declared-length") &&
           rejectMutation(seed, badTagCount, "tag-count") &&
           rejectMutation(seed, badTagOffset, "tag-offset") &&
           rejectMutation(seed, badTagSize, "tag-size") &&
           rejectMutation(seed, duplicateSignature, "duplicate-tag");
}

static uint32_t random32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *state = x;
}

static bool mutateProfiles(CFDataRef seed, unsigned count)
{
    size_t length = (size_t)CFDataGetLength(seed);
    const uint8_t *source = CFDataGetBytePtr(seed);
    uint8_t *bytes = malloc(length);
    if (!bytes)
        return false;
    uint32_t state = 0x4943432bu;
    for (unsigned i = 0; i < count; i++) {
        memcpy(bytes, source, length);
        unsigned changes = 1 + random32(&state) % 12;
        size_t positions[12];
        uint8_t masks[12];
        for (unsigned j = 0; j < changes; j++) {
            positions[j] = random32(&state) % length;
            masks[j] = (uint8_t)(1u << (random32(&state) & 7));
            bytes[positions[j]] ^= masks[j];
        }
        CFDataRef input = CFDataCreate(kCFAllocatorDefault, bytes, (CFIndex)length);
        CFDataRef clean = IIOPlusICCSanitize(input, NULL, NULL, 0);
        CFRelease(input);
        if (clean) {
            if (!constructorsAccept(clean)) {
                fprintf(stderr, "accepted mutation %u rebuilt to an unusable profile\n", i);
                for (unsigned j = 0; j < changes; j++)
                    fprintf(stderr, "  offset %zu xor 0x%02x\n", positions[j], masks[j]);
                CFRelease(clean);
                free(bytes);
                return false;
            }
            CFRelease(clean);
        }
    }
    free(bytes);
    return true;
}

static bool checkFile(const char *path, CFDataRef *firstGood)
{
    CFDataRef data = readFile(path);
    if (!data) {
        fprintf(stderr, "%s: cannot read\n", path);
        return false;
    }
    IIOPlusICCColorSpace color;
    char reason[192];
    CFDataRef clean = IIOPlusICCSanitize(data, &color, reason, sizeof reason);
    bool originalWorks = constructorsAccept(data);
    bool okay = clean && constructorsAccept(clean);
    if (!okay)
        fprintf(stderr, "%s: rebuild failed (%s; original constructors=%d)\n",
                path, reason[0] ? reason : "rebuilt profile rejected", originalWorks);
    else
        printf("OK %s (%ld -> %ld bytes, color=%d)\n", path,
               CFDataGetLength(data), CFDataGetLength(clean), color);
    if (okay && firstGood && !*firstGood)
        *firstGood = CFRetain(data);
    if (clean) CFRelease(clean);
    CFRelease(data);
    return okay;
}

int main(int argc, char **argv)
{
    unsigned mutations = 0;
    int first = 1;
    if (argc > 2 && strcmp(argv[1], "--mutate") == 0) {
        mutations = (unsigned)strtoul(argv[2], NULL, 10);
        first = 3;
    }
    if (first == argc) {
        fprintf(stderr, "usage: %s [--mutate COUNT] profile.icc...\n", argv[0]);
        return 2;
    }
    bool okay = true;
    CFDataRef seed = NULL;
    for (int i = first; i < argc; i++)
        okay &= checkFile(argv[i], &seed);
    if (seed) {
        okay &= selftest(seed);
        if (mutations)
            okay &= mutateProfiles(seed, mutations);
        CFRelease(seed);
    }
    if (okay)
        printf("ICC tests passed%s\n", mutations ? " with deterministic mutations" : "");
    return okay ? 0 : 1;
}
