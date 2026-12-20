#!/bin/sh
# Linux 基本库 系统操作 check: 命令行参数 / 环境变量 / 进程 /
# 目录遍历 (stdlib-t-linux/系统操作.t + 文件操作.t 目录条目).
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
        *子进程输出*SYS-PROBE-OK*) ;;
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

# 显式库文件 ET_EXEC 形同源码再跑一遍。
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
    "$ASTER_OLD" build-t --linux-static examples/t-linux/main.t \
        -o "$TMP/hello-old" >"$TMP/build-hello-old.log" 2>&1
    if ! cmp -s "$TMP/hello" "$TMP/hello-old"; then
        echo "FAIL hello bytes changed: new $(wc -c <"$TMP/hello") B, old $(wc -c <"$TMP/hello-old") B"
        exit 1
    fi
    echo "PASS hello 逐字节不变 ($(wc -c <"$TMP/hello") B)"
fi

echo "PASS check-t-linux-sys"
