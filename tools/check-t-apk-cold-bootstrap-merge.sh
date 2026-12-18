#!/bin/sh
# Cold bootstrap-parse+merge round (2026-12-16): the merge
# segment after bootstrap-parse (437 ms on the template
# cold build, unmoved by the previous round's parallel
# rename walk) was mostly table construction and serial
# payload assembly, not the walk:
#  - Flat open-addressing string map replaces the
#    unordered_map/set tables built over the 35k-item
#    segment: string-rename suffix set (views, prefix-swap
#    membership), defined names (views into the reserved
#    result vector), primitive rename map, snapshot byName
#    (flat table + next-chain instead of a vector per
#    name), per-chunk intern tables, bootstrapFnNames.
#  - Snapshot payload returns ordered parts (header,
#    per-chunk intern tables, slot union, per-range item
#    index, chunk blobs) stored via storeParts (hash +
#    fwrite per part): the ~14.5 MB payload is never
#    assembled into one string on the one-shot cold path,
#    and the intern tables / item index serialise in
#    parallel per range instead of serially in assembly.
#  - Reference edges resolve during chunk serialisation
#    (writer refNames sink) into per-range flat buffers,
#    deleting the separate refs walk over the segment;
#    function headers serialise directly from
#    the source function instead of a copied scratch
#    Function; rename walk reuses thread-local scratch
#    and skips empty sub-bodies; moved-from parser
#    segment destructs in parallel.
# No semantic change and no payload format change: chunk
# boundaries, intern id order and field encodings are
# unchanged, so the bootstrap cache entry must stay
# byte-identical to ASTER_OLD's, and packages must stay
# byte-identical across cold / hot / --no-cache /
# ASTER_T_JOBS=1 / ASTER_OLD. v1+v2+v3 signing and
# default events untouched. There is no old-fail shape
# for a pure CPU round; ASTER_OLD asserts byte equality
# of both the APK and the bootstrap cache payload.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-cold-bootstrap-merge.XXXXXX")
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
包名 示例.合并探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
# Many distinct string literals so the bootstrap string
# rename walk and the snapshot intern tables carry real
# entries, plus a repeated literal for the dedup path.
{
    echo '包名 示例.合并探针'
    echo '类 主窗口'
    echo '    事件 主窗口:创建完毕()'
    echo '        显示问候("hi")'
    i=1
    while [ $i -le 40 ]; do
        echo "        显示问候([[字符串字面量编号 $i abcdefghij]])"
        i=$((i + 1))
    done
    echo '        显示问候("hi")'
    echo '        变量 红 : 整数 = 颜色工具.取红(16711680)'
    echo '    结束 事件'
    echo '结束 类'
} > "$WORK/probe.t"
build() { # build <bin> <extra-flags> <out.apk> <log>
    "$1" build-t-apk --carrier activity $2 \
        --package com.example.merge_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }
bootstrap_entry() { # bootstrap_entry <cache-dir>
    set -- "$1"/bootstrap-*.bin
    [ $# -eq 1 ] && [ -f "$1" ] \
        || fail "expected exactly one bootstrap entry in $1"
    echo "$1"
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "cache program-codegen 0 hit" "$WORK/cold.out" \
    || fail "cold build did not miss every codegen entry"
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || fail "hot build did not take segmented bootstrap hit"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
# Serial (1 job) cold build must produce the same bytes
# and the same bootstrap payload as the parallel build:
# chunk boundaries and part order are job-independent.
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-j1" \
    "$WORK/j1.apk" "$WORK/j1.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/j1.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
cmp "$(bootstrap_entry "$WORK/cache")" \
    "$(bootstrap_entry "$WORK/cache-j1")" \
    || fail "ASTER_T_JOBS=1 bootstrap payload differs from parallel"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "cold/hot/--no-cache/jobs=1 byte-identical APK+bootstrap payload, segmented hit, verify PASS"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    # The payload form is unchanged (parts concatenate to
    # the v9 payload), so the stored bootstrap entry --
    # integrity tag included -- must match byte for byte.
    cmp "$(bootstrap_entry "$WORK/cache-old")" \
        "$(bootstrap_entry "$WORK/cache")" \
        || fail "bootstrap cache payload differs from ASTER_OLD"
    pass "ASTER_OLD byte-identical cold+hot APK and bootstrap payload (pure CPU round)"
fi
echo "ALL PASS check-t-apk-cold-bootstrap-merge"
