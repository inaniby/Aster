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
# gc-sections：hello 只带可达的库方法/原语，.text 应在数 KB 内
# （不裁时五文件全库约 17 KB text）。
hello_text=$(sed -n 's/.*(\([0-9]*\) text bytes.*/\1/p' "$TMP/build.log" | head -1)
[ -n "$hello_text" ] && [ "$hello_text" -lt 4096 ] || { echo "FAIL hello text bytes not pruned: $hello_text"; exit 1; }
echo "PASS --linux gc-sections 只带可达原语 (hello text $hello_text B)"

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

# 类型转换 / 数组操作 / 杂类操作 / 文本方法 / 控制台.格式化输出
# 全 API 自检（退出码判据 + 格式化输出 stdout 全文判据）。
# ASTER_BUILD_TIME_MS 钉住构建时间戳，验 取构建时间戳/取构建时间。
cat >"$TMP/api2.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        如果 类型转换.整数到文本(0) != [[0]] 则
            返回 41
        结束 如果
        如果 类型转换.整数到文本(-42) != [[-42]] 则
            返回 42
        结束 如果
        如果 类型转换.文本到整数([[  -123abc]]) != -123 则
            返回 43
        结束 如果
        如果 类型转换.文本到整数([[abc]]) != 0 则
            返回 44
        结束 如果
        如果 类型转换.长整数到文本(类型转换.文本到长整数([[-9223372036854775808]])) != [[-9223372036854775808]] 则
            返回 45
        结束 如果
        如果 类型转换.文本到长整数([[99999999999999999999]]) != 9223372036854775807 则
            返回 46
        结束 如果
        如果 类型转换.小数到文本(0.0) != [[0]] 则
            返回 47
        结束 如果
        如果 类型转换.小数到文本(3.14159265) != [[3.141593]] 则
            返回 48
        结束 如果
        如果 类型转换.小数到文本(-2.5) != [[-2.5]] 则
            返回 49
        结束 如果
        如果 类型转换.小数到文本(100.0) != [[100]] 则
            返回 50
        结束 如果
        如果 类型转换.小数到文本(0.00001) != [[1e-05]] 则
            返回 51
        结束 如果
        如果 类型转换.小数到文本(1500000000000000.0) != [[1.5e+15]] 则
            返回 52
        结束 如果
        变量 a : 整数[] = {1, 2, 3, 4, 5}
        变量 b : 长整数[] = {1, 2, 3}
        变量 c : 小数[] = {1.5, 2.5}
        变量 d : 逻辑型[] = {真, 假, 真, 真}
        如果 数组操作.取数组长度(a) != 5 则
            返回 53
        结束 如果
        如果 数组操作.取数组长度(b) != 3 则
            返回 54
        结束 如果
        如果 数组操作.取数组长度(c) != 2 则
            返回 55
        结束 如果
        如果 数组操作.取数组长度(d) != 4 则
            返回 56
        结束 如果
        如果 杂类操作.取反(真) 则
            返回 57
        结束 如果
        如果 杂类操作.取反(假) == 假 则
            返回 58
        结束 如果
        如果 杂类操作.为调试版() 则
            返回 59
        结束 如果
        如果 杂类操作.取构建时间戳() != 1700000000000 则
            返回 60
        结束 如果
        如果 杂类操作.取构建时间() != [[1700000000000]] 则
            返回 61
        结束 如果
        变量 行一 : 整数 = 杂类操作.取当前行号()
        变量 行二 : 整数 = 杂类操作.取当前行号()
        如果 行二 != 行一 + 1 或 行一 <= 0 则
            返回 62
        结束 如果
        如果 杂类操作.取当前源文件路径().查找文本([[api2.t]]) < 0 则
            返回 63
        结束 如果
        变量 s : 文本 = [[hello]]
        如果 s.取文本长度() != 5 则
            返回 64
        结束 如果
        变量 t : 文本 = [[你好]]
        如果 t.取文本长度() != 6 则
            返回 65
        结束 如果
        如果 s.是否为空() 则
            返回 66
        结束 如果
        变量 空文本 : 文本 = [[]]
        如果 空文本.是否为空() == 假 则
            返回 67
        结束 如果
        变量 n : 文本 = [[42x]]
        如果 n.到整数() != 42 则
            返回 68
        结束 如果
        如果 s.查找文本([[ll]]) != 2 则
            返回 69
        结束 如果
        如果 s.查找文本([[x]]) != -1 则
            返回 70
        结束 如果
        如果 s.倒找文本([[l]]) != 3 则
            返回 71
        结束 如果
        如果 s.倒找文本([[l]], 2) != 2 则
            返回 72
        结束 如果
        如果 s.取字符(1) != 'e' 则
            返回 73
        结束 如果
        控制台.格式化输出([[s=%s ]], [[你好]])
        控制台.格式化输出([[d=%d ]], -42)
        控制台.格式化输出([[lld=%lld ]], 1234567890123)
        控制台.格式化输出([[f=%f ]], 2.5)
        控制台.格式化输出([[td=%d ]], [[007]])
        控制台.格式化输出([[pct=%% ]], [[x]])
        控制台.格式化输出([[unk=%q ]], [[x]])
        控制台.格式化输出([[two=%s%s]], [[a]])
        返回 0
    结束 方法
结束 类
EOF
API2_EXPECTED='s=你好 d=-42 lld=1234567890123 f=2.5 td=7 pct=% unk=%q two=a%s'
ASTER_BUILD_TIME_MS=1700000000000 "$BIN" build-t --linux "$TMP/api2.t" -o "$TMP/api2" >"$TMP/build-api2.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api2"
echo "PASS --linux Android PIE with 类型转换/工具/文本方法 API"
ASTER_BUILD_TIME_MS=1700000000000 "$BIN" build-t --linux-static "$TMP/api2.t" -o "$TMP/api2-static" >"$TMP/build-api2-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api2-static"
set +e
out=$(qemu-aarch64 "$TMP/api2-static")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "$API2_EXPECTED" ] || { echo "FAIL static api2 run: code=$code out=$out"; exit 1; }
echo "PASS --linux-static 类型转换/数组操作/杂类操作/文本方法/格式化输出 qemu 直跑"
ASTER_BUILD_TIME_MS=1700000000000 "$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t stdlib-t-linux/基本类型.t \
    "$TMP/api2.t" -o "$TMP/api2-exec" >"$TMP/build-api2-exec.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/api2-exec")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "$API2_EXPECTED" ] || { echo "FAIL explicit api2 run: code=$code out=$out"; exit 1; }
echo "PASS explicit stdlib files 类型转换/工具/文本方法/格式化输出 qemu 直跑"

# 标量基本类型方法 / 对象.取类名·取地址 / 文本 ? 包含运算符
# 自检（退出码判据 81..103 + SCALAR-OK 全文判据）：逻辑型
# 到整数/到文本（真/假）、整数 到文本/到逻辑值、长整数 到文本、
# 小数/单精度小数 到整数（截断）/到文本、字符 到整数/到文本、
# 文本 ? 子串包含（空针恒真）、对象 取类名 多态（动物变量装
# 猫得“猫”、对象变量装动物得“动物”）与 取地址 非零且互异。
cat >"$TMP/api3.t" <<'EOF'
类 动物
    方法 叫(): 文本
        返回 [[叫]]
    结束 方法
结束 类
类 猫 : 动物
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 b : 逻辑型 = 真
        如果 b.到整数() != 1 则
            返回 81
        结束 如果
        变量 f : 逻辑型 = 假
        如果 f.到整数() != 0 则
            返回 82
        结束 如果
        如果 b.到文本() != [[真]] 则
            返回 83
        结束 如果
        如果 f.到文本() != [[假]] 则
            返回 84
        结束 如果
        变量 n : 整数 = -42
        如果 n.到文本() != [[-42]] 则
            返回 85
        结束 如果
        如果 n.到逻辑值() == 假 则
            返回 86
        结束 如果
        变量 z : 整数 = 0
        如果 z.到逻辑值() 则
            返回 87
        结束 如果
        变量 big : 长整数 = -9223372036854775807
        如果 big.到文本() != [[-9223372036854775807]] 则
            返回 88
        结束 如果
        变量 d : 小数 = -2.75
        如果 d.到整数() != -2 则
            返回 89
        结束 如果
        如果 d.到文本() != [[-2.75]] 则
            返回 90
        结束 如果
        变量 g : 小数 = 3.14159265
        如果 g.到文本() != [[3.141593]] 则
            返回 91
        结束 如果
        变量 s : 单精度小数 = 2.5
        如果 s.到整数() != 2 则
            返回 92
        结束 如果
        如果 s.到文本() != [[2.5]] 则
            返回 93
        结束 如果
        变量 c : 字符 = 'A'
        如果 c.到整数() != 65 则
            返回 94
        结束 如果
        如果 c.到文本() != [[A]] 则
            返回 95
        结束 如果
        变量 h : 文本 = [[hello]]
        变量 c2 : 字符 = h.取字符(1)
        如果 c2.到文本() != [[e]] 则
            返回 96
        结束 如果
        如果 (h ? [[ell]]) == 假 则
            返回 97
        结束 如果
        如果 h ? [[xyz]] 则
            返回 98
        结束 如果
        如果 (h ? [[]]) == 假 则
            返回 99
        结束 如果
        变量 a : 动物 = 创建 猫
        如果 a.取类名() != [[猫]] 则
            返回 100
        结束 如果
        变量 o : 对象 = 创建 动物
        如果 o.取类名() != [[动物]] 则
            返回 101
        结束 如果
        如果 a.取地址() == 0 则
            返回 102
        结束 如果
        变量 a2 : 动物 = 创建 猫
        如果 a.取地址() == a2.取地址() 则
            返回 103
        结束 如果
        控制台.输出行([[SCALAR-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/api3.t" -o "$TMP/api3" >"$TMP/build-api3.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api3"
echo "PASS --linux Android PIE with 标量/对象/文本? API"
"$BIN" build-t --linux-static "$TMP/api3.t" -o "$TMP/api3-static" >"$TMP/build-api3-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api3-static"
set +e
out=$(qemu-aarch64 "$TMP/api3-static")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SCALAR-OK" ] || { echo "FAIL static api3 run: code=$code out=$out"; exit 1; }
echo "PASS --linux-static 标量方法/对象取类名取地址/文本? qemu 直跑"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t stdlib-t-linux/基本类型.t \
    "$TMP/api3.t" -o "$TMP/api3-exec" >"$TMP/build-api3-exec.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/api3-exec")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SCALAR-OK" ] || { echo "FAIL explicit api3 run: code=$code out=$out"; exit 1; }
echo "PASS explicit stdlib files 标量方法/对象取类名取地址/文本? qemu 直跑"

# 绳包副本形态：项目 绳包/Linux基本库/源代码/ 五文件，入口在
# 子目录、cwd 在别处时从入口文件目录向上发现；显式传齐五文件
# 不重复带入；显式只传控制台.t 时从同目录补齐其余；绳包缺文件
# fail-closed 点名（不回退到编译器 stdlib-t-linux/）。
case "$BIN" in /*) BIN_ABS=$BIN ;; *) BIN_ABS=$ROOT/$BIN ;; esac
mkdir -p "$TMP/proj/绳包/Linux基本库/源代码" "$TMP/proj/src"
cp stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t stdlib-t-linux/时间操作.t \
   stdlib-t-linux/工具类.t stdlib-t-linux/基本类型.t \
   "$TMP/proj/绳包/Linux基本库/源代码/"
cat >"$TMP/proj/src/main.t" <<'EOF'
类 启动类
    方法 启动方法()
        控制台.输出行([[绳包:]] + 类型转换.整数到文本(42))
    结束 方法
结束 类
EOF
(cd "$TMP" && "$BIN_ABS" build-t --linux-static "$TMP/proj/src/main.t" -o "$TMP/proj/hello") >"$TMP/build-rope.log" 2>&1 \
  || { cat "$TMP/build-rope.log"; echo "FAIL rope discovery build"; exit 1; }
grep -q "绳包/Linux基本库/源代码" "$TMP/build-rope.log" || { echo "FAIL rope discovery note"; cat "$TMP/build-rope.log"; exit 1; }
out=$(qemu-aarch64 "$TMP/proj/hello")
[ "$out" = "绳包:42" ] || { echo "FAIL rope run: $out"; exit 1; }
echo "PASS 绳包/Linux基本库/源代码 发现（入口目录向上）qemu 直跑"
ROPE="$TMP/proj/绳包/Linux基本库/源代码"
(cd "$TMP" && "$BIN_ABS" build-t --linux-static \
    "$ROPE/控制台.t" "$ROPE/文件操作.t" "$ROPE/时间操作.t" \
    "$ROPE/工具类.t" "$ROPE/基本类型.t" \
    "$TMP/proj/src/main.t" -o "$TMP/proj/hello2") >"$TMP/build-rope2.log" 2>&1 \
  || { cat "$TMP/build-rope2.log"; echo "FAIL explicit rope files build (duplicated?)"; exit 1; }
out=$(qemu-aarch64 "$TMP/proj/hello2")
[ "$out" = "绳包:42" ] || { echo "FAIL explicit rope run: $out"; exit 1; }
echo "PASS 显式传绳包五文件不重复带入"
(cd "$TMP" && "$BIN_ABS" build-t --linux-static \
    "$ROPE/控制台.t" "$TMP/proj/src/main.t" -o "$TMP/proj/hello3") >"$TMP/build-rope3.log" 2>&1 \
  || { cat "$TMP/build-rope3.log"; echo "FAIL explicit partial rope build"; exit 1; }
out=$(qemu-aarch64 "$TMP/proj/hello3")
[ "$out" = "绳包:42" ] || { echo "FAIL explicit partial rope run: $out"; exit 1; }
echo "PASS 显式传部分绳包文件从同目录补齐"
rm "$ROPE/工具类.t"
if (cd "$TMP" && "$BIN_ABS" build-t --linux-static "$TMP/proj/src/main.t" -o "$TMP/proj/hello4") >"$TMP/build-rope4.log" 2>&1; then
    echo "FAIL incomplete rope library unexpectedly builds"
    exit 1
fi
grep -q "工具类.t" "$TMP/build-rope4.log" || { echo "FAIL missing-file error does not name 工具类.t"; cat "$TMP/build-rope4.log"; exit 1; }
echo "PASS 绳包缺文件 fail-closed 点名"

# 帮助文本同步绳包形态。
"$BIN" build-t --help >"$TMP/help.log" 2>&1
grep -q "绳包/Linux基本库/源代码" "$TMP/help.log" || { echo "FAIL help text lacks rope form"; exit 1; }
grep -q "工具类.t" "$TMP/help.log" || { echo "FAIL help text lacks 工具类.t"; exit 1; }
echo "PASS build-t --help 绳包形态"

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
    if ASTER_BUILD_TIME_MS=1700000000000 "$ASTER_OLD" build-t --linux-static "$TMP/api2.t" -o "$TMP/api2-old" >"$TMP/old-api2.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api2-old" 2>/dev/null) \
       && [ "$out" = "$API2_EXPECTED" ]; then
        echo "FAIL old binary unexpectedly passes api2 check"
        exit 1
    fi
    echo "PASS old binary fails api2 check (old-fail/new-pass)"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api3.t" -o "$TMP/api3-old" >"$TMP/old-api3.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api3-old" 2>/dev/null) \
       && [ "$out" = "SCALAR-OK" ]; then
        echo "FAIL old binary unexpectedly passes api3 check"
        exit 1
    fi
    echo "PASS old binary fails api3 check (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux"
