/*
 * ImageIOPlus's CGImagePluginInfo records and their insertion into ImageIO's plug-in list.
 *
 * Registration runs inside ImageIO's own pthread_once for _BuildPluginList: libImageIOPlus is a
 * dependency of the codec adapters ImageIO links, so its initializer runs before any ImageIO code
 * and claims the once with a routine that calls ImageIO's _BuildPluginList and then appends the
 * records. Every later ImageIO caller of the once sees the finished list.
 *
 * ImageIO's lazy RAW phase (_InsertRAWFileFormats) splices RawCamera's records in with arithmetic
 * that assumes the original 22 entries. It obtains them with dlsym(handle, "GetRawPluginsInfo")
 * through ImageIO's dlsym import, which libImageIOPlus binds to rawAwareDlsym: that returns
 * rawPluginsInfo, which (with _gPlugInLock held by ImageIO) sets _gPluginCount back to 22 and hands
 * ImageIO RawCamera's records followed by ImageIOPlus's, so ImageIO's own splice places them and
 * leaves every original record where it expects.
 */
#include "Host.h"
#include "Identify.h"
#include "DNGGuard.h"
#include "ICCHooks.h"

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <libgen.h>
#include <stdlib.h>
#include <string.h>

/* CGImagePluginInfo, ImageIO-1052 (13 pointer-sized slots). */
struct IIOPluginInfo {
    const CFStringRef *typeIdentifier;
    const char *extensions;
    size_t headerSize;
    bool (*identify)(const uint8_t *header, size_t length);
    void (*addSourceProperties)(IIOReadSessionRef, IIOImageSourceRef, IIOSourceStatus *);
    size_t (*imageCount)(IIOReadSessionRef, IIOSourceStatus *);
    bool (*compareOptions)(CFDictionaryRef, CFDictionaryRef);
    bool (*init)(IIOPluginRef, size_t index, void *context);
    void *initThumbnail;
    CFIndex maxDestinationImages;
    uint32_t destinationCapabilities;
    bool (*write)(IIOWriteSessionRef, CFDictionaryRef, CFArrayRef, CFArrayRef);
    size_t identifyMinimumLength;
};
_Static_assert(sizeof(struct IIOPluginInfo) == 13 * sizeof(void *), "CGImagePluginInfo is 13 slots");

#define kImageIOOriginalPluginCount 22

/* Destination capability bits (see docs/imageio-1052-internals.md). */
enum {
    kCanRGB = 0x1, kCanGray = 0x4, kCan8BPS = 0x800, kCan16BPS = 0x1000,
    kCanOrientation = 0x10000, kCanICC = 0x20000, kCanAlpha = 0x69000000,
};

/* ---- engines ---------------------------------------------------------------------------------- */

static IIOPlusImageIO gImageIO;
static IIOPlusHost gHost;

static const char *const kEngineLibrary[IIOPlusFormatCount] = {
    [IIOPlusFormatWebP] = "libWebP.dylib",
    [IIOPlusFormatAVIF] = "libAVIF.dylib",
    [IIOPlusFormatJXL] = "libJXL.dylib",
    [IIOPlusFormatHEIF] = "libHEIF.dylib",
    [IIOPlusFormatHEIC] = "libHEIF.dylib",
    [IIOPlusFormatSGI] = "libSGI.dylib",
    [IIOPlusFormatMPO] = "libMPO.dylib",
    [IIOPlusFormatPSD] = "libPSD.dylib",
    [IIOPlusFormatQOI] = "libQOI.dylib",
};

static const IIOPlusFormatCallbacks *gCallbacks[IIOPlusFormatCount];
static dispatch_once_t gCallbacksOnce[IIOPlusFormatCount];

/* Engines live beside libImageIOPlus. */
static void *openEngine(const char *leaf)
{
    Dl_info self;
    if (!dladdr((const void *)openEngine, &self) || !self.dli_fname)
        return NULL;
    char directory[PATH_MAX];
    strlcpy(directory, self.dli_fname, sizeof directory);
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dirname(directory), leaf);
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        IIOPlusLog("cannot load %s: %s", path, dlerror());
    return handle;
}

static const IIOPlusFormatCallbacks *callbacksFor(IIOPlusFormat format)
{
    dispatch_once(&gCallbacksOnce[format], ^{
        void *handle = openEngine(kEngineLibrary[format]);
        IIOPlusEngineEntry entry = handle ? (IIOPlusEngineEntry)dlsym(handle, IIOPLUS_ENGINE_ENTRY_NAME) : NULL;
        if (handle && !entry)
            IIOPlusLog("%s has no %s", kEngineLibrary[format], IIOPLUS_ENGINE_ENTRY_NAME);
        gCallbacks[format] = entry ? entry(&gHost, format) : NULL;
    });
    return gCallbacks[format];
}

#define DEFINE_TRAMPOLINES(name, format)                                                                \
    static size_t name##ImageCount(IIOReadSessionRef session, IIOSourceStatus *status)                  \
    {                                                                                                   \
        const IIOPlusFormatCallbacks *callbacks = callbacksFor(format);                                 \
        return callbacks && callbacks->imageCount ? callbacks->imageCount(session, status) : 0;        \
    }                                                                                                   \
    static void name##AddSourceProperties(IIOReadSessionRef session, IIOImageSourceRef source,          \
                                          IIOSourceStatus *status)                                      \
    {                                                                                                   \
        const IIOPlusFormatCallbacks *callbacks = callbacksFor(format);                                 \
        if (callbacks && callbacks->addSourceProperties)                                                \
            callbacks->addSourceProperties(session, source, status);                                    \
    }                                                                                                   \
    static bool name##Init(IIOPluginRef plugin, size_t index, void *context)                            \
    {                                                                                                   \
        const IIOPlusFormatCallbacks *callbacks = callbacksFor(format);                                 \
        if (callbacks && callbacks->initWithOptions)                                                    \
            return callbacks->initWithOptions(plugin, index, context);                                  \
        return callbacks && callbacks->init && callbacks->init(plugin, index);                          \
    }                                                                                                   \
    static __attribute__((unused)) bool name##Thumbnail(IIOPluginRef plugin, size_t index, void *context) \
    {                                                                                                   \
        const IIOPlusFormatCallbacks *callbacks = callbacksFor(format);                                 \
        return callbacks && callbacks->initThumbnail && callbacks->initThumbnail(plugin, index);        \
    }                                                                                                   \
    static __attribute__((unused)) bool name##Write(IIOWriteSessionRef session, CFDictionaryRef properties, CFArrayRef images, \
                            CFArrayRef imageProperties)                                                 \
    {                                                                                                   \
        const IIOPlusFormatCallbacks *callbacks = callbacksFor(format);                                 \
        return callbacks && callbacks->write && callbacks->write(session, properties, images, imageProperties); \
    }

DEFINE_TRAMPOLINES(webp, IIOPlusFormatWebP)
DEFINE_TRAMPOLINES(avif, IIOPlusFormatAVIF)
DEFINE_TRAMPOLINES(jxl, IIOPlusFormatJXL)
DEFINE_TRAMPOLINES(heif, IIOPlusFormatHEIF)
DEFINE_TRAMPOLINES(heic, IIOPlusFormatHEIC)
DEFINE_TRAMPOLINES(sgi, IIOPlusFormatSGI)
DEFINE_TRAMPOLINES(mpo, IIOPlusFormatMPO)
DEFINE_TRAMPOLINES(psd, IIOPlusFormatPSD)
DEFINE_TRAMPOLINES(qoi, IIOPlusFormatQOI)

/* ---- records ---------------------------------------------------------------------------------- */

static const CFStringRef kTypeWebP = CFSTR("org.webmproject.webp");
static const CFStringRef kTypeAVIF = CFSTR("public.avif");
static const CFStringRef kTypeJXL = CFSTR("public.jpeg-xl");
static const CFStringRef kTypeHEIF = CFSTR("public.heif");
static const CFStringRef kTypeHEIC = CFSTR("public.heic");
static const CFStringRef kTypeQOI = CFSTR("org.qoiformat.qoi");

#define RECORD(name, type, exts, identifyFunction, capabilities)                                        \
    {                                                                                                   \
        .typeIdentifier = &type, .extensions = exts, .headerSize = 12, .identify = identifyFunction,    \
        .addSourceProperties = name##AddSourceProperties, .imageCount = name##ImageCount,               \
        .init = name##Init, .maxDestinationImages = 1, .destinationCapabilities = capabilities,         \
        .write = name##Write,                                                                           \
    }

static IIOPluginInfo gRecords[] = {
    RECORD(webp, kTypeWebP, ".webp.", IIOPlusIdentifyWebP, kCanRGB | kCanGray | kCan8BPS | kCanICC | kCanAlpha),
    RECORD(avif, kTypeAVIF, ".avif.avifs.", IIOPlusIdentifyAVIF,
           kCanRGB | kCanGray | kCan8BPS | kCan16BPS | kCanOrientation | kCanICC | kCanAlpha),
    RECORD(jxl, kTypeJXL, ".jxl.", IIOPlusIdentifyJXL,
           kCanRGB | kCanGray | kCan8BPS | kCan16BPS | kCanOrientation | kCanICC | kCanAlpha),
    RECORD(heif, kTypeHEIF, ".heif.heifs.hif.", IIOPlusIdentifyHEIF,
           kCanRGB | kCanGray | kCan8BPS | kCan16BPS | kCanOrientation | kCanICC | kCanAlpha),
    RECORD(heic, kTypeHEIC, ".heic.heics.", IIOPlusIdentifyHEIC,
           kCanRGB | kCanGray | kCan8BPS | kCan16BPS | kCanOrientation | kCanICC | kCanAlpha),
    RECORD(qoi, kTypeQOI, ".qoi.", IIOPlusIdentifyQOI, kCanRGB | kCanGray | kCan8BPS | kCanAlpha),
};
#define kRecordCount (sizeof gRecords / sizeof gRecords[0])

typedef struct Replacement {
    CFStringRef type;
    IIOPlusFormat format;
    bool (*identify)(const uint8_t *, size_t);
    void (*addSourceProperties)(IIOReadSessionRef, IIOImageSourceRef, IIOSourceStatus *);
    size_t (*imageCount)(IIOReadSessionRef, IIOSourceStatus *);
    bool (*init)(IIOPluginRef, size_t, void *);
    size_t headerSize;
    IIOPluginInfo record;
    bool installed;
} Replacement;

static Replacement gReplacements[] = {
    { CFSTR("com.sgi.sgi-image"), IIOPlusFormatSGI, IIOPlusIdentifySGI,
      sgiAddSourceProperties, sgiImageCount, sgiInit, 10 },
    { CFSTR("public.mpo-image"), IIOPlusFormatMPO, IIOPlusIdentifyMPO,
      mpoAddSourceProperties, mpoImageCount, mpoInit, 4 },
    { CFSTR("com.adobe.photoshop-image"), IIOPlusFormatPSD, IIOPlusIdentifyPSD,
      psdAddSourceProperties, psdImageCount, psdInit, 10 },
};

static void replaceReadRecords(void)
{
    size_t count = *gImageIO.pluginCount;
    IIOPluginInfo **list = *gImageIO.pluginList;
    for (size_t r = 0; r < sizeof gReplacements / sizeof gReplacements[0]; r++) {
        Replacement *replacement = &gReplacements[r];
        if (replacement->installed)
            continue;
        for (size_t i = 0; i < count; i++) {
            IIOPluginInfo *original = list[i];
            if (!original || !original->typeIdentifier || !*original->typeIdentifier ||
                !CFEqual(*original->typeIdentifier, replacement->type))
                continue;
            replacement->record = *original;
            replacement->record.headerSize = replacement->headerSize;
            replacement->record.identify = replacement->identify;
            replacement->record.addSourceProperties = replacement->addSourceProperties;
            replacement->record.imageCount = replacement->imageCount;
            replacement->record.init = replacement->init;
            replacement->record.initThumbnail = NULL;
            if (replacement->format == IIOPlusFormatPSD)
                replacement->record.initThumbnail = (void *)psdThumbnail;
            list[i] = &replacement->record;
            replacement->installed = true;
            if (getenv("IIOPLUS_DEBUG"))
                IIOPlusLog("installed replacement read record at index %zu", i);
            break;
        }
        if (!replacement->installed)
            IIOPlusLog("one of ImageIO's replacement read records was not found");
    }
}

/* ---- registration ----------------------------------------------------------------------------- */

static bool gRegistered;
static bool gRefused;   /* ImageIO's list was not the expected one: register nothing */

/* ImageIO's own read records, by type. Every Mavericks ImageIO build has exactly these. */
static const char *const kOriginalRecordTypes[kImageIOOriginalPluginCount] = {
    "public.tiff", "com.apple.quicktime-image", "com.apple.pict", "com.kodak.flashpix-image",
    "public.jpeg-2000", "com.apple.icns", "com.ilm.openexr-image", "public.jpeg", "public.png",
    "public.radiance", "com.microsoft.cur", "com.microsoft.ico", "com.compuserve.gif", "com.adobe.pdf",
    "com.adobe.illustrator.ai-image", "public.xbitmap-image", "com.adobe.photoshop-image",
    "com.apple.macpaint-image", "com.microsoft.bmp", "com.truevision.tga-image", "com.sgi.sgi-image",
    "public.mpo-image",
};

static bool inImageIO(const void *address)
{
    Dl_info info;
    return address && dladdr(address, &info) && info.dli_fbase == (void *)gImageIO.header;
}

/* Checks the layout this file relies on before anything in ImageIO's list is changed: the records
 * that live in ImageIO are exactly the 22 types above, once each, and each has its type identifier,
 * Identify and Init where the 13-slot CGImagePluginInfo puts them (pointers into ImageIO). Records
 * RawCamera added (on the constructor's late path) are not in ImageIO and are skipped. An ImageIO
 * whose records differ is left alone. */
static bool originalRecordsValid(void)
{
    size_t count = *gImageIO.pluginCount, found = 0;
    IIOPluginInfo **list = *gImageIO.pluginList;
    bool seen[kImageIOOriginalPluginCount] = { false };
    char uti[128];
    if (!list)
        return false;
    for (size_t i = 0; i < count; i++) {
        const IIOPluginInfo *record = list[i];
        if (!inImageIO(record))
            continue;
        if (!inImageIO(record->typeIdentifier) || !*record->typeIdentifier ||
            CFGetTypeID(*record->typeIdentifier) != CFStringGetTypeID() ||
            !CFStringGetCString(*record->typeIdentifier, uti, sizeof uti, kCFStringEncodingUTF8) ||
            !inImageIO(record->identify) || !inImageIO(record->init)) {
            IIOPlusLog("ImageIO's plug-in record %zu is not laid out as expected; new formats are not registered", i);
            return false;
        }
        size_t t = 0;
        while (t < kImageIOOriginalPluginCount && strcmp(uti, kOriginalRecordTypes[t]) != 0)
            t++;
        if (t == kImageIOOriginalPluginCount || seen[t]) {
            IIOPlusLog("ImageIO has an unexpected plug-in record (%s); new formats are not registered", uti);
            return false;
        }
        seen[t] = true;
        found++;
    }
    if (found != kImageIOOriginalPluginCount) {
        IIOPlusLog("ImageIO has %zu of its %d plug-in records; new formats are not registered",
                   found, kImageIOOriginalPluginCount);
        return false;
    }
    return true;
}

static bool recordsAreAt(size_t index)
{
    if (*gImageIO.pluginCount < index + kRecordCount)
        return false;
    for (size_t i = 0; i < kRecordCount; i++)
        if ((*gImageIO.pluginList)[index + i] != &gRecords[i])
            return false;
    return true;
}

/* Appends the records to the end of the list. Callers serialize (the once, or _gPlugInLock). */
static bool appendRecords(void)
{
    size_t count = *gImageIO.pluginCount;
    IIOPluginInfo **list = realloc(*gImageIO.pluginList, (count + kRecordCount) * sizeof *list);
    if (!list) {
        IIOPlusLog("cannot grow ImageIO's plug-in list");
        return false;
    }
    for (size_t i = 0; i < kRecordCount; i++)
        list[count + i] = &gRecords[i];
    *gImageIO.pluginList = list;
    *gImageIO.pluginCount = count + kRecordCount;
    return true;
}

static void buildPluginListWithRecords(void)
{
    gImageIO.buildPluginList();
    if (*gImageIO.pluginCount != kImageIOOriginalPluginCount) {
        IIOPlusLog("ImageIO built %zu plug-ins, not %d; new formats are not registered",
                   *gImageIO.pluginCount, kImageIOOriginalPluginCount);
        gRefused = true;
        return;
    }
    if (!originalRecordsValid()) {
        gRefused = true;
        return;
    }
    replaceReadRecords();
    gRegistered = appendRecords();
}

typedef void **(*GetRawPluginsInfoFunction)(int *total, int *firstGroup);
static GetRawPluginsInfoFunction gGetRawPluginsInfo;
static bool (*gRawDNGInit)(IIOPluginRef, size_t, void *);
static bool gRawDNGGuardInstalled;

static size_t readDNGSession(void *context, void *buffer, size_t offset, size_t count)
{
    return gHost.readSessionGetBytesAtOffset((IIOReadSessionRef)context, buffer, offset, count);
}

static bool guardedDNGInit(IIOPluginRef plugin, size_t index, void *context)
{
    IIOReadSessionRef session = gHost.pluginGetSession(plugin);
    if (!session)
        return false;
    char reason[192];
    size_t size = gHost.readSessionGetSize(session);
    bool final = gHost.readSessionIsFinal(session);
    if (!IIOPlusValidateDNG(size, readDNGSession, session, reason, sizeof reason)) {
        if (final || getenv("IIOPLUS_DEBUG"))
            IIOPlusLog("rejected DNG before RawCamera: %s", reason);
        return false;
    }
    bool result = gRawDNGInit && gRawDNGInit(plugin, index, context);
    if (getenv("IIOPLUS_DEBUG"))
        IIOPlusLog("DNG guard accepted %zu bytes (final=%d); RawCamera Init returned %d", size, final, result);
    return result;
}

static bool isDNGRecord(const IIOPluginInfo *record)
{
    return record && record->typeIdentifier && *record->typeIdentifier &&
           CFEqual(*record->typeIdentifier, CFSTR("com.adobe.raw-image"));
}

static void installDNGGuard(void **raw, size_t rawCount)
{
    if (gRawDNGGuardInstalled)
        return;
    size_t count = 0, index = 0;
    for (size_t i = 0; i < rawCount; i++) {
        if (isDNGRecord(raw[i])) {
            index = i;
            count++;
        }
    }
    if (count != 1) {
        IIOPlusLog("RawCamera returned %zu DNG plug-in records; DNG guard is not installed", count);
        return;
    }
    IIOPluginInfo *dng = raw[index];
    gRawDNGInit = dng->init;
    dng->init = guardedDNGInit;
    gRawDNGGuardInstalled = true;
}

static void **rawPluginsInfo(int *total, int *firstGroup)
{
    void **raw = gGetRawPluginsInfo(total, firstGroup);
    if (!raw || *total < 0 || *firstGroup < 0 || *firstGroup > *total)
        return raw;
    size_t rawCount = (size_t)*total;
    installDNGGuard(raw, rawCount);
    /* Called inside _InsertRAWFileFormats with _gPlugInLock held, before it reads _gPluginCount. */
    if (!gRegistered || !recordsAreAt(kImageIOOriginalPluginCount))
        return raw;
    static void **combined;
    if (!combined) {
        combined = calloc(rawCount + kRecordCount, sizeof *combined);
        if (!combined)
            return raw;
        for (size_t i = 0; i < rawCount; i++)
            combined[i] = raw[i];
        for (size_t i = 0; i < kRecordCount; i++)
            combined[rawCount + i] = &gRecords[i];
    }
    *gImageIO.pluginCount = kImageIOOriginalPluginCount;
    *total += (int)kRecordCount;
    return combined;
}

static void *rawAwareDlsym(void *handle, const char *name)
{
    void *symbol = dlsym(handle, name);
    if (symbol && name && strcmp(name, "GetRawPluginsInfo") == 0) {
        gGetRawPluginsInfo = (GetRawPluginsInfoFunction)symbol;
        return (void *)rawPluginsInfo;
    }
    return symbol;
}

__attribute__((constructor)) static void IIOPlusRegister(void)
{
    if (getenv("IIOPLUS_DISABLE"))
        return;
    if (!IIOPlusHostAttach(&gImageIO, &gHost))
        return;
    if (!IIOPlusInstallICCHooks(&gImageIO))
        return;

    /* A lazy slot not yet bound points at ImageIO's stub helper, so the wrapper calls dlsym itself. */
    *gImageIO.dlsymImport = (void *)rawAwareDlsym;

    pthread_once(gImageIO.buildPluginListOnce, buildPluginListWithRecords);
    if (gRegistered || gRefused)
        return;

    /* ImageIO's once ran before this initializer. Appending is safe both before the RAW phase
     * (rawPluginsInfo moves the records) and after it (the splice has already happened). */
    OSSpinLockLock(gImageIO.pluginLock);
    if (*gImageIO.pluginCount >= kImageIOOriginalPluginCount && originalRecordsValid()) {
        replaceReadRecords();
        gRegistered = appendRecords();
    }
    OSSpinLockUnlock(gImageIO.pluginLock);
}

/* Diagnostics for tests and for the adapters' load-command dependency. */
__attribute__((visibility("default"))) bool IIOPlusIsRegistered(void)
{
    return gRegistered;
}
