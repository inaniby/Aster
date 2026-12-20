#!/bin/sh
# Linux 基本库 系统操作 check: 命令行参数 / 环境变量 (含存在性
# 与多线程并发) / 进程 (shell 形 + argv 形执行程序/PATH 查找) /
# 目录遍历 (排序快照 64 槽 LRU) / 信号处理回调 + 备用信号栈
# (栈溢出主/子线程/注册前线程/恢复池/等待池/独立线程) /
# 文本+标量拼接 (stdlib-t-linux/系统操作.t
# + 文件操作.t 目录条目 + 网络操作.t 信号).
# The probe self-checks every API and answers distinct exit codes
# per failure; it runs under qemu-aarch64 as a --linux-static
# static PIE (--linux-static auto-prepends the ten-file library,
# 系统操作.t included) and in explicit-stdlib ET_EXEC form. A hello without the new APIs must
# not grow: text stays pruned, and with ASTER_OLD set the hello
# bytes and the old binary's failure on the probe are both
# asserted (old-fail leg).
# Usage: sh tools/check-t-linux-sys.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux-sys.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
BIN=$(CDPATH= cd -- "$(dirname -- "$BIN")" && pwd)/$(basename -- "$BIN")

mkdir -p "$TMP/sys-probe-dir/子目录"
printf 'x' >"$TMP/sys-probe-dir/甲.txt"
printf 'y' >"$TMP/sys-probe-dir/乙.txt"
# 排序快照探针目录：按 b/a/c 顺序创建，排序后应为 a/b/c。
mkdir -p "$TMP/sys-probe-dir2"
printf 'b' >"$TMP/sys-probe-dir2/b.txt"
printf 'a' >"$TMP/sys-probe-dir2/a.txt"
printf 'c' >"$TMP/sys-probe-dir2/c.txt"

cat >"$TMP/probe.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        // 命令行：程序名 + alpha + 参数二 + 3
        如果 命令行.取参数个数() != 4 则
            返回 11
        结束 如果
        如果 命令行.取参数(0) == "" 则
            返回 12
        结束 如果
        如果 命令行.取参数(1) != [[alpha]] 则
            返回 13
        结束 如果
        如果 命令行.取参数(2) != [[参数二]] 则
            返回 14
        结束 如果
        如果 命令行.取参数(3) != [[3]] 则
            返回 15
        结束 如果
        如果 命令行.取参数(4) != "" 则
            返回 16
        结束 如果
        如果 命令行.取参数(-1) != "" 则
            返回 17
        结束 如果
        // 环境：初始值 / 设置 / 覆盖 / 删除 / 非法名
        如果 环境.取环境变量([[ASTER_SYS_PROBE]]) != [[初始值]] 则
            返回 21
        结束 如果
        如果 环境.取环境变量([[ASTER_SYS_ABSENT]]) != "" 则
            返回 22
        结束 如果
        如果 环境.设置环境变量([[ASTER_SYS_NEW]], [[新值]]) == 假 则
            返回 23
        结束 如果
        如果 环境.取环境变量([[ASTER_SYS_NEW]]) != [[新值]] 则
            返回 24
        结束 如果
        如果 环境.设置环境变量([[ASTER_SYS_NEW]], [[覆盖值]]) == 假 则
            返回 25
        结束 如果
        如果 环境.取环境变量([[ASTER_SYS_NEW]]) != [[覆盖值]] 则
            返回 26
        结束 如果
        如果 环境.设置环境变量([[A=B]], [[x]]) 则
            返回 27
        结束 如果
        如果 环境.设置环境变量("", [[x]]) 则
            返回 28
        结束 如果
        // 进程号
        如果 进程.取进程号() <= 0 则
            返回 31
        结束 如果
        如果 进程.取父进程号() <= 0 则
            返回 32
        结束 如果
        如果 进程.取进程号() == 进程.取父进程号() 则
            返回 33
        结束 如果
        // 执行命令：输出 / 退出码 / 信号 / 环境继承
        如果 进程.执行命令([[echo 子进程输出]]) != 0 则
            返回 41
        结束 如果
        如果 进程.执行命令([[exit 3]]) != 3 则
            返回 42
        结束 如果
        如果 进程.执行命令([[kill -TERM $$]]) != 143 则
            返回 43
        结束 如果
        如果 进程.执行命令([[test "$ASTER_SYS_PROBE" = '初始值']]) != 0 则
            返回 44
        结束 如果
        如果 进程.执行命令([[test "$ASTER_SYS_NEW" = '覆盖值']]) != 0 则
            返回 45
        结束 如果
        如果 环境.删除环境变量([[ASTER_SYS_NEW]]) == 假 则
            返回 46
        结束 如果
        如果 环境.取环境变量([[ASTER_SYS_NEW]]) != "" 则
            返回 47
        结束 如果
        如果 环境.删除环境变量([[ASTER_SYS_NEW]]) 则
            返回 48
        结束 如果
        如果 进程.执行命令([[test -z "$ASTER_SYS_NEW"]]) != 0 则
            返回 49
        结束 如果
        // 目录遍历
        如果 文件操作.取目录条目个数([[sys-probe-dir]]) != 3 则
            返回 51
        结束 如果
        变量 找到甲 : 逻辑型 = 假
        变量 找到乙 : 逻辑型 = 假
        变量 找到子 : 逻辑型 = 假
        变量 i : 整数 = 0
        循环(i < 3)
            变量 条目 : 文本 = 文件操作.取目录条目([[sys-probe-dir]], i)
            如果 条目 == [[甲.txt]] 则
                找到甲 = 真
            结束 如果
            如果 条目 == [[乙.txt]] 则
                找到乙 = 真
            结束 如果
            如果 条目 == [[子目录]] 则
                找到子 = 真
            结束 如果
            i = i + 1
        结束 循环
        如果 找到甲 == 假 则
            返回 52
        结束 如果
        如果 找到乙 == 假 则
            返回 53
        结束 如果
        如果 找到子 == 假 则
            返回 54
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir]], 3) != "" 则
            返回 55
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir]], -1) != "" 则
            返回 56
        结束 如果
        如果 文件操作.取目录条目个数([[不存在的目录]]) != -1 则
            返回 57
        结束 如果
        如果 文件操作.取目录条目([[不存在的目录]], 0) != "" 则
            返回 58
        结束 如果
        如果 文件操作.是否为普通文件([[sys-probe-dir/甲.txt]]) == 假 则
            返回 61
        结束 如果
        如果 文件操作.是否为普通文件([[sys-probe-dir/子目录]]) 则
            返回 62
        结束 如果
        如果 文件操作.是否为普通文件([[不存在的文件]]) 则
            返回 63
        结束 如果
        如果 文件操作.是否为目录([[sys-probe-dir/子目录]]) == 假 则
            返回 64
        结束 如果
        // 环境存在性：初始存在 / 不存在 / 空值存在
        如果 环境.环境变量是否存在([[ASTER_SYS_PROBE]]) == 假 则
            返回 81
        结束 如果
        如果 环境.环境变量是否存在([[ASTER_SYS_ABSENT]]) 则
            返回 82
        结束 如果
        如果 环境.设置环境变量([[ASTER_SYS_EMPTY]], "") == 假 则
            返回 83
        结束 如果
        如果 环境.环境变量是否存在([[ASTER_SYS_EMPTY]]) == 假 则
            返回 84
        结束 如果
        如果 环境.取环境变量([[ASTER_SYS_EMPTY]]) != "" 则
            返回 85
        结束 如果
        如果 环境.删除环境变量([[ASTER_SYS_EMPTY]]) == 假 则
            返回 86
        结束 如果
        如果 环境.环境变量是否存在([[ASTER_SYS_EMPTY]]) 则
            返回 87
        结束 如果
        如果 环境.环境变量是否存在([[A=B]]) 则
            返回 88
        结束 如果
        // 执行程序 argv 形：含空格参数原样传递 / 路径形 /
        // PATH 查找 / 找不到 127 / 空程序 -1 / 环境继承
        变量 参数 : 文本参数表 = 创建 文本参数表
        参数.添加成员([[甲 乙]])
        如果 参数.长度 != 1 或 参数.取成员(0) != [[甲 乙]] 则
            返回 91
        结束 如果
        如果 进程.执行程序([[echo]], 参数) != 0 则
            返回 92
        结束 如果
        变量 shell参数 : 文本参数表 = 创建 文本参数表
        shell参数.添加成员([[-c]])
        shell参数.添加成员([[test "$ASTER_SYS_PROBE" = '初始值' && exit 5]])
        如果 进程.执行程序([[/bin/sh]], shell参数) != 5 则
            返回 93
        结束 如果
        变量 空参数 : 文本参数表 = 创建 文本参数表
        如果 进程.执行程序([[true]], 空参数) != 0 则
            返回 94
        结束 如果
        如果 进程.执行程序([[不存在的程序xyz]], 空参数) != 127 则
            返回 95
        结束 如果
        如果 进程.执行程序([[/不存在的目录/程序]], 空参数) != 127 则
            返回 96
        结束 如果
        如果 进程.执行程序("", 空参数) != -1 则
            返回 97
        结束 如果
        // 目录排序快照：个数建立快照，条目按字节序且与个数
        // 一致；快照后新增文件不反映，直到下一次取个数重扫
        如果 文件操作.取目录条目个数([[sys-probe-dir2]]) != 3 则
            返回 101
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir2]], 0) != [[a.txt]] 则
            返回 102
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir2]], 1) != [[b.txt]] 则
            返回 103
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir2]], 2) != [[c.txt]] 则
            返回 104
        结束 如果
        如果 文件操作.写出文本文件([[sys-probe-dir2/d.txt]], [[x]]) == 假 则
            返回 105
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir2]], 3) != "" 则
            返回 106
        结束 如果
        如果 文件操作.取目录条目个数([[sys-probe-dir2]]) != 4 则
            返回 107
        结束 如果
        如果 文件操作.取目录条目([[sys-probe-dir2]], 3) != [[d.txt]] 则
            返回 108
        结束 如果
        控制台.输出行([[SYS-PROBE-OK]])
        返回 0
    结束 方法
结束 类
EOF

run_probe() {
    # $1 = binary path; runs in $TMP with args + initial env.
    set +e
    out=$(cd "$TMP" && ASTER_SYS_PROBE=初始值 qemu-aarch64 "$1" alpha 参数二 3)
    code=$?
    set -e
    [ "$code" = 0 ] || { echo "FAIL probe exit code: $code"; exit 1; }
    case "$out" in
        *子进程输出*"甲 乙"*SYS-PROBE-OK*) ;;
        *) echo "FAIL probe stdout: $out"; exit 1 ;;
    esac
}

# --linux-static 静态 PIE：库清单自动带入 系统操作.t，qemu 直跑。
"$BIN" build-t --linux-static "$TMP/probe.t" \
    -o "$TMP/probe-static" >"$TMP/build-static.log" 2>&1
run_probe "$TMP/probe-static"
echo "PASS 系统操作 --linux-static qemu (参数/环境/进程/目录)"
# 执行命令 shell 回退：产物须带 /system/bin/sh（Android 无
# /bin/sh）；主机 qemu 只能走 /bin/sh，结构断言兜底，真机验
# 回退实跑。
grep -aq '/system/bin/sh' "$TMP/probe-static" || { echo "FAIL exec fallback /system/bin/sh missing"; exit 1; }
echo "PASS 执行命令带 /system/bin/sh 回退 (结构断言)"

# 显式库文件 ET_EXEC 形同源码再跑一遍（探针会往 dir2 写
# d.txt 验快照，先清掉恢复三条目初态）。
rm -f "$TMP/sys-probe-dir2/d.txt"
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/文件操作.t \
    stdlib-t-linux/系统操作.t "$TMP/probe.t" \
    -o "$TMP/probe-exec" >"$TMP/build-exec.log" 2>&1
run_probe "$TMP/probe-exec"
echo "PASS 系统操作 explicit-stdlib ET_EXEC qemu"

# 进程.退出：退出码直达，退出后代码不执行。
cat >"$TMP/exit.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        控制台.输出行([[退出前]])
        进程.退出(42)
        控制台.输出行([[退出后]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/exit.t" \
    -o "$TMP/exit-probe" >"$TMP/build-exit.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/exit-probe")
code=$?
set -e
[ "$code" = 42 ] || { echo "FAIL 进程.退出 exit code: $code"; exit 1; }
[ "$out" = "退出前" ] || { echo "FAIL 进程.退出 stdout: $out"; exit 1; }
echo "PASS 进程.退出(42)"

# 线程事件里读环境变量：setter 可达性判定须穿过事件覆写
# 路径（入口 -> 线程.启动 -> 被启动），否则初始环境没人灌入。
cat >"$TMP/thread-env.t" <<'EOF'
类 我的线程 : 线程
    事件 被启动()
        如果 环境.取环境变量([[ASTER_LF_THREAD]]) == [[线程值]] 则
            控制台.输出行([[THREAD-ENV-OK]])
        否则
            控制台.输出行([[THREAD-ENV-FAIL]])
        结束 如果
    结束 事件
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 t : 我的线程 = 创建 我的线程
        t.启动()
        时间操作.延时(300)
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/thread-env.t" \
    -o "$TMP/thread-env" >"$TMP/build-thread-env.log" 2>&1
out=$(ASTER_LF_THREAD=线程值 qemu-aarch64 "$TMP/thread-env")
[ "$out" = "THREAD-ENV-OK" ] || { echo "FAIL thread env: $out"; exit 1; }
echo "PASS 线程事件读环境变量 (setter 可达性穿事件路径)"

# 信号处理回调：注册事件形 + 方法形处理器，自发信号触发后
# 进程继续；原子计数与回调字段双判据；忽略后计数停增。
cat >"$TMP/signal.t" <<'EOF'
类 计数处理器 : 信号处理器
    变量 次数 : 整数
    变量 记录信号号 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        记录信号号 = 信号号
    结束 事件
结束 类
类 方法处理器 : 信号处理器
    变量 次数 : 整数
    方法 被触发(信号号 : 整数)
        次数 = 次数 + 1
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 处理器 : 计数处理器 = 创建 计数处理器
        如果 信号.注册处理(信号.用户信号1, 处理器) == 假 则
            返回 11
        结束 如果
        如果 信号.取触发次数(信号.用户信号1) != 0 则
            返回 12
        结束 如果
        如果 信号.发送信号(信号.取当前进程号(), 信号.用户信号1) == 假 则
            返回 13
        结束 如果
        变量 轮询 : 整数 = 0
        循环(轮询 < 200)
            如果 处理器.次数 >= 1 则
                退出循环
            结束 如果
            时间操作.延时(10)
            轮询 = 轮询 + 1
        结束 循环
        如果 处理器.次数 != 1 则
            返回 14
        结束 如果
        如果 处理器.记录信号号 != 信号.用户信号1 则
            返回 15
        结束 如果
        如果 信号.取触发次数(信号.用户信号1) != 1 则
            返回 16
        结束 如果
        如果 信号.发送信号(信号.取当前进程号(), 信号.用户信号1) == 假 则
            返回 17
        结束 如果
        轮询 = 0
        循环(轮询 < 200)
            如果 处理器.次数 >= 2 则
                退出循环
            结束 如果
            时间操作.延时(10)
            轮询 = 轮询 + 1
        结束 循环
        如果 处理器.次数 != 2 或 信号.取触发次数(信号.用户信号1) != 2 则
            返回 18
        结束 如果
        // 方法覆写形 + 未注册计数 + 非法信号号
        变量 方法形 : 方法处理器 = 创建 方法处理器
        如果 信号.取触发次数(信号.用户信号2) != 0 则
            返回 21
        结束 如果
        如果 信号.注册处理(信号.用户信号2, 方法形) == 假 则
            返回 22
        结束 如果
        如果 信号.发送信号(信号.取当前进程号(), 信号.用户信号2) == 假 则
            返回 23
        结束 如果
        轮询 = 0
        循环(轮询 < 200)
            如果 方法形.次数 >= 1 则
                退出循环
            结束 如果
            时间操作.延时(10)
            轮询 = 轮询 + 1
        结束 循环
        如果 方法形.次数 != 1 或 信号.取触发次数(信号.用户信号2) != 1 则
            返回 24
        结束 如果
        如果 信号.注册处理(9, 处理器) 则
            返回 25
        结束 如果
        如果 信号.取触发次数(99) != -1 则
            返回 26
        结束 如果
        // 忽略后回调不再触发、计数停增，进程继续
        如果 信号.忽略信号(信号.用户信号1) == 假 则
            返回 31
        结束 如果
        如果 信号.发送信号(信号.取当前进程号(), 信号.用户信号1) == 假 则
            返回 32
        结束 如果
        时间操作.延时(100)
        如果 处理器.次数 != 2 或 信号.取触发次数(信号.用户信号1) != 2 则
            返回 33
        结束 如果
        控制台.输出行([[SIG-CB-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/signal.t" \
    -o "$TMP/signal-probe" >"$TMP/build-signal.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/signal-probe")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SIG-CB-OK" ] || { echo "FAIL signal callback: code=$code out=$out"; exit 1; }
echo "PASS 信号处理回调 (事件形/方法形/计数/忽略后停增) qemu"
# 显式库文件 ET_EXEC 形同源码再跑（网络操作.t + 控制台/时间）。
"$BIN" build-t stdlib-t-linux/控制台.t stdlib-t-linux/时间操作.t \
    stdlib-t-linux/网络操作.t "$TMP/signal.t" \
    -o "$TMP/signal-exec" >"$TMP/build-signal-exec.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/signal-exec")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "SIG-CB-OK" ] || { echo "FAIL signal callback ET_EXEC: code=$code out=$out"; exit 1; }
echo "PASS 信号处理回调 explicit-stdlib ET_EXEC qemu"

# 环境表多线程并发：4 线程各写各的键 200 次并读回校验，
# 主线程核对终值（票据锁保护取/设/存在性）。
cat >"$TMP/env-thread.t" <<'EOF'
类 环境线程 : 线程
    变量 编号 : 整数
    变量 失败 : 整数
    事件 被启动()
        变量 键 : 文本 = [[ASTER_THREAD_]] + 类型转换.整数到文本(编号)
        变量 i : 整数 = 0
        循环(i < 200)
            如果 环境.设置环境变量(键, 类型转换.整数到文本(i)) == 假 则
                失败 = 1
            结束 如果
            如果 环境.环境变量是否存在(键) == 假 则
                失败 = 1
            结束 如果
            如果 环境.取环境变量(键) != 类型转换.整数到文本(i) 则
                失败 = 1
            结束 如果
            i = i + 1
        结束 循环
    结束 事件
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 t0 : 环境线程 = 创建 环境线程
        变量 t1 : 环境线程 = 创建 环境线程
        变量 t2 : 环境线程 = 创建 环境线程
        变量 t3 : 环境线程 = 创建 环境线程
        t0.编号 = 0
        t1.编号 = 1
        t2.编号 = 2
        t3.编号 = 3
        t0.启动()
        t1.启动()
        t2.启动()
        t3.启动()
        // 轮询等四线程写完终值（固定延时在主机高负载下
        // 会误判未完成）；上限 10 秒，超时走下方断言失败。
        变量 轮询次数 : 整数 = 0
        循环(轮询次数 < 100)
            如果 环境.取环境变量([[ASTER_THREAD_0]]) == [[199]] 且 环境.取环境变量([[ASTER_THREAD_1]]) == [[199]] 且 环境.取环境变量([[ASTER_THREAD_2]]) == [[199]] 且 环境.取环境变量([[ASTER_THREAD_3]]) == [[199]] 则
                退出循环
            结束 如果
            时间操作.延时(100)
            轮询次数 = 轮询次数 + 1
        结束 循环
        如果 t0.失败 != 0 或 t1.失败 != 0 或 t2.失败 != 0 或 t3.失败 != 0 则
            返回 41
        结束 如果
        如果 环境.取环境变量([[ASTER_THREAD_0]]) != [[199]] 则
            返回 51
        结束 如果
        如果 环境.取环境变量([[ASTER_THREAD_1]]) != [[199]] 则
            返回 52
        结束 如果
        如果 环境.取环境变量([[ASTER_THREAD_2]]) != [[199]] 则
            返回 53
        结束 如果
        如果 环境.取环境变量([[ASTER_THREAD_3]]) != [[199]] 则
            返回 54
        结束 如果
        控制台.输出行([[ENV-THREAD-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/env-thread.t" \
    -o "$TMP/env-thread" >"$TMP/build-env-thread.log" 2>&1
out=$(qemu-aarch64 "$TMP/env-thread")
[ "$out" = "ENV-THREAD-OK" ] || { echo "FAIL env thread: $out"; exit 1; }
echo "PASS 环境表多线程并发 (4 线程 x 200 次取/设/存在性)"

# PATH 查找边界 + 目录快照扩容排序：PATH 删除走默认路径、
# PATH 指向空目录找不到、空段表示当前目录；40 条目逆序
# 创建，快照扩容后仍全序。
mkdir -p "$TMP/many"
i=39
while [ "$i" -ge 0 ]; do
    printf 'x' >"$TMP/many/f$(printf '%02d' "$i").txt"
    i=$((i - 1))
done
cat >"$TMP/extra.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 空参数 : 文本参数表 = 创建 文本参数表
        环境.删除环境变量([[PATH]])
        如果 环境.环境变量是否存在([[PATH]]) 则
            返回 11
        结束 如果
        如果 进程.执行程序([[true]], 空参数) != 0 则
            返回 12
        结束 如果
        环境.设置环境变量([[PATH]], [[/不存在的目录]])
        如果 进程.执行程序([[true]], 空参数) != 127 则
            返回 13
        结束 如果
        环境.设置环境变量([[PATH]], [[:/usr/bin:/bin:/system/bin]])
        如果 进程.执行程序([[true]], 空参数) != 0 则
            返回 14
        结束 如果
        如果 文件操作.取目录条目个数([[many]]) != 40 则
            返回 21
        结束 如果
        如果 文件操作.取目录条目([[many]], 0) != [[f00.txt]] 则
            返回 22
        结束 如果
        如果 文件操作.取目录条目([[many]], 20) != [[f20.txt]] 则
            返回 23
        结束 如果
        如果 文件操作.取目录条目([[many]], 39) != [[f39.txt]] 则
            返回 24
        结束 如果
        控制台.输出行([[EXTRA-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/extra.t" \
    -o "$TMP/extra-probe" >"$TMP/build-extra.log" 2>&1
out=$(cd "$TMP" && qemu-aarch64 "$TMP/extra-probe")
[ "$out" = "EXTRA-OK" ] || { echo "FAIL path/dir-extra: $out"; exit 1; }
echo "PASS PATH 默认/空段/找不到 + 目录快照 40 条目扩容排序"

# 目录快照多槽：两目录交替取条目互不覆盖，各自与个数
# 一致（快照后新增文件不反映，直到该路径下一次取个数
# 重扫）；9 个目录轮转（64 槽内）条目仍正确，64 槽
# 全保留与第 65 个 LRU 淘汰见下方 dir64 探针。
mkdir -p "$TMP/slot-a" "$TMP/slot-b"
printf 'a' >"$TMP/slot-a/a1.txt"
printf 'b' >"$TMP/slot-b/b1.txt"
i=0
while [ "$i" -lt 9 ]; do
    mkdir -p "$TMP/slot-d$i"
    printf 'x' >"$TMP/slot-d$i/f$i.txt"
    i=$((i + 1))
done
cat >"$TMP/dir-slots.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        如果 文件操作.取目录条目个数([[slot-a]]) != 1 则
            返回 11
        结束 如果
        如果 文件操作.取目录条目个数([[slot-b]]) != 1 则
            返回 12
        结束 如果
        如果 文件操作.写出文本文件([[slot-a/a2.txt]], [[x]]) == 假 则
            返回 13
        结束 如果
        // 交替读两目录：各自读自己的快照，a2 不反映
        如果 文件操作.取目录条目([[slot-a]], 0) != [[a1.txt]] 则
            返回 14
        结束 如果
        如果 文件操作.取目录条目([[slot-b]], 0) != [[b1.txt]] 则
            返回 15
        结束 如果
        如果 文件操作.取目录条目([[slot-a]], 1) != "" 则
            返回 16
        结束 如果
        如果 文件操作.取目录条目([[slot-b]], 1) != "" 则
            返回 17
        结束 如果
        // 取个数重扫刷新该槽，另一槽不受影响
        如果 文件操作.取目录条目个数([[slot-a]]) != 2 则
            返回 18
        结束 如果
        如果 文件操作.取目录条目([[slot-a]], 1) != [[a2.txt]] 则
            返回 19
        结束 如果
        如果 文件操作.取目录条目([[slot-b]], 0) != [[b1.txt]] 则
            返回 20
        结束 如果
        // 9 目录轮转（64 槽内）：条目逐个正确
        变量 i : 整数 = 0
        循环(i < 9)
            如果 文件操作.取目录条目个数([[slot-d]] + 类型转换.整数到文本(i)) != 1 则
                返回 30 + i
            结束 如果
            i = i + 1
        结束 循环
        i = 0
        循环(i < 9)
            如果 文件操作.取目录条目([[slot-d]] + 类型转换.整数到文本(i), 0) != [[f]] + 类型转换.整数到文本(i) + [[.txt]] 则
                返回 40 + i
            结束 如果
            i = i + 1
        结束 循环
        控制台.输出行([[DIR-SLOTS-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/dir-slots.t" \
    -o "$TMP/dir-slots" >"$TMP/build-dir-slots.log" 2>&1
out=$(cd "$TMP" && qemu-aarch64 "$TMP/dir-slots")
[ "$out" = "DIR-SLOTS-OK" ] || { echo "FAIL dir slots: $out"; exit 1; }
echo "PASS 目录快照多槽 (两目录交替/重扫刷新/9 目录轮转)"

# 目录快照 64 槽：64 个目录快照全保留（交替读不覆盖），
# 第 65 个目录按 LRU 淘汰最旧者（刚读过的 e0 已刷新，
# 被淘汰的是 e1），被淘汰者重扫见新文件、保留者仍读
# 旧快照；取个数重扫刷新。旧 8 槽下 e0 早被淘汰，
# 交替读时重扫见 aaa.txt，探针失败（旧败腿见文件尾）。
i=0
while [ "$i" -lt 65 ]; do
    mkdir -p "$TMP/slot-e$i"
    printf 'x' >"$TMP/slot-e$i/f$i.txt"
    i=$((i + 1))
done
cat >"$TMP/dir64.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 i : 整数 = 0
        循环(i < 64)
            如果 文件操作.取目录条目个数([[slot-e]] + 类型转换.整数到文本(i)) != 1 则
                返回 100 + i
            结束 如果
            i = i + 1
        结束 循环
        如果 文件操作.写出文本文件([[slot-e0/aaa.txt]], [[x]]) == 假 则
            返回 11
        结束 如果
        如果 文件操作.写出文本文件([[slot-e63/aaa.txt]], [[x]]) == 假 则
            返回 12
        结束 如果
        // 64 槽全保留：e0/e63 读旧快照，aaa 不反映
        如果 文件操作.取目录条目([[slot-e0]], 0) != [[f0.txt]] 则
            返回 13
        结束 如果
        如果 文件操作.取目录条目([[slot-e0]], 1) != "" 则
            返回 14
        结束 如果
        如果 文件操作.取目录条目([[slot-e63]], 0) != [[f63.txt]] 则
            返回 15
        结束 如果
        // 第 65 个目录淘汰 LRU：e0 刚被读过已刷新，
        // 最旧的是 e1；e1 重扫见新文件，e0 仍旧快照
        如果 文件操作.写出文本文件([[slot-e1/aaa.txt]], [[x]]) == 假 则
            返回 16
        结束 如果
        如果 文件操作.取目录条目个数([[slot-e64]]) != 1 则
            返回 17
        结束 如果
        如果 文件操作.取目录条目([[slot-e1]], 0) != [[aaa.txt]] 则
            返回 18
        结束 如果
        如果 文件操作.取目录条目([[slot-e1]], 1) != [[f1.txt]] 则
            返回 19
        结束 如果
        如果 文件操作.取目录条目([[slot-e0]], 0) != [[f0.txt]] 则
            返回 20
        结束 如果
        // 取个数重扫刷新 e0
        如果 文件操作.取目录条目个数([[slot-e0]]) != 2 则
            返回 21
        结束 如果
        如果 文件操作.取目录条目([[slot-e0]], 0) != [[aaa.txt]] 则
            返回 22
        结束 如果
        控制台.输出行([[DIR64-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/dir64.t" \
    -o "$TMP/dir64" >"$TMP/build-dir64.log" 2>&1
out=$(cd "$TMP" && qemu-aarch64 "$TMP/dir64")
[ "$out" = "DIR64-OK" ] || { echo "FAIL dir64: $out"; exit 1; }
echo "PASS 目录快照 64 槽 (64 目录全保留/第 65 个 LRU 淘汰/重扫刷新)"

# 文本+标量拼接：整数/长整数/小数/单精度小数/逻辑型/
# 字符先转文本再拼接（反序同），标量赋文本变量同路。
# 此前整数位当文本指针段错误，逻辑型/小数编译被拒。
cat >"$TMP/concat.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 文 : 文本 = [[值=]]
        变量 整数值 : 整数 = -42
        变量 长值 : 长整数 = 1234567890123
        变量 小数值 : 小数 = 1.5
        变量 单值 : 单精度小数 = 2.5
        变量 逻辑值 : 逻辑型 = 真
        变量 假值 : 逻辑型 = 假
        变量 字符值 : 字符 = '甲'
        控制台.输出行(文 + 整数值)
        控制台.输出行(文 + 长值)
        控制台.输出行(文 + 小数值)
        控制台.输出行(文 + 单值)
        控制台.输出行(文 + 逻辑值)
        控制台.输出行(文 + 假值)
        控制台.输出行(文 + 字符值)
        控制台.输出行(整数值 + [[!]])
        变量 赋值文本 : 文本 = 整数值
        控制台.输出行(赋值文本)
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/concat.t" \
    -o "$TMP/concat-probe" >"$TMP/build-concat.log" 2>&1
out=$(qemu-aarch64 "$TMP/concat-probe")
expected='值=-42
值=1234567890123
值=1.5
值=2.5
值=真
值=假
值=甲
-42!
-42'
[ "$out" = "$expected" ] || { echo "FAIL text+scalar concat: $out"; exit 1; }
echo "PASS 文本+标量拼接 (整数/长整数/小数/单精度/逻辑型/字符/赋值)"

# 备用信号栈：深递归栈溢出 SIGSEGV，处理器在备用栈
# 执行并以约定退出码结束（主线程注册线程 + 注册后
# 启动的子线程各一探针；注册前线程与池线程见下方
# 全覆盖探针）。无备用栈时处理器在耗尽的
# 栈上再 fault，进程被 SIGSEGV 杀死（退出码 139）。
cat >"$TMP/overflow.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(42)
    结束 事件
结束 类
类 启动类
    @静态
    方法 递归(深度 : 整数): 整数
        返回 启动类.递归(深度 + 1) + 深度
    结束 方法
    @静态
    方法 启动方法(): 整数
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 11
        结束 如果
        返回 启动类.递归(0)
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow.t" \
    -o "$TMP/overflow-probe" >"$TMP/build-overflow.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-probe" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 42 ] || { echo "FAIL sigaltstack main-thread overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 主线程栈溢出处理器退出码 42"
cat >"$TMP/overflow-thread.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(43)
    结束 事件
结束 类
类 递归线程 : 线程
    事件 被启动()
        变量 结果 : 整数 = 递归线程.递归(0)
        控制台.输出行([[不应到达]])
    结束 事件
    @静态
    方法 递归(深度 : 整数): 整数
        返回 递归线程.递归(深度 + 1) + 深度
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 11
        结束 如果
        变量 t : 递归线程 = 创建 递归线程
        t.启动()
        时间操作.延时(5000)
        返回 12
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow-thread.t" \
    -o "$TMP/overflow-thread" >"$TMP/build-overflow-thread.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-thread" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 43 ] || { echo "FAIL sigaltstack child-thread overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 子线程栈溢出处理器退出码 43"

# 备用信号栈全覆盖：注册前已启动的本库线程（线程.启动 /
# 协程恢复池 / 等待池，预热先把池线程拉起来再注册）与
# 独立线程恢复线程，栈溢出处理器都在备用栈执行并以
# 约定退出码结束。旧实现按注册先后门控（且协程运行时
# TU 的 lx_spawn 跳板从未发射备用栈序列），这些探针在
# 旧二进制上被 SIGSEGV 杀死（旧败腿见文件尾）。定时器
# 线程不执行用户代码，与池线程同走 lx_spawn 跳板，
# 结构上同覆盖。
cat >"$TMP/overflow-prethread.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(44)
    结束 事件
结束 类
类 递归线程 : 线程
    变量 已启动 : 整数
    变量 放行 : 整数
    事件 被启动()
        已启动 = 1
        循环(放行 == 0)
            时间操作.延时(10)
        结束 循环
        变量 结果 : 整数 = 递归线程.递归(0)
        控制台.输出行([[不应到达]])
    结束 事件
    @静态
    方法 递归(深度 : 整数): 整数
        返回 递归线程.递归(深度 + 1) + 深度
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 t : 递归线程 = 创建 递归线程
        t.启动()
        变量 轮询 : 整数 = 0
        循环(t.已启动 == 0 且 轮询 < 500)
            时间操作.延时(10)
            轮询 = 轮询 + 1
        结束 循环
        如果 t.已启动 == 0 则
            返回 11
        结束 如果
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 12
        结束 如果
        t.放行 = 1
        时间操作.延时(5000)
        返回 13
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow-prethread.t" \
    -o "$TMP/overflow-prethread" >"$TMP/build-overflow-prethread.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-prethread" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 44 ] || { echo "FAIL sigaltstack overflow-prethread overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 注册前启动的子线程栈溢出处理器退出码 44"
cat >"$TMP/overflow-pool.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(45)
    结束 事件
结束 类
类 启动类
    @静态
    方法 递归(深度 : 整数): 整数
        返回 启动类.递归(深度 + 1) + 深度
    结束 方法
    @静态
    @异步方法
    方法 预热(): 整数
        等待 延迟任务(10)
        返回 1
    结束 方法
    @静态
    @异步方法
    方法 溢出流程(): 整数
        等待 延迟任务(10)
        返回 启动类.递归(0)
    结束 方法
    @静态
    方法 启动方法(): 整数
        变量 预热任务 : 任务<整数> = 预热()
        变量 轮询 : 整数 = 0
        循环(预热任务.是否完成 == 假 且 轮询 < 1000)
            时间操作.延时(5)
            轮询 = 轮询 + 1
        结束 循环
        如果 预热任务.是否完成 == 假 则
            返回 11
        结束 如果
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 12
        结束 如果
        变量 任务对象 : 任务<整数> = 溢出流程()
        时间操作.延时(5000)
        返回 13
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow-pool.t" \
    -o "$TMP/overflow-pool" >"$TMP/build-overflow-pool.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-pool" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 45 ] || { echo "FAIL sigaltstack overflow-pool overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 注册前预热的协程恢复池栈溢出处理器退出码 45"
cat >"$TMP/overflow-await.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(46)
    结束 事件
结束 类
类 启动类
    @静态
    方法 同步计算(参数 : 整数): 整数
        返回 参数 * 2
    结束 方法
    @静态
    方法 同步递归(深度 : 整数): 整数
        返回 启动类.同步递归(深度 + 1) + 深度
    结束 方法
    @静态
    @异步方法
    方法 同步预热(): 整数
        变量 值 : 整数 = 等待 同步计算(21)
        返回 值
    结束 方法
    @静态
    @异步方法
    方法 同步溢出(): 整数
        变量 值 : 整数 = 等待 同步递归(0)
        返回 值
    结束 方法
    @静态
    方法 启动方法(): 整数
        变量 预热任务 : 任务<整数> = 同步预热()
        变量 轮询 : 整数 = 0
        循环(预热任务.是否完成 == 假 且 轮询 < 1000)
            时间操作.延时(5)
            轮询 = 轮询 + 1
        结束 循环
        如果 预热任务.是否完成 == 假 则
            返回 11
        结束 如果
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 12
        结束 如果
        变量 任务对象 : 任务<整数> = 同步溢出()
        时间操作.延时(5000)
        返回 13
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow-await.t" \
    -o "$TMP/overflow-await" >"$TMP/build-overflow-await.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-await" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 46 ] || { echo "FAIL sigaltstack overflow-await overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 注册前预热的等待池栈溢出处理器退出码 46"
cat >"$TMP/overflow-dedicated.t" <<'EOF'
类 溢出处理器 : 信号处理器
    变量 次数 : 整数
    事件 被触发(信号号 : 整数)
        次数 = 次数 + 1
        进程.退出(47)
    结束 事件
结束 类
类 启动类
    @静态
    方法 递归(深度 : 整数): 整数
        返回 启动类.递归(深度 + 1) + 深度
    结束 方法
    @静态
    @异步方法(独立线程=真)
    方法 独立溢出(): 整数
        等待 延迟任务(10)
        返回 启动类.递归(0)
    结束 方法
    @静态
    方法 启动方法(): 整数
        变量 处理器 : 溢出处理器 = 创建 溢出处理器
        如果 信号.注册处理(11, 处理器) == 假 则
            返回 11
        结束 如果
        变量 任务对象 : 任务<整数> = 独立溢出()
        时间操作.延时(5000)
        返回 12
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/overflow-dedicated.t" \
    -o "$TMP/overflow-dedicated" >"$TMP/build-overflow-dedicated.log" 2>&1
set +e
qemu-aarch64 "$TMP/overflow-dedicated" >/dev/null 2>&1
code=$?
set -e
[ "$code" = 47 ] || { echo "FAIL sigaltstack overflow-dedicated overflow exit code: $code"; exit 1; }
echo "PASS 备用信号栈 独立线程恢复线程栈溢出处理器退出码 47"

# 无新 API 的 hello 不增大：gc-sections 裁掉全部系统原语，
# text 仍在数 KB 内。
"$BIN" build-t --linux-static examples/t-linux/main.t \
    -o "$TMP/hello" >"$TMP/build-hello.log" 2>&1
hello_text=$(sed -n 's/.*(\([0-9]*\) text bytes.*/\1/p' "$TMP/build-hello.log" | head -1)
[ -n "$hello_text" ] && [ "$hello_text" -lt 4096 ] || { echo "FAIL hello text bytes not pruned: $hello_text"; exit 1; }
out=$(qemu-aarch64 "$TMP/hello")
[ "$out" = "你好，结绳！" ] || { echo "FAIL hello stdout: $out"; exit 1; }
echo "PASS hello 不带系统原语 (text $hello_text B, $(wc -c <"$TMP/hello") B total)"
# --linux 档 hello 同样只比字节（解释器为 Android linker，
# qemu 直跑不了），旧败腿段与旧二进制逐字节比对。
"$BIN" build-t --linux examples/t-linux/main.t \
    -o "$TMP/hello-linux" >"$TMP/build-hello-linux.log" 2>&1
echo "PASS hello --linux 档构建 ($(wc -c <"$TMP/hello-linux") B)"

# 旧败腿：本轮新探针（目录 64 槽/备用栈全覆盖）在旧
# 二进制上必须失败或崩，且旧 hello 两档与新 hello 逐
# 字节一致（无新 API 不增大）。系统/信号/目录多槽/
# 文本拼接/备用栈基础探针是上一轮特性：ASTER_OLD
# 早于该轮时失败（旧败），已含该轮时（如基底
# 323d05e）能编能跑，两者都记录不判失败。
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/文件操作.t stdlib-t-linux/系统操作.t \
        "$TMP/probe.t" -o "$TMP/probe-old" \
        >"$TMP/build-old.log" 2>&1; then
        echo "PASS old binary already builds sys probe (旧已含系统操作)"
    else
        echo "PASS old binary fails sys probe (旧败腿)"
    fi
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/时间操作.t stdlib-t-linux/网络操作.t \
        "$TMP/signal.t" -o "$TMP/signal-old" \
        >"$TMP/build-signal-old.log" 2>&1; then
        echo "PASS old binary already builds signal probe (旧已含信号回调)"
    else
        echo "PASS old binary fails signal probe (旧败腿)"
    fi
    # 目录多槽旧败腿：旧单槽下 slot-a 快照被 slot-b 覆盖，
    # 交替读 a 时重扫看到 a2.txt，探针以非零码失败；
    # 已含多槽的旧二进制（如 8 槽基底）能通过，记录不判。
    rm -f "$TMP/slot-a/a2.txt"
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/工具类.t stdlib-t-linux/文件操作.t \
        "$TMP/dir-slots.t" -o "$TMP/dir-slots-old" \
        >"$TMP/build-dir-slots-old.log" 2>&1; then
        set +e
        (cd "$TMP" && qemu-aarch64 "$TMP/dir-slots-old") \
            >/dev/null 2>&1
        code=$?
        set -e
        if [ "$code" = 0 ]; then
            echo "PASS old binary already passes dir-slots probe (旧已含目录多槽)"
        else
            echo "PASS old binary fails dir-slots probe (旧败腿, exit $code)"
        fi
    else
        echo "PASS old binary fails dir-slots probe build (旧败腿)"
    fi
    # 文本+标量拼接旧败腿：旧二进制或编译拒绝（逻辑型/
    # 小数 cast），或运行段错误；已含该特性的旧二进制
    # 输出期望文本退出 0，记录不判。
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        "$TMP/concat.t" -o "$TMP/concat-old" \
        >"$TMP/build-concat-old.log" 2>&1; then
        set +e
        out=$(qemu-aarch64 "$TMP/concat-old" 2>/dev/null)
        code=$?
        set -e
        if [ "$code" = 0 ] && [ "$out" = "$expected" ]; then
            echo "PASS old binary already passes concat probe (旧已含文本拼接)"
        else
            echo "PASS old binary fails concat probe run (旧败腿, exit $code)"
        fi
    else
        echo "PASS old binary fails concat probe build (旧败腿)"
    fi
    # 备用信号栈旧败腿：旧二进制无 sigaltstack/SA_ONSTACK，
    # 栈溢出处理器在耗尽栈上再 fault，退出码不是 42；
    # 已含备用栈的旧二进制退出 42，记录不判。
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/时间操作.t stdlib-t-linux/系统操作.t \
        stdlib-t-linux/网络操作.t \
        "$TMP/overflow.t" -o "$TMP/overflow-old" \
        >"$TMP/build-overflow-old.log" 2>&1; then
        set +e
        qemu-aarch64 "$TMP/overflow-old" >/dev/null 2>&1
        code=$?
        set -e
        if [ "$code" = 42 ]; then
            echo "PASS old binary already passes overflow probe (旧已含备用信号栈)"
        else
            echo "PASS old binary fails overflow probe (旧败腿, exit $code)"
        fi
    else
        echo "PASS old binary fails overflow probe build (旧败腿)"
    fi
    # 目录 64 槽旧败腿（本轮严格）：旧 8 槽下 e0 快照被
    # 淘汰，交替读时重扫见 aaa.txt，探针以非零码失败。
    rm -f "$TMP/slot-e0/aaa.txt" "$TMP/slot-e1/aaa.txt" \
        "$TMP/slot-e63/aaa.txt"
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/工具类.t stdlib-t-linux/文件操作.t \
        "$TMP/dir64.t" -o "$TMP/dir64-old" \
        >"$TMP/build-dir64-old.log" 2>&1; then
        set +e
        (cd "$TMP" && qemu-aarch64 "$TMP/dir64-old") \
            >/dev/null 2>&1
        code=$?
        set -e
        [ "$code" != 0 ] || { echo "FAIL old binary unexpectedly passed dir64 probe"; exit 1; }
        echo "PASS old binary fails dir64 probe (旧败腿, exit $code)"
    else
        echo "PASS old binary fails dir64 probe build (旧败腿)"
    fi
    # 备用栈全覆盖旧败腿（本轮严格）：注册前线程/恢复池/
    # 等待池/独立线程在旧二进制上无备用栈，栈溢出被
    # SIGSEGV 杀死，退出码不是约定码。
    for spec in "overflow-prethread 44" "overflow-pool 45" \
        "overflow-await 46" "overflow-dedicated 47"; do
        set -- $spec
        if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
            stdlib-t-linux/时间操作.t stdlib-t-linux/系统操作.t \
            stdlib-t-linux/网络操作.t stdlib-t-linux/多线程.t \
            "$TMP/$1.t" -o "$TMP/$1-old" \
            >"$TMP/build-$1-old.log" 2>&1; then
            set +e
            timeout 20 qemu-aarch64 "$TMP/$1-old" \
                >/dev/null 2>&1
            code=$?
            set -e
            [ "$code" != "$2" ] || { echo "FAIL old binary unexpectedly passed $1 probe"; exit 1; }
            echo "PASS old binary fails $1 probe (旧败腿, exit $code)"
        else
            echo "PASS old binary fails $1 probe build (旧败腿)"
        fi
    done
    "$ASTER_OLD" build-t --linux-static examples/t-linux/main.t \
        -o "$TMP/hello-old" >"$TMP/build-hello-old.log" 2>&1
    if ! cmp -s "$TMP/hello" "$TMP/hello-old"; then
        echo "FAIL hello bytes changed: new $(wc -c <"$TMP/hello") B, old $(wc -c <"$TMP/hello-old") B"
        exit 1
    fi
    echo "PASS hello --linux-static 逐字节不变 ($(wc -c <"$TMP/hello") B)"
    "$ASTER_OLD" build-t --linux examples/t-linux/main.t \
        -o "$TMP/hello-linux-old" \
        >"$TMP/build-hello-linux-old.log" 2>&1
    if ! cmp -s "$TMP/hello-linux" "$TMP/hello-linux-old"; then
        echo "FAIL hello --linux bytes changed: new $(wc -c <"$TMP/hello-linux") B, old $(wc -c <"$TMP/hello-linux-old") B"
        exit 1
    fi
    echo "PASS hello --linux 逐字节不变 ($(wc -c <"$TMP/hello-linux") B)"
    # 只用线程不注册信号的程序逐字节不变：备用栈跳板
    # 序列只在注册可达时发射（compileProgram 可达性）。
    "$ASTER_OLD" build-t --linux-static "$TMP/env-thread.t" \
        -o "$TMP/env-thread-old" \
        >"$TMP/build-env-thread-old.log" 2>&1
    if ! cmp -s "$TMP/env-thread" "$TMP/env-thread-old"; then
        echo "FAIL thread-only bytes changed: new $(wc -c <"$TMP/env-thread") B, old $(wc -c <"$TMP/env-thread-old") B"
        exit 1
    fi
    echo "PASS 线程-only 程序逐字节不变 ($(wc -c <"$TMP/env-thread") B)"
fi

echo "PASS check-t-linux-sys"
