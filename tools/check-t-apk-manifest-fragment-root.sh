#!/bin/sh
# Manifest-fragment referenced class reach root (2026-12-20,
# TieHuxer MD-template debug-log provider): a class named only
# by a manifest fragment (<provider android:name=.../> on an
# unrelated holder class) has no code reference, so reach-front
# pruned it before peer derivation and the build then refused
# to ship a component whose class is missing from the DEX.
# The referenced class is now a whole-surface reach root.
# Control leg: a fragment naming its own declaring class keeps
# R6 conditional semantics (pruned when otherwise unreachable).
# Old-fail: ASTER_OLD (pre-fix binary) fails the provider build
# with "names class ... not defined in the DEX class set".
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-manifest-fragment-root.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build aster first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/provider.t" <<'EOF'
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类

@输出名("AsterDebugLogProvider")
@导入Java("android.content.ContentProvider")
@导入Java("android.content.ContentValues")
@导入Java("android.database.Cursor")
@导入Java("android.net.Uri")
@后缀代码("extends ContentProvider")
类 调试日志注入
    @code
    @Override public boolean onCreate() {
        android.util.Log.e("AsterDebugLog", "provider onCreate");
        return true;
    }
    @Override public Cursor query(Uri u, String[] p, String s,
            String[] a, String o) { return null; }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s,
            String[] a) { return 0; }
    @end
结束 类

@附加清单([[<provider android:name=".AsterDebugLogProvider" android:authorities="com.example.fragroot.asterdebuglog" android:exported="false" android:initOrder="100"/>]])
类 清单持有者
    @静态
    方法 占位()
    结束 方法
结束 类

@输出名("ProbeService")
@附加清单([[<service android:name=".ProbeService" android:permission="android.permission.BIND_ACCESSIBILITY_SERVICE"><intent-filter><action android:name="android.accessibilityservice.AccessibilityService" /></intent-filter></service>]])
@导入Java("android.accessibilityservice.AccessibilityService")
@后缀代码("extends AccessibilityService")
类 探针服务
    @静态
    方法 标记() : 整数
        返回 7
    结束 方法
结束 类
EOF

for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.fragroot --label fragroot \
        --so-name fragroot --peer-class 探针服务 \
        "$WORK/provider.t" -o "$WORK/provider-$carrier.apk" \
        > "$WORK/provider-$carrier.out" 2>&1 \
        || { cat "$WORK/provider-$carrier.out"; \
             fail "provider build $carrier"; }
    grep -q "reach-front entry 主窗口 classes " \
        "$WORK/provider-$carrier.out" \
        || fail "no reach-front line $carrier"
    # Referenced provider class derived + kept.
    grep -q "peer 调试日志注入 -> com/example/fragroot/AsterDebugLogProvider" \
        "$WORK/provider-$carrier.out" \
        || { cat "$WORK/provider-$carrier.out"; \
             fail "provider peer not derived $carrier"; }
    # R6 control: self-declared service still pruned.
    grep -q "declared-class component <service com/example/fragroot/ProbeService> from 探针服务 pruned" \
        "$WORK/provider-$carrier.out" \
        || { cat "$WORK/provider-$carrier.out"; \
             fail "self-declared service not pruned $carrier"; }
    "$ASTER" verify-t-apk "$WORK/provider-$carrier.apk" \
        > "$WORK/verify-$carrier.out" 2>&1 \
        || { cat "$WORK/verify-$carrier.out"; \
             fail "verify $carrier"; }
    grep -q "^PASS verify-t-apk" "$WORK/verify-$carrier.out" \
        || fail "verify PASS line $carrier"
    mkdir -p "$WORK/unzip-$carrier"
    unzip -o -q "$WORK/provider-$carrier.apk" \
        -d "$WORK/unzip-$carrier" || fail "unzip $carrier"
    DEX="$WORK/unzip-$carrier/classes.dex"
    [ -f "$DEX" ] || fail "dex missing $carrier"
    grep -aq "AsterDebugLogProvider" "$DEX" \
        || fail "provider class absent from DEX $carrier"
    if grep -aq "ProbeService" "$DEX"; then
        fail "pruned ProbeService still in DEX $carrier"
    fi
    pass "manifest-fragment referenced class rooted $carrier (R6 self-declared pruned, verify PASS)"
done

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.fragroot --label fragroot \
        --so-name fragroot --peer-class 探针服务 \
        "$WORK/provider.t" -o "$WORK/provider-old.apk" \
        > "$WORK/provider-old.out" 2>&1; then
        cat "$WORK/provider-old.out"
        fail "old binary unexpectedly builds provider probe"
    fi
    grep -q "names class com/example/fragroot/AsterDebugLogProvider which is not defined in the DEX class set" \
        "$WORK/provider-old.out" \
        || { cat "$WORK/provider-old.out"; \
             fail "old binary failed for a different reason"; }
    pass "old binary: fragment-referenced provider pruned, build refused (old-fail shape)"
fi
echo "check-t-apk-manifest-fragment-root: all PASS"
