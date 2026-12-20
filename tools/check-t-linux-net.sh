#!/bin/sh
# Linux 基本库 网络操作 (TCP/UDP socket + 信号 + DNS 域名解析 +
# UDP 源地址 + 字节缓冲二进制收发 + IPv6/AAAA + DNS 缓存/
# CNAME 跟随/TC 走 TCP + UDP 源分槽 + IPv6 域名服务器/
# DNS 负缓存/双族连接竞速) check.
# --linux-static form (static PIE, qemu-aarch64 direct run): the
# built-in library list in src/aster.cpp auto-prepends the
# ten-file library, 网络操作.t included.
# The probe is single-process loopback: listen on port 0 (IPv4
# and IPv6 dual-stack), connect via localhost, IPv6 literal and
# DNS names (A, and AAAA fallback for a name with no A), echo
# round-trips, UDP datagram round-trips (IPv4, IPv6, dual-stack
# mapped source) with source address/port/length read back per
# socket, binary (NUL-containing) TCP/UDP transfer through
# 字节缓冲, signal ignore + kill-self + signal-0 probe. DNS is
# served by a local fake DNS server (python3, UDP+TCP on
# 127.0.0.1 and ::1, same ephemeral port): A/AAAA answers,
# CNAME-only chains (follow, loop, too deep), TC-truncated UDP
# answers retried over TCP (both families), TTL cache and
# negative-cache scenarios (the answer changes after a short
# window), wrong-id retry, NXDOMAIN, dual-stack names for the
# connect race (one family unroutable, both refused). An
# unshare-guarded section also proves an IPv6 nameserver line
# in /etc/resolv.conf (fake DNS on ::1:53 in a private net
# namespace). No external network is touched.
# Failure = distinct exit code; success prints NET-OK.
# ASTER_OLD_NET optionally names a baseline binary (pre-network,
# pre-DNS, or pre-IPv6/cache) that must fail this check while
# the new binary passes; with it, hello (--linux and
# --linux-static) must also stay byte-identical between the two
# binaries.
# Usage: sh tools/check-t-linux-net.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux-net.XXXXXX)
DNS_PID=""
trap 'rm -rf "$TMP"; [ -n "$DNS_PID" ] && kill "$DNS_PID" 2>/dev/null || true' EXIT
cd "$ROOT"

cat >"$TMP/fake-dns.py" <<'PYEOF'
import socket, struct, sys, threading, time
# UDP and TCP on the same port: TC answers over UDP are retried
# over TCP against the same server, as a real resolver does.
want_port = int(sys.argv[1]) if len(sys.argv) > 1 else 0
tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
tcp.bind(("127.0.0.1", want_port))
tcp.listen(8)
tcp.settimeout(60)
port = tcp.getsockname()[1]
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
sock.bind(("127.0.0.1", port))
sock.settimeout(60)
# The same server on ::1, same port: explicit IPv6 nameserver
# and IPv6 resolv.conf scenarios query this side.
tcp6 = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
tcp6.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
tcp6.bind(("::1", port))
tcp6.listen(8)
tcp6.settimeout(60)
sock6 = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
sock6.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
sock6.bind(("::1", port))
sock6.settimeout(60)
print(port, flush=True)
def reply(sock, data, addr):
    # Some sandboxed environments refuse sendto with an explicit
    # destination (EPERM) while allowing a connected socket --
    # the same restriction the library's UDP send path falls
    # back around. Connect, send, then rebind the same port so
    # the next query (a fresh source port each resolve) is not
    # peer-filtered and replies keep the server source port.
    try:
        sock.sendto(data, addr)
    except PermissionError:
        # Reply from a throwaway socket bound to the same port
        # (SO_REUSEADDR) so the listening socket never closes:
        # close+rebind left a gap where a retry query could
        # draw ICMP port-unreachable and fail the resolve.
        tmp = socket.socket(sock.family, socket.SOCK_DGRAM)
        tmp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        tmp.bind((("127.0.0.1" if sock.family == socket.AF_INET
                   else "::1"), port))
        tmp.connect(addr)
        tmp.send(data)
        tmp.close()
seen = {}
first_seen = {}
def fresh(name, qtype):
    # Cache scenarios answer the first address for 0.8 s after
    # the first query, then a different one: a resolve that
    # still returns the first address after the window proves
    # the cache, and a resolver retry inside the window does
    # not flip the answer.
    now = time.monotonic()
    key = (name, qtype)
    if key not in first_seen:
        first_seen[key] = now
    return now - first_seen[key] < 0.8
def qname(data):
    labels, i = [], 12
    while data[i]:
        labels.append(data[i + 1:i + 1 + data[i]].decode())
        i += data[i] + 1
    return ".".join(labels), i + 1
def encode(name):
    out = b""
    for label in name.split("."):
        out += bytes([len(label)]) + label.encode()
    return out + b"\x00"
def rr(rtype, ttl, rdata):
    return (b"\xc0\x0c" + struct.pack(">HHIH", rtype, 1, ttl,
                                      len(rdata)) + rdata)
def a_rr(ip, ttl=60):
    return rr(1, ttl, socket.inet_aton(ip))
def aaaa_rr(ip, ttl=60):
    return rr(28, ttl, socket.inet_pton(socket.AF_INET6, ip))
def cname_rr(target, ttl=60):
    return rr(5, ttl, encode(target))
CNAME_ONLY = {
    "chain.example": "target.example",
    "chain6.example": "target6.example",
    "loop.example": "loop.example",
    "hop1.example": "hop2.example",
    "hop2.example": "hop3.example",
    "hop3.example": "hop4.example",
    "deep1.example": "deep2.example",
    "deep2.example": "deep3.example",
    "deep3.example": "deep4.example",
    "deep4.example": "deep5.example",
    "deep5.example": "deep6.example",
}
def answers_for(name, qtype, count):
    # Returns (rcode, [answer RRs]) or ("TC", []) for a truncated
    # UDP answer. count is how many times this name+type has
    # been asked over UDP (the cache scenarios key off the
    # first-seen time instead, see fresh()).
    if name in ("test.example", "retry.example"):
        return (0, [a_rr("127.0.0.1")]) if qtype == 1 else (0, [])
    if name == "alias.example":
        if qtype == 1:
            return 0, [cname_rr("test.example"), a_rr("127.0.0.1")]
        return 0, [cname_rr("test.example")]
    if name in CNAME_ONLY:
        return 0, [cname_rr(CNAME_ONLY[name])]
    if name in ("target.example", "hop4.example", "deep6.example"):
        return (0, [a_rr("127.0.0.1")]) if qtype == 1 else (0, [])
    if name == "target6.example":
        return (0, [aaaa_rr("2001:db8::6")]) if qtype == 28 else (0, [])
    if name == "v6.example":
        return (0, [aaaa_rr("2001:db8::5")]) if qtype == 28 else (0, [])
    if name == "only6.example":
        return (0, [aaaa_rr("::1")]) if qtype == 28 else (0, [])
    if name == "tc.example":
        return (0, [a_rr("127.0.0.1")]) if qtype == 1 else (0, [])
    if name == "tc6.example":
        return (0, [aaaa_rr("2001:db8::7")]) if qtype == 28 else (0, [])
    if name in ("cache.example", "cache0.example",
                "cachettl.example") and qtype == 1:
        ttl = {"cache.example": 60, "cache0.example": 0,
               "cachettl.example": 1}[name]
        return 0, [a_rr("127.0.0.1" if fresh(name, qtype)
                        else "127.0.0.2", ttl=ttl)]
    if name == "cache6.example" and qtype == 28:
        return 0, [aaaa_rr("2001:db8::1" if fresh(name, qtype)
                           else "2001:db8::2")]
    if name in ("cache.example", "cache0.example",
                "cachettl.example", "cache6.example"):
        return 0, []
    if name in ("dual.example", "dualrefused.example"):
        return ((0, [a_rr("127.0.0.1")]) if qtype == 1
                else (0, [aaaa_rr("::1")]))
    if name == "dualbad4.example":
        # A is TEST-NET-1 (unroutable on a plain network:
        # pending or unreachable; a proxying sandbox may even
        # accept it), AAAA is loopback. The hard refusal race
        # is the external single-family listener section below.
        return ((0, [a_rr("192.0.2.1")]) if qtype == 1
                else (0, [aaaa_rr("::1")]))
    if name == "dualbad6.example":
        return ((0, [a_rr("127.0.0.1")]) if qtype == 1
                else (0, [aaaa_rr("2001:db8::99")]))
    if name == "neg.example" and qtype == 1:
        # NXDOMAIN inside the window, a real answer after it:
        # still failing after the window proves negative cache.
        return (3, []) if fresh(name, qtype) else (0, [a_rr("127.0.0.1")])
    if name == "neg6.example" and qtype == 28:
        return (3, []) if fresh(name, qtype) else (0, [aaaa_rr("::1")])
    if name == "norec.example" and qtype == 1:
        return (0, []) if fresh(name, qtype) else (0, [a_rr("127.0.0.1")])
    return 3, []
def build(data, via_tcp):
    name, qend = qname(data)
    qtype = struct.unpack(">H", data[qend:qend + 2])[0]
    question = data[12:qend + 4]
    if not via_tcp:
        seen[(name, qtype)] = seen.get((name, qtype), 0) + 1
    count = seen.get((name, qtype), 1)
    if name in ("tc.example", "tc6.example") and not via_tcp:
        return (data[:2]
                + struct.pack(">HHHHH", 0x8380, 1, 0, 0, 0)
                + question)
    rcode, answers = answers_for(name, qtype, count)
    flags = 0x8180 | rcode
    return (data[:2]
            + struct.pack(">HHHHH", flags, 1, len(answers), 0, 0)
            + question + b"".join(answers))
def tcp_loop(listener):
    while True:
        try:
            conn, _ = listener.accept()
        except socket.timeout:
            return
        with conn:
            conn.settimeout(10)
            head = b""
            while len(head) < 2:
                chunk = conn.recv(2 - len(head))
                if not chunk:
                    break
                head += chunk
            if len(head) < 2:
                continue
            length = struct.unpack(">H", head)[0]
            data = b""
            while len(data) < length:
                chunk = conn.recv(length - len(data))
                if not chunk:
                    break
                data += chunk
            if len(data) == length:
                resp = build(data, True)
                conn.sendall(struct.pack(">H", len(resp)) + resp)
threading.Thread(target=tcp_loop, args=(tcp,),
                 daemon=True).start()
threading.Thread(target=tcp_loop, args=(tcp6,),
                 daemon=True).start()
def udp_loop(sock):
    while True:
        try:
            data, addr = sock.recvfrom(2048)
        except socket.timeout:
            return
        name, qend = qname(data)
        qtype = struct.unpack(">H", data[qend:qend + 2])[0]
        if (name == "retry.example" and qtype == 1
                and seen.get((name, qtype), 0) == 0):
            # Wrong transaction id: the resolver must skip this
            # and keep waiting; the retry gets the real answer.
            seen[(name, qtype)] = 1
            question = data[12:qend + 4]
            bad = struct.pack(">H",
                              struct.unpack(">H", data[:2])[0]
                              ^ 0xFFFF)
            reply(sock, bad
                  + struct.pack(">HHHHH", 0x8180, 1, 1, 0, 0)
                  + question + a_rr("10.9.8.7"), addr)
            continue
        reply(sock, build(data, False), addr)
threading.Thread(target=udp_loop, args=(sock6,),
                 daemon=True).start()
udp_loop(sock)
PYEOF
python3 "$TMP/fake-dns.py" >"$TMP/dns-port" &
DNS_PID=$!
i=0
while [ ! -s "$TMP/dns-port" ] && [ "$i" -lt 50 ]; do
    sleep 0.1; i=$((i + 1))
done
DNS_PORT=$(cat "$TMP/dns-port")
[ -n "$DNS_PORT" ] || { echo "FAIL fake DNS did not start"; exit 1; }

cat >"$TMP/net.t" <<EOF
类 启动类
    @静态
    方法 启动方法(): 整数
        // 信号常量
        如果 信号.中断信号 != 2 或 信号.终止信号 != 15 或 信号.管道信号 != 13 或 信号.用户信号1 != 10 则
            返回 11
        结束 如果
        // DNS：显式设置假 DNS 服务器后解析
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 50
        结束 如果
        如果 域名解析.取域名服务器() != [[127.0.0.1:$DNS_PORT]] 则
            返回 51
        结束 如果
        如果 域名解析.解析主机([[test.example]]) != [[127.0.0.1]] 则
            返回 52
        结束 如果
        如果 域名解析.取解析错误() != "" 则
            返回 53
        结束 如果
        // CNAME + A 混合应答跳过 CNAME 取 A
        如果 域名解析.解析主机([[alias.example]]) != [[127.0.0.1]] 则
            返回 54
        结束 如果
        // 错事务 ID 的应答先到，须跳过等真应答（重试轮）
        如果 域名解析.解析主机([[retry.example]]) != [[127.0.0.1]] 则
            返回 55
        结束 如果
        // NXDOMAIN 具名失败
        如果 域名解析.解析主机([[nx.example]]) != "" 则
            返回 56
        结束 如果
        如果 域名解析.取解析错误().查找文本([[不存在]]) < 0 则
            返回 57
        结束 如果
        // 主机名无效具名失败，不发查询
        如果 域名解析.解析主机([[bad..name]]) != "" 则
            返回 58
        结束 如果
        如果 域名解析.取解析错误().查找文本([[主机名无效]]) < 0 则
            返回 59
        结束 如果
        // localhost / 点分直通，不查服务器
        如果 域名解析.解析主机([[localhost]]) != [[127.0.0.1]] 则
            返回 60
        结束 如果
        如果 域名解析.解析主机([[10.0.0.9]]) != [[10.0.0.9]] 则
            返回 61
        结束 如果
        // 无效服务器设置被拒且不改变原设置
        如果 域名解析.设置域名服务器([[999.1.1.1]], 53) 则
            返回 62
        结束 如果
        如果 域名解析.取域名服务器() != [[127.0.0.1:$DNS_PORT]] 则
            返回 63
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
        // 域名连接（假 DNS 解析到 127.0.0.1）
        变量 客户端二 : 网络连接 = 网络连接.连接服务器([[test.example]], 端口)
        如果 客户端二.是否有效() == 假 则
            返回 20
        结束 如果
        变量 连接二 : 网络连接 = 服务器.接受连接()
        如果 连接二.是否有效() == 假 则
            返回 21
        结束 如果
        // TCP 二进制：含空字节整段往返
        变量 发送缓冲 : 字节缓冲 = 字节缓冲.创建(5)
        如果 发送缓冲.长度 != 5 或 发送缓冲.置字节(0, 65) == 假 或 发送缓冲.置字节(1, 0) == 假 或 发送缓冲.置字节(2, 66) == 假 或 发送缓冲.置字节(3, 0) == 假 或 发送缓冲.置字节(4, 67) == 假 则
            返回 64
        结束 如果
        如果 发送缓冲.置字节(5, 68) 或 发送缓冲.取字节(5) != -1 或 发送缓冲.取字节(-1) != -1 则
            返回 65
        结束 如果
        如果 客户端二.发送字节(发送缓冲) == 假 则
            返回 66
        结束 如果
        变量 接收缓冲 : 字节缓冲 = 字节缓冲.创建(16)
        如果 连接二.接收字节数据(接收缓冲) != 5 则
            返回 67
        结束 如果
        如果 接收缓冲.取字节(0) != 65 或 接收缓冲.取字节(1) != 0 或 接收缓冲.取字节(2) != 66 或 接收缓冲.取字节(3) != 0 或 接收缓冲.取字节(4) != 67 则
            返回 68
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
        // 失败形：坏点分、NXDOMAIN 域名、已关闭端口、坏端口
        变量 坏一 : 网络连接 = 网络连接.连接服务器([[999.1.1.1]], 端口)
        如果 坏一.是否有效() 则
            返回 26
        结束 如果
        变量 坏二 : 网络连接 = 网络连接.连接服务器([[nx.example]], 80)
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
        // UDP 回环 + 源地址/源端口/接收长度
        变量 甲 : 数据报套接字 = 数据报套接字.创建()
        变量 乙 : 数据报套接字 = 数据报套接字.创建()
        如果 甲.是否有效() == 假 或 乙.是否有效() == 假 则
            返回 30
        结束 如果
        如果 乙.绑定端口(0) == 假 则
            返回 31
        结束 如果
        如果 甲.绑定端口(0) == 假 则
            返回 69
        结束 如果
        变量 数据报端口 : 整数 = 乙.取本地端口()
        变量 甲端口 : 整数 = 甲.取本地端口()
        如果 数据报端口 <= 0 或 甲端口 <= 0 则
            返回 32
        结束 如果
        // 尚无接收：源记录为空/-1
        如果 乙.取源地址() != "" 或 乙.取源端口() != -1 或 乙.取接收长度() != -1 则
            返回 70
        结束 如果
        如果 甲.发送到([[localhost]], 数据报端口, [[数据报你好]]) == 假 则
            返回 33
        结束 如果
        如果 乙.接收(1024) != [[数据报你好]] 则
            返回 34
        结束 如果
        如果 乙.取源地址() != [[127.0.0.1]] 或 乙.取源端口() != 甲端口 则
            返回 71
        结束 如果
        如果 乙.取接收长度() != 15 则
            返回 72
        结束 如果
        // 按源地址回包
        如果 乙.发送到(乙.取源地址(), 乙.取源端口(), [[回包]]) == 假 则
            返回 73
        结束 如果
        如果 甲.接收(1024) != [[回包]] 则
            返回 74
        结束 如果
        如果 甲.取源端口() != 数据报端口 则
            返回 75
        结束 如果
        // 域名发送到
        如果 甲.发送到([[test.example]], 数据报端口, [[second]]) == 假 则
            返回 35
        结束 如果
        如果 乙.接收(1024) != [[second]] 则
            返回 36
        结束 如果
        // 空文本发零长数据报，接收为空且长度记录为 0
        如果 甲.发送到([[127.0.0.1]], 数据报端口, "") == 假 则
            返回 37
        结束 如果
        如果 乙.接收(1024) != "" 则
            返回 38
        结束 如果
        如果 乙.取接收长度() != 0 或 乙.取源端口() != 甲端口 则
            返回 76
        结束 如果
        // UDP 二进制：含空字节数据报，文本接收截断但长度
        // 记录真实字节数；字节缓冲接收整段不截断
        如果 甲.发送字节到([[127.0.0.1]], 数据报端口, 发送缓冲) == 假 则
            返回 77
        结束 如果
        如果 乙.接收(1024) != [[A]] 则
            返回 78
        结束 如果
        如果 乙.取接收长度() != 5 则
            返回 79
        结束 如果
        如果 甲.发送字节到([[test.example]], 数据报端口, 发送缓冲) == 假 则
            返回 80
        结束 如果
        变量 数据报缓冲 : 字节缓冲 = 字节缓冲.创建(16)
        如果 乙.接收字节数据(数据报缓冲) != 5 则
            返回 81
        结束 如果
        如果 数据报缓冲.取字节(0) != 65 或 数据报缓冲.取字节(1) != 0 或 数据报缓冲.取字节(2) != 66 或 数据报缓冲.取字节(3) != 0 或 数据报缓冲.取字节(4) != 67 则
            返回 82
        结束 如果
        如果 乙.取源地址() != [[127.0.0.1]] 或 乙.取源端口() != 甲端口 或 乙.取接收长度() != 5 则
            返回 83
        结束 如果
        甲.关闭()
        乙.关闭()
        如果 甲.是否有效() 则
            返回 39
        结束 如果
        // ---- IPv6 / AAAA / 缓存 / CNAME / TC（net3） ----
        如果 域名解析.解析主机6([[v6.example]]) != [[2001:db8::5]] 则
            返回 100
        结束 如果
        // 字面量规范化：展开形、localhost、映射形
        如果 域名解析.解析主机6([[0:0:0:0:0:0:0:1]]) != [[::1]] 则
            返回 101
        结束 如果
        如果 域名解析.解析主机6([[localhost]]) != [[::1]] 则
            返回 102
        结束 如果
        如果 域名解析.解析主机6([[2001:0DB8:0000:0000:0000:ff00:0042:8329]]) != [[2001:db8::ff00:42:8329]] 则
            返回 103
        结束 如果
        如果 域名解析.解析主机6([[::]]) != [[::]] 则
            返回 104
        结束 如果
        // 单零段不压缩；等长零段压最前一段
        如果 域名解析.解析主机6([[2001:db8:0:1:1:1:1:1]]) != [[2001:db8:0:1:1:1:1:1]] 则
            返回 105
        结束 如果
        如果 域名解析.解析主机6([[2001:0:0:1:0:0:1:1]]) != [[2001::1:0:0:1:1]] 则
            返回 106
        结束 如果
        如果 域名解析.解析主机6([[::ffff:127.0.0.1]]) != [[::ffff:127.0.0.1]] 则
            返回 107
        结束 如果
        如果 域名解析.解析主机6([[1::2::3]]) != "" 或 域名解析.解析主机6([[12345::]]) != "" 或 域名解析.解析主机6([[gggg::1]]) != "" 或 域名解析.解析主机6([[1:2:3:4:5:6:7:8:9]]) != "" 或 域名解析.解析主机6([[::ffff:999.1.1.1]]) != "" 或 域名解析.解析主机6([[fe80::1%eth0]]) != "" 则
            返回 108
        结束 如果
        // 只有 A 的域名解析主机6 具名无 AAAA；只有 AAAA 的
        // 域名解析主机 具名无 A（原语义不变）
        如果 域名解析.解析主机6([[test.example]]) != "" 则
            返回 109
        结束 如果
        如果 域名解析.取解析错误().查找文本([[AAAA]]) < 0 则
            返回 110
        结束 如果
        如果 域名解析.解析主机([[only6.example]]) != "" 则
            返回 111
        结束 如果
        如果 域名解析.取解析错误().查找文本([[无 A 记录]]) < 0 则
            返回 112
        结束 如果
        如果 域名解析.解析主机6([[only6.example]]) != [[::1]] 则
            返回 113
        结束 如果
        如果 域名解析.解析主机6([[127.0.0.1]]) != "" 则
            返回 114
        结束 如果
        // CNAME 无所查记录时跟随目标再查（A 与 AAAA）
        如果 域名解析.解析主机([[chain.example]]) != [[127.0.0.1]] 则
            返回 115
        结束 如果
        如果 域名解析.解析主机6([[chain6.example]]) != [[2001:db8::6]] 则
            返回 116
        结束 如果
        如果 域名解析.解析主机([[hop1.example]]) != [[127.0.0.1]] 则
            返回 117
        结束 如果
        // CNAME 自引用环路与超深链具名失败
        如果 域名解析.解析主机([[loop.example]]) != "" 则
            返回 118
        结束 如果
        如果 域名解析.取解析错误().查找文本([[CNAME]]) < 0 则
            返回 119
        结束 如果
        如果 域名解析.解析主机([[deep1.example]]) != "" 则
            返回 120
        结束 如果
        如果 域名解析.取解析错误().查找文本([[CNAME]]) < 0 则
            返回 121
        结束 如果
        // TC 截断走 TCP 向同一服务器重试（A 与 AAAA）
        如果 域名解析.解析主机([[tc.example]]) != [[127.0.0.1]] 则
            返回 122
        结束 如果
        如果 域名解析.解析主机6([[tc6.example]]) != [[2001:db8::7]] 则
            返回 123
        结束 如果
        // 缓存：第二次解析命中缓存（服务器第二次已答别的
        // 地址）；重设服务器使缓存失效后答新地址
        如果 域名解析.解析主机([[cache.example]]) != [[127.0.0.1]] 则
            返回 124
        结束 如果
        如果 域名解析.解析主机6([[cache6.example]]) != [[2001:db8::1]] 则
            返回 126
        结束 如果
        // 过了假服务器的答旧地址窗口后仍答旧地址 = 命中缓存
        时间操作.延时(1000)
        如果 域名解析.解析主机([[cache.example]]) != [[127.0.0.1]] 则
            返回 125
        结束 如果
        如果 域名解析.解析主机6([[cache6.example]]) != [[2001:db8::1]] 则
            返回 127
        结束 如果
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 128
        结束 如果
        如果 域名解析.解析主机([[cache.example]]) != [[127.0.0.2]] 则
            返回 129
        结束 如果
        如果 域名解析.解析主机6([[cache6.example]]) != [[2001:db8::2]] 则
            返回 130
        结束 如果
        // TTL 0 不缓存：每次重查
        如果 域名解析.解析主机([[cache0.example]]) != [[127.0.0.1]] 则
            返回 131
        结束 如果
        时间操作.延时(1000)
        如果 域名解析.解析主机([[cache0.example]]) != [[127.0.0.2]] 则
            返回 132
        结束 如果
        // TTL 1 秒：过期后重查
        如果 域名解析.解析主机([[cachettl.example]]) != [[127.0.0.1]] 则
            返回 133
        结束 如果
        时间操作.延时(1200)
        如果 域名解析.解析主机([[cachettl.example]]) != [[127.0.0.2]] 则
            返回 134
        结束 如果
        // TCP IPv6：监听端口6 双栈，::1 字面量与无 A 域名
        // 回退 AAAA、IPv4 对端均可连入
        变量 服务器六 : 网络服务器 = 网络服务器.监听端口6(0)
        如果 服务器六.是否有效() == 假 则
            返回 140
        结束 如果
        变量 端口六 : 整数 = 服务器六.取本地端口()
        如果 端口六 <= 0 或 端口六 > 65535 则
            返回 141
        结束 如果
        变量 客户端六 : 网络连接 = 网络连接.连接服务器([[::1]], 端口六)
        如果 客户端六.是否有效() == 假 则
            返回 142
        结束 如果
        如果 客户端六.发送文本([[你好，六！]]) == 假 则
            返回 143
        结束 如果
        变量 连接六 : 网络连接 = 服务器六.接受连接()
        如果 连接六.是否有效() == 假 或 连接六.接收文本(1024) != [[你好，六！]] 则
            返回 144
        结束 如果
        如果 连接六.发送文本([[echo6-ok]]) == 假 或 客户端六.接收文本(1024) != [[echo6-ok]] 则
            返回 145
        结束 如果
        客户端六.关闭()
        连接六.关闭()
        变量 客户端回退 : 网络连接 = 网络连接.连接服务器([[only6.example]], 端口六)
        如果 客户端回退.是否有效() == 假 则
            返回 146
        结束 如果
        变量 连接回退 : 网络连接 = 服务器六.接受连接()
        如果 连接回退.是否有效() == 假 则
            返回 147
        结束 如果
        客户端回退.关闭()
        连接回退.关闭()
        变量 客户端四入六 : 网络连接 = 网络连接.连接服务器([[127.0.0.1]], 端口六)
        如果 客户端四入六.是否有效() == 假 则
            返回 148
        结束 如果
        变量 连接四入六 : 网络连接 = 服务器六.接受连接()
        如果 连接四入六.是否有效() == 假 则
            返回 149
        结束 如果
        客户端四入六.关闭()
        连接四入六.关闭()
        服务器六.关闭()
        变量 坏服务器六 : 网络服务器 = 网络服务器.监听端口6(70000)
        如果 坏服务器六.是否有效() 则
            返回 150
        结束 如果
        // UDP IPv6：创建6/绑定端口6 双栈，源地址回 IPv6 文本
        变量 甲六 : 数据报套接字 = 数据报套接字.创建6()
        变量 乙六 : 数据报套接字 = 数据报套接字.创建6()
        如果 甲六.是否有效() == 假 或 乙六.是否有效() == 假 则
            返回 160
        结束 如果
        如果 乙六.绑定端口6(0) == 假 或 甲六.绑定端口6(0) == 假 则
            返回 161
        结束 如果
        变量 乙六端口 : 整数 = 乙六.取本地端口()
        变量 甲六端口 : 整数 = 甲六.取本地端口()
        如果 乙六端口 <= 0 或 甲六端口 <= 0 则
            返回 162
        结束 如果
        如果 甲六.发送到([[::1]], 乙六端口, [[六数据报]]) == 假 则
            返回 163
        结束 如果
        如果 乙六.接收(1024) != [[六数据报]] 则
            返回 164
        结束 如果
        如果 乙六.取源地址() != [[::1]] 或 乙六.取源端口() != 甲六端口 或 乙六.取接收长度() != 12 则
            返回 165
        结束 如果
        如果 乙六.发送到(乙六.取源地址(), 乙六.取源端口(), [[六回包]]) == 假 则
            返回 166
        结束 如果
        如果 甲六.接收(1024) != [[六回包]] 或 甲六.取源地址() != [[::1]] 或 甲六.取源端口() != 乙六端口 则
            返回 167
        结束 如果
        // 无 A 域名发送字节到 回退 AAAA
        如果 甲六.发送字节到([[only6.example]], 乙六端口, 发送缓冲) == 假 则
            返回 168
        结束 如果
        变量 六缓冲 : 字节缓冲 = 字节缓冲.创建(16)
        如果 乙六.接收字节数据(六缓冲) != 5 或 乙六.取源地址() != [[::1]] 则
            返回 169
        结束 如果
        // 双栈收 IPv4 对端：源为映射形，可按映射形回包；
        // 双栈发 IPv4 主机自动映射
        变量 甲四 : 数据报套接字 = 数据报套接字.创建()
        变量 丙六 : 数据报套接字 = 数据报套接字.创建6()
        如果 甲四.是否有效() == 假 或 甲四.绑定端口(0) == 假 或 丙六.绑定端口6(0) == 假 则
            返回 170
        结束 如果
        变量 甲四端口 : 整数 = 甲四.取本地端口()
        变量 丙六端口 : 整数 = 丙六.取本地端口()
        如果 甲四.发送到([[127.0.0.1]], 丙六端口, [[四入六]]) == 假 则
            返回 171
        结束 如果
        如果 丙六.接收(1024) != [[四入六]] 或 丙六.取源地址() != [[::ffff:127.0.0.1]] 或 丙六.取源端口() != 甲四端口 则
            返回 172
        结束 如果
        // 映射形回包与双栈发 IPv4 只断言发送被接受：本沙箱
        // 的 IPv6 源地址选择给映射发送挑了非回环源地址，
        // 数据报不投递到 IPv4 套接字（宿主 python 同现，
        // 普通 Linux/Android 应投递，真机待验）；接收侧
        // 映射源地址上面已断言。
        如果 丙六.发送到(丙六.取源地址(), 丙六.取源端口(), [[映射回包]]) == 假 则
            返回 173
        结束 如果
        如果 丙六.发送到([[127.0.0.1]], 甲四端口, [[双栈发四]]) == 假 则
            返回 175
        结束 如果
        // IPv4 套接字向 IPv6 主机发送恒失败
        如果 甲四.发送到([[::1]], 丙六端口, [[x]]) 则
            返回 177
        结束 如果
        甲六.关闭()
        乙六.关闭()
        丙六.关闭()
        甲四.关闭()
        // 多套接字源记录分槽：两接收者先后接收后各读各的
        变量 收一 : 数据报套接字 = 数据报套接字.创建()
        变量 收二 : 数据报套接字 = 数据报套接字.创建()
        变量 发一 : 数据报套接字 = 数据报套接字.创建()
        变量 发二 : 数据报套接字 = 数据报套接字.创建()
        如果 收一.绑定端口(0) == 假 或 收二.绑定端口(0) == 假 或 发一.绑定端口(0) == 假 或 发二.绑定端口(0) == 假 则
            返回 180
        结束 如果
        如果 发一.发送到([[127.0.0.1]], 收一.取本地端口(), [[one]]) == 假 则
            返回 181
        结束 如果
        如果 发二.发送到([[127.0.0.1]], 收二.取本地端口(), [[two2]]) == 假 则
            返回 182
        结束 如果
        如果 收一.接收(1024) != [[one]] 则
            返回 183
        结束 如果
        如果 收二.接收(1024) != [[two2]] 则
            返回 184
        结束 如果
        如果 收一.取源端口() != 发一.取本地端口() 或 收一.取接收长度() != 3 或 收一.取源地址() != [[127.0.0.1]] 则
            返回 185
        结束 如果
        如果 收二.取源端口() != 发二.取本地端口() 或 收二.取接收长度() != 4 则
            返回 186
        结束 如果
        // 关闭清记录：新套接字（多半复用同一描述符）无记录
        收一.关闭()
        变量 收三 : 数据报套接字 = 数据报套接字.创建()
        如果 收三.取源地址() != "" 或 收三.取源端口() != -1 或 收三.取接收长度() != -1 则
            返回 187
        结束 如果
        收二.关闭()
        收三.关闭()
        发一.关闭()
        发二.关闭()
        // DNS 超时具名失败（discard 端口无人应答，两次尝试）
        如果 域名解析.设置域名服务器([[127.0.0.1]], 9) == 假 则
            返回 84
        结束 如果
        如果 域名解析.解析主机([[test.example]]) != "" 则
            返回 85
        结束 如果
        如果 域名解析.取解析错误().查找文本([[超时]]) < 0 则
            返回 86
        结束 如果
        // 清除显式服务器，恢复 resolv.conf 形态
        如果 域名解析.设置域名服务器("", 0) == 假 则
            返回 87
        结束 如果
        如果 域名解析.取域名服务器() != "" 则
            返回 88
        结束 如果
        // ---- 负缓存 / IPv6 域名服务器 / 连接竞速 ----
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 190
        结束 如果
        // NXDOMAIN 负缓存：窗口后服务器已改答真地址，仍失败
        // = 命中负缓存；重设服务器失效后答真地址
        如果 域名解析.解析主机([[neg.example]]) != "" 则
            返回 191
        结束 如果
        如果 域名解析.取解析错误().查找文本([[不存在]]) < 0 则
            返回 192
        结束 如果
        时间操作.延时(1000)
        如果 域名解析.解析主机([[neg.example]]) != "" 则
            返回 193
        结束 如果
        如果 域名解析.取解析错误().查找文本([[不存在]]) < 0 则
            返回 194
        结束 如果
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 195
        结束 如果
        如果 域名解析.解析主机([[neg.example]]) != [[127.0.0.1]] 则
            返回 196
        结束 如果
        // 无 A 记录负缓存（同上形态）
        如果 域名解析.解析主机([[norec.example]]) != "" 则
            返回 197
        结束 如果
        如果 域名解析.取解析错误().查找文本([[无 A 记录]]) < 0 则
            返回 198
        结束 如果
        时间操作.延时(1000)
        如果 域名解析.解析主机([[norec.example]]) != "" 则
            返回 199
        结束 如果
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 200
        结束 如果
        如果 域名解析.解析主机([[norec.example]]) != [[127.0.0.1]] 则
            返回 201
        结束 如果
        // AAAA NXDOMAIN 负缓存
        如果 域名解析.解析主机6([[neg6.example]]) != "" 则
            返回 202
        结束 如果
        时间操作.延时(1000)
        如果 域名解析.解析主机6([[neg6.example]]) != "" 则
            返回 203
        结束 如果
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 204
        结束 如果
        如果 域名解析.解析主机6([[neg6.example]]) != [[::1]] 则
            返回 205
        结束 如果
        // IPv6 域名服务器：显式设置 ::1，A/AAAA/TC(TCP 同族)
        如果 域名解析.设置域名服务器([[::1]], $DNS_PORT) == 假 则
            返回 206
        结束 如果
        如果 域名解析.取域名服务器() != [[[::1]:$DNS_PORT]] 则
            返回 207
        结束 如果
        如果 域名解析.解析主机([[test.example]]) != [[127.0.0.1]] 则
            返回 208
        结束 如果
        如果 域名解析.解析主机6([[v6.example]]) != [[2001:db8::5]] 则
            返回 209
        结束 如果
        如果 域名解析.解析主机([[tc.example]]) != [[127.0.0.1]] 则
            返回 210
        结束 如果
        如果 域名解析.设置域名服务器([[2001:db8::1]], 0) == 假 则
            返回 211
        结束 如果
        如果 域名解析.取域名服务器() != [[[2001:db8::1]:53]] 则
            返回 212
        结束 如果
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 213
        结束 如果
        // 连接竞速：双族都通、一族不可达另一族胜、双族被拒
        变量 服务器竞 : 网络服务器 = 网络服务器.监听端口6(0)
        如果 服务器竞.是否有效() == 假 则
            返回 214
        结束 如果
        变量 端口竞 : 整数 = 服务器竞.取本地端口()
        变量 客户端竞 : 网络连接 = 网络连接.连接服务器([[dual.example]], 端口竞)
        如果 客户端竞.是否有效() == 假 则
            返回 215
        结束 如果
        如果 客户端竞.发送文本([[竞速]]) == 假 则
            返回 216
        结束 如果
        变量 连接竞 : 网络连接 = 服务器竞.接受连接()
        如果 连接竞.是否有效() == 假 或 连接竞.接收文本(1024) != [[竞速]] 则
            返回 217
        结束 如果
        如果 连接竞.发送文本([[race-ok]]) == 假 或 客户端竞.接收文本(1024) != [[race-ok]] 则
            返回 218
        结束 如果
        客户端竞.关闭()
        连接竞.关闭()
        // A 不可达（TEST-NET）、AAAA 回环：IPv6 胜，不等 A 超时
        变量 客户端竞四 : 网络连接 = 网络连接.连接服务器([[dualbad4.example]], 端口竞)
        如果 客户端竞四.是否有效() == 假 则
            返回 219
        结束 如果
        变量 连接竞四 : 网络连接 = 服务器竞.接受连接()
        如果 连接竞四.是否有效() == 假 则
            返回 220
        结束 如果
        客户端竞四.关闭()
        连接竞四.关闭()
        // AAAA 不可达、A 回环：IPv4 胜
        变量 客户端竞六 : 网络连接 = 网络连接.连接服务器([[dualbad6.example]], 端口竞)
        如果 客户端竞六.是否有效() == 假 则
            返回 221
        结束 如果
        变量 连接竞六 : 网络连接 = 服务器竞.接受连接()
        如果 连接竞六.是否有效() == 假 则
            返回 222
        结束 如果
        客户端竞六.关闭()
        连接竞六.关闭()
        服务器竞.关闭()
        // 双族都通但端口已关闭：双路被拒后无效，不挂死
        变量 坏竞 : 网络连接 = 网络连接.连接服务器([[dualrefused.example]], 端口竞)
        如果 坏竞.是否有效() 则
            返回 223
        结束 如果
        如果 域名解析.设置域名服务器("", 0) == 假 则
            返回 224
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
out=$(timeout 30 qemu-aarch64 "$TMP/net" 2>"$TMP/err")
code=$?
set -e
[ "$code" = 0 ] && [ "$out" = "NET-OK" ] || {
    echo "FAIL net probe: code=$code out=$out err=$(cat "$TMP/err")"
    exit 1; }
echo "PASS 网络操作 TCP/UDP/信号/DNS/源地址/二进制/IPv6/缓存/CNAME/TC/源分槽/负缓存/IPv6域名服务器/连接竞速 --linux-static qemu 回环+假DNS (NET-OK)"
# accept4(242) 不是 accept(202)：Android app seccomp 对 accept
# 发 SIGSYS（真机 NX789J 实测）。mov x8,#imm 编码扫描兜底。
python3 - "$TMP/net" <<'PYEOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
insns = set(struct.unpack("<%dI" % (len(data) // 4),
                          data[:len(data) // 4 * 4]))
assert 0xD2800008 | (242 << 5) in insns, "accept4 (242) not in probe"
assert 0xD2800008 | (202 << 5) not in insns, "accept (202) still in probe"
# Connect race: ppoll (73) waits both attempts, getsockopt
# (209) reads SO_ERROR, fcntl (25) clears O_NONBLOCK.
for num, name in ((73, "ppoll"), (209, "getsockopt"),
                  (25, "fcntl")):
    assert 0xD2800008 | (num << 5) in insns, name + " not in probe"
print("accept4=242 present, accept=202 absent, "
      "ppoll=73/getsockopt=209/fcntl=25 present")
PYEOF
echo "PASS 接受连接走 accept4(242) 非 accept(202)，竞速走 ppoll/getsockopt/fcntl (结构断言)"

# resolv.conf 的 IPv6 nameserver 行：私有 net+mount 命名空间里
# 把假 DNS 绑到 ::1:53、resolv.conf 只写一行 IPv6 nameserver，
# 探针不显式设置服务器、靠 resolv.conf 解析。unshare 不可用
# 时跳过（显式 ::1 服务器上面已覆盖同族查询路径）。
cat >"$TMP/resolv.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        如果 域名解析.取域名服务器() != "" 则
            返回 11
        结束 如果
        如果 域名解析.解析主机([[test.example]]) != [[127.0.0.1]] 则
            返回 12
        结束 如果
        如果 域名解析.解析主机6([[v6.example]]) != [[2001:db8::5]] 则
            返回 13
        结束 如果
        控制台.输出行([[RESOLV-OK]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static "$TMP/resolv.t" -o "$TMP/resolv" \
    >"$TMP/resolv-build.log" 2>&1 || {
    cat "$TMP/resolv-build.log"; echo "FAIL resolv probe build"; exit 1; }
printf '# comment\n  nameserver   ::1  \n' >"$TMP/resolv.conf"
if unshare -rmn true 2>/dev/null; then
    set +e
    out=$(unshare -rmn sh -c '
        ip link set lo up 2>/dev/null || ifconfig lo up
        mount --bind "$1" /etc/resolv.conf || exit 21
        python3 "$2" 53 >"$3" 2>"$4" &
        dns=$!
        i=0
        while [ ! -s "$3" ] && [ "$i" -lt 50 ]; do
            sleep 0.1; i=$((i + 1))
        done
        timeout 20 qemu-aarch64 "$5"
        code=$?
        kill $dns 2>/dev/null
        exit $code
    ' sh "$TMP/resolv.conf" "$TMP/fake-dns.py" "$TMP/resolv-port" \
        "$TMP/resolv-dns.err" "$TMP/resolv" 2>"$TMP/resolv.err")
    code=$?
    set -e
    [ "$code" = 0 ] && [ "$out" = "RESOLV-OK" ] || {
        echo "FAIL resolv.conf IPv6 nameserver: code=$code out=$out err=$(cat "$TMP/resolv.err") dns=$(cat "$TMP/resolv-dns.err")"
        exit 1; }
    echo "PASS resolv.conf IPv6 nameserver 行 (unshare netns ::1:53 假DNS, RESOLV-OK)"
else
    echo "SKIP resolv.conf IPv6 nameserver (unshare 不可用)"
fi

# 连接竞速的真拒绝腿：外部监听器只绑一个族，另一族连接被
# 内核拒绝（RST），胜族必须照常连通。::1-only 监听时 A
# (127.0.0.1) 被拒、AAAA 胜（旧二进制只走 A 必失败）；
# 127.0.0.1-only 监听时 AAAA 被拒、A 胜。
cat >"$TMP/race-listener.py" <<'PYEOF'
import socket, sys
family = socket.AF_INET6 if sys.argv[1] == "6" else socket.AF_INET
srv = socket.socket(family, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("::1" if family == socket.AF_INET6 else "127.0.0.1", 0))
srv.listen(4)
srv.settimeout(30)
print(srv.getsockname()[1], flush=True)
conn, _ = srv.accept()
conn.settimeout(10)
data = conn.recv(1024)
conn.sendall(b"race-ok:" + data)
conn.close()
PYEOF
for fam in 6 4; do
    rm -f "$TMP/race-port"
    python3 "$TMP/race-listener.py" "$fam" >"$TMP/race-port" &
    RACE_PID=$!
    i=0
    while [ ! -s "$TMP/race-port" ] && [ "$i" -lt 50 ]; do
        sleep 0.1; i=$((i + 1))
    done
    RACE_PORT=$(cat "$TMP/race-port")
    cat >"$TMP/race.t" <<EOF
类 启动类
    @静态
    方法 启动方法(): 整数
        如果 域名解析.设置域名服务器([[127.0.0.1]], $DNS_PORT) == 假 则
            返回 11
        结束 如果
        变量 开始 : 长整数 = 时间操作.取当前时间戳()
        变量 客户端 : 网络连接 = 网络连接.连接服务器([[dual.example]], $RACE_PORT)
        如果 客户端.是否有效() == 假 则
            返回 12
        结束 如果
        如果 时间操作.取当前时间戳() - 开始 > 5000 则
            返回 13
        结束 如果
        如果 客户端.发送文本([[ping]]) == 假 则
            返回 14
        结束 如果
        如果 客户端.接收文本(1024) != [[race-ok:ping]] 则
            返回 15
        结束 如果
        客户端.关闭()
        控制台.输出行([[RACE-OK]])
        返回 0
    结束 方法
结束 类
EOF
    "$BIN" build-t --linux-static "$TMP/race.t" -o "$TMP/race" \
        >"$TMP/race-build.log" 2>&1 || {
        cat "$TMP/race-build.log"; echo "FAIL race probe build"; exit 1; }
    set +e
    out=$(timeout 20 qemu-aarch64 "$TMP/race" 2>"$TMP/race.err")
    code=$?
    set -e
    kill "$RACE_PID" 2>/dev/null || true
    wait "$RACE_PID" 2>/dev/null || true
    [ "$code" = 0 ] && [ "$out" = "RACE-OK" ] || {
        echo "FAIL connect race family $fam listener: code=$code out=$out err=$(cat "$TMP/race.err")"
        exit 1; }
    echo "PASS 连接竞速单族监听 (family $fam only, 另一族被拒, RACE-OK)"
done

# 无新 API 的 hello 不带网络原语：--linux text 仍在数 KB 内
# （gc-sections 只带可达原语，与 check-t-linux.sh 同判据）。
"$BIN" build-t --linux examples/t-linux/main.t -o "$TMP/hello" \
    >"$TMP/hello.log" 2>&1
hello_text=$(sed -n 's/.*(\([0-9]*\) text bytes.*/\1/p' \
    "$TMP/hello.log" | head -1)
[ -n "$hello_text" ] && [ "$hello_text" -lt 4096 ] || {
    echo "FAIL hello text bytes grew: $hello_text"; exit 1; }
echo "PASS hello 不带网络原语 (text $hello_text B)"

# 旧败腿：基线二进制（无 DNS/源地址/字节缓冲）必须失败本
# 检查；hello 两档产物须与基线逐字节一致。
if [ -n "${ASTER_OLD_NET:-}" ]; then
    if "$ASTER_OLD_NET" build-t stdlib-t-linux/控制台.t \
        stdlib-t-linux/时间操作.t stdlib-t-linux/网络操作.t \
        "$TMP/net.t" -o "$TMP/net-old" \
        >"$TMP/old-build.log" 2>&1 \
       && out=$(timeout 30 qemu-aarch64 "$TMP/net-old" 2>/dev/null) \
       && [ "$out" = "NET-OK" ]; then
        echo "FAIL baseline old binary unexpectedly passes net check"
        exit 1
    fi
    echo "PASS baseline old binary fails net check (old-fail/new-pass)"
    for form in --linux --linux-static; do
        "$ASTER_OLD_NET" build-t $form examples/t-linux/main.t \
            -o "$TMP/hello-old" >"$TMP/hello-old.log" 2>&1
        "$BIN" build-t $form examples/t-linux/main.t \
            -o "$TMP/hello-new" >"$TMP/hello-new.log" 2>&1
        cmp "$TMP/hello-old" "$TMP/hello-new" || {
            echo "FAIL hello $form not byte-identical to baseline"
            exit 1; }
        echo "PASS hello $form byte-identical to baseline"
    done
fi
echo "ALL PASS check-t-linux-net"
