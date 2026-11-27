/*
 * libRadiance.dylib: Apple's Radiance RGBE reader ABI (docs/abi/libRadiance.md), reimplemented.
 *
 * Accepts what Apple's reader accepts (FORMAT=32-bit_rle_rgbe and Apple's raw FORMAT=float, the
 * "-Y h +X w", "+X w +Y h" and "+Y h +X w" resolution lines, 1...16384 pixels per side), delivers
 * rows in file order, and on the UInt16 path applies Apple's local tone-mapping operator with the
 * same float arithmetic, so 16-bit output matches the original. Every read and run length is
 * bounded by the buffer it fills. RadWriteRGB is Apple's: ImageIO offers no Radiance destination.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))
#define kMaxDimension 16384

enum { kFormatRGBE = 0x08, kFormatFloat = 0x10 };

/* Reads one header line without its newline into `line` (NUL-terminated); the rest of a longer
 * line is consumed and dropped, and *whole says whether the line fitted. False at end of file. */
static bool readLine(FILE *fp, char *line, size_t size, bool *whole)
{
    size_t length = 0;
    int c;
    *whole = true;
    while ((c = getc(fp)) != EOF && c != '\n') {
        if (length + 1 < size)
            line[length++] = (char)c;
        else
            *whole = false;
    }
    line[length] = '\0';
    return c != EOF || length > 0 || !*whole;
}

/* Parses the header from the stream's current position; leaves it at the first pixel byte. Header
 * lines are read whole: Apple's reader read them in 127-byte pieces, so a long SOFTWARE= or
 * comment line could end the header early and the file failed to open. */
static bool readHeader(FILE *fp, int *width, int *height, int *format)
{
    char line[128];
    bool whole;
    *format = 0;
    for (bool first = true;; first = false) {
        if (!readLine(fp, line, sizeof line, &whole))
            return false;
        if (first && line[0] == '#' && line[1] == '?')
            continue;
        if (line[0] == '\0' && whole)
            return false; /* no FORMAT specifier */
        if (whole && strcmp(line, "FORMAT=32-bit_rle_rgbe") == 0) {
            *format = kFormatRGBE;
            break;
        }
        if (whole && strcmp(line, "FORMAT=float") == 0) {
            *format = kFormatFloat;
            break;
        }
    }
    /* Further header lines up to the blank line are skipped. */
    do {
        if (!readLine(fp, line, sizeof line, &whole))
            return false;
    } while (line[0] != '\0' || !whole);
    if (!readLine(fp, line, sizeof line, &whole) || !whole)
        return false;
    int a, b;
    if (sscanf(line, "-Y %d +X %d", &a, &b) == 2 || sscanf(line, "+Y %d +X %d", &a, &b) == 2) {
        *height = a;
        *width = b;
    } else if (sscanf(line, "+X %d +Y %d", &a, &b) == 2) {
        *width = a;
        *height = b;
    } else {
        return false;
    }
    return *width >= 1 && *width <= kMaxDimension && *height >= 1 && *height <= kMaxDimension;
}

static void rgbeToFloat(const uint8_t rgbe[4], float *rgb)
{
    if (rgbe[3] == 0) {
        rgb[0] = rgb[1] = rgb[2] = 0.0f;
        return;
    }
    float f = (float)ldexp(1.0, rgbe[3] - 136);
    rgb[0] = rgbe[0] * f;
    rgb[1] = rgbe[1] * f;
    rgb[2] = rgbe[2] * f;
}

static bool readFlatPixels(FILE *fp, float *data, size_t count)
{
    uint8_t rgbe[4];
    for (size_t i = 0; i < count; i++, data += 3) {
        if (fread(rgbe, 4, 1, fp) != 1)
            return false;
        rgbeToFloat(rgbe, data);
    }
    return true;
}

static bool readRLEPixels(FILE *fp, float *data, int width, int height)
{
    if (width < 8 || width > 0x7fff)
        return readFlatPixels(fp, data, (size_t)width * (size_t)height);
    uint8_t *line = malloc((size_t)width * 4);
    if (!line)
        return false;
    bool ok = true;
    for (int y = 0; ok && y < height; y++) {
        uint8_t header[4];
        if (fread(header, 4, 1, fp) != 1) {
            ok = false;
            break;
        }
        if (header[0] != 2 || header[1] != 2 || (header[2] & 0x80)) {
            /* Not run-length encoded: this pixel and everything after it is flat. */
            rgbeToFloat(header, data);
            data += 3;
            size_t remaining = (size_t)width * (size_t)(height - y) - 1;
            ok = readFlatPixels(fp, data, remaining);
            free(line);
            return ok;
        }
        if (((int)header[2] << 8 | header[3]) != width) {
            ok = false;
            break;
        }
        for (int channel = 0; ok && channel < 4; channel++) {
            uint8_t *plane = line + (size_t)channel * width;
            int x = 0;
            while (ok && x < width) {
                uint8_t run[2];
                if (fread(run, 2, 1, fp) != 1) {
                    ok = false;
                    break;
                }
                int count = run[0];
                if (count > 128) {
                    count -= 128;
                    if (count > width - x) {
                        ok = false;
                        break;
                    }
                    memset(plane + x, run[1], (size_t)count);
                } else {
                    if (count == 0 || count > width - x) {
                        ok = false;
                        break;
                    }
                    plane[x] = run[1];
                    if (count > 1 && fread(plane + x + 1, (size_t)count - 1, 1, fp) != 1) {
                        ok = false;
                        break;
                    }
                }
                x += count;
            }
        }
        for (int x = 0; ok && x < width; x++, data += 3) {
            uint8_t rgbe[4] = { line[x], line[width + x], line[2 * width + x], line[3 * width + x] };
            rgbeToFloat(rgbe, data);
        }
    }
    free(line);
    return ok;
}

static bool readFloatPixels(FILE *fp, float *data, size_t count)
{
    for (size_t i = 0; i < count; i++, data += 3)
        if (fread(data, 12, 1, fp) != 1)
            return false;
    return true;
}

static bool readBody(FILE *fp, float *rgb, int width, int height, int format)
{
    if (format == kFormatRGBE)
        return readRLEPixels(fp, rgb, width, height);
    if (format == kFormatFloat)
        return readFloatPixels(fp, rgb, (size_t)width * (size_t)height);
    return false;
}

/* ---- Apple's UInt16 tone mapping (RangeCompression) ------------------------------------------- */

static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }

static void blur(float *img, size_t w, size_t h, float sigma)
{
    if ((double)sigma <= 1e-5)
        return;
    float a = (float)exp(-5.994 / (double)sigma);
    float b = 1.0f - a;
    for (int pass = 0; pass < 9; pass++) {
        for (size_t y = 0; y < h; y++) {
            float *row = img + y * w;
            float p = row[0];
            for (size_t i = 0; i < w; i++) {
                p = p * a + row[i] * b;
                row[i] = p;
            }
            p = row[w - 1];
            for (size_t i = w; i-- > 0;) {
                p = p * a + row[i] * b;
                row[i] = p;
            }
        }
    }
    for (int pass = 0; pass < 9; pass++) {
        for (size_t x = 0; x < w; x++) {
            float p = img[x];
            for (size_t y = 0; y < h; y++) {
                p = p * a + img[y * w + x] * b;
                img[y * w + x] = p;
            }
            p = img[(h - 1) * w + x];
            for (size_t y = h; y-- > 0;) {
                p = p * a + img[y * w + x] * b;
                img[y * w + x] = p;
            }
        }
    }
}

static void doProcess(float *C[3], float *T, size_t w, size_t h, float sigma, float gamma, float q1, float q2)
{
    size_t n = w * h;
    float mins[3] = { 10000.0f, 10000.0f, 10000.0f };
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++)
            mins[c] = minf(mins[c], C[c][i]);
    if (mins[0] < 0 || mins[1] < 0 || mins[2] < 0) {
        float m = minf(mins[0], minf(mins[1], mins[2]));
        for (int c = 0; c < 3; c++)
            for (size_t i = 0; i < n; i++)
                C[c][i] = C[c][i] - m;
    }
    for (size_t i = 0; i < n; i++) {
        float t = C[0][i] * 0.3f + C[1][i] * 0.6f;
        T[i] = C[2][i] * 0.1f + t;
    }
    blur(T, w, h, sigma);
    for (size_t i = 0; i < n; i++) {
        float d = T[i] + 1.0f;
        for (int c = 0; c < 3; c++)
            C[c][i] = C[c][i] / d;
    }
    float mn[3] = { 10000.0f, 10000.0f, 10000.0f }, mx[3] = { -10000.0f, -10000.0f, -10000.0f };
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++) {
            float v = powf(C[c][i], gamma);
            C[c][i] = v;
            mx[c] = maxf(mx[c], v);
            mn[c] = minf(mn[c], v);
        }
    float lo = minf(mn[0], minf(mn[1], mn[2]));
    float hi = maxf(mx[0], maxf(mx[1], mx[2]));
    float range = hi - lo;
    float (*hist)[256] = calloc(3, sizeof *hist);
    if (!hist)
        return;
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++) {
            float t = (C[c][i] - lo) / range;
            float binf = t * 255.0f + 0.5f;
            /* A flat image has range 0 and NaN bins; they are skipped rather than indexed. */
            int bin = binf >= 0.0f && binf < 256.0f ? (int)binf : -1;
            if (bin >= 0)
                hist[c][bin] += 1.0f;
        }
    float low = 0.0f, high = 255.0f;
    for (int i = 0; i < 256; i++) {
        if (low == 0 && (hist[0][i] > q1 || hist[1][i] > q1 || hist[2][i] > q1))
            low = (float)i;
        int j = 255 - i;
        if (high == 255 && (hist[0][j] > q2 || hist[1][j] > q2 || hist[2][j] > q2))
            high = (float)j;
    }
    free(hist);
    float l = low / 255.0f, d = high / 255.0f - l;
    for (int c = 0; c < 3; c++)
        for (size_t i = 0; i < n; i++) {
            float r = ((C[c][i] - lo) / range - l) / d;
            double dd = 1.0f > r ? (double)r : 1.0;
            C[c][i] = dd > 0 ? (float)dd : 0.0f;
        }
}

/* Maps interleaved HDR RGB to [0, 1] in place; returns false (leaving it untouched) if memory runs out. */
static bool rangeCompression(float *rgb, size_t w, size_t h)
{
    size_t n = w * h;
    float ratio = (float)n / 113472.0f;
    double s = fabs(sqrt((double)ratio));
    float *buffers[8] = { 0 };
    bool ok = true;
    for (int i = 0; i < 8 && ok; i++)
        ok = (buffers[i] = malloc(n * sizeof(float))) != NULL;
    if (ok) {
        float *C1[3] = { buffers[0], buffers[1], buffers[2] }, *C2[3] = { buffers[3], buffers[4], buffers[5] };
        float *T = buffers[6], *M = buffers[7];
        for (size_t i = 0; i < n; i++)
            for (int c = 0; c < 3; c++)
                C1[c][i] = C2[c][i] = rgb[3 * i + c];
        doProcess(C1, T, w, h, (float)(40.0 * s), 0.3f, (float)(n * 0.002), (float)(n * 0.001));
        for (size_t i = 0; i < n; i++)
            M[i] = (C1[0][i] >= 1 || C1[1][i] >= 1 || C1[2][i] >= 1) ? 1.0f : 0.0f;
        blur(M, w, h, (float)(s * 8.0));
        doProcess(C2, T, w, h, (float)(s * 8.0), 0.3f, (float)(n * 0.0004), (float)(n * 0.0002));
        for (size_t i = 0; i < n; i++) {
            float m = M[i];
            for (int c = 0; c < 3; c++) {
                float v = (float)((double)C1[c][i] * (1.0 - (double)m) + (double)(C2[c][i] * m));
                rgb[3 * i + c] = maxf(minf(v, 1.0f), 0.0f);
            }
        }
    }
    for (int i = 0; i < 8; i++)
        free(buffers[i]);
    return ok;
}

/* ---- exports ---------------------------------------------------------------------------------- */

EXPORT bool _cg_RadReadRGBSize(FILE *fp, int *width, int *height)
{
    int format;
    *width = 0;
    *height = 0;
    int w, h;
    if (!fp || !readHeader(fp, &w, &h, &format))
        return false;
    *width = w;
    *height = h;
    return true;
}

/* `rgb` holds width * height * 3 floats for the dimensions RadReadRGBSize reported; the header is
 * parsed again from the stream's position. */
EXPORT bool _cg_RadReadRGBFloat(FILE *fp, float *rgb)
{
    int w, h, format;
    return fp && rgb && readHeader(fp, &w, &h, &format) && readBody(fp, rgb, w, h, format);
}

/* `rgb` holds width * height * 3 uint16 values, as for RadReadRGBFloat. */
EXPORT bool _cg_RadReadRGBUInt16(FILE *fp, uint16_t *rgb)
{
    int w, h, format;
    if (!fp || !rgb || !readHeader(fp, &w, &h, &format))
        return false;
    size_t n = (size_t)w * (size_t)h, bytes;
    if (__builtin_mul_overflow(n, 3 * sizeof(float), &bytes))
        return false;
    float *tmp = malloc(bytes);
    if (!tmp)
        return false;
    if (!readBody(fp, tmp, w, h, format)) {
        free(tmp);
        return false;
    }
    rangeCompression(tmp, (size_t)w, (size_t)h);
    for (size_t i = 0; i < n * 3; i++) {
        float u = (float)((double)tmp[i] * 65535.0 + 0.5);
        u = maxf(0.0f, u);
        rgb[i] = u > 65535.0f ? 0xFFFF : (uint16_t)(int)u;
    }
    free(tmp);
    return true;
}

EXPORT bool _cg_RadWriteRGB(FILE *fp, int width, int height, const void *pixels)
{
    return false;
}
