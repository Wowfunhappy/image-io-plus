# ImageIO codec hardening — CVE survey: libPng, libGIF, libRadiance

**Target:** Mac OS X 10.9.5 Mavericks, build 13F1911 (final Mavericks security-update
level). ImageIO project version ImageIO-1052 (CFBundleVersion 1052, SourceVersion
1052000000000000), confirmed on-disk:

```
/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/version.plist
  ProjectName = ImageIO ; CFBundleVersion = 1052 ; CFBundleShortVersionString = 3.3.0
/usr/bin/sw_vers -> ProductVersion 10.9.5, BuildVersion 13F1911
```

**Threat model:** user opens / previews / thumbnails an untrusted image from the
internet (Preview, Safari, QuickLook, Finder, Spotlight). These paths auto-detect
format by content and invoke ImageIO in-process, so every decoder below is 0-click
attack surface. We care about memory corruption → RCE (and secondarily DoS /
info-leak). Write/encode-only and command-line-utility bugs are called out as
out-of-scope for this threat model.

Scope: three libraries in
`/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/` —
`libPng.dylib`, `libGIF.dylib`, `libRadiance.dylib`. All three are fat
`x86_64 + i386` Mach-O dylibs loaded directly by the `ImageIO` binary
(`otool -L ImageIO` lists all three).

---

## Method / provenance notes

- **libPng is stock libpng 1.5.12, NOT security-patched by Apple.** The binary embeds
  `libpng version 1.5.12 - July 11, 2012`. I diffed the diagnostic-string set of the
  shipped dylib against upstream libpng 1.5.12 and 1.5.30 source trees
  (github.com/pnggroup/libpng tags v1.5.12 / v1.5.30). Every warning/error string that
  upstream *added together with* a post-1.5.12 security fix is **absent** from the
  dylib, e.g. `"Image width is too large for this architecture"` (1.5.21 width-check
  rework, tied to CVE-2015-0973/CVE-2014-9495), `"chunk data is too large"`
  (`png_check_chunk_length`, 1.5.28 / CVE-2017-12652), `"too many text chunks"`
  (CVE-2013-7354), `"sPLT: invalid keyword"` / `"invalid text keyword"` (1.5.25–1.5.26
  keyword checks / CVE-2015-8540), `"Ignoring invalid num_trans value"` (1.5.13). The
  dylib still carries the *pre-fix* 1.5.12 string
  `"Width is too large for libpng to process pixels"` that upstream **deleted** at
  1.5.21. Conclusion: `libPng.dylib` is unmodified 1.5.12 with none of the 2012–2017
  libpng security fixes backported. Source: upstream CHANGES file,
  http://www.libpng.org/pub/png/libpng.html and the v1.5.12/v1.5.30 trees.
- The dylib initializes `user_width_max`/`user_height_max` to `0x7fffffff`
  (`PNG_UINT_31_MAX`), i.e. the **permissive** default, not the `SAFE_LIMITS`
  1,000,000-pixel cap (`pngpriv.h`). So the dimension-based DoS/overflow mitigations are
  effectively off.
- **ImageIO drives libpng with the low-level row API** (symbols imported by `ImageIO`:
  `png_create_read_struct`, `png_read_info`, `png_set_palette_to_rgb`,
  `png_set_tRNS_to_alpha`, `png_set_expand_gray_1_2_4_to_8`, `png_set_filler`,
  `png_set_interlace_handling`, `png_read_update_info`, `png_read_row`, `png_read_end`,
  `png_set_read_user_chunk_fn`, `png_set_keep_unknown_chunks`, `png_get_text` …). It does
  **not** use the libpng "simplified" API (`png_image_*`), which rules out the 1.6-only
  simplified-API CVEs.
- **libGIF is a custom Apple fork** of giflib with `__cg_` symbol prefix. Its export set
  mixes a 4.2-era API (`GifLastError`, `GifQuantizeBuffer`, `GifMakeMapObject`) with
  5.0-era names (`EGifPutExtensionLeader/Block/Trailer`), so it is a hybrid branched
  around the giflib 4.2 → 5.0 transition; no version string is embedded. `ImageIO`
  imports the **decode** entry points `__cg_DGifOpen`, `__cg_DGifGetImageDesc`,
  `__cg_DGifGetLine`, `__cg_DGifGetCode`, `__cg_DGifGetCodeNext`, `__cg_DGifGetExtension`,
  `__cg_DGifGetRecordType` — i.e. it decodes row-by-row via `DGifGetLine`
  (→ `DGifDecompressLine`, the LZW line decompressor). It does **not** import
  `DGifSlurp`. It also imports the GIF-write entry points.
- **libRadiance is Apple proprietary** (no upstream project). Exports
  `__cg_RadReadRGBSize`, `__cg_RadReadRGBFloat`, `__cg_RadReadRGBUInt16`,
  `__cg_RadWriteRGB`. Strings confirm a classic RGBE / "#?RADIANCE" reader with
  run-length-encoded scanline handling (`FORMAT=32-bit_rle_rgbe`, `-Y %d +X %d`,
  `wrong scanline width`, `bad scanline data`, `unable to allocate buffer space`,
  `RGBE read error`), consistent with derivation from Bruce Walter's public `rgbe.c`.
- **Apple-patch baseline.** I read every Mavericks-applicable Apple security advisory
  from 10.9.0 (HT6011) through the final Mavericks update, Security Update 2015-008
  Mavericks (HT205637, 8 Dec 2015), plus the 2016 El-Capitan-era bundles that list
  Mavericks 10.9.5 as "available for." **No Mavericks advisory ever updates the bundled
  libpng/giflib version or fixes a PNG, GIF, or Radiance/HDR *decode* bug inside
  ImageIO's codec libraries.** (The libpng-1.6.20 update Apple shipped for
  CVE-2015-8126/CVE-2015-8472 et al. was in El Capitan **10.11.4** and only for the
  `apache_mod_php` / `Python` / `Tcl` components — not ImageIO, and not Mavericks:
  HT206167.) Mavericks received its last security update of any kind in **December
  2015**; everything after that is unpatched on this build.

Per-CVE NVD data below was pulled from the NVD 2.0 REST API; version ranges and
read-vs-write classification were cross-checked against upstream changelogs and, for the
GIF LZW bug, against the actual giflib source.

---

# 1. libPng.dylib — libpng 1.5.12 (unpatched)

## 1a. Confirmed — affects 10.9.5, attacker-supplied-image (decode) path, unpatched

| CVE | Class / trigger | Impact | Affected | Notes |
|---|---|---|---|---|
| **CVE-2014-9495** | Heap buffer overflow in `png_combine_row()` decoding a "very wide interlaced" PNG on 64-bit systems | **RCE** (CVSSv2 10.0 / v3.1 8.8) | libpng < 1.5.21 and 1.6.x < 1.6.16 | Decode path. ImageIO calls `png_set_interlace_handling` + `png_read_row` on 64-bit; the permissive `user_width_max=0x7fffffff` removes the only guard. 1.5.12 is below 1.5.21 → affected. Not patched on Mavericks. |
| **CVE-2013-7354** | Integer overflows in `png_set_sPLT()` and `png_set_text_2()` → heap overflow, via crafted sPLT / tEXt/zTXt/iTXt chunks | DoS (crash); overflow | libpng < 1.5.14rc03 | Decode path: ImageIO reads text chunks (`png_get_text`) and sPLT during `png_read_info`/`png_read_end`, so `png_set_text_2`/`png_set_sPLT` run on attacker data. 1.5.12 affected. |
| **CVE-2013-7353** | Integer overflow in `png_set_unknown_chunks()` → heap overflow, via crafted unknown-chunk count | DoS (segfault) | libpng < 1.5.14beta08 | ImageIO enables unknown-chunk handling (`png_set_keep_unknown_chunks` + user-chunk callback); the overflow is in the setter libpng calls while storing unknown chunks. 1.5.12 affected. |
| **CVE-2015-8126** | Multiple buffer overflows in `png_get_PLTE`/`png_set_PLTE` reached via a small `bit_depth` in IHDR (palette over-read/over-write) | DoS, "possibly other impact" (CVSSv2 7.5) | libpng < 1.5.24 (and 1.6.x < 1.6.19) | Decode path: ImageIO uses `png_set_palette_to_rgb`, so PLTE is parsed. 1.5.12 affected. |
| **CVE-2015-8472** | Incomplete fix for CVE-2015-8126 — `png_set_PLTE` still used `png_ptr` not `info_ptr` bounds | DoS, possibly other (CVSSv3 7.3) | libpng < 1.5.25 (and < 1.6.20) | Same palette path; 1.5.12 affected. |

Sources: NVD (nvd.nist.gov/vuln/detail/CVE-2014-9495, …/CVE-2013-7354,
…/CVE-2013-7353, …/CVE-2015-8126, …/CVE-2015-8472); libpng CHANGES (1.5.14 "CVE-2013-7353"/"CVE-2013-7354";
1.5.21rc03 CVE-2014-9495; 1.5.24rc04 CVE-2015-8126; 1.5.25beta02 CVE-2015-8472),
http://www.libpng.org/pub/png/libpng.html.

## 1b. Possibly — version-vulnerable but reachability or impact uncertain

| CVE | Class | Affected | Why "possibly" |
|---|---|---|---|
| **CVE-2015-0973** | Buffer overflow in `png_read_IDAT_data` (pngrutil.c) via large width | libpng < 1.5.21, 1.6.x < 1.6.16 | NVD lists 1.5.x < 1.5.21 (incl. 1.5.12). But the libpng CHANGES note says 1.5.21 merely "Restored a test on width that was removed from png.c **at libpng-1.6.9**" — implying the removal (and thus the window) was a 1.6.x regression. Ambiguous for 1.5.12; the width test was re-added defensively. Decode path either way. (nvd.nist.gov/vuln/detail/CVE-2015-0973) |
| **CVE-2017-12652** | libpng does not check chunk length against the user limit (`png_check_chunk_length` added only at 1.5.28) | libpng < 1.6.32 | 1.5.12 lacks the function (confirmed: its string `"chunk data is too large"` is absent from the dylib). Decode-relevant, but real-world impact is memory-consumption/DoS, gated by chunk-malloc limits. (nvd.nist.gov/vuln/detail/CVE-2017-12652) |
| **CVE-2016-10087** | NULL-pointer deref in `png_set_text_2()` | libpng < 1.5.28 | Requires load-text → remove-text → add-text sequence; libpng.org states **"Viewers are not affected."** Low relevance to a pure decode. (nvd.nist.gov/vuln/detail/CVE-2016-10087) |
| **CVE-2026-33416** | Use-after-free from pointer aliasing of the shared tRNS/PLTE buffer between `png_struct`/`png_info` | libpng 1.2.1–1.6.55 (**includes 1.5.12**) | Range includes 1.5.12, but the published advisory (GHSA-m4pc-p4q3-4c7j) only demonstrates a trigger when the *application* frees/re-sets tRNS/PLTE between `png_read_info` and `png_read_update_info`, or calls the setter twice. ImageIO's straight read sequence does neither, and libpng rejects a duplicate PLTE chunk, so a file alone is not shown to trigger it. Flagged because the version range literally covers 1.5.12. (github.com/pnggroup/libpng/security/advisories/GHSA-m4pc-p4q3-4c7j) |
| **CVE-2026-34757** | Read-after-free when a getter pointer is passed back into the matching setter | libpng 1.0.9–1.6.57 (includes 1.5.12) | API-misuse pattern, not file-triggered in ImageIO's usage. (nvd.nist.gov/vuln/detail/CVE-2026-34757) |

## 1c. Not applicable to this build / this usage

| CVE | Why not applicable |
|---|---|
| **CVE-2015-7981** | `png_convert_to_rfc1123` tIME over-read affects only libpng 1.0.x/1.2.x/1.4.x — NVD range excludes 1.5.x; 1.5.12 already carried the reworked code. (nvd.nist.gov/vuln/detail/CVE-2015-7981) |
| **CVE-2015-8540** | Out-of-bounds read in `png_check_keyword()` — in 1.5.12 that function lives in **pngwutil.c (PNG write path)**; it only moved to the read-side `pngset.c` at 1.5.26. Not reachable from decode. (nvd.nist.gov/vuln/detail/CVE-2015-8540, libpng CHANGES 1.5.26) |
| **CVE-2019-7317** | Use-after-free in `png_image_free` — **simplified API only** (libpng 1.6). ImageIO uses the low-level API. (http://www.libpng.org/pub/png/libpng.html) |
| **CVE-2014-0333, CVE-2013-6954** | 1.6.x-only (zero-length IDAT hang; empty-palette NULL deref). (libpng.html) |
| **CVE-2018-13785** | `png_check_chunk_length` integer overflow / divide-by-zero in **1.6.34** only. (nvd.nist.gov/vuln/detail/CVE-2018-13785) |
| **CVE-2025-64505, CVE-2025-64720, CVE-2025-65018, CVE-2026-25646** | `png_do_quantize` / `png_set_quantize` / simplified-API composite overflows. ImageIO does **not** use `png_set_quantize` or the simplified read API (palette handled via `png_set_palette_to_rgb`), so these decode paths are not entered. Several also list only 1.6.x ranges. (nvd.nist.gov/vuln/detail/CVE-2026-25646, …/CVE-2025-64505) |
| **CVE-2015-5781 / CVE-2015-5782** | Apple's *own* ImageIO fix for an uninitialized-memory PNG/TIFF info-leak — but it was shipped **only to Yosemite** ("Available for: OS X Yosemite 10.10 to 10.10.4", HT205031) and **never to Mavericks**. Listed here as an Apple ImageIO PNG bug that 10.9.5 did **not** receive, though it is an info-leak, not RCE. (support.apple.com/kb/HT205031; nvd.nist.gov/vuln/detail/CVE-2015-5781) |

---

# 2. libGIF.dylib — Apple giflib fork (≈4.2 hybrid)

## 2a. Confirmed/likely — affects 10.9.5, decode path, unpatched

| CVE | Class / trigger | Impact | Affected | Notes |
|---|---|---|---|---|
| **CVE-2018-11490** | Heap-based buffer overflow in **`DGifDecompressLine`** (dgif_lib.c): the `Prefix[Private->RunningCode - 2]` / `Suffix[Private->RunningCode - 2]` LZW-table index is written without a bounds check | DoS, "possibly unspecified other impact" (CVSSv3 8.8) | NVD CPE narrowly says giflib 3.0–3.1.1, **but the vulnerable code pattern persists far beyond that** | **Strongest GIF finding.** I pulled giflib source for 4.1.6, 5.1.4 and 5.1.9: the unchecked `RunningCode - 2` writes are present in 4.1.6 **and** 5.1.4; upstream only added the guard `Private->RunningCode - 2 < LZ_MAX_CODE` in **giflib 5.1.9 (SF bug #113, Feb 2019)**. Apple's fork is a ~4.2 hybrid (pre-5.1.9), and ImageIO reaches exactly this code via `DGifGetLine` → `DGifDecompressLine`. So the Apple dylib almost certainly contains the pre-5.1.9 unguarded decoder. Not patched on Mavericks (last update Dec 2015, predates the giflib fix by 3+ years). |
| **CVE-2018-11489** | Sibling of the above: unchecked `CrntCode` array index in `DGifDecompressLine` | DoS / possible other (CVSSv3 8.8) | same decoder | Same function, same fork, same decode path. |

Sources: nvd.nist.gov/vuln/detail/CVE-2018-11490 and …/CVE-2018-11489;
giflib NEWS ("5.1.5 … Heap Buffer Overflow-2 in DGifDecompressLine … CVE-2018-11490";
the complete fix is the `RunningCode - 2 < LZ_MAX_CODE` guard that appears in the
5.1.9 tree); upstream fix commit
sourceforge.net/p/giflib/code/ci/08438a5098f3bb1de23a29334af55eba663f75bd/ ;
source diff of giflib 5.1.4 vs 5.1.9 `DGifDecompressLine` (sources.debian.org).
(Note: Red Hat closed its tracker as NOTABUG claiming "giflib 4.0 does not contain the
vulnerable DGifDecompressLine" — bugzilla.redhat.com/show_bug.cgi?id=1583400 — but that
refers to a different 4.0 variant; the 4.1.6 and 5.1.4 trees I inspected **do** contain
the unguarded writes.)

## 2b. Possibly

| CVE | Class | Affected | Why "possibly" |
|---|---|---|---|
| **CVE-2019-15133** | Divide-by-zero in `DGifSlurp` when the image height field is 0 | DoS (CVSSv3 6.5) | giflib < 5.1.7 | The faulting check is in `DGifSlurp`, which ImageIO does **not** import (it decodes via `DGifGetLine`). The zero-dimension hazard may or may not exist in ImageIO's own loop. Version-wise the fork predates the fix. (nvd.nist.gov/vuln/detail/CVE-2019-15133) |

## 2c. Not applicable (utility/encode-only, or pre-4.1 already fixed)

The great majority of "giflib" CVEs are in the **command-line utilities**, which are
**not compiled into `libGIF.dylib`** (the dylib exports only `DGif*`/`EGif*`/`Gif*`
library symbols; `otool -L` shows it links nothing but libSystem). None of these ship in
ImageIO:

| CVE | Location | Verdict |
|---|---|---|
| CVE-2022-28506, CVE-2023-48161, CVE-2024-45993, CVE-2025-31344, CVE-2020-23922 | `DumpScreen2RGB` in **util/gif2rgb.c** (all duplicates of one gif2rgb bug) | N/A — utility, not in dylib |
| CVE-2016-3977 | heap overflow in **gif2rgb.c** | N/A — utility |
| CVE-2016-3177 | use-after-free/double-free in **gifcolor.c** | N/A — utility |
| CVE-2015-7555 | heap overflow in **giffix.c** | N/A — utility |
| CVE-2021-40633 | memory leak in **gif2rgb.c** | N/A — utility |
| CVE-2023-39742 | segfault in giflib 5.2.1 (unspecified util) | N/A — utility |
| CVE-2026-23868 | double-free affecting gifsponge/giftool/gifbuild, "not the core library" (giflib NEWS 6.1.2) | N/A — utility |
| **CVE-2026-26740** | buffer overflow in **`EGifGCBToExtension`** (GIF *write* helper, giflib 5.2.2) | N/A to threat model — encode/write path, not image decode (support: nvd.nist.gov/vuln/detail/CVE-2026-26740) |
| CVE-2005-2974, CVE-2005-3350 | libungif < 4.1.0 out-of-bounds write/DoS | N/A — fixed in giflib 4.1.0/5.0.0, before Apple's ~4.2 fork (giflib NEWS 5.0.0) |

Debian's giflib tracker was used to confirm these are all tracked against
`util/`/encode code: security-tracker.debian.org/tracker/source-package/giflib.

## 2d. Apple's own GIF ImageIO bug — not in libGIF, and not on 10.9.5

- **CVE-2017-2416** — "GIF remote exec." Root cause is in ImageIO's **`GIFReadPlugin::init`**
  (negative/overlarge signed 16-bit width×height bypassing a size-vs-filesize check),
  **not** in `libGIF.dylib`'s giflib code. Fixed in iOS 10.3 / macOS 10.12.4 (HT207601).
  The researcher states the bug was introduced in iOS 10 and believes "iOS 9 / OSX 10.11
  users are not affected," so **10.9.5 is almost certainly not affected**, and even if it
  were, replacing `libGIF.dylib` would not fix a `GIFReadPlugin` bug in the ImageIO binary.
  (blog.flanker017.me/cve-2017-2416-gif-remote-exec/; vulners.com/cve/CVE-2017-2416)

---

# 3. libRadiance.dylib — Apple proprietary RGBE / Radiance HDR reader

There is **no upstream project and essentially no public CVE stream** directly against
Apple's `libRadiance.dylib`. Evidence is therefore circumstantial but points to real risk.

## 3a. Confirmed — historical Apple ImageIO Radiance memory-corruption (now fixed)

| CVE | Class | Impact | Status on 10.9.5 |
|---|---|---|---|
| **CVE-2006-3501** | Integer overflow in ImageIO's **Radiance** image handling on Mac OS X 10.4.7 | crafted Radiance image → crash / possible code execution | **Fixed long before 10.9.5** (2006). Historical proof that Apple's Radiance reader has shipped exploitable memory-corruption bugs. (app.opencve.io/cve/CVE-2006-3501) |

## 3b. Possibly — shared-lineage (rgbe.c) bug class, plausibly present, no fix channel

Apple's reader is derived from Bruce Walter's `rgbe.c` and does classic RGBE RLE scanline
decoding (strings `FORMAT=32-bit_rle_rgbe`, `-Y %d +X %d`, `wrong scanline width`,
`bad scanline data`, `unable to allocate buffer space`). Every other implementation of
that same algorithm has had **heap overflows in exactly the RLE-decode logic**, several
very recently:

| CVE / advisory | Implementation (same rgbe.c lineage) | Bug |
|---|---|---|
| **CVE-2026-2050** (ZDI-CAN-28266) | GEGL `rgbe_read_new_rle()` | heap overflow: run length not checked against remaining buffer capacity (git.almalinux.org commit 8d06d388…) |
| **CVE-2025-10921** (ZDI-CAN-27803) | GEGL `rgbe_read_new_rle()` | heap-based buffer overflow → RCE (gitlab.gnome.org/GNOME/gegl issue 430) |
| **CVE-2026-70653** | libvips Radiance reader | 4-byte heap over-read decoding crafted RLE Radiance image (github.com/libvips/libvips advisory GHSA-fh99-55jf-5hj3) |
| **CVE-2021-42715** | stb_image HDR loader | RLE decoder infinite loop / overflow on zero-run; fix explicitly references Bruce Walter's `RGBE_ReadPixels_RLE` (github.com/nothings/stb PR 1223) |
| **CVE-2008-5262** | DevIL RGBE reader | buffer overflow, off-by-one in RGBE handling (bugzilla.redhat.com/show_bug.cgi?id=479864) |

These are **not** CVEs against Apple's binary, but they establish that the RLE
scanline decoder Apple shares is a repeatedly-vulnerable code pattern. Because
`libRadiance.dylib` is closed, un-fuzzed publicly, and has **no upstream to pull fixes
from**, any latent overflow here will never be patched on Mavericks.

## 3c. Context

Google Project Zero's 2020 ImageIO fuzzing effort lists `libRadiance` among ImageIO's
bundled decoders and had it in scope but reported **no** Radiance-specific finding in that
run (projectzero.google/2020/04/fuzzing-imageio.html). That is weak evidence of absence,
not proof — the same study notes ImageIO auto-detects ~25 formats and turns all of them
into 0-click surface, and explicitly recommends restricting the format set for
interactionless previews.

---

# Cross-cutting fact: Mavericks got no PNG/GIF/HDR codec fixes

Reviewed advisories (all read for ImageIO/libpng/CoreGraphics/QuickLook/image entries):
HT6011, HT6084, HT6150, HT6207, HT6246, HT6296, HT6443 (10.9.5 / SU 2014-004), HT6531,
HT204244, HT204413, HT204563, HT204659, HT204942, HT205031, HT205375, HT205637 (SU
2015-008 Mavericks, the **last** Mavericks update), and the 2016 bundles HT206167,
HT206567, HT206903. Findings:

- Mavericks ImageIO **did** receive non-PNG/GIF/HDR fixes through Dec 2015: `.sgi`
  CVE-2015-1139 (HT204659), `.tiff` CVE-2015-3703 + libtiff 4.0.4 CVE-2014-8127/8/9/30
  (HT204942), image-metadata CVE-2015-5935/5938 (HT205375), image CVE-2015-7053
  (HT205637), and in the Jul-2016 bundle the OpenEXR CVE-2016-4629/4630 and CoreGraphics
  CVE-2016-4637 were listed "Available for OS X Mavericks v10.9.5" (HT206903).
- **No Mavericks advisory ever bumps the bundled libpng/giflib version, or fixes a
  PNG/GIF/Radiance decode bug in ImageIO.** The PNG info-leak CVE-2015-5781/5782 went to
  Yosemite only (HT205031). Apple's libpng-1.6.20 update (CVE-2015-8126/8472/
  CVE-2014-9495/CVE-2015-0973) was El Capitan 10.11.4, non-ImageIO components only
  (HT206167).
- **2016-onward ImageIO bugs that Mavericks never received at all** (support ended):
  TIFF RCE CVE-2016-4631, EXR DoS CVE-2016-4632, image-processing RCE CVE-2016-7705
  (HT206903, El Capitan "and later"); GIF RCE CVE-2017-2416 (HT207601, 10.12.4). Mavericks
  had no 2017+ updates.

So for all three target libraries, the version in 13F1911 is the version as of
December 2015 or earlier, with no later codec security work.

---

# Recommendations

**libPng.dylib — REPLACE (highest priority).** The binary is confirmed-unmodified libpng
**1.5.12 (July 2012)** with none of the 2012–2017 upstream security fixes backported, and
with libpng's own dimension limits left at the permissive maximum. It carries at least one
**decode-path RCE** reachable from ImageIO's exact usage — CVE-2014-9495 (heap overflow in
`png_combine_row` on wide interlaced PNGs, 64-bit, CVSS 10.0/8.8) — plus several
decode-reachable overflow/DoS issues (CVE-2013-7353, CVE-2013-7354, CVE-2015-8126,
CVE-2015-8472) and an uninitialized-memory PNG info-leak Apple fixed everywhere except
Mavericks (CVE-2015-5781). PNG is a universal, auto-previewed format, so this is live
0-click attack surface. Replace with a current maintained libpng (≥1.6.5x) or a
memory-safe decoder. Strongest single reason: **CVE-2014-9495**.

**libGIF.dylib — REPLACE.** Apple's ~4.2 giflib fork drives decoding through
`DGifGetLine` → `DGifDecompressLine`, and both the 4.1.6 and 5.1.4 source trees I
inspected contain the unguarded `Prefix/Suffix[Private->RunningCode - 2]` LZW-table writes
that upstream only fixed in **giflib 5.1.9 (2019)** — i.e. **CVE-2018-11490 / CVE-2018-11489**,
a heap overflow directly in the attacker-reachable line decompressor, never patched on
Mavericks. (The many other "giflib" CVEs are in CLI utilities not present in the dylib, so
they do not themselves justify replacement, but they do not reduce the LZW-decoder risk.)
Replace with a current giflib or a safer GIF/LZW decoder. Strongest reason:
**CVE-2018-11490 in `DGifDecompressLine`.**

**libRadiance.dylib — REPLACE (on a precautionary basis).** There is no public CVE against
the exact binary beyond the long-fixed 2006 ImageIO Radiance integer overflow
(CVE-2006-3501), and PZ's 2020 fuzzing found nothing here — but it is **closed, un-audited
Apple code with no upstream and therefore no patch channel**, implementing the same RGBE
RLE scanline decode whose siblings (GEGL, libvips, stb_image, DevIL) have each yielded
heap overflows as recently as 2026 (CVE-2026-2050, CVE-2025-10921, CVE-2026-70653). HDR/
`.hdr`/`.pic` is a niche format: the cleanest risk reduction is either to drop Radiance
support from the preview path entirely or to swap in a modern, fuzzed RGBE reader. Confidence
is lower than for PNG/GIF (no confirmed live CVE), but the absence of any maintenance
channel plus the demonstrated fragility of the shared algorithm argues for replacement or
removal rather than trusting it.
