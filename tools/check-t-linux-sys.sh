#!/bin/sh
# Linux 基本库 系统操作 check: 命令行参数 / 环境变量 (含存在性
# 与多线程并发) / 进程 (shell 形 + argv 形执行程序/PATH 查找) /
# 目录遍历 (排序快照) / 信号处理回调 (stdlib-t-linux/系统操作.t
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
        时间操作.延时(1000)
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

# 无新 API 的 hello 不增大：gc-sections 裁掉全部系统原语，
# text 仍在数 KB 内。
"$BIN" build-t --linux-static examples/t-linux/main.t \
    -o "$TMP/hello" >"$TMP/build-hello.log" 2>&1
hello_text=$(sed -n 's/.*(\([0-9]*\) text bytes.*/\1/p' "$TMP/build-hello.log" | head -1)
[ -n "$hello_text" ] && [ "$hello_text" -lt 4096 ] || { echo "FAIL hello text bytes not pruned: $hello_text"; exit 1; }
out=$(qemu-aarch64 "$TMP/hello")
[ "$out" = "你好，结绳！" ] || { echo "FAIL hello stdout: $out"; exit 1; }
echo "PASS hello 不带系统原语 (text $hello_text B, $(wc -c <"$TMP/hello") B total)"

# 旧败腿：旧二进制编探针必须失败（无 Linux取参数个数 等
# 原语），且旧 hello 与新 hello 逐字节一致（无新 API 不增大）。
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/文件操作.t stdlib-t-linux/系统操作.t \
        "$TMP/probe.t" -o "$TMP/probe-old" \
        >"$TMP/build-old.log" 2>&1; then
        echo "FAIL old binary unexpectedly built the sys probe"
        exit 1
    fi
    echo "PASS old binary fails sys probe (旧败腿)"
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/时间操作.t stdlib-t-linux/网络操作.t \
        "$TMP/signal.t" -o "$TMP/signal-old" \
        >"$TMP/build-signal-old.log" 2>&1; then
        echo "FAIL old binary unexpectedly built the signal probe"
        exit 1
    fi
    echo "PASS old binary fails signal probe (旧败腿)"
    "$ASTER_OLD" build-t --linux-static examples/t-linux/main.t \
        -o "$TMP/hello-old" >"$TMP/build-hello-old.log" 2>&1
    if ! cmp -s "$TMP/hello" "$TMP/hello-old"; then
        echo "FAIL hello bytes changed: new $(wc -c <"$TMP/hello") B, old $(wc -c <"$TMP/hello-old") B"
        exit 1
    fi
    echo "PASS hello 逐字节不变 ($(wc -c <"$TMP/hello") B)"
fi

echo "PASS check-t-linux-sys"
