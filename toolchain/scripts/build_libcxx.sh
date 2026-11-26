#!/bin/bash
# The C++ runtime linked into the C++ engines: libc++ and libc++abi 22, static, i386 + x86_64,
# hermetic (hidden visibility, so each dylib's copy stays private beside the system's libc++), on
# the system unwinder, with libc++'s fast hardening mode on by default.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
. "$TOOLCHAIN/scripts/llvm-source.sh"
llvm_source_extract

OUT="$TBUILD/libcxx"
WORK="$TBUILD/work/libcxx"
rm -rf "$OUT" "$WORK"
mkdir -p "$OUT/lib"
for arch in i386 x86_64; do
    cmake -G Ninja -S "$LLVM_SRC/runtimes" -B "$WORK/$arch" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$TBUILD/clang/bin/clang" -DCMAKE_CXX_COMPILER="$TBUILD/clang/bin/clang++" \
        -DCMAKE_AR="$TBUILD/clang/bin/llvm-ar" -DCMAKE_RANLIB="$TBUILD/clang/bin/llvm-ranlib" \
        -DCMAKE_OSX_ARCHITECTURES=$arch -DCMAKE_OSX_DEPLOYMENT_TARGET=10.9 -DCMAKE_OSX_SYSROOT="$SDK" \
        -DCMAKE_EXE_LINKER_FLAGS="-mlinker-version=241.8 -Wl,-U,__availability_version_check" \
        -DCMAKE_SHARED_LINKER_FLAGS="-mlinker-version=241.8 -Wl,-U,__availability_version_check" \
        -DCMAKE_INSTALL_PREFIX="$WORK/install-$arch" \
        -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
        -DLIBCXX_CXX_ABI=libcxxabi \
        -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF \
        -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON \
        -DLIBCXX_HERMETIC_STATIC_LIBRARY=ON -DLIBCXXABI_HERMETIC_STATIC_LIBRARY=ON \
        -DLIBCXXABI_USE_LLVM_UNWINDER=OFF \
        -DLIBCXX_ENABLE_VENDOR_AVAILABILITY_ANNOTATIONS=OFF \
        -DLIBCXX_HARDENING_MODE=fast -DLIBCXX_ENABLE_FILESYSTEM=OFF \
        -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
        -DLIBCXX_INSTALL_MODULES=OFF
    ninja -C "$WORK/$arch" -j"$NCPU" install-cxx install-cxxabi
done
cp -R "$WORK/install-x86_64/include" "$OUT/include"
for lib in libc++.a libc++abi.a libc++experimental.a; do
    [ -f "$WORK/install-x86_64/lib/$lib" ] || continue
    lipo -create "$WORK/install-i386/lib/$lib" "$WORK/install-x86_64/lib/$lib" -output "$OUT/lib/$lib"
done
cmp -s "$WORK/install-i386/include/c++/v1/__config_site" "$OUT/include/c++/v1/__config_site" \
    || { echo "ERROR: i386 and x86_64 __config_site differ" >&2; exit 1; }
rm -rf "$WORK"
lipo -info "$OUT/lib/libc++.a"
