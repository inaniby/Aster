#!/bin/sh
# P7f check: 等待 synchronous-call model + @前缀代码/@后缀代码
# consumption + network paired-block inline.
#   1. 79/79 program (stdlib-t whole library): await-sync=17
#      (安卓_图像类组件 1 + 安卓_网络相关 16), prefix-suffix
#      consumed 21/21 (7 modifiers + 14 extends/implements),
#      placeholder ceiling 3 on the 79-file inventory (placeholder-clear; 17 at P7g, 170 at P7f) (the
#      two files that could not enter the program before P7f
#      bring their own leaves; on the comparable 77-file
#      inventory the placeholder count fell 148 -> 145 and
#      that ceiling is asserted here too and in check-p7a-e).
#   2. True-library network call site: user code calling
#      网络请求.GET异步请求 ... 取网络请求结果 ...
#      结束网络请求 against the real 安卓_网络相关.t lowers
#      with embedded-network-inline=1 (the 4 paired/caller
#      sites: GET open, POST open, bare httpGetResult, close).
#   3. Await demo (examples/p7-await-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口）: build + verify-t-apk,
#      bootstrap assertions (self-test does not call the
#      unconditional-throw leaf or any @异步方法; simulated
#      score 329 = sum 3 (同步计算 dummy 2 -> 3) * 100 +
#      checks 29; Activity global-ref show path), independent
#      DEX parse (format-spec offsets) asserting the four
#      prefix/suffix peers (abstract 0x400, final 0x10,
#      implements Runnable, extends Handler), a synthetic
#      p7syn network-fill leaf, class_defs sorted; dexdump
#      cross-check when present. Device result NOT claimed;
#      screen criterion TD-P7F PASS score=329 order=1234
#      result=42 worker=0 resume=1 fail=-15 net=p7f-ok.
#   4. Host true value (examples/p7-await-host): build-t --so
#      + R6 runtime + demo_main under qemu; after-start the
#      task is pending (state=0, order 12 or 123), after the
#      UI pump order=1234 result=42 state=1 (sync call ran on
#      the dedicated worker, resume returned to the caller
#      thread through the UI queue).
#   5. Old-fail: with ASTER_OLD set (pre-P7f binary, 386db28)
#      the 79-file program and the demo build must both FAIL
#      with TD-F-518.
# Env: ASTER, ASTER_OLD, P7_DEMO_OUT.
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7f.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
QEMU=/usr/bin/qemu-aarch64
QEMU_SYSROOT=/usr/aarch64-linux-gnu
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

echo "== 79/79 program: await-sync + prefix/suffix counts =="
find stdlib-t -name '*.t' | sort > "$WORK/files79.txt"
[ "$(wc -l < "$WORK/files79.txt")" -eq 79 ] \
    || fail "stdlib-t file count != 79"
grep -q "安卓_图像类组件" "$WORK/files79.txt" \
    || fail "安卓_图像类组件 not in program list"
grep -q "安卓_网络相关" "$WORK/files79.txt" \
    || fail "安卓_网络相关 not in program list"
# shellcheck disable=SC2046
"$ASTER" lower-t --program $(cat "$WORK/files79.txt") \
    > "$WORK/program79.out" 2>&1 \
    || { cat "$WORK/program79.out" >&2; fail "lower-t --program 79"; }
head -6 "$WORK/program79.out"
if grep -q "prefix-suffix-unresolved" "$WORK/program79.out"; then
    grep "prefix-suffix-unresolved" "$WORK/program79.out" >&2
    fail "unresolved prefix/suffix sites remain"
fi
python3 - "$WORK/program79.out" <<'PYEOF' || fail "79 count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(
    r"files=79 classes=388 structs=369 functions=8876 "
    r"methods=3177 external=3326 "
    r"code-placeholder-external=(\d+) unresolved-external=18 "
    # 18 = 16 before + 2 对象[] <-> 对象 array-crossing
    # wrappers (bootstrap-supplied, like the 对象 slot
    # conversion helpers of the 2026-12-13 template fix);
    # functions/external likewise +2 for the wrappers.
    r"runtime-primitive-external=18 other-external=20 "
    r"globals=1348 strings=527 code-blocks=3068 events=172 "
    r"layouts=0 bindings=4796 resolved-annotation-constants=50 "
    r"notes=107 code-degraded=(\d+)/1962 "
    r"code-degraded-external=(\d+) code-block-degraded=(\d+)/849 "
    r"code-member-injected=(\d+)/739 anon-classes=(\d+) "
    r"lambda-classes=6 code-synthetic-degraded=(\d+)/250 "
    r"embedded-inline=41 await-sync=(\d+) "
    r"embedded-network-inline=(\d+) "
    r"prefix-suffix-consumed=(\d+)/(\d+) "
    r"embedded-form-expression=39 "
    r"embedded-form-paired-block=27 "
    r"embedded-form-caller-context=4 "
    r"embedded-form-variable-reference=7", text)
assert m, "79 summary line mismatch"
(placeholder, degraded, degraded_ext, block_degraded,
 member_injected, anon_classes, synthetic, await_sync,
 network_inline, ps_consumed, ps_total) = map(int, m.groups())
assert placeholder <= 3, placeholder
assert degraded >= 1953, degraded
assert degraded_ext >= 3253, degraded_ext
assert block_degraded >= 840, block_degraded
assert member_injected >= 728, member_injected
assert anon_classes >= 121, anon_classes
assert synthetic >= 239, synthetic
assert await_sync == 17, await_sync
assert network_inline == 0, network_inline
assert (ps_consumed, ps_total) == (21, 21), (ps_consumed, ps_total)
for line, ceilings in (
    ("code-leaf-categories", {
        "unresolved-method": 0, "upstream-missing": 0, "unresolved-name": 0}),
    ("code-block-categories", {
        "t-field": 0, "unresolved-method": 0,
        "unresolved-name": 0, "upstream-missing": 0,
        "write-back-multi": 0}),
    ("code-member-categories", {
        "class-level-statement": 9, "register-overflow": 2}),
):
    cm = re.search(r"^" + line + r"(?: (.*))?$", text, re.M)
    assert cm, line + " missing"
    cats = dict((k, int(v)) for k, v in
                re.findall(r"([\w-]+)=(\d+)", cm.group(1) or ""))
    for k, v in cats.items():
        assert k in ceilings, (line, "unknown category", k, v)
        assert v <= ceilings[k], (line, k, v, ceilings[k])
print("79/79 placeholder %d await-sync %d prefix-suffix %d/%d"
      % (placeholder, await_sync, ps_consumed, ps_total))
PYEOF
pass "79/79 program counts"

echo "== 77-file placeholder ceiling (145 -> 13 P7g -> 5 placeholder-clear -> 2 TDR+cancel true impl) =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -1 "$WORK/program77.out"
grep -q "files=77 .*code-placeholder-external=2 .*await-sync=0 embedded-network-inline=0 prefix-suffix-consumed=21/21" \
    "$WORK/program77.out" || fail "77 placeholder/prefix-suffix line"
pass "77-file placeholder 2 (ceiling lowered from 13, placeholder-clear, TDR+cancel true impl)"

echo "== true-library network paired-block call site =="
cat > "$WORK/net-main.t" <<'T'
包名 示例.网络夹具

@全局类
类 入口
    @静态
    变量 文本结果 : 文本

    @静态
    方法 启动()
        网络请求.GET异步请求([[https://example.invalid/x]])
        变量 结果 : 网络请求结果 = 网络请求.取网络请求结果()
        文本结果 = 结果.到文本()
        网络请求.结束网络请求()
    结束 方法
结束 类
T
"$ASTER" lower-t --program "$WORK/net-main.t" \
    stdlib-t/工具类/安卓_网络相关.t > "$WORK/net.out" 2>&1 \
    || { cat "$WORK/net.out" >&2; fail "network fixture lower"; }
head -1 "$WORK/net.out"
grep -q "embedded-network-inline=1" "$WORK/net.out" \
    || fail "network inline count != 1"
grep -q "await-sync=16" "$WORK/net.out" \
    || fail "network file await-sync != 16"
pass "true-library network call site inlines (4 sites consumed)"

echo "== await demo dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap-$carrier.ast" \
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7await --label P7f等待演示 \
        --so-name p7await \
        examples/p7-await-demo/main.t \
        -o "$WORK/p7-await-$carrier.apk" \
        >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "await demo $carrier build"; }
    grep -q "synthetic mixed/event leaves degraded 1/1" \
        "$WORK/apk-$carrier.log" || fail "demo synthetic fill leaf not degraded"
    grep -q "(@异步方法 returns 任务<T>, no peer descriptor) not forwarded" \
        "$WORK/apk-$carrier.log" || fail "async peer skip note missing"
    grep -q "peer 处理器盒 .* extends android/os/Handler" \
        "$WORK/apk-$carrier.log" || fail "处理器盒 extends Handler missing"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p7-await-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "await demo $carrier verify"; }
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    echo "p7-await-$carrier.apk $(sha256sum "$WORK/p7-await-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-await-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-await-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "await demo dual-carrier build + verify"

echo "== bootstrap: probe purity + simulated score + global ref =="
python3 - "$WORK/bootstrap-activity.ast" \
    "$WORK/bootstrap-native.ast" <<'PYEOF' || fail "bootstrap assertions"
import re, sys
for path in sys.argv[1:]:
    text = open(path).read()
    # The unconditional-throw leaf and every @异步方法 must
    # stay out of the generated self-test (probe purity; the
    # P7e device failure was score=-15 from calling the throw
    # leaf, and an async starter would hot-run on the UI
    # thread with dummy arguments).
    assert "p7 selftest leaf 等待盒.同步抛错" not in text, path
    checks = 0
    selftest = ""
    for m in re.finditer(
            r"fn (p7_selftest_\d+)\(env: ptr\) : i32 \{(.*?)\n\}\n",
            text, re.S):
        selftest += m.group(2)
        checks += m.group(2).count("checks = checks + 1")
    for name in ("同步抛错", "流程", "失败流程", "判定"):
        assert '"%s"' % name not in selftest, (path, name)
    # Simulated score: the only summed forwarded integer is
    # 同步计算 on a fresh peer with dummy argument 2, which
    # returns 3 without spinning; checks = generated
    # increments. score = 3*100 + 29 = 329.
    assert checks == 29, (path, checks)
    assert text.count("sum = sum + got;") == 1, path
    print(path, "simulated selftest score=329 (sum=3 checks=29),"
          " throw/async probes not called")
    # Delayed verdict display goes through the Activity
    # global ref (P7e lesson).
    for needle in ("fn p4_capture_activity(env: ptr, activity: ptr)",
                   "p4_fn(env, 168)", "p4_fn(env, 1752)",
                   "p4 show: activity captured as global ref"):
        assert needle in text, (path, needle)
    assert text.count("g_p4_activity = p7_note_known_ref(activity);") == 1, path
    print(path, "global-ref capture show path ok")
print("bootstrap check ok")
PYEOF
pass "probe purity (simulated score 329) + global-ref show path"

echo "== independent DEX parse: prefix/suffix peer shape =="
cat > "$WORK/dex-check.py" <<'PYEOF'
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
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    d = z.read("classes.dex")
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7F PASS score=", b"TD-P7F FAIL score=",
                   b"order=1234 result=42 worker=0 resume=1 "
                   b"fail=-15 net=p7f-ok",
                   # await/net machinery linked: log strings,
                   # deep-gc hides internal symbol names
                   b"await pool: worker ",
                   b"task await self: ignored",
                   b"p4 show: activity captured as global ref",
                   "p7 leaf 等待盒.同步抛错".encode()):
        assert needle in data, (path, needle)
    assert "p7 selftest leaf 等待盒.同步抛错".encode() not in data, path
    classes = {}
    order = []
    class_size, class_off = u32(d, 96), u32(d, 100)
    for ci in range(class_size):
        base = class_off + ci * 32
        desc = type_at(d, u32(d, base))
        order.append(desc)
        access = u32(d, base + 4)
        super_desc = type_at(d, u32(d, base + 8))
        ifaces_off = u32(d, base + 12)
        ifaces = []
        if ifaces_off:
            for i in range(u32(d, ifaces_off)):
                ifaces.append(type_at(d, u16(d, ifaces_off + 4 + i * 2)))
        methods = {}
        data_off = u32(d, base + 24)
        if data_off:
            p = data_off
            sf, p = uleb(d, p); inf, p = uleb(d, p)
            dm, p = uleb(d, p); vm, p = uleb(d, p)
            for count in (sf, inf):
                idx = 0
                for _ in range(count):
                    diff, p = uleb(d, p); idx += diff
                    _, p = uleb(d, p)
            for count in (dm, vm):
                idx = 0
                for _ in range(count):
                    diff, p = uleb(d, p); idx += diff
                    maccess, p = uleb(d, p); code_off, p = uleb(d, p)
                    _, name, proto = method_at(d, idx)
                    methods[name + proto] = (maccess, code_off)
        classes[desc] = (access, super_desc, ifaces, methods)
    assert order == sorted(order), (path, "class_defs not sorted", order)
    def peer(tname):
        # R5 short name: P<base36 depth><24-bit FNV-1a of the
        # .t name> (was P<depth3><40-bit> before slim R5).
        h = 1469598103934665603
        for c in tname.encode():
            h = ((h ^ c) * 1099511628211) & 0xffffffffffffffff
        suffix = "%06x" % (h & 0xffffff)
        hits = [c for c in classes
                if "/p/P" in c and c.endswith(suffix + ";")]
        assert len(hits) == 1, (path, tname, hits, list(classes))
        return classes[hits[0]]
    access, super_desc, ifaces, _ = peer("抽象盒")
    assert access & 0x0400, (path, "抽象盒 not abstract", hex(access))
    access, super_desc, ifaces, _ = peer("定型盒")
    assert access & 0x0010, (path, "定型盒 not final", hex(access))
    access, super_desc, ifaces, methods = peer("可运行盒")
    assert "Ljava/lang/Runnable;" in ifaces, (path, ifaces)
    assert "run()V" in methods, (path, methods)
    access, super_desc, ifaces, _ = peer("处理器盒")
    assert super_desc == "Landroid/os/Handler;", (path, super_desc)
    synthetic = []
    for desc, (_, _, _, methods) in classes.items():
        for name_proto in methods:
            if name_proto.startswith("p7syn"):
                synthetic.append((desc, name_proto))
    assert synthetic, (path, "no synthetic p7syn network-fill leaf")
    print(path, "prefix/suffix peers ok, synthetic", synthetic)
print("dex shape check ok")
PYEOF
python3 "$WORK/dex-check.py" \
    "$WORK/p7-await-activity.apk" "$WORK/p7-await-native.apk" \
    || fail "independent DEX shape check"
pass "prefix/suffix DEX shape (independent parse)"

DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-await-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in 'Ljava/lang/Runnable;' 'Landroid/os/Handler;' \
                  'p7syn'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== host true value: await-sync suspend/resume (qemu) =="
"$ASTER" build-t --so examples/p7-await-host/main.t \
    -o "$WORK/libawait_host.so" >"$WORK/host-build.log" 2>&1 \
    || { cat "$WORK/host-build.log" >&2; fail "host fixture build"; }
"$ASTER" build-so src/runtime/td_runtime_r6.ast \
    -o "$WORK/libtd_r6.so" --soname libtd_r6.so \
    >>"$WORK/host-build.log" 2>&1 \
    || { cat "$WORK/host-build.log" >&2; fail "r6 runtime build"; }
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror \
    -fno-stack-protector -o "$WORK/demo_main" \
    tools/p5-r6/demo_main.c -L"$WORK" -ltd_r6 \
    -Wl,--export-dynamic -pthread -ldl -lc \
    2>"$WORK/host-gcc.log" \
    || { cat "$WORK/host-gcc.log" >&2; fail "demo_main build"; }
sym_for() {
    python3 - "$WORK/libawait_host.so" "$1" <<'PYEOF'
import subprocess, sys
lib, method = sys.argv[1], sys.argv[2]
suffix = "_" + method.encode().hex()
out = subprocess.check_output(["nm", "-D", lib], text=True)
hits = [l.split()[-1].split("@")[0] for l in out.splitlines()
        if l.split() and l.split()[-1].split("@")[0].endswith(suffix)]
assert len(hits) == 1, (method, hits)
print(hits[0])
PYEOF
}
START_SYM=$(sym_for 启动流程)
ORDER_SYM=$(sym_for 读取顺序码)
LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/demo_main" flow "$WORK/libawait_host.so" \
    "$START_SYM" "$ORDER_SYM" > "$WORK/host.out" 2>"$WORK/host.err" \
    || { cat "$WORK/host.out" "$WORK/host.err" >&2; fail "host fixture run"; }
cat "$WORK/host.out"
grep -Eq "demo flow after-start order=(12|123) state=0" "$WORK/host.out" \
    || fail "host after-start pending evidence missing"
grep -q "demo flow final order=1234 state=1 err=0 result=42" \
    "$WORK/host.out" || fail "host final order/result mismatch"
pass "host await-sync true value (order=1234 result=42)"

if [ -n "${ASTER_OLD:-}" ]; then
    echo "== old-fail: pre-P7f binary rejects 79 + demo (TD-F-518) =="
    # shellcheck disable=SC2046
    if "$ASTER_OLD" lower-t --program $(cat "$WORK/files79.txt") \
            > "$WORK/old79.out" 2>&1; then
        fail "79 program unexpectedly lowers on pre-P7f binary"
    fi
    grep -q "TD-F-518" "$WORK/old79.out" \
        || { cat "$WORK/old79.out" >&2; fail "old 79 error lacks TD-F-518"; }
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7await --label P7f等待演示 \
            --so-name p7await \
            examples/p7-await-demo/main.t \
            -o "$WORK/old-demo.apk" >"$WORK/old-demo.log" 2>&1; then
        fail "demo unexpectedly builds on pre-P7f binary"
    fi
    grep -q "TD-F-518" "$WORK/old-demo.log" \
        || { cat "$WORK/old-demo.log" >&2; fail "old demo error lacks TD-F-518"; }
    pass "old-fail on pre-P7f binary (TD-F-518)"
fi

echo "check-p7f: all PASS"
