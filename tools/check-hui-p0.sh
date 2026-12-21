#!/bin/sh
# HUI 纯 .t 绳包 P0: @声明式组件 门控展开 / @HUI主题 /
# 触发无参事件 / 静态属性读 / 计数器双载体构建+校验。
# Usage: sh tools/check-hui-p0.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-hui-p0.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
BIN=$(CDPATH= cd -- "$(dirname -- "$BIN")" && pwd)/$(basename -- "$BIN")

# 1. 静态属性读（旧败: wrong argument count calling 主色）
cat >"$TMP/static-prop.t" <<'TEOF'
包名 示例.探针
类 主题
    @静态
    变量 内部主色 : 整数 = 123
    @静态
    属性读 主色() : 整数
        返回 内部主色
    结束 属性
结束 类
类 启动窗口
    事件 启动窗口:创建完毕()
        变量 x : 整数 = 主题.主色
        显示问候([[hi]])
    结束 事件
结束 类
TEOF
"$BIN" build-t-apk --carrier activity --package com.example.hui_probe \
    --label probe --so-name probe "$TMP/static-prop.t" \
    -o "$TMP/static-prop.apk" >/dev/null 2>&1
echo "PASS static property read builds"

# 2. 标记字段严格校验: 未知属性具名失败带 suggestion
cat >"$TMP/bad-prop.t" <<'TEOF'
包名 示例.探针
@声明式组件
类 组件基类
    方法 添加组件(子组件 : 组件基类)
    结束 方法
结束 类
类 文本组件 : 组件基类
    变量 文本 : 文本 = [[]]
结束 类
类 启动窗口
    @组件配置({不存在=1}, 父布局=根布局)
    变量 标题 : 文本组件
    变量 根布局 : 组件基类
结束 类
TEOF
if "$BIN" lower-t --program --diagnostics-json "$TMP/bad-prop.t" \
    >"$TMP/bad.out" 2>"$TMP/bad.err"; then
    echo "FAIL unknown property accepted"; exit 1
fi
grep -q "不存在" "$TMP/bad.err" || { cat "$TMP/bad.err"; exit 1; }
echo "PASS marked field unknown property rejected by name"

# 2b. 根布局无 创建完毕 入口合成（旧败: 窗口对象不创建、
# 布局语句不跑、真机画面空白；dex peer=0）
STDLIB79=$(find stdlib-t -name '*.t' | sort)
HUI=$(find stdlib-t-hui -name '*.t' | sort)
"$BIN" lower-t --program --dump $STDLIB79 $HUI \
    examples/hui-counter/main.t >"$TMP/dump.out" 2>/dev/null
grep -q "event-handler 启动窗口.创建完毕" "$TMP/dump.out" || {
    echo "FAIL root-layout window without 创建完毕 has no entry handler"
    exit 1; }
echo "PASS root-layout entry handler synthesized"

# 2c. 平台桥 @code 叶子必须静态（旧败: 实例叶子 peer 接收者
# 为伪 jobject，CallVoidMethodA 双载体 SIGSEGV 2026-12-21）
grep -q "#this.getResources" stdlib-t-hui/平台桥.t && {
    echo "FAIL platform bridge @code leaf uses #this receiver"
    exit 1; }
grep -A1 "^	@静态" stdlib-t-hui/平台桥.t | \
    grep -q "方法 同步系统深色" || {
    echo "FAIL 同步系统深色 is not a static leaf"; exit 1; }
echo "PASS platform bridge dark-mode leaf is static"

# 3. 计数器双载体构建 + 独立校验
STDLIB79=$(find stdlib-t -name '*.t' | sort)
HUI=$(find stdlib-t-hui -name '*.t' | sort)
for carrier in activity native; do
    "$BIN" build-t-apk --carrier $carrier --placeholder-externals \
        --runtime-dir src/runtime --package com.example.hui_counter \
        --label HUI计数器 --so-name huicounter \
        $STDLIB79 $HUI examples/hui-counter/main.t \
        -o "$TMP/counter-$carrier.apk" >"$TMP/$carrier.out" 2>&1 \
        || { cat "$TMP/$carrier.out"; exit 1; }
    grep -Eq "peer=[1-9]" "$TMP/$carrier.out" || {
        echo "FAIL counter $carrier dex peer=0 (entry window not rooted)"
        cat "$TMP/$carrier.out"; exit 1; }
    "$BIN" verify-t-apk "$TMP/counter-$carrier.apk" >/dev/null 2>&1
    echo "PASS hui counter $carrier build+verify $(wc -c <"$TMP/counter-$carrier.apk") B"
done
echo "ALL PASS: check-hui-p0"
