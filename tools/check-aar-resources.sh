#!/bin/sh
# AAR resource merging (feature-aar-resources, S4-AT-49
# demand-triggered gap): a packaged AAR's res/**, assets/**
# and jni/** merge into the APK. Before this, classes.jar
# packaged for real but the resource payload dropped, so
# R$layout.x / @string/... from a library resolved to
# nothing on device.
# Fixture: a hand-built lib.aar (classes.jar with a Lib
# class sget-ing its own R fields, manifest meta-data
# @xml/lib_config + component label/theme references,
# layout/values/night/drawable/xml resources, an asset, a
# jni library, and one unreferenced string that must be
# pruned by reachability, dex-gc style).
# Assertions (independent Python ResTable/AXML/DEX parse,
# not the emitter's own tables):
#   1. build log names merged/kept/pruned counts;
#      verify-t-apk PASS (incl. arsc type/entry order and
#      bag map-key order); v1+v2+v3 signing present.
#   2. resources.arsc: type chunks ascend by type id, entry
#      offsets ascend, bag map keys ascend; string/color
#      (default + night config)/dimen/style/attr/array/
#      plurals/id/layout/xml entries present with typed
#      values; unreferenced string absent.
#   3. res/layout/main.xml + res/xml/lib_config.xml are
#      binary AXML; assets + jni entries packaged.
#   4. DEX carries generated com/example/lib/R$layout etc.
#      whose field values equal the arsc ids; manifest
#      meta-data android:resource is a TYPE_REFERENCE to
#      the xml/lib_config id.
#   5. Mutant: swapping two bag map keys in resources.arsc
#      makes verify-t-apk FAIL naming the map-key order.
#   6. Old-fail: with ASTER_OLD set (pre-merge binary) the
#      same fixture builds an APK with no res/layout entry,
#      no asset, and no generated R class.
# Env: ASTER, ASTER_OLD.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-aar-resources.XXXXXX")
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
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
        src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

# ---- fixture AAR -------------------------------------------------
python3 - "$WORK/lib.aar" <<'PYEOF'
import io, struct, sys, zipfile, zlib

def utf8(s):
    b = s.encode()
    return b"\x01" + struct.pack(">H", len(b)) + b
def cls(name):
    return b"\x07" + struct.pack(">H", name)
def nat(n, d):
    return b"\x0c" + struct.pack(">HH", n, d)
def fieldref(c, n):
    return b"\x09" + struct.pack(">HH", c, n)
def methodref(c, n):
    return b"\x0a" + struct.pack(">HH", c, n)

# com/example/lib/Lib with three static getters sget-ing R.
pool = [None]
def add(entry):
    pool.append(entry)
    return len(pool) - 1
lib_name = add(utf8("com/example/lib/Lib"))
lib_cls = add(cls(lib_name))
obj_name = add(utf8("java/lang/Object"))
obj_cls = add(cls(obj_name))
init_name = add(utf8("<init>"))
void_desc = add(utf8("()V"))
init_nat = add(nat(init_name, void_desc))
init_ref = add(methodref(obj_cls, init_nat))
code_attr = add(utf8("Code"))
methods = []
for meth, owner, field, desc in [
        ("layoutId", "com/example/lib/R$layout", "main", "I"),
        ("greetingId", "com/example/lib/R$string", "lib_greeting", "I"),
        ("styleable", "com/example/lib/R$styleable", "Widget", "[I"),
        ("styleId", "com/example/lib/R$style", "LibTheme_Child", "I")]:
    m_name = add(utf8(meth))
    m_desc = add(utf8("()" + desc))
    o_name = add(utf8(owner))
    o_cls = add(cls(o_name))
    f_name = add(utf8(field))
    f_desc = add(utf8(desc))
    f_nat = add(nat(f_name, f_desc))
    f_ref = add(fieldref(o_cls, f_nat))
    ret = 0xAC if desc == "I" else 0xB0
    code = bytes([0xB2, f_ref >> 8, f_ref & 0xFF, ret])
    methods.append((m_name, m_desc, code))
ctor_code = bytes([0x2A, 0xB7, init_ref >> 8, init_ref & 0xFF, 0xB1])
out = io.BytesIO()
out.write(struct.pack(">IHH", 0xCAFEBABE, 0, 52))
out.write(struct.pack(">H", len(pool)))
for entry in pool[1:]:
    out.write(entry)
out.write(struct.pack(">HHH", 0x0021, lib_cls, obj_cls))
out.write(struct.pack(">H", 0))          # interfaces
out.write(struct.pack(">H", 0))          # fields
out.write(struct.pack(">H", 1 + len(methods)))
def write_method(name, desc, code, access=0x0009):
    out.write(struct.pack(">HHHH", access, name, desc, 1))
    body = struct.pack(">HHI", 1, 0, len(code)) + code
    body += struct.pack(">HH", 0, 0)
    out.write(struct.pack(">HI", code_attr, len(body)) + body)
write_method(init_name, void_desc, ctor_code, 0x0001)
for name, desc, code in methods:
    write_method(name, desc, code)
out.write(struct.pack(">H", 0))          # attributes
lib_class = out.getvalue()

# com/example/lib/LibActivity extends android/app/Activity.
pool2 = [None]
def add2(entry):
    pool2.append(entry)
    return len(pool2) - 1
act_name = add2(utf8("com/example/lib/LibActivity"))
act_cls = add2(cls(act_name))
super_name = add2(utf8("android/app/Activity"))
super_cls = add2(cls(super_name))
init2_name = add2(utf8("<init>"))
void2_desc = add2(utf8("()V"))
init2_nat = add2(nat(init2_name, void2_desc))
init2_ref = add2(methodref(super_cls, init2_nat))
code2_attr = add2(utf8("Code"))
out2 = io.BytesIO()
out2.write(struct.pack(">IHH", 0xCAFEBABE, 0, 52))
out2.write(struct.pack(">H", len(pool2)))
for entry in pool2[1:]:
    out2.write(entry)
out2.write(struct.pack(">HHH", 0x0021, act_cls, super_cls))
out2.write(struct.pack(">HHH", 0, 0, 1))
ctor2 = bytes([0x2A, 0xB7, init2_ref >> 8, init2_ref & 0xFF, 0xB1])
body2 = struct.pack(">HHI", 1, 0, len(ctor2)) + ctor2
body2 += struct.pack(">HH", 0, 0)
out2.write(struct.pack(">HHHH", 0x0001, init2_name, void2_desc, 1))
out2.write(struct.pack(">HI", code2_attr, len(body2)) + body2)
out2.write(struct.pack(">H", 0))
activity_class = out2.getvalue()

jar_buf = io.BytesIO()
with zipfile.ZipFile(jar_buf, "w", zipfile.ZIP_DEFLATED) as jar:
    jar.writestr("com/example/lib/Lib.class", lib_class)
    jar.writestr("com/example/lib/LibActivity.class", activity_class)

def png():
    def chunk(tag, data):
        c = tag + data
        return (struct.pack(">I", len(data)) + c +
                struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF))
    raw = b"".join(b"\x00" + b"\xff\x00\x00\xff" * 4 for _ in range(4))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

manifest = """<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="com.example.lib">
  <application>
    <meta-data android:name="lib.config" android:resource="@xml/lib_config"/>
    <meta-data android:name="lib.count" android:resource="@integer/lib_count"/>
    <meta-data android:name="lib.flag" android:resource="@bool/lib_flag"/>
    <meta-data android:name="lib.arr" android:resource="@array/lib_arr"/>
    <meta-data android:name="lib.songs" android:resource="@plurals/lib_songs"/>
    <meta-data android:name="lib.icon" android:resource="@drawable/lib_icon"/>
    <meta-data android:name="lib.styled" android:resource="@string/lib_styled"/>
    <meta-data android:name="lib.child" android:resource="@style/LibTheme.Child"/>
    <activity android:name="com.example.lib.LibActivity"
        android:exported="false" android:label="@string/lib_greeting"
        android:theme="@style/LibTheme"/>
  </application>
</manifest>
"""
values = """<resources>
  <string name="lib_greeting">Hello from lib</string>
  <string name="lib_unused">never referenced</string>
  <string name="lib_styled">Share <b>bold</b> with <ns1:g id="app">%s</ns1:g>!</string>
  <color name="lib_primary">#336699</color>
  <dimen name="lib_pad">16dp</dimen>
  <integer name="lib_count">42</integer>
  <bool name="lib_flag">true</bool>
  <attr name="customColor" format="color"/>
  <attr name="libMode"><enum name="off" value="0"/><enum name="on" value="1"/></attr>
  <declare-styleable name="Widget">
    <attr name="customColor"/><attr name="android:text"/>
  </declare-styleable>
  <style name="LibTheme" parent="@android:style/Theme.Material">
    <item name="customColor">@color/lib_primary</item>
    <item name="android:windowBackground">@color/lib_primary</item>
    <item name="libMode">on</item>
  </style>
  <style name="LibTheme.Child" parent="LibTheme"><item name="android:textColor">@color/lib_primary</item></style>
  <string-array name="lib_arr"><item>one</item><item>@string/lib_greeting</item></string-array>
  <plurals name="lib_songs">
    <item quantity="one">one song</item>
    <item quantity="other">%d songs</item>
  </plurals>
</resources>
"""
night = """<resources><color name="lib_primary">#000000</color></resources>
"""
layout = """<LinearLayout xmlns:android="http://schemas.android.com/apk/res/android"
    xmlns:app="http://schemas.android.com/apk/res-auto"
    android:layout_width="match_parent" android:layout_height="wrap_content"
    app:customColor="@color/lib_primary">
  <TextView android:id="@+id/lib_title"
      android:layout_width="wrap_content" android:layout_height="wrap_content"
      android:text="@string/lib_greeting" android:padding="@dimen/lib_pad"/>
</LinearLayout>
"""
config = """<lib-config xmlns:android="http://schemas.android.com/apk/res/android"
    android:label="@string/lib_greeting"/>
"""
rtxt = """int array lib_arr 0x0
int attr customColor 0x0
int attr libMode 0x0
int color lib_primary 0x0
int dimen lib_pad 0x0
int drawable lib_icon 0x0
int id lib_title 0x0
int id off 0x0
int id on 0x0
int integer lib_count 0x0
int bool lib_flag 0x0
int layout main 0x0
int plurals lib_songs 0x0
int string lib_greeting 0x0
int string lib_styled 0x0
int string lib_unused 0x0
int style LibTheme 0x0
int style LibTheme.Child 0x0
int xml lib_config 0x0
int[] styleable Widget { 0x0, 0x0 }
int styleable Widget_customColor 0
int styleable Widget_android_text 1
"""
def elf_so():
    # Minimal real ELF64 AArch64 ET_DYN: PT_LOAD+PT_DYNAMIC,
    # .dynsym (null + defined foo), DT_HASH, section headers
    # incl. a named .shstrtab (bionic rejects e_shentsize=0
    # and e_shstrndx=0; f5ced72 verifier names the latter).
    # The verifier applies its full ELF checks to jni
    # libraries too.
    dynsym_off = 64 + 2 * 56
    strtab = b"\x00foo\x00"
    strtab_off = dynsym_off + 2 * 24
    hash_off = strtab_off + len(strtab)
    hash_off += (-hash_off) % 4
    dyn_off = hash_off + 16
    code_off = dyn_off + 6 * 16
    shstr = b"\x00.dynsym\x00.shstrtab\x00"
    shstr_off = code_off + 4
    shoff = shstr_off + len(shstr)
    shoff += (-shoff) % 8
    total = shoff + 3 * 64
    out = bytearray(total)
    out[0:4] = b"\x7fELF"
    out[4], out[5], out[6] = 2, 1, 1
    struct.pack_into("<HHIQQQIHHHHHH", out, 16, 3, 183, 1, 0,
                     64, shoff, 0, 64, 56, 2, 64, 3, 2)
    struct.pack_into("<IIQQQQQQ", out, 64, 1, 5, 0, 0, 0,
                     total, total, 0x1000)          # PT_LOAD
    struct.pack_into("<IIQQQQQQ", out, 64 + 56, 2, 4, dyn_off,
                     dyn_off, dyn_off, 6 * 16, 6 * 16, 8)
    struct.pack_into("<IBBHQQ", out, dynsym_off + 24, 1, 0x12,
                     0, 1, code_off, 4)              # foo
    out[strtab_off:strtab_off + len(strtab)] = strtab
    struct.pack_into("<IIII", out, hash_off, 1, 2, 1, 0)
    for i, (tag, val) in enumerate([
            (6, dynsym_off), (5, strtab_off), (10, len(strtab)),
            (11, 24), (4, hash_off), (0, 0)]):
        struct.pack_into("<qQ", out, dyn_off + 16 * i, tag, val)
    struct.pack_into("<I", out, code_off, 0xD65F03C0)  # ret
    out[shstr_off:shstr_off + len(shstr)] = shstr
    struct.pack_into("<IIQQQQIIQQ", out, shoff + 64, 1, 11, 2,
                     dynsym_off, dynsym_off, 48, 0, 1, 8, 24)
    struct.pack_into("<IIQQQQIIQQ", out, shoff + 128, 9, 3, 0,
                     shstr_off, shstr_off, len(shstr), 0, 0, 1, 0)
    return bytes(out)

with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as aar:
    aar.writestr("AndroidManifest.xml", manifest)
    aar.writestr("classes.jar", jar_buf.getvalue())
    aar.writestr("R.txt", rtxt)
    aar.writestr("res/values/values.xml", values)
    aar.writestr("res/values-night/values.xml", night)
    aar.writestr("res/layout/main.xml", layout)
    aar.writestr("res/xml/lib_config.xml", config)
    aar.writestr("res/drawable-hdpi/lib_icon.png", png())
    aar.writestr("assets/lib/data.txt", "asset-bytes\n")
    aar.writestr("jni/arm64-v8a/libfoo.so", elf_so())
PYEOF

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.资源探针
类 资源工具
    @静态
    方法 布局编号() : 整数
        code return com.example.lib.Lib.layoutId();
    结束 方法
    @静态
    方法 问候编号() : 整数
        code return com.example.lib.Lib.greetingId();
    结束 方法
    @静态
    方法 样式表() : 对象
        code return com.example.lib.Lib.styleable();
    结束 方法
    @静态
    方法 样式编号() : 整数
        code return com.example.lib.Lib.styleId();
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.资源探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 布局 : 整数 = 资源工具.布局编号()
        变量 问候 : 整数 = 资源工具.问候编号()
        变量 表 : 对象 = 资源工具.样式表()
        变量 样式 : 整数 = 资源工具.样式编号()
    结束 事件
结束 类
EOF

build_apk() { # build_apk <bin> <out.apk> <log>
    "$1" build-t-apk --carrier activity --no-cache \
        --dependency "$WORK/lib.aar" \
        --package com.example.aar_res_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1
}

build_apk "$ASTER" "$WORK/probe.apk" "$WORK/build.out" \
    || { cat "$WORK/build.out"; fail "build probe.apk"; }
cat "$WORK/build.out"
grep -q "aar resources: .* merged resource" "$WORK/build.out" \
    || fail "merge count not logged"
grep -q "aar resources: kept .* reachable resource" "$WORK/build.out" \
    || fail "kept/pruned count not logged"
grep -q "generated R class" "$WORK/build.out" \
    || fail "R class generation not logged"
pass "build logs merged/kept/pruned + R classes"

"$ASTER" verify-t-apk "$WORK/probe.apk" > "$WORK/verify.out" 2>&1 \
    || { cat "$WORK/verify.out"; fail "verify-t-apk probe.apk"; }
grep -q "PASS arsc type/entry id order" "$WORK/verify.out" \
    || { cat "$WORK/verify.out"; fail "arsc order check missing"; }
grep -q "PASS signing v1 entries" "$WORK/verify.out" \
    || fail "v1 signing missing"
grep -q "PASS signing block v2/v3 magic" "$WORK/verify.out" \
    || fail "v2/v3 signing missing"
pass "verify-t-apk PASS, arsc order + v1+v2+v3 signing"

python3 - "$WORK/probe.apk" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
for want in ["resources.arsc", "res/layout/main.xml",
             "res/xml/lib_config.xml", "assets/lib/data.txt",
             "lib/arm64-v8a/libfoo.so", "classes.dex"]:
    assert want in names, f"missing APK entry {want}: {names}"
assert z.read("assets/lib/data.txt") == b"asset-bytes\n"
for xml_entry in ["res/layout/main.xml", "res/xml/lib_config.xml",
                  "AndroidManifest.xml"]:
    data = z.read(xml_entry)
    assert data[:2] == b"\x03\x00", f"{xml_entry} is not binary AXML"

b = z.read("resources.arsc")
def u16(o): return struct.unpack_from("<H", b, o)[0]
def u32(o): return struct.unpack_from("<I", b, o)[0]
def pool_strings(off):
    count, start = u32(off + 8), u32(off + 20)
    out = []
    for i in range(count):
        at = off + start + u32(off + 28 + 4 * i)
        def rdlen(at):
            v = b[at]
            return (((v & 0x7F) << 8) | b[at + 1], at + 2) if v & 0x80 else (v, at + 1)
        _, at = rdlen(at)
        n, at = rdlen(at)
        out.append(b[at:at + n].decode())
    return out
assert u16(0) == 0x0002
pos = u16(2)
global_pool, entries = [], {}
type_ids = []
while pos + 8 <= len(b):
    typ, hs, sz = u16(pos), u16(pos + 2), u32(pos + 4)
    if typ == 0x0001 and not global_pool:
        global_pool = pool_strings(pos)
    elif typ == 0x0200:
        types = pool_strings(pos + u32(pos + 268))
        keys = pool_strings(pos + u32(pos + 276))
        sub = pos + u32(pos + 276)
        sub += u32(sub + 4)
        prev_tid = 0
        while sub + 8 <= pos + sz:
            st, sh, ss = u16(sub), u16(sub + 2), u32(sub + 4)
            if st in (0x0201, 0x0202):
                tid = b[sub + 8]
                assert tid >= prev_tid, "type chunks not ascending"
                prev_tid = tid
            if st == 0x0201:
                tid = b[sub + 8]
                type_ids.append(tid)
                cfg = b[sub + 20:sub + 20 + u32(sub + 20)]
                count, start = u32(sub + 12), u32(sub + 16)
                prev_off = -1
                for i in range(count):
                    off = u32(sub + sh + 4 * i)
                    if off == 0xFFFFFFFF:
                        continue
                    assert off > prev_off, "entry offsets not ascending"
                    prev_off = off
                    e = sub + start + off
                    flags, key = u16(e + 2), keys[u32(e + 4)]
                    rid = (0x7F << 24) | (tid << 16) | i
                    name = f"{types[tid - 1]}/{key}"
                    if flags & 1:
                        parent, n = u32(e + 8), u32(e + 12)
                        maps = []
                        for k in range(n):
                            m = e + 16 + 12 * k
                            maps.append((u32(m), b[m + 7], u32(m + 8)))
                        assert [m[0] for m in maps] == sorted(m[0] for m in maps), \
                            f"bag map keys not ascending in {name}"
                        entries.setdefault(name, []).append(
                            (cfg, rid, ("bag", parent, maps)))
                    else:
                        entries.setdefault(name, []).append(
                            (cfg, rid, (b[e + 11], u32(e + 12))))
            sub += ss
    pos += sz

def simple(name):
    assert name in entries, f"arsc missing {name}: {sorted(entries)}"
    return entries[name]
def string_value(name):
    cfg, rid, (vt, data) = simple(name)[0]
    assert vt == 0x03, f"{name} value type {vt:#x}"
    return global_pool[data], rid

value, greeting_id = string_value("string/lib_greeting")
assert value == "Hello from lib", value
assert "string/lib_unused" not in entries, "unreferenced string not pruned"
styled, _ = string_value("string/lib_styled")
assert styled == "Share bold with %s!", styled
# colour: default + night config variants
colors = simple("color/lib_primary")
assert len(colors) == 2, f"color variants {colors}"
datas = sorted(c[2][1] for c in colors)
assert datas == [0xFF000000, 0xFF336699], datas
assert any(c[0][29] & 0x20 for c in colors), "night config missing"
# dimen 16dp complex: mantissa 16, unit dp=1
_, _, (vt, data) = simple("dimen/lib_pad")[0]
assert vt == 0x05 and data & 0xFF == 0x01 and data >> 8 == 16, hex(data)
_, _, (vt, data) = simple("integer/lib_count")[0]
assert vt == 0x10 and data == 42
_, _, (vt, data) = simple("bool/lib_flag")[0]
assert vt == 0x12 and data == 0xFFFFFFFF
layout_path, layout_id = string_value("layout/main")
assert layout_path == "res/layout/main.xml"
xml_path, xml_id = string_value("xml/lib_config")
assert xml_path == "res/xml/lib_config.xml"
# style bag: parent Theme.Material, items reference colour + enum on
_, style_id, (kind, parent, maps) = simple("style/LibTheme")[0]
assert kind == "bag" and parent == 0x01030224, hex(parent)
assert len(maps) == 3, maps
# attr bag carries ATTR_TYPE format colour=0x10
_, attr_id, (kind, parent, maps) = simple("attr/customColor")[0]
assert maps[0][0] == 0x01000000 and maps[0][2] == 0x10, maps
# array + plurals bags
_, _, (kind, parent, maps) = simple("array/lib_arr")[0]
assert len(maps) == 2 and global_pool[maps[0][2]] == "one"
assert maps[1][1] == 0x01 and maps[1][2] == greeting_id
_, _, (kind, parent, maps) = simple("plurals/lib_songs")[0]
assert len(maps) == 2
assert "id/lib_title" in entries and "id/on" in entries

# DEX: generated R classes with field values == arsc ids.
dex = z.read("classes.dex")
def du32(o): return struct.unpack_from("<I", dex, o)[0]
def du16(o): return struct.unpack_from("<H", dex, o)[0]
def uleb(o):
    result = shift = 0
    while True:
        byte = dex[o]; o += 1
        result |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return result, o
        shift += 7
str_count, str_off = du32(56), du32(60)
strings = []
for i in range(str_count):
    at = du32(str_off + 4 * i)
    _, at = uleb(at)
    end = dex.index(b"\x00", at)
    strings.append(dex[at:end].decode("utf-8", "replace"))
type_count, type_off = du32(64), du32(68)
types = [strings[du32(type_off + 4 * i)] for i in range(type_count)]
field_count, field_off = du32(80), du32(84)
fields = []
for i in range(field_count):
    at = field_off + 8 * i
    fields.append((types[du16(at)], types[du16(at + 2)],
                   strings[du32(at + 4)]))
class_count, class_off = du32(96), du32(100)
r_fields = {}
for i in range(class_count):
    at = class_off + 32 * i
    cls = types[du32(at)]
    if "/R$" not in cls:
        continue
    data_off = du32(at + 24)
    if not data_off:
        continue
    p = data_off
    static_n, p = uleb(p)
    instance_n, p = uleb(p)
    direct_n, p = uleb(p)
    virtual_n, p = uleb(p)
    idx = 0
    for _ in range(static_n + instance_n):
        delta, p = uleb(p)
        idx += delta
        access, p = uleb(p)
        owner, ftype, fname = fields[idx]
        r_fields[(owner, fname)] = ftype
    # static values encoded array
    values_off = du32(at + 28)
    if values_off:
        p = values_off
        n, p = uleb(p)
        vals = []
        for _ in range(n):
            header = dex[p]; p += 1
            vtype, varg = header & 0x1F, header >> 5
            if vtype == 0x04:  # int
                raw = dex[p:p + varg + 1]; p += varg + 1
                vals.append(int.from_bytes(raw, "little", signed=True)
                            if raw[-1] & 0x80 else
                            int.from_bytes(raw, "little"))
            elif vtype == 0x1C:  # array
                inner, p = uleb(p)
                arr = []
                for _ in range(inner):
                    h2 = dex[p]; p += 1
                    t2, a2 = h2 & 0x1F, h2 >> 5
                    raw = dex[p:p + a2 + 1]; p += a2 + 1
                    arr.append(int.from_bytes(raw, "little"))
                vals.append(arr)
            else:
                p += varg + 1
                vals.append(None)
        # map back in field order for this class
        names = [f for (o, f) in r_fields if o == cls]
        # fields were collected in class_data order; static
        # fields come first in that order.
        static_names = names[:static_n]
        for fname, val in zip(static_names, vals):
            r_fields[(cls, fname)] = val
assert r_fields.get(("Lcom/example/lib/R$layout;", "main")) == layout_id, \
    r_fields
assert r_fields.get(("Lcom/example/lib/R$string;", "lib_greeting")) == greeting_id
# Styleable int[] initialises in <clinit> (javac shape):
# collect its const operands in order.
styleable = None
for i in range(class_count):
    at = class_off + 32 * i
    if types[du32(at)] != "Lcom/example/lib/R$styleable;":
        continue
    p = du32(at + 24)
    static_n, p = uleb(p); instance_n, p = uleb(p)
    direct_n, p = uleb(p); virtual_n, p = uleb(p)
    for _ in range(static_n + instance_n):
        _, p = uleb(p); _, p = uleb(p)
    for _ in range(direct_n + virtual_n):
        _, p = uleb(p); _, p = uleb(p); code_off, p = uleb(p)
        if not code_off:
            continue
        insns_size = du32(code_off + 12)
        consts = []
        for u in range(insns_size):
            unit = du16(code_off + 16 + 2 * u)
            if unit == 0x0114:  # const v1, #id
                consts.append(du32(code_off + 16 + 2 * (u + 1)))
        if consts:
            styleable = consts
assert styleable and styleable[0] == attr_id, styleable
assert styleable[1] != 0, "android:text attr id missing in styleable"
# dotted style name -> underscored R field, id == arsc id
_, child_id, _ = simple("style/LibTheme.Child")[0]
assert r_fields.get(("Lcom/example/lib/R$style;", "LibTheme_Child")) == child_id, r_fields

# Manifest meta-data android:resource -> TYPE_REFERENCE xml id.
man = z.read("AndroidManifest.xml")
assert struct.pack("<I", xml_id) in man, "manifest does not reference xml id"
print("independent arsc/axml/dex parse OK; layout id", hex(layout_id))
PYEOF
pass "independent arsc/axml/dex assertions"

# Mutant: swap two bag map keys -> verifier must name it.
python3 - "$WORK/probe.apk" "$WORK/mutant.apk" <<'PYEOF'
import struct, sys, zipfile
src = zipfile.ZipFile(sys.argv[1])
arsc = bytearray(src.read("resources.arsc"))
def u16(o): return struct.unpack_from("<H", arsc, o)[0]
def u32(o): return struct.unpack_from("<I", arsc, o)[0]
# Find the first complex entry with >=2 maps and swap keys.
pos = u16(2)
done = False
while pos + 8 <= len(arsc) and not done:
    typ, hs, sz = u16(pos), u16(pos + 2), u32(pos + 4)
    if typ == 0x0200:
        sub = pos + u32(pos + 276)
        sub += u32(sub + 4)
        while sub + 8 <= pos + sz and not done:
            st, sh, ss = u16(sub), u16(sub + 2), u32(sub + 4)
            if st == 0x0201:
                count, start = u32(sub + 12), u32(sub + 16)
                for i in range(count):
                    off = u32(sub + sh + 4 * i)
                    if off == 0xFFFFFFFF:
                        continue
                    e = sub + start + off
                    if u16(e + 2) & 1 and u32(e + 12) >= 2:
                        k0 = bytes(arsc[e + 16:e + 20])
                        k1 = bytes(arsc[e + 28:e + 32])
                        if k0 != k1:
                            arsc[e + 16:e + 20] = k1
                            arsc[e + 28:e + 32] = k0
                            done = True
                            break
            sub += ss
    pos += sz
assert done, "no bag entry to mutate"
with zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_STORED) as out:
    for item in src.infolist():
        data = bytes(arsc) if item.filename == "resources.arsc" \
            else src.read(item.filename)
        out.writestr(item.filename, data)
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant.apk" > "$WORK/mutant.out" 2>&1; then
    fail "verifier accepted out-of-order bag map keys"
fi
grep -q "bag map keys must ascend" "$WORK/mutant.out" \
    || { cat "$WORK/mutant.out"; fail "mutant not named"; }
pass "mutant bag map-key order FAIL named"

if [ -n "${ASTER_OLD:-}" ]; then
    if ! build_apk "$ASTER_OLD" "$WORK/old.apk" "$WORK/old.out"; then
        # Pre-merge binary cannot even resolve the library
        # label reference: that failure is the old-fail.
        grep -q "lib_greeting" "$WORK/old.out" \
            || { cat "$WORK/old.out"; fail "old binary build"; }
        pass "old binary: library resource unresolved (old-fail)"
        echo "check-aar-resources: all PASS"
        exit 0
    fi
    python3 - "$WORK/old.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
assert "res/layout/main.xml" not in names, names
assert "assets/lib/data.txt" not in names, names
dex = z.read("classes.dex") if "classes.dex" in names else b""
assert b"Lcom/example/lib/R$layout;" not in dex
print("old package lacks layout/asset/R class (old-fail shape)")
PYEOF
    pass "old binary: no merged resources (old-fail)"
fi

echo "check-aar-resources: all PASS"
