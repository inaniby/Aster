#!/bin/sh
# One-command .t lowering check (P3): batch 0 (3 files) must build to
# an AArch64 ELF, link, and run under qemu-aarch64 with exit 0 (and
# also build as a .so); batch 1 (9 files) must pass `aster lower-t`
# lowering对照 (cross-file TD-F-301 references are recorded as notes,
# not failures). One PASS/FAIL line per file; exit non-zero on FAIL.
# Usage:
#   sh tools/check-t-lowering.sh [aster-binary]
# Default binary: /tmp/p3/aster-p3 (build with the README g++ command).
# Library root: ~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码/
BIN="${1:-/tmp/p3/aster-p3}"
LIB=~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码
TMP=$(mktemp -d /tmp/check-t-lowering.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
fail=0
i=0
for f in \
  "AndroidX/AndroidX_常用常量定义.t" \
  "AndroidX/安卓_MD主题类型.t" \
  "配置/安卓_清单配置常量.t"
do
  i=$((i+1))
  if "$BIN" build-t "$LIB/$f" -o "$TMP/batch0-$i" >"$TMP/log" 2>&1 \
     && qemu-aarch64 "$TMP/batch0-$i" \
     && "$BIN" build-t --so "$LIB/$f" -o "$TMP/batch0-$i.so" >>"$TMP/log" 2>&1
  then
    echo "PASS build+link+run $f"
  else
    echo "FAIL build+link+run $f"
    cat "$TMP/log"
    fail=1
  fi
done
for f in \
  "Java/JVM_字符串相关.t" \
  "UI样式/安卓_组件样式.t" \
  "工具类/安卓_ROOT操作.t" \
  "工具类/安卓_像素单位转换.t" \
  "工具类/安卓_存储卡操作.t" \
  "工具类/安卓_颜色操作.t" \
  "数据存储/安卓_数据库.t" \
  "环境/安卓_资源.t" \
  "组件/安卓_可视化组件属性基础类.t"
do
  if out=$("$BIN" lower-t "$LIB/$f" 2>&1); then
    echo "PASS lower-t $f"
    echo "$out" | sed 's/^/  /'
  else
    echo "FAIL lower-t $f"
    echo "$out"
    fail=1
  fi
done
exit $fail
