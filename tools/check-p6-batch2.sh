#!/bin/sh
# P6 check, second segment: batch-2 files that do not depend on the
# pending decisions (MASTER-PLAN P6).
#   1. Syntax-extension fixtures (examples/p6-batch2-syntax/):
#      wildcard generics, #ncls/#cls/#name types, method references,
#      anonymous-class annotations, package-level annotations,
#      split-@code try, nested generics >>, count-loop holes, tuple
#      conversion. With ASTER_OLD set (pre-segment binary) every
#      fixture must FAIL there and pass here (old-fail/new-pass).
#      ctor-fragment classified TD-F-504 in the second segment;
#      since the third segment (S4-AT-7 (a) member-fragment
#      extension) it parses here and must still fail on ASTER_OLD.
#   2. Runtime primitives: array length header + str_concat true
#      definitions; runtime-primitives.t asserts total=42 in its
#      static initializer and runs under qemu (exit 0). With
#      ASTER_OLD it must crash/fail there (placeholder traps).
#   3. Migrated files verbatim vs upstream (14 new files), parse
#      PASS all; lowering PASS for the 7 program files; the
#      other 7 (@嵌入式代码 AN-2) pass through since the
#      fifth segment (check-p6-an.sh).
#   4. Program-level build: 19 files one program (lower-t
#      --program counts asserted), ELF + qemu and .so with explicit
#      --placeholder-externals; without it fail-closed.
#   5. Demo2 dual-carrier APKs build + verify-t-apk PASS, hashes
#      printed. Device result is NOT claimed here.
#   6. Batch-2 42-file first-error retest distribution (upstream
#      present only): PASS=42 since the third segment.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary for regression legs).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p6-batch2.XXXXXX")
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

echo "== syntax-extension fixtures =="
FIXTURES="wildcard hash-type method-ref anon-annotation
package-annotation split-try nested-generic loop-hole"
for name in $FIXTURES; do
    f="examples/p6-batch2-syntax/$name.t"
    "$ASTER" diagnose-t "$f" >/dev/null 2>&1 \
        || fail "fixture $name does not parse"
    if [ -n "${ASTER_OLD:-}" ]; then
        if "$ASTER_OLD" diagnose-t "$f" >/dev/null 2>&1; then
            fail "fixture $name unexpectedly parses on old binary"
        fi
    fi
    echo "PASS fixture $name"
done
# Constructor member fragment: TD-F-504 in the second segment,
# accepted since the third segment (S4-AT-7 (a)).
"$ASTER" diagnose-t examples/p6-batch2-syntax/ctor-fragment.t \
    >/dev/null 2>&1 || fail "ctor-fragment does not parse"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" diagnose-t examples/p6-batch2-syntax/ctor-fragment.t \
            >"$WORK/ctor-old.out" 2>&1; then
        fail "ctor-fragment unexpectedly parses on old binary"
    fi
fi
# Tuple conversion is a lowering extension: parse passes on both,
# lowering must fail on the old binary and pass here.
"$ASTER" lower-t examples/p6-batch2-syntax/tuple-convert.t >/dev/null 2>&1 \
    || fail "tuple-convert lowering"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" lower-t examples/p6-batch2-syntax/tuple-convert.t \
            >/dev/null 2>&1; then
        fail "tuple-convert unexpectedly lowers on old binary"
    fi
fi
echo "PASS fixture tuple-convert (lowering)"
# Semantic-gap fixtures: build-t must fail on the old binary and
# build+run here (文本[] default, unresolved-type conversion).
for name in string-array-default unresolved-convert float-mixed generic-base; do
    "$ASTER" build-t --placeholder-externals \
        "examples/p6-batch2-syntax/$name.t" \
        -o "$WORK/$name" >"$WORK/$name.log" 2>&1 \
        || { cat "$WORK/$name.log" >&2; fail "fixture $name build"; }
    "$QEMU" "$WORK/$name" || fail "fixture $name qemu"
    if [ -n "${ASTER_OLD:-}" ]; then
        if "$ASTER_OLD" build-t --placeholder-externals \
                "examples/p6-batch2-syntax/$name.t" \
                -o "$WORK/$name-old" >"$WORK/$name-old.log" 2>&1; then
            fail "fixture $name unexpectedly builds on old binary"
        fi
    fi
    echo "PASS fixture $name (build+run)"
done
pass "syntax fixtures (old-fail/new-pass when ASTER_OLD set)"

echo "== runtime primitives (array length header + str_concat) =="
"$ASTER" build-t examples/p6-batch2-syntax/runtime-primitives.t \
    -o "$WORK/runtime-new" >"$WORK/runtime-new.log" 2>&1 \
    || { cat "$WORK/runtime-new.log" >&2; fail "runtime build"; }
if grep -q "placeholder trap" "$WORK/runtime-new.log"; then
    fail "runtime primitives still placeholder traps"
fi
"$QEMU" "$WORK/runtime-new" || fail "runtime qemu (total != 42)"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t --placeholder-externals \
        examples/p6-batch2-syntax/runtime-primitives.t \
        -o "$WORK/runtime-old" >"$WORK/runtime-old.log" 2>&1 \
        || fail "runtime old build"
    if "$QEMU" "$WORK/runtime-old" 2>/dev/null; then
        fail "runtime unexpectedly passes on old placeholder traps"
    fi
    echo "old placeholder build crashes under qemu as expected"
fi
pass "runtime primitives true values under qemu"

BATCH2_NEW="Java/JVM_大数字.t Java/JVM_正则.t Java/JVM_网络相关.t
工具类/安卓_APK操作.t 工具类/结绳_调试工具.t 数据存储/结绳_加解密工具.t
Java/JVM_ZIP文件.t Java/JVM_反射.t Java/JVM_基本数据结构.t
Java/JVM_多线程数据结构.t 工具类/安卓_系统操作工具.t
工具类/结绳_对象操作.t 工具类/结绳_数组操作.t
组件/安卓_可视化组件_动画.t"
PROGRAM7="工具类/安卓_APK操作.t Java/JVM_ZIP文件.t
Java/JVM_基本数据结构.t Java/JVM_多线程数据结构.t
工具类/安卓_系统操作工具.t 组件/安卓_可视化组件_动画.t
数据存储/结绳_加解密工具.t"
AN2="Java/JVM_大数字.t Java/JVM_正则.t Java/JVM_网络相关.t
工具类/结绳_调试工具.t Java/JVM_反射.t 工具类/结绳_对象操作.t
工具类/结绳_数组操作.t"

echo "== migrated files verbatim + parse =="
LIB="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码"
for rel in $BATCH2_NEW; do
    "$ASTER" diagnose-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "migrated $rel does not parse"
    if [ -d "$LIB" ]; then
        cmp -s "stdlib-t/$rel" "$LIB/$rel" \
            || fail "stdlib-t/$rel differs from upstream"
    fi
done
pass "14 files parse PASS, byte-identical to upstream"

echo "== lowering: program 7 PASS, AN-2 7 pass-through =="
# P6 fifth segment: AN-2 pass-through registration; the 7 files
# lower now (结绳_对象操作 single-file tuple target is
# program-external, resolves in the 77-file program; see
# check-p6-an.sh).
for rel in $PROGRAM7; do
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "lowering $rel"
done
for rel in $AN2; do
    if [ "$rel" = "工具类/结绳_对象操作.t" ]; then
        if ! "$ASTER" lower-t "stdlib-t/$rel" >"$WORK/an2.out" 2>&1; then
            grep -q "E-06-1" "$WORK/an2.out" \
                || fail "$rel refusal changed: $(cat "$WORK/an2.out")"
        fi
        continue
    fi
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "AN-2 pass-through lowering $rel"
done
pass "lowering 7 PASS + 7 AN-2 pass-through registered"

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
PROGRAM19="$BATCH01"
for rel in $PROGRAM7; do PROGRAM19="$PROGRAM19 stdlib-t/$rel"; done

echo "== program-level lowering (19 files, one program) =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM19 > "$WORK/program.out" 2>&1 \
    || { cat "$WORK/program.out" >&2; fail "lower-t --program 19"; }
head -1 "$WORK/program.out"
grep -q "files=19 classes=96 structs=70 functions=1681 methods=756 external=729 code-placeholder-external=59 unresolved-external=46 runtime-primitive-external=0 other-external=0 globals=535 strings=196 code-blocks=683 events=0 layouts=0 bindings=841 resolved-annotation-constants=7 notes=338" "$WORK/program.out" \
    || fail "program counts changed"
# array_length/str_concat are defined now: no runtime-primitive
# external for them may remain.
if grep -q "external runtime-primitive __aster_cn_t_array_length" \
        "$WORK/program.out"; then
    fail "array_length still external"
fi
if grep -q "external runtime-primitive __aster_cn_str_concat" \
        "$WORK/program.out"; then
    fail "str_concat still external"
fi
pass "program-level lowering 19 files"

echo "== program ELF/qemu + .so (explicit placeholder traps) =="
# shellcheck disable=SC2086
if "$ASTER" build-t $PROGRAM19 -o "$WORK/program-elf" \
        >"$WORK/elf-old.log" 2>&1; then
    fail "ELF without --placeholder-externals unexpectedly linked"
fi
# shellcheck disable=SC2086
"$ASTER" build-t --placeholder-externals $PROGRAM19 \
    -o "$WORK/program-elf" >"$WORK/elf.log" 2>&1 \
    || { cat "$WORK/elf.log" >&2; fail "program ELF build"; }
traps=$(grep -c "placeholder trap" "$WORK/elf.log" || true)
echo "placeholder traps registered: $traps"
# 683 @code placeholders + 46 unresolved; runtime primitives defined.
[ "$traps" -eq 729 ] || fail "trap count $traps != 729"
"$QEMU" "$WORK/program-elf" || fail "program ELF qemu"
# shellcheck disable=SC2086
"$ASTER" build-t --so --placeholder-externals $PROGRAM19 \
    -o "$WORK/program.so" >"$WORK/so.log" 2>&1 \
    || { cat "$WORK/so.log" >&2; fail "program .so build"; }
pass "program ELF run + .so link"

echo "== inner-class proxy target (@指代类 ...ActivityInfo.WindowLayout) =="
"$ASTER" build-t-apk --carrier activity \
    --package com.example.innerproxy --label 内部类指代 \
    --so-name innerproxy \
    examples/p6-batch2-syntax/inner-proxy.t \
    -o "$WORK/inner-proxy.apk" >"$WORK/inner.log" 2>&1 \
    || { cat "$WORK/inner.log" >&2; fail "inner-proxy apk build"; }
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.innerproxy --label 内部类指代 \
            --so-name innerproxy \
            examples/p6-batch2-syntax/inner-proxy.t \
            -o "$WORK/inner-proxy-old.apk" >"$WORK/inner-old.log" 2>&1; then
        fail "inner-proxy unexpectedly builds on old binary"
    fi
fi
pass 'inner-class proxy target resolves ($-joined)'

echo "== demo2 dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    # shellcheck disable=SC2086
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p6demo2 --label P6标准库演示二 \
        --so-name p6demo2 --placeholder-externals \
        examples/p6-stdlib-demo2/main.t $PROGRAM19 \
        -o "$WORK/p6-demo2-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo2 $carrier build"; }
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p6-demo2-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo2 $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || fail "demo2 $carrier verify no PASS"
    echo "p6-demo2-$carrier.apk $(sha256sum "$WORK/p6-demo2-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p6-demo2-$carrier.apk") bytes"
done
pass "demo2 dual-carrier APKs build + verify-t-apk PASS"

echo "== batch-2 42-file first-error retest =="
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
    n_pass=0; n_504=0; n_201=0; n_other=0
    for rel in $BATCH2_42; do
        out=$("$ASTER" diagnose-t "$LIB/$rel" 2>&1 || true)
        case "$out" in
            PASS*) n_pass=$((n_pass+1)) ;;
            *TD-F-504*) n_504=$((n_504+1)) ;;
            *TD-F-201*) n_201=$((n_201+1)) ;;
            *) n_other=$((n_other+1)); echo "OTHER $rel: $out" ;;
        esac
    done
    echo "42-file distribution: PASS=$n_pass TD-F-504=$n_504 TD-F-201=$n_201 other=$n_other"
    # Third segment: member fragments accepted, all 42 parse.
    [ "$n_pass" -eq 42 ] || fail "42-file PASS count $n_pass != 42"
    [ "$n_504" -eq 0 ] || fail "42-file 504 count $n_504 != 0"
    [ "$n_201" -eq 0 ] || fail "42-file 201 count $n_201 != 0"
    [ "$n_other" -eq 0 ] || fail "42-file other count $n_other != 0"
    pass "42-file distribution PASS=42"
else
    echo "SKIP: upstream library not present at $LIB"
fi
echo "check-p6-batch2: all PASS"
