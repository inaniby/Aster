#!/bin/sh
# Incremental traversal (2026-12-16): in the resident daemon a
# body-only edit re-lowers only the changed classes' steps and
# replays every other lower step's recorded segment; replayed
# functions arrive log-stripped with content hashes so the
# strip and codegen-key walks skip them, and the bootstrap key
# is a segment-fingerprint combination instead of a defined-name
# + type-table walk. Any signature-shaped edit changes the
# lower signature fingerprint and records afresh; any shape
# doubt falls back to a full recording lower. Packages must be
# byte-identical to one-shot --no-cache builds throughout.
# Old-fail: a pre-incremental-traversal daemon records/replays
# no lower segments (no "lower segment" log lines, no
# lowerSegments in status).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-traversal.XXXXXX")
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

# Fixture: @code leaf + base/derived classes + strings + event.
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.增量探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
类 问候基类
    变量 计数 : 整数 = 3
    方法 问候语() : 文本
        返回 "base-hello"
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.增量探针
类 主窗口 : 问候基类
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
        变量 语 : 文本 = 问候语()
    结束 事件
结束 类
EOF
SOCK="$WORK/daemon.sock"
build_daemon() { # build_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache" \
        --package com.example.incr_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "daemon build $1"; }
}
build_oneshot() { # build_oneshot <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.incr_probe --label probe \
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

start_daemon "$ASTER" "$WORK/daemon.out"
# Cold: records segments, byte-identical to one-shot.
build_daemon "$WORK/cold.apk" "$WORK/cold.out"
grep -q "lower segment record" "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build did not record lower segments"; }
build_oneshot "$WORK/oneshot.apk" "$WORK/oneshot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/oneshot.apk")" ] \
    || fail "daemon cold APK differs from one-shot APK"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold records lower segments, byte-identical to one-shot, verify PASS"

# Body-only edit in one class: replay, relowered < total,
# byte-identical to one-shot of the edited sources.
cp "$WORK/probe.t" "$WORK/probe.bak"
sed 's/"hi"/"yo-incremental"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_daemon "$WORK/edit.apk" "$WORK/edit.out"
grep -q "lower segment replay" "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "edited build did not replay lower segments"; }
python3 - "$WORK/edit.out" <<'PY'
import re, sys
log = open(sys.argv[1]).read()
m = re.search(r"lower segment replay (\d+)/(\d+) relowered (\d+)", log)
assert m, log
replayed, total, relowered = map(int, m.groups())
assert replayed > 0 and relowered < total, m.groups()
assert replayed + relowered == total, m.groups()
print("replay", replayed, "/", total, "relowered", relowered)
PY
[ "$(sha "$WORK/edit.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "edited APK identical to pre-edit APK"
build_oneshot "$WORK/edit-oneshot.apk" "$WORK/edit-oneshot.out"
[ "$(sha "$WORK/edit.apk")" = "$(sha "$WORK/edit-oneshot.apk")" ] \
    || fail "replayed edited APK differs from one-shot edited APK"
"$ASTER" verify-t-apk "$WORK/edit.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "edited APK verify"; }
pass "body edit replays segments, byte-identical to one-shot, verify PASS"

# Revert: replay again, bytes back to cold.
cp "$WORK/probe.bak" "$WORK/probe.t"
build_daemon "$WORK/back.apk" "$WORK/back.out"
grep -q "lower segment replay" "$WORK/back.out" \
    || { cat "$WORK/back.out"; fail "revert build did not replay lower segments"; }
[ "$(sha "$WORK/back.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "revert APK differs from cold APK"
pass "revert replays segments, bytes back to cold"

# Signature edit (new method): fingerprint changes, records
# afresh (no replay), still byte-identical to one-shot.
cp "$WORK/leaf.t" "$WORK/leaf.bak"
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.增量探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
    @静态
    方法 取绿(颜色 : 整数) : 整数
        code return android.graphics.Color.green(#颜色);
    结束 方法
结束 类
类 问候基类
    变量 计数 : 整数 = 3
    方法 问候语() : 文本
        返回 "base-hello"
    结束 方法
结束 类
EOF
build_daemon "$WORK/sig.apk" "$WORK/sig.out"
if grep -q "lower segment replay" "$WORK/sig.out"; then
    cat "$WORK/sig.out"
    fail "signature edit replayed segments across fingerprint change"
fi
grep -q "lower segment record" "$WORK/sig.out" \
    || { cat "$WORK/sig.out"; fail "signature edit did not record afresh"; }
build_oneshot "$WORK/sig-oneshot.apk" "$WORK/sig-oneshot.out"
[ "$(sha "$WORK/sig.apk")" = "$(sha "$WORK/sig-oneshot.apk")" ] \
    || fail "signature-edited APK differs from one-shot"
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "signature edit records afresh, byte-identical to one-shot"

# Status reports resident lower segments.
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
def rpc(obj):
    f.write((json.dumps(obj) + "\n").encode()); f.flush()
    return json.loads(f.readline())
status = rpc({"id": 1, "cmd": "status"})["status"]
assert status.get("lowerSegments", 0) > 0, status
print("status:", status)
PY
stop_daemon
pass "status reports lowerSegments, shutdown clean"

# Old-fail: a pre-incremental daemon has no lower segments.
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" --help 2>&1 | grep -q "serve-t-apk"; then
        start_daemon "$ASTER_OLD" "$WORK/daemon-old.out"
        "$ASTER_OLD" build-t-apk --daemon-socket "$SOCK" \
            --carrier activity --cache-dir "$WORK/cache-old" \
            --package com.example.incr_probe --label probe \
            --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
            -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
            || { cat "$WORK/old.out"; fail "old daemon build"; }
        if grep -q "lower segment" "$WORK/old.out"; then
            echo "SKIP: ASTER_OLD already has lower segments; old-fail N/A"
        else
            pass "old-fail: pre-incremental daemon records no lower segments"
        fi
        stop_daemon
    else
        pass "old-fail: pre-daemon binary has no serve-t-apk"
    fi
fi
echo "ALL PASS check-t-apk-incr-traversal"
