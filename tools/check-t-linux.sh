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
# （不裁时全库约 17 KB text）。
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
        变量 期望长行 : 文本 = ""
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
        变量 长内容 : 文本 = ""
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
        如果 文件操作.读入文本文件([[api-missing.txt]]) != "" 则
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
        变量 空文本 : 文本 = ""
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

# 数据结构模板类 / 线程 全 API 自检（退出码判据）：数组/集合/哈希表
# 继承实例化与直接具化、扩容、越界默认、集合 = 数组转换、哈希覆盖/
# 缺键默认/文本键内容比较/扩容重哈希；线程事件覆写在新线程写文件、
# 方法覆写、未覆写不崩、双线程并发 arena 分配（各自容器 500 成员）。
# 同一源码三档（--linux 结构校验、--linux-static 与显式库文件
# ET_EXEC qemu 直跑），工作目录隔离（线程写文件副作用）。
cat >"$TMP/api3a.t" <<'EOF'
类 整数数组 : 数组模板类<整数>
结束 类
类 文本数组 : 数组模板类<文本>
结束 类
类 小数数组 : 数组模板类<小数>
结束 类
类 整数集合 : 集合模板类<整数>
结束 类
类 文本集合 : 集合模板类<文本>
结束 类
类 名称表 : 哈希表模板类<文本, 整数>
结束 类
类 编号表 : 哈希表模板类<整数, 文本>
结束 类
类 小数表 : 哈希表模板类<整数, 小数>
结束 类
类 盒子
    变量 值 : 整数
结束 类
类 盒子数组 : 数组模板类<盒子>
结束 类
类 逻辑数组 : 数组模板类<逻辑型>
结束 类
类 字符数组 : 数组模板类<字符>
结束 类
类 长数组 : 数组模板类<长整数>
结束 类
类 单精度数组 : 数组模板类<单精度小数>
结束 类
类 盒子表 : 哈希表模板类<盒子, 文本>
结束 类
类 写文件线程 : 线程
    变量 完成 : 整数
    事件 被启动()
        变量 自己的 : 整数数组 = 创建 整数数组
        变量 i : 整数 = 0
        循环(i < 500)
            自己的.添加成员(i)
            i = i + 1
        结束 循环
        变量 总 : 整数 = 0
        i = 0
        循环(i < 自己的.长度)
            总 = 总 + 自己的.取成员(i)
            i = i + 1
        结束 循环
        文件操作.写出文本文件([[thread-out.txt]], 类型转换.整数到文本(总))
        完成 = 1
    结束 事件
结束 类
类 方法覆写线程 : 线程
    方法 被启动()
        文件操作.写出文本文件([[thread-method.txt]], [[方法覆写]])
    结束 方法
结束 类
类 本对象线程 : 线程
    事件 本对象:被启动()
        文件操作.写出文本文件([[thread-self.txt]], [[本对象形]])
    结束 事件
结束 类
类 启动类
    @静态
    方法 启动方法() : 整数
        变量 a : 整数数组 = 创建 整数数组
        如果 a.长度 != 0 则
            返回 71
        结束 如果
        变量 i : 整数 = 0
        循环(i < 1000)
            a.添加成员(i * 2)
            i = i + 1
        结束 循环
        如果 a.长度 != 1000 则
            返回 72
        结束 如果
        如果 a.取成员(0) != 0 或 a.取成员(999) != 1998 或 a.取成员(500) != 1000 则
            返回 73
        结束 如果
        如果 a.取成员(1000) != 0 或 a.取成员(-1) != 0 则
            返回 74
        结束 如果
        变量 b : 数组模板类<整数> = 创建 数组模板类<整数>
        b.添加成员(42)
        如果 b.长度 != 1 或 b.取成员(0) != 42 则
            返回 75
        结束 如果
        变量 t : 文本数组 = 创建 文本数组
        t.添加成员([[你好]])
        t.添加成员([[结绳]])
        如果 t.长度 != 2 或 t.取成员(1) != [[结绳]] 或 t.取成员(5) != "" 则
            返回 76
        结束 如果
        变量 d : 小数数组 = 创建 小数数组
        d.添加成员(1.5)
        d.添加成员(2.25)
        如果 d.取成员(0) + d.取成员(1) != 3.75 或 d.取成员(9) != 0.0 则
            返回 77
        结束 如果
        变量 s : 整数集合 = 创建 整数集合
        如果 s.是否为空() == 假 则
            返回 78
        结束 如果
        s.添加成员(7)
        如果 s.是否为空() 或 s.长度 != 1 或 s.取成员(0) != 7 则
            返回 79
        结束 如果
        s = {1, 2, 3, 4}
        如果 s.长度 != 4 或 s.取成员(3) != 4 则
            返回 80
        结束 如果
        变量 原数组 : 整数[] = {9, 8}
        s = 原数组
        如果 s.长度 != 2 或 s.取成员(0) != 9 或 s.取成员(1) != 8 则
            返回 81
        结束 如果
        变量 ts : 文本集合 = 创建 文本集合
        ts.添加成员([[甲]])
        如果 ts.长度 != 1 或 ts.取成员(0) != [[甲]] 则
            返回 82
        结束 如果
        变量 h : 名称表 = 创建 名称表
        h.置入([[甲]], 1)
        h.置入([[乙]], 2)
        如果 h.取值([[甲]]) != 1 或 h.取值([[乙]]) != 2 则
            返回 83
        结束 如果
        h.置入([[甲]], 10)
        如果 h.取值([[甲]]) != 10 则
            返回 84
        结束 如果
        如果 h.取值([[丙]]) != 0 则
            返回 85
        结束 如果
        h.置入([[丙]], 3)
        如果 h.取值([[丙]]) != 3 则
            返回 86
        结束 如果
        变量 键 : 文本 = [[甲]]
        如果 h.取值(键) != 10 则
            返回 87
        结束 如果
        i = 0
        循环(i < 200)
            h.置入([[k]] + 类型转换.整数到文本(i), i)
            i = i + 1
        结束 循环
        变量 哈希总 : 整数 = 0
        i = 0
        循环(i < 200)
            哈希总 = 哈希总 + h.取值([[k]] + 类型转换.整数到文本(i))
            i = i + 1
        结束 循环
        如果 哈希总 != 19900 或 h.取值([[甲]]) != 10 则
            返回 88
        结束 如果
        变量 n : 编号表 = 创建 编号表
        n.置入(1, [[一]])
        如果 n.取值(1) != [[一]] 或 n.取值(2) != "" 则
            返回 89
        结束 如果
        变量 f : 小数表 = 创建 小数表
        f.置入(1, 2.5)
        如果 f.取值(1) != 2.5 或 f.取值(2) != 0.0 则
            返回 90
        结束 如果
        变量 新表 : 名称表 = 创建 名称表
        如果 新表.取值([[新键]]) != 0 则
            返回 95
        结束 如果
        变量 盒 : 盒子 = 创建 盒子
        盒.值 = 42
        变量 盒组 : 盒子数组 = 创建 盒子数组
        如果 盒组.长度 != 0 则
            返回 96
        结束 如果
        盒组.添加成员(盒)
        如果 盒组.取成员(0).值 != 42 则
            返回 97
        结束 如果
        变量 逻辑组 : 逻辑数组 = 创建 逻辑数组
        逻辑组.添加成员(真)
        逻辑组.添加成员(假)
        如果 逻辑组.取成员(0) == 假 则
            返回 98
        结束 如果
        如果 逻辑组.取成员(1) 则
            返回 99
        结束 如果
        变量 字符组 : 字符数组 = 创建 字符数组
        字符组.添加成员(65)
        如果 字符组.取成员(0) != 65 则
            返回 100
        结束 如果
        变量 长组 : 长数组 = 创建 长数组
        长组.添加成员(5000000000)
        如果 长组.取成员(0) != 5000000000 则
            返回 101
        结束 如果
        变量 单组 : 单精度数组 = 创建 单精度数组
        单组.添加成员(1.5)
        如果 单组.取成员(0) != 1.5 则
            返回 102
        结束 如果
        变量 盒表 : 盒子表 = 创建 盒子表
        盒表.置入(盒, [[盒]])
        如果 盒表.取值(盒) != [[盒]] 则
            返回 103
        结束 如果
        变量 线程对象 : 写文件线程 = 创建 写文件线程
        线程对象.启动()
        变量 主线程的 : 整数数组 = 创建 整数数组
        i = 0
        循环(i < 500)
            主线程的.添加成员(i)
            i = i + 1
        结束 循环
        如果 主线程的.长度 != 500 或 主线程的.取成员(499) != 499 则
            返回 91
        结束 如果
        变量 轮询次数 : 整数 = 0
        循环(轮询次数 < 100)
            如果 线程对象.完成 != 0 则
                退出循环
            结束 如果
            时间操作.延时(50)
            轮询次数 = 轮询次数 + 1
        结束 循环
        如果 线程对象.完成 == 0 则
            返回 92
        结束 如果
        如果 文件操作.读入文本文件([[thread-out.txt]]) != [[124750]] 则
            返回 93
        结束 如果
        变量 方法线程 : 方法覆写线程 = 创建 方法覆写线程
        方法线程.启动()
        变量 普通线程 : 线程 = 创建 线程
        普通线程.启动()
        轮询次数 = 0
        循环(轮询次数 < 100)
            如果 文件操作.文件是否存在([[thread-method.txt]]) 则
                退出循环
            结束 如果
            时间操作.延时(50)
            轮询次数 = 轮询次数 + 1
        结束 循环
        如果 文件操作.读入文本文件([[thread-method.txt]]) != [[方法覆写]] 则
            返回 94
        结束 如果
        变量 本对象线程对象 : 本对象线程 = 创建 本对象线程
        本对象线程对象.启动()
        轮询次数 = 0
        循环(轮询次数 < 100)
            如果 文件操作.文件是否存在([[thread-self.txt]]) 则
                退出循环
            结束 如果
            时间操作.延时(50)
            轮询次数 = 轮询次数 + 1
        结束 循环
        如果 文件操作.读入文本文件([[thread-self.txt]]) != [[本对象形]] 则
            返回 104
        结束 如果
        控制台.输出行([[API3-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/api3a.t" -o "$TMP/api3a" >"$TMP/build-api3a.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api3a"
echo "PASS --linux Android PIE with 数据结构/多线程 API"
"$BIN" build-t --linux-static "$TMP/api3a.t" -o "$TMP/api3a-static" >"$TMP/build-api3a-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api3a-static"
mkdir "$TMP/run3a-static" "$TMP/run3a-exec"
set +e
out=$(cd "$TMP/run3a-static" && qemu-aarch64 "$TMP/api3a-static")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "API3-OK" ] || { echo "FAIL static api3a run: code=$code out=$out"; exit 1; }
echo "PASS --linux-static 数据结构模板类/线程 qemu 直跑"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t \
    stdlib-t-linux/基本类型.t stdlib-t-linux/数据结构.t \
    stdlib-t-linux/多线程.t "$TMP/api3a.t" -o "$TMP/api3a-exec" >"$TMP/build-api3a-exec.log" 2>&1
set +e
out=$(cd "$TMP/run3a-exec" && qemu-aarch64 "$TMP/api3a-exec")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "API3-OK" ] || { echo "FAIL explicit api3a run: code=$code out=$out"; exit 1; }
echo "PASS explicit stdlib files 数据结构模板类/线程 qemu 直跑"

# 标量基本类型方法 / 对象.取类名·取地址 / 文本 ? 包含运算符
# 自检（退出码判据 81..103 + SCALAR-OK 全文判据）：逻辑型
# 到整数/到文本（真/假）、整数 到文本/到逻辑值、长整数 到文本、
# 小数/单精度小数 到整数（截断）/到文本、字符 到整数/到文本、
# 文本 ? 子串包含（空针恒真）、对象 取类名 多态（动物变量装
# 猫得“猫”、对象变量装动物得“动物”）与 取地址 非零且互异。
cat >"$TMP/api3b.t" <<'EOF'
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
"$BIN" build-t --linux "$TMP/api3b.t" -o "$TMP/api3b" >"$TMP/build-api3b.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api3b"
echo "PASS --linux Android PIE with 标量/对象/文本? API"
"$BIN" build-t --linux-static "$TMP/api3b.t" -o "$TMP/api3b-static" >"$TMP/build-api3b-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api3b-static"
set +e
out=$(qemu-aarch64 "$TMP/api3b-static")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SCALAR-OK" ] || { echo "FAIL static api3b run: code=$code out=$out"; exit 1; }
echo "PASS --linux-static 标量方法/对象取类名取地址/文本? qemu 直跑"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t \
    stdlib-t-linux/基本类型.t stdlib-t-linux/数据结构.t \
    stdlib-t-linux/多线程.t "$TMP/api3b.t" -o "$TMP/api3b-exec" >"$TMP/build-api3b-exec.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/api3b-exec")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SCALAR-OK" ] || { echo "FAIL explicit api3b run: code=$code out=$out"; exit 1; }
echo "PASS explicit stdlib files 标量方法/对象取类名取地址/文本? qemu 直跑"

# 控制台变体形（输出/输出行/输出错误行任意类型、读入(变量)
# 按类型解析赋值）、格式化输出逻辑型/字符、类型转换.文本到小数
# 与文本.到小数、杂类操作.赋值/自增/自减 全 API 自检（退出码 +
# stdout/stderr 全文判据，stdin 六行喂读入变体形）。
cat >"$TMP/api3c.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        // 控制台.输出 变体形（stdout 全文判据在 check 脚本）
        控制台.输出(42)
        控制台.输出([[|]])
        控制台.输出(1234567890123)
        控制台.输出([[|]])
        控制台.输出(2.5)
        控制台.输出([[|]])
        控制台.输出(真)
        控制台.输出([[|]])
        控制台.输出(假)
        控制台.输出([[|]])
        控制台.输出('A')
        控制台.输出行([[|行尾]])
        控制台.输出行(7)
        控制台.输出错误行(9)
        // 格式化输出 逻辑型/字符
        控制台.格式化输出([[b=%s ]], 真)
        控制台.格式化输出([[bd=%d ]], 假)
        控制台.格式化输出([[c=%s ]], 'B')
        控制台.格式化输出([[cd=%d ]], 'B')
        控制台.格式化输出([[cc=%c]], 67)
        控制台.输出行([[]])
        // 类型转换.文本到小数
        如果 类型转换.文本到小数([[3.14]]) < 3.139 或 类型转换.文本到小数([[3.14]]) > 3.141 则
            返回 81
        结束 如果
        如果 类型转换.小数到文本(类型转换.文本到小数([[-0.5e2]])) != [[-50]] 则
            返回 82
        结束 如果
        如果 类型转换.文本到小数([[1e3]]) != 1000.0 则
            返回 83
        结束 如果
        如果 类型转换.文本到小数([[.5]]) != 0.5 则
            返回 84
        结束 如果
        如果 类型转换.文本到小数([[5.]]) != 5.0 则
            返回 85
        结束 如果
        如果 类型转换.文本到小数([[  +2.25x]]) != 2.25 则
            返回 86
        结束 如果
        如果 类型转换.文本到小数([[abc]]) != 0.0 则
            返回 87
        结束 如果
        如果 类型转换.文本到小数([[-1.5e-2]]) > -0.0149 或 类型转换.文本到小数([[-1.5e-2]]) < -0.0151 则
            返回 88
        结束 如果
        如果 类型转换.小数到文本(类型转换.文本到小数([[1e400]])) != [[Infinity]] 则
            返回 89
        结束 如果
        如果 类型转换.小数到文本(类型转换.文本到小数([[-inf]])) != [[-Infinity]] 则
            返回 90
        结束 如果
        如果 类型转换.小数到文本(类型转换.文本到小数([[nan]])) != [[NaN]] 则
            返回 91
        结束 如果
        变量 文本小数 : 文本 = [[0.125]]
        如果 文本小数.到小数() != 0.125 则
            返回 92
        结束 如果
        // 杂类操作 赋值/自增/自减
        变量 n : 整数 = 10
        杂类操作.赋值(n, 42)
        如果 n != 42 则
            返回 93
        结束 如果
        杂类操作.自增(n)
        杂类操作.自增(n, 7)
        杂类操作.自减(n)
        杂类操作.自减(n, 9)
        如果 n != 40 则
            返回 94
        结束 如果
        变量 d : 小数 = 1.5
        杂类操作.自增(d, 0.25)
        如果 d != 1.75 则
            返回 95
        结束 如果
        变量 s : 文本 = [[旧]]
        杂类操作.赋值(s, [[新]])
        如果 s != [[新]] 则
            返回 96
        结束 如果
        变量 a : 整数[] = {1, 2, 3}
        杂类操作.自增(a[1], 10)
        如果 a[1] != 12 则
            返回 97
        结束 如果
        // 控制台.读入(变量) 变体形：stdin 六行
        变量 读文本 : 文本 = [[]]
        控制台.读入(读文本)
        如果 读文本 != [[你好]] 则
            返回 98
        结束 如果
        变量 读整数 : 整数 = 0
        控制台.读入(读整数)
        如果 读整数 != -123 则
            返回 99
        结束 如果
        变量 读长 : 长整数 = 0
        控制台.读入(读长)
        如果 读长 != 1234567890123 则
            返回 100
        结束 如果
        变量 读小数 : 小数 = 0.0
        控制台.读入(读小数)
        如果 读小数 != 2.5 则
            返回 101
        结束 如果
        变量 读逻辑 : 逻辑型 = 假
        控制台.读入(读逻辑)
        如果 读逻辑 == 假 则
            返回 102
        结束 如果
        变量 读字符 : 字符 = 'x'
        控制台.读入(读字符)
        如果 读字符 != 'Q' 则
            返回 103
        结束 如果
        变量 读单 : 单精度小数 = 0.5
        控制台.输出行(读单)
        控制台.输出行([[api3cc-ok]])
        返回 0
    结束 方法
结束 类
EOF
printf '你好\n-123\n1234567890123\n2.5\n真\nQ\n' >"$TMP/api3c.stdin"
API3C_EXPECTED='42|1234567890123|2.5|真|假|A|行尾
7
b=真 bd=0 c=B cd=66 cc=C
0.5
api3cc-ok'
"$BIN" build-t --linux "$TMP/api3c.t" -o "$TMP/api3c" >"$TMP/build-api3c.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api3c"
echo "PASS --linux Android PIE with 控制台变体形/杂类写回/文本到小数 API"
"$BIN" build-t --linux-static "$TMP/api3c.t" -o "$TMP/api3c-static" >"$TMP/build-api3c-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api3c-static"
set +e
out=$(qemu-aarch64 "$TMP/api3c-static" <"$TMP/api3c.stdin" 2>"$TMP/api3c.err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "$API3C_EXPECTED" ] && [ "$(cat "$TMP/api3c.err")" = "9" ] || { echo "FAIL static api3c run: code=$code out=$out err=$(cat "$TMP/api3c.err")"; exit 1; }
echo "PASS --linux-static 控制台变体形/杂类写回/文本到小数 qemu 直跑（stdin 喂读入）"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t \
    stdlib-t-linux/基本类型.t stdlib-t-linux/数据结构.t \
    stdlib-t-linux/多线程.t "$TMP/api3c.t" -o "$TMP/api3c-exec" >"$TMP/build-api3c-exec.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/api3c-exec" <"$TMP/api3c.stdin" 2>"$TMP/api3c-exec.err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "$API3C_EXPECTED" ] && [ "$(cat "$TMP/api3c-exec.err")" = "9" ] || { echo "FAIL explicit api3c run: code=$code out=$out err=$(cat "$TMP/api3c-exec.err")"; exit 1; }
echo "PASS explicit stdlib files 控制台变体形/杂类写回/文本到小数 qemu 直跑"

# 完整协程：@异步方法/等待/延迟任务/任务<T> 状态与错误/取消/
# 任务组（创建/启动/全部完成/取消全部）/独立线程/等待同步调用/
# 文本与小数结果/20 并发任务。顺序码 132465 钉住挂起-恢复次序
# （启动=1 流程首段=3 启动返回=2 恢复=4 计算首段=6 拿到结果=5）；
# 失败传播错误码 7 与错误信息；并发 20x50ms 须远小于串行 1000ms。
# 同一源码三档（--linux 结构、--linux-static qemu、显式库文件
# ET_EXEC qemu）。旧二进制无 Linux 任务运行时，链接期
# undefined td_task_* 失败（old-fail leg 在文件尾）。
cat >"$TMP/api4.t" <<'EOF'
类 启动类
    @静态
    变量 顺序码: 整数
    @静态
    变量 结果值: 整数
    @静态
    变量 累加值: 整数
    @静态
    变量 同步值: 整数
    @静态
    变量 文本值: 文本
    @静态
    变量 小数值: 小数
    @静态
    变量 组完成: 整数
    @静态
    变量 独立值: 整数
    @静态
    变量 并发槽: 整数[]

    @静态
    方法 记录(数字: 整数)
        顺序码 = 顺序码 * 10 + 数字
    结束 方法

    @静态
    @异步方法
    方法 计算(参数: 整数): 整数
        记录(6)
        等待 延迟任务(30)
        返回 参数 + 1
    结束 方法

    @静态
    @异步方法
    方法 流程(): 整数
        记录(3)
        等待 延迟任务(80)
        记录(4)
        变量 值: 整数 = 等待 计算(41)
        记录(5)
        结果值 = 值
        返回 值
    结束 方法

    @静态
    @异步方法
    方法 累加(): 整数
        变量 总和: 整数 = 0
        循环(i, 1, 5)
            变量 值: 整数 = 等待 计算(i)
            总和 = 总和 + 值
        结束 循环
        累加值 = 总和 + 100
        返回 累加值
    结束 方法

    @静态
    方法 同步计算(参数: 整数): 整数
        时间操作.延时(30)
        返回 参数 * 2
    结束 方法

    @静态
    @异步方法
    方法 同步流程(): 整数
        变量 值: 整数 = 等待 同步计算(21)
        同步值 = 值
        返回 值
    结束 方法

    @静态
    @异步方法
    方法 会失败(): 整数
        等待 延迟任务(20)
        失败(7, [[演示失败]])
        返回 0
    结束 方法

    @静态
    @异步方法
    方法 等待失败(): 整数
        变量 值: 整数 = 等待 会失败()
        记录(9)
        返回 值
    结束 方法

    @静态
    @异步方法
    方法 长延迟(): 整数
        等待 延迟任务(5000)
        返回 1
    结束 方法

    @静态
    @异步方法
    方法 文本流程(): 文本
        等待 延迟任务(10)
        返回 [[协程文本]]
    结束 方法

    @静态
    @异步方法
    方法 小数流程(): 小数
        等待 延迟任务(0)
        返回 2.5
    结束 方法

    @静态
    @异步方法
    方法 取文本小数()
        变量 文本: 文本 = 等待 文本流程()
        文本值 = 文本
        变量 小数: 小数 = 等待 小数流程()
        小数值 = 小数
    结束 方法

    @静态
    @异步方法
    方法 等待组(组: 任务组)
        等待 组.全部完成()
        组完成 = 1
    结束 方法

    @静态
    @异步方法(独立线程=真)
    方法 独立流程(): 整数
        等待 延迟任务(20)
        独立值 = 77
        返回 77
    结束 方法

    @静态
    @异步方法
    方法 并发任务(编号: 整数)
        等待 延迟任务(50)
        并发槽[编号] = 编号 + 1
    结束 方法

    @静态
    方法 等待完成(任务对象: 任务<整数>): 逻辑型
        变量 次数: 整数 = 0
        循环(任务对象.是否完成 == 假 且 次数 < 1000)
            时间操作.延时(5)
            次数 = 次数 + 1
        结束 循环
        返回 任务对象.是否完成
    结束 方法

    @静态
    方法 启动方法(): 整数
        记录(1)
        变量 任务对象: 任务<整数> = 流程()
        记录(2)
        如果 等待完成(任务对象) == 假 则
            返回 61
        结束 如果
        如果 顺序码 != 132465 则
            控制台.输出行([[顺序码=]] + 类型转换.整数到文本(顺序码))
            返回 62
        结束 如果
        如果 结果值 != 42 或 任务对象.是否成功 == 假 则
            返回 63
        结束 如果
        变量 累加任务: 任务<整数> = 累加()
        如果 等待完成(累加任务) == 假 或 累加值 != 114 则
            返回 64
        结束 如果
        变量 同步任务: 任务<整数> = 同步流程()
        如果 等待完成(同步任务) == 假 或 同步值 != 42 则
            返回 65
        结束 如果
        变量 失败任务: 任务<整数> = 等待失败()
        如果 等待完成(失败任务) == 假 则
            返回 66
        结束 如果
        如果 失败任务.是否成功 或 失败任务.错误码 != 7 或 失败任务.错误信息 != [[演示失败]] 则
            控制台.输出行([[失败码=]] + 类型转换.整数到文本(失败任务.错误码) + [[ 信息=]] + 失败任务.错误信息)
            返回 67
        结束 如果
        变量 取消任务: 任务<整数> = 长延迟()
        如果 取消任务.取消() == 假 则
            返回 68
        结束 如果
        如果 取消任务.是否完成 == 假 或 取消任务.是否取消 == 假 或 取消任务.错误码 != -1 则
            返回 69
        结束 如果
        变量 文本任务: 任务<空> = 取文本小数()
        变量 次数: 整数 = 0
        循环(文本任务.是否完成 == 假 且 次数 < 1000)
            时间操作.延时(5)
            次数 = 次数 + 1
        结束 循环
        如果 文本值 != [[协程文本]] 或 小数值 != 2.5 则
            返回 70
        结束 如果
        变量 组: 任务组 = 创建 任务组
        变量 组任务一: 任务<整数> = 计算(1)
        变量 组任务二: 任务<整数> = 计算(2)
        组.启动(组任务一)
        组.启动(组任务二)
        变量 等组任务: 任务<空> = 等待组(组)
        次数 = 0
        循环(等组任务.是否完成 == 假 且 次数 < 1000)
            时间操作.延时(5)
            次数 = 次数 + 1
        结束 循环
        如果 组完成 != 1 则
            返回 71
        结束 如果
        变量 取消组: 任务组 = 创建 任务组
        变量 长一: 任务<整数> = 长延迟()
        变量 长二: 任务<整数> = 长延迟()
        取消组.启动(长一)
        取消组.启动(长二)
        取消组.取消全部()
        如果 长一.是否取消 == 假 或 长二.是否取消 == 假 则
            返回 72
        结束 如果
        变量 独立任务: 任务<整数> = 独立流程()
        如果 等待完成(独立任务) == 假 或 独立值 != 77 则
            返回 73
        结束 如果
        并发槽 = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
        变量 并发组: 任务组 = 创建 任务组
        变量 开始: 长整数 = 时间操作.取当前时间戳()
        循环(i, 0, 20)
            变量 子任务: 任务<空> = 并发任务(i)
            并发组.启动(子任务)
        结束 循环
        变量 并发等组: 任务<空> = 等待组(并发组)
        次数 = 0
        循环(并发等组.是否完成 == 假 且 次数 < 1000)
            时间操作.延时(5)
            次数 = 次数 + 1
        结束 循环
        变量 耗时: 长整数 = 时间操作.取当前时间戳() - 开始
        如果 耗时 > 800 则
            控制台.输出行([[并发耗时=]] + 类型转换.长整数到文本(耗时))
            返回 74
        结束 如果
        循环(i, 0, 20)
            如果 并发槽[i] != i + 1 则
                返回 75
            结束 如果
        结束 循环
        控制台.输出行([[CORO-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/api4.t" -o "$TMP/api4" >"$TMP/build-api4.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/api4"
echo "PASS --linux Android PIE with 协程"
"$BIN" build-t --linux-static "$TMP/api4.t" -o "$TMP/api4-static" >"$TMP/build-api4-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/api4-static"
set +e
out=$(timeout 20 qemu-aarch64 "$TMP/api4-static" 2>"$TMP/api4.err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "CORO-OK" ] || { echo "FAIL static api4 run: code=$code out=$out err=$(cat "$TMP/api4.err")"; exit 1; }
echo "PASS --linux-static 完整协程 qemu 直跑"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/时间操作.t stdlib-t-linux/工具类.t \
    stdlib-t-linux/基本类型.t stdlib-t-linux/数据结构.t \
    stdlib-t-linux/多线程.t "$TMP/api4.t" -o "$TMP/api4-exec" >"$TMP/build-api4-exec.log" 2>&1
set +e
out=$(timeout 20 qemu-aarch64 "$TMP/api4-exec" 2>"$TMP/api4-exec.err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "CORO-OK" ] || { echo "FAIL explicit api4 run: code=$code out=$out err=$(cat "$TMP/api4-exec.err")"; exit 1; }
echo "PASS explicit stdlib files 完整协程 qemu 直跑"
# 嵌入运行时与 canonical 文件同步（src/aster.cpp 内嵌副本）。
python3 - <<'PYEOF'
import pathlib, sys
cpp = pathlib.Path("src/aster.cpp").read_text()
ast = pathlib.Path("src/runtime/td_runtime_linux.ast").read_text()
start = cpp.index('R"LXRT(') + len('R"LXRT(')
end = cpp.index(')LXRT"', start)
if cpp[start:end] != ast:
    print("FAIL embedded Linux task runtime differs from src/runtime/td_runtime_linux.ast")
    sys.exit(1)
print("PASS embedded Linux task runtime in sync")
PYEOF

# 绳包副本形态：项目 绳包/Linux基本库/源代码/ 十文件，入口在
# 子目录、cwd 在别处时从入口文件目录向上发现；显式传齐十文件
# 不重复带入；显式只传控制台.t 时从同目录补齐其余；旧七文件
# 绳包与缺文件绳包 fail-closed 点名（不回退到编译器
# stdlib-t-linux/）。
case "$BIN" in /*) BIN_ABS=$BIN ;; *) BIN_ABS=$ROOT/$BIN ;; esac
mkdir -p "$TMP/proj/绳包/Linux基本库/源代码" "$TMP/proj/src"
cp stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t stdlib-t-linux/时间操作.t \
   stdlib-t-linux/工具类.t stdlib-t-linux/基本类型.t \
   stdlib-t-linux/数据结构.t stdlib-t-linux/多线程.t \
   stdlib-t-linux/系统操作.t stdlib-t-linux/网络操作.t \
   stdlib-t-linux/动态库.t \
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
    "$ROPE/工具类.t" "$ROPE/基本类型.t" "$ROPE/数据结构.t" \
    "$ROPE/多线程.t" "$ROPE/系统操作.t" "$ROPE/网络操作.t" \
    "$ROPE/动态库.t" \
    "$TMP/proj/src/main.t" -o "$TMP/proj/hello2") >"$TMP/build-rope2.log" 2>&1 \
  || { cat "$TMP/build-rope2.log"; echo "FAIL explicit rope files build (duplicated?)"; exit 1; }
out=$(qemu-aarch64 "$TMP/proj/hello2")
[ "$out" = "绳包:42" ] || { echo "FAIL explicit rope run: $out"; exit 1; }
echo "PASS 显式传绳包十文件不重复带入"
(cd "$TMP" && "$BIN_ABS" build-t --linux-static \
    "$ROPE/控制台.t" "$TMP/proj/src/main.t" -o "$TMP/proj/hello3") >"$TMP/build-rope3.log" 2>&1 \
  || { cat "$TMP/build-rope3.log"; echo "FAIL explicit partial rope build"; exit 1; }
out=$(qemu-aarch64 "$TMP/proj/hello3")
[ "$out" = "绳包:42" ] || { echo "FAIL explicit partial rope run: $out"; exit 1; }
echo "PASS 显式传部分绳包文件从同目录补齐"
# 旧七文件绳包（缺系统操作/网络操作/动态库）fail-closed 点名。
rm "$ROPE/系统操作.t" "$ROPE/网络操作.t" "$ROPE/动态库.t"
if (cd "$TMP" && "$BIN_ABS" build-t --linux-static "$TMP/proj/src/main.t" -o "$TMP/proj/hello-old7") >"$TMP/build-rope-old7.log" 2>&1; then
    echo "FAIL old seven-file rope library unexpectedly builds"
    exit 1
fi
grep -q "系统操作.t" "$TMP/build-rope-old7.log" || { echo "FAIL old-rope error does not name 系统操作.t"; cat "$TMP/build-rope-old7.log"; exit 1; }
echo "PASS 旧七文件绳包 fail-closed 点名 系统操作.t"
cp stdlib-t-linux/系统操作.t stdlib-t-linux/网络操作.t \
   stdlib-t-linux/动态库.t "$ROPE/"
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
grep -q "数据结构.t" "$TMP/help.log" || { echo "FAIL help text lacks 数据结构.t"; exit 1; }
grep -q "多线程.t" "$TMP/help.log" || { echo "FAIL help text lacks 多线程.t"; exit 1; }
grep -q "系统操作.t" "$TMP/help.log" || { echo "FAIL help text lacks 系统操作.t"; exit 1; }
grep -q "网络操作.t" "$TMP/help.log" || { echo "FAIL help text lacks 网络操作.t"; exit 1; }
grep -q "动态库.t" "$TMP/help.log" || { echo "FAIL help text lacks 动态库.t"; exit 1; }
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
    mkdir "$TMP/run3a-old"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api3a.t" -o "$TMP/api3a-old" >"$TMP/old-api3a.log" 2>&1 \
       && out=$(cd "$TMP/run3a-old" && qemu-aarch64 "$TMP/api3a-old" 2>/dev/null) \
       && [ "$out" = "API3-OK" ]; then
        echo "FAIL old binary unexpectedly passes api3a check"
        exit 1
    fi
    echo "PASS old binary fails api3a check (old-fail/new-pass)"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api3b.t" -o "$TMP/api3b-old" >"$TMP/old-api3b.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api3b-old" 2>/dev/null) \
       && [ "$out" = "SCALAR-OK" ]; then
        echo "FAIL old binary unexpectedly passes api3b check"
        exit 1
    fi
    echo "PASS old binary fails api3b check (old-fail/new-pass)"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api3c.t" -o "$TMP/api3c-old" >"$TMP/old-api3c.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api3c-old" <"$TMP/api3c.stdin" 2>/dev/null) \
       && [ "$out" = "$API3C_EXPECTED" ]; then
        echo "FAIL old binary unexpectedly passes api3c check"
        exit 1
    fi
    echo "PASS old binary fails api3c check (old-fail/new-pass)"
    if "$ASTER_OLD" build-t --linux-static "$TMP/api4.t" -o "$TMP/api4-old" >"$TMP/old-api4.log" 2>&1 \
       && out=$(timeout 20 qemu-aarch64 "$TMP/api4-old" 2>/dev/null) \
       && [ "$out" = "CORO-OK" ]; then
        echo "FAIL old binary unexpectedly passes api4 coroutine check"
        exit 1
    fi
    echo "PASS old binary fails api4 coroutine check (old-fail/new-pass)"
fi
# Branch-baseline old binary: it already passes the PIE/api/api2
# legs above, so ASTER_OLD (pre-Linux-PIE) cannot be used for the
# api3a/api3b/api3c old-fail legs. ASTER_OLD_API3 names a
# baseline binary that must fail api3a/api3b/api3c while the
# new binary passes them.
if [ -z "${ASTER_OLD:-}" ] && [ -n "${ASTER_OLD_API3:-}" ]; then
    mkdir "$TMP/run3a-old"
    if "$ASTER_OLD_API3" build-t --linux-static "$TMP/api3a.t" -o "$TMP/api3a-old" >"$TMP/old-api3a.log" 2>&1 \
       && out=$(cd "$TMP/run3a-old" && qemu-aarch64 "$TMP/api3a-old" 2>/dev/null) \
       && [ "$out" = "API3-OK" ]; then
        echo "FAIL baseline old binary unexpectedly passes api3a check"
        exit 1
    fi
    echo "PASS baseline old binary fails api3a check (old-fail/new-pass)"
    if "$ASTER_OLD_API3" build-t --linux-static "$TMP/api3b.t" -o "$TMP/api3b-old" >"$TMP/old-api3b.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api3b-old" 2>/dev/null) \
       && [ "$out" = "SCALAR-OK" ]; then
        echo "FAIL baseline old binary unexpectedly passes api3b check"
        exit 1
    fi
    echo "PASS baseline old binary fails api3b check (old-fail/new-pass)"
    if "$ASTER_OLD_API3" build-t --linux-static "$TMP/api3c.t" -o "$TMP/api3c-old" >"$TMP/old-api3c.log" 2>&1 \
       && out=$(qemu-aarch64 "$TMP/api3c-old" <"$TMP/api3c.stdin" 2>/dev/null) \
       && [ "$out" = "$API3C_EXPECTED" ]; then
        echo "FAIL baseline old binary unexpectedly passes api3c check"
        exit 1
    fi
    echo "PASS baseline old binary fails api3c check (old-fail/new-pass)"
    if "$ASTER_OLD_API3" build-t --linux-static "$TMP/api4.t" -o "$TMP/api4-old" >"$TMP/old-api4.log" 2>&1 \
       && out=$(timeout 20 qemu-aarch64 "$TMP/api4-old" 2>/dev/null) \
       && [ "$out" = "CORO-OK" ]; then
        echo "FAIL baseline old binary unexpectedly passes api4 coroutine check"
        exit 1
    fi
    echo "PASS baseline old binary fails api4 coroutine check (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux"
