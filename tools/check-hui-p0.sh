#!/bin/sh
# HUI 纯 .t 绳包 P0: @声明式组件 门控展开 / @HUI主题 /
# 触发无参事件 / 静态属性读 / 计数器双载体构建+校验。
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
# 2c5. 共享画笔必须判空懒创建（旧败: 静态初始化 dlopen 时
# 跑、早于 JNI env 捕获，创建画笔 叶子 fail-closed 返回空
# 永不重试，组件全不渲染只剩不用画笔的背景填充
# 2026-12-21 真机双载体）。无头桩 创建画笔 首次返回空
# 模拟此景，配置画笔 不重试则探针绘制断言失败。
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

// 无头探针桩：记录绘制命令，替代安卓画板/画布/画笔/颜色操作。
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

类 画板
	方法 刷新显示()
	结束 方法
结束 类

类 画笔对象
	@静态
	常量 画笔类型_填充 : 整数 = 1
	@静态
	常量 画笔类型_描边 : 整数 = 2

	变量 内部颜色 : 整数 = 0
	变量 内部字号 : 单精度小数 = 0.0
	变量 内部粗体 : 逻辑型 = 假
	变量 内部类型 : 整数 = 0
	变量 内部宽度 : 单精度小数 = 0.0

	@静态
	变量 创建次数 : 整数 = 0
	@静态
	方法 创建画笔() : 画笔对象
		// 首次返回空模拟真机静态初始化早于 JNI env：
		// 共享画笔 静态初值为空，配置画笔 必须判空重试，
		// 否则后续属性写/绘制全落在空画笔上（旧败）。
		创建次数 = 创建次数 + 1
		如果 创建次数 == 1 则
			返回 空
		结束 如果
		返回 创建 画笔对象
	结束 方法

	属性读 颜色值() : 整数
		返回 内部颜色
	结束 属性
	属性写 颜色值(值 : 整数)
		内部颜色 = 值
	结束 属性
	属性读 文字大小() : 单精度小数
		返回 内部字号
	结束 属性
	属性写 文字大小(值 : 单精度小数)
		内部字号 = 值
	结束 属性
	属性写 粗体文本(值 : 逻辑型)
		内部粗体 = 值
	结束 属性
	属性写 类型(值 : 整数)
		内部类型 = 值
	结束 属性
	属性写 宽度(值 : 单精度小数)
		内部宽度 = 值
	结束 属性
	属性读 文字高度() : 单精度小数
		返回 内部字号 * 1.2
	结束 属性
	方法 测量文字宽度(文字 : 文本) : 单精度小数
		返回 文字.长度 * 内部字号 * 0.6
	结束 方法
结束 类

类 画布对象
	方法 记录矩形(左 : 单精度小数, 上 : 单精度小数, 宽 : 单精度小数, 高 : 单精度小数)
		绘制记录.矩形数 = 绘制记录.矩形数 + 1
		如果 左 + 宽 > 绘制记录.最大右 则
			绘制记录.最大右 = 左 + 宽
		结束 如果
		如果 上 + 高 > 绘制记录.最大下 则
			绘制记录.最大下 = 上 + 高
		结束 如果
	结束 方法
	方法 画矩形(左 : 单精度小数, 上 : 单精度小数, 宽 : 单精度小数, 高 : 单精度小数, 画笔 : 画笔对象)
		记录矩形(左, 上, 宽, 高)
	结束 方法
	方法 画圆角矩形(左 : 单精度小数, 上 : 单精度小数, 宽 : 单精度小数, 高 : 单精度小数, 横半径 : 单精度小数, 纵半径 : 单精度小数, 画笔 : 画笔对象)
		记录矩形(左, 上, 宽, 高)
	结束 方法
	方法 画圆(横 : 单精度小数, 纵 : 单精度小数, 半径 : 单精度小数, 画笔 : 画笔对象)
		记录矩形(横 - 半径, 纵 - 半径, 半径 * 2.0, 半径 * 2.0)
	结束 方法
	方法 画文字(左 : 单精度小数, 上 : 单精度小数, 文字 : 文本, 画笔 : 画笔对象)
		如果 绘制记录.文字数 == 0 则
			绘制记录.首文字左 = 左
			绘制记录.首文字上 = 上
		结束 如果
		绘制记录.文字数 = 绘制记录.文字数 + 1
	结束 方法
结束 类

@全局类
类 颜色操作
	@静态
	方法 修改颜色透明度(颜色 : 整数, 透明度 : 整数) : 整数
		返回 颜色
	结束 方法
	@静态
	方法 文本到颜色值(颜色 : 文本) : 整数
		返回 0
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
		变量 画布 : 画布对象 = 创建 画布对象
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
        stdlib-t-hui/核心.t stdlib-t-hui/布局.t stdlib-t-hui/主题.t \
        stdlib-t-hui/文本.t stdlib-t-hui/按钮.t "$TMP/hui-headless.t" \
        -o "$2" >"$2.build.log" 2>&1 || { cat "$2.build.log"; return 1; }
    qemu-aarch64 "$2" >"$2.out" 2>&1
}
hui_headless "$BIN" "$TMP/headless" || { cat "$TMP/headless.out"; exit 1; }
for want in "根=非空" "子组件数=3" "子0 左=96 上=366" \
            "子2 左=95 上=499 宽=220 高=48" "文字数=3" \
            "命中=非空" "单击数=1" "按钮内容高=48"; do
    grep -q "$want" "$TMP/headless.out" || {
        echo "FAIL headless HUI probe missing: $want"
        cat "$TMP/headless.out"; exit 1; }
done
echo "PASS headless HUI measure/layout/draw/hit (bare-call + float-compare)"
if [ -n "${ASTER_OLD:-}" ]; then
    if hui_headless "$ASTER_OLD" "$TMP/headless-old" && \
       grep -q "子2 左=95 上=499 宽=220 高=48" "$TMP/headless-old.out"; then
        echo "FAIL old binary headless probe already renders (old-fail shape gone)"
        cat "$TMP/headless-old.out"; exit 1
    fi
    echo "PASS old binary headless probe does not render (old-fail leg)"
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
"$BIN" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir src/runtime --package com.example.hui_counter \
    --label HUI计数器 --so-name huicounter --no-strip \
    $STDLIB79 $HUI examples/hui-counter/main.t \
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
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir src/runtime \
        --package com.example.hui_counter --label HUI计数器 \
        --so-name huicounter $STDLIB79 $HUI \
        examples/hui-counter/main.t \
        -o "$TMP/counter-old.apk" >"$TMP/counter-old.out" 2>&1 \
        || { cat "$TMP/counter-old.out"; exit 1; }
    if python3 "$TMP/dex-peer-closure.py" \
            "$TMP/counter-old.apk" >"$TMP/counter-old.closure"; then
        echo "FAIL old binary counter dex already closed (old-fail shape gone)"
        exit 1
    fi
    grep -q "单击" "$TMP/counter-old.closure" || {
        cat "$TMP/counter-old.closure"; exit 1; }
    echo "PASS old binary counter dex peer refs undefined (old-fail leg)"
fi
echo "ALL PASS: check-hui-p0"
