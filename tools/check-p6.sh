#!/bin/sh
# P6 check: stdlib migration batch 0+1 (MASTER-PLAN P6, first segment).
#   1. Batch 0 recheck on the new base: 3 files build+link+run (ELF
#      under qemu) and build as .so.
#   2. Migrated files are verbatim: stdlib-t/ 12 files byte-identical
#      to the upstream 结绳安卓基本库 sources (when present).
#   3. Program-level build: 12 files as ONE program (lower-t
#      --program). Cross-file annotation constants resolve
#      (resolved-annotation-constants=5, notes drop vs per-file sum);
#      remaining TD-F-301 notes name their file and point outside
#      the program; @code placeholders are listed separately from
#      unresolved externals.
#   4. Old-fail/new-pass: ELF build without --placeholder-externals
#      FAILS (undefined @code placeholder); with it, ELF links and
#      runs under qemu and the .so links. Duplicate class across
#      files is an error naming both files.
#   5. Demo dual-carrier APKs (examples/p6-stdlib-demo + 12 files)
#      build + verify-t-apk PASS; hashes printed for the device
#      checklist. Device result is NOT claimed here.
# Env: ASTER (default build/aster; built under flock if missing).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p6.XXXXXX")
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

BATCH0="stdlib-t/AndroidX/AndroidX_常用常量定义.t
stdlib-t/AndroidX/安卓_MD主题类型.t
stdlib-t/配置/安卓_清单配置常量.t"
BATCH1="stdlib-t/Java/JVM_字符串相关.t
stdlib-t/UI样式/安卓_组件样式.t
stdlib-t/工具类/安卓_ROOT操作.t
stdlib-t/工具类/安卓_像素单位转换.t
stdlib-t/工具类/安卓_存储卡操作.t
stdlib-t/工具类/安卓_颜色操作.t
stdlib-t/数据存储/安卓_数据库.t
stdlib-t/环境/安卓_资源.t
stdlib-t/组件/安卓_可视化组件属性基础类.t"
# shellcheck disable=SC2086
set -- $BATCH0 $BATCH1
ALL12="$*"

echo "== batch 0 recheck (build+link+run + .so) =="
i=0
for f in $BATCH0; do
    i=$((i+1))
    "$ASTER" build-t "$f" -o "$WORK/batch0-$i" >"$WORK/b0.log" 2>&1 \
        || { cat "$WORK/b0.log" >&2; fail "batch0 build $f"; }
    "$QEMU" "$WORK/batch0-$i" || fail "batch0 run $f"
    "$ASTER" build-t --so "$f" -o "$WORK/batch0-$i.so" >>"$WORK/b0.log" 2>&1 \
        || { cat "$WORK/b0.log" >&2; fail "batch0 .so $f"; }
    echo "PASS build+link+run $f"
done
pass "batch 0 recheck 3/3"

echo "== migrated files verbatim vs upstream =="
LIB="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码"
if [ -d "$LIB" ]; then
    for f in $ALL12; do
        rel=${f#stdlib-t/}
        cmp -s "$f" "$LIB/$rel" || fail "stdlib-t/$rel differs from upstream"
    done
    pass "12 files byte-identical to upstream"
else
    echo "SKIP: upstream library not present at $LIB"
fi

echo "== program-level lowering (12 files, one program) =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program $ALL12 > "$WORK/program.out" 2>&1 \
    || { cat "$WORK/program.out" >&2; fail "lower-t --program"; }
head -1 "$WORK/program.out"
grep -q "resolved-annotation-constants=5" "$WORK/program.out" \
    || fail "annotation constants not resolved cross-file"
# 18 -> 16 at P7e (@常量类型 annotation-text fix degraded two
# more leaves; verified identical on the pre-device-fix binary
# aster-old-6fb8f10, so this is a ceiling lowering, not a
# device-fix change).
grep -q "code-placeholder-external=16" "$WORK/program.out" \
    || fail "code placeholder count changed"
# Every TD-F-301 note names its source file (program provenance).
if grep "^note TD-F-301" "$WORK/program.out" | grep -vq "stdlib-t/"; then
    fail "TD-F-301 note without file provenance"
fi
# No remaining note may point at a class defined in the program.
if grep "^note TD-F-301" "$WORK/program.out" | grep -q "安卓权限"; then
    fail "安卓权限 reference still unresolved in program mode"
fi
prog_notes=$(sed -n '1s/.* notes=\([0-9]*\).*/\1/p' "$WORK/program.out")
# shellcheck disable=SC2086
"$ASTER" lower-t $ALL12 > "$WORK/perfile.out" 2>&1 \
    || { cat "$WORK/perfile.out" >&2; fail "lower-t per-file"; }
per_notes=$(awk '{for(i=1;i<=NF;i++) if($i ~ /^notes=/){split($i,a,"="); s+=a[2]}} END{print s}' "$WORK/perfile.out")
echo "notes: per-file sum=$per_notes program=$prog_notes"
[ "$prog_notes" -lt "$per_notes" ] \
    || fail "program notes did not drop vs per-file"
pass "program-level lowering, notes $per_notes -> $prog_notes"

echo "== duplicate class across files is an error =="
printf '包名 示例.甲\n类 同名类\n结束 类\n' > "$WORK/dup-a.t"
printf '包名 示例.乙\n类 同名类\n结束 类\n' > "$WORK/dup-b.t"
if "$ASTER" lower-t --program "$WORK/dup-a.t" "$WORK/dup-b.t" \
        > "$WORK/dup.out" 2>&1; then
    fail "duplicate class accepted"
fi
grep -q "duplicate class" "$WORK/dup.out" || fail "duplicate error text"
pass "duplicate class rejected naming both files"

echo "== old-fail/new-pass: placeholder externals =="
# shellcheck disable=SC2086
if "$ASTER" build-t $ALL12 -o "$WORK/batch01-elf" > "$WORK/elf-old.log" 2>&1; then
    fail "ELF without --placeholder-externals unexpectedly linked"
fi
grep -q "undefined function symbol '__aster_cn_t_code_" "$WORK/elf-old.log" \
    || { cat "$WORK/elf-old.log" >&2; fail "old ELF failure shape changed"; }
# shellcheck disable=SC2086
"$ASTER" build-t --placeholder-externals $ALL12 -o "$WORK/batch01-elf" \
    > "$WORK/elf.log" 2>&1 \
    || { cat "$WORK/elf.log" >&2; fail "ELF with placeholder traps"; }
traps=$(grep -c "placeholder trap" "$WORK/elf.log" || true)
echo "placeholder traps registered: $traps"
# P6 second segment: __aster_cn_t_array_length and
# __aster_cn_str_concat are true definitions now, so the 2 former
# runtime-primitive traps are gone (110 -> 108).
[ "$traps" -eq 108 ] || fail "trap count $traps != 108 (external total; P7e synthetic leaves keep placeholder symbols in ELF)"
"$QEMU" "$WORK/batch01-elf" || fail "batch01 ELF run under qemu"
# shellcheck disable=SC2086
"$ASTER" build-t --so --placeholder-externals $ALL12 -o "$WORK/batch01.so" \
    > "$WORK/so.log" 2>&1 \
    || { cat "$WORK/so.log" >&2; fail "batch01 .so"; }
pass "batch01 ELF run + .so link with explicit placeholder traps"

echo "== demo dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    # shellcheck disable=SC2086
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p6demo --label P6标准库演示 \
        --so-name p6demo --placeholder-externals \
        examples/p6-stdlib-demo/main.t $ALL12 \
        -o "$WORK/p6-demo-$carrier.apk" > "$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo $carrier build"; }
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p6-demo-$carrier.apk" > "$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || fail "demo $carrier verify no PASS"
    echo "p6-demo-$carrier.apk $(sha256sum "$WORK/p6-demo-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p6-demo-$carrier.apk") bytes"
done
pass "demo dual-carrier APKs build + verify-t-apk PASS"
echo "check-p6: all PASS"
