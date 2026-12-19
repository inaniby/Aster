#!/bin/sh
# Template-fix check (2026-12-13): the three blockers from the
# Tiecode host template test-compile (REPORT.md in
# aster-adapt-t/template-test):
#   1. await result slot: 等待 of a resolved void synchronous
#      call must not wrap as an 对象 (ptr) result; build-t of
#      the fixture passes (sema), where the old binary died
#      with "type mismatch initializing
#      '__aster_cn_await_result': expected ptr" (the
#      full-library build-t-apk failure at 安卓_网络相关
#      等待 发送字节集_同步).
#   2. @主题配置.* / @布局配置 registration + consumption:
#      theme chain form builds a style resource (independent
#      Python ResTable parse: complex entry, parent
#      Theme.Material.Light.DarkActionBar 0x01030238, colour
#      items sorted by attr id, manifest android:theme is a
#      TYPE_REFERENCE to the style id); layout long-text table
#      form lowers to layout records + property calls.
#   3. tdr.util.TDRSender (Tiecode host debug sender, in no
#      archive): the compiler synthesises the true
#      implementation (logcat TieApp + broadcast to the host
#      receiver protocol), so the build succeeds with or
#      without --placeholder-externals and no placeholder
#      trap is registered. Reachable/unreachable DEX shape
#      and old-fail live in check-placeholders section 7.
#   4. 对象 slot crossing (device crash 2026-12-13, all three
#      templates, both carriers): 文本/scalar passed to an
#      对象 parameter was packed raw into the Object jvalue
#      slot (DecodeGlobal SIGSEGV in the 弹出提示 leaf).
# Old-fail: with ASTER_OLD set (pre-fix binary), fixtures 1/2
# fail with the old errors, fixture 3's error does not name
# the placeholder disposition, and fixture 4's .so (both
# carriers) has the leaf descriptor but no conversion helpers.
#   5. Context receiver (device crash round 2, 2026-12-13):
#      the entry window native half had no slot binding to the
#      carrier Activity, so proxy-owner leaves packed the
#      native heap pointer as the Context/Activity jobject;
#      ART decoded the invalid indirect reference to null
#      (申请所有权限 NPE swallowed by try/catch, Toast.makeText
#      null Context fault 0x428 in Toast.<init>). Fix:
#      p7_proxy_receiver resolution at leaf pack (slot half if
#      really that type / value itself if already a jobject /
#      carrier Activity for Context/Activity, fail-closed log
#      otherwise) for proxy self and Context-family arguments,
#      plus p7_seed_context_field seeding a 窗口组件 peer's
#      still-null context field from the carrier at creation.
#   6. IsInstanceOf probe (device crash round 3, 2026-12-13):
#      round 2's p7_proxy_receiver probed the native half
#      itself with IsInstanceOf, assuming ART decodes an
#      invalid indirect reference to null. It does not:
#      SIGSEGV fault 0xc in art::JNI::IsInstanceOf <-
#      p7_is_instance_of+212 (the blr; jclass was not null --
#      FindClass("android/content/Context") had succeeded
#      and the null guard passed). Fix: known-jobject
#      registry (p7_note_known_ref / p7_is_known_ref); only
#      values obtained from JNI (carrier, slot refs, leaf
#      ptr returns, conversion global refs, forwarding
#      arguments) may be probed, everything else resolves
#      via carrier fallback or fail-closed named log. Same
#      gate on p7_is_instance (conversions), object-to-text
#      GetObjectClass, submit GetObjectClass (runOnUiThread
#      target resolves via p7_proxy_receiver), monitor
#      enter/exit and join-thread.
# gc-sections note (2026-12-13): build-t-apk now prunes + strips
# by default, so fixtures must reach their leaves from the entry
# event (section 4 was a dead method only the whole-library link
# kept) and the ELF symbol scans below read .dynsym, the shipped
# table, not the stripped .symtab.
#   7. 对象[] array crossing (FIX-LOG deviation): 14 leaves
#      with a [Ljava/lang/Object; parameter packed the native
#      heap array raw -- same DecodeGlobal crash shape when
#      reached. Fix: descriptor-typed conversion both ways
#      (leaf pack/return + element copy-back, forwarding/
#      accessor/event), plus 对象[] <-> 对象 slot conversion
#      for the arraycopy shape; only known refs probed.
#   8. Known-ref registry exactness (device 2026-12-17: the
#      section-7 probe's long Toast never appeared): the
#      registry was direct-mapped 1024 slots keyed
#      (ref/16)%1024, but ART reference values are dense
#      encodings -- global refs are (index<<5)|(serial<<2)|2
#      (small integers, slot = 2*index mod 1024) and local
#      refs are 4-byte-entry table addresses -- so a later
#      note could evict a live element global ref, the
#      对象[]->对象 conversion then failed closed to null,
#      还原 became null and 还原[0] segfaulted before the
#      Toast. Fix: exact open-addressing set, growable, a
#      noted ref is never evicted. Host assertion: fake-JNI
#      harness (tools/fake-jni-object-array.c, ART ref
#      encoding) runs the section-7 event from the built
#      .so under qemu across global-base/pre-note settings
#      and requires the exact Toast text; the pre-fix
#      binary's .so crashes with no Toast at GLOBAL_BASE=0
#      (ASTER_OLD_KNOWNREF below).
#   9. Object-array Toast, second device round (2026-12-18:
#      exact .so, both carriers, passes the section-8 fake-JNI
#      carrier run, yet the expected long Toast still never
#      appeared on device, no crash). The remaining
#      device-only divergences in the registration path:
#      joint member-gc rooted the holder's static Toast leaf
#      but pruned its generated <init>()V (the only defined
#      class in the package with no instance-initialization
#      method; the peer's constructor survived only because
#      p7_create roots it explicitly); p7_fill_common stored
#      pointers to its two stack parse buffers in the global
#      RegisterNatives table, so every entry aliased the last
#      name/signature parsed and all of them dangled into a
#      dead frame once it returned; p7_register_common
#      published the class slot only after RegisterNatives,
#      so a <clinit> nativeRegister re-entry during
#      registration re-ran the whole sequence and overwrote
#      the table under the outer call; and the
#      p4_find_class classloader fallback dotted an array
#      descriptor into "[Ljava.lang.Object;", which
#      loadClass cannot resolve, so an IsInstanceOf
#      Object[] probe whose raw FindClass failed answered
#      false and the conversion failed closed. Fix: root
#      <init>()V for every peer with a kept leaf glue, point
#      fill entries into the NUL-separated static blob (merged
#      four-fix2 form; supersedes this branch's owned td_alloc
#      copies, gated in check-p7g/check-placeholders),
#      publish the class slot before RegisterNatives
#      (cleared again on failure), and resolve array
#      descriptors in the fallback through
#      Class.forName(name, false, loader). Host assertion:
#      independent DEX parse (section 9) requires every
#      defined class in the section-7 packages, both
#      carriers, to carry <init>()V; the pre-fix binary's
#      holder class has none (ASTER_OLD_OBJARRAY2 below).
# Env: ASTER (default build/aster; built under flock if
# missing), ASTER_OLD (optional pre-fix binary for 1-4),
# ASTER_OLD_CTX (optional pre-Context-fix binary for 5),
# ASTER_OLD_ISINST (optional pre-round-3 binary for 6),
# ASTER_OLD_OBJARRAY (optional pre-array-crossing binary
# for 7), ASTER_OLD_KNOWNREF (optional pre-registry-fix
# binary for 8), ASTER_OLD_OBJARRAY2 (optional pre-fix
# binary for 9).
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-template-fix.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
if [ ! -x "$ASTER" ]; then
    echo "== building compiler (flock, serial) =="
    flock /tmp/aster-build.lock g++ -std=c++17 -O1 -Wall -Wextra \
        -Wpedantic -Werror -Isrc src/aster.cpp src/common/common.cpp \
        src/common/ast.cpp src/lexer/cn_lexer.cpp \
        src/parser/cn_parser.cpp src/parser/cn_formatter.cpp \
        src/sema/sema.cpp src/backend-aarch64/linker.cpp \
        src/packaging/packaging.cpp src/cli/cli.cpp src/ir/ir.cpp \
        src/ir/t_lowering.cpp src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp \
        src/backend-dex/tj_lower.cpp \
        src/parser/java_frontend/java_frontend.cpp \
        src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# --- 1. await void synchronous call -------------------------------
cat > "$WORK/await-void.t" <<'EOF'
类 演示
	@异步方法
	方法 运行()
		等待 同步空()
		等待 同步逻辑()
		变量 结果 = 等待 同步文本()
	结束 方法
	方法 同步空()
	结束 方法
	方法 同步逻辑() : 逻辑型
		返回 真
	结束 方法
	方法 同步文本() : 文本
		返回 [[ok]]
	结束 方法
结束 类
EOF
"$ASTER" build-t --so "$WORK/await-void.t" -o "$WORK/await.so" \
    > "$WORK/await.out" 2>&1 || { cat "$WORK/await.out"; fail "await-void build-t"; }
pass "await of resolved void sync call builds (no ptr result slot)"

# --- 2a. @主题配置.* chain form -> style resource ------------------
cat > "$WORK/theme.t" <<'EOF'
@禁止创建对象
@常量类型(整数)
@需求值类型(文本)
@值输出规则("@android/theme")
类 主题资源
结束 类
类 主题类型
	@静态
	常量 MD亮主题_暗色标题栏 : 文本 = "@android:style/Theme.Material.Light.DarkActionBar"
结束 类
@全局主题("Blue")
类 主题演示
	@主题配置.主题类型(主题类型.MD亮主题_暗色标题栏)
	@主题配置.主题色("#2196f3")
	@主题配置.强调色("#2196f3")
	@主题配置.按钮背景色("#2196f3")
	变量 蓝色主题 : 主题资源 = "Blue"
结束 类
EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.themefix --label themefix --so-name tpl \
    "$WORK/theme.t" -o "$WORK/theme.apk" \
    > "$WORK/theme.out" 2>&1 || { cat "$WORK/theme.out"; fail "theme build-t-apk"; }
grep -q "theme style/Blue parent 0x1030238 items 3" "$WORK/theme.out" \
    || { cat "$WORK/theme.out"; fail "theme log line"; }
"$ASTER" verify-t-apk "$WORK/theme.apk" > "$WORK/theme-verify.out" 2>&1 \
    || { cat "$WORK/theme-verify.out"; fail "theme verify-t-apk"; }
grep -q "^PASS verify-t-apk" "$WORK/theme-verify.out" \
    || { cat "$WORK/theme-verify.out"; fail "theme verify PASS line"; }
# Independent ResTable + AXML parse (from the Android resource
# format, not the emitter): style/Blue complex entry, parent id,
# items ascending by attr id with the template colour, and the
# manifest android:theme as TYPE_REFERENCE to the style id.
python3 - "$WORK/theme.apk" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
arsc = z.read("resources.arsc")
man = z.read("AndroidManifest.xml")
def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
assert u16(arsc, 0) == 0x0002, "arsc magic"
# walk chunks: global pool, then package
pos = u16(arsc, 2)
style = None
while pos + 8 <= len(arsc):
    typ, size = u16(arsc, pos), u32(arsc, pos + 4)
    if typ == 0x0200:  # package
        pkg_id = u32(arsc, pos + 8)
        key_strings = u32(arsc, pos + 276)
        # key pool strings
        def pool_str(pool_off, idx):
            count = u32(arsc, pool_off + 8)
            assert idx < count
            off = u32(arsc, pool_off + 28 + 4 * idx)
            start = u32(arsc, pool_off + 20)
            p = pool_off + start + off
            # UTF-8 pool: two length fields (1-2 bytes each)
            for _ in range(2):
                if arsc[p] & 0x80: p += 2
                else: p += 1
            end = arsc.index(b"\0", p)
            return arsc[p:end].decode()
        sub = pos + key_strings
        sub += u32(arsc, sub + 4)  # skip key pool
        while sub + 8 <= pos + size:
            st, sh, ss = u16(arsc, sub), u16(arsc, sub + 2), u32(arsc, sub + 4)
            if st == 0x0201:  # type chunk
                tid = arsc[sub + 8]
                count = u32(arsc, sub + 12)
                entries_start = u32(arsc, sub + 16)
                for i in range(count):
                    off = u32(arsc, sub + sh + 4 * i)
                    if off == 0xFFFFFFFF: continue
                    e = sub + entries_start + off
                    flags = u16(arsc, e + 2)
                    key = pool_str(pos + key_strings, u32(arsc, e + 4))
                    if key == "Blue":
                        assert flags & 0x0001, "style entry not complex"
                        parent = u32(arsc, e + 8)
                        n = u32(arsc, e + 12)
                        items = []
                        for k in range(n):
                            m = e + 16 + 12 * k
                            items.append((u32(arsc, m), arsc[m + 7],
                                          u32(arsc, m + 8)))
                        style = ((pkg_id << 24) | (tid << 16) | i,
                                 parent, items)
            sub += ss
    pos += size
assert style, "style/Blue entry missing"
style_id, parent, items = style
assert parent == 0x01030238, hex(parent)  # Theme.Material.Light.DarkActionBar
ids = [i[0] for i in items]
assert ids == sorted(ids), "style items not ascending by attr id"
# colorButtonNormal, colorPrimary, colorPrimaryDark (R$attr ids)
assert ids == [0x0101042b, 0x01010433, 0x01010434], [hex(i) for i in ids]
assert all(t == 0x1c for _, t, _ in items), "item type not ARGB8"
assert all(v == 0xFF2196F3 for _, _, v in items), [hex(v) for _, _, v in items]
# Manifest: android:theme (attr id 0x01010000) TYPE_REFERENCE
# to the style id.
assert u16(man, 0) == 0x0003, "axml magic"
found = []
pos = u16(man, 2)
res_ids = []
while pos + 8 <= len(man):
    typ, size = u16(man, pos), u32(man, pos + 4)
    if typ == 0x0180:  # resource map
        res_ids = [u32(man, pos + 8 + 4 * i)
                   for i in range((size - 8) // 4)]
    if typ == 0x0102:  # start element
        attr_start = u16(man, pos + 24)
        attr_count = u16(man, pos + 28)
        for i in range(attr_count):
            a = pos + 16 + attr_start + 20 * i
            name_idx = u32(man, a + 4)
            if name_idx < len(res_ids) and res_ids[name_idx] == 0x01010000:
                found.append((man[a + 15], u32(man, a + 16)))
    pos += size
assert (0x01, style_id) in found, f"manifest theme ref {found} != style {hex(style_id)}"
print("style/Blue id", hex(style_id), "parent", hex(parent),
      "items", [(hex(i), hex(v)) for i, _, v in items])
PYEOF
# The 主题资源 variable holds the style id: the symbolic global
# must be filled with 0x7f030000 in the packaged .so (.data word,
# little-endian), not left 0 or a string pointer.
python3 - "$WORK/theme.apk" <<'PYEOF2'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
assert struct.pack("<I", 0x7F030000) in so, "style id global not filled in .so"
print("style id 0x7f030000 present in libtpl.so")
PYEOF2
pass "@主题配置.* style resource + manifest theme reference (independent parse)"

cat > "$WORK/theme-undeclared.t" <<'EOF'
@禁止创建对象
@常量类型(整数)
@需求值类型(文本)
@值输出规则("@android/theme")
类 主题资源
结束 类
类 未声明演示
	变量 某主题 : 主题资源 = "NoSuchTheme"
结束 类
EOF
if "$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.themefix2 --label themefix2 --so-name tpl \
    "$WORK/theme-undeclared.t" -o "$WORK/theme-undeclared.apk" \
    > "$WORK/theme-undeclared.out" 2>&1; then
    fail "undeclared 主题资源 reference must fail closed"
fi
grep -q "NoSuchTheme.*no @主题配置 declares" "$WORK/theme-undeclared.out" \
    || { cat "$WORK/theme-undeclared.out"; fail "undeclared theme error names theme"; }
pass "undeclared 主题资源 reference fails closed by name"

# --- 2b. @布局配置 long-text table ---------------------------------
cat > "$WORK/layout.t" <<'EOF'
类 弹性布局
	变量 方向 : 文本
	属性写 布局方向(值 : 文本)
		方向 = 值
	结束 属性
结束 类
类 按钮
	变量 文本内容 : 文本
	属性写 内容(值 : 文本)
		文本内容 = 值
	结束 属性
结束 类
类 启动页
	@布局配置([[根布局=真,布局方向="横向"]])
	变量 弹性布局1 : 弹性布局
	@布局配置([[父布局=弹性布局1,内容="测试"]])
	变量 按钮1 : 按钮
结束 类
EOF
"$ASTER" lower-t "$WORK/layout.t" > "$WORK/layout.out" 2>&1 \
    || { cat "$WORK/layout.out"; fail "layout lower-t"; }
grep -Eq "layouts=[1-9]" "$WORK/layout.out" \
    || { cat "$WORK/layout.out"; fail "layout records present"; }
pass "@布局配置 long-text table lowers to layout records"

# --- 3. TDRSender synthesised true implementation -------------------
cat > "$WORK/tdr.t" <<'EOF'
类 调试演示
	@静态
	@导入Java("tdr.util.TDRSender")
	方法 发送(信息 : 对象)
	结束 方法
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.tdrfix --label tdrfix --so-name tpl \
    "$WORK/tdr.t" -o "$WORK/tdr.apk" > "$WORK/tdr.out" 2>&1 \
    || { cat "$WORK/tdr.out"; fail "TDRSender synthesised build"; }
grep -q "tdr.util.TDRSender synthesised" "$WORK/tdr.out" \
    || { cat "$WORK/tdr.out"; fail "TDRSender synthesis logged"; }
if grep -q "placeholder trap java-import tdr.util.TDRSender" \
        "$WORK/tdr.out"; then
    fail "TDRSender must not register a placeholder trap"
fi
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.tdrfix --label tdrfix --so-name tpl \
    "$WORK/tdr.t" -o "$WORK/tdr.apk" > "$WORK/tdr-ph.out" 2>&1 \
    || { cat "$WORK/tdr-ph.out"; fail "TDRSender placeholder-switch build"; }
grep -q "tdr.util.TDRSender synthesised" "$WORK/tdr-ph.out" \
    || { cat "$WORK/tdr-ph.out"; fail "TDRSender synthesis logged (placeholder switch)"; }
pass "TDRSender synthesised true implementation, no placeholder trap"

# --- 4. 对象 slot crossing (device crash 2026-12-13) ----------------
# new_default/old_md device SIGSEGV: art DecodeGlobal <-
# CallStaticVoidMethodA <- p7_leaf_1943+664, the
# 安卓环境.弹出提示 leaf (Landroid/content/Context;
# Ljava/lang/Object;Z)V. The template passes a string literal
# to 内容: 对象; the native 文本 char* was packed raw into the
# Object jvalue slot. Fix: 对象/变体型 slots hold jobjects;
# 文本/scalar -> 对象 converts in t_lowering convertValue
# (bootstrap JNI helpers), 对象 -> 文本/scalar converts back,
# and the leaf pack resolves a peer native half upcast to
# 对象. Host assertion (independent of the emitter): the
# packaged .so, both carriers, exports the conversion helpers
# and still carries the exact leaf descriptor; the pre-fix
# binary's .so has the descriptor but no conversion helpers
# (old-fail below), which is the crash shape.
cat > "$WORK/object-slot.t" <<'EOF'
@导入Java("android.content.Context")
@指代类("android.content.Context")
@禁止创建对象
类 演示环境
	方法 弹出提示(内容 : 对象, 长时显示 : 逻辑型 = 假)
		code android.widget.Toast.makeText(#this, String.valueOf(#内容), #长时显示 ? 1 : 0).show();
	结束 方法
结束 类
类 启动演示
	变量 环境 : 演示环境
	事件 启动演示:创建完毕()
		环境.弹出提示([[你好，结绳！]])
		变量 标记 : 对象 = [[tag-text]]
		变量 回读 : 文本 = 标记
		变量 数字标记 : 对象 = 42
		变量 数字回读 : 整数 = 数字标记
		变量 逻辑标记 : 对象 = 真
		变量 逻辑回读 : 逻辑型 = 逻辑标记
		变量 小数标记 : 对象 = 1.5
		变量 小数回读 : 小数 = 小数标记
		环境.弹出提示(回读)
		环境.弹出提示(123)
		环境.弹出提示(真)
		接收字节集(标记)
	结束 事件
	方法 接收字节集(数据 : 字节[])
	结束 方法
结束 类
EOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.objectslot --label objectslot \
        --so-name tpl "$WORK/object-slot.t" \
        -o "$WORK/object-slot-$carrier.apk" \
        > "$WORK/object-slot-$carrier.out" 2>&1 \
        || { cat "$WORK/object-slot-$carrier.out"; \
             fail "object-slot build-t-apk $carrier"; }
    "$ASTER" verify-t-apk "$WORK/object-slot-$carrier.apk" \
        > "$WORK/object-slot-$carrier-verify.out" 2>&1 \
        || { cat "$WORK/object-slot-$carrier-verify.out"; \
             fail "object-slot verify-t-apk $carrier"; }
    grep -q "^PASS verify-t-apk" \
        "$WORK/object-slot-$carrier-verify.out" \
        || fail "object-slot verify PASS line $carrier"
    python3 - "$WORK/object-slot-$carrier.apk" <<'PYEOF3'
import re, struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
# Exact crash-shape leaf descriptor must be present.
assert b"(Landroid/content/Context;Ljava/lang/Object;Z)V" in so, \
    "toast leaf descriptor missing"
# Conversion helpers must be linked: deep-gc hides internal
# symbols from .dynsym and strips .symtab, so the helpers' log
# strings are the host-visible evidence the conversion call
# sites were emitted and kept (a pruned helper takes its
# strings with it).
for name in (b"p7 text-to-object: no JNIEnv",
             b"p7 object-to-text: unnoted value",
             b"p7 box-int: no JNIEnv",
             b"p7 box-float: no JNIEnv",
             b"p7 unbox-int: no JNIEnv",
             b"p7 unbox-float: no JNIEnv"):
    assert name in so, name
print("object-slot helpers present in libtpl.so")
PYEOF3
    pass "object-slot conversion helpers linked ($carrier)"
done


# --- 5. Context receiver (device crash round 2) ---------------------
# Fixture mirrors the template shape: entry class deriving from
# a Context proxy （演示环境） through an Activity proxy
# （演示窗口）, 申请权限-shaped leaf first (its NPE was swallowed
# on device), then 弹出提示 with a 文本 literal; plus the same
# Context acquisition forms: Context-typed argument （本对象
# passed as 环境）, component 取安卓环境() (peer context field),
# and 取全局环境() result used as receiver. Host assertion
# (independent of the emitter): the packaged .so, both
# carriers, carries the exact leaf descriptors and real BL
# call sites to p7_proxy_receiver / p7_seed_context_field
# (ELF symtab + AArch64 BL scan in Python); the pre-fix
# binary's .so has the descriptors but no such helper or call
# site -- the raw native-pointer pack that decoded to a null
# Context on device (old-fail under ASTER_OLD_CTX below).
cat > "$WORK/context-receiver.t" <<'EOF'
@导入Java("android.content.Context")
@指代类("android.content.Context")
@禁止创建对象
类 演示环境
	方法 弹出提示(内容 : 对象, 长时显示 : 逻辑型 = 假)
		code android.widget.Toast.makeText(#this, String.valueOf(#内容), #长时显示 ? 1 : 0).show();
	结束 方法
	方法 取全局环境() : 演示环境
		code return #this.getApplicationContext();
	结束 方法
结束 类
@导入Java("android.app.Activity")
@指代类("android.app.Activity")
@禁止创建对象
类 演示窗口 : 演示环境
	方法 申请演示权限(请求码 : 整数 = 1)
		@code
		try { #this.requestPermissions(new String[0], #请求码); } catch (Exception e) { e.printStackTrace(); }
		@end
	结束 方法
	方法 以环境弹出(环境 : 演示环境, 内容 : 对象)
		code android.widget.Toast.makeText(#环境, String.valueOf(#内容), 0).show();
	结束 方法
结束 类
类 演示组件
	@code
	protected android.content.Context context;
	@end
	方法 取安卓环境() : 演示环境
		code return context;
	结束 方法
结束 类
类 启动演示 : 演示窗口
	事件 启动演示:创建完毕()
		申请演示权限()
		弹出提示([[你好，结绳！]])
		以环境弹出(本对象, [[参数环境]])
		变量 组件 : 演示组件 = 创建 演示组件()
		组件.取安卓环境().弹出提示([[组件环境]])
		取全局环境().弹出提示([[全局环境]])
	结束 事件
结束 类
EOF
cat > "$WORK/check-context-so.py" <<'PYEOF5'
import struct, sys, zipfile
# usage: check-context-so.py <apk> <new|old>
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
mode = sys.argv[2]
for desc in (b"(Landroid/content/Context;Ljava/lang/Object;Z)V",
             b"(Landroid/app/Activity;I)V"):
    assert desc in so, desc
# ELF64 section/symbol parse (independent of the emitter).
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
    if sec[1] in (2, 11):  # SHT_SYMTAB / SHT_DYNSYM (stripped)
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
if mode == "new":
    assert b"p7 proxy receiver unresolved for " in so
    for name in ("p7_proxy_receiver", "p7_seed_context_field"):
        assert name in syms, name
        calls = bl_calls(syms[name])
        assert calls >= 1, (name, calls)
        print("%s: %d BL call site(s)" % (name, calls))
else:
    for name in ("p7_proxy_receiver", "p7_seed_context_field"):
        assert name not in syms, \
            "pre-fix .so unexpectedly has %s" % name
    print("old context-receiver crash shape confirmed")
PYEOF5
for carrier in activity native; do
    # --export-all: the call-site scan below names internal
    # symbols in .dynsym; deep-gc hides them by default, so this
    # fixture builds the inspection shape (same code, names kept).
    "$ASTER" build-t-apk --carrier $carrier --export-all \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.contextfix --label contextfix \
        --so-name tpl "$WORK/context-receiver.t" \
        -o "$WORK/context-receiver-$carrier.apk" \
        > "$WORK/context-receiver-$carrier.out" 2>&1 \
        || { cat "$WORK/context-receiver-$carrier.out"; \
             fail "context-receiver build-t-apk $carrier"; }
    "$ASTER" verify-t-apk "$WORK/context-receiver-$carrier.apk" \
        > "$WORK/context-receiver-$carrier-verify.out" 2>&1 \
        || { cat "$WORK/context-receiver-$carrier-verify.out"; \
             fail "context-receiver verify-t-apk $carrier"; }
    grep -q "^PASS verify-t-apk" \
        "$WORK/context-receiver-$carrier-verify.out" \
        || fail "context-receiver verify PASS line $carrier"
    python3 "$WORK/check-context-so.py" \
        "$WORK/context-receiver-$carrier.apk" new \
        || fail "context-receiver .so call sites $carrier"
    pass "context receiver resolution linked ($carrier)"
done

# --- 6. IsInstanceOf probe gate (device crash round 3) --------------
# Same context-receiver fixture (entry native half self reaches
# p7_proxy_receiver, whose round-2 form probed that native
# pointer with IsInstanceOf and faulted on device). Host
# assertion (independent ELF parse): new .so, both carriers,
# defines p7_is_known_ref/p7_note_known_ref with real BL call
# sites, p7_is_instance_of itself calls p7_is_known_ref (the
# gate is inside the probe, not at one call site), and the
# fail-closed log strings are present; the pre-round-3
# binary's .so has p7_is_instance_of but neither registry
# helper -- the unguarded-probe crash shape (old-fail under
# ASTER_OLD_ISINST below).
cat > "$WORK/check-isinst-so.py" <<'PYEOF6'
import struct, sys, zipfile
# usage: check-isinst-so.py <apk> <new|old>
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
mode = sys.argv[2]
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
    if sec[1] in (2, 11):  # SHT_SYMTAB / SHT_DYNSYM (stripped)
        strsec = secs[sec[5]]
        for j in range(sec[4] // sec[6]):
            off = sec[3] + j * sec[6]
            nm = struct.unpack_from("<I", so, off)[0]
            shndx = struct.unpack_from("<H", so, off + 6)[0]
            val, size = struct.unpack_from("<QQ", so, off + 8)
            if nm and shndx:
                start = strsec[3] + nm
                end = so.index(b"\0", start)
                syms[so[start:end].decode()] = (val, size)
assert text is not None
def bl_targets(lo, hi):
    out = []
    for k in range(0, text[4] - 3, 4):
        at = text[2] + k
        if not (lo <= at < hi):
            continue
        w = struct.unpack_from("<I", so, text[3] + k)[0]
        if w & 0xFC000000 == 0x94000000:
            imm = w & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            out.append(at + imm * 4)
    return out
assert "p7_is_instance_of" in syms
if mode == "new":
    for name in ("p7_is_known_ref", "p7_note_known_ref"):
        assert name in syms, name
        calls = bl_targets(text[2], text[2] + text[4]).count(syms[name][0])
        assert calls >= 1, (name, calls)
        print("%s: %d BL call site(s)" % (name, calls))
    lo, size = syms["p7_is_instance_of"]
    assert syms["p7_is_known_ref"][0] in bl_targets(lo, lo + size), \
        "p7_is_instance_of does not gate on p7_is_known_ref"
    print("p7_is_instance_of gates on p7_is_known_ref")
    for msg in (b"p7 is-instance-of: class not found for ",):
        assert msg in so, msg
    print("fail-closed log strings present")
else:
    for name in ("p7_is_known_ref", "p7_note_known_ref"):
        assert name not in syms, \
            "pre-round-3 .so unexpectedly has %s" % name
    print("old unguarded IsInstanceOf probe shape confirmed")
PYEOF6
for carrier in activity native; do
    python3 "$WORK/check-isinst-so.py" \
        "$WORK/context-receiver-$carrier.apk" new \
        || fail "isinstance probe gate $carrier"
    pass "IsInstanceOf probe gated on known-ref registry ($carrier)"
done

# --- 7. 对象[] array crossing (14 [Ljava/lang/Object; leaves) ------
# FIX-LOG deviation: leaves taking 对象[] （反射 执行/创建实例,
# 文本.格式化, 设置扩展2, 数组操作, 调试输出2, ...) packed the
# native heap array (16-byte header + element slots) raw into
# the [Ljava/lang/Object; jvalue -- the template-crash shape
# (ART DecodeGlobal on the array body) whenever such a leaf is
# reached. Fix: descriptor-typed crossings convert both ways
# (leaf pack NewObjectArray + per-element noted-jobject check,
# leaf return GetObjectArrayElement into a fresh native array,
# element writes copy back after a non-throwing leaf call;
# Java->native forwarding/accessor/event parameter and return
# likewise), and 对象[] <-> 对象 slot conversion in
# t_lowering convertValue covers the arraycopy shape
# （复制数组 源数组: 对象). Only known-ref values are probed
# (round-3 rule); an unnoted value must carry the native array
# header magic or the conversion fails closed with a log.
# Host assertion (independent ELF parse): new .so, both
# carriers, carries the exact array descriptors and real BL
# call sites to the three conversion helpers; the pre-fix
# binary's .so has the descriptors but no helper -- the raw
# native-array pack (old-fail under ASTER_OLD_OBJARRAY below).
cat > "$WORK/object-array.t" <<'EOF'
@导入Java("android.content.Context")
@指代类("android.content.Context")
@禁止创建对象
类 演示环境
	方法 弹出提示(内容 : 对象, 长时显示 : 逻辑型 = 假)
		code android.widget.Toast.makeText(#this, String.valueOf(#内容), #长时显示 ? 1 : 0).show();
	结束 方法
结束 类
类 演示数组
	方法 格式化演示(格式 : 文本, 参数 : 对象[]) : 文本
		code return String.format(#格式, #参数);
	结束 方法
	方法 取参数() : 对象[]
		code return new Object[] { "甲", Integer.valueOf(42) };
	结束 方法
	方法 写入演示(目标 : 对象[])
		code #目标[0] = "已写入";
	结束 方法
	方法 复制演示(源 : 对象, 目标 : 对象)
		code System.arraycopy(#源, 0, #目标, 0, 1);
	结束 方法
结束 类
类 启动演示
	变量 环境 : 演示环境
	事件 启动演示:创建完毕()
		变量 演示 : 演示数组 = 创建 演示数组()
		变量 参数 : 对象[2]
		参数[0] = [[你好]]
		参数[1] = 42
		变量 结果 : 文本 = 演示.格式化演示([[%s-%d]], 参数)
		变量 返回数组 : 对象[] = 演示.取参数()
		变量 第一 : 文本 = 返回数组[0]
		演示.写入演示(参数)
		变量 写回 : 文本 = 参数[0]
		变量 盒子 : 对象 = 参数
		变量 还原 : 对象[] = 盒子
		演示.复制演示(参数, 还原)
		变量 复制后 : 文本 = 还原[0]
		环境.弹出提示(结果 + [[/]] + 第一 + [[/]] + 写回 + [[/]] + 复制后, 真)
	结束 事件
结束 类
EOF
cat > "$WORK/check-objarray-so.py" <<'PYEOF7'
import struct, sys, zipfile
# usage: check-objarray-so.py <apk> <new|old>
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
mode = sys.argv[2]
for desc in (b"(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;",
             b"()[Ljava/lang/Object;",
             b"([Ljava/lang/Object;)V"):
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
helpers = ("p7_object_array_to_java",
           "p7_object_array_from_java",
           "p7_object_array_copy_back")
if mode == "new":
    for name in helpers:
        assert name in syms, name
        calls = bl_calls(syms[name])
        assert calls >= 1, (name, calls)
        print("%s: %d BL call site(s)" % (name, calls))
    for msg in (b"p7 object-array-to-java: element is not a noted jobject",
                b"p7 object-array-from-java: noted value is not a Java Object[]"):
        assert msg in so, msg
    print("object-array fail-closed log strings present")
else:
    for name in helpers:
        assert name not in syms, \
            "pre-fix .so unexpectedly has %s" % name
    print("old object-array raw-pack crash shape confirmed")
PYEOF7
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier --export-all \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.objectarray --label objectarray \
        --so-name tpl "$WORK/object-array.t" \
        -o "$WORK/object-array-$carrier.apk" \
        > "$WORK/object-array-$carrier.out" 2>&1 \
        || { cat "$WORK/object-array-$carrier.out"; \
             fail "object-array build-t-apk $carrier"; }
    "$ASTER" verify-t-apk "$WORK/object-array-$carrier.apk" \
        > "$WORK/object-array-$carrier-verify.out" 2>&1 \
        || { cat "$WORK/object-array-$carrier-verify.out"; \
             fail "object-array verify-t-apk $carrier"; }
    grep -q "^PASS verify-t-apk" \
        "$WORK/object-array-$carrier-verify.out" \
        || fail "object-array verify PASS line $carrier"
    python3 "$WORK/check-objarray-so.py" \
        "$WORK/object-array-$carrier.apk" new \
        || fail "object-array .so call sites $carrier"
    pass "object-array conversion linked ($carrier)"
done

# --- 8. known-ref registry exactness (fake-JNI event run) ----------
# Runs the section-7 event from the built .so under qemu with
# ART-encoded reference values (tools/fake-jni-object-array.c).
# GLOBAL_BASE=0 / 512 are the settings where the old
# direct-mapped registry evicted a live element ref and the
# event segfaulted on 还原[0] before the Toast.
if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 && \
   [ -x /usr/bin/qemu-aarch64 ] && \
   [ -e /usr/aarch64-linux-gnu/lib/libc.so.6 ]; then
    mkdir -p "$WORK/fakejni-stubs"
    cat > "$WORK/fakejni-logstub.c" <<'EOF'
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
        -o "$WORK/fakejni-stubs/liblog.so" "$WORK/fakejni-logstub.c"
    ln -sf /usr/aarch64-linux-gnu/lib/libc.so.6 \
        "$WORK/fakejni-stubs/libc.so"
    ln -sf /usr/aarch64-linux-gnu/lib/libdl.so.2 \
        "$WORK/fakejni-stubs/libdl.so"
    aarch64-linux-gnu-gcc -O1 -Wall -Wextra \
        -o "$WORK/fake-jni-object-array" \
        "$REPO/tools/fake-jni-object-array.c" -ldl
    for carrier in activity native; do
        python3 - "$WORK/object-array-$carrier.apk" \
            "$WORK/object-array-$carrier.so" <<'PYEOF8'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
open(sys.argv[2], "wb").write(z.read("lib/arm64-v8a/libtpl.so"))
PYEOF8
        for cfg in "GLOBAL_BASE=0" "GLOBAL_BASE=512" \
                   "GLOBAL_BASE=1000" "GLOBAL_BASE=37 PRE_NOTES=57" \
                   "GLOBAL_BASE=1000 PRE_NOTES=400"; do
            if ! env $cfg /usr/bin/qemu-aarch64 \
                    -L /usr/aarch64-linux-gnu \
                    -E LD_LIBRARY_PATH="$WORK/fakejni-stubs" \
                    "$WORK/fake-jni-object-array" \
                    "$WORK/object-array-$carrier.so" \
                    > "$WORK/fakejni-$carrier.out" 2>&1; then
                cat "$WORK/fakejni-$carrier.out"
                fail "fake-jni object-array event $carrier $cfg"
            fi
            grep -q "PASS: toast exact" \
                "$WORK/fakejni-$carrier.out" \
                || { cat "$WORK/fakejni-$carrier.out"; \
                     fail "fake-jni toast text $carrier $cfg"; }
        done
        pass "known-ref registry exact: object-array Toast under ART ref encoding ($carrier)"
    done
else
    echo "SKIP: fake-jni object-array run (aarch64 gcc/qemu/sysroot missing)"
fi

# --- 9. defined classes carry <init>()V (holder ctor root) -------
cat > "$WORK/check-init-dex.py" <<'PYEOF10'
import struct, sys, zipfile
# Independent DEX parse (DEX format spec): every defined class
# must carry a <init>()V direct method. The pre-fix joint
# member-gc pruned the static holder's constructor (only its
# static Toast leaf was rooted), leaving a defined class with
# no instance-initialization method at all.
z = zipfile.ZipFile(sys.argv[1])
dex = z.read("classes.dex")
def u32(o): return struct.unpack_from("<I", dex, o)[0]
def uleb(o):
    r = 0; s = 0
    while True:
        b = dex[o]; o += 1
        r |= (b & 0x7f) << s
        if not (b & 0x80): return r, o
        s += 7
string_ids_off = u32(60)
type_ids_off = u32(68)
proto_ids_off = u32(76)
method_ids_off = u32(92)
class_defs_size, class_defs_off = u32(96), u32(100)
def string_at(idx):
    off = u32(string_ids_off + 4 * idx)
    _utf16_len, p = uleb(off)
    end = dex.index(b"\0", p)
    return dex[p:end].decode("utf-8", "replace")
def type_at(idx):
    return string_at(u32(type_ids_off + 4 * idx))
def proto_at(idx):
    o = proto_ids_off + 12 * idx
    return_type = type_at(u32(o + 4))
    params_off = u32(o + 8)
    params = []
    if params_off:
        size = u32(params_off)
        for i in range(size):
            tidx = struct.unpack_from(
                "<H", dex, params_off + 4 + 2 * i)[0]
            params.append(type_at(tidx))
    return "(" + "".join(params) + ")" + return_type
def method_at(idx):
    o = method_ids_off + 8 * idx
    class_idx, proto_idx = struct.unpack_from("<HH", dex, o)
    name_idx = u32(o + 4)
    return type_at(class_idx), string_at(name_idx), proto_at(proto_idx)
missing = []
for ci in range(class_defs_size):
    o = class_defs_off + 32 * ci
    cls = type_at(u32(o))
    class_data_off = u32(o + 24)
    methods = []
    if class_data_off:
        p = class_data_off
        static_fields, p = uleb(p)
        instance_fields, p = uleb(p)
        direct_methods, p = uleb(p)
        virtual_methods, p = uleb(p)
        for _ in range(static_fields + instance_fields):
            _idx_diff, p = uleb(p); _access, p = uleb(p)
        idx = 0
        for _ in range(direct_methods):
            diff, p = uleb(p); idx += diff
            _access, p = uleb(p); _code, p = uleb(p)
            methods.append(method_at(idx))
        idx = 0
        for _ in range(virtual_methods):
            diff, p = uleb(p); idx += diff
            _access, p = uleb(p); _code, p = uleb(p)
            methods.append(method_at(idx))
    names = [(name, desc) for _cls, name, desc in methods]
    print(cls, names)
    if ("<init>", "()V") not in names:
        missing.append(cls)
assert not missing, \
    "defined class(es) without <init>()V: %s" % missing
print("all defined classes carry <init>()V")
PYEOF10
for carrier in activity native; do
    python3 "$WORK/check-init-dex.py" \
        "$WORK/object-array-$carrier.apk" \
        > "$WORK/check-init-$carrier.out" 2>&1 \
        || { cat "$WORK/check-init-$carrier.out"; \
             fail "defined-class <init> $carrier"; }
    grep -q "all defined classes carry <init>()V" \
        "$WORK/check-init-$carrier.out" \
        || { cat "$WORK/check-init-$carrier.out"; \
             fail "defined-class <init> PASS line $carrier"; }
    pass "every defined class carries <init>()V ($carrier)"
done

# --- old-fail ---------------------------------------------------------
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --so "$WORK/await-void.t" \
        -o "$WORK/await-old.so" > "$WORK/await-old.out" 2>&1; then
        fail "old binary must fail await-void"
    fi
    grep -q "__aster_cn_await_result.*expected ptr" "$WORK/await-old.out" \
        || { cat "$WORK/await-old.out"; fail "old await error shape"; }
    if "$ASTER_OLD" lower-t "$WORK/theme.t" > "$WORK/theme-old.out" 2>&1; then
        fail "old binary must fail @主题配置.*"
    fi
    grep -q "unknown annotation @主题配置.主题类型" "$WORK/theme-old.out" \
        || { cat "$WORK/theme-old.out"; fail "old theme error shape"; }
    if "$ASTER_OLD" lower-t "$WORK/layout.t" > "$WORK/layout-old.out" 2>&1; then
        fail "old binary must fail @布局配置"
    fi
    grep -q "unknown annotation @布局配置" "$WORK/layout-old.out" \
        || { cat "$WORK/layout-old.out"; fail "old layout error shape"; }
    # Object-slot crash shape: the pre-fix binary builds the
    # crash-shape fixture (the crash is at runtime) but its
    # .so, both carriers, has the toast leaf descriptor and
    # none of the conversion helpers -- the raw char* pack
    # that segfaulted in DecodeGlobal on device. (The full
    # fixture's 对象 -> 整数 read-back does not even
    # typecheck pre-fix: expected i32, got ptr.)
    cat > "$WORK/object-slot-old.t" <<'EOF'
@导入Java("android.content.Context")
@指代类("android.content.Context")
@禁止创建对象
类 演示环境
	方法 弹出提示(内容 : 对象, 长时显示 : 逻辑型 = 假)
		code android.widget.Toast.makeText(#this, String.valueOf(#内容), #长时显示 ? 1 : 0).show();
	结束 方法
结束 类
类 启动演示
	变量 环境 : 演示环境
	方法 创建完毕()
		环境.弹出提示([[你好，结绳！]])
		环境.弹出提示(123)
	结束 方法
结束 类
EOF
    for carrier in activity native; do
        if ! "$ASTER_OLD" build-t-apk --carrier $carrier \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.objectslot --label objectslot \
            --so-name tpl "$WORK/object-slot-old.t" \
            -o "$WORK/object-slot-old-$carrier.apk" \
            > "$WORK/object-slot-old-$carrier.out" 2>&1; then
            # Older still: 对象 -> 整数 read-back does not even
            # typecheck pre-fix (expected i32, got ptr).
            grep -q "type mismatch initializing '数字回读'" \
                "$WORK/object-slot-old-$carrier.out" \
                || { cat "$WORK/object-slot-old-$carrier.out"; \
                     fail "old object-slot build $carrier"; }
            echo "old object-slot build fails sema ($carrier)"
            continue
        fi
        python3 - "$WORK/object-slot-old-$carrier.apk" <<'PYEOF4'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libtpl.so")
assert b"(Landroid/content/Context;Ljava/lang/Object;Z)V" in so, \
    "old toast leaf descriptor missing"
for name in (b"p7 text-to-object: no JNIEnv",
             b"p7 box-int: no JNIEnv"):
    assert name not in so, \
        "pre-fix .so unexpectedly has %s" % name
print("old object-slot crash shape confirmed")
PYEOF4
    done
    pass "old-fail: await ptr slot / @主题配置.* / @布局配置 / object-slot raw pack on pre-fix binary"
fi

# --- old-fail: Context receiver (pre-round-2 binary) ----------------
if [ -n "${ASTER_OLD_CTX:-}" ]; then
    for carrier in activity native; do
        "$ASTER_OLD_CTX" build-t-apk --carrier $carrier \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.contextfix --label contextfix \
            --so-name tpl "$WORK/context-receiver.t" \
            -o "$WORK/context-receiver-old-$carrier.apk" \
            > "$WORK/context-receiver-old-$carrier.out" 2>&1 \
            || { cat "$WORK/context-receiver-old-$carrier.out"; \
                 fail "old context-receiver build $carrier"; }
        python3 "$WORK/check-context-so.py" \
            "$WORK/context-receiver-old-$carrier.apk" old \
            || fail "old context-receiver crash shape $carrier"
    done
    pass "old-fail: context receiver raw native-pointer pack on pre-fix binary (both carriers)"
fi
# --- old-fail: IsInstanceOf probe (pre-round-3 binary) --------------
if [ -n "${ASTER_OLD_ISINST:-}" ]; then
    for carrier in activity native; do
        "$ASTER_OLD_ISINST" build-t-apk --carrier $carrier \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.contextfix --label contextfix \
            --so-name tpl "$WORK/context-receiver.t" \
            -o "$WORK/context-receiver-isinstold-$carrier.apk" \
            > "$WORK/context-receiver-isinstold-$carrier.out" 2>&1 \
            || { cat "$WORK/context-receiver-isinstold-$carrier.out"; \
                 fail "old isinst context-receiver build $carrier"; }
        python3 "$WORK/check-isinst-so.py" \
            "$WORK/context-receiver-isinstold-$carrier.apk" old \
            || fail "old isinst crash shape $carrier"
    done
    pass "old-fail: unguarded IsInstanceOf probe of native half on pre-round-3 binary (both carriers)"
fi
# --- old-fail: object-array crossing (pre-fix binary) ---------------
if [ -n "${ASTER_OLD_OBJARRAY:-}" ]; then
    for carrier in activity native; do
        "$ASTER_OLD_OBJARRAY" build-t-apk --carrier $carrier \
            --export-all --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.objectarray --label objectarray \
            --so-name tpl "$WORK/object-array.t" \
            -o "$WORK/object-array-old-$carrier.apk" \
            > "$WORK/object-array-old-$carrier.out" 2>&1 \
            || { cat "$WORK/object-array-old-$carrier.out"; \
                 fail "old object-array build $carrier"; }
        python3 "$WORK/check-objarray-so.py" \
            "$WORK/object-array-old-$carrier.apk" old \
            || fail "old object-array crash shape $carrier"
    done
    pass "old-fail: object-array raw native-array pack on pre-fix binary (both carriers)"
fi
# --- old-fail: known-ref registry (pre-fix binary) ------------------
if [ -n "${ASTER_OLD_KNOWNREF:-}" ]; then
    "$ASTER_OLD_KNOWNREF" build-t-apk --carrier activity \
        --export-all --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.objectarray --label objectarray \
        --so-name tpl "$WORK/object-array.t" \
        -o "$WORK/object-array-knownref-old.apk" \
        > "$WORK/object-array-knownref-old.out" 2>&1 \
        || { cat "$WORK/object-array-knownref-old.out"; \
             fail "old known-ref build"; }
    if [ -x "$WORK/fake-jni-object-array" ]; then
        python3 - "$WORK/object-array-knownref-old.apk" \
            "$WORK/object-array-knownref-old.so" <<'PYEOF9'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
open(sys.argv[2], "wb").write(z.read("lib/arm64-v8a/libtpl.so"))
PYEOF9
        if env GLOBAL_BASE=0 /usr/bin/qemu-aarch64 \
                -L /usr/aarch64-linux-gnu \
                -E LD_LIBRARY_PATH="$WORK/fakejni-stubs" \
                "$WORK/fake-jni-object-array" \
                "$WORK/object-array-knownref-old.so" \
                > "$WORK/fakejni-knownref-old.out" 2>&1; then
            cat "$WORK/fakejni-knownref-old.out"
            fail "old known-ref registry must fail the object-array event at GLOBAL_BASE=0"
        fi
        if grep -q "PASS: toast exact" \
                "$WORK/fakejni-knownref-old.out"; then
            cat "$WORK/fakejni-knownref-old.out"
            fail "old known-ref registry unexpectedly shows the Toast"
        fi
        pass "old-fail: direct-mapped known-ref registry loses the object-array Toast (pre-fix binary)"
    else
        echo "SKIP: old known-ref fake-jni run (harness not built)"
    fi
fi

# --- old-fail: holder <init> root (pre-fix binary) --------------------
if [ -n "${ASTER_OLD_OBJARRAY2:-}" ]; then
    for carrier in activity native; do
        "$ASTER_OLD_OBJARRAY2" build-t-apk --carrier $carrier \
            --export-all --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.objectarray --label objectarray \
            --so-name tpl "$WORK/object-array.t" \
            -o "$WORK/object-array-initold-$carrier.apk" \
            > "$WORK/object-array-initold-$carrier.out" 2>&1 \
            || { cat "$WORK/object-array-initold-$carrier.out"; \
                 fail "old holder-init build $carrier"; }
        if python3 "$WORK/check-init-dex.py" \
                "$WORK/object-array-initold-$carrier.apk" \
                > "$WORK/check-init-old-$carrier.out" 2>&1; then
            cat "$WORK/check-init-old-$carrier.out"
            fail "old holder class must lack <init>()V ($carrier)"
        fi
        grep -q "without <init>()V" \
            "$WORK/check-init-old-$carrier.out" \
            || { cat "$WORK/check-init-old-$carrier.out"; \
                 fail "old holder-init failure shape $carrier"; }
    done
    pass "old-fail: static holder class has no <init>()V on pre-fix binary (both carriers)"
fi
echo "check-template-fix: ALL PASS"
