/*
 * iiop-gc FILE...
 * Exercises ImageIO and AppKit image loading the way an Objective-C application does, so that the
 * same source can be built for garbage collection (-fobjc-gc-only) and for manual reference
 * counting, and the outputs compared. For each file: NSImage loading and drawing, every image of a
 * CGImageSource with its properties, a thumbnail, incremental loading in chunks, and a round trip
 * through every destination type. The collector runs exhaustively after every step, and a
 * background thread keeps requesting collections throughout.
 * Each line printed is "file step result"; results are pixel hashes, so two runs can be diffed.
 *
 * Build (Xcode 6's clang no longer accepts -fobjc-gc-only; GC is enabled by the image-info flags):
 *   xcrun clang -arch x86_64 -arch i386 -mmacosx-version-min=10.9 -Wno-deprecated-declarations \
 *       -o iiop-mrr iiop-gc.m -framework AppKit -framework ApplicationServices
 *   cp iiop-mrr iiop-gc && python mark-gc.py iiop-gc
 * This file keeps its own Objective-C objects in locals only, which the collector scans, so it needs
 * none of the write barriers the compiler's GC mode would have added.
 */
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <objc/objc-auto.h>
#include <stdio.h>

/* GC is decided at run time by the executable's image-info flags (see mark-gc.py). */
static void collect(void)
{
    [[NSGarbageCollector defaultCollector] collectExhaustively];
}

static unsigned long long hashImage(CGImageRef image)
{
    if (!image)
        return 0;
    size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    uint8_t *pixels = calloc(w * h, 4);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixels, w, h, 8, w * 4, srgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(context, CGRectMake(0, 0, w, h), image);
    unsigned long long hash = 1469598103934665603ull;
    for (size_t i = 0; i < w * h * 4; i++)
        hash = (hash ^ pixels[i]) * 1099511628211ull;
    CGContextRelease(context);
    CGColorSpaceRelease(srgb);
    free(pixels);
    return hash ^ ((unsigned long long)w << 32 | h);
}

static void report(const char *file, NSString *step, NSString *result)
{
    printf("%s %s %s\n", file, [step UTF8String], [result UTF8String]);
    fflush(stdout);
}

static void testNSImage(const char *file, NSString *path)
{
    NSImage *image = [[NSImage alloc] initWithContentsOfFile:path];
    if (!image) {
        report(file, @"nsimage", @"nil");
        return;
    }
    NSSize size = [image size];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:64 pixelsHigh:64
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:256 bitsPerPixel:32];
    [NSGraphicsContext saveGraphicsState];
    [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithBitmapImageRep:rep]];
    [image drawInRect:NSMakeRect(0, 0, 64, 64) fromRect:NSZeroRect operation:NSCompositeCopy fraction:1.0];
    [NSGraphicsContext restoreGraphicsState];
    NSData *tiff = [image TIFFRepresentation];
    report(file, @"nsimage", [NSString stringWithFormat:@"%.0fx%.0f reps=%lu tiff=%s",
        size.width, size.height, (unsigned long)[[image representations] count], tiff ? "yes" : "no"]);
    [rep release];
    [image release];
}

static void testSource(const char *file, NSData *data)
{
    CGImageSourceRef source = CGImageSourceCreateWithData((CFDataRef)data, NULL);
    if (!source) {
        report(file, @"source", @"nil");
        return;
    }
    size_t count = CGImageSourceGetCount(source);
    for (size_t i = 0; i < count && i < 6; i++) {
        CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, i, NULL);
        collect();
        CGImageRef image = CGImageSourceCreateImageAtIndex(source, i, NULL);
        collect(); /* the image's pixels are produced lazily: collect before drawing */
        report(file, [NSString stringWithFormat:@"image[%zu]", i],
               [NSString stringWithFormat:@"%016llx props=%ld", hashImage(image), properties ? (long)CFDictionaryGetCount(properties) : -1L]);
        if (image)
            CGImageRelease(image);
        if (properties)
            CFRelease(properties);
    }
    NSDictionary *options = [NSDictionary dictionaryWithObjectsAndKeys:(id)kCFBooleanTrue,
        (id)kCGImageSourceCreateThumbnailFromImageAlways, [NSNumber numberWithInt:96], (id)kCGImageSourceThumbnailMaxPixelSize, nil];
    CGImageRef thumbnail = CGImageSourceCreateThumbnailAtIndex(source, 0, (CFDictionaryRef)options);
    collect();
    report(file, @"thumbnail", [NSString stringWithFormat:@"%016llx", hashImage(thumbnail)]);
    if (thumbnail)
        CGImageRelease(thumbnail);
    CFStringRef type = CGImageSourceGetType(source);
    report(file, @"type", type ? (NSString *)type : @"(none)");
    CFRelease(source);
}

static void testIncremental(const char *file, NSData *data)
{
    CGImageSourceRef source = CGImageSourceCreateIncremental(NULL);
    NSUInteger length = [data length], step = length / 7 + 1;
    unsigned long long last = 0;
    for (NSUInteger have = step; ; have += step) {
        BOOL final = have >= length;
        NSData *part = [data subdataWithRange:NSMakeRange(0, final ? length : have)];
        CGImageSourceUpdateData(source, (CFDataRef)part, final);
        collect();
        CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, NULL);
        if (image) {
            last = hashImage(image);
            CGImageRelease(image);
        }
        if (final)
            break;
    }
    report(file, @"incremental", [NSString stringWithFormat:@"%016llx status=%d", last, (int)CGImageSourceGetStatus(source)]);
    CFRelease(source);
}

static void testRoundTrips(const char *file, NSData *data)
{
    CGImageSourceRef source = CGImageSourceCreateWithData((CFDataRef)data, NULL);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, NULL) : NULL;
    if (!image) {
        if (source)
            CFRelease(source);
        return;
    }
    NSArray *types = [NSArray arrayWithObjects:@"public.jpeg", @"public.png", @"com.compuserve.gif", @"public.tiff",
        @"public.jpeg-2000", @"com.ilm.openexr-image", @"org.webmproject.webp", @"public.avif", @"public.jpeg-xl",
        @"public.heic", nil];
    for (NSString *type in types) {
        NSMutableData *output = [NSMutableData data];
        CGImageDestinationRef destination = CGImageDestinationCreateWithData((CFMutableDataRef)output, (CFStringRef)type, 1, NULL);
        NSString *result = @"no destination";
        if (destination) {
            NSDictionary *properties = [NSDictionary dictionaryWithObject:[NSNumber numberWithDouble:0.9]
                                                                   forKey:(id)kCGImageDestinationLossyCompressionQuality];
            CGImageDestinationAddImage(destination, image, (CFDictionaryRef)properties);
            collect();
            BOOL ok = CGImageDestinationFinalize(destination);
            CFRelease(destination);
            collect();
            CGImageSourceRef reread = ok ? CGImageSourceCreateWithData((CFDataRef)output, NULL) : NULL;
            CGImageRef decoded = reread ? CGImageSourceCreateImageAtIndex(reread, 0, NULL) : NULL;
            collect();
            result = ok ? [NSString stringWithFormat:@"%016llx", hashImage(decoded)] : @"finalize failed";
            if (decoded)
                CGImageRelease(decoded);
            if (reread)
                CFRelease(reread);
        }
        report(file, [@"write " stringByAppendingString:type], result);
    }
    CGImageRelease(image);
    CFRelease(source);
}

@interface Collector : NSObject
- (void)run:(id)unused;
@end

@implementation Collector
- (void)run:(id)unused
{
    for (;;) {
        collect();
        usleep(2000);
    }
}
@end

int main(int argc, char **argv)
{
    @autoreleasepool {
        [NSApplication sharedApplication];
        if (objc_collectingEnabled() && [[NSGarbageCollector defaultCollector] isEnabled]) {
            printf("# garbage collection enabled\n");
            Collector *collector = [[Collector alloc] init];
            [NSThread detachNewThreadSelector:@selector(run:) toTarget:collector withObject:nil];
        } else {
            printf("# manual reference counting\n");
        }
        for (int i = 1; i < argc; i++) {
            @autoreleasepool {
                NSString *path = [NSString stringWithUTF8String:argv[i]];
                NSData *data = [NSData dataWithContentsOfFile:path];
                const char *file = [[path lastPathComponent] UTF8String];
                if (!data) {
                    report(file, @"read", @"failed");
                    continue;
                }
                testNSImage(file, path);
                collect();
                testSource(file, data);
                collect();
                testIncremental(file, data);
                collect();
                testRoundTrips(file, data);
                collect();
            }
        }
        printf("# done\n");
    }
    return 0;
}
