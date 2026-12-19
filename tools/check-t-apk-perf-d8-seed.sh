#!/bin/sh
# D8 index prefetch + joint-seed chunked fingerprint
# (2026-12-19 perf-20261219c): the d8 unit (~1.9k converted
# dependency classes) deserialised serially at the d8 stage;
# a small index entry (archive keys + extra-java key +
# package/carrier/peer options + input files -> d8 key) now
# lets a background thread load it after archive-read,
# verified against the real key at the d8 site (mismatch
# discards and loads inline, then refreshes the index). The
# reach-front indexes use view keys / flat first-id
# tables instead of per-symbol string copies and vectors.
# The joint-seed fingerprint's funcs/globals projection walks
# hash in fixed chunks in parallel and combine in order, so
# the key covers the same inputs and is job-count
# independent. Neither may change the package: cold, hot,
# string-edit and native builds must be byte-identical to
# --no-cache and to the ASTER_T_JOBS=1 serial shape, and
# verify-t-apk must pass. ASTER_TIMING lap names the d8
# prefetch join.
# Old-fail: ASTER_OLD (pre-change binary) emits no
# d8-prefetch lap.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-d8-seed.XXXXXX")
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
    env ASTER_TIMING=1 ASTER_T_JOBS=${5:-4} \
        ASTER_KEY_DIR="$WORK/keys" "$1" build-t-apk \
        --carrier ${6:-activity} --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Cold records the d8 unit + index; hot prefetches it.
build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
grep -q "timing-lap: d8-prefetch" "$WORK/hot.log" \
    || { cat "$WORK/hot.log"; fail "hot build missing d8-prefetch lap"; }
grep -q "cache d8 hit" "$WORK/hot.log" \
    || fail "hot build did not hit d8 cache"
grep -q "joint seed hit" "$WORK/hot.log" \
    || fail "hot build did not hit joint seed"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
pass "hot d8 prefetch joins, joint seed hit, byte-identical to cold"

# Serial shape: no prefetch, but the chunked fingerprint is
# job-count independent, so the seed still hits.
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
if grep -q "d8-prefetch" "$WORK/serial.log"; then
    fail "ASTER_T_JOBS=1 unexpectedly prefetches d8"
fi
grep -q "joint seed hit" "$WORK/serial.log" \
    || fail "serial build missed joint seed (fingerprint depends on jobs)"
[ "$(sha "$WORK/serial.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "serial APK differs from cold APK"
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
[ "$(sha "$WORK/ref.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cold APK"
pass "serial (seed hit, no prefetch) and --no-cache byte-identical"

# String edit: the index prediction still hits (peer set
# unchanged), package matches --no-cache and verifies.
sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" \
    "$WORK/change.log"
grep -q "timing-lap: d8-prefetch" "$WORK/change.log" \
    || fail "change build missing d8-prefetch lap"
grep -q "cache d8 hit" "$WORK/change.log" \
    || fail "change build did not hit d8 cache"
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
pass "change d8 prefetch byte-identical to --no-cache, verify PASS"

# Native carrier: first build records its own index entry
# (carrier is in the index key), second prefetches.
build "$ASTER" "$WORK/cache" "$WORK/native1.apk" \
    "$WORK/native1.log" 4 native
build "$ASTER" "$WORK/cache" "$WORK/native2.apk" \
    "$WORK/native2.log" 4 native
grep -q "timing-lap: d8-prefetch" "$WORK/native2.log" \
    || fail "native build missing d8-prefetch lap"
grep -q "cache d8 hit" "$WORK/native2.log" \
    || fail "native build did not hit d8 cache"
[ "$(sha "$WORK/native2.apk")" = "$(sha "$WORK/native1.apk")" ] \
    || fail "native hot APK differs from native cold APK"
"$ASTER" verify-t-apk "$WORK/native2.apk" \
    > "$WORK/verify-native.log" 2>&1 \
    || { cat "$WORK/verify-native.log"; fail "verify-t-apk native APK"; }
pass "native carrier d8 prefetch, verify PASS"

# Old-fail leg: the pre-change binary has no d8 prefetch.
if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old1.apk" \
        "$WORK/old1.log"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old2.apk" \
        "$WORK/old2.log"
    if grep -q "d8-prefetch" "$WORK/old2.log"; then
        fail "old binary unexpectedly prefetches d8 (old-fail leg broken)"
    fi
    [ "$(sha "$WORK/old2.apk")" = "$(sha "$WORK/old1.apk")" ] \
        || fail "old hot APK differs from old cold APK"
    pass "old binary has no d8 prefetch (old-fail)"
else
    echo "SKIP: ASTER_OLD unset, old-fail leg skipped"
fi
echo "all PASS"
