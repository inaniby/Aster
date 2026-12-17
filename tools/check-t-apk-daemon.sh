#!/bin/sh
# Resident build-t-apk daemon (serve-t-apk, 2026-12-16): the
# daemon parent holds parsed .t programs, archive shells,
# extra-java, degrade models/fragments, derive-peers, D8
# classes, bootstrap AST and the program-codegen map as live
# objects keyed by the disk-cache keys; each build runs in a
# forked child that moves what it needs out of the store (fork
# COW keeps the parent pristine), and the parent refreshes the
# store between requests from the units the child stored.
# A resident miss falls back to the one-shot path, so daemon
# packages must be byte-identical to one-shot builds of the
# same inputs -- cold, hot, after a leaf edit and after a
# string edit -- and verify-t-apk must pass.
# Old-fail: a pre-daemon binary has no serve-t-apk command and
# no --daemon-socket client flag.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-daemon.XXXXXX")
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

# Capability probe.
"$ASTER" serve-t-apk --help 2>&1 | grep -q "serve-t-apk" \
    || fail "serve-t-apk --help missing"
"$ASTER" --help 2>&1 | grep -q "serve-t-apk" \
    || fail "usage lacks serve-t-apk"
pass "usage advertises serve-t-apk"

# Fixture: one @code leaf class + the window (same shape as
# check-t-apk-cache).
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.守护探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.守护探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
SOCK="$WORK/daemon.sock"
build_daemon() { # build_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache" \
        --package com.example.daemon_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "daemon build $1"; }
}
build_oneshot() { # build_oneshot <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.daemon_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "one-shot build $1"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

"$ASTER" serve-t-apk --socket "$SOCK" > "$WORK/daemon.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon.out"; fail "daemon socket never appeared"; }
    sleep 0.1
done

# Cold daemon build == one-shot --no-cache bytes; hot daemon
# build (resident objects) == cold bytes; both verify.
build_daemon "$WORK/cold.apk" "$WORK/cold.out"
build_oneshot "$WORK/oneshot.apk" "$WORK/oneshot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/oneshot.apk")" ] \
    || fail "daemon cold APK differs from one-shot APK"
build_daemon "$WORK/hot.apk" "$WORK/hot.out"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon hot APK differs from daemon cold APK"
grep -q "daemon replay" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "daemon hot build was not a no-change replay"; }
# Deleting the output and rebuilding unchanged still replays
# (the parent rewrites the stored bytes).
rm "$WORK/hot.apk"
build_daemon "$WORK/hot.apk" "$WORK/hot2.out"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon replay-after-delete APK differs from cold APK"
grep -q "daemon replay" "$WORK/hot2.out" \
    || fail "daemon replay-after-delete was not a replay"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "daemon hot APK verify"; }
pass "daemon cold/hot byte-identical to one-shot, verify PASS"

# Leaf edit through the daemon: bytes change, match one-shot.
sed 's/Color.red/Color.green/' "$WORK/leaf.t" > "$WORK/leaf2.t"
cp "$WORK/leaf.t" "$WORK/leaf.bak"
cp "$WORK/leaf2.t" "$WORK/leaf.t"
build_daemon "$WORK/edit.apk" "$WORK/edit.out"
[ "$(sha "$WORK/edit.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon edited APK identical to pre-edit APK"
build_oneshot "$WORK/edit-oneshot.apk" "$WORK/edit-oneshot.out"
[ "$(sha "$WORK/edit.apk")" = "$(sha "$WORK/edit-oneshot.apk")" ] \
    || fail "daemon edited APK differs from one-shot edited APK"
"$ASTER" verify-t-apk "$WORK/edit.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "daemon edited APK verify"; }
cp "$WORK/leaf.bak" "$WORK/leaf.t"
build_daemon "$WORK/back.apk" "$WORK/back.out"
[ "$(sha "$WORK/back.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon revert APK differs from cold APK"
pass "daemon leaf edit + revert byte-identical to one-shot, verify PASS"

# String-literal edit through the daemon.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe.t" "$WORK/probe.bak"
cp "$WORK/probe2.t" "$WORK/probe.t"
build_daemon "$WORK/str.apk" "$WORK/str.out"
build_oneshot "$WORK/str-oneshot.apk" "$WORK/str-oneshot.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-oneshot.apk")" ] \
    || fail "daemon string-edited APK differs from one-shot"
cp "$WORK/probe.bak" "$WORK/probe.t"
pass "daemon string edit byte-identical to one-shot"

# Status + shutdown over the socket protocol.
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
def rpc(obj):
    f.write((json.dumps(obj) + "\n").encode()); f.flush()
    return json.loads(f.readline())
assert rpc({"id": 1, "cmd": "ping"}).get("pong") is True
status = rpc({"id": 2, "cmd": "status"})["status"]
assert status["builds"] >= 5, status
assert status["replayHits"] >= 2, status
assert status["parsed"] >= 2, status
assert status["fragments"] >= 1, status
assert rpc({"id": 3, "cmd": "shutdown"}).get("shutdown") is True
print("status:", status)
PY
wait "$DAEMON_PID" || fail "daemon exited non-zero on shutdown"
DAEMON_PID=""
pass "daemon ping/status/shutdown protocol"

# Restart with preload from the warm disk cache: first build
# still byte-identical.
"$ASTER" serve-t-apk --socket "$SOCK" --cache-dir "$WORK/cache" \
    > "$WORK/daemon2.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon2.out"; fail "preload daemon socket never appeared"; }
    sleep 0.1
done
grep -q "resident store ready" "$WORK/daemon2.out" \
    || { cat "$WORK/daemon2.out"; fail "preload daemon did not report resident store"; }
build_daemon "$WORK/preload.apk" "$WORK/preload.out"
[ "$(sha "$WORK/preload.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "preload daemon APK differs from cold APK"
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
f.write(b'{"id":1,"cmd":"shutdown"}\n'); f.flush()
assert json.loads(f.readline()).get("shutdown") is True
PY
wait "$DAEMON_PID" || fail "preload daemon exited non-zero"
DAEMON_PID=""
pass "daemon preload from disk cache byte-identical"

# Merge regression (EC signing x resident replay): a fresh key
# directory generates an EC P-256 debug key through the daemon
# (not RSA), and swapping the key afterwards (keygen --force
# EC -> RSA -> EC) must invalidate the no-change replay: the
# key/cert files are replay deps, and the package cache key
# separates the algorithms via the certificate. A merge
# resolution that kept only the EC default (dropping the
# residentRecordDep lines) would replay the old-signed APK;
# one that kept only the daemon lines would generate RSA.
# Old-fail: a pre-EC daemon generates CERT.RSA here.
mkdir -p "$WORK/keys-fresh"
export ASTER_KEY_DIR="$WORK/keys-fresh"
"$ASTER" serve-t-apk --socket "$SOCK" > "$WORK/daemon3.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon3.out"; fail "key-swap daemon socket never appeared"; }
    sleep 0.1
done
cert_is() { # cert_is <apk> <CERT.EC|CERT.RSA>
    python3 -c 'import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
want = sys.argv[2]
other = "CERT.RSA" if want == "CERT.EC" else "CERT.EC"
assert "META-INF/" + want in names, names
assert "META-INF/" + other not in names, names' "$1" "$2"
}
build_daemon "$WORK/ec-gen.apk" "$WORK/ec-gen.out"
cert_is "$WORK/ec-gen.apk" CERT.EC \
    || fail "daemon fresh key dir did not generate an EC key"
build_daemon "$WORK/ec-gen2.apk" "$WORK/ec-gen2.out"
grep -q "daemon replay" "$WORK/ec-gen2.out" \
    || fail "daemon unchanged EC build was not a replay"
[ "$(sha "$WORK/ec-gen2.apk")" = "$(sha "$WORK/ec-gen.apk")" ] \
    || fail "daemon EC replay APK differs from EC cold APK"
pass "daemon fresh key dir generates EC P-256, replay hits"
"$ASTER" keygen --dir "$WORK/keys-fresh" --bits 2048 --force \
    > "$WORK/keygen-rsa.out" 2>&1 \
    || { cat "$WORK/keygen-rsa.out"; fail "keygen RSA swap"; }
build_daemon "$WORK/rsa-swap.apk" "$WORK/rsa-swap.out"
if grep -q "daemon replay" "$WORK/rsa-swap.out"; then
    fail "daemon replayed across EC->RSA key swap"
fi
cert_is "$WORK/rsa-swap.apk" CERT.RSA \
    || fail "daemon EC->RSA swap did not sign with RSA"
build_oneshot "$WORK/rsa-swap-oneshot.apk" "$WORK/rsa-swap-oneshot.out"
[ "$(sha "$WORK/rsa-swap.apk")" = "$(sha "$WORK/rsa-swap-oneshot.apk")" ] \
    || fail "daemon RSA-swap APK differs from one-shot"
"$ASTER" keygen --dir "$WORK/keys-fresh" --force \
    > "$WORK/keygen-ec.out" 2>&1 \
    || { cat "$WORK/keygen-ec.out"; fail "keygen EC swap"; }
build_daemon "$WORK/ec-swap.apk" "$WORK/ec-swap.out"
if grep -q "daemon replay" "$WORK/ec-swap.out"; then
    fail "daemon replayed across RSA->EC key swap"
fi
cert_is "$WORK/ec-swap.apk" CERT.EC \
    || fail "daemon RSA->EC swap did not sign with EC"
build_oneshot "$WORK/ec-swap-oneshot.apk" "$WORK/ec-swap-oneshot.out"
[ "$(sha "$WORK/ec-swap.apk")" = "$(sha "$WORK/ec-swap-oneshot.apk")" ] \
    || fail "daemon EC-swap APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/ec-swap.apk" > "$WORK/ec-swap.verify" 2>&1 \
    || { cat "$WORK/ec-swap.verify"; fail "daemon EC-swap APK verify"; }
pass "daemon key swap EC->RSA->EC invalidates replay, byte-identical to one-shot"
python3 - "$SOCK" <<'PYEOF'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
f.write(b'{"id":1,"cmd":"shutdown"}\n'); f.flush()
assert json.loads(f.readline()).get("shutdown") is True
PYEOF
wait "$DAEMON_PID" || fail "key-swap daemon exited non-zero"
DAEMON_PID=""
unset ASTER_KEY_DIR

# Old-fail: a pre-daemon binary has no serve-t-apk.
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" --help 2>&1 | grep -q "serve-t-apk"; then
        echo "SKIP: ASTER_OLD already has serve-t-apk; old-fail N/A"
    else
        pass "old-fail: pre-daemon binary has no serve-t-apk"
    fi
fi
echo "ALL PASS check-t-apk-daemon"
