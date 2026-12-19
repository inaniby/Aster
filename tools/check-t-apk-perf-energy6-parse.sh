#!/bin/sh
# Compile-energy round 6, parse/lower side (2026-12-20):
# profile-led, output must not move. After energy5 the
# diagnose-t profile still put ~42% of CPU in libc
# (malloc) with token-vector emplace_back the top binary
# leaf (~9%), and lower-t ~34% in libc. Fixes, none
# changing emitted bytes:
#
#   * TToken 96 -> 72 B: the decoded-literal string is
#     boxed behind a pointer (only escaped literals pay),
#     and the lexer fills uninitialised token slots
#     instead of value-initialising every token.
#   * Fat decl/type structs (TMember 1,360 B, TClassDecl,
#     TMethodDecl, TTypeRef, TJMemberDecl 552 B, TJTypeRef)
#     parse in place into their vector slot / node field
#     instead of constructing a second struct and
#     move-assigning it; anonymous-class member copies
#     became moves.
#   * @code pushback queue is a vector+head instead of
#     std::deque (no map allocation on speculative-cursor
#     copies, which run per declaration lookahead).
#   * Lowering Frame save/restore moves instead of
#     deep-copying the locals/spills maps twice per
#     nested lowering; frame locals/javaSpills are flat
#     small-vector maps (one reserve per frame, linear
#     search) instead of a heap node per local.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit and native-carrier builds must
# be byte-identical, diagnose-t over the basic library
# plus expression/generic/@code-shape probes must pass,
# invalid UTF-8 must still fail TD-F-101, and
# verify-t-apk must pass. With ASTER_OLD set, the old
# binary must produce the identical packages and
# diagnose output (equivalence).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy6-parse.XXXXXX")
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

# Energy6 shape probe: generic class + property + event
# decl/block + default parameter (in-place decl parsing),
# @code generic >> pushback, instanceof pattern,
# multi-catch, lambda, anonymous class, escaped char
# literals (boxed token ownedValue copy/move paths).
cat > "$WORK/shape.t" <<'EOF2'
类 容器探针<T>
	变量 值 : T
	属性读 当前() : T
		返回 值
	结束 属性
	定义事件 变化(新值 : T)
	方法 填充(数量 : 整数 = 3) : 整数
		变量 总 : 整数 = 0
		循环(数量 -> 项)
			总 = 总 + 项
		结束 循环
		返回 总
	结束 方法
	方法 代码形态() : 整数
		@code
		java.util.Map<String, java.util.List<Integer>> m = null;
		Object o = "x";
		int r = 0;
		if (o instanceof String s) r += s.length();
		try { r += Integer.parseInt("3"); } catch (NumberFormatException | IllegalStateException e) { r -= 1; }
		Runnable run = () -> { };
		Object anon = new Object() { public String toString() { return "a\nb"; } };
		char c = '\n';
		char u = '你';
		return r + c + u;
		@end
	结束 方法
	事件 容器探针:变化(新值 : T)
		变量 副本 : T = 新值
	结束 事件
结束 类
EOF2
"$ASTER" diagnose-t "$WORK/shape.t" > "$WORK/shape-diagnose.log" 2>&1 \
    || { cat "$WORK/shape-diagnose.log"; fail "diagnose-t shape probe"; }
grep -q "^FAIL" "$WORK/shape-diagnose.log" \
    && fail "diagnose-t shape probe reported FAIL"
pass "diagnose-t generic/@code shape probe"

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
    "$ASTER_OLD" diagnose-t "$WORK/shape.t" \
        > "$WORK/shape-diagnose-old.log" 2>&1 \
        || { cat "$WORK/shape-diagnose-old.log"; \
             fail "old diagnose-t shape probe"; }
    cmp "$WORK/shape-diagnose.log" "$WORK/shape-diagnose-old.log" \
        || fail "old/new diagnose-t shape output differs"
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
