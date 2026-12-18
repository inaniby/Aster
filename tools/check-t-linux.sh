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

# 控制台输入 / 文件操作 / 时间操作 全 API：同一源码三档
# (--linux 结构校验、--linux-static qemu 直跑、显式三库文件
# ET_EXEC qemu 直跑)。程序自检、失败返回不同退出码；标准输入
# 两行（第二行 CRLF）+ 一行 300 字符长行（验读行缓冲增长），
# 文件内容 1000 字节（验读文件缓冲增长）。
cat >"$TMP/api.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 行一 : 文本 = 控制台.读入()
        如果 行一 != [[第一行输入]] 则
            返回 11
        结束 如果
        变量 行二 : 文本 = 控制台.取输入文本()
        如果 行二 != [[第二行]] 则
            返回 12
        结束 如果
        变量 长行 : 文本 = 控制台.读入()
        变量 期望长行 : 文本 = [[]]
        变量 i : 整数 = 0
        循环(i < 300)
            期望长行 = 期望长行 + [[x]]
            i = i + 1
        结束 循环
        如果 长行 != 期望长行 则
            返回 13
        结束 如果
        如果 文件操作.文件是否存在([[api-test.txt]]) 则
            返回 14
        结束 如果
        如果 文件操作.写出文本文件([[api-test.txt]], [[你好，文件！]]) == 假 则
            返回 15
        结束 如果
        如果 文件操作.文件是否存在([[api-test.txt]]) == 假 则
            返回 16
        结束 如果
        如果 文件操作.是否为目录([[api-test.txt]]) 则
            返回 17
        结束 如果
        如果 文件操作.读入文本文件([[api-test.txt]]) != [[你好，文件！]] 则
            返回 18
        结束 如果
        如果 文件操作.追加文件内容([[api-test.txt]], [[追加]]) == 假 则
            返回 19
        结束 如果
        如果 文件操作.读入文本文件([[api-test.txt]]) != [[你好，文件！追加]] 则
            返回 20
        结束 如果
        变量 长内容 : 文本 = [[]]
        i = 0
        循环(i < 1000)
            长内容 = 长内容 + [[y]]
            i = i + 1
        结束 循环
        如果 文件操作.写出文本文件([[api-big.txt]], 长内容) == 假 则
            返回 21
        结束 如果
        如果 文件操作.取文件大小([[api-big.txt]]) != 1000 则
            返回 22
        结束 如果
        如果 文件操作.读入文本文件([[api-big.txt]]) != 长内容 则
            返回 23
        结束 如果
        如果 文件操作.取文件大小([[api-missing.txt]]) != -1 则
            返回 24
        结束 如果
        如果 文件操作.读入文本文件([[api-missing.txt]]) != [[]] 则
            返回 25
        结束 如果
        如果 文件操作.创建目录([[api-dir]]) == 假 则
            返回 26
        结束 如果
        如果 文件操作.是否为目录([[api-dir]]) == 假 则
            返回 27
        结束 如果
        如果 文件操作.重命名文件([[api-test.txt]], [[api-dir/renamed.txt]]) == 假 则
            返回 28
        结束 如果
        如果 文件操作.文件是否存在([[api-test.txt]]) 则
            返回 29
        结束 如果
        如果 文件操作.删除文件([[api-dir/renamed.txt]]) == 假 则
            返回 30
        结束 如果
        如果 文件操作.删除文件([[api-big.txt]]) == 假 则
            返回 31
        结束 如果
        变量 现在 : 长整数 = 时间操作.取当前时间戳()
        如果 现在 < 1700000000000 或 现在 > 4102444800000 则
            返回 32
        结束 如果
        变量 开始 : 长整数 = 时间操作.取当前纳秒时间戳()
        时间操作.延时(200)
        变量 耗时 : 长整数 = 时间操作.取当前纳秒时间戳() - 开始
        如果 耗时 < 150000000 或 耗时 > 5000000000 则
            返回 33
        结束 如果
        控制台.输出行([[API-OK]])
        返回 0
    结束 方法
结束 类
EOF
# stdin: 第一行 / 第二行(CRLF) / 300 个 x
{ printf '第一行输入\n第二行\r\n'; printf '%300s\n' '' | tr ' ' 'x'; } >"$TMP/api.stdin"
"$BIN" build-t --linux "$TMP/api.t" -o "$TMP/api" >"$TMP/build-api.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api"
echo "PASS --linux Android PIE with 文件/时间/输入 API"
"$BIN" build-t --linux-static "$TMP/api.t" -o "$TMP/api-static" >"$TMP/build-api-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api-static"
mkdir "$TMP/run-static" "$TMP/run-exec"
set +e
out=$(cd "$TMP/run-static" && qemu-aarch64 "$TMP/api-static" <"$TMP/api.stdin")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "API-OK" ] || { echo "FAIL static API run: code=$code out=$out"; exit 1; }
[ -d "$TMP/run-static/api-dir" ] || { echo "FAIL static API side effect api-dir"; exit 1; }
echo "PASS --linux-static 读入/文件操作/时间操作 qemu 直跑"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t "$TMP/api.t" -o "$TMP/api-exec" >"$TMP/build-api-exec.log" 2>&1
set +e
out=$(cd "$TMP/run-exec" && qemu-aarch64 "$TMP/api-exec" <"$TMP/api.stdin")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "API-OK" ] || { echo "FAIL explicit API run: code=$code out=$out"; exit 1; }
echo "PASS explicit stdlib files 读入/文件操作/时间操作 qemu 直跑"

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --linux examples/t-linux/main.t -o "$TMP/old" >"$TMP/old.log" 2>&1 \
       && python3 tools/check-t-linux-pie.py "$TMP/old" >"$TMP/old.out" 2>&1; then
        echo "FAIL old binary unexpectedly passes PIE check"
        exit 1
    fi
    echo "PASS old binary fails PIE check (old-fail/new-pass)"
    mkdir "$TMP/run-old"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api.t" -o "$TMP/api-old" >"$TMP/old-api.log" 2>&1 \
       && (cd "$TMP/run-old" && qemu-aarch64 "$TMP/api-old" <"$TMP/api.stdin" >"$TMP/old-api.out" 2>&1) \
       && [ "$(cat "$TMP/old-api.out")" = "API-OK" ]; then
        echo "FAIL old binary unexpectedly passes new API check"
        exit 1
    fi
    echo "PASS old binary fails new API check (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux"
