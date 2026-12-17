#!/bin/sh
# Linux 基本库 check: build-t --linux produces an Android-terminal
# PIE (ET_DYN, PT_INTERP /system/bin/linker64, 16 KB pages) — verified
# structurally by the independent ELF parser check-t-linux-pie.py,
# since qemu on the host has no bionic linker64 to run it with.
# --linux-static produces a static PIE (no interpreter) that qemu
# runs directly. The
# same sources in explicit-stdlib form stay ET_EXEC and run under
# qemu-aarch64 (stdout / 输出行 / 输出错误行 / exit code). Old binary
# (ASTER_OLD) must fail the PIE structure check (it emitted ET_EXEC).
# Usage: sh tools/check-t-linux.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

"$BIN" build-t --linux examples/t-linux/main.t -o "$TMP/hello" >"$TMP/build.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/hello"
echo "PASS build-t --linux Android PIE (ET_DYN + linker64)"

# 静态 PIE：无解释器，内核直载，qemu 可直接跑
"$BIN" build-t --linux-static examples/t-linux/main.t -o "$TMP/hello-static" >"$TMP/build-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/hello-static"
out=$(qemu-aarch64 "$TMP/hello-static")
[ "$out" = "你好，结绳！" ] || { echo "FAIL static PIE stdout: $out"; exit 1; }
echo "PASS build-t --linux-static static PIE runs"

# 结绳 Linux 模板原文（初始代码.t 形态）显式带库文件：ET_EXEC，qemu 直跑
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
python3 tools/check-t-linux-pie.py "$TMP/lines"
# 同源码显式库文件形在 qemu 下验运行语义（输出行/错误行/退出码）
"$BIN" build-t stdlib-t-linux/控制台.t "$TMP/lines.t" -o "$TMP/lines-exec" >"$TMP/build4.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/lines-exec" 2>"$TMP/err")
code=$?
set -e
[ "$code" = 7 ] || { echo "FAIL exit code: $code"; exit 1; }
[ "$out" = "第一行" ] || { echo "FAIL 输出行 stdout: $out"; exit 1; }
[ "$(cat "$TMP/err")" = "错误行" ] || { echo "FAIL 输出错误行 stderr: $(cat "$TMP/err")"; exit 1; }
echo "PASS 输出行/输出错误行/整数退出码"

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --linux examples/t-linux/main.t -o "$TMP/old" >"$TMP/old.log" 2>&1 \
       && python3 tools/check-t-linux-pie.py "$TMP/old" >"$TMP/old.out" 2>&1; then
        echo "FAIL old binary unexpectedly passes PIE check"
        exit 1
    fi
    echo "PASS old binary fails PIE check (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux"
