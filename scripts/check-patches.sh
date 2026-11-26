#!/bin/bash
# Gate for upstream sources: third-party code changes only through patch files under
# deps/patches/<package>/ or toolchain/patches/, and each patch opens with a header that says
# why it exists (text before the first diff line).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
status=0
while IFS= read -r -d '' patch; do
    if ! awk '/^(--- |diff |From )/{exit} NF{found=1} END{exit !found}' "$patch"; then
        echo "${patch#$ROOT/}: no header explaining the patch"; status=1
    fi
done < <(find "$ROOT/deps/patches" "$ROOT/toolchain/patches" -name '*.patch' -print0 2>/dev/null)
[ $status -eq 0 ] && echo "check-patches: OK"
exit $status
