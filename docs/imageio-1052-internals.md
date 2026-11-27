# ImageIO-1052 (OS X 10.9.5, 13F1911) internals used by ImageIO Plus

Everything here was read from the shipped binary
(`/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO`, CFBundleVersion 1052) with
`otool -tV`, `nm`, `dyldinfo` and `tools/re/dump_plugins.py`. Offsets are image-relative
(vmaddr of the unslid image).

## Plug-in registry

| symbol                    | x86_64     | kind |
|---------------------------|------------|------|
| `_BuildPluginList`        | `0x21b6`   | `pthread_once` routine: `calloc(22, sizeof(void*))`, fills the list, sets `_gPluginCount = 22` |
| `_InsertRAWFileFormats`   | `0x1f35`   | lazy, once (`_gRAWCameraLoaded`), under `_gPlugInLock` |
| `_gBuildPluginListOnce`   | `0x11bde0` | `pthread_once_t` |
| `_gRAWCameraLoaded`       | `0x11cfb8` | `uint8_t` |
| `_gPlugInLock`            | `0x11cfbc` | `OSSpinLock` |
| `_gPluginCount`           | `0x11cfc0` | `size_t` |
| `_gPluginList`            | `0x11cfc8` | `CGImagePluginInfo **` |

`otool` mislabels RIP-relative stores that carry an immediate by 4 bytes (`movq $0x16, _gPlugInLock(%rip)`
is the store to `_gPluginCount`).

Original order: jpeg, png, gif, jp2, tiff, icns, psd, pdf, ai, ico, bmp, xbm, cur, tga, sgi, pntg,
exr, rad, mpo, pict, qtif, fpx.

Readers (`GetPluginAtIndex`, `NewGetPluginAtIndex`) run the `pthread_once` and then index the list
without taking `_gPlugInLock`.

### RAW insertion

`_InsertRAWFileFormats(const char *reason)` is called from `CGImageSourceCopyTypeIdentifiers`,
`CGImageSourceCopyTypeExtensions`, `_CGImageSourceBindToPlugin`,
`_CGImageSourceGetPluginWithExtension` and `NewGetPluginAtIndex`. Once per process it dlopens
RawCamera.bundle, calls `GetRawPluginsInfo(int *total, int *firstGroup)`, and splices the result
in with fixed arithmetic that assumes the 22-entry layout:

1. grows the list by `firstGroup`, `memmove`s the **last 18** entries up and stores the first
   group at index 4 (ahead of TIFF, since RAW files are TIFF-shaped);
2. grows it by `total - firstGroup`, `memmove`s the **last 16** entries up and stores the second
   group at index `firstGroup + 6`.

Any record appended beyond index 21 before this runs is overwritten. ImageIO Plus therefore
appends its records inside the `pthread_once`, and when the RAW phase runs it hands its records
to ImageIO as the tail of the second RAW group with `_gPluginCount` set back to 22, so ImageIO's
own splice places them. It also replaces the DNG record's Init pointer in place with a validator
that calls the original callback only after the source passes the DNG structural gate (see
`src/ImageIOPlus/Registry.c`). Keeping the original record object matters: RawCamera's callback
does not initialize correctly from a copied record. **[verified locally]**

## CGImagePluginInfo (13 pointer-sized slots; 0x34 on i386, 0x68 on x86_64)

| slot | type | meaning |
|------|------|---------|
| 0  | `CFStringRef *`  | address of the `kCGImageTypeIdentifier*` variable (the UTI) |
| 1  | `const char *`   | extensions, dot-delimited: `".jpg.jpeg.jpe."` |
| 2  | `size_t`         | header bytes Identify needs (GIF 3, JPEG 4, PNG 10, BMP 18, PICT 530) |
| 3  | `bool (*)(const uint8_t *header, size_t length)` | Identify |
| 4  | AddSourceProps   | container-level properties (GIF, ICNS, MPO) |
| 5  | `size_t (*)(CGImageReadSessionRef, ...)` | ImageCount (multi-image formats) |
| 6  | `bool (*)(CFDictionaryRef, CFDictionaryRef)` | CompareOptions: may a cached image built with one options dictionary serve another |
| 7  | `bool (*)(CGImagePlusRef, size_t index, void *context)` | Init: describe image `index`. ImageIO passes a third context argument; RawCamera consumes it, although ImageIO Plus's own engines do not. |
| 8  | InitThumb        | embedded thumbnail |
| 9  | `CFIndex`        | destination: maximum images (-1 unlimited, 0 read-only) |
| 10 | `uint32_t`       | destination capabilities: 0x1 RGB, 0x2 CMYK, 0x4 Gray, 0x8 Lab, 0x10 indexed, 0x100/0x200/0x400/0x800 1/2/4/8 bps, 0x5000 16 bps, 0xa000 32f, 0x10000 orientation, 0x20000 ICC, 0x1e000000 alpha (PNG: 0x69021f15) |
| 11 | Write            | destination encoder |
| 12 | `size_t`         | 0: always identify; otherwise identify only when the data is longer |

The static structs that follow some records in `__DATA,__const` are their
`CGImageProvider`/`CGImageBlock` callback tables, not part of the record.

## Read-side plug-in API (exported; RawCamera.bundle uses exactly this set)

`CGImagePluginGetOptions`, `CGImagePluginGetProperties`, `CGImagePluginGetMetadata`, `CGImagePluginGetSession`,
`CGImagePluginSetImage`, `CGImagePluginSetImageBlockProc`, `CGImagePluginSetBandProc`,
`CGImageReadSession{GetSize,GetBytesAtOffset,GetBytePointer,ReleaseBytePointer,IsFinal,CreateFILE,GetFilePath,Seek,Rewind,SkipBytes}`.

`CGImagePluginSetImageBlockProc(plugin, info, geometry, callbacks)`: `info` must begin with a
`CFMutableDictionaryRef` (ImageIO calls `exit(0)` otherwise) and `geometry` is passed by value:

```c
struct IIOGeometry {            /* x86_64 offsets */
    size_t width, height;       /* 0x00 0x08  each 1 ... 1,000,000 */
    size_t bitsPerComponent;    /* 0x10       1 ... 32 */
    size_t bitsPerPixel;        /* 0x18       bpc ... 640 */
    size_t bytesPerRow;         /* 0x20       0 = computed, <= 80,000,000 */
    uint32_t colorModel;        /* 0x28       'RGB ', 'GRAY', 'CMYK' */
    CGColorSpaceRef space;      /* 0x30 */
    uint32_t bitmapInfo;        /* 0x38 */
    uint8_t isFloat, flag1, flag2, flag3;  /* 0x3c..0x3f */
};
```

`CGImagePluginSetImage(plugin, CGImageRef)` retains a finished `CGImage` for the index.
`CGImagePluginGetMetadata(plugin)` returns the image's mutable metadata object. Format readers merge
parsed metadata into it with the local `CGImageMetadataMerge(destination, source, replace)` helper.
The local `CGImageMetadataCreateFromLegacyProps` converts the standard TIFF/EXIF/GPS/IPTC
property dictionaries first. ImageIO Plus resolves all three from ImageIO's symbol table for PSD
metadata compatibility.

## libJPEG ABI facts

* `jpeg_CreateDecompress(cinfo, 62, 0x278 /* i386 0x1d0 */)`,
  `jpeg_CreateCompress(cinfo, 62, 0x208 /* i386 0x174 */)`: the libjpeg 6b ABI.
* `__cg_switch_color_deconverter(cinfo, fn)` swaps `cinfo->cconvert->color_convert` and returns
  the previous function; `NULL` installs a no-op converter. ImageIO uses it to skip rows.

## Destination side

`CGImageDestinationCopyTypeIdentifiers` lists a record when slot 11 (Write) is set and slot 10 is
non-zero. `CGImageDestinationFinalize` checks the image count against slot 9, then calls

```c
bool Write(CGImageWriteSessionRef session, CFDictionaryRef destinationProperties,
           CFArrayRef images /* CGImagePixelDataProviderRef */, CFArrayRef imageProperties);
```

and finalizes the session. Local helpers an out-of-ImageIO writer needs:
`CGImagePixelDataProviderGetSourceImage(provider) -> CGImageRef` and
`size_t CGImageWriteSessionPutBytes(session, const void *, size_t)`.

## Other ImageIO builds

ImageIO is not in the dyld shared cache, so its mapped `__LINKEDIT` carries the full symbol table,
local symbols included. libImageIOPlus does not check which ImageIO build it is in. It resolves
every private symbol it uses by name, and before changing ImageIO's plug-in list it checks the
records' layout (`originalRecordsValid` in `src/ImageIOPlus/Registry.c`): the records that live in
ImageIO must be exactly the 22 known types, once each, and each must hold its type identifier,
Identify and Init in the slots of the 13-slot `CGImagePluginInfo`. A build that fails either
check is left alone, and a message is logged. Changing one record's type string in a copy of
13F1911's ImageIO is refused this way, and ImageIO then works as stock.

Every Mavericks ImageIO that could be obtained has the same internals:

| System | Source | ImageIO | x86_64 UUID | i386 UUID |
|---|---|---|---|---|
| 10.9.2 | OS X 10.9.2 Update (Combo) | 1042 | `6101F33E-CACC-3070-960A-9A2EA4BC5F44` | `677F8044-E8B4-34A8-B7D9-575D7CEA019E` |
| 10.9.3 | OS X 10.9.3 Update (Combo) | 1043 | `C4ADE5B1-A540-34E1-A043-118185489C9D` | `3AA4C524-1B31-39AC-A641-189D0D6EA427` |
| 10.9.5 13F34 | the OS X Mavericks installer | 1044 | `3BCCF2AE-CF1F-3324-A371-DF0A42C841A2` | `D48549F6-CD49-30FA-A4CD-85166A66D830` |
| 10.9.5 + Security Update 2015-006 | the update | 1046 | `3E7720A1-8902-36F1-A8A4-870ADBF165DD` | `4C3503FD-0C9A-36B3-8060-32CC14BF5A13` |
| 10.9.5 + Security Update 2015-008 | the update | 1048 | `FDFAFDEA-3559-330F-9578-40F4F62F51B3` | `C8B2FC0D-DC37-3110-B9DC-D2AA4330A0AF` |
| 10.9.5 13F1911 (Security Update 2016-004) | installed | 1052 | `6BFA69B9-A607-39BC-B302-E2E92E5BC7F3` | `5AD0F882-5C0D-33F8-A893-0390AF936213` |

Compared with 1052, on both architectures, each has the same 22 records with the same slot
contents, every symbol libImageIOPlus resolves, the same 132 imports from the seven codec dylibs
(all exported by ImageIO Plus's replacements; Apple's codec dylibs of 13F34 export nothing those
lack), and reads the TIFF handle at the same offsets (0x5c, 0x78, 0x82 on x86_64). Between 17 and
66 functions differ in size: security fixes (SGI, TIFF, EXIF parsing) or alignment padding. The
functions libImageIOPlus calls that 10.9.2 changes (the read-session accessors and
`CGImageReadGetInfo`/`SetInfo`) have identical code, differing only in padding.

Run-time test: each build's ImageIO loaded in place of the system's with `DYLD_FRAMEWORK_PATH`
and ImageIO Plus's libraries with `DYLD_LIBRARY_PATH`, on 13F1911's other frameworks. On every build
and both architectures the three replacement readers and the new formats register, the DNG gate
runs, and the 635-file test corpus decodes exactly as on 1052. GC and manual-reference-counting
runs agree. One artefact of running a relocated ImageIO: it finds `libOpenEXR.dylib` through its
bundle by identifier, which in some relocated copies resolves to no bundle, so OpenEXR files do
not open there with Apple's library or ImageIO Plus's; with a copy that resolves (13F34's base
system copy) OpenEXR reads and writes as on 1052. Not obtained: 10.9.0, 10.9.1, 10.9.4 and the
other security updates.
