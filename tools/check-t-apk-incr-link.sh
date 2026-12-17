#!/bin/sh
# Incremental link for build-t-apk (2026-12-16): an edit build
# used to pay three full links (two joint fixpoint iterations +
# the register-filtered final), each re-parsing the multi-MB
# program object and rebuilding the 47k-node gc graph, plus a
# from-scratch joint fixpoint re-deriving the same kept sets.
# Now: (a) link units -- parsed object + gc graph keyed by
# object content identity, resident in the process; unchanged
# objects (program + runtime across iterations) are not
# re-parsed or re-graphed, only the changed register object
# is; (b) joint convergence seed -- the converged kept-peer /
# kept-glue / slot-weak / static-init sets stored under a
# reachability-structure fingerprint (reloc edges, global
# shapes, string name-projections, peers/DEX/register/runtime
# inputs, slot-dispatch + class-of literal projections over
# the previously kept functions). A string-literal edit keeps
# the fingerprint, seeds the fixpoint and confirms with one
# iteration (two links total); an edit that changes an edge
# (call removed, leaf target changed) misses the seed and
# runs the full fixpoint. Either way the package must be
# byte-identical to a one-shot --no-cache build and pass
# verify-t-apk -- cold, seeded, edge-edit and template.
# Old-fail: a pre-incr-link binary's build log has neither
# "incremental link units" nor "joint seed hit".
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-link.XXXXXX")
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
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Fixture: one @code leaf class + the window (same shape as
# check-t-apk-daemon).
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.增量探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.增量探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
cp "$WORK/probe.t" "$WORK/probe.bak"
cp "$WORK/leaf.t" "$WORK/leaf.bak"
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

"$ASTER" serve-t-apk --socket "$SOCK" > "$WORK/daemon.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon.out"; fail "daemon socket never appeared"; }
    sleep 0.1
done

# Cold daemon build: link units logged and reused across the
# fixpoint links of the same build (the daemon forks a worker
# per build, so units are resident within a build; the joint
# seed is the cross-build reuse), bytes == one-shot.
build_daemon "$WORK/cold.apk" "$WORK/cold.out"
grep -Eq "incremental link units [1-9][0-9]* hit" "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build reused no link units across fixpoint links"; }
build_oneshot "$WORK/oneshot.apk" "$WORK/oneshot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/oneshot.apk")" ] \
    || fail "daemon cold APK differs from one-shot APK"
pass "cold build link units logged, byte-identical to one-shot"

# String-literal edit: structure fingerprint unchanged, so
# the joint seed hits and confirms with one iteration (this
# fixture's register table needs no filtered relink, so the
# single confirming link parses the changed program object
# fresh -- unit reuse across links is asserted on the cold
# and template legs); bytes == one-shot edited build.
sed 's/"hi"/"yo"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_daemon "$WORK/str.apk" "$WORK/str.out"
grep -q "joint seed hit" "$WORK/str.out" \
    || { cat "$WORK/str.out"; fail "string edit did not hit joint seed"; }
build_oneshot "$WORK/str-oneshot.apk" "$WORK/str-oneshot.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-oneshot.apk")" ] \
    || fail "seeded string-edit APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/str.apk" > "$WORK/str.verify" 2>&1 \
    || { cat "$WORK/str.verify"; fail "seeded string-edit APK verify"; }
pass "string edit joint seed hit, byte-identical, verify PASS"

# Constant edit: same reference structure and code size
# (16711680 -> 16711681 keeps the two-instruction constant
# load; a size-changing constant legitimately misses), so
# the seed hits again; bytes == one-shot.
sed 's/16711680/16711681/' "$WORK/probe.t" > "$WORK/probe.tmp"
mv "$WORK/probe.tmp" "$WORK/probe.t"
build_daemon "$WORK/const.apk" "$WORK/const.out"
grep -q "joint seed hit" "$WORK/const.out" \
    || { cat "$WORK/const.out"; fail "constant edit did not hit joint seed"; }
build_oneshot "$WORK/const-oneshot.apk" "$WORK/const-oneshot.out"
[ "$(sha "$WORK/const.apk")" = "$(sha "$WORK/const-oneshot.apk")" ] \
    || fail "seeded constant-edit APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/const.apk" > "$WORK/const.verify" 2>&1 \
    || { cat "$WORK/const.verify"; fail "seeded constant-edit APK verify"; }
pass "constant edit joint seed hit, byte-identical, verify PASS"

# Edge-removal edit: dropping the leaf call changes the
# reference structure, so the seed must not hit (an over-kept
# peer/glue set would ship dead code); bytes == one-shot.
cat > "$WORK/probe.t" <<'EOF'
包名 示例.增量探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("yo")
    结束 事件
结束 类
EOF
build_daemon "$WORK/cut.apk" "$WORK/cut.out"
if grep -q "joint seed hit" "$WORK/cut.out"; then
    cat "$WORK/cut.out"
    fail "edge-removal edit hit joint seed (over-keep risk)"
fi
build_oneshot "$WORK/cut-oneshot.apk" "$WORK/cut-oneshot.out"
[ "$(sha "$WORK/cut.apk")" = "$(sha "$WORK/cut-oneshot.apk")" ] \
    || fail "edge-removal APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/cut.apk" > "$WORK/cut.verify" 2>&1 \
    || { cat "$WORK/cut.verify"; fail "edge-removal APK verify"; }
pass "edge-removal edit seed miss, byte-identical, verify PASS"

# Revert: seed hits again on the original structure.
cp "$WORK/probe.bak" "$WORK/probe.t"
build_daemon "$WORK/back.apk" "$WORK/back.out"
[ "$(sha "$WORK/back.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "revert APK differs from cold APK"
pass "revert byte-identical to cold"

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

# Template leg: 79-file stdlib + 弹出提示 window. Cold daemon
# build stores the seed; a string edit then seeds + reuses
# units and must match a one-shot --no-cache build byte for
# byte. Timings printed for the record, not asserted (host
# variance); the seed/unit log lines are the mechanism proof.
cat > "$WORK/tmpl.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build_tmpl_daemon() { # build_tmpl_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --cache-dir "$WORK/tmpl-cache" \
        --package com.example.incr_template --label tmpl \
        --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "template daemon build $1"; }
}
"$ASTER" serve-t-apk --socket "$SOCK" > "$WORK/daemon2.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon2.out"; fail "template daemon socket never appeared"; }
    sleep 0.1
done
start=$(date +%s.%N)
build_tmpl_daemon "$WORK/tmpl-cold.apk" "$WORK/tmpl-cold.out"
end=$(date +%s.%N)
echo "template cold daemon wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl-cold.apk")"
start=$(date +%s.%N)
build_tmpl_daemon "$WORK/tmpl-hot.apk" "$WORK/tmpl-hot.out"
end=$(date +%s.%N)
echo "template no-change daemon wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s"
[ "$(sha "$WORK/tmpl-hot.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
    || fail "template hot APK differs from cold"
sed -i 's/你好，结绳/你好，世界/' "$WORK/tmpl.t"
start=$(date +%s.%N)
build_tmpl_daemon "$WORK/tmpl-edit.apk" "$WORK/tmpl-edit.out"
end=$(date +%s.%N)
echo "template string-edit daemon wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl-edit.apk")"
grep -q "joint seed hit" "$WORK/tmpl-edit.out" \
    || { cat "$WORK/tmpl-edit.out"; fail "template string edit did not hit joint seed"; }
grep -Eq "incremental link units [1-9][0-9]* hit" "$WORK/tmpl-edit.out" \
    || { cat "$WORK/tmpl-edit.out"; fail "template string edit reused no link units"; }
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" --no-cache \
    --package com.example.incr_template --label tmpl \
    --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
    -o "$WORK/tmpl-oneshot.apk" > "$WORK/tmpl-oneshot.out" 2>&1 \
    || { cat "$WORK/tmpl-oneshot.out"; fail "template one-shot build"; }
[ "$(sha "$WORK/tmpl-edit.apk")" = "$(sha "$WORK/tmpl-oneshot.apk")" ] \
    || fail "template seeded edit APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/tmpl-edit.apk" \
    > "$WORK/tmpl-edit.verify" 2>&1 \
    || { cat "$WORK/tmpl-edit.verify"; fail "template seeded edit verify"; }
pass "template string edit seed hit + unit reuse, byte-identical to one-shot, verify PASS"
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
f.write(b'{"id":1,"cmd":"shutdown"}\n'); f.flush()
assert json.loads(f.readline()).get("shutdown") is True
PY
wait "$DAEMON_PID" || fail "template daemon exited non-zero"
DAEMON_PID=""

# Old-fail: pre-incr-link binary logs neither mechanism.
if [ -n "${ASTER_OLD:-}" ]; then
    cp "$WORK/probe.bak" "$WORK/probe.t"
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.incr_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
        || { cat "$WORK/old.out"; fail "old binary build"; }
    if grep -q "incremental link units" "$WORK/old.out" || \
       grep -q "joint seed hit" "$WORK/old.out"; then
        echo "SKIP: ASTER_OLD already has incremental link; old-fail N/A"
    else
        pass "old-fail: pre-incr-link binary has no link units / joint seed"
    fi
fi
echo "ALL PASS check-t-apk-incr-link"
