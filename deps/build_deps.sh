#!/bin/bash
# Builds every third-party library ImageIO Plus links, as static archives for i386 and x86_64:
#   deps/build/<arch>/{include,lib}      consumed by build.sh
#   deps/work/                           sources, per-package build trees (scratch)
# Sources are the pristine tarballs pinned in versions.sh; changes to them are the patch files in
# deps/patches/<package>/, applied in name order.
#
# Usage: deps/build_deps.sh [package ...]     (default: all, in dependency order)
set -euo pipefail
DEPS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
. "$DEPS/../toolchain/scripts/common.sh"
. "$DEPS/versions.sh"

WORK="$DEPS/work"
OUT="$DEPS/build"
CLANG="$TBUILD/clang/bin"
LIBCXX="$TBUILD/libcxx"
[ -f "$LIBCXX/lib/libc++.a" ] || { echo "ERROR: run toolchain/bootstrap.sh first" >&2; exit 1; }

ALL_PACKAGES="zlib libjpeg-turbo libpng giflib libtiff openjpeg libwebp dav1d libaom libavif
              highway brotli lcms2 libjxl libde265 kvazaar libheif imath libdeflate openexr qoi"

manifest() { # manifest NAME FIELD  (FIELD: 2 version, 3 url, 4 sha256)
    echo "$DEPS_MANIFEST" | awk -F'|' -v n="$1" -v f="$2" '$1 == n { print $f }'
}

# unpack NAME: fresh source tree in $WORK/src/NAME-VERSION with the package's patches applied.
unpack() {
    local name="$1" version url sha archive dir
    version="$(manifest "$name" 2)"; url="$(manifest "$name" 3)"; sha="$(manifest "$name" 4)"
    case "$url" in *.tar.xz) archive="$WORK/src/$name-$version.tar.xz" ;; *) archive="$WORK/src/$name-$version.tar.gz" ;; esac
    fetch "$url" "$sha" "$archive"
    dir="$WORK/tree/$name-$version"
    rm -rf "$dir"; mkdir -p "$dir"
    tar xf "$archive" -C "$dir" --strip-components 1
    local patch
    for patch in "$DEPS/patches/$name"/*.patch; do
        [ -f "$patch" ] || continue
        echo "    patch $(basename "$patch")"
        patch -p1 --batch --forward -d "$dir" < "$patch"
    done
    SRC="$dir"
}

# Per-architecture compiler setup.
arch_env() {
    ARCH="$1"
    PREFIX="$OUT/$ARCH"
    mkdir -p "$PREFIX/lib" "$PREFIX/include" "$WORK/build"
    local harden="-fstack-protector-strong -D_FORTIFY_SOURCE=2 -ftrivial-auto-var-init=zero"
    local base="-arch $ARCH -mmacosx-version-min=10.9 -O2 -fPIC -fvisibility=hidden -fno-common $harden"
    # The 10.9 SDK's <assert.h> predates C11's static_assert macro.
    TARGET_CFLAGS="$base -Dstatic_assert=_Static_assert"
    TARGET_CXXFLAGS="$base -fvisibility-inlines-hidden -faligned-allocation -nostdinc++ -isystem $LIBCXX/include/c++/v1"
    # C libraries built by libtool must not see the static libc++ here: libtool folds archives named
    # in LDFLAGS into the static library it creates.
    TARGET_C_LDFLAGS="-arch $ARCH -mmacosx-version-min=10.9 -mlinker-version=241.8 -Wl,-U,__availability_version_check"
    TARGET_LDFLAGS="$TARGET_C_LDFLAGS -nostdlib++ $LIBCXX/lib/libc++.a"
    case "$ARCH" in i386) CPU=i386 ;; x86_64) CPU=x86_64 ;; esac
}

# cmake_build SOURCE_DIR [cmake args...]
cmake_build() {
    local src="$1"; shift
    local build="$WORK/build/$(basename "$src")-$ARCH"
    rm -rf "$build"
    cmake -G Ninja -S "$src" -B "$build" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$CLANG/clang" -DCMAKE_CXX_COMPILER="$CLANG/clang++" \
        -DCMAKE_AR="$CLANG/llvm-ar" -DCMAKE_RANLIB="$CLANG/llvm-ranlib" \
        -DCMAKE_ASM_NASM_COMPILER="$TBUILD/nasm/bin/nasm" \
        -DCMAKE_OSX_ARCHITECTURES="$ARCH" -DCMAKE_OSX_DEPLOYMENT_TARGET=10.9 -DCMAKE_OSX_SYSROOT="$SDK" \
        -DCMAKE_SYSTEM_PROCESSOR="$CPU" \
        -DCMAKE_C_FLAGS="$TARGET_CFLAGS" -DCMAKE_CXX_FLAGS="$TARGET_CXXFLAGS" \
        -DCMAKE_EXE_LINKER_FLAGS="$TARGET_LDFLAGS" -DCMAKE_SHARED_LINKER_FLAGS="$TARGET_LDFLAGS" \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_PREFIX_PATH="$PREFIX" -DCMAKE_FIND_ROOT_PATH="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_NAME_DIR="$PREFIX/lib" \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DBUILD_SHARED_LIBS=OFF \
        "$@"
    ninja -C "$build" -j"$NCPU"
    ninja -C "$build" install
}

# configure_build SOURCE_DIR [configure args...]
configure_build() {
    local src="$1"; shift
    ( cd "$src"
      CC="$CLANG/clang" CXX="$CLANG/clang++" AR="$CLANG/llvm-ar" RANLIB="$CLANG/llvm-ranlib" \
      CFLAGS="$TARGET_CFLAGS" CXXFLAGS="$TARGET_CXXFLAGS" LDFLAGS="$TARGET_C_LDFLAGS" \
      CPPFLAGS="-I$PREFIX/include" \
          ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" "$@"
      make -j"$NCPU"
      make install )
}

# meson_build SOURCE_DIR [meson args...]
meson_build() {
    local src="$1"; shift
    local build="$WORK/build/$(basename "$src")-$ARCH"
    local cross="$WORK/build/meson-cross-$ARCH.ini"
    rm -rf "$build"; mkdir -p "$WORK/build"
    local cflags; cflags="$(printf "'%s', " $TARGET_CFLAGS)"
    local ldflags; ldflags="$(printf "'%s', " -arch "$ARCH" -mmacosx-version-min=10.9 -mlinker-version=241.8 -Wl,-U,__availability_version_check)"
    cat > "$cross" <<CROSS
[binaries]
c = '$CLANG/clang'
ar = '$CLANG/llvm-ar'
strip = '/usr/bin/strip'
nasm = '$TBUILD/nasm/bin/nasm'
[built-in options]
c_args = [${cflags%, }]
c_link_args = [${ldflags%, }]
[host_machine]
system = 'darwin'
subsystem = 'macos'
kernel = 'xnu'
cpu_family = '$( [ "$ARCH" = i386 ] && echo x86 || echo x86_64 )'
cpu = '$CPU'
endian = 'little'
CROSS
    meson setup "$build" "$src" --cross-file "$cross" --prefix="$PREFIX" --libdir=lib \
        --buildtype=release --default-library=static "$@"
    ninja -C "$build" -j"$NCPU"
    ninja -C "$build" install
}

# ---- packages --------------------------------------------------------------------------------------

build_zlib() {
    configure_build "$SRC" --static
}

build_libjpeg-turbo() {
    # The libjpeg 6b API; arithmetic coding stays off, as in the library it replaces.
    cmake_build "$SRC" -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_JPEG7=OFF -DWITH_JPEG8=OFF \
        -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF -DWITH_SIMD=ON -DREQUIRE_SIMD=ON \
        -DWITH_ARITH_DEC=OFF -DWITH_ARITH_ENC=OFF
    # libJPEG.dylib's adapter reaches into the colour deconverter (switch_color_deconverter).
    cp "$SRC/src/jpegint.h" "$WORK/build/$(basename "$SRC")-$ARCH/jversion.h" "$PREFIX/include/"
}

build_libpng() {
    cmake_build "$SRC" -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
        -DPNG_FRAMEWORK=OFF -DZLIB_ROOT="$PREFIX"
}

build_giflib() {
    # giflib ships only a Makefile; its library is these sources.
    local objects="" f
    for f in dgif_lib egif_lib gifalloc gif_err gif_hash openbsd-reallocarray quantize; do
        "$CLANG/clang" $TARGET_CFLAGS -std=gnu99 -c "$SRC/$f.c" -o "$WORK/build/giflib-$ARCH-$f.o"
        objects="$objects $WORK/build/giflib-$ARCH-$f.o"
    done
    rm -f "$PREFIX/lib/libgif.a"
    "$CLANG/llvm-ar" rcs "$PREFIX/lib/libgif.a" $objects
    cp "$SRC/gif_lib.h" "$PREFIX/include/"
}

build_libtiff() {
    cmake_build "$SRC" -Dtiff-tools=OFF -Dtiff-tests=OFF -Dtiff-contrib=OFF -Dtiff-docs=OFF \
        -Dcxx=OFF -Djpeg=ON -Dold-jpeg=ON -Djpeg12=OFF -Dzlib=ON -Dpixarlog=ON -Dlzma=OFF -Dzstd=OFF \
        -Dwebp=OFF -Djbig=OFF -Dlerc=OFF -Dlibdeflate=OFF \
        -DJPEG_INCLUDE_DIR="$PREFIX/include" -DJPEG_LIBRARY="$PREFIX/lib/libjpeg.a" \
        -DZLIB_ROOT="$PREFIX"
}

build_openjpeg() {
    cmake_build "$SRC" -DBUILD_CODEC=OFF -DBUILD_TESTING=OFF -DBUILD_THIRDPARTY=OFF -DBUILD_STATIC_LIBS=ON
}

build_libwebp() {
    cmake_build "$SRC" -DWEBP_BUILD_ANIM_UTILS=OFF -DWEBP_BUILD_CWEBP=OFF -DWEBP_BUILD_DWEBP=OFF \
        -DWEBP_BUILD_GIF2WEBP=OFF -DWEBP_BUILD_IMG2WEBP=OFF -DWEBP_BUILD_VWEBP=OFF \
        -DWEBP_BUILD_WEBPINFO=OFF -DWEBP_BUILD_WEBPMUX=OFF -DWEBP_BUILD_EXTRAS=OFF \
        -DWEBP_BUILD_LIBWEBPMUX=ON -DWEBP_USE_THREAD=ON
}

build_dav1d() {
    local asm=true
    [ "$ARCH" = i386 ] && asm=false
    meson_build "$SRC" -Denable_tools=false -Denable_tests=false -Denable_examples=false \
        -Denable_asm=$asm -Dbitdepths=8,16
}

build_libaom() {
    # Encoder only: libavif decodes AV1 with dav1d.
    local cpu=x86_64
    [ "$ARCH" = i386 ] && cpu=generic
    cmake_build "$SRC" -DAOM_TARGET_CPU=$cpu -DCONFIG_AV1_DECODER=0 -DCONFIG_AV1_ENCODER=1 \
        -DENABLE_DOCS=0 -DENABLE_EXAMPLES=0 -DENABLE_TESTS=0 -DENABLE_TOOLS=0 -DENABLE_TESTDATA=0 \
        -DCONFIG_RUNTIME_CPU_DETECT=1 -DENABLE_NASM=ON
}

build_libavif() {
    cmake_build "$SRC" -DAVIF_CODEC_DAV1D=SYSTEM -DAVIF_CODEC_AOM=SYSTEM \
        -DAVIF_CODEC_AOM_DECODE=OFF -DAVIF_CODEC_AOM_ENCODE=ON \
        -DAVIF_LIBYUV=OFF -DAVIF_LIBSHARPYUV=OFF -DAVIF_LIBXML2=OFF -DAVIF_ZLIBPNG=OFF -DAVIF_JPEG=OFF \
        -DAVIF_BUILD_APPS=OFF -DAVIF_BUILD_TESTS=OFF -DAVIF_BUILD_EXAMPLES=OFF
}

build_highway() {
    cmake_build "$SRC" -DHWY_ENABLE_TESTS=OFF -DHWY_ENABLE_EXAMPLES=OFF -DHWY_ENABLE_CONTRIB=OFF \
        -DHWY_ENABLE_INSTALL=ON -DBUILD_TESTING=OFF
}

build_brotli() {
    cmake_build "$SRC" -DBROTLI_DISABLE_TESTS=ON -DBROTLI_BUILD_TOOLS=OFF
}

build_lcms2() {
    # The library and its headers; lcms2's command-line utilities are not needed.
    ( cd "$SRC"
      CC="$CLANG/clang" AR="$CLANG/llvm-ar" RANLIB="$CLANG/llvm-ranlib" \
      CFLAGS="$TARGET_CFLAGS" LDFLAGS="$TARGET_C_LDFLAGS" \
          ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" --disable-shared --enable-static \
              --without-jpeg --without-tiff --without-zlib
      make -C src -j"$NCPU"
      make -C src install
      make -C include install )
}

build_libjxl() {
    cmake_build "$SRC" -DBUILD_TESTING=OFF -DJPEGXL_ENABLE_TOOLS=OFF -DJPEGXL_ENABLE_EXAMPLES=OFF \
        -DJPEGXL_ENABLE_MANPAGES=OFF -DJPEGXL_ENABLE_BENCHMARK=OFF -DJPEGXL_ENABLE_JNI=OFF \
        -DJPEGXL_ENABLE_SJPEG=OFF -DJPEGXL_ENABLE_OPENEXR=OFF -DJPEGXL_ENABLE_JPEGLI=OFF \
        -DJPEGXL_ENABLE_DOXYGEN=OFF -DJPEGXL_ENABLE_SKCMS=OFF -DJPEGXL_ENABLE_VIEWERS=OFF \
        -DJPEGXL_ENABLE_PLUGINS=OFF -DJPEGXL_ENABLE_FUZZERS=OFF -DJPEGXL_BUNDLE_LIBPNG=OFF \
        -DJPEGXL_FORCE_SYSTEM_LCMS2=ON -DJPEGXL_FORCE_SYSTEM_HWY=ON -DJPEGXL_FORCE_SYSTEM_BROTLI=ON
}

build_libde265() {
    cmake_build "$SRC" -DENABLE_SDL=OFF -DENABLE_DECODER=OFF -DENABLE_ENCODER=OFF
}

build_kvazaar() {
    cmake_build "$SRC" -DBUILD_TESTS=OFF
}

build_libheif() {
    # HEVC only: AVIF is libAVIF's, and JPEG/JPEG 2000/uncompressed HEIF payloads stay unsupported.
    cmake_build "$SRC" -DWITH_LIBDE265=ON -DWITH_KVAZAAR=ON -DWITH_X265=OFF \
        -DWITH_AOM_DECODER=OFF -DWITH_AOM_ENCODER=OFF -DWITH_DAV1D=OFF -DWITH_RAV1E=OFF -DWITH_SvtEnc=OFF \
        -DWITH_JPEG_DECODER=OFF -DWITH_JPEG_ENCODER=OFF -DWITH_OpenJPEG_DECODER=OFF \
        -DWITH_OpenJPEG_ENCODER=OFF -DWITH_OPENJPH_DECODER=OFF -DWITH_OPENJPH_ENCODER=OFF \
        -DWITH_FFMPEG_DECODER=OFF -DWITH_UNCOMPRESSED_CODEC=OFF -DWITH_HEADER_COMPRESSION=OFF \
        -DWITH_LIBSHARPYUV=OFF -DWITH_GDK_PIXBUF=OFF -DWITH_EXAMPLES=OFF -DBUILD_TESTING=OFF \
        -DENABLE_PLUGIN_LOADING=OFF -DWITH_FUZZERS=OFF
}

build_imath() {
    cmake_build "$SRC" -DBUILD_TESTING=OFF -DPYTHON=OFF -DIMATH_INSTALL_PKG_CONFIG=ON
}

build_libdeflate() {
    cmake_build "$SRC" -DLIBDEFLATE_BUILD_SHARED_LIB=OFF -DLIBDEFLATE_BUILD_GZIP=OFF
}

build_openexr() {
    cmake_build "$SRC" -DBUILD_TESTING=OFF -DOPENEXR_BUILD_TOOLS=OFF -DOPENEXR_INSTALL_EXAMPLES=OFF \
        -DOPENEXR_BUILD_EXAMPLES=OFF -DOPENEXR_FORCE_INTERNAL_DEFLATE=OFF -DOPENEXR_FORCE_INTERNAL_IMATH=OFF
}

build_qoi() {
    # A single header, compiled into the QOI engine (commit ffb2d2cb74a1, 2026-09-27; no releases).
    cp "$SRC/qoi.h" "$PREFIX/include/"
}

# ---- driver -----------------------------------------------------------------------------------------

PACKAGES="${*:-$ALL_PACKAGES}"
for name in $PACKAGES; do
    for arch in i386 x86_64; do
        echo "### $name ($(manifest "$name" 2)) $arch"
        arch_env "$arch"
        unpack "$name"
        "build_$name"
    done
done
echo "### deps OK"
