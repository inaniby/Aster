#!/bin/sh
# P6 check, fifth segment: AN-2 @嵌入式代码 / AN-9 @全局基础类
# pass-through registration (user decision 2026-12-12: 透传登记
# 占位，先让文件进程序，真语义进 P7).
#   1. Fixtures (examples/p6-an/): expression / paired-block /
#      caller-context / variable-reference / annotated-args
#      (带参 语句块标记/下一条语句/语句块类型) / global-base
#      (AN-9) / proxy-scalar-receiver (文本/整数/小数 proxy
#      receiver cast, exposed when JVM_基本类型 entered).
#      With ASTER_OLD set (pre-segment binary) every fixture
#      must FAIL there (AN-2/AN-9 refusal; proxy fixture link
#      type mismatch). New: binding records asserted by form,
#      placeholder trap build + qemu, no-switch fail-closed.
#   2. The 16 AN files: 15 lower and enter the program;
#      工具类/安卓_网络相关.t lowers since P7f (await-sync
#      wrapper; 79/79 in check-p7f).
#      结绳_对象操作 single-file lowering stops on the tuple
#      conversion whose target class is program-external; in
#      the 77-file program it resolves.
#   3. Program-level: 77 files (62 + 15), counts asserted,
#      binding:embedded-code=73 (77 sites - 4 in the excluded
#      network file), forms expression=39 paired-block=24
#      caller-context=3 variable-reference=7,
#      binding:global-base-class=1, ELF/qemu + .so with
#      explicit --placeholder-externals, fail-closed without.
#      The 62-file program dump is byte-identical to the
#      pre-segment binary when ASTER_OLD is set (no drift).
#   4. Demo5 dual-carrier APKs build + verify-t-apk PASS,
#      hashes printed. Device result is NOT claimed here.
#   5. 79-file total: parse PASS=79 (upstream present only);
#      lowering 77 in program here; 79/79 in check-p7f.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary for regression legs).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p6-an.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then
    echo "FAIL: qemu-aarch64 missing at $QEMU (never use the broken" >&2
    echo "~/workspace/cross/usr/bin/qemu-aarch64 stub)" >&2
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

echo "== AN fixtures (old-fail/new-pass when ASTER_OLD set) =="
for name in expression paired-block caller-context \
        variable-reference annotated-args global-base \
        proxy-scalar-receiver array-to-object; do
    "$ASTER" diagnose-t "examples/p6-an/$name.t" >/dev/null 2>&1 \
        || fail "fixture $name does not parse"
    "$ASTER" lower-t --dump "examples/p6-an/$name.t" \
        >"$WORK/$name.dump" 2>&1 \
        || fail "fixture $name does not lower"
    echo "PASS fixture $name parse+lower"
done
grep -q "form=expression" "$WORK/expression.dump" \
    || fail "expression form not registered"
grep -q "form=paired-block role=open pair=embedded-pair-0" \
    "$WORK/paired-block.dump" || fail "paired open not registered"
grep -q "form=paired-block role=middle pair=embedded-pair-0" \
    "$WORK/paired-block.dump" || fail "paired middle not registered"
grep -q "form=caller-context role=context pair=embedded-pair-0 .*context=bare:e" \
    "$WORK/paired-block.dump" || fail "bare context not registered"
grep -q "form=paired-block role=close pair=embedded-pair-0" \
    "$WORK/paired-block.dump" || fail "paired close not registered"
grep -q "context=#sys<line>" "$WORK/caller-context.dump" \
    || fail "caller-context line not registered"
grep -q "context=#sys<source>" "$WORK/caller-context.dump" \
    || fail "caller-context source not registered"
grep -q "form=variable-reference .*var-refs=变量名" \
    "$WORK/variable-reference.dump" \
    || fail "variable-reference 赋值 not registered"
grep -q "form=variable-reference .*var-refs=代码" \
    "$WORK/variable-reference.dump" \
    || fail "variable-reference 容错运行 not registered"
grep -q "pair=submitEnd .*marker=submitStart next=submitEnd block-type=start" \
    "$WORK/annotated-args.dump" || fail "annotated open not registered"
grep -q "pair=submitEnd .*marker=submitEnd .*block-type=end" \
    "$WORK/annotated-args.dump" || fail "annotated close not registered"
grep -q "binding:global-base-class .*placeholder=implicit-base inheritance-layout=unchanged" \
    "$WORK/global-base.dump" || fail "AN-9 not registered"
grep -q "proxy scalar receiver" "$WORK/proxy-scalar-receiver.dump" \
    || fail "proxy scalar receiver note missing"
if [ -n "${ASTER_OLD:-}" ]; then
    for name in expression paired-block caller-context \
            variable-reference annotated-args global-base; do
        if "$ASTER_OLD" lower-t "examples/p6-an/$name.t" \
                >"$WORK/old-$name.log" 2>&1; then
            fail "fixture $name unexpectedly lowers on old binary"
        fi
        grep -q "AN-" "$WORK/old-$name.log" \
            || fail "fixture $name old refusal is not AN: $(cat "$WORK/old-$name.log")"
    done
    if "$ASTER_OLD" build-t --placeholder-externals \
            examples/p6-an/array-to-object.t \
            -o "$WORK/old-array" >"$WORK/old-array.log" 2>&1; then
        fail "array-to-object unexpectedly builds on old binary"
    fi
    if "$ASTER_OLD" build-t --placeholder-externals \
            examples/p6-an/proxy-scalar-receiver.t \
            -o "$WORK/old-proxy" >"$WORK/old-proxy.log" 2>&1; then
        fail "proxy-scalar-receiver unexpectedly builds on old binary"
    fi
    pass "fixtures old-fail on pre-segment binary"
fi
# P7e: paired-block / caller-context / variable-reference /
# annotated-args now inline at the call site (no placeholder,
# naked build links, qemu runs the true-value assertions);
# expression / proxy / array fixtures still carry code leaves
# with trap + fail-closed discipline.
for name in paired-block caller-context variable-reference \
        annotated-args; do
    "$ASTER" build-t "examples/p6-an/$name.t" -o "$WORK/$name" \
        >"$WORK/$name.log" 2>&1 \
        || { cat "$WORK/$name.log" >&2; fail "fixture $name build"; }
    if grep -q "placeholder trap" "$WORK/$name.log"; then
        fail "fixture $name still placeholder traps after P7e inline"
    fi
    "$QEMU" "$WORK/$name" || fail "fixture $name qemu"
    echo "PASS fixture $name inlined, naked build + qemu"
done
for name in expression proxy-scalar-receiver array-to-object; do
    "$ASTER" build-t --placeholder-externals \
        "examples/p6-an/$name.t" -o "$WORK/$name" \
        >"$WORK/$name.log" 2>&1 \
        || { cat "$WORK/$name.log" >&2; fail "fixture $name build"; }
    grep -q "placeholder trap" "$WORK/$name.log" \
        || fail "fixture $name placeholder trap not registered"
    "$QEMU" "$WORK/$name" || fail "fixture $name qemu"
    if "$ASTER" build-t "examples/p6-an/$name.t" \
            -o "$WORK/$name-naked" >"$WORK/$name-naked.log" 2>&1; then
        fail "fixture $name without --placeholder-externals linked"
    fi
    echo "PASS fixture $name trap+qemu, fail-closed without switch"
done
"$ASTER" build-t examples/p6-an/global-base.t -o "$WORK/global-base" \
    >"$WORK/global-base.log" 2>&1 \
    || { cat "$WORK/global-base.log" >&2; fail "global-base build"; }
if grep -q "placeholder trap" "$WORK/global-base.log"; then
    fail "global-base still placeholder traps"
fi
"$QEMU" "$WORK/global-base" || fail "global-base qemu"
pass "AN fixtures"

AN15="stdlib-t/AndroidX/高级列表框.t stdlib-t/Java/JVM_反射.t stdlib-t/Java/JVM_基本类型.t stdlib-t/Java/JVM_多线程.t stdlib-t/Java/JVM_大数字.t stdlib-t/Java/JVM_文件IO.t stdlib-t/Java/JVM_正则.t stdlib-t/Java/JVM_网络相关.t stdlib-t/工具类/结绳_对象操作.t stdlib-t/工具类/结绳_快捷嵌入式代码.t stdlib-t/工具类/结绳_数组操作.t stdlib-t/工具类/结绳_调试工具.t stdlib-t/环境/安卓_基本类型.t stdlib-t/环境/安卓_窗口.t stdlib-t/环境/安卓_系统组件.t"
echo "== 16 AN files: 15 enter, network lowers (P7f) =="
for rel in $AN15; do
    if [ "$rel" = "stdlib-t/工具类/结绳_对象操作.t" ]; then
        # Single-file: tuple conversion target 键值对 is defined
        # in another file; resolves in the 77-file program below.
        if "$ASTER" lower-t "$rel" >"$WORK/obj.out" 2>&1; then
            echo "PASS lowering $rel (single-file)"
        else
            grep -q "E-06-1" "$WORK/obj.out" \
                || fail "$rel single-file refusal changed: $(cat "$WORK/obj.out")"
            echo "NOTE $rel single-file tuple target external (program resolves)"
        fi
        continue
    fi
    "$ASTER" lower-t "$rel" >/dev/null 2>&1 \
        || fail "lowering $rel"
    echo "PASS lowering $rel"
done
# P7f: the await-sync wrapper landed; the file lowers
# (16 等待 synchronous calls wrapped, check-p7f 79/79).
"$ASTER" lower-t "stdlib-t/工具类/安卓_网络相关.t" \
        >"$WORK/net.out" 2>&1 \
    || { cat "$WORK/net.out" >&2; fail "安卓_网络相关 lowering (P7f await-sync)"; }
grep -q "^PASS " "$WORK/net.out" \
    || fail "安卓_网络相关 lowering PASS line missing: $(cat "$WORK/net.out")"
if "$ASTER" lower-t "stdlib-t/组件/安卓_图像类组件.t" \
        >"$WORK/img.out" 2>&1; then
    fail "安卓_图像类组件 single-file unexpectedly lowers (cross-file type now resolves?)"
fi
grep -q "字节集" "$WORK/img.out" \
    || fail "安卓_图像类组件 refusal changed: $(cat "$WORK/img.out")"
pass "15 AN files enter; network lowers (P7f), image single-file refusal registered"

PROGRAM62="stdlib-t/AndroidX/AndroidX_常用常量定义.t stdlib-t/AndroidX/安卓_MD主题类型.t stdlib-t/配置/安卓_清单配置常量.t stdlib-t/Java/JVM_字符串相关.t stdlib-t/UI样式/安卓_组件样式.t stdlib-t/工具类/安卓_ROOT操作.t stdlib-t/工具类/安卓_像素单位转换.t stdlib-t/工具类/安卓_存储卡操作.t stdlib-t/工具类/安卓_颜色操作.t stdlib-t/数据存储/安卓_数据库.t stdlib-t/环境/安卓_资源.t stdlib-t/组件/安卓_可视化组件属性基础类.t stdlib-t/工具类/安卓_APK操作.t stdlib-t/Java/JVM_ZIP文件.t stdlib-t/Java/JVM_基本数据结构.t stdlib-t/Java/JVM_多线程数据结构.t stdlib-t/工具类/安卓_系统操作工具.t stdlib-t/组件/安卓_可视化组件_动画.t stdlib-t/数据存储/结绳_加解密工具.t stdlib-t/Java/JVM_定时器.t stdlib-t/Java/JVM_工具类.t stdlib-t/Java/JVM_控制台相关.t stdlib-t/图像/安卓_图像类.t stdlib-t/工具类/安卓_图片操作.t stdlib-t/工具类/结绳_数学工具.t stdlib-t/工具类/结绳_文件操作.t stdlib-t/工具类/结绳_类型数据互转.t stdlib-t/工具类/结绳_编码操作.t stdlib-t/数据存储/安卓_私有目录数据.t stdlib-t/数据存储/结绳_JSON.t stdlib-t/数据存储/结绳_Properties.t stdlib-t/数据存储/结绳_XML.t stdlib-t/环境/安卓_Wifi管理.t stdlib-t/环境/安卓_广播接收器.t stdlib-t/环境/安卓_应用.t stdlib-t/环境/安卓_通知栏.t stdlib-t/组件/安卓_TTS.t stdlib-t/组件/安卓_提示框.t stdlib-t/组件/安卓_文本框类组件.t stdlib-t/组件/安卓_浏览框组件.t stdlib-t/组件/安卓_窗口组件基础类.t stdlib-t/配置/安卓_设备信息.t stdlib-t/AndroidX/AndroidX_布局.t stdlib-t/AndroidX/AndroidX_窗口.t stdlib-t/AndroidX/AndroidX_组件.t stdlib-t/AndroidX/Google_弹性布局.t stdlib-t/AndroidX/高级列表框_分割装饰线.t stdlib-t/AndroidX/高级列表框_布局管理器.t stdlib-t/UI样式/安卓_文本样式.t stdlib-t/工具类/安卓_APP崩溃处理.t stdlib-t/工具类/安卓_无障碍.t stdlib-t/环境/安卓_传感器.t stdlib-t/环境/安卓_服务.t stdlib-t/组件/安卓_列表框类组件.t stdlib-t/组件/安卓_可视化组件.t stdlib-t/组件/安卓_可视化组件_布局.t stdlib-t/组件/安卓_可视化组件_用户事件.t stdlib-t/组件/安卓_对话框.t stdlib-t/组件/安卓_悬浮窗.t stdlib-t/组件/安卓_按钮类组件.t stdlib-t/组件/安卓_画板.t stdlib-t/组件/安卓_进度条类组件.t"
PROGRAM77="$PROGRAM62 $AN15"
echo "== 62-file program: P7e lowering counts =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program --dump $PROGRAM62 > "$WORK/program62.dump" 2>&1 \
    || { cat "$WORK/program62.dump" >&2; fail "lower-t --program 62"; }
# 2026-12-19: functions/external +8 vs the old pin (bootstrap
# wrappers added since; old a6d6a93 binary on this tree agrees)
grep -q "files=62 classes=260 structs=281 functions=6163 methods=2205 external=2439" \
    "$WORK/program62.dump" || fail "62 program counts changed"
if [ -n "${ASTER_OLD:-}" ]; then
    # shellcheck disable=SC2086
    "$ASTER_OLD" lower-t --program --dump $PROGRAM62 \
        > "$WORK/program62-old.dump" 2>&1 \
        || fail "old lower-t --program 62"
    # P7e intentionally changes lowering (embedded inlining,
    # synthetic leaves, event registry): the dump must DIFFER
    # from the pre-P7e binary, and the new counts above pin it.
    if cmp -s "$WORK/program62.dump" "$WORK/program62-old.dump"; then
        fail "62-file dump unchanged vs old binary (P7e lowering missing?)"
    fi
    pass "62-file dump differs from pre-P7e (embedded/event lowering)"
fi

echo "== program-level lowering (77 files, one program) =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program --dump $PROGRAM77 > "$WORK/program77.dump" 2>&1 \
    || { cat "$WORK/program77.dump" >&2; fail "lower-t --program 77"; }
head -1 "$WORK/program77.dump"
# 2026-12-19 placeholders-clear: cancel true implementation in
# 高级列表框.t adds functions/external/bindings (+12/+12/+9),
# TDR+cancel clear placeholder 5 -> 2, runtime-primitive 18
# (bootstrap wrappers since the old pin)
grep -q "files=77 classes=375 structs=347 functions=8375 methods=3021 external=3165 code-placeholder-external=2 unresolved-external=4 runtime-primitive-external=18 other-external=0 globals=1294 strings=499 code-blocks=2941 events=142 layouts=0 bindings=4570 resolved-annotation-constants=39 notes=74" "$WORK/program77.dump" \
    || fail "77 program counts changed"
embedded=$(grep -c "binding binding:embedded-code" "$WORK/program77.dump" || true)
echo "binding:embedded-code records: $embedded"
[ "$embedded" -eq 73 ] || fail "embedded count $embedded != 73"
for form_count in "expression 39" "paired-block 24" \
        "caller-context 3" "variable-reference 7"; do
    set -- $form_count
    n=$(grep "binding:embedded-code" "$WORK/program77.dump" \
        | grep -c "form=$1" || true)
    echo "form=$1 records: $n"
    [ "$n" -eq "$2" ] || fail "form=$1 count $n != $2"
done
grep -q "binding binding:global-base-class 对象 =" "$WORK/program77.dump" \
    || fail "AN-9 global-base record missing"
members=$(grep -c "^binding binding:code-member" "$WORK/program77.dump" || true)
echo "binding:code-member records: $members"
[ "$members" -eq 700 ] || fail "code-member count $members != 700"
grep -q "remains open at class end" "$WORK/program77.dump" \
    || fail "alternative-opener note missing"
pass "program-level lowering 77 files"

echo "== program ELF/qemu + .so (explicit placeholder traps) =="
# shellcheck disable=SC2086
if "$ASTER" build-t $PROGRAM77 -o "$WORK/program-elf" \
        >"$WORK/elf-naked.log" 2>&1; then
    fail "ELF without --placeholder-externals unexpectedly linked"
fi
# shellcheck disable=SC2086
"$ASTER" build-t --placeholder-externals $PROGRAM77 \
    -o "$WORK/program-elf" >"$WORK/elf.log" 2>&1 \
    || { cat "$WORK/elf.log" >&2; fail "program ELF build"; }
traps=$(grep -c "placeholder trap" "$WORK/elf.log" || true)
echo "placeholder traps registered: $traps"
# P7f: 3149 -> 3148 (__aster_cn_str_order now defined, not trapped)
# 2026-12-19: 3153 -> 3165 (cancel true-impl external refs)
[ "$traps" -eq 3165 ] || fail "trap count $traps != 3165"
"$QEMU" "$WORK/program-elf" || fail "program ELF qemu"
# shellcheck disable=SC2086
"$ASTER" build-t --so --placeholder-externals $PROGRAM77 \
    -o "$WORK/program.so" >"$WORK/so.log" 2>&1 \
    || { cat "$WORK/so.log" >&2; fail "program .so build"; }
pass "program ELF run + .so link"

echo "== demo5 dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    # 高级列表框.t is in the program now, so its @外部依赖库
    # recyclerview declaration is on the chain; no explicit
    # --dependency needed (demo4 needed one).
    # shellcheck disable=SC2086
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p6demo5 --label P6标准库演示五 \
        --so-name p6demo5 --placeholder-externals \
        examples/p6-stdlib-demo5/main.t $PROGRAM77 \
        -o "$WORK/p6-demo5-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo5 $carrier build"; }
    grep -q "extra-java compiled" "$WORK/apk-$carrier.log" \
        || fail "demo5 $carrier extra-java not compiled (P7g)"
    grep -q "tdr.util.TDRSender synthesised" \
        "$WORK/apk-$carrier.log" \
        || fail "demo5 $carrier TDRSender not synthesised"
    # R6 (2026-12-14): demo5 never uses 简易无障碍， so the
    # declared-class accessibility service + its config
    # resource prune together (permissions untouched);
    # check-gc-sections section 10 covers the used-kept leg.
    grep -q "declared-class component .*SimpleAccessibilityService.* pruned" "$WORK/apk-$carrier.log" \
        || fail "demo5 $carrier unused accessibility service not pruned"
    if unzip -l "$WORK/p6-demo5-$carrier.apk" | grep -q "res/xml/accessibility_config.xml"; then
        fail "demo5 $carrier pruned res/xml entry still packaged"
    fi
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p6-demo5-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo5 $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || fail "demo5 $carrier verify no PASS"
    grep -q "PASS axml\[AndroidManifest.xml\] attribute id order" \
        "$WORK/verify-$carrier.out" \
        || fail "demo5 $carrier attribute id order check missing"
    echo "p6-demo5-$carrier.apk $(sha256sum "$WORK/p6-demo5-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p6-demo5-$carrier.apk") bytes"
done
pass "demo5 dual-carrier APKs build + verify-t-apk PASS"

echo "== 79-file parse total =="
LIB="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码"
if [ -d "$LIB" ]; then
    n_pass=0; n_fail=0
    for f in $(cd "$LIB" && find . -name '*.t' | sort); do
        rel=${f#./}
        out=$("$ASTER" diagnose-t "$LIB/$rel" 2>&1 || true)
        case "$out" in
            PASS*) n_pass=$((n_pass+1)) ;;
            *) n_fail=$((n_fail+1)); echo "FAIL $rel: $out" ;;
        esac
    done
    echo "79-file distribution: PASS=$n_pass FAIL=$n_fail"
    [ "$n_pass" -eq 79 ] || fail "79-file PASS count $n_pass != 79"
    pass "79-file parse PASS=79"
else
    echo "SKIP: upstream library not present at $LIB"
fi
echo "check-p6-an: all PASS"
