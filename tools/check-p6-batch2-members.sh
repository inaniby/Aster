#!/bin/sh
# P6 check, third segment: @code member-fragment extension
# (S4-AT-7 (a), user 2026-12-12: extend scheme A, do not rewrite
# the files). Covers:
#   1. Member-form fixtures (examples/p6-batch2-members/): field /
#      method (throws, switch body, abstract, generic) / constructor
#      / nested class-enum-interface / static+instance initializer /
#      block annotations / try-with-resources+multi-catch / switch+
#      synchronized+assert / split anonymous class. With ASTER_OLD
#      set (pre-segment binary) every fixture must FAIL there and
#      parse here (old-fail/new-pass).
#   2. Member injection truth: member-inject.t builds+runs under
#      qemu (code field storage reads back 42, Java method body is
#      one placeholder trap); variable-array.t builds+runs without
#      traps. Both must fail on ASTER_OLD.
#   3. Migrated files verbatim vs upstream (28 new files), parse
#      PASS all; lowering PASS for the 23 program files; the
#      other 5 (AN-2/AN-9) pass through since the fifth
#      segment (check-p6-an.sh; originally registered, not in the
#      program).
#   4. Program-level build: 42 files one program (lower-t --program
#      counts asserted, binding:code-member count asserted), ELF +
#      qemu and .so with explicit --placeholder-externals; without
#      it fail-closed.
#   5. Demo3 dual-carrier APKs build + verify-t-apk PASS, hashes
#      printed. Device result is NOT claimed here.
#   6. Batch-2 42-file retest distribution: PASS=42 (upstream
#      present only). Batch-3 25-file first-error distribution:
#      PASS=25 (订阅事件 target form landed in segment 4).
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary for regression legs).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p6-members.XXXXXX")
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

echo "== member-form fixtures =="
FIXTURES="field method ctor nested static-init annotation
try-resources switch split-anon member-inject"
for name in $FIXTURES; do
    f="examples/p6-batch2-members/$name.t"
    "$ASTER" diagnose-t "$f" >/dev/null 2>&1 \
        || fail "fixture $name does not parse"
    if [ -n "${ASTER_OLD:-}" ]; then
        if "$ASTER_OLD" diagnose-t "$f" >/dev/null 2>&1; then
            fail "fixture $name unexpectedly parses on old binary"
        fi
    fi
    echo "PASS fixture $name"
done
pass "member-form fixtures (old-fail/new-pass when ASTER_OLD set)"

echo "== member injection + variable array truth (qemu) =="
"$ASTER" build-t --placeholder-externals \
    examples/p6-batch2-members/member-inject.t \
    -o "$WORK/inject" >"$WORK/inject.log" 2>&1 \
    || { cat "$WORK/inject.log" >&2; fail "member-inject build"; }
traps=$(grep -c "placeholder trap" "$WORK/inject.log" || true)
[ "$traps" -eq 1 ] || fail "member-inject traps $traps != 1"
"$QEMU" "$WORK/inject" || fail "member-inject qemu (field != 42)"
"$ASTER" lower-t --dump examples/p6-batch2-members/member-inject.t \
    >"$WORK/inject-dump.txt" 2>&1 || fail "member-inject lower-t"
grep -q "binding:code-member 注入检查.counter = private static int counter;" \
    "$WORK/inject-dump.txt" || fail "code-member field binding missing"
grep -q "binding:code-member 注入检查.javaTwice = public static int javaTwice(int x)" \
    "$WORK/inject-dump.txt" || fail "code-member method binding missing"
if "$ASTER" build-t examples/p6-batch2-members/member-inject.t \
        -o "$WORK/inject-naked" >"$WORK/inject-naked.log" 2>&1; then
    fail "member-inject without --placeholder-externals linked"
fi
"$ASTER" build-t examples/p6-batch2-members/variable-array.t \
    -o "$WORK/varr" >"$WORK/varr.log" 2>&1 \
    || { cat "$WORK/varr.log" >&2; fail "variable-array build"; }
if grep -q "placeholder trap" "$WORK/varr.log"; then
    fail "variable-array still placeholder traps"
fi
"$QEMU" "$WORK/varr" || fail "variable-array qemu (total != 42)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --placeholder-externals \
            examples/p6-batch2-members/member-inject.t \
            -o "$WORK/inject-old" >"$WORK/inject-old.log" 2>&1; then
        fail "member-inject unexpectedly builds on old binary"
    fi
    if "$ASTER_OLD" build-t examples/p6-batch2-members/variable-array.t \
            -o "$WORK/varr-old" >"$WORK/varr-old.log" 2>&1; then
        fail "variable-array unexpectedly builds on old binary"
    fi
fi
pass "member injection field storage + variable array under qemu"

MIGRATED28="Java/JVM_多线程.t Java/JVM_定时器.t Java/JVM_工具类.t
Java/JVM_控制台相关.t Java/JVM_基本类型.t 图像/安卓_图像类.t
工具类/安卓_图片操作.t 工具类/结绳_快捷嵌入式代码.t
工具类/结绳_数学工具.t 工具类/结绳_文件操作.t
工具类/结绳_类型数据互转.t 工具类/结绳_编码操作.t
数据存储/安卓_私有目录数据.t 数据存储/结绳_JSON.t
数据存储/结绳_Properties.t 数据存储/结绳_XML.t
环境/安卓_Wifi管理.t 环境/安卓_基本类型.t 环境/安卓_广播接收器.t
环境/安卓_应用.t 环境/安卓_窗口.t 环境/安卓_通知栏.t
组件/安卓_TTS.t 组件/安卓_提示框.t 组件/安卓_文本框类组件.t
组件/安卓_浏览框组件.t 组件/安卓_窗口组件基础类.t
配置/安卓_设备信息.t"
AN_UNDECIDED="Java/JVM_多线程.t 工具类/结绳_快捷嵌入式代码.t
环境/安卓_基本类型.t 环境/安卓_窗口.t Java/JVM_基本类型.t"
PROGRAM23="Java/JVM_定时器.t Java/JVM_工具类.t Java/JVM_控制台相关.t
图像/安卓_图像类.t 工具类/安卓_图片操作.t 工具类/结绳_数学工具.t
工具类/结绳_文件操作.t 工具类/结绳_类型数据互转.t
工具类/结绳_编码操作.t 数据存储/安卓_私有目录数据.t
数据存储/结绳_JSON.t 数据存储/结绳_Properties.t
数据存储/结绳_XML.t 环境/安卓_Wifi管理.t 环境/安卓_广播接收器.t
环境/安卓_应用.t 环境/安卓_通知栏.t 组件/安卓_TTS.t
组件/安卓_提示框.t 组件/安卓_文本框类组件.t
组件/安卓_浏览框组件.t 组件/安卓_窗口组件基础类.t
配置/安卓_设备信息.t"

echo "== migrated files verbatim + parse =="
LIB="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码"
for rel in $MIGRATED28; do
    "$ASTER" diagnose-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "migrated $rel does not parse"
    # 2026-12-27 static-@code const fix deliberately diverges
    # from upstream in 3 of these files (inline = code
    # initializers; upstream static-block form reads null/0
    # from .t). Parse still checked above; verbatim cmp
    # skipped by name. See tools/check-t-static-code-const.sh.
    case "$rel" in
    Java/JVM_工具类.t|图像/安卓_图像类.t|配置/安卓_设备信息.t) ;;
    *)
        if [ -d "$LIB" ]; then
            cmp -s "stdlib-t/$rel" "$LIB/$rel" \
                || fail "stdlib-t/$rel differs from upstream"
        fi
        ;;
    esac
done
pass "28 files parse PASS, 25 byte-identical to upstream, 3 named static-const divergence"

echo "== lowering: program 23 PASS, AN-2/AN-9 5 pass-through =="
# P6 fifth segment: AN-2/AN-9 pass-through registration; the
# 5 files lower now (check-p6-an.sh).
for rel in $PROGRAM23; do
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "lowering $rel"
done
for rel in $AN_UNDECIDED; do
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "AN pass-through lowering $rel"
done
pass "lowering 23 PASS + 5 AN-2/AN-9 pass-through registered"

BATCH01="stdlib-t/AndroidX/AndroidX_常用常量定义.t
stdlib-t/AndroidX/安卓_MD主题类型.t
stdlib-t/配置/安卓_清单配置常量.t
stdlib-t/Java/JVM_字符串相关.t
stdlib-t/UI样式/安卓_组件样式.t
stdlib-t/工具类/安卓_ROOT操作.t
stdlib-t/工具类/安卓_像素单位转换.t
stdlib-t/工具类/安卓_存储卡操作.t
stdlib-t/工具类/安卓_颜色操作.t
stdlib-t/数据存储/安卓_数据库.t
stdlib-t/环境/安卓_资源.t
stdlib-t/组件/安卓_可视化组件属性基础类.t"
PROGRAM7="工具类/安卓_APK操作.t Java/JVM_ZIP文件.t
Java/JVM_基本数据结构.t Java/JVM_多线程数据结构.t
工具类/安卓_系统操作工具.t 组件/安卓_可视化组件_动画.t
数据存储/结绳_加解密工具.t"
PROGRAM42="$BATCH01"
for rel in $PROGRAM7; do PROGRAM42="$PROGRAM42 stdlib-t/$rel"; done
for rel in $PROGRAM23; do PROGRAM42="$PROGRAM42 stdlib-t/$rel"; done

echo "== program-level lowering (42 files, one program) =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program --dump $PROGRAM42 > "$WORK/program.out" 2>&1 \
    || { cat "$WORK/program.out" >&2; fail "lower-t --program 42"; }
head -1 "$WORK/program.out"
# Segment 4: bare-generic default instantiation (集合<对象>)
# and untyped-param default inference legitimately move these
# counts (classes 141->142, external 1340->1355); see P6-LOG.
grep -q "files=42 classes=142 structs=124 functions=3029 methods=1351 external=1355 code-placeholder-external=96 unresolved-external=57 runtime-primitive-external=0 other-external=0 globals=735 strings=264 code-blocks=1274 events=17 layouts=0 bindings=1704 resolved-annotation-constants=31 notes=399" "$WORK/program.out" \
    || fail "program counts changed"
members=$(grep -c "binding:code-member" "$WORK/program.out" || true)
echo "binding:code-member records: $members"
[ "$members" -eq 132 ] || fail "code-member count $members != 132"
pass "program-level lowering 42 files"

echo "== program ELF/qemu + .so (explicit placeholder traps) =="
# shellcheck disable=SC2086
if "$ASTER" build-t $PROGRAM42 -o "$WORK/program-elf" \
        >"$WORK/elf-naked.log" 2>&1; then
    fail "ELF without --placeholder-externals unexpectedly linked"
fi
# shellcheck disable=SC2086
"$ASTER" build-t --placeholder-externals $PROGRAM42 \
    -o "$WORK/program-elf" >"$WORK/elf.log" 2>&1 \
    || { cat "$WORK/elf.log" >&2; fail "program ELF build"; }
traps=$(grep -c "placeholder trap" "$WORK/elf.log" || true)
echo "placeholder traps registered: $traps"
[ "$traps" -eq 1355 ] || fail "trap count $traps != 1355"
"$QEMU" "$WORK/program-elf" || fail "program ELF qemu"
# shellcheck disable=SC2086
"$ASTER" build-t --so --placeholder-externals $PROGRAM42 \
    -o "$WORK/program.so" >"$WORK/so.log" 2>&1 \
    || { cat "$WORK/so.log" >&2; fail "program .so build"; }
pass "program ELF run + .so link"

echo "== demo3 dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    # shellcheck disable=SC2086
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p6demo3 --label P6标准库演示三 \
        --so-name p6demo3 --placeholder-externals \
        examples/p6-stdlib-demo3/main.t $PROGRAM42 \
        -o "$WORK/p6-demo3-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo3 $carrier build"; }
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p6-demo3-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo3 $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || fail "demo3 $carrier verify no PASS"
    echo "p6-demo3-$carrier.apk $(sha256sum "$WORK/p6-demo3-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p6-demo3-$carrier.apk") bytes"
done
pass "demo3 dual-carrier APKs build + verify-t-apk PASS"

echo "== batch-2 42 + batch-3 25 first-error retest =="
if [ -d "$LIB" ]; then
    BATCH2_42="Java/JVM_ZIP文件.t Java/JVM_反射.t Java/JVM_基本数据结构.t
    Java/JVM_基本类型.t Java/JVM_多线程.t Java/JVM_多线程数据结构.t
    Java/JVM_大数字.t Java/JVM_定时器.t Java/JVM_工具类.t
    Java/JVM_控制台相关.t Java/JVM_正则.t Java/JVM_网络相关.t
    图像/安卓_图像类.t 工具类/安卓_APK操作.t 工具类/安卓_图片操作.t
    工具类/安卓_系统操作工具.t 工具类/结绳_对象操作.t
    工具类/结绳_快捷嵌入式代码.t 工具类/结绳_数学工具.t
    工具类/结绳_数组操作.t 工具类/结绳_文件操作.t
    工具类/结绳_类型数据互转.t 工具类/结绳_编码操作.t
    工具类/结绳_调试工具.t 数据存储/安卓_私有目录数据.t
    数据存储/结绳_JSON.t 数据存储/结绳_Properties.t
    数据存储/结绳_XML.t 数据存储/结绳_加解密工具.t
    环境/安卓_Wifi管理.t 环境/安卓_基本类型.t 环境/安卓_广播接收器.t
    环境/安卓_应用.t 环境/安卓_窗口.t 环境/安卓_通知栏.t
    组件/安卓_TTS.t 组件/安卓_可视化组件_动画.t 组件/安卓_提示框.t
    组件/安卓_文本框类组件.t 组件/安卓_浏览框组件.t
    组件/安卓_窗口组件基础类.t 配置/安卓_设备信息.t"
    n_pass=0; n_fail=0
    for rel in $BATCH2_42; do
        out=$("$ASTER" diagnose-t "$LIB/$rel" 2>&1 || true)
        case "$out" in
            PASS*) n_pass=$((n_pass+1)) ;;
            *) n_fail=$((n_fail+1)); echo "FAIL $rel: $out" ;;
        esac
    done
    echo "42-file distribution: PASS=$n_pass FAIL=$n_fail"
    [ "$n_pass" -eq 42 ] || fail "42-file PASS count $n_pass != 42"
    pass "42-file distribution PASS=42"

    BATCH3_25="AndroidX/AndroidX_布局.t AndroidX/AndroidX_窗口.t
    AndroidX/AndroidX_组件.t AndroidX/Google_弹性布局.t
    AndroidX/高级列表框.t AndroidX/高级列表框_分割装饰线.t
    AndroidX/高级列表框_布局管理器.t Java/JVM_文件IO.t
    UI样式/安卓_文本样式.t 工具类/安卓_APP崩溃处理.t
    工具类/安卓_无障碍.t 工具类/安卓_网络相关.t 环境/安卓_传感器.t
    环境/安卓_服务.t 环境/安卓_系统组件.t 组件/安卓_列表框类组件.t
    组件/安卓_可视化组件.t 组件/安卓_可视化组件_布局.t
    组件/安卓_可视化组件_用户事件.t 组件/安卓_图像类组件.t
    组件/安卓_对话框.t 组件/安卓_悬浮窗.t 组件/安卓_按钮类组件.t
    组件/安卓_画板.t 组件/安卓_进度条类组件.t"
    n_pass=0; n_201=0; n_other=0
    for rel in $BATCH3_25; do
        out=$("$ASTER" diagnose-t "$LIB/$rel" 2>&1 || true)
        case "$out" in
            PASS*) n_pass=$((n_pass+1)) ;;
            *TD-F-201*) n_201=$((n_201+1)); echo "201 $rel: $out" ;;
            *) n_other=$((n_other+1)); echo "OTHER $rel: $out" ;;
        esac
    done
    echo "batch-3 25-file distribution: PASS=$n_pass TD-F-201=$n_201 other=$n_other"
    [ "$n_pass" -eq 25 ] || fail "batch-3 PASS count $n_pass != 25"
    [ "$n_201" -eq 0 ] || fail "batch-3 201 count $n_201 != 0"
    [ "$n_other" -eq 0 ] || fail "batch-3 other count $n_other != 0"
    pass "batch-3 distribution PASS=25 TD-F-201=0 (第四段已迁)"
else
    echo "SKIP: upstream library not present at $LIB"
fi
echo "check-p6-batch2-members: all PASS"
