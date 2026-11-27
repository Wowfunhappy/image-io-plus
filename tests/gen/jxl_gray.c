/*
 * Writes gray-alpha-original.jxl: a 256x64 lossless grey + alpha JPEG XL that keeps its original
 * colour profile (no XYB), grey ramp across and alpha ramp down, with the profile given (from
 * tests/gen/review_regress.py, gray-linear.icc: a linear grey profile). Such a file decodes in its
 * own grey space; the JPEG XL engine used to label it sRGB, so its tones were wrong. A correct
 * decode draws exactly as gray-alpha-linear.png (same pixels and profile) does.
 *
 * Build from the repository root (x86_64 dependencies):
 *   toolchain/build/clang/bin/clang -arch x86_64 -isysroot "$SDK" -mmacosx-version-min=10.9 \
 *     -Ideps/build/x86_64/include tests/gen/jxl_gray.c deps/build/x86_64/lib/libjxl.a \
 *     deps/build/x86_64/lib/libjxl_cms.a deps/build/x86_64/lib/libhwy.a \
 *     deps/build/x86_64/lib/libbrotlienc.a deps/build/x86_64/lib/libbrotlidec.a \
 *     deps/build/x86_64/lib/libbrotlicommon.a deps/build/x86_64/lib/liblcms2.a \
 *     -nostdlib++ toolchain/build/libcxx/lib/libc++.a -o build/jxl_gray
 * Usage: jxl_gray PROFILE.icc OUT.jxl
 */
#include <jxl/encode.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    uint8_t *icc = malloc(n); fread(icc, 1, n, f); fclose(f);
    uint8_t px[64][256][2];
    for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) { px[y][x][0] = x; px[y][x][1] = y * 4; }
    JxlEncoder *e = JxlEncoderCreate(NULL);
    JxlBasicInfo info; JxlEncoderInitBasicInfo(&info);
    info.xsize = 256; info.ysize = 64; info.bits_per_sample = 8; info.num_color_channels = 1;
    info.num_extra_channels = 1; info.alpha_bits = 8; info.uses_original_profile = JXL_TRUE;
    if (JxlEncoderSetBasicInfo(e, &info) != JXL_ENC_SUCCESS) return 2;
    JxlExtraChannelInfo ec; JxlEncoderInitExtraChannelInfo(JXL_CHANNEL_ALPHA, &ec); ec.bits_per_sample = 8;
    JxlEncoderSetExtraChannelInfo(e, 0, &ec);
    if (JxlEncoderSetICCProfile(e, icc, n) != JXL_ENC_SUCCESS) return 3;
    JxlEncoderFrameSettings *fs = JxlEncoderFrameSettingsCreate(e, NULL);
    JxlEncoderSetFrameLossless(fs, JXL_TRUE);
    JxlPixelFormat fmt = { 2, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0 };
    if (JxlEncoderAddImageFrame(fs, &fmt, px, sizeof px) != JXL_ENC_SUCCESS) return 4;
    JxlEncoderCloseInput(e);
    static uint8_t out[1 << 20]; uint8_t *next = out; size_t avail = sizeof out;
    if (JxlEncoderProcessOutput(e, &next, &avail) != JXL_ENC_SUCCESS) return 5;
    FILE *o = fopen(argv[2], "wb"); fwrite(out, 1, next - out, o); fclose(o);
    return 0;
}
