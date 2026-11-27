# CVE inventory: ImageIO-internal format parsers, metadata parsers, RawCamera, and CoreGraphics PDF/JBIG2 (OS X 10.9.5, build 13F1911)

**Target:** Mac OS X 10.9.5 Mavericks, build 13F1911, ImageIO-1052 (CFBundleVersion 1052).
**Threat model:** an untrusted image or PDF opened/previewed/thumbnailed in Preview, Safari,
QuickLook, Finder, Spotlight or Quick Look — all of which auto-detect format by content and call
ImageIO/CoreGraphics in-process, so every parser below is 0-click attack surface. We care about
memory corruption → RCE first, then info-leak and DoS.
**Research date:** 2026-11-26.

This file covers what the codec-dylib replacement does **not** touch: the image parsers compiled
**into the ImageIO binary itself**, ImageIO/ColorSync metadata parsing, `RawCamera.bundle`, and the
CoreGraphics PDF/JBIG2 path. It builds on, and should be read with:

- `docs/cve/jp2-exr-imageio.md` §3–4 (ImageIO-wide CVE survey and the §4.3–4.4 residual-risk ranking this file extends and corrects).
- `docs/imageio-1052-internals.md` (the 22 plug-in records ImageIO 1052 registers).
- `docs/cve/tiff-jpeg.md` and `docs/cve/png-gif-radiance.md` (the codec-dylib formats).

Confidence markers: **[verified]** = I read the primary source (Apple bulletin, ZDI advisory,
NVD, or the shipped binary). **[inferred]** = deduced from file/feature/timing. Bug class and CVSS
for each ZDI-numbered CVE were read from the cached ZDI advisory pages (`CVSS Score` field and the
"specific flaw exists within…" paragraph). Apple component and impact text were parsed from the 298
macOS/OS X security bulletins reachable from https://support.apple.com/en-us/100100.

---

## 0. Baseline rule (unchanged from the other docs)

Mavericks' **last** security update was **Security Update 2016-004**, 18 July 2016 (El Capitan
10.11.6 day). Its only image fixes that listed Mavericks were CoreGraphics **CVE-2016-4637** (BMP,
Talos) and ImageIO **CVE-2016-4629 / CVE-2016-4630**. Every image fix Apple published **after
2016-07-18** skipped Mavericks. So: **anything fixed only in 10.10+/10.11+/later is presumed
unfixed on 10.9.5**, unless the vulnerable code demonstrably postdates the 2013/2014 code base. No
row below was fixed on Mavericks unless it says so. **[verified]** (HT206903 / 103526).

Apple stopped naming the file format in bulletins around 2015; most later ImageIO entries read only
"processing a maliciously crafted image". Format attribution therefore comes from **ZDI advisory
titles** (e.g. "Apple macOS ImageIO **PSD** File Parsing Heap-based Buffer Overflow"), and
occasionally from Apple's own Impact wording. Those are the authoritative attribution sources used
here; CVEs with no public format attribution are counted separately in §9.

### 0.1 What actually parses inside the ImageIO binary (local, read-only)

`nm`/`strings` on `/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO` (x86_64)
confirm these in-binary parsers and their advertised UTIs. **[verified]**

| Record (plug-in) | Identify / Init symbol | UTI | Encoder (Write)? |
|---|---|---|---|
| PICT | `_CGImagePluginIdentifyPICT` / `__CGImagePluginInitPICT` | `com.apple.pict` | no (read-only) |
| SGI | `_CGImagePluginIdentifySGI` / `__CGImagePluginInitSGI` | `com.sgi.sgi-image` | yes |
| PSD | `_CGImagePluginIdentifyPSD` / `__CGImagePluginInitPSD`, `InitThumbPSD` | `com.adobe.photoshop-image` | yes |
| MPO | `_CGImagePluginIdentifyMPO` / `__CGImagePluginInitMPO`, `_ExamineMPOFile` | (JPEG/MPO) | no |
| TGA | `_CGImagePluginIdentifyTGA` / `__CGImagePluginInitTGA` | `com.truevision.tga-image` | yes |
| ICO | `__CGImagePluginIdentifyICO` / `__CGImagePluginInitICO`, `_ICO_data_compare` | `com.microsoft.ico` | yes |
| CUR | `__CGImagePluginIdentifyCUR` | `com.microsoft.cur` | (via ICO) |
| ICNS | `_CGImagePluginIdentifyICNS` / `__CGImagePluginInitICNS` | `com.apple.icns` | yes |
| BMP | `__CGImagePluginIdentifyBMP` / `__CGImagePluginInitBMP` | `com.microsoft.bmp` | yes |
| XBM | `_CGImagePluginIdentifyXBM` / `__CGImagePluginInitXBM` | `public.xbitmap-image` | no |
| QTIF | `_CGImagePluginIdentifyQTIF` / `__CGImagePluginInitQTIF` | `com.apple.quicktime-image` | no |
| PNTG (MacPaint) | `_CGImagePluginIdentifyPNTG` / `__CGImagePluginInitPNTG` | `com.apple.macpaint-image` | no |
| FPX (FlashPix) | `_CGImagePluginIdentifyFPX` / `__CGImagePluginInitFPX` | `com.kodak.flashpix-image` | no |

Plus the in-binary **metadata** stack (§7): `ExifScanner`, `IPTC_Reader`/`IPTC_Manager`,
`PSIR_Manager` (Photoshop image resources, `8BIM`), the bundled Adobe XMP toolkit
(`PSD_MetaHandler`, `TIFF_Manager`, `XML_*`/expat), and `CGImagePluginReadRawTiffProps` /
`…RawIPTCProps` / `…RawXMPProps`. **ICC profile parsing on 10.9 is in ColorSync.framework**
(`CMMCurveTag`, `CMMParaCurveTag`, `mft2`/`ncl2`), reached on image open (§7.4). **[verified]**

JP2, EXR, TIFF, JPEG, PNG, GIF, Radiance pixel decoding live in the codec dylibs and are covered by
the other docs; their ImageIO **glue** (and the JP2/EXR entry points compiled into ImageIO) is in
scope here only where a CVE is attributed to ImageIO rather than the library.

---

## 1. Summary table

CVE counts are **publicly format-attributed** CVEs that are **unfixed on 10.9.5** (fixed first in
10.10+/later). "Latest" is the newest such CVE's year. The ~123 unattributed ImageIO CVEs (§9) are
**not** in these counts and could land in any of these parsers.

| Format / component | Attributed CVEs (unfixed on 10.9) | Worst bug class | Known exploitation | Latest | Legit use on 10.9 | Recommendation (one-line reason) |
|---|---|---|---|---|---|---|
| **PICT** | **8** | Heap/OOB **write** → RCE (CVSS 7.8) | none public | 2021 | Very low (legacy clipboard/old docs) | **Not changed:** 10.9 has no ImageIO PICT decoder (§2); the QuickTime route is outside ImageIO and not covered |
| **SGI** | **4** (+3 QuickTime/old) | Integer overflow → RCE (7.8) | none public | 2026 | Very low | **M4 implemented:** bounded ImageIO reader; the QuickTime SGI route is not covered |
| **PSD** | **1** (+1 QuickTime) | Heap overflow → RCE (7.8) | none public | 2024 | Medium (Finder/QuickLook previews of .psd) | **M4 implemented:** bounded composite/resource reader; the QuickTime PSD route is not covered |
| **MPO** | **1** | OOB **read** → info-leak (3.3) | none public | 2023 | Low–medium (3D/stereo JPEGs, some cameras) | **M4 implemented:** bounded MP Index and JPEG-frame reader |
| **TGA** | 0 named (in the ~123 pool) | — | — | — | Low (games/art assets) | **Reroute** to a safe decoder |
| **ICO / CUR** | 0 named | — | — | — | High (system/web favicons, cursors) | **Keep**, candidate for a safe-decoder swap |
| **ICNS** | 0 named | — | — | — | High (every app icon) | **Keep**, candidate for a safe-decoder swap |
| **BMP** | 0 since 2016 (CVE-2016-4637 *was* fixed on 10.9) | OOB write (historical) | none public | 2016 | High (system UI, clipboard) | **Keep** |
| **XBM** | 0 named (historical RCE CVE-2011-0181) | OOB write (historical) | none public | 2011 | Near-zero | **Disable** — obsolete |
| **QTIF** | 0 named | — | — | — | Near-zero | **Disable** — obsolete QuickTime image |
| **PNTG (MacPaint)** | 0 named | — | — | — | Near-zero | **Disable** — obsolete |
| **FPX (FlashPix)** | 0 named post-2016 (4 QuickTime FPX 2016 + deep 2009–2013 history) | Heap overflow → RCE (historical) | none public | 2016 (QT) | Near-zero | **Disable** — complex OLE/structured-storage parser, obsolete |
| **ICC profile (ColorSync)** | **11** | OOB **write** → RCE (7.8) | none public | 2025 | **Universal** (any image/PDF with an embedded profile) | **Reroute/harden** — parsed on nearly every image open; big recent RCE surface |
| **EXIF / IPTC / XMP (metadata)** | 0 named, residual | OOB (class unknown) | none public | — | Universal (JPEG/TIFF/PSD/PNG) | **Harden** — runs even after codec swap; `[inferred]` risk |
| **DNG / Camera RAW (RawCamera 5.06)** | **1** | OOB **write** → RCE | **Yes — exploited in the wild** (CVE-2025-43300) | 2025 | Low–medium (photographers) | **Guarded on ImageIO paths** — DNG structure and lossless-JPEG sample layout are checked before RawCamera Init |
| **CoreGraphics PDF + libJBIG2** | **~12** | Integer overflow / heap → RCE | **Yes — FORCEDENTRY (CVE-2021-30860)** | 2026 | High (every PDF in Preview/Safari/QuickLook) | **Out of ImageIO; flag for separate mitigation** — 0-click, weaponised |
| JP2 / EXR / TIFF / JPEG / PNG / GIF | see other docs | — | — | — | varies | Handled by codec-dylib replacement (glue residual) |

---

## 2. PICT (`__CGImagePluginInitPICT`) — highest residual risk

> **Correction (verified by disassembly of ImageIO-1052 and AppKit on 13F1911).** Mavericks does
> not contain the ImageIO PICT decoder (`decodePICT`) that the 2020–2021 CVEs below were found in.
> That decoder evidently arrived with macOS 10.15, when 32-bit code, QuickTime 7 and QuickDraw were
> removed. On 10.9:
> - In **x86_64** ImageIO, the PICT, QTIF and FPX Identify/Init paths are stubs that return false,
>   so 64-bit ImageIO does not decode any of the three.
> - In **i386** ImageIO, PICT, QTIF and FPX hand off to `__CGImagePluginInitQT`, which uses
>   QuickTime 7's graphics importers and QuickDraw.
> - **64-bit applications** open PICT through AppKit's `NSPICTImageRep`. AppKit sends the data over
>   NSConnection to `/usr/sbin/pictd`, an i386-only LaunchAgent with no sandbox entitlements, which
>   renders it with 32-bit QuickDraw.
>
> So the CVEs in the table below do **not** apply to 10.9.5. PICT's real exposure on 10.9 is
> QuickDraw/QuickTime PICT parsing (in 32-bit processes and `pictd`). Its known CVEs are the
> QuickTime history listed under "History" below, all dated before Mavericks shipped (October 2013).
> Whether each of those was fixed in 10.9 remains to be confirmed. PICT data can also carry
> QuickTime-compressed images that reach QuickTime's unfixed 2016 FlashPix/PSD/SGI decoders; that
> route is outside ImageIO and is not covered (`coverage-research.md` §7.1).

PICT is QuickDraw opcode playback: a long list of drawing opcodes (PackBits, directBitsRect,
polygons, comments) interpreted at parse time. It is read-only (no encoder) and is the most-attacked
in-binary parser. **None of these were fixed on 10.9.** **[verified]** (ZDI advisories).

| CVE | ZDI | Bug class | CVSS | First fix | Note |
|---|---|---|---|---|---|
| CVE-2020-9936 | ZDI-20-910 | OOB **write** in `decodePICT` → RCE | 7.8 | 10.15.6 | ZDI names `decodePICT` |
| CVE-2020-9919 | ZDI-20-1185 | OOB **write** → RCE | 7.8 | 10.15.6 | "PIC file" |
| CVE-2021-1737 | ZDI-21-193 | OOB **write** → RCE | 7.8 | 11.2 | "PIC file" |
| CVE-2021-1746 | ZDI-21-146 | OOB **write** → RCE | 7.8 | 11.2 | |
| CVE-2021-1838 | ZDI-21-617 | OOB **read** → info-leak | 3.3 | 2021 | |
| CVE-2021-30743 | ZDI-21-768 / -784 | OOB read **and** write → RCE | 7.8 | 11.3 | two advisories, read + write |
| CVE-2021-30701 | ZDI-21-785 (+ -792/-793 vImage) | OOB **write** → RCE | 7.8 | 11.4 | also reachable via **vImage** PICT path (vImage.framework present on 10.9) |
| CVE-2021-30785 | ZDI-22-353 | Heap-based buffer overflow → RCE | 7.8 | 11.5 / SU 2021-004 Catalina | |

**History:** PICT parsing in Apple code has a deep heap-corruption record — QuickTime PICT RCEs
CVE-2007-4676, 2009-0010, 2009-0953, 2010-0529, 2010-3800, 2011-0257, 2013-0975 (ZDI-07-066/067,
09-021/027/030, 10-067, 10-261/262, 11-252, 13-150). **[verified]** Same opcode model, different
host. **Verdict: disable or reroute.** Legitimate PICT is essentially dead (old ClarisWorks/Office
documents, legacy clipboard); breakage is negligible.

---

## 3. SGI (`__CGImagePluginInitSGI`) — still producing RCE in 2026

SGI (`.sgi`/`.rgb`/`.bw`) RLE image reader. Has an encoder too. Rarely needed. **Unfixed on 10.9.**

| CVE | ZDI / source | Bug class | CVSS | First fix |
|---|---|---|---|---|
| CVE-2016-4682 | Apple HT (SGI) | OOB **read** | — | 10.12; Yosemite/El Capitan SU |
| CVE-2016-4683 | NVD (SGI) | OOB access → RCE/DoS | — | 10.12.1 |
| CVE-2026-20675 | ZDI-26-174 | Integer overflow → **RCE** | 7.8 | macOS 26.3 / 15.7.4 / 14.8.4 |
| CVE-2026-20634 | ZDI-26-175 | OOB **read** → info-leak | 3.3 | macOS 26.3 |
| CVE-2015-1139 | Apple (ImageIO `.sgi`) | RCE | — | fixed pre-10.9.5? (named .sgi) |

Plus QuickTime SGI RCEs CVE-2015-3661, 2015-3669 (ZDI-15-277, 15-292) and QuickTime SGI
CVE-2016-4601 (El Capitan only). **[verified]** The 2026 pair shows this parser is still live attack
surface a decade on. **Implemented:** M4 replaces only ImageIO's SGI read callbacks with a
bounds-checked raw/RLE reader for 1–4 channels at 8 or 16 bits, preserving Apple's writer.
QuickTime's own SGI decoder (CVE-2016-4601) is outside ImageIO and not covered.

---

## 4. PSD (`__CGImagePluginInitPSD`, `InitThumbPSD`) — keep working but reroute

Photoshop reader (composite image + embedded thumbnail). Has an encoder. **Unfixed on 10.9.**

| CVE | ZDI | Bug class | CVSS | First fix |
|---|---|---|---|---|
| CVE-2024-40777 | ZDI-24-1313 | Heap-based buffer overflow → **RCE** | 7.8 | macOS 14.6 |

Plus QuickTime PSD CVE-2016-4599 (El Capitan only). The PSD path also drives the in-binary
**PSIR/8BIM** and **XMP `PSD_MetaHandler`** metadata parsers (§7), which add surface beyond the pixel
reader. **[verified]** PSD previews are common (Finder/QuickLook of design files). **Implemented:**
M4 installs a bounded composite/resource reader for bitmap, gray, indexed, RGB, CMYK, duotone and
Lab PSDs at 1/8/16/32 bits, including raw/RLE/ZIP/ZIP-predicted planes, merged alpha and
thumbnail/ICC/EXIF/IPTC/XMP resources, while preserving Apple's writer. EXIF and IPTC resource
blocks, extracted with bounded code, are passed to ImageIO's own metadata constructors exactly as
Apple's reader passes them, so the properties and `CGImageSourceCopyMetadataAtIndex` match.
QuickTime's own PSD decoder (CVE-2016-4599, 2016-1769) is outside ImageIO and not covered.

---

## 5. MPO (`__CGImagePluginInitMPO`, `ExamineMPOFile`)

MPO = Multi-Picture Object: a JPEG container with a multi-image index (used by 3D cameras and some
stereo/"3D photo" files). ImageIO's `ExamineMPOFile` parses the MP index; pixel data then goes to
libJPEG.

| CVE | ZDI | Bug class | CVSS | First fix |
|---|---|---|---|---|
| CVE-2023-42888 | ZDI-24-206 | OOB **read** → info-leak | 3.3 | macOS 14.2 / 13.6.4 / 12.7.3 |

**[verified]** The MP-index/EXIF path is the ImageIO-specific risk (the JPEG frames themselves are
the codec dylib's problem). **Implemented:** M4 replaces `ExamineMPOFile` with a bounded MP Index
parser, validates every referenced JPEG frame, strips the MPF APP2 marker from bounded subframes,
and sends only those subframes through the replacement JPEG path.

---

## 6. TGA, ICO/CUR, ICNS, BMP, XBM, QTIF, PNTG, FPX — no named CVE since 2016

No CVE since 2016 carries a public attribution to any of these, but they are old, largely unfuzzed
C parsers in the same in-process binary, and any of the ~123 unattributed ImageIO CVEs (§9) could
live here. Usage and recommendation differ sharply:

- **ICO / CUR** — `com.microsoft.ico` / `.cur`. **High legitimate use**: favicons across the web and
  system UI, Windows cursor files. The ICO reader (`_ICO_data_compare`, `__CGImagePluginImageCountICO`)
  picks a sub-image from a directory — classic territory for index/OOB bugs. **Keep**; candidate for a
  safe-decoder swap.
- **ICNS** — `com.apple.icns`. **High use**: every macOS app icon; Finder/Dock render these
  constantly. **Keep**; candidate for a safe-decoder swap.
- **BMP** — `com.microsoft.bmp`. **High use** (system UI, clipboard DIBs). CoreGraphics BMP
  CVE-2016-4637 (Talos) **was** fixed on 10.9 in SU 2016-004. No later named BMP CVE. **Keep.**
- **TGA** — `com.truevision.tga-image`. Low use (game/3D art). RLE Targa parsers are a common fuzzing
  target. **Reroute** to a safe decoder.
- **XBM** — `public.xbitmap-image`. X11 bitmap = C source text with hex arrays; near-zero modern use.
  Historical ImageIO RCE **CVE-2011-0181** ("maliciously crafted XBM image … arbitrary code
  execution"). **[verified]** **Disable.**
- **QTIF** — `com.apple.quicktime-image`. Obsolete QuickTime image wrapper (atom-structured). Near-zero
  use. **Disable.**
- **PNTG (MacPaint)** — `com.apple.macpaint-image`. 1984 MacPaint, PackBits-compressed, 576×720 fixed.
  Near-zero use. **Disable.**
- **FPX (FlashPix)** — `com.kodak.flashpix-image`. A **structured-storage/OLE** multi-resolution
  format — a genuinely complex parser (sector tables, subimage counts, tiled JPEG tables). No ImageIO
  CVE names it post-2016, but Apple's QuickTime FlashPix parser had **four** 2016 CVEs
  (CVE-2016-4596/4597/4600/4602, El Capitan only) and a long prior run of RCEs: CVE-2009-2798,
  2010-0519, 2010-3794, 2010-3801, 2011-3222, 2013-0988 (ZDI-09-064, 10-043, 10-251, 10-259, 11-295,
  13-119). **[verified]** The format's complexity plus that history makes it the riskiest of this
  group despite no ImageIO-attributed CVE. **Disable.**

Recommended quick wins: **disable XBM, QTIF, PNTG and FPX** (obsolete, none have encoders so nothing
round-trips through them); **reroute TGA**; **keep ICO/CUR, ICNS, BMP** but treat them as
safe-decoder candidates.

---

## 7. Metadata parsers (run on JPEG/TIFF/PSD/PNG even after codec swap)

These execute on image open regardless of which codec decodes the pixels, so **no codec-dylib
replacement removes them**. All are in the ImageIO binary except ICC (ColorSync). **[verified]**

### 7.1 EXIF / TIFF IFD
`ExifScanner` and `CGImagePluginReadRawTiffProps` walk EXIF/TIFF IFD trees (tags, offsets, counts,
maker-note subdirectories, GPS IFD). ImageIO's own EXIF/IFD handling — separate from libTIFF's pixel
path — was the subject of the 2015 "image metadata" memory-corruption cluster **CVE-2015-5935,
5936, 5937, 5938, 5939** (HT205375), which *did* reach Mavericks. No later metadata CVE names a
Mavericks fix. The IFD/offset/maker-note code is unchanged 2013-era and is classic OOB-read/write
territory. **[inferred]** risk; **[verified]** that the code is present and that ImageIO parses these
on every JPEG/TIFF open.

### 7.2 IPTC and Photoshop image resources (PSIR / 8BIM)
`IPTC_Reader`/`IPTC_Manager`, `PSIR_Manager`, `PSIR_MemoryReader` parse IPTC datasets and `8BIM`
resource blocks embedded in JPEG (APP13) and PSD. The binary even carries the guard string
`Corrupt 8BIM data. Reported 8BIM length (%zu bytes) exceeds actual length` — i.e. length handling
that, if wrong elsewhere, is exactly the OOB class. **[verified present]**, risk **[inferred]**.

### 7.3 XMP (bundled Adobe XMP toolkit + expat)
The Adobe XMP toolkit is statically linked (`PSD_MetaHandler`, `TIFF_Manager`, `XMPMeta`, and the
`XML_*` expat parser). This is a large C++ XML/RDF parser running on attacker-controlled APP1/XMP
packets. No Mavericks-attributed CVE, but it is a substantial unaudited surface. **[inferred]**.

### 7.4 ICC profile parsing (ColorSync) — the under-rated surface
On 10.9, ICC profiles embedded in any image (JPEG APP2 `ICC_PROFILE`, PNG `iCCP`, TIFF, PSD) or PDF
are parsed by **ColorSync.framework** (`CMMCurveTag`, `CMMParaCurveTag`, `CMMRGBCurves`, `mft2`,
`ncl2`), invoked on image open to build the color transform. **[verified locally]** This is a
heavily-hit recent RCE surface that no codec swap touches:

| CVE | ZDI | Bug class | CVSS |
|---|---|---|---|
| CVE-2024-44236 | ZDI-24-1445 | OOB **write** → RCE | 7.8 |
| CVE-2024-44284 | ZDI-24-1451 | OOB **write** → RCE | 7.8 |
| CVE-2025-24185 | ZDI-25-196 | OOB **write** → RCE | 7.8 |
| CVE-2025-43239 | ZDI-25-678 | OOB **write** → RCE | 7.8 |
| CVE-2025-43380 | ZDI-25-1008 | OOB **write** → RCE | 7.8 |
| CVE-2024-44237, 44279, 44281, 44283 | ZDI-24-1446/1447/1448/1450 | OOB **read** → info-leak | 3.3 |
| CVE-2025-24139 | ZDI-25-167 | OOB **read** → info-leak | 3.3 |
| CVE-2022-22584 | ZDI-22-510 | ColorSync ICC OOB **read** | 3.3 |

Plus historical ColorSync/ICC RCEs CVE-2011-0200 (`ncl2`, ZDI-11-228) and iOS ICC CVE-2015-3723/3724
(`curv`, tag-count; ZDI-15-285/282). **[verified]** **11 attributed CVEs, five of them RCE-class OOB
writes, 2022–2025, none on 10.9.** Because ICC parsing fires on nearly every profiled image, this is
arguably a higher real-world exposure than most of the exotic pixel formats. **Reroute/harden ICC**
(cap tag counts/offsets, or strip profiles before ColorSync sees them). This materially extends
`jp2-exr-imageio.md` §4.3 item 6, which listed metadata risk as `[inferred]` and did not surface the
ICC/ColorSync CVE cluster.

---

## 8. Outside ImageIO, same 0-click path

### 8.1 RawCamera.bundle — DNG / camera RAW (version 5.06 on this machine)
`/System/Library/CoreServices/RawCamera.bundle`, **CFBundleShortVersionString 5.06, CFBundleVersion
753** on this machine; it links ImageIO and is spliced into the plug-in list by
`_InsertRAWFileFormats` (internals doc). Its Mach-O exposes a large Adobe-DNG stack:
`CAdobeDNGImageParser`, `CRawImageAdobeDNG`, `CDNGLosslessJpegUnpacker`, `CLosslessJpegUnpacker`,
`COpcode*` (GainMap, WarpRectilinear, FixVignetteRadial, …), plus per-vendor parsers (Canon CR2/CRW,
Nikon NEF/NRW, Sony ARW/SR2/SRF, Fuji RAF, Olympus ORF, Pentax PEF, Panasonic, Samsung SRW, etc.).
**[verified locally]**

| CVE | Bug class | Exploitation | First fix |
|---|---|---|---|
| **CVE-2025-43300** | OOB **write** in the DNG lossless-JPEG decode (`CDNGLosslessJpegUnpacker`-class path: SamplesPerPixel vs component-count mismatch) | **Exploited in the wild** — "extremely sophisticated attack against specific targeted individuals" (Apple); 0-click via DNG delivered through iMessage/WhatsApp image path | iOS 18.6.2, macOS 15.6.1 / 14.7.8 / 13.7.8 (Aug 2025) |

**[verified]** (Apple HT124927; Quarkslab patch analysis). This is the **only in-the-wild-exploited
image bug** that is reachable through ImageIO on this machine, and the exact vulnerable class
(lossless-JPEG component handling) is present in RawCamera 5.06.

**Covered on ImageIO paths by M2 [verified locally].** ImageIO Plus replaces only RawCamera's DNG
record Init pointer. Before calling Apple's original Init, it parses the classic-TIFF IFD/SubIFD
graph with bounded arithmetic, validates every tile/strip offset and byte count, constrains image
geometry and bit depth, and parses compression-7 JPEG frame headers. It rejects the vulnerable
`SamplesPerPixel=2` / one-component lossless-JPEG pair and any disagreement in total sample count.
It does not require component equality in general: the DNG specification permits a lossless-JPEG
stream to rearrange width, height and components as long as the total samples match.

Six known-good DNGs pass the gate. Two files supported by RawCamera 5.06 decode to identical hashes
with and without it on i386 and x86_64; a Nikon NEF is also unchanged. Incremental loading rejects
incomplete extents and succeeds on the final update. The GC-required and manual-memory test runs
match on both architectures. The standalone guard passed 200,000 deterministic structural
mutations across the two architectures. **[verified locally, 2026-11-26].**

The boundary is intentionally ImageIO: Aperture/Core Image can invoke `CIRAWFilter` directly and
bypass the plug-in record. Replacing RawCamera would break Aperture's editing workflow, so that
direct, user-chosen RAW path remains unchanged; the untrusted Finder/QuickLook/Preview/Mail path is
guarded.

### 8.2 CoreGraphics PDF + libJBIG2
PDFs open 0-click in Preview, Safari and QuickLook, and `.ai` files route through ImageIO's AI/PDF
plug-in into CoreGraphics. On 10.9 the JBIG2 decoder is
`…/CoreGraphics.framework/Versions/A/Resources/libJBIG2.A.dylib` — the **Xpdf-derived** `JBIG2Stream`
(symbols `readSymbolDictSeg`, `readTextRegionSeg`, `readGenericBitmap`, `JBIG2Bitmap`, `gmallocn`).
**[verified locally]** This is exactly the code family of FORCEDENTRY.

| CVE | ZDI / source | Component / bug | Exploitation | First fix |
|---|---|---|---|---|
| **CVE-2021-30860** | FORCEDENTRY | JBIG2 integer overflow in PDF → RCE | **In the wild (NSO 0-click)** | SU 2021-005 Catalina / 14.8 |
| CVE-2020-9883 | ZDI-20-1238 / -1389 | `JBIG2Bitmap` heap overflow (RCE) + `JBIG2Stream` OOB read | none public | 10.15.6 |
| CVE-2016-1740 | ZDI-16-201 | OS X PDF parsing → RCE | none public | (El Capitan era) |
| CVE-2020-9897 | Apple | CoreGraphics PDF → RCE | none public | 10.15.6 |
| CVE-2021-30786 | Apple | CoreGraphics PDF → RCE/termination | none public | 11.5 |
| CVE-2021-30919 | ZDI-22-357 | CoreGraphics PDF OOB **write** → RCE | none public | 12.0.1 |
| CVE-2021-30928 | ZDI-22-356 | CoreGraphics PDF OOB **read** | none public | 11.6 |
| CVE-2025-31196 | ZDI-25-418 | CoreGraphics PDF OOB read | none public | 15.5 |
| CVE-2025-31209 | ZDI-25-300 | PDF parsing OOB read | none public | 15.5 |
| CVE-2026-112610, CVE-2026-112611 | Apple | CoreGraphics PDF memory corruption | none public | macOS 26.x |

**[verified]** The FORCEDENTRY-class JBIG2 code is present and reachable; this attack surface sits in
CoreGraphics, outside ImageIO's codec dylibs, and is not addressed by this project. **Flag for a
separate mitigation** (disable JBIG2 by neutering `libJBIG2.dylib`, and/or constrain the PDF path).

Three entries previously mixed into this table are not publicly attributable to PDF/JBIG2:
CVE-2021-30790 is described as CoreGraphics JPG/AppKit code that does not expose a JPEG parser on
10.9, while CVE-2024-23286 and CVE-2025-24210 name only generic image parsing. They belong to the
unattributed CoreGraphics/ImageIO bucket below, not the PDF count.

---

## 9. Unattributed ImageIO CVEs (no public format attribution)

From the 298 Apple bulletins: **170 distinct CVEs are attributed by Apple to the `ImageIO`
component and were first fixed after 2016-07-18** (so unfixed on 10.9.5). Of these, **~47 carry a
public format attribution** (ZDI title or Apple Impact text; counted in the per-format sections and
in the other docs) and **~123 do not**. A further **7 CoreGraphics** image/PDF CVEs are unattributed.
Any unattributed CVE could sit in any 10.9 parser above. By impact text, **61 of the 123 are
RCE-class**, 25 are info-disclosure, the rest DoS/termination. **[verified — parsed from Apple
bulletins]**

Unattributed ImageIO CVEs, by year (IDs; bug class is RCE unless noted — the bulletins give only
"arbitrary code execution" / "disclosure of process memory" / "denial-of-service"):

- **2017:** CVE-2017-13814, 13831 (DoS), 2416, 2467
- **2020:** CVE-2020-3870, 9789, 9790, 9871, 9872, 9873, 9874, 9877, 9879, 9937, 9938, 9961, 9984, 27912, 27923, 27924, 27933, 27939, 29611, 29615 (DoS), 29616, 29617, 29618, 29619, 29625
- **2021:** CVE-2021-1736, 1738, 1741, 1742, 1744, 1754, 1766 (DoS), 1773 (DoS), 1774, 1777, 1778 (DoS), 1783, 1785, 1793, 1818, 1843, 1880, 1885, 30653, 30687, 30700, 30706 *(WebP — not reachable on 10.9)*, 30779, 30814, 30835, 30847
- **2022:** CVE-2022-22611, 22612, 26725, 32785 (DoS), 32802, 32809 (DoS), 32841, 46693; plus upstream-libtiff DoS CVE-2022-1622, 3970 *(TIFF — see tiff-jpeg.md)*
- **2023:** CVE-2023-23535, 27946 (DoS), 27947, 27948, 27957 (DoS), 40416, 42848, 42862, 42865, 42898, 42899; plus **CVE-2023-41064 (BLASTPASS, in-the-wild) — WebP, NOT reachable on 10.9**; upstream-libtiff DoS CVE-2023-6277, 52356
- **2024:** CVE-2024-23258, 27880 (DoS), 40806 (DoS), 44297 (DoS)
- **2025:** CVE-2025-24086 (DoS), 31226 (DoS), 43226, 43287, 43338 (DoS), 43372 (DoS)
- **2026 (macOS 26.x):** CVE-2026-112488, 112560, 112561, 112571, 112614, 112625, 112627, 112629, 112630, 112632, 112633, 112634, 28977, 28990, 43661, 43818, 64693, 64714, 64716, 64750, 64754, 64758, 64759, 65346, 65347, 65395, 84564, 84627, 86869, 86954, 86975 *(CVE-2026-43780 is an ImageIO "texture" numeric-truncation RCE, ZDI-26-492 — a KTX/ASTC-class texture format not present on 10.9)*

Unattributed **CoreGraphics** image/PDF CVEs: CVE-2017-2417, 2018-4194, 2021-1776, 2021-1847,
2024-40799, 2026-86950 (OOB write, *"Apple is aware of a report that this issue may have been
exploited"*), 2026-113950.

Caveats: counts are from Apple's component field, which is imperfect; a handful above have later
partial attribution (WebP/texture formats that don't exist on 10.9, or upstream libtiff DoS already
in `tiff-jpeg.md`) and are flagged inline. The 2026 IDs come from the current bulletin sweep and
were not each re-verified against a second source. This supersedes the rougher ~120 figure in
`jp2-exr-imageio.md` §3.2 with a bulletin-parsed count (170 total ImageIO, ~123 unattributed).

---

## 10. How this changes `jp2-exr-imageio.md` §4.3–4.4

- **ICC/ColorSync is promoted from a footnote to a top-tier metadata risk.** §4.3 item 6 marked
  metadata parsing `[inferred]` and named only EXIF/IPTC/XMP. The ICC profile parser (ColorSync on
  10.9) has **11 attributed CVEs, 5 of them RCE-class OOB writes (2022–2025)**, and runs on nearly
  every profiled image. It belongs alongside PICT/SGI in the ranked list.
- **RawCamera/DNG (CVE-2025-43300) is confirmed in-the-wild, locally present, and guarded on the
  ImageIO path.** §4.4 flagged it; this file verifies the vulnerable lossless-JPEG class in
  RawCamera 5.06 and records M2's compatibility boundary above.
- **M4 implements the ranked parser mitigations:** SGI, PSD and MPO reads are rerouted. The
  QuickTime decoders reachable through 32-bit ImageIO's PICT/QTIF/FPX records and through pictd
  are outside ImageIO and not covered.
- **Unattributed count refined:** 170 post-2016 ImageIO CVEs, ~123 unattributed (61 RCE-class), vs
  the earlier "~120" estimate — now bulletin-parsed.

---

## 11. Sources

Apple security bulletins (index and per-release): https://support.apple.com/en-us/100100 and the
2011–2026 archives linked from it (e.g. https://support.apple.com/en-us/103178 ,
https://support.apple.com/en-us/120989 , https://support.apple.com/en-us/121012). Key image
bulletins: HT206903/103526 (SU 2016-004, last Mavericks), HT205375 (CVE-2015-5935–5939 metadata),
HT207615, HT211289, https://support.apple.com/en-us/124927 (CVE-2025-43300).

Zero Day Initiative published advisories (format attribution + CVSS + flaw text), 2005–2026:
https://www.zerodayinitiative.com/advisories/published/ — specifically ZDI-20-910, 20-1185, 21-146,
21-193, 21-617, 21-768, 21-784, 21-785, 22-353 (PICT); 26-174, 26-175 (SGI); 24-1313 (PSD); 24-206
(MPO); 24-1445/1446/1447/1448/1450/1451, 25-167, 25-196, 25-678, 25-1008, 22-510 (ICC/ColorSync);
20-1238, 20-1389, 22-356, 22-357, 21-949, 25-195, 25-418, 25-300, 24-578 (PDF/JBIG2/CoreGraphics).

NVD: https://nvd.nist.gov/vuln/detail/CVE-2025-43300 , .../CVE-2021-30860 , .../CVE-2024-40777 ,
.../CVE-2023-42888 , .../CVE-2026-20675 .
Analyses: https://blog.quarkslab.com/patch-analysis-of-Apple-iOS-CVE-2025-43300.html (DNG) ;
https://googleprojectzero.blogspot.com/2021/12/a-deep-dive-into-nso-zero-click.html (FORCEDENTRY/JBIG2) ;
https://projectzero.google/2020/04/fuzzing-imageio.html (the 2020 ImageIO fuzzing wave) ;
https://blog.talosintelligence.com/apple-image-rce/ (2016 BMP/EXR).

Local, read-only, on this machine (13F1911): `nm`/`strings`/`otool` on `ImageIO` (in-binary parser
and metadata symbols, UTIs), `libJBIG2.A.dylib` (Xpdf JBIG2 symbols), `ColorSync` (ICC tag parsers),
and `RawCamera.bundle/Contents/MacOS/RawCamera` (DNG/lossless-JPEG class names; version 5.06).
