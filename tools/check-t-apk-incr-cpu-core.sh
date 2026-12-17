#!/bin/sh
# lower-t/bootstrap/peer-bootstrap CPU round (2026-12-16):
# allocation cuts only -- cacheDeser in-place/reserve/varint
# fast path, bootstrap closure + peer candidate walks over
# string_views (no name copies, no per-call id vectors,
# ancestor-method match O(1) instead of a linear scan with
# a fresh key string per comparison), textlist shadow gate
# by reverse reachability (exact root test only on the
# predecessor set instead of substring-searching the whole
# carrier bootstrap per defined function), generated-text
# reserves. No semantic change: packages must stay
# byte-identical to cold / --no-cache / ASTER_OLD builds,
# v1+v2+v3 signing and default events untouched. There is
# no old-fail shape for a pure CPU round; ASTER_OLD instead
# asserts byte equality against the pre-round binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-cpu-core.XXXXXX")
mkdir -p "$REPO/build"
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
build() { # build <bin> <extra-flags> <out.apk> <log>
    "$1" build-t-apk --carrier activity $2 \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || fail "hot build did not take segmented bootstrap hit"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "cold/hot/--no-cache byte-identical, segmented hit, verify PASS"

# String edit on the warm cache vs --no-cache of the edit.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
cp "$WORK/probe.t" "$WORK/probe.bak"
cp "$WORK/probe2.t" "$WORK/probe.t"
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/str.apk" "$WORK/str.out"
[ "$(sha "$WORK/str.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "string-edited APK identical to pre-edit APK"
build "$ASTER" "--no-cache" "$WORK/str-nocache.apk" "$WORK/str-nocache.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-nocache.apk")" ] \
    || fail "string-edited cached APK differs from --no-cache APK"
cp "$WORK/probe.bak" "$WORK/probe.t"
pass "string edit: cached bytes match --no-cache"

# Inspection mode materialises the whole segment.
build "$ASTER" "--cache-dir $WORK/cache --no-gc-sections" \
    "$WORK/full.apk" "$WORK/full.out"
build "$ASTER" "--no-cache --no-gc-sections" \
    "$WORK/full-nocache.apk" "$WORK/full-nocache.out"
[ "$(sha "$WORK/full.apk")" = "$(sha "$WORK/full-nocache.apk")" ] \
    || fail "no-gc-sections cached APK differs from --no-cache APK"
pass "--no-gc-sections: bytes match --no-cache"

# Corrupt snapshot recomputes to identical bytes (the deser
# reserve caps must not turn corruption into a blowup).
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/bootstrap-*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 200:
        data[200] ^= 0xFF
    open(path, "wb").write(data)
PY
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-snapshot APK differs from cold APK"
pass "corrupt bootstrap snapshot recomputes to identical bytes"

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
echo "ALL PASS check-t-apk-incr-cpu-core"
