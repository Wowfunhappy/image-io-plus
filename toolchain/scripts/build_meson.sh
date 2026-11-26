#!/bin/bash
# Meson runs from its source tree; build/meson/bin/meson is a launcher bound to the toolchain python3.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"
VERSION=1.11.1
SHA256=6788ae299979643f8d841bcaf64352558436cae45a0355148a3aeeccf7913866
fetch "https://github.com/mesonbuild/meson/releases/download/$VERSION/meson-$VERSION.tar.gz" $SHA256 "$TBUILD/src/meson-$VERSION.tar.gz"
rm -rf "$TBUILD/meson"; mkdir -p "$TBUILD/meson/bin"
tar xzf "$TBUILD/src/meson-$VERSION.tar.gz" -C "$TBUILD/meson"
printf '#!/bin/sh\nexec "%s" "%s" "$@"\n' "$TBUILD/python3/bin/python3" "$TBUILD/meson/meson-$VERSION/meson.py" > "$TBUILD/meson/bin/meson"
chmod +x "$TBUILD/meson/bin/meson"
"$TBUILD/meson/bin/meson" --version
