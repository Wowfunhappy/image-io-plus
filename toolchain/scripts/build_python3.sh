#!/bin/bash
# The Python 3 that runs Meson (dav1d's build system); 10.9 ships only 2.7.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VERSION=3.9.21
SHA256=667c3ba2ca98d39ead1162f6548c3475768582e2ff89e0821d25eb956ac09944
fetch "https://www.python.org/ftp/python/$VERSION/Python-$VERSION.tgz" $SHA256 "$TBUILD/src/Python-$VERSION.tgz"
WORK="$TBUILD/work/python3"; rm -rf "$WORK"; mkdir -p "$WORK"
tar xzf "$TBUILD/src/Python-$VERSION.tgz" -C "$WORK"
cd "$WORK/Python-$VERSION"
# CPython 3.9's configure probes are pre-C99 in places; clang 16+ rejects those by default.
./configure CC="$HOST_CC" CFLAGS="$HOST_CFLAGS -Wno-implicit-function-declaration -Wno-implicit-int" \
    LDFLAGS="$HOST_LDFLAGS" --prefix="$TBUILD/python3" --without-ensurepip
make -j"$NCPU"
make install
cd "$TBUILD" && rm -rf "$WORK"
"$TBUILD/python3/bin/python3" --version
