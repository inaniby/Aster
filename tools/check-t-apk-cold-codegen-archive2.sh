#!/bin/sh
# Cold codegen-compile / archive-load / codegen-store round 2
# (2026-12-16): on the template cold build those stages were
# 822 / 796 / 106 ms after round 1 (parallel archive inflate+
# parse, parallel codegen misses). Round 2 is allocation and
# table shape, no semantic change:
#  - compileProgram signature tables are hash tables with
#    reserved buckets (slices + merge destinations) instead
#    of ~15 red-black trees over 13k functions + 34k globals;
#    Sema/Codegen lookups follow. Tables nobody read (extern
#    globals, pointer/bool-return sets, per-parameter flag
#    maps) are no longer built or passed. The unknown-name
#    suggestion sorts its candidates, keeping the old
#    sorted-map tie-break (pinned by the .ast probes below).
#  - Archive class parse: ASCII fast path in modified-UTF-8
#    decode, constant-pool strings by reference, annotation
#    move-insert, vector reserves; entry names move out of
#    the zip entries instead of copying; inflate refills its
#    bit buffer a word at a time and reuses Huffman buffers
#    across blocks.
#  - Chunked cache payloads store in parts (hash + write in
#    order, no serial joining memcpy of the multi-MB
#    payload); unique-per-item strings (class sha256/origin,
#    codegen key/name) skip interning; the program-codegen
#    payload is interned (reloc symbols repeat) with the
#    ingest side to match, and intern-table reserves scale
#    to the chunk instead of a flat 32k buckets.
# Packages must stay byte-identical across cold / hot /
# --no-cache / ASTER_T_JOBS=1 / ASTER_OLD, v1+v2+v3 signing
# and default events untouched. Pure CPU round: no old-fail
# shape; ASTER_OLD asserts byte equality against the
# pre-round binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-cca2.XXXXXX")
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
包名 示例.冷代码探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.冷代码探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --dependency "$WORK/deps" \
        --package com.example.cold_codegen_archive2_probe \
        --label probe --so-name probe \
        "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
for stage in archive-load codegen-compile codegen-store; do
    grep -q "aster timing: $stage" "$WORK/cold.out" \
        || fail "no $stage stage in cold log"
done
ls "$WORK/cache"/program-codegen-*.bin > /dev/null \
    || fail "cold build wrote no program-codegen entry"
ls "$WORK/cache"/archive-body-*.bin > /dev/null \
    || fail "cold build wrote no archive-body entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: stages present, entries written, verify PASS"

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -Eq "cache program-codegen [1-9][0-9]* hit / 0 miss" \
    "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit program-codegen"; }
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit archive shells"; }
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

# Corrupt the interned program-codegen payload and every
# archive-body entry, evict D8: both fail closed to a
# recompute / source re-read with identical bytes.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for pattern in ("program-codegen-*.bin", "archive-body-*.bin"):
    for path in glob.glob(sys.argv[1] + "/" + pattern):
        data = bytearray(open(path, "rb").read())
        if len(data) > 200:
            data[200] ^= 0xFF
        open(path, "wb").write(data)
PY
rm -f "$WORK/cache"/d8-*.bin
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-payload rebuild APK differs from cold APK"
pass "corrupt program-codegen + archive-body recomputes identical"

# Signature-table probes (.ast): the hash tables must answer
# exactly what the trees did, including the suggestion
# tie-break (alphb declared first, alpha wins by sort order)
# and the const-global table.
probe_ok() { # probe_ok <name> <file>
    "$ASTER" build-obj "$2" -o "$WORK/$1.o" > "$WORK/$1.out" 2>&1 \
        || { cat "$WORK/$1.out"; fail "probe $1 should compile"; }
}
probe_err() { # probe_err <name> <file> <expected-substring>
    if "$ASTER" build-obj "$2" -o "$WORK/$1.o" > "$WORK/$1.out" 2>&1; then
        fail "probe $1 should be rejected"
    fi
    grep -q "$3" "$WORK/$1.out" \
        || { cat "$WORK/$1.out"; fail "probe $1 diagnostic lacks '$3'"; }
}
cat > "$WORK/sig.ast" <<'EOF'
let arr : i32[4] = 0;
let flag : bool = true;
let counter : i64 = 7;
const limit : i32 = 10;
fn inc(x : i32) : i32 { return x + 1; }
fn apply(f : fn(i32) : i32, v : i32) : i32 { return f(v); }
fn getarr() : ptr { return arr; }
fn main() : i32 {
    arr[2] = 5;
    let s : i32 = apply(inc, arr[2]);
    if (flag) { s = s + limit; }
    return s + i32(counter);
}
EOF
probe_ok sig "$WORK/sig.ast"
cat > "$WORK/tie-var.ast" <<'EOF'
fn alphb() : i32 { return 2; }
fn alpha() : i32 { return 1; }
fn main() : i32 { return alphx; }
EOF
probe_err tie-var "$WORK/tie-var.ast" "did you mean 'alpha'"
cat > "$WORK/tie-call.ast" <<'EOF'
fn alphb() : i32 { return 2; }
fn alpha() : i32 { return 1; }
fn main() : i32 { return alphx(); }
EOF
probe_err tie-call "$WORK/tie-call.ast" "did you mean 'alpha'"
cat > "$WORK/const.ast" <<'EOF'
const limit : i32 = 10;
fn main() : i32 { limit = 3; return limit; }
EOF
probe_err const "$WORK/const.ast" "cannot assign to a const: limit"
pass "signature tables + suggestion tie-break + const probes"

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
echo "ALL PASS check-t-apk-cold-codegen-archive2"
