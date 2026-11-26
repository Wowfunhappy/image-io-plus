# libRadiance.dylib: ABI specification (Mac OS X 10.9.5, build 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libRadiance.dylib`

| | x86_64 | i386 |
|---|---|---|
| LC_UUID | 82A880BE-DEFD-3445-9809-71043BC55AFC | 9C0ED4D1-F0DC-3A50-AE3A-990B69B465D1 |
| install name / compat / current | `…/Resources/libRadiance.dylib`, 1.0.0 / 1.0.0 | same |
| dependencies | `/usr/lib/libSystem.B.dylib` only (`fgets`, `fread`, `fwrite`, `fprintf`, `perror`, `sscanf`, `strcmp`, `malloc`, `free`, `__bzero`, `exp`, `powf`, `frexp`, `ldexp`, `__maskrune`, `_DefaultRuneLocale`, `__stderrp`) | same |
| file SHA-1 (fat) | d231766bfe7d8db1394999cc55c7cce60c4ea5ee | |

ImageIO links it with `LC_LOAD_DYLIB`, so keep the install name and a compatibility version of at least 1.0.0.

The code is Bruce Walter's public-domain `rgbe.c` (`RGBE_ReadHeader`, `RGBE_ReadPixels`, `RGBE_ReadPixels_RLE`, `RGBE_Write*`, `rgbe2float`, `float2rgbe`) with Apple modifications. Apple added the four `__cg_Rad*` entry points, a private `FORMAT=float` raw format, two more resolution-string patterns, a 16384-pixel limit, and a **local tone-mapping operator** that runs only on the UInt16 path (`RangeCompression`, `doProcess`, `gaussianBlur`).

How the claims below were checked:

* Disassembly: `scratchpad/re-rad/rad64.s` and `rad32.s`.
* Tone mapper: re-implemented from the disassembly in `scratchpad/re-gif-scripts/radref.py`. It reproduces ImageIO's UInt16 output **bit-exactly** (16×8 and 40×30 random RLE-header images: 384/384 and 3600/3600 values identical). i386 ImageIO produced byte-identical UInt16 output to x86_64.
* Header and format behaviour: exercised through ImageIO with synthetic files (section 6).

"Scratchpad" means `/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad`. It is temporary.

All four exports return C99 `bool` (only `%al` is set). ImageIO tests it with `testb %al,%al`.

---

## 1. Exported functions

| symbol | x86_64 | i386 |
|---|---|---|
| `__cg_RadReadRGBSize` | 0x9b5 | 0x965 |
| `__cg_RadReadRGBFloat` | 0xa47 | 0x9fb |
| `__cg_RadReadRGBUInt16` | 0xb93 | 0xb47 |
| `__cg_RadWriteRGB` | 0xd35 | 0xd00 |

### 1.1 `bool __cg_RadReadRGBSize(FILE *fp, int *width, int *height)`

1. `*width = 0; *height = 0`. The pointers are written **before** any check, so they must be non-NULL.
2. Returns false if `fp == NULL`.
3. Calls `RGBE_ReadHeader(fp, &w, &h, &info)` (section 2). It returns false if the header is rejected, if `w` is not in 1..16384, or if `h` is not in 1..16384. The check is `cmpl $0x4000; ja` at 0xa0a and 0xa18. The constant `_maxDim = 0x4000` also exists at `__TEXT,__const` 0x2d00 but is not referenced.
4. On success stores `*width = w`, `*height = h` and returns true.

It consumes the header lines from `fp` and leaves the stream at the first pixel byte. It does not rewind.

### 1.2 `bool __cg_RadReadRGBFloat(FILE *fp, float *rgb)`

1. Returns false if `fp` or `rgb` is NULL.
2. **Re-parses the header from the current position of `fp`**, so the caller must supply a stream positioned at byte 0. The dimension checks are the same as in 1.1.
3. Dispatches on the format flag from the header:
   * `FORMAT=32-bit_rle_rgbe` (info flag 0x08): `RGBE_ReadPixels_RLE(fp, rgb, w, h)` (section 3.1).
   * `FORMAT=float` (info flag 0x10, Apple-specific): `ReadFloatPixels(fp, rgb, w, h)` (section 3.3).
   * Neither: returns false.
4. Returns true if and only if the reader returned 0.

**Output layout:**

* `w*h` pixels, 3 × `float32` per pixel in the order **R, G, B**, no alpha. It is tightly packed (stride `w*12` bytes) and row-major.
* Rows are in **file scanline order** (top row first for `-Y`), see 2.3.
* Values are linear radiance as decoded by `rgbe2float` (section 3.2). **EXPOSURE, GAMMA, PRIMARIES, COLORCORR and PIXASPECT are not applied.**

The caller must allocate `w*h*3*sizeof(float)` bytes. There is no size parameter, so the caller has to obtain `w` and `h` from `RadReadRGBSize` first. On failure partway through, the buffer is partially written.

### 1.3 `bool __cg_RadReadRGBUInt16(FILE *fp, uint16_t *rgb)`

1. Returns false if `fp` or `rgb` is NULL. Header and dimension checks are as in 1.2, also re-reading from the current position.
2. `tmp = malloc(w*h*3*sizeof(float))`. The result is **not checked**; a NULL buffer crashes in the pixel reader.
3. Reads float RGB into `tmp` with the same RLE/float dispatch as 1.2. If the read fails it frees `tmp` and returns false, leaving the output untouched.
4. **`RangeCompression(tmp, (long)w, (long)h, 40.0f, 0.3f)`**: a local tone-mapping operator that maps HDR to [0, 1] (section 4).
5. For each of the `w*h*3` floats `v`: `u = (float)((double)v * 65535.0 + 0.5); u = max(0.0f, u); out = (u > 65535.0f) ? 0xFFFF : (uint16_t)(int)u` (truncating `cvttss2si`; 0xcb8–0xcf1). Constants: 65535.0 at 0x2cf0, 0.5 at 0x2cf8, 65535.0f at 0x2cec.
6. Frees `tmp` and returns true.

**Output layout:** 3 × `uint16_t` per pixel, R, G, B, native (little) endian, tightly packed (stride `w*6`), rows in file order. The values are **tone-mapped and display-referred, not a linear scaling of radiance.**

### 1.4 `bool __cg_RadWriteRGB(FILE *fp, int width, int height, const void *pixels)`

**This is a stub:** `xorb %al,%al; ret` on both architectures (x86_64 0xd35, i386 0xd00). It always returns false and touches nothing.

* **Prototype:** inferred from the ImageIO call. ImageIO passes `(FILE*, int width, int height, NULL)`.
* **4th parameter:** its type is **uncertain**. It is never dereferenced, and presumably was meant to be a float-RGB pixel pointer. Treat it as `const void *`.
* **How pixels reach it:** they don't. `__CGImagePluginWriteRadiance` never fetches pixel data, and the RGBE writer code in the library (`RGBE_WriteHeader` 0x1ea1, `RGBE_WritePixels` 0x228c, `RGBE_WritePixels_RLE` 0x24bc, `float2rgbe` 0x2307) is **unreachable**. No function calls it.
* **Reachability:** on 10.9 `public.radiance` is not even listed by `CGImageDestinationCopyTypeIdentifiers()` (verified), and `CGImageDestinationCreateWithURL(..., "public.radiance", ...)` returns NULL. So ImageIO cannot write HDR at all.

For reference, the dead writer would emit:

```
#?<programtype or "RADIANCE">
[GAMMA=%g]
[EXPOSURE=%g]
FORMAT=32-bit_rle_rgbe

-Y %d +X %d
```

with Walter's RLE pixels. `float2rgbe` follows the original: values with `max < 1e-32` become 0; otherwise `frexp`, then `m*256/max`.

---

## 2. Header parsing: `RGBE_ReadHeader(FILE*, int *width, int *height, rgbe_header_info*)` (0x1f84, private)

Internal header-info struct, 0x1c bytes, never exposed:

```c
{ int valid; char programtype[16]; float gamma; float exposure; }
```

| `valid` bit | meaning |
|---|---|
| 0x01 | programtype present |
| 0x02 | GAMMA |
| 0x04 | EXPOSURE |
| 0x08 | FORMAT=32-bit_rle_rgbe (Apple) |
| 0x10 | FORMAT=float (Apple) |

The defaults are gamma = exposure = 1.0. The parsed gamma and exposure are **never used** by any export.

### 2.1 Algorithm

Lines are read with `fgets(buf, 128, fp)`; longer lines are split.

1. **First line.** If `buf[0..1] == "#?"`, record programtype: up to 15 characters starting at `buf+2`, stopping at NUL or `isspace` (via `__maskrune(…, _CTYPE_S)`). Then read the next line. Otherwise the first line itself is processed as an ordinary header line; the magic is **not required** by the library. ImageIO's identifier does require it (section 5).
2. **Header loop**, for each line:
   * `buf[0]` is NUL or `'\n'`: fail, printing `RGBE bad file format: no FORMAT specifier found` to stderr.
   * `strcmp(buf, "FORMAT=32-bit_rle_rgbe\n") == 0`: set 0x08 and leave the loop.
   * `strcmp(buf, "FORMAT=float\n") == 0`: set 0x10 and leave the loop.
   * `sscanf(buf, "GAMMA=%g")`, else `sscanf(buf, "EXPOSURE=%g")`: store the value. All other lines (SOFTWARE=, PIXASPECT=, PRIMARIES=, comments) are ignored.
   * EOF: `perror("RGBE read error")` and fail.
3. **After FORMAT,** lines are skipped until one **starting with `'\n'`**. Upstream instead required the very next line to be blank. Any EXPOSURE or GAMMA line after FORMAT is therefore skipped without being parsed (verified).
4. **Resolution line:** the next line is tried against three `sscanf` patterns in this order. A pattern succeeds only when `sscanf` returns 2.

   | pattern | first number | second number | notes |
   |---|---|---|---|
   | `"-Y %d +X %d"` | height | width | standard |
   | `"+X %d +Y %d"` | width | height | Apple |
   | `"+Y %d +X %d"` | height | width | Apple |

   If none matches: `RGBE bad file format: missing image size specifier` and fail.
5. Returns 0 on success, -1 on failure. Diagnostics go to **stderr** via `fprintf` and `perror`.

### 2.2 Line-ending and format consequences

* **CRLF files fail.** The FORMAT `strcmp` and the blank-line test require a bare `"\n"`, so the parser reaches EOF and reports "RGBE read error". Verified.
* `FORMAT=32-bit_rle_xyze` (XYZE files) is **rejected** ("no FORMAT specifier found"). Verified.
* There is no FORMAT-less fallback.

### 2.3 Orientation

The orientation of the resolution string is **parsed but discarded**. Pixels are always delivered in file scanline order, and each scanline is treated as a row of `width` pixels:

* `-Y H +X W`: correct, top-down.
* `+Y H +X W`: the image is returned **vertically flipped** relative to Radiance semantics, i.e. as stored. Verified with ImageIO.
* `+X W +Y H` (column-major): treated as W×H row-major. The real scanline length is H, so RLE files usually fail with "wrong scanline width" and flat files come out scrambled. This was inferred from the code and not exercised.
* Any `-X` variant, or `-Y … -X`: rejected.

---

## 3. Pixel decoding

### 3.1 `RGBE_ReadPixels_RLE(FILE*, float *data, int width, int height)` (0x2871)

This is Walter's algorithm with bounds checks.

* **Flat file:** if `width < 8` or `width > 0x7fff`, the whole image is read flat with `RGBE_ReadPixels(fp, data, w*h)`.
* **Per scanline:** read 4 bytes.
  * If they are not `{2, 2, hi, lo}` with `hi < 0x80`, the scanline is not RLE. Convert those 4 bytes as the first pixel, free the line buffer, and read **all remaining pixels of the image flat** (`width * remainingScanlines - 1`). Old-style flat files are handled this way, including a switch mid-file.
  * If `(hi<<8 | lo) != width`: `RGBE bad file format: wrong scanline width`, return -1.
* **Line buffer:** `malloc(4*width)`, allocated once and freed on every exit path. Allocation failure gives "unable to allocate buffer space", -1.
* **Channels:** decoded as 4 consecutive planes (R, G, B, E) of `width` bytes each.
  * Each run starts with a 2-byte read `{count, value}`.
  * `count > 128`: a run of `count-128` copies of `value`. A length of 0, or one that exceeds the space left in the plane, gives `bad scanline data`, -1.
  * Otherwise: a literal of `count` bytes, of which the first is `value` and the remaining `count-1` come from a further `fread`. `count == 0` or overflow gives `bad scanline data`.
  * A short read gives `perror("RGBE read error")`, -1.
* **Conversion:** each pixel `{R[i], G[i], B[i], E[i]}` is converted with `rgbe2float` into `data[3i..3i+2]`.

### 3.2 `rgbe2float` (0x242c) and `RGBE_ReadPixels` (0x23aa)

* `rgbe2float`:
  * `E == 0` gives (0, 0, 0).
  * Otherwise `f = (float)ldexp(1.0, E - 136)` and `R = r*f`, `G = g*f`, `B = b*f`, computed in float.
  * There is **no +0.5 mantissa offset** (original Walter behaviour). For example, `{128,128,128,129}` decodes to 1.0. Verified: `{0,255,0,128}` gives (0, 0.99609375, 0).
* `RGBE_ReadPixels(fp, data, n)`: reads `n` four-byte pixels one at a time. A short read gives `perror`, -1.

### 3.3 `ReadFloatPixels(FILE*, float *data, int width, int height)` (0xaf7)

This is Apple's private `FORMAT=float`. It reads `w*h` records of 12 bytes (`fread(buf,12,1)`) and copies them as three **native-endian** float32 values, R, G, B. A short read returns -1; a NULL argument also returns -1. Verified: a file containing raw `<3f` triplets decodes verbatim.

---

## 4. UInt16 tone mapping (`RangeCompression` 0xd3d, `doProcess` 0x1219, `gaussianBlur` 0x821)

All arithmetic is float32 unless marked `(double)`. Loop counters are compared as **float** (`(float)i < (float)N`), which is only exact for N ≤ 2^24. For larger images the last few pixels of a pass may be skipped or processed differently. This is **uncertain** and untested, but it is real code behaviour (for example 0x12a6–0x12e6). The reference model `radref.py` reproduces ImageIO exactly for small images.

`minss`/`maxss` semantics are `dst = (dst < src) ? dst : src`.

### 4.1 `gaussianBlur(float *img, int w, int h, float sigma)`

A separable recursive (IIR) blur, applied in place.

1. If `(double)sigma <= 1e-5`, return without doing anything.
2. `a = (float)exp(-5.994 / (double)sigma)` (constant at 0x2cd8); `b = 1.0f - a`.
3. Repeat **9 times**: for every row, a forward pass with `p = row[0]`, then for i = 0..w-1: `p = p*a + row[i]*b; row[i] = p`. Then a backward pass with `p = row[w-1]`, then for i = w-1..0: the same update.
4. Then repeat **9 times** the same forward and backward passes down every column.

### 4.2 `doProcess(float *R, float *G, float *B, float *T, long w, long h, float sigma, float gamma, float q1, float q2)`

Here `N = w*h`, and R, G, B, T are planar arrays of N floats.

1. Compute `mR`, `mG`, `mB` as the minima starting from 10000.0f. If any of them is < 0, subtract `m = min(mR, min(mG, mB))` from every sample of all three channels.
2. `T[i] = (R*0.3f + G*0.6f) + B*0.1f` (constants at 0x2ce8, 0x2d54, 0x2d58). Then `gaussianBlur(T, w, h, sigma)`.
3. For each channel `C[i] /= (T[i] + 1.0f)`.
4. (Dead code: T is min/max-normalised and raised to `powf(·, 0.3)`, but the result is never used afterwards.)
5. For each channel `C[i] = powf(C[i], gamma)`. Track per-channel minimum (initial 10000) and maximum (initial -10000). Then `mn = min` over all three channels, `mx = max` over all three, `rng = mx - mn`.
6. Build three 256-bin float histograms: bin = `(int)(((C-mn)/rng)*255.0f + 0.5f)`.
7. Find the clip points, iterating `i = 0..255` with `j = 255-i`:
   * `low`: if `low == 0` and any channel's bin[i] > q1, set `low = i`.
   * `high`: if `high == 255` and any channel's bin[j] > q2, set `high = j`.
   * Quirks: a match at bin 0 or bin 255 does not "lock" the value, so the search continues. If nothing matches, `low` = 0 and `high` = 255.
8. With `lo = low/255.0f` and `d = high/255.0f - lo`: for each channel, `r = ((C-mn)/rng - lo)/d`. Then `C = clamp(r, 0, 1)` via `(1.0f > r) ? (double)r : 1.0`, then `> 0 ? (float) : 0`.
9. (Dead code: a second set of histograms is computed and normalised but never used.)

### 4.3 `RangeCompression(float *rgb /*interleaved*/, long w, long h, float p0 = 40.0f, float p1 = 0.3f)`

1. `N = w*h`, `ratio = (float)N / 113472.0f` (0x2d40; 113472 = 394×288), `s = fabs(sqrt((double)ratio))`. This is the compiled `pow(ratio, 0.5)`, which has a special case giving +inf when ratio is -inf.
2. Allocate 8 planar buffers of `N` floats. If **any** `malloc` fails, return immediately: earlier buffers leak and the raw HDR floats are then clamped to 16 bit by the caller. De-interleave the input into two copies, (R1, G1, B1) and (R2, G2, B2).
3. `doProcess(R1, G1, B1, T1, w, h, sigma = (float)(40.0*s), gamma = 0.3f, q1 = (float)(N*0.002), q2 = (float)(N*0.001))`.
4. Mask: `M[i] = (R1>=1 || G1>=1 || B1>=1) ? 1.0f : 0.0f`. Then `gaussianBlur(M, w, h, (float)(8.0*s))`.
5. `doProcess(R2, G2, B2, T2, w, h, sigma = (float)(8.0*s), gamma = 0.3f, q1 = (float)(N*0.0004), q2 = (float)(N*0.0002))`.
6. Blend each channel: `v = (float)((double)C1*(1.0-(double)M) + (double)(C2*M))`, then `v = max(min(v, 1.0f), 0.0f)`. Re-interleave into `rgb`.
7. Free all 8 buffers.

The parameter `p0` is used only for the first sigma (`40*s`); `p1` is the gamma. Both are passed as constants by `RadReadRGBUInt16` (0x2ce4 = 40.0f, 0x2ce8 = 0.3f).

---

## 5. How ImageIO uses libRadiance

| ImageIO function | x86_64 | i386 | role |
|---|---|---|---|
| `__CGImagePluginIdentifyRadiance` | 0x52414 | | accepts only data starting with the 10 bytes `#?RADIANCE`, so `#?RGBE` files are not recognised (verified) |
| `__CGImagePluginInitRadiance` | 0x52553 | 0x54166 | reads the size (below) |
| `_copyImageBlockSetRadiance` | 0x52877 | 0x5448d | decodes pixels (below) |
| `__CGImagePluginWriteRadiance` | 0x527ef | 0x543f6 | write attempt (below) |

**`__CGImagePluginInitRadiance`:**

1. Proceeds only when `CGImageReadSessionIsFinal(session)` is true, i.e. the whole file is available.
2. `fp = CGImageReadSessionCreateFILE(session)`; `RadReadRGBSize(fp, &w, &h)` (0x52669); `fclose(fp)`.
3. Picks the output format from the decode options:
   * If `kCGImageSourceShouldAllowFloat` is kCFBooleanTrue: 32 bpc, 96 bpp, float flag `info+0xe8 = 1`. Observed CGImage bitmapInfo is 0x2100 (FloatComponents | ByteOrder32Little).
   * Otherwise: 16 bpc, 48 bpp. Observed bitmapInfo is 0x1000 (ByteOrder16Little).
4. bytesPerRow = `w*bpp/8`. Colour space is `CGColorSpaceCreateGenericHDR()`, alpha none.

**`_copyImageBlockSetRadiance`:**

1. `CGImageReadSessionRewind(session)`.
2. Allocates the block with `ImageIO_Malloc(rowBytes * blockHeight)`.
3. `fp = CGImageReadSessionCreateFILE(session)`, so the stream is at offset 0 and the header is parsed again.
4. Calls `info->float ? RadReadRGBFloat(fp, buf) : RadReadRGBUInt16(fp, buf)` (0x52b7c / 0x52b90).
5. `fclose(fp)` once after the loop.

Notes:

* **A false return is not treated as fatal.** The block is still created from whatever the buffer holds (0x52bad–0x52c64), so corrupt files yield garbage or partially decoded images instead of a decode failure.
* The library writes tightly packed rows. ImageIO's observed row bytes equal `w*12` (float) or `w*6` (u16): 192 for w=16 and 96 respectively. **Uncertain:** if `ImageIOCalculateRowBytesAndBlockHeight` ever pads `rowBytes` (for example on a row-alignment request from CoreGraphics), the packed output would be sheared. The library has no stride parameter.
* **Uncertain:** the loop allows multiple blocks, but each iteration would create a new FILE and re-parse the header, and only the last FILE is closed. In practice a single whole-image block appears to be used. The test decodes were correct, which is consistent with that, but the block count was not instrumented.

**`__CGImagePluginWriteRadiance`:**

* Calls `RadWriteRGB(CGImageWriteSessionCreateFILE(session), (int)GetWidth(provider), (int)GetHeight(provider), NULL)` (0x5285b), then `fclose`.
* It never reads pixel data, and the call always returns false.
* It is unreachable anyway, because `public.radiance` is not a destination type on 10.9.

---

## 6. Empirical checks (through ImageIO on this machine)

| input | result |
|---|---|
| `-Y 8 +X 16`, flat pixels, `EXPOSURE=2.0` before FORMAT | float output equals `rgbe2float` exactly; exposure not applied; rows top-down |
| RLE scanlines (runs and literals) | correct |
| `+Y H +X W` | same pixel order as the file (not flipped) |
| CRLF header | fails |
| `#?RGBE` magic | not identified by ImageIO |
| `FORMAT=32-bit_rle_xyze` | fails |
| `EXPOSURE`/`SOFTWARE` lines after FORMAT | ignored |
| `FORMAT=float` with raw `<3f` | decoded verbatim |
| UInt16 output | matches the `radref.py` model bit-exactly (x86_64); i386 output is byte-identical to x86_64 |

---

## 7. Limits, errors, allocation, side effects

* **Dimensions:** width and height must each be 1..16384. This is checked in all three readers, so the maximum is 2^28 pixels. The UInt16 path allocates `12*N` bytes plus **8 × 4N** bytes for tone mapping, i.e. 44·N bytes ≈ 11.8 GB at the limit. There are no overflow checks: `w*h*3` is computed as `int` and then sign-extended in `RadReadRGBUInt16` (0xc1b–0xc2b), which is fine up to 16384² × 3 < 2^31.
* **Errors:** there is no error code API, only bool returns. Diagnostics are printed to **stderr** (`RGBE bad file format: …`, `RGBE error: …`, `perror("RGBE read error")`). A replacement may silence them; nothing parses them.
* **Allocation:** all buffers are internal and freed before return, except the leak on partial `malloc` failure in `RangeCompression`. Callers own the output buffers and the FILE. The library never closes or rewinds the FILE.
* **Thread safety:** there is no mutable global state, so the functions are reentrant on distinct FILEs.
* The i386 build uses SSE arithmetic (x87 appears only for libm return values), and its results are identical to x86_64.

---

## 8. Replacement notes

* **Prototypes to implement:**

  ```c
  bool __cg_RadReadRGBSize(FILE*, int*, int*);
  bool __cg_RadReadRGBFloat(FILE*, float*);
  bool __cg_RadReadRGBUInt16(FILE*, uint16_t*);
  bool __cg_RadWriteRGB(FILE*, int, int, const void*);
  ```

  Export only these four symbols and link only against libSystem.
* **Float path:** can be served by any maintained RGBE reader (Radiance's `color.c`/`header.c`, OpenEXR-independent code, or `stb_image`'s HDR loader). The replacement must then:
  * keep top-down file order, but still accept `+Y` (decide whether to flip correctly or stay bug-compatible);
  * keep the no-+0.5 RGBE decode (`stb_image` uses `ldexp(1, e-136)` the same way);
  * not apply EXPOSURE;
  * output packed RGB float32 (`stb` defaults to returning 4 components only when requested);
  * enforce the 16384 limit;
  * re-parse the header from the FILE's current position (callers pass a fresh FILE at offset 0);
  * support Apple's `FORMAT=float` raw native-float variant, or decide to drop it. It is non-standard, and probably no real file uses it.
* **UInt16 path:** to match 10.9 output, the tone mapper in section 4 must be reproduced. `radref.py` is a verified executable specification of it. A library HDR decoder alone will **not** produce the same 16-bit values.
* **Write path:** returning false preserves 10.9 behaviour exactly. Implementing a real writer is optional, since ImageIO never calls it with pixels.
* **Robustness fixes are safe to add:**
  * check the result of the `malloc` in `RadReadRGBUInt16`;
  * accept CRLF;
  * handle the orientation correctly;
  * fix the float loop counters.
