#!/bin/sh
# P7e check: @嵌入式代码 true semantics + event true dispatch.
#   1. 77-file program: placeholder ceiling 5 (placeholder-clear; 13 at P7g, 145 at P7f) (P7e 148, P7d 574; P7f member tFields fix),
#      embedded-inline=37 (paired 24 + caller 3 + variable 7 +
#      type-splice expression 3; forms expression=39
#      paired-block=24 caller-context=3 variable-reference=7),
#      synthetic mixed/event leaves >= 331/359, leaf/block
#      degraded floors with category ceilings (totals grew
#      1845->1997 / 756->819 because synthetic records now
#      enter the inventory; mixed-body/fragment/event-body/
#      class-level categories are gone).
#   2. Embedded demo (examples/p7-embedded-demo) dual-carrier
#      APKs （安卓窗口/安卓原生窗口）: build + verify-t-apk,
#      independent DEX parse (format-spec offsets) asserting
#      the P7Runnable carrier shape (implements Runnable,
#      four J fields, <init>(JJJJ)V, native run()V), native
#      event methods 通知/局部通知 on the 计数盒 peer, a
#      synthetic p7syn leaf method, class_defs sorted;
#      dexdump cross-check when present. Device result NOT
#      claimed; screen criterion TD-P7E PASS (see demo).
#   3. ELF true-value fixtures (p6-an paired/caller/variable/
#      global-base) build naked + qemu (assertions inside).
#   4. Old-fail: with ASTER_OLD set (pre-P7e binary) the demo
#      build must FAIL (embedded placeholders unresolved).
#   5. P7e device-fix regression (score=-15 + blank body):
#      bootstrap dump must show the self-test does NOT call the
#      unconditional-throw leaf 计数盒.抛错 (probe must not
#      pollute the score; simulated score = sum*100+checks from
#      the generated self-test, sum=1 from 混合加一 forwarded,
#      checks = generated increments), and the show path must
#      capture the Activity as a global ref (NewGlobalRef 168 +
#      GetJavaVM 1752 + current-thread attach) because the demo
#      verdict is shown from a main-looper posted Runnable after
#      onCreate returns (the local ref is dead by then; P7d
#      showed synchronously and worked). New .so must not carry
#      the selftest-throw log string and must carry the global-
#      ref capture log string. With ASTER_OLD_P7E set (pre-fix
#      binary) its bootstrap must show the opposite (old-fail);
#      with OLD_P7_EMBEDDED_ACTIVITY_APK / _NATIVE_APK set the
#      archived device-failed packages must likewise show the
#      old strings (old-fail) while the new packages pass.
# Env: ASTER, ASTER_OLD, ASTER_OLD_P7E, P7_DEMO_OUT,
#      OLD_P7_EMBEDDED_ACTIVITY_APK, OLD_P7_EMBEDDED_NATIVE_APK.
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7e.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
QEMU=/usr/bin/qemu-aarch64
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

echo "== 77-file program embedded/synthetic counts =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -6 "$WORK/program77.out"
python3 - "$WORK/program77.out" <<'PYEOF' || fail "embedded count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/(\d+) code-degraded-external=(\d+) "
              r"code-block-degraded=(\d+)/(\d+) "
              r"code-member-injected=(\d+)/(\d+) "
              r"anon-classes=(\d+) lambda-classes=(\d+) "
              r"code-synthetic-degraded=(\d+)/(\d+) "
              r"embedded-inline=(\d+) await-sync=0 "
              r"embedded-network-inline=0 "
              r"prefix-suffix-consumed=21/21 "
              r"embedded-form-expression=(\d+) "
              r"embedded-form-paired-block=(\d+) "
              r"embedded-form-caller-context=(\d+) "
              r"embedded-form-variable-reference=(\d+)", text)
assert m, "embedded counts missing"
(placeholder, degraded, total, degraded_ext, block_degraded,
 block_total, member_injected, member_total, anon_classes,
 lambda_classes, synthetic, synthetic_total, inline,
 form_expr, form_paired, form_caller, form_var) = \
    map(int, m.groups())
assert placeholder == 2, placeholder
assert (total, block_total) == (1885, 814), (total, block_total)
assert degraded >= 1878, degraded
assert block_degraded >= 813, block_degraded
assert degraded_ext >= 3126, degraded_ext
# member_total 700 -> 709: cancel true-impl peer members
assert member_injected >= 689 and member_total == 709
assert synthetic_total == 242, synthetic_total
assert synthetic >= 240, synthetic
assert inline == 37, inline
assert (form_expr, form_paired, form_caller, form_var) == \
    (39, 24, 3, 7), (form_expr, form_paired, form_caller, form_var)
for line, ceilings in (
    ("code-leaf-categories", {
        "signature": 5, "unresolved-method": 0, "upstream-missing": 0,
        "unresolved-name": 0}),
    ("code-block-categories", {
        "t-field": 0, "unresolved-method": 0,
        "unresolved-name": 0, "upstream-missing": 0,
        "write-back-multi": 0}),
):
    cm = re.search(r"^" + line + r"(?: (.*))?$", text, re.M)
    assert cm, line + " missing"
    cats = dict((k, int(v)) for k, v in
                re.findall(r"([\w-]+)=(\d+)", cm.group(1) or ""))
    for k, v in cats.items():
        assert k in ceilings, (line, "unknown category", k, v)
        assert v <= ceilings[k], (line, k, v, ceilings[k])
    for gone in ("mixed-body", "fragment", "event-body",
                 "class-level"):
        assert gone not in cats, (line, gone, cats)
print("placeholder %d synthetic %d/%d inline %d forms %d/%d/%d/%d"
      % (placeholder, synthetic, synthetic_total, inline,
         form_expr, form_paired, form_caller, form_var))
PYEOF
pass "77-file embedded/synthetic counts"

echo "== embedded demo dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap-$carrier.ast" \
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7embedded --label P7e嵌入演示 \
        --so-name p7embedded \
        examples/p7-embedded-demo/main.t \
        -o "$WORK/p7-embedded-$carrier.apk" \
        >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "embedded demo $carrier build"; }
    grep -q "synthetic mixed/event leaves degraded 1/1" \
        "$WORK/apk-$carrier.log" || fail "demo synthetic leaf not degraded"
    grep -q "P7e Runnable carrier com/example/p7embedded/p/R" \
        "$WORK/apk-$carrier.log" || fail "Runnable carrier missing"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p7-embedded-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "embedded demo $carrier verify"; }
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    grep -q "PASS dex private-access" "$WORK/verify-$carrier.out" \
        || fail "dex private-access check missing"
    echo "p7-embedded-$carrier.apk $(sha256sum "$WORK/p7-embedded-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-embedded-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-embedded-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "embedded demo dual-carrier build + verify"

echo "== device-fix: selftest probe purity + global-ref show path =="
python3 - "$WORK/bootstrap-activity.ast" \
    "$WORK/bootstrap-native.ast" <<'PYEOF' || fail "device-fix bootstrap assertions"
import re, sys
for path in sys.argv[1:]:
    text = open(path).read()
    # (a) Score simulation from the generated self-test: the
    # unconditional-throw probe leaf must not be called, every
    # generated checks increment executes on success, and the
    # only forwarded integer summed is 混合加一 on a fresh peer
    # (计数 0 -> 1), so score = 1*100 + checks. The device
    # failure was score=-15 (return -15 from the 抛错 leaf call,
    # checks frozen at the previous peer's 3, sum=0).
    assert "p7 selftest leaf 计数盒.抛错" not in text, path
    checks = 0
    selftest = ""
    for m in re.finditer(
            r"fn (p7_selftest_\d+)\(env: ptr\) : i32 \{(.*?)\n\}\n",
            text, re.S):
        selftest += m.group(2)
        checks += m.group(2).count("checks = checks + 1")
    # The leaf glue itself still resolves 抛错 for real calls;
    # only the self-test must not call it.
    assert '"抛错"' not in selftest, path
    assert checks == 16, (path, checks)
    assert text.count("sum = sum + got;") == 1, path
    print(path, "simulated selftest score=%d (sum=1 checks=%d),"
          " throw probe not called" % (100 + checks, checks))
    # (b) Show path: Activity captured as global ref + JavaVM,
    # current-thread attach in p4_show_text, show failures and
    # the installed verdict logged to test-log (p4_show_log).
    for needle in ("fn p4_capture_activity(env: ptr, activity: ptr)",
                   "p4_fn(env, 168)", "p4_fn(env, 1752)",
                   "p4_capture_activity(env, activity);",
                   "p4 show: activity captured as global ref",
                   'p4_show_log("p4 show: greeting TextView installed',
                   'p4_show_log("p4 show: TextView creation failed")'):
        assert needle in text, (path, needle)
    # Only the logged global-ref-failure fallback may keep the
    # local ref; the create entries must go through capture.
    assert text.count("g_p4_activity = p7_note_known_ref(activity);") == 1, path
    show = text[text.index("fn p4_show_text"):]
    show = show[:show.index("\n}\n")]
    assert "attach(g_p4_vm" in show, path
    print(path, "global-ref capture + attach show path ok")
print("device-fix bootstrap check ok")
PYEOF
pass "selftest probe purity (simulated score) + global-ref show path"

echo "== independent DEX parse: Runnable/event/synthetic shape =="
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
def field_at(d, idx):
    off = u32(d, 84) + idx * 8
    return (type_at(d, u16(d, off)), string_at(d, u32(d, off + 4)),
            type_at(d, u16(d, off + 2)))
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    d = z.read("classes.dex")
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7E PASS score=", b"TD-P7E FAIL score=",
                   # submit machinery linked: log strings,
                   # deep-gc hides internal symbol names
                   b"p7 submit: no JNIEnv",
                   # slim6: per-kind submit, no dispatcher;
                   # internal symbol names are hidden by
                   # deep-gc, assert the submit log string
                   b"p7 submit thread start",
                   b"p4 show: activity captured as global ref",
                   # slim6: leaf log prefix composed by the
                   # shared descriptor helper
                   b"p7 leaf ",
                   "计数盒.抛错".encode()):
        assert needle in data, (path, needle)
    # Device-fix: self-test must not call the throw probe.
    assert "p7 selftest leaf 计数盒.抛错".encode() not in data, path
    classes = {}
    order = []
    class_size, class_off = u32(d, 96), u32(d, 100)
    for ci in range(class_size):
        base = class_off + ci * 32
        desc = type_at(d, u32(d, base))
        order.append(desc)
        ifaces_off = u32(d, base + 12)
        ifaces = []
        if ifaces_off:
            for i in range(u32(d, ifaces_off)):
                ifaces.append(type_at(d, u16(d, ifaces_off + 4 + i * 2)))
        fields, methods = {}, {}
        data_off = u32(d, base + 24)
        if data_off:
            p = data_off
            sf, p = uleb(d, p); inf, p = uleb(d, p)
            dm, p = uleb(d, p); vm, p = uleb(d, p)
            for count in (sf, inf):
                idx = 0
                for _ in range(count):
                    diff, p = uleb(d, p); idx += diff
                    access, p = uleb(d, p)
                    _, name, ty = field_at(d, idx)
                    fields[name] = (ty, access)
            for count in (dm, vm):
                idx = 0
                for _ in range(count):
                    diff, p = uleb(d, p); idx += diff
                    access, p = uleb(d, p); code_off, p = uleb(d, p)
                    _, name, proto = method_at(d, idx)
                    methods[name + proto] = (access, code_off)
        classes[desc] = (ifaces, fields, methods)
    assert order == sorted(order), (path, "class_defs not sorted", order)
    runnable = classes.get(
        "Lcom/example/p7embedded/p/R;")
    assert runnable, (path, "P7Runnable class missing", list(classes))
    ifaces, fields, methods = runnable
    assert "Ljava/lang/Runnable;" in ifaces, (path, ifaces)
    for name in ("a", "b", "c", "d"):
        assert fields.get(name, (None,))[0] == "J", (path, name, fields)
    assert "<init>(JJJJ)V" in methods, (path, methods)
    run = methods.get("run()V")
    assert run and run[0] & 0x0100, (path, "run()V not native", run)
    event_methods = []
    synthetic = []
    for desc, (_, _, methods) in classes.items():
        for name_proto, (access, _) in methods.items():
            if name_proto.startswith("p7syn"):
                synthetic.append((desc, name_proto))
            if (name_proto in ("通知(I)I", "局部通知(I)I")
                    and access & 0x0100):
                event_methods.append((desc, name_proto))
    assert len(event_methods) == 2, (path, event_methods)
    assert synthetic, (path, "no synthetic p7syn leaf method")
    print(path, "Runnable ok, event natives", event_methods,
          "synthetic", synthetic)
print("dex shape check ok")
PYEOF
python3 "$WORK/dex-check.py" \
    "$WORK/p7-embedded-activity.apk" "$WORK/p7-embedded-native.apk" \
    || fail "independent DEX shape check"
pass "Runnable/event/synthetic DEX shape (independent parse)"

DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-embedded-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in 'p/R;' 'Ljava/lang/Runnable;' \
                  'a' 'run:()V' 'p7syn'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== ELF true-value fixtures =="
for name in paired-block caller-context variable-reference \
        global-base; do
    "$ASTER" build-t "examples/p6-an/$name.t" -o "$WORK/$name" \
        >"$WORK/$name.log" 2>&1 \
        || { cat "$WORK/$name.log" >&2; fail "fixture $name build"; }
    "$QEMU" "$WORK/$name" || fail "fixture $name qemu assertion"
    echo "PASS fixture $name naked build + qemu true value"
done
pass "ELF embedded true-value fixtures"

if [ -n "${ASTER_OLD:-}" ]; then
    echo "== old-fail: pre-P7e binary cannot build the demo =="
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7embedded --label P7e嵌入演示 \
            --so-name p7embedded \
            examples/p7-embedded-demo/main.t \
            -o "$WORK/old-demo.apk" >"$WORK/old-demo.log" 2>&1; then
        fail "demo unexpectedly builds on pre-P7e binary"
    fi
    pass "demo old-fail on pre-P7e binary"
fi

if [ -n "${ASTER_OLD_P7E:-}" ]; then
    echo "== old-fail: pre-fix binary bootstrap pollutes + local ref =="
    ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap-old-p7e.ast" \
    "$ASTER_OLD_P7E" build-t-apk --carrier activity \
        --package com.example.p7embedded --label P7e嵌入演示 \
        --so-name p7embedded \
        examples/p7-embedded-demo/main.t \
        -o "$WORK/old-p7e-demo.apk" >"$WORK/old-p7e-demo.log" 2>&1 \
        || { cat "$WORK/old-p7e-demo.log" >&2; fail "pre-fix demo build"; }
    python3 - "$WORK/bootstrap-old-p7e.ast" <<'PYEOF' || fail "pre-fix bootstrap old-fail assertions"
import sys
text = open(sys.argv[1]).read()
# Old behaviour that failed on device: self-test calls the
# intentional throw leaf (score=-15) and the Activity is kept
# as a bare local ref with no global-ref capture.
assert "p7 selftest leaf 计数盒.抛错" in text
assert "return -15;" in text
assert "p4_capture_activity" not in text
assert "g_p4_activity = p7_note_known_ref(activity);" in text
print("pre-fix bootstrap: throw probe called + local ref (old-fail)")
PYEOF
    pass "pre-fix binary old-fail (probe pollution + local ref)"
fi

if [ -n "${OLD_P7_EMBEDDED_ACTIVITY_APK:-}" ] || \
   [ -n "${OLD_P7_EMBEDDED_NATIVE_APK:-}" ]; then
    echo "== old-fail: archived device-failed packages =="
    python3 - "$OLD_P7_EMBEDDED_ACTIVITY_APK" \
        "$OLD_P7_EMBEDDED_NATIVE_APK" <<'PYEOF' || fail "archived old package assertions"
import sys, zipfile
for path in sys.argv[1:]:
    if not path:
        continue
    z = zipfile.ZipFile(path)
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    assert "p7 selftest leaf 计数盒.抛错".encode() in data, path
    assert b"p4 show: activity captured as global ref" not in data, path
    print(path, "old package: selftest throw + no global ref (old-fail)")
PYEOF
    pass "archived device-failed packages old-fail"
fi

echo "check-p7e: all PASS"
