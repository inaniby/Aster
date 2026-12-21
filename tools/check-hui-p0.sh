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
# 2c2. 平台桥装宿主画板不能走 置窗口布局（旧败: 入口窗口
# 实例叶子懒绑脱离框架的窗口 peer，setContentView 落空
# 画面灰底 2026-12-21；须静态叶子经 view.getContext()
# 回载体 Activity）
grep -q "		置窗口布局" stdlib-t-hui/平台桥.t && {
    echo "FAIL platform bridge installs host canvas via 置窗口布局"
    exit 1; }
grep -A1 "^	@静态" stdlib-t-hui/平台桥.t | \
    grep -q "方法 安装宿主画板" || {
    echo "FAIL 安装宿主画板 is not a static leaf"; exit 1; }
echo "PASS platform bridge host install is static"
# 2c3. 子组件表不能用 集合<组件基类>（旧败: 集合是
# ArrayList 指代代理，纯 .t 组件入表变 null，测量
# 虚分发 SIGSEGV 2026-12-21；须定长数组存 native 半）
grep -q "变量 子组件表 : 集合" stdlib-t-hui/核心.t && {
    echo "FAIL child table uses 集合 proxy"
    exit 1; }
echo "PASS child table is native array"

# 2d. peer 懒绑按具体类分发（旧败: 基类属性/参数首触绑基类
# peer，子类叶子 CallVoidMethodA 接收者类不兼容真机 SIGSEGV
# 2026-12-21）。四种首触顺序探针主机断言分发符号在包内；
# ASTER_OLD 给定时旧包同探针必须无分发符号（旧败腿）。
# 真机判定不在本套件（虚拟屏双载体，见 REPORT）。
peer_probe() {
    # $1=name $2=body-file
    "$BIN" build-t-apk --carrier activity --no-strip \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.peer_probe --label probe \
        --so-name probe $STDLIB79 "$2" \
        -o "$TMP/peer-$1.apk" >"$TMP/peer-$1.out" 2>&1 \
        || { cat "$TMP/peer-$1.out"; exit 1; }
    "$BIN" verify-t-apk "$TMP/peer-$1.apk" >/dev/null 2>&1
    mkdir -p "$TMP/peer-$1-unzip"
    unzip -o -q "$TMP/peer-$1.apk" -d "$TMP/peer-$1-unzip"
    so=$(find "$TMP/peer-$1-unzip" -name '*.so' | head -1)
    strings "$so" | grep -qx "p7_create_for_native" || {
        echo "FAIL peer probe $1: no p7_create_for_native in .so"
        exit 1; }
    strings "$so" | grep -qx "g_p7_dispatch_table" || {
        echo "FAIL peer probe $1: dispatch table pruned"
        exit 1; }
    echo "PASS peer lazy-bind dispatch probe $1"
}
cat >"$TMP/peer-base-attr.t" <<'TEOF'
包名 示例.探针
类 启动窗口 : 窗口
    变量 宿主画板 : 画板?
    事件 启动窗口:创建完毕()
        宿主画板 = 创建 画板
        订阅事件 宿主画板
        宿主画板.支持触摸 = 真
        置窗口布局(宿主画板)
        宿主画板.刷新显示()
    结束 事件
    事件 宿主画板:绘制操作(画布 : 画布对象)
        画布.填充(-16777216)
    结束 事件
结束 类
TEOF
cat >"$TMP/peer-base-param.t" <<'TEOF'
包名 示例.探针
类 启动窗口 : 窗口
    变量 宿主画板 : 画板?
    事件 启动窗口:创建完毕()
        宿主画板 = 创建 画板
        订阅事件 宿主画板
        置窗口布局(宿主画板)
        宿主画板.刷新显示()
    结束 事件
    事件 宿主画板:绘制操作(画布 : 画布对象)
        画布.填充(-16777216)
    结束 事件
结束 类
TEOF
cat >"$TMP/peer-subclass-first.t" <<'TEOF'
包名 示例.探针
类 启动窗口 : 窗口
    变量 宿主画板 : 画板?
    事件 启动窗口:创建完毕()
        宿主画板 = 创建 画板
        订阅事件 宿主画板
        宿主画板.刷新显示()
        宿主画板.支持触摸 = 真
        置窗口布局(宿主画板)
    结束 事件
    事件 宿主画板:绘制操作(画布 : 画布对象)
        画布.填充(-16777216)
    结束 事件
结束 类
TEOF
cat >"$TMP/peer-declarative.t" <<'TEOF'
包名 示例.探针
类 启动窗口 : 窗口
    @组件配置({宽度=-1, 内容=[[x]]}, 父布局=根布局)
    变量 结果框 : 文本框
    事件 启动窗口:创建完毕()
        结果框.内容 = [[y]]
    结束 事件
结束 类
TEOF
peer_probe base-attr "$TMP/peer-base-attr.t"
peer_probe base-param "$TMP/peer-base-param.t"
peer_probe subclass-first "$TMP/peer-subclass-first.t"
peer_probe declarative "$TMP/peer-declarative.t"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t-apk --carrier activity --no-strip \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.peer_probe --label probe \
        --so-name probe $STDLIB79 "$TMP/peer-base-param.t" \
        -o "$TMP/peer-old.apk" >"$TMP/peer-old.out" 2>&1 \
        || { cat "$TMP/peer-old.out"; exit 1; }
    mkdir -p "$TMP/peer-old-unzip"
    unzip -o -q "$TMP/peer-old.apk" -d "$TMP/peer-old-unzip"
    so=$(find "$TMP/peer-old-unzip" -name '*.so' | head -1)
    if strings "$so" | grep -qx "p7_create_for_native"; then
        echo "FAIL old binary already has peer dispatch (old-fail shape gone)"
        exit 1
    fi
    echo "PASS old binary lacks peer dispatch (old-fail leg)"
fi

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
