#!/bin/sh
# Stage prefetches + index cuts (2026-12-19 perf-20261219b):
# extra-java, AAR resource collect and degrade-models cache
# units load/deserialise on background threads overlapping
# serial stages (archive-load, extra-java+validate,
# reach-front); wildcard Java imports memoise; pre-bootstrap
# function lookup and reach-front member-symbol lookup are
# indexed instead of linear / five-key scans. None of it may
# change the package: cold, hot and string-edit builds must
# be byte-identical to --no-cache and to the ASTER_T_JOBS=1
# serial shape (prefetches disabled), and verify-t-apk must
# pass. ASTER_TIMING laps name each prefetch join.
# Old-fail: ASTER_OLD (pre-change binary) emits none of the
# prefetch laps.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-prefetch.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build the aster target first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/probe.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
mkdir -p "$WORK/keys"
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log> [jobs]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_TIMING=1 ASTER_T_JOBS=${5:-4} \
        ASTER_KEY_DIR="$WORK/keys" "$1" build-t-apk \
        --carrier activity --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Cold records every unit; hot joins all three prefetches.
build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
for lap in extra-java-prefetch aar-collect-prefetch \
           degrade-models-prefetch; do
    grep -q "timing-lap: $lap" "$WORK/hot.log" \
        || { cat "$WORK/hot.log"; fail "hot build missing $lap lap"; }
done
grep -q "cache extra-java hit" "$WORK/hot.log" \
    || fail "hot build did not hit extra-java cache"
grep -q "cache degrade-models hit" "$WORK/hot.log" \
    || fail "hot build did not hit degrade-models cache"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
pass "hot prefetches join, byte-identical to cold"

# Serial shape (prefetches disabled) and --no-cache agree.
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
if grep -qE "extra-java-prefetch|aar-collect-prefetch|degrade-models-prefetch" "$WORK/serial.log"; then
    fail "ASTER_T_JOBS=1 unexpectedly prefetches"
fi
[ "$(sha "$WORK/serial.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "serial APK differs from cold APK"
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
[ "$(sha "$WORK/ref.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cold APK"
pass "serial and --no-cache byte-identical"

# String edit: prefetched units still hit, package matches
# a --no-cache build of the same source and verifies.
sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" \
    "$WORK/change.log"
for lap in extra-java-prefetch aar-collect-prefetch \
           degrade-models-prefetch; do
    grep -q "timing-lap: $lap" "$WORK/change.log" \
        || fail "change build missing $lap lap"
done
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
pass "change prefetches byte-identical to --no-cache, verify PASS"

# Native carrier joins the same prefetches.
env ASTER_TIMING=1 ASTER_KEY_DIR="$WORK/keys" "$ASTER" \
    build-t-apk --carrier native --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --cache-dir "$WORK/cache" \
    --package com.example.slim6probe --label slim6probe \
    --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
    -o "$WORK/native.apk" > "$WORK/native.log" 2>&1 \
    || { cat "$WORK/native.log"; fail "native build"; }
grep -q "timing-lap: extra-java-prefetch" "$WORK/native.log" \
    || fail "native build missing extra-java-prefetch lap"
"$ASTER" verify-t-apk "$WORK/native.apk" \
    > "$WORK/verify-native.log" 2>&1 \
    || { cat "$WORK/verify-native.log"; fail "verify-t-apk native APK"; }
pass "native carrier prefetches, verify PASS"

# Old-fail leg: the pre-change binary has no prefetch laps.
if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old1.apk" \
        "$WORK/old1.log"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old2.apk" \
        "$WORK/old2.log"
    if grep -qE "extra-java-prefetch|aar-collect-prefetch|degrade-models-prefetch" "$WORK/old2.log"; then
        fail "old binary unexpectedly prefetches (old-fail leg broken)"
    fi
    [ "$(sha "$WORK/old2.apk")" = "$(sha "$WORK/old1.apk")" ] \
        || fail "old hot APK differs from old cold APK"
    pass "old binary has no stage prefetches (old-fail)"
else
    echo "SKIP: ASTER_OLD unset, old-fail leg skipped"
fi
echo "all PASS"
