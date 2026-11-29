/*
 * ImageIOPlus.mdimporter: Spotlight metadata for the image types ImageIO Plus adds (WebP, AVIF,
 * JPEG XL, HEIF/HEIC, QOI), which the system's Image.mdimporter does not claim. It reads the image's
 * properties through ImageIO (no pixels are decoded) and maps them onto the attributes
 * Image.mdimporter sets for other formats: size, depth, alpha, colour model and profile,
 * resolution, orientation, camera and exposure details, capture date and location.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CFPlugInCOM.h>
#include <CoreServices/CoreServices.h>

#define EXPORT __attribute__((visibility("default")))

/* ---- attribute mapping ----------------------------------------------------------------------- */

static CFTypeRef get(CFDictionaryRef dictionary, CFStringRef key)
{
    return dictionary ? CFDictionaryGetValue(dictionary, key) : NULL;
}

static CFDictionaryRef getDictionary(CFDictionaryRef dictionary, CFStringRef key)
{
    CFTypeRef value = get(dictionary, key);
    return value && CFGetTypeID(value) == CFDictionaryGetTypeID() ? value : NULL;
}

static bool getNumber(CFDictionaryRef dictionary, CFStringRef key, double *out)
{
    CFTypeRef value = get(dictionary, key);
    return value && CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue(value, kCFNumberDoubleType, out);
}

static void setNumber(CFMutableDictionaryRef attributes, CFStringRef key, double value)
{
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
    if (number) {
        CFDictionarySetValue(attributes, key, number);
        CFRelease(number);
    }
}

static void copyNumber(CFMutableDictionaryRef attributes, CFStringRef to, CFDictionaryRef from, CFStringRef key)
{
    double value;
    if (getNumber(from, key, &value))
        setNumber(attributes, to, value);
}

static void copyString(CFMutableDictionaryRef attributes, CFStringRef to, CFDictionaryRef from, CFStringRef key)
{
    CFTypeRef value = get(from, key);
    if (value && CFGetTypeID(value) == CFStringGetTypeID() && CFStringGetLength(value) > 0)
        CFDictionarySetValue(attributes, to, value);
}

/* EXIF "YYYY:MM:DD HH:MM:SS" (local time, no zone) as a date. */
static void setExifDate(CFMutableDictionaryRef attributes, CFStringRef to, CFDictionaryRef exif, CFStringRef key)
{
    CFTypeRef value = get(exif, key);
    char text[32];
    int year, month, day, hour, minute, second;
    if (!value || CFGetTypeID(value) != CFStringGetTypeID() ||
        !CFStringGetCString(value, text, sizeof text, kCFStringEncodingASCII) ||
        sscanf(text, "%4d:%2d:%2d %2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6 ||
        year < 1900 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60)
        return;
    CFGregorianDate gregorian = { year, (SInt8)month, (SInt8)day, (SInt8)hour, (SInt8)minute, second };
    CFTimeZoneRef zone = CFTimeZoneCopyDefault();
    CFDateRef date = CFDateCreate(kCFAllocatorDefault, CFGregorianDateGetAbsoluteTime(gregorian, zone));
    if (date) {
        CFDictionarySetValue(attributes, to, date);
        CFRelease(date);
    }
    if (zone)
        CFRelease(zone);
}

static void setGPS(CFMutableDictionaryRef attributes, CFDictionaryRef gps)
{
    double latitude, longitude, altitude;
    if (getNumber(gps, kCGImagePropertyGPSLatitude, &latitude) && getNumber(gps, kCGImagePropertyGPSLongitude, &longitude)) {
        CFTypeRef north = get(gps, kCGImagePropertyGPSLatitudeRef), east = get(gps, kCGImagePropertyGPSLongitudeRef);
        if (north && CFGetTypeID(north) == CFStringGetTypeID() && CFStringHasPrefix(north, CFSTR("S")))
            latitude = -latitude;
        if (east && CFGetTypeID(east) == CFStringGetTypeID() && CFStringHasPrefix(east, CFSTR("W")))
            longitude = -longitude;
        setNumber(attributes, kMDItemLatitude, latitude);
        setNumber(attributes, kMDItemLongitude, longitude);
    }
    if (getNumber(gps, kCGImagePropertyGPSAltitude, &altitude))
        setNumber(attributes, kMDItemAltitude, altitude);
}

static Boolean importImage(CFMutableDictionaryRef attributes, CFStringRef path)
{
    CFURLRef url = CFURLCreateWithFileSystemPath(kCFAllocatorDefault, path, kCFURLPOSIXPathStyle, false);
    CGImageSourceRef source = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
    if (url)
        CFRelease(url);
    if (!source)
        return false;
    CFDictionaryRef properties = CGImageSourceGetCount(source) > 0 ? CGImageSourceCopyPropertiesAtIndex(source, 0, NULL) : NULL;
    CFRelease(source);
    if (!properties)
        return false;

    double width = 0, height = 0, orientation = 1;
    bool haveSize = getNumber(properties, kCGImagePropertyPixelWidth, &width) &&
                    getNumber(properties, kCGImagePropertyPixelHeight, &height);
    getNumber(properties, kCGImagePropertyOrientation, &orientation);
    if (haveSize) {
        if (orientation >= 5 && orientation <= 8) { /* the displayed image is rotated a quarter turn */
            double swap = width;
            width = height;
            height = swap;
        }
        setNumber(attributes, kMDItemPixelWidth, width);
        setNumber(attributes, kMDItemPixelHeight, height);
        setNumber(attributes, kMDItemPixelCount, width * height);
        setNumber(attributes, kMDItemOrientation, height > width ? 1 : 0);
    }
    copyNumber(attributes, kMDItemBitsPerSample, properties, kCGImagePropertyDepth);
    CFTypeRef alpha = get(properties, kCGImagePropertyHasAlpha);
    if (alpha && CFGetTypeID(alpha) == CFBooleanGetTypeID())
        CFDictionarySetValue(attributes, kMDItemHasAlphaChannel, alpha);
    copyString(attributes, kMDItemColorSpace, properties, kCGImagePropertyColorModel);
    copyString(attributes, kMDItemProfileName, properties, kCGImagePropertyProfileName);
    copyNumber(attributes, kMDItemResolutionWidthDPI, properties, kCGImagePropertyDPIWidth);
    copyNumber(attributes, kMDItemResolutionHeightDPI, properties, kCGImagePropertyDPIHeight);

    CFDictionaryRef tiff = getDictionary(properties, kCGImagePropertyTIFFDictionary);
    copyString(attributes, kMDItemAcquisitionMake, tiff, kCGImagePropertyTIFFMake);
    copyString(attributes, kMDItemAcquisitionModel, tiff, kCGImagePropertyTIFFModel);
    copyString(attributes, kMDItemCreator, tiff, kCGImagePropertyTIFFSoftware);

    CFDictionaryRef exif = getDictionary(properties, kCGImagePropertyExifDictionary);
    copyNumber(attributes, kMDItemExposureTimeSeconds, exif, kCGImagePropertyExifExposureTime);
    copyNumber(attributes, kMDItemFNumber, exif, kCGImagePropertyExifFNumber);
    copyNumber(attributes, kMDItemFocalLength, exif, kCGImagePropertyExifFocalLength);
    copyNumber(attributes, kMDItemExposureProgram, exif, kCGImagePropertyExifExposureProgram);
    copyNumber(attributes, kMDItemWhiteBalance, exif, kCGImagePropertyExifWhiteBalance);
    copyNumber(attributes, kMDItemMeteringMode, exif, kCGImagePropertyExifMeteringMode);
    CFTypeRef iso = get(exif, kCGImagePropertyExifISOSpeedRatings);
    if (iso && CFGetTypeID(iso) == CFArrayGetTypeID() && CFArrayGetCount(iso) > 0) {
        CFTypeRef first = CFArrayGetValueAtIndex(iso, 0);
        if (CFGetTypeID(first) == CFNumberGetTypeID())
            CFDictionarySetValue(attributes, kMDItemISOSpeed, first);
    }
    double flash;
    if (getNumber(exif, kCGImagePropertyExifFlash, &flash))
        setNumber(attributes, kMDItemFlashOnOff, ((int)flash & 1) ? 1 : 0);
    setExifDate(attributes, kMDItemContentCreationDate, exif, kCGImagePropertyExifDateTimeOriginal);
    setGPS(attributes, getDictionary(properties, kCGImagePropertyGPSDictionary));

    CFRelease(properties);
    return true;
}

/* ---- CFPlugIn boilerplate for an MDImporter --------------------------------------------------- */

/* kMDImporterTypeID and kMDImporterInterfaceID (Metadata/MDImporter.h) */
#define IMPORTER_TYPE CFUUIDGetConstantUUIDWithBytes(NULL, 0x8B, 0x08, 0xC4, 0xBF, 0x41, 0x5B, 0x11, 0xD8, 0xB3, 0xF9, 0x00, 0x03, 0x93, 0x67, 0x26, 0xFC)
#define IMPORTER_INTERFACE CFUUIDGetConstantUUIDWithBytes(NULL, 0x6E, 0xBC, 0x27, 0xC4, 0x89, 0x9C, 0x11, 0xD8, 0x84, 0xAE, 0x00, 0x03, 0x93, 0x67, 0x26, 0xFC)
/* This plug-in's factory (Info.plist CFPlugInFactories) */
#define FACTORY_ID CFUUIDGetConstantUUIDWithBytes(NULL, 0x5E, 0x2B, 0x7D, 0x41, 0x9C, 0x3A, 0x4F, 0x0B, 0x8E, 0x61, 0x2D, 0x4A, 0x0C, 0x9B, 0x71, 0xE3)

typedef struct ImporterInterface {
    IUNKNOWN_C_GUTS;
    Boolean (*ImporterImportData)(void *self, CFMutableDictionaryRef attributes, CFStringRef contentType, CFStringRef path);
} ImporterInterface;

typedef struct Importer {
    ImporterInterface *interface;
    CFUUIDRef factory;
    UInt32 references;
} Importer;

static HRESULT queryInterface(void *self, REFIID iid, LPVOID *out);
static ULONG addRef(void *self);
static ULONG release(void *self);

static Boolean importData(void *self, CFMutableDictionaryRef attributes, CFStringRef contentType, CFStringRef path)
{
    (void)self;
    (void)contentType;
    return attributes && path ? importImage(attributes, path) : false;
}

static ImporterInterface gInterface = { NULL, queryInterface, addRef, release, importData };

static Importer *createImporter(CFUUIDRef factory)
{
    Importer *importer = calloc(1, sizeof *importer);
    if (!importer)
        return NULL;
    importer->interface = &gInterface;
    importer->factory = CFRetain(factory);
    CFPlugInAddInstanceForFactory(factory);
    importer->references = 1;
    return importer;
}

static HRESULT queryInterface(void *self, REFIID iid, LPVOID *out)
{
    CFUUIDRef requested = CFUUIDCreateFromUUIDBytes(kCFAllocatorDefault, iid);
    bool match = CFEqual(requested, IMPORTER_INTERFACE) || CFEqual(requested, IUnknownUUID);
    CFRelease(requested);
    if (!match) {
        *out = NULL;
        return E_NOINTERFACE;
    }
    addRef(self);
    *out = self;
    return S_OK;
}

static ULONG addRef(void *self)
{
    return ++((Importer *)self)->references;
}

static ULONG release(void *self)
{
    Importer *importer = self;
    if (--importer->references > 0)
        return importer->references;
    CFPlugInRemoveInstanceForFactory(importer->factory);
    CFRelease(importer->factory);
    free(importer);
    return 0;
}

EXPORT void *ImageIOPlusImporterFactory(CFAllocatorRef allocator, CFUUIDRef type)
{
    (void)allocator;
    return CFEqual(type, IMPORTER_TYPE) ? createImporter(FACTORY_ID) : NULL;
}
