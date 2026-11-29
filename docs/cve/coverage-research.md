# Coverage audit: publicly known image CVEs vs. the ImageIO Plus measures (OS X 10.9.5, build 13F1911)

**Target:** Mac OS X 10.9.5 Mavericks, build 13F1911 (Security Update 2016-004 Mavericks, the last
Mavericks security update, 18 July 2016), ImageIO-1052.
**Criterion (from the user):** every publicly known, *attributed* CVE affecting image formats on
10.9.5 must be unexploitable. Unknown bugs, PDF (CoreGraphics PDF parser, JBIG2) and DNG
(CVE-2025-43300, handled by the RawCamera guard) are out of scope here.
**Measures being audited (already decided):**

| # | Measure | Shorthand used below |
|---|---|---|
| M1 | Codec dylibs replaced: libjpeg-turbo 3.2.1, libpng 1.6.59, libtiff 4.7.2, giflib 6.1.3, OpenJPEG 2.5.4, OpenEXR 3.5.5, new Radiance reader | **M1 (codec)** |
| M2 | Guard in front of RawCamera for DNG CVE-2025-43300 (**implemented**) | **M2 (DNG)** |
| M3 | ICC profiles rebuilt before ColorSync parses them, for images opened through ImageIO (**implemented**) | **M3 (ICC)** |
| M4 | Replacement ImageIO read plug-ins for SGI, PSD and MPO (**implemented**) | **M4 (SGI/PSD/MPO)** |
| M5 | ~~i386 QuickTime-backed ImageIO records disabled; guarded pictd~~ (**withdrawn**: it disabled PICT, QTIF and FPX in 32-bit apps and modified `/usr/sbin/pictd`, outside ImageIO) | **not covered** |
| M6 | ~~sips wrapper~~ (**withdrawn**: outside ImageIO, and `/usr/local/bin` comes last in `/etc/paths`, so it never shadowed `/usr/bin/sips`) | **not covered** |
| M7 | JPEG decoded-row and RGBA image products clamped to signed 31-bit arithmetic (**implemented**) | **M7 (JPEG clamp)** |

**Implementation note (2026-11-26).** M2 is now present in `libImageIOPlus.dylib`. It wraps only
RawCamera's DNG Init callback, leaving every other camera RAW record and direct Core Image/Aperture
call unchanged. See `imageio-internal.md` §8.1 for the validation boundary and regression evidence.

M3 is also present in `libImageIOPlus.dylib`. The ImageIO imports of `ColorSyncProfileCreate`,
`CGColorSpaceCreateWithICCProfile`, and `CGColorSpaceCreateICCBased` now receive only a freshly
rebuilt profile or a standard-space replacement. The shared rebuilder checks the tag table,
overlap and aliases; reconstructs standalone curves (parametric curves are re-emitted as `para` with
the same, validated parameters); keeps the profile's name (its `desc` and `cprt` text, re-emitted as
new tags of the original type) and its header values; passes the system's own standard profiles
(sRGB, Adobe RGB, the Generic ones) through unchanged when byte-identical; validates every offset, channel count, curve set, matrix and CLUT in `mAB`/`mBA`; and
validates `mft1`, `mft2`, `ncl2`, and colorant-table sizes before copying their bounded payloads.
The same boundary is used by the WebP, AVIF, JPEG XL and HEIF engines.

M4 replaces only the read callbacks in ImageIO's SGI, MPO and PSD records, preserving Apple's SGI
and PSD writers. M5 and M6 were withdrawn on review: the project changes only files inside
ImageIO and disables no format, so the QuickTime routes (32-bit ImageIO's PICT, QTIF and FPX
records; pictd; QTKit) and the sips verifier remain **not covered**; see §7.1. M7 rejects the two plausible signed-overflow products in the
libjpeg-turbo adapter; because CVE-2017-2432 has no public function or sample, its status remains
**narrowed, not provably covered**.

**Research date:** 2026-11-26. Read with `tiff-jpeg.md`, `png-gif-radiance.md`, `jp2-exr-imageio.md`,
`imageio-internal.md` and `../imageio-1052-internals.md`; this file corrects them where noted.

**Markers.** **[verified]** = I (or a research agent working for this audit) read the primary
source: the Apple bulletin text, the ZDI advisory, the Project Zero tracker entry or the researcher's
write-up. **[verified locally]** = checked on this machine with `nm`, `otool -tV`, `strings`,
`DeRez`, `lsbom` or `stat` (read-only). **[inferred]** = deduced; reason given. **[unknown]** =
not established.

**The lesson applied.** For every CVE I asked whether the *vulnerable code* exists on 10.9.5, not
merely whether the format does. The modern ImageIO is C++ (`IIO_Reader_*`, `TIFFReadPlugin`,
`GIFReadPlugin`, AppleJPEG); ImageIO-1052 is C (`_CGImagePluginInit*`, `_copyImageBlockSet*`), so a
modern class or function name in a write-up is evidence of a *different* code base unless the same
function is found locally.

---

## 0. Local facts that drive the verdicts

### 0.1 Build dates show what Mavericks updates actually touched [verified locally]

`stat -f %SB` (file birth time = build time as laid down by the installer) on the shipping binaries,
plus `lsbom` of the cumulative receipt
`/var/db/receipts/com.apple.pkg.update.security.2016-004Mavericks.13F1911.bom`:

| Binary | Built | Touched by the 2016-004 security update chain? | Consequence |
|---|---|---|---|
| `ImageIO.framework/.../ImageIO` | 2016-06-12 | yes | ImageIO received the SU 2016-004 fixes |
| `CoreGraphics.framework/.../CoreGraphics`, `libJBIG2.A.dylib` | 2016-06-30 | yes | |
| `CoreImage.framework/.../CoreImage` | 2016-03-13 | yes | |
| `QuickTime.framework/.../QuickTime` 7.7.3 (2826.34), `QuickTimeImporters.component`, `QuickTimeComponents.component` | 2015-10-27 | **no** (not in the SU 2016-004 BOM; only QTKit is) | **no QuickTime 7 fix dated 2016 reached this machine** |
| `ColorSync.framework/.../ColorSync` 4.9.0 | 2013-08-24 | **no** | ColorSync is the 10.9.0 GM build: **no ICC fix of any date was ever shipped to Mavericks** |
| `QD.framework/.../QD` | 2013-08-24 | **no** | QuickDraw (PICT) never updated |
| `/usr/sbin/pictd` (AKCmds-278) | 2013-09-04 | no | |
| `/usr/bin/sips` (ColorSyncEtc-266) | 2013-08-24 | no | |
| `vImage.framework/.../vImage` | 2013-08-31 | no | |
| `RawCamera.bundle` 5.06 | 2014-07-29 | no | (M2 scope) |
| `AppKit` | 2014-06-01 | no | |
| `Image.qlgenerator`, `QuickLook.framework` | 2014-01-16 | no | |
| `Image.mdimporter` (Spotlight) | 2013-08-24 | no | |

### 0.2 What Apple glue still runs after M1 [verified locally]

M1 replaced the libraries, not ImageIO. These ImageIO-1052 functions (x86_64 sizes from `nm -n`)
still run on every decode of the corresponding format and are where an Apple-glue bug would live:

| Format | Apple code still running in ImageIO | Apple code that was inside the replaced dylib (now gone) |
|---|---|---|
| JPEG | `_initImageJPEG` (8.9 KB), `_copyImageBlockSetJPEG`, `_copyImageBlockSetJPEGTiles`, `__CGImagePluginInitThumbJPEGfromExif`, EXIF/XMP/IPTC/PSIR metadata | Apple's libjpeg 6b changes (`vec_jpeg_idct_islow`, `switch_color_deconverter`) |
| PNG | `_initImagePng` (7.5 KB), `_copyImageBlockSetPNG`, `_copyImageBlockSetPNGInterlaced`, `_addTextChunkToProperties`, XMP `PNG_Support` | — |
| TIFF | `_initImageTIFF`, `_copyImageBlockSetTIFF`, `_decodeTiledTIFF`, `_decodePlanarTIFF`, `_copyImageBlockSetSpecialTIFF`, `__CGImagePluginImageCountTIFF`, `TIFF_Manager` (XMP) | — |
| GIF | `__CGImagePluginInitGIF`, `_copyImageBlockSetGIF`, `__CGImagePluginAddSourcePropsGIF` | Apple's giflib fork |
| JPEG 2000 | `_initImageJP2`, `_copyImageBlockSetJP2`, `_copyImageBlockSetJP2Prog` (geometry, band copy) | **Apple's JP2 glue `JP2LibDecompress.cpp`** (`__cg_JP2SetupDecompressor`, `__cg_JP2DecompressBand`/`Block`/`Layer`, `__cg_JP2GetPalette`, …: 16 exports) |
| OpenEXR | `__CGImagePluginInitOpenEXR` (1.5 KB), `_copyImageBlockSetOpenEXR` | **Apple's EXR adapter behind `__cg_EXRProcs`** (the only export of the original libOpenEXR) |
| Radiance | `__CGImagePluginInitRadiance` (668 B) | **the whole RGBE reader** (`__cg_RadReadRGB*`) |

So for JP2, EXR and Radiance most of Apple's format code lived in the dylib and is gone; for JPEG,
PNG, TIFF and GIF the Apple glue is in ImageIO and still runs.

### 0.3 QuickTime 7 behind 32-bit ImageIO [verified locally]

- In **i386** ImageIO, `__CGImagePluginInitPICT`, `__CGImagePluginInitQTIF` and
  `__CGImagePluginInitFPX` each load a subtype (`'PICT'`, `'qtif'`, `'FPix'`) and call
  `__CGImagePluginInitQT`, which calls `_LoadQuickTime` (`dlopen` of
  `/System/Library/Frameworks/QuickTime.framework/QuickTime` and `dlsym` of
  `GraphicsImportSetDataReference`, `GraphicsImportDraw`, `GraphicsImportGetColorSyncProfile`, …)
  and then `OpenADefaultComponent('grip', subtype)`.
- In **x86_64** ImageIO all three Init functions are 8-byte stubs that return false. (`FPX` is a
  stub too, which the earlier docs did not say.)
- `DeRez` of the component `thng` resources shows which binary serves each `'grip'` subtype:

| `'grip'` subtype | Component name | Binary (i386 only) |
|---|---|---|
| `FPix` | FlashPixImport | `/System/Library/QuickTime/QuickTimeComponents.component` |
| `PICT` | PictureImport | `/System/Library/QuickTime/QuickTimeImporters.component` |
| `qtif` | QuickTime Image Import | `QuickTimeImporters.component` |
| `.SGI`, `8BPS` (PSD), `TPIC` (Targa), `BMPf`, `GIFf`, `PNGf`, `JPEG`, `jp2 `, `TIFF`, `PNTG` | SGI/PhotoShop/Targa/… Import | `QuickTimeImporters.component` |

- `PictureImport` imports `DrawPicture`/`DrawPictureFile` (QuickDraw). A QTIF file's image
  description names any QuickTime **image decompressor** (`'imdc'` component), and PICT opcode
  `0x8200` carries QuickTime-compressed data; QD.framework has `_AttemptToRegisterQuicktime` and
  `_gQTStdOpcodeProc` for that. The `'imdc'` set in `QuickTimeComponents.component` includes `.SGI`
  (SGIDecoder), `8BPS` (PhotoShopDeco), `fpix` (FlashPix Decompressor), `WRLE` (BMP), `gif `,
  `png `, `jpeg`, `kpcd` (Photo CD), `cvid`, `SVQ1/3`, `h261/h263`, `flic`, `msvc`, `smc `, `rle `,
  `rpza`, `qdrw`, `cmyk` and more. So **QTIF and PICT in a 32-bit process reach the QuickTime SGI,
  PSD and FlashPix decoders** even though ImageIO only routes PICT, QTIF and FPX to QuickTime.
  [verified locally that the components and hooks exist; that a crafted QTIF/PICT selects them is
  inferred from the QuickTime image-description model]
- **`/usr/sbin/pictd`** (i386, no sandbox) renders PICT for 64-bit AppKit (`NSPICTImageRep`) two ways,
  both seen in `otool -tV`: QuickDraw's `QDPictCreateWithProvider` / `QDPictDrawToCGContext`
  (i386-only exports of QD.framework), and `CGImageSourceCreateWithData` with a `kUTTypePICT` hint
  re-encoded to TIFF. pictd's ImageIO is i386, so the second path is the QuickTime `PictureImport`.
- QuickTime and QuickDraw parse embedded colour profiles themselves: QD.framework (i386) imports
  `CMOpenProfile`/`NCWNewColorWorld`, and `QuickTimeImporters` imports `CMOpenProfile` and
  `CGColorSpaceCreateICCBased`. These ICC parses happen **outside ImageIO** (relevant to M3, §5).

### 0.4 ColorSync 4.9.0 and sips [verified locally]

- ColorSync's CMM on 10.9 has the tag classes `CMMLutAtoBTag` (`mAB `), `CMMLutBtoATag` (`mBA `),
  `CMMLut8Tag` (`mft1`), `CMMLut16Tag` (`mft2`), `CMMCurveTag` (`curv`), `CMMParaCurveTag` (`para`),
  `CMMNamedColorTag` (`ncl2`), `CMMTextDescTag` (`desc`), `CMMTextTag`, `CMMXYZTag`,
  `CMMProfileSequenceDescTag`, `CMMMatrixGamutTag`, `CMMTechnologyTag`, plus `mluc` strings. There
  is no `mpet` (multiProcessElement) support.
- It contains the exact functions Project Zero named in 2021: `CMMLutTag::InitializeCurveTable`,
  `IsPureGammaCurve`, and `CMMNDimLinear<CMMCLUTMOutput<CMMCLUTnD>>::Interpolate` (§5).
- ImageIO funnels embedded profiles through `_ImageIO_CreateICCBasedColorSpaceWithProfileData` /
  `_ImageIO_CreateICCBasedColorSpaceWithProfile` / `_CGColorSpaceCacheCreateColorSpace` (and, in
  i386, `_CGColorSpaceCreateWithCopyOfData` for profiles returned by QuickTime). That is the natural
  choke point for M3.
- `/usr/bin/sips` (x86_64, ColorSyncEtc-266) has **its own ICC verifier/repairer** behind
  `--verify` and `--repair` (strings "Gridpoints value is not correct.", "'A' curves are missing.",
  "Curve data overruns tag length."), separate from ColorSync's CMM (§5).

---

## 1. Codec-library CVEs: library (covered) or Apple glue (still exposed)?

Rule used: an upstream-library CVE is covered by M1 whenever the vulnerable function is library code
(every upstream CVE listed in the four earlier docs is). The rows below are the ones Apple filed
under *ImageIO*, *CoreGraphics*, *Core Image* or *Image Processing* for these seven formats, where
the question "library or Apple glue?" is open. Upstream-only CVEs (libpng CVE-2014-9495 etc., giflib
CVE-2018-11489/11490, libtiff CVE-2015-8784 etc., OpenEXR and Kakadu rows) are all **M1** and are not
repeated.

### 1.1 JPEG

| CVE | Vulnerable code (public detail) | Code on 10.9.5? | Fixed on Mavericks? | Covered by | Notes / PoC |
|---|---|---|---|---|---|
| **CVE-2017-2432** (ZDI-17-188, ZDI-CAN-4329) | "handling of JPEG files … integer overflow before writing to memory". **No function, no write-up, no PoC, anonymous reporter** (reported 2016-12-12) [verified: ZDI-17-188, HT207615, HT207617] | **[unknown] but plausible.** Fixed in iOS 10.3 (C++ ImageIO) *and* Yosemite 10.10.5 / El Capitan 10.11.6 (C ImageIO, same generation as 1052), so it sits in code both lines share: either Apple's libjpeg 6b fork or the C-era JPEG plug-in logic carried into the C++ rewrite [inferred]. ImageIO-1052 has that C-era code: `_initImageJPEG`, `_copyImageBlockSetJPEG`, `_copyImageBlockSetJPEGTiles`, `__CGImagePluginInitThumbJPEGfromExif`; `_initImageJPEG` sign-extends 32-bit `imull` products into row-pointer offsets (`movslq` after `imull/divl`, the raw-data row setup) [verified locally that the code exists; not shown to be the bug] | **no** (Mavericks out of support; never listed) [verified] | **M7 narrowed, not provably covered** | The adapter now rejects `width×components` and `width×height×4` above `INT32_MAX`; generated 65,535-square headers fail cleanly on both architectures. Talos/ZDI/P0/GitHub/Exploit-DB searched: no public trigger [verified absence of public detail]. |
| CVE-2013-6629 | libjpeg `get_sos` | replaced | yes (10.9.2) | M1 | |
| CVE-2013-6630 | libjpeg `get_dht` | replaced | no | M1 | |
| CVE-2014-1319 | ImageIO JPEG buffer overflow | fixed in this binary | yes (10.9.3) [verified] | n/a | |
| CVE-2016-4673 | CoreGraphics JPEG (Marco Grassi), no function | **no**: 10.9 CoreGraphics has no JPEG decoder; `CGImageCreateWithJPEGDataProvider*`/`CGImageJPEGRep*` are thin wrappers over `dlsym`'d ImageIO pointers (`…DataProvider2.ptr__`) [verified locally]. Sierra-only fix [verified] | no | n/a (code absent) [inferred] | |
| CVE-2016-4681 | **Core Image** JPEG (Ke Liu), no function | **no**: 10.9 CoreImage's `-[CIImage initWithJPEGFile:]` calls `CGImageCreateWithJPEGDataProvider` / `CGImageSource*` [verified locally] | no | n/a (code absent) [inferred] | |
| CVE-2020-3827, CVE-2020-9887 (ZDI-20-1182) | AppleJPEG optimized parser / AppleVPA | **no**: neither framework exists on 10.9 [verified locally] | — | n/a | P0 "Fuzzing ImageIO" |
| CVE-2025-31251 (ZDI-25-304), 2025-43539, 2026-28956 | AppleJPEG | **no** [verified locally] | — | n/a | |
| CVE-2024-54499 (ZDI-25-165) | "parsing of JPG files … read past the end"; Apple: use-after-free | [unknown] (modern report, no function) | no | **unresolved** (M1 if libjpeg) | info-leak class |
| CVE-2021-30790 (ZDI-21-949) | see §3 | | | | |

### 1.2 PNG, GIF, TIFF

| CVE | Vulnerable code (public detail) | Code on 10.9.5? | Fixed on Mavericks? | Covered by | Notes / PoC |
|---|---|---|---|---|---|
| CVE-2015-5781, 5782 | ImageIO PNG/TIFF uninitialised memory ("improved memory initialization") | probably not: Yosemite-only fix while Mavericks was supported [inferred] | no | n/a [inferred]; info-leak only | HT205031 |
| CVE-2025-64505 | upstream libpng (`png_do_quantize`) adopted by Apple | replaced | no | M1 | |
| CVE-2017-2416 | `GIFReadPlugin::init` (C++), signed width/height bypass of size check | **no**: researcher says introduced in iOS 10 / 10.12; ImageIO-1052's GIF reader is C (`__CGImagePluginInitGIF`) [verified: flanker017 blog; locally the class is absent] | — | n/a | https://blog.flanker017.me/cve-2017-2416-gif-remote-exec/ |
| **CVE-2016-4631** (TALOS-2016-0171) | **Apple glue** in 10.11: `copyImageBlockSetTiledTIFF` sizes a buffer from tile dimensions clamped to the image, calls `_cg_TIFFReadTile` per sample, and libtiff's `DumpModeDecode` writes the full tile [verified: Talos report via agent] | **mechanism absent** [verified locally + inferred]: 1052 has no `copyImageBlockSetTiledTIFF`; its `_decodeTiledTIFF` `malloc`s exactly `TIFFTileSize()`, rejects `TIFFTileSize() > rowBytes*rows`, reads sample 0 only and `memcpy`s clamped row lengths. Apple also listed only El Capitan in the same SU 2016-004 that patched 10.9.5 | n/a | **not applicable** [inferred]; libtiff side anyway M1 | The report's geometry was modeled with generated structural tests; no public trigger was retained or executed |
| CVE-2015-3703 | ImageIO TIFF | fixed | yes (SU 2015-005) | n/a | |
| CVE-2015-5758 | ImageIO TIFF bounds check | probably not (Yosemite-only while 10.9 supported) [inferred] | no | n/a [inferred] | |
| CVE-2016-3619, 9533, 9535–9540 | upstream libtiff 4.0.7 update | replaced | no | M1 | |
| CVE-2022-1622, 3970, CVE-2023-6277, 52356 | upstream libtiff | replaced | no | M1 | |
| CVE-2020-9876 (ZDI-20-1183) | "TIF … write past the end", ImageIO; no function (Apple text says PDF) | [unknown] | no | **unresolved** (M1 if libtiff) | |
| CVE-2021-30662 (ZDI-21-891) | ImageIO TIFF OOB write; no function | [unknown] | no | **unresolved** | |
| CVE-2022-32897 | ImageIO "crafted tiff", memory corruption | [unknown] | no | **unresolved** | |
| ZDI-22-1295 (no CVE) | TIFF OOB read, Monterey 12.5 | [unknown] | no | unresolved (no CVE; info-leak) | |
| P0 1952 (no CVE found) | **Apple glue** `TIFFReadPlugin::DecodeBlocks` (C++): allocates w×h×3, decodes with `TIFFReadTile`'s size when BitsPerSample is missing | C++ function absent; 1052's C TIFF reader sizes its own buffers, analogous logic [unknown] | no | **unresolved** (not a CVE) | Model the described size mismatch with generated structural tests; no public trigger was retained or executed |

### 1.3 JPEG 2000, OpenEXR, Radiance

On 10.9 Apple's JP2 and EXR integration code lived **in the replaced dylibs** (§0.2), so Apple-glue
bugs there are mostly gone with M1; the ImageIO-side remainder is the geometry/band-copy code.

| CVE | Vulnerable code (public detail) | Code on 10.9.5? | Fixed on Mavericks? | Covered by | Notes |
|---|---|---|---|---|---|
| CVE-2024-23257 (ZDI-24-283), CVE-2024-44176 (ZDI-24-1283), CVE-2024-44215 (ZDI-24-1443) | "JP2 parsing" in ImageIO; no function; nothing ties them to Kakadu | Kakadu and Apple's `JP2LibDecompress` glue replaced; `_initImageJP2`/`_copyImageBlockSetJP2*` remain [verified locally] | no | **M1 (likely)** [inferred]; residual ImageIO JP2 glue [unknown] | |
| CVE-2020-3880 (P0 1988) | Apple's copy/integration of OpenEXR ("not reproducible in upstream") | in libOpenEXR.dylib on 10.9 (`__cg_EXRProcs` adapter) → replaced [inferred] | no | M1 [inferred] | P0 blog |
| CVE-2020-9875 (ZDI-20-938), CVE-2021-1743 (ZDI-21-147) | EXR integer overflow in "ImageIO framework"; no function | Apple EXR adapter replaced; `__CGImagePluginInitOpenEXR`/`_copyImageBlockSetOpenEXR` remain [verified locally] | no | **M1 (likely)** [inferred]; residual glue [unknown] | |
| CVE-2023-32372 (ZDI-23-1225), CVE-2023-32384 (ZDI-23-1226) | Apple's closed-source `libAppleEXR.dylib` (per the credited researcher, Meysam Firouzi) | **no** (libAppleEXR does not exist on 10.9) [verified: r00tkitsmm blog; locally absent] | — | n/a | https://r00tkitsmm.github.io/fuzzing/2024/03/29/iOSImageIO.html |
| CVE-2016-4629 (TALOS-2016-0180), 4630 (TALOS-2016-0181) | `exrReadRGBFloat` wrapper in libOpenEXR.dylib; `B44Compressor::uncompress` | fixed and replaced | **yes** (SU 2016-004) | n/a | |
| CVE-2016-4632 | EXR "memory consumption" DoS | [unknown] | no (El Capitan only) | DoS only | |
| CVE-2020-11758–11765 | upstream OpenEXR | replaced | no | M1 | |
| CVE-2006-3501 | Radiance integer overflow | fixed; whole reader replaced | yes | M1 | |

**Verdict for Q1.** Every attributed codec CVE is covered by M1 or absent from 10.9, **except**
CVE-2017-2432 (location unknown, plausibly present) and a small set of modern ImageIO TIFF/JPEG
reports with no public location (CVE-2020-9876, 2021-30662, 2022-32897, 2024-54499). None of the
latter has any evidence of 10.9-era code; CVE-2017-2432 does.

---

## 2. QuickTime paths reachable through 32-bit ImageIO and pictd

Reachability: only **32-bit (i386) processes** that hand an untrusted image to ImageIO, plus
`pictd` for PICT opened by any AppKit app (Preview, TextEdit, Mail, Safari's NSImage paths). Safari's
WebProcess, QuickLook (`QuickLookSatellite`), Spotlight (`mdworker`) and Preview are x86_64, where
the PICT/QTIF/FPX records are stubs. [verified locally for the stubs; process architectures
inferred from the 10.9 defaults]

### 2.1 QuickTime image-importer CVEs and their Mavericks status

"Available for" lines were read from the bulletins [verified]. The local check in §0.1 (QuickTime
components built 2015-10-27, not in the SU 2016-004 BOM) independently confirms that none of the
2016 QuickTime fixes is on this machine [verified locally].

| CVE | Format / QuickTime code | Bug | Bulletin: "Available for" | Code on 10.9.5? | Fixed on Mavericks? | Covered by | Trigger / PoC |
|---|---|---|---|---|---|---|---|
| CVE-2016-1767 | FlashPix (`FlashPixImport` / `fpix` decompressor, `QuickTimeComponents.component`) | memory corruption | HT206167 (10.11.4 / SU 2016-002): "OS X El Capitan v10.11 to v10.11.3" | yes [inferred: same QuickTime 7 component, 2015 build] | **no** [verified] | **not covered** (QuickTime, outside ImageIO; §7.1) | public sample not retained or executed |
| CVE-2016-1768 | FlashPix (same) | memory corruption | HT206167, same | yes [inferred] | **no** [verified] | **not covered** (QuickTime, outside ImageIO; §7.1) | public sample not retained or executed |
| CVE-2016-1769 | Photoshop (`PhotoShopImport` `8BPS` / `PhotoShopDeco`) | out-of-bounds read | HT206167, same | yes [inferred] | **no** [verified] | **not covered** (QuickTime, outside ImageIO; §7.1) | public sample not retained or executed |
| CVE-2016-4596, 4597, 4600, 4602 | FlashPix (same) | memory corruption ("multiple") | HT206903 (10.11.6 / SU 2016-004): "OS X El Capitan v10.11 and later" | yes [inferred] | **no** [verified]; SU 2016-004 *did* ship for 10.9.5 but excluded these | **not covered** (QuickTime, outside ImageIO; §7.1) | none public (credit Ke Liu, Tencent Xuanwu) |
| CVE-2016-4599 | Photoshop (QuickTime) | memory corruption | HT206903: "OS X El Capitan v10.11 and later" | yes [inferred] | **no** [verified] | **not covered** (QuickTime, outside ImageIO; §7.1) | none public |
| CVE-2016-4601 | SGI (`SGI Import` / `SGIDecoder`) | memory corruption | HT206903: "OS X El Capitan v10.11 and later" | yes [inferred] | **no** [verified] | **not covered** (QuickTime, outside ImageIO; §7.1) | none public |
| CVE-2016-4598 | QuickTime "image" (format not stated) | memory corruption | HT206903: "OS X El Capitan v10.11 and later" | [unknown] which importer | **no** [verified] | **NOT COVERED** (attributed to QuickTime image processing, format unknown) | none public |
| CVE-2015-3669 | SGI (QuickTime) | fixed-size heap overflow | QuickTime 7.7.7 for **Windows** only (HT204947, "Windows 7 and Windows Vista"); absent from the Mac bulletin HT204942 | [unknown] whether the Mac code shares it | [unknown] | **NOT COVERED if affected** | ZDI-15-292 (credit kdot) |
| CVE-2015-3661 | SGI (QuickTime) | data exceeds header bounds | HT204942 (10.10.4 / SU 2015-005): "…OS X Mavericks v10.9.5…" | — | **yes** [verified] | n/a | ZDI-15-277 |
| CVE-2015-3662, 3663 | GIF (QuickTime) | OOB write | HT204942, includes Mavericks | — | **yes** [verified] | n/a | ZDI-15-280, ZDI-15-279 |
| CVE-2014-1249 | PSD (QuickTime) | buffer overflow | HT6150 (10.9.2): "…OS X Mavericks 10.9 and 10.9.1" | — | **yes** [verified] | n/a | — |
| CVE-2012-0671, 2012-3757 (PICT), 2012-3755 (Targa), 2013-0987 (QTIF), 2013-0988 (FPX), 2013-1020/1021 | QuickTime 7.7.2–7.7.4 | various | 10.8.x / QuickTime 7.7.x, before 10.9 shipped | — | inherited fix [inferred from NVD dates] | n/a | ZDI-13-119 etc. |

Not image importers (movie/audio/plugin atoms) and therefore out of scope: the 2014–2015 QuickTime
`stsz/ftab/dref/ldat/ttfo/mvhd/esds/mdat/url/3GPP` bugs (all fixed on Mavericks), CVE-2014-4351
(m4a, Yosemite-only) and CVE-2016-1848 (`mdat`, El Capitan-only). The QuickTime 7.7.8/7.7.9 Windows
CVEs (CVE-2015-7085–7092, 7117, 5785, 5786) and the unpatched Windows ZDI-16-241/242 are movie bugs.
[verified, agent read of HT205638/HT205046/HT204947 and ZDI]

### 2.2 QuickDraw / pictd

No QuickDraw Manager CVE was published after CVE-2013-0975 (fixed in 10.8.4, before 10.9), and no
CVE names `pictd`. [verified: NVD keyword search] So **no publicly known, attributed QuickDraw or
pictd PICT CVE is unfixed on 10.9.5.** The 2020–2021 ImageIO `decodePICT` CVEs do not apply
(`imageio-internal.md` §2 correction). Caveat for the threat model, not the CVE criterion: QD.framework
dates from 2013-08-24, has never been patched, and PICT in pictd can reach the QuickTime decoders of
§2.1 through opcode `0x8200` [inferred], so a pictd PICT can be a *carrier* for the unfixed QuickTime
SGI/PSD/FlashPix bugs above.

---

## 3. CoreGraphics image (non-PDF) CVEs

Local facts [verified locally]: 10.9 CoreGraphics links no codec; it `dlopen`s
`/System/Library/Frameworks/ImageIO.framework` and calls `CGImageSourceCreateWithDataProvider` /
`CGImageSourceCreateImageAtIndex` for `DCTDecode`/`JPXDecode` and for
`CGImageCreateWithJPEG(2000)DataProvider`. Its own image decoding is the raw-bitmap path
(`img_decode_read`, `decode_byte_8bpc_3`, …). AppKit's `__NSCreateImageRefFromJPEGData` calls
`CGImageCreateWithJPEGDataProvider2`. So on 10.9 **neither CoreGraphics nor AppKit contains a JPEG
parser**.

| CVE | Public detail | Code on 10.9.5? | Reachable from an image file? | Fixed on Mavericks? | Covered by |
|---|---|---|---|---|---|
| CVE-2021-30790 (ZDI-21-949, also ZDI-21-950) | ZDI: "CoreGraphics JPG file parsing … write past the end" (credit hjy79425575); Apple files it under **AppKit**, "addressed by removing the vulnerable code" (HT212602); ZDI-21-950 is an AppKit **PDF** OOB read with the same CVE [verified] | **No JPEG parser exists in 10.9 CoreGraphics or AppKit** [verified locally]; what Apple removed in 11.5 is not public. Any JPEG bytes on 10.9 end in ImageIO + libjpeg-turbo | if present, yes | no | **n/a for the JPEG decode** [inferred]; the removed AppKit code is [unknown] |
| CVE-2024-23286 (ZDI-24-578) | ZDI: "CoreGraphics framework … read past the end of an allocated buffer", no format; Apple (HT214084): ImageIO buffer overflow, "processing an image" | [unknown] | [unknown] | no | **unattributed format → out of scope** (counted in §6) |
| CVE-2025-24210 (ZDI-25-195) | ZDI: CoreGraphics OOB read, no format; Apple (122373): ImageIO "logic error", "parsing an image" | [unknown] | [unknown] | no | **unattributed format → out of scope** |
| CVE-2020-29616 (ZDI-21-070) | ZDI: CoreGraphics "image parsing" OOB read; Apple: ImageIO memory corruption | [unknown] | [unknown] | no | **unattributed format → out of scope** |
| CVE-2016-4637 (TALOS-2016-0186) | BMP: `img_decode_read` → `decode_byte_8bpc_3`, sign-extended row index, height unchecked [verified] | functions present; CoreGraphics built 2016-06-30 (SU 2016-004) [verified locally] | yes | **yes**: 103526 "Available for: OS X Mavericks v10.9.5" [verified] | n/a (fixed); keep as regression test |
| CVE-2016-4673 | CoreGraphics JPEG | no (§1.1) | — | no | n/a |
| CVE-2017-2417 | CoreGraphics infinite recursion (DoS), no format | [unknown] | [unknown] | no | unattributed, DoS → out of scope |
| CVE-2018-4194 | CoreGraphics OOB read via web content, no format | [unknown] | [unknown] | no | unattributed → out of scope |
| CVE-2018-4085 (ZDI-18-237) | QuartzCore `render_mask` heap overflow | QuartzCore (Core Animation), not an image-file parser | not from an image file [inferred] | no | out of scope |

**Verdict for Q3.** No attributed, non-PDF CoreGraphics image CVE is both present on 10.9 and
uncovered. CVE-2024-23286, CVE-2025-24210 and CVE-2020-29616 have a component but no format; they
belong with the unattributed set. **This corrects `imageio-internal.md` §8.2**, which filed
CVE-2021-30790, 2024-23286 and 2025-24210 in the PDF/JBIG2 table (and called 2024-23286 RCE; ZDI
rates it a 3.3 OOB read). They are image-path items, and 30790's JPEG decoder does not exist on 10.9.

---

## 4. SGI, PSD, MPO

**Code on 10.9.5 [verified locally].** All three are native ImageIO C code in both architectures
(not QuickTime): SGI `__CGImagePluginInitSGI` (x86_64 896 B / i386 862 B) + `_copyImageBlockSetSGI`
(4.3 KB); PSD `__CGImagePluginInitPSD` (4.3 KB) + `_copyImageBlockSetPSD` (5.1 KB) +
`__CGImagePluginInitThumbPSD` + `_readPhotoshopImageResource`; MPO `__CGImagePluginInitMPO`,
`_ExamineMPOFile`, `_MPOFile::processData`, `_MPExtension::processData` (1 KB). The MP-index parser
is reached **only** from the MPO record (`__CGImagePluginAddSourcePropsMPO` and
`__CGImagePluginCountMPO` → `_ExamineMPOFile`), not from the JPEG plug-in, so M4 replacing the MPO
record removes it. [verified locally, call graph from `otool -tV`]

Whether each modern bug exists in the 2013 code is **[inferred]** for every row: the 2024–2026 ZDI
advisories give only the bug class, and modern ImageIO's readers were rewritten in C++. The safe
reading for the user's criterion is "assume present", and M4 makes the question moot for ImageIO's
copies because Apple's parsers no longer run.

| CVE | Format / code | Bug | Fixed in ("Available for") | Mavericks fixed? | Code on 10.9.5? | Covered by | Trigger detail / PoC |
|---|---|---|---|---|---|---|---|
| CVE-2016-4682 | ImageIO SGI | OOB read → memory disclosure | macOS 10.12 (support.apple.com/103424); SU 2016-005 (HT207275): "OS X Yosemite v10.10.5 and OS X El Capitan v10.11.6" | **no** [verified] | yes [inferred: same SGI reader generation, Yosemite was affected] | **M4** | none public; credit Ke Liu (Tencent Xuanwu) |
| CVE-2016-4683 | ImageIO SGI | "multiple" OOB read+write → RCE | 10.12.1 (HT207275): "OS X El Capitan v10.11.6" | **no** [verified] | yes [inferred] | **M4** | none public; credit Ke Liu |
| CVE-2026-20675 | ImageIO SGI (ZDI-26-174) | integer overflow before write → RCE (CVSS 7.8; Apple says information disclosure) | macOS 26.3 / 15.7.4 / 14.8.4 (126347) | **no** [verified] | [inferred] | **M4** | none public; credit George Karchemsky (ZDI) |
| CVE-2026-20634 | ImageIO SGI (ZDI-26-175) | OOB read | macOS 26.3 (126347) | **no** [verified] | [inferred] | **M4** | none public; Karchemsky |
| CVE-2015-1139 | ImageIO `.sgi` | memory corruption → RCE | 10.10.3 / SU 2015-004 (HT204659): "OS X Mountain Lion v10.8.5, OS X Mavericks v10.9.5, …" | **yes** [verified] | fixed in this binary | n/a (keep as regression test) | none public |
| CVE-2015-3661, 3669; CVE-2016-4601 | **QuickTime** SGI | see §2.1 | §2.1 | 3661 yes; 3669 unknown; 4601 **no** | QuickTime, not ImageIO | **not covered** (QuickTime, outside ImageIO; §7.1) | ZDI-15-277, ZDI-15-292 |
| CVE-2024-40777 | ImageIO PSD (ZDI-24-1313) | heap buffer overflow → RCE (7.8) | macOS 14.6 (HT214119) | **no** [verified] | [inferred] | **M4** | none public; credit "wac" |
| CVE-2016-4599, CVE-2016-1769 | **QuickTime** PSD | §2.1 | §2.1 | **no** | QuickTime | **not covered** (QuickTime, outside ImageIO; §7.1) | public sample not retained or executed |
| CVE-2023-42888 | ImageIO MPO (ZDI-24-206) | OOB read → info leak (3.3) | macOS 14.2 / 13.6.4 / 12.7.3 (HT214036) | **no** [verified] | [inferred: `_MPExtension` MP-index parser present] | **M4** | none public; credit Michael DePlante (ZDI) |

No other attributed ImageIO PSD or MPO CVE was found for 2010–2026 [verified: ZDI title index
2016–2026 and bulletin sweep]; earlier PSD CVEs were QuickTime (CVE-2014-1249, fixed on 10.9).

**Regression tests for the M4 plug-ins.** No public sample or PoC exists for any ImageIO SGI, PSD or
MPO CVE above (GitHub, Exploit-DB, ZDI and researcher sweeps found none). The ZDI texts name only the
bug class, so tests must be synthesised from the format's attacker-controlled fields:

- **SGI** (CVE-2016-4682/4683, 2026-20675/20634, 2015-1139): RLE start/length tables
  (`ysize*zsize` entries each) with offsets or lengths beyond the file; run lengths that overrun the
  row (`xsize`); `xsize*ysize*zsize*bpc` overflowing 32 bits (the 2026 "integer overflow before
  write"); `zsize` 0 or > 4 with `colormap` combinations; `bpc` not 1/2; `dimension` 1/2/3
  mismatching `ysize/zsize`; verbatim files shorter than the declared plane size; a row decoded twice
  via aliased table entries.
- **PSD** (CVE-2024-40777, plus QuickTime CVE-2016-1769/4599 patterns): channel count 0 or > 56;
  width/height × depth overflow (depth 1/8/16/32, PSB sizes in a PSD header); colour-mode-data,
  image-resources and layer-and-mask section lengths beyond the file or wrapping 32 bits; PackBits
  row byte-count table (`channels*height` 16-bit counts) with counts exceeding the row or file; RLE
  runs crossing row ends; image resource (`8BIM`) blocks whose length overruns (the binary even
  carries the guard string "Corrupt 8BIM data. Reported 8BIM length (%zu bytes) exceeds actual
  length"); embedded JPEG thumbnail resource 1036/1033 with bogus sizes (`InitThumbPSD`).
- **MPO** (CVE-2023-42888): APP2 `MPF` with an MP Index IFD whose entry count, `MPEntry` count,
  value offsets or individual-image offsets/sizes point past the APP2 segment or the file; big- vs
  little-endian MP header; offsets relative to the MP header that wrap; an image count larger than
  the entries present.
- Exercise both architectures with generated SGI/PSD/MPO structures and mutations.

The final generated matrix covers SGI raw/RLE at 8/16 bits, bounded two-frame MPO, and PSD bitmap,
gray, indexed, RGB, CMYK, duotone and Lab composites using raw, RLE, ZIP and ZIP prediction at
1/8/16/32 bits. Both architectures produce identical rendered hashes. Two real 16/32-bit PSDs
match Apple's rendered hashes; their EXIF/IPTC/XMP property dictionaries and metadata-copy tag
sets are preserved (the replacement additionally exposes the GPS reference tags already present in
the property dictionary). Six hundred SGI/MPO/PSD mutations plus 200 mutations of the real
metadata-rich PSDs ran on both architectures without a crash or hang. **[verified locally,
2026-11-26].**

---

## 5. ICC profiles / ColorSync

### 5.1 The main correction: most 2024–2025 "ICC Profile Parsing" ZDI CVEs are in `sips`, not ColorSync

Apple's bulletins file CVE-2024-44236, 44237, 44279, 44281, 44283 and 44284 under the **`sips`**
component (macOS 15.1, support.apple.com/121564) [verified, read myself], and CVE-2025-24185,
24139, 43239 and 43380 likewise under `sips` [verified by the agent, bulletins 122068, 124149,
125635]. The only public write-up (ZDI blog, 2025-05-07, CVE-2024-44236) places the bug in
`sub_1000194D0` of **sips-307**, i.e. code inside the `/usr/bin/sips` executable [verified].

The 10.9 `/usr/bin/sips` (ColorSyncEtc-266, built 2013-08-24, never updated) contains the **same
routine** [verified locally, `otool -tV /usr/bin/sips`]: the profile verifier/repairer reached from
`--verify` / `--repair` (function at `0x100009378`, called from the option dispatcher at
`0x10000456d`/`0x1000045ca`, which follows `ColorSyncProfileCreateWithURL`), with the `mAB `/`mBA `
check at `0x10000c554`–`0x10000c74e`:

```
10000c69a  bswapl %eax              ; eax = offsetToCLUT (tag+0x18)
10000c69c  cmpl   %r12d, %eax       ; r12d = tag size
10000c69f  jbe    0x10000c6ab       ; offset <= size passes (== size is accepted)
10000c6be  movb   (%rax,%rsi), %bl  ; read grid byte i, i = 0..15
10000c6d5  movb   $0x0, (%rax,%rsi) ; zero grid bytes i >= nInputChannels
10000c719  movb $0, 0x13(...); movw $0, 0x11(...)  ; also writes precision padding
```

That is exactly the CVE-2024-44236 mechanism (offsetToCLUT equal to the tag length → read and zero
up to 16(+4) bytes past the heap buffer). The same routine's `curv` walk computes
`(2*count+15) & ~3` in 32 bits and adds it to a 32-bit running offset (`0x10000c606`–`0x10000c628`),
the wrap pattern of CVE-2021-30942 [verified locally; no CVE is attributed to sips for it].

**Coverage consequence.** M3 does not reach this code, and sips is outside ImageIO, so these
CVEs are **not covered**. The verified entry points are `sips --verify` and `sips --repair` run on an
attacker-supplied profile, a command-line operation rather than opening an image. Whether
arbitrary *image* operations reach this routine remains [unknown].

### 5.2 Per-CVE table

| CVE | Component | Tag / structure | Mechanism | Fixed in | Mavericks fixed? | Code on 10.9.5? | Covered by | PoC / write-up |
|---|---|---|---|---|---|---|---|---|
| **CVE-2024-44236** (ZDI-24-1445) | sips | `mAB ` / `mBA ` **offset to CLUT** | check is `offsetToCLUT <= tagSize`; == size passes; 16 grid bytes read, those ≥ nInputChannels zeroed → 16 B OOB read/write | 15.1 / 14.7.1 / 13.7.1 | no | **yes** [verified locally, above] | **not covered** (sips, outside ImageIO) | ZDI blog [1]; public generator not retained or executed |
| CVE-2025-24185 (ZDI-25-196) | sips | `mAB `/`mBA ` [inferred: described as a 44236 variant] | OOB write | 15.3 / 14.7.3 / 13.7.3 | no | [inferred] yes | **not covered** (sips, outside ImageIO) | none |
| CVE-2024-44284 (ZDI-24-1451) | sips | [unknown] | OOB write | 15.1 | no | [unknown] | **not covered** (sips, outside ImageIO) | none |
| CVE-2025-43239 (ZDI-25-678), CVE-2025-43380 (ZDI-25-1008) | sips | [unknown] | OOB write | 15.6 / 14.7.7; 26.1 / 15.7.2 / 14.8.2 | no | [unknown] | **not covered** (sips, outside ImageIO) | none |
| CVE-2024-44237, 44279, 44281, 44283 (ZDI-24-1446/1447/1448/1450); CVE-2025-24139 (ZDI-25-167) | sips | [unknown] | OOB read | 15.1; 15.3 | no | [unknown] | **not covered** (sips, outside ImageIO) | none |
| CVE-2023-32443 | sips | [unknown] | OOB read | 13.5 / 12.6.8 / 11.7.9 | no | [unknown] | **not covered** (sips, outside ImageIO) | none |
| **CVE-2021-30942** (P0 42451347) | **ColorSync** | `curv` inside `mAB `/`mBA ` A/B/M curve sets | `CMMLutTag::InitializeCurveTable`: `len = (2*count+15)&~3` in 32 bits, `offset+len` wraps (count 0x7FFFFFF4 at offset 0x20 → 0x14 passes) → OOB read (crash in `IsPureGammaCurve`) | 12.1 / 11.6.2 / Catalina SU 2021-008 | no | **yes**: 10.9 `InitializeCurveTable` has `leal 0xf(%rax,%rax),%r15d; andl $-4,%r15d; leal (%r15,%r13),%eax; cmpq %rax,0x20(%rbx)` at `0x2d1fa`–`0x2d207` [verified locally] | **M3** for ImageIO (trigger tested: `tests/gen/icc_cve.py`); pictd and the QuickTime routes **not covered** | P0 tracker with `.icc` + JPEG/PNG/TIFF attachments [3] |
| **CVE-2021-30917** (P0 42451346) | ColorSync | `A2B0`/`B2A0` of type `mBA `/`mAB ` with **input-channel count 0** | loop that sets index `y` never runs; uninitialised `y` used in `CLUT.DataPoints[2*x*y]` in `CMMNDimLinear<…>::Interpolate` → wild read (leaks memory as colours) | 12.0.1 / 11.6.1 | no | **yes** [inferred]: `CMMNDimLinear<CMMCLUTMOutput<CMMCLUTnD>>::Interpolate` present [verified locally] | **M3** for ImageIO (trigger tested: `tests/gen/icc_cve.py`); pictd and the QuickTime routes **not covered** | P0 tracker with attachments [4] |
| CVE-2022-26730 | ColorSync | `mAB `/`mBA ` curve tables (`InitializeCurveTable`, `curv`/`para`); described as incomplete fix of 30942 | OOB | Ventura 13 | no | [inferred] yes (same function) | **M3** for ImageIO; pictd and the QuickTime routes **not covered** | https://srd.cx/cve-2022-26730/ ; public artifacts not retained or executed |
| CVE-2021-30926 | ColorSync | [unknown] | memory corruption (Jeremy Brown) | 11.6.1 / Catalina 2021-007 | no | [unknown] | **M3** if the affected structure is admitted (ImageIO only) | none |
| CVE-2022-22584 (ZDI-22-510) | ColorSync | [unknown] ("parsing of ICC images") | OOB read | Monterey 12.2 | no | [unknown] | **M3** if the affected structure is admitted (ImageIO only) | none |
| CVE-2026-112429 | ColorSync | [unknown] (Jurczyk, P0) | OOB read | Tahoe 26.7.2 / Sequoia 15.8.2 | no | [unknown] | **M3** if the affected structure is admitted (ImageIO only) | P0 issue not found |
| ZDI-22-1289 (no CVE) | **vImage** ICC | [unknown] | OOB read | Monterey 12.3 | no | **no**: 10.9 vImage has no ICC parser (only `vImageConverter_CreateWithColorSyncCodeFragment`) [verified locally] | n/a | none |
| CVE-2011-0200 (ZDI-11-228) | ColorSync | `ncl2` (namedColor2Type) | integer overflow in allocation size from the tag, then copy | 10.6.8 / SU 2011-004, "Available for: Mac OS X v10.5.8, Mac OS X Server v10.5.8" | n/a: **10.6+ not affected** [verified] | n/a | n/a (keep `ncl2` count×(32+2·(3+nDevice)) check anyway) | advisory only |
| CVE-2015-3723 (ZDI-15-285) | CoreGraphics (iOS 8.4), ICC in PDF | `curv` | "parsing of 'curv' types" | iOS 8.4 only; **no OS X bulletin** (absent from 10.10.4, 10.10.5, 10.11) [verified] | **no** | [unknown] (iOS CoreGraphics; 10.9 parses `curv` in ColorSync `CMMCurveTag`) | M3 for images; PDF out of scope | advisory only |
| CVE-2015-3724 (ZDI-15-282) | CoreGraphics (iOS 8.4) | **tag table / tag count** | "parsing of the tag table" | iOS 8.4 only; no OS X bulletin [verified] | **no** | [unknown] | M3 for images | advisory only |
| CVE-2024-44297 | ImageIO | **not ICC** ("maliciously crafted message", DoS) [verified, 121564] | — | 15.1 | no | — | unattributed → out of scope | — |

[1] https://www.zerodayinitiative.com/blog/2025/5/7/cve-2024-44236-remote-code-execution-vulnerability-in-apple-macos
[2] https://desecurity.github.io/hacktricks/binary-exploitation/arbitrary-write-2-exec/aw2exec-sips-icc-profile.html (its fix versions are wrong)
[3] https://project-zero.issues.chromium.org/issues/42451347
[4] https://project-zero.issues.chromium.org/issues/42451346

### 5.3 ICC paths that bypass M3 [verified locally]

M3 hooks profiles "opened through ImageIO" (the `_ImageIO_CreateICCBasedColorSpaceWithProfile*`
choke point of §0.4). These ColorSync callers on the image-open path do **not** go through it:

| Path | Evidence | Reached by |
|---|---|---|
| QuickDraw PICT colour-profile comments | QD.framework (i386) `_MyCommentProc` → `CMOpenProfile`; `_StartPictMatching`/`_NCMBeginMatching` → `NCWNewColorWorld` | pictd rendering any PICT for AppKit (`QDPictDrawToCGContext`) and 32-bit QuickTime `PictureImport` |
| QuickTime importers | `QuickTimeImporters` imports `CMOpenProfile`, `CGColorSpaceCreateICCBased`, `GraphicsImportGetColorSyncProfile` | 32-bit ImageIO's PICT/QTIF/FPX records; QTKit's i386 helper |
| `sips --verify` / `--repair` | §5.1 | command line / scripts |

These routes are outside M3's reach and are **not covered** (M5 was withdrawn; see §7.1).

### 5.4 What the rebuilder (M3) must refuse or regenerate

From the tag-level detail above (ColorSync 4.9 parses exactly the tag types of §0.4):

1. **Tag table:** `128 + 4 + 12·n ≤ size`; every `offset+size ≤ size` computed in 64 bits; no
   overlaps; sane tag count (CVE-2015-3724).
2. **`mAB ` / `mBA `:** every sub-offset 0 or `offset + structure ≤ tagSize` *strictly* (refuse
   `offsetToCLUT == tagSize`, CVE-2024-44236/2025-24185); input and output channels 1–15 matching
   the header colour spaces, **refuse 0** (CVE-2021-30917); CLUT grid ≥ 2 for used inputs, bytes
   past `nInput` in the 16-byte grid array zero, precision 1 or 2, `∏grid × out × precision` in
   64 bits and inside the tag; retain the payload only after the complete nested layout validates.
3. **`curv`** (standalone and inside A/B/M curve sets): `12 + 2·count` in 64 bits ≤ the element's
   space; cap count (e.g. 4096); count 0/1 as gamma (CVE-2021-30942, 2022-26730, 2015-3723).
4. **`para`:** function type 0–4 and size matching the parameter count.
5. **`mft1` / `mft2`:** channels, `grid^in × out`, table entry counts in 64 bits (no CVE names
   these; inferred hardening).
6. **`ncl2`:** `count × (32 + 2·(3 + nDevice))` in 64 bits, `nDevice ≤ 15` (CVE-2011-0200 class).
7. **Everything else** (`mpet`, unknown types, private tags): drop it.

The implemented rebuilder also requires the transform signatures appropriate to the profile class
(`A2B0`, and `B2A0` for printer/colour-space profiles). All 16 installed system/local profiles
rebuild into profiles accepted by both ColorSync and CoreGraphics. Each profile then passed 10,000
deterministic mutations on each architecture (320,000 total); every mutation the structural parser
accepted rebuilt into a profile accepted by both constructors. **[verified locally, 2026-11-26].**

---

## 6. Anything else reachable by opening a (non-PDF) image

| CVE / item | Component / format | Code on 10.9.5? | Fixed on Mavericks? | Covered by | Notes |
|---|---|---|---|---|---|
| CVE-2016-4637 | CoreGraphics BMP | yes | **yes** (SU 2016-004, "Available for: OS X Mavericks v10.9.5") [verified] | n/a | §3 |
| CVE-2015-5935–5939 | ImageIO image metadata | yes | **yes** (SU 2015-007, "Available for: OS X Mavericks v10.9.5") [verified] | n/a | no later metadata/EXIF/IPTC/XMP CVE is format-attributed [verified: bulletin + ZDI sweep] |
| CVE-2015-7053 | ImageIO image | — | **yes** (SU 2015-008) | n/a | |
| CVE-2016-4681 | Core Image JPEG | no JPEG decoder in 10.9 CoreImage [verified locally] | no | n/a | §1.1 |
| CVE-2021-30701 (ZDI-21-792/793) | **vImage** PICT | **no**: 10.9 vImage has no PICT code [verified locally] | — | n/a | the ImageIO half of 30701 is the absent `decodePICT` |
| ZDI-22-1289 | vImage ICC | no [verified locally] | — | n/a | §5 |
| CVE-2021-30788 | FontParser, "maliciously crafted tiff file", DoS / memory disclosure | [unknown] whether 10.9 FontParser parses TIFF itself (embedded bitmaps in fonts) | no | **unresolved** (not an image-open path; needs a font) | low |
| CVE-2016-4598 | QuickTime "image" | §2.1 | no | **NOT COVERED** | §2.1 |
| ICO/CUR, ICNS, TGA, XBM, PNTG | ImageIO internal | yes | — | n/a | **no attributed CVE** of any year after 2011 (XBM CVE-2011-0181 was fixed long before 10.9) [verified: ZDI index 2016–2026, bulletins] |
| Spotlight `Image.mdimporter`, QuickLook `Image.qlgenerator`, Preview | wrappers over ImageIO | yes | — | inherit M1/M3/M4 | no image-decoding CVE distinct from ImageIO found [verified: bulletin sweep] |
| NSImage reps: `NSBitmapImageRep` (ImageIO), `NSPICTImageRep` (pictd, §2), `NSEPSImageRep` (CoreGraphics PostScript) | AppKit | yes | — | — | EPS is PostScript, same out-of-scope bucket as PDF; no attributed EPS image CVE found |
| QTKit (`com.apple.qtkitserver`, i386 helper) | QuickTime 7 importers opened as "movies" | yes [verified locally: `com.apple.qtkitserver` is i386 and links QuickTime.framework 2826.34] | — | — | a second route to the §2.1 QuickTime SGI/PSD/FlashPix bugs when a QTKit client (e.g. QuickTime Player) opens a still image; [inferred] |
| WebP, HEIC, KTX, DDS, PVR, ASTC, PPM, AVIF, JPEG XL, USD textures | — | **no** Apple decoder on 10.9 (ImageIO Plus adds its own WebP/AVIF/JXL/HEIF readers, outside this audit) | — | n/a | `jp2-exr-imageio.md` §3.1 list |

**Unattributed CVEs (out of scope, counted only).** From `imageio-internal.md` §9: about **123**
ImageIO CVEs fixed after 2016-07-18 with no public format (61 of them RCE-class), plus **7**
CoreGraphics ones. This audit moves CVE-2024-23286, CVE-2025-24210 and CVE-2020-29616 (component
named by ZDI as CoreGraphics, no format) into that bucket. [verified counts from the
earlier bulletin parse; not re-counted here]

---

## 7. Residual coverage limits

### 7.1 Not covered

| CVE | Route | Why it remains | Narrowest further measure |
|---|---|---|---|
| CVE-2016-1767/1768/1769, 2016-4596/4597/4599/4600/4601/4602; CVE-2015-3669 if its Mac code is affected (QuickTime 7 FlashPix, PSD, SGI) | 32-bit processes opening PICT, QTIF or FPX through ImageIO (its i386 records hand these to QuickTime); pictd rendering a PICT that carries QuickTime-compressed data (opcodes `0x8200`/`0x8201`) for 64-bit AppKit apps; direct QTKit/QuickTime clients | the vulnerable code is QuickTime's, outside ImageIO. Disabling the i386 records would remove PICT, QTIF and FPX from 32-bit apps; guarding pictd meant modifying an Apple executable outside ImageIO. Both were withdrawn | (a) inside ImageIO: wrap the i386 PICT/QTIF/FPX records to refuse only QuickTime payloads that name the FlashPix, Photoshop or SGI decoders (FPX itself is FlashPix, so 32-bit FPX would go); (b) for pictd: libImageIOPlus, which loads into pictd through ImageIO, could filter `QDPictCreateWithProvider` in-process without modifying pictd |
| CVE-2016-4598 | QuickTime "image", format not stated | the affected importer is unknown | identify the format/importer first |
| ColorSync CVE-2021-30942, 2021-30917, 2022-26730 via PICT | pictd/QuickDraw `_MyCommentProc` → `CMOpenProfile`; 32-bit QuickTime importers | ColorSync reached outside ImageIO's ICC hooks | as (b) above, stripping profile comments |
| sips CVE-2024-44236 and family (§5.2) | `sips --verify` / `--repair` on an attacker-supplied profile | sips's own verifier; outside ImageIO, and a command-line operation rather than opening an image | none within ImageIO |
| CVE-2024-54499 and any other unattributed JPEG-glue flaw | ImageIO JPEG glue | M7 closes two plausible signed-product overflows, but CVE-2017-2432 and later unattributed reports have no public function or sample | continue targeted generated JPEG fuzzing; a replacement JPEG record would be the broad boundary |

### 7.2 Unresolved: location unknown, not provably covered

| CVE | What is missing | Narrowest measure |
|---|---|---|
| **CVE-2017-2432** (JPEG, integer overflow before write, RCE) | no public function; fixed in both C-era Yosemite/El Capitan and iOS 10.3, so code that 10.9 shares; libjpeg or ImageIO JPEG glue | in the M1 libjpeg-turbo shim, reject JPEGs whose `output_width × output_components` or `output_width × output_height × 4` does not fit in 31 bits (closes the 32-bit `imull` → `movslq` row-offset arithmetic in `_initImageJPEG` if that is the bug), then fuzz `_initImageJPEG`/`_copyImageBlockSetJPEG(Tiles)`/`__CGImagePluginInitThumbJPEGfromExif` against the replaced library |
| CVE-2020-9876, CVE-2021-30662, CVE-2022-32897 (TIFF, OOB write / memory corruption) | modern reports, no function; may be libtiff (covered) or modern C++ `TIFFReadPlugin` (absent) | fuzz `_initImageTIFF`/`_copyImageBlockSetTIFF`/`_decodeTiledTIFF`/`_decodePlanarTIFF` with libtiff 4.7.2 behind them; run EDB-47970 (P0 1952) as a regression test |
| CVE-2024-54499 (JPEG OOB read / UAF) | no function | covered by the same JPEG fuzzing |
| CVE-2021-30788 (FontParser TIFF) | whether 10.9 FontParser decodes TIFF | check whether `FontParser`/`libFontParser` on 10.9 imports ImageIO or parses TIFF itself |

### 7.3 Audit findings and how they were resolved

1. **M3 does not reach sips's private verifier.** Not covered: sips is outside ImageIO (§5.1, §7.1).
2. **M4 alone does not cover QuickTime's SGI/PSD decoders.** Not covered: QuickTime is outside
   ImageIO, and the measures that reached it (M5) were withdrawn (§0.3, §7.1).
3. **pictd bypasses ImageIO's ICC hooks.** Not covered, as item 2 (§5.3, §7.1).
4. Smaller corrections to earlier docs: x86_64 FPX is a stub like PICT/QTIF (§0.3);
   CVE-2016-4631 does not apply to 1052's tiled-TIFF code (§1.2); CVE-2021-30790, 2024-23286,
   2025-24210 are not PDF items (§3); `png-gif-radiance.md` says Mavericks' last update was
   SU 2015-008, but 13F1911 is SU 2016-004 (§0.1); HT206903 says "OS X El Capitan v10.11 and later" for all seven July-2016 QuickTime
   CVEs, so none of them reached 10.9.5 even though SU 2016-004 did; the QuickTime binaries here are
   dated 2015-10-27 (§0.1).

### 7.4 Regression-test artifact policy

Public reports were used to understand bug classes, but public exploit/trigger artifacts were not
retained or executed during implementation. Tests instead use generated, non-exploit structural
fixtures and deterministic mutations: malformed SGI row tables, MPF IFDs, PSD section/channel
lengths, ICC tag graphs, PICT opcode/comment records, and oversized JPEG SOF dimensions. There is
no public sample for the attributed ImageIO SGI, PSD or MPO CVEs or CVE-2017-2432.

---

## 8. Sources

Apple bulletins (read via support.apple.com/kb/HTxxxx or the 1035xx/12xxxx IDs): HT206903/103526
(SU 2016-004), HT206167 (10.11.4/SU 2016-002), HT206567, HT205637, HT205375/103563, HT205031,
HT204942, HT204947, HT204659, HT6150, HT6443, HT203112, HT205638, HT205046, HT207615, HT207617,
HT207275, HT207170, 103424, HT212602, HT214084, HT214119, HT214036, 121564 (read directly), 122068,
122373, 124149, 125635, 126347, HT213054, HT211289, HT210919, HT212147, HT212011, HT213345, HT212317,
HT208849, 121839.

ZDI advisories (cached copies read for this audit): ZDI-15-277, 15-279, 15-280, 15-282, 15-285,
15-292, 17-188, 18-237, 20-910, 20-938, 20-1182, 20-1183, 21-070, 21-147, 21-792, 21-793, 21-891,
21-949, 21-950, 22-510, 22-1289, 22-1295, 23-1225, 23-1226, 24-206, 24-283, 24-578, 24-1283,
24-1313, 24-1443, 24-1445…1451, 25-165, 25-167, 25-195, 25-196, 25-304, 25-678, 25-1008, 26-174,
26-175, 11-228; index https://www.zerodayinitiative.com/advisories/published/ .

Write-ups: ZDI blog on CVE-2024-44236 [1]; Project Zero 42451346/42451347 [3][4];
https://srd.cx/cve-2022-26730/ ; https://blog.flanker017.me/cve-2017-2416-gif-remote-exec/ ;
https://talosintelligence.com/vulnerability_reports/TALOS-2016-0171 , -0180, -0181, -0186 ;
https://projectzero.google/2020/04/fuzzing-imageio.html ;
https://r00tkitsmm.github.io/fuzzing/2024/03/29/iOSImageIO.html ; Exploit-DB 39633/39634/39635,
47970; NVD keyword searches (QuickTime, QuickDraw, pictd, FlashPix).

Local, read-only, on 13F1911: `nm`/`otool -tV` of `ImageIO` (both slices; `__CGImagePluginInitQT`,
`_LoadQuickTime`, `_decodeTiledTIFF`, `_initImageJPEG`, MPO call graph, ICC choke points),
`CoreGraphics`, `CoreImage`, `AppKit`, `vImage`, `QD.framework` (i386 `QDPict*`, `_MyCommentProc`,
`_AttemptToRegisterQuicktime`), `ColorSync` (tag classes, `InitializeCurveTable`), `/usr/bin/sips`,
`/usr/sbin/pictd`, the original codec dylibs (exports; a backup since removed, the same files as in
Security Update 2016-004);
`DeRez -only thng` of the QuickTime component resource files; `lsbom` of the SU 2016-004 receipt;
`stat -f %SB` build dates.
