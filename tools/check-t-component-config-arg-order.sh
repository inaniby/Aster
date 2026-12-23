#!/bin/sh
# @组件配置 argument order (2026-12-23, TieHuxer designer write-back):
# original 结绳 sample form puts the marker first and the property
# table second:
#   @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
#   @组件配置(父布局 = 线性布局1, {})
# tLowerLayout only looked at args[0] for the table, so the sample
# form failed with "argument is neither a {..} property table nor a
# long-text [[key=value,...]] table". Markers （根布局/父布局） and
# the {..} / [[..]] table are now accepted in any position; unknown
# named arguments, duplicate tables and duplicate markers are named
# errors instead of silent drops.
# Old-fail: ASTER_OLD (pre-fix binary) fails the original-form build
# with the neither-table message above.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-component-config-arg-order.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build aster first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# Original sample form: marker first, table second (root + child).
cat > "$WORK/original.t" <<'EOF'
包名 示例.参数顺序

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, {内容="你好", 宽度=-1, 高度=-2})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF

for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.argorder --label 参数顺序 \
        --so-name argorder \
        "$WORK/original.t" -o "$WORK/original-$carrier.apk" \
        > "$WORK/original-$carrier.out" 2>&1 \
        || { cat "$WORK/original-$carrier.out"; \
             fail "original-form build $carrier"; }
    "$ASTER" verify-t-apk "$WORK/original-$carrier.apk" \
        > "$WORK/verify-$carrier.out" 2>&1 \
        || { cat "$WORK/verify-$carrier.out"; \
             fail "original-form verify $carrier"; }
    grep -q "^PASS verify-t-apk" "$WORK/verify-$carrier.out" \
        || fail "verify PASS line $carrier"
    pass "original form marker-first builds + verifies $carrier"
done

# Long-text table after the marker, and marker-only (no table).
cat > "$WORK/longtext.t" <<'EOF'
包名 示例.参数顺序长文本

类 主窗口
    @组件配置(根布局 = 真)
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, [[内容="你好",宽度=-1,高度=-2]])
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.argorderlt --label 参数顺序长文本 \
    --so-name argorderlt \
    "$WORK/longtext.t" -o "$WORK/longtext.apk" \
    > "$WORK/longtext.out" 2>&1 \
    || { cat "$WORK/longtext.out"; fail "long-text-after-marker build"; }
pass "long-text table after marker + marker-only root builds"

# Table-first form (existing shape) must not regress.
"$ASTER" build-t-apk --carrier activity \
    --package com.example.greeting --label 问候 --so-name greeting \
    examples/t-greeting/main.t -o "$WORK/greeting.apk" \
    > "$WORK/greeting.out" 2>&1 \
    || { cat "$WORK/greeting.out"; fail "table-first greeting build"; }
pass "table-first form (t-greeting) still builds"

# Rejection legs: unknown named argument, duplicate table,
# duplicate marker (named + inside table). Each must fail by name.
reject() {
    name=$1; needle=$2; file=$3
    if "$ASTER" build-t-apk --carrier activity \
        --package com.example.argorderbad --label 参数顺序坏 \
        --so-name argorderbad \
        "$file" -o "$WORK/bad.apk" > "$WORK/bad.out" 2>&1; then
        cat "$WORK/bad.out"
        fail "$name unexpectedly builds"
    fi
    grep -q "$needle" "$WORK/bad.out" \
        || { cat "$WORK/bad.out"; fail "$name failed for a different reason"; }
    pass "$name rejected by name"
}

cat > "$WORK/unknown.t" <<'EOF'
包名 示例.参数顺序未知

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(未知标记 = 真, {})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "unknown named argument" \
    "unknown named argument '未知标记'" "$WORK/unknown.t"

cat > "$WORK/dup-table.t" <<'EOF'
包名 示例.参数顺序重表

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1}, {高度 = -1})
    变量 线性布局1: 线性布局

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "duplicate property table" \
    "duplicate property table" "$WORK/dup-table.t"

cat > "$WORK/dup-marker.t" <<'EOF'
包名 示例.参数顺序重标记

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, {父布局=线性布局1})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "duplicate parent marker" \
    "duplicate '父布局' marker" "$WORK/dup-marker.t"

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.argorder --label 参数顺序 \
        --so-name argorder \
        "$WORK/original.t" -o "$WORK/original-old.apk" \
        > "$WORK/original-old.out" 2>&1; then
        cat "$WORK/original-old.out"
        fail "old binary unexpectedly builds original form"
    fi
    grep -q "argument is neither a {..} property table nor a long-text" \
        "$WORK/original-old.out" \
        || { cat "$WORK/original-old.out"; \
             fail "old binary failed for a different reason"; }
    pass "old binary: original form refused (old-fail shape)"
fi
echo "check-t-component-config-arg-order: all PASS"
