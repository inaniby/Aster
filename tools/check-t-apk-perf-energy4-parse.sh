#!/bin/sh
# Compile-energy round 4, parse/lower side (2026-12-19):
# profile-led, output must not move. A sampling profile of
# diagnose-t over the 79-file basic library put ~36% of
# parse CPU in libc malloc/free and the top in-binary leaf
# in token-vector growth; hot lower replay was likewise
# allocation dominated. Fixes, none changing emitted
# bytes:
#
#   * TToken text/value are string_views into the source
#     (decoded literal content owned only when escapes
#     were present); the lexer fills token slots in place
#     and reserves at the library's ~5 bytes/token density.
#   * .t and @code Java expression parsing are precedence
#     climbing instead of ten recursive-descent levels,
#     with shared_ptr nodes moved, not copied, through
#     postfix/binary/call construction.
#   * Lowering: substType identity fast path for the
#     non-generic majority, annotation tables flat,
#     inheritance walks over string_view seen lists (no
#     std::set<std::string> node per level), a view-keyed
#     class registry, name pools interned in arena chunks
#     behind flat maps (hot replay re-inserts every name),
#     globalMembers lookups no longer probe-insert, and
#     registerClass computes the mangled owner once and
#     moves the class info into the registry.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit and native-carrier builds must
# be byte-identical, diagnose-t over the basic library
# plus an expression-heavy probe (precedence both
# languages, long/escaped literals, full-width
# punctuation) must pass, and verify-t-apk must pass.
# With ASTER_OLD set, the old binary must produce the
# identical packages and diagnose output (equivalence).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy4-parse.XXXXXX")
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
