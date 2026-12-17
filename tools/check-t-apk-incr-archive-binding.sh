#!/bin/sh
# Archive-load + binding-consume residency (2026-12-16): a hot
# one-shot template build still paid archive-load ~232 ms
# (android.jar shell deserialised serially, body bytes read +
# integrity-hashed although only a D8 miss reads them) and
# binding-consume ~164 ms (consumeRecords + @外部Java文件
# collection + dependency expansion recomputed, ~3.3k
# placeholder-trap log lines flushed fragment by fragment).
# Now: the "archive" entry is header + independently-interned
# class-shell chunks (parallel deserialisation, identical for
# any ASTER_T_JOBS), bodies live in a separate "archive-body"
# entry loaded only when the D8 unit misses (missing/corrupt
# body entry re-reads the archive from source), and
# consume+collect+expand is one "binding-consume" cache unit /
# resident daemon object keyed by the binding records, base
# dir, CLI dependencies and extra-java annotations, validated
# on every hit against the filesystem shape it read
# (dependency / extra-java existence + directory listings).
# Notes/trap/other-record logs are batched into single writes
# (same bytes and order). Mechanism proof in the log:
# "cache binding-consume hit|miss" and "archive shells N hit /
# M miss (chunked shell, lazy body)".
# Every leg must be byte-identical to a --no-cache one-shot
# build and pass verify-t-apk; apksigner (when present)
# independently verifies v1+v2+v3 (signing untouched).
# Old-fail: a pre-incr-archive-binding binary logs neither
# line and writes no binding-consume / archive-body entries.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
# Short work-dir name: the daemon socket path must fit
# sun_path (108) even under a deep worktree path.
WORK=$(mktemp -d "$REPO/build/check-ab.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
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

# Isolated fresh EC P-256 debug key (the default): the
# package must carry META-INF/CERT.EC and v1+v2+v3.
export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.归档绑定探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.归档绑定探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
cp "$WORK/probe.t" "$WORK/probe.bak"
# Packaged dependency directory: expansion reads the listing,
# D8 converts the packaged classes (archive bodies
# materialise on a D8 miss).
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
build_cache() { # build_cache <carrier> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier "$1" \
        --cache-dir "$WORK/cache-$1" \
        --dependency "$WORK/deps" \
        --package com.example.incr_ab_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "cached build $2"; }
}
build_oneshot() { # build_oneshot <carrier> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier "$1" --no-cache \
        --dependency "$WORK/deps" \
        --package com.example.incr_ab_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "one-shot build $2"; }
}

# Cold cached build, both carriers: binding-consume miss +
# archive shells miss, entries written, bytes == one-shot,
# EC v1 entry present, verify PASS.
for carrier in activity native; do
    build_cache "$carrier" "$WORK/$carrier.apk" "$WORK/$carrier-cold.out"
    grep -q "cache binding-consume miss" "$WORK/$carrier-cold.out" \
        || { cat "$WORK/$carrier-cold.out"; fail "$carrier cold build did not miss binding-consume"; }
    grep -Eq "archive shells 0 hit / [1-9][0-9]* miss \(chunked shell, lazy body\)" \
        "$WORK/$carrier-cold.out" \
        || { cat "$WORK/$carrier-cold.out"; fail "$carrier cold build archive shells line missing"; }
    ls "$WORK/cache-$carrier"/binding-consume-*.bin > /dev/null \
        || fail "$carrier cold build wrote no binding-consume entry"
    ls "$WORK/cache-$carrier"/archive-body-*.bin > /dev/null \
        || fail "$carrier cold build wrote no archive-body entry"
    build_oneshot "$carrier" "$WORK/$carrier-oneshot.apk" \
        "$WORK/$carrier-oneshot.out"
    [ "$(sha "$WORK/$carrier.apk")" = "$(sha "$WORK/$carrier-oneshot.apk")" ] \
        || fail "$carrier cold cached APK differs from one-shot APK"
    "$ASTER" verify-t-apk "$WORK/$carrier.apk" \
        > "$WORK/$carrier.verify" 2>&1 \
        || { cat "$WORK/$carrier.verify"; fail "$carrier cold APK verify"; }
    pass "$carrier cold: binding-consume + archive shells miss, entries written, byte-identical to one-shot, verify PASS"
done
python3 - "$WORK/activity.apk" <<'PY' || fail "cold APK lacks META-INF/CERT.EC (EC default)"
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
assert "META-INF/CERT.EC" in names, names
assert "META-INF/MANIFEST.MF" in names and "META-INF/CERT.SF" in names
PY

# Hot rebuild: binding-consume hit, every archive shell hit,
# bytes unchanged. ASTER_T_JOBS=1 (serial chunk merge) must
# produce the same bytes as the parallel load.
build_cache activity "$WORK/app.apk" "$WORK/hot.out"
grep -q "cache binding-consume hit" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit binding-consume"; }
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss \(chunked shell, lazy body\)" \
    "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit every archive shell"; }
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/activity.apk")" ] \
    || fail "hot APK differs from cold APK"
ASTER_T_JOBS=1 build_cache activity "$WORK/app.apk" "$WORK/hot-jobs1.out"
grep -q "cache binding-consume hit" "$WORK/hot-jobs1.out" \
    || fail "jobs=1 hot build did not hit binding-consume"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/activity.apk")" ] \
    || fail "jobs=1 hot APK differs from parallel hot APK"
pass "hot: binding-consume + archive shells hit, jobs=1 byte-identical"

# One-line string edit: binding records unchanged, so the
# binding unit still hits; bytes == edited one-shot.
sed 's/"hi"/"yo"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_cache activity "$WORK/app.apk" "$WORK/edit.out"
grep -q "cache binding-consume hit" "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "edit build did not hit binding-consume"; }
build_oneshot activity "$WORK/edit-oneshot.apk" "$WORK/edit-oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit-oneshot.apk")" ] \
    || fail "edited APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "edited APK verify"; }
cp "$WORK/app.apk" "$WORK/edit.apk"
pass "one-line edit: binding-consume hit, byte-identical, verify PASS"

# Dependency-directory change: the filesystem fingerprint
# must reject the cached expansion (binding-consume miss)
# and the new jar must enter the package exactly as a
# one-shot build of the same directory state.
cp "$REPO/依赖库/androidx/core-common-2.1.0.jar" "$WORK/deps/"
build_cache activity "$WORK/app.apk" "$WORK/depdir.out"
grep -q "cache binding-consume miss" "$WORK/depdir.out" \
    || { cat "$WORK/depdir.out"; fail "dep-dir change did not invalidate binding-consume"; }
build_oneshot activity "$WORK/depdir-oneshot.apk" "$WORK/depdir-oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/depdir-oneshot.apk")" ] \
    || fail "dep-dir-changed APK differs from one-shot"
# (Package bytes may legitimately stay identical: the added
# jar's classes are unused and pruned. The miss + one-shot
# byte equality above are the invalidation proof.)
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/depdir.verify" 2>&1 \
    || { cat "$WORK/depdir.verify"; fail "dep-dir APK verify"; }
cp "$WORK/app.apk" "$WORK/depdir.apk"
pass "dep-dir change: fingerprint invalidates binding-consume, byte-identical to one-shot"

# Evict the archive-body + D8 entries only: shells still hit,
# bodies materialise by re-reading the archives from source,
# byte-identically (a bad/missing body entry costs time,
# never a wrong package).
rm -f "$WORK/cache-activity"/archive-body-*.bin \
      "$WORK/cache-activity"/d8-*.bin
build_cache activity "$WORK/app.apk" "$WORK/body-evict.out"
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" \
    "$WORK/body-evict.out" \
    || { cat "$WORK/body-evict.out"; fail "body-evicted rebuild did not hit archive shells"; }
grep -q "archive body entry invalid" "$WORK/body-evict.out" \
    || { cat "$WORK/body-evict.out"; fail "body-evicted rebuild did not fall back to source re-read"; }
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/depdir.apk")" ] \
    || fail "body-evicted APK differs"
pass "archive-body evicted: shells hit, bodies re-read from source, byte-identical"

# Uppercase-extension dependency: expandDependencies matches
# .jar/.aar case-insensitively, so adding UPPER.JAR (a copy of
# an already-packaged jar: same classes, package may not
# change) must still invalidate the fingerprint -- a
# case-sensitive fingerprint would wrongly hit.
cp "$REPO/依赖库/androidx/core-common-2.1.0.jar" "$WORK/deps/UPPER.JAR"
build_cache activity "$WORK/app.apk" "$WORK/upper.out"
grep -q "cache binding-consume miss" "$WORK/upper.out" \
    || { cat "$WORK/upper.out"; fail "UPPER.JAR addition did not invalidate binding-consume"; }
build_oneshot activity "$WORK/upper-oneshot.apk" "$WORK/upper-oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/upper-oneshot.apk")" ] \
    || fail "UPPER.JAR APK differs from one-shot"
pass "UPPER.JAR dep-dir addition: fingerprint invalidates binding-consume, byte-identical to one-shot"

# Daemon leg: the resident binding object + archive shells
# serve an edit build; bytes == one-shot, status reports the
# binding store.
SOCK="$WORK/daemon.sock"
"$ASTER" serve-t-apk --socket "$SOCK" --cache-dir "$WORK/cache-activity" \
    > "$WORK/daemon.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon.out"; fail "daemon socket never appeared"; }
    sleep 0.1
done
sed 's/"yo"/"daemon"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe2.t" "$WORK/probe.t"
ASTER_TIMING=1 "$ASTER" build-t-apk --daemon-socket "$SOCK" \
    --carrier activity --cache-dir "$WORK/cache-activity" \
    --dependency "$WORK/deps" \
    --package com.example.incr_ab_probe --label probe \
    --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
    -o "$WORK/daemon.apk" > "$WORK/daemon-build.out" 2>&1 \
    || { cat "$WORK/daemon-build.out"; fail "daemon build"; }
grep -q "cache binding-consume hit" "$WORK/daemon-build.out" \
    || { cat "$WORK/daemon-build.out"; fail "daemon edit build did not hit binding-consume"; }
build_oneshot activity "$WORK/daemon-oneshot.apk" "$WORK/daemon-oneshot.out"
[ "$(sha "$WORK/daemon.apk")" = "$(sha "$WORK/daemon-oneshot.apk")" ] \
    || fail "daemon APK differs from one-shot"
python3 - "$SOCK" <<'PY' || fail "daemon status lacks binding store"
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
def rpc(obj):
    f.write((json.dumps(obj) + "\n").encode()); f.flush()
    return json.loads(f.readline())
status = rpc({"id": 1, "cmd": "status"})["status"]
assert status["binding"] >= 1, status
assert status["archives"] >= 1, status
assert rpc({"id": 2, "cmd": "shutdown"}).get("shutdown") is True
print("status:", status)
PY
wait "$DAEMON_PID" || fail "daemon exited non-zero on shutdown"
pass "daemon edit: resident binding-consume hit, byte-identical to one-shot"

# Independent verification: apksigner must accept v1+v2+v3
# when it is available on this host. --min-sdk-version 21
# forces the v1 check (see incr-package suite).
APKSIGNER=${APKSIGNER:-}
if [ -z "$APKSIGNER" ]; then
    APKSIGNER=$(command -v apksigner || true)
fi
if [ -z "$APKSIGNER" ]; then
    for cand in "$HOME"/workspace/toolchains/android-sdk/build-tools/*/apksigner; do
        [ -x "$cand" ] && APKSIGNER=$cand
    done
fi
if [ -n "$APKSIGNER" ] && [ -x "$APKSIGNER" ]; then
    "$APKSIGNER" verify --verbose --min-sdk-version 21 "$WORK/app.apk" \
        > "$WORK/apksigner.out" 2>&1 \
        || { cat "$WORK/apksigner.out"; fail "apksigner verify"; }
    grep -q "Verified using v1 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v1 not verified"; }
    grep -q "Verified using v2 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v2 not verified"; }
    grep -q "Verified using v3 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v3 not verified"; }
    pass "apksigner independently verifies v1+v2+v3"
else
    echo "SKIP: apksigner not found on this host"
fi

# Template leg: 79-file stdlib + 弹出提示 window. Cold, hot,
# one-line Toast edit, one-shot compare. Timings printed for
# the record, not asserted (host variance); the log lines
# are the proof.
cat > "$WORK/tmpl.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build_tmpl() { # build_tmpl <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        $1 \
        --package com.example.incr_ab_template --label tmpl \
        --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "template build $2"; }
}
tmpl_leg() { # tmpl_leg <name> <cache-args>
    start=$(date +%s.%N)
    build_tmpl "$2" "$WORK/tmpl.apk" "$WORK/tmpl-$1.out"
    end=$(date +%s.%N)
    echo "template $1 wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl.apk") load $(cut -d' ' -f1-3 /proc/loadavg)"
    grep -E "aster timing: (binding-consume|archive-load|archive-read|package\+sign) |timing-lap: (binding-|archive-slot android)|binding-consume (hit|miss)|archive shells" \
        "$WORK/tmpl-$1.out" || true
}
tmpl_leg cold "--cache-dir $WORK/tmpl-cache"
grep -q "cache binding-consume miss" "$WORK/tmpl-cold.out" \
    || fail "template cold did not miss binding-consume"
grep -Eq "archive shells 0 hit / [1-9][0-9]* miss" \
    "$WORK/tmpl-cold.out" \
    || fail "template cold archive shells line missing"
cp "$WORK/tmpl.apk" "$WORK/tmpl-cold.apk"
tmpl_leg hot "--cache-dir $WORK/tmpl-cache"
grep -q "cache binding-consume hit" "$WORK/tmpl-hot.out" \
    || fail "template hot did not hit binding-consume"
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" \
    "$WORK/tmpl-hot.out" \
    || fail "template hot did not hit every archive shell"
[ "$(sha "$WORK/tmpl.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
    || fail "template hot APK differs from cold"
sed -i 's/你好，结绳/你好，世界/' "$WORK/tmpl.t"
tmpl_leg edit "--cache-dir $WORK/tmpl-cache"
grep -q "cache binding-consume hit" "$WORK/tmpl-edit.out" \
    || fail "template edit did not hit binding-consume"
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" \
    "$WORK/tmpl-edit.out" \
    || fail "template edit did not hit every archive shell"
build_tmpl "--no-cache" "$WORK/tmpl-oneshot.apk" "$WORK/tmpl-oneshot.out"
[ "$(sha "$WORK/tmpl.apk")" = "$(sha "$WORK/tmpl-oneshot.apk")" ] \
    || fail "template edited APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/tmpl.apk" > "$WORK/tmpl.verify" 2>&1 \
    || { cat "$WORK/tmpl.verify"; fail "template edited verify"; }
if [ -n "$APKSIGNER" ] && [ -x "$APKSIGNER" ]; then
    "$APKSIGNER" verify --verbose --min-sdk-version 21 "$WORK/tmpl.apk" \
        > "$WORK/tmpl-apksigner.out" 2>&1 \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner verify"; }
    grep -q "Verified using v1 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v1"; }
    grep -q "Verified using v2 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v2"; }
    grep -q "Verified using v3 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v3"; }
fi
pass "template cold/hot/edit: binding-consume + archive shells hit, byte-identical to one-shot, verify PASS"

# Old-fail: pre-incr-archive-binding binary recomputes the
# binding consumption and loads archive payloads whole.
if [ -n "${ASTER_OLD:-}" ]; then
    cp "$WORK/probe.bak" "$WORK/probe.t"
    ASTER_TIMING=1 "$ASTER_OLD" build-t-apk --carrier activity \
        --cache-dir "$WORK/old-cache" \
        --dependency "$WORK/deps" \
        --package com.example.incr_ab_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
        || { cat "$WORK/old.out"; fail "old binary build"; }
    if grep -q "cache binding-consume" "$WORK/old.out" || \
       grep -q "archive shells" "$WORK/old.out"; then
        echo "SKIP: ASTER_OLD already has archive/binding residency; old-fail N/A"
    else
        pass "old-fail: pre-incr-archive-binding binary has no binding-consume unit or chunked archive shells"
    fi
    if ls "$WORK/old-cache"/binding-consume-*.bin > /dev/null 2>&1; then
        echo "SKIP: ASTER_OLD wrote a binding-consume entry; old-fail N/A"
    else
        pass "old-fail: pre-incr-archive-binding binary writes no binding-consume entry"
    fi
fi
echo "ALL PASS check-t-apk-incr-archive-binding"
