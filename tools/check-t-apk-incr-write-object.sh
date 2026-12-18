#!/bin/sh
# In-memory program object for build-t-apk (2026-12-16): the
# program TU used to be serialised to a temp ET_REL file
# (writeObject: 14k functions / 34k globals through symbol
# tables, multi-MB write) only for the first joint link to
# parse it straight back (link-parse-objects). No other
# consumer reads that file. Now materialiseProgramObj builds
# the link unit in memory (registerInMemoryObject, mirroring
# writeObject+parseObject field for field and re-checking the
# shapes parseObject rejects) and registers it in the resident
# link-unit cache under the program-object marker key, so the
# first joint link hits it like the later iterations always
# did. Mechanism proof in the log: "program-object in-memory
# link unit" plus "incremental link units 1 hit / 2 miss" on
# the first link of a cold/edit build (program hit, runtime +
# register parsed; the old path was 0 hit / 3 miss).
# Every leg must be byte-identical to a --no-cache one-shot
# build and pass verify-t-apk; apksigner (when present)
# independently verifies v1+v2+v3 (signing untouched).
# Old-fail: a pre-incr-write-object binary logs neither the
# in-memory line nor a first-link program-unit hit.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-write-object.XXXXXX")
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
sha() { sha256sum "$1" | cut -d' ' -f1; }

# Isolated fresh EC P-256 debug key (the default): the
# package must carry META-INF/CERT.EC and v1+v2+v3.
export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.内存对象探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.内存对象探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
cp "$WORK/probe.t" "$WORK/probe.bak"
build_cache() { # build_cache <carrier> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier "$1" \
        --cache-dir "$WORK/cache-$1" \
        --package com.example.incr_obj_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "cached build $2"; }
}
build_oneshot() { # build_oneshot <carrier> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier "$1" --no-cache \
        --package com.example.incr_obj_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "one-shot build $2"; }
}
first_link_units() { # first_link_units <log>
    grep -m1 "incremental link units" "$1" || true
}

# Cold cached build, both carriers: in-memory program unit,
# first joint link hits it (runtime/register still parse),
# bytes == one-shot, EC v1 entry present, verify PASS.
for carrier in activity native; do
    build_cache "$carrier" "$WORK/$carrier.apk" "$WORK/$carrier-cold.out"
    grep -q "program-object in-memory link unit" \
        "$WORK/$carrier-cold.out" \
        || { cat "$WORK/$carrier-cold.out"; fail "$carrier cold build did not use the in-memory program object"; }
    case "$(first_link_units "$WORK/$carrier-cold.out")" in
        *"1 hit / 2 miss"*) ;;
        *) cat "$WORK/$carrier-cold.out"; fail "$carrier cold first link did not hit the program unit: $(first_link_units "$WORK/$carrier-cold.out")" ;;
    esac
    build_oneshot "$carrier" "$WORK/$carrier-oneshot.apk" \
        "$WORK/$carrier-oneshot.out"
    grep -q "program-object in-memory link unit" \
        "$WORK/$carrier-oneshot.out" \
        || fail "$carrier one-shot build did not use the in-memory program object"
    [ "$(sha "$WORK/$carrier.apk")" = "$(sha "$WORK/$carrier-oneshot.apk")" ] \
        || fail "$carrier cold cached APK differs from one-shot APK"
    "$ASTER" verify-t-apk "$WORK/$carrier.apk" \
        > "$WORK/$carrier.verify" 2>&1 \
        || { cat "$WORK/$carrier.verify"; fail "$carrier cold APK verify"; }
    pass "$carrier cold: in-memory program unit hit on first link, byte-identical to one-shot, verify PASS"
done
python3 - "$WORK/activity.apk" <<'PY' || fail "cold APK lacks META-INF/CERT.EC (EC default)"
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
assert "META-INF/CERT.EC" in names, names
assert "META-INF/MANIFEST.MF" in names and "META-INF/CERT.SF" in names
PY

# Hot rebuild: marker hit skips materialisation entirely
# (joint-link cache answers), bytes unchanged.
build_cache activity "$WORK/app.apk" "$WORK/hot.out"
grep -q "cache program-object hit (object write skipped)" \
    "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit the program-object marker"; }
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/activity.apk")" ] \
    || fail "hot APK differs from cold APK"
pass "hot: program-object marker hit, byte-identical"

# One-line string edit: marker misses, the program unit is
# rebuilt in memory and hit by the first joint link, bytes
# == edited one-shot.
sed 's/"hi"/"yo"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_cache activity "$WORK/app.apk" "$WORK/edit.out"
grep -q "program-object in-memory link unit" "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "edit build did not rebuild the in-memory program object"; }
case "$(first_link_units "$WORK/edit.out")" in
    *"1 hit / 2 miss"*) ;;
    *) cat "$WORK/edit.out"; fail "edit first link did not hit the program unit: $(first_link_units "$WORK/edit.out")" ;;
esac
build_oneshot activity "$WORK/edit-oneshot.apk" "$WORK/edit-oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit-oneshot.apk")" ] \
    || fail "edited APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "edited APK verify"; }
cp "$WORK/app.apk" "$WORK/edit.apk"
pass "one-line edit: in-memory unit rebuilt + hit, byte-identical, verify PASS"

# Evict the joint-link/package caches only: the marker still
# hits, so materialisation happens inside linkCached (the
# joint-options-changed path) and must register the unit in
# memory there too, byte-identically.
rm -f "$WORK/cache-activity"/joint-link-*.bin \
      "$WORK/cache-activity"/package-*.bin \
      "$WORK/cache-activity"/dex-prune-*.bin \
      "$WORK/cache-activity"/joint-seed-*.bin
build_cache activity "$WORK/app.apk" "$WORK/evict.out"
grep -q "cache program-object hit (object write skipped)" \
    "$WORK/evict.out" \
    || { cat "$WORK/evict.out"; fail "evicted rebuild did not hit the marker"; }
grep -q "program-object in-memory link unit" "$WORK/evict.out" \
    || { cat "$WORK/evict.out"; fail "evicted rebuild did not materialise in memory inside the link"; }
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit.apk")" ] \
    || fail "joint-cache-evicted APK differs"
pass "joint cache evicted: marker hit materialises in memory at link time, byte-identical"

# Independent verification: apksigner must accept v1+v2+v3
# when it is available on this host. --min-sdk-version 21
# forces the v1 check (see incr-package suite).
APKSIGNER=${APKSIGNER:-}
if [ -z "$APKSIGNER" ]; then
    APKSIGNER=$(command -v apksigner || true)
fi
if [ -z "$APKSIGNER" ]; then
    for cand in "$HOME"/workspace/toolchains/android-sdk/build-tools/*/apksigner; do
        [ -x "$cand" ] && APKSIGNER=$cand
    done
fi
if [ -n "$APKSIGNER" ] && [ -x "$APKSIGNER" ]; then
    "$APKSIGNER" verify --verbose --min-sdk-version 21 "$WORK/app.apk" \
        > "$WORK/apksigner.out" 2>&1 \
        || { cat "$WORK/apksigner.out"; fail "apksigner verify"; }
    grep -q "Verified using v1 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v1 not verified"; }
    grep -q "Verified using v2 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v2 not verified"; }
    grep -q "Verified using v3 scheme.*: true" "$WORK/apksigner.out" \
        || { cat "$WORK/apksigner.out"; fail "apksigner v3 not verified"; }
    pass "apksigner independently verifies v1+v2+v3"
else
    echo "SKIP: apksigner not found on this host"
fi

# Template leg: 79-file stdlib + 弹出提示 window (14k
# functions / 34k globals). Cold, hot, one-line Toast edit,
# one-shot compare. Timings printed for the record, not
# asserted (host variance); the log lines are the proof.
cat > "$WORK/tmpl.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build_tmpl() { # build_tmpl <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        $1 \
        --package com.example.incr_obj_template --label tmpl \
        --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "template build $2"; }
}
tmpl_leg() { # tmpl_leg <name> <cache-args>
    start=$(date +%s.%N)
    build_tmpl "$2" "$WORK/tmpl.apk" "$WORK/tmpl-$1.out"
    end=$(date +%s.%N)
    echo "template $1 wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl.apk") load $(cut -d' ' -f1-3 /proc/loadavg)"
    grep -E "aster timing: (write-object|joint-link |package\+sign)|link-parse-objects|program-object|incremental link units" \
        "$WORK/tmpl-$1.out" || true
}
tmpl_leg cold "--cache-dir $WORK/tmpl-cache"
grep -q "program-object in-memory link unit" "$WORK/tmpl-cold.out" \
    || fail "template cold did not use the in-memory program object"
case "$(first_link_units "$WORK/tmpl-cold.out")" in
    *"1 hit / 2 miss"*) ;;
    *) fail "template cold first link did not hit the program unit: $(first_link_units "$WORK/tmpl-cold.out")" ;;
esac
cp "$WORK/tmpl.apk" "$WORK/tmpl-cold.apk"
tmpl_leg hot "--cache-dir $WORK/tmpl-cache"
grep -q "cache program-object hit (object write skipped)" \
    "$WORK/tmpl-hot.out" \
    || fail "template hot did not hit the program-object marker"
[ "$(sha "$WORK/tmpl.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
    || fail "template hot APK differs from cold"
sed -i 's/你好，结绳/你好，世界/' "$WORK/tmpl.t"
tmpl_leg edit "--cache-dir $WORK/tmpl-cache"
grep -q "program-object in-memory link unit" "$WORK/tmpl-edit.out" \
    || fail "template edit did not rebuild the in-memory program object"
case "$(first_link_units "$WORK/tmpl-edit.out")" in
    *"1 hit / 2 miss"*) ;;
    *) fail "template edit first link did not hit the program unit: $(first_link_units "$WORK/tmpl-edit.out")" ;;
esac
build_tmpl "--no-cache" "$WORK/tmpl-oneshot.apk" "$WORK/tmpl-oneshot.out"
grep -E "aster timing: (write-object|joint-link |package\+sign)|link-parse-objects|program-object|incremental link units" \
    "$WORK/tmpl-oneshot.out" || true
[ "$(sha "$WORK/tmpl.apk")" = "$(sha "$WORK/tmpl-oneshot.apk")" ] \
    || fail "template edited APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/tmpl.apk" > "$WORK/tmpl.verify" 2>&1 \
    || { cat "$WORK/tmpl.verify"; fail "template edited verify"; }
if [ -n "$APKSIGNER" ] && [ -x "$APKSIGNER" ]; then
    "$APKSIGNER" verify --verbose --min-sdk-version 21 "$WORK/tmpl.apk" \
        > "$WORK/tmpl-apksigner.out" 2>&1 \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner verify"; }
    grep -q "Verified using v1 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v1"; }
    grep -q "Verified using v2 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v2"; }
    grep -q "Verified using v3 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v3"; }
fi
pass "template cold/hot/edit: in-memory program unit, byte-identical to one-shot, verify PASS"

# Old-fail: pre-incr-write-object binary serialises the
# program object and re-parses it on the first joint link.
if [ -n "${ASTER_OLD:-}" ]; then
    cp "$WORK/probe.bak" "$WORK/probe.t"
    ASTER_TIMING=1 "$ASTER_OLD" build-t-apk --carrier activity \
        --cache-dir "$WORK/old-cache" \
        --package com.example.incr_obj_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
        || { cat "$WORK/old.out"; fail "old binary build"; }
    if grep -q "program-object in-memory link unit" "$WORK/old.out"; then
        echo "SKIP: ASTER_OLD already has the in-memory program object; old-fail N/A"
    else
        case "$(first_link_units "$WORK/old.out")" in
            *"0 hit / 3 miss"*)
                pass "old-fail: pre-incr-write-object binary writes + re-parses the program object (0 hit / 3 miss)" ;;
            *)
                echo "SKIP: ASTER_OLD first-link units unexpected: $(first_link_units "$WORK/old.out")" ;;
        esac
    fi
fi
echo "ALL PASS check-t-apk-incr-write-object"
