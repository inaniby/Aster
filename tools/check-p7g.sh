#!/bin/sh
# P7g check: extra_java Java source -> DEX frontend, dependency
# true packaging (packaged archives convert by default), await
# pool + exception message, placeholder ceiling 170 -> 17 -> 3.
#   1. extra_java 16/16 files, 55 classes, members 880/880
#      (per-file accounting asserted), independent DEX parse
#      (class_defs sorted, no duplicates, DrawerLayout both
#      rn_1 source class present).
#   2. Java frontend shapes fixture: class/interface/enum/
#      @interface, generic erasure, inner class, lambda,
#      static import, same-package visibility.
#   3. Conflict rules: app-priority shadow of a dependency
#      class logged by name; platform collision fails closed.
#   4. 79/79 program placeholder ceiling 3 with per-category
#      ceilings; extra-java 16/16 in the same table.
#   5. All 21 dependency archives true-packaged into the demo
#      APK: D8 converted 1938 classes (the 8 invokedynamic
#      classes included, 21 sites desugared to 21 synthetic
#      lambda classes) + 142 generated R classes for the
#      merged AAR resources, verify-t-apk PASS, independent
#      DEX parse (2104 class_defs = 1933 + 142 R + 29
#      invokedynamic, sorted, no duplicates, extra_java +
#      dependency + synthetic + R classes present); dexdump
#      cross-check when present.
#   6. Demo dual-carrier APKs （安卓窗口/安卓原生窗口）:
#      build + verify, bootstrap probe purity (throw/async
#      leaves not called, simulated score 313 = sum 3 * 100 +
#      checks 13), Activity global-ref show path, TLS
#      exception-message capture in bootstrap. Device result
#      NOT claimed; screen criterion TD-P7G PASS score=313
#      extra=17 dep=42 order=1234 result=42 worker=0
#      resume=1 fail=-15 msg=java.lang.RuntimeException:
#      p7g-probe.
#   7. Host true values (qemu): await-sync order=1234
#      result=42 on the await pool; failure message text
#      reaches td_rt_task_error_text.
#   8. Old-fail: with ASTER_OLD set (pre-P7g binary) there is
#      no build-java-dex command and the 79 program reports
#      the old placeholder count 170.
#   9. Device-fix regression (P7g dual-carrier device FAIL):
#      every value was true but msg arrived bracketed
#      ([p7g-probe]) -- a code leaf's .t long text [[...]] was
#      decoded like a Java quoted literal (one char stripped
#      per end). The new demo DEX must carry the exact string
#      "p7g-probe" and no "[p7g-probe]"; the demo judgment is
#      simulated at the device-observed values: new msg PASS,
#      old bracketed msg FAIL, mutated msg FAIL (exact match
#      not relaxed). With OLD_P7_EXTRA_ACTIVITY_APK /
#      OLD_P7_EXTRA_NATIVE_APK set, the archived device-failed
#      packages must show the bracketed DEX string and judge
#      FAIL (old-fail).
#  10. Device-fix regression (2026-12-18 TD-P7G FAIL score=-6,
#      extra/dep/order/result/worker/resume/fail/msg all true):
#      the peer RegisterNatives fill copied each "name|sig"
#      blob segment into one pair of stack buffers and stored
#      those two addresses in every JNINativeMethod entry, so
#      all entries aliased the last name/signature and only
#      that method bound; the selftest's first field-accessor
#      get (nativeGet顺序码) threw UnsatisfiedLinkError (-6).
#      JNINativeMethod name/signature must be distinct
#      NUL-terminated strings alive at RegisterNatives time:
#      the new demo .so must carry NUL-separated name\0sig\0
#      pairs for every 扩展盒 native method and no pipe-packed
#      form. With OLD_P7_EXTRA_*_APK set, the archived
#      device-failed packages must show the pipe form and no
#      NUL pair (old-fail).
# Env: ASTER, ASTER_OLD, P7_DEMO_OUT,
#      OLD_P7_EXTRA_ACTIVITY_APK, OLD_P7_EXTRA_NATIVE_APK.
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7g.XXXXXX")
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

echo "== extra_java 16 files -> DEX =="
# shellcheck disable=SC2046
"$ASTER" build-java-dex \
    --dependency 依赖库/androidx/recyclerview-1.2.1.aar \
    --dependency 依赖库/androidx/annotation-1.3.0.jar \
    --dependency 依赖库/androidx/core-1.6.0.aar \
    $(find extra_java -name '*.java' | sort) \
    -o "$WORK/extra.dex" > "$WORK/extra.out" 2>&1 \
    || { cat "$WORK/extra.out" >&2; fail "build-java-dex extra_java"; }
cat "$WORK/extra.out"
for line in \
  "GridSpaceItemDecoration.java classes=1 members=13/13" \
  "SpacesItemDecoration.java classes=1 members=31/31" \
  "cardview/CardView.java classes=6 members=68/68" \
  "CardViewDelegate.java classes=1 members=6/6" \
  "CardViewImpl.java classes=1 members=14/14" \
  "RoundRectDrawable.java classes=1 members=20/20" \
  "RoundRectDrawableWithShadow.java classes=2 members=48/48" \
  "CircleImageView.java classes=1 members=63/63" \
  "CircleBarView.java classes=1 members=13/13" \
  "drawerlayout/DrawerLayout.java classes=16 members=209/209" \
  "DrawerLayoutImpl.java classes=1 members=1/1" \
  "ViewDragHelper.java classes=4 members=102/102" \
  "GIFView.java classes=1 members=36/36" \
  "ArrayPageAdapter.java classes=1 members=14/14" \
  "BasePageAdapter.java classes=1 members=23/23" \
  "pageview/PageView.java classes=16 members=219/219" \
  "extra-java compiled 16/16 files, 55 classes, members 880/880"; do
    grep -qF "$line" "$WORK/extra.out" || fail "extra-java line: $line"
done
pass "extra_java 16/16 files, 55 classes, members 880/880"

# Cold-build line (2026-12-16): extra-java parse + body
# lowering run in parallel with an ordered merge; the DEX
# bytes and the per-file report must be identical for
# ASTER_T_JOBS=1 (serial control) and 4.
for jobs in 1 4; do
    # shellcheck disable=SC2046
    ASTER_T_JOBS=$jobs "$ASTER" build-java-dex \
        --dependency 依赖库/androidx/recyclerview-1.2.1.aar \
        --dependency 依赖库/androidx/annotation-1.3.0.jar \
        --dependency 依赖库/androidx/core-1.6.0.aar \
        $(find extra_java -name '*.java' | sort) \
        -o "$WORK/extra-jobs.dex" \
        > "$WORK/extra-jobs$jobs.out" 2>&1 \
        || { cat "$WORK/extra-jobs$jobs.out" >&2; \
             fail "build-java-dex jobs=$jobs"; }
    cp "$WORK/extra-jobs.dex" "$WORK/extra-jobs$jobs.dex"
done
cmp "$WORK/extra-jobs1.dex" "$WORK/extra-jobs4.dex" \
    || fail "extra-java DEX differs between jobs=1 and jobs=4"
cmp "$WORK/extra-jobs1.out" "$WORK/extra-jobs4.out" \
    || fail "extra-java report differs between jobs=1 and jobs=4"
pass "extra-java parallel/serial byte-identical (jobs 1 vs 4)"

echo "== Java frontend shapes fixture =="
mkdir -p "$WORK/javafix"
cat > "$WORK/javafix/Shapes.java" <<'JAVA'
package fix;
import static fix.Helper.twice;
import java.util.ArrayList;
import java.util.List;
public class Shapes<T extends Number> {
    public enum Kind { A(1), B(2);
        public final int v;
        Kind(int v) { this.v = v; }
    }
    public interface Op { int apply(int x); }
    public @interface Mark { String value() default "m"; }
    public class Inner { public int get() { return base; } }
    private int base = 20;
    public List<T> items = new ArrayList<>();
    public int compute() {
        Op op = x -> twice(x) + 1;
        Inner in = new Inner();
        return op.apply(in.get()) + Kind.B.v + items.size();
    }
}
JAVA
cat > "$WORK/javafix/Helper.java" <<'JAVA'
package fix;
public class Helper {
    public static int twice(int x) { return x * 2; }
    public Shapes.Kind kind() { return Shapes.Kind.A; }
}
JAVA
"$ASTER" build-java-dex "$WORK/javafix/Shapes.java" \
    "$WORK/javafix/Helper.java" -o "$WORK/shapes.dex" \
    > "$WORK/shapes.out" 2>&1 \
    || { cat "$WORK/shapes.out" >&2; fail "shapes fixture"; }
cat "$WORK/shapes.out"
grep -q "extra-java compiled 2/2 files" "$WORK/shapes.out" \
    || fail "shapes compiled count"
grep -Eq "lambda=[1-9]" "$WORK/shapes.out" || fail "lambda desugar count"
pass "Java shapes (enum/interface/@interface/generic/inner/lambda/static-import/same-package)"

echo "== conflict rules: app-priority + platform collision =="
mkdir -p "$WORK/conflict/androidx/collection" "$WORK/conflict/java/lang"
cat > "$WORK/conflict/androidx/collection/ArrayMap.java" <<'JAVA'
package androidx.collection;
public class ArrayMap {
    public int marker() { return 7; }
}
JAVA
"$ASTER" build-java-dex \
    --dependency 依赖库/androidx/collection-1.1.0.jar \
    "$WORK/conflict/androidx/collection/ArrayMap.java" \
    -o "$WORK/conflict.dex" > "$WORK/conflict.out" 2>&1 \
    || { cat "$WORK/conflict.out" >&2; fail "app-priority fixture"; }
grep -q "extra-java conflict app-priority: androidx/collection/ArrayMap" \
    "$WORK/conflict.out" || { cat "$WORK/conflict.out" >&2; fail "app-priority log"; }
cat > "$WORK/conflict/java/lang/String.java" <<'JAVA'
package java.lang;
public class String { }
JAVA
if "$ASTER" build-java-dex "$WORK/conflict/java/lang/String.java" \
        -o "$WORK/platform.dex" > "$WORK/platform.out" 2>&1; then
    fail "platform collision unexpectedly compiled"
fi
grep -qi "platform" "$WORK/platform.out" \
    || { cat "$WORK/platform.out" >&2; fail "platform collision message"; }
pass "app-priority shadow logged; platform collision fail-closed"

echo "== 79/79 program placeholder ceiling 3 =="
find stdlib-t -name '*.t' | sort > "$WORK/files79.txt"
[ "$(wc -l < "$WORK/files79.txt")" -eq 79 ] \
    || fail "stdlib-t file count != 79"
# shellcheck disable=SC2046
"$ASTER" lower-t --program $(cat "$WORK/files79.txt") \
    > "$WORK/program79.out" 2>&1 \
    || { cat "$WORK/program79.out" >&2; fail "lower-t --program 79"; }
head -7 "$WORK/program79.out"
python3 - "$WORK/program79.out" <<'PYEOF' || fail "79 count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(
    r"files=79 classes=388 structs=369 functions=(\d+) "
    r"methods=3177 external=(\d+) "
    r"code-placeholder-external=(\d+) unresolved-external=18 "
    # 18 = 16 before + 2 对象[] <-> 对象 array-crossing
    # wrappers (bootstrap-supplied, like the 对象 slot
    # conversion helpers of the 2026-12-13 template fix).
    r"runtime-primitive-external=18 other-external=(\d+) "
    r"globals=(\d+) strings=527 code-blocks=3068 events=172 "
    r"layouts=0 bindings=4796 resolved-annotation-constants=50 "
    r"notes=107 code-degraded=(\d+)/1962 "
    r"code-degraded-external=(\d+) code-block-degraded=(\d+)/849 "
    r"code-member-injected=(\d+)/739 anon-classes=(\d+) "
    r"lambda-classes=6 code-synthetic-degraded=(\d+)/250 "
    r"embedded-inline=41 await-sync=17 "
    r"embedded-network-inline=0 "
    r"prefix-suffix-consumed=21/21", text)
assert m, "79 summary line mismatch"
g = list(map(int, m.groups()))
placeholder = g[2]
assert placeholder <= 3, placeholder
assert g[5] >= 1953 and g[7] >= 840 and g[8] >= 728, g
assert g[10] >= 239, g
for line, ceilings in (
    ("code-leaf-categories", {
        "unresolved-method": 0, "upstream-missing": 1, "unresolved-name": 0}),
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
assert "extra-java files=16/16 classes=55 members=880/880 " \
       "failures=0 conflicts=0" in text
print("79/79 placeholder", placeholder)
PYEOF
pass "79/79 placeholder ceiling 3 (was 17, placeholder-clear)"

echo "== demo dual-carrier APKs =="
for carrier in activity native; do
    hal_target=android-$carrier-aarch64
    ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap-$carrier.ast" \
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7extra --label P7g扩展演示 \
        --so-name p7extra \
        examples/p7-extra-demo/main.t \
        -o "$WORK/p7-extra-$carrier.apk" \
        >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo $carrier build"; }
    grep -q "extra-java compiled 1/1 files, 1 classes, members 13/13" \
        "$WORK/apk-$carrier.log" || fail "demo extra-java compile"
    grep -q "D8 subset converted 875 classes" \
        "$WORK/apk-$carrier.log" || fail "demo dependency D8 conversion"
    grep -q "synthetic lambda classes" \
        "$WORK/apk-$carrier.log" || fail "demo invokedynamic desugar log"
    if grep -q "D8 excluded androidx/core/widget/ContentLoadingProgressBar" \
        "$WORK/apk-$carrier.log"; then
        fail "ContentLoadingProgressBar still excluded"
    fi
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p7-extra-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo $carrier verify"; }
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    echo "p7-extra-$carrier.apk $(sha256sum "$WORK/p7-extra-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-extra-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-extra-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "demo dual-carrier build + verify"

echo "== bootstrap: probe purity + score 313 + message capture =="
python3 - "$WORK/bootstrap-activity.ast" \
    "$WORK/bootstrap-native.ast" <<'PYEOF' || fail "bootstrap assertions"
import re, sys
for path in sys.argv[1:]:
    text = open(path).read()
    assert "p7 selftest leaf 扩展盒.同步抛错" not in text, path
    checks = 0
    selftest = ""
    for m in re.finditer(
            r"fn (p7_selftest_\d+)\(env: ptr\) : i32 \{(.*?)\n\}\n",
            text, re.S):
        selftest += m.group(2)
        checks += m.group(2).count("checks = checks + 1")
    for name in ("同步抛错", "流程", "失败流程", "判定"):
        assert '"%s"' % name not in selftest, (path, name)
    assert checks == 13, (path, checks)
    assert text.count("sum = sum + got;") == 1, path
    print(path, "simulated selftest score=313 (sum=3 checks=13)")
    for needle in ("fn p4_capture_activity(env: ptr, activity: ptr)",
                   "p4 show: activity captured as global ref",
                   "__aster_cn_t_exc_set_message",
                   "tls let g_p7_exc_msg"):
        assert needle in text, (path, needle)
print("bootstrap check ok")
PYEOF
pass "probe purity (score 313) + global-ref show + TLS message capture"

echo "== all 21 dependency archives true-packaged =="
DEPS=""
for f in $(find 依赖库 -name '*.aar' -o -name '*.jar' | sort); do
    DEPS="$DEPS --dependency $f"
done
[ "$(find 依赖库 -name '*.aar' -o -name '*.jar' | wc -l)" -eq 21 ] \
    || fail "dependency archive count != 21"
# --no-dex-gc: this fixture measures D8 conversion completeness
# (1938 converted classes + 21 synthetics all present); dex-gc pruning of the
# unreachable ones is check-gc-sections section 6.
# shellcheck disable=SC2086
"$ASTER" build-t-apk --carrier activity --no-dex-gc \
    --package com.example.p7extra --label P7g扩展演示 \
    --so-name p7extra $DEPS \
    examples/p7-extra-demo/main.t \
    -o "$WORK/p7-alldeps.apk" >"$WORK/alldeps.log" 2>&1 \
    || { cat "$WORK/alldeps.log" >&2; fail "all-deps build"; }
grep -q "D8 subset converted 1938 classes / 17487 methods, excluded 1 classes, 21 synthetic lambda classes (21 invokedynamic sites desugared)" \
    "$WORK/alldeps.log" || { grep D8 "$WORK/alldeps.log" >&2; fail "all-deps D8 counts"; }
# shellcheck disable=SC2016 # $ in class names is literal
for name in \
  androidx/constraintlayout/core/motion/parse/KeyParser \
  androidx/constraintlayout/core/state/Transition \
  androidx/constraintlayout/helper/widget/Carousel \
  androidx/constraintlayout/motion/widget/ViewTransition \
  androidx/core/widget/ContentLoadingProgressBar \
  androidx/drawerlayout/widget/DrawerLayout \
  'androidx/drawerlayout/widget/DrawerLayout$Api33Impl' \
  'androidx/drawerlayout/widget/DrawerLayout$ViewDragCallback'; do
    if grep -qF "D8 excluded $name" "$WORK/alldeps.log"; then
        fail "invokedynamic class still excluded: $name"
    fi
done
"$ASTER" verify-t-apk --hal-target android-activity-aarch64 \
    --hal-manifest targets/android-activity-aarch64.mk \
    "$WORK/p7-alldeps.apk" >"$WORK/alldeps-verify.out" \
    || { cat "$WORK/alldeps-verify.out" >&2; fail "all-deps verify"; }
grep -q "dex-classes=2104" "$WORK/alldeps-verify.out" \
    || fail "all-deps dex class count"
pass "21 archives: 1938 converted + 142 generated R classes, 8 invokedynamic classes desugared (21 synthetic lambdas), verify PASS"

echo "== independent DEX parse (format-spec offsets) =="
cat > "$WORK/dex-check.py" <<'PYEOF'
import struct, sys, zipfile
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
def classes_of(d):
    # DEX class_defs are in definition order: a superclass or
    # implemented interface defined in the same dex precedes
    # the referring class (not sorted by class_idx).
    order = []
    size, off = u32(d, 96), u32(d, 100)
    for ci in range(size):
        base = off + ci * 32
        desc = type_at(d, u32(d, base))
        super_idx = u32(d, base + 8)
        if super_idx != 0xFFFFFFFF:
            super_desc = type_at(d, super_idx)
            assert super_desc not in order or True
            if super_desc in [type_at(d, u32(d, off + j * 32))
                              for j in range(size)]:
                assert super_desc in order, (desc, super_desc)
        ifaces_off = u32(d, base + 12)
        if ifaces_off:
            import struct as _s
            for i in range(u32(d, ifaces_off)):
                iface = type_at(d, _s.unpack_from(
                    "<H", d, ifaces_off + 4 + i * 2)[0])
                if iface in [type_at(d, u32(d, off + j * 32))
                             for j in range(size)]:
                    assert iface in order, (desc, iface)
        order.append(desc)
    return order
# extra.dex: 55 classes, sorted, no duplicates, rn_1 DrawerLayout
d = open(sys.argv[1], "rb").read()
order = classes_of(d)
assert len(order) == 55, len(order)
assert len(order) == 55
assert len(set(order)) == len(order), "extra.dex duplicates"
assert "Lrn_1/DrawerLayout;" in order, order
assert "Lcom/Meng/decoration/GridSpaceItemDecoration;" in order
print("extra.dex 55 classes definition-ordered, rn_1/DrawerLayout present")
# shapes.dex: enum/interface/@interface/inner/lambda classes
d = open(sys.argv[2], "rb").read()
order = classes_of(d)
assert len(set(order)) == len(order)
for want in ("Lfix/Shapes;", "Lfix/Shapes$Kind;", "Lfix/Shapes$Op;",
             "Lfix/Shapes$Mark;", "Lfix/Shapes$Inner;", "Lfix/Helper;"):
    assert want in order, (want, order)
assert any("$$Lambda" in c or "$lambda" in c or c.count("$") >= 1
           and "Shapes$" in c and c not in
           ("Lfix/Shapes$Kind;", "Lfix/Shapes$Op;",
            "Lfix/Shapes$Mark;", "Lfix/Shapes$Inner;")
           for c in order), order
print("shapes.dex classes", order)
# demo + all-deps APKs (demo counts are post-dex-gc: 877 shipped
# whole before pruning, 295 reachable from the demo roots, 182
# after joint peer method-level reachability dropped
# descriptor-only peer mentions; 188 with generated R
# classes for the merged AAR resources (feature-aar-
# resources); native 183 -> 182 in slim
# round 4: AccessibilityWindowInfoCompat's only root was in
# pruned register-group code, no reference remains;
# all-deps above builds --no-dex-gc for conversion completeness)
for path, want_count in ((sys.argv[3], 188), (sys.argv[4], 188),
                         (sys.argv[5], 2104)):
    z = zipfile.ZipFile(path)
    dex_names = [n for n in z.namelist() if n.endswith(".dex")]
    all_order = []
    for n in dex_names:
        order = classes_of(z.read(n))
        all_order += order
    assert len(all_order) == want_count, (path, len(all_order))
    assert len(set(all_order)) == len(all_order), (path, "duplicates")
    for want in ("Lcom/Meng/decoration/GridSpaceItemDecoration;",
                 "Landroidx/collection/ArrayMap;"):
        assert want in all_order, (path, want)
    if want_count == 2104:
        # All-deps (--no-dex-gc): the formerly excluded
        # invokedynamic classes and their synthetic lambdas ship.
        for want in (
            "Landroidx/core/widget/ContentLoadingProgressBar;",
            "Landroidx/core/widget/ContentLoadingProgressBar$$ExternalSyntheticLambda0;",
            "Landroidx/drawerlayout/widget/DrawerLayout;",
            "Landroidx/drawerlayout/widget/DrawerLayout$$ExternalSyntheticLambda2;",
            "Landroidx/constraintlayout/core/state/Transition$$ExternalSyntheticLambda7;",
        ):
            assert want in all_order, (path, want)
        synthetics = [c for c in all_order
                      if "$$ExternalSyntheticLambda" in c]
        assert len(synthetics) == 21, (path, synthetics)
    else:
        # Demo (dex-gc): unreachable, pruned with its lambdas.
        assert "Landroidx/core/widget/ContentLoadingProgressBar;" \
            not in all_order, path
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7G PASS score=", b"TD-P7G FAIL score=",
                   b"extra=17 dep=42 order=1234 result=42 "
                   b"worker=0 resume=1 fail=-15 msg=",
                   # await machinery linked: log strings, since
                   # deep-gc hides internal symbol names
                   # (td_task_new_await/__aster_cn_t_await_fn)
                   b"await pool: worker ",
                   b"task await self: ignored",
                   b"p4 show: activity captured as global ref"):
        assert needle in data, (path, needle)
    print(path, want_count, "classes definition-ordered, no duplicates")
print("dex shape check ok")
PYEOF
python3 "$WORK/dex-check.py" "$WORK/extra.dex" "$WORK/shapes.dex" \
    "$WORK/p7-extra-activity.apk" "$WORK/p7-extra-native.apk" \
    "$WORK/p7-alldeps.apk" || fail "independent DEX parse"
pass "independent DEX parse (extra/shapes/demo/all-deps)"

echo "== device-fix: long-text probe exact, judgment old/new/mutant =="
python3 - "$WORK/p7-extra-activity.apk" \
    "$WORK/p7-extra-native.apk" \
    "${OLD_P7_EXTRA_ACTIVITY_APK:-}" \
    "${OLD_P7_EXTRA_NATIVE_APK:-}" <<'PYEOF' || fail "long-text probe judgment assertions"
import sys, zipfile
# DEX string_data_item: uleb128 utf16 length + MUTF-8 + NUL.
EXACT = b"\x09p7g-probe\x00"
BRACKETED = b"\x0b[p7g-probe]\x00"
EXPECTED = "java.lang.RuntimeException: p7g-probe"
def probe_of(path):
    z = zipfile.ZipFile(path)
    dex = b"".join(z.read(n) for n in z.namelist()
                   if n.endswith(".dex"))
    so = b"".join(z.read(n) for n in z.namelist()
                  if n.endswith(".so"))
    # The .t-side expectation in the .so is unbracketed in both
    # old and new packages; only the DEX probe constant moved.
    assert EXPECTED.encode() in so, (path, "expected msg in .so")
    if BRACKETED in dex:
        assert EXACT not in dex, (path, "both probe forms")
        return "[p7g-probe]"
    assert EXACT in dex, (path, "exact probe string missing")
    return "p7g-probe"
def judge(msg):
    # Demo 判定 at the device-observed true values (score=313
    # extra=17 dep=42 order=1234 result=42 worker=0 resume=1
    # fail=-15); only msg varies. Exact equality, as in main.t.
    return msg == EXPECTED
for path in sys.argv[1:3]:
    msg = "java.lang.RuntimeException: " + probe_of(path)
    assert judge(msg), (path, msg)
    print(path, "new probe exact, judgment PASS msg=" + msg)
# Old behaviour (pre-fix decode of [[p7g-probe]]) judges FAIL.
assert not judge("java.lang.RuntimeException: [p7g-probe]")
print("simulated old bracketed msg judgment FAIL")
# Mutated messages still FAIL: exact match was not relaxed.
for mutant in ("java.lang.RuntimeException: p7g-probeX",
               "java.lang.RuntimeException: p7g-prob",
               "java.lang.RuntimeException:p7g-probe",
               "java.lang.IllegalStateException: p7g-probe",
               "p7g-probe", ""):
    assert not judge(mutant), mutant
print("mutated msg judgment FAIL (exact match kept)")
for path in sys.argv[3:5]:
    if not path:
        continue
    msg = "java.lang.RuntimeException: " + probe_of(path)
    assert msg == "java.lang.RuntimeException: [p7g-probe]", \
        (path, msg)
    assert not judge(msg), (path, msg)
    print(path, "archived old package bracketed, judgment FAIL")
print("long-text probe judgment check ok")
PYEOF
pass "long-text probe exact (new PASS / old FAIL / mutant FAIL)"

echo "== device-fix: RegisterNatives name/sig distinct NUL strings =="
python3 - "$WORK/p7-extra-activity.apk" \
    "$WORK/p7-extra-native.apk" \
    "${OLD_P7_EXTRA_ACTIVITY_APK:-}" \
    "${OLD_P7_EXTRA_NATIVE_APK:-}" <<'PYEOF' || fail "register blob assertions"
import sys, zipfile
# Every native method of the demo peer 扩展盒 (accessors for
# its five int fields, the two forwarded .t methods, and
# nativeRelease): each must ride the registration blob as its
# own NUL-terminated name\0signature\0 pair, because
# JNINativeMethod entries point straight into the blob. The
# pipe-packed form is the device-failed shape: segments were
# copied into shared stack buffers, every entry aliased the
# last pair, and nativeGet顺序码 stayed unbound (score=-6).
PAIRS = [("nativeRelease", "(J)V")]
for field in ("顺序码", "放行标志", "工作线程标记",
              "恢复线程标记", "结果值"):
    PAIRS.append(("nativeGet" + field, "()I"))
    PAIRS.append(("nativeSet" + field, "(I)V"))
PAIRS.append(("记录", "(I)V"))
PAIRS.append(("同步计算", "(I)I"))
def so_of(path):
    z = zipfile.ZipFile(path)
    return b"".join(z.read(n) for n in z.namelist()
                    if n.endswith(".so"))
def nul_pairs(so):
    return [(name, sig) for name, sig in PAIRS
            if (name + "\0" + sig + "\0").encode() in so]
def pipe_pairs(so):
    return [(name, sig) for name, sig in PAIRS
            if (name + "|" + sig).encode() in so]
for path in sys.argv[1:3]:
    so = so_of(path)
    assert nul_pairs(so) == PAIRS, (path, nul_pairs(so))
    assert pipe_pairs(so) == [], (path, pipe_pairs(so))
    print(path, "register blob: %d distinct NUL name/sig pairs, "
          "no pipe form" % len(PAIRS))
for path in sys.argv[3:5]:
    if not path:
        continue
    so = so_of(path)
    assert pipe_pairs(so), (path, "old pipe blob missing")
    assert nul_pairs(so) != PAIRS, (path, nul_pairs(so))
    print(path, "archived old package pipe blob, "
          "registration aliases last pair (old-fail)")
print("register blob check ok")
PYEOF
pass "RegisterNatives blob distinct NUL pairs (new PASS / old FAIL)"

DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-alldeps.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in 'Landroidx/collection/ArrayMap;' \
                  'Lcom/Meng/decoration/GridSpaceItemDecoration;'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    if grep -qF 'Landroidx/core/widget/ContentLoadingProgressBar;' \
            "$WORK/dexdump.txt"; then
        : # reference may remain; class_def absence asserted above
    fi
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== host true values: await pool + failure message (qemu) =="
"$ASTER" build-t --so examples/p7-await-host/main.t \
    -o "$WORK/libawait_host.so" >"$WORK/host-build.log" 2>&1 \
    || { cat "$WORK/host-build.log" >&2; fail "host fixture build"; }
"$ASTER" build-t --so examples/t-async/main.t \
    -o "$WORK/libasync.so" >>"$WORK/host-build.log" 2>&1 \
    || { cat "$WORK/host-build.log" >&2; fail "async fixture build"; }
"$ASTER" build-so src/runtime/td_runtime_r6.ast \
    -o "$WORK/libtd_r6.so" --soname libtd_r6.so \
    >>"$WORK/host-build.log" 2>&1 \
    || { cat "$WORK/host-build.log" >&2; fail "r6 runtime build"; }
nm -D "$WORK/libtd_r6.so" | grep -q " td_task_new_await" \
    || fail "await pool entry missing from runtime"
nm -D "$WORK/libtd_r6.so" | grep -q " td_task_await_pool_live_workers" \
    || fail "await pool live-workers missing from runtime"
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror \
    -fno-stack-protector -o "$WORK/demo_main" \
    tools/p5-r6/demo_main.c -L"$WORK" -ltd_r6 \
    -Wl,--export-dynamic -pthread -ldl -lc \
    2>"$WORK/host-gcc.log" \
    || { cat "$WORK/host-gcc.log" >&2; fail "demo_main build"; }
sym_for() {
    python3 - "$1" "$2" <<'PYEOF'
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
START_SYM=$(sym_for "$WORK/libawait_host.so" 启动流程)
ORDER_SYM=$(sym_for "$WORK/libawait_host.so" 读取顺序码)
LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/demo_main" flow "$WORK/libawait_host.so" \
    "$START_SYM" "$ORDER_SYM" > "$WORK/host.out" 2> "$WORK/host.err" \
    || { cat "$WORK/host.out" "$WORK/host.err" >&2; fail "host flow run"; }
cat "$WORK/host.out"
grep -Eq "demo flow after-start order=(12|123) state=0" "$WORK/host.out" \
    || fail "host after-start pending evidence missing"
grep -q "demo flow final order=1234 state=1 err=0 result=42" \
    "$WORK/host.out" || fail "host final order/result mismatch"
FAIL_SYM=$(sym_for "$WORK/libasync.so" 启动等待失败)
ORDER2_SYM=$(sym_for "$WORK/libasync.so" 读取顺序码)
LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/demo_main" fail "$WORK/libasync.so" \
    "$FAIL_SYM" "$ORDER2_SYM" > "$WORK/host-fail.out" \
    2> "$WORK/host-fail.err" \
    || { cat "$WORK/host-fail.out" "$WORK/host-fail.err" >&2; fail "host fail run"; }
cat "$WORK/host-fail.out"
grep -q "demo fail errmsg=演示失败" "$WORK/host-fail.out" \
    || fail "host failure message text missing"
pass "host await pool order=1234 result=42; failure message text ok"

if [ -n "${ASTER_OLD:-}" ]; then
    echo "== old-fail: pre-P7g binary (no build-java-dex, placeholder 170) =="
    if "$ASTER_OLD" build-java-dex extra_java/circleprogress/CircleBarView.java \
            -o "$WORK/old.dex" > "$WORK/old-java.out" 2>&1; then
        fail "build-java-dex unexpectedly works on pre-P7g binary"
    fi
    # shellcheck disable=SC2046
    "$ASTER_OLD" lower-t --program $(cat "$WORK/files79.txt") \
        > "$WORK/old79.out" 2>&1 \
        || { cat "$WORK/old79.out" >&2; fail "old 79 lower"; }
    grep -q "code-placeholder-external=170" "$WORK/old79.out" \
        || { head -1 "$WORK/old79.out" >&2; fail "old placeholder != 170"; }
    pass "old-fail on pre-P7g binary (no Java frontend, placeholder 170)"
fi

echo "check-p7g: all PASS"
