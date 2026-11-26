#!/bin/bash
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VERSION=1.13.2
SHA256=974d6b2f4eeefa25625d34da3cb36bdcebe7fbce40f4c16ac0835fd1c0cbae17
fetch "https://github.com/ninja-build/ninja/archive/refs/tags/v$VERSION.tar.gz" $SHA256 "$TBUILD/src/ninja-$VERSION.tar.gz"
WORK="$TBUILD/work/ninja"; rm -rf "$WORK"; mkdir -p "$WORK"
tar xzf "$TBUILD/src/ninja-$VERSION.tar.gz" -C "$WORK"
cmake -S "$WORK/ninja-$VERSION" -B "$WORK/b" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DCMAKE_C_COMPILER="$HOST_CC" -DCMAKE_CXX_COMPILER="$HOST_CXX" -DCMAKE_OSX_SYSROOT="$SDK" \
    -DCMAKE_C_FLAGS="$HOST_CFLAGS" -DCMAKE_CXX_FLAGS="$HOST_CXXFLAGS" -DCMAKE_EXE_LINKER_FLAGS="$HOST_LDFLAGS" \
    -DCMAKE_INSTALL_PREFIX="$TBUILD/ninja"
cmake --build "$WORK/b" -j"$NCPU"
cmake --install "$WORK/b"
cd "$TBUILD" && rm -rf "$WORK"
"$TBUILD/ninja/bin/ninja" --version
