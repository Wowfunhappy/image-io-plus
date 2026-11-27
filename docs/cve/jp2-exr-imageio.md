# CVE research: libJP2 (Kakadu), libOpenEXR (OpenEXR 1.7.0), and ImageIO-internal parsers on OS X 10.9.5

Target: Mac OS X 10.9.5 Mavericks, build 13F1911, ImageIO-1052
Threat model: an untrusted image from the internet is opened in Preview, Safari, QuickLook or Finder thumbnails. The goal is to prevent memory corruption and arbitrary code execution.
Research date: 2026-11-26

Confidence markers: **[confirmed]** means a primary source (Apple bulletin, NVD, vendor, or the researcher) states it directly. **[inferred]** means it is my deduction from file names, feature history, or timing. **[uncertain]** means the attribution is plausible but not established.

---

## 0. Baseline: what Mavericks received, and when it stopped

* **Last Mavericks security update.** This was Security Update 2016-004, released 18 July 2016 alongside OS X El Capitan 10.11.6. It "brings a few select patches from the 10.11.5 El Capitan release" to Mavericks and Yosemite. **[confirmed]** Sources: https://support.apple.com/en-me/103526 and https://tidbits.com/watchlist/security-update-2016-004-mavericks-and-yosemite/ . Local `sw_vers` on this machine reports 10.9.5, build 13F1911.
* **Image fixes in that update that included Mavericks.** These were CoreGraphics CVE-2016-4637 (BMP, Talos) and ImageIO CVE-2016-4629 and CVE-2016-4630 (Talos). **[confirmed]** Source: https://support.apple.com/en-me/103526
* **Image fixes in the same update that did not include Mavericks.** These were El Capitan-only:
  * ImageIO CVE-2016-4631 (Talos tiled TIFF, TALOS-2016-0171), CVE-2016-4632 (DoS) and CVE-2016-7705.
  * QuickTime image fixes: CVE-2016-4598 (image), CVE-2016-4599 (PSD), CVE-2016-4601 (SGI), and CVE-2016-4596, 4597, 4600 and 4602 (FlashPix).

  So Mavericks was already behind on image parsing in July 2016. **[confirmed]** Sources: https://support.apple.com/en-me/103526 and https://talosintelligence.com/vulnerability_reports/TALOS-2016-0171
* **Rule used in this report.** Mavericks never received a fix published after 18 July 2016. Some later fixes went to Yosemite or El Capitan only, as Security Update 2016-005 and later, and those also skipped Mavericks. The macOS Sierra 10.12 bulletin (20 Sept 2016) has no Mavericks "Available for" line: its only ImageIO entry is CVE-2016-4682 (SGI out-of-bounds read), listed as "OS X Lion v10.7.5 and later", which means "upgrade to Sierra". **[confirmed]** Source: https://support.apple.com/103424
* **Apple stopped naming the file format around 2015.** Since then most ImageIO bulletin entries say only "processing a maliciously crafted image". The format is usually known only from ZDI titles, Project Zero or Talos reports, or later patch diffing. Many ImageIO CVEs therefore stay "unspecified", and any of them could be in JP2, EXR or an internal parser. **[inferred]**

### How 10.9.5 ImageIO is assembled (local inspection, read-only)

* **Codecs that ImageIO links directly (LC_LOAD_DYLIB).** `otool -L ImageIO` shows `Resources/libJPEG.dylib`, `libTIFF.dylib`, `libPng.dylib`, `libGIF.dylib`, `libJP2.dylib` and `libRadiance.dylib`.
* **libOpenEXR.dylib is loaded lazily.** It is not an LC_LOAD_DYLIB. The string `libOpenEXR.dylib` appears in ImageIO, which means it is loaded with dlopen.
* **Camera RAW** is loaded lazily from `/System/Library/CoreServices/RawCamera.bundle` ("ImageIO spent %.2fms loading RawCamera.bundle").
* **Plug-in entry points in the ImageIO binary itself** include `_CGImagePluginInit{BMP,FPX,ICNS,JP2,JP2Thumb,MPO,MPOThumb,OpenEXR,PICT,PNTG,PSD,QTIF,SGI,TGA,ThumbPSD,XBM}`, `_CGImagePluginIdentify{BMP,CUR,FPX,ICNS,JP2,MPO,OpenEXR,PICT,PNTG,PSD,QTIF,SGI,TGA,XBM}`, `ICO_data_compare`, `PackBits`, `ExamineMPOFile`, and the Adobe XMP toolkit (`PSD_MetaHandler`, `TIFF_Manager`, `IPTC_Manager`, `PhotoDataUtils::Import*`).
* **Consequence.** The BMP, ICO/CUR, ICNS, PICT, PNTG (MacPaint), PSD, QTIF, SGI, TGA, XBM, MPO and FPX decoders run inside ImageIO, not in a replaceable codec dylib. So do the JP2 and EXR glue code, and the EXIF/IPTC/XMP metadata parsers used by JPEG, TIFF, PSD and PNG. Replacing the codec dylibs does not touch any of this.

---

## 1. libJP2.dylib (Kakadu-based JPEG 2000)

### 1.1 What is inside

**Source tree.** Local `strings` shows source paths `/SourceCache/ImageIO/ImageIO-1052/libJP2-5.1/...`:

* `coresys/kernels/kernels.cpp`, `coresys/transform/{synthesis,analysis,multi_transform}.cpp`, `coresys/compressed/{codestream,blocks}.cpp`, `coresys/coding/{block_decoder,mq_decoder,decoder}.cpp`, `coresys/roi/roi.cpp`, `coresys/threads/kdu_threads.cpp` and `coresys/parameters/params.cpp`.
* `apps/jp2/{jp2,jpx,mj2}.cpp` and `apps/support/{kdu_region_decompressor,kdu_region_compositor}.cpp`.
* Apple glue in `JP2LibDecompress.cpp` and `JP2LibCompress.cpp`.

**Kakadu version.** The "5.1" in the directory name, together with `kdu_thread_env` and multi-threading support, is consistent with Kakadu v5.1. Kakadu 5.1 was the first version with multi-threaded processing (`-num_threads`) and was in use by mid-2006. Sources: https://trac.osgeo.org/gdal/ticket/1249 and https://lists.osgeo.org/pipermail/gdal-dev/2006-June/009360.html . **[inferred / uncertain]** Apple could have numbered its own fork independently.

**JPEG 2000 Part-2 support is compiled in.** The parameter classes `atk_params`, `ads_params`, `dfs_params` and `mct_params` are present, along with help text for `ATK` / `Kreversible` / `Kcoeffs` and multi-component transforms. **[confirmed locally]** This matters because the public Kakadu CVEs below are in the ATK / kernel code.

**JPX and Motion JPEG 2000 box parsers are compiled in.** These are `jpx_source`, `mj2_video_source`, the fragment-list (`flst`) and data-reference (`dtbl`) boxes, and the compositing layers. **[confirmed locally]**

**Reachability.** JP2 is reached through ImageIO by file type (`.jp2`, `.jpx`, `.j2k`, `.jpf`). It is also reached through **JPXDecode streams inside PDFs** rendered by CoreGraphics, which call into the ImageIO JPEG 2000 decoder. Apple fixed "JPEG2000 encoded data in PDF files" in ImageIO as CVE-2013-1026, in 10.8.5. **[confirmed]** Source: https://support.apple.com/en-us/HT5880 . So libJP2 is reachable from Safari, Preview and QuickLook through both images and PDFs.

**Prior local evidence of fragility.** A 2016-era write-up found an infinite loop in `jp2_input_box::read_box_header` / `j2_icc_profile_init` in OS X 10.11's libJP2.dylib, a denial of service in Safari WebContent and qlmanage. It identified the library as Kakadu, with no CVE recorded. Source: https://bwry.github.io/OSX10.11-ImageIO-DoS-Root-Cause-Analysis/

### 1.2 Apple CVEs that name JPEG 2000 / JP2

| CVE | Description | Component | Read path | Fixed in | Mavericks? | Source |
|---|---|---|---|---|---|---|
| CVE-2006-4391 | Buffer overflow, malformed JPEG2000 image | ImageIO | yes | Security Update 2006-006 (10.4.x) | n/a (predates 10.9; fix inherited) | https://nvd.nist.gov/vuln/detail/CVE-2006-4391 , https://kb.cert.org/vuls/id/546772 |
| CVE-2008-1574 | Integer overflow leading to heap overflow, crafted JPEG2000 | ImageIO | yes | Mac OS X 10.5.3 | inherited | https://nvd.nist.gov/vuln/detail/CVE-2008-1574 |
| CVE-2010-0505 | Heap overflow, crafted JP2, in the `CGImageReadGetBytesAtOffset` calculation (ImageIO glue, not Kakadu) | ImageIO | yes | 10.6.3 / SecUpd 2010-002 | inherited | https://nvd.nist.gov/vuln/detail/CVE-2010-0505 , https://www.zerodayinitiative.com/advisories/ZDI-10-058 |
| CVE-2011-0205 | Heap overflow, crafted JPEG2000 | ImageIO | yes | 10.6.8 | inherited | https://nvd.nist.gov/vuln/detail/CVE-2011-0205 |
| CVE-2013-1026 | Buffer overflow, JPEG2000 data in PDF (Felix Gröbert) | ImageIO | yes (PDF JPX) | 10.8.5 / SecUpd 2013-004 | inherited (10.9.0 shipped later) **[inferred]** | https://support.apple.com/en-us/HT5880 , https://nvd.nist.gov/vuln/detail/CVE-2013-1026 |
| CVE-2014-1275 | Buffer overflow, JPEG2000 data in PDF | ImageIO (iOS 7.1, Apple TV 6.1) | yes | iOS 7.1, March 2014. No OS X bulletin lists it. | **[uncertain]**. It is probably the iOS counterpart of CVE-2013-1026, already fixed on OS X. | https://nvd.nist.gov/vuln/detail/CVE-2014-1275 |
| **CVE-2024-23257** | JP2 parsing, **uninitialized pointer** access, info leak (ZDI-24-283, ZDI-CAN-22250, Junsung Lee) | ImageIO "JP2 Image Parsing" | yes | macOS 14.4, 13.6.5, 12.7.4; iOS 16.7.6 (March 2024) | **No** | https://zerodayinitiative.com/advisories/ZDI-24-283 , https://support.apple.com/en-us/HT214084 , https://nvd.nist.gov/vuln/detail/CVE-2024-23257 |
| **CVE-2024-44176** | JP2 parsing, **out-of-bounds write**, RCE (ZDI-24-1283, ZDI-CAN-24570, "wac"/dw0r of ZeroPointer Lab). Apple calls it "out-of-bounds access... denial-of-service". | ImageIO "JP2 File Parsing" | yes | macOS 15, 14.7, 13.7; iOS 17.7 and 18 (Sept 2024) | **No** | https://www.zerodayinitiative.com/advisories/ZDI-24-1283/ , https://support.apple.com/en-us/121238 , https://nvd.nist.gov/vuln/detail/CVE-2024-44176 |
| **CVE-2024-44215** | JP2 parsing, **out-of-bounds read**, info leak (ZDI-24-1443, ZDI-CAN-23979, Junsung Lee) | ImageIO "JP2 Image Parsing" | yes | macOS 15.1, 14.7.1, 13.7.1; iOS 17.7.1 and 18.1 (Oct 2024) | **No** | https://www.zerodayinitiative.com/advisories/ZDI-24-1443/ , https://support.apple.com/en-us/121564 , https://nvd.nist.gov/vuln/detail/CVE-2024-44215 |

QuickTime also had its own JPEG2000 / JP2 bugs (CVE-2009-0957, CVE-2010-3787, CVE-2010-3788, CVE-2011-0186, CVE-2011-3250, CVE-2012-0661). All were fixed before 10.9 and are listed only for completeness. Sources: https://nvd.nist.gov/vuln/detail/CVE-2010-3787 and https://nvd.nist.gov/vuln/detail/CVE-2012-0661

**Notes on the 2024 JP2 bugs.**

* ZDI and Apple do not say whether these bugs are in the Kakadu core (libJP2.dylib) or in ImageIO's JP2 reader glue (`IIO_Reader_JP2` / `_CGImagePluginInitJP2`). Project Zero's 2020 write-up confirms that modern ImageIO still has a JP2 reader backed by `libJP2.dylib`, so this lineage is still in use. Source: https://projectzero.google/2020/04/fuzzing-imageio.html . It cannot be confirmed without diffing whether the 2006-era Kakadu in Mavericks contains the same flaws. **[uncertain]** Either way, Mavericks has received **zero** JP2 fixes after July 2016.
* From 2016 to 2023 Apple published roughly a hundred unattributed "maliciously crafted image" ImageIO CVEs (see section 3). Some of them may be JP2 bugs. **[uncertain]**

### 1.3 Public Kakadu SDK vulnerabilities (non-Apple)

| CVE | Description | Code location | Present in Mavericks libJP2? | Fix | Source |
|---|---|---|---|---|---|
| CVE-2007-4391 | Heap overflow from a JPEG2000 length field (Kakadu `kdu_v32m.dll` in Yahoo! Messenger) | Kakadu (version unstated) | **[uncertain]**. Kakadu of the same generation; the vulnerable function is not public. | Vendor fix in later Kakadu builds | https://nvd.nist.gov/vuln/detail/CVE-2007-4391 |
| CVE-2017-2811 | OOB write. Unknown/Part-2 marker 0xFF79 (**ATK**) size drives `kdu_kernels::enlarge_work_buffers`, then `get_bibo_gains` writes out of bounds (Kakadu 7.9; Talos tested it on OS X) | `coresys/kernels` (`kdu_kernels`), reached from `kd_tile::initialize` | **[inferred: plausibly]**. The ATK parameter support and `kernels.cpp` are present in libJP2-5.1. The exact code differs by version. | Kakadu post-7.9 (vendor-only) | https://talosintelligence.com/vulnerability_reports/TALOS-2017-0308 , https://nvd.nist.gov/vuln/detail/CVE-2017-2811 |
| CVE-2017-2812 | OOB write in `kdu_buffered_expand`. The SIZ-derived size is not validated, giving a too-small buffer (Kakadu 7.9) | Region decompressor / sample conversion (`kdu_region_decompressor`, `kd_supp_simd`) | **[uncertain]**. `kdu_region_decompressor.cpp` is present, but the SIMD path is newer. | Kakadu post-7.9 | https://talosintelligence.com/vulnerability_reports/TALOS-2017-0309 , https://nvd.nist.gov/vuln/detail/CVE-2017-2812 |
| CVE-2019-5144 | Heap underflow/overflow in `derive_taps_and_gains` from a crafted **ATK marker** (Kakadu 7.10.2, TALOS-2019-0933) | `coresys/kernels` | **[inferred: plausibly]**. Same subsystem as CVE-2017-2811. | Kakadu update (per Talos, coordinated) | https://talosintelligence.com/vulnerability_reports/TALOS-2019-0933 , https://nvd.nist.gov/vuln/detail/CVE-2019-5144 , https://blog.talosintelligence.com/vulnerability-spotlight-kakadu-software/ |
| CVE-2023-6562 | JPX fragment-list (`flst`) box with data references gives local/remote file exfiltration (Kakadu 7.9, server-side reflection scenario) | `jpx.cpp` (fragment lists, `dtbl`) | **[inferred]** The code is present (flst/dtbl strings). Exploitability inside ImageIO depends on whether Apple's glue opens external data references (**[uncertain]**, probably not). It is information disclosure, not RCE. | Kakadu update | https://nvd.nist.gov/vuln/detail/CVE-2023-6562 |

**Bottom line for libJP2.**

* The library is a closed, roughly 2006-vintage Kakadu (v5.x) with the full Part-2, JPX and MJ2 parsing surface compiled in.
* Apple has fixed at least three JP2 parsing bugs since 2024 (one an OOB write), and Mavericks never received any of them.
* Public Kakadu bugs from 2017 and 2019 hit the ATK kernel code, which is present in this build.
* The library cannot be patched in source. **It must be replaced** with a maintained decoder (OpenJPEG 2.5.x, or Grok), or the JP2 plug-in must be disabled. JPXDecode in PDFs must also be covered, because CoreGraphics reaches the same decoder.

---

## 2. libOpenEXR.dylib (OpenEXR 1.7.0 / IlmBase 1.0.2)

### 2.1 Method

**How "present in 1.7.0" was decided.** We checked each upstream fix against the actual 1.7.0 sources. The comparison tree is `OpenEXR/IlmImf/*.cpp` at upstream tag `OPENEXR_1_7_0` (https://github.com/AcademySoftwareFoundation/openexr/tree/OPENEXR_1_7_0), not a file-name guess.

**What the 1.7.0 tree does not have.** It has no `ImfRle.cpp`, `ImfZip.cpp`, `ImfFastHuf.cpp`, `ImfOptimizedPixelReading.h`, `ImfDwaCompressor`, `ImfDeep*`, `ImfMultiPart*`, `ImfCompositeDeepScanLine`, `ImfIDManifest`, OpenEXRUtil, OpenEXRCore (the C library from 3.x) or HTJ2K. RLE decoding lives inside `ImfRleCompressor.cpp` and zip decoding inside `ImfZipCompressor.cpp`.

**What the 1.7.0 tree does have.** `ImfHuf.cpp`, `ImfPizCompressor.cpp`, `ImfB44Compressor.cpp`, `ImfPxr24Compressor.cpp`, `ImfTileOffsets.cpp`, `ImfTiledMisc.cpp`, `ImfMisc.cpp`, `ImfMultiView.cpp`, `ImfChromaticities.cpp` and `ImfRgbaYca.cpp`.

**Master lists used.** https://github.com/AcademySoftwareFoundation/openexr/blob/main/SECURITY.md , https://github.com/AcademySoftwareFoundation/openexr/blob/main/CHANGES.md and the GHSA list at https://github.com/AcademySoftwareFoundation/openexr/security/advisories .

**Important.** Every upstream OpenEXR CVE from 2017 onward was published after Mavericks' last update (July 2016). **None of the rows marked "Yes" below are fixed on 10.9.5.** 1.7.0 itself already contained the fixes for CVE-2009-1720, CVE-2009-1721 and CVE-2009-1722 (https://nvd.nist.gov/vuln/detail/CVE-2009-1720).

### 2.2 Upstream CVEs: reachability in 1.7.0 (read path)

**A. Present in 1.7.0 and reachable when decoding. Memory-safety impact.**

| CVE | Description | File / function | Present in 1.7.0 | Fixed upstream | Source |
|---|---|---|---|---|---|
| CVE-2017-9110 | Invalid read in Huffman decode | `ImfHuf.cpp` `hufDecode` (`getCode` lacks the `out-1 < ob` check; PIZ lacks `length > inSize`) | **Yes** | 2.2.1 (PR #233) | https://nvd.nist.gov/vuln/detail/CVE-2017-9110 , https://github.com/openexr/openexr/pull/233 |
| CVE-2017-9112 | Invalid read in Huffman bit reader | `ImfHuf.cpp` `getBits` | **Yes** | 2.2.1 | https://nvd.nist.gov/vuln/detail/CVE-2017-9112 |
| CVE-2017-12596 | Heap over-read in Huffman decode | `ImfHuf.cpp` `hufDecode` | **Yes** | 2.3.0 | https://nvd.nist.gov/vuln/detail/CVE-2017-12596 |
| CVE-2017-9113 | 1-byte invalid write | `ImfInputFile.cpp` `bufferedReadPixels` (fixed through PIZ/Pxr24 bounds checks) | **Likely** | 2.2.1 | https://nvd.nist.gov/vuln/detail/CVE-2017-9113 |
| CVE-2017-9115 | 2-byte invalid write (symptom in `half::operator=`) | Root cause is PIZ/Pxr24 data-window bounds; 1.7.0 does not clamp `range.min` | **[uncertain]** | 2.2.1 | https://nvd.nist.gov/vuln/detail/CVE-2017-9115 |
| CVE-2020-11760 | OOB read in RLE decode (Project Zero) | `rleUncompress`; the 1.7.0 literal-copy loop never checks `inLength` | **Yes** | 2.4.1 | https://nvd.nist.gov/vuln/detail/CVE-2020-11760 |
| CVE-2020-11764 | Heap OOB write of pixel data (Project Zero) | `ImfMisc.cpp` `copyIntoFrameBuffer`; `bytesPerLineTable` uses `int` | **Likely** | 2.4.1 | https://nvd.nist.gov/vuln/detail/CVE-2020-11764 |
| CVE-2020-11763 | `std::vector` OOB read and write (Project Zero) | `ImfTileOffsets.cpp` | **Likely [uncertain]** | 2.4.1 | https://nvd.nist.gov/vuln/detail/CVE-2020-11763 |
| CVE-2020-11761 | OOB read in Huffman decode (Project Zero) | `FastHufDecoder::refill`, which is not in 1.7. The same batch hardened `hufUncompress` (`nCompressed < 20`), and 1.7.0 lacks that check. | **Analog [uncertain]** | 2.4.1 | https://nvd.nist.gov/vuln/detail/CVE-2020-11761 |
| CVE-2021-3605 | Heap OOB read in RLE decode | `rleUncompress` | **Yes** | 3.0.5 (PR #1036) | https://nvd.nist.gov/vuln/detail/CVE-2021-3605 |
| CVE-2021-20300 | Integer overflow in `hufUncompress` nBits check | `ImfHuf.cpp` | **Yes** | 2.5.4 (PR #836) | https://nvd.nist.gov/vuln/detail/CVE-2021-20300 |
| CVE-2021-20303 | Integer overflow leading to heap write | `ImfTiledMisc.cpp` `dataWindowForTile` | **Yes** | 2.5.4 (PR #831) | https://nvd.nist.gov/vuln/detail/CVE-2021-20303 |
| CVE-2021-3475 | Integer overflow | `ImfTiledMisc.cpp` `calculateNumTiles` | **Yes** | 2.4.3 / 2.5.4 (PR #825) | https://nvd.nist.gov/vuln/detail/CVE-2021-3475 |
| CVE-2026-34588 (analog) | PIZ signed 32-bit overflow in the wavelet pointer (the upstream bug is in Core C) | 1.7.0 `PizCompressor::uncompress` does `tmpBufferEnd += cd.nx*cd.ny*cd.size` in `int` | **Analog [uncertain]** | 3.2.7 / 3.3.9 / 3.4.9 | https://github.com/AcademySoftwareFoundation/openexr/security/advisories/GHSA-588r-cr5c-w6hf |
| CVE-2026-59186 | Heap OOB write on large tiles, **32-bit builds only** | `TiledRgbaInputFile` / `Array2D` (affects "2.x"); the class is in 1.7.0 | **[uncertain]**. Relevant only to an i386 host process. | 3.2.11 / 3.3.13 / 3.4.14 | https://github.com/AcademySoftwareFoundation/openexr/security/advisories/GHSA-f667-c4wm-c8gq |

**B. Present in 1.7.0 and reachable. Undefined behaviour, denial of service or resource exhaustion (lower impact).**

| CVE | Description | Present | Fixed | Source |
|---|---|---|---|---|
| CVE-2021-20304 | Undefined shift in `hufDecode` | Yes | 2.5.4 (PR #849) | https://nvd.nist.gov/vuln/detail/CVE-2021-20304 |
| CVE-2021-3476 | Undefined shift in B44 `unpack14` | Yes | 2.4.3 / 2.5.4 | https://nvd.nist.gov/vuln/detail/CVE-2021-3476 |
| CVE-2021-20298 | Memory exhaustion from the B44 temporary buffer | Yes | 2.5.4 | https://nvd.nist.gov/vuln/detail/CVE-2021-20298 |
| CVE-2021-3478 | OOM from huge data window (scanline) | Likely | 2.4.3 / 2.5.4 | https://nvd.nist.gov/vuln/detail/CVE-2021-3478 |
| CVE-2021-3479 | OOM, tiled file read through the scanline API | Likely | 2.4.3 / 2.5.4 | https://nvd.nist.gov/vuln/detail/CVE-2021-3479 |
| CVE-2017-14988 | Huge allocation from attribute size (`Header::readFrom`), disputed by upstream | Yes | no dedicated fix | https://nvd.nist.gov/vuln/detail/CVE-2017-14988 |
| CVE-2021-3941 | Divide-by-zero in `RGBtoXYZ` via luminance/chroma `RgbaInputFile`. On x86 floats this gives inf/NaN, not a trap. | Yes | 3.1.2 | https://nvd.nist.gov/vuln/detail/CVE-2021-3941 |
| CVE-2021-20302 | FPE in `precalculateTileInfo` | Likely not reachable: the 1.7.0 sanity check rejects tile size ≤ 0 | 2.5.4 | https://nvd.nist.gov/vuln/detail/CVE-2021-20302 |
| CVE-2026-61555 | Crash on an empty `multiView` attribute. 1.7.0 `viewFromChannelName` indexes `multiView[0]`. | Code present. Reachable only if ImageIO calls the multi-view helpers. **[uncertain]** | 3.2.11 / 3.3.13 / 3.4.14 | https://nvd.nist.gov/vuln/detail/CVE-2026-61555 |

**C. Not in 1.7.0: the code arrived later, or the bug is not on the read path.**

* **SSE, FastHuf and Zip helpers (2.x):**
  * CVE-2017-9111 (`storeSSE`), CVE-2017-9114 (`FastHuf refill`), CVE-2017-9116 (`ImfZip`; **[uncertain]**, the fix was via DWA).
  * CVE-2020-11758 (`ImfOptimizedPixelReading`) and CVE-2021-3474 (FastHuf).
  * Sources: https://nvd.nist.gov/vuln/detail/CVE-2017-9111 , https://nvd.nist.gov/vuln/detail/CVE-2017-9114 , https://nvd.nist.gov/vuln/detail/CVE-2017-9116 , https://nvd.nist.gov/vuln/detail/CVE-2020-11758 , https://nvd.nist.gov/vuln/detail/CVE-2021-3474
* **DWAA/DWAB (2.2+):**
  * CVE-2020-11762 and CVE-2020-11765 (both Project Zero), CVE-2021-20296, CVE-2021-23215 and CVE-2021-26260.
  * CVE-2025-48072 and CVE-2025-59731, 59732, 59733.
  * CVE-2026-34379, 34589, 40244, 40250 and 59982.
  * Sources: https://nvd.nist.gov/vuln/detail/CVE-2020-11762 , https://nvd.nist.gov/vuln/detail/CVE-2021-23215 , https://nvd.nist.gov/vuln/detail/CVE-2025-59731
* **Deep data / CompositeDeepScanLine (2.0+):**
  * CVE-2020-11759 (Project Zero), CVE-2020-15305, CVE-2021-3477, CVE-2021-3598 and CVE-2021-3933 (a deep variant; the non-deep `int` overflow is the 11764 analog).
  * CVE-2021-26945, CVE-2021-45942, **CVE-2023-5841**, CVE-2025-48071 and CVE-2026-27622.
  * Sources: https://nvd.nist.gov/vuln/detail/CVE-2023-5841 , https://nvd.nist.gov/vuln/detail/CVE-2021-45942
* **Multipart / chunkCount (2.0+):** CVE-2020-15306, CVE-2020-16587 and CVE-2021-20299. Source: https://nvd.nist.gov/vuln/detail/CVE-2020-16587
* **2.x/3.x reader internals:** CVE-2020-15304 (TiledInputFile cleanup, **[uncertain]**) and CVE-2021-23169 (fix mostly harness plus DeepTiled, **[uncertain]**). Sources: https://nvd.nist.gov/vuln/detail/CVE-2020-15304 , https://nvd.nist.gov/vuln/detail/CVE-2021-23169
* **OpenEXRCore (C library, 3.1+) and the Core-backed C++ readers (3.3+):**
  * CVE-2025-12495, 12839, 12840 (ZDI-25-989/990/991; affected 3.3.0–3.4.2).
  * CVE-2025-48073 and 48074, and CVE-2025-64181.
  * CVE-2026-26981, 34378, 34380, 34543 and 34544 (B44/Pxr24 in Core; the 1.7.0 C++ versions use checked sizes).
  * CVE-2026-55371, 59183, 59983, 59985 and 59984 (32-bit B44 via Core; **[uncertain]** for 1.7, whose B44 allocation is checked).
  * CVE-2026-88384 (3.4.14 opaque attribute; 1.7.0 allocates `new char[size]`).
  * Sources: https://nvd.nist.gov/vuln/detail/CVE-2025-12495 , https://github.com/AcademySoftwareFoundation/openexr/security/advisories/GHSA-h762-rhv3-h25v , https://nvd.nist.gov/vuln/detail/CVE-2026-88384
* **HTJ2K (3.4+):** CVE-2026-34545, 39886, 44663, 45696, 53532, 65979, 68516 and 133466. Source: https://nvd.nist.gov/vuln/detail/CVE-2026-133466
* **IDManifest (2.4+) and OpenEXRUtil:** CVE-2026-42216, 42217, 41142, 54920, 55059, 55373, 59181, 59184, 59189 and 59981. Source: https://github.com/AcademySoftwareFoundation/openexr/security/advisories
* **ThreadPool leak (2.3 provider model, [uncertain]):** CVE-2018-18443. Source: https://nvd.nist.gov/vuln/detail/CVE-2018-18443
* **Command-line tools, Python bindings and the write path. These are not reachable from ImageIO decoding.**
  * Tools: CVE-2018-18444 (exrmultiview), CVE-2020-16588 (exrmakepreview), **CVE-2024-31047** (exrmultipart), and CVE-2026-59187 and 68515.
  * Python bindings: CVE-2025-64182, 64183, and CVE-2026-61703, 62986, 68513 and 68514.
  * Write path: CVE-2020-16589 (`writeTileData`).
  * Sources: https://nvd.nist.gov/vuln/detail/CVE-2024-31047 , https://nvd.nist.gov/vuln/detail/CVE-2018-18444 , https://nvd.nist.gov/vuln/detail/CVE-2020-16589
* **Not OpenEXR-library bugs** (they turn up in keyword searches): CVE-2026-125100 and 125260 (FFmpeg's own EXR codec), CVE-2026-63422 (OpenImageIO), and CVE-2025-53009 and 53010 (MaterialX). Sources: https://nvd.nist.gov/vuln/detail/CVE-2026-125100 , https://nvd.nist.gov/vuln/detail/CVE-2026-63422

**Project Zero attribution.** Samuel Groß's 2020 ImageIO fuzzing (Project Zero issue 1987) found the eight OpenEXR bugs CVE-2020-11758 through 11765, fixed upstream in 2.4.1. He fuzzed ImageIO's bundled OpenEXR and reported one more, ImageIO-only, OpenEXR OOB read to Apple as CVE-2020-3880 (Project Zero issue 1988). Source: https://projectzero.google/2020/04/fuzzing-imageio.html . By the analysis above, only 11760, 11763 and 11764 (and the 11761 analog) map onto 1.7.0 code. The other four are in DWA, deep or optimized-reading code that 1.7.0 lacks. **[inferred]**

### 2.3 Apple bulletin entries naming EXR / OpenEXR in ImageIO

| CVE | Description | Fixed in | Mavericks? | Source |
|---|---|---|---|---|
| CVE-2006-2277 | Crafted .exr crashes Finder, Safari and Preview (10.4) | n/a (historic) | n/a | https://nvd.nist.gov/vuln/detail/CVE-2006-2277 |
| CVE-2016-4629, CVE-2016-4630 | ImageIO memory corruption (Talos, Tyler Bohan). These are OpenEXR issues: TALOS-2016-0180 (xStride/yStride heap overflow) and TALOS-2016-0181 (B44 size). Upstream (openexr issue #563) regards them as Apple's misuse of the API. | 10.11.6 / **Security Update 2016-004**, 18 July 2016 | **Yes, fixed** | https://support.apple.com/en-me/103526 , https://talosintelligence.com/vulnerability_reports/TALOS-2016-0180 , https://talosintelligence.com/vulnerability_reports/TALOS-2016-0181 |
| CVE-2020-3880 | OpenEXR OOB read in ImageIO's bundled copy (Project Zero 1988) | macOS 10.15.3, SecUpd 2020-001 (Mojave, High Sierra); iOS 13.3.1 | **No** | https://support.apple.com/en-us/HT210919 , https://projectzero.google/2020/04/fuzzing-imageio.html |
| CVE-2020-9875 | EXR parsing integer overflow leading to RCE (ZDI-20-938, Mickey Jin) | macOS 10.15.6, SecUpd 2020-004; iOS 13.6 | **No** | https://www.zerodayinitiative.com/advisories/ZDI-20-938/ |
| CVE-2020-11758 to 11765 | Apple's text: "Multiple buffer overflow issues existed in openEXR" (credited to Xingwei Lin) | macOS 10.15.6, SecUpd 2020-004 (entry added 8 Sep 2020) | **No** | https://support.apple.com/en-us/103113 |
| CVE-2021-1743 | EXR parsing integer overflow leading to RCE (ZDI-21-147) | macOS 11.2, SecUpd 2021-001 (Catalina, Mojave) | **No** | https://www.zerodayinitiative.com/advisories/ZDI-21-147/ , https://support.apple.com/en-us/HT212147 |
| CVE-2023-32372 | EXR image parsing OOB read, info leak (ZDI-23-1225) | macOS 13.4 | **No** | https://www.zerodayinitiative.com/advisories/ZDI-23-1225/ , https://support.apple.com/en-us/HT213758 |
| CVE-2023-32384 | EXR file parsing **OOB write**, RCE (ZDI-23-1226) | macOS 13.4, 12.6.6, 11.7.7; iOS 16.5 and 15.7.6 (May 2023) | **No** | https://www.zerodayinitiative.com/advisories/ZDI-23-1226/ , https://support.apple.com/en-us/HT213757 , https://nvd.nist.gov/vuln/detail/CVE-2023-32384 |

No 2024–2026 Apple bulletin names OpenEXR explicitly. Generic "processing an image" entries may still include EXR bugs. **[uncertain]**

**Bottom line for libOpenEXR.**

* About 13 memory-safety CVEs plus about 9 DoS/undefined-behaviour CVEs reach code present in 1.7.0. They sit in the Huffman/PIZ, RLE, B44, tiled-geometry and `copyIntoFrameBuffer` code.
* Apple has also fixed at least five more EXR bugs in its own integration (2020-3880, 2020-9875, 2021-1743, 2023-32372, 2023-32384), and none of those fixes reached Mavericks.
* The library is open source, so it can be replaced by a current OpenEXR (3.3.x or later, or a hardened 2.5.x).
* The glue `_CGImagePluginInitOpenEXR` is in the ImageIO binary. Several Apple-specific bugs (TALOS-2016-0180/0181, CVE-2020-3880) were in how ImageIO drives OpenEXR, so the replacement must also replace or validate the `__cg_EXRProcs` interface, not just the codec.

---

## 3. ImageIO / CoreGraphics image-parsing CVEs never fixed for Mavericks (mid-2016 to 2026)

Every row below was fixed only in El Capitan or Sierra and later, so 10.9.5 is still affected wherever the vulnerable code exists in the 2013/2014 code base.

Two CVEs (CVE-2016-4682 and CVE-2017-2432) also went to Yosemite or El Capitan security updates. None went to Mavericks.

The "Where on 10.9" column comes from the local symbol inspection in section 0. It shows which binary would hold the code. Whether the specific bug exists in the 10.9 code is **[uncertain]** for every post-2016 row, because none of these have been diffed against 10.9.

ZDI advisory URLs follow the pattern `https://www.zerodayinitiative.com/advisories/<ZDI-ID>/`. The full Apple-titled ZDI index for 2016–2026 was scraped into the scratchpad (not part of this repo).

### 3.1 CVEs with a known format

**Formats parsed inside the ImageIO binary.** Replacing the codec dylibs does not fix these.

| CVE | Bug | Format (attribution) | First fix | Source |
|---|---|---|---|---|
| CVE-2020-9919 | OOB write | PICT (ZDI title) | 10.15.6 | https://www.zerodayinitiative.com/advisories/ZDI-20-1185/ |
| CVE-2020-9936 | OOB write in `decodePICT` | PICT (ZDI title) | 10.15.6 | https://www.zerodayinitiative.com/advisories/ZDI-20-910/ |
| CVE-2021-1737 | OOB write | PICT ("PIC") (ZDI) | 11.2 | https://www.zerodayinitiative.com/advisories/ZDI-21-193/ |
| CVE-2021-1746 | OOB write | PICT (ZDI) | 11.2 | https://www.zerodayinitiative.com/advisories/ZDI-21-146/ |
| CVE-2021-1838 | OOB read | PICT (ZDI) | 2021 (bulletin not located) | https://www.zerodayinitiative.com/advisories/ZDI-21-617/ |
| CVE-2021-30743 | OOB read and write | PICT / PCT (ZDI) | 11.3 | https://www.zerodayinitiative.com/advisories/ZDI-21-784/ , https://www.zerodayinitiative.com/advisories/ZDI-21-768/ |
| CVE-2021-30701 | OOB write | PICT, in ImageIO and vImage (ZDI) | 11.4 | https://www.zerodayinitiative.com/advisories/ZDI-21-785/ , https://www.zerodayinitiative.com/advisories/ZDI-21-793/ |
| CVE-2021-30785 | Heap overflow, "may lead to arbitrary code execution" | PICT (ZDI) | 11.5, SecUpd 2021-004 Catalina | https://www.zerodayinitiative.com/advisories/ZDI-22-353/ , https://nvd.nist.gov/vuln/detail/CVE-2021-30785 |
| CVE-2016-4682 | OOB read | SGI (Apple names it) | 10.12; Yosemite and El Capitan updates | https://support.apple.com/103424 |
| CVE-2016-4683 | OOB access leading to RCE or DoS | SGI (NVD) | 10.12.1 | https://nvd.nist.gov/vuln/detail/CVE-2016-4683 |
| CVE-2026-20675 | Integer overflow (ZDI says RCE; Apple says info disclosure) | SGI (ZDI) | macOS 26.3, 15.7.4, 14.8.4 | https://www.zerodayinitiative.com/advisories/ZDI-26-174/ , https://nvd.nist.gov/vuln/detail/CVE-2026-20675 |
| CVE-2026-20634 | OOB read | SGI (ZDI) | macOS 26.3 | https://www.zerodayinitiative.com/advisories/ZDI-26-175/ |
| CVE-2024-40777 | Heap buffer overflow (ZDI says RCE) | PSD (ZDI) | macOS 14.6 | https://www.zerodayinitiative.com/advisories/ZDI-24-1313/ , https://nvd.nist.gov/vuln/detail/CVE-2024-40777 |
| CVE-2023-42888 | OOB read, info leak | MPO (ZDI) | macOS 14.2, 13.6.4, 12.7.3 | https://www.zerodayinitiative.com/advisories/ZDI-24-206/ , https://nvd.nist.gov/vuln/detail/CVE-2023-42888 |
| CVE-2016-4599 (QuickTime) | Memory corruption | PSD, in the QuickTime importer | 10.11.6 (El Capitan only) | https://support.apple.com/en-me/103526 |
| CVE-2016-4601 (QuickTime) | Memory corruption | SGI, in the QuickTime importer | 10.11.6 (El Capitan only) | https://support.apple.com/en-me/103526 |
| CVE-2016-4596, 4597, 4600, 4602 (QuickTime) | Memory corruption | FlashPix, in the QuickTime importer | 10.11.6 (El Capitan only) | https://support.apple.com/en-me/103526 |

The July 2016 QuickTime rows are QuickTime image importers. On 10.9, FlashPix, SGI and PSD may also be reachable through QuickTime/QTKit, separately from ImageIO. **[uncertain]**

**Formats handled by the codec dylibs (or the ImageIO glue around them).**

| CVE | Bug | Format | First fix | Source |
|---|---|---|---|---|
| CVE-2016-4631 | Heap overflow in 10.11's tiled-TIFF glue. **The reported mechanism does not match ImageIO-1052:** Mavericks allocates `TIFFTileSize()`, rejects oversized tile geometry, and copies clamped rows. | TIFF | 10.11.6 (El Capitan only) | https://talosintelligence.com/vulnerability_reports/TALOS-2016-0171 , https://support.apple.com/en-me/103526 |
| CVE-2016-3619 | libtiff OOB read | TIFF | 10.12.4 | https://support.apple.com/en-us/HT207615 |
| CVE-2020-9876 | OOB write | TIFF (ZDI title; Apple's text says PDF) | 10.15.6 | https://www.zerodayinitiative.com/advisories/ZDI-20-1183/ |
| CVE-2021-30662 | OOB write (ZDI 0-day) | TIFF (ZDI CVE mapping **[uncertain]**) | 2021 | https://www.zerodayinitiative.com/advisories/ZDI-21-891/ |
| CVE-2022-32897 | Memory corruption | TIFF (Apple) | 12.5 | https://support.apple.com/en-us/HT213345 |
| CVE-2022-1622, CVE-2022-3970, CVE-2023-6277, CVE-2023-52356 | Upstream libtiff bugs adopted by Apple | TIFF | 12.6 / 13.5 / 14.6 | https://nvd.nist.gov/vuln/detail/CVE-2022-3970 , https://nvd.nist.gov/vuln/detail/CVE-2023-52356 |
| CVE-2017-2432 | Integer overflow leading to RCE | JPEG (ZDI) | 10.12.4; Yosemite and El Capitan SecUpd 2017-001 | https://www.zerodayinitiative.com/advisories/ZDI-17-188/ |
| CVE-2016-4673 | Memory corruption | JPEG (CoreGraphics) | 10.12.1 | https://support.apple.com/en-us/HT207275 |
| CVE-2020-3827 | Heap OOB write in the optimized JPEG parser (Project Zero) | JPEG (AppleJPEG; may not exist on 10.9 **[uncertain]**) | 10.15.3 | https://projectzero.google/2020/04/fuzzing-imageio.html |
| CVE-2021-30790 | OOB write | JPEG, CoreGraphics (ZDI) | 11.5 | https://www.zerodayinitiative.com/advisories/ZDI-21-949/ |
| CVE-2024-54499 | UAF / OOB read | JPEG (ZDI) | 15.2 | https://www.zerodayinitiative.com/advisories/ZDI-25-165/ |
| CVE-2025-31251 | OOB write | JPEG decoding (ZDI; AppleJPEG) | 15.5 | https://www.zerodayinitiative.com/advisories/ZDI-25-304/ |
| CVE-2017-2416 | Memory corruption leading to RCE | ImageIO; GIF per the researcher's title **[uncertain]** | 10.12.4 | https://nvd.nist.gov/vuln/detail/CVE-2017-2416 , https://support.apple.com/en-us/HT207615 |
| CVE-2025-64505 | Upstream libpng bug | PNG | macOS 26.4 (agent sweep, **[unverified]**) | https://nvd.nist.gov/vuln/detail/CVE-2025-64505 |
| CVE-2024-23257, CVE-2024-44176, CVE-2024-44215 | JP2 | JP2 | See section 1.2 | section 1.2 |
| CVE-2020-3880, CVE-2020-9875, CVE-2021-1743, CVE-2023-32372, CVE-2023-32384, CVE-2020-11758 to 11765 | EXR | EXR | See section 2.3 | section 2.3 |

**Other components on the same "open an image or PDF" path.**

| CVE | Bug | Component | First fix | Source |
|---|---|---|---|---|
| CVE-2025-43300 | OOB write in the DNG lossless-JPEG path. Exploited in the wild. | RawCamera / DNG via ImageIO | macOS 15.6.1, 14.7.8, 13.7.8 (Aug 2025) | https://nvd.nist.gov/vuln/detail/CVE-2025-43300 , https://blog.quarkslab.com/patch-analysis-of-Apple-iOS-CVE-2025-43300.html |
| CVE-2021-30860 (FORCEDENTRY) | Integer overflow in the JBIG2 decoder inside PDF. Exploited in the wild. | CoreGraphics PDF / JBIG2 | 11.6, SecUpd 2021-005 Catalina | https://nvd.nist.gov/vuln/detail/CVE-2021-30860 , https://googleprojectzero.blogspot.com/2021/12/a-deep-dive-into-nso-zero-click.html |
| CVE-2020-9883 | Heap overflow in `JBIG2Bitmap` / OOB read in `JBIG2Stream` | CoreGraphics PDF / JBIG2 | 10.15.6 | https://www.zerodayinitiative.com/advisories/ZDI-20-1238/ |
| CVE-2016-4671 | OOB write | ImageIO / PDF | El Capitan SecUpd 2016-002 | https://support.apple.com/en-us/HT207275 |
| CVE-2021-30919, CVE-2021-30928, CVE-2025-31196, CVE-2025-31209 | OOB write and reads | CoreGraphics PDF (ZDI) | 12.0.1 to 15.5 | https://www.zerodayinitiative.com/advisories/ZDI-22-357/ , https://www.zerodayinitiative.com/advisories/ZDI-25-418/ |
| CVE-2026-86950 | OOB write. "Apple is aware of a report that this issue may have been exploited". | Component reported as CoreGraphics **[unverified]** | macOS 26.7.1, 15.8.1 | https://nvd.nist.gov/vuln/detail/CVE-2026-86950 |

**Local check: CoreGraphics JBIG2 on 10.9.** 10.9's CoreGraphics loads JBIG2 from `/System/Library/Frameworks/CoreGraphics.framework/Versions/A/Resources/libJBIG2.dylib`, and the strings "JBIG2Decode" and "no JBIG2 library available." are present. RawCamera.bundle on this machine is version 5.06 and has extensive DNG strings. Both attack surfaces exist on 10.9 and fall outside ImageIO's codec dylibs. **[confirmed locally]** Whether the same 2021/2025 bugs exist in that code is **[uncertain]**.

**Formats that do not exist in 10.9 ImageIO (listed only to rule them out).**

* **DDS:** CVE-2020-3826, CVE-2021-1814, CVE-2021-30939
* **KTX:** CVE-2020-9955, CVE-2021-1858, CVE-2023-23519, CVE-2023-27929, CVE-2023-27939, CVE-2024-40784
* **PVR:** CVE-2020-3878, CVE-2024-54500
* **ASTC:** CVE-2021-30705
* **WebP:** CVE-2021-30706, CVE-2021-30764, CVE-2022-26711, and **CVE-2023-41064 (BLASTPASS)**
* **HEIC:** CVE-2022-26751
* **PPM:** CVE-2024-27836

Sources: https://projectzero.google/2020/04/fuzzing-imageio.html , https://www.zerodayinitiative.com/advisories/ZDI-21-598/ , https://www.zerodayinitiative.com/advisories/ZDI-24-1312/ , https://www.zerodayinitiative.com/advisories/ZDI-22-792/ , https://nvd.nist.gov/vuln/detail/CVE-2023-41064 , https://www.zerodayinitiative.com/advisories/ZDI-24-579/

The 10.9 plug-in list (section 0) has no DDS, KTX, PVR, ASTC, ATX, WebP, HEIF or PBM reader, so these bugs cannot be reached on 10.9. **[confirmed locally]**

### 3.2 CVEs with no disclosed format (about 120, all unfixed on Mavericks)

Apple's text is only "processing a maliciously crafted image may lead to arbitrary code execution / disclosure of process memory". These may sit in any 10.9 format.

* **2016–2018:** CVE-2016-7643, CVE-2016-7705 (El Capitan 10.11.6 only), CVE-2017-13814, CVE-2017-13831, CVE-2017-2417 (CoreGraphics), CVE-2017-2467, CVE-2018-4194 (CoreGraphics)
* **2020:** CVE-2020-3870, 9789, 9790, 9871, 9872, 9873, 9874, 9877, 9879, 9937, 9938, 9961, 9984, 27912, 27919, 27923, 27924, 27933, 27939, 29611, 29615, 29616 (CoreGraphics per ZDI-21-070), 29617, 29618, 29619 and 29625
* **2021:** CVE-2021-1736, 1738, 1741, 1742, 1744, 1754, 1766, 1773, 1774, 1777, 1778, 1783, 1785, 1793, 1818, 1843, 1847, 1880, 1885, 30653, 30687, 30700, 30779, 30814, 30835 and 30847
* **2022–2025:**
  * 2022: CVE-2022-22611, 22612, 32785, 32802, 32809, 32841 and 46693
  * 2023: CVE-2023-23535, 27946, 27947, 27948, 27957, 40416, 42848, 42862, 42865, 42898 and 42899
  * 2024: CVE-2024-23258 and **23286** (CoreGraphics image parsing, ZDI-24-578), 27880, 40799, 40806 and 44297
  * 2025: CVE-2025-24086, **24210** (CoreGraphics image parsing, ZDI-25-195), 31226, 43226, 43287 and 43338
* **2026 (macOS 26.x):** about 35 entries, including CVE-2026-43780 ("numeric truncation", ZDI-26-492). This list comes from a sweep of Apple's bulletins and its IDs were **not individually re-verified**.

Sources: the Apple security releases index https://support.apple.com/en-us/100100 and the bulletins linked from it. Spot-checked entries: https://support.apple.com/en-us/HT214084 (CVE-2024-23258, 23286), https://www.zerodayinitiative.com/advisories/ZDI-24-578/ , https://www.zerodayinitiative.com/advisories/ZDI-25-195/ and https://www.zerodayinitiative.com/advisories/ZDI-26-492/ .

### 3.3 Per-format tally (post-July-2016 CVEs relevant to 10.9 formats)

| Format | CVEs with a named format | Where it lives on 10.9 | Replaced by swapping codec dylibs? |
|---|---|---|---|
| **PICT** | 8 (mostly OOB **writes**, 2020–2021) | ImageIO binary (`_CGImagePluginInitPICT`) | **No** |
| **SGI** | 4 (2016 ×2, 2026 ×2) + QuickTime SGI 2016 | ImageIO binary (`_CGImagePluginInitSGI`) | **No** |
| **PSD** | 1 heap overflow (2024) + QuickTime PSD 2016. The XMP `PSD_MetaHandler` and PSIR parsing are also in ImageIO. | ImageIO binary | **No** |
| **MPO** | 1 OOB read (2023) | ImageIO binary (`ExamineMPOFile`); JPEG data then goes to libJPEG | **No** |
| BMP | 0 since 2016. CVE-2016-4637 *was* fixed for 10.9. | ImageIO / CoreGraphics | No |
| ICO/CUR, TGA, ICNS, XBM, QTIF, PNTG, FPX | 0 with a named format. Any of them may be among the ~120 unspecified CVEs. FPX had 4 QuickTime FlashPix bugs in 2016, all El Capitan-only. | ImageIO binary | No |
| OpenEXR | 13 Apple + ~20 upstream on 1.7.0 code | libOpenEXR + ImageIO glue | Mostly yes; the glue stays |
| TIFF | 9 named upstream/glue items; the public CVE-2016-4631 mechanism is absent from 1052 | libTIFF + ImageIO glue and EXIF (`TIFF_Manager`) | Mostly yes |
| JPEG | ~8 across CoreGraphics, Core Image, AppleJPEG and AppleVPA (attribution to 10.9 binaries **[uncertain]**) | libJPEG + ImageIO glue and EXIF/MPO | Partly |
| JP2 | 3 | libJP2 + ImageIO glue; also PDF JPXDecode | Mostly yes |
| PNG / GIF | 1 / 1 (GIF **[uncertain]**) | libPng / libGIF | Yes |
| DNG / Camera RAW | 1, exploited in the wild (2025) | RawCamera.bundle | n/a: separate bundle |
| PDF / JBIG2 | ~11 incl. FORCEDENTRY | CoreGraphics, libJBIG2.dylib, libPDFRIP | n/a: CoreGraphics |

---

## 4. Recommendation

### 4.1 libJP2.dylib: replace (or disable)

**Why it must go:**

* It is a closed-source, roughly 2006-era Kakadu (v5.x **[inferred]**) with the Part-2 (ATK, MCT, DFS/ADS), JPX and MJ2 parsers compiled in.
* Public Kakadu memory-corruption bugs (CVE-2017-2811, CVE-2019-5144) are in the ATK/kernel code this build contains.
* Apple fixed three JP2 parsing bugs in 2024, one of them an OOB write (CVE-2024-44176). Mavericks has had no JP2 fix since 2013.
* Apple stopped naming formats, so an unknown share of the ~120 unattributed ImageIO CVEs may also be JP2.

**How to replace it:**

* Use a maintained decoder (OpenJPEG ≥ 2.5.x, built with hardening, or Grok) behind the same `__cg_JP2*` ABI.
* Restrict it to Part-1 JP2/J2K. Reject JPX compositing, MJ2 and fragment-list/data-reference boxes, and cap dimensions, components and tiles.
* Remember that **PDF JPXDecode** reaches the same decoder through CoreGraphics. The replacement covers this as long as CoreGraphics goes through ImageIO's JP2 entry points **[inferred]**.

### 4.2 libOpenEXR.dylib: replace (or disable)

**Why it must go:**

* OpenEXR 1.7.0 (2010) has about 13 unfixed memory-safety CVEs in code it contains: Huffman/PIZ, RLE, tiled geometry, `copyIntoFrameBuffer` and B44 integer handling. It also has about 9 DoS/undefined-behaviour issues. All of them were fixed upstream from 2017 on.
* Apple has issued EXR fixes in 2020, 2021 and 2023 that never reached 10.9.
* EXR is rarely needed by an end user, and the plug-in loads lazily (dlopen), which makes it easy to swap or disable.

**How to replace it:**

* Use OpenEXR 3.x (current 3.3/3.4 series with all 2025–2026 fixes) behind `__cg_EXRProcs`, or simply disable the EXR plug-in.
* If it is replaced, keep the build to scanline and tiled single-part support, and add data-window, size and allocation caps in the shim.
* Several Apple EXR bugs (TALOS-2016-0180 stride sign extension, CVE-2020-3880) were in how ImageIO calls OpenEXR. The shim must validate strides and frame-buffer geometry itself.

### 4.3 ImageIO-internal formats with the most residual risk

These stay exploitable even after every codec dylib is replaced, because their parsers live in the ImageIO binary. They are ranked by documented post-2016 bugs, exposure on the default open path, and how rarely legitimate users need them:

1. **PICT (`_CGImagePluginInitPICT`).** This is the highest risk: 8 CVEs in 2020–2021, mostly OOB writes, none fixed on 10.9, and a legacy format almost nobody needs. **Disable**, or route it to a sandboxed or safe decoder.
2. **SGI.** 4 named CVEs (2016–2026, including a 2026 integer overflow) plus a 2016 QuickTime SGI bug. It is rarely needed. **Disable** or reroute.
3. **PSD.** A 2024 heap overflow, plus the PSD/PSIR/XMP metadata handlers inside ImageIO, plus a 2016 QuickTime PSD bug. It is fairly common (QuickLook and Finder previews of design files), so **reroute to a hardened decoder**, for example a bounded composite-only reader, rather than just disabling it.
4. **MPO.** A 2023 OOB read in ImageIO's MPO index parsing. It shares the JPEG and EXIF path. **Disable MPO multi-image parsing** (fall back to plain JPEG) or harden `ExamineMPOFile`.
5. **TGA, ICO/CUR, ICNS, BMP, XBM, QTIF, PNTG, FPX.** No named CVEs since 2016, but this is old, unfuzzed code in the same binary, and the ~120 unattributed ImageIO CVEs may include any of them.
   * Recommended: **disable QTIF, PNTG, FPX and XBM**, which are obsolete.
   * Reroute **TGA** to a safe decoder.
   * Keep **ICO/CUR, ICNS and BMP**, which the system uses for icons, but treat them as candidates for a safe-decoder replacement.
6. **ImageIO metadata parsers** (EXIF/TIFF IFD via `TIFF_Manager`, IPTC, XMP/expat, and MPO extension parsing). These run on JPEG, TIFF, PSD and PNG files even when the pixel codec has been replaced. This is residual risk that no codec swap removes. **[inferred]**

### 4.4 Outside ImageIO but on the same threat path (flag for a separate review)

* **RawCamera.bundle (DNG / camera RAW).** CVE-2025-43300 was exploited in the wild in the DNG lossless-JPEG path. RawCamera 5.06 on this machine has a large DNG surface. Disable the RAW phase, or reroute DNG and RAW to a hardened decoder.
* **CoreGraphics PDF.** `libJBIG2.dylib` (the FORCEDENTRY class, CVE-2021-30860 and CVE-2020-9883), plus the CoreGraphics PDF parser (about 6 CVEs). It is reached from Safari, Preview and QuickLook for PDFs, and for `.ai` files through ImageIO's AI/PDF plug-in.
