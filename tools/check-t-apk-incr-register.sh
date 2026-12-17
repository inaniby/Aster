#!/bin/sh
# Incremental register snapshots (2026-12-16): segment replay
# applies the captured registration delta (prelude prescan +
# registerClass for every class, plus each generic
# instantiation's registration inside segApply) instead of
# re-registering, gated on a register fingerprint covering
# declaration positions, @嵌入式代码 body text and class-level
# @code raw text beyond the signature fingerprint. A same-line
# body edit hits; a line-adding edit, an embedded-body edit or
# a @code edit misses (registration runs for real inside the
# replay, fresh snapshots captured); a signature edit records
# afresh. Packages must be byte-identical to one-shot
# --no-cache builds throughout.
# Old-fail: a pre-register-snapshot daemon prints no
# "lower register snapshot" lines and reports no
# lowerRegisterSnapshots in status.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-register.XXXXXX")
mkdir -p "$REPO/build"
DAEMON_PID=""
cleanup() {
    if [ -n "$DAEMON_PID" ]; then
        kill "$DAEMON_PID" 2>/dev/null || true
        wait "$DAEMON_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
if [ ! -x "$ASTER" ]; then
    echo "== building compiler (flock, serial) =="
    flock /tmp/aster-build.lock g++ -std=c++17 -O1 -Wall -Wextra \
        -Wpedantic -Werror -Isrc src/aster.cpp src/common/common.cpp \
        src/common/ast.cpp src/lexer/cn_lexer.cpp \
        src/parser/cn_parser.cpp src/parser/cn_formatter.cpp \
        src/sema/sema.cpp src/backend-aarch64/linker.cpp \
        src/packaging/packaging.cpp src/cli/cli.cpp src/ir/ir.cpp \
        src/ir/t_lowering.cpp src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp \
        src/backend-dex/tj_lower.cpp \
        src/parser/java_frontend/java_frontend.cpp \
        src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# Fixture: generic instantiation + @嵌入式代码 + @code member +
# base/derived classes + event, so registration has something
# to snapshot in both the prelude and segApply.
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.登记探针
类 盒子<模板类型1>
    变量 内容 : 模板类型1
    方法 取内容() : 模板类型1
        返回 内容
    结束 方法
结束 类
类 嵌入工具
    @静态
    @嵌入式代码
    方法 加倍(值 : 整数) : 整数
        code #值 * 2
    结束 方法
结束 类
类 代码成员
    @code
    public static int twice(int x) {
        return x * 2;
    }
    private int count;
    @end
结束 类
类 问候基类
    变量 计数 : 整数 = 3
    变量 文本盒 : 盒子<文本>? = 空
    方法 问候语() : 文本
        返回 "base-hello"
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.登记探针
类 主窗口 : 问候基类
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 双 : 整数 = 嵌入工具.加倍(21)
        变量 语 : 文本 = 问候语()
    结束 事件
结束 类
EOF
SOCK="$WORK/daemon.sock"
build_daemon() { # build_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache" \
        --package com.example.register_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "daemon build $1"; }
}
build_oneshot() { # build_oneshot <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.register_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "one-shot build $1"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }
start_daemon() { # start_daemon <bin> <log>
    "$1" serve-t-apk --socket "$SOCK" > "$2" 2>&1 &
    DAEMON_PID=$!
    i=0
    while [ ! -S "$SOCK" ]; do
        i=$((i + 1))
        [ "$i" -lt 100 ] || { cat "$2"; fail "daemon socket never appeared"; }
        sleep 0.1
    done
}
stop_daemon() {
    python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
f.write(b'{"id":1,"cmd":"shutdown"}\n'); f.flush()
assert json.loads(f.readline()).get("shutdown") is True
PY
    wait "$DAEMON_PID" || fail "daemon exited non-zero on shutdown"
    DAEMON_PID=""
}
check_same() { # check_same <daemon.apk> <tag>
    build_oneshot "$WORK/$2-oneshot.apk" "$WORK/$2-oneshot.out"
    [ "$(sha "$1")" = "$(sha "$WORK/$2-oneshot.apk")" ] \
        || fail "$2 daemon APK differs from one-shot APK"
    "$ASTER" verify-t-apk "$1" > "$WORK/$2.verify" 2>&1 \
        || { cat "$WORK/$2.verify"; fail "$2 APK verify"; }
}

start_daemon "$ASTER" "$WORK/daemon.out"
# Cold: records segments + register snapshots, byte-identical.
build_daemon "$WORK/cold.apk" "$WORK/cold.out"
grep -q "lower register snapshot record" "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build did not record register snapshot"; }
check_same "$WORK/cold.apk" cold
pass "cold records register snapshot, byte-identical to one-shot, verify PASS"

# Same-line body edit: snapshot hit (prelude + instantiation),
# segment replay, byte-identical to one-shot of edited sources.
cp "$WORK/probe.t" "$WORK/probe.bak"
sed 's/"hi"/"yo-register"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_daemon "$WORK/edit.apk" "$WORK/edit.out"
grep -q "lower register snapshot hit instantiations [1-9]" \
    "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "body edit did not hit register snapshot"; }
grep -q "lower segment replay" "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "body edit did not replay segments"; }
[ "$(sha "$WORK/edit.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "edited APK identical to pre-edit APK"
check_same "$WORK/edit.apk" edit
pass "same-line body edit hits register snapshot, byte-identical, verify PASS"

# Line-adding edit (positions shift, no new string literal --
# that would break the segment shape gate on counters, and in
# leaf.t, whose re-lowered steps carry no position-bearing
# notes): snapshot miss, segments still replay, registration
# fresh, byte-identical.
cp "$WORK/probe.bak" "$WORK/probe.t"
cp "$WORK/leaf.t" "$WORK/leaf.bak"
{ echo ""; cat "$WORK/leaf.bak"; } > "$WORK/leaf.t"
build_daemon "$WORK/lines.apk" "$WORK/lines.out"
grep -q "lower register snapshot miss" "$WORK/lines.out" \
    || { cat "$WORK/lines.out"; fail "line-adding edit did not miss register snapshot"; }
grep -q "lower segment replay" "$WORK/lines.out" \
    || { cat "$WORK/lines.out"; fail "line-adding edit did not replay segments"; }
check_same "$WORK/lines.apk" lines
pass "line-adding edit misses snapshot, replays segments, byte-identical"

# Same-line edit again from the new positions: hit again.
sed -i 's/"hi"/"hi-2"/' "$WORK/probe.t"
build_daemon "$WORK/lines2.apk" "$WORK/lines2.out"
grep -q "lower register snapshot hit" "$WORK/lines2.out" \
    || { cat "$WORK/lines2.out"; fail "edit after miss did not hit fresh snapshot"; }
check_same "$WORK/lines2.apk" lines2
cp "$WORK/probe.bak" "$WORK/probe.t"
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "fresh snapshot after miss hits on next same-line edit"

# Embedded-body edit (same line): register fingerprint changes,
# snapshot miss, embedded registration fresh, byte-identical.
sed 's/#值 \* 2/#值 * 3/' "$WORK/leaf.bak" > "$WORK/leaf.t"
build_daemon "$WORK/emb.apk" "$WORK/emb.out"
grep -q "lower register snapshot miss" "$WORK/emb.out" \
    || { cat "$WORK/emb.out"; fail "embedded-body edit did not miss register snapshot"; }
check_same "$WORK/emb.apk" emb
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "embedded-body edit misses snapshot, byte-identical"

# @code raw-text edit (same line): snapshot miss, byte-identical.
sed 's/return x \* 2;/return x * 3;/' "$WORK/leaf.bak" > "$WORK/leaf.t"
build_daemon "$WORK/code.apk" "$WORK/code.out"
grep -q "lower register snapshot miss" "$WORK/code.out" \
    || { cat "$WORK/code.out"; fail "@code edit did not miss register snapshot"; }
check_same "$WORK/code.apk" code
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "@code edit misses snapshot, byte-identical"

# Signature edit (new method): records afresh, byte-identical.
cat >> "$WORK/leaf.t" <<'EOF'
类 新增类
    方法 新方法() : 整数
        返回 7
    结束 方法
结束 类
EOF
build_daemon "$WORK/sig.apk" "$WORK/sig.out"
grep -q "lower register snapshot record" "$WORK/sig.out" \
    || { cat "$WORK/sig.out"; fail "signature edit did not record afresh"; }
check_same "$WORK/sig.apk" sig
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "signature edit records afresh, byte-identical"

# Status reports resident register snapshots.
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
def rpc(obj):
    f.write((json.dumps(obj) + "\n").encode()); f.flush()
    return json.loads(f.readline())
status = rpc({"id": 1, "cmd": "status"})["status"]
assert status.get("lowerRegisterSnapshots", 0) > 0, status
assert status.get("lowerInstantiationSnapshots", 0) > 0, status
print("status:", status)
PY
stop_daemon
pass "status reports register snapshots, shutdown clean"

# Old-fail: a pre-register-snapshot daemon has no snapshot lines.
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" --help 2>&1 | grep -q "serve-t-apk"; then
        start_daemon "$ASTER_OLD" "$WORK/daemon-old.out"
        "$ASTER_OLD" build-t-apk --daemon-socket "$SOCK" \
            --carrier activity --cache-dir "$WORK/cache-old" \
            --package com.example.register_probe --label probe \
            --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
            -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
            || { cat "$WORK/old.out"; fail "old daemon build"; }
        if grep -q "lower register snapshot" "$WORK/old.out"; then
            echo "SKIP: ASTER_OLD already has register snapshots; old-fail N/A"
        else
            pass "old-fail: pre-snapshot daemon records no register snapshot"
        fi
        stop_daemon
    else
        pass "old-fail: pre-daemon binary has no serve-t-apk"
    fi
fi
echo "ALL PASS check-t-apk-incr-register"
