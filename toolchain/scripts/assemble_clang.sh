#!/bin/bash
# Unpack the vendored clang into build/clang and give it the libc++ 22 headers its host-tool builds
# compile against (the dylibs beside them are what those host tools load at run time).
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VENDOR="$TOOLCHAIN/vendor/clang"
OUT="$TBUILD/clang"
rm -rf "$OUT"; mkdir -p "$OUT/bin"
bunzip2 -c "$VENDOR/bin/clang-22.bz2" > "$OUT/bin/clang-22"
chmod +x "$OUT/bin/clang-22"
cp "$VENDOR/bin/llvm-ar" "$OUT/bin/"
( cd "$OUT/bin" && ln -sf clang-22 clang && ln -sf clang clang++ && ln -sf llvm-ar llvm-ranlib )
# clang runs dsymutil after any one-step compile-and-link with -g; Xcode 6's cannot read clang 22's
# objects, and nothing here ships dSYMs.
printf '#!/bin/sh\nexit 0\n' > "$OUT/bin/dsymutil"
chmod +x "$OUT/bin/dsymutil"
cp -R "$VENDOR/lib" "$OUT/lib"
( cd "$OUT/lib"
  for base in libc++ libc++abi libunwind; do
      ln -sf "$base.1.0.dylib" "$base.1.dylib"; ln -sf "$base.1.dylib" "$base.dylib"
  done )

. "$TOOLCHAIN/scripts/llvm-source.sh"
llvm_source_extract
H="$OUT/include/c++/v1"
mkdir -p "$H"
cp -R "$LLVM_SRC/libcxx/include/" "$H/"
cp "$LLVM_SRC/libcxxabi/include/cxxabi.h" "$LLVM_SRC/libcxxabi/include/__cxxabi_config.h" "$H/"
"$TOOLCHAIN/scripts/gen_config_site.sh" > "$H/__config_site"
cp "$LLVM_SRC/libcxx/vendor/llvm/default_assertion_handler.in" "$H/__assertion_handler"
"$OUT/bin/clang" --version | head -1
