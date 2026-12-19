#!/bin/sh
# Compile-energy round 4, joint/codegen/package line
# (2026-12-19): profile-led, output must not move. Hot
# stage timings on the 79-library template put the joint
# tail in: joint-dex-classes (~83 ms wall under contention,
# destroying the pre-prune ~2.2k-class vector), the
# joint-seed fingerprint funcs walk (~62 ms, mostly
# re-inserting ~30k DEX member names into an unordered_set
# for the exact-name projection), and a tail of tree/node
# tables rebuilt per build. Fixes, no emitted byte moves:
#
#   * The pre-prune DEX class vector is parked in a leaked
#     holder instead of destroyed (resident builds already
#     did this); nothing reads it after the move and the
#     process exits with the build.
#   * The seed fingerprint's exact-name probe reuses the
#     flat dexMemberNames table plus a flat .t-class-name
#     set; namedStringIndex / stringTextCache /
#     literalScanCache / glueMethod / slot-scan caches are
#     flat view tables (views into peers/globals/AST names);
#     matched/boundary projection reuses its vector and
#     writes views. Fingerprint bytes are unchanged, so
#     joint-seed / dex-prune / package cache keys are the
#     same keys the old binary derived.
#   * dexGc classes/report move out of jointResult instead
#     of copying every pruned name and keep-reason.
#   * Kept-name scans (seed verify, slot scan, class-of
#     literals) probe a flat view set instead of walking
#     std::set per function/global; thunk owner/method are
#     views, not substring copies.
#   * Reach-front fnByName/newClassOwners are flat tables
#     and the three member indexes are flat first-id +
#     duplicate overflow (insertion order preserved).
#   * Packaging moves dex/resources/extra entries into
#     extras and keeps a package-cache hit as the payload
#     string instead of copying the whole APK.
#   * One-shot success _exits after flushing output and
#     async cache stores instead of unwinding the whole
#     program/DEX/table graph (the daemon child already
#     finished this way); the patch-.so path flushes too.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit, size-report, patch-.so and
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
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy4-joint.XXXXXX")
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
