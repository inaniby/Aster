#!/bin/sh
# P7d check: class-level @code member injection + anonymous
# classes / lambda desugaring.
#   1. 77-file program: @code members injected >= 642 of 700
#      (691 binding:code-member records + 9 class-level
#      statements), remaining members classified by category
#      with per-category ceilings (sum = total - injected),
#      anonymous classes >= 80, lambda classes >= 4,
#      code-placeholder-external ceiling 574 (P7c 904; monotonic
#      downward only), single-line leaves >= 1,639/1,845 and
#      block leaves >= 649/756 (no P7b/P7c regression).
#   2. Member demo (examples/p7-member-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口） with NO --peer-class: members
#      injected 23/23, anon-classes=2, lambda-classes=1, build,
#      verify-t-apk --expect-peer for the three peers, dexdump
#      cross-check (nested $Inner/$Greeter/$Kind, anonymous $1..
#      $3, <clinit>, enum values/valueOf, constructor chain
#      invoke-direct this(10)). Device result NOT claimed;
#      screen criterion is TD-P7D PASS (see demo).
#   3. Old-fail/new-pass: --no-peer-auto demo build must FAIL;
#      mutant APKs whose <clinit> loses its static flag and
#      whose <init> gains a static flag must FAIL verify by
#      name on the constructor/clinit shape check while the new
#      demo PASSes; with ASTER_OLD set (pre-P7d binary) the demo
#      build must fail.
#   4. Bridge methods (P7d device fix): the anonymous
#      Callable<Integer> class must carry a synthetic bridge
#      call()Ljava/lang/Object; (ACC_BRIDGE|ACC_SYNTHETIC)
#      delegating to call()Ljava/lang/Integer;, or dispatch
#      through the erased interface descriptor throws
#      AbstractMethodError (device compute=0). Leaf/selftest
#      throw logs must carry exc=/msg=. With
#      OLD_P7_MEMBER_ACTIVITY_APK / OLD_P7_MEMBER_NATIVE_APK set
#      (first device packages) they must lack the bridge and
#      the exc= log (old-fail).
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff),
# OLD_P7_MEMBER_*_APK (optional first device packages).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7d.XXXXXX")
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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp \
        src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== 77-file program member injection counts =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -4 "$WORK/program77.out"
python3 - "$WORK/program77.out" <<'PYEOF' || fail "member injection count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/(\d+) code-degraded-external=(\d+) "
              r"code-block-degraded=(\d+)/(\d+) "
              r"code-member-injected=(\d+)/(\d+) "
              r"anon-classes=(\d+) lambda-classes=(\d+)", text)
assert m, "degradation counts missing"
(placeholder, degraded, total, degraded_ext,
 block_degraded, block_total, member_injected, member_total,
 anon_classes, lambda_classes) = map(int, m.groups())
assert total == 1845, total
assert degraded >= 1639, degraded
assert block_total == 756, block_total
assert block_degraded >= 649, block_degraded
assert placeholder <= 574, placeholder
assert degraded_ext >= 2616, degraded_ext
assert member_total == 700, member_total
assert member_injected >= 642, member_injected
assert anon_classes >= 80, anon_classes
assert lambda_classes >= 4, lambda_classes
cm = re.search(r"^code-member-categories (.*)$", text, re.M)
assert cm, "member categories line missing"
cats = dict((k, int(v)) for k, v in
            re.findall(r"([\w-]+)=(\d+)", cm.group(1)))
ceilings = {
    "class-level-statement": 9, "conversion": 1, "hash-ref": 13,
    "missing-return": 2, "register-overflow": 2,
    "unresolved-field": 8, "unresolved-method": 4,
    "unresolved-name": 6, "unresolved-type": 13,
}
for k, v in cats.items():
    assert k in ceilings, ("unknown member category", k, v)
    assert v <= ceilings[k], (k, v, ceilings[k])
assert sum(cats.values()) == member_total - member_injected, \
    (cats, member_injected, member_total)
print("member injected %d/%d anon %d lambda %d placeholder %d "
      "member categories %s" % (member_injected, member_total,
                                anon_classes, lambda_classes,
                                placeholder, cats))
PYEOF
pass "77-file member injection counts"

echo "== member demo dual-carrier APKs (on-demand peers) =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7member --label P7d成员演示 \
        --so-name p7member \
        examples/p7-member-demo/main.t \
        -o "$WORK/p7-member-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "member demo $carrier build"; }
    grep -q "@code members injected 23/23 anon-classes=2 lambda-classes=1" \
        "$WORK/apk-$carrier.log" || fail "demo members not 23/23 injected"
    peer1=$(sed -n 's/.*peer 成员盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer2=$(sed -n 's/.*peer 基盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer3=$(sed -n 's/.*peer 子盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    [ -n "$peer1" ] && [ -n "$peer2" ] && [ -n "$peer3" ] \
        || fail "demo peers not generated"
    echo "peers: $peer1 $peer2 $peer3"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        --expect-peer "$peer1" --expect-peer "$peer2" \
        --expect-peer "$peer3" \
        "$WORK/p7-member-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "member demo $carrier verify"; }
    grep -q "PASS peer\[$peer1\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer1 shape check missing"
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    grep -q "PASS .*return types" "$WORK/verify-$carrier.out" \
        || fail "return types check missing"
    grep -q "PASS .*register types" "$WORK/verify-$carrier.out" \
        || fail "register types check missing"
    grep -q "PASS .*field-access types" "$WORK/verify-$carrier.out" \
        || fail "field-access types check missing"
    echo "p7-member-$carrier.apk $(sha256sum "$WORK/p7-member-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-member-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-member-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "member demo dual-carrier build + verify --expect-peer"

echo "== dexdump cross-check (external tool) =="
DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-member-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in '$Inner;' '$Greeter;' '$Kind;' '$1;' '$2;' '$3;' \
                  '<clinit>' 'values:' 'valueOf:' \
                  'Ljava/util/concurrent/Callable;' \
                  'Ljava/util/function/IntSupplier;'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    # Constructor chain: 成员盒() delegates this(10) via
    # invoke-direct to its own <init>(I)V.
    grep -q "invoke-direct.*<init>:(I)V" "$WORK/dexdump.txt" \
        || fail "dexdump: constructor chain invoke-direct missing"
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== FAIL actual-values strings =="
python3 - "$WORK/p7-member-activity.apk" "$WORK/p7-member-native.apk" <<'PYEOF' \
    || fail "FAIL actual-values strings in new packages"
import sys, zipfile
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7D FAIL score=", b"TD-P7D PASS score=",
                   b" total=26 compute=58 static=7 child=42 base=10"):
        assert needle in data, (path, needle)
print("new packages carry PASS/FAIL actual-values format")
PYEOF
pass "FAIL actual-values strings present (new-pass)"

echo "== bridge method + exception log (P7d device fix) =="
# Independent DEX parse (format spec offsets, not the emitter):
# find defined classes implementing Ljava/util/concurrent/
# Callable; and report their call() descriptors + access flags,
# plus whether the .so carries the " threw exc=" log format.
cat > "$WORK/bridge-check.py" <<'PYEOF'
import struct, sys, zipfile
def u16(d, o): return struct.unpack_from("<H", d, o)[0]
def u32(d, o): return struct.unpack_from("<I", d, o)[0]
def uleb(d, o):
    r = s = 0
    while True:
        b = d[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
def string_at(d, idx):
    off = u32(d, u32(d, 60) + idx * 4)
    _, p = uleb(d, off)
    return d[p:d.index(b"\x00", p)].decode("utf-8", "replace")
def type_at(d, idx):
    return string_at(d, u32(d, u32(d, 68) + idx * 4))
def proto_at(d, idx):
    off = u32(d, 76) + idx * 12
    ret = type_at(d, u32(d, off + 4))
    params_off = u32(d, off + 8)
    params = ""
    if params_off:
        for i in range(u32(d, params_off)):
            params += type_at(d, u16(d, params_off + 4 + i * 2))
    return "(" + params + ")" + ret
def method_at(d, idx):
    off = u32(d, 92) + idx * 8
    return (type_at(d, u16(d, off)), string_at(d, u32(d, off + 4)),
            proto_at(d, u16(d, off + 2)))
def callable_impls(path):
    z = zipfile.ZipFile(path)
    d = z.read("classes.dex")
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    exc_log = b" threw exc=" in z.read(so)
    impls = []
    class_size, class_off = u32(d, 96), u32(d, 100)
    for ci in range(class_size):
        base = class_off + ci * 32
        desc = type_at(d, u32(d, base))
        ifaces_off = u32(d, base + 12)
        ifaces = []
        if ifaces_off:
            for i in range(u32(d, ifaces_off)):
                ifaces.append(type_at(d, u16(d, ifaces_off + 4 + i * 2)))
        if "Ljava/util/concurrent/Callable;" not in ifaces:
            continue
        methods = {}
        data_off = u32(d, base + 24)
        if data_off:
            p = data_off
            sf, p = uleb(d, p); inf, p = uleb(d, p)
            dm, p = uleb(d, p); vm, p = uleb(d, p)
            for _ in range(sf + inf):
                _, p = uleb(d, p); _, p = uleb(d, p)
            for count in (dm, vm):
                idx = 0
                for _ in range(count):
                    diff, p = uleb(d, p); idx += diff
                    access, p = uleb(d, p); code_off, p = uleb(d, p)
                    _, name, proto = method_at(d, idx)
                    methods[name + proto] = (access, code_off)
        impls.append((desc, methods))
    return impls, exc_log, d
mode, paths = sys.argv[1], sys.argv[2:]
for path in paths:
    impls, exc_log, dex = callable_impls(path)
    assert impls, (path, "no Callable implementation class")
    for desc, methods in impls:
        bridge = methods.get("call()Ljava/lang/Object;", (None, 0))[0]
        declared = methods.get("call()Ljava/lang/Integer;", (None, 0))[0]
        bridge_code = methods.get("call()Ljava/lang/Object;", (None, 0))[1]
        print(path, desc, "call()Object access=",
              None if bridge is None else hex(bridge),
              "call()Integer access=",
              None if declared is None else hex(declared),
              "exc_log=", exc_log)
        if mode == "new":
            assert declared is not None, (path, desc, "declared call missing")
            assert bridge is not None, (
                path, desc,
                "bridge call()Ljava/lang/Object; missing: erased "
                "interface dispatch would throw AbstractMethodError")
            assert bridge & 0x0040, (path, desc, "bridge lacks ACC_BRIDGE")
            assert bridge & 0x1000, (path, desc, "bridge lacks ACC_SYNTHETIC")
            assert exc_log, (path, "threw exc= log format missing")
            # Bridge body must invoke-virtual the declared
            # call()Ljava/lang/Integer; (invoke-virtual/range
            # 0x74, method index in the following code unit).
            assert bridge_code, (path, desc, "bridge has no code")
            insns_size = u32(dex, bridge_code + 12)
            targets = []
            for i in range(insns_size - 1):
                unit = u16(dex, bridge_code + 16 + i * 2)
                if unit & 0xff == 0x74:
                    targets.append(method_at(
                        dex, u16(dex, bridge_code + 16 + (i + 1) * 2)))
            assert any(t[1] == "call" and
                       t[2] == "()Ljava/lang/Integer;"
                       for t in targets), (path, desc, targets)
        else:
            assert bridge is None, (
                path, desc, "old package unexpectedly has the bridge")
            assert not exc_log, (path, "old package has exc= log")
print(mode, "bridge check ok")
PYEOF
python3 "$WORK/bridge-check.py" new \
    "$WORK/p7-member-activity.apk" "$WORK/p7-member-native.apk" \
    || fail "bridge method / exception log in new packages"
pass "bridge call()Object synthetic + threw exc= log (new-pass)"
for old_var in OLD_P7_MEMBER_ACTIVITY_APK OLD_P7_MEMBER_NATIVE_APK; do
    eval "old_path=\${$old_var:-}"
    if [ -n "$old_path" ]; then
        python3 "$WORK/bridge-check.py" old "$old_path" \
            || fail "$old_var does not reproduce the missing bridge"
        pass "$old_var lacks bridge + exc= log (old-fail: AbstractMethodError dispatch)"
    fi
done

echo "== bridge probe: generic parameter narrowing =="
# Comparator<String>.compare(String,String) and
# Function<String,Integer>.apply(String) override erased
# compare(Object,Object)I / apply(Object)Object; both need
# synthetic bridges with check-cast parameter conversion.
mkdir -p "$WORK/bridge-probe"
cat > "$WORK/bridge-probe/main.t" <<'TEOF'
包名 示例.桥探针
类 盒
    @code
    public int run() {
        java.util.Comparator<String> cmp =
            new java.util.Comparator<String>() {
                public int compare(String a, String b) {
                    return a.length() - b.length();
                }
            };
        java.util.function.Function<String, Integer> fn =
            new java.util.function.Function<String, Integer>() {
                public Integer apply(String s) {
                    return s.length();
                }
            };
        return cmp.compare("abcd", "a") + fn.apply("xy");
    }
    @end
    方法 跑() : 整数
        code return run();
    结束 方法
结束 类
类 主窗口
    @组件配置({内容="桥探针", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框
    事件 主窗口:创建完毕()
        变量 盒子 : 盒 = 创建 盒()
        显示问候([[TD-BRIDGE ]] + 整数到文本(盒子.跑()))
    结束 事件
结束 类
TEOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.bridgeprobe --label 桥探针 \
    --so-name bridgeprobe "$WORK/bridge-probe/main.t" \
    -o "$WORK/bridge-probe.apk" >"$WORK/bridge-probe.log" 2>&1 \
    || { cat "$WORK/bridge-probe.log" >&2; fail "bridge probe build"; }
"$ASTER" verify-t-apk "$WORK/bridge-probe.apk" \
    >"$WORK/bridge-probe-verify.out" 2>&1 \
    || { cat "$WORK/bridge-probe-verify.out" >&2; \
         fail "bridge probe verify"; }
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip-probe"
    (cd "$WORK/unzip-probe" && unzip -oq "$WORK/bridge-probe.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip-probe/classes.dex" \
        > "$WORK/dexdump-probe.txt" 2>&1 \
        || { cat "$WORK/dexdump-probe.txt" >&2; fail "probe dexdump"; }
    grep -q "type          : '(Ljava/lang/Object;Ljava/lang/Object;)I'" \
        "$WORK/dexdump-probe.txt" \
        || fail "compare bridge (Object,Object)I missing"
    grep -q "type          : '(Ljava/lang/Object;)Ljava/lang/Object;'" \
        "$WORK/dexdump-probe.txt" \
        || fail "apply bridge (Object)Object missing"
    grep -q "BRIDGE SYNTHETIC" "$WORK/dexdump-probe.txt" \
        || fail "probe bridges not BRIDGE SYNTHETIC"
fi
pass "parameter-narrowing bridges compare/apply (new-pass)"

echo "== old-fail / new-pass =="
if "$ASTER" build-t-apk --carrier activity \
        --package com.example.p7member --label P7d成员演示 \
        --so-name p7member --no-peer-auto \
        examples/p7-member-demo/main.t \
        -o "$WORK/noauto.apk" >"$WORK/noauto.log" 2>&1; then
    fail "--no-peer-auto demo unexpectedly builds"
fi
grep -q "unresolved external" "$WORK/noauto.log" \
    || { cat "$WORK/noauto.log" >&2; fail "--no-peer-auto failure shape"; }
pass "--no-peer-auto fails closed (rollback leg)"
# Constructor/clinit shape mutants: rewrite one <clinit> access
# flags uleb128 dropping ACC_STATIC (0x10008 -> 0x10000, same
# encoded length) and one <init> gaining ACC_STATIC
# (0x10001 -> 0x10009); verifier must FAIL each by name (DEX
# constructor shape rules; ART rejects both at class load).
python3 - "$WORK/p7-member-activity.apk" "$WORK" <<'PYEOF' \
    || fail "mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, work = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex0 = zin.read("classes.dex")
def u32(dex, o): return struct.unpack_from("<I", dex, o)[0]
def uleb(dex, o):
    r = s = 0
    while True:
        b = dex[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
# method_ids: class_idx u16, proto_idx u16, name_idx u32.
# string_ids: u32 offsets to uleb len + MUTF-8.
def string_at(dex, idx):
    off = u32(dex, u32(dex, 60) + idx * 4)
    _, p = uleb(dex, off)
    end = dex.index(b"\x00", p)
    return dex[p:end].decode("utf-8", "replace")
def method_name(dex, idx):
    name_idx = u32(dex, u32(dex, 92) + idx * 8 + 4)
    return string_at(dex, name_idx)
def find_access(dex, want_name, want_access):
    class_size, class_off = u32(dex, 96), u32(dex, 100)
    for ci in range(class_size):
        class_data = u32(dex, class_off + ci * 32 + 24)
        if not class_data: continue
        p = class_data
        sf, p = uleb(dex, p); inf, p = uleb(dex, p)
        dm, p = uleb(dex, p); vm, p = uleb(dex, p)
        for _ in range(sf + inf):
            _, p = uleb(dex, p); _, p = uleb(dex, p)
        for count in (dm, vm):
            idx = 0
            for _ in range(count):
                diff, p = uleb(dex, p)
                idx += diff
                access_at = p
                access, p = uleb(dex, p)
                _, p = uleb(dex, p)
                if (method_name(dex, idx) == want_name and
                        access == want_access):
                    return access_at
    return None
def write_mutant(dst, want_name, want_access, new_access):
    dex = bytearray(dex0)
    at = find_access(dex, want_name, want_access)
    assert at is not None, (want_name, hex(want_access))
    # Rewrite uleb128 in place; encoded length must not change.
    enc = []
    v = new_access
    while True:
        b = v & 0x7f; v >>= 7
        if v: enc.append(b | 0x80)
        else: enc.append(b); break
    _, end = uleb(dex, at)
    assert len(enc) == end - at, (enc, end - at)
    dex[at:end] = bytes(enc)
    dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
    struct.pack_into("<I", dex, 8,
                     zlib.adler32(bytes(dex[12:])) & 0xffffffff)
    zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
    for item in zin.infolist():
        data = bytes(dex) if item.filename == "classes.dex" \
            else zin.read(item.filename)
        zout.writestr(item, data)
    zout.close()
    print("mutant written", dst)
# <clinit> public? no: static|constructor = 0x10008 -> 0x10000.
write_mutant(work + "/mutant-clinit.apk", "<clinit>", 0x10008, 0x10000)
# <init> public|constructor = 0x10001 -> static added 0x10009.
write_mutant(work + "/mutant-init.apk", "<init>", 0x10001, 0x10009)
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant-clinit.apk" \
        >"$WORK/mutant-clinit-verify.out" 2>&1; then
    fail "clinit mutant unexpectedly passes verifier"
fi
grep -q "<clinit> is not static" "$WORK/mutant-clinit-verify.out" \
    || { cat "$WORK/mutant-clinit-verify.out" >&2; \
         fail "clinit mutant failure is not named"; }
pass "clinit-not-static mutant fails by name (old-fail)"
if "$ASTER" verify-t-apk "$WORK/mutant-init.apk" \
        >"$WORK/mutant-init-verify.out" 2>&1; then
    fail "init mutant unexpectedly passes verifier"
fi
grep -q "<init> has disallowed access flags" \
    "$WORK/mutant-init-verify.out" \
    || { cat "$WORK/mutant-init-verify.out" >&2; \
         fail "init mutant failure is not named"; }
pass "init-static mutant fails by name (old-fail)"
grep -q "PASS .*class_defs/class_data" "$WORK/verify-activity.out" \
    || fail "new demo class_defs/class_data check missing"
pass "new demo passes constructor/clinit shape (new-pass)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7member --label P7d成员演示 \
            --so-name p7member \
            examples/p7-member-demo/main.t \
            -o "$WORK/old-member.apk" >"$WORK/old-member.log" 2>&1; then
        fail "member demo unexpectedly builds on pre-P7d binary"
    fi
    pass "member demo fails on pre-P7d binary"
fi
echo "check-p7d: all PASS"
