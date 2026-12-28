#!/bin/sh
# HUI 纯 .t 绳包 P0: @声明式组件 门控展开 / @HUI主题 /
# 触发无参事件 / 静态属性读 / 计数器双载体构建+校验 /
# 原生无 Java 通道（@原生表面 + 纯 .t 光栅/字形）。
# Usage: sh tools/check-hui-p0.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/check-hui-p0.XXXXXX")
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

# 2b2. HUI 绳包内不得有未解析调用占位（旧败: 适配器.设置目标
# TD-F-301 静默占位，目标画布恒空，device19 安卓窗口组件
# 全不渲染只剩背景；主机套件当时全绿未拦住）
if grep "note TD-F-301 unresolved call" "$TMP/dump.out" | \
    grep -q "stdlib-t-hui"; then
    echo "FAIL unresolved call placeholder inside HUI rope package"
    grep "note TD-F-301 unresolved call" "$TMP/dump.out" | \
        grep "stdlib-t-hui"
    exit 1
fi
echo "PASS no unresolved call placeholder in HUI rope package"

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
    grep -q "方法 安装宿主视图" || {
    echo "FAIL 安装宿主视图 is not a static leaf"; exit 1; }
echo "PASS platform bridge host install is static"
# 2c2b. ARGB 通道不得有符号直除提取（旧败: FF1763EB
# /16777216 向零截断 alpha=0, HUI 模板按钮渐变全透明
# 只剩 20% 阴影层呈淡蓝; 须 HUI颜色 先掩码再除法）
if grep -Eq '(顶色|底色|填充色|主题\.主色|滑块色) / (16777216|65536|256)' \
    stdlib-t-hui/核心.t stdlib-t-hui/平台桥.t \
    stdlib-t-hui/光栅.t stdlib-t-hui/按钮.t \
    stdlib-t-hui/样式.t stdlib-t-hui/滚动.t; then
    echo "FAIL signed ARGB channel extraction by direct division"
    grep -En '(顶色|底色|填充色|主题\.主色|滑块色) / (16777216|65536|256)' \
        stdlib-t-hui/核心.t stdlib-t-hui/平台桥.t \
        stdlib-t-hui/光栅.t stdlib-t-hui/按钮.t \
        stdlib-t-hui/样式.t stdlib-t-hui/滚动.t
    exit 1
fi
echo "PASS ARGB channels extracted mask-first"
# 2c3. 子组件表不能用 集合<组件基类>（旧败: 集合是
# ArrayList 指代代理，纯 .t 组件入表变 null，测量
# 虚分发 SIGSEGV 2026-12-21；须定长数组存 native 半）
grep -q "变量 子组件表 : 集合" stdlib-t-hui/核心.t && {
    echo "FAIL child table uses 集合 proxy"
    exit 1; }
echo "PASS child table is native array"
# 2c4. 同类同名事件处理器符号必须互异（旧败: 注册期
# functionNames 尚无首个处理器符号，撞名检查永不触发，
# 三按钮 被单击 共用加一函数体，减一/主题点按也执行加一
# 2026-12-21 真机）。计数器 dump 三条 被单击 处理器
# 符号去重后必须仍为 3。
CLICK_SYMS=$(grep "event-handler 启动窗口.被单击" "$TMP/dump.out" | \
    sed 's/.*-> //' | sort -u | wc -l)
[ "$CLICK_SYMS" -eq 3 ] || {
    echo "FAIL same-event handlers share symbol (distinct=$CLICK_SYMS)"
    grep "event-handler 启动窗口.被单击" "$TMP/dump.out"; exit 1; }
echo "PASS same-event handler symbols distinct"
# 2c5. 共享画笔必须判空懒创建（旧败: 共享 Paint 静态初值
# 在 dlopen 时创建、早于 JNI env 捕获，叶子 fail-closed
# 返回空永不重试，组件全不渲染只剩背景填充 2026-12-21
# 真机双载体；现共享画笔为纯 .t HUI画笔，判空懒创建
# 保留同一防线）。
grep -q "共享画笔 == 空" stdlib-t-hui/核心.t || {
    echo "FAIL shared paint has no lazy-create guard"; exit 1; }
echo "PASS shared paint lazy-create guard present"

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

# 2e. 组件不渲染双根因（旧败: 真机只有背景、点按无反应
# 2026-12-21 device8）。(a) 裸自调用静态绑定: 组件基类.测量
# 裸调 测量内容宽度/高度 直调基类返回 0, 全组件测高 0。
# 裸实例调用须合成 本对象 接收者虚分发。(b) 浮点比较左
# 操作数跨右调用被毁: `文本高 < 主题.按钮高度` 左浮点临时
# 跨 getter 调用只存整数银行, 实比 48<48, 按钮高 40 非 48。
# 无头探针: 桩画布/画笔记录绘制命令 + 真绳包核心/布局/
# 主题/文本/按钮, 与计数器同形声明式树手动测量/排布/绘制/
# 命中/触摸, qemu 断言子矩形高/绘制计数/单击数。
# ASTER_OLD 给定时旧二进制同探针必须断言失败（旧败腿）。
cat >"$TMP/hui-stub.t" <<'TEOF'
包名 探针.桩

// 无头探针桩：记录绘制命令的 HUI画布 子类 + 安卓测量桩
// （度量与旧 Paint 桩一致：宽=字节长*字号*0.6、高=字号*1.2，
// 布局期望值不变）+ 刷新钩子窗口桩。核心测量走安卓分支
// （Linux 构建原生表面未启用），光栅/字形文件一并编入。
@全局类
类 绘制记录
	@静态
	变量 矩形数 : 整数 = 0
	@静态
	变量 文字数 : 整数 = 0
	@静态
	变量 首文字左 : 小数 = -1.0
	@静态
	变量 首文字上 : 小数 = -1.0
	@静态
	变量 最大右 : 小数 = 0.0
	@静态
	变量 最大下 : 小数 = 0.0
结束 类

@全局类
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
	变量 计时五次数 : 整数 = 0
	变量 计时五毫秒 : 整数 = 0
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
	方法 完成关闭浮层(浮层 : 组件基类)
	结束 方法
	方法 取当前毫秒() : 整数
		返回 0
	结束 方法
	方法 排呈现计时(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
		如果 种类 == 5 则
			计时五次数 = 计时五次数 + 1
			计时五毫秒 = 毫秒
		结束 如果
	结束 方法
结束 类

类 记录画布 : HUI画布
	方法 记录矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数)
		绘制记录.矩形数 = 绘制记录.矩形数 + 1
		如果 左 + 宽 > 绘制记录.最大右 则
			绘制记录.最大右 = 左 + 宽
		结束 如果
		如果 上 + 高 > 绘制记录.最大下 则
			绘制记录.最大下 = 上 + 高
		结束 如果
	结束 方法
	方法 画矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		记录矩形(左, 上, 宽, 高)
	结束 方法
	方法 画圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		记录矩形(左, 上, 宽, 高)
	结束 方法
	方法 画圆(横 : 小数, 纵 : 小数, 半径 : 小数, 画笔 : HUI画笔)
		记录矩形(横 - 半径, 纵 - 半径, 半径 * 2.0, 半径 * 2.0)
	结束 方法
	方法 画文字(左 : 小数, 上 : 小数, 文字 : 文本, 画笔 : HUI画笔)
		如果 绘制记录.文字数 == 0 则
			绘制记录.首文字左 = 左
			绘制记录.首文字上 = 上
		结束 如果
		绘制记录.文字数 = 绘制记录.文字数 + 1
	结束 方法
结束 类
TEOF
cat >"$TMP/hui-headless.t" <<'TEOF'
包名 探针.无头

// 无头探针：与计数器同形的声明式组件树，手动测量/排布/绘制，
// 打印根/子组件数/子矩形/绘制命令计数，隔离布局层与绘制层。
类 探针窗口
	变量 根 : 组件基类?
	变量 单击数 : 整数 = 0

	@组件配置({间距=16, 内边距=24, 主轴对齐=1, 交叉轴对齐=1}, 根布局=真)
	变量 主布局 : 纵向布局

	@组件配置({文本=[[HUI 计数器]], 字号=28, 粗体=真}, 父布局=主布局)
	变量 标题文本 : 文本组件

	@组件配置({文本=[[0]], 字号=56, 粗体=真}, 父布局=主布局)
	变量 计数文本 : 文本组件

	@组件配置({文本=[[加一]], 宽度=220}, 父布局=主布局)
	变量 加一按钮 : 按钮组件

	方法 设置根布局(根组件 : 组件基类)
		根 = 根组件
	结束 方法

	事件 加一按钮:被单击()
		单击数 = 单击数 + 1
	结束 事件
结束 类

类 启动类
	@静态
	方法 打印整数(名 : 文本, 值 : 整数)
		控制台.输出行(名 + [[=]] + 值.到文本())
	结束 方法

	@静态
	方法 启动方法() : 整数
		变量 窗口 : 探针窗口 = 创建 探针窗口
		如果 窗口.根 == 空 则
			控制台.输出行([[根=空]])
			返回 11
		结束 如果
		控制台.输出行([[根=非空]])
		打印整数([[子组件数]], 窗口.主布局.取子组件数量())
		打印整数([[标题可见]], 1)
		变量 根 : 组件基类 = 窗口.根
		根.测量(411.0, 914.0)
		打印整数([[根测量宽]], (根.测量宽度 : 整数))
		打印整数([[根测量高]], (根.测量高度 : 整数))
		根.排布(0.0, 0.0, 411.0, 914.0)
		变量 i : 整数 = 0
		循环(i < 窗口.主布局.取子组件数量())
			变量 子 : 组件基类 = 窗口.主布局.取子组件(i)
			控制台.输出行([[子]] + i.到文本() + [[ 左=]] + (子.左 : 整数).到文本() + [[ 上=]] + (子.上 : 整数).到文本() + [[ 宽=]] + (子.实际宽度 : 整数).到文本() + [[ 高=]] + (子.实际高度 : 整数).到文本())
			i = i + 1
		结束 循环
		变量 画布 : 记录画布 = 创建 记录画布
		根.绘制(画布)
		打印整数([[矩形数]], 绘制记录.矩形数)
		打印整数([[文字数]], 绘制记录.文字数)
		打印整数([[首文字左]], (绘制记录.首文字左 : 整数))
		打印整数([[首文字上]], (绘制记录.首文字上 : 整数))
		打印整数([[最大右]], (绘制记录.最大右 : 整数))
		打印整数([[最大下]], (绘制记录.最大下 : 整数))
		// 命中+触摸：按钮中心按下/抬起应触发被单击
		变量 命中 : 组件基类 = 根.命中测试(窗口.加一按钮.左 + 10.0, 窗口.加一按钮.上 + 10.0)
		如果 命中 == 空 则
			控制台.输出行([[命中=空]])
		否则
			控制台.输出行([[命中=非空]])
			命中.处理触摸(HUI触摸.按下, 窗口.加一按钮.左 + 10.0, 窗口.加一按钮.上 + 10.0)
			命中.处理触摸(HUI触摸.抬起, 窗口.加一按钮.左 + 10.0, 窗口.加一按钮.上 + 10.0)
		结束 如果
		打印整数([[单击数]], 窗口.单击数)
		打印整数([[主题按钮高度]], (主题.按钮高度 : 整数))
		打印整数([[主题标签字号]], (主题.标签字号 : 整数))
		打印整数([[主题背景色]], 主题.背景色)
		打印整数([[主题主色]], 主题.主色)
		打印整数([[按钮内容高]], (窗口.加一按钮.测量内容高度(866.0) : 整数))
		打印整数([[按钮实际字号]], (窗口.加一按钮.实际字号() : 整数))
		打印整数([[文本高14]], (HUI绘制工具.测量文本高度(14.0, 真) : 整数))
		返回 0
	结束 方法
结束 类
TEOF
hui_headless() {
    # $1=binary $2=out-prefix; returns qemu exit code, output in $2.out
    "$1" build-t --linux-static "$TMP/hui-stub.t" \
        stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
        stdlib-t-hui/文本.t stdlib-t-hui/按钮.t \
        stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-headless.t" \
        -o "$2" >"$2.build.log" 2>&1 || { cat "$2.build.log"; return 1; }
    qemu-aarch64 "$2" >"$2.out" 2>&1
}
hui_headless "$BIN" "$TMP/headless" || { cat "$TMP/headless.out"; exit 1; }
for want in "根=非空" "子组件数=3" "子0 左=96 上=370" \
            "子2 左=95 上=503 宽=220 高=40" "文字数=3" \
            "命中=非空" "单击数=1" "按钮内容高=40"; do
    grep -q "$want" "$TMP/headless.out" || {
        echo "FAIL headless HUI probe missing: $want"
        cat "$TMP/headless.out"; exit 1; }
done
echo "PASS headless HUI measure/layout/draw/hit (bare-call + float-compare)"
if [ -n "${ASTER_OLD:-}" ]; then
    if hui_headless "$ASTER_OLD" "$TMP/headless-old" && \
       grep -q "子2 左=95 上=503 宽=220 高=40" "$TMP/headless-old.out"; then
        echo "FAIL old binary headless probe already renders (old-fail shape gone)"
        cat "$TMP/headless-old.out"; exit 1
    fi
    echo "PASS old binary headless probe does not render (old-fail leg)"
fi

# 2f. 虚派发不得依赖文件/类降低顺序（旧败: device118/119
# MD 对话框/下拉卡面透明——主题.t 排序在 核心.t 前，
# 主题.绘制玻璃面 直调 画布.画圆角矩形/画矩形 时
# HUI画布 vtable 尚未建立，callMethod 静默落到基类空
# 实现；同一调用在靠后文件里走 vtable 正常。主机光栅
# 探针文件序 核心 在 主题 前故一直绿。调用者文件在前、
# 基类/子类在后，子类覆写必须被派发到。
cat >"$TMP/vdisp-caller.t" <<'TEOF'
包名 示例.虚派发
类 调用者
	@静态
	变量 结果 : 整数 = 0
	@静态
	方法 绘制(画布 : 画布基类)
		画布.画矩形()
	结束 方法
结束 类
TEOF
cat >"$TMP/vdisp-canvas.t" <<'TEOF'
包名 示例.虚派发
类 画布基类
	@虚拟方法
	方法 画矩形()
	结束 方法
结束 类
类 记录画布 : 画布基类
	方法 画矩形()
		调用者.结果 = 42
	结束 方法
结束 类
类 启动类
	@静态
	方法 启动方法() : 整数
		变量 画布 : 记录画布 = 创建 记录画布
		调用者.绘制(画布)
		控制台.输出行([[虚派发结果=]] + 调用者.结果.到文本())
		如果 调用者.结果 == 42 则
			返回 0
		结束 如果
		返回 1
	结束 方法
结束 类
TEOF
vdisp_probe() {
    "$1" build-t --linux-static "$TMP/vdisp-caller.t" \
        "$TMP/vdisp-canvas.t" -o "$2" >"$2.build.log" 2>&1 || {
        cat "$2.build.log"; return 1; }
    qemu-aarch64 "$2" >"$2.out" 2>&1
}
vdisp_probe "$BIN" "$TMP/vdisp" || { cat "$TMP/vdisp.out"; exit 1; }
grep -q "虚派发结果=42" "$TMP/vdisp.out" || {
    echo "FAIL virtual dispatch depends on file order"
    cat "$TMP/vdisp.out"; exit 1; }
echo "PASS virtual dispatch independent of file order (caller first)"
if [ -n "${ASTER_OLD:-}" ]; then
    if vdisp_probe "$ASTER_OLD" "$TMP/vdisp-old" && \
       grep -q "虚派发结果=42" "$TMP/vdisp-old.out"; then
        echo "FAIL old binary virtual dispatch already order-independent (old-fail shape gone)"
        cat "$TMP/vdisp-old.out"; exit 1
    fi
    echo "PASS old binary virtual dispatch order-dependent (old-fail leg)"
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

# 3a. 链接器 store-pair 融合不得吞 FP store（旧败:
# isStrSp 掩码漏 V 位，str x0,[sp]; str d0,[sp,#8] 被融合为
# stp x0,x0,[sp]，首个小数参数槽被 self 指针覆盖，HUI 组件
# 矩形写坏 (0,0,0,48) 真机无像素 2026-12-21 device15；
# 旧包 .so 内 stnp x0,x0,[sp] 61 处）。独立查最终 APK 字节:
# stp/stnp x0,x0,[sp] 必须 0 处（合法代码不会把同一寄存器
# 存两遍相邻槽）。
python3 - "$TMP/counter-activity.apk" "$TMP/counter-native.apk" <<'PYEOF'
import struct, sys, zipfile
bad = 0
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    for entry in z.namelist():
        if not entry.endswith('.so'):
            continue
        so = z.read(entry)
        for pat in (0xa90003e0, 0xa80003e0):
            n = so.count(struct.pack('<I', pat))
            if n:
                print(f"FAIL {path} {entry}: stp/stnp x0,x0,[sp] x{n}")
                bad += n
if bad:
    sys.exit(1)
print("PASS no FP store swallowed by pair fusion (stp x0,x0 absent)")
PYEOF

# 3a2. 触摸动作常量初值（旧败: 常量无字面初值、靠 @code
# 静态块赋 Java peer 字段，.t 侧读 native 全局恒 0，
# 抬起=1 永不相等，HUI 按钮点按不触发 2026-12-21 device17
# 渲染双过点按双败）。独立查最终 APK .so 符号表+数据段:
# 触摸动作 按下/移动/抬起/取消 全局初值必须 0/2/1/3
# （.bss 零初值计 0；旧包四者全 .bss=0 必须失败）。
# P1 宿主改自有 View 后计数器不再引用基本库触摸动作
# （符号被裁），用探针显式引用四常量再查初值。
cat >"$TMP/touch-const.t" <<'TEOF'
包名 示例.探针
类 启动窗口 : 窗口
    事件 启动窗口:创建完毕()
        变量 a : 整数 = 触摸动作.按下 + 触摸动作.移动 + 触摸动作.抬起 + 触摸动作.取消
        显示问候(a.到文本())
    结束 事件
结束 类
TEOF
"$BIN" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir src/runtime --package com.example.hui_counter \
    --label HUI计数器 --so-name huicounter --no-strip \
    $STDLIB79 $HUI "$TMP/touch-const.t" \
    -o "$TMP/counter-nostrip.apk" >"$TMP/nostrip.out" 2>&1 \
    || { cat "$TMP/nostrip.out"; exit 1; }
python3 - "$TMP/counter-nostrip.apk" <<'PYEOF'
import struct, sys, zipfile
owner = 'e8a7a6e691b8e58aa8e4bd9c'  # 触摸动作 utf8 hex
expect = {'e68c89e4b88b': 0, 'e7a7bbe58aa8': 2,
          'e68aace8b5b7': 1, 'e58f96e6b688': 3}
z = zipfile.ZipFile(sys.argv[1])
so = [z.read(n) for n in z.namelist() if n.endswith('.so')][0]
shoff = struct.unpack_from('<Q', so, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', so, 0x3a)
secs = []
for i in range(shnum):
    name, typ, flags, addr, off, size, link, info, al, ent = \
        struct.unpack_from('<IIQQQQIIQQ', so, shoff + i * shentsize)
    secs.append((name, typ, addr, off, size, link, ent))
shstr = secs[shstrndx][3]
def secname(n):
    return so[shstr + n:so.index(b'\0', shstr + n)].decode()
syms = {}
for name, typ, addr, off, size, link, ent in secs:
    if secname(name) != '.symtab':
        continue
    stroff = secs[link][3]
    for j in range(size // ent):
        noff, inf, oth, shndx, value, sz = struct.unpack_from(
            '<IBBHQQ', so, off + j * ent)
        if noff:
            syms[so[stroff + noff:so.index(b'\0', stroff + noff)]
                 .decode()] = (value, shndx)
bad = 0
for field, want in expect.items():
    sym = '__aster_cn_static_field_%s_%s' % (owner, field)
    if sym not in syms:
        print('FAIL touch-action constant symbol missing', sym)
        bad += 1
        continue
    value, shndx = syms[sym]
    sec = secs[shndx]
    if sec[1] == 8:  # SHT_NOBITS: zero-initialized
        got = 0
    else:
        got = struct.unpack_from(
            '<i', so, sec[3] + (value - sec[2]))[0]
    if got != want:
        print('FAIL touch-action constant', field, 'got', got,
              'want', want)
        bad += 1
if bad:
    sys.exit(1)
print('PASS touch-action constants initialized 0/2/1/3 in .so')
PYEOF

# 3b. peer 强引用闭包（旧败: 点按即崩 NoClassDefFoundError
# P0ff6661，2026-12-21 真机双载体）。支持触摸 @code 叶子
# #mem<触摸手势.单击> sget 常量类 peer，但触摸手势无叶子/
# 无注入成员从未被选 peer，类定义根本不在 DEX（--no-dex-gc
# 亦无）；同族 #mem<主题.设置系统深色> invoke-static 纯 .t
# 类方法同样指向未定义 peer。独立解析 DEX 字节（不信编译器
# 自报）: 所有指向 /p/ peer 类的 field/method 引用 owner
# 必须有 class_def，且 单击 字段 / 设置系统深色 方法必须
# 真在 owner 的 class_data 里（防只补类不补成员的
# NoSuchField/MethodError）。ASTER_OLD 给定时旧包同检查
# 必须失败（旧败腿）。
cat >"$TMP/dex-peer-closure.py" <<'PYEOF'
import struct, sys, zipfile
def parse(data):
    u32 = lambda o: struct.unpack_from('<I', data, o)[0]
    u16 = lambda o: struct.unpack_from('<H', data, o)[0]
    assert data[:4] == b'dex\n', 'not a dex'
    s_cnt, s_off = u32(56), u32(60)
    t_cnt, t_off = u32(64), u32(68)
    f_cnt, f_off = u32(80), u32(84)
    m_cnt, m_off = u32(88), u32(92)
    c_cnt, c_off = u32(96), u32(100)
    def mutf8(o):
        while data[o] & 0x80:
            o += 1
        o += 1
        end = data.index(b'\0', o)
        return data[o:end].decode('utf-8', 'surrogatepass')
    strings = [mutf8(u32(s_off + 4 * i)) for i in range(s_cnt)]
    types = [strings[u32(t_off + 4 * i)] for i in range(t_cnt)]
    fields = []
    for i in range(f_cnt):
        o = f_off + 8 * i
        fields.append((types[u16(o)], types[u16(o + 2)],
                       strings[u32(o + 4)]))
    methods = []
    for i in range(m_cnt):
        o = m_off + 8 * i
        methods.append((types[u16(o)], strings[u32(o + 4)]))
    def uleb(o):
        v = 0; s = 0
        while True:
            b = data[o]; o += 1
            v |= (b & 0x7f) << s; s += 7
            if not b & 0x80:
                return v, o
    defined = {}
    for i in range(c_cnt):
        o = c_off + 32 * i
        name = types[u32(o)]
        data_off = u32(o + 24)
        flds = set(); mths = set()
        if data_off:
            p = data_off
            sf, p = uleb(p); inf, p = uleb(p)
            dm, p = uleb(p); vm, p = uleb(p)
            idx = 0
            for _ in range(sf + inf):
                if _ == sf:
                    idx = 0
                d, p = uleb(p); idx += d
                acc, p = uleb(p)
                flds.add(fields[idx][2])
            idx = 0
            for _ in range(dm + vm):
                if _ == dm:
                    idx = 0
                d, p = uleb(p); idx += d
                acc, p = uleb(p); co, p = uleb(p)
                mths.add(methods[idx][1])
        defined[name] = (flds, mths)
    return fields, methods, defined
bad = []
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    for entry in z.namelist():
        if not entry.endswith('.dex'):
            continue
        fields, methods, defined = parse(z.read(entry))
        for owner, typ, name in fields:
            if '/p/' in owner and owner not in defined:
                bad.append('%s field %s.%s:%s owner undefined'
                           % (path, owner, name, typ))
        for owner, name in methods:
            if '/p/' in owner and owner not in defined:
                bad.append('%s method %s.%s owner undefined'
                           % (path, owner, name))
        for owner, typ, name in fields:
            if name == '单击' and owner in defined and \
                    '单击' not in defined[owner][0]:
                bad.append('%s 单击 not in %s class_data'
                           % (path, owner))
        for owner, name in methods:
            if name == '设置系统深色' and owner in defined and \
                    '设置系统深色' not in defined[owner][1]:
                bad.append('%s 设置系统深色 not in %s class_data'
                           % (path, owner))
for line in bad:
    print('UNDEF', line)
sys.exit(1 if bad else 0)
PYEOF
for carrier in activity native; do
    python3 "$TMP/dex-peer-closure.py" "$TMP/counter-$carrier.apk" || {
        echo "FAIL counter $carrier dex has peer refs to undefined classes"
        exit 1; }
    echo "PASS counter $carrier dex peer-ref closure"
done
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.hui_counter --label HUI计数器 \
        --so-name huicounter $STDLIB79 $HUI \
        examples/hui-counter/main.t \
        -o "$TMP/counter-old.apk" >"$TMP/counter-old.out" 2>&1; then
        if python3 "$TMP/dex-peer-closure.py" \
                "$TMP/counter-old.apk" >"$TMP/counter-old.closure"; then
            echo "FAIL old binary counter dex already closed (old-fail shape gone)"
            exit 1
        fi
        grep -q "单击" "$TMP/counter-old.closure" || {
            cat "$TMP/counter-old.closure"; exit 1; }
        echo "PASS old binary counter dex peer refs undefined (old-fail leg)"
    elif grep -q "unknown annotation @原生表面" "$TMP/counter-old.out"; then
        # 原生通道轮次的旧二进制不识 @原生表面，当前绳包
        # 本就编不过；peer 闭包旧败形由上一轮旧包证据覆盖，
        # 本轮旧败腿在原生通道段（旧包 takeSurface/构建失败）。
        echo "PASS old binary predates @原生表面 (peer-closure old leg n/a)"
    else
        cat "$TMP/counter-old.out"; exit 1
    fi
fi
# 4. 原生光栅像素普查（纯 .t 光栅/字形，Linux 无头 qemu）：
# 矩形/圆角填充+描边/圆/alpha 混合/计数器字符串/集外占位/
# 缺字计数/颜色解析逐项断言，探针自检返回码 + 打印计数。
# 旧二进制无 文本取字节 原语，构建必须失败（旧败腿）。
cat >"$TMP/hui-raster.t" <<'TEOF'
包名 探针.光栅

类 启动类
	@静态
	变量 失败数 : 整数 = 0

	@静态
	方法 断言(条件 : 逻辑型, 名 : 文本)
		如果 条件 == 假 则
			失败数 = 失败数 + 1
			控制台.输出行([[FAIL ]] + 名)
		结束 如果
	结束 方法

	@静态
	方法 像素(数据 : 整数[], 宽 : 整数, 横 : 整数, 纵 : 整数) : 整数
		返回 数据[纵 * 宽 + 横]
	结束 方法

	@静态
	方法 启动方法() : 整数
		// 期望色先落 整数 变量：0XFF...... 字面量是长整数，
		// 直接与整数像素比较不相等（符号扩展口径不同）。
		变量 白色 : 整数 = 0XFFFFFFFF
		// 帧缓冲 RGBA 字节序 (ABGR): 红存 FF0000FF、蓝存 FFFF0000
		变量 红色 : 整数 = 0XFF0000FF
		变量 蓝色 : 整数 = 0XFFFF0000
		变量 绿色 : 整数 = 0XFF00AA00
		变量 紫色 : 整数 = 0XFFAA00AA
		变量 灰色 : 整数 = 0XFFE0E0E0
		变量 解析六位色 : 整数 = 0XFF6750A4
		变量 解析八位色 : 整数 = 0X80FF0000
		变量 裁剪色 : 整数 = 0XFF563412
		// 颜色辅助纯 .t 语义
		断言(HUI颜色.修改透明度(0XFF112233, 31) == 0X1F112233, [[修改透明度]])
		断言(HUI颜色.解析([[#6750A4]]) == 解析六位色, [[解析六位]])
		断言(HUI颜色.解析([[#80FF0000]]) == 解析八位色, [[解析八位]])
		断言(HUI颜色.解析([[#F00]]) == 蓝色, [[解析三位]]) // 解析答 ARGB FFFF0000, 与存储蓝同值
		断言(HUI颜色.解析([[不是颜色]]) == 0, [[解析非法]])
		// 字形度量：HUI(3*0.55*28=46.2)+空格(9.8)+计数器(84)=140
		变量 标题宽 : 小数 = HUI字形.测量宽度([[HUI 计数器]], 28.0, 假)
		断言(标题宽 > 139.0 且 标题宽 < 141.0, [[标题度量]])
		断言(HUI字形.测量高度(28.0) > 33.0 且 HUI字形.测量高度(28.0) < 34.0, [[行高度量]])
		变量 按钮宽 : 小数 = HUI字形.测量宽度([[切换主题：MD亮]], 14.0, 真)
		断言(按钮宽 > 100.0 且 按钮宽 < 130.0, [[按钮度量]])

		变量 画布 : HUI光栅画布 = 创建 HUI光栅画布
		画布.设置表面(240, 160, 1.0, 0, 0)
		画布.填充(0XFFFFFFFF)
		变量 数据 : 整数[] = 画布.取像素()
		断言(像素(数据, 240, 0, 0) == 白色, [[背景填充]])
		// 矩形
		画布.画矩形(10.0, 10.0, 40.0, 20.0, HUI绘制工具.配置画笔(0XFFFF0000, 14.0, 假))
		断言(像素(数据, 240, 30, 20) == 红色, [[矩形内部]])
		断言(像素(数据, 240, 9, 20) == 白色, [[矩形外]])
		// alpha 混合：alpha=31 黑叠白 = 224 灰
		画布.画矩形(60.0, 10.0, 20.0, 20.0, HUI绘制工具.配置画笔(0X1F000000, 14.0, 假))
		断言(像素(数据, 240, 70, 20) == 灰色, [[alpha混合]])
		// 圆角填充：角外背景、中心填充
		画布.画圆角矩形(10.0, 40.0, 80.0, 40.0, 20.0, 20.0, HUI绘制工具.配置画笔(0XFF0000FF, 14.0, 假))
		断言(像素(数据, 240, 50, 60) == 蓝色, [[圆角中心]])
		断言(像素(数据, 240, 11, 41) == 白色, [[圆角角外]])
		// 圆角描边：边上描边色、内部背景
		变量 描边笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF00AA00, 14.0, 假)
		描边笔.类型 = HUI画笔.类型_描边
		描边笔.宽度 = 1.0
		画布.画圆角矩形(110.0, 40.0, 80.0, 40.0, 20.0, 20.0, 描边笔)
		断言(像素(数据, 240, 150, 40) == 绿色, [[描边顶边]])
		断言(像素(数据, 240, 150, 60) == 白色, [[描边内部]])
		// 圆
		画布.画圆(220.0, 60.0, 15.0, HUI绘制工具.配置画笔(0XFFAA00AA, 14.0, 假))
		断言(像素(数据, 240, 220, 60) == 紫色, [[圆心]])
		断言(像素(数据, 240, 206, 46) == 白色, [[圆外]])
		// 计数器字符串：深色像素普查
		画布.画文字(10.0, 90.0, [[HUI 计数器]], HUI绘制工具.配置画笔(0XFF000000, 28.0, 真))
		画布.画文字(10.0, 125.0, [[切换主题：MD暗 12]], HUI绘制工具.配置画笔(0XFF000000, 14.0, 真))
		变量 深色数 : 整数 = 0
		变量 纵 : 整数 = 90
		循环(纵 < 160)
			变量 横 : 整数 = 0
			循环(横 < 240)
				如果 像素(数据, 240, 横, 纵) != 白色 则
					深色数 = 深色数 + 1
				结束 如果
				横 = 横 + 1
			结束 循环
			纵 = 纵 + 1
		结束 循环
		控制台.输出行([[文字像素=]] + 深色数.到文本())
		断言(深色数 > 800, [[文字像素普查]])
		断言(HUI字形.缺字数 == 0, [[计数器无缺字]])
		// 集外字方框占位 + 缺字计数
		画布.画文字(200.0, 90.0, [[龘]], HUI绘制工具.配置画笔(0XFF000000, 28.0, 假))
		断言(HUI字形.缺字数 == 1, [[缺字计数]])
		断言(像素(数据, 240, 205, 92) != 白色 或 像素(数据, 240, 201, 100) != 白色, [[缺字方框]])
		// 负坐标裁剪不崩、不写界外
		画布.画矩形(-20.0, -20.0, 40.0, 40.0, HUI绘制工具.配置画笔(0XFF123456, 14.0, 假))
		断言(像素(数据, 240, 0, 0) == 裁剪色, [[负坐标裁剪]])

		// 轮廓环走点回归（旧败: 首点曲线外时跨首尾曲线段
		// 被弦切，数字圆弧缺口 2026-12-21 真机截图）。
		// 首外末上：弧顶应在 y=120，旧走点最高只有弦 y=100。
		变量 字体 : HUI系统字体 = HUI系统字体.取单例()
		变量 轮横 : 小数[5]
		变量 轮纵 : 小数[5]
		变量 轮标 : 整数[5]
		轮横[0] = 50.0
		轮纵[0] = 140.0
		轮标[0] = 0
		轮横[1] = 100.0
		轮纵[1] = 100.0
		轮标[1] = 1
		轮横[2] = 100.0
		轮纵[2] = 0.0
		轮标[2] = 1
		轮横[3] = 0.0
		轮纵[3] = 0.0
		轮标[3] = 1
		轮横[4] = 0.0
		轮纵[4] = 100.0
		轮标[4] = 1
		字体.总点数 = 0
		字体.轮廓数 = 0
		字体.展开失败 = 假
		字体.展开轮廓(轮横, 轮纵, 轮标, 0, 5, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
		变量 纵引用 : 小数[] = 字体.点纵表
		变量 最高纵 : 小数 = 0.0
		变量 点序 : 整数 = 0
		循环(点序 < 字体.总点数)
			如果 纵引用[点序] > 最高纵 则
				最高纵 = 纵引用[点序]
			结束 如果
			点序 = 点序 + 1
		结束 循环
		断言(最高纵 > 119.0, [[首外末上弧顶]])
		// 首末皆外：右半弧中点约 (75,130)，旧走点弦上只有
		// (75,120)。
		变量 轮横二 : 小数[6]
		变量 轮纵二 : 小数[6]
		变量 轮标二 : 整数[6]
		轮横二[0] = 75.0
		轮纵二[0] = 140.0
		轮标二[0] = 0
		轮横二[1] = 100.0
		轮纵二[1] = 100.0
		轮标二[1] = 1
		轮横二[2] = 100.0
		轮纵二[2] = 0.0
		轮标二[2] = 1
		轮横二[3] = 0.0
		轮纵二[3] = 0.0
		轮标二[3] = 1
		轮横二[4] = 0.0
		轮纵二[4] = 100.0
		轮标二[4] = 1
		轮横二[5] = 25.0
		轮纵二[5] = 140.0
		轮标二[5] = 0
		字体.总点数 = 0
		字体.轮廓数 = 0
		字体.展开失败 = 假
		字体.展开轮廓(轮横二, 轮纵二, 轮标二, 0, 6, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
		变量 横引用 : 小数[] = 字体.点横表
		变量 右弧高 : 小数 = 0.0
		点序 = 0
		循环(点序 < 字体.总点数)
			如果 横引用[点序] > 70.0 且 横引用[点序] < 80.0 且 纵引用[点序] > 右弧高 则
				右弧高 = 纵引用[点序]
			结束 如果
			点序 = 点序 + 1
		结束 循环
		断言(右弧高 > 125.0, [[首末皆外弧顶]])
		// 毛玻璃 backdrop 真模糊: 左半黑右半白, 玻璃面
		// 跨界; 左中黑底+白面色 alpha209 约 209 灰, 右中
		// 近白, 界上模糊过渡中间值, 圆角外黑不变。旧树无
		// 画毛玻璃 原语编译必 FAIL (旧败腿)。
		画布.填充(0XFFFFFFFF)
		画布.画矩形(0.0, 0.0, 120.0, 160.0, HUI绘制工具.配置画笔(0XFF000000, 14.0, 假))
		画布.清玻璃矩形()
		画布.画毛玻璃(10.0, 10.0, 220.0, 40.0, 10.0, 10.0, 0XD1FFFFFF)
		断言(画布.玻璃绘制次数 >= 1, [[玻璃原语计数]])
		变量 玻璃左 : 整数 = 像素(数据, 240, 60, 30) & 255
		变量 玻璃右 : 整数 = 像素(数据, 240, 180, 30) & 255
		变量 玻璃界 : 整数 = 像素(数据, 240, 120, 30) & 255
		断言(玻璃左 > 195 且 玻璃左 < 225, [[玻璃左灰]])
		断言(玻璃右 > 245, [[玻璃右近白]])
		断言(玻璃界 > 玻璃左 + 5 且 玻璃界 < 玻璃右 - 2, [[玻璃界过渡]])
		断言((像素(数据, 240, 11, 11) & 255) == 0, [[玻璃圆角外]])
		断言(画布.玻璃与矩形重叠(0.0, 0.0, 240.0, 160.0), [[玻璃重叠真]])
		断言(画布.玻璃与矩形重叠(0.0, 100.0, 240.0, 60.0) == 假, [[玻璃重叠假]])
		// 全量帧填充失效保留帧 (用户视频 2026-12-25 设置页
		// 滚动空白: 玻璃顶底栏包围盒压视口致每滚动帧走
		// 全量帧, 填充清屏后滚动容器仍 blit 背景像素只绘
		// 露出带, 内容整片空白只剩顶底栏/进度线; 填充后
		// 禁平移, 呈现登记后才可平移保留像素)。
		画布.填充(0XFFFFFFFF)
		画布.画矩形(0.0, 60.0, 240.0, 20.0, HUI绘制工具.配置画笔(0XFFFF0000, 14.0, 假))
		断言(画布.滚动平移(0.0, 0.0, 240.0, 160.0, 10.0) == 假, [[填充后禁平移]])
		画布.记录呈现帧(假)
		断言(画布.滚动平移(0.0, 0.0, 240.0, 160.0, 10.0), [[呈现后可平移]])
		断言(像素(数据, 240, 120, 55) == 红色, [[平移像素上移]])
		// 玻璃面逐个登记 (旧包围盒并集顶底栏压满全屏,
		// 滚动帧永不走 blit 路): 栏面不压视口不阻滚动帧,
		// 面与视口真重叠才阻。
		画布.清玻璃矩形()
		画布.画毛玻璃(0.0, 0.0, 240.0, 20.0, 0.0, 10.0, 0XD1FFFFFF)
		画布.画毛玻璃(0.0, 140.0, 240.0, 20.0, 0.0, 10.0, 0XD1FFFFFF)
		断言(画布.玻璃与矩形重叠(0.0, 20.0, 240.0, 120.0) == 假, [[玻璃栏不压视口]])
		断言(画布.玻璃与矩形重叠(0.0, 10.0, 240.0, 20.0), [[玻璃面重叠真]])
		// 抽屉玻璃白边 (用户截图 2026-12-25: 半径 0 整圈
		// 描 glass_border 亮 alpha.92, 四边实白成框; 上游
		// Drawer 圆角 20 只圆自由边+shadow_float): 黑底
		// 左抽屉, 上/左贴边无白边 (玻璃面灰), 右自由边
		// 白边在, 右上圆角外黑, 角内玻璃; 白底阴影溢右。
		主题.设置家族(主题.HUI亮)
		画布.填充(0XFF000000)
		画布.清玻璃矩形()
		主题.绘制抽屉玻璃面(画布, 0.0, 20.0, 140.0, 120.0, 真, 0.0, 240.0)
		断言((像素(数据, 240, 70, 20) & 255) < 215, [[抽屉上边无白框]])
		断言((像素(数据, 240, 0, 80) & 255) < 215, [[抽屉左边无白框]])
		断言((像素(数据, 240, 70, 139) & 255) < 215, [[抽屉下边无白框]])
		断言((像素(数据, 240, 139, 80) & 255) > 225, [[抽屉自由边白边]])
		断言((像素(数据, 240, 138, 21) & 255) < 100, [[抽屉自由角圆切]])
		断言((像素(数据, 240, 125, 35) & 255) > 150, [[抽屉角内玻璃]])
		画布.填充(0XFFFFFFFF)
		主题.绘制抽屉玻璃面(画布, 0.0, 20.0, 140.0, 120.0, 真, 0.0, 240.0)
		断言((像素(数据, 240, 152, 80) & 255) < 248, [[抽屉阴影溢右]])
		断言((像素(数据, 240, 220, 80) & 255) == 255, [[抽屉阴影有界]])
		// 按钮涟漪 save/restore 平衡 (device114b: 毛玻璃
		// 轮误删涟漪保存/裁剪留孤恢复, 弹掉外层裁剪)。
		// MD 家族涟漪启用; 外层裁剪左 100 内绘涟漪钮,
		// 其后裁剪外矩形必须仍被裁 (旧代码孤恢复弹掉
		// 外层裁剪, 矩形落像素必 FAIL)。
		主题.设置家族(主题.MD亮)
		画布.填充(0XFFFFFFFF)
		变量 涟漪钮 : 按钮组件 = 创建 按钮组件
		涟漪钮.文本 = [[钮]]
		涟漪钮.排布(20.0, 20.0, 120.0, 40.0)
		涟漪钮.启动状态层动画(80.0, 40.0)
		涟漪钮.应用动画值(HUI动画属性.状态层, 1.0)
		画布.保存状态()
		画布.裁剪矩形(0.0, 0.0, 100.0, 160.0)
		涟漪钮.绘制(画布)
		画布.画矩形(150.0, 20.0, 40.0, 40.0, HUI绘制工具.配置画笔(0XFFFF0000, 14.0, 假))
		画布.恢复状态()
		断言(像素(数据, 240, 30, 40) != 白色, [[涟漪钮已绘]])
		断言(像素(数据, 240, 170, 40) == 白色, [[涟漪裁剪平衡]])
		// 双载体锯齿 AA (用户主屏截图 2026-12-25: 圆/圆角
		// 描边/斜线锯齿): 原生描边分支旧无 AA、圆顶行跨度
		// 端像素全量、多边形边缘无 AA、圆角边界整数化丢
		// 分数位置——黑形白底中间色像素计数旧代码必 0/全黑。
		变量 中间数 : 整数 = 0
		变量 扫纵 : 整数 = 0
		变量 扫横 : 整数 = 0
		变量 通道 : 整数 = 0
		变量 纯黑 : 整数 = 0XFF000000
		// 描边圆角 (开关/分段/卡片边框形): 分数位置+线宽 2
		画布.填充(0XFFFFFFFF)
		变量 描边AA笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF000000, 14.0, 假)
		描边AA笔.类型 = HUI画笔.类型_描边
		描边AA笔.宽度 = 2.0
		画布.画圆角矩形(20.3, 20.3, 80.0, 40.0, 16.0, 16.0, 描边AA笔)
		中间数 = 0
		扫纵 = 15
		循环(扫纵 < 70)
			扫横 = 15
			循环(扫横 < 110)
				通道 = 像素(数据, 240, 扫横, 扫纵) & 255
				如果 通道 > 16 且 通道 < 239 则
					中间数 = 中间数 + 1
				结束 如果
				扫横 = 扫横 + 1
			结束 循环
			扫纵 = 扫纵 + 1
		结束 循环
		控制台.输出行([[描边圆角中间色=]] + 中间数.到文本())
		断言(中间数 > 20, [[描边圆角AA中间色]])
		断言(像素(数据, 240, 60, 40) == 白色, [[描边AA内部白]])
		// 描边内缘分数线宽: 线宽 2.3 内缘落行内, 该行部分覆盖
		画布.填充(0XFFFFFFFF)
		描边AA笔.宽度 = 2.3
		画布.画圆角矩形(20.0, 20.0, 80.0, 40.0, 0.0, 0.0, 描边AA笔)
		通道 = 像素(数据, 240, 60, 22) & 255
		断言(通道 > 16 且 通道 < 239, [[描边内缘AA]])
		// 圆顶行/左列中心像素部分覆盖 (旧跨度端全量黑)
		画布.填充(0XFFFFFFFF)
		画布.画圆(60.3, 60.3, 20.0, HUI绘制工具.配置画笔(0XFF000000, 14.0, 假))
		通道 = 像素(数据, 240, 60, 40) & 255
		断言(通道 > 8 且 通道 < 220, [[圆顶行AA]])
		通道 = 像素(数据, 240, 40, 60) & 255
		断言(通道 > 8 且 通道 < 220, [[圆左列AA]])
		断言(像素(数据, 240, 60, 60) == 纯黑, [[圆心黑]])
		// 描边圆环 (单选环形): 中心白、环上黑 (旧原生忽略
		// 类型填实心盘必 FAIL)
		画布.填充(0XFFFFFFFF)
		变量 环AA笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF000000, 14.0, 假)
		环AA笔.类型 = HUI画笔.类型_描边
		环AA笔.宽度 = 2.0
		画布.画圆(60.3, 60.3, 9.0, 环AA笔)
		断言(像素(数据, 240, 60, 60) == 白色, [[描边圆环中心白]])
		通道 = 像素(数据, 240, 60, 51) & 255
		断言(通道 < 60, [[描边圆环上黑]])
		通道 = 像素(数据, 240, 60, 50) & 255
		断言(通道 > 16 且 通道 < 239, [[描边圆环外缘AA]])
		// 多边形斜边中间色 (旧边缘无 AA 必 0)
		画布.填充(0XFFFFFFFF)
		变量 多横 : 小数[3]
		变量 多纵 : 小数[3]
		多横[0] = 20.0
		多纵[0] = 20.0
		多横[1] = 110.0
		多纵[1] = 65.0
		多横[2] = 20.0
		多纵[2] = 110.0
		画布.画多边形(多横, 多纵, 3, HUI绘制工具.配置画笔(0XFF000000, 14.0, 假))
		中间数 = 0
		扫纵 = 15
		循环(扫纵 < 120)
			扫横 = 15
			循环(扫横 < 120)
				通道 = 像素(数据, 240, 扫横, 扫纵) & 255
				如果 通道 > 16 且 通道 < 239 则
					中间数 = 中间数 + 1
				结束 如果
				扫横 = 扫横 + 1
			结束 循环
			扫纵 = 扫纵 + 1
		结束 循环
		控制台.输出行([[多边形中间色=]] + 中间数.到文本())
		断言(中间数 > 10, [[多边形斜边AA]])
		// 圆角填充分数边界: 顶行/左列直边部分覆盖 (旧整数
		// 边界全量黑)
		画布.填充(0XFFFFFFFF)
		画布.画圆角矩形(20.4, 20.4, 60.0, 40.0, 12.0, 12.0, HUI绘制工具.配置画笔(0XFF000000, 14.0, 假))
		通道 = 像素(数据, 240, 50, 20) & 255
		断言(通道 > 16 且 通道 < 239, [[圆角填充顶边分数AA]])
		通道 = 像素(数据, 240, 20, 40) & 255
		断言(通道 > 16 且 通道 < 239, [[圆角填充左边分数AA]])
		// 普通矩形分数边 (与安卓窗口 AA 口径一致)
		画布.填充(0XFFFFFFFF)
		画布.画矩形(20.5, 20.5, 40.0, 20.0, HUI绘制工具.配置画笔(0XFF000000, 14.0, 假))
		通道 = 像素(数据, 240, 20, 30) & 255
		断言(通道 > 90 且 通道 < 165, [[矩形左边分数AA]])
		通道 = 像素(数据, 240, 40, 20) & 255
		断言(通道 > 90 且 通道 < 165, [[矩形顶边分数AA]])
		断言(像素(数据, 240, 40, 30) == 纯黑, [[矩形AA内部黑]])
		// 斜线盖圆继承圆 AA: 中间色在场 (回归守卫)
		画布.填充(0XFFFFFFFF)
		变量 线AA笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF000000, 14.0, 假)
		线AA笔.宽度 = 3.0
		画布.画线(20.0, 20.0, 110.0, 65.0, 线AA笔)
		中间数 = 0
		扫纵 = 15
		循环(扫纵 < 75)
			扫横 = 15
			循环(扫横 < 120)
				通道 = 像素(数据, 240, 扫横, 扫纵) & 255
				如果 通道 > 16 且 通道 < 239 则
					中间数 = 中间数 + 1
				结束 如果
				扫横 = 扫横 + 1
			结束 循环
			扫纵 = 扫纵 + 1
		结束 循环
		控制台.输出行([[斜线中间色=]] + 中间数.到文本())
		断言(中间数 > 10, [[斜线AA中间色]])
		// 描边弧不得变扇形 (用户视频 2026-12-25 进度圈
		// 70% 填成扇形): AA 轮画弧盖笔走 配置画笔 返回
		// 共享画笔, 把描边类型重置成填充, 弧误走扇形
		// 分支。中心/缺口扇区须白, 弧上须黑。
		画布.填充(0XFFFFFFFF)
		变量 弧笔 : HUI画笔 = HUI绘制工具.配置画笔(0XFF000000, 14.0, 假)
		弧笔.类型 = HUI画笔.类型_描边
		弧笔.宽度 = 4.0
		画布.画弧(20.0, 20.0, 80.0, 80.0, -90.0, 252.0, 弧笔)
		断言(像素(数据, 240, 60, 60) == 白色, [[描边弧中心白]])
		断言(像素(数据, 240, 35, 35) == 白色, [[描边弧缺口白]])
		通道 = 像素(数据, 240, 60, 20) & 255
		断言(通道 < 60, [[描边弧顶黑]])
		断言(弧笔.类型 == HUI画笔.类型_描边 且 弧笔.宽度 == 4.0, [[画弧不污染画笔]])
		// 渐变圆角矩形四角不得阶梯溢出 (用户截图主按钮
		// 四角缺口): 黑->白渐变, 角外须白, 顶中黑底中白,
		// 左上弧内侧中间色在场 (SDF AA)。
		画布.填充(0XFFFFFFFF)
		画布.画渐变圆角矩形(20.0, 20.0, 160.0, 60.0, 10.0, 0XFF000000, 0XFFFFFFFF)
		断言(像素(数据, 240, 21, 21) == 白色, [[渐变角外白]])
		断言(像素(数据, 240, 178, 78) == 白色, [[渐变右下角外白]])
		通道 = 像素(数据, 240, 100, 24) & 255
		断言(通道 < 60, [[渐变顶黑]])
		通道 = 像素(数据, 240, 100, 76) & 255
		断言(通道 > 200, [[渐变底白]])
		变量 渐变中间数 : 整数 = 0
		变量 gx : 整数 = 18
		循环(gx < 42)
			变量 gy : 整数 = 18
			循环(gy < 42)
				变量 gv : 整数 = 像素(数据, 240, gx, gy) & 255
				如果 gv > 30 且 gv < 225 则
					渐变中间数 = 渐变中间数 + 1
				结束 如果
				gy = gy + 1
			结束 循环
			gx = gx + 1
		结束 循环
		控制台.输出行([[渐变角中间色=]] + 渐变中间数.到文本())
		断言(渐变中间数 > 5, [[渐变角AA中间色]])
		// 主色渐变 alpha 不得误算为 0 (HUI 模板按钮淡蓝:
		// 有符号 ARGB 直接 /16777216 向零截断, FF1763EB
		// 得 0, 安卓只剩 20% 预混合阴影层; 原生靠不透明
		// 底色遮住, 中心只剩底色而非渐变中色)。
		画布.填充(0XFFFFFFFF)
		画布.画渐变圆角矩形(20.0, 20.0, 160.0, 60.0, 10.0, 0XFF3E7EEC, 0XFF1763EB)
		变量 渐变中色 : 整数 = 像素(数据, 240, 100, 50)
		变量 渐变中红 : 整数 = 渐变中色 & 255
		变量 渐变中绿 : 整数 = (渐变中色 / 256) & 255
		变量 渐变中蓝 : 整数 = (渐变中色 / 65536) & 255
		控制台.输出行([[主色渐变中色=]] + 渐变中红.到文本() + [[,]] + 渐变中绿.到文本() + [[,]] + 渐变中蓝.到文本())
		断言(渐变中红 > 35 且 渐变中红 < 50 且 渐变中绿 > 105 且 渐变中绿 < 120 且 渐变中蓝 > 225, [[主色渐变alpha不透明]])
		// MD 家族玻璃面须绘不透明表面 (用户视频 MD亮
		// 对话框/下拉卡面透明只剩文字): 灰底上绘 MD
		// 对话框同参玻璃面, 中心须表面色 FFFBFE
		// (帧缓冲 ABGR 存 FFFEF BFF)。
		主题.设置家族(主题.MD亮)
		画布.填充(0XFF808080)
		主题.绘制玻璃面(画布, 20.0, 20.0, 120.0, 80.0, 主题.圆角大, 主题.玻璃模糊浮层, 主题.浮层背景色, 主题.表面色, 主题.玻璃边框色)
		变量 MD表面存储色 : 整数 = 0XFFFEFBFF
		控制台.输出行([[MD玻璃面中心=]] + 像素(数据, 240, 80, 60).到文本())
		断言(像素(数据, 240, 80, 60) == MD表面存储色, [[MD玻璃面不透明]])
		// 图片分数边界: 左界 10.5 处边缘像素半覆盖
		// 粉色中间值 (旧整数界整像素红); 中心整红。
		主题.设置家族(主题.HUI亮)
		画布.填充(0XFFFFFFFF)
		变量 红单像素 : 整数[] = {-65536}
		画布.画图片(10.5, 10.5, 20.0, 20.0, 红单像素, 1, 1, 0.0, 0.0, 1.0, 1.0, 0.0)
		变量 图片边红 : 整数 = 像素(数据, 240, 10, 20) & 255
		变量 图片边绿 : 整数 = (像素(数据, 240, 10, 20) / 256) & 255
		控制台.输出行([[图片分数边=]] + 图片边红.到文本() + [[,]] + 图片边绿.到文本())
		断言(图片边红 == 255 且 图片边绿 > 90 且 图片边绿 < 170, [[图片分数边半覆盖]])
		断言(像素(数据, 240, 20, 20) == 红色, [[图片中心整红]])
		断言(像素(数据, 240, 9, 20) == 白色, [[图片界外白]])
		// 滚动条淡出时序 (虚拟时钟, 经滚动容器推进惯性):
		// 静态隐藏, 偏移变化活动淡入 120ms, 停滚延迟
		// 500ms 后淡出 240ms (Huxer 家族口径)。
		HUI动画时钟.设置虚拟模式(真)
		变量 条容器 : 滚动容器 = 创建 滚动容器
		条容器.排布(0.0, 0.0, 400.0, 400.0)
		条容器.推进惯性()
		断言(条容器.内部条状态.进度 == 0.0, [[滚动条静态隐藏]])
		条容器.滚动偏移 = 10.0
		HUI动画时钟.推进(40.0)
		条容器.推进惯性()
		断言(条容器.内部条状态.进度 > 0.2 且 条容器.内部条状态.进度 < 0.6, [[滚动条淡入中]])
		HUI动画时钟.推进(40.0)
		条容器.推进惯性()
		HUI动画时钟.推进(40.0)
		条容器.推进惯性()
		断言(条容器.内部条状态.进度 == 1.0, [[滚动条淡入完成]])
		HUI动画时钟.推进(400.0)
		条容器.推进惯性()
		断言(条容器.内部条状态.进度 == 1.0, [[滚动条延迟期保持]])
		HUI动画时钟.推进(100.0)
		条容器.推进惯性()
		断言(条容器.内部条状态.进度 > 0.5 且 条容器.内部条状态.进度 < 1.0, [[滚动条淡出中]])
		变量 条步 : 整数 = 0
		循环(条步 < 6)
			HUI动画时钟.推进(50.0)
			条容器.推进惯性()
			条步 = 条步 + 1
		结束 循环
		断言(条容器.内部条状态.进度 == 0.0, [[滚动条淡出完成]])
		HUI动画时钟.设置虚拟模式(假)
		// 惯性停帧唤醒 (device122 原生/MD 未淡出根因):
		// 惯性速度在步进内衰减到 0 的那一帧, 更新时速度
		// 仍非零不排种类5, 步进后速度为零又不请求下一帧,
		// 唤醒永不排、进度冻在 1。停帧须请求一帧, 下一帧
		// 更新排种类5 (Huxer 延迟500 / MD 延迟400)。
		变量 条窗口 : HUI窗口 = 创建 HUI窗口
		组件基类.当前窗口 = 条窗口
		变量 停容器 : 滚动容器 = 创建 滚动容器
		停容器.排布(0.0, 0.0, 400.0, 400.0)
		停容器.内部内容高度 = 2000.0
		停容器.内部惯性速度 = 0.6
		变量 停前刷新 : 整数 = 0
		变量 停步 : 整数 = 0
		循环(停步 < 10 且 停容器.内部惯性速度 != 0.0)
			停前刷新 = 条窗口.刷新请求数
			停容器.推进惯性()
			停步 = 停步 + 1
		结束 循环
		控制台.输出行([[惯性停帧刷新增量=]] + (条窗口.刷新请求数 - 停前刷新).到文本())
		断言(停容器.内部惯性速度 == 0.0, [[惯性已停]])
		断言(条窗口.刷新请求数 > 停前刷新, [[惯性停帧请求下一帧]])
		停容器.推进惯性()
		控制台.输出行([[种类5次数=]] + 条窗口.计时五次数.到文本() + [[ 毫秒=]] + 条窗口.计时五毫秒.到文本())
		断言(条窗口.计时五次数 == 1 且 条窗口.计时五毫秒 > 450 且 条窗口.计时五毫秒 < 550, [[Huxer淡出唤醒已排]])
		主题.设置家族(主题.MD亮)
		变量 MD条窗口 : HUI窗口 = 创建 HUI窗口
		组件基类.当前窗口 = MD条窗口
		变量 MD停容器 : 滚动容器 = 创建 滚动容器
		MD停容器.排布(0.0, 0.0, 400.0, 400.0)
		MD停容器.内部内容高度 = 2000.0
		MD停容器.内部惯性速度 = 0.6
		变量 MD停前刷新 : 整数 = 0
		变量 MD停步 : 整数 = 0
		循环(MD停步 < 10 且 MD停容器.内部惯性速度 != 0.0)
			MD停前刷新 = MD条窗口.刷新请求数
			MD停容器.推进惯性()
			MD停步 = MD停步 + 1
		结束 循环
		断言(MD条窗口.刷新请求数 > MD停前刷新, [[MD惯性停帧请求下一帧]])
		MD停容器.推进惯性()
		控制台.输出行([[MD种类5次数=]] + MD条窗口.计时五次数.到文本() + [[ 毫秒=]] + MD条窗口.计时五毫秒.到文本())
		断言(MD条窗口.计时五次数 == 1 且 MD条窗口.计时五毫秒 > 350 且 MD条窗口.计时五毫秒 < 450, [[MD淡出唤醒已排]])
		主题.设置家族(主题.HUI亮)
		组件基类.当前窗口 = 空
		// 标签页家族口径: Huxer 内在宽左排+栏高40,
		// MD 等分展开+栏高48。
		变量 页签 : 标签页 = 创建 标签页
		页签.标签文本 = [[概览|详情]]
		页签.排布(0.0, 0.0, 400.0, 200.0)
		控制台.输出行([[页签项宽=]] + (页签.取项宽(0) : 整数).到文本() + [[ 栏高=]] + (页签.取栏高() : 整数).到文本())
		断言(页签.取栏高() == 40.0, [[页签Huxer栏高40]])
		断言(页签.取项宽(0) >= 56.0 且 页签.取项宽(0) < 100.0, [[页签内在宽]])
		断言(页签.取项左(1) == 页签.取项宽(0), [[页签左排累计]])
		主题.设置家族(主题.MD亮)
		断言(页签.取栏高() == 48.0, [[页签MD栏高48]])
		断言(页签.取项宽(0) == 200.0, [[页签MD等分]])
		主题.设置家族(主题.HUI亮)
		控制台.输出行([[光栅失败数=]] + 失败数.到文本())
		返回 失败数
	结束 方法
结束 类
TEOF
hui_raster() {
    "$1" build-t --linux-static "$TMP/hui-stub.t" \
        stdlib-t-hui/动画.t stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t stdlib-t-hui/样式.t \
        stdlib-t-hui/文本.t stdlib-t-hui/按钮.t stdlib-t-hui/选择.t stdlib-t-hui/滚动.t \
        stdlib-t-hui/光栅.t stdlib-t-hui/字形.t stdlib-t-hui/图片.t stdlib-t-hui/图标.t "$TMP/hui-raster.t" \
        -o "$2" >"$2.build.log" 2>&1 || { cat "$2.build.log"; return 1; }
    qemu-aarch64 "$2" >"$2.out" 2>&1
}
hui_raster "$BIN" "$TMP/raster" || { cat "$TMP/raster.out"; exit 1; }
grep -q "光栅失败数=0" "$TMP/raster.out" || {
    echo "FAIL raster census"; cat "$TMP/raster.out"; exit 1; }
echo "PASS native raster pixel census $(grep 文字像素 "$TMP/raster.out")"
if [ -n "${ASTER_OLD:-}" ]; then
    if hui_raster "$ASTER_OLD" "$TMP/raster-old" && \
       grep -q "光栅失败数=0" "$TMP/raster-old.out"; then
        echo "FAIL old binary raster probe already passes (old-fail shape gone)"
        exit 1
    fi
    echo "PASS old binary raster probe does not pass (old-fail leg)"
fi

# 5. 原生无 Java 通道独立字节检查（解析最终 APK 的 DEX
# 方法引用 + .so 符号，不信编译器自报）：
# - HUI 原生计数器 DEX 无 takeSurface/takeInputQueue，
#   无 Canvas drawText/drawRoundRect/drawCircle（继承的
#   窗口 peer setLayout 叶子仍在 DEX、原生路径从不调用，
#   登记偏差）；
#   .so 有 td_hui_native_* 原语与三 impl。
# - 安卓窗口计数器正对照：DEX 有 drawText/setContentView，
#   .so 无 td_hui_native_register（原生分支已裁剪）。
# - 普通原生包（无 HUI 入口）DEX 仍有 takeSurface/
#   takeInputQueue，.so 无 td_hui_native_register。
# - 同缓存目录交替构建原生 HUI / 普通原生 / 原生 HUI，
#   两次 HUI 包逐字节一致（dex 指纹含 nativeSurface，
#   不串包）。
cat >"$TMP/dex-methods.py" <<'PYEOF'
import struct, sys, zipfile
def methods(data):
    u32 = lambda o: struct.unpack_from('<I', data, o)[0]
    u16 = lambda o: struct.unpack_from('<H', data, o)[0]
    s_cnt, s_off = u32(56), u32(60)
    m_cnt, m_off = u32(88), u32(92)
    def mutf8(o):
        while data[o] & 0x80:
            o += 1
        o += 1
        end = data.index(b'\0', o)
        return data[o:end].decode('utf-8', 'surrogatepass')
    strings = [mutf8(u32(s_off + 4 * i)) for i in range(s_cnt)]
    return set(strings[u32(m_off + 8 * i + 4)] for i in range(m_cnt))
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    names = set()
    for entry in z.namelist():
        if entry.endswith('.dex'):
            names |= methods(z.read(entry))
    print(path, ' '.join(sorted(names)))
PYEOF
"$BIN" build-t-apk --carrier native --placeholder-externals \
    --runtime-dir src/runtime --package com.example.hui_counter \
    --label HUI计数器 --so-name huicounter --no-strip \
    $STDLIB79 $HUI examples/hui-counter/main.t \
    -o "$TMP/counter-native-nostrip.apk" >"$TMP/native-nostrip.out" 2>&1 \
    || { cat "$TMP/native-nostrip.out"; exit 1; }
grep -q "native surface channel" "$TMP/native-nostrip.out" || {
    echo "FAIL native counter did not enable native surface channel"
    cat "$TMP/native-nostrip.out"; exit 1; }
"$BIN" build-t-apk --carrier native --placeholder-externals \
    --runtime-dir src/runtime --package com.example.hui_probe \
    --label probe --so-name probe --no-strip \
    $STDLIB79 "$TMP/static-prop.t" \
    -o "$TMP/ordinary-native.apk" >"$TMP/ordinary-native.out" 2>&1 \
    || { cat "$TMP/ordinary-native.out"; exit 1; }
python3 "$TMP/dex-methods.py" "$TMP/counter-native.apk" \
    >"$TMP/native-methods.txt"
python3 "$TMP/dex-methods.py" "$TMP/counter-activity.apk" \
    >"$TMP/activity-methods.txt"
python3 "$TMP/dex-methods.py" "$TMP/ordinary-native.apk" \
    >"$TMP/ordinary-methods.txt"
for banned in takeSurface takeInputQueue drawText drawRoundRect \
              drawCircle; do
    if grep -qw "$banned" "$TMP/native-methods.txt"; then
        echo "FAIL native counter dex still references $banned"
        exit 1
    fi
done
echo "PASS native counter dex has no Java surface/canvas/touch channel"
for want in drawText drawRoundRect; do
    grep -qw "$want" "$TMP/activity-methods.txt" || {
        echo "FAIL activity counter dex lacks $want (positive control)"
        exit 1; }
done
echo "PASS activity counter dex keeps Canvas channel (positive control)"
for want in takeSurface takeInputQueue; do
    grep -qw "$want" "$TMP/ordinary-methods.txt" || {
        echo "FAIL ordinary native dex lost $want"
        exit 1; }
done
echo "PASS ordinary native dex keeps takeSurface/takeInputQueue"
mkdir -p "$TMP/native-nostrip-unzip" "$TMP/activity-nostrip-unzip" \
    "$TMP/ordinary-unzip"
unzip -o -q "$TMP/counter-native-nostrip.apk" -d "$TMP/native-nostrip-unzip"
unzip -o -q "$TMP/counter-nostrip.apk" -d "$TMP/activity-nostrip-unzip"
unzip -o -q "$TMP/ordinary-native.apk" -d "$TMP/ordinary-unzip"
native_so=$(find "$TMP/native-nostrip-unzip" -name '*.so' | head -1)
activity_so=$(find "$TMP/activity-nostrip-unzip" -name '*.so' | head -1)
ordinary_so=$(find "$TMP/ordinary-unzip" -name '*.so' | head -1)
for want in td_hui_native_register td_hui_native_present \
            td_hui_native_density td_hui_native_dark \
            td_hui_native_surface_impl td_hui_native_touch_impl \
            td_hui_native_config_impl; do
    strings "$native_so" | grep -qx "$want" || {
        echo "FAIL native counter .so lacks $want"; exit 1; }
done
echo "PASS native counter .so carries native-surface primitives+impls"
if strings "$activity_so" | grep -qx "td_hui_native_register"; then
    echo "FAIL activity counter .so carries td_hui_native_register"
    exit 1
fi
if strings "$ordinary_so" | grep -qx "td_hui_native_register"; then
    echo "FAIL ordinary native .so carries td_hui_native_register"
    exit 1
fi
echo "PASS activity/ordinary .so prunes native-surface register"
# 系统字体（原生文字拉伸锯齿修复）：原生 .so 必须带字体
# 文件原语 + 系统字体路径（.t 解析 glyf 轮廓光栅化），
# 安卓窗口 .so 不得带（Paint 通道，逐字节不回归）。
for want in td_hui_font_open td_hui_font_byte; do
    strings "$native_so" | grep -qx "$want" || {
        echo "FAIL native counter .so lacks $want"; exit 1; }
done
strings "$native_so" | grep -q "/system/fonts/HYZhengYuan-Regular.ttf" || {
    echo "FAIL native counter .so lacks system font path"; exit 1; }
if strings "$activity_so" | grep -qx "td_hui_font_open"; then
    echo "FAIL activity counter .so carries td_hui_font_open"
    exit 1
fi
echo "PASS native system-font channel present, activity pruned"
# 同缓存交替构建不串包
for round in 1 2; do
    "$BIN" build-t-apk --carrier native --placeholder-externals \
        --runtime-dir src/runtime --package com.example.hui_counter \
        --label HUI计数器 --so-name huicounter \
        --cache-dir "$TMP/shared-cache" \
        $STDLIB79 $HUI examples/hui-counter/main.t \
        -o "$TMP/cache-hui-$round.apk" >"$TMP/cache-hui-$round.out" 2>&1 \
        || { cat "$TMP/cache-hui-$round.out"; exit 1; }
    if [ "$round" -eq 1 ]; then
        "$BIN" build-t-apk --carrier native --placeholder-externals \
            --runtime-dir src/runtime --package com.example.hui_probe \
            --label probe --so-name probe \
            --cache-dir "$TMP/shared-cache" \
            $STDLIB79 "$TMP/static-prop.t" \
            -o "$TMP/cache-ordinary.apk" >"$TMP/cache-ordinary.out" 2>&1 \
            || { cat "$TMP/cache-ordinary.out"; exit 1; }
    fi
done
cmp "$TMP/cache-hui-1.apk" "$TMP/cache-hui-2.apk" || {
    echo "FAIL shared-cache native HUI builds differ"; exit 1; }
python3 "$TMP/dex-methods.py" "$TMP/cache-ordinary.apk" \
    >"$TMP/cache-ordinary-methods.txt"
grep -qw takeSurface "$TMP/cache-ordinary-methods.txt" || {
    echo "FAIL shared-cache ordinary native dex lost takeSurface"
    exit 1; }
echo "PASS shared-cache dual native builds do not cross-serve"
if [ -n "${ASTER_OLD:-}" ]; then
    # 旧二进制同源码原生计数器：DEX 必含 takeSurface
    # （旧包走 Java 桥），或构建直接失败（无 @原生表面）。
    if "$ASTER_OLD" build-t-apk --carrier native \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.hui_counter --label HUI计数器 \
        --so-name huicounter $STDLIB79 $HUI \
        examples/hui-counter/main.t \
        -o "$TMP/counter-native-old.apk" \
        >"$TMP/counter-native-old.out" 2>&1; then
        python3 "$TMP/dex-methods.py" "$TMP/counter-native-old.apk" \
            >"$TMP/native-old-methods.txt"
        grep -qw takeSurface "$TMP/native-old-methods.txt" || {
            echo "FAIL old native counter dex already lacks takeSurface"
            exit 1; }
    fi
    echo "PASS old native counter still on Java bridge (old-fail leg)"
fi

# 语义桥 S0/S1 (2026-12-22): 语义帧文件与无障碍吃帧针,
# 旧树无 语义.t 必 FAIL。
grep -q "类 HUI语义桥" stdlib-t-hui/语义.t || {
    echo "FAIL semantic frame file missing (S0/S1)"; exit 1; }
grep -q "HUI语义桥.生成帧" stdlib-t-hui/平台桥.t || {
    echo "FAIL a11y not eating semantic frame (S1)"; exit 1; }
echo "PASS semantic frame present (S0/S1)"

echo "ALL PASS: check-hui-p0"
