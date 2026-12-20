#!/bin/sh
# --icon / --define / return semantics / suggestion coverage.
# Usage: sh tools/check-t-icon-define.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-icon-define.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
BIN=$(CDPATH= cd -- "$(dirname -- "$BIN")" && pwd)/$(basename -- "$BIN")
cat >"$TMP/main.t" <<'TEOF'
类 启动类
    方法 启动方法()
        控制台.输出行(构建定义.名称)
        控制台.输出行(构建定义.数量)
        控制台.输出行(构建定义.调试)
    结束 方法
结束 类
TEOF
"$BIN" build-t --linux-static --define 名称=测试 --define 数量=42 \
    --define 调试 "$TMP/main.t" -o "$TMP/main" >/dev/null 2>&1
out=$(qemu-aarch64 "$TMP/main")
[ "$out" = "测试
42
真" ] || { echo "FAIL define output: $out"; exit 1; }
echo "PASS --define text/int/bool via 构建定义"
if "$BIN" build-t --linux --define '1bad=1' "$TMP/main.t" \
    -o "$TMP/bad" >/dev/null 2>&1; then
    echo "FAIL invalid --define accepted"; exit 1
fi
echo "PASS invalid --define rejected"
cat >"$TMP/r1.t" <<'TEOF'
类 启动类
    方法 取值() : 整数
        返回
    结束 方法
    方法 启动方法()
    结束 方法
结束 类
TEOF
cat >"$TMP/r2.t" <<'TEOF'
类 启动类
    方法 启动方法()
        返回 42
    结束 方法
结束 类
TEOF
for f in r1 r2; do
    set +e
    "$BIN" build-t --linux --diagnostics-json "$TMP/$f.t" \
        -o "$TMP/$f" >"$TMP/$f.out" 2>"$TMP/$f.err"
    rc=$?
    set -e
    [ "$rc" = 1 ] || { echo "FAIL $f rc=$rc"; cat "$TMP/$f.err"; exit 1; }
    tail -n 1 "$TMP/$f.err" >"$TMP/$f.json"
    python3 - "$TMP/$f.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
e = [d for d in doc["diagnostics"] if d["severity"] == "error"][0]
assert "返回" in e["message"], e
assert e["suggestion"], e
PYEOF
done
echo "PASS return semantics (missing value / void with value, suggestion)"
python3 - "$TMP/icon.png" <<'PYEOF'
import struct, sys, zlib
def chunk(t, d):
    c = struct.pack(">I", len(d)) + t + d
    return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
raw = b"".join(b"\x00" + b"\xff\x00\x00\xff" * 48 for _ in range(48))
png = (b"\x89PNG\r\n\x1a\n"
       + chunk(b"IHDR", struct.pack(">IIBBBBB", 48, 48, 8, 6, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
open(sys.argv[1], "wb").write(png)
PYEOF
cat >"$TMP/probe.t" <<'TEOF'
类 启动窗口 : 窗口
    事件 启动窗口:创建完毕()
        弹出提示([[你好，结绳！]], 真)
    结束 事件
结束 类
TEOF
STDLIB=$(find stdlib-t -name '*.t' | sort)
# shellcheck disable=SC2086
"$BIN" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir src/runtime --no-cache --icon "$TMP/icon.png" \
    --define 名称=图标测试 \
    --package com.example.icondefine --label icondefine \
    --so-name icondefine $STDLIB "$TMP/probe.t" \
    -o "$TMP/icon.apk" >"$TMP/icon.log" 2>&1 || {
    echo "FAIL icon build"; tail -20 "$TMP/icon.log"; exit 1; }
python3 - "$TMP/icon.apk" "$TMP/icon.png" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
icon = [n for n in z.namelist() if "ic_launcher" in n]
assert icon, z.namelist()
assert z.read(icon[0]) == open(sys.argv[2], "rb").read(), icon
print("icon entry:", icon[0])
PYEOF
"$BIN" verify-t-apk "$TMP/icon.apk" >"$TMP/icon.verify" 2>&1 || {
    echo "FAIL icon verify"; grep FAIL "$TMP/icon.verify" | head; exit 1; }
echo "PASS --icon embedded + verify"
echo "ALL PASS"
