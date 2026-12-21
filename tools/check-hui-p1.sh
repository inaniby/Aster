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
grep -q "方法 需要输入法" stdlib-t-hui/核心.t || {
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
if grep -q "WindowInsets.Type.ime" stdlib-t-hui/平台桥.t; then
    echo "FAIL ime forced show still skipped on stale inset"; exit 1
fi
python3 - <<'PYEOF' || {
import pathlib, sys
s = pathlib.Path('stdlib-t-hui/平台桥.t').read_text()
body = s[s.index('方法 处理触摸坐标'):]
touch = body.index('触摸捕获.处理触摸(动作, 横, 纵)')
focus = body.index('设置焦点(触摸捕获)')
sys.exit(0 if touch < focus else 1)
PYEOF
    echo "FAIL touch dispatch sets focus before component region (device52/53 regression)"
    exit 1; }
echo "PASS combo edit IME timing (device52/53 regression)"

echo "check-hui-p1 PASS"
