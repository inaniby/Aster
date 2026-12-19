#!/bin/sh
# Compile-energy round 5, joint/codegen/package line
# (2026-12-20): profile-led, output must not move. Serial
# stage profile on the 79-library template put the joint/
# codegen/package tail in: deflate of the changed .so entry
# (greedy parse-cache payload deser + DP reprice rounds +
# emit trials), ECDSA sign/verify (feMul 32-bit limbs, plus
# a sign/verify self-check probe on every key load -- even
# package-cache-hit builds that never sign), the joint
# prelude tables (reflection tokens inserted into a set then
# filtered, an under-reserved dexMemberNames table rehashing
# ~30k names, a 32k-slot literal-scan table zeroed per
# build), and codegen movedKeys rehashing ~9k keys. Fixes,
# no emitted byte moves:
#
#   * feMul runs 64-bit Montgomery limbs internally (same
#     R = 2^256, exact residues; 32-bit form kept where
#     __int128 is unavailable), so signatures are identical.
#   * Key load keeps the cheap certificate/private-key
#     public-half match; the sign/verify probe runs only at
#     keygen and in buildApk without self-verify (with
#     self-verify, the assembled APK's v1/v2/v3 signatures
#     are verified against the certificate before writing,
#     which proves strictly more). A mismatched pair still
#     fails closed at load (leg below).
#   * Deflate parse-cache payload v4: match frontier packed
#     as 8 x u16 (16 B/position, was 8 x i32), symbol end
#     offsets recomputed instead of stored, payload built by
#     memcpy with exact reserve, first-diff scan word-wise.
#     DP reprice stops on convergence/cycle (deterministic
#     map; remaining rounds only reproduce parses whose
#     emissions were already considered) and reuses its
#     scratch vectors.
#   * Reflection tokens probe dexMemberNames as views and
#     only member names enter the set; dexMemberNames
#     reserves the exact member count; literalScanCache
#     reserves for the kept set, not every function;
#     glueMethod and codegen movedKeys reserve up front.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit (twice, the second exercising
# deflate parse reuse), size-report, patch-.so and
# native-carrier builds must be byte-identical, the hot
# build must still hit joint-seed + dex-prune + package,
# and verify-t-apk must pass. With ASTER_OLD set, the old
# binary must produce the identical package
# (equivalence leg).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy5-joint.XXXXXX")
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
    sed -i 's/你好，结绳甲/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    pass "old binary packages byte-identical (equivalence)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
