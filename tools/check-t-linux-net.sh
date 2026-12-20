#!/bin/sh
# Linux 基本库 网络操作 (TCP/UDP socket + 信号) check.
# --linux-static form (static PIE, qemu-aarch64 direct run): the
# built-in library list in src/aster.cpp auto-prepends the
# ten-file library, 网络操作.t included.
# The probe is single-process loopback: listen on port 0, connect
# via localhost, echo round-trip, UDP datagram round-trip, signal
# ignore + kill-self + signal-0 probe. Failure = distinct exit
# code; success prints NET-OK.
# ASTER_OLD_NET optionally names a baseline binary (pre-network)
# that must fail this check while the new binary passes.
# Usage: sh tools/check-t-linux-net.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux-net.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

cat >"$TMP/net.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        // 信号常量
        如果 信号.中断信号 != 2 或 信号.终止信号 != 15 或 信号.管道信号 != 13 或 信号.用户信号1 != 10 则
            返回 11
        结束 如果
        // TCP 回环 echo：监听端口 0 自动分配
        变量 服务器 : 网络服务器 = 网络服务器.监听端口(0)
        如果 服务器.是否有效() == 假 则
            返回 12
        结束 如果
        变量 端口 : 整数 = 服务器.取本地端口()
        如果 端口 <= 0 或 端口 > 65535 则
            返回 13
        结束 如果
        变量 客户端 : 网络连接 = 网络连接.连接服务器([[localhost]], 端口)
        如果 客户端.是否有效() == 假 则
            返回 14
        结束 如果
        如果 客户端.发送文本([[你好，网络！]]) == 假 则
            返回 15
        结束 如果
        变量 连接 : 网络连接 = 服务器.接受连接()
        如果 连接.是否有效() == 假 则
            返回 16
        结束 如果
        如果 连接.接收文本(1024) != [[你好，网络！]] 则
            返回 17
        结束 如果
        如果 连接.发送文本([[echo-ok]]) == 假 则
            返回 18
        结束 如果
        如果 客户端.接收文本(1024) != [[echo-ok]] 则
            返回 19
        结束 如果
        // 点分 IPv4 形再连一次
        变量 客户端二 : 网络连接 = 网络连接.连接服务器([[127.0.0.1]], 端口)
        如果 客户端二.是否有效() == 假 则
            返回 20
        结束 如果
        变量 连接二 : 网络连接 = 服务器.接受连接()
        如果 连接二.是否有效() == 假 则
            返回 21
        结束 如果
        客户端二.关闭()
        连接二.关闭()
        // 关闭语义：无效、发送假、接收空、重复关闭无副作用
        客户端.关闭()
        如果 客户端.是否有效() 则
            返回 22
        结束 如果
        如果 客户端.发送文本([[x]]) 则
            返回 23
        结束 如果
        如果 客户端.接收文本(16) != "" 则
            返回 24
        结束 如果
        客户端.关闭()
        连接.关闭()
        服务器.关闭()
        如果 服务器.是否有效() 则
            返回 25
        结束 如果
        // 失败形：坏点分、域名（无 DNS 偏差）、已关闭端口、坏端口
        变量 坏一 : 网络连接 = 网络连接.连接服务器([[999.1.1.1]], 端口)
        如果 坏一.是否有效() 则
            返回 26
        结束 如果
        变量 坏二 : 网络连接 = 网络连接.连接服务器([[example.com]], 80)
        如果 坏二.是否有效() 则
            返回 27
        结束 如果
        变量 坏三 : 网络连接 = 网络连接.连接服务器([[127.0.0.1]], 端口)
        如果 坏三.是否有效() 则
            返回 28
        结束 如果
        变量 坏服务器 : 网络服务器 = 网络服务器.监听端口(70000)
        如果 坏服务器.是否有效() 则
            返回 29
        结束 如果
        // UDP 回环
        变量 甲 : 数据报套接字 = 数据报套接字.创建()
        变量 乙 : 数据报套接字 = 数据报套接字.创建()
        如果 甲.是否有效() == 假 或 乙.是否有效() == 假 则
            返回 30
        结束 如果
        如果 乙.绑定端口(0) == 假 则
            返回 31
        结束 如果
        变量 数据报端口 : 整数 = 乙.取本地端口()
        如果 数据报端口 <= 0 则
            返回 32
        结束 如果
        如果 甲.发送到([[localhost]], 数据报端口, [[数据报你好]]) == 假 则
            返回 33
        结束 如果
        如果 乙.接收(1024) != [[数据报你好]] 则
            返回 34
        结束 如果
        如果 甲.发送到([[127.0.0.1]], 数据报端口, [[second]]) == 假 则
            返回 35
        结束 如果
        如果 乙.接收(1024) != [[second]] 则
            返回 36
        结束 如果
        // 空文本发零长数据报，接收为空（不阻塞即证明已投递）
        如果 甲.发送到([[127.0.0.1]], 数据报端口, "") == 假 则
            返回 37
        结束 如果
        如果 乙.接收(1024) != "" 则
            返回 38
        结束 如果
        甲.关闭()
        乙.关闭()
        如果 甲.是否有效() 则
            返回 39
        结束 如果
        // 信号：探活、忽略后 kill 自身存活、恢复默认
        变量 进程号 : 整数 = 信号.取当前进程号()
        如果 进程号 <= 0 则
            返回 40
        结束 如果
        如果 信号.发送信号(进程号, 0) == 假 则
            返回 41
        结束 如果
        如果 信号.发送信号(999999, 0) 则
            返回 42
        结束 如果
        如果 信号.忽略信号(信号.用户信号1) == 假 则
            返回 43
        结束 如果
        如果 信号.发送信号(进程号, 信号.用户信号1) == 假 则
            返回 44
        结束 如果
        // 到这里即忽略生效（否则默认动作已终止进程）
        如果 信号.恢复默认信号(信号.用户信号1) == 假 则
            返回 45
        结束 如果
        控制台.输出行([[NET-OK]])
        返回 0
    结束 方法
结束 类
EOF

"$BIN" build-t --linux-static "$TMP/net.t" -o "$TMP/net" \
    >"$TMP/build.log" 2>&1 || {
    cat "$TMP/build.log"; echo "FAIL net probe build"; exit 1; }
set +e
out=$(timeout 20 qemu-aarch64 "$TMP/net" 2>"$TMP/err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "NET-OK" ] || {
    echo "FAIL net probe: code=$code out=$out err=$(cat "$TMP/err")"
    exit 1; }
echo "PASS 网络操作 TCP/UDP/信号 --linux-static qemu 回环 (NET-OK)"
# accept4(242) 不是 accept(202)：Android app seccomp 对 accept
# 发 SIGSYS（真机 NX789J 实测）。mov x8,#imm 编码扫描兜底。
python3 - "$TMP/net" <<'PYEOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
insns = set(struct.unpack("<%dI" % (len(data) // 4),
                          data[:len(data) // 4 * 4]))
assert 0xD2800008 | (242 << 5) in insns, "accept4 (242) not in probe"
assert 0xD2800008 | (202 << 5) not in insns, "accept (202) still in probe"
print("accept4=242 present, accept=202 absent")
PYEOF
echo "PASS 接受连接走 accept4(242) 非 accept(202) (结构断言)"

# 无新 API 的 hello 不带网络原语：--linux text 仍在数 KB 内
# （gc-sections 只带可达原语，与 check-t-linux.sh 同判据）。
"$BIN" build-t --linux examples/t-linux/main.t -o "$TMP/hello" \
    >"$TMP/hello.log" 2>&1
hello_text=$(sed -n 's/.*(\([0-9]*\) text bytes.*/\1/p' \
    "$TMP/hello.log" | head -1)
[ -n "$hello_text" ] && [ "$hello_text" -lt 4096 ] || {
    echo "FAIL hello text bytes grew: $hello_text"; exit 1; }
echo "PASS hello 不带网络原语 (text $hello_text B)"

# 旧败腿：基线二进制（无网络原语/类）必须失败本检查。
if [ -n "${ASTER_OLD_NET:-}" ]; then
    if "$ASTER_OLD_NET" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/网络操作.t "$TMP/net.t" -o "$TMP/net-old" \
        >"$TMP/old-build.log" 2>&1 \
       && out=$(timeout 20 qemu-aarch64 "$TMP/net-old" 2>/dev/null) \
       && [ "$out" = "NET-OK" ]; then
        echo "FAIL baseline old binary unexpectedly passes net check"
        exit 1
    fi
    echo "PASS baseline old binary fails net check (old-fail/new-pass)"
fi
echo "ALL PASS check-t-linux-net"
