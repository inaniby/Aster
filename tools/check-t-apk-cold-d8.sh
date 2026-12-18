#!/bin/sh
# Cold d8-convert CPU round (2026-12-16): on the template cold
# build d8-convert was 379 ms (1930 classes / 17258 methods).
# The converter allocated per instruction several times over:
# stack-vector copies in the simulator (by-value stackEffect,
# vector-per-pc stack-before, targets vector), constant-pool
# string copies on every field/invoke in simulation + layout +
# emission, parameter-kind vectors per invoke, fixup strings
# rebuilt on every fixpoint iteration, dup-family vector/set/
# map, a std::map for debug positions, and a red-black map/set
# scan over all input classes. Now: constant-pool references
# are string views, parameter kinds sit in a small inline
# buffer, stack-before states live in one flat arena, the
# simulator reuses scratch buffers, the first fixpoint
# iteration only counts code units (fixup strings and switch
# payload keys materialise on the confirming iteration),
# falls-through is read off the opcode instead of re-running
# the simulation, dup uses thread-local scratch, debug
# positions sort+unique, and the input scan is hash-based.
# No semantic change: packages must stay byte-identical across
# cold / hot / --no-cache / ASTER_T_JOBS=1 / ASTER_OLD and a
# corrupt d8 cache entry must recompute to the same bytes.
# v1+v2+v3 signing and default events untouched. Pure CPU
# round: no old-fail shape; ASTER_OLD asserts byte equality
# against the pre-round binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-cd8.XXXXXX")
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

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.冷D8探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.冷D8探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
# Packaged dependencies with real method bodies (switches, dup
# family, field/invoke refs, handlers): D8 converts their
# classes on a cold build.
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
cp "$REPO/依赖库/androidx/constraintlayout-core-1.0.4.jar" "$WORK/deps/"
cp "$REPO/依赖库/androidx/collection-1.1.0.jar" "$WORK/deps/"
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --dependency "$WORK/deps" \
        --package com.example.cold_d8_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "D8 subset converted" "$WORK/cold.out" \
    || fail "cold build did not convert packaged classes"
grep -q "aster timing: d8-convert" "$WORK/cold.out" \
    || fail "no d8-convert stage in cold log"
ls "$WORK/cache"/d8-*.bin > /dev/null \
    || fail "cold build wrote no d8 entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: D8 converted, stage present, verify PASS"

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/nocache.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cold APK"
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-jobs1" \
    "$WORK/jobs1.apk" "$WORK/jobs1.out"
[ "$(sha "$WORK/jobs1.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
pass "hot / --no-cache / jobs=1 cold byte-identical"

# Corrupt the d8 entry: load fails closed to a recompute,
# bytes unchanged.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/d8-*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 200:
        data[200] ^= 0xFF
    open(path, "wb").write(data)
PY
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-d8 rebuild APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/corrupt.apk" > "$WORK/corrupt.verify" 2>&1 \
    || { cat "$WORK/corrupt.verify"; fail "corrupt-d8 APK verify"; }
pass "corrupt d8 entry recomputes to identical bytes"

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
echo "ALL PASS check-t-apk-cold-d8"
