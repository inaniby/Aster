#!/bin/sh
# Cold archive-load CPU round 2 (2026-12-16): on the template
# cold build archive-load was 615 ms, the largest stage.
# Profile split (android.jar miss): read ~87% (inflate +
# class parse, of which scalar SHA-256 of every class was
# roughly two thirds of parse), shell+body serialisation
# most of the rest, store ~1%. Now:
#   - SHA-256 uses SHA-NI on x86-64 when CPUID advertises it
#     (scalar fallback; ASTER_SHA256_SCALAR=1 forces scalar)
#   - jar/aar reading is fused: entries inflate into a
#     per-thread scratch and .class entries parse in place
#     (no per-entry bytes allocation, no inflate/parse phase
#     barrier); zip, directory and parse errors are collected
#     and reported in the old priority order
#   - Huffman primary tables adapt to the longest code
#     (code-length/distance tables no longer zero 512 slots
#     per dynamic block) and pack symbol+length in one word
#   - archive shell+body serialise in one chunked pass over
#     the classes (byte-identical payloads), chunk buffers
#     reserve up front, intern lookup is one hash+probe
#   - dependency archives load while the platform prefetch
#     finishes instead of after its join (both capped at 2
#     workers; platform error still reported first)
# No semantic change: packages must stay byte-identical
# across cold / hot / --no-cache / ASTER_T_JOBS=1 /
# ASTER_SHA256_SCALAR=1 / ASTER_OLD, corrupt archive and
# archive-body entries must recompute to the same bytes,
# and a CRC-corrupt jar entry must still fail the build
# naming the entry (old binary fails the same way).
# v1+v2+v3 signing and default events untouched. Pure CPU
# round: ASTER_OLD asserts byte equality against the
# pre-round binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-ca2.XXXXXX")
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
# A packaged jar, a packaged aar with classes.jar + res/*
# (core: 590 classes, so the archive-miss timing lap fires),
# and a second jar: the fused reader covers all three shapes.
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
cp "$REPO/依赖库/androidx/core-1.6.0.aar" "$WORK/deps/"
cp "$REPO/依赖库/androidx/collection-1.1.0.jar" "$WORK/deps/"
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --dependency "$WORK/deps" \
        --package com.example.cold_archive2_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "aster timing: archive-load" "$WORK/cold.out" \
    || fail "no archive-load stage in cold log"
grep -q "archive-miss" "$WORK/cold.out" \
    || fail "no archive-miss lap in cold log"
ls "$WORK/cache"/archive-*.bin > /dev/null \
    || fail "cold build wrote no archive entry"
ls "$WORK/cache"/archive-body-*.bin > /dev/null \
    || fail "cold build wrote no archive-body entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: archive entries written, miss lap present, verify PASS"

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
ASTER_SHA256_SCALAR=1 build "$ASTER" \
    "--cache-dir $WORK/cache-scalar" \
    "$WORK/scalar.apk" "$WORK/scalar.out"
[ "$(sha "$WORK/scalar.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "scalar-SHA cold APK differs from SHA-NI cold APK"
pass "hot / --no-cache / jobs=1 / scalar-SHA byte-identical"

# Corrupt every archive shell entry: load fails closed to a
# re-read, bytes unchanged.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/archive-*.bin"):
    if "/archive-body-" in path:
        continue
    data = bytearray(open(path, "rb").read())
    if len(data) > 200:
        data[200] ^= 0xFF
    open(path, "wb").write(data)
PY
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-archive rebuild APK differs from cold APK"
pass "corrupt archive entries recompute to identical bytes"

# Corrupt the body entries and the d8 entry together: body
# materialisation on the d8 miss must fall back to re-reading
# the archives from source, bytes unchanged.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for pat in ("/archive-body-*.bin", "/d8-*.bin"):
    for path in glob.glob(sys.argv[1] + pat):
        data = bytearray(open(path, "rb").read())
        if len(data) > 200:
            data[200] ^= 0xFF
        open(path, "wb").write(data)
PY
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt2.apk" \
    "$WORK/corrupt2.out"
[ "$(sha "$WORK/corrupt2.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-body rebuild APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/corrupt2.apk" \
    > "$WORK/corrupt2.verify" 2>&1 \
    || { cat "$WORK/corrupt2.verify"; fail "corrupt-body APK verify"; }
pass "corrupt archive-body + d8 entries recompute to identical bytes"

# A CRC-corrupt jar entry still fails the build naming the
# entry (the fused reader inflates and CRC-checks every
# entry, handler or not). Old binary fails the same way.
python3 - "$REPO/依赖库/androidx/annotation-1.3.0.jar" \
    "$WORK/bad.jar" <<'PY'
import sys, zipfile
src = zipfile.ZipFile(sys.argv[1])
name = next(n for n in src.namelist() if n.endswith(".class"))
data = bytearray(src.read(name))
with zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_STORED) as out:
    out.writestr(name, bytes(data))
raw = bytearray(open(sys.argv[2], "rb").read())
at = raw.find(bytes(data[:64]))
assert at >= 0
raw[at + 32] ^= 0xFF
open(sys.argv[2], "wb").write(raw)
print(name)
PY
mkdir -p "$WORK/baddeps"
cp "$WORK/bad.jar" "$WORK/baddeps/"
if ASTER_TIMING=1 "$ASTER" build-t-apk --carrier activity \
        --cache-dir "$WORK/cache-bad" \
        --dependency "$WORK/baddeps" \
        --package com.example.cold_archive2_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/bad.apk" > "$WORK/bad.out" 2>&1; then
    fail "CRC-corrupt jar build unexpectedly succeeded"
fi
grep -q "CRC mismatch" "$WORK/bad.out" \
    || { cat "$WORK/bad.out"; fail "bad jar error does not name CRC"; }
pass "CRC-corrupt jar entry fails the build naming CRC"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --cache-dir "$WORK/cache-old-bad" \
            --dependency "$WORK/baddeps" \
            --package com.example.cold_archive2_probe \
            --label probe --so-name probe \
            "$WORK/leaf.t" "$WORK/probe.t" \
            -o "$WORK/old-bad.apk" > "$WORK/old-bad.out" 2>&1; then
        fail "ASTER_OLD CRC-corrupt jar build unexpectedly succeeded"
    fi
    grep -q "CRC mismatch" "$WORK/old-bad.out" \
        || fail "ASTER_OLD bad jar error does not name CRC"
    pass "ASTER_OLD byte-identical cold+hot, same CRC failure"
fi
echo "ALL PASS check-t-apk-cold-archive2"
