# `libOpenEXR.dylib` — ABI specification for an OpenEXR 3.4 drop-in

Target binary: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libOpenEXR.dylib`
Mac OS X 10.9.5 (build 13F1911). Fat: `x86_64` + `i386`. Built from **OpenEXR 1.7.0 / IlmBase 1.0.2**, C++, local symbols retained.
Consumer: `/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO`.

All addresses below are the on-disk VM addresses from `otool -arch x86_64 -tV` (text starts at `0xba0`, so address == thin-file offset for the purposes of cross-reference). i386 addresses are given where they differ. Disassembly captured in scratchpad: `exr/lib64.s`, `exr/lib32.s`, `exr/w64.s` (demangled). ImageIO disassembly: `scratchpad/imageio64.s`.

> **Confidence legend:** ✓ = verified from disassembly/bytes; ≈ = inferred but strongly supported; ? = uncertain / needs a runtime check.

---

## 0. The headline surprise: the export is a *function*, not a data table

The task brief calls `__cg_EXRProcs` a *data symbol*. It is **not**. `nm -m` reports it as `(__TEXT,__text) external`, and the disassembly at `0xba0` is a function:

```
__cg_EXRProcs:                      ; 0xba0 (i386: 0x11b0)
    ... one-time init guard (initialized byte at __bss _cg_EXRProcs::initialized, 0xe92e0) ...
    leaq  exrReadRGBInfo(%rip), %rax ;  store into procs[0]
    movq  %rax, procs(%rip)          ;  procs @ __bss 0xe92e8
    leaq  exrReadRGBFloat, %rax      ;  procs[1]
    leaq  exrReadRGBUInt16, %rax     ;  procs[2]
    leaq  exrWriteHalfRGB, %rax      ;  procs[3]
    leaq  exrWriteHalfRGBFromFloat   ;  procs[4]
    leaq  exrWriteFloatRGB           ;  procs[5]
    ... mach_host_self / host_info(HOST_BASIC_INFO) → Imf::setGlobalThreadCount(ncpu) ...
    leaq  procs(%rip), %rax          ;  RETURN &procs
    retq
```

ImageIO treats it exactly this way (`_openexrprocs`, `imageio64.s:4c023`):

```
h  = CFBundleGetBundleWithIdentifier("com.apple.ImageIO.framework")
url= CFBundleCopyResourceURL(h, "libOpenEXR.dylib")
d  = dlopen(path, RTLD_LAZY/1)
f  = dlsym(d, "_cg_EXRProcs")
tbl= ((void*(*)(void))f)();          ;  <-- CALLS it, keeps return value
_openexrprocs.procs = tbl;           ;  cached under a pthread_mutex
return tbl;
```

So the exported symbol is a **zero-argument C function returning a pointer to a static table of 6 function pointers**. The replacement dylib must export `_cg_EXRProcs` with that calling convention. The init work (thread-count = CPU count via `host_info`) runs once, guarded by a `bool` in `__bss`; it is not thread-safe internally but ImageIO serialises the first call with `_openexrprocs.mutx`, so a plain guard is sufficient. The table lives forever (static storage); ImageIO never frees it.

### Table layout (both archs)

No version field. No count field. Just 6 pointers, in this fixed order:

| slot | offset x86_64 | offset i386 | symbol (demangled) | used by ImageIO 10.9.5? |
|-----|------|------|--------------------------------------------------------|------|
| 0 | `+0x00` | `+0x00` | `exrReadRGBInfo(const char*, int*, int*, unsigned*, void*)`            | **yes** — Init, via `*(%r14)` |
| 1 | `+0x08` | `+0x04` | `exrReadRGBFloat(const char*, int*, int*, unsigned*, void*)`           | **yes** — block decode, via `*0x8(%rax)` |
| 2 | `+0x10` | `+0x08` | `exrReadRGBUInt16(const char*, int*, int*, unsigned*, void*)`          | **yes** — block decode, via `*0x10(%rax)` |
| 3 | `+0x18` | `+0x0c` | `exrWriteHalfRGB(const char*, int, int, bool, const void*, const void*)` | **yes** — Write, via `*0x18(%r10)` |
| 4 | `+0x20` | `+0x10` | `exrWriteHalfRGBFromFloat(const char*, int, int, bool, const void*, const void*)` | **yes** — Write, via `*0x20(%rax)` |
| 5 | `+0x28` | `+0x14` | `exrWriteFloatRGB(const char*, int, int, bool, const void*, const void*)` | **NO** — never called (no `*0x28` reference in ImageIO) ✓ |

The table is zeroed `__bss` (`procs`, x86_64 `0xe92e8`, i386 `0xecb3c`) filled at first call; there are **no rebased pointers** to resolve in `__DATA` for the table itself — it is constructed by code, not by the dyld fixup machinery. (The brief's "slots are rebased pointers" is not how this build works; `dyldinfo -rebase` shows only `__got`/`__la_symbol_ptr`, not the table.) ✓

**Replacement must keep slot 5 populated** (ABI width = 6 slots) even though current ImageIO ignores it; a future ImageIO could call it. Pointer size differs per arch (8 vs 4), so emit a native `void*[6]`.

---

## 1. Slot prototypes, semantics, error & ownership

All six take a **filesystem path** (`const char*`), never a stream/buffer. The dylib opens the file itself with stdio (`Imf::InputFile`/`RgbaInputFile`/`RgbaOutputFile` on a path → `Imf::StdIFStream`/`StdOFStream`). **There is no `Imf::IStream` subclass crossing the boundary** — see §2.1.

### Return convention
Readers (slots 0–2) return `bool` (AL): `true` = success, `false` = failure. Writers (slots 3–5) are effectively `void` (ImageIO ignores the return of slots 3/4; it re-reads dimensions itself afterwards — see note on `cmpl $0x20` in §3.4). ✓

### Exception behaviour — **critical**
Every slot wraps its OpenEXR work in a C++ `try { … } catch(...)` (`___cxa_begin_catch`/`___cxa_end_catch`, visible as the landing pads at e.g. `exrReadRGBFloat` `0x1399`). **No C++ exception escapes the dylib.** On any `Iex`/`std` exception (corrupt header, truncated file, bad compression, allocation failure) the reader returns `false` and ImageIO sees a clean failure, not a crash. The replacement **must** catch all exceptions at the boundary (OpenEXR 3.4 still throws `IEX_NAMESPACE::BaseExc`; OpenEXRCore returns error codes — either is fine as long as nothing propagates out of the `extern "C"` frame).

### Allocation / ownership
- Readers write pixels into a **caller-supplied buffer** (last `void*` arg). The dylib never returns heap it owns across the boundary. Internal scratch (`Imf::Array2D<Rgba>` etc., `operator new[]`) is freed before return in both success and exception paths. ✓
- Slot 0 optionally fills a **caller-supplied `CFMutableDictionaryRef`** (5th arg). Values are `CFNumberRef` created with `CFNumberCreate` and **released after `CFDictionarySetValue`** (dict retains) — net ownership stays with the dict/caller. ✓
- Threading: `Imf::setGlobalThreadCount(ncpu)` is set once at table init; readers pass `Imf::globalThreadCount()` to `InputFile`/`RgbaInputFile` ctors, so decode is multi-threaded via IlmThread's pool (worker threads created lazily). The replacement should either set the global thread count similarly or pass an explicit count; ImageIO assumes the dylib manages its own threads. Each slot call is otherwise independent and re-entrant per file (no shared mutable state except the one-time init guard and the gamma LUT, both idempotent). ≈

### 1.0 `exrReadRGBInfo(path, int* outW, int* outH, unsigned* outFlags, void* dict)` — slot 0
Opens `Imf::InputFile(path, nThreads)`. (Note: slot 0 uses **`InputFile`**, not `RgbaInputFile`, and calls `exrGetChannels` only to compute `outFlags`.) Computes, from the **data window** (`Imf::Header::dataWindow()`):
```
*outW = dataWindow.max.x - dataWindow.min.x + 1
*outH = dataWindow.max.y - dataWindow.min.y + 1
```
✓ (`w64.s` `exrReadRGBInfo` `0xfdf`–`0xffb`). **The display window is ignored for sizing.** (See §4 — this is a validation point.)

`*outFlags` (from `exrGetChannels`, §2.2):
- `0` — plain RGB, opaque
- `1` — has alpha (channel "A" present, `0x80` bit)
- `5` — luminance/chroma image (Y/BY/RY present, `0x70` bits)
✓ (`0xf87`–`0xfc6`).

If `dict != NULL`, it iterates header attributes and, for each attribute whose **name** matches one of the fixed strings below, calls `readAttribute` (which only succeeds for `TypedAttribute<float>`), plus always sets `AspectRatio` from `Header::pixelAspectRatio()`. Keys written (CFString constants from ImageIO's `__cstring`), all `CFNumber`/float:
`ViewingExposure`, `ViewingWhitePointRed/Green/Blue`, `ViewingBlackPointRed/Green/Blue`, `ViewingGamma`, `ViewingSaturation`, `ViewingContrast`, `ViewingBrightness`, `ViewingSharpness`, `ViewingSepiaTone`, `AspectRatio`. ✓
**Only float scalar attributes are exported.** Chromaticities, strings, box/vector/matrix attributes, compression, line order, tiling — **none** are surfaced through this path. (The many `Imf::*Attribute` accessors in the binary are pulled in by the static OpenEXR lib, not used by the wrapper.) ?→ a replacement only needs to reproduce these ~16 float keys.

Returns `false` on exception **or** when a bounds check trips (see §4): `*outW>16384 || *outH>16384 || *outW<0 || *outH<0`.

### 1.1 `exrReadRGBFloat(path, int* outW, int* outH, unsigned* flags, void* outPixels)` — slot 1
`in/out` semantics of `flags`: on entry ImageIO passes a pointer whose low bits it has OR'd (`|0x100`, §3.3); on the channel test the function reads `(%r14)` bits to decide RGB vs RGBA interleave. Builds an `EXRFile` (see §2.3), sizes an `Array2D<RGBAFloat>` **or** `Array2D<RGBFloat>` from the data window, sets a framebuffer, `readPixels`, then converts the half samples to `float` via `half::_toFloat` LUT and writes **interleaved float** into `outPixels`:
- RGBA path: 16 bytes/pixel (`R,G,B,A` float), row-major, tight stride `W*16`.
- RGB path: 12 bytes/pixel (`R,G,B` float).
✓ (`0x1177`–`0x12f3`). `*outW/*outH` re-emitted from data window. Returns `bool`.

### 1.2 `exrReadRGBUInt16(path, int* outW, int* outH, unsigned* flags, void* outPixels)` — slot 2
Same structure as slot 1 but output is **unsigned 16-bit per channel**, and the half→uint16 conversion runs through a **gamma lookup table** built once by `macosxApplyOpenEXRDefaults`/`_openEXRGamma16` into `openEXRLookupTable` (`__bss` x86_64 `0xe9320`, i386 `0xecb56`; init guard `…lookupIntialized`). ✓
**Consequence:** the UInt16 output is **gamma-encoded / tone-mapped, not linear** — this is the default (non-float) decode ImageIO uses unless the client requests float (`kCGImageSourceShouldAllowFloat`). A faithful replacement must reproduce the same transfer curve (≈ a fixed gamma applied to the half value range) or colours will shift. ?→ exact curve needs extraction from `_openEXRGamma16` (gamma constant not yet decoded; marked uncertain). Pixel layout: RGBA16 = 8 bytes/pixel (`R,G,B,A` uint16), RGB16 = 6 bytes/pixel.

### 1.3 Writers — `exrWriteHalfRGB` / `exrWriteHalfRGBFromFloat` / `exrWriteFloatRGB` — slots 3/4/5
Signature: `(const char* path, int width, int height, bool hasAlpha, const void* pixels, const void* attrs)`.
- Builds `Imf::Header(width, height, pixelAspectRatio=1.0f, screenWindowCenter=(0,0), screenWindowWidth=1.0f, lineOrder=INCREASING_Y(0), compression=ZIP(3))`. ✓ (`0x1861`, `r9d=3`).
- Data window = `{0,0,width-1,height-1}`; display window defaults equal.
- Inserts channels `R,G,B` (+`A` if `hasAlpha`) as `Channel(HALF /*1*/, xSampling=1, ySampling=1, pLinear=false)`. ✓
- `writeAttributes(header, attrs)` copies caller float attributes back in (inverse of `readAttribute`; `writeFloatAttribute` adds `TypedAttribute<float>` from `CFNumber`). ✓
- Opens `Imf::RgbaOutputFile(path, header, channels, nThreads)` with `channels = WRITE_RGBA(0xF)` when `hasAlpha` else `WRITE_RGB(0x7)`, `setFrameBuffer`, `writePixels(height)`. ✓
- **slot 3** `exrWriteHalfRGB`: `pixels` already half (`Imf::Rgba`, 4×half = 8 B/px when RGBA).
- **slot 4** `exrWriteHalfRGBFromFloat`: `pixels` are 32-bit float RGBA; converted to half before writing. (ImageIO uses this when the source image is float — §3.4.)
- **slot 5** `exrWriteFloatRGB`: writes FLOAT channels; present but unused by this ImageIO.

Output is **always ZIP-compressed, HALF, scanline, single-part, INCREASING_Y**. A replacement writer need only match that (do **not** emit tiled/deep/multipart — ImageIO's reader can't consume them, §5).

---

## 2. Structs crossing the boundary

### 2.1 Input/output transport — **there is none beyond a path**
The only data types crossing the C boundary are: `const char*` path, `int*`, `unsigned*`, `void*` pixel buffers, and `CFDictionaryRef`/`CFNumberRef`. **No `Imf::IStream`, no `FILE*`, no byte buffer, no ImageIO read-session object is passed into the dylib.** The dylib re-opens the file by path using OpenEXR's own stdio streams.

This matters because ImageIO *does* have the bytes already (it ran Identify on a read session, §3.1) but then **hands the dylib only a filesystem path** it reconstructed via `CGImageReadSessionGetFilePath` / `CFURLGetFileSystemRepresentation`. Implications:
- Decoding requires a real seekable file on disk. For non-file sources ImageIO must first spool to a temp path (it has the byte pointer/size from `CGImageReadSessionGetBytePointer`/`GetSize`, `imageio64.s:4b721`). ≈
- The replacement can keep path-based I/O (`Imf::InputFile(const char*)`, or OpenEXRCore `exr_start_read` with a file) and need not implement a custom stream. If you prefer OpenEXRCore memory reads you may, but it is **not required** for ABI parity.

### 2.2 `exrGetChannels(const char*)` → `int` bitmask (internal, not a slot)
Opens `RgbaInputFile`, walks `Header::channels()`, OR-ing a bit per channel **name** via `strcmp`:
`R`→`0x01`, `B`→`0x04`, (`G`→`0x02`), `BY`→`0x10`, `RY`→`0x20`, `Y`→`0x40`, `A`→`0x80`. ✓ (`w64.s` `exrGetChannels` `0x28da`–`0x298e`; exact combinatorics of the `cmov` chain are intricate but the bit positions above are the operative ones).
Used two ways: `& 0x80` → "has alpha"; `& 0x70` → "is luminance/chroma (YC)". The YC bit drives `EXRFile` to use `RgbaInputFile` (which internally reconstructs RGBA from Y/RY/BY), vs plain `InputFile` for literal R/G/B.

### 2.3 `EXRFile` — internal wrapper object (24 bytes, x86_64)
```
struct EXRFile {               // ctor exrGetChannels() decides which branch
  bool                 isRgba;     // +0x00  (true → use RgbaInputFile)
  Imf::RgbaInputFile*  rgba;       // +0x08  (non-null iff isRgba)
  Imf::InputFile*      plain;      // +0x10  (non-null iff !isRgba)
};
```
✓ (`EXRFile::EXRFile` `0x2f4c`: if `exrGetChannels(path) & 0x70` → `new RgbaInputFile`, store at +8, `isRgba=1`; else `new InputFile`, store at +0x10, `isRgba=0`). `header()`, `readPixels(int,int)`, `setFrameBuffer(...)` dispatch on `isRgba`. This struct never crosses the boundary; it is an implementation detail of slots 1/2. A replacement can ignore it and branch internally.

`EXRFile::setFrameBuffer(R,G,B,A, int xStride, int yStride, int firstX?)` builds either a `RgbaInputFile::setFrameBuffer(Rgba*, xStride, yStride)` (RGBA path) or four `Imf::Slice`s named "R","G","B","A" inserted into an `Imf::FrameBuffer` and `InputFile::setFrameBuffer` (RGB path). Slices are `PixelType=HALF, xSampling=1, ySampling=1`. ✓ (`0x2d10`, `0x2d52`).

### 2.4 Image description returned to ImageIO
Only two scalars (`outW`,`outH` from **data window**) and a 3-value `flags` enum (0/1/5), plus the float-attribute dictionary. ImageIO derives everything else (bit depth, colour model) from its *own* decode-format choice, not from the dylib:
- **No** display-window/data-window distinction is exposed (data window wins; any non-zero data-window origin is silently dropped — pixels are delivered origin-relative).
- **No** channel list, line order, tiling, level mode, part count, or chromaticities are exposed.
- Pixel type is **not** reported; ImageIO decides half-path (uint16) vs float-path itself (§3.3) and the dylib obliges.

### 2.5 Pixel output contract
- Channels delivered: always **RGB or RGBA** (alpha only if present). YC images are converted to RGBA by `RgbaInputFile` inside the dylib. No arbitrary/extra channels (Z, AOVs) are ever returned.
- Interleaving: **packed interleaved**, R,G,B[,A], row-major, top-down (INCREASING_Y), tight stride = `W × bytesPerPixel`. No row-range or tile/region request mechanism exists — the whole image is decoded in one call. (ImageIO's "image block" is the entire frame; `copyImageBlockSet` requests all rows.) ✓
- Format: **float32** (slot 1) or **gamma-encoded uint16** (slot 2). half is never returned raw.
- Alpha: straight/unassociated as stored; ImageIO scans decoded alpha to decide opacity (`copyImageBlockSet` `0x4c4a4` reads the alpha half at pixel+6, stride 8, to detect a fully-zero/constant alpha). ≈

---

## 3. ImageIO call sequences

### 3.1 Identify — `__CGImagePluginIdentifyOpenEXR` (`imageio64.s:4b3f?`)
Pure magic-number check, **no dylib call**: reads first 4 bytes and compares `76 2F 31 01` ( = `0x01312F76`, the OpenEXR magic 20000630, little-endian). ✓ Then consults option dictionaries (`CFDictionaryGetValue` + `CFBooleanGetTypeID`) for format hints. If magic matches → claims the file.

### 3.2 Compare options — `__CGImagePluginCompareOptionsOpenEXR`
Compares two option dicts (float-allowed etc.) to decide cache reuse. No dylib call.

### 3.3 Init / properties — `__CGImagePluginInitOpenEXR` (`4b4ac…`)
1. `CGImagePluginGetProperties` / `GetOptions`; read `kCGImageSourceShouldAllowFloat`.
2. `CGImagePluginGetSession` → `CGImageReadSessionIsFinal` / `GetFilePath` / `GetBytePointer` / `GetSize` / `GetBytes` → obtain a filesystem path (spooling if needed).
3. `tbl = _openexrprocs()`.
4. `tbl->slot0(path, &w, &h, &flags, NULL)` — dimensions probe (dict = NULL). ✓ (`4b818`)
5. `tbl->slot0(path, &w, &h, &flags, mutableDict)` — fill the OpenEXR property dictionary. ✓ (`4b861`)
6. Stores dims; publishes dict under `kCGImagePropertyOpenEXRDictionary`. Sets the lazy image-block proc via `CGImagePluginSetImageBlockProc`.

Full pixel decode is deferred to `_copyImageBlockSetOpenEXR`:
- If **not** float (`-0x101(%rbp)==0`): `tbl->slot2(path,&w,&h,&flags, buf)` → uint16 RGBA, 8 B/px; scans alpha. ✓ (`4c44a`)
- If float allowed: `tbl->slot1(path,&w,&h,&flags, buf)`; sets `flags |= 0x100`. ✓ (`4c4e9`)
Buffer is `ImageIO_Malloc`'d by ImageIO sized from the dims the dylib reported, then handed to the slot as `outPixels`.

### 3.4 Encode — `__CGImagePluginWriteOpenEXR` (`4bda?…`)
1. Pull source bytes via `CGImagePixelDataProviderGetBytes` (+`memcpy`/`calloc` staging).
2. Resolve destination path (`CFStringGetFileSystemRepresentation`).
3. `tbl = _openexrprocs()`.
4. For a **16-bit/half** source: `tbl->slot3(path, w, h, hasAlpha, pixels, attrs)` (`*0x18`, `4be95`). The subsequent `cmpl $0x20, %eax` is ImageIO checking the source's bits-per-component (0x20=32) to branch, **not** a return code.
5. For a **32-bit/float** source: `tbl->slot4(path, w, h, hasAlpha, pixels, attrs)` (`*0x20`, `4bee4`).
   Slot 5 (`exrWriteFloatRGB`) is never selected. Output is ZIP/HALF regardless.

---

## 4. Bounds checks & corrupt-header exposure

**Wrapper-side (inside the dylib):**
- `exrReadRGBInfo` clamps both dimensions: fails if `w > 0x4000 (16384)`, `h > 0x4000`, `w < 0`, or `h < 0`. ✓ (`w64.s` `0xffd`–`0x1036`: `cmpl $0x4000` + `setg`, `sets` sign tests, OR-combined → return false). This is the primary guard against a hostile data window forcing a huge allocation.
- `exrReadRGBFloat`/`exrReadRGBUInt16` repeat the **same** `0x4000`/negative check *before* `resizeErase`/`malloc` of the pixel array. ✓ (`0x1145`–`0x1168`). So the dylib will not itself allocate an oversized `Array2D`.
- All paths are exception-guarded, so integer-overflow/`bad_alloc` deep in OpenEXR 1.7 becomes a clean `false`.

**Gaps / where a corrupt header can still bite ImageIO:**
1. **Dimension/stride trust in ImageIO.** ImageIO allocates `buf = ImageIO_Malloc(w * h * bytesPerPixel)` using the `w,h` the dylib *returned* (post-clamp ≤16384), and the dylib then writes `w*h*{8 or 16}` bytes into it. If the replacement ever returns `w,h` that pass the `0x4000` gate but `w*h*bpp` overflows 32-bit on i386 (16384×16384×16 = 4 GiB ⇒ 0 after 32-bit truncation), ImageIO could under-allocate and the slot would overflow the buffer. The original relies on the `0x4000` cap keeping the product bounded; **the replacement must keep the identical cap** and should additionally reject `w*h*bpp` overflow explicitly. ⚠
2. **Data-window origin dropped.** A data window with huge negative `min` but small `max` yields a modest `w,h`, yet `exrReadRGBFloat` computes a source pointer as `base + (min.x + y*min?)*bpp` using the window origin (`0x118a`–`0x1196` multiply `imull %r12d` where `r12 = dataWindow.min.y`). A crafted origin can make the framebuffer base pointer OpenEXR writes to land outside `buf`. OpenEXR 1.7 normally maps window coordinates safely, but this is exactly the class of 2016-era ImageIO EXR bug. **Validate that the data window is sane** (`min ≤ max`, origin within a reasonable range, and that `dataWindow ⊆` a sane bound) before returning, and deliver pixels clipped to the intersection of data & display windows. ⚠
3. **Display window never reconciled.** Because sizing uses only the data window, a file whose display window is tiny but data window is 16384² still allocates for the data window. If the replacement switches to display-window sizing it would change ImageIO's allocation expectations — **keep data-window sizing**. 
4. **UInt16 gamma LUT** indexes `openEXRLookupTable` by the 16-bit half pattern (`0..65535`), a full table, so no OOB there. ✓

Net advice for the replacement: reproduce the `≤16384 && ≥0` gate **and** add `(int64)w*h*bpp` overflow rejection and data-window sanity before any copy; catch everything; never trust channel sampling to be 1 (reject `xSampling!=1 || ySampling!=1` rather than mis-stride).

---

## 5. Mapping onto OpenEXR 3.4.x / Imath 3.2 (sources in `scratchpad/re-exr/openexr`, `…/imath`)

The wrapper uses only the **high-level C++ API**, all of which survives essentially unchanged into 3.4 (`src/lib/OpenEXR/Imf*`). Per slot:

| slot | 1.7 API used | 3.4 implementation | notes |
|------|--------------|--------------------|-------|
| 0 `exrReadRGBInfo` | `InputFile(path,n)`, `Header::dataWindow()`, `Header::channels()`, `pixelAspectRatio()`, attribute walk | identical: `Imf::InputFile`, `Header` accessors | float-attr export → iterate `header.begin()..end()`, `dynamic_cast`/`typedAttribute<float>` |
| 1 `exrReadRGBFloat` | `InputFile`/`RgbaInputFile` + `FrameBuffer`/`Slice`, `half::toFloat` | identical; `Imath::half` now from **Imath 3.2** (`half.h`), `toFloat` LUT still exists | |
| 2 `exrReadRGBUInt16` | same + custom gamma LUT | same; gamma LUT is Apple's own, reimplement verbatim | LUT curve = TODO extract from `_openEXRGamma16` |
| 3/4/5 writers | `RgbaOutputFile(path,header,channels,n)`, `Header(…,ZIP)`, `Channel(HALF,…)`, `writePixels` | identical `Imf::RgbaOutputFile` | ZIP, HALF, scanline |

`Imf::Rgba` is still 4×`half` = 8 bytes (verified in `ImfRgba.h`, 3.4) — binary-compatible with the uint16 RGBA layout. `setGlobalThreadCount`/`globalThreadCount` unchanged. `Imf::StdIFStream`/`StdOFStream` still present (`ImfStdIO.h`), so path-based I/O ports directly. **OpenEXRCore** (`src/lib/OpenEXRCore`) is an alternative if you want C-level control and its own error codes instead of exceptions, but the C++ `RgbaInputFile` path is the least-effort match.

### Features to support vs reject
- **Support:** single-part scanline, ZIP/ZIPS/PIZ/RLE/PXR24/B44/B44A/NONE on *read* (1.7 supported all these; `RgbaInputFile` handles them transparently). Half & float & uint channels on read. Chromaticities only insofar as `RgbaInputFile` applies YC→RGB — you don't surface them.
- **Reject / don't emit:** **Deep data, multipart, DWA/DWAB, HT256/HTJ2K** are all **post-1.7** and ImageIO 10.9.5 cannot consume them — the wrapper has no code for parts, deep, or these codecs. On encountering a deep or multipart file the replacement should fail cleanly (return `false`) exactly as a corrupt file. Do **not** advertise or produce tiled/deep/multipart output; ImageIO only ever asks for whole-frame scanline RGBA. DWA-compressed *input* would be rejected by 1.7's reader (unknown compression) → so a 3.4-backed replacement should likewise refuse (or it may transparently decode DWA, which is *safe* and a strict superset — acceptable, but flag it as behaviour drift). ≈
- **Tiled input:** `RgbaInputFile` in 1.7 can read tiled files (flattening to scanlines); 3.4 keeps this, so tiled EXRs will still decode. Keep that capability.

---

## 6. Open items / uncertainties
- `?` Exact gamma curve constant in `_openEXRGamma16` for slot 2 (uint16 transfer function) — needs a short extraction of the `pow`/table-fill math in `macosxApplyOpenEXRDefaults` (`w64.s` ~`0x1600`). Until then, uint16 output colour will not byte-match.
- `?` Precise `cmov` truth table in `exrGetChannels` for mixed channel sets (e.g. RGB+Y); bit *positions* are certain, the exact resulting code for odd combinations is not fully reduced.
- `≈` Whether ImageIO spools non-file sources to a temp path before calling slot 0 (strongly implied by `GetBytePointer`/`GetSize` + path reconstruction, not traced end-to-end).
- `✓` Slot 5 unused by this ImageIO build (no `*0x28` call anywhere in `imageio64.s`).
- `✓` No `Imf::IStream` subclass, no FILE*, no buffer crosses the boundary — path only.
