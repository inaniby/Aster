#!/bin/sh
# P4 independent verifier check: compiles src/verify on its own
# (-Werror, no emitter/packaging objects) and runs
# tools/check-p4-verify.cpp against the P1 sample APK (native
# carrier, no DEX) plus hand-built and corrupted DEX fixtures.
# Usage:
#   sh tools/check-p4-verify.sh [sample.apk]
# Default sample: ~/workspace/aster-adapt-t/p1-work/samples-final/app.apk
set -e
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SAMPLE="${1:-$HOME/workspace/aster-adapt-t/p1-work/samples-final/app.apk}"
TMP=$(mktemp -d /tmp/check-p4-verify.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

# Independence guard: the verifier must not include headers from the
# DEX emitter, binding, manifest or packaging modules.
if grep -nE '#include.*(backend-dex|binding|manifest|packaging)' \
        "$ROOT/src/verify/apk_dex_verify.cpp" \
        "$ROOT/src/verify/apk_dex_verify.h"; then
    echo "FAIL verifier includes an emitter-side header"
    exit 1
fi
echo "PASS verifier includes no emitter-side headers"

g++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -o "$TMP/check-p4-verify" \
    "$ROOT/src/verify/apk_dex_verify.cpp" \
    "$ROOT/tools/check-p4-verify.cpp"
echo "PASS verifier module compiles standalone (-Werror)"

"$TMP/check-p4-verify" "$SAMPLE"
