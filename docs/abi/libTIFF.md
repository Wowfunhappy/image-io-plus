# libTIFF.dylib ABI specification (OS X 10.9.5, 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libTIFF.dylib`
(sha256 `860add15…a3e3f`, UUID x86_64 `909BF5F6-6FC5-3126-9028-593130CAEBE6`, i386
`C01B32ED-E11D-3C28-9712-7110A7DA89DE`). Install name is the path itself, current/compat version 1.0.0.

* `_TIFFVersion` (0x529c0) = `"LIBTIFF, Version 4.0.4beta"`; `__assert_rtn` paths say
  `/SourceCache/ImageIO/ImageIO-1052/libTIFF-4.0.4/…`. The code is 4.0.4beta plus a few later upstream
  backports and Apple changes (see §2).
* It links `libJPEG.dylib` (JPEG-in-TIFF and OJPEG), `/usr/lib/libz.1.dylib` (Deflate, PixarLog) and libSystem.
* The only in-box client is ImageIO. A grep of `/System/Library`, `/usr/lib` and `/Applications` for the install
  name found only ImageIO and its symlinks, plus SDK stubs.
* ImageIO imports 17 of the 29 exports (see `ImageIO.x86_64.imports`). It does **not** use
  `TIFFFindCODEC`, `TIFFIsCODECConfigured`, `TIFFReadRGBA*`, `TIFFSetDirectory`, `TIFFCurrentDirOffset`,
  `TIFFFreeDirectory`, `TIFFIsByteSwapped`, `TIFFNumberOfTiles`, `TIFFTileRowSize` or `TIFFSetErrorHandlerExt`.

Notation: addresses are unslid vmaddrs. "lib" means libTIFF.dylib and "IIO" means the ImageIO binary
(`imageio64.s` / `imageio32.s`). x86_64 comes first and i386 follows in brackets. Some claims were checked by
running code: a harness that `dlopen`s the real dylib on both archs, at
`/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad/re-tiff/rt/rt.c`.
Those claims are marked **[runtime]**.

---

## 0. Export list and prototypes (all `extern "C"`, prefix `__cg_`, cdecl / SysV)

Types are libtiff 4.0 types: `tmsize_t` = `long` (64-bit on x86_64, 32-bit on i386), `toff_t` = `uint64`,
`thandle_t` = `void*`, `ttag_t` = `uint32`, `tdir_t` = **`uint16`**.

| export (lib addr x86_64) | prototype | stock? |
|---|---|---|
| `TIFFClientOpen` 0x0eb1 | `TIFF* (const char* name, const char* mode, thandle_t, TIFFReadWriteProc rd, TIFFReadWriteProc wr, TIFFSeekProc, TIFFCloseProc, TIFFSizeProc, TIFFMapFileProc, TIFFUnmapFileProc)` | stock 4.0.4beta (MDI_SUPPORT on) |
| `TIFFClose` 0xb035 | `void (TIFF*)` | stock |
| `TIFFCurrentDirOffset` 0xe0ca | `uint64 (TIFF*)` → `tif->tif_diroff` (+0x18) | stock |
| `TIFFFindCODEC` 0xd6b6 | `const TIFFCodec* (uint16 scheme)`; searches registered codecs, then `_TIFFBuiltinCODECS` | stock |
| `TIFFFreeDirectory` 0x2ed0 | `void (TIFF*)` | Apple-extended directory (§3.3) |
| `TIFFGetField` 0x9a1e | `int (TIFF*, uint32 tag, ...)` | stock (field table differs, §2.4) |
| `TIFFGetFieldDefaulted` 0xa770 | `int (TIFF*, uint32 tag, ...)` | stock (same defaulted-tag set as 4.7.2) |
| `TIFFIsByteSwapped` 0x24aae | `int (TIFF*)` → `(tif_flags>>7)&1` | stock |
| `TIFFIsCODECConfigured` 0xcc22 | `int (uint16)` → codec found && `init != NotConfigured` | stock |
| `TIFFIsTiled` 0xb026 | `int (TIFF*)` → `(tif_flags >> 10) & 1` (bytes `8b4710 c1e80a 83e001`; otool mis-decodes this function) | stock |
| **`TIFFLZWFreeDecodeTable`** 0xc906 [0xc8c9] | `void (TIFF*)` | **Apple-only** (§1.1) |
| `TIFFNumberOfStrips` 0x8c0b | `uint32 (TIFF*)` | stock |
| `TIFFNumberOfTiles` 0x2df47 | `uint32 (TIFF*)` | stock |
| `TIFFReadEncodedStrip` 0xb2e1 | `tmsize_t (TIFF*, uint32 strip, void* buf, tmsize_t size)` (size −1 = whole strip) | identical to stock |
| `TIFFReadRGBAImage` 0x31374 | `int (TIFF*, uint32 w, uint32 h, uint32* raster, int stop)` | stock |
| `TIFFReadRGBAImageOriented` 0x31262 | `int (TIFF*, uint32, uint32, uint32*, int orientation, int stop)` | stock |
| `TIFFReadRGBAStrip` 0x3138a | `int (TIFF*, uint32 row, uint32* raster)` | stock |
| `TIFFReadScanline` 0x2c96b | `int (TIFF*, void* buf, uint32 row, uint16 sample)` | stock |
| `TIFFReadTile` 0x2cdaa | `tmsize_t (TIFF*, void* buf, uint32 x, uint32 y, uint32 z, uint16 s)` | stock |
| `TIFFScanlineSize` 0x96d4 | `tmsize_t (TIFF*)` (i386 keeps the 64→32 overflow check, returns 0 on overflow) | stock |
| `TIFFSetDirectory` 0xe01c | `int (TIFF*, uint16 dirn)` | stock |
| `TIFFSetErrorHandler` 0x0e88 | `TIFFErrorHandler (TIFFErrorHandler)` | stock |
| `TIFFSetErrorHandlerExt` 0x14087 | `TIFFErrorHandlerExt (TIFFErrorHandlerExt)` | stock |
| `TIFFSetField` 0x3572 | `int (TIFF*, uint32 tag, ...)` | stock (field table differs) |
| `TIFFSetWarningHandler` 0x0e9b | `TIFFErrorHandler (TIFFErrorHandler)` | stock |
| `TIFFTileRowSize` 0x2e01f | `tmsize_t (TIFF*)` | stock |
| `TIFFTileSize` 0x2e040 | `tmsize_t (TIFF*)` | stock |
| `TIFFWriteDirectory` 0x102d0 | `int (TIFF*)` | stock (+ dead Apple RichIPTC branch) |
| `TIFFWriteScanline` 0x2e5ad | `int (TIFF*, void* buf, uint32 row, uint16 sample)` | stock |

`TIFFErrorHandler = void(*)(const char* module, const char* fmt, va_list)`.
`TIFFErrorHandlerExt = void(*)(thandle_t, const char*, const char*, va_list)`.
`TIFFCodec = { char* name; uint16 scheme; TIFFInitMethod init; }` (24 bytes on x86_64, 12 on i386).

None of the other libtiff entry points are exported, including `TIFFOpen`, `TIFFError*`, `TIFFReadDirectory`,
`TIFFSetTagExtender`, `TIFFMergeFieldInfo` and `TIFFRegisterCODEC`. A third-party client therefore cannot add
codecs or tags.

---

## 1. Apple-specific exports and extensions

### 1.1 `void __cg_TIFFLZWFreeDecodeTable(TIFF* tif)`

Disassembly (lib 0xc906, i386 0xc8c9):

```c
void TIFFLZWFreeDecodeTable(TIFF *tif) {
    if (tif->tif_dir.td_compression == COMPRESSION_LZW) {          /* cmpw $5, 0x78(tif) [0x58] */
        LZWCodecState *sp = (LZWCodecState *)tif->tif_data;          /* 0x3d0 [0x284] (Apple layout) */
        if (sp->dec_codetab != NULL) {                               /* 0xe0(sp) [0x78] */
            _TIFFfree(sp->dec_codetab);
            sp->dec_codetab = NULL;
            tif->tif_flags &= ~TIFF_CODERSETUP;                      /* andb $~0x20, 0x10(tif) [0xc] */
        }
    }
}
```

* No NULL check on `tif` or `tif_data`. That is safe in practice because `TIFFInitLZW` always allocates the
  state.
* The decode table is `CSIZE*sizeof(code_t)` = 5119×16 = 0x13ff0 bytes (≈80 KB), allocated in
  `LZWSetupDecode` (0xbc3a).
* Clearing `TIFF_CODERSETUP` makes the next `TIFFStartStrip`/`TIFFFillStrip` call `tif_setupdecode` again.
  `LZWSetupDecode` re-allocates and re-initialises the table, so decoding can continue.
* **[runtime]** I freed the table between two `TIFFReadEncodedStrip` calls on an LZW image and the second strip
  decoded correctly.
* It does nothing for any compression other than LZW.

**ImageIO use.** Only call: `copyImageBlockSetTIFF` IIO 0x2b725 [0x2afb6]. After its strip loop, IIO reads
`td_compression` **directly from the TIFF struct** (`leaq 0x78(%rbx)` → `cmpw $5,(%rax)` at 0x2b70a–0x2b71c,
[i386 `leal 0x58(%edi)` 0x2af9e]). If it is LZW, IIO calls this function to release the 80 KB table, then frees
its own buffer, and later `TIFFClose`s the handle (0x2b921). The return value is void and IIO uses nothing back.

**Replacement.** Add the function to `tif_lzw.c`. In 4.7.2 `LZWCodecState.dec_codetab` and the
`if (sp->dec_codetab == NULL)` re-allocation in `LZWSetupDecode` still exist (tif_lzw.c:148,211), so the code
above ports 1:1 (use `_TIFFfreeExt(tif, …)`). A no-op is functionally safe for ImageIO: the function is only a
memory optimisation.

### 1.2 Apple-only codec: COMPRESSION_PIXARFILM (32908) "PixarFilm"

`_TIFFBuiltinCODECS` (lib `__DATA,__const` 0x5cf20) contains one entry that stock 4.0.4beta (`tif_codec.c`) and
4.7.2 do not have: `{"PixarFilm", 32908, _TIFFInitPixarFilm (0x2525c)}`. It sits between PixarLog and SGILog.

The codec is decode-only:
* `TIFFInitPixarFilm` installs setupdecode, predecode, decoderow, decodestrip, decodetile, close and cleanup.
  No encoder is installed.
* It allocates a 0x804f0-byte state.
* It merges one `TIFFFieldInfo` (`_pixarfilmFieldInfo` 0x5d4c0: tag 65549 `TIFFTAG_PIXARLOGDATAFMT`, pseudo-tag,
  type NOTYPE) with `TIFFMergeFieldInfo`, and chains `vgetfield`/`vsetfield`.

The algorithm is an LZW variant with 1024 literal codes, 11-bit initial code width and a 0x7ff maximum
(`PixarFilmPreDecode` 0x256b8). It decodes 10-bit log-companded samples with horizontal differencing (stride
3/4 special cases, like PixarLog) and converts them through `ToLinearF/16/12/8` tables. Error strings:
"PixarFilmDecode: Corrupted LZW table…", "Illegal token…", "early end of data…", "unsupported bits/sample".

`PixarFilmVSetField(PIXARLOGDATAFMT, v)` (0x26f2c, jump table at 0x27038) sets BitsPerSample and the obsolete
DataType tag (32996), then refreshes the scanline size:

| v | BitsPerSample | DataType (32996) |
|---|---|---|
| 0, 1 | 8 | 1 |
| 2 | 16 | 1 |
| 3, 4 | 16 | 2 |
| 5 (FLOAT) | 32 | 3 |

`VGetField` returns the stored `int`.

Apple bugs that a port should not copy:
* `PixarFilmSetupDecode` (0x255aa) tests `user_datafmt == 0xff`, but init stores `0xffff`. Its "guess the format"
  branch is therefore dead, and **a caller must set PIXARLOGDATAFMT** before decoding (ImageIO does).
* `TIFFInitPixarFilm` `malloc`s new global `_ToLinearF/_ToLinear16/_ToLinear12` tables on **every** init and
  never frees the old ones. That leaks memory and is not thread-safe.

ImageIO relies on this codec: `initImageTIFF` IIO 0x5d87 and `loadTIFFStructure` IIO 0x2d43a treat 32908 and
32909 together (see §2.6). 4.7.2 has no PixarFilm. An adapter must port `PixarFilm*` (lib 0x2525c–0x26f2c,
≈1.7 k instructions) and register it with `TIFFRegisterCODEC(32908, "PixarFilm", init)`. If it does not, those
files fail with "Compression scheme 32908 decoding is not implemented", and ImageIO's
`TIFFSetField(PIXARLOGDATAFMT)` fails with "Unknown pseudo-tag 65549".

### 1.3 Apple-extended (but unreachable) directory fields

The Apple `TIFFDirectory` is 0x40 [0x24] bytes larger than stock. The extra bytes sit between `td_inknames` and
`td_customValueCount`:

* +0x140 int count and +0x148 ptr (freed in `TIFFFreeDirectory` 0x30dd): RichTIFFIPTC.
* +0x150, +0x154 uint32; +0x158, +0x160 char*; +0x168 float; +0x170, +0x178 float*: the Pixar tags 33300–33306.
* Count and values for custom tags move to +0x180 and +0x188.

`_TIFFVSetField`/`_TIFFVGetField` have `case 33723` and `case 33300..33306` arms that write these fields
(lib 0x37c5, 0x37f3). In Apple's own field table all of those tags have `field_bit == FIELD_CUSTOM`, so
`standard_tag` is 0 (lib 0x3704 `cmpw $0x41,…; cmovne`) and the arms are dead code. A leftover
`TIFFWriteDirectorySec` branch ("TIFFWriteRichIPTCTag: Unimplemented.", 0x10e8b) is gated on an unused fieldset
bit. This only matters because it shifts every later `struct tiff` member by 0x80 [0x48]. Apple
`sizeof(TIFF)` = 0x4b8 [0x2f8], stock = 0x438 [0x2b0] (TIFFClientOpen malloc at 0xf01).

---

## 2. Behavioural differences from stock 4.0.4beta that matter

### 2.1 Error and warning handlers

The defaults are stock. `_TIFFwarningHandler` (0x5cf08) = `unixWarningHandler` (0x2e2d6) and
`_TIFFerrorHandler` (0x5cf10) = `unixErrorHandler` (0x2e35a). Both print `"%s: "`, the message and `".\n"` to
stderr; the warning one also prints `"Warning, "`. The Ext handlers are NULL (`__common`). `TIFFError*`/`TIFFWarning*`
call the plain handler, then the Ext handler, and never longjmp. **[runtime]** Both archs return the unix
handlers from the first `TIFFSet*Handler` call.

ImageIO installs its handlers once per process (`pthread_once(&gTiffSetErrorHandler, SetupTIFFErrorHandler)`,
IIO 0x35f8 in `CGImagePluginImageCountTIFF` and 0x4324f in `CGImagePluginWriteTIFF`; body at IIO 0x3f7f):

* `myErrorHandler` (IIO 0x44aa0) calls `LogWithArguments(module, fmt, ap)` and then `ImageIOLog("\n")`.
  `LogWithArguments` (0x82131) forwards to `gImageIOLogProc(6, "ImageIO: ", module, fmt, ap)` only if a log proc
  is installed; otherwise it is silent.
* `myWarningHandler` (IIO 0x44ab8) does nothing.

ImageIO never calls `TIFFSetErrorHandlerExt`. It judges every libtiff call only by its return value (NULL,
0 or −1). The only requirement on a replacement is to keep calling the global non-Ext handler with
`(module, fmt, va_list)`.

### 2.2 Strip-layout validation `_validStipOffsetsAndCounts` (Apple-only, lib 0x94dc)

`TIFFReadDirectory` calls it (0x2072) after each `TIFFFetchStripThing` for tags 0x111, 0x117, 0x144 and 0x145.
It runs only when the entry is StripOffsets or StripByteCounts and both arrays are loaded:

1. It builds `(offset, bytecount)` pairs and `qsort`s them with `_cmp` (0x95f1). `_cmp` returns
   `(int)(lo32(a.off) - lo32(b.off))`, so ordering is wrong for offsets more than 2 GiB apart.
2. It requires `off[i-1] + cnt[i-1] <= off[i]` (signed 64-bit compare) for every i.
3. On overlap it emits `"%s: Bad stripOffsets/stripByteCounts"` and `TIFFReadDirectory` fails, so
   `TIFFClientOpen` returns NULL.

Effect: files whose strips overlap or share data (some writers point blank strips at the same bytes) are
rejected. Tiles are not checked. 4.7.2 has no equivalent. A port is optional hardening; omitting it only makes
the library more permissive.

### 2.3 Codec hardening and backports (strings absent from stock 4.0.4beta)

* `PackBitsDecode` (0x24bae) adds input-end checks. A run byte past the end of the raw buffer gives
  "Bad data for scanline %ld" and returns 0. Literal runs are clamped to the output end ("discarding %ld bytes (2)")
  and to the input end ("discarding %ld bytes (3)").
* `OJPEGPostDecode` adds a NULL state check ("Cannot perform PostDecode, OJPEGState is NULL").
* `TIFFReadRGBATile` adds "Row/col passed to TIFFReadRGBATile() must be topleft corner of a tile" (an upstream
  4.0.5+ backport).
* `Fax3Encode` asserts `tparm < 9`.

4.7.2 has its own, equivalent or stronger, bounds checks. Nothing here is an interface ImageIO depends on.

### 2.4 Field-table differences (`_tiffFields` 0x5ad60; 158 entries vs stock 154)

**[runtime + static diff]** Apple's table adds:

* `RichTIFFIPTC` (33723) with types UNDEFINED, ASCII and BYTE (all `TIFF_SETGET_C32_UINT8`), in addition to stock
  LONG/`C32_UINT32`. Tags are bsearched with `TIFF_ANY`, and the entry found for SetField is **UNDEFINED**:
  `TIFFSetField(tif, 33723, uint32 nbytes, void* data)` takes a **byte** count and is written as type 7 with
  count = bytes. Stock 4.0.4beta would read `count` LONGs, which over-reads 4×.
* `EXIFIFDOffset` (34665) and `GPSIFDOffset` (34853) with type LONG/`SETGET_UINT32`, in addition to stock
  IFD8/`SETGET_IFD8`. Consequences:
  * SetField accepts a `uint64` argument on both archs. The LONG entry `va_arg`s a `uint32`, which is the low
    word on little-endian. The tag is written as LONG (type 4).
  * **GetField writes a `uint32`** (4 bytes) when the file stores LONG. **[runtime]** A pre-filled uint64 came
    back as `0xaaaaaaaa11223344`.
  * An EXIF/GPS IFD entry of type IFD (13) is **ignored** ("Incompatible type for "EXIFIFDOffset"; tag
    ignored") **[runtime]**.

The rest of the table, including the EXIF field array (`_exifFieldArray`), is identical to stock.

### 2.5 Header read and the ImageIO "offset" patch (contract for TIFFClientOpen)

`TIFFClientOpen` reads the header exactly as stock does: one `readproc(h, &tif_header, 8)` at the current
position. It reads another 8 bytes only for BigTIFF. Read opens set `TIFF_MAPPED|TIFF_STRIPCHOP` (0x104c).

ImageIO's `myTIFFReadProc` (IIO 0x6cc9) depends on this:

* When `size >= 8` and `CGImageReadSessionSeek(session, 0, SEEK_CUR) == 0`, it reads the bytes and then
  **overwrites bytes 4..7 of the caller's buffer** with the IFD offset taken from the client dictionary key
  `"offset"` (`CFNumber`, `kCFNumberLongType`).
* The value is byte-swapped unless `buf[0]=='I'`.
* This is how ImageIO opens page N: it rewrites the first-IFD pointer.

A replacement must therefore:

1. Read the classic header with one readproc call of ≥8 bytes at file position 0, before any other read.
2. Use the in-memory `tif_header` for the first IFD, never a re-read.
3. Not issue other ≥8-byte reads at position 0. Nothing else lives there.

4.7.2 `TIFFClientOpenExt` behaves the same (tif_open.c:559). BigTIFF would be corrupted by the patch, but
`CGImagePluginIdentifyTIFF` (IIO 0x3310) only accepts version 42, so BigTIFF never reaches libtiff from ImageIO.

### 2.6 Codec pseudo-tags ImageIO sets right after opening

In `initImageTIFF` (IIO 0x5d64–0x5e04) and `loadTIFFStructure` (IIO 0x2d421–0x2d4a1), `float` means
`kCGImageSourceShouldAllowFloat == kCFBooleanTrue`:

| compression (GetField 259, `uint16*`) | SetField |
|---|---|
| 32908 PixarFilm, 32909 PixarLog | `TIFFTAG_PIXARLOGDATAFMT` (65549) = `float ? 5 (FLOAT) : 4 (16BIT)` |
| 34676 SGILog, 34677 SGILog24 | `float ? TIFFSetField(65549, 0)` (an ImageIO bug: wrong tag, fails with "Unknown pseudo-tag 65549" **[runtime]**, so the SGILog default/guess applies) `: TIFFTAG_SGILOGDATAFMT (65560) = 3 (8BIT)` |

The failing SetField must return 0 and report through the error handler, which is stock behaviour.

---

## 3. ABI dependencies

### 3.1 ImageIO reads fields of the opaque `TIFF` struct directly

This is the most important ABI constraint.

| field | x86_64 off | i386 off | IIO site(s) | 4.0.4beta stock | 4.7.2 x86_64 | 4.7.2 i386 |
|---|---|---|---|---|---|---|
| `tif_dir.td_imagelength` (uint32) | 0x5c | 0x3c | `copyImageBlockSetTIFF` 0x2afb8 [0x2a848] | 0x5c / 0x3c | **0x5c** | 0x48 ✗ |
| `tif_dir.td_compression` (uint16) | 0x78 | 0x58 | `copyImageBlockSetTIFF` 0x2b0f0, 0x2b236, 0x2b71c [0x2aa4a, 0x2af9e] | 0x78 / 0x58 | **0x78** | 0x64 ✗ |
| `tif_dir.td_samplesperpixel` (uint16) | 0x82 | 0x62 | `copyImageBlockSetSpecialTIFF` 0x44da1 [0x4479f] | 0x82 / 0x62 | **0x82** | 0x6e ✗ |

These offsets come from the Apple disassembly. The stock and 4.7.2 values were computed with `offsetof` on both
archs (in the scratchpad `re-tiff/off*/`). How ImageIO uses each field:

* `td_compression ∈ {3,4}` (CCITT G3/G4) → IIO `bzero`s the strip buffer before `TIFFReadEncodedStrip`
  (0x2b240).
* `td_compression == 5` → IIO calls `TIFFLZWFreeDecodeTable` (§1.1).
* `td_imagelength` bounds the strip loop.
* `td_samplesperpixel` > the requested channel count → IIO strips extra channels.

On x86_64, 4.7.2 matches only by coincidence: `tif_dir` moved from 0x38 to 0x48 while `td_fieldsset` shrank
from 4×`unsigned long` to 4×`uint32`. Guard it with `_Static_assert`. On i386 4.7.2 does not match. Fixes:

* (a) **façade handle**: return a wrapper whose bytes at these offsets are filled after `TIFFClientOpen` /
  `TIFFSetDirectory`, and unwrap the handle in every export. This works because ImageIO never changes
  directory.
* (b) i386 only: move `tif_lastdiroff`, the two `TIFFHashSet*` and `tif_setdirectory_force_absolute` after
  `tif_customdir`. That puts `tif_dir` at 0x28.

ImageIO touches no other member of `TIFF`. All other uses go through exports.

### 3.2 ImageIO call sites and argument types (identical on i386)

Every `TIFF*` lives at `info+0x120` [`info+0x90`].

| export | IIO function @ x86_64 [i386] | arguments / use of result |
|---|---|---|
| `TIFFClientOpen` | `initImageTIFF` 0x5c38 [0x51f5], `loadTIFFStructure` 0x2d404 [0x2c9a7] | name `"tiff data provider"`, mode **`"r4"`**, clientdata = `CFDictionary{ "session": CGImageReadSession, "offset": CFNumber }`. NULL → abort. On success IIO `CFRetain`s the dictionary (0x5c50), which `TIFFClose` balances through closeproc |
| `TIFFClientOpen` | `_CGImagePluginWriteTIFF` 0x432a9 [0x42a9d] | mode **`"wb4"`** (write, big-endian). clientdata = `{ "session": CGImageWriteSession }` |
| `TIFFClose` | `initImageTIFF` 0x6048, 0x6c3f; `copyImageBlockSetTIFF` 0x2b921; `copyImageBlockSetSpecialTIFF` 0x453ae; `releaseInfoTIFF` 0x3411e; `WriteTIFF` 0x44921 | handle field is then zeroed |
| `TIFFGetField` | `initImageTIFF` / `loadTIFFStructure` / `decodeTiledTIFF` | 259 Compression `uint16*`; 256 ImageWidth `uint32*`; 257 ImageLength `uint32*`; 278 RowsPerStrip `uint32*` (0x60e9; if absent, 323 TileLength is tried); 322/323 TileWidth/Length `uint32*`; 34675 ICCProfile `(uint32*, void**)` → `CGColorSpaceCreateWithCopyOfData`; 320 ColorMap `(uint16**, uint16**, uint16**)` (0x6a21) |
| `TIFFGetFieldDefaulted` | `initImageTIFF` 0x5e4b…0x5edf, `copyImageBlockSetTIFF` 0x2bb22 | 258 BitsPerSample `uint16*`; 277 SamplesPerPixel `uint16*`; 338 ExtraSamples `(uint16*, uint16**)`; 262 Photometric `uint16*`. Photometric has no default: the call returns 0, and IIO then assumes RGB if spp==3 (0x5ea2). 284 PlanarConfig `uint16*`; 339 SampleFormat `uint16*` |
| `TIFFSetField` (read) | see §2.6 | `int` varargs |
| `TIFFIsTiled` | `initImageTIFF` 0x61d0, 0x640c, 0x665f | boolean, stored at info+0x12c |
| `TIFFScanlineSize` | `initImageTIFF` 0x6350, `decodePlanarTIFF` 0x4577f, `WriteTIFF` 0x436be | `tmsize_t`, used as a 64-bit size on x86_64 |
| `TIFFTileSize` | `decodeTiledTIFF` 0x4545a | `tmsize_t`, compared with the buffer size |
| `TIFFNumberOfStrips` | `decodePlanarTIFF` 0x457ad | uint32 |
| `TIFFReadEncodedStrip` | `copyImageBlockSetTIFF` 0x2b2c1, `decodePlanarTIFF` 0x45996 | `size = (tmsize_t)-1`. −1 means error. With PlanarConfig 2, strip index = plane×stripsPerPlane + n |
| `TIFFReadTile` | `decodeTiledTIFF` 0x45594 | `(buf, x, y, z=0, s=0)`, −1 = error |
| `TIFFReadScanline` | `decodeSubsampledTIFF` 0x460b7 | `(buf, row, sample=0)` for every row in sequence |
| `TIFFLZWFreeDecodeTable` | `copyImageBlockSetTIFF` 0x2b725 | §1.1 |
| `TIFFSetErrorHandler` / `TIFFSetWarningHandler` | `SetupTIFFErrorHandler` 0x3f8a / 0x3f97 | previous handler discarded |
| `TIFFWriteScanline` | `WriteTIFF` 0x44737 | `(buf, row, 0)`; a negative return aborts |
| `TIFFWriteDirectory` | `WriteTIFF` 0x44789 | once per output file (single image), followed by `TIFFClose` |

`TIFFSetField` calls in `_CGImagePluginWriteTIFF` (0x43436–0x448ab). Varargs follow libtiff 4.0 conventions and
are identical in 4.7.2:

* `int` (promoted) values: 256, 257 (uint32); 284 = 1; 277; 274 Orientation; 258; 339; 262; 259; 317 = 2 (only
  for LZW with 8 bps).
* 278 RowsPerStrip = `max(1, 0x20000 / scanlinesize)`, or ImageLength for G3.
* 338 ExtraSamples `(1, uint16*)`.
* 282/283 X/YResolution `double` (`%al=1`); 296 ResolutionUnit = 2.
* 320 ColorMap `(uint16*, uint16*, uint16*)`.
* ASCII `char*`: 269, 270, 271, 272, 305, 315, 316, 33432, 306.
* 33723 RichTIFFIPTC `(uint32 nbytes, void*)`, which needs the byte-count semantics of §2.4. 700 XMP
  `(uint32, void*)`. 34675 ICC `(uint32, void*)`.
* 34665 EXIFIFD and 34853 GPSIFD take a **`uint64`** (i386 pushes 8 bytes, 0x43ee0/0x43f97).

Compression is taken from `kCGImagePropertyTIFFCompression`. It is used only if `(c|0x8000)==0x8005` (LZW or
PackBits) or the image is 1-bit/1-sample (any value, e.g. CCITT 3/4). The encoders needed are therefore None,
LZW (+predictor 2), PackBits and CCITT G3/G4.

**ImageIO writes the EXIF/GPS IFDs itself.** It calls `myTIFFSeekProc(h, 0, SEEK_END)`, writes the serialized
IFD with `myTIFFWriteProc` behind libtiff's back, and stores the offset with `TIFFSetField(34665/34853, off)`,
all before the first scanline (0x44428–0x44546). This relies on libtiff placing the first strip and the IFD at
`TIFFSeekFile(…, SEEK_END)`. It must not use a cached `tif_curoff`/`tif_dataoff`. That holds for 4.0.4beta and
for 4.7.2 (`TIFFAppendToStrip` seeks to the end when `stripoffset == 0`; the IFD is placed at
`(SEEK_END+1)&~1`).

### 3.3 TIFFClientOpen callbacks (IIO)

* **read** `myTIFFReadProc` 0x6cc9. Dispatches to `CGImageReadSessionGetBytes` or `CGImageWriteSessionGetBytes`
  and applies the header patch of §2.5. Returns the byte count, 0 on bad handle.
* **write** `myTIFFWriteProc` 0x4495f. `CGImageWriteSessionPutBytes`; returns 0 for read sessions.
* **seek** `myTIFFSeekProc` 0x6efa. `CGImageReadSessionSeek` / `CGImageWriteSessionSeek`. The read session is
  sequential: a backward seek rewinds to 0 and skips forward. `SEEK_END` returns −1 when the size is unknown;
  seeking past a known size returns −1.
* **close** `myTIFFCloseProc` 0xeef4. `CFRelease(clientdata)`, returns 0. libtiff must call it exactly once
  from `TIFFClose`, and **not** when `TIFFClientOpen` fails, because ImageIO only retains after success. Both
  4.0.4beta and 4.7.2 behave this way (`TIFFCleanup` does not call closeproc).
* **size** `myTIFFSizeProc` 0x37b89. `CGImageReadSessionGetSize` / `CGImageWriteSessionGetSize`; returns 0 on
  bad handle. For read sessions this is the provider's size field (+0x38), which may be `(uint64)-1` when
  unknown. **[inferred]** 4.7.2 consults the file size in 13 places (11 in tif_dirread.c), against 3 in
  4.0.4beta. A −1 "unknown" passes those checks, but a provider reporting only the bytes received so far could
  make 4.7.2 reject strips that 4.0.4 accepted.
* **map** `myTIFFMapFileProc` 0x6ef1 returns 0 (never maps), so `TIFF_MAPPED` is cleared and all I/O goes
  through readproc. **unmap** `myTIFFUnmapFileProc` 0x449dd is a no-op.

All callbacks are called with the dictionary as `thandle_t`. Procs use the 4.0 typedefs:
`tmsize_t(*)(thandle_t, void*, tmsize_t)`, `toff_t(*)(thandle_t, toff_t, int)`, `int(*)(thandle_t)`,
`toff_t(*)(thandle_t)`, `int(*)(thandle_t, void**, toff_t*)`, `void(*)(thandle_t, void*, toff_t)`. They are
unchanged in 4.7.2.

Mode chars: `'4'` is not a libtiff flag in either version and is ignored. `'b'` means big-endian on write.

### 3.4 Configured codecs (from `_TIFFBuiltinCODECS` 0x5cf20 and [runtime] `TIFFIsCODECConfigured`, both archs)

| scheme | name | configured |
|---|---|---|
| 1 | None | yes |
| 2, 32771 | CCITT RLE, RLE/W | yes (decode only) |
| 3, 4 | CCITT Group 3, Group 4 | yes |
| 5 | LZW | yes |
| 6 | Old-style JPEG | yes (decode) |
| 7 | JPEG | yes (libJPEG.dylib) |
| 8, 32946 | AdobeDeflate, Deflate | yes (libz) |
| 32766 | NeXT | yes (decode) |
| 32773 | PackBits | yes |
| 32809 | ThunderScan | yes (decode) |
| **32908** | **PixarFilm** | **yes, Apple-only (decode)** |
| 32909 | PixarLog | yes |
| 34676, 34677 | SGILog, SGILog24 | yes |
| 34661 | ISO JBIG | listed, `NotConfigured` |
| 34925 | LZMA | listed, `NotConfigured` |

Build options inferred from the code: `MDI_SUPPORT` is on (magic 0x5045 accepted, "Not a TIFF or MDI file"
message), `STRIPCHOP_DEFAULT` is on, `DEFER_STRILE_LOAD` is **off**, and `CHECK_JPEG_YCBCR_SUBSAMPLING` is on.

### 3.5 JPEG-in-TIFF: libJPEG dependency

libTIFF imports 20 libJPEG symbols:
`jpeg_CreateCompress`, `jpeg_CreateDecompress`, `jpeg_abort`, `jpeg_destroy`, `jpeg_finish_compress`,
`jpeg_finish_decompress`, `jpeg_read_header`, `jpeg_read_raw_data`, `jpeg_read_scanlines`,
`jpeg_resync_to_restart`, `jpeg_set_colorspace`, `jpeg_set_defaults`, `jpeg_set_quality`, `jpeg_start_compress`,
`jpeg_start_decompress`, `jpeg_std_error`, `jpeg_suppress_tables`, `jpeg_write_raw_data`, `jpeg_write_scanlines`,
`jpeg_write_tables`.

It does not use `__cg_switch_color_deconverter` or `__cg_vec_jpeg_idct_islow`.

* `jpeg_CreateDecompress(cinfo, 62, 0x278 [0x1d0])` (lib 0x1c6ca, 0x22cff [0x1d189, 0x23916]) and
  `jpeg_CreateCompress(cinfo, 62, 0x208 [0x174])` (0x1c734 [0x1d203]).
* The `cinfo` union sits at offset 0 of `JPEGState` (0x4d8 bytes, `TIFFInitJPEG` 0x1a05b). libTIFF accesses
  the members below directly. Offsets were computed from jpeg-6b `jpeglib.h`; spot-checks in `JPEGDecode`
  (0x88, 0x8c, 0xa8, 0x128, 0x38) match. They must stay at the 6b offsets:

| struct | member: x86_64 / i386 |
|---|---|
| decompress | `err` 0/0, `mem` 8/4, `client_data` 0x18/0xc, `is_decompressor` 0x20/0x10, `src` 0x28/0x18, `image_width` 0x30/0x1c, `image_height` 0x34/0x20, `num_components` 0x38/0x24, `jpeg_color_space` 0x3c/0x28, `out_color_space` 0x40/0x2c, `raw_data_out` 0x5c/0x44, `do_fancy_upsampling` 0x64/0x4c, `output_width` 0x88/0x70, `output_height` 0x8c/0x74, `output_scanline` 0xa8/0x8c, `data_precision` 0x128/0xd4, `comp_info` 0x130/0xd8, `max_v_samp_factor` 0x19c/0x138 |
| compress | `err` 0, `mem` 8/4, `dest` 0x28/0x18, `image_width` 0x30/0x1c, `image_height` 0x34/0x20, `input_components` 0x38/0x24, `in_color_space` 0x3c/0x28, `data_precision` 0x48/0x34, `num_components` 0x4c/0x38, `comp_info` 0x58/0x40, `quant_tbl_ptrs` 0x60/0x44, `dc_huff_tbl_ptrs` 0x80/0x54, `ac_huff_tbl_ptrs` 0xa0/0x64, `raw_data_in` 0x100/0xac, `optimize_coding` 0x108/0xb4, `write_JFIF_header` 0x120/0xcc, `write_Adobe_marker` 0x12c/0xd8, `max_v_samp_factor` 0x13c/0xe8 |
| `jpeg_component_info` (size 0x60/0x54) | `component_id` 0, `h_samp_factor` 8, `v_samp_factor` 0xc, `quant_tbl_no` 0x10, `dc_tbl_no` 0x14, `ac_tbl_no` 0x18, `width_in_blocks` 0x1c, `downsampled_width` 0x28 |
| `jpeg_source_mgr` | `next_input_byte` 0, `bytes_in_buffer` 8/4, `init_source` 0x10/8, `fill_input_buffer` 0x18/0xc, `skip_input_data` 0x20/0x10, `resync_to_restart` 0x28/0x14, `term_source` 0x30/0x18 |
| `jpeg_destination_mgr` | `next_output_byte` 0, `free_in_buffer` 8/4, `init_destination` 0x10/8, `empty_output_buffer` 0x18/0xc, `term_destination` 0x20/0x10 |
| `jpeg_error_mgr` (size 0xa8/0x84) | `error_exit` 0, `output_message` 0x10/8, `format_message` 0x18/0xc |
| tables | `JQUANT_TBL.sent_table` 0x80, `JHUFF_TBL.sent_table` 0x114 |

How libTIFF uses the error and source managers:
* It overrides `error_exit` with `TIFFjpeg_error_exit`, which `siglongjmp`s back into each
  `sigsetjmp(…, 0)`-guarded wrapper, and `output_message` with `TIFFjpeg_output_message` (a warning).
* It installs its own source and destination managers (`std_*`, `tables_*`), with
  `src.resync_to_restart = jpeg_resync_to_restart`.
* OJPEG also uses its own source manager and the `*_encap` wrappers.

libTIFF never sets JPEGCOLORMODE. ImageIO reads YCbCr JPEG-TIFF as raw (subsampled) data and up-samples it
itself (`decodeSubsampledTIFF`).

### 3.6 Struct and typedef ABI for third-party callers

`TIFFCodec`, the proc typedefs and the handler typedefs are unchanged in 4.7.2. `tdir_t` grew from `uint16` to
`uint32` (affects `TIFFSetDirectory`).

GetField types that differ between Apple and 4.7.2:
* EXIF/GPS IFD: Apple uses `uint32*` for LONG entries; 4.7.2 uses `uint64*` (`TIFF_SETGET_UINT64`).
* RichTIFFIPTC: Apple's count is in units of the matched file type (LONG → number of longs); 4.7.2 always
  converts to bytes, `count*4` for LONG (tif_dirread.c:7481).
* Strip and tile offsets and bytecounts are `uint64*` in both (libtiff 4.x).

ImageIO never queries those tags through libtiff. It parses metadata itself in `readTiffMetadata`.

---

## 4. Compatibility table vs libtiff 4.7.2

| export | 4.7.2 status | adapter must provide |
|---|---|---|
| `TIFFLZWFreeDecodeTable` | **absent** | Add to `tif_lzw.c` (§1.1). A no-op is acceptable for ImageIO |
| `TIFFSetDirectory` | `int (TIFF*, tdir_t /*uint32_t*/)` | Wrapper taking `uint16` and calling with `(tdir_t)(uint16_t)dirn`. Callers' upper register bits are not guaranteed |
| `TIFFClientOpen` | same prototype (wraps `TIFFClientOpenExt`) | Keep the single 8-byte header read at position 0 (§2.5). If using a façade (§3.1), allocate it here and mirror `td_imagelength`/`td_compression`/`td_samplesperpixel` |
| `TIFFGetField` / `TIFFGetFieldDefaulted` | same prototype | For Apple-exact behaviour on 34665/34853 in classic files, store a `uint32` into the caller's pointer (Apple semantics), not a `uint64`. ImageIO does not care |
| `TIFFSetField` | same prototype | 33723 with a byte count already matches (4.7.2: UNDEFINED/`C32_UINT8`). 34665/34853 with `uint64` match (`TIFF_SETGET_UINT64`, written as LONG in classic). 65549 on a non-Pixar codec fails as before |
| `TIFFFindCODEC` / `TIFFIsCODECConfigured` | same; 4.7.2 table adds ZSTD 50000, WEBP 50001, LERC 34887, JXL… | Register **PixarFilm 32908** (`TIFFRegisterCODEC`) or accept that those files fail to decode. Build 4.7.2 with JPEG (to the replacement libJPEG, prefixed `__cg_`), zlib, CCITT, PackBits, LZW, NeXT, Thunder, PixarLog, LogLuv, OJPEG and MDI |
| `TIFFSetErrorHandler` / `TIFFSetWarningHandler` / `TIFFSetErrorHandlerExt` | present; still used when no `TIFFOpenOptions` handler is set | Unchanged. ImageIO uses the non-Ext form |
| `TIFFReadRGBAImage`, `…Oriented`, `TIFFReadRGBAStrip` | same signatures (4.7.2 adds `*Ext` variants) | none |
| `TIFFReadEncodedStrip`, `TIFFReadTile`, `TIFFReadScanline`, `TIFFWriteScanline`, `TIFFScanlineSize`, `TIFFTileSize`, `TIFFTileRowSize`, `TIFFNumberOfStrips`, `TIFFNumberOfTiles`, `TIFFIsTiled`, `TIFFIsByteSwapped`, `TIFFCurrentDirOffset`, `TIFFFreeDirectory`, `TIFFWriteDirectory`, `TIFFClose` | same | Only `__cg_` aliases |
| direct struct reads by ImageIO (§3.1) | x86_64 offsets match by coincidence; i386 does not | `_Static_assert` on x86_64; façade handle or reordered `struct tiff` on i386 |
| `_validStipOffsetsAndCounts` rejection | absent | optional (§2.2) |

Every replacement export must be named `__cg_TIFF…` (C symbol `_cg_TIFF…`). Build with
`-fvisibility=hidden`, export only these 29 names, and keep install name
`…/ImageIO.framework/Versions/A/Resources/libTIFF.dylib` with compat version 1.0.0.

### Uncertainties

* PixarFilm decode internals were characterised, not fully reconstructed. A port needs a line-by-line
  translation of lib 0x255aa–0x26f2b.
* The bsearch order between duplicate field entries was established at runtime (UNDEFINED for 33723 on SetField;
  LONG for 34665/34853). It was not derived from the table order.
* Whether `CGImageReadSessionGetSize` can return a partial length for incremental sources, which would matter
  for 4.7.2's file-size checks, was not verified.
* Other in-function differences from stock 4.0.4beta were not diffed exhaustively. I compared the function-name
  set (only the Apple-only functions above are extra), the string set, and spot-disassembled every export.
