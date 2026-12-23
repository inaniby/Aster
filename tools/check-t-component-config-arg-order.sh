#!/bin/sh
# @组件配置 argument order (2026-12-23, TieHuxer designer write-back):
# original 结绳 sample form puts the marker first and the property
# table second:
#   @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
#   @组件配置(父布局 = 线性布局1, {})
# tLowerLayout only looked at args[0] for the table, so the sample
# form failed with "argument is neither a {..} property table nor a
# long-text [[key=value,...]] table". Markers （根布局/父布局） and
# the {..} / [[..]] table are now accepted in any position; unknown
# named arguments, duplicate tables and duplicate markers are named
# errors instead of silent drops.
# Empty {} is the empty property table in every position
# (@组件配置(根布局 = 真, {}) is what the designer writes for a
# prop-less root; {} parses as an empty array literal, which
# the arg-order fix initially still refused -- vd-drag1223b).
# Old-fail: ASTER_OLD (pre-fix binary) fails the original-form
# and empty-table builds with the neither-table message above.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-component-config-arg-order.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build aster first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# Original sample form: marker first, table second (root + child).
cat > "$WORK/original.t" <<'EOF'
包名 示例.参数顺序

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, {内容="你好", 宽度=-1, 高度=-2})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF

for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.argorder --label 参数顺序 \
        --so-name argorder \
        "$WORK/original.t" -o "$WORK/original-$carrier.apk" \
        > "$WORK/original-$carrier.out" 2>&1 \
        || { cat "$WORK/original-$carrier.out"; \
             fail "original-form build $carrier"; }
    "$ASTER" verify-t-apk "$WORK/original-$carrier.apk" \
        > "$WORK/verify-$carrier.out" 2>&1 \
        || { cat "$WORK/verify-$carrier.out"; \
             fail "original-form verify $carrier"; }
    grep -q "^PASS verify-t-apk" "$WORK/verify-$carrier.out" \
        || fail "verify PASS line $carrier"
    pass "original form marker-first builds + verifies $carrier"
done

# Long-text table after the marker, and marker-only (no table).
cat > "$WORK/longtext.t" <<'EOF'
包名 示例.参数顺序长文本

类 主窗口
    @组件配置(根布局 = 真)
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, [[内容="你好",宽度=-1,高度=-2]])
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.argorderlt --label 参数顺序长文本 \
    --so-name argorderlt \
    "$WORK/longtext.t" -o "$WORK/longtext.apk" \
    > "$WORK/longtext.out" 2>&1 \
    || { cat "$WORK/longtext.out"; fail "long-text-after-marker build"; }
pass "long-text table after marker + marker-only root builds"

# Table-first form (existing shape) must not regress.
"$ASTER" build-t-apk --carrier activity \
    --package com.example.greeting --label 问候 --so-name greeting \
    examples/t-greeting/main.t -o "$WORK/greeting.apk" \
    > "$WORK/greeting.out" 2>&1 \
    || { cat "$WORK/greeting.out"; fail "table-first greeting build"; }
pass "table-first form (t-greeting) still builds"

# Rejection legs: unknown named argument, duplicate table,
# duplicate marker (named + inside table). Each must fail by name.
reject() {
    name=$1; needle=$2; file=$3
    if "$ASTER" build-t-apk --carrier activity \
        --package com.example.argorderbad --label 参数顺序坏 \
        --so-name argorderbad \
        "$file" -o "$WORK/bad.apk" > "$WORK/bad.out" 2>&1; then
        cat "$WORK/bad.out"
        fail "$name unexpectedly builds"
    fi
    grep -q "$needle" "$WORK/bad.out" \
        || { cat "$WORK/bad.out"; fail "$name failed for a different reason"; }
    pass "$name rejected by name"
}

cat > "$WORK/unknown.t" <<'EOF'
包名 示例.参数顺序未知

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(未知标记 = 真, {})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "unknown named argument" \
    "unknown named argument '未知标记'" "$WORK/unknown.t"

cat > "$WORK/dup-table.t" <<'EOF'
包名 示例.参数顺序重表

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1}, {高度 = -1})
    变量 线性布局1: 线性布局

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "duplicate property table" \
    "duplicate property table" "$WORK/dup-table.t"

cat > "$WORK/dup-marker.t" <<'EOF'
包名 示例.参数顺序重标记

类 主窗口
    @组件配置(根布局 = 真, {宽度 = -1, 高度 = -1})
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, {父布局=线性布局1})
    变量 文本框1: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "duplicate parent marker" \
    "duplicate '父布局' marker" "$WORK/dup-marker.t"

# Empty-table original form (designer write-back for prop-less
# nodes) in every position, plus empty long-text: root/parent
# marker before {}, {} before marker, {} alone, [[]] after
# marker.  All must build; a non-empty array is not a table.
cat > "$WORK/empty.t" <<'EOF'
包名 示例.参数顺序空表

类 主窗口
    @组件配置(根布局 = 真, {})
    变量 线性布局1: 线性布局
    @组件配置(父布局 = 线性布局1, {})
    变量 文本框1: 文本框
    @组件配置({}, 父布局 = 线性布局1)
    变量 文本框2: 文本框
    @组件配置(父布局 = 线性布局1, [[]])
    变量 文本框3: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.argorderempty --label 参数顺序空表 \
        --so-name argorderempty \
        "$WORK/empty.t" -o "$WORK/empty-$carrier.apk" \
        > "$WORK/empty-$carrier.out" 2>&1 \
        || { cat "$WORK/empty-$carrier.out"; \
             fail "empty-table build $carrier"; }
    "$ASTER" verify-t-apk "$WORK/empty-$carrier.apk" \
        > "$WORK/verify-empty-$carrier.out" 2>&1 \
        || { cat "$WORK/verify-empty-$carrier.out"; \
             fail "empty-table verify $carrier"; }
    grep -q "^PASS verify-t-apk" "$WORK/verify-empty-$carrier.out" \
        || fail "empty-table verify PASS line $carrier"
    pass "empty {} table marker-first/table-first builds + verifies $carrier"
done

# Web backend shares the empty-table rule (@布局配置 form).
cat > "$WORK/web-empty.t" <<'EOF'
类 启动页 : 网页
    @布局配置(根布局 = 真, {})
    变量 弹性布局1 : 弹性布局
    @布局配置(父布局 = 弹性布局1, {})
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
    结束 事件
结束 类
EOF
"$ASTER" build-t --web "$WORK/web-empty.t" \
    -o "$WORK/web-empty.html" > "$WORK/web-empty.out" 2>&1 \
    || { cat "$WORK/web-empty.out"; fail "web empty-table build"; }
pass "web @布局配置 empty {} table builds"

cat > "$WORK/array.t" <<'EOF'
包名 示例.参数顺序数组

类 主窗口
    @组件配置(根布局 = 真, {1, 2})
    变量 线性布局1: 线性布局

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "non-empty array is not a property table" \
    "argument is neither a {..} property table" "$WORK/array.t"

cat > "$WORK/dup-empty.t" <<'EOF'
包名 示例.参数顺序重空表

类 主窗口
    @组件配置(根布局 = 真, {}, {})
    变量 线性布局1: 线性布局

    事件 主窗口:创建完毕()
        显示问候("你好")
    结束 事件
结束 类
EOF
reject "duplicate empty table" \
    "duplicate property table" "$WORK/dup-empty.t"

# Parent-layout mounting (2026-12-23 device video): properties were
# set and the root registered, but children were never added to
# the parent layout, so the built window ran blank. With the real
# basic library the 父布局 marker must lower to a 添加组件 call;
# the dump's init body for the window class carries the mangled
# 添加组件 symbol at least twice (text + button).
cat > "$WORK/mount.t" <<'EOF'
包名 示例.挂载
类 启动窗口 : 窗口
	@组件配置(根布局 = 真, {宽度 = 324, 高度 = 622})
	变量 线性布局1: 线性布局
	@组件配置(父布局 = 线性布局1, {内容 = [[你好组件]]})
	变量 文本框1: 文本框
	@组件配置(父布局 = 线性布局1, {内容 = [[按钮]]})
	变量 按钮1: 按钮
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]])
	结束 事件
结束 类
EOF
STDLIB79=$(find stdlib-t -name '*.t' | sort)
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir src/runtime \
    --package com.example.mountprobe --label mountprobe \
    --so-name mountprobe $STDLIB79 "$WORK/mount.t" \
    -o "$WORK/mount.apk" > "$WORK/mount.out" 2>&1 \
    || { cat "$WORK/mount.out"; fail "mount build"; }
"$ASTER" verify-t-apk "$WORK/mount.apk" > /dev/null 2>&1 \
    || fail "mount verify"
pass "parent-layout children mount (添加组件) + verify"

# Designer e-round shape (2026-12-23, TieHuxer debug-0eb78a02):
# root {} + 文本框2 {} + 文本框1 {宽度=140, 高度=90} built and
# ran, but uiautomator saw only the title TextView. Root causes:
# __aster_cn_t_layout_set_root was an empty primitive (root view
# never setContentView'd) and the concrete 线性布局/文本框 peers
# were pruned from the DEX (leaf glue lazily created the leaf
# owner class 布局组件/可视化组件 around the native half, so no
# LinearLayout/TextView ever existed). Assert on the final
# artifacts, not the emitter: DEX carries the concrete view
# classes + addView/setContentView, and the mapping shows a
# real set_root body plus per-type layout_peer ensure bodies.
cat > "$WORK/designer.t" <<'EOF'
类 启动窗口 : 窗口
	@组件配置(根布局 = 真, {})
	变量 线性布局1: 线性布局
	@组件配置(父布局 = 线性布局1, {})
	变量 文本框2: 文本框
	@组件配置(父布局 = 线性布局1, {宽度=140, 高度=90})
	变量 文本框1: 文本框
	事件 启动窗口:创建完毕()
		申请所有权限()
		弹出提示([[你好，结绳！]])
	结束 事件
结束 类
EOF
assert_designer_mount() {
    apk=$1
    dex_strings=$(unzip -p "$apk" classes.dex | strings)
    for needle in "Landroid/widget/LinearLayout;" \
                  "Landroid/widget/TextView;" \
                  "Landroid/view/View\$OnApplyWindowInsetsListener;" \
                  "addView" "setContentView" "getView" \
                  "onCreateView" "onApplyWindowInsets"; do
        printf '%s\n' "$dex_strings" | grep -qF "$needle" \
            || return 1
    done
    # set_root body must be real code, not the old empty stub
    # (size=18); layout_peer ensure bodies must exist per type.
    root_size=$(sed -n \
        's/^function __aster_cn_t_layout_set_root .*size=\([0-9a-f]*\).*/\1/p' \
        "$apk.mapping")
    [ -n "$root_size" ] || return 1
    [ $((0x$root_size)) -gt 256 ] || return 1
    grep -q "^function __aster_cn_t_layout_peer_" "$apk.mapping" \
        || return 1
    # Title-bar avoidance (2026-12-23 user report: designer
    # components obscured by the title bar; targetSdk 35
    # edge-to-edge lays content behind status/title bars).
    # The native half must carry the insets JNI names and a
    # real nk body, not just the DEX listener declaration.
    so_strings=$(unzip -p "$apk" 'lib/arm64-v8a/*.so' | strings)
    # (No getActionBar needle: nk pad top is insets-only since
    # f00982d, the decor offsets a showing bar itself.)
    for needle in "setOnApplyWindowInsetsListener" \
                  "getSystemWindowInsetTop" \
                  "requestApplyInsets"; do
        printf '%s\n' "$so_strings" | grep -qx "$needle" \
            || return 1
    done
    nk_size=$(sed -n \
        's/^function .*TieDirectActivity_nk .*size=\([0-9a-f]*\).*/\1/p' \
        "$apk.mapping")
    [ -n "$nk_size" ] || return 1
    [ $((0x$nk_size)) -gt 256 ] || return 1
    return 0
}
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --placeholder-externals \
        --runtime-dir src/runtime \
        --package com.example.designermount --label designermount \
        --so-name designermount $STDLIB79 "$WORK/designer.t" \
        -o "$WORK/designer-$carrier.apk" \
        > "$WORK/designer-$carrier.out" 2>&1 \
        || { cat "$WORK/designer-$carrier.out"; \
             fail "designer mount build $carrier"; }
    "$ASTER" verify-t-apk "$WORK/designer-$carrier.apk" \
        > /dev/null 2>&1 || fail "designer mount verify $carrier"
    assert_designer_mount "$WORK/designer-$carrier.apk" \
        || fail "designer mount artifacts $carrier (concrete peers/root install missing)"
    pass "designer shape concrete peers + root install $carrier"
done


# No-title theme shape (2026-12-23 title-bar five-form judge):
# @全局主题 + @主题配置.主题类型(MD亮主题_无标题栏) on the
# designer root/children shape ran blank on the virtual display
# (root LinearLayout only, no TextView) while base/hide/
# immersive showed components. Host-side the judged APK was
# byte-identical to a pre-insets (671ddf3) build; codegen for
# the DarkActionBar twin differs in exactly one arsc byte (the
# style parent id), and the parent id itself is the android.jar
# R$style constant Theme_Material_Light_NoActionBar=16974401
# (0x01030241). Assert the combined theme+layout artifacts so
# the shape cannot silently lose the concrete peers, the root
# install, the insets listener, or the NoActionBar parent:
# DEX/mapping via assert_designer_mount, style parent + items
# by an independent ResTable parse, manifest theme reference
# by an independent AXML parse. The pre-insets binary fails
# assert_designer_mount on this shape (old-fail leg below).
# Root cause found on device 2026-12-23 (vd-notitle three-pack
# judge): nk added the action-bar height to the pad top via
# pad[1] = pad[1] + i64(p4_action_bar_height(...)), which
# produced a garbage pad top (654205985) when the bar height
# was 0 (no-title theme), pushing every child off-screen; and
# with the height bound to a local it double-counted a showing
# bar (dark-bar child top 294 vs decor offset 147). The decor
# already offsets content below a showing bar, so nk must not
# add the height at all. Pin that (device judge is the
# behavioural proof).
if grep -v '^\s*//' src/aster.cpp | grep -q 'pad\[1\] = pad\[1\] +'; then
    fail "nk adds to pad top beyond insets (notitle garbage/double bar)"
fi
pass "nk pad top is insets-only (notitle garbage-pad regression)"
cat > "$WORK/notitle.t" <<'EOF'
@全局主题([[Blue]])
类 启动窗口 : 窗口
	@组件配置(根布局 = 真, {纵向布局 = 真})
	变量 线性布局1: 线性布局
	@组件配置(父布局 = 线性布局1, {内容 = [[文本一]], 宽度=-1, 高度=-2})
	变量 文本框1: 文本框
	@组件配置(父布局 = 线性布局1, {内容 = [[文本二]], 宽度=-1, 高度=-2})
	变量 文本框2: 文本框
	事件 启动窗口:创建完毕()
		标题 = [[标题栏探针]]
	结束 事件
	@主题配置.主题类型(主题类型.MD亮主题_无标题栏)
	@主题配置.主题色([[#2196f3]])
	@主题配置.强调色([[#2196f3]])
	@主题配置.按钮背景色([[#2196f3]])
	变量 蓝色主题: 主题资源 = [[Blue]]
结束 类
EOF
assert_notitle_theme() {
    python3 - "$1" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
arsc = z.read("resources.arsc")
man = z.read("AndroidManifest.xml")
def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
style = None
pos = u16(arsc, 2)
while pos + 8 <= len(arsc):
    typ, size = u16(arsc, pos), u32(arsc, pos + 4)
    if typ == 0x0200:
        pkg_id = u32(arsc, pos + 8)
        key_strings = u32(arsc, pos + 276)
        def pool_str(pool_off, idx):
            off = u32(arsc, pool_off + 28 + 4 * idx)
            start = u32(arsc, pool_off + 20)
            p = pool_off + start + off
            for _ in range(2):
                p += 2 if arsc[p] & 0x80 else 1
            return arsc[p:arsc.index(b"\0", p)].decode()
        sub = pos + key_strings
        sub += u32(arsc, sub + 4)
        while sub + 8 <= pos + size:
            st, sh, ss = u16(arsc, sub), u16(arsc, sub + 2), u32(arsc, sub + 4)
            if st == 0x0201:
                tid, count = arsc[sub + 8], u32(arsc, sub + 12)
                entries_start = u32(arsc, sub + 16)
                for i in range(count):
                    off = u32(arsc, sub + sh + 4 * i)
                    if off == 0xFFFFFFFF: continue
                    e = sub + entries_start + off
                    if pool_str(pos + key_strings, u32(arsc, e + 4)) == "Blue":
                        items = [(u32(arsc, e + 16 + 12 * k),
                                  arsc[e + 16 + 12 * k + 7],
                                  u32(arsc, e + 16 + 12 * k + 8))
                                 for k in range(u32(arsc, e + 12))]
                        style = ((pkg_id << 24) | (tid << 16) | i,
                                 u32(arsc, e + 8), items)
            sub += ss
    pos += size
assert style, "style/Blue entry missing"
style_id, parent, items = style
# Theme.Material.Light.NoActionBar (android.jar R$style
# Theme_Material_Light_NoActionBar = 16974401).
assert parent == 0x01030241, hex(parent)
assert [i[0] for i in items] == [0x0101042b, 0x01010433, 0x01010434], items
assert all(t == 0x1c and v == 0xFF2196F3 for _, t, v in items), items
found, res_ids = [], []
pos = u16(man, 2)
while pos + 8 <= len(man):
    typ, size = u16(man, pos), u32(man, pos + 4)
    if typ == 0x0180:
        res_ids = [u32(man, pos + 8 + 4 * i)
                   for i in range((size - 8) // 4)]
    if typ == 0x0102:
        attr_start, attr_count = u16(man, pos + 24), u16(man, pos + 28)
        for i in range(attr_count):
            a = pos + 16 + attr_start + 20 * i
            name_idx = u32(man, a + 4)
            if name_idx < len(res_ids) and res_ids[name_idx] == 0x01010000:
                found.append((man[a + 15], u32(man, a + 16)))
    pos += size
assert (0x01, style_id) in found, f"manifest theme ref {found} != {hex(style_id)}"
PYEOF
}
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" \
        --placeholder-externals \
        --runtime-dir src/runtime \
        --package com.example.notitlemount --label notitlemount \
        --so-name notitlemount $STDLIB79 "$WORK/notitle.t" \
        -o "$WORK/notitle-$carrier.apk" \
        > "$WORK/notitle-$carrier.out" 2>&1 \
        || { cat "$WORK/notitle-$carrier.out"; \
             fail "notitle theme build $carrier"; }
    grep -q "theme style/Blue parent 0x1030241 items 3" \
        "$WORK/notitle-$carrier.out" \
        || { cat "$WORK/notitle-$carrier.out"; \
             fail "notitle theme log line $carrier"; }
    "$ASTER" verify-t-apk "$WORK/notitle-$carrier.apk" \
        > /dev/null 2>&1 || fail "notitle theme verify $carrier"
    assert_designer_mount "$WORK/notitle-$carrier.apk" \
        || fail "notitle theme artifacts $carrier (concrete peers/root install/insets missing)"
    assert_notitle_theme "$WORK/notitle-$carrier.apk" \
        || fail "notitle theme style/manifest parse $carrier"
    pass "notitle theme shape peers + root install + NoActionBar parent $carrier"
done

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.argorder --label 参数顺序 \
        --so-name argorder \
        "$WORK/original.t" -o "$WORK/original-old.apk" \
        > "$WORK/original-old.out" 2>&1; then
        cat "$WORK/original-old.out"
        fail "old binary unexpectedly builds original form"
    fi
    grep -q "argument is neither a {..} property table nor a long-text" \
        "$WORK/original-old.out" \
        || { cat "$WORK/original-old.out"; \
             fail "old binary failed for a different reason"; }
    pass "old binary: original form refused (old-fail shape)"
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.argorderempty --label 参数顺序空表 \
        --so-name argorderempty \
        "$WORK/empty.t" -o "$WORK/empty-old.apk" \
        > "$WORK/empty-old.out" 2>&1; then
        cat "$WORK/empty-old.out"
        fail "old binary unexpectedly builds empty-table form"
    fi
    grep -q "argument is neither a {..} property table nor a long-text" \
        "$WORK/empty-old.out" \
        || { cat "$WORK/empty-old.out"; \
             fail "old binary empty-table failed for a different reason"; }
    pass "old binary: empty-table form refused (old-fail shape)"
fi
if [ -n "${ASTER_OLD_MOUNT:-}" ]; then
    # Old binary (1de1290 blank window; 671ddf3 mounts the
    # root but ships no title-bar insets avoidance) builds
    # the designer shape but the artifact assertion must
    # FAIL on it.
    if "$ASTER_OLD_MOUNT" build-t-apk --carrier activity \
        --placeholder-externals \
        --runtime-dir src/runtime \
        --package com.example.designermount --label designermount \
        --so-name designermount $STDLIB79 "$WORK/designer.t" \
        -o "$WORK/designer-old.apk" \
        > "$WORK/designer-old.out" 2>&1; then
        if assert_designer_mount "$WORK/designer-old.apk"; then
            fail "old binary unexpectedly ships concrete peers/root install"
        fi
        pass "old binary: designer shape blank-window/no-insets artifacts (old-fail shape)"
    else
        cat "$WORK/designer-old.out"
        fail "old binary designer build failed for a different reason"
    fi
    # Same old binary on the no-title theme shape: builds, but
    # the combined theme+mount assertion must FAIL (no insets
    # listener/nk body shipped pre-20712d6).
    if "$ASTER_OLD_MOUNT" build-t-apk --carrier activity \
        --placeholder-externals \
        --runtime-dir src/runtime \
        --package com.example.notitlemount --label notitlemount \
        --so-name notitlemount $STDLIB79 "$WORK/notitle.t" \
        -o "$WORK/notitle-old.apk" \
        > "$WORK/notitle-old.out" 2>&1; then
        if assert_designer_mount "$WORK/notitle-old.apk"; then
            fail "old binary unexpectedly ships notitle insets artifacts"
        fi
        pass "old binary: notitle shape no-insets artifacts (old-fail shape)"
    else
        cat "$WORK/notitle-old.out"
        fail "old binary notitle build failed for a different reason"
    fi
fi
echo "check-t-component-config-arg-order: all PASS"
