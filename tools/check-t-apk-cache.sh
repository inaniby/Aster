#!/bin/sh
# build-t-apk incremental cache (2026-12-15): the 79-file stdlib
# template build took 70.5 s cold with no reuse between builds
# (结绳 incremental is ~1 s). Cache units, each keyed by input
# content hashes + relevant flags + the compiler binary hash:
#   archive     per dependency archive / android.jar parse
#   extra-java  the extra_java compile (table shells replayed)
#   degrade     per-.t-class leaf-degrade fragment (member result,
#               whole/synthetic leaves, inventory deltas); the key
#               covers the class file, its base chain, embedded
#               @code entries, synthetic records, the peer/model
#               maps fingerprint and the binding-table fingerprint
#   d8          dependency-archive DEX conversion
#   runtime-tu  the runtime TU object
# Phase 2 units (same keying discipline):
#   degrade-models  pass-1 names + pass-2 peer models; key is the
#               program signature fingerprint (member signatures,
#               no bodies) + table fingerprint + package
#   derive-peers    peers + the exact result.functions mutation
#               delta (rewritten bodies, appended externals,
#               erased placeholders) + captured log
#   bootstrap       post-merge bootstrap functions/globals AST
#   program-codegen per-function CompiledFunction map; key is
#               tables fingerprint + serialised function AST, so
#               a one-line body edit misses one function
#   register-tu     register TU object (both register sources)
#   joint-link      .so bytes + GcReport per fixpoint iteration
# A body-only edit (string literal) hits degrade-models,
# derive-peers and bootstrap, misses one codegen function and
# the joint link (program object changed).
# Phase 3 units/mechanisms (same keying discipline):
#   dex-prune   joint prune result per fixpoint iteration; key
#               is the dexClasses component fingerprint (carrier
#               options + derive/extra-java/d8 keys + runnable)
#               plus every joint option
#   archive payloads are shell + lazy body sections (constant
#               pools / method code materialise only on a d8
#               miss), strings intern per payload, and cache
#               keying/integrity uses a fast 128-bit hash instead
#               of SHA-256 (payload verification was ~1.3 s of
#               the phase-2 hot build)
# Phase 4 (parallelism + key-material hashing): independent
# cache work runs on worker threads -- .t file parses, archive
# loads, degrade fragment loads, per-function codegen keys/hit
# copies, chunked bootstrap/program-codegen/d8 payload
# deserialisation -- with serial index-ordered merges, so the
# package is byte-identical for any ASTER_T_JOBS (1 = serial
# control). Key material streams into the hasher instead of
# building multi-MB strings; maps/derive fingerprints compose
# from upstream cache keys (models + fragment keys).
# Entries live in --cache-dir (default .aster-t-cache next to the
# output APK; ASTER_CACHE_DIR overrides, --no-cache disables).
# Every entry carries a payload integrity tag; a corrupt or mismatched
# entry is a miss and the unit recomputes -- never a wrong package.
# ASTER_TIMING=1 prints per-stage timings for profiling.
# Old-fail: ASTER_OLD (pre-cache binary) has no --no-cache in its
# usage and writes no cache directory on a build.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-cache.XXXXXX")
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

# Fixture: one @code leaf class (degrade fragment) + the window.
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.缓存探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.缓存探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <extra-flags> <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity $1 \
        --package com.example.cache_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "build $2"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Capability probe: the new binary advertises the cache flags.
"$ASTER" build-t-apk --help 2>&1 | grep -q -- "--no-cache" \
    || fail "usage lacks --no-cache"
"$ASTER" build-t-apk --help 2>&1 | grep -q -- "--cache-dir" \
    || fail "usage lacks --cache-dir"
pass "usage advertises --no-cache/--cache-dir"

# Cold build populates the cache; hot build hits and is
# byte-identical; both verify.
build "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "degrade cache hits=0 misses=" "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build not all-miss"; }
[ -d "$WORK/cache" ] || fail "cold build wrote no cache dir"
build "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -Eq "degrade cache hits=[1-9][0-9]* misses=0" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit degrade cache"; }
grep -q "cache runtime-tu hit" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit runtime-tu cache"; }
grep -q "cache program-object hit" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit program-object cache"; }
grep -q "cache package hit" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit package cache"; }
for unit in degrade-models derive-peers bootstrap register-tu joint-link dex-prune; do
    grep -q "cache $unit hit" "$WORK/hot.out" \
        || { cat "$WORK/hot.out"; fail "hot build did not hit $unit cache"; }
done
grep -Eq "cache program-codegen [1-9][0-9]* hit / 0 miss" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not fully hit program-codegen cache"; }
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "cold/hot byte-identical, all cache units hit, verify PASS"

# --no-cache: no cache reads/writes, same bytes.
build "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
if grep -q "cache .* hit\|degrade cache" "$WORK/nocache.out"; then
    fail "--no-cache still reported cache activity"
fi
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
pass "--no-cache byte-identical, no cache activity"

# Editing one line invalidates only the edited class's fragment
# and the output reflects the edit; a --no-cache build of the
# edited input is byte-identical to the cached one.
sed 's/Color.red/Color.green/' "$WORK/leaf.t" > "$WORK/leaf2.t"
cp "$WORK/leaf.t" "$WORK/leaf.bak"
cp "$WORK/leaf2.t" "$WORK/leaf.t"
build "--cache-dir $WORK/cache" "$WORK/edit.apk" "$WORK/edit.out"
grep -Eq "degrade cache hits=[1-9][0-9]* misses=1" "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "edit did not invalidate exactly one fragment"; }
[ "$(sha "$WORK/edit.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "edited APK identical to pre-edit APK"
build "--no-cache" "$WORK/edit-nocache.apk" "$WORK/edit-nocache.out"
[ "$(sha "$WORK/edit.apk")" = "$(sha "$WORK/edit-nocache.apk")" ] \
    || fail "edited cached APK differs from edited --no-cache APK"
"$ASTER" verify-t-apk "$WORK/edit.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "edited APK verify"; }
cp "$WORK/leaf.bak" "$WORK/leaf.t"
pass "one-line edit: one fragment miss, bytes match --no-cache, verify PASS"

# Editing a string literal in a method body: signature-keyed
# units (degrade-models, derive-peers, bootstrap) still hit,
# program-codegen misses at most the edited function (a
# string literal lives in a global, so it may miss none), and the
# cached bytes match a --no-cache build of the edited input.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe.t" "$WORK/probe.bak"
cp "$WORK/probe2.t" "$WORK/probe.t"
build "--cache-dir $WORK/cache" "$WORK/str.apk" "$WORK/str.out"
for unit in degrade-models derive-peers bootstrap; do
    grep -q "cache $unit hit" "$WORK/str.out" \
        || { cat "$WORK/str.out"; fail "string edit did not hit $unit cache"; }
done
grep -Eq "cache program-codegen [1-9][0-9]* hit / [0-9] miss" "$WORK/str.out" \
    || { cat "$WORK/str.out"; fail "string edit codegen misses not small"; }
[ "$(sha "$WORK/str.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "string-edited APK identical to pre-edit APK"
build "--no-cache" "$WORK/str-nocache.apk" "$WORK/str-nocache.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-nocache.apk")" ] \
    || fail "string-edited cached APK differs from --no-cache APK"
cp "$WORK/probe.bak" "$WORK/probe.t"
pass "string-literal edit: models/derive/bootstrap hit, bytes match --no-cache"

# Archive lazy bodies: with only the d8 and dex-prune entries
# removed, archives hit as shells and the D8 converter must
# materialise constant pools / method code from the payload
# body sections; bytes stay identical to the cold build.
rm -f "$WORK/cache"/d8-*.bin "$WORK/cache"/dex-prune-*.bin
build "--cache-dir $WORK/cache" "$WORK/lazy.apk" "$WORK/lazy.out"
grep -q "cache archive hit" "$WORK/lazy.out" \
    || { cat "$WORK/lazy.out"; fail "lazy build did not hit archive cache"; }
if grep -q "cache d8 hit" "$WORK/lazy.out"; then
    fail "lazy build unexpectedly hit d8 cache"
fi
[ "$(sha "$WORK/lazy.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "lazy-body APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/lazy.apk" > "$WORK/lazy.verify" 2>&1 \
    || { cat "$WORK/lazy.verify"; fail "lazy APK verify"; }
pass "archive lazy bodies: d8 miss materialises, bytes identical, verify PASS"

# Corrupt cache entries fall back to recompute, never a wrong
# package: flip a payload byte in every entry.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 100:
        data[100] ^= 0xFF
    open(path, "wb").write(data)
PY
build "--cache-dir $WORK/cache" "$WORK/corrupt.apk" "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-cache APK differs from cold APK"
pass "corrupt cache entries recompute to identical bytes"

# ASTER_TIMING=1 stage timings are available as a diagnostic.
ASTER_TIMING=1 "$ASTER" build-t-apk --carrier activity \
    --cache-dir "$WORK/cache" \
    --package com.example.cache_probe --label probe \
    --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$WORK/timing.apk" \
    > "$WORK/timing.out" 2>&1 \
    || { cat "$WORK/timing.out"; fail "timing build"; }
grep -q "aster timing: degrade-leaves" "$WORK/timing.out" \
    || fail "ASTER_TIMING=1 printed no degrade-leaves stage"
grep -q "aster timing: package+sign" "$WORK/timing.out" \
    || fail "ASTER_TIMING=1 printed no package stage"
pass "ASTER_TIMING=1 stage timings"

# Phase 4 parallelism determinism: a many-file fixture (32 leaf
# classes, so parse/fragment/archive/codegen paths actually
# split across workers) built cold+hot with default jobs and
# cold with ASTER_T_JOBS=1 must be byte-identical, and a
# jobs=1 hot build must hit the parallel-written cache.
mkdir -p "$WORK/many"
MANY=""
i=0
while [ $i -lt 32 ]; do
    cat > "$WORK/many/leaf$i.t" <<EOF
包名 示例.并行探针
类 工具$i
    @静态
    方法 取值$i(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色) + $i;
    结束 方法
结束 类
EOF
    MANY="$MANY $WORK/many/leaf$i.t"
    i=$((i + 1))
done
cat > "$WORK/many/main.t" <<'EOF'
包名 示例.并行探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 工具0.取值0(16711680) + 工具31.取值31(255)
    结束 事件
结束 类
EOF
many_build() { # many_build <jobs> <cache-dir> <out.apk> <log>
    ASTER_T_JOBS=$1 "$ASTER" build-t-apk --carrier activity \
        --cache-dir "$2" \
        --package com.example.parallel_probe --label probe \
        --so-name probe $MANY "$WORK/many/main.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "many build $3"; }
}
many_build 4 "$WORK/cache-many" "$WORK/many-cold.apk" "$WORK/many-cold.out"
many_build 4 "$WORK/cache-many" "$WORK/many-hot.apk" "$WORK/many-hot.out"
many_build 1 "$WORK/cache-many-serial" "$WORK/many-serial.apk" "$WORK/many-serial.out"
many_build 1 "$WORK/cache-many" "$WORK/many-hot-serial.apk" "$WORK/many-hot-serial.out"
[ "$(sha "$WORK/many-cold.apk")" = "$(sha "$WORK/many-hot.apk")" ] \
    || fail "parallel hot APK differs from parallel cold APK"
[ "$(sha "$WORK/many-cold.apk")" = "$(sha "$WORK/many-serial.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
[ "$(sha "$WORK/many-cold.apk")" = "$(sha "$WORK/many-hot-serial.apk")" ] \
    || fail "ASTER_T_JOBS=1 hot APK differs from parallel cold APK"
"$ASTER" verify-t-apk "$WORK/many-hot.apk" > "$WORK/many.verify" 2>&1 \
    || { cat "$WORK/many.verify"; fail "many hot APK verify"; }
pass "phase4 parallel/serial byte-identical (32 leaf classes), verify PASS"

# Old-fail: a pre-cache binary has no --no-cache and writes no
# cache directory (second build is a full rebuild).
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--no-cache"; then
        echo "SKIP: ASTER_OLD already has the cache; old-fail N/A"
    else
        "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.cache_probe --label probe \
            --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
            -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
            || { cat "$WORK/old.out"; fail "old binary build"; }
        if grep -q "degrade cache" "$WORK/old.out"; then
            fail "old binary unexpectedly reported a degrade cache"
        fi
        [ ! -d "$WORK/.aster-t-cache" ] \
            || fail "old binary unexpectedly wrote a cache dir"
        pass "old-fail: pre-cache binary has no cache (full rebuild)"
    fi
fi
echo "ALL PASS check-t-apk-cache"
