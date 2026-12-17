#!/bin/sh
# Linux 基本库 check: template-shaped entry (启动类.启动方法 +
# 控制台.输出) builds to an AArch64 ELF via build-t --linux and
# prints to stdout under qemu-aarch64; explicit stdlib file form
# and 输出行/输出错误行 also run. Old binary (ASTER_OLD) must
# fail the --linux form (unknown flag / no entry convention).
# Usage: sh tools/check-t-linux.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

"$BIN" build-t --linux examples/t-linux/main.t -o "$TMP/hello" >"$TMP/build.log" 2>&1
out=$(qemu-aarch64 "$TMP/hello")
[ "$out" = "你好，结绳！" ] || { echo "FAIL stdout: $out"; exit 1; }
echo "PASS build-t --linux entry stdout"

# 结绳 Linux 模板原文（初始代码.t 形态）显式带库文件
cat >"$TMP/template.t" <<'EOF'
类 启动类
    方法 启动方法()
        控制台.输出("你好，结绳！")
    结束 方法
结束 类
EOF
"$BIN" build-t stdlib-t-linux/控制台.t "$TMP/template.t" -o "$TMP/tpl" >"$TMP/build2.log" 2>&1
out=$(qemu-aarch64 "$TMP/tpl")
[ "$out" = "你好，结绳！" ] || { echo "FAIL template stdout: $out"; exit 1; }
echo "PASS explicit stdlib file template form"

cat >"$TMP/lines.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        控制台.输出行([[第一行]])
        控制台.输出错误行([[错误行]])
        返回 7
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/lines.t" -o "$TMP/lines" >"$TMP/build3.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/lines" 2>"$TMP/err")
code=$?
set -e
[ "$code" = 7 ] || { echo "FAIL exit code: $code"; exit 1; }
[ "$out" = "第一行" ] || { echo "FAIL 输出行 stdout: $out"; exit 1; }
[ "$(cat "$TMP/err")" = "错误行" ] || { echo "FAIL 输出错误行 stderr: $(cat "$TMP/err")"; exit 1; }
echo "PASS 输出行/输出错误行/整数退出码"

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --linux examples/t-linux/main.t -o "$TMP/old" >"$TMP/old.log" 2>&1 \
       && qemu-aarch64 "$TMP/old" >"$TMP/old.out" 2>&1 \
       && [ "$(cat "$TMP/old.out")" = "你好，结绳！" ]; then
        echo "FAIL old binary unexpectedly passes"
        exit 1
    fi
    echo "PASS old binary fails (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux"
