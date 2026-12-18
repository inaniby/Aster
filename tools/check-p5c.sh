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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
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
    # Per-carrier HAL (2026-12-14): a package ships only its own
    # carrier's descriptor, so the verifier emits one
    # descriptor's worth of HAL lines (8), not three targets'
    # (30+). The standalone three-target table above still
    # covers all drivers; the package check must still name
    # this carrier's descriptor and terminator.
    [ "$hal_pass" -ge 8 ] \
        || fail "hal-m2 $carrier verifier HAL lines too few: $hal_pass"
    grep -q "hal descriptor\[1\] terminator" "$WORK/verify-$carrier.out" \
        || fail "hal-m2 $carrier HAL table is not one descriptor"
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

echo "== 创建完毕 handler wiring (byte proof, P5c round-1 regression) =="
# Round 1 on device: no TD-M2 verdict at all, because the bootstrap
# keyed the 创建完毕 entry on the 定义事件 signature table (empty
# for these examples) and fell back to layout text; the handler
# body never ran. Prove from the final .so bytes that p4_on_create
# BLs the 创建完毕 handler, and (hal-m2) that the handler reaches
# td_hal_m2_start in two hops. With $OLD_M2_APK set (a round-1
# package), the same proof must FAIL (old-fail/new-pass).
cat > "$WORK/check_wiring.py" <<'PY'
import struct, subprocess, sys, zipfile
apk, so_name, need_m2 = sys.argv[1], sys.argv[2], sys.argv[3] == "1"
data = zipfile.ZipFile(apk).read("lib/arm64-v8a/lib%s.so" % so_name)
open("/tmp/.wiring.so", "wb").write(data)
syms = {}   # name -> (addr, size)
by_addr = {}
for line in subprocess.check_output(
        ["readelf", "-sW", "/tmp/.wiring.so"], text=True).splitlines():
    p = line.split()
    if len(p) >= 8 and p[0].endswith(":") and p[6] != "UND":
        try:
            addr, size = int(p[1], 16), int(p[2])
        except ValueError:
            continue
        name = p[7].split("@")[0]
        if size > 0 and name not in syms:
            syms[name] = (addr, size)
            by_addr[addr] = name
# file offset == vaddr for the load segments this linker emits;
# verify via program headers instead of assuming.
segs = []
for line in subprocess.check_output(
        ["readelf", "-lW", "/tmp/.wiring.so"], text=True).splitlines():
    p = line.split()
    if len(p) >= 6 and p[0] == "LOAD":
        segs.append((int(p[1], 16), int(p[2], 16), int(p[4], 16)))
def bl_targets(name):
    addr, size = syms[name]
    off = None
    for foff, vaddr, fsz in segs:
        if vaddr <= addr < vaddr + fsz:
            off = foff + (addr - vaddr)
    assert off is not None, name + " not in a LOAD segment"
    out = []
    for i in range(0, size - 3, 4):
        w = struct.unpack_from("<I", data, off + i)[0]
        if w & 0xFC000000 == 0x94000000:  # BL imm26
            imm = w & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            out.append(addr + i + imm * 4)
    return out
assert "p4_on_create" in syms, "no p4_on_create"
# 创建完毕 utf8 hex, as minted by cnMangleSymbolPart.
suffix = "_event_" + "创建完毕".encode().hex()
handlers = [by_addr[t] for t in bl_targets("p4_on_create")
            if t in by_addr and by_addr[t].endswith(suffix)]
assert handlers, "p4_on_create does not call a 创建完毕 handler"
handler = handlers[0]
print("p4_on_create -> " + handler)
if need_m2:
    assert "td_hal_m2_start" in syms, "no td_hal_m2_start"
    start = syms["td_hal_m2_start"][0]
    hops = [by_addr[t] for t in bl_targets(handler) if t in by_addr]
    reached = [h for h in hops if start in bl_targets(h)]
    assert reached, "handler does not reach td_hal_m2_start: " + str(hops)
    print(handler + " -> " + reached[0] + " -> td_hal_m2_start")
PY
# Export restriction (deep-gc) hides p4_on_create from the
# shipped dynsym, so the byte proof runs on inspection builds
# (--export-all --no-strip, same code, symbols visible).
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" --export-all --no-strip \
        --package com.example.halm2 --label 平台自检 --so-name halm2 \
        examples/hal-m2/main.t -o "$WORK/hal-m2-$carrier-inspect.apk" \
        >/dev/null || fail "hal-m2 $carrier inspect build"
    "$ASTER" build-t-apk --carrier "$carrier" --export-all --no-strip \
        --package com.example.greeting --label 问候 --so-name greeting \
        examples/t-greeting/main.t -o "$WORK/greeting-$carrier-inspect.apk" \
        >/dev/null || fail "greeting $carrier inspect build"
    python3 "$WORK/check_wiring.py" "$WORK/hal-m2-$carrier-inspect.apk" halm2 1 \
        || fail "hal-m2 $carrier 创建完毕 wiring"
    python3 "$WORK/check_wiring.py" "$WORK/greeting-$carrier-inspect.apk" greeting 0 \
        || fail "greeting $carrier 创建完毕 wiring"
done
pass "创建完毕 handler wired in all four APKs (BL byte proof)"
if [ -n "${OLD_M2_APK:-}" ]; then
    if python3 "$WORK/check_wiring.py" "$OLD_M2_APK" halm2 1 \
            >/dev/null 2>&1; then
        fail "round-1 package passed the wiring proof"
    fi
    pass "round-1 package FAILs wiring proof (old-fail/new-pass)"
else
    echo "NOTE: OLD_M2_APK unset; old-fail wiring leg skipped"
fi
echo "== SurfaceView surface path (byte proof, P5c rounds 2-3) =="
# Round 2 on device: 安卓窗口 PASS, 安卓原生窗口 FAIL step 7
# code=6 (E_NO_WINDOW). Round 3 same FAIL + text invisible.
# Root cause (AOSP NativeActivity.java): NativeActivity puts a
# plain NativeContentView in the tree, no SurfaceView at all; it
# takes the window surface via getWindow().takeSurface(this),
# which the carrier DEX nulls so the View tree self-draws. The
# round-2 search therefore found nothing, and its WRAP_CONTENT
# TextView strip sat under the caption bar. Fix: native bootstrap
# creates its own SurfaceView (MATCH_PARENT, holder setFormat
# RGBA_8888, setVisibility) via addContentView, TextView
# MATCH_PARENT + bringToFront over it, show verdicts via td_log
# into test-log; HAL driver logs each acquisition failure step
# (hal acquire fail <code> <step>) + a one-time hal view tree
# dump. Prove from the final .so bytes: native .so carries all
# of it, activity .so carries no addContentView/bringToFront
# (carrier separation; HAL strings are in both, amalgamated).
# With $OLD3_M2_NATIVE_APK set (a round-3 package), the same
# proof must FAIL (old-fail/new-pass); $OLD2_M2_NATIVE_APK
# (round-2 package) likewise.
cat > "$WORK/check_surface.py" <<'PYEOF'
import sys, zipfile
apk, so_name = sys.argv[1], sys.argv[2]
data = zipfile.ZipFile(apk).read("lib/arm64-v8a/lib%s.so" % so_name)
for needle in (b"addContentView", b"ANativeWindow_fromSurface",
               b"ANativeWindow_release", b"android/view/SurfaceView",
               b"findViewById", b"getDecorView",
               b"bringToFront", b"setVisibility", b"setFormat",
               b"getHolder", b"hal acquire fail", b"hal view tree",
               b"sv-not-found", b"isValid-0",
               b"SurfaceView installed",
               b"MATCH_PARENT bringToFront"):
    assert needle in data, "missing %s in %s" % (needle, apk)
    print("found %s" % needle.decode())
PYEOF
python3 "$WORK/check_surface.py" "$WORK/hal-m2-native.apk" halm2 \
    || fail "hal-m2 native SurfaceView surface path"
python3 "$WORK/check_surface.py" "$WORK/greeting-native.apk" greeting \
    || fail "greeting native SurfaceView surface path"
if python3 - "$WORK/hal-m2-activity.apk" <<'PYEOF'
import sys, zipfile
data = zipfile.ZipFile(sys.argv[1]).read("lib/arm64-v8a/libhalm2.so")
sys.exit(0 if (b"addContentView" in data
               or b"bringToFront" in data) else 1)
PYEOF
then
    fail "activity .so carries addContentView/bringToFront (carrier leak)"
fi
pass "native .so: own SurfaceView + bringToFront + acquire-fail logs; activity .so: no addContentView/bringToFront"
for old_var in OLD3_M2_NATIVE_APK OLD2_M2_NATIVE_APK; do
    eval old_apk=\${$old_var:-}
    if [ -n "$old_apk" ]; then
        if python3 "$WORK/check_surface.py" "$old_apk" halm2 \
                >/dev/null 2>&1; then
            fail "$old_var package passed the surface proof"
        fi
        pass "$old_var package FAILs surface proof (old-fail/new-pass)"
    else
        echo "NOTE: $old_var unset; old-fail surface leg skipped"
    fi
done
echo "ALL P5C CHECKS PASS (device M2 not claimed; see examples/hal-m2)"
