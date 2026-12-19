#!/bin/sh
# Implicit-action unification check: one planner records every
# implicit action (default/hole argument filling, first/last
# context fill, `=` construction, @隐式操作 cast, numeric cast,
# @值输出规则) and one expander emits it (t_implicit_action.h).
#
# New semantics under test: a hole/omitted first or last parameter
# with no declared default is filled from context -- 本对象, a
# uniquely typed member field, or a uniquely typed zero-argument
# method -- instead of the old zero/null fill (which segfaulted on
# the fixture below). A @值输出规则("@android/theme") class other
# than 主题资源 also gets the theme action (annotation-driven,
# not name-driven).
#
# Old binary (ASTER_OLD) must fail the context fixture and the
# value-rule dump; a no-context fixture must stay byte-identical
# between old and new. The holder fixture (2026-12-19 device
# SIGSEGV) pins `=` conversion matching by assignability:
# subclass source and 文本 literal into a 字符串 parameter
# construct, subclass-of-target still aliases by upcast.
# Usage: sh tools/check-t-implicit-action.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-implicit-action.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

cat >"$TMP/main.t" <<'EOF'
包名 示例.隐式动作

类 环境盒
    变量 标记 : 整数 = 40
结束 类

类 工具
    @静态
    方法 读首(源 : 计数器, 加 : 整数) : 整数
        返回 源.值 + 加
    结束 方法

    @静态
    方法 读尾(加 : 整数, 源 : 环境盒) : 整数
        返回 加 + 源.标记
    结束 方法

    @静态
    方法 设置大小(宽度 : 整数 = 100, 高度 : 整数 = 100) : 整数
        返回 宽度 + 高度
    结束 方法
结束 类

类 计数器
    变量 值 : 整数 = 2
    变量 环境 : 环境盒

    方法 首参本对象() : 整数
        返回 工具.读首(, 0)
    结束 方法

    方法 尾参成员() : 整数
        返回 工具.读尾(2,)
    结束 方法
结束 类

类 宿主
    方法 取环境() : 环境盒
        变量 盒 : 环境盒
        返回 盒
    结束 方法

    方法 尾参零参方法() : 整数
        返回 工具.读尾(2,)
    结束 方法
结束 类

类 包装
    变量 值 : 整数

    @静态
    @运算符重载
    方法 =(源 : 整数) : 包装
        变量 结果 : 包装
        结果.值 = 源 + 1
        返回 结果
    结束 方法
结束 类

类 转换目标
    变量 值 : 整数

    @静态
    @隐式操作([[cast]])
    方法 转换(源 : 整数) : 转换目标
        变量 结果 : 转换目标
        结果.值 = 源 + 2
        返回 结果
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法() : 整数
        变量 计数 : 计数器
        如果 计数.首参本对象() != 2 则
            返回 11
        结束 如果
        如果 计数.尾参成员() != 42 则
            返回 12
        结束 如果
        变量 主 : 宿主
        如果 主.尾参零参方法() != 42 则
            返回 13
        结束 如果
        如果 工具.设置大小() != 200 则
            返回 14
        结束 如果
        如果 工具.设置大小(, 300) != 400 则
            返回 15
        结束 如果
        如果 工具.设置大小(200) != 300 则
            返回 16
        结束 如果
        变量 包 : 包装 = 41
        如果 包.值 != 42 则
            返回 17
        结束 如果
        变量 目标 : 转换目标 = 40
        如果 目标.值 != 42 则
            返回 18
        结束 如果
        变量 宽 : 长整数 = 42
        如果 宽 != 42 则
            返回 19
        结束 如果
        控制台.输出([[IMPLICIT-OK]])
        返回 0
    结束 方法
结束 类
EOF

"$BIN" build-t stdlib-t-linux/控制台.t "$TMP/main.t" -o "$TMP/main" \
    >"$TMP/build.log" 2>&1
out=$(qemu-aarch64 "$TMP/main")
[ "$out" = "IMPLICIT-OK" ] || { echo "FAIL context/default/convert run: $out"; exit 1; }
echo "PASS context this/member/zero-arg + defaults + =/cast/numeric run"

"$BIN" lower-t --program --dump stdlib-t-linux/控制台.t "$TMP/main.t" \
    >"$TMP/dump.txt" 2>&1
for want in \
    "implicit-action arg:context-this 1" \
    "implicit-action arg:context-member 1" \
    "implicit-action arg:context-zero-arg-method 1" \
    "implicit-action arg:default-expr 4" \
    "implicit-action assign-construct 1" \
    "implicit-action user-cast 1"
do
    grep -qx "$want" "$TMP/dump.txt" || {
        echo "FAIL dump missing: $want"; grep implicit-action "$TMP/dump.txt"; exit 1; }
done
echo "PASS implicit-action ledger counts in lower-t dump"

# Holder assignment (device SIGSEGV 2026-12-19, insert probe):
# the `=` conversion parameter only has to accept the source,
# not spell its type. 可扩展文本构建器.=(初始字符串 : 字符串)
# assigned a 文本 literal missed the operator on exact
# base-name match, ptr-cast the native char* into the proxy
# slot, and the holder leaf packed it as the
# SpannableStringBuilder jobject (ART DecodeGlobal fault).
# Subclass source and 文本-literal -> 字符串 parameter must
# construct; a source already assignable to the target keeps
# the upcast alias, never a construction copy.
cat >"$TMP/holder.t" <<'EOF'
包名 示例.持有者赋值

类 字符序列
    变量 值 : 整数
结束 类

类 我的文本 : 字符序列
结束 类

类 构建器 : 字符序列
    @静态
    @运算符重载
    方法 =(源 : 字符序列) : 构建器
        变量 结果 : 构建器
        结果.值 = 源.值 + 100
        返回 结果
    结束 方法
结束 类

类 子构建器 : 构建器
结束 类

类 文本盒
    变量 内容 : 文本

    @静态
    @运算符重载
    方法 =(源 : 字符串) : 文本盒
        变量 结果 : 文本盒
        结果.内容 = 源
        返回 结果
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法() : 整数
        变量 源 : 我的文本
        源.值 = 1
        变量 甲 : 构建器
        甲 = 源
        如果 甲.值 != 101 则
            返回 31
        结束 如果
        甲.值 = 7
        如果 源.值 != 1 则
            返回 32
        结束 如果
        变量 乙 : 文本盒
        乙 = [[hi]]
        变量 子 : 子构建器
        子.值 = 5
        变量 丙 : 构建器 = 子
        如果 丙.值 != 5 则
            返回 34
        结束 如果
        丙.值 = 6
        如果 子.值 != 6 则
            返回 35
        结束 如果
        控制台.输出([[HOLDER-OK]] + 乙.内容)
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t stdlib-t-linux/控制台.t "$TMP/holder.t" \
    -o "$TMP/holder" >"$TMP/holder-build.log" 2>&1
out=$(qemu-aarch64 "$TMP/holder")
[ "$out" = "HOLDER-OKhi" ] || {
    echo "FAIL holder assignment run: $out"; exit 1; }
"$BIN" lower-t --program --dump stdlib-t-linux/控制台.t \
    "$TMP/holder.t" >"$TMP/holder-dump.txt" 2>&1
grep -qx "implicit-action assign-construct 2" \
    "$TMP/holder-dump.txt" || {
    echo "FAIL holder assign-construct count"
    grep implicit-action "$TMP/holder-dump.txt"; exit 1; }
grep -qx "implicit-action upcast 1" "$TMP/holder-dump.txt" || {
    echo "FAIL holder upcast-alias count"
    grep implicit-action "$TMP/holder-dump.txt"; exit 1; }
# [[v=]] + 构建器 converts through object-to-text, never a
# char* cast of the jobject/native pointer (insert probe
# garbage-text shape, same device round). Dump-only: the
# object-to-text primitive is APK-bootstrap supplied, an ELF
# link of it is the pre-existing undefined-symbol shape.
cat >"$TMP/holder-concat.t" <<'EOF'
包名 示例.持有者拼接

类 构建器
    变量 值 : 整数
结束 类

类 启动类
    @静态
    方法 拼接(源 : 构建器) : 文本
        返回 [[v=]] + 源
    结束 方法
结束 类
EOF
"$BIN" lower-t --program --dump "$TMP/holder-concat.t" \
    >"$TMP/holder-concat-dump.txt" 2>&1
grep -qx "implicit-action object-to-text 1" \
    "$TMP/holder-concat-dump.txt" || {
    echo "FAIL holder concat object-to-text count"
    grep implicit-action "$TMP/holder-concat-dump.txt"; exit 1; }
echo "PASS holder = conversion: subclass + literal construct, subclass-of-target aliases"

# Ambiguous members and 对象 holes must NOT context-fill.
cat >"$TMP/guard.t" <<'EOF'
包名 示例.隐式守卫

类 环境盒
    变量 标记 : 整数 = 40
结束 类

类 工具
    @静态
    方法 读尾(加 : 整数, 源 : 环境盒) : 整数
        返回 加 + 源.标记
    结束 方法

    @静态
    方法 收对象(加 : 整数, 源 : 对象) : 整数
        返回 加
    结束 方法
结束 类

类 双成员
    变量 甲 : 环境盒
    变量 乙 : 环境盒

    方法 歧义() : 整数
        返回 工具.读尾(2,)
    结束 方法

    方法 对象空位() : 整数
        返回 工具.收对象(2,)
    结束 方法
结束 类
EOF
"$BIN" lower-t --program --dump "$TMP/guard.t" >"$TMP/guard-dump.txt" 2>&1
grep -qx "implicit-action arg:zero-default 2" "$TMP/guard-dump.txt" || {
    echo "FAIL guard zero-default count"; grep implicit-action "$TMP/guard-dump.txt"; exit 1; }
if grep -q "arg:context-" "$TMP/guard-dump.txt"; then
    echo "FAIL guard context-filled an ambiguous/对象 hole"
    grep implicit-action "$TMP/guard-dump.txt"; exit 1
fi
echo "PASS ambiguous member and 对象 hole stay zero-default"

# Value-output rules: annotation-driven theme action for a class
# not named 主题资源, legacy 主题资源 still works, other rules
# are recorded as value-rule-other.
cat >"$TMP/value-rule.t" <<'EOF'
包名 示例.值输出

@禁止创建对象
@常量类型(整数)
@需求值类型(文本)
@值输出规则([[@android/theme]])
类 我的主题
结束 类

@禁止创建对象
@常量类型(整数)
@需求值类型(文本)
@值输出规则([[@android/theme]])
类 主题资源
结束 类

@禁止创建对象
@常量类型(整数)
@需求值类型(文本)
@值输出规则([[@android/drawable]])
类 图片资源
结束 类

类 使用者
    @静态
    变量 甲 : 我的主题 = [[Blue]]

    @静态
    变量 乙 : 主题资源 = [[Dark]]

    @静态
    变量 丙 : 图片资源 = [[icon.png]]
结束 类
EOF
"$BIN" lower-t --program --dump "$TMP/value-rule.t" >"$TMP/vr-dump.txt" 2>&1
grep -qx "implicit-action value-rule-theme 2" "$TMP/vr-dump.txt" || {
    echo "FAIL value-rule-theme count"; grep -E 'implicit-action|style' "$TMP/vr-dump.txt"; exit 1; }
grep -qx "implicit-action value-rule-other 1" "$TMP/vr-dump.txt" || {
    echo "FAIL value-rule-other count"; grep implicit-action "$TMP/vr-dump.txt"; exit 1; }
[ "$(grep -c '__aster_cn_style_id_' "$TMP/vr-dump.txt")" -ge 2 ] || {
    echo "FAIL theme style-id globals"; grep style "$TMP/vr-dump.txt"; exit 1; }
echo "PASS value-output rule theme (annotation-driven) + other recorded"

if [ -n "${ASTER_OLD:-}" ]; then
    # Old binary: context holes filled null -> fixture must not pass.
    if "$ASTER_OLD" build-t stdlib-t-linux/控制台.t "$TMP/main.t" \
            -o "$TMP/main-old" >"$TMP/build-old.log" 2>&1 \
        && out_old=$(qemu-aarch64 "$TMP/main-old" 2>/dev/null) \
        && [ "$out_old" = "IMPLICIT-OK" ]; then
        echo "FAIL old binary unexpectedly passes context fixture"
        exit 1
    fi
    echo "PASS old binary fails context fixture (old-fail/new-pass)"

    # Old binary: only the name-hardcoded 主题资源 theme action.
    "$ASTER_OLD" lower-t --program --dump "$TMP/value-rule.t" \
        >"$TMP/vr-dump-old.txt" 2>&1
    if grep -q "value-rule-theme" "$TMP/vr-dump-old.txt"; then
        echo "FAIL old binary unexpectedly records value-rule-theme"
        exit 1
    fi
    echo "PASS old binary has no value-rule ledger (old-fail/new-pass)"

    # No-context fixture: product must stay byte-identical.
    cat >"$TMP/identity.t" <<'EOF'
包名 示例.隐式恒等

类 工具
    @静态
    方法 设置大小(宽度 : 整数 = 100, 高度 : 整数 = 100) : 整数
        返回 宽度 + 高度
    结束 方法
结束 类

类 包装
    变量 值 : 整数

    @静态
    @运算符重载
    方法 =(源 : 整数) : 包装
        变量 结果 : 包装
        结果.值 = 源 + 1
        返回 结果
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法() : 整数
        变量 包 : 包装 = 工具.设置大小(, 300) - 359
        变量 宽 : 长整数 = 包.值
        如果 宽 != 42 则
            返回 21
        结束 如果
        控制台.输出([[IDENTITY-OK]])
        返回 0
    结束 方法
结束 类
EOF
    "$ASTER_OLD" build-t stdlib-t-linux/控制台.t "$TMP/identity.t" \
        -o "$TMP/identity-old" >"$TMP/id-old.log" 2>&1
    "$BIN" build-t stdlib-t-linux/控制台.t "$TMP/identity.t" \
        -o "$TMP/identity-new" >"$TMP/id-new.log" 2>&1
    cmp "$TMP/identity-old" "$TMP/identity-new" || {
        echo "FAIL no-context product differs old vs new"; exit 1; }
    out_id=$(qemu-aarch64 "$TMP/identity-new")
    [ "$out_id" = "IDENTITY-OK" ] || { echo "FAIL identity run: $out_id"; exit 1; }
    echo "PASS no-context product byte-identical old vs new"
fi

# Holder old-fail (ASTER_OLD_HOLDER: pre-fix binary, e.g.
# 733c4dd/a561dde): exact base-name `=` match ptr-casts the
# subclass/literal source into the holder slot (the
# 2026-12-19 device SIGSEGV shape) -> fixture must fail.
if [ -n "${ASTER_OLD_HOLDER:-}" ]; then
    if "$ASTER_OLD_HOLDER" build-t stdlib-t-linux/控制台.t \
            "$TMP/holder.t" -o "$TMP/holder-old" \
            >"$TMP/holder-old.log" 2>&1 \
        && out_old=$(qemu-aarch64 "$TMP/holder-old" 2>/dev/null) \
        && [ "$out_old" = "HOLDER-OKhi" ]; then
        echo "FAIL old binary unexpectedly passes holder fixture"
        exit 1
    fi
    echo "PASS old binary fails holder fixture (old-fail/new-pass)"
fi
echo "ALL PASS check-t-implicit-action"
