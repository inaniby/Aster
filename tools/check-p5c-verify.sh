#!/bin/sh
# P5c HAL independent-verifier check: compiles src/verify on its own
# (-Werror, no emitter/packaging/HAL objects), builds hand-made HAL
# fixtures (tools/check-p5c-fixture.py, contract bytes only) and runs
# tools/check-p5c-verify.cpp: good fixture passes, each mutation
# (zeroed ops slot, non-NULL descriptor terminator, manifest target
# mismatch, direct impl call) FAILs by name, and the no-HAL sample
# APK is skipped unforced / FAILs forced.
# Usage:
#   sh tools/check-p5c-verify.sh [sample.apk]
# Default sample: ~/workspace/aster-adapt-t/p1-work/samples-final/app.apk
set -e
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SAMPLE="${1:-$HOME/workspace/aster-adapt-t/p1-work/samples-final/app.apk}"
TMP=$(mktemp -d /tmp/check-p5c-verify.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

# Independence guard: the verifier must not include headers from the
# DEX emitter, binding, manifest, packaging or HAL modules.
if grep -nE '#include.*(backend-dex|binding|manifest|packaging|hal/)' \
        "$ROOT/src/verify/apk_dex_verify.cpp" \
        "$ROOT/src/verify/apk_dex_verify.h"; then
    echo "FAIL verifier includes an emitter-side header"
    exit 1
fi
echo "PASS verifier includes no emitter-side headers"

# Serialise the compile with other workers' builds when flock exists.
if command -v flock >/dev/null 2>&1; then
    flock /tmp/aster-build.lock g++ -std=c++17 -O2 -Wall -Wextra \
        -Werror -o "$TMP/check-p5c-verify" \
        "$ROOT/src/verify/apk_dex_verify.cpp" \
        "$ROOT/tools/check-p5c-verify.cpp"
else
    g++ -std=c++17 -O2 -Wall -Wextra -Werror \
        -o "$TMP/check-p5c-verify" \
        "$ROOT/src/verify/apk_dex_verify.cpp" \
        "$ROOT/tools/check-p5c-verify.cpp"
fi
echo "PASS verifier module compiles standalone (-Werror)"

python3 "$ROOT/tools/check-p5c-fixture.py" "$SAMPLE" "$TMP/fixtures"
"$TMP/check-p5c-verify" "$TMP/fixtures" "$SAMPLE"
