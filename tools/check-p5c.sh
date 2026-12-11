#!/bin/sh
# P5c check: HAL + M2 + carrier wiring (MASTER-PLAN P5c).
#   1. Global aggregate data relocations: an address-valued struct
#      global lands in the .so as .data bytes + RELATIVE relocations
#      (independent readelf/python proof); illegal ptr-field forms
#      are still refused. With $OLD_ASTER set, the same source must
#      FAIL on the pre-P5c compiler (old-fail/new-pass evidence).
#   2. Amalgamated runtime+HAL .so: HAL tables/descriptors proven
#      from bytes (tools/p5c/check_hal_tables.py); a mutated copy
#      with one slot zeroed must FAIL naming the slot.
#   3. M2-host under qemu: td_hal_m2_run_host for all three targets
#      (TD-M2-HOST PASS lines) + wrapper/semantics edge checks.
#   4. M2 dual-carrier APKs (examples/hal-m2) + greeting APKs still
#      build, verify-t-apk PASS, hashes printed for the device
#      checklist. Device M2 (TD-M2 PASS) is NOT claimed here.
# Env: ASTER (default build/aster; built under flock if missing),
# OLD_ASTER (optional pre-P5c compiler for the regression leg).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p5c.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then
    echo "FAIL: qemu-aarch64 missing at $QEMU (extract the cached" >&2
    echo "qemu-user .deb from /var/cache/apt/archives; never use" >&2
    echo "~/workspace/cross/usr/bin/qemu-aarch64, a broken stub)" >&2
    exit 1
fi
if [ ! -x "$ASTER" ]; then
    echo "== building compiler (flock, serial) =="
    flock /tmp/aster-build.lock g++ -std=c++17 -O1 -Wall -Wextra \
        -Wpedantic -Werror -Isrc src/aster.cpp src/common/common.cpp \
        src/common/ast.cpp src/lexer/cn_lexer.cpp \
        src/parser/cn_parser.cpp src/parser/cn_formatter.cpp \
        src/sema/sema.cpp src/backend-aarch64/linker.cpp \
        src/packaging/packaging.cpp src/cli/cli.cpp src/ir/ir.cpp \
        src/ir/t_lowering.cpp src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== data-relocation probe =="
cat > "$WORK/probe.ast" <<'SRC'
struct Ops { a: ptr, b: ptr, name: ptr, self: ptr, zero: ptr }
fn impl_a() : i32 { return 11; }
fn impl_b() : i32 { return 22; }
let table: Ops = Ops { impl_a, impl_b, "hello-hal", &table, 0 };
fn main() : i32 {
    let f: fn() : i32 = load_ptr(ptr(&table));
    return f();
}
SRC
"$ASTER" build-so "$WORK/probe.ast" -o "$WORK/probe.so" \
    --soname probe.so >/dev/null || fail "data-reloc probe build-so"
python3 - "$WORK/probe.so" <<'PY' || fail "data-reloc probe bytes"
import struct, subprocess, sys
so = sys.argv[1]
syms = {}
for line in subprocess.check_output(["readelf", "-sW", so],
                                    text=True).splitlines():
    p = line.split()
    if len(p) >= 8 and p[0].endswith(":") and p[6] != "UND":
        try:
            syms[p[7].split("@")[0]] = int(p[1], 16)
        except ValueError:
            pass
rels = {}
for line in subprocess.check_output(["readelf", "-rW", so],
                                    text=True).splitlines():
    p = line.split()
    if len(p) >= 4 and p[2] == "R_AARCH64_RELATIVE":
        rels[int(p[0], 16)] = int(p[3], 16)
table = syms["table"]
assert rels[table] == syms["impl_a"], "slot a -> impl_a"
assert rels[table + 8] == syms["impl_b"], "slot b -> impl_b"
assert rels[table + 24] == table, "slot self -> &table"
assert table + 32 not in rels, "zero slot has no relocation"
print("PASS probe slots RELATIVE->impl_a/impl_b/&table, zero bare")
PY
"$ASTER" build-elf "$WORK/probe.ast" -o "$WORK/probe.elf" >/dev/null \
    || fail "data-reloc probe build-elf"
"$QEMU" "$WORK/probe.elf" && fail "probe elf exit code" || \
    [ $? -eq 11 ] || fail "probe elf exit code != 11"
pass "data-reloc probe build-so + build-elf (exit 11 via table)"
cat > "$WORK/probe_neg.ast" <<'SRC'
struct Ops { a: ptr }
fn f() : i32 { return 1; }
let table: Ops = Ops { f() };
fn main() : i32 { return 0; }
SRC
if "$ASTER" build-so "$WORK/probe_neg.ast" -o "$WORK/neg.so" \
        >/dev/null 2>&1; then
    fail "illegal ptr-field form accepted (call result)"
fi
pass "illegal ptr-field form still refused"
if [ -n "${OLD_ASTER:-}" ]; then
    if "$OLD_ASTER" build-so "$WORK/probe.ast" -o "$WORK/old.so" \
            >/dev/null 2>&1; then
        fail "pre-P5c compiler accepted the data-reloc probe"
    fi
    pass "old compiler refuses probe, new accepts (old-fail/new-pass)"
else
    echo "NOTE: OLD_ASTER unset; old-fail leg skipped"
fi

echo "== runtime+HAL .so tables =="
python3 tools/p5-r8/amalgamate.py "$REPO" "$WORK/runtime_hal.ast" \
    src/hal/td_hal_common.ast src/hal/td_hal_android_native.ast \
    src/hal/td_hal_android_activity.ast src/hal/td_hal_linux_elf.ast \
    src/hal/td_hal_m2.ast >/dev/null
"$ASTER" build-so "$WORK/runtime_hal.ast" -o "$WORK/libtd_hal.so" \
    --soname libtd_hal.so >/dev/null || fail "runtime+HAL build-so"
python3 tools/p5c/check_hal_tables.py "$WORK/libtd_hal.so" \
    || fail "HAL table byte check"
python3 tools/p5c/check_hal_tables.py --mutate "$WORK/libtd_hal.so" \
    "$WORK/libtd_hal_mut.so" >/dev/null
if python3 tools/p5c/check_hal_tables.py "$WORK/libtd_hal_mut.so" \
        > "$WORK/mut.out" 2>&1; then
    fail "mutated .so (submit slot zeroed) passed the table check"
fi
grep -q "td_hal_ops_table_android_native.submit" "$WORK/mut.out" \
    || { cat "$WORK/mut.out" >&2; fail "mutation not named"; }
pass "mutation: zeroed submit slot FAILs naming the slot"

echo "== M2-host (qemu) =="
ln -sf /usr/aarch64-linux-gnu/lib/libc.so.6 "$WORK/libc.so"
ln -sf /usr/aarch64-linux-gnu/lib/libdl.so.2 "$WORK/libdl.so"
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror \
    tools/p5c/hal_m2_harness.c -ldl -Wl,--export-dynamic -o "$WORK/hal_m2_harness"
LD_LIBRARY_PATH="$WORK" "$QEMU" -L /usr/aarch64-linux-gnu \
    "$WORK/hal_m2_harness" "$WORK/libtd_hal.so" \
    > "$WORK/m2.out" 2> "$WORK/m2.err" \
    || { cat "$WORK/m2.out" "$WORK/m2.err" >&2; fail "M2-host run"; }
cat "$WORK/m2.out"
for target in android-native-aarch64 android-activity-aarch64 \
              linux-elf-aarch64; do
    grep -q "TD-M2-HOST PASS $target" "$WORK/m2.err" \
        || { cat "$WORK/m2.err" >&2; fail "no TD-M2-HOST PASS $target"; }
done
pass "M2-host PASS x3 targets + semantics edges"

echo "== M2 + greeting dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.halm2 --label 平台自检 --so-name halm2 \
        examples/hal-m2/main.t -o "$WORK/hal-m2-$carrier.apk" \
        >/dev/null || fail "hal-m2 $carrier build"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/hal-m2-$carrier.apk" \
        > "$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2;
             fail "hal-m2 $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2;
             fail "hal-m2 $carrier verify no PASS"; }
    if grep -q "^FAIL .* hal " "$WORK/verify-$carrier.out"; then
        cat "$WORK/verify-$carrier.out" >&2
        fail "hal-m2 $carrier verify HAL FAIL line"
    fi
    hal_pass=$(grep -c "^PASS .* hal " "$WORK/verify-$carrier.out" || true)
    echo "hal-m2-$carrier verifier HAL PASS lines: $hal_pass"
    [ "$hal_pass" -ge 30 ] \
        || fail "hal-m2 $carrier verifier HAL lines too few: $hal_pass"
    echo "hal-m2-$carrier.apk $(sha256sum "$WORK/hal-m2-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/hal-m2-$carrier.apk") bytes"
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.greeting --label 问候 --so-name greeting \
        examples/t-greeting/main.t -o "$WORK/greeting-$carrier.apk" \
        >/dev/null || fail "greeting $carrier build"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/greeting-$carrier.apk" >/dev/null \
        || fail "greeting $carrier verify"
    echo "greeting-$carrier.apk $(sha256sum "$WORK/greeting-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/greeting-$carrier.apk") bytes"
done
pass "M2 + greeting dual-carrier APKs build + verify-t-apk PASS"
echo "ALL P5C CHECKS PASS (device M2 not claimed; see examples/hal-m2)"
