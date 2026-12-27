#!/bin/sh
# P6 check, fourth segment: stdlib migration batch 3 (25 files).
#   1. Frontend/lowering fixtures (examples/p6-batch3/):
#      subscribe-target (订阅事件 <变量>, tiecode
#      SubscribeEventTree.vars), subscribe-unknown (loud note),
#      return-empty (返回()), untyped-param-default (渲染类型=0),
#      property-upcast (基类属性写经子类接收者),
#      unresolved-null-arg (加载布局(索引, 空)), bare-generic
#      (裸泛型按默认值具化), int-to-object (@组件配置 宽度=-1
#      落到 属性写 宽度(对象)). With ASTER_OLD set (pre-segment
#      binary) the parse/lowering fixtures must FAIL there.
#   2. Migrated 25 files verbatim vs upstream, parse PASS 25/25;
#      lowering PASS for the 20 program files, AN-2 refusal for
#      4, 等待-non-task refusal for 安卓_图像类组件 (registered,
#      not in the program). 依赖库/21 archives + extra_java/16 +
#      extra_xml/1 verbatim vs upstream when present.
#   3. Program-level build: 62 files one program (42 previous +
#      batch-3 20; 16 AN-2/AN-9 + 1 await-blocked files excluded),
#      counts asserted, ELF/qemu + .so with explicit
#      --placeholder-externals; without it fail-closed.
#   4. Demo4 dual-carrier APKs build + verify-t-apk PASS, hashes
#      printed. --dependency recyclerview is explicit because its
#      @外部依赖库 declaration lives in the AN-2-excluded
#      高级列表框.t; extra_java classes register as placeholder
#      traps (S4-M-5 jar/aar form still required for dex).
#      Device result is NOT claimed here.
#   5. 79-file total: parse PASS=79 (upstream present only).
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary for regression legs).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p6-batch3.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then
    echo "FAIL: qemu-aarch64 missing at $QEMU (never use the broken" >&2
    echo "~/workspace/cross/usr/bin/qemu-aarch64 stub)" >&2
    exit 1
fi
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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== batch-3 fixtures (old-fail/new-pass when ASTER_OLD set) =="
for name in subscribe-target subscribe-unknown return-empty \
        untyped-param-default property-upcast unresolved-null-arg \
        bare-generic int-to-object; do
    f="examples/p6-batch3/$name.t"
    "$ASTER" diagnose-t "$f" >/dev/null 2>&1 \
        || fail "fixture $name does not parse"
    echo "PASS fixture $name parse"
done
if [ -n "${ASTER_OLD:-}" ]; then
    for name in subscribe-target subscribe-unknown; do
        if "$ASTER_OLD" diagnose-t "examples/p6-batch3/$name.t" \
                >/dev/null 2>&1; then
            fail "fixture $name unexpectedly parses on old binary"
        fi
    done
    for name in return-empty untyped-param-default property-upcast \
            bare-generic; do
        if "$ASTER_OLD" build-t "examples/p6-batch3/$name.t" \
                -o "$WORK/old-$name" >"$WORK/old-$name.log" 2>&1; then
            fail "fixture $name unexpectedly builds on old binary"
        fi
    done
    if "$ASTER_OLD" build-t --placeholder-externals \
            examples/p6-batch3/unresolved-null-arg.t \
            -o "$WORK/old-null" >"$WORK/old-null.log" 2>&1; then
        fail "unresolved-null-arg unexpectedly builds on old binary"
    fi
    pass "fixtures old-fail on pre-segment binary"
fi
for name in return-empty untyped-param-default property-upcast \
        bare-generic; do
    "$ASTER" build-t "examples/p6-batch3/$name.t" \
        -o "$WORK/$name" >"$WORK/$name.log" 2>&1 \
        || { cat "$WORK/$name.log" >&2; fail "fixture $name build"; }
    if grep -q "placeholder trap" "$WORK/$name.log"; then
        fail "fixture $name still placeholder traps"
    fi
    "$QEMU" "$WORK/$name" || fail "fixture $name qemu"
    echo "PASS fixture $name build+qemu (no traps)"
done
"$ASTER" build-t --placeholder-externals \
    examples/p6-batch3/subscribe-target.t \
    -o "$WORK/subscribe" >"$WORK/subscribe.log" 2>&1 \
    || { cat "$WORK/subscribe.log" >&2; fail "subscribe-target build"; }
# P7e: event registry is defined by lowering, so subscribe
# builds naked with no placeholder trap and qemu runs it.
traps=$(grep -c "placeholder trap" "$WORK/subscribe.log" || true)
[ "$traps" -eq 0 ] || fail "subscribe-target traps $traps != 0"
"$QEMU" "$WORK/subscribe" || fail "subscribe-target qemu"
"$ASTER" build-t examples/p6-batch3/subscribe-target.t \
        -o "$WORK/subscribe-naked" >"$WORK/subscribe-naked.log" 2>&1 \
    || { cat "$WORK/subscribe-naked.log" >&2; fail "subscribe-target naked build"; }
"$ASTER" lower-t --dump examples/p6-batch3/subscribe-unknown.t \
    >"$WORK/sub-unknown.dump" 2>&1 || fail "subscribe-unknown lower"
grep -q "note 订阅事件 不存在的对象" "$WORK/sub-unknown.dump" \
    || fail "subscribe-unknown note missing"
"$ASTER" build-t --placeholder-externals \
    examples/p6-batch3/unresolved-null-arg.t \
    -o "$WORK/null-arg" >"$WORK/null-arg.log" 2>&1 \
    || { cat "$WORK/null-arg.log" >&2; fail "unresolved-null-arg build"; }
"$QEMU" "$WORK/null-arg" || fail "unresolved-null-arg qemu"
"$ASTER" build-t --placeholder-externals \
    examples/p6-batch3/int-to-object.t \
    -o "$WORK/int-to-object" >"$WORK/int-to-object.log" 2>&1 \
    || { cat "$WORK/int-to-object.log" >&2; fail "int-to-object build"; }
"$QEMU" "$WORK/int-to-object" || fail "int-to-object qemu"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --placeholder-externals \
            examples/p6-batch3/int-to-object.t \
            -o "$WORK/old-i2o" >"$WORK/old-i2o.log" 2>&1; then
        fail "int-to-object unexpectedly builds on old binary"
    fi
fi
pass "batch-3 fixtures"

BATCH3_25="AndroidX/AndroidX_布局.t AndroidX/AndroidX_窗口.t
AndroidX/AndroidX_组件.t AndroidX/Google_弹性布局.t AndroidX/高级列表框.t
AndroidX/高级列表框_分割装饰线.t AndroidX/高级列表框_布局管理器.t Java/JVM_文件IO.t
UI样式/安卓_文本样式.t 工具类/安卓_APP崩溃处理.t 工具类/安卓_无障碍.t 工具类/安卓_网络相关.t 环境/安卓_传感器.t
环境/安卓_服务.t 环境/安卓_系统组件.t 组件/安卓_列表框类组件.t 组件/安卓_可视化组件.t 组件/安卓_可视化组件_布局.t
组件/安卓_可视化组件_用户事件.t 组件/安卓_图像类组件.t 组件/安卓_对话框.t 组件/安卓_悬浮窗.t 组件/安卓_按钮类组件.t
组件/安卓_画板.t 组件/安卓_进度条类组件.t"
PROGRAM20="AndroidX/AndroidX_布局.t AndroidX/AndroidX_窗口.t
AndroidX/AndroidX_组件.t AndroidX/Google_弹性布局.t AndroidX/高级列表框_分割装饰线.t
AndroidX/高级列表框_布局管理器.t UI样式/安卓_文本样式.t 工具类/安卓_APP崩溃处理.t 工具类/安卓_无障碍.t
环境/安卓_传感器.t 环境/安卓_服务.t 组件/安卓_列表框类组件.t 组件/安卓_可视化组件.t 组件/安卓_可视化组件_布局.t
组件/安卓_可视化组件_用户事件.t 组件/安卓_对话框.t 组件/安卓_悬浮窗.t 组件/安卓_按钮类组件.t 组件/安卓_画板.t
组件/安卓_进度条类组件.t"
AN4="AndroidX/高级列表框.t Java/JVM_文件IO.t 工具类/安卓_网络相关.t
环境/安卓_系统组件.t"
LIB="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库/源代码"
echo "== migrated 25 files verbatim + parse =="
for rel in $BATCH3_25; do
    "$ASTER" diagnose-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "migrated $rel does not parse"
    # 2026-12-27 static-@code const fix deliberately diverges
    # from upstream in 2 of these files (inline = code
    # initializers). See tools/check-t-static-code-const.sh.
    case "$rel" in
    组件/安卓_可视化组件_用户事件.t|组件/安卓_图像类组件.t) ;;
    *)
        if [ -d "$LIB" ]; then
            cmp -s "stdlib-t/$rel" "$LIB/$rel" \
                || fail "stdlib-t/$rel differs from upstream"
        fi
        ;;
    esac
done
pass "25 files parse PASS, 23 byte-identical to upstream, 2 named static-const divergence"
if [ -d "$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库" ]; then
    UP="$HOME/workspace/tiecode-compiler-public/stdlibs/安卓基本库"
    for f in $(cd 依赖库 && find . -type f); do
        cmp -s "依赖库/$f" "$UP/依赖库/$f" \
            || fail "依赖库/$f differs from upstream"
    done
    diff -r extra_java "$UP/extra_java" >/dev/null \
        || fail "extra_java differs from upstream"
    diff -r extra_xml "$UP/extra_xml" >/dev/null \
        || fail "extra_xml differs from upstream"
    pass "依赖库/extra_java/extra_xml verbatim vs upstream"
fi

echo "== lowering: program 20 PASS, AN-2 3 pass-through + network lowers (P7f) =="
# P6 fifth segment: AN-2 pass-through registration; 3 of the 4
# lower now. 工具类/安卓_网络相关.t lowers since P7f
# (await-sync wrapper; check-p7f 79/79).
for rel in $PROGRAM20; do
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "lowering $rel"
done
for rel in $AN4; do
    if [ "$rel" = "工具类/安卓_网络相关.t" ]; then
        # P7f: the await-sync wrapper landed; the file lowers
        # (16 等待 synchronous calls wrapped, check-p7f).
        "$ASTER" lower-t "stdlib-t/$rel" >"$WORK/an.out" 2>&1 \
            || { cat "$WORK/an.out" >&2; fail "安卓_网络相关 lowering (P7f await-sync)"; }
        grep -q "^PASS " "$WORK/an.out" \
            || fail "安卓_网络相关 lowering PASS line missing"
        continue
    fi
    "$ASTER" lower-t "stdlib-t/$rel" >/dev/null 2>&1 \
        || fail "AN-2 pass-through lowering $rel"
done
if "$ASTER" lower-t "stdlib-t/组件/安卓_图像类组件.t" \
        >"$WORK/await.out" 2>&1; then
    fail "安卓_图像类组件 single-file unexpectedly lowers (cross-file type now resolves?)"
fi
grep -q "字节集" "$WORK/await.out" \
    || fail "安卓_图像类组件 refusal changed: $(cat "$WORK/await.out")"
pass "lowering 20 PASS + 3 AN-2 pass-through + network lowers (P7f) + image single-file refusal registered"

PROGRAM62="stdlib-t/AndroidX/AndroidX_常用常量定义.t
stdlib-t/AndroidX/安卓_MD主题类型.t stdlib-t/配置/安卓_清单配置常量.t
stdlib-t/Java/JVM_字符串相关.t stdlib-t/UI样式/安卓_组件样式.t
stdlib-t/工具类/安卓_ROOT操作.t stdlib-t/工具类/安卓_像素单位转换.t
stdlib-t/工具类/安卓_存储卡操作.t stdlib-t/工具类/安卓_颜色操作.t stdlib-t/数据存储/安卓_数据库.t
stdlib-t/环境/安卓_资源.t stdlib-t/组件/安卓_可视化组件属性基础类.t stdlib-t/工具类/安卓_APK操作.t
stdlib-t/Java/JVM_ZIP文件.t stdlib-t/Java/JVM_基本数据结构.t
stdlib-t/Java/JVM_多线程数据结构.t stdlib-t/工具类/安卓_系统操作工具.t
stdlib-t/组件/安卓_可视化组件_动画.t stdlib-t/数据存储/结绳_加解密工具.t
stdlib-t/Java/JVM_定时器.t stdlib-t/Java/JVM_工具类.t
stdlib-t/Java/JVM_控制台相关.t stdlib-t/图像/安卓_图像类.t stdlib-t/工具类/安卓_图片操作.t
stdlib-t/工具类/结绳_数学工具.t stdlib-t/工具类/结绳_文件操作.t stdlib-t/工具类/结绳_类型数据互转.t
stdlib-t/工具类/结绳_编码操作.t stdlib-t/数据存储/安卓_私有目录数据.t stdlib-t/数据存储/结绳_JSON.t
stdlib-t/数据存储/结绳_Properties.t stdlib-t/数据存储/结绳_XML.t
stdlib-t/环境/安卓_Wifi管理.t stdlib-t/环境/安卓_广播接收器.t stdlib-t/环境/安卓_应用.t
stdlib-t/环境/安卓_通知栏.t stdlib-t/组件/安卓_TTS.t stdlib-t/组件/安卓_提示框.t
stdlib-t/组件/安卓_文本框类组件.t stdlib-t/组件/安卓_浏览框组件.t stdlib-t/组件/安卓_窗口组件基础类.t
stdlib-t/配置/安卓_设备信息.t stdlib-t/AndroidX/AndroidX_布局.t
stdlib-t/AndroidX/AndroidX_窗口.t stdlib-t/AndroidX/AndroidX_组件.t
stdlib-t/AndroidX/Google_弹性布局.t stdlib-t/AndroidX/高级列表框_分割装饰线.t
stdlib-t/AndroidX/高级列表框_布局管理器.t stdlib-t/UI样式/安卓_文本样式.t
stdlib-t/工具类/安卓_APP崩溃处理.t stdlib-t/工具类/安卓_无障碍.t stdlib-t/环境/安卓_传感器.t
stdlib-t/环境/安卓_服务.t stdlib-t/组件/安卓_列表框类组件.t stdlib-t/组件/安卓_可视化组件.t
stdlib-t/组件/安卓_可视化组件_布局.t stdlib-t/组件/安卓_可视化组件_用户事件.t
stdlib-t/组件/安卓_对话框.t stdlib-t/组件/安卓_悬浮窗.t stdlib-t/组件/安卓_按钮类组件.t
stdlib-t/组件/安卓_画板.t stdlib-t/组件/安卓_进度条类组件.t"
echo "== program-level lowering (62 files, one program) =="
# shellcheck disable=SC2086
"$ASTER" lower-t --program --dump $PROGRAM62 > "$WORK/program.out" 2>&1 \
    || { cat "$WORK/program.out" >&2; fail "lower-t --program 62"; }
head -1 "$WORK/program.out"
grep -q "files=62 classes=260 structs=281 functions=6155 methods=2205 external=2431 code-placeholder-external=135 unresolved-external=71 runtime-primitive-external=1 other-external=0 globals=1095 strings=400 code-blocks=2184 events=111 layouts=0 bindings=3449 resolved-annotation-constants=34 notes=514" "$WORK/program.out" \
    || fail "program counts changed"
members=$(grep -c "^binding binding:code-member" "$WORK/program.out" || true)
echo "binding:code-member records: $members"
[ "$members" -eq 574 ] || fail "code-member count $members != 574"
pass "program-level lowering 62 files"

echo "== program ELF/qemu + .so (explicit placeholder traps) =="
# shellcheck disable=SC2086
if "$ASTER" build-t $PROGRAM62 -o "$WORK/program-elf" \
        >"$WORK/elf-naked.log" 2>&1; then
    fail "ELF without --placeholder-externals unexpectedly linked"
fi
# shellcheck disable=SC2086
"$ASTER" build-t --placeholder-externals $PROGRAM62 \
    -o "$WORK/program-elf" >"$WORK/elf.log" 2>&1 \
    || { cat "$WORK/elf.log" >&2; fail "program ELF build"; }
traps=$(grep -c "placeholder trap" "$WORK/elf.log" || true)
echo "placeholder traps registered: $traps"
[ "$traps" -eq 2431 ] || fail "trap count $traps != 2431"
"$QEMU" "$WORK/program-elf" || fail "program ELF qemu"
# shellcheck disable=SC2086
"$ASTER" build-t --so --placeholder-externals $PROGRAM62 \
    -o "$WORK/program.so" >"$WORK/so.log" 2>&1 \
    || { cat "$WORK/so.log" >&2; fail "program .so build"; }
pass "program ELF run + .so link"

echo "== demo4 dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    # shellcheck disable=SC2086
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p6demo4 --label P6标准库演示四 \
        --so-name p6demo4 --placeholder-externals \
        --dependency 依赖库/androidx/recyclerview-1.2.1.aar \
        examples/p6-stdlib-demo4/main.t $PROGRAM62 \
        -o "$WORK/p6-demo4-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo4 $carrier build"; }
    grep -q "extra-java compiled" "$WORK/apk-$carrier.log" \
        || fail "demo4 $carrier extra-java not compiled (P7g)"
    # @安卓资源.XML must be packaged for real: symbolic
    # @xml/accessibility_config resolves to a TYPE_REFERENCE id
    # and res/xml/accessibility_config.xml is in the APK (the
    # string-typed form was rejected by the device installer).
    # R6 (2026-12-14): demo4 never uses 简易无障碍， so the
    # declared-class accessibility service + its config
    # resource prune together (permissions untouched);
    # check-gc-sections section 10 covers the used-kept leg.
    grep -q "declared-class component .*SimpleAccessibilityService.* pruned" "$WORK/apk-$carrier.log" \
        || fail "demo4 $carrier unused accessibility service not pruned"
    if unzip -l "$WORK/p6-demo4-$carrier.apk" | grep -q "res/xml/accessibility_config.xml"; then
        fail "demo4 $carrier pruned res/xml entry still packaged"
    fi
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/p6-demo4-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo4 $carrier verify"; }
    grep -qi "PASS" "$WORK/verify-$carrier.out" \
        || fail "demo4 $carrier verify no PASS"
    grep -q "PASS axml\[AndroidManifest.xml\] meta-data value/resource" \
        "$WORK/verify-$carrier.out" \
        || fail "demo4 $carrier meta-data check missing"
    grep -q "PASS axml resource references resolve" \
        "$WORK/verify-$carrier.out" \
        || fail "demo4 $carrier resource resolve check missing"
    grep -q "PASS axml\[AndroidManifest.xml\] attribute id order" \
        "$WORK/verify-$carrier.out" \
        || fail "demo4 $carrier attribute id order check missing"
    grep -q "PASS axml\[res/\*.xml\] attribute id order" \
        "$WORK/verify-$carrier.out" \
        || fail "demo4 $carrier res xml attribute id order missing"
    echo "p6-demo4-$carrier.apk $(sha256sum "$WORK/p6-demo4-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p6-demo4-$carrier.apk") bytes"
done
pass "demo4 dual-carrier APKs build + verify-t-apk PASS"

# Old-fail leg: the pre-fix demo4 APK (string-typed
# android:resource, resource file absent) must FAIL the new
# verifier checks by name.
if [ -n "${OLD_DEMO4_APK:-}" ]; then
    if "$ASTER" verify-t-apk "$OLD_DEMO4_APK" >"$WORK/verify-old.out" 2>&1; then
        fail "old demo4 APK unexpectedly passes verifier"
    fi
    grep -q "FAIL axml\[AndroidManifest.xml\] meta-data value/resource" \
        "$WORK/verify-old.out" \
        || fail "old demo4 meta-data failure not named"
    grep -q "FAIL axml\[AndroidManifest.xml\] symbolic references typed" \
        "$WORK/verify-old.out" \
        || fail "old demo4 symbolic failure not named"
    pass "old demo4 APK fails meta-data/symbolic checks (old-fail)"
fi

# Old-fail leg round 2: the demo4 APK after the meta-data fix
# still emitted attributes out of resource-id order (service
# configChanges before exported); the installer reported
# exported missing. It must FAIL the attribute-order checks by
# name, naming the service/activity disorder.
if [ -n "${OLD2_DEMO4_APK:-}" ]; then
    if "$ASTER" verify-t-apk "$OLD2_DEMO4_APK" >"$WORK/verify-old2.out" 2>&1; then
        fail "round-2 old demo4 APK unexpectedly passes verifier"
    fi
    grep -q "FAIL axml\[AndroidManifest.xml\] attribute id order" \
        "$WORK/verify-old2.out" \
        || fail "round-2 old demo4 attribute order failure not named"
    grep -q "FAIL axml\[res/\*.xml\] attribute id order" \
        "$WORK/verify-old2.out" \
        || fail "round-2 old demo4 res xml order failure not named"
    pass "round-2 old demo4 APK fails attribute id order (old-fail)"
fi

echo "== 79-file parse total =="
if [ -d "$LIB" ]; then
    n_pass=0; n_fail=0
    for f in $(cd "$LIB" && find . -name '*.t' | sort); do
        rel=${f#./}
        out=$("$ASTER" diagnose-t "$LIB/$rel" 2>&1 || true)
        case "$out" in
            PASS*) n_pass=$((n_pass+1)) ;;
            *) n_fail=$((n_fail+1)); echo "FAIL $rel: $out" ;;
        esac
    done
    echo "79-file distribution: PASS=$n_pass FAIL=$n_fail"
    [ "$n_pass" -eq 79 ] || fail "79-file PASS count $n_pass != 79"
    pass "79-file parse PASS=79"
else
    echo "SKIP: upstream library not present at $LIB"
fi
echo "check-p6-batch3: all PASS"
