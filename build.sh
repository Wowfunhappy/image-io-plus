#!/bin/bash
# Builds ImageIO Plus into build/stage/, laid out exactly as it installs:
#   build/stage/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources/*.dylib
#   build/stage/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle
# Requires toolchain/bootstrap.sh and deps/build_deps.sh to have run.
#
# Usage: ./build.sh [component ...]   (default: everything)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
. "$ROOT/toolchain/scripts/common.sh"

OUT="$ROOT/build"
OBJ="$OUT/obj"
STAGE="$OUT/stage"
RES_DIR=/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources
RES="$STAGE$RES_DIR"
DEPS="$ROOT/deps/build"
CLANG="$TBUILD/clang/bin/clang"
LIBCXX="$TBUILD/libcxx"
ARCHS="i386 x86_64"
mkdir -p "$OBJ" "$RES"

HARDEN="-fstack-protector-strong -D_FORTIFY_SOURCE=2 -ftrivial-auto-var-init=zero"
WARN="-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Werror=implicit-function-declaration -Werror=return-type"
COMMON_CFLAGS="-mmacosx-version-min=10.9 -O2 -fvisibility=hidden -fno-common $HARDEN $WARN"

# compile ARCH OUTPUT SOURCE [flags...]
compile() {
    local arch="$1" output="$2" source="$3"; shift 3
    mkdir -p "$(dirname "$output")"
    case "$source" in
        *.cc|*.cpp) "$CLANG" -x c++ -std=c++17 -arch "$arch" $COMMON_CFLAGS -fvisibility-inlines-hidden -faligned-allocation \
                        -nostdinc++ -isystem "$LIBCXX/include/c++/v1" -I"$DEPS/$arch/include" "$@" -c "$source" -o "$output" ;;
        *)          "$CLANG" -std=gnu11 -arch "$arch" $COMMON_CFLAGS -I"$DEPS/$arch/include" "$@" -c "$source" -o "$output" ;;
    esac
}

# link_dylib NAME EXPORTS_FILE "OBJECTS" "LIBS" [ld flags...]
#   one slice per arch from $OBJ/<arch>/<NAME>/*.o, then lipo; install name in ImageIO's Resources.
link_dylib() {
    local name="$1" exports="$2" libs="$3"; shift 3
    local slices=""
    for arch in $ARCHS; do
        local objects
        objects="$(ls "$OBJ/$arch/$name"/*.o)"
        local archlibs="${libs//@ARCH@/$arch}"
        "$CLANG" -arch "$arch" -dynamiclib -mmacosx-version-min=10.9 -mlinker-version=241.8 \
            -install_name "$RES_DIR/$name.dylib" -compatibility_version 1.0.0 -current_version 1.0.0 \
            -Wl,-exported_symbols_list,"$exports" -Wl,-dead_strip -Wl,-U,__availability_version_check \
            -o "$OBJ/$arch/$name.dylib" $objects $archlibs "$@"
        slices="$slices $OBJ/$arch/$name.dylib"
    done
    lipo -create $slices -output "$RES/$name.dylib"
    echo "    LINKED $name.dylib"
}

CXX_RUNTIME="-nostdlib++ $LIBCXX/lib/libc++.a"
FRAMEWORKS="-framework ApplicationServices -framework CoreFoundation"

# ---- components -------------------------------------------------------------------------------------

ENGINE_COMMON="src/Engines/Common/EngineSupport.c src/Engines/Common/Color.c src/Engines/Common/Exif.c src/Common/ICCProfile.c"

build_ImageIOPlus() {
    for arch in $ARCHS; do
        for f in src/ImageIOPlus/Host.c src/ImageIOPlus/Registry.c src/ImageIOPlus/Identify.c \
                 src/ImageIOPlus/DNGGuard.c src/ImageIOPlus/ICCHooks.c src/Common/ICCProfile.c; do
            compile "$arch" "$OBJ/$arch/libImageIOPlus/$(basename "${f%.*}").o" "$ROOT/$f"
        done
    done
    link_dylib libImageIOPlus "$ROOT/src/ImageIOPlus/libImageIOPlus.exports" "" $FRAMEWORKS
}

build_engine() { # build_engine NAME "SOURCES" "LIBS" [extra compile flags]
    local name="$1" sources="$2" libs="$3"; shift 3
    for arch in $ARCHS; do
        rm -rf "$OBJ/$arch/$name"
        for f in $ENGINE_COMMON $sources; do
            compile "$arch" "$OBJ/$arch/$name/$(basename "${f%.*}").o" "$ROOT/$f" "$@"
        done
    done
    link_dylib "$name" "$ROOT/src/Engines/engine.exports" "$libs" $FRAMEWORKS
}

build_WebP() {
    build_engine libWebP "src/Engines/WebP/WebPEngine.c" \
        "$DEPS/@ARCH@/lib/libwebpmux.a $DEPS/@ARCH@/lib/libwebpdemux.a $DEPS/@ARCH@/lib/libwebp.a $DEPS/@ARCH@/lib/libsharpyuv.a"
}

build_AVIF() {
    build_engine libAVIF "src/Engines/AVIF/AVIFEngine.c" \
        "$DEPS/@ARCH@/lib/libavif.a $DEPS/@ARCH@/lib/libdav1d.a $DEPS/@ARCH@/lib/libaom.a $CXX_RUNTIME"
}

build_JXL() {
    local d="$DEPS/@ARCH@/lib"
    build_engine libJXL "src/Engines/JXL/JXLEngine.c" \
        "$d/libjxl.a $d/libjxl_cms.a $d/libhwy.a $d/libbrotlienc.a $d/libbrotlidec.a $d/libbrotlicommon.a $d/liblcms2.a $CXX_RUNTIME"
}

build_HEIF() {
    local d="$DEPS/@ARCH@/lib"
    build_engine libHEIF "src/Engines/HEIF/HEIFEngine.c" "$d/libheif.a $d/libde265.a $d/libkvazaar.a $CXX_RUNTIME"
}

build_SGI() {
    build_engine libSGI "src/Engines/SGI/SGIEngine.c" ""
}

build_QOI() {
    build_engine libQOI "src/Engines/QOI/QOIEngine.c" ""
}

build_MPO() {
    build_engine libMPO "src/Engines/MPO/MPOEngine.c" ""
}

build_PSD() {
    build_engine libPSD "src/Engines/PSD/PSDEngine.c" "-lz"
}

# build_adapter NAME "SOURCES" "LIBS" [extra compile flags]: an original ImageIO codec dylib's ABI.
# Exports exactly the original's symbols, and loads libImageIOPlus so the registry hook is present
# before ImageIO initializes. The load is weak: nothing is imported from it, and an adapter whose
# libImageIOPlus is missing (midway through an install or uninstall) must still load, so that every
# process linking ImageIO keeps launching.
build_adapter() {
    local name="$1" sources="$2" libs="$3"; shift 3
    for arch in $ARCHS; do
        rm -rf "$OBJ/$arch/$name"
        for f in $sources; do
            compile "$arch" "$OBJ/$arch/$name/$(basename "${f%.*}").o" "$ROOT/$f" "$@"
        done
    done
    local exports="$OBJ/$name.exports"
    sed 's/^_//' "$ROOT/docs/abi/$name.x86_64.exports" | sed 's/^/_/' > "$exports"
    link_dylib "$name" "$exports" "$libs" "-Wl,-weak_library,$RES/libImageIOPlus.dylib"
}

build_GIF() {
    build_adapter libGIF "src/Adapters/GIF/GIFAdapter.c" "$DEPS/@ARCH@/lib/libgif.a"
}

# alias_flags FILE: ld -alias/-u flags for "target alias" lines (comments start with #).
alias_flags() {
    grep -v '^#' "$1" | while read -r target alias; do
        printf -- '-Wl,-alias,%s,%s -Wl,-u,%s ' "$target" "$alias" "$target"
    done
}

build_JPEG() {
    build_adapter libJPEG "src/Adapters/JPEG/JPEGAdapter.c" \
        "$DEPS/@ARCH@/lib/libjpeg.a $(alias_flags "$ROOT/src/Adapters/JPEG/aliases.txt")"
}

build_TIFF() {
    local d="$DEPS/@ARCH@/lib"
    build_adapter libTIFF "src/Adapters/TIFF/TIFFAdapter.c" "$d/libtiff.a $d/libjpeg.a $d/libz.a"
}

build_JP2() {
    build_adapter libJP2 "src/Adapters/JP2/JP2Adapter.c" "$DEPS/@ARCH@/lib/libopenjp2.a -framework CoreFoundation" \
        -DOPJ_STATIC -I"$DEPS/x86_64/include/openjpeg-2.5"
}

build_OpenEXR() {
    local d="$DEPS/@ARCH@/lib"
    build_adapter libOpenEXR "src/Adapters/OpenEXR/OpenEXRAdapter.cc src/Adapters/OpenEXR/Gamma.c" \
        "$d/libOpenEXR-3_5.a $d/libOpenEXRCore-3_5.a $d/libIlmThread-3_5.a $d/libIex-3_5.a $d/libImath-3_2.a $d/libdeflate.a $CXX_RUNTIME -framework CoreFoundation" \
        -ffp-contract=off -I"$DEPS/x86_64/include/OpenEXR" -I"$DEPS/x86_64/include/Imath"
}

build_PNG() {
    build_adapter libPng "src/Adapters/PNG/PNGAdapter.c" "$DEPS/@ARCH@/lib/libpng16.a $DEPS/@ARCH@/lib/libz.a"
}

build_Radiance() {
    build_adapter libRadiance "src/Adapters/Radiance/RadianceAdapter.c" "" -ffp-contract=off
}

# System-wide type declarations, beside Apple's RawCameraTypes.bundle.
build_Types() {
    local bundle="$STAGE/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle"
    rm -rf "$bundle"
    mkdir -p "$bundle"
    plutil -lint "$ROOT/src/ImageIOPlusTypes.bundle/Info.plist" > /dev/null
    # The standard layout: Launch Services finds UTTypeIconFile only in Contents/Resources.
    mkdir -p "$bundle/Contents/Resources"
    cp "$ROOT/src/ImageIOPlusTypes.bundle/Info.plist" "$bundle/Contents/Info.plist"
    cp "$ROOT/src/ImageIOPlusTypes.bundle/Icons/"*.icns "$bundle/Contents/Resources/"
    echo "    STAGED ImageIOPlusTypes.bundle"
}

# Per-user login job that makes Preview the default application for the new types where none is set.
build_Agent() {
    local name=Wowfunhappy.imageioplus.defaultapp.plist
    mkdir -p "$STAGE/Library/LaunchAgents"
    plutil -lint "$ROOT/src/LaunchAgent/$name" > /dev/null
    cp "$ROOT/src/LaunchAgent/$name" "$STAGE/Library/LaunchAgents/$name"
    chmod 644 "$STAGE/Library/LaunchAgents/$name"
    echo "    STAGED $name"
}

# Spotlight metadata for the new types (the system's Image.mdimporter lists its types explicitly).
build_Importer() {
    local bundle="$STAGE/Library/Spotlight/ImageIOPlus.mdimporter" slices="" arch
    rm -rf "$bundle"
    mkdir -p "$bundle/Contents/MacOS"
    for arch in $ARCHS; do
        compile "$arch" "$OBJ/$arch/Importer/ImageIOPlusImporter.o" "$ROOT/src/SpotlightImporter/ImageIOPlusImporter.c"
        "$CLANG" -arch "$arch" -bundle -mmacosx-version-min=10.9 -mlinker-version=241.8 -Wl,-dead_strip \
            -Wl,-U,__availability_version_check -o "$OBJ/$arch/Importer/ImageIOPlus" "$OBJ/$arch/Importer/ImageIOPlusImporter.o" \
            -framework ApplicationServices -framework CoreServices -framework CoreFoundation
        slices="$slices $OBJ/$arch/Importer/ImageIOPlus"
    done
    lipo -create $slices -output "$bundle/Contents/MacOS/ImageIOPlus"
    plutil -lint "$ROOT/src/SpotlightImporter/Info.plist" > /dev/null
    cp "$ROOT/src/SpotlightImporter/Info.plist" "$bundle/Contents/Info.plist"
    echo "    BUILT ImageIOPlus.mdimporter"
}

# Third-party license, copyright and patent notices for the libraries linked into the dylibs, one
# folder per package, for the package's documentation. Not installed into /System.
# The license, copyright and patent notices of every bundled library, from its source tree.
license_files() {
    local f
    for f in "$1"*; do
        case "$(basename "$f")" in
            LICENSE*|COPYING*|COPYRIGHT*|PATENTS*|README.ijg) [ -f "$f" ] && echo "$f" ;;
        esac
    done
}

build_Licenses() {
    local tree="$ROOT/deps/work/tree" dir f
    for dir in "$tree"/*/; do
        [ -n "$(license_files "$dir")" ] || { echo "no license file for $(basename "$dir")"; return 1; }
    done

    # All of them in one file, for the disk image that carries the installer.
    local legal="$ROOT/Packaging/DMG Image/Legal.txt"
    if [ ! -d "$(dirname "$legal")" ]; then
        echo "    SKIPPED Legal.txt: no Packaging/DMG Image folder"
        return 0
    fi
    local rule="================================================================================"
    {
        # Opening sentence as worded in Apple's acknowledgements and those of Packages.
        echo "Portions of this Software may utilize the following copyrighted material, the use of which"
        echo "is hereby acknowledged."
        echo
        # Statements two of the licenses require in the documentation of binary distributions, in
        # their own words: the IJG license (libjpeg-turbo) and the Berkeley license of libtiff's
        # tif_lzw.c.
        echo "This software is based in part on the work of the Independent JPEG Group."
        echo "This product includes software developed by the University of California, Berkeley."
        echo
        for dir in "$tree"/*/; do echo "  $(basename "$dir")"; done
        for dir in "$tree"/*/; do
            printf '\n\n%s\n%s\n%s\n' "$rule" "$(basename "$dir")" "$rule"
            license_files "$dir" | while IFS= read -r f; do
                printf '\n--- %s ---\n\n' "$(basename "$f")"
                cat "$f"
            done
        done
    } > "$legal"
    echo "    WROTE Packaging/DMG Image/Legal.txt"
}

# ---- gates ------------------------------------------------------------------------------------------

# Every adapter exports exactly the original dylib's symbols, on both architectures.
check_exports() {
    local status=0 f name arch
    for f in "$ROOT"/docs/abi/lib*.x86_64.exports; do
        name="$(basename "$f" .x86_64.exports)"
        [ -f "$RES/$name.dylib" ] || continue
        for arch in $ARCHS; do
            if ! diff <(nm -arch "$arch" -gU "$RES/$name.dylib" | awk '{print $3}' | sort) \
                      "$ROOT/docs/abi/$name.$arch.exports" > /dev/null; then
                echo "EXPORTS MISMATCH: $name ($arch)"; status=1
            fi
        done
    done
    return $status
}

# The stage is the package payload root, so anything else in it would be installed. Stray files
# (a "-" written by a Terminal defaults export, a removed component) fail the build.
check_stage() {
    local expected extra
    # Finder writes .DS_Store files whenever the stage is browsed (to add it to a package); they are
    # window metadata, not payload.
    find "$STAGE" -name .DS_Store -delete
    expected="$(printf '%s\n' \
        "${RES_DIR#/}/libImageIOPlus.dylib" "${RES_DIR#/}/libWebP.dylib" "${RES_DIR#/}/libAVIF.dylib" \
        "${RES_DIR#/}/libJXL.dylib" "${RES_DIR#/}/libHEIF.dylib" "${RES_DIR#/}/libSGI.dylib" \
        "${RES_DIR#/}/libMPO.dylib" "${RES_DIR#/}/libPSD.dylib" "${RES_DIR#/}/libQOI.dylib" \
        "${RES_DIR#/}/libGIF.dylib" \
        "${RES_DIR#/}/libJP2.dylib" "${RES_DIR#/}/libJPEG.dylib" "${RES_DIR#/}/libOpenEXR.dylib" \
        "${RES_DIR#/}/libPng.dylib" "${RES_DIR#/}/libRadiance.dylib" "${RES_DIR#/}/libTIFF.dylib" \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Info.plist \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/avif.icns \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/heic.icns \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/heif.icns \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/jxl.icns \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/qoi.icns \
        System/Library/CoreServices/CoreTypes.bundle/Contents/Library/ImageIOPlusTypes.bundle/Contents/Resources/webp.icns \
        Library/LaunchAgents/Wowfunhappy.imageioplus.defaultapp.plist \
        Library/Spotlight/ImageIOPlus.mdimporter/Contents/Info.plist \
        Library/Spotlight/ImageIOPlus.mdimporter/Contents/MacOS/ImageIOPlus | LC_ALL=C sort)"
    extra="$(cd "$STAGE" && find . \( -type f -o -type l \) | sed 's|^\./||' | LC_ALL=C sort |
             LC_ALL=C comm -23 - <(printf '%s\n' "$expected"))"
    if [ -n "$extra" ]; then
        echo "UNEXPECTED FILES IN $STAGE (they would be installed; remove them):"
        printf '%s\n' "$extra" | sed 's/^/    /'
        return 1
    fi
}

COMPONENTS="${*:-ImageIOPlus WebP AVIF JXL HEIF QOI SGI MPO PSD JPEG TIFF GIF PNG Radiance OpenEXR JP2 Types Agent Importer Licenses}"
for component in $COMPONENTS; do
    echo "### $component"
    "build_$component"
done
check_exports
check_stage
(cd "$STAGE" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | LC_ALL=C sort | xargs shasum -a 256) > "$OUT/SHA256SUMS"
echo "### build OK -> $STAGE"
