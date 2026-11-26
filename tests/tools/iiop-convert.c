/*
 * iiop-convert [-f] [-q QUALITY] [-r ORIENTATION] INPUT UTI OUTPUT
 * Re-encodes image 0 of INPUT as UTI through CGImageDestination (QUALITY 0...1 sets
 * kCGImageDestinationLossyCompressionQuality; ORIENTATION 1-8 sets kCGImagePropertyOrientation;
 * -f decodes INPUT with kCGImageSourceShouldAllowFloat).
 */
#include <ApplicationServices/ApplicationServices.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    double quality = -1;
    int orientation = 0, option;
    bool allowFloat = false;
    while ((option = getopt(argc, argv, "fq:r:")) != -1) {
        if (option == 'f') allowFloat = true;
        else if (option == 'q') quality = atof(optarg);
        else if (option == 'r') orientation = atoi(optarg);
        else return 2;
    }
    if (argc - optind != 3) {
        fprintf(stderr, "usage: iiop-convert [-q quality] [-r orientation] input uti output\n");
        return 2;
    }
    const char *input = argv[optind], *output = argv[optind + 2];
    CFStringRef type = CFStringCreateWithCString(NULL, argv[optind + 1], kCFStringEncodingUTF8);
    CFURLRef inURL = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)input, (CFIndex)strlen(input), false);
    CFURLRef outURL = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)output, (CFIndex)strlen(output), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(inURL, NULL);
    const void *keys[] = { kCGImageSourceShouldAllowFloat };
    const void *values[] = { kCFBooleanTrue };
    CFDictionaryRef decodeOptions = allowFloat ? CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks) : NULL;
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, decodeOptions) : NULL;
    if (!image) {
        fprintf(stderr, "%s: cannot read\n", input);
        return 1;
    }
    CGImageDestinationRef destination = CGImageDestinationCreateWithURL(outURL, type, 1, NULL);
    if (!destination) {
        fprintf(stderr, "no destination for %s\n", argv[optind + 1]);
        return 1;
    }
    CFMutableDictionaryRef properties = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (quality >= 0) {
        CFNumberRef q = CFNumberCreate(NULL, kCFNumberDoubleType, &quality);
        CFDictionarySetValue(properties, kCGImageDestinationLossyCompressionQuality, q);
        CFRelease(q);
    }
    if (orientation) {
        CFNumberRef o = CFNumberCreate(NULL, kCFNumberIntType, &orientation);
        CFDictionarySetValue(properties, kCGImagePropertyOrientation, o);
        CFRelease(o);
    }
    CGImageDestinationAddImage(destination, image, properties);
    bool ok = CGImageDestinationFinalize(destination);
    fprintf(stderr, "%s -> %s: %s\n", input, output, ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
