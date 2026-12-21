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
        # 组件基类[64] 定长数组类型注记为 P0 既有（子组件表）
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

# 输入法/无障碍桥在安卓窗口包内（DEX 字符串独立检查）
if command -v strings >/dev/null 2>&1; then
    unzip -p "$TMP/settings-activity.apk" classes.dex >"$TMP/classes.dex" 2>/dev/null || true
    if [ -s "$TMP/classes.dex" ]; then
        for needle in HUIHostView onCreateInputConnection \
            getAccessibilityNodeProvider commitText; do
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
fi
echo "check-hui-p1 PASS"
