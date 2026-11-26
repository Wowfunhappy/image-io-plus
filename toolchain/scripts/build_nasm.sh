#!/bin/bash
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VERSION=2.16.03
SHA256=1412a1c760bbd05db026b6c0d1657affd6631cd0a63cddb6f73cc6d4aa616148
fetch "https://www.nasm.us/pub/nasm/releasebuilds/$VERSION/nasm-$VERSION.tar.xz" $SHA256 "$TBUILD/src/nasm-$VERSION.tar.xz"
WORK="$TBUILD/work/nasm"; rm -rf "$WORK"; mkdir -p "$WORK"
tar xJf "$TBUILD/src/nasm-$VERSION.tar.xz" -C "$WORK"
cd "$WORK/nasm-$VERSION"
CC="$HOST_CC" CFLAGS="$HOST_CFLAGS -Wno-error=attributes -Wno-error=ignored-attributes" LDFLAGS="$HOST_LDFLAGS" ./configure --prefix="$TBUILD/nasm"
make -j"$NCPU" nasm ndisasm
mkdir -p "$TBUILD/nasm/bin"; cp nasm ndisasm "$TBUILD/nasm/bin/"
cd "$TBUILD" && rm -rf "$WORK"
"$TBUILD/nasm/bin/nasm" -v
