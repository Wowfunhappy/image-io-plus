# libGIF.dylib: ABI specification (Mac OS X 10.9.5, build 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libGIF.dylib`

| | x86_64 | i386 |
|---|---|---|
| LC_UUID | E51B4EFE-F99B-35F4-BE33-0456635EC7B3 | E2A99C97-EB5B-39AC-8317-A01C1B58410E |
| install name | `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libGIF.dylib` | same |
| compat / current version | 1.0.0 / 1.0.0 | same |
| dependencies | `/usr/lib/libSystem.B.dylib` only | same |
| file SHA-1 (fat) | d8aaaeb10adeb14b253fbc1d45f2edee7a00b563 | |

ImageIO links it with `LC_LOAD_DYLIB` (two-level namespace, not `dlopen`), so a replacement must keep the same install name and a compatibility version of at least 1.0.0. It must also export all 35 `__cg_*` symbols listed in `libGIF.x86_64.exports`.

How each claim was checked (so it can be re-checked):

* Disassembly: `otool -arch {x86_64,i386} -tV`. Copies are in `scratchpad/re-gif/gif64.s` and `gif32.s`.
* Structural diff: pristine giflib 5.0.4 was compiled with the same Xcode clang (`-Os`) and compared per function by a normalising diff script (`scratchpad/re-gif-scripts/cmpfn.py`). The build is in `scratchpad/re-gif/build504/`.
* Struct offsets: computed by compiling `offsetof` probes against the 4.2.3, 5.0.4 and 6.1.3 headers for both architectures (`scratchpad/re-off/off.c`).
* Writer header: confirmed empirically with `sips` (section 5.3).

"Scratchpad" means `/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad`. It is temporary.

---

## 0. What this library actually is

**It is giflib 5.0.4, not 4.2.x.** The only 4.x-era remnant is an exported `GifLastError` stub that always returns 0. Evidence:

* **Struct layouts are the 5.x layouts.** `GifFileType` is 0x78 bytes (x86_64). It has `AspectByte`, `ExtensionBlockCount/ExtensionBlocks` and `Error` at 0x60. `ColorMapObject` has `SortFlag`. `SavedImage` has no `Function` field. See `__cg_DGifOpen` at 0x1150: `malloc(0x78)`, private `malloc(0x6168)`, error stored at `0x60(gif)`.
* **The function set is the 5.0 set.** It has `GifMakeMapObject`, `GifFreeMapObject`, `GifQuantizeBuffer`, `EGifPutExtensionLeader/Block/Trailer`, `int *Error` out-parameters on the four open functions, and one-argument `DGifCloseFile`/`EGifCloseFile`/`EGifSpew`. The private externals include `DGifExtensionToGCB`, `EGifGCBToSavedExtension`, `GifErrorString(int)`, `EGifSetGifVersion(GifFileType*, bool)` (5.0.1+) and `FreeLastSavedImage`.
* **It has the 5.0.4 LZW fix.** `if (LastCode != NO_SUCH_CODE && Prefix[RunningCode-2] == NO_SUCH_CODE)` appears at 0x1f1b–0x1f31 in `_DGifDecompressLine`.
* **It lacks the 5.0.5 changes:**
  * No `*Error = D_GIF_ERR_NO_SCRN_DSCR` in `DGifOpen` (0x12bf–0x12e0: on screen-descriptor failure it frees and returns NULL without touching `*Error`).
  * No `ExtData != NULL` guard in `DGifSlurp`: 0x31dc–0x31f0 dereferences `ExtData[0]` unconditionally.
* **Per-function comparison against a local `-Os` build of pristine 5.0.4 is near-identical** (same instruction counts ±3, except the functions listed under 6.3). Only `__cg_GifLastError` has no upstream counterpart.

---

## 1. Types, constants and struct layouts

### 1.1 Scalar types and constants (identical to giflib 5.0.4 `gif_lib.h`)

```c
typedef unsigned char GifPixelType, GifByteType, *GifRowType;
typedef unsigned int  GifPrefixType;
typedef int           GifWord;
#define GIF_ERROR 0
#define GIF_OK    1
typedef enum { UNDEFINED_RECORD_TYPE=0, SCREEN_DESC_RECORD_TYPE=1,
               IMAGE_DESC_RECORD_TYPE=2, EXTENSION_RECORD_TYPE=3,
               TERMINATE_RECORD_TYPE=4 } GifRecordType;          /* int-sized */
typedef int (*InputFunc)(GifFileType *, GifByteType *, int);
typedef int (*OutputFunc)(GifFileType *, const GifByteType *, int);
```

Error codes. These are the **5.0 values**; giflib 6.x renumbered the E_ codes, see section 6.

| E_ (encoder) | value | D_ (decoder) | value |
|---|---|---|---|
| E_GIF_ERR_OPEN_FAILED | 1 | D_GIF_ERR_OPEN_FAILED | 101 (0x65) |
| E_GIF_ERR_WRITE_FAILED | 2 | D_GIF_ERR_READ_FAILED | 102 (0x66) |
| E_GIF_ERR_HAS_SCRN_DSCR | 3 | D_GIF_ERR_NOT_GIF_FILE | 103 (0x67) |
| E_GIF_ERR_HAS_IMAG_DSCR | 4 | D_GIF_ERR_NO_SCRN_DSCR | 104 (unused by this build) |
| E_GIF_ERR_NO_COLOR_MAP | 5 | D_GIF_ERR_NO_IMAG_DSCR | 105 (unused) |
| E_GIF_ERR_DATA_TOO_BIG | 6 | D_GIF_ERR_NO_COLOR_MAP | 106 (unused) |
| E_GIF_ERR_NOT_ENOUGH_MEM | 7 | D_GIF_ERR_WRONG_RECORD | 107 (0x6b) |
| E_GIF_ERR_DISK_IS_FULL | 8 | D_GIF_ERR_DATA_TOO_BIG | 108 (0x6c) |
| E_GIF_ERR_CLOSE_FAILED | 9 | D_GIF_ERR_NOT_ENOUGH_MEM | 109 (0x6d) |
| E_GIF_ERR_NOT_WRITEABLE | 10 | D_GIF_ERR_CLOSE_FAILED | 110 (0x6e) |
| | | D_GIF_ERR_NOT_READABLE | 111 (0x6f) |
| | | D_GIF_ERR_IMAGE_DEFECT | 112 (0x70) |
| | | D_GIF_ERR_EOF_TOO_SOON | 113 (0x71) |

Extension function codes: CONTINUE 0x00, COMMENT 0xfe, GRAPHICS 0xf9, PLAINTEXT 0x01, APPLICATION 0xff.

### 1.2 Public structs: byte offsets

The binary matches the 5.0.4 header exactly, and the 6.1.3 header is **byte-identical** on both architectures. Offsets come from compiled `offsetof` probes and are cross-checked against the disassembly references in the last column. `bool` is 1 byte.

**GifColorType** is 3 bytes, alignment 1: `Red` +0, `Green` +1, `Blue` +2. Colour arrays are packed RGB triplets.

**ColorMapObject**

| field | x86_64 | i386 | evidence |
|---|---|---|---|
| int ColorCount | 0x00 | 0x00 | GifMakeMapObject 0x3dee |
| int BitsPerPixel | 0x04 | 0x04 | 0x3e05 |
| bool SortFlag | 0x08 | 0x08 | DGifGetScreenDesc 0x140c (`movb %bl,0x8(%rax)`) |
| GifColorType *Colors | 0x10 | 0x0c | 0x3de5; i386 `malloc(0x10)` at 0x3f9a |
| sizeof | 0x18 | 0x10 | |

**GifImageDesc**

| field | x86_64 | i386 |
|---|---|---|
| GifWord Left, Top, Width, Height | 0x00, 0x04, 0x08, 0x0c | same |
| bool Interlace | 0x10 | 0x10 |
| ColorMapObject *ColorMap | 0x18 | 0x14 |
| sizeof | 0x20 | 0x18 |

**ExtensionBlock** (`int ByteCount; GifByteType *Bytes; int Function;`)

| | x86_64 | i386 |
|---|---|---|
| ByteCount / Bytes / Function | 0x00 / 0x08 / 0x10 | 0x00 / 0x04 / 0x08 |
| sizeof | 0x18 | 0x0c (i386 `imull $0xc` at 0x3da3) |

**SavedImage**

| field | x86_64 | i386 |
|---|---|---|
| GifImageDesc ImageDesc | 0x00 | 0x00 |
| GifByteType *RasterBits | 0x20 | 0x18 |
| int ExtensionBlockCount | 0x28 | 0x1c |
| ExtensionBlock *ExtensionBlocks | 0x30 | 0x20 |
| sizeof | 0x38 (`imulq $0x38` at 0x1898) | 0x24 (`imull $0x24` at 0x1a86) |

**GifFileType**

| field | x86_64 | i386 | evidence (x86_64 unless noted) |
|---|---|---|---|
| GifWord SWidth | 0x00 | 0x00 | DGifGetScreenDesc 0x131a |
| GifWord SHeight | 0x04 | 0x04 | 0x132f |
| GifWord SColorResolution | 0x08 | 0x08 | 0x139a |
| GifWord SBackGroundColor | 0x0c | 0x0c | 0x13a2 |
| GifByteType AspectByte | 0x10 | 0x10 | 0x13a9; EGifPutScreenDesc 0x247c |
| ColorMapObject *SColorMap | 0x18 | 0x14 | 0x13fd |
| int ImageCount | 0x20 | 0x18 | DGifGetImageDesc 0x1923 |
| GifImageDesc Image | 0x28 (Left 0x28, Top 0x2c, Width 0x30, Height 0x34, Interlace 0x38, ColorMap 0x40) | 0x1c (…Interlace 0x2c, ColorMap 0x30) | 0x1723–0x17d4 |
| SavedImage *SavedImages | 0x48 | 0x34 | 0x1884 |
| int ExtensionBlockCount | 0x50 | 0x38 | DGifSlurp 0x317a |
| ExtensionBlock *ExtensionBlocks | 0x58 | 0x3c | 0x3172 |
| int Error | 0x60 | 0x40 | every error store |
| void *UserData | 0x68 | 0x44 | DGifOpen 0x1225; i386 0x140d |
| void *Private | 0x70 | 0x48 | 0x1206; i386 0x13f3 |
| sizeof | 0x78 | 0x4c | `malloc(0x78)` 0x1167; i386 `malloc(0x4c)` 0x133e |

**GraphicsControlBlock** (used only by the non-exported GCB helpers): DisposalMode +0, bool UserInputFlag +4, DelayTime +8, TransparentColor +0xc, sizeof 0x10.

**Apple additions to the structs: none.** No field was added or reordered.

### 1.3 Private state (opaque; for reference only)

`GifFilePrivateType` is the 5.0.4 layout. It is 0x6168 bytes on x86_64 and 0x614c on i386.

| field | x86_64 | i386 |
|---|---|---|
| FileState | 0 | 0 |
| FileHandle | 4 | 4 |
| BitsPerPixel | 8 | 8 |
| ClearCode | 0xc | 0xc |
| EOFCode | 0x10 | 0x10 |
| RunningCode | 0x14 | 0x14 |
| RunningBits | 0x18 | 0x18 |
| MaxCode1 | 0x1c | 0x1c |
| LastCode | 0x20 | 0x20 |
| CrntCode | 0x24 | 0x24 |
| StackPtr | 0x28 | 0x28 |
| CrntShiftState | 0x2c | 0x2c |
| unsigned long CrntShiftDWord | 0x30 | 0x30 |
| unsigned long PixelCount | 0x38 | 0x34 |
| FILE *File | 0x40 | 0x38 |
| InputFunc Read | 0x48 | 0x3c |
| OutputFunc Write | 0x50 | 0x40 |
| Buf[256] | 0x58 | 0x44 |
| Stack[4095] | 0x158 | 0x144 |
| Suffix[4096] | 0x1157 | 0x1143 |
| Prefix[4096] (uint) | 0x2158 | 0x2144 |
| HashTable* | 0x6158 | 0x6144 |
| bool gif89 | 0x6160 | 0x6148 |

FileState bits: WRITE 0x01, SCREEN 0x02, IMAGE 0x04, READ 0x08.

**No client may depend on this layout.** ImageIO never touches `Private`.

### 1.4 Fields ImageIO reads or writes directly

ImageIO only reads `GifFileType` and `ColorMapObject` fields. It never writes them, and never reads `Error`, `ImageCount`, `SavedImages` or `ExtensionBlocks`. It does construct `ColorMapObject` structs itself on the stack.

| ImageIO function (x86_64 / i386 addr) | field(s) used (x86_64 offset) | purpose |
|---|---|---|
| `_gifRead` 0x6044f / 0x62ddf | `UserData` 0x68 (i386 0x44) | `return CGImageReadSessionGetBytes(gif->UserData, buf, (long)len);` |
| `_gifWriteFunc` 0x5ed48 / 0x61830 | `UserData` 0x68 | if `CFGetTypeID(UserData)==CGImageWriteSessionGetTypeID()`, then `CGImageWriteSessionPutBytes(UserData, buf, (long)len)`; else returns 0 |
| `__CGImagePluginAddSourcePropsGIF` 0x5be1a / 0x5e71c | `SColorMap` 0x18 (NULL test, 0x5be51) | kCGImagePropertyGIFHasGlobalColorMap |
| `__CGImagePluginImageCountGIF` 0x5c0b6 / 0x5ea04 | `Image.Interlace` 0x38 (byte), `Image.ColorMap` 0x40 then `->ColorCount` (read as 16-bit), `Image.Left/Top/Width/Height` 0x28/0x2c/0x30/0x34, `SWidth` 0x0, `SHeight` 0x4 (0x5c36f–0x5c3ea) | builds ImageIO's per-frame table |
| `__CGImagePluginInitGIF` 0x5c542 / 0x5eec2 | `SColorMap` 0x18 then `->ColorCount` (0x5c5b4), `SWidth`/`SHeight` (0x5c613) | canvas size, palette size |
| `_copyImageBlockSetGIF` 0x605c7 / 0x62f7f | `SBackGroundColor` 0x0c (0x608a4), `Image.ColorMap` 0x40, else `SColorMap` 0x18 (0x60b49, 0x60f12); `cmap->ColorCount` (+0), `cmap->Colors` (+0x10) as RGB triplets (0x60d1d–0x60d9b) | palette expansion to RGBA |
| `_decodeGIFFrame` 0x616bc / 0x63fcf | `SColorMap` 0x18, `->ColorCount`, `->Colors` (0x61703–0x6173e: searches for an FF,FF,FF entry to use as fill index) | fill colour |
| `__CGImagePluginWriteGIF` 0x5cb0e / 0x5f4af | encoder `SColorMap` 0x18 after `EGifPutScreenDesc`: compares `ColorCount`/`BitsPerPixel` (one 64-bit load of offsets 0/4) and the `Colors` bytes against its own palette (0x5df6d–0x5dfc7) | decides whether a frame needs a local colour map |

ImageIO builds `ColorMapObject` literals on its stack: `{ColorCount, BitsPerPixel, SortFlag = 0 (explicit movb $0 at 0x5cef1 / 0x5e726), Colors -> 256*3 byte stack array}`. It passes them to `EGifPutScreenDesc` and `EGifPutImageDesc` (0x5dcba, 0x5e087, 0x5e978). The layout in 1.2 is therefore load-bearing in both directions.

---

## 2. Exported functions

Notation: *"sets Error=X"* means `GifFile->Error = X` (offset 0x60/0x40). "Readable/Writeable check" means `Private->FileState & 0x08/0x01`. When it fails, the function sets Error=111 (D) or 10 (E) and returns GIF_ERROR. All `int` returns are GIF_OK=1 or GIF_ERROR=0 unless stated otherwise. **No function ever sets a global error variable.** See `GifLastError`.

I/O is done by the internal macro `READ(gif, buf, n)`: `Private->Read ? Private->Read(gif, buf, n) : fread(buf, 1, n, Private->File)`. Writes go through `InternalWrite` (0x35ff): `Private->Write ? Write(gif, buf, n) : fwrite(buf, 1, n, File)`. Return values are compared against `n` as signed long. **Every read asks for exactly the bytes the GIF syntax requires; nothing is read ahead or buffered across calls.** Section 5 explains why ImageIO depends on this.

Addresses are given as x86_64 / i386.

### 2.1 Decoder: open, close, slurp

#### `GifFileType *__cg_DGifOpen(void *userData, InputFunc readFunc, int *Error)` (0x1150 / 0x132c)

* **Allocation:** `malloc(sizeof GifFileType)`, zeroed field by field (0x117d–0x11ed); `malloc(0x6168)` for Private.
* **Private initialisation:** FileHandle=0, File=NULL, FileState=READ, Read=readFunc. `GifFile->UserData = userData` is set **before** the first read, so `readFunc` can use `gif->UserData`.
* **Signature check:** reads 6 bytes through `readFunc`. If `readFunc` is NULL it calls `fread(...,NULL)` and crashes; this is upstream behaviour. Then `strncmp("GIF", buf, 3)`.
* **Screen descriptor:** calls `DGifGetScreenDesc` (reads 2+2+3 bytes, then 3*N bytes of global colour table in one read).
* **Success:** `GifFile->Error = 0`, `gif89 = (buf[3]=='9')` (always false for real files, a 5.0.x quirk with no observable effect). Returns the handle.
* **Failures** (the handle is freed and NULL returned):

  | cause | `*Error` (only if `Error != NULL`) |
  |---|---|
  | malloc failure | 109 |
  | short signature read | 102 |
  | not "GIF" | 103 |
  | `DGifGetScreenDesc` failure | **left untouched** (no code stored) |

* **Ownership:** the caller owns the returned `GifFileType` and must release it with `__cg_DGifCloseFile`. `userData` is never freed.
* Used by ImageIO at 0x5be39, 0x5c0dc, 0x5c5a3 and 0x6084a, always as `DGifOpen(readSession, _gifRead, &localErr)`. The error out-value is never inspected; `copyImageBlockSetGIF` zeroes it first.

#### `GifFileType *__cg_DGifOpenFileName(const char *path, int *Error)` (0x2d54 / 0x2e67)
`open(path, O_RDONLY)`. On -1, `*Error = 101` and returns NULL. Otherwise tail-calls `DGifOpenFileHandle(fd, Error)`.

#### `GifFileType *__cg_DGifOpenFileHandle(int fd, int *Error)` (0x2d8f / 0x2ea7)
Same as DGifOpen, with these differences:

* `f = fdopen(fd, "rb")`. A NULL result is **not checked**; the following `fread` crashes.
* Sets Private->FileHandle=fd, File=f, Read=NULL, UserData=NULL.
* On malloc failure: `*Error = 109` and `close(fd)`.
* On later failures: `fclose(f)` (which closes the fd), `*Error` as for DGifOpen.
* On success, the fd/FILE is owned by the handle and closed by DGifCloseFile.

#### `int __cg_DGifCloseFile(GifFileType *gif)` (0x1b06 / 0x1d1c), one argument
1. If `gif == NULL` or `gif->Private == NULL`, return GIF_ERROR. Nothing is set.
2. Free `Image.ColorMap` and `SColorMap` (NULLing both), `GifFreeSavedImages(gif)` (each SavedImage's `ImageDesc.ColorMap`, `RasterBits`, extension blocks, then the array), and `GifFreeExtensions(&ExtensionBlockCount, &ExtensionBlocks)`.
3. If the handle is not readable: Error=111 and return GIF_ERROR. **Private and the GifFileType are leaked; the handle stays valid.**
4. If `Private->File` is set and `fclose` fails: Error=110 and return GIF_ERROR. **Private and the GifFileType are leaked.**
5. Otherwise `free(Private)`, `free(gif)`, return GIF_OK.

For `DGifOpen` handles File is NULL, so nothing is closed and `userData` is not touched. ImageIO ignores the return value.

#### `int __cg_DGifSlurp(GifFileType *gif)` (0x315a / 0x3273)
This is upstream 5.0.4 behaviour.

* Sets `ExtensionBlocks=NULL, ExtensionBlockCount=0` (any previous ones leak), then loops on `DGifGetRecordType`.
* **Extension:** `DGifGetExtension`, then `GifAddExtensionBlock(&cnt, &blocks, ExtFunction, ExtData[0], ExtData+1)`. It **dereferences ExtData without a NULL check**, so an extension whose first sub-block has length 0 crashes. That is the 5.0.4 bug fixed in 5.0.5. Each continuation block is added with Function=0 (CONTINUE).
* **Image:** `DGifGetImageDesc`. Then `sp = &SavedImages[ImageCount-1]`.
  * Overflow guard `if (W<0 && H<0 && W > INT_MAX/H)` (effectively never true).
  * `RasterBits = malloc((size_t)(int)(W*H))`. This can overflow to a huge or negative size; failure returns GIF_ERROR **without setting Error**.
  * **Deinterlaces itself**: passes with offsets {0,4,2,1} and steps {8,8,4,2}, one `DGifGetLine` per row. Non-interlaced images are read with a single `DGifGetLine(gif, RasterBits, W*H)`.
  * Pending extension blocks move to `sp->ExtensionBlocks`.
* **Terminator:** returns GIF_OK. **No "ImageCount==0" check**, so a GIF with zero images succeeds.
* **Errors:** all callee errors propagate. A failed image leaves `ImageCount` incremented with a partially filled `RasterBits`.
* **Ownership:** all slurped data belongs to the handle and is freed by `DGifCloseFile`.

### 2.2 Decoder: sequential API

#### `int __cg_DGifGetScreenDesc(GifFileType *gif)` (0x1304 / 0x14f6)
DGifOpen* call this automatically. Readable check.

1. Reads SWidth and SHeight (LE16 each). Then reads 3 bytes `{packed, bg, aspect}`: `SColorResolution=((packed>>4)&7)+1`, `SBackGroundColor=bg`, `AspectByte=aspect`.
2. If `packed & 0x80`: `SColorMap = GifMakeMapObject(1<<((packed&7)+1), NULL)` (malloc failure gives Error=109), `SortFlag = (packed>>3)&1`. Then **one read of `3*ColorCount` bytes straight into `Colors`** (Apple change; upstream reads three bytes at a time).
3. Otherwise `SColorMap = NULL`. A previous SColorMap is **not** freed first and leaks if this is called twice.
4. Any short read gives Error=102 and `GifFreeMapObject(SColorMap); SColorMap=NULL`.

#### `int __cg_DGifGetRecordType(GifFileType *gif, GifRecordType *type)` (0x14fa / 0x16ed)
Readable check. Reads 1 byte (short read gives 102 and leaves `*type` unwritten):

| byte | `*type` |
|---|---|
| `','` (0x2c) | 2 |
| `'!'` (0x21) | 3 |
| `';'` (0x3b) | 4 |
| anything else | 0, Error=107, returns GIF_ERROR |

#### `int __cg_DGifGetImageDesc(GifFileType *gif)` (0x1701 / 0x1904)
Readable check. It must be positioned just after the `','` byte.

1. Reads Left, Top, Width, Height (LE16) into `gif->Image`. Reads 1 packed byte: `Image.Interlace = (packed>>6)&1`.
2. **Frees any previous `Image.ColorMap`.** If `packed & 0x80`, **allocates a new local colour map**: `GifMakeMapObject(1<<((packed&7)+1), NULL)`, then reads `3*ColorCount` bytes in **one** READ. `SortFlag` is left **uninitialised** (malloc garbage).
3. **Appends** a SavedImage: `SavedImages = SavedImages ? realloc(.., (ImageCount+1)*sizeof) : malloc(sizeof)` (realloc failure loses the old pointer). It copies `Image` into it and gives it its **own copy** of the local colour map (`GifMakeMapObject(count, colors)`), with RasterBits/extensions NULL/0. Then `ImageCount++`.
4. `PixelCount = (long)Width*Height`.
5. Inline `DGifSetupDecompress`: **reads 1 byte (LZW minimum code size) and does not check that the read succeeded or that the value is ≤ 8** (0x1943–0x19cc). It initialises ClearCode=1<<cs, EOFCode, RunningCode, RunningBits=cs+1, MaxCode1, StackPtr=0, LastCode=NO_SUCH_CODE (0x1002), Buf[0]=0, and Prefix[] = 0x1002 (`memset_pattern16`).
   * Code sizes 9–11 are accepted and decode, with pixel values truncated to a byte.
   * A code size ≥ 12 produces `D_GIF_ERR_IMAGE_DEFECT` on the first `DGifGetLine` (RunningBits > 12 check in `_DGifDecompressInput` at 0x2036).
6. Errors:

   | cause | Error |
   |---|---|
   | read failure (descriptor or local map) | 102; the local map is freed and set to NULL |
   | allocation failure | 109 |

7. **Ownership:** `gif->Image.ColorMap` and every `SavedImages[i].ImageDesc.ColorMap` belong to the handle and are freed by DGifCloseFile. Calling `DGifGetImageDesc` repeatedly (as ImageIO does, once per frame decode) grows `SavedImages` without bound until close. This is not a leak, but memory scales with the number of calls.

#### `int __cg_DGifGetLine(GifFileType *gif, GifPixelType *line, int len)` (0x1bc6 / 0x1ddc)
Readable check. `len==0` means `Image.Width`.

1. `PixelCount -= len`. If the unsigned result is > 0xffff0000 (i.e. it underflowed), Error=108 and return GIF_ERROR. PixelCount stays modified.
2. Decodes exactly `len` palette indices into `line` (no clamping against the colour map).
3. **No interlace handling.** Rows come out in stream order; the caller (ImageIO, or `DGifSlurp`) deinterlaces.
4. When PixelCount reaches 0, it drains the remaining data sub-blocks up to and including the 0 terminator, using `DGifGetCodeNext`. The stream is then positioned at the next record.
5. Decoder errors:

   | cause | Error |
   |---|---|
   | EOF code reached early | 113 |
   | invalid code or code-table overflow | 112 |
   | read failure | 102 |
   | empty data sub-block inside image data | 112 |
   | carried-over `StackPtr > 4095` | returns GIF_ERROR **without setting Error** (0x1c82) |

#### `int __cg_DGifGetPixel(GifFileType *gif, GifPixelType pixel)` (0x2f4b / 0x3082)
Readable check. `--PixelCount` with the same underflow check (108). Decodes **one** pixel into the **by-value parameter copy**, so the decoded value is discarded. This is a long-standing upstream API bug; 6.1.3 is identical. Drains the trailing blocks when PixelCount hits 0.

#### `int __cg_DGifGetExtension(GifFileType *gif, int *extCode, GifByteType **ext)` (0x15b5 / 0x17a9)
Readable check. Reads the label byte into `*extCode`, then tail-calls `DGifGetExtensionNext`.

#### `int __cg_DGifGetExtensionNext(GifFileType *gif, GifByteType **ext)` (0x163d / 0x1837)
**No state check**, so it works at any stream position. Reads 1 length byte `n`:

* `n > 0`: `*ext = Private->Buf` with `Buf[0]=n` (Pascal string); reads `n` bytes into `Buf+1`.
* `n == 0`: `*ext = NULL`.

Read failure gives Error=102. The buffer is library-owned, shared with the LZW input buffer, and **valid only until the next library call**.

#### `int __cg_DGifGetCode(GifFileType *gif, int *codeSize, GifByteType **block)` (0x1a10 / 0x1c0a)
Readable check. `*codeSize = Private->BitsPerPixel` (the LZW minimum code size consumed by DGifGetImageDesc). Then tail-calls `DGifGetCodeNext`.

#### `int __cg_DGifGetCodeNext(GifFileType *gif, GifByteType **block)` (0x1a36 / 0x1c44)
No state check. Same as ExtensionNext, except that on the terminator (`n==0`) it also sets `Buf[0]=0` and `PixelCount=0`. That way a following DGifGetLine fails with 108 instead of reading garbage. Read failure gives 102.

#### `int __cg_DGifGetLZCodes(GifFileType *gif, int *code)` (0x30a5 / 0x31e1)
Readable check. Returns the next raw LZW code in `*code`.

* On the EOF code: drains the sub-blocks to the terminator and sets `*code = -1`.
* On the Clear code: resets RunningCode, RunningBits and MaxCode1.

Errors as for DGifGetLine (102/112).

### 2.3 Encoder

#### `GifFileType *__cg_EGifOpen(void *userData, OutputFunc writeFunc, int *Error)` (0x21a8 / 0x2360)
* Allocates and zeroes the handle, allocates Private (0x6168), and allocates `HashTable = malloc(0x8000)` memset to 0xff.
* Sets FileHandle=0, File=NULL, FileState=WRITE, Write=writeFunc, `UserData=userData`, **gif89=false**, Error=0.
* Any allocation failure frees what was allocated and sets `*Error = 7`.
* Used by ImageIO at 0x5cbed as `EGifOpen(writeSession, _gifWriteFunc, &err)`.

#### `GifFileType *__cg_EGifOpenFileName(const char *path, bool testExistence, int *Error)` (0x339c / 0x34b0)
* `open(path, testExistence ? O_WRONLY|O_CREAT|O_EXCL (0xa01) : O_WRONLY|O_CREAT|O_TRUNC (0x601), 0600)`.
* On -1, `*Error=1`.
* Otherwise calls `EGifOpenFileHandle`. If that returns NULL, `close(fd)`.

#### `GifFileType *__cg_EGifOpenFileHandle(int fd, int *Error)` (0x33f7 / 0x3528)
Like EGifOpen, with these differences:

* `File = fdopen(fd, "wb")` (unchecked), Write=NULL, UserData=NULL.
* **`gif89` is not initialised** (malloc garbage; upstream 5.0.4 bug). The header written for fd-based files is therefore non-deterministically "GIF87a" or "GIF89a" unless extensions force 89a (see EGifPutScreenDesc).
* `*Error=7` on allocation failure. In that case the fd is **not** closed here, but EGifOpenFileName closes it.

#### `int __cg_EGifPutScreenDesc(GifFileType *gif, int width, int height, int colorRes, int bgColor, const ColorMapObject *cmap)` (0x2326 / 0x24e8)
1. If FileState already has SCREEN: Error=3. Writeable check.
2. Writes the version string from internal `EGifGetGifVersion` (0x3530): "GIF89a" if `gif89`, or if any `SavedImages[i].ExtensionBlocks[j].Function` or `gif->ExtensionBlocks[j].Function` is 0xfe/0xf9/0x01/0xff (that check also sets gif89). Otherwise **"GIF87a"**. A short write gives Error=2.
3. Stores SWidth/SHeight/SColorResolution/SBackGroundColor. `SColorMap = cmap ? GifMakeMapObject(cmap->ColorCount, cmap->Colors) : NULL` (a **private copy**; failure gives Error=7; any previous SColorMap leaks).
4. Writes LE16 width and height, then the packed byte `(cmap?0x80:0) | ((colorRes-1)<<4) | (cmap ? cmap->BitsPerPixel-1 : 7) | (cmap && cmap->SortFlag ? 8 : 0)`, then bgColor, then `gif->AspectByte`.
5. Writes `ColorCount` RGB triplets, 3 bytes per write. A short write gives Error=2.
6. Sets the SCREEN bit.

The return values of the width/height/packed writes are ignored.

#### `int __cg_EGifPutImageDesc(GifFileType *gif, int left, int top, int width, int height, bool interlace, const ColorMapObject *cmap)` (0x2595 / 0x2735)
The 7th argument is on the stack on both architectures.

1. Error=4 only if FileState has IMAGE **and** PixelCount > 0xffff0000 (an upstream quirk: starting a new image before finishing the previous one is **not** detected). Writeable check (10).
2. Stores `gif->Image` fields. `Image.ColorMap = cmap ? GifMakeMapObject(copy) : NULL`. The **previous `Image.ColorMap` is overwritten without being freed**, which leaks one map per frame; 6.1.3 fixes this.
3. Writes `','`, LE16 ×4, then the packed byte `(cmap?0x80:0)|(interlace?0x40:0)|(cmap?BitsPerPixel-1:0)`, then the local table. A short colour write gives Error=2.
4. **Afterwards**, if both `SColorMap` and `Image.ColorMap` are NULL: Error=5, GIF_ERROR (the descriptor has already been written).
5. Sets the IMAGE bit, `PixelCount = (long)width*height`, and runs the inline `EGifSetupCompress`: code size `max(2, (Image.ColorMap ?: SColorMap)->BitsPerPixel)` is written as one byte, the hash table is cleared, and a Clear code is emitted. A failure there sets Error=8 but the function still returns GIF_OK.

**Interlace is not performed.** With `interlace=true` the caller must supply rows in interlaced order. ImageIO always passes false (0x5e0c2, 0x5ebba).

#### `int __cg_EGifPutLine(GifFileType *gif, GifPixelType *line, int len)` (0x299d / 0x2ad0)
1. Writeable check. `len==0` means Image.Width. If `PixelCount < (unsigned)len`: Error=6.
2. `PixelCount -= len`.
3. **Masks the caller's buffer in place**: `line[i] &= CodeMask[BitsPerPixel]`. CodeMask is {0,1,3,7,…,0xff} at 0x4e00, so the input buffer is modified.
4. LZW-compresses. When PixelCount reaches 0, it emits the pending code, the EOF code and a flush, which writes the last sub-block plus a 0 terminator.
5. Any write failure in the compressor gives Error=8 (the internal buffered writer sets 2, then it is overwritten with 8).

ImageIO calls it once per row with `len = frame width` (0x5e127, 0x5ec3b) and passes its own row buffer.

#### `int __cg_EGifPutPixel(GifFileType *gif, GifPixelType pixel)` (0x3625 / 0x37a2)
Writeable check. PixelCount==0 gives Error=6. Otherwise `--PixelCount`, masks the pixel, and compresses 1 pixel.

#### `int __cg_EGifPutExtension(GifFileType *gif, int extCode, int extLen, const void *ext)` (0x2501 / 0x26a3)
Writeable check.

* `extCode==0`: writes only the low byte of `extLen`.
* Otherwise: writes `{0x21, extCode, extLen}`.

Then writes `extLen` bytes of `ext`, then `0x00`. `extLen > 255` is not rejected and produces a corrupt stream. Write results are ignored, so it always returns GIF_OK after the writeable check. ImageIO writes the GCB with `EGifPutExtension(gif, 0xf9, 4, gcb)` (0x5de20, 0x5eab3).

#### `int __cg_EGifPutExtensionLeader(GifFileType *gif, int extCode)` (0x3734 / 0x38bd)
Writeable check. Writes `{0x21, extCode}`. Returns GIF_OK.

#### `int __cg_EGifPutExtensionBlock(GifFileType *gif, int extLen, const void *ext)` (0x3771 / 0x38fc)
Writeable check. Writes the length byte then `extLen` bytes. Returns GIF_OK.

#### `int __cg_EGifPutExtensionTrailer(GifFileType *gif)` (0x37cb / 0x394e)
Writeable check. Writes `0x00`. Returns GIF_OK.

ImageIO uses the leader/block/trailer trio for two application extensions:

* NETSCAPE loop count (0x5dd6d–0x5ddcd, 0x5e9f9–0x5ea59): Leader(0xff); Block(11, "NETSCAPE2.0"); Block(3, {1, lo, hi}); Trailer.
* ICC profile (0x5de9f–0x5df2c): Leader(0xff); Block(11, "ICCRGBG1012"); blocks of 255 bytes, then the remainder; Trailer.

#### `int __cg_EGifPutComment(GifFileType *gif, const char *comment)` (0x3687 / 0x3805)
`len = strlen(comment)`.

* `len <= 255`: `EGifPutExtension(gif, 0xfe, len, comment)`. With `len==0` this produces `21 FE 00 00`, a stray byte that later breaks readers. This is upstream behaviour.
* Otherwise: Leader(0xfe), then 255-byte blocks, then the remainder, then Trailer.

#### `int __cg_EGifPutCode(GifFileType *gif, int codeSize /*ignored*/, const GifByteType *block)` (0x3954 / 0x3af7)
Writeable check, then `EGifPutCodeNext`. The code size is **not** written, because EGifPutImageDesc already wrote it.

#### `int __cg_EGifPutCodeNext(GifFileType *gif, const GifByteType *block)` (0x3975 / 0x3b27)
No state check.

* `block != NULL`: writes `block[0]+1` bytes (a Pascal block).
* Otherwise: writes `0x00` and sets `PixelCount=0`.

A short write gives Error=2.

#### `int __cg_EGifSpew(GifFileType *gif)` (0x39ee / 0x3b95), one argument
Writes the whole in-core image:

1. `EGifPutScreenDesc(SWidth, SHeight, SColorResolution, SBackGroundColor, SColorMap)`.
2. For each SavedImage with non-NULL RasterBits: its extension blocks (Leader for each Function≠0, then Block, then Trailer before the next non-continuation block), `EGifPutImageDesc(…, ImageDesc.Interlace, ImageDesc.ColorMap)`, then the rows. Interlaced images are written in 4-pass order **by EGifSpew itself**.
3. The trailing `gif->ExtensionBlocks`.
4. **`EGifCloseFile(gif)`**. On success the handle is freed.

The function returns at the first error, with the handle still open, so the caller must then call EGifCloseFile. `SavedImages` / `RasterBits` / extension blocks are **never freed** by EGifSpew or EGifCloseFile, and the library exports no way to free them. That is an upstream 5.0 limitation.

#### `int __cg_EGifCloseFile(GifFileType *gif)` (0x2c80 / 0x2da6), one argument
1. If gif or Private is NULL: GIF_ERROR (no Error set).
2. Not writeable: Error=10, GIF_ERROR. Nothing is freed and the handle stays valid.
3. Writes `';'` (result ignored).
4. Frees `Image.ColorMap`, `SColorMap`, `HashTable` and `Private`.
5. If File is set and `fclose` fails: Error=9, GIF_ERROR. **The GifFileType is leaked**, and Private is already freed, so the handle is half-dead.
6. Otherwise `free(gif)`, GIF_OK.

It does not terminate an unfinished image. ImageIO calls it at 0x5cd6b and ignores the result.

### 2.4 Colour maps, quantiser, error

#### `ColorMapObject *__cg_GifMakeMapObject(int colorCount, const GifColorType *colors)` (0x3d98 / 0x3f71)
* Returns NULL unless `colorCount == 1 << GifBitSize(colorCount)`, where `GifBitSize(n)` is the smallest i in 1..8 with `(1<<i) >= n`, else 9.
* **Accepted counts:** 2, 4, 8, …, 256, and also 512 (BitsPerPixel 9). 0, 1, non-powers of two and anything >512 return NULL.
* **Allocation:** `malloc(sizeof ColorMapObject)` and `Colors = calloc(colorCount, 3)`. Sets ColorCount and BitsPerPixel=GifBitSize. **`SortFlag` is not initialised.** Copies `colors` if non-NULL. The second-allocation failure path frees the first.
* **Ownership:** the caller frees with `GifFreeMapObject`. ImageIO keeps one per encode for the previous frame's palette (0x5e16c / 0x5e17e).

#### `void __cg_GifFreeMapObject(ColorMapObject *obj)` (0x3e36 / 0x4008)
NULL-safe. `free(obj->Colors); free(obj)`.

#### `int __cg_GifQuantizeBuffer(unsigned width, unsigned height, int *colorMapSize, GifByteType *r, GifByteType *g, GifByteType *b, GifByteType *out, GifColorType *outMap)` (0x4425 / 0x45ab)
This is the upstream 5.0.4 Heckbert median-cut quantiser.

* **Inputs:** three planar 8-bit channel buffers of `width*height` bytes. Colours are pre-reduced to 5:5:5; working memory is `malloc(32768 * sizeof entry)` (0xc0000 on x86_64).
* **`*colorMapSize`:** on input the requested maximum palette size (≤256); on output the size actually produced. Entries between the produced and requested size are zeroed.
* **Outputs:** `out[i]` receives palette indices; `outMap` receives averaged colours (`(sum<<3)/n`).
* **Return:** GIF_OK, or GIF_ERROR on malloc failure. No error codes are set.
* **Not thread-safe:** the qsort comparator `SortCmpRtn` (0x49f1) reads the static `SortRGBAxis` (`__DATA,__bss` 0x50a8) and sorts on one axis only.
* `width*height==0` makes the "first non-empty bin" scan run off the end of the array; that is an upstream bug.
* ImageIO calls it at 0x5daac with `*colorMapSize = (1<<bits) - (bits==8 && needsTransparency ? 1 : 0)`. It then appends a black transparent entry itself (0x5dada–0x5db8f).

#### `int __cg_GifLastError(void)` (0x4a0e / 0x4bc2): **Apple addition, a stub**
```
xorl %eax,%eax ; ret
```
It **always returns 0**. Nothing in the library ever sets a global error, and `__bss` contains only `SortRGBAxis`. It exists purely so that 4.x-era callers link. Errors are only observable via `GifFile->Error` and the `int *Error` out-parameters of the open functions.

### 2.5 Non-exported (private-extern) symbols present

These are listed in case third parties dlsym'd them; they **cannot** be bound by other images:

`_DGifExtensionToGCB`, `_DGifSavedExtensionToGCB`, `_EGifGCBToExtension`, `_EGifGCBToSavedExtension`, `_EGifGetGifVersion`, `__cg_EGifSetGifVersion` (non-exported despite the prefix), `_FreeLastSavedImage`, `_GifAddExtensionBlock`, `_GifApplyTranslation`, `_GifBitSize`, `_GifErrorString`, `_GifFreeExtensions`, `_GifFreeSavedImages`, `_GifMakeSavedImage`, `_GifUnionColorMap`, `__InitHashTable`, `__ClearHashTable`, `__ExistsHashTable`, `__InsertHashTable`.

`GifErrorString(int)` returns the standard 5.0.4 strings visible in `__cstring` (0x4b63–0x4d85), or NULL for unknown codes.

---

## 3. Error model summary

| channel | written by | values |
|---|---|---|
| `int *Error` (open functions) | DGifOpen, DGifOpenFileName, DGifOpenFileHandle, EGifOpen, EGifOpenFileName, EGifOpenFileHandle | only on failure, only if non-NULL. Never cleared on success. Never set by a DGifGetScreenDesc failure inside the open |
| `GifFile->Error` | every other function on failure; set to 0 by successful opens | D 101–113, E 1–10 (5.0 numbering) |
| `GifLastError()` | nothing | always 0 |

---

## 4. Memory ownership summary

| object | allocated by | freed by |
|---|---|---|
| GifFileType + Private (+ HashTable for encoders) | the open functions | DGifCloseFile / EGifCloseFile, success paths only (see the leaks noted above) |
| `SColorMap` | DGifGetScreenDesc, or EGifPutScreenDesc (always a **copy** of the caller's map) | close |
| `Image.ColorMap` | DGifGetImageDesc (local map), or EGifPutImageDesc (a copy) | replaced/freed by the next DGifGetImageDesc; **leaked** by repeated EGifPutImageDesc; freed by close |
| `SavedImages[]` and each `ImageDesc.ColorMap` | DGifGetImageDesc (every call appends) | DGifCloseFile |
| `RasterBits`, ExtensionBlocks | DGifSlurp | DGifCloseFile (decoder only). An encoder never frees them |
| buffers returned by DGifGetExtension(Next) and DGifGetCode(Next) | library (`Private->Buf`) | never freed by the caller; valid until the next call |
| ColorMapObject from GifMakeMapObject | the caller via this call | GifFreeMapObject |
| caller-built ColorMapObject passed to EGifPut* | the caller | the caller. The library only copies it |
| `userData`, caller FILE/fd | the caller | fd/FILE: closed by close for the *FileName/*FileHandle variants; userData: never |

All allocations use libSystem `malloc/calloc/realloc/free`, so a replacement must use the same default zone.

---

## 5. Behaviour ImageIO depends on (call protocol)

### 5.1 Decoding

* **`__CGImagePluginImageCountGIF`** (0x5c0b6):
  1. `DGifOpen`, then a loop on `DGifGetRecordType`.
  2. Extensions: `DGifGetExtension` and `DGifGetExtensionNext` until NULL. It inspects raw sub-block bytes:
     * GCB (0x5c217): requires `ext[0]==4`; packed=`ext[1]`, delay=`ext[2]|ext[3]<<8`, transparent=`ext[4]`.
     * ICC application extension: for `ext[0]>=11 && !strncmp(ext+1, "ICCRGBG1012", 11)` it records **`CGImageReadSessionSeek(session, 0, SEEK_CUR) - 1 - ext[0]`** as the ICC offset (0x5c1f5–0x5c211).
  3. For an image record it records `CGImageReadSessionSeek(session, 0, SEEK_CUR)` (the position just after `','`) as the frame offset (0x5c2f5). Then it calls `DGifGetImageDesc` and reads the fields listed in 1.4.
  4. It skips the image data with `DGifGetCode` plus `DGifGetCodeNext` until NULL.
* **`__CGImagePluginAddSourcePropsGIF`** (0x5be1a): the same walk. It concatenates sub-blocks using `ext[0]` as the length, reads comments (0xfe) and `NETSCAPE2.0` (loop count = LE16 at concatenated offset 12), and skips images with GetCode/GetCodeNext.
* **`__CGImagePluginInitGIF`** (0x5c542): `DGifOpen`, then **`CGImageReadSessionSeek(session, iccOffset, SEEK_SET)`, followed directly by `DGifGetExtensionNext` calls** with no record-type or extension-label call before them (0x5c7b8–0x5c84e). It concatenates the blocks and drops the first 11 bytes to get the ICC profile.
* **`_copyImageBlockSetGIF`** (0x605c7) and **`_decodeGIFFrame`** (0x616bc):
  1. One `DGifOpen` per block-set request (after `CGImageReadSessionRewind`).
  2. For each frame: **`CGImageReadSessionSeek(session, frameOffset, SEEK_SET)` followed directly by `DGifGetImageDesc`** (0x61752–0x6175a).
  3. Then `DGifGetLine(gif, row, frameWidth)` per row. ImageIO deinterlaces itself using its own `_gInterlacedOffset/_gInterlacedJumps` (0xe7a40/0xe7a50) and decodes clipped rows into a scratch buffer. On a `DGifGetLine` failure it fills the remaining rows with a fill index and still returns the image (partial decode, 0x61a3d–0x61bcc).
  4. `DGifCloseFile` at the end.

From this protocol a replacement **must** preserve:

1. **Exact consumption with no read-ahead.** Every call reads exactly the syntactic bytes through `InputFunc` (`_gifRead` → `CGImageReadSessionGetBytes`), so that the stream offset after each call is exactly at the GIF structure boundary. The ICC offset arithmetic depends on it.
2. **Position independence.** `DGifGetImageDesc` and `DGifGetExtensionNext` must work after an external seek of the underlying stream, with no state checks beyond "readable". The decompressor state must be fully reset by `DGifGetImageDesc`.
3. **No interlace handling in `DGifGetLine`.** Rows are delivered in stream order.
4. **Automatic drain** of trailing image sub-blocks when the last pixel is read.
5. The `DGifGetExtension(Next)` / `DGifGetCode(Next)` **Pascal-string buffer format** (`[0]=length`).
6. `gif->UserData` must hold `userData` before the first read callback, and the callback receives the `GifFileType*`.
7. A local colour map, when present, is in `gif->Image.ColorMap` after `DGifGetImageDesc`. A frame without one has `Image.ColorMap == NULL` (the previous frame's map must not linger), because ImageIO falls back to `SColorMap`.

### 5.2 Encoding (`__CGImagePluginWriteGIF`, 0x5cb0e)

1. `EGifOpen(session, _gifWriteFunc, &err)`.
2. `EGifPutScreenDesc(gif, W, H, colorRes = bits, bg = 0, &stackMap or NULL)`.
3. Optional NETSCAPE2.0 and ICC application extensions (leader/block/trailer).
4. Per frame: GCB via `EGifPutExtension(0xf9, 4, …)`. Then `EGifPutImageDesc(gif, x, y, w, h, false, frameNeedsLocal ? &stackMap : NULL)`. The decision compares against `gif->SColorMap` (offsets 0/4/0x10), so the replacement must store **a faithful copy with the same ColorCount and BitsPerPixel** there.
5. `EGifPutLine` per row (the row buffer may be masked in place).
6. `EGifCloseFile`.

ImageIO only checks for `== 1` (GIF_OK) on EGifPutScreenDesc, EGifPutExtension, EGifPutImageDesc, EGifPutLine and on the ICC leader/blocks/trailer.

### 5.3 Observable output quirk to keep or consciously change

Because `EGifOpen` sets `gif89=false`, `EGifSetGifVersion` is not exported, and the sequential API never populates `ExtensionBlocks`, **ImageIO-written GIFs start with "GIF87a" even though they contain GIF89 extensions.**

Verified: `sips -s format gif` produced `47 49 46 38 37 61` followed by `21 F9 04 09 …` and `21 FF 0B "ICCRGBG1012"`.

giflib 6.1.3 behaves the same way. Byte-exact compatibility requires keeping it, but emitting "GIF89a" would be more correct.

---

## 6. Differences from giflib 4.2.3 and 6.1.3

Pristine tarballs were downloaded from SourceForge into `scratchpad/re-gif/` (extracted in `x423/`, `x613/`):

| tarball | SHA-256 |
|---|---|
| `giflib-4.2.3.tar.gz` | 4d220d51c9024563da013b90a419244f9a6d87c42aa00fea450cde128214743b |
| `giflib-6.1.3.tar.gz` | b65b66b99f0424b93525f987386f22fc5efb9da2bfc92ad4a532249aaffbab0e |

The 5.0.0–5.0.6 tarballs (`x50/`) were also fetched to pin the base version.

### 6.1 Versus giflib 4.2.3 (what the "~4.2 era" assumption gets wrong)

| area | 4.2.3 | Apple libGIF (= 5.0.4) |
|---|---|---|
| GifFileType | 0x58 / 0x3c bytes; no AspectByte/ExtensionBlock*/Error; SColorMap 0x10, ImageCount 0x18, Image 0x20, SavedImages 0x40, UserData 0x48, Private 0x50 (x86_64) | 0x78 / 0x4c, see 1.2 |
| ColorMapObject | no SortFlag; Colors at +8 (both archs) | SortFlag +8; Colors +0x10 / +0xc |
| GifImageDesc.Interlace | `GifWord` (int) | `bool` |
| SavedImage | has `int Function` at 0x28 / 0x1c | removed; ExtensionBlockCount 0x28 / 0x1c |
| Open functions | `DGifOpen(user, func)`, `DGifOpenFileName(name)`, `DGifOpenFileHandle(fd)`, `EGifOpen(user, func)`, `EGifOpenFileName(name, bool)`, `EGifOpenFileHandle(fd)` | each has an extra `int *Error` |
| Map functions | `MakeMapObject` / `FreeMapObject` | `GifMakeMapObject` / `GifFreeMapObject` |
| Quantizer | `QuantizeBuffer`, moved out of the lib into util in 4.2 | `GifQuantizeBuffer` in the lib |
| Extension writing | `EGifPutExtensionFirst/Next/Last(gif, code, len, data)` | `EGifPutExtensionLeader(gif, code)` / `Block(gif, len, data)` / `Trailer(gif)` |
| Errors | global `_GifError`; `GifLastError()` returns and clears it; `GifError()`, `GifErrorString(void)` | per-handle `Error`; `GifLastError()` stub returns 0 |
| Version | global `EGifSetGifVersion(const char*)` | per-handle `EGifSetGifVersion(gif, bool)`, not exported |
| DGifGetComment | present | absent |

A 4.2.3 build **cannot** be used: every struct offset after `SBackGroundColor` differs, and the prototypes differ.

### 6.2 Versus giflib 6.1.3

**Struct ABI:** identical on both architectures (verified with `offsetof`, `scratchpad/re-off/off.c`). Error codes D_* are identical.

Prototype and semantic changes relevant to a shim:

| item | Apple (5.0.4) | giflib 6.1.3 |
|---|---|---|
| `DGifCloseFile` | `int (GifFileType*)` | `int (GifFileType*, int *ErrorCode)`; **always frees** the handle, even on the not-readable or fclose-failure paths (Apple keeps it alive and sets `gif->Error`) |
| `EGifCloseFile` | `int (GifFileType*)` | `int (GifFileType*, int*)`; on not-writeable it **frees** the GifFileType (Apple: no free, Error=10); on fclose failure it frees all (Apple leaks the GifFileType, sets Error=9) |
| `EGifSpew` | `int (GifFileType*)` | `int (GifFileType*, int *ErrorCode)` |
| E_ error codes | 1..10 | **201..210** (`E_GIF_ERR_OPEN_FAILED 201` …). This also affects the values stored in `gif->Error`. |
| `GifLastError` | exported stub returning 0 | does not exist |
| `DGifOpen` and friends, screen-desc failure | `*Error` untouched | `*Error = 104` |
| LZW min code size > 8 | accepted (9–11 decode; ≥12 gives 112 on the first line); read failure ignored | `DGifGetImageDesc` fails (102) **before** appending SavedImages / ImageCount++ |
| colour table reads | one READ of 3·N bytes | N READs of 3 bytes. Same bytes consumed; the callback pattern differs |
| `DGifGetLine` | subtracts then checks for wrap | checks `LineLen < 0 \|\| PixelCount < LineLen` first; PixelCount unchanged on error |
| `DGifSlurp` | crashes on an empty first sub-block; accepts 0×N frames; no "no images" check; leaves a failed frame counted | NULL-safe; rejects W/H ≤ 0; `NO_IMAG_DSCR` if zero images; decrements ImageCount on a failed frame |
| `GifMakeMapObject` | SortFlag uninitialised | SortFlag=false |
| `EGifOpenFileHandle` | `gif89` uninitialised | false |
| `EGifPutScreenDesc` / `EGifPutImageDesc` | leak the previous SColorMap / Image.ColorMap | free them, or reuse when the same pointer is passed |
| `GifQuantizeBuffer` | single-axis sort comparator | three-axis comparator, so the palette can differ for the same input. Same prototype (6.1.3 adds `const` on inputs) |
| Extra 6.x symbols | n/a | `DGifGetImageHeader`, `DGifGetGifVersion`, `EGifGetGifVersion` (public), GCB helpers public, font/drawing helpers, `reallocarray` (from `openbsd-reallocarray.c`) |
| Read/write macro | `READ` macro | `InternalRead`/`InternalWrite`, same semantics; no read-ahead |

### 6.3 Apple-specific changes relative to pristine 5.0.4

1. **`__cg_` prefix** on every public symbol. All other symbols are private-extern (hidden), including `__cg_EGifSetGifVersion`, `GifErrorString`, the GCB helpers and `GifBitSize`.
2. **`__cg_GifLastError`** added as a stub that returns 0.
3. **Bulk colour-table reads** in `DGifGetScreenDesc` (0x140f–0x1450) and `DGifGetImageDesc` (0x1821–0x187b). This explains the instruction-count deltas of those two functions (111 vs 129 and 201 vs 218).
4. No other semantic changes were found. The remaining per-function differences against a locally compiled 5.0.4 are register allocation and inlining (`DGifGetPrefixChar` and `DGifSetupDecompress` are inlined).

**Uncertain:** the build flags (e.g. whether Apple used `-Os`) are unknown. `_DGifDecompressLine` (271 vs 241 instructions) was checked by hand against the source rather than by mechanical diff.

---

## 7. What a translation layer over giflib 6.1.3 must do

1. **Build giflib 6.1.3 with hidden visibility.** Export only the 35 `__cg_*` symbols, for example by building the library sources with `-fvisibility=hidden` and adding a wrapper TU with `__attribute__((visibility("default")))` definitions. Make sure the bundled `reallocarray` and all un-prefixed giflib names stay unexported. Install name: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libGIF.dylib`, compat 1.0.0. Fat i386 + x86_64. Link only against libSystem.
2. **Pass-through wrappers** with identical prototypes, because the struct ABI is identical: `DGifOpen`, `DGifOpenFileName`, `DGifOpenFileHandle`, `DGifGetScreenDesc`, `DGifGetRecordType`, `DGifGetImageDesc`, `DGifGetLine`, `DGifGetPixel`, `DGifGetExtension(Next)`, `DGifGetCode(Next)`, `DGifGetLZCodes`, `DGifSlurp`, `EGifOpen*`, `EGifPutScreenDesc`, `EGifPutImageDesc`, `EGifPutLine`, `EGifPutPixel`, `EGifPutComment`, `EGifPutExtension*`, `EGifPutCode(Next)`, `GifMakeMapObject`, `GifFreeMapObject`, `GifQuantizeBuffer`.
3. **Arity adapters:**
   * `__cg_DGifCloseFile(g)` calls `DGifCloseFile(g, NULL)`.
   * `__cg_EGifCloseFile(g)` calls `EGifCloseFile(g, NULL)`.
   * `__cg_EGifSpew(g)` calls `EGifSpew(g, NULL)`.
   * Optional, for strict 5.0.4 semantics: on 6.1.3's error paths the handle is already freed, so a caller that reads `g->Error` after a failed close would use freed memory. To match Apple exactly, re-implement close in the wrapper: free maps, SavedImages and extensions, then call `fclose`; on failure set `g->Error` and return 0 **without** freeing `g`. ImageIO ignores both close results, so this only matters for third-party callers.
4. **Encoder error-code translation.** After every `EGif*` call, if `g->Error` is in 201..210 rewrite it to `Error-200`. Also translate `*Error` returned from `EGifOpen*`. D_ codes need no mapping. Third parties read `GifFileType.Error` at 0x60/0x40 directly, so the in-struct value must be translated, not just the return path.
5. **`__cg_GifLastError`**: return 0. Optionally return the last error from a thread-local variable. Nothing in ImageIO calls it.
6. **Open-time `*Error`:** 6.1.3 writes 104 on a screen-descriptor failure where Apple left `*Error` untouched. This is harmless, and arguably better; keep it or suppress it.
7. **Decide on the behaviour deltas:**
   * **LZW code size > 8.** 6.1.3 rejects it inside `DGifGetImageDesc`. That makes `__CGImagePluginImageCountGIF` stop with -1 on such frames, where Apple counted them and later produced a defect. Rejecting is the safer choice, but the image count can drop for malformed files.
   * **`GifQuantizeBuffer` palette.** To be bit-identical with 10.9 output, ship the 5.0.4 `quantize.c` comparator (single axis) instead of 6.1.3's. Either way, consider making `SortRGBAxis` thread-local, since ImageIO can encode concurrently.
   * **"GIF87a" header** for sequential writers: same in both, so keep it unless you deliberately change it (5.3).
   * **Defensive fixes 6.1.3 already provides:** NULL ExtData in DGifSlurp, the SortFlag init, the gif89 init, and the ColorMap leaks. Keep them; no client can rely on the old crashes or leaks.
8. **Preserve the I/O protocol of 5.1.** 6.1.3 already reads exactly the syntactic bytes and has no state checks in `DGifGetExtensionNext` / `DGifGetCodeNext`. Do **not** add buffering or read-ahead in the wrapper.
9. **Memory:** use the system `malloc` family (6.1.3 does), because callers free `GifMakeMapObject` results only through `__cg_GifFreeMapObject`. The invariant is still worth stating.

---

## 8. Open points and uncertainties

* Third-party clients: none were found in-box. The task brief states that ImageIO is the only in-box client; this was not re-verified system-wide here. Behaviour for exported functions ImageIO does not use (`DGifSlurp`, `EGifSpew`, `DGifGetPixel`, `DGifGetLZCodes`, the file-name and file-handle variants, comments, `EGifPutCode*`) is derived from disassembly plus the 5.0.4 source, not exercised at runtime.
* i386 behaviour was checked structurally (offsets, strides, `GifLastError` stub, bulk reads at i386 0x1605/0x1a22). A full i386 instruction-level walk was not done; the per-function instruction counts match the locally built i386 5.0.4 objects.
* `_DGifDecompressLine` was compared manually (the inlined `DGifGetPrefixChar` changes its shape). The 5.0.4 conditions are present: StackPtr > 4095 bails out at 0x1c82, the EOF code gives 113 at 0x1fed, and the trace-overflow guards give 112 at 0x2003/0x2010.
