#!/bin/sh
# Bootstrap closure/materialise acceleration
# (perf-bootstrap-materialise, 2026-12-18): the segmented
# bootstrap hit path spent its closure stage on hash-table
# allocation churn and repeated name resolution --
# unordered_map<string_view, vector> name tables for the
# snapshot (35k items) and the lowering segment (13k),
# per-peer-per-iteration "p7_register_N" string allocation
# + double hash lookups in the peer fixpoint, a serial
# re-walk of every live lowering body for the dispatched
# vtable-slot union, per-peer ancestor-method unordered_set
# rebuilds, and unmemoised DEX descriptor scans / peer
# method-list scans per fixup occurrence. The snapshot and
# lowering name tables are now flat head-id + next-chain
# tables, peer register/glue/leaf names resolve to node ids
# once, slot suffixes are recorded during the parallel
# edge walk, ancestor method sets memoise per binary name,
# DEX descriptor/owner/(peer,method) rootings memoise, and
# materialise partitions into jobs*8 dynamically grabbed
# ranges. Closure sub-step laps (closure-snap-read ..
# closure-override) print under ASTER_TIMING=1. Packages
# must stay byte-identical cold/hot/change, v1+v2+v3
# signing and default events untouched, verify PASS.
# Old-fail: a pre-change tree has no byNameNext flat chain
# or closure laps, so the structural greps below fail; a
# pre-change binary (ASTER_OLD) prints no closure lap lines
# while producing the same APK bytes and the same
# materialised counts.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-bootstrap-closure.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# --- structural -------------------------------------------
grep -q "byNameNext" src/aster.cpp \
    || fail "snapshot byName is not a flat chain (old-fail)"
grep -q "closure-peer-fixpoint" src/aster.cpp \
    || fail "closure laps missing (old-fail)"
grep -q "peerFixupRooted" src/aster.cpp \
    || fail "DEX fixup memoisation missing (old-fail)"
grep -q "lowerSlotSpan" src/aster.cpp \
    || fail "slot suffix recording missing (old-fail)"
pass "structural: flat name chains, peer ids, memos, laps"

# --- fixture (same shape as check-t-apk-snapshot-reuse) ---
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.闭包探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.闭包探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
EOF
build() { # build <bin> <cache> <out.apk> <log>
    ASTER_TIMING=1 ASTER_BOOTSTRAP_DEBUG=1 "$1" build-t-apk \
        --carrier activity --cache-dir "$2" \
        --package com.example.closure_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
mat_line() { grep "globals materialised" "$1" | tail -1; }

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
grep -q "cache bootstrap hit" "$WORK/hot.out" \
    || fail "hot build did not hit the bootstrap snapshot"
grep -q "timing-lap: closure-snap-load" "$WORK/hot.out" \
    || fail "hot build printed no closure laps"
grep -q "timing-lap: closure-peer-fixpoint" "$WORK/hot.out" \
    || fail "hot build printed no peer-fixpoint lap"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
grep -q "^PASS verify-t-apk" "$WORK/hot.verify" \
    || fail "verify PASS line missing"
pass "cold/hot byte-identical, closure laps, verify PASS"

# String edit (change档): still a bootstrap hit, bytes move
# only with the literal.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
mv "$WORK/probe2.t" "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" "$WORK/change.out"
grep -q "cache bootstrap hit" "$WORK/change.out" \
    || fail "change build did not hit the bootstrap snapshot"
[ "$(mat_line "$WORK/change.out")" = "$(mat_line "$WORK/hot.out")" ] \
    || fail "change materialised counts differ from hot"
pass "change档 bootstrap hit, same materialised counts"

# --- old-fail / byte identity against the old binary ------
if [ -n "${ASTER_OLD:-}" ]; then
    sed 's/"yo"/"hi"/' "$WORK/probe.t" > "$WORK/probe2.t"
    mv "$WORK/probe2.t" "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    if grep -q "timing-lap: closure-" "$WORK/old-hot.out"; then
        fail "old binary printed closure laps (not old-fail)"
    fi
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "old/new hot APK bytes differ"
    [ "$(mat_line "$WORK/old-hot.out")" = \
      "$(mat_line "$WORK/hot.out")" ] \
        || fail "old/new materialised counts differ"
    pass "old-fail: no closure laps; bytes + counts identical"
else
    echo "SKIP: ASTER_OLD unset, old-fail leg not run"
fi
echo "check-t-apk-bootstrap-closure: all PASS"
