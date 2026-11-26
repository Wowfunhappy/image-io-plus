/*
 * iiop-diff A B
 * Decodes image 0 of A and B into 8-bit sRGB RGBA bitmaps and prints their sizes, the largest
 * per-channel difference and the share of channels that differ. Exit status 1 if sizes differ.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *render(const char *path, size_t *w, size_t *h)
{
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, NULL);
    CFRelease(url);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, NULL) : NULL;
    if (source) CFRelease(source);
    if (!image) return NULL;
    *w = CGImageGetWidth(image); *h = CGImageGetHeight(image);
    uint8_t *pixels = calloc(*w * *h, 4);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(pixels, *w, *h, 8, *w * 4, srgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(c, CGRectMake(0, 0, *w, *h), image);
    CGContextRelease(c); CGColorSpaceRelease(srgb); CGImageRelease(image);
    return pixels;
}

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: iiop-diff a b\n"); return 2; }
    size_t aw, ah, bw, bh;
    uint8_t *a = render(argv[1], &aw, &ah), *b = render(argv[2], &bw, &bh);
    if (!a || !b) { printf("unreadable: %s\n", !a ? argv[1] : argv[2]); return 1; }
    if (aw != bw || ah != bh) { printf("size %zux%zu vs %zux%zu\n", aw, ah, bw, bh); return 1; }
    size_t n = aw * ah * 4, differing = 0; int maxd = 0;
    for (size_t i = 0; i < n; i++) {
        int d = abs((int)a[i] - (int)b[i]);
        if (d) differing++;
        if (d > maxd) maxd = d;
    }
    printf("%zux%zu max=%d differing=%.2f%%\n", aw, ah, maxd, 100.0 * differing / n);
    return 0;
}
