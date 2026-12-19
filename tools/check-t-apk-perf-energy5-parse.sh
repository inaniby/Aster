#!/bin/sh
# Compile-energy round 5, parse/lower side (2026-12-20):
# profile-led, output must not move. After energy4 the
# diagnose/lower profile still put ~36-41% of CPU in libc,
# almost all _int_malloc/free, with the fat shared_ptr AST
# nodes (TExpr 432 B, TJExpr 584 B, TStmt 728 B, TJStmt
# 1,160 B; 55,594 node allocations in diagnose-t, 55,875
# in lower-t over the 79-file basic library) the largest
# single allocation class. Fixes, none changing emitted
# bytes:
#
#   * AST nodes allocate through a process-wide exact-size
#     free-list pool (makeTNode / TNodePoolAlloc): a block
#     is reused only after the last shared_ptr released it,
#     so lifetime semantics stay shared_ptr's. Retained
#     blocks cap at 8 MiB; ASTER_TNODEPOOL_STATS=1 reports
#     hits/misses at exit (lower-t: 51,106 hits).
#   * Inheritance-chain visited sets are small-buffer
#     (SeenSet, 8 inline slots) instead of a heap vector per
#     member lookup; findProp probes with a stack-buffer
#     key; resolveTy and base-type comparisons take
#     string_views instead of copying type names.
#   * Lexer CJK fast paths: U+4E00..U+9FFF identifier
#     chars and well-formed 3-byte sequences in
#     strings/comments/long-text validate by byte ranges,
#     with the original decode path (and TD-F-101) for
#     anything else.
#   * Statement/argument vectors reserve their common
#     size at first use; lowerStmts reserves by input size.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit and native-carrier builds must
# be byte-identical, diagnose-t over the basic library
# plus an expression-heavy probe must pass, the node pool
# must report reuse on lower-t, invalid UTF-8 must still
# fail TD-F-101, and verify-t-apk must pass. With
# ASTER_OLD set, the old binary must produce the identical
# packages and diagnose output (equivalence).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy5-parse.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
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
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log> [jobs] [carrier] [extra-env]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_T_JOBS=${5:-4} ASTER_KEY_DIR="$WORK/keys" ${7:-} \
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# The @code-heavy basic library parses exactly as before
# (the token-slice view change is in this path).
"$ASTER" diagnose-t $STDLIB79 "$WORK/probe.t" \
    > "$WORK/diagnose.log" 2>&1 \
    || { cat "$WORK/diagnose.log"; fail "diagnose-t basic library"; }
grep -q "^FAIL" "$WORK/diagnose.log" \
    && fail "diagnose-t reported FAIL"
pass "diagnose-t parses 79 basic-library files + probe"

# Expression-heavy probe: .t precedence (arithmetic,
# comparison, 且/或, bit ops, cast), @code Java precedence
# (shifts, instanceof, ternary, compound assignment),
# long-text and escaped literals, full-width punctuation.
# diagnose-t must accept it; with ASTER_OLD the diagnose
# output must match the old binary exactly.
cat > "$WORK/expr.t" <<'EOF'
类 能耗探针基类
	变量 基值 ： 整数 = 3
	方法 计算(甲 : 整数, 乙 : 整数) : 整数
		返回 甲 + 乙 * 2 - 甲 / 3 % 5 + (甲 | 乙) - (甲 & 乙) + (甲 ^ 乙)
	结束 方法
结束 类
类 能耗探针 : 能耗探针基类
	方法 判断(甲 : 整数) : 逻辑型
		返回 甲 > 1 且 甲 < 10 或 甲 == 20 且 甲 != 30
	结束 方法
	方法 文本探针() : 文本
		变量 长 : 文本 = [[你好，结绳！]]
		变量 转 : 文本 = "a\nb\t\"c\""
		返回 长 + 转
	结束 方法
	方法 代码探针(甲 : 整数) : 整数
		@code
		int r = #甲 + 2 * 3 << 1;
		r += (r > 10 && r < 100) ? 5 : -5;
		Object o = "x";
		if (o instanceof String) r += ((String) o).length();
		return r;
		@end
	结束 方法
结束 类
EOF
"$ASTER" diagnose-t "$WORK/expr.t" > "$WORK/expr-diagnose.log" 2>&1 \
    || { cat "$WORK/expr-diagnose.log"; fail "diagnose-t expr probe"; }
grep -q "^FAIL" "$WORK/expr-diagnose.log" \
    && fail "diagnose-t expr probe reported FAIL"
pass "diagnose-t expression probe"

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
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


# Node-pool reuse leg: lower-t parses+lowers per file, so
# released nodes must be reused across files (hits > 0).
# lower-t exits nonzero on pre-existing per-file FAILs in
# the basic library (old binary identical); only the stats
# line and the probe PASS are asserted here.
ASTER_TNODEPOOL_STATS=1 "$ASTER" lower-t $STDLIB79 \
    "$WORK/probe.t" > "$WORK/lower.log" 2> "$WORK/lower.err" || true
grep -q "tnodepool hits=[1-9]" "$WORK/lower.err" \
    || { cat "$WORK/lower.err"; fail "node pool reported no reuse"; }
grep -q "^PASS .*probe.t" "$WORK/lower.log" \
    || fail "lower-t probe PASS missing"
pass "node pool reuse on lower-t (ASTER_TNODEPOOL_STATS)"

# Lexer fast-path boundary leg: CJK range edges in an
# identifier/comment/string parse, invalid UTF-8 still
# fails TD-F-101 (never silently accepted by the byte
# fast path).
cat > "$WORK/cjk.t" <<'EOF'
// 䶿一鿿ꀀ comment edge chars
类 边界探针
	变量 一鿿 : 文本 = [[䶿一鿿ꀀ]]
	方法 取() : 文本
		返回 一鿿
	结束 方法
结束 类
EOF
"$ASTER" diagnose-t "$WORK/cjk.t" > "$WORK/cjk.log" 2>&1 \
    || { cat "$WORK/cjk.log"; fail "diagnose-t CJK boundary probe"; }
grep -q "^FAIL" "$WORK/cjk.log" \
    && fail "diagnose-t CJK boundary probe reported FAIL"
printf '\xe4\xb8\x28\n' > "$WORK/bad.t"
if "$ASTER" diagnose-t "$WORK/bad.t" > "$WORK/bad.log" 2>&1; then
    fail "diagnose-t accepted invalid UTF-8"
fi
grep -q "TD-F-101" "$WORK/bad.log" \
    || { cat "$WORK/bad.log"; fail "invalid UTF-8 not TD-F-101"; }
pass "CJK boundary parse + invalid UTF-8 TD-F-101"

if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" diagnose-t "$WORK/expr.t" \
        > "$WORK/expr-diagnose-old.log" 2>&1 \
        || { cat "$WORK/expr-diagnose-old.log"; \
             fail "old diagnose-t expr probe"; }
    cmp "$WORK/expr-diagnose.log" "$WORK/expr-diagnose-old.log" \
        || fail "old/new diagnose-t expr output differs"
    # Native leg first: native1.apk was built from the
    # edited probe, so the old binary must see the same
    # probe before it is reverted for the activity leg.
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old-native.apk" \
        "$WORK/old-native.log" 4 native
    [ "$(sha "$WORK/old-native.apk")" = \
      "$(sha "$WORK/native1.apk")" ] \
        || fail "old native APK differs from new APK"
    sed -i 's/你好，结绳？/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    pass "old binary packages byte-identical (equivalence)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
