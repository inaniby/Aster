#!/bin/sh
# P4 manifest module check: compile src/manifest/ on its own
# (-Werror, no aster.cpp / packaging / CMake involvement) with its
# test source and run it. Covers the three @附加清单 forms, both
# carriers （安卓窗口 / 安卓原生窗口） with AXML read-back, AAR text
# and binary manifests + merge, and the negative cases.
set -eu
cd "$(dirname "$0")/.."
TMP=$(mktemp -d /tmp/check-p4-manifest.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
CXX="${CXX:-g++}"
"$CXX" -std=c++17 -O1 -Wall -Wextra -Werror -I src \
  tools/p4_manifest_test.cpp \
  src/manifest/xml.cpp \
  src/manifest/axml.cpp \
  src/manifest/manifest.cpp \
  src/manifest/aar_manifest.cpp \
  -o "$TMP/p4-manifest-test"
"$TMP/p4-manifest-test"
