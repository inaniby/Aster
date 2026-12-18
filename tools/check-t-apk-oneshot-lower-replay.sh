#!/bin/sh
# One-shot lower segment replay (2026-12-19): the incremental
# lower segments (manifest + chunked bundle + register /
# instantiation snapshots) used to replay only inside the
# resident daemon; a one-shot build re-lowered the whole
# 79-file basic library on every invocation (~145 ms of the
# hot build). The units were already serialised to the disk
# cache, so a one-shot build now loads them into a local
# store and replays exactly like the daemon child: a
# body-only edit re-lowers only the changed classes, and any
# load doubt falls back to a recording lower. Packages must
# be byte-identical to --no-cache builds (cold, hot, after a
# string edit) and verify-t-apk must pass.
# Old-fail: ASTER_OLD (pre-change binary) one-shot builds
# never log "lower segment replay".
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-oneshot-lower.XXXXXX")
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
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log>
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_KEY_DIR="$WORK/keys" "$1" build-t-apk \
        --carrier activity --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Cold one-shot records the segment units; hot replays them.
build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
grep -q "lower segment record" "$WORK/cold.log" \
    || { cat "$WORK/cold.log"; fail "cold build did not record segments"; }
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
grep -q "lower segment replay" "$WORK/hot.log" \
    || { cat "$WORK/hot.log"; fail "hot one-shot build did not replay segments"; }
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot replay APK differs from cold APK"
pass "one-shot cold records, hot replays, byte-identical"

# String edit: replay re-lowers only the changed class and
# matches a --no-cache build of the same source byte for byte.
sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" "$WORK/change.log"
grep -q "lower segment replay" "$WORK/change.log" \
    || { cat "$WORK/change.log"; fail "change build did not replay segments"; }
build "$ASTER" no-cache "$WORK/change-ref.apk" "$WORK/change-ref.log"
[ "$(sha "$WORK/change.apk")" = "$(sha "$WORK/change-ref.apk")" ] \
    || fail "change replay APK differs from --no-cache APK"
[ "$(sha "$WORK/change.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "change APK identical to cold APK (edit lost)"
"$ASTER" verify-t-apk "$WORK/change.apk" > "$WORK/verify.log" 2>&1 \
    || { cat "$WORK/verify.log"; fail "verify-t-apk change APK"; }
pass "one-shot change replay byte-identical to --no-cache, verify PASS"

# A second edit replays from bundle + individual overrides.
sed -i 's/你好，结绳？/你好，结绳。/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change2.apk" "$WORK/change2.log"
grep -q "lower segment replay" "$WORK/change2.log" \
    || { cat "$WORK/change2.log"; fail "second change did not replay"; }
build "$ASTER" no-cache "$WORK/change2-ref.apk" "$WORK/change2-ref.log"
[ "$(sha "$WORK/change2.apk")" = "$(sha "$WORK/change2-ref.apk")" ] \
    || fail "second change replay APK differs from --no-cache APK"
pass "second change replay (bundle + overrides) byte-identical"

# Old-fail leg: the pre-change binary never replays one-shot.
if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old1.apk" "$WORK/old1.log"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old2.apk" "$WORK/old2.log"
    if grep -q "lower segment replay" "$WORK/old2.log"; then
        fail "old binary unexpectedly replays one-shot (old-fail leg broken)"
    fi
    pass "old binary one-shot does not replay (old-fail)"
else
    echo "SKIP: ASTER_OLD unset, old-fail leg skipped"
fi
echo "all PASS"
