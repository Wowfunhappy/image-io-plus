#!/bin/bash
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VERSION=3.31.12
SHA256=5f3fd5a54dfa65602bdbed64f981a72673cc19f2d304cc2955cf0dfa0cfd8272
fetch "https://github.com/Kitware/CMake/releases/download/v$VERSION/cmake-$VERSION.tar.gz" $SHA256 "$TBUILD/src/cmake-$VERSION.tar.gz"
WORK="$TBUILD/work/cmake"; rm -rf "$WORK"; mkdir -p "$WORK"
tar xzf "$TBUILD/src/cmake-$VERSION.tar.gz" -C "$WORK"
cd "$WORK/cmake-$VERSION"
CC="$HOST_CC" CXX="$HOST_CXX" CFLAGS="$HOST_CFLAGS" CXXFLAGS="$HOST_CXXFLAGS" LDFLAGS="$HOST_LDFLAGS" \
    ./bootstrap --prefix="$TBUILD/cmake" --parallel="$NCPU" --no-qt-gui \
    -- -DCMAKE_USE_OPENSSL=OFF -DCMAKE_USE_SYSTEM_CURL=OFF -DCMAKE_USE_SYSTEM_LIBRARIES=OFF -DBUILD_TESTING=OFF -DCMAKE_OSX_SYSROOT="$SDK"
make -j"$NCPU"
make install
cd "$TBUILD" && rm -rf "$WORK"
"$TBUILD/cmake/bin/cmake" --version | head -1
