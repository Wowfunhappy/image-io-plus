#!/bin/bash
# Reconstructs toolchain/build/ (gitignored) from toolchain/vendor/ and toolchain/scripts/.
# Idempotent: each step is skipped when its output is present; delete build/<tool> to redo one.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
. "$HERE/scripts/common.sh"
step() { echo "### $1"; }
step "clang";   [ -x "$TBUILD/clang/bin/clang-22" ] && [ -f "$TBUILD/clang/include/c++/v1/__config_site" ] || "$HERE/scripts/assemble_clang.sh"
step "cmake";   [ -x "$TBUILD/cmake/bin/cmake" ]     || "$HERE/scripts/build_cmake.sh"
step "ninja";   [ -x "$TBUILD/ninja/bin/ninja" ]     || "$HERE/scripts/build_ninja.sh"
step "nasm";    [ -x "$TBUILD/nasm/bin/nasm" ]       || "$HERE/scripts/build_nasm.sh"
step "python3"; [ -x "$TBUILD/python3/bin/python3" ] || "$HERE/scripts/build_python3.sh"
step "meson";   [ -x "$TBUILD/meson/bin/meson" ]     || "$HERE/scripts/build_meson.sh"
step "libc++";  [ -f "$TBUILD/libcxx/lib/libc++.a" ] || "$HERE/scripts/build_libcxx.sh"
echo "### toolchain ready under $TBUILD"
