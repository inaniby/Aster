#!/bin/sh
# Bootstrap peer-root precision (perf-bootstrap-100ms,
# 2026-12-18): the segmented bootstrap closure used to root
# every peer's leaf glue (p7_leaf_N) and create symbol
# (__aster_cn_new_class_*) unconditionally. That made the
# peer fixpoint's reached test (leaf/new/glue live) true for
# every peer by construction: 305/307 peers native and
# 4299/4872 bootstrap functions materialised on the
# 79-file template, against 15 peers / 22 glue the joint
# fixpoint actually keeps. Leaf glue and create symbols are
# ordinary call targets -- lowering rewrites leaf call
# sites into .t method bodies, construction sites call the
# create symbol directly, and neither name is p7_peer_*
# method glue -- so the lower/snapshot edges already follow
# them from any live caller, the leaf -> register/create
# chain keeps holder peers exactly when a live caller
# reaches the leaf, and the self-test surface reaches every
# peer through p7_peer_selftest's own edges. The wholesale
# rooting is gone. Native peers' method glue is likewise
# not rooted wholesale (the amplifier ring: glue -> .t
# method -> further peers' leaf -> those peers native ->
# their whole glue surface, 157/307 native on the
# template); glue definitions materialise as leaves and
# glue edges follow only for DEX fixup targets, ancestor
# overrides, event glue, reflection names and the
# self-test surface -- the set joint member-gc roots glue
# from.
# Packages must stay byte-identical cold/hot/change,
# v1+v2+v3 signing and default events untouched,
# verify PASS.
# Merge synthesis with reach-front (2026-12-18): the
# unused fixture class is now trimmed before peer
# derivation, so it never becomes a peer at all and the
# closure line reads native 1/1 (only the used peer),
# not 1/2. The criterion is therefore exactly one
# native peer plus the reach-front line and no derived
# unused peer -- wholesale rooting would still read
# 2/2 with the unused peer derived, so old-fail holds.
# Old-fail: a pre-change tree still carries the wholesale
# rootIds(peerIds[i].leaf) loop, so the structural grep
# below fails; a pre-change binary (ASTER_OLD) reports
# every peer native (2/2, unused peer derived). Bytes
# may differ from the old binary: reach-front trims the
# unused class, which is the point of the merge.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-bootstrap-peer-roots.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# --- structural -------------------------------------------
if grep -q "rootIds(peerIds\[i\].leaf)" src/aster.cpp; then
    fail "wholesale leaf rooting still present (old-fail)"
fi
grep -q "perf-bootstrap-100ms" src/aster.cpp \
    || fail "peer-root precision marker missing (old-fail)"
pass "structural: no wholesale leaf/new rooting"

# --- fixture: one used leaf peer, one unused leaf peer ----
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.根探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
类 未用工具
    @静态
    方法 取蓝(颜色 : 整数) : 整数
        code return android.graphics.Color.blue(#颜色);
    结束 方法
    方法 双倍(值 : 整数) : 整数
        返回 值 + 值
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.根探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <bin> <cache> <out.apk> <log>
    ASTER_TIMING=1 ASTER_BOOTSTRAP_DEBUG=1 "$1" build-t-apk \
        --carrier activity --cache-dir "$2" \
        --package com.example.peer_roots_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
native_frac() { # native_frac <log> -> "native total"
    sed -n 's/.*peer candidates [0-9]* native \([0-9]*\)\/\([0-9]*\).*/\1 \2/p' "$1" | tail -1
}
mat_line() { grep "globals materialised" "$1" | tail -1; }

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
grep -q "cache bootstrap hit" "$WORK/hot.out" \
    || fail "hot build did not hit the bootstrap snapshot"
set -- $(native_frac "$WORK/hot.out")
[ -n "${1:-}" ] || fail "no closure debug line in hot log"
echo "peer native $1/$2, $(mat_line "$WORK/hot.out")"
[ "$1" -eq 1 ] \
    || fail "native peers != 1 ($1/$2): wholesale rooting is back"
grep -q "reach-front entry" "$WORK/hot.out" \
    || fail "no reach-front line (unused class not trimmed?)"
if grep -q "peer 未用工具 ->" "$WORK/hot.out"; then
    fail "unused peer derived despite reach-front"
fi
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
grep -q "^PASS verify-t-apk" "$WORK/hot.verify" \
    || fail "verify PASS line missing"
pass "cold/hot byte-identical, only used peer native, unused peer trimmed, verify PASS"

# String edit (change档): still a bootstrap hit, same
# materialised counts, unused peer still not native.
sed 's/"hi"/"yo"/' "$WORK/probe.t" > "$WORK/probe2.t"
mv "$WORK/probe2.t" "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" "$WORK/change.out"
grep -q "cache bootstrap hit" "$WORK/change.out" \
    || fail "change build did not hit the bootstrap snapshot"
[ "$(mat_line "$WORK/change.out")" = "$(mat_line "$WORK/hot.out")" ] \
    || fail "change materialised counts differ from hot"
set -- $(native_frac "$WORK/change.out")
[ "$1" -eq 1 ] \
    || fail "change档 native peers != 1 ($1/$2)"
pass "change档 bootstrap hit, same counts, only used peer native"

# --- old-fail against the old binary ---------------------
if [ -n "${ASTER_OLD:-}" ]; then
    sed 's/"yo"/"hi"/' "$WORK/probe.t" > "$WORK/probe2.t"
    mv "$WORK/probe2.t" "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    set -- $(native_frac "$WORK/old-hot.out")
    echo "old peer native $1/$2, $(mat_line "$WORK/old-hot.out")"
    [ "$1" -eq "$2" ] && [ "$2" -gt 1 ] \
        || fail "old binary not all-native incl. unused ($1/$2, not old-fail)"
    grep -q "peer 未用工具 ->" "$WORK/old-hot.out" \
        || fail "old binary did not derive unused peer (not old-fail)"
    pass "old-fail: all peers native incl. unused; new trims it"
else
    echo "SKIP: ASTER_OLD unset, old-fail leg not run"
fi
echo "check-t-apk-bootstrap-peer-roots: all PASS"
