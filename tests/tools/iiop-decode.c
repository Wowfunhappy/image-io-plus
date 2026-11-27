/*
 * iiop-decode FILE...
 * For each file: the source type and image count, then per image its size, a few properties, the
 * time to render it, and an FNV-1a hash of its pixels drawn into an 8-bit sRGB RGBA bitmap.
 * Options: -p prints the full property dictionary of each image; -o DIR writes each rendered image
 * as PNG into DIR (through ImageIO's PNG destination); -t SIZE also writes a thumbnail of at most
 * SIZE pixels (CGImageSourceCreateThumbnailAtIndex) and -c also writes the image's middle third
 * (CGImageCreateWithImageInRect), both into DIR. -v also prints each image's pixel layout (bits per
 * pixel, bytes per row, bitmap info) and colour space (model, components, profile description).
 */
#include <ApplicationServices/ApplicationServices.h>
#include <getopt.h>
#include <libgen.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *cstr(CFStringRef s, char *buffer, size_t size)
{
    if (!s || !CFStringGetCString(s, buffer, (CFIndex)size, kCFStringEncodingUTF8))
        snprintf(buffer, size, "(null)");
    return buffer;
}

static long number(CFDictionaryRef d, CFStringRef key)
{
    long v = -1;
    CFNumberRef n = d ? CFDictionaryGetValue(d, key) : NULL;
    if (n && CFGetTypeID(n) == CFNumberGetTypeID())
        CFNumberGetValue(n, kCFNumberLongType, &v);
    return v;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* The ASCII text of an ICC profile's 'desc' tag (v2 textDescriptionType), or nothing. */
static void profileDescription(const uint8_t *p, size_t length, char *out, size_t size)
{
    if (length < 132)
        return;
    uint32_t count = be32(p + 128);
    for (uint32_t i = 0; i < count && 132 + (size_t)(i + 1) * 12 <= length; i++) {
        const uint8_t *entry = p + 132 + i * 12;
        uint32_t offset = be32(entry + 4), tagSize = be32(entry + 8);
        if (be32(entry) != 0x64657363 || offset > length || tagSize > length - offset || tagSize < 12)
            continue;
        if (be32(p + offset) != 0x64657363)
            return; /* v4 multiLocalizedUnicodeType: not decoded here */
        uint32_t n = be32(p + offset + 8);
        if (n > tagSize - 12) n = tagSize - 12;
        if (n >= size) n = (uint32_t)size - 1;
        memcpy(out, p + offset + 12, n);
        out[n] = 0;
        return;
    }
}

static double seconds(uint64_t ticks)
{
    mach_timebase_info_data_t t;
    mach_timebase_info(&t);
    return (double)ticks * t.numer / t.denom / 1e9;
}

static void writePNG(CGImageRef image, const char *dir, const char *file, size_t index)
{
    char path[2048], name[1024];
    strlcpy(name, file, sizeof name);
    snprintf(path, sizeof path, "%s/%s.%zu.png", dir, basename(name), index);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageDestinationRef destination = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
    if (destination) {
        CGImageDestinationAddImage(destination, image, NULL);
        if (!CGImageDestinationFinalize(destination))
            printf("    write %s FAILED\n", path);
        CFRelease(destination);
    }
    CFRelease(url);
}

int main(int argc, char **argv)
{
    bool printProperties = false, crop = false, verbose = false;
    const char *outputDir = NULL;
    int option, thumbnail = 0;
    while ((option = getopt(argc, argv, "po:t:cv")) != -1) {
        if (option == 'p') printProperties = true;
        else if (option == 'v') verbose = true;
        else if (option == 'o') outputDir = optarg;
        else if (option == 't') thumbnail = atoi(optarg);
        else if (option == 'c') crop = true;
        else return 2;
    }
    int failures = 0;
    for (int i = optind; i < argc; i++) {
        char buffer[512];
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[i], (CFIndex)strlen(argv[i]), false);
        CGImageSourceRef source = CGImageSourceCreateWithURL(url, NULL);
        CFRelease(url);
        if (!source) {
            printf("%s: no source\n", argv[i]);
            failures++;
            continue;
        }
        size_t count = CGImageSourceGetCount(source);
        printf("%s: type=%s count=%zu status=%d\n", argv[i], cstr(CGImageSourceGetType(source), buffer, sizeof buffer),
               count, (int)CGImageSourceGetStatus(source));
        if (count == 0)
            failures++;
        for (size_t index = 0; index < count; index++) {
            CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, index, NULL);
            uint64_t start = mach_absolute_time();
            CGImageRef image = CGImageSourceCreateImageAtIndex(source, index, NULL);
            if (!image) {
                printf("  [%zu] no image\n", index);
                failures++;
                if (properties) CFRelease(properties);
                continue;
            }
            size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
            uint8_t *pixels = calloc(w * h, 4);
            CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGContextRef context = CGBitmapContextCreate(pixels, w, h, 8, w * 4, srgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
            CGContextDrawImage(context, CGRectMake(0, 0, w, h), image);
            double elapsed = seconds(mach_absolute_time() - start);
            uint64_t hash = 1469598103934665603ull;
            for (size_t b = 0; b < w * h * 4; b++)
                hash = (hash ^ pixels[b]) * 1099511628211ull;
            CFDictionaryRef gif = properties ? CFDictionaryGetValue(properties, kCGImagePropertyGIFDictionary) : NULL;
            double delay = -1;
            CFNumberRef d = gif ? CFDictionaryGetValue(gif, kCGImagePropertyGIFDelayTime) : NULL;
            if (d) CFNumberGetValue(d, kCFNumberDoubleType, &delay);
            printf("  [%zu] %zux%zu bpc=%zu alpha=%d props=%ldx%ld depth=%ld orient=%ld delay=%.3f hash=%016llx %.1fms\n",
                   index, w, h, CGImageGetBitsPerComponent(image), (int)CGImageGetAlphaInfo(image),
                   number(properties, kCGImagePropertyPixelWidth), number(properties, kCGImagePropertyPixelHeight),
                   number(properties, kCGImagePropertyDepth), number(properties, kCGImagePropertyOrientation),
                   delay, (unsigned long long)hash, elapsed * 1000);
            if (verbose) {
                CGColorSpaceRef space = CGImageGetColorSpace(image);
                CFDataRef icc = space ? CGColorSpaceCopyICCProfile(space) : NULL;
                char description[64] = "";
                if (icc)
                    profileDescription(CFDataGetBytePtr(icc), (size_t)CFDataGetLength(icc), description, sizeof description);
                printf("    layout bpp=%zu rowbytes=%zu bitmapinfo=0x%x space=model%d/%zu icc=%ld \"%s\"\n",
                       CGImageGetBitsPerPixel(image), CGImageGetBytesPerRow(image), (unsigned)CGImageGetBitmapInfo(image),
                       space ? (int)CGColorSpaceGetModel(space) : -1, space ? CGColorSpaceGetNumberOfComponents(space) : 0,
                       icc ? (long)CFDataGetLength(icc) : -1L, description);
                if (icc) CFRelease(icc);
            }
            if (printProperties && properties)
                CFShow(properties);
            if (outputDir)
                writePNG(image, outputDir, argv[i], index);
            if (outputDir && crop) {
                CGImageRef middle = CGImageCreateWithImageInRect(image, CGRectMake(w / 3, h / 3, w / 3 + 1, h / 3 + 1));
                if (middle) {
                    writePNG(middle, outputDir, argv[i], 1000 + index);
                    CGImageRelease(middle);
                }
            }
            if (outputDir && thumbnail) {
                int size = thumbnail;
                CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &size);
                const void *keys[] = { kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceThumbnailMaxPixelSize };
                const void *values[] = { kCFBooleanTrue, n };
                CFDictionaryRef options = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
                CGImageRef thumb = CGImageSourceCreateThumbnailAtIndex(source, index, options);
                if (thumb) {
                    writePNG(thumb, outputDir, argv[i], 2000 + index);
                    CGImageRelease(thumb);
                } else {
                    printf("    no thumbnail\n");
                }
                CFRelease(options);
                CFRelease(n);
            }
            CGContextRelease(context);
            CGColorSpaceRelease(srgb);
            free(pixels);
            CGImageRelease(image);
            if (properties) CFRelease(properties);
        }
        CFRelease(source);
    }
    return failures ? 1 : 0;
}
