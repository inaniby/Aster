#!/bin/sh
# v0.23.5-dev: does Aster's struct ABI actually agree with C?
#
# Every other struct test compares Aster against itself. This one compares it
# against a real C compiler, in both directions, in all three AAPCS64 size
# classes (8 bytes in one register, 12 in a register pair, 24 through a
# caller-made copy with X8 carrying a >16-byte result):
#
#   C     -> Aster : tests/c-struct-host.c calls examples/c_struct_abi.ast
#   Aster -> C     : the same file supplies the imports that example calls
#
# The halves are linked statically: the point is the calling convention, and a
# static link settles it without dragging in a dynamic loader. (The shared
# object path is exercised by tests/struct-checks.sh and the existing e2e-c-*
# suite; it uses the same PLT machinery.)
#
# The C compiler is a witness here, not a tool in the pipeline: Aster compiles
# its own half and owns every byte of it.
set -eu
. tests/host-toolchain-probe.sh
cd "$(dirname "$0")/.."
. tests/lib/tools.sh
CXX=${CXX:-c++}
OUT=${OUT:-tmp-c-struct}
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT HUP INT TERM

# ASTER_BIN: reuse an already-built compiler (the single-TU build
# below no longer links the whole compiler; CMake is canonical).
if [ -n "${ASTER_BIN:-}" ]; then
    ASTER="$ASTER_BIN"
    printf '%s\n' '[1/4] Reuse Aster compiler from ASTER_BIN'
else
    printf '%s\n' '[1/4] Build Aster compiler strictly'
    $CXX -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror src/aster.cpp -o "$OUT/aster"
    ASTER="$OUT/aster"
fi

printf '%s\n' '[2/4] Aster compiles its half: a relocatable object, no C involved'
"$ASTER" build-obj examples/c_struct_abi.ast -o "$OUT/c_struct_abi.o"

printf '%s\n' '[3/4] Link the two halves'
# v0.23.77-dev (audit): -static when the toolchain has it (cross gcc + qemu-user),
# otherwise a plain link — a native AArch64 host has no libc.a and runs the
# binary directly.
HOSTCC=${HOSTCC:-cc}
aster_hostcc_link "$OUT/c-struct-host" -std=c11 -Wall -Wextra -Wpedantic -Werror \
    tests/c-struct-host.c "$OUT/c_struct_abi.o" \
    || { echo 'FAIL: cannot link the C host against the Aster object' >&2; exit 1; }

printf '%s\n' '[4/4] Run: C calls Aster, Aster calls C'
"$PWD/tests/run-aarch64.sh" "$OUT/c-struct-host"
echo 'PASS: Aster v0.23.5-dev struct ABI matches C in both directions'
