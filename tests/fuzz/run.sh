#!/bin/bash
# run.sh OUTDIR COUNT SEED-FILE...
# Mutates the seeds (tests/fuzz/mutate.py), then decodes every mutant through ImageIO, as installed
# or as staged when DYLD_LIBRARY_PATH points at the stage, on both architectures, each with a
# thumbnail and a crop (iiop-decode -t -c), under a 20 s alarm. Crashes (signals) and hangs are
# copied to OUTDIR/findings with the architecture in the name; the summary goes to stdout.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
TOOLS="$HERE/../../build/test"
OUT="$1"; COUNT="$2"; shift 2
rm -rf "$OUT"
mkdir -p "$OUT/mutants" "$OUT/findings" "$OUT/scratch"
python "$HERE/mutate.py" "$OUT/mutants" "$COUNT" 1 "$@"
crashes=0; hangs=0; runs=0
for arch in x86_64 i386; do
    for m in "$OUT"/mutants/*; do
        perl -e 'alarm shift; exec @ARGV' 20 arch -$arch "$TOOLS/iiop-decode" -o "$OUT/scratch" -t 64 -c "$m" > /dev/null 2>&1
        rc=$?
        rm -f "$OUT"/scratch/*
        runs=$((runs + 1))
        if [ $rc -eq 142 ]; then
            hangs=$((hangs + 1)); cp "$m" "$OUT/findings/hang.$arch.$(basename "$m")"
        elif [ $rc -ge 128 ]; then
            crashes=$((crashes + 1)); cp "$m" "$OUT/findings/crash$((rc - 128)).$arch.$(basename "$m")"
        fi
    done
done
echo "runs=$runs crashes=$crashes hangs=$hangs"
ls "$OUT/findings"
