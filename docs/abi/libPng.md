# libPng.dylib ABI specification (OS X 10.9.5, 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libPng.dylib`
(fat i386 + x86_64, local symbols kept; links only `/usr/lib/libz.1.dylib` (compat 1.0.0, current 1.2.5)
and libSystem). Version strings in the binary: `libpng version 1.5.12 - July 11, 2012`. All 58
exports are libpng 1.5.12 API names with the C prefix `_cg_` (Mach-O symbol `__cg_png_*`).

Reference sources used for comparison (pristine, downloaded for this work):
`$SCRATCH/re-png/x15/libpng-1.5.12` and `$SCRATCH/re-png/x16/libpng-1.6.59`
(`$SCRATCH` = `/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad`).
Disassembly: `$SCRATCH/re-png/dis/png64.s`, `png32.s`. Stock struct offsets were obtained by compiling
`offsetof()` dumpers against the 1.5.12 and 1.6.59 private headers for both archs
(`$SCRATCH/re-png/build15/off.c`, `$SCRATCH/re-png/infooff.c`).

Addresses below are image-relative (unslid) for libPng (x86_64 / i386) and ImageIO (x86_64 / i386).

---------------------------------------------------------------------------------------------------

## 0. Summary

* Apple's libpng is stock 1.5.12 plus **one inserted `png_struct` member** (`apple_flags`, a
  `png_uint_32` placed directly after `flags`) and a small "IMAGEIO_ZSTREAM" patch set that
  (a) defers `inflateInit` until the first inflate, (b) can switch IDAT (de)compression to **raw
  deflate (no zlib header/Adler-32)** for Apple "CgBI" (Xcode-crushed iPhone) PNGs, (c) can treat
  iCCP as an unknown chunk, (d) can suppress the "Extra compressed data" error, and (e) has a
  NEON zero-copy row path that is dead code on Intel.
* Every other export is stock 1.5.12 behaviour (string table identical to stock except
  `"IMAGEIO_ZSTREAM optimizations require 15-bit window."`; error, warning, CRC and user-limit
  code paths compared and found stock).
* ImageIO uses 53 of the 58 exports. It never calls `png_get_flags`, `png_set_flags`,
  `png_set_bgr`, `png_set_filter` or `png_destroy_info_struct`.
* ImageIO's only Apple-specific use: its CgBI user-chunk callback reads the CgBI flags word, calls
  `png_get_zstream()` and **dereferences `z_stream.state`** (only that field), then ORs bits
  0x1 and/or 0x2 into `apple_flags`.
* Direct struct access from ImageIO: `png_info->pixel_depth` (ICO plug-in), `z_stream.state`,
  plus the public structs `png_unknown_chunk`, `png_text`, `png_row_info`, `png_color`. All have
  identical layout in 1.6.59.
* A 1.6.x drop-in must: add the 5 Apple exports, accept ImageIO's `"1.5.12"` version string,
  restore 1.5.12's "no limits" defaults, support raw-deflate IDAT, and never call the flush
  callback (ImageIO's flush callback `CFRelease`s the session).

---------------------------------------------------------------------------------------------------

## 1. Apple-specific / non-stock exports

None of these five names exist in stock libpng 1.5.12 or 1.6.59 (grep of both trees: no match).

### 1.1 `png_struct` layout change that they expose

Stock 1.5.12 (this build's config) has `mode, flags, transformations, zstream`. Apple's build
inserts one `png_uint_32` after `flags`:

| field | stock x86_64 | Apple x86_64 | stock i386 | Apple i386 |
|---|---|---|---|---|
| `longjmp_buffer` (`jmp_buf`) | 0x000 | 0x000 | 0x00 | 0x00 |
| `longjmp_fn` | 0x098 | 0x098 | 0x48 | 0x48 |
| `error_fn` | 0x0a0 | 0x0a0 | 0x4c | 0x4c |
| `mode` | 0x0ec | 0x0ec | 0x74 | 0x74 |
| `flags` | 0x0f0 | 0x0f0 | 0x78 | 0x78 |
| **`apple_flags`** (name assumed) | - | **0x0f4** | - | **0x7c** |
| `transformations` | 0x0f4 | 0x0f8 | 0x7c | 0x80 |
| `zstream` (`z_stream`) | 0x0f8 | **0x100** | 0x80 | **0x84** |
| everything after `zstream` | n | n+8 | n | n+4 |

Evidence: `png_set_bgr` ORs 1 into 0xf8; `png_read_info` reads `chunk_name` at 0x1c8 (stock
0x1c0); `__cg_png_get_height` (local) reads 0x1ac (stock `height` 0x1a4); `png_set_longjmp_fn`
writes 0x98 (unchanged). Nothing before `flags` moved, so the `jmp_buf` is still at offset 0.
`png_info` is **not** modified (offsets match stock, see 3.2).

`apple_flags` is zeroed with the rest of the struct by `png_create_struct_2` (memset); nothing in
the library sets it.

### 1.2 `png_uint_32 png_get_appleflags(png_structp png_ptr)`

x86_64 0x7930 / i386 0x74fe. `return png_ptr->apple_flags;` (load from 0xf4 / 0x7c). **No NULL
check** (crashes on NULL, unlike most libpng getters).

### 1.3 `void png_set_appleflags(png_structp png_ptr, png_uint_32 flags)`

x86_64 0x793c / i386 0x7509. `png_ptr->apple_flags = flags;` (whole-word store, no NULL check,
no validation). Callers do read-modify-write.

### 1.4 `apple_flags` bits and every place libpng consults them

All references found by scanning every `0xf4(` / `0x7c(` operand in the dylib whose base is a
`png_struct` (other hits are `png_info` or stack slots):

| bit | meaning (inferred name) | where consulted | effect |
|---|---|---|---|
| 0x1 | `IMAGEIO_ZSTREAM` raw deflate | `_png_read_zstream` x86_64 0x27ee / i386 0x221f | When the lazily-initialised inflate stream is first set up: bit set -> `inflateInit2_(&zstream, -15, "1.2.5", sizeof(z_stream))` (raw deflate, no zlib header or Adler-32); clear -> `inflateInit_()` (zlib format). Decided **once**, at the first inflate of the struct's lifetime; later `inflateReset` keeps the mode. |
| 0x1 | (write) | `_png_write_IHDR` 0x1562b / 0x15b56 | If set and `zlib_window_bits != 15` -> `png_error("IMAGEIO_ZSTREAM optimizations require 15-bit window.")`. |
| 0x1 | (write) | `_png_write_IDAT` 0x15848 / 0x15d38 | If set, skips the stock "rewrite the zlib CMF byte for a smaller window" optimisation (there is no zlib header to rewrite). |
| 0x1 | (write) | `_png_zlib_claim` 0x17248 / 0x17826 | For `PNG_ZLIB_FOR_IDAT` only: `deflateInit2_(..., windowBits = bit ? -zlib_window_bits : zlib_window_bits, ...)` -> raw-deflate IDAT (CgBI-style output). Text/zTXt/iCCP compression (`PNG_ZLIB_FOR_TEXT`) is unaffected. |
| 0x2 | NEON zero-copy filter | `png_read_row` 0x497d / 0x44e5 | Only if also `(flags & 0x800 /*PNG_FLAG_CRC_CRITICAL_IGNORE*/)` and `png_ptr->read_filter[0] == png_read_filter_row_sub_apple_neon` (GOT slot 0x1c028 -> 0x18754): un-filter using the caller's `row` buffer as `prev_row` and skip the `memcpy` to `prev_row` and the final `png_combine_row` into `row`. **Dead on Intel**: `_png_init_filter_functions_apple` (0x5c2f) is an empty function and the `*_apple_neon` functions (0x18754, 0x1875a) are empty stubs, so `read_filter[0]` is always the C `png_read_filter_row_sub` and the comparison is always false. Bit 0x2 therefore has no effect on either Intel arch. |
| 0x4 | skip iCCP | `png_read_info` 0x1618 / 0xed8 | If set, an `iCCP` chunk is not passed to `png_handle_iCCP`; dispatch falls through to `png_handle_unknown` (so it reaches the user chunk callback / unknown-chunk storage like any unknown ancillary chunk). Only `png_read_info` checks it (not `png_read_end`). |
| 0x8 | tolerate trailing zlib data | `png_read_row` 0x4933 / 0x44ab | On `Z_STREAM_END` with `avail_out || avail_in || idat_size` non-zero, stock 1.5.12 calls `png_benign_error("Extra compressed data")` (an error by default, see 2.4). Apple calls `png_error` instead, **unless bit 0x8 is set, in which case the condition is ignored silently** and the row completes normally. |
| others | - | - | never tested |

ImageIO sets only 0x1 and 0x2 (section 1.7). 0x4 and 0x8 are reachable only by third-party
callers.

### 1.5 `png_uint_32 png_get_flags(png_structp)` / `void png_set_flags(png_structp, png_uint_32)`

`set` x86_64 0x1863f / i386 0x18b90; `get` 0x1864b / 0x18b9e. Raw access to the internal
`png_ptr->flags` word (0xf0 / 0x78), whole-word store, no NULL check. Values are libpng 1.5.12's
private `PNG_FLAG_*` bits (pngpriv.h):

```
0x00000001 ZLIB_CUSTOM_STRATEGY   0x00000002 ZLIB_CUSTOM_LEVEL     0x00000004 ZLIB_CUSTOM_MEM_LEVEL
0x00000008 ZLIB_CUSTOM_WINDOW_BITS 0x00000010 ZLIB_CUSTOM_METHOD   0x00000020 ZLIB_FINISHED
0x00000040 ROW_INIT               0x00000080 FILLER_AFTER          0x00000100 CRC_ANCILLARY_USE
0x00000200 CRC_ANCILLARY_NOWARN   0x00000400 CRC_CRITICAL_USE      0x00000800 CRC_CRITICAL_IGNORE
0x00001000 ASSUME_sRGB            0x00002000 OPTIMIZE_ALPHA        0x00004000 DETECT_UNINITIALIZED
0x00008000 KEEP_UNKNOWN_CHUNKS    0x00010000 KEEP_UNSAFE_CHUNKS    0x00020000 LIBRARY_MISMATCH
0x00040000 STRIP_ERROR_NUMBERS    0x00080000 STRIP_ERROR_TEXT      0x00100000 MALLOC_NULL_MEM_OK
0x00800000 BENIGN_ERRORS_WARN     0x01000000..0x10000000 ZTXT_CUSTOM_{STRATEGY,LEVEL,MEM_LEVEL,WINDOW_BITS,METHOD}
```

Not used by ImageIO. Exported presumably so Apple code can toggle CRC / benign-error behaviour
without `png_set_benign_errors` (which is not exported). Writing arbitrary values can corrupt
libpng state (e.g. ROW_INIT, ZLIB_FINISHED).

### 1.6 `z_streamp png_get_zstream(png_structp png_ptr)`

x86_64 0x7923 (`lea 0x100(%rdi),%rax`) / i386 0x74f1 (`$0x84 + png_ptr`). Returns
`&png_ptr->zstream`, the struct's single shared zlib stream (used for IDAT inflate, compressed
ancillary chunks, and deflate when writing). No NULL check (returns 0x100/0x84 for NULL).

`z_stream.state` is NULL until the first inflate on a read struct, because Apple defers
`inflateInit` (section 2.1). That is what ImageIO tests.

**ImageIO dereferences the returned pointer and reads only `->state`** (zlib's internal-state
pointer), offset 0x38 on x86_64 (ImageIO 0x3e2e7 `cmpq $0x0,0x38(%rax)`), 0x1c on i386
(0x3dbeb `cmpl $0x0,0x1c(%eax)`). It never writes through it and reads no other field.

### 1.7 How ImageIO uses the Apple exports: `_read_user_chunk_callback`

ImageIO x86_64 0x3e26a / i386 0x3db67, installed by `png_set_read_user_chunk_fn(png, ctx,
cb)` after `png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_ALWAYS /*3*/, "CgBI", 1)`
(`_kPNG_custom_chunks` = "CgBI\0" at ImageIO 0xe78a0), in `_initImagePng`, `_copyImageBlockSetPNG`
and `_decodePNG` (not the ICO paths).

```c
int read_user_chunk_callback(png_structp png, png_unknown_chunkp c) {
    if (*(uint32_t *)c->name != 'IBgC' /* "CgBI" little-endian 0x49426743 */) return 0;
    ctx = png_get_user_chunk_ptr(png);
    if (c->size != 4) { fwrite("PNG ERROR: CgBI chunk encountered with incorrect length\n", stderr); return -1; }
    uint32_t f = be32(c->data);
    ctx->cgbiFlags = (f == 0x10002002) ? (f | 0x30000000) : f;   /* ctx+0x118 x86_64, +0x90 i386 */
    if (f & 0x10000000) {                                        /* tests the ORIGINAL f */
        if (png_get_zstream(png)->state != NULL) png_error(png, "Too late to change zlib mode.");
        png_set_appleflags(png, png_get_appleflags(png) | 0x1);   /* raw-deflate IDAT */
    }
    if (f & 0x20000000)
        png_set_appleflags(png, png_get_appleflags(png) | 0x2);   /* inert on Intel */
    CFDictionarySetValue(ctx->props, CFSTR("is_PNG_crushed"), kCFBooleanTrue);
    return 1;
}
```

ImageIO does the CgBI channel work itself: `_SetPNGUserTransform` (0x37ab8 / 0x37292) installs
`png_set_read_user_transform_fn` with `_transform_rgba_to_bgra_vImage` (0x3e219) or
`_transform_rgba_to_premul_rgba_vImage` (0x52155), both of which read `png_row_info->width`
(offset 0) and `->rowbytes` (offset 8 / 4) and call vImage on the row in place.

Struct offsets ImageIO relies on here (`png_unknown_chunk`): `name[5]` at 0, `data` at 8 / 4,
`size` at 0x10 / 0x0c. Identical in 1.6.

---------------------------------------------------------------------------------------------------

## 2. Behavioural modifications vs stock 1.5.12

### 2.1 Lazy inflate initialisation (read structs)

`png_create_read_struct_2` (0xe01 / 0x633) differs from stock:

| stock 1.5.12 | Apple |
|---|---|
| `zbuf_size = PNG_ZBUF_SIZE` (8192 prebuilt) | `_png_initialize_zbuf` (0x111d / 0x994): `zbuf_size = 0x4000` (16 KiB; write side also 0x4000, so this is a config value) |
| `zbuf = png_malloc_warn()`, failure -> destroy struct, return NULL | `zbuf = png_malloc()` (OOM -> `png_error`) |
| `inflateInit(&zstream)` immediately, errors -> warning + NULL | **no inflateInit**; `zstream.state = NULL`, `zalloc/zfree/opaque` set, `next_out=zbuf, avail_out=zbuf_size` |
| version mismatch (`png_user_version_check` false) -> NULL | result stored in a local and **ignored**: a struct is returned even on major/minor mismatch (a warning is still emitted) |

`_png_read_zstream(png_ptr)` (0x27d3 / 0x21fe, new) replaces every IDAT/ancillary `inflate()`
call: if `zstream.state == NULL` it calls `inflateInit2_(-15)` or `inflateInit_()` per
`apple_flags & 1` (errors -> `png_error("zlib memory error" | "zlib version error" | "Unknown zlib
error")`), then returns `inflate(&zstream, Z_PARTIAL_FLUSH)`. Callers: `png_read_row` (0x4869),
`png_read_finish_row` (0x64e6), `png_inflate` (0x270b, used for zTXt/iCCP/iTXt). Stock
`png_inflate` used `Z_NO_FLUSH`; output is the same.

Consequence: once `apple_flags & 1` is set before the first inflate, **all** compressed data on
that struct (IDAT and any later zTXt/iTXt/iCCP) is decoded as raw deflate. *Uncertain* whether
real CgBI files carry zlib-wrapped ancillary chunks; ImageIO would then drop them with a "Data error
in compressed datastream" warning.

Progressive reading (`png_process_data`, not exported) still calls `inflate` directly on the
uninitialised stream (0xbcdf); it is unreachable through the export table.

The write path (`png_create_write_struct_2`, 0x13909) is stock apart from the 16 KiB zbuf.

### 2.2 `png_read_row` "Extra compressed data"

See bit 0x8 above. With `apple_flags == 0` (ImageIO always) behaviour equals stock, because stock
`png_benign_error` is fatal unless `png_set_benign_errors` was called (not exported, and
`PNG_FLAG_BENIGN_ERRORS_WARN` is never set at create time).

### 2.3 Error / warning handling: stock

* `png_error` (0x99b0): calls `error_fn` if set; if it returns, prints `"libpng error: %s\n"`
  to stderr and `png_longjmp(png, 1)` -> `longjmp_fn(jmp_buf,1)` or `abort()`.
* `png_set_longjmp_fn` (0xfad / 0x7fe): returns NULL unless `jmp_buf_size == sizeof(jmp_buf)`
  (0x94 x86_64, 0x48 i386); stores `longjmp_fn` at 0x98 / 0x48; returns `png_ptr` (the jmp_buf is
  at offset 0).
* create functions use `sigsetjmp(png_jmpbuf, 0)` internally and `abort()` if it fires (stock
  `PNG_ABORT`).
* `png_benign_error` (0x9e6c): warning if `flags & 0x800000`, else `png_error`. Stock.
* `png_warning` / `png_chunk_warning` / `png_chunk_error`: stock.

### 2.4 CRC handling: stock

`png_set_crc_action` (0xcd64) and `png_crc_error` / `png_crc_finish` (0x1d3d / 0x1c86) match
stock 1.5.12 exactly (ancillary vs critical by bit 5 of the first name byte; `CRC_*` flag bits as
above; a CRC error in a critical chunk is `png_chunk_benign_error` -> fatal unless USE is set).

### 2.5 Limits: stock "no limits" configuration

`user_width_max = user_height_max = 0x7fffffff`, `user_chunk_cache_max = 0`,
`user_chunk_malloc_max = 0` (create functions, offsets 0x424/0x428/0x42c/0x430). This is stock
1.5.12 without `PNG_SAFE_LIMITS_SUPPORTED`. `png_set_user_limits` exists but is not exported.

### 2.6 Dead Apple helpers (not exported, unreferenced)

`png_set_idat_size` (0x18748, writes `idat_size` 0x208), `png_set_row_number` (0x1873c,
`row_number` 0x1c4), `png_get_do_filter` / `png_set_do_filter` (0x18663 / 0x18670, byte 0x226),
`__cg_png_get_height` (0x18657, local despite the prefix), `png_cleanup_for_write_start_row`
(0x1867d, frees row buffers), the empty NEON stubs. They look like hooks for a parallel/segmented
encoder. Nothing calls them and they cannot be reached from outside, so no replacement is needed.

---------------------------------------------------------------------------------------------------

## 3. How ImageIO drives libpng (contract a replacement must honour)

### 3.1 Call sites

| ImageIO function | x86_64 | i386 | role |
|---|---|---|---|
| `_initImagePng` | 0x341a4 | 0x338d8 | header parse / properties (read_info, update_info, getters, text, iCCP, cHRM, gAMA, sRGB, PLTE, pHYs) |
| `_copyImageBlockSetPNG` | 0x36524 | 0x36006 | block decode; **skips rows with `png_read_row(png, NULL, NULL)`** |
| `_decodePNG` | 0x5219d | 0x53d6a | full decode |
| `_SetPNGUserTransform` | 0x37ab8 | 0x37292 | CgBI swizzle / premultiply user transform |
| `_read_user_chunk_callback` | 0x3e26a | 0x3db67 | CgBI (section 1.7) |
| `_writeOnePng` | 0x512cb | 0x52e15 | encoder |
| `__CGImagePluginInitICO` / `_decodeICO_PNG` | 0x5823f / 0x5a052 | 0x5a442 / 0x5c433 | PNG-in-ICO |
| `_handle_error` (PNG) / `_handle_warning` | 0x50850 / 0x5089f | 0x5248a / 0x524ec | callbacks |
| `_handle_error` (ICO) / `_handle_warning` | 0x59fbd / 0x5a007 | 0x5c381 / 0x5c3e0 | callbacks |
| `_read_fn` (PNG / ICO) | 0x35f11 / 0x5a00d | 0x35a29 / 0x5c3e5 | read callback |
| `_write_fn` / `_flush_fn` | 0x5201c / 0x52061 | 0x53bbb / 0x53c09 | write callbacks |

Read setup sequence (identical in `_initImagePng`, `_copyImageBlockSetPNG`, `_decodePNG`):

```
png = png_create_read_struct("1.5.12", NULL, _handle_error, _handle_warning);
if (kCGImageSourceSkipCRC == kCFBooleanTrue || atoi(getenv("IMAGEIO_SKIP_CRC")))  /* init only; block decode uses a cached flag */
    png_set_crc_action(png, PNG_CRC_QUIET_USE, PNG_CRC_QUIET_USE);          /* 4, 4 */
info = png_create_info_struct(png);
if (sigsetjmp(*png_set_longjmp_fn(png, longjmp, sizeof(jmp_buf)), 0)) goto fail;
png_set_read_fn(png, session, _read_fn);
png_set_palette_to_rgb(png); png_set_expand_gray_1_2_4_to_8(png);       /* conditional */
png_set_keep_unknown_chunks(png, 3, "CgBI", 1);
png_set_read_user_chunk_fn(png, ctx, _read_user_chunk_callback);
png_read_info(png, info);
[_SetPNGUserTransform]  [png_set_filler(png, 0xffffffff, PNG_FILLER_AFTER)]  [png_set_interlace_handling]
if (png_get_valid(png, info, PNG_INFO_tRNS)) { png_set_tRNS_to_alpha(png); png_read_update_info(png, info); }
png_read_row(...) ...      /* without read_update_info when no tRNS: relies on read_row's own start_row */
png_destroy_read_struct(&png, &info, NULL);
```

ICO paths use plain `setjmp` instead of `sigsetjmp` and no CgBI/CRC handling, and call
`png_read_end`.

Write sequence (`_writeOnePng`): `png_create_write_struct("1.5.12", NULL, _handle_error,
_handle_warning)`, `sigsetjmp`, `png_set_PLTE`, `png_set_IHDR(.., interlace, 0, 0)`, `png_set_pHYs(..,
unit 1)`, `png_set_gAMA(double)`, `png_set_cHRM(8 doubles)`, `png_set_text` (one iTXt:
`compression = PNG_ITXT_COMPRESSION_NONE (1)`, key `"XML:com.adobe.xmp"`, `text_length = 0`,
`itxt_length = len`, `lang = lang_key = NULL`), `png_set_iCCP(png, info, "ICC Profile", 0, data, len)`,
`png_set_write_fn(png, session, _write_fn, _flush_fn)`, `png_write_info`,
`png_set_filler(png, 0, 0|1)` (strip X byte, after write_info), `png_get_rowbytes`,
`png_set_interlace_handling`, `png_write_row` loop, `png_write_end`, `png_destroy_write_struct`.

Getter values queried: `png_get_valid` with 0x10 (tRNS), 0x1000 (iCCP), 0x800 (sRGB), 0x4 (cHRM),
0x1 (gAMA); also `get_color_type/bit_depth/channels/image_width/image_height/rowbytes/
interlace_type/x,y_pixels_per_meter/sRGB/PLTE/cHRM/gAMA/iCCP/text/io_ptr/user_chunk_ptr`.

### 3.2 Callback semantics the library must preserve

* **error_fn** (`_handle_error`): `LogError("PNG", "%s\n", msg)` if `msg && *msg` (ICO version
  logs "ICO" and dereferences `msg` **without a NULL check**, so `error_fn` must always receive a
  non-NULL string), then `siglongjmp(*png_set_longjmp_fn(png, longjmp, sizeof(jmp_buf)), 1)` (ICO
  version: `longjmp`). So `png_set_longjmp_fn` must be callable from inside the error callback and
  return the same `jmp_buf` the caller `sigsetjmp`'d. The size passed is 0x94 (x86_64) / 0x48
  (i386). On i386, `sigsetjmp` stores its savemask word at `jmp_buf+0x48`, which is
  `png_ptr->longjmp_fn`; this is harmless only because the handler re-installs `longjmp_fn`
  before jumping. Keep `jmp_buf` at offset 0 and `longjmp_fn` directly after it, as 1.6 does.
* **warning_fn** (`_handle_warning`): no-op. All warnings and benign errors downgraded to warnings
  are silently ignored.
* **read_fn**: `CGImageReadSessionGetBytes(png_get_io_ptr(png), buf, n)`; short read ->
  `png_error(png, "")` (empty message, so nothing is logged).
* **write_fn**: `CGImageWriteSessionPutBytes`; short write -> `png_error(png, "Write Error")`.
* **flush_fn** (`_flush_fn`): **`CFRelease(png_get_io_ptr(png))`**. Apple's libpng reaches
  `png_flush` only via `png_write_flush` from `png_write_find_filter` when `flush_dist` is set
  (`png_set_flush`, not exported), so it never runs. The replacement must never call the flush
  callback: no `PNG_WRITE_FLUSH_AFTER_IEND_SUPPORTED`, and no implicit flushes.
* **read_user_transform_fn**: reads `png_row_info.width` and `.rowbytes`, writes the row in place.
* **read_user_chunk_fn**: section 1.7; may return -1 (expects `png_chunk_error("error in user
  chunk")`), 0 or 1. It is invoked for every unknown chunk, not only CgBI, and returns 0 for the
  others.

### 3.3 Direct struct access by ImageIO

| access | ImageIO site | x86_64 off | i386 off | 1.5.12 stock | 1.6.59 |
|---|---|---|---|---|---|
| `png_info->pixel_depth` (byte) | `__CGImagePluginInitICO` 0x58a60 (`movzbl 0x2a(%r15)`), i386 0x5ad13 (`0x1e(%esi)`); assert `"geom.bitsPerPixel == png_info->pixel_depth"` imageIco.c:939 | 0x2a | 0x1e | same | **same** |
| `z_stream.state` | `_read_user_chunk_callback` 0x3e2e7 / 0x3dbeb | 0x38 | 0x1c | zlib public | zlib public |
| `png_unknown_chunk.{name,data,size}` | same callback | 0 / 8 / 0x10 | 0 / 8 / 0xc | public | same |
| `png_text[i].{key,text,text_length,itxt_length}`, stride | `_initImagePng` 0x35649.., `_addTextChunkToProperties` 0x3d4b2 | 8 / 0x10 / 0x18 / 0x20, 0x38 | 4 / 8 / 0xc / 0x10, 0x1c | public (iTXt layout) | same |
| `png_text` written (all 7 fields) | `_writeOnePng` 0x51a2e | as above + `compression` 0, `lang` 0x28, `lang_key` 0x30 | | public | same |
| `png_row_info.{width,rowbytes}` | vImage transforms | 0 / 8 | 0 / 4 | public | same |
| `png_color` palette (3-byte RGB) | `get_PLTE`/`set_PLTE` | | | public | same |

No `png_struct` field is accessed directly (every load of the png/info pointer in the decode
and encode functions goes straight into an argument register), except the opaque `z_stream`
via `png_get_zstream`.

The 1.6.59 `png_info` prefix (width .. pixel_depth) was verified identical on both archs by
compilation (`$SCRATCH/re-png/infooff.c`).

---------------------------------------------------------------------------------------------------

## 4. Compatibility with libpng 1.6.x (checked against 1.6.59)

### 4.1 Export table

Build 1.6 with the symbol prefix `_cg_` (`--with-libpng-prefix=_cg_` / `PNG_PREFIX`), giving
Mach-O names `__cg_png_*`. Every stock export below exists in 1.6.59 with an ABI-identical
prototype. The only differences are `png_structrp`/`png_inforp` const and restrict spellings,
which do not change the ABI.

| export | in 1.6.59? | prototype same? | adapter must provide |
|---|---|---|---|
| `png_get_appleflags` | **no** | - | `png_uint_32 f(png_structp p){return p->apple_flags;}` with a new field in 1.6's `png_struct` |
| `png_set_appleflags` | **no** | - | store; implement the bit semantics of 1.4 (see 4.3) |
| `png_get_flags` | **no** | - | return 1.5.12-encoded flags: map the 1.6 `flags` word to 1.5 bits (0x40, 0x80, 0x100-0x800, 0x2000, 0x4000, 0x20000 and 0x80000 are identical; 1.6 0x8 ZSTREAM_ENDED -> 1.5 0x20; 1.6 0x100000 BENIGN_ERRORS_WARN -> 1.5 0x800000; drop 1.6-only bits) |
| `png_set_flags` | **no** | - | inverse map; honour at least the CRC bits (0xf00), BENIGN_ERRORS_WARN (0x800000) and FILLER_AFTER; ignore bits with no 1.6 equivalent (ZLIB_CUSTOM_*, KEEP_UNKNOWN_*, STRIP_ERROR_NUMBERS, MALLOC_NULL_MEM_OK) |
| `png_get_zstream` | **no** | - | `return &png_ptr->zstream;`. `state` must stay NULL until IDAT inflate starts: true in 1.6 (struct memset, inflate claimed lazily) as long as no compressed chunk precedes CgBI |
| `png_create_read_struct` / `png_create_write_struct` | yes | yes | **must accept `"1.5.12"`**: 1.6 `png_user_version_check` compares through the second dot and returns NULL on mismatch. Ignore the caller's string (pass `PNG_LIBPNG_VER_STRING`) |
| `png_set_longjmp_fn` | yes | yes | none (1.6 returns `&jmp_buf_local` for size == sizeof(jmp_buf); works when re-called from the error handler) |
| `png_set_keep_unknown_chunks`, `png_set_read_user_chunk_fn`, `png_get_user_chunk_ptr` | yes | yes | none |
| `png_set_crc_action` | yes | yes | none (same flag semantics) |
| `png_get_iCCP` / `png_set_iCCP` | yes | yes | see 4.2 (validation) |
| `png_get_cHRM`, `png_get_gAMA`, `png_set_cHRM`, `png_set_gAMA` (double API) | yes | yes | needs `PNG_FLOATING_POINT_SUPPORTED` (default) |
| `png_get_text` / `png_set_text` | yes | yes | needs iTXt support (default) |
| all other 41 stock exports | yes | yes | none |

### 4.2 Default-behaviour differences to neutralise

| area | Apple 1.5.12 | stock 1.6.59 | adapter action |
|---|---|---|---|
| version string | mismatch tolerated on read | create returns NULL | see 4.1 |
| width/height limit | 0x7fffffff | 1,000,000 (`PNG_USER_*_MAX`) | `png_set_user_limits(p, 0x7fffffff, 0x7fffffff)` at create, or build with those values |
| chunk malloc limit | 0 (unlimited) | 8,000,000 ("length exceeds libpng limit"; large XMP/iCCP dropped) | `png_set_chunk_malloc_max(p, 0)` |
| chunk cache limit | 0 (unlimited) | 1000 | `png_set_chunk_cache_max(p, 0)` |
| benign errors on read | fatal (e.g. "Extra compressed data", CRC errors, "Too many IDATs found") | warnings (`BENIGN_READ_ERRORS`), and ImageIO's warning handler is silent | for strict parity `png_set_benign_errors(p, 0)` (and clear `APP_WARNINGS_WARN`); being more lenient is probably acceptable (*judgement call*) |
| iCCP on read | length/truncation checks only | `png_icc_check_length/header/tag_table`: profile colour space must match the PNG colour type, the tag table must be valid, etc. A rejected profile is dropped and ImageIO falls back to sRGB/calibrated | accept or document; ImageIO already tolerates a missing profile |
| iCCP on write | bad profile -> warning, chunk skipped | `png_write_iCCP` **`png_error`s** on <132 bytes, length mismatch, or a non-multiple-of-4 length (v4) -> ImageIO encode fails | validate in the `png_set_iCCP` wrapper (drop bad profiles) |
| flush | never called | only from `png_write_flush`/IEND option | never define `PNG_WRITE_FLUSH_AFTER_IEND_SUPPORTED`; keep `png_set_flush` unused |
| zbuf size | 16 KiB | 8 KiB (`PNG_ZBUF_SIZE`) | cosmetic |
| new known chunks (eXIf, cICP, mDCV, cLLI) | unknown -> user chunk callback (returns 0) | handled internally | harmless to ImageIO |

### 4.3 Implementing `apple_flags` in 1.6

* **0x1 raw deflate (required for CgBI decode).** 1.6 claims the stream per chunk in
  `png_inflate_claim(png_ptr, owner)` using `inflateInit2`/`inflateReset2(window_bits)`. Pass
  `window_bits = -15` when `apple_flags & 1` (at least for `owner == png_IDAT`; Apple applies it to
  every compressed chunk after the flag is set, see 2.1). 1.6 reads IDAT via
  `png_read_IDAT_data`, so the CMF-byte window fix-up and Adler-32 checks must be skipped in raw
  mode. Write: in `png_deflate_claim` for IDAT use `-windowBits`, skip `optimize_cmf`, and raise
  the same `png_error` when windowBits != 15.
* **0x2**: no-op on Intel (matches Apple).
* **0x4**: in `png_read_info`, route `png_iCCP` to `png_handle_unknown(png, info, length,
  PNG_HANDLE_CHUNK_AS_DEFAULT)` instead of the iCCP handler.
* **0x8**: suppress the IDAT "Extra compressed data" / "Too much image data" condition in
  `png_read_IDAT_data` / `png_read_finish_IDAT`.
* ImageIO checks `png_get_zstream(p)->state != NULL` to raise "Too late to change zlib mode." It
  expects NULL when the CgBI chunk (the first chunk) is seen. 1.6 meets this.

### 4.4 CgBI specifics a 1.6 build must also allow

* CgBI comes **before IHDR**. 1.6.59 `png_read_info` routes chunks listed in
  `png_set_keep_unknown_chunks` straight to `png_handle_unknown` without the "missing IHDR"
  check (`png_handle_chunk` is the function that checks). Verified in source.
* CgBI is a critical (upper-case) chunk name. Both versions accept it when the user callback
  returns 1.
* ImageIO's own transforms handle the BGR order and premultiplication of CgBI pixel data.
  libpng must not reorder channels.

---------------------------------------------------------------------------------------------------

## 5. Open points / uncertainties

* The field name `apple_flags` and the bit names are inferred. The only Apple string is
  "IMAGEIO_ZSTREAM optimizations require 15-bit window."
* Bit 0x2's ARM behaviour (zero-copy un-filter into the caller's row) is read from the Intel
  disassembly of a path that is unreachable on Intel. It is irrelevant to an Intel replacement.
* "Rest of the library is stock" rests on: an identical string table, an identical function list
  apart from the Apple helpers, and targeted comparison of `create_*_struct_2`, `png_read_info`,
  `png_read_row`, `png_read_start_row`, `png_inflate`, `png_set_longjmp_fn`, `png_error`,
  `png_benign_error`, `png_set_crc_action`, `png_crc_error`, `png_crc_finish`, `png_write_IHDR`,
  `png_write_IDAT`, `png_zlib_claim` and `png_set_write_fn`. No instruction-level diff of every
  function was done.
