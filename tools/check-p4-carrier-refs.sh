#!/bin/sh
# P4 carrier external-reference check: compile backend-dex + binding
# standalone with the refs test and run it against android.jar.
# Every external method/field/type the carrier DEX classes
# reference must resolve in android.jar with the exact descriptor
# (fourth-round device NoSuchMethodError: Window.takeSurface
# descriptor). Usage: sh tools/check-p4-carrier-refs.sh [android.jar]
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-p4-carrier-refs.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
g++ -std=c++17 -O1 -Wall -Wextra -Wpedantic -Werror -I"$ROOT/src" \
    "$ROOT/src/backend-dex/dex_emit.cpp" \
    "$ROOT/src/backend-dex/multidex.cpp" \
    "$ROOT/src/backend-dex/carrier.cpp" \
    "$ROOT"/src/binding/*.cpp \
    "$ROOT/tools/p4_carrier_refs_test.cpp" \
    -o "$TMP/p4-carrier-refs-test"
"$TMP/p4-carrier-refs-test" "$@"
