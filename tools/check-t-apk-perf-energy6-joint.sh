#!/bin/sh
# Compile-energy round 6, joint/codegen/package line
# (2026-12-20): profile-led, output must not move. Serial
# stage profile on the 79-library template put the tail in
# deflate of the changed .so entry (dp+emit ~92 ms: the
# block-split trials bit-wrote every symbol at every tree
# level and copied the bit writer per node just to compare
# byte counts; greedy parse-cache resume re-inserted the
# whole 60k prefix into the hash chains; eight int match
# vectors were zeroed/filled/converted back per edit), the
# round-trip inflate (bit-by-bit Huffman walk), and
# write-object name sets (unordered_set/map node per name,
# hashed twice through the shard merge). Fixes, no emitted
# byte moves:
#
#   * BlockPlan: frequencies, code lengths, header RLE and
#     the exact total bit count per segment computed once;
#     split trials compare floor((inBits+bits)/8) byte
#     counts (the old out.size() comparison, recursively,
#     whole wins ties) and only the chosen partition is
#     bit-written. dataBits comes from the frequency
#     tables, codeLengths scratch is thread_local-reused,
#     the bit writer accumulates 64 bits.
#   * Match frontier stays in its packed MatchRec form for
#     search, DP and the parse-cache payload; hash chains
#     rebuild only the last 32 KiB window a resumed search
#     can reach (older entries are never examined: the
#     search stops at the window limit before counting
#     them); per-position hashes are computed once.
#   * DP candidate pruning by suffix-minimum length cost
#     (only strict improvements update, so ties and the
#     chosen parse are unchanged) and a distance-code
#     table instead of a linear scan per candidate.
#   * Inflate decodes through a 9-bit primary table with
#     a 64-bit bit reader; the table checks the code
#     length against bits actually remaining, longer codes
#     fall back to the canonical walk, and stored blocks
#     unread buffered bytes -- truncated/malformed streams
#     still fail closed.
#   * write-object defined/needed name sets are a flat
#     open-addressing table (views, last-reloc-wins,
#     undefined sorted after collection as before); a
#     single shard moves instead of rehashing into the
#     merge tables.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit (twice, the second exercising
# deflate parse reuse; plus a serial edit and a native
# edit), size-report, patch-.so and native-carrier builds
# must be byte-identical, the hot build must still hit
# joint-seed + dex-prune + package, and verify-t-apk must
# pass. With ASTER_OLD set, the old binary must produce
# the identical package (equivalence leg).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy6-joint.XXXXXX")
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
build() { # build <bin> <cache-dir|no-cache> <out> <log> [jobs] [carrier] [extra-args]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_T_JOBS=${5:-4} ASTER_KEY_DIR="$WORK/keys" \
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe ${7:-} $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
grep -q "joint seed hit" "$WORK/hot.log" \
    || fail "hot build missed the joint seed"
grep -q "cache dex-prune hit" "$WORK/hot.log" \
    || fail "hot build missed the dex-prune cache"
grep -q "cache package hit" "$WORK/hot.log" \
    || fail "hot build missed the package cache"
pass "cold/hot/serial/--no-cache byte-identical, seed+prune+package hit"

# Size report on a package-cache hit (payload-string path
# materialises bytes only for the report).
build "$ASTER" "$WORK/cache" "$WORK/sized.apk" \
    "$WORK/sized.log" 4 activity \
    "--size-report $WORK/size-report.txt"
[ "$(sha "$WORK/sized.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "size-report APK differs from cold APK"
grep -q "reconciled diff 0" "$WORK/sized.log" \
    || fail "size report did not reconcile"
pass "size-report byte-identical, reconciled"

# Patch .so: same final link, stops before packaging;
# two runs byte-identical (the _exit path must not lose
# the artifact or its flush).
build "$ASTER" "$WORK/cache" "$WORK/patch1.so" \
    "$WORK/patch1.log" 4 activity "--patch-so-only"
build "$ASTER" "$WORK/cache" "$WORK/patch2.so" \
    "$WORK/patch2.log" 4 activity "--patch-so-only"
[ "$(sha "$WORK/patch1.so")" = "$(sha "$WORK/patch2.so")" ] \
    || fail "patch .so differs between runs"
pass "patch-so-only byte-identical"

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

# Second same-size edit: the deflate parse cache must reuse
# the unchanged prefix (reuse > 0 in the timing log) and
# still emit the --no-cache bytes exactly.
sed -i 's/你好，结绳？/你好，结绳甲/' "$WORK/probe.t"
env ASTER_TIMING=1 ASTER_T_JOBS=4 ASTER_KEY_DIR="$WORK/keys" \
    "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --cache-dir "$WORK/cache" \
    --package com.example.slim6probe --label slim6probe \
    --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
    -o "$WORK/change2.apk" > "$WORK/change2.log" 2>&1 \
    || { cat "$WORK/change2.log"; fail "build change2"; }
build "$ASTER" no-cache "$WORK/change2-ref.apk" \
    "$WORK/change2-ref.log"
[ "$(sha "$WORK/change2.apk")" = \
  "$(sha "$WORK/change2-ref.apk")" ] \
    || fail "change2 APK differs from --no-cache APK"
grep -Eq "deflate-reuse [1-9][0-9]*/" "$WORK/change2.log" \
    || fail "second edit did not reuse the deflate parse cache"
pass "second edit reuses deflate parse, byte-identical"

# Serial edit (jobs=1: single-shard name table, serial
# deflate) and native-carrier edit must emit the same
# bytes as their --no-cache references.
sed -i 's/你好，结绳甲/你好，结绳乙/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change3.apk" \
    "$WORK/change3.log" 1
build "$ASTER" no-cache "$WORK/change3-ref.apk" \
    "$WORK/change3-ref.log"
[ "$(sha "$WORK/change3.apk")" = \
  "$(sha "$WORK/change3-ref.apk")" ] \
    || fail "serial change APK differs from --no-cache APK"
build "$ASTER" "$WORK/cache" "$WORK/change3-native.apk" \
    "$WORK/change3-native.log" 4 native
build "$ASTER" no-cache "$WORK/change3-native-ref.apk" \
    "$WORK/change3-native-ref.log" 4 native
[ "$(sha "$WORK/change3-native.apk")" = \
  "$(sha "$WORK/change3-native-ref.apk")" ] \
    || fail "native change APK differs from --no-cache APK"
"$ASTER" verify-t-apk "$WORK/change3-native.apk" \
    > "$WORK/verify-change3.log" 2>&1 \
    || { cat "$WORK/verify-change3.log"; fail "verify-t-apk native change APK"; }
pass "serial + native edits byte-identical, verify PASS"

# Mismatched key pair still fails closed at load: swap in a
# certificate from a second generated key; the build must
# refuse before packaging (the sign/verify probe moved, the
# public-half match check did not).
mkdir -p "$WORK/keys2" "$WORK/keys-bad"
"$ASTER" keygen --dir "$WORK/keys2" > "$WORK/keygen.log" 2>&1 \
    || { cat "$WORK/keygen.log"; fail "keygen keys2"; }
cp -r "$WORK/keys/.aster" "$WORK/keys-bad/.aster"
cp "$WORK/keys2/.aster/debug.crt.pem" \
    "$WORK/keys-bad/.aster/debug.crt.pem"
if env ASTER_KEY_DIR="$WORK/keys-bad" \
    "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" --no-cache \
    --package com.example.slim6probe --label slim6probe \
    --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
    -o "$WORK/badkey.apk" > "$WORK/badkey.log" 2>&1; then
    fail "mismatched key pair built an APK"
fi
grep -q "does not match the private key" "$WORK/badkey.log" \
    || { cat "$WORK/badkey.log"; fail "mismatched key error unnamed"; }
pass "mismatched key pair refused at load"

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
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old-native.apk" \
        "$WORK/old-native.log" 4 native
    [ "$(sha "$WORK/old-native.apk")" = \
      "$(sha "$WORK/native1.apk")" ] \
        || fail "old native APK differs from new APK"
    sed -i 's/你好，结绳乙/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    pass "old binary packages byte-identical (equivalence)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
