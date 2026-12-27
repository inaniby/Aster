#!/bin/sh
# Static @code constant trap (2026-12-27 audit, device140
# 位图配置恒空同病): a .t static field with no .t initializer
# whose only assignment is `#字段 = Java表达式;` inside a
# class-level @code `static {}` block reads as null/0/"" from
# .t forever -- the @code block only reaches the Java peer
# <clinit> (dropped entirely for @指代类), while .t reads go
# to the native global whose initial value comes solely from
# the .t initializer. 基本库 had 6 classes / 83 fields in this
# shape （语言环境13 位图配置6 绘制和形状12 图像缩放类型8
# 按键代码29 设备信息15); worst case 设备信息.安卓版本号恒 0
# made 申请所有权限()/申请文件管理权限() return before ever
# requesting. Fix: inline `= code Java表达式` initializers
# (runtimeInit writes the native global, 位图压缩格式形态)
# plus a fail-closed compiler diagnostic in registerClass.
# Old-fail: pre-fix tree has 6 static blocks / 83 assignments
# (grep leg fails); pre-fix binary (ASTER_OLD) accepts the
# trap fixture silently (diagnostic leg fails).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-static-code-const.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build aster first)" >&2
    exit 1
fi

# --- grep leg: the 83 fields are inline-initialized, no
# --- static block remains in the five definition files.
FILES="stdlib-t/Java/JVM_工具类.t stdlib-t/图像/安卓_图像类.t
stdlib-t/配置/安卓_设备信息.t stdlib-t/组件/安卓_图像类组件.t
stdlib-t/组件/安卓_可视化组件_用户事件.t"
inline=0
for f in $FILES; do
    if grep -q "static {" "$f"; then
        fail "$f still has a @code static block (old-fail)"
    fi
    n=$(grep -c "= code " "$f" || true)
    inline=$((inline + n))
done
# 83 converted + 5 pre-existing 位图压缩格式 in 安卓_图像类.t.
[ "$inline" -ge 88 ] \
    || fail "inline = code initializers $inline < 88 (old-fail)"
pass "grep: 5 files, no static block, $inline inline = code initializers"

# --- residual legs (2026-12-27 second device round, activity
# --- 77/83 + native 0/83 + setScaleType 0/8):
# --- (a) 位图配置/位图压缩格式 bare `Config.X` /
# --- `CompressFormat.X` resolved to the proxy holder peer
# --- (sget-object on P<hash>, NoSuchFieldError x6 on device);
# --- the fully-qualified android.graphics.Bitmap.Config.X
# --- form resolves to the real enum (绘制和形状 precedent).
# --- (b) 图片框.拉伸方式 assigned through the unresolved
# --- namespace path 结绳.安卓.图像缩放类型.X (TD-F-301
# --- placeholder -> null -> setScaleType(null) NPE x8, readback
# --- stuck at FIT_CENTER); same-file 图像缩放类型.X resolves.
# --- (c) p4_capture_activity flushed deferred inits before
# --- capturing the Activity global ref; on the native carrier
# --- register then failed for every peer (system-loader
# --- FindClass + no activity for the loader fallback).
# --- Old-fail: pre-fix tree matches all three greps / order.
if grep -q "= code Config\." stdlib-t/图像/安卓_图像类.t; then
    fail "bare Config. constant remains (holder sget shape, old-fail)"
fi
if grep -q "= code CompressFormat\." stdlib-t/图像/安卓_图像类.t; then
    fail "bare CompressFormat. constant remains (old-fail)"
fi
if grep -q "结绳\.安卓\.图像缩放类型\." \
    stdlib-t/组件/安卓_图像类组件.t; then
    fail "unresolved 结绳.安卓.图像缩放类型 path remains (old-fail)"
fi
python3 - <<'PYEOF' || fail "capture order: activity global ref must precede deferred flush (native 0/83 shape, old-fail)"
import pathlib, sys
src = pathlib.Path("src/aster.cpp").read_text()
i = src.index("fn p4_capture_activity")
body = src[i:i + 4000]
cap = body.index("g_p4_activity = global")
flush = body.index("p7_run_deferred_static_inits(env)")
sys.exit(0 if cap < flush else 1)
PYEOF
# --- (d) 申请文件管理权限 built its Settings data URI from
# --- #mem<安卓环境.取自身包名>(#this), which answered ""
# --- on device (START ... MANAGE_APP_ALL_FILES dat=package:
# --- with an empty package, 2026-12-27); #this is the
# --- Activity in the leaf, getPackageName() directly.
if grep -q "#mem<安卓环境.取自身包名>" stdlib-t/环境/安卓_窗口.t; then
    fail "#mem<安卓环境.取自身包名> remains (empty package URI shape, old-fail)"
fi
pass "residuals: fully-qualified Config, resolved scale path, capture-before-flush, package URI"

# --- diagnostic leg: trap fixture refused by name, safe
# --- shapes (pure-Java @code field, inline code const) pass.
cat > "$WORK/trap.t" <<'EOF'
包名 示例.静态常量陷阱
@导入Java("android.os.Build")
类 设备探针
    @静态
    常量 版本号: 整数?
    @code
    static {
        #版本号 = Build.VERSION.SDK_INT;
    }
    @end
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        如果 设备探针.版本号 < 23 则
            返回()
        结束 如果
    结束 事件
结束 类
EOF
if "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.statictrap --label statictrap \
    --so-name statictrap \
    "$WORK/trap.t" -o "$WORK/trap.apk" \
    > "$WORK/trap.out" 2>&1; then
    cat "$WORK/trap.out"
    fail "trap fixture built; diagnostic missing (old-fail)"
fi
grep -q "设备探针.版本号" "$WORK/trap.out" \
    || { cat "$WORK/trap.out"; fail "diagnostic does not name the field"; }
grep -q "行内初值" "$WORK/trap.out" \
    || { cat "$WORK/trap.out"; fail "diagnostic has no fix suggestion"; }
pass "diagnostic: trap refused, field named, fix suggested"

cat > "$WORK/safe.t" <<'EOF'
包名 示例.静态常量安全
@导入Java("android.os.Build")
类 设备探针
    @静态
    常量 版本号: 整数? = code Build.VERSION.SDK_INT
    @code
    private static int javaOnly;
    static {
        javaOnly = 42;
    }
    @end
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        如果 设备探针.版本号 < 23 则
            返回()
        结束 如果
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.staticsafe --label staticsafe \
    --so-name staticsafe \
    "$WORK/safe.t" -o "$WORK/safe.apk" \
    > "$WORK/safe.out" 2>&1 \
    || { cat "$WORK/safe.out"; fail "safe fixture refused"; }
mkdir -p "$WORK/unzip-safe"
unzip -o -q "$WORK/safe.apk" -d "$WORK/unzip-safe"
grep -aq "SDK_INT" "$WORK/unzip-safe/classes.dex" \
    || fail "safe APK DEX lacks SDK_INT field reference (glue dropped)"
pass "safe: inline = code const + pure-Java static field build, DEX has SDK_INT"

# --- behavior leg: real 基本库 files, NO --placeholder-
# --- externals. Probe reads 设备信息.安卓版本号 (permission
# --- gate) and 语言环境.中文; DEX must carry the Java field
# --- references the runtime initializer evaluates. Pre-fix
# --- stdlib+compiler produced neither and only built with
# --- placeholder traps returning zero/null.
cat > "$WORK/probe.t" <<'EOF'
包名 示例.静态常量探针
类 主窗口
    事件 主窗口:创建完毕()
        如果 设备信息.安卓版本号 < 23 则
            返回()
        结束 如果
        变量 环境 : 语言环境? = 语言环境.中文
        如果 环境 == 空 则
            返回()
        结束 如果
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.staticprobe --label staticprobe \
    --so-name staticprobe \
    "stdlib-t/配置/安卓_设备信息.t" \
    "stdlib-t/Java/JVM_工具类.t" \
    "$WORK/probe.t" -o "$WORK/probe.apk" \
    > "$WORK/probe.out" 2>&1 \
    || { cat "$WORK/probe.out"; fail "stdlib probe build"; }
mkdir -p "$WORK/unzip-probe"
unzip -o -q "$WORK/probe.apk" -d "$WORK/unzip-probe"
grep -aq "SDK_INT" "$WORK/unzip-probe/classes.dex" \
    || fail "probe DEX lacks SDK_INT (安卓版本号恒 0 shape)"
grep -aq "CHINESE" "$WORK/unzip-probe/classes.dex" \
    || fail "probe DEX lacks CHINESE （语言环境.中文恒 null shape)"
"$ASTER" verify-t-apk "$WORK/probe.apk" > "$WORK/verify.out" 2>&1 \
    || { cat "$WORK/verify.out"; fail "probe verify"; }
grep -q "^PASS verify-t-apk" "$WORK/verify.out" \
    || fail "probe verify PASS line missing"
pass "behavior: 基本库 probe DEX carries SDK_INT + CHINESE, verify PASS"

# --- deferred leg (2026-12-27 device round, 0/83): inline
# --- = code initializers reach JNI glue, but __aster_init
# --- runs from INIT_ARRAY at dlopen, before JNI_OnLoad/env
# --- capture, so the glue answered zero/null into the native
# --- global (`p7 leaf ...: no JNIEnv` x83 on device) even
# --- though the DEX carried SDK_INT/CHINESE. JNI-reaching
# --- owners must defer behind
# --- __aster_cn_run_deferred_static_inits, flushed by the
# --- bootstrap wrapper once env/vm are captured. Old-fail:
# --- the 5fcf960 binary groups them as load-time dispatchers
# --- (no deferred line, no runner in the mapping).
grep -q "deferred JNI init" "$WORK/probe.out" \
    || { cat "$WORK/probe.out"; fail "probe build has no deferred JNI init (load-time glue shape, old-fail)"; }
grep -aq "__aster_cn_run_deferred_static_inits" \
    "$WORK/probe.apk.mapping" \
    || fail "probe mapping lacks deferred runner"
grep -aq "p7_run_deferred_static_inits" \
    "$WORK/probe.apk.mapping" \
    || fail "probe mapping lacks bootstrap deferred wrapper"
pass "deferred: JNI static inits deferred behind runner, wrapper present"

if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.statictrap --label statictrap \
        --so-name statictrap \
        "$WORK/trap.t" -o "$WORK/trap-old.apk" \
        > "$WORK/trap-old.out" 2>&1; then
        pass "old binary: trap accepted silently (old-fail shape)"
    else
        # ASTER_OLD may be the 5fcf960 binary (diagnostic in,
        # deferral not yet): trap leg is the pre-fix shape
        # only, deferred leg below is its old-fail.
        echo "SKIP: old binary already refuses trap (diagnostic present)"
    fi
    # Deferred old-fail: the pre-deferral binary (5fcf960)
    # builds the same probe with load-time dispatchers only;
    # on device every glue call answered no-JNIEnv zero/null.
    "$ASTER_OLD" build-t-apk --carrier activity \
        --runtime-dir "$REPO/src/runtime" \
        --package com.example.staticprobe --label staticprobe \
        --so-name staticprobe \
        "stdlib-t/配置/安卓_设备信息.t" \
        "stdlib-t/Java/JVM_工具类.t" \
        "$WORK/probe.t" -o "$WORK/probe-old.apk" \
        > "$WORK/probe-old.out" 2>&1 \
        || { cat "$WORK/probe-old.out"; fail "old probe build"; }
    if grep -q "deferred JNI init" "$WORK/probe-old.out"; then
        fail "old binary defers JNI inits; not the old-fail shape"
    fi
    pass "old binary: JNI static inits load-time only (deferred old-fail shape)"
fi
# --- config leg: a 位图配置-shaped proxy constant must sget
# --- the real enum class, not the holder peer. DEX string
# --- pool carries Landroid/graphics/Bitmap$Config; only when
# --- the leaf references it (bare Config.X referenced the
# --- holder P<hash> instead, NoSuchFieldError on device).
cat > "$WORK/cfg.t" <<'EOF'
包名 示例.位图配置探针
@指代类("android.graphics.Bitmap.Config")
@导入Java("android.graphics.Bitmap.Config")
@禁止创建对象
类 配置探针
    @静态
    常量 ARGB_8888: 配置探针? = code android.graphics.Bitmap.Config.ARGB_8888
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        变量 配置 : 配置探针? = 配置探针.ARGB_8888
        如果 配置 == 空 则
            返回()
        结束 如果
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.staticcfg --label staticcfg \
    --so-name staticcfg \
    "$WORK/cfg.t" -o "$WORK/cfg.apk" \
    > "$WORK/cfg.out" 2>&1 \
    || { cat "$WORK/cfg.out"; fail "cfg fixture build"; }
mkdir -p "$WORK/unzip-cfg"
unzip -o -q "$WORK/cfg.apk" -d "$WORK/unzip-cfg"
# Independent DEX field_ids parse (DEX spec): the ARGB_8888
# field reference's owner must be the real enum class, not
# the proxy holder peer (descriptor alone is present either
# way; the holder sget was the device NoSuchFieldError).
python3 - "$WORK/unzip-cfg/classes.dex" <<'PYEOF' \
    || fail "cfg DEX ARGB_8888 field owner is not Bitmap\$Config (holder sget shape, old-fail)"
import struct, sys
d = open(sys.argv[1], "rb").read()
def u32(o): return struct.unpack_from("<I", d, o)[0]
def u16(o): return struct.unpack_from("<H", d, o)[0]
sids_size, sids_off = u32(56), u32(60)
tids_size, tids_off = u32(64), u32(68)
fids_size, fids_off = u32(80), u32(84)
def string(i):
    off = u32(sids_off + 4 * i)
    # uleb128 length, then MUTF-8 bytes
    while d[off] & 0x80: off += 1
    off += 1
    end = d.index(b"\0", off)
    return d[off:end].decode()
def type_desc(i): return string(u32(tids_off + 4 * i))
owners = []
for i in range(fids_size):
    o = fids_off + 8 * i
    cls, typ, name = u16(o), u16(o + 2), u32(o + 4)
    if string(name) == "ARGB_8888":
        owners.append(type_desc(cls))
print("ARGB_8888 field owners:", owners)
sys.exit(0 if owners == ["Landroid/graphics/Bitmap$Config;"] else 1)
PYEOF
pass "config: proxy constant field owner is real Bitmap\$Config"

echo "check-t-static-code-const: all PASS"
