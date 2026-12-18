#!/bin/sh
# Reach-front check (2026-12-18): symbol-level reachability
# before degrade/derive/bootstrap. Unused classes/methods/
# fields generate no leaf glue, peer forwarding or bootstrap
# registration; virtual methods, events and window default
# events （返回键被按下/申请权限完毕/uiResume-class handlers)
# are always roots and are never trimmed. Signing stays
# v1+v2+v3 and compression stays default-on.
# Old-fail: ASTER_OLD (pre-reach-front binary) has no
# reach-front line and derives a peer for the unused class
# with its unused leaf/member/field glue in the log.
# --no-reach-front on the new binary restores the old shape.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-reach-front.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build aster first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/reach.t" <<'EOF'
类 工具
	变量 已用字段 : 整数
	变量 未用字段 : 整数
	@code
	private int javaValue = 7;
	public int 已用成员() {
		return javaValue + 1;
	}
	public int 未用成员() {
		return 99;
	}
	@end
	@静态
	方法 已用叶子(值 : 整数) : 整数
		code return #值 + 1;
	结束 方法
	@静态
	方法 未用叶子(值 : 整数) : 整数
		code return #值 + 2;
	结束 方法
	方法 读取() : 整数
		code return #已用字段 + 已用成员();
	结束 方法
结束 类

类 未用类
	变量 未用类字段 : 整数
	@code
	public int 未用类成员() {
		return 5;
	}
	@end
	@静态
	方法 未用类叶子(值 : 整数) : 整数
		code return #值 + 3;
	结束 方法
结束 类

类 基类
	@虚拟方法
	方法 虚拟问候() : 文本
		返回 [[base-virtual-marker]]
	结束 方法
结束 类

类 子类 : 基类
	方法 虚拟问候() : 文本
		返回 [[entry-virtual-marker]]
	结束 方法
结束 类

类 启动窗口 : 基类
	事件 启动窗口:创建完毕()
		变量 工具实例 : 工具
		工具实例.已用字段 = 工具.已用叶子(41)
		变量 和 : 整数 = 工具实例.读取()
		如果(和 != 50)
			工具.已用叶子(和)
		结束 如果
		变量 子实例 : 子类
		变量 基实例 : 基类 = 子实例
		工具.已用叶子(基实例.虚拟问候().长度)
	结束 事件
	事件 启动窗口:返回键被按下()
		变量 标记 : 文本 = [[back-key-marker]]
		工具.已用叶子(标记.长度)
	结束 事件
	事件 启动窗口:申请权限完毕(请求码 : 整数, 权限集 : 文本[], 允许结果 : 整数[])
		变量 标记 : 文本 = [[permission-marker]]
		工具.已用叶子(标记.长度 + 请求码)
	结束 事件
结束 类
EOF

for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.reachfront --label reachfront \
        --so-name reachfront \
        "$WORK/reach.t" -o "$WORK/reach-$carrier.apk" \
        > "$WORK/reach-$carrier.out" 2>&1 \
        || { cat "$WORK/reach-$carrier.out"; \
             fail "reach build $carrier"; }
    grep -q "reach-front entry 启动窗口 classes " \
        "$WORK/reach-$carrier.out" \
        || { cat "$WORK/reach-$carrier.out"; \
             fail "no reach-front line $carrier"; }
    # Unused class: no peer derivation at all.
    if grep -q "peer 未用类 ->" "$WORK/reach-$carrier.out"; then
        cat "$WORK/reach-$carrier.out"
        fail "unused class peer derived $carrier"
    fi
    # Used class peer exists with only the used leaf.
    grep -q "peer 工具 ->" "$WORK/reach-$carrier.out" \
        || fail "used peer missing $carrier"
    "$ASTER" verify-t-apk "$WORK/reach-$carrier.apk" \
        > "$WORK/verify-$carrier.out" 2>&1 \
        || { cat "$WORK/verify-$carrier.out"; \
             fail "verify $carrier"; }
    grep -q "^PASS verify-t-apk" "$WORK/verify-$carrier.out" \
        || fail "verify PASS line $carrier"
    mkdir -p "$WORK/unzip-$carrier"
    unzip -o -q "$WORK/reach-$carrier.apk" \
        -d "$WORK/unzip-$carrier" || fail "unzip $carrier"
    SO=$(find "$WORK/unzip-$carrier" -name '*.so' | head -1)
    DEX="$WORK/unzip-$carrier/classes.dex"
    [ -n "$SO" ] && [ -f "$DEX" ] || fail "apk contents $carrier"
    # Unused symbols generate no glue: names absent from DEX
    # and .so (independent byte scan, not emitter tables).
    for name in 未用叶子 未用成员 未用字段 未用类叶子 未用类成员; do
        if grep -aq "$name" "$DEX"; then
            fail "unused $name in DEX $carrier"
        fi
        if grep -aq "nativeGet$name" "$SO"; then
            fail "unused accessor $name in .so $carrier"
        fi
    done
    # Used + root surfaces stay: used leaf/member in DEX,
    # virtual override + default-event handler bodies in .so
    # (distinct literal markers), back-key/permission roots.
    grep -aq "已用叶子" "$DEX" || fail "used leaf missing $carrier"
    grep -aq "已用成员" "$DEX" || fail "used member missing $carrier"
    grep -aq "entry-virtual-marker" "$SO" \
        || fail "virtual override trimmed $carrier"
    grep -aq "back-key-marker" "$SO" \
        || fail "back-key default event trimmed $carrier"
    grep -aq "permission-marker" "$SO" \
        || fail "permission default event trimmed $carrier"
    # Signing v1+v2+v3 + default compression, independently
    # parsed from the package bytes.
    python3 - "$WORK/reach-$carrier.apk" <<'PYEOF' \
        || fail "signing/compression $carrier"
import struct, sys, zipfile
path = sys.argv[1]
data = open(path, 'rb').read()
z = zipfile.ZipFile(path)
names = z.namelist()
assert any(n.startswith("META-INF/") for n in names), "v1 missing"
eocd = data.rfind(b'PK\x05\x06')
cd = struct.unpack('<I', data[eocd+16:eocd+20])[0]
pairs = []
assert data[cd-16:cd] == b'APK Sig Block 42', "signing block"
size = struct.unpack('<Q', data[cd-24:cd-16])[0]
off = cd - (size + 8) + 8
while off < cd - 24:
    pairlen = struct.unpack('<Q', data[off:off+8])[0]
    pairs.append(struct.unpack('<I', data[off+8:off+12])[0])
    off += pairlen + 8
assert 0x7109871a in pairs, "v2 missing"
assert 0xf05368c0 in pairs, "v3 missing"
so = [i for i in z.infolist() if i.filename.endswith(".so")][0]
assert so.compress_type == zipfile.ZIP_DEFLATED, \
    "default compression off"
print("v1+v2+v3 + deflate ok")
PYEOF
    pass "reach-front $carrier: unused glue absent, virtual/default roots kept, verify PASS"
done

# --no-reach-front restores whole-library degrade shape.
"$ASTER" build-t-apk --carrier activity --no-reach-front \
    --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.reachfront --label reachfront \
    --so-name reachfront \
    "$WORK/reach.t" -o "$WORK/reach-off.apk" \
    > "$WORK/reach-off.out" 2>&1 \
    || { cat "$WORK/reach-off.out"; fail "no-reach-front build"; }
grep -q "reach-front inactive (--no-reach-front)" \
    "$WORK/reach-off.out" || fail "inactive line missing"
grep -q "peer 未用类 ->" "$WORK/reach-off.out" \
    || fail "opt-out did not restore unused peer"
pass "--no-reach-front restores whole-library shape"

if [ -n "${ASTER_OLD:-}" ]; then
    if grep -aq "reach-front entry" "$ASTER_OLD"; then
        echo "note: ASTER_OLD already has reach-front; old-fail leg skipped"
    else
        "$ASTER_OLD" build-t-apk --carrier activity \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.reachfront --label reachfront \
            --so-name reachfront \
            "$WORK/reach.t" -o "$WORK/reach-old.apk" \
            > "$WORK/reach-old.out" 2>&1 \
            || { cat "$WORK/reach-old.out"; fail "old build"; }
        if grep -q "reach-front entry\|reach-front inactive" "$WORK/reach-old.out"; then
            fail "old binary unexpectedly reports reach-front"
        fi
        grep -q "peer 未用类 ->" "$WORK/reach-old.out" \
            || fail "old binary unexpectedly prunes unused peer"
        pass "old binary: no reach-front, unused peer derived (old-fail shape)"
    fi
fi
echo "check-t-apk-reach-front: all PASS"
