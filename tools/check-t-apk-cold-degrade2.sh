#!/bin/sh
# Cold degrade-leaves / degrade-fragments round 2 (2026-12-16):
# on the template cold build degrade-leaves was 561 ms of which
# degrade-fragments 497 ms (369 fragments, ~3k leaves). The
# fragment body still paid per-leaf / per-class repetition:
#  - TjLeafContext deep-copied tFields / tFieldStatic /
#    nestedTypes / holderByTarget maps into every leaf context
#    and again into every sub-context copy inside tj_lower.
#    They are shared immutable maps now (nestedTypes extends
#    copy-on-write); null = empty.
#  - tFieldsOf (base-chain walk) ran per leaf; class imports
#    were re-derived per synthetic record; each synthetic
#    record linearly scanned cls.members for its enclosing
#    member; the whole embeddedInline set was rebuilt per
#    fragment and linearly scanned per method and per
#    fragment-key prefix. All are indexed once per fragment /
#    once per build now.
#  - Fragment result hashes re-serialised every fragment
#    after the store serialisation; the hash is the stored
#    payload tag now, computed once by the load/compute path
#    (resident ingest hashes the payload bytes too).
#  - Cache store created the cache dir per entry and the
#    fragment writer reserved 32k intern buckets for ~3 KB
#    payloads; merge copied every leaf/result into the output
#    vectors instead of moving.
# No semantic change: packages must stay byte-identical across
# cold / hot / --no-cache / ASTER_T_JOBS=1 / ASTER_OLD, and a
# corrupt degrade entry must recompute to the same bytes
# (fragment keys changed once -- sorted inline material -- so
# old entries simply miss). v1+v2+v3 signing and default
# events untouched. No old-fail shape for a pure CPU round;
# ASTER_OLD asserts byte equality against the pre-round binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-cold-degrade2.XXXXXX")
cleanup() { rm -rf "$WORK"; }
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

export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

# Probe shapes the shared-map / index paths must preserve:
# whole-body code leaf, #field read through tFields, a mixed
# body (synthetic leaf + member index), an event body, and a
# second class so fragments/merges span owners.
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.冷降级探针
类 颜色工具
    变量 基准 : 整数 = 3
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
    方法 混合(值 : 整数) : 整数
        变量 结果 : 整数 = 值 + 基准
        code 结果 = #结果 + android.graphics.Color.green(#值);
        返回 结果
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.冷降级探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --package com.example.cold_degrade2_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -Eq "degrade cache hits=0 misses=[1-9][0-9]*" "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build degrade misses line missing"; }
grep -q "aster timing: degrade-fragments" "$WORK/cold.out" \
    || fail "no degrade-fragments stage in cold log"
grep -q "aster timing: degrade-leaves" "$WORK/cold.out" \
    || fail "no degrade-leaves stage in cold log"
ls "$WORK/cache"/degrade-*.bin > /dev/null \
    || fail "cold build wrote no degrade entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: degrade misses, stages present, entries written, verify PASS"

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -Eq "degrade cache hits=[1-9][0-9]* misses=0" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit every degrade fragment"; }
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/nocache.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-jobs1" \
    "$WORK/jobs1.apk" "$WORK/jobs1.out"
[ "$(sha "$WORK/jobs1.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
pass "hot / --no-cache / jobs=1 cold byte-identical"

# Corrupt every degrade fragment entry: load fails closed to a
# recompute, bytes unchanged (payload-tag hash path).
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/degrade-*.bin"):
    if "degrade-models" in path:
        continue
    data = bytearray(open(path, "rb").read())
    if len(data) > 60:
        data[60] ^= 0xFF
    open(path, "wb").write(data)
PY
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-degrade rebuild APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/corrupt.apk" > "$WORK/corrupt.verify" 2>&1 \
    || { cat "$WORK/corrupt.verify"; fail "corrupt-degrade APK verify"; }
pass "corrupt degrade entries recompute to identical bytes"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    pass "ASTER_OLD byte-identical cold+hot (pure CPU round)"
fi
echo "ALL PASS check-t-apk-cold-degrade2"
