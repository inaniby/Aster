#!/bin/sh
# Cold archive-load + d8-convert (2026-12-16): on the template
# cold build archive-load was 1,755 ms (android.jar slot
# 1,583 ms: the jar was inflated twice -- once for entry names,
# once for classes -- with a bit-by-bit Huffman decoder, then
# 5,981 classes parsed serially and the ~6.4 MB archive-body
# payload serialised serially) and d8-convert 1,158 ms
# (~1.8k packaged classes converted serially, red-black
# map/set per instruction per method). Now: one readZip per
# jar, 9-bit-table inflate + slicing-by-8 CRC, large-jar entry
# inflate + class parse in parallel into index slots, chunked
# archive-body payload, D8 decision scan serial + conversion
# parallel in input order, pc-indexed vectors in the D8
# simulator/emitter. No semantic change: packages must stay
# byte-identical across cold / hot / --no-cache /
# ASTER_T_JOBS=1 / ASTER_OLD, v1+v2+v3 signing and default
# events untouched. There is no old-fail shape for a pure CPU
# round; ASTER_OLD instead asserts byte equality against the
# pre-round binary, and the timing stages must be present.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-cad.XXXXXX")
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

# Isolated fresh EC P-256 debug key (the default).
export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.冷归档探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.冷归档探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
# Packaged dependency: D8 converts its classes on a cold build
# (archive bodies materialise on a D8 miss), and every build
# cold-loads android.jar (~6k classes) unless shells hit.
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --dependency "$WORK/deps" \
        --package com.example.cold_archive_d8_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

# Cold cached build: archive shells miss, D8 converts, both
# timing stages present, entries written.
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -Eq "archive shells 0 hit / [1-9][0-9]* miss \(chunked shell, lazy body\)" \
    "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build archive shells line missing"; }
grep -q "D8 subset converted" "$WORK/cold.out" \
    || fail "cold build did not convert packaged classes"
grep -q "aster timing: archive-load" "$WORK/cold.out" \
    || fail "no archive-load stage in cold log"
grep -q "aster timing: d8-convert" "$WORK/cold.out" \
    || fail "no d8-convert stage in cold log"
ls "$WORK/cache"/archive-body-*.bin > /dev/null \
    || fail "cold build wrote no archive-body entry"
ls "$WORK/cache"/d8-*.bin > /dev/null \
    || fail "cold build wrote no d8 entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: shells miss, D8 converted, stages present, verify PASS"

# Hot rebuild + --no-cache + serial jobs=1 cold (fresh cache):
# the parallel inflate/parse/convert must be byte-identical
# to the serial shape.
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit every archive shell"; }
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

# Corrupt every archive-body entry and evict the D8 entry:
# shells still hit, bodies fail closed to a source re-read,
# bytes unchanged (chunked body format corruption path).
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/archive-body-*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 200:
        data[200] ^= 0xFF
    open(path, "wb").write(data)
PY
rm -f "$WORK/cache"/d8-*.bin
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/body.apk" "$WORK/body.out"
[ "$(sha "$WORK/body.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-body rebuild APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/body.apk" > "$WORK/body.verify" 2>&1 \
    || { cat "$WORK/body.verify"; fail "corrupt-body APK verify"; }
pass "corrupt archive-body + d8 evict recomputes to identical bytes"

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
echo "ALL PASS check-t-apk-cold-archive-d8"
