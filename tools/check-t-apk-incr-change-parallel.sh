#!/bin/sh
# Change-build multi-point parallelism (2026-12-16): the
# one-line-edit build had no single dominant stage left
# (package+sign, bootstrap-parse, codegen-compile, lower-t,
# parse-t, archive-load, peer-bootstrap, joint-link,
# bootstrap-closure, write-object all ~70-125 ms), so this
# line parallelises / overlaps at several points at once:
#   * tapkParallelFor / linkParallelFor grab work grains
#     dynamically instead of static contiguous chunks
#     (skewed item costs left stage tails on one worker);
#     lowest-index exception still rethrows.
#   * The android.jar platform shell prefetches on a
#     background thread after parse-t, overlapping the
#     serial lower-t, and joins at archive-load; the
#     program-codegen entry map prefetches after
#     archive-load and joins at codegen-entries-load.
#     Prefetch errors rethrow at the original load site,
#     so error precedence is unchanged (a .t parse error
#     still beats a missing android.jar).
#   * RSA CRT signing runs its two half-size
#     exponentiations concurrently; deflate runs the
#     greedy emission concurrently with the optimal
#     match search + DP and trials whole/split blocks
#     concurrently near the trial-tree top.
#   * registerInMemoryObject builds name sets in shards
#     and fills symbol/reloc tables by pre-sized slot.
# Every leg is byte-identical for any ASTER_T_JOBS
# (1 = serial control, prefetches off) and v1+v2+v3
# signing / default events are untouched.
# Old-fail: a pre-change-parallel binary prints no
# deflate-* timing laps under ASTER_TIMING=1.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-change-parallel.XXXXXX")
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
# package must carry v1+v2+v3.
export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.并行探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.并行探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
sed 's/"hi"/"hi2"/' "$WORK/probe.t" > "$WORK/probe2.t"

build() { # build <jobs> <cache> <src> <out.apk> <log>
    ASTER_T_JOBS=$1 ASTER_TIMING=1 "$ASTER" build-t-apk \
        --carrier activity --placeholder-externals \
        --cache-dir "$2" \
        --package com.example.parallel_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$3" -o "$4" > "$5" 2>&1 \
        || { cat "$5"; fail "build $4"; }
}

# Default jobs: cold / hot / one-line change, byte-stable,
# deflate laps present (the new-binary marker).
build 4 "$WORK/cache" "$WORK/probe.t" "$WORK/cold.apk" "$WORK/cold.out"
build 4 "$WORK/cache" "$WORK/probe.t" "$WORK/hot.apk" "$WORK/hot.out"
build 4 "$WORK/cache" "$WORK/probe2.t" "$WORK/change.apk" "$WORK/change.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
[ "$(sha "$WORK/cold.apk")" != "$(sha "$WORK/change.apk")" ] \
    || fail "change APK identical to cold APK (edit lost)"
grep -q "timing-lap: deflate-greedy-parse" "$WORK/change.out" \
    || { cat "$WORK/change.out"; fail "no deflate laps in change log"; }
grep -q "aster timing: archive-load" "$WORK/change.out" \
    || fail "no archive-load stage in change log"
grep -q "aster timing: codegen-entries-load" "$WORK/change.out" \
    || fail "no codegen-entries-load stage in change log"
"$ASTER" verify-t-apk "$WORK/change.apk" > "$WORK/change.verify" 2>&1 \
    || { cat "$WORK/change.verify"; fail "change APK verify"; }
pass "cold/hot byte-identical, change differs, verify PASS, deflate laps present"

# Serial control (ASTER_T_JOBS=1, prefetches off): the same
# cold -> change sequence in its own cache must produce
# byte-identical packages.
build 1 "$WORK/cache-serial" "$WORK/probe.t" \
    "$WORK/cold-serial.apk" "$WORK/cold-serial.out"
build 1 "$WORK/cache-serial" "$WORK/probe2.t" \
    "$WORK/change-serial.apk" "$WORK/change-serial.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/cold-serial.apk")" ] \
    || fail "serial cold APK differs from parallel cold APK"
[ "$(sha "$WORK/change.apk")" = "$(sha "$WORK/change-serial.apk")" ] \
    || fail "serial change APK differs from parallel change APK"
pass "ASTER_T_JOBS=1 serial control byte-identical (cold + change)"

# Error precedence with the platform prefetch armed: a .t
# parse error still wins over a missing android.jar, and a
# valid program still gets the named android.jar error at
# the archive stage.
cat > "$WORK/bad.t" <<'EOF'
包名 示例.并行探针
类 主窗口
    事件 主窗口:创建完毕(
EOF
if ASTER_T_JOBS=4 "$ASTER" build-t-apk --carrier activity \
        --android-jar /nonexistent/android.jar \
        --cache-dir "$WORK/cache-err" \
        --package com.example.parallel_probe --label probe \
        --so-name probe "$WORK/bad.t" -o "$WORK/err.apk" \
        > "$WORK/err1.out" 2>&1; then
    fail "parse-error build unexpectedly succeeded"
fi
grep -q "android.jar" "$WORK/err1.out" \
    && { cat "$WORK/err1.out"; fail "missing-jar error beat parse error"; }
pass "parse error beats missing android.jar (prefetch error deferred)"

if ASTER_T_JOBS=4 "$ASTER" build-t-apk --carrier activity \
        --android-jar /nonexistent/android.jar \
        --cache-dir "$WORK/cache-err" \
        --package com.example.parallel_probe --label probe \
        --so-name probe "$WORK/probe.t" -o "$WORK/err.apk" \
        > "$WORK/err2.out" 2>&1; then
    fail "missing-jar build unexpectedly succeeded"
fi
grep -q "android.jar from explicit path does not exist" "$WORK/err2.out" \
    || { cat "$WORK/err2.out"; fail "missing-jar error not named"; }
pass "missing android.jar still named at archive stage"

# Old-fail: the pre-change-parallel binary has no deflate
# timing laps.
if [ -n "${ASTER_OLD:-}" ] && [ -x "$ASTER_OLD" ]; then
    ASTER_T_JOBS=4 ASTER_TIMING=1 "$ASTER_OLD" build-t-apk \
        --carrier activity --placeholder-externals \
        --cache-dir "$WORK/cache-old" \
        --package com.example.parallel_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
        || { cat "$WORK/old.out"; fail "old binary build"; }
    if grep -q "timing-lap: deflate-" "$WORK/old.out"; then
        fail "old binary unexpectedly prints deflate laps"
    fi
    pass "old binary has no deflate laps (old-fail marker)"
fi

echo "ALL PASS: check-t-apk-incr-change-parallel"
