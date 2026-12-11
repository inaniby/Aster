#!/bin/sh
# P4 binding + D8 subset check: compile the binding module standalone
# (-Werror) with its test and run it against the 48 target archives.
# Usage: sh tools/check-p4-binding.sh [dependency-library-root]
# Default root: ~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/依赖库
set -e
cd "$(dirname "$0")/.."
ROOT="${1:-$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/依赖库}"
TMP=$(mktemp -d /tmp/check-p4-binding.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
g++ -std=c++17 -O1 -Wall -Wextra -Werror -Isrc \
    tools/p4_binding_test.cpp src/binding/*.cpp -o "$TMP/p4-binding-test"
"$TMP/p4-binding-test" "$ROOT"
