# libJP2.dylib ABI specification (Mac OS X 10.9.5, build 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libJP2.dylib`
(fat i386 + x86_64). It links only CoreFoundation, libc++ and libSystem.

The library is Apple's C wrapper (`JP2LibDecompress.cpp`, `JP2LibCompress.cpp`, `kdu_image.h`)
around a **modified Kakadu v5.2.1** (strings `Kakadu-v5.2.1`, paths
`/SourceCache/ImageIO/ImageIO-1052/libJP2-5.1/...`). The only in-box client is ImageIO-1052
(`Plugins/imageJP2.c`).

Evidence comes from three sources:

* static disassembly (`otool -tV`, `xcrun unwinddump` for LSDAs, and a small LSDA parser for
  try ranges);
* ImageIO's call sites;
* **empirical tests.** A harness `dlopen`s the real library on this machine, on both archs, and
  calls every export directly. It used files written by ImageIO itself and hand-crafted variants
  (raw `.j2k`, palette, enumerated colour spaces, altered precision and signedness).

Addresses are x86_64 unless marked `i386:`. **[verified]** means the behaviour was observed at
run time. **[static]** means it was derived from disassembly only. **[uncertain]** marks guesses.

Scratch artefacts (not part of the deliverable) are in
`/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad/jp2t/`
(`dec.c`, `enc.c`, `gen.c` and the test images). The disassembly dumps are in `.../scratchpad/jp2/`.

---

## 0. Summary of surprises

1. **There is no opaque handle on the decode side.** The caller allocates one plain struct of
   0xB8 bytes (x86_64) or 0x64 bytes (i386). It holds the I/O callbacks, the inputs, the outputs
   and a `storage` pointer that libJP2 fills. ImageIO passes the *same pointer twice* to
   `_cg_JP2SetupDecompressor(info, info)`. The read/seek callback block is simply the first 0x28
   bytes of that struct. ImageIO reaches its data through `CGImageReadSession` callbacks
   (`MyRead`/`MySeek`), not through a memory buffer.
2. **Output is always 8 bits per component, interleaved, in RGB(A) byte order.** The row stride
   is `size_x * bitsPerPixel/8` (the *block* width, not `info->rowBytes`). Apple patched the
   Kakadu compositor to write packed 1/2/3/4/N-byte pixels into the caller's buffer
   (`MyRegionCompositor`/`MyCompositorBuf`, `kdu_region_decompressor::process(uint8*, ...)` at
   0x7fa7e). 16-bit and other depths are rescaled to 8 bits. Signed data is level-shifted.
3. **Reduced-resolution ("thumbnail") decoding is set at Setup time.** It is controlled by
   `maxDimension` and `subsample` in the struct. `width`/`height` returned by Setup are the
   **reduced** dimensions, and all block coordinates are in reduced space.
4. **`_cg_JP2GetDisplayResolution` is a stub that always returns 72×72.** The encoder's
   `_cg_JP2CompressorSetDisplayResolution` writes the dpi numbers unconverted into the `resd`
   box, whose unit is pixels per metre. So 300 dpi is stored as 300 px/m (7.62 dpi), and
   `HR = x*x/y` (bug).
5. **Kakadu errors are C++ exceptions (`throw int(-1)`).** Apple's `kdu_error::~kdu_error`
   always throws, at 0x399e2. Setup, ResetSource and DecompressBlock catch everything. **Other
   exports, notably `_cg_JP2CompressorProcessImage`, let exceptions escape** into ImageIO's C
   code, which has no handlers. Some invalid arguments hit `assert()` and abort.
6. **Ownership is unusual.** `TearDownDecompressor` `CFRelease`s `info->ctx`. The compressor
   `CFRelease`s `callbacks->ctx` and `imageInfo->icc` without ever retaining them. Ownership is
   transferred in both cases.
7. **Colour handling is asymmetric.** ICC-based images are passed through unconverted, with the
   profile handed back as CFData. **Enumerated non-sRGB spaces** (sYCC, YCbCr, PhotoYCC, CMY,
   CIELab, ROMM, YPbPr, esRGB, esYCC) **are converted to RGB inside Kakadu** [verified]. CMYK
   passes through as 4 channels.
8. **Palette images are not expanded.** If a `pclr` with ≤256 entries of 8-bit LUTs is present,
   the decoder outputs **raw index bytes**, and `_cg_JP2GetPalette` returns the LUT for
   `CGColorSpaceCreateIndexed`.
9. **The encoder is always the same configuration:** one tile, one quality layer, 5 DWT levels,
   64×64 code-blocks, LRCP, 8-bit unsigned input only. Quality is set by a byte budget
   `floor((q1024/128 + 0.01) * W*H/8)`, plus Kakadu's visual (CSF) band weights for YCC.

---

## 1. Common types

```c
#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <stdint.h>

/* C symbol names are _cg_JP2... (Mach-O: __cg_JP2...). All are extern "C", default
   cdecl (i386) / SysV (x86_64). No symbol versioning. */

typedef size_t (*JP2ReadProc) (CFTypeRef ctx, void *buf, size_t count);       /* returns bytes read  */
typedef long   (*JP2SeekProc) (CFTypeRef ctx, long absoluteOffset);           /* return value ignored */
typedef size_t (*JP2WriteProc)(CFTypeRef ctx, const void *buf, size_t count); /* returns bytes written */
```

The callback ABI details below are [static] and were exercised by the harness [verified].

* `read`: libJP2 calls it as `read(ctx, buf, n)` with `n` an `int` that is sign-extended to
  `size_t`. Only the low 32 bits of the result are used (Kakadu `int`). A result below `n` means
  end of data to Kakadu. `MyJP2Source::read` (0x3b28a) adds the **requested** `n`, not the
  returned count, to its internal position.
* `seek`: libJP2 calls it as `seek(ctx, baseOffset + pos)`, an absolute offset. It ignores the
  result and always reports success (`MyJP2Source::seek` 0x3b2a4). **On i386 both the offset and
  `pos` are 32-bit** (i386: 0x3f458 truncates the `kdu_long`), so i386 cannot address files
  above 4 GB.
* `write`: libJP2 calls it as `write(ctx, buf, n)`. The call counts as successful only if the
  result equals `n` (`MyJP2CompressedTarget::write` 0x82242).
* The source capabilities are `KDU_SOURCE_CAP_SEQUENTIAL|KDU_SOURCE_CAP_SEEKABLE` (3) at
  0x3b27e. `get_pos` is not overridden.
* Kakadu issues many small reads; the palette test did about 800 reads for 800 bytes of `pclr`.
  Callbacks must cope with small reads cheaply.

### 1.1 `JP2Info`: decode state, also used as the encoder's image description

Apple's names from symbols: `MyAccessCallbacks` (the first five fields) and `JP2Storage`. Field
names below are mine. All of it was **[verified]** with `offsetof` on both archs and with live
values read back after Setup.

```c
typedef struct JP2Info {
  /* ---- "MyAccessCallbacks" prefix: caller fills ---- */
  CFTypeRef    ctx;          /* first arg to callbacks; libJP2 CFRetains it internally and
                                CFReleases one caller reference in TearDownDecompressor */
  long         baseOffset;   /* added to every seek (start of the JP2 stream in the file)    */
  JP2ReadProc  read;
  JP2SeekProc  seek;
  JP2WriteProc write;        /* used only by the compressor (see 3.2); ImageIO decode: NULL   */
  /* ---- libJP2 private ---- */
  void        *storage;      /* JP2Storage*, calloc'd by SetupDecompressor                    */
  /* ---- outputs of SetupDecompressor (decode) / inputs (encode) ---- */
  size_t       width;        /* decode: REDUCED width (after scale)                           */
  size_t       height;
  int32_t      colorSpace;   /* Kakadu jp2_colour_space value (= JP2/JPX EnumCS, 100+ = ICC) */
  size_t       numColors;    /* colour channels (palette: number of LUTs)                     */
  CFDataRef    icc;          /* decode: CFDataCreate'd profile or NULL (caller releases)      */
  int32_t      iccLength;
  int32_t      alphaInfo;    /* CGImageAlphaInfo value ("ImageIOAlphaInfo" in Apple symbols) */
  size_t       bitsPerComponent;  /* decode: always 8                                         */
  size_t       numComponents;     /* channels per output pixel                                */
  size_t       bitsPerPixel;
  size_t       bytesPerRow;       /* width*bitsPerPixel/8 for the whole (reduced) image       */
  /* ---- decode: destination ---- */
  CFMutableDataRef outData;  /* optional: used only if outBuffer==NULL; CFReleased at teardown*/
  void        *outBuffer;    /* destination for DecompressBlock (caller owns)                */
  /* ---- decode: inputs read by SetupDecompressor ---- */
  size_t       maxDimension; /* thumbnail target (0 = full size; effective only if >= 16)     */
  size_t       subsample;    /* kCGImageSourceSubsampleFactor (0/1 = none)                    */
  bool         premultiplied;/* output: alpha is premultiplied                                */
  bool         preferRGB32;  /* input: kCGImageSourceShouldPreferRGB32; libJP2 may clear it  */
  bool         abortOnReadError; /* input to DecompressBlock (ImageIO's progressive path)     */
  int32_t      readStatus;   /* set non-zero BY THE CALLER'S read callback on a short read;  */
                             /* zeroed by DecompressBlock                                     */
  long         reserved;     /* zeroed by DecompressBlock, otherwise unused [uncertain]      */
  bool         palette;      /* output: indexed image, use _cg_JP2GetPalette                  */
} JP2Info;
```

| field | x86_64 | i386 | written by |
|---|---|---|---|
| ctx | 0x00 | 0x00 | caller |
| baseOffset | 0x08 | 0x04 | caller |
| read | 0x10 | 0x08 | caller |
| seek | 0x18 | 0x0C | caller |
| write | 0x20 | 0x10 | caller (encode) |
| storage | 0x28 | 0x14 | Setup |
| width | 0x30 | 0x18 | Setup |
| height | 0x38 | 0x1C | Setup |
| colorSpace (int32) | 0x40 | 0x20 | Setup |
| *(pad)* | 0x44 | — | |
| numColors | 0x48 | 0x24 | Setup |
| icc (CFDataRef) | 0x50 | 0x28 | Setup |
| iccLength (int32) | 0x58 | 0x2C | Setup |
| alphaInfo (int32) | 0x5C | 0x30 | Setup |
| bitsPerComponent | 0x60 | 0x34 | Setup (=8) |
| numComponents | 0x68 | 0x38 | Setup |
| bitsPerPixel | 0x70 | 0x3C | Setup |
| bytesPerRow | 0x78 | 0x40 | Setup |
| outData | 0x80 | 0x44 | caller |
| outBuffer | 0x88 | 0x48 | caller |
| maxDimension | 0x90 | 0x4C | caller |
| subsample | 0x98 | 0x50 | caller |
| premultiplied (bool) | 0xA0 | 0x54 | Setup |
| preferRGB32 (bool) | 0xA1 | 0x55 | caller; Setup may clear it |
| abortOnReadError (bool) | 0xA2 | 0x56 | caller |
| readStatus (int32) | 0xA4 | 0x58 | caller's read callback; zeroed by Block |
| reserved (long) | 0xA8 | 0x5C | zeroed by Block |
| palette (bool) | 0xB0 | 0x60 | Setup |
| **sizeof** | **0xB8** | **0x64** | ImageIO `calloc(0xb8)` at 0x46550 (i386: `calloc(0x64)` at 0x4874e) |

How ImageIO fills it (`_initImageJP2`, 0x464b3) [static]:

* `ctx` is a `CFMutableDictionary` holding `@"kReadSessionKey"` → the `CGImageReadSession`, and
  `@"kReadStatusKey"` → a `CFNumber` (kCFNumberSInt64Type) whose value is the **address** of
  `info->readStatus`.
* `baseOffset` is the plugin's image offset. `read` is `_MyRead` (0x476a5), which calls
  `CGImageReadSessionGetBytes` and, on a short read, does `*(int*)status = -1`. `seek` is
  `_MySeek` (0x47716), which calls `CGImageReadSessionSeek(s, off, SEEK_SET)`. `write` is NULL.
* `preferRGB32 = (options[kCGImageSourceShouldPreferRGB32] == kCFBooleanTrue)`.
* `subsample = options[kCGImageSourceSubsampleFactor]` (CFIndex).
* `maxDimension` is the third argument of `_initImageJP2`. `__CGImagePluginInitJP2Thumb`
  clamps the requested thumbnail size to [160, 320]; `__CGImagePluginInitJP2` passes its own
  `rdx` through.

### 1.2 `JP2Storage` (libJP2 private; for reference only)

`calloc(1, 0x38)` at 0x3a615 (i386: `calloc(0x24)`). Layout: `[0]` MyJP2Source*
(kdu_compressed_source), `[1]` jp2_family_src*, `[2]` jpx_source*, `[3]` MyRegionCompositor*
(kdu_region_compositor subclass, 0x228 bytes). Then `kdu_dims` (16 bytes) at 0x20 (i386 0x10)
for the composition dims, and `float scale` at 0x30 (i386 0x20). A replacement is free to put
anything here; ImageIO only tests the pointer for NULL (`copyImageBlockSetJP2` 0x47910) and sets
it to NULL (0x484fd).

### 1.3 `JP2CompressionSettings` (12 bytes on both archs)

```c
typedef struct JP2CompressionSettings {
  uint16_t lossy;        /* +0 : quality != 100                       -> Creversible = !lossy */
  uint16_t reserved0;    /* +2 : 0                                                            */
  uint16_t quality1024;  /* +4 : (quality*1024)/100 (C int division) -> byte budget           */
  uint16_t reserved4;    /* +6 : 4, never read [uncertain meaning]                            */
  uint32_t maxBytes;     /* +8 : 0 = derive from quality; else explicit codestream byte cap   */
} JP2CompressionSettings;
```

The compressor reads `+0` (0x81751), `+4` (0x8185a) and `+8` (0x8195a) [static], and the field
values were checked live [verified].

### 1.4 Colour space values (`JP2Info.colorSpace`)

These are Kakadu `jp2_colour_space`: 0 bilevel1, 1 YCbCr1, 3 YCbCr2, 4 YCbCr3, 9 PhotoYCC,
11 CMY, 12 CMYK, 13 YCCK, 14 CIELab, 15 bilevel2, **16 sRGB, 17 sLUM, 18 sYCC**, 19 CIEJab,
20 esRGB, 21 ROMM-RGB, 22 YPbPr60, 23 YPbPr50, 24 esYCC, **100 iccLUM, 101 iccRGB, 102 iccANY**,
200 vendor.

ImageIO maps them like this (0x468b8–0x46965): 12 → GenericCMYK; 17 → GenericGrayGamma2_2;
18 → sRGB; 100/101/102 → `ImageIO_CreateICCBasedColorSpaceWithProfileData(icc)`, with a fallback
on numColors (1 Gray, 3 RGB, 4 CMYK). Every other value, including 16, gives a NULL colour
space, except for 256×256 and 512×512 square images, which get GenericRGB (ICNS icons).

---

## 2. Decoder exports

All decode functions take the `JP2Info*` described above. None of them locks anything, so one
`JP2Info` must not be used from two threads at once. Separate instances are independent: the
wrapper has no mutable globals, the compositor is created with `kdu_thread_env* = NULL` (so the
decode runs single-threaded on the calling thread), and libJP2 has no `__mod_init_func`. Kakadu's
MQ tables are filled lazily with constant data (`mq_decoder::start` 0x39b02), which is a benign
race.

### 2.1 `int _cg_JP2SetupDecompressor(JP2Info *callbacks, JP2Info *info)` (0x3a5fe)

ImageIO calls this with `callbacks == info` (0x467dc). libJP2 reads the five callback fields from
`callbacks` and everything else from `info`. It returns **0** on success and **-1** on failure.

What it does:

1. `info->storage = calloc(0x38)`. This happens *before* anything can fail, and the storage is
   left in place on failure, so the caller must still call `_cg_JP2TearDownDecompressor`.
2. `OpenJP2Input` (0x3a244):
   * creates `MyJP2Source` (CFRetain(ctx), position 0, then `seek(ctx, baseOffset)`);
   * opens `jp2_family_src` on it and calls `jpx_source::open(src, /*return_if_incompatible*/true)`;
   * if that returns ≥ 0 (JP2 or JPX), creates the compositor on the jpx_source;
   * otherwise closes the family source, seeks back to 0 and creates the compositor on the
     **raw codestream**.

   The compositor is `kdu_region_compositor::create(..., 256000 /*cache bytes*/)`.
3. Calls `add_compositing_layer(0, empty, empty, false, false, false, 0, 2)`, so only
   **compositing layer 0** is ever shown.
4. Derives the image description:

   **Raw codestream** (0x3a68f):
   * `numColors = numComponents = get_num_components()`.
   * `colorSpace = (n == 3) ? 16 /*sRGB*/ : 17 /*sLUM*/`. Even 4-component codestreams report 17.
   * `alphaInfo = (preferRGB32 && n == 3) ? 5 /*NoneSkipLast*/ : 0`.
   * There is no ICC. The output carries only the first 1 or 3 components. **[verified]**: a
     4-component `.j2k` decoded to RGB plus a 0xFF filler, at 32 bpp.

   **JP2/JPX** (0x3a6e5):
   * Throws `int(-1)` (caught, so Setup returns -1) if `access_layer(0)` is NULL.
   * Iterates the `colr` boxes. The first one is always taken; later ones are taken only if they
     are ICC-based (100/101/102). Taking one sets `colorSpace`, `numColors = get_num_colours()`,
     `iccLength`, and replaces `info->icc` with `CFDataCreate(profile)` (the old one is
     released). So **the last ICC colr wins.**
   * `opacity = has_opacity() || has_premultiplied_opacity()`.
   * If `colorSpace` is 17 or 100 (grey), libJP2 clears `info->preferRGB32`.
   * `alphaInfo` = 1 (PremultipliedLast) if the opacity is premultiplied, else 3 (Last) if there
     is opacity, else 5 (NoneSkipLast) if `preferRGB32`, else 0.
   * `numComponents = channels.get_num_colours() + opacity`. `premultiplied` is set accordingly.
   * **Palette:** if codestream 0 has a `pclr` with ≥1 LUT and ≤256 entries, then
     `numComponents = 1`, `numColors = number of LUTs`, `palette = true`. At that point it
     calls `set_single_component(0, 1, 1)`, and decode yields index bytes [verified].
5. If `palette` is set, calls `set_single_component` (0x3a861).
6. `_JP2SetOptimalScalingFactor` (0x3a440) picks the reduction (details in 2.10).
7. `width`/`height` are set to the scaled composition size.
   * `bitsPerComponent = 8`.
   * `bitsPerPixel = preferRGB32 ? 32 : numComponents*8`. **Note:** `preferRGB32` is honoured
     even for palette or CMYK images.
   * `bytesPerRow = width*bitsPerPixel/8`.
8. Return value: −1 if the scale search failed. In that case it prints
   `"get_total_composition_dims never succeeded"` to stderr.

Exceptions: a catch(...) covers 0x3a62b–0x3a994 (LSDA 0xb41f4); the handler closes the family
source and returns −1 (0x3a7fa). The `calloc` is not checked for NULL.

Observed results [verified]:

| file | cs | numColors | ncomp | bpp | alpha | notes |
|---|---|---|---|---|---|---|
| RGB + sRGB ICC | 101 | 3 | 3 | 24 | 0 | icc len 3144 |
| RGBA straight | 101 | 3 | 4 | 32 | 3 | |
| RGBA premultiplied | 101 | 3 | 4 | 32 | 1 | premultiplied=1; data returned premultiplied |
| Gray + ICC | 100 | 1 | 1 | 8 | 0 | preferRGB32 forced false |
| Gray+alpha | 17 | 1 | 2 | 16 | 3 | output G,A |
| RGB, preferRGB32 | 101 | 3 | 3 | 32 | 5 | 4th byte = 0xFF |
| raw .j2k, 3 comps | 16 | 3 | 3 | 24 | 0 | |
| raw .j2k, 4 comps | 17 | 4 | 4 | 32 | 0 | bytes = c0,c1,c2,0xFF |
| palette (pclr 256×3) | 16 | 3 | 1 | 8 | 0 | palette=1 |
| CMYK enum | 12 | 4 | 4 | 32 | 0 (5 with RGB32) | raw CMYK bytes |
| enum 19 (CIEJab) | — | | | | | Setup −1 |
| unknown enum 30 | 12 | 4 | | | | reported as CMYK |
| CMYK enum **plus** cdef opacity (inconsistent) | — | | | | | Setup −1; later calls on that info crash |

### 2.2 `int _cg_JP2DecompressBlock(JP2Info *info, int x, int y, int w, int h)` (0x3aaa7)

This decodes the rectangle `(x, y, w, h)`, given in **reduced-image coordinates**, into
`info->outBuffer`. If `outBuffer` is NULL it falls back to `CFDataGetBytePtr(info->outData)`.

* **If both are NULL it returns 0 without decoding** (0x3aaf6).
* It **asserts** (`__assert_rtn`, i.e. abort) unless `x >= 0 && x+w <= width`,
  `y >= 0 && y+h <= height`, `0 < w <= width` and `0 < h <= height` (JP2LibDecompress.cpp lines
  677–680) [verified abort].
* **Buffer layout** [verified]: `h` rows of `w * (bitsPerPixel/8)` bytes, **tightly packed**
  (no padding, stride based on the block width). Channels are interleaved in order
  R,G,B[,A] / C,M,Y,K / Gray[,A] / index.
* With `bitsPerPixel == 32` and only 3 colour channels, the 4th byte is filled with 255. Grey or
  palette data under RGB32 is replicated into R=G=B, with 255 in the 4th byte.
* Samples are 8-bit unsigned. Higher precision is rounded down, approximately
  `(v + 2^(p-9)) >> (p-8)`: 12-bit, 16-bit [verified]. Lower precision is expanded to the full
  range: 4-bit → v*17 and 1-bit → 0/255 [verified]; other depths are not tested. Signed
  components get `2^(p-1)` added [verified with signed 8-bit]. Components sub-sampled in the
  codestream are resampled to the image grid by Kakadu [static, untested].
* The alpha channel is passed through, premultiplied if the file says so. ImageIO then calls its
  own `fixPremultipliedData` when `alphaInfo == 1`.
* Colour conversion happens inside Kakadu for enumerated YCC, Lab and other non-RGB spaces (see
  §4); ICC data is not converted [verified with Adobe RGB and Generic RGB].
* Implementation (Apple-modified Kakadu):
  * set the compositor surface to `kdu_dims{pos=(y,x), size=(h,w)}`;
  * `MyRegionCompositor::allocate_buffer` (0x3af2e) wraps `outBuffer` as a
    `kdu_compositor_buf` with a pixel gap of `bitsPerPixel/8` and a row gap of `w`;
  * zero `readStatus` and `reserved`;
  * loop `process(w*h*Bpp, region)` until `is_processing_complete()`. After each step, if
    `abortOnReadError && readStatus != 0`, return −1. That is the incremental-loading abort;
  * finally `compositor->reset()` and detach the buffer.
* Return: 0 on success, −1 on any Kakadu error (catch(...) over 0x3ab4c–0x3abda and
  0x3ac20–0x3ac28; LSDA 0xb4284). A truncated mid-codestream file generally gives −1 [verified];
  a file truncated just after the main header returned 0 (pixel content not checked).
* The quality-layer limit set by `DecompressLayer` is **sticky** for later Block calls.
* `compositor->reset()` is outside the try range, so an exception there would escape.

### 2.3 `int _cg_JP2DecompressLayer(JP2Info *info, int maxLayers, int x, int y, int w, int h)` (0x3aa5b)

Calls `compositor->set_max_quality_layers(maxLayers)` and then tail-calls DecompressBlock. It has
no LSDA. `maxLayers <= 0` behaved like "all layers" [verified on 1-layer files].

### 2.4 `int _cg_JP2DecompressBand(JP2Info *info, int y, int h)` (0x3ace6)

Equivalent to `_cg_JP2DecompressBlock(info, 0, y, (int)info->width, h)`. ImageIO does not use it.

### 2.5 `int _cg_JP2GetMaxQualityLayers(JP2Info *info)` (0x3acd4)

Returns `compositor->get_max_available_quality_layers()`, i.e. the number of quality layers in
the codestream (1 for every file Apple writes). It has no NULL checks and no LSDA.

### 2.6 `int _cg_JP2GetTileSize(JP2Info *info, int *tileW, int *tileH)` (0x3a9d3)

Writes the **full-resolution** tile partition size from `get_tile_partition` (untiled files give
the image size; this is not scaled by the reduction [verified]). Returns 0. If `info` or
`info->storage` is NULL, it writes 0/0 and returns −1. There is no exception handler.

### 2.7 `void _cg_JP2GetDisplayResolution(JP2Info *info, float *xdpi, float *ydpi)` (0x3ad41)

**A stub.** It writes `72.0f` (0x42900000) to both pointers and ignores `info` and the file's
`res` boxes.

### 2.8 `uint8_t *_cg_JP2GetPalette(JP2Info *info, int maxComps, int *numEntries, int *numComps)` (0x3ad53)

* Sets `*numEntries = *numComps = 0` and returns NULL unless `info`, `info->palette` and
  `storage` are set and codestream 0 has a `pclr`.
* `nc = min(num_luts, maxComps)`. If any LUT `c < nc` has a bit depth other than 8, it returns
  NULL (the counts stay 0).
* Otherwise it `malloc`s `entries*nc` bytes, **interleaved** as `out[i*nc + c]`. Each value is
  `(lut16 + 0x1000) >> 5`, where the LUT comes from `jp2_palette::get_lut` in Kakadu's
  `kdu_sample16` fixed-point format. That is the 8-bit entry value. It then sets the counts and
  returns the buffer.
* **The caller frees the buffer with `free()`.** ImageIO passes
  `maxComps = CGColorSpaceGetNumberOfComponents(base)` and then calls
  `CGColorSpaceCreateIndexed(base, numEntries-1, table)` and `free()` (0x46a20).
* There is no exception handler.

### 2.9 `int _cg_JP2ResetSource(JP2Info *info)` (0x3a123)

Re-opens the stream from the beginning without recomputing anything:

* `_cg_JP2TearDownJP2Storage(info)`, then `OpenJP2Input(info, info->storage)` (which seeks to
  `baseOffset`);
* `add_compositing_layer(0, ...)`, then `set_scale(storage->scale)`, the scale saved by Setup;
* `set_single_component` again if `palette`.

`width`, `height`, `icc` and the other description fields are untouched. Returns 0, or −1 if it
caught an exception (catch(...) 0x3a13c–0x3a1bc). The first TearDown call is outside the try
range. It crashes if `storage` is NULL. ImageIO calls `CGImageReadSessionRewind` before it.

### 2.10 Scale selection (`_JP2SetOptimalScalingFactor`, 0x3a440) [static and verified]

```
s = 1.0
if (subsample >= 2)        s = 0.5^floor(log2(subsample))      // 2,3 -> 1/2 ; 4..7 -> 1/4 ...
if (maxDimension >= 16)    while (W*s*0.5 >= maxDimension || H*s*0.5 >= maxDimension) s *= 0.5
s = max(s, 1/64)
loop: set_scale(s); if get_total_composition_dims ok -> done
      else s *= 2, retry while s <= 1   // e.g. 5 DWT levels cap at 1/32
reduced size = ceil(W*s) x ceil(H*s)
```

Measured on a 1200×900 image:

| setting | result |
|---|---|
| sub 2 | 600×450 |
| sub 3 | 600×450 |
| sub 4 | 300×225 |
| sub 64 | 38×29 (capped at 1/32) |
| max 160 | 300×225 |
| max 320 | 600×450 |
| max 600 | 600×450 |
| max 15 | full size |

A 37×23 image with max 16 gave 19×12. **Kakadu uses only dyadic DWT-level dropping here; there
is no resampling.**

### 2.11 `void _cg_JP2TearDownJP2Storage(JP2Info *info)` (0x3a1df)

If `storage` is set:

1. `jp2_family_src::close()`;
2. delete the jpx_source, the MyJP2Source (which does `CFRelease(ctx)`, balancing its retain),
   the compositor and the family source.

It does **not** free `storage` and does **not** NULL the fields, so calling it twice is a double
free. ImageIO calls it once, after a failed Reset, and then sets `storage = NULL` itself
(0x484f0), which leaks the 0x38-byte block.

### 2.12 `void _cg_JP2TearDownDecompressor(JP2Info *info)` (0x3acfc)

1. If `storage` is set: `TearDownJP2Storage` and `free(storage)`. The field is not NULLed.
2. `CFRelease(info->ctx)`. This is **unconditional**, so it crashes if `ctx` is NULL. It consumes
   the caller's reference.
3. If `info->outData` is set: `CFRelease(info->outData)`.

It does not free `info` and does not release `info->icc`. ImageIO releases `icc` (0x48544) and
frees `info` itself.

### 2.13 Exceptions crossing the C boundary (decode)

| function | protection |
|---|---|
| Setup, ResetSource, DecompressBlock/Band/Layer | catch(...) → −1 |
| GetTileSize, GetMaxQualityLayers, GetPalette, DecompressLayer's `set_max_quality_layers`, both TearDowns, Block's final `reset()` | **no handlers**; a Kakadu `int` exception would propagate |

ImageIO's JP2 plugin is C with no LSDAs (`unwinddump`), so an escaping exception reaches
`std::terminate` unless an outer C++ caller catches it. **A replacement should never throw.**
It should return the documented error codes; returning 0 for counts is fine.

---

## 3. Compressor exports

### 3.1 `void _cg_JP2InitCompressionSettings(JP2CompressionSettings *s, int quality)` (0x80f12)

Here `quality` is 1…100.

* `s->lossy = (quality != 100)`;
* `s->reserved0 = 0`;
* `s->quality1024 = (quality << 10) / 100`;
* `s->reserved4 = 4`;
* `s->maxBytes = 0`.

### 3.2 `int _cg_JP2CompressorSetup(...)` (0x80f55)

```c
int _cg_JP2CompressorSetup(size_t (*getBytes)(void *srcInfo, void *buf, size_t count),
                           void *srcInfo,
                           const JP2Info *callbacks,      /* uses ->ctx and ->write only        */
                           const JP2Info *imageInfo,      /* memcpy'd (0xB8 / 0x64 bytes)        */
                           const JP2CompressionSettings *settings,
                           void **outHandle);
```

This prototype was confirmed by calling it directly on both archs [verified].

* Returns 0, or **−108** (`memFullErr`) if the state `calloc` fails. `*outHandle` is written
  first, so it is NULL on that failure.
* The state is `calloc(0x118)` (i386: 0x9C) and is **opaque**. Its layout, for reference:
  `[0..0xB7]` copy of `imageInfo`, +0xB8 settings, +0xC8 getBytes, +0xD0 srcInfo,
  +0xD8 `MyJP2CompressedTarget`, +0xE0 `jp2_family_tgt`, +0xE8 `jp2_target`, +0xF0
  `kdu_image_in`. On i386: +0x64 settings, +0x70 getBytes, +0x74 srcInfo, +0x78/7C/80/84 the
  same objects.
* Fields used from `imageInfo`: `width`, `height`, `numColors`, `icc`, `alphaInfo`,
  `numComponents`, `bitsPerPixel`, `bytesPerRow`. `bitsPerComponent` is ignored; the data is
  assumed to be **8-bit**.
* **Ownership:**
  * `callbacks->ctx` is *not* retained, but it is `CFRelease`d when the target is destroyed in
    TearDown. ImageIO `CFRetain`s the write session first (0x47247).
  * `imageInfo->icc` is not retained but is `CFRelease`d in TearDown. ImageIO passes the +1
    result of `CGColorSpaceCopyICCProfile`.
* Builds `kdu_image_in` (`getBytes`, `srcInfo`, `width`, `bytesPerRow`, `bitsPerPixel`, a line
  buffer of `bytesPerRow` bytes; the buffer allocation asserts that `bytesPerRow > 0`) with
  channel byte offsets chosen from `alphaInfo` (`SetChannelOffsets` 0x8115c):

  | alphaInfo | component byte offsets |
  |---|---|
  | 0 None, 5 NoneSkipLast, and others | {0, 1, 2, –} |
  | 1 PremultipliedLast, 3 Last | {0, 1, 2, 3} |
  | 2 PremultipliedFirst, 4 First | {1, 2, 3, 0} |
  | 6 NoneSkipFirst | {1, 2, 3, –} |

  The pixel stride is `bitsPerPixel/8`. Quirk: grey with AlphaFirst reads alpha from byte 2.
* Opens a `jp2_family_tgt` on `MyJP2CompressedTarget{ctx, write}` and a `jp2_target`. It is not
  exception-protected (cleanup-only LSDA).

### 3.3 `int _cg_JP2CompressorProcessImage(void *handle)` (0x81327)

Returns 0 on success. It returns −1 if the target never opened, for an unsupported colour model
(`numColors` not 1 or 3 when there is no ICC: "Error: Unsupported color model..."), or when
`write_header`/`open_codestream` threw. **Any other Kakadu error propagates as a C++ exception**
(LSDA 0xbb6a8 is cleanup-only except at 0x81586 and 0x81d24).

What it writes [verified by dumping output boxes]:

* **SIZ:** `Scomponents = numComponents`, `Sdims = {height, width}`, `Sprecision = 8`,
  `Ssigned = false`, `Stiles = {height, width}` (**one tile**), tile origin 0.
* **Colour:**
  * if `icc` is set: `jp2_colour::init(bytes, len)`, written as `colr` method 2. If that throws,
    it falls back to sRGB (3 colours) or sLUM (1 colour) and returns −1 after the fallback for
    other counts;
  * otherwise enumerated sRGB(16) for 3 colours or sLUM(17) for 1.
* **Channels:** colour i maps to component i. For alphaInfo ∉ {0, 5, 6}, an opacity mapping to
  component `numColors` is added, plus a premultiplied mapping for alphaInfo 1 and 2. Kakadu
  then writes `cdef` as `(0,0,1)(3,1,0)(1,0,2)(2,0,3)`; the premultiplied case adds `(3,2,0)`.
  Grey+alpha gives `(0,0,0)(1,1,0)`.
* **COD:** `Creversible = !lossy` (5/3 when lossless, 9/7 otherwise), `Clayers = 1`, Kakadu
  defaults (5 levels, 64×64 blocks, LRCP, no precincts). `Cycc` is on when there are ≥3
  components of the same precision, sampling and reversibility.
* **Visual weights:** for 3+ components without user weights, Kakadu `kdu_compress`'s CSF
  `Cband_weights:C0/C1/C2={...}` strings are applied (0x81c9a).
* **Byte budget** (0x8184a): `P = W*H`.

  ```
  if P <= 1024        budget = 0 (no limit)
  else { q = quality1024; if P <= 4096 q = max(q,256); else if P <= 16384 q = max(q,64);
         budget = (q > 1023) ? 0 : floor((q/128.0 + 0.01) * (P/8)) }
  if (settings->maxBytes) budget = maxBytes
  ```

  The result goes to `set_max_bytes(budget)` and `flush(&budget, 1, {0}, trim=true)`. Example:
  1200×900 at q1024 = 204 gives a budget of 216 506 bytes, and the observed `jp2c` was 216 511
  bytes including the 8-byte box header.
* **Rows:** the input is pulled with `getBytes(srcInfo, lineBuf, bytesPerRow)`, once per row,
  top to bottom, via `kdc_flow_control::advance_components` (0x80b64). A short return stops the
  pull. Samples are converted to Kakadu fixed point as `(v<<5) - 4096` or an equivalent
  (`kdu_image_in::get` 0x81232).
* Writes the header, the codestream and `jp2_target::close`, then closes the family target.
  Output goes through `write(ctx, ...)` in about a dozen chunks.

### 3.4 `void _cg_JP2CompressorSetDisplayResolution(void *handle, float xdpi, float ydpi)` (0x820ab)

Calls `jp2_resolution::init(xdpi/ydpi)` and then `set_resolution(xdpi, /*for_display*/true)`.
The result is a **`resd`** box with **VR = xdpi and HR = xdpi²/ydpi**, in the box's unit of
pixels per metre with **no unit conversion**. [verified: (300, 150) gave VR 300 and HR 600;
(72, 72) gave 72 and 72.] ImageIO calls it only when DPIWidth/DPIHeight are present and not both
equal to 72. It calls it **even when Setup failed**, so a NULL handle would crash.

### 3.5 `void _cg_JP2CompressorTearDown(void *handle)` (0x811ba)

Deletes, in order: the jp2_target, the family target, `CFRelease(state->icc)`, the line buffer
and image source, and the target (which does `CFRelease(ctx)`). Then `free(state)`. It does not
check `handle` for NULL, and ImageIO calls it even after a failed Setup.

---

## 4. Supported JPEG 2000 features (the Kakadu wrapper)

* **Input families.** ImageIO identifies two signatures (`__CGImagePluginIdentifyJP2` 0x3807d):
  the JP2 signature box `00 00 00 0C 6A 50 ?? ?? 0D 0A 87 0A`, and a raw codestream starting
  `FF 4F FF 51`. libJP2 tries JP2/JPX through `jpx_source` and otherwise falls back to a raw
  codestream. Both work [verified]. MJ2 is never routed there.
* **JPX.** Opened in compatibility mode, but only compositing layer 0 is rendered.
  Palette/tile queries use codestream 0. JPX animation, compositing and multiple layers are
  ignored. Multiple `colr` boxes are handled (last ICC wins). Fragment tables would be handled by
  Kakadu [uncertain, untested].
* **Colour.**
  * ICC (restricted and any): data is passed raw and the profile is returned.
  * sRGB and sLUM: raw.
  * Converted to RGB by Kakadu [verified]: sYCC, YCbCr1/2/3, PhotoYCC, CMY, CIELab (default
    parameters), ROMM-RGB, YPbPr60/50, esRGB, esYCC.
  * CMYK: 4 raw channels. CIEJab: Setup fails. Bilevel: 1 channel.
* **Channels.**
  * `cdef` opacity and premultiplied opacity are honoured, with alpha placed last.
  * Grey+alpha → 2 bytes per pixel.
  * Raw codestreams carry no alpha.
  * More than 4 output channels: kdrc_stream passes only 4 channel pointers (0x53c2e), so this
    is undefined or likely broken [static].
* **Palette.** ≤256 entries with 8-bit LUTs → index plane plus `GetPalette`. Anything else is
  expanded by Kakadu to colour channels [static]. The index plane is decoded even at reduced
  resolution, where indices are DWT-filtered [verified at 1/2].
* **Bit depth.** 1–16 bit (and beyond) inputs are decoded and delivered as 8-bit. Signed data is
  level-shifted. There is no 16-bit output path.
* **Codestream.** All Part 1 features plus Kakadu 5.2's Part 2 extensions (MCT/MCC/MCO, ATK, DFS,
  ADS classes present). Tiling, precincts, layers and progression orders are all handled by
  Kakadu. HTJ2K (Part 15) is not supported.
* **Encoder.** 8-bit unsigned, 1 or 3 colours (+ optional alpha), one tile, one layer, ICC via
  `colr` method 2, `resd` (buggy units).

---

## 5. How ImageIO drives libJP2

### 5.1 Open (both full image and thumbnail): `_initImageJP2` (0x464b3)

1. Allocate the plugin info (`calloc(0xf8)`) and `info = calloc(0xb8)`; store `info` at plugin
   info +0xE8.
2. Fill the callbacks, `preferRGB32`, `subsample` and `maxDimension` (see §1.1).
3. `_cg_JP2SetupDecompressor(info, info)`. Reject the image if this is non-zero or if
   `width` or `height` > 100000.
4. CMYK fix-ups (0x46852), for `colorSpace == 12 && !palette`: if `numComponents <= 3`, set
   `colorSpace = 16`; else if `alphaInfo != 0 && bitsPerPixel < 5*bitsPerComponent`, set
   `alphaInfo = 0`.
5. Build the colour space (§1.4). For a palette image, use `_cg_JP2GetPalette` with
   `CGColorSpaceCreateIndexed`.
6. Image properties: `width`, `height`, `bitsPerComponent`, `bitsPerPixel`, `bytesPerRow` and
   `alphaInfo`. Call `_cg_JP2GetDisplayResolution` and record DPI 72/72.
7. Block proc:
   * `copyImageBlockSetJP2` (0x477f9) if the read session is final, or if
     `0 < maxDimension < 512` (thumbnails);
   * otherwise the progressive `copyImageBlockSetJP2Prog` (0x48576).

   The tables are at `__DATA,__const` 0x110b40 / 0x110b58.

### 5.2 Normal decode: `copyImageBlockSetJP2`

* **Block size** (`_setJP2BlockSize` 0x493e2):
  * a singleton request decodes the whole image;
  * otherwise `_cg_JP2GetTileSize`, with each dimension clamped to [512, 2048] (2048×2048 if
    the call fails), then clipped to `width`/`height`.
* **For each block in the requested rect:**
  1. `rowBytes = blockW * bitsPerPixel/8`; `buf = ImageIO_Malloc(rowBytes*blockH)`;
     `info->outBuffer = buf`; `info->readStatus = 0`.
  2. If `abortOnReadError` is set: `CGImageReadSessionRewind`, then `_cg_JP2ResetSource`, then
     clear the flag.
  3. `_cg_JP2DecompressBlock(info, x, y, blockW, blockH)`.
  4. If `alphaInfo == 1`, call `fixPremultipliedData`.
  5. Wrap the buffer in a `CGImageBlock` (cached in the read session).
* **On failure:** rewind and `_cg_JP2ResetSource`. If that also fails, call
  `_cg_JP2TearDownJP2Storage` and set `info->storage = NULL`.

### 5.3 Incremental (progressive) decode: `copyImageBlockSetJP2Prog`

1. Set `info->abortOnReadError = 1`, rewind and `_cg_JP2ResetSource`.
2. Set `outBuffer` and `readStatus = 0`.
3. `n = saved layer count` (per-image int array hanging off the read-ref global info).
4. Loop:

   ```
   L = _cg_JP2GetMaxQualityLayers(info)
   do { r = _cg_JP2DecompressLayer(info, n, x, y, w, h);
        if (r == 0) { memcpy(save, buf); n++; }
   } while (r == 0 && n < _cg_JP2GetMaxQualityLayers(info));
   ```

5. On failure, restore the last good copy. Store `n` back.

### 5.4 Thumbnails

These go through the same path with `maxDimension` in [160, 320]
(`__CGImagePluginInitJP2Thumb` 0x475f1). The result is the smallest dyadic reduction whose
larger side is still ≥ `maxDimension` (§2.10); ImageIO scales the rest of the way.
`__CGImagePluginCompareOptionsJP2` treats two option sets as equal only when both
`PreferRGB32` and `SubsampleFactor` match, because both are fixed at Setup.

### 5.5 Encode: `_WriteOneJP2Image` (0x46ca0)

1. Read the image description from `CGImagePixelDataProvider`: width, height, bpc, bpp,
   bytesPerRow, alphaInfo, `numColors = CGColorSpaceGetNumberOfComponents`,
   `icc = CGColorSpaceCopyICCProfile`.
   * The ICC profile is kept only if it is a matrix/TRC RGB-class profile (rTRC/gTRC/bTRC +
     rXYZ/gXYZ/bXYZ) or a grey profile with kTRC. Otherwise it is stripped, with the warning
     "JPEG2000 Baseline format (.jp2) only supports monochrome or matrix-based ICC profiles".
   * `numComponents = numColors + (alphaInfo in 1..4)`.
   * It asserts `numComponents == bpp/bpc`.
2. Quality:
   * `q = kCGImageDestinationLossyCompressionQuality`, default **0.2**.
   * If the key is present: clamp to [0, 1]; then `q<0.03 → 0.01`, `q>=1 → 1`, otherwise
     `q = 1 - cbrt(1-q)`.
   * `_cg_JP2InitCompressionSettings(&s, max(1, (int)(q*100)))`. For example, 1.0 → lossless,
     0.8 → 41, 0.5 → 20.
3. `kCGImageDestinationRequestedFileSize` → `s.maxBytes = max(1, size - 100 - iccLength)`.
4. Callbacks `{ctx = CFRetain(writeSession), 0, 0, 0, write = _MyWrite}`. `_MyWrite` calls
   `CGImageWriteSessionPutBytes`, and `getBytes = _MyImageSourceReader`, which calls
   `CGImagePixelDataProviderGetBytes` with `srcInfo = provider`.
5. Call sequence:
   * `_cg_JP2CompressorSetup(getBytes, provider, &cb, &imageInfo, &s, &h)`;
   * `_cg_JP2CompressorSetDisplayResolution(h, dpiW, dpiH)` when the DPI is not 72/72;
   * if setup returned 0: `_cg_JP2CompressorProcessImage(h)`;
   * `_cg_JP2CompressorTearDown(h)`.

   Success means `ProcessImage == 0`.

---

## 6. Mapping onto OpenJPEG 2.5.4

The source was fetched into
`/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad/re-jp2/`
(tag v2.5.4, sha256 `a695fbe1…7188a`); the API names below were checked against
`src/lib/openjp2/openjpeg.h`.

### 6.1 Export → OpenJPEG implementation

| export | implementation |
|---|---|
| `SetupDecompressor` | Allocate your own storage into `info->storage`. Sniff the signature: JP2 → `opj_create_decompress(OPJ_CODEC_JP2)`, `FF4FFF51` → `OPJ_CODEC_J2K`. Create an `opj_stream_create` stream with read, skip and seek procs layered over `info->read`/`info->seek` (track the position yourself: seek = `info->seek(ctx, base+pos)`, skip = seek forward). Call `opj_set_default_decoder_parameters`, then `opj_setup_decoder`, then `opj_read_header`. Fill `width`/`height` from `image->x1-x0`/`y1-y0`. `numColors`, `colorSpace` and alpha come from your own parse of `jp2h` (§6.2). Then compute the scale exactly as §2.10, with `reduce ≤ numresolutions-1` taken from `opj_get_cstr_info()->m_default_tile_info.tccp_info[].numresolutions`, and report `ceil(W/2^r) × ceil(H/2^r)`. |
| `DecompressBlock` / `Band` / `Layer` | For each call, `opj_set_decoded_resolution_factor(r)` and `opj_set_decode_area(codec, img, x<<r, y<<r, min((x+w)<<r, W), min((y+h)<<r, H))`. The area is in **full-resolution grid coordinates**; check that the decoded comps come out as w×h. Then `opj_decode`, followed by your own conversion to packed 8-bit interleaved pixels (§6.3). For single-tile images the codec can be reused for successive areas (as the 2.5 docs allow). Otherwise re-create the codec, which is what `ResetSource` amounts to. For Layer, set `opj_dparameters_t.cp_layer = maxLayers` **before** `opj_setup_decoder`; changing the layer count means a new codec. Emulate `abortOnReadError` by returning −1 when `readStatus != 0` after (or during) decode. |
| `GetMaxQualityLayers` | `opj_get_cstr_info(codec)->m_default_tile_info.numlayers`, then `opj_destroy_cstr_info`. |
| `GetTileSize` | `cstr_info->tdx`, `tdy`. |
| `GetDisplayResolution` | Return 72/72 (bit-exact with Apple). Optionally parse `res ` yourself; OpenJPEG ignores it (`JP2_RES` is commented out in jp2.h). |
| `GetPalette` | OpenJPEG keeps `pclr` internal (`jp2->color.jp2_pclr`). Parse `pclr` yourself from the header bytes. |
| `ResetSource` | Destroy the codec and stream, re-read from `baseOffset`, keep the saved reduction. |
| `TearDownJP2Storage` / `TearDownDecompressor` | `opj_destroy_codec`, `opj_stream_destroy`, `opj_image_destroy`. Match the CF release rules in §2.11–2.12. NULL the fields (safer than Apple). |
| `InitCompressionSettings` | Pure C (§3.1). |
| `CompressorSetup` / `ProcessImage` | Pull all rows with `getBytes` into planar `opj_image_cmptparm_t` comps (prec 8, unsigned), using the §3.2 byte offsets. Then: `opj_set_default_encoder_parameters`; `cp_tdx/cp_tdy` = image (or `tile_size_on = false`); `numresolution = 6` (5 levels); `cblockw_init = cblockh_init = 64`; `prog_order = OPJ_LRCP`; `tcp_numlayers = 1`; `irreversible = lossy`; `tcp_mct = (ncomp >= 3)`. For the budget, set `cp_disto_alloc = 1` and `tcp_rates[0] = (W*H*ncomp) / budget`, or use `max_cs_size = budget`. Finally `opj_create_compress(OPJ_CODEC_J2K)`, `opj_setup_encoder`, `opj_start_compress`, `opj_encode`, `opj_end_compress`, with the stream's write proc wrapping `callbacks->write`. **Write the JP2 boxes yourself** (`jP  `, `ftyp jp2 `, `jp2h{ihdr, colr, [cdef], [res {resd}]}`, `jp2c`) so the colr, cdef and buggy resd match. OpenJPEG's own JP2 writer has no res box and writes a different cdef. |
| `CompressorSetDisplayResolution` | Store the values; emit `resd` with VR = x and HR = x·x/y as "px/m" (bug-compatible), or correct it deliberately. |
| `CompressorTearDown` | Free everything and `CFRelease(ctx)` and `CFRelease(icc)` (ownership transfer). |

### 6.2 What OpenJPEG does differently or does not provide (the wrapper must supply it)

1. **No exceptions.** Report errors via `opj_set_error_handler`. Never let anything throw, and
   return −1. Remember that Apple *aborts* on bad block coordinates; a replacement may return
   −1 instead (it is safer, and ImageIO never passes bad ones).
2. **Colour conversion is not in the library.** `color_sycc_to_rgb`, `color_cmyk_to_rgb`,
   `color_esycc_to_rgb` and `color_cielab_to_rgb` live in `src/bin/common/color.c` (the
   application), not in libopenjp2. The library only sets `image->color_space` for EnumCS
   16/17/18/24/12; everything else is `OPJ_CLRSPC_UNKNOWN`. To match Kakadu, implement YCC
   variants, CMY, CIELab, ROMM, YPbPr and esRGB/esYCC → RGB yourself, and report the original
   EnumCS in `info->colorSpace`. Leave CMYK and ICC untouched.
3. **JP2 header semantics.** You need your own `jp2h` parser for:
   * `colr` (Kakadu takes the *last* ICC `colr`; OpenJPEG keeps the first);
   * `pclr` (palette mode);
   * `cdef` (to set `alphaInfo`/`premultiplied` exactly; OpenJPEG does set `comps[i].alpha` and
     reorders by `asoc`);
   * `res`.

   For palette mode (≤256 entries, 8-bit LUTs) decode with
   `OPJ_DPARAMETERS_IGNORE_PCLR_CMAP_CDEF_FLAG` (which also drops cdef) to get raw indices. For
   other palettes let OpenJPEG apply `pclr`. OpenJPEG's CIELab hack puts its parameters in
   `icc_profile_buf` with `icc_profile_len == 0`; handle that before building `info->icc`.
4. **JPX.** OpenJPEG reads only the JP2 subset. It has no compositing layers, no `jpch`/`jplh`,
   no fragment tables (`ftbl`) and no multiple codestreams. JPX files with a single contiguous
   codestream usually work.
5. **Raw-codestream quirks** are Kakadu-specific and must be emulated: `colorSpace` 16 iff 3
   components, else 17; `numComponents` = component count, but only the first 1 or 3 components
   are emitted, with the remaining bytes of each pixel set to 0xFF (observed with 4 components).
6. **Output conversion is manual.** OpenJPEG gives planar `int32` per component at the
   component's own resolution. You must:
   * upsample components with `dx`/`dy` > 1;
   * add `2^(p-1)` for signed data;
   * scale to 8 bits: `(v + 2^(p-9)) >> (p-8)` for p > 8, and replicate bits (`v*255/(2^p-1)`)
     for p < 8 (verified points 4→×17 and 1→×255; other depths unverified);
   * interleave with pixel gap `bitsPerPixel/8`, fill 0xFF in an unused 4th byte for RGB32, and
     replicate grey or index into RGB under RGB32.
7. **Reduction limits.** `cp_reduce` must be below every tile-component's `numresolutions`.
   Emulate Kakadu's retry-by-doubling (§2.10). Kakadu rounds region edges in reduced space;
   OpenJPEG's `opj_set_decode_area` uses full-resolution coordinates. Convert carefully and
   clamp to the image.
8. **Quality layers.** Use `cp_layer` (set at setup time), so a layer change needs a new codec.
9. **Streams need a length.** OpenJPEG's byte-left logic needs `opj_stream_set_user_data_length`
   (for example for `jp2c` with L = 0, `cio.c:588`). The ImageIO callbacks provide no size.
   Either read everything up front (read until a short read) or probe the size by seeking.
   Kakadu was happy with SEQUENTIAL|SEEKABLE.
10. **Incremental data.** Kakadu returned −1 on truncation in most cases. OpenJPEG's
    `opj_decoder_set_strict_mode(codec, OPJ_FALSE)` decodes partial codestreams (strict is the
    default, `j2k.c:10707`), so choose deliberately. ImageIO's progressive path wants −1 on short
    data when `abortOnReadError` is set.
11. **Encoder rate control.** Kakadu's PCRD with CSF `Cband_weights` (YCC visual weighting) has
    no OpenJPEG equivalent; at the same byte budget, OpenJPEG's quality will differ. Small
    images (≤1024 px) are lossy but without truncation in Kakadu; in OpenJPEG use
    `tcp_rates[0] = 0` (lossless-rate) with `irreversible = 1`. `max_cs_size` can enforce the
    exact budget.
12. **Codestream feature gaps.** Kakadu 5.2 supports Part 2 ATK/DFS/ADS kernels; OpenJPEG only
    supports Part 2 custom MCT. OpenJPEG adds HTJ2K decode (harmless).
13. **Threading.** Equivalent: one codec per `JP2Info` with no global state. Optionally call
    `opj_codec_set_threads` (Apple decoded single-threaded).

### 6.3 Bit-exactness expectations

Lossless files must decode identically, because the integer 5/3 path is identical. In the
harness, Apple-encoded lossless files round-tripped exactly through Apple's decoder. For lossy (9/7) files, expect differences of ±1 LSB
between OpenJPEG and Kakadu. The encoder output will differ byte-for-byte; only the box
structure, SIZ/COD parameters and approximate size can be matched.

---

## 7. Open questions / uncertainties

* `set_single_component(0, 1, 1)` in palette mode: the component index 1 looks odd, but it
  produced correct indices on a 1-component codestream [verified]. The enum value of argument 3
  was not checked.
* The purpose of `reserved` (+0xA8/+0x5C) and of `JP2CompressionSettings.reserved4 = 4` is
  unknown.
* Low-precision scaling beyond 1 and 4 bits, signedness above 8 bits, and sub-sampled
  components (4:2:0) were not tested.
* JPX with fragment tables, or more than one compositing layer, was not tested.
* Behaviour with more than 4 output channels is undefined (static evidence of a fixed 4-slot
  channel-pointer array).
