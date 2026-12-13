#!/bin/sh
# P4 backend-dex check: compile the module on its own (no aster.cpp,
# no packaging) with the suite in tests/p4-dex/ and run it. Asserts
# both carriers （安卓窗口 / 安卓原生窗口） class/method inventory,
# deterministic dex 038 emission with independently recomputed
# checksum/signature, class_defs contents, multidex partitioning
# under a small reference limit, and model-error rejection.
# Usage: sh tools/check-p4-dex.sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-p4-dex.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I"$ROOT/src" \
    "$ROOT/src/backend-dex/dex_emit.cpp" \
    "$ROOT/src/backend-dex/multidex.cpp" \
    "$ROOT/src/backend-dex/carrier.cpp" \
    "$ROOT/src/backend-dex/peer.cpp" "$ROOT/src/backend-dex/tj_lower.cpp" \
    "$ROOT/src/parser/t_frontend/t_lexer.cpp" \
    "$ROOT/src/parser/t_frontend/t_code_a.cpp" \
    "$ROOT/src/parser/java_frontend/java_frontend.cpp" \
    "$ROOT/src/backend-dex/java_compile.cpp" \
    "$ROOT/src/binding/zip_reader.cpp" \
    "$ROOT/src/binding/class_file.cpp" \
    "$ROOT/src/binding/archive.cpp" \
    "$ROOT/src/binding/binding_table.cpp" \
    "$ROOT/src/binding/sha256.cpp" \
    "$ROOT/tests/p4-dex/p4_dex_test.cpp" \
    -o "$TMP/p4-dex-test"
"$TMP/p4-dex-test"
