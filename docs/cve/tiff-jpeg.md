# CVE review: ImageIO libTIFF.dylib and libJPEG.dylib (OS X 10.9.5, build 13F1911)

Scope: `/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/libTIFF.dylib` and `libJPEG.dylib`. The threat model is an untrusted image opened in Preview, Safari, QuickLook or Finder thumbnails, and the concern is memory corruption or code execution.

Researched 2026-11-26. Sources:
- NVD API (`keywordSearch=libtiff`, `keywordSearch=libjpeg`, CPE `ijg:libjpeg`)
- Debian security tracker
- libtiff upstream ChangeLogs and release notes
- Apple security notes for every update that listed Mavericks, plus later macOS notes

Local analysis was read-only: `strings`, `nm` and `otool` on the shipped binaries, compared with upstream libtiff source tarballs.

Legend:
- **R** = decode/read path, reachable from an attacker-supplied image.
- **W** = write/encode path only.
- **T** = bug in a command-line tool only.
- **U** = the code is in the library, but ImageIO does not call it.

---

## 1. Local facts that drive every verdict

### 1.1 What is actually shipped

| Fact | Evidence |
|---|---|
| libTIFF reports itself as `LIBTIFF, Version 4.0.4beta` and was built from `/SourceCache/ImageIO/ImageIO-1052/libTIFF-4.0.4/` | `strings libTIFF.dylib`. Upstream 4.0.4beta is the 2015-01-26 snapshot: the top ChangeLog entry in https://download.osgeo.org/libtiff/old/tiff-4.0.4beta.tar.gz is 2015-01-26. Final 4.0.4 is dated 2015-06-21 (https://download.osgeo.org/libtiff/tiff-4.0.4.tar.gz). |
| libJPEG reports itself as IJG `6b 27-Mar-1998` | `strings libJPEG.dylib`. The release is described at https://www.ijg.org/files/ (jpegsrc.v6b). |
| Codecs compiled into libTIFF: None/dump, **PackBits, ThunderScan, NeXT**, CCITT RLE/RLEW/G3/G4, LZW (including the old-style `LZWDecodeCompat`), JPEG, **OJPEG**, Deflate/AdobeDeflate, **PixarLog**, **SGILog/SGILog24 (LogLuv)**, predictor | `nm` shows `TIFFInit*` and the decode functions for each: `_NeXTDecode`, `_ThunderDecodeRow`, `_PackBitsDecode`, `_OJPEG*`, `_PixarLogDecode`, `_LogLuvDecode*`, `_LZWDecodeCompat`. |
| **Not** compiled: JBIG, LZMA, WebP, ZSTD, LERC | No `JBIG*`, `LZMA*`, `WebP*` or `ZSTD*` code symbols. The names appear only in the "not configured" codec table. |
| **ImageIO is the only binary that links these dylibs.** It imports: `TIFFClientOpen`, `TIFFClose`, `TIFFGetField`, `TIFFGetFieldDefaulted`, `TIFFIsTiled`, `TIFFLZWFreeDecodeTable`, `TIFFNumberOfStrips`, `TIFFReadEncodedStrip`, `TIFFReadScanline`, `TIFFReadTile`, `TIFFScanlineSize`, `TIFFSet{Error,Warning}Handler`, `TIFFSetField`, `TIFFTileSize`, `TIFFWriteDirectory`, `TIFFWriteScanline` | `nm -u ImageIO`. A grep of /System/Library/{Frameworks,PrivateFrameworks,CoreServices,QuickLook,Spotlight}, /usr/lib and /usr/libexec found no other binary that links them. |
| **ImageIO does not import `TIFFReadRGBAImage`, `TIFFReadRGBAImageOriented`, `TIFFReadRGBAStrip` or `TIFFSetDirectory`.** It also has no `TIFFReadRGBA` string that it could pass to `dlsym`. So bugs that live only in `tif_getimage.c` (the TIFFRGBAImage interface) are present in the dylib but not reachable through ImageIO. They are marked **U** below. | Same `nm -u` and `strings` check. |
| **`assert()` is compiled in.** The binary contains `___assert_rtn` and assert expressions such as `(cc%stride)==0`, `(occ0%rowsize)==0` and `sp->tbuflen >= npixels`. Bugs that upstream describes as "assertion in debug, overflow in release" (predictor and LogLuv) therefore **abort the process** in this build. That is a denial of service, not an out-of-bounds write. | `strings`/`nm -u libTIFF.dylib`. Upstream wording: https://nvd.nist.gov/vuln/detail/CVE-2016-9535 |
| ImageIO linked libJPEG symbols: `jpeg_read_header`, `start_decompress`, `read_scanlines`, `read_raw_data`, `save_markers`, `resync_to_restart`, plus the encoder (`set_defaults`, `simple_progression`, `write_*`). libTIFF itself imports 20 `__cg_jpeg_*` symbols for tif_jpeg and tif_ojpeg. There is no AppleJPEG.framework on 10.9, so libJPEG is the only JPEG decoder. | `nm -u ImageIO`, `nm -u libTIFF.dylib`, `ls /System/Library/PrivateFrameworks`. |

### 1.2 Fix-marker comparison: which upstream fixes are in Apple's libTIFF

Method: I extracted every C string literal of 10 or more characters from `libtiff/*.c` in each upstream release (4.0.3, 4.0.4beta, 4.0.4, 4.0.5, 4.0.6, 4.0.7, 4.0.8, 4.0.9, 4.0.10; tarballs from https://download.osgeo.org/libtiff/ and https://download.osgeo.org/libtiff/old/). I then checked which literals appear in `libTIFF.dylib`. Many security fixes add a distinctive error message, so the presence or absence of that message is evidence of whether the fix was backported.

| Literals new in… | Present in Apple binary | Meaning |
|---|---|---|
| 4.0.4beta (vs 4.0.3) | **13 / 13**, e.g. `Unsupported BitsPerSample = %d` in `NeXTPreDecode` (the CVE-2014-8129 fix), `Invalid vertical YCbCr subsampling`, `Cannot handle more than 65535 TIFF directories` | The baseline really is 4.0.4beta. |
| 4.0.4 final | **0 / 11**, e.g. `Computed scanline size is zero`, `Tile width is zero`, `Zero strips per image` | Apple shipped the beta, not 4.0.4 final, even though HT204942 says "updating libtiff to version 4.0.4". |
| 4.0.7 security fixes | **0** of the fix strings. Missing examples: `(cc%stride)!=0` (predictor, CVE-2016-9535 / MSVR 35105), `Sorry, can not handle LogL image with %s=%d` (LogLuv), `Invalid data for scanline %ld` (NeXT, CVE-2015-8784), `Too many input bytes provided` and `sp->stream.avail_out > sp->tbuf_size` (PixarLog, CVE-2016-5314 / 5875 / 9533), `ASCII value for tag "%s" does not end in null byte` (CVE-2016-9297 / 9448), `Sorry, can not handle image with %s=%d, %s=%d` (getimage, CVE-2015-8665 / 8683) | No 2015–2016 upstream fix that adds a message has been backported. |
| 4.0.8, 4.0.9, 4.0.10 | **0** of the fix strings (only function-name strings already present for other reasons match), e.g. OJPEG `Cannot decode: decoder not correctly initialized`, `Too large strip byte count`, `JPEG strip size exceeds expected dimensions`, `LIBTIFF_JPEG_MAX_ALLOWED_SCAN_NUMBER` | None backported. |

Fix-to-CVE mapping comes from the upstream ChangeLog in https://download.osgeo.org/libtiff/tiff-4.0.10.tar.gz (entries dated 2015-12-26 to 2018-05-12).

Caveat: Apple could have fixed a bug without adding a string. ImageIO's own TIFF reader may also reject some files before libtiff sees them; ImageIO contains the message `unsupported PhotometricInterpretation/compression`. I could not determine exactly which compression and photometric combinations ImageIO filters out. So every compiled codec is treated as reachable.

---

## 2. Apple security notes

### 2.1 TIFF/JPEG fixes Apple shipped for Mavericks

| Update | CVE | Apple text (summary) | Covers 10.9.5? | Source |
|---|---|---|---|---|
| 10.9.2 / SU 2014-001 | **CVE-2013-6629** (libjpeg, M. Zalewski) | Uninitialized memory in libjpeg's handling of JPEG markers; memory disclosure | Yes (10.9–10.9.1) | https://support.apple.com/en-us/103380 (HT6150) |
| SU 2014-002 / 10.9.3 | **CVE-2014-1319** | Buffer overflow in ImageIO JPEG handling; arbitrary code execution; Apple says it "does not affect systems prior to OS X Mavericks" | Yes (10.9.2) | https://support.apple.com/en-us/103382 (HT6207) |
| 10.10.4 / SU 2015-005 | **CVE-2014-8127, 8128, 8129, 8130** | "Multiple vulnerabilities existed in libtiff versions prior to 4.0.4 … addressed by updating libtiff to version 4.0.4" | Yes | https://support.apple.com/en-us/103487 (HT204942) |
| 10.10.4 / SU 2015-005 | **CVE-2015-3703** | Memory corruption processing a crafted .tiff; arbitrary code execution | Yes | https://support.apple.com/en-us/103487 |
| 10.11.1 / SU 2015-007 | CVE-2015-5935, 5936, 5937, 5938, 5939 | Memory corruption in image **metadata** parsing; format not named | Yes | https://support.apple.com/en-us/103563 (HT205375) |
| 10.11.2 / SU 2015-008 | CVE-2015-7053 | Generic crafted-image memory corruption | Yes | https://support.apple.com/en-us/103506 (HT205637) |
| 10.11.6 / SU 2016-004 | CVE-2016-4629, 4630 (ImageIO), CVE-2016-4637 (CoreGraphics) | Generic. Talos identifies these as OpenEXR and BMP, **not TIFF or JPEG** | Yes | https://support.apple.com/en-us/103526 (HT206903); https://blog.talosintelligence.com/apple-image-rce/ |

These are the only upstream libtiff CVEs Apple ever named for Mavericks: CVE-2014-8127 to 8130. No libjpeg CVE other than CVE-2013-6629 was ever named.

### 2.2 TIFF/JPEG fixes from the Mavericks era that excluded Mavericks

These updates also shipped for Mavericks, but the entries below list newer OSes only. Each one either does not affect Mavericks or was never fixed there; Apple does not say which.

| CVE | Apple text | Available for | Source |
|---|---|---|---|
| CVE-2015-5758 | Crafted TIFF; arbitrary code execution | Yosemite 10.10–10.10.4 only (SU 2015-006 did ship for Mavericks) | https://support.apple.com/en-us/103491 (HT205031) |
| CVE-2015-5781, 5782 | Uninitialized memory in PNG and TIFF handling; memory disclosure | Yosemite only | https://support.apple.com/en-us/103491 |
| CVE-2016-1811 | Image DoS (NULL dereference) | El Capitan only | https://support.apple.com/en-us/103624 (HT206567) |
| **CVE-2016-4631** | Talos: heap overflow in tiled TIFF (TALOS-2016-0171) | El Capitan 10.11+ only, although SU 2016-004 covered Mavericks | https://support.apple.com/en-us/103526; https://talosintelligence.com/vulnerability_reports/TALOS-2016-0171 |

### 2.3 TIFF/JPEG fixes from after Mavericks support ended (Mavericks never received these)

| CVE | Component / fix | TIFF/JPEG relevance | Source |
|---|---|---|---|
| **CVE-2016-3619, 9533, 9535, 9536, 9537, 9538, 9539, 9540** | ImageIO and tiffutil: "updating LibTIFF … to version 4.0.7"; 10.12.4 (Sierra only) | Upstream libtiff. CVE-2016-9533 (PixarLog) and CVE-2016-9535 (predictor) are in library code. Section 1.2 shows the 10.9.5 binary lacks the 4.0.7 fixes. | https://support.apple.com/en-us/103447 (HT207615) |
| **CVE-2017-2432** | ImageIO, 10.12.4 + SU 2017-001 for El Capitan **and Yosemite 10.10.5** | "Viewing a maliciously crafted JPEG file may lead to arbitrary code execution." Yosemite was affected, so Mavericks very probably is as well. | https://support.apple.com/en-us/103447 |
| CVE-2016-4673 | CoreGraphics, 10.12.1 | Crafted JPEG; code execution | https://support.apple.com/en-us/HT207275 |
| CVE-2016-4681 | Core Image, 10.12.1 / SU 2016-002 El Capitan | Crafted JPEG; code execution | https://support.apple.com/en-us/HT207275 |
| CVE-2020-3827 | "Image Processing", 10.15.3 | JPEG (Project Zero: out-of-bounds write in the optimized JPEG parser) | https://support.apple.com/en-us/HT210919; https://projectzero.google/2020/04/fuzzing-imageio.html |
| (no CVE) P0 issue 1952 | ImageIO | "A bug in the usage of libTiff by ImageIO" | https://projectzero.google/2020/04/fuzzing-imageio.html |
| CVE-2020-9887 | Image Processing, 10.15.6 | Crafted JPEG | https://support.apple.com/en-us/HT211289 |
| CVE-2020-9876 | ImageIO, 10.15.6 | Apple says PDF; ZDI-20-1183 says TIFF out-of-bounds write (the sources disagree) | https://support.apple.com/en-us/HT211289 |
| CVE-2021-30662 | ImageIO (per ZDI-21-891, "TIFF File Parsing OOB Write") | TIFF; I could not find it on an Apple note | https://www.zerodayinitiative.com/advisories/ZDI-21-891/ |
| CVE-2021-30788 | FontParser, 11.5 | "crafted tiff file"; DoS or memory disclosure | https://support.apple.com/en-us/HT212602 |
| **CVE-2022-32897** | ImageIO, 12.5 | "Processing a maliciously crafted tiff file may lead to arbitrary code execution" | https://support.apple.com/en-us/HT213345 |
| CVE-2022-3970 | ImageIO, Ventura 13.5 | Upstream libtiff `TIFFReadRGBATileExt` (getimage; **U** for 10.9.5) | https://support.apple.com/en-us/HT213843; https://nvd.nist.gov/vuln/detail/CVE-2022-3970 |
| CVE-2025-31251, CVE-2025-43539, CVE-2026-28956 | AppleJPEG | Not applicable: AppleJPEG is not present on 10.9 | https://support.apple.com/en-us/122716; https://support.apple.com/en-us/125886; https://support.apple.com/en-us/127115 |
| CVE-2025-43300 | ImageIO / RawCamera (DNG lossless JPEG), exploited in the wild | Outside these two libraries (RawCamera), but worth tracking for the RAW scope | https://support.apple.com/en-us/124927 |

Many later ImageIO entries say only "crafted image" and do not name a format; they are not listed here.

---

## 3. libTIFF (libtiff 4.0.4beta): CVE classification

Severity is the NVD CVSS base score. Every NVD link has the form `https://nvd.nist.gov/vuln/detail/<CVE>`; each row also links it. The full upstream list, 2004–2026 and about 276 IDs, is at https://security-tracker.debian.org/tracker/source-package/tiff.

### 3.1 Confirmed affects 10.9.5

All of these are **R**, in a codec or path compiled in and reachable through ImageIO's imports (`TIFFClientOpen` → `TIFFReadDirectory`, then `TIFFReadEncodedStrip`, `TIFFReadTile` or `TIFFReadScanline`). The upstream fix postdates 4.0.4beta (or NVD lists 4.0.4beta explicitly), Apple never named it for Mavericks, and the fix marker is missing from the binary where one exists.

| CVE | Component / bug | CVSS | Notes | Source |
|---|---|---|---|---|
| CVE-2015-8784 | `NeXTDecode` out-of-bounds write | 6.5 | Fix marker `Invalid data for scanline` absent; NeXT is compiled in | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2015-8784) |
| CVE-2016-10272 | `tif_next.c` heap overflow (WRITE of size 2048) | 7.8 | Fixed in 4.0.8 | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-10272) |
| CVE-2016-5314 (dup. CVE-2016-5875) | `PixarLogDecode` heap overflow; the report shows overwriting a function pointer | 8.8 | Fix markers absent. CVE-2016-5875 was rejected as a duplicate of CVE-2016-5314 | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-5314), [5875](https://nvd.nist.gov/vuln/detail/CVE-2016-5875) |
| CVE-2016-5317 | `PixarLogDecode` buffer overflow | 6.5 | | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-5317) |
| CVE-2018-8905 | `LZWDecodeCompat` heap out-of-bounds write (old-style LZW) | 8.8 | Fixed in 4.0.10 (2018-05-12); `_LZWDecodeCompat` is compiled in | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2018-8905) |
| CVE-2018-15209, CVE-2018-16335 | `ChopUpSingleUncompressedStrip` (tif_dirread) heap overflow | 8.8 | Runs during directory reading when strip chopping is enabled (the default) | [15209](https://nvd.nist.gov/vuln/detail/CVE-2018-15209), [16335](https://nvd.nist.gov/vuln/detail/CVE-2018-16335) |
| CVE-2016-9297, CVE-2016-9448 | `TIFFFetchNormalTag` out-of-bounds read / NULL dereference on C16/C32 ASCII tags | 7.5 | Fix marker absent | [9297](https://nvd.nist.gov/vuln/detail/CVE-2016-9297), [9448](https://nvd.nist.gov/vuln/detail/CVE-2016-9448) |
| CVE-2016-10269 | Heap over-read (tif_unix / tif_read) | 7.8 | NVD lists 4.0.4beta explicitly | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-10269) |
| CVE-2016-10270 | Heap over-read in tif_read.c | 7.8 | | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-10270) |
| CVE-2016-10266, CVE-2016-10267 | Divide-by-zero in tif_read.c and tif_ojpeg.c | 5.5 | DoS | [10266](https://nvd.nist.gov/vuln/detail/CVE-2016-10266), [10267](https://nvd.nist.gov/vuln/detail/CVE-2016-10267) |
| CVE-2015-8781, CVE-2015-8782, CVE-2015-8783 | tif_luv (SGILog) out-of-bounds writes and reads | 6.5 | In this build the writes hit `assert()` and abort (DoS); CVE-2015-8783 is an out-of-bounds read | [8781](https://nvd.nist.gov/vuln/detail/CVE-2015-8781), [8782](https://nvd.nist.gov/vuln/detail/CVE-2015-8782), [8783](https://nvd.nist.gov/vuln/detail/CVE-2015-8783) |
| CVE-2016-9535 | Predictor out-of-bounds write with unusual tile sizes | 9.8 | In this build the `assert()` fires and the process aborts (DoS). Apple fixed it only in 10.12.4 | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-9535) |
| CVE-2016-6223 | `TIFFReadRawStrip1` / `TIFFReadRawTile1` negative index (memory-mapped files) | 9.1 | Reachable only if ImageIO supplies map procedures | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-6223) |
| CVE-2017-7593 | `tif_rawdata` left uninitialized; memory disclosure | 5.5 | | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2017-7593) |
| CVE-2017-7597, CVE-2017-7598 | tif_dirread undefined behaviour (float range) and divide-by-zero | 7.8 | | [7597](https://nvd.nist.gov/vuln/detail/CVE-2017-7597), [7598](https://nvd.nist.gov/vuln/detail/CVE-2017-7598) |
| CVE-2017-7596, 7599, 7600, 7601, 7602 | Undefined behaviour (float/short/char conversions, shifts, signed overflow) in read code | 7.8 | Mostly crashes | [7596](https://nvd.nist.gov/vuln/detail/CVE-2017-7596), [7602](https://nvd.nist.gov/vuln/detail/CVE-2017-7602) |
| CVE-2017-9147 | `_TIFFVGetField` invalid read | 6.5 | | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2017-9147) |
| CVE-2018-5360 | "LibTIFF before 4.0.6 mishandles the reading of TIFF files" (heap over-read) | 8.8 | | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2018-5360) |
| CVE-2017-11613, CVE-2018-5784, CVE-2017-12944, CVE-2023-6277, CVE-2023-52355 | Memory or CPU exhaustion from crafted directories and strip counts | 6.5–7.5 | DoS | [11613](https://nvd.nist.gov/vuln/detail/CVE-2017-11613), [5784](https://nvd.nist.gov/vuln/detail/CVE-2018-5784), [6277](https://nvd.nist.gov/vuln/detail/CVE-2023-6277) |
| CVE-2017-9403, CVE-2017-9815, CVE-2017-9404, CVE-2017-7594 | Memory leaks in dirread and OJPEG | 5.5–6.5 | DoS | [9403](https://nvd.nist.gov/vuln/detail/CVE-2017-9403), [7594](https://nvd.nist.gov/vuln/detail/CVE-2017-7594) |
| CVE-2018-18661, CVE-2023-2731 | `LZWDecode` NULL dereference | 5.5–6.5 | DoS | [18661](https://nvd.nist.gov/vuln/detail/CVE-2018-18661), [2731](https://nvd.nist.gov/vuln/detail/CVE-2023-2731) |
| CVE-2022-0561, CVE-2022-0562, CVE-2022-0908 | NULL source pointer to `memcpy` in `TIFFFetchStripThing`, `TIFFReadDirectory`, `TIFFFetchNormalTag` | 5.5–7.7 | NVD says versions 3.9.0/4.0 to 4.3.0 | [0561](https://nvd.nist.gov/vuln/detail/CVE-2022-0561), [0562](https://nvd.nist.gov/vuln/detail/CVE-2022-0562), [0908](https://nvd.nist.gov/vuln/detail/CVE-2022-0908) |
| CVE-2019-14973 | `_TIFFCheckMalloc` overflow checks rely on undefined behaviour | 6.5 | Weakens every size check | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2019-14973) |
| CVE-2024-7006 | tif_dirinfo NULL dereference on allocation failure | 7.5 | DoS | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2024-7006) |

### 3.2 Possibly affects 10.9.5 (depends on how ImageIO calls libtiff, or the affected version is unclear)

| CVE | Bug | CVSS | Why uncertain | Source |
|---|---|---|---|---|
| CVE-2016-4631 | Talos: tiled TIFF heap overflow in ImageIO | High | **Does not match ImageIO-1052:** the vulnerable 10.11 routine allocates from clamped image dimensions and reads a full tile; 1052 allocates `TIFFTileSize()`, rejects a tile larger than its destination geometry, and copies clamped rows. Apple listed El Capitan only even in an update that covered Mavericks | https://talosintelligence.com/vulnerability_reports/TALOS-2016-0171 |
| CVE-2015-5758, 5781, 5782 | ImageIO TIFF code execution and uninitialized memory | High / Medium | Listed for Yosemite only while Mavericks was still supported | https://support.apple.com/en-us/103491 |
| CVE-2022-32897, CVE-2021-30662, CVE-2020-9876 | ImageIO TIFF memory corruption (Apple's own code) | High | It is unknown whether the vulnerable ImageIO code exists in 10.9 | https://support.apple.com/en-us/HT213345 ; https://www.zerodayinitiative.com/advisories/ZDI-21-891/ |
| CVE-2016-3632, CVE-2016-10095, CVE-2015-7554, CVE-2016-5318, CVE-2017-9147-class | `_TIFFVGetField` out-of-bounds writes or stack overflows for certain tags | 5.5–9.8 | Triggered when a caller asks `TIFFGetField` for specific tags. ImageIO does call `TIFFGetField(Defaulted)`, but which tags it requests is unknown | [3632](https://nvd.nist.gov/vuln/detail/CVE-2016-3632), [10095](https://nvd.nist.gov/vuln/detail/CVE-2016-10095), [7554](https://nvd.nist.gov/vuln/detail/CVE-2015-7554) |
| CVE-2016-8331 | Type confusion through the tag-extension mechanism | 8.1 | Requires the application to use tag extensions | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2016-8331) |
| CVE-2026-12912 | PixarLog decode heap overflow with `PIXARLOGDATAFMT_8BITABGR` | 7.3 | Depends on which data format ImageIO selects | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2026-12912) |
| CVE-2016-5315, CVE-2016-5322 | `setByteArray` out-of-bounds read | 5.5 | Reported through tools; the code is in the library | [5315](https://nvd.nist.gov/vuln/detail/CVE-2016-5315) |
| CVE-2022-22844, CVE-2020-19143, CVE-2020-19144, CVE-2020-18768, CVE-2023-30774 | `_TIFFmemcpy` / `TIFFVGetField` / InkNames overflows reported through tools | 5.5–6.5 | The library functions are shared with the read path | [22844](https://nvd.nist.gov/vuln/detail/CVE-2022-22844), [30774](https://nvd.nist.gov/vuln/detail/CVE-2023-30774) |
| CVE-2022-40090, CVE-2026-36849 | `TIFFReadDirectory` DoS; large SamplesPerPixel DoS | 6.5 / – | Version range not given | [40090](https://nvd.nist.gov/vuln/detail/CVE-2022-40090), https://security-tracker.debian.org/tracker/CVE-2026-36849 |

### 3.3 Present in the dylib but not reachable through ImageIO (U: `tif_getimage.c` / TIFFRGBAImage)

ImageIO does not import `TIFFReadRGBA*` (section 1.1). These would become reachable if anything ever called those exports, for example a replacement shim.

| CVE | Bug | CVSS | Source |
|---|---|---|---|
| CVE-2025-9900 | `TIFFReadRGBAImageOriented`: `raster+(rheight-img.height)*rwidth` write-what-where. The same unchecked line (with its upstream comment "XXX verify rwidth and rheight") is in 4.0.4beta's `tif_getimage.c` | 8.8 | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2025-9900), https://gitlab.com/libtiff/libtiff/-/issues/704 |
| CVE-2026-4775 | `putcontig8bitYCbCr44tile` signed overflow, heap out-of-bounds write | 7.8 | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2026-4775) |
| CVE-2019-17546, CVE-2020-35523 | getimage integer overflow, heap overflow | 8.8 / 7.8 | [17546](https://nvd.nist.gov/vuln/detail/CVE-2019-17546), [35523](https://nvd.nist.gov/vuln/detail/CVE-2020-35523) |
| CVE-2022-3970, CVE-2023-52356 | `TIFFReadRGBATileExt` integer overflow / heap overflow | 6.3 / 7.5 | [3970](https://nvd.nist.gov/vuln/detail/CVE-2022-3970), [52356](https://nvd.nist.gov/vuln/detail/CVE-2023-52356) |
| CVE-2015-8665, CVE-2015-8683, CVE-2017-7592 | TIFFRGBAImage out-of-bounds reads; `putagreytile` undefined behaviour | 5.5 / 7.8 | [8665](https://nvd.nist.gov/vuln/detail/CVE-2015-8665), [8683](https://nvd.nist.gov/vuln/detail/CVE-2015-8683), [7592](https://nvd.nist.gov/vuln/detail/CVE-2017-7592) |

### 3.4 Not applicable

- **T: tool-only bugs.** ImageIO ships no libtiff tools. These cover the large majority of libtiff CVEs, in tiffcp, tiffcrop, tiff2pdf, tiff2ps, tiff2rgba, tiff2bw, tiffsplit, tiffinfo, tiffdump, tiffset, tiffmedian, tiffdither, thumbnail, pal2rgb, rgb2ycbcr, raw2tiff, ppm2tiff, bmp2tiff, gif2tiff, fax2ps and tiffcmp. Examples:
  - [CVE-2016-3619](https://nvd.nist.gov/vuln/detail/CVE-2016-3619) through 3625, 3631, 3633, 3634, 3658, 3945, 3991, 3186, 5102
  - [CVE-2016-5652](https://nvd.nist.gov/vuln/detail/CVE-2016-5652), [CVE-2016-9453](https://nvd.nist.gov/vuln/detail/CVE-2016-9453), [CVE-2016-9532](https://nvd.nist.gov/vuln/detail/CVE-2016-9532), 9536–9540, 10092–10094, 10268, 10271
  - [CVE-2017-5225](https://nvd.nist.gov/vuln/detail/CVE-2017-5225), 5563, 9117, 9935, 11335, 17095, 17973, 18013
  - [CVE-2018-7456](https://nvd.nist.gov/vuln/detail/CVE-2018-7456), 10779, 10801, 12900, 17100, 17101, 17795, 19210
  - [CVE-2019-6128](https://nvd.nist.gov/vuln/detail/CVE-2019-6128), 7663, [CVE-2020-35524](https://nvd.nist.gov/vuln/detail/CVE-2020-35524), [CVE-2020-19131](https://nvd.nist.gov/vuln/detail/CVE-2020-19131)
  - every 2022–2023 tiffcrop and tiffcp CVE (CVE-2022-0865, 0891, 0907, 0909, 0924, 1056, 1210, 1354, 1355, 2056–2058, 2519–2521, 2867–2869, 2953, 3570, 3597–3599, 3626, 3627, 4645, 48281, 34526; CVE-2023-0795–0804, 1916, 25433–25435, 26965, 2908, 30086, 30775, 3164, 3316, 3576, 40745, 41175, 6228)
  - [CVE-2024-13978](https://nvd.nist.gov/vuln/detail/CVE-2024-13978), CVE-2025-8176, 8177, 8534, 8851, 8961, 9165, 61144, 61145, CVE-2026-18495, 52490, 52491, 52492.

  Also note that the [CVE-2016-5321](https://nvd.nist.gov/vuln/detail/CVE-2016-5321) and [CVE-2016-5323](https://nvd.nist.gov/vuln/detail/CVE-2016-5323) entries describe DumpMode and Fax3 bugs, but the upstream fix was in `tools/tiffcrop.c` (4.0.10 ChangeLog, 2016-07-11). Source: https://security-tracker.debian.org/tracker/source-package/tiff

- **Codec not compiled in:** JBIG ([CVE-2018-18557](https://nvd.nist.gov/vuln/detail/CVE-2018-18557), CVE-2017-9936, 9937), LZMA, WebP, ZSTD.
- **W: write/encode path only.** ImageIO encodes TIFF from images it already has in memory, so a crafted file never drives these: [CVE-2016-9533](https://nvd.nist.gov/vuln/detail/CVE-2016-9533) and [CVE-2016-3990](https://nvd.nist.gov/vuln/detail/CVE-2016-3990) (PixarLog `horizontalDifference`), [CVE-2016-9534](https://nvd.nist.gov/vuln/detail/CVE-2016-9534) (`TIFFFlushData1`), CVE-2014-8130, CVE-2016-10371, CVE-2017-7595, 10688, 13726, 13727, CVE-2018-10963, 17000, [CVE-2017-17942](https://nvd.nist.gov/vuln/detail/CVE-2017-17942), [CVE-2023-3618](https://nvd.nist.gov/vuln/detail/CVE-2023-3618) (Fax3Encode), [CVE-2023-26966](https://nvd.nist.gov/vuln/detail/CVE-2023-26966) (uv_encode).
- **Regressions in newer versions:** [CVE-2022-1622](https://nvd.nist.gov/vuln/detail/CVE-2022-1622) and 1623 (LZW in "master branch"), and CVE-2025-61143 (4.7.x tif_open).
- **Third-party consumers, not libtiff:** CVE-2017-5849 (netpbm), CVE-2017-14528 and CVE-2019-15141 (ImageMagick), CVE-2018-11555 and 11556 (lcms), CVE-2020-35654 and CVE-2021-25289 (Pillow), and the 2026 Pillow, libvips and OpenSlide entries.

### 3.5 Fixed on 10.9.5

- [CVE-2014-8127](https://nvd.nist.gov/vuln/detail/CVE-2014-8127), [8128](https://nvd.nist.gov/vuln/detail/CVE-2014-8128), [8129](https://nvd.nist.gov/vuln/detail/CVE-2014-8129), [8130](https://nvd.nist.gov/vuln/detail/CVE-2014-8130): shipped in SU 2015-005 (https://support.apple.com/en-us/103487). The library-side fixes appear in the 4.0.4beta ChangeLog (bugzilla 2484/2485/2487/2489/2493). The 2015-03-02 CVE-2014-8128 follow-up was in `tools/tiffdither.c` only.
- [CVE-2014-9655](https://nvd.nist.gov/vuln/detail/CVE-2014-9655) and [CVE-2015-1547](https://nvd.nist.gov/vuln/detail/CVE-2015-1547) are probably fixed. The 4.0.4beta ChangeLog contains the tif_next and `putcontig8bitYCbCr21tile` checks, but I did not confirm a one-to-one mapping.
- 2013 and older CVEs (CVE-2013-4231 and earlier, CVE-2012-4447 PixarLog, CVE-2012-2088 and others) were fixed before 4.0.3 or 4.0.4beta.
- CVE-2015-3703 is Apple's own TIFF fix, also in SU 2015-005.

---

## 4. libJPEG (IJG 6b): CVE classification

| CVE | Bug | Path | CVSS | Status on 10.9.5 | Source |
|---|---|---|---|---|---|
| CVE-2013-6629 | `get_sos` duplicate component IDs leave component buffers uninitialized; memory disclosure | R | 5.0 | **Fixed by Apple** in 10.9.2 / SU 2014-001. One preliminary local check agreed with that. I re-encoded a 4:4:4 baseline JPEG so its SOS listed component ID 1 three times; ImageIO (`sips`) decoded it byte-identically to the unmodified file on 3 of 3 runs. An unpatched 6b would leave two components undefined. I did not finish a run against reference 6b, so the Apple note is the primary evidence. | https://support.apple.com/en-us/103380 ; [NVD](https://nvd.nist.gov/vuln/detail/CVE-2013-6629) |
| CVE-2013-6630 | `get_dht` does not initialize every Huffman value; memory disclosure | R | 5.0 | **Possibly affected.** NVD names only libjpeg-turbo, but Debian patched libjpeg6b for it (6b1-3+deb7u1), so the 6b code is affected. Apple's 10.9.2 note names only CVE-2013-6629. | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2013-6630); https://security-tracker.debian.org/tracker/CVE-2013-6630 ; http://packetstormsecurity.com/files/123989/IJG-jpeg6b-libjpeg-turbo-Uninitialized-Memory.html |
| CVE-2014-1319 | ImageIO JPEG buffer overflow (Apple code) | R | High | **Fixed by Apple** in SU 2014-002 / 10.9.3 | https://support.apple.com/en-us/103382 |
| **CVE-2017-2432** | ImageIO: crafted JPEG leads to arbitrary code execution | R | High | **Confirmed affects 10.9.5 with high likelihood.** Apple fixed it for Sierra, El Capitan and Yosemite 10.10.5, but not Mavericks, which was end-of-life. I cannot tell whether the bug is in libJPEG or in ImageIO's own JPEG code. | https://support.apple.com/en-us/103447 |
| CVE-2016-4673, CVE-2016-4681 | CoreGraphics / Core Image: crafted JPEG leads to code execution | R | High | **Possibly.** These are in CoreGraphics and Core Image, outside libJPEG. Never fixed on Mavericks. | https://support.apple.com/en-us/HT207275 |
| CVE-2020-3827, CVE-2020-9887 | "Image Processing" JPEG | R | High | **Possibly / unlikely.** Project Zero places CVE-2020-3827 in a newer optimized JPEG parser | https://support.apple.com/en-us/HT210919 ; https://support.apple.com/en-us/HT211289 |
| CVE-2020-14152 | `jpeg_mem_available` ignores `max_memory_to_use` (jmemnobs), so memory use is unbounded | R (DoS) | 7.1 | **Possibly** (DoS only). Depends on which memory backend Apple uses. 6b also has no limit on progressive scans, so CPU and memory "decompression bombs" apply (compare the turbo bug [CVE-2019-13960](https://nvd.nist.gov/vuln/detail/CVE-2019-13960)). | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2020-14152) |
| CVE-2018-11212 | `alloc_sarray` divide-by-zero | Mainly T (cjpeg with zero width) | 6.5 | **Not applicable / low.** The decoder rejects zero dimensions (`JERR_EMPTY_IMAGE`) | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2018-11212) |
| CVE-2018-11213, 11214, 11813, CVE-2016-3616 | rdppm.c / rdtarga.c / cjpeg | T | 6.5–8.8 | Not applicable (no tools shipped) | [11213](https://nvd.nist.gov/vuln/detail/CVE-2018-11213), [3616](https://nvd.nist.gov/vuln/detail/CVE-2016-3616) |
| CVE-2020-14153 | jdhuff out-of-bounds read | R | 7.1 | Not applicable: NVD says versions 8 to 9c | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2020-14153) |
| CVE-2018-10126 | `jpeg_fdct_16x16` NULL dereference | W | 6.5 | Not applicable: that DCT exists only in 9.x | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2018-10126) |
| CVE-2017-15232 | jdpostct/jquant1 NULL dereference | R | 6.5 | Not applicable: Debian marks libjpeg6b "vulnerable code not present" | https://security-tracker.debian.org/tracker/CVE-2017-15232 |
| libjpeg-turbo-only CVEs: CVE-2012-2806 (6b checks the component count), CVE-2014-9092, CVE-2018-1152, 14498, 19664, 20330, CVE-2020-13790, 17541, 35538, CVE-2021-29390, 46822, 20205, 37972, CVE-2023-2804 | turbo SIMD, turbojpeg API, 12-bit, or tool code | – | – | Not applicable | https://security-tracker.debian.org/tracker/source-package/libjpeg6b |
| Thomas Richter "libjpeg" (JPEG XT) CVE-2021-39514…39520, CVE-2022-31620, 31796, 32201, 32202, 32978, 35166, 37768–37770, CVE-2023-37836, 37837 | A different codebase | – | – | Not applicable | [NVD](https://nvd.nist.gov/vuln/detail/CVE-2021-39518) |
| Apple-only additions `vec_jpeg_idct_islow`, `switch_color_deconverter` | Not public | R | ? | Unknown. Apple-modified code with no public audit history | local `nm` |

The libjpeg6b CVE list is short because IJG 6b had almost no fuzzing-era CVE assignment. Most 2013–2023 JPEG decoder bugs were filed against libjpeg-turbo, and for many of them the inherited 6b code was never re-checked. The Debian libjpeg6b tracker lists only CVE-2013-6629, CVE-2013-6630, CVE-2017-15232 (not affected) and CVE-2016-3616 (https://security-tracker.debian.org/tracker/source-package/libjpeg6b). A short public CVE list is therefore not evidence that 6b is safe.

---

## 5. Recommendations

**libTIFF.dylib: replace.** The shipped library is a January 2015 pre-release snapshot, 4.0.4beta. It is older than the "4.0.4" Apple claims in HT204942: none of the 11 strings introduced by 4.0.4 final are present. None of the error strings added by the 2015–2018 upstream security fixes are present either. Mavericks never received Apple's own LibTIFF 4.0.7 update (CVE-2016-9533 and 9535, 10.12.4 only).

Several unfixed bugs are reachable from a crafted file through the exact API ImageIO imports:
- heap out-of-bounds writes in NeXT (CVE-2015-8784, CVE-2016-10272)
- heap out-of-bounds writes in PixarLog (CVE-2016-5314)
- old-style LZW (CVE-2018-8905)
- strip chopping during directory reading (CVE-2018-15209, CVE-2018-16335)
- many directory-parsing out-of-bounds reads and DoS bugs

The public CVE-2016-4631 tiled-TIFF mechanism does not match ImageIO-1052's allocation and copy
path. Later unattributed ImageIO TIFF fixes such as CVE-2022-32897 may still apply. Mitigations if
you cannot replace the codec immediately:
- assert() being compiled in turns the predictor and LogLuv bugs into crashes, not memory corruption.
- ImageIO does not call the RGBA helpers, so the `tif_getimage.c` bugs (CVE-2025-9900 and others) are not reachable.

Recommended action:
- Replace with current libtiff 4.7.x, built with only the codecs ImageIO needs. Consider dropping NeXT, ThunderScan, PixarLog, SGILog and OJPEG, or gating them.
- Keep the `__cg_` export names and the Apple-only `TIFFLZWFreeDecodeTable` so ImageIO still links.

**libJPEG.dylib: replace.** The known IJG 6b CVE list is short. CVE-2013-6629 is fixed by Apple; CVE-2013-6630 is probably unfixed but is an information leak. The library is still a 1998 codebase with no upstream maintenance and no fuzzing-era hardening:
- no scan or memory limits
- the uninitialized-Huffman issue
- unaudited Apple-specific IDCT and color-conversion code

The decisive point is Apple's own CVE-2017-2432: "crafted JPEG may lead to arbitrary code execution". Apple fixed it for Yosemite 10.10.5 but never for Mavericks, so a known code-execution JPEG bug almost certainly remains on 10.9.5. It may sit in libJPEG or in ImageIO's JPEG glue; in the second case replacing libJPEG alone will not close it.

Recommended action:
- Replace with libjpeg-turbo 3.x (or IJG 9f), built with the 6b ABI and exported as `__cg_jpeg_*`.
- Keep `jpeg_read_raw_data`, `jpeg_save_markers`, `jpeg_simple_progression` and the encoder entry points.
- Give the Apple `vec_jpeg_idct_islow` / `switch_color_deconverter` entry points equivalents if anything imports them. `nm -u ImageIO` shows ImageIO does not.
- libTIFF's tif_jpeg and tif_ojpeg also link this library, so the two replacements should be built and tested together.
- Add a scan-count limit and a `max_memory_to_use` limit against decompression bombs.
