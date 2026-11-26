/*
 * libOpenEXR.dylib: Apple's OpenEXR wrapper ABI (docs/abi/libOpenEXR.md) on OpenEXR 3.
 *
 * _cg_EXRProcs() returns a table of six path-based functions. Readers deliver the data window as
 * packed RGB or RGBA (float, or 16-bit through Apple's tone curve with linear alpha); writers emit
 * single-part ZIP scanline files with HALF channels (FLOAT for the sixth slot). Every function
 * catches all exceptions. Before anything is allocated or copied the data window is checked
 * (non-empty, at most 16384 pixels per side as Apple's wrapper required, origin bounded so pointer
 * arithmetic cannot wrap) and the output size is checked for overflow; deep, multi-part and
 * subsampled images are refused.
 */
#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputFile.h>
#include <ImfMultiPartInputFile.h>
#include <ImfOutputFile.h>
#include <ImfPartType.h>
#include <ImfRgbaFile.h>
#include <ImfStandardAttributes.h>
#include <ImfThreading.h>
#include <half.h>

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <libkern/OSByteOrder.h>
#include <mach/mach.h>

#include <stdint.h>
#include <string.h>
#include <vector>

extern "C" uint16_t IIOPlusOpenEXRGamma16(uint16_t half);

namespace {

const int kMaxDimension = 16384;
const int kMaxOrigin = 1 << 28;

const char *const kViewingAttributes[] = {
    "ViewingExposure", "ViewingWhitePointRed", "ViewingWhitePointGreen", "ViewingWhitePointBlue",
    "ViewingBlackPointRed", "ViewingBlackPointGreen", "ViewingBlackPointBlue", "ViewingGamma",
    "ViewingSaturation", "ViewingContrast", "ViewingBrightness", "ViewingSharpness", "ViewingSepiaTone",
};

enum { kFlagAlpha = 1, kFlagLuminanceChroma = 5 };

bool validWindow(const Imath::Box2i &window, int *width, int *height)
{
    if (window.min.x > window.max.x || window.min.y > window.max.y)
        return false;
    if (window.min.x < -kMaxOrigin || window.min.y < -kMaxOrigin || window.max.x > kMaxOrigin || window.max.y > kMaxOrigin)
        return false;
    int64_t w = (int64_t)window.max.x - window.min.x + 1, h = (int64_t)window.max.y - window.min.y + 1;
    if (w > kMaxDimension || h > kMaxDimension)
        return false;
    *width = (int)w;
    *height = (int)h;
    return true;
}

/* Rejects what this wrapper cannot deliver faithfully: deep data, and subsampled channels other
 * than the chroma of luminance-chroma images. */
bool supported(const Imf::Header &header)
{
    if (header.hasType() && header.type() != Imf::SCANLINEIMAGE && header.type() != Imf::TILEDIMAGE)
        return false;
    for (Imf::ChannelList::ConstIterator c = header.channels().begin(); c != header.channels().end(); ++c) {
        bool chroma = !strcmp(c.name(), "RY") || !strcmp(c.name(), "BY");
        if (!chroma && (c.channel().xSampling != 1 || c.channel().ySampling != 1))
            return false;
    }
    return true;
}

unsigned channelFlags(const Imf::Header &header)
{
    const Imf::ChannelList &channels = header.channels();
    bool alpha = channels.findChannel("A") != nullptr;
    bool lumaChroma = channels.findChannel("Y") || channels.findChannel("RY") || channels.findChannel("BY");
    return lumaChroma ? kFlagLuminanceChroma : alpha ? kFlagAlpha : 0;
}

void setFloat(CFMutableDictionaryRef dictionary, const char *key, float value)
{
    CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingASCII);
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &value);
    if (name && number)
        CFDictionarySetValue(dictionary, name, number);
    if (name)
        CFRelease(name);
    if (number)
        CFRelease(number);
}

bool isSinglePart(const char *path)
{
    Imf::MultiPartInputFile file(path, Imf::globalThreadCount());
    return file.parts() == 1;
}

/* Reads the data window of `path` as RGBA and hands it to `store` row by row. */
template <typename Store> bool readRows(const char *path, int *outWidth, int *outHeight, Store store)
{
    if (!isSinglePart(path))
        return false;
    Imf::RgbaInputFile file(path, Imf::globalThreadCount());
    int width, height;
    if (!supported(file.header()) || !validWindow(file.dataWindow(), &width, &height))
        return false;
    *outWidth = width;
    *outHeight = height;
    const Imath::Box2i window = file.dataWindow();
    const int chunk = 64;
    std::vector<Imf::Rgba> rows((size_t)width * chunk);
    for (int y = window.min.y; y <= window.max.y; y += chunk) {
        int last = y + chunk - 1 > window.max.y ? window.max.y : y + chunk - 1;
        /* The frame buffer is addressed in data-window coordinates: base + x + y * width. */
        ptrdiff_t offset = (ptrdiff_t)window.min.x + (ptrdiff_t)y * width;
        file.setFrameBuffer(rows.data() - offset, 1, (size_t)width);
        file.readPixels(y, last);
        for (int row = y; row <= last; row++)
            store(row - window.min.y, &rows[(size_t)(row - y) * width], width);
    }
    return true;
}

bool outputBytes(int width, int height, size_t bytesPerPixel, size_t *bytes)
{
    return !__builtin_mul_overflow((size_t)width * (size_t)height, bytesPerPixel, bytes);
}

/* ---- slots ---------------------------------------------------------------------------------------- */

bool readInfo(const char *path, int *outWidth, int *outHeight, unsigned *outFlags, void *dictionary)
{
    try {
        if (!path || !isSinglePart(path))
            return false;
        Imf::InputFile file(path, Imf::globalThreadCount());
        const Imf::Header &header = file.header();
        int width, height;
        if (!supported(header) || !validWindow(header.dataWindow(), &width, &height))
            return false;
        *outWidth = width;
        *outHeight = height;
        *outFlags = channelFlags(header);
        if (dictionary) {
            CFMutableDictionaryRef properties = (CFMutableDictionaryRef)dictionary;
            for (const char *name : kViewingAttributes) {
                const Imf::FloatAttribute *value = header.findTypedAttribute<Imf::FloatAttribute>(name);
                if (value)
                    setFloat(properties, name, value->value());
            }
            setFloat(properties, "AspectRatio", header.pixelAspectRatio());
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool readFloat(const char *path, int *outWidth, int *outHeight, unsigned *flags, void *pixels)
{
    try {
        if (!path || !flags || !pixels)
            return false;
        bool alpha = (*flags & kFlagAlpha) != 0;
        size_t channels = alpha ? 4 : 3;
        float *out = (float *)pixels;
        return readRows(path, outWidth, outHeight, [&](int row, const Imf::Rgba *in, int width) {
            float *line = out + (size_t)row * width * channels;
            for (int x = 0; x < width; x++, line += channels) {
                line[0] = in[x].r;
                line[1] = in[x].g;
                line[2] = in[x].b;
                if (alpha)
                    line[3] = in[x].a;
            }
        });
    } catch (...) {
        return false;
    }
}

uint16_t linear16(half value)
{
    float v = (float)value * 65535.0f;
    double d = v > 65535.0f ? 65535.0 : (double)v;
    return d >= 0.0 ? (uint16_t)(int)d : 0;
}

bool readUInt16(const char *path, int *outWidth, int *outHeight, unsigned *flags, void *pixels)
{
    try {
        if (!path || !flags || !pixels)
            return false;
        bool alpha = (*flags & kFlagAlpha) != 0;
        size_t channels = alpha ? 4 : 3;
        uint16_t *out = (uint16_t *)pixels;
        return readRows(path, outWidth, outHeight, [&](int row, const Imf::Rgba *in, int width) {
            uint16_t *line = out + (size_t)row * width * channels;
            for (int x = 0; x < width; x++, line += channels) {
                line[0] = IIOPlusOpenEXRGamma16(in[x].r.bits());
                line[1] = IIOPlusOpenEXRGamma16(in[x].g.bits());
                line[2] = IIOPlusOpenEXRGamma16(in[x].b.bits());
                if (alpha)
                    line[3] = linear16(in[x].a);
            }
        });
    } catch (...) {
        return false;
    }
}

Imf::Header outputHeader(int width, int height, const void *attributes)
{
    Imf::Header header(width, height, 1.0f, Imath::V2f(0, 0), 1.0f, Imf::INCREASING_Y, Imf::ZIP_COMPRESSION);
    CFDictionaryRef dictionary = (CFDictionaryRef)attributes;
    if (dictionary && CFGetTypeID(dictionary) == CFDictionaryGetTypeID()) {
        for (const char *name : kViewingAttributes) {
            CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingASCII);
            CFTypeRef value = key ? CFDictionaryGetValue(dictionary, key) : nullptr;
            float f;
            if (value && CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef)value, kCFNumberFloatType, &f))
                header.insert(name, Imf::FloatAttribute(f));
            if (key)
                CFRelease(key);
        }
    }
    return header;
}

bool validOutput(int width, int height)
{
    return width > 0 && height > 0 && width <= kMaxDimension && height <= kMaxDimension;
}

/* `pixels`: half RGBA (8 bytes per pixel) when `alpha`, else packed half RGB (6 bytes). */
bool writeHalf(const char *path, int width, int height, bool alpha, const void *pixels, const void *attributes)
{
    try {
        if (!path || !pixels || !validOutput(width, height))
            return false;
        Imf::Header header = outputHeader(width, height, attributes);
        if (alpha) {
            Imf::RgbaOutputFile file(path, header, Imf::WRITE_RGBA, Imf::globalThreadCount());
            file.setFrameBuffer((const Imf::Rgba *)pixels, 1, (size_t)width);
            file.writePixels(height);
        } else {
            for (const char *name : { "R", "G", "B" })
                header.channels().insert(name, Imf::Channel(Imf::HALF));
            Imf::OutputFile file(path, header, Imf::globalThreadCount());
            Imf::FrameBuffer frame;
            char *base = (char *)pixels;
            size_t row = (size_t)width * 6;
            frame.insert("R", Imf::Slice(Imf::HALF, base, 6, row));
            frame.insert("G", Imf::Slice(Imf::HALF, base + 2, 6, row));
            frame.insert("B", Imf::Slice(Imf::HALF, base + 4, 6, row));
            file.setFrameBuffer(frame);
            file.writePixels(height);
        }
        return true;
    } catch (...) {
        return false;
    }
}

/* `pixels`: big-endian float RGBA (16 bytes per pixel) when `alpha`, else RGB (12 bytes), as
 * ImageIO renders them; values are clamped to the finite half range before conversion. */
bool writeHalfFromFloat(const char *path, int width, int height, bool alpha, const void *pixels, const void *attributes)
{
    try {
        if (!pixels || !validOutput(width, height))
            return false;
        size_t channels = alpha ? 4 : 3, count, bytes;
        if (__builtin_mul_overflow((size_t)width * height, channels, &count) || !outputBytes(width, height, channels * 2, &bytes))
            return false;
        std::vector<half> converted(count);
        const uint32_t *in = (const uint32_t *)pixels;
        for (size_t i = 0; i < count; i++) {
            uint32_t bits = OSSwapBigToHostInt32(in[i]);
            float value;
            memcpy(&value, &bits, sizeof value);
            if (value > 65504.0f)
                value = 65504.0f;
            else if (value < -65504.0f)
                value = -65504.0f;
            converted[i] = half(value);
        }
        return writeHalf(path, width, height, alpha, converted.data(), attributes);
    } catch (...) {
        return false;
    }
}

/* `pixels`: float RGBA or RGB, written as FLOAT channels. */
bool writeFloat(const char *path, int width, int height, bool alpha, const void *pixels, const void *attributes)
{
    try {
        if (!path || !pixels || !validOutput(width, height))
            return false;
        Imf::Header header = outputHeader(width, height, attributes);
        size_t channels = alpha ? 4 : 3, stride = channels * sizeof(float), row = stride * (size_t)width;
        const char *names[] = { "R", "G", "B", "A" };
        Imf::FrameBuffer frame;
        for (size_t c = 0; c < channels; c++) {
            header.channels().insert(names[c], Imf::Channel(Imf::FLOAT));
            frame.insert(names[c], Imf::Slice(Imf::FLOAT, (char *)pixels + c * sizeof(float), stride, row));
        }
        Imf::OutputFile file(path, header, Imf::globalThreadCount());
        file.setFrameBuffer(frame);
        file.writePixels(height);
        return true;
    } catch (...) {
        return false;
    }
}

void *gProcs[6];

} // namespace

extern "C" __attribute__((visibility("default"))) void *_cg_EXRProcs(void)
{
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        gProcs[0] = (void *)readInfo;
        gProcs[1] = (void *)readFloat;
        gProcs[2] = (void *)readUInt16;
        gProcs[3] = (void *)writeHalf;
        gProcs[4] = (void *)writeHalfFromFloat;
        gProcs[5] = (void *)writeFloat;
        host_basic_info_data_t info;
        mach_msg_type_number_t count = HOST_BASIC_INFO_COUNT;
        mach_port_t host = mach_host_self();
        int threads = host_info(host, HOST_BASIC_INFO, (host_info_t)&info, &count) == KERN_SUCCESS ? info.max_cpus : 1;
        mach_port_deallocate(mach_task_self(), host);
        try {
            Imf::setGlobalThreadCount(threads > 1 ? threads : 0);
        } catch (...) {
        }
    });
    return gProcs;
}
