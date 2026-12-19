#!/bin/sh
# P7b check: single-line `code` leaf degradation (TJ AST -> DEX
# method bodies on on-demand peer/holder classes + native JNI glue).
#   1. 77-file program: degraded leaves >= 1,636 of 1,845
#      single-line leaves, code-placeholder-external ceiling 574
#      (P7a baseline 3,190; P7d member injection lowered it;
#      monotonic downward only), remaining
#      leaves classified by category with per-category ceilings
#      (sum must equal total - degraded; nothing silently dropped).
#   2. Leaf demo (examples/p7-leaf-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口） with NO --peer-class (peer
#      generation is on-demand): build, verify-t-apk --expect-peer
#      for both peers, return-types/register-types/field-access
#      checks PASS, dexdump cross-check of leaf bodies
#      (Color.red/green/blue/rgb invoke-static, String.length
#      invoke-virtual, javaValue iget/iput). Device result NOT
#      claimed; screen criterion is
#      TD-P7B PASS score=416 red=17 green=34 blue=51 len=5.
#   3. Old-fail/new-pass: --no-peer-auto demo build must FAIL
#      (leaf placeholders unresolved; rollback switch works);
#      a mutant APK whose peer release() return-void opcode is
#      flipped to return must FAIL verify by name on the
#      return-types check while the new demo PASSes; a peerless
#      APK must FAIL --expect-peer. With ASTER_OLD set
#      (pre-P7b binary), the demo build must fail there.
#   4. Self-test score simulation (device-fix regression): the
#      first device packages scored 8416, not 416, because the
#      accessor round-trip left its probe value 40 in 计数器.值
#      and the forwarded 增加(2)/取值 returned 42/42. The
#      generated bootstrap is dumped and simulated: accessor
#      restore present => score 416; a mutant bootstrap with the
#      restore stripped (the old shape) must simulate to 8416
#      and FAIL by name. FAIL lines must carry actual values:
#      the new .so contains the TD-P7B FAIL score= format and
#      the p7 selftest done sum= log; with OLD_P7_LEAF_*_APK set
#      (first device packages) those strings must be absent
#      there (old-fail) and present in the new packages.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff),
# OLD_P7_LEAF_ACTIVITY_APK / OLD_P7_LEAF_NATIVE_APK (optional
# first-device leaf demo packages).
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
# P7e: placeholder ceiling 5 (placeholder-clear; 13 at P7g, 145 at P7f) (148 at P7e, 574 at P7d; P7f member tFields fix); leaf/block totals
# grew (1845->1997, 756->819) because synthetic mixed/event/
# nested/operator code records now enter the inventory instead
# of being uncounted shapes; degraded floors rose with them.
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7b.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp src/backend-dex/java_compile.cpp \
        src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== 77-file program degradation counts =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -2 "$WORK/program77.out"
python3 - "$WORK/program77.out" <<'PYEOF' || fail "degradation count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/(\d+) code-degraded-external=(\d+)",
              text)
assert m, "degradation counts missing"
placeholder, degraded, total, degraded_ext = map(int, m.groups())
assert total == 1885, total  # P7g: extra_java real peers reclassify leaves
assert degraded >= 1875, degraded
assert placeholder <= 5, placeholder
assert degraded_ext >= 3126, degraded_ext
cm = re.search(r"^code-leaf-categories (.*)$", text, re.M)
assert cm, "categories line missing"
cats = dict((k, int(v)) for k, v in
            re.findall(r"([\w-]+)=(\d+)", cm.group(1)))
# P7e ceilings: class-level/fragment/mixed-body/hash-ref are
# gone (synthetic leaves + embedded inlining); signature /
# unresolved-name / unresolved-type ceilings are the measured
# counts of the expanded synthetic inventory (records that
# were previously uncounted), not regressions of counted ones.
ceilings = {
    "ambiguous-overload": 0, "class-level": 0, "conversion": 0,
    "fragment": 0, "hash-ref": 0, "mixed-body": 0,
    "signature": 5, "try": 0, "unresolved-field": 0,
    "unresolved-method": 0, "unresolved-name": 0,
    "upstream-missing": 1,  # placeholders3: cancel named, insert implemented
    "unresolved-type": 0, "unsupported-shape": 0,
}
for k, v in cats.items():
    assert k in ceilings, ("unknown category", k, v)
    assert v <= ceilings[k], (k, v, ceilings[k])
assert sum(cats.values()) == total - degraded, (cats, degraded, total)
print("degraded %d/%d placeholder %d categories %s"
      % (degraded, total, placeholder, cats))
PYEOF
pass "77-file degradation counts"

echo "== leaf demo dual-carrier APKs (on-demand peers) =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7leaf --label P7b叶子演示 \
        --so-name p7leaf \
        examples/p7-leaf-demo/main.t \
        -o "$WORK/p7-leaf-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "leaf demo $carrier build"; }
    grep -q "single-line code leaves degraded 7/7" \
        "$WORK/apk-$carrier.log" || fail "demo leaves not 7/7 degraded"
    grep -q "peer 颜色工具 -> com/example/p7leaf/p/P" \
        "$WORK/apk-$carrier.log" || fail "peer 颜色工具 not generated on demand"
    grep -q "peer 计数器 -> com/example/p7leaf/p/P" \
        "$WORK/apk-$carrier.log" || fail "peer 计数器 not generated on demand"
    peer1=$(sed -n 's/.*peer 颜色工具 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer2=$(sed -n 's/.*peer 计数器 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    echo "peers: $peer1 $peer2"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        --expect-peer "$peer1" --expect-peer "$peer2" \
        "$WORK/p7-leaf-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "leaf demo $carrier verify"; }
    grep -q "PASS peer\[$peer1\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer1 shape check missing"
    grep -q "PASS peer\[$peer2\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer2 shape check missing"
    grep -q "PASS .*return types" "$WORK/verify-$carrier.out" \
        || fail "return types check missing"
    grep -q "PASS .*register types" "$WORK/verify-$carrier.out" \
        || fail "register types check missing"
    grep -q "PASS .*field-access types" "$WORK/verify-$carrier.out" \
        || fail "field-access types check missing"
    echo "p7-leaf-$carrier.apk $(sha256sum "$WORK/p7-leaf-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-leaf-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-leaf-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "leaf demo dual-carrier build + verify --expect-peer"

echo "== dexdump cross-check (external tool) =="
DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-leaf-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    grep -q "invoke-static.*Landroid/graphics/Color;.red:(I)I" \
        "$WORK/dexdump.txt" || fail "dexdump: Color.red leaf body missing"
    grep -q "invoke-static.*Landroid/graphics/Color;.green:(I)I" \
        "$WORK/dexdump.txt" || fail "dexdump: Color.green leaf body missing"
    grep -q "invoke-static.*Landroid/graphics/Color;.blue:(I)I" \
        "$WORK/dexdump.txt" || fail "dexdump: Color.blue leaf body missing"
    grep -q "invoke-static.*Landroid/graphics/Color;.rgb:(III)I" \
        "$WORK/dexdump.txt" || fail "dexdump: Color.rgb leaf body missing"
    grep -q "invoke-virtual.*Ljava/lang/String;.length:()I" \
        "$WORK/dexdump.txt" || fail "dexdump: String.length leaf body missing"
    grep -q "iget.*javaValue:I" "$WORK/dexdump.txt" \
        || fail "dexdump: javaValue iget leaf body missing"
    grep -q "iput.*javaValue:I" "$WORK/dexdump.txt" \
        || fail "dexdump: javaValue iput leaf body missing"
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== self-test score simulation (accessor restore) =="
ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap.ast" "$ASTER" build-t-apk \
    --carrier activity --package com.example.p7leaf \
    --label P7b叶子演示 --so-name p7leaf \
    examples/p7-leaf-demo/main.t -o "$WORK/sim.apk" \
    >"$WORK/sim.log" 2>&1 \
    || { cat "$WORK/sim.log" >&2; fail "bootstrap dump build"; }
python3 - "$WORK/bootstrap.ast" <<'PYEOF' || fail "self-test score simulation"
import re, sys
text = open(sys.argv[1]).read()
def simulate(boot):
    parts = re.split(r"\n(?=fn )", boot)
    checks = 0
    restore = False
    for part in parts:
        m = re.match(r"fn (p7_selftest_\d+)\(", part)
        if not m:
            continue
        checks += part.count("checks = checks + 1;")
        # Accessor round-trip: set probe 40, then restore orig
        # through the same setter (two set_m calls, orig read).
        if "let orig:" in part and \
                part.count("p4_call_void(env, peer, set_m") >= 2:
            restore = True
    # 计数器.值 starts 0; accessor probe leaves 40 unless the
    # restore runs; forwarded 增加(2) then 取值 sum to 2*(v+2).
    v = 0 if restore else 40
    v += 2
    return (v + v) * 100 + checks, checks, restore
score, checks, restore = simulate(text)
assert restore, "accessor restore missing in generated self-test"
assert checks == 16, checks
assert score == 416, score
assert "p7 selftest done sum=" in text, "selftest done log lacks sum"
print("simulated score=%d checks=%d restore=%s" % (score, checks, restore))
# Mutant: strip the restore (the first-device shape) and the
# simulation must land on the device-observed 8416, named.
mutant = re.sub(r"    store_i64\(g_p7_args \+ 0, i64\(orig\)\);\n"
                r"    p4_call_void\(env, peer, set_m, g_p7_args\);\n",
                "", text)
assert mutant != text, "restore strip mutant did not apply"
mscore, mchecks, mrestore = simulate(mutant)
assert not mrestore and mscore == 8416, (mscore, mchecks, mrestore)
print("mutant (no restore) simulated score=%d != 416: "
      "self-test score simulation FAILs the old shape by name" % mscore)
PYEOF
pass "self-test score simulation (new 416, old shape 8416)"
python3 - "$WORK/p7-leaf-activity.apk" "$WORK/p7-leaf-native.apk" <<'PYEOF' \
    || fail "FAIL actual-values strings in new packages"
import sys, zipfile
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7B FAIL score=", b"p7 selftest done sum=",
                   b"p7 selftest FAILED code="):
        assert needle in data, (path, needle)
print("new packages carry FAIL actual-values format + selftest sum log")
PYEOF
pass "FAIL actual-values strings present (new-pass)"
for old_var in OLD_P7_LEAF_ACTIVITY_APK OLD_P7_LEAF_NATIVE_APK; do
    eval "old_apk=\${$old_var:-}"
    if [ -n "$old_apk" ]; then
        python3 - "$old_apk" <<'PYEOF' \
            || fail "old leaf APK ($old_var) unexpectedly carries FAIL values"
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = [n for n in z.namelist() if n.endswith(".so")][0]
data = z.read(so)
assert b"TD-P7B FAIL score=" not in data, "old FAIL format present"
assert b"p7 selftest done sum=" not in data, "old sum log present"
assert b"TD-P7B FAIL leaf values mismatch" in data, "old FAIL line missing"
print("old package lacks actual-values FAIL line (old-fail, named)")
PYEOF
        pass "old leaf APK ($old_var) fails actual-values check (old-fail)"
    fi
done

echo "== old-fail / new-pass =="
# Rollback switch: without on-demand peers the demo leaves stay
# placeholders and the build fails closed.
if "$ASTER" build-t-apk --carrier activity \
        --package com.example.p7leaf --label P7b叶子演示 \
        --so-name p7leaf --no-peer-auto \
        examples/p7-leaf-demo/main.t \
        -o "$WORK/noauto.apk" >"$WORK/noauto.log" 2>&1; then
    fail "--no-peer-auto demo unexpectedly builds"
fi
grep -q "unresolved external 'code'" "$WORK/noauto.log" \
    || { cat "$WORK/noauto.log" >&2; fail "--no-peer-auto failure shape"; }
pass "--no-peer-auto fails closed (rollback leg)"
# Return-types mutant: flip peer release() return-void (0x0e) to
# return (0x0f), fix dex header SHA-1/Adler32, rezip; verifier
# must FAIL it by name on return types.
python3 - "$WORK/p7-leaf-activity.apk" "$WORK/mutant.apk" <<'PYEOF' \
    || fail "mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, dst = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex = bytearray(zin.read("classes.dex"))
def u32(o): return struct.unpack_from("<I", dex, o)[0]
def u16(o): return struct.unpack_from("<H", dex, o)[0]
str_off, type_off = u32(60), u32(68)
proto_off = u32(76)
method_size, method_off = u32(88), u32(92)
class_size, class_off = u32(96), u32(100)
def uleb(o):
    r = s = 0
    while True:
        b = dex[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
def string(i):
    o = u32(str_off + i * 4); ln, o = uleb(o)
    return dex[o:o + ln].decode("utf-8", "replace")
def type_desc(i): return string(u32(type_off + i * 4))
def proto_desc(i):
    o = proto_off + i * 12; ret, params = u32(o + 4), u32(o + 8)
    ps = ""
    if params:
        for k in range(u32(params)):
            ps += type_desc(u16(params + 4 + k * 2))
    return "(" + ps + ")" + type_desc(ret)
methods = []
for i in range(method_size):
    o = method_off + i * 8
    methods.append((type_desc(u16(o)), string(u32(o + 4)),
                    proto_desc(u16(o + 2))))
found = None
for ci in range(class_size):
    class_data = u32(class_off + ci * 32 + 24)
    if not class_data: continue
    p = class_data
    sf, p = uleb(p); inf, p = uleb(p); dm, p = uleb(p); vm, p = uleb(p)
    for _ in range(sf + inf):
        _, p = uleb(p); _, p = uleb(p)
    for count in (dm, vm):
        idx = 0
        for _ in range(count):
            diff, p = uleb(p); idx += diff
            _, p = uleb(p); code, p = uleb(p)
            cls, name, desc = methods[idx]
            if name == "release" and desc == "()V" and "/p/" in cls:
                found = code
assert found, "peer release()V not found"
insns = u32(found + 12)
for i in range(insns):
    if dex[found + 16 + i * 2] == 0x0e:
        dex[found + 16 + i * 2] = 0x0f
        break
else:
    raise AssertionError("return-void not found in release()V")
dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
struct.pack_into("<I", dex, 8, zlib.adler32(bytes(dex[12:])) & 0xffffffff)
zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
for item in zin.infolist():
    data = bytes(dex) if item.filename == "classes.dex" \
        else zin.read(item.filename)
    zout.writestr(item, data)
zout.close()
print("mutant written")
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant.apk" \
        >"$WORK/mutant-verify.out" 2>&1; then
    fail "return-types mutant unexpectedly passes verifier"
fi
grep -q "FAIL .*return types: return opcode 0x0000000f does not match descriptor return V" \
    "$WORK/mutant-verify.out" \
    || { cat "$WORK/mutant-verify.out" >&2; \
         fail "mutant failure is not named return types"; }
pass "return-types mutant fails by name (old-fail)"
grep -q "PASS .*return types" "$WORK/verify-activity.out" \
    || fail "new demo return types check missing"
pass "new demo passes return types (new-pass)"
# Peerless APK must FAIL --expect-peer.
"$ASTER" build-t-apk --carrier activity \
    --package com.example.p7leaf --label P7b叶子演示 \
    --so-name p7leaf examples/t-greeting/main.t \
    -o "$WORK/peerless.apk" >"$WORK/peerless.log" 2>&1 \
    || { cat "$WORK/peerless.log" >&2; fail "peerless build"; }
peer1=$(sed -n 's/.*peer 颜色工具 -> \([^ ]*\).*/\1/p' \
    "$WORK/apk-activity.log" | head -1)
if "$ASTER" verify-t-apk --expect-peer "$peer1" \
        "$WORK/peerless.apk" >"$WORK/peerless-verify.out" 2>&1; then
    fail "peerless APK unexpectedly passes --expect-peer"
fi
grep -q "FAIL peer\[$peer1\] shape" "$WORK/peerless-verify.out" \
    || fail "peerless failure is not the peer shape check"
pass "peerless APK fails --expect-peer (old shape)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7leaf --label P7b叶子演示 \
            --so-name p7leaf \
            examples/p7-leaf-demo/main.t \
            -o "$WORK/old-leaf.apk" >"$WORK/old-leaf.log" 2>&1; then
        fail "leaf demo unexpectedly builds on pre-P7b binary"
    fi
    pass "leaf demo fails on pre-P7b binary"
fi
echo "check-p7b: all PASS"
