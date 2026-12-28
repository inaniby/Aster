#!/bin/sh
# HUI P1: 输入/选择/展示/滚动/导航组件族 + 输入法/无障碍
# 桥 + 设置页全目录双载体构建+校验, 计数器不回归。
# Usage: sh tools/check-hui-p1.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/check-hui-p1.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
BIN=$(CDPATH= cd -- "$(dirname -- "$BIN")" && pwd)/$(basename -- "$BIN")
STD=$(find stdlib-t -name '*.t' | sort)
HUI=$(find stdlib-t-hui -name '*.t' | sort)

build_verify() {
    name=$1; src=$2
    for carrier in activity native; do
        "$BIN" build-t-apk --carrier "$carrier" \
            --placeholder-externals --runtime-dir src/runtime \
            --package com.example.hui_p1 --label p1 --so-name p1 \
            $STD $HUI "$src" -o "$TMP/$name-$carrier.apk" \
            >"$TMP/$name-$carrier.log" 2>&1 || {
            echo "FAIL $name $carrier build"; tail -5 "$TMP/$name-$carrier.log"; exit 1; }
        "$BIN" verify-t-apk "$TMP/$name-$carrier.apk" >/dev/null 2>&1 || {
            echo "FAIL $name $carrier verify"; exit 1; }
        # 绳包内不得有未解析占位（旧败: 可空字段接收者静默占位）
        # 组件基类[64] 注记为旧定长形残留豁免（B7 已动态化）
        if grep "stdlib-t-hui/.*placeholder lowered" "$TMP/$name-$carrier.log" | grep -qv "组件基类\[64\]"; then
            echo "FAIL $name $carrier unresolved placeholder in rope"
            grep "stdlib-t-hui/.*placeholder lowered" "$TMP/$name-$carrier.log" | grep -v "组件基类\[64\]"
            exit 1
        fi
        echo "PASS $name $carrier $(wc -c <"$TMP/$name-$carrier.apk") B"
    done
}

# 设置页全目录 + 计数器不回归
build_verify settings examples/hui-settings/main.t
build_verify counter examples/hui-counter/main.t
# B1 文本补洞探针: 换行/省略/字距/字体缩放双载体
build_verify textprobe examples/hui-text/main.t
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/textprobe-activity.apk" classes.dex >"$TMP/text.dex" 2>/dev/null || true
    grep -aq "fontScale" "$TMP/text.dex" || {
        echo "FAIL B1 activity dex missing fontScale sync"; exit 1; }
    unzip -p "$TMP/textprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/text.so" 2>/dev/null || true
    grep -aq "…" "$TMP/text.so" || {
        echo "FAIL B1 native so missing ellipsis"; exit 1; }
    # device77: native fontScale only via IME view context, never
    # installed on input-less pages -> silent 1000. Fix falls back
    # to Application context and logs source=app/ime; old dex has
    # no source= string (old FAIL).
    unzip -p "$TMP/textprobe-native.apk" classes.dex >"$TMP/text-native.dex" 2>/dev/null || true
    grep -aq "source=" "$TMP/text-native.dex" || {
        echo "FAIL B1 native dex missing fontScale source fallback"; exit 1; }
    grep -aq "source=app" "$TMP/text.dex" || {
        echo "FAIL B1 activity dex missing fontScale source log"; exit 1; }
    echo "PASS B1 text ellipsis + fontScale sync needles"
fi

# B2 输入补洞探针: 选区/剪贴板/闪烁/多行纵滚/校验
build_verify inputprobe examples/hui-input/main.t
if command -v strings >/dev/null 2>&1; then
    for carrier in activity native; do
        unzip -p "$TMP/inputprobe-$carrier.apk" classes.dex >"$TMP/input-$carrier.dex" 2>/dev/null || true
        # device80 键盘避让未实证: 虚拟屏无键盘像素、聚焦后
        # dump 不可用。避让排布后打 hui kb avoid 日志直证
        # (旧包 dex 无此串即旧 FAIL)。
        # device81 键盘避让未成立: targetSdk 35 edge-to-edge
        # 下 adjustResize 不再收缩, 双载体 0/2 收缩。修复:
        # 宿主/IME View 接 IME insets 稳定值扣内容高。旧包
        # (device81) 双载体 dex 无 setOnApplyWindowInsetsListener
        # 与 hui ime inset 串即旧 FAIL, 新包有即新 PASS。
        # 监听须安装方法内具名变量形 (TieDirect 先例);
        # 构造器匿名类/重写 onApplyWindowInsets/两层
        # 匿名类引用外层静态字段均被前端静默丢弃或
        # 占位 (dex 无串/宿主整类被裁实证), 延迟应用
        # 转交静态方法一层匿名形。
        for needle in ClipboardManager setPrimaryClip getPrimaryClip \
            SOFT_INPUT_ADJUST_RESIZE SOFT_INPUT_STATE_HIDDEN \
            "hui kb avoid" "hui ime wanted" "hui a11y clear" \
            setOnApplyWindowInsetsListener "hui ime inset"; do
            grep -aq "$needle" "$TMP/input-$carrier.dex" || {
                echo "FAIL B2 $carrier dex missing $needle"; exit 1; }
        done
    done
    # device82: 语义同步日志只安卓窗口宿主 (原生无无障碍
    # 通道、宿主类被裁), 只查 activity dex。
    grep -aq "hui sem sync" "$TMP/input-activity.dex" || {
        echo "FAIL B2 activity dex missing hui sem sync"; exit 1; }
    # polish4 启动自动弹键盘: onCheckIsTextEditor 改
    # huiImeWanted/huiNativeImeWanted 门控 + STATE_HIDDEN
    # (device126 安卓窗口启动自动弹键盘复现; 旧 dex
    # 无 wanted 字段/STATE_HIDDEN 即旧 FAIL)。圆角
    # 裁剪/区域位图改 @code 叶子直构 Path/RectF
    # (安卓抽屉玻璃梯度 26.3 vs 原生 2.7 = 面色
    # alpha.72 x 锐梯度, 模糊层整片未落地; 旧 dex
    # 无 hui round clip 串)。
    grep -aq "huiImeWanted" "$TMP/input-activity.dex" || {
        echo "FAIL polish4 activity dex missing huiImeWanted gate"; exit 1; }
    grep -aq "huiNativeImeWanted" "$TMP/input-native.dex" || {
        echo "FAIL polish4 native dex missing huiNativeImeWanted gate"; exit 1; }
    grep -aq "hui round clip" "$TMP/input-activity.dex" || {
        echo "FAIL polish4 activity dex missing round-clip leaf"; exit 1; }
    unzip -p "$TMP/inputprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/input.so" 2>/dev/null || true
    for needle in 复制 剪切 粘贴 全选 邮箱格式不正确; do
        grep -aq "$needle" "$TMP/input.so" || {
            echo "FAIL B2 native so missing $needle"; exit 1; }
    done
    echo "PASS B2 clipboard/adjustResize/selection-menu needles"
fi
# device79 ANR 回归针: 选词类别不同须退出循环; 跳过循环
# (continue) 不推进下标死循环。旧树输入.t 含 2 处即 FAIL。
if grep -qE "^[[:space:]]*跳过循环" stdlib-t-hui/输入.t; then
    echo "FAIL B2 select-word uses continue instead of break (device79 ANR)"; exit 1
fi
echo "PASS B2 select-word break needle (device79 ANR)"

# B3 选项探针: 选项数组含竖线/禁用项/长列表浮层滚动/
# 底部锚点翻转双载体。旧树无 examples/hui-options 且
# 文本数组元素赋值编译拒绝 (expected ptr, got string),
# 旧 FAIL; 新树 PASS。
build_verify optionsprobe examples/hui-options/main.t
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/optionsprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/options.so" 2>/dev/null || true
    for needle in "甲|乙" "红|蓝" 禁用城市 条目20; do
        grep -aq "$needle" "$TMP/options.so" || {
            echo "FAIL B3 native so missing $needle"; exit 1; }
    done
    echo "PASS B3 options array/disabled needles"
fi

# B4 呈现探针: 菜单/弹出层/底部抽屉/对话框多行+自定义
# 内容/提示框/提示条计时双载体。旧树无 examples/
# hui-presentation 且无菜单/弹出层/抽屉/HUI提示类, 构建
# 必 FAIL; 计时日志串 hui toast/snackbar timer 旧包 dex
# 无此串即旧 FAIL, 新包双载体 dex 均有。
build_verify presentationprobe examples/hui-presentation/main.t
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/presentationprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/presentation.so" 2>/dev/null || true
    for needle in 禁用菜单项 弹出层自定义内容 抽屉自定义内容 \
        多行对话框 提示框内容 提示条内容; do
        grep -aq "$needle" "$TMP/presentation.so" || {
            echo "FAIL B4 native so missing $needle"; exit 1; }
    done
    for carrier in activity native; do
        unzip -p "$TMP/presentationprobe-$carrier.apk" classes.dex >"$TMP/presentation-$carrier.dex" 2>/dev/null || true
        for needle in "hui toast timer" "hui snackbar timer"; do
            grep -aq "$needle" "$TMP/presentation-$carrier.dex" || {
                echo "FAIL B4 $carrier dex missing $needle"; exit 1; }
        done
    done
    echo "PASS B4 presentation probe + timer log needles"
fi

# B5 手势探针: 滚动内按钮/长按/连点/拖动/嵌套内层
# 列表双载体。旧树无 examples/hui-gesture 且无
# HUI手势识别器/启用长按, 构建必 FAIL; 长按计时日志
# 串 hui gesture timer 旧包 dex 无此串即旧 FAIL。
build_verify gestureprobe examples/hui-gesture/main.t
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/gestureprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/gesture.so" 2>/dev/null || true
    for needle in 长按触发 连点触发 拖动结束 条目按钮12 内层列表; do
        grep -aq "$needle" "$TMP/gesture.so" || {
            echo "FAIL B5 native so missing $needle"; exit 1; }
    done
    for carrier in activity native; do
        unzip -p "$TMP/gestureprobe-$carrier.apk" classes.dex >"$TMP/gesture-$carrier.dex" 2>/dev/null || true
        grep -aq "hui gesture timer" "$TMP/gesture-$carrier.dex" || {
            echo "FAIL B5 $carrier dex missing hui gesture timer"; exit 1; }
    done
    echo "PASS B5 gesture probe + timer log needles"
fi

# B6 图片图标探针: 内嵌 PNG/BMP 解码显示/圆角/cover-
# contain/矢量图标行双载体。旧树无 examples/hui-image
# 且无画图片图元/解码/图标库, 构建必 FAIL; 安卓窗口 dex
# 须有 drawBitmap/clipPath/drawPath (旧包无), 原生 dex
# 须无 (原生不拉 Java 绘制通道)。
build_verify imageprobe examples/hui-image/main.t
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/imageprobe-activity.apk" classes.dex >"$TMP/image-activity.dex" 2>/dev/null || true
    for needle in drawBitmap clipPath createBitmap drawPath; do
        grep -aq "$needle" "$TMP/image-activity.dex" || {
            echo "FAIL B6 activity dex missing $needle"; exit 1; }
    done
    unzip -p "$TMP/imageprobe-native.apk" classes.dex >"$TMP/image-native.dex" 2>/dev/null || true
    for banned in drawBitmap clipPath createBitmap drawPath; do
        if grep -aq "$banned" "$TMP/image-native.dex"; then
            echo "FAIL B6 native dex contains $banned"; exit 1
        fi
    done
    unzip -p "$TMP/imageprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/image.so" 2>/dev/null || true
    for needle in 解码通过 图标：搜索 填充裁剪 PNG; do
        grep -aq "$needle" "$TMP/image.so" || {
            echo "FAIL B6 native so missing $needle"; exit 1; }
    done
    echo "PASS B6 image/icon probe + bitmap/path needles"
fi
# B6 源码针: 图元/解码/图标/填充模式齐全, 旧步进抽样已删
# (旧树展示.t 含步进横即 FAIL)。
for spec in "方法 画图片|stdlib-t-hui/核心.t" \
    "方法 画图片|stdlib-t-hui/光栅.t" \
    "方法 画图片|stdlib-t-hui/平台桥.t" \
    "方法 画折线|stdlib-t-hui/光栅.t" \
    "方法 画多边形|stdlib-t-hui/平台桥.t" \
    "方法 解码PNG|stdlib-t-hui/图片.t" \
    "方法 解码BMP|stdlib-t-hui/图片.t" \
    "方法 解码PPM|stdlib-t-hui/图片.t" \
    "类 HUI图标库|stdlib-t-hui/图标.t" \
    "图标名|stdlib-t-hui/按钮.t" \
    "返回图标名|stdlib-t-hui/导航.t" \
    "图标名数组|stdlib-t-hui/导航.t" \
    "填充模式|stdlib-t-hui/展示.t" \
    "从字节加载|stdlib-t-hui/展示.t"; do
    needle=${spec%%|*}; file=${spec##*|}
    grep -q "$needle" "$file" || { echo "FAIL B6 missing $needle in $file"; exit 1; }
done
if grep -q "步进横\|步进抽样" stdlib-t-hui/展示.t; then
    echo "FAIL B6 old nearest-step sampling still in 展示.t"; exit 1
fi
echo "PASS B6 source needles (primitives/decode/icons, no step sampling)"
# device90 旧败: BMP BGR 自下而上左上为蓝, 探针期望曾写红
grep -q "BMP像素表\[0\] == -16776961" examples/hui-image/main.t || {
    echo "FAIL B6 BMP probe expectation (BGR bottom-up top-left blue)"; exit 1; }
echo "PASS B6 BMP probe expectation needle (device90)"

# B7 平台细节探针: inset 令牌/深色跟随/多窗口路由/
# 子组件动态扩容双载体。旧树无 examples/hui-platform
# 且无 HUI平台/登记窗口, 构建必 FAIL; 双载体 dex 须有
# hui insets + hui config changed + 分型 inset 名
# (旧包 dex 无即旧 FAIL), 原生 dex 同针 (IME View 路)。
build_verify platformprobe examples/hui-platform/main.t
if command -v strings >/dev/null 2>&1; then
    for carrier in activity native; do
        unzip -p "$TMP/platformprobe-$carrier.apk" classes.dex >"$TMP/platform-$carrier.dex" 2>/dev/null || true
        for needle in "hui insets" "hui config changed" \
            statusBars navigationBars displayCutout \
            onConfigurationChanged; do
            grep -aq "$needle" "$TMP/platform-$carrier.dex" || {
                echo "FAIL B7 $carrier dex missing $needle"; exit 1; }
        done
    done
    unzip -p "$TMP/platformprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/platform.so" 2>/dev/null || true
    for needle in 状态栏 子组件 路由 平台细节探针; do
        grep -aq "$needle" "$TMP/platform.so" || {
            echo "FAIL B7 native so missing $needle"; exit 1; }
    done
    echo "PASS B7 platform probe + inset/config needles"
fi
# B7 源码针: 动态子组件/焦点表、注册表、inset 令牌、
# 配置变化回调齐全; 旧 64 上限形已删 (旧树含即 FAIL)。
for spec in "类 HUI平台|stdlib-t-hui/核心.t" \
    "方法 登记窗口|stdlib-t-hui/核心.t" \
    "方法 取所属窗口|stdlib-t-hui/核心.t" \
    "变量 子组件表 : 组件基类\[\]|stdlib-t-hui/核心.t" \
    "变量 焦点收集表 : 组件基类\[\]|stdlib-t-hui/平台桥.t" \
    "onConfigurationChanged|stdlib-t-hui/平台桥.t" \
    "huiPublishInsets|stdlib-t-hui/平台桥.t" \
    "huiNativePublishInsets|stdlib-t-hui/平台桥.t" \
    "属性读 系统深色|stdlib-t-hui/主题.t" \
    "注册数量 < 1024|stdlib-t-hui/选择.t"; do
    needle=${spec%%|*}; file=${spec##*|}
    grep -q "$needle" "$file" || { echo "FAIL B7 missing $needle in $file"; exit 1; }
done
if grep -q "子组件数量 >= 64\|焦点收集数 < 64\|注册数量 < 64" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/平台桥.t stdlib-t-hui/选择.t; then
    echo "FAIL B7 old 64 caps remain"; exit 1
fi
echo "PASS B7 source needles (dynamic tables, registry, insets, config)"

# B8 无障碍补齐探针: 原生载体虚拟节点通道 (全屏透明
# HUIA11yView provider 吃共享表; device93 旧形挂 1x1
# alpha0 IME View 不进无障碍树、dump 恒 4 节点 FAIL)
# + 动作面 (长按/展开/收起/选定/无障碍焦点) + 焦点
# 排序/模态陷阱。旧树无 examples/hui-accessibility
# 且原生 dex 无 getAccessibilityNodeProvider/
# hui a11y sync/HUIA11yView, 必 FAIL; 双载体 dex
# 同针, 原生仍无 HUIHostView/drawText, 安卓仍无
# HUIImeView/HUIA11yView (裁剪不回归)。
build_verify a11yprobe examples/hui-accessibility/main.t
if command -v strings >/dev/null 2>&1; then
    for carrier in activity native; do
        unzip -p "$TMP/a11yprobe-$carrier.apk" classes.dex >"$TMP/a11y-$carrier.dex" 2>/dev/null || true
        for needle in getAccessibilityNodeProvider "hui a11y sync" \
            ACTION_LONG_CLICK ACTION_EXPAND ACTION_COLLAPSE \
            ACTION_SELECT ACTION_ACCESSIBILITY_FOCUS \
            setAccessibilityFocused TYPE_VIEW_ACCESSIBILITY_FOCUSED; do
            grep -aq "$needle" "$TMP/a11y-$carrier.dex" || {
                echo "FAIL B8 $carrier dex missing $needle"; exit 1; }
        done
    done
    if grep -aq "HUIHostView" "$TMP/a11y-native.dex"; then
        echo "FAIL B8 native dex contains HUIHostView"; exit 1
    fi
    if grep -aq "HUIImeView" "$TMP/a11y-activity.dex"; then
        echo "FAIL B8 activity dex contains HUIImeView"; exit 1
    fi
    # device93: 原生 dex 须含全屏 a11y host 类与安装
    # 日志 (旧包无 HUIA11yView 即旧 FAIL), 安卓不得带。
    for needle in HUIA11yView "native a11y host installed" \
        MATCH_PARENT setWillNotDraw; do
        grep -aq "$needle" "$TMP/a11y-native.dex" || {
            echo "FAIL B8 native dex missing $needle (device93)"; exit 1; }
    done
    if grep -aq "HUIA11yView" "$TMP/a11y-activity.dex"; then
        echo "FAIL B8 activity dex contains HUIA11yView"; exit 1
    fi
    unzip -p "$TMP/a11yprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/a11y.so" 2>/dev/null || true
    for needle in 无障碍 节点 焦点序 第二; do
        grep -aq "$needle" "$TMP/a11y.so" || {
            echo "FAIL B8 native so missing $needle"; exit 1; }
    done
    echo "PASS B8 accessibility probe + native provider needles"
fi
# B8 源码针: 共享表/provider、模态过滤、焦点排序、
# 长按动作齐全; device93 后原生 provider 须挂全屏
# HUIA11yView (MATCH_PARENT), IME View important=NO
# 只接输入法 (旧树无 HUIA11yView 即旧 FAIL)。
for spec in "类 HUI无障碍表|stdlib-t-hui/平台桥.t" \
    "huiRoleClassName|stdlib-t-hui/平台桥.t" \
    "方法 同步无障碍|stdlib-t-hui/平台桥.t" \
    "方法 取可聚焦顺序标签|stdlib-t-hui/平台桥.t" \
    "class HUIA11yView|stdlib-t-hui/平台桥.t" \
    "huiNativeA11yView|stdlib-t-hui/平台桥.t" \
    "属性读 焦点排序|stdlib-t-hui/核心.t" \
    "内部启用长按 则|stdlib-t-hui/核心.t"; do
    needle=${spec%%|*}; file=${spec##*|}
    grep -q "$needle" "$file" || { echo "FAIL B8 missing $needle in $file"; exit 1; }
done
echo "PASS B8 source needles (shared table, modal filter, focus order)"

# 输入法/无障碍桥在安卓窗口包内（DEX 字符串独立检查）
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/settings-activity.apk" classes.dex >"$TMP/classes.dex" 2>/dev/null || true
    if [ -s "$TMP/classes.dex" ]; then
        for needle in HUIHostView onCreateInputConnection \
            getAccessibilityNodeProvider commitText \
            finishComposingText performEditorAction \
            onKeyMultiple restartInput getEditable initialSelStart; do
            grep -aq "$needle" "$TMP/classes.dex" || {
                echo "FAIL ime/a11y bridge missing $needle"; exit 1; }
        done
        echo "PASS ime/a11y bridge present in activity dex"
    fi
    # 原生包绘制/触摸不进 Java 通道: 无 drawText/drawRoundRect
    unzip -p "$TMP/settings-native.apk" classes.dex >"$TMP/native.dex" 2>/dev/null || true
    if [ -s "$TMP/native.dex" ]; then
        for banned in drawText drawRoundRect HUIHostView; do
            if grep -aq "$banned" "$TMP/native.dex"; then
                echo "FAIL native dex contains $banned"; exit 1
            fi
        done
        echo "PASS native dex free of Java draw/host channel"
    fi
    # A1 FRAMELOG (device75/146): td_hui_frame_stats_log
    # 曾被 release 日志剥离掏空 (formatter 赋值删、
    # log_fn 调用留, device146 stream 26 条空 HUI 行、
    # 无 draw_avg 分解)。frame8 豁免这一个自限频
    # (128 行/进程) 诊断, release 判定包直接发射;
    # 其余诊断照旧剥离。旧 FAIL: release 无统计串;
    # 新 PASS: release 有统计串+draw_avg, debug-log 亦有。
    unzip -p "$TMP/settings-native.apk" "lib/arm64-v8a/libp1.so" \
        >"$TMP/native.so" 2>/dev/null || true
    grep -aq "hui frame stats" "$TMP/native.so" || {
        echo "FAIL release native missing frame stats log (frame8 strip hollowed)"
        exit 1; }
    grep -aq "draw_avg_us=" "$TMP/native.so" || {
        echo "FAIL release native missing draw_avg_us (frame8)"
        exit 1; }
    "$BIN" build-t-apk --carrier native --debug-log \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.hui_p1 --label p1 --so-name p1 \
        $STD $HUI examples/hui-settings/main.t \
        -o "$TMP/settings-native-debuglog.apk" \
        >"$TMP/settings-native-debuglog.log" 2>&1 || {
        echo "FAIL settings native debug-log build"
        tail -5 "$TMP/settings-native-debuglog.log"; exit 1; }
    unzip -p "$TMP/settings-native-debuglog.apk" "lib/arm64-v8a/libp1.so" \
        >"$TMP/native-debuglog.so" 2>/dev/null || true
    grep -aq "hui frame stats" "$TMP/native-debuglog.so" || {
        echo "FAIL debug-log native missing frame stats log (A1)"
        exit 1; }
    echo "PASS frame stats log present in release (capped exempt) and debug-log"
fi
# 回归 (device23, 2026-12-21): linker pair-fusion 把
# __aster_init 第 33 个闭包槽 sp+512 的相邻 str 融成
# stp [sp,#-512]（STP imm7 有符号缩放，X 形上限 504），
# 安卓窗口启动 blr 0 崩溃。独立解码（ARM imm7 语义）：
# __aster_init 内 sp 基 pair 存取 imm7 不得为负（其帧槽
# 全 >=0）；旧包 FAIL（33 个 pair、1 个 imm7=-64），
# 新包 PASS。mapping 定位函数范围，不与发射器共用表。
python3 - "$TMP/settings-activity.apk" \
    "$TMP/settings-activity.apk.mapping" <<'PYEOF' || {
import re, struct, sys, zipfile
apk, mapping = sys.argv[1], sys.argv[2]
text_vaddr = None; init = None
for line in open(mapping, encoding='utf-8', errors='replace'):
    m = re.match(r'section \.text vaddr=([0-9a-f]+)', line)
    if m: text_vaddr = int(m.group(1), 16)
    m = re.match(r'function __aster_init final=([0-9a-f]+) size=([0-9a-f]+)', line)
    if m: init = (int(m.group(1), 16), int(m.group(2), 16))
assert text_vaddr is not None and init, 'mapping lacks .text/__aster_init'
z = zipfile.ZipFile(apk)
so = [n for n in z.namelist() if n.endswith('.so')][0]
data = z.read(so)
start = text_vaddr + init[0]; end = start + init[1]
pairs = 0; bad = []
for off in range(start, end, 4):
    w = struct.unpack_from('<I', data, off)[0]
    if (w & 0xffc00000) in (0xa9000000, 0xa9400000, 0xa8000000, 0xa8400000,
                            0x29000000, 0x29400000, 0x28000000, 0x28400000):
        rn = (w >> 5) & 31; imm7 = (w >> 15) & 0x7f
        if imm7 & 0x40: imm7 -= 0x80
        if rn == 31:
            pairs += 1
            if imm7 < 0: bad.append((hex(off), hex(w), imm7))
print('__aster_init sp pair ops', pairs, 'negative-imm7', bad)
sys.exit(1 if bad or pairs == 0 else 0)
PYEOF
    echo "FAIL __aster_init pair-fusion imm7 overflow (device23 regression)"
    exit 1; }
echo "PASS __aster_init pair stores within imm7 range"

# 回归 (device28/29, 2026-12-21): 中文组字上屏查证——
# 旧包点输入框键盘不出（SHOW_IMPLICIT 单发被抑制，
# mBoundToMethod=false）、finishComposingText 清组字丢
# 文本、deleteSurroundingText 忽略 afterLength、同组件
# 再点不重弹。源码断言旧树必 FAIL（无 静态结束组字/
# restartInput/SHOW_FORCED），新树 PASS；真机旧败新过
# 见 hui-p1 REPORT device28-31。
for needle in 静态结束组字 处理结束组字 restartInput SHOW_FORCED; do
    grep -q "$needle" stdlib-t-hui/平台桥.t || {
        echo "FAIL ime bridge missing $needle (device28/29 regression)"
        exit 1; }
done
grep -q "方法 结束组字" stdlib-t-hui/输入.t || {
    echo "FAIL 输入框 missing 结束组字 (device28/29 regression)"; exit 1; }
if grep -A2 "finishComposingText" stdlib-t-hui/平台桥.t | \
        grep -q '静态上屏>("", true)'; then
    echo "FAIL finishComposingText discards composing text"
    exit 1
fi
echo "PASS ime composing bridge (device28/29 regression)"

# 回归 (2026-12-21 真机截图): 输入框光标与文字错行——
# 基本库 画文字 基线 = 上 + 文本高, 字形下移一个下降量;
# 适配器须按行盒顶语义走画文字基线 (基线 = 上 - 上升)。
# 下拉选择点按弹输入法——旧焦点逻辑按语义角色把下拉算
# 需要输入; 须按组件 需要输入法() (下拉假/输入真/组合框
# 按区域)。源码断言旧树必 FAIL, 新树 PASS。
grep -q "画文字基线" stdlib-t-hui/平台桥.t || {
    echo "FAIL android text not baseline-aligned (cursor row regression)"; exit 1; }
grep -q "方法 需要输入法" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL component lacks 需要输入法 (dropdown IME regression)"; exit 1; }
if grep -q "语义角色 == HUI语义.下拉" stdlib-t-hui/平台桥.t; then
    echo "FAIL dropdown still counted as needing IME"; exit 1
fi
grep -q "内部需要输入法 = 假" stdlib-t-hui/输入.t || {
    echo "FAIL combo dropdown button still raises IME"; exit 1; }
echo "PASS cursor alignment + dropdown IME (2026-12-21 regression)"

# 回归 (device52/53, 2026-12-21): 组合框编辑区弹键盘
# 两轮不一致。旧序窗口先按组合框上一区域旧标记设置
# 焦点显隐、组件处理触摸再翻转标记重发，一次点按两次
# restartInput/显隐翻转；延迟 SHOW_FORCED 又以 ime
# inset 可见跳过，旧窗口 inset 残留时误判已显示、随后
# 键盘被系统收掉。须组件先处理按下再补设焦点，延迟
# 强制显示无条件且只认最新显隐代次。源码断言旧树必
# FAIL（无 huiImeGeneration、inset 跳过、窗口先设焦点）。
grep -q "huiImeGeneration" stdlib-t-hui/平台桥.t || {
    echo "FAIL ime show generation guard missing (device52/53 regression)"; exit 1; }
# device81 后 Type.ime 为键盘避让 inset 监听合法用途;
# 旧病形是延迟强制显示以 isVisible(Type.ime) 跳过。
if grep -q "isVisible(android.view.WindowInsets.Type.ime" \
        stdlib-t-hui/平台桥.t; then
    echo "FAIL ime forced show still skipped on stale inset"; exit 1
fi
grep -q "方法 取键盘高px" stdlib-t-hui/平台桥.t || {
    echo "FAIL ime inset height not fed to content (device81)"; exit 1; }
python3 - <<'PYEOF' || {
import pathlib, sys
s = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
body = s[s.index('方法 处理触摸坐标'):]
touch = body.index('触摸捕获.处理触摸(动作, 触摸捕获.变换触摸横(横, 纵)')
focus = body.index('设置焦点(触摸捕获)')
sys.exit(0 if touch < focus else 1)
PYEOF
    echo "FAIL touch dispatch sets focus before component region (device52/53 regression)"
    exit 1; }
echo "PASS combo edit IME timing (device52/53 regression)"

# 回归 (2026-12-21 真机截图三处):
# 1) 载体标题栏遮挡 HUI 顶栏——标题栏高度不在页面布局
#    内。HUI 入口默认无标题栏窗口主题（用户自定主题优先），
#    双载体清单须含 NoActionBar；旧包无此主题 FAIL。
# 2) 触摸点选获焦画矩形焦点环贴不住单选/开关/滑杆形状。
#    焦点环只在键盘获焦显示（focus-visible），触摸抑制。
# 3) 打开对话框按钮以下内容看不到——权重子项旧分配取
#    自然高（滚动容器钳到整页高）再加剩余，底栏推出屏外、
#    滚动视口超高、末尾内容滚不到。权重须紧分配剩余。
for carrier in activity native; do
    unzip -p "$TMP/settings-$carrier.apk" AndroidManifest.xml \
        >"$TMP/manifest-$carrier.xml" 2>/dev/null || true
    # AXML android:theme 是类型化引用，查平台 style id
    # Theme.Material.Light.NoActionBar = 0x01030241 小端字节。
    python3 - "$TMP/manifest-$carrier.xml" <<'PYEOF' || {
import struct, sys
data = open(sys.argv[1], 'rb').read()
sys.exit(0 if struct.pack('<I', 0x01030241) in data else 1)
PYEOF
        echo "FAIL settings $carrier manifest lacks NoActionBar (title bar occlusion regression)"
        exit 1; }
done
echo "PASS HUI no carrier title bar (2026-12-21 regression)"
grep -q "显示焦点环" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL no focus-visible state (touch focus ring regression)"; exit 1; }
grep -q "组件.显示焦点环 == 假" stdlib-t-hui/选择.t || {
    echo "FAIL focus ring still drawn on touch focus"; exit 1; }
grep -q "触摸获焦待定" stdlib-t-hui/平台桥.t || {
    echo "FAIL touch focus modality not tracked"; exit 1; }
echo "PASS touch focus ring suppressed (2026-12-21 regression)"
grep -q "权重剩余 \* 子.权重 / 总权重" stdlib-t-hui/布局.t || {
    echo "FAIL weight not tight-allocated (bottom content regression)"; exit 1; }
if grep -q "子主轴 = 子主轴 + 剩余" stdlib-t-hui/布局.t; then
    echo "FAIL weight still stacks on natural size"; exit 1
fi
echo "PASS weight tight allocation (2026-12-21 regression)"

# 无头几何探针（同上三处）：顶栏56 + 权重滚动区 + 底栏64
# 排布 411x914，滚动区须上=56 高=794、底栏上=850 高=64
# （旧权重分配底栏上=970 屏外）；滚到底内容下沿=850 与
# 底栏上沿齐平（末尾内容可达）；单选框触摸获焦不画环、
# 键盘获焦画环（记录画布矩形数差 1）。
cat >"$TMP/hui-geo-stub.t" <<'TEOF'
包名 探针.几何桩

@全局类
类 HUI安卓宿主
	@静态
	方法 标记时刻(槽 : 整数)
	结束 方法
	@静态
	方法 取耗时微秒(槽 : 整数) : 整数
		返回 0
	结束 方法
结束 类

@全局类
类 几何记录
	@静态
	变量 矩形数 : 整数 = 0
结束 类

@全局类
类 HUI安卓测量
	@静态
	方法 测量宽度(文本内容 : 文本, 字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 文本内容.长度 * 字号 * 0.6
	结束 方法
	@静态
	方法 测量高度(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 字号 * 1.2
	结束 方法
	@静态
	方法 测量上升(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 -字号 * 0.94
	结束 方法
结束 类

类 HUI窗口
	变量 下一登记窗口 : HUI窗口?
	变量 刷新请求数 : 整数 = 0
	方法 完成关闭浮层(浮层 : 组件基类)
	结束 方法
	方法 请求刷新显示()
		刷新请求数 = 刷新请求数 + 1
	结束 方法
	方法 取根布局() : 组件基类
		返回 空
	结束 方法
	方法 浮层索引(组件 : 组件基类) : 整数
		返回 -1
	结束 方法
	方法 设置焦点(组件 : 组件基类)
	结束 方法
	方法 显示工具提示(文本内容 : 文本, 横 : 小数, 纵 : 小数)
	结束 方法
	方法 取当前毫秒() : 整数
		返回 0
	结束 方法
	方法 排呈现计时(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
	结束 方法
结束 类

类 记录画布 : HUI画布
	方法 画矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		几何记录.矩形数 = 几何记录.矩形数 + 1
	结束 方法
	方法 画圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		几何记录.矩形数 = 几何记录.矩形数 + 1
	结束 方法
	方法 画圆(横 : 小数, 纵 : 小数, 半径 : 小数, 画笔 : HUI画笔)
		几何记录.矩形数 = 几何记录.矩形数 + 1
	结束 方法
	方法 画线(起横 : 小数, 起纵 : 小数, 终横 : 小数, 终纵 : 小数, 画笔 : HUI画笔)
		几何记录.矩形数 = 几何记录.矩形数 + 1
	结束 方法
	方法 画弧(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 起始角度 : 小数, 扫描角度 : 小数, 画笔 : HUI画笔)
		几何记录.矩形数 = 几何记录.矩形数 + 1
	结束 方法
结束 类
TEOF
cat >"$TMP/hui-geo.t" <<'TEOF'
包名 探针.几何

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 根 : 纵向布局 = 创建 纵向布局
		变量 顶 : 间隔 = 创建 间隔
		顶.高度 = 56.0
		顶.背景色 = HUI颜色.修改透明度(0XFF336699, 128)
		变量 滚 : 滚动容器 = 创建 滚动容器
		滚.权重 = 1.0
		变量 内容 : 间隔 = 创建 间隔
		内容.高度 = 2000.0
		滚.添加组件(内容)
		变量 底 : 间隔 = 创建 间隔
		底.高度 = 64.0
		根.添加组件(顶)
		根.添加组件(滚)
		根.添加组件(底)
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[顶上]], (顶.上 : 整数))
		打印整数([[滚上]], (滚.上 : 整数))
		打印整数([[滚高]], (滚.实际高度 : 整数))
		打印整数([[底上]], (底.上 : 整数))
		打印整数([[底高]], (底.实际高度 : 整数))
		滚.滚动到底部()
		根.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[内容下]], ((内容.上 + 内容.实际高度) : 整数))
		变量 单选 : 单选框组件 = 创建 单选框组件
		单选.文本 = [[浅色]]
		单选.测量(411.0, 100.0)
		单选.排布(0.0, 0.0, 120.0, 40.0)
		单选.获得焦点()
		单选.设置焦点环可见(假)
		变量 画布 : 记录画布 = 创建 记录画布
		几何记录.矩形数 = 0
		单选.绘制(画布)
		打印整数([[触摸环矩形数]], 几何记录.矩形数)
		单选.设置焦点环可见(真)
		几何记录.矩形数 = 0
		单选.绘制(画布)
		打印整数([[键盘环矩形数]], 几何记录.矩形数)
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-geo-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/选择.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-geo.t" \
    -o "$TMP/hui-geo" >"$TMP/hui-geo.build.log" 2>&1 || {
    echo "FAIL geometry probe build"; tail -5 "$TMP/hui-geo.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-geo" >"$TMP/hui-geo.out" 2>&1 || {
    echo "FAIL geometry probe run"; cat "$TMP/hui-geo.out"; exit 1; }
for want in "顶上=0" "滚上=56" "滚高=794" "底上=850" "底高=64" "内容下=850"; do
    grep -q "^$want\$" "$TMP/hui-geo.out" || {
        echo "FAIL geometry probe missing: $want"; cat "$TMP/hui-geo.out"; exit 1; }
done
python3 - "$TMP/hui-geo.out" <<'PYEOF' || {
import re, sys
vals = dict(re.findall(r'^(\S+)=(-?\d+)$', open(sys.argv[1]).read(), re.M))
sys.exit(0 if int(vals['键盘环矩形数']) == int(vals['触摸环矩形数']) + 1 else 1)
PYEOF
    echo "FAIL focus ring count touch vs keyboard"; cat "$TMP/hui-geo.out"; exit 1; }
echo "PASS geometry probe top/scroll/bottom + focus ring (2026-12-21 regression)"

# 回归 (2026-12-21 用户亲手测原生载体): 软键盘弹不出
# (showSoftInput flags 传 0, 既非 IMPLICIT 也非 FORCED) +
# 滚动严重卡顿 (每 MOVE 同步整帧重绘、present 逐字节、
# 字形逐像素除法裁剪、惯性一帧走完)。源码断言旧树必
# FAIL, 新树 PASS; 真机判定见 hui-p1 REPORT。
grep -q "flags = 2" src/runtime/td_runtime_r5.ast || {
    echo "FAIL native ime not FORCED (2026-12-21 regression)"; exit 1; }
for needle in td_hui_flush_move AChoreographer_postFrameCallback64 \
    AKeyEvent_getUnicodeChar td_hui_native_request_frame; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL native frame/input missing $needle"; exit 1; }
done
grep -q "方法 原生帧" stdlib-t-hui/平台桥.t || {
    echo "FAIL HUI窗口 missing 原生帧 vsync hook"; exit 1; }
grep -q "原生请求帧" stdlib-t-hui/平台桥.t || {
    echo "FAIL HUI窗口 refresh not vsync-coalesced"; exit 1; }
if grep -q "循环(内部惯性速度 != 0.0)" stdlib-t-hui/滚动.t; then
    echo "FAIL native inertia still synchronous to rest"; exit 1
fi
grep -q "预裁剪" stdlib-t-hui/光栅.t || {
    echo "FAIL glyph blend not pre-clipped"; exit 1; }
echo "PASS native ime forced + frame coalescing regression needles"

# 回归 (device56, 2026-12-21): FORCED 后原生键盘仍不弹。
# ANativeActivity_showSoftInput 转 NativeActivity.showIme ->
# IMM.showSoftInput(mNativeContentView, mode); 该 View 是普通
# View、从未 setFocusable, 永不获焦/永不成为 IMM served
# view, IMM 直接 return false (AOSP InputMethodManager
# hasServedByInputMethodLocked), 与 flags 无关。修复须经
# JNI 把真 View (content child/decor) 设可聚焦+requestFocus
# +restartInput 再 showSoftInput(FORCED)。独立检查: 原生
# .so 须含这些 JNI 方法名串 (旧包 device56 .so 全无, 必
# FAIL), 安卓窗口 .so 须被裁掉 (不含 getDecorView)。
for needle in getDecorView setFocusableInTouchMode restartInput \
    hideSoftInputFromWindow td_hui_ime_show_on_view; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL native ime served-view fix missing $needle"; exit 1; }
done
# device58 后 (2026-12-22 用户亲测): 键盘能弹但英文/中文
# 候选不上屏。NativeContentView 非文本编辑器, IMM 给
# dummy InputConnection, 百度 commitText 全落 dummy。
# 修复: 原生最小 IME 专用 View (HUIImeView, 1x1 透明,
# 只接 InputConnection, 绘制/触摸仍原生)。独立检查:
# 原生 DEX 须含 HUIImeView/onCreateInputConnection/
# commitText (旧包 device58 全无必 FAIL), 安卓窗口 DEX
# 须裁掉 HUIImeView; 原生 DEX 仍无 drawText (上已查)。
# device59 后 (2026-12-22 用户亲测): 原生连键盘都不弹。
# 显示输入法旧实现 .t 懒安装序与 @code 显隐段混在同一
# 方法, 混合段未降级成 DEX 叶子、静默占位, 原生 DEX/.so
# 无 showSoftInput/restartInput/postDelayed。修复拆纯
# @code 执行显示输入法 + 设置根布局预安装 + 无条件强制
# 显示。独立检查: 原生 DEX 须含三串 (旧包 device59 全无
# 必 FAIL), 不靠源码针。
python3 - "$TMP/settings-native.apk" "$TMP/settings-activity.apk" <<'PYEOF' || {
import sys, zipfile
def dex(apk):
    z = zipfile.ZipFile(apk)
    return b''.join(z.read(n) for n in z.namelist() if n.endswith('.dex'))
native, activity = dex(sys.argv[1]), dex(sys.argv[2])
need = [b'HUIImeView', b'onCreateInputConnection', b'commitText',
        b'setComposingText', b'finishComposingText',
        b'showSoftInput', b'restartInput', b'postDelayed']
missing = [n for n in need if n not in native]
print('native ime view dex strings missing:', missing)
sys.exit(1 if missing or b'HUIImeView' in activity else 0)
PYEOF
    echo "FAIL native ime view dex strings (device58 commit regression)"
    exit 1; }
echo "PASS native ime-only view in native dex, pruned in activity (device58 regression)"
# device58 后 present 深压: 帧缓冲 RGBA 字节序 present
# memcpy + 滚动平移运行时 memmove。源码针旧树必 FAIL。
for needle in td_hui_native_blit "memcpy(bits, pixels" \
    getInputMethodWindowVisibleHeight td_hui_cb_window_focus; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL present/ime-focus missing $needle"; exit 1; }
done
grep -q "方法 交换红蓝" stdlib-t-hui/光栅.t || {
    echo "FAIL framebuffer not RGBA byte order"; exit 1; }
grep -q "原生像素平移" stdlib-t-hui/光栅.t || {
    echo "FAIL scroll blit not runtime memmove"; exit 1; }
echo "PASS present memcpy + blit memmove + ime focus needles"
# 回归 (device60 后, 2026-12-22 滚动重影+对话框卡顿):
# alpha 跨度/字形混合逐像素 SDIV、浮层整帧重绘。修复:
# 运行时 alpha/字形批量混合 + 浮层底帧快照 + 脏归属
# 拆分。源码针旧树必 FAIL。
for needle in td_hui_native_alpha_span td_hui_native_glyph \
    td_hui_native_copy; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL alpha/glyph/copy primitive missing $needle"; exit 1; }
done
for needle in "原生alpha跨度" "原生字形混合" "保存底图" "恢复底图"; do
    grep -q "$needle" stdlib-t-hui/光栅.t || {
        echo "FAIL raster fast path missing $needle"; exit 1; }
done
grep -q "浮层代次" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL overlay dirty routing missing"; exit 1; }
grep -q "底图代次对齐" stdlib-t-hui/平台桥.t || {
    echo "FAIL overlay snapshot frame routing missing"; exit 1; }
echo "PASS alpha/glyph batch + overlay snapshot needles"
# 回归 (2026-12-22 重影审计深修 + device62 亲测回退):
# 帧率投票+RGBX 不透明、原生不透明填充、物理 dt 真实
# 执行时刻差保留; 局部脏区重绘致严重残影, 已整路回退
# (登记/对账/根小脏区帧全删, 保留帧恢复代次全等)。
# 源码针: 50b6016 旧树含脏区登记/对账必 FAIL, 新树
# PASS; 行为探针在下 (标脏后保留帧必须不可用)。
for needle in ANativeWindow_setFrameRate td_hui_native_fill_rect \
    td_now_monotonic g_td_hui_frame_exec_ns; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL ghost deep-fix missing $needle"; exit 1; }
done
grep -q "f(window, 0, 0, 2)" src/runtime/td_runtime_r5.ast || {
    echo "FAIL surface geometry not RGBX_8888"; exit 1; }
for needle in "原生填充矩形" "记录呈现帧" "保留帧复合"; do
    grep -q "$needle" stdlib-t-hui/光栅.t || {
        echo "FAIL raster deep-fix missing $needle"; exit 1; }
done
grep -q "保留帧已禁用 : 逻辑型 = 假" stdlib-t-hui/光栅.t || {
    echo "FAIL retained frame not re-enabled (compositing fix)"; exit 1; }
for needle in "滚动容器登记" "滚动视口宽" "绘制已排布根" "排布根主体"; do
    grep -rq "$needle" stdlib-t-hui/ || {
        echo "FAIL scroll-frame compositing missing $needle"; exit 1; }
done
if grep -q "保留帧填充色 == 颜色 则" stdlib-t-hui/光栅.t; then
    echo "FAIL fill skip still present (alpha accumulation ghost)"; exit 1
fi
if grep -R -q "方法 对账脏矩形\|方法 登记脏矩形\|脏矩形数\|脏矩形表\|脏区可局部" stdlib-t-hui/; then
    echo "FAIL dirty-rect partial repaint still present (device62 ghost rollback)"
    grep -R -n "方法 对账脏矩形\|方法 登记脏矩形\|脏矩形数\|脏矩形表\|脏区可局部" stdlib-t-hui/
    exit 1
fi
grep -q "td_hui_native_fill_rect" src/ir/t_lowering.cpp || {
    echo "FAIL fill rect primitive not lowered"; exit 1; }
echo "PASS ghost deep-fix needles (frame vote/RGBX/fill/dt, dirty-rect rolled back)"
# 回归 (device64 亲测): 保留帧全禁用+每帧全量重绘残影
# 仍在, 视频帧像素干净、滚动生产约 20-36fps, 定性呈现
# 节拍不匀: 120 投票 8.3ms 回调网格 + 25-35ms 帧成本,
# 显示时长 25/33ms 交替。修复: 投票改 60 + pacing 网格
# (帧成本超 16.7ms 时 33.3ms 均匀节拍, 早到回调重投)
# + 帧耗时统计日志。旧树含 120 投票、无 pacing 针必 FAIL。
for needle in g_td_hui_next_slot_ns td_hui_post_frame_cb \
    "hui frame stats" g_td_hui_stat_paced_skips; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL frame pacing missing $needle (device64 ghost)"; exit 1; }
done
# device67 亲测视频逐帧: 滚动内容每 8.3ms 录制帧都在
# 平移 (滚动帧合成后 draw 已进 120Hz 单槽), 60 投票与
# 120Hz 面板打架致显示时长交替、叠影仍在。修复: 投票
# 回 120 + 自适应节拍 (实测 vsync 周期 min 跟踪, 节拍
# = 覆盖上帧成本的整刷新数 1..4, 贵帧仍均匀多刷新)
# + 滚动帧区域提交 (只拷视口行)。旧树 60 投票/固定
# 16.7-33.3 网格/无区域提交必 FAIL。
grep -q "vote(window, f32(120.0), 0)" src/runtime/td_runtime_r5.ast || {
    echo "FAIL frame rate vote not 120 (device67 ghost)"; exit 1; }
if grep -q "vote(window, f32(60.0), 0)" src/runtime/td_runtime_r5.ast; then
    echo "FAIL frame rate vote still 60 (device67 ghost)"; exit 1
fi
for needle in g_td_hui_vsync_ns g_td_hui_period_ns \
    td_hui_native_present_region "vsync_us="; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL adaptive pacing missing $needle (device67 ghost)"; exit 1; }
done
grep -q "td_hui_native_present_region" src/ir/t_lowering.cpp || {
    echo "FAIL region present primitive not lowered (device67 ghost)"; exit 1; }
grep -q "原生表面提交区域" stdlib-t-hui/平台桥.t || {
    echo "FAIL scroll frame region present missing (device67 ghost)"; exit 1; }
echo "PASS adaptive pacing 120 vote + vsync grid + region present (device67 ghost)"

# frame6 (2026-12-28 device144): 原生 scroll 中位 32/p95
# 72, 安卓同场景 17/25。定因: 节拍 ceil 刷新数把
# 17-25ms 绘制量化成均匀 33.3ms (60Hz 虚拟屏), 迟到
# 回调按 frame_time 门控再加一刷新, present lock 等待
# 计入绘制成本喂门控。修复: floor 刷新数 + 门控看执行
# 时刻 + 节拍成本扣 present + 三缓冲减 lock 等待。
# 旧树含 ceil 公式/无 last_present/setBufferCount 必 FAIL。
if grep -q "g_td_hui_vsync_ns - 1" src/runtime/td_runtime_r5.ast; then
    echo "FAIL pacing still ceil refreshes (frame6 device144)"; exit 1
fi
for needle in g_td_hui_last_present_ns pace_ns \
    ANativeWindow_setBufferCount \
    "now_ns < g_td_hui_next_slot_ns"; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL frame6 pacing missing $needle (device144)"; exit 1; }
done
echo "PASS frame6 pacing floor + late-cb + present-excluded + triple buffer (device144)"

# frame7 (2026-12-28 device145): 原生 scroll 28/65
# 未达。主机消融分解 (qemu 同判定页场景): 缘带重绘
# 约 45% (89/199ms, 批量像素 223k/帧), 露出带 19%,
# 平移 30% (主机 .t 回退, 真机 memmove 约 1-2ms),
# 条带约 0, 布局约 0, 玻璃/透镜 route2 下 0。修复:
# 缘带 20->8dp 且仅子树溢出压带才重绘 (绘制溢出dp
# 声明, 默认保守 8, 布局/间隔/文本审计为 0; 安卓
# 平移恒假不进此路)。另 vsync 学习窗 4..20ms+未知
# 初值 (旧 8.33 默认+min 跟踪永学不到 60Hz 虚拟屏),
# frame stats 改 HUI 标签 (旧 TieDirect 标签被判定
# HUI 流捕获滤掉, device145 统计行空)。旧树无针必
# FAIL; 行为靠下 blit 探针像素差+缘带计数。
for needle in 绘制溢出dp 子树溢出压带 缘带跳过数; do
    grep -rq "$needle" stdlib-t-hui/ || {
        echo "FAIL frame7 edge-band conditional missing $needle (device145)"; exit 1; }
done
grep -q "cb_delta < 20000000" src/runtime/td_runtime_r5.ast || {
    echo "FAIL frame7 vsync learn window missing (device145)"; exit 1; }
grep -q 'log_fn(4, "HUI"' src/runtime/td_runtime_r5.ast || {
    echo "FAIL frame7 frame stats HUI tag missing (device145)"; exit 1; }
echo "PASS frame7 edge-band conditional + vsync learn + stats tag (device145)"

# frame8 (2026-12-28 device146): 原生 scroll 17/34
# p95 差 0.6ms, 安卓 vlist 17/38。定因: 拖动窗含
# fast_drag 按压 0.15s 空闲, 首 gap (安卓 105/101、
# 原生 33/32) 是输入空闲非帧成本 (判定脚本修标记,
# 不在本套件); 产品侧露出带恒扩 8dp, 进入按钮上溢
# 仅 3dp。修复: 非对称溢出声明 (按钮上3/下7) +
# 露出带只向平移区扩压界最大值 (无压界扩 0);
# frame stats 豁免 release 剥离+128 行自限频+
# long_frames。旧树无针必 FAIL; 像素等价靠 blit
# 探针差异阈值+扩带总量断言。
for needle in 绘制溢出上dp 绘制溢出下dp 子树最大溢出上压界 \
    子树最大溢出下压界 露出带扩带总dp; do
    grep -rq "$needle" stdlib-t-hui/ || {
        echo "FAIL frame8 exposed-band conditional missing $needle (device146)"; exit 1; }
done
grep -q "p7LogStripExempt" src/aster.cpp || {
    echo "FAIL frame8 stats strip exemption missing (device146)"; exit 1; }
for needle in g_td_hui_stat_lines g_td_hui_stat_long_frames \
    "long_frames="; do
    grep -q "$needle" src/runtime/td_runtime_r5.ast || {
        echo "FAIL frame8 stats cap/long missing $needle (device146)"; exit 1; }
done
echo "PASS frame8 exposed-band asymmetric + stats exempt/cap (device146)"

# frame9 (2026-12-28 device148): 原生 scroll 中位 24
# p95 32, draw_avg 17.9ms 无分解, route 日志 32 行
# 上限 kb 段耗尽 scroll 段路由无从判。修复: 图元
# 裁剪外早退 (带/条带重绘整树绘制, 带外阴影层/
# 渐变/圆角逐层逐行被裁剪丢弃) + 阴影条与裁剪
# 求交跳过 + 玻璃缓存贴回行拷贝原语 (全量帧胶囊/
# 顶栏整面 .t 逐像素贴回改 memmove/行) + 原生帧
# 分解日志 (layout/draw/present/a11y 均值+route2
# 命中+未命中原因计数, 60 帧一行限 128)。旧树
# 无针必 FAIL; 像素等价靠 blit 探针差异阈值+
# 裁剪外跳过计数>0 (跳过真发生且差异不增)。
for needle in 裁剪外矩形 裁剪外跳过数 原生行拷贝; do
    grep -q "$needle" stdlib-t-hui/光栅.t || {
        echo "FAIL frame9 clip-skip/row-copy missing $needle (device148)"; exit 1; }
done
grep -q "td_hui_native_row_copy" src/runtime/td_runtime_r5.ast || {
    echo "FAIL frame9 row copy runtime missing (device148)"; exit 1; }
grep -q "td_hui_native_row_copy" src/ir/t_lowering.cpp || {
    echo "FAIL frame9 row copy primitive not lowered (device148)"; exit 1; }
grep -q "hui frame decomp" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame9 frame decomp log missing (device148)"; exit 1; }
# device149 首判 decomp 零行: @code 计数器未声明被
# 静默丢弃, 声明+使用须两处都在。
[ "$(grep -c huiFrameDecompDiagCount stdlib-t-hui/平台桥.t)" -ge 3 ] || {
    echo "FAIL frame9 decomp counter undeclared (device149)"; exit 1; }
echo "PASS frame9 clip-skip + row-copy pasteback + frame decomp (device148)"

# frame10 (2026-12-29 device149): 原生 scroll 中位
# 25 未过, decomp 证多数全量帧在滚动代次未变帧上
# (route2 26-49/60, miss_* 近 0, 全量帧约 50ms)。
# 每个增全绘代次入口按种类计数 (布局/绘制/动画/
# 主题/环境/设根/内容高) + 不增代次只请求刷新来源
# (滚动条/计时/闪烁/动画循环), decomp 每 60 帧报
# 窗口增量+全量帧滚动变/未变分类+动画运行数。
# 旧树无针必 FAIL。
for needle in 全绘来源动画数 滚动条刷新数 记录全绘来源; do
    grep -q "$needle" stdlib-t-hui/核心.t || {
        echo "FAIL frame10 fullgen source counter missing $needle (device149)"; exit 1; }
done
for needle in src_anim= ref_scrollbar= full_noscroll= anim_run_sum= ref_deferred=; do
    grep -q "$needle" stdlib-t-hui/平台桥.t || {
        echo "FAIL frame10 decomp source field missing $needle (device149)"; exit 1; }
done
grep -q "延后刷新数" stdlib-t-hui/滚动.t || {
    echo "FAIL frame10 scrollbar refresh deferral missing (device150diag)"; exit 1; }
grep -q "最近滚动毫秒" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame10 timer refresh deferral missing (device150diag)"; exit 1; }
echo "PASS frame10 fullgen source counters + refresh deferral (device149/150diag)"

# frame11 (2026-12-29 device150): 原生 scroll 中位
# 24 未过, decomp scroll 窗 route2 47-53/60,
# full_noscroll 仍 7-13/60 (滚动条/计时刷新帧
# 滚动未变回全量约 50-75ms), gaps 均匀约 24
# 无尖峰 route2 本身亦贵。修复: (1) 刷新-only
# 帧 route5 只重绘滚动条带/拇指矩形+滚动条,
# 代次全未变+无浮层/提示/输入焦点守卫, 停滚
# 淡出逐帧照常完成不靠延后掩盖; (2) 滚动容器
# 平移含条带, 只重绘旧/新拇指并集矩形, 不再
# 8dp 条带全高子组件重绘; (3) decomp 分
# route2/全量/route5 draw+present 均值拆行
# (旧行超 240 字符截断丢 draw_avg)。旧树无针
# 必 FAIL; 像素等价靠 blit 探针+真机旧项。
for needle in 绘制滚动条带 计算拇指 当前拇指透; do
    grep -q "$needle" stdlib-t-hui/滚动.t || {
        echo "FAIL frame11 strip/thumb missing $needle (device150)"; exit 1; }
done
grep -q "绘制滚动条带" stdlib-t-hui/核心.t || {
    echo "FAIL frame11 strip virtual missing (device150)"; exit 1; }
for needle in "帧路由 = 5" route_cost r2_draw_avg_us= full_draw_avg_us= r5_draw_avg_us=; do
    grep -q "$needle" stdlib-t-hui/平台桥.t || {
        echo "FAIL frame11 route5/decomp missing $needle (device150)"; exit 1; }
done
echo "PASS frame11 route5 strip frame + thumb-rect translate + route cost decomp (device150)"

# frame12 (2026-12-29 device151): 原生 scroll 中位
# 24 未过, route2 draw 16.8-20.8ms 而偏移真移动
# 惯性窗 r2 1.7ms。定因: 判定拖动 800px 远超最
# 大偏移约 267px, 钳制区触摸移动仍标滚动脏,
# route2 进容器纵移=0 不可平移回退全视口重绘。
# 修复: 三滚动类排布登记偏移, 偏移+矩形未变帧
# 改走 route5 条带帧 (闪烁相位守卫); route2 子
# 成本分段计数 r2_sub 行。旧树无针必 FAIL; 像素
# 等价靠 blit 探针钳制条带差异。
for needle in 滚动偏移登记 子成本平移帧数 子成本非平移帧数 子成本露出带微秒; do
    grep -q "$needle" stdlib-t-hui/核心.t || {
        echo "FAIL frame12 counter undeclared $needle (device151)"; exit 1; }
    grep -q "$needle" stdlib-t-hui/滚动.t || {
        echo "FAIL frame12 counter unused $needle (device151)"; exit 1; }
done
for needle in 上帧滚动登记表 帧守卫表 r2_sub clamp_strip=; do
    grep -q "$needle" stdlib-t-hui/平台桥.t || {
        echo "FAIL frame12 clamp strip missing $needle (device151)"; exit 1; }
done
echo "PASS frame12 clamp strip frame + r2 sub-cost decomp (device151)"

# 冲 60fps (2026-12-22 device65 亲测差不多后): 全量重绘
# 帧成本大头是逐行 .t 调用——圆角矩形逐行跨度、alpha
# 状态层逐行跨度、弧固定 72 步盖圆。修复: 圆角内区/
# 描边侧带整块批量矩形、原生alpha矩形原语整块混合、
# 弧步数按弧长钳 8..72。旧树无批量针必 FAIL; 像素
# 等价靠批量回退逐行跨度同公式 + 真机帧图判定。
for needle in "方法 批量矩形" "原生alpha矩形" "内区行"; do
    grep -q "$needle" stdlib-t-hui/光栅.t || {
        echo "FAIL batch rect missing $needle (60fps)"; exit 1; }
done
grep -q "td_hui_native_alpha_rect" src/runtime/td_runtime_r5.ast || {
    echo "FAIL alpha rect runtime missing (60fps)"; exit 1; }
grep -q "td_hui_native_alpha_rect" src/ir/t_lowering.cpp || {
    echo "FAIL alpha rect primitive not lowered (60fps)"; exit 1; }
if grep -q "变量 步数 : 整数 = 72" stdlib-t-hui/光栅.t; then
    echo "FAIL arc still fixed 72 steps (60fps)"; exit 1
fi
echo "PASS batch rect + alpha rect + arc steps (60fps)"


# 回归 (device56 后续, 2026-12-21 原生滚动深修): 整帧全屏
# 填充+整树重测约四遍+离屏组件全绘制+96 槽字形缓存抖动
# 重光栅。修复: 保留帧平移只重绘露出带、测量双槽缓存、
# 文本宽缓存、1024 槽字形哈希缓存、cmap 二分、视口剔除。
# 源码针旧树必 FAIL; 平移帧与全量重绘像素差探针 (qemu)
# 阈值 2000/2592000 (AA 边缘), 旧树无平移路径针先 FAIL。
for needle in "方法 滚动平移" "保留帧有效" "测量缓存查询" \
    "绘制视口有效" "宽缓存表"; do
    grep -rq "$needle" stdlib-t-hui/ || {
        echo "FAIL scroll perf missing $needle"; exit 1; }
done
# 阶段 D: 字形缓存 1024 直映射扩 2048 二路组相联 LRU,
# 旧树只有 [1024] 本针必 FAIL。
grep -q "HUI字形位图\[2048\]" stdlib-t-hui/字形.t || {
    echo "FAIL glyph cache not 2048-slot 2-way (stage D)"; exit 1; }
if grep -q "HUI字形位图\[96\]" stdlib-t-hui/字形.t; then
    echo "FAIL glyph cache still 96-slot thrash"; exit 1
fi
cat >"$TMP/hui-blit-stub.t" <<'TEOF'
包名 探针.平移桩

@全局类
类 HUI安卓测量
	@静态
	方法 测量宽度(文本内容 : 文本, 字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 HUI字形.测量宽度(文本内容, 字号, 粗体)
	结束 方法
	@静态
	方法 测量高度(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 字号 * 1.2
	结束 方法
	@静态
	方法 测量上升(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 -字号 * 0.94
	结束 方法
结束 类

类 HUI窗口
	@静态
	变量 光标闪烁可见 : 逻辑型 = 真
	变量 浮层 : 组件基类?
	变量 下一登记窗口 : HUI窗口?
	变量 刷新请求数 : 整数 = 0
	方法 完成关闭浮层(浮层 : 组件基类)
	结束 方法
	方法 请求刷新显示()
		刷新请求数 = 刷新请求数 + 1
	结束 方法
	方法 取根布局() : 组件基类
		返回 空
	结束 方法
	方法 浮层索引(组件 : 组件基类) : 整数
		如果 浮层 != 空 且 浮层 == 组件 则
			返回 0
		结束 如果
		返回 -1
	结束 方法
	方法 显示浮层(组件 : 组件基类)
		浮层 = 组件
	结束 方法
	方法 关闭浮层()
		浮层 = 空
	结束 方法
	方法 取浮层() : 组件基类
		返回 浮层
	结束 方法
	方法 设置焦点(组件 : 组件基类)
	结束 方法
	方法 显示工具提示(文本内容 : 文本, 横 : 小数, 纵 : 小数)
	结束 方法
	方法 取当前毫秒() : 整数
		返回 0
	结束 方法
	方法 排呈现计时(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
	结束 方法
结束 类

// B2 输入.t 平台引用桩（Linux 语义探针无平台桥）：
// 剪贴板内存实现，长按/时间空转。
@全局类
类 HUI安卓宿主
	@静态
	变量 剪贴板内容 : 文本 = [[]]
	@静态
	方法 写剪贴板(文本内容 : 文本)
		剪贴板内容 = 文本内容
	结束 方法
	@静态
	方法 读剪贴板() : 文本
		返回 剪贴板内容
	结束 方法
	@静态
	方法 延迟长按(代次 : 整数)
	结束 方法
	@静态
	方法 标记时刻(槽 : 整数)
	结束 方法
	@静态
	方法 取耗时微秒(槽 : 整数) : 整数
		返回 0
	结束 方法
结束 类

@全局类
类 HUI原生输入法宿主
	@静态
	方法 写剪贴板(文本内容 : 文本)
		HUI安卓宿主.写剪贴板(文本内容)
	结束 方法
	@静态
	方法 读剪贴板() : 文本
		返回 HUI安卓宿主.读剪贴板()
	结束 方法
	@静态
	方法 延迟长按(代次 : 整数)
	结束 方法
结束 类

TEOF
cat >"$TMP/hui-blit.t" <<'TEOF'
包名 探针.平移

类 启动类
	@静态
	变量 根 : 纵向布局?
	@静态
	变量 滚 : 滚动容器?

	@静态
	方法 画一帧(画布 : HUI光栅画布)
		画布.填充(主题.背景色)
		根.测量(411.428, 914.285)
		根.排布(0.0, 0.0, 411.428, 914.285)
		根.绘制(画布)
	结束 方法

	@静态
	方法 启动方法() : 整数
		根 = 创建 纵向布局
		变量 顶 : 间隔 = 创建 间隔
		顶.高度 = 56.0
		滚 = 创建 滚动容器
		滚.权重 = 1.0
		变量 内容 : 纵向布局 = 创建 纵向布局
		内容.间距 = 14.0
		内容.内边距 = 20.0
		变量 i : 整数 = 0
		循环(i < 24)
			变量 钮 : 按钮组件 = 创建 按钮组件
			钮.文本 = [[设置条目]] + i.到文本()
			钮.宽度 = -1.0
			内容.添加组件(钮)
			i = i + 1
		结束 循环
		滚.添加组件(内容)
		变量 底 : 间隔 = 创建 间隔
		底.高度 = 64.0
		根.添加组件(顶)
		根.添加组件(滚)
		根.添加组件(底)
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(1080, 2400, 2.625, 0, 0)
		变量 最大差异 : 整数 = 0
		变量 轮 : 整数 = 0
		循环(轮 < 3)
			变量 起偏移 : 小数 = 100.0 + 轮 * 137.0
			变量 止偏移 : 小数 = 起偏移 + 63.0
			如果 轮 == 1 则
				止偏移 = 起偏移 - 47.0
			结束 如果
			滚.滚动偏移 = 起偏移
			根.标记绘制脏()
			画一帧(画布)
			画布.记录呈现帧(假)
			滚.滚动偏移 = 止偏移
			根.测量(411.428, 914.285)
			组件基类.滚动容器数 = 0
			根.排布(0.0, 0.0, 411.428, 914.285)
			画布.保存状态()
			画布.裁剪矩形(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高)
			组件基类.滚动容器登记.绘制(画布)
			画布.恢复状态()
			画布.记录呈现帧(假)
			变量 数据 : 整数[] = 画布.取像素()
			变量 副本 : 整数[1080 * 2400]
			i = 0
			循环(i < 1080 * 2400)
				副本[i] = 数据[i]
				i = i + 1
			结束 循环
			根.标记绘制脏()
			画一帧(画布)
			变量 差异 : 整数 = 0
			i = 0
			// 色差幅度计数: 分数滚动偏移下保留帧整数
			// 平移与全量重绘的 AA 边像素必差 (按钮渐变
			// +阴影后边长增加, 原始差异 6863), 残影/
			// 叠加是大幅色差。通道差>24 才计, 阈值不变。
			循环(i < 1080 * 2400)
				如果 数据[i] != 副本[i] 则
					变量 差一 : 整数 = (数据[i] & 255) - (副本[i] & 255)
					如果 差一 < 0 则
						差一 = 0 - 差一
					结束 如果
					变量 差二 : 整数 = ((数据[i] / 256) & 255) - ((副本[i] / 256) & 255)
					如果 差二 < 0 则
						差二 = 0 - 差二
					结束 如果
					变量 差三 : 整数 = ((数据[i] / 65536) & 255) - ((副本[i] / 65536) & 255)
					如果 差三 < 0 则
						差三 = 0 - 差三
					结束 如果
					如果 差一 > 24 或 差二 > 24 或 差三 > 24 则
						差异 = 差异 + 1
					结束 如果
				结束 如果
				i = i + 1
			结束 循环
			控制台.输出行([[平移差异]] + 轮.到文本() + [[=]] + 差异.到文本())
			如果 差异 > 最大差异 则
				最大差异 = 差异
			结束 如果
			轮 = 轮 + 1
		结束 循环
		控制台.输出行([[平移差异最大值=]] + 最大差异.到文本())
		如果 最大差异 > 2000 则
			返回 1
		结束 如果
		// 合成修复: 保留帧恢复, 滚动帧只绘滚动容器子树
		// (裁剪视口平移+露出带), 视口外 alpha 顶栏多帧
		// 不叠加; 滚动帧与全量重绘像素等价 (AA 阈值)。
		// 旧树保留帧禁用/填充跳过整树重绘必 FAIL。
		滚.滚动偏移 = 200.0
		根.标记绘制脏()
		画一帧(画布)
		画布.记录呈现帧(假)
		如果 画布.保留帧可用() == 假 则
			控制台.输出行([[保留帧未恢复=呈现后不可用]])
			返回 1
		结束 如果
		如果 画布.保存底图() == 假 或 画布.恢复底图() == 假 则
			控制台.输出行([[保留帧未恢复=底图不可用]])
			返回 1
		结束 如果
		变量 数据顶 : 整数[] = 画布.取像素()
		变量 顶像素 : 整数 = 数据顶[20 * 1080 + 100]
		变量 滚动差异 : 整数 = 0
		变量 帧 : 整数 = 0
		循环(帧 < 5)
			滚.滚动偏移 = 200.0 + (帧 + 1) * 37.0
			根.测量(411.428, 914.285)
			组件基类.滚动容器数 = 0
			根.排布(0.0, 0.0, 411.428, 914.285)
			画布.保存状态()
			画布.裁剪矩形(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高)
			组件基类.滚动容器登记.绘制(画布)
			画布.恢复状态()
			画布.记录呈现帧(假)
			帧 = 帧 + 1
		结束 循环
		如果 数据顶[20 * 1080 + 100] != 顶像素 则
			控制台.输出行([[顶栏alpha叠加=]] + 顶像素.到文本() + [[/]] + 数据顶[20 * 1080 + 100].到文本())
			返回 1
		结束 如果
		变量 副本滚 : 整数[1080 * 2400]
		i = 0
		循环(i < 1080 * 2400)
			副本滚[i] = 数据顶[i]
			i = i + 1
		结束 循环
		根.标记绘制脏()
		画一帧(画布)
		i = 0
		循环(i < 1080 * 2400)
			如果 数据顶[i] != 副本滚[i] 则
				变量 差一 : 整数 = (数据顶[i] & 255) - (副本滚[i] & 255)
				如果 差一 < 0 则
					差一 = 0 - 差一
				结束 如果
				变量 差二 : 整数 = ((数据顶[i] / 256) & 255) - ((副本滚[i] / 256) & 255)
				如果 差二 < 0 则
					差二 = 0 - 差二
				结束 如果
				变量 差三 : 整数 = ((数据顶[i] / 65536) & 255) - ((副本滚[i] / 65536) & 255)
				如果 差三 < 0 则
					差三 = 0 - 差三
				结束 如果
				如果 差一 > 24 或 差二 > 24 或 差三 > 24 则
					滚动差异 = 滚动差异 + 1
				结束 如果
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[滚动帧差异=]] + 滚动差异.到文本())
		如果 滚动差异 > 2000 则
			返回 1
		结束 如果
		控制台.输出行([[保留帧禁用=通过]])
		变量 遮罩笔 : HUI画笔 = HUI绘制工具.配置画笔(HUI颜色.修改透明度(0XFF000000, 128), 16.0, 假)
		画布.画矩形(0.0, 0.0, 411.428, 914.285, 遮罩笔)
		变量 数据二 : 整数[] = 画布.取像素()
		变量 角一 : 整数 = 数据二[1000]
		画布.填充(主题.背景色)
		画布.画矩形(0.0, 0.0, 411.428, 914.285, 遮罩笔)
		变量 角二 : 整数 = 数据二[1000]
		控制台.输出行([[遮罩角=]] + 角一.到文本() + [[/]] + 角二.到文本())
		如果 角一 != 角二 则
			返回 1
		结束 如果
		// 脏归属: 根树标脏增全绘、浮层树只增浮层、
		// 游离不增全绘。
		组件基类.根组件登记 = 根
		变量 浮层钮 : 按钮组件 = 创建 按钮组件
		组件基类.浮层根组件 = 浮层钮
		变量 全绘前 : 整数 = 组件基类.全绘代次
		变量 浮层前 : 整数 = 组件基类.浮层代次
		浮层钮.标记绘制脏()
		如果 组件基类.全绘代次 != 全绘前 或 组件基类.浮层代次 != 浮层前 + 1 则
			控制台.输出行([[浮层脏归属失败]])
			返回 1
		结束 如果
		变量 游离钮 : 按钮组件 = 创建 按钮组件
		游离钮.标记绘制脏()
		如果 组件基类.全绘代次 != 全绘前 则
			控制台.输出行([[游离脏归属失败]])
			返回 1
		结束 如果
		根.标记绘制脏()
		如果 组件基类.全绘代次 != 全绘前 + 1 则
			控制台.输出行([[根脏归属失败]])
			返回 1
		结束 如果
		// 脏区回退 (device62 亲测严重残影): 根树标脏后
		// 保留帧必须不可用, 下一帧全量重绘; 50b6016
		// 旧路标脏后保留帧仍可用走局部对账, 本探针必
		// FAIL。呈现登记不得追认代次吞掉标脏。
		组件基类.浮层根组件 = 空
		根.标记绘制脏()
		画一帧(画布)
		画布.记录呈现帧(假)
		如果 画布.保留帧可用() == 假 则
			控制台.输出行([[保留帧未恢复=全量帧后不可用]])
			返回 1
		结束 如果
		变量 内容二 : 组件基类 = 滚.取子组件(0)
		变量 钮一 : 按钮组件 = 内容二.取子组件(0)
		变量 钮二 : 按钮组件 = 内容二.取子组件(1)
		钮一.文本 = [[全量条目]]
		钮二.标记绘制脏()
		如果 画布.保留帧可用() 则
			控制台.输出行([[脏区残影回归=标脏后保留帧仍可用]])
			返回 1
		结束 如果
		画一帧(画布)
		画布.记录呈现帧(假)
		变量 数据三 : 整数[] = 画布.取像素()
		变量 副本二 : 整数[1080 * 2400]
		i = 0
		循环(i < 1080 * 2400)
			副本二[i] = 数据三[i]
			i = i + 1
		结束 循环
		根.标记绘制脏()
		画一帧(画布)
		变量 全量差异 : 整数 = 0
		i = 0
		循环(i < 1080 * 2400)
			如果 数据三[i] != 副本二[i] 则
				全量差异 = 全量差异 + 1
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[全量差异=]] + 全量差异.到文本())
		如果 全量差异 > 10 则
			返回 1
		结束 如果
		// 不透明填充像素 (原生原语/主机回退同值)。
		画布.填充(0XFF112233)
		如果 数据三[0] != 画布.交换红蓝(0XFF112233) 或 数据三[1080 * 2400 - 1] != 画布.交换红蓝(0XFF112233) 则
			控制台.输出行([[填充像素失败]])
			返回 1
		结束 如果
		变量 红笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFFFF0000, 16.0, 假)
		画布.画矩形(10.0, 10.0, 100.0, 50.0, 红笔)
		如果 数据三[40 * 1080 + 100] != 画布.交换红蓝(0XFFFF0000) 则
			控制台.输出行([[矩形填充像素失败]])
			返回 1
		结束 如果
		控制台.输出行([[缘带重绘=]] + 组件基类.缘带重绘数.到文本() + [[ 缘带跳过=]] + 组件基类.缘带跳过数.到文本())
	控制台.输出行([[露出带扩带总dp=]] + (组件基类.露出带扩带总dp : 整数).到文本())
	控制台.输出行([[裁剪外跳过数=]] + 画布.裁剪外跳过数.到文本())
		// frame12 钳制条带等价: 偏移越界钳制后登记
		// 偏移=实际偏移; 条带重绘与全量帧像素等价
		// (钳制区帧改走条带帧的像素依据)。旧树无
		// 滚动偏移登记编译失败/针先 FAIL。
		滚.滚动偏移 = 99999.0
		根.标记绘制脏()
		画一帧(画布)
		画布.记录呈现帧(假)
		如果 组件基类.滚动偏移登记 != 滚.滚动偏移 或 滚.滚动偏移 >= 99999.0 则
			控制台.输出行([[钳制登记失败=]] + (组件基类.滚动偏移登记 : 整数).到文本() + [[/]] + (滚.滚动偏移 : 整数).到文本())
			返回 1
		结束 如果
		变量 数据钳 : 整数[] = 画布.取像素()
		变量 副本钳 : 整数[1080 * 2400]
		i = 0
		循环(i < 1080 * 2400)
			副本钳[i] = 数据钳[i]
			i = i + 1
		结束 循环
		根.测量(411.428, 914.285)
		组件基类.滚动容器数 = 0
		根.排布(0.0, 0.0, 411.428, 914.285)
		画布.保存状态()
		画布.裁剪矩形(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高)
		变量 条带成 : 逻辑型 = 组件基类.滚动容器登记.绘制滚动条带(画布)
		画布.恢复状态()
		如果 条带成 == 假 则
			控制台.输出行([[钳制条带失败=覆写返假]])
			返回 1
		结束 如果
		变量 钳制差异 : 整数 = 0
		i = 0
		循环(i < 1080 * 2400)
			如果 数据钳[i] != 副本钳[i] 则
				变量 差一 : 整数 = (数据钳[i] & 255) - (副本钳[i] & 255)
				如果 差一 < 0 则
					差一 = 0 - 差一
				结束 如果
				变量 差二 : 整数 = ((数据钳[i] / 256) & 255) - ((副本钳[i] / 256) & 255)
				如果 差二 < 0 则
					差二 = 0 - 差二
				结束 如果
				变量 差三 : 整数 = ((数据钳[i] / 65536) & 255) - ((副本钳[i] / 65536) & 255)
				如果 差三 < 0 则
					差三 = 0 - 差三
				结束 如果
				如果 差一 > 24 或 差二 > 24 或 差三 > 24 则
					钳制差异 = 钳制差异 + 1
				结束 如果
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[钳制条带差异=]] + 钳制差异.到文本() + [[ 子成本平移帧=]] + 组件基类.子成本平移帧数.到文本())
		如果 钳制差异 > 2000 或 组件基类.子成本平移帧数 <= 0 则
			返回 1
		结束 如果
		控制台.输出行([[保留帧禁用探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-blit-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/滚动.t stdlib-t-hui/按钮.t stdlib-t-hui/文本.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-blit.t" \
    -o "$TMP/hui-blit" >"$TMP/hui-blit.build.log" 2>&1 || {
    echo "FAIL blit probe build"; tail -5 "$TMP/hui-blit.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-blit" >"$TMP/hui-blit.out" 2>&1 || {
    echo "FAIL blit probe pixel diff"; cat "$TMP/hui-blit.out"; exit 1; }
grep -q "平移差异最大值=" "$TMP/hui-blit.out" || {
    echo "FAIL blit probe no diff report"; cat "$TMP/hui-blit.out"; exit 1; }
grep -q "全量差异=" "$TMP/hui-blit.out" || {
    echo "FAIL dirty-rect rollback probe"; cat "$TMP/hui-blit.out"; exit 1; }
grep -q "保留帧禁用探针=通过" "$TMP/hui-blit.out" || {
    echo "FAIL retained-frame disabled/dirty routing probe"; cat "$TMP/hui-blit.out"; exit 1; }
# frame8: 扩带总量须小于旧恒扩 8dp/帧 (探针平移帧
# 3 轮+滚动 5 帧=8 帧, 旧总量 64; 非对称上3/下7
# 上限 3+7+3+5*3=28)。像素差异阈值不变 (上)。
BAND_TOTAL=$(sed -n 's/.*露出带扩带总dp=\([0-9]*\).*/\1/p' "$TMP/hui-blit.out")
if [ -z "$BAND_TOTAL" ] || [ "$BAND_TOTAL" -gt 28 ]; then
    echo "FAIL frame8 exposed-band expansion total $扩带总 > 28 (old 64)"
    cat "$TMP/hui-blit.out"; exit 1
fi
CLIP_SKIP=$(sed -n 's/.*裁剪外跳过数=\([0-9]*\).*/\1/p' "$TMP/hui-blit.out")
if [ -z "$CLIP_SKIP" ] || [ "$CLIP_SKIP" -le 0 ]; then
    echo "FAIL frame9 clip-skip never fired in blit probe"
    cat "$TMP/hui-blit.out"; exit 1
fi
echo "PASS scroll-frame compositing + caches regression $(grep 平移差异最大值 "$TMP/hui-blit.out") $(grep 滚动帧差异 "$TMP/hui-blit.out") $(grep 遮罩角 "$TMP/hui-blit.out") $(grep 全量差异 "$TMP/hui-blit.out") 露出带扩带总dp=$BAND_TOTAL"

# 语义桥 S0/S1 (2026-12-22): schema/角色动作表扩、组件
# 基类语义标识+值/状态/动作虚拟、编译器字段路径注入+
# 标识参数校验、新语义.t 帧生成+快照JSON+diff、安卓
# 无障碍改吃帧。源码针旧树必 FAIL（无 语义.t/取语义值/
# 生成帧/标识校验），新树 PASS；行为靠无头探针 JSON
# 对账（python 解析快照/diff 独立断言）。
for needle in "类 HUI语义桥" "方法 生成帧" "方法 快照JSON" "方法 差分JSON"; do
    grep -q "$needle" stdlib-t-hui/语义.t || {
        echo "FAIL semantic frame missing $needle (S0/S1)"; exit 1; }
done
for needle in "方法 取语义值" "方法 取语义状态" "方法 取语义动作" \
    "方法 处理语义动作" "属性读 语义标识" "常量 容器 : 整数 = 16"; do
    grep -q "$needle" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
        echo "FAIL semantic base missing $needle (S0)"; exit 1; }
done
grep -q "HUI语义桥.生成帧" stdlib-t-hui/平台桥.t || {
    echo "FAIL a11y not eating semantic frame (S1)"; exit 1; }
if grep -q "方法 收集语义" stdlib-t-hui/平台桥.t; then
    echo "FAIL old a11y traversal still present (S1)"; exit 1
fi
# device71 回归: 420dpi 虚拟屏上宿主 Resources 仍报
# 320dpi (density=2.0), bounds 行距 108px 按 2.625 仅
# 41.1dp、bounds 中心点按命中上方行。密度须取宿主所在
# Display metrics, 清单须声明 supports-screens
# anyDensity 关兼容缩放; 旧树/旧包无 getDisplay/
# supports-screens 必 FAIL, 新包 PASS。
grep -q "huiHostView.getDisplay()" stdlib-t-hui/平台桥.t || {
    echo "FAIL density not from host display (device71)"; exit 1; }
grep -q "display.getMetrics(compat)" stdlib-t-hui/平台桥.t || {
    echo "FAIL density not from display metrics (device71)"; exit 1; }
# device72 回归: getMetrics 是应用兼容口径 (仍 320dpi),
# 密度须取 getRealMetrics; 且 component.property 片段
# (浏览框组件 configChanges) 曾覆盖 carrier 0x1F90 为
# 0x6A0 丢 density 位致兼容缩放, manifest 合并须并集
# (0x1F90|0x6A0=0x1FB0)。旧树/旧包无 getRealMetrics、
# 清单 configChanges=0x6A0 必 FAIL, 新包 PASS。
grep -q "display.getRealMetrics(metrics)" stdlib-t-hui/平台桥.t || {
    echo "FAIL density not from real display metrics (device72)"; exit 1; }
grep -q "applyComponentProp" src/manifest/manifest.cpp || {
    echo "FAIL configChanges union merge missing (device72)"; exit 1; }
# device73 回归: ':' 转换优先级 10 高于 '*' 9,
# (节点.左 * 密度 : 整数) 先把密度 2.625 截成 2 再乘,
# bounds 行距恒 108px。乘积须先括号再转换; 旧树无
# ((节点.左 * 密度) : 整数) 必 FAIL, 新树 PASS。
grep -q "((节点.左 \* 密度) : 整数)" stdlib-t-hui/平台桥.t || {
    echo "FAIL bounds cast truncates density first (device73)"; exit 1; }
grep -q "((组件基类.滚动视口左 \* 密度) : 整数)" stdlib-t-hui/平台桥.t || {
    echo "FAIL scroll region cast truncates density first (device73)"; exit 1; }
if grep -rqE '\* 密度 : 整数' stdlib-t-hui/; then
    echo "FAIL unparenthesised density cast remains (device73)"; exit 1
fi
grep -q 'supports-screens android:anyDensity="true"' \
    stdlib-t-hui/平台桥.t || {
    echo "FAIL manifest lacks supports-screens anyDensity (device71)"; exit 1; }
for carrier in activity native; do
    unzip -p "$TMP/settings-$carrier.apk" AndroidManifest.xml \
        >"$TMP/manifest-$carrier.xml" 2>/dev/null || true
    grep -aq "supports-screens" "$TMP/manifest-$carrier.xml" || {
        echo "FAIL settings $carrier manifest lacks supports-screens (device71)"
        exit 1; }
    grep -aq "anyDensity" "$TMP/manifest-$carrier.xml" || {
        echo "FAIL settings $carrier manifest lacks anyDensity (device71)"
        exit 1; }
    # configChanges 并集值 0x1FB0 小端入 AXML typed value;
    # 旧包为覆盖值 0x6A0。
    python3 - "$TMP/manifest-$carrier.xml" <<'PYEOF' || {
import struct, sys
data = open(sys.argv[1], "rb").read()
sys.exit(0 if struct.pack("<I", 0x1FB0) in data else 1)
PYEOF
        echo "FAIL settings $carrier configChanges not union 0x1FB0 (device72)"
        exit 1; }
done
echo "PASS density from host display + anyDensity (device71 regression)"
grep -q "setVisibleToUser(visible)" stdlib-t-hui/平台桥.t || {
    echo "FAIL a11y visibleToUser not from clipped bounds (device70)"; exit 1; }
# device82 bounds 跟随收缩: 同步每帧发 content-changed
# 事件 (光标闪烁亦发) 致 uiautomator dump 等不到 idle
# 读旧 XML; 帧版本不变跳过同步+事件。旧树无此字段 FAIL。
grep -q "上次无障碍版本" stdlib-t-hui/平台桥.t || {
    echo "FAIL a11y sync not version-deduped (device82)"; exit 1; }
grep -q "方法 取语义提示" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL semantic hint/selection surface missing (device70)"; exit 1; }
grep -q "duplicate semantic identifier" src/ir/t_lowering.cpp || {
    echo "FAIL compiler identifier uniqueness missing (S0)"; exit 1; }
grep -q "语义字段路径" src/ir/t_lowering.cpp || {
    echo "FAIL compiler field-path injection missing (S0)"; exit 1; }
if command -v strings >/dev/null 2>&1 && [ -s "$TMP/classes.dex" ]; then
    # device69 回归: 虚拟节点无 source 身份, dump 中
    # checkable/checked/password/scrollable 全 0; 旧包 DEX
    # 无 setSource/setBoundsInScreen 必 FAIL, 新包 PASS。
    # device70 回归: bounds 恒 visible+全矩形、密度取
    # Application (主屏口径)、editable 无 hint/selection
    # 标准面; 旧包 DEX 无 setHintText/setTextSelection/
    # huiSemVisibleBounds 必 FAIL, 新包 PASS。
    # device71 回归: 密度取 Resources 报 320dpi 而非
    # 虚拟屏 420dpi; 旧包 DEX 无 getMetrics 必 FAIL
    # (getDisplay 是 getDisplayMetrics 子串, 不作针),
    # 新包 PASS。
    for needle in huiSemValues setCheckable setPassword setEditable \
        setSource setBoundsInScreen setHintText setTextSelection \
        huiSemVisibleBounds huiSemHints getMetrics getRealMetrics; do
        grep -aq "$needle" "$TMP/classes.dex" || {
            echo "FAIL a11y frame node fields missing $needle"; exit 1; }
    done
    echo "PASS a11y eats frame (value/state/action in activity dex)"
fi
cat >"$TMP/hui-sem-stub.t" <<'TEOF'
包名 探针.语义桩

@全局类
类 探针记录
	@静态
	变量 开关事件 : 整数 = 0
	@静态
	变量 按钮事件 : 整数 = 0
	@静态
	变量 姓名事件 : 整数 = 0
	@静态
	变量 滑杆事件 : 整数 = 0
	@静态
	变量 下拉事件 : 整数 = 0
	@静态
	变量 列表事件 : 整数 = 0
结束 类

@全局类
类 HUI安卓测量
	@静态
	方法 测量宽度(文本内容 : 文本, 字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 文本内容.长度 * 字号 * 0.6
	结束 方法
	@静态
	方法 测量高度(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 字号 * 1.2
	结束 方法
	@静态
	方法 测量上升(字号 : 小数, 粗体 : 逻辑型) : 小数
		返回 -字号 * 0.94
	结束 方法
结束 类

类 HUI窗口
	@静态
	变量 光标闪烁可见 : 逻辑型 = 真
	变量 根布局 : 组件基类?
	变量 浮层栈 : 组件基类[8]
	变量 浮层栈数 : 整数 = 0
	变量 焦点组件 : 组件基类?
	变量 计时次数 : 整数 = 0
	变量 末计时种类 : 整数 = 0
	变量 末计时代次 : 整数 = 0
	变量 末计时毫秒 : 整数 = 0
	变量 刷新请求数 : 整数 = 0
	变量 下一登记窗口 : HUI窗口?
	方法 完成关闭浮层(浮层 : 组件基类)
	结束 方法
	方法 请求刷新显示()
		刷新请求数 = 刷新请求数 + 1
	结束 方法
	方法 显示工具提示(文本内容 : 文本, 横 : 小数, 纵 : 小数)
	结束 方法
	方法 设置根布局(根 : 组件基类)
		根布局 = 根
		组件基类.登记窗口(本对象)
		组件基类.根组件登记 = 根
	结束 方法
	方法 登记根布局(根 : 组件基类)
		根布局 = 根
		组件基类.登记窗口(本对象)
	结束 方法
	方法 浮层索引(组件 : 组件基类) : 整数
		变量 i : 整数 = 0
		循环(i < 浮层栈数)
			变量 槽 : 组件基类 = 浮层栈[i]
			如果 槽 == 组件 则
				返回 i
			结束 如果
			i = i + 1
		结束 循环
		返回 -1
	结束 方法
	方法 取根布局() : 组件基类
		返回 根布局
	结束 方法
	方法 显示浮层(组件 : 组件基类)
		变量 i : 整数 = 0
		循环(i < 浮层栈数)
			如果 浮层栈[i] == 组件 则
				返回()
			结束 如果
			i = i + 1
		结束 循环
		如果 浮层栈数 < 8 则
			浮层栈[浮层栈数] = 组件
			浮层栈数 = 浮层栈数 + 1
			组件基类.浮层根组件 = 组件
		结束 如果
	结束 方法
	方法 关闭浮层()
		如果 浮层栈数 > 0 则
			关闭指定浮层(浮层栈[浮层栈数 - 1])
		结束 如果
	结束 方法
	方法 关闭指定浮层(组件 : 组件基类)
		变量 i : 整数 = 0
		循环(i < 浮层栈数)
			如果 浮层栈[i] == 组件 则
				变量 j : 整数 = i
				循环(j < 浮层栈数 - 1)
					浮层栈[j] = 浮层栈[j + 1]
					j = j + 1
				结束 循环
				浮层栈数 = 浮层栈数 - 1
				浮层栈[浮层栈数] = 空
				组件基类.浮层根组件 = 取浮层()
				组件.浮层已关闭()
				返回()
			结束 如果
			i = i + 1
		结束 循环
	结束 方法
	方法 取浮层() : 组件基类
		如果 浮层栈数 <= 0 则
			返回 空
		结束 如果
		返回 浮层栈[浮层栈数 - 1]
	结束 方法
	方法 取浮层数量() : 整数
		返回 浮层栈数
	结束 方法
	方法 设置焦点(组件 : 组件基类)
		焦点组件 = 组件
	结束 方法
	方法 取焦点组件() : 组件基类
		返回 焦点组件
	结束 方法
	方法 排呈现计时(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
		计时次数 = 计时次数 + 1
		末计时种类 = 种类
		末计时代次 = 代次
		末计时毫秒 = 毫秒
	结束 方法
	方法 取当前毫秒() : 整数
		返回 0
	结束 方法
结束 类

// B2 输入.t 平台引用桩（Linux 语义探针无平台桥）。
@全局类
类 HUI安卓宿主
	@静态
	变量 剪贴板内容 : 文本 = [[]]
	@静态
	方法 写剪贴板(文本内容 : 文本)
		剪贴板内容 = 文本内容
	结束 方法
	@静态
	方法 读剪贴板() : 文本
		返回 剪贴板内容
	结束 方法
	@静态
	方法 延迟长按(代次 : 整数)
	结束 方法
	@静态
	方法 标记时刻(槽 : 整数)
	结束 方法
	@静态
	方法 取耗时微秒(槽 : 整数) : 整数
		返回 0
	结束 方法
结束 类

@全局类
类 HUI原生输入法宿主
	@静态
	方法 写剪贴板(文本内容 : 文本)
		HUI安卓宿主.写剪贴板(文本内容)
	结束 方法
	@静态
	方法 读剪贴板() : 文本
		返回 HUI安卓宿主.读剪贴板()
	结束 方法
	@静态
	方法 延迟长按(代次 : 整数)
	结束 方法
结束 类
TEOF
cat >"$TMP/hui-sem.t" <<'TEOF'
包名 探针.语义

类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[settings.root]]}, 根布局=真)
	变量 主布局 : 纵向布局
	@组件配置({标题=[[HUI 设置]], 显示返回=真, 标识=[[settings.topbar]]}, 父布局=主布局)
	变量 顶栏组件 : 顶栏
	@组件配置({权重=1, 标识=[[settings.scroll]]}, 父布局=主布局)
	变量 滚动区 : 滚动容器
	@组件配置({间距=14, 内边距=20, 标识=[[settings.content]]}, 父布局=滚动区)
	变量 内容布局 : 纵向布局
	@组件配置({文本=[[就绪]], 字号=14, 标识=[[settings.status]]}, 父布局=内容布局)
	变量 状态文本 : 文本组件
	@组件配置({标签=[[姓名]], 提示文本=[[请输入姓名]], 文本=[[结绳]], 标识=[[settings.name]]}, 父布局=内容布局)
	变量 姓名输入 : 输入框
	@组件配置({标签=[[密码]], 提示文本=[[请输入密码]], 密码=真, 文本=[[secret123]], 标识=[[settings.password]]}, 父布局=内容布局)
	变量 密码输入 : 输入框
	@组件配置({标签=[[主题]], 选项=[[MD亮|MD暗|HUI亮|HUI暗]], 选中索引=0, 标识=[[settings.theme]]}, 父布局=内容布局)
	变量 主题下拉 : 下拉选择
	@组件配置({文本=[[深色模式]], 标识=[[settings.dark]]}, 父布局=内容布局)
	变量 深色开关 : 开关组件
	@组件配置({最小值=0, 最大值=100, 值=60, 宽度=-1, 标识=[[settings.volume]]}, 父布局=内容布局)
	变量 音量滑杆 : 滑杆
	@组件配置({标题文本=[[条目一|条目二|条目三|条目四|条目五|条目六|条目七|条目八]], 项目数量=100, 高度=224, 宽度=-1, 标识=[[settings.items]]}, 父布局=内容布局)
	变量 条目列表 : 虚拟列表
	@组件配置({文本=[[打开对话框]], 宽度=-1, 标识=[[settings.dialog.open]]}, 父布局=内容布局)
	变量 对话框按钮 : 按钮组件
	@组件配置({选项文本=[[首页|发现|我的]], 选中索引=0, 标识=[[settings.bottom]]}, 父布局=主布局)
	变量 底部栏 : 底栏

	事件 深色开关:选中改变()
		探针记录.开关事件 = 探针记录.开关事件 + 1
	结束 事件
	事件 对话框按钮:被单击()
		探针记录.按钮事件 = 探针记录.按钮事件 + 1
	结束 事件
	事件 姓名输入:文本改变()
		探针记录.姓名事件 = 探针记录.姓名事件 + 1
	结束 事件
	事件 音量滑杆:值改变()
		探针记录.滑杆事件 = 探针记录.滑杆事件 + 1
	结束 事件
	事件 主题下拉:选中改变()
		探针记录.下拉事件 = 探针记录.下拉事件 + 1
	结束 事件
	事件 条目列表:选中改变()
		探针记录.列表事件 = 探针记录.列表事件 + 1
	结束 事件
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 窗口 : 启动窗口 = 创建 启动窗口
		变量 游离 : 文本组件 = 创建 文本组件
		游离.文本 = [[游离文本]]
		窗口.内容布局.添加组件(游离)
		变量 长文本 : 文本组件 = 创建 文本组件
		变量 长串 : 文本 = [[]]
		变量 i : 整数 = 0
		循环(i < 300)
			长串 = 长串 + [[a]]
			i = i + 1
		结束 循环
		长文本.文本 = 长串
		窗口.内容布局.添加组件(长文本)
		变量 根 : 组件基类 = 窗口.取根布局()
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
		变量 帧一 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 914.0, 1000, 0, 0)
		控制台.输出行([[SNAPSHOT=]] + HUI语义桥.快照JSON(帧一))
		打印整数([[节点数]], 帧一.数量)
		打印整数([[版本一]], 帧一.版本)
		变量 无障碍数 : 整数 = 0
		i = 0
		循环(i < 帧一.数量)
			变量 节点 : HUI语义节点 = 帧一.取节点(i)
			变量 进树 : 逻辑型 = 真
			如果 节点.角色 == HUI语义.容器 或 节点.角色 == HUI语义.分割线 则
				进树 = HUI文本.是否为空(节点.标签) == 假
			结束 如果
			如果 节点.角色 == HUI语义.无 且 HUI文本.是否为空(节点.标签) 则
				进树 = 假
			结束 如果
			如果 进树 则
				无障碍数 = 无障碍数 + 1
			结束 如果
			i = i + 1
		结束 循环
		打印整数([[无障碍数]], 无障碍数)
		变量 帧同 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 914.0, 1010, 0, 0)
		打印整数([[同帧版本]], 帧同.版本)
		控制台.输出行([[DIFF0=]] + HUI语义桥.差分JSON(帧一, 帧同))
		如果 窗口.深色开关.处理语义动作(HUI语义动作.激活, [[]]) == 假 则
			控制台.输出行([[开关动作失败]])
			返回 1
		结束 如果
		变量 帧二 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 914.0, 1100, 0, 0)
		打印整数([[版本二]], 帧二.版本)
		控制台.输出行([[DIFF1=]] + HUI语义桥.差分JSON(帧一, 帧二))
		打印整数([[开关事件]], 探针记录.开关事件)
		变量 特殊 : 文本 = [[李]] + HUI文本.码点文本(34) + HUI文本.码点文本(92) + HUI文本.码点文本(10) + [[四]]
		如果 窗口.姓名输入.处理语义动作(HUI语义动作.设文本, 特殊) == 假 则
			控制台.输出行([[设文本失败]])
			返回 1
		结束 如果
		窗口.对话框按钮.处理语义动作(HUI语义动作.激活, [[]])
		窗口.音量滑杆.处理语义动作(HUI语义动作.增加, [[]])
		窗口.主题下拉.处理语义动作(HUI语义动作.选定, [[2]])
		变量 条目节点 : HUI语义节点 = 帧二.查找([[settings.items#2]])
		如果 条目节点 == 空 则
			控制台.输出行([[条目节点缺失]])
			返回 1
		结束 如果
		条目节点.组件.处理语义动作(HUI语义动作.选定, 条目节点.动作参数)
		打印整数([[按钮事件]], 探针记录.按钮事件)
		打印整数([[姓名事件]], 探针记录.姓名事件)
		打印整数([[滑杆事件]], 探针记录.滑杆事件)
		打印整数([[下拉事件]], 探针记录.下拉事件)
		打印整数([[列表事件]], 探针记录.列表事件)
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
		变量 帧三 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 914.0, 1200, 0, 0)
		控制台.输出行([[SNAPSHOT2=]] + HUI语义桥.快照JSON(帧三))
		// device82 bounds 跟随键盘收缩: 内容高 914->503.62
		// 重排布+祖先滚动滚入后, 语义帧 bounds 须报收缩
		// 后位置 (旧判定 dump bounds 键盘前后同值)。
		变量 收缩前节点 : HUI语义节点 = 帧三.查找([[settings.dialog.open]])
		打印整数([[收缩前上]], (收缩前节点.上 : 整数))
		根.测量(411.0, 503.62)
		根.排布(0.0, 0.0, 411.0, 503.62)
		窗口.滚动区.确保子组件可见(窗口.对话框按钮)
		根.测量(411.0, 503.62)
		根.排布(0.0, 0.0, 411.0, 503.62)
		变量 帧缩 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 503.62, 1300, 0, 0)
		变量 收缩后节点 : HUI语义节点 = 帧缩.查找([[settings.dialog.open]])
		打印整数([[收缩后上]], (收缩后节点.上 : 整数))
		打印整数([[收缩后下]], ((收缩后节点.上 + 收缩后节点.高) : 整数))
		打印整数([[收缩版本]], 帧缩.版本)
		打印整数([[收缩前版本]], 帧三.版本)
		HUI语义桥.标记待生成(2000)
		如果 HUI语义桥.是否静默(2000, 50) 则
			控制台.输出行([[静默判定失败=待生成仍静默]])
			返回 1
		结束 如果
		变量 帧四 : HUI语义帧 = HUI语义桥.生成帧(根, 空, 2.625, 411.0, 914.0, 2100, 0, 0)
		如果 HUI语义桥.是否静默(2200, 50) == 假 则
			控制台.输出行([[静默判定失败=窗口后未静默]])
			返回 1
		结束 如果
		控制台.输出行([[静默判定=通过]])
		变量 大根 : 纵向布局 = 创建 纵向布局
		变量 组 : 整数 = 0
		循环(组 < 4)
			变量 子布局 : 纵向布局 = 创建 纵向布局
			i = 0
			循环(i < 40)
				变量 项 : 文本组件 = 创建 文本组件
				项.文本 = [[项]] + i.到文本()
				子布局.添加组件(项)
				i = i + 1
			结束 循环
			大根.添加组件(子布局)
			组 = 组 + 1
		结束 循环
		大根.测量(411.0, 914.0)
		大根.排布(0.0, 0.0, 411.0, 914.0)
		变量 大帧 : HUI语义帧 = HUI语义桥.生成帧(大根, 空, 1.0, 411.0, 914.0, 3000, 0, 0)
		打印整数([[大帧节点数]], 大帧.数量)
		控制台.输出行([[语义探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/图标.t "$TMP/hui-sem.t" \
    -o "$TMP/hui-sem" >"$TMP/hui-sem.build.log" 2>&1 || {
    echo "FAIL semantic probe build"; tail -5 "$TMP/hui-sem.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-sem" >"$TMP/hui-sem.out" 2>&1 || {
    echo "FAIL semantic probe run"; cat "$TMP/hui-sem.out"; exit 1; }
python3 - "$TMP/hui-sem.out" <<'PYEOF' || {
import json, sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}
snap = snap2 = diff0 = diff1 = None
for line in lines:
    if line.startswith('SNAPSHOT2='): snap2 = json.loads(line[10:])
    elif line.startswith('SNAPSHOT='): snap = json.loads(line[9:])
    elif line.startswith('DIFF0='): diff0 = json.loads(line[6:])
    elif line.startswith('DIFF1='): diff1 = json.loads(line[6:])
    elif '=' in line:
        k, v = line.split('=', 1); kv[k] = v
assert snap and snap2 and diff0 is not None and diff1, 'missing probe lines'
nodes = {n['id']: n for n in snap['nodes']}
assert len(nodes) == len(snap['nodes']) == int(kv['节点数']), 'id not unique'
assert snap['treeVersion'] == 1 and int(kv['同帧版本']) == 1
assert diff0['ops'] == [], diff0
# 字段路径注入 + identifier 身份三层
dark = nodes['settings.dark']
assert dark['fieldPath'] == '主布局/滚动区/内容布局/深色开关', dark
assert dark['idStability'] == 'identifier' and not dark['fragile']
assert dark['parent'] == 'settings.content' and dark['role'] == 'switch'
assert nodes['settings.root']['role'] == 'container'
assert nodes['settings.topbar']['role'] == 'toolbar'
assert nodes['settings.scroll']['role'] == 'scroll'
assert 'scrollable' in nodes['settings.scroll']['state']
assert nodes['settings.status']['role'] == 'text'
assert nodes['settings.dialog.open']['role'] == 'button'
assert 'tap' in nodes['settings.dialog.open']['actions']
# 密码脱敏: value 恒空 + password 状态, 快照无明文
pw = nodes['settings.password']
assert pw['value'] == '' and 'password' in pw['state'], pw
assert 'secret123' not in json.dumps(snap), 'password leaked'
# 虚拟列表只报可见项 + 总数/首可见
items = nodes['settings.items']
assert items['role'] == 'list' and items['itemTotal'] == 100
assert items['firstVisible'] == 0
synthetic = [n for n in snap['nodes'] if n['id'].startswith('settings.items#')]
assert len(synthetic) == 5, len(synthetic)
assert all(n['role'] == 'listitem' for n in synthetic)
# 结构路径 fragile + 截断标记
fragile = [n for n in snap['nodes'] if n['fragile']]
assert len(fragile) == 2 and all(n['idStability'] == 'fragile' for n in fragile)
trunc = [n for n in snap['nodes'] if n.get('truncated')]
assert len(trunc) == 1 and len(trunc[0]['label'].encode()) == 256
# diff: 切开关只出一条 update
assert diff1['base'] == 1 and diff1['treeVersion'] == 2
assert len(diff1['ops']) == 1, diff1
op = diff1['ops'][0]
assert op['op'] == 'update' and op['id'] == 'settings.dark'
assert op['fields']['value'] == 'true'
assert 'checked' in op['fields']['state']
assert int(kv['开关事件']) == 1
# 动作直发: 设文本转义/按钮/滑杆增/下拉选定/列表选定
n2 = {n['id']: n for n in snap2['nodes']}
assert n2['settings.name']['value'] == '李"\\\n四', n2['settings.name']
assert n2['settings.volume']['value'] == '65'
assert n2['settings.theme']['value'] == 'HUI亮'
assert n2['settings.items']['value'] == '条目三'
for k in ('按钮事件', '姓名事件', '滑杆事件', '下拉事件', '列表事件'):
    assert int(kv[k]) == 1, (k, kv.get(k))
# device70 bounds/editable: 行序与间距 (boundsDp 绝对
# 排布坐标), 可见矩形祖先裁剪, hint/selection 标准面
tops = {k: nodes[k]['boundsDp'][1] for k in
        ('settings.name','settings.password','settings.theme','settings.dark')}
assert tops['settings.name'] < tops['settings.password'] < tops['settings.theme'] < tops['settings.dark'], tops
assert tops['settings.dark'] - tops['settings.name'] > 100, tops
dv = dark['visibleBoundsDp']; db = dark['boundsDp']
assert abs(dv[0]-db[0]) < 0.01 and abs(dv[1]-db[1]) < 0.01, (dv, db)
assert abs(dv[2]-(db[0]+db[2])) < 0.01 and abs(dv[3]-(db[1]+db[3])) < 0.01, (dv, db)
clipped = [n for n in snap['nodes']
           if n['visibleBoundsDp'][2] <= n['visibleBoundsDp'][0]
           or n['visibleBoundsDp'][3] <= n['visibleBoundsDp'][1]
           or n['visibleBoundsDp'][3] < n['boundsDp'][1] + n['boundsDp'][3] - 0.01]
assert clipped, 'no ancestor-clipped node (scroll viewport)'
name = nodes['settings.name']
assert name.get('hint') == '请输入姓名', name
assert 'editable' in name['state'] and 'settext' in name['actions'], name
sel = name.get('selection'); assert sel and sel[0] == sel[1] and 0 <= sel[0] <= 2, name
assert pw.get('hint') == '请输入密码' and 'selection' not in pw, pw
# device82 bounds 跟随收缩: 上移入收缩后视口且版本递增
assert int(kv['收缩后上']) < int(kv['收缩前上']) - 50, kv
assert int(kv['收缩后下']) <= 512, kv
assert int(kv['收缩版本']) > int(kv['收缩前版本']), kv
assert kv.get('静默判定') == '通过'
assert int(kv['大帧节点数']) == 165, kv['大帧节点数']
# 无障碍过滤视图与帧一致
def in_a11y(n):
    if n['role'] in ('container', 'separator'):
        return bool(n['label'])
    if n['role'] == 'none' and not n['label']:
        return False
    return True
assert sum(1 for n in snap['nodes'] if in_a11y(n)) == int(kv['无障碍数'])
snap_bytes = len([l for l in lines if l.startswith('SNAPSHOT=')][0].encode())
diff_bytes = len([l for l in lines if l.startswith('DIFF1=')][0].encode())
print(f"semantic probe nodes={len(snap['nodes'])} snapshot={snap_bytes}B diff1={diff_bytes}B a11y={kv['无障碍数']}")
PYEOF
    echo "FAIL semantic probe assertions"; cat "$TMP/hui-sem.out"; exit 1; }
echo "PASS semantic frame snapshot/diff/actions probe (S0/S1)"
# 语义桥 S2 动作分发 (2026-12-23): 选择器解析/版本
# 校验/虚拟动作或触摸回退 via/等静默/结果包 + 指令集
# v0; 子类覆写尾部委托 基础语义动作处理 修长按被吞
# (S2 前按钮等覆写只认自身动作)。源码针旧树必 FAIL
# (无 HUI语义执行器/长按回退), 新树 PASS;
# 行为靠无头探针动作序列跑设置页 + 旧版本拒绝 +
# 多命中不猜 + 结果 JSON python 独立对账。
for needle in "类 HUI语义执行器" "类 HUI语义选择器" \
    "类 HUI语义指令集" "方法 执行(指令表" "ambiguous-selector" \
    "stale-version" "node-disabled"; do
    grep -q "$needle" stdlib-t-hui/语义.t || {
        echo "FAIL semantic executor missing $needle (S2)"; exit 1; }
done
# 长按基类回退: 子类覆写只认自身动作, 执行器/无障碍
# 经 启用长按 直发处理长按 (组件基类加委托方法触发
# linux 探针段错误, 委托路线弃用, 见 S2 报告)。
grep -q "目标组件.处理长按()" stdlib-t-hui/语义.t || {
    echo "FAIL executor longpress fallback missing (S2)"; exit 1; }
grep -q "组件.处理长按()" stdlib-t-hui/平台桥.t || {
    echo "FAIL a11y longpress fallback missing (S2)"; exit 1; }
grep -q "类 HUI窗口语义场景" stdlib-t-hui/平台桥.t || {
    echo "FAIL window semantic scene adapter missing (S2)"; exit 1; }
build_verify semanticprobe examples/hui-semantic/main.t
cat >"$TMP/hui-s2.t" <<'TEOF'
包名 探针.语义动作

类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[sem.root]]}, 根布局=真)
	变量 主布局 : 纵向布局
	@组件配置({标题=[[语义探针]], 显示返回=真, 标识=[[sem.topbar]]}, 父布局=主布局)
	变量 顶栏组件 : 顶栏
	@组件配置({权重=1, 标识=[[sem.scroll]]}, 父布局=主布局)
	变量 滚动区 : 滚动容器
	@组件配置({间距=14, 内边距=20, 标识=[[sem.content]]}, 父布局=滚动区)
	变量 内容布局 : 纵向布局
	@组件配置({文本=[[就绪]], 字号=14, 标识=[[sem.status]]}, 父布局=内容布局)
	变量 状态文本 : 文本组件
	@组件配置({标签=[[姓名]], 提示文本=[[请输入姓名]], 文本=[[结绳]], 标识=[[sem.name]]}, 父布局=内容布局)
	变量 姓名输入 : 输入框
	@组件配置({标签=[[主题]], 选项=[[MD亮|MD暗|HUI亮|HUI暗]], 选中索引=0, 标识=[[sem.theme]]}, 父布局=内容布局)
	变量 主题下拉 : 下拉选择
	@组件配置({标签=[[城市]], 选项=[[北京|上海|广州|深圳]], 文本=[[北京]], 标识=[[sem.city]]}, 父布局=内容布局)
	变量 城市组合 : 组合框
	@组件配置({文本=[[深色模式]], 标识=[[sem.dark]]}, 父布局=内容布局)
	变量 深色开关 : 开关组件
	@组件配置({文本=[[触摸回退目标]], 字号=16, 标识=[[sem.touch]]}, 父布局=内容布局)
	变量 触摸文本 : 文本组件
	@组件配置({文本=[[重复按钮]], 宽度=-1, 标识=[[sem.dup1]]}, 父布局=内容布局)
	变量 重复一 : 按钮组件
	@组件配置({文本=[[重复按钮]], 宽度=-1, 标识=[[sem.dup2]]}, 父布局=内容布局)
	变量 重复二 : 按钮组件
	@组件配置({文本=[[禁用按钮]], 宽度=-1, 标识=[[sem.disabled]]}, 父布局=内容布局)
	变量 禁用按钮 : 按钮组件
	@组件配置({文本=[[长按按钮]], 启用长按=真, 宽度=-1, 标识=[[sem.long]]}, 父布局=内容布局)
	变量 长按按钮 : 按钮组件
	@组件配置({文本=[[打开对话框]], 宽度=-1, 标识=[[sem.dialog.open]]}, 父布局=内容布局)
	变量 对话框按钮 : 按钮组件
	变量 对话框实例 : 对话框组件?
	变量 长按计数 : 整数 = 0
	变量 重复计数 : 整数 = 0
	方法 设状态(文本内容 : 文本)
		状态文本.文本 = 文本内容
	结束 方法
	事件 姓名输入:文本改变()
		设状态([[姓名：]] + 姓名输入.文本)
	结束 事件
	事件 主题下拉:选中改变()
		设状态([[主题：]] + 主题下拉.选中文本)
	结束 事件
	事件 城市组合:选中改变()
		设状态([[城市：]] + 城市组合.选中文本)
	结束 事件
	事件 深色开关:选中改变()
		如果 深色开关.选中 则
			设状态([[深色模式：开]])
		否则
			设状态([[深色模式：关]])
		结束 如果
	结束 事件
	事件 重复一:被单击()
		重复计数 = 重复计数 + 1
	结束 事件
	事件 重复二:被单击()
		重复计数 = 重复计数 + 10
	结束 事件
	事件 长按按钮:被长按()
		长按计数 = 长按计数 + 1
	结束 事件
	事件 对话框按钮:被单击()
		如果 对话框实例 == 空 则
			对话框实例 = 创建 对话框组件
			对话框实例.标题 = [[确认操作]]
			对话框实例.内容 = [[确定要继续吗？]]
			订阅事件 对话框实例
		结束 如果
		变量 对话框引用 : 对话框组件 = 对话框实例
		对话框引用.显示()
	结束 事件
	事件 对话框实例:确认()
		设状态([[对话框：确认]])
	结束 事件
	事件 对话框实例:取消()
		设状态([[对话框：取消]])
	结束 事件
结束 类

类 探针场景 : HUI语义场景
	变量 窗口 : 启动窗口?
	变量 触摸计数 : 整数 = 0
	方法 取根() : 组件基类
		返回 窗口.取根布局()
	结束 方法
	方法 取浮层() : 组件基类
		返回 窗口.取浮层()
	结束 方法
	方法 重排布()
		变量 根 : 组件基类 = 窗口.取根布局()
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
		变量 浮层 : 组件基类 = 窗口.取浮层()
		如果 浮层 != 空 则
			浮层.测量(411.0, 914.0)
			浮层.排布(0.0, 0.0, 411.0, 914.0)
		结束 如果
	结束 方法
	方法 合成点按(横 : 小数, 纵 : 小数, 长按 : 逻辑型) : 逻辑型
		变量 目标 : 组件基类?
		变量 浮层 : 组件基类 = 窗口.取浮层()
		如果 浮层 != 空 则
			目标 = 浮层.命中呈现(横, 纵)
		结束 如果
		如果 目标 == 空 则
			目标 = 窗口.取根布局().命中呈现(横, 纵)
		结束 如果
		如果 目标 == 空 则
			返回 假
		结束 如果
		触摸计数 = 触摸计数 + 1
		目标.处理触摸(HUI触摸.按下, 横, 纵)
		目标.处理触摸(HUI触摸.抬起, 横, 纵)
		返回 真
	结束 方法
	方法 合成拖动(横 : 小数, 纵 : 小数, 纵移 : 小数) : 逻辑型
		变量 目标 : 组件基类 = 窗口.取根布局().命中呈现(横, 纵)
		如果 目标 == 空 则
			返回 假
		结束 如果
		触摸计数 = 触摸计数 + 1
		目标.处理触摸(HUI触摸.按下, 横, 纵)
		目标.处理触摸(HUI触摸.移动, 横, 纵 + 纵移)
		目标.处理触摸(HUI触摸.抬起, 横, 纵 + 纵移)
		返回 真
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印结果(名 : 文本, 结果 : HUI语义结果)
		控制台.输出行(名 + [[=]] + 结果.结果JSON())
	结束 方法
	@静态
	方法 启动方法() : 整数
		变量 窗口 : 启动窗口 = 创建 启动窗口
		窗口.禁用按钮.可用 = 假
		变量 场景 : 探针场景 = 创建 探针场景
		场景.窗口 = 窗口
		场景.密度 = 2.625
		场景.宽dp = 411.0
		场景.高dp = 914.0
		变量 执行器 : HUI语义执行器 = 创建 HUI语义执行器
		执行器.场景 = 场景
		变量 主表 : HUI语义指令[18]
		主表[0] = HUI语义指令集.设文本(HUI语义指令集.按标识([[sem.name]]), [[李四]])
		主表[1] = HUI语义指令集.断言文本(HUI语义指令集.按标识([[sem.status]]), [[姓名：李四]])
		主表[2] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.theme]]))
		主表[3] = HUI语义指令集.等待节点(HUI语义指令集.按标签角色([[MD暗]], HUI语义.列表项), 2000)
		主表[4] = HUI语义指令集.点按(HUI语义指令集.按标签角色([[MD暗]], HUI语义.列表项))
		主表[5] = HUI语义指令集.断言文本(HUI语义指令集.按标识([[sem.status]]), [[主题：MD暗]])
		主表[6] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.city]]))
		主表[7] = HUI语义指令集.等待节点(HUI语义指令集.按标签角色([[上海]], HUI语义.列表项), 2000)
		主表[8] = HUI语义指令集.点按(HUI语义指令集.按标签角色([[上海]], HUI语义.列表项))
		主表[9] = HUI语义指令集.断言文本(HUI语义指令集.按标识([[sem.status]]), [[城市：上海]])
		主表[10] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.dark]]))
		主表[11] = HUI语义指令集.断言文本(HUI语义指令集.按标识([[sem.status]]), [[深色模式：开]])
		主表[12] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.dialog.open]]))
		主表[13] = HUI语义指令集.等待节点(HUI语义指令集.按标签角色([[确定]], HUI语义.按钮), 2000)
		主表[14] = HUI语义指令集.点按(HUI语义指令集.按标签角色([[确定]], HUI语义.按钮))
		主表[15] = HUI语义指令集.断言文本(HUI语义指令集.按标识([[sem.status]]), [[对话框：确认]])
		主表[16] = HUI语义指令集.等待消失(HUI语义指令集.按标签角色([[确定]], HUI语义.按钮), 2000)
		主表[17] = HUI语义指令集.休眠(10)
		变量 主结果 : HUI语义结果 = 执行器.执行(主表, 0)
		打印结果([[主结果]], 主结果)
		变量 旧表 : HUI语义指令[1]
		旧表[0] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.dark]]))
		打印结果([[旧版本结果]], 执行器.执行(旧表, 主结果.版本 + 100))
		变量 多表 : HUI语义指令[1]
		多表[0] = HUI语义指令集.点按(HUI语义指令集.按标签([[重复按钮]]))
		打印结果([[多命中结果]], 执行器.执行(多表, 0))
		变量 索引表 : HUI语义指令[1]
		索引表[0] = HUI语义指令集.点按(HUI语义指令集.按标签([[重复按钮]]).第几个(1))
		打印结果([[索引结果]], 执行器.执行(索引表, 0))
		控制台.输出行([[重复计数=]] + 窗口.重复计数.到文本())
		变量 禁用表 : HUI语义指令[1]
		禁用表[0] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.disabled]]))
		打印结果([[禁用结果]], 执行器.执行(禁用表, 0))
		变量 杂表 : HUI语义指令[5]
		杂表[0] = HUI语义指令集.长按(HUI语义指令集.按标识([[sem.long]]))
		杂表[1] = HUI语义指令集.点按(HUI语义指令集.按标识([[sem.touch]]))
		杂表[2] = HUI语义指令集.滚动(HUI语义指令集.按标识([[sem.scroll]]), [[200]])
		杂表[3] = HUI语义指令集.断言节点(HUI语义指令集.按标签包含([[打开对话]]))
		杂表[4] = HUI语义指令集.快照()
		打印结果([[杂项结果]], 执行器.执行(杂表, 0))
		控制台.输出行([[长按计数=]] + 窗口.长按计数.到文本())
		控制台.输出行([[触摸计数=]] + 场景.触摸计数.到文本())
		变量 超时表 : HUI语义指令[1]
		超时表[0] = HUI语义指令集.等待节点(HUI语义指令集.按标识([[sem.nope]]), 200)
		打印结果([[超时结果]], 执行器.执行(超时表, 0))
		变量 睡表 : HUI语义指令[1]
		睡表[0] = HUI语义指令集.休眠(99999)
		打印结果([[超睡结果]], 执行器.执行(睡表, 0))
		控制台.输出行([[S2探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/图标.t "$TMP/hui-s2.t" \
    -o "$TMP/hui-s2" >"$TMP/hui-s2.build.log" 2>&1 || {
    echo "FAIL S2 probe build"; tail -5 "$TMP/hui-s2.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-s2" >"$TMP/hui-s2.out" 2>&1 || {
    echo "FAIL S2 probe run"; cat "$TMP/hui-s2.out"; exit 1; }
python3 - "$TMP/hui-s2.out" <<'PYEOF' || {
import json, sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
res, kv = {}, {}
for line in lines:
    if '结果=' in line:
        k, v = line.split('=', 1); res[k] = json.loads(v)
    elif '=' in line:
        k, v = line.split('=', 1); kv[k] = v
assert kv.get('S2探针') == '通过', kv
main = res['主结果']
assert main['ok'] and main['failedStep'] == -1 and main['quiet'], main
assert len(main['steps']) == 18 and all(s['ok'] for s in main['steps']), main['steps']
vias = [s['via'] for s in main['steps']]
assert vias[0] == 'semantic' and vias[2] == 'semantic' and vias[4] == 'semantic', vias
assert vias[6] == 'semantic' and vias[14] == 'semantic' and vias[17] == 'sleep', vias
assert main['diff']['treeVersion'] == main['treeVersion'] > main['baseVersion'], main['diff']
stale = res['旧版本结果']
assert not stale['ok'] and stale['error'] == 'stale-version', stale
assert stale['snapshot']['treeVersion'] == stale['treeVersion'], stale
assert stale['steps'] == [], stale
amb = res['多命中结果']
assert not amb['ok'] and amb['error'] == 'ambiguous-selector' and amb['failedStep'] == 0, amb
assert 'snapshot' in amb, amb
idx = res['索引结果']
assert idx['ok'] and kv['重复计数'] == '10', (idx, kv)
dis = res['禁用结果']
assert not dis['ok'] and dis['error'] == 'node-disabled', dis
misc = res['杂项结果']
assert misc['ok'], misc
mv = [s['via'] for s in misc['steps']]
assert mv == ['semantic', 'touch', 'semantic', 'assert', 'snapshot'], mv
assert kv['长按计数'] == '1' and int(kv['触摸计数']) >= 1, kv
assert 'snapshot' in misc, misc
tout = res['超时结果']
assert not tout['ok'] and tout['error'] == 'wait-timeout', tout
slp = res['超睡结果']
assert not slp['ok'] and slp['error'] == 'sleep-too-long', slp
print(f"S2 probe main steps=18 treeVersion={main['treeVersion']} diff_ops={len(main['diff']['ops'])}")
PYEOF
    echo "FAIL S2 probe assertions"; cat "$TMP/hui-s2.out"; exit 1; }
echo "PASS semantic action dispatch probe (S2)"
# 语义桥 S3 调试传输 + 正式零注入 (2026-12-23):
# abstract namespace LocalServerSocket (hui-bridge-
# <包名>, adb forward localabstract) + JSON Lines
# 协议 (hello/snapshot/program, 纯 .t 解析/分发);
# --debug-bridge 显式旗标注入登记 (隐含 debuggable),
# 默认/正式包桥传输+执行器整段裁剪字节断言全 0,
# 无障碍帧作产品功能双载体保留。源码针旧树必 FAIL
# (无 桥传输.t/--debug-bridge/窗口就绪钩子)。
for needle in "类 HUI桥协议" "类 HUI桥解析器" "类 HUI调试桥" \
    "measureFrames" "layoutDiagnostics" "frameStats" \
    "LocalServerSocket" "hui-bridge-" "bad-request" \
    "unknown-type" "unauthorized" "SecureRandom" \
    "hui bridge token="; do
    grep -q "$needle" stdlib-t-hui/桥传输.t || {
        echo "FAIL bridge transport missing $needle (S3)"; exit 1; }
done
for needle in "类 HUI语义检查" "类 HUI渲染统计" "方法 帧统计JSON" \
    "方法 布局诊断JSON" "方法 检查JSON"; do
    grep -q "$needle" stdlib-t-hui/语义.t || {
        echo "FAIL inspect missing $needle"; exit 1; }
done
grep -q -- "--debug-bridge" src/aster.cpp || {
    echo "FAIL compiler --debug-bridge flag missing (S3)"; exit 1; }
grep -q "类 HUI窗口就绪钩子" stdlib-t-hui/平台桥.t || {
    echo "FAIL window-ready hook missing (S3)"; exit 1; }
grep -q "deadline-exceeded" stdlib-t-hui/语义.t || {
    echo "FAIL executor deadline missing (S3)"; exit 1; }
echo "PASS semantic bridge transport source needles (S3)"
# 无头协议探针: 请求行直喂 HUI桥协议.处理请求
# (hello/snapshot/program/stale/deadline/bad-json/
# unknown-type), 响应 JSON python 独立对账。
cat >"$TMP/hui-s3.t" <<'TEOF'
包名 探针.桥协议

类 探针场景 : HUI语义场景
	变量 时钟 : 整数 = 1000
	变量 窗口 : 启动窗口?
	方法 取根() : 组件基类
		变量 窗口引用 : 启动窗口 = 窗口
		返回 窗口引用.取根布局()
	结束 方法
	方法 取浮层() : 组件基类
		变量 窗口引用 : 启动窗口 = 窗口
		返回 窗口引用.取浮层()
	结束 方法
	方法 重排布()
		变量 窗口引用 : 启动窗口 = 窗口
		变量 根 : 组件基类 = 窗口引用.取根布局()
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
	结束 方法
	方法 现在毫秒() : 整数
		返回 时钟
	结束 方法
	方法 等待(毫秒 : 整数)
		时钟 = 时钟 + 毫秒
	结束 方法
结束 类

类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[s3.root]]}, 根布局=真)
	变量 主布局 : 纵向布局
	@组件配置({文本=[[就绪]], 字号=14, 标识=[[s3.status]]}, 父布局=主布局)
	变量 状态文本 : 文本组件
	@组件配置({标签=[[姓名]], 文本=[[结绳]], 标识=[[s3.name]]}, 父布局=主布局)
	变量 姓名输入 : 输入框
	@组件配置({文本=[[深色模式]], 标识=[[s3.dark]]}, 父布局=主布局)
	变量 深色开关 : 开关组件
	事件 姓名输入:文本改变()
		状态文本.文本 = [[姓名：]] + 姓名输入.文本
	结束 事件
	事件 深色开关:选中改变()
		如果 深色开关.选中 则
			状态文本.文本 = [[深色模式：开]]
		否则
			状态文本.文本 = [[深色模式：关]]
		结束 如果
	结束 事件
结束 类

类 启动类
	@静态
	方法 启动方法() : 整数
		变量 窗口 : 启动窗口 = 创建 启动窗口
		变量 场景 : 探针场景 = 创建 探针场景
		场景.窗口 = 窗口
		场景.密度 = 2.625
		场景.宽dp = 411.0
		场景.高dp = 914.0
		变量 执行器 : HUI语义执行器 = 创建 HUI语义执行器
		执行器.场景 = 场景
		HUI调试桥.设置令牌([[probe-token-0123456789abcdef]])
		控制台.输出行([[notoken=]] + HUI桥协议.处理请求(执行器, [[{"type":"snapshot"}]]))
		控制台.输出行([[wrongtoken=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"wrong","steps":[{"op":"tap","selector":{"identifier":"s3.dark"}}]}]]))
		控制台.输出行([[hello=]] + HUI桥协议.处理请求(执行器, [[{"type":"hello","token":"probe-token-0123456789abcdef"}]]))
		控制台.输出行([[snapshot=]] + HUI桥协议.处理请求(执行器, [[{"type":"snapshot","token":"probe-token-0123456789abcdef"}]]))
		控制台.输出行([[program=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"p1","baseVersion":0,"deadlineMs":30000,"steps":[{"op":"setText","selector":{"identifier":"s3.name"},"text":"李四"},{"op":"assertText","selector":{"identifier":"s3.status"},"text":"姓名：李四"},{"op":"tap","selector":{"identifier":"s3.dark"}},{"op":"assertNode","selector":{"label":"深色模式：开","role":"text"}},{"op":"assertText","selector":{"identifier":"s3.status"},"text":"深色模式：开"},{"op":"snapshot"}]}]]))
		控制台.输出行([[stale=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"p2","baseVersion":9999,"steps":[{"op":"tap","selector":{"identifier":"s3.dark"}}]}]]))
		控制台.输出行([[deadline=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"p3","deadlineMs":50,"steps":[{"op":"sleep","ms":100},{"op":"tap","selector":{"identifier":"s3.dark"}}]}]]))
		控制台.输出行([[badjson=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"probe-token-0123456789abcdef","steps":[{"op":"tap",}]}]]))
		控制台.输出行([[unknown=]] + HUI桥协议.处理请求(执行器, [[{"type":"launch","token":"probe-token-0123456789abcdef"}]]))
		HUI渲染统计.设置启用(真)
		HUI渲染统计.清空()
		变量 帧序 : 整数 = 0
		循环(帧序 < 20)
			HUI渲染统计.记录帧(1000 + 帧序 * 16, 800, 2400, 900, 300, 1)
			帧序 = 帧序 + 1
		结束 循环
		控制台.输出行([[inspect=]] + HUI桥协议.处理请求(执行器, [[{"type":"inspect","token":"probe-token-0123456789abcdef"}]]))
		控制台.输出行([[measure=]] + HUI桥协议.处理请求(执行器, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"p4","steps":[{"op":"inspect"},{"op":"measureFrames","ms":100}]}]]))
		控制台.输出行([[S3探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/桥传输.t stdlib-t-hui/图标.t "$TMP/hui-s3.t" \
    -o "$TMP/hui-s3" >"$TMP/hui-s3.build.log" 2>&1 || {
    echo "FAIL S3 probe build"; tail -5 "$TMP/hui-s3.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-s3" >"$TMP/hui-s3.out" 2>&1 || {
    echo "FAIL S3 probe run"; cat "$TMP/hui-s3.out"; exit 1; }
python3 - "$TMP/hui-s3.out" <<'PYEOF' || {
import json, sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8'):
    if '=' in line:
        k, v = line.strip().split('=', 1); kv[k] = v
assert kv.get('S3探针') == '通过', kv
for k in ('notoken', 'wrongtoken'):
    r = json.loads(kv[k])
    assert r['type'] == 'error' and r['error'] == 'unauthorized', r
    assert 'snapshot' not in r and 's3.dark' not in kv[k], kv[k]
hello = json.loads(kv['hello'])
assert hello['type'] == 'hello' and hello['protocol'] == 1, hello
assert 'tap' in hello['ops'] and 'setText' in hello['ops'], hello
snap = json.loads(kv['snapshot'])
ids = [n['identifier'] for n in snap['snapshot']['nodes']]
assert 's3.dark' in ids and 's3.name' in ids, ids
prog = json.loads(kv['program'])
assert prog['type'] == 'result' and prog['programId'] == 'p1', prog
assert prog['result']['ok'] and len(prog['result']['steps']) == 6, prog['result']
vias = [s['via'] for s in prog['result']['steps']]
assert vias == ['semantic', 'assert', 'semantic', 'assert',
                'assert', 'snapshot'], vias
stale = json.loads(kv['stale'])['result']
assert not stale['ok'] and stale['error'] == 'stale-version', stale
assert stale['steps'] == [] and 'snapshot' in stale, stale
dead = json.loads(kv['deadline'])['result']
assert not dead['ok'] and dead['error'] == 'deadline-exceeded', dead
assert dead['failedStep'] == 1 and len(dead['steps']) == 1, dead
bad = json.loads(kv['badjson'])
assert bad['type'] == 'error' and bad['error'] == 'bad-request', bad
unk = json.loads(kv['unknown'])
assert unk['type'] == 'error' and unk['error'] == 'unknown-type', unk
assert 'inspect' in hello['capabilities'] and 'measureFrames' in hello['ops'], hello
assert snap['rendering']['carrier'] == 'headless', snap['rendering']
insp = json.loads(kv['inspect'])
assert insp['type'] == 'inspect', insp
ins = insp['inspect']
assert ins['rendering']['carrier'] == 'headless' and ins['rendering']['density'] == 2.625, ins['rendering']
assert 'insetsDp' in ins['rendering'] and 'measureCache' in ins['rendering'], ins['rendering']
assert ins['layout']['nodeCount'] == len(ins['snapshot']['nodes']) > 0, ins['layout']
assert 'warnings' in ins['layout'] and 'smallTouchTarget' in ins['layout'], ins['layout']
perf = ins['performance']
assert perf['enabled'] and perf['frames'] == 20 and perf['fps'] > 55, perf
assert perf['intervalMs']['median'] == 16 and perf['drawMs']['median'] == 2.4, perf
assert perf['presentMeasured'] and perf['verdict'] == 'smooth-60', perf
meas = json.loads(kv['measure'])['result']
assert meas['ok'] and meas['steps'][0]['via'] == 'inspect', meas
assert 'layout' in meas['steps'][0]['detail']['inspect'], meas
assert meas['steps'][1]['via'] == 'measure', meas
assert 'frameStats' in meas['steps'][1]['detail'], meas
print(f"S3 probe program steps=6 treeVersion={prog['result']['treeVersion']}")
PYEOF
    echo "FAIL S3 probe assertions"; cat "$TMP/hui-s3.out"; exit 1; }
echo "PASS semantic bridge protocol probe (S3)"
# 正式零注入字节断言: 设置页正式包 (build_verify
# 已建) DEX+native 桥字样全 0; 无障碍帧保留。
python3 - "$TMP/settings-activity.apk" \
    "$TMP/settings-native.apk" <<'PYEOF' || {
import sys, zipfile
needles = [b'hui-bridge', b'LocalServerSocket', b'huiBridge',
           b'bad-request', b'unknown-type', b'programId',
           b'deadline-exceeded', b'stale-version',
           b'unauthorized', b'hb token', b'SecureRandom',
           b'inspect', b'measureFrames', b'frameStats',
           b'capabilities', b'layoutDiagnostics',
           b'hui bridge program frames',
           'HUI调试桥'.encode(), '桥传输'.encode()]
for path in sys.argv[1:]:
    with zipfile.ZipFile(path) as z:
        dex = z.read('classes.dex')
        so = z.read('lib/arm64-v8a/libp1.so')
    for n in needles:
        assert dex.count(n) == 0 and so.count(n) == 0, (path, n)
    assert dex.count(b'huiSemValues') >= 1, path
print('S3 formal zero-injection needles=0 both carriers, a11y kept')
PYEOF
    echo "FAIL S3 formal zero-injection"; exit 1; }
echo "PASS semantic bridge formal zero-injection (S3)"
# 调试包: --debug-bridge 设置页双载体构建+校验,
# 传输/协议针在场, manifest debuggable, 绳包占位零。
for carrier in activity native; do
    "$BIN" build-t-apk --carrier "$carrier" --debug-bridge \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.hui_p1 --label p1 --so-name p1 \
        $STD $HUI examples/hui-settings/main.t \
        -o "$TMP/settings-bridge-$carrier.apk" \
        >"$TMP/settings-bridge-$carrier.log" 2>&1 || {
        echo "FAIL S3 settings bridge $carrier build"
        tail -5 "$TMP/settings-bridge-$carrier.log"; exit 1; }
    "$BIN" verify-t-apk "$TMP/settings-bridge-$carrier.apk" \
        >/dev/null 2>&1 || {
        echo "FAIL S3 settings bridge $carrier verify"; exit 1; }
    if grep "stdlib-t-hui/.*placeholder lowered" \
            "$TMP/settings-bridge-$carrier.log" | \
            grep -qv "组件基类\[64\]"; then
        echo "FAIL S3 settings bridge $carrier rope placeholder"
        exit 1
    fi
    echo "PASS S3 settings bridge $carrier $(wc -c <"$TMP/settings-bridge-$carrier.apk") B (formal $(wc -c <"$TMP/settings-$carrier.apk") B)"
done
python3 - "$TMP/settings-bridge-activity.apk" \
    "$TMP/settings-bridge-native.apk" <<'PYEOF' || {
import sys, zipfile
for path in sys.argv[1:]:
    with zipfile.ZipFile(path) as z:
        dex = z.read('classes.dex')
        so = z.read('lib/arm64-v8a/libp1.so')
        man = z.read('AndroidManifest.xml')
    assert dex.count(b'hui-bridge') >= 1, path
    assert dex.count(b'LocalServerSocket') >= 1, path
    assert dex.count(b'hui bridge program frames=') >= 1, path
    assert so.count(b'programId') >= 1, path
    assert so.count(b'deadline-exceeded') >= 1, path
    assert man.count(b'debuggable') >= 1, path
print('S3 bridge package needles present both carriers')
PYEOF
    echo "FAIL S3 bridge package needles"; exit 1; }
echo "PASS semantic bridge debug package needles (S3)"
# --debug-bridge 非 HUI 程序具名 fail-closed。
cat >"$TMP/hui-nobridge.t" <<'TEOF'
包名 探针.无桥
类 启动类
	@静态
	方法 启动方法() : 整数
		返回 0
	结束 方法
结束 类
TEOF
if "$BIN" build-t-apk --carrier activity --debug-bridge \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.nobridge --label x --so-name p1 \
        $STD "$TMP/hui-nobridge.t" \
        -o "$TMP/nobridge.apk" >"$TMP/nobridge.log" 2>&1; then
    echo "FAIL S3 debug-bridge without HUI accepted"; exit 1
fi
grep -q "HUI调试桥" "$TMP/nobridge.log" || {
    echo "FAIL S3 debug-bridge missing piece not named"
    cat "$TMP/nobridge.log"; exit 1; }
echo "PASS semantic bridge flag fail-closed named (S3)"
# 语义桥 S5 判定接入与技能沉淀 (2026-12-24): 设置页
# 双跑对照资产 (tools/hui-semantic-judge/: 共享断言集/
# 技能样本/判定脚本/视频管线) + identifier 硬定位补齐
# (合成子项派生标识 父#索引、选项浮层 父.options#索引、
# 页签头子项、示例对话框/提示条实例标识)。旧树无
# tools/hui-semantic-judge 且三处源码针计数 0, 必 FAIL。
grep -q "子节点.标识 = 节点.标识" stdlib-t-hui/语义.t || {
    echo "FAIL synthetic child derived identifier missing (S5)"; exit 1; }
grep -q "浮层.语义标识 = 语义标识 + \[\[.options\]\]" stdlib-t-hui/输入.t || {
    echo "FAIL options overlay derived identifier missing (S5)"; exit 1; }
grep -q "settings.dialog\]\]" examples/hui-settings/main.t || {
    echo "FAIL settings dialog identifier missing (S5)"; exit 1; }
grep -q "settings.snackbar\]\]" examples/hui-settings/main.t || {
    echo "FAIL settings snackbar identifier missing (S5)"; exit 1; }
# device104: 同步执行等待须推进动画时钟 (旧树场景
# 无等待覆写, waitGone 对退出动画空转超时必 FAIL)。
grep -q "HUI动画时钟.推进(毫秒 : 小数)" stdlib-t-hui/平台桥.t || {
    echo "FAIL semantic wait animation advance missing (device104)"; exit 1; }
# device104b: scrcpy session 包 (flags/宽/高) 须先消费,
# 误作帧头 size=H 致实录整轮只剩 1 包 (旧脚本无此针必 FAIL)。
grep -q "SESSION.*0x80000000\|flags != 0x80000000" \
    tools/hui-semantic-judge/vd-settings-104.py || {
    echo "FAIL scrcpy session packet handling missing (device104b)"; exit 1; }
# device105: token 鉴权结果须打印且进 all_pass 门 (旧脚本
# 算了 auth 却不打印不设门, meta PASS 证明不了鉴权, 必 FAIL)。
grep -q '"AUTH", tag, out\["auth_no_token"\]' \
    tools/hui-semantic-judge/vd-settings-104.py || {
    echo "FAIL bridge auth verdict not printed/gated (device105)"; exit 1; }
# device106 TalkBack: 滑杆须有语义标签来源 (旧示例无
# 语义标签, TalkBack 只读数值无名, 必 FAIL); 判定脚本
# 须恢复无障碍 secure 设置并核实。
grep -q "语义标签=\[\[音量\]\]" examples/hui-settings/main.t || {
    echo "FAIL slider semantic label source missing (device106)"; exit 1; }
grep -q "A11Y_RESTORED" \
    tools/hui-semantic-judge/vd-talkback-106.py || {
    echo "FAIL talkback judge restore check missing (device106)"; exit 1; }
python3 - <<'PYEOF' || {
import ast, hashlib, json, re
base = "tools/hui-semantic-judge/"
skill = json.load(open(base + "skills/hui-settings-full.skill.json",
                       encoding="utf-8"))
assertions = json.load(open(base + "assertions.json",
                            encoding="utf-8"))
vd = open(base + "vd-settings-104.py", encoding="utf-8").read()
tree = ast.parse(vd)
legacy_keys = None
for node in tree.body:
    if isinstance(node, ast.Assign) and getattr(
            node.targets[0], "id", "") == "LEGACY_KEYS":
        legacy_keys = {k.value for k in node.value.keys}
skill_ids = [g["id"] for g in skill["groups"]]
assert_ids = [a["id"] for a in assertions["assertions"]]
assert skill_ids == assert_ids, (skill_ids, assert_ids)
assert legacy_keys == set(assert_ids), legacy_keys
src = open("examples/hui-settings/main.t", encoding="utf-8").read()
example_ids = set(re.findall(r"标识=\[\[(settings\.[a-z.-]+)\]\]", src))
example_ids |= set(re.findall(r"语义标识 = \[\[(settings\.[a-z.-]+)\]\]", src))
def base_id(ident):
    ident = re.sub(r"#\d+$", "", ident)
    ident = re.sub(r"\.options$", "", ident)
    return ident
used = []
for g in skill["groups"]:
    for st in g["steps"]:
        sel = st.get("selector") or {}
        assert set(sel) == {"identifier"}, (g["id"], sel)
        used.append(sel["identifier"])
for ident in used:
    assert base_id(ident) in example_ids, ident
fp = skill["fingerprint"]["identifiers"]
assert set(fp) <= example_ids, set(fp) - example_ids
digest = hashlib.sha256(
    "\n".join(sorted(fp)).encode()).hexdigest()
assert digest == skill["fingerprint"]["sha256"]
assert skill["successCriteria"] and skill["params"]
print("S5 skill/assertions/legacy consistent groups=%d "
      "steps=%d identifiers=%d fingerprint=%d"
      % (len(skill_ids), len(used), len(set(used)), len(fp)))
PYEOF
    echo "FAIL S5 skill/assertion consistency"; exit 1; }
echo "PASS semantic judge skill + dual-run assertion set (S5)"
# S5 无头行为探针: 由技能 JSON 生成 .t 程序, 设置页
# 示例全序列分组执行 (与判定脚本同分组口径), 18 组
# 全过、via 无 touch、指纹标识全在首帧、密码脱敏。
python3 - "$TMP/hui-s5.t" <<'PYEOF' || {
import json, sys
skill = json.load(open(
    "tools/hui-semantic-judge/skills/"
    "hui-settings-full.skill.json", encoding="utf-8"))
params = {k: v["default"] for k, v in skill["params"].items()}
def subst(s):
    for k, v in params.items():
        s = s.replace("{{" + k + "}}", v)
    return s
out = ["包名 探针.S5设置页", """
类 探针场景 : HUI语义场景
\t变量 窗口 : 启动窗口?
\t方法 取根() : 组件基类
\t\t变量 窗口引用 : 启动窗口 = 窗口
\t\t返回 窗口引用.取根布局()
\t结束 方法
\t方法 取浮层() : 组件基类
\t\t变量 窗口引用 : 启动窗口 = 窗口
\t\t返回 窗口引用.取浮层()
\t结束 方法
\t方法 重排布()
\t\t变量 窗口引用 : 启动窗口 = 窗口
\t\t变量 根 : 组件基类 = 窗口引用.取根布局()
\t\t根.测量(411.0, 914.0)
\t\t根.排布(0.0, 0.0, 411.0, 914.0)
\t\t变量 浮层 : 组件基类 = 窗口引用.取浮层()
\t\t如果 浮层 != 空 则
\t\t\t浮层.测量(411.0, 914.0)
\t\t\t浮层.排布(0.0, 0.0, 411.0, 914.0)
\t\t结束 如果
\t结束 方法
结束 类

类 启动类
\t@静态
\t方法 启动方法() : 整数
\t\t变量 窗口 : 启动窗口 = 创建 启动窗口
\t\t变量 场景 : 探针场景 = 创建 探针场景
\t\t场景.窗口 = 窗口
\t\t场景.密度 = 2.625
\t\t场景.宽dp = 411.0
\t\t场景.高dp = 914.0
\t\t变量 执行器 : HUI语义执行器 = 创建 HUI语义执行器
\t\t执行器.场景 = 场景
\t\tHUI调试桥.设置令牌([[probe-token-0123456789abcdef]])
\t\t控制台.输出行([[SNAP0=]] + HUI桥协议.处理请求(执行器, [[{"type":"snapshot","token":"probe-token-0123456789abcdef"}]]))"""]
for gi, g in enumerate(skill["groups"]):
    out.append("\t\t变量 表%d : HUI语义指令[%d]"
               % (gi, len(g["steps"])))
    for i, st in enumerate(g["steps"]):
        sel = ("HUI语义指令集.按标识([[%s]])"
               % st["selector"]["identifier"])
        op = st["op"]
        if op == "tap":
            expr = "HUI语义指令集.点按(%s)" % sel
        elif op == "setText":
            expr = "HUI语义指令集.设文本(%s, [[%s]])" % (
                sel, subst(st["text"]))
        elif op == "assertText":
            expr = "HUI语义指令集.断言文本(%s, [[%s]])" % (
                sel, subst(st["text"]))
        elif op == "assertNode":
            expr = "HUI语义指令集.断言节点(%s)" % sel
        elif op == "waitNode":
            expr = "HUI语义指令集.等待节点(%s, %d)" % (
                sel, st.get("timeoutMs", 3000))
        elif op == "waitGone":
            expr = "HUI语义指令集.等待消失(%s, %d)" % (
                sel, st.get("timeoutMs", 3000))
        elif op == "scroll":
            expr = "HUI语义指令集.滚动(%s, [[%s]])" % (
                sel, st["delta"])
        else:
            raise ValueError(op)
        out.append("\t\t表%d[%d] = %s" % (gi, i, expr))
    out.append("\t\t变量 结果%d : HUI语义结果 = "
               "执行器.执行(表%d, 0)" % (gi, gi))
    out.append("\t\t控制台.输出行([[%s=]] + 结果%d.结果JSON())"
               % (g["id"], gi))
out.append("\t\t控制台.输出行([[SNAP1=]] + "
           "HUI桥协议.处理请求(执行器, "
           "[[{\"type\":\"snapshot\",\"token\":\"probe-token-0123456789abcdef\"}]]))")
out.append("\t\t控制台.输出行([[S5探针=完成]])")
out.append("\t\t返回 0\n\t结束 方法\n结束 类")
open(sys.argv[1], "w", encoding="utf-8").write(
    "\n".join(out) + "\n")
PYEOF
    echo "FAIL S5 probe generation"; exit 1; }
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/桥传输.t stdlib-t-hui/图标.t stdlib-t-hui/图片.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t \
    examples/hui-settings/main.t "$TMP/hui-s5.t" \
    -o "$TMP/hui-s5" >"$TMP/hui-s5.build.log" 2>&1 || {
    echo "FAIL S5 probe build"; tail -5 "$TMP/hui-s5.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-s5" >"$TMP/hui-s5.out" 2>&1 || {
    echo "FAIL S5 probe run"; cat "$TMP/hui-s5.out"; exit 1; }
python3 - "$TMP/hui-s5.out" <<'PYEOF' || {
import json, sys
skill = json.load(open(
    "tools/hui-semantic-judge/skills/"
    "hui-settings-full.skill.json", encoding="utf-8"))
groups, snaps = {}, {}
for line in open(sys.argv[1], encoding="utf-8"):
    line = line.strip()
    if "=" not in line:
        continue
    k, v = line.split("=", 1)
    if k.startswith("SNAP"):
        snaps[k] = json.loads(v)["snapshot"]
    elif v.startswith("{"):
        groups[k] = json.loads(v)
assert [g["id"] for g in skill["groups"]] == list(groups), \
    list(groups)
for gid, r in groups.items():
    assert r["ok"], (gid, r)
    vias = [s["via"] for s in r["steps"]]
    assert "touch" not in vias, (gid, vias)
ids0 = {n["identifier"] for n in snaps["SNAP0"]["nodes"]
        if n["identifier"]}
missing = [i for i in skill["fingerprint"]["identifiers"]
           if i not in ids0]
assert not missing, missing
nodes1 = {n["identifier"]: n for n in snaps["SNAP1"]["nodes"]
          if n["identifier"]}
assert nodes1["settings.status"]["label"] == "底栏索引：1"
pw = nodes1["settings.password"]
assert pw["value"] == "" and "password" in pw["state"], pw
print("S5 probe groups=%d fingerprint=%d final=%s"
      % (len(groups), len(ids0),
         nodes1["settings.status"]["label"]))
PYEOF
    echo "FAIL S5 probe assertions"; cat "$TMP/hui-s5.out"; exit 1; }
echo "PASS semantic settings full-sequence probe (S5)"
# S5 视频管线自测 (SB B1): 合成帧+合成 h264 跑通
# 语义回放/实录双 mp4 (含字幕轨) + 保留策略; 无真机
# 样本时为合成自测, 不冒充实录。ffmpeg 为判定侧工具。
if command -v ffmpeg >/dev/null 2>&1 && \
   command -v ffprobe >/dev/null 2>&1; then
    python3 tools/hui-semantic-judge/semantic_replay.py \
        --selftest >"$TMP/hui-s5-video.log" 2>&1 || {
        echo "FAIL S5 video pipeline selftest"
        cat "$TMP/hui-s5-video.log"; exit 1; }
    cat "$TMP/hui-s5-video.log"
    echo "PASS semantic replay/record video pipeline (S5)"
else
    echo "SKIP S5 video pipeline selftest (no ffmpeg/ffprobe)"
fi
# 视频判据 session 包过滤 (2026-12-24, 四项第四项
# device109 备包): 中途 session 包 (载体切换/尺寸变化
# 再发) 旧 record_thread 只消费流首一个, 中途包被当
# 帧头解析产垃圾 pts (device108 frames.jsonl 3 行
# ~2^61)。合成流含流首+中途 2 个 session 包 + config
# 包: 旧解析必产垃圾/失步 (FAIL 腿), 新解析 packets
# 恰为 config+帧、pts 单调、session 跳过计数 3。
python3 - <<'PYEOF109' || {
import importlib.util, struct
spec = importlib.util.spec_from_file_location(
    "vd107", "tools/hui-semantic-judge/vd-settings-107.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
BASE = 10**12  # uptime-based pts_us, >> 2^32
def session(w=1080, h=2400):
    return struct.pack(">III", 0x80000000, w, h)
def frame(pts, payload, config=False, key=False):
    v = pts | (1 << 63 if config else 0) \
        | (1 << 62 if key else 0)
    return struct.pack(">QI", v, len(payload)) + payload
stream = b"\x00" + b"d" * 64 + b"h264" + session()
stream += frame(BASE, b"c" * 20, config=True)
for i in range(10):
    if i in (3, 7):
        stream += session()
    stream += frame(BASE + i * 8333, bytes([i]) * 30,
                    key=(i == 0))
class FakeSock:
    def __init__(self, data): self.data = data
    def recv(self, n):
        out, self.data = self.data[:n], self.data[n:]
        return out
# old parse: head session consumed, loop treats mid
# session as frame header (size=height=2400, eats stream)
old = stream[69 + 12:]
old_pkts = []
while len(old) >= 12:
    pts, size = struct.unpack(">QI", old[:12])
    old = old[12:]
    if len(old) < size:
        old_pkts.append((pts, size, len(old)))
        break
    old_pkts.append((pts, size, size))
    old = old[size:]
old_clean = [p for p in old_pkts
             if not (p[0] >> 63)
             and BASE <= (p[0] & ((1 << 62) - 1))
             < BASE + 10 * 8333]
assert len(old_clean) < 10, ("old parse must fail", old_pkts)
m.record_thread(FakeSock(stream))
pts = [p[1] for p in m.packets]
assert len(m.packets) == 11, m.packets  # config + 10
assert pts[0] >> 63, "config packet eaten as session"
assert [p & ((1 << 62) - 1) for p in pts[1:]] == \
    [BASE + i * 8333 for i in range(10)], pts
assert len(m.session_packets) == 3, m.session_packets
print("session-packet filter: old clean frames %d/10 "
      "(garbage/desync), new packets=11 sessions=3"
      % len(old_clean))
PYEOF109
    echo "FAIL session packet mid-stream filter"; exit 1; }
echo "PASS scrcpy session packet mid-stream filter (device109)"
# 帧驱动续行 (2026-12-24, 四项第三项): 执行器状态
# 机 开始执行/推进一帧 + 协议分步面 开始处理请求/
# 推进请求一帧 + 传输层 postDelayed 逐帧续投 + 完成
# 帧日志。旧树无状态类/分步面/postDelayed 续投/帧
# 日志/判定脚本, 源码针必 FAIL; 行为靠无头分步探针
# (手动时钟逐帧喂入: sleep 跨多帧让出、wait 超时帧
# 数、hello 即时完成), 同步口径 S2/S3/S5 探针原样
# 守 (deadline sleep100 步间检查仍触发)。
for needle in "类 HUI语义执行状态" "方法 开始执行" \
    "方法 推进一帧" "方法 推进等待步" "方法 推进睡眠步"; do
    grep -q "$needle" stdlib-t-hui/语义.t || {
        echo "FAIL frame executor missing $needle"; exit 1; }
done
for needle in "类 HUI桥请求状态" "方法 开始处理请求" \
    "方法 推进请求一帧" "静态开始处理请求行" \
    "静态推进请求一帧" "postDelayed(this, 16)" \
    "hui bridge program frames=" "窗口.取密度()"; do
    grep -q "$needle" stdlib-t-hui/桥传输.t || {
        echo "FAIL frame transport missing $needle"; exit 1; }
done
grep -q "FRAME_OK" tools/hui-semantic-judge/vd-settings-107.py || {
    echo "FAIL frame judge gate missing (device107)"; exit 1; }
# device107b: 原生取当前毫秒不得回上次触摸时间 (冻结
# 时钟使 sleep/wait 超时永不到期), 双载体 SystemClock。
if grep -A3 "方法 取当前毫秒" stdlib-t-hui/平台桥.t | \
    grep -q "原生触摸时间"; then
    echo "FAIL frame clock frozen touch time (device107b)"; exit 1
fi
# device107c: 原生语义 bounds 与渲染偏移 (内容本地
# dp 未叠状态栏偏移, 语义中心点按低约 87px 落空);
# 帧/场景带内容偏移, JSON bounds 报屏幕坐标, 窗口
# 按载体填偏移与无障碍同源。旧树无偏移字段必 FAIL。
for needle in "变量 偏移左px" "contentOffset" \
    "场景.偏移左px, 场景.偏移上px"; do
    grep -q "$needle" stdlib-t-hui/语义.t || {
        echo "FAIL bounds offset missing $needle (device107c)"; exit 1; }
done
grep -q "场景.偏移上px = 有效内容上()" stdlib-t-hui/平台桥.t || {
    echo "FAIL bounds offset native fill missing (device107c)"; exit 1; }
grep -q "场景.偏移上px = HUI安卓宿主.取状态栏偏移px()" \
    stdlib-t-hui/平台桥.t || {
    echo "FAIL bounds offset activity fill missing (device107c)"; exit 1; }
echo "PASS semantic bridge frame-drive source needles"
cat >"$TMP/hui-frame.t" <<'TEOF'
包名 探针.帧驱动

类 探针场景 : HUI语义场景
	变量 时钟 : 整数 = 1000
	变量 窗口 : 启动窗口?
	方法 取根() : 组件基类
		变量 窗口引用 : 启动窗口 = 窗口
		返回 窗口引用.取根布局()
	结束 方法
	方法 取浮层() : 组件基类
		变量 窗口引用 : 启动窗口 = 窗口
		返回 窗口引用.取浮层()
	结束 方法
	方法 重排布()
		变量 窗口引用 : 启动窗口 = 窗口
		变量 根 : 组件基类 = 窗口引用.取根布局()
		根.测量(411.0, 914.0)
		根.排布(0.0, 0.0, 411.0, 914.0)
	结束 方法
	方法 现在毫秒() : 整数
		返回 时钟
	结束 方法
	方法 等待(毫秒 : 整数)
		时钟 = 时钟 + 毫秒
	结束 方法
结束 类

类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[frame.root]]}, 根布局=真)
	变量 主布局 : 纵向布局
	@组件配置({文本=[[就绪]], 字号=14, 标识=[[frame.status]]}, 父布局=主布局)
	变量 状态文本 : 文本组件
	@组件配置({文本=[[深色模式]], 标识=[[frame.dark]]}, 父布局=主布局)
	变量 深色开关 : 开关组件
	事件 深色开关:选中改变()
		如果 深色开关.选中 则
			状态文本.文本 = [[深色模式：开]]
		否则
			状态文本.文本 = [[深色模式：关]]
		结束 如果
	结束 事件
结束 类

类 启动类
	@静态
	方法 逐帧(执行器 : HUI语义执行器, 场景 : 探针场景, 请求行 : 文本, 名 : 文本)
		变量 状态 : HUI桥请求状态 = HUI桥协议.开始处理请求(执行器, 请求行)
		如果 状态.已完成 则
			控制台.输出行(名 + [[BeginDone=1]])
		否则
			控制台.输出行(名 + [[BeginDone=0]])
		结束 如果
		变量 帧数 : 整数 = 0
		变量 响应 : 文本 = [[]]
		如果 状态.已完成 则
			响应 = 状态.响应行
		结束 如果
		循环(HUI文本.是否为空(响应) 且 帧数 < 200)
			场景.时钟 = 场景.时钟 + 16
			响应 = HUI桥协议.推进请求一帧(状态)
			帧数 = 帧数 + 1
		结束 循环
		控制台.输出行(名 + [[Frames=]] + 帧数.到文本())
		控制台.输出行(名 + [[Result=]] + 响应)
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 窗口 : 启动窗口 = 创建 启动窗口
		变量 场景 : 探针场景 = 创建 探针场景
		场景.窗口 = 窗口
		场景.密度 = 2.625
		场景.宽dp = 411.0
		场景.高dp = 914.0
		变量 执行器 : HUI语义执行器 = 创建 HUI语义执行器
		执行器.场景 = 场景
		HUI调试桥.设置令牌([[probe-token-0123456789abcdef]])
		逐帧(执行器, 场景, [[{"type":"snapshot","token":"probe-token-0123456789abcdef"}]], [[snap0]])
		场景.偏移上px = 87
		逐帧(执行器, 场景, [[{"type":"snapshot","token":"probe-token-0123456789abcdef"}]], [[snap87]])
		场景.偏移上px = 0
		逐帧(执行器, 场景, [[{"type":"hello","token":"probe-token-0123456789abcdef"}]], [[hello]])
		逐帧(执行器, 场景, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"f1","deadlineMs":30000,"steps":[{"op":"sleep","ms":300},{"op":"tap","selector":{"identifier":"frame.dark"}},{"op":"assertText","selector":{"identifier":"frame.status"},"text":"深色模式：开"}]}]], [[sleep]])
		逐帧(执行器, 场景, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"f2","steps":[{"op":"waitNode","selector":{"identifier":"frame.missing"},"timeoutMs":200}]}]], [[waitTimeout]])
		逐帧(执行器, 场景, [[{"type":"program","token":"probe-token-0123456789abcdef","programId":"f3","steps":[{"op":"tap","selector":{"identifier":"frame.dark"}},{"op":"waitText","selector":{"identifier":"frame.status"},"text":"深色模式：关","timeoutMs":1000}]}]], [[waitOk]])
		控制台.输出行([[帧探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/桥传输.t stdlib-t-hui/图标.t "$TMP/hui-frame.t" \
    -o "$TMP/hui-frame" >"$TMP/hui-frame.build.log" 2>&1 || {
    echo "FAIL frame probe build"; tail -5 "$TMP/hui-frame.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-frame" >"$TMP/hui-frame.out" 2>&1 || {
    echo "FAIL frame probe run"; cat "$TMP/hui-frame.out"; exit 1; }
python3 - "$TMP/hui-frame.out" <<'PYEOF' || {
import json, sys
kv = {}
for line in open(sys.argv[1], encoding="utf-8"):
    line = line.strip()
    if "=" in line:
        k, v = line.split("=", 1)
        kv[k] = v
assert kv.get("帧探针") == "通过", kv
# hello 即时响应不走帧驱动
assert kv["helloBeginDone"] == "1" and kv["helloFrames"] == "0", kv
# sleep300 跨帧让出: 16ms/帧约 19 帧 + tap + assert
assert kv["sleepBeginDone"] == "0", kv
sf = int(kv["sleepFrames"])
assert 15 <= sf <= 30, sf
r = json.loads(kv["sleepResult"])["result"]
assert r["ok"] and len(r["steps"]) == 3, r
assert [s["via"] for s in r["steps"]] == ["sleep", "semantic", "assert"], r
# waitNode 超时逐帧检查后具名失败
wf = int(kv["waitTimeoutFrames"])
assert 10 <= wf <= 20, wf
r = json.loads(kv["waitTimeoutResult"])["result"]
assert not r["ok"] and r["error"] == "wait-timeout" \
    and r["failedStep"] == 0, r
# waitText 条件满足即收尾 (tap 帧 + wait 帧)
assert int(kv["waitOkFrames"]) == 2, kv
# device107c bounds offset: same node, offset 87px ->
# bounds top +87 exactly, visibleBoundsDp top +87/2.625
def snap_node(key):
    snap = json.loads(kv[key])["snapshot"]
    node = [n for n in snap["nodes"]
            if n.get("identifier") == "frame.dark"][0]
    return snap, node
snap0, node0 = snap_node("snap0Result")
snap87, node87 = snap_node("snap87Result")
assert snap0["contentOffset"] == [0, 0], snap0
assert snap87["contentOffset"] == [0, 87], snap87
assert node87["bounds"][1] - node0["bounds"][1] == 87, (node0, node87)
assert node87["bounds"][0] == node0["bounds"][0], (node0, node87)
dv = node87["visibleBoundsDp"][1] - node0["visibleBoundsDp"][1]
assert abs(dv - 87 / 2.625) < 0.01, dv
print("bounds offset probe boundsTop +87 visibleDpTop +%.3f" % dv)
r = json.loads(kv["waitOkResult"])["result"]
assert r["ok"] and len(r["steps"]) == 2, r
print("frame probe sleepFrames=%d waitTimeoutFrames=%d "
      "waitOkFrames=2 hello immediate" % (sf, wf))
PYEOF
    echo "FAIL frame probe assertions"; cat "$TMP/hui-frame.out"; exit 1; }
echo "PASS semantic bridge frame-drive probe"
# B3 选项形态行为探针 (Linux+qemu): 模型拆拼/复制隔离/
# 禁用清理/顺序无关、浮层翻转几何/滚动钳制/语义子项。
# 旧树: 文本数组元素赋值 type mismatch 编译失败即旧
# FAIL (2026-12-22 探针 a/b/c 三形态同错), 新树 PASS。
# device84 三项偏差同源: 数组接收者成员查找剥 [] 落到
# 元素类, 文本[] 元素读被安卓基本库 文本.[] (charAt)
# 劫持, 选项全变空串 (子项标签/选中文本空、组合框点
# 选落 #0); Linux 基本库 文本无 [] 故主机探针当时绿。
# 探针内自带 [] 运算符的类复现: 旧树 表[1] 类型被劫
# 持为整数、编译失败即旧 FAIL, 新树元素值=42。
cat >"$TMP/hui-options.t" <<'TEOF'
包名 探针.选项

类 劫持盒子
	变量 值 : 整数 = 7
	@运算符重载
	方法 [](索引 : 整数) : 整数
		返回 999
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		// 数组元素读不得被元素类 [] 运算符劫持 (device84)
		变量 盒表 : 劫持盒子[] = {创建 劫持盒子, 创建 劫持盒子}
		盒表[1].值 = 42
		打印整数([[元素值]], 盒表[1].值)
		// 禁用项先于选项数组设置 (顺序无关), 重复去重
		变量 下拉 : 下拉选择 = 创建 下拉选择
		下拉.禁用项 = {1, 1, 99}
		变量 表 : 文本[] = {[[甲|乙]], [[丙]], [[丁]]}
		下拉.选项数组 = 表
		表[0] = [[被改]]
		下拉.选中索引 = 0
		控制台.输出行([[选中文本=]] + 下拉.选中文本)
		控制台.输出行([[旧读回=]] + 下拉.选项)
		变量 读回 : 文本[] = 下拉.选项数组
		读回[1] = [[被改]]
		控制台.输出行([[复制隔离=]] + 下拉.选项数组[1])
		打印整数([[禁用数]], 取数组长度(下拉.禁用项))
		下拉.选中索引 = 1
		打印整数([[禁用选中]], 下拉.选中索引)
		打印逻辑([[语义选禁用]], 下拉.处理语义动作(HUI语义动作.选定, [[1]]))
		打印逻辑([[语义选可用]], 下拉.处理语义动作(HUI语义动作.选定, [[2]]))
		下拉.处理按键(21, 0)
		打印整数([[左键跳禁用]], 下拉.选中索引)
		下拉.处理按键(22, 0)
		打印整数([[右键跳禁用]], 下拉.选中索引)
		// 旧文本形态仍可写, 空数组零长
		下拉.选项 = [[一|二]]
		控制台.输出行([[旧形态=]] + 下拉.选项数组[1])
		下拉.选项数组 = {}
		下拉.禁用项 = {}
		打印整数([[空选项长]], 取数组长度(下拉.选项数组))
		打印整数([[空禁用长]], 取数组长度(下拉.禁用项))
		// 组合框: 含竖线文本命中可用项, 禁用文本不报选中
		变量 组合 : 组合框 = 创建 组合框
		组合.选项数组 = {[[红|蓝]], [[禁用色]], [[绿色]]}
		组合.禁用项 = {1}
		组合.文本 = [[红|蓝]]
		打印整数([[组合选中]], 组合.选中索引)
		组合.文本 = [[禁用色]]
		打印整数([[组合禁用选中]], 组合.选中索引)
		打印逻辑([[组合语义选禁用]], 组合.处理语义动作(HUI语义动作.选定, [[1]]))
		组合.应用选中(2)
		控制台.输出行([[组合点绿=]] + 组合.选中文本 + [[ #]] + 组合.选中索引.到文本())
		// 浮层: 24 项底部锚点向上翻转 + 限高滚动
		变量 长表 : 文本[24]
		变量 i : 整数 = 0
		循环(i < 24)
			长表[i] = [[项]] + (100 + i).到文本()
			i = i + 1
		结束 循环
		变量 模型 : HUI选项模型 = 创建 HUI选项模型
		模型.设置选项数组(长表)
		模型.设置禁用项({0, 23})
		变量 浮层 : HUI选项浮层 = 创建 HUI选项浮层
		浮层.选项模型 = 模型
		浮层.当前索引 = 18
		浮层.高亮索引 = 18
		浮层.锚左 = 20.0
		浮层.锚上 = 800.0
		浮层.锚宽 = 371.0
		浮层.锚高 = 56.0
		浮层.排布(0.0, 0.0, 411.0, 914.0)
		打印逻辑([[底部向上]], 浮层.是否向上展开)
		打印整数([[底部列表上]], (浮层.列表上() : 整数))
		打印整数([[底部列表高]], (浮层.列表高() : 整数))
		打印整数([[最大滚动]], (浮层.最大滚动偏移() : 整数))
		浮层.设置滚动偏移(99999.0)
		打印整数([[钳制偏移]], (浮层.滚动偏移 : 整数))
		打印整数([[首可见]], 浮层.取语义子项首可见())
		打印整数([[可见数]], 浮层.取语义子项可见数量())
		打印整数([[子项总数]], 浮层.取语义子项总数())
		打印逻辑([[禁用子项可用]], 浮层.取语义子项可用(23))
		打印逻辑([[浮层语义选禁用]], 浮层.处理语义动作(HUI语义动作.选定, [[23]]))
		变量 帧 : HUI语义帧 = HUI语义桥.生成帧(浮层, 空, 1.0, 411.0, 914.0, 1000, 0, 0)
		控制台.输出行([[OPTSNAP=]] + HUI语义桥.快照JSON(帧))
		// 顶部锚点向下展开, 高度限到下方可用
		变量 顶浮层 : HUI选项浮层 = 创建 HUI选项浮层
		顶浮层.选项模型 = 模型
		顶浮层.当前索引 = 2
		顶浮层.高亮索引 = 2
		顶浮层.锚左 = 20.0
		顶浮层.锚上 = 100.0
		顶浮层.锚宽 = 371.0
		顶浮层.锚高 = 56.0
		顶浮层.排布(0.0, 0.0, 411.0, 914.0)
		打印逻辑([[顶部向上]], 顶浮层.是否向上展开)
		打印整数([[顶部列表高]], (顶浮层.列表高() : 整数))
		控制台.输出行([[选项探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-options.t" \
    -o "$TMP/hui-options" >"$TMP/hui-options.build.log" 2>&1 || {
    echo "FAIL B3 options probe build"; tail -5 "$TMP/hui-options.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-options" >"$TMP/hui-options.out" 2>&1 || {
    echo "FAIL B3 options probe run"; cat "$TMP/hui-options.out"; exit 1; }
python3 - "$TMP/hui-options.out" <<'PYEOF2' || {
import json, sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}; snap = None
for line in lines:
    if line.startswith('OPTSNAP='): snap = json.loads(line[8:])
    elif '=' in line:
        k, v = line.split('=', 1); kv[k] = v
assert kv['元素值'] == '42', kv
assert kv['选中文本'] == '甲|乙', kv
assert kv['旧读回'] == '甲|乙|丙|丁', kv
assert kv['复制隔离'] == '丙', kv
assert kv['禁用数'] == '2', kv
assert kv['禁用选中'] == '-1' and kv['语义选禁用'] == '0', kv
assert kv['语义选可用'] == '1', kv
assert kv['左键跳禁用'] == '0' and kv['右键跳禁用'] == '2', kv
assert kv['旧形态'] == '二', kv
assert kv['空选项长'] == '0' and kv['空禁用长'] == '0', kv
assert kv['组合选中'] == '0' and kv['组合禁用选中'] == '-1', kv
assert kv['组合语义选禁用'] == '0', kv
assert kv['组合点绿'] == '绿色 #2', kv
assert kv['底部向上'] == '1', kv
assert int(kv['底部列表上']) + int(kv['底部列表高']) <= 800, kv
assert int(kv['最大滚动']) > 0 and kv['钳制偏移'] == kv['最大滚动'], kv
assert int(kv['首可见']) > 0 and 0 < int(kv['可见数']) < 24, kv
assert kv['子项总数'] == '24', kv
assert kv['禁用子项可用'] == '0' and kv['浮层语义选禁用'] == '0', kv
assert kv['顶部向上'] == '0' and int(kv['顶部列表高']) == 746, kv
assert kv.get('选项探针') == '通过', kv
assert snap, 'missing overlay snapshot'
labels = [n['label'] for n in snap['nodes']]
assert '项123' in labels and '项100' not in labels, labels
disabled = [n for n in snap['nodes'] if n['label'] == '项123'][0]
assert 'enabled' not in disabled['state'], disabled
assert not disabled['actions'], disabled
print(f"B3 options probe first={kv['首可见']} visible={kv['可见数']} maxscroll={kv['最大滚动']}")
PYEOF2
    echo "FAIL B3 options probe assertions"; cat "$TMP/hui-options.out"; exit 1; }
echo "PASS B3 options array/disabled/overlay probe"


# B4 呈现逻辑探针 (qemu): 锚定翻转/钳制/限高、菜单禁用
# 拒选+键盘跳禁用、弹出层翻转+外点关、抽屉限高+遮罩/
# 把手拖关、对话框多行高度+点遮罩可配+返回取消、提示框
# 多条独立+代次到时、提示条单条替换+旧计时不误关、浮层
# 栈关闭指定不误关上层 (桩窗口栈口径同平台桥)。旧树无
# 呈现.t/新类, 构建必 FAIL。
cat >"$TMP/hui-presentation.t" <<'TEOF'
包名 探针.呈现

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 窗口 : HUI窗口 = 创建 HUI窗口
		变量 根 : 纵向布局 = 创建 纵向布局
		窗口.设置根布局(根)
		// 锚定: 下方放得下
		HUI锚定.计算(20.0, 100.0, 100.0, 40.0, 180.0, 200.0, 411.0, 914.0, 0, 0, 4.0, 8.0)
		打印整数([[锚定下上]], (HUI锚定.结果上 : 整数))
		打印逻辑([[锚定下向上]], HUI锚定.结果向上)
		// 锚定: 底部锚点翻转向上
		HUI锚定.计算(20.0, 800.0, 100.0, 40.0, 180.0, 200.0, 411.0, 914.0, 0, 0, 4.0, 8.0)
		打印逻辑([[锚定翻向上]], HUI锚定.结果向上)
		打印整数([[锚定翻上]], (HUI锚定.结果上 : 整数))
		// 锚定: 横向钳制 (始对齐右溢出)
		HUI锚定.计算(350.0, 100.0, 50.0, 40.0, 180.0, 200.0, 411.0, 914.0, 0, 0, 4.0, 8.0)
		打印整数([[锚定钳左]], (HUI锚定.结果左 : 整数))
		// 锚定: 中对齐
		HUI锚定.计算(0.0, 100.0, 411.0, 40.0, 180.0, 200.0, 411.0, 914.0, 0, 1, 4.0, 8.0)
		打印整数([[锚定中左]], (HUI锚定.结果左 : 整数))
		// 锚定: 两侧放不下取大侧限高
		HUI锚定.计算(20.0, 400.0, 100.0, 40.0, 180.0, 900.0, 411.0, 914.0, 0, 0, 4.0, 8.0)
		打印整数([[锚定限高]], (HUI锚定.结果高 : 整数))
		打印逻辑([[锚定限向上]], HUI锚定.结果向上)
		// 锚定: 首选上放不下翻下
		HUI锚定.计算(20.0, 50.0, 100.0, 40.0, 180.0, 200.0, 411.0, 914.0, 1, 0, 4.0, 8.0)
		打印逻辑([[锚定首上翻向上]], HUI锚定.结果向上)
		// 菜单: 禁用/分隔线拒选, 点选关闭
		变量 菜单 : 菜单组件 = 创建 菜单组件
		菜单.选项数组 = {[[复制]], [[禁用项]], [[-]], [[粘贴]]}
		菜单.禁用项 = {1}
		菜单.显示于矩形(20.0, 100.0, 100.0, 40.0)
		菜单.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[菜单栈数]], 窗口.取浮层数量())
		打印逻辑([[菜单禁用可用]], 菜单.取语义子项可用(1))
		打印逻辑([[菜单语义选禁用]], 菜单.处理语义动作(HUI语义动作.选定, [[1]]))
		打印整数([[菜单禁用后栈数]], 窗口.取浮层数量())
		变量 禁用纵 : 小数 = 菜单.取语义子项上(1) + 22.0
		菜单.处理触摸(HUI触摸.按下, 60.0, 禁用纵)
		菜单.处理触摸(HUI触摸.抬起, 60.0, 禁用纵)
		打印整数([[菜单点禁用栈数]], 窗口.取浮层数量())
		打印整数([[菜单点禁用选中]], 菜单.选中索引)
		变量 粘贴纵 : 小数 = 菜单.取语义子项上(3) + 22.0
		菜单.处理触摸(HUI触摸.按下, 60.0, 粘贴纵)
		菜单.处理触摸(HUI触摸.抬起, 60.0, 粘贴纵)
		打印整数([[菜单点选选中]], 菜单.选中索引)
		打印整数([[菜单点选栈数]], 窗口.取浮层数量())
		// 菜单键盘: 下跳过禁用与分隔线, 回车确认; ESC 关闭
		菜单.选中索引 = -1
		菜单.显示于矩形(20.0, 100.0, 100.0, 40.0)
		菜单.排布(0.0, 0.0, 411.0, 914.0)
		菜单.处理按键(20, 0)
		菜单.处理按键(66, 0)
		打印整数([[菜单键盘选中]], 菜单.选中索引)
		菜单.显示于矩形(20.0, 100.0, 100.0, 40.0)
		菜单.处理按键(111, 0)
		打印整数([[菜单ESC栈数]], 窗口.取浮层数量())
		// 弹出层: 底部锚点翻转 + 外点关闭
		变量 弹出 : 弹出层 = 创建 弹出层
		变量 弹出文本 : 文本组件 = 创建 文本组件
		弹出文本.文本 = [[弹出内容]]
		弹出.内容组件 = 弹出文本
		弹出.显示于矩形(20.0, 850.0, 100.0, 40.0)
		弹出.排布(0.0, 0.0, 411.0, 914.0)
		打印逻辑([[弹出翻转]], 弹出文本.上 < 850.0)
		弹出.处理触摸(HUI触摸.按下, 400.0, 100.0)
		弹出.处理触摸(HUI触摸.抬起, 400.0, 100.0)
		打印整数([[弹出外点栈数]], 窗口.取浮层数量())
		// 浮层栈: 关闭指定不误关上层
		菜单.显示于矩形(20.0, 100.0, 100.0, 40.0)
		弹出.显示于矩形(20.0, 200.0, 100.0, 40.0)
		打印整数([[栈双层数]], 窗口.取浮层数量())
		菜单.关闭自身()
		打印整数([[栈关下层数]], 窗口.取浮层数量())
		打印逻辑([[栈顶仍弹出]], 窗口.取浮层() == 弹出)
		弹出.关闭自身()
		// 底部抽屉: 限高 85% + 遮罩关闭 + 把手拖关
		变量 抽屉 : 底部抽屉 = 创建 底部抽屉
		抽屉.标题 = [[抽屉]]
		变量 抽屉按钮 : 按钮组件 = 创建 按钮组件
		抽屉按钮.文本 = [[抽屉按钮]]
		抽屉.内容组件 = 抽屉按钮
		抽屉.高度比例 = 0.95
		抽屉.显示()
		抽屉.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[抽屉限高]], (抽屉.表面高 : 整数))
		抽屉.处理触摸(HUI触摸.按下, 200.0, 50.0)
		抽屉.处理触摸(HUI触摸.抬起, 200.0, 50.0)
		打印整数([[抽屉遮罩栈数]], 窗口.取浮层数量())
		抽屉.显示()
		抽屉.排布(0.0, 0.0, 411.0, 914.0)
		变量 把手纵 : 小数 = 抽屉.表面上 + 10.0
		抽屉.处理触摸(HUI触摸.按下, 200.0, 把手纵)
		抽屉.处理触摸(HUI触摸.移动, 200.0, 把手纵 + 100.0)
		抽屉.处理触摸(HUI触摸.抬起, 200.0, 把手纵 + 100.0)
		打印整数([[抽屉拖关栈数]], 窗口.取浮层数量())
		// 对话框: 多行高度 + 自定义内容子节点 + 点遮罩可配
		变量 单行框 : 对话框组件 = 创建 对话框组件
		单行框.标题 = [[标题]]
		单行框.内容 = [[短]]
		单行框.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[对话框单行高]], (单行框.卡片高度() : 整数))
		变量 对话框 : 对话框组件 = 创建 对话框组件
		对话框.标题 = [[标题]]
		对话框.内容 = [[这是一段较长的对话框内容文本用于验证多行换行排版内容应当在卡片宽度内自动换行卡片高度随行数增长而不是单行裁剪继续补充文字确保多行]]
		变量 输入 : 输入框 = 创建 输入框
		输入.标签 = [[备注]]
		对话框.内容组件 = 输入
		对话框.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[对话框多行高]], (对话框.卡片高度() : 整数))
		打印整数([[对话框子数]], 对话框.取子组件数量())
		对话框.点遮罩关闭 = 假
		对话框.显示()
		对话框.排布(0.0, 0.0, 411.0, 914.0)
		对话框.处理触摸(HUI触摸.按下, 10.0, 10.0)
		对话框.处理触摸(HUI触摸.抬起, 10.0, 10.0)
		打印整数([[对话框遮罩不关栈数]], 窗口.取浮层数量())
		打印逻辑([[对话框返回处理]], 对话框.处理浮层返回())
		打印整数([[对话框返回栈数]], 窗口.取浮层数量())
		// 提示框: 多条独立 + 代次到时 + 关闭全部
		HUI提示.显示([[甲提示]])
		变量 甲代次 : 整数 = 窗口.末计时代次
		打印整数([[提示计时种类]], 窗口.末计时种类)
		打印整数([[提示计时毫秒]], 窗口.末计时毫秒)
		HUI提示.显示([[乙提示]])
		打印整数([[提示双条数]], HUI提示.取数量())
		HUI提示.到时(甲代次)
		打印整数([[提示到时后数]], HUI提示.取数量())
		HUI提示.关闭全部()
		打印整数([[提示关闭全部数]], HUI提示.取数量())
		// 提示条: 单条替换 + 旧计时不误关 + 到时关闭
		变量 条一 : 提示条 = 创建 提示条
		条一.文本 = [[条一]]
		条一.显示()
		变量 条一代次 : 整数 = 窗口.末计时代次
		打印整数([[提示条计时种类]], 窗口.末计时种类)
		打印整数([[提示条计时毫秒]], 窗口.末计时毫秒)
		变量 条二 : 提示条 = 创建 提示条
		条二.文本 = [[条二]]
		条二.显示()
		变量 条二代次 : 整数 = 窗口.末计时代次
		打印整数([[提示条替换栈数]], 窗口.取浮层数量())
		打印逻辑([[提示条当前条二]], 提示条.当前提示条 == 条二)
		提示条.静态到时(条一代次)
		打印整数([[提示条旧计时栈数]], 窗口.取浮层数量())
		提示条.静态到时(条二代次)
		打印整数([[提示条到时栈数]], 窗口.取浮层数量())
		// device87 偏差回归: 对话框确认/取消与提示条
		// 动作须有语义子项; 自定义输入框未测量/绘制
		// 显示后可聚焦须已补 (初始焦点根因)。旧树子项
		// 总数恒 0、新鲜输入框可聚焦恒假, 本段必 FAIL。
		变量 焦点框 : 对话框组件 = 创建 对话框组件
		焦点框.标题 = [[焦点框]]
		焦点框.内容 = [[内容]]
		变量 焦点输入 : 输入框 = 创建 输入框
		焦点输入.标签 = [[备注]]
		焦点框.内容组件 = 焦点输入
		打印逻辑([[焦点输入显示前可聚焦]], 焦点输入.可聚焦)
		焦点框.显示()
		打印逻辑([[焦点输入显示后可聚焦]], 焦点输入.可聚焦)
		焦点框.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[对话框语义子项数]], 焦点框.取语义子项总数())
		打印逻辑([[对话框子项零取消]], HUI绘制工具.文本相同(焦点框.取语义子项标签(0), [[取消]]))
		打印逻辑([[对话框子项一确定]], HUI绘制工具.文本相同(焦点框.取语义子项标签(1), [[确定]]))
		打印整数([[对话框子项角色]], 焦点框.取语义子项角色(1))
		打印逻辑([[对话框子项视觉序]], 焦点框.取语义子项左(0) < 焦点框.取语义子项左(1))
		变量 帧 : HUI语义帧 = HUI语义桥.生成帧(根, 焦点框, 2.625, 411.0, 914.0, 5000, 0, 0)
		变量 按钮节点数 : 整数 = 0
		变量 fi : 整数 = 0
		循环(fi < 帧.数量)
			变量 节点 : HUI语义节点 = 帧.取节点(fi)
			如果 节点.角色 == HUI语义.按钮 且 (HUI绘制工具.文本相同(节点.标签, [[确定]]) 或 HUI绘制工具.文本相同(节点.标签, [[取消]])) 则
				按钮节点数 = 按钮节点数 + 1
			结束 如果
			fi = fi + 1
		结束 循环
		打印整数([[对话框帧按钮节点数]], 按钮节点数)
		打印逻辑([[对话框语义选越界]], 焦点框.处理语义动作(HUI语义动作.选定, [[5]]))
		打印整数([[对话框选越界栈数]], 窗口.取浮层数量())
		打印逻辑([[对话框语义选取消]], 焦点框.处理语义动作(HUI语义动作.选定, [[0]]))
		打印整数([[对话框选取消栈数]], 窗口.取浮层数量())
		焦点框.显示()
		打印逻辑([[对话框语义选确定]], 焦点框.处理语义动作(HUI语义动作.选定, [[1]]))
		打印整数([[对话框选确定栈数]], 窗口.取浮层数量())
		焦点框.取消文本 = [[]]
		打印整数([[对话框无取消子项数]], 焦点框.取语义子项总数())
		打印逻辑([[对话框无取消子项确定]], HUI绘制工具.文本相同(焦点框.取语义子项标签(0), [[确定]]))
		变量 动作条 : 提示条 = 创建 提示条
		动作条.文本 = [[已删除]]
		动作条.动作文本 = [[撤销]]
		动作条.显示()
		动作条.排布(0.0, 0.0, 411.0, 914.0)
		打印整数([[提示条语义子项数]], 动作条.取语义子项总数())
		打印逻辑([[提示条子项撤销]], HUI绘制工具.文本相同(动作条.取语义子项标签(0), [[撤销]]))
		打印整数([[提示条子项角色]], 动作条.取语义子项角色(0))
		变量 条帧 : HUI语义帧 = HUI语义桥.生成帧(根, 动作条, 2.625, 411.0, 914.0, 5100, 0, 0)
		变量 撤销节点数 : 整数 = 0
		变量 ti : 整数 = 0
		循环(ti < 条帧.数量)
			变量 条节点 : HUI语义节点 = 条帧.取节点(ti)
			如果 条节点.角色 == HUI语义.按钮 且 HUI绘制工具.文本相同(条节点.标签, [[撤销]]) 则
				撤销节点数 = 撤销节点数 + 1
			结束 如果
			ti = ti + 1
		结束 循环
		打印整数([[提示条帧撤销节点数]], 撤销节点数)
		打印逻辑([[提示条语义选动作]], 动作条.处理语义动作(HUI语义动作.选定, [[0]]))
		打印整数([[提示条选动作栈数]], 窗口.取浮层数量())
		控制台.输出行([[呈现探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-presentation.t" \
    -o "$TMP/hui-presentation" >"$TMP/hui-presentation.build.log" 2>&1 || {
    echo "FAIL B4 presentation probe build"; tail -5 "$TMP/hui-presentation.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-presentation" >"$TMP/hui-presentation.out" 2>&1 || {
    echo "FAIL B4 presentation probe run"; cat "$TMP/hui-presentation.out"; exit 1; }
python3 - "$TMP/hui-presentation.out" <<'PYEOF4' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {
 '锚定下上':'144','锚定下向上':'0','锚定翻向上':'1','锚定翻上':'596',
 '锚定钳左':'223','锚定中左':'115','锚定限高':'462','锚定限向上':'0',
 '锚定首上翻向上':'0','菜单栈数':'1','菜单禁用可用':'0',
 '菜单语义选禁用':'0','菜单禁用后栈数':'1','菜单点禁用栈数':'1',
 '菜单点禁用选中':'-1','菜单点选选中':'3','菜单点选栈数':'0',
 '菜单键盘选中':'3','菜单ESC栈数':'0','弹出翻转':'1',
 '弹出外点栈数':'0','栈双层数':'2','栈关下层数':'1','栈顶仍弹出':'1',
 '抽屉限高':'776','抽屉遮罩栈数':'0','抽屉拖关栈数':'0',
 '对话框子数':'2','对话框遮罩不关栈数':'1','对话框返回处理':'1',
 '对话框返回栈数':'0','提示计时种类':'1','提示计时毫秒':'2000',
 '提示双条数':'2','提示到时后数':'1','提示关闭全部数':'0',
 '提示条计时种类':'2','提示条计时毫秒':'4000','提示条替换栈数':'1',
 '提示条当前条二':'1','提示条旧计时栈数':'1','提示条到时栈数':'0',
 '焦点输入显示前可聚焦':'0','焦点输入显示后可聚焦':'1',
 '对话框语义子项数':'2','对话框子项零取消':'1',
 '对话框子项一确定':'1','对话框子项角色':'1',
 '对话框子项视觉序':'1','对话框帧按钮节点数':'2',
 '对话框语义选越界':'0','对话框选越界栈数':'1',
 '对话框语义选取消':'1','对话框选取消栈数':'0',
 '对话框语义选确定':'1','对话框选确定栈数':'0',
 '对话框无取消子项数':'1','对话框无取消子项确定':'1',
 '提示条语义子项数':'1','提示条子项撤销':'1',
 '提示条子项角色':'1','提示条帧撤销节点数':'1',
 '提示条语义选动作':'1','提示条选动作栈数':'0',
 '呈现探针':'通过'}
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
assert int(kv['对话框多行高']) > int(kv['对话框单行高']) + 60, kv
print(f"B4 probe dialog single={kv['对话框单行高']} multi={kv['对话框多行高']}")
PYEOF4
    echo "FAIL B4 presentation probe assertions"; cat "$TMP/hui-presentation.out"; exit 1; }
echo "PASS B4 presentation anchor/menu/popup/drawer/dialog/toast/snackbar probe"

# B5 手势逻辑探针 (qemu): 识别器长按/连点/拖动状态机、
# 滚动仲裁祖先查找 (顶/中/横/嵌套内层到界接力)、停
# 惯性、独占拖动 (滑杆横/输入获焦)、分页横向。旧树
# 无 HUI手势识别器/寻找可滚动祖先, 构建必 FAIL。
cat >"$TMP/hui-gesture.t" <<'TEOF'
包名 探针.手势

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		// 识别器: 长按到时/移动超容差取消/只触发一次
		变量 识别器 : HUI手势识别器 = 创建 HUI手势识别器
		识别器.按下(100.0, 100.0, 1000)
		打印逻辑([[长按未到时]], 识别器.长按到时(1400))
		打印逻辑([[长按到时]], 识别器.长按到时(1500))
		打印逻辑([[长按只一次]], 识别器.长按到时(1600))
		打印整数([[长按后抬起]], 识别器.抬起(100.0, 100.0, 1600))
		识别器.按下(100.0, 100.0, 2000)
		识别器.移动(120.0, 100.0)
		打印逻辑([[移动后长按]], 识别器.长按到时(2600))
		打印整数([[拖动抬起]], 识别器.抬起(120.0, 100.0, 2600))
		// 连点: 间隔内触发, 超间隔不触发, 触发后重置
		识别器.按下(50.0, 50.0, 3000)
		打印整数([[首点]], 识别器.抬起(50.0, 50.0, 3050))
		识别器.按下(55.0, 52.0, 3200)
		打印整数([[连点]], 识别器.抬起(55.0, 52.0, 3250))
		识别器.按下(55.0, 52.0, 3350)
		打印整数([[连点重置后首点]], 识别器.抬起(55.0, 52.0, 3400))
		识别器.按下(55.0, 52.0, 3900)
		打印整数([[超间隔点]], 识别器.抬起(55.0, 52.0, 3950))
		识别器.按下(200.0, 200.0, 4000)
		打印整数([[超距点]], 识别器.抬起(200.0, 200.0, 4050))
		// 拖动: 开始/改变/结束位移
		识别器.按下(10.0, 10.0, 5000)
		打印整数([[小移]], 识别器.移动(13.0, 12.0))
		打印整数([[拖动开始]], 识别器.移动(30.0, 10.0))
		打印整数([[拖动改变]], 识别器.移动(40.0, 25.0))
		打印整数([[拖动位移横]], (识别器.位移横() : 整数))
		打印整数([[拖动位移纵]], (识别器.位移纵() : 整数))
		打印整数([[拖动结束]], 识别器.抬起(40.0, 25.0, 5100))
		// 滚动仲裁查找: 外层滚动 > 按钮
		变量 外层 : 滚动容器 = 创建 滚动容器
		变量 按钮甲 : 按钮组件 = 创建 按钮组件
		按钮甲.文本 = [[甲]]
		按钮甲.高度 = 100.0
		变量 按钮乙 : 按钮组件 = 创建 按钮组件
		按钮乙.文本 = [[乙]]
		按钮乙.高度 = 100.0
		变量 按钮丙 : 按钮组件 = 创建 按钮组件
		按钮丙.文本 = [[丙]]
		按钮丙.高度 = 100.0
		变量 按钮丁 : 按钮组件 = 创建 按钮组件
		按钮丁.文本 = [[丁]]
		按钮丁.高度 = 100.0
		变量 按钮戊 : 按钮组件 = 创建 按钮组件
		按钮戊.文本 = [[戊]]
		按钮戊.高度 = 100.0
		外层.添加组件(按钮甲)
		外层.添加组件(按钮乙)
		外层.添加组件(按钮丙)
		外层.添加组件(按钮丁)
		外层.添加组件(按钮戊)
		外层.排布(0.0, 0.0, 400.0, 200.0)
		打印逻辑([[顶上拖找外层]], 按钮甲.寻找可滚动祖先(0, 1, 假) == 外层)
		打印逻辑([[顶下拖无祖先]], 按钮甲.寻找可滚动祖先(0, -1, 假) == 空)
		外层.滚动偏移 = 100.0
		外层.排布(0.0, 0.0, 400.0, 200.0)
		打印逻辑([[中下拖找外层]], 按钮甲.寻找可滚动祖先(0, -1, 假) == 外层)
		打印逻辑([[横拖无祖先]], 按钮甲.寻找可滚动祖先(1, 1, 假) == 空)
		// 嵌套: 内层列表在外层内, 内层顶下拖外层接力,
		// 内层可上拖自身优先, 内层到底上拖外层接力
		变量 内层 : 虚拟列表 = 创建 虚拟列表
		内层.项目数量 = 20
		内层.项目高度 = 44.0
		内层.高度 = 176.0
		外层.添加组件(内层)
		外层.排布(0.0, 0.0, 400.0, 200.0)
		内层.排布(0.0, 0.0, 400.0, 176.0)
		打印逻辑([[内层顶下拖外层]], 内层.寻找可滚动祖先(0, -1, 真) == 外层)
		打印逻辑([[内层上拖自身]], 内层.寻找可滚动祖先(0, 1, 真) == 内层)
		内层.滚动偏移 = 10000.0
		打印逻辑([[内层到底上拖外层]], 内层.寻找可滚动祖先(0, 1, 真) == 外层)
		// 停惯性: 内层甩动后按钮停祖先惯性
		内层.滚动偏移 = 0.0
		内层.处理触摸(HUI触摸.按下, 100.0, 150.0)
		内层.处理触摸(HUI触摸.移动, 100.0, 100.0)
		内层.处理触摸(HUI触摸.抬起, 100.0, 100.0)
		打印逻辑([[甩动惯性中]], 内层.是否惯性滚动中())
		打印逻辑([[停祖先惯性]], 内层.停止祖先惯性())
		打印逻辑([[停后无惯性]], 内层.是否惯性滚动中() == 假)
		打印逻辑([[再停无惯性]], 内层.停止祖先惯性() == 假)
		// 独占拖动: 滑杆横向/输入框获焦
		变量 滑杆实例 : 滑杆 = 创建 滑杆
		打印逻辑([[滑杆横独占]], 滑杆实例.是否独占拖动(1))
		打印逻辑([[滑杆纵不独占]], 滑杆实例.是否独占拖动(0) == 假)
		变量 输入实例 : 输入框 = 创建 输入框
		打印逻辑([[输入未获焦不独占]], 输入实例.是否独占拖动(0) == 假)
		输入实例.获得焦点()
		打印逻辑([[输入获焦独占]], 输入实例.是否独占拖动(0))
		// 分页横向仲裁
		变量 分页 : 分页容器 = 创建 分页容器
		变量 页一 : 纵向布局 = 创建 纵向布局
		变量 页二 : 纵向布局 = 创建 纵向布局
		变量 页按钮 : 按钮组件 = 创建 按钮组件
		页按钮.文本 = [[页内]]
		页一.添加组件(页按钮)
		分页.添加组件(页一)
		分页.添加组件(页二)
		分页.排布(0.0, 0.0, 400.0, 300.0)
		打印逻辑([[分页左拖找分页]], 页按钮.寻找可滚动祖先(1, 1, 假) == 分页)
		打印逻辑([[分页右拖无祖先]], 页按钮.寻找可滚动祖先(1, -1, 假) == 空)
		控制台.输出行([[手势探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-gesture.t" \
    -o "$TMP/hui-gesture" >"$TMP/hui-gesture.build.log" 2>&1 || {
    echo "FAIL B5 gesture probe build"; tail -5 "$TMP/hui-gesture.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-gesture" >"$TMP/hui-gesture.out" 2>&1 || {
    echo "FAIL B5 gesture probe run"; cat "$TMP/hui-gesture.out"; exit 1; }
python3 - "$TMP/hui-gesture.out" <<'PYEOF5' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {
 '长按未到时':'0','长按到时':'1','长按只一次':'0',
 '长按后抬起':'0','移动后长按':'0','拖动抬起':'4',
 '首点':'16','连点':'24','连点重置后首点':'16',
 '超间隔点':'16','超距点':'16','小移':'0',
 '拖动开始':'3','拖动改变':'2','拖动位移横':'30',
 '拖动位移纵':'15','拖动结束':'4',
 '顶上拖找外层':'1','顶下拖无祖先':'1','中下拖找外层':'1',
 '横拖无祖先':'1','内层顶下拖外层':'1','内层上拖自身':'1',
 '内层到底上拖外层':'1','甩动惯性中':'1','停祖先惯性':'1',
 '停后无惯性':'1','再停无惯性':'1','滑杆横独占':'1',
 '滑杆纵不独占':'1','输入未获焦不独占':'1','输入获焦独占':'1',
 '分页左拖找分页':'1','分页右拖无祖先':'1','手势探针':'通过'}
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF5
    echo "FAIL B5 gesture probe assertions"; cat "$TMP/hui-gesture.out"; exit 1; }
echo "PASS B5 gesture recognizer/arbitration/inertia probe"

# B6 图片图标逻辑探针 (qemu): python 独立生成已知像素
# PNG (五过滤/dynamic/stored/fixed/调色板+tRNS/灰度/
# 灰度+透明) /BMP24/32/PPM 样本与期望 ARGB, .t 解码逐值
# 断言; 双线性中点值、圆角外像素不变、填充模式源矩形、
# 内置图标全解析/绘制落像素、组件字节加载失败保留。
# 旧树无图片.t/图标.t 与画图片图元, 构建必 FAIL。
python3 - "$TMP/hui-image.t" <<'PYEOF6'
import struct, sys, zlib
def chunk(t,d):
    return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
def png(w,h,ctype,raw,extra=b'',level=6,strategy=0):
    ihdr=struct.pack('>IIBBBBB',w,h,8,ctype,0,0,0)
    co=zlib.compressobj(level,zlib.DEFLATED,15,8,strategy)
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',ihdr)+extra+chunk(b'IDAT',co.compress(raw)+co.flush())+chunk(b'IEND',b'')
def argb(a,r,g,b): return (a<<24)|(r<<16)|(g<<8)|b
samples={}
px=[[(x*40+y*7)%256,(x*13+y*50)%256,(200-x*30-y*11)%256] for y in range(5) for x in range(4)]
rows=[[c for p in px[y*4:(y+1)*4] for c in p] for y in range(5)]
def filt(row,prev,bpp,f):
    out=[]
    for i,v in enumerate(row):
        a=row[i-bpp] if i>=bpp else 0; b=prev[i] if prev else 0
        c=prev[i-bpp] if prev and i>=bpp else 0
        if f==0: p=0
        elif f==1: p=a
        elif f==2: p=b
        elif f==3: p=(a+b)//2
        else:
            pp=a+b-c; pa,pb,pc=abs(pp-a),abs(pp-b),abs(pp-c)
            p=a if (pa<=pb and pa<=pc) else (b if pb<=pc else c)
        out.append((v-p)&255)
    return bytes([f]+out)
raw=b''.join(filt(rows[y],rows[y-1] if y else None,3,y) for y in range(5))
samples['png_rgb']=(png(4,5,2,raw),4,5,[argb(255,*p) for p in px])
import random
rnd=random.Random(42)
px2=[(rnd.randrange(256),rnd.randrange(256),rnd.randrange(256),rnd.randrange(256)) for _ in range(256)]
raw2=b''.join(b'\x00'+bytes(c for p in px2[y*16:(y+1)*16] for c in p) for y in range(16))
samples['png_rgba_dyn']=(png(16,16,6,raw2,level=9),16,16,[argb(p[3],p[0],p[1],p[2]) for p in px2])
px3=[(255,0,0),(0,255,0),(0,0,255),(255,255,0)]
samples['png_stored']=(png(2,2,2,b'\x00'+bytes(px3[0]+px3[1])+b'\x00'+bytes(px3[2]+px3[3]),level=0),2,2,[argb(255,*p) for p in px3])
samples['png_fixed']=(png(4,2,2,b'\x00'+bytes([10,20,30]*4)+b'\x00'+bytes([10,20,30]*4),strategy=zlib.Z_FIXED),4,2,[argb(255,10,20,30)]*8)
plte=chunk(b'PLTE',bytes([255,0,0,0,255,0,0,0,255,9,8,7])); trns=chunk(b'tRNS',bytes([128,255,0]))
samples['png_pal']=(png(2,2,3,b'\x00\x00\x01\x00\x02\x03',extra=plte+trns),2,2,[argb(128,255,0,0),argb(255,0,255,0),argb(0,0,0,255),argb(255,9,8,7)])
samples['png_gray']=(png(3,1,0,b'\x00\x0a\x80\xff',extra=chunk(b'tRNS',struct.pack('>H',128))),3,1,[argb(255,10,10,10),argb(0,128,128,128),argb(255,255,255,255)])
samples['png_graya']=(png(2,1,4,b'\x00\x40\x80\xc0\xff'),2,1,[argb(128,64,64,64),argb(255,192,192,192)])
def bmp(w,h,bpp,pixels,topdown=False):
    stride=((bpp*w+31)//32)*4; rows=[]
    for y in (range(h) if topdown else range(h-1,-1,-1)):
        row=b''
        for x in range(w):
            p=pixels[y*w+x]; row+=bytes([p[2],p[1],p[0]]+([p[3]] if bpp==32 else []))
        rows.append(row+b'\x00'*(stride-len(row)))
    data=b''.join(rows)
    return b'BM'+struct.pack('<IHHI',54+len(data),0,0,54)+struct.pack('<IiiHHIIiiII',40,w,-h if topdown else h,1,bpp,0,len(data),2835,2835,0,0)+data
pxb=[(255,0,0),(0,255,0),(0,0,255),(1,2,3),(4,5,6),(7,8,9)]
samples['bmp24']=(bmp(3,2,24,pxb),3,2,[argb(255,*p) for p in pxb])
samples['bmp32']=(bmp(2,1,32,[(10,20,30,40),(50,60,70,0)],topdown=True),2,1,[argb(40,10,20,30),argb(0,50,60,70)])
samples['bmp32_zero']=(bmp(2,1,32,[(10,20,30,0),(50,60,70,0)]),2,1,[argb(255,10,20,30),argb(255,50,60,70)])
samples['ppm6']=(b'P6\n# c\n2 1\n255\n'+bytes([255,0,0,0,128,255]),2,1,[argb(255,255,0,0),argb(255,0,128,255)])
samples['ppm3']=(b'P3 2 1 100 100 0 50 0 100 25',2,1,[argb(255,255,0,127),argb(255,0,255,63)])
samples['pgm5']=(b'P5 3 1 255\n'+bytes([0,127,255]),3,1,[argb(255,0,0,0),argb(255,127,127,127),argb(255,255,255,255)])
samples['jpeg']=(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00',0,0,[])
def signed(v): return v-2**32 if v>=2**31 else v
def chunked(name,typ,vals,lines):
    chunks=[vals[i:i+200] for i in range(0,len(vals),200)] or [[0]]
    for j,c in enumerate(chunks):
        lines.append('\t\t变量 %s段%d : %s[] = {%s}'%(name,j,typ,','.join(str(v) for v in c)))
    expr='%s段0'%name; fn='拼接字节' if typ=='字节' else '拼接整数'
    for j in range(1,len(chunks)): expr='%s(%s, %s段%d)'%(fn,expr,name,j)
    lines.append('\t\t变量 %s : %s[] = %s'%(name,typ,expr))
L=['包名 探针.图片图标','类 启动类']
for fn,typ in [('拼接字节','字节'),('拼接整数','整数')]:
    L+=['\t@静态','\t方法 %s(甲 : %s[], 乙 : %s[]) : %s[]'%(fn,typ,typ,typ),
    '\t\t变量 结果 : %s[取数组长度(甲) + 取数组长度(乙)]'%typ,'\t\t变量 i : 整数 = 0',
    '\t\t循环(i < 取数组长度(甲))','\t\t\t结果[i] = 甲[i]','\t\t\ti = i + 1','\t\t结束 循环',
    '\t\t变量 j : 整数 = 0','\t\t循环(j < 取数组长度(乙))',
    '\t\t\t结果[取数组长度(甲) + j] = 乙[j]','\t\t\tj = j + 1','\t\t结束 循环',
    '\t\t返回 结果','\t结束 方法']
L+=['\t@静态','\t方法 打印逻辑(名称 : 文本, 值 : 逻辑型)',
'\t\t如果 值 则','\t\t\t控制台.输出行(名称 + [[=1]])','\t\t否则',
'\t\t\t控制台.输出行(名称 + [[=0]])','\t\t结束 如果','\t结束 方法',
'\t@静态','\t方法 校验(名称 : 文本, 数据 : 字节[], 宽 : 整数, 高 : 整数, 期望 : 整数[])',
'\t\t变量 结果 : HUI图片数据 = HUI图片解码.解码(数据)',
'\t\t如果 结果.是否成功() == 假 则','\t\t\t控制台.输出行(名称 + [[=失败:]] + 结果.错误)','\t\t\t返回()','\t\t结束 如果',
'\t\t变量 不符 : 整数 = 0','\t\t如果 结果.宽 != 宽 或 结果.高 != 高 则','\t\t\t不符 = 不符 + 1000','\t\t结束 如果',
'\t\t变量 像素表 : 整数[] = 结果.像素','\t\t变量 i : 整数 = 0','\t\t循环(i < 取数组长度(期望))',
'\t\t\t如果 像素表[i] != 期望[i] 则','\t\t\t\t不符 = 不符 + 1','\t\t\t结束 如果','\t\t\ti = i + 1','\t\t结束 循环',
'\t\t控制台.输出行(名称 + [[=]] + 不符.到文本())','\t结束 方法',
'\t@静态','\t方法 启动方法() : 整数']
for name,(data,w,h,exp) in samples.items():
    chunked(name+'数据','字节',list(data),L)
    if name=='jpeg':
        L.append('\t\t变量 jpeg结果 : HUI图片数据 = HUI图片解码.解码(jpeg数据)')
        L.append('\t\t控制台.输出行([[jpeg错误=]] + jpeg结果.错误)')
        continue
    chunked(name+'期望','整数',[signed(v) for v in exp],L)
    L.append('\t\t校验([[%s]], %s数据, %d, %d, %s期望)'%(name,name,w,h,name))
L+=r'''
		// 双线性中点: 黑白 2 像素拉到 4 宽
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(20, 20, 1.0, 0, 0)
		画布.填充(-1)
		变量 双像素 : 整数[] = {-16777216, -1}
		画布.画图片(0.0, 0.0, 4.0, 1.0, 双像素, 2, 1, 0.0, 0.0, 2.0, 1.0, 0.0)
		变量 帧 : 整数[] = 画布.取像素()
		控制台.输出行([[双线性0=]] + (帧[0] & 255).到文本())
		控制台.输出行([[双线性1=]] + (帧[1] & 255).到文本())
		控制台.输出行([[双线性2=]] + (帧[2] & 255).到文本())
		控制台.输出行([[双线性3=]] + (帧[3] & 255).到文本())
		// 圆角外像素不变, 中心/边中为图片色
		画布.填充(-16711936)
		变量 红像素 : 整数[] = {-65536}
		画布.画图片(0.0, 0.0, 20.0, 20.0, 红像素, 1, 1, 0.0, 0.0, 1.0, 1.0, 10.0)
		帧 = 画布.取像素()
		打印逻辑([[圆角外不变]], 帧[0] == -16711936)
		打印逻辑([[圆角中心]], 帧[210] == -16776961)
		// 边中像素中心距圆弧 0.487px, SDF 覆盖约 98%
		// 近红非整红 (旧 0..4 级覆盖量化为整红)。
		打印逻辑([[圆角边中]], (帧[10] & 255) > 240 且 ((帧[10] / 256) & 255) < 16)
		// 填充模式源/目标矩形 (目标 150x100, 像素 8x8)
		变量 覆盖矩形 : HUI图片矩形 = HUI图片填充.计算(HUI图片填充.填充裁剪, 150.0, 100.0, 8, 8)
		控制台.输出行([[cover源高千=]] + (((覆盖矩形.源高 * 1000.0) + 0.5) : 整数).到文本())
		控制台.输出行([[cover源上千=]] + (((覆盖矩形.源上 * 1000.0) + 0.5) : 整数).到文本())
		变量 适配矩形 : HUI图片矩形 = HUI图片填充.计算(HUI图片填充.适配, 150.0, 100.0, 8, 8)
		控制台.输出行([[contain目标宽=]] + (适配矩形.目标宽 : 整数).到文本())
		控制台.输出行([[contain目标左=]] + (适配矩形.目标左 : 整数).到文本())
		变量 原始矩形 : HUI图片矩形 = HUI图片填充.计算(HUI图片填充.原始尺寸, 150.0, 100.0, 8, 8)
		控制台.输出行([[原始目标左=]] + (原始矩形.目标左 : 整数).到文本())
		变量 拉伸矩形 : HUI图片矩形 = HUI图片填充.计算(HUI图片填充.拉伸, 150.0, 100.0, 8, 8)
		控制台.输出行([[拉伸源宽=]] + (拉伸矩形.源宽 : 整数).到文本())
		// 图标内置全解析
		控制台.输出行([[图标数量=]] + HUI图标库.内置数量().到文本())
		变量 图标全好 : 逻辑型 = 真
		变量 图标索引 : 整数 = 0
		循环(图标索引 < HUI图标库.内置数量())
			变量 图标名值 : 文本 = HUI图标库.取内置名(图标索引)
			如果 HUI图标库.是否内置(图标名值) == 假 或 HUI图标库.取路径数(图标名值) <= 0 则
				图标全好 = 假
			结束 如果
			图标索引 = 图标索引 + 1
		结束 循环
		打印逻辑([[图标全解析]], 图标全好)
		打印逻辑([[图标未知]], HUI图标库.是否内置([[不存在]]) == 假 且 HUI图标库.取路径数([[不存在]]) == -1)
		// 图标绘制落像素 (描边搜索 + 填充星标)
		画布.设置表面(48, 48, 1.0, 0, 0)
		画布.填充(-1)
		打印逻辑([[搜索绘制]], HUI图标库.绘制(画布, [[搜索]], 0.0, 0.0, 48.0, -16777216, 0.0))
		帧 = 画布.取像素()
		变量 非白 : 整数 = 0
		变量 像索引 : 整数 = 0
		循环(像索引 < 48 * 48)
			如果 帧[像索引] != -1 则
				非白 = 非白 + 1
			结束 如果
			像索引 = 像索引 + 1
		结束 循环
		打印逻辑([[搜索像素]], 非白 > 50)
		画布.填充(-1)
		打印逻辑([[星标绘制]], HUI图标库.绘制(画布, [[星标]], 0.0, 0.0, 48.0, -16777216, 0.0))
		帧 = 画布.取像素()
		打印逻辑([[星标中心]], 帧[24 * 48 + 24] == -16777216)
		// 组件字节加载 + 失败保留旧像素
		变量 图片实例 : 图片组件 = 创建 图片组件
		打印逻辑([[组件加载]], 图片实例.从字节加载(ppm6数据))
		控制台.输出行([[组件像素宽=]] + 图片实例.像素宽.到文本())
		变量 坏字节 : 字节[] = {1, 2, 3}
		打印逻辑([[组件坏加载]], 图片实例.从字节加载(坏字节) == 假)
		控制台.输出行([[组件保留宽=]] + 图片实例.像素宽.到文本())
		打印逻辑([[组件错误非空]], HUI文本.是否为空(图片实例.解码错误) == 假)
		// 底栏图标名数组进出复制 + 数量回退
		变量 底栏实例 : 底栏 = 创建 底栏
		变量 名表 : 文本[] = {[[主页]], [[搜索]], [[通知]]}
		底栏实例.图标名数组 = 名表
		名表[0] = [[关闭]]
		变量 读回表 : 文本[] = 底栏实例.图标名数组
		打印逻辑([[底栏名表复制]], HUI图标库.文本相等(读回表[0], [[主页]]))
		控制台.输出行([[底栏数量=]] + 底栏实例.取选项数量().到文本())
		控制台.输出行([[图片图标探针=通过]])
		返回 0
	结束 方法
结束 类
'''.splitlines()
open(sys.argv[1],'w').write('\n'.join(L)+'\n')
PYEOF6
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-image.t" \
    -o "$TMP/hui-image" >"$TMP/hui-image.build.log" 2>&1 || {
    echo "FAIL B6 image probe build"; tail -5 "$TMP/hui-image.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-image" >"$TMP/hui-image.out" 2>&1 || {
    echo "FAIL B6 image probe run"; cat "$TMP/hui-image.out"; exit 1; }
python3 - "$TMP/hui-image.out" <<'PYEOF7' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {
 'png_rgb':'0','png_rgba_dyn':'0','png_stored':'0',
 'png_fixed':'0','png_pal':'0','png_gray':'0',
 'png_graya':'0','bmp24':'0','bmp32':'0','bmp32_zero':'0',
 'ppm6':'0','ppm3':'0','pgm5':'0',
 'jpeg错误':'JPEG 解码未支持',
 '双线性0':'0','双线性1':'64','双线性2':'191','双线性3':'255',
 '圆角外不变':'1','圆角中心':'1','圆角边中':'1',
 'cover源高千':'5333','cover源上千':'1333',
 'contain目标宽':'100','contain目标左':'25',
 '原始目标左':'71','拉伸源宽':'8',
 '图标数量':'18','图标全解析':'1','图标未知':'1',
 '搜索绘制':'1','搜索像素':'1','星标绘制':'1','星标中心':'1',
 '组件加载':'1','组件像素宽':'2','组件坏加载':'1',
 '组件保留宽':'2','组件错误非空':'1',
 '底栏名表复制':'1','底栏数量':'3','图片图标探针':'通过'}
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF7
    echo "FAIL B6 image probe assertions"; cat "$TMP/hui-image.out"; exit 1; }
echo "PASS B6 decode/bilinear/rounded/fit/icon probe"


# B7 平台逻辑探针 (Linux/qemu): 200 子组件动态扩容+
# 布局/语义计数、双窗口刷新路由不串、inset 令牌
# 设置/同值空转、系统深色跟随家族。旧树无 HUI平台/
# 登记窗口/动态表, 编译或断言必 FAIL。
cat >"$TMP/hui-platform.t" <<'TEOF'
包名 探针.平台

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 窗口甲 : HUI窗口 = 创建 HUI窗口
		变量 根甲 : 纵向布局 = 创建 纵向布局
		窗口甲.设置根布局(根甲)
		// 子组件动态扩容: 200 项全在场 (旧上限 64)
		变量 内容 : 纵向布局 = 创建 纵向布局
		根甲.添加组件(内容)
		变量 i : 整数 = 0
		循环(i < 200)
			变量 项 : 文本组件 = 创建 文本组件
			项.文本 = [[子项]] + i.到文本()
			项.字号 = 12.0
			内容.添加组件(项)
			i = i + 1
		结束 循环
		打印整数([[子组件数]], 内容.取子组件数量())
		打印逻辑([[末项在场]], 内容.取子组件(199) != 空)
		打印逻辑([[首项在场]], 内容.取子组件(0) != 空)
		// 布局: 200 项排布后末项有位置 (高>0 逐项累加)
		根甲.排布(0.0, 0.0, 411.0, 914.0)
		变量 末项 : 组件基类 = 内容.取子组件(199)
		打印逻辑([[末项已排布]], 末项.实际高度 > 0.0)
		打印逻辑([[末项在首项下]], 末项.上 > 内容.取子组件(0).上)
		// 语义计数: 帧含 200 子项节点
		变量 帧 : HUI语义帧 = HUI语义桥.生成帧(根甲, 空, 1.0, 411.0, 914.0, 0, 0, 0)
		打印整数([[语义节点数]], 帧.数量)
		// 移除/清空后扩容表仍可用
		内容.移除组件(内容.取子组件(0))
		打印整数([[移除后数]], 内容.取子组件数量())
		// 双窗口路由: 乙窗子项标脏只刷乙
		变量 窗口乙 : HUI窗口 = 创建 HUI窗口
		变量 根乙 : 纵向布局 = 创建 纵向布局
		变量 子乙 : 文本组件 = 创建 文本组件
		子乙.文本 = [[乙项]]
		根乙.添加组件(子乙)
		窗口乙.登记根布局(根乙)
		打印整数([[窗口数]], 组件基类.取窗口数量())
		打印逻辑([[子乙归属乙]], 子乙.取所属窗口() == 窗口乙)
		打印逻辑([[内容归属甲]], 内容.取所属窗口() == 窗口甲)
		变量 甲前 : 整数 = 窗口甲.刷新请求数
		变量 乙前 : 整数 = 窗口乙.刷新请求数
		子乙.文本 = [[乙项改]]
		打印整数([[乙差]], 窗口乙.刷新请求数 - 乙前)
		打印整数([[甲差]], 窗口甲.刷新请求数 - 甲前)
		变量 甲前二 : 整数 = 窗口甲.刷新请求数
		变量 乙前二 : 整数 = 窗口乙.刷新请求数
		内容.间距 = 4.0
		打印整数([[甲差二]], 窗口甲.刷新请求数 - 甲前二)
		打印整数([[乙差二]], 窗口乙.刷新请求数 - 乙前二)
		// 注销乙后回退最近活动 (甲), 窗口数回 1
		组件基类.注销窗口(窗口乙)
		打印整数([[注销后窗口数]], 组件基类.取窗口数量())
		打印逻辑([[当前回甲]], 组件基类.当前窗口 == 窗口甲)
		// inset 令牌: px 写入换算 dp, 同值空转不刷新
		HUI平台.设置边距px(HUI平台.边距_状态栏, 0, 63, 0, 0, 2.625)
		打印整数([[状态栏高]], (HUI平台.状态栏高 : 整数))
		HUI平台.设置边距px(HUI平台.边距_导航栏, 0, 0, 0, 42, 2.625)
		打印整数([[导航栏高]], (HUI平台.导航栏高 : 整数))
		HUI平台.设置边距px(HUI平台.边距_挖孔, 0, 84, 0, 0, 2.625)
		打印整数([[挖孔上]], (HUI平台.挖孔上边距 : 整数))
		HUI平台.设置边距px(HUI平台.边距_键盘, 0, 0, 0, 840, 2.625)
		打印整数([[键盘高]], (HUI平台.键盘高 : 整数))
		变量 甲前三 : 整数 = 窗口甲.刷新请求数
		HUI平台.设置边距px(HUI平台.边距_键盘, 0, 0, 0, 840, 2.625)
		打印整数([[同值空转差]], 窗口甲.刷新请求数 - 甲前三)
		// 深色跟随: 跟随系统家族随系统标记解析
		主题.设置家族(主题.跟随系统)
		主题.设置系统深色(真)
		打印逻辑([[系统深色]], 主题.系统深色)
		打印整数([[深色家族]], 主题.当前家族)
		打印逻辑([[是否深色]], 主题.是否深色)
		主题.设置系统深色(假)
		打印整数([[亮色家族]], 主题.当前家族)
		// 单选注册扩容: 100 个同组单选全登记互斥
		变量 单选表 : 单选框组件[100]
		变量 j : 整数 = 0
		循环(j < 100)
			变量 单 : 单选框组件 = 创建 单选框组件
			单.组名 = [[探针组]]
			单.确保初始化()
			单选表[j] = 单
			j = j + 1
		结束 循环
		变量 首单 : 单选框组件 = 单选表[0]
		变量 末单 : 单选框组件 = 单选表[99]
		首单.激活()
		末单.激活()
		打印逻辑([[单选末选中]], 末单.选中)
		打印逻辑([[单选首互斥]], 首单.选中 == 假)
		控制台.输出行([[平台探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-platform.t" \
    -o "$TMP/hui-platform" >"$TMP/hui-platform.build.log" 2>&1 || {
    echo "FAIL B7 platform probe build"; tail -5 "$TMP/hui-platform.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-platform" >"$TMP/hui-platform.out" 2>&1 || {
    echo "FAIL B7 platform probe run"; cat "$TMP/hui-platform.out"; exit 1; }
python3 - "$TMP/hui-platform.out" <<'PYEOF8' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {
 '子组件数':'200','末项在场':'1','首项在场':'1',
 '末项已排布':'1','末项在首项下':'1','移除后数':'199',
 '窗口数':'2','子乙归属乙':'1','内容归属甲':'1',
 '乙差':'1','甲差':'0','甲差二':'1','乙差二':'0',
 '注销后窗口数':'1','当前回甲':'1',
 '状态栏高':'24','导航栏高':'16','挖孔上':'32','键盘高':'320',
 '同值空转差':'0','系统深色':'1','深色家族':'3','是否深色':'1',
 '亮色家族':'2','单选末选中':'1','单选首互斥':'1',
 '平台探针':'通过'}
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
assert int(kv.get('语义节点数','0')) >= 200, kv
PYEOF8
    echo "FAIL B7 platform probe assertions"; cat "$TMP/hui-platform.out"; exit 1; }
echo "PASS B7 platform probe (200 children, dual-window routing, insets, dark follow)"

# 标识编译期校验: 重复/非法标识具名报错 (旧编译器无此
# 校验、构建成功必 FAIL 本针)
cat >"$TMP/hui-sem-dup.t" <<'TEOF'
包名 探针.重复标识
类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[a.root]]}, 根布局=真)
	变量 主布局 : 纵向布局
	@组件配置({文本=[[一]], 标识=[[a.same]]}, 父布局=主布局)
	变量 甲 : 文本组件
	@组件配置({文本=[[二]], 标识=[[a.same]]}, 父布局=主布局)
	变量 乙 : 文本组件
结束 类
类 启动类
	@静态
	方法 启动方法() : 整数
		返回 0
	结束 方法
结束 类
TEOF
cat >"$TMP/hui-sem-bad.t" <<'TEOF'
包名 探针.非法标识
类 启动窗口 : HUI窗口
	@组件配置({间距=0, 标识=[[设置.主题]]}, 根布局=真)
	变量 主布局 : 纵向布局
结束 类
类 启动类
	@静态
	方法 启动方法() : 整数
		返回 0
	结束 方法
结束 类
TEOF
for leg in dup bad; do
    if "$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
        stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
        stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
        stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
        stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
        "$TMP/hui-sem-$leg.t" -o "$TMP/hui-sem-$leg" \
        >"$TMP/hui-sem-$leg.log" 2>&1; then
        echo "FAIL $leg identifier accepted (S0)"; exit 1
    fi
done
grep -q "duplicate semantic identifier" "$TMP/hui-sem-dup.log" || {
    echo "FAIL duplicate identifier not named"; cat "$TMP/hui-sem-dup.log"; exit 1; }
grep -q "not a valid semantic identifier" "$TMP/hui-sem-bad.log" || {
    echo "FAIL invalid identifier not named"; cat "$TMP/hui-sem-bad.log"; exit 1; }
echo "PASS identifier compile-time validation (S0)"

# 阶段 C 主题完整化: 四家族探针双载体 + 状态栏避让
# dex 针 (旧树无 status_bar_height/statusOffset 必
# FAIL) + qemu 令牌/嵌套/种子/整型替换断言 (旧树无
# 样式.t/生效家族/进入子树, 编译必 FAIL)。
build_verify themeprobe examples/hui-theme/main.t
if command -v strings >/dev/null 2>&1; then
    for carrier in activity native; do
        unzip -p "$TMP/themeprobe-$carrier.apk" classes.dex >"$TMP/theme-$carrier.dex" 2>/dev/null || true
        for needle in status_bar_height getInsetsIgnoringVisibility statusOffset "hui glass backdrop"; do
            grep -aq "$needle" "$TMP/theme-$carrier.dex" || {
                echo "FAIL C $carrier dex missing $needle"; exit 1; }
        done
    done
    echo "PASS C status-bar offset needles both carriers"
    # perf: 安卓玻璃缓存命中日志针 (旧包 dex 无此串)
    grep -aq "hui glass cache hit activity" "$TMP/theme-activity.dex" || {
        echo "FAIL perf activity dex missing glass cache needle"; exit 1; }
    echo "PASS perf glass cache needle activity"
    # 帧时 (2026-12-26): 滚动捕获节流日志针 (旧包无此串)
    grep -aq "hui glass capture throttle activity" "$TMP/theme-activity.dex" || {
        echo "FAIL frame activity dex missing glass throttle needle"; exit 1; }
    echo "PASS frame glass capture throttle needle activity"
    # device129 白帧/OOM 回归针: 两遍呈现诊断串在、
    # 软件层翻转串不在 (旧 dex 反之即旧 FAIL)。
    grep -aq "hui glass pass count=" "$TMP/theme-activity.dex" || {
        echo "FAIL white-oom activity dex missing glass pass needle"; exit 1; }
    if grep -aq "hui glass software layer=" "$TMP/theme-activity.dex"; then
        echo "FAIL white-oom activity dex still toggles software layer"; exit 1; fi
    echo "PASS white-oom two-pass no software layer activity"
    # device130 抽屉模糊回归针: 呈现遍未命中诊断串
    # (旧 dex 无 presentmiss 即旧 FAIL)。
    grep -aq "presentmiss=" "$TMP/theme-activity.dex" || {
        echo "FAIL drawer-blur activity dex missing presentmiss needle"; exit 1; }
    echo "PASS drawer-blur presentmiss needle activity"
    # drawer-blur2 (2026-12-26 device130-135 抽屉面色
    # 帧): 呈现遍带捕获位图自愈采样+面色回退诊断串
    # (旧 dex 无此二串即旧 FAIL)。
    for needle in "hui glass present sample activity" "hui glass face fallback activity"; do
        grep -aq "$needle" "$TMP/theme-activity.dex" || {
            echo "FAIL drawer-blur2 activity dex missing $needle"; exit 1; }
    done
    echo "PASS drawer-blur2 present-sample needles activity"
    # drawer-blur3 (2026-12-27 device138 抽屉面色黏滞):
    # 大玻璃面路径诊断串 (旧 dex 无此串即旧 FAIL),
    # 原生载体不得含 (安卓宿主日志, 裁剪口径)。
    grep -aq "hui glass large path=" "$TMP/theme-activity.dex" || {
        echo "FAIL drawer-blur3 activity dex missing large-glass needle"; exit 1; }
    if grep -aq "hui glass large path=" "$TMP/theme-native.dex"; then
        echo "FAIL drawer-blur3 native dex contains large-glass needle"; exit 1; fi
    echo "PASS drawer-blur3 large-glass needle activity"
fi
cat >"$TMP/hui-theme.t" <<'TEOF'
包名 探针.主题

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		打印逻辑([[默认Huxer家族]], 主题.家族选择 == 主题.跟随系统 且 主题.当前家族 == 主题.HUI亮)
		打印逻辑([[默认Huxer主色]], (主题.主色 & 16777215) == 0X1763EB)
		主题.设置家族(主题.MD亮)
		打印逻辑([[MD亮主色]], (主题.主色 & 16777215) == 0X6750A4)
		打印逻辑([[MD亮背景]], (主题.背景色 & 16777215) == 0XFFFBFE)
		打印逻辑([[MD亮正文]], 主题.正文大字号 == 16.0)
		打印逻辑([[MD亮禁用]], 主题.禁用透明度 == 0.38)
		打印逻辑([[MD涟漪]], 主题.涟漪启用)
		主题.设置家族(主题.MD暗)
		打印逻辑([[MD暗主色]], (主题.主色 & 16777215) == 0XD0BCFF)
		打印逻辑([[MD暗遮罩]], (主题.遮罩色 & 16777215) == 0)
		主题.设置家族(主题.HUI亮)
		打印逻辑([[HUI亮主色]], (主题.主色 & 16777215) == 0X1763EB)
		打印逻辑([[HUI亮正文]], 主题.正文大字号 == 15.0)
		打印逻辑([[HUI亮字重]], 主题.标题字重 == 600)
		打印逻辑([[HUI亮阴影]], 主题.阴影高 == 24.0)
		打印逻辑([[玻璃模糊]], 主题.玻璃模糊栏 == 10.0 且 主题.玻璃模糊可用 == 真)
		打印逻辑([[玻璃浮层sigma]], 主题.玻璃模糊浮层 == 12.0 且 主题.是否玻璃面())
		打印逻辑([[玻璃样式派生]], 主题样式.取顶栏样式().玻璃模糊 == 10.0 且 主题样式.取对话框样式().玻璃模糊 == 12.0 且 主题样式.取提示框样式().背景色 == 主题.浮层背景色)
		主题.设置家族(主题.HUI暗)
		打印逻辑([[HUI暗主色]], (主题.主色 & 16777215) == 0X326FDC)
		打印逻辑([[HUI暗轮廓]], 主题.轮廓色 == 0X38CCDDFF)
		// 子树嵌套压栈/恢复 + 逐令牌覆盖
		主题.设置家族(主题.MD亮)
		变量 嵌套 : 纵向布局 = 创建 纵向布局
		嵌套.主题家族 = 3
		变量 已进入 : 逻辑型 = 主题.进入子树(嵌套)
		打印逻辑([[嵌套生效]], 已进入 且 主题.生效家族 == 3 且 (主题.主色 & 16777215) == 0X326FDC)
		主题.退出子树(嵌套, 已进入)
		打印逻辑([[嵌套恢复]], 主题.生效家族 == 0 且 (主题.主色 & 16777215) == 0X6750A4)
		变量 覆盖 : 纵向布局 = 创建 纵向布局
		覆盖.主题主色 = 0XFFB3261E
		变量 已进入二 : 逻辑型 = 主题.进入子树(覆盖)
		打印逻辑([[逐令牌覆盖]], 已进入二 且 (主题.主色 & 16777215) == 0XB3261E 且 (主题.背景色 & 16777215) == 0XFFFBFE)
		主题.退出子树(覆盖, 已进入二)
		// 种子色只覆盖主色
		主题.设置主题色(0XFF00696D)
		打印逻辑([[种子主色]], (主题.主色 & 16777215) == 0X00696D 且 (主题.主容器色 & 16777215) == 0XEADDFF)
		主题.设置主题色(0)
		打印逻辑([[种子清除]], (主题.主色 & 16777215) == 0X6750A4)
		// 样式整型替换无字段合并 + 家族派生
		变量 自定义 : 按钮样式 = 创建 按钮样式
		自定义.填充色 = 0XFFB3261E
		主题样式.设置按钮样式(自定义)
		打印逻辑([[整型替换]], 主题样式.取按钮样式().圆角 == 0.0)
		主题样式.清除全部覆盖()
		打印逻辑([[MD按钮派生]], 主题样式.取按钮样式().圆角 == 20.0)
		打印逻辑([[MD输入派生]], 主题样式.取输入框样式().最小高 == 56.0)
		主题.设置家族(主题.HUI亮)
		打印逻辑([[HUI按钮派生]], 主题样式.取按钮样式().圆角 == 10.0)
		打印逻辑([[HUI输入派生]], 主题样式.取输入框样式().最小高 == 40.0)
		打印逻辑([[HUI下拉派生]], 主题样式.取下拉选择样式().最小项高 == 38.0)
		控制台.输出行([[主题探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-theme.t" -o "$TMP/hui-theme" \
    >"$TMP/hui-theme.build.log" 2>&1 || {
    echo "FAIL C theme probe build"; tail -5 "$TMP/hui-theme.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-theme" >"$TMP/hui-theme.out" 2>&1 || {
    echo "FAIL C theme probe run"; cat "$TMP/hui-theme.out"; exit 1; }
python3 - "$TMP/hui-theme.out" <<'PYEOF9' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {k:'1' for k in ['默认Huxer家族','默认Huxer主色','MD亮主色','MD亮背景','MD亮正文','MD亮禁用','MD涟漪',
 'MD暗主色','MD暗遮罩','HUI亮主色','HUI亮正文','HUI亮字重','HUI亮阴影',
 '玻璃模糊','玻璃浮层sigma','玻璃样式派生','HUI暗主色','HUI暗轮廓','嵌套生效','嵌套恢复','逐令牌覆盖',
 '种子主色','种子清除','整型替换','MD按钮派生','MD输入派生','HUI按钮派生',
 'HUI输入派生','HUI下拉派生']}
exp['主题探针'] = '通过'
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF9
    echo "FAIL C theme probe assertions"; cat "$TMP/hui-theme.out"; exit 1; }
echo "PASS C theme tokens/nested/seed/style probe (29 assertions)"


# 阶段 D 性能体积: perf 探针双载体 (旧树无 examples/
# hui-perf 且无预估/缓存范围/回收 API, 构建必 FAIL) +
# 字体 mmap 针 (旧原生 so 无 mmap/munmap, 安卓窗口 so
# 恒无) + 体积预算线 + 计数器裁剪针 + qemu 缓存/虚拟
# 公式/脏矩形像素等价探针 (旧树无新 API 编译必 FAIL)。
build_verify perfprobe examples/hui-perf/main.t
# 体积预算线 (阶段 D 定线, 超线 FAIL): 基线 device95
# 计数器 70309/101105、设置 131721/156783; D 轮实测
# 计数器 70661/101954、设置 132786/158370、perf
# 93541/116607。预算留约 2% 头寸, 涨幅须逐轮报增量
# 并改线说明, 不许静默超线。阶段 F 改线: 动画时钟/
# 补间/呈现变换双后端/涟漪/浮层进出自核心可达进
# 所有包, F 轮实测计数器 80349/109917、设置
# 142205/169540、perf 100879/124645 (对 E 增量
# 约 +8~10KB, 报告逐项), 预算留约 2% 头寸。
# 2026-12-24 毛玻璃轮改线: backdrop 双后端 (原生帧
# 缓冲降采样三遍 box blur/安卓整帧离屏捕获) 经主题
# 玻璃面自核心可达进所有包 + 按钮渐变阴影/滑杆刻
# 度 thumb, 实测计数器 90885/117393、设置
# 151457/179251、perf 111156/132141 (对 F 线增量
# 约 +6~10KB), 预算留约 2% 头寸。
# 2026-12-25 双载体锯齿 AA 轮改线: 安卓窗口同步画笔恒
# 抗锯齿 + 原生分数边界/SDF 边缘覆盖 (描边内外缘/圆/
# 多边形/矩形边) + 描边圆环, 实测计数器 91834/120109、
# 设置 152596/183061、perf 111986/135770 (对毛玻璃轮
# native +2.7KB/activity +0.9KB), 预算留约 2% 头寸。
# 2026-12-25 打磨二轮改线 (仅 settings): 底栏悬浮
# 胶囊/键盘垫底/抽屉玻璃代码自底栏+抽屉可达, 设置
# 页实测 154955->155699 (+744) / 185676->186427
# (+751), 计数器 92908/120804 不变 (未用底栏裁剪
# 证明); 旧线头寸只剩 1B, 按约 2% 头寸惯例改线。
# 2026-12-25 JNI 全局引用泄漏修复轮改线: 引用计数共享
# 全局引用缓存 (identityHashCode+IsSameObject 表/票锁)
# 自 bootstrap 进所有包, 实测计数器 94865/122123、设置
# 156900/187075、perf 115743/138788 (对 AA 轮 +1.3~4.3KB,
# 含平台桥 Path/RectF 复用), 预算留约 2% 头寸。E/F 线
# 同增量上调, 复跑实测 p2 144182/172203、anim
# 125333/152583。
# judge125 三合并: 线取 JNI 线 (含打磨二增量后 settings
# 头寸约 1.4%, 合并实测超线再具名改线, 不静默)。
# perf 轮改线 (2026-12-25 卡顿治理): 玻璃 backdrop
# 缓存 (双载体) + 安卓硬件直绘出口 + 无障碍门控 +
# 画笔 diff + 度量缓存进设置包, 实测 settings
# 161647/191725, 预算留约 2% 头寸具名上调。
# polish5 合并改线 (2026-12-26, 仅 counter-activity):
# 抽屉模糊线单线 96670 (同帧放行+presentmiss 诊断),
# 键盘面板线单线未超 96700 (收键盘守卫/分发+面板液态
# 拖动), 两线合并实测 96872 超线 172, 增量为两功能
# 代码叠加非回归膨胀; 按约 2% 头寸惯例具名上调至
# 98800。其余五线合并实测均在线内不改 (counter-native
# 124019/124600 头寸仅 581, 下轮增量须留意)。
# 液态透镜改线 (2026-12-26 用户放行 iOS Liquid Glass,
# 仅 counter-native): 画液态透镜双载体真折射 (核心合成
# +光栅贴回+安卓栏区快照) +底栏膨胀弹簧, 实测
# counter 98071/125490 (基 96962/124046, 增量
# +1109/+1444), perfprobe 120991/143431 (基
# 119905/142426, +1086/+1005)。counter-native 超线
# 890 为透镜功能代码非回归膨胀, 具名上调至 125700
# (头寸 210)。settings 含底栏吃全透镜栈 (导航膨胀+
# 核心合成+双载体贴回/快照+玻璃 rim): 实测
# 168467/197815 (基 162253/191938, 增量 +6214/+5877),
# 具名上调至 169000/198500。perfprobe 两线实测在线内
# 不改。
# 帧时/收键盘改线 (2026-12-26, 仅 counter-native):
# 原生玻璃内区内联合成 (逐像素方法调用消除) + 收键盘
# 点位守卫进所有包, 实测 counter-native 126120
# (基线线 125700, 超 420 为内联代码非回归膨胀),
# 按约 2% 头寸惯例具名上调至 128600。其余五线实测
# 在线内不改 (settings 168718/198108, perfprobe
# 121456/143846, counter-activity 98480)。
# 合并 device136+137 改线 (2026-12-26, 仅 counter-
# activity): 抽屉模糊线单线 98343、帧时/收键盘线单线
# 98480 均在线内, 两线合并实测 98893 超线 93, 增量为
# 呈现自愈采样+捕获节流+点位守卫代码叠加非回归膨胀;
# 按约 2% 头寸惯例具名上调至 100900。
# 合并 device136+137 改线 (settings-activity): 帧时/
# 收键盘线单线 168718 在线内, 合并实测 169175 超线
# 175 (呈现自愈采样进设置包), 按约 2% 头寸具名上调
# 至 172600; settings-native 合并增量小在线内不改。
# drawer-blur3 改线 (2026-12-27, 仅 perfprobe-activity):
# 大玻璃面路径诊断+面色回退黏滞修复进安卓包, 实测
# 122624 超线 624 (settings-activity 169997 在线内,
# 增量 +822 为诊断日志方法+六路径调用非回归膨胀);
# 单线按约 2% 头寸惯例具名上调至 124500。
# 滚动冻结改线 (2026-12-27 帧时 B 线): 玻璃滚动冻结
# 豁免+停滚补采样+透镜合成缓存双载体进包, 实测
# settings-native 199351 (超 851)、perfprobe-activity
# 122427 (超 427) 为冻结/缓存功能代码非回归膨胀;
# 单线具名上调至 203300/124900。其余四线实测在线内
# 不改 (counter 99596/126738、settings-activity
# 170252、perfprobe-native 144360)。
# 合并139 改线 (2026-12-27, 仅 perfprobe-activity):
# 两线增量叠加 (诊断六路径+冻结/透镜缓存+待捕获优先
# 守卫), 合并实测 123243 (单线 122624/122427), 预算
# 取容纳叠加值 125700 (约 2% 头寸惯例, 非回归膨胀)。
# 其余合并实测在线内不改: counter 100298/126742、
# settings 171102/199428、perfprobe-native 144381、
# p2probe 150414/178437 (native 头寸仅 263 须留意)、
# animprobe 131126/156671。
# drawer-blur6 改线 (2026-12-27): 原始数组跨界助手
# (to/from/copy-back) + 玻璃小图诊断双载体进包, 实测
# counter 101882/127611、settings 172770/200901、
# perfprobe 124885/145328; 超线三条 (counter-activity
# +982、settings-activity +170、perfprobe-native +228)
# 为跨界功能代码非回归膨胀, 按约 2% 头寸具名上调至
# 103900/176200/148200。其余三条在线内不改。
# frame5 改线 (2026-12-27, 仅 counter-native): 原生
# 渐变底色候选带+字形裁剪跳过进包, 实测 128752
# 超线 152 为帧时功能代码非回归膨胀, 按约 2% 头寸
# 具名上调至 131300。counter-activity 102116 在线内。
# kb3 改线 (2026-12-27): 收键盘物理快照+判定日志+
# 双宿主二次强制显示进包, 实测 counter-native 128856
# (+256 超线)、perfprobe-activity 126164 (+464 超线),
# 为收键盘功能代码非回归膨胀, 具名上调至
# 129400/126700。其余四条在线内不改。
# 合并144 预算取并集 (2026-12-27): counter-native
# 取 frame5 线 131300 (kb3 线 129400 并入其内, 叠加
# 实测复核见 merge144 报告, 超线才再具名上调),
# perfprobe-activity 取 kb3 线 126700。
# frame6 改线 (2026-12-28, settings-native/perfprobe-
# native): 合 main c12bd82 (静态 @code 胶水) + 节拍
# floor/三缓冲/路由诊断进原生包, 实测 settings-native
# 203999 超 699、perfprobe-native 148382 超 182, 为
# 功能代码非回归膨胀, 按约 2% 头寸具名上调至
# 208100/151400。其余四条实测在线内不改 (counter
# 103398/130358、settings-activity 174406、
# perfprobe-activity 126684)。
# kb4 改线 (2026-12-28, 仅 settings-native): 合并
# main c12bd82 (静态 @code 常量/holder) + mask 守卫
# 前镜像进包, 实测 203467 超线 167 (merge144
# 203041), 为主线修复代码非回归膨胀, 按约 2%
# 头寸具名上调至 207500。
# merge145 预算取并集 (2026-12-28): settings-native
# 取 frame6 208100 (高于 kb4 207500), perfprobe-
# native 取 frame6 151400; 两线功能代码叠加实测
# 复核见 merge145 报告, 超线才再具名上调。
# kb5 改线 (2026-12-28, 仅 counter-activity): 焦点
# 来源标记+键盘触摸日志进包, 实测 104210 超 310
# (merge145 103398), 为定因诊断代码非回归膨胀,
# 按约 2% 头寸具名上调至 106300; counter-native
# 实测 131349 超 49 同因上调至 134000;
# perfprobe-activity 实测 127489 超 789 同因上调
# 至 130000。settings 双载体/perfprobe-native 在线内。
# frame7 改线 (2026-12-28, 仅 perfprobe-activity):
# 绘制溢出声明+子树压带查询+缘带计数进双载体包
# (安卓平移恒假不执行但代码在包内), 实测 126972
# 超 272, 为功能代码非回归膨胀, 具名上调至
# 127300。其余五条实测在线内不改 (counter
# 103645/130791、settings 175079/204942、
# perfprobe-native 148712)。
# merge146 预算取并集 (2026-12-28): counter 双载体
# 取 kb5 106300/134000, perfprobe-activity 取 kb5
# 130000 (高于 frame7 127300); 两线叠加实测复核见
# merge146 报告, 超线才再具名上调。
# kb6 改线 (2026-12-28, 仅 settings-activity): 无障碍
# 焦点独立字段+清焦解耦+kept_input 诊断日志进包,
# 实测 176489 超 289 (merge146 176194 距线仅 6 B),
# 为 device146 定因修复代码非回归膨胀, 按约 2%
# 头寸具名上调至 179800。其余五条实测在线内不改
# (counter 104758/131958 先行复核, settings-native/
# perfprobe 待本轮全跑复核)。
# frame8 改线 (2026-12-28, 仅 settings-activity):
# 非对称溢出声明+子树压界查询+露出带扩带计数进
# 双载体包 (安卓平移恒假不执行但代码在包内),
# 实测 177509 超线 1309 (merge146 176194 距线
# 仅 6B), 为功能代码非回归膨胀, 按约 2% 头寸
# 具名上调至 181100。其余预算实测在线内不改
# (counter 104916/132422)。
# merge147 预算取并集 (2026-12-28): settings-activity
# 两线 179800/181100 取高 181100 (两线代码叠加,
# 合并实测见 merge147 报告, 超线才再具名上调);
# p2probe-native 取 frame8 189100。kb6 原行
# "settings-activity 179800" 已被并集行取代。
# frame9 改线 (2026-12-28, counter-native/perfprobe-
# native): 裁剪外早退+阴影条求交+玻璃贴回行拷贝
# 原语+帧分解日志进原生包, 实测 counter-native
# 134056 超 56、perfprobe-native 152138 超 738,
# 为 device148 scroll 中位修复/分解代码非回归
# 膨胀, 按约 2% 头寸具名上调至 136700/155200;
# settings-native 实测 209031 超 931 同因上调至
# 212300。其余三条待本轮全跑复核, 超线再具名。
# frame11 改线 (2026-12-29, 仅 settings-native):
# route5 条带帧+拇指并集重绘+route 成本 decomp
# 进原生包实测 212651 超 351, 修复/定因代码非
# 回归膨胀, 按约 2% 头寸具名上调至 216900。
# frame12 改线 (2026-12-29, counter-native): 钳制
# 条带帧守卫+偏移登记+route2 子成本分段计数进
# 原生包实测 137035 超 335, 修复/定因代码非回归
# 膨胀, 按约 2% 头寸具名上调至 139800;
# perfprobe-native 实测 155600 超 400 同因上调至 158700。
for spec in "counter-activity 106300" "counter-native 139800" \
    "settings-activity 181100" "settings-native 216900" \
    "perfprobe-activity 130000" "perfprobe-native 158700"; do
    set -- $spec
    size=$(wc -c <"$TMP/$1.apk")
    if [ "$size" -gt "$2" ]; then
        echo "FAIL D budget $1 $size > $2"; exit 1
    fi
    echo "PASS D budget $1 $size <= $2"
done
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/perfprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/perf.so" 2>/dev/null || true
    for needle in 性能探针 跳到500 "回收=" mmap munmap; do
        grep -aq "$needle" "$TMP/perf.so" || {
            echo "FAIL D perf native so missing $needle"; exit 1; }
    done
    unzip -p "$TMP/perfprobe-activity.apk" "lib/arm64-v8a/libp1.so" >"$TMP/perf-activity.so" 2>/dev/null || true
    for banned in mmap munmap HYZhengYuan; do
        if grep -aq "$banned" "$TMP/perf-activity.so"; then
            echo "FAIL D perf activity so contains $banned"; exit 1
        fi
    done
    # 裁剪粒度: 计数器只用布局/文本/按钮, 未用组件/
    # 图片解码/图标/呈现字符串不得进包 (so+dex 双查)。
    # drawBitmap/createBitmap 自 2026-12-24 毛玻璃轮
    # 起经主题玻璃面自核心可达 (安卓整帧离屏捕获),
    # 不再是未用针, 移出禁用表。
    for carrier in activity native; do
        unzip -p "$TMP/counter-$carrier.apk" "lib/arm64-v8a/libp1.so" >"$TMP/counter-$carrier.so" 2>/dev/null || true
        unzip -p "$TMP/counter-$carrier.apk" classes.dex >"$TMP/counter-$carrier.dex" 2>/dev/null || true
        for banned in PNG 图片 图标 虚拟列表 对话框 下拉 输入框 抽屉 解码 进度 滑杆 复选 标签页 分页; do
            if grep -aq "$banned" "$TMP/counter-$carrier.so" || grep -aq "$banned" "$TMP/counter-$carrier.dex"; then
                echo "FAIL D counter $carrier contains unused $banned"; exit 1
            fi
        done
    done
    grep -aq mmap "$TMP/counter-native.so" || {
        echo "FAIL D counter native so missing mmap font path"; exit 1; }
    if grep -aq mmap "$TMP/counter-activity.so"; then
        echo "FAIL D counter activity so contains mmap"; exit 1
    fi
    echo "PASS D perf/mmap/trimming needles"
fi
cat >"$TMP/hui-perf.t" <<'TEOF'
包名 探针.性能

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 画笔(颜色 : 整数, 字号 : 小数) : HUI画笔
		变量 笔 : HUI画笔 = 创建 HUI画笔
		笔.颜色值 = 颜色
		笔.文字大小 = 字号
		笔.类型 = HUI画笔.类型_填充
		笔.宽度 = 1.0
		返回 笔
	结束 方法

	// 场景: alpha 圆角 + 不透明矩形 + 文字, 横坐标参数化。
	@静态
	方法 绘场景(画布 : HUI光栅画布, 横 : 小数)
		画布.画圆角矩形(横, 10.0, 60.0, 40.0, 8.0, 8.0, 画笔(HUI颜色.修改透明度(0XFF1763EB, 128), 16.0))
		画布.画矩形(横 + 8.0, 56.0, 30.0, 12.0, 画笔(0XFFB3261E, 16.0))
		画布.画文字(横 + 8.0, 16.0, [[HUI]], 画笔(0XFF1C1B1F, 16.0))
	结束 方法

	@静态
	方法 像素相同(甲 : HUI光栅画布, 乙 : HUI光栅画布) : 逻辑型
		变量 甲像素 : 整数[] = 甲.取像素()
		变量 乙像素 : 整数[] = 乙.取像素()
		变量 i : 整数 = 0
		循环(i < 120 * 80)
			如果 甲像素[i] != 乙像素[i] 则
				返回 假
			结束 如果
			i = i + 1
		结束 循环
		返回 真
	结束 方法

	@静态
	方法 启动方法() : 整数
		// 文本宽缓存: 同键二次命中, 主题变化代次失效,
		// 600 异文本填满 512 条目后有淘汰。
		变量 宽一 : 小数 = HUI绘制工具.测量文本宽度([[性能探针文本]], 16.0, 假)
		变量 命中前 : 整数 = HUI绘制工具.宽缓存命中
		变量 宽二 : 小数 = HUI绘制工具.测量文本宽度([[性能探针文本]], 16.0, 假)
		打印逻辑([[宽缓存命中]], 宽一 == 宽二 且 HUI绘制工具.宽缓存命中 == 命中前 + 1)
		主题.设置家族(主题.MD暗)
		变量 未命中前 : 整数 = HUI绘制工具.宽缓存未命中
		变量 宽三 : 小数 = HUI绘制工具.测量文本宽度([[性能探针文本]], 16.0, 假)
		打印逻辑([[宽缓存代次失效]], 宽三 == 宽一 且 HUI绘制工具.宽缓存未命中 == 未命中前 + 1)
		主题.设置家族(主题.MD亮)
		变量 i : 整数 = 0
		循环(i < 600)
			变量 宽 : 小数 = HUI绘制工具.测量文本宽度([[条目]] + i.到文本(), 14.0, 假)
			如果 宽 < 0.0 则
				宽 = 0.0
			结束 如果
			i = i + 1
		结束 循环
		打印逻辑([[宽缓存淘汰]], HUI绘制工具.宽缓存淘汰 > 0)
		// 测量四槽: 四组约束轮换后首组仍命中 (旧双槽
		// 第三组写入即踢首组)。
		变量 文本一 : 文本组件 = 创建 文本组件
		文本一.文本 = [[测量缓存]]
		文本一.测量(360.0, 0.0)
		文本一.测量(320.0, 0.0)
		文本一.测量(280.0, 0.0)
		文本一.测量(240.0, 0.0)
		变量 测命中前 : 整数 = 组件基类.测量缓存命中
		文本一.测量(360.0, 0.0)
		打印逻辑([[测量四槽]], 组件基类.测量缓存命中 == 测命中前 + 1)
		// 虚拟列表公式 (视口 560/项高 56/缓存 280)。
		变量 列表 : 虚拟列表 = 创建 虚拟列表
		列表.项目数量 = 1000
		列表.排布(0.0, 0.0, 360.0, 560.0)
		打印逻辑([[列表初始缓存]], 列表.缓存首索引 == 0 且 列表.缓存末索引 == 15)
		列表.滚动偏移 = 5620.0
		打印逻辑([[列表可见]], 列表.锚点索引 == 100 且 列表.可见首索引 == 100 且 列表.可见末索引 == 110)
		打印逻辑([[列表缓存区]], 列表.缓存首索引 == 95 且 列表.缓存末索引 == 115)
		打印逻辑([[列表回收]], 列表.回收计数 == 16)
		列表.预估项目高度 = 72.0
		打印逻辑([[列表锚定]], 列表.锚点索引 == 100 且 列表.滚动偏移 == 7220.0)
		列表.滚动到项目(500, 1)
		打印逻辑([[列表对齐居中]], 列表.滚动偏移 == 35756.0 且 列表.可见首索引 <= 500 且 列表.可见末索引 >= 500)
		列表.缓存范围 = 0.0
		打印逻辑([[列表零缓存]], 列表.缓存首索引 == 列表.可见首索引)
		// 虚拟网格锚定/预估行高。
		变量 网格 : 虚拟网格 = 创建 虚拟网格
		网格.列数 = 3
		网格.项目数量 = 300
		网格.项目高度 = 64.0
		网格.项目间距 = 8.0
		网格.排布(0.0, 0.0, 360.0, 360.0)
		网格.滚动到项目(99, 0)
		打印逻辑([[网格锚点]], 网格.锚点索引 == 99 且 网格.可见首索引 == 99)
		网格.预估行高 = 80.0
		打印逻辑([[网格预估锚定]], 网格.锚点索引 == 99)
		网格.列数 = 2
		打印逻辑([[网格列数锚定]], 网格.可见首索引 <= 99 且 网格.可见末索引 >= 99)
		// 脏矩形像素等价 (D2 探针, 不启用产品路径):
		// 甲全量新场景; 乙旧场景+脏区恢复底重绘;
		// 丙负例不恢复底 alpha 叠绘必不等。
		变量 甲 : HUI光栅画布 = 创建 HUI光栅画布
		甲.设置表面(120, 80, 1.0, 0, 0)
		甲.填充(0XFFFFFFFF)
		绘场景(甲, 30.0)
		变量 乙 : HUI光栅画布 = 创建 HUI光栅画布
		乙.设置表面(120, 80, 1.0, 0, 0)
		乙.填充(0XFFFFFFFF)
		绘场景(乙, 10.0)
		乙.保存状态()
		乙.裁剪矩形(8.0, 8.0, 84.0, 62.0)
		乙.画矩形(8.0, 8.0, 84.0, 62.0, 画笔(0XFFFFFFFF, 16.0))
		绘场景(乙, 30.0)
		乙.恢复状态()
		打印逻辑([[脏区等价]], 像素相同(甲, 乙))
		变量 丙 : HUI光栅画布 = 创建 HUI光栅画布
		丙.设置表面(120, 80, 1.0, 0, 0)
		丙.填充(0XFFFFFFFF)
		绘场景(丙, 10.0)
		丙.保存状态()
		丙.裁剪矩形(8.0, 8.0, 84.0, 62.0)
		绘场景(丙, 30.0)
		丙.恢复状态()
		打印逻辑([[脏区负例不等]], 像素相同(甲, 丙) == 假)
		控制台.输出行([[性能探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-perf.t" -o "$TMP/hui-perf" \
    >"$TMP/hui-perf.build.log" 2>&1 || {
    echo "FAIL D perf probe build"; tail -5 "$TMP/hui-perf.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-perf" >"$TMP/hui-perf.out" 2>&1 || {
    echo "FAIL D perf probe run"; cat "$TMP/hui-perf.out"; exit 1; }
python3 - "$TMP/hui-perf.out" <<'PYEOF10' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {k:'1' for k in ['宽缓存命中','宽缓存代次失效','宽缓存淘汰',
 '测量四槽','列表初始缓存','列表可见','列表缓存区','列表回收',
 '列表锚定','列表对齐居中','列表零缓存','网格锚点','网格预估锚定',
 '网格列数锚定','脏区等价','脏区负例不等']}
exp['性能探针'] = '通过'
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF10
    echo "FAIL D perf probe assertions"; cat "$TMP/hui-perf.out"; exit 1; }
echo "PASS D cache/virtual/dirty-rect probe (16 assertions)"


# 阶段 E P2 组件: p2 探针双载体 (旧树无 examples/hui-p2
# 且无扩展.t 组件, 构建必 FAIL) + 源码针 (15 件组件类/
# 槽位/工具提示长按仲裁) + qemu 逻辑探针 (旧树无新 API
# 编译必 FAIL)。
build_verify p2probe examples/hui-p2/main.t
# F 轮改线: p2 实测 128704/156398 (动画核心可达增量)。
# 2026-12-24 合并设计器修复改线: edge-to-edge insets
# 避让进所有包, D 实测计数器 82445/112188、设置
# 144886/172541、perf 103232/126879 (+2~2.7KB), 各预算
# 线同步上调约 2% 头寸, 不静默超线。
# 毛玻璃轮改线: p2 实测 139784/165179。
# AA 轮改线: p2 实测 140644/168701, 预算约 2% 头寸。
# perf 轮改线: p2 实测 146850/175122 (玻璃缓存等增量)。
# drawer-blur3 改线 (2026-12-27, 仅 p2probe-activity):
# 大玻璃面诊断+黏滞修复实测 149930 超线 130, 具名
# 上调至 152800 (约 2% 头寸); native 177805 在线内。
# frame3 改线 (2026-12-27, 仅 p2probe-native): 透镜
# 全分辨率贴回缓存+冻结计数/日志实测 178833 超线
# 133 (合并139 头寸仅 263), 具名上调至 179500。
# frame4 改线 (2026-12-27, 仅 p2probe-native): 分离
# 面登记+停滚延后+阴影环带+写入计数进包实测
# 179777 超线 277 (基 merge142 179256, 增量 +521
# 为帧时功能代码非回归膨胀), 按约 2% 头寸惯例
# 具名上调至 183400。其余预算线实测在线内不改
# (counter 102040/128117、settings 173011/201453、
# perfprobe 125107/145822、p2probe-activity 152232)。
# kb3 改线 (2026-12-27, 仅 p2probe-activity): 收键盘
# 物理快照+判定日志+二次强制实测 152957 超 157,
# 具名上调至 153800; native 180549 在线内不改。
# kb5 改线 (2026-12-28, 仅 p2probe-activity): 焦点
# 来源标记+键盘触摸日志实测 154453 超 653, 具名
# 上调至 157600; native 183170 在线内不改。
# frame7 改线 (2026-12-28, 仅 p2probe-activity):
# 绘制溢出声明+压带查询进包实测 154184 超 384,
# 功能代码非回归膨胀, 具名上调至 154600;
# native 182895 在线内不改。
# merge146 预算取并集 (2026-12-28): p2probe-activity
# 取 kb5 157600 (高于 frame7 154600), native 两线
# 同 183400; 但两线代码叠加实测 native 183870 超
# 470 (kb5 183170 + frame7 增量, 非回归膨胀), 具名
# 上调至 185000。settings-activity 叠加实测 176194
# 距线 176200 仅 6 B, 在线内不改, 下轮增码先看它。
# frame8 改线 (2026-12-28, 仅 p2probe-native):
# 非对称溢出+压界查询+stats 豁免保留串进包实测
# 185399 超线 399 (merge146 183870), 功能/诊断
# 代码非回归膨胀, 按约 2% 头寸具名上调至 189100。
# frame11 改线 (2026-12-29, 仅 p2probe-native):
# route5 条带帧+拇指并集重绘+route 成本 decomp
# 进原生包实测 190392 超 1292, 同 settings-native
# 具名上调至 194200; activity 157424 在线内。
for spec in "p2probe-activity 157600" "p2probe-native 194200"; do
    set -- $spec
    size=$(wc -c <"$TMP/$1.apk")
    if [ "$size" -gt "$2" ]; then
        echo "FAIL E budget $1 $size > $2"; exit 1
    fi
    echo "PASS E budget $1 $size <= $2"
done
for needle in "类 流式布局" "类 范围滑杆" "类 数字步进框" \
    "类 日期选择" "类 时间选择" "类 树视图" "类 面包屑" \
    "类 分栏布局" "类 停靠布局" "类 导航面板" "类 抽屉布局" \
    "类 文本选择区" "类 下拉刷新" "类 索引页"; do
    grep -q "$needle" stdlib-t-hui/扩展.t || {
        echo "FAIL E missing $needle (stage E)"; exit 1; }
done
grep -q "属性写 槽位" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL E missing slot property (stage E)"; exit 1; }
grep -q "属性写 工具提示" stdlib-t-hui/动画.t stdlib-t-hui/核心.t || {
    echo "FAIL E missing tooltip property (stage E)"; exit 1; }
grep -q "长按仲裁 (阶段 E)" stdlib-t-hui/平台桥.t || {
    echo "FAIL E missing tooltip long-press arbitration (stage E)"; exit 1; }
if command -v strings >/dev/null 2>&1; then
    for carrier in activity native; do
        unzip -p "$TMP/p2probe-$carrier.apk" "lib/arm64-v8a/libp1.so" >"$TMP/p2-$carrier.so" 2>/dev/null || true
        for needle in 长按我看提示 停靠左 索引页第一页 下拉刷新区第一行; do
            grep -aq "$needle" "$TMP/p2-$carrier.so" || {
                echo "FAIL E p2 $carrier so missing $needle"; exit 1; }
        done
        # 裁剪: 计数器不含 P2 组件字符串。
        for banned in 流式行 范围滑杆 数字步进 日期选择 树视图 面包屑 分栏 停靠 导航面板 抽屉 文本选择 下拉刷新 索引页; do
            if grep -aq "$banned" "$TMP/counter-$carrier.so" || grep -aq "$banned" "$TMP/counter-$carrier.dex"; then
                echo "FAIL E counter $carrier contains unused $banned"; exit 1
            fi
        done
    done
    echo "PASS E p2 needles + counter trimming"
fi
cat >"$TMP/hui-p2.t" <<'TEOF'
包名 探针.P2

类 启动类
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			控制台.输出行(名 + [[=1]])
		否则
			控制台.输出行(名 + [[=0]])
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 流 : 流式布局 = 创建 流式布局
		流.间距 = 8.0
		变量 甲 : 文本组件 = 创建 文本组件
		甲.文本 = [[甲]]
		甲.宽度 = 100.0
		甲.高度 = 30.0
		流.添加组件(甲)
		变量 乙 : 文本组件 = 创建 文本组件
		乙.文本 = [[乙]]
		乙.宽度 = 100.0
		乙.高度 = 30.0
		流.添加组件(乙)
		变量 丙 : 文本组件 = 创建 文本组件
		丙.文本 = [[丙]]
		丙.宽度 = 100.0
		丙.高度 = 30.0
		流.添加组件(丙)
		流.排布(0.0, 0.0, 220.0, 200.0)
		打印逻辑([[流式换行]], 流.行数 == 2 且 丙.上 > 甲.上 且 乙.左 == 108.0)
		变量 范 : 范围滑杆 = 创建 范围滑杆
		范.最小间隔 = 10.0
		范.起始值 = 95.0
		打印逻辑([[范围间隔]], 范.结束值 - 范.起始值 >= 10.0 且 范.取语义子项总数() == 2)
		变量 步 : 数字步进框 = 创建 数字步进框
		步.最小值 = 0.0
		步.最大值 = 10.0
		步.值 = 10.0
		步.回绕 = 真
		步.步进调整(1.0)
		打印逻辑([[步进回绕]], 步.值 == 0.0 且 P2工具.格式化定点(3.14159, 2) == [[3.14]] 且 P2工具.格式化定点(3.146, 2) == [[3.15]])
		打印逻辑([[日期星期]], P2工具.星期(2026, 12, 23) == 3 且 P2工具.当月天数(2024, 2) == 29)
		变量 日选 : 日期选择 = 创建 日期选择
		日选.年 = 2026
		日选.月 = 12
		日选.日 = 31
		日选.移日(1)
		打印逻辑([[日期跨年]], 日选.年 == 2027 且 日选.月 == 1 且 日选.日 == 1 且 日选.取语义子项总数() == 31)
		变量 时选 : 时间选择 = 创建 时间选择
		时选.时 = 23
		时选.分 = 55
		时选.分钟步进 = 5
		时选.步进列(1, 1)
		打印逻辑([[时间回绕]], 时选.分 == 0 且 时选.取时间文本() == [[23:00]])
		变量 树探 : 树视图 = 创建 树视图
		变量 根 : 树节点 = 树探.添加根节点([[根]])
		变量 子一 : 树节点 = 根.添加子节点([[子一]])
		根.添加子节点([[子二]])
		子一.添加子节点([[孙]])
		变量 树前 : 逻辑型 = 树探.可见行数 == 1
		根.展开 = 真
		子一.展开 = 真
		打印逻辑([[树展开]], 树前 且 树探.可见行数 == 4 且 树探.取语义子项角色(0) == HUI语义.树项)
		变量 包屑 : 面包屑 = 创建 面包屑
		包屑.选项 = [[一|二|三|四|五]]
		包屑.最大可见项 = 3
		打印逻辑([[面包屑折叠]], 包屑.显示数量() == 3 且 包屑.显示索引(1) == -2 且 包屑.显示索引(2) == 4)
		变量 栏 : 分栏布局 = 创建 分栏布局
		变量 栏左 : 文本组件 = 创建 文本组件
		栏左.文本 = [[左]]
		栏.添加组件(栏左)
		变量 栏右 : 文本组件 = 创建 文本组件
		栏右.文本 = [[右]]
		栏.添加组件(栏右)
		栏.第一栏尺寸 = 1000.0
		栏.排布(0.0, 0.0, 360.0, 140.0)
		打印逻辑([[分栏钳制]], 栏.第一栏实际尺寸 == 300.0 且 栏右.左 == 312.0)
		变量 停 : 停靠布局 = 创建 停靠布局
		变量 停左 : 文本组件 = 创建 文本组件
		停左.文本 = [[停左]]
		停.停靠(停左, HUI停靠位置.左, 80.0)
		变量 停填 : 文本组件 = 创建 文本组件
		停填.文本 = [[填充]]
		停.停靠(停填, HUI停靠位置.填充, 0.0)
		停.排布(0.0, 0.0, 360.0, 140.0)
		打印逻辑([[停靠切边]], 停左.实际宽度 == 80.0 且 停填.左 == 80.0 且 停填.实际宽度 == 280.0)
		控制台.输出行([[P2探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
cat >"$TMP/hui-p2b.t" <<'TEOF'
包名 探针.P2

类 启动类
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			控制台.输出行(名 + [[=1]])
		否则
			控制台.输出行(名 + [[=0]])
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 导航 : 导航面板 = 创建 导航面板
		导航.选项 = [[首页|文件|设置]]
		导航.展开 = 假
		变量 导航宽 : 逻辑型 = 导航.测量内容宽度(0.0) == 72.0 且 导航.取语义子项总数() == 3
		导航.展开 = 真
		导航.排布(0.0, 0.0, 260.0, 224.0)
		导航.处理触摸(HUI触摸.按下, 130.0, 60.0)
		导航.处理触摸(HUI触摸.抬起, 130.0, 60.0)
		变量 导航选一 : 逻辑型 = 导航.选中索引 == 1
		导航.处理触摸(HUI触摸.按下, 130.0, 100.0)
		导航.处理触摸(HUI触摸.抬起, 130.0, 100.0)
		打印逻辑([[导航面板]], 导航宽 且 导航选一 且 导航.选中索引 == 2)
		变量 抽屉 : 抽屉布局 = 创建 抽屉布局
		变量 内容 : 文本组件 = 创建 文本组件
		内容.文本 = [[内容]]
		内容.槽位 = 0
		抽屉.添加组件(内容)
		变量 屉 : 文本组件 = 创建 文本组件
		屉.文本 = [[抽屉]]
		屉.槽位 = 1
		抽屉.添加组件(屉)
		抽屉.排布(0.0, 0.0, 360.0, 600.0)
		变量 抽屉关 : 逻辑型 = 屉.可见 == 假
		抽屉.打开 = 真
		抽屉.排布(0.0, 0.0, 360.0, 600.0)
		打印逻辑([[抽屉槽位]], 抽屉关 且 屉.可见 且 屉.实际宽度 == 280.0)
		变量 选区 : 文本选择区 = 创建 文本选择区
		选区.文本 = [[hello world]]
		选区.选词(7)
		打印逻辑([[选择区选词]], 选区.选中文本 == [[world]] 且 选区.取语义选区起() == 6)
		变量 刷 : 下拉刷新 = 创建 下拉刷新
		刷.触发刷新()
		变量 刷中 : 逻辑型 = 刷.刷新中
		刷.刷新中 = 假
		打印逻辑([[下拉刷新]], 刷中 且 刷.刷新中 == 假 且 刷.可否滚动方向(0, -1))
		变量 页探 : 索引页 = 创建 索引页
		变量 页一 : 文本组件 = 创建 文本组件
		页一.文本 = [[一]]
		页探.添加组件(页一)
		变量 页二 : 文本组件 = 创建 文本组件
		页二.文本 = [[二]]
		页探.添加组件(页二)
		页探.排布(0.0, 0.0, 360.0, 80.0)
		变量 页前 : 逻辑型 = 页一.可见 且 页二.可见 == 假
		页探.选中索引 = 1
		页探.排布(0.0, 0.0, 360.0, 80.0)
		打印逻辑([[索引页]], 页前 且 页二.可见 且 页一.可见 == 假)
		变量 提示按钮 : 按钮组件 = 创建 按钮组件
		提示按钮.文本 = [[按钮]]
		提示按钮.工具提示 = [[提示文本]]
		打印逻辑([[工具提示语义]], 提示按钮.取语义提示() == [[提示文本]] 且 (提示按钮.取语义动作() & HUI语义动作.长按) != 0)
		控制台.输出行([[P2探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-p2.t" -o "$TMP/hui-p2" \
    >"$TMP/hui-p2.build.log" 2>&1 || {
    echo "FAIL E p2 probe build"; tail -5 "$TMP/hui-p2.build.log"; exit 1; }
# 探针拆两二进制 (阶段 F): 单二进制 .data+.bss 跨页
# 边界时 qemu 用户态映射缺页段错误 (si_addr 恰页界,
# 真机 Android linker 不受此限), 拆分后各自不跨界。
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-p2b.t" -o "$TMP/hui-p2b" \
    >"$TMP/hui-p2b.build.log" 2>&1 || {
    echo "FAIL E p2b probe build"; tail -5 "$TMP/hui-p2b.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-p2" >"$TMP/hui-p2.out" 2>&1 || {
    echo "FAIL E p2 probe run"; cat "$TMP/hui-p2.out"; exit 1; }
qemu-aarch64 "$TMP/hui-p2b" >>"$TMP/hui-p2.out" 2>&1 || {
    echo "FAIL E p2b probe run"; cat "$TMP/hui-p2.out"; exit 1; }
python3 - "$TMP/hui-p2.out" <<'PYEOF11' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {k:'1' for k in ['流式换行','范围间隔','步进回绕','日期星期',
 '日期跨年','时间回绕','树展开','面包屑折叠','分栏钳制','停靠切边',
 '导航面板','抽屉槽位','选择区选词','下拉刷新','索引页','工具提示语义']}
exp['P2探针'] = '通过'
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF11
    echo "FAIL E p2 probe assertions"; cat "$TMP/hui-p2.out"; exit 1; }
echo "PASS E p2 components probe (16 assertions)"

# 阶段 F 动画与状态绑定: 动画探针双载体 (旧树无
# examples/hui-animation 且无 动画.t, 构建必 FAIL) +
# 源码针 (时钟/补间/呈现变换/绑定/涟漪/浮层进出/
# 缺字图标/滚动清底/区域提交停用) + qemu 虚拟时钟
# 时序+绑定+变换像素+滚动大步进等价探针 (旧树无新
# API 编译必 FAIL; 滚动清底旧路差异 11515 必 FAIL)。
build_verify animprobe examples/hui-animation/main.t
# 毛玻璃轮改线: anim 预估同增量上调约 2% 头寸。
# 打磨批 (滚动条淡出/标签页家族口径/图片 SDF 覆盖)
# 实测 activity 123415, 上调至 124000 留约 0.5% 头寸。
# 白帧/OOM 两遍呈现+诊断实测 activity 127546, 上调至 128000。
# drawer-kb 陈旧槽+祖先守卫实测 128070 超 70, 上调至 129000。
# drawer-blur2 呈现自愈采样+宽松陈旧+诊断实测 129026 超 26, 上调至 130000。
# 帧时/收键盘 (2026-12-26): 捕获节流+点位守卫实测
# activity 129198 超 198, 具名上调至 131800 (约 2%
# 头寸); native 155924 在线内不改 (头寸仅 76)。
# 合并 device136+137 (2026-12-26): 两增量叠加取 B 线
# 131800 容纳合并增量 (A 线 130000 不足), 合并实测
# 见 hui-merge136137 报告; counter-native 取 B 线 128600。
# 滚动冻结改线 (2026-12-27 帧时 B 线, 仅 animprobe-
# native): 冻结/透镜缓存代码进动画包, 实测 156649
# 超 649 (原头寸仅 32), 按约 2% 头寸具名上调至
# 159800; animprobe-activity 130240 在线内不改。
# drawer-blur6 改线 (2026-12-27, 仅 animprobe-activity):
# 原始数组跨界助手进包实测 132577 超 777, 按约 2%
# 头寸具名上调至 135200; native 157513 在线内不改。
# frame6 改线 (2026-12-28, 仅 animprobe-native): 合
# main c12bd82 + 节拍/三缓冲/路由诊断进原生包实测
# 160671 超 871, 功能代码非回归膨胀, 按约 2% 头寸
# 具名上调至 163900; activity 134122 在线内不改。
# kb4 改线 (2026-12-28, 仅 animprobe-native): 合并
# main c12bd82 + mask 守卫前镜像进包, 实测 160109
# 超线 309 (merge144 159698), 主线修复代码非回归
# 膨胀, 按约 2% 头寸具名上调至 163300。
# merge145 预算取并集 (2026-12-28): animprobe-native
# 取 frame6 163900 (高于 kb4 163300), 两线叠加实测
# 复核见 merge145 报告, 超线才再具名上调。
# merge146 改线 (2026-12-28, 仅 animprobe-activity):
# kb5 caller 标记 + frame7 缘带条件代码叠加实测
# 135534 超 334, 诊断/功能代码非回归膨胀, 具名
# 上调至 136800; native 162160 在线内不改。
# frame9 改线 (2026-12-28, 仅 animprobe-native):
# 裁剪外早退+行拷贝原语+帧分解进原生包实测
# 164943 超 1043, 同 D 段 frame9 具名上调至
# 167300; activity 136721 在线内不改。
# frame10 改线 (2026-12-29, 仅 animprobe-activity):
# 全绘来源计数+刷新延后+decomp 双行实测 activity
# 137300 超 500 (native 166675 在 167300 内不改),
# 定因/修复代码非回归膨胀, 具名上调至 139800。
# frame11 改线 (2026-12-29, 仅 animprobe-native):
# route5+拇指并集+route 成本 decomp 进原生包
# 实测 168047 超 747, 具名上调至 171400;
# activity 137605 在 139800 内不改。
for spec in "animprobe-activity 139800" "animprobe-native 171400"; do
    set -- $spec
    size=$(wc -c <"$TMP/$1.apk")
    if [ "$size" -gt "$2" ]; then
        echo "FAIL F budget $1 $size > $2"; exit 1
    fi
    echo "PASS F budget $1 $size <= $2"
done
for needle in "类 HUI动画时钟" "类 HUI补间控制器" "类 HUI缓动" \
    "方法 弹簧到" "类 HUI整数状态" "方法 绑定到文本" \
    "方法 绑定到可见" "方法 绑定到进度"; do
    grep -q "$needle" stdlib-t-hui/动画.t || {
        echo "FAIL F missing $needle in 动画.t"; exit 1; }
done
for spec in "方法 绘制呈现|stdlib-t-hui/核心.t" \
    "方法 命中呈现|stdlib-t-hui/核心.t" \
    "方法 动画到不透明度|stdlib-t-hui/核心.t" \
    "方法 开始呈现变换|stdlib-t-hui/核心.t" \
    "方法 开始呈现变换|stdlib-t-hui/光栅.t" \
    "方法 合成图层|stdlib-t-hui/光栅.t" \
    "方法 开始呈现变换|stdlib-t-hui/平台桥.t" \
    "方法 完成关闭浮层|stdlib-t-hui/平台桥.t" \
    "HUI动画时钟.帧推进|stdlib-t-hui/平台桥.t" \
    "方法 启动状态层动画|stdlib-t-hui/按钮.t" \
    "同步相位|stdlib-t-hui/展示.t" \
    "播放浮层进入|stdlib-t-hui/导航.t" \
    "播放浮层退出|stdlib-t-hui/呈现.t" \
    "登记([[减少]]|stdlib-t-hui/图标.t" \
    "非平移路|stdlib-t-hui/滚动.t" \
    "区域提交停用|stdlib-t-hui/平台桥.t"; do
    needle=${spec%%|*}; file=${spec##*|}
    grep -qF "$needle" "$file" || {
        echo "FAIL F missing $needle in $file"; exit 1; }
done
# 缺字方框不得回归: 步进/时间不得再用缺字字形字符。
if grep -qF "[[−]]" stdlib-t-hui/扩展.t || grep -qF "[[⌃]]" stdlib-t-hui/扩展.t || grep -qF "[[⌄]]" stdlib-t-hui/扩展.t; then
    echo "FAIL F missing-glyph chars back in 扩展.t"; exit 1
fi
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/animprobe-native.apk" "lib/arm64-v8a/libp1.so" >"$TMP/anim.so" 2>/dev/null || true
    for needle in 动画与绑定探针 绑定计数 淡入上滑进入; do
        grep -aq "$needle" "$TMP/anim.so" || {
            echo "FAIL F anim native so missing $needle"; exit 1; }
    done
    # 裁剪: 动画探针专属字符串不进计数器包。
    for carrier in activity native; do
        unzip -p "$TMP/counter-$carrier.apk" "lib/arm64-v8a/libp1.so" >"$TMP/counter-f-$carrier.so" 2>/dev/null || true
        if grep -aq "动画与绑定探针" "$TMP/counter-f-$carrier.so"; then
            echo "FAIL F counter $carrier contains anim probe string"; exit 1
        fi
    done
fi
echo "PASS F animation/binding needles + counter trimming"
cat >"$TMP/hui-anim.t" <<'TEOF'
包名 探针.动画

类 启动类
	@静态
	方法 近色(甲 : 整数, 乙 : 整数) : 逻辑型
		变量 差一 : 整数 = (甲 & 255) - (乙 & 255)
		如果 差一 < 0 则
			差一 = 0 - 差一
		结束 如果
		变量 差二 : 整数 = ((甲 / 256) & 255) - ((乙 / 256) & 255)
		如果 差二 < 0 则
			差二 = 0 - 差二
		结束 如果
		变量 差三 : 整数 = ((甲 / 65536) & 255) - ((乙 / 65536) & 255)
		如果 差三 < 0 则
			差三 = 0 - 差三
		结束 如果
		返回 差一 <= 12 且 差二 <= 12 且 差三 <= 12
	结束 方法

	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			控制台.输出行(名 + [[=1]])
		否则
			控制台.输出行(名 + [[=0]])
		结束 如果
	结束 方法

	@静态
	方法 近似(甲 : 小数, 乙 : 小数) : 逻辑型
		变量 差 : 小数 = 甲 - 乙
		如果 差 < 0.0 则
			差 = 0.0 - 差
		结束 如果
		返回 差 < 0.01
	结束 方法

	@静态
	方法 启动方法() : 整数
		HUI动画时钟.设置虚拟模式(真)
		打印逻辑([[缓动端点]], HUI缓动.求值(HUI缓动.缓出, 0.0, 0.0, 0.0, 1.0, 1.0) == 0.0 且 HUI缓动.求值(HUI缓动.缓出, 1.0, 0.0, 0.0, 1.0, 1.0) == 1.0)
		打印逻辑([[缓动单调]], HUI缓动.求值(HUI缓动.缓入缓出, 0.25, 0.0, 0.0, 1.0, 1.0) < 0.5 且 HUI缓动.求值(HUI缓动.缓入缓出, 0.75, 0.0, 0.0, 1.0, 1.0) > 0.5)
		打印逻辑([[贝塞尔中点]], 近似(HUI缓动.求值(HUI缓动.贝塞尔, 0.5, 0.42, 0.0, 0.58, 1.0), 0.5))
		变量 钮 : 按钮组件 = 创建 按钮组件
		变量 控制器 : HUI补间控制器 = 钮.取动画控制器(HUI动画属性.不透明度)
		控制器.设置值(0.0)
		钮.不透明度 = 0.0
		控制器.动画到规格(1.0, 200.0, HUI缓动.线性, 0.0, 1, HUI重复.重启)
		HUI动画时钟.推进(100.0)
		变量 中点 : 逻辑型 = 近似(钮.不透明度, 0.5)
		HUI动画时钟.推进(100.0)
		打印逻辑([[补间中点终点]], 中点 且 近似(钮.不透明度, 1.0) 且 控制器.是否完成)
		控制器.动画到规格(0.0, 200.0, HUI缓动.线性, 0.0, 1, HUI重复.重启)
		HUI动画时钟.推进(100.0)
		变量 中途 : 小数 = 钮.不透明度
		控制器.动画到规格(1.0, 200.0, HUI缓动.线性, 0.0, 1, HUI重复.重启)
		变量 重定向 : 逻辑型 = 近似(钮.不透明度, 中途)
		HUI动画时钟.推进(200.0)
		打印逻辑([[重定向续跑]], 重定向 且 近似(钮.不透明度, 1.0))
		控制器.动画到规格(0.0, 200.0, HUI缓动.线性, 0.0, 1, HUI重复.重启)
		HUI动画时钟.推进(50.0)
		变量 取消值 : 小数 = 钮.不透明度
		控制器.取消()
		HUI动画时钟.推进(200.0)
		打印逻辑([[取消停值]], 近似(钮.不透明度, 取消值) 且 控制器.是否取消)
		控制器.设置值(0.0)
		钮.不透明度 = 0.0
		控制器.动画到规格(1.0, 100.0, HUI缓动.线性, 100.0, 1, HUI重复.重启)
		HUI动画时钟.推进(50.0)
		变量 延迟中 : 逻辑型 = 近似(钮.不透明度, 0.0)
		HUI动画时钟.推进(150.0)
		打印逻辑([[延迟]], 延迟中 且 近似(钮.不透明度, 1.0))
		控制器.设置值(0.0)
		钮.不透明度 = 0.0
		控制器.动画到规格(1.0, 100.0, HUI缓动.线性, 0.0, 2, HUI重复.往返)
		HUI动画时钟.推进(150.0)
		变量 往返中 : 逻辑型 = 近似(钮.不透明度, 0.5)
		HUI动画时钟.推进(50.0)
		打印逻辑([[重复往返]], 往返中 且 近似(钮.不透明度, 0.0) 且 控制器.是否完成)
		变量 缩放钮 : 按钮组件 = 创建 按钮组件
		缩放钮.弹簧到缩放(1.5, 320.0, 0.82)
		变量 步 : 整数 = 0
		循环(步 < 240)
			HUI动画时钟.推进(16.667)
			步 = 步 + 1
		结束 循环
		打印逻辑([[弹簧收敛]], 近似(缩放钮.缩放, 1.5))
		主题.设置减少动效(真)
		钮.不透明度 = 0.0
		控制器.设置值(0.0)
		控制器.动画到(1.0, 200.0)
		打印逻辑([[减少动效终态]], 近似(钮.不透明度, 1.0) 且 控制器.是否完成)
		主题.设置减少动效(假)
		变量 命中钮 : 按钮组件 = 创建 按钮组件
		命中钮.排布(0.0, 0.0, 100.0, 48.0)
		命中钮.偏移横 = 50.0
		打印逻辑([[命中逆变换]], 命中钮.命中呈现(120.0, 24.0) == 命中钮 且 命中钮.命中呈现(20.0, 24.0) == 空 且 近似(命中钮.变换触摸横(120.0, 24.0), 70.0))
		变量 格 : HUI整数状态 = 创建 HUI整数状态
		格.值 = 3
		变量 绑文本 : 文本组件 = 创建 文本组件
		变量 绑定 : HUI绑定 = 格.绑定到文本(绑文本)
		变量 绑定初 : 逻辑型 = HUI绘制工具.文本相同(绑文本.文本, [[3]])
		格.值 = 4
		变量 绑定变 : 逻辑型 = HUI绘制工具.文本相同(绑文本.文本, [[4]]) 且 格.通知次数 == 2
		格.值 = 4
		变量 同值 : 逻辑型 = 格.通知次数 == 2
		绑定.解绑()
		格.值 = 5
		打印逻辑([[绑定文本]], 绑定初 且 绑定变 且 同值 且 HUI绘制工具.文本相同(绑文本.文本, [[4]]))
		变量 逻辑格 : HUI逻辑状态 = 创建 HUI逻辑状态
		逻辑格.值 = 真
		变量 可见钮 : 按钮组件 = 创建 按钮组件
		逻辑格.绑定到可见(可见钮)
		逻辑格.值 = 假
		打印逻辑([[绑定可见]], 可见钮.可见 == 假)
		变量 小数格 : HUI小数状态 = 创建 HUI小数状态
		小数格.值 = 0.25
		变量 进度探 : 进度条组件 = 创建 进度条组件
		小数格.绑定到进度(进度探)
		变量 进度初 : 逻辑型 = 近似(进度探.进度, 0.25)
		小数格.值 = 0.75
		打印逻辑([[绑定进度]], 进度初 且 近似(进度探.进度, 0.75))
		HUI动画时钟.取消全部()
		HUI动画时钟.设置虚拟模式(假)
		// 呈现变换像素: 偏移/不透明度/缩放/旋转光栅路。
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(400, 400, 1.0, 0, 0)
		变量 目标 : 按钮组件 = 创建 按钮组件
		目标.文本 = [[目标]]
		目标.排布(100.0, 100.0, 100.0, 48.0)
		画布.填充(主题.背景色)
		目标.绘制呈现(画布)
		变量 数据 : 整数[] = 画布.取像素()
		变量 中心色 : 整数 = 数据[124 * 400 + 150]
		变量 背景色 : 整数 = 数据[10 * 400 + 10]
		目标.偏移横 = 50.0
		画布.填充(主题.背景色)
		目标.绘制呈现(画布)
		打印逻辑([[变换偏移像素]], 数据[124 * 400 + 200] == 中心色 且 数据[124 * 400 + 110] == 背景色)
		目标.偏移横 = 0.0
		目标.不透明度 = 0.5
		画布.填充(主题.背景色)
		目标.绘制呈现(画布)
		打印逻辑([[变换不透明像素]], 数据[124 * 400 + 150] != 中心色 且 数据[124 * 400 + 150] != 背景色)
		目标.不透明度 = 1.0
		目标.缩放 = 2.0
		画布.填充(主题.背景色)
		目标.绘制呈现(画布)
		// 按钮竖直渐变后缩放/旋转采样可落相邻渐变条,
		// 中心色按通道差<=12 近似判, 背景仍精确判。
		打印逻辑([[变换缩放像素]], 近色(数据[124 * 400 + 230], 中心色) 且 数据[124 * 400 + 390] == 背景色)
		目标.缩放 = 1.0
		目标.旋转 = 90.0
		画布.填充(主题.背景色)
		目标.绘制呈现(画布)
		打印逻辑([[变换旋转像素]], 近色(数据[84 * 400 + 150], 中心色) 且 数据[124 * 400 + 190] == 背景色)
		目标.旋转 = 0.0
		// 滚动大步进等价: 非平移路清底后滚动帧与全量
		// 重绘色差>24 像素为 0 (旧路不清底差异 11515
		// 重影)。AA 轮后分数边缘覆盖随滚动相位变, 整数
		// blit 保留像素与重绘边缘有 <=16 通道差 (实测
		// 1025 像素/最大差 16), 逐像素全等不再成立。
		变量 根 : 纵向布局 = 创建 纵向布局
		变量 顶 : 间隔 = 创建 间隔
		顶.高度 = 56.0
		变量 滚 : 滚动容器 = 创建 滚动容器
		滚.权重 = 1.0
		变量 内容 : 纵向布局 = 创建 纵向布局
		内容.间距 = 12.0
		内容.内边距 = 16.0
		变量 i : 整数 = 0
		循环(i < 30)
			变量 条钮 : 按钮组件 = 创建 按钮组件
			条钮.文本 = [[条目]] + i.到文本()
			条钮.宽度 = -1.0
			内容.添加组件(条钮)
			i = i + 1
		结束 循环
		滚.添加组件(内容)
		变量 底 : 间隔 = 创建 间隔
		底.高度 = 64.0
		根.添加组件(顶)
		根.添加组件(滚)
		根.添加组件(底)
		变量 大画布 : HUI光栅画布 = 创建 HUI光栅画布
		大画布.设置表面(1080, 2400, 2.625, 0, 0)
		滚.滚动偏移 = 0.0
		根.标记绘制脏()
		大画布.填充(主题.背景色)
		根.测量(411.428, 914.285)
		组件基类.滚动容器数 = 0
		根.排布(0.0, 0.0, 411.428, 914.285)
		根.绘制呈现(大画布)
		大画布.记录呈现帧(假)
		滚.滚动偏移 = 900.0
		根.测量(411.428, 914.285)
		组件基类.滚动容器数 = 0
		根.排布(0.0, 0.0, 411.428, 914.285)
		大画布.保存状态()
		大画布.裁剪矩形(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高)
		组件基类.滚动容器登记.绘制呈现(大画布)
		大画布.恢复状态()
		大画布.记录呈现帧(假)
		变量 大数据 : 整数[] = 大画布.取像素()
		变量 副本 : 整数[1080 * 2400]
		i = 0
		循环(i < 1080 * 2400)
			副本[i] = 大数据[i]
			i = i + 1
		结束 循环
		变量 非背景 : 整数 = 0
		变量 背景存储 : 整数 = 大画布.交换红蓝(主题.背景色)
		i = 0
		循环(i < 1080 * 2400)
			如果 大数据[i] != 背景存储 则
				非背景 = 非背景 + 1
			结束 如果
			i = i + 1
		结束 循环
		根.标记绘制脏()
		大画布.填充(主题.背景色)
		根.测量(411.428, 914.285)
		组件基类.滚动容器数 = 0
		根.排布(0.0, 0.0, 411.428, 914.285)
		根.绘制呈现(大画布)
		变量 差异 : 整数 = 0
		变量 大差 : 整数 = 0
		i = 0
		循环(i < 1080 * 2400)
			如果 大数据[i] != 副本[i] 则
				差异 = 差异 + 1
				变量 通道差 : 整数 = (大数据[i] & 255) - (副本[i] & 255)
				如果 通道差 < 0 则
					通道差 = 0 - 通道差
				结束 如果
				如果 通道差 > 24 则
					大差 = 大差 + 1
				结束 如果
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[滚动大步进差异=]] + 差异.到文本())
		打印逻辑([[滚动大步进等价]], 大差 == 0 且 差异 < 2000)
		打印逻辑([[滚动后非空白]], 非背景 > 100000)
		控制台.输出行([[动画探针=通过]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-anim.t" -o "$TMP/hui-anim" \
    >"$TMP/hui-anim.build.log" 2>&1 || {
    echo "FAIL F anim probe build"; tail -5 "$TMP/hui-anim.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-anim" >"$TMP/hui-anim.out" 2>&1 || {
    echo "FAIL F anim probe run"; cat "$TMP/hui-anim.out"; exit 1; }
python3 - "$TMP/hui-anim.out" <<'PYEOF12' || {
import sys
kv = {}
for line in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in line:
        k, v = line.split('=', 1); kv[k] = v
exp = {k:'1' for k in ['缓动端点','缓动单调','贝塞尔中点','补间中点终点',
 '重定向续跑','取消停值','延迟','重复往返','弹簧收敛','减少动效终态',
 '命中逆变换','绑定文本','绑定可见','绑定进度','变换偏移像素',
 '变换不透明像素','变换缩放像素','变换旋转像素','滚动大步进等价',
 '滚动后非空白']}
exp['动画探针'] = '通过'
bad = {k:(kv.get(k),v) for k,v in exp.items() if kv.get(k)!=v}
assert not bad, (bad, kv)
PYEOF12
    echo "FAIL F anim probe assertions"; cat "$TMP/hui-anim.out"; exit 1; }
echo "PASS F animation/binding/transform/scroll probe (20 assertions)"


# G 设计器元数据 + 绳包分发: @设计器元数据 类内声明 +
# hui-metadata 导出 JSON (设计器核心注册表字段) + --hui
# 绳包发现/缺文件 fail-closed (照 Linux 十文件口径)。
# 旧树无 @设计器元数据 注解/hui-metadata 子命令/--hui
# 旗标/examples/hui-designer, 本段必 FAIL。
build_verify designerprobe examples/hui-designer/main.t
# device100 回归针: 探针页复选须有选中改变处理器回写
# 状态标签 (旧探针页无此处理器, 状态恒复选=false)。
grep -q "事件 复选实例:选中改变" examples/hui-designer/main.t || {
    echo "FAIL G designer checkbox writeback handler missing"; exit 1; }
echo "PASS G designer checkbox writeback handler (device100)"
"$BIN" hui-metadata --hui -o "$TMP/hui-metadata.json" \
    >"$TMP/hui-metadata.log" 2>&1 || {
    echo "FAIL G hui-metadata export"; cat "$TMP/hui-metadata.log"; exit 1; }
python3 - "$TMP/hui-metadata.json" <<'PYEOF13' || {
import json, sys
meta = json.load(open(sys.argv[1], encoding='utf-8'))
assert meta['schema版本'] == 1, meta.get('schema版本')
assert meta['组件数'] == 56, meta['组件数']
assert meta['可拖放组件数'] == 48, meta['可拖放组件数']
assert meta['配置表特殊键'] == ['父布局', '根布局', '标识', '语义标识']
reg = {c['名']: c for c in meta['组件注册表']}
assert len(reg) == 56
for name in ['纵向布局', '按钮组件', '文本组件', '输入框',
             '下拉选择', '组合框', '对话框组件', '树视图',
             '日期选择', '虚拟列表', '底部抽屉', '菜单组件']:
    assert reg[name]['可拖放'] and reg[name]['种类'] == '内置', name
    assert reg[name]['分组'] and reg[name]['来源'], name
assert reg['纵向布局']['容器'] is True
assert reg['按钮组件']['容器'] is False
assert reg['组件基类']['抽象'] is True
assert reg['组件基类']['可拖放'] is False
assert reg['HUI选项浮层']['内部'] is True
assert reg['HUI选项浮层']['可拖放'] is False
def prop(comp, name):
    hits = [p for p in reg[comp]['属性schema'] if p['名'] == name]
    assert len(hits) == 1, (comp, name, len(hits))
    return hits[0]
w = prop('按钮组件', '宽度')
assert w['默认值'] == -2 and w['单位'] == 'dp', w
assert w['通道'] == '自身' and w['可设计'] is True, w
assert prop('按钮组件', '权重')['通道'] == '父'
assert prop('按钮组件', '可见')['默认值'] is True
assert prop('按钮组件', '不透明度')['默认值'] == 1.0
style = prop('按钮组件', '样式')
assert style['类型'] == '枚举' and style['默认值'] == 0, style
assert [o['标签'] for o in style['可选值']] == \
    ['主按钮', '次按钮', '文本按钮'], style
align = prop('纵向布局', '主轴对齐')
assert len(align['可选值']) == 6, align
assert prop('文本组件', '文本对齐')['可选值'][1]['标签'] == '居中'
assert prop('图片组件', '填充模式')['可选值'][2]['标签'] == '填充裁剪'
assert prop('按钮组件', '主题家族')['可选值'][0]['值'] == '-1'
# 只读属性不可设计; 内部字段不进 schema
assert prop('按钮组件', '实际宽度')['可设计'] is False
assert all(not p['名'].startswith('内部')
           for c in reg.values() for p in c['属性schema'])
# 事件集 + 默认属性派生
assert '被单击' in [e['名'] for e in reg['按钮组件']['事件集']]
assert reg['按钮组件']['默认属性']['样式'] == 0
assert reg['按钮组件']['默认属性']['宽度'] == -2
# 属性总数与信封一致, 每组件属性名唯一
total = sum(len(c['属性schema']) for c in reg.values())
assert total == meta['属性总数'], (total, meta['属性总数'])
for c in reg.values():
    names = [p['名'] for p in c['属性schema']]
    assert len(names) == len(set(names)), c['名']
print(f"metadata components={meta['组件数']} "
      f"palette={meta['可拖放组件数']} props={total} "
      f"events={meta['事件总数']}")
PYEOF13
    echo "FAIL G metadata assertions"; exit 1; }
echo "PASS G designer metadata export (56 components, 48 palette)"
#  shipped 三件套新鲜度: 组件元数据.json/组件目录.md/
# 绳包.json 与绳包源码逐字节对账 (含逐文件 sha256)。
python3 tools/update-hui-rope.py "$BIN" --check \
    >"$TMP/hui-rope-check.log" 2>&1 || {
    echo "FAIL G rope artifacts stale"; cat "$TMP/hui-rope-check.log"; exit 1; }
echo "PASS G rope artifacts fresh (metadata/catalog/manifest)"
# 绳包形态构建: 项目副本 绳包/HuxerUI基本库/源代码/
# + --hui 发现 (cwd 先行), 双载体构建+校验, 不显式给
# HUI 文件。安卓基本库仍显式 (旧形态兼容)。
mkdir -p "$TMP/proj/绳包/HuxerUI基本库/源代码"
cp stdlib-t-hui/*.t "$TMP/proj/绳包/HuxerUI基本库/源代码/"
cp examples/hui-designer/main.t "$TMP/proj/main.t"
# 安卓基本库 @外部依赖库 相对路径自首个输入文件目录解析:
# 项目形态下依赖库在 绳包/依赖库/ (宿主工程同形), 链入。
ln -s "$ROOT/依赖库" "$TMP/proj/绳包/依赖库"
STDABS=$(find "$ROOT/stdlib-t" -name '*.t' | sort)
for carrier in activity native; do
    (cd "$TMP/proj" && "$BIN" build-t-apk --carrier "$carrier" \
        --hui --placeholder-externals \
        --runtime-dir "$ROOT/src/runtime" \
        --package com.example.hui_g --label g --so-name g \
        $STDABS main.t -o "$TMP/designer-rope-$carrier.apk") \
        >"$TMP/designer-rope-$carrier.log" 2>&1 || {
        echo "FAIL G rope-form $carrier build"
        tail -5 "$TMP/designer-rope-$carrier.log"; exit 1; }
    grep -q "绳包/HuxerUI基本库/源代码" \
        "$TMP/designer-rope-$carrier.log" || {
        echo "FAIL G rope-form $carrier did not use rope copy"
        cat "$TMP/designer-rope-$carrier.log"; exit 1; }
    "$BIN" verify-t-apk "$TMP/designer-rope-$carrier.apk" \
        >/dev/null 2>&1 || {
        echo "FAIL G rope-form $carrier verify"; exit 1; }
    echo "PASS G rope-form designer $carrier $(wc -c <"$TMP/designer-rope-$carrier.apk") B"
done
# 缺文件 fail-closed 点名: 绳包副本少 选择.t 必失败且
# 点名; 显式部分集 (只给核心.t) 同目录缺兄弟文件亦然。
rm "$TMP/proj/绳包/HuxerUI基本库/源代码/选择.t"
if (cd "$TMP/proj" && "$BIN" hui-metadata --hui \
        -o "$TMP/should-not-exist.json") \
        >"$TMP/hui-missing.log" 2>&1; then
    echo "FAIL G missing rope file accepted"; exit 1
fi
grep -q "选择.t" "$TMP/hui-missing.log" || {
    echo "FAIL G missing rope file not named"
    cat "$TMP/hui-missing.log"; exit 1; }
mkdir -p "$TMP/explicit/stdlib-t-hui"
cp stdlib-t-hui/核心.t "$TMP/explicit/stdlib-t-hui/"
if "$BIN" hui-metadata --hui \
        "$TMP/explicit/stdlib-t-hui/核心.t" \
        -o "$TMP/should-not-exist2.json" \
        >"$TMP/hui-explicit-missing.log" 2>&1; then
    echo "FAIL G explicit partial rope accepted"; exit 1
fi
grep -q "主题.t" "$TMP/hui-explicit-missing.log" || {
    echo "FAIL G explicit missing sibling not named"
    cat "$TMP/hui-explicit-missing.log"; exit 1; }
echo "PASS G rope missing-file fail-closed named (discovery + explicit)"
# @设计器元数据 未知键具名失败 (不静默丢弃)。
cat >"$TMP/bad-meta.t" <<'TEOF'
包名 示例.探针
@声明式组件
@设计器元数据(分组=[[通用]], 不存在=真)
类 组件基类
结束 类
TEOF
if "$BIN" lower-t --program "$TMP/bad-meta.t" \
        >"$TMP/bad-meta.out" 2>"$TMP/bad-meta.err"; then
    echo "FAIL G unknown metadata key accepted"; exit 1
fi
grep -q "不存在" "$TMP/bad-meta.err" || {
    echo "FAIL G unknown metadata key not named"
    cat "$TMP/bad-meta.err"; exit 1; }
echo "PASS G unknown metadata key rejected by name"

# 打磨二 (2026-12-25): HUI 底栏悬浮胶囊 (上游
# NavigationBarStyle Huxer 工厂 outer_margin 8/4、
# bar_padding 5、高62、图标20、圆角 full、浮层玻璃+
# 边框+shadow_float、整槽主色药丸; MD 贴底不变) +
# 键盘上移口径 (上游 KeyboardAvoidance Resize 默认:
# viewport 收缩、safe_area.bottom=0, 底栏随布局上移
# 不隐藏, 导航垫底归零) + 抽屉玻璃透彩 (导航面板
# HUI 表面透明照上游、抽屉子根背景绘制期透明化、
# MD 抽屉补表面容器低不透明底)。记录画布探针只用
# 既有 API, 旧树同探针 FAIL (测高88/玻璃整宽 r0/
# 边距命中/键盘测高88/抽屉子红底遮玻璃), 新树 PASS。
cat >"$TMP/hui-polish2.t" <<'TEOF'
包名 探针.打磨二

类 记录画布 : HUI画布
	方法 打印形(名 : 文本, 左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 色 : 整数)
		控制台.输出行(名 + [[ ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + (半径 : 整数).到文本() + [[ ]] + 色.到文本())
	结束 方法
	方法 画矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		打印形([[矩形]], 左位, 上位, 宽, 高, 0.0, 画笔.颜色值)
	结束 方法
	方法 画圆角矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		打印形([[圆角]], 左位, 上位, 宽, 高, 横半径, 画笔.颜色值)
	结束 方法
	方法 画毛玻璃(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		打印形([[玻璃]], 左位, 上位, 宽, 高, 半径, 面色)
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			打印整数(名, 1)
		否则
			打印整数(名, 0)
		结束 如果
	结束 方法

	@静态
	方法 新底栏() : 底栏
		变量 栏 : 底栏 = 创建 底栏
		栏.选项文本 = [[首页|发现|我的]]
		栏.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏.选中索引 = 0
		返回 栏
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 画布 : 记录画布 = 创建 记录画布
		// HUI 家族 + 导航 inset 24 + 无键盘: 悬浮胶囊
		主题.设置家族(主题.HUI亮)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 24.0)
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		变量 栏 : 底栏 = 新底栏()
		打印整数([[HUI测高]], (栏.测量内容高度(914.0) : 整数))
		栏.排布(0.0, 820.0, 411.0, 94.0)
		控制台.输出行([[段=HUI胶囊]])
		栏.绘制(画布)
		打印整数([[HUI语义首左]], (栏.取语义子项左(0) : 整数))
		打印整数([[HUI语义槽宽]], (栏.取语义子项宽(0) : 整数))
		打印整数([[HUI边距命中]], 栏.取索引(4.0, 850.0))
		打印整数([[HUI顶边距命中]], 栏.取索引(200.0, 822.0))
		打印整数([[HUI首槽命中]], 栏.取索引(30.0, 850.0))
		打印整数([[HUI底边距命中]], 栏.取索引(200.0, 910.0))
		变量 样式一 : 底栏样式 = 主题样式.取底栏样式()
		打印整数([[HUI样式高]], (样式一.高度 : 整数))
		打印整数([[HUI样式图标]], (样式一.图标尺寸 : 整数))
		打印逻辑([[HUI样式指示主色]], 样式一.选中指示色 == 主题.主色)
		// 键盘打开: 上移口径, 导航垫底归零
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 320.0)
		打印整数([[键盘测高]], (栏.测量内容高度(594.0) : 整数))
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		// MD 家族: 贴底整条不变
		主题.设置家族(主题.MD亮)
		变量 栏二 : 底栏 = 新底栏()
		打印整数([[MD测高]], (栏二.测量内容高度(914.0) : 整数))
		栏二.排布(0.0, 810.0, 411.0, 104.0)
		控制台.输出行([[段=MD底栏]])
		栏二.绘制(画布)
		打印整数([[MD语义首左]], (栏二.取语义子项左(0) : 整数))
		打印整数([[MD边距命中]], 栏二.取索引(4.0, 850.0))
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 320.0)
		打印整数([[MD键盘测高]], (栏二.测量内容高度(594.0) : 整数))
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 0.0)
		// 抽屉玻璃: 子布局不透明背景不得遮玻璃面
		主题.设置家族(主题.HUI亮)
		变量 抽屉 : 抽屉布局 = 创建 抽屉布局
		变量 内容 : 文本组件 = 创建 文本组件
		内容.文本 = [[内容]]
		内容.槽位 = 0
		抽屉.添加组件(内容)
		变量 屉体 : 纵向布局 = 创建 纵向布局
		屉体.槽位 = 1
		屉体.背景色 = 0XFFFF0000
		变量 屉文 : 文本组件 = 创建 文本组件
		屉文.文本 = [[抽屉]]
		屉体.添加组件(屉文)
		抽屉.添加组件(屉体)
		抽屉.打开 = 真
		抽屉.排布(0.0, 0.0, 411.0, 914.0)
		控制台.输出行([[段=HUI抽屉]])
		抽屉.绘制(画布)
		打印逻辑([[抽屉子背景恢复]], 屉体.背景色 == -65536)
		// 抽屉子为导航面板: HUI 不绘不透明底, MD 绘
		变量 抽屉二 : 抽屉布局 = 创建 抽屉布局
		变量 内容二 : 文本组件 = 创建 文本组件
		内容二.文本 = [[内容]]
		内容二.槽位 = 0
		抽屉二.添加组件(内容二)
		变量 面板 : 导航面板 = 创建 导航面板
		面板.槽位 = 1
		面板.选项 = [[首页|文件|设置]]
		抽屉二.添加组件(面板)
		抽屉二.打开 = 真
		抽屉二.排布(0.0, 0.0, 411.0, 914.0)
		控制台.输出行([[段=HUI抽屉面板]])
		抽屉二.绘制(画布)
		主题.设置家族(主题.MD亮)
		控制台.输出行([[段=MD抽屉面板]])
		抽屉二.绘制(画布)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-polish2.t" -o "$TMP/hui-polish2" \
    >"$TMP/hui-polish2.build.log" 2>&1 || {
    echo "FAIL polish2 probe build"; tail -5 "$TMP/hui-polish2.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-polish2" >"$TMP/hui-polish2.out" 2>&1 || {
    echo "FAIL polish2 probe run"; cat "$TMP/hui-polish2.out"; exit 1; }
python3 - "$TMP/hui-polish2.out" <<'PYEOF' || {
import sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}
secs = {}
cur = None
for ln in lines:
    if ln.startswith('段='):
        cur = ln[2:]; secs[cur] = []
    elif '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
    elif cur:
        p = ln.split()
        if len(p) == 7:
            secs[cur].append((p[0],) + tuple(int(x) for x in p[1:]))
fails = []
def eq(k, want):
    if kv.get(k) != str(want):
        fails.append(f'{k}={kv.get(k)} want {want}')
for k, w in [('HUI测高',94),('HUI语义首左',13),('HUI语义槽宽',128),
             ('HUI边距命中',-1),('HUI顶边距命中',-1),('HUI首槽命中',0),
             ('HUI底边距命中',-1),('HUI样式高',62),('HUI样式图标',20),
             ('HUI样式指示主色',1),('键盘测高',70),('MD测高',104),
             ('MD语义首左',0),('MD边距命中',0),('MD键盘测高',80),
             ('抽屉子背景恢复',1)]:
    eq(k, w)
def has(sec, kind, x, y, w, h, r=None):
    return any(s[0]==kind and s[1]==x and s[2]==y and s[3]==w and s[4]==h
               and (r is None or s[5]==r) for s in secs.get(sec, []))
def alpha(c):
    return (c >> 24) & 255
# HUI capsule: glass 8,824,395,62 r31; shadow rounded offset below capsule
# with translucent black; border stroke inset 0.5 (int-truncated 8,824,394,61);
# selected pill full slot inside bar_padding: 13,829,128,52
if not has('HUI胶囊','玻璃',8,824,395,62,31):
    fails.append(f"HUI胶囊玻璃 {secs.get('HUI胶囊')}")
if not any(s[0]=='圆角' and s[3]>=380 and s[4]==62 and s[2]>824
           and alpha(s[6])<255 and (s[6]&0xffffff)==0
           for s in secs.get('HUI胶囊',[])):
    fails.append('HUI胶囊阴影缺失')
# 液态透镜轮改线: 玻璃边框整圈描边改方向 rim (线/弧,
# 记录画布不记), rim 像素断言在透镜探针; 此处断言整圈
# 边框形不再出现 (实白框回归针)。
if has('HUI胶囊','圆角',8,824,394,61):
    fails.append('HUI胶囊整圈边框回归')
if not has('HUI胶囊','圆角',13,829,128,52,26):
    fails.append(f"HUI选中药丸 {secs.get('HUI胶囊')}")
if has('HUI胶囊','矩形',0,820,411,1):
    fails.append('HUI胶囊仍有贴底分隔线')
# MD bar: full-width opaque, no glass
if not has('MD底栏','矩形',0,810,411,104):
    fails.append(f"MD底栏非贴底 {secs.get('MD底栏')}")
if any(s[0]=='玻璃' for s in secs.get('MD底栏',[])):
    fails.append('MD底栏不应玻璃')
# Drawer HUI: glass present, no opaque red child rect after it
if not has('HUI抽屉','玻璃',-20,0,300,914,20):  # 单边圆角扩展矩形
    fails.append('HUI抽屉玻璃缺失')
if any(s[6]==-65536 and s[3]>=280 for s in secs.get('HUI抽屉',[])):
    fails.append('HUI抽屉子背景遮玻璃')
# Nav pane in drawer: HUI no opaque 280-wide fill; MD has opaque fill
if any(s[0]=='矩形' and s[3]>=280 and s[4]>=900 and alpha(s[6])==255
       for s in secs.get('HUI抽屉面板',[])):
    fails.append(f"HUI导航面板不透明底 {secs.get('HUI抽屉面板')}")
if not any(s[0]=='矩形' and s[3]>=280 and s[4]>=900 and alpha(s[6])==255
           for s in secs.get('MD抽屉面板',[])):
    fails.append('MD抽屉不透明底缺失')
if fails:
    print('FAIL polish2 probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS polish2 probe (capsule/keyboard/drawer-glass)')
PYEOF
    echo "FAIL polish2 probe assertions"; cat "$TMP/hui-polish2.out"; exit 1; }
echo "PASS polish2 floating capsule/keyboard-resize/drawer-glass probe"

# 打磨三 (2026-12-25): 底栏/导航面板选中药丸弹簧
# 滑动 (上游 sliding_indicator+HuxerSpring 440/0.82,
# 减少动效瞬时) + 导航面板行高家族口径 (HUI40/
# 边距12x2, MD56/12x4) + MD 底栏高80/次容器指示
# 64x32 居中。记录画布+虚拟时钟探针只用既有 API,
# 旧树同探针 FAIL (药丸瞬时到槽/面板行高56/MD64)。
cat >"$TMP/hui-polish3.t" <<'TEOF'
包名 探针.打磨三

类 记录画布 : HUI画布
	方法 打印形(名 : 文本, 左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 色 : 整数)
		控制台.输出行(名 + [[ ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + (半径 : 整数).到文本() + [[ ]] + 色.到文本())
	结束 方法
	方法 画矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		打印形([[矩形]], 左位, 上位, 宽, 高, 0.0, 画笔.颜色值)
	结束 方法
	方法 画圆角矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		打印形([[圆角]], 左位, 上位, 宽, 高, 横半径, 画笔.颜色值)
	结束 方法
	方法 画毛玻璃(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		打印形([[玻璃]], 左位, 上位, 宽, 高, 半径, 面色)
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 画布 : 记录画布 = 创建 记录画布
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 24.0)
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		变量 栏 : 底栏 = 创建 底栏
		栏.选项文本 = [[首页|发现|我的]]
		栏.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏.选中索引 = 0
		栏.排布(0.0, 820.0, 411.0, 94.0)
		控制台.输出行([[段=底栏初始]])
		栏.绘制(画布)
		栏.选中索引 = 2
		HUI动画时钟.推进(50.0)
		控制台.输出行([[段=底栏途中]])
		栏.绘制(画布)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=底栏落定]])
		栏.绘制(画布)
		主题.设置减少动效(真)
		栏.选中索引 = 0
		控制台.输出行([[段=底栏减动效]])
		栏.绘制(画布)
		主题.设置减少动效(假)
		主题.设置家族(主题.MD亮)
		变量 栏二 : 底栏 = 创建 底栏
		栏二.选项文本 = [[首页|发现|我的]]
		栏二.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏二.选中索引 = 0
		打印整数([[MD样式高]], (主题样式.取底栏样式().高度 : 整数))
		变量 指示对 : 整数 = 0
		如果 主题样式.取底栏样式().选中指示色 == 主题.次容器色 则
			指示对 = 1
		结束 如果
		打印整数([[MD指示次容器]], 指示对)
		栏二.排布(0.0, 810.0, 411.0, 104.0)
		控制台.输出行([[段=MD底栏三]])
		栏二.绘制(画布)
		主题.设置家族(主题.HUI亮)
		变量 面板 : 导航面板 = 创建 导航面板
		面板.选项 = [[首页|文件|设置|关于]]
		面板.选中索引 = 0
		打印整数([[面板HUI测高]], (面板.测量内容高度(914.0) : 整数))
		打印整数([[面板HUI测宽]], (面板.测量内容宽度(914.0) : 整数))
		面板.排布(0.0, 0.0, 280.0, 200.0)
		控制台.输出行([[段=面板初始]])
		面板.绘制(画布)
		面板.选中索引 = 2
		HUI动画时钟.推进(50.0)
		控制台.输出行([[段=面板途中]])
		面板.绘制(画布)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=面板落定]])
		面板.绘制(画布)
		打印整数([[面板语义行上]], (面板.取语义子项上(2) : 整数))
		打印整数([[面板语义行高]], (面板.取语义子项高(2) : 整数))
		主题.设置家族(主题.MD亮)
		变量 面板二 : 导航面板 = 创建 导航面板
		面板二.选项 = [[首页|文件|设置|关于]]
		面板二.选中索引 = 0
		打印整数([[面板MD测高]], (面板二.测量内容高度(914.0) : 整数))
		打印整数([[面板MD测宽]], (面板二.测量内容宽度(914.0) : 整数))
		面板二.排布(0.0, 0.0, 280.0, 240.0)
		控制台.输出行([[段=MD面板]])
		面板二.绘制(画布)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 0.0)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-polish3.t" -o "$TMP/hui-polish3" \
    >"$TMP/hui-polish3.build.log" 2>&1 || {
    echo "FAIL polish3 probe build"; tail -5 "$TMP/hui-polish3.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-polish3" >"$TMP/hui-polish3.out" 2>&1 || {
    echo "FAIL polish3 probe run"; cat "$TMP/hui-polish3.out"; exit 1; }
python3 - "$TMP/hui-polish3.out" <<'PYEOF' || {
import sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}; secs = {}; cur = None
for ln in lines:
    if ln.startswith('段='):
        cur = ln[2:]; secs[cur] = []
    elif '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
    elif cur:
        p = ln.split()
        if len(p) == 7:
            secs[cur].append((p[0],) + tuple(int(x) for x in p[1:]))
fails = []
def eq(k, want):
    if kv.get(k) != str(want):
        fails.append(f'{k}={kv.get(k)} want {want}')
for k, w in [('MD样式高',80),('MD指示次容器',1),('面板HUI测高',160),
             ('面板HUI测宽',240),('面板语义行上',80),('面板语义行高',40),
             ('面板MD测高',224),('面板MD测宽',256)]:
    eq(k, w)
def pill(sec, w, h):
    return [s for s in secs.get(sec, []) if s[0]=='圆角' and s[3]==w and s[4]==h]
for sec, lo, hi in [('底栏初始',13,13),
                    ('底栏落定',269,269),('底栏减动效',13,13)]:
    ps = pill(sec,128,52)
    if not ps or not (lo <= ps[0][1] <= hi):
        fails.append(f'{sec} 药丸 {ps} want x {lo}..{hi}')
# 液态透镜轮改线: 弹簧途中透镜膨胀 (宽>128 高>52 向
# 栏高1.38倍, x 在途中), 旧拉伸挤压高<52 断言失效。
ps = [s for s in secs.get('底栏途中', [])
      if s[0]=='圆角' and s[3]>128 and s[4]>58 and s[3]<300]
if not ps or not (14 <= ps[0][1] <= 268):
    fails.append(f'底栏途中 透镜药丸 {ps} want inflated x 14..268')
if not any(s[0]=='圆角' and s[1]==36 and s[2]==824 and s[3]==64 and s[4]==32
           for s in secs.get('MD底栏三', [])):
    fails.append(f"MD指示 {secs.get('MD底栏三')}")
for sec, lo, hi in [('面板初始',2,2),('面板落定',82,82)]:
    ps = pill(sec,256,36)
    if not ps or not (lo <= ps[0][2] <= hi) or ps[0][1] != 12:
        fails.append(f'{sec} 药丸 {ps} want y {lo}..{hi} x12')
# kbpanel 纵向液态后途中为拉伸形 (宽<256 高>36, y 在
# 途中), 同底栏途中口径; 实测 212x49 x33 y19。
ps = [s for s in secs.get('面板途中', [])
      if s[0]=='圆角' and s[3]<256 and s[4]>36]
if not ps or not (3 <= ps[0][2] <= 81):
    fails.append(f'面板途中 液态药丸 {ps} want stretched y 3..81')
if not any(s[0]=='圆角' and s[1]==12 and s[2]==4 and s[3]==256 and s[4]==48
           for s in secs.get('MD面板', [])):
    fails.append(f"MD面板药丸 {secs.get('MD面板')}")
if fails:
    print('FAIL polish3 probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS polish3 probe (sliding pill/pane rows/MD bar 80)')
PYEOF
    echo "FAIL polish3 probe assertions"; cat "$TMP/hui-polish3.out"; exit 1; }
echo "PASS polish3 sliding-pill/pane-rows/MD-bar80 probe"


# 打磨四 (2026-12-25): 虚拟列表/网格进滚动 blit 路由
# (排布登记滚动视口+偏移走滚动代次+平移露出带/
# 滚动条带重绘, 光栅像素与全绘逐值等价) + 嵌套
# 登记数 2 路由回全量。旧树同探针 FAIL (登记数 0/
# 子滚动代次递增/滚动代次不变)。键盘门控与圆角
# 裁剪叶子针在 B2 dex 段。
cat >"$TMP/hui-polish4.t" <<'TEOF'
包名 探针.打磨四

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 拷贝像素(源 : 整数[], 目标 : 整数[])
		变量 i : 整数 = 0
		循环(i < 取数组长度(源))
			目标[i] = 源[i]
			i = i + 1
		结束 循环
	结束 方法

	@静态
	方法 像素差(甲 : 整数[], 乙 : 整数[]) : 整数
		变量 差 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 取数组长度(甲))
			如果 甲[i] != 乙[i] 则
				差 = 差 + 1
			结束 如果
			i = i + 1
		结束 循环
		返回 差
	结束 方法

	@静态
	方法 启动方法() : 整数
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(240, 320, 1.0, 0, 0)
		变量 数据 : 整数[] = 画布.取像素()
		变量 快照 : 整数[240 * 320]
		变量 列表 : 虚拟列表 = 创建 虚拟列表
		列表.项目数量 = 100
		列表.项目高度 = 56.0
		列表.选中索引 = 3
		变量 子0 : 整数 = 组件基类.子滚动代次
		变量 滚0 : 整数 = 组件基类.滚动代次
		组件基类.滚动容器数 = 0
		列表.排布(0.0, 0.0, 240.0, 320.0)
		打印整数([[列表登记数]], 组件基类.滚动容器数)
		变量 登记对 : 整数 = 0
		如果 组件基类.滚动容器登记 == 列表 则
			登记对 = 1
		结束 如果
		打印整数([[列表登记对]], 登记对)
		画布.填充(主题.背景色)
		列表.绘制(画布)
		画布.记录呈现帧(假)
		列表.滚动偏移 = 30.0
		打印整数([[列表子增]], 组件基类.子滚动代次 - 子0)
		打印整数([[列表滚增]], 组件基类.滚动代次 - 滚0)
		组件基类.滚动容器数 = 0
		列表.排布(0.0, 0.0, 240.0, 320.0)
		打印整数([[列表登记数二]], 组件基类.滚动容器数)
		列表.绘制(画布)
		拷贝像素(数据, 快照)
		画布.填充(主题.背景色)
		列表.绘制(画布)
		打印整数([[列表像素差]], 像素差(快照, 数据))
		画布.记录呈现帧(假)
		列表.滚动偏移 = 12.0
		组件基类.滚动容器数 = 0
		列表.排布(0.0, 0.0, 240.0, 320.0)
		列表.绘制(画布)
		拷贝像素(数据, 快照)
		画布.填充(主题.背景色)
		列表.绘制(画布)
		打印整数([[列表反向像素差]], 像素差(快照, 数据))
		变量 网格 : 虚拟网格 = 创建 虚拟网格
		网格.项目数量 = 100
		网格.列数 = 2
		网格.项目高度 = 96.0
		网格.选中索引 = 5
		子0 = 组件基类.子滚动代次
		滚0 = 组件基类.滚动代次
		组件基类.滚动容器数 = 0
		网格.排布(0.0, 0.0, 240.0, 320.0)
		打印整数([[网格登记数]], 组件基类.滚动容器数)
		画布.填充(主题.背景色)
		网格.绘制(画布)
		画布.记录呈现帧(假)
		网格.滚动偏移 = 40.0
		打印整数([[网格子增]], 组件基类.子滚动代次 - 子0)
		打印整数([[网格滚增]], 组件基类.滚动代次 - 滚0)
		组件基类.滚动容器数 = 0
		网格.排布(0.0, 0.0, 240.0, 320.0)
		网格.绘制(画布)
		拷贝像素(数据, 快照)
		画布.填充(主题.背景色)
		网格.绘制(画布)
		打印整数([[网格像素差]], 像素差(快照, 数据))
		变量 容器 : 滚动容器 = 创建 滚动容器
		变量 内列表 : 虚拟列表 = 创建 虚拟列表
		内列表.项目数量 = 100
		内列表.项目高度 = 56.0
		内列表.高度 = 320.0
		容器.添加组件(内列表)
		组件基类.滚动容器数 = 0
		容器.排布(0.0, 0.0, 240.0, 320.0)
		打印整数([[嵌套登记数]], 组件基类.滚动容器数)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-polish4.t" -o "$TMP/hui-polish4" \
    >"$TMP/hui-polish4.build.log" 2>&1 || {
    echo "FAIL polish4 probe build"; tail -5 "$TMP/hui-polish4.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-polish4" >"$TMP/hui-polish4.out" 2>&1 || {
    echo "FAIL polish4 probe run"; cat "$TMP/hui-polish4.out"; exit 1; }
python3 - "$TMP/hui-polish4.out" <<'PYEOF2' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('列表登记数',1),('列表登记对',1),('列表子增',0),
             ('列表滚增',1),('列表登记数二',1),('列表像素差',0),
             ('列表反向像素差',0),('网格登记数',1),('网格子增',0),
             ('网格滚增',1),('网格像素差',0),('嵌套登记数',2)]:
    if kv.get(k) != str(w):
        fails.append(f'{k}={kv.get(k)} want {w}')
if fails:
    print('FAIL polish4 probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS polish4 probe (virtual blit route/pixel-equal/nested)')
PYEOF2
    echo "FAIL polish4 probe assertions"; cat "$TMP/hui-polish4.out"; exit 1; }
echo "PASS polish4 virtual-list/grid blit probe"

# 胶囊拖动液态过渡探针 (2026-12-25 用户指出上游胶囊
# 可拖): 跟手位移/速度拉伸挤压/橡皮筋/松手吸附。
# 旧代码移动只取消按下, 药丸不动不拉伸 -> FAIL。
cat >"$TMP/hui-liquid.t" <<'TEOF'
包名 探针.液态胶囊
类 记录画布二 : HUI画布
	方法 打印形(名 : 文本, 左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 色 : 整数)
		控制台.输出行(名 + [[ ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + 色.到文本())
	结束 方法
	方法 画圆角矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		打印形([[圆角]], 左位, 上位, 宽, 高, 画笔.颜色值)
	结束 方法
	方法 画毛玻璃(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		打印形([[玻璃]], 左位, 上位, 宽, 高, 面色)
	结束 方法
结束 类
类 启动类
	@静态
	方法 启动方法() : 整数
		变量 画布 : 记录画布二 = 创建 记录画布二
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 24.0)
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		变量 栏 : 底栏 = 创建 底栏
		栏.选项文本 = [[首页|发现|我的]]
		栏.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏.选中索引 = 0
		栏.排布(0.0, 820.0, 411.0, 94.0)
		栏.绘制(画布)
		栏.处理触摸(HUI触摸.按下, 77.0, 855.0)
		HUI动画时钟.推进(16.0)
		栏.处理触摸(HUI触摸.移动, 107.0, 855.0)
		HUI动画时钟.推进(16.0)
		栏.处理触摸(HUI触摸.移动, 141.0, 855.0)
		HUI动画时钟.推进(96.0)
		控制台.输出行([[段=拖动中]])
		栏.绘制(画布)
		HUI动画时钟.推进(300.0)
		栏.处理触摸(HUI触摸.移动, 141.0, 855.0)
		栏.处理触摸(HUI触摸.抬起, 141.0, 855.0)
		控制台.输出行([[拖后选中=]] + 栏.选中索引.到文本())
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=吸附落定]])
		栏.绘制(画布)
		栏.处理触摸(HUI触摸.按下, 205.0, 855.0)
		HUI动画时钟.推进(16.0)
		栏.处理触摸(HUI触摸.移动, 60.0, 855.0)
		控制台.输出行([[段=橡皮筋]])
		栏.绘制(画布)
		栏.处理触摸(HUI触摸.取消, 60.0, 855.0)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=取消回槽]])
		栏.绘制(画布)
		控制台.输出行([[取消后选中=]] + 栏.选中索引.到文本())
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-liquid.t" -o "$TMP/hui-liquid" \
    >"$TMP/hui-liquid.build.log" 2>&1 || {
    echo "FAIL liquid probe build"; tail -5 "$TMP/hui-liquid.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-liquid" >"$TMP/hui-liquid.out" 2>&1 || {
    echo "FAIL liquid probe run"; cat "$TMP/hui-liquid.out"; exit 1; }
python3 - "$TMP/hui-liquid.out" <<'PYEOF' || {
import sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}; secs = {}; cur = None
for ln in lines:
    if ln.startswith('段='):
        cur = ln[2:]; secs[cur] = []
    elif '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
    elif cur:
        p = ln.split()
        if len(p) == 6:
            secs[cur].append((p[0],) + tuple(int(x) for x in p[1:]))
fails = []
# 药丸 = 圆角形中高 30..95 且宽<200 者 (栏影 383x62
# 排除, 胶囊玻璃另列; 液态透镜轮拖动膨胀高>52,
# 旧挤压高<52 断言改线)
def pills(sec):
    return [s for s in secs.get(sec, []) if s[0]=='圆角' and 30 <= s[4] <= 95 and s[3] < 200]
drag = pills('拖动中')
if not drag or not (30 <= drag[0][1] <= 90 and drag[0][3] > 140 and drag[0][4] > 56):
    fails.append(f'拖动中药丸 {drag} want 跟手x30..90 膨胀宽>140 高>56')
for sec, x in [('吸附落定',141),('取消回槽',141)]:
    ps = [s for s in pills(sec) if s[3]==128 and s[4]==52]
    if not ps or ps[0][1] != x:
        fails.append(f'{sec} 药丸 {ps} want x{x} 128x52')
rub = pills('橡皮筋')
if not rub or not (-60 <= rub[0][1] < 13):
    fails.append(f'橡皮筋药丸 {rub} want x -60..12')
for k in ['拖后选中','取消后选中']:
    if kv.get(k) != '1':
        fails.append(f'{k}={kv.get(k)} want 1')
if fails:
    print('FAIL liquid probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS liquid probe (drag follow/stretch/rubber/snap)')
PYEOF
    echo "FAIL liquid probe assertions"; cat "$TMP/hui-liquid.out"; exit 1; }
echo "PASS liquid capsule drag probe"

# 液态透镜探针 (2026-12-26 用户放行 iOS Liquid Glass):
# 胶囊药丸改透明透镜: 静止浅透镜+主色图标/按下微胀/
# 拖动膨胀成泡 (高约栏高1.38倍) 真折射其下 backdrop
# (边缘位移强/中心近零/RB 色散/上左 rim 高光下暗边)/
# 松手吸附缩回/MD 不变。记录画布几何 + 原生光栅像素
# 断言, 虚拟时钟。旧树无 画液态透镜/透镜采样非空数,
# 同探针编译失败即旧 FAIL。
cat >"$TMP/hui-lens.t" <<'TEOF'
包名 探针.液态透镜
类 透镜记录画布 : HUI画布
	方法 画圆角矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		控制台.输出行([[圆角 ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + 画笔.颜色值.到文本())
	结束 方法
	方法 画毛玻璃(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		控制台.输出行([[玻璃 ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + 面色.到文本())
	结束 方法
	方法 画液态透镜(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 强度 : 小数, 面色 : 整数, 快照左 : 小数, 快照上 : 小数, 快照宽 : 小数, 快照高 : 小数)
		控制台.输出行([[透镜 ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + ((强度 * 1000.0) : 整数).到文本() + [[ ]] + HUI颜色.取透明度(面色).到文本())
	结束 方法
	方法 画文字(左位 : 小数, 上位 : 小数, 文本内容 : 文本, 画笔 : HUI画笔)
		控制台.输出行([[文 ]] + (左位 : 整数).到文本() + [[ ]] + 画笔.颜色值.到文本() + [[ ]] + 文本内容)
	结束 方法
结束 类
类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 通道(数据 : 整数[], 宽 : 整数, 横 : 整数, 纵 : 整数, 除数 : 整数) : 整数
		返回 ((数据[纵 * 宽 + 横] & (255 * 除数)) / 除数) & 255
	结束 方法
	@静态
	方法 启动方法() : 整数
		变量 画布 : 透镜记录画布 = 创建 透镜记录画布
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 24.0)
		HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
		变量 栏 : 底栏 = 创建 底栏
		栏.选项文本 = [[首页|发现|我的]]
		栏.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏.选中索引 = 0
		栏.排布(0.0, 820.0, 411.0, 94.0)
		控制台.输出行([[段=静止]])
		栏.绘制(画布)
		栏.处理触摸(HUI触摸.按下, 77.0, 855.0)
		HUI动画时钟.推进(400.0)
		控制台.输出行([[段=按下]])
		栏.绘制(画布)
		HUI动画时钟.推进(16.0)
		栏.处理触摸(HUI触摸.移动, 141.0, 855.0)
		HUI动画时钟.推进(400.0)
		栏.处理触摸(HUI触摸.移动, 143.0, 855.0)
		控制台.输出行([[段=拖动]])
		栏.绘制(画布)
		栏.处理触摸(HUI触摸.抬起, 143.0, 855.0)
		打印整数([[拖后选中]], 栏.选中索引)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=吸附]])
		栏.绘制(画布)
		栏.选中索引 = 2
		HUI动画时钟.推进(60.0)
		控制台.输出行([[段=切换途中]])
		栏.绘制(画布)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=切换落定]])
		栏.绘制(画布)
		主题.设置家族(主题.MD亮)
		变量 栏二 : 底栏 = 创建 底栏
		栏二.选项文本 = [[首页|发现|我的]]
		栏二.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏二.选中索引 = 0
		栏二.排布(0.0, 810.0, 411.0, 104.0)
		控制台.输出行([[段=MD]])
		栏二.绘制(画布)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 0.0)
		// 原生光栅像素: 红上/蓝下条纹 backdrop, 透镜
		// 中心 (180,80) 宽148高86, 条纹界 y=95。
		主题.设置家族(主题.HUI亮)
		变量 光栅 : HUI光栅画布 = 创建 HUI光栅画布
		光栅.设置表面(360, 160, 1.0, 0, 0)
		变量 数据 : 整数[] = 光栅.取像素()
		变量 红笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFFE53935, 12.0, 假)
		光栅.画矩形(0.0, 0.0, 360.0, 95.0, 红笔)
		变量 蓝笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF1E88E5, 12.0, 假)
		光栅.画矩形(0.0, 95.0, 360.0, 65.0, 蓝笔)
		光栅.画液态透镜(106.0, 37.0, 148.0, 86.0, 1.0, HUI颜色.修改透明度(主题.主色, 12), 0.0, 0.0, 360.0, 160.0)
		打印整数([[透镜绘制次数]], 光栅.透镜绘制次数)
		打印整数([[透镜采样非空]], 光栅.透镜采样非空数)
		// 中心列界下仍蓝 (中心位移近零), 边缘列界下被
		// 折射拉入红区 (边缘位移强)。
		打印整数([[中心红]], 通道(数据, 360, 180, 102, 1))
		打印整数([[中心蓝]], 通道(数据, 360, 180, 102, 65536))
		打印整数([[边缘红]], 通道(数据, 360, 246, 102, 1))
		打印整数([[边缘蓝]], 通道(数据, 360, 246, 102, 65536))
		打印整数([[外侧蓝]], 通道(数据, 360, 300, 102, 65536))
		// 灰底 rim: 上缘高光/下缘暗边/左缘强于右缘。
		光栅.填充(0XFF808080)
		光栅.画液态透镜(106.0, 37.0, 148.0, 86.0, 1.0, HUI颜色.修改透明度(主题.主色, 12), 0.0, 0.0, 360.0, 160.0)
		打印整数([[rim上]], 通道(数据, 360, 180, 38, 256))
		打印整数([[rim下]], 通道(数据, 360, 180, 121, 256))
		打印整数([[rim左]], 通道(数据, 360, 108, 80, 256))
		打印整数([[rim右]], 通道(数据, 360, 251, 80, 256))
		打印整数([[rim中心]], 通道(数据, 360, 180, 80, 256))
		// 静止低强度: 边缘列界下仍蓝 (位移弱)。
		光栅.画矩形(0.0, 0.0, 360.0, 95.0, 红笔)
		光栅.画矩形(0.0, 95.0, 360.0, 65.0, 蓝笔)
		光栅.画液态透镜(116.0, 54.0, 128.0, 52.0, 0.15, HUI颜色.修改透明度(主题.主色, 34), 0.0, 0.0, 360.0, 160.0)
		打印整数([[静止边缘红]], 通道(数据, 360, 236, 102, 1))
		打印整数([[静止边缘蓝]], 通道(数据, 360, 236, 102, 65536))
		// 底边阴影左弧方向 (用户截图 2026-12-26 左弧画
		// 反): 原生合成 rim 带本身压暗近边内点, 须直调
		// 画透镜边缘 (安卓遍/回退路) 于灰底分辨弧向:
		// 左圆心 (149,80) 东南象限内点 (165,119) 不得
		// 被底暗弧压暗 (旧 45..90 内弧在此), 下左象限
		// 弧上点 (140,120) 应有暗边参与。
		光栅.填充(0XFF808080)
		光栅.画透镜边缘(106.0, 37.0, 148.0, 86.0, 1.0)
		打印整数([[rim底左内]], 通道(数据, 360, 165, 119, 256))
		打印整数([[rim底左弧]], 通道(数据, 360, 140, 120, 256))
		打印整数([[rim边中心]], 通道(数据, 360, 180, 80, 256))
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-lens.t" -o "$TMP/hui-lens" \
    >"$TMP/hui-lens.build.log" 2>&1 || {
    echo "FAIL lens probe build"; tail -5 "$TMP/hui-lens.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-lens" >"$TMP/hui-lens.out" 2>&1 || {
    echo "FAIL lens probe run"; cat "$TMP/hui-lens.out"; exit 1; }
python3 - "$TMP/hui-lens.out" <<'PYEOF' || {
import sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}; secs = {}; texts = {}; cur = None
for ln in lines:
    if ln.startswith('段='):
        cur = ln[2:]; secs[cur] = []; texts[cur] = []
    elif ln.startswith('文 ') and cur:
        p = ln.split()
        if len(p) == 4:
            texts[cur].append((int(p[1]), int(p[2]), p[3]))
            secs[cur].append(('文', int(p[1]), int(p[2]), 0, 0, 0, 0))
    elif '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
    elif cur:
        p = ln.split()
        if len(p) >= 6:
            secs[cur].append((p[0],) + tuple(int(x) for x in p[1:]))
fails = []
def lens(sec):
    return [s for s in secs.get(sec, []) if s[0] == '透镜']
# 图标/标签不跟随透镜 (2026-12-26 用户截图: 主色图标
# 文字随胶囊走 + 底下原图标折射双影): 每槽标签固定
# 槽位只绘一次; 膨胀途中无主色标签 (主色只在落定
# 静止出现于选中槽), 透镜只折射其下固定内容。
PRIMARY = -15244309  # 0xFF1763EB 有符号
for sec in ('静止', '按下', '拖动', '吸附', '切换途中', '切换落定'):
    names = [t[2] for t in texts.get(sec, [])]
    if sorted(names) != sorted(['首页', '发现', '我的']):
        fails.append(f'{sec} 标签绘制 {texts.get(sec)} want 每槽各一次')
for sec in ('按下', '拖动', '切换途中'):
    if any(t[1] == PRIMARY for t in texts.get(sec, [])):
        fails.append(f'{sec} 膨胀途中主色标签跟随 {texts.get(sec)}')
for sec, want in (('静止', '首页'), ('吸附', '发现'), ('切换落定', '我的')):
    prim = [t for t in texts.get(sec, []) if t[1] == PRIMARY]
    if len(prim) != 1 or prim[0][2] != want:
        fails.append(f'{sec} 主色标签 {prim} want 仅 {want} 一次')
# 层序 (device134 原生静止透镜糊住主色图标): 静止/
# 落定透镜在标签之前 (浅透镜底, 主色锐利在上), 膨胀
# 途中透镜在标签之后折射其下固定内容。旧代码透镜恒
# 在标签之后, 静止三段 FAIL。
for sec in ('静止', '吸附', '切换落定'):
    kinds = [x[0] for x in secs.get(sec, [])]
    if '透镜' not in kinds or '文' not in kinds or kinds.index('透镜') > kinds.index('文'):
        fails.append(f'{sec} 静止透镜层序 {kinds} want 透镜在标签前')
for sec in ('按下', '拖动', '切换途中'):
    kinds = [x[0] for x in secs.get(sec, [])]
    if '透镜' not in kinds or '文' not in kinds or kinds.index('透镜') < kinds.index('文'):
        fails.append(f'{sec} 膨胀透镜层序 {kinds} want 透镜在标签后')
# 静止: 整槽浅透镜 13,829,128,52 强度150 面透34
ps = lens('静止')
if not ps or ps[0][1:5] != (13, 829, 128, 52) or ps[0][5] != 150 or ps[0][6] != 34:
    fails.append(f'静止透镜 {ps} want 13,829,128,52 强度150 面透34')
# 按下微胀: 高 64..76 (0.55 膨胀), 强度 >450
ps = lens('按下')
if not ps or not (64 <= ps[0][4] <= 76 and ps[0][5] > 450):
    fails.append(f'按下透镜 {ps} want 高64..76 强度>450')
# 拖动膨胀成泡: 高 >=80 (栏高62x1.38=85.6), 宽 >140,
# 面透降至 <=16 (趋透明), 强度 >=900
ps = lens('拖动')
if not ps or not (ps[0][4] >= 80 and ps[0][3] > 140 and ps[0][5] >= 900 and ps[0][6] <= 16):
    fails.append(f'拖动透镜 {ps} want 高>=80 宽>140 强度>=900 面透<=16')
if kv.get('拖后选中') != '1':
    fails.append(f"拖后选中={kv.get('拖后选中')} want 1")
# 松手吸附缩回整槽 x141
ps = lens('吸附')
if not ps or ps[0][1:5] != (141, 829, 128, 52):
    fails.append(f'吸附透镜 {ps} want 141,829,128,52')
# 点选切换途中膨胀, 落定整槽 x269
ps = lens('切换途中')
if not ps or not (ps[0][4] > 58 and 141 < ps[0][1] < 269):
    fails.append(f'切换途中透镜 {ps} want 高>58 x在途中')
ps = lens('切换落定')
if not ps or ps[0][1:5] != (269, 829, 128, 52):
    fails.append(f'切换落定透镜 {ps} want 269,829,128,52')
# MD 不变: 无透镜, 次容器指示胶囊在
if lens('MD'):
    fails.append(f"MD 不应透镜 {lens('MD')}")
if not any(s[0] == '圆角' and s[3] == 64 and s[4] == 32 for s in secs.get('MD', [])):
    fails.append(f"MD 指示缺失 {secs.get('MD')}")
def iv(k):
    return int(kv.get(k, '-9999'))
if iv('透镜绘制次数') < 1 or iv('透镜采样非空') <= 0:
    fails.append(f"透镜采样 次数={kv.get('透镜绘制次数')} 非空={kv.get('透镜采样非空')}")
# 折射: 中心列界下蓝>红, 边缘列界下红>蓝 (位移拉入红区)
if not (iv('中心蓝') > iv('中心红') + 40):
    fails.append(f"中心折射 红={kv.get('中心红')} 蓝={kv.get('中心蓝')} want 蓝>红+40")
if not (iv('边缘红') > iv('边缘蓝')):
    fails.append(f"边缘折射 红={kv.get('边缘红')} 蓝={kv.get('边缘蓝')} want 红>蓝")
if iv('外侧蓝') < 150:
    fails.append(f"透镜外 backdrop 被改 蓝={kv.get('外侧蓝')}")
# rim: 上高光>中心+30, 下暗边<中心-8, 左>右
if not (iv('rim上') > iv('rim中心') + 30):
    fails.append(f"rim上={kv.get('rim上')} 中心={kv.get('rim中心')} want 上>中心+30")
if not (iv('rim下') < iv('rim中心') - 8):
    fails.append(f"rim下={kv.get('rim下')} 中心={kv.get('rim中心')} want 下<中心-8")
if not (iv('rim左') > iv('rim右')):
    fails.append(f"rim左={kv.get('rim左')} 右={kv.get('rim右')} want 左>右")
# 底边阴影左弧画反回归: 内弧点不得压暗, 弧上点暗于内点
if not (iv('rim底左内') > iv('rim边中心') - 8):
    fails.append(f"rim底左内={kv.get('rim底左内')} 边中心={kv.get('rim边中心')} want 内点不压暗(左弧方向)")
if not (iv('rim底左弧') < iv('rim底左内')):
    fails.append(f"rim底左弧={kv.get('rim底左弧')} 内={kv.get('rim底左内')} want 弧上暗于内点")
# 静止低强度边缘位移弱: 界下仍蓝>红
if not (iv('静止边缘蓝') > iv('静止边缘红')):
    fails.append(f"静止边缘 红={kv.get('静止边缘红')} 蓝={kv.get('静止边缘蓝')} want 蓝>红")
if fails:
    print('FAIL lens probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS lens probe (rest/press/drag-inflate/refract/rim/snap/MD)')
PYEOF
    echo "FAIL lens probe assertions"; cat "$TMP/hui-lens.out"; exit 1; }
echo "PASS liquid lens probe"


# perf (2026-12-25 卡顿轮): 内容代次动画/内容分离 +
# 无障碍门控判定 + 度量缓存 + 原生玻璃缓存命中像素
# 等价/内容变化失效。旧树无 内容代次/玻璃缓存 字段,
# 同探针编译失败即旧 FAIL。
cat >"$TMP/hui-perf.t" <<'TEOF'
包名 探针.性能回归
类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 拷贝像素(源 : 整数[], 目标 : 整数[])
		变量 i : 整数 = 0
		循环(i < 取数组长度(源))
			目标[i] = 源[i]
			i = i + 1
		结束 循环
	结束 方法
	@静态
	方法 像素差(甲 : 整数[], 乙 : 整数[]) : 整数
		变量 差 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 取数组长度(甲))
			如果 甲[i] != 乙[i] 则
				差 = 差 + 1
			结束 如果
			i = i + 1
		结束 循环
		返回 差
	结束 方法
	@静态
	方法 启动方法() : 整数
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		// 内容代次: 动画落值不增, 内容标脏增
		变量 栏 : 底栏 = 创建 底栏
		栏.选项文本 = [[首页|发现|我的]]
		栏.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		栏.选中索引 = 0
		栏.排布(0.0, 820.0, 411.0, 94.0)
		变量 内容0 : 整数 = 组件基类.内容代次
		栏.应用动画值(HUI动画属性.选中指示器, 0.5)
		打印整数([[动画内容增]], 组件基类.内容代次 - 内容0)
		栏.标记绘制脏()
		打印整数([[内容标脏增]], 组件基类.内容代次 - 内容0)
		// 无障碍门控判定
		打印整数([[门控未变]], HUI无障碍门控.判定(假, 真, 1000, 1010))
		打印整数([[门控连续延后]], HUI无障碍门控.判定(真, 真, 1000, 1010))
		打印整数([[门控到期同步]], HUI无障碍门控.判定(真, 真, 1000, 1100))
		打印整数([[门控非连续同步]], HUI无障碍门控.判定(真, 假, 1000, 1010))
		打印整数([[门控首同步]], HUI无障碍门控.判定(真, 真, 0, 1010))
		// 度量缓存: 同字号二次命中
		变量 高1 : 小数 = HUI绘制工具.测量文本高度(15.0, 假)
		变量 命中0 : 整数 = HUI绘制工具.度量缓存命中
		变量 高2 : 小数 = HUI绘制工具.测量文本高度(15.0, 假)
		变量 升 : 小数 = HUI绘制工具.测量文本上升(15.0, 假)
		打印整数([[度量命中增]], HUI绘制工具.度量缓存命中 - 命中0)
		// 玻璃缓存: 同场景二绘命中且像素等价; 内容变化失效重算
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(480, 360, 2.0, 0, 0)
		变量 数据 : 整数[] = 画布.取像素()
		变量 快照 : 整数[480 * 360]
		变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFFE53935, 12.0, 假)
		画布.填充(主题.背景色)
		画布.画矩形(0.0, 100.0, 240.0, 60.0, 笔)
		画布.画毛玻璃(16.0, 110.0, 208.0, 48.0, 24.0, 主题.玻璃模糊栏, 主题.浮层背景色)
		拷贝像素(数据, 快照)
		打印整数([[玻璃未命中一]], 画布.玻璃缓存未命中数)
		画布.填充(主题.背景色)
		画布.画矩形(0.0, 100.0, 240.0, 60.0, 笔)
		画布.画毛玻璃(16.0, 110.0, 208.0, 48.0, 24.0, 主题.玻璃模糊栏, 主题.浮层背景色)
		打印整数([[玻璃命中二]], 画布.玻璃缓存命中数)
		打印整数([[玻璃缓存像素差]], 像素差(快照, 数据))
		栏.标记绘制脏()
		画布.填充(主题.背景色)
		变量 笔二 : HUI画笔 = HUI绘制工具.配置画笔(0XFF1E88E5, 12.0, 假)
		画布.画矩形(0.0, 100.0, 240.0, 60.0, 笔二)
		画布.画毛玻璃(16.0, 110.0, 208.0, 48.0, 24.0, 主题.玻璃模糊栏, 主题.浮层背景色)
		打印整数([[玻璃失效未命中]], 画布.玻璃缓存未命中数)
		打印整数([[玻璃失效像素差]], 像素差(快照, 数据))
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-perf.t" -o "$TMP/hui-perf" \
    >"$TMP/hui-perf.build.log" 2>&1 || {
    echo "FAIL perf probe build"; tail -5 "$TMP/hui-perf.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-perf" >"$TMP/hui-perf.out" 2>&1 || {
    echo "FAIL perf probe run"; cat "$TMP/hui-perf.out"; exit 1; }
python3 - "$TMP/hui-perf.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('动画内容增',0),('内容标脏增',1),('门控未变',0),
             ('门控连续延后',2),('门控到期同步',1),
             ('门控非连续同步',1),('门控首同步',1),
             ('度量命中增',2),('玻璃未命中一',1),
             ('玻璃命中二',1),('玻璃缓存像素差',0),
             ('玻璃失效未命中',2)]:
    if kv.get(k) != str(w):
        fails.append(f'{k}={kv.get(k)} want {w}')
if not kv.get('玻璃失效像素差') or int(kv['玻璃失效像素差']) <= 0:
    fails.append(f"玻璃失效像素差={kv.get('玻璃失效像素差')} want >0")
if fails:
    print('FAIL perf probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS perf probe (content-gen/gate/metric/glass-cache)')
PYEOF
    echo "FAIL perf probe assertions"; cat "$TMP/hui-perf.out"; exit 1; }
echo "PASS perf content-gen/gate/glass-cache probe"

# drawer-blur (2026-12-26 device130): 抽屉打开整树
# 连绘三遍, 内容代次绘制期不得递增 (旧: 抽屉子背景
# 临时透明化走属性 setter 每遍 +2, 玻璃缓存永不命中,
# 安卓呈现遍恒回退面色抽屉梯度 19.3 锐口径), 第二遍
# 起三面玻璃全命中。旧树同探针 内容增=6/命中=0 FAIL。
cat >"$TMP/hui-drawer-blur.t" <<'TEOF'
包名 探针.抽屉模糊
类 启动类
	@静态
	方法 启动方法() : 整数
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		HUI平台.设置边距(HUI平台.边距_导航栏, 0.0, 0.0, 0.0, 24.0)
		变量 根 : 纵向布局 = 创建 纵向布局
		变量 顶 : 顶栏 = 创建 顶栏
		顶.标题 = [[HUI 性能]]
		根.添加组件(顶)
		变量 抽屉 : 抽屉布局 = 创建 抽屉布局
		抽屉.抽屉宽度 = 280.0
		抽屉.权重 = 1.0
		根.添加组件(抽屉)
		变量 滚动区 : 滚动容器 = 创建 滚动容器
		滚动区.槽位 = 0
		抽屉.添加组件(滚动区)
		变量 内容 : 纵向布局 = 创建 纵向布局
		内容.间距 = 12.0
		内容.内边距 = 16.0
		滚动区.添加组件(内容)
		变量 色组 : 整数[] = {0XFFE53935, 0XFFFB8C00, 0XFF43A047, 0XFF1E88E5, 0XFF8E24AA, 0XFF00ACC1}
		变量 i : 整数 = 0
		循环(i < 6)
			变量 条 : 间隔 = 创建 间隔
			条.高度 = 72.0
			条.背景色 = 色组[i]
			条.圆角 = 12.0
			内容.添加组件(条)
			i = i + 1
		结束 循环
		变量 面板 : 导航面板 = 创建 导航面板
		面板.槽位 = 1
		面板.选项 = [[首页|文件|设置|关于]]
		抽屉.添加组件(面板)
		抽屉.打开 = 真
		变量 底 : 底栏 = 创建 底栏
		底.选项文本 = [[首页|发现|我的]]
		底.图标名数组 = {[[主页]], [[搜索]], [[人物]]}
		根.添加组件(底)
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(411, 914, 1.0, 0, 0)
		变量 内容0 : 整数 = 组件基类.内容代次
		变量 帧 : 整数 = 0
		循环(帧 < 3)
			根.测量(411.0, 914.0)
			根.排布(0.0, 0.0, 411.0, 914.0)
			画布.填充(主题.背景色)
			根.绘制呈现(画布)
			HUI动画时钟.推进(16.0)
			帧 = 帧 + 1
		结束 循环
		控制台.输出行([[内容增=]] + (组件基类.内容代次 - 内容0).到文本())
		控制台.输出行([[玻璃命中=]] + 画布.玻璃缓存命中数.到文本())
		控制台.输出行([[玻璃未命中=]] + 画布.玻璃缓存未命中数.到文本())
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-drawer-blur.t" -o "$TMP/hui-drawer-blur" \
    >"$TMP/hui-drawer-blur.build.log" 2>&1 || {
    echo "FAIL drawer-blur probe build"; tail -5 "$TMP/hui-drawer-blur.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-drawer-blur" >"$TMP/hui-drawer-blur.out" 2>&1 || {
    echo "FAIL drawer-blur probe run"; cat "$TMP/hui-drawer-blur.out"; exit 1; }
python3 - "$TMP/hui-drawer-blur.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('内容增', '0'), ('玻璃命中', '6'), ('玻璃未命中', '3')]:
    if kv.get(k) != w:
        fails.append(f'{k}={kv.get(k)} want {w}')
if fails:
    print('FAIL drawer-blur probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS drawer-blur probe (gen-stable/glass-hit)')
PYEOF
    echo "FAIL drawer-blur probe assertions"; cat "$TMP/hui-drawer-blur.out"; exit 1; }
echo "PASS drawer-blur gen-stable glass-cache probe"

# drawer-blur3 (2026-12-27 device138): 硬件单遍抽屉
# 大面旋转早退面色旧路不置待捕获, 宿主永不切捕获,
# 面色帧黏滞 (grad_in 23.0 与基线同); 采样矩形空
# 面色旧路不计未命中不置待捕获同黏滞。探针以安卓
# 适配器子类复现 device138 时序 (无捕获位图+旋转
# 深度残留+抽屉矩形), 旧树 旋转待捕获=0 FAIL,
# 新树 =1 且模糊令牌关不置待捕获 (防捕获空转)。
cat >"$TMP/hui-drawer-blur3-stub.t" <<'TEOF'
包名 探针.语义桩

@全局类
类 探针记录
	@静态
	变量 开关事件 : 整数 = 0
	@静态
	变量 按钮事件 : 整数 = 0
	@静态
	变量 姓名事件 : 整数 = 0
	@静态
	变量 滑杆事件 : 整数 = 0
	@静态
	变量 下拉事件 : 整数 = 0
	@静态
	变量 列表事件 : 整数 = 0
结束 类
TEOF
cat >"$TMP/hui-drawer-blur3.t" <<'TEOF'
包名 探针.抽屉模糊三

类 探针安卓画布 : HUI安卓画布
	变量 面色次数 : 整数 = 0
	方法 画圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		面色次数 = 面色次数 + 1
	结束 方法
	方法 画矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		面色次数 = 面色次数 + 1
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			控制台.输出行(名 + [[=1]])
		否则
			控制台.输出行(名 + [[=0]])
		结束 如果
	结束 方法
	@静态
	方法 启动方法() : 整数
		变量 画布 : 探针安卓画布 = 创建 探针安卓画布
		画布.设置玻璃帧(空, 2.625, 24.0, 假)
		画布.旋转深度 = 1
		画布.画毛玻璃(-20.0, 56.0, 300.0, 800.0, 20.0, 12.0, 0XB8F9FBFE)
		打印逻辑([[旋转待捕获]], 画布.玻璃待捕获)
		控制台.输出行([[旋转未命中=]] + 画布.玻璃本帧未命中数.到文本())
		控制台.输出行([[旋转面色=]] + 画布.面色次数.到文本())
		画布.设置玻璃帧(空, 2.625, 24.0, 假)
		画布.画毛玻璃(-20.0, 56.0, 300.0, 800.0, 20.0, 0.0, 0XB8F9FBFE)
		打印逻辑([[无模糊待捕获]], 画布.玻璃待捕获)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static --placeholder-externals \
    "$TMP/hui-drawer-blur3-stub.t" \
    stdlib-t/图像/安卓_图像类.t stdlib-t/工具类/安卓_像素单位转换.t \
    stdlib-t/环境/安卓_窗口.t stdlib-t/组件/安卓_可视化组件.t \
    stdlib-t/组件/安卓_画板.t stdlib-t/组件/安卓_窗口组件基础类.t \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t stdlib-t-hui/平台桥.t \
    "$TMP/hui-drawer-blur3.t" -o "$TMP/hui-drawer-blur3" \
    >"$TMP/hui-drawer-blur3.build.log" 2>&1 || {
    echo "FAIL drawer-blur3 probe build"; tail -5 "$TMP/hui-drawer-blur3.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-drawer-blur3" >"$TMP/hui-drawer-blur3.out" 2>&1 || {
    echo "FAIL drawer-blur3 probe run"; cat "$TMP/hui-drawer-blur3.out"; exit 1; }
python3 - "$TMP/hui-drawer-blur3.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('旋转待捕获', '1'), ('旋转未命中', '1'),
             ('旋转面色', '1'), ('无模糊待捕获', '0')]:
    if kv.get(k) != w:
        fails.append(f'{k}={kv.get(k)} want {w}')
if fails:
    print('FAIL drawer-blur3 probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS drawer-blur3 probe (sticky-face/capture-request)')
PYEOF
    echo "FAIL drawer-blur3 probe assertions"; cat "$TMP/hui-drawer-blur3.out"; exit 1; }
echo "PASS drawer-blur3 sticky face-fallback probe"

# 滚动冻结 (2026-12-27 帧时): 栏玻璃与滚动视口分离
# 时滚动代次变化仍命中 (旧: 每滚动帧未命中逼安卓捕获
# 遍/原生重模糊), 压视口玻璃照旧未命中, 停滚补采样
# 刷新代次递增后全未命中重采样; 静止透镜合成缓存
# 命中免重算, 移位重算。旧树无 玻璃刷新代次/
# 透镜合成次数 字段, 同探针编译失败即旧 FAIL。
cat >"$TMP/hui-scroll-freeze.t" <<'TEOF'
包名 探针.滚动冻结
类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 拷贝像素(源 : 整数[], 目标 : 整数[])
		变量 i : 整数 = 0
		循环(i < 取数组长度(源))
			目标[i] = 源[i]
			i = i + 1
		结束 循环
	结束 方法
	@静态
	方法 像素差(甲 : 整数[], 乙 : 整数[]) : 整数
		变量 差 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 取数组长度(甲))
			如果 甲[i] != 乙[i] 则
				差 = 差 + 1
			结束 如果
			i = i + 1
		结束 循环
		返回 差
	结束 方法
	@静态
	方法 绘场景(画布 : HUI光栅画布)
		变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFFE53935, 12.0, 假)
		变量 笔二 : HUI画笔 = HUI绘制工具.配置画笔(0XFF1E88E5, 12.0, 假)
		画布.填充(主题.背景色)
		画布.画矩形(0.0, 0.0, 411.0, 56.0, 笔)
		画布.画矩形(0.0, 820.0, 411.0, 94.0, 笔二)
		画布.画矩形(0.0, 200.0, 280.0, 400.0, 笔)
		画布.画毛玻璃(0.0, 0.0, 411.0, 56.0, 0.0, 主题.玻璃模糊栏, 主题.栏背景色)
		画布.画毛玻璃(8.0, 828.0, 395.0, 62.0, 31.0, 主题.玻璃模糊栏, 主题.浮层背景色)
		画布.画毛玻璃(0.0, 200.0, 280.0, 400.0, 16.0, 主题.玻璃模糊栏, 主题.浮层背景色)
	结束 方法
	@静态
	方法 启动方法() : 整数
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		组件基类.滚动容器数 = 1
		组件基类.滚动视口左 = 0.0
		组件基类.滚动视口上 = 56.0
		组件基类.滚动视口宽 = 411.0
		组件基类.滚动视口高 = 764.0
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(411, 914, 1.0, 0, 0)
		变量 数据 : 整数[] = 画布.取像素()
		变量 快照 : 整数[411 * 914]
		绘场景(画布)
		拷贝像素(数据, 快照)
		打印整数([[首帧未命中]], 画布.玻璃缓存未命中数)
		变量 滚 : 整数 = 0
		循环(滚 < 5)
			组件基类.标记滚动变化()
			滚 = 滚 + 1
		结束 循环
		绘场景(画布)
		打印整数([[滚动后命中]], 画布.玻璃缓存命中数)
		打印整数([[滚动后未命中]], 画布.玻璃缓存未命中数)
		打印整数([[冻结像素差]], 像素差(快照, 数据))
		打印整数([[冻结待刷]], 组件基类.玻璃冻结待刷 : 整数)
		组件基类.玻璃刷新代次 = 组件基类.玻璃刷新代次 + 1
		绘场景(画布)
		打印整数([[补采样后未命中]], 画布.玻璃缓存未命中数)
		打印整数([[补采样像素差]], 像素差(快照, 数据))
		// 静止透镜: 首绘合成, 滚动后命中, 移位重算
		画布.画液态透镜(13.0, 833.0, 128.0, 52.0, 0.25, 主题.浮层背景色, 8.0, 828.0, 395.0, 62.0)
		拷贝像素(数据, 快照)
		组件基类.标记滚动变化()
		绘场景(画布)
		画布.画液态透镜(13.0, 833.0, 128.0, 52.0, 0.25, 主题.浮层背景色, 8.0, 828.0, 395.0, 62.0)
		打印整数([[透镜合成一]], 画布.透镜合成次数)
		打印整数([[透镜命中一]], 画布.透镜缓存命中数)
		打印整数([[透镜贴回像素差]], 像素差(快照, 数据))
		打印整数([[透镜贴回命中]], 画布.透镜贴回命中数)
		打印整数([[玻璃冻结命中]], 画布.玻璃冻结命中数)
		画布.画液态透镜(53.0, 833.0, 128.0, 52.0, 0.25, 主题.浮层背景色, 8.0, 828.0, 395.0, 62.0)
		打印整数([[透镜移位合成]], 画布.透镜合成次数)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-scroll-freeze.t" -o "$TMP/hui-scroll-freeze" \
    >"$TMP/hui-scroll-freeze.build.log" 2>&1 || {
    echo "FAIL scroll-freeze probe build"; tail -5 "$TMP/hui-scroll-freeze.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-scroll-freeze" >"$TMP/hui-scroll-freeze.out" 2>&1 || {
    echo "FAIL scroll-freeze probe run"; cat "$TMP/hui-scroll-freeze.out"; exit 1; }
python3 - "$TMP/hui-scroll-freeze.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('首帧未命中', '3'), ('滚动后命中', '2'),
             ('滚动后未命中', '4'), ('冻结像素差', '0'),
             ('冻结待刷', '1'), ('补采样后未命中', '7'),
             ('补采样像素差', '0'), ('透镜合成一', '1'),
             ('透镜命中一', '1'), ('透镜移位合成', '2'),
             ('透镜贴回像素差', '0'), ('透镜贴回命中', '1'),
             ('玻璃冻结命中', '5')]:
    if kv.get(k) != w:
        fails.append(f'{k}={kv.get(k)} want {w}')
if fails:
    print('FAIL scroll-freeze probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS scroll-freeze probe (bar-hit/overlap-miss/settle/lens-cache/blit-cache)')
PYEOF
    echo "FAIL scroll-freeze probe assertions"; cat "$TMP/hui-scroll-freeze.out"; exit 1; }
echo "PASS scroll-freeze glass/lens cache probe"

# frame4 (2026-12-27 device142 帧时): 安卓 cap 周期逼
# 两遍根因是同代次动画帧清零冻结命中后跳捕获资格
# 丢失, 约 100ms 节流到期逼捕获遍; 分离面登记使全
# 分离资格跨动画帧保持, 压视口面在场仍不跳。停滚
# 补采样种类7 在滚动中延后, 不再每 250ms 逼两遍/
# 全量重模糊。旧树无分离面字段, 同探针编译失败。
cat >"$TMP/hui-frame4-android.t" <<'TEOF'
包名 探针.帧时四安卓

类 探针安卓画布 : HUI安卓画布
	变量 面色次数 : 整数 = 0
	方法 画圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		面色次数 = 面色次数 + 1
	结束 方法
	方法 画矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		面色次数 = 面色次数 + 1
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 启动方法() : 整数
		组件基类.滚动容器数 = 1
		组件基类.滚动视口左 = 0.0
		组件基类.滚动视口上 = 56.0
		组件基类.滚动视口宽 = 411.0
		组件基类.滚动视口高 = 764.0
		变量 画布 : 探针安卓画布 = 创建 探针安卓画布
		// 栏面分离 + 抽屉面压视口同帧: 分离2 压1
		画布.设置玻璃帧(空, 2.625, 24.0, 假)
		画布.画毛玻璃(0.0, 0.0, 411.0, 56.0, 0.0, 12.0, 0XB8F9FBFE)
		画布.画毛玻璃(8.0, 828.0, 395.0, 62.0, 31.0, 12.0, 0XB8F9FBFE)
		画布.画毛玻璃(0.0, 56.0, 280.0, 764.0, 16.0, 12.0, 0XB8F9FBFE)
		打印整数([[分离面]], 画布.玻璃本帧分离面数)
		打印整数([[压视口面]], 画布.玻璃本帧压视口面数)
		// 同代次动画帧只绘栏面: 计数重置后分离2 压0,
		// 跳捕获资格不靠冻结命中 (本帧冻结恒0)。
		画布.设置玻璃帧(空, 2.625, 24.0, 假)
		画布.画毛玻璃(0.0, 0.0, 411.0, 56.0, 0.0, 12.0, 0XB8F9FBFE)
		画布.画毛玻璃(8.0, 828.0, 395.0, 62.0, 31.0, 12.0, 0XB8F9FBFE)
		打印整数([[动画帧分离面]], 画布.玻璃本帧分离面数)
		打印整数([[动画帧压视口面]], 画布.玻璃本帧压视口面数)
		打印整数([[动画帧冻结]], 画布.玻璃本帧冻结命中数)
		// 模糊关面不登记不挡跳捕获
		画布.设置玻璃帧(空, 2.625, 24.0, 假)
		画布.画毛玻璃(0.0, 56.0, 280.0, 764.0, 16.0, 0.0, 0XB8F9FBFE)
		打印整数([[无模糊压视口面]], 画布.玻璃本帧压视口面数)
		// 停滚补采样延后: 排计时后滚动代次又变, 到时
		// 不刷新不清待刷; 代次稳定到时照旧刷新。
		组件基类.玻璃冻结待刷 = 真
		组件基类.玻璃冻结计时已排 = 真
		变量 刷新前 : 整数 = 组件基类.玻璃刷新代次
		变量 代次 : 整数 = 组件基类.滚动代次
		HUI窗口.静态呈现到时(7, 代次 - 1)
		打印整数([[滚动中刷新增]], 组件基类.玻璃刷新代次 - 刷新前)
		打印整数([[滚动中待刷]], 组件基类.玻璃冻结待刷 : 整数)
		HUI窗口.静态呈现到时(7, 代次)
		打印整数([[停滚刷新增]], 组件基类.玻璃刷新代次 - 刷新前)
		打印整数([[停滚待刷]], 组件基类.玻璃冻结待刷 : 整数)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static --placeholder-externals \
    "$TMP/hui-drawer-blur3-stub.t" \
    stdlib-t/图像/安卓_图像类.t stdlib-t/工具类/安卓_像素单位转换.t \
    stdlib-t/环境/安卓_窗口.t stdlib-t/组件/安卓_可视化组件.t \
    stdlib-t/组件/安卓_画板.t stdlib-t/组件/安卓_窗口组件基础类.t \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t stdlib-t-hui/平台桥.t \
    "$TMP/hui-frame4-android.t" -o "$TMP/hui-frame4-android" \
    >"$TMP/hui-frame4-android.build.log" 2>&1 || {
    echo "FAIL frame4-android probe build"; tail -5 "$TMP/hui-frame4-android.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-frame4-android" >"$TMP/hui-frame4-android.out" 2>&1 || {
    echo "FAIL frame4-android probe run"; cat "$TMP/hui-frame4-android.out"; exit 1; }
python3 - "$TMP/hui-frame4-android.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
for k, w in [('分离面', '2'), ('压视口面', '1'),
             ('动画帧分离面', '2'), ('动画帧压视口面', '0'),
             ('动画帧冻结', '0'), ('无模糊压视口面', '0'),
             ('滚动中刷新增', '0'), ('滚动中待刷', '1'),
             ('停滚刷新增', '1'), ('停滚待刷', '0')]:
    if kv.get(k) != w:
        fails.append(f'{k}={kv.get(k)} want {w}')
if fails:
    print('FAIL frame4-android probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS frame4-android probe (separated-face/settle-defer)')
PYEOF
    echo "FAIL frame4-android probe assertions"; cat "$TMP/hui-frame4-android.out"; exit 1; }
echo "PASS frame4 android capture-skip persistence + settle defer probe"

# frame4 原生按钮阴影环带: 6 层不透明预混合阴影旧路
# 逐层全矩形填充后被不透明渐变覆盖内区, 写入量约
# 一屏/按钮; 环带只绘层矩形减内区 (含内缘 1dp 与
# 角弧), 像素差仅 AA 一阶 (探针实测 42/2592000),
# 带裁剪逐像素同, 批量写入降至约 1/3。旧树无
# 画阴影层/批量像素写入数, 同探针编译失败。
cat >"$TMP/hui-frame4-shadow.t" <<'TEOF'
包名 探针.帧时四阴影

类 启动类
	@静态
	方法 影色(层 : 整数) : 整数
		变量 填充色 : 整数 = 0XFF1763EB
		变量 影比 : 小数 = 0.20 * ((层 : 小数) + 1.0) / 21.0 * 3.5
		变量 底色 : 整数 = 主题.背景色
		变量 红 : 整数 = (((HUI颜色.取红色(填充色) : 小数) * 影比 + (HUI颜色.取红色(底色) : 小数) * (1.0 - 影比)) : 整数)
		变量 绿 : 整数 = (((HUI颜色.取绿色(填充色) : 小数) * 影比 + (HUI颜色.取绿色(底色) : 小数) * (1.0 - 影比)) : 整数)
		变量 蓝 : 整数 = ((((填充色 & 255) : 小数) * 影比 + ((底色 & 255) : 小数) * (1.0 - 影比)) : 整数)
		返回 (255 * 16777216) | (红 * 65536) | (绿 * 256) | 蓝
	结束 方法
	@静态
	方法 绘参考(画布 : HUI光栅画布)
		画布.填充(主题.背景色)
		变量 层 : 整数 = 0
		循环(层 < 6)
			变量 扩 : 小数 = 4.0 - (层 : 小数)
			变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(影色(层), 12.0, 真)
			画布.画圆角矩形(16.0 - 扩, 100.0 + 2.0 - 扩, 379.0 + 扩 * 2.0, 48.0 + 扩 * 2.0, 12.0 + 扩, 12.0 + 扩, 笔)
			层 = 层 + 1
		结束 循环
		画布.画渐变圆角矩形(16.0, 100.0, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
	结束 方法
	@静态
	方法 绘环带(画布 : HUI光栅画布)
		画布.填充(主题.背景色)
		变量 层 : 整数 = 0
		循环(层 < 6)
			变量 扩 : 小数 = 4.0 - (层 : 小数)
			画布.画阴影层(16.0, 100.0, 379.0, 48.0, 12.0, 扩, 2.0, 影色(层))
			层 = 层 + 1
		结束 循环
		画布.画渐变圆角矩形(16.0, 100.0, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
	结束 方法
	@静态
	方法 启动方法() : 整数
		主题.设置家族(主题.HUI亮)
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(1080, 2400, 2.625, 0, 0)
		变量 数据 : 整数[] = 画布.取像素()
		变量 快照 : 整数[1080 * 2400]
		变量 写前 : 整数 = 画布.批量像素写入数
		绘参考(画布)
		变量 参考写入 : 整数 = 画布.批量像素写入数 - 写前
		变量 i : 整数 = 0
		循环(i < 1080 * 2400)
			快照[i] = 数据[i]
			i = i + 1
		结束 循环
		写前 = 画布.批量像素写入数
		绘环带(画布)
		变量 环带写入 : 整数 = 画布.批量像素写入数 - 写前
		变量 差异 : 整数 = 0
		i = 0
		循环(i < 1080 * 2400)
			如果 数据[i] != 快照[i] 则
				差异 = 差异 + 1
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[像素差=]] + 差异.到文本())
		控制台.输出行([[参考写入=]] + 参考写入.到文本())
		控制台.输出行([[环带写入=]] + 环带写入.到文本())
		控制台.输出行([[环带次数=]] + 画布.阴影环带次数.到文本())
		// 带裁剪下同等价 (滚动缘带重绘口径): 同一起点
		// 清带底后全层参考 vs 环带, 逐像素对照。
		绘参考(画布)
		i = 0
		循环(i < 1080 * 2400)
			快照[i] = 数据[i]
			i = i + 1
		结束 循环
		画布.保存状态()
		画布.裁剪矩形(0.0, 110.0, 403.0, 20.0)
		变量 底笔 : HUI画笔 = HUI绘制工具.配置画笔(主题.背景色, 12.0, 假)
		画布.画矩形(0.0, 110.0, 403.0, 20.0, 底笔)
		变量 层二 : 整数 = 0
		循环(层二 < 6)
			变量 扩二 : 小数 = 4.0 - (层二 : 小数)
			变量 笔二 : HUI画笔 = HUI绘制工具.配置画笔(影色(层二), 12.0, 真)
			画布.画圆角矩形(16.0 - 扩二, 100.0 + 2.0 - 扩二, 379.0 + 扩二 * 2.0, 48.0 + 扩二 * 2.0, 12.0 + 扩二, 12.0 + 扩二, 笔二)
			层二 = 层二 + 1
		结束 循环
		画布.画渐变圆角矩形(16.0, 100.0, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
		画布.恢复状态()
		变量 带快照 : 整数[1080 * 2400]
		i = 0
		循环(i < 1080 * 2400)
			带快照[i] = 数据[i]
			数据[i] = 快照[i]
			i = i + 1
		结束 循环
		画布.保存状态()
		画布.裁剪矩形(0.0, 110.0, 403.0, 20.0)
		底笔 = HUI绘制工具.配置画笔(主题.背景色, 12.0, 假)
		画布.画矩形(0.0, 110.0, 403.0, 20.0, 底笔)
		层二 = 0
		循环(层二 < 6)
			变量 扩三 : 小数 = 4.0 - (层二 : 小数)
			画布.画阴影层(16.0, 100.0, 379.0, 48.0, 12.0, 扩三, 2.0, 影色(层二))
			层二 = 层二 + 1
		结束 循环
		画布.画渐变圆角矩形(16.0, 100.0, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
		画布.恢复状态()
		变量 带差异 : 整数 = 0
		i = 0
		循环(i < 1080 * 2400)
			如果 数据[i] != 带快照[i] 则
				带差异 = 带差异 + 1
			结束 如果
			i = i + 1
		结束 循环
		控制台.输出行([[带像素差=]] + 带差异.到文本())
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-blit-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t \
    stdlib-t-hui/主题.t stdlib-t-hui/样式.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/按钮.t stdlib-t-hui/文本.t stdlib-t-hui/光栅.t \
    stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    "$TMP/hui-frame4-shadow.t" -o "$TMP/hui-frame4-shadow" \
    >"$TMP/hui-frame4-shadow.build.log" 2>&1 || {
    echo "FAIL frame4-shadow probe build"; tail -5 "$TMP/hui-frame4-shadow.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-frame4-shadow" >"$TMP/hui-frame4-shadow.out" 2>&1 || {
    echo "FAIL frame4-shadow probe run"; cat "$TMP/hui-frame4-shadow.out"; exit 1; }
python3 - "$TMP/hui-frame4-shadow.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
diff = int(kv.get('像素差', '999999'))
band = int(kv.get('带像素差', '999999'))
ref = int(kv.get('参考写入', '0'))
ring = int(kv.get('环带写入', '999999999'))
if diff > 100:
    fails.append(f'像素差={diff} want <=100')
if band != 0:
    fails.append(f'带像素差={band} want 0')
if kv.get('环带次数') != '6':
    fails.append(f"环带次数={kv.get('环带次数')} want 6")
if ring * 2 >= ref:
    fails.append(f'环带写入={ring} 参考写入={ref} want ring*2<ref')
if fails:
    print('FAIL frame4-shadow probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print(f'PASS frame4-shadow probe (diff={diff} band={band} writes {ref}->{ring})')
PYEOF
    echo "FAIL frame4-shadow probe assertions"; cat "$TMP/hui-frame4-shadow.out"; exit 1; }
echo "PASS frame4 native button shadow ring probe $(grep 参考写入 "$TMP/hui-frame4-shadow.out") $(grep 环带写入 "$TMP/hui-frame4-shadow.out")"

# frame5 (2026-12-27 device143): 原生渐变底色双绘
# 消除 (批量写入 187067->125315, 全屏像素和与旧
# 整块底色路逐值同, 基线 2b5c1ee 同探针实测)、
# 光栅字形裁剪跳过 (带外整字不光栅, 带内像素
# 同)、虚拟列表预热增量+条目带测量短路 (同偏移
# 二次全绘宽缓存命中/未命中增量 0, 旧约 +28)、
# 无障碍门控 66->100ms (90ms 延后/100ms 同步)。
# 旧树无字形裁剪跳过数同探针编译失败, 渐变写入/
# 列表命中增/门控90 均为旧 FAIL 行为针。
cat >"$TMP/hui-frame5-stub.t" <<'TEOF'
包名 探针.语义桩

@全局类
类 探针记录
	@静态
	变量 开关事件 : 整数 = 0
	@静态
	变量 按钮事件 : 整数 = 0
	@静态
	变量 姓名事件 : 整数 = 0
	@静态
	变量 滑杆事件 : 整数 = 0
	@静态
	变量 下拉事件 : 整数 = 0
	@静态
	变量 列表事件 : 整数 = 0
结束 类
TEOF
cat >"$TMP/hui-frame5.t" <<'TEOF'
包名 探针.帧时五

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法
	@静态
	方法 像素差(甲 : 整数[], 乙 : 整数[]) : 整数
		变量 差 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 1080 * 2400)
			如果 甲[i] != 乙[i] 则
				差 = 差 + 1
			结束 如果
			i = i + 1
		结束 循环
		返回 差
	结束 方法
	@静态
	方法 启动方法() : 整数
		主题.设置家族(主题.HUI亮)
		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(1080, 2400, 2.625, 0, 0)
		变量 数据 : 整数[] = 画布.取像素()
		变量 快照 : 整数[1080 * 2400]
		// 渐变快路: 批量写入旧 187067 -> 新 125315,
		// 全屏像素和与旧整块底色路逐值同 (基线
		// 2b5c1ee 同探针实测和=576210339/318339918)。
		画布.填充(主题.背景色)
		变量 写前 : 整数 = 画布.批量像素写入数
		画布.画渐变圆角矩形(16.3, 100.7, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
		打印整数([[渐变写入]], 画布.批量像素写入数 - 写前)
		变量 和 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 1080 * 2400)
			和 = 和 * 31 + 数据[i]
			i = i + 1
		结束 循环
		打印整数([[渐变和]], 和)
		画布.填充(主题.背景色)
		画布.画渐变圆角矩形(16.0, 100.0, 379.0, 48.0, 12.0, 0XFF3D7EF0, 0XFF1763EB)
		和 = 0
		i = 0
		循环(i < 1080 * 2400)
			和 = 和 * 31 + 数据[i]
			i = i + 1
		结束 循环
		打印整数([[渐变整和]], 和)
		// 字形裁剪跳过: 右带裁剪下左部文字整字跳过,
		// 带内像素与无裁剪同, 带外不写。
		画布.填充(主题.背景色)
		变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF000000, 16.0, 假)
		画布.画文字(16.0, 200.0, [[打开抽屉看玻璃透彩拖导航药丸]], 笔)
		i = 0
		循环(i < 1080 * 2400)
			快照[i] = 数据[i]
			i = i + 1
		结束 循环
		画布.填充(主题.背景色)
		变量 跳前 : 整数 = 画布.字形裁剪跳过数
		画布.保存状态()
		画布.裁剪矩形(200.0, 190.0, 211.0, 40.0)
		画布.画文字(16.0, 200.0, [[打开抽屉看玻璃透彩拖导航药丸]], 笔)
		画布.恢复状态()
		打印整数([[字形跳过]], 画布.字形裁剪跳过数 - 跳前)
		变量 带内差 : 整数 = 0
		变量 纵 : 整数 = 0
		循环(纵 < 2400)
			变量 横 : 整数 = 0
			循环(横 < 1080)
				如果 横 >= 525 且 横 < 1080 且 纵 >= 498 且 纵 < 604 则
					如果 数据[纵 * 1080 + 横] != 快照[纵 * 1080 + 横] 则
						带内差 = 带内差 + 1
					结束 如果
				结束 如果
				横 = 横 + 1
			结束 循环
			纵 = 纵 + 1
		结束 循环
		打印整数([[字形带内差]], 带内差)
		// 虚拟列表预热增量+条目带短路: 同偏移二次全绘
		// 宽缓存命中/未命中增量应为零 (旧路预热+逐项
		// 测量每帧命中约 28 次)。
		变量 列表 : 虚拟列表 = 创建 虚拟列表
		列表.项目数量 = 200
		列表.项目高度 = 56.0
		列表.测量(411.428, 778.0)
		组件基类.滚动容器数 = 0
		列表.排布(0.0, 56.0, 411.428, 778.0)
		画布.填充(主题.背景色)
		列表.绘制(画布)
		变量 命中前 : 整数 = HUI绘制工具.宽缓存命中
		变量 未命中前 : 整数 = HUI绘制工具.宽缓存未命中
		画布.填充(主题.背景色)
		列表.绘制(画布)
		打印整数([[列表命中增]], HUI绘制工具.宽缓存命中 - 命中前)
		打印整数([[列表未命中增]], HUI绘制工具.宽缓存未命中 - 未命中前)
		// 无障碍门控 100ms
		打印整数([[门控90延后]], HUI无障碍门控.判定(真, 真, 1000, 1090))
		打印整数([[门控100同步]], HUI无障碍门控.判定(真, 真, 1000, 1100))
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static --placeholder-externals "$TMP/hui-frame5-stub.t" \
    stdlib-t/图像/安卓_图像类.t stdlib-t/工具类/安卓_像素单位转换.t \
    stdlib-t/环境/安卓_窗口.t stdlib-t/组件/安卓_可视化组件.t \
    stdlib-t/组件/安卓_画板.t stdlib-t/组件/安卓_窗口组件基础类.t \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t \
    stdlib-t-hui/主题.t stdlib-t-hui/样式.t stdlib-t-hui/文本.t \
    stdlib-t-hui/按钮.t stdlib-t-hui/输入.t stdlib-t-hui/选择.t \
    stdlib-t-hui/展示.t stdlib-t-hui/滚动.t stdlib-t-hui/导航.t \
    stdlib-t-hui/呈现.t stdlib-t-hui/语义.t stdlib-t-hui/光栅.t \
    stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t stdlib-t-hui/平台桥.t \
    "$TMP/hui-frame5.t" -o "$TMP/hui-frame5" \
    >"$TMP/hui-frame5.build.log" 2>&1 || {
    echo "FAIL frame5 probe build"; tail -5 "$TMP/hui-frame5.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-frame5" >"$TMP/hui-frame5.out" 2>&1 || {
    echo "FAIL frame5 probe run"; cat "$TMP/hui-frame5.out"; exit 1; }
python3 - "$TMP/hui-frame5.out" <<'PYEOF' || {
import sys
kv = {}
for ln in open(sys.argv[1], encoding='utf-8').read().splitlines():
    if '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
fails = []
def chk(key, want):
    if kv.get(key) != str(want):
        fails.append(f"{key}={kv.get(key)} want {want}")
writes = int(kv.get('渐变写入', '999999999'))
if writes >= 150000:
    fails.append(f'渐变写入={writes} want <150000 (old 187067)')
chk('渐变和', 576210339)
chk('渐变整和', 318339918)
if int(kv.get('字形跳过', '0')) <= 0:
    fails.append(f"字形跳过={kv.get('字形跳过')} want >0")
chk('字形带内差', 0)
chk('列表命中增', 0)
chk('列表未命中增', 0)
chk('门控90延后', 2)
chk('门控100同步', 1)
chk('探针', '完成')
if fails:
    print('FAIL frame5 probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print(f"PASS frame5 probe (gradient writes={writes} glyph-skip={kv.get('字形跳过')})")
PYEOF
    echo "FAIL frame5 probe assertions"; cat "$TMP/hui-frame5.out"; exit 1; }
echo "PASS frame5 gradient/glyph-clip/list-warm/gate probe"
# frame5 日志限频针: 延迟呈现种类 5/6/7 不打日志
# (双载体两处守卫), 无障碍发布日志只在数量/焦点
# 变化时打; 日志串本身保留 (dex 针在前段)。
test "$(grep -c 'if (kind <= 4)' stdlib-t-hui/平台桥.t)" = "2" || {
    echo "FAIL frame5 timer log rate-limit guards"; exit 1; }
grep -q "huiSemLoggedCount" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame5 a11y log rate-limit"; exit 1; }
grep -q "排呈现计时(6, 1, 110)" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame5 a11y trailing 110ms"; exit 1; }
echo "PASS frame5 log rate-limit needles"

# 合并139 语义对账针: 待捕获优先守卫须同时挂在冻结
# 跳捕获与捕获节流两条件上 (drawer-blur3 待捕获不得
# 被 frame2 跳捕获抵消), 大面诊断与冻结针日志方法
# 须同在平台桥 (合并冲突两方法都保留)。
grep -q "本帧捕获 且 待捕获优先 == 假 且 玻璃硬件可绘 且 上帧冻结命中数" \
    stdlib-t-hui/平台桥.t || { echo "FAIL merge139 freeze pending guard"; exit 1; }
grep -q "本帧捕获 且 待捕获优先 == 假 且 玻璃硬件可绘 且 上次捕获毫秒" \
    stdlib-t-hui/平台桥.t || { echo "FAIL merge139 throttle pending guard"; exit 1; }
# frame3 针: 冻结计数跨遍累积 (呈现遍不重置, 旧每遍
# 重置使上帧冻结恒 0 冻结跳捕获永不触发) + 双载体
# frozen/route 日志针落地 (device139 双空)。
grep -q "如果 呈现遍 == 假 则" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame3 frozen count accumulate"; exit 1; }
grep -q "hui glass scroll frozen native" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame3 native frozen log"; exit 1; }
grep -q "hui frame route=2 native" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame3 route2 log"; exit 1; }
grep -q "hui glass frame cap=" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame3 frame decision log"; exit 1; }
echo "PASS frame3 frozen-accumulate/log needles"
grep -q "hui glass large path=" stdlib-t-hui/平台桥.t || {
    echo "FAIL merge139 large diag needle"; exit 1; }
grep -q "hui glass scroll frozen activity" stdlib-t-hui/平台桥.t || {
    echo "FAIL merge139 frozen needle"; exit 1; }
echo "PASS merge139 pending-capture priority + dual needles"

# frame2 (2026-12-27 device141): 透镜快照矩形伸出
# 屏外时存储钳后矩形与未钳请求差恒 >1dp, 旧比较
# 每帧重取快照+呈现遍恒置待捕获, 冻结/节流被待
# 捕获优先挡死 (cap=1 pending=1 frozen=2 两遍整
# 树每滚动帧, 安卓 26/44ms)。有效性比较须用请求
# 矩形字段, 采样映射仍用钳后矩形。旧树无此字段
# 即 FAIL。
grep -q "透镜快照请求左 = 根快左" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame2 lens snapshot request rect store"; exit 1; }
grep -q "绝对值(根快左 - 透镜快照请求左)" stdlib-t-hui/平台桥.t || {
    echo "FAIL frame2 lens snapshot request rect compare"; exit 1; }
if grep -q "绝对值(根快左 - 透镜快照左)" stdlib-t-hui/平台桥.t; then
    echo "FAIL frame2 lens snapshot clamped compare remains"; exit 1; fi
echo "PASS frame2 lens snapshot request-rect needles"

# drawer-blur4 (2026-12-27 device139): 大面 80 行全
# path=1 bmp=0x0, 捕获位图恒空。定因: 基本库
# 位图配置.ARGB_8888 指代类静态常量 peer holder 无
# Java 字段、静态 @code 初始化块被丢弃, 原生静态槽
# 只读无写恒空, createBitmap(w,h,null) 返回空。
# 修复走平台桥 @code 叶子直构。旧树源码含六处
# 位图配置.ARGB_8888) 调用且 theme dex 无 ARGB_8888
# 串即旧 FAIL; 新树源码零调用且 dex 含真枚举字段串。
if grep -q "位图配置.ARGB_8888)" stdlib-t-hui/平台桥.t; then
    echo "FAIL drawer-blur4 platform bridge reads null config constant"; exit 1; fi
grep -q "Bitmap.Config.ARGB_8888" stdlib-t-hui/平台桥.t || {
    echo "FAIL drawer-blur4 bitmap leaf needle"; exit 1; }
if [ -f "$TMP/theme-activity.dex" ]; then
    grep -aq "ARGB_8888" "$TMP/theme-activity.dex" || {
        echo "FAIL drawer-blur4 activity dex missing ARGB_8888 field"; exit 1; }
    # drawer-blur5 (2026-12-27 device140): 叶子 dex 虽含
    # ARGB_8888 串, sget owner 却是位图配置 peer holder
    # (无此字段, NoSuchFieldError 被吞叶子仍返空,
    # bmp=0x0 grad_in 23.0)。@code 是 Java 语义:
    # Bitmap.Config.ARGB_8888 须 sget 真枚举类, holder
    # 同名 .t 常量不得遮蔽目标类真实字段。旧包 dexdump
    # sget owner 为 .../p/P<hash>; 新包须为 Bitmap$Config。
    DEX141="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
    if [ -x "$DEX141" ]; then
        "$DEX141" -d "$TMP/theme-activity.dex" > "$TMP/theme-dexdump.txt" 2>&1 || {
            echo "FAIL drawer-blur5 dexdump run"; exit 1; }
        grep -q "sget-object.*Landroid/graphics/Bitmap\$Config;.ARGB_8888" \
            "$TMP/theme-dexdump.txt" || {
            echo "FAIL drawer-blur5 ARGB_8888 sget owner not Bitmap Config"; exit 1; }
        if grep -qE "sget-object.*Lcom/.*/p/P[0-9a-f]+;.ARGB_8888" \
            "$TMP/theme-dexdump.txt"; then
            echo "FAIL drawer-blur5 ARGB_8888 sget on peer holder"; exit 1; fi
    fi
fi
echo "PASS drawer-blur4 bitmap config leaf (capture bitmap non-null path)"

# drawer-blur6 (2026-12-27 device141): 位图叶子生效后
# 大面 path=5/3 bmp=1080x2400, 但抽屉面近全透明
# grad_in 76.0、透镜快照 nonzero=0。定因: 叶子 pack
# 只转换 String/[Ljava/lang/Object;, [I 参数
# (玻璃取像素/玻璃置像素/从颜色组创建位图叶子) 落
# p7_java_of_native 对未登记原生堆数组返 null,
# getPixels/setPixels/createBitmap(int[]) 在叶子内
# NPE 被吞: 捕获像素不落地、模糊小图恒透明贴回。
# 修复: 原始数组描述符跨界 (New<Prim>Array+SetRegion
# 入、GetRegion 写回/返回, [B[S[I[J[F[D 整段拷贝,
# [Z[C 宽不一致具名 fail-closed), 含转发/访问器/事件。
# 针 (执行级, 非含串): fake-JNI harness 跑 fixture
# 事件, 叶子验入参内容 {11,22,33} 后写 99, 写回与
# 返回 int[] {7,8,9} 全对才 Toast 精确文本; 旧包
# [I 恒 null 叶子 NPE、Toast 不出即旧 FAIL。
cat >"$TMP/prim-array.t" <<'TEOF'
@导入Java("android.content.Context")
@指代类("android.content.Context")
@禁止创建对象
类 演示环境
	方法 弹出提示(内容 : 对象, 长时显示 : 逻辑型 = 假)
		code android.widget.Toast.makeText(#this, String.valueOf(#内容), #长时显示 ? 1 : 0).show();
	结束 方法
结束 类
类 演示像素
	方法 填充演示(目标 : 整数[])
		code #目标[0] = 99;
	结束 方法
	方法 取像素演示() : 整数[]
		code return new int[] { 7, 8, 9 };
	结束 方法
结束 类
类 启动演示
	变量 环境 : 演示环境
	事件 启动演示:创建完毕()
		变量 演示 : 演示像素 = 创建 演示像素()
		变量 像素 : 整数[3]
		像素[0] = 11
		像素[1] = 22
		像素[2] = 33
		演示.填充演示(像素)
		变量 返回像素 : 整数[] = 演示.取像素演示()
		如果 像素[0] == 99 且 像素[1] == 22 且 像素[2] == 33 且 返回像素[0] == 7 且 返回像素[1] == 8 且 返回像素[2] == 9 则
			环境.弹出提示([[99/22/33/7/8/9]], 真)
		否则
			环境.弹出提示([[bad]], 真)
		结束 如果
	结束 事件
结束 类
TEOF
"$BIN" build-t-apk --carrier activity --export-all \
    --placeholder-externals --runtime-dir src/runtime \
    --package com.example.primarray --label primarray \
    --so-name tpl "$TMP/prim-array.t" \
    -o "$TMP/prim-array-activity.apk" \
    >"$TMP/prim-array-build.log" 2>&1 || {
    echo "FAIL drawer-blur6 prim-array fixture build"
    tail -5 "$TMP/prim-array-build.log"; exit 1; }
"$BIN" verify-t-apk "$TMP/prim-array-activity.apk" >/dev/null 2>&1 || {
    echo "FAIL drawer-blur6 prim-array fixture verify"; exit 1; }
python3 - "$TMP/prim-array-activity.apk" "$TMP/prim-array.so" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
open(sys.argv[2], "wb").write(so)
# Independent ELF parse: conversion helpers must exist as
# symbols with real BL call sites (old .so: no helper, the
# [I argument packed null). Log strings are release-
# stripped, so symbols+calls are the host evidence.
for desc in (b"([I)V", b"()[I"):
    assert desc in so, desc
e_shoff = struct.unpack_from("<Q", so, 0x28)[0]
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", so, 0x3A)
secs = []
for i in range(e_shnum):
    off = e_shoff + i * e_shentsize
    name, typ = struct.unpack_from("<II", so, off)
    addr, offset, size = struct.unpack_from("<QQQ", so, off + 16)
    link, entsize = struct.unpack_from("<I", so, off + 40)[0], \
        struct.unpack_from("<Q", so, off + 56)[0]
    secs.append((name, typ, addr, offset, size, link, entsize))
shstr = secs[e_shstrndx]
def sec_name(sec):
    start = shstr[3] + sec[0]
    end = so.index(b"\0", start)
    return so[start:end].decode()
syms = {}
text = None
for sec in secs:
    if sec_name(sec) == ".text":
        text = sec
    if sec[1] in (2, 11):
        strsec = secs[sec[5]]
        for j in range(sec[4] // sec[6]):
            off = sec[3] + j * sec[6]
            nm = struct.unpack_from("<I", so, off)[0]
            shndx = struct.unpack_from("<H", so, off + 6)[0]
            val = struct.unpack_from("<Q", so, off + 8)[0]
            if nm and shndx:
                start = strsec[3] + nm
                end = so.index(b"\0", start)
                syms[so[start:end].decode()] = val
assert text is not None
def bl_calls(target):
    n = 0
    for k in range(0, text[4] - 3, 4):
        w = struct.unpack_from("<I", so, text[3] + k)[0]
        if w & 0xFC000000 == 0x94000000:
            imm = w & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            if text[2] + k + imm * 4 == target:
                n += 1
    return n
for name in ("p7_prim_array_to_java", "p7_prim_array_from_java",
             "p7_prim_array_copy_back"):
    assert name in syms, name
    calls = bl_calls(syms[name])
    assert calls >= 1, (name, calls)
    print("%s: %d BL call site(s)" % (name, calls))
PYEOF
[ $? -eq 0 ] || { echo "FAIL drawer-blur6 prim-array .so call sites"; exit 1; }
if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 && \
   [ -x /usr/bin/qemu-aarch64 ] && \
   [ -e /usr/aarch64-linux-gnu/lib/libc.so.6 ]; then
    mkdir -p "$TMP/prim-fakejni-stubs"
    cat >"$TMP/prim-fakejni-logstub.c" <<'EOF'
#include <stdio.h>
#include <stdarg.h>
int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[log %s] ", tag);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    (void)prio;
    return 0;
}
EOF
    aarch64-linux-gnu-gcc -shared -fPIC \
        -o "$TMP/prim-fakejni-stubs/liblog.so" \
        "$TMP/prim-fakejni-logstub.c"
    ln -sf /usr/aarch64-linux-gnu/lib/libc.so.6 \
        "$TMP/prim-fakejni-stubs/libc.so"
    ln -sf /usr/aarch64-linux-gnu/lib/libdl.so.2 \
        "$TMP/prim-fakejni-stubs/libdl.so"
    aarch64-linux-gnu-gcc -O1 -Wall -Wextra \
        -o "$TMP/fake-jni-prim-array" \
        "$ROOT/tools/fake-jni-prim-array.c" -ldl
    if ! /usr/bin/qemu-aarch64 -L /usr/aarch64-linux-gnu \
            -E LD_LIBRARY_PATH="$TMP/prim-fakejni-stubs" \
            "$TMP/fake-jni-prim-array" "$TMP/prim-array.so" \
            >"$TMP/prim-fakejni.out" 2>&1; then
        cat "$TMP/prim-fakejni.out"
        echo "FAIL drawer-blur6 fake-jni prim-array event"; exit 1
    fi
    grep -q "PASS: toast exact" "$TMP/prim-fakejni.out" || {
        cat "$TMP/prim-fakejni.out"
        echo "FAIL drawer-blur6 fake-jni prim-array toast"; exit 1; }
    echo "PASS drawer-blur6 prim-array crossing fake-jni (in/copy-back/return)"
else
    echo "SKIP drawer-blur6 fake-jni run (aarch64 gcc/qemu/sysroot missing)"
fi
grep -q "hui glass small srcnonzero=" stdlib-t-hui/平台桥.t || {
    echo "FAIL drawer-blur6 small-glass diag needle"; exit 1; }
echo "PASS drawer-blur6 prim-array leaf crossing + small-glass diag"

# merge140 语义针 (2026-12-27): 捕获位图真非空后真
# 采样入槽, 冻结跳捕获须在待捕获优先守卫下成立
# (待捕获帧不跳捕获/节流, 冻结命中帧待捕获为假
# 正常跳); 透镜贴回缓存 (光栅原生) 与叶子位图
# (安卓透镜小图/离屏) 分载体共存。单线树各缺一针
# 即旧 FAIL。
grep -q "本帧捕获 且 待捕获优先 == 假 且 玻璃硬件可绘 且 上帧冻结命中数" \
    stdlib-t-hui/平台桥.t || { echo "FAIL merge140 freeze pending guard"; exit 1; }
grep -q "如果 呈现遍 == 假 则" stdlib-t-hui/平台桥.t || {
    echo "FAIL merge140 frozen accumulate"; exit 1; }
grep -q "Bitmap.Config.ARGB_8888" stdlib-t-hui/平台桥.t || {
    echo "FAIL merge140 bitmap leaf"; exit 1; }
grep -q "透镜贴回命中数" stdlib-t-hui/光栅.t || {
    echo "FAIL merge140 lens blit cache"; exit 1; }
echo "PASS merge140 capture-freeze priority + leaf/blit coexist"

# 键盘面板 (2026-12-26): 点非输入区收键盘 + 导航
# 面板展开态纵向药丸拖动液态。旧树同探针 FAIL:
# 核心无点非输入区收键盘 (编译未定义符号), 面板
# 纵移药丸不动 12,2,256,36 且拖后选中恒 0。键盘
# 守卫经窗口桩焦点断言 (真窗口清焦点触发双载体
# 显示输入法(假) wanted 门控), 分发顺序/点按门控
# 源码针在探针后。MD/紧凑不拖同探针断言。
cat >"$TMP/hui-kbpanel.t" <<'TEOF'
包名 探针.键盘面板

类 记录画布三 : HUI画布
	方法 打印形(名 : 文本, 左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 色 : 整数)
		控制台.输出行(名 + [[ ]] + (左位 : 整数).到文本() + [[ ]] + (上位 : 整数).到文本() + [[ ]] + (宽 : 整数).到文本() + [[ ]] + (高 : 整数).到文本() + [[ ]] + 色.到文本())
	结束 方法
	方法 画圆角矩形(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		打印形([[圆角]], 左位, 上位, 宽, 高, 画笔.颜色值)
	结束 方法
	方法 画毛玻璃(左位 : 小数, 上位 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		打印形([[玻璃]], 左位, 上位, 宽, 高, 面色)
	结束 方法
结束 类

类 启动类
	@静态
	方法 打印逻辑(名 : 文本, 值 : 逻辑型)
		如果 值 则
			控制台.输出行(名 + [[=1]])
		否则
			控制台.输出行(名 + [[=0]])
		结束 如果
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 画布 : 记录画布三 = 创建 记录画布三
		HUI动画时钟.设置虚拟模式(真)
		主题.设置家族(主题.HUI亮)
		// 键盘: 点非输入区收键盘守卫 (窗口桩焦点即
		// 真窗口设置焦点落点; 真窗口经此清焦点触发
		// 显示输入法(假) wanted 门控)。
		变量 窗口 : HUI窗口 = 创建 HUI窗口
		变量 输入一 : 输入框 = 创建 输入框
		变量 输入二 : 输入框 = 创建 输入框
		变量 按钮一 : 按钮组件 = 创建 按钮组件
		输入一.确保初始化()
		输入二.确保初始化()
		窗口.设置焦点(输入一)
		打印逻辑([[点空收键盘]], 组件基类.点非输入区收键盘(窗口, 空, 输入一, 窗口.取焦点组件(), -100.0, -100.0, 真))
		打印逻辑([[点空后焦点空]], 窗口.取焦点组件() == 空)
		窗口.设置焦点(输入一)
		打印逻辑([[点自身不收]], 组件基类.点非输入区收键盘(窗口, 输入一, 输入一, 窗口.取焦点组件(), -100.0, -100.0, 真) == 假 且 窗口.取焦点组件() == 输入一)
		打印逻辑([[点他输入不收]], 组件基类.点非输入区收键盘(窗口, 输入二, 输入一, 窗口.取焦点组件(), -100.0, -100.0, 真) == 假 且 窗口.取焦点组件() == 输入一)
		窗口.设置焦点(按钮一)
		打印逻辑([[点击已转移不收]], 组件基类.点非输入区收键盘(窗口, 空, 输入一, 窗口.取焦点组件(), -100.0, -100.0, 真) == 假 且 窗口.取焦点组件() == 按钮一)
		打印逻辑([[非输入焦点不收]], 组件基类.点非输入区收键盘(窗口, 空, 按钮一, 窗口.取焦点组件(), -100.0, -100.0, 真) == 假 且 窗口.取焦点组件() == 按钮一)
		窗口.设置焦点(输入一)
		打印逻辑([[点非输入组件收]], 组件基类.点非输入区收键盘(窗口, 按钮一, 输入一, 窗口.取焦点组件(), -100.0, -100.0, 真) 且 窗口.取焦点组件() == 空)
		变量 容器一 : 纵向布局 = 创建 纵向布局
		容器一.添加组件(输入一)
		变量 状态文 : 文本组件 = 创建 文本组件
		状态文.文本 = [[就绪]]
		容器一.添加组件(状态文)
		容器一.测量(400.0, 400.0)
		容器一.排布(0.0, 0.0, 400.0, 400.0)
		窗口.设置焦点(输入一)
		// 点位在输入 bounds 内+命中祖先不收 (device131)
		打印逻辑([[点祖先容器不收]], 组件基类.点非输入区收键盘(窗口, 容器一, 输入一, 窗口.取焦点组件(), 输入一.左 + 1.0, 输入一.上 + 1.0, 真) == 假 且 窗口.取焦点组件() == 输入一)
		// 点位在 bounds 外+命中祖先收: 状态文本/容器
		// 空白 (device132-135 dismissed False 旧败:
		// 旧守卫不分点位恒不收)
		打印逻辑([[点祖先容器外收]], 组件基类.点非输入区收键盘(窗口, 容器一, 输入一, 窗口.取焦点组件(), 200.0, 380.0, 真) 且 窗口.取焦点组件() == 空)
		窗口.设置焦点(输入一)
		打印逻辑([[点状态文本收]], 组件基类.点非输入区收键盘(窗口, 状态文, 输入一, 窗口.取焦点组件(), 状态文.左 + 1.0, 状态文.上 + 1.0, 真) 且 窗口.取焦点组件() == 空)
		变量 底栏一 : 底栏 = 创建 底栏
		底栏一.选项文本 = [[首页|发现|我的]]
		窗口.设置焦点(输入一)
		打印逻辑([[点底栏收]], 组件基类.点非输入区收键盘(窗口, 底栏一, 输入一, 窗口.取焦点组件(), 200.0, 850.0, 真) 且 窗口.取焦点组件() == 空)
		窗口.设置焦点(输入一)
		打印逻辑([[点空内不收]], 组件基类.点非输入区收键盘(窗口, 空, 输入一, 窗口.取焦点组件(), 输入一.左 + 1.0, 输入一.上 + 1.0, 真) == 假 且 窗口.取焦点组件() == 输入一)
		// device142 reshown 双载体 False 旧败: 键盘本关
		// (按下 wanted 假) 重点输入框, 按下弹起抬起误收;
		// 命中底栏+点位 bounds 外隔离 wanted 门控一条。
		窗口.设置焦点(输入一)
		打印逻辑([[键盘本关重点不收]], 组件基类.点非输入区收键盘(窗口, 底栏一, 输入一, 窗口.取焦点组件(), 200.0, 850.0, 假) == 假 且 窗口.取焦点组件() == 输入一)
		// 点位在输入 bounds 内命中他组件 (覆盖层/按钮)
		// 不收: 点输入区不是点非输入区 (旧守卫只护祖先
		// /空命中, 他组件命中照收)。
		打印逻辑([[点输入内命中他组件不收]], 组件基类.点非输入区收键盘(窗口, 按钮一, 输入一, 窗口.取焦点组件(), 输入一.左 + 1.0, 输入一.上 + 1.0, 真) == 假 且 窗口.取焦点组件() == 输入一)
	// kb3/device143 原生 reshown 自收旧败: 镜像残留
	// 真但键盘物理已关 (边距已证实+键盘高0+镜像真龄
	// 久) 快照须视为本关, 守卫不收焦点保留 (旧路
	// 快照直读镜像=真, 命中底栏 bounds 外照收误收)。
	打印逻辑([[边距未证实初始]], HUI平台.键盘边距已证实 == 假)
	窗口.设置焦点(输入一)
	打印逻辑([[镜像残留物理关不收]], 组件基类.按下键盘视为开着(真, 0.0, 真, 5000) == 假 且 组件基类.点非输入区收键盘(窗口, 底栏一, 输入一, 窗口.取焦点组件(), 200.0, 850.0, 组件基类.按下键盘视为开着(真, 0.0, 真, 5000)) == 假 且 窗口.取焦点组件() == 输入一)
	打印逻辑([[刚请求显示照镜像]], 组件基类.按下键盘视为开着(真, 0.0, 真, 100))
	打印逻辑([[边距未证实照镜像]], 组件基类.按下键盘视为开着(真, 0.0, 假, 5000))
	打印逻辑([[镜像假恒关]], 组件基类.按下键盘视为开着(假, 300.0, 真, 5000) == 假)
	窗口.设置焦点(输入一)
	打印逻辑([[键盘真开照收]], 组件基类.按下键盘视为开着(真, 300.0, 真, 5000) 且 组件基类.点非输入区收键盘(窗口, 底栏一, 输入一, 窗口.取焦点组件(), 200.0, 850.0, 组件基类.按下键盘视为开着(真, 300.0, 真, 5000)) 且 窗口.取焦点组件() == 空)
	HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 300.0)
	打印逻辑([[边距见非零已证实]], HUI平台.键盘边距已证实 且 HUI平台.键盘高 == 300.0)
	HUI平台.设置边距(HUI平台.边距_键盘, 0.0, 0.0, 0.0, 0.0)
	打印逻辑([[边距回零证实保留]], HUI平台.键盘边距已证实 且 HUI平台.键盘高 == 0.0)
	// kb5/device145 reshown 自收定因: 焦点来源标记
	// 消费后清零 (未标记=外部 0), 具名来源互不重号。
	组件基类.标记焦点来源(组件基类.焦点来源守卫收键盘)
	打印逻辑([[来源标记消费]], 组件基类.取焦点来源() == 2 且 组件基类.取焦点来源() == 0)
	打印逻辑([[来源具名不重号]], 组件基类.焦点来源触摸按下 == 1 且 组件基类.焦点来源无障碍清焦 == 7 且 组件基类.焦点来源输入触摸 == 9 且 组件基类.焦点来源语义动作 == 10)
		// 面板纵向药丸拖动 (展开 HUI): 跟手/液态/吸附。
		变量 面板 : 导航面板 = 创建 导航面板
		面板.选项 = [[首页|文件|设置|关于]]
		面板.选中索引 = 0
		面板.排布(0.0, 0.0, 280.0, 160.0)
		面板.绘制(画布)
		面板.处理触摸(HUI触摸.按下, 140.0, 20.0)
		HUI动画时钟.推进(16.0)
		面板.处理触摸(HUI触摸.移动, 140.0, 35.0)
		HUI动画时钟.推进(16.0)
		面板.处理触摸(HUI触摸.移动, 140.0, 50.0)
		控制台.输出行([[段=面板拖动中]])
		面板.绘制(画布)
		HUI动画时钟.推进(300.0)
		面板.处理触摸(HUI触摸.移动, 140.0, 50.0)
		HUI动画时钟.推进(300.0)
		面板.处理触摸(HUI触摸.移动, 140.0, 50.0)
		面板.处理触摸(HUI触摸.抬起, 140.0, 50.0)
		控制台.输出行([[面板拖后选中=]] + 面板.选中索引.到文本())
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=面板吸附落定]])
		面板.绘制(画布)
		面板.处理触摸(HUI触摸.按下, 140.0, 60.0)
		HUI动画时钟.推进(16.0)
		面板.处理触摸(HUI触摸.移动, 140.0, -40.0)
		控制台.输出行([[段=面板橡皮筋]])
		面板.绘制(画布)
		面板.处理触摸(HUI触摸.取消, 140.0, -40.0)
		HUI动画时钟.推进(2000.0)
		控制台.输出行([[段=面板取消回行]])
		面板.绘制(画布)
		控制台.输出行([[面板取消后选中=]] + 面板.选中索引.到文本())
		// 紧凑态不拖: 纵移跨行抬起不选、药丸不动。
		变量 紧凑 : 导航面板 = 创建 导航面板
		紧凑.选项 = [[首页|文件|设置|关于]]
		紧凑.展开 = 假
		紧凑.选中索引 = 0
		紧凑.排布(0.0, 200.0, 72.0, 160.0)
		紧凑.绘制(画布)
		紧凑.处理触摸(HUI触摸.按下, 36.0, 220.0)
		HUI动画时钟.推进(16.0)
		紧凑.处理触摸(HUI触摸.移动, 36.0, 260.0)
		控制台.输出行([[段=紧凑拖动中]])
		紧凑.绘制(画布)
		紧凑.处理触摸(HUI触摸.抬起, 36.0, 260.0)
		控制台.输出行([[紧凑拖后选中=]] + 紧凑.选中索引.到文本())
		// MD 展开不拖: 纵移跨行抬起不选、药丸不动。
		主题.设置家族(主题.MD亮)
		变量 面板MD : 导航面板 = 创建 导航面板
		面板MD.选项 = [[首页|文件|设置|关于]]
		面板MD.选中索引 = 0
		面板MD.排布(0.0, 400.0, 280.0, 224.0)
		面板MD.绘制(画布)
		面板MD.处理触摸(HUI触摸.按下, 140.0, 428.0)
		HUI动画时钟.推进(16.0)
		面板MD.处理触摸(HUI触摸.移动, 140.0, 484.0)
		控制台.输出行([[段=MD拖动中]])
		面板MD.绘制(画布)
		面板MD.处理触摸(HUI触摸.抬起, 140.0, 484.0)
		控制台.输出行([[MD拖后选中=]] + 面板MD.选中索引.到文本())
		主题.设置家族(主题.HUI亮)
		控制台.输出行([[探针=完成]])
		返回 0
	结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static "$TMP/hui-sem-stub.t" \
    stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
    stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/输入.t \
    stdlib-t-hui/选择.t stdlib-t-hui/展示.t stdlib-t-hui/滚动.t \
    stdlib-t-hui/导航.t stdlib-t-hui/呈现.t stdlib-t-hui/语义.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t \
    stdlib-t-hui/扩展.t \
    "$TMP/hui-kbpanel.t" -o "$TMP/hui-kbpanel" \
    >"$TMP/hui-kbpanel.build.log" 2>&1 || {
    echo "FAIL kbpanel probe build"; tail -5 "$TMP/hui-kbpanel.build.log"; exit 1; }
qemu-aarch64 "$TMP/hui-kbpanel" >"$TMP/hui-kbpanel.out" 2>&1 || {
    echo "FAIL kbpanel probe run"; cat "$TMP/hui-kbpanel.out"; exit 1; }
python3 - "$TMP/hui-kbpanel.out" <<'PYEOF' || {
import sys
lines = open(sys.argv[1], encoding='utf-8').read().splitlines()
kv = {}; secs = {}; cur = None
for ln in lines:
    if ln.startswith('段='):
        cur = ln[2:]; secs[cur] = []
    elif '=' in ln and ' ' not in ln:
        k, v = ln.split('=', 1); kv[k] = v
    elif cur:
        p = ln.split()
        if len(p) == 6:
            secs[cur].append((p[0],) + tuple(int(x) for x in p[1:]))
fails = []
for k in ['点空收键盘','点空后焦点空','点自身不收','点他输入不收',
          '点击已转移不收','非输入焦点不收','点非输入组件收','点祖先容器不收',
          '点祖先容器外收','点状态文本收','点底栏收','点空内不收',
          '键盘本关重点不收','点输入内命中他组件不收',
          '边距未证实初始','镜像残留物理关不收','刚请求显示照镜像',
          '边距未证实照镜像','镜像假恒关','键盘真开照收',
          '边距见非零已证实','边距回零证实保留',
          '来源标记消费','来源具名不重号']:
    if kv.get(k) != '1':
        fails.append(f'{k}={kv.get(k)} want 1')
for k, w in [('面板拖后选中','1'),('面板取消后选中','1'),
             ('紧凑拖后选中','0'),('MD拖后选中','0')]:
    if kv.get(k) != w:
        fails.append(f'{k}={kv.get(k)} want {w}')
drag = [s for s in secs.get('面板拖动中', []) if s[0]=='圆角']
if not drag or not (10 <= drag[0][2] <= 35 and drag[0][3] < 256 and drag[0][4] > 36):
    fails.append(f'面板拖动中药丸 {drag} want 跟手y10..35 挤压宽<256 拉伸高>36')
for sec, want in [('面板吸附落定',(12,42,256,36)),('面板取消回行',(12,42,256,36)),
                  ('紧凑拖动中',(12,202,48,36)),('MD拖动中',(12,404,256,48))]:
    ps = [s for s in secs.get(sec, []) if s[0]=='圆角']
    if not ps or ps[0][1:5] != want:
        fails.append(f'{sec} 药丸 {ps} want {want}')
rub = [s for s in secs.get('面板橡皮筋', []) if s[0]=='圆角']
if not rub or not rub[0][2] < 2:
    fails.append(f'面板橡皮筋药丸 {rub} want y<2')
if fails:
    print('FAIL kbpanel probe:'); [print(' -', f) for f in fails]; sys.exit(1)
print('PASS kbpanel probe (kb-dismiss guards/panel liquid/MD+compact no-drag)')
PYEOF
    echo "FAIL kbpanel probe assertions"; cat "$TMP/hui-kbpanel.out"; exit 1; }
echo "PASS kb-dismiss + panel liquid drag probe"
# 分发针: 按下记录焦点快照、点按抬起且点击处理完
# 后才收键盘 (不吞点击/拖动滚动不收); 旧树无此
# 调用与快照字段即 FAIL。
python3 - <<'PYEOF' || {
import pathlib, sys
s = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
body = s[s.index('方法 处理触摸坐标'):]
snap = body.index('按下焦点组件 = 焦点组件')
snapkb = body.index('按下键盘开着 = 组件基类.按下键盘视为开着(键盘想要显示, HUI平台.键盘高, HUI平台.键盘边距已证实, 镜像真龄)')
up = body.index('识别器.抬起')
dismiss = body.index('点非输入区收键盘(本对象, 按下捕获, 按下焦点组件, 焦点组件, 按下横, 按下纵, 按下键盘开着)')
gate = body.index('结果点按', up)
core = pathlib.Path('stdlib-t-hui/核心.t').read_text()
helper = core[core.index('方法 点非输入区收键盘'):]
premirror = body.index('变量 守卫前镜像 : 逻辑型 = 键盘想要显示')
sys.exit(0 if snap < snapkb < up < gate < premirror < dismiss
         and '(守卫前镜像 : 整数) * 2' in body
         and s.count('键盘想要显示 = ') >= 2
         and s.count('hui ime retry forced') >= 2
         and 'hui kb guard mask=' in body
         and '按下键盘开着 == 假' in helper[:1600]
         and '窗口.设置焦点(空)' in helper[:2400] else 1)
PYEOF
    echo "FAIL kb-dismiss dispatch order/gate needle"; exit 1; }
echo "PASS kb-dismiss dispatch needle (tap-only, after click)"
# kb5/device145 reshown 自收定因针: 全部设置焦点/
# 请求焦点内部调用点带具名来源标记, 双载体 wanted
# 日志带 caller/role, 键盘触摸日志限频; 旧树无标记
# 机制与 caller 串即 FAIL (探针旧树编译未定义符号)。
python3 - <<'PYEOF' || {
import pathlib, re, sys
bridge = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
core = pathlib.Path('stdlib-t-hui/核心.t').read_text()
fails = []
if bridge.count('caller=" + huiImeCaller') != 1: fails.append('activity wanted caller')
if bridge.count('caller=" + huiNativeImeCaller') != 1: fails.append('native wanted caller')
if bridge.count('方法 设置输入法来源') != 2: fails.append('source leaves')
if '变量 焦点来源 : 整数 = 组件基类.取焦点来源()' not in bridge: fails.append('consume')
for name in ['焦点来源触摸按下','焦点来源浮层显示','焦点来源浮层关闭初始',
             '焦点来源浮层关闭恢复','焦点来源浮层关闭清焦',
             '焦点来源循环焦点']:
    if f'标记焦点来源(组件基类.{name})' not in bridge: fails.append(name)
if '标记焦点来源(组件基类.焦点来源守卫收键盘)' not in core: fails.append('guard tag')
for fn in pathlib.Path('stdlib-t-hui').glob('*.t'):
    lines = fn.read_text().splitlines()
    for i, l in enumerate(lines):
        t = l.strip()
        if t == '请求焦点()' or re.fullmatch(r'设置焦点\((初始|保存焦点|空|顶|表\[下一\]|触摸捕获)\)', t) or t == '窗口.设置焦点(空)':
            if i == 0 or '标记焦点来源' not in lines[i-1]:
                fails.append(f'{fn}:{i+1} untagged {t}')
if 'hui kb touch act=' not in bridge: fails.append('touch log')
if '键盘触摸日志数 >= 200' not in bridge: fails.append('touch log cap')
if bridge.count('记录键盘触摸(动作,') != 2: fails.append('touch log sites')
print('kb5 caller needle fails:', fails) if fails else None
sys.exit(1 if fails else 0)
PYEOF
    echo "FAIL kb5 focus caller tagging needle"; exit 1; }
echo "PASS kb5 focus caller tagging needle (all sites tagged, wanted caller both carriers)"
# kb6/device146 无障碍焦点与输入焦点解耦针: 依据
# Android AccessibilityNodeInfo 动作语义——ACTION_
# CLEAR_ACCESSIBILITY_FOCUS 只清无障碍焦点, 不得
# 清输入焦点/收键盘; ACTION_ACCESSIBILITY_FOCUS
# (语义动作焦点, caller=10) 仍请求输入焦点弹键盘。
# 旧树 clear 分支调设置焦点(空) 且无独立无障碍焦点
# 字段、同步焦点索引直读输入焦点组件, 本针 FAIL;
# 新树 clear 只清无障碍焦点组件+打 kept_input 日志、
# 同步读无障碍焦点组件、设置焦点跟随写, PASS。
python3 - <<'KB6EOF' || {
import pathlib, sys
bridge = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
core = pathlib.Path('stdlib-t-hui/核心.t').read_text()
inp = pathlib.Path('stdlib-t-hui/输入.t').read_text()
fails = []
act = bridge[bridge.index('方法 无障碍动作(索引'):]
act = act[:act.index('方法 取可聚焦顺序标签')]
clear = act[act.index('[[clear]]'):act.index('变量 实际参数')]
if '设置焦点' in clear or '显示输入法' in clear: fails.append('clear touches input focus/ime')
if '无障碍焦点组件 = 空' not in clear: fails.append('clear does not clear a11y field')
if '记录清焦' not in clear: fails.append('clear log missing')
if '标记焦点来源(组件基类.焦点来源无障碍清焦)' in bridge: fails.append('caller7 tag still wired to set-focus')
if bridge.count('变量 无障碍焦点组件 : 组件基类?') != 1: fails.append('a11y focus field')
setf = bridge[bridge.index('方法 设置焦点(组件'):]
setf = setf[:setf.index('方法 排闪烁')]
if '无障碍焦点组件 = 组件' not in setf: fails.append('set-focus does not follow a11y')
sync = bridge[bridge.index('方法 同步无障碍('):]
sync = sync[:sync.index('方法 取无障碍节点数')]
if '表[j] == 无障碍焦点组件' not in sync: fails.append('sync focused index not from a11y field')
if '表[j] == 焦点组件' in sync: fails.append('sync still reads input focus')
if '无障碍键无障碍焦点 != 无障碍焦点组件' not in sync: fails.append('sync gate key missing a11y focus')
if 'TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED' not in bridge: fails.append('focus-cleared event missing')
if 'hui a11y clear' not in bridge or 'kept_input=' not in bridge: fails.append('clear log string')
if core.count('标记焦点来源(组件基类.焦点来源语义动作)') < 1: fails.append('core semantic focus tag')
if '动作 == HUI语义动作.激活 或 动作 == HUI语义动作.焦点' not in inp: fails.append('input semantic focus action')
print('kb6 a11y-decouple needle fails:', fails) if fails else None
sys.exit(1 if fails else 0)
KB6EOF
    echo "FAIL kb6 a11y/input focus decouple needle"; exit 1; }
echo "PASS kb6 a11y/input focus decouple needle (clear a11y only, semantic focus kept)"
# 帧时/重弹源码针: 原生玻璃内区内联 (旧树逐像素调用
# 玻璃合成像素 即 FAIL)、滚动捕获节流守卫、原生 IME
# 延迟强制无 restartInput (旧树有即 FAIL, device132-135
# 原生 reshown False 对齐安卓路)。
python3 - <<'PYEOF' || {
import pathlib, sys
raster = pathlib.Path('stdlib-t-hui/光栅.t').read_text()
glass = raster[raster.index('方法 画毛玻璃'):]
glass = glass[:glass.index('方法 画液态透镜')]
bridge = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
forced = bridge[bridge.index('native ime forced')-600:bridge.index('native ime forced')]
ok = ('玻璃合成像素(数据, 纵 * 内部宽 + 横, 横, 4)' not in glass
      and '槽像素行[槽行基 + 横] = 出色' in glass
      and '玻璃节流中 = 真' in bridge
      and '节流现在 - 上次捕获毫秒 < 100' in bridge
      and 'imm.restartInput' not in forced)
sys.exit(0 if ok else 1)
PYEOF
    echo "FAIL frame/kb source needles (glass inline/throttle/native forced)"; exit 1; }
echo "PASS frame/kb source needles (glass inline/throttle/native forced no-restart)"

echo "check-hui-p1 PASS"
