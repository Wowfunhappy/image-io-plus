# libJPEG.dylib ABI specification (OS X 10.9.5, 13F1911)

Target: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libJPEG.dylib`
(fat i386 + x86_64, local symbols kept, imports only libSystem). It is IJG libjpeg 6b
(`JPEG_LIB_VERSION 62`) with every external symbol prefixed `__cg_` (C name `_cg_...`), 105
exports (`libJPEG.x86_64.exports`; the i386 list is identical). Apple made substantial changes
inside the library: SSE2/SSSE3 kernels, a transposed coefficient layout, and four extra colour
spaces.

How to read the citations:

* Addresses are unslid vmaddrs. "lib" means libJPEG.dylib and "IIO" means the ImageIO binary.
* Where both archs are given they are written `x86_64 / i386`.
* Use `otool -arch <a> -tV -p <symbol> libJPEG.dylib` when reading a function. A plain
  `otool -tV` loses sync after the jump tables embedded in `__text`, and in several places the
  output shows the wrong function labels.

Confidence markers: **[verified]** means checked by disassembly and/or by running the shipped
dylib. **[inferred]** means read from code but not exercised. **[uncertain]** means not
established.

---

## 0. Build facts

| item | value | evidence |
|---|---|---|
| struct sizes checked by `jpeg_CreateDecompress` | 0x278 / 0x1d0 | lib 0xdfe `cmpq $0x278` |
| struct sizes checked by `jpeg_CreateCompress` | 0x208 / 0x174 | ImageIO passes these; libTIFF passes 0x278/0x208 (x86_64) |
| version checked | 62 (`JERR_BAD_LIB_VERSION`=12 otherwise) | lib 0xde0 |
| public struct layout | **identical to stock 6b** on both archs (every field of decompress, compress, error_mgr, source/destination mgr, marker_struct, component_info, JQUANT_TBL, JHUFF_TBL, progress_mgr, memory_mgr) | stock offsets dumped with clang from `jpeg-6b/jpeglib.h` for both archs and checked against every ImageIO access (§3). Sizes match exactly, so Apple added no trailing fields. |
| `MULTIPLIER` | `short` (16-bit dct tables) | scalar IDCTs use `movswl` on `compptr->dct_table` (lib 0x1a60c) |
| `DCTELEM` | `short` | `__cg_jpeg_fdct_islow` reads `movswl 0x2(%rdx)` (lib 0x198b1). Stock 6b uses `int`. |
| memory manager | jmemnobs (malloc/free). `max_memory_to_use = jpeg_mem_init() = 0`, `max_alloc_chunk = 1000000000`. No `JPEGMEM` getenv (built `NO_GETENV`). `jpeg_open_backing_store` → `ERREXIT(JERR_NO_BACKING_STORE)`. `jpeg_mem_available` returns `max_bytes_needed`. | lib 0xed2–0xffa, 0x1b739, 0x1b742 |
| CPU dispatch | sysctl `hw.optional.supplementalsse3` (cached in `_HasSSSE3.hasSSSE3`, lib 0x1f118) and `hw.optional.sse2` (`_Apple_IsOptionalFeatureAvailable`, lib 0xe320). The decoder's IDCT, upsamplers and most colour converters use SSE2 **unconditionally**. | |
| default error handlers | stock: `error_exit` = output_message + `jpeg_destroy` + `exit(1)` (lib 0x19208); `output_message` = `fprintf(stderr,"%s\n")`; `emit_message` stock (0x29f4) | |
| arithmetic coding | not supported (stock 6b) | |

---

## 1. Apple-specific exports and Apple changes to stock-named exports

### 1.1 `__cg_switch_color_deconverter` **[verified]**

```c
typedef void (*jpeg_color_convert_fn)(j_decompress_ptr cinfo, JSAMPIMAGE input_buf,
                                      JDIMENSION input_row, JSAMPARRAY output_buf,
                                      int num_rows);
jpeg_color_convert_fn _cg_switch_color_deconverter(j_decompress_ptr cinfo,
                                                   jpeg_color_convert_fn fn);
```

lib 0x16f2a / 0x17619:

```c
old = cinfo->cconvert->color_convert;           /* cinfo+0x268 / +0x1c8, then +0x8 / +0x4 */
cinfo->cconvert->color_convert = fn ? fn : apple_null_convert;  /* 0x16f4b / 0x17640: empty, returns */
return old;
```

* `cconvert` is at `jpeg_decompress_struct` offset 0x268 / 0x1c8, the stock 6b slot.
  `color_convert` is the second member of the stock `struct jpeg_color_deconverter` (offset
  0x8 / 0x4).
* There is no NULL check on `cinfo->cconvert`. It is NULL when `raw_data_out` is set, or when
  the merged upsampler is in use (`!do_fancy_upsampling`, YCbCr 2h1v/2h2v to RGB). ImageIO never
  calls it in either state.
* While the no-op is installed, `jpeg_read_scanlines` still runs entropy decoding, IDCT and
  upsampling and advances `output_scanline`, but it writes nothing to the caller's rows.

**ImageIO use.** This is the row-skipping mechanism.

* `_copyImageBlockSetJPEG` (IIO 0x32118 / 0x31a67), at IIO 0x3264f: `old = switch(cinfo, NULL)`,
  then `read_scanlines(cinfo, &tmp, 1)` × (`firstRow * subsample`) into a scratch buffer, then
  `switch(cinfo, old)` at 0x3269c.
* `_copyImageBlockSetJPEGTiles` does the same at IIO 0x4fe44 / 0x4fead.
* The returned pointer is only stored and passed back. ImageIO does not call it.

### 1.2 `__cg_vec_jpeg_idct_islow` **[verified by running it]**

```c
void _cg_vec_jpeg_idct_islow(j_decompress_ptr cinfo, jpeg_component_info *compptr,
                             JCOEFPTR coef_block, JSAMPARRAY output_buf, JDIMENSION output_col);
```

The prototype is the stock `inverse_DCT_method_ptr`. The body (lib 0x6d82 / 0x6c70) is a
hand-written **SSE2** 16-bit fixed-point 8×8 IDCT. It uses
`movdqa/pmullw/pmulhw/paddsw/psubsw/packsswb` and the constant tables
`__cg_vec_jpeg_idct_islow.{cos1,sin1,cos2,sin2,cos4,sin5,cos5,postbias}` (lib 0x22ee0..). The
`vec_` name is probably inherited from Apple's AltiVec port **[inferred]**.

Its inputs differ from stock:

* `cinfo` is **not used**. `sample_range_limit` is not consulted; output is clamped by signed
  saturation followed by `xor 0x80`.
* `coef_block` is in Apple's **transposed (column-major) coefficient order** (§2.1).
* `compptr->dct_table` (offset 0x58 / 0x50) must point to **128 `int16`, 16-byte aligned**:
  * `[0..63]` = dequantisation multipliers in transposed order (the copy of `quantval`);
  * `[64..127]` = the same values `<< 4`. The SIMD code reads only this second half
    (`pmullw 0x80..0xf0(%rsi)`).

  The table is built by `start_pass` in jddctmgr (lib 0x5441). Its `JDCT_ISLOW` case
  (0x558f, 0x5623–0x5653) copies `quantval` and then writes `q<<4` at `+0x80`.

**Selection.** It is chosen by jddctmgr `start_pass`. For every component with
`DCT_scaled_size == 8` and `dct_method == JDCT_ISLOW` (0), the method pointer is
`__cg_vec_jpeg_idct_islow` (lib 0x5598). There is no CPU check on either arch.

| `dct_method` / scaled size | function selected |
|---|---|
| `JDCT_IFAST` | `__cg_jpeg_idct_ifast` |
| `JDCT_FLOAT` | `__cg_jpeg_idct_float` |
| sizes 4 / 2 / 1 | `__cg_jpeg_idct_4x4` / `_2x2` / `_1x1` |

`__cg_jpeg_idct_islow` (scalar, lib 0x1a57a) is exported but never selected.

**Output accuracy.** I ran the shipped dylib against stock 6b `jpeg_idct_islow` on 200,000 blocks
produced by a real forward DCT and quantisation, giving the Apple functions transposed inputs.

* `__cg_jpeg_idct_islow` is **bit-exact** with stock.
* `__cg_vec_jpeg_idct_islow` differs by **at most ±1** on about 3.3 % of samples (88 % of blocks
  contain at least one ±1).
* With pathological or corrupt coefficients, the vec version saturates where stock wraps through
  the `range_limit` mask, so differences up to 255 occur.

End to end, decoding `testorig.jpg` to RGB through the shipped dylib differs from stock 6b by at
most 3 levels on about 4.6 % of samples. Scaled and gray decodes differ by at most 1–2.

Harness: `$S/re-jpeg/test/idct3.c` and `dec.c`, where `$S` is the scratchpad.

**ImageIO** does not call this function directly. It reaches it whenever it decodes with the
default `dct_method`, which is every unscaled decode.

### 1.3 Extended `J_COLOR_SPACE` (Apple values 6–9) **[verified]**

Apple extended the enum after `JCS_YCCK = 5`. The names are mine; Apple's are unknown.

| value | byte layout per pixel (out: X=0xFF) | turbo equivalent (decompress, to keep X=0xFF) | turbo equivalent (compress) |
|---|---|---|---|
| 6 | X R G B  ("XRGB") | `JCS_EXT_ARGB` (15) | `JCS_EXT_XRGB` (11) |
| 7 | B G R X  ("BGRX") | `JCS_EXT_BGRA` (13) | `JCS_EXT_BGRX` (9) |
| 8 | R G B X  ("RGBX") | `JCS_EXT_RGBA` (12) | `JCS_EXT_RGBX` (7) |
| 9 | X B G R  ("XBGR") | `JCS_EXT_ABGR` (14) | `JCS_EXT_XBGR` (10) |

Evidence:

* **Decode side.** `jinit_color_deconverter` (lib 0x3ad4) switches on `out_color_space` with
  the jump table at 0x3e28:

  | `out_color_space` | converters installed |
  |---|---|
  | 6 | `rgb_xrgb` / `gray_xrgb` / `vec_ycc_xrgb` |
  | 7 | `*_bgrx` |
  | 8 | `*_rgbx` |
  | 9 | `*_xbgr` |

  `out_color_components` is 4 for all four. The pad byte is written as 0xFF
  (`movb $-0x1` in `rgb_xrgb_convert`, lib 0x1625d).
* `jpeg_color_space` 4..9 requires `num_components == 4` (lib 0x3b02).
* Running the dylib with values 6–9 produced FF,R,G,B / B,G,R,FF / R,G,B,FF / FF,B,G,R.
  Value 10 raises `JERR_CONVERSION_NOTIMPL`.
* **Encode side.**
  * `jinit_color_converter` (lib 0xa285) has `xrgb/bgrx/rgbx/xbgr_ycc_convert` plus `_sse2`
    variants.
  * `jpeg_default_colorspace` (lib 0x11386, table 0x113e4) maps in_color_space 6–9 to
    `JCS_YCbCr`.
  * `jpeg_set_colorspace` still accepts only 0–5.

**ImageIO depends on these values.**

* `out_color_space` is set to **7** for RGB or YCbCr sources (`_initImageJPEG`, IIO 0x2ffbd).
* Before restarting, it becomes **8** when the destination wants RGBX. The rule
  `cs==7 && info->bitmapInfoFlag != 1 → 8` is at `_copyImageBlockSetJPEG` IIO 0x325f2 and
  `_copyImageBlockSetJPEGTiles` 0x4fd37 (the tiles path also maps 2→7/8).
* The other values ImageIO uses are 1 for gray, 4 for CMYK/YCCK and 3 for the IOSurface raw path.
* `_writeOne` (IIO 0x4dc33) sets `in_color_space` as follows:

  | source alpha info | byte order | `in_color_space` |
  |---|---|---|
  | `kCGImageAlphaNoneSkipFirst` | big | 6 |
  | `kCGImageAlphaNoneSkipFirst` | 32Little | 7 |
  | `kCGImageAlphaNoneSkipLast` | big | 8 |
  | `kCGImageAlphaNoneSkipLast` | 32Little | 9 |
  | otherwise | | 2, 1 or 4 |

  `input_components` is 4 for 6–9 (IIO 0x4ddf4–0x4de42).

### 1.4 `__cg_jpeg_natural_order` has a different type **[verified]**

Stock 6b has `const int jpeg_natural_order[DCTSIZE2+16]` (320 bytes). Apple's is
**`const unsigned char[80]`**: lib 0x230a0 / 0x239c0, bytes `00 01 08 10 09 02 03 0a …`, 16
trailing 63s. The next symbol, the private `jpeg_decode_order`, follows 80 bytes later.

It is used only by the encoder: `encode_mcu_huff`, `encode_mcu_gather`, the `encode_mcu_AC_*`
functions and `emit_dqt`. Neither ImageIO nor libTIFF imports it.

### 1.5 `__cg_jpeg_std_message_table`: an extra message **[verified]**

The table (lib 0x250c0 / 0x25090, `const char *[]`, NULL terminated) has **125 entries**.
Entries 0..123 are the stock 6b strings in stock order. Apple added:

```
124  "Malformed Image: %s"
```

`jpeg_std_error` sets `last_jpeg_message = 124`, where stock sets 123 (lib 0xda1 / 0xf9e).
Nothing in libJPEG, libTIFF or ImageIO raises code 124 (searched for `$0x7c` stores into
`msg_code`). Message codes 0..123 are numbered as in stock, and ImageIO relies on code
117 = `JWRN_HIT_MARKER` (§3.4).

---

## 2. Behavioural changes from stock 6b

### 2.1 Transposed coefficient and quantisation-table storage (decoder) **[verified]**

Apple's decoder de-zigzags with a private table `jpeg_decode_order` (lib 0x230f0 / 0x23a10:
`00 08 01 02 09 10 18 11 …`). This is the transpose of the natural order. Consequences:

1. **`JBLOCK` coefficients are stored column-major** (coefficient (u,v) at `[v*8+u]`) by
   `decode_mcu_optimized`, `decode_mcu_AC_first/refine` and `decompress_smooth_data`. All of
   Apple's IDCTs expect this layout (§1.2). The arrays returned by
   `__cg_jpeg_read_coefficients` are therefore transposed relative to every other libjpeg.
   * **[inferred]** The encoder uses natural order, so a jpegtran-style
     `read_coefficients` → `write_coefficients` round trip produces a mirrored (transposed)
     image.
2. **`JQUANT_TBL.quantval[]` is stored transposed** for tables read from DQT. `get_dqt` is
   inlined in `read_markers`: `quantval[decode_order[i]] = v` at lib 0x23b5–0x23c8. Encoder
   tables from `jpeg_set_quality` and `jpeg_add_quant_table` stay in natural order.
3. **ImageIO depends on (2).** With `kCGImageSourceAddJPEGQualityInformation`,
   `_initImageJPEG` (IIO 0x2fca1–0x2fd2b) copies `cinfo->quant_tbl_ptrs[n]->quantval`
   **with a transpose** (`out[j*8+k] = tbl[k*8+j]`) into `kCGImagePropertyJPEGQuantization`.
   This yields natural order only because Apple stores the table transposed. A natural-order
   library (stock or turbo) would publish transposed tables.

### 2.2 ICC_PROFILE APP2 filtering in `read_markers` **[verified by reading code; not exercised]**

`read_markers` (lib 0x1a29, APP2 path 0x1e24–0x1e9c, 0x2490–0x24ca) peeks into the source buffer
before dispatching an APP2 marker. The check runs only when at least 17 bytes are buffered and
the payload starts with `"ICC_PROFILE"`. It reads `seq = data[12]` and `count = data[13]`.

* The chunk is **bad** if `seq > count`, or if an earlier chunk was seen and
  `seq <= previous_seq`.
* On a bad chunk, Apple sets `marker->process_APPn[2] = skip_variable` (marker-reader +0x40 /
  +0x20) and raises a local "tripped" flag.

Effects:

* That APP2, and **every later APP2 in the same call**, is skipped instead of saved. This
  includes MPF, FPXR and other ICC chunks.
* The handler stays `skip_variable` for the life of the decompress object, until
  `jpeg_save_markers(cinfo, 0xE2, …)` is called again. Later `read_markers` calls therefore
  skip APP2 as well.
* The previous-seq state (`-0x184/-0x188(%rbp)`, initialised to -1) is reset on each
  `read_markers` call.

ImageIO assembles ICC by plain concatenation of all saved APP2 "ICC_PROFILE" markers in list
order (IIO 0x304d0–0x305be, `readICCData`). It relies on this filter to drop
duplicate or out-of-order chunks.

### 2.3 Error handling and limits

* The set of `msg_code` constants raised by each function is the same as stock 6b, apart from
  inlining moves. No new error or warning codes are raised (§1.5).
* Huffman "data exhausted" handling is stock. `jpeg_fill_bit_buffer` (lib 0x16f51) and the
  inlined copies in `decode_mcu_optimized` (lib 0x5c1b) issue `WARNMS(JWRN_HIT_MARKER)` once,
  then set `cinfo->entropy->insufficient_data = TRUE`. The field is at entropy+0x10 / +0x8, as
  in stock `struct jpeg_entropy_decoder`. ImageIO reads this flag (§3.3).
* `jpeg_stdio_src` and `jpeg_stdio_dest` are stock: 4096-byte buffer, fake EOI plus
  `JWRN_JPEG_EOF` (lib 0x14c01).
* jdmaster `use_merged_upsample` is stock: RGB only, requires `!do_fancy_upsampling`
  (lib 0x3a4f).
* `jpeg_calc_output_dimensions` supports scales 1/1, 1/2, 1/4 and 1/8, and sets
  `out_color_components = 4` for spaces 6–9.
* **[uncertain]** I did not diff marker-segment bounds checks in `get_sos`, `get_sof` and
  `get_dht` instruction by instruction, nor `decode_mcu_optimized`'s handling of corrupt data.
  Error-code sets match stock. I did not try to find out whether Apple applied later IJG or
  turbo fixes such as the duplicate-component check in `get_sos`.

### 2.4 SIMD and other replacements (internal, not ABI-visible)

* **Decoder.**
  * Colour converters `vec_ycc_{rgb,xrgb,bgrx,rgbx,xbgr}_convert`, plus
    `ssse3_ycc_rgb_convert` for `JCS_RGB` when SSSE3 is present.
  * Static `Cr_r_tab`/`Cb_b_tab`/`Cr_g_tab`/`Cb_g_tab` replace `build_ycc_rgb_table`. The
    private `my_color_deconverter` is still 0x30 bytes on x86_64.
  * `xmm_h2v1_fancy_upsample` and `xmm_h2v2_fancy_upsample`.
  * `decode_mcu_optimized` replaces `decode_mcu`.
* **Encoder.**
  * FDCT: `jpeg_fdct_vec` with SSSE3, else `jpeg_fdct_sse2`, else `__cg_jpeg_fdct_islow`
    (jinit_forward_dct, lib 0xd800–0xd852).
  * Quantisation by reciprocal multiply (`calc_reciprocal_divisors`).
  * SSE2/SSSE3 RGB→YCC converters and `h2v2_downsample_sse2`.
  * The `jpeg_set_linear_quality` standard tables are stock (lib 0x216d0).

---

## 3. How ImageIO uses libJPEG

### 3.1 Imports (22, both archs)

`jdiv_round_up`, `jpeg_CreateCompress`, `jpeg_CreateDecompress`, `jpeg_destroy_compress`,
`jpeg_destroy_decompress`, `jpeg_finish_compress`, `jpeg_read_header`, `jpeg_read_raw_data`,
`jpeg_read_scanlines`, `jpeg_resync_to_restart` (stored as `src->resync_to_restart`, never
called directly), `jpeg_save_markers`, `jpeg_set_defaults`, `jpeg_set_linear_quality`,
`jpeg_simple_progression`, `jpeg_start_compress`, `jpeg_start_decompress`, `jpeg_std_error`,
`jpeg_write_m_byte`, `jpeg_write_m_header`, `jpeg_write_marker`, `jpeg_write_scanlines`,
`switch_color_deconverter`.

ImageIO never calls `jpeg_finish_decompress` or `jpeg_abort`. It abandons decodes mid-image with
`jpeg_destroy_decompress`, and often destroys and then re-creates the same object
(`_copyImageBlockSetJPEG` IIO 0x325e6, `_copyIOSurfaceCallback` 0x4f43c).

**libTIFF** (the other in-box client) imports 20: `CreateCompress`/`CreateDecompress` (0x208 /
0x278 sizes, IIO-independent), `abort`, `destroy`, `finish_compress`, `finish_decompress`,
`read_header`, `read_raw_data`, `read_scanlines`, `resync_to_restart`, `set_colorspace`,
`set_defaults`, `set_quality`, `start_compress`, `start_decompress`, `std_error`,
`suppress_tables`, `write_raw_data`, `write_scanlines`, `write_tables` (tif_jpeg and tif_ojpeg).
libTIFF's own JPEG codec is covered in libTIFF.md.

### 3.2 ImageIO functions

| function | x86_64 / i386 | libJPEG work |
|---|---|---|
| `_initImageJPEG` | 0x2ef48 / 0x2e43d | `calloc(0x2468)` info block (see §3.5). Sequence: `setjmp`, `std_error` + overrides, `CreateDecompress(62, 0x278/0x1d0)`, install source manager, `save_markers` for APP2, APP1 (twice), APP13 and COM with limit 0xffff (skipped for `'MPO '`/`'PIMG'` callers that pass their own metadata), `read_header(TRUE)`, which must return 1. It reads the header fields, chooses `out_color_space`, `scale_denom` and `dct_method`, and parses markers. A Y-only preview path sets `raw_data_out=1`, calls `start_decompress` and `read_raw_data` (IIO 0x30cb2, 0x30db5), then `destroy`. |
| `_startDecompressing(info, out_cs)` | 0x33247 / 0x32929 | `CreateDecompress`; restores `client_data` and `src`; `read_header(TRUE)`. If `info->scale` is set: `dct_method=JDCT_IFAST(1)`, `scale_denom=scale`. Sets `out_color_space=out_cs`. Calls `start_decompress` only if **`global_state >= 202` (DSTATE_READY)**. |
| `_copyImageBlockSetJPEG` | 0x32118 / 0x31a67 | `setjmp`, `destroy`, `_startDecompressing`. Requires **`global_state == 205` (DSTATE_SCANNING)**. Skips rows with `switch_color_deconverter(NULL)`, then loops `read_scanlines(…,1)`. A return of 0 means "stop". After a short read it checks `cinfo->entropy->insufficient_data` (§3.3); if set and the session is not final it marks the image incomplete (`CGImagePlusSetStatus(-6)`). Uses `jdiv_round_up` for scaled sizes. |
| `_copyImageBlockSetJPEGTiles` | 0x4f8ef / 0x51789 | as above, per tile. Also reads `output_width`. |
| `_copyIOSurfaceCallback` | 0x4ef61 / 0x50c54 | `destroy`, `CreateDecompress`, `sigsetjmp`, `read_header`. Sets `raw_data_out=1`, the optional scale/IFAST, and `out_color_space=JCS_YCbCr(3)`. `start_decompress` if state ≥ 202. Loops `read_raw_data(…, max_v_samp_factor*8)` into Y and CbCr IOSurface planes until `output_scanline >= output_height`. |
| `_writeOne` | 0x4dc33 / 0x4f87f | compress (see §3.6) |
| `_errorExit` | 0x4eb9b / 0x50887 | `(*err->output_message)(cinfo); longjmp((char*)err + sizeof(jpeg_error_mgr) /*0xa8/0x84*/, 1)`. The `jmp_buf` immediately follows ImageIO's `jpeg_error_mgr`. |
| `_outputMessage` | 0x4ebbb / 0x508af | if `msg_code == 117 (JWRN_HIT_MARKER)`, logs only once per process (static `didWarn_JWRN_HIT_MARKER`). Otherwise `(*err->format_message)(cinfo, buf[200])` → `LogError("JPEG","%s\n")`. `emit_message` is left stock. |
| `_readJFIFData`, `_readExifData`, `_readAPP13`, `_readXMPData`, `_readRenderingInfo` | 0x313f2 / 0x30bff, 0x3163a / 0x30e4b, 0x31831 / 0x31080, 0x3190c / 0x31171, 0x4eeeb / 0x50bd0 | walk `marker_list` and read the JFIF fields (§3.3) |
| `_releaseInfoJPEG` | 0x3339b / 0x32a74 | `jpeg_destroy_decompress`, `CFRelease` session |

Choice of `out_color_space`, from `jpeg_color_space` (IIO 0x2ff8b):

| `jpeg_color_space` | `out_color_space` |
|---|---|
| 1 | 1 |
| 4, 5 | 4 |
| 2, 3 | 7 (later 7 or 8) |
| anything else | "Unsupported jpeg colorspace", decode fails |

Choice of scale: `scale_denom` ∈ {2, 4, 8} from `kCGImageSourceSubsampleFactor` or thumbnail
size (IIO 0x300be–0x301ff). When the scale is above 1, `dct_method = JDCT_IFAST`.

### 3.3 Decompress-side field accesses (all match stock 6b on both archs)

`cinfo` is at info+0xe8 / info+0x74. "R" means read, "W" means written by ImageIO.

| field | x86_64 | i386 | R/W | where (x86_64) |
|---|---|---|---|---|
| `err` | 0x000 | 0x000 | W | 0x2fa25 |
| `client_data` | 0x018 | 0x00c | W (after every Create) | 0x2fa6d, 0x3327c |
| `global_state` (**private semantics**: 202 READY, 205 SCANNING) | 0x024 | 0x014 | R | 0x332bf, 0x3261b, 0x4fd65, 0x4f54e |
| `src` | 0x028 | 0x018 | W | 0x2fb09, 0x3328a, 0x4f45a |
| `image_width`, `image_height` | 0x030, 0x034 | 0x01c, 0x020 | R | 0x2fff4, 0x2fffb, 0x327c1 |
| `num_components` | 0x038 | 0x024 | R | 0x2fc90 |
| `jpeg_color_space` | 0x03c | 0x028 | R | 0x2ff8b, 0x3044e, 0x30756 |
| `out_color_space` | 0x040 | 0x02c | W (values 1, 3, 4, **7, 8**) | 0x2ffdf, 0x332b8, 0x4f543 |
| `scale_denom` | 0x048 | 0x034 | W | 0x30216, 0x332b2 |
| `raw_data_out` | 0x05c | 0x044 | W =1 | 0x30882, 0x4f51b |
| `dct_method` | 0x060 | 0x048 | W =1 | 0x3020b, 0x332a8 |
| `output_width` | 0x088 | 0x070 | R | 0x4fd79 |
| `output_height` | 0x08c | 0x074 | R | 0x30ce6, 0x328a2 |
| `output_scanline` | 0x0a8 | 0x08c | R | 0x30ce0, 0x4f6a9 |
| `quant_tbl_ptrs[0..3]` → `JQUANT_TBL.quantval[64]` (u16 at +0) | 0x0c8 | 0x0a4 | R (read transposed, §2.1) | 0x2fcce |
| `comp_info` → `[i].h_samp_factor` +0x8, `v_samp_factor` +0xc, `quant_tbl_no` +0x10, `downsampled_width` +0x28, `downsampled_height` +0x2c; stride 0x60 / 0x54 | 0x130 | 0x0d8 | R | 0x2fca8, 0x30760, 0x30be4 |
| `progressive_mode` | 0x138 | 0x0dc | R | 0x3045f |
| `saw_JFIF_marker`, `JFIF_major_version`, `JFIF_minor_version`, `density_unit`, `X_density`, `Y_density` | 0x174, 0x178, 0x179, 0x17a, 0x17c, 0x17e | 0x118, 0x11c, 0x11d, 0x11e, 0x120, 0x122 | R | `_readJFIFData`, `_readExifData` |
| `saw_Adobe_marker`, `Adobe_transform` (u8) | 0x180, 0x184 | 0x124, 0x128 | R | 0x303ff, 0x30413 |
| `marker_list` → `jpeg_marker_struct {next 0, marker u8 +8/+4, data_length +0x10/+0xc, data +0x18/+0x10}` | 0x190 | 0x130 | R | 0x304d0, readers |
| `max_h_samp_factor`, `max_v_samp_factor` | 0x198, 0x19c | 0x134, 0x138 | R | 0x307e3, 0x4f64c |
| **`entropy` → `insufficient_data` (private `struct jpeg_entropy_decoder`, +0x10 / +0x8)** | 0x250 | 0x1bc | R | **0x32977**, i386 0x3220f |
| `cconvert` → `color_convert` (+0x8 / +0x4), through `switch_color_deconverter` only | 0x268 | 0x1c8 | R/W in lib | |

ImageIO touches no other private sub-struct (master, main, coef, post, inputctl, marker, idct,
upsample, cquantize). On both archs, every displacement from the info base inside the cinfo
range was mapped to a field name.

### 3.4 Callbacks ImageIO installs

**Error manager.** ImageIO calls `jpeg_std_error(&info->err)`, then replaces `error_exit` with
`_errorExit` (longjmp) and `output_message` with `_outputMessage` (log). `trace_level` stays 0,
so warnings reach `output_message` only for the first warning (`num_warnings == 0`). This is the
stock `emit_message` rule.

**Source manager** (`src` = info+0x360 / +0x244). The layout is the public `jpeg_source_mgr`
(0x38 / 0x1c) followed by private fields:

| private field | offset (x86_64 / i386) |
|---|---|
| `CGImageReadSessionRef session` | +0x38 / +0x1c |
| `bool` flag | +0x40 / +0x20 |
| start offset | +0x48 / +0x24 |
| pending skip | +0x50 / +0x28 |
| `uint8_t buf[4000+2]` | +0x58 / +0x2c |

The callbacks:

* `init_source` (IIO 0x3120f / 0x309f9): seeks the session to its start offset and clears the
  pending skip and `bytes_in_buffer`.
* `fill_input_buffer` (IIO 0x31246 / 0x30a39) **is a suspending source**:
  1. It first consumes any pending skip with `SkipBytes` (up to 4000 at a time). It returns
     FALSE if that skip makes no progress.
  2. It reads up to 4000 bytes.
  3. If the read is at file start and the bytes are `{00|02|EE} D8 FF DB`, it patches byte 0 to
     0xFF (repairs a broken SOI).
  4. A short read is handled in one of two ways:
     * if the session is final or the flag is set, it appends `FF D9` (fake EOI) and returns
       TRUE;
     * otherwise it moves the old unconsumed bytes plus the new bytes to the buffer start and
       returns **FALSE** (suspension). `jpeg_read_header`, `start_decompress` and
       `read_scanlines` must therefore support suspension.
  5. Missing session or source: `ERREXIT(JERR_INPUT_EMPTY=42)`.
* `skip_input_data` (IIO 0x3d23a / 0x3ca15): skips within the buffer. Any remainder is deferred
  to the pending-skip counter and consumed by the next `fill_input_buffer`.
* `resync_to_restart` is `__cg_jpeg_resync_to_restart`.
* `term_source` is a no-op.

**Destination manager** (in `_writeOne`'s stack frame). The layout is the public
`jpeg_destination_mgr` (0x28 / 0x14), then `CGImageWriteSessionRef` at +0x28 / +0x14, then a
4096-byte buffer at +0x30 / +0x18.

* `init_destination`: no-op.
* `empty_output_buffer` (IIO 0x4ec36 / 0x50930): writes the full 4096 bytes with
  `CGImageWriteSessionPutBytes`, then resets the buffer. Returns FALSE if `PutBytes` returns 0,
  which libjpeg then treats as a suspension error.
* `term_destination`: flushes `4096 - free_in_buffer` bytes.

### 3.5 ImageIO's private info block (for reference, x86_64 / i386)

| item | offset |
|---|---|
| decompress struct | 0xe8 / 0x74 |
| source mgr | 0x360 / 0x244 |
| `jpeg_error_mgr` | 0x2300 / 0x21b4 |
| `jmp_buf` | 0x23a8 / 0x2238 (= err + sizeof err) |
| `scale_denom` | 0x244c / 0x2288 |
| chosen out_color_space | 0x2450 / 0x228c |
| `client_data` value | 0x2458 / 0x2294 |

### 3.6 Compress side (`_writeOne`; all offsets match stock)

`cinfo` is on the stack (-0x2e8(%rbp) / -0x228(%ebp)). Sequence: `std_error` + overrides,
`CreateCompress(62, 0x208/0x174)`.

Fields written:

| field | x86_64 | i386 |
|---|---|---|
| `dest` | 0x28 | 0x18 |
| `image_width`, `image_height` | 0x30, 0x34 | 0x1c, 0x20 |
| `input_components` | 0x38 | 0x24 |
| `in_color_space` (1, 2, 4, **6–9**) | 0x3c | 0x28 |

Then `jpeg_set_defaults`. After that:

* **Quantisation.**
  * If quality < 1.0, ImageIO **writes `quant_tbl_ptrs[0]` and `[1]`'s `quantval[64]`
    directly**, in natural order, from its own std tables scaled by quality, and sets
    `sent_table = FALSE` (+0x80). `quant_tbl_ptrs` is at 0x60 and 0x68 (0x44 and 0x48 on
    i386).
  * If quality is 1.0, ImageIO sets all sampling factors to 1 and calls
    `jpeg_set_linear_quality(cinfo, 0, TRUE)`, which gives all-ones tables.
* **Sampling.** `comp_info[0].h_samp_factor` / `v_samp_factor` (+0x8 / +0xc) come from
  `kCGImagePropertyJPEGChromaSubsamplingX/Y` when `num_components == 3`. `num_components` is
  at 0x4c / 0x38 and `comp_info` at 0x58 / 0x40.
* **Optional progression.** `jpeg_simple_progression`.
* **JFIF density.** `density_unit = 1`, `X_density`, `Y_density`
  (0x126/0x128/0x12a; 0xd2/0xd4/0xd6 on i386).

Then:

1. `start_compress(TRUE)`.
2. Markers:
   * `write_marker(0xED, APP13)`;
   * ICC through `write_m_header(0xE2, len+14)` plus `write_m_byte` loops;
   * `write_marker(0xE1, Exif)`;
   * XMP through `write_m_header(0xE1, len+29)` plus `write_m_byte`.
3. A `write_scanlines(…,1)` loop driven by `next_scanline` (0x130 / 0xdc).
4. `finish_compress`, then `destroy_compress`.

`write_m_header` lengths above 65533 raise the stock `JERR_BAD_LENGTH`.

---

## 4. Compatibility with libjpeg-turbo 3.2.x built for `JPEG_LIB_VERSION 62`

Method: I compiled the same `offsetof` dumper against turbo 3.2.1 `jpeglib.h` and `jpegint.h`
with a generated `jconfig.h` (`JPEG_LIB_VERSION 62`, `WITH_SIMD`), for both archs.

* **All public structs are byte-identical to 6b and Apple**: decompress 0x278/0x1d0,
  compress 0x208/0x174, error_mgr 0xa8/0x84, source and destination managers, marker struct,
  component_info, JQUANT_TBL. `cconvert` (0x268/0x1c8) and `entropy` (0x250/0x1bc) are at the
  same offsets.
* `DSTATE_*` values are identical.
* Message codes 0–123 are identical. Turbo-62 appends 124 `JERR_BAD_CROP_SPEC`,
  125 `JWRN_BOGUS_ICC`, 126 `JERR_BAD_DROP_SAMPLING` and 127 `JERR_BAD_RESTART`.

Private structs differ:

* `jpeg_entropy_decoder.insufficient_data` is at **+0x20 / +0x10** in turbo, against
  +0x10 / +0x8 in Apple. Turbo inserts `decode_mcus` and `process_restart` before it.
* `jpeg_color_deconverter.color_convert` stays at +0x8 / +0x4. Turbo adds
  `color_convert_12/16/simd` after it, and turbo's `sep_upsample` (jdsample.c:115) calls through
  `cconvert->color_convert`, so switching works.

### 4.1 Things ImageIO depends on that turbo does not provide as-is

| # | dependency | turbo behaviour | adapter must |
|---|---|---|---|
| A | `out_color_space` 7 and 8 (decode), `in_color_space` 6–9 (encode), written **directly into the struct** | 6–9 mean `JCS_EXT_RGB`, `RGBX`, `BGR`, `BGRX` | translate Apple 6/7/8/9 into turbo values on entry to `__cg_jpeg_calc_output_dimensions`, `__cg_jpeg_start_decompress`, `__cg_jpeg_set_defaults`, `__cg_jpeg_default_colorspace`, `__cg_jpeg_set_colorspace` (in_color_space only) and `__cg_jpeg_start_compress`. Use the alpha variants for decode (15/13/12/14), because turbo leaves the X byte undefined for `*X` spaces; Apple writes 0xFF. Encode uses 11/9/7/10. ImageIO does not read the field back after `start_decompress` or `start_compress`. |
| B | `cinfo->entropy->insufficient_data` at +0x10 / +0x8 | +0x20 / +0x10; ImageIO would read `decode_mcus`, which is uninitialised for lossy decoding | **patch turbo `jpegint.h`** so that `insufficient_data` is the third member of `struct jpeg_entropy_decoder` (private to turbo, so the reorder is safe) |
| C | `__cg_switch_color_deconverter` | absent | implement as in §1.1 against turbo's `cinfo->cconvert->color_convert`. Add a NULL `cconvert` guard. `jpeg_skip_scanlines` would be an alternative, but ImageIO calls switch plus read_scanlines itself. |
| D | quantval stored transposed (ImageIO un-transposes for `kCGImagePropertyJPEGQuantization`) | natural order | either accept transposed quantisation properties (only with `kCGImageSourceAddJPEGQualityInformation`), or in the `__cg_jpeg_read_header` wrapper hand ImageIO transposed **copies**. A copy must not replace the table turbo decodes with. **[decision for the implementer]** |
| E | ICC APP2 sequence filtering (§2.2) | turbo saves every APP2 | after `__cg_jpeg_read_header`, remove from `marker_list` every APP2 marker from the first bad ICC chunk onward (bad: `seq > count` or `seq <= previous seq`). ImageIO only reads the list. |
| F | `global_state` 202/205 meaning | identical | nothing |
| G | suspending `fill_input_buffer` | supported | nothing. **[inferred]** ImageIO also does not use `jpeg_skip_scanlines` or `jpeg_crop_scanline`, which turbo cannot suspend in. |
| H | IDCT accuracy | turbo islow is bit-exact with stock 6b, so pixels shift by ±1 from Apple's `vec` output | nothing (cosmetic) |
| I | `JWRN_HIT_MARKER` == 117, `format_message` | identical | nothing |

### 4.2 Export table: all 105 symbols

Legend:

* **same**: public turbo API with the same prototype; alias `__cg_X → X` (after any wrapper
  needed for 4.1).
* **int-same**: turbo has the internal symbol with the same prototype and semantics. It can be
  aliased, though its private data structures follow turbo's layout.
* **diff**: the prototype or data convention differs; the adapter must supply its own.
* **absent**: not in turbo.

| export (minus `__cg_`) | status | notes and what the adapter provides |
|---|---|---|
| `jpeg_std_error` | same | turbo's table and `last_jpeg_message` = 127. Fine for ImageIO. |
| `jpeg_CreateCompress`, `jpeg_CreateDecompress` | same | sizes match (0x208/0x278, 0x174/0x1d0) |
| `jpeg_destroy`, `jpeg_destroy_compress`, `jpeg_destroy_decompress`, `jpeg_abort`, `jpeg_abort_compress`, `jpeg_abort_decompress` | same | |
| `jpeg_stdio_src`, `jpeg_stdio_dest` | same | (`FILE*`) |
| `jpeg_read_header` | same + wrap | wrapper for 4.1 D and E |
| `jpeg_start_decompress`, `jpeg_calc_output_dimensions` | same + wrap | wrapper for 4.1 A |
| `jpeg_read_scanlines`, `jpeg_read_raw_data`, `jpeg_finish_decompress`, `jpeg_has_multiple_scans`, `jpeg_start_output`, `jpeg_finish_output`, `jpeg_input_complete`, `jpeg_consume_input`, `jpeg_new_colormap`, `jpeg_resync_to_restart`, `jpeg_save_markers`, `jpeg_set_marker_processor` | same | |
| `jpeg_read_coefficients` | same, **data differs** | Apple returns transposed blocks (§2.1). Turbo returns natural order; no in-box caller. |
| `jpeg_write_coefficients`, `jpeg_copy_critical_parameters` | same | Apple's combination with its own `read_coefficients` is inconsistent (§2.1) |
| `jpeg_set_defaults`, `jpeg_default_colorspace`, `jpeg_set_colorspace`, `jpeg_start_compress` | same + wrap | wrapper for 4.1 A (in_color_space 6–9) |
| `jpeg_set_quality`, `jpeg_set_linear_quality`, `jpeg_quality_scaling`, `jpeg_add_quant_table`, `jpeg_simple_progression`, `jpeg_suppress_tables`, `jpeg_alloc_quant_table`, `jpeg_alloc_huff_table`, `jpeg_write_scanlines`, `jpeg_write_raw_data`, `jpeg_finish_compress`, `jpeg_write_marker`, `jpeg_write_m_header`, `jpeg_write_m_byte`, `jpeg_write_tables` | same | |
| `switch_color_deconverter` | absent | implement (§1.1) |
| `vec_jpeg_idct_islow` | absent | implement with Apple's conventions: transposed `coef_block`, `dct_table[64..127] = q<<4`. A practical route: transpose the block, build a natural `ISLOW_MULT_TYPE` table from `dct_table[0..63]ᵀ`, then call turbo `jpeg_idct_islow`. Output then matches stock islow, ±1 from Apple. No in-box caller. |
| `jpeg_natural_order` | diff (data type) | turbo has `const int[80]`. Export an Apple-shaped `const unsigned char[80]` copy. |
| `jpeg_std_message_table` | absent (static in turbo `jerror.c`) | export a `const char *const[126]`: 6b strings 0–123, then 124 `"Malformed Image: %s"`, then NULL |
| `jpeg_idct_islow`, `jpeg_idct_ifast`, `jpeg_idct_float`, `jpeg_idct_4x4`, `jpeg_idct_2x2`, `jpeg_idct_1x1` | diff (data convention) | Turbo prototypes match (turbo 3.x names these `jpeg_idct_*` for 8-bit, through `_jpeg_idct_*` macros). Apple's expect **transposed** coefficients and multiplier tables. With SIMD, turbo's `ISLOW/IFAST_MULT_TYPE` is short, like Apple's. Without SIMD it is int. Alias only if nobody calls them with Apple-layout data; otherwise transpose first. No in-box caller. |
| `jpeg_fdct_islow`, `jpeg_fdct_ifast` | int-same if turbo is built `WITH_SIMD` (`DCTELEM` is short, like Apple); diff otherwise (int) | |
| `jpeg_fdct_float` | int-same | `FAST_FLOAT*` |
| `jpeg_huff_decode`, `jpeg_make_d_derived_tbl` | diff (private struct) | turbo's `d_derived_tbl` has `valoffset[18]` and `lookup[256]`; 6b has `valoffset[17]`, `look_nbits` and `look_sym`. Apple's own layout is unverified **[uncertain]**. `bit_buf_type` is 64-bit on x86_64 and 32-bit on i386 in both. Export the turbo functions or ERREXIT stubs; no in-box caller. |
| `jpeg_fill_bit_buffer` | int-same | `bitread_working_state` has the same field order in 6b and turbo |
| `jpeg_make_c_derived_tbl`, `jpeg_gen_optimal_table` | int-same | `c_derived_tbl` identical; `long freq[]` |
| `jinit_*` (29 symbols: `1pass/2pass_quantizer`, `c_coef/c_main/c_master/c_prep`, `color_converter`, `color_deconverter`, `compress_master`, `d_coef/d_main/d_post`, `downsampler`, `forward_dct`, `huff_decoder/encoder`, `input_controller`, `inverse_dct`, `marker_reader/writer`, `master_decompress`, `memory_mgr`, `merged_upsampler`, `phuff_decoder/encoder`, `upsampler`) | int-same | Turbo 3.x keeps these 8-bit names (`_jinit_*` macros map to them; 12/16-bit use `j12init`/`j16init`). Same prototypes, including the `boolean need_full_buffer` / `transcode_only` arguments. The modules they create are turbo-layout. |
| `jpeg_get_small`, `jpeg_free_small`, `jpeg_get_large`, `jpeg_free_large`, `jpeg_mem_available`, `jpeg_mem_init`, `jpeg_mem_term`, `jpeg_open_backing_store` | int-same | jmemnobs in both. `long` and `size_t` widths agree on both archs. Build turbo with `NO_GETENV` to match Apple's ignoring of `JPEGMEM`. |
| `jdiv_round_up`, `jround_up`, `jcopy_sample_rows`, `jcopy_block_row`, `jzero_far` | int-same | turbo `jutils.c`, same prototypes |

Building turbo as a static archive and exporting `__cg_` aliases from an adapter dylib avoids
clashes with turbo's own exported names and keeps the internal names reachable. Turbo's
`jsimd_*` symbols are hidden.

---

## 5. Uncertainties and open items

* **§2.2.** The ICC filter was read from code and not exercised with a crafted file. Two points
  are exact as far as the disassembly goes but untested: that the `skip_variable` handler is
  permanent, and that a single bad chunk suppresses all later APP2 markers.
* **§2.3.** I have not established whether Apple added bounds checks in marker parsing or the
  Huffman decoder, beyond the matching error-code sets. I have not compared
  `decode_mcu_optimized`'s behaviour on corrupt data with stock.
* **i386.** Covered by spot checks: symbol layout, `switch_color_deconverter`, `std_error`, the
  ImageIO field map, `entropy` +0x8, the error and source managers, and the compress field map.
  I did not run the IDCT harness on i386.
* **Bit-exactness.** The `xmm_*_fancy_upsample` and `vec_ycc_*` converters were not isolated.
  The end-to-end difference against stock (≤3 levels) includes them.
* **Names.** The names given here for Apple's enum values 6–9 are descriptive. Apple's
  identifiers are unknown.

## 6. Reproduction

S = `/private/tmp/claude-501/-Users-jonathan-Desktop-ImageIO-Plus/ce036cc4-187a-4d66-9cac-1320805464cd/scratchpad`

* Disassembly: `$S/re-jpeg/dis/j64.s` and `j32.s`. Per-function disassembly:
  `$S/re-jpeg/tools/fn.sh <arch> <sym>`.
* Stock 6b layout: `$S/re-jpeg/lay/offs.txt` (x86_64 and i386 columns).
* Turbo-62 layout: `$S/re-jpeg/tc/off_{x86_64,i386}.txt`.
* Message numbering: `$S/re-jpeg/msg6b.txt` and `msgturbo62.txt`.
* IDCT and decode tests: `$S/re-jpeg/test/idct3.c` and `dec.c`.
* ImageIO extracts: `$S/re-jpeg/{init64,cib64,tiles64,ios64,w64}.s` and `i32_*.s`.
