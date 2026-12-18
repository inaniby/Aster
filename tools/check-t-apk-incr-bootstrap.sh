#!/bin/sh
# Incremental bootstrap segmented snapshot (2026-12-16): the
# post-merge bootstrap segment (4.8k functions + 30.8k
# globals on the template build) is cached as an index +
# item blob instead of a flat AST payload. A cache hit --
# one-shot from disk or resident in the daemon parent --
# parses only the index, computes the reachable closure
# from the program roots (carrier/JNI entries, gcWeak, peer
# register/glue, runtime/register TU mentions, runtimeInit
# and style-id globals, Java_ exports) and materialises
# just that subset in original order. Inspection modes
# that keep everything (--no-gc-sections here) materialise
# the whole segment. Packages must be byte-identical to
# cold and --no-cache builds throughout, v1+v2+v3 signing
# and default events untouched.
# Old-fail: a pre-segmented binary prints a plain
# "cache bootstrap hit" with no materialised counts.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-bootstrap.XXXXXX")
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

# Fixture: one @code leaf class + the window (same shape as
# check-t-apk-cache, so the bootstrap segment has peer glue
# to segment).
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.引导探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.引导探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <extra-flags> <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity $1 \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "build $2"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }
# Assert a segmented hit whose materialised counts are a
# strict subset of the segment totals.
assert_segmented_subset() { # <log>
    python3 - "$1" <<'PY' || fail "no segmented subset hit in $1"
import re, sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
m = re.search(r"cache bootstrap hit \(segmented (\d+)/(\d+) "
              r"functions, (\d+)/(\d+) globals materialised\)", text)
assert m, "no segmented hit line"
mat_fn, tot_fn, mat_gl, tot_gl = map(int, m.groups())
assert 0 < mat_fn < tot_fn, (mat_fn, tot_fn)
assert 0 < mat_gl < tot_gl, (mat_gl, tot_gl)
print(f"segmented {mat_fn}/{tot_fn} functions, "
      f"{mat_gl}/{tot_gl} globals")
PY
}

# Cold build stores the snapshot; hot build materialises a
# strict subset and is byte-identical to cold + --no-cache.
build "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
if grep -q "cache bootstrap hit" "$WORK/cold.out"; then
    fail "cold build unexpectedly hit bootstrap cache"
fi
ls "$WORK/cache"/bootstrap-*.bin > /dev/null \
    || fail "cold build wrote no bootstrap snapshot"
build "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
assert_segmented_subset "$WORK/hot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
build "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "one-shot segmented hit: subset materialised, bytes match cold/--no-cache, verify PASS"

# String-literal edit: bootstrap key unchanged, segmented
# hit again, bytes match a --no-cache build of the edit.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe.t" "$WORK/probe.bak"
cp "$WORK/probe2.t" "$WORK/probe.t"
build "--cache-dir $WORK/cache" "$WORK/str.apk" "$WORK/str.out"
assert_segmented_subset "$WORK/str.out"
[ "$(sha "$WORK/str.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "string-edited APK identical to pre-edit APK"
build "--no-cache" "$WORK/str-nocache.apk" "$WORK/str-nocache.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-nocache.apk")" ] \
    || fail "string-edited cached APK differs from --no-cache APK"
cp "$WORK/probe.bak" "$WORK/probe.t"
pass "string edit: segmented hit, bytes match --no-cache"

# Inspection mode keeps everything: --no-gc-sections
# materialises the whole segment, bytes match --no-cache
# with the same flag.
build "--cache-dir $WORK/cache --no-gc-sections" \
    "$WORK/full.apk" "$WORK/full.out"
python3 - "$WORK/full.out" <<'PY' || fail "no-gc-sections did not materialise all"
import re, sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
m = re.search(r"cache bootstrap hit \(segmented (\d+)/(\d+) "
              r"functions, (\d+)/(\d+) globals materialised\)", text)
assert m, "no segmented hit line"
mat_fn, tot_fn, mat_gl, tot_gl = map(int, m.groups())
assert mat_fn == tot_fn and mat_gl == tot_gl, m.groups()
PY
build "--no-cache --no-gc-sections" \
    "$WORK/full-nocache.apk" "$WORK/full-nocache.out"
[ "$(sha "$WORK/full.apk")" = "$(sha "$WORK/full-nocache.apk")" ] \
    || fail "no-gc-sections cached APK differs from --no-cache APK"
pass "--no-gc-sections: whole segment materialised, bytes match"

# Corrupt snapshot payload recomputes to identical bytes.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/bootstrap-*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 200:
        data[200] ^= 0xFF
    open(path, "wb").write(data)
PY
build "--cache-dir $WORK/cache" "$WORK/corrupt.apk" "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-snapshot APK differs from cold APK"
pass "corrupt bootstrap snapshot recomputes to identical bytes"

# Daemon: parent holds the snapshot index; the second build
# materialises the closure in the child, byte-identical to
# one-shot --no-cache. A string edit stays segmented.
SOCK="$WORK/daemon.sock"
build_daemon() { # build_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache-daemon" \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "daemon build $1"; }
}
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
build_daemon "$WORK/daemon1.apk" "$WORK/daemon1.out"
# No-change daemon build may replay without rerunning the
# bootstrap stage; the segmented assertion runs on the
# edited build below, which always rebuilds.
build_daemon "$WORK/daemon2.apk" "$WORK/daemon2.out"
[ "$(sha "$WORK/daemon2.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon APK differs from one-shot APK"
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe2.t" "$WORK/probe.t"
build_daemon "$WORK/daemon3.apk" "$WORK/daemon3.out"
assert_segmented_subset "$WORK/daemon3.out"
[ "$(sha "$WORK/daemon3.apk")" = "$(sha "$WORK/str.apk")" ] \
    || fail "daemon edited APK differs from one-shot edited APK"
cp "$WORK/probe.bak" "$WORK/probe.t"
stop_daemon
pass "daemon resident snapshot: segmented closure, bytes match one-shot"

# Old-fail: pre-segmented binary has no materialised counts.
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --cache-dir "$WORK/cache-old" \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old1.apk" > "$WORK/old1.out" 2>&1 \
        || { cat "$WORK/old1.out"; fail "old cold build"; }
    "$ASTER_OLD" build-t-apk --carrier activity \
        --cache-dir "$WORK/cache-old" \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old2.apk" > "$WORK/old2.out" 2>&1 \
        || { cat "$WORK/old2.out"; fail "old hot build"; }
    if grep -q "segmented" "$WORK/old2.out"; then
        echo "SKIP: ASTER_OLD already segmented; old-fail N/A"
    else
        grep -q "cache bootstrap hit" "$WORK/old2.out" \
            || { cat "$WORK/old2.out"; fail "old hot build did not hit bootstrap"; }
        pass "old-fail: pre-segmented binary materialises whole bootstrap"
    fi
fi
echo "ALL PASS check-t-apk-incr-bootstrap"
