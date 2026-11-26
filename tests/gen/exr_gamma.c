/*
 * Checks the OpenEXR adapter's 16-bit transfer curve against Apple's libOpenEXR.dylib: writes every
 * non-negative half value through Apple's exrWriteHalfRGB, reads it back through its
 * exrReadRGBUInt16, and compares with IIOPlusOpenEXRGamma16 from the adapter source.
 * Usage: exr_gamma STOCK_LIBOPENEXR SCRATCH_DIR
 */
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

uint16_t IIOPlusOpenEXRGamma16(uint16_t half);

typedef bool (*ReadFn)(const char *, int *, int *, unsigned *, void *);
typedef bool (*WriteFn)(const char *, int, int, bool, const void *, const void *);

int main(int argc, char **argv)
{
    void *lib = dlopen(argv[1], RTLD_NOW);
    void *(*procs)(void) = lib ? (void *(*)(void))dlsym(lib, "_cg_EXRProcs") : NULL;
    if (!procs) { fprintf(stderr, "cannot load %s\n", argv[1]); return 2; }
    void **table = procs();
    char path[1024];
    snprintf(path, sizeof path, "%s/allhalves.exr", argv[2]);
    int w = 256, h = 128; /* 32768 pixels: halves 0x0000..0x7fff */
    uint16_t *in = malloc((size_t)w * h * 8), *out = malloc((size_t)w * h * 8);
    for (int i = 0; i < w * h; i++) { in[i * 4] = in[i * 4 + 1] = in[i * 4 + 2] = (uint16_t)i; in[i * 4 + 3] = 0x3c00; }
    ((WriteFn)table[3])(path, w, h, true, in, NULL);
    int rw = 0, rh = 0; unsigned flags = 0;
    if (!((ReadFn)table[2])(path, &rw, &rh, &flags, out) || rw != w || rh != h) { fprintf(stderr, "read failed\n"); return 2; }
    int mismatches = 0;
    for (int i = 0; i < w * h; i++) {
        uint16_t mine = IIOPlusOpenEXRGamma16((uint16_t)i);
        if (mine != out[i * 4]) {
            if (mismatches++ < 10) printf("half 0x%04x: apple %u, ours %u\n", i, out[i * 4], mine);
        }
    }
    printf("%d mismatches of %d\n", mismatches, w * h);
    return mismatches != 0;
}
