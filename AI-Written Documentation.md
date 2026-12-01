# ImageIO Plus

ImageIO Plus does two things for OS X Mavericks (10.9.2 to 10.9.5):

* **It adds modern image formats to ImageIO**, the system framework behind Preview, Safari,
  QuickLook, Finder, `sips` and most applications.
* **It replaces ImageIO's old codec libraries**, which stopped receiving security fixes in 2016,
  with current, maintained versions.

Everything is universal (i386 and x86_64), and every change is a file inside ImageIO's own
folder, apart from the type declarations, the Spotlight importer and a login item that makes
Preview the default application for the new formats.

It is distributed as an installer package, which requires 10.9.5 and a restart. The disk image
also holds `Uninstall.command`, which puts back Apple's original libraries (downloaded from
Apple's Security Update 2016-004 for Mavericks) and removes everything ImageIO Plus added.

## New formats

Each format is readable and writable by every application that uses ImageIO:

| Format | Reads | Writes |
|---|---|---|
| WebP (`org.webmproject.webp`) | lossy, lossless, alpha, animation, ICC, EXIF | lossy or lossless (at quality 1.0), alpha, ICC, orientation |
| AVIF (`public.avif`) | 8/10/12-bit, alpha, grids, image sequences, HDR, crop/rotate/mirror | lossy or lossless (at quality 1.0), alpha, orientation; 16-bit sources are stored at 10 bits (AV1 has no 16-bit mode, so they are not lossless) |
| JPEG XL (`public.jpeg-xl`) | lossy, lossless, alpha, animation, HDR, ICC, EXIF | lossy or lossless (at quality 1.0), alpha, 16-bit sources |
| HEIF / HEIC (`public.heif`, `public.heic`) | HEVC stills, multiple images, image sequences, alpha, ICC, EXIF | HEVC, alpha, ICC, orientation |
| QOI (`org.qoiformat.qoi`) | RGB and RGBA, sRGB or linear | lossless, RGB or RGBA, converted to sRGB (QOI has no colour profiles) |

* Animations report frame timing in the `{GIF}` dictionary as well as in their own (`{WebP}`,
  `{AVIS}`, `{JXL}`, `{HEICS}`), so applications that animate GIFs (Safari, for one) animate these
  too.
* Images are delivered already oriented, cropped and mirrored as their files specify.
* HDR (PQ or HLG) content is mapped to SDR (diffuse white at 203 nits), since Mavericks has no HDR
  output.
* Wide-gamut images (Display P3, BT.2020, Adobe RGB) keep their gamut: each image is delivered in
  its own colour space, from its ICC profile or its CICP code points, and ColorSync maps it to the
  display. Writers embed the source's profile. Lossy JPEG XL images whose colour is only an ICC
  profile (no structured colour encoding) are decoded to sRGB.
* Launch Services knows the types: Finder, Preview, QuickLook and Safari treat these files as
  images. Each gets its own Preview-style document icon, and a login item makes Preview their default
  application for each user who has not chosen another. A Spotlight importer supplies their
  dimensions, camera details and location.
* QuickLook and Preview show an animation's first frame. Both animate only GIFs: AppKit sets up
  frames only for sources of type `com.compuserve.gif` (`NSBitmapImageRep`), QuickLook's image
  view (ImageKit) animates only what ImageIO reports as GIF, and Preview's frame sidebar is
  limited to GIF, TIFF, MPO, ICO and ICNS. Applications that animate through ImageIO directly,
  such as Safari, play them; the frame timing is in each frame's `{GIF}` dictionary, as ImageIO's
  GIF reader provides it.

## Hardened built-in formats

ImageIO's own SGI, Photoshop and MPO readers had publicly known vulnerabilities (CVE-2026-20675,
CVE-2024-40777, CVE-2023-42888), so ImageIO Plus replaces their read side. Apple's SGI and PSD
writers are unchanged.

* **SGI:** raw and RLE planes, 1–4 channels, 8 and 16 bits.
* **Photoshop:** the merged composite in bitmap, greyscale, indexed, RGB, CMYK, duotone and Lab
  modes at 1/8/16/32 bits (raw, RLE, ZIP), merged transparency, embedded thumbnails and layer
  names. The EXIF, IPTC and XMP blocks are extracted with bounded code and handed to ImageIO's own
  metadata constructors, as Apple's reader did.
* **MPO:** the multi-picture index is read with bounded code; each frame then goes to ImageIO's JPEG
  reader at its offset, as Apple's reader did. A damaged index leaves the primary image readable.

Their output was compared with Apple's on Pillow's and psd-tools' test files: pixels, pixel layout,
colour space, properties and metadata match, except where noted under "Known differences".

## Replaced libraries

| Apple's library | Was | Now |
|---|---|---|
| libJPEG | IJG libjpeg 6b (Apple-modified) | libjpeg-turbo 3.2.1 |
| libPng | libpng 1.5.12 | libpng 1.6.59 |
| libTIFF | libtiff 4.0.4 beta (January 2015) | libtiff 4.7.2 |
| libGIF | giflib 5.0 (Apple-modified) | giflib 6.1.3 |
| libJP2 | Kakadu 5.2.1 (closed source, 2006) | OpenJPEG 2.5.4 |
| libOpenEXR | OpenEXR 1.7.0 | OpenEXR 3.5.5 |
| libRadiance | Apple's Radiance reader | a new bounds-checked reader |

Each replacement is a drop-in for the original:

* the same file name, install name and exported symbols on both architectures, including symbols
  ImageIO itself never uses;
* the same calling conventions and data structures;
* the same behaviour, where that matters, including Apple's quirks.

Output was compared with the original libraries on standard test suites (PngSuite, libtiff's
pictures, the OpenEXR and OpenJPEG test images, JPEG orientation sets, GIF and HDR samples):

* **PNG, GIF, Radiance, OpenEXR:** decoding is pixel-identical.
* **TIFF:** decoding is identical, and encoding is byte-identical.
* **JPEG:** decoding is within ±3 levels (Apple used an SSE IDCT approximation), and encoding
  matches in size and fidelity.
* **JPEG 2000:** decoding is within ±2 levels on real-world files. Encoding stays within a few
  percent of Apple's sizes, with equal or better fidelity.

The research behind replacing each library is in [docs/cve/](docs/cve/), and the reconstructed
ABIs are in [docs/abi/](docs/abi/).

## Security

* **Current, maintained libraries.** The originals carry dozens of public, unfixed
  vulnerabilities, including heap overflows reachable from a crafted file. See
  [docs/cve/](docs/cve/).
* **Hardened builds.** The build uses:
  * `-fstack-protector-strong` and `_FORTIFY_SOURCE=2`;
  * zero-initialised automatic variables;
  * hidden visibility with explicit export lists;
  * hardened libc++.
  
  Every library is linked statically and is pinned by version and SHA-256.
* **Limits.**
  * Dimensions are capped at 1,000,000 pixels per side.
  * Decoded images are capped at 2 GB (512 MB in 32-bit processes).
  * Input is capped at 1 GB (256 MB), and frames at 100,000.
  * libtiff runs with per-allocation and cumulative memory caps.
  * libjpeg runs with a memory budget and a 1,000-scan limit.
  * libjxl runs within its own memory budget.
* **Checked arithmetic** on all size computations. Errors fail cleanly; no exception or `longjmp`
  crosses into ImageIO.
* **DNG gate.** Before ImageIO hands a DNG to Mavericks' RawCamera, ImageIO Plus bounds the TIFF
  image-directory graph, dimensions, bit depths, and every tile/strip extent. Lossless-JPEG tiles
  must agree with the TIFF sample count, and the component combination used by CVE-2025-43300 is
  rejected before RawCamera's decoder runs. Other camera RAW formats are passed through unchanged.
* **ICC rebuilding.** ImageIO's three ICC-construction imports are guarded. Embedded profiles are
  parsed with bounded 64-bit arithmetic and rebuilt before ColorSync sees them; malformed profiles
  become the standard RGB, grey or CMYK space. Curves are regenerated with their exact parameters,
  LUT, named-colour and colorant tables are admitted only after their complete nested layout has
  been validated, and the profile keeps its name. The system's own standard profiles (sRGB, Adobe
  RGB, the Generic ones) pass through unchanged when byte-identical. The published ColorSync
  triggers (CVE-2021-30942, CVE-2021-30917) are refused; `tests/gen/icc_cve.py` builds them.
* **JPEG glue clamp.** JPEG row and RGBA image products must fit signed 31-bit arithmetic before
  ImageIO's legacy row-offset code can run.
* **No fall-through to the old code.** A file the new library rejects is rejected; nothing
  retries it with Apple's original decoder.
* **Fuzzing.** 2,400 mutated files covering every format (4,800 decodes) went through
  ImageIO with thumbnails and crops on both architectures, with no crash and no hang. 3,000 more
  mutated JPEG 2000 files were run directly against libJP2. Final targeted passes added 600 JPEG
  and 600 SGI/MPO/PSD mutations (2,400 architecture-specific decodes), plus 200 mutations of real
  metadata-rich PSDs (400 decodes), without a crash or hang. See "Testing" below.

**What this does not fix.** Some image parsers live inside the ImageIO binary itself, and
replacing codec libraries cannot change them:

* **Other ImageIO parsers:** TGA, ICNS, ICO/CUR, BMP, XBM, PNTG, and the shared EXIF/IPTC/XMP
  metadata parsers. No post-Mavericks public CVE is attributed to these specific readers.
* **RawCamera outside ImageIO:** direct Core Image callers such as `CIRAWFilter` do not pass through
  the DNG gate. This preserves Aperture's RAW-editing path; files opened through ImageIO (Finder,
  QuickLook, Preview, Mail and similar clients) are guarded.
* **CoreGraphics:** the PDF parser and JBIG2.
* **QuickTime 7's still-image decoders** (FlashPix, Photoshop, SGI; ten CVEs fixed only for El
  Capitan in 2016). On Mavericks they are reached when a 32-bit app opens PICT, QuickTime-image or
  FlashPix files through ImageIO, and when `pictd` (which renders PICT for 64-bit apps) meets a PICT
  carrying QuickTime-compressed data. Closing these needs either disabling those formats for 32-bit
  apps or changing behaviour outside ImageIO; see `docs/cve/coverage-research.md` §7.1.
* **`sips --verify` / `--repair`** on an attacker-supplied ICC profile (CVE-2024-44236 and related
  CVEs): sips's own profile checker, a command-line operation.

These are ranked in [docs/cve/jp2-exr-imageio.md](docs/cve/jp2-exr-imageio.md) §4.3–4.4.

## Known differences from Apple's libraries

* **TIFF:** Apple's private PixarFilm compression (32908) is not supported.
* **PNG:** libpng 1.6 rejects some damaged files that 1.5 displayed, such as an IDAT chunk with a
  bad CRC, and applies its tighter chunk and size limits.
* **JPEG 2000:**
  * Enumerated YCbCr, PhotoYCC, YPbPr, esYCC, CIELab and ROMM colour spaces are converted with the
    standard formulas, not Kakadu's. No common encoder writes these spaces.
  * A truncated codestream shows what it contains instead of failing.
  * Written files record resolution correctly; Apple's wrote dots per inch as pixels per metre.
* **JPEG:** pixels differ by a few levels from Apple's, because Apple's IDCT was an approximation.
* **Photoshop:**
  * 1-bit (bitmap mode) files show black and white; Apple's reader showed mid-grey and black.
  * Semi-transparent pixels can differ by 1–2 levels when drawn (premultiplication rounding).
  * Files whose structure is impossible (sections larger than the file) are rejected.
* **SGI:** 16-bit RLE files decode correctly; Apple's reader produced streaks in some
  (`tv16.sgi` in Pillow's tests). Malformed files that Apple's reader "decoded" into garbage are
  rejected.
* **MPO:** frames the index places outside the file are left out (Apple's reader crashed on one
  such file), and a damaged index leaves the primary image readable.
* **ICC profiles:** apart from byte-identical system profiles, an embedded profile is handed to
  ColorSync rebuilt. Its name, colour transform and rendering are the same; unused tags are dropped.

## Compatibility testing

* **Applications.** Exercised in Safari 7 (local files and HTTP, including animation), Preview
  (open, and save in the new formats), QuickLook, Spotlight, `sips`, and Objective-C applications.
* **Garbage collection.** `tests/tools/iiop-gc.m` runs every format through NSImage and ImageIO,
  with the collector running continuously. Its results are identical to a manual
  reference-counting run on both architectures. None of the libraries contains Objective-C.
* **Threads.** Decoders keep no threads per open image (`tests/tools/iiop-threads.c`).
* **Robustness.** ImageIO keeps working if libImageIOPlus is missing (it is loaded weakly), and
  libImageIOPlus leaves alone any ImageIO whose plug-in records are not laid out as expected.
  Six Mavericks ImageIO builds (10.9.2 to 10.9.5 13F1911) were tested on both architectures.
* **Switches.** Setting the environment variable `IIOPLUS_DISABLE=1` for a process turns the new
  formats off in that process. Setting `IIOPLUS_DEBUG=1` copies ImageIO Plus's log messages to
  stderr.

## Building

Requirements:

* OS X 10.9 with Xcode 6.0.1, for its 10.9 SDK and its `ld64`, which can still link i386.
* A checkout path without spaces. Use a symlink if necessary.

```sh
toolchain/bootstrap.sh     # clang 22 (vendored), libc++, CMake, Ninja, NASM, Python, Meson
deps/build_deps.sh         # the third-party libraries, static, both architectures
./build.sh                 # everything into build/stage/ (the installer's payload), plus build/SHA256SUMS
```

`./build.sh NAME…` rebuilds single components: `ImageIOPlus WebP AVIF JXL HEIF QOI SGI MPO PSD
JPEG TIFF GIF PNG Radiance OpenEXR JP2 Types Agent Importer Licenses`. Every build checks each replacement's
exports against the original's.

Changes to third-party sources are patch files under `deps/patches/` and
`toolchain/patches/`, each beginning with a header that explains it. `scripts/check-patches.sh`
enforces the headers.

## Testing

The tools in `tests/tools/` build with `xcrun clang`. Each one's header comment describes it:

* `iiop-decode` decodes files and prints pixel hashes, properties, thumbnails and crops.
* `iiop-convert` and `iiop-diff` cover encoding and comparison.
* `iiop-types` lists ImageIO's registered types.
* `iiop-dng-guard` runs structural DNG/CVE regressions and validates DNG corpora without invoking
  RawCamera. Its deterministic mutation mode exercises the bounded parser directly.
* `iiop-icc` validates and reconstructs a profile corpus, checks the rebuilt output with both
  ColorSync and CoreGraphics, and has generated structural and deterministic mutation tests.
* `iiop-format-fixtures` generates SGI, MPO, PSD and oversized-dimension JPEG regressions.
* `tests/gen/icc_cve.py` writes ICC profiles and PNGs carrying the published ColorSync triggers.
* `tests/gen/bounds_regress.py` writes regression files for the PSD layer-record and JPEG 2000
  palette bounds fixes (its header says what a fixed build reports).
* `tests/gen/review_regress.py` writes regression files for the WebP animation, SGI DIMENSION,
  JPEG XL compressed-Exif and grey-profile fixes; `tests/gen/jxl_gray.c` writes a grey + alpha
  JPEG XL that keeps its own profile.
* `iiop-gc` and `iiop-threads` are described above.

Pointing `DYLD_LIBRARY_PATH` at `build/stage/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources`
runs any program on the staged libraries instead of the installed ones.

To fuzz, run `tests/fuzz/run.sh OUTDIR COUNT SEED-FILES…`. It decodes mutated copies of the seeds
on both architectures and keeps any that crash or hang.

## Licensing

ImageIO Plus's own code is in `src/` and `tests/`. The bundled libraries keep their licenses;
`./build.sh Licenses` collects their notices into `Packaging/DMG Image/Legal.txt`, which ships on
the disk image with the installer.

* **Permissive licenses (BSD, MIT, zlib, Apache-2.0 and similar):** zlib, libjpeg-turbo, libpng,
  giflib, libtiff, OpenJPEG, libwebp, dav1d, libaom, libavif, highway, brotli, Little CMS, libjxl,
  kvazaar, Imath, libdeflate and OpenEXR. libaom and libwebp also carry patent grants.
* **LGPL-3.0:** libheif and libde265, both statically linked into `libHEIF.dylib`.
  * The LGPL lets a user replace the LGPL parts. This repository provides the complete source
    and build scripts to relink `libHEIF.dylib` against modified versions.
  * If you distribute binaries, include the LGPL notices and point recipients to the corresponding
    source.
