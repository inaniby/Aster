#!/bin/sh
# One-command .t batch check: runs `aster diagnose-t` over the P3 batch 0
# (3 files) and batch 1 (9 files) and prints one PASS/FAIL line per file.
# Usage:
#   sh tools/check-t-batch.sh [aster-binary]
# Default binary: /tmp/p3/aster-p3 (build with the README g++ command).
# Library root: ~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码/
BIN="${1:-/tmp/p3/aster-p3}"
LIB=~/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码
"$BIN" diagnose-t \
  "$LIB/AndroidX/AndroidX_常用常量定义.t" \
  "$LIB/AndroidX/安卓_MD主题类型.t" \
  "$LIB/配置/安卓_清单配置常量.t" \
  "$LIB/Java/JVM_字符串相关.t" \
  "$LIB/UI样式/安卓_组件样式.t" \
  "$LIB/工具类/安卓_ROOT操作.t" \
  "$LIB/工具类/安卓_像素单位转换.t" \
  "$LIB/工具类/安卓_存储卡操作.t" \
  "$LIB/工具类/安卓_颜色操作.t" \
  "$LIB/数据存储/安卓_数据库.t" \
  "$LIB/环境/安卓_资源.t" \
  "$LIB/组件/安卓_可视化组件属性基础类.t"
