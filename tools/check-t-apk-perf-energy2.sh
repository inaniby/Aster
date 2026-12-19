#!/bin/sh
# Compile-energy parse/lower round 2 (2026-12-19): the .t
# parser/code-A advance() copied both token strings on every
# token (allocating for long literals), annotations were
# copied into every declaration, the lexer decoded every
# code point twice (peek + advance) and re-encoded string
# bodies char by char, segment replay built the
# "prefix:owner" step string for all ~1.2k steps, probed an
# empty changed-set per step, left notesSeen/stringGlobals/
# the class registry to rehash, grew the fat segment vector
# by doubling, ran chrono calls per segment/op even without
# ASTER_SEG_TIMING, and rewrote the identical lower manifest
# (three index entries) on every hot build. All of that is
# now reference returns, moves, byte scans with the same
# UTF-8 validation and error positions, part-wise step
# comparison, reserves, gated timing and an identical-
# manifest store skip. None of it may change the package or
# diagnostics: cold/hot/serial/change/native builds must be
# byte-identical to --no-cache, the lexer edge cases must
# parse/fail exactly as before, a hot build must not rewrite
# the manifest entries, and verify-t-apk must pass. With
# ASTER_OLD set, the old binary must produce the identical
# package (equivalence leg); the manifest-no-rewrite check
# is the behaviour the old binary fails.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy2.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build the aster target first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

printf '类 启动窗口 : 窗口\n\t事件 启动窗口:创建完毕()\n\t\t弹出提示([[你好，结绳！]], 真)\n\t结束 事件\n结束 类\n' \
    > "$WORK/probe.t"
mkdir -p "$WORK/keys"
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log> [jobs] [carrier]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_T_JOBS=${5:-4} ASTER_KEY_DIR="$WORK/keys" \
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Lexer edge cases: long string with a lone ], CJK comments,
# escapes, full-width punctuation, hex/float literals.
cat > "$WORK/edge.t" <<'EOF'
// 行注释含中文与符号 ] ] " '
/* 块注释
   跨行中文 */
类 边缘 : 窗口
	变量 文本值 : 文本 = [[长文本 ] 不是结束
第二行]]
	变量 转义 : 文本 = "甲\n乙\"丙\\丁"
	变量 数字 : 整数 = 0xFF
	事件 边缘:创建完毕()
		弹出提示([[你好]], 真)
	结束 事件
结束 类
EOF
"$ASTER" diagnose-t $STDLIB79 "$WORK/probe.t" "$WORK/edge.t" \
    > "$WORK/diagnose.log" 2>&1 \
    || { cat "$WORK/diagnose.log"; fail "diagnose-t basic library + edge"; }
grep -q "^FAIL" "$WORK/diagnose.log" \
    && fail "diagnose-t reported FAIL"
pass "diagnose-t parses 79 basic-library files + probe + lexer edge"

# Invalid UTF-8 must still fail wherever it hides (comment,
# string, long string): the byte scans keep validation.
for kind in comment string longstring; do
    case $kind in
    comment) printf '// \377\n类 甲 : 窗口\n结束 类\n' > "$WORK/bad.t" ;;
    string) printf '类 甲 : 窗口\n\t变量 值 : 文本 = "\377"\n结束 类\n' > "$WORK/bad.t" ;;
    longstring) printf '类 甲 : 窗口\n\t变量 值 : 文本 = [[\377]]\n结束 类\n' > "$WORK/bad.t" ;;
    esac
    if "$ASTER" diagnose-t "$WORK/bad.t" > "$WORK/bad.log" 2>&1; then
        cat "$WORK/bad.log"
        fail "diagnose-t accepted invalid UTF-8 in $kind"
    fi
    grep -q "TD-F-101" "$WORK/bad.log" \
        || { cat "$WORK/bad.log"; fail "invalid UTF-8 in $kind not TD-F-101"; }
done
pass "invalid UTF-8 in comment/string/long-string still TD-F-101"

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
# Manifest entries must not be rewritten by an identical hot
# build (the old binary rewrote all three every time).
ls "$WORK/cache"/lower-manifest-*.bin > "$WORK/manifests.txt" \
    || fail "no lower-manifest entries after cold build"
stat -c '%n %Y' $(cat "$WORK/manifests.txt") > "$WORK/mtimes.before"
sleep 2
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
stat -c '%n %Y' $(cat "$WORK/manifests.txt") > "$WORK/mtimes.after"
cmp -s "$WORK/mtimes.before" "$WORK/mtimes.after" \
    || fail "hot build rewrote identical lower-manifest entries"
pass "hot build leaves identical lower-manifest entries untouched"

build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
pass "cold/hot/serial/--no-cache byte-identical"

sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" \
    "$WORK/change.log"
build "$ASTER" no-cache "$WORK/change-ref.apk" \
    "$WORK/change-ref.log"
[ "$(sha "$WORK/change.apk")" = \
  "$(sha "$WORK/change-ref.apk")" ] \
    || fail "change APK differs from --no-cache APK"
[ "$(sha "$WORK/change.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "change APK identical to cold APK (edit lost)"
"$ASTER" verify-t-apk "$WORK/change.apk" \
    > "$WORK/verify.log" 2>&1 \
    || { cat "$WORK/verify.log"; fail "verify-t-apk change APK"; }
pass "change byte-identical to --no-cache, verify PASS"

build "$ASTER" "$WORK/cache" "$WORK/native1.apk" \
    "$WORK/native1.log" 4 native
build "$ASTER" "$WORK/cache" "$WORK/native2.apk" \
    "$WORK/native2.log" 4 native
[ "$(sha "$WORK/native2.apk")" = "$(sha "$WORK/native1.apk")" ] \
    || fail "native hot APK differs from native cold APK"
"$ASTER" verify-t-apk "$WORK/native2.apk" \
    > "$WORK/verify-native.log" 2>&1 \
    || { cat "$WORK/verify-native.log"; fail "verify-t-apk native APK"; }
pass "native carrier byte-identical, verify PASS"

if [ -n "${ASTER_OLD:-}" ]; then
    sed -i 's/你好，结绳？/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    pass "old binary package byte-identical (equivalence)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
