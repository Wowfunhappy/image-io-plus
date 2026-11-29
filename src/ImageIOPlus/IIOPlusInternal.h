/*
 * The interface between libImageIOPlus and the format engines (libWebP, libAVIF, libJXL, libHEIF).
 *
 * libImageIOPlus owns the CGImagePluginInfo records and everything that touches ImageIO's private
 * state. An engine is a dylib loaded on first use; it receives the host table below and returns
 * the callbacks for its formats. Nothing in this header is exported from any dylib except the one
 * engine entry point per engine.
 */
#ifndef IIOPLUS_INTERNAL_H
#define IIOPLUS_INTERNAL_H

#include <CoreFoundation/CoreFoundation.h>
#include <ApplicationServices/ApplicationServices.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IIOPLUS_INTERFACE_VERSION 3

/* Resource limits every engine enforces before allocating. ImageIO itself rejects geometry beyond
 * 1,000,000 pixels per side and 80,000,000 bytes per row. */
#define IIOPLUS_MAX_DIMENSION 1000000u
#if __LP64__
#define IIOPLUS_MAX_DECODED_BYTES ((size_t)2 << 30)     /* one decoded image */
#define IIOPLUS_MAX_INPUT_BYTES ((size_t)1 << 30)       /* one source file */
#else
#define IIOPLUS_MAX_DECODED_BYTES ((size_t)512 << 20)
#define IIOPLUS_MAX_INPUT_BYTES ((size_t)256 << 20)
#endif
#define IIOPLUS_MAX_FRAMES 100000u

/* ImageIO's opaque types. */
typedef struct IIOPlugin *IIOPluginRef;                 /* CGImagePlus: one image of a source */
typedef struct IIOReadSession *IIOReadSessionRef;       /* CGImageReadSession */
typedef struct IIOWriteSession *IIOWriteSessionRef;     /* CGImageWriteSession */
typedef struct IIOPixelDataProvider *IIOPixelDataProviderRef;
typedef struct IIOImageSource *IIOImageSourceRef;       /* CGImageSourceRef, as plug-ins see it */
typedef int32_t IIOSourceStatus;                        /* CGImageSourceStatus */

/* The image description ImageIO keeps for each image (passed by value). */
typedef struct IIOGeometry {
    size_t width, height;
    size_t bitsPerComponent, bitsPerPixel, bytesPerRow;
    uint32_t colorModel;           /* 'RGB ', 'GRAY' */
    CGColorSpaceRef colorSpace;
    uint32_t alphaInfo;            /* CGImageAlphaInfo */
    uint8_t isFloat, isLittleEndian, reserved0, reserved1;
} IIOGeometry;

/* The services an engine may use. Exported ImageIO functions are reached through the same table so
 * engines need not link ImageIO's private entry points by name. */
typedef struct IIOPlusHost {
    uint32_t version;

    /* Exported by ImageIO (the RawCamera.bundle plug-in API). */
    CFDictionaryRef (*pluginGetOptions)(IIOPluginRef);
    CFMutableDictionaryRef (*pluginGetProperties)(IIOPluginRef);
    CGMutableImageMetadataRef (*pluginGetMetadata)(IIOPluginRef);
    IIOReadSessionRef (*pluginGetSession)(IIOPluginRef);
    void (*pluginSetImage)(IIOPluginRef, CGImageRef);
    size_t (*readSessionGetSize)(IIOReadSessionRef);
    size_t (*readSessionGetBytesAtOffset)(IIOReadSessionRef, void *buffer, size_t offset, size_t count);
    bool (*readSessionIsFinal)(IIOReadSessionRef);

    /* ImageIO locals, resolved from its symbol table. */
    void *(*readSessionGetReadRef)(IIOReadSessionRef);
    void *(*readGetInfo)(void *readRef);
    void (*readSetInfo)(void *readRef, void *info, void (*release)(void *info));
    void (*pluginSetGeometry)(IIOPluginRef, void *infoWithHeader, IIOGeometry geometry);
    CGImageMetadataRef (*metadataCreateFromProperties)(CFDictionaryRef);
    void (*metadataMerge)(CGMutableImageMetadataRef, CGImageMetadataRef, CFDictionaryRef options);
    void (*sourceAddProperty)(IIOImageSourceRef, CFStringRef subDictionary, CFStringRef key, CFTypeRef value);
    CGImageRef (*pixelDataProviderGetSourceImage)(IIOPixelDataProviderRef);
    size_t (*writeSessionPutBytes)(IIOWriteSessionRef, const void *bytes, size_t count);

    /* Diagnostics: routed to the ImageIOPlus log (see IIOPlusLog). */
    void (*log)(const char *format, ...) __attribute__((format(printf, 1, 2)));

    /* ImageIO's JPEG reader for a JPEG embedded at `offset` (`size` bytes) in the session, as
     * Apple's MPO reader calls it: (plugin, index, offset, size, options != NULL, options,
     * 'MPO ', NULL). */
    bool (*pluginInitJPEGAtOffset)(IIOPluginRef, size_t index, size_t offset, uint32_t size, int hasOptions,
                                   void *options, uint32_t caller, void *reserved);

    /* ImageIO's metadata constructors, as its PSD reader calls them on embedded blocks: XMP packet,
     * EXIF (TIFF-structured) block with flagsFromImageSourceOptions(options), IPTC block. */
    CGImageMetadataRef (*metadataFromXMPBuffer)(const void *buffer, uint32_t size);
    CGImageMetadataRef (*metadataFromExifBuffer)(const void *buffer, uint32_t size, uint32_t flags);
    CGImageMetadataRef (*metadataFromIPTCBuffer)(const void *buffer, uint32_t size);
    uint32_t (*flagsFromImageSourceOptions)(CFDictionaryRef options);
} IIOPlusHost;

/* One format's callbacks, in ImageIO's own calling conventions. */
typedef struct IIOPlusFormatCallbacks {
    size_t (*imageCount)(IIOReadSessionRef, IIOSourceStatus *);
    void (*addSourceProperties)(IIOReadSessionRef, IIOImageSourceRef, IIOSourceStatus *);
    bool (*init)(IIOPluginRef, size_t index);
    bool (*initThumbnail)(IIOPluginRef, size_t index);
    /* Optional: Init with the options argument ImageIO passes as its third parameter (used in
     * place of `init` when set). */
    bool (*initWithOptions)(IIOPluginRef, size_t index, void *options);
    bool (*write)(IIOWriteSessionRef, CFDictionaryRef destinationProperties, CFArrayRef images, CFArrayRef imageProperties);
} IIOPlusFormatCallbacks;

typedef enum IIOPlusFormat {
    IIOPlusFormatWebP,
    IIOPlusFormatAVIF,
    IIOPlusFormatJXL,
    IIOPlusFormatHEIF,
    IIOPlusFormatHEIC,
    IIOPlusFormatSGI,
    IIOPlusFormatMPO,
    IIOPlusFormatPSD,
    IIOPlusFormatQOI,
    IIOPlusFormatCount
} IIOPlusFormat;

/* Each engine exports one entry point with this signature and returns the callbacks for `format`
 * (NULL when the engine does not handle it). */
typedef const IIOPlusFormatCallbacks *(*IIOPlusEngineEntry)(const IIOPlusHost *host, IIOPlusFormat format);
#define IIOPLUS_ENGINE_ENTRY_NAME "IIOPlusEngineGetCallbacks"

#ifdef __cplusplus
}
#endif

#endif
