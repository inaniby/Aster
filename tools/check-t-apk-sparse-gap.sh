#!/bin/sh
# Sparse gap tree (CodeEditor structure C, 2026-12-17): the
# joint DEX/native fixpoint's kept-peer index set (plus
# nativePeers, the joint-seed peer set, the per-iteration
# grown set and dropFragments) is stored in a relative-gap
# sparse tree (src/common/sparse_gap_tree.h) instead of
# std::set<size_t>. Only kept peers are stored, each by its
# gap to the previous kept peer: 15 of 307 peers on the
# template build. The fixpoint copies (grown), grows,
# compares, iterates and seed-serialises the set every
# iteration; contents and iteration order are identical to
# the std::set form, so package bytes are unchanged.
# Candidate note: the bootstrap materialisation live set
# was measured first and rejected -- 26648/35568 entries
# (fn 4236/4808, gl 22412/30760, mode2 0) on the template
# build is dense, not sparse; the joint kept-peer set is
# the genuinely sparse exception set.
# Checks:
#   1. Structural unit test: gap encoding, shiftAfter
#      rewriting exactly one gap, insert/erase/find,
#      iteration recovering absolute indices, randomised
#      differential test vs std::map, bulk build/merge,
#      copy/equality.
#   2. Probe fixture APK: cold / hot (segmented snapshot
#      hit) / --no-cache byte-identical, verify-t-apk
#      passes (v1+v2+v3 signing untouched).
#   3. --no-gc-sections (kept peers dense by definition)
#      byte-identical to --no-cache with the same flag.
#   4. Template leg (79-file stdlib + window): cold / hot /
#      --no-cache byte-identical; hot joint-seed hit line
#      shows kept peers a small fraction of the peer
#      universe; verify passes.
#   5. ASTER_OLD (pre-sparse binary, when set): probe and
#      template APKs byte-identical to new, cold and hot.
# Old-fail: the unit test does not compile on a
# pre-sparse-gap tree (header absent), and the old binary's
# joint-seed line has no kept-peers fraction, so check 4's
# sparse assertion fails against it while its APK bytes
# still match (check 5).
# Env: ASTER (default build/aster; built under flock if
# missing), ASTER_OLD (optional pre-sparse binary).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-sparse-gap.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# 1. Structural unit test.
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Isrc \
    tools/sparse_gap_tree_test.cpp -o "$WORK/sparse_gap_tree_test"
"$WORK/sparse_gap_tree_test" > "$WORK/unit.out" 2>&1 \
    || { cat "$WORK/unit.out"; fail "sparse gap tree unit test"; }
grep -q "PASS sparse_gap_tree unit" "$WORK/unit.out" \
    || { cat "$WORK/unit.out"; fail "unit test PASS line missing"; }
pass "structure: gap encoding, shiftAfter one-gap, insert/erase/find, iteration, oracle differential, copy/equality"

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

# Fixture: same shape as check-t-apk-incr-bootstrap (one
# @code leaf class + window).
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
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$3" \
        > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}

# 2. Cold / hot / --no-cache byte identity.
build "$ASTER" "--cache-dir $WORK/cache" \
    "$WORK/cold.apk" "$WORK/cold.out"
build "$ASTER" "--cache-dir $WORK/cache" \
    "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build not a segmented hit"; }
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "probe cold/hot/--no-cache byte-identical, verify PASS"

# 3. Inspection mode: kept peers dense by definition.
build "$ASTER" "--cache-dir $WORK/cache --no-gc-sections" \
    "$WORK/full.apk" "$WORK/full.out"
build "$ASTER" "--no-cache --no-gc-sections" \
    "$WORK/full-nocache.apk" "$WORK/full-nocache.out"
[ "$(sha "$WORK/full.apk")" = "$(sha "$WORK/full-nocache.apk")" ] \
    || fail "no-gc-sections cached APK differs from --no-cache APK"
pass "--no-gc-sections dense kept-peer path: bytes match --no-cache"

# 4. Template leg: full-library peer universe.
cat > "$WORK/tmpl.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build_tmpl() { # build_tmpl <bin> <extra-flags> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk \
        --carrier activity --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $2 \
        --package com.example.sparse_template --label tmpl \
        --so-name tmpl $STDLIB79 "$WORK/tmpl.t" -o "$3" \
        > "$4" 2>&1 || { cat "$4"; fail "template build $3"; }
}
build_tmpl "$ASTER" "--cache-dir $WORK/tmpl-cache" \
    "$WORK/tmpl-cold.apk" "$WORK/tmpl-cold.out"
build_tmpl "$ASTER" "--cache-dir $WORK/tmpl-cache" \
    "$WORK/tmpl-hot.apk" "$WORK/tmpl-hot.out"
python3 - "$WORK/tmpl-hot.out" <<'PYEOF' || fail "template kept-peers sparse line missing/not sparse"
import re, sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
m = re.search(r"joint seed hit \(kept peers (\d+)/(\d+), "
              r"glue (\d+), slot-weak (\d+)\)", text)
assert m, "no joint seed kept-peers fraction line"
kept, peers, glue, slot_weak = map(int, m.groups())
assert peers > 100, m.groups()
assert 0 < kept < peers // 4, m.groups()
print(f"template sparse kept peers {kept}/{peers} "
      f"(glue {glue}, slot-weak {slot_weak})")
for line in text.splitlines():
    if "joint-" in line and "timing" in line:
        print(line.strip())
PYEOF
[ "$(sha "$WORK/tmpl-cold.apk")" = "$(sha "$WORK/tmpl-hot.apk")" ] \
    || fail "template hot APK differs from cold APK"
build_tmpl "$ASTER" "--no-cache" \
    "$WORK/tmpl-nocache.apk" "$WORK/tmpl-nocache.out"
[ "$(sha "$WORK/tmpl-cold.apk")" = "$(sha "$WORK/tmpl-nocache.apk")" ] \
    || fail "template --no-cache APK differs from cached APK"
"$ASTER" verify-t-apk "$WORK/tmpl-hot.apk" \
    > "$WORK/tmpl-hot.verify" 2>&1 \
    || { cat "$WORK/tmpl-hot.verify"; fail "template hot verify"; }
echo "template apk sha256 $(sha "$WORK/tmpl-hot.apk") size $(stat -c%s "$WORK/tmpl-hot.apk")"
pass "template full-library: sparse kept peers, bytes match cold/--no-cache, verify PASS"

# 5. Old binary byte identity + old-fail sparse line.
if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "old hot APK differs from new hot APK"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old cold APK differs from new cold APK"
    build_tmpl "$ASTER_OLD" "--cache-dir $WORK/tmpl-cache-old" \
        "$WORK/tmpl-old-cold.apk" "$WORK/tmpl-old-cold.out"
    build_tmpl "$ASTER_OLD" "--cache-dir $WORK/tmpl-cache-old" \
        "$WORK/tmpl-old-hot.apk" "$WORK/tmpl-old-hot.out"
    if grep -Eq "kept peers [0-9]+/[0-9]+" "$WORK/tmpl-old-hot.out"; then
        echo "SKIP: ASTER_OLD already sparse; old-fail N/A"
    else
        grep -q "joint seed hit" "$WORK/tmpl-old-hot.out" \
            || { cat "$WORK/tmpl-old-hot.out"; fail "old template hot no joint seed hit"; }
        pass "old-fail: pre-sparse binary has no kept-peers fraction"
    fi
    [ "$(sha "$WORK/tmpl-old-hot.apk")" = "$(sha "$WORK/tmpl-hot.apk")" ] \
        || fail "old template hot APK differs from new template hot APK"
    [ "$(sha "$WORK/tmpl-old-cold.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
        || fail "old template cold APK differs from new template cold APK"
    pass "old binary APKs byte-identical to new (probe + template, cold + hot)"
else
    echo "SKIP: ASTER_OLD unset; old-binary byte identity not run"
fi

echo "ALL PASS check-t-apk-sparse-gap"
